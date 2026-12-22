/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 *
 * PostGIS is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 2 of the License, or
 * (at your option) any later version.
 *
 * PostGIS is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with PostGIS.  If not, see <http://www.gnu.org/licenses/>.
 *
 **********************************************************************
 *
 * Copyright 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 **********************************************************************/

/*
 * Search over candidate rectangle bounds in the frame (x + k*y, y - k*x),
 * parameterized by rotation slope k = tan(delta).
 * Any exterior or boundary point must remain outside at least one of the four
 * sides, so each blocking point contributes four linear side limits in k.
 */

#include "../postgis_config.h"

#include <float.h>
#include <math.h>
#include <stdbool.h>

#include "liblwgeom_internal.h"
#include "lwgeom_log.h"
#include "lwtree.h"

#define IR_TOL 1e-7
#define IR_STEPS 12
#define IR_LIMIT 100000

/* Affine side limit a + b*k over rotation slope parameter k = tan(delta). */
typedef struct {
	double a, b;
} IRLine;

/* Candidate rectangle search box over slope interval [lo, hi], ordered by area upper bound. */
typedef struct {
	IRLine side[4];
	double lo, hi, k, upper, ratio;
} IRBox;

/* Cached supporting strip l_i <= u*x + y <= h_i along rotated frame. */
typedef struct {
	double u, lo, hi;
} IRStrip;

typedef struct {
	POINT2D center, hit;
	double c, s, rx, ry, d;
	const RECT_NODE *edge;
} IRProbe;

typedef struct {
	double ratio, angle, area;
	POINT2D corners[4];
	bool fixed, interrupted;
} IRResult;

typedef struct {
	IRResult *best;
	RECT_NODE *tree;
	POINT2D origin;
	double c, s, width, height, cap, pad;
	IRStrip strip[2 * IR_STEPS];
	double slope;
	IRBox *heap;
	uint32_t count, capacity;
} IRSearch;

static inline double
inscribed_rect_eval(IRLine f, double k)
{ return f.a + f.b * k; }

static inline IRLine
inscribed_rect_diff(IRLine a, IRLine b)
{ return (IRLine){a.a - b.a, a.b - b.b}; }

static inline uint32_t
ring_edge_count(const POINTARRAY *pa)
{
	if (!pa || pa->npoints < 2)
		return 0;
	return ptarray_is_closed_2d(pa) ? (pa->npoints - 1) : pa->npoints;
}

/** Extremes of linear form (x - ox)*dx + (y - oy)*dy across polygon tree. */
static void
rect_tree_support(const RECT_NODE *node, const POINT2D *o, double dx, double dy, double *lo, double *hi)
{
	double xl = (dx >= 0.0 ? node->xmin : node->xmax) - o->x;
	double xh = (dx >= 0.0 ? node->xmax : node->xmin) - o->x;
	double yl = (dy >= 0.0 ? node->ymin : node->ymax) - o->y;
	double yh = (dy >= 0.0 ? node->ymax : node->ymin) - o->y;

	if (dx * xl + dy * yl >= *lo && dx * xh + dy * yh <= *hi)
		return;

	if (node->type == RECT_NODE_LEAF_TYPE)
	{
		for (uint32_t i = 0; i < 2; i++)
		{
			const POINT2D *p = getPoint2d_cp(node->l.pa, node->l.seg_num + i);
			double d = (p->x - o->x) * dx + (p->y - o->y) * dy;
			if (d < *lo)
				*lo = d;
			if (d > *hi)
				*hi = d;
		}
		return;
	}

	for (uint32_t i = 0; i < node->i.num_nodes; i++)
		rect_tree_support(node->i.nodes[i], o, dx, dy, lo, hi);
}

/** For fixed axes, cache bounds on u*x + y by bisecting tightest enclosing strips. */
static void
lwpoly_inscribed_strips(IRSearch *s, const POINTARRAY *ring)
{
	uint32_t id = 0;
	double best = DBL_MAX;

	for (int sign = -1; sign <= 1; sign += 2)
	{
		double lower = 0.0, upper = 1.0;
		for (uint32_t i = 0; i < IR_STEPS; i++)
		{
			double k = 0.5 * (lower + upper);
			double u = sign * k / (1.0 - k) * s->height / s->width;
			double xlo = 0.0, xhi = 0.0, lo = DBL_MAX, hi = -DBL_MAX;

			for (uint32_t j = 0; j < ring->npoints; j++)
			{
				const POINT2D *p = getPoint2d_cp(ring, j);
				double x = p->x - s->origin.x, y = p->y - s->origin.y;
				double px = s->c * x + s->s * y;
				double d = px * u + s->c * y - s->s * x;
				if (d < lo)
				{
					lo = d;
					xlo = px;
				}
				if (d > hi)
				{
					hi = d;
					xhi = px;
				}
			}

			if (2.0 * u * (xhi - xlo) > hi - lo)
				upper = k;
			else
				lower = k;

			double err = s->pad * (1.0 + fabs(u));
			s->strip[id++] = (IRStrip){u, lo - err, hi + err};
			double score = (hi - lo) * (hi - lo) / fabs(u);
			if (score < best)
			{
				best = score;
				s->slope = u;
			}
		}
	}
}

/** Maximize w*h subject to current box limits and |u|*w + h <= projected strip span. */
static double
inscribed_rect_strip_bound(const IRSearch *s, const IRBox *box)
{
	double x0 = box->side[0].a, x1 = box->side[1].a, y0 = box->side[2].a, y1 = box->side[3].a;
	double u = s->slope, x = fabs(u) * (x1 - x0), y = y1 - y0;
	double lo = u * (u > 0.0 ? x0 : x1) + y0;
	double hi = lo + x + y;

	for (uint32_t i = 0; i < 2 * IR_STEPS; i++)
	{
		double e = u - s->strip[i].u;
		double a = s->strip[i].lo + e * (e > 0.0 ? x0 : x1);
		double b = s->strip[i].hi + e * (e > 0.0 ? x1 : x0);
		if (a > lo)
			lo = a;
		if (b < hi)
			hi = b;
	}

	double span = hi - lo;
	if (span <= 0.0)
		return 0.0;
	if (span >= x + y)
		return (x1 - x0) * y;
	double w = FP_MIN(x, FP_MAX(0.5 * span, span - y));
	return w * (span - w) / fabs(u);
}

/** Compute exact enclosing-box upper bound over slope interval [a.lo, a.hi] and push to max-heap. */
static void
inscribed_rect_push(IRSearch *s, IRBox a)
{
	IRLine w = inscribed_rect_diff(a.side[1], a.side[0]);
	IRLine h = inscribed_rect_diff(a.side[3], a.side[2]);
	double r = a.ratio;
	double ks[5] = {a.lo, a.hi, 0.0, 0.0, 0.0};
	uint32_t n = 2;

	a.upper = 0.0;
	if (a.lo < a.hi)
	{
		if (r)
		{
			if (w.a != 0.0)
				ks[n++] = w.b / w.a;
			if (h.a != 0.0)
				ks[n++] = h.b / h.a;
			if (w.b != r * h.b)
				ks[n++] = (r * h.a - w.a) / (w.b - r * h.b);
		}
		else
		{
			/* Stationary point of W(k)*H(k)/(1+k^2) lies inside [-1, 1] only when d >= 0. */
			double d = w.a * h.a - w.b * h.b;
			double b = w.b * h.a + w.a * h.b;
			if (d >= 0.0 && (d != 0.0 || b != 0.0))
				ks[n++] = b / (d + hypot(d, b));
		}
	}

	for (uint32_t i = 0; i < n; i++)
	{
		double k = ks[i];
		if (k < a.lo || k > a.hi)
			continue;
		double x = inscribed_rect_eval(w, k), y = inscribed_rect_eval(h, k);
		if (x <= 0.0 || y <= 0.0)
			continue;
		double area = (r ? FP_MIN(x * x / r, y * y * r) : x * y) / (1.0 + k * k);
		if (area > a.upper)
		{
			a.k = k;
			a.upper = area;
		}
	}

	double z = FP_MIN(fabs(a.lo), fabs(a.hi));
	double min_span = FP_MIN(s->width, s->height);
	if (z > 0.0 && min_span * min_span * (1.0 + z * z) <= 4.0 * z * s->best->area * (1.0 + IR_TOL))
		return;

	if (s->slope != 0.0)
	{
		double cap = inscribed_rect_strip_bound(s, &a);
		if (cap < a.upper)
			a.upper = cap;
	}

	if (a.upper <= s->best->area * (1.0 + IR_TOL))
		return;

	if (s->count == s->capacity)
	{
		s->capacity = s->capacity ? 2 * s->capacity : 128;
		size_t bytes = s->capacity * sizeof(IRBox);
		s->heap = s->heap ? lwrealloc(s->heap, bytes) : lwalloc(bytes);
	}

	uint32_t i = s->count++;
	while (i > 0)
	{
		uint32_t parent = (i - 1) >> 1;
		if (s->heap[parent].upper >= a.upper)
			break;
		s->heap[i] = s->heap[parent];
		i = parent;
	}
	s->heap[i] = a;
}

static IRBox
inscribed_rect_pop(IRSearch *s)
{
	IRBox *heap = s->heap;
	IRBox head = heap[0];
	IRBox end = heap[--s->count];
	uint32_t i = 0;

	while (2 * i + 1 < s->count)
	{
		uint32_t j = 2 * i + 1;
		if (j + 1 < s->count && heap[j + 1].upper > heap[j].upper)
			j++;
		if (heap[j].upper <= end.upper)
			break;
		heap[i] = heap[j];
		i = j;
	}
	if (s->count > 0)
		heap[i] = end;
	return head;
}

/** Find nearest boundary point to probe center in scaled Chebyshev distance (half-side units). */
static void
rect_tree_nearest_rect(IRProbe *q, const RECT_NODE *nd)
{
	double dx = 0.5 * (nd->xmax - nd->xmin), dy = 0.5 * (nd->ymax - nd->ymin);
	double xx = nd->xmin + dx - q->center.x, yy = nd->ymin + dy - q->center.y;
	double u = q->c * xx + q->s * yy, v = q->c * yy - q->s * xx;
	double su = fabs(q->c) * dx + fabs(q->s) * dy, sv = fabs(q->c) * dy + fabs(q->s) * dx;

	if ((fabs(u) - su) * q->rx >= q->d || (fabs(v) - sv) * q->ry >= q->d)
		return;

	if (nd->type != RECT_NODE_LEAF_TYPE)
	{
		for (uint32_t i = 0; i < nd->i.num_nodes; i++)
			rect_tree_nearest_rect(q, nd->i.nodes[i]);
		return;
	}

	const POINT2D *a = getPoint2d_cp(nd->l.pa, nd->l.seg_num);
	const POINT2D *b = getPoint2d_cp(nd->l.pa, nd->l.seg_num + 1);
	double X = a->x - q->center.x, Y = a->y - q->center.y;
	double ax = (q->c * X + q->s * Y) * q->rx, ay = (q->c * Y - q->s * X) * q->ry;
	double ex = b->x - a->x, ey = b->y - a->y;
	double sx = (q->c * ex + q->s * ey) * q->rx, sy = (q->c * ey - q->s * ex) * q->ry;
	double t = 0.0;

	if (sx != 0.0 || sy != 0.0)
	{
		t = ((sx > 0.0) == (sy > 0.0)) ? (-ay - ax) / (sx + sy) : (ay - ax) / (sx - sy);
		t = FP_MAX(0.0, FP_MIN(1.0, t));
	}

	double D = FP_MAX(fabs(ax + t * sx), fabs(ay + t * sy));
	if (D < q->d)
	{
		q->d = D;
		q->edge = nd;
		q->hit = (POINT2D){a->x + t * ex, a->y + t * ey};
	}
}

/** Exact separating-axis test checking whether any boundary segment enters the open quad `z[4]`. */
static bool
rect_tree_enters_quad(const RECT_NODE *nd, const POINT2D z[4])
{
	for (int j = 0; j < 4; j++)
	{
		const POINT2D *a = &z[j], *b = &z[(j + 1) & 3];
		POINT2D v = {b->y > a->y ? nd->xmin : nd->xmax, b->x > a->x ? nd->ymax : nd->ymin};
		if (lw_cross_sign_exact(a, b, &v) <= 0)
			return false;
	}

	if (nd->type == RECT_NODE_LEAF_TYPE)
	{
		const POINT2D *p = getPoint2d_cp(nd->l.pa, nd->l.seg_num);
		const POINT2D *q = getPoint2d_cp(nd->l.pa, nd->l.seg_num + 1);
		bool pos = false, neg = false;

		for (int j = 0; j < 4; j++)
		{
			if (lw_cross_sign_exact(&z[j], &z[(j + 1) & 3], p) <= 0 &&
			    lw_cross_sign_exact(&z[j], &z[(j + 1) & 3], q) <= 0)
				return false;
			int sign = lw_cross_sign_exact(p, q, &z[j]);
			if (sign > 0)
				pos = true;
			if (sign < 0)
				neg = true;
		}
		return pos && neg;
	}

	for (uint32_t j = 0; j < nd->i.num_nodes; j++)
		if (rect_tree_enters_quad(nd->i.nodes[j], z))
			return true;
	return false;
}

/** Verify actual world-space corners against RECT_TREE, retrying with ULP inward shrink if needed. */
static void
inscribed_rect_accept(IRSearch *s, const IRProbe *q, double w, double h, bool flip)
{
	double scale = q->d;
	double err =
	    8.0 * DBL_EPSILON * (FP_MAX(fabs(s->origin.x), fabs(s->origin.y)) + s->width + s->height) / FP_MIN(w, h);

	for (int j = 0; j < 3; j++)
	{
		if (scale <= 0.0 || w * h * scale * scale <= s->best->area)
			return;

		POINT2D z[4];
		for (int i = 0; i < 4; i++)
		{
			double u = (i == 0 || i == 3 ? -0.5 : 0.5) * w * scale;
			double v = (i <= 1 ? -0.5 : 0.5) * h * scale;
			z[i] = (POINT2D){q->center.x + (u * q->c - v * q->s), q->center.y + (u * q->s + v * q->c)};
		}

		bool valid = true;
		for (int i = 0; i < 4; i++)
			if (lw_cross_sign_exact(&z[i], &z[(i + 1) & 3], &z[(i + 2) & 3]) <= 0 ||
			    lw_cross_sign_exact(&z[i], &z[(i + 1) & 3], &q->center) <= 0)
				valid = false;

		if (valid && !rect_tree_enters_quad(s->tree, z))
		{
			for (uint32_t i = 0; i < 4; i++)
				s->best->corners[i] = z[(i + flip) & 3];
			s->best->area = w * h * scale * scale;
			return;
		}
		scale -= err;
		err *= 4.0;
	}
}

/** Test the center of the search box: find the nearest edge if inside, or treat the center itself as blocking. */
static IRProbe
inscribed_rect_probe(IRSearch *s, POINT2D center, double c, double sn, double w, double h, double r)
{
	IRProbe q = {center, center, c, sn, 0.0, 0.0, 0.0, NULL};
	if (w <= 0.0 || h <= 0.0)
		return q;

	bool inside = rect_tree_contains_point(s->tree, &center);
	if (r && inside)
	{
		w = FP_MIN(w, r * h);
		h = w / r;
	}
	q.rx = 2.0 / w;
	q.ry = 2.0 / h;
	q.d = 1.0;
	rect_tree_nearest_rect(&q, s->tree);
	if (!inside)
	{
		q.d = -q.d;
		q.hit = center;
		return q;
	}
	if (q.d * q.d * w * h > s->best->area)
		inscribed_rect_accept(s, &q, w, h, r != s->best->ratio);
	return q;
}

/** Prune rotation intervals where polygon width perpendicular to the blocking edge cannot improve on best area. */
static bool
inscribed_rect_exclude(IRSearch *s, const IRProbe *q, IRBox a)
{
	double target = s->best->area * (1.0 + IR_TOL);
	if (!q->edge || target == 0.0 || a.upper <= s->cap || (a.lo == a.hi && (!s->best->fixed || !a.ratio)))
		return false;

	const RECT_NODE *node = q->edge;
	const POINT2D *p = getPoint2d_cp(node->l.pa, node->l.seg_num);
	const POINT2D *b = getPoint2d_cp(node->l.pa, node->l.seg_num + 1);
	double nx = p->y - b->y, ny = b->x - p->x;
	double nlen = hypot(nx, ny);
	if (nlen <= 0.0)
		return false;

	double lo = DBL_MAX, hi = -DBL_MAX;
	rect_tree_support(s->tree, &s->origin, nx, ny, &lo, &hi);
	double span = (hi - lo) / nlen + s->pad, r = a.ratio;
	double x = nx * q->c + ny * q->s, y = ny * q->c - nx * q->s;

	if (a.lo == a.hi)
	{
		double denom = r * fabs(x) + fabs(y);
		if (denom <= 0.0)
			return false;
		double h = (hi - lo + s->pad * nlen) / denom;
		if (h * h * r < s->cap)
			s->cap = h * h * r;
		return s->cap <= target;
	}

	double phi = atan2(fabs(y), fabs(x));
	double test = r ? span / sqrt(target * (r + 1.0 / r)) : span * span / (2.0 * target);
	if (test >= 1.0)
		return false;

	double center = r ? atan2(1.0, r) : M_PI_4;
	double band = (r ? 1.0 : 0.5) * acos(test);
	if (fabs(phi - center) >= band - 1e-10)
		return false;

	double z = atan(a.k) + (x * y > 0.0 ? 1.0 : -1.0) * (phi - center);
	if (z - band > atan(a.lo))
	{
		IRBox left = a;
		left.hi = tan(z - band + 1e-13);
		inscribed_rect_push(s, left);
	}
	if (z + band < atan(a.hi))
	{
		IRBox right = a;
		right.lo = tan(z + band - 1e-13);
		inscribed_rect_push(s, right);
	}
	return true;
}

/** Split the current search box into four sub-boxes that exclude blocking point q.hit on each side. */
static void
inscribed_rect_split(IRSearch *s, IRBox a)
{
	double k = a.k, norm = 1.0 / sqrt(1.0 + k * k);
	double c = (s->c - s->s * k) * norm, sn = (s->s + s->c * k) * norm;
	double l = inscribed_rect_eval(a.side[0], k) * norm, r = inscribed_rect_eval(a.side[1], k) * norm;
	double b = inscribed_rect_eval(a.side[2], k) * norm, t = inscribed_rect_eval(a.side[3], k) * norm;
	double u = 0.5 * (l + r), v = 0.5 * (b + t);
	POINT2D center = {s->origin.x + (c * u - sn * v), s->origin.y + (sn * u + c * v)};

	IRProbe q = inscribed_rect_probe(s, center, c, sn, r - l, t - b, a.ratio);
	if (a.upper <= s->best->area * (1.0 + IR_TOL) || inscribed_rect_exclude(s, &q, a))
		return;
	if (q.d < 0.0 && a.lo == a.hi &&
	    (1.0 + q.d) * 0.5 * (r - l) * (t - b) + s->pad * ((r - l) + (t - b)) <= s->best->area * (1.0 + IR_TOL))
		return;
	if (!q.edge && q.d == 1.0)
		return;

	double x = q.hit.x - s->origin.x, y = q.hit.y - s->origin.y;
	double px = s->c * x + s->s * y, py = s->c * y - s->s * x;
	double du = -s->pad, dv = -s->pad;
	if (q.d < 0.0 && a.lo == a.hi)
	{
		du -= q.d / q.rx;
		dv -= q.d / q.ry;
	}

	IRLine cut[4] = {{px + du, py}, {px - du, py}, {py + dv, -px}, {py - dv, -px}};
	double lo = a.lo, hi = a.hi;
	for (uint32_t i = 0; i < 4; i++)
	{
		IRLine g = (i & 1) ? inscribed_rect_diff(a.side[i], cut[i]) : inscribed_rect_diff(cut[i], a.side[i]);
		double gap = inscribed_rect_eval(g, k);
		if (gap <= 0.0)
			return;
		if (g.b > 0.0)
			lo = FP_MAX(lo, k - 0.9 * gap / g.b);
		if (g.b < 0.0)
			hi = FP_MIN(hi, k - 0.9 * gap / g.b);
	}
	if ((lo > a.lo && lo >= a.hi) || (hi < a.hi && hi <= a.lo))
		return;

	if (lo > a.lo)
	{
		IRBox left = a;
		left.hi = lo;
		inscribed_rect_push(s, left);
	}
	if (hi < a.hi)
	{
		IRBox right = a;
		right.lo = hi;
		inscribed_rect_push(s, right);
	}

	a.lo = lo;
	a.hi = hi;
	for (uint32_t i = 0; i < 4; i++)
	{
		IRBox child = a;
		child.side[i] = cut[i];
		inscribed_rect_push(s, child);
	}
}

/** Bound area by an enclosing triangle formed by the farthest support and its two adjacent edges. */
static void
lwpoly_inscribed_triangle(IRSearch *s, const POINTARRAY *pa, double nx, double ny, double limit)
{
	uint32_t n = ring_edge_count(pa), j = 0;
	double low = DBL_MAX;
	if (n < 3)
		return;

	for (uint32_t i = 0; i < n; i++)
	{
		const POINT2D *p = getPoint2d_cp(pa, i);
		double d = (p->x - s->origin.x) * nx + (p->y - s->origin.y) * ny;
		if (d < low)
		{
			low = d;
			j = i;
		}
	}

	const POINT2D *p = getPoint2d_cp(pa, j);
	const POINT2D *a = getPoint2d_cp(pa, j ? j - 1 : n - 1);
	const POINT2D *b = getPoint2d_cp(pa, (j + 1) % n);
	POINT2D u = {a->x - p->x, a->y - p->y}, v = {b->x - p->x, b->y - p->y};
	double du = u.x * nx + u.y * ny, dv = v.x * nx + v.y * ny;
	if (du <= 0.0 || dv <= 0.0)
		return;
	u.x /= du;
	u.y /= du;
	v.x /= dv;
	v.y /= dv;

	double det = u.x * v.y - u.y * v.x;
	if (!isfinite(det) || fabs(det) <= sqrt(DBL_EPSILON) * hypot(u.x, u.y) * hypot(v.x, v.y))
		return;

	double al = DBL_MAX, ah = -DBL_MAX, bl = DBL_MAX, bh = -DBL_MAX;
	rect_tree_support(s->tree, &s->origin, v.y / det, -v.x / det, &al, &ah);
	rect_tree_support(s->tree, &s->origin, -u.y / det, u.x / det, &bl, &bh);

	double h = limit - al - bl + s->pad * (1.0 + (hypot(v.x, v.y) + hypot(u.x, u.y)) / fabs(det));
	double cap = h * h * fabs(det) / 4.0;
	if (!(h > 0.0 && cap < s->cap))
		return;
	s->cap = cap;
	if (s->best->ratio || s->best->fixed)
		return;

	double len = hypot(u.x, u.y), c = u.x / len, sn = u.y / len;
	double x = al + 0.25 * h * (1.0 + (v.x * c + v.y * sn) / len);
	double y = bl + 0.25 * h;
	POINT2D center = {s->origin.x + x * u.x + y * v.x, s->origin.y + x * u.y + y * v.y};
	inscribed_rect_probe(s, center, c, sn, 0.5 * h * len, 0.5 * h * fabs(det) / len, 0.0);
}

/** Seed root search boxes, initial edge/strip candidates, and global area caps. */
static void
lwpoly_inscribed_roots(IRSearch *s, const LWPOLY *poly)
{
	const RECT_NODE *tree = s->tree;
	const POINTARRAY *ring = poly->rings[0];
	uint32_t nedges = ring_edge_count(ring);
	IRResult *best = s->best;
	double radius2 = 0.0, edge2 = 0.0, ec = 1.0, es = 0.0, r = best->ratio, line = 0.0;

	if (nedges < 3)
		return;

	s->origin = (POINT2D){0.5 * tree->xmin + 0.5 * tree->xmax, 0.5 * tree->ymin + 0.5 * tree->ymax};
	s->c = cos(best->angle);
	s->s = sin(best->angle);

	for (uint32_t i = 0; i < nedges; i++)
	{
		const POINT2D *p = getPoint2d_cp(ring, i);
		const POINT2D *q = getPoint2d_cp(ring, (i + 1 < ring->npoints) ? (i + 1) : 0);
		double x = p->x - s->origin.x, y = p->y - s->origin.y, d = x * x + y * y;
		if (!isfinite(p->x) || !isfinite(p->y))
			return;
		if (d > radius2)
		{
			radius2 = d;
			if (!best->fixed)
			{
				s->c = x / sqrt(d);
				s->s = y / sqrt(d);
			}
		}
		x = q->x - p->x;
		y = q->y - p->y;
		d = x * x + y * y;
		if (d > edge2)
		{
			edge2 = d;
			ec = x / sqrt(d);
			es = y / sqrt(d);
			line = (p->y - s->origin.y) * ec - (p->x - s->origin.x) * es;
		}
	}

	if (radius2 <= 0.0 || edge2 <= 0.0)
		return;

	double x0 = DBL_MAX, x1 = -DBL_MAX, y0 = DBL_MAX, y1 = -DBL_MAX, lo = DBL_MAX, hi = -DBL_MAX;
	rect_tree_support(tree, &s->origin, s->c, s->s, &x0, &x1);
	rect_tree_support(tree, &s->origin, -s->s, s->c, &y0, &y1);
	rect_tree_support(tree, &s->origin, -es, ec, &lo, &hi);
	s->pad = 8.0 * DBL_EPSILON * (FP_MAX(fabs(s->origin.x), fabs(s->origin.y)) + 4.0 * sqrt(radius2));

	double d = hi - lo;
	s->width = x1 - x0;
	s->height = y1 - y0;
	if (s->width <= 0.0 || s->height <= 0.0)
		return;

	double diameter_cap = r ? 4.0 * radius2 / (r + 1.0 / r) : 2.0 * radius2;
	if (diameter_cap < s->cap)
		s->cap = diameter_cap;

	if (line > 0.5 * (hi + lo))
		lwpoly_inscribed_triangle(s, ring, -es, ec, hi);
	else
		lwpoly_inscribed_triangle(s, ring, es, -ec, -lo);

	if (best->fixed)
	{
		double a = fabs(ec * s->s - es * s->c), b = fabs(ec * s->c + es * s->s);
		if (r)
		{
			double low = DBL_MAX, high = -DBL_MAX;
			rect_tree_support(tree, &s->origin, ec, es, &low, &high);
			double h = FP_MIN(d / (r * a + b), (high - low) / (r * b + a));
			if (r * h * h < s->cap)
				s->cap = r * h * h;
		}
		else if (a * b > 0.0)
		{
			double cap = d * d / (4.0 * a * b);
			if (cap < s->cap)
				s->cap = cap;
			inscribed_rect_probe(s, s->origin, s->c, s->s, d / (2.0 * a), d / (2.0 * b), 0.0);
		}
		lwpoly_inscribed_strips(s, ring);
		inscribed_rect_push(s, (IRBox){.side = {{x0, 0.0}, {x1, 0.0}, {y0, 0.0}, {y1, 0.0}}, .ratio = r});
		return;
	}

	if (r)
		s->cap = FP_MIN(s->cap, d * d * FP_MAX(r, 1.0 / r));

	double left = DBL_MAX, right = -DBL_MAX;
	rect_tree_support(tree, &s->origin, ec, es, &left, &right);
	double w = right - left, p = 0.5 * (left + right), q = 0.5 * (lo + hi);
	POINT2D base = {s->origin.x + ec * p - es * q, s->origin.y + es * p + ec * q};
	double u = 0.5 * (x0 + x1), v = 0.5 * (y0 + y1);
	POINT2D center = {s->origin.x + s->c * u - s->s * v, s->origin.y + s->s * u + s->c * v};

	for (int i = 0; i < (r && r != 1.0 ? 2 : 1); i++)
	{
		double ratio = i ? 1.0 / r : r;
		IRProbe root = inscribed_rect_probe(s, base, ec, es, w, d, ratio);
		if (root.d < 0.0)
		{
			double frac = 0.5 * (1.0 + root.d);
			double cap = w * d * frac + s->pad * (w + d);
			if (cap < s->cap)
				s->cap = cap;
			for (int j = -1; j <= 1; j += 2)
			{
				double sx = 0.5 * j * w * (1.0 - frac), sy = 0.5 * j * d * (1.0 - frac);
				inscribed_rect_probe(
				    s, (POINT2D){base.x + ec * sx, base.y + es * sx}, ec, es, w * frac, d, ratio);
				inscribed_rect_probe(
				    s, (POINT2D){base.x - es * sy, base.y + ec * sy}, ec, es, w, d * frac, ratio);
			}
		}

		inscribed_rect_probe(s, center, s->c, s->s, s->width, s->height, ratio);
		double span = FP_MIN(s->width, s->height), k = 1.0;
		if (best->area > 0.0)
		{
			double z = span * span / (2.0 * best->area);
			if (z < 1.0)
				k = z / (1.0 + sqrt(1.0 - z * z));
		}

		inscribed_rect_push(
		    s, (IRBox){.side = {{x0, y0}, {x1, y1}, {y0, -x1}, {y1, -x0}}, .hi = k, .ratio = ratio});
		inscribed_rect_push(
		    s, (IRBox){.side = {{x0, y1}, {x1, y0}, {y0, -x0}, {y1, -x1}}, .lo = -k, .ratio = ratio});
	}
}

static void
lwpoly_inscribed_rect(const LWPOLY *poly, IRResult *best)
{
	if (!poly || lwpoly_is_empty(poly) || poly->nrings == 0)
		return;

	double area = fabs(lwpoly_area(poly));
	if (area <= best->area || !isfinite(area))
		return;

	IRSearch s = {.best = best, .cap = area};
	if (poly->nrings == 1 && poly->rings[0]->npoints == 4)
		s.cap *= 0.5;

	s.tree = rect_tree_from_lwgeom(lwpoly_as_lwgeom(poly));
	if (!s.tree)
		return;

	lwpoly_inscribed_roots(&s, poly);
	uint32_t pops = 0;
	while (s.count > 0 && FP_MIN(s.cap, s.heap[0].upper) > best->area * (1.0 + IR_TOL))
	{
		if ((pops & 31) == 0)
			LW_ON_INTERRUPT({
				best->interrupted = true;
				break;
			});
		if (pops++ >= IR_LIMIT)
			break;
		inscribed_rect_split(&s, inscribed_rect_pop(&s));
	}

	if (s.heap)
		lwfree(s.heap);
	rect_tree_free(s.tree);
}

static void
inscribed_rect_collect(const LWGEOM *g, IRResult *best)
{
	if (!g || lwgeom_is_empty(g) || best->interrupted)
		return;

	switch (g->type)
	{
	case POLYGONTYPE:
		lwpoly_inscribed_rect((const LWPOLY *)g, best);
		break;

	case TRIANGLETYPE: {
		const LWTRIANGLE *t = (const LWTRIANGLE *)g;
		LWPOLY *p = lwpoly_construct_empty(g->srid, FLAGS_GET_Z(g->flags), FLAGS_GET_M(g->flags));
		lwpoly_add_ring(p, ptarray_clone(t->points));
		lwpoly_inscribed_rect(p, best);
		lwpoly_free(p);
		break;
	}

	case CURVEPOLYTYPE:
	case MULTISURFACETYPE: {
		LWGEOM *stroked = lwgeom_stroke(g, 32);
		if (stroked)
		{
			inscribed_rect_collect(stroked, best);
			lwgeom_free(stroked);
		}
		break;
	}

	case MULTIPOLYGONTYPE:
	case POLYHEDRALSURFACETYPE:
	case TINTYPE:
	case COLLECTIONTYPE: {
		const LWCOLLECTION *col = (const LWCOLLECTION *)g;
		for (uint32_t i = 0; i < col->ngeoms; i++)
			inscribed_rect_collect(col->geoms[i], best);
		break;
	}

	default:
		break;
	}
}

/** Compute the largest 2D rectangle covered by `geom`. Returns NULL on error or interrupt. */
LWGEOM *
lwgeom_maximum_inscribed_rectangle(const LWGEOM *geom, double aspect_ratio, int has_angle, double angle)
{
	IRResult best = {.ratio = aspect_ratio, .fixed = (has_angle != 0), .angle = has_angle ? angle : 0.0};
	int32_t srid = geom ? geom->srid : SRID_UNKNOWN;

	if (!isfinite(aspect_ratio) || aspect_ratio < 0.0)
	{
		lwerror_func("ST_MaximumInscribedRectangle", "aspect_ratio must be a positive finite number");
		return NULL;
	}
	if (has_angle && !isfinite(angle))
	{
		lwerror_func("ST_MaximumInscribedRectangle", "angle must be finite");
		return NULL;
	}
	if (!geom || lwgeom_is_empty(geom))
		return lwpoly_as_lwgeom(lwpoly_construct_empty(srid, LW_FALSE, LW_FALSE));

	LWDEBUGF(3,
		 "lwgeom_maximum_inscribed_rectangle called (type=%d, aspect=%g, has_angle=%d, angle=%g)",
		 geom->type,
		 aspect_ratio,
		 has_angle,
		 angle);

	inscribed_rect_collect(geom, &best);
	if (best.interrupted)
		return NULL;
	if (!best.area)
		return lwpoly_as_lwgeom(lwpoly_construct_empty(srid, LW_FALSE, LW_FALSE));

	LWDEBUGF(3, "lwgeom_maximum_inscribed_rectangle solved: area=%.6f", best.area);

	POINT4D p[4] = {0};
	for (uint32_t i = 0; i < 4; i++)
	{
		p[i].x = best.corners[i].x;
		p[i].y = best.corners[i].y;
	}
	LWGEOM *out = lwpoly_as_lwgeom(lwpoly_construct_rectangle(LW_FALSE, LW_FALSE, &p[0], &p[1], &p[2], &p[3]));
	lwgeom_set_srid(out, srid);
	return out;
}

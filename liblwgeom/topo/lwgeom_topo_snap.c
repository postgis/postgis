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
 * Copyright (C) 2015-2026 Sandro Santilli <strk@kbt.io>
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 **********************************************************************/

#include <float.h>
#include "liblwgeom_internal.h"
#include "liblwgeom_topo_internal.h"
#include "lwt_tolerance.h"
#include "lwtree.h"

typedef struct {
	const LWT_TOPOLOGY *topo;
	double snap, removal;
	bool iterate;
	GBOX fetched;
	LWT_ISO_EDGE *edges;
	uint64_t count;
	bool loaded;
} SnapState;

/* A collinear split keeps the unsplit segment for Z/M interpolation.
 * Segments on either side share it until the next bend or removal. */
typedef struct SnapOrigin {
	POINT4D a, b;
	struct SnapOrigin *next;
} SnapOrigin;

typedef struct {
	SnapState *state;
	POINTARRAY *points;
	double tolerance;
	SnapOrigin **origins;
	SnapOrigin *allocated;
} SnapLine;

/* The point comes from the topology for insertion, from the input for
 * removal. Compare squared distances by bounds, resolving overlaps exactly. */
typedef struct {
	POINT2D point;
	const POINTARRAY *segments;
	uint32_t index;
	double lo, hi;
	bool endpoint;
} SnapHit;

static bool
snap_finite(const POINT2D *p)
{ return isfinite(p->x) && isfinite(p->y); }

/* Serialized boxes are rounded to float. Use the coordinates themselves,
 * even for edges beyond FLT_MAX. Never index segments with a NaN endpoint. */
static bool
snap_extent(const POINTARRAY *pa, GBOX *box)
{
	if (_lwt_finite_xy(pa, box))
		return true;

	*box = (GBOX){.xmin = INFINITY, .xmax = -INFINITY, .ymin = INFINITY, .ymax = -INFINITY};
	for (uint32_t i = 0; i < pa->npoints; i++)
	{
		const POINT2D *p = getPoint2d_cp(pa, i);
		if (snap_finite(p))
		{
			GBOX point = _lwt_segment_box(p, p);
			gbox_merge(&point, box);
		}
	}
	return false;
}

static bool
snap_fetch(SnapState *state, GBOX box)
{
	if (state->loaded && gbox_contains_2d(&state->fetched, &box))
		return true;

	if (state->edges)
		_lwt_release_edges(state->edges, state->count);
	state->edges = lwt_be_getEdgeWithinBox2D(state->topo, &box, &state->count, LWT_COL_EDGE_GEOM, 0);
	if (state->count == UINT64_MAX)
	{
		state->edges = NULL;
		lwerror("Backend error: %s", lwt_be_lastErrorMessage(state->topo->be_iface));
		return false;
	}
	if (state->count > LW_MAX_ALLOC_SIZE / sizeof(*state->edges))
	{
		lwerror("Too many topology edges in working extent");
		return false;
	}
	state->fetched = box;
	state->loaded = true;
	for (uint64_t i = 0; i < state->count; ++i)
	{
		LWLINE *edge = state->edges[i].geom;
		LW_ON_INTERRUPT(return false);
		if (!edge)
			continue;
		if (lwline_is_empty(edge))
		{
			lwgeom_drop_bbox(lwline_as_lwgeom(edge));
			continue;
		}
		if (!edge->bbox)
		{
			edge->bbox = gbox_new(0);
			FLAGS_SET_BBOX(edge->flags, 1);
		}
		snap_extent(edge->points, edge->bbox);
	}
	return true;
}

/* A simple topology edge covers AB if a continuous run contains both
 * endpoints and all intervening vertices lie on AB. Use exact incidence
 * here too: a floating point overlay can mistake a shallow V for its chord. */
static bool
snap_covered(const SnapState *state, const SnapHit *hit, uint8_t *cache)
{
	const POINT2D *a = getPoint2d_cp(hit->segments, hit->index);
	const POINT2D *b = getPoint2d_cp(hit->segments, hit->index + 1);
	GBOX box = _lwt_segment_box(a, b);

	for (uint64_t i = 0; i < state->count; ++i)
	{
		const LWLINE *edge = state->edges[i].geom;
		LW_ON_INTERRUPT(return false);
		if (!edge || !edge->bbox || !gbox_contains_2d(edge->bbox, &box))
			continue;
		const POINTARRAY *pa = edge->points;
		bool start = false, end = false;
		/* A run may straddle the closing point of a loop. */
		uint32_t n = pa->npoints - 1;
		uint32_t steps = ptarray_is_closed_2d(pa) ? 2 * n : n;
		for (uint32_t k = 0; k < steps; ++k)
		{
			LW_ON_INTERRUPT(return false);
			uint32_t j = k < n ? k : k - n;
			const POINT2D *c = getPoint2d_cp(pa, j), *d = getPoint2d_cp(pa, j + 1);
			if (!snap_finite(c) || !snap_finite(d))
			{
				lwerror("Covers error: non-finite edge coordinate");
				return false;
			}
			if (!_lwt_box_meets_segment(&box, c, d))
			{
				start = end = false;
				continue;
			}
			start = start || lwt_pt_on_segment_exact(c, d, a);
			end = end || lwt_pt_on_segment_exact(c, d, b);
			if (start && end)
			{
				cache[hit->index] = 2;
				return true;
			}
			if ((start || end) && !lwt_pt_on_segment_exact(a, b, d))
				start = end = false;
		}
	}
	cache[hit->index] = 1;
	return true;
}

/* Evaluate the distance to the current segment, or the fraction along
 * its original straight span when interpolating an inserted vertex. */
static void
snap_project(const SnapHit *hit, const SnapOrigin *origin, mpq_t value)
{
	LWT_SEGMENT_MPQ segment;
	mpq_t x, y;
	_lwt_segment_mpq_init(&segment);
	mpq_inits(x, y, NULL);
	mpq_set_d(x, hit->point.x);
	mpq_set_d(y, hit->point.y);
	if (origin)
	{
		POINT2D a = {origin->a.x, origin->a.y}, b = {origin->b.x, origin->b.y};
		_lwt_segment_mpq_set(&segment, &a, &b);
		_lwt_segment_mpq_dot(&segment, x, y);
		mpq_div(value, segment.dot, segment.ab_len_sqr);
	}
	else
	{
		_lwt_segment_mpq_set(
		    &segment, getPoint2d_cp(hit->segments, hit->index), getPoint2d_cp(hit->segments, hit->index + 1));
		_lwt_segment_mpq_distance2(&segment, x, y, value);
	}
	mpq_clears(x, y, NULL);
	_lwt_segment_mpq_clear(&segment);
}

/* With no second hit the comparison is against the tolerance itself.
 * A squared tolerance can underflow to zero or overflow to infinity. */
static int
snap_distance_cmp(const SnapHit *a, const SnapHit *b, double tolerance)
{
	double limit = tolerance * tolerance;
	double hi = b ? b->hi : nextafter(limit, INFINITY);
	double lo = b ? b->lo : nextafter(limit, -INFINITY);
	if (a->lo > hi)
		return 1;
	if (a->hi < lo)
		return -1;
	if (a->hi == 0 && hi == 0)
		return 0;

	mpq_t da, db;
	mpq_inits(da, db, NULL);
	snap_project(a, NULL, da);
	if (b)
		snap_project(b, NULL, db);
	else
	{
		mpq_set_d(db, tolerance);
		mpq_mul(db, db, db);
	}
	int cmp = mpq_cmp(da, db);
	mpq_clears(da, db, NULL);
	return cmp;
}

static int
snap_point_cmp(POINT4D p, POINT4D q)
{
	const double a[] = {p.x, p.y, p.z, p.m}, b[] = {q.x, q.y, q.z, q.m};
	for (uint32_t i = 0; i < 4; i++)
	{
		if (isnan(a[i]) != isnan(b[i]))
			return isnan(a[i]) ? 1 : -1;
		if (a[i] < b[i] || a[i] > b[i])
			return a[i] < b[i] ? -1 : 1;
	}
	return 0;
}

static bool
snap_segment_first(const POINTARRAY *pa, uint32_t i, uint32_t j)
{
	POINT4D a = getPoint4d(pa, i), b = getPoint4d(pa, i + 1);
	POINT4D c = getPoint4d(pa, j), d = getPoint4d(pa, j + 1);
	bool ab = snap_point_cmp(a, b) < 0, cd = snap_point_cmp(c, d) < 0;
	int cmp = snap_point_cmp(ab ? a : b, cd ? c : d);
	return cmp ? cmp < 0 : snap_point_cmp(ab ? b : a, cd ? d : c) < 0;
}

typedef struct {
	const SnapState *state;
	uint8_t *coverage; /* Only for insertion. 0 unknown, 1 uncovered, 2 covered. */
	double tolerance;
	GBOX window;
	SnapHit best;
} SnapSearch;

static bool
snap_blocked(const SnapSearch *search, const SnapHit *hit, bool *blocked)
{
	*blocked = hit->endpoint;
	if (!*blocked && search->coverage)
	{
		if (!search->coverage[hit->index] && !snap_covered(search->state, hit, search->coverage))
			return false;
		*blocked = search->coverage[hit->index] == 2;
	}
	return true;
}

static bool
snap_consider(SnapSearch *search, const POINTARRAY *pa, uint32_t i)
{
	SnapHit *best = &search->best;
	const POINT2D *p = &best->point;
	const POINT2D *a = getPoint2d_cp(pa, i), *b = getPoint2d_cp(pa, i + 1);
	if (best->endpoint && best->hi == 0)
		return true;
	SnapHit hit = {.segments = pa, .index = i, .point = *p};
	/* An exact endpoint wins every tie, even when its neighbour is NaN. */
	if (P2D_SAME_STRICT(a, p) || P2D_SAME_STRICT(b, p))
	{
		hit.endpoint = true;
		*best = hit;
		return true;
	}
	if (!snap_finite(a) || !snap_finite(b) || !_lwt_box_meets_segment(&search->window, a, b))
		return true;
	if (search->tolerance == 0)
	{
		if (!lwt_pt_on_segment_exact(a, b, p))
			return true;
	}
	else
	{
		double approx;
		_lwt_segment_dist_sqr_bounds(p, a, b, &approx, &hit.lo, &hit.hi);
		if (!best->segments && snap_distance_cmp(&hit, NULL, search->tolerance) > 0)
			return true;
	}
	int cmp = best->segments ? snap_distance_cmp(&hit, best, 0) : -1;
	if (cmp > 0)
		return true;
	hit.endpoint = _lwt_dot_sign_robust(p, a, b) <= 0 || _lwt_dot_sign_robust(p, b, a) <= 0;
	if (!cmp)
	{
		/* Endpoint and covered projections veto a tied insertion, independent
		 * of direction. Pick the same remaining segment on a reversed line. */
		bool blocked;
		if (!snap_blocked(search, best, &blocked))
			return false;
		if (blocked)
			return true;
		if (!snap_blocked(search, &hit, &blocked))
			return false;
		if (!blocked && (!search->coverage || !snap_segment_first(pa, i, best->index)))
			return true;
	}
	*best = hit;
	if (hit.hi < search->tolerance * search->tolerance)
	{
		search->window = _lwt_segment_box(p, p);
		gbox_expand(&search->window, nextafter(sqrt(hit.hi), INFINITY));
	}
	return true;
}

static bool
snap_search(SnapSearch *search, const POINTARRAY *pa, const RECT_NODE *tree)
{
	LW_ON_INTERRUPT(return false);
	if (!tree)
	{
		for (uint32_t i = 1; i < pa->npoints; ++i)
		{
			LW_ON_INTERRUPT(return false);
			if (!snap_consider(search, pa, i - 1))
				return false;
		}
		return true;
	}
	const GBOX *w = &search->window;
	if (tree->xmax < w->xmin || tree->xmin > w->xmax || tree->ymax < w->ymin || tree->ymin > w->ymax)
		return true;
	if (tree->type == RECT_NODE_LEAF_TYPE)
		return snap_consider(search, pa, tree->l.seg_num);
	for (uint32_t i = 0; i < tree->i.num_nodes; i++)
		if (!snap_search(search, pa, tree->i.nodes[i]))
			return false;
	return true;
}

/* Only one vertex can be inserted before its neighbours and distances
 * change. Keep the closest eligible vertex instead of sorting all hits. */
static bool
snap_find_vertex(const SnapLine *line, const GBOX *box, const RECT_NODE *tree, uint8_t *coverage, SnapHit *winner)
{
	const SnapState *state = line->state;
	for (uint64_t i = 0; i < state->count; ++i)
	{
		const LWLINE *edge = state->edges[i].geom;
		LW_ON_INTERRUPT(return false);
		if (!edge || !edge->bbox || edge->points->npoints < 2 || !gbox_overlaps_2d(edge->bbox, box))
			continue;
		for (uint32_t j = 0; j < edge->points->npoints; ++j)
		{
			const POINT2D *p = getPoint2d_cp(edge->points, j);
			LW_ON_INTERRUPT(return false);
			if (!snap_finite(p) || !gbox_contains_point2d(box, p))
				continue;
			SnapSearch search = {.state = state,
					     .coverage = coverage,
					     .tolerance = line->tolerance,
					     .window = _lwt_segment_box(p, p),
					     .best.point = *p};
			gbox_expand(&search.window, line->tolerance);
			if (!snap_search(&search, line->points, tree))
				return false;
			SnapHit *hit = &search.best;
			if (!hit->segments || hit->endpoint)
				continue;
			int cmp = winner->segments ? snap_distance_cmp(hit, winner, 0) : -1;
			if (cmp > 0 ||
			    (!cmp && (p->x > winner->point.x || (p->x == winner->point.x && p->y >= winner->point.y))))
				continue;
			bool blocked;
			if (!snap_blocked(&search, hit, &blocked))
				return false;
			if (!blocked)
				*winner = *hit;
		}
	}
	return true;
}

static bool
snap_insert(SnapLine *line, const SnapHit *hit)
{
	POINTARRAY *pa = line->points;
	uint32_t i = hit->index, n = pa->npoints, capacity = pa->maxpoints;
	POINT4D p = {hit->point.x, hit->point.y, 0, 0};
	SnapOrigin *origin = line->origins ? line->origins[i] : NULL;

	/* Allow the last growth below the allocation limit even if doubling
	 * capacity in ptarray_insert_point would overshoot it. */
	size_t size = ptarray_point_size(pa);
	size_t limit = LW_MAX_ALLOC_SIZE / size;
	if (n >= limit)
	{
		lwerror("TopoSnap point array exceeds maximum allocation size");
		return false;
	}
	if (n == pa->maxpoints && n > limit / 2)
	{
		pa->serialized_pointlist = lwrealloc(pa->serialized_pointlist, limit * size);
		pa->maxpoints = (uint32_t)limit;
	}

	if (FLAGS_GET_ZM(pa->flags))
	{
		SnapOrigin span = origin ? *origin : (SnapOrigin){getPoint4d(pa, i), getPoint4d(pa, i + 1), NULL};
		mpq_t fraction;
		mpq_init(fraction);
		snap_project(hit, &span, fraction);
		if (FLAGS_GET_Z(pa->flags))
			p.z = _lwt_interpolate_ordinate(span.a.z, span.b.z, fraction);
		if (FLAGS_GET_M(pa->flags))
			p.m = _lwt_interpolate_ordinate(span.a.m, span.b.m, fraction);
		mpq_clear(fraction);

		if (!line->state->iterate ||
		    !lwt_pt_on_segment_exact(getPoint2d_cp(pa, i), getPoint2d_cp(pa, i + 1), &hit->point))
			origin = NULL;
		else if (!origin)
		{
			origin = lwalloc(sizeof(*origin));
			*origin = span;
			origin->next = line->allocated;
			line->allocated = origin;
		}
	}

	if (!ptarray_insert_point(pa, &p, i + 1))
		return false;
	if (line->origins)
	{
		if (pa->maxpoints != capacity)
			line->origins = lwrealloc(line->origins, pa->maxpoints * sizeof(*line->origins));
		memmove(line->origins + i + 2, line->origins + i + 1, (n - i - 2) * sizeof(*line->origins));
	}
	else if (origin)
		line->origins = lwalloc0(pa->maxpoints * sizeof(*line->origins));
	if (line->origins)
		line->origins[i] = line->origins[i + 1] = origin;
	return true;
}

static bool
snap_add(SnapLine *line)
{
	do
	{
		POINTARRAY *pa = line->points;
		GBOX box, fetch;
		bool finite = snap_extent(pa, &box);
		if (box.xmin > box.xmax)
			return true;
		fetch = box;
		gbox_expand(&fetch, FP_MAX(line->tolerance, line->state->removal));
		if (!snap_fetch(line->state, fetch))
			return false;
		if (!line->state->count)
			return true;

		gbox_expand(&box, line->tolerance);
		/* For up to 16 segments scanning is cheaper than building a tree.
		 * A NaN bound can hide an entire subtree. */
		RECT_NODE *tree = finite && pa->npoints > 17 ? rect_tree_from_ptarray(pa, LINETYPE) : NULL;
		uint8_t *coverage = lwalloc0(pa->npoints);
		SnapHit winner = {0};
		bool ok = snap_find_vertex(line, &box, tree, coverage, &winner);
		rect_tree_free(tree);
		lwfree(coverage);
		if (!ok || !winner.segments)
			return ok;
		if (!snap_insert(line, &winner))
			return false;
	} while (line->state->iterate);
	return true;
}

typedef struct {
	SnapHit hit;
	uint32_t index;
} SnapRemoval;

/* A ring needs two interior points. Keep the two farthest candidates
 * on hand rather than sorting all the vertices if the ring collapses. */
static bool
snap_further(const SnapRemoval *a, const SnapRemoval *b, const POINTARRAY *pa)
{
	if (!b->index)
		return true;
	int cmp = snap_distance_cmp(&a->hit, &b->hit, 0);
	if (!cmp)
		cmp = snap_point_cmp(getPoint4d(pa, a->index), getPoint4d(pa, b->index));
	return cmp ? cmp > 0 : a->index > b->index;
}

static bool
snap_remove(SnapLine *line, bool ring, bool *remove)
{
	const SnapState *state = line->state;
	POINTARRAY *pa = line->points;
	uint32_t count = 0;
	SnapRemoval keep[2] = {0};

	for (uint32_t i = 1; i + 1 < pa->npoints; i++)
	{
		LW_ON_INTERRUPT(return false);
		const POINT2D *p = getPoint2d_cp(pa, i);
		if (!snap_finite(p))
			continue;
		SnapSearch search = {
		    .state = state, .tolerance = state->removal, .window = _lwt_segment_box(p, p), .best.point = *p};
		gbox_expand(&search.window, state->removal);
		for (uint64_t j = 0; j < state->count; j++)
		{
			LW_ON_INTERRUPT(return false);
			const LWLINE *edge = state->edges[j].geom;
			if (edge && edge->bbox && gbox_overlaps_2d(edge->bbox, &search.window) &&
			    !snap_search(&search, edge->points, NULL))
				return false;
		}
		if (!search.best.segments || search.best.endpoint)
			continue;
		remove[i] = true;
		count++;
		if (ring)
		{
			SnapRemoval candidate = {search.best, i};
			if (snap_further(&candidate, &keep[0], pa))
			{
				keep[1] = keep[0];
				keep[0] = candidate;
			}
			else if (snap_further(&candidate, &keep[1], pa))
				keep[1] = candidate;
		}
	}

	for (uint32_t i = 0; ring && pa->npoints - count < 4; ++i)
	{
		remove[keep[i].index] = false;
		count--;
	}

	/* Compact once. A join across a deleted vertex starts a new segment. */
	uint32_t target = 1;
	for (uint32_t i = 1; i < pa->npoints; i++)
	{
		if (remove[i])
			continue;
		if (line->origins)
			line->origins[target - 1] = remove[i - 1] ? NULL : line->origins[i - 1];
		if (target != i)
		{
			POINT4D p = getPoint4d(pa, i);
			ptarray_set_point4d(pa, target, &p);
		}
		target++;
	}
	pa->npoints = target;
	return true;
}

static bool
snap_passes(SnapLine *line, bool ring)
{
	POINTARRAY *pa = line->points;
	if (line->tolerance < 0)
	{
		GBOX box;
		if (!_lwt_finite_xy(pa, &box))
		{
			lwerror("Invalid derived snap tolerance: %g", NAN);
			return false;
		}
		double scale = FP_MAX(FP_MAX(fabs(box.xmin), fabs(box.xmax)), FP_MAX(fabs(box.ymin), fabs(box.ymax)));
		line->tolerance = FP_MAX(DBL_TRUE_MIN, (scale ? scale : 1.0) * 3.6e-15);
	}

	/* Inserted topology vertices are endpoint hits at distance zero, so
	 * only original vertices can be removed. No state history is needed. */
	do
	{
		if (!snap_add(line))
			return false;
		uint32_t n = pa->npoints;
		uint32_t minimum = ring ? 4 : 2;
		if (line->state->removal < 0 || !line->state->count || n <= minimum)
			return true;
		bool *remove = lwalloc0(n * sizeof(*remove));
		bool ok = snap_remove(line, ring, remove);
		lwfree(remove);
		if (!ok || n == pa->npoints)
			return ok;
	} while (line->state->iterate);
	return true;
}

static bool
snap_array(SnapState *state, POINTARRAY *pa, bool ring)
{
	if (!state || pa->npoints < 2)
		return true;
	SnapLine line = {.state = state, .points = pa, .tolerance = state->snap};
	bool ok = snap_passes(&line, ring);
	while (line.allocated)
	{
		SnapOrigin *next = line.allocated->next;
		lwfree(line.allocated);
		line.allocated = next;
	}
	if (line.origins)
		lwfree(line.origins);
	return ok;
}

/* The usual polygon box only looks at the shell. After independent
 * edits holes may extend past it, especially in Z/M. Merge each axis
 * separately so NaN ordinates cannot erase earlier extrema. */
static void
snap_bounds(const POINTARRAY *pa, bool circular, GBOX *box)
{
	for (uint32_t i = 0; i < pa->npoints; i++)
	{
		POINT4D p = getPoint4d(pa, i);
		gbox_merge_point3d(&(POINT3D){p.x, p.y, p.z}, box);
		if (p.m < box->mmin)
			box->mmin = p.m;
		if (p.m > box->mmax)
			box->mmax = p.m;
		if (circular && i && !(i % 2))
		{
			const POINT2D *a = getPoint2d_cp(pa, i - 2);
			const POINT2D *b = getPoint2d_cp(pa, i - 1);
			const POINT2D *c = getPoint2d_cp(pa, i);
			GBOX arc = *box;
			if (snap_finite(a) && snap_finite(b) && snap_finite(c) &&
			    lw_arc_calculate_gbox_cartesian_2d(a, b, c, &arc))
				gbox_merge(&arc, box);
		}
	}
}

static bool
snap_geom(SnapState *state, LWGEOM *geom, bool ring, GBOX *parent)
{
	LW_ON_INTERRUPT(return false);
	GBOX box = {.flags = lwflags(FLAGS_GET_Z(geom->flags), FLAGS_GET_M(geom->flags), 0),
		    .xmin = INFINITY,
		    .ymin = INFINITY,
		    .zmin = INFINITY,
		    .mmin = INFINITY,
		    .xmax = -INFINITY,
		    .ymax = -INFINITY,
		    .zmax = -INFINITY,
		    .mmax = -INFINITY};
	if (geom->type == LINETYPE)
	{
		POINTARRAY *pa = lwgeom_as_lwline(geom)->points;
		if (!snap_array(state, pa, ring))
			return false;
		snap_bounds(pa, false, &box);
	}
	else if (geom->type == POLYGONTYPE)
	{
		LWPOLY *poly = lwgeom_as_lwpoly(geom);
		for (uint32_t i = 0; i < poly->nrings; i++)
		{
			LW_ON_INTERRUPT(return false);
			if (!snap_array(state, poly->rings[i], true))
				return false;
			snap_bounds(poly->rings[i], false, &box);
		}
	}
	else if (geom->type == CIRCSTRINGTYPE)
		snap_bounds(lwgeom_as_lwcircstring(geom)->points, true, &box);
	else if (geom->type == TRIANGLETYPE)
		snap_bounds(lwgeom_as_lwtriangle(geom)->points, false, &box);
	else if (lwgeom_is_collection(geom))
	{
		LWCOLLECTION *coll = lwgeom_as_lwcollection(geom);
		/* Include every patch ring in the bounds without snapping the surface. */
		if (lwgeom_has_patches(geom))
			state = NULL;
		bool child_ring = geom->type == CURVEPOLYTYPE || (ring && coll->ngeoms == 1);
		for (uint32_t i = 0; i < coll->ngeoms; i++)
			if (!snap_geom(state, coll->geoms[i], child_ring, &box))
				return false;
	}
	else if (!lwgeom_calculate_gbox_cartesian(geom, &box))
		return true;

	lwgeom_drop_bbox(geom);
	if (parent && !gbox_merge(&box, parent))
	{
		/* Siblings with different Z/M flags still contribute XY. */
		parent->xmin = fmin(parent->xmin, box.xmin);
		parent->xmax = fmax(parent->xmax, box.xmax);
		parent->ymin = fmin(parent->ymin, box.ymin);
		parent->ymax = fmax(parent->ymax, box.ymax);
	}
	/* Reading a two-point line without a stored box would let a trailing
	 * NaN overwrite the other endpoint's finite ordinate. */
	if (box.xmin <= box.xmax && box.ymin <= box.ymax && (lwgeom_needs_bbox(geom) || !lwgeom_isfinite(geom)))
	{
		if (box.zmin > box.zmax)
			box.zmin = box.zmax = 0;
		if (box.mmin > box.mmax)
			box.mmin = box.mmax = 0;
		geom->bbox = gbox_copy(&box);
		FLAGS_SET_BBOX(geom->flags, 1);
	}
	return true;
}

LWGEOM *
lwt_TopoSnap(LWT_TOPOLOGY *topo, const LWGEOM *gin, double snap, double removal, bool iterate)
{
	if (!topo || !gin)
	{
		lwerror("NULL argument passed to lwt_TopoSnap");
		return NULL;
	}
	if (!_lwt_IsValidTopoSnapTolerance(snap) || !_lwt_IsValidTopoSnapTolerance(removal))
	{
		lwerror("Tolerance must be -1 or >=0");
		return NULL;
	}
	if (lwgeom_is_empty(gin))
		return lwgeom_clone_deep(gin);
	if (snap < 0)
	{
		if (!isfinite(topo->precision) || topo->precision < 0)
		{
			lwerror("Invalid topology precision: %g", topo->precision);
			return NULL;
		}
		if (topo->precision > 0)
			snap = topo->precision;
	}

	SnapState state = {.topo = topo, .snap = snap, .removal = removal, .iterate = iterate};
	LWGEOM *result = lwgeom_clone_deep(gin);
	bool ok = result && snap_geom(&state, result, false, NULL);
	if (state.edges)
		_lwt_release_edges(state.edges, state.count);
	if (!ok)
	{
		lwgeom_free(result);
		return NULL;
	}
	return result;
}

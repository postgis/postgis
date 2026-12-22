/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 *
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#include <gmp.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "lwt_tolerance.h"

typedef struct {
	LWT_SEGMENT_MPQ source, segment;
	mpq_t tolerance2, parameter, px, py, value, lower, upper;
	size_t initialized;
} LWT_TOLERANCE_MPQ;

typedef struct {
	/* Borrow endpoints so the index and per-call sort context fit
	 * in the same space as the four ordinates in a box. */
	const POINT2D *a, *b;
	size_t index;
	const LWT_SEGMENT_MPQ *source;
} LWT_TOLERANCE_SEGMENT;

typedef struct {
	LWT_TOLERANCE_SEGMENT *segments;
	size_t count;
} LWT_TOLERANCE_SEGMENTS;

typedef struct {
	mpq_t lo, hi;
	const LWT_TOLERANCE_SEGMENT *target;
} LWT_TOLERANCE_INTERVAL;

static bool
_lwt_tolerance_precedes(const POINT2D *a, const POINT2D *b)
{ return a->x < b->x || (a->x == b->x && a->y < b->y); }

static bool
_lwt_tolerance_same(const LWT_TOLERANCE_SEGMENT *s, const LWT_TOLERANCE_SEGMENT *t)
{ return P2D_SAME_STRICT(s->a, t->a) && P2D_SAME_STRICT(s->b, t->b); }

static int
_lwt_tolerance_segment_order(const void *left, const void *right)
{
	const LWT_TOLERANCE_SEGMENT *s = left, *t = right;
	if (!P2D_SAME_STRICT(s->a, t->a))
		return _lwt_tolerance_precedes(s->a, t->a) ? -1 : 1;
	if (!P2D_SAME_STRICT(s->b, t->b))
		return _lwt_tolerance_precedes(s->b, t->b) ? -1 : 1;
	return (s->index > t->index) - (s->index < t->index);
}

/* The first full match, tree shape and budget exhaustion must depend
 * only on the segments. Identical runs already take the minimum one
 * pair per segment in each direction, regardless of their order. */
static bool
_lwt_tolerance_order(LWT_TOLERANCE_SEGMENTS *a, LWT_TOLERANCE_SEGMENTS *b, LWT_TOLERANCE_WORK *work)
{
	if (a->count == b->count)
	{
		size_t i = 0;
		while (i < a->count && _lwt_tolerance_same(&a->segments[i], &b->segments[i]))
		{
			if (!_lwt_tolerance_continue(work))
				return false;
			++i;
		}
		if (i == a->count)
			return true;
	}
	return _lwt_tolerance_sort(a->segments, a->count, sizeof(*a->segments), _lwt_tolerance_segment_order, work) &&
	       _lwt_tolerance_sort(b->segments, b->count, sizeof(*b->segments), _lwt_tolerance_segment_order, work);
}

static bool
_lwt_collect_tolerance_segments(const LWGEOM *geom,
				LWT_TOLERANCE_SEGMENTS *out,
				size_t limit,
				LWT_TOLERANCE_MPQ *q,
				LWT_TOLERANCE_WORK *work,
				uint32_t depth)
{
	if (!geom || depth > 64)
		return false;
	if (geom->type == MULTILINETYPE || geom->type == COLLECTIONTYPE)
	{
		const LWCOLLECTION *collection = (const LWCOLLECTION *)geom;
		for (uint32_t i = 0; i < collection->ngeoms; i++)
		{
			if (!_lwt_tolerance_continue(work) ||
			    !_lwt_collect_tolerance_segments(collection->geoms[i], out, limit, q, work, depth + 1))
				return false;
		}
		return true;
	}
	if (geom->type != LINETYPE)
		return false;

	/* An empty line may carry no point array at all. */
	if (lwline_is_empty((const LWLINE *)geom))
		return true;
	const POINTARRAY *points = ((const LWLINE *)geom)->points;

	/* Preserve a single-point or repeated-point line as a point segment. */
	uint32_t count = points->npoints > 1 ? points->npoints - 1 : 1;
	if (count > limit - out->count)
		return false;
	/* Count both inputs before allocating, including all members of a collection. */
	if (!out->segments)
	{
		out->count += count;
		return true;
	}
	for (uint32_t i = 0; i < count; ++i)
	{
		LWT_TOLERANCE_SEGMENT *segment = &out->segments[out->count];
		/* Keep a consistent direction for matching runs. Starting near
		 * the origin also preserves resolution for optional double
		 * probes near a small endpoint. */
		const POINT2D *a = getPoint2d_cp(points, i);
		const POINT2D *b = getPoint2d_cp(points, points->npoints > 1 ? i + 1 : i);
		if (!_lwt_tolerance_continue(work) || !isfinite(a->x) || !isfinite(a->y) || !isfinite(b->x) ||
		    !isfinite(b->y))
			return false;
		double da = FP_MAX(fabs(a->x), fabs(a->y)), db = FP_MAX(fabs(b->x), fabs(b->y));
		bool reverse = da > db || (da == db && _lwt_tolerance_precedes(b, a));
		segment->a = reverse ? b : a;
		segment->b = reverse ? a : b;
		segment->index = out->count++;
		segment->source = &q->source;
	}
	return true;
}

static void
_lwt_tolerance_mpq_init(LWT_TOLERANCE_MPQ *q, double tolerance)
{
	q->initialized = 0;
	_lwt_segment_mpq_init(&q->source);
	_lwt_segment_mpq_init(&q->segment);
	mpq_inits(q->tolerance2, q->parameter, q->px, q->py, q->value, q->lower, q->upper, NULL);
	mpq_set_d(q->tolerance2, tolerance);
	mpq_mul(q->tolerance2, q->tolerance2, q->tolerance2);
}

static void
_lwt_tolerance_mpq_clear(LWT_TOLERANCE_MPQ *q, LWT_TOLERANCE_INTERVAL *intervals)
{
	for (size_t i = 0; i < q->initialized; ++i)
		mpq_clears(intervals[i].lo, intervals[i].hi, NULL);
	_lwt_segment_mpq_clear(&q->source);
	_lwt_segment_mpq_clear(&q->segment);
	mpq_clears(q->tolerance2, q->parameter, q->px, q->py, q->value, q->lower, q->upper, NULL);
}

void
_lwt_segment_mpq_init(LWT_SEGMENT_MPQ *ws)
{ mpq_inits(ws->ax, ws->ay, ws->ba_x, ws->ba_y, ws->ab_len_sqr, ws->ca_x, ws->ca_y, ws->dot, ws->num, NULL); }

void
_lwt_segment_mpq_clear(LWT_SEGMENT_MPQ *ws)
{ mpq_clears(ws->ax, ws->ay, ws->ba_x, ws->ba_y, ws->ab_len_sqr, ws->ca_x, ws->ca_y, ws->dot, ws->num, NULL); }

void
_lwt_segment_mpq_set(LWT_SEGMENT_MPQ *ws, const POINT2D *a, const POINT2D *b)
{
	mpq_set_d(ws->ax, a->x);
	mpq_set_d(ws->ay, a->y);
	mpq_set_d(ws->ba_x, b->x);
	mpq_set_d(ws->ba_y, b->y);
	mpq_sub(ws->ba_x, ws->ba_x, ws->ax);
	mpq_sub(ws->ba_y, ws->ba_y, ws->ay);
	mpq_mul(ws->num, ws->ba_x, ws->ba_x);
	mpq_mul(ws->ab_len_sqr, ws->ba_y, ws->ba_y);
	mpq_add(ws->ab_len_sqr, ws->ab_len_sqr, ws->num);
}

static void
_lwt_segment_mpq_dot(LWT_SEGMENT_MPQ *ws, const mpq_t x, const mpq_t y)
{
	mpq_sub(ws->ca_x, x, ws->ax);
	mpq_sub(ws->ca_y, y, ws->ay);
	mpq_mul(ws->dot, ws->ca_x, ws->ba_x);
	mpq_mul(ws->num, ws->ca_y, ws->ba_y);
	mpq_add(ws->dot, ws->dot, ws->num);
}

void
_lwt_segment_mpq_distance2(LWT_SEGMENT_MPQ *ws, const mpq_t x, const mpq_t y, mpq_t out)
{
	_lwt_segment_mpq_dot(ws, x, y);
	if (mpq_sgn(ws->dot) > 0)
	{
		if (mpq_cmp(ws->dot, ws->ab_len_sqr) < 0)
		{
			mpq_mul(out, ws->ca_x, ws->ba_y);
			mpq_mul(ws->num, ws->ca_y, ws->ba_x);
			mpq_sub(out, out, ws->num);
			mpq_mul(out, out, out);
			mpq_div(out, out, ws->ab_len_sqr);
			return;
		}
		mpq_sub(ws->ca_x, ws->ca_x, ws->ba_x);
		mpq_sub(ws->ca_y, ws->ca_y, ws->ba_y);
	}
	mpq_mul(out, ws->ca_x, ws->ca_x);
	mpq_mul(ws->num, ws->ca_y, ws->ca_y);
	mpq_add(out, out, ws->num);
}

static bool
_lwt_tolerance_within(LWT_TOLERANCE_MPQ *q, LWT_SEGMENT_MPQ *segment)
{
	_lwt_segment_mpq_distance2(segment, q->px, q->py, q->value);
	return mpq_cmp(q->value, q->tolerance2) <= 0;
}

static bool
_lwt_tolerance_endpoint(LWT_TOLERANCE_MPQ *q, const POINT2D *p, LWT_SEGMENT_MPQ *segment)
{
	mpq_set_d(q->px, p->x);
	mpq_set_d(q->py, p->y);
	return _lwt_tolerance_within(q, segment);
}

/* Convexity certifies everything between feasible samples. Never round
 * the coordinates of S(t), even when t came from a double. */
static void
_lwt_tolerance_interpolate(LWT_TOLERANCE_MPQ *q)
{
	mpq_mul(q->px, q->parameter, q->source.ba_x);
	mpq_add(q->px, q->px, q->source.ax);
	mpq_mul(q->py, q->parameter, q->source.ba_y);
	mpq_add(q->py, q->py, q->source.ay);
}

static void
_lwt_tolerance_sample(LWT_TOLERANCE_MPQ *q, LWT_TOLERANCE_INTERVAL *interval)
{
	_lwt_tolerance_interpolate(q);
	if (_lwt_tolerance_within(q, &q->segment))
	{
		if (mpq_cmp(q->parameter, interval->lo) < 0)
			mpq_set(interval->lo, q->parameter);
		if (mpq_cmp(q->parameter, interval->hi) > 0)
			mpq_set(interval->hi, q->parameter);
	}
}

static bool
_lwt_tolerance_projection(LWT_TOLERANCE_MPQ *q, const POINT2D *p)
{
	LWT_SEGMENT_MPQ *s = &q->source;
	mpq_set_d(q->px, p->x);
	mpq_set_d(q->py, p->y);
	_lwt_segment_mpq_dot(s, q->px, q->py);
	/* Both clamped endpoints have already been tested. This also
	 * excludes a zero-length source before dividing. */
	if (mpq_sgn(s->dot) > 0 && mpq_cmp(s->dot, s->ab_len_sqr) < 0)
	{
		mpq_div(q->parameter, s->dot, s->ab_len_sqr);
		return true;
	}
	return false;
}

/* Recover the original witness only at a gap or a tie. A projection
 * inside the certified interval is feasible by convexity, so it must
 * have passed before probing. A lone crossing has no expanded ends. */
static void
_lwt_tolerance_original_end(LWT_TOLERANCE_MPQ *q, const LWT_TOLERANCE_INTERVAL *interval, bool high, mpq_t end)
{
	if (mpq_equal(interval->lo, interval->hi) || (!high && !mpq_sgn(interval->lo)) ||
	    (high && mpq_cmp_ui(interval->hi, 1, 1) == 0))
	{
		mpq_set(end, high ? interval->hi : interval->lo);
		return;
	}
	mpq_set_ui(end, high ? 0 : 1, 1);
	const POINT2D *points[] = {interval->target->a, interval->target->b};
	for (uint32_t i = 0; i < 2; ++i)
	{
		if (_lwt_tolerance_projection(q, points[i]) && mpq_cmp(q->parameter, interval->lo) >= 0 &&
		    mpq_cmp(q->parameter, interval->hi) <= 0 &&
		    (high ? mpq_cmp(q->parameter, end) > 0 : mpq_cmp(q->parameter, end) < 0))
			mpq_set(end, q->parameter);
	}
}

/* A slot may already own GMP storage from a previous source segment. */
static LWT_TOLERANCE_INTERVAL *
_lwt_tolerance_slot(LWT_TOLERANCE_MPQ *q, LWT_TOLERANCE_INTERVAL *intervals, size_t i)
{
	LWT_TOLERANCE_INTERVAL *slot = &intervals[i];
	if (i == q->initialized)
	{
		mpq_inits(slot->lo, slot->hi, NULL);
		++q->initialized;
	}
	return slot;
}

static void
_lwt_tolerance_interval(LWT_TOLERANCE_MPQ *q,
			LWT_TOLERANCE_INTERVAL *interval,
			const LWT_TOLERANCE_SEGMENT *t,
			bool start_within,
			bool end_within)
{
	interval->target = t;
	mpq_set_ui(interval->lo, start_within ? 0 : 1, 1);
	mpq_set_ui(interval->hi, end_within ? 1 : 0, 1);
	if (_lwt_tolerance_projection(q, t->a))
		_lwt_tolerance_sample(q, interval);
	if (_lwt_tolerance_projection(q, t->b))
		_lwt_tolerance_sample(q, interval);

	/* Disjoint pieces can have overlapping capsules. Probe just beyond
	 * the projections, retaining only exact witnesses. mpq_get_d rounds
	 * toward zero, so the lower candidate may already be outside. */
	if (mpq_sgn(q->tolerance2) && mpq_cmp(interval->lo, interval->hi) <= 0)
	{
		if (mpq_sgn(interval->lo))
		{
			double lo = mpq_get_d(interval->lo);
			mpq_set_d(q->parameter, lo);
			if (mpq_equal(q->parameter, interval->lo))
				mpq_set_d(q->parameter, nextafter(lo, 0));
			_lwt_tolerance_sample(q, interval);
		}
		if (mpq_cmp_ui(interval->hi, 1, 1) < 0)
		{
			mpq_set_d(q->parameter, nextafter(mpq_get_d(interval->hi), 1));
			_lwt_tolerance_sample(q, interval);
		}
	}
}

typedef struct {
	double xmin, ymin, xmax, ymax;
} LWT_TOLERANCE_BOX;

static LWT_TOLERANCE_BOX
_lwt_tolerance_box(const LWT_TOLERANCE_SEGMENT *s)
{
	return (LWT_TOLERANCE_BOX){
	    FP_MIN(s->a->x, s->b->x), FP_MIN(s->a->y, s->b->y), FP_MAX(s->a->x, s->b->x), FP_MAX(s->a->y, s->b->y)};
}

/* Each internal node owns the unique gap between its halves,
 * so n segments need only n-1 boxes. */
static bool
_lwt_tolerance_index(const LWT_TOLERANCE_SEGMENT *segments,
		     LWT_TOLERANCE_BOX *boxes,
		     size_t lo,
		     size_t hi,
		     LWT_TOLERANCE_WORK *work,
		     LWT_TOLERANCE_BOX *out)
{
	if (!_lwt_tolerance_continue(work))
		return false;
	if (hi - lo == 1)
	{
		*out = _lwt_tolerance_box(&segments[lo]);
		return true;
	}
	size_t mid = (lo + hi) / 2;
	LWT_TOLERANCE_BOX a, b;
	if (!_lwt_tolerance_index(segments, boxes, lo, mid, work, &a) ||
	    !_lwt_tolerance_index(segments, boxes, mid, hi, work, &b))
		return false;
	boxes[mid] = (LWT_TOLERANCE_BOX){
	    FP_MIN(a.xmin, b.xmin), FP_MIN(a.ymin, b.ymin), FP_MAX(a.xmax, b.xmax), FP_MAX(a.ymax, b.ymax)};
	*out = boxes[mid];
	return true;
}

typedef struct {
	const LWT_TOLERANCE_SEGMENT *segments;
	LWT_TOLERANCE_BOX *boxes;
	LWT_TOLERANCE_BOX query;
	LWT_TOLERANCE_INTERVAL *intervals;
	size_t count;
	LWT_TOLERANCE_WORK *work;
} LWT_TOLERANCE_SEARCH;

/* Store candidates in the same buffer as the intervals. Each pair
 * produces at most one interval, so writes never overtake reads. */
static bool
_lwt_tolerance_candidates(LWT_TOLERANCE_SEARCH *search, size_t lo, size_t hi)
{
	LWT_TOLERANCE_WORK *work = search->work;
	if (!work->boxes || !_lwt_tolerance_continue(work))
		return false;
	--work->boxes;
	size_t mid = (lo + hi) / 2;
	LWT_TOLERANCE_BOX box = hi - lo == 1 ? _lwt_tolerance_box(&search->segments[lo]) : search->boxes[mid];
	const LWT_TOLERANCE_BOX *q = &search->query;
	if (box.xmax < q->xmin || box.xmin > q->xmax || box.ymax < q->ymin || box.ymin > q->ymax)
		return true;
	if (hi - lo == 1)
	{
		search->intervals[search->count++].target = &search->segments[lo];
		return true;
	}
	return _lwt_tolerance_candidates(search, lo, mid) && _lwt_tolerance_candidates(search, mid, hi);
}

/* A one-ULP probe can make distinct projections coincide. At either
 * edge prefer the original projection nearest the uncovered gap.
 * Both targets project onto the same source throughout a sort. */
static int
_lwt_tolerance_edge_compare(const LWT_TOLERANCE_INTERVAL *a, const LWT_TOLERANCE_INTERVAL *b, bool high)
{
	int order = high ? mpq_cmp(a->hi, b->hi) : mpq_cmp(a->lo, b->lo);
	if (order || _lwt_tolerance_same(a->target, b->target))
		return order;
	const LWT_TOLERANCE_SEGMENT *s = a->target, *t = b->target;
	const LWT_SEGMENT_MPQ *source = s->source;
	/* On an axis-aligned source, equal axial coordinates give identical
	 * projections. The same sampled range then selects the same ends. */
	if (((!mpq_sgn(source->ba_y) && s->a->x == t->a->x && s->b->x == t->b->x) ||
	     (!mpq_sgn(source->ba_x) && s->a->y == t->a->y && s->b->y == t->b->y)) &&
	    mpq_equal(a->lo, b->lo) && mpq_equal(a->hi, b->hi))
		return 0;

	/* Borrow only the constant source coefficients. Projection scratch
	 * belongs to this comparison, never to the search or its keys. */
	LWT_TOLERANCE_MPQ q = {.source = *source};
	LWT_SEGMENT_MPQ *v = &q.source;
	mpq_inits(v->ca_x, v->ca_y, v->dot, v->num, q.px, q.py, q.parameter, q.lower, q.upper, NULL);
	_lwt_tolerance_original_end(&q, a, high, q.lower);
	_lwt_tolerance_original_end(&q, b, high, q.upper);
	order = mpq_cmp(q.lower, q.upper);
	mpq_clears(v->ca_x, v->ca_y, v->dot, v->num, q.px, q.py, q.parameter, q.lower, q.upper, NULL);
	return order;
}

static int
_lwt_tolerance_interval_compare(const void *left, const void *right)
{
	const LWT_TOLERANCE_INTERVAL *a = left, *b = right;
	int order = _lwt_tolerance_edge_compare(a, b, false);
	if (!order)
		order = _lwt_tolerance_edge_compare(b, a, true);
	return order ? order : _lwt_tolerance_segment_order(a->target, b->target);
}

static void
_lwt_tolerance_cross(const LWT_SEGMENT_MPQ *s, LWT_SEGMENT_MPQ *t, mpq_t cross)
{
	mpq_mul(cross, s->ba_x, t->ba_y);
	mpq_mul(t->num, s->ba_y, t->ba_x);
	mpq_sub(cross, cross, t->num);
}

/* With no passing endpoint or projection, the only remaining closest
 * approach is an interior crossing. Solve S + t D = T + u E by taking
 * cross products with E and D. Parallel and point segments need no probe. */
static bool
_lwt_tolerance_crossing(LWT_TOLERANCE_MPQ *q)
{
	LWT_SEGMENT_MPQ *s = &q->source, *t = &q->segment;
	_lwt_tolerance_cross(s, t, q->value);
	if (!mpq_sgn(q->value))
		return false;
	mpq_sub(q->px, t->ax, s->ax);
	mpq_sub(q->py, t->ay, s->ay);
	const LWT_SEGMENT_MPQ *directions[] = {s, t};
	for (uint32_t i = 0; i < 2; ++i)
	{
		const LWT_SEGMENT_MPQ *d = directions[i];
		mpq_mul(q->parameter, q->px, d->ba_y);
		mpq_mul(t->num, q->py, d->ba_x);
		mpq_sub(q->parameter, q->parameter, t->num);
		mpq_div(q->parameter, q->parameter, q->value);
		if (mpq_sgn(q->parameter) <= 0 || mpq_cmp_ui(q->parameter, 1, 1) >= 0)
			return false;
	}
	return true;
}

/* Try the end of the prefix or the start of the suffix first. A
 * shorter sampled interval can still have the longer capsule. */
static const LWT_TOLERANCE_INTERVAL *
_lwt_tolerance_reaches(LWT_TOLERANCE_MPQ *q,
		       const LWT_TOLERANCE_INTERVAL *intervals,
		       size_t count,
		       const LWT_TOLERANCE_INTERVAL *first,
		       LWT_TOLERANCE_WORK *work)
{
	const LWT_TOLERANCE_INTERVAL *candidate = first;
	for (size_t i = 0; i < count; ++i)
	{
		if (!work->pairs || !work->refinement || !_lwt_tolerance_continue(work))
			return NULL;
		--work->pairs;
		--work->refinement;
		const LWT_TOLERANCE_SEGMENT *t = candidate->target;
		_lwt_segment_mpq_set(&q->segment, t->a, t->b);
		if (_lwt_tolerance_within(q, &q->segment))
			return candidate;
		if (++candidate == intervals + count)
			candidate = intervals;
	}
	return NULL;
}

/* Along S(t) = A + tD, squared distance minus squared tolerance has
 * leading coefficient |D|^2 for an endpoint, (D x E)^2 / |E|^2 for
 * the interior of a segment with direction E. Scale the latter to
 * match the former without changing the sign or the roots. */
static void
_lwt_tolerance_residual(LWT_TOLERANCE_MPQ *q, const LWT_TOLERANCE_SEGMENT *target, mpq_t residual)
{
	LWT_SEGMENT_MPQ *s = &q->source, *t = &q->segment;
	_lwt_segment_mpq_set(t, target->a, target->b);
	_lwt_segment_mpq_distance2(t, q->px, q->py, residual);
	mpq_sub(residual, residual, q->tolerance2);
	if (mpq_sgn(t->dot) <= 0 || mpq_cmp(t->dot, t->ab_len_sqr) >= 0)
		return;
	_lwt_tolerance_cross(s, t, t->dot);
	if (!mpq_sgn(t->dot))
		return;
	mpq_mul(t->dot, t->dot, t->dot);
	mpq_mul(t->num, s->ab_len_sqr, t->ab_len_sqr);
	mpq_mul(residual, residual, t->num);
	mpq_div(residual, residual, t->dot);
}

/* The closest point switches at (S(t) - P) . E = 0 for either
 * endpoint P. Only switches inside the last bracket need a probe. */
static bool
_lwt_tolerance_switch(LWT_TOLERANCE_MPQ *q, const LWT_TOLERANCE_SEGMENT *target, bool end)
{
	LWT_SEGMENT_MPQ *s = &q->source, *t = &q->segment;
	_lwt_segment_mpq_set(t, target->a, target->b);
	mpq_mul(q->value, s->ba_x, t->ba_x);
	mpq_mul(t->num, s->ba_y, t->ba_y);
	mpq_add(q->value, q->value, t->num);
	if (!mpq_sgn(q->value))
		return false;
	_lwt_segment_mpq_dot(t, s->ax, s->ay);
	if (end)
		mpq_sub(q->parameter, t->ab_len_sqr, t->dot);
	else
		mpq_neg(q->parameter, t->dot);
	mpq_div(q->parameter, q->parameter, q->value);
	return true;
}

/* On fixed features with nonzero quadratic terms the difference of
 * scaled residuals is affine. Its zero gives a rational witness even
 * for a single contact off the bisection grid. Always verify the
 * witness, since the two capsules may still be disjoint. */
static bool
_lwt_tolerance_contact(LWT_TOLERANCE_MPQ *q,
		       const LWT_TOLERANCE_INTERVAL *left,
		       const LWT_TOLERANCE_INTERVAL *right,
		       LWT_TOLERANCE_WORK *work)
{
	/* Borrow the four source scratch values. Narrow a private copy of
	 * the bracket so other pairs can still try the full interval. */
	mpq_ptr lo = q->source.dot, hi = q->source.num;
	mpq_set(lo, q->lower);
	mpq_set(hi, q->upper);
	const LWT_TOLERANCE_SEGMENT *targets[] = {left->target, right->target};
	for (uint32_t i = 0; i < 4; ++i)
	{
		if (!_lwt_tolerance_switch(q, targets[i / 2], i % 2) || mpq_cmp(q->parameter, lo) <= 0 ||
		    mpq_cmp(q->parameter, hi) >= 0)
			continue;
		_lwt_tolerance_interpolate(q);
		bool a = _lwt_tolerance_reaches(q, left, 1, left, work);
		bool b = _lwt_tolerance_reaches(q, right, 1, right, work);
		if (a == b)
			return a;
		mpq_set(a ? lo : hi, q->parameter);
	}

	/* The quarter points lie strictly inside the same pair of
	 * features even when a bracket end is a switch. */
	mpq_add(q->value, lo, hi);
	mpq_div_2exp(q->value, q->value, 1);
	mpq_add(lo, lo, q->value);
	mpq_div_2exp(lo, lo, 1);
	mpq_add(hi, hi, q->value);
	mpq_div_2exp(hi, hi, 1);
	mpq_ptr delta[] = {q->source.ca_x, q->source.ca_y};
	for (uint32_t i = 0; i < 2; ++i)
	{
		mpq_set(q->parameter, i ? hi : lo);
		_lwt_tolerance_interpolate(q);
		_lwt_tolerance_residual(q, left->target, delta[i]);
		_lwt_tolerance_residual(q, right->target, q->value);
		mpq_sub(delta[i], delta[i], q->value);
	}
	mpq_sub(q->value, delta[0], delta[1]);
	if (!mpq_sgn(q->value))
		return false;
	mpq_sub(q->parameter, hi, lo);
	mpq_mul(q->parameter, q->parameter, delta[0]);
	mpq_div(q->parameter, q->parameter, q->value);
	mpq_add(q->parameter, q->parameter, lo);
	if (mpq_cmp(q->parameter, q->lower) < 0 || mpq_cmp(q->parameter, q->upper) > 0)
		return false;
	_lwt_tolerance_interpolate(q);
	return _lwt_tolerance_reaches(q, left, 1, left, work) && _lwt_tolerance_reaches(q, right, 1, right, work);
}

/* The sorted samples leave a gap with all left witnesses at or below
 * lower and all right witnesses at or above upper. Convexity extends
 * either side to a passing midpoint. A shared midpoint closes the gap,
 * a miss on both sides disproves coverage. Bound denominator growth to
 * 64 halvings of the original gap, even at tangency. */
static bool
_lwt_tolerance_bridge(LWT_TOLERANCE_MPQ *q,
		      const LWT_TOLERANCE_INTERVAL *intervals,
		      size_t count,
		      size_t split,
		      const LWT_TOLERANCE_INTERVAL *last,
		      LWT_TOLERANCE_WORK *work)
{
	/* Unequal probe steps can move a rational tangency off the
	 * bisection grid. Try the original midpoint before that grid.
	 * Even if a probe has passed it, it is between the original
	 * witnesses, so a pass on both sides still joins the intervals. */
	_lwt_tolerance_original_end(q, last, true, q->lower);
	_lwt_tolerance_original_end(q, &intervals[split], false, q->upper);
	mpq_add(q->value, q->lower, q->upper);
	mpq_set(q->lower, last->hi);
	mpq_set(q->upper, intervals[split].lo);
	/* The intervals covering the bracket can change as it narrows.
	 * The last projection need not have the farthest-reaching cap. */
	const LWT_TOLERANCE_INTERVAL *lower = last, *upper = &intervals[split];
	for (uint32_t i = 0; i <= 64; ++i)
	{
		mpq_add(q->parameter, q->lower, q->upper);
		if (!i)
		{
			if (mpq_equal(q->parameter, q->value))
				continue;
			mpq_set(q->parameter, q->value);
		}
		mpq_div_2exp(q->parameter, q->parameter, 1);
		_lwt_tolerance_interpolate(q);
		const LWT_TOLERANCE_INTERVAL *left = _lwt_tolerance_reaches(q, intervals, split, last, work);
		const LWT_TOLERANCE_INTERVAL *right =
		    _lwt_tolerance_reaches(q, intervals + split, count - split, intervals + split, work);
		if (left && right)
			return true;
		if (!left && !right)
			return false;
		if (!i)
			continue;
		if (left)
			lower = left;
		else
			upper = right;
		mpq_set(left ? q->lower : q->upper, q->parameter);
	}

	/* The first segment covering a probe can fall short of contact
	 * by less than the bracket width. Try the observed pair first,
	 * then the remaining pairs within the shared refinement budget. */
	const LWT_TOLERANCE_INTERVAL *left = lower, *right = upper;
	for (size_t i = 0; i < split; ++i)
	{
		for (size_t j = split; j < count; ++j)
		{
			if (work->pairs < 4 || work->refinement < 4 || !_lwt_tolerance_continue(work))
				return false;
			work->pairs -= 4;
			work->refinement -= 4;
			if (_lwt_tolerance_contact(q, left, right, work))
				return true;
			if (++right == intervals + count)
				right = intervals + split;
		}
		if (++left == intervals + split)
			left = intervals;
	}
	return false;
}

/* Both source endpoints have already been tested. Only interior gaps
 * can benefit from a crossing or a longer interval. Keep empty intervals
 * (lo=1, hi=0) at the end until a gap actually needs those targets. */
static bool
_lwt_tolerance_covered(LWT_TOLERANCE_MPQ *q, LWT_TOLERANCE_SEARCH *search, size_t count)
{
	LWT_TOLERANCE_WORK *work = search->work;
	LWT_TOLERANCE_INTERVAL *intervals = search->intervals;
	size_t candidates = search->count;
	if (!intervals || count == 0)
		return false;
	/* Only a union needs these intervals. Charging provisional ones
	 * before a later full match can exhaust the shared allowance in
	 * just one argument order. Charge one build and one sort here. */
	uint64_t cost = count;
	for (size_t level = count; level > 1; level = (level + 1) / 2)
		cost += count;
	if (work->intervals < cost)
		return false;
	work->intervals -= cost;
	if (!_lwt_tolerance_sort(intervals, count, sizeof(*intervals), _lwt_tolerance_interval_compare, work))
		return false;
	for (;;)
	{
		const LWT_TOLERANCE_INTERVAL *last = NULL;
		bool ready = true;
		for (size_t j = 0; j < count; ++j)
		{
			if (!_lwt_tolerance_continue(work))
				return false;
			const LWT_TOLERANCE_INTERVAL *current = &intervals[j];
			if (!last && mpq_sgn(current->lo))
				return false;
			if (last && mpq_cmp(current->lo, last->hi) > 0)
			{
				if (count < candidates)
				{
					ready = false;
					break;
				}
				if (!_lwt_tolerance_bridge(q, intervals, count, j, last, work))
					return false;
			}
			if (!last || _lwt_tolerance_edge_compare(current, last, true) > 0)
				last = current;
		}
		if (ready)
			return last && mpq_cmp_ui(last->hi, 1, 1) == 0;

		/* Each unrepresented pair needs at most one new witness. Restart
		 * the union once because a crossing can precede the first gap. */
		for (size_t k = count; k < candidates; ++k)
		{
			if (!work->pairs || !_lwt_tolerance_continue(work))
				return false;
			--work->pairs;
			const LWT_TOLERANCE_SEGMENT *t = intervals[k].target;
			_lwt_segment_mpq_set(&q->segment, t->a, t->b);
			if (!_lwt_tolerance_crossing(q))
				continue;
			/* Charge one build and at most count moves. The prefix is
			 * already sorted, even when several crossings survive. */
			if (work->refinement <= count)
				return false;
			work->refinement -= count + 1;
			intervals[count].target = t;
			_lwt_tolerance_sample(q, &intervals[count]);
			size_t pos = count;
			while (pos)
			{
				if (!_lwt_tolerance_continue(work))
					return false;
				if (_lwt_tolerance_interval_compare(&intervals[pos - 1], &intervals[count]) <= 0)
					break;
				--pos;
			}
			LWT_TOLERANCE_INTERVAL interval = intervals[count];
			if (pos < count)
				memmove(intervals + pos + 1, intervals + pos, (count - pos) * sizeof(interval));
			intervals[pos] = interval;
			++count;
		}
		candidates = count;
	}
}

static bool
_lwt_tolerance_direction(const LWT_TOLERANCE_SEGMENTS *source,
			 const LWT_TOLERANCE_SEGMENTS *target,
			 double tolerance,
			 LWT_TOLERANCE_WORK *work,
			 LWT_TOLERANCE_BOX *boxes,
			 LWT_TOLERANCE_INTERVAL *intervals,
			 LWT_TOLERANCE_MPQ *q)
{
	LWT_TOLERANCE_SEARCH search = {
	    .segments = target->segments, .boxes = boxes, .intervals = intervals, .work = work};
	bool ready = false;
	size_t next = 0;
	for (size_t i = 0; i < source->count; i++)
	{
		if (!_lwt_tolerance_continue(work))
			return false;
		const LWT_TOLERANCE_SEGMENT *s = &source->segments[i];
		/* Equal endpoints imply overlapping boxes on both axes. Try only
		 * that pair, even when a split shifted the matching run. */
		if (boxes && next < target->count && _lwt_tolerance_same(s, &target->segments[next]))
		{
			intervals[0].target = &target->segments[next];
			search.count = 1;
		}
		else if (boxes)
		{
			if (!ready)
			{
				if (!_lwt_tolerance_index(target->segments, boxes, 0, target->count, work, &boxes[0]))
					return false;
				ready = true;
			}
			LWT_TOLERANCE_BOX b = _lwt_tolerance_box(s);
			/* Separation on either axis bounds Euclidean distance below.
			 * One nextafter outwards encloses the exact sum or difference
			 * after its single rounding, including overflow to infinity.
			 * Every surviving pair goes to the rational predicate. */
			search.query = (LWT_TOLERANCE_BOX){nextafter(b.xmin - tolerance, -INFINITY),
							   nextafter(b.ymin - tolerance, -INFINITY),
							   nextafter(b.xmax + tolerance, INFINITY),
							   nextafter(b.ymax + tolerance, INFINITY)};
			search.count = 0;
			if (!_lwt_tolerance_candidates(&search, 0, target->count))
				return false;
		}
		else
			search.count = target->count;

		size_t count = 0;
		bool covered = false;
		for (size_t j = 0; j < search.count; j++)
		{
			if (!work->pairs || !_lwt_tolerance_continue(work))
				return false;
			--work->pairs;
			const LWT_TOLERANCE_SEGMENT *t = boxes ? intervals[j].target : &target->segments[j];
			_lwt_segment_mpq_set(&q->segment, t->a, t->b);
			bool start_within = _lwt_tolerance_endpoint(q, s->a, &q->segment);
			bool end_within = _lwt_tolerance_endpoint(q, s->b, &q->segment);
			if (start_within && end_within)
			{
				next = t - target->segments + 1;
				covered = true;
				break;
			}
			/* Matching runs need neither source projections nor interval
			 * storage. Reuse initialized rationals across both directions. */
			if (j == 0)
				_lwt_segment_mpq_set(&q->source, s->a, s->b);
			LWT_TOLERANCE_INTERVAL *interval = _lwt_tolerance_slot(q, intervals, j);
			_lwt_tolerance_interval(q, interval, t, start_within, end_within);
			if (mpq_cmp(interval->lo, interval->hi) <= 0)
			{
				/* Keep passing intervals first, without losing targets
				 * whose only witness may be a transverse crossing. */
				if (j != count)
				{
					LWT_TOLERANCE_INTERVAL tmp = intervals[count];
					intervals[count] = *interval;
					*interval = tmp;
				}
				++count;
			}
		}
		if (!covered && !_lwt_tolerance_covered(q, &search, count))
			return false;
	}
	return true;
}

/* A finite union of segments can cover a nonzero segment only through
 * intervals on its supporting line. Other lines contribute at most
 * isolated points. Order the nonvertical lines by exact slope and
 * intercept, then verticals by X, then isolated points by XY. */
static int
_lwt_tolerance_line_compare(const void *left, const void *right)
{
	const LWT_TOLERANCE_INTERVAL *a = left, *b = right;
	const LWT_TOLERANCE_SEGMENT *s = a->target, *t = b->target;
	bool vertical = s->a->x == s->b->x, other_vertical = t->a->x == t->b->x;
	if (vertical != other_vertical)
		return vertical ? 1 : -1;
	if (vertical)
	{
		bool point = s->a->y == s->b->y, other_point = t->a->y == t->b->y;
		if (point != other_point)
			return point ? 1 : -1;
	}
	int slope = mpq_cmp(a->lo, b->lo);
	return slope ? slope : mpq_cmp(a->hi, b->hi);
}

static int
_lwt_tolerance_run_compare(const void *left, const void *right)
{
	const LWT_TOLERANCE_INTERVAL *a = left, *b = right;
	int line = _lwt_tolerance_line_compare(a, b);
	return line ? line : _lwt_tolerance_segment_order(a->target, b->target);
}

/* Reuse the two rational slots as line keys and the idle box buffer
 * for the sorted union. Both are already sized for the longer input. */
static bool
_lwt_tolerance_union(LWT_TOLERANCE_SEGMENTS *set,
		     LWT_TOLERANCE_MPQ *q,
		     LWT_TOLERANCE_INTERVAL *keys,
		     LWT_TOLERANCE_SEGMENT *runs,
		     LWT_TOLERANCE_WORK *work)
{
	for (size_t i = 0; i < set->count; ++i)
	{
		if (!_lwt_tolerance_continue(work))
			return false;
		LWT_TOLERANCE_SEGMENT *s = &set->segments[i];
		if (_lwt_tolerance_precedes(s->b, s->a))
		{
			const POINT2D *start = s->a;
			s->a = s->b;
			s->b = start;
		}
		LWT_TOLERANCE_INTERVAL *key = _lwt_tolerance_slot(q, keys, i);
		key->target = s;
		if (s->a->x == s->b->x)
		{
			mpq_set_d(key->lo, s->a->x);
			mpq_set_d(key->hi, s->a->y == s->b->y ? s->a->y : 0);
		}
		else
		{
			LWT_SEGMENT_MPQ *v = &q->segment;
			_lwt_segment_mpq_set(v, s->a, s->b);
			mpq_div(key->lo, v->ba_y, v->ba_x);
			mpq_mul(key->hi, key->lo, v->ax);
			mpq_sub(key->hi, v->ay, key->hi);
		}
	}
	if (!_lwt_tolerance_sort(keys, set->count, sizeof(*keys), _lwt_tolerance_run_compare, work))
		return false;
	size_t count = 0;
	for (size_t i = 0; i < set->count; ++i)
	{
		if (!_lwt_tolerance_continue(work))
			return false;
		const LWT_TOLERANCE_SEGMENT *s = keys[i].target;
		if (!i || _lwt_tolerance_line_compare(&keys[i - 1], &keys[i]) ||
		    _lwt_tolerance_precedes(runs[count - 1].b, s->a))
			runs[count++] = *s;
		else if (_lwt_tolerance_precedes(runs[count - 1].b, s->b))
			runs[count - 1].b = s->b;
	}
	memcpy(set->segments, runs, count * sizeof(*runs));
	set->count = count;
	return true;
}

static bool
_lwt_tolerance_equal(LWT_TOLERANCE_SEGMENTS *a,
		     LWT_TOLERANCE_SEGMENTS *b,
		     LWT_TOLERANCE_MPQ *q,
		     LWT_TOLERANCE_INTERVAL *keys,
		     void *scratch,
		     LWT_TOLERANCE_WORK *work)
{
	_Static_assert(sizeof(LWT_TOLERANCE_SEGMENT) <= sizeof(LWT_TOLERANCE_BOX), "segment scratch space");
	if (!_lwt_tolerance_union(a, q, keys, scratch, work) || !_lwt_tolerance_union(b, q, keys, scratch, work))
		return false;

	/* Canonical runs must agree exactly. Extra point components may
	 * lie anywhere on those runs, including in their interiors. */
	size_t i = 0;
	while (i < a->count && i < b->count)
	{
		const LWT_TOLERANCE_SEGMENT *s = &a->segments[i], *t = &b->segments[i];
		if (!_lwt_tolerance_continue(work))
			return false;
		if (!_lwt_tolerance_same(s, t))
			break;
		++i;
	}
	work->boxes = UINT64_MAX;
	const LWT_TOLERANCE_SEGMENTS *sets[] = {a, b};
	for (uint32_t side = 0; side < 2; ++side)
	{
		LWT_TOLERANCE_SEGMENTS rest = {sets[side]->segments + i, sets[side]->count - i};
		if (rest.count && (!P2D_SAME_STRICT(rest.segments->a, rest.segments->b) ||
				   !_lwt_tolerance_direction(&rest, sets[1 - side], 0, work, scratch, keys, q)))
			return false;
	}
	return true;
}

size_t
_lwt_tolerance_segment_limit(uint64_t max_segment_pairs)
{
	const size_t limit = LW_MAX_ALLOC_SIZE / sizeof(LWT_TOLERANCE_INTERVAL);
	return max_segment_pairs > limit ? limit : (size_t)max_segment_pairs;
}

static bool
_lwt_linework_check(const LWGEOM *input,
		    const LWGEOM *trial,
		    double tolerance,
		    uint64_t max_segment_pairs,
		    bool indexed)
{
	LWT_TOLERANCE_SEGMENTS source = {0}, target = {0};
	bool certified = false;
	LWT_TOLERANCE_MPQ q;
	LWT_TOLERANCE_WORK work = {.pairs = max_segment_pairs};

	size_t limit = _lwt_tolerance_segment_limit(max_segment_pairs);
	/* Each segment needs at least one pair in its own direction.
	 * The first count is bounded by the budget, so subtraction is safe. */
	bool collected = _lwt_tolerance_continue(&work) && isfinite(tolerance) && tolerance >= 0 &&
			 _lwt_collect_tolerance_segments(input, &source, limit, &q, &work, 0) &&
			 _lwt_collect_tolerance_segments(trial, &target, limit, &q, &work, 0) &&
			 target.count <= max_segment_pairs - source.count;
	size_t capacity = FP_MAX(source.count, target.count);
	if (collected && source.count && target.count)
	{
		source.segments = lwalloc(source.count * sizeof(*source.segments));
		if (source.segments)
			target.segments = lwalloc(target.count * sizeof(*target.segments));
		source.count = target.count = 0;
		collected = target.segments && _lwt_collect_tolerance_segments(input, &source, limit, &q, &work, 0) &&
			    _lwt_collect_tolerance_segments(trial, &target, limit, &q, &work, 0);
	}
	if (collected && source.count && target.count)
	{
		/*
		 * For each target segment, exact feasible samples on a source segment
		 * define an INNER interval: the target's closed tolerance capsule is
		 * convex. Covering [0,1] by these intervals proves that every point on
		 * the source segment is within tolerance. Exact vertex projections
		 * let adjacent pieces meet even at non-dyadic parameters such as 3/5.
		 * Repeating in both directions certifies the symmetric continuous bound.
		 * Gaps or exhausted work mean unproved, not necessarily too far apart.
		 */
		/* Allocate before acquiring GMP storage. */
		LWT_TOLERANCE_INTERVAL *intervals = lwalloc(capacity * sizeof(*intervals));
		LWT_TOLERANCE_BOX *boxes = intervals && indexed ? lwalloc(capacity * sizeof(*boxes)) : NULL;
		/* The interval limit bounds both allocations, including segment sorts. */
		_Static_assert(sizeof(*source.segments) <= sizeof(*intervals), "sort scratch space");
		if (intervals && (!indexed || boxes))
			work.scratch = lwalloc(capacity * sizeof(*intervals));
		uint64_t n = source.count + target.count;
		/* Across both directions one build and sort per target list
		 * costs at most n * (1 + levels). Separately reserve n for
		 * one crossing insertion per direction and n + 128 for midpoint
		 * tests (one scan and 64 halvings on both sides). Dense sorts
		 * cannot spend the refinement reserve. Both floors are 2048. */
		uint64_t levels = 0;
		for (size_t level = capacity; level; level >>= 1)
			++levels;
		work.boxes = 8 * n * levels;
		work.intervals = indexed ? FP_MAX(2048, n * (levels + 1)) : UINT64_MAX;
		work.refinement = indexed ? FP_MAX(2048, 2 * n + 128) : UINT64_MAX;
		if (work.scratch && (!indexed || _lwt_tolerance_order(&source, &target, &work)))
		{
			_lwt_tolerance_mpq_init(&q, tolerance);
			certified =
			    _lwt_tolerance_direction(&source, &target, tolerance, &work, boxes, intervals, &q) &&
			    _lwt_tolerance_direction(&target, &source, tolerance, &work, boxes, intervals, &q);
			if (!certified && indexed && tolerance == 0 && max_segment_pairs == UINT64_MAX &&
			    !_lwgeom_interrupt_requested)
				certified = _lwt_tolerance_equal(&source, &target, &q, intervals, boxes, &work);
			_lwt_tolerance_mpq_clear(&q, intervals);
		}
		if (work.scratch)
			lwfree(work.scratch);
		if (boxes)
			lwfree(boxes);
		if (intervals)
			lwfree(intervals);
	}
	else if (collected)
		certified = !capacity;

	if (source.segments)
		lwfree(source.segments);
	if (target.segments)
		lwfree(target.segments);
	if (_lwgeom_interrupt_requested)
	{
		lwgeom_cancel_interrupt();
		lwnotice("liblwgeom code interrupted");
		return false;
	}
	return certified;
}

bool
_lwt_linework_all_pairs(const LWGEOM *input, const LWGEOM *trial, double tolerance)
{ return _lwt_linework_check(input, trial, tolerance, UINT64_MAX, false); }

/**
 * True proves every point of either linework lies within the closed XY
 * tolerance of the other. False means not proved, including on interrupt,
 * invalid or non-finite input, storage limits or exhausted work budgets.
 * With valid tolerance and supported inputs, both empty pass even at zero
 * budget unless interrupted. Exactly one empty always fails.
 *
 * For n segments, identical runs are linear. Otherwise order segments
 * in O(n log n) before building a balanced box tree on a mismatch.
 * Both directions share 8 n (1 + floor(log2(max segment count))) node tests and
 * max_segment_pairs pair tests and extra probes combined. Interval
 * builds, sorting and refinement have separate O(n log n) limits.
 * For zero tolerance and UINT64_MAX, compare exact collinear unions
 * if needed. Only unmatched point components then need box queries,
 * without a visit limit. Space is O(n).
 */
bool
_lwt_LineworkWithinTolerance(const LWGEOM *input, const LWGEOM *trial, double tolerance, uint64_t max_segment_pairs)
{ return _lwt_linework_check(input, trial, tolerance, max_segment_pairs, true); }

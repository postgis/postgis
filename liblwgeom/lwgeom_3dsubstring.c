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
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 * Copyright (C) 2015 Sandro Santilli <strk@kbt.io>
 * Copyright (C) 2011 Paul Ramsey
 *
 **********************************************************************/

#include <float.h>
#include <limits.h>
#include <math.h>

#include "liblwgeom_internal.h"
#include "lwgeom_log.h"

typedef struct {
	double fraction;
	uint64_t first_at, first_after;
	double t;
	POINT4D point;
} SubstringCut;

typedef struct {
	double *cumlen;
	uint64_t *member_ends;
	uint64_t segments;
} SubstringRoute;

static bool
substring_nonzero(const POINT4D *a, const POINT4D *b, bool z)
{ return a->x != b->x || a->y != b->y || (z && a->z != b->z); }

/* Match coordinates and missing M across generated cuts without collapsing source repeats. */
static bool
substring_same_point(const POINT4D *a, const POINT4D *b, bool z, bool m)
{ return a->x == b->x && a->y == b->y && (!z || a->z == b->z) && (!m || a->m == b->m || (isnan(a->m) && isnan(b->m))); }

static double
substring_segment_length(const POINT4D *a, const POINT4D *b, bool z, int scale)
{
	double dx = scalbn(b->x, scale) - scalbn(a->x, scale);
	double dy = scalbn(b->y, scale) - scalbn(a->y, scale);
	double dz = z ? scalbn(b->z, scale) - scalbn(a->z, scale) : 0.0;
	return z ? hypot(hypot(dx, dy), dz) : hypot(dx, dy);
}

static double
substring_interpolate_axis(double a, double b, double t)
{
	if (a == b || t <= 0.0)
		return a;
	if (t >= 1.0)
		return b;
	if (!isfinite(a) || !isfinite(b))
		return a + (b - a) * t;
	double v;
	if (signbit(a) != signbit(b))
		v = (1.0 - t) * a + t * b;
	else
	{
		double delta = b - a;
		v = isfinite(delta) ? a + delta * t : a + 2.0 * ((0.5 * b - 0.5 * a) * t);
	}
	return fmin(fmax(v, fmin(a, b)), fmax(a, b));
}

static void
substring_interpolate(double t, const POINT4D *a, const POINT4D *b, POINT4D *point)
{
	point->x = substring_interpolate_axis(a->x, b->x, t);
	point->y = substring_interpolate_axis(a->y, b->y, t);
	point->z = substring_interpolate_axis(a->z, b->z, t);
	point->m = substring_interpolate_axis(a->m, b->m, t);
}

static bool
substring_route_validate(const LWLINE *const *lines, uint32_t count, int *max_exp, uint64_t *capacity)
{
	*max_exp = INT_MIN;
	*capacity = 0;
	for (uint32_t i = 0; i < count; i++)
	{
		const POINTARRAY *points = lines[i]->points;
		if (points->npoints > 1)
			*capacity += points->npoints - 1;
		bool z = ptarray_has_z(points);
		for (uint32_t j = 0; j < points->npoints; j++)
		{
			LW_ON_INTERRUPT(return false);
			POINT4D p;
			getPoint4d_p(points, j, &p);
			double coord[3] = {p.x, p.y, z ? p.z : 0.0};
			for (int axis = 0; axis < 3; axis++)
			{
				if (!isfinite(coord[axis]))
				{
					lwerror_func("line_substring", "coordinates must be finite");
					return false;
				}
				if (points->npoints < 2 || !coord[axis])
					continue;
				int exp;
				frexp(coord[axis], &exp);
				if (exp > *max_exp)
					*max_exp = exp;
			}
		}
	}
	if (*capacity > SIZE_MAX / sizeof(double))
	{
		lwerror_func("line_substring", "route too large");
		return false;
	}
	return true;
}

static bool
substring_route_init(SubstringRoute *route, const LWLINE *const *lines, uint32_t count, int max_exp, uint64_t capacity)
{
	/* Shift extreme exponents by 512 so sums stay finite without underflowing small steps. */
	int scale = max_exp > 500 ? -512 : (max_exp != INT_MIN && max_exp < -500) ? 512 : 0;
	route->cumlen = capacity ? lwalloc(capacity * sizeof(*route->cumlen)) : NULL;
	route->member_ends = lwalloc(count * sizeof(*route->member_ends));
	double sum = 0.0, comp = 0.0;
	for (uint32_t i = 0; i < count; i++)
	{
		const POINTARRAY *points = lines[i]->points;
		route->member_ends[i] = route->segments;
		if (!route->cumlen || points->npoints < 2)
			continue;
		bool z = ptarray_has_z(points);
		POINT4D a = {0}, b = {0};
		getPoint4d_p(points, 0, &a);
		for (uint32_t j = 1; j < points->npoints; j++, a = b)
		{
			LW_ON_INTERRUPT(return false);
			getPoint4d_p(points, j, &b);
			if (!substring_nonzero(&a, &b, z))
				continue;
			double len = substring_segment_length(&a, &b, z, scale);
			double t = sum + len;
			comp += fabs(sum) >= fabs(len) ? (sum - t) + len : (len - t) + sum;
			sum = t;
			double c = sum + comp;
			uint64_t idx = route->segments++;
			if (idx && c < route->cumlen[idx - 1])
				c = route->cumlen[idx - 1];
			route->cumlen[idx] = c;
		}
		route->member_ends[i] = route->segments;
	}
	return true;
}

static void
substring_locate_cuts(const SubstringRoute *route, SubstringCut *cuts)
{
	uint64_t segments = route->segments;
	double total = route->cumlen[segments - 1];
	int count = cuts[0].fraction == cuts[1].fraction ? 1 : 2;
	for (int i = 0; i < count; i++)
	{
		SubstringCut *cut = &cuts[i];
		if (cut->fraction == 0.0 || cut->fraction == 1.0)
		{
			cut->first_at = cut->fraction == 0.0 ? 0 : segments;
			cut->first_after = cut->first_at + 1;
			continue;
		}
		double target = cut->fraction * total;
		uint64_t lo = 0, hi = segments - 1;
		while (lo < hi)
		{
			uint64_t mid = lo + (hi - lo) / 2;
			if (route->cumlen[mid] >= target)
				hi = mid;
			else
				lo = mid + 1;
		}
		double prev = lo ? route->cumlen[lo - 1] : 0.0;
		double end = route->cumlen[lo];
		if (target >= end && lo + 1 < segments)
		{
			cut->first_at = lo + 1;
			cut->first_after = lo + 2;
		}
		else
		{
			cut->first_at = lo + 1;
			cut->first_after = lo + 1;
			if (target <= prev)
				cut->t = 0.0;
			else if (target >= end)
				cut->t = 1.0;
			else
				cut->t = fmin(1.0, fmax(0.0, (target - prev) / (end - prev)));
		}
	}
	if (count == 1)
		cuts[1] = cuts[0];
}

static bool
substring_cut_points(const SubstringRoute *route, const LWLINE *const *lines, SubstringCut *cuts)
{
	uint32_t member = 0;
	uint64_t prefix = 0;
	uint32_t vertex = 1;
	for (int i = 0; i < 2; i++)
	{
		SubstringCut *cut = &cuts[i];
		if (cut->first_at != cut->first_after)
			continue;
		while (route->member_ends[member] < cut->first_at)
		{
			prefix = route->member_ends[member++];
			vertex = 1;
		}
		const POINTARRAY *points = lines[member]->points;
		POINT4D a = {0}, b = {0};
		getPoint4d_p(points, vertex - 1, &a);
		for (; vertex < points->npoints; vertex++, a = b)
		{
			LW_ON_INTERRUPT(return false);
			getPoint4d_p(points, vertex, &b);
			if (!substring_nonzero(&a, &b, ptarray_has_z(points)))
				continue;
			if (prefix + 1 == cut->first_at)
				break;
			prefix++;
		}
		if (vertex == points->npoints)
			return false;
		substring_interpolate(cut->t, &a, &b, &cut->point);
		if (cuts[0].fraction == cuts[1].fraction)
			break;
	}
	return true;
}

/* Compare a prefix index to a resolved cut. */
static int
substring_compare(uint64_t prefix, const SubstringCut *cut)
{
	if (prefix < cut->first_at)
		return -1;
	return prefix < cut->first_after ? 0 : 1;
}

/* Walk the source vertices using the same chainage indices as the cuts. */
static POINTARRAY *
substring_member(const POINTARRAY *points,
		 const SubstringRoute *route,
		 uint64_t prefix,
		 uint64_t finish,
		 const SubstringCut *from,
		 const SubstringCut *to)
{
	bool z = ptarray_has_z(points);
	bool m = ptarray_has_m(points);
	bool point_slice = from->fraction == to->fraction;
	POINTARRAY *result = ptarray_construct_empty(z, m, points->npoints);
	POINT4D a, b, p;
	getPoint4d_p(points, 0, &a);
	if (!route->segments || points->npoints == 1)
	{
		ptarray_append_point(result, &a, LW_FALSE);
		uint32_t limit = point_slice ? 1 : to->fraction == 1 ? points->npoints : FP_MIN(2, points->npoints);
		for (uint32_t i = 1; i < limit; i++)
		{
			getPoint4d_p(points, i, &b);
			ptarray_append_point(result, &b, LW_FALSE);
		}
		return result;
	}

	bool started = false;
	bool from_generated = false;
	bool through_end = substring_compare(finish, to) <= 0;
	for (uint32_t i = 1; i < points->npoints; i++, a = b)
	{
		LW_ON_INTERRUPT(ptarray_free(result); return NULL;);
		getPoint4d_p(points, i, &b);
		uint64_t next = prefix + substring_nonzero(&a, &b, z);
		int from_end = substring_compare(next, from);
		int to_end = substring_compare(next, to);
		if (!started && from_end >= 0)
		{
			if (substring_compare(prefix, from) >= 0)
				p = a;
			else if (!from_end)
				p = b;
			else
			{
				p = from->point;
				from_generated = true;
			}
			ptarray_append_point(result, &p, LW_FALSE);
			if (point_slice)
				break;
			started = true;
			/* We already emitted b at the end of a positive segment.
			 * NaN measures would defeat coordinate-based deduplication. */
			if (!from_end && prefix < next)
			{
				prefix = next;
				continue;
			}
		}
		if (started)
		{
			if (to_end <= 0)
			{
				if (!from_generated || !substring_same_point(&p, &b, z, m))
					ptarray_append_point(result, &b, LW_FALSE);
			}
			else if (substring_compare(prefix, to) >= 0)
			{
				if (!from_generated || !substring_same_point(&p, &a, z, m))
					ptarray_append_point(result, &a, LW_FALSE);
			}
			else
			{
				POINT4D last;
				getPoint4d_p(result, result->npoints - 1, &last);
				if (!substring_same_point(&last, &to->point, z, m))
					ptarray_append_point(result, &to->point, LW_FALSE);
			}
			from_generated = false;
			if (to_end >= 0 && !through_end)
				break;
		}
		prefix = next;
	}
	return result;
}

static LWGEOM *
substring_endpoint(const POINTARRAY *points, uint32_t index, int32_t srid)
{
	POINT4D p;
	getPoint4d_p(points, index, &p);
	return lwpoint_as_lwgeom(lwpoint_make(srid, ptarray_has_z(points), ptarray_has_m(points), &p));
}

static LWGEOM *
substring_route_endpoint(const LWLINE *const *lines, uint32_t count, bool last, int32_t srid)
{
	for (uint32_t i = 0; i < count; i++)
	{
		const POINTARRAY *points = lines[last ? count - 1 - i : i]->points;
		if (points->npoints)
			return substring_endpoint(points, last ? points->npoints - 1 : 0, srid);
	}
	return NULL;
}

static LWGEOM *
substring_geometry(POINTARRAY *points, int32_t srid)
{
	if (points->npoints == 1)
		return lwpoint_as_lwgeom(lwpoint_construct(srid, NULL, points));
	return lwline_as_lwgeom(lwline_construct(srid, NULL, points));
}

LWGEOM *
lwgeom_substring_3d(const LWGEOM *geometry, double from, double to)
{
	if (!geometry)
		return NULL;
	if (!isfinite(from) || from < 0.0 || from > 1.0)
	{
		lwerror_func("line_substring", "2nd arg isn't within [0,1]");
		return NULL;
	}
	if (!isfinite(to) || to < 0.0 || to > 1.0)
	{
		lwerror_func("line_substring", "3rd arg isn't within [0,1]");
		return NULL;
	}
	if (from > to)
	{
		lwerror_func("line_substring", "start fraction must not exceed end fraction");
		return NULL;
	}

	bool point_slice = from == to;
	bool multiline = geometry->type == MULTILINETYPE;
	const LWLINE *single = (const LWLINE *)geometry;
	const LWMLINE *multi = (const LWMLINE *)geometry;
	uint32_t count = multiline ? multi->ngeoms : 1;
	const LWLINE *const *lines = multiline ? (const LWLINE *const *)multi->geoms : &single;
	int32_t srid = geometry->srid;
	if (!multiline && geometry->type != LINETYPE)
	{
		lwerror_func("line_substring", "1st arg isn't a line");
		return NULL;
	}
	if (lwgeom_is_empty(geometry))
		return lwgeom_clone_deep(geometry);

	int max_exp;
	uint64_t capacity;
	if (!substring_route_validate(lines, count, &max_exp, &capacity))
		return NULL;
	if (point_slice && (from == 0.0 || from == 1.0))
		return substring_route_endpoint(lines, count, from == 1.0, srid);

	SubstringRoute route = {0};
	SubstringCut cuts[2] = {{.fraction = from}, {.fraction = to}};
	bool ok = substring_route_init(&route, lines, count, max_exp, capacity);
	if (ok && route.segments)
	{
		substring_locate_cuts(&route, cuts);
		ok = substring_cut_points(&route, lines, cuts);
	}
	if (route.cumlen)
		lwfree(route.cumlen);
	if (!ok)
	{
		lwfree(route.member_ends);
		return NULL;
	}
	if (point_slice && !route.segments)
	{
		lwfree(route.member_ends);
		return substring_route_endpoint(lines, count, false, srid);
	}

	if (!multiline)
	{
		POINTARRAY *points = substring_member(single->points, &route, 0, route.segments, &cuts[0], &cuts[1]);
		lwfree(route.member_ends);
		return points ? substring_geometry(points, srid) : NULL;
	}

	LWGEOM **members = lwalloc(count * sizeof(*members));
	bool has_points = false;
	uint32_t selected = 0;
	for (uint32_t i = 0; i < count; i++)
	{
		const POINTARRAY *points = lines[i]->points;
		if (!points->npoints)
			continue;
		uint64_t start = i ? route.member_ends[i - 1] : 0;
		uint64_t end = route.member_ends[i];
		int from_start = substring_compare(start, &cuts[0]);
		int from_end = substring_compare(end, &cuts[0]);
		int to_start = substring_compare(start, &cuts[1]);
		int to_end = substring_compare(end, &cuts[1]);
		POINTARRAY *part;
		if (point_slice && !from_end && from_start < 0)
		{
			lwfree(members);
			lwfree(route.member_ends);
			return substring_endpoint(points, points->npoints - 1, srid);
		}

		if (!route.segments)
			part = substring_member(points, &route, start, end, &cuts[0], &cuts[1]);
		else if (start == end)
		{
			if (!((from_start > 0 && to_end < 0) || (from == 0.0 && to == 1.0)))
				continue;
			part = ptarray_clone_deep(points);
		}
		else
		{
			bool keep = point_slice ? (from_start < 0 && from_end > 0) : (from_end > 0 && to_start < 0);
			if (!keep)
				continue;
			part = substring_member(points, &route, start, end, &cuts[0], &cuts[1]);
		}
		if (!part)
		{
			for (uint32_t j = 0; j < selected; j++)
				lwgeom_free(members[j]);
			lwfree(members);
			lwfree(route.member_ends);
			return NULL;
		}
		if (point_slice)
		{
			lwfree(members);
			lwfree(route.member_ends);
			return substring_geometry(part, srid);
		}
		has_points |= part->npoints == 1;
		members[selected++] = substring_geometry(part, SRID_UNKNOWN);
	}
	lwfree(route.member_ends);
	if (selected == 1 && has_points)
	{
		LWGEOM *point = members[0];
		lwfree(members);
		lwgeom_set_srid(point, srid);
		return point;
	}
	return lwcollection_as_lwgeom(
	    lwcollection_construct(has_points ? COLLECTIONTYPE : MULTILINETYPE, srid, NULL, selected, members));
}

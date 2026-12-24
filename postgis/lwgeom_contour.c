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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * Copyright 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 **********************************************************************/

#include "postgres.h"
#include "access/htup_details.h"
#include "funcapi.h"
#include "lib/binaryheap.h"
#include "miscadmin.h"
#include "utils/array.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "liblwgeom.h"
#include "lwgeom_pg.h"

/* Bound total work before clipping or passing geometry to GEOS. */
#define MAX_TRIANGLE_LEVELS 10000000
/* Keep adjacent level indices distinguishable in float8 arithmetic. */
#define MAX_LEVEL_INDEX 0x1p52

typedef struct {
	POINT3DZ vertices[3];
	double min_z;
	double max_z;
	int64 level;
	int64 last;
} ContourTriangle;

/*
 * Keep one entry per active triangle, keyed by the next contour level or band
 * index that intersects it. This skips empty gaps in elevation and lets the
 * SRF yield one level or band at a time.
 */
typedef struct {
	binaryheap *pending;
	double interval;
	double base;
	double *levels;
	int64 nlevels;
	double tin_min_z;
	double tin_max_z;
	int64 band_first;
	int64 band_last;
	int32 next_id;
	int32 srid;
	bool polygonize;
} ContourState;

static int
contour_triangle_compare(Datum left, Datum right, void *unused)
{
	const ContourTriangle *a = (const ContourTriangle *)DatumGetPointer(left);
	const ContourTriangle *b = (const ContourTriangle *)DatumGetPointer(right);

	if (a->level != b->level)
		return a->level < b->level ? 1 : -1;
	/* Both pointers lie in the same array, in TIN order. */
	return (a < b) - (a > b);
}

static int
contour_double_compare(const void *a, const void *b)
{
	const double *da = a;
	const double *db = b;

	return (*da > *db) - (*da < *db);
}

static bool
contour_past_lower(double z, double v, bool strict)
{ return strict ? z > v : z >= v; }

static bool
contour_past_upper(double z, double v, bool strict)
{ return strict ? z < v : z <= v; }

static double
contour_step_z(double base, double interval, int64 k, double cur_z, int step)
{
	double next_z = base + (k + step) * interval;

	if (isfinite(next_z) && ((step > 0 && next_z <= cur_z) || (step < 0 && next_z >= cur_z)))
		ereport(ERROR,
			(errcode(ERRCODE_NUMERIC_VALUE_OUT_OF_RANGE),
			 errmsg("Elevation interval is too small for the input elevations")));
	return next_z;
}

static bool
contour_past_bound(double z, double v, bool upper, bool strict)
{ return upper ? contour_past_upper(z, v, strict) : contour_past_lower(z, v, strict); }

/*
 * Find the integer index k of base + k * interval bounding v:
 *   upper = false: smallest k with z(k) >= v (or > v if strict)
 *   upper = true : largest  k with z(k) <= v (or < v if strict)
 */
static int64
contour_index_bound(double v, double base, double interval, bool upper, bool strict)
{
	double scaled = (v - base) / interval;
	int step_back = upper ? 1 : -1;
	int step_fwd = -step_back;
	double z;
	int64 k;

	if (!isfinite(scaled) || scaled < -MAX_LEVEL_INDEX || scaled > MAX_LEVEL_INDEX)
		ereport(ERROR,
			(errcode(ERRCODE_NUMERIC_VALUE_OUT_OF_RANGE),
			 errmsg("Elevation interval is too small for the input elevations")));

	k = (upper == strict) ? ceil(scaled) : floor(scaled);
	z = base + k * interval;
	/*
	 * Ensure stepping k by +-1 advances the float8 level around k so large
	 * bases with small intervals cannot stall in the adjustment loops.
	 */
	contour_step_z(base, interval, k, z, step_fwd);

	for (;;)
	{
		double next_z = contour_step_z(base, interval, k, z, step_back);
		CHECK_FOR_INTERRUPTS();
		if (!contour_past_bound(next_z, v, upper, strict))
			break;
		k += step_back;
		z = next_z;
	}
	while (!contour_past_bound(z, v, upper, strict))
	{
		CHECK_FOR_INTERRUPTS();
		z = contour_step_z(base, interval, k, z, step_fwd);
		k += step_fwd;
	}
	return k;
}

static int64
contour_read_fixed_levels(ArrayType *array, double **out_levels)
{
	int n = ArrayGetNItems(ARR_NDIM(array), ARR_DIMS(array));
	double *levels;
	int64 count = 0;
	int64 unique = 0;
	Datum val;
	bool isnull;
	ArrayIterator it;

	if (n <= 0)
		return 0;

	levels = palloc(n * sizeof(double));
	it = array_create_iterator(array, 0, NULL);
	while (array_iterate(it, &val, &isnull))
	{
		double z;
		if (isnull)
			continue;
		z = DatumGetFloat8(val);
		if (!isfinite(z))
			lwpgerror("Fixed contour levels must be finite");
		levels[count++] = z;
	}
	array_free_iterator(it);

	if (!count)
	{
		pfree(levels);
		return 0;
	}

	qsort(levels, count, sizeof(double), contour_double_compare);
	for (int64 i = 0; i < count; i++)
	{
		if (!unique || levels[i] != levels[unique - 1])
			levels[unique++] = levels[i];
	}
	*out_levels = levels;
	return unique;
}

static bool
contour_fixed_line_range(const double *levels, int64 nlevels, double low, double high, int64 *first, int64 *last)
{
	int64 lo = 0;
	int64 hi = nlevels;
	int64 end;

	while (lo < hi)
	{
		int64 mid = lo + (hi - lo) / 2;
		if (levels[mid] < low)
			lo = mid + 1;
		else
			hi = mid;
	}
	end = lo;
	while (end < nlevels && levels[end] <= high)
		end++;
	if (lo >= end)
		return false;
	*first = lo;
	*last = end - 1;
	return true;
}

static bool
contour_fixed_band_range(const double *levels, int64 nlevels, double low, double high, int64 *first, int64 *last)
{
	int64 lo = 0;
	int64 hi;

	if (nlevels < 2)
		return false;
	if (low == high)
	{
		if (low < levels[0] || low > levels[nlevels - 1])
			return false;
		if (low == levels[nlevels - 1])
		{
			*first = *last = nlevels - 2;
			return true;
		}
		while (lo + 1 < nlevels && levels[lo + 1] <= low)
			lo++;
		*first = *last = lo;
		return true;
	}
	while (lo + 1 < nlevels && levels[lo + 1] <= low)
		lo++;
	if (lo + 1 >= nlevels || levels[lo] >= high)
		return false;
	hi = lo;
	while (hi + 2 < nlevels && levels[hi + 1] < high)
		hi++;
	*first = lo;
	*last = hi;
	return true;
}

static bool
contour_triangle_range(const ContourState *state, const ContourTriangle *tri, int64 *first, int64 *last)
{
	if (!state->polygonize)
	{
		if (tri->min_z == tri->max_z)
			return false;
		if (state->nlevels)
			return contour_fixed_line_range(
			    state->levels, state->nlevels, tri->min_z, tri->max_z, first, last);
		*first = contour_index_bound(tri->min_z, state->base, state->interval, false, false);
		*last = contour_index_bound(tri->max_z, state->base, state->interval, true, false);
		return *first <= *last;
	}

	if (state->band_first > state->band_last)
		return false;
	if (state->nlevels)
		return contour_fixed_band_range(state->levels, state->nlevels, tri->min_z, tri->max_z, first, last);

	if (tri->min_z == tri->max_z)
	{
		int64 band = tri->min_z == state->tin_max_z
				 ? state->band_last
				 : contour_index_bound(tri->min_z, state->base, state->interval, false, true) - 1;
		band = Max(band, state->band_first);
		band = Min(band, state->band_last);
		*first = *last = band;
		return true;
	}

	*first = Max(contour_index_bound(tri->min_z, state->base, state->interval, false, true) - 1, state->band_first);
	*last = Min(contour_index_bound(tri->max_z, state->base, state->interval, true, true), state->band_last);
	return *first <= *last;
}

static ContourState *
contour_init_state(const GSERIALIZED *geom, double interval, double base, ArrayType *fixed_arr, bool polygonize)
{
	LWCOLLECTION *tin;
	ContourTriangle *triangles;
	ContourState *state;
	int64 crossings = 0;
	uint32 active = 0;
	double tin_min = INFINITY;
	double tin_max = -INFINITY;

	if (gserialized_get_type(geom) != TINTYPE || (!gserialized_has_z(geom) && !gserialized_is_empty(geom)))
		lwpgerror("ST_Contour requires a TIN with Z coordinates");

	state = palloc0(sizeof(*state));
	state->polygonize = polygonize;
	state->nlevels = contour_read_fixed_levels(fixed_arr, &state->levels);

	if (!state->nlevels)
	{
		if (!isfinite(interval) || interval <= 0.0)
			lwpgerror("Elevation interval must be finite and positive");
		if (!isfinite(base))
			lwpgerror("Elevation base must be finite");
		state->interval = interval;
		state->base = base;
	}

	tin = (LWCOLLECTION *)lwgeom_from_gserialized(geom);
	state->srid = tin->srid;
	if (tin->ngeoms > MaxAllocSize / sizeof(*triangles))
		ereport(ERROR, (errcode(ERRCODE_PROGRAM_LIMIT_EXCEEDED), errmsg("Too many TIN triangles")));

	triangles = palloc(tin->ngeoms * sizeof(*triangles));
	state->pending = binaryheap_allocate(tin->ngeoms, contour_triangle_compare, NULL);

	for (uint32 i = 0; i < tin->ngeoms; i++)
	{
		const LWTRIANGLE *face = (const LWTRIANGLE *)tin->geoms[i];
		ContourTriangle *tri = &triangles[active];
		double low = INFINITY;
		double high = -INFINITY;

		CHECK_FOR_INTERRUPTS();
		if (!face->points->npoints)
			continue;
		if (face->points->npoints != 4)
			lwpgerror("ST_Contour requires closed triangles with three vertices");

		for (uint32 j = 0; j < 4; j++)
		{
			POINT3DZ p;
			getPoint3dz_p(face->points, j, &p);
			if (!isfinite(p.x) || !isfinite(p.y) || !isfinite(p.z))
				lwpgerror("ST_Contour requires finite TIN coordinates");
			if (j == 3)
			{
				const POINT3DZ *start = &tri->vertices[0];
				if (p.x != start->x || p.y != start->y || p.z != start->z)
					lwpgerror("ST_Contour requires closed triangles with three vertices");
				break;
			}
			tri->vertices[j] = p;
			low = fmin(low, p.z);
			high = fmax(high, p.z);
		}
		tri->min_z = low;
		tri->max_z = high;
		tin_min = fmin(tin_min, low);
		tin_max = fmax(tin_max, high);
		active++;
	}
	lwcollection_free(tin);

	state->tin_min_z = tin_min;
	state->tin_max_z = tin_max;
	if (polygonize)
	{
		if (state->nlevels)
		{
			state->band_first = 0;
			state->band_last = state->nlevels >= 2 ? state->nlevels - 2 : -1;
		}
		else if (active > 0 && tin_min < tin_max)
		{
			state->band_first = contour_index_bound(tin_min, base, interval, false, true) - 1;
			state->band_last = contour_index_bound(tin_max, base, interval, true, true);
		}
		else
		{
			state->band_first = 0;
			state->band_last = -1;
		}
	}

	for (uint32 i = 0; i < active; i++)
	{
		ContourTriangle *tri = &triangles[i];
		int64 span;

		if (!contour_triangle_range(state, tri, &tri->level, &tri->last))
			continue;
		span = tri->last - tri->level + 1;
		if (span > MAX_TRIANGLE_LEVELS - crossings)
			ereport(ERROR,
				(errcode(ERRCODE_PROGRAM_LIMIT_EXCEEDED),
				 errmsg("Too many triangle-level intersections"),
				 errhint("Increase level_interval or use a smaller TIN.")));
		crossings += span;
		binaryheap_add_unordered(state->pending, PointerGetDatum(tri));
	}
	binaryheap_build(state->pending);
	return state;
}

static double
contour_interp_coord(double a, double b, double low, double high, double z)
{
	double dz = high - low;
	double span = b - a;
	double t;

	if (a == b)
		return a;
	if (z <= low)
		return a;
	if (z >= high)
		return b;
	if (!isfinite(dz))
	{
		low *= 0.5;
		high *= 0.5;
		z *= 0.5;
		dz = high - low;
	}
	t = (z - low) / dz;
	if (!isfinite(span))
		return (1.0 - t) * a + t * b;
	return t <= 0.5 ? a + t * span : b - (1.0 - t) * span;
}

/*
 * Pass the lower-Z endpoint first so both adjacent triangles compute the exact
 * same XY point along their shared edge.
 */
static POINT3DZ
contour_crossing(const POINT3DZ *a, const POINT3DZ *b, double z)
{
	const POINT3DZ *lo = a->z <= b->z ? a : b;
	const POINT3DZ *hi = a->z <= b->z ? b : a;

	return (POINT3DZ){contour_interp_coord(lo->x, hi->x, lo->z, hi->z, z),
			  contour_interp_coord(lo->y, hi->y, lo->z, hi->z, z),
			  z};
}

static void
contour_emit_part(LWCOLLECTION *geoms, int32 srid, const POINT3DZ *pts, uint32_t npts, bool reverse, bool is_poly)
{
	POINTARRAY *pa = ptarray_construct(0, 0, is_poly ? npts + 1 : npts);

	for (uint32_t i = 0; i < pa->npoints; i++)
	{
		uint32_t idx = reverse ? (npts - i) % npts : i % npts;
		POINT4D p4 = {pts[idx].x, pts[idx].y, 0, 0};
		ptarray_set_point4d(pa, i, &p4);
	}
	if (is_poly)
	{
		POINTARRAY **rings = lwalloc(sizeof(POINTARRAY *));
		rings[0] = pa;
		lwcollection_add_lwgeom(geoms, (LWGEOM *)lwpoly_construct(srid, NULL, 1, rings));
	}
	else
		lwcollection_add_lwgeom(geoms, (LWGEOM *)lwline_construct(srid, NULL, pa));
}

static void
contour_add_segment(LWCOLLECTION *segments, const ContourTriangle *tri, double z)
{
	POINT3DZ ends[3];
	uint32_t count = 0;

	for (uint32_t i = 0; i < 3; i++)
	{
		const POINT3DZ *a = &tri->vertices[i];
		const POINT3DZ *b = &tri->vertices[(i + 1) % 3];

		if (a->z == z)
			ends[count++] = *a;
		else if ((a->z < z && b->z > z) || (b->z < z && a->z > z))
			ends[count++] = contour_crossing(a, b, z);
	}

	if (count == 2 && (ends[0].x != ends[1].x || ends[0].y != ends[1].y))
		contour_emit_part(segments, SRID_UNKNOWN, ends, 2, false, false);
}

static uint32_t
contour_clip_halfplane(const POINT3DZ *in, uint32_t nin, double z_bound, bool keep_ge, POINT3DZ *out)
{
	uint32_t nout = 0;

	for (uint32_t i = 0; i < nin; i++)
	{
		const POINT3DZ *a = &in[i];
		const POINT3DZ *b = &in[(i + 1) % nin];
		bool a_in = keep_ge ? (a->z >= z_bound) : (a->z <= z_bound);
		bool b_in = keep_ge ? (b->z >= z_bound) : (b->z <= z_bound);

		if (a_in && b_in)
			out[nout++] = *b;
		else if (a_in)
		{
			if (a->z != z_bound)
				out[nout++] = contour_crossing(a, b, z_bound);
		}
		else if (b_in)
		{
			if (b->z != z_bound)
				out[nout++] = contour_crossing(a, b, z_bound);
			out[nout++] = *b;
		}
	}
	return nout;
}

static void
contour_add_band_polygon(LWCOLLECTION *polys, const ContourTriangle *tri, double low, double high, int32 srid)
{
	POINT3DZ buf1[5];
	POINT3DZ buf2[5];
	POINT3DZ *cur = buf1;
	POINT3DZ *nxt = buf2;
	POINT3DZ uniq[5] = {0};
	uint32_t n = 3;
	uint32_t nu = 0;
	double area2 = 0.0;

	memcpy(cur, tri->vertices, sizeof(tri->vertices));
	if (tri->min_z < low)
	{
		n = contour_clip_halfplane(cur, n, low, true, nxt);
		if (n < 3)
			return;
		cur = nxt;
		nxt = buf1;
	}
	if (tri->max_z > high)
	{
		n = contour_clip_halfplane(cur, n, high, false, nxt);
		if (n < 3)
			return;
		cur = nxt;
	}

	for (uint32_t i = 0; i < n; i++)
	{
		if (!nu || cur[i].x != uniq[nu - 1].x || cur[i].y != uniq[nu - 1].y)
			uniq[nu++] = cur[i];
	}
	if (nu > 1 && uniq[nu - 1].x == uniq[0].x && uniq[nu - 1].y == uniq[0].y)
		nu--;
	if (nu < 3)
		return;

	for (uint32_t i = 0; i < nu; i++)
	{
		const POINT3DZ *p = &uniq[i];
		const POINT3DZ *q = &uniq[(i + 1) % nu];
		area2 += (p->x - uniq[0].x) * (q->y - uniq[0].y) - (q->x - uniq[0].x) * (p->y - uniq[0].y);
	}
	if (area2 != 0.0)
		contour_emit_part(polys, srid, uniq, nu, area2 < 0.0, true);
}

static GSERIALIZED *
contour_finish_band(LWCOLLECTION *geoms, bool polygonize, double z)
{
	LWGEOM *geom = NULL;
	LWGEOM *out = NULL;
	GSERIALIZED *result = NULL;
	int32 srid = geoms->srid;

	if (polygonize)
	{
		if (geoms->ngeoms == 1)
			return geometry_serialize(geoms->geoms[0]);
		out = lwgeom_unaryunion((LWGEOM *)geoms);
		if (out && !lwgeom_is_empty(out))
			result = geometry_serialize(out);
		lwgeom_free(out);
		return result;
	}

	if (geoms->ngeoms > 1)
	{
		LWGEOM *noduplicates = lwgeom_unaryunion((LWGEOM *)geoms);
		geom = lwgeom_linemerge(noduplicates);
		lwgeom_free(noduplicates);
	}
	/* Force Z after merging in XY so all contour vertices share the exact level. */
	out = lwgeom_force_3dz(geom ? geom : (LWGEOM *)geoms, z);
	lwgeom_free(geom);
	if (out->type != MULTILINETYPE)
	{
		LWGEOM **parts = lwalloc(sizeof(LWGEOM *));
		out->srid = SRID_UNKNOWN;
		parts[0] = out;
		out = (LWGEOM *)lwcollection_construct(MULTILINETYPE, srid, NULL, 1, parts);
	}
	result = geometry_serialize(out);
	lwgeom_free(out);
	return result;
}

static void
contour_band_bounds(const ContourState *state, int64 idx, double *low, double *high)
{
	if (!state->polygonize)
	{
		double z = state->nlevels ? state->levels[idx] : state->base + idx * state->interval;
		*low = *high = z;
		return;
	}
	if (state->nlevels)
	{
		*low = state->levels[idx];
		*high = state->levels[idx + 1];
		return;
	}
	*low = idx == state->band_first ? state->tin_min_z : state->base + idx * state->interval;
	*high = idx == state->band_last ? state->tin_max_z : state->base + (idx + 1) * state->interval;
}

PG_FUNCTION_INFO_V1(ST_Contour);
Datum
ST_Contour(PG_FUNCTION_ARGS)
{
	FuncCallContext *funcctx;
	ContourState *state;

	if (SRF_IS_FIRSTCALL())
	{
		MemoryContext oldcontext;
		GSERIALIZED *geom;

		funcctx = SRF_FIRSTCALL_INIT();
		oldcontext = MemoryContextSwitchTo(funcctx->multi_call_memory_ctx);
		geom = PG_GETARG_GSERIALIZED_P(0);
		state = contour_init_state(
		    geom, PG_GETARG_FLOAT8(1), PG_GETARG_FLOAT8(2), PG_GETARG_ARRAYTYPE_P(3), PG_GETARG_BOOL(4));
		PG_FREE_IF_COPY(geom, 0);
		funcctx->user_fctx = state;

		if (get_call_result_type(fcinfo, NULL, &funcctx->tuple_desc) != TYPEFUNC_COMPOSITE)
			lwpgerror("ST_Contour requires a context that accepts composite results");
		BlessTupleDesc(funcctx->tuple_desc);
		MemoryContextSwitchTo(oldcontext);
	}

	funcctx = SRF_PERCALL_SETUP();
	state = funcctx->user_fctx;

	while (!binaryheap_empty(state->pending))
	{
		ContourTriangle *tri = (ContourTriangle *)DatumGetPointer(binaryheap_first(state->pending));
		int64 idx = tri->level;
		double low, high;
		uint8 type = state->polygonize ? COLLECTIONTYPE : MULTILINETYPE;
		LWCOLLECTION *geoms = lwcollection_construct_empty(type, state->srid, 0, 0);
		GSERIALIZED *out_geom = NULL;

		contour_band_bounds(state, idx, &low, &high);

		do
		{
			CHECK_FOR_INTERRUPTS();
			binaryheap_remove_first(state->pending);
			if (state->polygonize)
				contour_add_band_polygon(geoms, tri, low, high, state->srid);
			else
				contour_add_segment(geoms, tri, low);

			if (tri->level < tri->last)
			{
				tri->level++;
				binaryheap_add(state->pending, PointerGetDatum(tri));
			}
			if (binaryheap_empty(state->pending))
				break;
			tri = (ContourTriangle *)DatumGetPointer(binaryheap_first(state->pending));
		} while (tri->level == idx);

		if (geoms->ngeoms)
			out_geom = contour_finish_band(geoms, state->polygonize, low);
		lwcollection_free(geoms);

		if (out_geom)
		{
			Datum values[3] = {
			    PointerGetDatum(out_geom), Int32GetDatum(state->next_id++), Float8GetDatum(low)};
			bool nulls[3] = {false, false, false};
			HeapTuple tuple = heap_form_tuple(funcctx->tuple_desc, values, nulls);

			pfree(out_geom);
			SRF_RETURN_NEXT(funcctx, HeapTupleGetDatum(tuple));
		}
	}

	SRF_RETURN_DONE(funcctx);
}

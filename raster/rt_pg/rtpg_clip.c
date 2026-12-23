/*
 *
 * WKTRaster - Raster Types for PostGIS
 *
 * Copyright (C) 2011-2013 Regents of the University of California
 *   <bkpark@ucdavis.edu>
 * Copyright (C) 2010-2011 Jorge Arevalo <jorge.arevalo@deimos-space.com>
 * Copyright (C) 2010-2011 David Zwarg <dzwarg@azavea.com>
 * Copyright (C) 2009-2011 Pierre Racine <pierre.racine@sbf.ulaval.ca>
 * Copyright (C) 2009-2011 Mateusz Loskot <mateusz@loskot.net>
 * Copyright (C) 2008-2009 Sandro Santilli <strk@kbt.io>
 * Copyright (C) 2013 Nathaniel Hunter Clay <clay.nathaniel@gmail.com>
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software Foundation,
 * Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 *
 */

#include <assert.h>

#include <postgres.h> /* for palloc */
#include <float.h>
#include <gmp.h>
#include <fmgr.h>
#include <funcapi.h>
#include <miscadmin.h> /* for CHECK_FOR_INTERRUPTS */
#include <executor/spi.h>
#include <lib/stringinfo.h>
#include <nodes/bitmapset.h>
#include <nodes/nodeFuncs.h> /* for exprType */
#include <nodes/params.h>
#include <nodes/plannodes.h>
#include <optimizer/clauses.h> /* for contain_subplans */
#include <utils/lsyscache.h>   /* for get_typlenbyvalalign */
#include <utils/array.h>       /* for ArrayType */
#include <utils/builtins.h>    /* for cstring_to_text */
#include <utils/float.h>       /* for float8in */
#include <utils/fmgrprotos.h>  /* for exact arithmetic on distant line endpoints */
#include <utils/memutils.h>    /* for MemoryContextRegisterResetCallback */
#include <utils/plancache.h>
#include <utils/snapmgr.h>
#include <catalog/pg_type.h>   /* for INT2OID, INT4OID, FLOAT4OID, FLOAT8OID and TEXTOID */
#include <executor/executor.h> /* for GetAttributeByName */

#include "../../postgis_config.h"
#include "lwgeom_pg.h"

#include "rtpostgis.h"
#include "rtpg_internal.h"


Datum RASTER_clip(PG_FUNCTION_ARGS);
Datum RASTER_clip_geom_array(PG_FUNCTION_ARGS);

typedef struct rtpg_clip_band_t *rtpg_clip_band;
struct rtpg_clip_band_t {
	int nband;        /* band index */
	int hasnodata;    /* is there a user-specified NODATA? */
	double nodataval; /* user-specified NODATA */
};

typedef struct rtpg_clip_arg_t *rtpg_clip_arg;
struct rtpg_clip_arg_t {
	rt_extenttype extenttype;
	rt_raster raster;
	rt_raster mask;

	int numbands; /* number of bandargs */
	rtpg_clip_band band;
};

static rtpg_clip_arg
rtpg_clip_arg_init(void)
{
	rtpg_clip_arg arg = NULL;

	arg = palloc(sizeof(struct rtpg_clip_arg_t));
	if (arg == NULL)
	{
		elog(ERROR, "rtpg_clip_arg_init: Could not allocate memory for function arguments");
		return NULL;
	}

	arg->extenttype = ET_INTERSECTION;
	arg->raster = NULL;
	arg->mask = NULL;
	arg->numbands = 0;
	arg->band = NULL;

	return arg;
}

static void
rtpg_clip_arg_destroy(rtpg_clip_arg arg)
{
	if (arg->band != NULL)
		pfree(arg->band);

	if (arg->raster != NULL)
		rt_raster_destroy(arg->raster);
	if (arg->mask != NULL)
		rt_raster_destroy(arg->mask);

	pfree(arg);
}

static LWGEOM *
rtpg_clip_geom_2d(const GSERIALIZED *gser)
{
	LWGEOM *geom = lwgeom_from_gserialized(gser);
	LWGEOM *geom2d;

	if (lwgeom_ndims(geom) <= 2)
		return geom;

	geom2d = lwgeom_force_2d(geom);
	lwgeom_free(geom);
	return geom2d;
}

/* Clip to the source footprint before rasterizing, including on skewed grids. */
LWGEOM *
rtpg_clip_intersection(rt_raster raster, const GSERIALIZED *gser)
{
	LWGEOM *geom = rtpg_clip_geom_2d(gser);
	LWGEOM *hull = NULL;
	LWGEOM *intersection;

	if (!rt_raster_get_convex_hull(raster, &hull))
	{
		lwgeom_free(geom);
		elog(ERROR, "Could not get convex hull of raster");
	}
	intersection = lwgeom_intersection(hull, geom);
	lwgeom_free(hull);
	lwgeom_free(geom);
	if (!intersection)
		elog(ERROR, "Could not compute intersection of raster and geometry");
	return intersection;
}

/* Rasterize on the supplied grid. The caller assigns the SRID and handles empty masks. */
rt_raster
rtpg_geometry_mask(double gt[6], const LWGEOM *geom, bool touched)
{
	char *options[] = {"ALL_TOUCHED=TRUE", NULL};
	lwvarlena_t *wkb = lwgeom_to_wkb_varlena(geom, WKB_SFSQL);
	rt_raster mask;

	mask = rt_raster_gdal_rasterize((unsigned char *)wkb->data,
					LWSIZE_GET(wkb->size) - LWVARHDRSZ,
					NULL,
					0,
					NULL,
					NULL,
					NULL,
					NULL,
					NULL,
					NULL,
					NULL,
					&gt[1],
					&gt[5],
					NULL,
					NULL,
					&gt[0],
					&gt[3],
					&gt[2],
					&gt[4],
					touched ? options : NULL);
	pfree(wkb);
	return mask;
}

/* Share the exact GDAL selection rule between clipping and statistics. */
rt_raster
rtpg_clip_mask(rt_raster raster, const LWGEOM *geom, bool touched)
{
	double gt[6];
	rt_raster mask;

	rt_raster_get_geotransform_matrix(raster, gt);
	mask = rtpg_geometry_mask(gt, geom, touched);
	if (!mask)
		elog(ERROR, "Could not rasterize intersection geometry");
	rt_raster_set_srid(mask, clamp_srid(rt_raster_get_srid(raster)));
	if (rt_raster_is_empty(mask))
		rt_raster_set_geotransform_matrix(mask, gt);
	return mask;
}

/* Burn the visible part of the same integer line GDAL draws. The major
 * axis advances by one pixel and the minor coordinate rounds to nearest.
 * A half-step tie stays on the side nearer the original first endpoint.
 * Compute the phase at the first visible step instead of visiting pixels
 * outside the raster. */
static void
rtpg_clip_burn_cell(uint8_t *data, const int size[2], int axis, int major, int64_t minor)
{
	if (minor >= 0 && minor < size[1 - axis])
	{
		size_t x = axis ? (size_t)minor : (size_t)major;
		size_t y = axis ? (size_t)major : (size_t)minor;
		data[y * size[0] + x] = 1;
	}
}

/* GDAL's integer coordinate range gives differences of at most UINT32_MAX.
 * A product of two such differences plus half a difference fits in uint64_t. */
static void
rtpg_clip_burn_segment(uint8_t *data, const int size[2], const int64_t start[2], const int64_t end[2])
{
	uint64_t dx = llabs(end[0] - start[0]);
	uint64_t dy = llabs(end[1] - start[1]);
	int axis = dy > dx;
	int minor_axis = 1 - axis;
	bool reversed = start[axis] > end[axis];
	const int64_t *lo = reversed ? end : start;
	const int64_t *hi = reversed ? start : end;
	uint64_t major_delta = axis ? dy : dx;
	uint64_t minor_delta = axis ? dx : dy;
	int first = Max(lo[axis], 0);
	int last = Min(hi[axis], size[axis] - 1);
	int sign = hi[minor_axis] < lo[minor_axis] ? -1 : 1;
	uint64_t phase;

	if (major_delta == 0)
	{
		rtpg_clip_burn_cell(data, size, axis, first, lo[minor_axis]);
		return;
	}

	phase = (first - lo[axis]) * minor_delta + (major_delta - !reversed) / 2;
	for (int i = first; i <= last; i++)
	{
		int64_t offset = phase / major_delta;
		rtpg_clip_burn_cell(data, size, axis, i, lo[minor_axis] + sign * offset);
		phase += minor_delta;
	}
}

typedef struct {
	double gt[6];
	double det;
	double det_error;
	POINT2D corners[4];
	bool have_corners;
} rtpg_clip_grid;

/* Bound the roundoff from subtracting the origin, multiplying the two
 * terms and subtracting the products, including subnormal results. */
static double
rtpg_clip_transform_error(double left, double right)
{ return 8 * (DBL_EPSILON * fabs(left) + DBL_EPSILON * fabs(right) + DBL_MIN); }

static bool
rtpg_clip_rational_pixel(const rtpg_clip_grid *grid, double x, double y, mpq_t column, mpq_t row)
{
	const double *gt = grid->gt;
	mpq_t sx, sy, kx, ky, dx, dy, det, product;
	bool valid;

	mpq_inits(sx, sy, kx, ky, dx, dy, det, product, NULL);
	mpq_set_d(sx, gt[1]);
	mpq_set_d(sy, gt[5]);
	mpq_set_d(kx, gt[2]);
	mpq_set_d(ky, gt[4]);
	mpq_set_d(dx, x);
	mpq_set_d(dy, y);
	mpq_set_d(product, gt[0]);
	mpq_sub(dx, dx, product);
	mpq_set_d(product, gt[3]);
	mpq_sub(dy, dy, product);
	mpq_mul(det, sx, sy);
	mpq_mul(product, kx, ky);
	mpq_sub(det, det, product);
	valid = mpq_sgn(det) != 0;
	if (valid)
	{
		mpq_mul(column, dx, sy);
		mpq_mul(product, dy, kx);
		mpq_sub(column, column, product);
		mpq_div(column, column, det);
		mpq_mul(row, dy, sx);
		mpq_mul(product, dx, ky);
		mpq_sub(row, row, product);
		mpq_div(row, row, det);
	}
	mpq_clears(sx, sy, kx, ky, dx, dy, det, product, NULL);
	return valid;
}

/* GMP truncates toward zero. Preserve floor on the negative side as well
 * when rounding lands exactly on an integer above the rational coordinate. */
static double
rtpg_clip_pixel_to_double(mpq_t pixel)
{
	double rounded = mpq_get_d(pixel);

	if (rounded >= INT32_MIN && rounded <= 0 && rounded == floor(rounded) &&
	    mpq_cmp_si(pixel, (long)rounded, 1) < 0)
		return nextafter(rounded, -INFINITY);
	return rounded;
}

static bool
rtpg_clip_world_to_pixel(const rtpg_clip_grid *grid, double x, double y, double pixel[2])
{
	const double *gt = grid->gt;
	/* Solve after subtracting the origin to keep large world coordinates
	 * out of the determinant numerators. */
	double dx = x - gt[0], dy = y - gt[3];
	double left[2] = {dx * gt[5], dy * gt[1]};
	double right[2] = {dy * gt[2], dx * gt[4]};
	double det_lower = fabs(grid->det) - grid->det_error;
	bool exact = !(det_lower > 0);

	if (!isfinite(x) || !isfinite(y))
		return false;
	for (int axis = 0; axis < 2 && !exact; axis++)
	{
		double position = (left[axis] - right[axis]) / grid->det;
		/* Enclose the quotient before choosing the cell. This bound only
		 * chooses the arithmetic path. */
		double error = (rtpg_clip_transform_error(left[axis], right[axis]) + fabs(position) * grid->det_error) /
				   det_lower +
			       rtpg_clip_transform_error(position, 0);
		exact = !isfinite(error) || floor(position - error) != floor(position + error);
		pixel[axis] = position;
	}
	if (exact)
	{
		mpq_t column, row;
		bool valid;

		mpq_inits(column, row, NULL);
		valid = rtpg_clip_rational_pixel(grid, x, y, column, row);
		pixel[0] = rtpg_clip_pixel_to_double(column);
		pixel[1] = rtpg_clip_pixel_to_double(row);
		mpq_clears(column, row, NULL);
		return valid;
	}
	return true;
}

static Datum
rtpg_clip_pixel_numeric(int value)
{ return DirectFunctionCall1(int4_numeric, Int32GetDatum(value)); }

static void
rtpg_clip_distant_pixel(const POINT2D *point, const rtpg_clip_grid *grid, Datum pixel[2])
{
	mpq_t coordinate[2];
	mpz_t whole;

	mpq_inits(coordinate[0], coordinate[1], NULL);
	mpz_init(whole);
	if (!rtpg_clip_rational_pixel(grid, point->x, point->y, coordinate[0], coordinate[1]))
	{
		mpq_clears(coordinate[0], coordinate[1], NULL);
		mpz_clear(whole);
		elog(ERROR, "RASTER_clip: Could not invert the raster geotransform");
	}
	for (int axis = 0; axis < 2; axis++)
	{
		char *str;
		mpz_fdiv_q(whole, mpq_numref(coordinate[axis]), mpq_denref(coordinate[axis]));
		str = palloc(mpz_sizeinbase(whole, 10) + 2);
		mpz_get_str(str, 10, whole);
		pixel[axis] = DirectFunctionCall3(
		    numeric_in, CStringGetDatum(str), ObjectIdGetDatum(InvalidOid), Int32GetDatum(-1));
		pfree(str);
	}
	mpq_clears(coordinate[0], coordinate[1], NULL);
	mpz_clear(whole);
}

/* When the original vertices are outside GDAL's integer range, apply the same
 * rule with exact arithmetic. Keep the grid translation even if it is small
 * compared with the transformed endpoints. */
static void
rtpg_clip_burn_distant_segment(uint8_t *data,
			       const int size[2],
			       const POINT2D *start,
			       const POINT2D *end,
			       const rtpg_clip_grid *grid)
{
	Datum a[2], b[2];
	Datum dx, dy, lower, upper, major_limit;
	Datum major_delta, minor_delta, bias, first_step, phase;
	const Datum *lo, *hi;
	int axis, minor_axis, first, last;
	bool reversed;
	PGFunction shift;

	rtpg_clip_distant_pixel(start, grid, a);
	rtpg_clip_distant_pixel(end, grid, b);
	dx = DirectFunctionCall1(numeric_abs, DirectFunctionCall2(numeric_sub, b[0], a[0]));
	dy = DirectFunctionCall1(numeric_abs, DirectFunctionCall2(numeric_sub, b[1], a[1]));
	axis = DatumGetInt32(DirectFunctionCall2(numeric_cmp, dy, dx)) > 0;
	minor_axis = 1 - axis;
	reversed = DatumGetInt32(DirectFunctionCall2(numeric_cmp, a[axis], b[axis])) > 0;
	lo = reversed ? b : a;
	hi = reversed ? a : b;
	lower = rtpg_clip_pixel_numeric(0);
	major_limit = rtpg_clip_pixel_numeric(size[axis] - 1);
	if (DatumGetInt32(DirectFunctionCall2(numeric_cmp, hi[axis], lower)) < 0 ||
	    DatumGetInt32(DirectFunctionCall2(numeric_cmp, lo[axis], major_limit)) > 0)
		return;

	first = DatumGetInt32(DirectFunctionCall2(numeric_cmp, lo[axis], lower)) > 0
		    ? DatumGetInt32(DirectFunctionCall1(numeric_int4, lo[axis]))
		    : 0;
	last = DatumGetInt32(DirectFunctionCall2(numeric_cmp, hi[axis], major_limit)) < 0
		   ? DatumGetInt32(DirectFunctionCall1(numeric_int4, hi[axis]))
		   : size[axis] - 1;
	major_delta = axis ? dy : dx;
	minor_delta = axis ? dx : dy;
	upper = rtpg_clip_pixel_numeric(size[minor_axis]);

	if (DatumGetInt32(DirectFunctionCall2(numeric_cmp, major_delta, lower)) == 0)
	{
		if (DatumGetInt32(DirectFunctionCall2(numeric_cmp, lo[minor_axis], lower)) >= 0 &&
		    DatumGetInt32(DirectFunctionCall2(numeric_cmp, lo[minor_axis], upper)) < 0)
			rtpg_clip_burn_cell(
			    data, size, axis, first, DatumGetInt32(DirectFunctionCall1(numeric_int4, lo[minor_axis])));
		return;
	}

	bias = reversed ? major_delta : DirectFunctionCall2(numeric_sub, major_delta, rtpg_clip_pixel_numeric(1));
	bias = DirectFunctionCall2(numeric_div_trunc, bias, rtpg_clip_pixel_numeric(2));
	first_step = DirectFunctionCall2(numeric_sub, rtpg_clip_pixel_numeric(first), lo[axis]);
	phase = DirectFunctionCall2(numeric_add, DirectFunctionCall2(numeric_mul, first_step, minor_delta), bias);
	shift = DatumGetInt32(DirectFunctionCall2(numeric_cmp, hi[minor_axis], lo[minor_axis])) < 0 ? numeric_sub
												    : numeric_add;

	for (int i = first; i <= last; i++)
	{
		Datum offset = DirectFunctionCall2(numeric_div_trunc, phase, major_delta);
		Datum minor = DirectFunctionCall2(shift, lo[minor_axis], offset);
		Datum next_phase = DirectFunctionCall2(numeric_add, phase, minor_delta);
		if (DatumGetInt32(DirectFunctionCall2(numeric_cmp, minor, lower)) >= 0 &&
		    DatumGetInt32(DirectFunctionCall2(numeric_cmp, minor, upper)) < 0)
			rtpg_clip_burn_cell(
			    data, size, axis, i, DatumGetInt32(DirectFunctionCall1(numeric_int4, minor)));
		pfree(DatumGetPointer(minor));
		pfree(DatumGetPointer(offset));
		pfree(DatumGetPointer(phase));
		phase = next_phase;
	}
}

/* Classify world-coordinate segment endpoints before rounding to pixels.
 * Use the orient2d error bound as a filter and exact rationals when the
 * sign is uncertain, including cancellation, underflow and overflow. */
static int
rtpg_clip_orientation(const POINT2D *a, const POINT2D *b, const POINT2D *p)
{
	double left = (a->x - p->x) * (b->y - p->y);
	double right = (a->y - p->y) * (b->x - p->x);
	double det = left - right;
	double bound = (3.0 + 16.0 * DBL_EPSILON) * DBL_EPSILON * (fabs(left) + fabs(right));
	mpq_t ax, ay, bx, by, px, py;
	int cmp;

	if (bound >= DBL_MIN && fabs(det) > bound)
		return det > 0.0 ? 1 : -1;
	if ((p->x == a->x && p->y == a->y) || (p->x == b->x && p->y == b->y) || (a->x == b->x && a->y == b->y) ||
	    (a->x == b->x && b->x == p->x) || (a->y == b->y && b->y == p->y))
		return 0;

	mpq_inits(ax, ay, bx, by, px, py, NULL);
	mpq_set_d(ax, a->x);
	mpq_set_d(ay, a->y);
	mpq_set_d(bx, b->x);
	mpq_set_d(by, b->y);
	mpq_set_d(px, p->x);
	mpq_set_d(py, p->y);
	mpq_sub(ax, ax, px);
	mpq_sub(ay, ay, py);
	mpq_sub(bx, bx, px);
	mpq_sub(by, by, py);
	mpq_mul(ax, ax, by);
	mpq_mul(ay, ay, bx);
	cmp = mpq_cmp(ax, ay);
	mpq_clears(ax, ay, bx, by, px, py, NULL);
	return (cmp > 0) - (cmp < 0);
}

/* A segment hits the footprint when it meets a shell edge or lies inside.
 * Check the represented world-coordinate ring, including boundary touches. */
static bool
rtpg_clip_segment_hits_hull(const POINT2D *a, const POINT2D *b, const POINT2D corners[4])
{
	double xmin = Min(a->x, b->x);
	double xmax = Max(a->x, b->x);
	double ymin = Min(a->y, b->y);
	double ymax = Max(a->y, b->y);
	int winding = 0;

	for (int i = 0; i < 4; i++)
	{
		const POINT2D *c = &corners[i];
		const POINT2D *d = &corners[(i + 1) % 4];
		int side = rtpg_clip_orientation(c, d, a);

		if (xmin <= Max(c->x, d->x) && xmax >= Min(c->x, d->x) && ymin <= Max(c->y, d->y) &&
		    ymax >= Min(c->y, d->y) && side * rtpg_clip_orientation(c, d, b) <= 0 &&
		    rtpg_clip_orientation(a, b, c) * rtpg_clip_orientation(a, b, d) <= 0)
			return true;

		if (c->y <= a->y && a->y < d->y && side > 0)
			winding++;
		else if (d->y <= a->y && a->y < c->y && side < 0)
			winding--;
	}

	return winding != 0;
}

typedef struct {
	mpq_t crossing;
	mpq_t step;
	double dcrossing;
	double dstep;
	int first_row;
	int end_row;
} rtpg_clip_edge;

typedef struct {
	int width;
	int height;
	uint8_t *data;
	uint32_t count;
	rtpg_clip_edge *edges;
	mpq_t vertices[2][2];
	mpq_t half;
	mpq_t work;
	mpz_t index;
} rtpg_clip_scan;

static void
rtpg_clip_span(rtpg_clip_scan *scan, int row, int first, int end)
{
	if (first < end)
		memset(scan->data + (size_t)row * scan->width + first, 1, end - first);
}

static int
rtpg_clip_scan_index(rtpg_clip_scan *scan, const mpq_t coordinate, int limit, bool ceil_index)
{
	if (mpq_sgn(coordinate) <= 0)
		return 0;
	if (mpq_cmp_ui(coordinate, limit, 1) >= 0)
		return limit;
	if (ceil_index)
		mpz_cdiv_q(scan->index, mpq_numref(coordinate), mpq_denref(coordinate));
	else
		mpz_fdiv_q(scan->index, mpq_numref(coordinate), mpq_denref(coordinate));
	return mpz_get_ui(scan->index);
}

/* GDAL orients each world-coordinate ring clockwise for horizontal ties.
 * The turn at its lexicographically least vertex determines the winding. */
static bool
rtpg_clip_ring_clockwise(const POINTARRAY *ring)
{
	uint32_t count = ring->npoints - 1;
	uint32_t first = 0;
	const POINT2D *p = getPoint2d_cp(ring, first);
	const POINT2D *prev, *next;
	uint32_t i;

	for (i = 0; i < count; i++)
	{
		const POINT2D *q = getPoint2d_cp(ring, i);
		if ((i & 1023U) == 0)
			CHECK_FOR_INTERRUPTS();
		if (!isfinite(q->x) || !isfinite(q->y))
			elog(ERROR, "RASTER_clip: Polygon coordinates are not finite");
		if (q->x < p->x || (q->x == p->x && q->y < p->y))
		{
			first = i;
			p = q;
		}
	}
	i = first;
	do
	{
		i = i ? i - 1 : count - 1;
		prev = getPoint2d_cp(ring, i);
	} while (i != first && prev->x == p->x && prev->y == p->y);
	i = first;
	do
	{
		i = (i + 1) % count;
		next = getPoint2d_cp(ring, i);
	} while (i != first && next->x == p->x && next->y == p->y);
	return rtpg_clip_orientation(prev, p, next) < 0;
}

/* Use scanline centers as exact rationals. An error in an interpolated
 * crossing can change the cell even when both vertex coordinates are
 * far from a center. Retain the GDAL half-open span and horizontal tie. */
static void
rtpg_clip_scan_edge(rtpg_clip_scan *scan, mpq_t a[2], mpq_t b[2], bool clockwise)
{
	int order = mpq_cmp(a[1], b[1]);
	int first, end;
	rtpg_clip_edge *edge;

	if (order == 0)
	{
		int row;
		if ((mpq_cmp(a[0], b[0]) > 0) != clockwise)
			return;
		mpq_sub(scan->work, a[1], scan->half);
		if (mpq_cmp_ui(scan->work, scan->height, 1) >= 0 || mpq_sgn(scan->work) < 0 ||
		    mpz_cmp_ui(mpq_denref(scan->work), 1) != 0)
			return;
		row = mpz_get_ui(mpq_numref(scan->work));
		mpq_add(scan->work, a[0], scan->half);
		first = rtpg_clip_scan_index(scan, scan->work, scan->width, false);
		mpq_add(scan->work, b[0], scan->half);
		end = rtpg_clip_scan_index(scan, scan->work, scan->width, false);
		rtpg_clip_span(scan, row, Min(first, end), Max(first, end));
		return;
	}
	if (order > 0)
	{
		mpq_t *swap = a;
		a = b;
		b = swap;
	}
	mpq_sub(scan->work, a[1], scan->half);
	first = rtpg_clip_scan_index(scan, scan->work, scan->height, true);
	mpq_sub(scan->work, b[1], scan->half);
	end = rtpg_clip_scan_index(scan, scan->work, scan->height, true);
	if (first == end)
		return;

	edge = &scan->edges[scan->count++];
	edge->first_row = first;
	edge->end_row = end;
	mpq_inits(edge->crossing, edge->step, NULL);
	mpq_sub(edge->step, b[0], a[0]);
	mpq_sub(scan->work, b[1], a[1]);
	mpq_div(edge->step, edge->step, scan->work);
	mpq_set_ui(edge->crossing, 2 * first + 1, 2);
	mpq_sub(edge->crossing, edge->crossing, a[1]);
	mpq_mul(edge->crossing, edge->crossing, edge->step);
	mpq_add(edge->crossing, edge->crossing, a[0]);
	mpq_add(edge->crossing, edge->crossing, scan->half);
	edge->dcrossing = mpq_get_d(edge->crossing);
	edge->dstep = mpq_get_d(edge->step);
}

static int
rtpg_clip_edge_order(const void *a, const void *b)
{ return ((const rtpg_clip_edge *)a)->first_row - ((const rtpg_clip_edge *)b)->first_row; }

/* Compute the clipped scanline column in binary64 when the error interval falls
 * strictly inside one pixel column (or clamps to 0 or scan->width), falling back
 * to exact rationals near pixel boundaries or on overflow. */
static int
rtpg_clip_edge_col(rtpg_clip_scan *scan, const rtpg_clip_edge *edge, int row)
{
	double k = row - edge->first_row;
	double val = edge->dcrossing + k * edge->dstep;
	/* mpq_get_d truncates toward zero (<= 1 DBL_EPSILON relative); 4*DBL_EPSILON
	 * covers truncation of both endpoints, k*step, sum, and boundary comparisons. */
	double err =
	    4.0 * DBL_EPSILON * (fabs(edge->dcrossing) + k * fabs(edge->dstep) + fabs(val)) + (8.0 + 2.0 * k) * DBL_MIN;

	if (isfinite(err))
	{
		if (val + err < 1.0)
			return 0;
		if (val - err >= scan->width)
			return scan->width;
		if (val - err >= 0.0 && val + err < scan->width && floor(val - err) == floor(val + err))
			return (int)floor(val - err);
	}
	mpq_set_ui(scan->work, row - edge->first_row, 1);
	mpq_mul(scan->work, scan->work, edge->step);
	mpq_add(scan->work, scan->work, edge->crossing);
	return rtpg_clip_scan_index(scan, scan->work, scan->width, false);
}

static void
rtpg_clip_scan_rows(rtpg_clip_scan *scan)
{
	uint32_t *active = palloc(sizeof(*active) * scan->count);
	/* Parity toggle array avoids qsort(crossings) per scanline row. */
	uint8_t *parity = palloc0((size_t)scan->width + 1);
	uint32_t next = 0, nactive = 0;

	qsort(scan->edges, scan->count, sizeof(*scan->edges), rtpg_clip_edge_order);
	for (int row = 0; next < scan->count || nactive; row++)
	{
		uint32_t remaining = 0;
		int min_col = scan->width, max_col = 0;

		CHECK_FOR_INTERRUPTS();
		if (nactive == 0)
			row = scan->edges[next].first_row;
		while (next < scan->count && scan->edges[next].first_row == row)
			active[nactive++] = next++;
		for (uint32_t i = 0; i < nactive; i++)
		{
			const rtpg_clip_edge *edge = &scan->edges[active[i]];
			int col;

			if ((i & 1023U) == 0)
				CHECK_FOR_INTERRUPTS();
			col = rtpg_clip_edge_col(scan, edge, row);
			parity[col] ^= 1;
			min_col = Min(min_col, col);
			max_col = Max(max_col, col);
			if (row + 1 < edge->end_row)
				active[remaining++] = active[i];
		}
		if (nactive > 0)
		{
			uint8_t *dst = scan->data + (size_t)row * scan->width;
			uint8_t inside = 0;

			for (int x = min_col; x < max_col; x++)
			{
				inside ^= parity[x];
				dst[x] |= inside;
			}
			memset(parity + min_col, 0, (size_t)max_col - (size_t)min_col + 1);
		}
		nactive = remaining;
	}
	pfree(parity);
	pfree(active);
}

typedef struct {
	MemoryContextCallback cb;
	rtpg_clip_scan *scan;
} rtpg_clip_scan_guard;

static void
rtpg_clip_scan_clear(rtpg_clip_scan *scan)
{
	uint32_t i;

	for (i = 0; i < scan->count; i++)
		mpq_clears(scan->edges[i].crossing, scan->edges[i].step, NULL);
	mpq_clears(scan->vertices[0][0],
		   scan->vertices[0][1],
		   scan->vertices[1][0],
		   scan->vertices[1][1],
		   scan->half,
		   scan->work,
		   NULL);
	mpz_clear(scan->index);
}

static void
rtpg_clip_scan_cleanup(void *arg)
{
	rtpg_clip_scan_guard *guard = (rtpg_clip_scan_guard *)arg;

	if (!guard->scan)
		return;
	rtpg_clip_scan_clear(guard->scan);
	guard->scan = NULL;
}

static void
rtpg_clip_burn_polygon(rt_raster mask, POINTARRAY *const *rings, uint32_t nrings, const rtpg_clip_grid *grid)
{
	rtpg_clip_scan *scan = palloc0(sizeof(*scan));
	rtpg_clip_scan_guard *guard;
	size_t capacity = 0;

	for (uint32_t i = 0; i < nrings; i++)
	{
		if (rings[i]->npoints > MaxAllocSize / sizeof(*scan->edges) - capacity)
			elog(ERROR, "RASTER_clip: Too many polygon edges");
		capacity += rings[i]->npoints;
	}
	scan->edges = palloc(sizeof(*scan->edges) * capacity);
	scan->width = rt_raster_get_width(mask);
	scan->height = rt_raster_get_height(mask);
	scan->data = rt_band_get_data(rt_raster_get_band(mask, 0));

	guard = palloc(sizeof(*guard));
	guard->cb.func = rtpg_clip_scan_cleanup;
	guard->cb.arg = guard;
	guard->scan = NULL;
	MemoryContextRegisterResetCallback(CurrentMemoryContext, &guard->cb);

	mpq_inits(scan->vertices[0][0],
		  scan->vertices[0][1],
		  scan->vertices[1][0],
		  scan->vertices[1][1],
		  scan->half,
		  scan->work,
		  NULL);
	mpq_set_ui(scan->half, 1, 2);
	mpz_init(scan->index);
	guard->scan = scan;

	for (uint32_t i = 0; i < nrings; i++)
	{
		const POINTARRAY *ring = rings[i];
		bool clockwise;

		if (ring->npoints < 4)
			continue;
		clockwise = rtpg_clip_ring_clockwise(ring);

		for (uint32_t j = 0; j < ring->npoints; j++)
		{
			const POINT2D *p = getPoint2d_cp(ring, j);
			mpq_t *current = scan->vertices[j % 2];

			CHECK_FOR_INTERRUPTS();
			if (!isfinite(p->x) || !isfinite(p->y) ||
			    !rtpg_clip_rational_pixel(grid, p->x, p->y, current[0], current[1]))
				elog(ERROR, "RASTER_clip: Could not transform polygon vertex to raster coordinates");
			if (j)
				rtpg_clip_scan_edge(scan, scan->vertices[1 - j % 2], current, clockwise);
		}
	}
	if (scan->count)
		rtpg_clip_scan_rows(scan);

	guard->scan = NULL;
	rtpg_clip_scan_clear(scan);
	pfree(scan->edges);
	pfree(scan);
}

static void
rtpg_clip_burn_line(rt_raster mask, const POINTARRAY *points, rtpg_clip_grid *grid)
{
	int size[2] = {rt_raster_get_width(mask), rt_raster_get_height(mask)};
	uint8_t *data = rt_band_get_data(rt_raster_get_band(mask, 0));
	MemoryContext scratch = NULL;
	double ends[2][2];

	if (!grid->have_corners)
	{
		LWGEOM *hull;
		if (!rt_raster_get_convex_hull(mask, &hull))
			elog(ERROR, "RASTER_clip: Could not get convex hull of raster");
		for (uint32_t k = 0; k < 4; k++)
		{
			grid->corners[k] = *getPoint2d_cp(((const LWPOLY *)hull)->rings[0], k);
			if (!isfinite(grid->corners[k].x) || !isfinite(grid->corners[k].y))
				elog(ERROR, "RASTER_clip: Raster footprint coordinates are not finite");
		}
		lwgeom_free(hull);
		grid->have_corners = true;
	}

	/* GDAL visits LineString vertices from last to first. */
	for (uint32_t j = points->npoints; j > 0; j--)
	{
		const POINT2D *p = getPoint2d_cp(points, j - 1);
		const POINT2D *q;
		double *next = ends[j % 2];
		const double *prev = ends[1 - j % 2];
		CHECK_FOR_INTERRUPTS();
		if (!rtpg_clip_world_to_pixel(grid, p->x, p->y, next))
			elog(ERROR, "RASTER_clip: Could not transform line vertex to raster coordinates");
		next[0] = floor(next[0]);
		next[1] = floor(next[1]);
		if (j == points->npoints)
			continue;
		q = getPoint2d_cp(points, j);
		/* Reject only disjoint segments. Moving either endpoint would
		 * alter the line rasterization phase. */
		if (!rtpg_clip_segment_hits_hull(q, p, grid->corners))
			continue;
		if (isfinite(prev[0]) && isfinite(prev[1]) && isfinite(next[0]) && isfinite(next[1]) &&
		    Min(prev[0], next[0]) >= INT32_MIN && Max(prev[0], next[0]) <= INT32_MAX &&
		    Min(prev[1], next[1]) >= INT32_MIN && Max(prev[1], next[1]) <= INT32_MAX)
		{
			int64_t a[2] = {(int64_t)prev[0], (int64_t)prev[1]};
			int64_t b[2] = {(int64_t)next[0], (int64_t)next[1]};
			if (Max(a[0], b[0]) < 0 || Min(a[0], b[0]) >= size[0] || Max(a[1], b[1]) < 0 ||
			    Min(a[1], b[1]) >= size[1])
				continue;
			rtpg_clip_burn_segment(data, size, a, b);
		}
		else
		{
			MemoryContext old;
			if (!scratch)
				scratch =
				    AllocSetContextCreate(CurrentMemoryContext, "ST_Clip line", ALLOCSET_SMALL_SIZES);
			old = MemoryContextSwitchTo(scratch);
			rtpg_clip_burn_distant_segment(data, size, q, p, grid);
			MemoryContextSwitchTo(old);
			MemoryContextReset(scratch);
		}
	}
	if (scratch)
		MemoryContextDelete(scratch);
}

/* Accumulate each member on the original grid. Overlay can move an edge
 * across a cell center, or change the phase of a line at a crossing. */
static void
rtpg_clip_burn_geometry(rt_raster mask, const LWGEOM *geom, rtpg_clip_grid *grid)
{
	CHECK_FOR_INTERRUPTS();
	check_stack_depth();
	if (lwgeom_is_empty(geom))
		return;

	switch (geom->type)
	{
	case POINTTYPE: {
		const POINT2D *p = getPoint2d_cp(((const LWPOINT *)geom)->point, 0);
		double pixel[2];
		if (!rtpg_clip_world_to_pixel(grid, p->x, p->y, pixel))
			elog(ERROR, "RASTER_clip: Could not transform point to raster coordinates");
		if (pixel[0] >= 0 && pixel[0] < rt_raster_get_width(mask) && pixel[1] >= 0 &&
		    pixel[1] < rt_raster_get_height(mask))
		{
			uint8_t *data = rt_band_get_data(rt_raster_get_band(mask, 0));
			data[(size_t)pixel[1] * rt_raster_get_width(mask) + (size_t)pixel[0]] = 1;
		}
		break;
	}
	case LINETYPE:
		rtpg_clip_burn_line(mask, ((const LWLINE *)geom)->points, grid);
		break;
	case POLYGONTYPE: {
		const LWPOLY *poly = (const LWPOLY *)geom;
		rtpg_clip_burn_polygon(mask, poly->rings, poly->nrings, grid);
		break;
	}
	case TRIANGLETYPE:
		rtpg_clip_burn_polygon(mask, &((const LWTRIANGLE *)geom)->points, 1, grid);
		break;
	default:
		if (lwgeom_is_collection(geom) && geom->type != COMPOUNDTYPE && geom->type != CURVEPOLYTYPE)
		{
			const LWCOLLECTION *collection = (const LWCOLLECTION *)geom;
			for (uint32_t i = 0; i < collection->ngeoms; i++)
				rtpg_clip_burn_geometry(mask, collection->geoms[i], grid);
		}
		else if (lwgeom_type_arc(geom))
		{
			/* Match the stroking used by LWGEOM2GEOS. */
			LWGEOM *linear = lwgeom_stroke(geom, 32);
			if (!linear || linear->type == geom->type)
				elog(ERROR, "RASTER_clip: Could not linearize input geometry");
			rtpg_clip_burn_geometry(mask, linear, grid);
			lwgeom_free(linear);
		}
		else
			elog(ERROR, "RASTER_clip: Unsupported input geometry");
	}
}

static rt_raster
rtpg_clip_array_mask(ArrayType *array, rt_raster raster, int32_t srid, const double gt[6])
{
	ArrayIterator iterator = array_create_iterator(array, 0, NULL);
	rtpg_clip_grid grid = {0};
	rt_raster mask = NULL;
	Datum element;
	bool isnull;
	bool empty = rt_raster_is_empty(raster) || rt_raster_get_num_bands(raster) == 0;

	while (array_iterate(iterator, &element, &isnull))
	{
		GSERIALIZED *member;
		if (isnull)
			continue;

		member = (GSERIALIZED *)PG_DETOAST_DATUM(element);
		if (clamp_srid(gserialized_get_srid(member)) != srid)
			elog(ERROR, "Geometry provided does not have the same SRID as the raster");

		if (!empty && !gserialized_is_empty(member))
		{
			LWGEOM *geom;
			if (!mask)
			{
				double left = gt[1] * gt[5], right = gt[2] * gt[4];
				for (uint32_t i = 0; i < 6; i++)
					if (!isfinite(gt[i]))
						elog(ERROR, "RASTER_clip: The raster geotransform is not finite");
				memcpy(grid.gt, gt, sizeof(grid.gt));
				grid.det = left - right;
				grid.det_error = rtpg_clip_transform_error(left, right);
				mask = rt_raster_clone(raster, 0);
				if (!mask || rt_raster_generate_new_band(mask, PT_8BUI, 0, true, 0, 0) < 0)
					elog(ERROR, "RASTER_clip: Could not create mask");
				/* Direct writes below bypass the band setter. */
				rt_band_set_isnodata_flag(rt_raster_get_band(mask, 0), false);
			}
			geom = rtpg_clip_geom_2d(member);
			rtpg_clip_burn_geometry(mask, geom, &grid);
			lwgeom_free(geom);
		}
		if (PointerGetDatum(member) != element)
			pfree(member);
	}
	array_free_iterator(iterator);
	return mask ? mask : rt_raster_new(0, 0);
}

/* An empty mask takes the type minimum. Full coverage needs no marker. */
static bool
rtpg_clip_array_nodata(rt_band input, rt_band mask, double *nodata)
{
	const uint8_t *selected;
	size_t count = (size_t)rt_band_get_width(input) * rt_band_get_height(input);

	if (!mask)
		return true;
	selected = rt_band_get_data(mask);
	if (!memchr(selected, 0, count))
		return false;
	if (!rt_band_find_masked_nodata(input, selected, nodata))
		ereport(
		    ERROR,
		    (errcode(ERRCODE_DATA_EXCEPTION),
		     errmsg("No unused NODATA value for clipped %s band", rt_pixtype_name(rt_band_get_pixtype(input))),
		     errhint("Pass an explicit NODATA value to allow that value to mask data pixels.")));
	return true;
}

/* Array masks, input and output use the same grid and pixel type. Copy
 * stored samples directly so infinities and NaN payloads survive the clip. */
static void
rtpg_clip_array_copy(rt_band input, rt_band output, rt_band mask)
{
	const uint8_t *selected = rt_band_get_data(mask);
	const uint8_t *src = NULL;
	uint8_t *dst = rt_band_get_data(output);
	int pixel_size = rt_pixtype_size_for(__func__, rt_band_get_pixtype(input));
	uint16_t width = rt_band_get_width(input);
	uint16_t height = rt_band_get_height(input);
	bool all_nodata = rt_band_get_isnodata_flag(output);
	bool input_has_nodata = rt_band_get_hasnodata_flag(input);

	if (pixel_size < 1 || !selected || !dst)
		elog(ERROR, "RASTER_clip: Invalid mask or output band");

	for (uint32_t y = 0; y < height; y++)
	{
		CHECK_FOR_INTERRUPTS();
		for (uint32_t x = 0; x < width; x++)
		{
			size_t pixel = (size_t)y * width + x;
			size_t offset = pixel * (size_t)pixel_size;

			if (!selected[pixel])
				continue;

			/* A disjoint mask must not open an out-of-database band. */
			if (!src)
			{
				src = rt_band_get_data(input);
				if (!src)
					elog(ERROR, "RASTER_clip: Could not get input band data");
			}
			if (input_has_nodata || all_nodata)
			{
				double value;
				bool missing = false;
				if (!rt_band_get_pixel(input, x, y, &value, &missing))
					elog(ERROR, "RASTER_clip: Could not get pixel value");
				if (missing)
					continue;
				if (all_nodata && !rt_band_clamped_value_is_nodata(output, value))
				{
					all_nodata = false;
					rt_band_set_isnodata_flag(output, false);
				}
			}
			memcpy(dst + offset, src + offset, (size_t)pixel_size);
		}
	}
}

static Datum
raster_clip(PG_FUNCTION_ARGS, bool geom_array)
{
	const int geom_arg = geom_array ? 1 : 2;
	rt_pgraster *pgraster = NULL;
	double gt[6] = {0};
	int32_t srid = SRID_UNKNOWN;

	rt_pgraster *pgrtn = NULL;
	rt_raster rtn = NULL;

	GSERIALIZED *gser = NULL;
	LWGEOM *geom = NULL;

	ArrayType *array;
	Oid etype;
	Datum *e;
	bool *nulls;

	int16 typlen;
	bool typbyval;
	char typalign;

	int k = 0;
	rtpg_clip_arg arg = NULL;

	rt_pixtype pixtype;
	int hasnodata;
	double nodataval;

	double offset[4] = {0.};
	int width = 0;
	int height = 0;
	int mask_width = 0;
	int mask_height = 0;
	rt_band input_band = NULL;
	rt_band mask_band = NULL;
	rt_band output_band = NULL;
	double value;
	bool isnodata;

	POSTGIS_RT_DEBUG(3, "Starting...");

	/* raster or geometry is NULL, return NULL */
	if (PG_ARGISNULL(0) || PG_ARGISNULL(geom_arg))
		PG_RETURN_NULL();

	/* init arg */
	arg = rtpg_clip_arg_init();
	if (arg == NULL)
	{
		elog(ERROR, "RASTER_clip: Could not initialize argument structure");
		PG_RETURN_NULL();
	}

	/* raster (0) */
	pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));

	/* Get raster object */
	arg->raster = rt_raster_deserialize(pgraster, FALSE);
	if (arg->raster == NULL)
	{
		rtpg_clip_arg_destroy(arg);
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_clip: Could not deserialize raster");
		PG_RETURN_NULL();
	}

	/* raster is empty, return empty raster */
	if (!geom_array && (rt_raster_is_empty(arg->raster) || rt_raster_get_num_bands(arg->raster) == 0))
	{
		elog(NOTICE, "Input raster is empty or has no bands. Returning empty raster");

		rtpg_clip_arg_destroy(arg);
		PG_FREE_IF_COPY(pgraster, 0);

		rtn = rt_raster_new(0, 0);
		if (rtn == NULL)
		{
			elog(ERROR, "RASTER_clip: Could not create empty raster");
			PG_RETURN_NULL();
		}

		pgrtn = rt_raster_serialize(rtn);
		rt_raster_destroy(rtn);
		if (NULL == pgrtn)
			PG_RETURN_NULL();

		SET_VARSIZE(pgrtn, pgrtn->size);
		PG_RETURN_POINTER(pgrtn);
	}

	/* metadata */
	rt_raster_get_geotransform_matrix(arg->raster, gt);
	srid = clamp_srid(rt_raster_get_srid(arg->raster));

	if (geom_array)
	{
		array = PG_GETARG_ARRAYTYPE_P(geom_arg);
		arg->mask = rtpg_clip_array_mask(array, arg->raster, srid, gt);
		PG_FREE_IF_COPY(array, geom_arg);

		/* Validate members first, then preserve the grid when there are no samples. */
		if (rt_raster_is_empty(arg->raster) || rt_raster_get_num_bands(arg->raster) == 0)
		{
			rtpg_clip_arg_destroy(arg);
			PG_FREE_IF_COPY(pgraster, 0);
			PG_RETURN_DATUM(PG_GETARG_DATUM(0));
		}
	}
	else
	{
		gser = PG_GETARG_GSERIALIZED_P(geom_arg);
		if (srid != clamp_srid(gserialized_get_srid(gser)))
		{
			elog(NOTICE, "Geometry provided does not have the same SRID as the raster. Returning NULL");

			rtpg_clip_arg_destroy(arg);
			PG_FREE_IF_COPY(pgraster, 0);
			PG_FREE_IF_COPY(gser, 2);
			PG_RETURN_NULL();
		}

		if (!PG_ARGISNULL(4) && !PG_GETARG_BOOL(4))
			arg->extenttype = ET_FIRST;

		geom = rtpg_clip_intersection(arg->raster, gser);
		PG_FREE_IF_COPY(gser, 2);
	}

	/* A cropped scalar clip with no intersection returns an empty raster. */
	if (!geom_array && lwgeom_is_empty(geom) && arg->extenttype == ET_INTERSECTION)
	{
		elog(NOTICE, "The input raster and input geometry do not intersect. Returning empty raster");

		rtpg_clip_arg_destroy(arg);
		PG_FREE_IF_COPY(pgraster, 0);
		lwgeom_free(geom);

		rtn = rt_raster_new(0, 0);
		if (rtn == NULL)
		{
			elog(ERROR, "RASTER_clip: Could not create empty raster");
			PG_RETURN_NULL();
		}

		pgrtn = rt_raster_serialize(rtn);
		rt_raster_destroy(rtn);
		if (NULL == pgrtn)
			PG_RETURN_NULL();

		SET_VARSIZE(pgrtn, pgrtn->size);
		PG_RETURN_POINTER(pgrtn);
	}

	/* nband (1) */
	if (!geom_array && !PG_ARGISNULL(1))
	{
		uint32_t band_count = 0;

		array = PG_GETARG_ARRAYTYPE_P(1);
		etype = ARR_ELEMTYPE(array);
		get_typlenbyvalalign(etype, &typlen, &typbyval, &typalign);

		switch (etype)
		{
		case INT2OID:
		case INT4OID:
			break;
		default:
			rtpg_clip_arg_destroy(arg);
			PG_FREE_IF_COPY(pgraster, 0);
			lwgeom_free(geom);
			elog(ERROR, "RASTER_clip: Invalid data type for band indexes");
			PG_RETURN_NULL();
			break;
		}

		deconstruct_array(array, etype, typlen, typbyval, typalign, &e, &nulls, &(arg->numbands));

		arg->band = palloc(sizeof(struct rtpg_clip_band_t) * arg->numbands);
		if (arg->band == NULL)
		{
			rtpg_clip_arg_destroy(arg);
			PG_FREE_IF_COPY(pgraster, 0);
			lwgeom_free(geom);
			elog(ERROR, "RASTER_clip: Could not allocate memory for band arguments");
			PG_RETURN_NULL();
		}

		for (uint32_t i = 0; i < (uint32_t)arg->numbands; i++)
		{
			if (nulls[i])
				continue;

			switch (etype)
			{
			case INT2OID:
				arg->band[band_count].nband = DatumGetInt16(e[i]) - 1;
				break;
			case INT4OID:
				arg->band[band_count].nband = DatumGetInt32(e[i]) - 1;
				break;
			}

			band_count++;
		}

		if (band_count < (uint32_t)arg->numbands)
		{
			arg->band = repalloc(arg->band, sizeof(struct rtpg_clip_band_t) * band_count);
			if (arg->band == NULL)
			{
				rtpg_clip_arg_destroy(arg);
				PG_FREE_IF_COPY(pgraster, 0);
				lwgeom_free(geom);
				elog(ERROR, "RASTER_clip: Could not reallocate memory for band arguments");
				PG_RETURN_NULL();
			}

			arg->numbands = (int)band_count;
		}

		/* validate band */
		for (uint32_t i = 0; i < (uint32_t)arg->numbands; i++)
		{
			if (!rt_raster_has_band(arg->raster, arg->band[i].nband))
			{
				elog(NOTICE, "Band at index %d not found in raster", arg->band[i].nband + 1);
				rtpg_clip_arg_destroy(arg);
				PG_FREE_IF_COPY(pgraster, 0);
				lwgeom_free(geom);
				PG_RETURN_NULL();
			}

			arg->band[i].hasnodata = 0;
			arg->band[i].nodataval = 0;
		}
	}
	else
	{
		arg->numbands = rt_raster_get_num_bands(arg->raster);

		/* raster may have no bands */
		if (arg->numbands)
		{
			arg->band = palloc(sizeof(struct rtpg_clip_band_t) * arg->numbands);
			if (arg->band == NULL)
			{

				rtpg_clip_arg_destroy(arg);
				PG_FREE_IF_COPY(pgraster, 0);
				lwgeom_free(geom);

				elog(ERROR, "RASTER_clip: Could not allocate memory for band arguments");
				PG_RETURN_NULL();
			}

			for (uint32_t i = 0; i < (uint32_t)arg->numbands; i++)
			{
				arg->band[i].nband = (int)i;
				arg->band[i].hasnodata = 0;
				arg->band[i].nodataval = 0;
			}
		}
	}

	/* Apply scalar nodata to every band in the array overload. */
	if (geom_array)
	{
		if (!PG_ARGISNULL(2))
		{
			double nodata = PG_GETARG_FLOAT8(2);
			uint32_t band_count = (uint32_t)arg->numbands;
			for (uint32_t i = 0; i < band_count; i++)
			{
				arg->band[i].hasnodata = 1;
				arg->band[i].nodataval = nodata;
			}
		}
	}
	else if (!PG_ARGISNULL(3))
	{
		array = PG_GETARG_ARRAYTYPE_P(3);
		etype = ARR_ELEMTYPE(array);
		get_typlenbyvalalign(etype, &typlen, &typbyval, &typalign);

		switch (etype)
		{
		case FLOAT4OID:
		case FLOAT8OID:
			break;
		default:
			rtpg_clip_arg_destroy(arg);
			PG_FREE_IF_COPY(pgraster, 0);
			lwgeom_free(geom);
			elog(ERROR, "RASTER_clip: Invalid data type for NODATA values");
			PG_RETURN_NULL();
			break;
		}

		deconstruct_array(array, etype, typlen, typbyval, typalign, &e, &nulls, &k);

		/* it doesn't matter if there are more nodataval */
		/* an empty array has no element to cap j to, so skip the loop */
		for (int32_t i = 0, j = 0; k > 0 && i < arg->numbands; i++, j++)
		{
			/* cap j to the last nodataval element */
			if (j >= k)
				j = k - 1;

			if (nulls[j])
				continue;

			arg->band[i].hasnodata = 1;
			switch (etype)
			{
			case FLOAT4OID:
				arg->band[i].nodataval = DatumGetFloat4(e[j]);
				break;
			case FLOAT8OID:
				arg->band[i].nodataval = DatumGetFloat8(e[j]);
				break;
			}
		}
	}

	if (!geom_array)
	{
		arg->mask = rtpg_clip_mask(arg->raster, geom, !PG_ARGISNULL(5) && PG_GETARG_BOOL(5));
		lwgeom_free(geom);
	}

	if (arg->mask == NULL)
	{
		rtpg_clip_arg_destroy(arg);
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_clip: Could not rasterize intersection geometry");
		PG_RETURN_NULL();
	}

	if (geom_array)
	{
		/* The array mask was built on the input grid. Both offsets are zero.
		 * Recomputing them through an inverse transform can round the origin
		 * to an adjacent cell, even when the two transforms are identical. */
		rtn = rt_raster_clone(arg->raster, 0);
	}
	else if (!rt_raster_from_two_rasters(arg->raster, arg->mask, arg->extenttype, &rtn, offset))
		rtn = NULL;

	if (!rtn)
	{
		rtpg_clip_arg_destroy(arg);
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_clip: Could not compute extent of rasters");
		PG_RETURN_NULL();
	}

	width = rt_raster_get_width(rtn);
	height = rt_raster_get_height(rtn);
	mask_width = rt_raster_get_width(arg->mask);
	mask_height = rt_raster_get_height(arg->mask);
	mask_band = rt_raster_get_band(arg->mask, 0);

	for (uint32_t i = 0; i < (uint32_t)arg->numbands; i++)
	{
		input_band = rt_raster_get_band(arg->raster, arg->band[i].nband);
		if (!input_band)
		{
			rtpg_clip_arg_destroy(arg);
			PG_FREE_IF_COPY(pgraster, 0);
			elog(ERROR, "RASTER_clip: Could not get input band at index %d", arg->band[i].nband);
			PG_RETURN_NULL();
		}

		/* band metadata */
		pixtype = rt_band_get_pixtype(input_band);

		if (arg->band[i].hasnodata)
		{
			hasnodata = 1;
			nodataval = arg->band[i].nodataval;
		}
		else if (rt_band_get_hasnodata_flag(input_band))
		{
			hasnodata = 1;
			rt_band_get_nodata(input_band, &nodataval);
		}
		else
		{
			nodataval = rt_band_get_min_value(input_band);
			hasnodata = geom_array && rtpg_clip_array_nodata(input_band, mask_band, &nodataval);
		}

		if (geom_array && hasnodata)
			rt_raster_generate_nodata_band(rtn, pixtype, nodataval, (int)i);
		else
			rt_raster_generate_new_band(rtn, pixtype, nodataval, hasnodata, nodataval, (int)i);

		if (rt_band_get_isnodata_flag(input_band))
		{
			continue;
		}

		/*
		 * Output bands are packed densely in request order, regardless of
		 * the source band numbers used to populate them.
		 */
		output_band = rt_raster_get_band(rtn, (int)i);
		if (!output_band)
		{
			rtpg_clip_arg_destroy(arg);
			PG_FREE_IF_COPY(pgraster, 0);
			elog(ERROR, "RASTER_clip: Could not get output band at index %u", i);
			PG_RETURN_NULL();
		}

		if (!mask_band)
		{
			continue;
		}

		if (geom_array)
		{
			rtpg_clip_array_copy(input_band, output_band, mask_band);
			continue;
		}

		for (int y = 0; y < height; y++)
		{
			for (int x = 0; x < width; x++)
			{
				int mask_x = x - (int)offset[2];
				int mask_y = y - (int)offset[3];
				int input_x = x - (int)offset[0];
				int input_y = y - (int)offset[1];

				if (!(mask_x >= 0 && mask_x < mask_width && mask_y >= 0 && mask_y < mask_height))
				{
					continue;
				}

				if (!rt_band_get_pixel(mask_band, mask_x, mask_y, &value, &isnodata))
				{
					rtpg_clip_arg_destroy(arg);
					PG_FREE_IF_COPY(pgraster, 0);
					elog(ERROR, "RASTER_clip: Could not get pixel value");
					PG_RETURN_NULL();
				}

				if (isnodata)
				{
					continue;
				}

				if (!rt_band_get_pixel(input_band, input_x, input_y, &value, &isnodata))
				{
					rtpg_clip_arg_destroy(arg);
					PG_FREE_IF_COPY(pgraster, 0);
					elog(ERROR, "RASTER_clip: Could not get pixel value");
					PG_RETURN_NULL();
				}

				if (isnodata)
				{
					continue;
				}

				rt_band_set_pixel(output_band, x, y, value, NULL);
			}
		}
	}

	rtpg_clip_arg_destroy(arg);
	PG_FREE_IF_COPY(pgraster, 0);

	pgrtn = rt_raster_serialize(rtn);
	rt_raster_destroy(rtn);

	POSTGIS_RT_DEBUG(3, "Finished");

	if (!pgrtn)
		PG_RETURN_NULL();

	SET_VARSIZE(pgrtn, pgrtn->size);
	PG_RETURN_POINTER(pgrtn);
}

PG_FUNCTION_INFO_V1(RASTER_clip);
Datum
RASTER_clip(PG_FUNCTION_ARGS)
{ return raster_clip(fcinfo, false); }

PG_FUNCTION_INFO_V1(RASTER_clip_geom_array);
Datum
RASTER_clip_geom_array(PG_FUNCTION_ARGS)
{ return raster_clip(fcinfo, true); }

/**
 * Reclassify the specified bands of the raster
 */

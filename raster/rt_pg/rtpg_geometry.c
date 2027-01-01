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

#include <postgres.h>
#include <fmgr.h>
#include <funcapi.h>
#include <miscadmin.h>
#include <executor/spi.h>
#include <utils/lsyscache.h> /* for get_typlenbyvalalign */
#include <utils/array.h> /* for ArrayType */
#include <catalog/pg_type.h> /* for INT2OID, INT4OID, FLOAT4OID, FLOAT8OID and TEXTOID */
#include <utils/builtins.h> /* for text_to_cstring() */

#include "../../postgis_config.h"

#include "access/htup_details.h" /* for heap_form_tuple() */
#include "lwgeom_pg.h"

#include "rtpostgis.h"
#include "rtpg_internal.h"

Datum RASTER_envelope(PG_FUNCTION_ARGS);
Datum RASTER_convex_hull(PG_FUNCTION_ARGS);
Datum RASTER_dumpAsPolygons(PG_FUNCTION_ARGS);
Datum RASTER_intersectionWindow(PG_FUNCTION_ARGS);

/* Get pixel geographical shape */
Datum RASTER_getPixelPolygons(PG_FUNCTION_ARGS);

/* Get pixel centroid points */
Datum RASTER_getPixelCentroids(PG_FUNCTION_ARGS);

/* Get raster band's polygon */
Datum RASTER_getPolygon(PG_FUNCTION_ARGS);

/* rasterize a geometry */
Datum RASTER_asRaster(PG_FUNCTION_ARGS);

/* raster extent aggregate */
Datum RASTER_rasterExtent_transfn(PG_FUNCTION_ARGS);
Datum RASTER_rasterExtent_combinefn(PG_FUNCTION_ARGS);
Datum RASTER_rasterExtent_serialfn(PG_FUNCTION_ARGS);
Datum RASTER_rasterExtent_deserialfn(PG_FUNCTION_ARGS);
Datum RASTER_rasterExtent_finalfn(PG_FUNCTION_ARGS);

/* raster <-> world geometry coordinate transformation */
Datum RASTER_rasterToWorld(PG_FUNCTION_ARGS);
Datum RASTER_worldToRaster(PG_FUNCTION_ARGS);

static int
rtpg_lwgeom_needs_curve_linearize(const LWGEOM *geom)
{
	uint32_t i;
	const LWCOLLECTION *collection;

	/*
	 * GDAL 3.14 linearizes OGR curve geometries in
	 * GDALRasterizeGeometries(). Older versions ignore them. NURBSCURVE is
	 * not an OGR geometry type, so it must always be linearized here.
	 */
#if GDAL_VERSION_NUM >= GDAL_COMPUTE_VERSION(3, 14, 0)
	if (geom->type == NURBSCURVETYPE)
#else
	if (lwgeom_type_arc(geom))
#endif
		return LW_TRUE;

	if (!lwgeom_is_collection(geom))
		return LW_FALSE;

	collection = (const LWCOLLECTION *)geom;
	for (i = 0; i < collection->ngeoms; i++)
	{
		if (rtpg_lwgeom_needs_curve_linearize(collection->geoms[i]))
			return LW_TRUE;
	}

	return LW_FALSE;
}

/* ---------------------------------------------------------------- */
/*  Raster envelope                                                 */
/* ---------------------------------------------------------------- */
PG_FUNCTION_INFO_V1(RASTER_envelope);
Datum RASTER_envelope(PG_FUNCTION_ARGS)
{
	rt_pgraster *pgraster;
	rt_raster raster;
	LWGEOM *geom = NULL;
	GSERIALIZED* gser = NULL;
	size_t gser_size;
	bool success = true;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	pgraster = (rt_pgraster *) PG_DETOAST_DATUM_SLICE(
		PG_GETARG_DATUM(0),
		0,
		sizeof(struct rt_raster_serialized_t)
	);
	raster = rt_raster_deserialize(pgraster, TRUE);

	if (!raster) {
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_envelope: Could not deserialize raster");
		PG_RETURN_NULL();
	}

	success = rt_raster_get_envelope_geom(raster, &geom);

	rt_raster_destroy(raster);
	PG_FREE_IF_COPY(pgraster, 0);

	if (!success)
	{
		elog(ERROR, "RASTER_envelope: Could not get raster's envelope");
		PG_RETURN_NULL();
	}
	else if (geom == NULL) {
		elog(NOTICE, "Raster's envelope is NULL");
		PG_RETURN_NULL();
	}

	gser = gserialized_from_lwgeom(geom, &gser_size);
	lwgeom_free(geom);

	SET_VARSIZE(gser, gser_size);
	PG_RETURN_POINTER(gser);
}

/**
 * Return the convex hull of this raster
 */
/* ---------------------------------------------------------------- */
/*  Raster convex hull                                              */
/* ---------------------------------------------------------------- */
PG_FUNCTION_INFO_V1(RASTER_convex_hull);
Datum RASTER_convex_hull(PG_FUNCTION_ARGS)
{
	rt_pgraster *pgraster;
	rt_raster raster;
	LWGEOM *geom = NULL;
	GSERIALIZED* gser = NULL;
	size_t gser_size;
	bool success = true;

	bool minhull = FALSE;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	/* # of args */
	if (PG_NARGS() > 1)
		minhull = TRUE;

	if (!minhull) {
		pgraster = (rt_pgraster *) PG_DETOAST_DATUM_SLICE(PG_GETARG_DATUM(0), 0, sizeof(struct rt_raster_serialized_t));
		raster = rt_raster_deserialize(pgraster, TRUE);
	}
	else {
		pgraster = (rt_pgraster *) PG_DETOAST_DATUM(PG_GETARG_DATUM(0));
		raster = rt_raster_deserialize(pgraster, FALSE);
	}

	if (!raster) {
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_convex_hull: Could not deserialize raster");
		PG_RETURN_NULL();
	}

	if (!minhull)
		success = rt_raster_get_convex_hull(raster, &geom);
	else {
		int nband = -1;

		/* get arg 1 */
		if (!PG_ARGISNULL(1)) {
			nband = PG_GETARG_INT32(1);
			if (!rt_raster_has_band(raster, nband - 1)) {
				elog(NOTICE, "Invalid band index (must use 1-based). Returning NULL");
				rt_raster_destroy(raster);
				PG_FREE_IF_COPY(pgraster, 0);
				PG_RETURN_NULL();
			}
			nband = nband - 1;
		}

		success = rt_raster_get_perimeter(raster, nband, &geom);
	}

	rt_raster_destroy(raster);
	PG_FREE_IF_COPY(pgraster, 0);

	if (!success)
	{
		elog(ERROR, "RASTER_convex_hull: Could not get raster's convex hull");
		PG_RETURN_NULL();
	}
	else if (geom == NULL) {
		elog(NOTICE, "Raster's convex hull is NULL");
		PG_RETURN_NULL();
	}

	gser = gserialized_from_lwgeom(geom, &gser_size);
	lwgeom_free(geom);

	SET_VARSIZE(gser, gser_size);
	PG_RETURN_POINTER(gser);
}

#define VALUES_LENGTH 2

/**
 * Return whether an equal-valued, unmasked pair crosses the crop boundary.
 * GDALPolygonize uses four-connected components for integer bands.
 */
static bool
rtpg_polygonize_crosses_edge(rt_band band, const uint16_t *inside, const uint16_t *outside)
{
	double a, b;
	bool nodata;

	if (!rt_band_get_pixel(band, inside[0], inside[1], &a, &nodata))
		return true;
	if (nodata)
		return false;
	if (!rt_band_get_pixel(band, outside[0], outside[1], &b, NULL))
		return true;
#if POSTGIS_GDAL_VERSION < 30500
	/* Older GDALPolygonize reads UInt32 values into a signed Int32 buffer. */
	if (a >= INT32_MAX && b >= INT32_MAX)
		return true;
#endif
	return a == b;
}

/**
 * Copy a small window only when it retains whole components. Masking pixels
 * with ST_Clip can lose boundary contacts or split a component that connects
 * outside the window, even when its final intersection has the same area.
 */
static rt_raster
rtpg_polygonize_window(rt_raster raster, rt_band band, const GSERIALIZED *geom)
{
	const uint16_t size[] = {rt_raster_get_width(raster), rt_raster_get_height(raster)};
	const rt_pixtype pixtype = rt_band_get_pixtype(band);
	GBOX box;
	double gt[6], bounds[2][2], nodata = 0;
	const bool hasnodata = rt_band_get_hasnodata_flag(band);
	uint16_t lo[2], hi[2];
	uint64_t window_width, raster_width = size[0];
	rt_raster window;
	rt_band window_band;

	if (!size[0] || !size[1] || rt_band_is_offline(band) || pixtype > PT_32BUI ||
	    gserialized_get_gbox_p(geom, &box) == LW_FAILURE)
		return NULL;

	rt_raster_get_geotransform_matrix(raster, gt);
	if (gt[2] || gt[4])
		return NULL;

	bounds[0][0] = box.xmin;
	bounds[0][1] = box.xmax;
	bounds[1][0] = box.ymin;
	bounds[1][1] = box.ymax;
	for (uint32_t axis = 0; axis < 2; axis++)
	{
		const double origin = gt[axis * 3];
		const double scale = gt[axis * 4 + 1];
		double first, last;

		/* Rebasing the origin must leave GDAL's pixel corners bit-exact. */
		if (!scale || trunc(scale) != scale || trunc(origin) != origin ||
		    !(fabs(origin) + fabs(scale) * size[axis] < 0x1p52))
			return NULL;

		first = (bounds[axis][scale < 0] - origin) / scale;
		last = (bounds[axis][scale > 0] - origin) / scale;
		if (!isfinite(first) || !isfinite(last) || first > size[axis] || last < 0)
			return NULL;

		/* Keep a pixel beyond both bounds, including exact edge contacts. */
		lo[axis] = Max(0, floor(first) - 1);
		hi[axis] = Min(size[axis], ceil(last) + 1);
	}

	/* A large window brings little benefit and still incurs a copy. */
	window_width = hi[0] - lo[0];
	if (window_width * (hi[1] - lo[1]) * 2 > raster_width * size[1])
		return NULL;

	for (uint32_t axis = 0; axis < 2; axis++)
	{
		const uint32_t along = 1 - axis;
		for (uint16_t i = lo[along]; i < hi[along]; i++)
		{
			uint16_t inside[2], outside[2];
			inside[along] = outside[along] = i;
			if (lo[axis])
			{
				inside[axis] = lo[axis];
				outside[axis] = lo[axis] - 1;
				if (rtpg_polygonize_crosses_edge(band, inside, outside))
					return NULL;
			}
			if (hi[axis] < size[axis])
			{
				inside[axis] = hi[axis] - 1;
				outside[axis] = hi[axis];
				if (rtpg_polygonize_crosses_edge(band, inside, outside))
					return NULL;
			}
		}
	}

	window = rt_raster_new(hi[0] - lo[0], hi[1] - lo[1]);
	if (!window)
		return NULL;
	gt[0] += lo[0] * gt[1];
	gt[3] += lo[1] * gt[5];
	rt_raster_set_geotransform_matrix(window, gt);
	rt_raster_set_srid(window, rt_raster_get_srid(raster));
	if (hasnodata)
		rt_band_get_nodata(band, &nodata);
	if (rt_raster_generate_new_band(window, pixtype, nodata, hasnodata, nodata, 0) < 0)
	{
		rt_raster_destroy_with_bands(window);
		return NULL;
	}

	window_band = rt_raster_get_band(window, 0);
	for (uint16_t y = lo[1]; y < hi[1]; y++)
	{
		uint16_t count;
		void *pixels;
		if (rt_band_get_pixel_line(band, lo[0], y, hi[0] - lo[0], &pixels, &count))
		{
			const bool written = rt_band_set_pixel_line(window_band, 0, y - lo[1], pixels, count);
			rtdealloc(pixels);
			if (written)
				continue;
		}
		rt_raster_destroy_with_bands(window);
		return NULL;
	}
	return window;
}

PG_FUNCTION_INFO_V1(RASTER_intersectionWindow);
Datum
RASTER_intersectionWindow(PG_FUNCTION_ARGS)
{
	rt_pgraster *pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));
	rt_raster raster = rt_raster_deserialize(pgraster, FALSE);
	int32_t nband = PG_GETARG_INT32(1);
	rt_raster window = NULL;
	rt_pgraster *result;

	if (!raster)
		elog(ERROR, "Could not deserialize raster");

	if (nband > 0 && nband <= rt_raster_get_num_bands(raster))
	{
		rt_band band = rt_raster_get_band(raster, nband - 1);
		if (!rt_band_get_isnodata_flag(band))
		{
			GSERIALIZED *geom = PG_GETARG_GSERIALIZED_P(2);
			window = rtpg_polygonize_window(raster, band, geom);
			PG_FREE_IF_COPY(geom, 2);
		}
	}
	rt_raster_destroy_with_bands(raster);
	PG_FREE_IF_COPY(pgraster, 0);

	if (!window)
		PG_RETURN_NULL();

	/* Preserve the full-band intersection test's behavior in nodata holes. */
	result = rt_band_check_is_nodata(rt_raster_get_band(window, 0)) ? NULL : rt_raster_serialize(window);
	rt_raster_destroy_with_bands(window);
	if (!result)
		PG_RETURN_NULL();

	SET_VARSIZE(result, result->size);
	PG_RETURN_POINTER(result);
}

PG_FUNCTION_INFO_V1(RASTER_dumpAsPolygons);
Datum RASTER_dumpAsPolygons(PG_FUNCTION_ARGS) {
	FuncCallContext *funcctx;
	TupleDesc tupdesc;
	rt_geomval geomval;
	rt_geomval geomval2;
	int call_cntr;
	int max_calls;

	/* stuff done only on the first call of the function */
	if (SRF_IS_FIRSTCALL()) {
		MemoryContext oldcontext;
		int numbands;
		rt_pgraster *pgraster = NULL;
		rt_raster raster = NULL;
		int nband;
		bool exclude_nodata_value = TRUE;
		int nElements;

		POSTGIS_RT_DEBUG(2, "RASTER_dumpAsPolygons first call");

		/* create a function context for cross-call persistence */
		funcctx = SRF_FIRSTCALL_INIT();

		/* switch to memory context appropriate for multiple function calls */
		oldcontext = MemoryContextSwitchTo(funcctx->multi_call_memory_ctx);

		/* Get input arguments */
		if (PG_ARGISNULL(0)) {
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}
		pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));
		raster = rt_raster_deserialize(pgraster, FALSE);
		if (!raster) {
			PG_FREE_IF_COPY(pgraster, 0);
			ereport(ERROR, (
				errcode(ERRCODE_OUT_OF_MEMORY),
				errmsg("Could not deserialize raster")
			));
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}

		if (!PG_ARGISNULL(1))
			nband = PG_GETARG_UINT32(1);
		else
			nband = 1; /* By default, first band */

		POSTGIS_RT_DEBUGF(3, "band %d", nband);
		numbands = rt_raster_get_num_bands(raster);

		if (nband < 1 || nband > numbands) {
			elog(NOTICE, "Invalid band index (must use 1-based). Returning empty set");
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}

		if (!PG_ARGISNULL(2))
			exclude_nodata_value = PG_GETARG_BOOL(2);

		/* see if band is NODATA */
		if (rt_band_get_isnodata_flag(rt_raster_get_band(raster, nband - 1))) {
			POSTGIS_RT_DEBUGF(3, "Band at index %d is NODATA. Returning empty set", nband);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}

		/* Polygonize raster */

		/**
		 * Dump raster
		 */
		geomval = rt_raster_gdal_polygonize(raster, nband - 1, exclude_nodata_value, &nElements);
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		if (NULL == geomval) {
			ereport(ERROR, (
				errcode(ERRCODE_NO_DATA_FOUND),
				errmsg("Could not polygonize raster")
			));
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}

		POSTGIS_RT_DEBUGF(3, "raster dump, %d elements returned", nElements);

		/* Store needed information */
		funcctx->user_fctx = geomval;

		/* total number of tuples to be returned */
		funcctx->max_calls = nElements;

		/* Build a tuple descriptor for our result type */
		if (get_call_result_type(fcinfo, NULL, &tupdesc) != TYPEFUNC_COMPOSITE) {
			ereport(ERROR, (
				errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
				errmsg("function returning record called in context that cannot accept type record")
			));
		}

		BlessTupleDesc(tupdesc);
		funcctx->tuple_desc = tupdesc;

		MemoryContextSwitchTo(oldcontext);
	}

	/* stuff done on every call of the function */
	funcctx = SRF_PERCALL_SETUP();

	call_cntr = funcctx->call_cntr;
	max_calls = funcctx->max_calls;
	tupdesc = funcctx->tuple_desc;
	geomval2 = funcctx->user_fctx;

	/* do when there is more left to send */
	if (call_cntr < max_calls) {
		Datum values[VALUES_LENGTH];
		bool nulls[VALUES_LENGTH];
		HeapTuple    tuple;
		Datum        result;

		GSERIALIZED *gser = NULL;
		size_t gser_size = 0;

		POSTGIS_RT_DEBUGF(3, "call number %d", call_cntr);

		memset(nulls, FALSE, sizeof(bool) * VALUES_LENGTH);

		/* convert LWGEOM to GSERIALIZED */
		gser = gserialized_from_lwgeom(lwpoly_as_lwgeom(geomval2[call_cntr].geom), &gser_size);
		lwgeom_free(lwpoly_as_lwgeom(geomval2[call_cntr].geom));

		values[0] = PointerGetDatum(gser);
		values[1] = Float8GetDatum(geomval2[call_cntr].val);

		/* build a tuple */
		tuple = heap_form_tuple(tupdesc, values, nulls);

		/* make the tuple into a datum */
		result = HeapTupleGetDatum(tuple);

		SRF_RETURN_NEXT(funcctx, result);
	}
	/* do when there is no more left */
	else {
		pfree(geomval2);
		SRF_RETURN_DONE(funcctx);
	}
}

#undef VALUES_LENGTH
#define VALUES_LENGTH 4

typedef enum
{
	RT_PIXEL_GEOM_POLYGON = 0,
	RT_PIXEL_GEOM_CENTROID
} rt_pixel_geom_kind;

static void
cleanup_pixel_state(FunctionCallInfo fcinfo,
		    rt_pixel pix,
		    size_t pixcount,
		    rt_band band,
		    rt_raster raster,
		    rt_pgraster *pgraster)
{
	if (pix)
	{
		for (size_t i = 0; i < pixcount; i++)
			lwgeom_free(pix[i].geom);
		pfree(pix);
	}
	if (band)
		rt_band_destroy(band);
	if (raster)
		rt_raster_destroy(raster);
	if (pgraster)
		PG_FREE_IF_COPY(pgraster, 0);
}

static Datum
raster_get_pixel_geoms(PG_FUNCTION_ARGS, rt_pixel_geom_kind kind, const char *fn_name)
{
	FuncCallContext *funcctx;
	TupleDesc tupdesc;
	rt_pixel pix = NULL;
	rt_pixel pix2;
	uint64 call_cntr;
	uint64 max_calls;

	/* stuff done only on the first call of the function */
	if (SRF_IS_FIRSTCALL())
	{
		MemoryContext oldcontext;
		rt_pgraster *pgraster = NULL;
		rt_raster raster = NULL;
		rt_band band = NULL;
		int nband = 1;
		int numbands;
		bool hasband = false;
		bool exclude_nodata_value = true;
		bool nocolumnx = true;
		bool norowy = true;
		int bounds[4] = {0};
		size_t pixcount = 0;
		size_t capacity = 0;

		POSTGIS_RT_DEBUGF(3, "%s first call", fn_name);

		/* create a function context for cross-call persistence */
		funcctx = SRF_FIRSTCALL_INIT();

		/* switch to memory context appropriate for multiple function calls */
		oldcontext = MemoryContextSwitchTo(funcctx->multi_call_memory_ctx);

		if (PG_ARGISNULL(0))
		{
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}
		pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));

		/* band */
		if (!PG_ARGISNULL(1))
		{
			nband = PG_GETARG_INT32(1);
			hasband = true;
		}

		/* column */
		if (!PG_ARGISNULL(2))
		{
			bounds[0] = PG_GETARG_INT32(2);
			bounds[1] = bounds[0];
			nocolumnx = false;
		}

		/* row */
		if (!PG_ARGISNULL(3))
		{
			bounds[2] = PG_GETARG_INT32(3);
			bounds[3] = bounds[2];
			norowy = false;
		}

		/* exclude NODATA */
		if (!PG_ARGISNULL(4))
			exclude_nodata_value = PG_GETARG_BOOL(4);

		raster = rt_raster_deserialize(pgraster, FALSE);
		if (!raster)
		{
			PG_FREE_IF_COPY(pgraster, 0);
			ereport(ERROR, (errcode(ERRCODE_OUT_OF_MEMORY), errmsg("Could not deserialize raster")));
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}

		/* raster empty, return empty set */
		if (rt_raster_is_empty(raster))
		{
			elog(NOTICE, "Raster is empty. Returning empty set");
			cleanup_pixel_state(fcinfo, NULL, 0, NULL, raster, pgraster);
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}

		/* band specified, load band and info */
		if (hasband)
		{
			numbands = rt_raster_get_num_bands(raster);
			POSTGIS_RT_DEBUGF(3, "band %d", nband);
			POSTGIS_RT_DEBUGF(3, "# of bands %d", numbands);

			if (nband < 1 || nband > numbands)
			{
				elog(NOTICE, "Invalid band index (must use 1-based). Returning empty set");
				cleanup_pixel_state(fcinfo, NULL, 0, NULL, raster, pgraster);
				MemoryContextSwitchTo(oldcontext);
				SRF_RETURN_DONE(funcctx);
			}

			band = rt_raster_get_band(raster, nband - 1);
			if (!band)
			{
				elog(NOTICE, "Could not find band at index %d. Returning empty set", nband);
				cleanup_pixel_state(fcinfo, NULL, 0, NULL, raster, pgraster);
				MemoryContextSwitchTo(oldcontext);
				SRF_RETURN_DONE(funcctx);
			}

			if (!rt_band_get_hasnodata_flag(band))
				exclude_nodata_value = false;
		}

		/* set bounds if columnx, rowy not set */
		if (nocolumnx)
		{
			bounds[0] = 1;
			bounds[1] = rt_raster_get_width(raster);
		}
		if (norowy)
		{
			bounds[2] = 1;
			bounds[3] = rt_raster_get_height(raster);
		}
		POSTGIS_RT_DEBUGF(3,
				  "bounds (min x, max x, min y, max y) = (%d, %d, %d, %d)",
				  bounds[0],
				  bounds[1],
				  bounds[2],
				  bounds[3]);

		/* 64 bit so that x++ past a bounds of INT_MAX cannot wrap and loop forever */
		for (int64 y = bounds[2]; y <= bounds[3]; y++)
		{
			for (int64 x = bounds[0]; x <= bounds[1]; x++)
			{
				double value = 0;
				bool isnodata = true;
				LWGEOM *geom;

				CHECK_FOR_INTERRUPTS();

				if (hasband)
				{
					if (!rt_band_get_pixel(band, (int)(x - 1), (int)(y - 1), &value, &isnodata))
					{
						cleanup_pixel_state(fcinfo, pix, pixcount, band, raster, pgraster);
						MemoryContextSwitchTo(oldcontext);
						elog(ERROR, "%s: Could not get pixel value", fn_name);
						SRF_RETURN_DONE(funcctx);
					}

					/* don't continue if pixel is NODATA and to exclude NODATA */
					if (isnodata && exclude_nodata_value)
					{
						POSTGIS_RT_DEBUG(
						    5, "pixel value is NODATA and exclude_nodata_value = TRUE");
						continue;
					}
				}

				/* geometry */
				geom = (kind == RT_PIXEL_GEOM_POLYGON)
					   ? (LWGEOM *)rt_raster_pixel_as_polygon(raster, (int)(x - 1), (int)(y - 1))
					   : (LWGEOM *)rt_raster_pixel_as_centroid_point(
						 raster, (int)(x - 1), (int)(y - 1));
				if (!geom)
				{
					cleanup_pixel_state(fcinfo, pix, pixcount, band, raster, pgraster);
					MemoryContextSwitchTo(oldcontext);
					elog(ERROR,
					     "%s: Could not get pixel %s",
					     fn_name,
					     kind == RT_PIXEL_GEOM_POLYGON ? "polygon" : "centroid");
					SRF_RETURN_DONE(funcctx);
				}

				if (pixcount == capacity)
				{
					size_t max_cap = MaxAllocSize / sizeof(struct rt_pixel_t);
					size_t new_cap =
					    capacity ? (capacity > max_cap / 2 ? max_cap : capacity * 2) : 16;
					if (new_cap > max_cap)
						new_cap = max_cap;
					if (new_cap <= pixcount)
					{
						lwgeom_free(geom);
						cleanup_pixel_state(fcinfo, pix, pixcount, band, raster, pgraster);
						MemoryContextSwitchTo(oldcontext);
						elog(ERROR,
						     "%s: Could not allocate memory for storing %s",
						     fn_name,
						     kind == RT_PIXEL_GEOM_POLYGON ? "pixel polygons"
										   : "pixel centroids");
						SRF_RETURN_DONE(funcctx);
					}
					pix = capacity ? repalloc(pix, sizeof(struct rt_pixel_t) * new_cap)
						       : palloc(sizeof(struct rt_pixel_t) * new_cap);
					capacity = new_cap;
				}
				pix[pixcount].geom = geom;
				POSTGIS_RT_DEBUGF(5, "geom @ %p", pix[pixcount].geom);

				/* x, y */
				pix[pixcount].x = (int)x;
				pix[pixcount].y = (int)y;

				/* value */
				pix[pixcount].value = value;

				/* NODATA */
				pix[pixcount].nodata = hasband ? (exclude_nodata_value ? isnodata : false) : isnodata;

				pixcount++;
			}
		}

		if (band)
			rt_band_destroy(band);
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);

		/* shortcut if no pixcount */
		if (pixcount < 1)
		{
			elog(NOTICE, "No pixels found for band %d", nband);
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}

		/* Store needed information */
		funcctx->user_fctx = pix;

		/* total number of tuples to be returned */
		funcctx->max_calls = pixcount;
		POSTGIS_RT_DEBUGF(3, "pixcount = %zu", pixcount);

		/* Build a tuple descriptor for our result type */
		if (get_call_result_type(fcinfo, NULL, &tupdesc) != TYPEFUNC_COMPOSITE)
		{
			ereport(ERROR,
				(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
				 errmsg("function returning record called in context that cannot accept type record")));
		}

		BlessTupleDesc(tupdesc);
		funcctx->tuple_desc = tupdesc;

		MemoryContextSwitchTo(oldcontext);
	}

	/* stuff done on every call of the function */
	funcctx = SRF_PERCALL_SETUP();

	call_cntr = funcctx->call_cntr;
	max_calls = funcctx->max_calls;
	tupdesc = funcctx->tuple_desc;
	pix2 = funcctx->user_fctx;

	/* do when there is more left to send */
	if (call_cntr < max_calls)
	{
		Datum values[VALUES_LENGTH];
		bool nulls[VALUES_LENGTH];
		HeapTuple tuple;
		Datum result;

		GSERIALIZED *gser = NULL;
		size_t gser_size = 0;

		POSTGIS_RT_DEBUGF(3, "call number %llu", (unsigned long long)call_cntr);

		memset(nulls, FALSE, sizeof(bool) * VALUES_LENGTH);

		/* convert LWGEOM to GSERIALIZED */
		gser = gserialized_from_lwgeom(pix2[call_cntr].geom, &gser_size);
		lwgeom_free(pix2[call_cntr].geom);

		values[0] = PointerGetDatum(gser);
		if (pix2[call_cntr].nodata)
			nulls[1] = TRUE;
		else
			values[1] = Float8GetDatum(pix2[call_cntr].value);
		values[2] = Int32GetDatum(pix2[call_cntr].x);
		values[3] = Int32GetDatum(pix2[call_cntr].y);

		/* build a tuple */
		tuple = heap_form_tuple(tupdesc, values, nulls);

		/* make the tuple into a datum */
		result = HeapTupleGetDatum(tuple);

		SRF_RETURN_NEXT(funcctx, result);
	}
	/* do when there is no more left */
	else
	{
		pfree(pix2);
		SRF_RETURN_DONE(funcctx);
	}
}

/**
 * Return the geographical shape of all pixels
 */
PG_FUNCTION_INFO_V1(RASTER_getPixelPolygons);
Datum
RASTER_getPixelPolygons(PG_FUNCTION_ARGS)
{ return raster_get_pixel_geoms(fcinfo, RT_PIXEL_GEOM_POLYGON, "RASTER_getPixelPolygons"); }

/**
 * Return centroid points of all pixels
 */
PG_FUNCTION_INFO_V1(RASTER_getPixelCentroids);
Datum RASTER_getPixelCentroids(PG_FUNCTION_ARGS)
{ return raster_get_pixel_geoms(fcinfo, RT_PIXEL_GEOM_CENTROID, "RASTER_getPixelCentroids"); }

/**
 * Get raster band's polygon
 */
PG_FUNCTION_INFO_V1(RASTER_getPolygon);
Datum RASTER_getPolygon(PG_FUNCTION_ARGS)
{
	rt_pgraster *pgraster = NULL;
	rt_raster raster = NULL;
	int num_bands = 0;
	int nband = 1;
	bool success;
	LWMPOLY *surface = NULL;
	GSERIALIZED *rtn = NULL;

	/* raster */
	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();
	pgraster = (rt_pgraster *) PG_DETOAST_DATUM(PG_GETARG_DATUM(0));

	raster = rt_raster_deserialize(pgraster, FALSE);
	if (!raster) {
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_getPolygon: Could not deserialize raster");
		PG_RETURN_NULL();
	}

	/* num_bands */
	num_bands = rt_raster_get_num_bands(raster);
	if (num_bands < 1) {
		elog(NOTICE, "Raster provided has no bands");
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		PG_RETURN_NULL();
	}

	/* band index is 1-based */
	if (!PG_ARGISNULL(1))
		nband = PG_GETARG_INT32(1);
	if (nband < 1 || nband > num_bands) {
		elog(NOTICE, "Invalid band index (must use 1-based). Returning NULL");
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		PG_RETURN_NULL();
	}

	/* get band surface */
	success = rt_raster_surface(raster, nband - 1, &surface);
	rt_raster_destroy(raster);
	PG_FREE_IF_COPY(pgraster, 0);

	if (!success)
	{
		elog(ERROR, "RASTER_getPolygon: Could not get raster band's surface");
		PG_RETURN_NULL();
	}
	else if (surface == NULL) {
		elog(NOTICE, "Raster is empty or all pixels of band are NODATA. Returning NULL");
		PG_RETURN_NULL();
	}

	rtn = geometry_serialize(lwmpoly_as_lwgeom(surface));
	lwmpoly_free(surface);

	PG_RETURN_POINTER(rtn);
}

/**
 * Rasterize a geometry
 */
PG_FUNCTION_INFO_V1(RASTER_asRaster);
Datum RASTER_asRaster(PG_FUNCTION_ARGS)
{
	GSERIALIZED *gser = NULL;

	LWGEOM *geom = NULL;
	rt_raster rast = NULL;
	rt_pgraster *pgrast = NULL;

	lwvarlena_t *wkb;
	unsigned char variant = WKB_SFSQL;

	double scale[2] = {0};
	double *scale_x = NULL;
	double *scale_y = NULL;

	int dim[2] = {0};
	int *dim_x = NULL;
	int *dim_y = NULL;

	ArrayType *array;
	Oid etype;
	Datum *e;
	bool *nulls;
	int16 typlen;
	bool typbyval;
	char typalign;
	int n = 0;
	int i = 0;
	int j = 0;
	bool success = true;

	text *pixeltypetext = NULL;
	char *pixeltype = NULL;
	rt_pixtype pixtype = PT_END;
	rt_pixtype *pixtypes = NULL;
	uint32_t pixtypes_len = 0;

	double *values = NULL;
	uint32_t values_len = 0;

	uint8_t *hasnodatas = NULL;
	double *nodatavals = NULL;
	uint32_t nodatavals_len = 0;

	double ulw[2] = {0};
	double *ul_xw = NULL;
	double *ul_yw = NULL;

	double gridw[2] = {0};
	double *grid_xw = NULL;
	double *grid_yw = NULL;

	double skew[2] = {0};
	double *skew_x = NULL;
	double *skew_y = NULL;

	char **options = NULL;
	int options_len = 0;

	uint32_t num_bands = 0;

	int32_t srid = SRID_UNKNOWN;
	char *srs = NULL;

	POSTGIS_RT_DEBUG(3, "RASTER_asRaster: Starting");

	/* based upon LWGEOM_asBinary function in postgis/lwgeom_ogc.c */

	/* Get the geometry */
	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	gser = PG_GETARG_GSERIALIZED_P(0);
	geom = lwgeom_from_gserialized(gser);

	/* Get a 2D version of the geometry if necessary */
	if (lwgeom_ndims(geom) > 2) {
		LWGEOM *geom2d = lwgeom_force_2d(geom);
		lwgeom_free(geom);
		geom = geom2d;
	}

	if (rtpg_lwgeom_needs_curve_linearize(geom))
	{
		LWGEOM *linearized = lwcurve_linearize(geom, 32, LW_LINEARIZE_TOLERANCE_TYPE_SEGS_PER_QUAD, 0);
		if (linearized == NULL)
		{
			lwgeom_free(geom);
			PG_FREE_IF_COPY(gser, 0);
			elog(ERROR, "RASTER_asRaster: Could not linearize geometry");
			PG_RETURN_NULL();
		}
		lwgeom_free(geom);
		geom = linearized;
	}

	/* empty geometry, return empty raster */
	if (lwgeom_is_empty(geom)) {
		POSTGIS_RT_DEBUG(3, "Input geometry is empty. Returning empty raster");
		lwgeom_free(geom);
		PG_FREE_IF_COPY(gser, 0);

		rast = rt_raster_new(0, 0);
		if (rast == NULL)
			PG_RETURN_NULL();

		pgrast = rt_raster_serialize(rast);
		rt_raster_destroy(rast);

		if (NULL == pgrast)
			PG_RETURN_NULL();

		SET_VARSIZE(pgrast, pgrast->size);
		PG_RETURN_POINTER(pgrast);
	}

	/* scale x */
	if (!PG_ARGISNULL(1)) {
		scale[0] = PG_GETARG_FLOAT8(1);
		if (FLT_NEQ(scale[0], 0.0))
			scale_x = &scale[0];
	}

	/* scale y */
	if (!PG_ARGISNULL(2)) {
		scale[1] = PG_GETARG_FLOAT8(2);
		if (FLT_NEQ(scale[1], 0.0))
			scale_y = &scale[1];
	}
	POSTGIS_RT_DEBUGF(3, "RASTER_asRaster: scale (x, y) = %f, %f", scale[0], scale[1]);

	/* width */
	if (!PG_ARGISNULL(3)) {
		dim[0] = PG_GETARG_INT32(3);
		if (dim[0] < 0) dim[0] = 0;
		if (dim[0] != 0) dim_x = &dim[0];
	}

	/* height */
	if (!PG_ARGISNULL(4)) {
		dim[1] = PG_GETARG_INT32(4);
		if (dim[1] < 0) dim[1] = 0;
		if (dim[1] != 0) dim_y = &dim[1];
	}
	POSTGIS_RT_DEBUGF(3, "RASTER_asRaster: dim (x, y) = %d, %d", dim[0], dim[1]);

	/* pixeltype */
	if (!PG_ARGISNULL(5)) {
		array = PG_GETARG_ARRAYTYPE_P(5);
		etype = ARR_ELEMTYPE(array);
		get_typlenbyvalalign(etype, &typlen, &typbyval, &typalign);

		switch (etype) {
			case TEXTOID:
				break;
			default:

				lwgeom_free(geom);
				PG_FREE_IF_COPY(gser, 0);

				elog(ERROR, "RASTER_asRaster: Invalid data type for pixeltype");
				PG_RETURN_NULL();
				break;
		}

		deconstruct_array(array, etype, typlen, typbyval, typalign, &e,
			&nulls, &n);

		if (n) {
			pixtypes = (rt_pixtype *) palloc(sizeof(rt_pixtype) * n);
			/* clean each pixeltype */
			for (i = 0, j = 0; i < n; i++) {
				if (nulls[i]) {
					pixtypes[j++] = PT_64BF;
					continue;
				}

				pixeltype = NULL;
				switch (etype) {
					case TEXTOID:
						pixeltypetext = (text *) DatumGetPointer(e[i]);
						if (NULL == pixeltypetext) break;
						pixeltype = text_to_cstring(pixeltypetext);

						/* trim string */
						pixeltype = rtpg_trim(pixeltype);
						POSTGIS_RT_DEBUGF(3, "RASTER_asRaster: pixeltype is '%s'", pixeltype);
						break;
				}

				if (pixeltype && strlen(pixeltype))
				{
					pixtype = rt_pixtype_index_from_name(pixeltype);
					if (pixtype == PT_END) {

						pfree(pixtypes);

						lwgeom_free(geom);
						PG_FREE_IF_COPY(gser, 0);

						elog(ERROR, "RASTER_asRaster: Invalid pixel type provided: %s", pixeltype);
						PG_RETURN_NULL();
					}

					pixtypes[j] = pixtype;
					j++;
				}
			}

			if (j > 0) {
				/* trim allocation */
				pixtypes = repalloc(pixtypes, j * sizeof(rt_pixtype));
				pixtypes_len = j;
			}
			else {
				pfree(pixtypes);
				pixtypes = NULL;
				pixtypes_len = 0;
			}
		}
	}
#if POSTGIS_DEBUG_LEVEL > 0
	for (uint32_t u = 0; u < pixtypes_len; u++)
		POSTGIS_RT_DEBUGF(3, "RASTER_asRaster: pixtypes[%u] = %u", i, pixtypes[i]);
#endif

	/* value */
	if (!PG_ARGISNULL(6)) {
		array = PG_GETARG_ARRAYTYPE_P(6);
		etype = ARR_ELEMTYPE(array);
		get_typlenbyvalalign(etype, &typlen, &typbyval, &typalign);

		switch (etype) {
			case FLOAT4OID:
			case FLOAT8OID:
				break;
			default:

				if (pixtypes_len) pfree(pixtypes);

				lwgeom_free(geom);
				PG_FREE_IF_COPY(gser, 0);

				elog(ERROR, "RASTER_asRaster: Invalid data type for value");
				PG_RETURN_NULL();
				break;
		}

		deconstruct_array(array, etype, typlen, typbyval, typalign, &e,
			&nulls, &n);

		if (n) {
			values = (double *) palloc(sizeof(double) * n);
			for (i = 0, j = 0; i < n; i++) {
				if (nulls[i]) {
					values[j++] = 1;
					continue;
				}

				switch (etype) {
					case FLOAT4OID:
						values[j] = (double) DatumGetFloat4(e[i]);
						break;
					case FLOAT8OID:
						values[j] = (double) DatumGetFloat8(e[i]);
						break;
				}
				POSTGIS_RT_DEBUGF(3, "RASTER_asRaster: values[%d] = %f", j, values[j]);

				j++;
			}

			if (j > 0) {
				/* trim allocation */
				values = repalloc(values, j * sizeof(double));
				values_len = j;
			}
			else {
				pfree(values);
				values = NULL;
				values_len = 0;
			}
		}
	}
#if POSTGIS_DEBUG_LEVEL > 0
	for (uint32_t u = 0; u < values_len; u++)
		POSTGIS_RT_DEBUGF(3, "RASTER_asRaster: values[%u] = %f", i, values[i]);
#endif

	/* nodataval */
	if (!PG_ARGISNULL(7)) {
		array = PG_GETARG_ARRAYTYPE_P(7);
		etype = ARR_ELEMTYPE(array);
		get_typlenbyvalalign(etype, &typlen, &typbyval, &typalign);

		switch (etype) {
			case FLOAT4OID:
			case FLOAT8OID:
				break;
			default:

				if (pixtypes_len) pfree(pixtypes);
				if (values_len) pfree(values);

				lwgeom_free(geom);
				PG_FREE_IF_COPY(gser, 0);

				elog(ERROR, "RASTER_asRaster: Invalid data type for nodataval");
				PG_RETURN_NULL();
				break;
		}

		deconstruct_array(array, etype, typlen, typbyval, typalign, &e,
			&nulls, &n);

		if (n) {
			nodatavals = (double *) palloc(sizeof(double) * n);
			hasnodatas = (uint8_t *) palloc(sizeof(uint8_t) * n);
			for (i = 0, j = 0; i < n; i++) {
				if (nulls[i]) {
					hasnodatas[j] = 0;
					nodatavals[j] = 0;
					j++;
					continue;
				}

				hasnodatas[j] = 1;
				switch (etype) {
					case FLOAT4OID:
						nodatavals[j] = (double) DatumGetFloat4(e[i]);
						break;
					case FLOAT8OID:
						nodatavals[j] = (double) DatumGetFloat8(e[i]);
						break;
				}
				POSTGIS_RT_DEBUGF(3, "RASTER_asRaster: hasnodatas[%d] = %d", j, hasnodatas[j]);
				POSTGIS_RT_DEBUGF(3, "RASTER_asRaster: nodatavals[%d] = %f", j, nodatavals[j]);

				j++;
			}

			if (j > 0) {
				/* trim allocation */
				nodatavals = repalloc(nodatavals, j * sizeof(double));
				hasnodatas = repalloc(hasnodatas, j * sizeof(uint8_t));
				nodatavals_len = j;
			}
			else {
				pfree(nodatavals);
				pfree(hasnodatas);
				nodatavals = NULL;
				hasnodatas = NULL;
				nodatavals_len = 0;
			}
		}
	}
#if POSTGIS_DEBUG_LEVEL > 0
	for (uint32_t u = 0; u < nodatavals_len; u++)
	{
		POSTGIS_RT_DEBUGF(3, "RASTER_asRaster: hasnodatas[%u] = %d", u, hasnodatas[u]);
		POSTGIS_RT_DEBUGF(3, "RASTER_asRaster: nodatavals[%u] = %f", u, nodatavals[u]);
	}
#endif

	/* upperleftx */
	if (!PG_ARGISNULL(8)) {
		ulw[0] = PG_GETARG_FLOAT8(8);
		ul_xw = &ulw[0];
	}

	/* upperlefty */
	if (!PG_ARGISNULL(9)) {
		ulw[1] = PG_GETARG_FLOAT8(9);
		ul_yw = &ulw[1];
	}
	POSTGIS_RT_DEBUGF(3, "RASTER_asRaster: upperleft (x, y) = %f, %f", ulw[0], ulw[1]);

	/* gridx */
	if (!PG_ARGISNULL(10)) {
		gridw[0] = PG_GETARG_FLOAT8(10);
		grid_xw = &gridw[0];
	}

	/* gridy */
	if (!PG_ARGISNULL(11)) {
		gridw[1] = PG_GETARG_FLOAT8(11);
		grid_yw = &gridw[1];
	}
	POSTGIS_RT_DEBUGF(3, "RASTER_asRaster: grid (x, y) = %f, %f", gridw[0], gridw[1]);

	/* check dependent variables */
	success = true;
	do {
		/* only part of scale provided */
		if (
			(scale_x == NULL && scale_y != NULL) ||
			(scale_x != NULL && scale_y == NULL)
		) {
			elog(NOTICE, "Values must be provided for both X and Y of scale if one is specified");
			success = false;
			break;
		}

		/* only part of dimension provided */
		if (
			(dim_x == NULL && dim_y != NULL) ||
			(dim_x != NULL && dim_y == NULL)
		) {
			elog(NOTICE, "Values must be provided for both width and height if one is specified");
			success = false;
			break;
		}

		/* scale and dimension provided */
		if (
			(scale_x != NULL && scale_y != NULL) &&
			(dim_x != NULL && dim_y != NULL)
		) {
			elog(NOTICE, "Values provided for X and Y of scale and width and height.  Using the width and height");
			scale_x = NULL;
			scale_y = NULL;
			break;
		}

		/* neither scale or dimension provided */
		if (
			(scale_x == NULL && scale_y == NULL) &&
			(dim_x == NULL && dim_y == NULL)
		) {
			elog(NOTICE, "Values must be provided for X and Y of scale or width and height");
			success = false;
			break;
		}

		/* only part of upper-left provided */
		if (
			(ul_xw == NULL && ul_yw != NULL) ||
			(ul_xw != NULL && ul_yw == NULL)
		) {
			elog(NOTICE, "Values must be provided for both X and Y when specifying the upper-left corner");
			success = false;
			break;
		}

		/* only part of alignment provided */
		if (
			(grid_xw == NULL && grid_yw != NULL) ||
			(grid_xw != NULL && grid_yw == NULL)
		) {
			elog(NOTICE, "Values must be provided for both X and Y when specifying the alignment");
			success = false;
			break;
		}

		/* upper-left and alignment provided */
		if (
			(ul_xw != NULL && ul_yw != NULL) &&
			(grid_xw != NULL && grid_yw != NULL)
		) {
			elog(NOTICE, "Values provided for both X and Y of upper-left corner and alignment.  Using the values of upper-left corner");
			grid_xw = NULL;
			grid_yw = NULL;
			break;
		}
	}
	while (0);

	if (!success)
	{
		if (pixtypes_len) pfree(pixtypes);
		if (values_len) pfree(values);
		if (nodatavals_len) {
			pfree(nodatavals);
			pfree(hasnodatas);
		}

		lwgeom_free(geom);
		PG_FREE_IF_COPY(gser, 0);

		PG_RETURN_NULL();
	}

	/* skewx */
	if (!PG_ARGISNULL(12)) {
		skew[0] = PG_GETARG_FLOAT8(12);
		if (FLT_NEQ(skew[0], 0.0))
			skew_x = &skew[0];
	}

	/* skewy */
	if (!PG_ARGISNULL(13)) {
		skew[1] = PG_GETARG_FLOAT8(13);
		if (FLT_NEQ(skew[1], 0.0))
			skew_y = &skew[1];
	}
	POSTGIS_RT_DEBUGF(3, "RASTER_asRaster: skew (x, y) = %f, %f", skew[0], skew[1]);

	/* all touched */
	if (!PG_ARGISNULL(14) && PG_GETARG_BOOL(14) == TRUE) {
		if (options_len == 0) {
			options_len = 1;
			options = (char **) palloc(sizeof(char *) * options_len);
		}
		else {
			options_len++;
			options = (char **) repalloc(options, sizeof(char *) * options_len);
		}

		options[options_len - 1] = palloc(sizeof(char) * (strlen("ALL_TOUCHED=TRUE") + 1));
		strcpy(options[options_len - 1], "ALL_TOUCHED=TRUE");
	}

	if (options_len) {
		options_len++;
		options = (char **) repalloc(options, sizeof(char *) * options_len);
		options[options_len - 1] = NULL;
	}

	/* get geometry's srid */
	srid = gserialized_get_srid(gser);

	POSTGIS_RT_DEBUGF(3, "RASTER_asRaster: srid = %d", srid);
	if (clamp_srid(srid) != SRID_UNKNOWN) {
		srs = rtpg_getSR(srid);
		if (NULL == srs) {

			if (pixtypes_len) pfree(pixtypes);
			if (values_len) pfree(values);
			if (nodatavals_len) {
				pfree(hasnodatas);
				pfree(nodatavals);
			}
			if (options_len) pfree(options);

			lwgeom_free(geom);
			PG_FREE_IF_COPY(gser, 0);

			elog(ERROR, "RASTER_asRaster: Could not find srtext for SRID (%d)", srid);
			PG_RETURN_NULL();
		}
		POSTGIS_RT_DEBUGF(3, "RASTER_asRaster: srs is %s", srs);
	}
	else
		srs = NULL;

	/* determine number of bands */
	num_bands = Min(pixtypes_len, values_len);
	num_bands = Min(num_bands, nodatavals_len);
	POSTGIS_RT_DEBUGF(3, "RASTER_asRaster: pixtypes_len = %d", pixtypes_len);
	POSTGIS_RT_DEBUGF(3, "RASTER_asRaster: values_len = %d", values_len);
	POSTGIS_RT_DEBUGF(3, "RASTER_asRaster: nodatavals_len = %d", nodatavals_len);
	POSTGIS_RT_DEBUGF(3, "RASTER_asRaster: num_bands = %d", num_bands);

	/* warn of imbalanced number of band elements */
	if (!(
		(pixtypes_len == values_len) &&
		(values_len == nodatavals_len)
	)) {
		elog(
			NOTICE,
			"Imbalanced number of values provided for pixeltype (%d), value (%d) and nodataval (%d).  Using the first %d values of each parameter",
			pixtypes_len,
			values_len,
			nodatavals_len,
			num_bands
		);
	}

	/* get wkb of geometry */
	POSTGIS_RT_DEBUG(3, "RASTER_asRaster: getting wkb of geometry");
	wkb = lwgeom_to_wkb_varlena(geom, variant);
	lwgeom_free(geom);
	PG_FREE_IF_COPY(gser, 0);

	/* rasterize geometry */
	POSTGIS_RT_DEBUG(3, "RASTER_asRaster: rasterizing geometry");
	/* use nodatavals for the init parameter */
	rast = rt_raster_gdal_rasterize((unsigned char *)wkb->data,
					LWSIZE_GET(wkb->size) - LWVARHDRSZ,
					srs,
					num_bands,
					pixtypes,
					nodatavals,
					values,
					nodatavals,
					hasnodatas,
					dim_x,
					dim_y,
					scale_x,
					scale_y,
					ul_xw,
					ul_yw,
					grid_xw,
					grid_yw,
					skew_x,
					skew_y,
					options);

	if (pixtypes_len) pfree(pixtypes);
	if (values_len) pfree(values);
	if (nodatavals_len) {
		pfree(hasnodatas);
		pfree(nodatavals);
	}
	if (options_len) pfree(options);

	if (!rast) {
		elog(ERROR, "RASTER_asRaster: Could not rasterize geometry");
		PG_RETURN_NULL();
	}

	/* add target srid */
	rt_raster_set_srid(rast, srid);

	pgrast = rt_raster_serialize(rast);
	rt_raster_destroy(rast);

	if (NULL == pgrast) PG_RETURN_NULL();

	POSTGIS_RT_DEBUG(3, "RASTER_asRaster: done");

	SET_VARSIZE(pgrast, pgrast->size);
	PG_RETURN_POINTER(pgrast);
}

static GSERIALIZED *
rtpg_transform_geom(GSERIALIZED *gser, int32_t target_srid)
{
	MemoryContext caller_ctx = CurrentMemoryContext;
	Oid argtypes[2];
	Datum values[2];
	char *sql;
	int spi_result;
	GSERIALIZED *result = NULL;

	postgis_initialize_cache();
	if (!POSTGIS_CONSTANTS || !POSTGIS_CONSTANTS->install_nsp || POSTGIS_CONSTANTS->geometry_oid == InvalidOid)
		elog(ERROR, "rtpg_transform_geom: Could not determine PostGIS installation schema");

	argtypes[0] = POSTGIS_CONSTANTS->geometry_oid;
	argtypes[1] = INT4OID;
	values[0] = PointerGetDatum(gser);
	values[1] = Int32GetDatum(target_srid);
	sql = psprintf("SELECT %s.st_transform($1, $2)", quote_identifier(POSTGIS_CONSTANTS->install_nsp));

	spi_result = SPI_connect();
	if (spi_result != SPI_OK_CONNECT)
	{
		pfree(sql);
		elog(ERROR, "rtpg_transform_geom: Could not connect to database using SPI");
	}

	spi_result = SPI_execute_with_args(sql, 2, argtypes, values, NULL, true, 1);
	pfree(sql);
	if (spi_result != SPI_OK_SELECT || SPI_tuptable == NULL || SPI_processed != 1)
	{
		if (SPI_tuptable)
			SPI_freetuptable(SPI_tuptable);
		SPI_finish();
		elog(ERROR, "rtpg_transform_geom: Could not transform geometry to SRID (%d)", target_srid);
	}

	{
		bool isnull = false;
		Datum d;
		postgis_initialize_cache();
		if (SPI_gettypeid(SPI_tuptable->tupdesc, 1) != postgis_oid(GEOMETRYOID))
		{
			SPI_freetuptable(SPI_tuptable);
			SPI_finish();
			elog(ERROR, "rtpg_transform_geom: Expected geometry result");
		}
		d = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 1, &isnull);
		if (!isnull)
		{
			MemoryContext old_ctx = MemoryContextSwitchTo(caller_ctx);
			result = (GSERIALIZED *)PG_DETOAST_DATUM_COPY(d);
			MemoryContextSwitchTo(old_ctx);
		}
	}

	SPI_freetuptable(SPI_tuptable);
	SPI_finish();
	return result;
}

/* Single-band ST_AsRaster(geom, ref, pixeltype, val, nodataval, touched)
 * returning an unserialized rt_raster for streaming aggregation. */
rt_raster
rtpg_asraster_from_ref(GSERIALIZED *gser,
		       bool has_ref,
		       double scale_x,
		       double scale_y,
		       double ul_x,
		       double ul_y,
		       double skew_x,
		       double skew_y,
		       int32_t ref_srid,
		       const char *pixeltype,
		       bool has_val,
		       double val,
		       bool has_nodata,
		       double nodataval,
		       bool touched)
{
	GSERIALIZED *src = gser;
	GSERIALIZED *transformed = NULL;
	LWGEOM *geom = NULL;
	lwvarlena_t *wkb = NULL;
	rt_raster rast = NULL;
	int32_t g_srid;
	int32_t srid;
	char *srs = NULL;
	rt_pixtype pixtype = PT_64BF;
	rt_pixtype *pixtypes = NULL;
	uint32_t num_bands = 0;
	double initval = 0.0;
	double burnval = has_val ? val : 1.0;
	uint8_t hasnodata = has_nodata ? 1 : 0;
	double ndval = has_nodata ? nodataval : 0.0;
	double *sx = (has_ref && FLT_NEQ(scale_x, 0.0)) ? &scale_x : NULL;
	double *sy = (has_ref && FLT_NEQ(scale_y, 0.0)) ? &scale_y : NULL;
	double *kx = (has_ref && FLT_NEQ(skew_x, 0.0)) ? &skew_x : NULL;
	double *ky = (has_ref && FLT_NEQ(skew_y, 0.0)) ? &skew_y : NULL;
	char *touched_opts[] = {"ALL_TOUCHED=TRUE", NULL};

	if (has_ref)
	{
		g_srid = clamp_srid(gserialized_get_srid(src));
		ref_srid = clamp_srid(ref_srid);
		if (g_srid != ref_srid)
		{
			elog(
			    NOTICE,
			    "The geometry's SRID (%d) is not the same as the raster's SRID (%d).  The geometry will be transformed to the raster's projection",
			    g_srid,
			    ref_srid);
			transformed = rtpg_transform_geom(src, ref_srid);
			if (!transformed)
				return NULL;
			src = transformed;
		}
	}

	geom = lwgeom_from_gserialized(src);
	if (lwgeom_ndims(geom) > 2)
	{
		LWGEOM *geom2d = lwgeom_force_2d(geom);
		lwgeom_free(geom);
		geom = geom2d;
	}

	if (rtpg_lwgeom_needs_curve_linearize(geom))
	{
		LWGEOM *linearized = lwcurve_linearize(geom, 32, LW_LINEARIZE_TOLERANCE_TYPE_SEGS_PER_QUAD, 0);
		if (linearized == NULL)
		{
			lwgeom_free(geom);
			if (transformed)
				pfree(transformed);
			elog(ERROR, "RASTER_asRaster: Could not linearize geometry");
		}
		lwgeom_free(geom);
		geom = linearized;
	}

	if (lwgeom_is_empty(geom))
	{
		lwgeom_free(geom);
		if (transformed)
			pfree(transformed);
		return rt_raster_new(0, 0);
	}

	if (pixeltype == NULL)
	{
		pixtype = PT_64BF;
		pixtypes = &pixtype;
		num_bands = 1;
	}
	else if (pixeltype[0] != '\0')
	{
		pixtype = rt_pixtype_index_from_name(pixeltype);
		if (pixtype == PT_END)
		{
			lwgeom_free(geom);
			if (transformed)
				pfree(transformed);
			elog(ERROR, "RASTER_asRaster: Invalid pixel type provided: %s", pixeltype);
		}
		pixtypes = &pixtype;
		num_bands = 1;
	}

	if (sx == NULL && sy == NULL)
	{
		elog(NOTICE, "Values must be provided for X and Y of scale or width and height");
		lwgeom_free(geom);
		if (transformed)
			pfree(transformed);
		return NULL;
	}
	if (sx == NULL || sy == NULL)
	{
		elog(NOTICE, "Values must be provided for both X and Y of scale if one is specified");
		lwgeom_free(geom);
		if (transformed)
			pfree(transformed);
		return NULL;
	}

	srid = gserialized_get_srid(src);
	if (clamp_srid(srid) != SRID_UNKNOWN)
	{
		srs = rtpg_getSR(srid);
		if (srs == NULL)
		{
			lwgeom_free(geom);
			if (transformed)
				pfree(transformed);
			elog(ERROR, "RASTER_asRaster: Could not find srtext for SRID (%d)", srid);
		}
	}

	initval = ndval;
	wkb = lwgeom_to_wkb_varlena(geom, WKB_SFSQL);
	lwgeom_free(geom);
	if (transformed)
		pfree(transformed);

	rast = rt_raster_gdal_rasterize((unsigned char *)wkb->data,
					LWSIZE_GET(wkb->size) - LWVARHDRSZ,
					srs,
					num_bands,
					pixtypes,
					num_bands ? &initval : NULL,
					num_bands ? &burnval : NULL,
					num_bands ? &ndval : NULL,
					num_bands ? &hasnodata : NULL,
					NULL,
					NULL,
					sx,
					sy,
					NULL,
					NULL,
					&ul_x,
					&ul_y,
					kx,
					ky,
					touched ? touched_opts : NULL);

	pfree(wkb);
	if (srs)
		pfree(srs);

	if (!rast)
		elog(ERROR, "RASTER_asRaster: Could not rasterize geometry");

	rt_raster_set_srid(rast, srid);
	return rast;
}

/* ---------------------------------------------------------------- */
/*  Raster extent aggregate                                         */
/* ---------------------------------------------------------------- */

static void
rtpg_require_agg_context(FunctionCallInfo fcinfo, MemoryContext *aggcontext, const char *fn)
{
	if (!AggCheckCallContext(fcinfo, aggcontext))
		elog(ERROR, "%s: Cannot be called in a non-aggregate context", fn);
}

static rt_raster_extent_state *
rtpg_extent_alloc_state(MemoryContext aggcontext, const void *src)
{
	rt_raster_extent_state *state = MemoryContextAllocZero(aggcontext, sizeof(rt_raster_extent_state));

	if (src)
		memcpy(state, src, sizeof(rt_raster_extent_state));
	return state;
}

static rt_raster_extent_state *
rtpg_extent_get_state(FunctionCallInfo fcinfo, int arg)
{ return PG_ARGISNULL(arg) ? NULL : (rt_raster_extent_state *)PG_GETARG_POINTER(arg); }

PG_FUNCTION_INFO_V1(RASTER_rasterExtent_transfn);
Datum
RASTER_rasterExtent_transfn(PG_FUNCTION_ARGS)
{
	MemoryContext aggcontext;
	rt_raster_extent_state *state;
	rt_pgraster *pgraster;
	rt_raster raster;
	char reason[128];
	bool success;

	rtpg_require_agg_context(fcinfo, &aggcontext, __func__);

	state = rtpg_extent_get_state(fcinfo, 0);

	if (PG_ARGISNULL(1))
	{
		if (!state)
			PG_RETURN_NULL();
		PG_RETURN_POINTER(state);
	}

	/* The grid, SRID and dimensions all fit in the header. Skip the band data. */
	pgraster = (rt_pgraster *)PG_DETOAST_DATUM_SLICE(PG_GETARG_DATUM(1), 0, sizeof(struct rt_raster_serialized_t));
	raster = rt_raster_deserialize(pgraster, TRUE);
	if (!raster)
	{
		PG_FREE_IF_COPY(pgraster, 1);
		elog(ERROR, "ST_RasterExtent: Could not deserialize raster");
	}

	if (!state)
		state = rtpg_extent_alloc_state(aggcontext, NULL);

	reason[0] = '\0';
	success = rt_raster_extent_add(state, raster, reason, sizeof(reason));

	rt_raster_destroy(raster);
	PG_FREE_IF_COPY(pgraster, 1);

	if (!success)
		elog(ERROR, "ST_RasterExtent: %s", reason);

	PG_RETURN_POINTER(state);
}

PG_FUNCTION_INFO_V1(RASTER_rasterExtent_combinefn);
Datum
RASTER_rasterExtent_combinefn(PG_FUNCTION_ARGS)
{
	MemoryContext aggcontext;
	rt_raster_extent_state *state1;
	rt_raster_extent_state *state2;
	char reason[128];

	rtpg_require_agg_context(fcinfo, &aggcontext, __func__);

	state1 = rtpg_extent_get_state(fcinfo, 0);
	state2 = rtpg_extent_get_state(fcinfo, 1);

	if (!state1 && !state2)
		PG_RETURN_NULL();

	/* The second argument can live in a shorter-lived memory context. */
	if (!state1)
		PG_RETURN_POINTER(rtpg_extent_alloc_state(aggcontext, state2));

	if (!state2)
		PG_RETURN_POINTER(state1);

	reason[0] = '\0';
	if (!rt_raster_extent_merge(state1, state2, reason, sizeof(reason)))
		elog(ERROR, "ST_RasterExtent: %s", reason);

	PG_RETURN_POINTER(state1);
}

PG_FUNCTION_INFO_V1(RASTER_rasterExtent_serialfn);
Datum
RASTER_rasterExtent_serialfn(PG_FUNCTION_ARGS)
{
	rt_raster_extent_state *state;
	bytea *result;

	rtpg_require_agg_context(fcinfo, NULL, __func__);

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	/*
	 * Workers send this structure to the leader byte for byte.
	 * Keep it fixed-size and free of pointers.
	 */
	state = (rt_raster_extent_state *)PG_GETARG_POINTER(0);
	result = palloc(VARHDRSZ + sizeof(rt_raster_extent_state));
	SET_VARSIZE(result, VARHDRSZ + sizeof(rt_raster_extent_state));
	memcpy(VARDATA(result), state, sizeof(rt_raster_extent_state));
	PG_RETURN_BYTEA_P(result);
}

PG_FUNCTION_INFO_V1(RASTER_rasterExtent_deserialfn);
Datum
RASTER_rasterExtent_deserialfn(PG_FUNCTION_ARGS)
{
	MemoryContext aggcontext;
	bytea *serialized;
	rt_raster_extent_state *state;

	rtpg_require_agg_context(fcinfo, &aggcontext, __func__);

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	serialized = PG_GETARG_BYTEA_P(0);
	if (VARSIZE_ANY_EXHDR(serialized) != sizeof(rt_raster_extent_state))
	{
		PG_FREE_IF_COPY(serialized, 0);
		elog(ERROR, "RASTER_rasterExtent_deserialfn: Invalid serialized state size");
	}

	state = rtpg_extent_alloc_state(aggcontext, VARDATA_ANY(serialized));
	PG_FREE_IF_COPY(serialized, 0);

	PG_RETURN_POINTER(state);
}

PG_FUNCTION_INFO_V1(RASTER_rasterExtent_finalfn);
Datum
RASTER_rasterExtent_finalfn(PG_FUNCTION_ARGS)
{
	rt_raster_extent_state *state;
	LWGEOM *geom = NULL;
	GSERIALIZED *gser;
	size_t gser_size = 0;

	rtpg_require_agg_context(fcinfo, NULL, __func__);

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	state = (rt_raster_extent_state *)PG_GETARG_POINTER(0);
	if (!rt_raster_extent_to_geom(state, &geom) || !geom)
		elog(ERROR, "ST_RasterExtent: cannot represent the grid extent in world coordinates");

	gser = gserialized_from_lwgeom(geom, &gser_size);
	lwgeom_free(geom);
	SET_VARSIZE(gser, gser_size);
	PG_RETURN_POINTER(gser);
}

static Datum
rtpg_transform_geom_coords(FunctionCallInfo fcinfo, bool to_raster, const char *caller)
{
	rt_pgraster *pgraster = NULL;
	rt_raster raster = NULL;
	GSERIALIZED *gser_in = NULL;
	GSERIALIZED *gser_out = NULL;
	LWGEOM *geom_in = NULL;
	LWGEOM *geom_out = NULL;
	char reason[256];
	bool ok;

	if (PG_ARGISNULL(0) || PG_ARGISNULL(1))
		PG_RETURN_NULL();

	/* Only geotransform and SRID are needed, so skip band payload detoasting. */
	pgraster = (rt_pgraster *)PG_DETOAST_DATUM_SLICE(PG_GETARG_DATUM(0), 0, sizeof(struct rt_raster_serialized_t));
	raster = rt_raster_deserialize(pgraster, TRUE);
	if (!raster)
	{
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "%s: Could not deserialize raster", caller);
		PG_RETURN_NULL();
	}

	gser_in = PG_GETARG_GSERIALIZED_P(1);
	geom_in = lwgeom_from_gserialized(gser_in);
	if (!geom_in)
	{
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		PG_FREE_IF_COPY(gser_in, 1);
		elog(ERROR, "%s: Could not deserialize geometry", caller);
		PG_RETURN_NULL();
	}

	reason[0] = '\0';
	if (to_raster)
		ok = rt_raster_world_to_raster(raster, geom_in, &geom_out, reason, sizeof(reason));
	else
		ok = rt_raster_raster_to_world(raster, geom_in, &geom_out, reason, sizeof(reason));

	lwgeom_free(geom_in);
	rt_raster_destroy(raster);
	PG_FREE_IF_COPY(pgraster, 0);
	PG_FREE_IF_COPY(gser_in, 1);

	if (!ok)
		elog(ERROR, "%s: %s", caller, reason[0] ? reason : "Could not transform geometry coordinates");

	gser_out = geometry_serialize(geom_out);
	lwgeom_free(geom_out);
	PG_RETURN_POINTER(gser_out);
}

PG_FUNCTION_INFO_V1(RASTER_rasterToWorld);
Datum
RASTER_rasterToWorld(PG_FUNCTION_ARGS)
{ return rtpg_transform_geom_coords(fcinfo, false, __func__); }

PG_FUNCTION_INFO_V1(RASTER_worldToRaster);
Datum
RASTER_worldToRaster(PG_FUNCTION_ARGS)
{ return rtpg_transform_geom_coords(fcinfo, true, __func__); }

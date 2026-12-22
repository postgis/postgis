/*
 *
 * WKTRaster - Raster Types for PostGIS
 *
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 * Copyright (C) 2011-2013 Regents of the University of California
 *   <bkpark@ucdavis.edu>
 * Copyright (C) 2010-2011 Jorge Arevalo <jorge.arevalo@deimos-space.com>
 * Copyright (C) 2010-2011 David Zwarg <dzwarg@azavea.com>
 * Copyright (C) 2009-2011 Pierre Racine <pierre.racine@sbf.ulaval.ca>
 * Copyright (C) 2009-2011 Mateusz Loskot <mateusz@loskot.net>
 * Copyright (C) 2008-2009 Sandro Santilli <strk@kbt.io>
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
 */

#include <postgres.h>
#include <float.h>
#include <fmgr.h>
#include <miscadmin.h>
#include "utils/lsyscache.h" /* for get_typlenbyvalalign */
#include <funcapi.h>
#include "utils/array.h"      /* for ArrayType */
#include "utils/builtins.h"   /* for text_to_cstring */
#include "utils/formatting.h" /* for asc_tolower */
#include "utils/memutils.h"
#include "utils/numeric.h"
#include "catalog/pg_type.h"  /* for INT2OID, INT4OID, FLOAT4OID, FLOAT8OID and TEXTOID */

#include "../../postgis_config.h"
#include "lwgeom_pg.h"

#include "access/htup_details.h" /* for heap_form_tuple() */

#include "rtpostgis.h"
#include "rtpg_internal.h"

/* Get pixel value */
Datum RASTER_getPixelValue(PG_FUNCTION_ARGS);
Datum RASTER_getPixelValueResample(PG_FUNCTION_ARGS);
Datum RASTER_getPixelValueBands(PG_FUNCTION_ARGS);
Datum RASTER_getPixelValueBandsResample(PG_FUNCTION_ARGS);
Datum RASTER_getPixelValues(PG_FUNCTION_ARGS);
Datum RASTER_dumpValues(PG_FUNCTION_ARGS);

/* Set pixel value(s) */
Datum RASTER_setPixelValue(PG_FUNCTION_ARGS);
Datum RASTER_setPixelValuesArray(PG_FUNCTION_ARGS);
Datum RASTER_setPixelValuesRaster(PG_FUNCTION_ARGS);
Datum RASTER_setPixelValuesGeomval(PG_FUNCTION_ARGS);
Datum RASTER_draw_transfn(PG_FUNCTION_ARGS);
Datum RASTER_draw_finalfn(PG_FUNCTION_ARGS);
Datum RASTER_kernelDensity(PG_FUNCTION_ARGS);
Datum RASTER_getGeometryValues(PG_FUNCTION_ARGS);

/* Get pixels of value */
Datum RASTER_pixelOfValue(PG_FUNCTION_ARGS);

/* Get nearest value to a point */
Datum RASTER_nearestValue(PG_FUNCTION_ARGS);

/* Get the neighborhood around a pixel */
Datum RASTER_neighborhood(PG_FUNCTION_ARGS);

/* Drape geometry Z or M values from a raster band */
Datum RASTER_drape(PG_FUNCTION_ARGS);

/**
 * Return value of a single pixel.
 * Pixel location is specified by 1-based index of Nth band of raster and
 * X,Y coordinates (X <= RT_Width(raster) and Y <= RT_Height(raster)).
 *
 * TODO: Should we return NUMERIC instead of FLOAT8 ?
 */
PG_FUNCTION_INFO_V1(RASTER_getPixelValue);
Datum
RASTER_getPixelValue(PG_FUNCTION_ARGS)
{
	rt_pgraster *pgraster = NULL;
	rt_raster raster = NULL;
	rt_band band = NULL;
	double pixvalue = 0;
	int32_t bandindex = 0;
	int32_t x = 0;
	int32_t y = 0;
	bool success = false;
	bool exclude_nodata_value = TRUE;
	bool isnodata = false;

	/* Index is 1-based */
	bandindex = PG_GETARG_INT32(1);
	if (bandindex < 1)
	{
		elog(NOTICE, "Invalid band index (must use 1-based). Returning NULL");
		PG_RETURN_NULL();
	}

	x = PG_GETARG_INT32(2);

	y = PG_GETARG_INT32(3);

	exclude_nodata_value = PG_GETARG_BOOL(4);

	POSTGIS_RT_DEBUGF(3, "Pixel coordinates (%d, %d)", x, y);

	/* Deserialize raster */
	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();
	pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));

	raster = rt_raster_deserialize(pgraster, FALSE);
	if (!raster)
	{
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_getPixelValue: Could not deserialize raster");
		PG_RETURN_NULL();
	}

	/* Fetch Nth band using 0-based internal index */
	band = rt_raster_get_band(raster, bandindex - 1);
	if (!band)
	{
		elog(NOTICE,
		     "Could not find raster band of index %d when getting pixel "
		     "value. Returning NULL",
		     bandindex);
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		PG_RETURN_NULL();
	}
	/* Fetch pixel using 0-based coordinates */
	success = rt_band_get_pixel(band, x - 1, y - 1, &pixvalue, &isnodata);

	/* If getting the pixel failed or the value is nodata and we take nodata into account
	 * then return NULL */
	if (!success || (exclude_nodata_value && isnodata))
	{
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		PG_RETURN_NULL();
	}

	rt_raster_destroy(raster);
	PG_FREE_IF_COPY(pgraster, 0);

	PG_RETURN_FLOAT8(pixvalue);
}

static rt_resample_type
resample_text_to_type(text *txt)
{
	rt_resample_type resample_type = RT_NEAREST;
	char *resample = asc_tolower(VARDATA(txt), VARSIZE_ANY_EXHDR(txt));

	if (strcmp(resample, "bilinear") == 0)
		resample_type = RT_BILINEAR;
	else if (strcmp(resample, "nearest-ul") == 0)
		resample_type = RT_NEAREST_UL;
	else if (strcmp(resample, "nearest-ur") == 0)
		resample_type = RT_NEAREST_UR;
	else if (strcmp(resample, "nearest-ll") == 0)
		resample_type = RT_NEAREST_LL;
	else if (strcmp(resample, "nearest-lr") == 0)
		resample_type = RT_NEAREST_LR;
	else if (strcmp(resample, "nearest") == 0)
		resample_type = RT_NEAREST;
	else
	{
		elog(ERROR, "Unknown resample type '%s' requested", resample);
	}

	pfree(resample);
	return resample_type;
}

/*
 * ST_Value(
 *   rast raster,
 *   band integer,
 *   pt geometry,
 *   exclude_nodata_value boolean DEFAULT TRUE,
 *   resample text DEFAULT 'nearest'
 */
PG_FUNCTION_INFO_V1(RASTER_getPixelValueResample);
Datum
RASTER_getPixelValueResample(PG_FUNCTION_ARGS)
{
	rt_raster raster = NULL;
	rt_band band = NULL;
	rt_pgraster *pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));
	int32_t bandnum = PG_GETARG_INT32(1);
	GSERIALIZED *gser;
	LWPOINT *lwpoint;
	LWGEOM *lwgeom;
	bool exclude_nodata_value = PG_GETARG_BOOL(3);
	rt_resample_type resample_type = RT_NEAREST;
	double x, y, xr, yr;
	double pixvalue = 0.0;
	bool isnodata = false;
	bool success;

	/* Index is 1-based */
	if (bandnum < 1)
	{
		elog(NOTICE, "Invalid band index (must use 1-based). Returning NULL");
		PG_RETURN_NULL();
	}

	gser = (GSERIALIZED *)PG_DETOAST_DATUM(PG_GETARG_DATUM(2));
	if (gserialized_get_type(gser) != POINTTYPE || gserialized_is_empty(gser))
	{
		elog(ERROR, "Attempting to get the value of a pixel with a non-point geometry");
		PG_RETURN_NULL();
	}

	raster = rt_raster_deserialize(pgraster, FALSE);
	if (!raster)
	{
		elog(ERROR, "RASTER_getPixelValue: Could not deserialize raster");
		PG_RETURN_NULL();
	}

	if (gserialized_get_srid(gser) != rt_raster_get_srid(raster))
	{
		elog(ERROR, "Raster and geometry do not have the same SRID");
		PG_RETURN_NULL();
	}

	if (PG_NARGS() > 4)
	{
		text *resample_text = PG_GETARG_TEXT_P(4);
		resample_type = resample_text_to_type(resample_text);
	}

	/* Fetch Nth band using 0-based internal index */
	band = rt_raster_get_band(raster, bandnum - 1);
	if (!band)
	{
		elog(NOTICE,
		     "Could not find raster band of index %d when getting pixel "
		     "value. Returning NULL",
		     bandnum);
		PG_RETURN_NULL();
	}

	/* Get the X/Y coordinates */
	lwgeom = lwgeom_from_gserialized(gser);
	lwpoint = lwgeom_as_lwpoint(lwgeom);
	x = lwpoint_get_x(lwpoint);
	y = lwpoint_get_y(lwpoint);

	/* Convert X/Y world coordinates into raster coordinates */
	success = rt_raster_geopoint_to_rasterpoint(raster, x, y, &xr, &yr, NULL);
	if (!success)
	{
		elog(ERROR, "Could not convert world coordinate to raster coordinate");
		PG_RETURN_NULL();
	}

	/* Use appropriate resample algorithm */
	success = rt_band_get_pixel_resample(band, xr, yr, resample_type, &pixvalue, &isnodata);

	/* If the result is -1 or the value is nodata and we take nodata into account
	 * then return nodata = NULL */
	rt_raster_destroy(raster);
	lwgeom_free(lwgeom);
	if (!success || (exclude_nodata_value && isnodata))
	{
		PG_RETURN_NULL();
	}
	PG_RETURN_FLOAT8(pixvalue);
}

static Datum
rtpg_get_pixel_value_bands_common(FunctionCallInfo fcinfo, bool is_point)
{
	rt_pgraster *pgraster = NULL;
	rt_raster raster = NULL;
	ArrayType *bands_arr = NULL;
	Datum *band_elems = NULL;
	bool *band_nulls = NULL;
	int nbands_req = 0;
	bool bands_is_null = PG_ARGISNULL(1);
	bool exclude_nodata_value;
	rt_resample_type resample_type = RT_NEAREST;
	GSERIALIZED *gser = NULL;
	int32_t px = 0;
	int32_t py = 0;
	double xr = 0.0;
	double yr = 0.0;
	bool coord_in_range = false;
	uint16_t num_bands;
	int out_len;
	Datum *out_vals;
	bool *out_nulls;
	int16 f8_typlen;
	bool f8_typbyval;
	char f8_typalign;
	int lbound = 1;
	ArrayType *result;

	if (PG_ARGISNULL(0) || PG_ARGISNULL(2))
		PG_RETURN_NULL();
	if (is_point)
	{
		if (PG_ARGISNULL(3) || PG_ARGISNULL(4))
			PG_RETURN_NULL();
		exclude_nodata_value = PG_GETARG_BOOL(3);
	}
	else
	{
		if (PG_ARGISNULL(3) || PG_ARGISNULL(4))
			PG_RETURN_NULL();
		px = PG_GETARG_INT32(2);
		py = PG_GETARG_INT32(3);
		exclude_nodata_value = PG_GETARG_BOOL(4);
	}

	if (!bands_is_null)
	{
		bands_arr = PG_GETARG_ARRAYTYPE_P(1);
		if (ARR_NDIM(bands_arr) > 1)
			ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("bands must be a one-dimensional array")));
		deconstruct_array(
		    bands_arr, INT4OID, sizeof(int32), true, TYPALIGN_INT, &band_elems, &band_nulls, &nbands_req);
	}

	if (is_point)
	{
		gser = (GSERIALIZED *)PG_DETOAST_DATUM(PG_GETARG_DATUM(2));
		if (gserialized_get_type(gser) != POINTTYPE || gserialized_is_empty(gser))
			elog(ERROR, "Attempting to get the value of a pixel with a non-point geometry");
	}

	pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));
	raster = rt_raster_deserialize(pgraster, FALSE);
	if (!raster)
	{
		if (band_elems)
			pfree(band_elems);
		if (band_nulls)
			pfree(band_nulls);
		if (gser && (Pointer)gser != DatumGetPointer(PG_GETARG_DATUM(2)))
			pfree(gser);
		PG_FREE_IF_COPY(pgraster, 0);
		if (bands_arr)
			PG_FREE_IF_COPY(bands_arr, 1);
		elog(ERROR, "RASTER_getPixelValue: Could not deserialize raster");
	}

	if (is_point)
	{
		if (gserialized_get_srid(gser) != rt_raster_get_srid(raster))
			elog(ERROR, "Raster and geometry do not have the same SRID");
		resample_type = resample_text_to_type(PG_GETARG_TEXT_P(4));
	}

	num_bands = rt_raster_get_num_bands(raster);
	out_len = bands_is_null ? (int)num_bands : nbands_req;

	if (out_len <= 0)
	{
		if (band_elems)
			pfree(band_elems);
		if (band_nulls)
			pfree(band_nulls);
		rt_raster_destroy_with_bands(raster);
		if (gser && (Pointer)gser != DatumGetPointer(PG_GETARG_DATUM(2)))
			pfree(gser);
		PG_FREE_IF_COPY(pgraster, 0);
		if (bands_arr)
			PG_FREE_IF_COPY(bands_arr, 1);
		PG_RETURN_POINTER(construct_empty_array(FLOAT8OID));
	}

	if (is_point)
	{
		POINT4D pt;
		if (gserialized_peek_first_point(gser, &pt) != LW_SUCCESS)
			elog(ERROR, "Attempting to get the value of a pixel with a non-point geometry");
		if (!rt_raster_geopoint_to_rasterpoint(raster, pt.x, pt.y, &xr, &yr, NULL))
			elog(ERROR, "Could not convert world coordinate to raster coordinate");
		coord_in_range = isfinite(xr) && isfinite(yr) && xr >= (double)INT_MIN + 2.0 &&
				 xr <= (double)INT_MAX - 2.0 && yr >= (double)INT_MIN + 2.0 &&
				 yr <= (double)INT_MAX - 2.0;
	}
	else
	{
		uint16_t width = rt_raster_get_width(raster);
		uint16_t height = rt_raster_get_height(raster);
		coord_in_range = (px >= 1 && py >= 1 && px <= (int32_t)width && py <= (int32_t)height);
	}

	out_vals = palloc(sizeof(Datum) * out_len);
	out_nulls = palloc(sizeof(bool) * out_len);

	for (int i = 0; i < out_len; i++)
	{
		int32_t bandnum;
		rt_band band;
		double pixvalue = 0.0;
		bool isnodata = false;
		bool success = false;

		if (bands_is_null)
			bandnum = i + 1;
		else if (band_nulls[i])
		{
			out_nulls[i] = true;
			out_vals[i] = (Datum)0;
			continue;
		}
		else
			bandnum = DatumGetInt32(band_elems[i]);

		if (bandnum < 1)
		{
			elog(NOTICE, "Invalid band index (must use 1-based). Returning NULL");
			out_nulls[i] = true;
			out_vals[i] = (Datum)0;
			continue;
		}

		band = rt_raster_get_band(raster, bandnum - 1);
		if (!band)
		{
			elog(NOTICE,
			     "Could not find raster band of index %d when getting pixel "
			     "value. Returning NULL",
			     bandnum);
			out_nulls[i] = true;
			out_vals[i] = (Datum)0;
			continue;
		}

		if (is_point)
			success = coord_in_range &&
				  rt_band_get_pixel_resample(band, xr, yr, resample_type, &pixvalue, &isnodata);
		else if (coord_in_range)
			success = rt_band_get_pixel(band, px - 1, py - 1, &pixvalue, &isnodata);
		else
		{
			elog(NOTICE,
			     "Attempting to get pixel value with out of range raster coordinates: (%lld, %lld)",
			     (long long)px - 1,
			     (long long)py - 1);
			success = false;
		}

		if (!success || (exclude_nodata_value && isnodata))
		{
			out_nulls[i] = true;
			out_vals[i] = (Datum)0;
		}
		else
		{
			out_nulls[i] = false;
			out_vals[i] = Float8GetDatum(pixvalue);
		}
	}

	get_typlenbyvalalign(FLOAT8OID, &f8_typlen, &f8_typbyval, &f8_typalign);
	result = construct_md_array(
	    out_vals, out_nulls, 1, &out_len, &lbound, FLOAT8OID, f8_typlen, f8_typbyval, f8_typalign);

	pfree(out_vals);
	pfree(out_nulls);
	if (band_elems)
		pfree(band_elems);
	if (band_nulls)
		pfree(band_nulls);
	rt_raster_destroy_with_bands(raster);
	if (gser && (Pointer)gser != DatumGetPointer(PG_GETARG_DATUM(2)))
		pfree(gser);
	PG_FREE_IF_COPY(pgraster, 0);
	if (bands_arr)
		PG_FREE_IF_COPY(bands_arr, 1);

	PG_RETURN_POINTER(result);
}

/*
 * ST_Value(
 *   rast raster,
 *   bands integer[],
 *   x integer,
 *   y integer,
 *   exclude_nodata_value boolean DEFAULT TRUE
 * )
 */
PG_FUNCTION_INFO_V1(RASTER_getPixelValueBands);
Datum
RASTER_getPixelValueBands(PG_FUNCTION_ARGS)
{ return rtpg_get_pixel_value_bands_common(fcinfo, false); }

/*
 * ST_Value(
 *   rast raster,
 *   bands integer[],
 *   pt geometry,
 *   exclude_nodata_value boolean DEFAULT TRUE,
 *   resample text DEFAULT 'nearest'
 * )
 */
PG_FUNCTION_INFO_V1(RASTER_getPixelValueBandsResample);
Datum
RASTER_getPixelValueBandsResample(PG_FUNCTION_ARGS)
{ return rtpg_get_pixel_value_bands_common(fcinfo, true); }

/* ST_Values deserializes the raster once for the entire sample array. */
PG_FUNCTION_INFO_V1(RASTER_getPixelValues);
Datum
RASTER_getPixelValues(PG_FUNCTION_ARGS)
{
	ArrayType *samples = PG_GETARG_ARRAYTYPE_P(1);
	bool pixels = ARR_ELEMTYPE(samples) == INT4OID;
	int ndim = ARR_NDIM(samples);
	int32 band_index = PG_GETARG_INT32(2);
	bool exclude_nodata = PG_GETARG_BOOL(3);
	rt_pgraster *pgraster;
	rt_raster raster;
	rt_band band;
	rt_resample_type resample = RT_NEAREST;
	double igt[6];
	bool has_igt = false;
	int width, height;
	ArrayIterator iter;
	ArrayBuildState *result;
	Datum sample;
	bool isnull;

	if (ndim && (pixels ? ndim != 2 || ARR_DIMS(samples)[1] != 2 : ndim != 1))
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("%s",
				pixels ? "Pixel coordinates must be an array of column/row pairs"
				       : "Sample points must be a one-dimensional array")));

	if (band_index < 1)
	{
		elog(NOTICE, "Invalid band index (must use 1-based). Returning NULL");
		PG_RETURN_NULL();
	}

	pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));
	raster = rt_raster_deserialize(pgraster, FALSE);
	if (!raster)
		elog(ERROR, "Could not deserialize raster for ST_Values");

	band = rt_raster_get_band(raster, band_index - 1);
	if (!band)
	{
		elog(NOTICE, "Could not find raster band of index %d. Returning NULL", band_index);
		rt_raster_destroy_with_bands(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		PG_FREE_IF_COPY(samples, 1);
		PG_RETURN_NULL();
	}

	if (!pixels)
	{
		text *method = PG_GETARG_TEXT_P(4);
		resample = resample_text_to_type(method);
		PG_FREE_IF_COPY(method, 4);
	}
	width = rt_band_get_width(band);
	height = rt_band_get_height(band);

	result = initArrayResult(FLOAT8OID, CurrentMemoryContext, true);
	iter = array_create_iterator(samples, 0, NULL);
	while (array_iterate(iter, &sample, &isnull))
	{
		bool success = false;
		double value = 0;
		bool nodata = false;

		CHECK_FOR_INTERRUPTS();
		if (pixels)
		{
			Datum row;
			bool row_isnull;
			/* Consume the row even for a NULL column. Each pair contributes
			 * one result, including missing and out-of-bounds samples. */
			array_iterate(iter, &row, &row_isnull);
			if (!isnull && !row_isnull)
			{
				int32 x = DatumGetInt32(sample);
				int32 y = DatumGetInt32(row);

				if (x >= 1 && x <= width && y >= 1 && y <= height)
					success = rt_band_get_pixel(band, x - 1, y - 1, &value, &nodata);
			}
		}
		else if (!isnull)
		{
			GSERIALIZED *point = (GSERIALIZED *)PG_DETOAST_DATUM(sample);
			POINT4D p;
			double x, y;

			if (gserialized_get_type(point) != POINTTYPE ||
			    gserialized_peek_first_point(point, &p) != LW_SUCCESS)
				elog(ERROR, "Attempting to get the value of a pixel with a non-point geometry");
			if (gserialized_get_srid(point) != rt_raster_get_srid(raster))
				elog(ERROR, "Raster and geometry do not have the same SRID");

			/* Defer inversion until the first actual point. An empty or
			 * all-NULL array needs no usable geotransform. */
			if (!has_igt)
			{
				if (!rt_raster_get_inverse_geotransform_matrix(raster, NULL, igt))
					elog(ERROR, "Could not convert world coordinate to raster coordinate");
				has_igt = true;
			}
			if (!rt_raster_geopoint_to_rasterpoint(raster, p.x, p.y, &x, &y, igt))
				elog(ERROR, "Could not convert world coordinate to raster coordinate");
			/* Allow edge snapping and keep resampling casts in range. */
			if (x >= -1 && x <= width + 1 && y >= -1 && y <= height + 1)
				success = rt_band_get_pixel_resample(band, x, y, resample, &value, &nodata);

			if ((Pointer)point != DatumGetPointer(sample))
				pfree(point);
		}
		isnull = !success || (exclude_nodata && nodata);
		result = accumArrayResult(
		    result, isnull ? (Datum)0 : Float8GetDatum(value), isnull, FLOAT8OID, CurrentMemoryContext);
	}

	array_free_iterator(iter);

	rt_raster_destroy_with_bands(raster);
	PG_FREE_IF_COPY(pgraster, 0);
	PG_FREE_IF_COPY(samples, 1);
	PG_RETURN_DATUM(makeArrayResult(result, CurrentMemoryContext));
}

/*
 * ST_SetZ(
 *   rast raster,
 *   pt geometry,
 *   resample text DEFAULT 'nearest' ),
 *   band integer default 1,
 *   dimension text default 'z'
 */
PG_FUNCTION_INFO_V1(RASTER_getGeometryValues);
Datum
RASTER_getGeometryValues(PG_FUNCTION_ARGS)
{
	rt_raster raster = NULL;
	rt_pgraster *pgraster = NULL;
	GSERIALIZED *gser;
	LWGEOM *lwgeom_in, *lwgeom_out;
	rt_resample_type resample_type = RT_NEAREST;
	bool success;
	char dimension;
	const char *func_name;
	uint16_t num_bands;
	int32_t band;

	text *resample_text = PG_GETARG_TEXT_P(2);

	/* Dimension depends on the name of calling SQL function */
	/* ST_SetZ()? or ST_SetM()? */
	func_name = get_func_name(fcinfo->flinfo->fn_oid);
	if (strcmp(func_name, "st_setz") == 0)
		dimension = 'z';
	else if (strcmp(func_name, "st_setm") == 0)
		dimension = 'm';
	else
		elog(ERROR, "%s called from unexpected SQL signature", __func__);

	/* Geometry */
	gser = (GSERIALIZED *)PG_DETOAST_DATUM(PG_GETARG_DATUM(1));
	if (gserialized_is_empty(gser))
	{
		elog(ERROR, "Cannot copy value into an empty geometry");
		PG_RETURN_NULL();
	}

	/* Raster */
	pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));
	raster = rt_raster_deserialize(pgraster, FALSE);
	if (!raster)
	{
		elog(ERROR, "Could not deserialize raster");
		PG_RETURN_NULL();
	}

	num_bands = rt_raster_get_num_bands(raster);
	/* Bandnidex is 1-based */
	band = PG_GETARG_INT32(3);
	if (band < 1 || band > num_bands)
	{
		elog(NOTICE, "Invalid band index %d. Must be between 1 and %u", band, num_bands);
		PG_RETURN_NULL();
	}

	/* SRID consistency */
	if (gserialized_get_srid(gser) != rt_raster_get_srid(raster))
	{
		elog(ERROR, "Raster and geometry do not have the same SRID");
		PG_RETURN_NULL();
	}

	/* Process arguments */
	resample_type = resample_text_to_type(resample_text);

	/* Get the geometry */
	lwgeom_in = lwgeom_from_gserialized(gser);

	/* Run the sample */
	success = rt_raster_copy_to_geometry(raster,
					     band - 1,      /* rtcore uses 0-based band number */
					     dimension,     /* 'z' or 'm' */
					     resample_type, /* bilinear or nearest */
					     lwgeom_in,
					     &lwgeom_out);

	rt_raster_destroy(raster);
	lwgeom_free(lwgeom_in);
	if (!success || !lwgeom_out)
	{
		PG_RETURN_NULL();
	}
	PG_RETURN_POINTER(gserialized_from_lwgeom(lwgeom_out, NULL));
}

/*
 * Raster draping transforms endpoints via inverse geotransform igt, inserts
 * vertices where the segment crosses resampling breakpoints (pixel centers for
 * bilinear, cell edges for nearest variants) or raster borders, and samples Z
 * or M with rt_band_get_pixel_resample().
 */
typedef struct {
	rt_raster raster;
	rt_band band;
	rt_resample_type resample;
	bool drape_m;
	uint16_t width;
	uint16_t height;
	double igt[6];
} DrapeRasterCtx;

/* Mirrors private rt_band_snap_pixel_coordinate() in rt_core so bounds checks stay in sync. */
static double
drape_snap_pixel_coord(double coord)
{
	double nearest = round(coord);
	double tol = DBL_EPSILON * fmax(fabs(coord), 1.0) * 16.0;
	return fabs(coord - nearest) <= tol ? nearest : coord;
}

static bool
drape_raster_point(const DrapeRasterCtx *ctx, double xw, double yw, double *z)
{
	double xr, yr, val;
	bool nodata = false;

	if (!rt_raster_geopoint_to_rasterpoint(ctx->raster, xw, yw, &xr, &yr, (double *)ctx->igt))
		return false;

	if (ctx->resample == RT_BILINEAR)
	{
		if (xr < 0.0 || xr >= ctx->width || yr < 0.0 || yr >= ctx->height ||
		    (int)floor(xr) < 0 || (int)floor(xr) >= ctx->width ||
		    (int)floor(yr) < 0 || (int)floor(yr) >= ctx->height)
			return false;
	}
	else
	{
		double sx = drape_snap_pixel_coord(xr);
		double sy = drape_snap_pixel_coord(yr);
		int px, py;

		if (sx < 0.0 || sx > ctx->width || sy < 0.0 || sy > ctx->height)
			return false;
		px = (ctx->resample == RT_NEAREST_UL || ctx->resample == RT_NEAREST_LL)
			 ? (int)ceil(sx) - 1
			 : (int)floor(sx);
		py = (ctx->resample == RT_NEAREST_UL || ctx->resample == RT_NEAREST_UR)
			 ? (int)ceil(sy) - 1
			 : (int)floor(sy);
		if (px < 0 || px >= ctx->width || py < 0 || py >= ctx->height)
			return false;
	}

	if (!rt_band_get_pixel_resample(ctx->band, xr, yr, ctx->resample, &val, &nodata) || nodata)
		return false;

	*z = val;
	return true;
}

static void
drape_push_grid_splits(double c0,
		       double c1,
		       int max_cells,
		       bool half_centers,
		       bool rev,
		       double **ts,
		       size_t *n,
		       size_t *cap)
{
	double dc = c1 - c0;
	double lo = fmin(c0, c1), hi = fmax(c0, c1);
	double off = half_centers ? 0.5 : 0.0;
	int i_start, i_end;

	if (dc == 0.0 || hi <= 0.0 || lo >= max_cells)
		return;

	i_start = (int)ceil(fmax(0.0, lo) - off);
	i_end = (int)floor(fmin((double)max_cells, hi) - off);
	if (i_start < 0)
		i_start = 0;
	if (i_end > max_cells)
		i_end = max_cells;

	for (int i = i_start; i <= i_end; i++)
	{
		double c, t;
		CHECK_FOR_INTERRUPTS();
		c = i + off;
		t = (c - c0) / dc;
		if (t <= 1e-12 || t >= 1.0 - 1e-12)
			continue;
		if (*n == *cap)
		{
			*cap *= 2;
			*ts = repalloc(*ts, mul_size(sizeof(**ts), *cap));
		}
		(*ts)[(*n)++] = rev ? 1.0 - t : t;
	}

	/* Raster borders 0 and max_cells bound bilinear shifts to pixel centers. */
	if (half_centers && max_cells > 0)
	{
		int borders[2] = {0, max_cells};
		for (int k = 0; k < 2; k++)
		{
			double t = ((double)borders[k] - c0) / dc;
			if (t <= 1e-12 || t >= 1.0 - 1e-12)
				continue;
			if (*n == *cap)
			{
				*cap *= 2;
				*ts = repalloc(*ts, mul_size(sizeof(**ts), *cap));
			}
			(*ts)[(*n)++] = rev ? 1.0 - t : t;
		}
	}
}

static int
drape_cmp_double(const void *a, const void *b)
{
	double da = *(const double *)a, db = *(const double *)b;
	return (da > db) - (da < db);
}

static void
drape_raster_point_cb(POINT4D *pt, void *arg)
{
	const DrapeRasterCtx *ctx = arg;
	drape_raster_point(ctx, pt->x, pt->y, ctx->drape_m ? &pt->m : &pt->z);
}

static void
drape_raster_segment_cb(const POINT4D *a, const POINT4D *b, POINTARRAY *out, void *arg)
{
	const DrapeRasterCtx *ctx = arg;
	bool rev = a->x > b->x || (a->x == b->x && a->y > b->y);
	const POINT4D *s0 = rev ? b : a;
	const POINT4D *s1 = rev ? a : b;
	double x0, y0, x1, y1;
	size_t n = 0, cap = 16, m = 0;
	double *ts;

	if ((a->x == b->x && a->y == b->y) || ctx->width == 0 || ctx->height == 0)
		return;

	if (!rt_raster_geopoint_to_rasterpoint(ctx->raster, s0->x, s0->y, &x0, &y0, (double *)ctx->igt) ||
	    !rt_raster_geopoint_to_rasterpoint(ctx->raster, s1->x, s1->y, &x1, &y1, (double *)ctx->igt))
		elog(ERROR, "RASTER_drape: Could not convert world coordinate to raster coordinate");

	ts = palloc(sizeof(*ts) * cap);
	/* Collect canonical fractions t in (0, 1) along s0 -> s1 (pass rev=false). */
	drape_push_grid_splits(x0, x1, ctx->width, ctx->resample == RT_BILINEAR, false, &ts, &n, &cap);
	drape_push_grid_splits(y0, y1, ctx->height, ctx->resample == RT_BILINEAR, false, &ts, &n, &cap);

	if (n > 0)
	{
		POINT4D *pts = palloc(sizeof(*pts) * n);
		bool *cov = palloc(sizeof(*cov) * n);
		double tmp_z;
		bool cov_s0 = drape_raster_point(ctx, s0->x, s0->y, &tmp_z);
		bool cov_s1 = drape_raster_point(ctx, s1->x, s1->y, &tmp_z);
		double prev_t = -1.0;
		POINT4D prev;

		qsort(ts, n, sizeof(*ts), drape_cmp_double);
		for (size_t i = 0; i < n; i++)
		{
			if (prev_t >= 0.0 && ts[i] - prev_t <= 1e-12)
				continue;
			prev_t = ts[i];
			interpolate_point4d(s0, s1, &pts[m], ts[i]);
			cov[m] = drape_raster_point(ctx, pts[m].x, pts[m].y, ctx->drape_m ? &pts[m].m : &pts[m].z);
			m++;
		}

		prev = *a;
		for (size_t k = 0; k < m; k++)
		{
			size_t i = rev ? (m - 1 - k) : k;
			bool prev_c = (i > 0) ? cov[i - 1] : cov_s0;
			bool next_c = (i + 1 < m) ? cov[i + 1] : cov_s1;
			if (!cov[i] && !prev_c && !next_c)
				continue;
			if ((pts[i].x == prev.x && pts[i].y == prev.y) || (pts[i].x == b->x && pts[i].y == b->y))
				continue;
			ptarray_append_point(out, &pts[i], LW_TRUE);
			prev = pts[i];
		}
		pfree(cov);
		pfree(pts);
	}
	pfree(ts);
}

/*
 * ST_Drape(
 *   geom geometry,
 *   rast raster,
 *   bandnumber integer DEFAULT 1,
 *   resample text DEFAULT 'bilinear',
 *   dimension text DEFAULT 'z'
 * ) RETURNS geometry
 */
PG_FUNCTION_INFO_V1(RASTER_drape);
Datum
RASTER_drape(PG_FUNCTION_ARGS)
{
	GSERIALIZED *gser = (GSERIALIZED *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));
	rt_pgraster *pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(1));
	int32_t bandnum = PG_GETARG_INT32(2);
	text *resample_text = PG_GETARG_TEXT_P(3);
	text *dim_text = PG_GETARG_TEXT_P(4);
	char *dim_str;
	DrapeRasterCtx ctx = {0};
	uint16_t num_bands;
	LWGEOM *lwgeom_in, *lwgeom_out;
	GSERIALIZED *result;

	dim_str = text_to_cstring(dim_text);
	if (pg_strcasecmp(dim_str, "z") == 0)
		ctx.drape_m = false;
	else if (pg_strcasecmp(dim_str, "m") == 0)
		ctx.drape_m = true;
	else
		elog(ERROR, "RASTER_drape: Invalid dimension '%s' (must be 'z' or 'm')", dim_str);
	pfree(dim_str);

	ctx.raster = rt_raster_deserialize(pgraster, FALSE);
	if (!ctx.raster)
		elog(ERROR, "RASTER_drape: Could not deserialize raster");

	if (gserialized_get_srid(gser) != clamp_srid(rt_raster_get_srid(ctx.raster)))
		elog(ERROR, "Raster and geometry do not have the same SRID");

	ctx.resample = resample_text_to_type(resample_text);
	num_bands = rt_raster_get_num_bands(ctx.raster);
	if (bandnum < 1 || bandnum > num_bands)
		elog(ERROR, "RASTER_drape: Invalid band index %d (must be between 1 and %u)", bandnum, num_bands);

	ctx.band = rt_raster_get_band(ctx.raster, bandnum - 1);
	if (!ctx.band)
		elog(ERROR, "RASTER_drape: Could not find raster band of index %d", bandnum);

	ctx.width = rt_raster_get_width(ctx.raster);
	ctx.height = rt_raster_get_height(ctx.raster);
	if (ctx.width > 0 && ctx.height > 0 && !rt_raster_get_inverse_geotransform_matrix(ctx.raster, NULL, ctx.igt))
		elog(ERROR, "RASTER_drape: Could not compute inverse geotransform matrix");

	lwgeom_in = lwgeom_from_gserialized(gser);
	lwgeom_out = lwgeom_drape(lwgeom_in, !ctx.drape_m, ctx.drape_m, drape_raster_point_cb, drape_raster_segment_cb, &ctx);
	lwgeom_free(lwgeom_in);
	rt_raster_destroy_with_bands(ctx.raster);
	PG_FREE_IF_COPY(gser, 0);
	PG_FREE_IF_COPY(pgraster, 1);
	PG_FREE_IF_COPY(resample_text, 3);
	PG_FREE_IF_COPY(dim_text, 4);
	if (!lwgeom_out)
	{
		CHECK_FOR_INTERRUPTS();
		elog(ERROR, "RASTER_drape: Failed to drape geometry");
	}
	result = geometry_serialize(lwgeom_out);
	lwgeom_free(lwgeom_out);
	PG_RETURN_POINTER(result);
}

/* The buffers and the raster belong to PostgreSQL memory contexts. */
static size_t
rtpg_pixel_array_sizes(const char *caller, int width, int height, size_t *values_size, size_t *nodata_size)
{
	size_t pixels;
	bool *nodata = NULL;

	if (width < 0 || height < 0 ||
	    !rt_util_size_mul(rt_util_size_from_signed(width), rt_util_size_from_signed(height), &pixels) ||
	    !rt_util_size_mul(pixels, sizeof(Datum), values_size) ||
	    !rt_util_size_mul(pixels, sizeof(*nodata), nodata_size) || !AllocSizeIsValid(*values_size) ||
	    !AllocSizeIsValid(*nodata_size))
		elog(ERROR, "%s: Raster dimensions are too large for pixel arrays", caller);

	return pixels;
}

/* ---------------------------------------------------------------- */
/*  ST_DumpValues function                                          */
/* ---------------------------------------------------------------- */

typedef struct rtpg_dumpvalues_arg_t *rtpg_dumpvalues_arg;
struct rtpg_dumpvalues_arg_t {
	int numbands;
	uint16_t rows;
	uint16_t columns;

	int *nbands; /* 0-based */
	Datum **values;
	bool **nodata;
};

static rtpg_dumpvalues_arg
rtpg_dumpvalues_arg_init(void)
{
	rtpg_dumpvalues_arg arg = NULL;

	arg = palloc(sizeof(struct rtpg_dumpvalues_arg_t));
	if (arg == NULL)
	{
		elog(ERROR, "rtpg_dumpvalues_arg_init: Could not allocate memory for arguments");
		return NULL;
	}

	arg->numbands = 0;
	arg->rows = 0;
	arg->columns = 0;

	arg->nbands = NULL;
	arg->values = NULL;
	arg->nodata = NULL;

	return arg;
}

static void
rtpg_dumpvalues_arg_destroy(rtpg_dumpvalues_arg arg)
{
	int i = 0;

	if (arg->numbands > 0)
	{
		if (arg->nbands != NULL)
			pfree(arg->nbands);

		if (arg->values != NULL)
		{
			for (i = 0; i < arg->numbands; i++)
			{

				if (arg->values[i] != NULL)
					pfree(arg->values[i]);

				if (arg->nodata[i] != NULL)
					pfree(arg->nodata[i]);
			}

			pfree(arg->values);
		}

		if (arg->nodata != NULL)
			pfree(arg->nodata);
	}

	pfree(arg);
}

#define VALUES_LENGTH 2

PG_FUNCTION_INFO_V1(RASTER_dumpValues);
Datum
RASTER_dumpValues(PG_FUNCTION_ARGS)
{
	FuncCallContext *funcctx;
	TupleDesc tupdesc;
	int call_cntr;
	int max_calls;
	int i = 0;
	int x = 0;
	int y = 0;
	int z = 0;

	int16 typlen;
	bool typbyval;
	char typalign;

	rtpg_dumpvalues_arg arg1 = NULL;
	rtpg_dumpvalues_arg arg2 = NULL;

	/* stuff done only on the first call of the function */
	if (SRF_IS_FIRSTCALL())
	{
		MemoryContext oldcontext;
		rt_pgraster *pgraster = NULL;
		rt_raster raster = NULL;
		rt_band band = NULL;
		int numbands = 0;
		int j = 0;
		bool exclude_nodata_value = TRUE;
		size_t npixels;
		size_t values_size;
		size_t nodata_size;

		ArrayType *array;
		Oid etype;
		Datum *e;
		bool *nulls;

		double val = 0;
		bool isnodata = false;

		POSTGIS_RT_DEBUG(2, "RASTER_dumpValues first call");

		/* create a function context for cross-call persistence */
		funcctx = SRF_FIRSTCALL_INIT();

		/* switch to memory context appropriate for multiple function calls */
		oldcontext = MemoryContextSwitchTo(funcctx->multi_call_memory_ctx);

		/* Get input arguments */
		if (PG_ARGISNULL(0))
		{
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}
		pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));

		raster = rt_raster_deserialize(pgraster, FALSE);
		if (!raster)
		{
			PG_FREE_IF_COPY(pgraster, 0);
			ereport(ERROR, (errcode(ERRCODE_OUT_OF_MEMORY), errmsg("Could not deserialize raster")));
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}

		/* check that raster is not empty */
		/*
		if (rt_raster_is_empty(raster)) {
			elog(NOTICE, "Raster provided is empty");
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}
		*/

		/* raster has bands */
		numbands = rt_raster_get_num_bands(raster);
		if (!numbands)
		{
			elog(NOTICE, "Raster provided has no bands");
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}

		/* initialize arg1 */
		arg1 = rtpg_dumpvalues_arg_init();
		if (arg1 == NULL)
		{
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			MemoryContextSwitchTo(oldcontext);
			elog(ERROR, "RASTER_dumpValues: Could not initialize argument structure");
			SRF_RETURN_DONE(funcctx);
		}

		/* nband, array */
		if (!PG_ARGISNULL(1))
		{
			array = PG_GETARG_ARRAYTYPE_P(1);
			etype = ARR_ELEMTYPE(array);
			get_typlenbyvalalign(etype, &typlen, &typbyval, &typalign);

			switch (etype)
			{
			case INT2OID:
			case INT4OID:
				break;
			default:
				rtpg_dumpvalues_arg_destroy(arg1);
				rt_raster_destroy(raster);
				PG_FREE_IF_COPY(pgraster, 0);
				MemoryContextSwitchTo(oldcontext);
				elog(ERROR, "RASTER_dumpValues: Invalid data type for band indexes");
				SRF_RETURN_DONE(funcctx);
				break;
			}

			deconstruct_array(array, etype, typlen, typbyval, typalign, &e, &nulls, &(arg1->numbands));

			arg1->nbands = palloc(sizeof(int) * arg1->numbands);
			if (arg1->nbands == NULL)
			{
				rtpg_dumpvalues_arg_destroy(arg1);
				rt_raster_destroy(raster);
				PG_FREE_IF_COPY(pgraster, 0);
				MemoryContextSwitchTo(oldcontext);
				elog(ERROR, "RASTER_dumpValues: Could not allocate memory for band indexes");
				SRF_RETURN_DONE(funcctx);
			}

			for (i = 0, j = 0; i < arg1->numbands; i++)
			{
				if (nulls[i])
					continue;

				switch (etype)
				{
				case INT2OID:
					arg1->nbands[j] = DatumGetInt16(e[i]) - 1;
					break;
				case INT4OID:
					arg1->nbands[j] = DatumGetInt32(e[i]) - 1;
					break;
				}

				j++;
			}

			if (j < arg1->numbands)
			{
				arg1->nbands = repalloc(arg1->nbands, sizeof(int) * j);
				if (arg1->nbands == NULL)
				{
					rtpg_dumpvalues_arg_destroy(arg1);
					rt_raster_destroy(raster);
					PG_FREE_IF_COPY(pgraster, 0);
					MemoryContextSwitchTo(oldcontext);
					elog(ERROR, "RASTER_dumpValues: Could not reallocate memory for band indexes");
					SRF_RETURN_DONE(funcctx);
				}

				arg1->numbands = j;
			}

			/* validate nbands */
			for (i = 0; i < arg1->numbands; i++)
			{
				if (!rt_raster_has_band(raster, arg1->nbands[i]))
				{
					elog(NOTICE, "Band at index %d not found in raster", arg1->nbands[i] + 1);
					rtpg_dumpvalues_arg_destroy(arg1);
					rt_raster_destroy(raster);
					PG_FREE_IF_COPY(pgraster, 0);
					MemoryContextSwitchTo(oldcontext);
					SRF_RETURN_DONE(funcctx);
				}
			}
		}
		/* no bands specified, return all bands */
		else
		{
			arg1->numbands = numbands;
			arg1->nbands = palloc(sizeof(int) * arg1->numbands);

			if (arg1->nbands == NULL)
			{
				rtpg_dumpvalues_arg_destroy(arg1);
				rt_raster_destroy(raster);
				PG_FREE_IF_COPY(pgraster, 0);
				MemoryContextSwitchTo(oldcontext);
				elog(ERROR, "RASTER_dumpValues: Could not allocate memory for band indexes");
				SRF_RETURN_DONE(funcctx);
			}

			for (i = 0; i < arg1->numbands; i++)
			{
				arg1->nbands[i] = i;
				POSTGIS_RT_DEBUGF(4, "arg1->nbands[%d] = %d", arg1->nbands[i], i);
			}
		}

		arg1->rows = rt_raster_get_height(raster);
		arg1->columns = rt_raster_get_width(raster);
		npixels = rtpg_pixel_array_sizes(__func__, arg1->columns, arg1->rows, &values_size, &nodata_size);

		/* exclude_nodata_value */
		if (!PG_ARGISNULL(2))
			exclude_nodata_value = PG_GETARG_BOOL(2);
		POSTGIS_RT_DEBUGF(4, "exclude_nodata_value = %d", exclude_nodata_value);

		/* allocate memory for each band's values and nodata flags */
		arg1->values = palloc(sizeof(Datum *) * arg1->numbands);
		arg1->nodata = palloc(sizeof(*arg1->nodata) * arg1->numbands);
		if (arg1->values == NULL || arg1->nodata == NULL)
		{
			rtpg_dumpvalues_arg_destroy(arg1);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			MemoryContextSwitchTo(oldcontext);
			elog(ERROR, "RASTER_dumpValues: Could not allocate memory for pixel values");
			SRF_RETURN_DONE(funcctx);
		}
		memset(arg1->values, 0, sizeof(Datum *) * arg1->numbands);
		memset(arg1->nodata, 0, sizeof(*arg1->nodata) * arg1->numbands);

		/* get each band and dump data */
		for (z = 0; z < arg1->numbands; z++)
		{
			/* shortcut if raster is empty */
			if (rt_raster_is_empty(raster))
				break;

			band = rt_raster_get_band(raster, arg1->nbands[z]);
			if (!band)
			{
				int nband = arg1->nbands[z] + 1;
				rtpg_dumpvalues_arg_destroy(arg1);
				rt_raster_destroy(raster);
				PG_FREE_IF_COPY(pgraster, 0);
				MemoryContextSwitchTo(oldcontext);
				elog(ERROR, "RASTER_dumpValues: Could not get band at index %d", nband);
				SRF_RETURN_DONE(funcctx);
			}

			/* allocate memory for values and nodata flags */
			arg1->values[z] = palloc(values_size);
			arg1->nodata[z] = palloc(nodata_size);
			if (arg1->values[z] == NULL || arg1->nodata[z] == NULL)
			{
				rtpg_dumpvalues_arg_destroy(arg1);
				rt_raster_destroy(raster);
				PG_FREE_IF_COPY(pgraster, 0);
				MemoryContextSwitchTo(oldcontext);
				elog(ERROR, "RASTER_dumpValues: Could not allocate memory for pixel values");
				SRF_RETURN_DONE(funcctx);
			}
			memset(arg1->values[z], 0, values_size);
			memset(arg1->nodata[z], 0, nodata_size);

			i = 0;

			/* shortcut if band is NODATA */
			if (rt_band_get_isnodata_flag(band))
			{
				for (uint32_t pi = 0; pi < npixels; pi++)
					arg1->nodata[z][pi] = TRUE;
				continue;
			}

			for (y = 0; y < arg1->rows; y++)
			{
				for (x = 0; x < arg1->columns; x++)
				{
					/* get pixel */
					if (!rt_band_get_pixel(band, x, y, &val, &isnodata))
					{
						int nband = arg1->nbands[z] + 1;
						rtpg_dumpvalues_arg_destroy(arg1);
						rt_raster_destroy(raster);
						PG_FREE_IF_COPY(pgraster, 0);
						MemoryContextSwitchTo(oldcontext);
						elog(ERROR,
						     "RASTER_dumpValues: Could not pixel (%d, %d) of band %d",
						     x,
						     y,
						     nband);
						SRF_RETURN_DONE(funcctx);
					}

					arg1->values[z][i] = Float8GetDatum(val);
					POSTGIS_RT_DEBUGF(
					    5, "arg1->values[z][i] = %f", DatumGetFloat8(arg1->values[z][i]));
					POSTGIS_RT_DEBUGF(
					    5, "clamped is?: %d", rt_band_clamped_value_is_nodata(band, val));

					if (exclude_nodata_value && isnodata)
					{
						arg1->nodata[z][i] = TRUE;
						POSTGIS_RT_DEBUG(5, "nodata = 1");
					}
					else
						POSTGIS_RT_DEBUG(5, "nodata = 0");

					i++;
				}
			}
		}

		/* cleanup */
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);

		/* Store needed information */
		funcctx->user_fctx = arg1;

		/* total number of tuples to be returned */
		funcctx->max_calls = arg1->numbands;

		/* Build a tuple descriptor for our result type */
		if (get_call_result_type(fcinfo, NULL, &tupdesc) != TYPEFUNC_COMPOSITE)
		{
			MemoryContextSwitchTo(oldcontext);
			ereport(ERROR,
				(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
				 errmsg("function returning record called in context "
					"that cannot accept type record")));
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
	arg2 = funcctx->user_fctx;

	/* do when there is more left to send */
	if (call_cntr < max_calls)
	{
		Datum values[VALUES_LENGTH];
		bool nulls[VALUES_LENGTH];
		HeapTuple tuple;
		Datum result;
		ArrayType *mdValues = NULL;
		int ndim = 2;
		int dim[2] = {arg2->rows, arg2->columns};
		int lbound[2] = {1, 1};

		POSTGIS_RT_DEBUGF(3, "call number %d", call_cntr);
		POSTGIS_RT_DEBUGF(4, "dim = %d, %d", dim[0], dim[1]);

		memset(nulls, FALSE, sizeof(bool) * VALUES_LENGTH);

		values[0] = Int32GetDatum(arg2->nbands[call_cntr] + 1);

		/* info about the type of item in the multi-dimensional array (float8). */
		get_typlenbyvalalign(FLOAT8OID, &typlen, &typbyval, &typalign);

		/* if values is NULL, return empty array */
		if (arg2->values[call_cntr] == NULL)
			ndim = 0;

		/* assemble 3-dimension array of values */
		mdValues = construct_md_array(arg2->values[call_cntr],
					      arg2->nodata[call_cntr],
					      ndim,
					      dim,
					      lbound,
					      FLOAT8OID,
					      typlen,
					      typbyval,
					      typalign);
		values[1] = PointerGetDatum(mdValues);

		/* build a tuple and datum */
		tuple = heap_form_tuple(tupdesc, values, nulls);
		result = HeapTupleGetDatum(tuple);

		SRF_RETURN_NEXT(funcctx, result);
	}
	/* do when there is no more left */
	else
	{
		rtpg_dumpvalues_arg_destroy(arg2);
		SRF_RETURN_DONE(funcctx);
	}
}

/**
 * Write value of raster sample on given position and in specified band.
 */
PG_FUNCTION_INFO_V1(RASTER_setPixelValue);
Datum
RASTER_setPixelValue(PG_FUNCTION_ARGS)
{
	rt_pgraster *pgraster = NULL;
	rt_pgraster *pgrtn = NULL;
	rt_raster raster = NULL;
	rt_band band = NULL;
	double pixvalue = 0;
	int32_t bandindex = 0;
	int32_t x = 0;
	int32_t y = 0;
	bool skipset = FALSE;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	/* Check index is not NULL or < 1 */
	if (PG_ARGISNULL(1))
		bandindex = -1;
	else
		bandindex = PG_GETARG_INT32(1);

	if (bandindex < 1)
	{
		elog(NOTICE, "Invalid band index (must use 1-based). Value not set. Returning original raster");
		skipset = TRUE;
	}

	/* Validate pixel coordinates are not null */
	if (PG_ARGISNULL(2))
	{
		elog(NOTICE,
		     "X coordinate can not be NULL when setting pixel value. Value not set. Returning original raster");
		skipset = TRUE;
	}
	else
		x = PG_GETARG_INT32(2);

	if (PG_ARGISNULL(3))
	{
		elog(NOTICE,
		     "Y coordinate can not be NULL when setting pixel value. Value not set. Returning original raster");
		skipset = TRUE;
	}
	else
		y = PG_GETARG_INT32(3);

	POSTGIS_RT_DEBUGF(3, "Pixel coordinates (%d, %d)", x, y);

	/* Deserialize raster */
	pgraster = (rt_pgraster *)PG_DETOAST_DATUM_COPY(PG_GETARG_DATUM(0));

	raster = rt_raster_deserialize(pgraster, FALSE);
	if (!raster)
	{
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_setPixelValue: Could not deserialize raster");
		PG_RETURN_NULL();
	}

	if (!skipset)
	{
		/* Fetch requested band */
		band = rt_raster_get_band(raster, bandindex - 1);
		if (!band)
		{
			elog(NOTICE,
			     "Could not find raster band of index %d when setting "
			     "pixel value. Value not set. Returning original raster",
			     bandindex);
			PG_RETURN_POINTER(pgraster);
		}
		else
		{
			/* Set the pixel value */
			if (PG_ARGISNULL(4))
			{
				if (!rt_band_get_hasnodata_flag(band))
				{
					elog(NOTICE,
					     "Raster do not have a nodata value defined. "
					     "Set band nodata value first. Nodata value not set. "
					     "Returning original raster");
					PG_RETURN_POINTER(pgraster);
				}
				else
				{
					rt_band_get_nodata(band, &pixvalue);
					rt_band_set_pixel(band, x - 1, y - 1, pixvalue, NULL);
				}
			}
			else
			{
				pixvalue = PG_GETARG_FLOAT8(4);
				rt_band_set_pixel(band, x - 1, y - 1, pixvalue, NULL);
			}
		}
	}

	pgrtn = rt_raster_serialize(raster);
	rt_raster_destroy(raster);
	PG_FREE_IF_COPY(pgraster, 0);
	if (!pgrtn)
		PG_RETURN_NULL();

	SET_VARSIZE(pgrtn, pgrtn->size);
	PG_RETURN_POINTER(pgrtn);
}

/**
 * Set pixels to value from array
 */
PG_FUNCTION_INFO_V1(RASTER_setPixelValuesArray);
Datum
RASTER_setPixelValuesArray(PG_FUNCTION_ARGS)
{
	rt_pgraster *pgraster = NULL;
	rt_pgraster *pgrtn = NULL;
	rt_raster raster = NULL;
	rt_band band = NULL;
	int numbands = 0;

	int nband = 0;
	int width = 0;
	int height = 0;

	ArrayType *array;
	Oid etype;
	Datum *elements;
	bool *nulls;
	int16 typlen;
	bool typbyval;
	char typalign;
	int ndims = 1;
	int *dims;
	int num = 0;

	int ul[2] = {0};
	struct pixelvalue {
		int x;
		int y;

		bool noset;
		bool nodata;
		double value;
	};
	struct pixelvalue *pixval = NULL;
	int numpixval = 0;
	int dimpixval[2] = {1, 1};
	int dimnoset[2] = {1, 1};
	int hasnodata = FALSE;
	double nodataval = 0;
	bool keepnodata = FALSE;
	bool hasnosetval = FALSE;
	bool nosetvalisnull = FALSE;
	double nosetval = 0;

	double val = 0;
	bool isnodata = false;

	int i = 0;
	int j = 0;
	int x = 0;
	int y = 0;

	/* pgraster is null, return null */
	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();
	pgraster = (rt_pgraster *)PG_DETOAST_DATUM_COPY(PG_GETARG_DATUM(0));

	/* raster */
	raster = rt_raster_deserialize(pgraster, FALSE);
	if (!raster)
	{
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_setPixelValuesArray: Could not deserialize raster");
		PG_RETURN_NULL();
	}

	/* raster attributes */
	numbands = rt_raster_get_num_bands(raster);
	width = rt_raster_get_width(raster);
	height = rt_raster_get_height(raster);

	/* nband */
	if (PG_ARGISNULL(1))
	{
		elog(NOTICE, "Band index cannot be NULL.  Value must be 1-based.  Returning original raster");
		rt_raster_destroy(raster);
		PG_RETURN_POINTER(pgraster);
	}

	nband = PG_GETARG_INT32(1);
	if (nband < 1 || nband > numbands)
	{
		elog(NOTICE, "Band index is invalid.  Value must be 1-based.  Returning original raster");
		rt_raster_destroy(raster);
		PG_RETURN_POINTER(pgraster);
	}

	/* x, y */
	for (i = 2, j = 0; i < 4; i++, j++)
	{
		if (PG_ARGISNULL(i))
		{
			elog(NOTICE,
			     "%s cannot be NULL.  Value must be 1-based.  Returning original raster",
			     j < 1 ? "X" : "Y");
			rt_raster_destroy(raster);
			PG_RETURN_POINTER(pgraster);
		}

		ul[j] = PG_GETARG_INT32(i);
		if ((ul[j] < 1) || ((j < 1 && ul[j] > width) || (j > 0 && ul[j] > height)))
		{
			elog(NOTICE,
			     "%s is invalid.  Value must be 1-based.  Returning original raster",
			     j < 1 ? "X" : "Y");
			rt_raster_destroy(raster);
			PG_RETURN_POINTER(pgraster);
		}

		/* force 0-based from 1-based */
		ul[j] -= 1;
	}

	/* new value set */
	if (PG_ARGISNULL(4))
	{
		elog(NOTICE, "No values to set.  Returning original raster");
		rt_raster_destroy(raster);
		PG_RETURN_POINTER(pgraster);
	}

	array = PG_GETARG_ARRAYTYPE_P(4);
	etype = ARR_ELEMTYPE(array);
	get_typlenbyvalalign(etype, &typlen, &typbyval, &typalign);

	switch (etype)
	{
	case FLOAT4OID:
	case FLOAT8OID:
		break;
	default:
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_setPixelValuesArray: Invalid data type for new values");
		PG_RETURN_NULL();
		break;
	}

	ndims = ARR_NDIM(array);
	dims = ARR_DIMS(array);
	POSTGIS_RT_DEBUGF(4, "ndims = %d", ndims);

	if (ndims < 1 || ndims > 2)
	{
		elog(NOTICE, "New values array must be of 1 or 2 dimensions.  Returning original raster");
		rt_raster_destroy(raster);
		PG_RETURN_POINTER(pgraster);
	}
	/* outer element, then inner element */
	/* i = 0, y */
	/* i = 1, x */
	if (ndims != 2)
		dimpixval[1] = dims[0];
	else
	{
		dimpixval[0] = dims[0];
		dimpixval[1] = dims[1];
	}
	POSTGIS_RT_DEBUGF(4, "dimpixval = (%d, %d)", dimpixval[0], dimpixval[1]);

	deconstruct_array(array, etype, typlen, typbyval, typalign, &elements, &nulls, &num);

	/* # of elements doesn't match dims */
	if (num < 1 || num != (dimpixval[0] * dimpixval[1]))
	{
		if (num)
		{
			pfree(elements);
			pfree(nulls);
		}
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_setPixelValuesArray: Could not deconstruct new values array");
		PG_RETURN_NULL();
	}

	/* allocate memory for pixval */
	numpixval = num;
	pixval = palloc(sizeof(struct pixelvalue) * numpixval);
	if (pixval == NULL)
	{
		pfree(elements);
		pfree(nulls);
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_setPixelValuesArray: Could not allocate memory for new pixel values");
		PG_RETURN_NULL();
	}

	/* load new values into pixval */
	i = 0;
	for (y = 0; y < dimpixval[0]; y++)
	{
		for (x = 0; x < dimpixval[1]; x++)
		{
			/* 0-based */
			pixval[i].x = ul[0] + x;
			pixval[i].y = ul[1] + y;

			pixval[i].noset = FALSE;
			pixval[i].nodata = FALSE;
			pixval[i].value = 0;

			if (nulls[i])
				pixval[i].nodata = TRUE;
			else
			{
				switch (etype)
				{
				case FLOAT4OID:
					pixval[i].value = DatumGetFloat4(elements[i]);
					break;
				case FLOAT8OID:
					pixval[i].value = DatumGetFloat8(elements[i]);
					break;
				}
			}

			i++;
		}
	}

	pfree(elements);
	pfree(nulls);

	/* now load noset flags */
	if (!PG_ARGISNULL(5))
	{
		array = PG_GETARG_ARRAYTYPE_P(5);
		etype = ARR_ELEMTYPE(array);
		get_typlenbyvalalign(etype, &typlen, &typbyval, &typalign);

		switch (etype)
		{
		case BOOLOID:
			break;
		default:
			pfree(pixval);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			elog(ERROR, "RASTER_setPixelValuesArray: Invalid data type for noset flags");
			PG_RETURN_NULL();
			break;
		}

		ndims = ARR_NDIM(array);
		dims = ARR_DIMS(array);
		POSTGIS_RT_DEBUGF(4, "ndims = %d", ndims);

		if (ndims < 1 || ndims > 2)
		{
			elog(NOTICE, "Noset flags array must be of 1 or 2 dimensions.  Returning original raster");
			pfree(pixval);
			rt_raster_destroy(raster);
			PG_RETURN_POINTER(pgraster);
		}
		/* outer element, then inner element */
		/* i = 0, y */
		/* i = 1, x */
		if (ndims != 2)
			dimnoset[1] = dims[0];
		else
		{
			dimnoset[0] = dims[0];
			dimnoset[1] = dims[1];
		}
		POSTGIS_RT_DEBUGF(4, "dimnoset = (%d, %d)", dimnoset[0], dimnoset[1]);

		deconstruct_array(array, etype, typlen, typbyval, typalign, &elements, &nulls, &num);

		/* # of elements doesn't match dims */
		if (num < 1 || num != (dimnoset[0] * dimnoset[1]))
		{
			pfree(pixval);
			if (num)
			{
				pfree(elements);
				pfree(nulls);
			}
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			elog(ERROR, "RASTER_setPixelValuesArray: Could not deconstruct noset flags array");
			PG_RETURN_NULL();
		}

		i = 0;
		j = 0;
		for (y = 0; y < dimnoset[0]; y++)
		{
			if (y >= dimpixval[0])
				break;

			for (x = 0; x < dimnoset[1]; x++)
			{
				/* fast forward noset elements */
				if (x >= dimpixval[1])
				{
					i += (dimnoset[1] - dimpixval[1]);
					break;
				}

				if (!nulls[i] && DatumGetBool(elements[i]))
					pixval[j].noset = TRUE;

				i++;
				j++;
			}

			/* fast forward pixval */
			if (x < dimpixval[1])
				j += (dimpixval[1] - dimnoset[1]);
		}

		pfree(elements);
		pfree(nulls);
	}
	/* hasnosetvalue and nosetvalue */
	else if (!PG_ARGISNULL(6) && PG_GETARG_BOOL(6))
	{
		hasnosetval = TRUE;
		if (PG_ARGISNULL(7))
			nosetvalisnull = TRUE;
		else
			nosetval = PG_GETARG_FLOAT8(7);
	}

#if POSTGIS_DEBUG_LEVEL > 0
	for (i = 0; i < numpixval; i++)
	{
		POSTGIS_RT_DEBUGF(4,
				  "pixval[%d](x, y, noset, nodata, value) = (%d, %d, %d, %d, %f)",
				  i,
				  pixval[i].x,
				  pixval[i].y,
				  pixval[i].noset,
				  pixval[i].nodata,
				  pixval[i].value);
	}
#endif

	/* keepnodata flag */
	if (!PG_ARGISNULL(8))
		keepnodata = PG_GETARG_BOOL(8);

	/* get band */
	band = rt_raster_get_band(raster, nband - 1);
	if (!band)
	{
		elog(NOTICE, "Could not find band at index %d. Returning original raster", nband);
		pfree(pixval);
		rt_raster_destroy(raster);
		PG_RETURN_POINTER(pgraster);
	}

	/* get band nodata info */
	/* has NODATA, use NODATA */
	hasnodata = rt_band_get_hasnodata_flag(band);
	if (hasnodata)
		rt_band_get_nodata(band, &nodataval);
	/* no NODATA, use min possible value */
	else
		nodataval = rt_band_get_min_value(band);

	/* set pixels */
	for (i = 0; i < numpixval; i++)
	{
		/* noset = true, skip */
		if (pixval[i].noset)
			continue;
		/* check against nosetval */
		else if (hasnosetval)
		{
			/* pixel = NULL AND nosetval = NULL */
			if (pixval[i].nodata && nosetvalisnull)
				continue;
			/* pixel value = nosetval */
			else if (!pixval[i].nodata && !nosetvalisnull && FLT_EQ(pixval[i].value, nosetval))
				continue;
		}

		/* if pixel is outside bounds, skip */
		if ((pixval[i].x < 0 || pixval[i].x >= width) || (pixval[i].y < 0 || pixval[i].y >= height))
		{
			elog(NOTICE,
			     "Cannot set value for pixel (%d, %d) outside raster bounds: %d x %d",
			     pixval[i].x + 1,
			     pixval[i].y + 1,
			     width,
			     height);
			continue;
		}

		/* if hasnodata = TRUE and keepnodata = TRUE, inspect pixel value */
		if (hasnodata && keepnodata)
		{
			bool success = rt_band_get_pixel(band, pixval[i].x, pixval[i].y, &val, &isnodata);
			if (!success)
			{
				pfree(pixval);
				rt_raster_destroy(raster);
				PG_FREE_IF_COPY(pgraster, 0);
				elog(ERROR, "Cannot get value of pixel");
				PG_RETURN_NULL();
			}

			/* pixel value = NODATA, skip */
			if (isnodata)
			{
				continue;
			}
		}

		if (pixval[i].nodata)
			rt_band_set_pixel(band, pixval[i].x, pixval[i].y, nodataval, NULL);
		else
			rt_band_set_pixel(band, pixval[i].x, pixval[i].y, pixval[i].value, NULL);
	}

	pfree(pixval);

	/* serialize new raster */
	pgrtn = rt_raster_serialize(raster);
	rt_raster_destroy(raster);
	PG_FREE_IF_COPY(pgraster, 0);
	if (!pgrtn)
		PG_RETURN_NULL();

	SET_VARSIZE(pgrtn, pgrtn->size);
	PG_RETURN_POINTER(pgrtn);
}

/* All coordinates in this window are zero-based. */
typedef struct {
	uint32_t dest;
	uint32_t source;
	uint32_t count;
} rtpg_copy_axis;

static bool
rtpg_clip_copy_axis(int32_t start_one_based,
		    int32_t length,
		    uint16_t dest_size,
		    uint16_t source_size,
		    int32_t origin,
		    rtpg_copy_axis *axis)
{
	int64_t start = (int64_t)start_one_based - 1;
	int64_t first, end;

	if (origin <= -(int32_t)source_size || origin >= dest_size)
		return false;

	first = Max(Max(start, 0), origin);
	end = Min(Min(start + length, dest_size), origin + source_size);
	if (first >= end)
		return false;

	/* Both offsets and the length are bounded by the raster dimensions. */
	axis->dest = first;
	axis->source = first - origin;
	axis->count = end - first;
	return true;
}

static bool
rtpg_copy_pixel_values(rt_band dest,
		       rt_band source,
		       rtpg_copy_axis col,
		       rtpg_copy_axis row,
		       bool keepdestnodata,
		       bool keepsourcenodata)
{
	bool changed = false;

	/* The cached all-NODATA flag can mask stored floating-point samples
	 * that compare equal to NODATA. Only this local band is changed. */
	if (!keepsourcenodata)
		rt_band_set_isnodata_flag(source, 0);

	for (uint32_t y = 0; y < row.count; y++)
	{
		CHECK_FOR_INTERRUPTS();
		for (uint32_t x = 0; x < col.count; x++)
		{
			double value;
			bool isnodata;
			if (!rt_band_get_pixel(
				source, col.source + x, row.source + y, &value, keepsourcenodata ? &isnodata : NULL))
				elog(ERROR, "ST_SetValues: Could not read source pixel");
			/* Copy the raw source value unless the caller asked to skip it.
			 * The two bands can use different NODATA values. */
			if (keepsourcenodata && isnodata)
				continue;

			if (keepdestnodata)
			{
				double oldvalue;
				if (!rt_band_get_pixel(dest, col.dest + x, row.dest + y, &oldvalue, &isnodata))
					elog(ERROR, "ST_SetValues: Could not read destination pixel");
				if (isnodata)
					continue;
			}

			if (!rt_band_set_pixel(dest, col.dest + x, row.dest + y, value, NULL))
				elog(ERROR, "ST_SetValues: Could not set destination pixel");
			changed = true;
		}
	}
	return changed;
}

/** Copy the intersection of the requested window and both rasters. */
PG_FUNCTION_INFO_V1(RASTER_setPixelValuesRaster);
Datum
RASTER_setPixelValuesRaster(PG_FUNCTION_ARGS)
{
	Datum original;
	rt_pgraster *pgdest, *pgsource, *result;
	rt_raster dest, source;
	rt_band destband, sourceband;
	int32_t dest_band = PG_ARGISNULL(1) ? 0 : PG_GETARG_INT32(1);
	int32_t source_band = PG_ARGISNULL(7) ? 0 : PG_GETARG_INT32(7);
	bool empty_dest, empty_source;
	bool changed = false;

	if (PG_ARGISNULL(0))
	{
		elog(NOTICE, "ST_SetValues: No destination raster provided. Returning NULL");
		PG_RETURN_NULL();
	}
	original = PG_GETARG_DATUM(0);

	if (PG_ARGISNULL(6) || dest_band < 1 || source_band < 1)
	{
		if (PG_ARGISNULL(6))
			elog(NOTICE, "ST_SetValues: No source raster provided. Returning destination raster");
		else
			elog(NOTICE,
			     "ST_SetValues: %s band out of range. Returning destination raster",
			     dest_band < 1 ? "destination" : "source");
		PG_RETURN_DATUM(original);
	}

	pgdest = (rt_pgraster *)PG_DETOAST_DATUM_COPY(original);
	pgsource = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(6));
	dest = rt_raster_deserialize(pgdest, FALSE);
	source = rt_raster_deserialize(pgsource, FALSE);
	if (!dest || !source)
		elog(ERROR, "ST_SetValues: Could not deserialize raster");

	destband = rt_raster_get_band(dest, dest_band - 1);
	sourceband = rt_raster_get_band(source, source_band - 1);
	empty_dest = !destband || rt_raster_is_empty(dest);
	empty_source = !sourceband || rt_raster_is_empty(source);

	if (empty_dest || empty_source)
	{
		elog(NOTICE,
		     "ST_SetValues: Empty or no band %s raster provided. Returning destination raster",
		     empty_dest ? "destination" : "source");
	}
	else
	{
		int32_t source_origin[2];
		rtpg_copy_axis col, row;

		if (PG_ARGISNULL(2) || PG_ARGISNULL(3) || PG_ARGISNULL(4) || PG_ARGISNULL(5) ||
		    PG_GETARG_INT32(4) <= 0 || PG_GETARG_INT32(5) <= 0)
			elog(
			    ERROR,
			    "Values for x, y, width, and height must be non-NULL, and width and height must be greater than zero");

		if (rt_raster_get_srid(dest) != rt_raster_get_srid(source))
			elog(ERROR, "The two rasters do not have the same SRID");

		if (!rt_raster_copy_grid_offset(dest, source, source_origin))
			elog(ERROR, "The two rasters do not have the same alignment");

		if (rtpg_clip_copy_axis(PG_GETARG_INT32(2),
					PG_GETARG_INT32(4),
					rt_raster_get_width(dest),
					rt_raster_get_width(source),
					source_origin[0],
					&col) &&
		    rtpg_clip_copy_axis(PG_GETARG_INT32(3),
					PG_GETARG_INT32(5),
					rt_raster_get_height(dest),
					rt_raster_get_height(source),
					source_origin[1],
					&row))
		{
			bool keepdestnodata =
			    !PG_ARGISNULL(8) && PG_GETARG_BOOL(8) && rt_band_get_hasnodata_flag(destband);
			bool keepsourcenodata = !PG_ARGISNULL(9) && PG_GETARG_BOOL(9);
			if (keepsourcenodata && !rt_band_get_hasnodata_flag(sourceband))
			{
				elog(
				    NOTICE,
				    "ST_SetValues: keepsourcenodata was set to TRUE but source raster band does not have a nodata value. keepsourcenodata reset to FALSE");
				keepsourcenodata = false;
			}

			if (!(keepsourcenodata && rt_band_get_isnodata_flag(sourceband)) &&
			    !(keepdestnodata && rt_band_get_isnodata_flag(destband)))
				changed = rtpg_copy_pixel_values(
				    destband, sourceband, col, row, keepdestnodata, keepsourcenodata);
		}
	}

	result = changed ? rt_raster_serialize(dest) : NULL;
	rt_raster_destroy_with_bands(source);
	rt_raster_destroy_with_bands(dest);
	PG_FREE_IF_COPY(pgsource, 6);
	pfree(pgdest);

	if (!changed)
		PG_RETURN_DATUM(original);
	if (!result)
		PG_RETURN_NULL();

	SET_VARSIZE(result, result->size);
	PG_RETURN_POINTER(result);
}

/* ---------------------------------------------------------------- */
/*  ST_SetValues using geomval array                                */
/* ---------------------------------------------------------------- */

typedef struct rtpg_setvaluesgv_arg_t *rtpg_setvaluesgv_arg;
typedef struct rtpg_setvaluesgv_geomval_t *rtpg_setvaluesgv_geomval;

struct rtpg_setvaluesgv_arg_t {
	int ngv;
	rtpg_setvaluesgv_geomval gv;

	bool keepnodata;
};

struct rtpg_setvaluesgv_geomval_t {
	struct {
		bool nodata;
		double value;
	} pixval;

	LWGEOM *geom;
	rt_raster mask;
};

static rtpg_setvaluesgv_arg
rtpg_setvaluesgv_arg_init(void)
{
	rtpg_setvaluesgv_arg arg = palloc(sizeof(struct rtpg_setvaluesgv_arg_t));
	if (arg == NULL)
	{
		elog(ERROR, "rtpg_setvaluesgv_arg_init: Could not allocate memory for function arguments");
		return NULL;
	}

	arg->ngv = 0;
	arg->gv = NULL;
	arg->keepnodata = false;

	return arg;
}

static void
rtpg_setvaluesgv_arg_destroy(rtpg_setvaluesgv_arg arg)
{
	int i = 0;

	if (arg->gv != NULL)
	{
		for (i = 0; i < arg->ngv; i++)
		{
			if (arg->gv[i].geom != NULL)
				lwgeom_free(arg->gv[i].geom);
			if (arg->gv[i].mask != NULL)
				rt_raster_destroy(arg->gv[i].mask);
		}

		pfree(arg->gv);
	}

	pfree(arg);
}

static int
rtpg_setvalues_geomval_callback(rt_iterator_arg arg, void *userarg, double *value, int *nodata)
{
	rtpg_setvaluesgv_arg funcarg = (rtpg_setvaluesgv_arg)userarg;
	int i = 0;
	int j = 0;

	*value = 0;
	*nodata = 0;

	POSTGIS_RT_DEBUGF(4, "keepnodata = %d", funcarg->keepnodata);

	/* keepnodata = TRUE */
	if (funcarg->keepnodata && arg->nodata[0][0][0])
	{
		POSTGIS_RT_DEBUG(3, "keepnodata = 1 AND source raster pixel is NODATA");
		*nodata = 1;
		return 1;
	}

	for (i = arg->rasters - 1, j = funcarg->ngv - 1; i > 0; i--, j--)
	{
		POSTGIS_RT_DEBUGF(4, "checking raster %d", i);

		/* mask is NODATA */
		if (arg->nodata[i][0][0])
			continue;
		/* mask is NOT NODATA */
		else
		{
			POSTGIS_RT_DEBUGF(4, "Using information from geometry %d", j);

			if (funcarg->gv[j].pixval.nodata)
				*nodata = 1;
			else
				*value = funcarg->gv[j].pixval.value;

			return 1;
		}
	}

	POSTGIS_RT_DEBUG(4, "Using information from source raster");

	/* still here */
	if (arg->nodata[0][0][0])
		*nodata = 1;
	else
		*value = arg->values[0][0][0];

	return 1;
}

PG_FUNCTION_INFO_V1(RASTER_setPixelValuesGeomval);
Datum
RASTER_setPixelValuesGeomval(PG_FUNCTION_ARGS)
{
	rt_pgraster *pgraster = NULL;
	rt_pgraster *pgrtn = NULL;
	rt_raster raster = NULL;
	rt_band band = NULL;
	rt_raster _raster = NULL;
	rt_band _band = NULL;
	int nband = 0; /* 1-based */

	int numbands = 0;
	int width = 0;
	int height = 0;
	int32_t srid = 0;
	double gt[6] = {0};

	rt_pixtype pixtype = PT_END;
	int hasnodata = 0;
	double nodataval = 0;

	rtpg_setvaluesgv_arg arg = NULL;
	int allpoint = 0;

	ArrayType *array;
	Oid etype;
	Datum *e;
	bool *nulls;
	int16 typlen;
	bool typbyval;
	char typalign;
	int n = 0;

	HeapTupleHeader tup;
	bool isnull;
	Datum tupv;

	GSERIALIZED *gser = NULL;
	uint8_t gtype;
	lwvarlena_t *wkb = NULL;

	int i = 0;
	uint32_t j = 0;

	/* pgraster is null, return null */
	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();
	pgraster = (rt_pgraster *)PG_DETOAST_DATUM_COPY(PG_GETARG_DATUM(0));

	/* raster */
	raster = rt_raster_deserialize(pgraster, FALSE);
	if (!raster)
	{
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_setPixelValuesGeomval: Could not deserialize raster");
		PG_RETURN_NULL();
	}

	/* raster attributes */
	numbands = rt_raster_get_num_bands(raster);
	width = rt_raster_get_width(raster);
	height = rt_raster_get_height(raster);
	srid = clamp_srid(rt_raster_get_srid(raster));
	rt_raster_get_geotransform_matrix(raster, gt);

	/* nband */
	if (PG_ARGISNULL(1))
	{
		elog(NOTICE, "Band index cannot be NULL.  Value must be 1-based.  Returning original raster");
		rt_raster_destroy(raster);
		PG_RETURN_POINTER(pgraster);
	}

	nband = PG_GETARG_INT32(1);
	if (nband < 1 || nband > numbands)
	{
		elog(NOTICE, "Band index is invalid.  Value must be 1-based.  Returning original raster");
		rt_raster_destroy(raster);
		PG_RETURN_POINTER(pgraster);
	}

	/* get band attributes */
	band = rt_raster_get_band(raster, nband - 1);
	pixtype = rt_band_get_pixtype(band);
	hasnodata = rt_band_get_hasnodata_flag(band);
	if (hasnodata)
		rt_band_get_nodata(band, &nodataval);

	/* array of geomval (2) */
	if (PG_ARGISNULL(2))
	{
		elog(NOTICE, "No values to set.  Returning original raster");
		rt_raster_destroy(raster);
		PG_RETURN_POINTER(pgraster);
	}

	array = PG_GETARG_ARRAYTYPE_P(2);
	etype = ARR_ELEMTYPE(array);
	get_typlenbyvalalign(etype, &typlen, &typbyval, &typalign);

	deconstruct_array(array, etype, typlen, typbyval, typalign, &e, &nulls, &n);

	if (!n)
	{
		elog(NOTICE, "No values to set.  Returning original raster");
		rt_raster_destroy(raster);
		PG_RETURN_POINTER(pgraster);
	}

	/* init arg */
	arg = rtpg_setvaluesgv_arg_init();
	if (arg == NULL)
	{
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_setPixelValuesGeomval: Could not initialize argument structure");
		PG_RETURN_NULL();
	}

	arg->gv = palloc(sizeof(struct rtpg_setvaluesgv_geomval_t) * n);
	if (arg->gv == NULL)
	{
		rtpg_setvaluesgv_arg_destroy(arg);
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_setPixelValuesGeomval: Could not allocate memory for geomval array");
		PG_RETURN_NULL();
	}

	/* process each element */
	arg->ngv = 0;
	for (i = 0; i < n; i++)
	{
		if (nulls[i])
			continue;

		arg->gv[arg->ngv].pixval.nodata = false;
		arg->gv[arg->ngv].pixval.value = 0;
		arg->gv[arg->ngv].geom = NULL;
		arg->gv[arg->ngv].mask = NULL;

		/* each element is a tuple */
		tup = (HeapTupleHeader)DatumGetPointer(e[i]);
		if (NULL == tup)
		{
			rtpg_setvaluesgv_arg_destroy(arg);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			elog(ERROR, "RASTER_setPixelValuesGeomval: Invalid argument for geomval at index %d", i);
			PG_RETURN_NULL();
		}

		/* first element, geometry */
		POSTGIS_RT_DEBUG(4, "Processing first element (geometry)");
		tupv = GetAttributeByName(tup, "geom", &isnull);
		if (isnull)
		{
			elog(NOTICE, "First argument (geom) of geomval at index %d is NULL. Skipping", i);
			continue;
		}

		gser = (GSERIALIZED *)PG_DETOAST_DATUM(tupv);
		arg->gv[arg->ngv].geom = lwgeom_from_gserialized(gser);
		if (arg->gv[arg->ngv].geom == NULL)
		{
			rtpg_setvaluesgv_arg_destroy(arg);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			elog(ERROR,
			     "RASTER_setPixelValuesGeomval: Could not deserialize geometry of geomval at index %d",
			     i);
			PG_RETURN_NULL();
		}

		/* empty geometry */
		if (lwgeom_is_empty(arg->gv[arg->ngv].geom))
		{
			elog(NOTICE, "First argument (geom) of geomval at index %d is an empty geometry. Skipping", i);
			continue;
		}

		/* check SRID */
		if (clamp_srid(gserialized_get_srid(gser)) != srid)
		{
			elog(
			    NOTICE,
			    "Geometry provided for geomval at index %d does not have the same SRID as the raster: %d. Returning original raster",
			    i,
			    srid);
			rtpg_setvaluesgv_arg_destroy(arg);
			rt_raster_destroy(raster);
			PG_RETURN_POINTER(pgraster);
		}

		/* Get a 2D version of the geometry if necessary */
		if (lwgeom_ndims(arg->gv[arg->ngv].geom) > 2)
		{
			LWGEOM *geom2d = lwgeom_force_2d(arg->gv[arg->ngv].geom);
			lwgeom_free(arg->gv[arg->ngv].geom);
			arg->gv[arg->ngv].geom = geom2d;
		}

		/* filter for types */
		gtype = gserialized_get_type(gser);

		/* shortcuts for POINT and MULTIPOINT */
		if (gtype == POINTTYPE || gtype == MULTIPOINTTYPE)
			allpoint++;

		/* get wkb of geometry */
		POSTGIS_RT_DEBUG(3, "getting wkb of geometry");
		wkb = lwgeom_to_wkb_varlena(arg->gv[arg->ngv].geom, WKB_SFSQL);

		/* rasterize geometry */
		arg->gv[arg->ngv].mask = rt_raster_gdal_rasterize((unsigned char *)wkb->data,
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
								  &(gt[1]),
								  &(gt[5]),
								  NULL,
								  NULL,
								  &(gt[0]),
								  &(gt[3]),
								  &(gt[2]),
								  &(gt[4]),
								  NULL);

		pfree(wkb);
		if (gtype != POINTTYPE && gtype != MULTIPOINTTYPE)
		{
			lwgeom_free(arg->gv[arg->ngv].geom);
			arg->gv[arg->ngv].geom = NULL;
		}

		if (arg->gv[arg->ngv].mask == NULL)
		{
			rtpg_setvaluesgv_arg_destroy(arg);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			elog(ERROR,
			     "RASTER_setPixelValuesGeomval: Could not rasterize geometry of geomval at index %d",
			     i);
			PG_RETURN_NULL();
		}

		/* set SRID */
		rt_raster_set_srid(arg->gv[arg->ngv].mask, srid);

		/* second element, value */
		POSTGIS_RT_DEBUG(4, "Processing second element (val)");
		tupv = GetAttributeByName(tup, "val", &isnull);
		if (isnull)
		{
			elog(NOTICE, "Second argument (val) of geomval at index %d is NULL. Treating as NODATA", i);
			arg->gv[arg->ngv].pixval.nodata = true;
		}
		else
			arg->gv[arg->ngv].pixval.value = DatumGetFloat8(tupv);

		(arg->ngv)++;
	}

	/* redim arg->gv if needed */
	if (arg->ngv < n)
	{
		arg->gv = repalloc(arg->gv, sizeof(struct rtpg_setvaluesgv_geomval_t) * arg->ngv);
		if (arg->gv == NULL)
		{
			rtpg_setvaluesgv_arg_destroy(arg);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			elog(ERROR, "RASTER_setPixelValuesGeomval: Could not reallocate memory for geomval array");
			PG_RETURN_NULL();
		}
	}

	/* keepnodata */
	if (!PG_ARGISNULL(3))
		arg->keepnodata = PG_GETARG_BOOL(3);
	POSTGIS_RT_DEBUGF(3, "keepnodata = %d", arg->keepnodata);

	/* keepnodata = TRUE and band is NODATA */
	if (arg->keepnodata && rt_band_get_isnodata_flag(band))
	{
		POSTGIS_RT_DEBUG(3, "keepnodata = TRUE and band is NODATA. Not doing anything");
	}
	/* all elements are points */
	else if (allpoint == arg->ngv)
	{
		double igt[6] = {0};
		double xy[2] = {0};
		double value = 0;
		bool isnodata = false;

		LWCOLLECTION *coll = NULL;
		LWPOINT *point = NULL;
		POINT2D p;

		POSTGIS_RT_DEBUG(3, "all geometries are points, using direct to pixel method");

		/* cache inverse gretransform matrix */
		rt_raster_get_inverse_geotransform_matrix(NULL, gt, igt);

		/* process each geometry */
		for (i = 0; i < arg->ngv; i++)
		{
			/* convert geometry to collection */
			coll = lwgeom_as_lwcollection(lwgeom_as_multi(arg->gv[i].geom));

			/* process each point in collection */
			for (j = 0; j < coll->ngeoms; j++)
			{
				point = lwgeom_as_lwpoint(coll->geoms[j]);
				getPoint2d_p(point->point, 0, &p);

				if (!rt_raster_geopoint_to_cell(raster, p.x, p.y, &(xy[0]), &(xy[1]), igt))
				{
					rtpg_setvaluesgv_arg_destroy(arg);
					rt_raster_destroy(raster);
					PG_FREE_IF_COPY(pgraster, 0);
					elog(ERROR,
					     "RASTER_setPixelValuesGeomval: Could not process coordinates of point");
					PG_RETURN_NULL();
				}

				/* skip point if outside raster */
				if ((xy[0] < 0 || xy[0] >= width) || (xy[1] < 0 || xy[1] >= height))
				{
					elog(NOTICE, "Point is outside raster extent. Skipping");
					continue;
				}

				/* get pixel value */
				if (!rt_band_get_pixel(band, xy[0], xy[1], &value, &isnodata))
				{
					rtpg_setvaluesgv_arg_destroy(arg);
					rt_raster_destroy(raster);
					PG_FREE_IF_COPY(pgraster, 0);
					elog(ERROR, "RASTER_setPixelValuesGeomval: Could not get pixel value");
					PG_RETURN_NULL();
				}

				/* keepnodata = TRUE AND pixel value is NODATA */
				if (arg->keepnodata && isnodata)
					continue;

				/* set pixel */
				if (arg->gv[i].pixval.nodata)
					rt_band_set_pixel(band, xy[0], xy[1], nodataval, NULL);
				else
					rt_band_set_pixel(band, xy[0], xy[1], arg->gv[i].pixval.value, NULL);
			}
		}
	}
	/* run iterator otherwise */
	else
	{
		rt_iterator itrset;
		bool success;

		POSTGIS_RT_DEBUG(3, "a mix of geometries, using iterator method");

		/* init itrset */
		itrset = palloc(sizeof(struct rt_iterator_t) * (arg->ngv + 1));
		if (itrset == NULL)
		{
			rtpg_setvaluesgv_arg_destroy(arg);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			elog(ERROR, "RASTER_setPixelValuesGeomval: Could not allocate memory for iterator arguments");
			PG_RETURN_NULL();
		}

		/* set first raster's info */
		itrset[0].raster = raster;
		itrset[0].nband = nband - 1;
		itrset[0].nbnodata = 1;

		/* set other raster's info */
		for (i = 0, j = 1; i < arg->ngv; i++, j++)
		{
			itrset[j].raster = arg->gv[i].mask;
			itrset[j].nband = 0;
			itrset[j].nbnodata = 1;
		}

		/* pass to iterator */
		success = rt_raster_iterator(itrset,
					     arg->ngv + 1,
					     ET_FIRST,
					     NULL,
					     pixtype,
					     hasnodata,
					     nodataval,
					     0,
					     0,
					     NULL,
					     arg,
					     rtpg_setvalues_geomval_callback,
					     &_raster);
		pfree(itrset);

		if (!success)
		{
			rtpg_setvaluesgv_arg_destroy(arg);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			elog(ERROR, "RASTER_setPixelValuesGeomval: Could not run raster iterator function");
			PG_RETURN_NULL();
		}

		/* copy band from _raster to raster */
		_band = rt_raster_get_band(_raster, 0);
		if (_band == NULL)
		{
			rtpg_setvaluesgv_arg_destroy(arg);
			rt_raster_destroy(_raster);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			elog(ERROR, "RASTER_setPixelValuesGeomval: Could not get band from working raster");
			PG_RETURN_NULL();
		}

		_band = rt_raster_replace_band(raster, _band, nband - 1);
		if (_band == NULL)
		{
			rtpg_setvaluesgv_arg_destroy(arg);
			rt_raster_destroy(_raster);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			elog(ERROR, "RASTER_setPixelValuesGeomval: Could not replace band in output raster");
			PG_RETURN_NULL();
		}

		rt_band_destroy(_band);
		rt_raster_destroy(_raster);
	}

	rtpg_setvaluesgv_arg_destroy(arg);

	pgrtn = rt_raster_serialize(raster);
	rt_raster_destroy(raster);
	PG_FREE_IF_COPY(pgraster, 0);

	POSTGIS_RT_DEBUG(3, "Finished");

	if (!pgrtn)
		PG_RETURN_NULL();

	SET_VARSIZE(pgrtn, pgrtn->size);
	PG_RETURN_POINTER(pgrtn);
}

typedef struct rtpg_draw_agg_state_t {
	rt_pgraster *pgrast;
	rt_raster rast;
} *rtpg_draw_agg_state;

/* Parse (geom, band_values|value) and burn onto rast in place; returns true if burned. */
static bool
rtpg_draw_burn(rt_raster rast, FunctionCallInfo fcinfo, bool keep_nodata, bool touched, double opacity, bool antialias)
{
	Datum geom_datum;
	Datum values_datum;
	Oid valtype;
	GSERIALIZED *gser = NULL;
	ArrayType *array = NULL;
	LWGEOM *geom = NULL;
	lwvarlena_t *wkb = NULL;
	int32_t rast_srid;
	int32_t geom_srid;
	uint16_t num_bands;
	double scalar_val = 0.0;
	bool scalar_null = false;
	double *vals = NULL;
	bool *nulls = NULL;
	int n = 0;
	bool heap_vals = false;
	bool ok;

	if (PG_ARGISNULL(2))
		return false;

	valtype = get_fn_expr_argtype(fcinfo->flinfo, 3);
	if (valtype != FLOAT8OID && valtype != FLOAT8ARRAYOID)
		elog(ERROR, "ST_Draw: value must be double precision or double precision[]");

	if (valtype == FLOAT8ARRAYOID && PG_ARGISNULL(3))
		return false;

	geom_datum = PG_GETARG_DATUM(2);
	gser = (GSERIALIZED *)PG_DETOAST_DATUM(geom_datum);
	rast_srid = clamp_srid(rt_raster_get_srid(rast));
	geom_srid = clamp_srid(gserialized_get_srid(gser));
	if (geom_srid != rast_srid)
	{
		if ((Pointer)gser != DatumGetPointer(geom_datum))
			pfree(gser);
		elog(ERROR, "ST_Draw: Raster and geometry do not have the same SRID (%d vs %d)", rast_srid, geom_srid);
	}

	num_bands = rt_raster_get_num_bands(rast);
	if (valtype == FLOAT8OID)
	{
		if (num_bands < 1)
		{
			if ((Pointer)gser != DatumGetPointer(geom_datum))
				pfree(gser);
			elog(ERROR, "ST_Draw: Number of band values (1) exceeds raster band count (%u)", num_bands);
		}
		scalar_null = PG_ARGISNULL(3);
		scalar_val = scalar_null ? 0.0 : PG_GETARG_FLOAT8(3);
		vals = &scalar_val;
		nulls = &scalar_null;
		n = 1;
	}
	else
	{
		int nitems;
		Oid etype;
		int16 typlen;
		bool typbyval;
		char typalign;
		Datum *elems = NULL;

		values_datum = PG_GETARG_DATUM(3);
		array = DatumGetArrayTypeP(values_datum);
		if (ARR_NDIM(array) > 1)
		{
			if ((Pointer)gser != DatumGetPointer(geom_datum))
				pfree(gser);
			if ((Pointer)array != DatumGetPointer(values_datum))
				pfree(array);
			elog(ERROR, "ST_Draw: band_values must be a one-dimensional array");
		}

		nitems = ArrayGetNItems(ARR_NDIM(array), ARR_DIMS(array));
		if (nitems == 0)
		{
			if ((Pointer)gser != DatumGetPointer(geom_datum))
				pfree(gser);
			if ((Pointer)array != DatumGetPointer(values_datum))
				pfree(array);
			return false;
		}

		if ((uint32_t)nitems > num_bands)
		{
			if ((Pointer)gser != DatumGetPointer(geom_datum))
				pfree(gser);
			if ((Pointer)array != DatumGetPointer(values_datum))
				pfree(array);
			elog(ERROR,
			     "ST_Draw: Number of band values (%d) exceeds raster band count (%u)",
			     nitems,
			     num_bands);
		}

		etype = ARR_ELEMTYPE(array);
		if (etype != FLOAT8OID)
		{
			if ((Pointer)gser != DatumGetPointer(geom_datum))
				pfree(gser);
			if ((Pointer)array != DatumGetPointer(values_datum))
				pfree(array);
			elog(ERROR, "ST_Draw: band_values must be double precision[]");
		}

		get_typlenbyvalalign(etype, &typlen, &typbyval, &typalign);
		deconstruct_array(array, etype, typlen, typbyval, typalign, &elems, &nulls, &n);
		if ((Pointer)array != DatumGetPointer(values_datum))
			pfree(array);

		if (n <= 0)
		{
			if ((Pointer)gser != DatumGetPointer(geom_datum))
				pfree(gser);
			if (elems)
				pfree(elems);
			if (nulls)
				pfree(nulls);
			return false;
		}

		vals = palloc(sizeof(double) * (size_t)n);
		for (int i = 0; i < n; i++)
			vals[i] = nulls[i] ? 0.0 : DatumGetFloat8(elems[i]);
		pfree(elems);
		heap_vals = true;
	}

	if (gserialized_is_empty(gser))
	{
		if ((Pointer)gser != DatumGetPointer(geom_datum))
			pfree(gser);
		if (heap_vals)
		{
			pfree(vals);
			pfree(nulls);
		}
		return false;
	}

	geom = lwgeom_from_gserialized(gser);
	if ((Pointer)gser != DatumGetPointer(geom_datum))
		pfree(gser);
	if (!geom)
	{
		if (heap_vals)
		{
			pfree(vals);
			pfree(nulls);
		}
		elog(ERROR, "ST_Draw: Could not deserialize geometry");
	}

	if (lwgeom_is_empty(geom))
	{
		lwgeom_free(geom);
		if (heap_vals)
		{
			pfree(vals);
			pfree(nulls);
		}
		return false;
	}

	if (lwgeom_ndims(geom) > 2)
	{
		LWGEOM *geom2d = lwgeom_force_2d(geom);
		lwgeom_free(geom);
		geom = geom2d;
	}

	wkb = lwgeom_to_wkb_varlena(geom, WKB_SFSQL);
	lwgeom_free(geom);
	if (!wkb)
	{
		if (heap_vals)
		{
			pfree(vals);
			pfree(nulls);
		}
		elog(ERROR, "ST_Draw: Could not convert geometry to WKB");
	}

	ok = rt_raster_burn_geom_blend(rast,
				       (const unsigned char *)wkb->data,
				       (uint32_t)(LWSIZE_GET(wkb->size) - LWVARHDRSZ),
				       (uint32_t)n,
				       vals,
				       nulls,
				       keep_nodata,
				       touched,
				       opacity,
				       antialias);

	pfree(wkb);
	if (heap_vals)
	{
		pfree(vals);
		pfree(nulls);
	}

	if (!ok)
		elog(ERROR, "ST_Draw: Could not burn geometry into raster");

	return true;
}

PG_FUNCTION_INFO_V1(RASTER_draw_transfn);
Datum
RASTER_draw_transfn(PG_FUNCTION_ARGS)
{
	MemoryContext aggcontext;
	MemoryContext oldcontext;
	rtpg_draw_agg_state state = NULL;
	bool keep_nodata = false;
	bool touched = false;
	double opacity = 1.0;
	bool antialias = false;
	int nargs = PG_NARGS();

	if (!AggCheckCallContext(fcinfo, &aggcontext))
		elog(ERROR, "RASTER_draw_transfn: Cannot be called in a non-aggregate context");

	if (nargs < 4 || nargs > 8)
		elog(ERROR, "RASTER_draw_transfn: Invalid argument count %d", nargs);

	if (nargs >= 7 && !PG_ARGISNULL(6))
	{
		opacity = PG_GETARG_FLOAT8(6);
		if (!isfinite(opacity) || opacity < 0.0 || opacity > 1.0)
			elog(ERROR, "ST_Draw: opacity must be between 0 and 1");
	}
	if (nargs >= 8 && !PG_ARGISNULL(7))
		antialias = PG_GETARG_BOOL(7);

	if (PG_ARGISNULL(0))
	{
		if (PG_ARGISNULL(1))
			PG_RETURN_NULL();

		/* Keep the backing pgraster and deserialized bands in aggcontext across rows. */
		oldcontext = MemoryContextSwitchTo(aggcontext);
		state = palloc0(sizeof(struct rtpg_draw_agg_state_t));
		state->pgrast = (rt_pgraster *)PG_DETOAST_DATUM_COPY(PG_GETARG_DATUM(1));
		state->rast = rt_raster_deserialize(state->pgrast, FALSE);
		MemoryContextSwitchTo(oldcontext);

		if (!state->rast)
		{
			pfree(state->pgrast);
			pfree(state);
			elog(ERROR, "ST_Draw: Could not deserialize raster");
		}
	}
	else
	{
		state = (rtpg_draw_agg_state)PG_GETARG_POINTER(0);
	}

	if (nargs >= 5 && !PG_ARGISNULL(4))
		keep_nodata = PG_GETARG_BOOL(4);
	if (nargs >= 6 && !PG_ARGISNULL(5))
		touched = PG_GETARG_BOOL(5);

	rtpg_draw_burn(state->rast, fcinfo, keep_nodata, touched, opacity, antialias);

	PG_RETURN_POINTER(state);
}

PG_FUNCTION_INFO_V1(RASTER_draw_finalfn);
Datum
RASTER_draw_finalfn(PG_FUNCTION_ARGS)
{
	rtpg_draw_agg_state state = NULL;
	rt_pgraster *pgrtn = NULL;

	if (!AggCheckCallContext(fcinfo, NULL))
		elog(ERROR, "RASTER_draw_finalfn: Cannot be called in a non-aggregate context");

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	state = (rtpg_draw_agg_state)PG_GETARG_POINTER(0);
	if (!state || !state->rast)
		PG_RETURN_NULL();

	/* Do not destroy state->rast; aggcontext reset owns it across window calls. */
	pgrtn = rt_raster_serialize(state->rast);
	if (!pgrtn)
		PG_RETURN_NULL();

	SET_VARSIZE(pgrtn, pgrtn->size);
	PG_RETURN_POINTER(pgrtn);
}

#undef VALUES_LENGTH
#define VALUES_LENGTH 3

/**
 * Get pixels of value
 */
PG_FUNCTION_INFO_V1(RASTER_pixelOfValue);
Datum
RASTER_pixelOfValue(PG_FUNCTION_ARGS)
{
	FuncCallContext *funcctx;
	TupleDesc tupdesc;

	rt_pixel pixels = NULL;
	rt_pixel pixels2 = NULL;
	uint32_t count = 0;
	int i = 0;
	int n = 0;
	int call_cntr;
	int max_calls;

	if (SRF_IS_FIRSTCALL())
	{
		MemoryContext oldcontext;

		rt_pgraster *pgraster = NULL;
		rt_raster raster = NULL;
		rt_band band = NULL;
		int nband = 1;
		int num_bands = 0;
		double *search = NULL;
		int nsearch = 0;
		double val;
		bool exclude_nodata_value = TRUE;

		ArrayType *array;
		Oid etype;
		Datum *e;
		bool *nulls;
		int16 typlen;
		bool typbyval;
		char typalign;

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
		raster = rt_raster_deserialize(pgraster, FALSE);
		if (!raster)
		{
			PG_FREE_IF_COPY(pgraster, 0);
			MemoryContextSwitchTo(oldcontext);
			elog(ERROR, "RASTER_pixelOfValue: Could not deserialize raster");
			SRF_RETURN_DONE(funcctx);
		}

		/* num_bands */
		num_bands = rt_raster_get_num_bands(raster);
		if (num_bands < 1)
		{
			elog(NOTICE, "Raster provided has no bands");
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}

		/* band index is 1-based */
		if (!PG_ARGISNULL(1))
			nband = PG_GETARG_INT32(1);
		if (nband < 1 || nband > num_bands)
		{
			elog(NOTICE, "Invalid band index (must use 1-based). Returning NULL");
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}

		/* search values */
		array = PG_GETARG_ARRAYTYPE_P(2);
		etype = ARR_ELEMTYPE(array);
		get_typlenbyvalalign(etype, &typlen, &typbyval, &typalign);

		switch (etype)
		{
		case FLOAT4OID:
		case FLOAT8OID:
			break;
		default:
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			MemoryContextSwitchTo(oldcontext);
			elog(ERROR, "RASTER_pixelOfValue: Invalid data type for pixel values");
			SRF_RETURN_DONE(funcctx);
			break;
		}

		deconstruct_array(array, etype, typlen, typbyval, typalign, &e, &nulls, &n);

		search = palloc(sizeof(double) * n);
		for (i = 0, nsearch = 0; i < n; i++)
		{
			if (nulls[i])
				continue;

			switch (etype)
			{
			case FLOAT4OID:
				val = (double)DatumGetFloat4(e[i]);
				break;
			case FLOAT8OID:
				val = (double)DatumGetFloat8(e[i]);
				break;
			}

			search[nsearch] = val;
			POSTGIS_RT_DEBUGF(3, "search[%d] = %f", nsearch, search[nsearch]);
			nsearch++;
		}

		/* not searching for anything */
		if (nsearch < 1)
		{
			elog(NOTICE, "No search values provided. Returning NULL");
			pfree(search);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}
		else if (nsearch < n)
			search = repalloc(search, sizeof(double) * nsearch);

		/* exclude_nodata_value flag */
		if (!PG_ARGISNULL(3))
			exclude_nodata_value = PG_GETARG_BOOL(3);

		/* get band */
		band = rt_raster_get_band(raster, nband - 1);
		if (!band)
		{
			elog(NOTICE, "Could not find band at index %d. Returning NULL", nband);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}

		/* get pixels of values */
		count = rt_band_get_pixel_of_value(band, exclude_nodata_value, search, nsearch, &pixels);
		pfree(search);
		rt_band_destroy(band);
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		if (count == 0)
		{
			/* error */
			elog(NOTICE, "No pixels of search values found for band at index %d", nband);

			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}

		/* Store needed information */
		funcctx->user_fctx = pixels;

		/* total number of tuples to be returned */
		funcctx->max_calls = count;

		/* Build a tuple descriptor for our result type */
		if (get_call_result_type(fcinfo, NULL, &tupdesc) != TYPEFUNC_COMPOSITE)
		{
			ereport(ERROR,
				(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
				 errmsg("function returning record called in context "
					"that cannot accept type record")));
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
	pixels2 = funcctx->user_fctx;

	/* do when there is more left to send */
	if (call_cntr < max_calls)
	{
		Datum values[VALUES_LENGTH];
		bool nulls[VALUES_LENGTH];
		HeapTuple tuple;
		Datum result;

		memset(nulls, FALSE, sizeof(bool) * VALUES_LENGTH);

		/* 0-based to 1-based */
		pixels2[call_cntr].x += 1;
		pixels2[call_cntr].y += 1;

		values[0] = Float8GetDatum(pixels2[call_cntr].value);
		values[1] = Int32GetDatum(pixels2[call_cntr].x);
		values[2] = Int32GetDatum(pixels2[call_cntr].y);

		/* build a tuple */
		tuple = heap_form_tuple(tupdesc, values, nulls);

		/* make the tuple into a datum */
		result = HeapTupleGetDatum(tuple);

		SRF_RETURN_NEXT(funcctx, result);
	}
	else
	{
		pfree(pixels2);
		SRF_RETURN_DONE(funcctx);
	}
}

/**
 * Return nearest value to a point
 */
PG_FUNCTION_INFO_V1(RASTER_nearestValue);
Datum
RASTER_nearestValue(PG_FUNCTION_ARGS)
{
	rt_pgraster *pgraster = NULL;
	rt_raster raster = NULL;
	rt_band band = NULL;
	int bandindex = 1;
	int num_bands = 0;
	GSERIALIZED *geom;
	bool exclude_nodata_value = TRUE;
	LWGEOM *lwgeom;
	LWPOINT *point = NULL;
	POINT2D p;

	double x;
	double y;
	uint32_t count;
	rt_pixel npixels = NULL;
	double value = 0;
	int hasvalue = 0;
	bool isnodata = false;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();
	pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));
	raster = rt_raster_deserialize(pgraster, FALSE);
	if (!raster)
	{
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_nearestValue: Could not deserialize raster");
		PG_RETURN_NULL();
	}

	/* band index is 1-based */
	if (!PG_ARGISNULL(1))
		bandindex = PG_GETARG_INT32(1);
	num_bands = rt_raster_get_num_bands(raster);
	if (bandindex < 1 || bandindex > num_bands)
	{
		elog(NOTICE, "Invalid band index (must use 1-based). Returning NULL");
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		PG_RETURN_NULL();
	}

	/* point */
	geom = PG_GETARG_GSERIALIZED_P(2);
	if (gserialized_get_type(geom) != POINTTYPE)
	{
		elog(NOTICE, "Geometry provided must be a point");
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		PG_FREE_IF_COPY(geom, 2);
		PG_RETURN_NULL();
	}

	/* exclude_nodata_value flag */
	if (!PG_ARGISNULL(3))
		exclude_nodata_value = PG_GETARG_BOOL(3);

	/* SRIDs of raster and geometry must match  */
	if (clamp_srid(gserialized_get_srid(geom)) != clamp_srid(rt_raster_get_srid(raster)))
	{
		elog(NOTICE, "SRIDs of geometry and raster do not match");
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		PG_FREE_IF_COPY(geom, 2);
		PG_RETURN_NULL();
	}

	/* get band */
	band = rt_raster_get_band(raster, bandindex - 1);
	if (!band)
	{
		elog(NOTICE, "Could not find band at index %d. Returning NULL", bandindex);
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		PG_FREE_IF_COPY(geom, 2);
		PG_RETURN_NULL();
	}

	/* process geometry */
	lwgeom = lwgeom_from_gserialized(geom);

	if (lwgeom_is_empty(lwgeom))
	{
		elog(NOTICE, "Geometry provided cannot be empty");
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		PG_FREE_IF_COPY(geom, 2);
		PG_RETURN_NULL();
	}

	/* Get a 2D version of the geometry if necessary */
	if (lwgeom_ndims(lwgeom) > 2)
	{
		LWGEOM *lwgeom2d = lwgeom_force_2d(lwgeom);
		lwgeom_free(lwgeom);
		lwgeom = lwgeom2d;
	}

	point = lwgeom_as_lwpoint(lwgeom);
	getPoint2d_p(point->point, 0, &p);

	if (!rt_raster_geopoint_to_cell(raster, p.x, p.y, &x, &y, NULL))
	{
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 2);
		elog(ERROR, "RASTER_nearestValue: Could not compute pixel coordinates from spatial coordinates");
		PG_RETURN_NULL();
	}

	/* get value at point */
	if ((x >= 0 && x < rt_raster_get_width(raster)) && (y >= 0 && y < rt_raster_get_height(raster)))
	{
		if (!rt_band_get_pixel(band, x, y, &value, &isnodata))
		{
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			lwgeom_free(lwgeom);
			PG_FREE_IF_COPY(geom, 2);
			elog(ERROR, "RASTER_nearestValue: Could not get pixel value for band at index %d", bandindex);
			PG_RETURN_NULL();
		}

		/* value at point, return value */
		if (!exclude_nodata_value || !isnodata)
		{
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			lwgeom_free(lwgeom);
			PG_FREE_IF_COPY(geom, 2);

			PG_RETURN_FLOAT8(value);
		}
	}

	/* get neighborhood */
	count = rt_band_get_nearest_pixel(band, x, y, 0, 0, exclude_nodata_value, &npixels);
	rt_band_destroy(band);
	/* error or no neighbors */
	if (count == 0)
	{
		/* error */
		elog(NOTICE, "No nearest value found for band at index %d", bandindex);

		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 2);
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		PG_RETURN_NULL();
	}

	/* more than one nearest value, see which one is closest */
	if (count > 1)
	{
		LWPOLY *poly = NULL;
		double lastdist = -1;
		double dist;

		for (uint32_t i = 0; i < count; i++)
		{
			/* convex-hull of pixel */
			poly = rt_raster_pixel_as_polygon(raster, npixels[i].x, npixels[i].y);
			if (!poly)
			{
				lwgeom_free(lwgeom);
				PG_FREE_IF_COPY(geom, 2);
				rt_raster_destroy(raster);
				PG_FREE_IF_COPY(pgraster, 0);
				elog(ERROR, "RASTER_nearestValue: Could not get polygon of neighboring pixel");
				PG_RETURN_NULL();
			}

			/* distance between convex-hull and point */
			dist = lwgeom_mindistance2d(lwpoly_as_lwgeom(poly), lwgeom);
			if (lastdist < 0 || dist < lastdist)
			{
				value = npixels[i].value;
				hasvalue = 1;
			}
			lastdist = dist;

			lwpoly_free(poly);
		}
	}
	else
	{
		value = npixels[0].value;
		hasvalue = 1;
	}

	pfree(npixels);
	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 2);
	rt_raster_destroy(raster);
	PG_FREE_IF_COPY(pgraster, 0);

	if (hasvalue)
		PG_RETURN_FLOAT8(value);
	else
		PG_RETURN_NULL();
}

/**
 * Return the neighborhood around a pixel
 */
PG_FUNCTION_INFO_V1(RASTER_neighborhood);
Datum
RASTER_neighborhood(PG_FUNCTION_ARGS)
{
	rt_pgraster *pgraster = NULL;
	rt_raster raster = NULL;
	rt_band band = NULL;
	int bandindex = 1;
	int num_bands = 0;
	int x = 0;
	int y = 0;
	int _x = 0;
	int _y = 0;
	int distance[2] = {0};
	bool exclude_nodata_value = TRUE;
	double pixval;
	bool isnodata = false;

	rt_pixel npixels = NULL;
	uint32_t count;
	bool success;
	double **value2D = NULL;
	bool **nodata2D = NULL;

	int i = 0;
	int j = 0;
	int k = 0;
	Datum *value1D = NULL;
	bool *nodata1D = NULL;
	int dim[2] = {0};
	int lbound[2] = {1, 1};
	ArrayType *mdArray = NULL;

	int16 typlen;
	bool typbyval;
	char typalign;
	size_t values_size;
	size_t nodata_size;

	/* pgraster is null, return nothing */
	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();
	pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));

	raster = rt_raster_deserialize(pgraster, FALSE);
	if (!raster)
	{
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_neighborhood: Could not deserialize raster");
		PG_RETURN_NULL();
	}

	/* band index is 1-based */
	if (!PG_ARGISNULL(1))
		bandindex = PG_GETARG_INT32(1);
	num_bands = rt_raster_get_num_bands(raster);
	if (bandindex < 1 || bandindex > num_bands)
	{
		elog(NOTICE, "Invalid band index (must use 1-based). Returning NULL");
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		PG_RETURN_NULL();
	}

	/* pixel column, 1-based */
	x = PG_GETARG_INT32(2);
	_x = x - 1;

	/* pixel row, 1-based */
	y = PG_GETARG_INT32(3);
	_y = y - 1;

	/* distance X axis */
	distance[0] = PG_GETARG_INT32(4);
	if (distance[0] < 0)
	{
		elog(NOTICE, "Invalid value for distancex (must be >= zero). Returning NULL");
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		PG_RETURN_NULL();
	}

	/* distance Y axis */
	distance[1] = PG_GETARG_INT32(5);
	if (distance[1] < 0)
	{
		elog(NOTICE, "Invalid value for distancey (must be >= zero). Returning NULL");
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		PG_RETURN_NULL();
	}
	rtpg_assert_neighborhood_size("RASTER_neighborhood", distance[0], distance[1]);

	/* exclude_nodata_value flag */
	if (!PG_ARGISNULL(6))
		exclude_nodata_value = PG_GETARG_BOOL(6);

	/* get band */
	band = rt_raster_get_band(raster, bandindex - 1);
	if (!band)
	{
		elog(NOTICE, "Could not find band at index %d. Returning NULL", bandindex);
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		PG_RETURN_NULL();
	}

	/* get neighborhood */
	count = 0;
	npixels = NULL;
	if (distance[0] > 0 || distance[1] > 0)
	{
		count =
		    rt_band_get_nearest_pixel(band, _x, _y, distance[0], distance[1], exclude_nodata_value, &npixels);
		/* error */
	}

	/* get pixel's value */
	if ((_x >= 0 && _x < rt_band_get_width(band)) && (_y >= 0 && _y < rt_band_get_height(band)))
	{
		if (!rt_band_get_pixel(band, _x, _y, &pixval, &isnodata))
		{
			elog(NOTICE, "Could not get the pixel of band at index %d. Returning NULL", bandindex);
			rt_band_destroy(band);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			PG_RETURN_NULL();
		}
	}
	/* outside band extent, set to NODATA */
	else
	{
		/* has NODATA, use NODATA */
		if (rt_band_get_hasnodata_flag(band))
			rt_band_get_nodata(band, &pixval);
		/* no NODATA, use min possible value */
		else
			pixval = rt_band_get_min_value(band);
		isnodata = true;
	}
	POSTGIS_RT_DEBUGF(4, "pixval: %f", pixval);

	/* add pixel to neighborhood */
	count++;
	if (count > 1)
		npixels = (rt_pixel)repalloc(npixels, sizeof(struct rt_pixel_t) * count);
	else
		npixels = (rt_pixel)palloc(sizeof(struct rt_pixel_t));
	if (npixels == NULL)
	{

		rt_band_destroy(band);
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);

		elog(ERROR, "RASTER_neighborhood: Could not reallocate memory for neighborhood");
		PG_RETURN_NULL();
	}
	npixels[count - 1].x = _x;
	npixels[count - 1].y = _y;
	npixels[count - 1].nodata = 1;
	npixels[count - 1].value = pixval;

	/* set NODATA */
	if (!exclude_nodata_value || !isnodata)
	{
		npixels[count - 1].nodata = 0;
	}

	/* free unnecessary stuff */
	rt_band_destroy(band);
	rt_raster_destroy(raster);
	PG_FREE_IF_COPY(pgraster, 0);

	/* convert set of rt_pixel to 2D array */
	/* dim is passed with element 0 being Y-axis and element 1 being X-axis */
	success = rt_pixel_set_to_array(
	    npixels, count, NULL, _x, _y, distance[0], distance[1], &value2D, &nodata2D, &(dim[1]), &(dim[0]));
	pfree(npixels);
	if (!success)
	{
		elog(NOTICE, "Could not create 2D array of neighborhood");
		PG_RETURN_NULL();
	}

	/* 1D arrays for values and nodata from 2D arrays */
	rtpg_pixel_array_sizes(__func__, dim[0], dim[1], &values_size, &nodata_size);
	value1D = palloc(values_size);
	nodata1D = palloc(nodata_size);

	if (!value1D || !nodata1D)
	{

		for (i = 0; i < dim[0]; i++)
		{
			pfree(value2D[i]);
			pfree(nodata2D[i]);
		}
		pfree(value2D);
		pfree(nodata2D);

		elog(ERROR, "RASTER_neighborhood: Could not allocate memory for return 2D array");
		PG_RETURN_NULL();
	}

	/* copy values from 2D arrays to 1D arrays */
	k = 0;
	/* Y-axis */
	for (i = 0; i < dim[0]; i++)
	{
		/* X-axis */
		for (j = 0; j < dim[1]; j++)
		{
			nodata1D[k] = (bool)nodata2D[i][j];
			if (!nodata1D[k])
				value1D[k] = Float8GetDatum(value2D[i][j]);
			else
				value1D[k] = PointerGetDatum(NULL);

			k++;
		}
	}

	/* no more need for 2D arrays */
	for (i = 0; i < dim[0]; i++)
	{
		pfree(value2D[i]);
		pfree(nodata2D[i]);
	}
	pfree(value2D);
	pfree(nodata2D);

	/* info about the type of item in the multi-dimensional array (float8). */
	get_typlenbyvalalign(FLOAT8OID, &typlen, &typbyval, &typalign);

	mdArray = construct_md_array(value1D, nodata1D, 2, dim, lbound, FLOAT8OID, typlen, typbyval, typalign);

	pfree(value1D);
	pfree(nodata1D);

	PG_RETURN_ARRAYTYPE_P(mdArray);
}

/* Add one term to a nonoverlapping expansion using an error-free sum. */
static int
kde_add_term(long double *terms, int count, long double value)
{
	int length = 0;
	for (int i = 0; i < count; i++)
	{
		long double sum = value + terms[i];
		long double part = sum - value;
		long double error = (value - (sum - part)) + (terms[i] - part);
		if (error != 0)
			terms[length++] = error;
		value = sum;
	}
	if (value != 0 || length == 0)
		terms[length++] = value;
	return length;
}

static int
kde_add_product(long double *terms, int count, long double a, long double b)
{
	long double product = a * b;
	count = kde_add_term(terms, count, fmal(a, b, -product));
	return kde_add_term(terms, count, product);
}

static inline int
kde_add_grid_product(long double *terms, int count, int index, long double coefficient)
{
#if FLT_RADIX == 2 && LDBL_MANT_DIG >= DBL_MANT_DIG + 11 && LDBL_MAX_EXP >= DBL_MAX_EXP + 19 && \
    LDBL_MIN_EXP <= DBL_MIN_EXP
	/* A 16-bit index plus half a pixel needs at most 17 significant bits.
	 * With 11 extra bits, split it into an 11-bit low part and a 6-bit
	 * high part. Each product with a binary64 coefficient is exact.
	 * Both parts fit in the same expansion as a product and its residual. */
	const int low_mask = (1 << 10) - 1;
	if (LDBL_MANT_DIG < DBL_MANT_DIG + 17 && index > low_mask)
	{
		count = kde_add_term(terms, count, ((index & low_mask) + 0.5L) * coefficient);
		return kde_add_term(terms, count, (index & ~low_mask) * coefficient);
	}
	return kde_add_term(terms, count, (index + 0.5L) * coefficient);
#else
	return kde_add_product(terms, count, index + 0.5L, coefficient);
#endif
}

static int
kde_axis_difference(long double *terms,
		    int x,
		    int y,
		    double u,
		    double v,
		    double origin,
		    double point,
		    int exponent,
		    bool *need_numeric)
{
	int shift = 0;
	int length;

	/* Leave room for products and sums on platforms where long double
	 * has the same exponent range as double. Pixel indices are 16 bit. */
	if (LDBL_MAX_EXP == DBL_MAX_EXP)
	{
		int largest_exponent;
		frexp(Max(Max(fabs(u), fabs(v)), Max(fabs(origin), fabs(point))), &largest_exponent);
		shift = Min(-exponent, DBL_MAX_EXP - 19 - largest_exponent);
	}
	if (LDBL_MAX_EXP == DBL_MAX_EXP && need_numeric)
	{
		double components[4] = {origin, point, u, v};
		for (int i = 0; i < 4; i++)
			if (components[i] != 0 &&
			    fabsl(scalbnl(components[i], shift)) < scalbnl(1, DBL_MIN_EXP + DBL_MANT_DIG))
				*need_numeric = true;
	}
	terms[0] = scalbnl(origin, shift);
	length = kde_add_term(terms, 1, -scalbnl(point, shift));
	length = kde_add_grid_product(terms, length, x, scalbnl(u, shift));
	length = kde_add_grid_product(terms, length, y, scalbnl(v, shift));
	for (int i = 0; i < length; i++)
	{
		long double term = scalbnl(terms[i], -exponent - shift);
		/* Leave room for the low part of a squared term as well. */
		if (LDBL_MAX_EXP == DBL_MAX_EXP && need_numeric && terms[i] != 0 &&
		    fabsl(term) < scalbnl(1, DBL_MIN_EXP / 2 + DBL_MANT_DIG))
			*need_numeric = true;
		terms[i] = term;
	}
	return length;
}

static long double
kde_axis_value(int x, int y, double u, double v, double origin, double point, int exponent)
{
	long double terms[6], value = 0;
	int count = kde_axis_difference(terms, x, y, u, v, origin, point, exponent, NULL);
	for (int i = 0; i < count; i++)
		value += terms[i];
	return value;
}

/* PostgreSQL Numeric is the exact fallback when a target's long double
 * has no extra exponent range and a double expansion can lose terms. */
static Datum
kde_numeric_scale(Datum value, int exponent)
{
	Datum power = DirectFunctionCall3(
	    numeric_in, CStringGetDatum(exponent < 0 ? "0.5" : "2"), ObjectIdGetDatum(InvalidOid), Int32GetDatum(-1));
	for (int n = abs(exponent); n; n >>= 1)
	{
		if (n & 1)
			value = DirectFunctionCall2(numeric_mul, value, power);
		if (n > 1)
			power = DirectFunctionCall2(numeric_mul, power, power);
	}
	return value;
}

static Datum
kde_numeric_double(double value)
{
	int exponent;
	double fraction = frexp(value, &exponent);
	int64 significand = (int64)scalbn(fraction, DBL_MANT_DIG);
	Datum exact = DirectFunctionCall1(int8_numeric, Int64GetDatum(significand));
	return significand ? kde_numeric_scale(exact, exponent - DBL_MANT_DIG) : exact;
}

static Datum
kde_numeric_axis(int x, int y, double u, double v, double origin, double point)
{
	Datum a = DirectFunctionCall2(numeric_mul, kde_numeric_double(x + 0.5), kde_numeric_double(u));
	Datum b = DirectFunctionCall2(numeric_mul, kde_numeric_double(y + 0.5), kde_numeric_double(v));
	Datum delta = DirectFunctionCall2(numeric_sub, kde_numeric_double(origin), kde_numeric_double(point));
	return DirectFunctionCall2(numeric_add, delta, DirectFunctionCall2(numeric_add, a, b));
}

static Datum
kde_numeric_remainder(const double *gt, const POINT4D *point, int x, int y, Datum h2)
{
	Datum dx = kde_numeric_axis(x, y, gt[1], gt[2], gt[0], point->x);
	Datum dy = kde_numeric_axis(x, y, gt[4], gt[5], gt[3], point->y);
	Datum dx2 = DirectFunctionCall2(numeric_mul, dx, dx);
	Datum dy2 = DirectFunctionCall2(numeric_mul, dy, dy);
	return DirectFunctionCall2(numeric_sub, h2, DirectFunctionCall2(numeric_add, dx2, dy2));
}

static pg_noinline double
kde_numeric_taper(const double *gt, const POINT4D *point, int x, int y, double h, int *taper_exponent)
{
	MemoryContext work =
	    AllocSetContextCreate(CurrentMemoryContext, "Kernel density exact taper", ALLOCSET_SMALL_SIZES);
	MemoryContext previous = MemoryContextSwitchTo(work);
	Datum radius = kde_numeric_double(h);
	Datum h2 = DirectFunctionCall2(numeric_mul, radius, radius);
	Datum remainder = kde_numeric_remainder(gt, point, x, y, h2);
	Datum zero = DirectFunctionCall1(int8_numeric, Int64GetDatum(0));
	double taper = 0;
	if (DatumGetInt32(DirectFunctionCall2(numeric_cmp, remainder, zero)) > 0)
	{
		/* Choose a binary shift before division so the quotient stays
		 * representable. The scientific exponents only set the shift. */
		const char *num = numeric_out_sci(DatumGetNumeric(remainder), 0);
		const char *den = numeric_out_sci(DatumGetNumeric(h2), 0);
		int decimal_exponent = atoi(strchr(num, 'e') + 1) - atoi(strchr(den, 'e') + 1);
		if (decimal_exponent < -150)
			*taper_exponent = (int)(decimal_exponent * 3.321928094887362) + 8;
		if (*taper_exponent)
			h2 = kde_numeric_scale(h2, *taper_exponent);
		taper = DatumGetFloat8(
		    DirectFunctionCall1(numeric_float8, DirectFunctionCall2(numeric_div, remainder, h2)));
	}
	MemoryContextSwitchTo(previous);
	MemoryContextDelete(work);
	return taper;
}

/* Recompute a poorly resolved taper without rounding the two coordinate
 * quotients separately. All products are in units of a power of two near
 * the bandwidth. Keep their roundoff terms through the final subtraction. */
static pg_noinline double
kde_precise_taper(const double *gt,
		  const POINT4D *point,
		  int x,
		  int y,
		  double fraction,
		  int exponent,
		  int *taper_exponent)
{
	long double dx[6], dy[6];
	/* Two terms for radius squared and two per pair of terms on either axis. */
	long double residual[2 + 2 * 6 * 7];
	bool need_numeric = false;
	int nx = kde_axis_difference(dx, x, y, gt[1], gt[2], gt[0], point->x, exponent, &need_numeric);
	int ny = kde_axis_difference(dy, x, y, gt[4], gt[5], gt[3], point->y, exponent, &need_numeric);
	int length;
	long double numerator = 0;

	if (need_numeric)
		return kde_numeric_taper(gt, point, x, y, scalbn(fraction, exponent), taper_exponent);

	/* The largest term dominates each nonoverlapping expansion. */
	if (fabsl(dx[nx - 1]) > 1 || fabsl(dy[ny - 1]) > 1)
		return 0;
	if (FLT_RADIX == 2 && LDBL_MANT_DIG >= 53 && nx == 1 && ny == 1 &&
	    dx[0] * dx[0] + dy[0] * dy[0] == (long double)fraction * fraction)
	{
		/* If these values lie on the 2^-26 lattice, their scaled
		 * magnitudes are at most 2^26. The sum of their squares needs
		 * at most 53 significant bits, so the equality above is exact. */
		long double x_units = dx[0] * 0x1p26L;
		long double y_units = dy[0] * 0x1p26L;
		double radius_units = fraction * 0x1p26;
		/* Convert through double to get candidate integers. Compare
		 * against the full-width values to detect any rounding. */
		if (x_units == (int32_t)(double)x_units && y_units == (int32_t)(double)y_units &&
		    radius_units == (int32_t)radius_units)
			return 0;
	}
	length = kde_add_product(residual, 0, fraction, fraction);
	for (int i = 0; i < nx; i++)
		for (int j = 0; j <= i; j++)
			length = kde_add_product(residual, length, i == j ? -dx[i] : -2 * dx[i], dx[j]);
	for (int i = 0; i < ny; i++)
		for (int j = 0; j <= i; j++)
			length = kde_add_product(residual, length, i == j ? -dy[i] : -2 * dy[i], dy[j]);
	for (int i = 0; i < length; i++)
		numerator += residual[i];
	numerator /= (long double)fraction * fraction;
	/* Squaring a tiny taper can underflow before applying the weight. */
	if (numerator > 0 && numerator < 0x1p-511L)
		return frexpl(numerator, taper_exponent);
	return numerator;
}

/* Split an extended-precision term for the axis-aligned kernel. Retaining
 * the low part prevents cancellation when the row and column terms match. */
typedef struct {
	double high;
	double low;
} kde_squared_term;

typedef union {
	kde_squared_term aligned;
	struct {
		kde_squared_term constant;
		kde_squared_term linear;
	} skewed;
} kde_column;

static kde_squared_term
kde_split_squared_term(long double value)
{
	double high = value;
	return (kde_squared_term){high, value - (long double)high};
}

/* Round the high part to a common binary lattice. Its terms (including
 * the product with the 16-bit row offset) can then cancel exactly in
 * doubles. Keep the smaller parts through the final subtraction. */
static kde_squared_term
kde_split_lattice_term(long double value, double quantum, double inverse_quantum)
{
	double high = (int64)(value * inverse_quantum) * quantum;
	return (kde_squared_term){high, value - high};
}

/* The approximate inverse need not map the grid axes back to exactly
 * (1,0) and (0,1). Allow the resulting error across the full grid. */
static double
kde_grid_error(double a, double b, const double *gt, int width, int height, int axis)
{
	double ax = a * gt[1], bx = b * gt[4];
	double ay = a * gt[2], by = b * gt[5];
	double error_x = fabs(ax + bx - (axis == 0)) + 8 * DBL_EPSILON * (fabs(ax) + fabs(bx));
	double error_y = fabs(ay + by - (axis == 1)) + 8 * DBL_EPSILON * (fabs(ay) + fabs(by));
	return error_x * width + error_y * height;
}

static void
kde_bounds(double a, double b, double extent, double grid_error, int size, int *lower, int *upper)
{
	double center = a + b;
	double margin = extent + grid_error + 8 * DBL_EPSILON * (fabs(a) + fabs(b) + extent);

	/* An overflowing transform cannot clip the disk reliably. Test the
	 * cells along this axis directly, without converting infinities. */
	*lower = 0;
	*upper = size;
	if (isfinite(center) && isfinite(margin))
	{
		*lower = Max(0, Min(size, floor(center - margin)));
		*upper = Max(0, Min(size, ceil(center + margin)));
	}
}

static bool
kde_next_observation(ArrayIterator iterator, int srid, POINT4D *point, double *weight)
{
	Datum item;
	bool isnull;
	while (array_iterate(iterator, &item, &isnull))
	{
		HeapTupleHeader pair;
		Datum geom, val;
		GSERIALIZED *g;
		int point_srid;
		bool has_point;

		CHECK_FOR_INTERRUPTS();
		if (isnull)
			continue;
		pair = DatumGetHeapTupleHeader(item);
		geom = GetAttributeByNum(pair, 1, &isnull);
		if (isnull)
			continue;
		val = GetAttributeByNum(pair, 2, &isnull);
		if (isnull)
			continue;
		g = (GSERIALIZED *)PG_DETOAST_DATUM(geom);
		if (gserialized_get_type(g) != POINTTYPE)
			elog(ERROR, "ST_KernelDensity: expected point geometries");
		has_point = gserialized_peek_first_point(g, point) == LW_SUCCESS;
		point_srid = gserialized_get_srid(g);
		POSTGIS_FREE_IF_COPY_P(g, geom);
		if (!has_point)
			continue;
		if (point_srid != srid)
			elog(ERROR, "ST_KernelDensity: point and raster have different SRIDs");
		*weight = DatumGetFloat8(val);
		if (!isfinite(*weight) || *weight < 0)
			elog(ERROR, "ST_KernelDensity: weights must be finite and nonnegative");
		if (!isfinite(point->x) || !isfinite(point->y))
			elog(ERROR, "ST_KernelDensity: invalid point coordinates");
		if (*weight > 0)
			return true;
	}
	return false;
}

/* Below this density, keep the working sum scaled by 2^64 in the same
 * cell, using its negative sign to distinguish it from an ordinary sum.
 * This leaves room for the smallest contribution that can affect a
 * subnormal result even if repeated INT_MAX times. */
#define KDE_SMALL_DENSITY 0x1p-970
#define KDE_SMALL_SHIFT 64

/* The array length is bounded by INT_MAX. Leave room for accumulated
 * binary64 rounding error before deciding whether the final value fits. */
#define KDE_PEAK_DENSITY (DBL_MAX * (1.0 - 0x1p-20))

static pg_noinline void
kde_add_small_density(double *pixel, double scale, double taper, int exponent)
{
	int scale_exponent, taper_exponent;
	double weight_fraction = frexp(scale, &scale_exponent);
	double taper_fraction = frexp(taper, &taper_exponent);
	*pixel -= scalbn(weight_fraction * taper_fraction * taper_fraction,
			 exponent + scale_exponent + 2 * taper_exponent + KDE_SMALL_SHIFT);
}

/* A fixed-point alternating series for atan(1/base). Integer division
 * truncates each term by less than one unit. The omitted tail is smaller
 * than the first truncated zero term. */
static Datum
kde_fixed_atan(Datum unit, int base, int *error)
{
	Datum zero = DirectFunctionCall1(int8_numeric, Int64GetDatum(0));
	Datum base_squared = DirectFunctionCall1(int8_numeric, Int64GetDatum(base * base));
	Datum power =
	    DirectFunctionCall2(numeric_div_trunc, unit, DirectFunctionCall1(int8_numeric, Int64GetDatum(base)));
	Datum sum = zero;
	for (int i = 1;; i += 2)
	{
		Datum term =
		    DirectFunctionCall2(numeric_div_trunc, power, DirectFunctionCall1(int8_numeric, Int64GetDatum(i)));
		(*error)++;
		if (DatumGetInt32(DirectFunctionCall2(numeric_cmp, term, zero)) == 0)
			return sum;
		sum = DirectFunctionCall2((i & 2) ? numeric_sub : numeric_add, sum, term);
		power = DirectFunctionCall2(numeric_div_trunc, power, base_squared);
		CHECK_FOR_INTERRUPTS();
	}
}

/* Resolve the exceptional case where the known digits of pi cannot decide
 * the comparison. Machin's identity gives integer bounds. The two sides
 * cannot be equal because the numerator and factor are rational. */
static bool
kde_refine_pi_comparison(Datum numerator, Datum factor)
{
	MemoryContext work =
	    AllocSetContextCreate(CurrentMemoryContext, "Kernel density comparison", ALLOCSET_SMALL_SIZES);
	MemoryContext previous = MemoryContextSwitchTo(work);
	bool above;
	for (int bits = 384;; bits *= 2)
	{
		Datum unit = kde_numeric_scale(DirectFunctionCall1(int8_numeric, Int64GetDatum(1)), bits);
		int error_5 = 0, error_239 = 0;
		Datum a = kde_fixed_atan(unit, 5, &error_5);
		Datum b = kde_fixed_atan(unit, 239, &error_239);
		Datum pi = DirectFunctionCall2(
		    numeric_sub,
		    DirectFunctionCall2(numeric_mul, a, DirectFunctionCall1(int8_numeric, Int64GetDatum(16))),
		    DirectFunctionCall2(numeric_mul, b, DirectFunctionCall1(int8_numeric, Int64GetDatum(4))));
		Datum error = DirectFunctionCall1(int8_numeric, Int64GetDatum(16 * error_5 + 4 * error_239));
		Datum lhs = DirectFunctionCall2(numeric_mul, numerator, unit);
		Datum upper = DirectFunctionCall2(numeric_mul, factor, DirectFunctionCall2(numeric_add, pi, error));
		Datum lower = DirectFunctionCall2(numeric_mul, factor, DirectFunctionCall2(numeric_sub, pi, error));
		if (DatumGetInt32(DirectFunctionCall2(numeric_cmp, lhs, upper)) >= 0)
		{
			above = true;
			break;
		}
		if (DatumGetInt32(DirectFunctionCall2(numeric_cmp, lhs, lower)) <= 0)
		{
			above = false;
			break;
		}
		CHECK_FOR_INTERRUPTS();
		MemoryContextReset(work);
	}
	MemoryContextSwitchTo(previous);
	MemoryContextDelete(work);
	return above;
}

static bool
kde_above_pi_multiple(Datum numerator, Datum factor, Datum pi_low, Datum pi_high)
{
	Datum upper = DirectFunctionCall2(numeric_mul, factor, pi_high);
	Datum lower = DirectFunctionCall2(numeric_mul, factor, pi_low);
	return DatumGetInt32(DirectFunctionCall2(numeric_cmp, numerator, upper)) >= 0 ||
	       (DatumGetInt32(DirectFunctionCall2(numeric_cmp, numerator, lower)) > 0 &&
		kde_refine_pi_comparison(numerator, factor));
}

typedef struct {
	double x, y, weight;
	uint16_t xmin, xmax, ymin, ymax;
} kde_obs;

static inline bool
kde_needs_recheck(double value)
{ return value < 0 || value > KDE_PEAK_DENSITY; }

static int
kde_obs_cmp_ymin(const void *a, const void *b)
{
	const kde_obs *oa = a, *ob = b;
	return (oa->ymin > ob->ymin) - (oa->ymin < ob->ymin);
}

static int
kde_obs_ptr_cmp_xmin(const void *a, const void *b)
{
	const kde_obs *const *oa = a, *const *ob = b;
	return ((*oa)->xmin > (*ob)->xmin) - ((*oa)->xmin < (*ob)->xmin);
}

static void
kde_point_bounds(const POINT4D *point,
		 const double *gt,
		 int grid_exponent,
		 const double *inverse,
		 double rx,
		 double ry,
		 double grid_error_x,
		 double grid_error_y,
		 bool have_inverse,
		 int width,
		 int height,
		 int *xmin,
		 int *xmax,
		 int *ymin,
		 int *ymax)
{
	*xmin = 0;
	*xmax = width;
	*ymin = 0;
	*ymax = height;
	if (have_inverse)
	{
		double px = scalbn(point->x - gt[0], -grid_exponent);
		double py = scalbn(point->y - gt[3], -grid_exponent);
		kde_bounds(inverse[1] * px, inverse[2] * py, rx, grid_error_x, width, xmin, xmax);
		kde_bounds(inverse[4] * px, inverse[5] * py, ry, grid_error_y, height, ymin, ymax);
	}
}

/* At either end of float8, sum the exact dyadic numerators before
 * applying the common bandwidth and pi. */
static double
kde_recheck_density(const kde_obs *const *obs,
		    uint32_t nobs,
		    const double *gt,
		    int x,
		    int y,
		    double radius,
		    bool underflow)
{
	MemoryContext work =
	    AllocSetContextCreate(CurrentMemoryContext, "Kernel density exact sum", ALLOCSET_SMALL_SIZES);
	MemoryContext previous = MemoryContextSwitchTo(work);
	MemoryContext scratch = AllocSetContextCreate(work, "Kernel density observation", ALLOCSET_SMALL_SIZES);
	double result;
	Datum h = kde_numeric_double(radius);
	Datum h2 = DirectFunctionCall2(numeric_mul, h, h);
	Datum h4 = DirectFunctionCall2(numeric_mul, h2, h2);
	Datum pi_low = DirectFunctionCall3(
	    numeric_in,
	    CStringGetDatum(
		"3.141592653589793238462643383279502884197169399375105820974944592307816406286208998628034825342117067"),
	    ObjectIdGetDatum(InvalidOid),
	    Int32GetDatum(-1));
	Datum pi_high = DirectFunctionCall3(
	    numeric_in,
	    CStringGetDatum(
		"3.141592653589793238462643383279502884197169399375105820974944592307816406286208998628034825342117068"),
	    ObjectIdGetDatum(InvalidOid),
	    Int32GetDatum(-1));
	Datum h6 = DirectFunctionCall2(numeric_mul, h4, h2);
	Datum zero = DirectFunctionCall1(int8_numeric, Int64GetDatum(0));
	Datum sum = DirectFunctionCall1(int8_numeric, Int64GetDatum(0));

	for (uint32_t i = 0; i < nobs; i++)
	{
		POINT4D point = {0};
		Datum remainder;
		if ((i & 255U) == 0)
			CHECK_FOR_INTERRUPTS();
		point.x = obs[i]->x;
		point.y = obs[i]->y;
		MemoryContextSwitchTo(scratch);
		remainder = kde_numeric_remainder(gt, &point, x, y, h2);
		if (DatumGetInt32(DirectFunctionCall2(numeric_cmp, remainder, zero)) > 0)
		{
			Datum squared = DirectFunctionCall2(numeric_mul, remainder, remainder);
			Datum contribution =
			    DirectFunctionCall2(numeric_mul, squared, kde_numeric_double(obs[i]->weight));
			Datum previous_sum = sum;
			MemoryContextSwitchTo(work);
			sum = DirectFunctionCall2(numeric_add, sum, contribution);
			pfree(DatumGetPointer(previous_sum));
		}
		MemoryContextReset(scratch);
	}
	MemoryContextSwitchTo(work);
	sum = DirectFunctionCall2(numeric_mul, sum, DirectFunctionCall1(int8_numeric, Int64GetDatum(3)));
	if (underflow)
	{
		/* Half the least subnormal is below the range of float8. */
		Datum midpoint = kde_numeric_scale(h6, DBL_MIN_EXP - DBL_MANT_DIG - 1);
		result =
		    kde_above_pi_multiple(sum, midpoint, pi_low, pi_high) ? scalbn(1.0, DBL_MIN_EXP - DBL_MANT_DIG) : 0;
	}
	else
	{
		Datum denominator = DirectFunctionCall2(numeric_mul, h6, pi_low);
		Datum max_density = kde_numeric_double(DBL_MAX);
		Datum max_numerator = DirectFunctionCall2(numeric_mul, max_density, denominator);
		if (DatumGetInt32(DirectFunctionCall2(numeric_cmp, sum, max_numerator)) >= 0)
		{
			/* The midpoint above DBL_MAX rounds to infinity. */
			Datum half_step = kde_numeric_double(scalbn(1.0, DBL_MAX_EXP - DBL_MANT_DIG - 1));
			Datum limit = DirectFunctionCall2(numeric_add, max_density, half_step);
			Datum factor = DirectFunctionCall2(numeric_mul, limit, h6);
			if (kde_above_pi_multiple(sum, factor, pi_low, pi_high))
				elog(ERROR, "ST_KernelDensity: density is out of range");
			result = DBL_MAX;
		}
		else
			result = DatumGetFloat8(
			    DirectFunctionCall1(numeric_float8, DirectFunctionCall2(numeric_div, sum, denominator)));
	}
	MemoryContextSwitchTo(previous);
	MemoryContextDelete(work);
	return result;
}

/* Sweep active observations by row and column so each flagged cell only
 * checks points whose bounding boxes actually cover it, keeping memory flat. */
static void
kde_recheck_pixels(ArrayType *points,
		   int srid,
		   const double *gt,
		   int grid_exponent,
		   const double *inverse,
		   double rx,
		   double ry,
		   double grid_error_x,
		   double grid_error_y,
		   bool have_inverse,
		   int width,
		   int height,
		   double radius,
		   double midpoint,
		   double tolerance,
		   double *pixels)
{
	int first_row = height, last_row = -1;
	uint32_t cap = 64, nobs = 0, nyactive = 0, next_obs = 0;
	kde_obs *obs;
	const kde_obs **y_active, **x_active;
	ArrayIterator iterator;
	POINT4D point;
	double weight;
	bool y_dirty = false;

	for (int y = 0; y < height; y++)
	{
		double *row = pixels + (size_t)y * width;
		CHECK_FOR_INTERRUPTS();
		for (int x = 0; x < width; x++)
		{
			if (row[x] < 0)
			{
				double scaled = -row[x];
				if (fabs(scaled - midpoint) > tolerance)
				{
					row[x] = scalbn(scaled, -KDE_SMALL_SHIFT);
					continue;
				}
			}
			else if (!(row[x] > KDE_PEAK_DENSITY))
				continue;
			if (y < first_row)
				first_row = y;
			last_row = y;
		}
	}
	if (last_row < first_row)
		return;

	obs = palloc(sizeof(*obs) * cap);
	iterator = array_create_iterator(points, 0, NULL);
	while (kde_next_observation(iterator, srid, &point, &weight))
	{
		int xmin, xmax, ymin, ymax;
		kde_point_bounds(&point,
				 gt,
				 grid_exponent,
				 inverse,
				 rx,
				 ry,
				 grid_error_x,
				 grid_error_y,
				 have_inverse,
				 width,
				 height,
				 &xmin,
				 &xmax,
				 &ymin,
				 &ymax);
		if (xmin >= xmax || ymin >= ymax || ymax <= first_row || ymin > last_row)
			continue;
		if (nobs == cap)
		{
			uint32_t max_cap = MaxAllocSize / sizeof(*obs);
			if (cap >= max_cap)
				elog(ERROR, "ST_KernelDensity: too many observations");
			cap = cap <= max_cap / 2U ? cap * 2U : max_cap;
			obs = repalloc(obs, sizeof(*obs) * cap);
		}
		obs[nobs++] =
		    (kde_obs){point.x, point.y, weight, (uint16_t)xmin, (uint16_t)xmax, (uint16_t)ymin, (uint16_t)ymax};
	}
	array_free_iterator(iterator);
	if (nobs > 1U)
		qsort(obs, nobs, sizeof(*obs), kde_obs_cmp_ymin);

	y_active = nobs ? palloc(sizeof(*y_active) * nobs) : NULL;
	x_active = nobs ? palloc(sizeof(*x_active) * nobs) : NULL;
	for (int y = first_row; y <= last_row; y++)
	{
		double *row = pixels + (size_t)y * width;
		uint32_t keep = 0, nxactive = 0, next_y = 0;
		bool has_flagged = false;

		CHECK_FOR_INTERRUPTS();
		for (uint32_t i = 0; i < nyactive; i++)
			if (y_active[i]->ymax > y)
				y_active[keep++] = y_active[i];
		nyactive = keep;
		while (next_obs < nobs && obs[next_obs].ymin <= y)
		{
			if (obs[next_obs].ymax > y)
			{
				y_active[nyactive++] = &obs[next_obs];
				y_dirty = true;
			}
			next_obs++;
		}
		for (int x = 0; x < width && !has_flagged; x++)
			has_flagged = kde_needs_recheck(row[x]);
		if (!has_flagged)
			continue;
		if (y_dirty && nyactive > 1U)
		{
			qsort(y_active, nyactive, sizeof(*y_active), kde_obs_ptr_cmp_xmin);
			y_dirty = false;
		}
		for (int x = 0; x < width; x++)
		{
			uint32_t xkeep = 0;
			if (!kde_needs_recheck(row[x]))
				continue;
			for (uint32_t i = 0; i < nxactive; i++)
				if (x_active[i]->xmax > x)
					x_active[xkeep++] = x_active[i];
			nxactive = xkeep;
			while (next_y < nyactive && y_active[next_y]->xmin <= x)
			{
				if (y_active[next_y]->xmax > x)
					x_active[nxactive++] = y_active[next_y];
				next_y++;
			}
			row[x] = kde_recheck_density(x_active, nxactive, gt, x, y, radius, row[x] < 0);
		}
	}
	if (x_active)
		pfree(x_active);
	if (y_active)
		pfree(y_active);
	pfree(obs);
}

static inline void
kde_add_density(double *pixel,
		bool *finalize,
		double remainder,
		double precision_limit,
		double inverse_h2,
		double scale,
		int scale_exponent,
		const double *gt,
		const POINT4D *point,
		int x,
		int y,
		double radius_fraction,
		int radius_exponent)
{
	double t;
	int taper_exponent = 0;
	if (remainder < -precision_limit)
		return;
	t = remainder > precision_limit
		? remainder * inverse_h2
		: kde_precise_taper(gt, point, x, y, radius_fraction, radius_exponent, &taper_exponent);
	if (t > 0)
	{
		int exponent = scale_exponent + 2 * taper_exponent;
		double contribution = scale * t * t;
		if (exponent != 0)
			contribution = scalbn(contribution, exponent);
		if (contribution < KDE_SMALL_DENSITY && *pixel <= 0)
		{
			kde_add_small_density(pixel, scale, t, exponent);
			*finalize = true;
			return;
		}
		if (*pixel < 0)
			*pixel = scalbn(-*pixel, -KDE_SMALL_SHIFT);
		*pixel += contribution;
		if (*pixel > KDE_PEAK_DENSITY)
			*finalize = true;
	}
}

/* Quartic point kernel proposed by jpk in Trac #2894. */
PG_FUNCTION_INFO_V1(RASTER_kernelDensity);
Datum
RASTER_kernelDensity(PG_FUNCTION_ARGS)
{
	rt_pgraster *header, *result;
	rt_raster ref, output;
	rt_band band;
	double *pixels;
	double gt[6], inverse[6];
	double radius = PG_GETARG_FLOAT8(2);
	double factor, radius_fraction, normalization;
	double rx = 0, ry = 0, grid_error_x = 0, grid_error_y = 0;
	long double h2, kernel_x[2], kernel_y[2];
	kde_column *columns = NULL;
	double inverse_h2;
	int radius_exponent, grid_exponent, width, height, srid;
	bool have_inverse, finalize = false;
	ArrayType *points = PG_GETARG_ARRAYTYPE_P(1);
	ArrayIterator iterator;
	POINT4D point;
	double weight;

	if (!(radius > 0) || !isfinite(radius))
		elog(ERROR, "ST_KernelDensity: bandwidth must be finite and positive");
	radius_fraction = frexp(radius, &radius_exponent);
	normalization = (3.0 / M_PI) / radius_fraction / radius_fraction;
	factor = scalbn(normalization, -2 * radius_exponent);
	h2 = (long double)radius_fraction * radius_fraction;
	inverse_h2 = 1.0L / h2;

	header = (rt_pgraster *)PG_DETOAST_DATUM_SLICE(PG_GETARG_DATUM(0), 0, sizeof(struct rt_raster_serialized_t));
	ref = rt_raster_deserialize(header, TRUE);
	if (!ref)
		elog(ERROR, "ST_KernelDensity: could not read reference grid");
	output = rt_raster_clone(ref, FALSE);
	rt_raster_destroy(ref);
	PG_FREE_IF_COPY(header, 0);
	if (!output)
		elog(ERROR, "ST_KernelDensity: could not copy reference grid");
	width = rt_raster_get_width(output);
	height = rt_raster_get_height(output);
	srid = rt_raster_get_srid(output);
	rt_raster_get_geotransform_matrix(output, gt);
	for (int i = 0; i < 6; i++)
		if (!isfinite(gt[i]))
			elog(ERROR, "ST_KernelDensity: reference grid coefficients must be finite");

	/* Use power-of-two units near the bandwidth to square safely, without
	 * rounding each component divided by the bandwidth. */
	kernel_x[0] = scalbnl(gt[1], -radius_exponent);
	kernel_x[1] = scalbnl(gt[2], -radius_exponent);
	kernel_y[0] = scalbnl(gt[4], -radius_exponent);
	kernel_y[1] = scalbnl(gt[5], -radius_exponent);

	/* Invert the linear part in power-of-two units before forming a
	 * determinant. The inverse only clips the search, so scan the full
	 * grid if it cannot be computed accurately enough. */
	{
		double linear[6] = {0};
		frexp(Max(Max(fabs(gt[1]), fabs(gt[2])), Max(fabs(gt[4]), fabs(gt[5]))), &grid_exponent);
		linear[1] = scalbn(gt[1], -grid_exponent);
		linear[2] = scalbn(gt[2], -grid_exponent);
		linear[4] = scalbn(gt[4], -grid_exponent);
		linear[5] = scalbn(gt[5], -grid_exponent);
		have_inverse = GDALInvGeoTransform(linear, inverse);
		if (have_inverse)
		{
			rx = scalbn(radius_fraction * hypot(inverse[1], inverse[2]), radius_exponent - grid_exponent);
			ry = scalbn(radius_fraction * hypot(inverse[4], inverse[5]), radius_exponent - grid_exponent);
			grid_error_x = kde_grid_error(inverse[1], inverse[2], linear, width, height, 0);
			grid_error_y = kde_grid_error(inverse[4], inverse[5], linear, width, height, 1);
		}
	}

	if (rt_raster_generate_new_band(output, PT_64BF, 0, FALSE, 0, 0) < 0)
		elog(ERROR, "ST_KernelDensity: could not create density band");
	band = rt_raster_get_band(output, 0);
	pixels = rt_band_get_data(band);

	iterator = array_create_iterator(points, 0, NULL);
	while (kde_next_observation(iterator, srid, &point, &weight))
	{
		double scale, precision_limit, polynomial_error = 0;
		long double magnitude, kernel_px, kernel_py, row_norm = 0;
		double quantum = 0, inverse_quantum = 0;
		bool axis_aligned, precompute;
		int xmin = 0, xmax = width, ymin = 0, ymax = height, pivot;
		int scale_exponent = 0;

		kde_point_bounds(&point,
				 gt,
				 grid_exponent,
				 inverse,
				 rx,
				 ry,
				 grid_error_x,
				 grid_error_y,
				 have_inverse,
				 width,
				 height,
				 &xmin,
				 &xmax,
				 &ymin,
				 &ymax);
		if (xmin >= xmax || ymin >= ymax)
			continue;

		kernel_px = scalbnl((long double)point.x - gt[0], -radius_exponent);
		kernel_py = scalbnl((long double)point.y - gt[3], -radius_exponent);
		magnitude = 1 + fabsl(kernel_px) + fabsl(kernel_py) + xmax * (fabsl(kernel_x[0]) + fabsl(kernel_y[0])) +
			    ymax * (fabsl(kernel_x[1]) + fabsl(kernel_y[1]));
		axis_aligned = gt[2] == 0 && gt[4] == 0;
		precompute = magnitude < 0x1p25;
		pivot = (ymin + ymax) / 2;
		if (precompute)
		{
			long double pivot_x = -kernel_px;
			long double pivot_y = -kernel_py;
			long double distance, pivot_distance = 0;
			int polynomial_exponent;
			if (!axis_aligned)
			{
				/* Start from a stable displacement at the middle row. */
				pivot_x = kde_axis_value(xmin, pivot, gt[1], gt[2], gt[0], point.x, radius_exponent);
				pivot_y = kde_axis_value(xmin, pivot, gt[4], gt[5], gt[3], point.y, radius_exponent);
				/* At most 50 bits for an evaluated term, leaving room
				 * to add all three without rounding. */
				frexpl(magnitude * magnitude, &polynomial_exponent);
				quantum = scalbn(1.0, polynomial_exponent - 48);
				inverse_quantum = scalbn(1.0, 48 - polynomial_exponent);
				row_norm = kernel_x[1] * kernel_x[1] + kernel_y[1] * kernel_y[1];
			}

			if (!columns)
				columns = palloc(width * sizeof(*columns));
			for (int x = xmin; x < xmax; x++)
			{
				if (axis_aligned)
				{
					long double dx = (x + 0.5L) * kernel_x[0] + pivot_x;
					columns[x].aligned = kde_split_squared_term(h2 - dx * dx);
				}
				else
				{
					/* With j measured from the pivot row, expand the squared
					 * distance of D + jV. D is the displacement at the pivot
					 * and V is the raster row vector. */
					long double dx = (x - xmin) * kernel_x[0] + pivot_x;
					long double dy = (x - xmin) * kernel_y[0] + pivot_y;
					columns[x].skewed.constant =
					    kde_split_lattice_term(h2 - dx * dx - dy * dy, quantum, inverse_quantum);
					columns[x].skewed.linear = kde_split_lattice_term(
					    -2 * (dx * kernel_x[1] + dy * kernel_y[1]), quantum, inverse_quantum);
					pivot_distance = Max(pivot_distance, fabsl(dx) + fabsl(dy));
				}
			}
			/* Coefficient error grows with the distance from the point
			 * and with cancellation in the affine displacement. */
			distance = 1 + pivot_distance +
				   Max(pivot - ymin, ymax - pivot) * (fabsl(kernel_x[1]) + fabsl(kernel_y[1]));
			polynomial_error = 16 * LDBL_EPSILON * distance * distance;
		}
		/* Recompute when the roundoff in the squared-distance comparison
		 * can cost a significant part of the taper's double precision. */
		precision_limit =
		    scalbnl(LDBL_EPSILON, axis_aligned && LDBL_MANT_DIG > DBL_MANT_DIG ? 45 : 47) * magnitude;
		scale = weight * factor;
		/* The normalization or peak can be out of range while the
		 * weighted contribution is representable. Scale after tapering. */
		if (!isnormal(factor) || !isnormal(scale))
		{
			scale = frexp(weight, &scale_exponent) * normalization;
			scale_exponent -= 2 * radius_exponent;
		}
		if (!precompute)
		{
			/* Before squaring, bound roundoff in the origin difference,
			 * the two products and the two sums. The unit term encloses
			 * the radius fraction and any subnormal scaling error. */
			long double limit = 1 + 8 * LDBL_EPSILON * magnitude;
			for (int y = ymin; y < ymax; y++)
			{
				double *row_pixels = pixels + (size_t)y * width;
				long double row_x = (y + 0.5L) * kernel_x[1] - kernel_px;
				long double row_y = (y + 0.5L) * kernel_y[1] - kernel_py;
				CHECK_FOR_INTERRUPTS();
				for (int x = xmin; x < xmax; x++)
				{
					long double dx = (x + 0.5L) * kernel_x[0] + row_x;
					long double dy = (x + 0.5L) * kernel_y[0] + row_y;
					if ((isfinite(dx) && fabsl(dx) > limit) || (isfinite(dy) && fabsl(dy) > limit))
						continue;
					/* Use the precise taper for cells inside the bound. */
					kde_add_density(&row_pixels[x],
							&finalize,
							0,
							0,
							inverse_h2,
							scale,
							scale_exponent,
							gt,
							&point,
							x,
							y,
							radius_fraction,
							radius_exponent);
				}
			}
			continue;
		}
		for (int y = ymin; y < ymax; y++)
		{
			double *row_pixels = pixels + (size_t)y * width;
			long double row_y = (y + 0.5L) * kernel_y[1] - kernel_py;
			CHECK_FOR_INTERRUPTS();
			if (axis_aligned)
			{
				kde_squared_term row = kde_split_squared_term(row_y * row_y);
				for (int x = xmin; x < xmax; x++)
				{
					double remainder =
					    (columns[x].aligned.high - row.high) + (columns[x].aligned.low - row.low);
					kde_add_density(&row_pixels[x],
							&finalize,
							remainder,
							precision_limit,
							inverse_h2,
							scale,
							scale_exponent,
							gt,
							&point,
							x,
							y,
							radius_fraction,
							radius_exponent);
				}
			}
			else
			{
				long double row_x = (y + 0.5L) * kernel_x[1] - kernel_px;
				double j = y - pivot;
				double polynomial_limit = polynomial_error / (16 * DBL_EPSILON);
				/* Each low term has magnitude at most one lattice unit. */
				double outside_limit = polynomial_error + (2 + fabs(j)) * quantum;
				kde_squared_term row =
				    kde_split_lattice_term(j * j * row_norm, quantum, inverse_quantum);
				for (int x = xmin; x < xmax; x++)
				{
					kde_squared_term c = columns[x].skewed.constant;
					kde_squared_term l = columns[x].skewed.linear;
					double remainder = (c.high - row.high) + j * l.high;
					if (remainder < -outside_limit)
						continue;
					remainder += (c.low - row.low) + j * l.low;
					if (remainder <= polynomial_limit)
					{
						long double dx = (x + 0.5L) * kernel_x[0] + row_x;
						long double dy = (x + 0.5L) * kernel_y[0] + row_y;
						remainder = h2 - dx * dx - dy * dy;
					}
					kde_add_density(&row_pixels[x],
							&finalize,
							remainder,
							precision_limit,
							inverse_h2,
							scale,
							scale_exponent,
							gt,
							&point,
							x,
							y,
							radius_fraction,
							radius_exponent);
				}
			}
		}
	}
	if (finalize)
	{
		double midpoint = scalbn(1.0, DBL_MIN_EXP - DBL_MANT_DIG - 1 + KDE_SMALL_SHIFT);
		int observations = ArrayGetNItems(ARR_NDIM(points), ARR_DIMS(points));
		/* The closest fast taper uses a remainder larger than
		 * 2^45 times its affine rounding scale. Allow 128 such
		 * roundoff units for the taper and its square. Add one
		 * binary64 epsilon per observation for the scaled sum. */
		double tolerance = midpoint * (0x1p-38 + observations * DBL_EPSILON);
		kde_recheck_pixels(points,
				   srid,
				   gt,
				   grid_exponent,
				   inverse,
				   rx,
				   ry,
				   grid_error_x,
				   grid_error_y,
				   have_inverse,
				   width,
				   height,
				   radius,
				   midpoint,
				   tolerance,
				   pixels);
	}
	if (columns)
		pfree(columns);
	array_free_iterator(iterator);
	PG_FREE_IF_COPY(points, 1);
	result = rt_raster_serialize(output);
	rt_band_destroy(band);
	rt_raster_destroy(output);
	if (!result)
		elog(ERROR, "ST_KernelDensity: could not serialize result");
	SET_VARSIZE(result, result->size);
	PG_RETURN_POINTER(result);
}

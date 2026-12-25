/*
 *
 * WKTRaster - Raster Types for PostGIS
 *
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
#include <math.h>
#include <fmgr.h>
#include <miscadmin.h>
#include <catalog/pg_type.h>
#include <utils/array.h>
#include <utils/builtins.h>

#include "../../postgis_config.h"
#include "lwgeom_pg.h"

#include "rtpostgis.h"
#include "rtpg_internal.h"

Datum RASTER_radiometric_normalize(PG_FUNCTION_ARGS);

static void
rtpg_radnorm_cleanup(FunctionCallInfo fcinfo,
		     rt_pgraster *pgrast,
		     rt_pgraster *pgref,
		     rt_raster rast,
		     rt_raster ref,
		     int32_t *bands_arr,
		     uint8_t *seen,
		     ArrayType *pg_bands)
{
	if (seen)
		pfree(seen);
	if (bands_arr)
		pfree(bands_arr);
	if (pg_bands && (Pointer)pg_bands != DatumGetPointer(PG_GETARG_DATUM(3)))
		pfree(pg_bands);
	if (rast)
		rt_raster_destroy_with_bands(rast);
	if (ref)
		rt_raster_destroy_with_bands(ref);
	if (pgrast)
		PG_FREE_IF_COPY(pgrast, 0);
	if (pgref)
		PG_FREE_IF_COPY(pgref, 1);
}

static bool
rtpg_radnorm_gt_finite(const double gt[6])
{
	uint32_t i;

	for (i = 0; i < 6U; i++)
	{
		if (!isfinite(gt[i]))
			return false;
	}
	return true;
}

PG_FUNCTION_INFO_V1(RASTER_radiometric_normalize);
Datum
RASTER_radiometric_normalize(PG_FUNCTION_ARGS)
{
	rt_pgraster *pgrast = NULL;
	rt_pgraster *pgref = NULL;
	rt_raster rast = NULL;
	rt_raster ref = NULL;
	rt_raster out = NULL;
	rt_pgraster *pgrtn = NULL;
	rt_radnorm_method method = RT_RADNORM_LINEAR;
	ArrayType *pg_bands = NULL;
	int32_t *bands_arr = NULL;
	uint8_t *seen = NULL;
	uint32_t nbands = 0U;
	uint16_t rast_nbands;
	uint16_t ref_nbands;
	uint16_t max_band;
	double gt_rast[6];
	double gt_ref[6];
	char *method_str;
	bool method_ok;
	uint32_t i;
	bool ok;

	if (PG_ARGISNULL(0) || PG_ARGISNULL(1) || PG_ARGISNULL(2))
		PG_RETURN_NULL();

	method_str = text_to_cstring(PG_GETARG_TEXT_PP(2));
	method_ok = rt_radnorm_method_from_string(method_str, &method);
	if (!method_ok)
	{
		char *bad = pstrdup(method_str);
		pfree(method_str);
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("ST_RadiometricNormalize: unknown method '%s' "
				"(expected 'linear', 'mean_std', or 'histogram')",
				bad)));
	}
	pfree(method_str);

	pgrast = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));
	pgref = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(1));

	rast = rt_raster_deserialize(pgrast, FALSE);
	if (!rast)
	{
		rtpg_radnorm_cleanup(fcinfo, pgrast, pgref, NULL, NULL, NULL, NULL, NULL);
		ereport(ERROR,
			(errcode(ERRCODE_INTERNAL_ERROR),
			 errmsg("ST_RadiometricNormalize: could not deserialize input raster")));
	}

	ref = rt_raster_deserialize(pgref, FALSE);
	if (!ref)
	{
		rtpg_radnorm_cleanup(fcinfo, pgrast, pgref, rast, NULL, NULL, NULL, NULL);
		ereport(ERROR,
			(errcode(ERRCODE_INTERNAL_ERROR),
			 errmsg("ST_RadiometricNormalize: could not deserialize reference raster")));
	}

	if (rt_raster_get_srid(rast) != rt_raster_get_srid(ref))
	{
		int32_t srid_rast = rt_raster_get_srid(rast);
		int32_t srid_ref = rt_raster_get_srid(ref);
		rtpg_radnorm_cleanup(fcinfo, pgrast, pgref, rast, ref, NULL, NULL, NULL);
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("ST_RadiometricNormalize: raster SRID (%d) does not match reference SRID (%d)",
				srid_rast,
				srid_ref)));
	}

	rt_raster_get_geotransform_matrix(rast, gt_rast);
	rt_raster_get_geotransform_matrix(ref, gt_ref);

	if (!rtpg_radnorm_gt_finite(gt_rast))
	{
		rtpg_radnorm_cleanup(fcinfo, pgrast, pgref, rast, ref, NULL, NULL, NULL);
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("ST_RadiometricNormalize: input raster geotransform must be finite")));
	}

	if (!rt_radnorm_invert_geotransform(gt_ref, NULL))
	{
		rtpg_radnorm_cleanup(fcinfo, pgrast, pgref, rast, ref, NULL, NULL, NULL);
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("ST_RadiometricNormalize: reference raster geotransform is not invertible")));
	}

	rast_nbands = rt_raster_get_num_bands(rast);
	ref_nbands = rt_raster_get_num_bands(ref);
	max_band = (rast_nbands < ref_nbands) ? rast_nbands : ref_nbands;

	if (!PG_ARGISNULL(3))
	{
		Datum *elems = NULL;
		bool *nulls = NULL;
		int nelems = 0;

		pg_bands = PG_GETARG_ARRAYTYPE_P(3);
		deconstruct_array(pg_bands, INT4OID, sizeof(int32), true, TYPALIGN_INT, &elems, &nulls, &nelems);

		if (nelems <= 0)
		{
			if (elems)
				pfree(elems);
			if (nulls)
				pfree(nulls);
			rtpg_radnorm_cleanup(fcinfo, pgrast, pgref, rast, ref, NULL, NULL, pg_bands);
			ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("ST_RadiometricNormalize: bands array must not be empty")));
		}

		nbands = (uint32_t)nelems;
		bands_arr = palloc(sizeof(int32_t) * nbands);
		if (max_band > 0U)
			seen = palloc0(max_band);

		for (i = 0; i < nbands; i++)
		{
			int32_t b;
			if (nulls[i])
			{
				pfree(elems);
				pfree(nulls);
				rtpg_radnorm_cleanup(fcinfo, pgrast, pgref, rast, ref, bands_arr, seen, pg_bands);
				ereport(ERROR,
					(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
					 errmsg("ST_RadiometricNormalize: bands array must not contain NULL elements")));
			}
			b = DatumGetInt32(elems[i]);
			if (b < 1 || b > (int32_t)max_band)
			{
				pfree(elems);
				pfree(nulls);
				rtpg_radnorm_cleanup(fcinfo, pgrast, pgref, rast, ref, bands_arr, seen, pg_bands);
				ereport(ERROR,
					(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
					 errmsg("ST_RadiometricNormalize: band index %d is out of range (1..%u)",
						b,
						max_band)));
			}
			if (seen[b - 1])
			{
				pfree(elems);
				pfree(nulls);
				rtpg_radnorm_cleanup(fcinfo, pgrast, pgref, rast, ref, bands_arr, seen, pg_bands);
				ereport(ERROR,
					(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
					 errmsg("ST_RadiometricNormalize: duplicate band index %d in bands array", b)));
			}
			seen[b - 1] = 1U;
			bands_arr[i] = b;
		}
		pfree(elems);
		pfree(nulls);
		if (seen)
		{
			pfree(seen);
			seen = NULL;
		}
	}

	{
		uint32_t check_count = bands_arr ? nbands : (uint32_t)max_band;
		for (i = 0; i < check_count; i++)
		{
			int32_t b = bands_arr ? bands_arr[i] : (int32_t)(i + 1U);
			rt_band src_band = rt_raster_get_band(rast, b - 1);
			rt_band ref_band = rt_raster_get_band(ref, b - 1);
			rt_pixtype src_pt;
			rt_pixtype ref_pt;

			CHECK_FOR_INTERRUPTS();

			if (!src_band || !ref_band)
			{
				rtpg_radnorm_cleanup(fcinfo, pgrast, pgref, rast, ref, bands_arr, NULL, pg_bands);
				ereport(ERROR,
					(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
					 errmsg("ST_RadiometricNormalize: could not access band %d", b)));
			}
			if (rt_band_is_offline(src_band) || rt_band_is_offline(ref_band))
			{
				rtpg_radnorm_cleanup(fcinfo, pgrast, pgref, rast, ref, bands_arr, NULL, pg_bands);
				ereport(ERROR,
					(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
					 errmsg("ST_RadiometricNormalize: offline (out-db) bands are not supported on band %d",
						b)));
			}
			src_pt = rt_band_get_pixtype(src_band);
			ref_pt = rt_band_get_pixtype(ref_band);
			if (!rt_radnorm_is_supported_pixtype(src_pt) || !rt_radnorm_is_supported_pixtype(ref_pt))
			{
				const char *bad_pt = !rt_radnorm_is_supported_pixtype(src_pt)
							 ? rt_pixtype_name(src_pt)
							 : rt_pixtype_name(ref_pt);
				rtpg_radnorm_cleanup(fcinfo, pgrast, pgref, rast, ref, bands_arr, NULL, pg_bands);
				ereport(ERROR,
					(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
					 errmsg("ST_RadiometricNormalize: unsupported pixel type %s on band %d "
						"(supported: 8BSI, 8BUI, 16BSI, 16BUI, 32BSI, 32BUI, 16BF, 32BF, 64BF)",
						bad_pt,
						b)));
			}
		}
	}

	ok = rt_raster_radiometric_normalize(rast, ref, method, bands_arr, nbands, &out);
	rtpg_radnorm_cleanup(fcinfo, pgrast, pgref, rast, ref, bands_arr, NULL, pg_bands);
	CHECK_FOR_INTERRUPTS();

	if (!ok || !out)
	{
		if (out)
			rt_raster_destroy_with_bands(out);
		ereport(ERROR,
			(errcode(ERRCODE_INTERNAL_ERROR),
			 errmsg("ST_RadiometricNormalize: failed to normalize raster")));
	}

	pgrtn = rt_raster_serialize(out);
	rt_raster_destroy_with_bands(out);
	if (!pgrtn)
		ereport(ERROR,
			(errcode(ERRCODE_INTERNAL_ERROR),
			 errmsg("ST_RadiometricNormalize: failed to serialize output raster")));

	SET_VARSIZE(pgrtn, pgrtn->size);
	PG_RETURN_POINTER(pgrtn);
}

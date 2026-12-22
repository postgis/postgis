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
#include <utils/builtins.h>

#include "../../postgis_config.h"
#include "lwgeom_pg.h"

#include "rtpostgis.h"
#include "rtpg_internal.h"

Datum RASTER_castShadow(PG_FUNCTION_ARGS);
Datum RASTER_skyViewFactor(PG_FUNCTION_ARGS);

static void
rtpg_parse_nband_pixtype(FunctionCallInfo fcinfo,
			 const char *caller,
			 int band_arg,
			 int pt_arg,
			 int32_t *nband_out,
			 rt_pixtype *pixtype_out)
{
	int32_t nband;
	rt_pixtype pixtype = PT_END;

	if (PG_ARGISNULL(band_arg))
	{
		elog(NOTICE, "Band number is NULL. Assuming nband = 1");
		nband = 1;
	}
	else
		nband = PG_GETARG_INT32(band_arg);

	if (nband < 1)
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("%s: Band number must be greater than zero (1-based)", caller)));

	if (!PG_ARGISNULL(pt_arg))
	{
		char *ptname = rtpg_strtoupper(text_to_cstring(PG_GETARG_TEXT_P(pt_arg)));

		pixtype = rt_pixtype_index_from_name(ptname);
		pfree(ptname);
		if (pixtype == PT_END)
			ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("%s: Invalid pixel type", caller)));
	}

	*nband_out = nband;
	*pixtype_out = pixtype;
}

static void
rtpg_check_finite_ge(const char *caller, const char *name, double value, bool strict_gt_zero)
{
	if (strict_gt_zero)
	{
		if (!isfinite(value) || value <= 0.0)
			ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("%s: %s must be finite and greater than zero", caller, name)));
	}
	else if (!isfinite(value) || value < 0.0)
	{
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("%s: %s must be finite and non-negative", caller, name)));
	}
}

static Datum
rtpg_horizon_finish(FunctionCallInfo fcinfo,
		    const char *caller,
		    rt_pgraster *pgraster,
		    rt_raster src_rast,
		    rt_raster out_rast,
		    rt_pixtype pixtype,
		    bool ok,
		    bool nodata_exhausted)
{
	rt_raster_destroy_with_bands(src_rast);
	PG_FREE_IF_COPY(pgraster, 0);
	if (!ok)
	{
		rt_raster_destroy_with_bands(out_rast);
		if (nodata_exhausted)
			ereport(ERROR,
				(errcode(ERRCODE_NUMERIC_VALUE_OUT_OF_RANGE),
				 errmsg("No NODATA value is available in output pixel type %s",
					rt_pixtype_name(pixtype)),
				 errhint("Use a wider output pixel type.")));
		CHECK_FOR_INTERRUPTS();
		elog(ERROR, "%s: Could not process raster band", caller);
	}
	return rtpg_finish_raster(fcinfo, out_rast);
}

PG_FUNCTION_INFO_V1(RASTER_castShadow);
Datum
RASTER_castShadow(PG_FUNCTION_ARGS)
{
	int32_t nband;
	rt_pixtype pixtype;
	double azimuth, altitude, max_bright, scale, penumbra, max_dist_val = 0.0;
	const double *max_dist_ptr = NULL;
	rt_pgraster *pgraster;
	rt_raster src_rast, out_rast;
	rt_band src_band, dst_band;
	Datum early;
	double gt[6];
	bool ok, nodata_exhausted = false;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	rtpg_parse_nband_pixtype(fcinfo, "ST_CastShadow", 1, 2, &nband, &pixtype);

	azimuth = PG_ARGISNULL(3) ? 315.0 : PG_GETARG_FLOAT8(3);
	if (!isfinite(azimuth))
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("ST_CastShadow: azimuth must be finite")));

	altitude = PG_ARGISNULL(4) ? 45.0 : PG_GETARG_FLOAT8(4);
	if (!isfinite(altitude))
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("ST_CastShadow: altitude must be finite")));
	if (altitude < 0.0)
	{
		ereport(NOTICE, (errmsg("Clamping provided altitude value %g to 0", altitude)));
		altitude = 0.0;
	}
	else if (altitude > 90.0)
	{
		ereport(NOTICE, (errmsg("Clamping provided altitude value %g to 90", altitude)));
		altitude = 90.0;
	}

	max_bright = PG_ARGISNULL(5) ? 255.0 : PG_GETARG_FLOAT8(5);
	rtpg_check_finite_ge("ST_CastShadow", "max_bright", max_bright, false);

	scale = PG_ARGISNULL(6) ? 1.0 : PG_GETARG_FLOAT8(6);
	rtpg_check_finite_ge("ST_CastShadow", "scale", scale, true);

	penumbra = PG_ARGISNULL(7) ? 0.0 : PG_GETARG_FLOAT8(7);
	rtpg_check_finite_ge("ST_CastShadow", "penumbra", penumbra, false);

	if (!PG_ARGISNULL(8))
	{
		max_dist_val = PG_GETARG_FLOAT8(8);
		rtpg_check_finite_ge("ST_CastShadow", "max_distance", max_dist_val, true);
		max_dist_ptr = &max_dist_val;
	}

	if (!rtpg_prepare_band_filter(
		fcinfo, "ST_CastShadow", nband, &pixtype, false, &pgraster, &src_rast, &out_rast, &src_band, &dst_band, &early))
		return early;

	rt_raster_get_geotransform_matrix(src_rast, gt);
	ok = rt_band_cast_shadow(src_band,
				 dst_band,
				 gt,
				 azimuth,
				 altitude,
				 max_bright,
				 scale,
				 penumbra,
				 max_dist_ptr,
				 &nodata_exhausted);

	return rtpg_horizon_finish(fcinfo, "ST_CastShadow", pgraster, src_rast, out_rast, pixtype, ok, nodata_exhausted);
}

PG_FUNCTION_INFO_V1(RASTER_skyViewFactor);
Datum
RASTER_skyViewFactor(PG_FUNCTION_ARGS)
{
	int32_t nband, directions;
	rt_pixtype pixtype;
	double scale, max_dist_val = 0.0;
	const double *max_dist_ptr = NULL;
	rt_pgraster *pgraster;
	rt_raster src_rast, out_rast;
	rt_band src_band, dst_band;
	Datum early;
	double gt[6];
	bool ok, nodata_exhausted = false;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	rtpg_parse_nband_pixtype(fcinfo, "ST_SkyViewFactor", 1, 2, &nband, &pixtype);

	directions = PG_ARGISNULL(3) ? 16 : PG_GETARG_INT32(3);
	if (directions < 1)
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("ST_SkyViewFactor: directions must be at least 1")));

	if (!PG_ARGISNULL(4))
	{
		max_dist_val = PG_GETARG_FLOAT8(4);
		rtpg_check_finite_ge("ST_SkyViewFactor", "max_distance", max_dist_val, true);
		max_dist_ptr = &max_dist_val;
	}

	scale = PG_ARGISNULL(5) ? 1.0 : PG_GETARG_FLOAT8(5);
	rtpg_check_finite_ge("ST_SkyViewFactor", "scale", scale, true);

	if (!rtpg_prepare_band_filter(fcinfo,
				      "ST_SkyViewFactor",
				      nband,
				      &pixtype,
				      false,
				      &pgraster,
				      &src_rast,
				      &out_rast,
				      &src_band,
				      &dst_band,
				      &early))
		return early;

	rt_raster_get_geotransform_matrix(src_rast, gt);
	ok = rt_band_sky_view_factor(
	    src_band, dst_band, gt, directions, max_dist_ptr, scale, &nodata_exhausted);

	return rtpg_horizon_finish(
	    fcinfo, "ST_SkyViewFactor", pgraster, src_rast, out_rast, pixtype, ok, nodata_exhausted);
}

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
#include <ctype.h>
#include <fmgr.h>
#include <math.h>
#include <miscadmin.h>
#include <utils/builtins.h>

#include "../../postgis_config.h"
#include "lwgeom_pg.h"

#include "rtpostgis.h"
#include "rtpg_internal.h"

Datum RASTER_slope(PG_FUNCTION_ARGS);
Datum RASTER_aspect(PG_FUNCTION_ARGS);
Datum RASTER_hillShade(PG_FUNCTION_ARGS);
Datum RASTER_tpi(PG_FUNCTION_ARGS);
Datum RASTER_tri(PG_FUNCTION_ARGS);
Datum RASTER_roughness(PG_FUNCTION_ARGS);

static rt_elevation_units
rtpg_parse_elev_units(const char *s, bool allow_percent)
{
	if (!s)
		return RT_ELEV_UNITS_DEGREES;
	while (*s && isspace((unsigned char)*s))
		s++;
	if (allow_percent && pg_strncasecmp(s, "PER", 3) == 0)
		return RT_ELEV_UNITS_PERCENT;
	if (pg_strncasecmp(s, "RAD", 3) == 0)
		return RT_ELEV_UNITS_RADIANS;
	return RT_ELEV_UNITS_DEGREES;
}

static void
rtpg_clamp_notice(double *val, double lo, double hi, const char *name)
{
	if (*val < lo)
	{
		elog(NOTICE, "Clamping provided %s value %g to %g", name, *val, lo);
		*val = lo;
	}
	else if (*val > hi)
	{
		elog(NOTICE, "Clamping provided %s value %g to %g", name, *val, hi);
		*val = hi;
	}
}

static Datum
rtpg_elevation_run(FunctionCallInfo fcinfo,
		   const char *caller,
		   int nband_arg,
		   int pixtype_arg,
		   rt_elevation_params *params)
{
	int32_t nband = 1;
	rt_pixtype pixtype = PT_END;
	rt_pgraster *pgraster;
	rt_raster raster, out_rast;
	rt_band src_band, dst_band;
	Datum early;
	double gt[6];
	bool div_zero = false, nodata_1bb = false;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	if (PG_ARGISNULL(nband_arg))
	{
		elog(NOTICE, "Band number is NULL. Assuming nband = 1");
		nband = 1;
	}
	else
		nband = PG_GETARG_INT32(nband_arg);
	if (nband < 1)
		elog(ERROR, "%s: Band number must be greater than zero (1-based)", caller);

	if (!PG_ARGISNULL(pixtype_arg))
	{
		char *pixtypename = text_to_cstring(PG_GETARG_TEXT_P(pixtype_arg));

		pixtype = rt_pixtype_index_from_name(pixtypename);
		pfree(pixtypename);
		if (pixtype == PT_END)
			elog(ERROR, "%s: Invalid pixel type", caller);
	}

	if (!rtpg_prepare_band_filter(fcinfo,
				      caller,
				      nband,
				      &pixtype,
				      true,
				      &pgraster,
				      &raster,
				      &out_rast,
				      &src_band,
				      &dst_band,
				      &early))
		return early;

	if (params->op == RT_ELEV_HILLSHADE &&
	    rt_raster_get_width(raster) >= 3 && rt_raster_get_height(raster) >= 3)
	{
		if (params->azimuth < 0.0)
			rtpg_clamp_notice(&params->azimuth, 0.0, 360.0, "azimuth");
		else if (params->azimuth >= 360.0)
		{
			elog(NOTICE, "Converting provided azimuth value %g to be between 0 and 360", params->azimuth);
			params->azimuth -= 360.0 * floor(params->azimuth / 360.0);
		}
		rtpg_clamp_notice(&params->altitude, 0.0, 90.0, "altitude");
		rtpg_clamp_notice(&params->max_bright, 0.0, 255.0, "bright");
	}

	rt_raster_get_geotransform_matrix(raster, gt);
	if (!rt_band_elevation(src_band, dst_band, gt, params, &div_zero, &nodata_1bb))
	{
		rt_raster_destroy_with_bands(out_rast);
		rt_raster_destroy_with_bands(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		if (nodata_1bb)
			elog(ERROR, "%s cannot preserve NODATA pixels with pixeltype 1BB; use 2BUI or wider", caller);
		if (div_zero)
			ereport(ERROR, (errcode(ERRCODE_DIVISION_BY_ZERO), errmsg("division by zero")));
		CHECK_FOR_INTERRUPTS();
		elog(ERROR, "%s: Could not compute elevation derivative", caller);
	}

	rt_raster_destroy_with_bands(raster);
	PG_FREE_IF_COPY(pgraster, 0);
	return rtpg_finish_raster(fcinfo, out_rast);
}

PG_FUNCTION_INFO_V1(RASTER_slope);
Datum
RASTER_slope(PG_FUNCTION_ARGS)
{
	rt_elevation_params params = {0};
	char *u = PG_ARGISNULL(3) ? NULL : text_to_cstring(PG_GETARG_TEXT_P(3));

	params.op = RT_ELEV_SLOPE;
	params.units = rtpg_parse_elev_units(u, true);
	if (u)
		pfree(u);
	params.scale = PG_ARGISNULL(4) ? NAN : PG_GETARG_FLOAT8(4);
	params.interpolate_nodata = !PG_ARGISNULL(5) && PG_GETARG_BOOL(5);
	return rtpg_elevation_run(fcinfo, "ST_Slope", 1, 2, &params);
}

PG_FUNCTION_INFO_V1(RASTER_aspect);
Datum
RASTER_aspect(PG_FUNCTION_ARGS)
{
	rt_elevation_params params = {0};
	char *u = PG_ARGISNULL(3) ? NULL : text_to_cstring(PG_GETARG_TEXT_P(3));

	params.op = RT_ELEV_ASPECT;
	params.units = rtpg_parse_elev_units(u, false);
	if (u)
		pfree(u);
	params.interpolate_nodata = !PG_ARGISNULL(4) && PG_GETARG_BOOL(4);
	return rtpg_elevation_run(fcinfo, "ST_Aspect", 1, 2, &params);
}

PG_FUNCTION_INFO_V1(RASTER_hillShade);
Datum
RASTER_hillShade(PG_FUNCTION_ARGS)
{
	rt_elevation_params params = {0};

	params.op = RT_ELEV_HILLSHADE;
	params.azimuth = PG_ARGISNULL(3) ? NAN : PG_GETARG_FLOAT8(3);
	params.altitude = PG_ARGISNULL(4) ? NAN : PG_GETARG_FLOAT8(4);
	params.max_bright = PG_ARGISNULL(5) ? NAN : PG_GETARG_FLOAT8(5);
	params.scale = PG_ARGISNULL(6) ? NAN : PG_GETARG_FLOAT8(6);
	params.interpolate_nodata = !PG_ARGISNULL(7) && PG_GETARG_BOOL(7);
	return rtpg_elevation_run(fcinfo, "ST_HillShade", 1, 2, &params);
}

PG_FUNCTION_INFO_V1(RASTER_tpi);
Datum
RASTER_tpi(PG_FUNCTION_ARGS)
{
	rt_elevation_params params = {0};

	params.op = RT_ELEV_TPI;
	params.interpolate_nodata = !PG_ARGISNULL(3) && PG_GETARG_BOOL(3);
	return rtpg_elevation_run(fcinfo, "ST_TPI", 1, 2, &params);
}

PG_FUNCTION_INFO_V1(RASTER_tri);
Datum
RASTER_tri(PG_FUNCTION_ARGS)
{
	rt_elevation_params params = {0};

	params.op = RT_ELEV_TRI;
	params.interpolate_nodata = !PG_ARGISNULL(3) && PG_GETARG_BOOL(3);
	return rtpg_elevation_run(fcinfo, "ST_TRI", 1, 2, &params);
}

PG_FUNCTION_INFO_V1(RASTER_roughness);
Datum
RASTER_roughness(PG_FUNCTION_ARGS)
{
	rt_elevation_params params = {0};

	params.op = RT_ELEV_ROUGHNESS;
	params.interpolate_nodata = !PG_ARGISNULL(3) && PG_GETARG_BOOL(3);
	return rtpg_elevation_run(fcinfo, "ST_Roughness", 1, 2, &params);
}

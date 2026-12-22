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
Datum RASTER_hillShade_custom(PG_FUNCTION_ARGS);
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
rtpg_hillshade_clamp(rt_raster raster, rt_elevation_params *params)
{
	if (rt_raster_get_width(raster) < 3 || rt_raster_get_height(raster) < 3)
		return;
	if (!params->multidirectional)
	{
		if (params->azimuth < 0.0)
			rtpg_clamp_notice(&params->azimuth, 0.0, 360.0, "azimuth");
		else if (params->azimuth >= 360.0)
		{
			elog(NOTICE, "Converting provided azimuth value %g to be between 0 and 360", params->azimuth);
			params->azimuth -= 360.0 * floor(params->azimuth / 360.0);
		}
	}
	rtpg_clamp_notice(&params->altitude, 0.0, 90.0, "altitude");
	rtpg_clamp_notice(&params->max_bright, 0.0, 255.0, "bright");
}

static Datum
rtpg_elevation_run(FunctionCallInfo fcinfo,
		   const char *caller,
		   int nband_arg,
		   int pixtype_arg,
		   rt_elevation_params *params)
{
	int32_t nband;
	rt_pixtype pixtype;
	rt_pgraster *pgraster;
	rt_raster raster, out_rast;
	rt_band src_band, dst_band;
	Datum early;
	double gt[6];
	bool ok, div_zero = false, nodata_1bb = false;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	rtpg_parse_nband_pixtype(fcinfo, caller, nband_arg, pixtype_arg, true, false, &nband, &pixtype);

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

	if (params->op == RT_ELEV_HILLSHADE)
		rtpg_hillshade_clamp(raster, params);

	rt_raster_get_geotransform_matrix(raster, gt);
	ok = rt_band_elevation(src_band, dst_band, gt, params, &div_zero, &nodata_1bb);
	return rtpg_finish_band_filter(fcinfo,
				       caller,
				       pgraster,
				       raster,
				       out_rast,
				       pixtype,
				       ok,
				       (nodata_1bb ? RTPG_BAND_FAIL_NODATA_1BB : 0U) |
					   (div_zero ? RTPG_BAND_FAIL_DIV_ZERO : 0U),
				       NULL,
				       "Could not compute elevation derivative");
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
	/* Guard with PG_NARGS() so views bound to the deprecated 8-arg _st_hillshade keep working. */
	params.multidirectional = (PG_NARGS() > 8) && !PG_ARGISNULL(8) && PG_GETARG_BOOL(8);
	return rtpg_elevation_run(fcinfo, "ST_HillShade", 1, 2, &params);
}

static bool
rtpg_map_custom_grid(rt_raster raster,
		     rt_raster cextent,
		     double gt[6],
		     int64_t *off_x_out,
		     int64_t *off_y_out,
		     int *step_xx_out,
		     int *step_xy_out,
		     int *step_yx_out,
		     int *step_yy_out,
		     const char **err_msg_out)
{
	const double max_exact_idx = 4503599627370496.0; /* 2^52 */
	double ce_gt[6], wx0, wy0, sx0, sy0, sx1, sy1, sx2, sy2;
	double dx0, dy0, dxx, dxy, dyx, dyy, rx0, ry0, rxx, rxy, ryx, ryy;
	double max_dx, max_dy, wx_far, wy_far, sx_far, sy_far;
	uint16_t dst_w = rt_raster_get_width(cextent);
	uint16_t dst_h = rt_raster_get_height(cextent);
	int64_t off_x, off_y;
	int step_xx, step_xy, step_yx, step_yy;
	bool skewed, x_flip, y_flip;

	rt_raster_get_geotransform_matrix(raster, gt);
	rt_raster_get_geotransform_matrix(cextent, ce_gt);

	skewed = gt[2] != 0.0 || gt[4] != 0.0 || ce_gt[2] != 0.0 || ce_gt[4] != 0.0;
	x_flip = signbit(gt[1]) != signbit(ce_gt[1]);
	y_flip = signbit(gt[5]) != signbit(ce_gt[5]);
	if (skewed && (x_flip || y_flip))
	{
		*err_msg_out = "ST_HillShade: The rasters are not aligned: rasters have different rotation or skew";
		return false;
	}

	wx0 = ce_gt[0] + 0.5 * ce_gt[1] + 0.5 * ce_gt[2];
	wy0 = ce_gt[3] + 0.5 * ce_gt[4] + 0.5 * ce_gt[5];
	if (!rt_raster_geopoint_to_rasterpoint(raster, wx0, wy0, &sx0, &sy0, NULL) ||
	    !rt_raster_geopoint_to_rasterpoint(raster, wx0 + ce_gt[1], wy0 + ce_gt[4], &sx1, &sy1, NULL) ||
	    !rt_raster_geopoint_to_rasterpoint(raster, wx0 + ce_gt[2], wy0 + ce_gt[5], &sx2, &sy2, NULL) ||
	    !isfinite(sx0) || !isfinite(sy0) || !isfinite(sx1) || !isfinite(sy1) || !isfinite(sx2) || !isfinite(sy2))
	{
		*err_msg_out = "ST_HillShade: Could not map custom extent to source raster grid";
		return false;
	}

	dx0 = sx0 - 0.5;
	dy0 = sy0 - 0.5;
	dxx = sx1 - sx0;
	dxy = sy1 - sy0;
	dyx = sx2 - sx0;
	dyy = sy2 - sy0;
	rx0 = round(dx0);
	ry0 = round(dy0);
	rxx = round(dxx);
	rxy = round(dxy);
	ryx = round(dyx);
	ryy = round(dyy);
	if (!isfinite(rx0) || !isfinite(ry0) || !isfinite(rxx) || !isfinite(rxy) || !isfinite(ryx) || !isfinite(ryy) ||
	    fabs(rx0) > max_exact_idx || fabs(ry0) > max_exact_idx || fabs(rxx) > 1.0 || fabs(rxy) > 1.0 ||
	    fabs(ryx) > 1.0 || fabs(ryy) > 1.0 || fabs(dx0 - rx0) > 1e-4 || fabs(dy0 - ry0) > 1e-4 ||
	    fabs(dxx - rxx) > 1e-4 || fabs(dxy - rxy) > 1e-4 || fabs(dyx - ryx) > 1e-4 || fabs(dyy - ryy) > 1e-4)
	{
		*err_msg_out =
		    "ST_HillShade: The rasters are not aligned: custom extent grid steps do not match source raster";
		return false;
	}

	off_x = (int64_t)rx0;
	off_y = (int64_t)ry0;
	step_xx = (int)rxx;
	step_xy = (int)rxy;
	step_yx = (int)ryx;
	step_yy = (int)ryy;
	if ((abs(step_xx) + abs(step_xy) != 1) || (abs(step_yx) + abs(step_yy) != 1) ||
	    (step_xx * step_yy - step_xy * step_yx == 0))
	{
		*err_msg_out =
		    "ST_HillShade: The rasters are not aligned: custom extent grid steps do not match source raster";
		return false;
	}

	max_dx = (double)(dst_w > 0 ? dst_w - 1 : 0);
	max_dy = (double)(dst_h > 0 ? dst_h - 1 : 0);
	if (fabs(dx0 - rx0) + fabs(dxx - rxx) * max_dx + fabs(dyx - ryx) * max_dy > 1e-4 ||
	    fabs(dy0 - ry0) + fabs(dxy - rxy) * max_dx + fabs(dyy - ryy) * max_dy > 1e-4)
	{
		*err_msg_out =
		    "ST_HillShade: The rasters are not aligned: custom extent grid steps do not match source raster";
		return false;
	}

	wx_far = ce_gt[0] + (max_dx + 0.5) * ce_gt[1] + (max_dy + 0.5) * ce_gt[2];
	wy_far = ce_gt[3] + (max_dx + 0.5) * ce_gt[4] + (max_dy + 0.5) * ce_gt[5];
	if (!rt_raster_geopoint_to_rasterpoint(raster, wx_far, wy_far, &sx_far, &sy_far, NULL) || !isfinite(sx_far) ||
	    !isfinite(sy_far) || fabs((sx_far - 0.5) - ((double)off_x + max_dx * step_xx + max_dy * step_yx)) > 1e-4 ||
	    fabs((sy_far - 0.5) - ((double)off_y + max_dx * step_xy + max_dy * step_yy)) > 1e-4)
	{
		*err_msg_out =
		    "ST_HillShade: The rasters are not aligned: custom extent grid steps do not match source raster";
		return false;
	}

	*off_x_out = off_x;
	*off_y_out = off_y;
	*step_xx_out = step_xx;
	*step_xy_out = step_xy;
	*step_yx_out = step_yx;
	*step_yy_out = step_yy;
	return true;
}

PG_FUNCTION_INFO_V1(RASTER_hillShade_custom);
Datum
RASTER_hillShade_custom(PG_FUNCTION_ARGS)
{
	rt_elevation_params params = {0};
	int32_t nband;
	rt_pixtype pixtype;
	rt_pgraster *pgraster, *pgce;
	rt_raster raster, cextent, out_rast;
	rt_band src_band, dst_band;
	char *reason = NULL;
	const char *grid_err = NULL;
	double gt[6], nodataval;
	int64_t off_x, off_y;
	int step_xx, step_xy, step_yx, step_yy;
	int hasnodata = 0, band_idx;
	size_t bytes = 0;
	bool ok, div_zero = false, nodata_1bb = false;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	params.op = RT_ELEV_HILLSHADE;
	params.azimuth = PG_ARGISNULL(4) ? NAN : PG_GETARG_FLOAT8(4);
	params.altitude = PG_ARGISNULL(5) ? NAN : PG_GETARG_FLOAT8(5);
	params.max_bright = PG_ARGISNULL(6) ? NAN : PG_GETARG_FLOAT8(6);
	params.scale = PG_ARGISNULL(7) ? NAN : PG_GETARG_FLOAT8(7);
	params.interpolate_nodata = !PG_ARGISNULL(8) && PG_GETARG_BOOL(8);
	params.multidirectional = !PG_ARGISNULL(9) && PG_GETARG_BOOL(9);

	if (PG_ARGISNULL(2))
		return rtpg_elevation_run(fcinfo, "ST_HillShade", 1, 3, &params);

	rtpg_parse_nband_pixtype(fcinfo, "ST_HillShade", 1, 3, true, false, &nband, &pixtype);

	pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));
	raster = rt_raster_deserialize(pgraster, FALSE);
	if (!raster)
	{
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "ST_HillShade: Could not deserialize raster");
	}
	if (rt_raster_is_empty(raster) || !rt_raster_has_band(raster, nband - 1))
	{
		elog(NOTICE,
		     rt_raster_is_empty(raster)
			 ? "All input rasters are empty. Returning empty raster"
			 : "All input rasters do not have bands at indicated indexes. Returning empty raster");
		rt_raster_destroy_with_bands(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		if (!(out_rast = rt_raster_new(0, 0)))
			elog(ERROR, "ST_HillShade: Could not create empty raster");
		return rtpg_finish_raster(fcinfo, out_rast);
	}

	pgce = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(2));
	cextent = rt_raster_deserialize(pgce, FALSE);
	if (!cextent)
	{
		rt_raster_destroy_with_bands(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		PG_FREE_IF_COPY(pgce, 2);
		elog(ERROR, "ST_HillShade: Could not deserialize custom extent raster");
	}
	if (rt_raster_is_empty(cextent))
	{
		rt_raster_destroy_with_bands(cextent);
		rt_raster_destroy_with_bands(raster);
		PG_FREE_IF_COPY(pgce, 2);
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "ST_HillShade: Custom extent cannot be empty");
	}
	if (!rt_raster_same_alignment(raster, cextent, &reason))
	{
		rt_raster_destroy_with_bands(cextent);
		rt_raster_destroy_with_bands(raster);
		PG_FREE_IF_COPY(pgce, 2);
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "ST_HillShade: The rasters are not aligned: %s", reason ? reason : "alignment mismatch");
	}

	if (!rtpg_map_custom_grid(
		raster, cextent, gt, &off_x, &off_y, &step_xx, &step_xy, &step_yx, &step_yy, &grid_err))
	{
		rt_raster_destroy_with_bands(cextent);
		rt_raster_destroy_with_bands(raster);
		PG_FREE_IF_COPY(pgce, 2);
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "%s", grid_err);
	}

	src_band = rt_raster_get_band(raster, nband - 1);
	if (pixtype == PT_END)
		pixtype = rt_band_get_pixtype(src_band);
	if ((hasnodata = rt_band_get_hasnodata_flag(src_band)))
		rt_band_get_nodata(src_band, &nodataval);
	else
		nodataval = rt_band_get_min_value(src_band);

	if (!rt_band_data_size("ST_HillShade",
			       rt_raster_get_width(cextent),
			       rt_raster_get_height(cextent),
			       rt_pixtype_size_for("ST_HillShade", pixtype),
			       MaxAllocSize,
			       &bytes))
	{
		rt_raster_destroy_with_bands(cextent);
		rt_raster_destroy_with_bands(raster);
		PG_FREE_IF_COPY(pgce, 2);
		PG_FREE_IF_COPY(pgraster, 0);
		PG_RETURN_NULL();
	}

	out_rast = rt_raster_clone(cextent, 0);
	rt_raster_destroy_with_bands(cextent);
	PG_FREE_IF_COPY(pgce, 2);
	if (!out_rast ||
	    (band_idx = rt_raster_generate_new_band(out_rast, pixtype, nodataval, hasnodata, nodataval, 0)) < 0)
	{
		if (out_rast)
			rt_raster_destroy_with_bands(out_rast);
		rt_raster_destroy_with_bands(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "ST_HillShade: Could not allocate output band");
	}
	dst_band = rt_raster_get_band(out_rast, band_idx);

	rtpg_hillshade_clamp(raster, &params);
	ok = rt_band_elevation_extent(
	    src_band, dst_band, gt, off_x, off_y, step_xx, step_xy, step_yx, step_yy, &params, &div_zero, &nodata_1bb);
	return rtpg_finish_band_filter(fcinfo,
				       "ST_HillShade",
				       pgraster,
				       raster,
				       out_rast,
				       pixtype,
				       ok,
				       (nodata_1bb ? RTPG_BAND_FAIL_NODATA_1BB : 0U) |
					   (div_zero ? RTPG_BAND_FAIL_DIV_ZERO : 0U),
				       NULL,
				       "Could not compute elevation derivative");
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

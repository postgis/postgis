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
#include <fmgr.h>
#include <math.h>
#include <utils/builtins.h>

#include "../../postgis_config.h"
#include "lwgeom_pg.h"

#include "rtpostgis.h"
#include "rtpg_internal.h"

Datum RASTER_orthorectify(PG_FUNCTION_ARGS);
Datum RASTER_orthorectify_linear_units(PG_FUNCTION_ARGS);

static void
rtpg_ortho_check_finite(const char *name, double value)
{
	if (!isfinite(value))
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE), errmsg("ST_Orthorectify: %s must be finite", name)));
}

PG_FUNCTION_INFO_V1(RASTER_orthorectify);
Datum
RASTER_orthorectify(PG_FUNCTION_ARGS)
{
	rt_pgraster *pg_src, *pg_dsm;
	rt_raster src, dsm, out;
	GSERIALIZED *gser;
	LWGEOM *lwgeom;
	LWPOINT *lwpt;
	POINT3DZ pt;
	rt_ortho_camera cam;
	int32_t dsm_band;
	bool failed = false;
	char err_msg[256] = {0};

	if (PG_ARGISNULL(0) || PG_ARGISNULL(1) || PG_ARGISNULL(2) || PG_ARGISNULL(3) || PG_ARGISNULL(4) ||
	    PG_ARGISNULL(5))
		PG_RETURN_NULL();

	memset(&cam, 0, sizeof(cam));

	/* Validate and copy camera_pos (POINT Z) into rt_ortho_camera. The caller
	 * retains ownership of detoasted gser; free any copy immediately. */
	gser = PG_GETARG_GSERIALIZED_P(2);
	lwgeom = lwgeom_from_gserialized(gser);
	if (!lwgeom || lwgeom_get_type(lwgeom) != POINTTYPE || !lwgeom_has_z(lwgeom) || lwgeom_is_empty(lwgeom))
	{
		if (lwgeom)
			lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(gser, 2);
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("ST_Orthorectify: camera_pos must be a non-empty 3D POINT Z")));
	}
	lwpt = lwgeom_as_lwpoint(lwgeom);
	getPoint3dz_p(lwpt->point, 0, &pt);
	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(gser, 2);

	cam.cam_x = pt.x;
	cam.cam_y = pt.y;
	cam.cam_z = pt.z;
	rtpg_ortho_check_finite("camera_pos X", cam.cam_x);
	rtpg_ortho_check_finite("camera_pos Y", cam.cam_y);
	rtpg_ortho_check_finite("camera_pos Z", cam.cam_z);

	cam.yaw_deg = PG_GETARG_FLOAT8(3);
	rtpg_ortho_check_finite("yaw", cam.yaw_deg);

	cam.pitch_deg = PG_GETARG_FLOAT8(4);
	rtpg_ortho_check_finite("pitch", cam.pitch_deg);

	cam.focal_px = PG_GETARG_FLOAT8(5);
	if (!isfinite(cam.focal_px) || cam.focal_px <= 0.0)
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("ST_Orthorectify: focal_length must be finite and greater than zero")));

	cam.roll_deg = PG_ARGISNULL(6) ? 0.0 : PG_GETARG_FLOAT8(6);
	rtpg_ortho_check_finite("roll", cam.roll_deg);

	if (PG_ARGISNULL(7))
	{
		cam.max_pixel_size = 0.0;
	}
	else
	{
		cam.max_pixel_size = PG_GETARG_FLOAT8(7);
		if (!isfinite(cam.max_pixel_size) || cam.max_pixel_size <= 0.0)
			ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("ST_Orthorectify: max_pixel_size must be finite and greater than zero")));
	}

	if (PG_ARGISNULL(8))
	{
		cam.out_pixel_size = 0.0;
	}
	else
	{
		cam.out_pixel_size = PG_GETARG_FLOAT8(8);
		if (!isfinite(cam.out_pixel_size) || cam.out_pixel_size <= 0.0)
			ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("ST_Orthorectify: pixel_size must be finite and greater than zero")));
	}

	if (PG_ARGISNULL(9))
	{
		cam.resample = RT_BILINEAR;
	}
	else
	{
		char *alg = text_to_cstring(PG_GETARG_TEXT_PP(9));
		if (pg_strcasecmp(alg, "bilinear") == 0)
			cam.resample = RT_BILINEAR;
		else if (pg_strcasecmp(alg, "nearest") == 0 || pg_strcasecmp(alg, "nearestneighbor") == 0)
			cam.resample = RT_NEAREST;
		else
		{
			pfree(alg);
			ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("ST_Orthorectify: algorithm must be 'bilinear' or 'nearest'")));
		}
		pfree(alg);
	}

	dsm_band = PG_ARGISNULL(10) ? 1 : PG_GETARG_INT32(10);
	if (dsm_band < 1)
		ereport(
		    ERROR,
		    (errcode(ERRCODE_INVALID_PARAMETER_VALUE), errmsg("ST_Orthorectify: dsm_band must be at least 1")));

	cam.check_occlusion = PG_ARGISNULL(11) ? true : PG_GETARG_BOOL(11);
	cam.include_quality_bands = PG_ARGISNULL(12) ? false : PG_GETARG_BOOL(12);
	cam.flip_x = !PG_ARGISNULL(13) && PG_GETARG_BOOL(13);

	pg_src = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));
	src = rt_raster_deserialize(pg_src, FALSE);
	if (!src)
	{
		PG_FREE_IF_COPY(pg_src, 0);
		ereport(ERROR, (errmsg("ST_Orthorectify: Could not deserialize source raster")));
	}

	pg_dsm = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(1));
	dsm = rt_raster_deserialize(pg_dsm, FALSE);
	if (!dsm)
	{
		rt_raster_destroy_with_bands(src);
		PG_FREE_IF_COPY(pg_src, 0);
		PG_FREE_IF_COPY(pg_dsm, 1);
		ereport(ERROR, (errmsg("ST_Orthorectify: Could not deserialize DSM raster")));
	}

	/* rt_raster_orthorectify allocates a fresh output raster (or returns NULL
	 * on failure). Both input rasters and their bands are destroyed before
	 * returning; `out` is handed off to PostgreSQL via rtpg_finish_raster. */
	out = rt_raster_orthorectify(src, dsm, dsm_band - 1, &cam, &failed, err_msg, sizeof(err_msg));

	rt_raster_destroy_with_bands(src);
	rt_raster_destroy_with_bands(dsm);
	PG_FREE_IF_COPY(pg_src, 0);
	PG_FREE_IF_COPY(pg_dsm, 1);

	if (failed || !out)
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("ST_Orthorectify: %s", err_msg[0] ? err_msg : "orthorectification failed")));

	return rtpg_finish_raster(fcinfo, out);
}

/* Return metres per linear horizontal unit for a projected SRID via GDAL/OSR,
 * matching rtpg_isvisible_curvature in rtpg_gdal.c. */
PG_FUNCTION_INFO_V1(RASTER_orthorectify_linear_units);
Datum
RASTER_orthorectify_linear_units(PG_FUNCTION_ARGS)
{
	int32_t srid;
	char *srs_text;
	OGRSpatialReferenceH srs;
	double units = 0.0;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();
	srid = PG_GETARG_INT32(0);
	if (srid <= 0)
		PG_RETURN_NULL();

	srs_text = rtpg_getSR(srid);
	if (!srs_text)
		PG_RETURN_NULL();

	srs = OSRNewSpatialReference(NULL);
	if (srs && OSRSetFromUserInput(srs, srs_text) == OGRERR_NONE && OSRIsProjected(srs))
		units = OSRGetLinearUnits(srs, NULL);
	if (srs)
		OSRDestroySpatialReference(srs);
	pfree(srs_text);

	if (!isfinite(units) || units <= 0.0)
		PG_RETURN_NULL();

	PG_RETURN_FLOAT8(units);
}

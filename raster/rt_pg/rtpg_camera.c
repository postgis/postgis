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
#include <access/htup_details.h>
#include <fmgr.h>
#include <funcapi.h>
#include <miscadmin.h>
#include <utils/array.h>
#include <utils/builtins.h>
#include <utils/lsyscache.h>

#include "../../postgis_config.h"
#include "lwgeom_pg.h"

#include "rtpostgis.h"
#include "rtpg_internal.h"

Datum RASTER_cameraRay(PG_FUNCTION_ARGS);
Datum RASTER_solveCamera(PG_FUNCTION_ARGS);

static void
rtpg_cam_err(const char *caller, const char *msg)
{
	ereport(ERROR, (errcode(ERRCODE_INVALID_PARAMETER_VALUE), errmsg("%s: %s", caller, msg)));
}

static void
rtpg_extract_point(const char *caller,
		   const char *name,
		   const GSERIALIZED *gser,
		   bool need_z,
		   double *x_out,
		   double *y_out,
		   double *z_out,
		   int32_t *srid_out)
{
	POINT4D pt;

	if (gserialized_get_type(gser) != POINTTYPE)
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("%s: %s must be a POINT geometry", caller, name)));
	if (gserialized_is_empty(gser))
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("%s: %s must not be empty", caller, name)));
	if (need_z && !gserialized_has_z(gser))
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("%s: %s must have a Z coordinate", caller, name)));
	if (gserialized_peek_first_point(gser, &pt) == LW_FAILURE)
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("%s: could not read coordinates from %s", caller, name)));
	if (!isfinite(pt.x) || !isfinite(pt.y) || (need_z && !isfinite(pt.z)))
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("%s: %s coordinates must be finite", caller, name)));

	*x_out = pt.x;
	*y_out = pt.y;
	if (z_out)
		*z_out = pt.z;
	if (srid_out)
		*srid_out = gserialized_get_srid(gser);
}

/*
 * Free lwpoint after serialization because geometry_serialize copies the
 * coordinates into a fresh PostgreSQL varlena buffer.
 */
static GSERIALIZED *
rtpg_make_point3dz(int32_t srid, double x, double y, double z)
{
	LWPOINT *pt = lwpoint_make3dz(srid, x, y, z);
	GSERIALIZED *gser = geometry_serialize(lwpoint_as_lwgeom(pt));
	lwpoint_free(pt);
	return gser;
}

static GSERIALIZED *
rtpg_make_empty_point3dz(int32_t srid)
{
	LWPOINT *pt = lwpoint_construct_empty(srid, 1, 0);
	GSERIALIZED *gser = geometry_serialize(lwpoint_as_lwgeom(pt));
	lwpoint_free(pt);
	return gser;
}

PG_FUNCTION_INFO_V1(RASTER_cameraRay);
Datum
RASTER_cameraRay(PG_FUNCTION_ARGS)
{
	rt_pgraster *pgraster;
	rt_raster rast;
	GSERIALIZED *cam_gser, *out_gser;
	rt_camera_pose cam;
	double u, v, hx = 0.0, hy = 0.0, hz = 0.0;
	int32_t width, height, dsm_band, cam_srid, dsm_srid;
	bool hit = false, ok;

	if (PG_ARGISNULL(0) || PG_ARGISNULL(1) || PG_ARGISNULL(2) || PG_ARGISNULL(3) ||
	    PG_ARGISNULL(4) || PG_ARGISNULL(5) || PG_ARGISNULL(6) || PG_ARGISNULL(7) ||
	    PG_ARGISNULL(8))
		PG_RETURN_NULL();

	memset(&cam, 0, sizeof(cam));
	cam_gser = PG_GETARG_GSERIALIZED_P(1);
	rtpg_extract_point("ST_CameraRay", "camera_pos", cam_gser, true, &cam.cam_x, &cam.cam_y, &cam.cam_z, &cam_srid);

	cam.yaw_deg = PG_GETARG_FLOAT8(2);
	cam.pitch_deg = PG_GETARG_FLOAT8(3);
	cam.focal_px = PG_GETARG_FLOAT8(4);
	u = PG_GETARG_FLOAT8(5);
	v = PG_GETARG_FLOAT8(6);
	width = PG_GETARG_INT32(7);
	height = PG_GETARG_INT32(8);
	cam.roll_deg = PG_ARGISNULL(9) ? 0.0 : PG_GETARG_FLOAT8(9);
	cam.k1 = PG_ARGISNULL(10) ? 0.0 : PG_GETARG_FLOAT8(10);
	dsm_band = PG_ARGISNULL(11) ? 1 : PG_GETARG_INT32(11);

	if (!isfinite(cam.yaw_deg) || !isfinite(cam.pitch_deg) || !isfinite(cam.roll_deg) ||
	    !isfinite(cam.k1) || !isfinite(u) || !isfinite(v))
		rtpg_cam_err("ST_CameraRay", "camera angles, k1, and pixel coordinates must be finite");
	if (!isfinite(cam.focal_px) || cam.focal_px <= 0.0)
		rtpg_cam_err("ST_CameraRay", "focal_length must be finite and greater than zero");
	if (width <= 0 || height <= 0)
		rtpg_cam_err("ST_CameraRay", "width and height must be positive");
	if (dsm_band < 1)
		rtpg_cam_err("ST_CameraRay", "dsm_band must be at least 1");

	pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));
	rast = rt_raster_deserialize(pgraster, FALSE);
	if (!rast)
	{
		PG_FREE_IF_COPY(pgraster, 0);
		ereport(ERROR,
			(errcode(ERRCODE_INTERNAL_ERROR),
			 errmsg("ST_CameraRay: could not deserialize DSM raster")));
	}

	/*
	 * rt_raster_deserialize(pgraster, FALSE) allocates both the rt_raster
	 * header and its rt_band descriptors/storage. Release via
	 * rt_raster_destroy_with_bands on every exit path (not rt_raster_destroy)
	 * so bands do not leak across rows in set-returning queries.
	 */
	dsm_srid = rt_raster_get_srid(rast);
	if (dsm_srid != SRID_UNKNOWN && cam_srid != SRID_UNKNOWN && dsm_srid != cam_srid)
	{
		rt_raster_destroy_with_bands(rast);
		PG_FREE_IF_COPY(pgraster, 0);
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("ST_CameraRay: raster and camera_pos SRIDs must match (%d vs %d)", dsm_srid, cam_srid)));
	}

	ok = rt_camera_ray(
	    rast, dsm_band - 1, &cam, u, v, (uint32_t)width, (uint32_t)height, &hit, &hx, &hy, &hz);

	rt_raster_destroy_with_bands(rast);
	PG_FREE_IF_COPY(pgraster, 0);

	if (!ok)
		ereport(ERROR,
			(errcode(ERRCODE_INTERNAL_ERROR),
			 errmsg("ST_CameraRay: failed to trace camera ray against DSM")));

	out_gser = hit ? rtpg_make_point3dz(dsm_srid, hx, hy, hz) : rtpg_make_empty_point3dz(dsm_srid);
	PG_RETURN_POINTER(out_gser);
}

PG_FUNCTION_INFO_V1(RASTER_solveCamera);
Datum
RASTER_solveCamera(PG_FUNCTION_ARGS)
{
	FuncCallContext *funcctx;

	if (SRF_IS_FIRSTCALL())
	{
		MemoryContext oldcontext;
		ArrayType *img_arr, *wld_arr;
		Oid etype;
		int16 typlen;
		bool typbyval;
		char typalign;
		Datum *img_elems = NULL, *wld_elems = NULL;
		bool *img_nulls = NULL, *wld_nulls = NULL;
		int nimg = 0, nwld = 0, i;
		int32_t width, height, out_srid = SRID_UNKNOWN;
		bool has_initial_pos = false, has_initial_yaw = false;
		bool has_initial_pitch = false, has_initial_focal = false;
		bool solve_focal, solve_distortion, ok;
		rt_camera_pose initial, solved;
		rt_camera_gcp *gcps = NULL;
		TupleDesc tupdesc;
		Datum values[7];
		bool nulls[7];
		HeapTuple tuple;

		if (PG_ARGISNULL(0) || PG_ARGISNULL(1) || PG_ARGISNULL(2) || PG_ARGISNULL(3))
			rtpg_cam_err("ST_SolveCamera", "image_pts, world_pts, width, and height must not be NULL");

		img_arr = PG_GETARG_ARRAYTYPE_P(0);
		wld_arr = PG_GETARG_ARRAYTYPE_P(1);
		width = PG_GETARG_INT32(2);
		height = PG_GETARG_INT32(3);
		if (width <= 0 || height <= 0)
			rtpg_cam_err("ST_SolveCamera", "width and height must be positive");

		etype = ARR_ELEMTYPE(img_arr);
		get_typlenbyvalalign(etype, &typlen, &typbyval, &typalign);
		deconstruct_array(img_arr, etype, typlen, typbyval, typalign, &img_elems, &img_nulls, &nimg);

		etype = ARR_ELEMTYPE(wld_arr);
		get_typlenbyvalalign(etype, &typlen, &typbyval, &typalign);
		deconstruct_array(wld_arr, etype, typlen, typbyval, typalign, &wld_elems, &wld_nulls, &nwld);

		if (nimg != nwld)
			ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("ST_SolveCamera: image_pts and world_pts must have the same length (%d vs %d)",
					nimg,
					nwld)));
		if (nimg < 4)
			ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("ST_SolveCamera: at least 4 GCP pairs are required (got %d)", nimg)));

		memset(&initial, 0, sizeof(initial));
		if (!PG_ARGISNULL(4))
		{
			GSERIALIZED *pos_gser = PG_GETARG_GSERIALIZED_P(4);
			int32_t pos_srid = SRID_UNKNOWN;
			rtpg_extract_point("ST_SolveCamera",
					   "initial_pos",
					   pos_gser,
					   true,
					   &initial.cam_x,
					   &initial.cam_y,
					   &initial.cam_z,
					   &pos_srid);
			out_srid = pos_srid;
			has_initial_pos = true;
		}
		if (!PG_ARGISNULL(5))
		{
			initial.yaw_deg = PG_GETARG_FLOAT8(5);
			has_initial_yaw = true;
		}
		if (!PG_ARGISNULL(6))
		{
			initial.pitch_deg = PG_GETARG_FLOAT8(6);
			has_initial_pitch = true;
		}
		initial.roll_deg = PG_ARGISNULL(7) ? 0.0 : PG_GETARG_FLOAT8(7);
		if (!PG_ARGISNULL(8))
		{
			initial.focal_px = PG_GETARG_FLOAT8(8);
			has_initial_focal = true;
		}
		initial.k1 = PG_ARGISNULL(9) ? 0.0 : PG_GETARG_FLOAT8(9);
		solve_focal = PG_ARGISNULL(10) ? false : PG_GETARG_BOOL(10);
		solve_distortion = PG_ARGISNULL(11) ? false : PG_GETARG_BOOL(11);

		/* Copy GCPs into a contiguous rt_core array; world_pts and optional
		 * initial_pos must share a single SRID so world coordinates live in
		 * one metric frame before centroid shifting and pose solving. */
		if ((size_t)nimg > MaxAllocSize / sizeof(rt_camera_gcp))
			ereport(ERROR,
				(errcode(ERRCODE_OUT_OF_MEMORY),
				 errmsg("ST_SolveCamera: GCP buffer exceeds PostgreSQL maximum allocation size")));
		gcps = palloc(sizeof(rt_camera_gcp) * (size_t)nimg);
		for (i = 0; i < nimg; i++)
		{
			GSERIALIZED *igser, *wgser;
			int32_t wsrid = SRID_UNKNOWN;

			if ((i & 1023) == 0)
				CHECK_FOR_INTERRUPTS();

			if (img_nulls[i] || wld_nulls[i])
				rtpg_cam_err("ST_SolveCamera", "GCP array elements must not be NULL");

			igser = (GSERIALIZED *)PG_DETOAST_DATUM(img_elems[i]);
			wgser = (GSERIALIZED *)PG_DETOAST_DATUM(wld_elems[i]);
			rtpg_extract_point("ST_SolveCamera", "image_pts", igser, false, &gcps[i].u, &gcps[i].v, NULL, NULL);
			rtpg_extract_point("ST_SolveCamera",
					   "world_pts",
					   wgser,
					   true,
					   &gcps[i].x,
					   &gcps[i].y,
					   &gcps[i].z,
					   &wsrid);
			if (i == 0 && !has_initial_pos)
				out_srid = wsrid;
			else if (wsrid != out_srid)
				ereport(ERROR,
					(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
					 errmsg("ST_SolveCamera: mixed SRIDs in world_pts/initial_pos (%d vs %d)",
						out_srid,
						wsrid)));
		}

		memset(&solved, 0, sizeof(solved));
		ok = rt_solve_camera(gcps,
				     (size_t)nimg,
				     (uint32_t)width,
				     (uint32_t)height,
				     has_initial_pos,
				     has_initial_yaw,
				     has_initial_pitch,
				     has_initial_focal,
				     solve_focal,
				     solve_distortion,
				     &initial,
				     &solved);
		pfree(gcps);

		if (!ok)
			rtpg_cam_err("ST_SolveCamera", "failed to solve camera pose");

		funcctx = SRF_FIRSTCALL_INIT();
		oldcontext = MemoryContextSwitchTo(funcctx->multi_call_memory_ctx);

		if (get_call_result_type(fcinfo, NULL, &tupdesc) != TYPEFUNC_COMPOSITE)
			ereport(ERROR,
				(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
				 errmsg("ST_SolveCamera: function returning record called in context that cannot accept type record")));

		tupdesc = BlessTupleDesc(tupdesc);
		memset(nulls, 0, sizeof(nulls));
		values[0] = PointerGetDatum(rtpg_make_point3dz(out_srid, solved.cam_x, solved.cam_y, solved.cam_z));
		values[1] = Float8GetDatum(solved.yaw_deg);
		values[2] = Float8GetDatum(solved.pitch_deg);
		values[3] = Float8GetDatum(solved.roll_deg);
		values[4] = Float8GetDatum(solved.focal_px);
		values[5] = Float8GetDatum(solved.k1);
		values[6] = Float8GetDatum(solved.rms_px);

		tuple = heap_form_tuple(tupdesc, values, nulls);
		funcctx->user_fctx = (void *)HeapTupleGetDatum(tuple);
		funcctx->max_calls = 1;

		MemoryContextSwitchTo(oldcontext);
	}

	funcctx = SRF_PERCALL_SETUP();
	if (funcctx->call_cntr < funcctx->max_calls)
		SRF_RETURN_NEXT(funcctx, (Datum)funcctx->user_fctx);
	else
		SRF_RETURN_DONE(funcctx);
}

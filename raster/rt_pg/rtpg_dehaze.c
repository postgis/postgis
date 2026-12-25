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

#include <math.h>
#include <postgres.h>
#include <fmgr.h>
#include <miscadmin.h>
#include <utils/builtins.h>

#include "../../postgis_config.h"
#include "lwgeom_pg.h"

#include "rtpostgis.h"
#include "rtpg_internal.h"

Datum RASTER_dehaze(PG_FUNCTION_ARGS);

static bool
rtpg_dehaze_grids_match(rt_raster a, rt_raster b)
{
	double gt_a[6];
	double gt_b[6];
	int i;

	if (rt_raster_get_width(a) != rt_raster_get_width(b) ||
	    rt_raster_get_height(a) != rt_raster_get_height(b) ||
	    rt_raster_get_srid(a) != rt_raster_get_srid(b))
		return false;

	rt_raster_get_geotransform_matrix(a, gt_a);
	rt_raster_get_geotransform_matrix(b, gt_b);
	for (i = 0; i < 6; i++)
	{
		if (!isfinite(gt_a[i]) || !isfinite(gt_b[i]) || gt_a[i] != gt_b[i])
			return false;
	}
	return true;
}

static void
rtpg_dehaze_cleanup(rt_raster src_rast,
		    rt_pgraster *pgraster,
		    rt_raster range_rast,
		    rt_pgraster *pgrange,
		    FunctionCallInfo fcinfo)
{
	if (src_rast)
		rt_raster_destroy_with_bands(src_rast);
	if (pgraster)
		PG_FREE_IF_COPY(pgraster, 0);
	if (range_rast)
		rt_raster_destroy_with_bands(range_rast);
	if (pgrange)
		PG_FREE_IF_COPY(pgrange, 4);
}

/*
 * PostgreSQL entry point for ST_Dehaze(rast, strength, min_transmission,
 * radius, range_rast, range_band). Because the SQL signature is
 * CALLED ON NULL INPUT so range_rast/range_band may be omitted or NULL,
 * preserve explicit NULL propagation for the first four arguments.
 * Mirrors rt_raster_dehaze() validation to raise specific SQLSTATE error
 * codes and release all deserialized rasters and detoasted buffers before
 * calling elog/ereport.
 */
PG_FUNCTION_INFO_V1(RASTER_dehaze);
Datum
RASTER_dehaze(PG_FUNCTION_ARGS)
{
	rt_pgraster *pgraster = NULL;
	rt_raster src_rast = NULL;
	rt_pgraster *pgrange = NULL;
	rt_raster range_rast = NULL;
	rt_raster out_rast;
	rt_pgraster *pgrtn;
	double strength;
	double min_transmission;
	int32_t radius;
	int32_t range_band_idx = 0;
	uint16_t nbands;
	rt_pixtype pixtype;
	uint16_t c;

	if (PG_ARGISNULL(0) || PG_ARGISNULL(1) || PG_ARGISNULL(2) || PG_ARGISNULL(3))
		PG_RETURN_NULL();

	strength = PG_GETARG_FLOAT8(1);
	if (!isfinite(strength) || strength < 0.0 || strength > 1.0)
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("ST_Dehaze: strength must be finite and between 0.0 and 1.0")));

	min_transmission = PG_GETARG_FLOAT8(2);
	if (!isfinite(min_transmission) || min_transmission < 1e-6 || min_transmission > 1.0)
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("ST_Dehaze: min_transmission must be finite and in [1e-6, 1.0]")));

	radius = PG_GETARG_INT32(3);
	if (radius < 0)
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE), errmsg("ST_Dehaze: radius must be non-negative")));

	pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));
	src_rast = rt_raster_deserialize(pgraster, FALSE);
	if (!src_rast)
	{
		rtpg_dehaze_cleanup(NULL, pgraster, NULL, NULL, fcinfo);
		elog(ERROR, "ST_Dehaze: Could not deserialize raster");
	}

	nbands = rt_raster_get_num_bands(src_rast);
	if (nbands != 3 && nbands != 4)
	{
		rtpg_dehaze_cleanup(src_rast, pgraster, NULL, NULL, fcinfo);
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("ST_Dehaze: Raster must have 3 (RGB) or 4 (RGBA) bands")));
	}

	pixtype = PT_END;
	for (c = 0; c < 3; c++)
	{
		rt_band band = rt_raster_get_band(src_rast, c);
		rt_pixtype bpt;

		if (!band)
		{
			rtpg_dehaze_cleanup(src_rast, pgraster, NULL, NULL, fcinfo);
			ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("ST_Dehaze: Missing RGB band %u", c + 1)));
		}
		if (rt_band_is_offline(band))
		{
			rtpg_dehaze_cleanup(src_rast, pgraster, NULL, NULL, fcinfo);
			ereport(ERROR,
				(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
				 errmsg("ST_Dehaze: Offline (out-db) RGB bands are not supported")));
		}
		bpt = rt_band_get_pixtype(band);
		if (bpt != PT_8BUI && bpt != PT_16BUI && bpt != PT_32BF && bpt != PT_64BF)
		{
			rtpg_dehaze_cleanup(src_rast, pgraster, NULL, NULL, fcinfo);
			ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("ST_Dehaze: Only 8BUI, 16BUI, 32BF, and 64BF RGB bands are supported")));
		}
		if (c == 0)
			pixtype = bpt;
		else if (bpt != pixtype)
		{
			rtpg_dehaze_cleanup(src_rast, pgraster, NULL, NULL, fcinfo);
			ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("ST_Dehaze: RGB bands must share the same pixel type")));
		}
	}

	if (!PG_ARGISNULL(4))
	{
		uint16_t r_nbands;
		rt_band r_band;

		pgrange = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(4));
		range_rast = rt_raster_deserialize(pgrange, FALSE);
		if (!range_rast)
		{
			rtpg_dehaze_cleanup(src_rast, pgraster, NULL, pgrange, fcinfo);
			elog(ERROR, "ST_Dehaze: Could not deserialize range raster");
		}

		r_nbands = rt_raster_get_num_bands(range_rast);
		if (r_nbands == 0)
		{
			rtpg_dehaze_cleanup(src_rast, pgraster, range_rast, pgrange, fcinfo);
			ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("ST_Dehaze: range_rast must have at least one band")));
		}

		if (PG_ARGISNULL(5))
		{
			if (r_nbands != 1)
			{
				rtpg_dehaze_cleanup(src_rast, pgraster, range_rast, pgrange, fcinfo);
				ereport(ERROR,
					(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
					 errmsg("ST_Dehaze: range_band must be specified when range_rast has multiple bands")));
			}
			range_band_idx = 0;
		}
		else
		{
			int32_t req_band = PG_GETARG_INT32(5);

			if (req_band < 1 || req_band > (int32_t)r_nbands)
			{
				rtpg_dehaze_cleanup(src_rast, pgraster, range_rast, pgrange, fcinfo);
				ereport(ERROR,
					(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
					 errmsg("ST_Dehaze: range_band %d is out of range [1, %u]", req_band, r_nbands)));
			}
			range_band_idx = req_band - 1;
		}

		if (!rtpg_dehaze_grids_match(src_rast, range_rast))
		{
			rtpg_dehaze_cleanup(src_rast, pgraster, range_rast, pgrange, fcinfo);
			ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("ST_Dehaze: range_rast must match rast grid (dimensions, SRID, origin, and affine transform)")));
		}

		r_band = rt_raster_get_band(range_rast, (uint16_t)range_band_idx);
		if (!r_band)
		{
			rtpg_dehaze_cleanup(src_rast, pgraster, range_rast, pgrange, fcinfo);
			ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("ST_Dehaze: Missing range band %d", range_band_idx + 1)));
		}
		if (rt_band_is_offline(r_band))
		{
			rtpg_dehaze_cleanup(src_rast, pgraster, range_rast, pgrange, fcinfo);
			ereport(ERROR,
				(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
				 errmsg("ST_Dehaze: Offline (out-db) range band is not supported")));
		}
	}

	out_rast = rt_raster_dehaze(src_rast, strength, min_transmission, radius, range_rast, range_band_idx);
	rtpg_dehaze_cleanup(src_rast, pgraster, range_rast, pgrange, fcinfo);

	if (!out_rast)
	{
		CHECK_FOR_INTERRUPTS();
		elog(ERROR, "ST_Dehaze: Could not dehaze raster");
	}

	CHECK_FOR_INTERRUPTS();
	pgrtn = rt_raster_serialize(out_rast);
	rt_raster_destroy_with_bands(out_rast);
	if (!pgrtn)
		PG_RETURN_NULL();

	SET_VARSIZE(pgrtn, pgrtn->size);
	CHECK_FOR_INTERRUPTS();
	PG_RETURN_POINTER(pgrtn);
}

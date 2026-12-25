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
#include <access/htup_details.h>
#include <fmgr.h>
#include <funcapi.h>
#include <miscadmin.h>
#include <utils/builtins.h>

#include "../../postgis_config.h"
#include "lwgeom_pg.h"

#include "rtpostgis.h"
#include "rtpg_internal.h"

Datum RASTER_correlate(PG_FUNCTION_ARGS);

/*
 * PostgreSQL entry-point helper for ST_Correlate(rast1, rast2, max_shift,
 * band1, band2).
 *
 * SQL band indices are 1-based while rt_raster_correlate() expects 0-based
 * indices; validate before subtracting 1 to avoid unsigned underflow. NULL or
 * empty rasters are treated as non-error empty results (has_result = false,
 * overlap_pixels = 0) so LATERAL joins over tile sets continue cleanly.
 * Memory ownership: deserialized rasters and detoasted copies are always
 * released before returning or raising ERROR.
 */
static void
rtpg_correlate_compute(FunctionCallInfo fcinfo, rt_correlate_result *out)
{
	int32_t max_shift;
	int32_t band1;
	int32_t band2;
	rt_pgraster *pg1 = NULL;
	rt_pgraster *pg2 = NULL;
	rt_raster rast1 = NULL;
	rt_raster rast2 = NULL;
	size_t bytes;
	bool ok;

	out->dx = 0.0;
	out->dy = 0.0;
	out->score = 0.0;
	out->overlap_pixels = 0;
	out->has_result = false;

	max_shift = PG_ARGISNULL(2) ? 16 : PG_GETARG_INT32(2);
	if (max_shift < 0)
		ereport(
		    ERROR,
		    (errcode(ERRCODE_INVALID_PARAMETER_VALUE), errmsg("ST_Correlate: max_shift must be non-negative")));

	band1 = PG_ARGISNULL(3) ? 1 : PG_GETARG_INT32(3);
	if (band1 < 1)
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("ST_Correlate: band1 must be greater than or equal to 1")));

	band2 = PG_ARGISNULL(4) ? 1 : PG_GETARG_INT32(4);
	if (band2 < 1)
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("ST_Correlate: band2 must be greater than or equal to 1")));

	if (PG_ARGISNULL(0) || PG_ARGISNULL(1))
		return;

	pg1 = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));
	rast1 = rt_raster_deserialize(pg1, FALSE);
	if (!rast1)
	{
		PG_FREE_IF_COPY(pg1, 0);
		elog(ERROR, "ST_Correlate: Could not deserialize reference raster");
	}

	pg2 = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(1));
	rast2 = rt_raster_deserialize(pg2, FALSE);
	if (!rast2)
	{
		rt_raster_destroy_with_bands(rast1);
		PG_FREE_IF_COPY(pg1, 0);
		PG_FREE_IF_COPY(pg2, 1);
		elog(ERROR, "ST_Correlate: Could not deserialize moving raster");
	}

	if (rt_raster_is_empty(rast1) || rt_raster_is_empty(rast2))
	{
		rt_raster_destroy_with_bands(rast1);
		rt_raster_destroy_with_bands(rast2);
		PG_FREE_IF_COPY(pg1, 0);
		PG_FREE_IF_COPY(pg2, 1);
		return;
	}

	if ((uint32_t)band1 > (uint32_t)rt_raster_get_num_bands(rast1))
	{
		rt_raster_destroy_with_bands(rast1);
		rt_raster_destroy_with_bands(rast2);
		PG_FREE_IF_COPY(pg1, 0);
		PG_FREE_IF_COPY(pg2, 1);
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("ST_Correlate: band %d does not exist in reference raster", band1)));
	}

	if ((uint32_t)band2 > (uint32_t)rt_raster_get_num_bands(rast2))
	{
		rt_raster_destroy_with_bands(rast1);
		rt_raster_destroy_with_bands(rast2);
		PG_FREE_IF_COPY(pg1, 0);
		PG_FREE_IF_COPY(pg2, 1);
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("ST_Correlate: band %d does not exist in moving raster", band2)));
	}

	if (!rt_band_data_size("ST_Correlate",
			       rt_raster_get_width(rast1),
			       rt_raster_get_height(rast1),
			       sizeof(double),
			       MaxAllocSize,
			       &bytes) ||
	    !rt_band_data_size("ST_Correlate",
			       rt_raster_get_width(rast2),
			       rt_raster_get_height(rast2),
			       sizeof(double),
			       MaxAllocSize,
			       &bytes))
	{
		rt_raster_destroy_with_bands(rast1);
		rt_raster_destroy_with_bands(rast2);
		PG_FREE_IF_COPY(pg1, 0);
		PG_FREE_IF_COPY(pg2, 1);
		return;
	}

	ok = rt_raster_correlate(rast1, rast2, max_shift, (uint16_t)(band1 - 1), (uint16_t)(band2 - 1), out);

	rt_raster_destroy_with_bands(rast1);
	rt_raster_destroy_with_bands(rast2);
	PG_FREE_IF_COPY(pg1, 0);
	PG_FREE_IF_COPY(pg2, 1);

	if (!ok)
	{
		CHECK_FOR_INTERRUPTS();
		elog(ERROR, "ST_Correlate: Could not compute raster correlation");
	}
}

PG_FUNCTION_INFO_V1(RASTER_correlate);
Datum
RASTER_correlate(PG_FUNCTION_ARGS)
{
	FuncCallContext *funcctx;
	rt_correlate_result *res;

	if (SRF_IS_FIRSTCALL())
	{
		MemoryContext oldcontext;
		TupleDesc tupdesc;
		rt_correlate_result local_res;

		rtpg_correlate_compute(fcinfo, &local_res);

		funcctx = SRF_FIRSTCALL_INIT();
		oldcontext = MemoryContextSwitchTo(funcctx->multi_call_memory_ctx);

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
		funcctx->max_calls = 1;

		res = (rt_correlate_result *)palloc(sizeof(rt_correlate_result));
		*res = local_res;
		funcctx->user_fctx = res;

		MemoryContextSwitchTo(oldcontext);
	}

	funcctx = SRF_PERCALL_SETUP();
	if (funcctx->call_cntr < funcctx->max_calls)
	{
		Datum values[4];
		bool nulls[4];
		HeapTuple tuple;

		res = (rt_correlate_result *)funcctx->user_fctx;
		if (res->has_result)
		{
			values[0] = Float8GetDatum(res->dx);
			values[1] = Float8GetDatum(res->dy);
			values[2] = Float8GetDatum(res->score);
			nulls[0] = false;
			nulls[1] = false;
			nulls[2] = false;
		}
		else
		{
			values[0] = (Datum)0;
			values[1] = (Datum)0;
			values[2] = (Datum)0;
			nulls[0] = true;
			nulls[1] = true;
			nulls[2] = true;
		}
		values[3] = Int64GetDatum(res->overlap_pixels);
		nulls[3] = false;

		tuple = heap_form_tuple(funcctx->tuple_desc, values, nulls);
		SRF_RETURN_NEXT(funcctx, HeapTupleGetDatum(tuple));
	}

	SRF_RETURN_DONE(funcctx);
}

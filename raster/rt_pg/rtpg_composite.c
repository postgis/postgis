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
#include <utils/builtins.h>
#include <utils/memutils.h>

#include "../../postgis_config.h"
#include "lwgeom_pg.h"

#include "rtpostgis.h"
#include "rtpg_internal.h"

Datum RASTER_composite_transfn(PG_FUNCTION_ARGS);
Datum RASTER_composite_finalfn(PG_FUNCTION_ARGS);

typedef struct rtpg_composite_agg_state_t {
	rt_pgraster *pgrast;
	rt_raster rast;
	rt_pgraster *empty_pgrast;
	rt_raster empty_rast;
	uint8_t **valid_masks;
	uint16_t nbands;
} *rtpg_composite_agg_state;

static void
rtpg_composite_parse_params(FunctionCallInfo fcinfo,
			    int nargs,
			    rt_blend_mode *mode_out,
			    double *opacity_out,
			    double *feather_out)
{
	rt_blend_mode mode = RT_BLEND_OVER;
	double opacity = 1.0;
	double feather = 0.0;

	if (nargs >= 3 && !PG_ARGISNULL(2))
	{
		char *mode_str = text_to_cstring(PG_GETARG_TEXT_PP(2));
		bool ok = rt_blend_mode_from_string(mode_str, &mode);
		if (!ok)
		{
			char *bad = pstrdup(mode_str);
			pfree(mode_str);
			elog(ERROR,
			     "ST_Composite: Unknown blend mode '%s' "
			     "(expected 'over', 'multiply', 'screen', 'overlay', 'soft_light', "
			     "'add', 'min_band', or 'max_band')",
			     bad);
		}
		pfree(mode_str);
	}

	if (nargs >= 4 && !PG_ARGISNULL(3))
	{
		opacity = PG_GETARG_FLOAT8(3);
		if (!isfinite(opacity) || opacity < 0.0 || opacity > 1.0)
			elog(ERROR, "ST_Composite: opacity must be finite and between 0.0 and 1.0");
	}

	if (nargs >= 5 && !PG_ARGISNULL(4))
	{
		feather = PG_GETARG_FLOAT8(4);
		if (!isfinite(feather) || feather < 0.0)
			elog(ERROR, "ST_Composite: feather must be finite and >= 0.0");
	}

	*mode_out = mode;
	*opacity_out = opacity;
	*feather_out = feather;
}

static bool
rtpg_composite_raster_is_blank(rt_raster rast)
{ return !rast || rt_raster_is_empty(rast) || rt_raster_get_num_bands(rast) == 0; }

PG_FUNCTION_INFO_V1(RASTER_composite_transfn);
Datum
RASTER_composite_transfn(PG_FUNCTION_ARGS)
{
	MemoryContext aggcontext;
	MemoryContext oldcontext;
	rtpg_composite_agg_state state = NULL;
	rt_blend_mode mode = RT_BLEND_OVER;
	double opacity = 1.0;
	double feather = 0.0;
	int nargs = PG_NARGS();

	if (!AggCheckCallContext(fcinfo, &aggcontext))
		elog(ERROR, "RASTER_composite_transfn: Cannot be called in a non-aggregate context");

	if (nargs < 2 || nargs > 5)
		elog(ERROR, "RASTER_composite_transfn: Invalid argument count %d", nargs);

	rtpg_composite_parse_params(fcinfo, nargs, &mode, &opacity, &feather);

	if (PG_ARGISNULL(1))
	{
		if (PG_ARGISNULL(0))
			PG_RETURN_NULL();
		PG_RETURN_POINTER(PG_GETARG_POINTER(0));
	}

	if (PG_ARGISNULL(0))
	{
		oldcontext = MemoryContextSwitchTo(aggcontext);
		state = palloc0(sizeof(struct rtpg_composite_agg_state_t));
		MemoryContextSwitchTo(oldcontext);
	}
	else
	{
		state = (rtpg_composite_agg_state)PG_GETARG_POINTER(0);
	}

	if (!state->rast)
	{
		rt_pgraster *agg_copy;
		rt_raster src;

		oldcontext = MemoryContextSwitchTo(aggcontext);
		agg_copy = (rt_pgraster *)PG_DETOAST_DATUM_COPY(PG_GETARG_DATUM(1));
		src = rt_raster_deserialize(agg_copy, FALSE);
		MemoryContextSwitchTo(oldcontext);

		if (!src)
		{
			pfree(agg_copy);
			elog(ERROR, "ST_Composite: Could not deserialize raster");
		}

		if (rtpg_composite_raster_is_blank(src))
		{
			if (!state->empty_rast)
			{
				state->empty_pgrast = agg_copy;
				state->empty_rast = src;
			}
			else
			{
				rt_raster_destroy_with_bands(src);
				pfree(agg_copy);
			}
			PG_RETURN_POINTER(state);
		}

		/* Reject offline destination bands before storing base canvas. */
		for (uint16_t b = 0; b < rt_raster_get_num_bands(src); b++)
		{
			rt_band band = rt_raster_get_band(src, b);
			if (band && rt_band_is_offline(band))
			{
				rt_raster_destroy_with_bands(src);
				pfree(agg_copy);
				elog(ERROR, "ST_Composite: OFFDB destination bands are not supported");
			}
		}

		/*
		 * Reject 1-band base canvases up front: min_band/max_band treat
		 * the trailing band as the per-pixel score, so at least one
		 * data band must precede it.
		 */
		if ((mode == RT_BLEND_MIN_BAND || mode == RT_BLEND_MAX_BAND) && rt_raster_get_num_bands(src) < 2)
		{
			rt_raster_destroy_with_bands(src);
			pfree(agg_copy);
			elog(ERROR,
			     "ST_Composite: Blend mode '%s' requires at least 2 bands (data band(s) and score band)",
			     mode == RT_BLEND_MIN_BAND ? "min_band" : "max_band");
		}

		if (state->empty_rast)
		{
			rt_raster_destroy_with_bands(state->empty_rast);
			state->empty_rast = NULL;
		}
		if (state->empty_pgrast)
		{
			pfree(state->empty_pgrast);
			state->empty_pgrast = NULL;
		}

		state->pgrast = agg_copy;
		state->rast = src;
		state->nbands = rt_raster_get_num_bands(src);
		oldcontext = MemoryContextSwitchTo(aggcontext);
		if (!rt_raster_composite_init_valid_masks(src, &state->valid_masks))
		{
			MemoryContextSwitchTo(oldcontext);
			rt_raster_destroy_with_bands(src);
			pfree(agg_copy);
			state->pgrast = NULL;
			state->rast = NULL;
			state->nbands = 0;
			elog(ERROR, "ST_Composite: Could not initialize validity masks");
		}
		MemoryContextSwitchTo(oldcontext);

		PG_RETURN_POINTER(state);
	}

	{
		rt_pgraster *pgsrc = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(1));
		rt_raster src = rt_raster_deserialize(pgsrc, FALSE);
		rt_raster expanded = state->rast;
		uint8_t **new_valid = state->valid_masks;
		bool ok;

		if (!src)
		{
			PG_FREE_IF_COPY(pgsrc, 1);
			elog(ERROR, "ST_Composite: Could not deserialize raster");
		}

		if (rtpg_composite_raster_is_blank(src))
		{
			rt_raster_destroy_with_bands(src);
			PG_FREE_IF_COPY(pgsrc, 1);
			PG_RETURN_POINTER(state);
		}

		oldcontext = MemoryContextSwitchTo(aggcontext);
		ok = rt_raster_composite_expand_masked(state->rast, src, state->valid_masks, &expanded, &new_valid);
		MemoryContextSwitchTo(oldcontext);
		if (!ok)
		{
			rt_raster_destroy_with_bands(src);
			PG_FREE_IF_COPY(pgsrc, 1);
			elog(ERROR, "ST_Composite: Could not expand composite raster extent");
		}

		if (expanded != state->rast)
		{
			rt_raster_destroy_with_bands(state->rast);
			if (state->pgrast)
			{
				pfree(state->pgrast);
				state->pgrast = NULL;
			}
			state->rast = expanded;
		}
		if (new_valid != state->valid_masks)
		{
			rt_raster_composite_free_valid_masks(state->valid_masks, state->nbands);
			state->valid_masks = new_valid;
		}

		ok = rt_raster_composite_masked(state->rast, src, mode, opacity, feather, state->valid_masks);
		rt_raster_destroy_with_bands(src);
		PG_FREE_IF_COPY(pgsrc, 1);
		if (!ok)
			elog(ERROR, "ST_Composite: Could not composite raster layer");
	}

	PG_RETURN_POINTER(state);
}

PG_FUNCTION_INFO_V1(RASTER_composite_finalfn);
Datum
RASTER_composite_finalfn(PG_FUNCTION_ARGS)
{
	rtpg_composite_agg_state state = NULL;
	rt_raster out = NULL;
	rt_pgraster *pgrtn = NULL;

	if (!AggCheckCallContext(fcinfo, NULL))
		elog(ERROR, "RASTER_composite_finalfn: Cannot be called in a non-aggregate context");

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	state = (rtpg_composite_agg_state)PG_GETARG_POINTER(0);
	if (!state)
		PG_RETURN_NULL();

	if (state->rast && state->valid_masks)
	{
		if (!rt_raster_composite_finalize_masked(state->rast, state->valid_masks, &out))
			elog(ERROR, "ST_Composite: Could not finalize composite raster");
	}
	else
	{
		out = state->rast ? state->rast : state->empty_rast;
	}
	if (!out)
		PG_RETURN_NULL();

	/* Do not destroy state->rast; aggcontext reset owns it across window calls. */
	pgrtn = rt_raster_serialize(out);
	if (out != state->rast && out != state->empty_rast)
		rt_raster_destroy_with_bands(out);
	if (!pgrtn)
		PG_RETURN_NULL();

	SET_VARSIZE(pgrtn, pgrtn->size);
	PG_RETURN_POINTER(pgrtn);
}

/*
 *
 * WKTRaster - Raster Types for PostGIS
 *
 * Copyright (C) 2011-2013 Regents of the University of California
 *   <bkpark@ucdavis.edu>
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

#include <ctype.h>
#include <float.h>
#include <math.h>

#include <postgres.h>
#include <catalog/pg_type.h>
#include <fmgr.h>
#include <funcapi.h>
#include <miscadmin.h>
#include <utils/builtins.h>
#include <utils/lsyscache.h>
#include <utils/snapmgr.h>

#include "../../postgis_config.h"
#include "lwgeom_pg.h"

#include "rtpostgis.h"
#include "rtpg_internal.h"
#include "rtpg_mapalgebra_internal.h"

Datum RASTER_nMapAlgebraExpr(PG_FUNCTION_ARGS);
Datum RASTER_nMapAlgebraMultiExpr(PG_FUNCTION_ARGS);
Datum RASTER_pixelTable(PG_FUNCTION_ARGS);

#define RTPG_EXPR_STRIP 256

typedef enum
{
	RTPG_EXPR_MODE_MULTI = 0,
	RTPG_EXPR_MODE_LEGACY
} rtpg_expr_mode;

typedef enum
{
	RTPG_EXPR_PARAM_VAL = 0,
	RTPG_EXPR_PARAM_SRC_X,
	RTPG_EXPR_PARAM_SRC_Y,
	RTPG_EXPR_PARAM_DST_X,
	RTPG_EXPR_PARAM_DST_Y
} rtpg_expr_param_kind;

typedef struct {
	rtpg_expr_param_kind kind;
	uint32_t raster_idx;
} rtpg_expr_param_spec;

typedef struct {
	SPIPlanPtr spi_plan;
	rtpg_expr_fast_plan fast;
	uint32_t nparams;
	uint32_t cap;
	rtpg_expr_param_spec *params;
	int hasval;
	double val;
} rtpg_expr_slot;

typedef struct {
	rtpg_expr_mode mode;
	const char *caller;
	int exprcount;
	rtpg_expr_slot expr[3]; /* MULTI: 0=expr, 1=nodata; LEGACY: 0=expr, 1=nd1, 2=nd2 */
	struct {
		int hasval;
		double val;
	} nodatanodata;
	ExprContext *econtext;
	Datum *param_values;
	char *param_nulls;
	int hasnodata;
	uint32_t numraster;
} rtpg_expr_callback_arg;

static uint32_t
rtpg_expr_intern_param(rtpg_expr_slot *slot, rtpg_expr_param_kind kind, uint32_t raster_idx)
{
	for (uint32_t i = 0; i < slot->nparams; i++)
	{
		if (slot->params[i].kind == kind && slot->params[i].raster_idx == raster_idx)
			return i + 1;
	}

	if (slot->nparams == slot->cap)
	{
		uint32_t new_cap = slot->cap ? slot->cap * 2 : 8;
		slot->params = slot->params ? repalloc(slot->params, sizeof(rtpg_expr_param_spec) * new_cap)
					    : palloc(sizeof(rtpg_expr_param_spec) * new_cap);
		slot->cap = new_cap;
	}

	slot->params[slot->nparams].kind = kind;
	slot->params[slot->nparams].raster_idx = raster_idx;
	slot->nparams++;
	return slot->nparams;
}

static bool
rtpg_parse_placeholder(const char *p,
		       uint32_t numraster,
		       rtpg_expr_mode mode,
		       rtpg_expr_param_kind *kind,
		       uint32_t *raster_idx,
		       const char **end_out)
{
	const char *q;

	if (strncmp(p, "[rast", 5) != 0)
		return false;
	q = p + 5;

	if (*q == ']')
	{
		*kind = RTPG_EXPR_PARAM_VAL;
		*raster_idx = 0;
		*end_out = q + 1;
		return true;
	}
	if (strncmp(q, ".val]", 5) == 0)
	{
		*kind = RTPG_EXPR_PARAM_VAL;
		*raster_idx = 0;
		*end_out = q + 5;
		return true;
	}
	if (strncmp(q, ".x]", 3) == 0)
	{
		*kind = (mode == RTPG_EXPR_MODE_LEGACY) ? RTPG_EXPR_PARAM_SRC_X : RTPG_EXPR_PARAM_DST_X;
		*raster_idx = 0;
		*end_out = q + 3;
		return true;
	}
	if (strncmp(q, ".y]", 3) == 0)
	{
		*kind = (mode == RTPG_EXPR_MODE_LEGACY) ? RTPG_EXPR_PARAM_SRC_Y : RTPG_EXPR_PARAM_DST_Y;
		*raster_idx = 0;
		*end_out = q + 3;
		return true;
	}

	if (isdigit((unsigned char)*q))
	{
		uint64_t max_rnum = (mode == RTPG_EXPR_MODE_LEGACY) ? 2 : numraster;
		uint64_t rnum = 0;
		const char *r = q;

		while (isdigit((unsigned char)*r))
		{
			if (rnum <= max_rnum)
				rnum = rnum * 10 + (uint64_t)(*r - '0');
			r++;
		}

		if (*r == ']')
		{
			*kind = RTPG_EXPR_PARAM_VAL;
			*end_out = r + 1;
		}
		else if (strncmp(r, ".val]", 5) == 0)
		{
			*kind = RTPG_EXPR_PARAM_VAL;
			*end_out = r + 5;
		}
		else if (strncmp(r, ".x]", 3) == 0)
		{
			*kind = RTPG_EXPR_PARAM_SRC_X;
			*end_out = r + 3;
		}
		else if (strncmp(r, ".y]", 3) == 0)
		{
			*kind = RTPG_EXPR_PARAM_SRC_Y;
			*end_out = r + 3;
		}
		else
			return false;

		if (rnum < 1 || rnum > max_rnum)
		{
			/* Legacy mode only recognizes [rast1.*] and [rast2.*]; leave others literal. */
			if (mode == RTPG_EXPR_MODE_LEGACY)
				return false;
			ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("RASTER_nMapAlgebraMultiExpr: Raster index %llu out of range (1..%u)",
					(unsigned long long)rnum,
					numraster)));
		}

		*raster_idx = (uint32_t)(rnum - 1);
		return true;
	}

	return false;
}

static void
rtpg_compile_expr_slot(rtpg_expr_callback_arg *cb, int slot_id, int argpos, const char *raw_expr, uint32_t numraster)
{
	rtpg_expr_slot *slot = &cb->expr[slot_id];
	StringInfoData sql;
	const char *p = raw_expr;

	initStringInfo(&sql);
	appendStringInfoString(&sql, "SELECT (");

	while (*p)
	{
		rtpg_expr_param_kind kind;
		uint32_t raster_idx = 0;
		const char *end = NULL;

		if (*p == '[' && rtpg_parse_placeholder(p, numraster, cb->mode, &kind, &raster_idx, &end))
		{
			uint32_t param_num = rtpg_expr_intern_param(slot, kind, raster_idx);
			appendStringInfo(&sql, "$%u", param_num);
			p = end;
		}
		else
		{
			appendStringInfoChar(&sql, *p);
			p++;
		}
	}

	appendStringInfoString(&sql, ")::double precision");
	POSTGIS_RT_DEBUGF(3, "%s sql #%d: %s", cb->caller, argpos, sql.data);

	if (slot->nparams > 0)
	{
		Oid *argtype = palloc(sizeof(Oid) * slot->nparams);

		for (uint32_t i = 0; i < slot->nparams; i++)
		{
			rtpg_expr_param_kind kind = slot->params[i].kind;
			argtype[i] = (kind == RTPG_EXPR_PARAM_VAL) ? FLOAT8OID : INT4OID;
		}

		slot->spi_plan = SPI_prepare(sql.data, (int)slot->nparams, argtype);
		pfree(sql.data);
		if (slot->spi_plan == NULL)
		{
			pfree(argtype);
			if (cb->mode == RTPG_EXPR_MODE_LEGACY)
				elog(ERROR,
				     "%s: Could not create prepared plan of expression parameter %d",
				     cb->caller,
				     argpos);
			elog(ERROR, "%s: Could not prepare expression %d", cb->caller, slot_id);
		}

		if (rtpg_expr_fast_init(slot->spi_plan, slot->nparams, argtype, &slot->fast) && cb->econtext == NULL)
			cb->econtext = CreateStandaloneExprContext();
		pfree(argtype);
	}
	else
	{
		int spi_result = SPI_execute(sql.data, TRUE, 0);
		Datum datum;
		bool isnull = false;

		pfree(sql.data);
		if (spi_result != SPI_OK_SELECT || !SPI_tuptable || SPI_processed != 1)
		{
			if (cb->mode == RTPG_EXPR_MODE_LEGACY)
				elog(ERROR, "%s: Could not evaluate expression parameter %d", cb->caller, argpos);
			elog(ERROR, "%s: Could not evaluate expression %d", cb->caller, slot_id);
		}

		datum = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 1, &isnull);
		if (SPI_result == SPI_ERROR_NOATTRIBUTE)
		{
			SPI_freetuptable(SPI_tuptable);
			if (cb->mode == RTPG_EXPR_MODE_LEGACY)
				elog(ERROR, "%s: Could not get result of expression parameter %d", cb->caller, argpos);
			elog(ERROR, "%s: Could not get result of expression %d", cb->caller, slot_id);
		}

		if (!isnull)
		{
			slot->hasval = 1;
			slot->val = DatumGetFloat8(datum);
		}
		SPI_freetuptable(SPI_tuptable);
	}
}

static void
rtpg_expr_destroy(rtpg_expr_callback_arg *cb)
{
	if (cb->econtext)
	{
		FreeExprContext(cb->econtext, true);
		cb->econtext = NULL;
	}
	for (int i = 0; i < cb->exprcount; i++)
	{
		rtpg_expr_fast_destroy(&cb->expr[i].fast);
		if (cb->expr[i].spi_plan)
		{
			SPI_freeplan(cb->expr[i].spi_plan);
			cb->expr[i].spi_plan = NULL;
		}
		if (cb->expr[i].params)
		{
			pfree(cb->expr[i].params);
			cb->expr[i].params = NULL;
		}
	}
	if (cb->param_values)
	{
		pfree(cb->param_values);
		cb->param_values = NULL;
	}
	if (cb->param_nulls)
	{
		pfree(cb->param_nulls);
		cb->param_nulls = NULL;
	}
}

/*
 * Resolve which expression slot applies to a pixel and the constant fallback
 * used if an evaluated slot returns SQL NULL (or no slot applies).
 * Returns -1 when no slot should be evaluated.
 */
static inline int
rtpg_select_expr_slot(const rtpg_expr_callback_arg *cb,
		      bool nd0,
		      bool nd1,
		      bool missing,
		      bool *has_fallback,
		      double *fallback_val)
{
	*has_fallback = false;
	*fallback_val = 0.0;

	if (cb->mode == RTPG_EXPR_MODE_MULTI)
	{
		int s = missing ? 1 : 0;
		return (cb->expr[s].hasval || cb->expr[s].spi_plan != NULL) ? s : -1;
	}

	if (cb->numraster > 1)
	{
		if (nd0 && nd1)
		{
			*has_fallback = (cb->nodatanodata.hasval != 0);
			*fallback_val = cb->nodatanodata.val;
			return -1;
		}
		if (nd0)
		{
			if (!cb->expr[1].hasval && cb->expr[1].spi_plan == NULL)
				return -1;
			*has_fallback = (cb->nodatanodata.hasval != 0);
			*fallback_val = cb->nodatanodata.val;
			return 1;
		}
		if (nd1)
		{
			if (!cb->expr[2].hasval && cb->expr[2].spi_plan == NULL)
				return -1;
			*has_fallback = (cb->nodatanodata.hasval != 0);
			*fallback_val = cb->nodatanodata.val;
			return 2;
		}
		*has_fallback = (cb->nodatanodata.hasval != 0);
		*fallback_val = cb->nodatanodata.val;
		return (cb->expr[0].hasval || cb->expr[0].spi_plan != NULL) ? 0 : -1;
	}

	/* Legacy single-raster mode */
	if (nd0)
	{
		if (!cb->expr[1].hasval && cb->expr[1].spi_plan == NULL)
			return -1;
		*has_fallback = (cb->expr[1].hasval != 0);
		*fallback_val = cb->expr[1].val;
		return 1;
	}
	*has_fallback = (cb->expr[1].hasval != 0);
	*fallback_val = cb->expr[1].val;
	if (cb->expr[0].hasval || cb->expr[0].spi_plan != NULL)
		return 0;
	if (cb->expr[1].hasval || cb->expr[1].spi_plan != NULL)
		return 1;
	return -1;
}

static int
rtpg_expr_iterator_callback(rt_iterator_arg arg, void *userarg, double *value, int *nodata)
{
	rtpg_expr_callback_arg *cb = (rtpg_expr_callback_arg *)userarg;
	bool nd0, nd1 = false;
	bool has_fallback = false;
	double fallback_val = 0.0;
	int slot_id;

	if (arg == NULL)
		return 0;

	*value = 0;
	*nodata = 0;

	nd0 = arg->nodata[0][0][0] != 0;
	if (cb->numraster > 1)
		nd1 = arg->nodata[1][0][0] != 0;

	slot_id = rtpg_select_expr_slot(cb, nd0, nd1, arg->missing_source_pixel, &has_fallback, &fallback_val);

	if (slot_id < 0)
	{
		if (has_fallback)
			*value = fallback_val;
		else
			*nodata = 1;
	}
	else if (cb->expr[slot_id].hasval)
		*value = cb->expr[slot_id].val;
	else
	{
		const rtpg_expr_slot *slot = &cb->expr[slot_id];
		const char *cb_caller = (cb->mode == RTPG_EXPR_MODE_LEGACY) ? "rtpg_nmapalgebraexpr_callback"
									    : "rtpg_nmapalgebra_multiexpr_callback";
		bool isnull = false;

		for (uint32_t i = 0; i < slot->nparams; i++)
		{
			rtpg_expr_param_spec spec = slot->params[i];

			if (cb->mode == RTPG_EXPR_MODE_LEGACY && arg->rasters == 1 && spec.raster_idx >= 1)
			{
				elog(
				    ERROR,
				    "rtpg_nmapalgebraexpr_callback: rast2 argument specified in single-raster invocation");
				return 0;
			}

			cb->param_nulls[i] = ' ';
			switch (spec.kind)
			{
			case RTPG_EXPR_PARAM_VAL:
				if (arg->nodata[spec.raster_idx][0][0])
				{
					cb->param_values[i] = (Datum)0;
					cb->param_nulls[i] = 'n';
				}
				else
					cb->param_values[i] = Float8GetDatum(arg->values[spec.raster_idx][0][0]);
				break;
			case RTPG_EXPR_PARAM_SRC_X:
				cb->param_values[i] = Int32GetDatum(arg->src_pixel[spec.raster_idx][0] + 1);
				break;
			case RTPG_EXPR_PARAM_SRC_Y:
				cb->param_values[i] = Int32GetDatum(arg->src_pixel[spec.raster_idx][1] + 1);
				break;
			case RTPG_EXPR_PARAM_DST_X:
				cb->param_values[i] = Int32GetDatum(arg->dst_pixel[0] + 1);
				break;
			case RTPG_EXPR_PARAM_DST_Y:
				cb->param_values[i] = Int32GetDatum(arg->dst_pixel[1] + 1);
				break;
			}
		}

		if (!rtpg_expr_eval(slot->spi_plan,
				    &slot->fast,
				    cb->econtext,
				    cb->param_values,
				    cb->param_nulls,
				    slot->nparams,
				    value,
				    &isnull,
				    cb_caller,
				    slot_id))
		{
			elog(ERROR, "%s: Could not evaluate prepared statement %d", cb_caller, slot_id);
			return 0;
		}

		if (isnull)
		{
			if (has_fallback)
				*value = fallback_val;
			else
				*nodata = 1;
		}
	}

	if (*nodata && !cb->hasnodata)
	{
		if (arg->missing_source_pixel)
			*nodata = RT_ITERATOR_ENABLE_NODATA;
		else
		{
			elog(ERROR, "%s: Expression returned NULL but output raster has no NODATA value", cb->caller);
			return 0;
		}
	}

	return 1;
}

static rt_extenttype
rtpg_parse_extenttype_nocustom(bool isnull, text *extent_text, rt_extenttype default_type, uint32_t numraster)
{
	rt_extenttype extenttype = default_type;

	if (!isnull && extent_text)
	{
		char *raw_extent = text_to_cstring(extent_text);
		char *trimmed = rtpg_trim(raw_extent);
		char *upper = rtpg_strtoupper(trimmed);

		extenttype = rt_util_extent_type(upper);
		if (trimmed != raw_extent)
			pfree(trimmed);
		pfree(raw_extent);
	}

	if (extenttype == ET_CUSTOM)
	{
		if (numraster < 2)
		{
			elog(NOTICE, "CUSTOM extent type not supported. Defaulting to FIRST");
			extenttype = ET_FIRST;
		}
		else
		{
			elog(NOTICE, "CUSTOM extent type not supported. Defaulting to INTERSECTION");
			extenttype = ET_INTERSECTION;
		}
	}

	return extenttype;
}

static rt_iterator
rtpg_build_itrset(const rtpg_nmapalgebra_arg bandarg, uint32_t numraster)
{
	rt_iterator itrset = palloc(sizeof(struct rt_iterator_t) * numraster);

	for (uint32_t i = 0; i < numraster; i++)
	{
		itrset[i].raster = bandarg->raster[i];
		itrset[i].nband = bandarg->nband[i];
		itrset[i].nbnodata = 1;
	}
	return itrset;
}

typedef struct {
	rt_band band;
	rt_pixtype pt;
	const void *data;
	int bw;
	int bh;
	int ox;
	int oy;
	bool hasnodata;
	bool offline;
	uint8_t nd_u8;
	uint16_t nd_u16;
	int16_t nd_i16;
	float nd_f32;
	double nd_f64;
} rtpg_grid_band_cache;

static rtpg_grid_band_cache *
rtpg_grid_band_cache_init(const rt_raster_grid grid)
{
	rtpg_grid_band_cache *bands = palloc(sizeof(*bands) * grid->count);

	for (uint32_t k = 0; k < grid->count; k++)
	{
		rt_band b = grid->bands[k];
		bands[k].band = b;
		bands[k].bw = grid->band_width[k];
		bands[k].bh = grid->band_height[k];
		bands[k].ox = grid->offset_x[k];
		bands[k].oy = grid->offset_y[k];
		bands[k].hasnodata = grid->hasnodata[k];
		bands[k].offline = b ? rt_band_is_offline(b) : true;
		bands[k].data = (b && !bands[k].offline) ? rt_band_get_data(b) : NULL;
		bands[k].pt = b ? rt_band_get_pixtype(b) : PT_END;
		if (b && bands[k].hasnodata)
		{
			double nd = 0.0;
			rt_band_get_nodata(b, &nd);
			bands[k].nd_f64 = nd;
			bands[k].nd_u8 = rt_util_clamp_to_8BUI(nd);
			bands[k].nd_u16 = rt_util_clamp_to_16BUI(nd);
			bands[k].nd_i16 = rt_util_clamp_to_16BSI(nd);
			bands[k].nd_f32 = rt_util_clamp_to_32F(nd);
		}
		else
		{
			bands[k].nd_f64 = 0.0;
			bands[k].nd_u8 = 0;
			bands[k].nd_u16 = 0;
			bands[k].nd_i16 = 0;
			bands[k].nd_f32 = 0.0f;
		}
	}
	return bands;
}

static bool
rtpg_expr_slot_fast_ready(const rtpg_expr_slot *slot)
{ return slot->hasval || slot->spi_plan == NULL || slot->fast.expr_state != NULL; }

static inline bool
rtpg_read_band_pixel(const rtpg_grid_band_cache *bc, int sx, int sy, double *val, bool *isn)
{
	size_t off;

	if (!bc->data)
		return false;

	off = (size_t)sy * (size_t)bc->bw + (size_t)sx;
	switch (bc->pt)
	{
	case PT_8BUI: {
		uint8_t rv = ((const uint8_t *)bc->data)[off];
		*val = (double)rv;
		*isn = bc->hasnodata && (rv == bc->nd_u8);
		return true;
	}
	case PT_16BUI: {
		uint16_t rv = ((const uint16_t *)bc->data)[off];
		*val = (double)rv;
		*isn = bc->hasnodata && (rv == bc->nd_u16);
		return true;
	}
	case PT_16BSI: {
		int16_t rv = ((const int16_t *)bc->data)[off];
		*val = (double)rv;
		*isn = bc->hasnodata && (rv == bc->nd_i16);
		return true;
	}
	case PT_32BF: {
		float rv = ((const float *)bc->data)[off];
		*val = (double)rv;
		*isn = bc->hasnodata && (isnan(bc->nd_f32) ? isnan(rv) : (rv == bc->nd_f32));
		return true;
	}
	case PT_64BF: {
		double rv = ((const double *)bc->data)[off];
		*val = rv;
		*isn = bc->hasnodata && (isnan(bc->nd_f64) ? isnan(rv) : (rv == bc->nd_f64));
		return true;
	}
	default:
		return false;
	}
}

static inline void
rtpg_populate_params(const rtpg_expr_slot *slot,
		     const rtpg_grid_band_cache *bands,
		     const double *src_vals,
		     const bool *src_nodata,
		     uint16_t x,
		     uint16_t y)
{
	ParamExternData *params = slot->fast.param_list->params;

	for (uint32_t i = 0; i < slot->nparams; i++)
	{
		rtpg_expr_param_spec spec = slot->params[i];

		switch (spec.kind)
		{
		case RTPG_EXPR_PARAM_VAL:
			params[i].isnull = src_nodata[spec.raster_idx];
			params[i].value = params[i].isnull ? (Datum)0 : Float8GetDatum(src_vals[spec.raster_idx]);
			break;
		case RTPG_EXPR_PARAM_SRC_X:
			params[i].isnull = false;
			params[i].value = Int32GetDatum(((int32)x - bands[spec.raster_idx].ox) + 1);
			break;
		case RTPG_EXPR_PARAM_SRC_Y:
			params[i].isnull = false;
			params[i].value = Int32GetDatum(((int32)y - bands[spec.raster_idx].oy) + 1);
			break;
		case RTPG_EXPR_PARAM_DST_X:
			params[i].isnull = false;
			params[i].value = Int32GetDatum((int32)x + 1);
			break;
		case RTPG_EXPR_PARAM_DST_Y:
			params[i].isnull = false;
			params[i].value = Int32GetDatum((int32)y + 1);
			break;
		}
	}
}

static bool
rtpg_write_band_pixel(rt_band out_band,
		      rt_pixtype out_pt,
		      void *out_data,
		      uint16_t width,
		      uint16_t x,
		      uint16_t y,
		      double out_val,
		      int out_hasnodata,
		      double out_nodata,
		      uint8_t out_nd_u8,
		      uint16_t out_nd_u16,
		      int16_t out_nd_i16,
		      float out_nd_f32,
		      bool *any_valid,
		      bool *need_nodata_scan)
{
	if (out_data)
	{
		size_t doff = (size_t)y * width + x;

		switch (out_pt)
		{
		case PT_32BF: {
			float fv = rt_util_clamp_to_32F(out_val);
			if (out_hasnodata && (isnan(out_nd_f32) ? isnan(fv) : (fv == out_nd_f32)) &&
			    !(isnan(out_nodata) ? isnan(out_val) : (out_val == out_nodata)))
				break;
			((float *)out_data)[doff] = fv;
			if (!out_hasnodata || (isnan(out_nd_f32) ? !isnan(fv) : (fv != out_nd_f32)))
				*any_valid = true;
			else
				*need_nodata_scan = true;
			return true;
		}
		case PT_64BF:
			((double *)out_data)[doff] = out_val;
			if (!out_hasnodata || (isnan(out_nodata) ? !isnan(out_val) : (out_val != out_nodata)))
				*any_valid = true;
			else
				*need_nodata_scan = true;
			return true;
		case PT_8BUI: {
			uint8_t uv = rt_util_clamp_to_8BUI(out_val);
			if (out_hasnodata && uv == out_nd_u8 && out_val != out_nodata)
				break;
			((uint8_t *)out_data)[doff] = uv;
			if (!out_hasnodata || uv != out_nd_u8)
				*any_valid = true;
			else
				*need_nodata_scan = true;
			return true;
		}
		case PT_16BUI: {
			uint16_t uv = rt_util_clamp_to_16BUI(out_val);
			if (out_hasnodata && uv == out_nd_u16 && out_val != out_nodata)
				break;
			((uint16_t *)out_data)[doff] = uv;
			if (!out_hasnodata || uv != out_nd_u16)
				*any_valid = true;
			else
				*need_nodata_scan = true;
			return true;
		}
		case PT_16BSI: {
			int16_t sv = rt_util_clamp_to_16BSI(out_val);
			if (out_hasnodata && sv == out_nd_i16 && out_val != out_nodata)
				break;
			((int16_t *)out_data)[doff] = sv;
			if (!out_hasnodata || sv != out_nd_i16)
				*any_valid = true;
			else
				*need_nodata_scan = true;
			return true;
		}
		default:
			break;
		}
	}

	if (!rt_band_set_pixel(out_band, x, y, out_val, NULL))
		return false;
	*need_nodata_scan = true;
	return true;
}

static bool
rtpg_expr_eval_grid(const rtpg_nmapalgebra_arg bandarg,
		    const rtpg_expr_callback_arg *cb,
		    rt_iterator itrset,
		    rt_raster *rtnraster)
{
	rt_raster_grid grid = NULL;
	rt_raster raster = NULL;
	rt_band out_band = NULL;
	uint16_t width, height;
	uint32_t count;
	size_t bytes = 0;
	int band_idx;
	rtpg_grid_band_cache *bands = NULL;
	double *src_vals = NULL;
	bool *src_nodata = NULL;
	int *sy_row = NULL;
	rt_pixtype out_pt = bandarg->pixtype;
	int out_hasnodata = bandarg->hasnodata;
	double out_nodata = bandarg->nodataval;
	void *out_data = NULL;
	uint8_t out_nd_u8 = 0;
	uint16_t out_nd_u16 = 0;
	int16_t out_nd_i16 = 0;
	float out_nd_f32 = 0.0f;
	bool any_valid = false;
	bool need_nodata_scan = false;

	*rtnraster = NULL;

	if (!rt_raster_grid_init(
		itrset, (uint16_t)cb->numraster, bandarg->extenttype, NULL, "rt_raster_iterator", &grid))
		return false;

	if (!grid)
	{
		raster = rt_raster_new(0, 0);
		if (!raster)
			return false;
		rt_raster_set_scale(raster, 0, 0);
		*rtnraster = raster;
		return true;
	}

	width = grid->width;
	height = grid->height;
	count = grid->count;

	/*
	 * Fall back to rt_raster_iterator for:
	 *  - legacy 1-raster expressions referencing [rast2.*] (error fires only if slot runs)
	 *  - SRC_X/Y on missing bands (exact -1+1 vs offset parity with iterator)
	 */
	for (int s = 0; s < cb->exprcount; s++)
	{
		const rtpg_expr_slot *slot = &cb->expr[s];
		for (uint32_t p = 0; p < slot->nparams; p++)
		{
			uint32_t ridx = slot->params[p].raster_idx;
			if ((cb->mode == RTPG_EXPR_MODE_LEGACY && count == 1 && ridx >= 1) ||
			    ((slot->params[p].kind == RTPG_EXPR_PARAM_SRC_X ||
			      slot->params[p].kind == RTPG_EXPR_PARAM_SRC_Y) &&
			     !grid->bands[ridx]))
			{
				rt_raster_grid_destroy(grid);
				return false;
			}
		}
	}

	if (!rt_band_data_size(
		cb->caller, width, height, rt_pixtype_size_for(cb->caller, out_pt), MaxAllocSize, &bytes))
	{
		rt_raster_grid_destroy(grid);
		return false;
	}

	raster = rt_raster_clone(grid->extent, 0);
	if (!raster || (band_idx = rt_raster_generate_new_band(
			    raster, out_pt, out_hasnodata ? out_nodata : 0.0, out_hasnodata, out_nodata, 0)) < 0)
	{
		if (raster)
			rt_raster_destroy_with_bands(raster);
		rt_raster_grid_destroy(grid);
		return false;
	}
	out_band = rt_raster_get_band(raster, band_idx);
	if (!rt_band_is_offline(out_band))
		out_data = rt_band_get_data(out_band);
	if (out_hasnodata)
	{
		out_nd_u8 = rt_util_clamp_to_8BUI(out_nodata);
		out_nd_u16 = rt_util_clamp_to_16BUI(out_nodata);
		out_nd_i16 = rt_util_clamp_to_16BSI(out_nodata);
		out_nd_f32 = rt_util_clamp_to_32F(out_nodata);
	}

	bands = rtpg_grid_band_cache_init(grid);
	src_vals = palloc(sizeof(double) * count);
	src_nodata = palloc(sizeof(bool) * count);
	sy_row = palloc(sizeof(int) * count);

	for (uint16_t y = 0; y < height; y++)
	{
		CHECK_FOR_INTERRUPTS();
		for (uint32_t k = 0; k < count; k++)
			sy_row[k] = bands[k].band ? ((int)y - bands[k].oy) : -1;

		for (uint16_t x0 = 0; x0 < width; x0 += RTPG_EXPR_STRIP)
		{
			uint16_t n = (width - x0 < RTPG_EXPR_STRIP) ? (width - x0) : RTPG_EXPR_STRIP;
			double out_vals[RTPG_EXPR_STRIP];
			bool out_nulls[RTPG_EXPR_STRIP];
			bool row_missing[RTPG_EXPR_STRIP];
			MemoryContext oldctx = NULL;

			/* Switch to per-tuple memory once per strip; always restore before any PG alloc/error. */
			if (cb->econtext)
				oldctx = MemoryContextSwitchTo(cb->econtext->ecxt_per_tuple_memory);

			for (uint16_t j = 0; j < n; j++)
			{
				uint16_t x = x0 + j;
				bool missing = false;
				bool has_fallback = false;
				double fallback_val = 0.0;
				int slot_id;

				for (uint32_t k = 0; k < count; k++)
				{
					const rtpg_grid_band_cache *bc = &bands[k];
					int sx = (int)x - bc->ox;
					int sy = sy_row[k];

					if (!bc->band || sx < 0 || sx >= bc->bw || sy < 0 || sy >= bc->bh)
					{
						src_vals[k] = 0.0;
						src_nodata[k] = true;
						missing = true;
					}
					else
					{
						double v = 0.0;
						bool isn = false;

						if (!rtpg_read_band_pixel(bc, sx, sy, &v, &isn))
						{
							if (oldctx)
								MemoryContextSwitchTo(oldctx);
							if (!rt_band_get_pixel(bc->band, sx, sy, &v, &isn))
							{
								if (cb->econtext)
									ResetExprContext(cb->econtext);
								goto fail;
							}
							if (oldctx)
								MemoryContextSwitchTo(
								    cb->econtext->ecxt_per_tuple_memory);
							isn = bc->hasnodata && isn;
						}
						src_vals[k] = v;
						src_nodata[k] = isn;
						missing |= isn;
					}
				}

				row_missing[j] = missing;
				slot_id = rtpg_select_expr_slot(cb,
								src_nodata[0],
								count > 1 ? src_nodata[1] : false,
								missing,
								&has_fallback,
								&fallback_val);

				if (slot_id < 0)
				{
					out_nulls[j] = !has_fallback;
					out_vals[j] = has_fallback ? fallback_val : 0.0;
				}
				else if (cb->expr[slot_id].hasval)
				{
					out_vals[j] = cb->expr[slot_id].val;
					out_nulls[j] = false;
				}
				else
				{
					const rtpg_expr_slot *slot = &cb->expr[slot_id];
					Datum datum;
					bool isnull = false;

					rtpg_populate_params(slot, bands, src_vals, src_nodata, x, y);
					cb->econtext->ecxt_param_list_info = slot->fast.param_list;
					datum = ExecEvalExpr(slot->fast.expr_state, cb->econtext, &isnull);
					if (isnull)
					{
						out_nulls[j] = !has_fallback;
						out_vals[j] = has_fallback ? fallback_val : 0.0;
					}
					else
					{
						out_nulls[j] = false;
						out_vals[j] = DatumGetFloat8(datum);
					}
				}
			}

			if (oldctx)
			{
				MemoryContextSwitchTo(oldctx);
				ResetExprContext(cb->econtext);
			}

			for (uint16_t j = 0; j < n; j++)
			{
				uint16_t x = x0 + j;

				if (out_nulls[j])
				{
					if (!cb->hasnodata)
					{
						if (row_missing[j])
							goto fail;
						pfree(sy_row);
						pfree(bands);
						pfree(src_vals);
						pfree(src_nodata);
						rt_raster_destroy_with_bands(raster);
						rt_raster_grid_destroy(grid);
						elog(
						    ERROR,
						    "%s: Expression returned NULL but output raster has no NODATA value",
						    cb->caller);
					}
					continue;
				}

				if (!rtpg_write_band_pixel(out_band,
							   out_pt,
							   out_data,
							   width,
							   x,
							   y,
							   out_vals[j],
							   out_hasnodata,
							   out_nodata,
							   out_nd_u8,
							   out_nd_u16,
							   out_nd_i16,
							   out_nd_f32,
							   &any_valid,
							   &need_nodata_scan))
					goto fail;
			}
		}
	}

	if (any_valid)
		rt_band_set_isnodata_flag(out_band, 0);
	else if (!need_nodata_scan && out_hasnodata)
		rt_band_set_isnodata_flag(out_band, 1);

	pfree(sy_row);
	pfree(bands);
	pfree(src_vals);
	pfree(src_nodata);
	rt_raster_grid_destroy(grid);
	*rtnraster = raster;
	return true;

fail:
	pfree(sy_row);
	pfree(bands);
	pfree(src_vals);
	pfree(src_nodata);
	rt_raster_destroy_with_bands(raster);
	rt_raster_grid_destroy(grid);
	return false;
}

static Datum
rtpg_expr_run(FunctionCallInfo fcinfo,
	      rtpg_expr_mode mode,
	      const char *caller,
	      int pixtype_arg,
	      int extent_arg,
	      int nodatanodata_arg,
	      int exprcount,
	      const int *exprpos)
{
	MemoryContext mainMemCtx = CurrentMemoryContext;
	rtpg_nmapalgebra_arg bandarg = NULL;
	rtpg_expr_callback_arg cb;
	rt_iterator itrset = NULL;

	uint32_t allnull = 0;
	uint32_t allempty = 0;
	uint32_t noband = 0;
	uint32_t active_numraster;
	uint32_t max_params = 0;
	rt_extenttype default_extent;
	bool all_fast = true;
	bool success = false;

	rt_raster raster = NULL;
	rt_pgraster *pgraster = NULL;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	bandarg = rtpg_nmapalgebra_arg_init();
	if (!rtpg_nmapalgebra_rastbandarg_process(bandarg, PG_GETARG_ARRAYTYPE_P(0), &allnull, &allempty, &noband))
	{
		rtpg_nmapalgebra_arg_destroy(bandarg);
		elog(ERROR, "%s: Could not process rastbandarg", caller);
		PG_RETURN_NULL();
	}

	if (allnull == bandarg->numraster)
	{
		elog(NOTICE, "All input rasters are NULL. Returning NULL");
		rtpg_nmapalgebra_arg_destroy(bandarg);
		PG_RETURN_NULL();
	}

	active_numraster = (mode == RTPG_EXPR_MODE_LEGACY && bandarg->numraster > 1) ? 2 : bandarg->numraster;

	if (!PG_ARGISNULL(pixtype_arg))
	{
		char *pixtypename = text_to_cstring(PG_GETARG_TEXT_P(pixtype_arg));
		bandarg->pixtype = rt_pixtype_index_from_name(pixtypename);
		if (bandarg->pixtype == PT_END)
		{
			rtpg_nmapalgebra_arg_destroy(bandarg);
			elog(ERROR, "%s: Invalid pixel type: %s", caller, pixtypename);
			PG_RETURN_NULL();
		}
		pfree(pixtypename);
	}

	default_extent = (mode == RTPG_EXPR_MODE_LEGACY && active_numraster > 1) ? ET_INTERSECTION : ET_FIRST;
	bandarg->extenttype =
	    rtpg_parse_extenttype_nocustom(PG_ARGISNULL(extent_arg),
					   PG_ARGISNULL(extent_arg) ? NULL : PG_GETARG_TEXT_P(extent_arg),
					   default_extent,
					   active_numraster);
	if (mode == RTPG_EXPR_MODE_LEGACY && active_numraster < 2)
		bandarg->extenttype = ET_FIRST;

	if (allempty == bandarg->numraster || noband == bandarg->numraster)
	{
		elog(NOTICE,
		     allempty == bandarg->numraster
			 ? "All input rasters are empty. Returning empty raster"
			 : "All input rasters do not have bands at indicated indexes. Returning empty raster");
		rtpg_nmapalgebra_arg_destroy(bandarg);

		raster = rt_raster_new(0, 0);
		if (raster == NULL)
			elog(ERROR, "%s: Could not create empty raster", caller);
		pgraster = rt_raster_serialize(raster);
		rt_raster_destroy(raster);
		if (!pgraster)
			PG_RETURN_NULL();
		SET_VARSIZE(pgraster, pgraster->size);
		PG_RETURN_POINTER(pgraster);
	}

	rtpg_nmapalgebra_ref_band_props_n(bandarg, active_numraster);

	memset(&cb, 0, sizeof(cb));
	cb.mode = mode;
	cb.caller = caller;
	cb.exprcount = exprcount;
	cb.hasnodata = bandarg->hasnodata;
	cb.numraster = active_numraster;

	if (nodatanodata_arg >= 0 && !PG_ARGISNULL(nodatanodata_arg))
	{
		cb.nodatanodata.hasval = 1;
		cb.nodatanodata.val = PG_GETARG_FLOAT8(nodatanodata_arg);
	}

	if (SPI_connect() != SPI_OK_CONNECT)
	{
		rtpg_nmapalgebra_arg_destroy(bandarg);
		elog(ERROR, "%s: Could not connect to the SPI manager", caller);
		PG_RETURN_NULL();
	}

	for (int s = 0; s < exprcount; s++)
	{
		int argpos = exprpos[s];
		if (!PG_ARGISNULL(argpos))
		{
			char *expr = text_to_cstring(PG_GETARG_TEXT_P(argpos));
			rtpg_compile_expr_slot(&cb, s, argpos, expr, active_numraster);
			pfree(expr);
		}
		if (cb.expr[s].nparams > max_params)
			max_params = cb.expr[s].nparams;
		all_fast = all_fast && rtpg_expr_slot_fast_ready(&cb.expr[s]);
	}

	if (max_params > 0)
	{
		cb.param_values = palloc(sizeof(Datum) * max_params);
		cb.param_nulls = palloc(sizeof(char) * max_params);
	}

	itrset = rtpg_build_itrset(bandarg, active_numraster);

	if (all_fast && rtpg_expr_eval_grid(bandarg, &cb, itrset, &raster))
		success = true;
	else
		success = rt_raster_iterator(itrset,
					     (uint16_t)active_numraster,
					     bandarg->extenttype,
					     NULL,
					     bandarg->pixtype,
					     bandarg->hasnodata,
					     bandarg->nodataval,
					     0,
					     0,
					     NULL,
					     &cb,
					     rtpg_expr_iterator_callback,
					     &raster);

	pfree(itrset);
	rtpg_expr_destroy(&cb);
	rtpg_nmapalgebra_arg_destroy(bandarg);

	if (!success)
	{
		SPI_finish();
		elog(ERROR, "%s: Could not run raster iterator function", caller);
		PG_RETURN_NULL();
	}
	else if (raster == NULL)
	{
		SPI_finish();
		PG_RETURN_NULL();
	}

	MemoryContextSwitchTo(mainMemCtx);
	pgraster = rt_raster_serialize(raster);
	rt_raster_destroy(raster);
	SPI_finish();

	if (!pgraster)
		PG_RETURN_NULL();

	SET_VARSIZE(pgraster, pgraster->size);
	PG_RETURN_POINTER(pgraster);
}

/*
 * ST_MapAlgebra(rastbandarg[], expression, pixeltype, extenttype, nodata1expr, nodata2expr, nodatanodataval)
 */
PG_FUNCTION_INFO_V1(RASTER_nMapAlgebraExpr);
Datum
RASTER_nMapAlgebraExpr(PG_FUNCTION_ARGS)
{
	static const int exprpos[3] = {1, 4, 5};
	return rtpg_expr_run(fcinfo, RTPG_EXPR_MODE_LEGACY, "RASTER_nMapAlgebraExpr", 2, 3, 6, 3, exprpos);
}

/*
 * ST_MapAlgebra(rastbandarg[], pixeltype, expression, extenttype, nodataexpr)
 */
PG_FUNCTION_INFO_V1(RASTER_nMapAlgebraMultiExpr);
Datum
RASTER_nMapAlgebraMultiExpr(PG_FUNCTION_ARGS)
{
	static const int exprpos[2] = {2, 4};
	return rtpg_expr_run(fcinfo, RTPG_EXPR_MODE_MULTI, "RASTER_nMapAlgebraMultiExpr", 1, 3, -1, 2, exprpos);
}

typedef struct {
	rtpg_nmapalgebra_arg bandarg;
	rt_raster_grid grid;
	rtpg_grid_band_cache *bands;
	bool exclude_nodata;
	int cur_x;
	int cur_y;
	Datum *elem_values;
	bool *elem_nulls;
	int16 f8_typlen;
	bool f8_typbyval;
	char f8_typalign;
} rtpg_pixeltable_state;

/*
 * ST_PixelTable(rastbandarg[], extenttype, exclude_nodata_value)
 * Returns TABLE(x integer, y integer, vals double precision[])
 */
PG_FUNCTION_INFO_V1(RASTER_pixelTable);
Datum
RASTER_pixelTable(PG_FUNCTION_ARGS)
{
	FuncCallContext *funcctx;
	rtpg_pixeltable_state *state;

	if (SRF_IS_FIRSTCALL())
	{
		MemoryContext oldcontext;
		rtpg_nmapalgebra_arg bandarg = NULL;
		rt_iterator itrset = NULL;
		rt_raster_grid grid = NULL;
		rt_extenttype extenttype = ET_INTERSECTION;
		bool exclude_nodata = true;
		uint32_t allnull = 0;
		uint32_t allempty = 0;
		uint32_t noband = 0;
		TupleDesc tupdesc;

		funcctx = SRF_FIRSTCALL_INIT();
		oldcontext = MemoryContextSwitchTo(funcctx->multi_call_memory_ctx);

		if (PG_ARGISNULL(0))
		{
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}

		bandarg = rtpg_nmapalgebra_arg_init();
		if (!rtpg_nmapalgebra_rastbandarg_process_ext(
			bandarg, PG_GETARG_ARRAYTYPE_P(0), true, &allnull, &allempty, &noband))
		{
			rtpg_nmapalgebra_arg_destroy(bandarg);
			MemoryContextSwitchTo(oldcontext);
			elog(ERROR, "RASTER_pixelTable: Could not process rastbandarg");
			SRF_RETURN_DONE(funcctx);
		}

		if (bandarg->numraster == 0 || allnull == bandarg->numraster || allempty == bandarg->numraster ||
		    noband == bandarg->numraster)
		{
			rtpg_nmapalgebra_arg_destroy(bandarg);
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}

		extenttype = rtpg_parse_extenttype_nocustom(
		    PG_ARGISNULL(1), PG_ARGISNULL(1) ? NULL : PG_GETARG_TEXT_P(1), ET_INTERSECTION, bandarg->numraster);

		if (!PG_ARGISNULL(2))
			exclude_nodata = PG_GETARG_BOOL(2);

		itrset = rtpg_build_itrset(bandarg, bandarg->numraster);

		if (!rt_raster_grid_init(
			itrset, (uint16_t)bandarg->numraster, extenttype, NULL, "rt_raster_grid_init", &grid))
		{
			pfree(itrset);
			rtpg_nmapalgebra_arg_destroy(bandarg);
			MemoryContextSwitchTo(oldcontext);
			elog(ERROR, "RASTER_pixelTable: Could not initialize pixel grid");
			SRF_RETURN_DONE(funcctx);
		}
		pfree(itrset);

		if (grid == NULL || grid->width == 0 || grid->height == 0)
		{
			rt_raster_grid_destroy(grid);
			rtpg_nmapalgebra_arg_destroy(bandarg);
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}

		if (get_call_result_type(fcinfo, NULL, &tupdesc) != TYPEFUNC_COMPOSITE)
		{
			rt_raster_grid_destroy(grid);
			rtpg_nmapalgebra_arg_destroy(bandarg);
			MemoryContextSwitchTo(oldcontext);
			ereport(ERROR,
				(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
				 errmsg("function returning record called in context that cannot accept type record")));
		}

		BlessTupleDesc(tupdesc);
		funcctx->tuple_desc = tupdesc;

		state = palloc(sizeof(rtpg_pixeltable_state));
		state->bandarg = bandarg;
		state->grid = grid;
		state->bands = rtpg_grid_band_cache_init(grid);
		state->exclude_nodata = exclude_nodata;
		state->cur_x = 0;
		state->cur_y = 0;
		state->elem_values = palloc(sizeof(Datum) * grid->count);
		state->elem_nulls = palloc(sizeof(bool) * grid->count);
		get_typlenbyvalalign(FLOAT8OID, &state->f8_typlen, &state->f8_typbyval, &state->f8_typalign);
		funcctx->user_fctx = state;

		MemoryContextSwitchTo(oldcontext);
	}

	funcctx = SRF_PERCALL_SETUP();
	state = (rtpg_pixeltable_state *)funcctx->user_fctx;

	while (state->cur_y < state->grid->height)
	{
		int _x = state->cur_x;
		int _y = state->cur_y;
		bool skip_row = false;

		CHECK_FOR_INTERRUPTS();

		state->cur_x++;
		if (state->cur_x >= state->grid->width)
		{
			state->cur_x = 0;
			state->cur_y++;
		}

		for (uint32_t i = 0; i < state->grid->count; i++)
		{
			const rtpg_grid_band_cache *bc = &state->bands[i];
			double val = 0.0;
			bool isnodata = false;

			if (!bc->band)
				isnodata = true;
			else
			{
				int sx = _x - bc->ox;
				int sy = _y - bc->oy;

				if (sx < 0 || sx >= bc->bw || sy < 0 || sy >= bc->bh)
					isnodata = true;
				else if (!rtpg_read_band_pixel(bc, sx, sy, &val, &isnodata))
				{
					bool band_nodata = false;
					if (!rt_band_get_pixel(bc->band, sx, sy, &val, &band_nodata))
						elog(ERROR,
						     "RASTER_pixelTable: Could not get pixel (%d, %d) of input %u",
						     sx + 1,
						     sy + 1,
						     i + 1);
					isnodata = bc->hasnodata && band_nodata;
				}
			}

			if (isnodata && state->exclude_nodata)
			{
				skip_row = true;
				break;
			}

			state->elem_nulls[i] = isnodata;
			state->elem_values[i] = isnodata ? (Datum)0 : Float8GetDatum(val);
		}

		if (skip_row)
			continue;

		{
			int dim = (int)state->grid->count;
			int lbound = 1;
			ArrayType *vals_arr = construct_md_array(state->elem_values,
								 state->elem_nulls,
								 1,
								 &dim,
								 &lbound,
								 FLOAT8OID,
								 state->f8_typlen,
								 state->f8_typbyval,
								 state->f8_typalign);
			Datum values[3];
			bool nulls[3] = {false, false, false};
			HeapTuple tuple;

			values[0] = Int32GetDatum(_x + 1);
			values[1] = Int32GetDatum(_y + 1);
			values[2] = PointerGetDatum(vals_arr);

			tuple = heap_form_tuple(funcctx->tuple_desc, values, nulls);
			SRF_RETURN_NEXT(funcctx, HeapTupleGetDatum(tuple));
		}
	}

	pfree(state->bands);
	rt_raster_grid_destroy(state->grid);
	rtpg_nmapalgebra_arg_destroy(state->bandarg);
	pfree(state->elem_values);
	pfree(state->elem_nulls);
	pfree(state);

	SRF_RETURN_DONE(funcctx);
}

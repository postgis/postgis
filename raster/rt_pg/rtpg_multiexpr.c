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
#include <access/htup_details.h>
#include <catalog/pg_proc.h>
#include <catalog/pg_type.h>
#include <fmgr.h>
#include <funcapi.h>
#include <miscadmin.h>
#include <parser/scansup.h>
#include <utils/builtins.h>
#include <utils/guc.h>
#include <utils/lsyscache.h>
#include <utils/snapmgr.h>
#include <utils/syscache.h>
#include <utils/typcache.h>

#include "../../postgis_config.h"
#include "lwgeom_pg.h"

#include "rtpostgis.h"
#include "rtpg_internal.h"
#include "rtpg_mapalgebra_internal.h"

Datum RASTER_nMapAlgebraExpr(PG_FUNCTION_ARGS);
Datum RASTER_nMapAlgebraMultiExpr(PG_FUNCTION_ARGS);
Datum RASTER_nMapAlgebraRasters(PG_FUNCTION_ARGS);
Datum RASTER_pixelTable(PG_FUNCTION_ARGS);
Datum RASTER_pixelTableRasters(PG_FUNCTION_ARGS);

#define RTPG_EXPR_STRIP 256

typedef enum
{
	RTPG_EXPR_MODE_MULTI = 0,
	RTPG_EXPR_MODE_LEGACY,
	RTPG_EXPR_MODE_RASTERS
} rtpg_expr_mode;

typedef enum
{
	RTPG_EXPR_PARAM_VAL = 0,
	RTPG_EXPR_PARAM_SRC_X,
	RTPG_EXPR_PARAM_SRC_Y,
	RTPG_EXPR_PARAM_DST_X,
	RTPG_EXPR_PARAM_DST_Y,
	RTPG_EXPR_PARAM_BOUND
} rtpg_expr_param_kind;

typedef struct {
	rtpg_expr_param_kind kind;
	uint32_t raster_idx;
} rtpg_expr_param_spec;

typedef struct {
	uint32_t raster_idx;
	int band_idx;
} rtpg_rast_input_ref;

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
	char *name;
	Oid typid;
	Datum value;
	bool isnull;
} rtpg_bound_field;

typedef struct {
	rtpg_expr_mode mode;
	const char *caller;
	int exprcount;
	rtpg_expr_slot inline_expr[3];
	rtpg_expr_slot *expr;
	struct {
		int hasval;
		double val;
	} nodatanodata;
	ExprContext *econtext;
	Datum *param_values;
	char *param_nulls;
	int hasnodata;
	uint32_t numraster;
	const uint16_t *rasts_nbands;
	rtpg_rast_input_ref *inputs;
	uint32_t ninputs;
	uint32_t inputs_cap;
	const int64_t *raster_ox;
	const int64_t *raster_oy;
	bool has_params;
	Pointer params_arg_ptr;
	HeapTupleHeader params_td;
	TupleDesc params_tupdesc;
	HeapTupleData params_tmptup;
	rtpg_bound_field *bound_fields;
	uint32_t nbound;
	uint32_t bound_cap;
	FunctionCallInfo cleanup_fcinfo;
	rtpg_nmapalgebra_arg cleanup_bandarg;
	bool cleanup_from_rasters;
	const int *cleanup_rast_pos;
	struct rtpg_raster_array *cleanup_ra;
} rtpg_expr_callback_arg;

typedef struct rtpg_raster_array {
	uint32_t num_rasts;
	rt_pgraster **pgrasters;
	rt_raster *rasters;
	uint8_t *owns;
	uint8_t *isempty;
	uint16_t *nbands;
	uint32_t allnull;
	uint32_t allempty;
	rt_raster first_nonempty;
	uint32_t first_nonempty_idx;
	int64_t *ox;
	int64_t *oy;
} rtpg_raster_array;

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

static uint32_t
rtpg_expr_intern_input(rtpg_expr_callback_arg *cb, uint32_t raster_idx, int band_idx)
{
	for (uint32_t i = 0; i < cb->ninputs; i++)
	{
		if (cb->inputs[i].raster_idx == raster_idx && cb->inputs[i].band_idx == band_idx)
			return i;
	}

	if (cb->ninputs == cb->inputs_cap)
	{
		uint32_t new_cap = cb->inputs_cap ? cb->inputs_cap * 2 : 8;
		cb->inputs = cb->inputs ? repalloc(cb->inputs, sizeof(rtpg_rast_input_ref) * new_cap)
					: palloc(sizeof(rtpg_rast_input_ref) * new_cap);
		cb->inputs_cap = new_cap;
	}

	cb->inputs[cb->ninputs].raster_idx = raster_idx;
	cb->inputs[cb->ninputs].band_idx = band_idx;
	return cb->ninputs++;
}

static void
rtpg_release_bound_tupdesc(rtpg_expr_callback_arg *cb)
{
	if (cb->params_tupdesc)
	{
		ReleaseTupleDesc(cb->params_tupdesc);
		cb->params_tupdesc = NULL;
	}
}

static void rtpg_destroy_bandarg_and_free_inputs(FunctionCallInfo fcinfo,
						 rtpg_nmapalgebra_arg bandarg,
						 bool from_rasters,
						 const int *rast_pos);
static void rtpg_raster_array_destroy(rtpg_raster_array *ra);
static void rtpg_expr_destroy(rtpg_expr_callback_arg *cb);

static void
rtpg_expr_error_cleanup(rtpg_expr_callback_arg *cb)
{
	if (!cb)
		return;
	rtpg_expr_destroy(cb);
	if (cb->cleanup_bandarg)
	{
		rtpg_destroy_bandarg_and_free_inputs(
		    cb->cleanup_fcinfo, cb->cleanup_bandarg, cb->cleanup_from_rasters, cb->cleanup_rast_pos);
		cb->cleanup_bandarg = NULL;
	}
	if (cb->cleanup_ra)
	{
		rtpg_raster_array_destroy(cb->cleanup_ra);
		cb->cleanup_ra = NULL;
	}
}

static Oid
rtpg_fn_argtype(FunctionCallInfo fcinfo, int argno)
{
	Oid argtype = get_fn_expr_argtype(fcinfo->flinfo, argno);
	if (argtype != InvalidOid)
		return argtype;

	if (fcinfo->flinfo && OidIsValid(fcinfo->flinfo->fn_oid))
	{
		HeapTuple tp = SearchSysCache1(PROCOID, ObjectIdGetDatum(fcinfo->flinfo->fn_oid));
		if (HeapTupleIsValid(tp))
		{
			Form_pg_proc proc = (Form_pg_proc)GETSTRUCT(tp);
			if (argno >= 0 && argno < proc->pronargs)
				argtype = proc->proargtypes.values[argno];
			ReleaseSysCache(tp);
		}
	}

	return argtype;
}

static void
rtpg_init_bound_params(FunctionCallInfo fcinfo, int argidx, rtpg_expr_callback_arg *cb)
{
	HeapTupleHeader td;
	Oid tupType;
	int32 tupTypmod;

	if (argidx < 0 || argidx >= PG_NARGS() || PG_ARGISNULL(argidx))
		return;

	cb->params_arg_ptr = PG_GETARG_POINTER(argidx);
	td = PG_GETARG_HEAPTUPLEHEADER(argidx);
	tupType = HeapTupleHeaderGetTypeId(td);
	tupTypmod = HeapTupleHeaderGetTypMod(td);
	cb->params_td = td;
	cb->params_tupdesc = lookup_rowtype_tupdesc(tupType, tupTypmod);
	cb->params_tmptup.t_len = HeapTupleHeaderGetDatumLength(td);
	cb->params_tmptup.t_data = td;
	cb->has_params = true;
}

static uint32_t
rtpg_intern_bound_field(rtpg_expr_callback_arg *cb, const char *field_name)
{
	int match_attnum = -1;
	Form_pg_attribute att;
	Datum val;
	bool isnull = false;

	for (uint32_t i = 0; i < cb->nbound; i++)
	{
		if (strcmp(cb->bound_fields[i].name, field_name) == 0)
			return i;
	}

	if (!cb->has_params || !cb->params_tupdesc)
	{
		rtpg_expr_error_cleanup(cb);
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("%s: Parameter [p.%s] referenced but params is NULL", cb->caller, field_name)));
	}

	for (int i = 0; i < cb->params_tupdesc->natts; i++)
	{
		Form_pg_attribute cand = TupleDescAttr(cb->params_tupdesc, i);
		if (cand->attisdropped)
			continue;
		if (strcmp(NameStr(cand->attname), field_name) == 0)
		{
			if (match_attnum >= 0)
			{
				rtpg_expr_error_cleanup(cb);
				ereport(ERROR,
					(errcode(ERRCODE_AMBIGUOUS_COLUMN),
					 errmsg("%s: Parameter field \"%s\" is ambiguous in params",
						cb->caller,
						field_name)));
			}
			match_attnum = i;
		}
	}

	if (match_attnum < 0)
	{
		rtpg_expr_error_cleanup(cb);
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("%s: Parameter field \"%s\" not found in params", cb->caller, field_name)));
	}

	att = TupleDescAttr(cb->params_tupdesc, match_attnum);
	if (att->atttypid == UNKNOWNOID)
	{
		rtpg_expr_error_cleanup(cb);
		ereport(
		    ERROR,
		    (errcode(ERRCODE_INVALID_PARAMETER_VALUE),
		     errmsg(
			 "%s: Parameter field \"%s\" has unknown type; cast explicitly (e.g. NULL::double precision)",
			 cb->caller,
			 field_name)));
	}

	val = heap_getattr(&cb->params_tmptup, match_attnum + 1, cb->params_tupdesc, &isnull);

	if (cb->nbound == cb->bound_cap)
	{
		uint32_t new_cap = cb->bound_cap ? cb->bound_cap * 2 : 8;
		cb->bound_fields = cb->bound_fields ? repalloc(cb->bound_fields, sizeof(rtpg_bound_field) * new_cap)
						    : palloc(sizeof(rtpg_bound_field) * new_cap);
		cb->bound_cap = new_cap;
	}

	cb->bound_fields[cb->nbound].name = pstrdup(field_name);
	cb->bound_fields[cb->nbound].typid = att->atttypid;
	cb->bound_fields[cb->nbound].value = val;
	cb->bound_fields[cb->nbound].isnull = isnull;
	return cb->nbound++;
}

static bool
rtpg_parse_placeholder(rtpg_expr_callback_arg *cb,
		       const char *p,
		       uint32_t numraster,
		       rtpg_expr_param_kind *kind,
		       uint32_t *raster_idx,
		       int *band_out,
		       const char **end_out)
{
	const uint16_t *rasts_nbands = cb->rasts_nbands;
	rtpg_expr_mode mode = cb->mode;
	const char *caller = cb->caller;
	const char *q;

	if (p[0] == '[' && (p[1] == 'p' || p[1] == 'P') && p[2] == '.')
	{
		const char *r = p + 3;

		if (*r == '"')
		{
			StringInfoData buf;
			uint32_t fidx;

			initStringInfo(&buf);
			r++;
			while (*r)
			{
				if (*r == '"')
				{
					if (r[1] == '"')
					{
						appendStringInfoChar(&buf, '"');
						r += 2;
					}
					else
						break;
				}
				else
				{
					appendStringInfoChar(&buf, *r);
					r++;
				}
			}
			if (*r != '"')
			{
				pfree(buf.data);
				return false;
			}
			r++;
			if (*r != ']')
			{
				pfree(buf.data);
				rtpg_expr_error_cleanup(cb);
				ereport(ERROR,
					(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
					 errmsg("%s: Invalid parameter placeholder", caller)));
			}
			if (buf.len == 0)
			{
				pfree(buf.data);
				rtpg_expr_error_cleanup(cb);
				ereport(ERROR,
					(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
					 errmsg("%s: Empty parameter field name", caller)));
			}
			truncate_identifier(buf.data, buf.len, false);
			fidx = rtpg_intern_bound_field(cb, buf.data);
			pfree(buf.data);
			*kind = RTPG_EXPR_PARAM_BOUND;
			*raster_idx = fidx;
			if (band_out)
				*band_out = 0;
			*end_out = r + 1;
			return true;
		}

		if (isalpha((unsigned char)*r) || *r == '_' || (unsigned char)*r >= 0x80)
		{
			const char *start = r;
			r++;
			while (isalnum((unsigned char)*r) || *r == '_' || *r == '$' || (unsigned char)*r >= 0x80)
				r++;
			if (*r == ']')
			{
				char *norm = downcase_truncate_identifier(start, (int)(r - start), false);
				uint32_t fidx = rtpg_intern_bound_field(cb, norm);
				pfree(norm);
				*kind = RTPG_EXPR_PARAM_BOUND;
				*raster_idx = fidx;
				if (band_out)
					*band_out = 0;
				*end_out = r + 1;
				return true;
			}
		}

		rtpg_expr_error_cleanup(cb);
		ereport(
		    ERROR,
		    (errcode(ERRCODE_INVALID_PARAMETER_VALUE), errmsg("%s: Invalid parameter placeholder", caller)));
	}

	if (strncmp(p, "[rast", 5) != 0)
		return false;
	q = p + 5;

	if (*q == ']' || strncmp(q, ".val]", 5) == 0)
	{
		*kind = RTPG_EXPR_PARAM_VAL;
		*raster_idx = 0;
		*end_out = (*q == ']') ? (q + 1) : (q + 5);
		if (band_out)
		{
			if (rasts_nbands && rasts_nbands[0] < 1)
			{
				rtpg_expr_error_cleanup(cb);
				ereport(ERROR,
					(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
					 errmsg("%s: Band index 1 out of range for raster 1 (1..0)", caller)));
			}
			*band_out = 0;
		}
		return true;
	}
	if (strncmp(q, ".x]", 3) == 0)
	{
		*kind = (mode == RTPG_EXPR_MODE_LEGACY) ? RTPG_EXPR_PARAM_SRC_X : RTPG_EXPR_PARAM_DST_X;
		*raster_idx = 0;
		if (band_out)
			*band_out = 0;
		*end_out = q + 3;
		return true;
	}
	if (strncmp(q, ".y]", 3) == 0)
	{
		*kind = (mode == RTPG_EXPR_MODE_LEGACY) ? RTPG_EXPR_PARAM_SRC_Y : RTPG_EXPR_PARAM_DST_Y;
		*raster_idx = 0;
		if (band_out)
			*band_out = 0;
		*end_out = q + 3;
		return true;
	}

	if (isdigit((unsigned char)*q))
	{
		uint64_t max_rnum = (mode == RTPG_EXPR_MODE_LEGACY) ? 2 : numraster;
		uint64_t rnum = 0;
		uint64_t bnum = 1;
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
		else if (band_out && *r == '.' && isdigit((unsigned char)r[1]))
		{
			const char *s = r + 1;
			bnum = 0;
			while (isdigit((unsigned char)*s))
			{
				if (bnum <= UINT16_MAX)
					bnum = bnum * 10 + (uint64_t)(*s - '0');
				s++;
			}
			if (*s != ']')
				return false;
			*kind = RTPG_EXPR_PARAM_VAL;
			*end_out = s + 1;
		}
		else
			return false;

		if (rnum < 1 || rnum > max_rnum)
		{
			/* Legacy mode only recognizes [rast1.*] and [rast2.*]; leave others literal. */
			if (mode == RTPG_EXPR_MODE_LEGACY)
				return false;
			rtpg_expr_error_cleanup(cb);
			ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("%s: Raster index %llu out of range (1..%u)",
					caller,
					(unsigned long long)rnum,
					numraster)));
		}

		*raster_idx = (uint32_t)(rnum - 1);
		if (band_out)
		{
			if (*kind == RTPG_EXPR_PARAM_VAL)
			{
				if (rasts_nbands && (bnum < 1 || bnum > rasts_nbands[*raster_idx]))
				{
					uint16_t max_nbands = rasts_nbands[*raster_idx];
					rtpg_expr_error_cleanup(cb);
					ereport(ERROR,
						(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
						 errmsg("%s: Band index %llu out of range for raster %llu (1..%u)",
							caller,
							(unsigned long long)bnum,
							(unsigned long long)rnum,
							max_nbands)));
				}
				*band_out = (int)(bnum - 1);
			}
			else
				*band_out = 0;
		}
		return true;
	}

	return false;
}

static bool
rtpg_is_dollar_quote(const char *start, const char *p, size_t *delim_len_out)
{
	const char *q;

	if (p[0] != '$')
		return false;
	if (p > start &&
	    (isalnum((unsigned char)p[-1]) || p[-1] == '_' || p[-1] == '$' || (unsigned char)p[-1] >= 0x80))
		return false;
	if (p[1] == '$')
	{
		*delim_len_out = 2;
		return true;
	}
	if (!(isalpha((unsigned char)p[1]) || p[1] == '_' || (unsigned char)p[1] >= 0x80))
		return false;
	q = p + 2;
	while (*q && (isalnum((unsigned char)*q) || *q == '_' || (unsigned char)*q >= 0x80))
		q++;
	if (*q != '$')
		return false;
	*delim_len_out = (size_t)(q - p) + 1;
	return true;
}

static bool
rtpg_is_expr_preceding_keyword(const char *tok, size_t len)
{
	static const char *const kw[] = {
	    "all",    "and",     "any",   "as",       "asymmetric", "at",        "between", "by",
	    "case",   "collate", "cross", "default",  "distinct",   "else",      "except",  "exists",
	    "filter", "from",    "full",  "having",   "ilike",      "in",        "inner",   "intersect",
	    "into",   "is",      "join",  "lateral",  "left",       "like",      "limit",   "natural",
	    "not",    "offset",  "on",    "operator", "or",         "outer",     "over",    "returning",
	    "right",  "select",  "set",   "similar",  "some",       "symmetric", "then",    "time",
	    "to",     "union",   "using", "values",   "variadic",   "when",      "where",   "zone",
	};

	for (size_t i = 0; i < sizeof(kw) / sizeof(kw[0]); i++)
	{
		if (pg_strncasecmp(tok, kw[i], len) == 0 && kw[i][len] == '\0')
			return true;
	}
	return false;
}

static void
rtpg_rewrite_expr_slot(rtpg_expr_callback_arg *cb,
		       int slot_id,
		       const char *raw_expr,
		       uint32_t numraster,
		       StringInfo sql)
{
	rtpg_expr_slot *slot = &cb->expr[slot_id];
	const char *p = raw_expr;
	bool multiband = (cb->mode == RTPG_EXPR_MODE_RASTERS);
	const char *scs = GetConfigOption("standard_conforming_strings", true, false);
	bool std_strings = (!scs || pg_strcasecmp(scs, "off") != 0);
	bool allow_bound = true;
	bool after_dot = false;

	initStringInfo(sql);
	appendStringInfoString(sql, "SELECT (");

	while (*p)
	{
		rtpg_expr_param_kind kind;
		uint32_t raster_idx = 0;
		int band_idx = 0;
		const char *end = NULL;
		size_t dlen = 0;

		/* Skip SQL single-line comments (--[^\n\r]*). */
		if (p[0] == '-' && p[1] == '-')
		{
			while (*p && *p != '\n' && *p != '\r')
			{
				appendStringInfoChar(sql, *p);
				p++;
			}
			if (*p == '\r' || *p == '\n')
			{
				appendStringInfoChar(sql, *p);
				p++;
				if (*p == '\n')
				{
					appendStringInfoChar(sql, *p);
					p++;
				}
			}
			else
				appendStringInfoChar(sql, '\n');
			continue;
		}

		/* Skip SQL block comments (slash-star ... star-slash), supporting nesting. */
		if (p[0] == '/' && p[1] == '*')
		{
			int depth = 1;
			appendStringInfoString(sql, "/*");
			p += 2;
			while (*p && depth > 0)
			{
				if (p[0] == '/' && p[1] == '*')
				{
					appendStringInfoString(sql, "/*");
					p += 2;
					depth++;
				}
				else if (p[0] == '*' && p[1] == '/')
				{
					appendStringInfoString(sql, "*/");
					p += 2;
					depth--;
				}
				else
				{
					appendStringInfoChar(sql, *p);
					p++;
				}
			}
			continue;
		}

		/* Skip SQL single-quoted string literals ('...' and E'...'), preserving escape mode across newline
		 * continuations. */
		if (((p[0] == 'E' || p[0] == 'e') && p[1] == '\'' &&
		     (p == raw_expr || !(isalnum((unsigned char)p[-1]) || p[-1] == '_' || p[-1] == '$' ||
					 (unsigned char)p[-1] >= 0x80))) ||
		    p[0] == '\'')
		{
			bool backslash_escapes = !std_strings;
			if (p[0] == 'E' || p[0] == 'e')
			{
				backslash_escapes = true;
				appendStringInfoChar(sql, *p);
				p++;
			}
			appendStringInfoChar(sql, *p);
			p++;
			while (*p)
			{
				if (backslash_escapes && *p == '\\')
				{
					appendStringInfoChar(sql, *p);
					p++;
					if (*p)
					{
						appendStringInfoChar(sql, *p);
						p++;
					}
				}
				else if (*p == '\'')
				{
					appendStringInfoChar(sql, *p);
					p++;
					if (*p == '\'')
					{
						appendStringInfoChar(sql, *p);
						p++;
					}
					else
					{
						const char *q = p;
						bool saw_newline = false;
						while (*q)
						{
							if (*q == '\n' || *q == '\r')
							{
								saw_newline = true;
								q++;
							}
							else if (*q == ' ' || *q == '\t' || *q == '\f' || *q == '\v')
								q++;
							else if (q[0] == '-' && q[1] == '-')
							{
								while (*q && *q != '\n' && *q != '\r')
									q++;
							}
							else
								break;
						}
						if (saw_newline && *q == '\'')
						{
							appendBinaryStringInfo(sql, p, (int)(q - p) + 1);
							p = q + 1;
						}
						else
							break;
					}
				}
				else
				{
					appendStringInfoChar(sql, *p);
					p++;
				}
			}
			allow_bound = false;
			after_dot = false;
			continue;
		}

		/* Skip double-quoted SQL identifiers ("..."). */
		if (*p == '"')
		{
			appendStringInfoChar(sql, *p);
			p++;
			while (*p)
			{
				if (*p == '"')
				{
					appendStringInfoChar(sql, *p);
					p++;
					if (*p == '"')
					{
						appendStringInfoChar(sql, *p);
						p++;
					}
					else
						break;
				}
				else
				{
					appendStringInfoChar(sql, *p);
					p++;
				}
			}
			allow_bound = false;
			after_dot = false;
			continue;
		}

		/* Skip dollar-quoted SQL strings ($$...$$ and $tag$...$tag$). */
		if (*p == '$' && rtpg_is_dollar_quote(raw_expr, p, &dlen))
		{
			const char *delim = p;
			appendBinaryStringInfo(sql, p, (int)dlen);
			p += dlen;
			while (*p)
			{
				if (*p == '$' && strncmp(p, delim, dlen) == 0)
				{
					appendBinaryStringInfo(sql, p, (int)dlen);
					p += dlen;
					break;
				}
				appendStringInfoChar(sql, *p);
				p++;
			}
			allow_bound = false;
			after_dot = false;
			continue;
		}

		if (*p == '[' && !((p[1] == 'p' || p[1] == 'P') && p[2] == '.' && !allow_bound) &&
		    rtpg_parse_placeholder(cb, p, numraster, &kind, &raster_idx, multiband ? &band_idx : NULL, &end))
		{
			uint32_t ref_idx = raster_idx;
			uint32_t param_no;
			if (multiband && kind == RTPG_EXPR_PARAM_VAL)
				ref_idx = rtpg_expr_intern_input(cb, raster_idx, band_idx);
			param_no = rtpg_expr_intern_param(slot, kind, ref_idx);
			if (kind == RTPG_EXPR_PARAM_BOUND)
				appendStringInfo(sql, "($%u)", param_no);
			else
				appendStringInfo(sql, "$%u", param_no);
			p = end;
			allow_bound = false;
			after_dot = false;
		}
		else if (isalpha((unsigned char)*p) || *p == '_' || (unsigned char)*p >= 0x80)
		{
			const char *start = p;
			p++;
			while (isalnum((unsigned char)*p) || *p == '_' || *p == '$' || (unsigned char)*p >= 0x80)
				p++;
			appendBinaryStringInfo(sql, start, (int)(p - start));
			allow_bound = !after_dot && rtpg_is_expr_preceding_keyword(start, (size_t)(p - start));
			after_dot = false;
		}
		else if (*p == '.')
		{
			appendStringInfoChar(sql, *p);
			p++;
			allow_bound = false;
			after_dot = true;
		}
		else if (isdigit((unsigned char)*p) || *p == ')' || *p == ']')
		{
			appendStringInfoChar(sql, *p);
			p++;
			allow_bound = false;
			after_dot = false;
		}
		else if (isspace((unsigned char)*p))
		{
			appendStringInfoChar(sql, *p);
			p++;
		}
		else
		{
			appendStringInfoChar(sql, *p);
			p++;
			allow_bound = true;
			after_dot = false;
		}
	}

	appendStringInfoString(sql, ")::double precision");
}

static void
rtpg_prepare_expr_slot(rtpg_expr_callback_arg *cb, int slot_id, int argpos, StringInfo sql)
{
	rtpg_expr_slot *slot = &cb->expr[slot_id];

	POSTGIS_RT_DEBUGF(3, "%s sql #%d: %s", cb->caller, argpos, sql->data);

	if (slot->nparams > 0)
	{
		Oid *argtype = palloc(sizeof(Oid) * slot->nparams);

		for (uint32_t i = 0; i < slot->nparams; i++)
		{
			rtpg_expr_param_kind kind = slot->params[i].kind;
			if (kind == RTPG_EXPR_PARAM_BOUND)
				argtype[i] = cb->bound_fields[slot->params[i].raster_idx].typid;
			else if (kind == RTPG_EXPR_PARAM_VAL)
				argtype[i] = FLOAT8OID;
			else
				argtype[i] = INT4OID;
		}

		slot->spi_plan = SPI_prepare(sql->data, (int)slot->nparams, argtype);
		pfree(sql->data);
		sql->data = NULL;
		if (slot->spi_plan == NULL)
		{
			pfree(argtype);
			rtpg_expr_error_cleanup(cb);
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
		int spi_result = SPI_execute(sql->data, TRUE, 0);
		Datum datum;
		bool isnull = false;

		pfree(sql->data);
		sql->data = NULL;
		if (spi_result != SPI_OK_SELECT || !SPI_tuptable || SPI_processed != 1)
		{
			rtpg_expr_error_cleanup(cb);
			if (cb->mode == RTPG_EXPR_MODE_LEGACY)
				elog(ERROR, "%s: Could not evaluate expression parameter %d", cb->caller, argpos);
			elog(ERROR, "%s: Could not evaluate expression %d", cb->caller, slot_id);
		}

		datum = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 1, &isnull);
		if (SPI_result == SPI_ERROR_NOATTRIBUTE)
		{
			SPI_freetuptable(SPI_tuptable);
			rtpg_expr_error_cleanup(cb);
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
	if (cb->expr)
	{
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
		if (cb->expr != cb->inline_expr)
			pfree(cb->expr);
		cb->expr = NULL;
	}
	if (cb->inputs)
	{
		pfree(cb->inputs);
		cb->inputs = NULL;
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
	rtpg_release_bound_tupdesc(cb);
	if (cb->params_td)
	{
		if ((Pointer)cb->params_td != cb->params_arg_ptr)
			pfree(cb->params_td);
		cb->params_td = NULL;
	}
	if (cb->bound_fields)
	{
		for (uint32_t i = 0; i < cb->nbound; i++)
			pfree(cb->bound_fields[i].name);
		pfree(cb->bound_fields);
		cb->bound_fields = NULL;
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

			if (cb->mode == RTPG_EXPR_MODE_LEGACY && arg->rasters == 1 &&
			    spec.kind != RTPG_EXPR_PARAM_BOUND && spec.raster_idx >= 1)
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
			case RTPG_EXPR_PARAM_BOUND:
				if (cb->bound_fields[spec.raster_idx].isnull)
				{
					cb->param_values[i] = (Datum)0;
					cb->param_nulls[i] = 'n';
				}
				else
					cb->param_values[i] = cb->bound_fields[spec.raster_idx].value;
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
	int64_t ox;
	int64_t oy;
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
		*isn = bc->hasnodata && (FLT_EQ((double)rv, bc->nd_f64) || FLT_EQ(rv, bc->nd_f32));
		return true;
	}
	case PT_64BF: {
		double rv = ((const double *)bc->data)[off];
		*val = rv;
		*isn = bc->hasnodata && FLT_EQ(rv, bc->nd_f64);
		return true;
	}
	default:
		return false;
	}
}

static inline Datum
rtpg_resolve_param_datum(rtpg_expr_param_spec spec,
			 const rtpg_expr_callback_arg *cb,
			 const rtpg_grid_band_cache *bands,
			 const double *src_vals,
			 const bool *src_nodata,
			 uint16_t x,
			 uint16_t y,
			 bool *isnull)
{
	*isnull = false;
	switch (spec.kind)
	{
	case RTPG_EXPR_PARAM_VAL:
		if (!src_nodata || !src_vals || src_nodata[spec.raster_idx])
		{
			*isnull = true;
			return (Datum)0;
		}
		return Float8GetDatum(src_vals[spec.raster_idx]);
	case RTPG_EXPR_PARAM_SRC_X: {
		int64_t ox = cb->raster_ox ? cb->raster_ox[spec.raster_idx] : bands[spec.raster_idx].ox;
		if (ox < (int64_t)x + 1 - PG_INT32_MAX || ox > (int64_t)x + 1 - PG_INT32_MIN)
			ereport(ERROR,
				(errcode(ERRCODE_NUMERIC_VALUE_OUT_OF_RANGE),
				 errmsg("%s: Raster %u source x coordinate out of int32 range",
					cb->caller,
					spec.raster_idx + 1)));
		return Int32GetDatum((int32)(((int64_t)x - ox) + 1));
	}
	case RTPG_EXPR_PARAM_SRC_Y: {
		int64_t oy = cb->raster_oy ? cb->raster_oy[spec.raster_idx] : bands[spec.raster_idx].oy;
		if (oy < (int64_t)y + 1 - PG_INT32_MAX || oy > (int64_t)y + 1 - PG_INT32_MIN)
			ereport(ERROR,
				(errcode(ERRCODE_NUMERIC_VALUE_OUT_OF_RANGE),
				 errmsg("%s: Raster %u source y coordinate out of int32 range",
					cb->caller,
					spec.raster_idx + 1)));
		return Int32GetDatum((int32)(((int64_t)y - oy) + 1));
	}
	case RTPG_EXPR_PARAM_DST_X:
		return Int32GetDatum((int32)x + 1);
	case RTPG_EXPR_PARAM_DST_Y:
		return Int32GetDatum((int32)y + 1);
	case RTPG_EXPR_PARAM_BOUND:
		if (cb->bound_fields[spec.raster_idx].isnull)
		{
			*isnull = true;
			return (Datum)0;
		}
		return cb->bound_fields[spec.raster_idx].value;
	}
	*isnull = true;
	return (Datum)0;
}

static inline void
rtpg_populate_params(const rtpg_expr_slot *slot,
		     const rtpg_expr_callback_arg *cb,
		     const rtpg_grid_band_cache *bands,
		     const double *src_vals,
		     const bool *src_nodata,
		     uint16_t x,
		     uint16_t y)
{
	ParamExternData *params = slot->fast.param_list->params;

	for (uint32_t i = 0; i < slot->nparams; i++)
	{
		bool isnull = false;
		params[i].value =
		    rtpg_resolve_param_datum(slot->params[i], cb, bands, src_vals, src_nodata, x, y, &isnull);
		params[i].isnull = isnull;
	}
}

static void
rtpg_populate_spi_params(const rtpg_expr_slot *slot,
			 const rtpg_expr_callback_arg *cb,
			 const rtpg_grid_band_cache *bands,
			 const double *src_vals,
			 const bool *src_nodata,
			 uint16_t x,
			 uint16_t y,
			 Datum *param_values,
			 char *param_nulls)
{
	for (uint32_t i = 0; i < slot->nparams; i++)
	{
		bool isnull = false;
		param_values[i] =
		    rtpg_resolve_param_datum(slot->params[i], cb, bands, src_vals, src_nodata, x, y, &isnull);
		param_nulls[i] = isnull ? 'n' : ' ';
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
			if (out_hasnodata && (FLT_EQ((double)fv, out_nodata) || FLT_EQ(fv, out_nd_f32)) &&
			    !FLT_EQ(out_val, out_nodata))
				break;
			((float *)out_data)[doff] = fv;
			if (!out_hasnodata || (!FLT_EQ((double)fv, out_nodata) && !FLT_EQ(fv, out_nd_f32)))
				*any_valid = true;
			else
				*need_nodata_scan = true;
			return true;
		}
		case PT_64BF:
			((double *)out_data)[doff] = out_val;
			if (!out_hasnodata || !FLT_EQ(out_val, out_nodata))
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
rtpg_read_grid_pixel_row(const rtpg_grid_band_cache *bands,
			 uint32_t ninputs,
			 const int *sy_row,
			 uint16_t x,
			 double *src_vals,
			 bool *src_nodata,
			 bool *any_missing_out)
{
	bool missing = false;

	for (uint32_t k = 0; k < ninputs; k++)
	{
		const rtpg_grid_band_cache *bc = &bands[k];
		int sy = sy_row[k];

		if (!bc->band || sy < 0 || sy >= bc->bh || bc->ox > (int64_t)x ||
		    bc->ox <= (int64_t)x - (int64_t)bc->bw)
		{
			src_vals[k] = 0.0;
			src_nodata[k] = true;
			missing = true;
		}
		else
		{
			int sx = (int)((int64_t)x - bc->ox);
			double v = 0.0;
			bool isn = false;

			if (!rtpg_read_band_pixel(bc, sx, sy, &v, &isn))
			{
				if (!rt_band_get_pixel(bc->band, sx, sy, &v, &isn))
					return false;
				isn = bc->hasnodata && isn;
			}
			src_vals[k] = v;
			src_nodata[k] = isn;
			missing |= isn;
		}
	}

	if (any_missing_out)
		*any_missing_out = missing;
	return true;
}

static bool
rtpg_expr_eval_grid(const rtpg_expr_callback_arg *cb,
		    rt_iterator itrset,
		    uint16_t itrcount,
		    uint32_t ninputs,
		    rt_extenttype extenttype,
		    rt_raster customextent,
		    int nbands,
		    const rt_pixtype *out_pt,
		    const int *out_hasnodata,
		    const double *req_nodata,
		    rt_raster *rtnraster)
{
	rt_raster_grid grid = NULL;
	rt_raster raster = NULL;
	uint16_t width, height;
	rt_band *out_bands = NULL;
	void **out_data = NULL;
	double *out_nodata = NULL;
	uint8_t *out_nd_u8 = NULL;
	uint16_t *out_nd_u16 = NULL;
	int16_t *out_nd_i16 = NULL;
	float *out_nd_f32 = NULL;
	bool *any_valid = NULL;
	bool *need_nodata_scan = NULL;
	rtpg_grid_band_cache *bands = NULL;
	double *strip_vals = NULL;
	bool *strip_nodata = NULL;
	int *sy_row = NULL;
	bool legacy_mode = (cb->mode != RTPG_EXPR_MODE_RASTERS);
	int null_error_band = -1;
	bool ok = true;

	*rtnraster = NULL;

	if (!rt_raster_grid_init(
		itrset, itrcount, extenttype, customextent, legacy_mode ? "rt_raster_iterator" : cb->caller, &grid))
		return false;

	if (!grid)
		return false;

	width = grid->width;
	height = grid->height;

	if (legacy_mode)
	{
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
				if (slot->params[p].kind == RTPG_EXPR_PARAM_BOUND)
					continue;
				if ((cb->mode == RTPG_EXPR_MODE_LEGACY && grid->count == 1 && ridx >= 1) ||
				    ((slot->params[p].kind == RTPG_EXPR_PARAM_SRC_X ||
				      slot->params[p].kind == RTPG_EXPR_PARAM_SRC_Y) &&
				     !grid->bands[ridx]))
				{
					rt_raster_grid_destroy(grid);
					return false;
				}
			}
		}
	}

	/* Check per-band and combined serialized size against PostgreSQL MaxAllocSize upfront. */
	{
		size_t total_size = 64;
		for (int b = 0; b < nbands; b++)
		{
			int pixbytes = rt_pixtype_size_for(cb->caller, out_pt[b]);
			size_t band_bytes = 0;
			size_t overhead;

			if (pixbytes < 1 ||
			    !rt_band_data_size(cb->caller, width, height, pixbytes, MaxAllocSize, &band_bytes))
			{
				rt_raster_grid_destroy(grid);
				return false;
			}
			overhead = 2 * rt_util_size_from_signed(pixbytes);
			if (!rt_util_size_add(&total_size, overhead, MaxAllocSize) ||
			    !rt_util_size_add(&total_size, band_bytes, MaxAllocSize) ||
			    !rt_util_size_add(&total_size, (8 - total_size % 8) % 8, MaxAllocSize))
			{
				rt_raster_grid_destroy(grid);
				if (!legacy_mode)
					ereport(
					    ERROR,
					    (errcode(ERRCODE_PROGRAM_LIMIT_EXCEEDED),
					     errmsg("%s: Output raster size exceeds maximum allocation", cb->caller)));
				return false;
			}
		}
	}

	raster = rt_raster_clone(grid->extent, 0);
	if (!raster)
	{
		rt_raster_grid_destroy(grid);
		return false;
	}

	out_bands = palloc0(sizeof(rt_band) * nbands);
	out_data = palloc0(sizeof(void *) * nbands);
	out_nodata = palloc0(sizeof(double) * nbands);
	out_nd_u8 = palloc0(sizeof(uint8_t) * nbands);
	out_nd_u16 = palloc0(sizeof(uint16_t) * nbands);
	out_nd_i16 = palloc0(sizeof(int16_t) * nbands);
	out_nd_f32 = palloc0(sizeof(float) * nbands);
	any_valid = palloc0(sizeof(bool) * nbands);
	need_nodata_scan = palloc0(sizeof(bool) * nbands);

	for (int b = 0; b < nbands; b++)
	{
		int band_idx = rt_raster_generate_new_band(
		    raster, out_pt[b], out_hasnodata[b] ? req_nodata[b] : 0.0, out_hasnodata[b], req_nodata[b], b);
		if (band_idx < 0)
		{
			ok = false;
			break;
		}
		out_bands[b] = rt_raster_get_band(raster, band_idx);
		if (!rt_band_is_offline(out_bands[b]))
			out_data[b] = rt_band_get_data(out_bands[b]);
		if (out_hasnodata[b])
		{
			double nd = req_nodata[b];
			rt_band_get_nodata(out_bands[b], &nd);
			out_nodata[b] = nd;
			out_nd_u8[b] = rt_util_clamp_to_8BUI(nd);
			out_nd_u16[b] = rt_util_clamp_to_16BUI(nd);
			out_nd_i16[b] = rt_util_clamp_to_16BSI(nd);
			out_nd_f32[b] = rt_util_clamp_to_32F(nd);
		}
	}

	if (ok)
	{
		bands = rtpg_grid_band_cache_init(grid);
		if (ninputs > 0)
		{
			strip_vals = palloc(sizeof(double) * ninputs * RTPG_EXPR_STRIP);
			strip_nodata = palloc(sizeof(bool) * ninputs * RTPG_EXPR_STRIP);
			sy_row = palloc(sizeof(int) * ninputs);
		}
	}

	for (uint32_t y = 0; ok && y < height; y++)
	{
		for (uint32_t k = 0; k < ninputs; k++)
		{
			const rtpg_grid_band_cache *bc = &bands[k];
			sy_row[k] = (bc->band && bc->oy <= (int64_t)y && bc->oy > (int64_t)y - (int64_t)bc->bh)
					? (int)((int64_t)y - bc->oy)
					: -1;
		}

		for (uint32_t x0 = 0; ok && x0 < width; x0 += RTPG_EXPR_STRIP)
		{
			uint32_t n = (width - x0 < RTPG_EXPR_STRIP) ? (width - x0) : RTPG_EXPR_STRIP;
			MemoryContext oldctx = CurrentMemoryContext;
			bool row_missing[RTPG_EXPR_STRIP];

			CHECK_FOR_INTERRUPTS();

			for (uint32_t j = 0; j < n; j++)
			{
				row_missing[j] = false;
				if (ninputs > 0 && !rtpg_read_grid_pixel_row(bands,
									     ninputs,
									     sy_row,
									     (uint16_t)(x0 + j),
									     &strip_vals[(size_t)j * ninputs],
									     &strip_nodata[(size_t)j * ninputs],
									     &row_missing[j]))
				{
					ok = false;
					break;
				}
			}

			for (int b = 0; ok && b < nbands; b++)
			{
				const rtpg_expr_slot *slot = legacy_mode ? NULL : &cb->expr[b];
				double out_vals[RTPG_EXPR_STRIP];
				bool out_nulls[RTPG_EXPR_STRIP];

				if (legacy_mode)
				{
					bool switched_ctx = false;

					if (cb->econtext)
					{
						MemoryContextSwitchTo(cb->econtext->ecxt_per_tuple_memory);
						switched_ctx = true;
					}
					for (uint32_t j = 0; j < n; j++)
					{
						const double *sv = &strip_vals[(size_t)j * ninputs];
						const bool *sn = &strip_nodata[(size_t)j * ninputs];
						bool has_fallback = false;
						double fallback_val = 0.0;
						int slot_id = rtpg_select_expr_slot(cb,
										    sn[0],
										    ninputs > 1 ? sn[1] : false,
										    row_missing[j],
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
							const rtpg_expr_slot *lslot = &cb->expr[slot_id];
							Datum datum;
							bool isnull = false;

							rtpg_populate_params(
							    lslot, cb, bands, sv, sn, (uint16_t)(x0 + j), (uint16_t)y);
							cb->econtext->ecxt_param_list_info = lslot->fast.param_list;
							datum =
							    ExecEvalExpr(lslot->fast.expr_state, cb->econtext, &isnull);
							out_nulls[j] = isnull && !has_fallback;
							out_vals[j] = isnull ? (has_fallback ? fallback_val : 0.0)
									     : DatumGetFloat8(datum);
						}
					}
					if (switched_ctx)
					{
						MemoryContextSwitchTo(oldctx);
						ResetExprContext(cb->econtext);
					}
				}
				else if (slot->hasval)
				{
					for (uint32_t j = 0; j < n; j++)
					{
						out_vals[j] = slot->val;
						out_nulls[j] = false;
					}
				}
				else if (slot->spi_plan == NULL)
				{
					for (uint32_t j = 0; j < n; j++)
					{
						out_vals[j] = 0.0;
						out_nulls[j] = true;
					}
				}
				else if (slot->fast.expr_state != NULL)
				{
					bool switched_ctx = false;

					if (cb->econtext)
					{
						MemoryContextSwitchTo(cb->econtext->ecxt_per_tuple_memory);
						cb->econtext->ecxt_param_list_info = slot->fast.param_list;
						switched_ctx = true;
					}
					for (uint32_t j = 0; j < n; j++)
					{
						Datum datum;
						bool isnull = false;
						const double *sv =
						    ninputs > 0 ? &strip_vals[(size_t)j * ninputs] : NULL;
						const bool *sn =
						    ninputs > 0 ? &strip_nodata[(size_t)j * ninputs] : NULL;

						rtpg_populate_params(
						    slot, cb, bands, sv, sn, (uint16_t)(x0 + j), (uint16_t)y);
						datum = ExecEvalExpr(slot->fast.expr_state, cb->econtext, &isnull);
						out_nulls[j] = isnull;
						out_vals[j] = isnull ? 0.0 : DatumGetFloat8(datum);
					}
					if (switched_ctx)
					{
						MemoryContextSwitchTo(oldctx);
						ResetExprContext(cb->econtext);
					}
				}
				else
				{
					for (uint32_t j = 0; j < n; j++)
					{
						double val = 0.0;
						bool isnull = false;
						const double *sv =
						    ninputs > 0 ? &strip_vals[(size_t)j * ninputs] : NULL;
						const bool *sn =
						    ninputs > 0 ? &strip_nodata[(size_t)j * ninputs] : NULL;

						rtpg_populate_spi_params(slot,
									 cb,
									 bands,
									 sv,
									 sn,
									 (uint16_t)(x0 + j),
									 (uint16_t)y,
									 cb->param_values,
									 cb->param_nulls);
						if (!rtpg_expr_eval(slot->spi_plan,
								    NULL,
								    NULL,
								    cb->param_values,
								    cb->param_nulls,
								    slot->nparams,
								    &val,
								    &isnull,
								    cb->caller,
								    b))
						{
							ok = false;
							break;
						}
						out_nulls[j] = isnull;
						out_vals[j] = isnull ? 0.0 : val;
					}
				}

				for (uint32_t j = 0; ok && j < n; j++)
				{
					uint16_t x = (uint16_t)(x0 + j);

					if (out_nulls[j])
					{
						if (!out_hasnodata[b])
						{
							if (legacy_mode && row_missing[j])
							{
								ok = false;
								break;
							}
							null_error_band = b;
							ok = false;
							break;
						}
						if (isnan(out_nodata[b]) ||
						    (FLT_EQ(out_nodata[b], 0.0) && out_nodata[b] != 0.0))
						{
							if (!rt_band_set_pixel(
								out_bands[b], x, (uint16_t)y, out_nodata[b], NULL))
							{
								ok = false;
								break;
							}
							need_nodata_scan[b] = true;
						}
						continue;
					}

					if (!rtpg_write_band_pixel(out_bands[b],
								   out_pt[b],
								   out_data[b],
								   width,
								   x,
								   (uint16_t)y,
								   out_vals[j],
								   out_hasnodata[b],
								   out_nodata[b],
								   out_nd_u8[b],
								   out_nd_u16[b],
								   out_nd_i16[b],
								   out_nd_f32[b],
								   &any_valid[b],
								   &need_nodata_scan[b]))
					{
						ok = false;
						break;
					}
				}
			}
		}
	}

	if (ok)
	{
		for (int b = 0; b < nbands; b++)
		{
			if (any_valid[b])
				rt_band_set_isnodata_flag(out_bands[b], 0);
			else if (!need_nodata_scan[b] && out_hasnodata[b])
				rt_band_set_isnodata_flag(out_bands[b], 1);
		}
		*rtnraster = raster;
	}
	else
		rt_raster_destroy_with_bands(raster);

	if (sy_row)
		pfree(sy_row);
	if (strip_vals)
		pfree(strip_vals);
	if (strip_nodata)
		pfree(strip_nodata);
	if (bands)
		pfree(bands);
	pfree(out_bands);
	pfree(out_data);
	pfree(out_nodata);
	pfree(out_nd_u8);
	pfree(out_nd_u16);
	pfree(out_nd_i16);
	pfree(out_nd_f32);
	pfree(any_valid);
	pfree(need_nodata_scan);
	rt_raster_grid_destroy(grid);

	if (null_error_band >= 0)
	{
		if (legacy_mode)
			elog(ERROR, "%s: Expression returned NULL but output raster has no NODATA value", cb->caller);
		elog(ERROR,
		     "%s: Expression returned NULL but output band %d has no NODATA value",
		     cb->caller,
		     null_error_band + 1);
	}

	return ok;
}

static void
rtpg_destroy_bandarg_and_free_inputs(FunctionCallInfo fcinfo,
				     rtpg_nmapalgebra_arg bandarg,
				     bool from_rasters,
				     const int *rast_pos)
{
	rt_pgraster *saved[2] = {NULL, NULL};
	uint32_t n = (from_rasters && bandarg) ? bandarg->numraster : 0;

	for (uint32_t i = 0; i < n && i < 2; i++)
		saved[i] = bandarg->pgraster[i];

	rtpg_nmapalgebra_arg_destroy(bandarg);

	for (uint32_t i = 0; i < n && i < 2; i++)
	{
		if (saved[i] && (i == 0 || saved[i] != saved[0]) && (Pointer)saved[i] != PG_GETARG_POINTER(rast_pos[i]))
			pfree(saved[i]);
	}
}

static rtpg_nmapalgebra_arg
rtpg_nmapalgebra_build_bandarg_from_rasters(FunctionCallInfo fcinfo,
					    uint32_t nrasters,
					    const int *rast_pos,
					    const int *band_pos,
					    uint32_t *allnull,
					    uint32_t *allempty,
					    uint32_t *noband)
{
	rtpg_nmapalgebra_arg arg = rtpg_nmapalgebra_arg_init();

	*allnull = 0;
	*allempty = 0;
	*noband = 0;

	arg->numraster = nrasters;
	arg->pgraster = palloc0(sizeof(rt_pgraster *) * nrasters);
	arg->raster = palloc0(sizeof(rt_raster) * nrasters);
	arg->isempty = palloc0(sizeof(uint8_t) * nrasters);
	arg->ownsdata = palloc0(sizeof(uint8_t) * nrasters);
	arg->nband = palloc0(sizeof(int) * nrasters);
	arg->hasband = palloc0(sizeof(uint8_t) * nrasters);
	arg->mask = palloc0(sizeof(struct rt_mask_t));

	for (uint32_t i = 0; i < nrasters; i++)
	{
		int nband;
		bool reused = false;

		if (PG_ARGISNULL(rast_pos[i]))
		{
			elog(NOTICE,
			     "First argument (nband) of rastbandarg at index %u is NULL. Assuming NULL raster",
			     i);
			arg->isempty[i] = 1;
			(*allnull)++;
			(*allempty)++;
			(*noband)++;
			continue;
		}

		arg->pgraster[i] = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(rast_pos[i]));

		for (uint32_t j = 0; j < i; j++)
		{
			if (!arg->isempty[j] && arg->pgraster[i] == arg->pgraster[j])
			{
				arg->raster[i] = arg->raster[j];
				reused = true;
				break;
			}
		}

		if (!reused)
		{
			arg->raster[i] = rt_raster_deserialize(arg->pgraster[i], FALSE);
			if (arg->raster[i] == NULL)
			{
				rtpg_destroy_bandarg_and_free_inputs(fcinfo, arg, true, rast_pos);
				elog(ERROR,
				     "rtpg_nmapalgebra_rastbandarg_process: Could not deserialize raster at index %u",
				     i);
			}
			arg->ownsdata[i] = 1;
		}

		arg->isempty[i] = rt_raster_is_empty(arg->raster[i]);
		if (arg->isempty[i])
		{
			(*allempty)++;
			(*noband)++;
			continue;
		}

		if (band_pos[i] < 0)
			nband = 1;
		else if (PG_ARGISNULL(band_pos[i]))
		{
			nband = 1;
			elog(NOTICE,
			     "First argument (nband) of rastbandarg at index %u is NULL. Assuming nband = %d",
			     i,
			     nband);
		}
		else
			nband = PG_GETARG_INT32(band_pos[i]);

		if (nband < 1)
		{
			rtpg_destroy_bandarg_and_free_inputs(fcinfo, arg, true, rast_pos);
			elog(
			    ERROR,
			    "rtpg_nmapalgebra_rastbandarg_process: Band number provided for rastbandarg at index %u must be greater than zero (1-based)",
			    i);
		}

		arg->nband[i] = nband - 1;
		arg->hasband[i] = rt_raster_has_band(arg->raster[i], arg->nband[i]);
		if (!arg->hasband[i])
			(*noband)++;
	}

	return arg;
}

static Datum
rtpg_expr_run(FunctionCallInfo fcinfo,
	      rtpg_expr_mode mode,
	      const char *caller,
	      bool from_rasters,
	      uint32_t nrasters,
	      const int *rast_pos,
	      const int *band_pos,
	      int pixtype_arg,
	      int extent_arg,
	      int nodatanodata_arg,
	      int fixed_nodataval_arg,
	      int params_arg,
	      int exprcount,
	      const int *exprpos)
{
	MemoryContext mainMemCtx = CurrentMemoryContext;
	rtpg_nmapalgebra_arg bandarg = NULL;
	rtpg_expr_callback_arg cb;
	StringInfoData *sqls = NULL;
	bool *has_sql = NULL;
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

	if (from_rasters)
		bandarg = rtpg_nmapalgebra_build_bandarg_from_rasters(
		    fcinfo, nrasters, rast_pos, band_pos, &allnull, &allempty, &noband);
	else
	{
		if (PG_ARGISNULL(0))
			PG_RETURN_NULL();

		bandarg = rtpg_nmapalgebra_arg_init();
		if (!rtpg_nmapalgebra_rastbandarg_process(
			bandarg, PG_GETARG_ARRAYTYPE_P(0), &allnull, &allempty, &noband))
		{
			rtpg_nmapalgebra_arg_destroy(bandarg);
			elog(ERROR, "%s: Could not process rastbandarg", caller);
			PG_RETURN_NULL();
		}
	}

	if (allnull == bandarg->numraster)
	{
		elog(NOTICE, "All input rasters are NULL. Returning NULL");
		rtpg_destroy_bandarg_and_free_inputs(fcinfo, bandarg, from_rasters, rast_pos);
		PG_RETURN_NULL();
	}

	active_numraster = (mode == RTPG_EXPR_MODE_LEGACY && bandarg->numraster > 1) ? 2 : bandarg->numraster;

	if (pixtype_arg >= 0 && !PG_ARGISNULL(pixtype_arg))
	{
		char *pixtypename = text_to_cstring(PG_GETARG_TEXT_P(pixtype_arg));
		bandarg->pixtype = rt_pixtype_index_from_name(pixtypename);
		if (bandarg->pixtype == PT_END)
		{
			rtpg_destroy_bandarg_and_free_inputs(fcinfo, bandarg, from_rasters, rast_pos);
			elog(ERROR, "%s: Invalid pixel type: %s", caller, pixtypename);
			PG_RETURN_NULL();
		}
		pfree(pixtypename);
	}

	default_extent = (mode == RTPG_EXPR_MODE_LEGACY && active_numraster > 1) ? ET_INTERSECTION : ET_FIRST;
	bandarg->extenttype = rtpg_parse_extenttype_nocustom(
	    extent_arg < 0 || PG_ARGISNULL(extent_arg),
	    (extent_arg < 0 || PG_ARGISNULL(extent_arg)) ? NULL : PG_GETARG_TEXT_P(extent_arg),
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
		rtpg_destroy_bandarg_and_free_inputs(fcinfo, bandarg, from_rasters, rast_pos);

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
	cb.expr = cb.inline_expr;
	cb.hasnodata = bandarg->hasnodata;
	cb.numraster = active_numraster;
	cb.cleanup_fcinfo = fcinfo;
	cb.cleanup_bandarg = bandarg;
	cb.cleanup_from_rasters = from_rasters;
	cb.cleanup_rast_pos = rast_pos;

	if (nodatanodata_arg >= 0 && !PG_ARGISNULL(nodatanodata_arg))
	{
		cb.nodatanodata.hasval = 1;
		cb.nodatanodata.val = PG_GETARG_FLOAT8(nodatanodata_arg);
	}
	if (fixed_nodataval_arg >= 0 && !PG_ARGISNULL(fixed_nodataval_arg))
	{
		cb.expr[1].hasval = 1;
		cb.expr[1].val = PG_GETARG_FLOAT8(fixed_nodataval_arg);
	}

	rtpg_init_bound_params(fcinfo, params_arg, &cb);

	sqls = palloc0(sizeof(StringInfoData) * exprcount);
	has_sql = palloc0(sizeof(bool) * exprcount);
	for (int s = 0; s < exprcount; s++)
	{
		int argpos = exprpos[s];
		if (argpos >= 0 && !PG_ARGISNULL(argpos))
		{
			char *expr = text_to_cstring(PG_GETARG_TEXT_P(argpos));
			rtpg_rewrite_expr_slot(&cb, s, expr, active_numraster, &sqls[s]);
			has_sql[s] = true;
			pfree(expr);
		}
	}
	rtpg_release_bound_tupdesc(&cb);

	if (SPI_connect() != SPI_OK_CONNECT)
	{
		for (int s = 0; s < exprcount; s++)
		{
			if (sqls[s].data)
				pfree(sqls[s].data);
		}
		pfree(sqls);
		pfree(has_sql);
		cb.cleanup_bandarg = NULL;
		rtpg_expr_destroy(&cb);
		rtpg_destroy_bandarg_and_free_inputs(fcinfo, bandarg, from_rasters, rast_pos);
		elog(ERROR, "%s: Could not connect to the SPI manager", caller);
		PG_RETURN_NULL();
	}

	for (int s = 0; s < exprcount; s++)
	{
		if (has_sql[s])
			rtpg_prepare_expr_slot(&cb, s, exprpos[s], &sqls[s]);
		if (cb.expr[s].nparams > max_params)
			max_params = cb.expr[s].nparams;
		all_fast = all_fast && rtpg_expr_slot_fast_ready(&cb.expr[s]);
	}
	pfree(sqls);
	pfree(has_sql);

	if (max_params > 0)
	{
		cb.param_values = palloc(sizeof(Datum) * max_params);
		cb.param_nulls = palloc(sizeof(char) * max_params);
	}

	itrset = rtpg_build_itrset(bandarg, active_numraster);

	if (all_fast && rtpg_expr_eval_grid(&cb,
					    itrset,
					    (uint16_t)active_numraster,
					    active_numraster,
					    bandarg->extenttype,
					    NULL,
					    1,
					    &bandarg->pixtype,
					    &bandarg->hasnodata,
					    &bandarg->nodataval,
					    &raster))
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
	cb.cleanup_bandarg = NULL;
	rtpg_expr_destroy(&cb);
	rtpg_destroy_bandarg_and_free_inputs(fcinfo, bandarg, from_rasters, rast_pos);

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
 * _ST_MapAlgebra(rastbandarg[], expression, pixeltype, extenttype, nodata1expr, nodata2expr, nodatanodataval, params)
 * and direct 1/2-raster public overloads:
 *   ST_MapAlgebra(rast, nband, pixeltype, expression, nodataval, params)
 *   ST_MapAlgebra(rast, pixeltype, expression, nodataval, params)
 *   ST_MapAlgebra(rast1, band1, rast2, band2, expression, pixeltype, extenttype, nodata1expr, nodata2expr,
 * nodatanodataval, params)
 *   ST_MapAlgebra(rast1, rast2, expression, pixeltype, extenttype, nodata1expr, nodata2expr, nodatanodataval, params)
 */
PG_FUNCTION_INFO_V1(RASTER_nMapAlgebraExpr);
Datum
RASTER_nMapAlgebraExpr(PG_FUNCTION_ARGS)
{
	Oid arg0 = rtpg_fn_argtype(fcinfo, 0);

	if (arg0 != InvalidOid && get_element_type(arg0) == InvalidOid)
	{
		Oid arg1 = rtpg_fn_argtype(fcinfo, 1);

		if (arg1 == arg0)
		{
			static const int rast_pos[2] = {0, 1};
			static const int band_pos[2] = {-1, -1};
			static const int exprpos[3] = {2, 5, 6};
			int params_arg = (PG_NARGS() > 8) ? 8 : -1;
			return rtpg_expr_run(fcinfo,
					     RTPG_EXPR_MODE_LEGACY,
					     "RASTER_nMapAlgebraExpr",
					     true,
					     2,
					     rast_pos,
					     band_pos,
					     3,
					     4,
					     7,
					     -1,
					     params_arg,
					     3,
					     exprpos);
		}
		if (arg1 == INT4OID && PG_NARGS() > 6)
		{
			static const int rast_pos[2] = {0, 2};
			static const int band_pos[2] = {1, 3};
			static const int exprpos[3] = {4, 7, 8};
			int params_arg = (PG_NARGS() > 10) ? 10 : -1;
			return rtpg_expr_run(fcinfo,
					     RTPG_EXPR_MODE_LEGACY,
					     "RASTER_nMapAlgebraExpr",
					     true,
					     2,
					     rast_pos,
					     band_pos,
					     5,
					     6,
					     9,
					     -1,
					     params_arg,
					     3,
					     exprpos);
		}
		if (arg1 == INT4OID)
		{
			static const int rast_pos[1] = {0};
			static const int band_pos[1] = {1};
			static const int exprpos[3] = {3, -1, -1};
			int params_arg = (PG_NARGS() > 5) ? 5 : -1;
			return rtpg_expr_run(fcinfo,
					     RTPG_EXPR_MODE_LEGACY,
					     "RASTER_nMapAlgebraExpr",
					     true,
					     1,
					     rast_pos,
					     band_pos,
					     2,
					     -1,
					     -1,
					     4,
					     params_arg,
					     3,
					     exprpos);
		}
		else
		{
			static const int rast_pos[1] = {0};
			static const int band_pos[1] = {-1};
			static const int exprpos[3] = {2, -1, -1};
			int params_arg = (PG_NARGS() > 4) ? 4 : -1;
			return rtpg_expr_run(fcinfo,
					     RTPG_EXPR_MODE_LEGACY,
					     "RASTER_nMapAlgebraExpr",
					     true,
					     1,
					     rast_pos,
					     band_pos,
					     1,
					     -1,
					     -1,
					     3,
					     params_arg,
					     3,
					     exprpos);
		}
	}

	{
		static const int exprpos[3] = {1, 4, 5};
		int params_arg = (PG_NARGS() > 7) ? 7 : -1;
		return rtpg_expr_run(fcinfo,
				     RTPG_EXPR_MODE_LEGACY,
				     "RASTER_nMapAlgebraExpr",
				     false,
				     0,
				     NULL,
				     NULL,
				     2,
				     3,
				     6,
				     -1,
				     params_arg,
				     3,
				     exprpos);
	}
}

/*
 * ST_MapAlgebra(rastbandarg[], pixeltype, expression, extenttype, nodataexpr, params)
 */
PG_FUNCTION_INFO_V1(RASTER_nMapAlgebraMultiExpr);
Datum
RASTER_nMapAlgebraMultiExpr(PG_FUNCTION_ARGS)
{
	static const int exprpos[2] = {2, 4};
	int params_arg = (PG_NARGS() > 5) ? 5 : -1;
	return rtpg_expr_run(fcinfo,
			     RTPG_EXPR_MODE_MULTI,
			     "RASTER_nMapAlgebraMultiExpr",
			     false,
			     0,
			     NULL,
			     NULL,
			     1,
			     3,
			     -1,
			     -1,
			     params_arg,
			     2,
			     exprpos);
}

static void
rtpg_raster_array_destroy(rtpg_raster_array *ra)
{
	if (!ra->rasters)
		return;
	for (uint32_t i = 0; i < ra->num_rasts; i++)
		if (ra->owns[i] && ra->rasters[i])
			rt_raster_destroy_with_bands(ra->rasters[i]);
	pfree(ra->pgrasters);
	pfree(ra->rasters);
	pfree(ra->owns);
	pfree(ra->isempty);
	pfree(ra->nbands);
	pfree(ra->ox);
	pfree(ra->oy);
	memset(ra, 0, sizeof(*ra));
}

static bool
rtpg_deserialize_raster_array(ArrayType *array, const char *caller, bool allow_empty, rtpg_raster_array *out)
{
	Oid etype;
	int16 typlen;
	bool typbyval;
	char typalign;
	Datum *elems = NULL;
	bool *nulls = NULL;
	int nelems = 0;

	memset(out, 0, sizeof(*out));

	if (ARR_NDIM(array) > 1)
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("%s: Input raster array must be one-dimensional", caller)));

	etype = ARR_ELEMTYPE(array);
	get_typlenbyvalalign(etype, &typlen, &typbyval, &typalign);
	deconstruct_array(array, etype, typlen, typbyval, typalign, &elems, &nulls, &nelems);

	if (nelems <= 0)
	{
		pfree(elems);
		pfree(nulls);
		if (allow_empty)
			return false;
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("%s: Input raster array must not be empty", caller)));
	}
	if ((uint32_t)nelems > UINT16_MAX)
	{
		pfree(elems);
		pfree(nulls);
		ereport(ERROR,
			(errcode(ERRCODE_PROGRAM_LIMIT_EXCEEDED),
			 errmsg("%s: Too many rasters (%d > %u)", caller, nelems, UINT16_MAX)));
	}

	out->num_rasts = (uint32_t)nelems;
	out->pgrasters = palloc0(sizeof(rt_pgraster *) * out->num_rasts);
	out->rasters = palloc0(sizeof(rt_raster) * out->num_rasts);
	out->owns = palloc0(sizeof(uint8_t) * out->num_rasts);
	out->isempty = palloc0(sizeof(uint8_t) * out->num_rasts);
	out->nbands = palloc0(sizeof(uint16_t) * out->num_rasts);
	out->ox = palloc0(sizeof(int64_t) * out->num_rasts);
	out->oy = palloc0(sizeof(int64_t) * out->num_rasts);

	{
		uint32_t *ht = NULL;
		uint32_t ht_mask = 0;

		if (out->num_rasts > 16)
		{
			uint32_t ht_cap = 32;
			while (ht_cap < out->num_rasts * 2)
				ht_cap *= 2;
			ht = palloc0(sizeof(uint32_t) * ht_cap);
			ht_mask = ht_cap - 1;
		}

		for (uint32_t i = 0; i < out->num_rasts; i++)
		{
			uint32_t ht_slot = 0;

			if (nulls[i])
			{
				out->isempty[i] = 1;
				out->allnull++;
				out->allempty++;
				continue;
			}

			out->pgrasters[i] = (rt_pgraster *)PG_DETOAST_DATUM(elems[i]);
			if (ht)
			{
				uint64_t h = (uint64_t)(uintptr_t)out->pgrasters[i];
				h ^= h >> 33;
				h *= 0xff51afd7ed558ccdULL;
				h ^= h >> 33;
				h *= 0xc4ceb9fe1a85ec53ULL;
				h ^= h >> 33;
				ht_slot = (uint32_t)(h & ht_mask);
				while (ht[ht_slot] != 0)
				{
					uint32_t j = ht[ht_slot] - 1;
					if (out->pgrasters[j] == out->pgrasters[i])
					{
						out->rasters[i] = out->rasters[j];
						break;
					}
					ht_slot = (ht_slot + 1) & ht_mask;
				}
			}
			else
			{
				for (uint32_t j = 0; j < i; j++)
				{
					if (out->pgrasters[j] == out->pgrasters[i])
					{
						out->rasters[i] = out->rasters[j];
						break;
					}
				}
			}

			if (out->rasters[i] == NULL)
			{
				out->rasters[i] = rt_raster_deserialize(out->pgrasters[i], FALSE);
				if (out->rasters[i] == NULL)
					elog(ERROR, "%s: Could not deserialize raster at index %u", caller, i + 1);
				out->owns[i] = 1;
				if (ht)
					ht[ht_slot] = i + 1;
			}

			out->isempty[i] = rt_raster_is_empty(out->rasters[i]) ? 1 : 0;
			if (out->isempty[i])
			{
				out->allempty++;
				continue;
			}

			out->nbands[i] = rt_raster_get_num_bands(out->rasters[i]);
			if (!out->first_nonempty)
			{
				out->first_nonempty = out->rasters[i];
				out->first_nonempty_idx = i;
			}
			else if (out->rasters[i] != out->first_nonempty)
			{
				if (!rt_raster_same_alignment(out->first_nonempty, out->rasters[i], NULL))
					ereport(
					    ERROR,
					    (errcode(ERRCODE_INVALID_PARAMETER_VALUE),
					     errmsg("%s: The set of rasters provided do not have the same alignment",
						    caller)));
				if ((rt_raster_get_x_scale(out->first_nonempty) < 0) !=
					(rt_raster_get_x_scale(out->rasters[i]) < 0) ||
				    (rt_raster_get_y_scale(out->first_nonempty) < 0) !=
					(rt_raster_get_y_scale(out->rasters[i]) < 0))
					ereport(ERROR,
						(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
						 errmsg("%s: Input rasters have opposite scale orientation", caller)));
			}
		}

		if (ht)
			pfree(ht);
	}

	pfree(elems);
	pfree(nulls);
	return true;
}

static bool
rtpg_resolve_rasters_extent(rtpg_raster_array *ra,
			    rt_extenttype extenttype,
			    const char *caller,
			    rt_raster *extent_out,
			    bool *return_null_out,
			    bool *return_empty_out)
{
	rt_raster extent = NULL;

	*extent_out = NULL;
	*return_null_out = false;
	*return_empty_out = false;

	if (extenttype == ET_FIRST || extenttype == ET_SECOND || extenttype == ET_LAST)
	{
		uint32_t ext_idx = 0;
		if (extenttype == ET_SECOND)
			ext_idx = (ra->num_rasts > 1) ? 1 : 0;
		else if (extenttype == ET_LAST)
			ext_idx = ra->num_rasts - 1;

		if (ra->rasters[ext_idx] == NULL)
		{
			*return_null_out = true;
			return true;
		}
		if (ra->isempty[ext_idx])
		{
			*extent_out = rt_raster_clone(ra->rasters[ext_idx], 0);
			if (!*extent_out)
				return false;
			*return_empty_out = true;
			return true;
		}
		extent = rt_raster_clone(ra->rasters[ext_idx], 0);
		if (!extent)
			return false;
	}
	else
	{
		extent = rt_raster_clone(ra->first_nonempty, 0);
		if (!extent)
			return false;

		for (uint32_t i = 0; i < ra->num_rasts; i++)
		{
			rt_raster next = NULL;
			bool ok;

			if (!ra->rasters[i] || ra->isempty[i] || ra->rasters[i] == ra->first_nonempty)
				continue;

			ok = rt_raster_from_two_rasters(extent, ra->rasters[i], extenttype, &next, NULL);
			rt_raster_destroy(extent);
			if (!ok || !next)
				return false;
			if (rt_raster_is_empty(next))
			{
				*extent_out = next;
				*return_empty_out = true;
				return true;
			}
			extent = next;
		}
	}

	/* Compute per-raster pixel offsets relative to the resolved output extent (independent of bands/NODATA). */
	for (uint32_t i = 0; i < ra->num_rasts; i++)
	{
		double offset[4] = {0.0};
		rt_raster tmp = NULL;

		if (!ra->rasters[i] || ra->isempty[i])
			continue;
		if (!rt_raster_from_two_rasters(extent, ra->rasters[i], ET_FIRST, &tmp, offset))
		{
			rt_raster_destroy(extent);
			ereport(
			    ERROR,
			    (errcode(ERRCODE_INTERNAL_ERROR), errmsg("%s: Could not compute raster offsets", caller)));
		}
		if (tmp)
			rt_raster_destroy(tmp);
		if (!isfinite(offset[2]) || offset[2] < (double)INT64_MIN || offset[2] >= -(double)INT64_MIN ||
		    !isfinite(offset[3]) || offset[3] < (double)INT64_MIN || offset[3] >= -(double)INT64_MIN)
		{
			rt_raster_destroy(extent);
			ereport(ERROR,
				(errcode(ERRCODE_NUMERIC_VALUE_OUT_OF_RANGE),
				 errmsg("%s: Raster offset out of range", caller)));
		}
		ra->ox[i] = (int64_t)offset[2];
		ra->oy[i] = (int64_t)offset[3];
	}

	*extent_out = extent;
	return true;
}

static void
rtpg_parse_pixtype_arg(FunctionCallInfo fcinfo, int argidx, int nbands, rt_pixtype *out_pt)
{
	Oid argtype = get_fn_expr_argtype(fcinfo->flinfo, argidx);

	for (int b = 0; b < nbands; b++)
		out_pt[b] = PT_END;

	if (PG_ARGISNULL(argidx))
		return;

	if (argtype == TEXTARRAYOID)
	{
		ArrayType *arr = PG_GETARG_ARRAYTYPE_P(argidx);
		Oid etype = ARR_ELEMTYPE(arr);
		int16 typlen;
		bool typbyval;
		char typalign;
		Datum *elems = NULL;
		bool *nulls = NULL;
		int nelems = 0;

		if (ARR_NDIM(arr) > 1)
			ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("RASTER_nMapAlgebraRasters: pixeltype array must be one-dimensional")));

		get_typlenbyvalalign(etype, &typlen, &typbyval, &typalign);
		deconstruct_array(arr, etype, typlen, typbyval, typalign, &elems, &nulls, &nelems);
		if (nelems != 1 && nelems != nbands)
		{
			pfree(elems);
			pfree(nulls);
			ereport(
			    ERROR,
			    (errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			     errmsg(
				 "RASTER_nMapAlgebraRasters: pixeltype array length (%d) must be 1 or match expression count (%d)",
				 nelems,
				 nbands)));
		}

		for (int i = 0; i < nelems; i++)
		{
			rt_pixtype pt = PT_END;
			if (!nulls[i])
			{
				char *name = text_to_cstring(DatumGetTextPP(elems[i]));
				pt = rt_pixtype_index_from_name(name);
				if (pt == PT_END)
					ereport(ERROR,
						(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
						 errmsg("RASTER_nMapAlgebraRasters: Invalid pixel type: %s", name)));
				pfree(name);
			}
			out_pt[i] = pt;
		}
		if (nelems == 1)
		{
			for (int b = 1; b < nbands; b++)
				out_pt[b] = out_pt[0];
		}

		pfree(elems);
		pfree(nulls);
	}
	else
	{
		char *name = text_to_cstring(PG_GETARG_TEXT_P(argidx));
		rt_pixtype pt = rt_pixtype_index_from_name(name);
		if (pt == PT_END)
			ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("RASTER_nMapAlgebraRasters: Invalid pixel type: %s", name)));
		pfree(name);
		for (int b = 0; b < nbands; b++)
			out_pt[b] = pt;
	}
}

static void
rtpg_parse_nodataval_arg(FunctionCallInfo fcinfo, int argidx, int nbands, int *out_hasnodata, double *out_nodata)
{
	ArrayType *arr;
	Oid etype;
	int16 typlen;
	bool typbyval;
	char typalign;
	Datum *elems = NULL;
	bool *nulls = NULL;
	int nelems = 0;

	for (int b = 0; b < nbands; b++)
	{
		out_hasnodata[b] = 0;
		out_nodata[b] = 0.0;
	}

	if (PG_ARGISNULL(argidx))
		return;

	arr = PG_GETARG_ARRAYTYPE_P(argidx);
	if (ARR_NDIM(arr) > 1)
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("RASTER_nMapAlgebraRasters: nodataval array must be one-dimensional")));

	etype = ARR_ELEMTYPE(arr);
	get_typlenbyvalalign(etype, &typlen, &typbyval, &typalign);
	deconstruct_array(arr, etype, typlen, typbyval, typalign, &elems, &nulls, &nelems);
	if (nelems != 1 && nelems != nbands)
	{
		pfree(elems);
		pfree(nulls);
		ereport(
		    ERROR,
		    (errcode(ERRCODE_INVALID_PARAMETER_VALUE),
		     errmsg(
			 "RASTER_nMapAlgebraRasters: nodataval array length (%d) must be 1 or match expression count (%d)",
			 nelems,
			 nbands)));
	}

	for (int i = 0; i < nelems; i++)
	{
		if (!nulls[i])
		{
			out_hasnodata[i] = 1;
			out_nodata[i] = DatumGetFloat8(elems[i]);
		}
	}
	if (nelems == 1)
	{
		for (int b = 1; b < nbands; b++)
		{
			out_hasnodata[b] = out_hasnodata[0];
			out_nodata[b] = out_nodata[0];
		}
	}

	pfree(elems);
	pfree(nulls);
}

/*
 * ST_MapAlgebra(rasts raster[], pixeltype text | text[], expression text[] | text, nodataval double precision[] |
 * double precision, extenttype text, params record)
 */
PG_FUNCTION_INFO_V1(RASTER_nMapAlgebraRasters);
Datum
RASTER_nMapAlgebraRasters(PG_FUNCTION_ARGS)
{
	MemoryContext mainMemCtx = CurrentMemoryContext;
	int params_arg = (PG_NARGS() > 5) ? 5 : -1;
	bool scalar_expr = (rtpg_fn_argtype(fcinfo, 2) == TEXTOID);
	int nbands = 0;
	char **expr_strs = NULL;
	rt_pixtype *out_pt = NULL;
	int *out_hasnodata = NULL;
	double *out_nodata = NULL;
	rt_extenttype extenttype;
	rtpg_raster_array ra;
	rtpg_expr_callback_arg cb;
	StringInfoData *sqls = NULL;
	rt_iterator itrset = NULL;
	uint16_t itrcount = 0;
	uint32_t max_params = 0;
	rt_raster resolved_extent = NULL;
	bool return_null = false;
	bool return_empty = false;
	rt_raster out_rast = NULL;
	rt_pgraster *pgrtn = NULL;
	bool success = false;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	if (scalar_expr)
	{
		if (PG_ARGISNULL(2))
			ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("RASTER_nMapAlgebraRasters: expression[1] cannot be NULL")));
		nbands = 1;
		expr_strs = palloc(sizeof(char *));
		expr_strs[0] = text_to_cstring(PG_GETARG_TEXT_PP(2));
	}
	else
	{
		ArrayType *expr_arr;
		Oid expr_etype;
		int16 expr_typlen;
		bool expr_typbyval;
		char expr_typalign;
		Datum *expr_elems = NULL;
		bool *expr_nulls = NULL;

		if (PG_ARGISNULL(2))
			ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("RASTER_nMapAlgebraRasters: expression array cannot be NULL")));

		expr_arr = PG_GETARG_ARRAYTYPE_P(2);
		if (ARR_NDIM(expr_arr) > 1)
			ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("RASTER_nMapAlgebraRasters: expression array must be one-dimensional")));

		expr_etype = ARR_ELEMTYPE(expr_arr);
		get_typlenbyvalalign(expr_etype, &expr_typlen, &expr_typbyval, &expr_typalign);
		deconstruct_array(
		    expr_arr, expr_etype, expr_typlen, expr_typbyval, expr_typalign, &expr_elems, &expr_nulls, &nbands);
		if (nbands <= 0 || nbands > UINT16_MAX)
		{
			pfree(expr_elems);
			pfree(expr_nulls);
			ereport(
			    ERROR,
			    (errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			     errmsg(
				 "RASTER_nMapAlgebraRasters: expression array must contain between 1 and %u elements",
				 UINT16_MAX)));
		}

		expr_strs = palloc(sizeof(char *) * nbands);
		for (int b = 0; b < nbands; b++)
		{
			if (expr_nulls[b])
				ereport(ERROR,
					(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
					 errmsg("RASTER_nMapAlgebraRasters: expression[%d] cannot be NULL", b + 1)));
			expr_strs[b] = text_to_cstring(DatumGetTextPP(expr_elems[b]));
		}
		pfree(expr_elems);
		pfree(expr_nulls);
	}

	out_pt = palloc(sizeof(rt_pixtype) * nbands);
	out_hasnodata = palloc(sizeof(int) * nbands);
	out_nodata = palloc(sizeof(double) * nbands);
	rtpg_parse_pixtype_arg(fcinfo, 1, nbands, out_pt);
	if (scalar_expr)
	{
		if (!PG_ARGISNULL(3))
		{
			out_hasnodata[0] = 1;
			out_nodata[0] = PG_GETARG_FLOAT8(3);
		}
		else
		{
			out_hasnodata[0] = 0;
			out_nodata[0] = 0.0;
		}
	}
	else
		rtpg_parse_nodataval_arg(fcinfo, 3, nbands, out_hasnodata, out_nodata);

	rtpg_deserialize_raster_array(PG_GETARG_ARRAYTYPE_P(0), "RASTER_nMapAlgebraRasters", false, &ra);

	extenttype = rtpg_parse_extenttype_nocustom(
	    PG_ARGISNULL(4), PG_ARGISNULL(4) ? NULL : PG_GETARG_TEXT_P(4), ET_FIRST, ra.num_rasts);

	if (ra.allnull == ra.num_rasts)
	{
		elog(NOTICE, "All input rasters are NULL. Returning NULL");
		rtpg_raster_array_destroy(&ra);
		PG_RETURN_NULL();
	}

	if (ra.allempty == ra.num_rasts)
	{
		elog(NOTICE, "All input rasters are empty. Returning empty raster");
		rtpg_raster_array_destroy(&ra);
		out_rast = rt_raster_new(0, 0);
		if (!out_rast)
			elog(ERROR, "RASTER_nMapAlgebraRasters: Could not create empty raster");
		pgrtn = rt_raster_serialize(out_rast);
		rt_raster_destroy(out_rast);
		if (!pgrtn)
			PG_RETURN_NULL();
		SET_VARSIZE(pgrtn, pgrtn->size);
		PG_RETURN_POINTER(pgrtn);
	}

	/* Resolve default pixeltypes (PT_END) from reference raster before compilation. */
	{
		uint32_t ref_idx = 0;
		if (extenttype == ET_LAST)
			ref_idx = ra.num_rasts - 1;
		else if (extenttype == ET_SECOND && ra.num_rasts > 1)
			ref_idx = 1;

		if (ra.isempty[ref_idx] || ra.nbands[ref_idx] == 0)
		{
			for (uint32_t i = 0; i < ra.num_rasts; i++)
			{
				if (!ra.isempty[i] && ra.nbands[i] > 0)
				{
					ref_idx = i;
					break;
				}
			}
		}

		for (int b = 0; b < nbands; b++)
		{
			if (out_pt[b] == PT_END)
			{
				int src_b;
				if (ra.isempty[ref_idx] || ra.nbands[ref_idx] == 0)
					ereport(
					    ERROR,
					    (errcode(ERRCODE_INVALID_PARAMETER_VALUE),
					     errmsg(
						 "RASTER_nMapAlgebraRasters: pixeltype must be specified when input rasters have no bands")));
				src_b = (b < ra.nbands[ref_idx]) ? b : 0;
				out_pt[b] = rt_band_get_pixtype(rt_raster_get_band(ra.rasters[ref_idx], src_b));
			}
		}
	}

	memset(&cb, 0, sizeof(cb));
	cb.mode = RTPG_EXPR_MODE_RASTERS;
	cb.caller = "RASTER_nMapAlgebraRasters";
	cb.exprcount = nbands;
	cb.expr = palloc0(sizeof(rtpg_expr_slot) * nbands);
	cb.numraster = ra.num_rasts;
	cb.rasts_nbands = ra.nbands;
	cb.raster_ox = ra.ox;
	cb.raster_oy = ra.oy;
	cb.cleanup_ra = &ra;

	rtpg_init_bound_params(fcinfo, params_arg, &cb);

	sqls = palloc0(sizeof(StringInfoData) * nbands);
	for (int b = 0; b < nbands; b++)
	{
		rtpg_rewrite_expr_slot(&cb, b, expr_strs[b], ra.num_rasts, &sqls[b]);
		pfree(expr_strs[b]);
	}
	pfree(expr_strs);
	rtpg_release_bound_tupdesc(&cb);

	if (SPI_connect() != SPI_OK_CONNECT)
	{
		for (int b = 0; b < nbands; b++)
		{
			if (sqls[b].data)
				pfree(sqls[b].data);
		}
		pfree(sqls);
		cb.cleanup_ra = NULL;
		rtpg_expr_destroy(&cb);
		rtpg_raster_array_destroy(&ra);
		elog(ERROR, "RASTER_nMapAlgebraRasters: Could not connect to the SPI manager");
	}

	for (int b = 0; b < nbands; b++)
	{
		rtpg_prepare_expr_slot(&cb, b, b, &sqls[b]);
		if (cb.expr[b].nparams > max_params)
			max_params = cb.expr[b].nparams;
	}
	pfree(sqls);

	if (cb.ninputs > UINT16_MAX)
	{
		uint32_t ninputs = cb.ninputs;
		rtpg_expr_destroy(&cb);
		rtpg_raster_array_destroy(&ra);
		SPI_finish();
		ereport(ERROR,
			(errcode(ERRCODE_PROGRAM_LIMIT_EXCEEDED),
			 errmsg("RASTER_nMapAlgebraRasters: Too many referenced raster bands (%u > %u)",
				ninputs,
				UINT16_MAX)));
	}

	if (max_params > 0)
	{
		cb.param_values = palloc(sizeof(Datum) * max_params);
		cb.param_nulls = palloc(sizeof(char) * max_params);
	}

	if (!rtpg_resolve_rasters_extent(
		&ra, extenttype, "RASTER_nMapAlgebraRasters", &resolved_extent, &return_null, &return_empty))
	{
		rtpg_expr_destroy(&cb);
		rtpg_raster_array_destroy(&ra);
		SPI_finish();
		elog(ERROR, "RASTER_nMapAlgebraRasters: Could not resolve output extent");
	}

	if (return_null || return_empty)
	{
		rtpg_expr_destroy(&cb);
		rtpg_raster_array_destroy(&ra);
		pfree(out_pt);
		pfree(out_hasnodata);
		pfree(out_nodata);
		if (return_null)
		{
			if (resolved_extent)
				rt_raster_destroy(resolved_extent);
			SPI_finish();
			PG_RETURN_NULL();
		}
		MemoryContextSwitchTo(mainMemCtx);
		out_rast = resolved_extent ? resolved_extent : rt_raster_new(0, 0);
		if (!out_rast)
		{
			SPI_finish();
			elog(ERROR, "RASTER_nMapAlgebraRasters: Could not create empty raster");
		}
		if (!resolved_extent)
			rt_raster_set_scale(out_rast, 0, 0);
		pgrtn = rt_raster_serialize(out_rast);
		rt_raster_destroy(out_rast);
		SPI_finish();
		if (!pgrtn)
			PG_RETURN_NULL();
		SET_VARSIZE(pgrtn, pgrtn->size);
		PG_RETURN_POINTER(pgrtn);
	}

	if (cb.ninputs > 0)
	{
		itrcount = (uint16_t)cb.ninputs;
		itrset = palloc(sizeof(struct rt_iterator_t) * itrcount);
		for (uint32_t k = 0; k < cb.ninputs; k++)
		{
			itrset[k].raster = ra.rasters[cb.inputs[k].raster_idx];
			itrset[k].nband = cb.inputs[k].band_idx;
			itrset[k].nbnodata = 1;
		}
	}
	else
	{
		/* Purely constant expressions: anchor extent on first non-empty raster's band 1. */
		itrcount = 1;
		itrset = palloc(sizeof(struct rt_iterator_t));
		itrset[0].raster = ra.first_nonempty;
		itrset[0].nband = 0;
		itrset[0].nbnodata = 1;
	}

	success = rtpg_expr_eval_grid(&cb,
				      itrset,
				      itrcount,
				      cb.ninputs,
				      ET_CUSTOM,
				      resolved_extent,
				      nbands,
				      out_pt,
				      out_hasnodata,
				      out_nodata,
				      &out_rast);

	rt_raster_destroy(resolved_extent);
	pfree(itrset);
	rtpg_expr_destroy(&cb);
	rtpg_raster_array_destroy(&ra);
	pfree(out_pt);
	pfree(out_hasnodata);
	pfree(out_nodata);

	if (!success)
	{
		SPI_finish();
		elog(ERROR, "RASTER_nMapAlgebraRasters: Could not run multi-band map algebra");
	}
	if (out_rast == NULL)
	{
		SPI_finish();
		PG_RETURN_NULL();
	}

	MemoryContextSwitchTo(mainMemCtx);
	pgrtn = rt_raster_serialize(out_rast);
	rt_raster_destroy_with_bands(out_rast);
	SPI_finish();

	if (!pgrtn)
		PG_RETURN_NULL();

	SET_VARSIZE(pgrtn, pgrtn->size);
	PG_RETURN_POINTER(pgrtn);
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

static rtpg_nmapalgebra_arg
rtpg_pixeltable_expand_rasters(ArrayType *array, rt_extenttype extenttype, rt_raster *resolved_extent_out)
{
	rtpg_raster_array ra;
	rt_raster resolved_extent = NULL;
	bool return_null = false;
	bool return_empty = false;
	uint32_t total_bands = 0;
	rtpg_nmapalgebra_arg bandarg;
	uint32_t k = 0;

	*resolved_extent_out = NULL;

	if (!rtpg_deserialize_raster_array(array, "RASTER_pixelTableRasters", true, &ra))
		return NULL;

	if (ra.allnull == ra.num_rasts || ra.allempty == ra.num_rasts)
	{
		rtpg_raster_array_destroy(&ra);
		return NULL;
	}

	for (uint32_t i = 0; i < ra.num_rasts; i++)
	{
		uint32_t nb;

		if (ra.isempty[i])
			continue;
		nb = (uint32_t)ra.nbands[i];
		if (total_bands > (uint32_t)UINT16_MAX - nb)
		{
			uint32_t over = total_bands + nb;
			rtpg_raster_array_destroy(&ra);
			ereport(ERROR,
				(errcode(ERRCODE_PROGRAM_LIMIT_EXCEEDED),
				 errmsg("RASTER_pixelTableRasters: Too many bands (%u > %u)", over, UINT16_MAX)));
		}
		total_bands += nb;
	}

	if (total_bands == 0 ||
	    !rtpg_resolve_rasters_extent(
		&ra, extenttype, "RASTER_pixelTableRasters", &resolved_extent, &return_null, &return_empty) ||
	    return_null || return_empty)
	{
		if (resolved_extent)
			rt_raster_destroy(resolved_extent);
		rtpg_raster_array_destroy(&ra);
		return NULL;
	}

	bandarg = rtpg_nmapalgebra_arg_init();
	bandarg->numraster = total_bands;
	bandarg->pgraster = palloc(sizeof(rt_pgraster *) * total_bands);
	bandarg->raster = palloc(sizeof(rt_raster) * total_bands);
	bandarg->isempty = palloc(sizeof(uint8_t) * total_bands);
	bandarg->ownsdata = palloc(sizeof(uint8_t) * total_bands);
	bandarg->nband = palloc(sizeof(int) * total_bands);
	bandarg->hasband = palloc(sizeof(uint8_t) * total_bands);

	for (uint32_t i = 0; i < ra.num_rasts; i++)
	{
		bool transferred_owner = false;
		if (ra.isempty[i] || ra.nbands[i] == 0)
		{
			if (ra.owns[i] && ra.rasters[i])
				rt_raster_destroy_with_bands(ra.rasters[i]);
			ra.owns[i] = 0;
			continue;
		}
		for (uint16_t b = 0; b < ra.nbands[i]; b++)
		{
			bandarg->pgraster[k] = ra.pgrasters[i];
			bandarg->raster[k] = ra.rasters[i];
			bandarg->isempty[k] = 0;
			bandarg->ownsdata[k] = (ra.owns[i] && !transferred_owner) ? 1 : 0;
			transferred_owner = true;
			bandarg->nband[k] = (int)b;
			bandarg->hasband[k] = 1;
			k++;
		}
		ra.owns[i] = 0;
	}

	rtpg_raster_array_destroy(&ra);
	*resolved_extent_out = resolved_extent;
	return bandarg;
}

static bool
rtpg_pixeltable_init_srf(FunctionCallInfo fcinfo, FuncCallContext *funcctx, bool from_rasters)
{
	rtpg_nmapalgebra_arg bandarg = NULL;
	rt_iterator itrset = NULL;
	rt_raster_grid grid = NULL;
	rt_raster customextent = NULL;
	rt_extenttype extenttype = ET_INTERSECTION;
	bool exclude_nodata = true;
	TupleDesc tupdesc;
	rtpg_pixeltable_state *state;

	if (PG_ARGISNULL(0))
		return false;

	if (from_rasters)
	{
		extenttype = rtpg_parse_extenttype_nocustom(
		    PG_ARGISNULL(1), PG_ARGISNULL(1) ? NULL : PG_GETARG_TEXT_P(1), ET_INTERSECTION, 2);
		bandarg = rtpg_pixeltable_expand_rasters(PG_GETARG_ARRAYTYPE_P(0), extenttype, &customextent);
		if (!bandarg)
			return false;
	}
	else
	{
		uint32_t allnull = 0;
		uint32_t allempty = 0;
		uint32_t noband = 0;

		bandarg = rtpg_nmapalgebra_arg_init();
		if (!rtpg_nmapalgebra_rastbandarg_process_ext(
			bandarg, PG_GETARG_ARRAYTYPE_P(0), true, &allnull, &allempty, &noband))
		{
			rtpg_nmapalgebra_arg_destroy(bandarg);
			elog(ERROR, "RASTER_pixelTable: Could not process rastbandarg");
		}

		if (bandarg->numraster == 0 || allnull == bandarg->numraster || allempty == bandarg->numraster ||
		    noband == bandarg->numraster)
		{
			rtpg_nmapalgebra_arg_destroy(bandarg);
			return false;
		}

		extenttype = rtpg_parse_extenttype_nocustom(
		    PG_ARGISNULL(1), PG_ARGISNULL(1) ? NULL : PG_GETARG_TEXT_P(1), ET_INTERSECTION, bandarg->numraster);
	}

	if (!PG_ARGISNULL(2))
		exclude_nodata = PG_GETARG_BOOL(2);

	itrset = rtpg_build_itrset(bandarg, bandarg->numraster);

	if (!rt_raster_grid_init(itrset,
				 (uint16_t)bandarg->numraster,
				 from_rasters ? ET_CUSTOM : extenttype,
				 customextent,
				 "rt_raster_grid_init",
				 &grid))
	{
		if (customextent)
			rt_raster_destroy(customextent);
		pfree(itrset);
		rtpg_nmapalgebra_arg_destroy(bandarg);
		elog(ERROR,
		     "%s: Could not initialize pixel grid",
		     from_rasters ? "RASTER_pixelTableRasters" : "RASTER_pixelTable");
	}
	if (customextent)
		rt_raster_destroy(customextent);
	pfree(itrset);

	if (grid == NULL || grid->width == 0 || grid->height == 0)
	{
		rt_raster_grid_destroy(grid);
		rtpg_nmapalgebra_arg_destroy(bandarg);
		return false;
	}

	if (get_call_result_type(fcinfo, NULL, &tupdesc) != TYPEFUNC_COMPOSITE)
	{
		rt_raster_grid_destroy(grid);
		rtpg_nmapalgebra_arg_destroy(bandarg);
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
	/* Pre-load out-db bands inside multi_call_memory_ctx so buffers survive across SRF rows. */
	for (uint32_t k = 0; k < grid->count; k++)
	{
		if (state->bands[k].band && state->bands[k].offline)
		{
			void *offdata = rt_band_get_data(state->bands[k].band);
			if (!offdata)
			{
				pfree(state->bands);
				pfree(state);
				rt_raster_grid_destroy(grid);
				rtpg_nmapalgebra_arg_destroy(bandarg);
				elog(ERROR,
				     "%s: Could not load out-db band data",
				     from_rasters ? "RASTER_pixelTableRasters" : "RASTER_pixelTable");
			}
			state->bands[k].data = offdata;
		}
	}
	state->exclude_nodata = exclude_nodata;
	state->cur_x = 0;
	state->cur_y = 0;
	state->elem_values = palloc(sizeof(Datum) * grid->count);
	state->elem_nulls = palloc(sizeof(bool) * grid->count);
	get_typlenbyvalalign(FLOAT8OID, &state->f8_typlen, &state->f8_typbyval, &state->f8_typalign);
	funcctx->user_fctx = state;
	return true;
}

static Datum
rtpg_pixeltable_srf(FunctionCallInfo fcinfo, bool from_rasters)
{
	FuncCallContext *funcctx;
	rtpg_pixeltable_state *state;

	if (SRF_IS_FIRSTCALL())
	{
		MemoryContext oldcontext;
		bool initialized;

		funcctx = SRF_FIRSTCALL_INIT();
		oldcontext = MemoryContextSwitchTo(funcctx->multi_call_memory_ctx);
		initialized = rtpg_pixeltable_init_srf(fcinfo, funcctx, from_rasters);
		MemoryContextSwitchTo(oldcontext);

		if (!initialized)
			SRF_RETURN_DONE(funcctx);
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
				if (bc->ox > (int64_t)_x || bc->ox <= (int64_t)_x - (int64_t)bc->bw ||
				    bc->oy > (int64_t)_y || bc->oy <= (int64_t)_y - (int64_t)bc->bh)
					isnodata = true;
				else
				{
					int sx = (int)((int64_t)_x - bc->ox);
					int sy = (int)((int64_t)_y - bc->oy);
					if (!rtpg_read_band_pixel(bc, sx, sy, &val, &isnodata))
					{
						bool band_nodata = false;
						if (!rt_band_get_pixel(bc->band, sx, sy, &val, &band_nodata))
							elog(
							    ERROR,
							    "RASTER_pixelTable: Could not get pixel (%d, %d) of input %u",
							    sx + 1,
							    sy + 1,
							    i + 1);
						isnodata = bc->hasnodata && band_nodata;
					}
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

/*
 * ST_PixelTable(rastbandarg[], extenttype, exclude_nodata_value)
 * Returns TABLE(x integer, y integer, vals double precision[])
 */
PG_FUNCTION_INFO_V1(RASTER_pixelTable);
Datum
RASTER_pixelTable(PG_FUNCTION_ARGS)
{ return rtpg_pixeltable_srf(fcinfo, false); }

/*
 * ST_PixelTable(rasts raster[], extenttype, exclude_nodata_value)
 * Returns TABLE(x integer, y integer, vals double precision[])
 */
PG_FUNCTION_INFO_V1(RASTER_pixelTableRasters);
Datum
RASTER_pixelTableRasters(PG_FUNCTION_ARGS)
{ return rtpg_pixeltable_srf(fcinfo, true); }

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

#ifndef RTPG_MAPALGEBRA_INTERNAL_H_INCLUDED
#define RTPG_MAPALGEBRA_INTERNAL_H_INCLUDED

#include <executor/executor.h>
#include <executor/spi.h>
#include <nodes/params.h>
#include <utils/array.h>
#include <utils/plancache.h>

#include "rtpostgis.h"

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wgnu-variable-sized-type-not-at-end"
#endif

typedef struct {
	Oid ufc_noid;
	Oid ufc_rettype;
	FmgrInfo ufl_info;
	int hasnodata;
	/* copied from LOCAL_FCINFO in fmgr.h */
	union {
		FunctionCallInfoBaseData fcinfo;
		char fcinfo_data[SizeForFunctionCallInfo(3)];
	} ufc_info_data;
	FunctionCallInfo ufc_info;
	ArrayType *empty_userargs;
	rt_mask origin_mask;
} rtpg_nmapalgebra_callback_arg;

#if defined(__clang__)
#pragma clang diagnostic pop
#endif

typedef struct rtpg_nmapalgebra_arg_t *rtpg_nmapalgebra_arg;
struct rtpg_nmapalgebra_arg_t {
	uint32_t numraster;
	rt_pgraster **pgraster;
	rt_raster *raster;
	uint8_t *isempty;
	uint8_t *ownsdata;
	int *nband;
	uint8_t *hasband;

	rt_pixtype pixtype;
	int hasnodata;
	double nodataval;

	int distance[2];

	rt_extenttype extenttype;
	rt_pgraster *pgcextent;
	rt_raster cextent;
	rt_mask mask;

	rtpg_nmapalgebra_callback_arg callback;
};

rtpg_nmapalgebra_arg rtpg_nmapalgebra_arg_init(void);
void rtpg_nmapalgebra_arg_destroy(rtpg_nmapalgebra_arg arg);
int rtpg_nmapalgebra_rastbandarg_process_ext(rtpg_nmapalgebra_arg arg,
					     ArrayType *array,
					     bool allow_empty,
					     uint32_t *allnull,
					     uint32_t *allempty,
					     uint32_t *noband);
int rtpg_nmapalgebra_rastbandarg_process(rtpg_nmapalgebra_arg arg,
					 ArrayType *array,
					 uint32_t *allnull,
					 uint32_t *allempty,
					 uint32_t *noband);
void rtpg_nmapalgebra_ref_band_props_n(rtpg_nmapalgebra_arg arg, uint32_t numraster);
void rtpg_nmapalgebra_ref_band_props(rtpg_nmapalgebra_arg arg);

typedef struct {
	CachedPlan *cplan;
	ParamListInfo param_list;
	ExprState *expr_state;
} rtpg_expr_fast_plan;

bool rtpg_expr_fast_init(SPIPlanPtr spi_plan, uint32_t argcount, const Oid *argtype, rtpg_expr_fast_plan *fast);
void rtpg_expr_fast_destroy(rtpg_expr_fast_plan *fast);
bool rtpg_expr_eval(SPIPlanPtr plan,
		    const rtpg_expr_fast_plan *fast,
		    ExprContext *econtext,
		    Datum *values,
		    const char *nulls,
		    uint32_t argcount,
		    double *value,
		    bool *isnull,
		    const char *caller,
		    int plan_id);

#endif /* RTPG_MAPALGEBRA_INTERNAL_H_INCLUDED */

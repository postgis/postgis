/*
 *
 * WKTRaster - Raster Types for PostGIS
 *
 * Copyright (C) 2011-2013 Regents of the University of California
 *   <bkpark@ucdavis.edu>
 * Copyright (C) 2010-2011 Jorge Arevalo <jorge.arevalo@deimos-space.com>
 * Copyright (C) 2010-2011 David Zwarg <dzwarg@azavea.com>
 * Copyright (C) 2009-2011 Pierre Racine <pierre.racine@sbf.ulaval.ca>
 * Copyright (C) 2009-2011 Mateusz Loskot <mateusz@loskot.net>
 * Copyright (C) 2008-2009 Sandro Santilli <strk@kbt.io>
 * Copyright (C) 2013 Nathaniel Hunter Clay <clay.nathaniel@gmail.com>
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

#include <assert.h>

#include <postgres.h> /* for palloc */
#include <float.h>
#include <gmp.h>
#include <fmgr.h>
#include <funcapi.h>
#include <miscadmin.h> /* for CHECK_FOR_INTERRUPTS */
#include <executor/spi.h>
#include <lib/stringinfo.h>
#include <nodes/bitmapset.h>
#include <nodes/nodeFuncs.h> /* for exprType */
#include <nodes/params.h>
#include <nodes/plannodes.h>
#include <optimizer/clauses.h> /* for contain_subplans */
#include <utils/lsyscache.h>   /* for get_typlenbyvalalign */
#include <utils/array.h>       /* for ArrayType */
#include <utils/builtins.h>    /* for cstring_to_text */
#include <utils/float.h>       /* for float8in */
#include <utils/fmgrprotos.h>  /* for exact arithmetic on distant line endpoints */
#include <utils/plancache.h>
#include <utils/snapmgr.h>
#include <catalog/pg_type.h>   /* for INT2OID, INT4OID, FLOAT4OID, FLOAT8OID and TEXTOID */
#include <executor/executor.h> /* for GetAttributeByName */

#include "../../postgis_config.h"
#include "lwgeom_pg.h"

#include "rtpostgis.h"
#include "rtpg_internal.h"

/* n-raster MapAlgebra & convolution filters */
Datum RASTER_nMapAlgebra(PG_FUNCTION_ARGS);
Datum RASTER_nMapAlgebraExpr(PG_FUNCTION_ARGS);
Datum RASTER_convolution(PG_FUNCTION_ARGS);
Datum RASTER_blur(PG_FUNCTION_ARGS);
Datum RASTER_sharpen(PG_FUNCTION_ARGS);
Datum RASTER_edgeDetect(PG_FUNCTION_ARGS);

/* raster union aggregate */
Datum RASTER_union_transfn(PG_FUNCTION_ARGS);
Datum RASTER_union_combinefn(PG_FUNCTION_ARGS);
Datum RASTER_union_serialfn(PG_FUNCTION_ARGS);
Datum RASTER_union_deserialfn(PG_FUNCTION_ARGS);
Datum RASTER_union_finalfn(PG_FUNCTION_ARGS);

/* raster clip */
Datum RASTER_clip(PG_FUNCTION_ARGS);
Datum RASTER_clip_geom_array(PG_FUNCTION_ARGS);

/* reclassify specified bands of a raster */
Datum RASTER_reclass(PG_FUNCTION_ARGS);
Datum RASTER_reclass_exact(PG_FUNCTION_ARGS);
Datum RASTER_reclass_grayscale(PG_FUNCTION_ARGS);

/* apply colormap to specified band of a raster */
Datum RASTER_colorMap(PG_FUNCTION_ARGS);

/* one-raster MapAlgebra */
Datum RASTER_mapAlgebraExpr(PG_FUNCTION_ARGS);
Datum RASTER_mapAlgebraFct(PG_FUNCTION_ARGS);

/* one-raster neighborhood MapAlgebra */
Datum RASTER_mapAlgebraFctNgb(PG_FUNCTION_ARGS);
Datum RASTER_sum4ma(PG_FUNCTION_ARGS);

/* two-raster MapAlgebra */
Datum RASTER_mapAlgebra2(PG_FUNCTION_ARGS);

/* ---------------------------------------------------------------- */
/*  n-raster MapAlgebra                                             */
/* ---------------------------------------------------------------- */

/*
 * Neighborhood callback for one-raster map algebra that implements ST_Sum4ma.
 * The callback receives the moving-window values as a PostgreSQL float8 array
 * and returns their sum.  NULL cells follow the historical PL/pgSQL contract:
 * a NULL nodata mode makes the result NULL, "ignore" skips NULL cells, and any
 * other mode is interpreted as the numeric replacement value.  The replacement
 * mode is cast only when a NULL cell is actually encountered so wrapper-provided
 * modes such as "NULL" and "value" remain valid for all-non-NULL windows.
 */
PG_FUNCTION_INFO_V1(RASTER_sum4ma);
Datum
RASTER_sum4ma(PG_FUNCTION_ARGS)
{
	ArrayType *matrix;
	Datum *values;
	bool *nulls;
	int nitems;
	int i;
	double sum = 0;
	char *nodatamode = NULL;
	bool ignore_nodata = false;
	bool has_nodata_replacement = false;
	double nodata_replacement = 0;

	if (PG_ARGISNULL(0))
		ereport(
		    ERROR,
		    (errcode(ERRCODE_NULL_VALUE_NOT_ALLOWED), errmsg("st_sum4ma: matrix argument must not be NULL")));

	if (!PG_ARGISNULL(1))
	{
		nodatamode = text_to_cstring(PG_GETARG_TEXT_PP(1));
		if (strcmp(nodatamode, "ignore") == 0)
			ignore_nodata = true;
	}

	matrix = PG_GETARG_ARRAYTYPE_P(0);
	if (ARR_NDIM(matrix) < 2)
		ereport(ERROR,
			(errcode(ERRCODE_ARRAY_SUBSCRIPT_ERROR),
			 errmsg("st_sum4ma: matrix argument must have at least 2 dimensions")));

	deconstruct_array(matrix, FLOAT8OID, sizeof(float8), FLOAT8PASSBYVAL, 'd', &values, &nulls, &nitems);

	for (i = 0; i < nitems; i++)
	{
		if (nulls[i])
		{
			if (ignore_nodata)
				continue;
			if (!nodatamode)
			{
				pfree(nulls);
				pfree(values);
				PG_FREE_IF_COPY(matrix, 0);
				PG_RETURN_NULL();
			}

			/*
			 * Match the PL/pgSQL callback: wrapper-provided modes such as
			 * "NULL" and "value" are only cast when a NULL cell is present.
			 */
			if (!has_nodata_replacement)
			{
				nodata_replacement =
				    DatumGetFloat8(DirectFunctionCall1(float8in, CStringGetDatum(nodatamode)));
				has_nodata_replacement = true;
			}
			sum += nodata_replacement;
		}
		else
			sum += DatumGetFloat8(values[i]);
	}

	if (nodatamode)
		pfree(nodatamode);
	pfree(nulls);
	pfree(values);
	PG_FREE_IF_COPY(matrix, 0);

	PG_RETURN_FLOAT8(sum);
}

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
	uint8_t *isempty;  /* flag indicating if raster is empty */
	uint8_t *ownsdata; /* is the raster self owned or just a pointer to another raster */
	int *nband;        /* source raster's band index, 0-based */
	uint8_t *hasband;  /* does source raster have band at index nband? */

	rt_pixtype pixtype; /* output raster band's pixel type */
	int hasnodata;      /* NODATA flag */
	double nodataval;   /* NODATA value */

	int distance[2]; /* distance in X and Y axis */

	rt_extenttype extenttype; /* output raster's extent type */
	rt_pgraster *pgcextent;   /* custom extent of type rt_pgraster */
	rt_raster cextent;        /* custom extent of type rt_raster */
	rt_mask mask;             /* mask for the nmapalgebra operation */

	rtpg_nmapalgebra_callback_arg callback;
};

static rtpg_nmapalgebra_arg
rtpg_nmapalgebra_arg_init(void)
{
	rtpg_nmapalgebra_arg arg = NULL;

	arg = palloc(sizeof(struct rtpg_nmapalgebra_arg_t));
	if (arg == NULL)
	{
		elog(ERROR, "rtpg_nmapalgebra_arg_init: Could not allocate memory for arguments");
		return NULL;
	}

	arg->numraster = 0;
	arg->pgraster = NULL;
	arg->raster = NULL;
	arg->isempty = NULL;
	arg->ownsdata = NULL;
	arg->nband = NULL;
	arg->hasband = NULL;

	arg->pixtype = PT_END;
	arg->hasnodata = 1;
	arg->nodataval = 0;

	arg->distance[0] = 0;
	arg->distance[1] = 0;

	arg->extenttype = ET_INTERSECTION;
	arg->pgcextent = NULL;
	arg->cextent = NULL;
	arg->mask = NULL;

	arg->callback.ufc_info = &(arg->callback.ufc_info_data.fcinfo);

	arg->callback.ufc_noid = InvalidOid;
	arg->callback.ufc_rettype = InvalidOid;
	arg->callback.empty_userargs = NULL;
	arg->callback.origin_mask = NULL;
	arg->callback.hasnodata = 1;

	return arg;
}

static void
rtpg_nmapalgebra_arg_destroy(rtpg_nmapalgebra_arg arg)
{
	if (arg->raster != NULL)
	{
		for (uint32_t i = 0; i < arg->numraster; i++)
		{
			if (arg->raster[i] == NULL || !arg->ownsdata[i])
				continue;

			rt_raster_destroy(arg->raster[i]);
		}

		pfree(arg->raster);
		pfree(arg->pgraster);
		pfree(arg->isempty);
		pfree(arg->ownsdata);
		pfree(arg->nband);
	}

	if (arg->cextent != NULL)
		rt_raster_destroy(arg->cextent);
	if (arg->mask != NULL)
	{
		if (arg->mask->values)
		{
			for (uint16_t row = 0; row < arg->mask->dimy; row++)
			{
				pfree(arg->mask->values[row]);
				pfree(arg->mask->nodata[row]);
			}
			pfree(arg->mask->values);
			pfree(arg->mask->nodata);
		}
		pfree(arg->mask);
	}
	if (arg->callback.empty_userargs != NULL)
		pfree(arg->callback.empty_userargs);

	pfree(arg);
}

static int
rtpg_nmapalgebra_rastbandarg_process(rtpg_nmapalgebra_arg arg,
				     ArrayType *array,
				     uint32_t *allnull,
				     uint32_t *allempty,
				     uint32_t *noband)
{
	Oid etype;
	Datum *e;
	bool *nulls;
	int16 typlen;
	bool typbyval;
	char typalign;
	int nelems = 0;
	uint32_t n;

	HeapTupleHeader tup;
	bool isnull;
	Datum tupv;

	int nband;

	if (arg == NULL || array == NULL)
	{
		elog(ERROR, "rtpg_nmapalgebra_rastbandarg_process: NULL values not permitted for parameters");
		return 0;
	}

	etype = ARR_ELEMTYPE(array);
	get_typlenbyvalalign(etype, &typlen, &typbyval, &typalign);

	deconstruct_array(array, etype, typlen, typbyval, typalign, &e, &nulls, &nelems);

	if (nelems <= 0)
	{
		elog(ERROR, "rtpg_nmapalgebra_rastbandarg_process: Invalid argument for rastbandarg");
		return 0;
	}
	n = (uint32_t)nelems;

	/* prep arg */
	arg->numraster = n;
	arg->pgraster = palloc(sizeof(rt_pgraster *) * arg->numraster);
	arg->raster = palloc(sizeof(rt_raster) * arg->numraster);
	arg->isempty = palloc(sizeof(uint8_t) * arg->numraster);
	arg->ownsdata = palloc(sizeof(uint8_t) * arg->numraster);
	arg->nband = palloc(sizeof(int) * arg->numraster);
	arg->hasband = palloc(sizeof(uint8_t) * arg->numraster);
	arg->mask = palloc0(sizeof(struct rt_mask_t));
	if (arg->pgraster == NULL || arg->raster == NULL || arg->isempty == NULL || arg->ownsdata == NULL ||
	    arg->nband == NULL || arg->hasband == NULL || arg->mask == NULL)
	{
		elog(ERROR,
		     "rtpg_nmapalgebra_rastbandarg_process: Could not allocate memory for processing rastbandarg");
		return 0;
	}

	*allnull = 0;
	*allempty = 0;
	*noband = 0;

	/* Compact non-NULL inputs as they are processed. */
	for (uint32_t i = 0, k = 0; i < n; i++)
	{
		if (nulls[i])
		{
			arg->numraster--;
			continue;
		}

		POSTGIS_RT_DEBUGF(4, "Processing rastbandarg at index %u", i);

		arg->pgraster[k] = NULL;
		arg->raster[k] = NULL;
		arg->isempty[k] = 0;
		arg->ownsdata[k] = 1;
		arg->nband[k] = 0;
		arg->hasband[k] = 0;

		/* each element is a tuple */
		tup = (HeapTupleHeader)DatumGetPointer(e[i]);
		if (!tup)
		{
			elog(ERROR,
			     "rtpg_nmapalgebra_rastbandarg_process: Invalid argument for rastbandarg at index %u",
			     i);
			return 0;
		}

		/* first element, raster */
		POSTGIS_RT_DEBUG(4, "Processing first element (raster)");
		tupv = GetAttributeByName(tup, "rast", &isnull);
		if (isnull)
		{
			elog(NOTICE,
			     "First argument (nband) of rastbandarg at index %u is NULL. Assuming NULL raster",
			     i);
			arg->isempty[k] = 1;
			arg->ownsdata[k] = 0;

			(*allnull)++;
			(*allempty)++;
			(*noband)++;

			k++;
			continue;
		}

		arg->pgraster[k] = (rt_pgraster *)PG_DETOAST_DATUM(tupv);

		/* see if this is a copy of an existing pgraster */
		for (uint32_t j = 0; j < k; j++)
		{
			if (!arg->isempty[j] && (arg->pgraster[k] == arg->pgraster[j]))
			{
				POSTGIS_RT_DEBUG(4, "raster matching existing same raster found");
				arg->raster[k] = arg->raster[j];
				arg->ownsdata[k] = 0;
				break;
			}
		}

		if (arg->ownsdata[k])
		{
			POSTGIS_RT_DEBUG(4, "deserializing raster");
			arg->raster[k] = rt_raster_deserialize(arg->pgraster[k], FALSE);
			if (arg->raster[k] == NULL)
			{
				elog(ERROR,
				     "rtpg_nmapalgebra_rastbandarg_process: Could not deserialize raster at index %u",
				     i);
				return 0;
			}
		}

		/* is raster empty? */
		arg->isempty[k] = rt_raster_is_empty(arg->raster[k]);
		if (arg->isempty[k])
		{
			(*allempty)++;
			(*noband)++;

			k++;
			continue;
		}

		/* second element, nband */
		POSTGIS_RT_DEBUG(4, "Processing second element (nband)");
		tupv = GetAttributeByName(tup, "nband", &isnull);
		if (isnull)
		{
			nband = 1;
			elog(NOTICE,
			     "First argument (nband) of rastbandarg at index %u is NULL. Assuming nband = %d",
			     i,
			     nband);
		}
		else
			nband = DatumGetInt32(tupv);

		if (nband < 1)
		{
			elog(
			    ERROR,
			    "rtpg_nmapalgebra_rastbandarg_process: Band number provided for rastbandarg at index %u must be greater than zero (1-based)",
			    i);
			return 0;
		}

		arg->nband[k] = nband - 1;
		arg->hasband[k] = rt_raster_has_band(arg->raster[k], arg->nband[k]);
		if (!arg->hasband[k])
		{
			(*noband)++;
			POSTGIS_RT_DEBUGF(4, "Band at index %d not found in raster", nband);
		}
		k++;
	}
	if (!arg->numraster)
	{
		elog(ERROR, "rtpg_nmapalgebra_rastbandarg_process: Invalid argument for rastbandarg");
		return 0;
	}

	if (arg->numraster < n)
	{
		arg->pgraster = repalloc(arg->pgraster, sizeof(rt_pgraster *) * arg->numraster);
		arg->raster = repalloc(arg->raster, sizeof(rt_raster) * arg->numraster);
		arg->isempty = repalloc(arg->isempty, sizeof(uint8_t) * arg->numraster);
		arg->ownsdata = repalloc(arg->ownsdata, sizeof(uint8_t) * arg->numraster);
		arg->nband = repalloc(arg->nband, sizeof(int) * arg->numraster);
		arg->hasband = repalloc(arg->hasband, sizeof(uint8_t) * arg->numraster);
		if (arg->pgraster == NULL || arg->raster == NULL || arg->isempty == NULL || arg->ownsdata == NULL ||
		    arg->nband == NULL || arg->hasband == NULL)
		{
			elog(
			    ERROR,
			    "rtpg_nmapalgebra_rastbandarg_process: Could not reallocate memory for processed rastbandarg");
			return 0;
		}
	}

	POSTGIS_RT_DEBUGF(4, "arg->numraster = %u", arg->numraster);

	return 1;
}

/*
	Callback for RASTER_nMapAlgebra
*/
static int
rtpg_nmapalgebra_callback(rt_iterator_arg arg, void *userarg, double *value, int *nodata)
{
	rtpg_nmapalgebra_callback_arg *callback = (rtpg_nmapalgebra_callback_arg *)userarg;

	int16 typlen;
	bool typbyval;
	char typalign;

	ArrayType *mdValues = NULL;
	Datum *_values = NULL;
	bool *_nodata = NULL;

	ArrayType *mdPos = NULL;
	Datum *_pos = NULL;
	bool *_null = NULL;

	int i = 0;
	uint32_t x = 0;
	uint32_t y = 0;
	int z = 0;
	int pos_rows;
	int dim[3] = {0};
	int lbound[3] = {1, 1, 1};
	Datum datum = (Datum)NULL;

	if (arg == NULL)
		return 0;

	*value = 0;
	*nodata = 0;

	dim[0] = arg->rasters;
	dim[1] = arg->rows;
	dim[2] = arg->columns;

	_values = palloc(sizeof(Datum) * arg->rasters * arg->rows * arg->columns);
	_nodata = palloc(sizeof(*_nodata) * arg->rasters * arg->rows * arg->columns);
	if (_values == NULL || _nodata == NULL)
	{
		elog(ERROR, "rtpg_nmapalgebra_callback: Could not allocate memory for values array");
		return 0;
	}

	/* build mdValues */
	i = 0;
	/* raster */
	for (z = 0; z < arg->rasters; z++)
	{
		/* Y axis */
		for (y = 0; y < arg->rows; y++)
		{
			/* X axis */
			for (x = 0; x < arg->columns; x++)
			{
				POSTGIS_RT_DEBUGF(4, "(z, y ,x) = (%d, %d, %d)", z, y, x);
				POSTGIS_RT_DEBUGF(
				    4, "(value, nodata) = (%f, %d)", arg->values[z][y][x], arg->nodata[z][y][x]);

				_nodata[i] = (bool)arg->nodata[z][y][x];
				if (!_nodata[i])
					_values[i] = Float8GetDatum(arg->values[z][y][x]);
				else
					_values[i] = (Datum)NULL;

				i++;
			}
		}
	}

	/* info about the type of item in the multi-dimensional array (float8). */
	get_typlenbyvalalign(FLOAT8OID, &typlen, &typbyval, &typalign);

	/* construct mdValues */
	mdValues = construct_md_array(_values, _nodata, 3, dim, lbound, FLOAT8OID, typlen, typbyval, typalign);
	pfree(_nodata);
	pfree(_values);

	pos_rows = arg->rasters + 1 + (callback->origin_mask ? 1 : 0);
	_pos = palloc(sizeof(Datum) * pos_rows * 2);
	_null = palloc(sizeof(bool) * pos_rows * 2);
	if (_pos == NULL || _null == NULL)
	{
		pfree(mdValues);
		elog(ERROR, "rtpg_nmapalgebra_callback: Could not allocate memory for position array");
		return 0;
	}
	memset(_null, 0, sizeof(bool) * pos_rows * 2);

	/* build mdPos */
	i = 0;
	_pos[i] = arg->dst_pixel[0] + 1;
	i++;
	_pos[i] = arg->dst_pixel[1] + 1;
	i++;

	for (z = 0; z < arg->rasters; z++)
	{
		_pos[i] = (Datum)arg->src_pixel[z][0] + 1;
		i++;

		_pos[i] = (Datum)arg->src_pixel[z][1] + 1;
		i++;
	}

	if (callback->origin_mask)
	{
		_pos[i++] = Int32GetDatum(callback->origin_mask->origin_x + 1);
		_pos[i] = Int32GetDatum(callback->origin_mask->origin_y + 1);
	}

	/* info about the type of item in the multi-dimensional array (int4). */
	get_typlenbyvalalign(INT4OID, &typlen, &typbyval, &typalign);

	/* reuse dim and lbound, just tweak to what we need */
	dim[0] = pos_rows;
	dim[1] = 2;
	lbound[0] = 0;

	/* construct mdPos */
	mdPos = construct_md_array(_pos, _null, 2, dim, lbound, INT4OID, typlen, typbyval, typalign);
	pfree(_pos);
	pfree(_null);

	callback->ufc_info->args[0].value = PointerGetDatum(mdValues);
	callback->ufc_info->args[1].value = PointerGetDatum(mdPos);

	/* call user callback function */
	datum = FunctionCallInvoke(callback->ufc_info);
	pfree(mdValues);
	pfree(mdPos);

	/* result is not null*/
	if (!callback->ufc_info->isnull)
	{
		switch (callback->ufc_rettype)
		{
		case FLOAT8OID:
			*value = DatumGetFloat8(datum);
			break;
		case FLOAT4OID:
			*value = (double)DatumGetFloat4(datum);
			break;
		case INT4OID:
			*value = (double)DatumGetInt32(datum);
			break;
		case INT2OID:
			*value = (double)DatumGetInt16(datum);
			break;
		}
	}
	else if (callback->hasnodata)
		*nodata = 1;
	else if (arg->missing_source_pixel)
		*nodata = RT_ITERATOR_ENABLE_NODATA;
	else
	{
		elog(ERROR, "RASTER_nMapAlgebra: Callback returned NULL but output raster has no NODATA value");
		return 0;
	}

	return 1;
}

/* Parse a one-based (column, row) pair independently of its array lower bound. */
static void
rtpg_mask_origin(ArrayType *origin, rt_mask mask)
{
	Datum *coordinates;
	int count;
	int x, y;

	if (ARR_NDIM(origin) != 1 || ARR_DIMS(origin)[0] != 2 || array_contains_nulls(origin))
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("Mask origin must contain exactly two non-NULL coordinates")));

	deconstruct_array(origin, INT4OID, sizeof(int32), true, TYPALIGN_INT, &coordinates, NULL, &count);
	x = DatumGetInt32(coordinates[0]);
	y = DatumGetInt32(coordinates[1]);
	pfree(coordinates);

	if (x < 1 || x > mask->dimx || y < 1 || y > mask->dimy)
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE), errmsg("Mask origin must be within the mask")));

	mask->has_origin = true;
	mask->origin_x = x - 1;
	mask->origin_y = y - 1;
}

static void
rtpg_parse_mask_array(ArrayType *maskArray,
		      const char *caller,
		      bool odd_only,
		      bool require_finite,
		      uint16_t *dimx_out,
		      uint16_t *dimy_out,
		      double **vals_out,
		      bool **nulls_out)
{
	Oid etype = ARR_ELEMTYPE(maskArray);
	Datum *elements;
	bool *elem_nulls;
	int16 typlen;
	bool typbyval;
	char typalign;
	int num = 0;
	int *dims;
	uint16_t dimx, dimy;
	size_t ncells;
	double *vals;
	bool *nulls;

	if (etype != FLOAT4OID && etype != FLOAT8OID)
		elog(ERROR, "%s: Mask data type must be FLOAT8 or FLOAT4", caller);
	if (ARR_NDIM(maskArray) != 2)
		elog(ERROR,
		     "%s",
		     require_finite ? "Convolution matrix must be a two-dimensional array"
				    : "RASTER_nMapAlgebra: Mask Must be a 2D array");
	dims = ARR_DIMS(maskArray);
	if (odd_only && (dims[0] % 2 == 0 || dims[1] % 2 == 0))
		elog(ERROR,
		     "%s",
		     require_finite ? "Convolution matrix dimensions must be odd"
				    : "RASTER_nMapAlgebra: Mask dimensions must be odd");
	if (dims[0] > UINT16_MAX || dims[1] > UINT16_MAX)
		ereport(ERROR,
			(errcode(ERRCODE_PROGRAM_LIMIT_EXCEEDED),
			 errmsg("%s: Mask dimensions must be at most %d", caller, UINT16_MAX)));
	if ((uint64_t)dims[0] * dims[1] > MaxAllocSize / sizeof(double))
		ereport(ERROR,
			(errcode(ERRCODE_PROGRAM_LIMIT_EXCEEDED),
			 errmsg("%s: Neighborhood is too large to materialize", caller)));

	dimy = (uint16_t)dims[0];
	dimx = (uint16_t)dims[1];
	get_typlenbyvalalign(etype, &typlen, &typbyval, &typalign);
	deconstruct_array(maskArray, etype, typlen, typbyval, typalign, &elements, &elem_nulls, &num);
	if (num < 1 || num != (dims[0] * dims[1]))
	{
		if (num)
		{
			pfree(elements);
			pfree(elem_nulls);
		}
		elog(ERROR, "%s: Could not deconstruct new values array", caller);
	}

	ncells = (size_t)dimy * dimx;
	vals = palloc(sizeof(*vals) * ncells);
	nulls = palloc(sizeof(*nulls) * ncells);
	for (size_t i = 0; i < ncells; i++)
	{
		nulls[i] = elem_nulls[i];
		if (nulls[i])
		{
			vals[i] = 0.0;
			continue;
		}
		vals[i] =
		    (etype == FLOAT4OID) ? (double)DatumGetFloat4(elements[i]) : (double)DatumGetFloat8(elements[i]);
		if (require_finite && !isfinite(vals[i]))
		{
			pfree(elements);
			pfree(elem_nulls);
			pfree(vals);
			pfree(nulls);
			elog(ERROR, "Convolution matrix values must be finite");
		}
	}

	pfree(elements);
	pfree(elem_nulls);
	*dimx_out = dimx;
	*dimy_out = dimy;
	*vals_out = vals;
	*nulls_out = nulls;
}

/*
 ST_MapAlgebra for n rasters
*/
PG_FUNCTION_INFO_V1(RASTER_nMapAlgebra);
Datum
RASTER_nMapAlgebra(PG_FUNCTION_ARGS)
{
	rtpg_nmapalgebra_arg arg = NULL;
	rt_iterator itrset;
	ArrayType *maskArray;
	bool anchored_mask = PG_NARGS() == 11;

	uint32_t i = 0;
	uint32_t raster_index = 0;
	bool success = false;
	int error_code = 0;
	uint32_t allnull = 0;
	uint32_t allempty = 0;
	uint32_t noband = 0;

	rt_raster raster = NULL;
	rt_band band = NULL;
	rt_pgraster *pgraster = NULL;

	POSTGIS_RT_DEBUG(3, "Starting...");

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	/* init argument struct */
	arg = rtpg_nmapalgebra_arg_init();
	if (arg == NULL)
	{
		elog(ERROR, "RASTER_nMapAlgebra: Could not initialize argument structure");
		PG_RETURN_NULL();
	}

	/* let helper function process rastbandarg (0) */
	if (!rtpg_nmapalgebra_rastbandarg_process(arg, PG_GETARG_ARRAYTYPE_P(0), &allnull, &allempty, &noband))
	{
		rtpg_nmapalgebra_arg_destroy(arg);
		elog(ERROR, "RASTER_nMapAlgebra: Could not process rastbandarg");
		PG_RETURN_NULL();
	}

	POSTGIS_RT_DEBUGF(4, "allnull, allempty, noband = %u, %u, %u", allnull, allempty, noband);

	/* all rasters are NULL, return NULL */
	if (allnull == arg->numraster)
	{
		elog(NOTICE, "All input rasters are NULL. Returning NULL");
		rtpg_nmapalgebra_arg_destroy(arg);
		PG_RETURN_NULL();
	}

	/* pixel type (2) */
	if (!PG_ARGISNULL(2))
	{
		char *pixtypename = text_to_cstring(PG_GETARG_TEXT_P(2));

		/* Get the pixel type index */
		arg->pixtype = rt_pixtype_index_from_name(pixtypename);
		if (arg->pixtype == PT_END)
		{
			rtpg_nmapalgebra_arg_destroy(arg);
			elog(ERROR, "RASTER_nMapAlgebra: Invalid pixel type: %s", pixtypename);
			PG_RETURN_NULL();
		}
	}

	/* distancex (3) */
	if (!PG_ARGISNULL(3))
	{
		arg->distance[0] = PG_GETARG_INT32(3);
	}
	else
	{
		arg->distance[0] = 0;
	}
	/* distancey (4) */
	if (!PG_ARGISNULL(4))
	{
		arg->distance[1] = PG_GETARG_INT32(4);
	}
	else
	{
		arg->distance[1] = 0;
	}
	if (arg->distance[0] < 0 || arg->distance[1] < 0)
	{
		rtpg_nmapalgebra_arg_destroy(arg);
		elog(ERROR, "RASTER_nMapAlgebra: Distance for X and Y axis must be greater than or equal to zero");
		PG_RETURN_NULL();
	}
	rtpg_assert_neighborhood_size("RASTER_nMapAlgebra", arg->distance[0], arg->distance[1]);

	/* extent type (5) */
	if (!PG_ARGISNULL(5))
	{
		char *extenttypename = rtpg_strtoupper(rtpg_trim(text_to_cstring(PG_GETARG_TEXT_P(5))));
		arg->extenttype = rt_util_extent_type(extenttypename);
	}
	POSTGIS_RT_DEBUGF(4, "extenttype: %d", arg->extenttype);

	/* custom extent (6) */
	if (arg->extenttype == ET_CUSTOM)
	{
		if (PG_ARGISNULL(6))
		{
			elog(NOTICE, "Custom extent is NULL. Returning NULL");
			rtpg_nmapalgebra_arg_destroy(arg);
			PG_RETURN_NULL();
		}

		arg->pgcextent = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(6));

		/* only need the raster header */
		arg->cextent = rt_raster_deserialize(arg->pgcextent, TRUE);
		if (arg->cextent == NULL)
		{
			rtpg_nmapalgebra_arg_destroy(arg);
			elog(ERROR, "RASTER_nMapAlgebra: Could not deserialize custom extent");
			PG_RETURN_NULL();
		}
		else if (rt_raster_is_empty(arg->cextent))
		{
			elog(NOTICE, "Custom extent is an empty raster. Returning empty raster");
			rtpg_nmapalgebra_arg_destroy(arg);

			raster = rt_raster_new(0, 0);
			if (raster == NULL)
			{
				elog(ERROR, "RASTER_nMapAlgebra: Could not create empty raster");
				PG_RETURN_NULL();
			}

			pgraster = rt_raster_serialize(raster);
			rt_raster_destroy(raster);
			if (!pgraster)
				PG_RETURN_NULL();

			SET_VARSIZE(pgraster, pgraster->size);
			PG_RETURN_POINTER(pgraster);
		}
	}

	/* mask (7) and optional explicit origin (10) */
	if (anchored_mask && (PG_ARGISNULL(7) || PG_ARGISNULL(10)))
		ereport(ERROR,
			(errcode(ERRCODE_NULL_VALUE_NOT_ALLOWED),
			 errmsg("An explicit mask origin requires a non-NULL mask and origin")));

	if (PG_ARGISNULL(7))
	{
		pfree(arg->mask);
		arg->mask = NULL;
	}
	else
	{
		double *flat_vals = NULL;
		bool *flat_nulls = NULL;

		maskArray = PG_GETARG_ARRAYTYPE_P(7);
		rtpg_parse_mask_array(maskArray,
				      "RASTER_nMapAlgebra",
				      !anchored_mask,
				      false,
				      &arg->mask->dimx,
				      &arg->mask->dimy,
				      &flat_vals,
				      &flat_nulls);
		arg->mask->values = palloc(sizeof(double *) * arg->mask->dimy);
		arg->mask->nodata = palloc(sizeof(*arg->mask->nodata) * arg->mask->dimy);
		for (uint16_t y = 0; y < arg->mask->dimy; y++)
		{
			arg->mask->values[y] = palloc(sizeof(double) * arg->mask->dimx);
			arg->mask->nodata[y] = palloc(sizeof(*arg->mask->nodata[y]) * arg->mask->dimx);
			memcpy(arg->mask->values[y],
			       flat_vals + (size_t)y * arg->mask->dimx,
			       sizeof(double) * arg->mask->dimx);
			memcpy(arg->mask->nodata[y],
			       flat_nulls + (size_t)y * arg->mask->dimx,
			       sizeof(bool) * arg->mask->dimx);
		}
		pfree(flat_vals);
		pfree(flat_nulls);
		if (anchored_mask)
		{
			ArrayType *origin = PG_GETARG_ARRAYTYPE_P(10);

			rtpg_mask_origin(origin, arg->mask);
			PG_FREE_IF_COPY(origin, 10);
			arg->callback.origin_mask = arg->mask;
		}
		else
		{
			arg->distance[0] = (arg->mask->dimx - 1) / 2;
			arg->distance[1] = (arg->mask->dimy - 1) / 2;
		}
		PG_FREE_IF_COPY(maskArray, 7);
	}

	/* (8) weighted boolean */
	if (PG_ARGISNULL(8) || !PG_GETARG_BOOL(8))
	{
		if (arg->mask != NULL)
			arg->mask->weighted = 0;
	}
	else
	{
		if (arg->mask != NULL)
			arg->mask->weighted = 1;
	}

	success = true;

	/* all rasters are empty, return empty raster */
	if (allempty == arg->numraster)
	{
		elog(NOTICE, "All input rasters are empty. Returning empty raster");
		success = false;
	}
	/* all rasters don't have indicated band, return empty raster */
	else if (noband == arg->numraster)
	{
		elog(NOTICE, "All input rasters do not have bands at indicated indexes. Returning empty raster");
		success = false;
	}
	if (!success)
	{
		rtpg_nmapalgebra_arg_destroy(arg);

		raster = rt_raster_new(0, 0);
		if (raster == NULL)
		{
			elog(ERROR, "RASTER_nMapAlgebra: Could not create empty raster");
			PG_RETURN_NULL();
		}

		pgraster = rt_raster_serialize(raster);
		rt_raster_destroy(raster);
		if (!pgraster)
			PG_RETURN_NULL();

		SET_VARSIZE(pgraster, pgraster->size);
		PG_RETURN_POINTER(pgraster);
	}

	/* do regprocedure last (1) */
	if (!PG_ARGISNULL(1) || get_fn_expr_argtype(fcinfo->flinfo, 1) == REGPROCEDUREOID)
	{
		POSTGIS_RT_DEBUG(4, "processing callbackfunc");
		arg->callback.ufc_noid = PG_GETARG_OID(1);

		/* get function info */
		fmgr_info(arg->callback.ufc_noid, &(arg->callback.ufl_info));

		/* function cannot return set */
		error_code = 0;
		if (arg->callback.ufl_info.fn_retset)
		{
			error_code = 1;
		}
		/* function should have correct # of args */
		else if (arg->callback.ufl_info.fn_nargs < 2 || arg->callback.ufl_info.fn_nargs > 3)
		{
			error_code = 2;
		}

		/* check that callback function return type is supported */
		if (get_func_result_type(arg->callback.ufc_noid, &(arg->callback.ufc_rettype), NULL) != TYPEFUNC_SCALAR)
		{
			error_code = 3;
		}

		if (!(arg->callback.ufc_rettype == FLOAT8OID || arg->callback.ufc_rettype == FLOAT4OID ||
		      arg->callback.ufc_rettype == INT4OID || arg->callback.ufc_rettype == INT2OID))
		{
			error_code = 4;
		}

		/*
			TODO: consider adding checks of the userfunction parameters
				should be able to use get_fn_expr_argtype() of fmgr.c
		*/

		if (error_code != 0)
		{
			rtpg_nmapalgebra_arg_destroy(arg);
			switch (error_code)
			{
			case 4:
				elog(
				    ERROR,
				    "RASTER_nMapAlgebra: Function provided must return a double precision, float, int or smallint");
				break;
			case 3:
				elog(
				    ERROR,
				    "RASTER_nMapAlgebra: Function provided must return scalar (double precision, float, int, smallint)");
				break;
			case 2:
				elog(ERROR,
				     "RASTER_nMapAlgebra: Function provided must have two or three input parameters");
				break;
			case 1:
				elog(
				    ERROR,
				    "RASTER_nMapAlgebra: Function provided must return double precision, not resultset");
				break;
			}
			PG_RETURN_NULL();
		}

		if (func_volatile(arg->callback.ufc_noid) == 'v')
			elog(
			    NOTICE,
			    "Function provided is VOLATILE. Unless required and for best performance, function should be IMMUTABLE or STABLE");

		{
			const Oid expected[3] = {FLOAT8ARRAYOID, INT4ARRAYOID, TEXTARRAYOID};
			rtpg_assert_callback("RASTER_nMapAlgebra",
					     arg->callback.ufc_noid,
					     InvalidOid,
					     arg->callback.ufl_info.fn_nargs,
					     expected);
		}

		/* prep function call data */
		InitFunctionCallInfoData(*(arg->callback.ufc_info),
					 &(arg->callback.ufl_info),
					 arg->callback.ufl_info.fn_nargs,
					 InvalidOid,
					 NULL,
					 NULL);

		arg->callback.ufc_info->args[0].isnull = FALSE;
		arg->callback.ufc_info->args[1].isnull = FALSE;
		if (arg->callback.ufl_info.fn_nargs == 3)
		{
			arg->callback.ufc_info->args[2].isnull = FALSE;
			/* userargs (7) */
			if (!PG_ARGISNULL(9))
				arg->callback.ufc_info->args[2].value = PG_GETARG_DATUM(9);
			else
			{
				if (arg->callback.ufl_info.fn_strict)
				{
					arg->callback.empty_userargs = construct_empty_array(TEXTOID);
					arg->callback.ufc_info->args[2].value =
					    PointerGetDatum(arg->callback.empty_userargs);
					arg->callback.ufc_info->args[2].isnull = FALSE;
				}
				else
				{
					arg->callback.ufc_info->args[2].value = (Datum)NULL;
					arg->callback.ufc_info->args[2].isnull = TRUE;
				}
			}
		}
	}
	else
	{
		rtpg_nmapalgebra_arg_destroy(arg);
		elog(ERROR, "RASTER_nMapAlgebra: callbackfunc must be provided");
		PG_RETURN_NULL();
	}

	/* determine nodataval and possibly pixtype */
	/* band to check */
	switch (arg->extenttype)
	{
	case ET_LAST:
		i = arg->numraster - 1;
		break;
	case ET_SECOND:
		i = (arg->numraster > 1) ? 1 : 0;
		break;
	default:
		i = 0;
		break;
	}
	/* find first viable band */
	raster_index = i;
	if (!arg->hasband[raster_index])
	{
		for (uint32_t band_index = 0; band_index < arg->numraster; band_index++)
		{
			if (arg->hasband[band_index])
			{
				raster_index = band_index;
				break;
			}
		}
		if (!arg->hasband[raster_index])
			raster_index = arg->numraster - 1;
	}
	band = rt_raster_get_band(arg->raster[raster_index], arg->nband[raster_index]);

	/* set pixel type if PT_END */
	if (arg->pixtype == PT_END)
		arg->pixtype = rt_band_get_pixtype(band);

	/* set hasnodata and nodataval */
	arg->hasnodata = rt_band_get_hasnodata_flag(band);
	arg->callback.hasnodata = arg->hasnodata;
	if (arg->hasnodata)
		rt_band_get_nodata(band, &(arg->nodataval));
	else
		arg->nodataval = rt_band_get_min_value(band);

	POSTGIS_RT_DEBUGF(4,
			  "pixtype, hasnodata, nodataval: %s, %d, %f",
			  rt_pixtype_name(arg->pixtype),
			  arg->hasnodata,
			  arg->nodataval);

	/* init itrset */
	itrset = palloc(sizeof(struct rt_iterator_t) * arg->numraster);
	if (itrset == NULL)
	{
		rtpg_nmapalgebra_arg_destroy(arg);
		elog(ERROR, "RASTER_nMapAlgebra: Could not allocate memory for iterator arguments");
		PG_RETURN_NULL();
	}

	/* set itrset */
	for (uint32_t iterator_index = 0; iterator_index < arg->numraster; iterator_index++)
	{
		itrset[iterator_index].raster = arg->raster[iterator_index];
		itrset[iterator_index].nband = arg->nband[iterator_index];
		itrset[iterator_index].nbnodata = 1;
	}

	/* pass everything to iterator */
	success = rt_raster_iterator(itrset,
				     arg->numraster,
				     arg->extenttype,
				     arg->cextent,
				     arg->pixtype,
				     arg->hasnodata,
				     arg->nodataval,
				     arg->distance[0],
				     arg->distance[1],
				     arg->mask,
				     &(arg->callback),
				     rtpg_nmapalgebra_callback,
				     &raster);

	/* cleanup */
	pfree(itrset);
	rtpg_nmapalgebra_arg_destroy(arg);

	if (!success)
	{
		elog(ERROR, "RASTER_nMapAlgebra: Could not run raster iterator function");
		PG_RETURN_NULL();
	}
	else if (raster == NULL)
		PG_RETURN_NULL();

	pgraster = rt_raster_serialize(raster);
	rt_raster_destroy(raster);

	POSTGIS_RT_DEBUG(3, "Finished");

	if (!pgraster)
		PG_RETURN_NULL();

	SET_VARSIZE(pgraster, pgraster->size);
	PG_RETURN_POINTER(pgraster);
}

/* ---------------------------------------------------------------- */
/* expression ST_MapAlgebra for n rasters                           */
/* ---------------------------------------------------------------- */

typedef struct {
	CachedPlan *cplan;
	ParamListInfo param_list;
	ExprState *expr_state;
} rtpg_expr_fast_plan;

static bool
rtpg_expr_fast_init(SPIPlanPtr spi_plan, uint32_t argcount, const Oid *argtype, rtpg_expr_fast_plan *fast)
{
	CachedPlan *cplan;
	PlannedStmt *pstmt;
	Result *res;
	TargetEntry *tle;
	ParamListInfo param_list;
	ExprState *expr_state;

	memset(fast, 0, sizeof(*fast));
	if (!spi_plan || argcount == 0 || !argtype || !ActiveSnapshotSet())
		return false;

	cplan = SPI_plan_get_cached_plan(spi_plan);
	if (!cplan)
		return false;

	if (list_length(cplan->stmt_list) != 1)
	{
		ReleaseCachedPlan(cplan, NULL);
		return false;
	}

	pstmt = linitial_node(PlannedStmt, cplan->stmt_list);
	if (pstmt->commandType != CMD_SELECT || pstmt->hasReturning || pstmt->hasModifyingCTE ||
	    pstmt->subplans != NIL || pstmt->planTree == NULL || !IsA(pstmt->planTree, Result))
	{
		ReleaseCachedPlan(cplan, NULL);
		return false;
	}

	res = (Result *)pstmt->planTree;
	if (res->plan.lefttree != NULL || res->plan.righttree != NULL || res->plan.initPlan != NIL ||
	    res->plan.qual != NIL || res->resconstantqual != NULL || list_length(res->plan.targetlist) != 1)
	{
		ReleaseCachedPlan(cplan, NULL);
		return false;
	}

	tle = linitial_node(TargetEntry, res->plan.targetlist);
	if (tle->resjunk || tle->expr == NULL || exprType((Node *)tle->expr) != FLOAT8OID ||
	    contain_subplans((Node *)tle->expr))
	{
		ReleaseCachedPlan(cplan, NULL);
		return false;
	}

	param_list = makeParamList((int)argcount);
	for (uint32_t i = 0; i < argcount; i++)
	{
		param_list->params[i].value = (Datum)0;
		param_list->params[i].isnull = true;
		param_list->params[i].pflags = 0;
		param_list->params[i].ptype = argtype[i];
	}

	expr_state = ExecInitExprWithParams(tle->expr, param_list);
	if (!expr_state)
	{
		pfree(param_list);
		ReleaseCachedPlan(cplan, NULL);
		return false;
	}

	fast->cplan = cplan;
	fast->param_list = param_list;
	fast->expr_state = expr_state;
	return true;
}

static void
rtpg_expr_fast_destroy(rtpg_expr_fast_plan *fast)
{
	if (fast->cplan)
		ReleaseCachedPlan(fast->cplan, NULL);
	memset(fast, 0, sizeof(*fast));
}

static bool
rtpg_expr_eval(SPIPlanPtr plan,
	       const rtpg_expr_fast_plan *fast,
	       ExprContext *econtext,
	       Datum *values,
	       const char *nulls,
	       uint32_t argcount,
	       double *value,
	       bool *isnull,
	       const char *caller,
	       int plan_id)
{
	if (fast && fast->expr_state)
	{
		ParamExternData *params = fast->param_list->params;
		Datum datum;

		for (uint32_t i = 0; i < argcount; i++)
		{
			params[i].value = values[i];
			params[i].isnull = (nulls[i] == 'n');
		}
		econtext->ecxt_param_list_info = fast->param_list;
		datum = ExecEvalExprSwitchContext(fast->expr_state, econtext, isnull);
		if (!*isnull)
			*value = DatumGetFloat8(datum);
		ResetExprContext(econtext);
		return true;
	}

	if (SPI_execute_plan(plan, values, nulls, TRUE, 1) != SPI_OK_SELECT || !SPI_tuptable || SPI_processed != 1)
	{
		POSTGIS_RT_DEBUGF(3, "%s: unexpected error running prepared plan %d", caller, plan_id);
		return false;
	}

	{
		Datum datum = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 1, isnull);
		if (SPI_result == SPI_ERROR_NOATTRIBUTE)
		{
			SPI_freetuptable(SPI_tuptable);
			POSTGIS_RT_DEBUGF(3, "%s: could not get result of prepared plan %d", caller, plan_id);
			return false;
		}
		if (!*isnull)
			*value = DatumGetFloat8(datum);
		SPI_freetuptable(SPI_tuptable);
	}
	return true;
}

typedef struct {
	int exprcount;

	struct {
		SPIPlanPtr spi_plan;
		uint32_t spi_argcount;
		uint8_t *spi_argpos;
		rtpg_expr_fast_plan fast;

		int hasval;
		double val;
	} expr[3];

	ExprContext *econtext;

	struct {
		int hasval;
		double val;
	} nodatanodata;

	int hasnodata;

	struct {
		int count;
		char **val;
	} kw;

} rtpg_nmapalgebraexpr_callback_arg;

typedef struct rtpg_nmapalgebraexpr_arg_t *rtpg_nmapalgebraexpr_arg;
struct rtpg_nmapalgebraexpr_arg_t {
	rtpg_nmapalgebra_arg bandarg;

	rtpg_nmapalgebraexpr_callback_arg callback;
};

static rtpg_nmapalgebraexpr_arg
rtpg_nmapalgebraexpr_arg_init(int cnt, char **kw)
{
	rtpg_nmapalgebraexpr_arg arg = NULL;

	arg = palloc(sizeof(struct rtpg_nmapalgebraexpr_arg_t));
	if (arg == NULL)
	{
		elog(ERROR, "rtpg_nmapalgebraexpr_arg_init: Could not allocate memory for arguments");
		return NULL;
	}

	arg->bandarg = rtpg_nmapalgebra_arg_init();
	if (arg->bandarg == NULL)
	{
		elog(ERROR, "rtpg_nmapalgebraexpr_arg_init: Could not allocate memory for arg->bandarg");
		return NULL;
	}

	arg->callback.kw.count = cnt;
	arg->callback.kw.val = kw;

	arg->callback.exprcount = 3;
	arg->callback.econtext = NULL;
	for (int i = 0; i < arg->callback.exprcount; i++)
	{
		arg->callback.expr[i].spi_plan = NULL;
		arg->callback.expr[i].spi_argcount = 0;
		arg->callback.expr[i].spi_argpos = palloc(cnt * sizeof(uint8_t));
		if (arg->callback.expr[i].spi_argpos == NULL)
		{
			elog(ERROR, "rtpg_nmapalgebraexpr_arg_init: Could not allocate memory for spi_argpos");
			return NULL;
		}
		memset(arg->callback.expr[i].spi_argpos, 0, sizeof(uint8_t) * cnt);
		memset(&arg->callback.expr[i].fast, 0, sizeof(arg->callback.expr[i].fast));
		arg->callback.expr[i].hasval = 0;
		arg->callback.expr[i].val = 0;
	}

	arg->callback.nodatanodata.hasval = 0;
	arg->callback.nodatanodata.val = 0;
	arg->callback.hasnodata = 1;

	return arg;
}

static void
rtpg_nmapalgebraexpr_arg_destroy(rtpg_nmapalgebraexpr_arg arg)
{
	int i = 0;

	rtpg_nmapalgebra_arg_destroy(arg->bandarg);

	if (arg->callback.econtext)
	{
		FreeExprContext(arg->callback.econtext, true);
		arg->callback.econtext = NULL;
	}

	for (i = 0; i < arg->callback.exprcount; i++)
	{
		rtpg_expr_fast_destroy(&arg->callback.expr[i].fast);
		if (arg->callback.expr[i].spi_plan)
			SPI_freeplan(arg->callback.expr[i].spi_plan);
		if (arg->callback.kw.count)
			pfree(arg->callback.expr[i].spi_argpos);
	}

	pfree(arg);
}

static int
rtpg_nmapalgebraexpr_callback(rt_iterator_arg arg, void *userarg, double *value, int *nodata)
{
	rtpg_nmapalgebraexpr_callback_arg *callback = (rtpg_nmapalgebraexpr_callback_arg *)userarg;
	SPIPlanPtr plan = NULL;
	int i = 0;
	uint8_t id = 0;

	if (arg == NULL)
		return 0;

	*value = 0;
	*nodata = 0;

	/* 2 raster */
	if (arg->rasters > 1)
	{
		/* nodata1 = 1 AND nodata2 = 1, nodatanodataval */
		if (arg->nodata[0][0][0] && arg->nodata[1][0][0])
		{
			if (callback->nodatanodata.hasval)
				*value = callback->nodatanodata.val;
			else
				*nodata = 1;
		}
		/* nodata1 = 1 AND nodata2 != 1, nodata1expr */
		else if (arg->nodata[0][0][0] && !arg->nodata[1][0][0])
		{
			id = 1;
			if (callback->expr[id].hasval)
				*value = callback->expr[id].val;
			else if (callback->expr[id].spi_plan)
				plan = callback->expr[id].spi_plan;
			else
				*nodata = 1;
		}
		/* nodata1 != 1 AND nodata2 = 1, nodata2expr */
		else if (!arg->nodata[0][0][0] && arg->nodata[1][0][0])
		{
			id = 2;
			if (callback->expr[id].hasval)
				*value = callback->expr[id].val;
			else if (callback->expr[id].spi_plan)
				plan = callback->expr[id].spi_plan;
			else
				*nodata = 1;
		}
		/* expression */
		else
		{
			id = 0;
			if (callback->expr[id].hasval)
				*value = callback->expr[id].val;
			else if (callback->expr[id].spi_plan)
				plan = callback->expr[id].spi_plan;
			else
			{
				if (callback->nodatanodata.hasval)
					*value = callback->nodatanodata.val;
				else
					*nodata = 1;
			}
		}
	}
	/* 1 raster */
	else
	{
		/* nodata = 1, nodata1expr */
		if (arg->nodata[0][0][0])
		{
			id = 1;
			if (callback->expr[id].hasval)
				*value = callback->expr[id].val;
			else if (callback->expr[id].spi_plan)
				plan = callback->expr[id].spi_plan;
			else
				*nodata = 1;
		}
		/* expression */
		else
		{
			id = 0;
			if (callback->expr[id].hasval)
				*value = callback->expr[id].val;
			else if (callback->expr[id].spi_plan)
				plan = callback->expr[id].spi_plan;
			else
			{
				/* see if nodata1expr is available */
				id = 1;
				if (callback->expr[id].hasval)
					*value = callback->expr[id].val;
				else if (callback->expr[id].spi_plan)
					plan = callback->expr[id].spi_plan;
				else
					*nodata = 1;
			}
		}
	}

	/* run compiled expression or prepared plan */
	if (plan != NULL)
	{
		Datum values[12];
		char nulls[12];
		bool isnull = false;

		POSTGIS_RT_DEBUGF(4, "Running plan %d", id);

		/* init values and nulls */
		memset(values, 0, sizeof(Datum) * callback->kw.count);
		memset(nulls, ' ', sizeof(char) * callback->kw.count);

		if (callback->expr[id].spi_argcount)
		{
			int idx = 0;

			for (i = 0; i < callback->kw.count; i++)
			{
				idx = callback->expr[id].spi_argpos[i];
				if (idx < 1)
					continue;
				idx--; /* 1-based now 0-based */

				if (arg->rasters == 1 && i > 7)
				{
					elog(
					    ERROR,
					    "rtpg_nmapalgebraexpr_callback: rast2 argument specified in single-raster invocation");
					return 0;
				}

				switch (i)
				{
				/* [rast.x] / [rast1.x] */
				case 0:
				case 4:
					values[idx] = Int32GetDatum(arg->src_pixel[0][0] + 1);
					break;
				/* [rast.y] / [rast1.y] */
				case 1:
				case 5:
					values[idx] = Int32GetDatum(arg->src_pixel[0][1] + 1);
					break;
				/* [rast.val] / [rast] / [rast1.val] / [rast1] */
				case 2:
				case 3:
				case 6:
				case 7:
					if (!arg->nodata[0][0][0])
						values[idx] = Float8GetDatum(arg->values[0][0][0]);
					else
						nulls[idx] = 'n';
					break;
				/* [rast2.x] */
				case 8:
					values[idx] = Int32GetDatum(arg->src_pixel[1][0] + 1);
					break;
				/* [rast2.y] */
				case 9:
					values[idx] = Int32GetDatum(arg->src_pixel[1][1] + 1);
					break;
				/* [rast2.val] / [rast2] */
				case 10:
				case 11:
					if (!arg->nodata[1][0][0])
						values[idx] = Float8GetDatum(arg->values[1][0][0]);
					else
						nulls[idx] = 'n';
					break;
				}
			}
		}

		if (!rtpg_expr_eval(plan,
				    &callback->expr[id].fast,
				    callback->econtext,
				    values,
				    nulls,
				    callback->expr[id].spi_argcount,
				    value,
				    &isnull,
				    "rtpg_nmapalgebraexpr_callback",
				    id))
		{
			elog(ERROR, "rtpg_nmapalgebraexpr_callback: Could not evaluate prepared statement %d", id);
			return 0;
		}

		if (isnull)
		{
			/* 2 raster, check nodatanodataval; 1 raster, check nodataval */
			if (arg->rasters > 1)
			{
				if (callback->nodatanodata.hasval)
					*value = callback->nodatanodata.val;
				else
					*nodata = 1;
			}
			else
			{
				if (callback->expr[1].hasval)
					*value = callback->expr[1].val;
				else
					*nodata = 1;
			}
		}
	}

	if (*nodata && !callback->hasnodata)
	{
		if (arg->missing_source_pixel)
			*nodata = RT_ITERATOR_ENABLE_NODATA;
		else
		{
			elog(ERROR,
			     "RASTER_nMapAlgebraExpr: Expression returned NULL but output raster has no NODATA value");
			return 0;
		}
	}

	POSTGIS_RT_DEBUGF(4, "(value, nodata) = (%f, %d)", *value, *nodata);
	return 1;
}

PG_FUNCTION_INFO_V1(RASTER_nMapAlgebraExpr);
Datum
RASTER_nMapAlgebraExpr(PG_FUNCTION_ARGS)
{
	MemoryContext mainMemCtx = CurrentMemoryContext;
	rtpg_nmapalgebraexpr_arg arg = NULL;
	rt_iterator itrset;
	uint16_t exprpos[3] = {1, 4, 5};

	uint32_t i = 0;
	int j = 0;
	int k = 0;

	uint32_t numraster = 0;
	int spi_result = 0;
	bool nothing_to_do = false;
	bool success = false;
	uint32_t allnull = 0;
	uint32_t allempty = 0;
	uint32_t noband = 0;
	int len = 0;

	TupleDesc tupdesc;
	SPITupleTable *tuptable = NULL;
	HeapTuple tuple;
	Datum datum;
	bool isnull = FALSE;

	rt_raster raster = NULL;
	rt_band band = NULL;
	rt_pgraster *pgraster = NULL;

	const int argkwcount = 12;
	char *argkw[] = {"[rast.x]",
			 "[rast.y]",
			 "[rast.val]",
			 "[rast]",
			 "[rast1.x]",
			 "[rast1.y]",
			 "[rast1.val]",
			 "[rast1]",
			 "[rast2.x]",
			 "[rast2.y]",
			 "[rast2.val]",
			 "[rast2]"};

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	/* init argument struct */
	arg = rtpg_nmapalgebraexpr_arg_init(argkwcount, argkw);
	if (arg == NULL)
	{
		elog(ERROR, "RASTER_nMapAlgebraExpr: Could not initialize argument structure");
		PG_RETURN_NULL();
	}

	/* let helper function process rastbandarg (0) */
	if (!rtpg_nmapalgebra_rastbandarg_process(arg->bandarg, PG_GETARG_ARRAYTYPE_P(0), &allnull, &allempty, &noband))
	{
		rtpg_nmapalgebraexpr_arg_destroy(arg);
		elog(ERROR, "RASTER_nMapAlgebra: Could not process rastbandarg");
		PG_RETURN_NULL();
	}

	POSTGIS_RT_DEBUGF(4, "allnull, allempty, noband = %u, %u, %u", allnull, allempty, noband);

	/* all rasters are NULL, return NULL */
	if (allnull == arg->bandarg->numraster)
	{
		elog(NOTICE, "All input rasters are NULL. Returning NULL");
		rtpg_nmapalgebraexpr_arg_destroy(arg);
		PG_RETURN_NULL();
	}

	/* only work on one or two rasters */
	if (arg->bandarg->numraster > 1)
		numraster = 2;
	else
		numraster = 1;

	/* pixel type (2) */
	if (!PG_ARGISNULL(2))
	{
		char *pixtypename = text_to_cstring(PG_GETARG_TEXT_P(2));

		/* Get the pixel type index */
		arg->bandarg->pixtype = rt_pixtype_index_from_name(pixtypename);
		if (arg->bandarg->pixtype == PT_END)
		{
			rtpg_nmapalgebraexpr_arg_destroy(arg);
			elog(ERROR, "RASTER_nMapAlgebraExpr: Invalid pixel type: %s", pixtypename);
			PG_RETURN_NULL();
		}
	}
	POSTGIS_RT_DEBUGF(4, "pixeltype: %d", arg->bandarg->pixtype);

	/* extent type (3) */
	if (!PG_ARGISNULL(3))
	{
		char *extenttypename = rtpg_strtoupper(rtpg_trim(text_to_cstring(PG_GETARG_TEXT_P(3))));
		arg->bandarg->extenttype = rt_util_extent_type(extenttypename);
	}

	if (arg->bandarg->extenttype == ET_CUSTOM)
	{
		if (numraster < 2)
		{
			elog(NOTICE, "CUSTOM extent type not supported. Defaulting to FIRST");
			arg->bandarg->extenttype = ET_FIRST;
		}
		else
		{
			elog(NOTICE, "CUSTOM extent type not supported. Defaulting to INTERSECTION");
			arg->bandarg->extenttype = ET_INTERSECTION;
		}
	}
	else if (numraster < 2)
		arg->bandarg->extenttype = ET_FIRST;

	POSTGIS_RT_DEBUGF(4, "extenttype: %d", arg->bandarg->extenttype);

	/* nodatanodataval (6) */
	if (!PG_ARGISNULL(6))
	{
		arg->callback.nodatanodata.hasval = 1;
		arg->callback.nodatanodata.val = PG_GETARG_FLOAT8(6);
	}

	nothing_to_do = false;
	/* all rasters are empty, return empty raster */
	if (allempty == arg->bandarg->numraster)
	{
		elog(NOTICE, "All input rasters are empty. Returning empty raster");
		nothing_to_do = true;
	}
	/* all rasters don't have indicated band, return empty raster */
	else if (noband == arg->bandarg->numraster)
	{
		elog(NOTICE, "All input rasters do not have bands at indicated indexes. Returning empty raster");
		nothing_to_do = true;
	}
	if (nothing_to_do)
	{
		rtpg_nmapalgebraexpr_arg_destroy(arg);

		raster = rt_raster_new(0, 0);
		if (raster == NULL)
		{
			elog(ERROR, "RASTER_nMapAlgebraExpr: Could not create empty raster");
			PG_RETURN_NULL();
		}

		pgraster = rt_raster_serialize(raster);
		rt_raster_destroy(raster);
		if (!pgraster)
			PG_RETURN_NULL();

		SET_VARSIZE(pgraster, pgraster->size);
		PG_RETURN_POINTER(pgraster);
	}

	/* connect SPI */
	if (SPI_connect() != SPI_OK_CONNECT)
	{
		rtpg_nmapalgebraexpr_arg_destroy(arg);
		elog(ERROR, "RASTER_nMapAlgebraExpr: Could not connect to the SPI manager");
		PG_RETURN_NULL();
	}

	/*
		process expressions

		exprpos elements are:
			1 - expression => spi_plan[0]
			4 - nodata1expr => spi_plan[1]
			5 - nodata2expr => spi_plan[2]
	*/
	for (int i = 0; i < arg->callback.exprcount; i++)
	{
		char *expr = NULL;
		char *tmp = NULL;
		char *sql = NULL;
		char place[12] = "$1";

		if (PG_ARGISNULL(exprpos[i]))
			continue;

		expr = text_to_cstring(PG_GETARG_TEXT_P(exprpos[i]));
		POSTGIS_RT_DEBUGF(3, "raw expr of argument #%d: %s", exprpos[i], expr);

		for (j = 0, k = 1; j < argkwcount; j++)
		{
			/* attempt to replace keyword with placeholder */
			len = 0;
			tmp = rtpg_strreplace(expr, argkw[j], place, &len);
			pfree(expr);
			expr = tmp;

			if (len)
			{
				POSTGIS_RT_DEBUGF(4, "kw #%d (%s) at pos $%d", j, argkw[j], k);
				arg->callback.expr[i].spi_argcount++;
				arg->callback.expr[i].spi_argpos[j] = k++;

				sprintf(place, "$%d", k);
			}
			else
				arg->callback.expr[i].spi_argpos[j] = 0;
		}

		len = strlen("SELECT (") + strlen(expr) + strlen(")::double precision");
		sql = (char *)palloc(len + 1);
		if (sql == NULL)
		{
			rtpg_nmapalgebraexpr_arg_destroy(arg);
			SPI_finish();
			elog(ERROR,
			     "RASTER_nMapAlgebraExpr: Could not allocate memory for expression parameter %d",
			     exprpos[i]);
			PG_RETURN_NULL();
		}

		memcpy(sql, "SELECT (", strlen("SELECT ("));
		memcpy(sql + strlen("SELECT ("), expr, strlen(expr));
		memcpy(sql + strlen("SELECT (") + strlen(expr), ")::double precision", strlen(")::double precision"));
		sql[len] = '\0';

		POSTGIS_RT_DEBUGF(3, "sql #%d: %s", exprpos[i], sql);

		/* prepared plan */
		if (arg->callback.expr[i].spi_argcount)
		{
			Oid *argtype = (Oid *)palloc(arg->callback.expr[i].spi_argcount * sizeof(Oid));
			POSTGIS_RT_DEBUGF(3, "expression parameter %d is a prepared plan", exprpos[i]);
			if (argtype == NULL)
			{
				pfree(sql);
				rtpg_nmapalgebraexpr_arg_destroy(arg);
				SPI_finish();
				elog(
				    ERROR,
				    "RASTER_nMapAlgebraExpr: Could not allocate memory for prepared plan argtypes of expression parameter %d",
				    exprpos[i]);
				PG_RETURN_NULL();
			}

			/* specify datatypes of parameters */
			for (j = 0, k = 0; j < argkwcount; j++)
			{
				if (arg->callback.expr[i].spi_argpos[j] < 1)
					continue;

				/* positions are INT4 */
				if ((strstr(argkw[j], "[rast.x]") != NULL) || (strstr(argkw[j], "[rast.y]") != NULL) ||
				    (strstr(argkw[j], "[rast1.x]") != NULL) ||
				    (strstr(argkw[j], "[rast1.y]") != NULL) ||
				    (strstr(argkw[j], "[rast2.x]") != NULL) || (strstr(argkw[j], "[rast2.y]") != NULL))
					argtype[k] = INT4OID;
				/* everything else is FLOAT8 */
				else
					argtype[k] = FLOAT8OID;

				k++;
			}

			arg->callback.expr[i].spi_plan = SPI_prepare(sql, arg->callback.expr[i].spi_argcount, argtype);
			pfree(sql);

			if (arg->callback.expr[i].spi_plan == NULL)
			{
				pfree(argtype);
				rtpg_nmapalgebraexpr_arg_destroy(arg);
				SPI_finish();
				elog(
				    ERROR,
				    "RASTER_nMapAlgebraExpr: Could not create prepared plan of expression parameter %d",
				    exprpos[i]);
				PG_RETURN_NULL();
			}

			if (rtpg_expr_fast_init(arg->callback.expr[i].spi_plan,
						arg->callback.expr[i].spi_argcount,
						argtype,
						&arg->callback.expr[i].fast) &&
			    arg->callback.econtext == NULL)
				arg->callback.econtext = CreateStandaloneExprContext();
			pfree(argtype);
		}
		/* no args, just execute query */
		else
		{
			POSTGIS_RT_DEBUGF(3, "expression parameter %d has no args, simply executing", exprpos[i]);
			spi_result = SPI_execute(sql, TRUE, 0);
			pfree(sql);

			if (spi_result != SPI_OK_SELECT || !SPI_tuptable || SPI_processed != 1)
			{
				rtpg_nmapalgebraexpr_arg_destroy(arg);
				SPI_finish();
				elog(ERROR,
				     "RASTER_nMapAlgebraExpr: Could not evaluate expression parameter %d",
				     exprpos[i]);
				PG_RETURN_NULL();
			}

			/* get output of prepared plan */
			tupdesc = SPI_tuptable->tupdesc;
			tuptable = SPI_tuptable;
			tuple = tuptable->vals[0];

			datum = SPI_getbinval(tuple, tupdesc, 1, &isnull);
			if (SPI_result == SPI_ERROR_NOATTRIBUTE)
			{
				if (SPI_tuptable)
					SPI_freetuptable(tuptable);
				rtpg_nmapalgebraexpr_arg_destroy(arg);
				SPI_finish();
				elog(ERROR,
				     "RASTER_nMapAlgebraExpr: Could not get result of expression parameter %d",
				     exprpos[i]);
				PG_RETURN_NULL();
			}

			if (!isnull)
			{
				arg->callback.expr[i].hasval = 1;
				arg->callback.expr[i].val = DatumGetFloat8(datum);
			}

			if (SPI_tuptable)
				SPI_freetuptable(tuptable);
		}
	}

	/* determine nodataval and possibly pixtype */
	/* band to check */
	switch (arg->bandarg->extenttype)
	{
	case ET_LAST:
	case ET_SECOND:
		if (numraster > 1)
			i = 1;
		else
			i = 0;
		break;
	default:
		i = 0;
		break;
	}
	/* find first viable band */
	if (!arg->bandarg->hasband[i])
	{
		for (i = 0; i < numraster; i++)
		{
			if (arg->bandarg->hasband[i])
				break;
		}
		if (i >= numraster)
			i = numraster - 1;
	}
	band = rt_raster_get_band(arg->bandarg->raster[i], arg->bandarg->nband[i]);

	/* set pixel type if PT_END */
	if (arg->bandarg->pixtype == PT_END)
		arg->bandarg->pixtype = rt_band_get_pixtype(band);

	/* set hasnodata and nodataval */
	arg->bandarg->hasnodata = rt_band_get_hasnodata_flag(band);
	arg->callback.hasnodata = arg->bandarg->hasnodata;
	if (arg->bandarg->hasnodata)
		rt_band_get_nodata(band, &(arg->bandarg->nodataval));
	else
		arg->bandarg->nodataval = rt_band_get_min_value(band);

	POSTGIS_RT_DEBUGF(4,
			  "pixtype, hasnodata, nodataval: %s, %d, %f",
			  rt_pixtype_name(arg->bandarg->pixtype),
			  arg->bandarg->hasnodata,
			  arg->bandarg->nodataval);

	/* init itrset */
	itrset = palloc(sizeof(struct rt_iterator_t) * numraster);
	if (itrset == NULL)
	{
		rtpg_nmapalgebraexpr_arg_destroy(arg);
		SPI_finish();
		elog(ERROR, "RASTER_nMapAlgebra: Could not allocate memory for iterator arguments");
		PG_RETURN_NULL();
	}

	/* set itrset */
	for (i = 0; i < numraster; i++)
	{
		itrset[i].raster = arg->bandarg->raster[i];
		itrset[i].nband = arg->bandarg->nband[i];
		itrset[i].nbnodata = 1;
	}

	/* pass everything to iterator */
	success = rt_raster_iterator(itrset,
				     numraster,
				     arg->bandarg->extenttype,
				     arg->bandarg->cextent,
				     arg->bandarg->pixtype,
				     arg->bandarg->hasnodata,
				     arg->bandarg->nodataval,
				     0,
				     0,
				     NULL,
				     &(arg->callback),
				     rtpg_nmapalgebraexpr_callback,
				     &raster);

	pfree(itrset);
	rtpg_nmapalgebraexpr_arg_destroy(arg);

	if (!success)
	{
		SPI_finish();
		elog(ERROR, "RASTER_nMapAlgebraExpr: Could not run raster iterator function");
		PG_RETURN_NULL();
	}
	else if (raster == NULL)
	{
		SPI_finish();
		PG_RETURN_NULL();
	}

	/* switch to prior memory context to ensure memory allocated in correct context */
	MemoryContextSwitchTo(mainMemCtx);

	pgraster = rt_raster_serialize(raster);
	rt_raster_destroy(raster);

	/* finish SPI */
	SPI_finish();

	if (!pgraster)
		PG_RETURN_NULL();

	SET_VARSIZE(pgraster, pgraster->size);
	PG_RETURN_POINTER(pgraster);
}

/* ---------------------------------------------------------------- */
/*  ST_Union aggregate functions                                    */
/* ---------------------------------------------------------------- */

typedef enum
{
	UT_LAST = 0,
	UT_FIRST,
	UT_MIN,
	UT_MAX,
	UT_COUNT,
	UT_SUM,
	UT_MEAN,
	UT_RANGE
} rtpg_union_type;

/* internal function translating text of UNION type to enum */
static rtpg_union_type
rtpg_uniontype_index_from_name(const char *cutype)
{
	assert(cutype && strlen(cutype) > 0);

	if (strcmp(cutype, "LAST") == 0)
		return UT_LAST;
	else if (strcmp(cutype, "FIRST") == 0)
		return UT_FIRST;
	else if (strcmp(cutype, "MIN") == 0)
		return UT_MIN;
	else if (strcmp(cutype, "MAX") == 0)
		return UT_MAX;
	else if (strcmp(cutype, "COUNT") == 0)
		return UT_COUNT;
	else if (strcmp(cutype, "SUM") == 0)
		return UT_SUM;
	else if (strcmp(cutype, "MEAN") == 0)
		return UT_MEAN;
	else if (strcmp(cutype, "RANGE") == 0)
		return UT_RANGE;

	return UT_LAST;
}

typedef struct rtpg_union_band_arg_t *rtpg_union_band_arg;
struct rtpg_union_band_arg_t {
	int nband; /* source raster's band index, 0-based */
	rtpg_union_type uniontype;

	/* Arithmetic uses the input type, independently of NoData storage. */
	bool has_input;
	rt_pixtype result_pixtype;
	double result_nodata;
	Bitmapset *scaled; /* SUM pixels outside the range of double precision */

	uint32_t numraster;
	rt_raster *raster;
};

typedef struct rtpg_union_arg_t *rtpg_union_arg;
struct rtpg_union_arg_t {
	uint32_t numband; /* number of bandargs */
	rtpg_union_band_arg bandarg;
};

static void
rtpg_union_arg_destroy(rtpg_union_arg arg)
{
	int k = 0;

	if (arg->bandarg != NULL)
	{
		for (uint32_t i = 0; i < arg->numband; i++)
		{
			bms_free(arg->bandarg[i].scaled);
			if (!arg->bandarg[i].numraster)
				continue;

			for (uint32_t j = 0; j < arg->bandarg[i].numraster; j++)
			{
				if (arg->bandarg[i].raster[j] == NULL)
					continue;

				for (k = rt_raster_get_num_bands(arg->bandarg[i].raster[j]) - 1; k >= 0; k--)
					rt_band_destroy(rt_raster_get_band(arg->bandarg[i].raster[j], k));
				rt_raster_destroy(arg->bandarg[i].raster[j]);
			}

			pfree(arg->bandarg[i].raster);
		}

		pfree(arg->bandarg);
	}

	pfree(arg);
}

typedef struct {
	rtpg_union_type type;
	rt_pixtype result_pixtype;
	bool hasnodata;
	double nodataval;
	bool collision;
	bool missing;
	bool promote;
	bool final;
	bool combine;
	const Bitmapset *scaled;
	const Bitmapset *scaled_b;
	Bitmapset *next_scaled;
	uint16_t src_width;
	uint16_t src_width_b;
	int32_t dst_index;
} rtpg_union_pixel;

/* Conversion precedes the choice of a spare NoData marker. A gap in
 * another part of the raster must not change the resulting values. */
static double
rtpg_union_convert(rt_pixtype type, double value)
{
	switch (type)
	{
	case PT_1BB:
		return rt_util_clamp_to_1BB(value);
	case PT_2BUI:
		return rt_util_clamp_to_2BUI(value);
	case PT_4BUI:
		return rt_util_clamp_to_4BUI(value);
	case PT_8BSI:
		return rt_util_clamp_to_8BSI(value);
	case PT_8BUI:
		return rt_util_clamp_to_8BUI(value);
	case PT_16BSI:
		return rt_util_clamp_to_16BSI(value);
	case PT_16BUI:
		return rt_util_clamp_to_16BUI(value);
	case PT_32BSI:
		return rt_util_clamp_to_32BSI(value);
	case PT_32BUI:
		return rt_util_clamp_to_32BUI(value);
	case PT_16BF:
		return rt_util_float16_to_float(rt_util_float_to_float16(rt_util_clamp_to_16F(value)));
	case PT_32BF:
		return rt_util_clamp_to_32F(value);
	default:
		return value;
	}
}

/* A sum can exceed DBL_MAX before cancellation or division. Only those
 * pixels use units of 2^64, enough headroom for any int64 row count.
 * Keep ordinary values, including subnormal ones, in their own units. */
enum
{
	UNION_SUM_SHIFT = 64
};

static double
rtpg_union_add(double a, bool scaled_a, double b, bool scaled_b, bool *out_scaled)
{
	double sum;

	if (!scaled_a && !scaled_b)
	{
		sum = a + b;
		if (!isinf(sum) || !isfinite(a) || !isfinite(b))
		{
			*out_scaled = false;
			return sum;
		}
		sum = ldexp(a, -UNION_SUM_SHIFT) + ldexp(b, -UNION_SUM_SHIFT);
	}
	else if (scaled_a && !scaled_b)
		sum = a + ldexp(b, -UNION_SUM_SHIFT);
	else if (!scaled_a && scaled_b)
		sum = ldexp(a, -UNION_SUM_SHIFT) + b;
	else
		sum = a + b;

	*out_scaled = isfinite(sum) && fabs(sum) > ldexp(DBL_MAX, -UNION_SUM_SHIFT);
	return *out_scaled ? sum : ldexp(sum, UNION_SUM_SHIFT);
}

static int
rtpg_union_callback(rt_iterator_arg arg, void *userarg, double *value, int *nodata)
{
	rtpg_union_pixel *pixel = userarg;
	bool missing_a, missing_b, scaled_a, scaled_b, scaled;
	double a, b;

	if (!arg || arg->rasters != 2 || arg->rows != 1 || arg->columns != 1)
		elog(ERROR, "rtpg_union_callback: Invalid arguments passed to callback");

	missing_a = arg->nodata[0][0][0];
	missing_b = arg->nodata[1][0][0];
	a = arg->values[0][0][0];
	b = arg->values[1][0][0];
	*nodata = 0;

	/* The iterator visits every output cell in row-major order. */
	if (pixel->type == UT_SUM)
		pixel->dst_index++;

	if (pixel->type == UT_COUNT)
	{
		*value = (missing_a ? 0 : a) + (missing_b ? 0 : (pixel->combine ? b : 1));
		return 1;
	}

	/* MEAN and RANGE combine two intermediate bands in the final pass. */
	if ((missing_a && missing_b) ||
	    ((pixel->type == UT_MEAN || pixel->type == UT_RANGE) && (missing_a || missing_b)) ||
	    (pixel->type == UT_MEAN && a == 0))
	{
		*nodata = 1;
		pixel->missing = true;
		return 1;
	}

	scaled_a = pixel->scaled && !missing_a &&
		   bms_is_member(arg->src_pixel[0][1] * pixel->src_width + arg->src_pixel[0][0], pixel->scaled);
	scaled_b = pixel->scaled_b && !missing_b &&
		   bms_is_member(arg->src_pixel[1][1] * pixel->src_width_b + arg->src_pixel[1][0], pixel->scaled_b);
	scaled = scaled_a;
	if (missing_a)
	{
		*value = b;
		scaled = scaled_b;
	}
	else if (missing_b)
	{
		*value = a;
		scaled = scaled_a;
	}
	else
	{
		switch (pixel->type)
		{
		case UT_FIRST:
			*value = a;
			break;
		case UT_MIN:
			*value = float8_min(a, b);
			break;
		case UT_MAX:
			*value = float8_max(a, b);
			break;
		case UT_SUM:
			*value = rtpg_union_add(a, scaled_a, b, scaled_b, &scaled);
			break;
		case UT_MEAN:
			*value = b / a;
			break;
		case UT_RANGE:
			*value = b - a;
			break;
		default:
			*value = b;
			break;
		}
	}

	if (scaled)
	{
		if (pixel->final)
			*value = ldexp(*value, UNION_SUM_SHIFT);
		else
			pixel->next_scaled = bms_add_member(pixel->next_scaled, pixel->dst_index);
	}

	/* The narrow band writers clip infinities. Retry before committing
	 * such a value to the working band, even if it has no NoData marker. */
	if ((pixel->result_pixtype == PT_16BF || pixel->result_pixtype == PT_32BF) && isinf(*value))
	{
		pixel->promote = true;
		return 1;
	}

	/* A valid result may equal the chosen marker, even if neither input
	 * did. Once stored in the band these two cases are indistinguishable.
	 * Keep converting even after a collision so a PT_64BF retry scan sees
	 * the exact stored output values. */
	if (pixel->final || pixel->hasnodata)
	{
		double stored = rtpg_union_convert(pixel->result_pixtype, *value);

		/* A SUM or RANGE can exceed the input type. Preserve it for
		 * subsequent operations such as a mean of per-row totals. */
		if (pixel->final && pixel->type != UT_MEAN && stored != *value && isfinite(*value))
			pixel->promote = true;
		*value = stored;
		if (pixel->hasnodata && !pixel->collision && FLT_EQ(*value, pixel->nodataval))
			pixel->collision = true;
	}
	return 1;
}

/* Normally only the incoming tile needs processing. If the output format
 * changes, recompute the full extent so existing gaps use the new marker. */
static bool
rtpg_union_iterator(rt_iterator inputs,
		    rtpg_union_band_arg band,
		    rtpg_union_type type,
		    rt_pixtype pixtype,
		    bool hasnodata,
		    double nodataval,
		    bool *copy_lines,
		    bool combine,
		    const Bitmapset *scaled_b,
		    rt_raster *result)
{
	rtpg_union_pixel pixel = {0};
	bool copy = copy_lines && *copy_lines;

	pixel.type = type;
	pixel.combine = combine;
	pixel.final = !copy_lines;
	pixel.result_pixtype = pixel.final ? band->result_pixtype : pixtype;
	pixel.hasnodata = hasnodata;
	if ((type == UT_SUM || type == UT_MEAN) && band->scaled)
	{
		pixel.scaled = band->scaled;
		pixel.src_width = rt_raster_get_width(inputs[0].raster);
		copy = false;
	}
	if ((type == UT_SUM || type == UT_MEAN) && scaled_b)
	{
		pixel.scaled_b = scaled_b;
		pixel.src_width_b = rt_raster_get_width(inputs[1].raster);
		copy = false;
	}

	for (;;)
	{
		rt_extenttype extent = copy ? ET_LAST : ET_UNION;
		bool retry_extent;
		bool find_64bf;
		bool found_nodata;

		CHECK_FOR_INTERRUPTS();

		/* Compare against the marker as stored in this pass. A wider retry
		 * can still use the original value without narrow conversion. */
		pixel.nodataval = pixel.hasnodata ? rtpg_union_convert(pixtype, nodataval) : nodataval;
		pixel.collision = pixel.missing = false;
		pixel.dst_index = -1;
		if (!rt_raster_iterator(inputs,
					2,
					extent,
					NULL,
					pixtype,
					pixel.hasnodata,
					pixel.nodataval,
					0,
					0,
					NULL,
					&pixel,
					rtpg_union_callback,
					result))
			return false;
		/* A partial tile's bitmap uses different offsets from the union. */
		retry_extent = copy && pixel.next_scaled;
		if (!retry_extent && !pixel.promote && !pixel.collision && (pixel.hasnodata || !pixel.missing))
		{
			if (copy_lines)
				*copy_lines = copy;
			if (type == UT_SUM && !pixel.final)
			{
				bms_free(band->scaled);
				band->scaled = pixel.next_scaled;
			}
			return true;
		}

		find_64bf = !retry_extent && !pixel.promote && pixel.collision && pixel.missing && pixtype == PT_64BF;
		found_nodata = !find_64bf || rt_band_find_unused_nodata(rt_raster_get_band(*result, 0), &nodataval);

		rt_band_destroy(rt_raster_get_band(*result, 0));
		rt_raster_destroy(*result);
		*result = NULL;
		copy = false;
		bms_free(pixel.next_scaled);
		pixel.next_scaled = NULL;
		if (!found_nodata)
		{
			CHECK_FOR_INTERRUPTS();
			return false;
		}
		if (find_64bf)
		{
			pixel.hasnodata = true;
			continue;
		}
		if (retry_extent)
			continue;
		if (pixel.promote)
		{
			pixtype = pixel.result_pixtype = PT_64BF;
			pixel.promote = false;
			continue;
		}
		/* A complete result needs no marker. The full pass can reveal
		 * gaps outside the incoming tile, in which case retry below. */
		if (!pixel.missing)
		{
			pixel.hasnodata = false;
			continue;
		}

		/* Keep integer storage when a wider signed type can hold both the
		 * original values and a marker outside their range. */
		pixel.hasnodata = true;
		if (pixtype <= PT_8BUI)
			pixtype = PT_16BSI;
		else if (pixtype <= PT_16BUI)
			pixtype = PT_32BSI;
		else if (pixtype != PT_64BF)
			pixtype = PT_64BF;
		else
		{
			nodataval = rt_pixtype_get_min_value(PT_64BF);
			continue;
		}
		nodataval = pixtype == PT_64BF ? get_float8_nan() : rt_pixtype_get_min_value(pixtype);
	}
}

/* called for ST_Union(raster, unionarg[]) */
static int
rtpg_union_unionarg_process(rtpg_union_arg arg, ArrayType *array)
{
	Oid etype;
	Datum *e;
	bool *nulls;
	int16 typlen;
	bool typbyval;
	char typalign;
	int nelems = 0;
	uint32_t n;

	HeapTupleHeader tup;
	bool isnull;
	Datum tupv;

	int nband = 1;
	char *utypename = NULL;
	rtpg_union_type utype = UT_LAST;

	etype = ARR_ELEMTYPE(array);
	get_typlenbyvalalign(etype, &typlen, &typbyval, &typalign);

	deconstruct_array(array, etype, typlen, typbyval, typalign, &e, &nulls, &nelems);

	if (nelems <= 0)
	{
		elog(ERROR, "rtpg_union_unionarg_process: Invalid argument for unionarg");
		return 0;
	}
	n = (uint32_t)nelems;

	/* prep arg */
	arg->numband = n;
	arg->bandarg = palloc0(sizeof(struct rtpg_union_band_arg_t) * arg->numband);
	if (arg->bandarg == NULL)
	{
		elog(ERROR, "rtpg_union_unionarg_process: Could not allocate memory for band information");
		return 0;
	}

	/* Compact non-NULL inputs as they are processed. */
	for (uint32_t i = 0, k = 0; i < n; i++)
	{
		if (nulls[i])
		{
			arg->numband--;
			continue;
		}

		POSTGIS_RT_DEBUGF(4, "Processing unionarg at index %u", i);

		/* each element is a tuple */
		tup = (HeapTupleHeader)DatumGetPointer(e[i]);
		if (!tup)
		{
			elog(ERROR, "rtpg_union_unionarg_process: Invalid argument for unionarg");
			return 0;
		}

		/* first element, bandnum */
		tupv = GetAttributeByName(tup, "nband", &isnull);
		if (isnull)
		{
			nband = i + 1;
			elog(NOTICE, "First argument (nband) of unionarg is NULL.  Assuming nband = %d", nband);
		}
		else
			nband = DatumGetInt32(tupv);

		if (nband < 1)
		{
			elog(ERROR, "rtpg_union_unionarg_process: Band number must be greater than zero (1-based)");
			return 0;
		}

		/* second element, uniontype */
		tupv = GetAttributeByName(tup, "uniontype", &isnull);
		if (isnull)
		{
			elog(NOTICE, "Second argument (uniontype) of unionarg is NULL.  Assuming uniontype = LAST");
			utype = UT_LAST;
		}
		else
		{
			utypename = text_to_cstring((text *)DatumGetPointer(tupv));
			utype = rtpg_uniontype_index_from_name(rtpg_strtoupper(utypename));
		}

		arg->bandarg[k].uniontype = utype;
		arg->bandarg[k].nband = nband - 1;
		arg->bandarg[k].raster = NULL;

		if (utype != UT_MEAN && utype != UT_RANGE)
		{
			arg->bandarg[k].numraster = 1;
		}
		else
			arg->bandarg[k].numraster = 2;
		k++;
	}
	if (!arg->numband)
	{
		elog(ERROR, "rtpg_union_unionarg_process: Invalid argument for unionarg");
		return 0;
	}

	if (arg->numband < n)
	{
		arg->bandarg = repalloc(arg->bandarg, sizeof(struct rtpg_union_band_arg_t) * arg->numband);
		if (arg->bandarg == NULL)
		{
			elog(ERROR, "rtpg_union_unionarg_process: Could not reallocate memory for band information");
			return 0;
		}
	}

	return 1;
}

/* called for ST_Union(raster) */
static int
rtpg_union_noarg(rtpg_union_arg arg, rt_raster raster)
{
	uint32_t numbands;
	uint32_t first_new_band;

	if (rt_raster_is_empty(raster))
		return 1;

	numbands = rt_raster_get_num_bands(raster);
	if (numbands <= arg->numband)
		return 1;

	/* more bands to process */
	POSTGIS_RT_DEBUG(4, "input raster has more bands, adding more bandargs");
	if (arg->numband)
	{
		uint32_t prev = arg->numband;
		arg->bandarg = repalloc(arg->bandarg, sizeof(struct rtpg_union_band_arg_t) * numbands);
		if (arg->bandarg)
			memset(arg->bandarg + prev, 0, sizeof(struct rtpg_union_band_arg_t) * (numbands - prev));
	}
	else
		arg->bandarg = palloc0(sizeof(struct rtpg_union_band_arg_t) * numbands);
	if (arg->bandarg == NULL)
	{
		elog(ERROR, "rtpg_union_noarg: Could not reallocate memory for band information");
		return 0;
	}

	first_new_band = arg->numband;
	arg->numband = numbands;
	for (uint32_t i = first_new_band; i < arg->numband; i++)
	{
		POSTGIS_RT_DEBUGF(4, "Adding bandarg for band at index %u", i);
		arg->bandarg[i].uniontype = UT_LAST;
		arg->bandarg[i].nband = i;
		arg->bandarg[i].numraster = 1;

		arg->bandarg[i].raster = (rt_raster *)palloc(sizeof(rt_raster) * arg->bandarg[i].numraster);
		if (arg->bandarg[i].raster == NULL)
		{
			elog(ERROR, "rtpg_union_noarg: Could not allocate memory for working rasters");
			return 0;
		}
		memset(arg->bandarg[i].raster, 0, sizeof(rt_raster) * arg->bandarg[i].numraster);

		/* add new working rt_raster but only if working raster already exists */
		if (!rt_raster_is_empty(arg->bandarg[0].raster[0]))
		{
			arg->bandarg[i].raster[0] = rt_raster_clone(arg->bandarg[0].raster[0], 0); /* shallow clone */
			if (arg->bandarg[i].raster[0] == NULL)
			{
				elog(ERROR, "rtpg_union_noarg: Could not create working raster");
				return 0;
			}
		}
	}

	return 1;
}

/* A band without a NoData value covers its whole rectangle. Two aligned
 * rectangles can also cover their union by spanning it along the same axis. */
static bool
rtpg_union_full_coverage(rt_raster a, rt_raster b, rt_raster extent, bool full_a, bool full_b)
{
	const uint16_t width = rt_raster_get_width(extent);
	const uint16_t height = rt_raster_get_height(extent);
	const uint16_t aw = rt_raster_get_width(a), ah = rt_raster_get_height(a);
	const uint16_t bw = rt_raster_get_width(b), bh = rt_raster_get_height(b);

	if ((full_a && aw == width && ah == height) || (full_b && bw == width && bh == height))
		return true;

	return full_a && full_b &&
	       ((aw == width && bw == width && ah + bh >= height) ||
		(ah == height && bh == height && aw + bw >= width));
}

/* UNION aggregate transition function */
PG_FUNCTION_INFO_V1(RASTER_union_transfn);
Datum
RASTER_union_transfn(PG_FUNCTION_ARGS)
{
	MemoryContext aggcontext;
	MemoryContext oldcontext;
	rtpg_union_arg iwr = NULL;
	int skiparg = 0;

	rt_pgraster *pgraster = NULL;
	rt_raster raster = NULL;
	rt_raster _raster = NULL;
	rt_band _band = NULL;
	int nband = 1;
	bool success = true;
	int isempty[2] = {0};
	int hasband[2] = {0};
	int nargs = 0;
	double _offset[4] = {0.};
	int nbnodata = 0; /* 1 if adding bands */

	int k = 0;

	rt_iterator itrset;
	char *utypename = NULL;
	rtpg_union_type utype = UT_LAST;
	rt_pixtype pixtype = PT_END;
	int hasnodata = 1;
	double nodataval = 0;

	rt_raster iraster = NULL;
	rt_band iband = NULL;
	int reuserast = 0;
	int y = 0;
	uint16_t _dim[2] = {0};
	void *vals = NULL;
	uint16_t nvals = 0;

	POSTGIS_RT_DEBUG(3, "Starting...");

	/* cannot be called directly as this is exclusive aggregate function */
	if (!AggCheckCallContext(fcinfo, &aggcontext))
	{
		elog(ERROR, "RASTER_union_transfn: Cannot be called in a non-aggregate context");
		PG_RETURN_NULL();
	}

	/* switch to aggcontext */
	oldcontext = MemoryContextSwitchTo(aggcontext);

	if (PG_ARGISNULL(0))
	{
		POSTGIS_RT_DEBUG(3, "Creating state variable");
		/* allocate container in aggcontext */
		iwr = MemoryContextAlloc(aggcontext, sizeof(struct rtpg_union_arg_t));
		if (iwr == NULL)
		{
			MemoryContextSwitchTo(oldcontext);
			elog(ERROR, "RASTER_union_transfn: Could not allocate memory for state variable");
			PG_RETURN_NULL();
		}

		iwr->numband = 0;
		iwr->bandarg = NULL;

		skiparg = 0;
	}
	else
	{
		POSTGIS_RT_DEBUG(3, "State variable already exists");
		iwr = (rtpg_union_arg)PG_GETARG_POINTER(0);
		skiparg = 1;
	}

	/* raster arg is NOT NULL */
	if (!PG_ARGISNULL(1))
	{
		/* deserialize raster */
		pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(1));

		/* Get raster object */
		raster = rt_raster_deserialize(pgraster, FALSE);
		if (raster == NULL)
		{

			rtpg_union_arg_destroy(iwr);
			PG_FREE_IF_COPY(pgraster, 1);

			MemoryContextSwitchTo(oldcontext);
			elog(ERROR, "RASTER_union_transfn: Could not deserialize raster");
			PG_RETURN_NULL();
		}
	}

	/* process additional args if needed */
	nargs = PG_NARGS();
	POSTGIS_RT_DEBUGF(4, "nargs = %d", nargs);
	if (nargs > 2)
	{
		POSTGIS_RT_DEBUG(4, "processing additional arguments");

		/* if more than 2 arguments, determine the type of argument 3 */
		/* band number, UNION type or unionarg */
		if (!PG_ARGISNULL(2))
		{
			Oid calltype = get_fn_expr_argtype(fcinfo->flinfo, 2);

			switch (calltype)
			{
			/* UNION type */
			case TEXTOID: {
				uint32_t idx = 0;
				uint32_t numband = 0;

				POSTGIS_RT_DEBUG(4, "Processing arg 3 as UNION type");
				nbnodata = 1;

				MemoryContextSwitchTo(oldcontext);
				utypename = text_to_cstring(PG_GETARG_TEXT_P(2));
				MemoryContextSwitchTo(aggcontext);
				utype = rtpg_uniontype_index_from_name(rtpg_strtoupper(utypename));
				POSTGIS_RT_DEBUGF(4, "Union type: %s", utypename);

				POSTGIS_RT_DEBUGF(4, "iwr->numband: %u", iwr->numband);
				/* Zero-sized rasters can carry bands but contribute no pixels. */
				if (!rt_raster_is_empty(raster))
				{
					idx = iwr->numband;
					numband = rt_raster_get_num_bands(raster);
					POSTGIS_RT_DEBUGF(4, "numband: %u", numband);

					/* only worry about appended bands */
					if (numband > iwr->numband)
						iwr->numband = numband;
				}

				if (!iwr->numband)
					iwr->numband = 1;
				POSTGIS_RT_DEBUGF(4, "iwr->numband: %u", iwr->numband);
				POSTGIS_RT_DEBUGF(4, "numband, idx: %u, %u", numband, idx);

				/* bandarg set. only possible after the first call to function */
				if (iwr->bandarg)
				{
					/* only reallocate if new bands need to be added */
					if (numband > idx)
					{
						POSTGIS_RT_DEBUG(4, "Reallocating iwr->bandarg");
						iwr->bandarg = repalloc(
						    iwr->bandarg, sizeof(struct rtpg_union_band_arg_t) * iwr->numband);
						if (iwr->bandarg)
							memset(iwr->bandarg + idx,
							       0,
							       sizeof(struct rtpg_union_band_arg_t) *
								   (iwr->numband - idx));
					}
					/* prevent initial values step happening below */
					else
						idx = iwr->numband;
				}
				/* bandarg not set, first call to function */
				else
				{
					POSTGIS_RT_DEBUG(4, "Allocating iwr->bandarg");
					iwr->bandarg = palloc0(sizeof(struct rtpg_union_band_arg_t) * iwr->numband);
				}
				if (iwr->bandarg == NULL)
				{

					rtpg_union_arg_destroy(iwr);
					if (raster != NULL)
					{
						rt_raster_destroy(raster);
						PG_FREE_IF_COPY(pgraster, 1);
					}

					MemoryContextSwitchTo(oldcontext);
					elog(ERROR,
					     "RASTER_union_transfn: Could not allocate memory for band information");
					PG_RETURN_NULL();
				}

				/* set initial values for bands that are "new" */
				for (uint32_t i = idx; i < iwr->numband; i++)
				{
					iwr->bandarg[i].uniontype = utype;
					iwr->bandarg[i].nband = i;

					if (utype == UT_MEAN || utype == UT_RANGE)
					{
						iwr->bandarg[i].numraster = 2;
					}
					else
						iwr->bandarg[i].numraster = 1;
					iwr->bandarg[i].raster = NULL;
				}

				break;
			}
			/* band number */
			case INT2OID:
			case INT4OID:
				if (skiparg)
					break;

				POSTGIS_RT_DEBUG(4, "Processing arg 3 as band number");
				nband = PG_GETARG_INT32(2);
				if (nband < 1)
				{

					rtpg_union_arg_destroy(iwr);
					if (raster != NULL)
					{
						rt_raster_destroy(raster);
						PG_FREE_IF_COPY(pgraster, 1);
					}

					MemoryContextSwitchTo(oldcontext);
					elog(ERROR,
					     "RASTER_union_transfn: Band number must be greater than zero (1-based)");
					PG_RETURN_NULL();
				}

				iwr->numband = 1;
				iwr->bandarg = palloc0(sizeof(struct rtpg_union_band_arg_t) * iwr->numband);
				if (iwr->bandarg == NULL)
				{

					rtpg_union_arg_destroy(iwr);
					if (raster != NULL)
					{
						rt_raster_destroy(raster);
						PG_FREE_IF_COPY(pgraster, 1);
					}

					MemoryContextSwitchTo(oldcontext);
					elog(ERROR,
					     "RASTER_union_transfn: Could not allocate memory for band information");
					PG_RETURN_NULL();
				}

				iwr->bandarg[0].uniontype = UT_LAST;
				iwr->bandarg[0].nband = nband - 1;

				iwr->bandarg[0].numraster = 1;
				iwr->bandarg[0].raster = NULL;
				break;
			/* only other type allowed is unionarg */
			default:
				if (skiparg)
					break;

				POSTGIS_RT_DEBUG(4, "Processing arg 3 as unionarg");
				if (!rtpg_union_unionarg_process(iwr, PG_GETARG_ARRAYTYPE_P(2)))
				{

					rtpg_union_arg_destroy(iwr);
					if (raster != NULL)
					{
						rt_raster_destroy(raster);
						PG_FREE_IF_COPY(pgraster, 1);
					}

					MemoryContextSwitchTo(oldcontext);
					elog(ERROR, "RASTER_union_transfn: Could not process unionarg");
					PG_RETURN_NULL();
				}

				break;
			}
		}

		/* UNION type */
		/* bandarg is only set when the band argument is not NULL */
		if (nargs > 3 && !PG_ARGISNULL(3) && iwr->numband > 0)
		{
			MemoryContextSwitchTo(oldcontext);
			utypename = text_to_cstring(PG_GETARG_TEXT_P(3));
			MemoryContextSwitchTo(aggcontext);
			utype = rtpg_uniontype_index_from_name(rtpg_strtoupper(utypename));
			iwr->bandarg[0].uniontype = utype;
			POSTGIS_RT_DEBUGF(4, "Union type: %s", utypename);

			if (utype == UT_MEAN || utype == UT_RANGE)
			{
				iwr->bandarg[0].numraster = 2;
			}
		}

		/* allocate space for pointers to rt_raster */
		for (uint32_t i = 0; i < iwr->numband; i++)
		{
			POSTGIS_RT_DEBUGF(4, "iwr->bandarg[%u].raster @ %p", i, iwr->bandarg[i].raster);

			/* no need to allocate */
			if (iwr->bandarg[i].raster != NULL)
				continue;

			POSTGIS_RT_DEBUGF(4, "Allocating space for working rasters of band %u", i);

			iwr->bandarg[i].raster = (rt_raster *)palloc(sizeof(rt_raster) * iwr->bandarg[i].numraster);
			if (iwr->bandarg[i].raster == NULL)
			{

				rtpg_union_arg_destroy(iwr);
				if (raster != NULL)
				{
					rt_raster_destroy(raster);
					PG_FREE_IF_COPY(pgraster, 1);
				}

				MemoryContextSwitchTo(oldcontext);
				elog(ERROR, "RASTER_union_transfn: Could not allocate memory for working raster(s)");
				PG_RETURN_NULL();
			}

			memset(iwr->bandarg[i].raster, 0, sizeof(rt_raster) * iwr->bandarg[i].numraster);

			/* add new working rt_raster but only if working raster already exists */
			if (i > 0 && !rt_raster_is_empty(iwr->bandarg[0].raster[0]))
			{
				for (uint32_t j = 0; j < iwr->bandarg[i].numraster; j++)
				{
					iwr->bandarg[i].raster[j] =
					    rt_raster_clone(iwr->bandarg[0].raster[0], 0); /* shallow clone */
					if (iwr->bandarg[i].raster[j] == NULL)
					{

						rtpg_union_arg_destroy(iwr);
						if (raster != NULL)
						{
							rt_raster_destroy(raster);
							PG_FREE_IF_COPY(pgraster, 1);
						}

						MemoryContextSwitchTo(oldcontext);
						elog(ERROR, "RASTER_union_transfn: Could not create working raster");
						PG_RETURN_NULL();
					}
				}
			}
		}
	}
	/* only raster, no additional args */
	/* only do this if raster isn't empty */
	else
	{
		POSTGIS_RT_DEBUG(4, "no additional args, checking input raster");
		nbnodata = 1;
		if (!rtpg_union_noarg(iwr, raster))
		{

			rtpg_union_arg_destroy(iwr);
			if (raster != NULL)
			{
				rt_raster_destroy(raster);
				PG_FREE_IF_COPY(pgraster, 1);
			}

			MemoryContextSwitchTo(oldcontext);
			elog(ERROR, "RASTER_union_transfn: Could not check and balance number of bands");
			PG_RETURN_NULL();
		}
	}

	/* init itrset */
	itrset = palloc(sizeof(struct rt_iterator_t) * 2);
	if (itrset == NULL)
	{

		rtpg_union_arg_destroy(iwr);
		if (raster != NULL)
		{
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 1);
		}

		MemoryContextSwitchTo(oldcontext);
		elog(ERROR, "RASTER_union_transfn: Could not allocate memory for iterator arguments");
		PG_RETURN_NULL();
	}

	/* by band to UNION */
	for (uint32_t i = 0; i < iwr->numband; i++)
	{

		rtpg_union_band_arg band = &iwr->bandarg[i];
		bool first_input = false;

		/* by raster */
		for (uint32_t j = 0; j < band->numraster; j++)
		{
			rt_raster working = iwr->bandarg[i].raster[j];
			rt_band input;
			bool full_working, full_input, copy_lines;

			iraster = NULL;
			reuserast = 0;

			/* type of union */
			utype = iwr->bandarg[i].uniontype;

			/* raster flags */
			isempty[0] = rt_raster_is_empty(working);
			isempty[1] = rt_raster_is_empty(raster);

			hasband[0] = !isempty[0] && rt_raster_has_band(working, 0);
			hasband[1] = !isempty[1] && rt_raster_has_band(raster, iwr->bandarg[i].nband);

			input = hasband[1] ? rt_raster_get_band(raster, iwr->bandarg[i].nband) : NULL;
			_band = hasband[0] ? rt_raster_get_band(working, 0) : input;
			full_working = hasband[0] && !rt_band_get_hasnodata_flag(_band);
			full_input = input && !rt_band_get_hasnodata_flag(input);

			pixtype = _band ? rt_band_get_pixtype(_band) : PT_64BF;
			hasnodata = !_band || rt_band_get_hasnodata_flag(_band);
			nodataval = rt_pixtype_get_min_value(pixtype);
			if (_band && hasnodata)
				rt_band_get_nodata(_band, &nodataval);

			/* A leading bandless raster contributes its extent, but its
			 * placeholder must not determine the type of the first real band.
			 * Apply that band's format to both passes of MEAN and RANGE. */
			if (j == 0)
			{
				if (!hasband[0])
				{
					band->has_input = false;
					band->result_pixtype = PT_64BF;
					band->result_nodata = rt_pixtype_get_min_value(PT_64BF);
					band->scaled = NULL;
				}
				first_input = input && !band->has_input;
			}
			if (first_input)
			{
				band->has_input = true;
				pixtype = rt_band_get_pixtype(input);
				nodataval = rt_pixtype_get_min_value(pixtype);
				if (!full_input)
					rt_band_get_nodata(input, &nodataval);
				band->result_pixtype = pixtype;
				band->result_nodata = nodataval;
			}
			else if (input && (band->result_pixtype == PT_64BF ||
					   band->result_pixtype != rt_band_get_pixtype(input)))
			{
				/* Every supported pixel type can be represented by a double. */
				band->result_pixtype = PT_64BF;
				pixtype = PT_64BF;
			}

			/* UT_MEAN and UT_RANGE require two passes */
			/* UT_MEAN: first for UT_COUNT and second for UT_SUM */
			if (iwr->bandarg[i].uniontype == UT_MEAN)
			{
				/* first pass, UT_COUNT */
				if (j < 1)
					utype = UT_COUNT;
				else
					utype = UT_SUM;
			}
			/* UT_RANGE: first for UT_MIN and second for UT_MAX */
			else if (iwr->bandarg[i].uniontype == UT_RANGE)
			{
				/* first pass, UT_MIN */
				if (j < 1)
					utype = UT_MIN;
				else
					utype = UT_MAX;
			}

			/* force band settings for UT_COUNT */
			if (utype == UT_COUNT)
			{
				pixtype = PT_32BUI;
				hasnodata = 0;
				nodataval = 0;
			}

			if (!isempty[0] && !isempty[1] && ((hasband[0] && hasband[1]) || full_working || full_input))
			{
				/* generate empty out raster */
				if (!rt_raster_from_two_rasters(working, raster, ET_UNION, &iraster, _offset))
				{
					pfree(itrset);
					rtpg_union_arg_destroy(iwr);
					rt_raster_destroy(raster);
					PG_FREE_IF_COPY(pgraster, 1);

					MemoryContextSwitchTo(oldcontext);
					elog(ERROR, "RASTER_union_transfn: Could not create internal raster");
					PG_RETURN_NULL();
				}
				POSTGIS_RT_DEBUGF(
				    4, "_offset = %f, %f, %f, %f", _offset[0], _offset[1], _offset[2], _offset[3]);

				if (utype != UT_COUNT && (full_working || full_input))
				{
					hasnodata = !rtpg_union_full_coverage(
					    working, raster, iraster, full_working, full_input);
				}
			}

			if (utype == UT_SUM)
			{
				pixtype = PT_64BF;
				nodataval = get_float8_nan();
			}

			POSTGIS_RT_DEBUGF(4,
					  "(pixtype, hasnodata, nodataval) = (%s, %d, %f)",
					  rt_pixtype_name(pixtype),
					  hasnodata,
					  nodataval);

			/* set itrset */
			itrset[0].raster = iwr->bandarg[i].raster[j];
			itrset[0].nband = 0;
			itrset[1].raster = raster;
			itrset[1].nband = iwr->bandarg[i].nband;

			/* allow use NODATA to replace missing bands */
			if (nbnodata)
			{
				itrset[0].nbnodata = 1;
				itrset[1].nbnodata = 1;
			}
			/* missing bands are not ignored */
			else
			{
				itrset[0].nbnodata = 0;
				itrset[1].nbnodata = 0;
			}

			/* Raw scanlines can only be copied between matching band formats. */
			copy_lines = hasband[0] && hasband[1] && pixtype == rt_band_get_pixtype(_band) &&
				     hasnodata == rt_band_get_hasnodata_flag(_band) &&
				     (!hasnodata || rt_band_clamped_value_is_nodata(_band, nodataval));
			success = rtpg_union_iterator(
			    itrset, band, utype, pixtype, hasnodata, nodataval, &copy_lines, false, NULL, &_raster);
			if (!success)
				elog(ERROR, "RASTER_union_transfn: Could not run raster iterator function");

			if (copy_lines)
			{
				POSTGIS_RT_DEBUG(3, "using line method");

				/* rasters are spatially the same? */
				if (rt_raster_get_width(iwr->bandarg[i].raster[j]) == rt_raster_get_width(iraster) &&
				    rt_raster_get_height(iwr->bandarg[i].raster[j]) == rt_raster_get_height(iraster))
				{
					double igt[6] = {0};
					double gt[6] = {0};

					rt_raster_get_geotransform_matrix(iwr->bandarg[i].raster[j], gt);
					rt_raster_get_geotransform_matrix(iraster, igt);

					reuserast = rt_util_same_geotransform_matrix(gt, igt);
				}

				/* use internal raster */
				if (!reuserast)
				{
					/* create band of same type */
					if (rt_raster_generate_new_band(
						iraster, pixtype, nodataval, hasnodata, nodataval, 0) == -1)
					{

						pfree(itrset);
						rtpg_union_arg_destroy(iwr);
						rt_raster_destroy(iraster);
						if (raster != NULL)
						{
							rt_raster_destroy(raster);
							PG_FREE_IF_COPY(pgraster, 1);
						}

						MemoryContextSwitchTo(oldcontext);
						elog(ERROR,
						     "RASTER_union_transfn: Could not add new band to internal raster");
						PG_RETURN_NULL();
					}
					iband = rt_raster_get_band(iraster, 0);

					/* copy working raster to output raster */
					_dim[0] = rt_raster_get_width(iwr->bandarg[i].raster[j]);
					_dim[1] = rt_raster_get_height(iwr->bandarg[i].raster[j]);
					for (y = 0; y < _dim[1]; y++)
					{
						POSTGIS_RT_DEBUGF(
						    4,
						    "Getting pixel line of working raster at (x, y, length) = (0, %d, %d)",
						    y,
						    _dim[0]);
						if (!rt_band_get_pixel_line(_band, 0, y, _dim[0], &vals, &nvals))
						{

							pfree(itrset);
							rtpg_union_arg_destroy(iwr);
							rt_band_destroy(iband);
							rt_raster_destroy(iraster);
							if (raster != NULL)
							{
								rt_raster_destroy(raster);
								PG_FREE_IF_COPY(pgraster, 1);
							}

							MemoryContextSwitchTo(oldcontext);
							elog(
							    ERROR,
							    "RASTER_union_transfn: Could not get pixel line from band of working raster");
							PG_RETURN_NULL();
						}

						POSTGIS_RT_DEBUGF(4,
								  "Setting pixel line at (x, y, length) = (%d, %d, %d)",
								  (int)_offset[0],
								  (int)_offset[1] + y,
								  nvals);
						if (!rt_band_set_pixel_line(
							iband, (int)_offset[0], (int)_offset[1] + y, vals, nvals))
						{

							pfree(itrset);
							rtpg_union_arg_destroy(iwr);
							rt_band_destroy(iband);
							rt_raster_destroy(iraster);
							if (raster != NULL)
							{
								rt_raster_destroy(raster);
								PG_FREE_IF_COPY(pgraster, 1);
							}

							MemoryContextSwitchTo(oldcontext);
							elog(
							    ERROR,
							    "RASTER_union_transfn: Could not set pixel line to band of internal raster");
							PG_RETURN_NULL();
						}
						pfree(vals);
					}
				}
				else
				{
					rt_raster_destroy(iraster);
					iraster = iwr->bandarg[i].raster[j];
					iband = rt_raster_get_band(iraster, 0);
				}

				/* with iterator raster, copy data to output raster */
				_band = rt_raster_get_band(_raster, 0);
				_dim[0] = rt_raster_get_width(_raster);
				_dim[1] = rt_raster_get_height(_raster);
				for (y = 0; y < _dim[1]; y++)
				{
					POSTGIS_RT_DEBUGF(
					    4,
					    "Getting pixel line of iterator raster at (x, y, length) = (0, %d, %d)",
					    y,
					    _dim[0]);
					if (!rt_band_get_pixel_line(_band, 0, y, _dim[0], &vals, &nvals))
					{

						pfree(itrset);
						rtpg_union_arg_destroy(iwr);
						if (!reuserast)
						{
							rt_band_destroy(iband);
							rt_raster_destroy(iraster);
						}
						if (raster != NULL)
						{
							rt_raster_destroy(raster);
							PG_FREE_IF_COPY(pgraster, 1);
						}

						MemoryContextSwitchTo(oldcontext);
						elog(
						    ERROR,
						    "RASTER_union_transfn: Could not get pixel line from band of working raster");
						PG_RETURN_NULL();
					}

					POSTGIS_RT_DEBUGF(4,
							  "Setting pixel line at (x, y, length) = (%d, %d, %d)",
							  (int)_offset[2],
							  (int)_offset[3] + y,
							  nvals);
					if (!rt_band_set_pixel_line(
						iband, (int)_offset[2], (int)_offset[3] + y, vals, nvals))
					{

						pfree(itrset);
						rtpg_union_arg_destroy(iwr);
						if (!reuserast)
						{
							rt_band_destroy(iband);
							rt_raster_destroy(iraster);
						}
						if (raster != NULL)
						{
							rt_raster_destroy(raster);
							PG_FREE_IF_COPY(pgraster, 1);
						}

						MemoryContextSwitchTo(oldcontext);
						elog(
						    ERROR,
						    "RASTER_union_transfn: Could not set pixel line to band of internal raster");
						PG_RETURN_NULL();
					}
					pfree(vals);
				}

				/* free _raster */
				rt_band_destroy(_band);
				rt_raster_destroy(_raster);

				/* replace working raster with output raster */
				_raster = iraster;
			}
			else if (iraster)
				rt_raster_destroy(iraster);

			/* replace working raster */
			if (iwr->bandarg[i].raster[j] != NULL && !reuserast)
			{
				for (k = rt_raster_get_num_bands(iwr->bandarg[i].raster[j]) - 1; k >= 0; k--)
					rt_band_destroy(rt_raster_get_band(iwr->bandarg[i].raster[j], k));
				rt_raster_destroy(iwr->bandarg[i].raster[j]);
			}
			iwr->bandarg[i].raster[j] = _raster;
		}
	}

	pfree(itrset);
	if (raster)
	{
		/* Deserialized bands belong to this input, including any loaded data. */
		rt_raster_destroy_with_bands(raster);
		PG_FREE_IF_COPY(pgraster, 1);
	}

	/* switch back to local context */
	MemoryContextSwitchTo(oldcontext);

	POSTGIS_RT_DEBUG(3, "Finished");

	PG_RETURN_POINTER(iwr);
}

/* UNION aggregate final function */
PG_FUNCTION_INFO_V1(RASTER_union_finalfn);
Datum
RASTER_union_finalfn(PG_FUNCTION_ARGS)
{
	rtpg_union_arg iwr;
	rt_raster _rtn = NULL;
	rt_raster _raster = NULL;
	rt_pgraster *pgraster = NULL;

	rt_iterator itrset = NULL;
	rt_band _band = NULL;
	bool success = true;
	int status = 0;
	rt_pixtype pixtype = PT_END;
	int hasnodata = 0;
	double nodataval = 0;

	POSTGIS_RT_DEBUG(3, "Starting...");

	/* cannot be called directly as this is exclusive aggregate function */
	if (!AggCheckCallContext(fcinfo, NULL))
	{
		elog(ERROR, "RASTER_union_finalfn: Cannot be called in a non-aggregate context");
		PG_RETURN_NULL();
	}

	/* NULL, return null */
	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	iwr = (rtpg_union_arg)PG_GETARG_POINTER(0);

	/* init itrset */
	itrset = palloc0(sizeof(struct rt_iterator_t) * 2);
	if (itrset == NULL)
	{
		rtpg_union_arg_destroy(iwr);
		elog(ERROR, "RASTER_union_finalfn: Could not allocate memory for iterator arguments");
		PG_RETURN_NULL();
	}

	for (uint32_t i = 0; i < iwr->numband; i++)
	{
		rtpg_union_band_arg band = &iwr->bandarg[i];
		bool finalize = band->uniontype == UT_SUM || band->uniontype == UT_MEAN || band->uniontype == UT_RANGE;

		/* Zero-sized inputs can leave a working raster without a band. */
		_raster = band->raster[0];
		if (!rt_raster_has_band(_raster, 0))
			continue;

		if (finalize)
		{
			rt_raster values = band->raster[band->numraster - 1];

			if (band->numraster > 1 && !rt_raster_has_band(values, 0))
				continue;

			_band = rt_raster_get_band(values, 0);
			pixtype = band->result_pixtype;
			hasnodata = rt_band_get_hasnodata_flag(_band);
			nodataval = band->result_nodata;
			itrset[0].raster = band->raster[0];
			itrset[0].nband = 0;
			itrset[1].raster = band->uniontype == UT_SUM ? NULL : values;
			itrset[1].nband = 0;

			success = rtpg_union_iterator(
			    itrset, band, band->uniontype, pixtype, hasnodata, nodataval, NULL, false, NULL, &_raster);

			if (!success)
			{
				pfree(itrset);
				rtpg_union_arg_destroy(iwr);
				if (_rtn != NULL)
					rt_raster_destroy(_rtn);
				elog(ERROR, "RASTER_union_finalfn: Could not run raster iterator function");
				PG_RETURN_NULL();
			}
		}

		/* The first available band creates the result raster. */
		if (_rtn == NULL)
		{
			uint32_t bandNums[1] = {0};
			_rtn = rt_raster_from_band(_raster, bandNums, 1);
			status = (_rtn == NULL) ? -1 : 0;
		}
		else
			status = rt_raster_copy_band(_rtn, _raster, 0, rt_raster_get_num_bands(_rtn));

		/* Only the final pass creates a temporary raster. The aggregate
		 * context owns the input bands and later window frames reuse them. */
		if (finalize)
		{
			rt_band_destroy(rt_raster_get_band(_raster, 0));
			rt_raster_destroy(_raster);
		}

		if (status < 0)
		{
			rtpg_union_arg_destroy(iwr);
			rt_raster_destroy(_rtn);
			elog(ERROR, "RASTER_union_finalfn: Could not add band to final raster");
			PG_RETURN_NULL();
		}
	}

	pfree(itrset);

	if (!_rtn)
		PG_RETURN_NULL();

	pgraster = rt_raster_serialize(_rtn);
	rt_raster_destroy(_rtn);

	POSTGIS_RT_DEBUG(3, "Finished");

	if (!pgraster)
		PG_RETURN_NULL();

	SET_VARSIZE(pgraster, pgraster->size);
	PG_RETURN_POINTER(pgraster);
}

static void
rtpg_union_destroy_raster(rt_raster rast)
{
	if (!rast)
		return;
	for (int k = rt_raster_get_num_bands(rast) - 1; k >= 0; k--)
		rt_band_destroy(rt_raster_get_band(rast, k));
	rt_raster_destroy(rast);
}

static rt_raster
rtpg_union_raster_clone(rt_raster src)
{
	rt_raster dst;

	if (!src)
		return NULL;

	dst = rt_raster_clone(src, rt_raster_get_num_bands(src) > 0 ? 1 : 0);
	if (!dst)
		elog(ERROR, "rtpg_union_raster_clone: Could not clone working raster");
	return dst;
}

static void
rtpg_union_band_arg_copy(rtpg_union_band_arg dst, const struct rtpg_union_band_arg_t *src)
{
	dst->nband = src->nband;
	dst->uniontype = src->uniontype;
	dst->has_input = src->has_input;
	dst->result_pixtype = src->result_pixtype;
	dst->result_nodata = src->result_nodata;
	dst->scaled = bms_copy(src->scaled);
	dst->numraster = src->numraster;
	dst->raster = NULL;

	if (src->numraster > 0)
	{
		dst->raster = palloc0(sizeof(rt_raster) * src->numraster);
		for (uint32_t j = 0; j < src->numraster; j++)
			dst->raster[j] = rtpg_union_raster_clone(src->raster[j]);
	}
}

static rtpg_union_arg
rtpg_union_arg_copy(rtpg_union_arg src)
{
	rtpg_union_arg dst = palloc0(sizeof(struct rtpg_union_arg_t));

	dst->numband = src->numband;
	if (src->numband > 0)
	{
		dst->bandarg = palloc0(sizeof(struct rtpg_union_band_arg_t) * src->numband);
		for (uint32_t i = 0; i < src->numband; i++)
			rtpg_union_band_arg_copy(&dst->bandarg[i], &src->bandarg[i]);
	}
	return dst;
}

static void
rtpg_union_read_bytes(const char **ptr, size_t *rem, void *dst, size_t len, const char *ctx)
{
	if (*rem < len)
		elog(ERROR, "%s: Truncated serialized aggregate state", ctx);
	if (len > 0)
		memcpy(dst, *ptr, len);
	*ptr += len;
	*rem -= len;
}

PG_FUNCTION_INFO_V1(RASTER_union_serialfn);
Datum
RASTER_union_serialfn(PG_FUNCTION_ARGS)
{
	rtpg_union_arg state;
	StringInfoData buf;
	bytea *result;

	if (!AggCheckCallContext(fcinfo, NULL))
		elog(ERROR, "RASTER_union_serialfn: Cannot be called in a non-aggregate context");

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	state = (rtpg_union_arg)PG_GETARG_POINTER(0);
	initStringInfo(&buf);
	appendBinaryStringInfo(&buf, (const char *)&state->numband, sizeof(uint32_t));

	for (uint32_t i = 0; i < state->numband; i++)
	{
		rtpg_union_band_arg b = &state->bandarg[i];
		int32_t nband = b->nband;
		int32_t utype = (int32_t)b->uniontype;
		uint8_t has_input = b->has_input ? 1 : 0;
		int32_t rpt = (int32_t)b->result_pixtype;
		uint32_t nscaled = (uint32_t)bms_num_members(b->scaled);
		int member = -1;

		appendBinaryStringInfo(&buf, (const char *)&nband, sizeof(int32_t));
		appendBinaryStringInfo(&buf, (const char *)&utype, sizeof(int32_t));
		appendBinaryStringInfo(&buf, (const char *)&has_input, sizeof(uint8_t));
		appendBinaryStringInfo(&buf, (const char *)&rpt, sizeof(int32_t));
		appendBinaryStringInfo(&buf, (const char *)&b->result_nodata, sizeof(double));
		appendBinaryStringInfo(&buf, (const char *)&nscaled, sizeof(uint32_t));
		while ((member = bms_next_member(b->scaled, member)) >= 0)
		{
			int32_t idx = (int32_t)member;
			appendBinaryStringInfo(&buf, (const char *)&idx, sizeof(int32_t));
		}

		appendBinaryStringInfo(&buf, (const char *)&b->numraster, sizeof(uint32_t));
		for (uint32_t j = 0; j < b->numraster; j++)
		{
			rt_raster rast = b->raster ? b->raster[j] : NULL;
			if (!rast)
			{
				uint32_t zero = 0;
				appendBinaryStringInfo(&buf, (const char *)&zero, sizeof(uint32_t));
			}
			else
			{
				rt_pgraster *pgr = rt_raster_serialize(rast);
				uint32_t sz;
				if (!pgr)
					elog(ERROR, "RASTER_union_serialfn: Could not serialize working raster");
				sz = (uint32_t)pgr->size;
				appendBinaryStringInfo(&buf, (const char *)&sz, sizeof(uint32_t));
				appendBinaryStringInfo(&buf, (const char *)pgr, sz);
				pfree(pgr);
			}
		}
	}

	result = (bytea *)palloc(VARHDRSZ + buf.len);
	SET_VARSIZE(result, VARHDRSZ + buf.len);
	if (buf.len > 0)
		memcpy(VARDATA(result), buf.data, buf.len);
	pfree(buf.data);

	PG_RETURN_BYTEA_P(result);
}

PG_FUNCTION_INFO_V1(RASTER_union_deserialfn);
Datum
RASTER_union_deserialfn(PG_FUNCTION_ARGS)
{
	MemoryContext aggcontext;
	bytea *sstate;
	const char *ptr;
	size_t rem;
	rtpg_union_arg state;

	if (!AggCheckCallContext(fcinfo, &aggcontext))
		elog(ERROR, "RASTER_union_deserialfn: Cannot be called in a non-aggregate context");

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	sstate = PG_GETARG_BYTEA_PP(0);
	ptr = VARDATA_ANY(sstate);
	rem = VARSIZE_ANY_EXHDR(sstate);

	/* Allocate in the per-input-tuple CurrentMemoryContext so combine frees worker states. */
	state = palloc0(sizeof(struct rtpg_union_arg_t));

	rtpg_union_read_bytes(&ptr, &rem, &state->numband, sizeof(uint32_t), "RASTER_union_deserialfn");
	if (state->numband > 0)
	{
		state->bandarg = palloc0(sizeof(struct rtpg_union_band_arg_t) * state->numband);
		for (uint32_t i = 0; i < state->numband; i++)
		{
			rtpg_union_band_arg b = &state->bandarg[i];
			int32_t nband, utype, rpt;
			uint8_t has_input;
			uint32_t nscaled, numraster;

			rtpg_union_read_bytes(&ptr, &rem, &nband, sizeof(int32_t), "RASTER_union_deserialfn");
			rtpg_union_read_bytes(&ptr, &rem, &utype, sizeof(int32_t), "RASTER_union_deserialfn");
			rtpg_union_read_bytes(&ptr, &rem, &has_input, sizeof(uint8_t), "RASTER_union_deserialfn");
			rtpg_union_read_bytes(&ptr, &rem, &rpt, sizeof(int32_t), "RASTER_union_deserialfn");
			rtpg_union_read_bytes(&ptr, &rem, &b->result_nodata, sizeof(double), "RASTER_union_deserialfn");
			rtpg_union_read_bytes(&ptr, &rem, &nscaled, sizeof(uint32_t), "RASTER_union_deserialfn");

			b->nband = nband;
			b->uniontype = (rtpg_union_type)utype;
			b->has_input = has_input != 0;
			b->result_pixtype = (rt_pixtype)rpt;

			for (uint32_t k = 0; k < nscaled; k++)
			{
				int32_t idx;
				rtpg_union_read_bytes(&ptr, &rem, &idx, sizeof(int32_t), "RASTER_union_deserialfn");
				if (idx < 0)
					elog(ERROR, "RASTER_union_deserialfn: Invalid scaled pixel index");
				b->scaled = bms_add_member(b->scaled, idx);
			}

			rtpg_union_read_bytes(&ptr, &rem, &numraster, sizeof(uint32_t), "RASTER_union_deserialfn");
			if (numraster > 2)
				elog(ERROR, "RASTER_union_deserialfn: Invalid working raster count %u", numraster);
			b->numraster = numraster;
			if (numraster > 0)
				b->raster = palloc0(sizeof(rt_raster) * numraster);

			for (uint32_t j = 0; j < numraster; j++)
			{
				uint32_t sz;
				rtpg_union_read_bytes(&ptr, &rem, &sz, sizeof(uint32_t), "RASTER_union_deserialfn");
				if (sz > 0)
				{
					rt_pgraster *pgr;
					rt_raster raw;
					if (sz < sizeof(struct rt_raster_serialized_t))
						elog(ERROR, "RASTER_union_deserialfn: Invalid serialized raster size");
					pgr = (rt_pgraster *)palloc(sz);
					rtpg_union_read_bytes(&ptr, &rem, pgr, sz, "RASTER_union_deserialfn");
					raw = rt_raster_deserialize_with_size(pgr, sz, FALSE);
					if (!raw)
					{
						pfree(pgr);
						elog(ERROR, "RASTER_union_deserialfn: Could not deserialize raster");
					}
					b->raster[j] = rtpg_union_raster_clone(raw);
					rtpg_union_destroy_raster(raw);
					pfree(pgr);
				}
			}
		}
	}

	if (rem != 0)
		elog(ERROR, "RASTER_union_deserialfn: Trailing bytes in serialized aggregate state");

	PG_FREE_IF_COPY(sstate, 0);
	PG_RETURN_POINTER(state);
}

static bool
rtpg_union_same_nodata(bool h1, double nd1, bool h2, double nd2)
{
	if (h1 != h2)
		return false;
	if (!h1)
		return true;
	return (isnan(nd1) && isnan(nd2)) || FLT_EQ(nd1, nd2);
}

static bool
rtpg_union_merge_aligned(rtpg_union_band_arg b1,
			 uint32_t j,
			 rtpg_union_type utype,
			 rt_raster w2,
			 const Bitmapset *scaled_b)
{
	rt_raster w1 = b1->raster[j];
	rt_band bw1 = rt_raster_has_band(w1, 0) ? rt_raster_get_band(w1, 0) : NULL;
	rt_band bw2 = rt_raster_has_band(w2, 0) ? rt_raster_get_band(w2, 0) : NULL;
	rt_pixtype pt1;
	int h1, h2;
	double nd1 = 0.0, nd2 = 0.0;
	double offset[4] = {0};
	rt_raster dst = NULL;
	rt_band bdst;
	bool reuserast;
	int x1, y1, x2, y2;
	uint16_t w1_w, w1_h, w2_w, w2_h, dst_w;
	int px;
	uint8_t *ddata;
	const uint8_t *sdata;
	bool all_nodata2;

	if (!bw1 || !bw2 || b1->scaled || scaled_b)
		return false;
	if (rt_band_is_offline(bw1) || rt_band_is_offline(bw2))
		return false;

	pt1 = rt_band_get_pixtype(bw1);
	if (pt1 != rt_band_get_pixtype(bw2) || pt1 < PT_8BSI || pt1 == PT_16BF || pt1 > PT_64BF)
		return false;
	if (!rt_raster_same_alignment(w1, w2, NULL))
		return false;

	h1 = rt_band_get_hasnodata_flag(bw1);
	h2 = rt_band_get_hasnodata_flag(bw2);
	if (h1)
		rt_band_get_nodata(bw1, &nd1);
	if (h2)
		rt_band_get_nodata(bw2, &nd2);

	if (utype == UT_COUNT)
	{
		if (pt1 != PT_32BUI || h1 || h2)
			return false;
	}
	else if (utype == UT_SUM)
	{
		if (pt1 != PT_64BF || !rtpg_union_same_nodata(h1, nd1, h2, nd2))
			return false;
	}
	else if (utype == UT_LAST || utype == UT_FIRST || utype == UT_MIN || utype == UT_MAX)
	{
		if (!rtpg_union_same_nodata(h1, nd1, h2, nd2))
			return false;
	}
	else
		return false;

	if (!rt_raster_from_two_rasters(w1, w2, ET_UNION, &dst, offset))
		return false;

	x1 = (int)offset[0];
	y1 = (int)offset[1];
	x2 = (int)offset[2];
	y2 = (int)offset[3];
	w1_w = rt_raster_get_width(w1);
	w1_h = rt_raster_get_height(w1);
	w2_w = rt_raster_get_width(w2);
	w2_h = rt_raster_get_height(w2);
	dst_w = rt_raster_get_width(dst);

	if (!h1 && utype != UT_COUNT && !(utype == UT_LAST && rtpg_union_full_coverage(w1, w2, dst, true, true)))
	{
		rt_raster_destroy(dst);
		return false;
	}

	reuserast = (utype != UT_SUM && x1 == 0 && y1 == 0 && dst_w == w1_w && rt_raster_get_height(dst) == w1_h);
	if (reuserast)
	{
		rt_raster_destroy(dst);
		dst = w1;
	}
	else
	{
		const uint8_t *w1_data = rt_band_get_data(bw1);
		uint8_t *dst_buf;
		size_t row_bytes;

		if (rt_raster_generate_new_band(dst, pt1, nd1, h1, nd1, 0) == -1)
		{
			rt_raster_destroy(dst);
			return false;
		}
		bdst = rt_raster_get_band(dst, 0);
		px = rt_pixtype_size(pt1);
		dst_buf = rt_band_get_data(bdst);
		row_bytes = (size_t)w1_w * px;
		for (uint16_t y = 0; y < w1_h; y++)
			memcpy(
			    dst_buf + ((size_t)(y1 + y) * dst_w + x1) * px, w1_data + (size_t)y * row_bytes, row_bytes);
	}

	bdst = rt_raster_get_band(dst, 0);
	px = rt_pixtype_size(pt1);
	ddata = rt_band_get_data(bdst);
	sdata = rt_band_get_data(bw2);
	all_nodata2 = rt_band_get_isnodata_flag(bw2);

	if (!all_nodata2)
	{
		for (uint16_t y = 0; y < w2_h; y++)
		{
			uint8_t *drow = ddata + ((size_t)(y2 + y) * dst_w + x2) * px;
			const uint8_t *srow = sdata + (size_t)y * w2_w * px;

			if (utype == UT_LAST && !h2)
			{
				memcpy(drow, srow, (size_t)w2_w * px);
				continue;
			}

#define UNION_MERGE_INT_ROW(CTYPE, ND_CAST) \
	do \
	{ \
		CTYPE ndv = (CTYPE)(ND_CAST); \
		for (uint16_t x = 0; x < w2_w; x++) \
		{ \
			CTYPE dv, sv; \
			memcpy(&sv, srow + (size_t)x * sizeof(CTYPE), sizeof(CTYPE)); \
			if (h2 && sv == ndv) \
				continue; \
			memcpy(&dv, drow + (size_t)x * sizeof(CTYPE), sizeof(CTYPE)); \
			if (utype == UT_LAST) \
				dv = sv; \
			else if (utype == UT_FIRST) \
			{ \
				if (h1 && dv == ndv) \
					dv = sv; \
				else \
					continue; \
			} \
			else if (utype == UT_MIN) \
				dv = (h1 && dv == ndv) || sv < dv ? sv : dv; \
			else if (utype == UT_MAX) \
				dv = (h1 && dv == ndv) || sv > dv ? sv : dv; \
			memcpy(drow + (size_t)x * sizeof(CTYPE), &dv, sizeof(CTYPE)); \
		} \
	} while (0)

#define UNION_MERGE_FLT_ROW(CTYPE) \
	do \
	{ \
		bool nd_nan = h1 && isnan(nd1); \
		for (uint16_t x = 0; x < w2_w; x++) \
		{ \
			CTYPE dv, sv; \
			bool d_is_nd, s_is_nd; \
			memcpy(&sv, srow + (size_t)x * sizeof(CTYPE), sizeof(CTYPE)); \
			s_is_nd = h2 && (nd_nan ? isnan((double)sv) : FLT_EQ((double)sv, nd1)); \
			if (s_is_nd) \
				continue; \
			memcpy(&dv, drow + (size_t)x * sizeof(CTYPE), sizeof(CTYPE)); \
			d_is_nd = h1 && (nd_nan ? isnan((double)dv) : FLT_EQ((double)dv, nd1)); \
			if (utype == UT_SUM) \
			{ \
				if (d_is_nd) \
					dv = sv; \
				else \
				{ \
					double sum = (double)dv + (double)sv; \
					if ((isinf(sum) && isfinite((double)dv) && isfinite((double)sv)) || \
					    (h1 && FLT_EQ(sum, nd1))) \
					{ \
						rtpg_union_destroy_raster(dst); \
						return false; \
					} \
					dv = (CTYPE)sum; \
				} \
			} \
			else if (utype == UT_LAST) \
				dv = sv; \
			else if (utype == UT_FIRST) \
			{ \
				if (d_is_nd) \
					dv = sv; \
				else \
					continue; \
			} \
			else if (utype == UT_MIN) \
				dv = d_is_nd ? sv : (CTYPE)float8_min((double)dv, (double)sv); \
			else if (utype == UT_MAX) \
				dv = d_is_nd ? sv : (CTYPE)float8_max((double)dv, (double)sv); \
			memcpy(drow + (size_t)x * sizeof(CTYPE), &dv, sizeof(CTYPE)); \
		} \
	} while (0)

			if (utype == UT_COUNT)
			{
				for (uint16_t x = 0; x < w2_w; x++)
				{
					uint32_t dv, sv;
					memcpy(&sv, srow + (size_t)x * sizeof(uint32_t), sizeof(uint32_t));
					if (sv == 0)
						continue;
					memcpy(&dv, drow + (size_t)x * sizeof(uint32_t), sizeof(uint32_t));
					dv = (sv > UINT32_MAX - dv) ? UINT32_MAX : dv + sv;
					memcpy(drow + (size_t)x * sizeof(uint32_t), &dv, sizeof(uint32_t));
				}
			}
			else
			{
				switch (pt1)
				{
				case PT_8BSI:
					UNION_MERGE_INT_ROW(int8_t, llround(nd1));
					break;
				case PT_8BUI:
					UNION_MERGE_INT_ROW(uint8_t, llround(nd1));
					break;
				case PT_16BSI:
					UNION_MERGE_INT_ROW(int16_t, llround(nd1));
					break;
				case PT_16BUI:
					UNION_MERGE_INT_ROW(uint16_t, llround(nd1));
					break;
				case PT_32BSI:
					UNION_MERGE_INT_ROW(int32_t, llround(nd1));
					break;
				case PT_32BUI:
					UNION_MERGE_INT_ROW(uint32_t, llround(nd1));
					break;
				case PT_32BF:
					UNION_MERGE_FLT_ROW(float);
					break;
				case PT_64BF:
					UNION_MERGE_FLT_ROW(double);
					break;
				default:
					if (!reuserast)
						rtpg_union_destroy_raster(dst);
					return false;
				}
			}
#undef UNION_MERGE_INT_ROW
#undef UNION_MERGE_FLT_ROW
		}
	}

	if (h1 && (!rt_band_get_isnodata_flag(bw1) || !all_nodata2))
		rt_band_set_isnodata_flag(bdst, 0);

	if (!reuserast)
	{
		rtpg_union_destroy_raster(w1);
		b1->raster[j] = dst;
	}
	return true;
}

static void
rtpg_union_merge_working(rt_iterator itrset,
			 rtpg_union_band_arg b1,
			 uint32_t j,
			 rtpg_union_type utype,
			 rt_raster w2,
			 const Bitmapset *scaled_b)
{
	rt_raster w1 = b1->raster[j];
	rt_raster _raster = NULL;
	rt_pixtype pixtype = PT_64BF;
	int hasnodata = 1;
	double nodataval = get_float8_nan();
	bool copy_lines = false;
	bool empty1 = rt_raster_is_empty(w1);
	bool empty2 = rt_raster_is_empty(w2);

	if (empty2)
	{
		if (w1 == NULL && w2 != NULL)
			b1->raster[j] = rtpg_union_raster_clone(w2);
		return;
	}

	if (empty1)
	{
		rtpg_union_destroy_raster(w1);
		b1->raster[j] = rtpg_union_raster_clone(w2);
		if (utype == UT_SUM)
		{
			bms_free(b1->scaled);
			b1->scaled = bms_copy(scaled_b);
		}
		return;
	}

	if (rtpg_union_merge_aligned(b1, j, utype, w2, scaled_b))
		return;

	if (utype == UT_COUNT)
	{
		pixtype = PT_32BUI;
		hasnodata = 0;
		nodataval = 0;
	}
	else if (utype == UT_SUM)
	{
		rt_band bw1 = rt_raster_has_band(w1, 0) ? rt_raster_get_band(w1, 0) : NULL;
		rt_band bw2 = rt_raster_has_band(w2, 0) ? rt_raster_get_band(w2, 0) : NULL;
		pixtype = PT_64BF;
		hasnodata = !bw1 || !bw2 || rt_band_get_hasnodata_flag(bw1) || rt_band_get_hasnodata_flag(bw2);
		nodataval = get_float8_nan();
	}
	else
	{
		rt_band bw1 = rt_raster_has_band(w1, 0) ? rt_raster_get_band(w1, 0) : NULL;
		rt_band bw2 = rt_raster_has_band(w2, 0) ? rt_raster_get_band(w2, 0) : NULL;
		rt_band pick = NULL;

		if (bw1 && bw2 && b1->result_pixtype == PT_64BF && rt_band_get_pixtype(bw1) != rt_band_get_pixtype(bw2))
		{
			pixtype = PT_64BF;
			hasnodata = 1;
			nodataval = get_float8_nan();
		}
		else if (bw1 && bw2)
		{
			rt_pixtype pt1 = rt_band_get_pixtype(bw1);
			rt_pixtype pt2 = rt_band_get_pixtype(bw2);
			int h1 = rt_band_get_hasnodata_flag(bw1);
			int h2 = rt_band_get_hasnodata_flag(bw2);

			pick = (pt1 >= pt2) ? bw1 : bw2;
			pixtype = rt_band_get_pixtype(pick);
			hasnodata = h1 || h2;
			nodataval = rt_pixtype_get_min_value(pixtype);
			if (hasnodata)
			{
				rt_band ndband = (rt_band_get_hasnodata_flag(pick) || !h1) ? pick : bw1;
				if (!rt_band_get_hasnodata_flag(ndband))
					ndband = bw2;
				rt_band_get_nodata(ndband, &nodataval);
			}
		}
		else if (bw1 || bw2)
		{
			pick = bw1 ? bw1 : bw2;
			pixtype = rt_band_get_pixtype(pick);
			hasnodata = rt_band_get_hasnodata_flag(pick);
			nodataval = rt_pixtype_get_min_value(pixtype);
			if (hasnodata)
				rt_band_get_nodata(pick, &nodataval);
		}
	}

	itrset[0].raster = w1;
	itrset[0].nband = 0;
	itrset[0].nbnodata = 1;
	itrset[1].raster = w2;
	itrset[1].nband = 0;
	itrset[1].nbnodata = 1;

	if (!rtpg_union_iterator(
		itrset, b1, utype, pixtype, hasnodata, nodataval, &copy_lines, true, scaled_b, &_raster))
		elog(ERROR, "RASTER_union_combinefn: Could not combine working rasters");

	rtpg_union_destroy_raster(w1);
	b1->raster[j] = _raster;
}

PG_FUNCTION_INFO_V1(RASTER_union_combinefn);
Datum
RASTER_union_combinefn(PG_FUNCTION_ARGS)
{
	MemoryContext aggcontext;
	MemoryContext oldcontext;
	rtpg_union_arg state1;
	rtpg_union_arg state2;
	rt_iterator itrset;
	uint32_t common;

	if (!AggCheckCallContext(fcinfo, &aggcontext))
		elog(ERROR, "RASTER_union_combinefn: Cannot be called in a non-aggregate context");

	if (PG_ARGISNULL(0) && PG_ARGISNULL(1))
		PG_RETURN_NULL();
	if (PG_ARGISNULL(1))
		PG_RETURN_POINTER((rtpg_union_arg)PG_GETARG_POINTER(0));

	state2 = (rtpg_union_arg)PG_GETARG_POINTER(1);
	oldcontext = MemoryContextSwitchTo(aggcontext);

	if (PG_ARGISNULL(0))
	{
		rtpg_union_arg copy = rtpg_union_arg_copy(state2);
		MemoryContextSwitchTo(oldcontext);
		PG_RETURN_POINTER(copy);
	}

	state1 = (rtpg_union_arg)PG_GETARG_POINTER(0);
	if (state2->numband == 0)
	{
		MemoryContextSwitchTo(oldcontext);
		PG_RETURN_POINTER(state1);
	}

	if (state1->numband == 0)
	{
		state1->numband = state2->numband;
		state1->bandarg = palloc0(sizeof(struct rtpg_union_band_arg_t) * state1->numband);
		for (uint32_t i = 0; i < state1->numband; i++)
			rtpg_union_band_arg_copy(&state1->bandarg[i], &state2->bandarg[i]);
		MemoryContextSwitchTo(oldcontext);
		PG_RETURN_POINTER(state1);
	}

	/* Single-argument ST_Union(rast) can encounter different band counts per worker. */
	if (state2->numband > state1->numband)
	{
		uint32_t prev = state1->numband;
		rt_raster extent = (prev > 0 && state1->bandarg[0].numraster > 0) ? state1->bandarg[0].raster[0] : NULL;

		state1->bandarg = repalloc(state1->bandarg, sizeof(struct rtpg_union_band_arg_t) * state2->numband);
		memset(state1->bandarg + prev, 0, sizeof(struct rtpg_union_band_arg_t) * (state2->numband - prev));
		state1->numband = state2->numband;

		for (uint32_t i = prev; i < state1->numband; i++)
		{
			rtpg_union_band_arg b = &state1->bandarg[i];
			b->nband = state2->bandarg[i].nband;
			b->uniontype = state2->bandarg[i].uniontype;
			b->numraster = state2->bandarg[i].numraster;
			if (b->numraster > 0)
			{
				b->raster = palloc0(sizeof(rt_raster) * b->numraster);
				if (!rt_raster_is_empty(extent))
				{
					for (uint32_t j = 0; j < b->numraster; j++)
						b->raster[j] = rt_raster_clone(extent, 0);
				}
			}
		}
	}

	common = state1->numband < state2->numband ? state1->numband : state2->numband;
	itrset = palloc0(sizeof(struct rt_iterator_t) * 2);

	for (uint32_t i = 0; i < common; i++)
	{
		rtpg_union_band_arg b1 = &state1->bandarg[i];
		rtpg_union_band_arg b2 = &state2->bandarg[i];

		if (b1->nband != b2->nband || b1->uniontype != b2->uniontype || b1->numraster != b2->numraster)
			elog(ERROR,
			     "RASTER_union_combinefn: Cannot combine states with different aggregate parameters");

		if (!b1->has_input && b2->has_input)
		{
			b1->has_input = true;
			b1->result_pixtype = b2->result_pixtype;
			b1->result_nodata = b2->result_nodata;
		}
		else if (b1->has_input && b2->has_input && b1->result_pixtype != b2->result_pixtype)
		{
			b1->result_pixtype = PT_64BF;
		}

		for (uint32_t j = 0; j < b1->numraster; j++)
		{
			rtpg_union_type utype = b1->uniontype;
			if (b1->uniontype == UT_MEAN)
				utype = (j == 0) ? UT_COUNT : UT_SUM;
			else if (b1->uniontype == UT_RANGE)
				utype = (j == 0) ? UT_MIN : UT_MAX;

			rtpg_union_merge_working(itrset, b1, j, utype, b2->raster ? b2->raster[j] : NULL, b2->scaled);
		}
	}

	if (state1->numband > state2->numband)
	{
		rt_raster src_ext =
		    (state2->numband > 0 && state2->bandarg[0].numraster > 0) ? state2->bandarg[0].raster[0] : NULL;
		if (!rt_raster_is_empty(src_ext))
		{
			rt_raster placeholder = rt_raster_clone(src_ext, 0);
			for (uint32_t i = state2->numband; i < state1->numband; i++)
			{
				rtpg_union_band_arg b1 = &state1->bandarg[i];
				for (uint32_t j = 0; j < b1->numraster; j++)
				{
					rtpg_union_type utype = b1->uniontype;
					if (b1->uniontype == UT_MEAN)
						utype = (j == 0) ? UT_COUNT : UT_SUM;
					else if (b1->uniontype == UT_RANGE)
						utype = (j == 0) ? UT_MIN : UT_MAX;

					rtpg_union_merge_working(itrset, b1, j, utype, placeholder, NULL);
				}
			}
			rt_raster_destroy(placeholder);
		}
	}

	pfree(itrset);
	MemoryContextSwitchTo(oldcontext);
	PG_RETURN_POINTER(state1);
}

/* ---------------------------------------------------------------- */
/* Clip raster with geometry                                        */
/* ---------------------------------------------------------------- */

typedef struct rtpg_clip_band_t *rtpg_clip_band;
struct rtpg_clip_band_t {
	int nband;        /* band index */
	int hasnodata;    /* is there a user-specified NODATA? */
	double nodataval; /* user-specified NODATA */
};

typedef struct rtpg_clip_arg_t *rtpg_clip_arg;
struct rtpg_clip_arg_t {
	rt_extenttype extenttype;
	rt_raster raster;
	rt_raster mask;

	int numbands; /* number of bandargs */
	rtpg_clip_band band;
};

static rtpg_clip_arg
rtpg_clip_arg_init(void)
{
	rtpg_clip_arg arg = NULL;

	arg = palloc(sizeof(struct rtpg_clip_arg_t));
	if (arg == NULL)
	{
		elog(ERROR, "rtpg_clip_arg_init: Could not allocate memory for function arguments");
		return NULL;
	}

	arg->extenttype = ET_INTERSECTION;
	arg->raster = NULL;
	arg->mask = NULL;
	arg->numbands = 0;
	arg->band = NULL;

	return arg;
}

static void
rtpg_clip_arg_destroy(rtpg_clip_arg arg)
{
	if (arg->band != NULL)
		pfree(arg->band);

	if (arg->raster != NULL)
		rt_raster_destroy(arg->raster);
	if (arg->mask != NULL)
		rt_raster_destroy(arg->mask);

	pfree(arg);
}

static LWGEOM *
rtpg_clip_geom_2d(const GSERIALIZED *gser)
{
	LWGEOM *geom = lwgeom_from_gserialized(gser);
	LWGEOM *geom2d;

	if (lwgeom_ndims(geom) <= 2)
		return geom;

	geom2d = lwgeom_force_2d(geom);
	lwgeom_free(geom);
	return geom2d;
}

/* Clip to the source footprint before rasterizing, including on skewed grids. */
LWGEOM *
rtpg_clip_intersection(rt_raster raster, const GSERIALIZED *gser)
{
	LWGEOM *geom = rtpg_clip_geom_2d(gser);
	LWGEOM *hull = NULL;
	LWGEOM *intersection;

	if (!rt_raster_get_convex_hull(raster, &hull))
	{
		lwgeom_free(geom);
		elog(ERROR, "Could not get convex hull of raster");
	}
	intersection = lwgeom_intersection(hull, geom);
	lwgeom_free(hull);
	lwgeom_free(geom);
	if (!intersection)
		elog(ERROR, "Could not compute intersection of raster and geometry");
	return intersection;
}

/* Share the exact GDAL selection rule between clipping and statistics. */
rt_raster
rtpg_clip_mask(rt_raster raster, const LWGEOM *geom, bool touched)
{
	double gt[6];
	char *options[] = {"ALL_TOUCHED=TRUE", NULL};
	lwvarlena_t *wkb = lwgeom_to_wkb_varlena(geom, WKB_SFSQL);
	rt_raster mask;

	rt_raster_get_geotransform_matrix(raster, gt);
	mask = rt_raster_gdal_rasterize((unsigned char *)wkb->data,
					LWSIZE_GET(wkb->size) - LWVARHDRSZ,
					NULL,
					0,
					NULL,
					NULL,
					NULL,
					NULL,
					NULL,
					NULL,
					NULL,
					&gt[1],
					&gt[5],
					NULL,
					NULL,
					&gt[0],
					&gt[3],
					&gt[2],
					&gt[4],
					touched ? options : NULL);
	pfree(wkb);
	if (!mask)
		elog(ERROR, "Could not rasterize intersection geometry");
	rt_raster_set_srid(mask, clamp_srid(rt_raster_get_srid(raster)));
	if (rt_raster_is_empty(mask))
		rt_raster_set_geotransform_matrix(mask, gt);
	return mask;
}

/* Burn the visible part of the same integer line GDAL draws. The major
 * axis advances by one pixel and the minor coordinate rounds to nearest.
 * A half-step tie stays on the side nearer the original first endpoint.
 * Compute the phase at the first visible step instead of visiting pixels
 * outside the raster. */
static void
rtpg_clip_burn_cell(uint8_t *data, const int size[2], int axis, int major, int64_t minor)
{
	if (minor >= 0 && minor < size[1 - axis])
	{
		size_t x = axis ? (size_t)minor : (size_t)major;
		size_t y = axis ? (size_t)major : (size_t)minor;
		data[y * size[0] + x] = 1;
	}
}

/* GDAL's integer coordinate range gives differences of at most UINT32_MAX.
 * A product of two such differences plus half a difference fits in uint64_t. */
static void
rtpg_clip_burn_segment(uint8_t *data, const int size[2], const int64_t start[2], const int64_t end[2])
{
	uint64_t dx = llabs(end[0] - start[0]);
	uint64_t dy = llabs(end[1] - start[1]);
	int axis = dy > dx;
	int minor_axis = 1 - axis;
	bool reversed = start[axis] > end[axis];
	const int64_t *lo = reversed ? end : start;
	const int64_t *hi = reversed ? start : end;
	uint64_t major_delta = axis ? dy : dx;
	uint64_t minor_delta = axis ? dx : dy;
	int first = Max(lo[axis], 0);
	int last = Min(hi[axis], size[axis] - 1);
	int sign = hi[minor_axis] < lo[minor_axis] ? -1 : 1;
	uint64_t phase;

	if (major_delta == 0)
	{
		rtpg_clip_burn_cell(data, size, axis, first, lo[minor_axis]);
		return;
	}

	phase = (first - lo[axis]) * minor_delta + (major_delta - !reversed) / 2;
	for (int i = first; i <= last; i++)
	{
		int64_t offset = phase / major_delta;
		rtpg_clip_burn_cell(data, size, axis, i, lo[minor_axis] + sign * offset);
		phase += minor_delta;
	}
}

typedef struct {
	double gt[6];
	double det;
	double det_error;
	POINT2D corners[4];
	bool have_corners;
} rtpg_clip_grid;

/* Bound the roundoff from subtracting the origin, multiplying the two
 * terms and subtracting the products, including subnormal results. */
static double
rtpg_clip_transform_error(double left, double right)
{ return 8 * (DBL_EPSILON * fabs(left) + DBL_EPSILON * fabs(right) + DBL_MIN); }

static bool
rtpg_clip_rational_pixel(const rtpg_clip_grid *grid, double x, double y, mpq_t column, mpq_t row)
{
	const double *gt = grid->gt;
	mpq_t sx, sy, kx, ky, dx, dy, det, product;
	bool valid;

	mpq_inits(sx, sy, kx, ky, dx, dy, det, product, NULL);
	mpq_set_d(sx, gt[1]);
	mpq_set_d(sy, gt[5]);
	mpq_set_d(kx, gt[2]);
	mpq_set_d(ky, gt[4]);
	mpq_set_d(dx, x);
	mpq_set_d(dy, y);
	mpq_set_d(product, gt[0]);
	mpq_sub(dx, dx, product);
	mpq_set_d(product, gt[3]);
	mpq_sub(dy, dy, product);
	mpq_mul(det, sx, sy);
	mpq_mul(product, kx, ky);
	mpq_sub(det, det, product);
	valid = mpq_sgn(det) != 0;
	if (valid)
	{
		mpq_mul(column, dx, sy);
		mpq_mul(product, dy, kx);
		mpq_sub(column, column, product);
		mpq_div(column, column, det);
		mpq_mul(row, dy, sx);
		mpq_mul(product, dx, ky);
		mpq_sub(row, row, product);
		mpq_div(row, row, det);
	}
	mpq_clears(sx, sy, kx, ky, dx, dy, det, product, NULL);
	return valid;
}

/* GMP truncates toward zero. Preserve floor on the negative side as well
 * when rounding lands exactly on an integer above the rational coordinate. */
static double
rtpg_clip_pixel_to_double(mpq_t pixel)
{
	double rounded = mpq_get_d(pixel);

	if (rounded >= INT32_MIN && rounded <= 0 && rounded == floor(rounded) &&
	    mpq_cmp_si(pixel, (long)rounded, 1) < 0)
		return nextafter(rounded, -INFINITY);
	return rounded;
}

static bool
rtpg_clip_world_to_pixel(const rtpg_clip_grid *grid, double x, double y, double pixel[2])
{
	const double *gt = grid->gt;
	/* Solve after subtracting the origin to keep large world coordinates
	 * out of the determinant numerators. */
	double dx = x - gt[0], dy = y - gt[3];
	double left[2] = {dx * gt[5], dy * gt[1]};
	double right[2] = {dy * gt[2], dx * gt[4]};
	double det_lower = fabs(grid->det) - grid->det_error;
	bool exact = !(det_lower > 0);

	if (!isfinite(x) || !isfinite(y))
		return false;
	for (int axis = 0; axis < 2 && !exact; axis++)
	{
		double position = (left[axis] - right[axis]) / grid->det;
		/* Enclose the quotient before choosing the cell. This bound only
		 * chooses the arithmetic path. */
		double error = (rtpg_clip_transform_error(left[axis], right[axis]) + fabs(position) * grid->det_error) /
				   det_lower +
			       rtpg_clip_transform_error(position, 0);
		exact = !isfinite(error) || floor(position - error) != floor(position + error);
		pixel[axis] = position;
	}
	if (exact)
	{
		mpq_t column, row;
		bool valid;

		mpq_inits(column, row, NULL);
		valid = rtpg_clip_rational_pixel(grid, x, y, column, row);
		pixel[0] = rtpg_clip_pixel_to_double(column);
		pixel[1] = rtpg_clip_pixel_to_double(row);
		mpq_clears(column, row, NULL);
		return valid;
	}
	return true;
}

static Datum
rtpg_clip_pixel_numeric(int value)
{ return DirectFunctionCall1(int4_numeric, Int32GetDatum(value)); }

static void
rtpg_clip_distant_pixel(const POINT2D *point, const rtpg_clip_grid *grid, Datum pixel[2])
{
	mpq_t coordinate[2];
	mpz_t whole;

	mpq_inits(coordinate[0], coordinate[1], NULL);
	mpz_init(whole);
	if (!rtpg_clip_rational_pixel(grid, point->x, point->y, coordinate[0], coordinate[1]))
	{
		mpq_clears(coordinate[0], coordinate[1], NULL);
		mpz_clear(whole);
		elog(ERROR, "RASTER_clip: Could not invert the raster geotransform");
	}
	for (int axis = 0; axis < 2; axis++)
	{
		char *str;
		mpz_fdiv_q(whole, mpq_numref(coordinate[axis]), mpq_denref(coordinate[axis]));
		str = palloc(mpz_sizeinbase(whole, 10) + 2);
		mpz_get_str(str, 10, whole);
		pixel[axis] = DirectFunctionCall3(
		    numeric_in, CStringGetDatum(str), ObjectIdGetDatum(InvalidOid), Int32GetDatum(-1));
		pfree(str);
	}
	mpq_clears(coordinate[0], coordinate[1], NULL);
	mpz_clear(whole);
}

/* When the original vertices are outside GDAL's integer range, apply the same
 * rule with exact arithmetic. Keep the grid translation even if it is small
 * compared with the transformed endpoints. */
static void
rtpg_clip_burn_distant_segment(uint8_t *data,
			       const int size[2],
			       const POINT2D *start,
			       const POINT2D *end,
			       const rtpg_clip_grid *grid)
{
	Datum a[2], b[2];
	Datum dx, dy, lower, upper, major_limit;
	Datum major_delta, minor_delta, bias, first_step, phase;
	const Datum *lo, *hi;
	int axis, minor_axis, first, last;
	bool reversed;
	PGFunction shift;

	rtpg_clip_distant_pixel(start, grid, a);
	rtpg_clip_distant_pixel(end, grid, b);
	dx = DirectFunctionCall1(numeric_abs, DirectFunctionCall2(numeric_sub, b[0], a[0]));
	dy = DirectFunctionCall1(numeric_abs, DirectFunctionCall2(numeric_sub, b[1], a[1]));
	axis = DatumGetInt32(DirectFunctionCall2(numeric_cmp, dy, dx)) > 0;
	minor_axis = 1 - axis;
	reversed = DatumGetInt32(DirectFunctionCall2(numeric_cmp, a[axis], b[axis])) > 0;
	lo = reversed ? b : a;
	hi = reversed ? a : b;
	lower = rtpg_clip_pixel_numeric(0);
	major_limit = rtpg_clip_pixel_numeric(size[axis] - 1);
	if (DatumGetInt32(DirectFunctionCall2(numeric_cmp, hi[axis], lower)) < 0 ||
	    DatumGetInt32(DirectFunctionCall2(numeric_cmp, lo[axis], major_limit)) > 0)
		return;

	first = DatumGetInt32(DirectFunctionCall2(numeric_cmp, lo[axis], lower)) > 0
		    ? DatumGetInt32(DirectFunctionCall1(numeric_int4, lo[axis]))
		    : 0;
	last = DatumGetInt32(DirectFunctionCall2(numeric_cmp, hi[axis], major_limit)) < 0
		   ? DatumGetInt32(DirectFunctionCall1(numeric_int4, hi[axis]))
		   : size[axis] - 1;
	major_delta = axis ? dy : dx;
	minor_delta = axis ? dx : dy;
	upper = rtpg_clip_pixel_numeric(size[minor_axis]);

	if (DatumGetInt32(DirectFunctionCall2(numeric_cmp, major_delta, lower)) == 0)
	{
		if (DatumGetInt32(DirectFunctionCall2(numeric_cmp, lo[minor_axis], lower)) >= 0 &&
		    DatumGetInt32(DirectFunctionCall2(numeric_cmp, lo[minor_axis], upper)) < 0)
			rtpg_clip_burn_cell(
			    data, size, axis, first, DatumGetInt32(DirectFunctionCall1(numeric_int4, lo[minor_axis])));
		return;
	}

	bias = reversed ? major_delta : DirectFunctionCall2(numeric_sub, major_delta, rtpg_clip_pixel_numeric(1));
	bias = DirectFunctionCall2(numeric_div_trunc, bias, rtpg_clip_pixel_numeric(2));
	first_step = DirectFunctionCall2(numeric_sub, rtpg_clip_pixel_numeric(first), lo[axis]);
	phase = DirectFunctionCall2(numeric_add, DirectFunctionCall2(numeric_mul, first_step, minor_delta), bias);
	shift = DatumGetInt32(DirectFunctionCall2(numeric_cmp, hi[minor_axis], lo[minor_axis])) < 0 ? numeric_sub
												    : numeric_add;

	for (int i = first; i <= last; i++)
	{
		Datum offset = DirectFunctionCall2(numeric_div_trunc, phase, major_delta);
		Datum minor = DirectFunctionCall2(shift, lo[minor_axis], offset);
		Datum next_phase = DirectFunctionCall2(numeric_add, phase, minor_delta);
		if (DatumGetInt32(DirectFunctionCall2(numeric_cmp, minor, lower)) >= 0 &&
		    DatumGetInt32(DirectFunctionCall2(numeric_cmp, minor, upper)) < 0)
			rtpg_clip_burn_cell(
			    data, size, axis, i, DatumGetInt32(DirectFunctionCall1(numeric_int4, minor)));
		pfree(DatumGetPointer(minor));
		pfree(DatumGetPointer(offset));
		pfree(DatumGetPointer(phase));
		phase = next_phase;
	}
}

/* Classify world-coordinate segment endpoints before rounding to pixels.
 * Use the orient2d error bound as a filter and exact rationals when the
 * sign is uncertain, including cancellation, underflow and overflow. */
static int
rtpg_clip_orientation(const POINT2D *a, const POINT2D *b, const POINT2D *p)
{
	double left = (a->x - p->x) * (b->y - p->y);
	double right = (a->y - p->y) * (b->x - p->x);
	double det = left - right;
	double bound = (3.0 + 16.0 * DBL_EPSILON) * DBL_EPSILON * (fabs(left) + fabs(right));
	mpq_t ax, ay, bx, by, px, py;
	int cmp;

	if (bound >= DBL_MIN && fabs(det) > bound)
		return det > 0.0 ? 1 : -1;
	if ((p->x == a->x && p->y == a->y) || (p->x == b->x && p->y == b->y) || (a->x == b->x && a->y == b->y) ||
	    (a->x == b->x && b->x == p->x) || (a->y == b->y && b->y == p->y))
		return 0;

	mpq_inits(ax, ay, bx, by, px, py, NULL);
	mpq_set_d(ax, a->x);
	mpq_set_d(ay, a->y);
	mpq_set_d(bx, b->x);
	mpq_set_d(by, b->y);
	mpq_set_d(px, p->x);
	mpq_set_d(py, p->y);
	mpq_sub(ax, ax, px);
	mpq_sub(ay, ay, py);
	mpq_sub(bx, bx, px);
	mpq_sub(by, by, py);
	mpq_mul(ax, ax, by);
	mpq_mul(ay, ay, bx);
	cmp = mpq_cmp(ax, ay);
	mpq_clears(ax, ay, bx, by, px, py, NULL);
	return (cmp > 0) - (cmp < 0);
}

/* A segment hits the footprint when it meets a shell edge or lies inside.
 * Check the represented world-coordinate ring, including boundary touches. */
static bool
rtpg_clip_segment_hits_hull(const POINT2D *a, const POINT2D *b, const POINT2D corners[4])
{
	double xmin = Min(a->x, b->x);
	double xmax = Max(a->x, b->x);
	double ymin = Min(a->y, b->y);
	double ymax = Max(a->y, b->y);
	int winding = 0;

	for (int i = 0; i < 4; i++)
	{
		const POINT2D *c = &corners[i];
		const POINT2D *d = &corners[(i + 1) % 4];
		int side = rtpg_clip_orientation(c, d, a);

		if (xmin <= Max(c->x, d->x) && xmax >= Min(c->x, d->x) && ymin <= Max(c->y, d->y) &&
		    ymax >= Min(c->y, d->y) && side * rtpg_clip_orientation(c, d, b) <= 0 &&
		    rtpg_clip_orientation(a, b, c) * rtpg_clip_orientation(a, b, d) <= 0)
			return true;

		if (c->y <= a->y && a->y < d->y && side > 0)
			winding++;
		else if (d->y <= a->y && a->y < c->y && side < 0)
			winding--;
	}

	return winding != 0;
}

typedef struct {
	mpq_t crossing;
	mpq_t step;
	double dcrossing;
	double dstep;
	int first_row;
	int end_row;
} rtpg_clip_edge;

typedef struct {
	int width;
	int height;
	uint8_t *data;
	uint32_t count;
	rtpg_clip_edge *edges;
	mpq_t vertices[2][2];
	mpq_t half;
	mpq_t work;
	mpz_t index;
} rtpg_clip_scan;

static void
rtpg_clip_span(rtpg_clip_scan *scan, int row, int first, int end)
{
	if (first < end)
		memset(scan->data + (size_t)row * scan->width + first, 1, end - first);
}

static int
rtpg_clip_scan_index(rtpg_clip_scan *scan, const mpq_t coordinate, int limit, bool ceil_index)
{
	if (mpq_sgn(coordinate) <= 0)
		return 0;
	if (mpq_cmp_ui(coordinate, limit, 1) >= 0)
		return limit;
	if (ceil_index)
		mpz_cdiv_q(scan->index, mpq_numref(coordinate), mpq_denref(coordinate));
	else
		mpz_fdiv_q(scan->index, mpq_numref(coordinate), mpq_denref(coordinate));
	return mpz_get_ui(scan->index);
}

/* GDAL orients each world-coordinate ring clockwise for horizontal ties.
 * The turn at its lexicographically least vertex determines the winding. */
static bool
rtpg_clip_ring_clockwise(const POINTARRAY *ring)
{
	uint32_t count = ring->npoints - 1;
	uint32_t first = 0;
	const POINT2D *p = getPoint2d_cp(ring, first);
	const POINT2D *prev, *next;
	uint32_t i;

	for (i = 0; i < count; i++)
	{
		const POINT2D *q = getPoint2d_cp(ring, i);
		if ((i & 1023U) == 0)
			CHECK_FOR_INTERRUPTS();
		if (!isfinite(q->x) || !isfinite(q->y))
			elog(ERROR, "RASTER_clip: Polygon coordinates are not finite");
		if (q->x < p->x || (q->x == p->x && q->y < p->y))
		{
			first = i;
			p = q;
		}
	}
	i = first;
	do
	{
		i = i ? i - 1 : count - 1;
		prev = getPoint2d_cp(ring, i);
	} while (i != first && prev->x == p->x && prev->y == p->y);
	i = first;
	do
	{
		i = (i + 1) % count;
		next = getPoint2d_cp(ring, i);
	} while (i != first && next->x == p->x && next->y == p->y);
	return rtpg_clip_orientation(prev, p, next) < 0;
}

/* Use scanline centers as exact rationals. An error in an interpolated
 * crossing can change the cell even when both vertex coordinates are
 * far from a center. Retain the GDAL half-open span and horizontal tie. */
static void
rtpg_clip_scan_edge(rtpg_clip_scan *scan, mpq_t a[2], mpq_t b[2], bool clockwise)
{
	int order = mpq_cmp(a[1], b[1]);
	int first, end;
	rtpg_clip_edge *edge;

	if (order == 0)
	{
		int row;
		if ((mpq_cmp(a[0], b[0]) > 0) != clockwise)
			return;
		mpq_sub(scan->work, a[1], scan->half);
		if (mpq_cmp_ui(scan->work, scan->height, 1) >= 0 || mpq_sgn(scan->work) < 0 ||
		    mpz_cmp_ui(mpq_denref(scan->work), 1) != 0)
			return;
		row = mpz_get_ui(mpq_numref(scan->work));
		mpq_add(scan->work, a[0], scan->half);
		first = rtpg_clip_scan_index(scan, scan->work, scan->width, false);
		mpq_add(scan->work, b[0], scan->half);
		end = rtpg_clip_scan_index(scan, scan->work, scan->width, false);
		rtpg_clip_span(scan, row, Min(first, end), Max(first, end));
		return;
	}
	if (order > 0)
	{
		mpq_t *swap = a;
		a = b;
		b = swap;
	}
	mpq_sub(scan->work, a[1], scan->half);
	first = rtpg_clip_scan_index(scan, scan->work, scan->height, true);
	mpq_sub(scan->work, b[1], scan->half);
	end = rtpg_clip_scan_index(scan, scan->work, scan->height, true);
	if (first == end)
		return;

	edge = &scan->edges[scan->count++];
	edge->first_row = first;
	edge->end_row = end;
	mpq_inits(edge->crossing, edge->step, NULL);
	mpq_sub(edge->step, b[0], a[0]);
	mpq_sub(scan->work, b[1], a[1]);
	mpq_div(edge->step, edge->step, scan->work);
	mpq_set_ui(edge->crossing, 2 * first + 1, 2);
	mpq_sub(edge->crossing, edge->crossing, a[1]);
	mpq_mul(edge->crossing, edge->crossing, edge->step);
	mpq_add(edge->crossing, edge->crossing, a[0]);
	mpq_add(edge->crossing, edge->crossing, scan->half);
	edge->dcrossing = mpq_get_d(edge->crossing);
	edge->dstep = mpq_get_d(edge->step);
}

static int
rtpg_clip_edge_order(const void *a, const void *b)
{ return ((const rtpg_clip_edge *)a)->first_row - ((const rtpg_clip_edge *)b)->first_row; }

/* Compute the clipped scanline column in binary64 when the error interval falls
 * strictly inside one pixel column (or clamps to 0 or scan->width), falling back
 * to exact rationals near pixel boundaries or on overflow. */
static int
rtpg_clip_edge_col(rtpg_clip_scan *scan, const rtpg_clip_edge *edge, int row)
{
	double k = row - edge->first_row;
	double val = edge->dcrossing + k * edge->dstep;
	/* mpq_get_d truncates toward zero (<= 1 DBL_EPSILON relative); 4*DBL_EPSILON
	 * covers truncation of both endpoints, k*step, sum, and boundary comparisons. */
	double err =
	    4.0 * DBL_EPSILON * (fabs(edge->dcrossing) + k * fabs(edge->dstep) + fabs(val)) + (8.0 + 2.0 * k) * DBL_MIN;

	if (isfinite(err))
	{
		if (val + err < 1.0)
			return 0;
		if (val - err >= scan->width)
			return scan->width;
		if (val - err >= 0.0 && val + err < scan->width && floor(val - err) == floor(val + err))
			return (int)floor(val - err);
	}
	mpq_set_ui(scan->work, row - edge->first_row, 1);
	mpq_mul(scan->work, scan->work, edge->step);
	mpq_add(scan->work, scan->work, edge->crossing);
	return rtpg_clip_scan_index(scan, scan->work, scan->width, false);
}

static void
rtpg_clip_scan_rows(rtpg_clip_scan *scan)
{
	uint32_t *active = palloc(sizeof(*active) * scan->count);
	/* Parity toggle array avoids qsort(crossings) per scanline row. */
	uint8_t *parity = palloc0((size_t)scan->width + 1);
	uint32_t next = 0, nactive = 0;

	qsort(scan->edges, scan->count, sizeof(*scan->edges), rtpg_clip_edge_order);
	for (int row = 0; next < scan->count || nactive; row++)
	{
		uint32_t remaining = 0;
		int min_col = scan->width, max_col = 0;

		CHECK_FOR_INTERRUPTS();
		if (nactive == 0)
			row = scan->edges[next].first_row;
		while (next < scan->count && scan->edges[next].first_row == row)
			active[nactive++] = next++;
		for (uint32_t i = 0; i < nactive; i++)
		{
			const rtpg_clip_edge *edge = &scan->edges[active[i]];
			int col;

			if ((i & 1023U) == 0)
				CHECK_FOR_INTERRUPTS();
			col = rtpg_clip_edge_col(scan, edge, row);
			parity[col] ^= 1;
			min_col = Min(min_col, col);
			max_col = Max(max_col, col);
			if (row + 1 < edge->end_row)
				active[remaining++] = active[i];
		}
		if (nactive > 0)
		{
			uint8_t *dst = scan->data + (size_t)row * scan->width;
			uint8_t inside = 0;

			for (int x = min_col; x < max_col; x++)
			{
				inside ^= parity[x];
				dst[x] |= inside;
			}
			memset(parity + min_col, 0, (size_t)(max_col - min_col + 1));
		}
		nactive = remaining;
	}
	pfree(parity);
	pfree(active);
}

static void
rtpg_clip_burn_polygon(rt_raster mask, POINTARRAY *const *rings, uint32_t nrings, const rtpg_clip_grid *grid)
{
	rtpg_clip_scan *scan = palloc0(sizeof(*scan));
	size_t capacity = 0;

	for (uint32_t i = 0; i < nrings; i++)
	{
		if (rings[i]->npoints > MaxAllocSize / sizeof(*scan->edges) - capacity)
			elog(ERROR, "RASTER_clip: Too many polygon edges");
		capacity += rings[i]->npoints;
	}
	scan->edges = palloc(sizeof(*scan->edges) * capacity);
	scan->width = rt_raster_get_width(mask);
	scan->height = rt_raster_get_height(mask);
	scan->data = rt_band_get_data(rt_raster_get_band(mask, 0));
	mpq_inits(scan->vertices[0][0],
		  scan->vertices[0][1],
		  scan->vertices[1][0],
		  scan->vertices[1][1],
		  scan->half,
		  scan->work,
		  NULL);
	mpq_set_ui(scan->half, 1, 2);
	mpz_init(scan->index);

	PG_TRY();
	{
		for (uint32_t i = 0; i < nrings; i++)
		{
			const POINTARRAY *ring = rings[i];
			bool clockwise;

			if (ring->npoints < 4)
				continue;
			clockwise = rtpg_clip_ring_clockwise(ring);

			for (uint32_t j = 0; j < ring->npoints; j++)
			{
				const POINT2D *p = getPoint2d_cp(ring, j);
				mpq_t *current = scan->vertices[j % 2];

				CHECK_FOR_INTERRUPTS();
				if (!isfinite(p->x) || !isfinite(p->y) ||
				    !rtpg_clip_rational_pixel(grid, p->x, p->y, current[0], current[1]))
					elog(ERROR,
					     "RASTER_clip: Could not transform polygon vertex to raster coordinates");
				if (j)
					rtpg_clip_scan_edge(scan, scan->vertices[1 - j % 2], current, clockwise);
			}
		}
		if (scan->count)
			rtpg_clip_scan_rows(scan);
	}
	PG_FINALLY();
	{
		for (uint32_t i = 0; i < scan->count; i++)
			mpq_clears(scan->edges[i].crossing, scan->edges[i].step, NULL);
		mpq_clears(scan->vertices[0][0],
			   scan->vertices[0][1],
			   scan->vertices[1][0],
			   scan->vertices[1][1],
			   scan->half,
			   scan->work,
			   NULL);
		mpz_clear(scan->index);
	}
	PG_END_TRY();
	pfree(scan->edges);
	pfree(scan);
}

static void
rtpg_clip_burn_line(rt_raster mask, const POINTARRAY *points, rtpg_clip_grid *grid)
{
	int size[2] = {rt_raster_get_width(mask), rt_raster_get_height(mask)};
	uint8_t *data = rt_band_get_data(rt_raster_get_band(mask, 0));
	MemoryContext scratch = NULL;
	double ends[2][2];

	if (!grid->have_corners)
	{
		LWGEOM *hull;
		if (!rt_raster_get_convex_hull(mask, &hull))
			elog(ERROR, "RASTER_clip: Could not get convex hull of raster");
		for (uint32_t k = 0; k < 4; k++)
		{
			grid->corners[k] = *getPoint2d_cp(((const LWPOLY *)hull)->rings[0], k);
			if (!isfinite(grid->corners[k].x) || !isfinite(grid->corners[k].y))
				elog(ERROR, "RASTER_clip: Raster footprint coordinates are not finite");
		}
		lwgeom_free(hull);
		grid->have_corners = true;
	}

	/* GDAL visits LineString vertices from last to first. */
	for (uint32_t j = points->npoints; j > 0; j--)
	{
		const POINT2D *p = getPoint2d_cp(points, j - 1);
		const POINT2D *q;
		double *next = ends[j % 2];
		const double *prev = ends[1 - j % 2];
		CHECK_FOR_INTERRUPTS();
		if (!rtpg_clip_world_to_pixel(grid, p->x, p->y, next))
			elog(ERROR, "RASTER_clip: Could not transform line vertex to raster coordinates");
		next[0] = floor(next[0]);
		next[1] = floor(next[1]);
		if (j == points->npoints)
			continue;
		q = getPoint2d_cp(points, j);
		/* Reject only disjoint segments. Moving either endpoint would
		 * alter the line rasterization phase. */
		if (!rtpg_clip_segment_hits_hull(q, p, grid->corners))
			continue;
		if (isfinite(prev[0]) && isfinite(prev[1]) && isfinite(next[0]) && isfinite(next[1]) &&
		    Min(prev[0], next[0]) >= INT32_MIN && Max(prev[0], next[0]) <= INT32_MAX &&
		    Min(prev[1], next[1]) >= INT32_MIN && Max(prev[1], next[1]) <= INT32_MAX)
		{
			int64_t a[2] = {(int64_t)prev[0], (int64_t)prev[1]};
			int64_t b[2] = {(int64_t)next[0], (int64_t)next[1]};
			if (Max(a[0], b[0]) < 0 || Min(a[0], b[0]) >= size[0] || Max(a[1], b[1]) < 0 ||
			    Min(a[1], b[1]) >= size[1])
				continue;
			rtpg_clip_burn_segment(data, size, a, b);
		}
		else
		{
			MemoryContext old;
			if (!scratch)
				scratch =
				    AllocSetContextCreate(CurrentMemoryContext, "ST_Clip line", ALLOCSET_SMALL_SIZES);
			old = MemoryContextSwitchTo(scratch);
			rtpg_clip_burn_distant_segment(data, size, q, p, grid);
			MemoryContextSwitchTo(old);
			MemoryContextReset(scratch);
		}
	}
	if (scratch)
		MemoryContextDelete(scratch);
}

/* Accumulate each member on the original grid. Overlay can move an edge
 * across a cell center, or change the phase of a line at a crossing. */
static void
rtpg_clip_burn_geometry(rt_raster mask, const LWGEOM *geom, rtpg_clip_grid *grid)
{
	CHECK_FOR_INTERRUPTS();
	check_stack_depth();
	if (lwgeom_is_empty(geom))
		return;

	switch (geom->type)
	{
	case POINTTYPE: {
		const POINT2D *p = getPoint2d_cp(((const LWPOINT *)geom)->point, 0);
		double pixel[2];
		if (!rtpg_clip_world_to_pixel(grid, p->x, p->y, pixel))
			elog(ERROR, "RASTER_clip: Could not transform point to raster coordinates");
		if (pixel[0] >= 0 && pixel[0] < rt_raster_get_width(mask) && pixel[1] >= 0 &&
		    pixel[1] < rt_raster_get_height(mask))
		{
			uint8_t *data = rt_band_get_data(rt_raster_get_band(mask, 0));
			data[(size_t)pixel[1] * rt_raster_get_width(mask) + (size_t)pixel[0]] = 1;
		}
		break;
	}
	case LINETYPE:
		rtpg_clip_burn_line(mask, ((const LWLINE *)geom)->points, grid);
		break;
	case POLYGONTYPE: {
		const LWPOLY *poly = (const LWPOLY *)geom;
		rtpg_clip_burn_polygon(mask, poly->rings, poly->nrings, grid);
		break;
	}
	case TRIANGLETYPE:
		rtpg_clip_burn_polygon(mask, &((const LWTRIANGLE *)geom)->points, 1, grid);
		break;
	default:
		if (lwgeom_is_collection(geom) && geom->type != COMPOUNDTYPE && geom->type != CURVEPOLYTYPE)
		{
			const LWCOLLECTION *collection = (const LWCOLLECTION *)geom;
			for (uint32_t i = 0; i < collection->ngeoms; i++)
				rtpg_clip_burn_geometry(mask, collection->geoms[i], grid);
		}
		else if (lwgeom_type_arc(geom))
		{
			/* Match the stroking used by LWGEOM2GEOS. */
			LWGEOM *linear = lwgeom_stroke(geom, 32);
			if (!linear || linear->type == geom->type)
				elog(ERROR, "RASTER_clip: Could not linearize input geometry");
			rtpg_clip_burn_geometry(mask, linear, grid);
			lwgeom_free(linear);
		}
		else
			elog(ERROR, "RASTER_clip: Unsupported input geometry");
	}
}

static rt_raster
rtpg_clip_array_mask(ArrayType *array, rt_raster raster, int32_t srid, const double gt[6])
{
	ArrayIterator iterator = array_create_iterator(array, 0, NULL);
	rtpg_clip_grid grid = {0};
	rt_raster mask = NULL;
	Datum element;
	bool isnull;
	bool empty = rt_raster_is_empty(raster) || rt_raster_get_num_bands(raster) == 0;

	while (array_iterate(iterator, &element, &isnull))
	{
		GSERIALIZED *member;
		if (isnull)
			continue;

		member = (GSERIALIZED *)PG_DETOAST_DATUM(element);
		if (clamp_srid(gserialized_get_srid(member)) != srid)
			elog(ERROR, "Geometry provided does not have the same SRID as the raster");

		if (!empty && !gserialized_is_empty(member))
		{
			LWGEOM *geom;
			if (!mask)
			{
				double left = gt[1] * gt[5], right = gt[2] * gt[4];
				for (uint32_t i = 0; i < 6; i++)
					if (!isfinite(gt[i]))
						elog(ERROR, "RASTER_clip: The raster geotransform is not finite");
				memcpy(grid.gt, gt, sizeof(grid.gt));
				grid.det = left - right;
				grid.det_error = rtpg_clip_transform_error(left, right);
				mask = rt_raster_clone(raster, 0);
				if (!mask || rt_raster_generate_new_band(mask, PT_8BUI, 0, true, 0, 0) < 0)
					elog(ERROR, "RASTER_clip: Could not create mask");
				/* Direct writes below bypass the band setter. */
				rt_band_set_isnodata_flag(rt_raster_get_band(mask, 0), false);
			}
			geom = rtpg_clip_geom_2d(member);
			rtpg_clip_burn_geometry(mask, geom, &grid);
			lwgeom_free(geom);
		}
		if (PointerGetDatum(member) != element)
			pfree(member);
	}
	array_free_iterator(iterator);
	return mask ? mask : rt_raster_new(0, 0);
}

/* An empty mask takes the type minimum. Full coverage needs no marker. */
static bool
rtpg_clip_array_nodata(rt_band input, rt_band mask, double *nodata)
{
	const uint8_t *selected;
	size_t count = (size_t)rt_band_get_width(input) * rt_band_get_height(input);

	if (!mask)
		return true;
	selected = rt_band_get_data(mask);
	if (!memchr(selected, 0, count))
		return false;
	if (!rt_band_find_masked_nodata(input, selected, nodata))
		ereport(
		    ERROR,
		    (errcode(ERRCODE_DATA_EXCEPTION),
		     errmsg("No unused NODATA value for clipped %s band", rt_pixtype_name(rt_band_get_pixtype(input))),
		     errhint("Pass an explicit NODATA value to allow that value to mask data pixels.")));
	return true;
}

/* Array masks, input and output use the same grid and pixel type. Copy
 * stored samples directly so infinities and NaN payloads survive the clip. */
static void
rtpg_clip_array_copy(rt_band input, rt_band output, rt_band mask)
{
	const uint8_t *selected = rt_band_get_data(mask);
	const uint8_t *src = NULL;
	uint8_t *dst = rt_band_get_data(output);
	int pixel_size = rt_pixtype_size_for(__func__, rt_band_get_pixtype(input));
	uint16_t width = rt_band_get_width(input);
	uint16_t height = rt_band_get_height(input);
	bool all_nodata = rt_band_get_isnodata_flag(output);
	bool input_has_nodata = rt_band_get_hasnodata_flag(input);

	if (pixel_size < 1 || !selected || !dst)
		elog(ERROR, "RASTER_clip: Invalid mask or output band");

	for (uint32_t y = 0; y < height; y++)
	{
		CHECK_FOR_INTERRUPTS();
		for (uint32_t x = 0; x < width; x++)
		{
			size_t pixel = (size_t)y * width + x;
			size_t offset = pixel * (size_t)pixel_size;

			if (!selected[pixel])
				continue;

			/* A disjoint mask must not open an out-of-database band. */
			if (!src)
			{
				src = rt_band_get_data(input);
				if (!src)
					elog(ERROR, "RASTER_clip: Could not get input band data");
			}
			if (input_has_nodata || all_nodata)
			{
				double value;
				bool missing = false;
				if (!rt_band_get_pixel(input, x, y, &value, &missing))
					elog(ERROR, "RASTER_clip: Could not get pixel value");
				if (missing)
					continue;
				if (all_nodata && !rt_band_clamped_value_is_nodata(output, value))
				{
					all_nodata = false;
					rt_band_set_isnodata_flag(output, false);
				}
			}
			memcpy(dst + offset, src + offset, (size_t)pixel_size);
		}
	}
}

static Datum
raster_clip(PG_FUNCTION_ARGS, bool geom_array)
{
	const int geom_arg = geom_array ? 1 : 2;
	rt_pgraster *pgraster = NULL;
	double gt[6] = {0};
	int32_t srid = SRID_UNKNOWN;

	rt_pgraster *pgrtn = NULL;
	rt_raster rtn = NULL;

	GSERIALIZED *gser = NULL;
	LWGEOM *geom = NULL;

	ArrayType *array;
	Oid etype;
	Datum *e;
	bool *nulls;

	int16 typlen;
	bool typbyval;
	char typalign;

	int k = 0;
	rtpg_clip_arg arg = NULL;

	rt_pixtype pixtype;
	int hasnodata;
	double nodataval;

	double offset[4] = {0.};
	int width = 0;
	int height = 0;
	int mask_width = 0;
	int mask_height = 0;
	rt_band input_band = NULL;
	rt_band mask_band = NULL;
	rt_band output_band = NULL;
	double value;
	bool isnodata;

	POSTGIS_RT_DEBUG(3, "Starting...");

	/* raster or geometry is NULL, return NULL */
	if (PG_ARGISNULL(0) || PG_ARGISNULL(geom_arg))
		PG_RETURN_NULL();

	/* init arg */
	arg = rtpg_clip_arg_init();
	if (arg == NULL)
	{
		elog(ERROR, "RASTER_clip: Could not initialize argument structure");
		PG_RETURN_NULL();
	}

	/* raster (0) */
	pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));

	/* Get raster object */
	arg->raster = rt_raster_deserialize(pgraster, FALSE);
	if (arg->raster == NULL)
	{
		rtpg_clip_arg_destroy(arg);
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_clip: Could not deserialize raster");
		PG_RETURN_NULL();
	}

	/* raster is empty, return empty raster */
	if (!geom_array && (rt_raster_is_empty(arg->raster) || rt_raster_get_num_bands(arg->raster) == 0))
	{
		elog(NOTICE, "Input raster is empty or has no bands. Returning empty raster");

		rtpg_clip_arg_destroy(arg);
		PG_FREE_IF_COPY(pgraster, 0);

		rtn = rt_raster_new(0, 0);
		if (rtn == NULL)
		{
			elog(ERROR, "RASTER_clip: Could not create empty raster");
			PG_RETURN_NULL();
		}

		pgrtn = rt_raster_serialize(rtn);
		rt_raster_destroy(rtn);
		if (NULL == pgrtn)
			PG_RETURN_NULL();

		SET_VARSIZE(pgrtn, pgrtn->size);
		PG_RETURN_POINTER(pgrtn);
	}

	/* metadata */
	rt_raster_get_geotransform_matrix(arg->raster, gt);
	srid = clamp_srid(rt_raster_get_srid(arg->raster));

	if (geom_array)
	{
		array = PG_GETARG_ARRAYTYPE_P(geom_arg);
		arg->mask = rtpg_clip_array_mask(array, arg->raster, srid, gt);
		PG_FREE_IF_COPY(array, geom_arg);

		/* Validate members first, then preserve the grid when there are no samples. */
		if (rt_raster_is_empty(arg->raster) || rt_raster_get_num_bands(arg->raster) == 0)
		{
			rtpg_clip_arg_destroy(arg);
			PG_FREE_IF_COPY(pgraster, 0);
			PG_RETURN_DATUM(PG_GETARG_DATUM(0));
		}
	}
	else
	{
		gser = PG_GETARG_GSERIALIZED_P(geom_arg);
		if (srid != clamp_srid(gserialized_get_srid(gser)))
		{
			elog(NOTICE, "Geometry provided does not have the same SRID as the raster. Returning NULL");

			rtpg_clip_arg_destroy(arg);
			PG_FREE_IF_COPY(pgraster, 0);
			PG_FREE_IF_COPY(gser, 2);
			PG_RETURN_NULL();
		}

		if (!PG_ARGISNULL(4) && !PG_GETARG_BOOL(4))
			arg->extenttype = ET_FIRST;

		geom = rtpg_clip_intersection(arg->raster, gser);
		PG_FREE_IF_COPY(gser, 2);
	}

	/* A cropped scalar clip with no intersection returns an empty raster. */
	if (!geom_array && lwgeom_is_empty(geom) && arg->extenttype == ET_INTERSECTION)
	{
		elog(NOTICE, "The input raster and input geometry do not intersect. Returning empty raster");

		rtpg_clip_arg_destroy(arg);
		PG_FREE_IF_COPY(pgraster, 0);
		lwgeom_free(geom);

		rtn = rt_raster_new(0, 0);
		if (rtn == NULL)
		{
			elog(ERROR, "RASTER_clip: Could not create empty raster");
			PG_RETURN_NULL();
		}

		pgrtn = rt_raster_serialize(rtn);
		rt_raster_destroy(rtn);
		if (NULL == pgrtn)
			PG_RETURN_NULL();

		SET_VARSIZE(pgrtn, pgrtn->size);
		PG_RETURN_POINTER(pgrtn);
	}

	/* nband (1) */
	if (!geom_array && !PG_ARGISNULL(1))
	{
		uint32_t band_count = 0;

		array = PG_GETARG_ARRAYTYPE_P(1);
		etype = ARR_ELEMTYPE(array);
		get_typlenbyvalalign(etype, &typlen, &typbyval, &typalign);

		switch (etype)
		{
		case INT2OID:
		case INT4OID:
			break;
		default:
			rtpg_clip_arg_destroy(arg);
			PG_FREE_IF_COPY(pgraster, 0);
			lwgeom_free(geom);
			elog(ERROR, "RASTER_clip: Invalid data type for band indexes");
			PG_RETURN_NULL();
			break;
		}

		deconstruct_array(array, etype, typlen, typbyval, typalign, &e, &nulls, &(arg->numbands));

		arg->band = palloc(sizeof(struct rtpg_clip_band_t) * arg->numbands);
		if (arg->band == NULL)
		{
			rtpg_clip_arg_destroy(arg);
			PG_FREE_IF_COPY(pgraster, 0);
			lwgeom_free(geom);
			elog(ERROR, "RASTER_clip: Could not allocate memory for band arguments");
			PG_RETURN_NULL();
		}

		for (uint32_t i = 0; i < (uint32_t)arg->numbands; i++)
		{
			if (nulls[i])
				continue;

			switch (etype)
			{
			case INT2OID:
				arg->band[band_count].nband = DatumGetInt16(e[i]) - 1;
				break;
			case INT4OID:
				arg->band[band_count].nband = DatumGetInt32(e[i]) - 1;
				break;
			}

			band_count++;
		}

		if (band_count < (uint32_t)arg->numbands)
		{
			arg->band = repalloc(arg->band, sizeof(struct rtpg_clip_band_t) * band_count);
			if (arg->band == NULL)
			{
				rtpg_clip_arg_destroy(arg);
				PG_FREE_IF_COPY(pgraster, 0);
				lwgeom_free(geom);
				elog(ERROR, "RASTER_clip: Could not reallocate memory for band arguments");
				PG_RETURN_NULL();
			}

			arg->numbands = (int)band_count;
		}

		/* validate band */
		for (uint32_t i = 0; i < (uint32_t)arg->numbands; i++)
		{
			if (!rt_raster_has_band(arg->raster, arg->band[i].nband))
			{
				elog(NOTICE, "Band at index %d not found in raster", arg->band[i].nband + 1);
				rtpg_clip_arg_destroy(arg);
				PG_FREE_IF_COPY(pgraster, 0);
				lwgeom_free(geom);
				PG_RETURN_NULL();
			}

			arg->band[i].hasnodata = 0;
			arg->band[i].nodataval = 0;
		}
	}
	else
	{
		arg->numbands = rt_raster_get_num_bands(arg->raster);

		/* raster may have no bands */
		if (arg->numbands)
		{
			arg->band = palloc(sizeof(struct rtpg_clip_band_t) * arg->numbands);
			if (arg->band == NULL)
			{

				rtpg_clip_arg_destroy(arg);
				PG_FREE_IF_COPY(pgraster, 0);
				lwgeom_free(geom);

				elog(ERROR, "RASTER_clip: Could not allocate memory for band arguments");
				PG_RETURN_NULL();
			}

			for (uint32_t i = 0; i < (uint32_t)arg->numbands; i++)
			{
				arg->band[i].nband = (int)i;
				arg->band[i].hasnodata = 0;
				arg->band[i].nodataval = 0;
			}
		}
	}

	/* Apply scalar nodata to every band in the array overload. */
	if (geom_array)
	{
		if (!PG_ARGISNULL(2))
		{
			double nodata = PG_GETARG_FLOAT8(2);
			uint32_t band_count = (uint32_t)arg->numbands;
			for (uint32_t i = 0; i < band_count; i++)
			{
				arg->band[i].hasnodata = 1;
				arg->band[i].nodataval = nodata;
			}
		}
	}
	else if (!PG_ARGISNULL(3))
	{
		array = PG_GETARG_ARRAYTYPE_P(3);
		etype = ARR_ELEMTYPE(array);
		get_typlenbyvalalign(etype, &typlen, &typbyval, &typalign);

		switch (etype)
		{
		case FLOAT4OID:
		case FLOAT8OID:
			break;
		default:
			rtpg_clip_arg_destroy(arg);
			PG_FREE_IF_COPY(pgraster, 0);
			lwgeom_free(geom);
			elog(ERROR, "RASTER_clip: Invalid data type for NODATA values");
			PG_RETURN_NULL();
			break;
		}

		deconstruct_array(array, etype, typlen, typbyval, typalign, &e, &nulls, &k);

		/* it doesn't matter if there are more nodataval */
		/* an empty array has no element to cap j to, so skip the loop */
		for (int32_t i = 0, j = 0; k > 0 && i < arg->numbands; i++, j++)
		{
			/* cap j to the last nodataval element */
			if (j >= k)
				j = k - 1;

			if (nulls[j])
				continue;

			arg->band[i].hasnodata = 1;
			switch (etype)
			{
			case FLOAT4OID:
				arg->band[i].nodataval = DatumGetFloat4(e[j]);
				break;
			case FLOAT8OID:
				arg->band[i].nodataval = DatumGetFloat8(e[j]);
				break;
			}
		}
	}

	if (!geom_array)
	{
		arg->mask = rtpg_clip_mask(arg->raster, geom, !PG_ARGISNULL(5) && PG_GETARG_BOOL(5));
		lwgeom_free(geom);
	}

	if (arg->mask == NULL)
	{
		rtpg_clip_arg_destroy(arg);
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_clip: Could not rasterize intersection geometry");
		PG_RETURN_NULL();
	}

	if (geom_array)
	{
		/* The array mask was built on the input grid. Both offsets are zero.
		 * Recomputing them through an inverse transform can round the origin
		 * to an adjacent cell, even when the two transforms are identical. */
		rtn = rt_raster_clone(arg->raster, 0);
	}
	else if (!rt_raster_from_two_rasters(arg->raster, arg->mask, arg->extenttype, &rtn, offset))
		rtn = NULL;

	if (!rtn)
	{
		rtpg_clip_arg_destroy(arg);
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_clip: Could not compute extent of rasters");
		PG_RETURN_NULL();
	}

	width = rt_raster_get_width(rtn);
	height = rt_raster_get_height(rtn);
	mask_width = rt_raster_get_width(arg->mask);
	mask_height = rt_raster_get_height(arg->mask);
	mask_band = rt_raster_get_band(arg->mask, 0);

	for (uint32_t i = 0; i < (uint32_t)arg->numbands; i++)
	{
		input_band = rt_raster_get_band(arg->raster, arg->band[i].nband);
		if (!input_band)
		{
			rtpg_clip_arg_destroy(arg);
			PG_FREE_IF_COPY(pgraster, 0);
			elog(ERROR, "RASTER_clip: Could not get input band at index %d", arg->band[i].nband);
			PG_RETURN_NULL();
		}

		/* band metadata */
		pixtype = rt_band_get_pixtype(input_band);

		if (arg->band[i].hasnodata)
		{
			hasnodata = 1;
			nodataval = arg->band[i].nodataval;
		}
		else if (rt_band_get_hasnodata_flag(input_band))
		{
			hasnodata = 1;
			rt_band_get_nodata(input_band, &nodataval);
		}
		else
		{
			nodataval = rt_band_get_min_value(input_band);
			hasnodata = geom_array && rtpg_clip_array_nodata(input_band, mask_band, &nodataval);
		}

		if (geom_array && hasnodata)
			rt_raster_generate_nodata_band(rtn, pixtype, nodataval, (int)i);
		else
			rt_raster_generate_new_band(rtn, pixtype, nodataval, hasnodata, nodataval, (int)i);

		if (rt_band_get_isnodata_flag(input_band))
		{
			continue;
		}

		/*
		 * Output bands are packed densely in request order, regardless of
		 * the source band numbers used to populate them.
		 */
		output_band = rt_raster_get_band(rtn, (int)i);
		if (!output_band)
		{
			rtpg_clip_arg_destroy(arg);
			PG_FREE_IF_COPY(pgraster, 0);
			elog(ERROR, "RASTER_clip: Could not get output band at index %u", i);
			PG_RETURN_NULL();
		}

		if (!mask_band)
		{
			continue;
		}

		if (geom_array)
		{
			rtpg_clip_array_copy(input_band, output_band, mask_band);
			continue;
		}

		for (int y = 0; y < height; y++)
		{
			for (int x = 0; x < width; x++)
			{
				int mask_x = x - (int)offset[2];
				int mask_y = y - (int)offset[3];
				int input_x = x - (int)offset[0];
				int input_y = y - (int)offset[1];

				if (!(mask_x >= 0 && mask_x < mask_width && mask_y >= 0 && mask_y < mask_height))
				{
					continue;
				}

				if (!rt_band_get_pixel(mask_band, mask_x, mask_y, &value, &isnodata))
				{
					rtpg_clip_arg_destroy(arg);
					PG_FREE_IF_COPY(pgraster, 0);
					elog(ERROR, "RASTER_clip: Could not get pixel value");
					PG_RETURN_NULL();
				}

				if (isnodata)
				{
					continue;
				}

				if (!rt_band_get_pixel(input_band, input_x, input_y, &value, &isnodata))
				{
					rtpg_clip_arg_destroy(arg);
					PG_FREE_IF_COPY(pgraster, 0);
					elog(ERROR, "RASTER_clip: Could not get pixel value");
					PG_RETURN_NULL();
				}

				if (isnodata)
				{
					continue;
				}

				rt_band_set_pixel(output_band, x, y, value, NULL);
			}
		}
	}

	rtpg_clip_arg_destroy(arg);
	PG_FREE_IF_COPY(pgraster, 0);

	pgrtn = rt_raster_serialize(rtn);
	rt_raster_destroy(rtn);

	POSTGIS_RT_DEBUG(3, "Finished");

	if (!pgrtn)
		PG_RETURN_NULL();

	SET_VARSIZE(pgrtn, pgrtn->size);
	PG_RETURN_POINTER(pgrtn);
}

PG_FUNCTION_INFO_V1(RASTER_clip);
Datum
RASTER_clip(PG_FUNCTION_ARGS)
{ return raster_clip(fcinfo, false); }

PG_FUNCTION_INFO_V1(RASTER_clip_geom_array);
Datum
RASTER_clip_geom_array(PG_FUNCTION_ARGS)
{ return raster_clip(fcinfo, true); }

/**
 * Reclassify the specified bands of the raster
 */
PG_FUNCTION_INFO_V1(RASTER_reclass);
Datum
RASTER_reclass(PG_FUNCTION_ARGS)
{
	rt_pgraster *pgraster = NULL;
	rt_pgraster *pgrtn = NULL;
	rt_raster raster = NULL;
	rt_band band = NULL;
	rt_band newband = NULL;
	uint32_t numBands = 0;

	ArrayType *array;
	Oid etype;
	Datum *e;
	bool *nulls;
	int16 typlen;
	bool typbyval;
	char typalign;
	int n = 0;

	int i = 0;
	int j = 0;
	int k = 0;

	uint32_t a = 0;
	uint32_t b = 0;
	uint32_t c = 0;

	rt_reclassexpr *exprset = NULL;
	HeapTupleHeader tup;
	bool isnull;
	Datum tupv;
	uint32_t nband = 0;
	char *expr = NULL;
	text *exprtext = NULL;
	double val = 0;
	char *junk = NULL;
	int inc_val = 0;
	int exc_val = 0;
	char *pixeltype = NULL;
	text *pixeltypetext = NULL;
	rt_pixtype pixtype = PT_END;
	double nodataval = 0;
	bool hasnodata = FALSE;

	char **comma_set = NULL;
	uint32_t comma_n = 0;
	char **colon_set = NULL;
	uint32_t colon_n = 0;
	char **dash_set = NULL;
	uint32_t dash_n = 0;

	POSTGIS_RT_DEBUG(3, "RASTER_reclass: Starting");

	/* pgraster is null, return null */
	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();
	pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));

	/* raster */
	raster = rt_raster_deserialize(pgraster, FALSE);
	if (!raster)
	{
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_reclass: Could not deserialize raster");
		PG_RETURN_NULL();
	}
	numBands = rt_raster_get_num_bands(raster);
	POSTGIS_RT_DEBUGF(3, "RASTER_reclass: %d possible bands to be reclassified", numBands);

	/* process set of reclassarg */
	POSTGIS_RT_DEBUG(3, "RASTER_reclass: Processing Arg 1 (reclassargset)");
	array = PG_GETARG_ARRAYTYPE_P(1);
	etype = ARR_ELEMTYPE(array);
	get_typlenbyvalalign(etype, &typlen, &typbyval, &typalign);

	deconstruct_array(array, etype, typlen, typbyval, typalign, &e, &nulls, &n);

	if (!n)
	{
		elog(NOTICE, "Invalid argument for reclassargset. Returning original raster");

		pgrtn = rt_raster_serialize(raster);
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		if (!pgrtn)
			PG_RETURN_NULL();

		SET_VARSIZE(pgrtn, pgrtn->size);
		PG_RETURN_POINTER(pgrtn);
	}

	/*
		process each element of reclassarg
		each element is the index of the band to process, the set
			of reclass ranges and the output band's pixeltype
	*/
	for (i = 0; i < n; i++)
	{
		if (nulls[i])
			continue;

		/* each element is a tuple */
		tup = (HeapTupleHeader)DatumGetPointer(e[i]);
		if (NULL == tup)
		{
			elog(NOTICE, "Invalid argument for reclassargset. Returning original raster");

			pgrtn = rt_raster_serialize(raster);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			if (!pgrtn)
				PG_RETURN_NULL();

			SET_VARSIZE(pgrtn, pgrtn->size);
			PG_RETURN_POINTER(pgrtn);
		}

		/* band index (1-based) */
		tupv = GetAttributeByName(tup, "nband", &isnull);
		if (isnull)
		{
			elog(
			    NOTICE,
			    "Invalid argument for reclassargset. Missing value of nband for reclassarg of index %d . Returning original raster",
			    i);

			pgrtn = rt_raster_serialize(raster);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			if (!pgrtn)
				PG_RETURN_NULL();

			SET_VARSIZE(pgrtn, pgrtn->size);
			PG_RETURN_POINTER(pgrtn);
		}
		nband = DatumGetInt32(tupv);
		POSTGIS_RT_DEBUGF(3, "RASTER_reclass: expression for band %d", nband);

		/* valid band index? */
		if (nband < 1 || nband > numBands)
		{
			elog(
			    NOTICE,
			    "Invalid argument for reclassargset. Invalid band index (must use 1-based) for reclassarg of index %d . Returning original raster",
			    i);

			pgrtn = rt_raster_serialize(raster);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			if (!pgrtn)
				PG_RETURN_NULL();

			SET_VARSIZE(pgrtn, pgrtn->size);
			PG_RETURN_POINTER(pgrtn);
		}

		/* reclass expr */
		tupv = GetAttributeByName(tup, "reclassexpr", &isnull);
		if (isnull)
		{
			elog(
			    NOTICE,
			    "Invalid argument for reclassargset. Missing value of reclassexpr for reclassarg of index %d . Returning original raster",
			    i);

			pgrtn = rt_raster_serialize(raster);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			if (!pgrtn)
				PG_RETURN_NULL();

			SET_VARSIZE(pgrtn, pgrtn->size);
			PG_RETURN_POINTER(pgrtn);
		}
		exprtext = (text *)DatumGetPointer(tupv);
		if (NULL == exprtext)
		{
			elog(
			    NOTICE,
			    "Invalid argument for reclassargset. Missing value of reclassexpr for reclassarg of index %d . Returning original raster",
			    i);

			pgrtn = rt_raster_serialize(raster);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			if (!pgrtn)
				PG_RETURN_NULL();

			SET_VARSIZE(pgrtn, pgrtn->size);
			PG_RETURN_POINTER(pgrtn);
		}
		expr = text_to_cstring(exprtext);
		POSTGIS_RT_DEBUGF(4, "RASTER_reclass: expr (raw) %s", expr);
		expr = rtpg_removespaces(expr);
		POSTGIS_RT_DEBUGF(4, "RASTER_reclass: expr (clean) %s", expr);

		/* split string to its components */
		/* comma (,) separating rangesets */
		comma_set = rtpg_strsplit(expr, ",", &comma_n);
		pfree(expr);
		if (comma_n < 1)
		{
			elog(
			    NOTICE,
			    "Invalid argument for reclassargset. Invalid expression of reclassexpr for reclassarg of index %d . Returning original raster",
			    i);

			pgrtn = rt_raster_serialize(raster);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			if (!pgrtn)
				PG_RETURN_NULL();

			SET_VARSIZE(pgrtn, pgrtn->size);
			PG_RETURN_POINTER(pgrtn);
		}

		/* set of reclass expressions */
		POSTGIS_RT_DEBUGF(4, "RASTER_reclass: %d possible expressions", comma_n);
		exprset = palloc(comma_n * sizeof(rt_reclassexpr));

		for (a = 0, j = 0; a < comma_n; a++)
		{
			POSTGIS_RT_DEBUGF(4, "RASTER_reclass: map %s", comma_set[a]);

			/* colon (:) separating range "src" and "dst" */
			colon_set = rtpg_strsplit(comma_set[a], ":", &colon_n);
			if (colon_n != 2)
			{
				elog(
				    NOTICE,
				    "Invalid argument for reclassargset. Invalid expression of reclassexpr for reclassarg of index %d . Returning original raster",
				    i);
				for (k = 0; k < j; k++)
					pfree(exprset[k]);
				pfree(exprset);

				pgrtn = rt_raster_serialize(raster);
				rt_raster_destroy(raster);
				PG_FREE_IF_COPY(pgraster, 0);
				if (!pgrtn)
					PG_RETURN_NULL();

				SET_VARSIZE(pgrtn, pgrtn->size);
				PG_RETURN_POINTER(pgrtn);
			}

			/* allocate mem for reclass expression */
			exprset[j] = palloc(sizeof(struct rt_reclassexpr_t));

			for (b = 0; b < colon_n; b++)
			{
				POSTGIS_RT_DEBUGF(4, "RASTER_reclass: range %s", colon_set[b]);

				/* dash (-) separating "min" and "max" */
				dash_set = rtpg_strsplit(colon_set[b], "-", &dash_n);
				if (dash_n < 1 || dash_n > 3)
				{
					elog(
					    NOTICE,
					    "Invalid argument for reclassargset. Invalid expression of reclassexpr for reclassarg of index %d . Returning original raster",
					    i);
					for (k = 0; k < j; k++)
						pfree(exprset[k]);
					pfree(exprset);

					pgrtn = rt_raster_serialize(raster);
					rt_raster_destroy(raster);
					PG_FREE_IF_COPY(pgraster, 0);
					if (!pgrtn)
						PG_RETURN_NULL();

					SET_VARSIZE(pgrtn, pgrtn->size);
					PG_RETURN_POINTER(pgrtn);
				}

				for (c = 0; c < dash_n; c++)
				{
					/* need to handle: (-9999-100 -> "(", "9999", "100" */
					if (c < 1 && c + 1 < dash_n && strlen(dash_set[c]) == 1 &&
					    (strchr(dash_set[c], '(') != NULL || strchr(dash_set[c], '[') != NULL ||
					     strchr(dash_set[c], ')') != NULL || strchr(dash_set[c], ']') != NULL))
					{
						uint32_t dash_it;
						junk = palloc(sizeof(char) * (strlen(dash_set[c + 1]) + 2));
						if (NULL == junk)
						{
							for (k = 0; k <= j; k++)
								pfree(exprset[k]);
							pfree(exprset);
							rt_raster_destroy(raster);
							PG_FREE_IF_COPY(pgraster, 0);

							elog(ERROR, "RASTER_reclass: Could not allocate memory");
							PG_RETURN_NULL();
						}

						sprintf(junk, "%s%s", dash_set[c], dash_set[c + 1]);
						c++;
						dash_set[c] = repalloc(dash_set[c], sizeof(char) * (strlen(junk) + 1));
						strcpy(dash_set[c], junk);
						pfree(junk);

						/* rebuild dash_set */
						for (dash_it = 1; dash_it < dash_n; dash_it++)
						{
							dash_set[dash_it - 1] =
							    repalloc(dash_set[dash_it - 1],
								     (strlen(dash_set[dash_it]) + 1) * sizeof(char));
							strcpy(dash_set[dash_it - 1], dash_set[dash_it]);
						}
						dash_n--;
						c--;
						pfree(dash_set[dash_n]);
						dash_set = repalloc(dash_set, sizeof(char *) * dash_n);
					}

					/* there shouldn't be more than two in dash_n */
					if (c < 1 && dash_n > 2)
					{
						elog(
						    NOTICE,
						    "Invalid argument for reclassargset. Invalid expression of reclassexpr for reclassarg of index %d . Returning original raster",
						    i);
						for (k = 0; k < j; k++)
							pfree(exprset[k]);
						pfree(exprset);

						pgrtn = rt_raster_serialize(raster);
						rt_raster_destroy(raster);
						PG_FREE_IF_COPY(pgraster, 0);
						if (!pgrtn)
							PG_RETURN_NULL();

						SET_VARSIZE(pgrtn, pgrtn->size);
						PG_RETURN_POINTER(pgrtn);
					}

					/* check interval flags */
					exc_val = 0;
					inc_val = 1;
					/* range */
					if (dash_n != 1)
					{
						/* min */
						if (c < 1)
						{
							if (strchr(dash_set[c], ')') != NULL ||
							    strchr(dash_set[c], ']') != NULL)
							{
								exc_val = 1;
								inc_val = 1;
							}
							else if (strchr(dash_set[c], '(') != NULL)
							{
								inc_val = 0;
							}
							else
							{
								inc_val = 1;
							}
						}
						/* max */
						else
						{
							if (strrchr(dash_set[c], '(') != NULL ||
							    strrchr(dash_set[c], '[') != NULL)
							{
								exc_val = 1;
								inc_val = 0;
							}
							else if (strrchr(dash_set[c], ']') != NULL)
							{
								inc_val = 1;
							}
							else
							{
								inc_val = 0;
							}
						}
					}
					POSTGIS_RT_DEBUGF(4, "RASTER_reclass: exc_val %d inc_val %d", exc_val, inc_val);

					/* remove interval flags */
					dash_set[c] = rtpg_chartrim(dash_set[c], "()[]");
					POSTGIS_RT_DEBUGF(4, "RASTER_reclass: min/max (char) %s", dash_set[c]);

					/* value from string to double */
					errno = 0;
					val = strtod(dash_set[c], &junk);
					if (errno != 0 || dash_set[c] == junk)
					{
						elog(
						    NOTICE,
						    "Invalid argument for reclassargset. Invalid expression of reclassexpr for reclassarg of index %d . Returning original raster",
						    i);
						for (k = 0; k < j; k++)
							pfree(exprset[k]);
						pfree(exprset);

						pgrtn = rt_raster_serialize(raster);
						rt_raster_destroy(raster);
						PG_FREE_IF_COPY(pgraster, 0);
						if (!pgrtn)
							PG_RETURN_NULL();

						SET_VARSIZE(pgrtn, pgrtn->size);
						PG_RETURN_POINTER(pgrtn);
					}
					POSTGIS_RT_DEBUGF(4, "RASTER_reclass: min/max (double) %f", val);

					/* strsplit removes dash (a.k.a. negative sign), compare now to restore */
					if (c < 1)
						junk = strstr(colon_set[b], dash_set[c]);
					else
						junk = rtpg_strrstr(colon_set[b], dash_set[c]);
					POSTGIS_RT_DEBUGF(4,
							  "(colon_set[%d], dash_set[%d], junk) = (%s, %s, %s)",
							  b,
							  c,
							  colon_set[b],
							  dash_set[c],
							  junk);
					/* not beginning of string */
					if (junk != colon_set[b])
					{
						/* prior is a dash */
						if (*(junk - 1) == '-')
						{
							/* prior is beginning of string or prior - 1 char is dash,
							 * negative number */
							if (((junk - 1) == colon_set[b]) || (*(junk - 2) == '-') ||
							    (*(junk - 2) == '[') || (*(junk - 2) == '('))
							{
								val *= -1.;
							}
						}
					}
					POSTGIS_RT_DEBUGF(4, "RASTER_reclass: min/max (double) %f", val);

					/* src */
					if (b < 1)
					{
						/* singular value */
						if (dash_n == 1)
						{
							exprset[j]->src.exc_min = exprset[j]->src.exc_max = exc_val;
							exprset[j]->src.inc_min = exprset[j]->src.inc_max = inc_val;
							exprset[j]->src.min = exprset[j]->src.max = val;
						}
						/* min */
						else if (c < 1)
						{
							exprset[j]->src.exc_min = exc_val;
							exprset[j]->src.inc_min = inc_val;
							exprset[j]->src.min = val;
						}
						/* max */
						else
						{
							exprset[j]->src.exc_max = exc_val;
							exprset[j]->src.inc_max = inc_val;
							exprset[j]->src.max = val;
						}
					}
					/* dst */
					else
					{
						/* singular value */
						if (dash_n == 1)
							exprset[j]->dst.min = exprset[j]->dst.max = val;
						/* min */
						else if (c < 1)
							exprset[j]->dst.min = val;
						/* max */
						else
							exprset[j]->dst.max = val;
					}
				}
				pfree(dash_set);
			}
			pfree(colon_set);

			POSTGIS_RT_DEBUGF(3,
					  "RASTER_reclass: or: %f - %f nr: %f - %f",
					  exprset[j]->src.min,
					  exprset[j]->src.max,
					  exprset[j]->dst.min,
					  exprset[j]->dst.max);
			j++;
		}
		pfree(comma_set);

		/* pixel type */
		tupv = GetAttributeByName(tup, "pixeltype", &isnull);
		if (isnull)
		{
			elog(
			    NOTICE,
			    "Invalid argument for reclassargset. Missing value of pixeltype for reclassarg of index %d . Returning original raster",
			    i);

			pgrtn = rt_raster_serialize(raster);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			if (!pgrtn)
				PG_RETURN_NULL();

			SET_VARSIZE(pgrtn, pgrtn->size);
			PG_RETURN_POINTER(pgrtn);
		}
		pixeltypetext = (text *)DatumGetPointer(tupv);
		if (NULL == pixeltypetext)
		{
			elog(
			    NOTICE,
			    "Invalid argument for reclassargset. Missing value of pixeltype for reclassarg of index %d . Returning original raster",
			    i);

			pgrtn = rt_raster_serialize(raster);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			if (!pgrtn)
				PG_RETURN_NULL();

			SET_VARSIZE(pgrtn, pgrtn->size);
			PG_RETURN_POINTER(pgrtn);
		}
		pixeltype = text_to_cstring(pixeltypetext);
		POSTGIS_RT_DEBUGF(3, "RASTER_reclass: pixeltype %s", pixeltype);
		pixtype = rt_pixtype_index_from_name(pixeltype);

		/* nodata */
		tupv = GetAttributeByName(tup, "nodataval", &isnull);
		if (isnull)
		{
			nodataval = 0;
			hasnodata = FALSE;
		}
		else
		{
			nodataval = DatumGetFloat8(tupv);
			hasnodata = TRUE;
		}
		POSTGIS_RT_DEBUGF(3, "RASTER_reclass: nodataval %f", nodataval);
		POSTGIS_RT_DEBUGF(3, "RASTER_reclass: hasnodata %d", hasnodata);

		/* do reclass */
		band = rt_raster_get_band(raster, nband - 1);
		if (!band)
		{
			elog(NOTICE, "Could not find raster band of index %d. Returning original raster", nband);
			for (k = 0; k < j; k++)
				pfree(exprset[k]);
			pfree(exprset);

			pgrtn = rt_raster_serialize(raster);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			if (!pgrtn)
				PG_RETURN_NULL();

			SET_VARSIZE(pgrtn, pgrtn->size);
			PG_RETURN_POINTER(pgrtn);
		}
		newband = rt_band_reclass(band, pixtype, hasnodata, nodataval, exprset, j);
		if (!newband)
		{
			for (k = 0; k < j; k++)
				pfree(exprset[k]);
			pfree(exprset);

			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);

			elog(ERROR, "RASTER_reclass: Could not reclassify raster band of index %d", nband);
			PG_RETURN_NULL();
		}

		/* replace old band with new band */
		if (rt_raster_replace_band(raster, newband, nband - 1) == NULL)
		{
			for (k = 0; k < j; k++)
				pfree(exprset[k]);
			pfree(exprset);

			rt_band_destroy(newband);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);

			elog(ERROR,
			     "RASTER_reclass: Could not replace raster band of index %d with reclassified band",
			     nband);
			PG_RETURN_NULL();
		}

		/* old band is in the variable band */
		rt_band_destroy(band);

		/* free exprset */
		for (k = 0; k < j; k++)
			pfree(exprset[k]);
		pfree(exprset);
	}

	pgrtn = rt_raster_serialize(raster);
	rt_raster_destroy(raster);
	PG_FREE_IF_COPY(pgraster, 0);
	if (!pgrtn)
		PG_RETURN_NULL();

	POSTGIS_RT_DEBUG(3, "RASTER_reclass: Finished");

	SET_VARSIZE(pgrtn, pgrtn->size);
	PG_RETURN_POINTER(pgrtn);
}

/**
 * ST_ReclassExact(rast raster,
 *    inputvalues float8[],
 *    outputvalues float8[],
 *    bandnumber integer DEFAULT 1,
 *    outputpixeltype text DEFAULT '32BF',
 *    nodatavalue float8 DEFAULT NULL
 * 	) RETURNS raster
 */
PG_FUNCTION_INFO_V1(RASTER_reclass_exact);
Datum
RASTER_reclass_exact(PG_FUNCTION_ARGS)
{
	rt_pgraster *pgraster = NULL;
	rt_pgraster *pgrtn = NULL;
	rt_raster raster = NULL;
	rt_band band = NULL;
	rt_band newband = NULL;
	uint32_t bandnum = 0, numbands = 0;
	ArrayType *arraysrc, *arraydst;
	bool hasnodata = false;
	double nodataval = 0.0;
	text *pixeltype = NULL;
	uint32_t szsrc, szdst;
	ArrayIterator itersrc, iterdst;
	Datum dsrc, ddst;
	bool nullsrc, nulldst;
	rt_reclassmap reclassmap;
	rt_pixtype pixtypsrc, pixtypdst;

	/* Check null on all arguments since function is not strict */
	if (PG_ARGISNULL(0) || PG_ARGISNULL(1) || PG_ARGISNULL(2) || PG_ARGISNULL(3) || PG_ARGISNULL(4))
		PG_RETURN_NULL();

	/* Read SQL arguments */
	pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));
	arraysrc = PG_GETARG_ARRAYTYPE_P(1);
	arraydst = PG_GETARG_ARRAYTYPE_P(2);
	bandnum = PG_GETARG_INT32(3); /* One-based band number */
	pixeltype = PG_GETARG_TEXT_P(4);
	if (!PG_ARGISNULL(5))
	{
		hasnodata = true;
		nodataval = PG_GETARG_FLOAT8(5);
	}

	/* Check arrays have same size */
	szsrc = ArrayGetNItems(ARR_NDIM(arraysrc), ARR_DIMS(arraysrc));
	szdst = ArrayGetNItems(ARR_NDIM(arraydst), ARR_DIMS(arraydst));
	if (szsrc != szdst)
		elog(ERROR, "array lengths must be the same");

	/* Read the raster */
	raster = rt_raster_deserialize(pgraster, FALSE);
	if (!raster)
	{
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "%s: Could not deserialize raster", __func__);
	}

	/* Check that this raster has bands we can work with */
	numbands = rt_raster_get_num_bands(raster);
	if (numbands < 1)
		elog(ERROR, "Raster has no bands");
	if (bandnum < 1 || bandnum > numbands)
		elog(ERROR,
		     "Invalid band index %d, input raster has %d bands. Band indexes are one-based.",
		     bandnum,
		     numbands);

	/* Read the band */
	band = rt_raster_get_band(raster, bandnum - 1);
	if (!band)
		elog(ERROR, "Could not find raster band of index %d", bandnum);

	/* Get array element types */
	pixtypsrc = rt_band_get_pixtype(band);
	pixtypdst = rt_pixtype_index_from_name(text_to_cstring(pixeltype));

	if (pixtypdst == PT_END)
		elog(ERROR, "Unknown output pixel type '%s'", text_to_cstring(pixeltype));

	/* Error out on unreadable pixeltype */
	if (pixtypsrc == PT_END)
		elog(ERROR, "Unsupported pixtype");

	/* Create the rt_reclassmap */
	reclassmap = palloc(sizeof(struct rt_reclassmap_t));
	reclassmap->count = 0;
	reclassmap->srctype = pixtypsrc;
	reclassmap->dsttype = pixtypdst;
	reclassmap->pairs = palloc(sizeof(struct rt_classpair_t) * szdst);

	if (!hasnodata)
		nodataval = rt_pixtype_get_min_value(pixtypdst);

	/* Build up rt_reclassmap.pairs from arrays */
	itersrc = array_create_iterator(arraysrc, 0, NULL);
	iterdst = array_create_iterator(arraydst, 0, NULL);
	while (array_iterate(itersrc, &dsrc, &nullsrc) && array_iterate(iterdst, &ddst, &nulldst))
	{
		double valsrc = nullsrc ? nodataval : (double)DatumGetFloat8(dsrc);
		double valdst = nulldst ? nodataval : (double)DatumGetFloat8(ddst);
		Assert(szdst > reclassmap->count);
		reclassmap->pairs[reclassmap->count].src = valsrc;
		reclassmap->pairs[reclassmap->count].dst = valdst;
		reclassmap->count++;
	}
	array_free_iterator(itersrc);
	array_free_iterator(iterdst);

	/* Carry out reclassification */
	newband = rt_band_reclass_exact(band, reclassmap, hasnodata, nodataval);
	/* Clean up finished map */
	pfree(reclassmap->pairs);
	pfree(reclassmap);
	if (!newband)
		elog(ERROR, "Band reclassification failed");

	/* replace old band with new band */
	band = rt_raster_replace_band(raster, newband, bandnum - 1);
	if (band == NULL)
	{
		rt_band_destroy(newband);
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "Could not replace raster band of index %d with reclassified band", bandnum);
	}
	rt_band_destroy(band);

	pgrtn = rt_raster_serialize(raster);
	rt_raster_destroy(raster);
	PG_FREE_IF_COPY(pgraster, 0);
	if (!pgrtn)
		PG_RETURN_NULL();

	SET_VARSIZE(pgrtn, pgrtn->size);
	PG_RETURN_POINTER(pgrtn);
}

PG_FUNCTION_INFO_V1(RASTER_reclass_grayscale);
Datum
RASTER_reclass_grayscale(PG_FUNCTION_ARGS)
{
	rt_pgraster *input = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));
	int nband = PG_GETARG_INT32(1);
	rt_raster raster = rt_raster_deserialize(input, FALSE);
	rt_band band;
	rt_band converted;
	rt_pgraster *result;

	if (!raster)
		elog(ERROR, "%s: Could not deserialize raster", __func__);

	if (nband < 1 || nband > rt_raster_get_num_bands(raster))
		elog(ERROR, "%s: Invalid band index %d", __func__, nband);

	band = rt_raster_get_band(raster, nband - 1);
	converted = rt_band_reclass_grayscale(band);
	if (!converted)
		elog(ERROR, "%s: Could not reclassify band %d", __func__, nband);

	band = rt_raster_replace_band(raster, converted, nband - 1);
	if (!band)
		elog(ERROR, "%s: Could not replace band %d", __func__, nband);
	rt_band_destroy(band);

	result = rt_raster_serialize(raster);
	rt_raster_destroy_with_bands(raster);
	PG_FREE_IF_COPY(input, 0);
	if (!result)
		PG_RETURN_NULL();

	SET_VARSIZE(result, result->size);
	PG_RETURN_POINTER(result);
}

/* ---------------------------------------------------------------- */
/* apply colormap to specified band of a raster                     */
/* ---------------------------------------------------------------- */

typedef struct rtpg_colormap_arg_t *rtpg_colormap_arg;
struct rtpg_colormap_arg_t {
	rt_raster raster;
	int nband; /* 1-based */
	rt_band band;
	rt_bandstats bandstats;

	rt_colormap colormap;
	int nodataentry;

	char **entry;
	uint32_t nentry;
	char **element;
	uint32_t nelement;
};

static rtpg_colormap_arg
rtpg_colormap_arg_init(void)
{
	rtpg_colormap_arg arg = NULL;

	arg = palloc(sizeof(struct rtpg_colormap_arg_t));
	if (arg == NULL)
	{
		elog(ERROR, "rtpg_colormap_arg: Could not allocate memory for function arguments");
		return NULL;
	}

	arg->raster = NULL;
	arg->nband = 1;
	arg->band = NULL;
	arg->bandstats = NULL;

	arg->colormap = palloc(sizeof(struct rt_colormap_t));
	if (arg->colormap == NULL)
	{
		elog(ERROR, "rtpg_colormap_arg: Could not allocate memory for function arguments");
		return NULL;
	}
	arg->colormap->nentry = 0;
	arg->colormap->entry = NULL;
	arg->colormap->ncolor = 4; /* assume RGBA */
	arg->colormap->method = CM_INTERPOLATE;
	arg->nodataentry = -1;

	arg->entry = NULL;
	arg->nentry = 0;
	arg->element = NULL;
	arg->nelement = 0;

	return arg;
}

static void
rtpg_colormap_arg_destroy(rtpg_colormap_arg arg)
{
	uint32_t i = 0;
	if (arg->raster != NULL)
		rt_raster_destroy(arg->raster);

	if (arg->bandstats != NULL)
		pfree(arg->bandstats);

	if (arg->colormap != NULL)
	{
		if (arg->colormap->entry != NULL)
			pfree(arg->colormap->entry);
		pfree(arg->colormap);
	}

	if (arg->nentry)
	{
		for (i = 0; i < arg->nentry; i++)
		{
			if (arg->entry[i] != NULL)
				pfree(arg->entry[i]);
		}
		pfree(arg->entry);
	}

	if (arg->nelement)
	{
		for (i = 0; i < arg->nelement; i++)
			pfree(arg->element[i]);
		pfree(arg->element);
	}

	pfree(arg);
	arg = NULL;
}

PG_FUNCTION_INFO_V1(RASTER_colorMap);
Datum
RASTER_colorMap(PG_FUNCTION_ARGS)
{
	rt_pgraster *pgraster = NULL;
	rtpg_colormap_arg arg = NULL;
	char *junk = NULL;
	rt_raster raster = NULL;

	POSTGIS_RT_DEBUG(3, "RASTER_colorMap: Starting");

	/* pgraster is NULL, return NULL */
	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	/* init arg */
	arg = rtpg_colormap_arg_init();
	if (arg == NULL)
	{
		elog(ERROR, "RASTER_colorMap: Could not initialize argument structure");
		PG_RETURN_NULL();
	}

	/* raster (0) */
	pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));

	/* raster object */
	arg->raster = rt_raster_deserialize(pgraster, FALSE);
	if (!arg->raster)
	{
		rtpg_colormap_arg_destroy(arg);
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_colorMap: Could not deserialize raster");
		PG_RETURN_NULL();
	}

	/* nband (1) */
	if (!PG_ARGISNULL(1))
		arg->nband = PG_GETARG_INT32(1);
	POSTGIS_RT_DEBUGF(4, "nband = %d", arg->nband);

	/* check that band works */
	if (!rt_raster_has_band(arg->raster, arg->nband - 1))
	{
		elog(NOTICE, "Raster does not have band at index %d. Returning empty raster", arg->nband);

		raster = rt_raster_clone(arg->raster, 0);
		if (raster == NULL)
		{
			rtpg_colormap_arg_destroy(arg);
			PG_FREE_IF_COPY(pgraster, 0);
			elog(ERROR, "RASTER_colorMap: Could not create empty raster");
			PG_RETURN_NULL();
		}

		rtpg_colormap_arg_destroy(arg);
		PG_FREE_IF_COPY(pgraster, 0);

		pgraster = rt_raster_serialize(raster);
		rt_raster_destroy(raster);
		if (pgraster == NULL)
			PG_RETURN_NULL();

		SET_VARSIZE(pgraster, ((rt_pgraster *)pgraster)->size);
		PG_RETURN_POINTER(pgraster);
	}

	/* get band */
	arg->band = rt_raster_get_band(arg->raster, arg->nband - 1);
	if (arg->band == NULL)
	{
		int nband = arg->nband;
		rtpg_colormap_arg_destroy(arg);
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_colorMap: Could not get band at index %d", nband);
		PG_RETURN_NULL();
	}

	/* method (3) */
	if (!PG_ARGISNULL(3))
	{
		char *method = NULL;
		char *tmp = text_to_cstring(PG_GETARG_TEXT_P(3));
		POSTGIS_RT_DEBUGF(4, "raw method = %s", tmp);

		method = rtpg_trim(tmp);
		pfree(tmp);
		method = rtpg_strtoupper(method);

		if (strcmp(method, "INTERPOLATE") == 0)
			arg->colormap->method = CM_INTERPOLATE;
		else if (strcmp(method, "EXACT") == 0)
			arg->colormap->method = CM_EXACT;
		else if (strcmp(method, "NEAREST") == 0)
			arg->colormap->method = CM_NEAREST;
		else
		{
			elog(NOTICE, "Unknown value provided for method. Defaulting to INTERPOLATE");
			arg->colormap->method = CM_INTERPOLATE;
		}
	}
	/* default to INTERPOLATE */
	else
		arg->colormap->method = CM_INTERPOLATE;
	POSTGIS_RT_DEBUGF(4, "method = %d", arg->colormap->method);

	/* colormap (2) */
	if (PG_ARGISNULL(2))
	{
		rtpg_colormap_arg_destroy(arg);
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_colorMap: Value must be provided for colormap");
		PG_RETURN_NULL();
	}
	else
	{
		char *tmp = NULL;
		char *colormap = text_to_cstring(PG_GETARG_TEXT_P(2));
		char *_entry;
		char *_element;
		uint32_t i = 0;
		uint32_t j = 0;

		POSTGIS_RT_DEBUGF(4, "colormap = %s", colormap);

		/* empty string */
		if (!strlen(colormap))
		{
			rtpg_colormap_arg_destroy(arg);
			PG_FREE_IF_COPY(pgraster, 0);
			elog(ERROR, "RASTER_colorMap: Value must be provided for colormap");
			PG_RETURN_NULL();
		}

		arg->entry = rtpg_strsplit(colormap, "\n", &(arg->nentry));
		pfree(colormap);
		if (arg->nentry < 1)
		{
			rtpg_colormap_arg_destroy(arg);
			PG_FREE_IF_COPY(pgraster, 0);
			elog(ERROR, "RASTER_colorMap: Could not process the value provided for colormap");
			PG_RETURN_NULL();
		}

		/* allocate the max # of colormap entries */
		arg->colormap->entry = palloc(sizeof(struct rt_colormap_entry_t) * arg->nentry);
		if (arg->colormap->entry == NULL)
		{
			rtpg_colormap_arg_destroy(arg);
			PG_FREE_IF_COPY(pgraster, 0);
			elog(ERROR, "RASTER_colorMap: Could not allocate memory for colormap entries");
			PG_RETURN_NULL();
		}
		memset(arg->colormap->entry, 0, sizeof(struct rt_colormap_entry_t) * arg->nentry);

		/* each entry */
		for (i = 0; i < arg->nentry; i++)
		{
			/* substitute space for other delimiters */
			tmp = rtpg_strreplace(arg->entry[i], ":", " ", NULL);
			_entry = rtpg_strreplace(tmp, ",", " ", NULL);
			pfree(tmp);
			tmp = rtpg_strreplace(_entry, "\t", " ", NULL);
			pfree(_entry);
			_entry = rtpg_trim(tmp);
			pfree(tmp);

			POSTGIS_RT_DEBUGF(4, "Processing entry[%d] = %s", i, arg->entry[i]);
			POSTGIS_RT_DEBUGF(4, "Cleaned entry[%d] = %s", i, _entry);

			/* empty entry, continue */
			if (!strlen(_entry))
			{
				POSTGIS_RT_DEBUGF(3, "Skipping empty entry[%d]", i);
				pfree(_entry);
				continue;
			}

			arg->element = rtpg_strsplit(_entry, " ", &(arg->nelement));
			pfree(_entry);
			if (arg->nelement < 2)
			{
				rtpg_colormap_arg_destroy(arg);
				PG_FREE_IF_COPY(pgraster, 0);
				elog(ERROR, "RASTER_colorMap: Could not process colormap entry %d", i + 1);
				PG_RETURN_NULL();
			}
			else if (arg->nelement > 5)
			{
				elog(NOTICE,
				     "More than five elements in colormap entry %d. Using at most five elements",
				     i + 1);
				arg->nelement = 5;
			}

			/* smallest # of colors */
			if (((int)arg->nelement - 1) < arg->colormap->ncolor)
				arg->colormap->ncolor = arg->nelement - 1;

			/* each element of entry */
			for (j = 0; j < arg->nelement; j++)
			{

				_element = rtpg_trim(arg->element[j]);
				_element = rtpg_strtoupper(_element);
				POSTGIS_RT_DEBUGF(4, "Processing entry[%d][%d] = %s", i, j, arg->element[j]);
				POSTGIS_RT_DEBUGF(4, "Cleaned entry[%d][%d] = %s", i, j, _element);

				/* first element is ALWAYS a band value, percentage OR "nv" string */
				if (j == 0)
				{
					char *percent = NULL;

					/* NODATA */
					if (strcmp(_element, "NV") == 0 || strcmp(_element, "NULL") == 0 ||
					    strcmp(_element, "NODATA") == 0)
					{
						POSTGIS_RT_DEBUG(4, "Processing NODATA string");

						if (arg->nodataentry > -1)
						{
							elog(
							    NOTICE,
							    "More than one NODATA entry found. Using only the first one");
						}
						else
						{
							arg->colormap->entry[arg->colormap->nentry].isnodata = true;
							/* no need to set value as value comes from band's NODATA */
							arg->colormap->entry[arg->colormap->nentry].value = 0;
						}
					}
					/* percent value */
					else if ((percent = strchr(_element, '%')) != NULL)
					{
						double value;
						POSTGIS_RT_DEBUG(4, "Processing percent string");

						/* get the band stats */
						if (arg->bandstats == NULL)
						{
							POSTGIS_RT_DEBUG(4, "Getting band stats");

							arg->bandstats = rt_band_get_summary_stats(
							    arg->band, 1, 1, 0, NULL, NULL, NULL);
							if (arg->bandstats == NULL)
							{
								pfree(_element);
								rtpg_colormap_arg_destroy(arg);
								PG_FREE_IF_COPY(pgraster, 0);
								elog(
								    ERROR,
								    "RASTER_colorMap: Could not get band's summary stats to process percentages");
								PG_RETURN_NULL();
							}
						}

						/* get the string before the percent char */
						tmp = palloc(sizeof(char) * (percent - _element + 1));
						if (tmp == NULL)
						{
							pfree(_element);
							rtpg_colormap_arg_destroy(arg);
							PG_FREE_IF_COPY(pgraster, 0);
							elog(
							    ERROR,
							    "RASTER_colorMap: Could not allocate memory for value of percentage");
							PG_RETURN_NULL();
						}

						memcpy(tmp, _element, percent - _element);
						tmp[percent - _element] = '\0';
						POSTGIS_RT_DEBUGF(4, "Percent value = %s", tmp);

						/* get percentage value */
						errno = 0;
						value = strtod(tmp, NULL);
						pfree(tmp);
						if (errno != 0 || _element == junk)
						{
							pfree(_element);
							rtpg_colormap_arg_destroy(arg);
							PG_FREE_IF_COPY(pgraster, 0);
							elog(
							    ERROR,
							    "RASTER_colorMap: Could not process percent string to value");
							PG_RETURN_NULL();
						}

						/* check percentage */
						if (value < 0.)
						{
							elog(
							    NOTICE,
							    "Percentage values cannot be less than zero. Defaulting to zero");
							value = 0.;
						}
						else if (value > 100.)
						{
							elog(
							    NOTICE,
							    "Percentage values cannot be greater than 100. Defaulting to 100");
							value = 100.;
						}

						/* get the true pixel value */
						/* TODO: should the percentage be quantile based? */
						arg->colormap->entry[arg->colormap->nentry].value =
						    ((value / 100.) * (arg->bandstats->max - arg->bandstats->min)) +
						    arg->bandstats->min;
					}
					/* straight value */
					else
					{
						errno = 0;
						arg->colormap->entry[arg->colormap->nentry].value =
						    strtod(_element, &junk);
						if (errno != 0 || _element == junk)
						{
							pfree(_element);
							rtpg_colormap_arg_destroy(arg);
							PG_FREE_IF_COPY(pgraster, 0);
							elog(ERROR,
							     "RASTER_colorMap: Could not process string to value");
							PG_RETURN_NULL();
						}
					}
				}
				/* RGB values (0 - 255) */
				else
				{
					int value = 0;

					errno = 0;
					value = (int)strtod(_element, &junk);
					if (errno != 0 || _element == junk)
					{
						pfree(_element);
						rtpg_colormap_arg_destroy(arg);
						PG_FREE_IF_COPY(pgraster, 0);
						elog(ERROR, "RASTER_colorMap: Could not process string to value");
						PG_RETURN_NULL();
					}

					if (value > 255)
					{
						elog(NOTICE,
						     "RGBA value cannot be greater than 255. Defaulting to 255");
						value = 255;
					}
					else if (value < 0)
					{
						elog(NOTICE, "RGBA value cannot be less than zero. Defaulting to zero");
						value = 0;
					}
					arg->colormap->entry[arg->colormap->nentry].color[j - 1] = value;
				}

				pfree(_element);
			}

			POSTGIS_RT_DEBUGF(
			    4,
			    "colormap->entry[%d] (isnodata, value, R, G, B, A) = (%d, %f, %d, %d, %d, %d)",
			    arg->colormap->nentry,
			    arg->colormap->entry[arg->colormap->nentry].isnodata,
			    arg->colormap->entry[arg->colormap->nentry].value,
			    arg->colormap->entry[arg->colormap->nentry].color[0],
			    arg->colormap->entry[arg->colormap->nentry].color[1],
			    arg->colormap->entry[arg->colormap->nentry].color[2],
			    arg->colormap->entry[arg->colormap->nentry].color[3]);

			arg->colormap->nentry++;
		}

		POSTGIS_RT_DEBUGF(4, "colormap->nentry = %d", arg->colormap->nentry);
		POSTGIS_RT_DEBUGF(4, "colormap->ncolor = %d", arg->colormap->ncolor);
	}

	/* call colormap */
	raster = rt_raster_colormap(arg->raster, arg->nband - 1, arg->colormap);
	if (raster == NULL)
	{
		rtpg_colormap_arg_destroy(arg);
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_colorMap: Could not create new raster with applied colormap");
		PG_RETURN_NULL();
	}

	rtpg_colormap_arg_destroy(arg);
	PG_FREE_IF_COPY(pgraster, 0);
	pgraster = rt_raster_serialize(raster);
	rt_raster_destroy(raster);

	POSTGIS_RT_DEBUG(3, "RASTER_colorMap: Done");

	if (pgraster == NULL)
		PG_RETURN_NULL();

	SET_VARSIZE(pgraster, ((rt_pgraster *)pgraster)->size);
	PG_RETURN_POINTER(pgraster);
}

PG_FUNCTION_INFO_V1(RASTER_mapAlgebraExpr);
Datum
RASTER_mapAlgebraExpr(PG_FUNCTION_ARGS)
{
	rt_pgraster *pgraster = NULL;
	rt_pgraster *pgrtn = NULL;
	rt_raster raster = NULL;
	rt_raster newrast = NULL;
	rt_band band = NULL;
	rt_band newband = NULL;
	int x, y, nband, width, height;
	double r;
	double newnodatavalue = 0.0;
	double newinitialvalue = 0.0;
	double newval = 0.0;
	char *newexpr = NULL;
	char *initexpr = NULL;
	char *expression = NULL;
	rt_pixtype newpixeltype;
	int skipcomputation = 0;
	int len = 0;
	const int argkwcount = 3;
	enum KEYWORDS
	{
		kVAL = 0,
		kX = 1,
		kY = 2
	};
	char *argkw[] = {"[rast]", "[rast.x]", "[rast.y]"};
	Oid argkwtypes[] = {FLOAT8OID, INT4OID, INT4OID};
	int argcount = 0;
	Oid argtype[] = {FLOAT8OID, INT4OID, INT4OID};
	uint8_t argpos[3] = {0};
	char place[12];
	int idx = 0;
	int ret = -1;
	TupleDesc tupdesc;
	SPITupleTable *tuptable = NULL;
	HeapTuple tuple;
	SPIPlanPtr spi_plan = NULL;
	rtpg_expr_fast_plan fast = {0};
	ExprContext *econtext = NULL;
	char *strFromText = NULL;
	Datum *values = NULL;
	char *nulls = NULL;
	bool isnull = FALSE;
	int i = 0;
	int j = 0;

	POSTGIS_RT_DEBUG(2, "RASTER_mapAlgebraExpr: Starting...");

	/* Check raster */
	if (PG_ARGISNULL(0))
	{
		elog(NOTICE, "Raster is NULL. Returning NULL");
		PG_RETURN_NULL();
	}

	/* Deserialize raster */
	pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));
	raster = rt_raster_deserialize(pgraster, FALSE);
	if (NULL == raster)
	{
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_mapAlgebraExpr: Could not deserialize raster");
		PG_RETURN_NULL();
	}

	POSTGIS_RT_DEBUG(3, "RASTER_mapAlgebraExpr: Getting arguments...");

	if (PG_ARGISNULL(1))
		nband = 1;
	else
		nband = PG_GETARG_INT32(1);

	if (nband < 1)
		nband = 1;

	POSTGIS_RT_DEBUG(3, "RASTER_mapAlgebraExpr: Creating new empty raster...");

	/**
	 * Create a new empty raster with having the same georeference as the
	 * provided raster
	 **/
	width = rt_raster_get_width(raster);
	height = rt_raster_get_height(raster);

	newrast = rt_raster_new(width, height);

	if (NULL == newrast)
	{
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_mapAlgebraExpr: Could not create a new raster");
		PG_RETURN_NULL();
	}

	rt_raster_set_scale(newrast, rt_raster_get_x_scale(raster), rt_raster_get_y_scale(raster));

	rt_raster_set_offsets(newrast, rt_raster_get_x_offset(raster), rt_raster_get_y_offset(raster));

	rt_raster_set_skews(newrast, rt_raster_get_x_skew(raster), rt_raster_get_y_skew(raster));

	rt_raster_set_srid(newrast, rt_raster_get_srid(raster));

	/**
	 * If this new raster is empty (width = 0 OR height = 0) then there is
	 * nothing to compute and we return it right now
	 **/
	if (rt_raster_is_empty(newrast))
	{
		elog(NOTICE, "Raster is empty. Returning an empty raster");
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);

		pgrtn = rt_raster_serialize(newrast);
		rt_raster_destroy(newrast);
		if (NULL == pgrtn)
		{

			elog(ERROR, "RASTER_mapAlgebraExpr: Could not serialize raster");
			PG_RETURN_NULL();
		}

		SET_VARSIZE(pgrtn, pgrtn->size);
		PG_RETURN_POINTER(pgrtn);
	}

	POSTGIS_RT_DEBUGF(3, "RASTER_mapAlgebraExpr: Getting raster band %d...", nband);

	/**
	 * Check if the raster has the required band. Otherwise, return a raster
	 * without band
	 **/
	if (!rt_raster_has_band(raster, nband - 1))
	{
		elog(NOTICE,
		     "Raster does not have the required band. Returning a raster "
		     "without a band");
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);

		pgrtn = rt_raster_serialize(newrast);
		rt_raster_destroy(newrast);
		if (NULL == pgrtn)
		{
			elog(ERROR, "RASTER_mapAlgebraExpr: Could not serialize raster");
			PG_RETURN_NULL();
		}

		SET_VARSIZE(pgrtn, pgrtn->size);
		PG_RETURN_POINTER(pgrtn);
	}

	/* Get the raster band */
	band = rt_raster_get_band(raster, nband - 1);
	if (NULL == band)
	{
		elog(NOTICE,
		     "Could not get the required band. Returning a raster "
		     "without a band");
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);

		pgrtn = rt_raster_serialize(newrast);
		rt_raster_destroy(newrast);
		if (NULL == pgrtn)
		{
			elog(ERROR, "RASTER_mapAlgebraExpr: Could not serialize raster");
			PG_RETURN_NULL();
		}

		SET_VARSIZE(pgrtn, pgrtn->size);
		PG_RETURN_POINTER(pgrtn);
	}

	/*
	 * Get NODATA value
	 */
	POSTGIS_RT_DEBUG(3, "RASTER_mapAlgebraExpr: Getting NODATA value for band...");

	if (rt_band_get_hasnodata_flag(band))
	{
		rt_band_get_nodata(band, &newnodatavalue);
	}

	else
	{
		newnodatavalue = rt_band_get_min_value(band);
	}

	POSTGIS_RT_DEBUGF(3, "RASTER_mapAlgebraExpr: NODATA value for band: = %f", newnodatavalue);

	/**
	 * We set the initial value of the future band to nodata value. If nodata
	 * value is null, then the raster will be initialized to
	 * rt_band_get_min_value but all the values should be recomputed anyway
	 **/
	newinitialvalue = newnodatavalue;

	/**
	 * Set the new pixeltype
	 **/
	POSTGIS_RT_DEBUG(3, "RASTER_mapAlgebraExpr: Setting pixeltype...");

	if (PG_ARGISNULL(2))
	{
		newpixeltype = rt_band_get_pixtype(band);
	}

	else
	{
		strFromText = text_to_cstring(PG_GETARG_TEXT_P(2));
		newpixeltype = rt_pixtype_index_from_name(strFromText);
		pfree(strFromText);
		if (newpixeltype == PT_END)
			newpixeltype = rt_band_get_pixtype(band);
	}

	if (newpixeltype == PT_END)
	{
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_mapAlgebraExpr: Invalid pixeltype");
		PG_RETURN_NULL();
	}

	POSTGIS_RT_DEBUGF(3, "RASTER_mapAlgebraExpr: Pixeltype set to %s", rt_pixtype_name(newpixeltype));

	/* Construct expression for raster values */
	if (!PG_ARGISNULL(3))
	{
		expression = text_to_cstring(PG_GETARG_TEXT_P(3));
		len = strlen("SELECT (") + strlen(expression) + strlen(")::double precision");
		initexpr = (char *)palloc(len + 1);

		memcpy(initexpr, "SELECT (", strlen("SELECT ("));
		memcpy(initexpr + strlen("SELECT ("), expression, strlen(expression));
		memcpy(initexpr + strlen("SELECT (") + strlen(expression),
		       ")::double precision",
		       strlen(")::double precision"));
		initexpr[len] = '\0';

		POSTGIS_RT_DEBUGF(3, "RASTER_mapAlgebraExpr: Expression is %s", initexpr);

		/* We don't need this memory */
		/*
					pfree(expression);
		expression = NULL;
					*/
	}

	/**
	 * Optimization: If a nodataval is provided, use it for newinitialvalue.
	 * Then, we can initialize the raster with this value and skip the
	 * computation of nodata values one by one in the main computing loop
	 **/
	if (!PG_ARGISNULL(4))
	{
		newinitialvalue = PG_GETARG_FLOAT8(4);

		POSTGIS_RT_DEBUGF(3, "RASTER_mapAlgebraExpr: new initial value = %f", newinitialvalue);
	}

	/**
	 * Optimization: If the raster is only filled with nodata values return
	 * right now a raster filled with the newinitialvalue
	 * TODO: Call rt_band_check_isnodata instead?
	 **/
	if (rt_band_get_isnodata_flag(band))
	{

		POSTGIS_RT_DEBUG(3,
				 "RASTER_mapAlgebraExpr: Band is a nodata band, returning "
				 "a raster filled with nodata");

		rt_raster_generate_new_band(newrast, newpixeltype, newinitialvalue, TRUE, newnodatavalue, 0);

		/* Free memory */
		if (initexpr)
			pfree(initexpr);
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);

		/* Serialize created raster */
		pgrtn = rt_raster_serialize(newrast);
		rt_raster_destroy(newrast);
		if (NULL == pgrtn)
		{
			elog(ERROR, "RASTER_mapAlgebraExpr: Could not serialize raster");
			PG_RETURN_NULL();
		}

		SET_VARSIZE(pgrtn, pgrtn->size);
		PG_RETURN_POINTER(pgrtn);
	}

	/**
	 * Optimization: If expression resume to a constant (it does not contain
	 * [rast)
	 **/
	if (initexpr != NULL && strstr(initexpr, "[rast") == NULL)
	{
		ret = SPI_connect();
		if (ret != SPI_OK_CONNECT)
		{
			PG_FREE_IF_COPY(pgraster, 0);
			elog(ERROR, "RASTER_mapAlgebraExpr: Could not connect to the SPI manager");
			PG_RETURN_NULL();
		};

		/* Execute the expression into newval */
		ret = SPI_execute(initexpr, TRUE, 0);

		if (ret != SPI_OK_SELECT || SPI_tuptable == NULL || SPI_processed != 1)
		{

			/* Free memory allocated out of the current context */
			if (SPI_tuptable)
				SPI_freetuptable(tuptable);
			PG_FREE_IF_COPY(pgraster, 0);

			SPI_finish();
			elog(ERROR, "RASTER_mapAlgebraExpr: Invalid construction for expression");
			PG_RETURN_NULL();
		}

		tupdesc = SPI_tuptable->tupdesc;
		tuptable = SPI_tuptable;

		tuple = tuptable->vals[0];
		newexpr = SPI_getvalue(tuple, tupdesc, 1);
		if (!newexpr)
		{
			POSTGIS_RT_DEBUG(3, "Constant expression evaluated to NULL, keeping initvalue");
			newval = newinitialvalue;
		}
		else
		{
			newval = atof(newexpr);
		}

		SPI_freetuptable(tuptable);

		POSTGIS_RT_DEBUGF(3, "RASTER_mapAlgebraExpr: New raster value = %f", newval);

		SPI_finish();

		skipcomputation = 1;

		/*
		 * Only a band without a NODATA mask can return the constant fill
		 * across the whole band; otherwise NODATA cells keep newinitialvalue
		 * and valid cells must still be written in the loop below.
		 */
		if (!rt_band_get_hasnodata_flag(band))
		{
			newinitialvalue = newval;
			skipcomputation = 2;
		}
	}

	/**
	 * Create the raster receiving all the computed values. Initialize it to the
	 * new initial value
	 **/
	rt_raster_generate_new_band(newrast, newpixeltype, newinitialvalue, TRUE, newnodatavalue, 0);

	/**
	 * Optimization: If expression is NULL, or all the pixels could be set in
	 * one step, return the initialized raster now
	 **/
	if (expression == NULL || skipcomputation == 2)
	{

		/* Free memory */
		if (initexpr)
			pfree(initexpr);
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);

		/* Serialize created raster */
		pgrtn = rt_raster_serialize(newrast);
		rt_raster_destroy(newrast);
		if (NULL == pgrtn)
		{
			elog(ERROR, "RASTER_mapAlgebraExpr: Could not serialize raster");
			PG_RETURN_NULL();
		}

		SET_VARSIZE(pgrtn, pgrtn->size);
		PG_RETURN_POINTER(pgrtn);
	}

	RASTER_DEBUG(3, "RASTER_mapAlgebraExpr: Creating new raster band...");

	/* Get the new raster band */
	newband = rt_raster_get_band(newrast, 0);
	if (NULL == newband)
	{
		elog(NOTICE,
		     "Could not modify band for new raster. Returning new "
		     "raster with the original band");

		if (initexpr)
			pfree(initexpr);
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);

		/* Serialize created raster */
		pgrtn = rt_raster_serialize(newrast);
		rt_raster_destroy(newrast);
		if (NULL == pgrtn)
		{
			elog(ERROR, "RASTER_mapAlgebraExpr: Could not serialize raster");
			PG_RETURN_NULL();
		}

		SET_VARSIZE(pgrtn, pgrtn->size);
		PG_RETURN_POINTER(pgrtn);
	}

	POSTGIS_RT_DEBUGF(3, "RASTER_mapAlgebraExpr: Main computing loop (%d x %d)", width, height);

	if (initexpr != NULL)
	{
		/* Convert [rast.val] to [rast] */
		newexpr = rtpg_strreplace(initexpr, "[rast.val]", "[rast]", NULL);
		pfree(initexpr);
		initexpr = newexpr;

		sprintf(place, "$1");
		for (i = 0, j = 1; i < argkwcount; i++)
		{
			len = 0;
			newexpr = rtpg_strreplace(initexpr, argkw[i], place, &len);
			pfree(initexpr);
			initexpr = newexpr;
			if (len > 0)
			{
				argtype[argcount] = argkwtypes[i];
				argcount++;
				argpos[i] = j++;

				sprintf(place, "$%d", j);
			}
			else
			{
				argpos[i] = 0;
			}
		}

		POSTGIS_RT_DEBUGF(3, "RASTER_mapAlgebraExpr: initexpr = %s", initexpr);

		/* define values */
		values = (Datum *)palloc(sizeof(Datum) * argcount);
		if (values == NULL)
		{

			SPI_finish();

			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			rt_raster_destroy(newrast);

			elog(
			    ERROR,
			    "RASTER_mapAlgebraExpr: Could not allocate memory for value parameters of prepared statement");
			PG_RETURN_NULL();
		}

		/* define nulls */
		nulls = (char *)palloc(argcount);
		if (nulls == NULL)
		{

			SPI_finish();

			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			rt_raster_destroy(newrast);

			elog(
			    ERROR,
			    "RASTER_mapAlgebraExpr: Could not allocate memory for null parameters of prepared statement");
			PG_RETURN_NULL();
		}

		/* Connect to SPI and prepare the expression */
		ret = SPI_connect();
		if (ret != SPI_OK_CONNECT)
		{

			if (initexpr)
				pfree(initexpr);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			rt_raster_destroy(newrast);

			elog(ERROR, "RASTER_mapAlgebraExpr: Could not connect to the SPI manager");
			PG_RETURN_NULL();
		};

		/* Type of all arguments is FLOAT8OID */
		spi_plan = SPI_prepare(initexpr, argcount, argtype);

		if (spi_plan == NULL)
		{

			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			rt_raster_destroy(newrast);

			SPI_finish();

			pfree(initexpr);

			elog(ERROR, "RASTER_mapAlgebraExpr: Could not prepare expression");
			PG_RETURN_NULL();
		}

		if (rtpg_expr_fast_init(spi_plan, (uint32_t)argcount, argtype, &fast))
			econtext = CreateStandaloneExprContext();
	}

	for (x = 0; x < width; x++)
	{
		for (y = 0; y < height; y++)
		{
			bool isnodata = false;
			bool success = rt_band_get_pixel(band, x, y, &r, &isnodata);

			/*
			 * Use the band's NODATA flag instead of comparing against
			 * newnodatavalue, which falls back to min_value on no-NODATA bands.
			 */
			if (success && !isnodata)
			{
				if (skipcomputation == 0)
				{
					if (initexpr)
					{
						/* Reset the null arg flags. */
						memset(nulls, 'n', argcount);

						for (i = 0; i < argkwcount; i++)
						{
							idx = argpos[i];
							if (idx < 1)
								continue;
							idx--;

							if (i == kX)
							{
								/* x is 0 based index, but SQL expects 1 based index */
								values[idx] = Int32GetDatum(x + 1);
								nulls[idx] = ' ';
							}
							else if (i == kY)
							{
								/* y is 0 based index, but SQL expects 1 based index */
								values[idx] = Int32GetDatum(y + 1);
								nulls[idx] = ' ';
							}
							else if (i == kVAL)
							{
								values[idx] = Float8GetDatum(r);
								nulls[idx] = ' ';
							}
						}

						if (!rtpg_expr_eval(spi_plan,
								    &fast,
								    econtext,
								    values,
								    nulls,
								    (uint32_t)argcount,
								    &newval,
								    &isnull,
								    "RASTER_mapAlgebraExpr",
								    0))
						{
							if (econtext)
								FreeExprContext(econtext, true);
							rtpg_expr_fast_destroy(&fast);
							SPI_freeplan(spi_plan);
							SPI_finish();

							pfree(values);
							pfree(nulls);
							pfree(initexpr);

							rt_raster_destroy(raster);
							PG_FREE_IF_COPY(pgraster, 0);
							rt_raster_destroy(newrast);

							elog(ERROR,
							     "RASTER_mapAlgebraExpr: Error executing prepared plan");

							PG_RETURN_NULL();
						}

						if (isnull)
						{
							POSTGIS_RT_DEBUGF(
							    3,
							    "Expression for pixel %d,%d (value %g) evaluated to NULL, skip setting",
							    x + 1,
							    y + 1,
							    r);
							newval = newinitialvalue;
						}
					}

					else
						newval = newinitialvalue;

					POSTGIS_RT_DEBUGF(3, "RASTER_mapAlgebraExpr: new value = %f", newval);
				}

				rt_band_set_pixel(newband, x, y, newval, NULL);
			}
		}
	}

	if (initexpr != NULL)
	{
		if (econtext)
			FreeExprContext(econtext, true);
		rtpg_expr_fast_destroy(&fast);
		SPI_freeplan(spi_plan);
		SPI_finish();

		pfree(values);
		pfree(nulls);
		pfree(initexpr);
	}
	else
	{
		POSTGIS_RT_DEBUG(3, "RASTER_mapAlgebraExpr: no SPI cleanup");
	}

	/* The newrast band has been modified */

	POSTGIS_RT_DEBUG(3, "RASTER_mapAlgebraExpr: raster modified, serializing it.");
	/* Serialize created raster */

	rt_raster_destroy(raster);
	PG_FREE_IF_COPY(pgraster, 0);

	pgrtn = rt_raster_serialize(newrast);
	rt_raster_destroy(newrast);
	if (NULL == pgrtn)
		PG_RETURN_NULL();

	SET_VARSIZE(pgrtn, pgrtn->size);

	POSTGIS_RT_DEBUG(3, "RASTER_mapAlgebraExpr: raster serialized");

	POSTGIS_RT_DEBUG(4, "RASTER_mapAlgebraExpr: returning raster");

	PG_RETURN_POINTER(pgrtn);
}

/*
 * One raster user function MapAlgebra.
 */
PG_FUNCTION_INFO_V1(RASTER_mapAlgebraFct);
Datum
RASTER_mapAlgebraFct(PG_FUNCTION_ARGS)
{
	rt_pgraster *pgraster = NULL;
	rt_pgraster *pgrtn = NULL;
	rt_raster raster = NULL;
	rt_raster newrast = NULL;
	rt_band band = NULL;
	rt_band newband = NULL;
	int x, y, nband, width, height;
	double r;
	double newnodatavalue = 0.0;
	double newinitialvalue = 0.0;
	double newval = 0.0;
	rt_pixtype newpixeltype;
	Oid oid;
	FmgrInfo cbinfo;
	LOCAL_FCINFO(cbdata, 3);

	Datum tmpnewval;
	char *strFromText = NULL;
	int k = 0;

	POSTGIS_RT_DEBUG(2, "RASTER_mapAlgebraFct: STARTING...");

	/* Check raster */
	if (PG_ARGISNULL(0))
	{
		elog(WARNING, "Raster is NULL. Returning NULL");
		PG_RETURN_NULL();
	}

	/* Deserialize raster */
	pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));
	raster = rt_raster_deserialize(pgraster, FALSE);
	if (NULL == raster)
	{
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_mapAlgebraFct: Could not deserialize raster");
		PG_RETURN_NULL();
	}

	POSTGIS_RT_DEBUG(3, "RASTER_mapAlgebraFct: Getting arguments...");

	/* Get the rest of the arguments */

	if (PG_ARGISNULL(1))
		nband = 1;
	else
		nband = PG_GETARG_INT32(1);

	if (nband < 1)
		nband = 1;

	POSTGIS_RT_DEBUG(3, "RASTER_mapAlgebraFct: Creating new empty raster...");

	/**
	 * Create a new empty raster with having the same georeference as the
	 * provided raster
	 **/
	width = rt_raster_get_width(raster);
	height = rt_raster_get_height(raster);

	newrast = rt_raster_new(width, height);

	if (NULL == newrast)
	{

		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);

		elog(ERROR, "RASTER_mapAlgebraFct: Could not create a new raster");
		PG_RETURN_NULL();
	}

	rt_raster_set_scale(newrast, rt_raster_get_x_scale(raster), rt_raster_get_y_scale(raster));

	rt_raster_set_offsets(newrast, rt_raster_get_x_offset(raster), rt_raster_get_y_offset(raster));

	rt_raster_set_skews(newrast, rt_raster_get_x_skew(raster), rt_raster_get_y_skew(raster));

	rt_raster_set_srid(newrast, rt_raster_get_srid(raster));

	/**
	 * If this new raster is empty (width = 0 OR height = 0) then there is
	 * nothing to compute and we return it right now
	 **/
	if (rt_raster_is_empty(newrast))
	{
		elog(NOTICE, "Raster is empty. Returning an empty raster");
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);

		pgrtn = rt_raster_serialize(newrast);
		rt_raster_destroy(newrast);
		if (NULL == pgrtn)
		{
			elog(ERROR, "RASTER_mapAlgebraFct: Could not serialize raster");
			PG_RETURN_NULL();
		}

		SET_VARSIZE(pgrtn, pgrtn->size);
		PG_RETURN_POINTER(pgrtn);
	}

	POSTGIS_RT_DEBUGF(3, "RASTER_mapAlgebraFct: Getting raster band %d...", nband);

	/**
	 * Check if the raster has the required band. Otherwise, return a raster
	 * without band
	 **/
	if (!rt_raster_has_band(raster, nband - 1))
	{
		elog(NOTICE,
		     "Raster does not have the required band. Returning a raster "
		     "without a band");
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);

		pgrtn = rt_raster_serialize(newrast);
		rt_raster_destroy(newrast);
		if (NULL == pgrtn)
		{
			elog(ERROR, "RASTER_mapAlgebraFct: Could not serialize raster");
			PG_RETURN_NULL();
		}

		SET_VARSIZE(pgrtn, pgrtn->size);
		PG_RETURN_POINTER(pgrtn);
	}

	/* Get the raster band */
	band = rt_raster_get_band(raster, nband - 1);
	if (NULL == band)
	{
		elog(NOTICE,
		     "Could not get the required band. Returning a raster "
		     "without a band");
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);

		pgrtn = rt_raster_serialize(newrast);
		rt_raster_destroy(newrast);
		if (NULL == pgrtn)
		{
			elog(ERROR, "RASTER_mapAlgebraFct: Could not serialize raster");
			PG_RETURN_NULL();
		}

		SET_VARSIZE(pgrtn, pgrtn->size);
		PG_RETURN_POINTER(pgrtn);
	}

	/*
	 * Get NODATA value
	 */
	POSTGIS_RT_DEBUG(3, "RASTER_mapAlgebraFct: Getting NODATA value for band...");

	if (rt_band_get_hasnodata_flag(band))
	{
		rt_band_get_nodata(band, &newnodatavalue);
	}

	else
	{
		newnodatavalue = rt_band_get_min_value(band);
	}

	POSTGIS_RT_DEBUGF(3, "RASTER_mapAlgebraFct: NODATA value for band: %f", newnodatavalue);
	/**
	 * We set the initial value of the future band to nodata value. If nodata
	 * value is null, then the raster will be initialized to
	 * rt_band_get_min_value but all the values should be recomputed anyway
	 **/
	newinitialvalue = newnodatavalue;

	/**
	 * Set the new pixeltype
	 **/
	POSTGIS_RT_DEBUG(3, "RASTER_mapAlgebraFct: Setting pixeltype...");

	if (PG_ARGISNULL(2))
	{
		newpixeltype = rt_band_get_pixtype(band);
	}

	else
	{
		strFromText = text_to_cstring(PG_GETARG_TEXT_P(2));
		newpixeltype = rt_pixtype_index_from_name(strFromText);
		pfree(strFromText);
		if (newpixeltype == PT_END)
			newpixeltype = rt_band_get_pixtype(band);
	}

	if (newpixeltype == PT_END)
	{

		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		rt_raster_destroy(newrast);

		elog(ERROR, "RASTER_mapAlgebraFct: Invalid pixeltype");
		PG_RETURN_NULL();
	}

	POSTGIS_RT_DEBUGF(3, "RASTER_mapAlgebraFct: Pixeltype set to %s", rt_pixtype_name(newpixeltype));

	/* Get the name of the callback user function for raster values */
	if (PG_ARGISNULL(3))
	{

		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		rt_raster_destroy(newrast);

		elog(ERROR, "RASTER_mapAlgebraFct: Required function is missing. Returning NULL");
		PG_RETURN_NULL();
	}

	oid = PG_GETARG_OID(3);
	if (oid == InvalidOid)
	{

		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		rt_raster_destroy(newrast);

		elog(ERROR, "RASTER_mapAlgebraFct: Got invalid function object id. Returning NULL");
		PG_RETURN_NULL();
	}

	fmgr_info(oid, &cbinfo);

	/* function cannot return set */
	if (cbinfo.fn_retset)
	{

		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		rt_raster_destroy(newrast);

		elog(ERROR, "RASTER_mapAlgebraFct: Function provided must return double precision not resultset");
		PG_RETURN_NULL();
	}
	/* function should have correct # of args */
	else if (cbinfo.fn_nargs < 2 || cbinfo.fn_nargs > 3)
	{

		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		rt_raster_destroy(newrast);

		elog(ERROR, "RASTER_mapAlgebraFct: Function does not have two or three input parameters");
		PG_RETURN_NULL();
	}

	if (cbinfo.fn_nargs == 2)
		k = 1;
	else
		k = 2;

	{
		const Oid expected2[2] = {FLOAT8OID, TEXTARRAYOID};
		const Oid expected3[3] = {FLOAT8OID, INT4ARRAYOID, TEXTARRAYOID};
		rtpg_assert_callback("RASTER_mapAlgebraFct",
				     oid,
				     FLOAT8OID,
				     cbinfo.fn_nargs,
				     cbinfo.fn_nargs == 2 ? expected2 : expected3);
	}

	if (func_volatile(oid) == 'v')
	{
		elog(
		    NOTICE,
		    "Function provided is VOLATILE. Unless required and for best performance, function should be IMMUTABLE or STABLE");
	}

	/* prep function call data */
	InitFunctionCallInfoData(*cbdata, &cbinfo, cbinfo.fn_nargs, InvalidOid, NULL, NULL);

	cbdata->args[0].isnull = FALSE;
	cbdata->args[1].isnull = FALSE;
	if (cbinfo.fn_nargs == 3)
		cbdata->args[2].isnull = FALSE;

	/* check that the function isn't strict if the args are null. */
	if (PG_ARGISNULL(4))
	{
		if (cbinfo.fn_strict)
		{

			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			rt_raster_destroy(newrast);

			elog(ERROR, "RASTER_mapAlgebraFct: Strict callback functions cannot have null parameters");
			PG_RETURN_NULL();
		}

		cbdata->args[k].value = (Datum)NULL;
		cbdata->args[k].isnull = TRUE;
	}
	else
	{
		cbdata->args[k].value = PG_GETARG_DATUM(4);
	}

	/**
	 * Optimization: If the raster is only filled with nodata values return
	 * right now a raster filled with the nodatavalueexpr
	 * TODO: Call rt_band_check_isnodata instead?
	 **/
	if (rt_band_get_isnodata_flag(band))
	{

		POSTGIS_RT_DEBUG(3,
				 "RASTER_mapAlgebraFct: Band is a nodata band, returning "
				 "a raster filled with nodata");

		rt_raster_generate_new_band(newrast, newpixeltype, newinitialvalue, TRUE, newnodatavalue, 0);

		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);

		/* Serialize created raster */
		pgrtn = rt_raster_serialize(newrast);
		rt_raster_destroy(newrast);
		if (NULL == pgrtn)
		{
			elog(ERROR, "RASTER_mapAlgebraFct: Could not serialize raster");
			PG_RETURN_NULL();
		}

		SET_VARSIZE(pgrtn, pgrtn->size);
		PG_RETURN_POINTER(pgrtn);
	}

	/**
	 * Create the raster receiving all the computed values. Initialize it to the
	 * new initial value
	 **/
	rt_raster_generate_new_band(newrast, newpixeltype, newinitialvalue, TRUE, newnodatavalue, 0);

	/* Get the new raster band */
	newband = rt_raster_get_band(newrast, 0);
	if (NULL == newband)
	{
		elog(NOTICE,
		     "Could not modify band for new raster. Returning new "
		     "raster with the original band");

		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);

		/* Serialize created raster */
		pgrtn = rt_raster_serialize(newrast);
		rt_raster_destroy(newrast);
		if (NULL == pgrtn)
		{
			elog(ERROR, "RASTER_mapAlgebraFct: Could not serialize raster");
			PG_RETURN_NULL();
		}

		SET_VARSIZE(pgrtn, pgrtn->size);
		PG_RETURN_POINTER(pgrtn);
	}

	POSTGIS_RT_DEBUGF(3, "RASTER_mapAlgebraFct: Main computing loop (%d x %d)", width, height);

	for (x = 0; x < width; x++)
	{
		for (y = 0; y < height; y++)
		{
			bool success = rt_band_get_pixel(band, x, y, &r, NULL);

			/**
			 * We compute a value only for the withdata value pixel since the
			 * nodata value has already been set by the first optimization
			 **/
			if (success)
			{
				if (FLT_EQ(r, newnodatavalue))
				{
					if (cbinfo.fn_strict)
					{
						POSTGIS_RT_DEBUG(
						    3,
						    "RASTER_mapAlgebraFct: Strict callbacks cannot accept NULL arguments, skipping NODATA cell.");
						continue;
					}
					cbdata->args[0].isnull = TRUE;
					cbdata->args[0].value = (Datum)NULL;
				}
				else
				{
					cbdata->args[0].isnull = FALSE;
					cbdata->args[0].value = Float8GetDatum(r);
				}

				/* Add pixel positions if callback has proper # of args */
				if (cbinfo.fn_nargs == 3)
				{
					Datum d[2];
					ArrayType *a;

					d[0] = Int32GetDatum(x + 1);
					d[1] = Int32GetDatum(y + 1);

					a = construct_array(d, 2, INT4OID, sizeof(int32), true, 'i');

					cbdata->args[1].isnull = FALSE;
					cbdata->args[1].value = PointerGetDatum(a);
				}

				POSTGIS_RT_DEBUGF(3, "RASTER_mapAlgebraFct: (%dx%d), r = %f", x, y, r);

				tmpnewval = FunctionCallInvoke(cbdata);

				if (cbdata->isnull)
				{
					newval = newnodatavalue;
				}
				else
				{
					newval = DatumGetFloat8(tmpnewval);
				}

				POSTGIS_RT_DEBUGF(3, "RASTER_mapAlgebraFct: new value = %f", newval);

				rt_band_set_pixel(newband, x, y, newval, NULL);
			}
		}
	}

	/* The newrast band has been modified */

	POSTGIS_RT_DEBUG(3, "RASTER_mapAlgebraFct: raster modified, serializing it.");
	/* Serialize created raster */

	rt_raster_destroy(raster);
	PG_FREE_IF_COPY(pgraster, 0);

	pgrtn = rt_raster_serialize(newrast);
	rt_raster_destroy(newrast);
	if (NULL == pgrtn)
		PG_RETURN_NULL();

	POSTGIS_RT_DEBUG(3, "RASTER_mapAlgebraFct: raster serialized");

	POSTGIS_RT_DEBUG(4, "RASTER_mapAlgebraFct: returning raster");

	SET_VARSIZE(pgrtn, pgrtn->size);
	PG_RETURN_POINTER(pgrtn);
}

/**
 * One raster neighborhood MapAlgebra
 */
PG_FUNCTION_INFO_V1(RASTER_mapAlgebraFctNgb);
Datum
RASTER_mapAlgebraFctNgb(PG_FUNCTION_ARGS)
{
	rt_pgraster *pgraster = NULL;
	rt_pgraster *pgrtn = NULL;
	rt_raster raster = NULL;
	rt_raster newrast = NULL;
	rt_band band = NULL;
	rt_band newband = NULL;
	int x, y, nband, width, height, ngbwidth, ngbheight, winwidth, winheight, u, v, nIndex, nNullItems;
	double r, rpix;
	double newnodatavalue = 0.0;
	double newinitialvalue = 0.0;
	double newval = 0.0;
	rt_pixtype newpixeltype;
	Oid oid;
	FmgrInfo cbinfo;
	LOCAL_FCINFO(cbdata, 3);
	Datum tmpnewval;
	ArrayType *neighborDatum;
	char *strFromText = NULL;
	text *txtNodataMode = NULL;
	text *txtCallbackParam = NULL;
	int intReplace = 0;
	float fltReplace = 0;
	bool valuereplace = false, pixelreplace, nNodataOnly = true, nNullSkip = false;
	Datum *neighborData = NULL;
	bool *neighborNulls = NULL;
	int neighborDims[2];
	int neighborLbs[2];
	int16 typlen;
	bool typbyval;
	char typalign;

	POSTGIS_RT_DEBUG(2, "RASTER_mapAlgebraFctNgb: STARTING...");

	/* Check raster */
	if (PG_ARGISNULL(0))
	{
		elog(WARNING, "Raster is NULL. Returning NULL");
		PG_RETURN_NULL();
	}

	/* Deserialize raster */
	pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));
	raster = rt_raster_deserialize(pgraster, FALSE);
	if (NULL == raster)
	{
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_mapAlgebraFctNgb: Could not deserialize raster");
		PG_RETURN_NULL();
	}

	POSTGIS_RT_DEBUG(3, "RASTER_mapAlgebraFctNgb: Getting arguments...");

	/* Get the rest of the arguments */

	if (PG_ARGISNULL(1))
		nband = 1;
	else
		nband = PG_GETARG_INT32(1);

	if (nband < 1)
		nband = 1;

	POSTGIS_RT_DEBUG(3, "RASTER_mapAlgebraFctNgb: Creating new empty raster...");

	/**
	 * Create a new empty raster with having the same georeference as the
	 * provided raster
	 **/
	width = rt_raster_get_width(raster);
	height = rt_raster_get_height(raster);

	newrast = rt_raster_new(width, height);

	if (NULL == newrast)
	{
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_mapAlgebraFctNgb: Could not create a new raster");
		PG_RETURN_NULL();
	}

	rt_raster_set_scale(newrast, rt_raster_get_x_scale(raster), rt_raster_get_y_scale(raster));

	rt_raster_set_offsets(newrast, rt_raster_get_x_offset(raster), rt_raster_get_y_offset(raster));

	rt_raster_set_skews(newrast, rt_raster_get_x_skew(raster), rt_raster_get_y_skew(raster));

	rt_raster_set_srid(newrast, rt_raster_get_srid(raster));

	/**
	 * If this new raster is empty (width = 0 OR height = 0) then there is
	 * nothing to compute and we return it right now
	 **/
	if (rt_raster_is_empty(newrast))
	{
		elog(NOTICE, "Raster is empty. Returning an empty raster");
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);

		pgrtn = rt_raster_serialize(newrast);
		rt_raster_destroy(newrast);
		if (NULL == pgrtn)
		{
			elog(ERROR, "RASTER_mapAlgebraFctNgb: Could not serialize raster");
			PG_RETURN_NULL();
		}

		SET_VARSIZE(pgrtn, pgrtn->size);
		PG_RETURN_POINTER(pgrtn);
	}

	POSTGIS_RT_DEBUGF(3, "RASTER_mapAlgebraFctNgb: Getting raster band %d...", nband);

	/**
	 * Check if the raster has the required band. Otherwise, return a raster
	 * without band
	 **/
	if (!rt_raster_has_band(raster, nband - 1))
	{
		elog(NOTICE,
		     "Raster does not have the required band. Returning a raster "
		     "without a band");
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);

		pgrtn = rt_raster_serialize(newrast);
		rt_raster_destroy(newrast);
		if (NULL == pgrtn)
		{
			elog(ERROR, "RASTER_mapAlgebraFctNgb: Could not serialize raster");
			PG_RETURN_NULL();
		}

		SET_VARSIZE(pgrtn, pgrtn->size);
		PG_RETURN_POINTER(pgrtn);
	}

	/* Get the raster band */
	band = rt_raster_get_band(raster, nband - 1);
	if (NULL == band)
	{
		elog(NOTICE,
		     "Could not get the required band. Returning a raster "
		     "without a band");
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);

		pgrtn = rt_raster_serialize(newrast);
		rt_raster_destroy(newrast);
		if (NULL == pgrtn)
		{
			elog(ERROR, "RASTER_mapAlgebraFctNgb: Could not serialize raster");
			PG_RETURN_NULL();
		}

		SET_VARSIZE(pgrtn, pgrtn->size);
		PG_RETURN_POINTER(pgrtn);
	}

	/*
	 * Get NODATA value
	 */
	POSTGIS_RT_DEBUG(3, "RASTER_mapAlgebraFctNgb: Getting NODATA value for band...");

	if (rt_band_get_hasnodata_flag(band))
	{
		rt_band_get_nodata(band, &newnodatavalue);
	}

	else
	{
		newnodatavalue = rt_band_get_min_value(band);
	}

	POSTGIS_RT_DEBUGF(3, "RASTER_mapAlgebraFctNgb: NODATA value for band: %f", newnodatavalue);
	/**
	 * We set the initial value of the future band to nodata value. If nodata
	 * value is null, then the raster will be initialized to
	 * rt_band_get_min_value but all the values should be recomputed anyway
	 **/
	newinitialvalue = newnodatavalue;

	/**
	 * Set the new pixeltype
	 **/
	POSTGIS_RT_DEBUG(3, "RASTER_mapAlgebraFctNgb: Setting pixeltype...");

	if (PG_ARGISNULL(2))
	{
		newpixeltype = rt_band_get_pixtype(band);
	}

	else
	{
		strFromText = text_to_cstring(PG_GETARG_TEXT_P(2));
		POSTGIS_RT_DEBUGF(3, "RASTER_mapAlgebraFctNgb: Pixeltype parameter: %s", strFromText);
		newpixeltype = rt_pixtype_index_from_name(strFromText);
		pfree(strFromText);
		if (newpixeltype == PT_END)
			newpixeltype = rt_band_get_pixtype(band);
	}

	if (newpixeltype == PT_END)
	{

		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		rt_raster_destroy(newrast);

		elog(ERROR, "RASTER_mapAlgebraFctNgb: Invalid pixeltype");
		PG_RETURN_NULL();
	}

	POSTGIS_RT_DEBUGF(
	    3, "RASTER_mapAlgebraFctNgb: Pixeltype set to %s (%d)", rt_pixtype_name(newpixeltype), newpixeltype);

	/* Get the name of the callback userfunction */
	if (PG_ARGISNULL(5))
	{

		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		rt_raster_destroy(newrast);

		elog(ERROR, "RASTER_mapAlgebraFctNgb: Required function is missing");
		PG_RETURN_NULL();
	}

	oid = PG_GETARG_OID(5);
	if (oid == InvalidOid)
	{

		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		rt_raster_destroy(newrast);

		elog(ERROR, "RASTER_mapAlgebraFctNgb: Got invalid function object id");
		PG_RETURN_NULL();
	}

	fmgr_info(oid, &cbinfo);

	/* function cannot return set */
	if (cbinfo.fn_retset)
	{

		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		rt_raster_destroy(newrast);

		elog(ERROR, "RASTER_mapAlgebraFctNgb: Function provided must return double precision not resultset");
		PG_RETURN_NULL();
	}
	/* function should have correct # of args */
	else if (cbinfo.fn_nargs != 3)
	{

		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		rt_raster_destroy(newrast);

		elog(ERROR, "RASTER_mapAlgebraFctNgb: Function does not have three input parameters");
		PG_RETURN_NULL();
	}

	{
		const Oid expected[3] = {FLOAT8ARRAYOID, TEXTOID, TEXTARRAYOID};
		rtpg_assert_callback("RASTER_mapAlgebraFctNgb", oid, FLOAT8OID, cbinfo.fn_nargs, expected);
	}

	if (func_volatile(oid) == 'v')
	{
		elog(
		    NOTICE,
		    "Function provided is VOLATILE. Unless required and for best performance, function should be IMMUTABLE or STABLE");
	}

	/* prep function call data */
	InitFunctionCallInfoData(*cbdata, &cbinfo, cbinfo.fn_nargs, InvalidOid, NULL, NULL);
	cbdata->args[0].isnull = FALSE;
	cbdata->args[1].isnull = FALSE;
	cbdata->args[2].isnull = FALSE;

	/* check that the function isn't strict if the args are null. */
	if (PG_ARGISNULL(7))
	{
		if (cbinfo.fn_strict)
		{

			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			rt_raster_destroy(newrast);

			elog(ERROR, "RASTER_mapAlgebraFctNgb: Strict callback functions cannot have NULL parameters");
			PG_RETURN_NULL();
		}

		cbdata->args[2].value = (Datum)NULL;
		cbdata->args[2].isnull = TRUE;
	}
	else
	{
		cbdata->args[2].value = PG_GETARG_DATUM(7);
	}

	/**
	 * Optimization: If the raster is only filled with nodata values return
	 * right now a raster filled with the nodatavalueexpr
	 * TODO: Call rt_band_check_isnodata instead?
	 **/
	if (rt_band_get_isnodata_flag(band))
	{

		POSTGIS_RT_DEBUG(3,
				 "RASTER_mapAlgebraFctNgb: Band is a nodata band, returning "
				 "a raster filled with nodata");

		rt_raster_generate_new_band(newrast, newpixeltype, newinitialvalue, TRUE, newnodatavalue, 0);

		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);

		/* Serialize created raster */
		pgrtn = rt_raster_serialize(newrast);
		rt_raster_destroy(newrast);
		if (NULL == pgrtn)
		{
			elog(ERROR, "RASTER_mapAlgebraFctNgb: Could not serialize raster");
			PG_RETURN_NULL();
		}

		SET_VARSIZE(pgrtn, pgrtn->size);
		PG_RETURN_POINTER(pgrtn);
	}

	/**
	 * Create the raster receiving all the computed values. Initialize it to the
	 * new initial value
	 **/
	rt_raster_generate_new_band(newrast, newpixeltype, newinitialvalue, TRUE, newnodatavalue, 0);

	/* Get the new raster band */
	newband = rt_raster_get_band(newrast, 0);
	if (NULL == newband)
	{
		elog(NOTICE,
		     "Could not modify band for new raster. Returning new "
		     "raster with the original band");

		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);

		/* Serialize created raster */
		pgrtn = rt_raster_serialize(newrast);
		rt_raster_destroy(newrast);
		if (NULL == pgrtn)
		{
			elog(ERROR, "RASTER_mapAlgebraFctNgb: Could not serialize raster");
			PG_RETURN_NULL();
		}

		SET_VARSIZE(pgrtn, pgrtn->size);
		PG_RETURN_POINTER(pgrtn);
	}

	/* Get the width of the neighborhood */
	if (PG_ARGISNULL(3) || PG_GETARG_INT32(3) <= 0)
	{
		elog(NOTICE,
		     "Neighborhood width is NULL or <= 0. Returning new "
		     "raster with the original band");

		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);

		/* Serialize created raster */
		pgrtn = rt_raster_serialize(newrast);
		rt_raster_destroy(newrast);
		if (NULL == pgrtn)
		{
			elog(ERROR, "RASTER_mapAlgebraFctNgb: Could not serialize raster");
			PG_RETURN_NULL();
		}

		SET_VARSIZE(pgrtn, pgrtn->size);
		PG_RETURN_POINTER(pgrtn);
	}

	ngbwidth = PG_GETARG_INT32(3);

	/* Get the height of the neighborhood */
	if (PG_ARGISNULL(4) || PG_GETARG_INT32(4) <= 0)
	{
		elog(NOTICE,
		     "Neighborhood height is NULL or <= 0. Returning new "
		     "raster with the original band");

		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);

		/* Serialize created raster */
		pgrtn = rt_raster_serialize(newrast);
		rt_raster_destroy(newrast);
		if (NULL == pgrtn)
		{
			elog(ERROR, "RASTER_mapAlgebraFctNgb: Could not serialize raster");
			PG_RETURN_NULL();
		}

		SET_VARSIZE(pgrtn, pgrtn->size);
		PG_RETURN_POINTER(pgrtn);
	}

	ngbheight = PG_GETARG_INT32(4);
	rtpg_assert_neighborhood_size("RASTER_mapAlgebraFctNgb", ngbwidth, ngbheight);
	winwidth = ngbwidth * 2 + 1;
	winheight = ngbheight * 2 + 1;

	/* Get the type of NODATA behavior for the neighborhoods. */
	if (PG_ARGISNULL(6))
	{
		elog(NOTICE, "Neighborhood NODATA behavior defaulting to 'ignore'");
		txtNodataMode = cstring_to_text("ignore");
	}
	else
	{
		txtNodataMode = PG_GETARG_TEXT_P(6);
	}

	txtCallbackParam = (text *)palloc(VARSIZE(txtNodataMode));
	SET_VARSIZE(txtCallbackParam, VARSIZE(txtNodataMode));
	memcpy((void *)VARDATA(txtCallbackParam), (void *)VARDATA(txtNodataMode), VARSIZE(txtNodataMode) - VARHDRSZ);

	/* pass the nodata mode into the user function */
	cbdata->args[1].value = PointerGetDatum(txtCallbackParam);

	strFromText = text_to_cstring(txtNodataMode);
	strFromText = rtpg_strtoupper(strFromText);

	if (strcmp(strFromText, "VALUE") == 0)
		valuereplace = true;
	else if (strcmp(strFromText, "IGNORE") != 0 && strcmp(strFromText, "NULL") != 0)
	{
		/* if the text is not "IGNORE" or "NULL", it may be a numerical value */
		if (sscanf(strFromText, "%d", &intReplace) <= 0 && sscanf(strFromText, "%f", &fltReplace) <= 0)
		{
			/* the value is NOT an integer NOR a floating point */
			elog(NOTICE,
			     "Neighborhood NODATA mode is not recognized. Must be one of 'value', 'ignore', "
			     "'NULL', or a numeric value. Returning new raster with the original band");

			/* clean up the nodatamode string */
			pfree(txtCallbackParam);
			pfree(strFromText);

			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);

			/* Serialize created raster */
			pgrtn = rt_raster_serialize(newrast);
			rt_raster_destroy(newrast);
			if (NULL == pgrtn)
			{
				elog(ERROR, "RASTER_mapAlgebraFctNgb: Could not serialize raster");
				PG_RETURN_NULL();
			}

			SET_VARSIZE(pgrtn, pgrtn->size);
			PG_RETURN_POINTER(pgrtn);
		}
	}
	else if (strcmp(strFromText, "NULL") == 0)
	{
		/* this setting means that the neighborhood should be skipped if any of the values are null */
		nNullSkip = true;
	}

	POSTGIS_RT_DEBUGF(3, "RASTER_mapAlgebraFctNgb: Main computing loop (%d x %d)", width, height);

	/* Allocate room for the neighborhood. */
	neighborData = (Datum *)palloc(sizeof(Datum) * winwidth * winheight);
	neighborNulls = (bool *)palloc(sizeof(*neighborNulls) * winwidth * winheight);

	/* The dimensions of the neighborhood array, for creating a multi-dimensional array. */
	neighborDims[0] = winwidth;
	neighborDims[1] = winheight;

	/* The lower bounds for the new multi-dimensional array. */
	neighborLbs[0] = 1;
	neighborLbs[1] = 1;

	/* Get information about the type of item in the multi-dimensional array (float8). */
	get_typlenbyvalalign(FLOAT8OID, &typlen, &typbyval, &typalign);

	for (x = 0 + ngbwidth; x < width - ngbwidth; x++)
	{
		for (y = 0 + ngbheight; y < height - ngbheight; y++)
		{
			/* populate an array with the pixel values in the neighborhood */
			nIndex = 0;
			nNullItems = 0;
			nNodataOnly = true;
			pixelreplace = false;
			if (valuereplace)
			{
				bool success = rt_band_get_pixel(band, x, y, &rpix, NULL);
				if (success && FLT_NEQ(rpix, newnodatavalue))
				{
					pixelreplace = true;
				}
			}
			for (u = x - ngbwidth; u <= x + ngbwidth; u++)
			{
				for (v = y - ngbheight; v <= y + ngbheight; v++)
				{
					bool success = rt_band_get_pixel(band, u, v, &r, NULL);
					if (success)
					{
						if (FLT_NEQ(r, newnodatavalue))
						{
							/* If the pixel value for this neighbor cell is not NODATA */
							neighborData[nIndex] = Float8GetDatum((double)r);
							neighborNulls[nIndex] = false;
							nNodataOnly = false;
						}
						else
						{
							/* If the pixel value for this neighbor cell is NODATA */
							if (valuereplace && pixelreplace)
							{
								/* Replace the NODATA value with the currently
								 * processing pixel. */
								neighborData[nIndex] = Float8GetDatum((double)rpix);
								neighborNulls[nIndex] = false;
								/* do not increment nNullItems, since the user requested
								 * that the  */
								/* neighborhood replace NODATA values with the central
								 * pixel value */
							}
							else
							{
								neighborData[nIndex] = PointerGetDatum(NULL);
								neighborNulls[nIndex] = true;
								nNullItems++;
							}
						}
					}
					else
					{
						/* Fill this will NULL if we can't read the raster pixel. */
						neighborData[nIndex] = PointerGetDatum(NULL);
						neighborNulls[nIndex] = true;
						nNullItems++;
					}
					/* Next neighbor position */
					nIndex++;
				}
			}

			/**
			 * We compute a value only for the withdata value neighborhood since the
			 * nodata value has already been set by the first optimization
			 **/
			if (!(nNodataOnly ||                   /* neighborhood only contains NODATA -- OR -- */
			      (nNullSkip && nNullItems > 0) || /* neighborhood should skip any NODATA cells, and a
								  NODATA cell was detected -- OR -- */
			      (valuereplace && nNullItems > 0)))
			{ /* neighborhood should replace NODATA cells with the central pixel value, and a NODATA cell
			     was detected */
				POSTGIS_RT_DEBUGF(3,
						  "RASTER_mapAlgebraFctNgb: (%dx%d), %dx%d neighborhood",
						  x,
						  y,
						  winwidth,
						  winheight);

				neighborDatum = construct_md_array((void *)neighborData,
								   neighborNulls,
								   2,
								   neighborDims,
								   neighborLbs,
								   FLOAT8OID,
								   typlen,
								   typbyval,
								   typalign);

				/* Assign the neighbor matrix as the first argument to the user function */
				cbdata->args[0].value = PointerGetDatum(neighborDatum);

				/* Invoke the user function */
				tmpnewval = FunctionCallInvoke(cbdata);

				/* Get the return value of the user function */
				if (cbdata->isnull)
				{
					newval = newnodatavalue;
				}
				else
				{
					newval = DatumGetFloat8(tmpnewval);
				}

				POSTGIS_RT_DEBUGF(3, "RASTER_mapAlgebraFctNgb: new value = %f", newval);

				rt_band_set_pixel(newband, x, y, newval, NULL);
			}

			/* reset the number of null items in the neighborhood */
			nNullItems = 0;
		}
	}

	/* clean up */
	pfree(neighborNulls);
	pfree(neighborData);
	pfree(strFromText);
	pfree(txtCallbackParam);

	rt_raster_destroy(raster);
	PG_FREE_IF_COPY(pgraster, 0);

	/* The newrast band has been modified */

	POSTGIS_RT_DEBUG(3, "RASTER_mapAlgebraFctNgb: raster modified, serializing it.");
	/* Serialize created raster */

	pgrtn = rt_raster_serialize(newrast);
	rt_raster_destroy(newrast);
	if (NULL == pgrtn)
		PG_RETURN_NULL();

	POSTGIS_RT_DEBUG(3, "RASTER_mapAlgebraFctNgb: raster serialized");
	POSTGIS_RT_DEBUG(4, "RASTER_mapAlgebraFctNgb: returning raster");

	SET_VARSIZE(pgrtn, pgrtn->size);
	PG_RETURN_POINTER(pgrtn);
}

#define ARGKWCOUNT 8

static void
rtpg_mapalgebra2_free_spi(SPIPlanPtr *spi_plan, rtpg_expr_fast_plan *fast, uint32_t spi_count, ExprContext *econtext)
{
	if (econtext)
		FreeExprContext(econtext, true);
	for (uint32_t k = 0; k < spi_count; k++)
	{
		rtpg_expr_fast_destroy(&fast[k]);
		if (spi_plan[k] != NULL)
			SPI_freeplan(spi_plan[k]);
	}
	SPI_finish();
}

/**
 * Two raster MapAlgebra
 */
PG_FUNCTION_INFO_V1(RASTER_mapAlgebra2);
Datum
RASTER_mapAlgebra2(PG_FUNCTION_ARGS)
{
	const uint32_t set_count = 2;
	rt_pgraster *pgrast[2] = {NULL, NULL};
	int pgrastpos[2] = {-1, -1};
	rt_pgraster *pgrtn;
	rt_raster rast[2] = {NULL};
	int _isempty[2] = {0};
	uint32_t bandindex[2] = {0};
	rt_raster _rast[2] = {NULL};
	rt_band _band[2] = {NULL};
	int _hasnodata[2] = {0};
	double _nodataval[2] = {0};
	double _offset[4] = {0.};
	double _rastoffset[2][4] = {{0.}};
	int _haspixel[2] = {0};
	double _pixel[2] = {0};
	int _pos[2][2] = {{0}};
	uint16_t _dim[2][2] = {{0}};

	char *pixtypename = NULL;
	rt_pixtype pixtype = PT_END;
	char *extenttypename = NULL;
	rt_extenttype extenttype = ET_INTERSECTION;

	rt_raster raster = NULL;
	rt_band band = NULL;
	uint16_t dim[2] = {0};
	int haspixel = 0;
	double pixel = 0.;
	double nodataval = 0;
	double gt[6] = {0.};

	Oid calltype = InvalidOid;

	const uint32_t spi_count = 3;
	uint16_t spi_exprpos[3] = {4, 7, 8};
	uint32_t spi_argcount[3] = {0};
	char *expr = NULL;
	char *sql = NULL;
	SPIPlanPtr spi_plan[3] = {NULL};
	rtpg_expr_fast_plan fast[3] = {{0}};
	ExprContext *econtext = NULL;
	uint16_t spi_empty = 0;
	Oid *argtype = NULL;
	uint8_t argpos[3][8] = {{0}};
	char *argkw[] = {
	    "[rast1.x]", "[rast1.y]", "[rast1.val]", "[rast1]", "[rast2.x]", "[rast2.y]", "[rast2.val]", "[rast2]"};
	Datum values[ARGKWCOUNT];
	char nulls[ARGKWCOUNT];
	TupleDesc tupdesc;
	SPITupleTable *tuptable = NULL;
	HeapTuple tuple;
	Datum datum;
	bool isnull = FALSE;
	int hasargval[3] = {0};
	double argval[3] = {0.};
	bool hasnodatanodataval = false;
	double nodatanodataval = 0;
	bool isnodata = false;

	Oid ufc_noid = InvalidOid;
	FmgrInfo ufl_info;
	LOCAL_FCINFO(ufc_info, 4);

	int ufc_nullcount = 0;

	int idx = 0;
	uint32_t i = 0;
	uint32_t j = 0;
	uint32_t k = 0;
	uint32_t x = 0;
	uint32_t y = 0;
	int _x = 0;
	int _y = 0;
	int spi_result;
	int function_signature_error = 0;
	bool success = false;
	int len = 0;

	POSTGIS_RT_DEBUG(3, "Starting RASTER_mapAlgebra2");

	for (i = 0, j = 0; i < set_count; i++)
	{
		if (!PG_ARGISNULL(j))
		{
			pgrast[i] = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(j));
			pgrastpos[i] = j;
			j++;

			/* raster */
			rast[i] = rt_raster_deserialize(pgrast[i], FALSE);
			if (!rast[i])
			{
				for (k = 0; k <= i; k++)
				{
					if (k < i && rast[k] != NULL)
						rt_raster_destroy(rast[k]);
					if (pgrastpos[k] != -1)
						PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
				}
				elog(ERROR,
				     "RASTER_mapAlgebra2: Could not deserialize the %s raster",
				     i < 1 ? "first" : "second");
				PG_RETURN_NULL();
			}

			/* empty */
			_isempty[i] = rt_raster_is_empty(rast[i]);

			/* band index */
			if (!PG_ARGISNULL(j))
			{
				bandindex[i] = PG_GETARG_INT32(j);
			}
			j++;
		}
		else
		{
			_isempty[i] = 1;
			j += 2;
		}

		POSTGIS_RT_DEBUGF(3, "_isempty[%d] = %d", i, _isempty[i]);
	}

	/* both rasters are NULL */
	if (rast[0] == NULL && rast[1] == NULL)
	{
		elog(NOTICE, "The two rasters provided are NULL.  Returning NULL");
		for (k = 0; k < set_count; k++)
		{
			if (pgrastpos[k] != -1)
				PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
		}
		PG_RETURN_NULL();
	}

	/* both rasters are empty */
	if (_isempty[0] && _isempty[1])
	{
		elog(NOTICE, "The two rasters provided are empty.  Returning empty raster");

		raster = rt_raster_new(0, 0);
		if (raster == NULL)
		{
			for (k = 0; k < set_count; k++)
			{
				if (rast[k] != NULL)
					rt_raster_destroy(rast[k]);
				if (pgrastpos[k] != -1)
					PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
			}
			elog(ERROR, "RASTER_mapAlgebra2: Could not create empty raster");
			PG_RETURN_NULL();
		}
		rt_raster_set_scale(raster, 0, 0);

		pgrtn = rt_raster_serialize(raster);
		rt_raster_destroy(raster);
		if (!pgrtn)
			PG_RETURN_NULL();

		SET_VARSIZE(pgrtn, pgrtn->size);
		PG_RETURN_POINTER(pgrtn);
	}

	/* replace the empty or NULL raster with one matching the other */
	if ((rast[0] == NULL || _isempty[0]) || (rast[1] == NULL || _isempty[1]))
	{
		/* first raster is empty */
		if (rast[0] == NULL || _isempty[0])
		{
			i = 0;
			j = 1;
		}
		/* second raster is empty */
		else
		{
			i = 1;
			j = 0;
		}

		_rast[j] = rast[j];

		/* raster is empty, destroy it */
		if (_rast[i] != NULL)
			rt_raster_destroy(_rast[i]);

		_dim[i][0] = rt_raster_get_width(_rast[j]);
		_dim[i][1] = rt_raster_get_height(_rast[j]);
		_dim[j][0] = rt_raster_get_width(_rast[j]);
		_dim[j][1] = rt_raster_get_height(_rast[j]);

		_rast[i] = rt_raster_new(_dim[j][0], _dim[j][1]);
		if (_rast[i] == NULL)
		{
			rt_raster_destroy(_rast[j]);
			for (k = 0; k < set_count; k++)
			{
				if (pgrastpos[k] != -1)
					PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
			}
			elog(ERROR, "RASTER_mapAlgebra2: Could not create NODATA raster");
			PG_RETURN_NULL();
		}
		rt_raster_set_srid(_rast[i], rt_raster_get_srid(_rast[j]));

		rt_raster_get_geotransform_matrix(_rast[j], gt);
		rt_raster_set_geotransform_matrix(_rast[i], gt);
	}
	else
	{
		_rast[0] = rast[0];
		_dim[0][0] = rt_raster_get_width(_rast[0]);
		_dim[0][1] = rt_raster_get_height(_rast[0]);

		_rast[1] = rast[1];
		_dim[1][0] = rt_raster_get_width(_rast[1]);
		_dim[1][1] = rt_raster_get_height(_rast[1]);
	}

	/* SRID must match */
	/*
	if (rt_raster_get_srid(_rast[0]) != rt_raster_get_srid(_rast[1])) {
		elog(NOTICE, "The two rasters provided have different SRIDs.  Returning NULL");
		for (k = 0; k < set_count; k++) {
			if (_rast[k] != NULL)
				rt_raster_destroy(_rast[k]);
			if (pgrastpos[k] != -1)
				PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
		}
		PG_RETURN_NULL();
	}
	*/

	/* same alignment */
	if (!rt_raster_same_alignment(_rast[0], _rast[1], NULL))
	{
		elog(NOTICE, "The two rasters provided do not have the same alignment.  Returning NULL");
		for (k = 0; k < set_count; k++)
		{
			if (_rast[k] != NULL)
				rt_raster_destroy(_rast[k]);
			if (pgrastpos[k] != -1)
				PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
		}
		PG_RETURN_NULL();
	}

	/* pixel type */
	if (!PG_ARGISNULL(5))
	{
		pixtypename = text_to_cstring(PG_GETARG_TEXT_P(5));
		/* Get the pixel type index */
		pixtype = rt_pixtype_index_from_name(pixtypename);
		if (pixtype == PT_END)
		{
			for (k = 0; k < set_count; k++)
			{
				if (_rast[k] != NULL)
					rt_raster_destroy(_rast[k]);
				if (pgrastpos[k] != -1)
					PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
			}
			elog(ERROR, "RASTER_mapAlgebra2: Invalid pixel type: %s", pixtypename);
			PG_RETURN_NULL();
		}
	}

	/* extent type */
	if (!PG_ARGISNULL(6))
	{
		extenttypename = rtpg_strtoupper(rtpg_trim(text_to_cstring(PG_GETARG_TEXT_P(6))));
		extenttype = rt_util_extent_type(extenttypename);
	}
	POSTGIS_RT_DEBUGF(3, "extenttype: %d %s", extenttype, extenttypename);

	/* computed raster from extent type */
	success = rt_raster_from_two_rasters(_rast[0], _rast[1], extenttype, &raster, _offset);
	if (!success)
	{
		for (k = 0; k < set_count; k++)
		{
			if (_rast[k] != NULL)
				rt_raster_destroy(_rast[k]);
			if (pgrastpos[k] != -1)
				PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
		}
		elog(ERROR, "RASTER_mapAlgebra2: Could not get output raster of correct extent");
		PG_RETURN_NULL();
	}

	/* copy offsets */
	_rastoffset[0][0] = _offset[0];
	_rastoffset[0][1] = _offset[1];
	_rastoffset[1][0] = _offset[2];
	_rastoffset[1][1] = _offset[3];

	/* get output raster dimensions */
	dim[0] = rt_raster_get_width(raster);
	dim[1] = rt_raster_get_height(raster);

	i = 2;
	/* handle special cases for extent */
	switch (extenttype)
	{
	case ET_FIRST:
		i = 0;
		FALLTHROUGH;

	case ET_SECOND:
		if (i > 1)
			i = 1;

		if (_isempty[i] && ((extenttype == ET_FIRST && i == 0) || (extenttype == ET_SECOND && i == 1)))
		{
			elog(NOTICE, "The %s raster is NULL.  Returning NULL", (i != 1 ? "FIRST" : "SECOND"));
			for (k = 0; k < set_count; k++)
			{
				if (_rast[k] != NULL)
					rt_raster_destroy(_rast[k]);
				if (pgrastpos[k] != -1)
					PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
			}
			rt_raster_destroy(raster);
			PG_RETURN_NULL();
		}

		/* specified band not found */
		if (!rt_raster_has_band(_rast[i], bandindex[i] - 1))
		{
			elog(
			    NOTICE,
			    "The %s raster does not have the band at index %d.  Returning no band raster of correct extent",
			    (i != 1 ? "FIRST" : "SECOND"),
			    bandindex[i]);

			for (k = 0; k < set_count; k++)
			{
				if (_rast[k] != NULL)
					rt_raster_destroy(_rast[k]);
				if (pgrastpos[k] != -1)
					PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
			}

			pgrtn = rt_raster_serialize(raster);
			rt_raster_destroy(raster);
			if (!pgrtn)
				PG_RETURN_NULL();

			SET_VARSIZE(pgrtn, pgrtn->size);
			PG_RETURN_POINTER(pgrtn);
		}
		break;
	case ET_UNION:
		break;
	case ET_INTERSECTION:
		/* no intersection */
		if (_isempty[0] || _isempty[1] || !dim[0] || !dim[1])
		{
			elog(NOTICE, "The two rasters provided have no intersection.  Returning no band raster");

			/* raster has dimension, replace with no band raster */
			if (dim[0] || dim[1])
			{
				rt_raster_destroy(raster);

				raster = rt_raster_new(0, 0);
				if (raster == NULL)
				{
					for (k = 0; k < set_count; k++)
					{
						if (_rast[k] != NULL)
							rt_raster_destroy(_rast[k]);
						if (pgrastpos[k] != -1)
							PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
					}
					elog(ERROR, "RASTER_mapAlgebra2: Could not create no band raster");
					PG_RETURN_NULL();
				}

				rt_raster_set_scale(raster, 0, 0);
				rt_raster_set_srid(raster, rt_raster_get_srid(_rast[0]));
			}

			for (k = 0; k < set_count; k++)
			{
				if (_rast[k] != NULL)
					rt_raster_destroy(_rast[k]);
				if (pgrastpos[k] != -1)
					PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
			}

			pgrtn = rt_raster_serialize(raster);
			rt_raster_destroy(raster);
			if (!pgrtn)
				PG_RETURN_NULL();

			SET_VARSIZE(pgrtn, pgrtn->size);
			PG_RETURN_POINTER(pgrtn);
		}
		break;
	case ET_LAST:
	case ET_CUSTOM:
		for (k = 0; k < set_count; k++)
		{
			if (_rast[k] != NULL)
				rt_raster_destroy(_rast[k]);
			if (pgrastpos[k] != -1)
				PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
		}
		elog(ERROR, "RASTER_mapAlgebra2: ET_LAST and ET_CUSTOM are not implemented");
		PG_RETURN_NULL();
		break;
	}

	/* neither raster provides the specified band */
	/* an empty raster never does, so it counts as missing here */
	if ((_isempty[0] || !rt_raster_has_band(_rast[0], bandindex[0] - 1)) &&
	    (_isempty[1] || !rt_raster_has_band(_rast[1], bandindex[1] - 1)))
	{
		elog(
		    NOTICE,
		    "The two rasters provided do not have the respectively specified band indices.  Returning no band raster of correct extent");

		for (k = 0; k < set_count; k++)
		{
			if (_rast[k] != NULL)
				rt_raster_destroy(_rast[k]);
			if (pgrastpos[k] != -1)
				PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
		}

		pgrtn = rt_raster_serialize(raster);
		rt_raster_destroy(raster);
		if (!pgrtn)
			PG_RETURN_NULL();

		SET_VARSIZE(pgrtn, pgrtn->size);
		PG_RETURN_POINTER(pgrtn);
	}

	/* get bands */
	for (i = 0; i < set_count; i++)
	{
		if (_isempty[i] || !rt_raster_has_band(_rast[i], bandindex[i] - 1))
		{
			_hasnodata[i] = 1;
			_nodataval[i] = 0;

			continue;
		}

		_band[i] = rt_raster_get_band(_rast[i], bandindex[i] - 1);
		if (_band[i] == NULL)
		{
			for (k = 0; k < set_count; k++)
			{
				if (_rast[k] != NULL)
					rt_raster_destroy(_rast[k]);
				if (pgrastpos[k] != -1)
					PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
			}
			rt_raster_destroy(raster);
			elog(ERROR,
			     "RASTER_mapAlgebra2: Could not get band %d of the %s raster",
			     bandindex[i],
			     (i < 1 ? "FIRST" : "SECOND"));
			PG_RETURN_NULL();
		}

		_hasnodata[i] = rt_band_get_hasnodata_flag(_band[i]);
		if (_hasnodata[i])
			rt_band_get_nodata(_band[i], &(_nodataval[i]));
	}

	/* pixtype is PT_END, get pixtype based upon extent */
	if (pixtype == PT_END)
	{
		if (_band[0] == NULL ||
		    (_band[1] != NULL && ((extenttype == ET_SECOND && !_isempty[1]) || _isempty[0])))
			pixtype = rt_band_get_pixtype(_band[1]);
		else
			pixtype = rt_band_get_pixtype(_band[0]);
	}

	/* nodata value for new band */
	if (extenttype == ET_SECOND && !_isempty[1] && _hasnodata[1])
	{
		nodataval = _nodataval[1];
	}
	else if (!_isempty[0] && _hasnodata[0])
	{
		nodataval = _nodataval[0];
	}
	else if (!_isempty[1] && _hasnodata[1])
	{
		nodataval = _nodataval[1];
	}
	else
	{
		elog(
		    NOTICE,
		    "Neither raster provided has a NODATA value for the specified band indices.  NODATA value set to minimum possible for %s",
		    rt_pixtype_name(pixtype));
		nodataval = rt_pixtype_get_min_value(pixtype);
	}

	/* Add the output band; rt_raster_generate_new_band raises on failure. */
	rt_raster_generate_new_band(raster, pixtype, nodataval, 1, nodataval, 0);

	/* get output band */
	band = rt_raster_get_band(raster, 0);
	if (band == NULL)
	{
		for (k = 0; k < set_count; k++)
		{
			if (_rast[k] != NULL)
				rt_raster_destroy(_rast[k]);
			if (pgrastpos[k] != -1)
				PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
		}
		rt_raster_destroy(raster);
		elog(ERROR, "RASTER_mapAlgebra2: Could not get newly added band of output raster");
		PG_RETURN_NULL();
	}

	POSTGIS_RT_DEBUGF(4,
			  "offsets = (%d, %d, %d, %d)",
			  (int)_rastoffset[0][0],
			  (int)_rastoffset[0][1],
			  (int)_rastoffset[1][0],
			  (int)_rastoffset[1][1]);

	POSTGIS_RT_DEBUGF(4,
			  "metadata = (%f, %f, %d, %d, %f, %f, %f, %f, %d)",
			  rt_raster_get_x_offset(raster),
			  rt_raster_get_y_offset(raster),
			  rt_raster_get_width(raster),
			  rt_raster_get_height(raster),
			  rt_raster_get_x_scale(raster),
			  rt_raster_get_y_scale(raster),
			  rt_raster_get_x_skew(raster),
			  rt_raster_get_y_skew(raster),
			  rt_raster_get_srid(raster));

	/*
		determine who called this function
		Arg 4 will either be text or regprocedure
	*/
	POSTGIS_RT_DEBUG(3, "checking parameter type for arg 4");
	calltype = get_fn_expr_argtype(fcinfo->flinfo, 4);

	switch (calltype)
	{
	case TEXTOID: {
		POSTGIS_RT_DEBUG(3, "arg 4 is \"expression\"!");

		/* connect SPI */
		if (SPI_connect() != SPI_OK_CONNECT)
		{
			for (k = 0; k < set_count; k++)
			{
				if (_rast[k] != NULL)
					rt_raster_destroy(_rast[k]);
				if (pgrastpos[k] != -1)
					PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
			}
			rt_raster_destroy(raster);
			elog(ERROR, "RASTER_mapAlgebra2: Could not connect to the SPI manager");
			PG_RETURN_NULL();
		}

		/* reset hasargval */
		memset(hasargval, 0, sizeof(int) * spi_count);

		/*
			process expressions

			spi_exprpos elements are:
				4 - expression => spi_plan[0]
				7 - nodata1expr => spi_plan[1]
				8 - nodata2expr => spi_plan[2]
		*/
		for (i = 0; i < spi_count; i++)
		{
			if (!PG_ARGISNULL(spi_exprpos[i]))
			{
				char *tmp = NULL;
				char place[5] = "$1";
				expr = text_to_cstring(PG_GETARG_TEXT_P(spi_exprpos[i]));
				POSTGIS_RT_DEBUGF(3, "raw expr #%d: %s", i, expr);

				for (j = 0, k = 1; j < ARGKWCOUNT; j++)
				{
					/* attempt to replace keyword with placeholder */
					len = 0;
					tmp = rtpg_strreplace(expr, argkw[j], place, &len);
					pfree(expr);
					expr = tmp;

					if (len)
					{
						spi_argcount[i]++;
						argpos[i][j] = k++;

						sprintf(place, "$%u", k);
					}
					else
						argpos[i][j] = 0;
				}

				len = strlen("SELECT (") + strlen(expr) + strlen(")::double precision");
				sql = (char *)palloc(len + 1);
				if (sql == NULL)
				{

					rtpg_mapalgebra2_free_spi(spi_plan, fast, spi_count, econtext);

					for (k = 0; k < set_count; k++)
					{
						if (_rast[k] != NULL)
							rt_raster_destroy(_rast[k]);
						if (pgrastpos[k] != -1)
							PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
					}
					rt_raster_destroy(raster);

					elog(
					    ERROR,
					    "RASTER_mapAlgebra2: Could not allocate memory for expression parameter %d",
					    spi_exprpos[i]);
					PG_RETURN_NULL();
				}

				memcpy(sql, "SELECT (", strlen("SELECT ("));
				memcpy(sql + strlen("SELECT ("), expr, strlen(expr));
				memcpy(sql + strlen("SELECT (") + strlen(expr),
				       ")::double precision",
				       strlen(")::double precision"));
				sql[len] = '\0';

				POSTGIS_RT_DEBUGF(3, "sql #%d: %s", i, sql);

				/* create prepared plan */
				if (spi_argcount[i])
				{
					argtype = (Oid *)palloc(spi_argcount[i] * sizeof(Oid));
					if (argtype == NULL)
					{

						pfree(sql);
						rtpg_mapalgebra2_free_spi(spi_plan, fast, spi_count, econtext);

						for (k = 0; k < set_count; k++)
						{
							if (_rast[k] != NULL)
								rt_raster_destroy(_rast[k]);
							if (pgrastpos[k] != -1)
								PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
						}
						rt_raster_destroy(raster);

						elog(
						    ERROR,
						    "RASTER_mapAlgebra2: Could not allocate memory for prepared plan argtypes of expression parameter %d",
						    spi_exprpos[i]);
						PG_RETURN_NULL();
					}

					/* specify datatypes of parameters */
					for (j = 0, k = 0; j < ARGKWCOUNT; j++)
					{
						if (argpos[i][j] < 1)
							continue;

						/* positions are INT4 */
						if ((strstr(argkw[j], "[rast1.x]") != NULL) ||
						    (strstr(argkw[j], "[rast1.y]") != NULL) ||
						    (strstr(argkw[j], "[rast2.x]") != NULL) ||
						    (strstr(argkw[j], "[rast2.y]") != NULL))
						{
							argtype[k] = INT4OID;
						}
						/* everything else is FLOAT8 */
						else
						{
							argtype[k] = FLOAT8OID;
						}

						k++;
					}

					spi_plan[i] = SPI_prepare(sql, spi_argcount[i], argtype);

					if (spi_plan[i] == NULL)
					{

						pfree(argtype);
						pfree(sql);
						rtpg_mapalgebra2_free_spi(spi_plan, fast, spi_count, econtext);

						for (k = 0; k < set_count; k++)
						{
							if (_rast[k] != NULL)
								rt_raster_destroy(_rast[k]);
							if (pgrastpos[k] != -1)
								PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
						}
						rt_raster_destroy(raster);

						elog(
						    ERROR,
						    "RASTER_mapAlgebra2: Could not create prepared plan of expression parameter %d",
						    spi_exprpos[i]);
						PG_RETURN_NULL();
					}

					if (rtpg_expr_fast_init(spi_plan[i], spi_argcount[i], argtype, &fast[i]) &&
					    econtext == NULL)
						econtext = CreateStandaloneExprContext();
					pfree(argtype);
				}
				/* no args, just execute query */
				else
				{
					spi_result = SPI_execute(sql, TRUE, 0);
					if (spi_result != SPI_OK_SELECT || !SPI_tuptable || SPI_processed != 1)
					{

						pfree(sql);
						rtpg_mapalgebra2_free_spi(spi_plan, fast, spi_count, econtext);

						for (k = 0; k < set_count; k++)
						{
							if (_rast[k] != NULL)
								rt_raster_destroy(_rast[k]);
							if (pgrastpos[k] != -1)
								PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
						}
						rt_raster_destroy(raster);

						elog(ERROR,
						     "RASTER_mapAlgebra2: Could not evaluate expression parameter %d",
						     spi_exprpos[i]);
						PG_RETURN_NULL();
					}

					/* get output of prepared plan */
					tupdesc = SPI_tuptable->tupdesc;
					tuptable = SPI_tuptable;
					tuple = tuptable->vals[0];

					datum = SPI_getbinval(tuple, tupdesc, 1, &isnull);
					if (SPI_result == SPI_ERROR_NOATTRIBUTE)
					{

						pfree(sql);
						if (SPI_tuptable)
							SPI_freetuptable(tuptable);
						rtpg_mapalgebra2_free_spi(spi_plan, fast, spi_count, econtext);

						for (k = 0; k < set_count; k++)
						{
							if (_rast[k] != NULL)
								rt_raster_destroy(_rast[k]);
							if (pgrastpos[k] != -1)
								PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
						}
						rt_raster_destroy(raster);

						elog(
						    ERROR,
						    "RASTER_mapAlgebra2: Could not get result of expression parameter %d",
						    spi_exprpos[i]);
						PG_RETURN_NULL();
					}

					if (!isnull)
					{
						hasargval[i] = 1;
						argval[i] = DatumGetFloat8(datum);
					}

					if (SPI_tuptable)
						SPI_freetuptable(tuptable);
				}

				pfree(sql);
			}
			else
				spi_empty++;
		}

		/* nodatanodataval */
		if (!PG_ARGISNULL(9))
		{
			hasnodatanodataval = true;
			nodatanodataval = PG_GETARG_FLOAT8(9);
		}
		else
			hasnodatanodataval = false;
		break;
	}
	case REGPROCEDUREOID: {
		POSTGIS_RT_DEBUG(3, "arg 4 is \"userfunction\"!");
		if (!PG_ARGISNULL(4))
		{

			ufc_nullcount = 0;
			ufc_noid = PG_GETARG_OID(4);

			/* get function info */
			fmgr_info(ufc_noid, &ufl_info);

			/* function cannot return set */
			function_signature_error = 0;
			if (ufl_info.fn_retset)
			{
				function_signature_error = 1;
			}
			/* function should have correct # of args */
			else if (ufl_info.fn_nargs < 3 || ufl_info.fn_nargs > 4)
			{
				function_signature_error = 2;
			}

			/*
				TODO: consider adding checks of the userfunction parameters
					should be able to use get_fn_expr_argtype() of fmgr.c
			*/

			if (function_signature_error > 0)
			{
				for (k = 0; k < set_count; k++)
				{
					if (_rast[k] != NULL)
						rt_raster_destroy(_rast[k]);
					if (pgrastpos[k] != -1)
						PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
				}
				rt_raster_destroy(raster);

				if (function_signature_error > 1)
					elog(
					    ERROR,
					    "RASTER_mapAlgebra2: Function provided must have three or four input parameters");
				else
					elog(
					    ERROR,
					    "RASTER_mapAlgebra2: Function provided must return double precision not resultset");
				PG_RETURN_NULL();
			}

			{
				const Oid expected3[3] = {FLOAT8OID, FLOAT8OID, TEXTARRAYOID};
				const Oid expected4[4] = {FLOAT8OID, FLOAT8OID, INT4ARRAYOID, TEXTARRAYOID};
				rtpg_assert_callback("RASTER_mapAlgebra2",
						     ufc_noid,
						     FLOAT8OID,
						     ufl_info.fn_nargs,
						     ufl_info.fn_nargs == 3 ? expected3 : expected4);
			}
			if (func_volatile(ufc_noid) == 'v')
			{
				elog(
				    NOTICE,
				    "Function provided is VOLATILE. Unless required and for best performance, function should be IMMUTABLE or STABLE");
			}

			/* prep function call data */
			InitFunctionCallInfoData(*ufc_info, &ufl_info, ufl_info.fn_nargs, InvalidOid, NULL, NULL);
			ufc_info->args[0].isnull = FALSE;
			ufc_info->args[1].isnull = FALSE;
			ufc_info->args[2].isnull = FALSE;
			if (ufl_info.fn_nargs == 4)
				ufc_info->args[3].isnull = FALSE;

			if (ufl_info.fn_nargs != 4)
				k = 2;
			else
				k = 3;
			if (!PG_ARGISNULL(7))
			{
				ufc_info->args[k].value = PG_GETARG_DATUM(7);
			}
			else
			{
				ufc_info->args[k].value = (Datum)NULL;
				ufc_info->args[k].isnull = TRUE;
				ufc_nullcount++;
			}
		}
		break;
	}
	default:
		for (k = 0; k < set_count; k++)
		{
			if (_rast[k] != NULL)
				rt_raster_destroy(_rast[k]);
			if (pgrastpos[k] != -1)
				PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
		}
		rt_raster_destroy(raster);
		elog(ERROR, "RASTER_mapAlgebra2: Invalid data type for expression or userfunction");
		PG_RETURN_NULL();
		break;
	}

	/* loop over pixels */
	/* if any expression present, run */
	if (((calltype == TEXTOID) && ((spi_empty != spi_count) || hasnodatanodataval)) ||
	    ((calltype == REGPROCEDUREOID) && (ufc_noid != InvalidOid)))
	{
		for (x = 0; x < dim[0]; x++)
		{
			for (y = 0; y < dim[1]; y++)
			{

				/* get pixel from each raster */
				for (i = 0; i < set_count; i++)
				{
					_haspixel[i] = 0;
					_pixel[i] = 0;

					/* row/column */
					_x = (int)x - (int)_rastoffset[i][0];
					_y = (int)y - (int)_rastoffset[i][1];

					/* store _x and _y in 1-based */
					_pos[i][0] = _x + 1;
					_pos[i][1] = _y + 1;

					/* get pixel value */
					if (_band[i] == NULL)
					{
						if (!_hasnodata[i])
						{
							_haspixel[i] = 1;
							_pixel[i] = _nodataval[i];
						}
					}
					else if (!_isempty[i] && (_x >= 0 && _x < _dim[i][0]) &&
						 (_y >= 0 && _y < _dim[i][1]))
					{
						if (!rt_band_get_pixel(_band[i], _x, _y, &(_pixel[i]), &isnodata))
						{

							if (calltype == TEXTOID)
								rtpg_mapalgebra2_free_spi(
								    spi_plan, fast, spi_count, econtext);

							for (k = 0; k < set_count; k++)
							{
								if (_rast[k] != NULL)
									rt_raster_destroy(_rast[k]);
								if (pgrastpos[k] != -1)
									PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
							}
							rt_raster_destroy(raster);

							elog(ERROR,
							     "RASTER_mapAlgebra2: Could not get pixel of %s raster",
							     (i < 1 ? "FIRST" : "SECOND"));
							PG_RETURN_NULL();
						}

						if (!_hasnodata[i] || !isnodata)
							_haspixel[i] = 1;
					}

					POSTGIS_RT_DEBUGF(
					    5, "pixel r%d(%d, %d) = %d, %f", i, _x, _y, _haspixel[i], _pixel[i]);
				}

				haspixel = 0;

				switch (calltype)
				{
				case TEXTOID: {
					/* which prepared plan to use? */
					/* !pixel0 && !pixel1 */
					/* use nodatanodataval */
					if (!_haspixel[0] && !_haspixel[1])
						i = 3;
					/* pixel0 && !pixel1 */
					/* run spi_plan[2] (nodata2expr) */
					else if (_haspixel[0] && !_haspixel[1])
						i = 2;
					/* !pixel0 && pixel1 */
					/* run spi_plan[1] (nodata1expr) */
					else if (!_haspixel[0] && _haspixel[1])
						i = 1;
					/* pixel0 && pixel1 */
					/* run spi_plan[0] (expression) */
					else
						i = 0;

					/* process values */
					if (i == 3)
					{
						if (hasnodatanodataval)
						{
							haspixel = 1;
							pixel = nodatanodataval;
						}
					}
					/* has an evaluated value */
					else if (hasargval[i])
					{
						haspixel = 1;
						pixel = argval[i];
					}
					/* prepared plan exists */
					else if (spi_plan[i] != NULL)
					{
						POSTGIS_RT_DEBUGF(4, "Using prepared plan: %d", i);

						/* reset values to (Datum) 0 and nulls to ' ' */
						memset(values, 0, sizeof(Datum) * ARGKWCOUNT);
						memset(nulls, ' ', sizeof(char) * ARGKWCOUNT);

						/* expression has argument(s) */
						if (spi_argcount[i])
						{
							/* set values and nulls */
							for (j = 0; j < ARGKWCOUNT; j++)
							{
								idx = argpos[i][j];
								if (idx < 1)
									continue;
								idx--; /* 1-based becomes 0-based */

								if (strstr(argkw[j], "[rast1.x]") != NULL)
								{
									values[idx] = Int32GetDatum(_pos[0][0]);
								}
								else if (strstr(argkw[j], "[rast1.y]") != NULL)
								{
									values[idx] = Int32GetDatum(_pos[0][1]);
								}
								else if ((strstr(argkw[j], "[rast1.val]") != NULL) ||
									 (strstr(argkw[j], "[rast1]") != NULL))
								{
									if (_isempty[0] || !_haspixel[0])
										nulls[idx] = 'n';
									else
										values[idx] = Float8GetDatum(_pixel[0]);
								}
								else if (strstr(argkw[j], "[rast2.x]") != NULL)
								{
									values[idx] = Int32GetDatum(_pos[1][0]);
								}
								else if (strstr(argkw[j], "[rast2.y]") != NULL)
								{
									values[idx] = Int32GetDatum(_pos[1][1]);
								}
								else if ((strstr(argkw[j], "[rast2.val]") != NULL) ||
									 (strstr(argkw[j], "[rast2]") != NULL))
								{
									if (_isempty[1] || !_haspixel[1])
										nulls[idx] = 'n';
									else
										values[idx] = Float8GetDatum(_pixel[1]);
								}
							}
						}

						if (!rtpg_expr_eval(spi_plan[i],
								    &fast[i],
								    econtext,
								    values,
								    nulls,
								    spi_argcount[i],
								    &pixel,
								    &isnull,
								    "RASTER_mapAlgebra2",
								    i))
						{
							rtpg_mapalgebra2_free_spi(spi_plan, fast, spi_count, econtext);

							for (k = 0; k < set_count; k++)
							{
								if (_rast[k] != NULL)
									rt_raster_destroy(_rast[k]);
								if (pgrastpos[k] != -1)
									PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
							}
							rt_raster_destroy(raster);

							elog(
							    ERROR,
							    "RASTER_mapAlgebra2: Unexpected error when running prepared statement %d",
							    i);
							PG_RETURN_NULL();
						}

						if (!isnull)
							haspixel = 1;
					}
				}
				break;
				case REGPROCEDUREOID: {
					Datum d[4];
					ArrayType *a;

					/* build fcnarg */
					for (i = 0; i < set_count; i++)
					{
						ufc_info->args[i].value = Float8GetDatum(_pixel[i]);
						if (_haspixel[i])
						{
							ufc_info->args[i].isnull = FALSE;
							ufc_nullcount--;
						}
						else
						{
							ufc_info->args[i].isnull = TRUE;
							ufc_nullcount++;
						}
					}

					/* function is strict and null parameter is passed */
					/* http://archives.postgresql.org/pgsql-general/2011-11/msg00424.php */
					if (ufl_info.fn_strict && ufc_nullcount)
						break;

					/* 4 parameters, add position */
					if (ufl_info.fn_nargs == 4)
					{
						/* Datum of 4 element array */
						/* array is (x1, y1, x2, y2) */
						for (i = 0; i < set_count; i++)
						{
							if (i < 1)
							{
								d[0] = Int32GetDatum(_pos[i][0]);
								d[1] = Int32GetDatum(_pos[i][1]);
							}
							else
							{
								d[2] = Int32GetDatum(_pos[i][0]);
								d[3] = Int32GetDatum(_pos[i][1]);
							}
						}

						a = construct_array(d, 4, INT4OID, sizeof(int32), true, 'i');
						ufc_info->args[2].value = PointerGetDatum(a);
						ufc_info->args[2].isnull = FALSE;
					}

					datum = FunctionCallInvoke(ufc_info);

					/* result is not null*/
					if (!ufc_info->isnull)
					{
						haspixel = 1;
						pixel = DatumGetFloat8(datum);
					}
				}
				break;
				}

				/* burn pixel if haspixel != 0 */
				if (haspixel)
					rt_band_set_pixel(band, x, y, pixel, NULL);

				POSTGIS_RT_DEBUGF(5, "(x, y, val) = (%d, %d, %f)", x, y, haspixel ? pixel : nodataval);

			} /* y: height */
		} /* x: width */
	}

	/* CLEANUP */
	if (calltype == TEXTOID)
		rtpg_mapalgebra2_free_spi(spi_plan, fast, spi_count, econtext);

	for (k = 0; k < set_count; k++)
	{
		if (_rast[k] != NULL)
			rt_raster_destroy(_rast[k]);
		if (pgrastpos[k] != -1)
			PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
	}

	pgrtn = rt_raster_serialize(raster);
	rt_raster_destroy(raster);
	if (!pgrtn)
		PG_RETURN_NULL();

	POSTGIS_RT_DEBUG(3, "Finished RASTER_mapAlgebra2");

	SET_VARSIZE(pgrtn, pgrtn->size);
	PG_RETURN_POINTER(pgrtn);
}

static Datum
rtpg_finish_raster(FunctionCallInfo fcinfo, rt_raster out_rast)
{
	rt_pgraster *result = rt_raster_serialize(out_rast);

	rt_raster_destroy_with_bands(out_rast);
	if (!result)
		PG_RETURN_NULL();
	SET_VARSIZE(result, result->size);
	PG_RETURN_POINTER(result);
}

static inline bool
rtpg_split_kv_option(char *opt, char **key_out, char **val_out)
{
	char *eq = strchr(opt, '=');

	if (!eq || strchr(eq + 1, '='))
		return false;
	*eq = '\0';
	*key_out = rtpg_trim(opt);
	*val_out = rtpg_trim(eq + 1);
	return true;
}

/* Prepare src/dst single-band raster objects; returns false with early_return_out set if done. */
static bool
rtpg_prepare_band_filter(FunctionCallInfo fcinfo,
			 const char *caller,
			 int32_t nband,
			 rt_pixtype *pixtype_io,
			 bool copy_nodata,
			 rt_pgraster **pgraster_out,
			 rt_raster *src_rast_out,
			 rt_raster *out_rast_out,
			 rt_band *src_band_out,
			 rt_band *dst_band_out,
			 Datum *early_return_out)
{
	rt_pgraster *pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));
	rt_raster raster = rt_raster_deserialize(pgraster, FALSE), out_rast;
	rt_band src_band;
	rt_pixtype pixtype = *pixtype_io;
	int hasnodata = 0, band_idx;
	double nodataval;
	size_t bytes = 0;

	if (!raster)
		elog(ERROR, "%s: Could not deserialize raster", caller);
	if (rt_raster_is_empty(raster) || !rt_raster_has_band(raster, nband - 1))
	{
		elog(NOTICE,
		     rt_raster_is_empty(raster)
			 ? "All input rasters are empty. Returning empty raster"
			 : "All input rasters do not have bands at indicated indexes. Returning empty raster");
		rt_raster_destroy_with_bands(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		if (!(out_rast = rt_raster_new(0, 0)))
			elog(ERROR, "%s: Could not create empty raster", caller);
		*early_return_out = rtpg_finish_raster(fcinfo, out_rast);
		return false;
	}

	src_band = rt_raster_get_band(raster, nband - 1);
	if (pixtype == PT_END)
		pixtype = rt_band_get_pixtype(src_band);
	*pixtype_io = pixtype;
	if (!copy_nodata)
		nodataval = rt_pixtype_get_min_value(pixtype);
	else if ((hasnodata = rt_band_get_hasnodata_flag(src_band)))
		rt_band_get_nodata(src_band, &nodataval);
	else
		nodataval = rt_band_get_min_value(src_band);

	if (!rt_band_data_size(caller,
			       rt_raster_get_width(raster),
			       rt_raster_get_height(raster),
			       rt_pixtype_size_for(caller, pixtype),
			       MaxAllocSize,
			       &bytes))
	{
		rt_raster_destroy_with_bands(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		fcinfo->isnull = true;
		*early_return_out = (Datum)0;
		return false;
	}
	if (!(out_rast = rt_raster_clone(raster, 0)) ||
	    (band_idx = rt_raster_generate_new_band(out_rast, pixtype, nodataval, hasnodata, nodataval, 0)) < 0)
	{
		if (out_rast)
			rt_raster_destroy_with_bands(out_rast);
		rt_raster_destroy_with_bands(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "%s: Could not allocate output band", caller);
	}

	*pgraster_out = pgraster;
	*src_rast_out = raster;
	*out_rast_out = out_rast;
	*src_band_out = src_band;
	*dst_band_out = rt_raster_get_band(out_rast, band_idx);
	return true;
}

PG_FUNCTION_INFO_V1(RASTER_convolution);
Datum
RASTER_convolution(PG_FUNCTION_ARGS)
{
	ArrayType *matrix;
	uint16_t kwidth = 0, kheight = 0;
	double *kvals = NULL;
	bool *knulls = NULL;
	int32_t nband;
	rt_pixtype pixtype = PT_END;
	bool normalize = PG_NARGS() > 4 && !PG_ARGISNULL(4) && PG_GETARG_BOOL(4);
	rt_pgraster *pgraster;
	rt_raster raster, out_rast;
	rt_band src_band, dst_band;
	Datum early;

	if (PG_ARGISNULL(0) || PG_ARGISNULL(2))
		PG_RETURN_NULL();

	matrix = PG_GETARG_ARRAYTYPE_P(2);
	rtpg_parse_mask_array(matrix, "ST_Convolution", true, true, &kwidth, &kheight, &kvals, &knulls);
	PG_FREE_IF_COPY(matrix, 2);

	if (PG_ARGISNULL(1))
	{
		elog(NOTICE, "Band number is NULL. Assuming nband = 1");
		nband = 1;
	}
	else
		nband = PG_GETARG_INT32(1);
	if (nband < 1)
		elog(ERROR, "ST_Convolution: Band number must be greater than zero (1-based)");

	if (!PG_ARGISNULL(3))
	{
		char *pixtypename = text_to_cstring(PG_GETARG_TEXT_P(3));

		pixtype = rt_pixtype_index_from_name(pixtypename);
		pfree(pixtypename);
		if (pixtype == PT_END)
			elog(ERROR, "ST_Convolution: Invalid pixel type");
	}

	if (!rtpg_prepare_band_filter(fcinfo,
				      "ST_Convolution",
				      nband,
				      &pixtype,
				      true,
				      &pgraster,
				      &raster,
				      &out_rast,
				      &src_band,
				      &dst_band,
				      &early))
	{
		pfree(kvals);
		pfree(knulls);
		return early;
	}

	if (!rt_band_convolve(src_band, dst_band, kvals, NULL, knulls, kwidth, kheight, false, normalize))
	{
		rt_raster_destroy_with_bands(out_rast);
		rt_raster_destroy_with_bands(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		pfree(kvals);
		pfree(knulls);
		CHECK_FOR_INTERRUPTS();
		elog(ERROR, "ST_Convolution: Could not convolve raster band");
	}

	pfree(kvals);
	pfree(knulls);
	rt_raster_destroy_with_bands(raster);
	PG_FREE_IF_COPY(pgraster, 0);
	return rtpg_finish_raster(fcinfo, out_rast);
}

PG_FUNCTION_INFO_V1(RASTER_blur);
Datum
RASTER_blur(PG_FUNCTION_ARGS)
{
	double sigma;
	uint32_t radius, eff_radius = 0, max_span;
	double auto_r;
	uint16_t bands, width, height, klen;
	double inv_2var, wsum = 1.0, nodata = get_float8_nan();
	double *raw, *kernel;
	rt_pgraster *pgraster;
	rt_raster raster, out_rast;
	size_t bytes = 0;

	sigma = PG_GETARG_FLOAT8(1);
	if (!isfinite(sigma) || sigma <= 0.0)
		ereport(
		    ERROR,
		    (errcode(ERRCODE_INVALID_PARAMETER_VALUE), errmsg("Sigma must be finite and greater than zero")));

	pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));
	if (!(raster = rt_raster_deserialize(pgraster, FALSE)))
		elog(ERROR, "ST_Blur: Could not deserialize raster");
	width = rt_raster_get_width(raster);
	height = rt_raster_get_height(raster);
	bands = rt_raster_get_num_bands(raster);

	max_span = width > height ? width : height;
	max_span = max_span > 1U ? max_span - 1U : 1U;
	auto_r = ceil(3.0 * sigma);
	radius = (!isfinite(auto_r) || auto_r >= (double)max_span) ? max_span : (uint32_t)(auto_r < 1.0 ? 1.0 : auto_r);
	if (radius > (UINT16_MAX - 1U) / 2U)
	{
		rt_raster_destroy_with_bands(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		ereport(
		    ERROR,
		    (errcode(ERRCODE_PROGRAM_LIMIT_EXCEEDED),
		     errmsg("ST_Blur: Sigma is too large; required kernel radius exceeds %d", (UINT16_MAX - 1) / 2)));
	}

	if (bands && !rt_band_data_size("ST_Blur", width, height, sizeof(double), MaxAllocSize, &bytes))
	{
		rt_raster_destroy_with_bands(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		PG_RETURN_NULL();
	}

	inv_2var = (0.5 / sigma) / sigma;
	raw = palloc((size_t)(radius + 1U) * sizeof(*raw));
	raw[0] = 1.0;
	for (uint32_t d = 1; d <= radius; d++)
	{
		double w = exp(-((double)d * (double)d) * inv_2var);

		if (w == 0.0)
			break;
		raw[d] = w;
		wsum += 2.0 * w;
		eff_radius = d;
	}
	klen = (uint16_t)(2U * eff_radius + 1U);
	kernel = palloc((size_t)klen * sizeof(*kernel));
	kernel[eff_radius] = raw[0] / wsum;
	for (uint32_t d = 1; d <= eff_radius; d++)
		kernel[eff_radius - d] = kernel[eff_radius + d] = raw[d] / wsum;
	pfree(raw);

	if (!(out_rast = rt_raster_clone(raster, 0)))
		elog(ERROR, "ST_Blur: Could not allocate output raster");
	for (uint16_t i = 0; i < bands; i++)
	{
		int band_idx = rt_raster_generate_new_band(out_rast, PT_64BF, nodata, 1, nodata, i);
		rt_band filtered = band_idx >= 0 ? rt_raster_get_band(out_rast, band_idx) : NULL;

		if (!filtered)
			elog(ERROR, "ST_Blur: Could not create band %u", i + 1U);
		if (!rt_band_convolve(
			rt_raster_get_band(raster, i), filtered, kernel, kernel, NULL, klen, klen, true, true))
		{
			rt_raster_destroy_with_bands(out_rast);
			rt_raster_destroy_with_bands(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			pfree(kernel);
			CHECK_FOR_INTERRUPTS();
			elog(ERROR, "ST_Blur: Could not filter band %u", i + 1U);
		}
	}

	pfree(kernel);
	rt_raster_destroy_with_bands(raster);
	PG_FREE_IF_COPY(pgraster, 0);
	return rtpg_finish_raster(fcinfo, out_rast);
}

PG_FUNCTION_INFO_V1(RASTER_sharpen);
Datum
RASTER_sharpen(PG_FUNCTION_ARGS)
{
	static const double umm_kernel[9] = {1, 1, 1, 1, 0, 1, 1, 1, 1};
	static const double log_kernel[25] = {
	    0, 1, 2, 1, 0, 1, 0, -2, 0, 1, 2, -2, 0, -2, 2, 1, 0, -2, 0, 1, 0, 1, 2, 1, 0,
	};
	int32_t nband;
	rt_pixtype pixtype = PT_END;
	bool log_method = false;
	double amount = 1.0;
	rt_pgraster *pgraster;
	rt_raster raster, out_rast;
	rt_band src_band, dst_band;
	Datum early;
	bool overflowed = false, nodata_exhausted = false;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	nband = PG_ARGISNULL(1) ? 1 : PG_GETARG_INT32(1);
	if (nband < 1)
		elog(ERROR, "ST_Sharpen: Band number must be greater than zero (1-based)");

	if (!PG_ARGISNULL(2))
	{
		char *ptname = rtpg_strtoupper(text_to_cstring(PG_GETARG_TEXT_P(2)));

		pixtype = rt_pixtype_index_from_name(ptname);
		pfree(ptname);
		if (pixtype == PT_END)
			elog(ERROR, "ST_Sharpen: Invalid pixel type");
	}

	if (!PG_ARGISNULL(3))
	{
		char *method = text_to_cstring(PG_GETARG_TEXT_P(3));

		if (pg_strcasecmp(method, "log") == 0)
			log_method = true;
		else if (pg_strcasecmp(method, "umm") != 0)
			elog(ERROR, "Unsupported sharpen method \"%s\". Use UMM or LoG", method);
		pfree(method);
	}

	if (!PG_ARGISNULL(4))
	{
		ArrayType *opts = PG_GETARG_ARRAYTYPE_P(4);
		Datum *elems;
		bool *elem_nulls;
		int nelems = 0;

		deconstruct_array(opts, TEXTOID, -1, false, 'i', &elems, &elem_nulls, &nelems);
		for (int i = 0; i < nelems; i++)
		{
			char *opt, *raw, *key, *val;
			double num;

			if (elem_nulls[i])
				continue;
			opt = TextDatumGetCString(elems[i]);
			raw = pstrdup(opt);
			if (!rtpg_split_kv_option(opt, &key, &val) || pg_strcasecmp(key, "amount") != 0)
				elog(ERROR, "Unsupported ST_Sharpen option \"%s\". Only amount=<value> is supported", raw);
			pfree(raw);
			num = DatumGetFloat8(DirectFunctionCall1(float8in, CStringGetDatum(val)));
			if (!isfinite(num) || num < 0.0)
				elog(ERROR, "ST_Sharpen amount must be a non-negative finite value");
			amount = num;
			pfree(opt);
		}
		if (nelems > 0)
		{
			pfree(elems);
			pfree(elem_nulls);
		}
		PG_FREE_IF_COPY(opts, 4);
	}

	if (!rtpg_prepare_band_filter(fcinfo,
				      "ST_Sharpen",
				      nband,
				      &pixtype,
				      false,
				      &pgraster,
				      &raster,
				      &out_rast,
				      &src_band,
				      &dst_band,
				      &early))
		return early;

	if (!rt_band_convolve_centered(src_band,
				       dst_band,
				       log_method ? log_kernel : umm_kernel,
				       log_method ? 5 : 3,
				       log_method ? 5 : 3,
				       log_method ? (-amount / 16.0) : (-amount / 9.0),
				       true,
				       &overflowed,
				       &nodata_exhausted))
	{
		rt_raster_destroy_with_bands(out_rast);
		rt_raster_destroy_with_bands(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		if (overflowed)
			float_overflow_error();
		if (nodata_exhausted)
			ereport(ERROR,
				(errcode(ERRCODE_NUMERIC_VALUE_OUT_OF_RANGE),
				 errmsg("No NODATA value is available in output pixel type %s", rt_pixtype_name(pixtype)),
				 errhint("Use a wider output pixel type.")));
		CHECK_FOR_INTERRUPTS();
		elog(ERROR, "ST_Sharpen: Could not sharpen raster band");
	}

	rt_raster_destroy_with_bands(raster);
	PG_FREE_IF_COPY(pgraster, 0);
	return rtpg_finish_raster(fcinfo, out_rast);
}

PG_FUNCTION_INFO_V1(RASTER_edgeDetect);
Datum
RASTER_edgeDetect(PG_FUNCTION_ARGS)
{
	static const char *const opts_msg =
	    "Unknown ST_EdgeDetect option \"%s\". Supported options: band=<number>, pixeltype=<pixel type>, low_threshold=<number>, high_threshold=<number>";
	bool canny = false;
	int32_t nband = 1;
	rt_pixtype pixtype = PT_32BF;
	double low_threshold = 10.0, high_threshold = 20.0;
	rt_pgraster *pgraster;
	rt_raster raster, out_rast;
	rt_band src_band, dst_band;
	Datum early;
	bool overflowed = false, nodata_1bb = false;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	if (!PG_ARGISNULL(1))
	{
		char *method = text_to_cstring(PG_GETARG_TEXT_P(1));

		if (pg_strcasecmp(method, "canny") == 0)
			canny = true;
		else if (pg_strcasecmp(method, "sobel") != 0)
			elog(ERROR, "Unsupported edge detection method \"%s\". Use Sobel or Canny", method);
		pfree(method);
	}

	if (!PG_ARGISNULL(2))
	{
		ArrayType *opts = PG_GETARG_ARRAYTYPE_P(2);
		Datum *elems;
		bool *elem_nulls;
		int nelems = 0;

		deconstruct_array(opts, TEXTOID, -1, false, 'i', &elems, &elem_nulls, &nelems);
		for (int i = 0; i < nelems; i++)
		{
			char *opt, *raw, *key, *val;

			if (elem_nulls[i])
				continue;
			opt = TextDatumGetCString(elems[i]);
			raw = pstrdup(opt);
			if (!rtpg_split_kv_option(opt, &key, &val))
				elog(ERROR, opts_msg, raw);

			if (pg_strcasecmp(key, "band") == 0)
			{
				nband = DatumGetInt32(DirectFunctionCall1(int4in, CStringGetDatum(val)));
				if (nband < 1)
					elog(ERROR, opts_msg, raw);
			}
			else if (pg_strcasecmp(key, "pixeltype") == 0)
			{
				char *ptname = rtpg_strtoupper(pstrdup(val));
				rt_pixtype pt = rt_pixtype_index_from_name(ptname);

				pfree(ptname);
				if (pt == PT_END)
					elog(ERROR, opts_msg, raw);
				pixtype = pt;
			}
			else if (canny &&
				 (pg_strcasecmp(key, "low_threshold") == 0 || pg_strcasecmp(key, "high_threshold") == 0))
			{
				double t = DatumGetFloat8(DirectFunctionCall1(float8in, CStringGetDatum(val)));

				if (!isfinite(t) || t < 0.0)
					elog(ERROR, opts_msg, raw);
				if (pg_strcasecmp(key, "low_threshold") == 0)
					low_threshold = t;
				else
					high_threshold = t;
			}
			else
				elog(ERROR, opts_msg, raw);
			pfree(raw);
			pfree(opt);
		}
		if (nelems > 0)
		{
			pfree(elems);
			pfree(elem_nulls);
		}
		PG_FREE_IF_COPY(opts, 2);
	}

	if (low_threshold > high_threshold)
		elog(ERROR,
		     "ST_EdgeDetect low_threshold (%g) must not exceed high_threshold (%g)",
		     low_threshold,
		     high_threshold);

	if (!rtpg_prepare_band_filter(fcinfo,
				      "ST_EdgeDetect",
				      nband,
				      &pixtype,
				      false,
				      &pgraster,
				      &raster,
				      &out_rast,
				      &src_band,
				      &dst_band,
				      &early))
		return early;

	if (!rt_band_edge_detect(src_band, dst_band, canny, low_threshold, high_threshold, &overflowed, &nodata_1bb))
	{
		rt_raster_destroy_with_bands(out_rast);
		rt_raster_destroy_with_bands(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		if (nodata_1bb)
			elog(
			    ERROR,
			    "ST_EdgeDetect cannot preserve NODATA pixels with pixeltype 1BB; use 2BUI or wider, or omit NODATA pixels");
		if (overflowed)
			float_overflow_error();
		CHECK_FOR_INTERRUPTS();
		elog(ERROR, "ST_EdgeDetect: Could not detect edges on raster band");
	}

	rt_raster_destroy_with_bands(raster);
	PG_FREE_IF_COPY(pgraster, 0);
	return rtpg_finish_raster(fcinfo, out_rast);
}

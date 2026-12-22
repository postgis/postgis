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

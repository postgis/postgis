/*
 * PostGIS Raster - Value counts, histograms and quantiles over tiles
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
#include <float.h>
#include "access/htup_details.h"
#include "catalog/pg_type.h"
#include "common/int.h"
#include "funcapi.h"
#include "libpq/pqformat.h"
#include "miscadmin.h"
#include "storage/shmem.h" /* mul_size on PostgreSQL 14 */
#include "utils/array.h"
#include "utils/builtins.h"
#include "utils/float.h"
#include "utils/hsearch.h"
#include "utils/lsyscache.h"
#include "utils/typcache.h"

#include "rtpostgis.h"

Datum RASTER_valueCountAgg_finalfn(PG_FUNCTION_ARGS);
Datum RASTER_quantileAgg_finalfn(PG_FUNCTION_ARGS);
Datum RASTER_quantileAgg_transfn(PG_FUNCTION_ARGS);
Datum RASTER_histogramAgg_finalfn(PG_FUNCTION_ARGS);
Datum RASTER_histogramAgg_transfn(PG_FUNCTION_ARGS);
Datum RASTER_histogramAgg_combinefn(PG_FUNCTION_ARGS);
Datum RASTER_valueCountAgg_deserialfn(PG_FUNCTION_ARGS);
Datum RASTER_valueCountAgg_serialfn(PG_FUNCTION_ARGS);
Datum RASTER_valueCountAgg_combinefn(PG_FUNCTION_ARGS);
Datum RASTER_valueCountAgg_transfn(PG_FUNCTION_ARGS);

/* Each group reads its tiles once. Store one count per distinct value so
 * the final function can choose bin edges or ranks after the last tile.
 * The denominator includes every eligible pixel, even with a search list.
 * Normalize NaN and signed zero so that bytewise hash keys agree with
 * PostgreSQL float equality. */
typedef struct {
	double value;
	int64 count;
} rtpg_valuecount_entry;

typedef struct {
	HTAB *counts;
	HTAB *requested;
	int64 total;
	/* -1 identifies the shared transition with no array argument. An
	 * explicit empty quantile list, unlike the default, requests no rows. */
	int nparameters;
	double *parameters;
} rtpg_valuecount_state;

static const double quartiles[] = {0, 0.25, 0.5, 0.75, 1};

static HTAB *
rtpg_valuecount_table(MemoryContext context)
{
	HASHCTL ctl = {.keysize = sizeof(double), .entrysize = sizeof(rtpg_valuecount_entry), .hcxt = context};
	return hash_create("raster value counts", 32, &ctl, HASH_ELEM | HASH_BLOBS | HASH_CONTEXT);
}

static rtpg_valuecount_state *
rtpg_valuecount_new(MemoryContext context)
{
	rtpg_valuecount_state *state = MemoryContextAllocZero(context, sizeof(*state));
	state->counts = rtpg_valuecount_table(context);
	state->nparameters = -1;
	return state;
}

static inline double
rtpg_valuecount_multiply(double left, double right)
{
#if FLT_EVAL_METHOD == 0 || FLT_EVAL_METHOD == 1
	return left * right;
#else
	/* Round the product once even when ordinary evaluation uses x87. */
	return fma(left, right, 0);
#endif
}

/* The dividend is an integer and scale is one of the decimal powers
 * below. Splitting off the power of two keeps the operands integral,
 * so an excess-precision division can use the exact count ratio. */
static inline double
rtpg_valuecount_unscale(double integral, double scale)
{
#if FLT_EVAL_METHOD == 0 || FLT_EVAL_METHOD == 1
	return integral / scale;
#else
	int exponent;
	double mantissa = frexp(scale, &exponent);
	uint64 divisor = (uint64)ldexp(mantissa, DBL_MANT_DIG);

	return ldexp(rt_coverage_fraction((uint64)integral, divisor), DBL_MANT_DIG - exponent);
#endif
}

/* Use exact reciprocals for decimal places where 10^n fits in a double.
 * For other steps carry the divisor itself, encoded as a negative factor. */
static double
rtpg_valuecount_factor(double step)
{
	if (step > 0 && step < 1)
	{
		double scale = 10;

		for (int places = 1; places <= 22; places++, scale *= 10)
		{
			double decimal_step = rtpg_valuecount_unscale(1, scale);

			if (step == decimal_step)
				return scale;
			if (step > decimal_step)
				break;
		}
	}
	return -step;
}

static double
rtpg_valuecount_round(double value, double factor)
{
	bool divide = factor < 0;
	double scale = fabs(factor);
	double magnitude = fabs(value);
	double scaled = divide ? magnitude / scale : rtpg_valuecount_multiply(magnitude, scale);
	double integral, fraction, rounded;

	/* At this magnitude the half-step fits inside the input's rounding
	 * interval. Scaling back could lose bits without changing the value. */
	if (scaled >= 0x1p53)
		return value;

	fraction = modf(scaled, &integral);
	if (fraction > 0.5)
		integral++;
	else if (fraction == 0.5 || scaled >= 0x1p52)
	{
		/* Scaling can land on a midpoint or hide a half-step where the
		 * quotient's spacing is one. Excess precision can also double-round
		 * a quotient just below a midpoint up to an even integer. Recover
		 * the residual in input units when dividing, including when the step
		 * is subnormal, and keep exact midpoint ties rounded away from zero. */
		if (divide)
		{
			double residual = fma(-integral, scale, magnitude);

			if (residual >= 0 && residual >= scale - residual)
				integral++;
			else if (residual < 0 && -residual > scale + residual)
				integral--;
		}
		else
		{
			double residual = fma(magnitude, scale, -scaled);
			double threshold = fraction == 0.5 ? 0 : 0.5;

			if (residual >= threshold)
				integral++;
		}
	}
	rounded = divide ? rtpg_valuecount_multiply(integral, scale) : rtpg_valuecount_unscale(integral, scale);
	return isfinite(rounded) ? copysign(rounded, value) : value;
}

static double
rtpg_valuecount_key(double value, double factor)
{
	uint64 bits;

	if (isnan(value))
		return get_float8_nan();
	if (factor && isfinite(value))
		value = rtpg_valuecount_round(value, factor);
	/* Canonicalize negative zero explicitly under -fno-signed-zeros. */
	memcpy(&bits, &value, sizeof(bits));
	if (bits == UINT64CONST(0x8000000000000000))
		return 0.0;
	return value;
}

/* An individual tile fits in uint32. A group can include many more pixels. */
static void
rtpg_add_count(int64 *total, int64 count)
{
	if (pg_add_s64_overflow(*total, count, total))
		ereport(ERROR,
			(errcode(ERRCODE_NUMERIC_VALUE_OUT_OF_RANGE), errmsg("Raster pixel count exceeds bigint")));
}

static rtpg_valuecount_entry *
rtpg_valuecount_add(HTAB *table, double value, int64 count)
{
	bool found;
	rtpg_valuecount_entry *entry = hash_search(table, &value, HASH_ENTER, &found);

	if (!found)
		entry->count = 0;
	rtpg_add_count(&entry->count, count);
	return entry;
}

typedef struct {
	rtpg_valuecount_entry *entry;
	uint32_t order;
} rtpg_search_target;

typedef struct {
	rtpg_search_target *targets;
	uint32_t *earliest;
	uint32_t size;
} rtpg_valuecount_search;

static int
rtpg_search_compare(const void *a, const void *b)
{
	const rtpg_search_target *left = a;
	const rtpg_search_target *right = b;
	return float8_cmp_internal(left->entry->value, right->entry->value);
}

static uint32_t
rtpg_search_earliest(const rtpg_valuecount_search *search, uint32_t a, uint32_t b)
{
	if (a == search->size)
		return b;
	if (b == search->size)
		return a;
	return search->targets[a].order < search->targets[b].order ? a : b;
}

static rtpg_valuecount_search
rtpg_valuecount_prepare_search(ArrayType *array, double factor, rtpg_valuecount_state *state, MemoryContext context)
{
	ArrayIterator iter;
	Datum element;
	bool isnull;
	int size = ArrayGetNItems(ARR_NDIM(array), ARR_DIMS(array));
	rtpg_valuecount_search search = {0};

	if (ARR_NDIM(array) > 1)
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("Raster search values must be a one-dimensional array")));

	if (!size)
		return search;
	search.targets = palloc(mul_size(sizeof(*search.targets), size));
	iter = array_create_iterator(array, 0, NULL);
	while (array_iterate(iter, &element, &isnull))
	{
		double value;

		if (isnull)
			continue;
		if (!state->requested)
			state->requested = rtpg_valuecount_table(context);
		value = rtpg_valuecount_key(DatumGetFloat8(element), factor);
		search.targets[search.size].entry = rtpg_valuecount_add(state->requested, value, 0);
		search.targets[search.size].order = search.size;
		search.size++;
	}
	array_free_iterator(iter);
	if (!search.size)
	{
		pfree(search.targets);
		search.targets = NULL;
		return search;
	}

	/* A range of nearby values can match. Store the earliest input index for
	 * intervals of sorted targets so overlap never requires a per-pixel scan. */
	qsort(search.targets, search.size, sizeof(*search.targets), rtpg_search_compare);
	search.earliest = palloc(mul_size(2 * sizeof(*search.earliest), search.size));
	for (uint32_t i = 0; i < search.size; i++)
		search.earliest[search.size + i] = i;
	for (uint32_t i = search.size - 1; i > 0; i--)
		search.earliest[i] = rtpg_search_earliest(&search, search.earliest[2 * i], search.earliest[2 * i + 1]);
	return search;
}

static uint32_t
rtpg_search_bound(const rtpg_valuecount_search *search, double value, bool upper)
{
	uint32_t lo = 0, hi = search->size;

	while (lo < hi)
	{
		uint32_t mid = lo + (hi - lo) / 2;
		double target = search->targets[mid].entry->value;
		bool before = FLT_EQ(target, value) ? upper : float8_cmp_internal(target, value) < 0;

		if (before)
			lo = mid + 1;
		else
			hi = mid;
	}
	return lo;
}

static void
rtpg_valuecount_store(HTAB *counts, const rtpg_valuecount_search *search, double value, int64 count)
{
	if (!search->size)
		rtpg_valuecount_add(counts, value, count);
	else
	{
		uint32_t lo = search->size + rtpg_search_bound(search, value, false);
		uint32_t hi = search->size + rtpg_search_bound(search, value, true);
		uint32_t earliest = search->size;

		/* Visit a disjoint cover of the matching half-open range. */
		while (lo < hi)
		{
			if (lo % 2)
				earliest = rtpg_search_earliest(search, earliest, search->earliest[lo++]);
			if (hi % 2)
				earliest = rtpg_search_earliest(search, earliest, search->earliest[--hi]);
			lo /= 2;
			hi /= 2;
		}
		if (earliest != search->size)
			rtpg_add_count(&search->targets[earliest].entry->count, count);
	}
}

static int64
rtpg_valuecount_pixels(HTAB *counts,
		       rt_band band,
		       bool exclude_nodata,
		       const rtpg_valuecount_search *search,
		       double factor)
{
	int width = rt_band_get_width(band);
	int height = rt_band_get_height(band);
	int64 total = 0;

	if (rt_band_get_isnodata_flag(band))
	{
		double value;

		if (exclude_nodata)
			return 0;
		rt_band_get_nodata(band, &value);
		value = rtpg_valuecount_key(value, factor);
		total = (int64)width * height;
		if (total)
			rtpg_valuecount_store(counts, search, value, total);
		return total;
	}

	for (int y = 0; y < height; y++)
	{
		CHECK_FOR_INTERRUPTS();
		for (int x = 0; x < width; x++)
		{
			double value;
			bool nodata = false;

			if (!rt_band_get_pixel(band, x, y, &value, &nodata))
				elog(ERROR, "Cannot read raster pixel for coverage statistics");
			if (exclude_nodata && nodata)
				continue;
			total++;
			value = rtpg_valuecount_key(value, factor);
			rtpg_valuecount_store(counts, search, value, 1);
		}
	}

	return total;
}

typedef enum
{
	RT_STATS_DEFAULT,
	RT_STATS_QUANTILES,
	RT_STATS_BINS
} rtpg_stats_mode;

/* A disagreement can first appear when partial groups are combined. */
static void
rtpg_parameter_mismatch(rtpg_stats_mode mode)
{
	ereport(ERROR,
		(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
		 errmsg("%s must be the same for all rasters in a group",
			mode == RT_STATS_BINS ? "Histogram bin edges" : "Quantile probabilities")));
}

static void
rtpg_stats_parameters(rtpg_valuecount_state *state, MemoryContext context, ArrayType *array, rtpg_stats_mode mode)
{
	bool bins = mode == RT_STATS_BINS;
	bool initial = state->nparameters < 0;
	ArrayIterator iter = NULL;
	int count = lengthof(quartiles);
	double previous = 0;

	/* NULL bin edges use the automatic histogram, including during combine. */
	if (bins && !array)
		count = 0;
	else if (array)
	{
		if (ARR_NDIM(array) > 1)
			ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("%s must be a one-dimensional array",
					bins ? "Histogram bin edges" : "Quantile probabilities")));
		count = ArrayGetNItems(ARR_NDIM(array), ARR_DIMS(array));
		if (bins && count < 2)
			ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("Histogram requires at least two bin edges")));
		iter = array_create_iterator(array, 0, NULL);
	}
	if (initial)
	{
		state->nparameters = count;
		if (count)
			state->parameters = MemoryContextAlloc(context, sizeof(double) * count);
	}
	else if (state->nparameters != count)
		rtpg_parameter_mismatch(mode);

	for (int i = 0; i < count; i++)
	{
		double value;

		if (iter)
		{
			Datum datum;
			bool isnull;

			array_iterate(iter, &datum, &isnull);
			if (isnull)
				ereport(ERROR,
					(errcode(ERRCODE_NULL_VALUE_NOT_ALLOWED),
					 errmsg("%s cannot contain NULL",
						bins ? "Histogram bin edges" : "Quantile probabilities")));
			value = DatumGetFloat8(datum);
			if (bins)
			{
				if (!isfinite(value) || (i && value <= previous))
					ereport(ERROR,
						(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
						 errmsg("Histogram bin edges must be finite and strictly increasing")));
			}
			else if (!isfinite(value) || value < 0 || value > 1)
				ereport(ERROR,
					(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
					 errmsg("Quantile probabilities must be finite and between 0 and 1")));
		}
		else
			value = quartiles[i];

		if (initial)
			state->parameters[i] = rtpg_valuecount_key(value, 0);
		else if (value != state->parameters[i])
			rtpg_parameter_mismatch(mode);
		previous = value;
	}
	if (iter)
		array_free_iterator(iter);
}

static Datum
rtpg_valuecount_transition(FunctionCallInfo fcinfo, rtpg_stats_mode mode)
{
	MemoryContext context;
	rtpg_valuecount_state *state = PG_ARGISNULL(0) ? NULL : (rtpg_valuecount_state *)PG_GETARG_POINTER(0);
	rt_pgraster *pgraster;
	rt_raster raster;
	rt_band band;
	int band_index;
	double roundto;
	bool exclude_nodata;
	bool search_only;
	double factor;
	int64 count;
	rtpg_valuecount_search search = {0};

	if (!AggCheckCallContext(fcinfo, &context))
		elog(ERROR, "ST_ValueCountAgg transition requires an aggregate context");
	if (PG_ARGISNULL(1))
	{
		if (!state)
			PG_RETURN_NULL();
		PG_RETURN_POINTER(state);
	}

	/* ST_ValueCountAgg(rast, band, values) and (rast, band, exclude)
	 * have identical arity. Argument 0 holds the transition state. */
	band_index = PG_NARGS() > 2 && !PG_ARGISNULL(2) ? PG_GETARG_INT32(2) : 1;
	search_only = PG_NARGS() == 4 && get_fn_expr_argtype(fcinfo->flinfo, 3) == FLOAT8ARRAYOID;
	exclude_nodata = PG_NARGS() < 4 || search_only || PG_ARGISNULL(3) || PG_GETARG_BOOL(3);
	roundto = mode == RT_STATS_DEFAULT && PG_NARGS() == 6 && !PG_ARGISNULL(5) ? PG_GETARG_FLOAT8(5) : 0;
	if (!isfinite(roundto) || roundto < 0)
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("Raster rounding must be finite and nonnegative")));

	pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(1));
	raster = rt_raster_deserialize(pgraster, FALSE);
	if (!raster)
		elog(ERROR, "Cannot deserialize raster for coverage statistics");
	if (band_index < 1 || band_index > rt_raster_get_num_bands(raster))
		ereport(
		    ERROR,
		    (errcode(ERRCODE_INVALID_PARAMETER_VALUE), errmsg("Raster has no band at index %d", band_index)));
	band = rt_raster_get_band(raster, band_index - 1);

	if (!state)
		state = rtpg_valuecount_new(context);
	if (mode != RT_STATS_DEFAULT)
	{
		ArrayType *array = PG_ARGISNULL(4) ? NULL : PG_GETARG_ARRAYTYPE_P(4);

		rtpg_stats_parameters(state, context, array, mode);
		if (array)
			PG_FREE_IF_COPY(array, 4);
	}
	factor = rtpg_valuecount_factor(roundto);
	if (mode == RT_STATS_DEFAULT && (PG_NARGS() >= 5 || search_only))
	{
		int search_arg = PG_NARGS() == 4 ? 3 : 4;
		if (!PG_ARGISNULL(search_arg))
		{
			ArrayType *values = PG_GETARG_ARRAYTYPE_P(search_arg);

			search = rtpg_valuecount_prepare_search(values, factor, state, context);
			PG_FREE_IF_COPY(values, search_arg);
		}
	}

	count = rtpg_valuecount_pixels(state->counts, band, exclude_nodata, &search, factor);
	rtpg_add_count(&state->total, count);
	if (search.size)
	{
		pfree(search.targets);
		pfree(search.earliest);
	}
	for (uint32_t i = 0; i < rt_raster_get_num_bands(raster); i++)
		rt_band_destroy(rt_raster_get_band(raster, i));
	rt_raster_destroy(raster);
	PG_FREE_IF_COPY(pgraster, 1);

	PG_RETURN_POINTER(state);
}

PG_FUNCTION_INFO_V1(RASTER_valueCountAgg_transfn);
Datum
RASTER_valueCountAgg_transfn(PG_FUNCTION_ARGS)
{ return rtpg_valuecount_transition(fcinfo, RT_STATS_DEFAULT); }

PG_FUNCTION_INFO_V1(RASTER_quantileAgg_transfn);
Datum
RASTER_quantileAgg_transfn(PG_FUNCTION_ARGS)
{ return rtpg_valuecount_transition(fcinfo, RT_STATS_QUANTILES); }

PG_FUNCTION_INFO_V1(RASTER_histogramAgg_transfn);
Datum
RASTER_histogramAgg_transfn(PG_FUNCTION_ARGS)
{ return rtpg_valuecount_transition(fcinfo, RT_STATS_BINS); }

static Datum rtpg_valuecount_combine(FunctionCallInfo fcinfo, rtpg_stats_mode mode);

/* The default and value-count states carry no group-wide parameters.
 * Only an explicit probability array can disagree on this combine path. */
PG_FUNCTION_INFO_V1(RASTER_valueCountAgg_combinefn);
Datum
RASTER_valueCountAgg_combinefn(PG_FUNCTION_ARGS)
{ return rtpg_valuecount_combine(fcinfo, RT_STATS_QUANTILES); }

PG_FUNCTION_INFO_V1(RASTER_histogramAgg_combinefn);
Datum
RASTER_histogramAgg_combinefn(PG_FUNCTION_ARGS)
{ return rtpg_valuecount_combine(fcinfo, RT_STATS_BINS); }

static void
rtpg_valuecount_merge_counts(HTAB *left, HTAB *right)
{
	HASH_SEQ_STATUS scan;
	rtpg_valuecount_entry *entry;

	hash_seq_init(&scan, right);
	while ((entry = hash_seq_search(&scan)))
		rtpg_valuecount_add(left, entry->value, entry->count);
}

static Datum
rtpg_valuecount_combine(FunctionCallInfo fcinfo, rtpg_stats_mode mode)
{
	MemoryContext context;
	rtpg_valuecount_state *left = PG_ARGISNULL(0) ? NULL : (rtpg_valuecount_state *)PG_GETARG_POINTER(0);
	rtpg_valuecount_state *right = PG_ARGISNULL(1) ? NULL : (rtpg_valuecount_state *)PG_GETARG_POINTER(1);

	if (!AggCheckCallContext(fcinfo, &context))
		elog(ERROR, "ST_ValueCountAgg combine requires an aggregate context");
	if (!right)
	{
		if (!left)
			PG_RETURN_NULL();
		PG_RETURN_POINTER(left);
	}
	if (!left)
	{
		left = rtpg_valuecount_new(context);
		left->nparameters = right->nparameters;
		if (right->nparameters > 0)
		{
			size_t bytes = sizeof(double) * right->nparameters;

			left->parameters = MemoryContextAlloc(context, bytes);
			memcpy(left->parameters, right->parameters, bytes);
		}
	}
	else
	{
		bool same = left->nparameters == right->nparameters;

		for (int i = 0; same && i < left->nparameters; i++)
			same = left->parameters[i] == right->parameters[i];
		if (!same)
			rtpg_parameter_mismatch(mode);
	}

	rtpg_valuecount_merge_counts(left->counts, right->counts);
	if (right->requested)
	{
		if (!left->requested)
			left->requested = rtpg_valuecount_table(context);
		rtpg_valuecount_merge_counts(left->requested, right->requested);
	}
	rtpg_add_count(&left->total, right->total);
	PG_RETURN_POINTER(left);
}

static void
rtpg_valuecount_send_counts(StringInfo buffer, HTAB *counts)
{
	HASH_SEQ_STATUS scan;
	rtpg_valuecount_entry *entry;

	pq_sendint64(buffer, counts ? hash_get_num_entries(counts) : 0);
	if (!counts)
		return;
	hash_seq_init(&scan, counts);
	while ((entry = hash_seq_search(&scan)))
	{
		pq_sendfloat8(buffer, entry->value);
		pq_sendint64(buffer, entry->count);
	}
}

static HTAB *
rtpg_valuecount_receive_counts(StringInfo buffer, HTAB *counts)
{
	int64_t size = pq_getmsgint64(buffer);
	const int entry_bytes = sizeof(double) + sizeof(int64_t);

	if (size < 0 || size > (buffer->len - buffer->cursor) / entry_bytes)
		elog(ERROR, "Invalid entry count in partial raster statistics");
	if (size && !counts)
		counts = rtpg_valuecount_table(CurrentMemoryContext);
	for (int64_t i = 0; i < size; i++)
	{
		double value = pq_getmsgfloat8(buffer);
		int64_t count = pq_getmsgint64(buffer);

		rtpg_valuecount_add(counts, value, count);
	}
	return counts;
}

PG_FUNCTION_INFO_V1(RASTER_valueCountAgg_serialfn);
Datum
RASTER_valueCountAgg_serialfn(PG_FUNCTION_ARGS)
{
	const rtpg_valuecount_state *state = (rtpg_valuecount_state *)PG_GETARG_POINTER(0);
	StringInfoData buffer;

	pq_begintypsend(&buffer);
	pq_sendint64(&buffer, state->total);
	pq_sendint32(&buffer, state->nparameters);
	for (int i = 0; i < state->nparameters; i++)
		pq_sendfloat8(&buffer, state->parameters[i]);
	rtpg_valuecount_send_counts(&buffer, state->counts);
	rtpg_valuecount_send_counts(&buffer, state->requested);
	PG_RETURN_BYTEA_P(pq_endtypsend(&buffer));
}

PG_FUNCTION_INFO_V1(RASTER_valueCountAgg_deserialfn);
Datum
RASTER_valueCountAgg_deserialfn(PG_FUNCTION_ARGS)
{
	rtpg_valuecount_state *state;
	bytea *data;
	StringInfoData buffer;

	if (!AggCheckCallContext(fcinfo, NULL))
		elog(ERROR, "ST_ValueCountAgg deserialize requires an aggregate context");
	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	data = PG_GETARG_BYTEA_PP(0);
	buffer = (StringInfoData){.data = VARDATA_ANY(data), .len = VARSIZE_ANY_EXHDR(data)};
	state = rtpg_valuecount_new(CurrentMemoryContext);
	state->total = pq_getmsgint64(&buffer);
	state->nparameters = pq_getmsgint(&buffer, 4);
	if (state->nparameters < -1 || state->nparameters > (buffer.len - buffer.cursor) / (int)sizeof(double))
		elog(ERROR, "Invalid parameter count in partial raster statistics");
	if (state->nparameters > 0)
		state->parameters = palloc(sizeof(double) * state->nparameters);
	for (int i = 0; i < state->nparameters; i++)
		state->parameters[i] = pq_getmsgfloat8(&buffer);
	state->counts = rtpg_valuecount_receive_counts(&buffer, state->counts);
	state->requested = rtpg_valuecount_receive_counts(&buffer, NULL);
	pq_getmsgend(&buffer);
	PG_FREE_IF_COPY(data, 0);
	PG_RETURN_POINTER(state);
}

static int
rtpg_valuecount_compare(const void *a, const void *b)
{
	const rtpg_valuecount_entry *left = *(const rtpg_valuecount_entry *const *)a;
	const rtpg_valuecount_entry *right = *(const rtpg_valuecount_entry *const *)b;
	return float8_cmp_internal(left->value, right->value);
}

static rtpg_valuecount_entry **
rtpg_valuecount_sorted(HTAB *counts, size_t size)
{
	rtpg_valuecount_entry **entries;
	HASH_SEQ_STATUS scan;

	if (!size)
		return NULL;
	entries = palloc(mul_size(sizeof(*entries), size));
	hash_seq_init(&scan, counts);
	for (size_t i = 0; i < size; i++)
		entries[i] = hash_seq_search(&scan);
	hash_seq_term(&scan);
	qsort(entries, size, sizeof(*entries), rtpg_valuecount_compare);
	return entries;
}

/* The final functions all emit arrays of composite rows. PostgreSQL copies
 * each row into the array state, so the temporary tuple can be released
 * immediately even for a group with many distinct values. */
typedef struct {
	TupleDesc desc;
	ArrayBuildState *rows;
} rtpg_stats_result;

static void
rtpg_stats_append(rtpg_stats_result *result, Datum *values, bool *nulls)
{
	HeapTuple tuple = heap_form_tuple(result->desc, values, nulls);

	accumArrayResult(
	    result->rows, HeapTupleGetDatum(tuple), false, result->rows->element_type, CurrentMemoryContext);
	heap_freetuple(tuple);
}

static void
rtpg_valuecount_rows(const rtpg_valuecount_state *state,
		     rtpg_valuecount_entry **entries,
		     size_t size,
		     rtpg_stats_result *result)
{
	size_t observed = 0, requested = 0;
	size_t requested_size = state->requested ? hash_get_num_entries(state->requested) : 0;
	rtpg_valuecount_entry **requests = rtpg_valuecount_sorted(state->requested, requested_size);

	/* Group exact observed values in sorted order after all workers combine.
	 * FLT_EQ is not transitive. Compare each value to the first value of its
	 * group so a chain of near neighbors cannot merge more distant values. */
	while (observed < size || requested < requested_size)
	{
		bool has_observed = observed < size;
		bool has_request = requested < requested_size;
		int order = has_observed && has_request
				? float8_cmp_internal(entries[observed]->value, requests[requested]->value)
				: (has_observed ? -1 : 1);
		double value = order <= 0 ? entries[observed]->value : requests[requested]->value;
		int64_t count = 0;
		Datum values[3];
		bool nulls[] = {false, false, false};

		if (order <= 0)
		{
			do
				count += entries[observed++]->count;
			while (observed < size && FLT_EQ(value, entries[observed]->value));
		}
		if (order >= 0)
			count += requests[requested++]->count;
		values[0] = Float8GetDatum(value);
		values[1] = Int64GetDatum(count);
		values[2] = Float8GetDatum(rt_coverage_fraction(count, state->total));
		rtpg_stats_append(result, values, nulls);
	}
}

/* A double is an integer significand times a power of two. Align the
 * products in 32-bit words, covering products of two subnormals and
 * leaving two words above the largest double for the integer weights. */
#define RTPG_BLEND_LOW_EXP (2 * (DBL_MIN_EXP - 2 * DBL_MANT_DIG + 1))
#define RTPG_BLEND_WORDS ((DBL_MAX_EXP - RTPG_BLEND_LOW_EXP + 31) / 32 + 2)

static void
rtpg_blend_add(int64 *sum, double value, double weight)
{
	int value_exp, weight_exp, offset, word, shift, sign;
	uint64 v, w;

	if (!value || !weight)
		return;
	sign = (value < 0) == (weight < 0) ? 1 : -1;
	v = (uint64)ldexp(frexp(fabs(value), &value_exp), DBL_MANT_DIG);
	w = (uint64)ldexp(frexp(fabs(weight), &weight_exp), DBL_MANT_DIG);
	offset = value_exp + weight_exp - 2 * DBL_MANT_DIG - RTPG_BLEND_LOW_EXP;
	word = offset / 32;
	shift = offset % 32;

	for (int i = 0; i < 2; i++)
	{
		for (int j = 0; j < 2; j++)
		{
			uint64 product = (uint64)(uint32)(v >> (32 * i)) * (uint32)(w >> (32 * j));
			uint64 low = product << shift;
			int at = word + i + j;

			sum[at] += sign * (int64)(uint32)low;
			sum[at + 1] += sign * (int64)(uint32)(low >> 32);
			if (shift)
				sum[at + 2] += sign * (int64)(product >> (64 - shift));
		}
	}
}

static double
rtpg_blend_round(uint32 *words, int whole)
{
	int high = RTPG_BLEND_WORDS - 1;
	int width, discard, index, shift, half_word;
	int subnormal_discard = DBL_MIN_EXP - DBL_MANT_DIG - RTPG_BLEND_LOW_EXP;
	uint32 remainder = 0, half_bit;
	uint64 significand;

	while (high >= 0 && words[high] == 0)
		high--;
	if (high < 0)
		return 0;

	frexp(words[high], &width);
	if (whole != 1)
	{
		int divisor_width, last_word;

		frexp(whole, &divisor_width);
		/* The quotient loses at most divisor_width leading bits. Divide
		 * through the word containing the lowest possible half bit.
		 * The remainder and untouched words contribute to sticky only. */
		last_word = (Max(high * 32 + width - divisor_width - DBL_MANT_DIG, subnormal_discard) - 1) / 32;
		for (int i = high; i >= last_word; i--)
		{
			uint64 word = ((uint64)remainder << 32) | words[i];

			words[i] = word / whole;
			remainder = word % whole;
		}
		while (high >= last_word && words[high] == 0)
			high--;
		if (high < last_word)
			return 0;
		frexp(words[high], &width);
	}
	discard = Max(high * 32 + width - DBL_MANT_DIG, subnormal_discard);
	index = discard / 32;
	shift = discard % 32;
	significand = (((uint64)words[index + 1] << 32) | words[index]) >> shift;
	if (shift)
		significand |= (uint64)words[index + 2] << (64 - shift);

	/* Divide in integer arithmetic, then round once to nearest, ties to
	 * even. The remainder and all bits below the half bit break ties. */
	half_word = (discard - 1) / 32;
	half_bit = (uint32)1 << ((discard - 1) % 32);
	if (words[half_word] & half_bit)
	{
		bool sticky = remainder || (words[half_word] & (half_bit - 1));

		for (int i = 0; !sticky && i < half_word; i++)
			sticky = words[i] != 0;
		significand += sticky || (significand & 1);
	}
	return ldexp((double)significand, RTPG_BLEND_LOW_EXP + discard);
}

/* Both quantiles and automatic bins need an accurately rounded weighted
 * average. A low product bit can decide which side of a bin edge a pixel
 * occupies, or survive cancellation between two large quantile endpoints.
 * The sum fits in a fixed-size accumulator because the inputs are doubles
 * and the whole weight is an integer. This only runs when emitting results. */
static double
rtpg_weighted_blend(double lower, double upper, const double *parts, uint32_t nparts, int whole)
{
	int64 sum[RTPG_BLEND_WORDS] = {0};
	uint32 words[RTPG_BLEND_WORDS];
	int64 carry = 0;
	bool negative;

	if (lower == upper)
		return lower;
	if (!isfinite(lower) || !isfinite(upper))
		return lower + upper; /* Both weights are positive at an interior point. */

	/* Keep every digit through cancellation, even if the weights would
	 * round to zero or one when added in double precision. */
	rtpg_blend_add(sum, lower, whole);
	for (uint32_t i = 0; i < nparts; i++)
	{
		rtpg_blend_add(sum, lower, -parts[i]);
		rtpg_blend_add(sum, upper, parts[i]);
	}

	for (int i = 0; i < RTPG_BLEND_WORDS; i++)
	{
		int64 value = sum[i] + carry;

		words[i] = (uint32)value;
		carry = (value - words[i]) / (INT64CONST(1) << 32);
	}
	negative = carry < 0;
	if (negative)
	{
		uint64 one = 1;

		for (int i = 0; i < RTPG_BLEND_WORDS; i++)
		{
			uint64 word = (uint64)(UINT32_MAX - words[i]) + one;

			words[i] = (uint32)word;
			one = word >> 32;
		}
	}
	return copysign(rtpg_blend_round(words, whole), negative ? -1.0 : 1.0);
}

static void
rtpg_quantile_rows(const rtpg_valuecount_state *state,
		   rtpg_valuecount_entry **entries,
		   long size,
		   rtpg_stats_result *result)
{
	uint64_t *ends;
	int count = state->nparameters < 0 ? (int)lengthof(quartiles) : state->nparameters;

	/* Each entry's exclusive end rank supports binary search in any input order. */
	ends = palloc(sizeof(*ends) * size);
	ends[0] = entries[0]->count;
	for (long i = 1; i < size; i++)
		ends[i] = ends[i - 1] + entries[i]->count;

	for (int q = 0; q < count; q++)
	{
		double probability = state->nparameters < 0 ? quartiles[q] : state->parameters[q];
		rt_quantile_rank rank = rt_coverage_quantile_rank(state->total - 1, probability);
		long lo = 0, hi = size - 1;
		double value;
		Datum values[2];
		bool nulls[] = {false, false};

		while (lo < hi)
		{
			long mid = lo + (hi - lo) / 2;

			if (ends[mid] <= rank.index)
				lo = mid + 1;
			else
				hi = mid;
		}
		value = entries[lo]->value;
		if (rank.nparts && rank.index + 1 == ends[lo])
			value = rtpg_weighted_blend(value, entries[lo + 1]->value, rank.parts, rank.nparts, 1);

		values[0] = Float8GetDatum(probability);
		values[1] = Float8GetDatum(value);
		rtpg_stats_append(result, values, nulls);
	}
}

static void
rtpg_histogram_rows(const rtpg_valuecount_state *state,
		    rtpg_valuecount_entry **entries,
		    long size,
		    rtpg_stats_result *result)
{
	double min, max, lower;
	int bins;
	bool custom = state->nparameters > 0;
	long i = 0;

	min = entries[0]->value;
	max = entries[size - 1]->value;
	if (!isfinite(min) || !isfinite(max))
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE), errmsg("Histogram requires finite pixel values")));

	/* Use ST_Histogram's square-root and Sturges rules for the whole group. */
	bins = rt_histogram_bin_count(state->total);
	if (min == max)
		bins = 1;
	if (custom)
	{
		bins = state->nparameters - 1;
		min = state->parameters[0];
		while (i < size && entries[i]->value < min)
			i++;
	}

	lower = min;
	for (int b = 1; b <= bins; b++)
	{
		double upper = max;
		int64 count = 0;
		Datum values[4];
		bool nulls[] = {false, false, false, false};

		if (custom)
			upper = state->parameters[b];
		else if (b < bins)
		{
			double part = b;
			upper = rtpg_weighted_blend(min, max, &part, 1, bins);
		}

		/* The final bin includes the maximum. */
		while (i < size &&
		       (entries[i]->value < upper || (b == bins && (!custom || entries[i]->value == upper))))
			count += entries[i++]->count;
		values[0] = Float8GetDatum(lower);
		values[1] = Float8GetDatum(upper);
		values[2] = Int64GetDatum(count);
		values[3] = Float8GetDatum(rt_coverage_fraction(count, state->total));
		rtpg_stats_append(result, values, nulls);
		lower = upper;
	}
}

/* Verify composite output TupleDesc before heap_form_tuple() in rtpg_stats_append(). */
static void
rtpg_validate_stats_tupdesc(TupleDesc tupdesc, rtpg_stats_mode mode)
{
	static const Oid default_types[] = {FLOAT8OID, INT8OID, FLOAT8OID};
	static const Oid quantile_types[] = {FLOAT8OID, FLOAT8OID};
	static const Oid histogram_types[] = {FLOAT8OID, FLOAT8OID, INT8OID, FLOAT8OID};
	const Oid *expected;
	int natts;
	int i;

	switch (mode)
	{
	case RT_STATS_DEFAULT:
		expected = default_types;
		natts = lengthof(default_types);
		break;
	case RT_STATS_QUANTILES:
		expected = quantile_types;
		natts = lengthof(quantile_types);
		break;
	case RT_STATS_BINS:
		expected = histogram_types;
		natts = lengthof(histogram_types);
		break;
	default:
		elog(ERROR, "Unexpected raster statistics mode");
		return;
	}

	if (!tupdesc || tupdesc->natts != natts)
	{
		if (tupdesc)
			ReleaseTupleDesc(tupdesc);
		elog(ERROR, "Unexpected raster statistics tuple descriptor");
	}

	for (i = 0; i < natts; i++)
	{
		Form_pg_attribute attr = TupleDescAttr(tupdesc, i);
		if (attr->attisdropped || attr->atttypid != expected[i])
		{
			ReleaseTupleDesc(tupdesc);
			elog(ERROR, "Unexpected raster statistics tuple descriptor");
		}
	}
}

static Datum
rtpg_stats_final(FunctionCallInfo fcinfo, rtpg_stats_mode mode)
{
	const rtpg_valuecount_state *state = (rtpg_valuecount_state *)PG_GETARG_POINTER(0);
	Oid type = get_element_type(get_fn_expr_rettype(fcinfo->flinfo));
	long size = hash_get_num_entries(state->counts);
	rtpg_valuecount_entry **entries;
	rtpg_stats_result result;

	/* Requested values still have zero counts in an all-NoData group.
	 * Histograms and quantiles need at least one included pixel. */
	if ((!size && !state->requested) || (mode == RT_STATS_QUANTILES && state->nparameters == 0))
		PG_RETURN_ARRAYTYPE_P(construct_empty_array(type));

	entries = rtpg_valuecount_sorted(state->counts, size);
	result.desc = lookup_rowtype_tupdesc(type, -1);
	rtpg_validate_stats_tupdesc(result.desc, mode);
	result.rows = initArrayResult(type, CurrentMemoryContext, false);
	switch (mode)
	{
	case RT_STATS_DEFAULT:
		rtpg_valuecount_rows(state, entries, size, &result);
		break;
	case RT_STATS_QUANTILES:
		rtpg_quantile_rows(state, entries, size, &result);
		break;
	case RT_STATS_BINS:
		rtpg_histogram_rows(state, entries, size, &result);
		break;
	}
	ReleaseTupleDesc(result.desc);
	PG_RETURN_DATUM(makeArrayResult(result.rows, CurrentMemoryContext));
}

PG_FUNCTION_INFO_V1(RASTER_valueCountAgg_finalfn);
Datum
RASTER_valueCountAgg_finalfn(PG_FUNCTION_ARGS)
{ return rtpg_stats_final(fcinfo, RT_STATS_DEFAULT); }

PG_FUNCTION_INFO_V1(RASTER_quantileAgg_finalfn);
Datum
RASTER_quantileAgg_finalfn(PG_FUNCTION_ARGS)
{ return rtpg_stats_final(fcinfo, RT_STATS_QUANTILES); }

PG_FUNCTION_INFO_V1(RASTER_histogramAgg_finalfn);
Datum
RASTER_histogramAgg_finalfn(PG_FUNCTION_ARGS)
{ return rtpg_stats_final(fcinfo, RT_STATS_BINS); }

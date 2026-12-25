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


Datum RASTER_union_transfn(PG_FUNCTION_ARGS);
Datum RASTER_asRasterAgg_transfn(PG_FUNCTION_ARGS);
Datum RASTER_union_combinefn(PG_FUNCTION_ARGS);
Datum RASTER_union_serialfn(PG_FUNCTION_ARGS);
Datum RASTER_union_deserialfn(PG_FUNCTION_ARGS);
Datum RASTER_union_finalfn(PG_FUNCTION_ARGS);

typedef enum
{
	UT_LAST = 0,
	UT_FIRST,
	UT_MIN,
	UT_MAX,
	UT_COUNT,
	UT_SUM,
	UT_MEAN,
	UT_RANGE,
	UT_MEDIAN,
	UT_STDDEV
} rtpg_union_type;

static bool
rtpg_union_is_stats_type(rtpg_union_type type)
{ return type == UT_MEDIAN || type == UT_STDDEV; }

/** Return the operation used for a working raster pass. */
static rtpg_union_type
rtpg_union_pass_type(rtpg_union_type type, uint32_t pass)
{
	if (type == UT_MEAN)
		return pass == 0 ? UT_COUNT : UT_SUM;
	if (type == UT_RANGE)
		return pass == 0 ? UT_MIN : UT_MAX;
	return type;
}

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
	else if (strcmp(cutype, "MEDIAN") == 0)
		return UT_MEDIAN;
	else if (strcmp(cutype, "STDDEV") == 0)
		return UT_STDDEV;

	return UT_LAST;
}

typedef struct {
	uint64_t count;
	double mean;
	double m2;
} rtpg_union_welford;

typedef struct {
	uint32_t count;
	uint32_t cap;
	double *vals;
} rtpg_union_samples;

typedef struct {
	uint16_t width;
	uint16_t height;
	rtpg_union_welford *welford;
	rtpg_union_samples *samples;
} rtpg_union_stats;

static void
rtpg_union_stats_free(rtpg_union_stats *stats)
{
	if (!stats)
		return;

	if (stats->welford)
		pfree(stats->welford);

	if (stats->samples)
	{
		size_t npix = (size_t)stats->width * (size_t)stats->height;
		size_t k;

		for (k = 0; k < npix; k++)
		{
			if (stats->samples[k].vals)
				pfree(stats->samples[k].vals);
		}
		pfree(stats->samples);
	}

	pfree(stats);
}

static size_t
rtpg_union_stats_npix(uint16_t width, uint16_t height, size_t elem_size, const char *ctx)
{
	size_t npix = (size_t)width * (size_t)height;

	if (npix > 0 && npix > MaxAllocSize / elem_size)
		elog(ERROR, "%s: Statistical union grid %ux%u exceeds maximum allocation size", ctx, width, height);

	return npix;
}

static rtpg_union_stats *
rtpg_union_stats_alloc(rtpg_union_type utype, uint16_t width, uint16_t height)
{
	rtpg_union_stats *stats = palloc0(sizeof(rtpg_union_stats));
	size_t elem_size = utype == UT_STDDEV ? sizeof(rtpg_union_welford) : sizeof(rtpg_union_samples);
	size_t npix = rtpg_union_stats_npix(width, height, elem_size, "rtpg_union_stats_alloc");

	stats->width = width;
	stats->height = height;
	if (npix > 0)
	{
		if (utype == UT_STDDEV)
			stats->welford = palloc0(npix * sizeof(rtpg_union_welford));
		else
			stats->samples = palloc0(npix * sizeof(rtpg_union_samples));
	}

	return stats;
}

static rtpg_union_stats *
rtpg_union_stats_copy(const rtpg_union_stats *src, rtpg_union_type utype)
{
	rtpg_union_stats *dst;
	size_t npix;
	size_t k;

	if (!src)
		return NULL;

	dst = rtpg_union_stats_alloc(utype, src->width, src->height);
	npix = (size_t)src->width * (size_t)src->height;
	if (npix == 0)
		return dst;

	if (utype == UT_STDDEV)
	{
		if (src->welford)
			memcpy(dst->welford, src->welford, npix * sizeof(rtpg_union_welford));
	}
	else if (src->samples)
	{
		for (k = 0; k < npix; k++)
		{
			uint32_t cnt = src->samples[k].count;

			if (cnt == 0)
				continue;
			dst->samples[k].vals = palloc((size_t)cnt * sizeof(double));
			memcpy(dst->samples[k].vals, src->samples[k].vals, (size_t)cnt * sizeof(double));
			dst->samples[k].count = cnt;
			dst->samples[k].cap = cnt;
		}
	}

	return dst;
}

static void
rtpg_union_welford_push(rtpg_union_welford *w, double val)
{
	double delta;
	double delta2;

	if (w->count == UINT64_MAX)
		elog(ERROR, "rtpg_union_welford_push: Sample count overflow");

	w->count++;
	if (w->count == 1)
	{
		w->mean = val;
		w->m2 = 0.0;
		return;
	}

	delta = val - w->mean;
	if (!isfinite(delta))
	{
		if (isfinite(val) && isfinite(w->mean))
		{
			double inv_n = 1.0 / (double)w->count;

			w->mean = w->mean * ((double)(w->count - 1) * inv_n) + val * inv_n;
			if (!isnan(w->m2))
				w->m2 = INFINITY;
		}
		else
		{
			w->mean = val + w->mean;
			w->m2 = NAN;
		}
		return;
	}

	w->mean += delta / (double)w->count;
	delta2 = val - w->mean;
	w->m2 += delta * delta2;
}

static void
rtpg_union_welford_merge(rtpg_union_welford *dst, const rtpg_union_welford *src)
{
	uint64_t total;
	double na;
	double nb;
	double n;
	double delta;

	if (src->count == 0)
		return;
	if (dst->count == 0)
	{
		*dst = *src;
		return;
	}
	if (dst->count > UINT64_MAX - src->count)
		elog(ERROR, "rtpg_union_welford_merge: Sample count overflow");

	total = dst->count + src->count;
	na = (double)dst->count;
	nb = (double)src->count;
	n = (double)total;
	delta = src->mean - dst->mean;

	if (!isfinite(delta))
	{
		if (isfinite(dst->mean) && isfinite(src->mean))
		{
			dst->mean = dst->mean * (na / n) + src->mean * (nb / n);
			dst->m2 = (isnan(dst->m2) || isnan(src->m2)) ? NAN : INFINITY;
		}
		else
		{
			dst->mean = dst->mean + src->mean;
			dst->m2 = NAN;
		}
		dst->count = total;
		return;
	}

	if (dst->count >= src->count)
		dst->mean = dst->mean + delta * (nb / n);
	else
		dst->mean = src->mean - delta * (na / n);

	dst->m2 += src->m2 + delta * delta * na * (nb / n);
	dst->count = total;
}

static void
rtpg_union_samples_grow(rtpg_union_samples *s, uint32_t needed)
{
	uint32_t new_cap;

	if (needed <= s->cap)
		return;
	if ((size_t)needed > MaxAllocSize / sizeof(double))
		elog(ERROR, "rtpg_union_samples_grow: Sample count %u exceeds maximum allocation size", needed);

	new_cap = s->cap == 0 ? 1 : s->cap;
	while (new_cap < needed)
	{
		if (new_cap > UINT32_MAX / 2 || (size_t)new_cap * 2 > MaxAllocSize / sizeof(double))
		{
			new_cap = needed;
			break;
		}
		new_cap *= 2;
	}

	if (!s->vals)
		s->vals = palloc((size_t)new_cap * sizeof(double));
	else
		s->vals = repalloc(s->vals, (size_t)new_cap * sizeof(double));
	s->cap = new_cap;
}

static void
rtpg_union_samples_push(rtpg_union_samples *s, double val)
{
	if (s->count == UINT32_MAX)
		elog(ERROR, "rtpg_union_samples_push: Sample count overflow");

	rtpg_union_samples_grow(s, s->count + 1);
	s->vals[s->count++] = val;
}

static void
rtpg_union_samples_merge(rtpg_union_samples *dst, const rtpg_union_samples *src)
{
	uint32_t needed;

	if (src->count == 0)
		return;
	if (dst->count > UINT32_MAX - src->count)
		elog(ERROR, "rtpg_union_samples_merge: Sample count overflow");

	needed = dst->count + src->count;
	rtpg_union_samples_grow(dst, needed);
	memcpy(dst->vals + dst->count, src->vals, (size_t)src->count * sizeof(double));
	dst->count = needed;
}

static void
rtpg_union_stats_resize(rtpg_union_stats *stats,
			rtpg_union_type utype,
			uint16_t new_w,
			uint16_t new_h,
			int off_x,
			int off_y)
{
	size_t elem_size = utype == UT_STDDEV ? sizeof(rtpg_union_welford) : sizeof(rtpg_union_samples);
	size_t new_npix = rtpg_union_stats_npix(new_w, new_h, elem_size, "rtpg_union_stats_resize");
	uint16_t y;

	if (new_npix == 0)
		elog(ERROR, "rtpg_union_stats_resize: Cannot resize statistical union grid to %ux%u", new_w, new_h);

	if (utype == UT_STDDEV)
	{
		rtpg_union_welford *nw = palloc0(new_npix * sizeof(rtpg_union_welford));

		if (stats->welford)
		{
			for (y = 0; y < stats->height; y++)
				memcpy(nw + ((size_t)(off_y + y) * new_w + (size_t)off_x),
				       stats->welford + ((size_t)y * stats->width),
				       (size_t)stats->width * sizeof(rtpg_union_welford));
			pfree(stats->welford);
		}
		stats->welford = nw;
	}
	else
	{
		rtpg_union_samples *ns = palloc0(new_npix * sizeof(rtpg_union_samples));

		if (stats->samples)
		{
			for (y = 0; y < stats->height; y++)
				memcpy(ns + ((size_t)(off_y + y) * new_w + (size_t)off_x),
				       stats->samples + ((size_t)y * stats->width),
				       (size_t)stats->width * sizeof(rtpg_union_samples));
			pfree(stats->samples);
		}
		stats->samples = ns;
	}

	stats->width = new_w;
	stats->height = new_h;
}

static int
rtpg_union_double_cmp(const void *a, const void *b)
{
	double da = *(const double *)a;
	double db = *(const double *)b;
	int na = isnan(da);
	int nb = isnan(db);

	if (na || nb)
		return na - nb;
	if (da < db)
		return -1;
	if (da > db)
		return 1;
	return 0;
}

static double
rtpg_union_midpoint(double lo, double hi)
{
	double sum;

	if (lo == hi)
		return lo;
	if (!isfinite(lo) || !isfinite(hi))
		return (lo + hi) * 0.5;
	sum = lo + hi;
	return isfinite(sum) ? sum * 0.5 : lo * 0.5 + hi * 0.5;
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
	rtpg_union_stats *stats;
};

typedef struct rtpg_union_arg_t *rtpg_union_arg;
struct rtpg_union_arg_t {
	uint32_t numband; /* number of bandargs */
	rtpg_union_band_arg bandarg;
};

static void
rtpg_union_arg_destroy(rtpg_union_arg arg)
{
	if (arg->bandarg != NULL)
	{
		for (uint32_t i = 0; i < arg->numband; i++)
		{
			bms_free(arg->bandarg[i].scaled);
			rtpg_union_stats_free(arg->bandarg[i].stats);
			arg->bandarg[i].stats = NULL;
			if (!arg->bandarg[i].numraster)
				continue;

			for (uint32_t j = 0; j < arg->bandarg[i].numraster; j++)
				rt_raster_destroy_with_bands(arg->bandarg[i].raster[j]);

			pfree(arg->bandarg[i].raster);
		}

		pfree(arg->bandarg);
	}

	pfree(arg);
}

typedef struct {
	rtpg_union_type type;
	rt_pixtype band_pixtype;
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
		if (pixel->hasnodata && !pixel->collision &&
		    (FLT_EQ(*value, pixel->nodataval) ||
		     rt_pixtype_compare_clamped_values(pixel->band_pixtype, *value, pixel->nodataval)))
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
		pixel.band_pixtype = pixtype;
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
		memset(arg->bandarg[i].raster, 0, sizeof(*arg->bandarg[i].raster) * arg->bandarg[i].numraster);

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

static rtpg_union_arg
rtpg_union_arg_init(MemoryContext aggcontext)
{
	rtpg_union_arg iwr = MemoryContextAlloc(aggcontext, sizeof(struct rtpg_union_arg_t));
	if (iwr == NULL)
		return NULL;

	iwr->numband = 0;
	iwr->bandarg = NULL;
	return iwr;
}

static bool
rtpg_union_init_bandarg_text(rtpg_union_arg iwr, rt_raster raster, rtpg_union_type utype)
{
	uint32_t idx = 0;
	uint32_t numband = 0;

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
			iwr->bandarg = repalloc(iwr->bandarg, sizeof(struct rtpg_union_band_arg_t) * iwr->numband);
			if (iwr->bandarg)
				memset(
				    iwr->bandarg + idx, 0, sizeof(struct rtpg_union_band_arg_t) * (iwr->numband - idx));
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
		return false;

	/* set initial values for bands that are "new" */
	for (uint32_t i = idx; i < iwr->numband; i++)
	{
		iwr->bandarg[i].uniontype = utype;
		iwr->bandarg[i].nband = i;

		if (utype == UT_MEAN || utype == UT_RANGE)
			iwr->bandarg[i].numraster = 2;
		else
			iwr->bandarg[i].numraster = 1;
		iwr->bandarg[i].raster = NULL;
	}

	return true;
}

static bool
rtpg_union_ensure_rasters(rtpg_union_arg iwr)
{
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
			return false;

		memset(iwr->bandarg[i].raster, 0, sizeof(*iwr->bandarg[i].raster) * iwr->bandarg[i].numraster);

		/* add new working rt_raster but only if working raster already exists */
		if (i > 0 && !rt_raster_is_empty(iwr->bandarg[0].raster[0]))
		{
			for (uint32_t j = 0; j < iwr->bandarg[i].numraster; j++)
			{
				iwr->bandarg[i].raster[j] =
				    rt_raster_clone(iwr->bandarg[0].raster[0], 0); /* shallow clone */
				if (iwr->bandarg[i].raster[j] == NULL)
					return false;
			}
		}
	}

	return true;
}

static bool
rtpg_union_stats_expand_extent(rtpg_union_band_arg band, rt_raster in_rast, int *out_x, int *out_y)
{
	rt_raster working;
	rt_raster merged = NULL;
	double offset[4] = {0.0};
	uint16_t old_w;
	uint16_t old_h;
	uint16_t new_w;
	uint16_t new_h;
	int wx;
	int wy;
	int ix;
	int iy;

	if (out_x)
		*out_x = 0;
	if (out_y)
		*out_y = 0;

	if (rt_raster_is_empty(in_rast))
		return true;

	working = band->raster[0];
	if (rt_raster_is_empty(working))
	{
		rtpg_union_stats *new_stats;

		merged = rt_raster_clone(in_rast, 0);
		if (!merged)
			return false;
		new_w = rt_raster_get_width(merged);
		new_h = rt_raster_get_height(merged);
		new_stats = rtpg_union_stats_alloc(band->uniontype, new_w, new_h);
		rtpg_union_stats_free(band->stats);
		band->stats = new_stats;
		rt_raster_destroy_with_bands(working);
		band->raster[0] = merged;
		return true;
	}

	if (!band->stats)
	{
		old_w = rt_raster_get_width(working);
		old_h = rt_raster_get_height(working);
		band->stats = rtpg_union_stats_alloc(band->uniontype, old_w, old_h);
	}

	if (!rt_raster_from_two_rasters(working, in_rast, ET_UNION, &merged, offset))
		return false;

	wx = (int)offset[0];
	wy = (int)offset[1];
	ix = (int)offset[2];
	iy = (int)offset[3];
	new_w = rt_raster_get_width(merged);
	new_h = rt_raster_get_height(merged);
	old_w = band->stats->width;
	old_h = band->stats->height;

	if (new_w != old_w || new_h != old_h || wx != 0 || wy != 0)
	{
		rtpg_union_stats_resize(band->stats, band->uniontype, new_w, new_h, wx, wy);
		rt_raster_destroy_with_bands(working);
		band->raster[0] = merged;
	}
	else
		rt_raster_destroy(merged);

	if (out_x)
		*out_x = ix;
	if (out_y)
		*out_y = iy;
	return true;
}

static void
rtpg_union_stats_accumulate(rtpg_union_band_arg band, rt_raster raster, int nbnodata, const char *caller)
{
	rt_band input;
	uint16_t rw;
	uint16_t rh;
	uint16_t x;
	uint16_t y;
	int off_x = 0;
	int off_y = 0;
	double val;
	bool is_nodata;

	if (rt_raster_is_empty(raster))
		return;

	if (!rt_raster_has_band(raster, band->nband))
	{
		if (!nbnodata)
			elog(ERROR, "%s: Band %d not found for raster", caller, band->nband);
		if (!rtpg_union_stats_expand_extent(band, raster, NULL, NULL))
			elog(ERROR, "%s: Could not expand statistical union extent", caller);
		return;
	}

	if (!rtpg_union_stats_expand_extent(band, raster, &off_x, &off_y))
		elog(ERROR, "%s: Could not expand statistical union extent", caller);

	input = rt_raster_get_band(raster, band->nband);
	band->has_input = true;
	band->result_pixtype = PT_64BF;
	band->result_nodata = get_float8_nan();

	if (rt_band_get_isnodata_flag(input))
		return;

	rw = rt_raster_get_width(raster);
	rh = rt_raster_get_height(raster);

	for (y = 0; y < rh; y++)
	{
		size_t dst_row = (size_t)(off_y + y) * band->stats->width + (size_t)off_x;

		CHECK_FOR_INTERRUPTS();
		for (x = 0; x < rw; x++)
		{
			if (!rt_band_get_pixel(input, x, y, &val, &is_nodata))
				elog(ERROR, "%s: Could not get pixel value from band", caller);
			if (is_nodata)
				continue;

			if (band->uniontype == UT_STDDEV)
				rtpg_union_welford_push(&band->stats->welford[dst_row + x], val);
			else
				rtpg_union_samples_push(&band->stats->samples[dst_row + x], val);
		}
	}
}

static bool
rtpg_union_stats_finalize(rtpg_union_band_arg band, rt_raster *result)
{
	const rtpg_union_stats *stats = band->stats;
	rt_raster out_rast = NULL;
	rt_band out_band = NULL;
	uint8_t *data = NULL;
	size_t npix;
	size_t idx;
	double nan_val = get_float8_nan();
	double nodataval = nan_val;
	bool has_missing = false;
	bool all_missing = true;
	bool has_nan_val = false;
	double *scratch = NULL;
	uint32_t max_count = 0;

	*result = NULL;
	if (!stats || rt_raster_is_empty(band->raster[0]))
		return true;

	npix = (size_t)stats->width * (size_t)stats->height;
	if (npix == 0)
		return true;

	out_rast = rt_raster_clone(band->raster[0], 0);
	if (!out_rast)
		return false;

	if (rt_raster_generate_new_band(out_rast, PT_64BF, 0.0, 0, 0.0, 0) == -1)
	{
		rt_raster_destroy(out_rast);
		return false;
	}
	out_band = rt_raster_get_band(out_rast, 0);
	data = (uint8_t *)rt_band_get_data(out_band);
	if (!data)
	{
		rt_raster_destroy_with_bands(out_rast);
		return false;
	}

	if (band->uniontype == UT_MEDIAN && stats->samples)
	{
		for (idx = 0; idx < npix; idx++)
		{
			if (stats->samples[idx].count > max_count)
				max_count = stats->samples[idx].count;
		}
		if (max_count > 2)
			scratch = palloc((size_t)max_count * sizeof(double));
	}

	for (idx = 0; idx < npix; idx++)
	{
		double val = nan_val;
		bool missing = true;

		if ((idx & 1023U) == 0U)
			CHECK_FOR_INTERRUPTS();

		if (band->uniontype == UT_STDDEV)
		{
			const rtpg_union_welford *w = &stats->welford[idx];

			if (w->count > 0)
			{
				missing = false;
				if (w->count == 1)
					val = isfinite(w->mean) ? 0.0 : nan_val;
				else if (isnan(w->m2))
					val = nan_val;
				else if (isinf(w->m2))
					val = w->m2 > 0.0 ? INFINITY : nan_val;
				else
				{
					double variance = w->m2 / (double)w->count;

					val = variance > 0.0 ? sqrt(variance) : 0.0;
				}
			}
		}
		else
		{
			const rtpg_union_samples *s = &stats->samples[idx];

			if (s->count > 0)
			{
				missing = false;
				if (s->count == 1)
					val = s->vals[0];
				else if (s->count == 2)
				{
					double a = s->vals[0];
					double b = s->vals[1];

					if (rtpg_union_double_cmp(&a, &b) > 0)
					{
						double tmp = a;

						a = b;
						b = tmp;
					}
					val = rtpg_union_midpoint(a, b);
				}
				else
				{
					memcpy(scratch, s->vals, (size_t)s->count * sizeof(double));
					qsort(scratch, s->count, sizeof(double), rtpg_union_double_cmp);
					if ((s->count & 1U) != 0U)
						val = scratch[s->count / 2];
					else
						val = rtpg_union_midpoint(scratch[s->count / 2 - 1],
									  scratch[s->count / 2]);
				}
			}
		}

		if (missing)
			has_missing = true;
		else
		{
			all_missing = false;
			if (isnan(val))
				has_nan_val = true;
		}
		memcpy(data + idx * sizeof(double), &val, sizeof(double));
	}

	if (scratch)
		pfree(scratch);

	if (all_missing)
	{
		rt_band_set_hasnodata_flag(out_band, 1);
		rt_band_set_nodata(out_band, nan_val, NULL);
		rt_band_set_isnodata_flag(out_band, 1);
	}
	else if (has_missing && !has_nan_val)
	{
		rt_band_set_hasnodata_flag(out_band, 1);
		rt_band_set_nodata(out_band, nan_val, NULL);
		rt_band_set_isnodata_flag(out_band, 0);
	}
	else if (has_missing && has_nan_val)
	{
		if (!rt_band_find_unused_nodata(out_band, &nodataval))
		{
			rt_raster_destroy_with_bands(out_rast);
			return false;
		}
		for (idx = 0; idx < npix; idx++)
		{
			bool missing = band->uniontype == UT_STDDEV ? (stats->welford[idx].count == 0)
								    : (stats->samples[idx].count == 0);

			if (missing)
				memcpy(data + idx * sizeof(double), &nodataval, sizeof(double));
		}
		rt_band_set_hasnodata_flag(out_band, 1);
		rt_band_set_nodata(out_band, nodataval, NULL);
		rt_band_set_isnodata_flag(out_band, 0);
	}
	else
	{
		rt_band_set_hasnodata_flag(out_band, 0);
		rt_band_set_isnodata_flag(out_band, 0);
	}

	*result = out_rast;
	return true;
}

static void
rtpg_union_stats_serialize(StringInfo buf, const rtpg_union_band_arg b)
{
	const rtpg_union_stats *stats = b->stats;
	uint8_t has_stats = stats ? 1 : 0;
	size_t npix;
	size_t idx;
	uint32_t nnz = 0;

	appendBinaryStringInfo(buf, (const char *)&has_stats, sizeof(uint8_t));
	if (!has_stats)
		return;

	appendBinaryStringInfo(buf, (const char *)&stats->width, sizeof(uint16_t));
	appendBinaryStringInfo(buf, (const char *)&stats->height, sizeof(uint16_t));
	npix = (size_t)stats->width * (size_t)stats->height;

	if (b->uniontype == UT_STDDEV)
	{
		for (idx = 0; idx < npix; idx++)
		{
			if (stats->welford[idx].count > 0)
				nnz++;
		}
		appendBinaryStringInfo(buf, (const char *)&nnz, sizeof(uint32_t));
		for (idx = 0; idx < npix; idx++)
		{
			const rtpg_union_welford *w = &stats->welford[idx];
			uint32_t pidx;

			if (w->count == 0)
				continue;
			pidx = (uint32_t)idx;
			appendBinaryStringInfo(buf, (const char *)&pidx, sizeof(uint32_t));
			appendBinaryStringInfo(buf, (const char *)&w->count, sizeof(uint64_t));
			appendBinaryStringInfo(buf, (const char *)&w->mean, sizeof(double));
			appendBinaryStringInfo(buf, (const char *)&w->m2, sizeof(double));
		}
	}
	else
	{
		for (idx = 0; idx < npix; idx++)
		{
			if (stats->samples[idx].count > 0)
				nnz++;
		}
		appendBinaryStringInfo(buf, (const char *)&nnz, sizeof(uint32_t));
		for (idx = 0; idx < npix; idx++)
		{
			const rtpg_union_samples *s = &stats->samples[idx];
			uint32_t pidx;
			size_t nbytes;

			if (s->count == 0)
				continue;
			nbytes = (size_t)s->count * sizeof(double);
			if (nbytes > INT_MAX)
				elog(ERROR, "rtpg_union_stats_serialize: Serialized sample array exceeds maximum size");
			pidx = (uint32_t)idx;
			appendBinaryStringInfo(buf, (const char *)&pidx, sizeof(uint32_t));
			appendBinaryStringInfo(buf, (const char *)&s->count, sizeof(uint32_t));
			appendBinaryStringInfo(buf, (const char *)s->vals, (int)nbytes);
		}
	}
}

static void rtpg_union_read_bytes(const char **ptr, size_t *rem, void *dst, size_t len, const char *ctx);

static void
rtpg_union_stats_deserialize(const char **ptr, size_t *rem, rtpg_union_band_arg b, const char *ctx)
{
	uint8_t has_stats = 0;
	uint16_t width = 0;
	uint16_t height = 0;
	uint32_t nnz = 0;
	uint32_t k;
	size_t npix;
	rtpg_union_stats *stats;

	rtpg_union_read_bytes(ptr, rem, &has_stats, sizeof(uint8_t), ctx);
	if (!has_stats)
		return;

	rtpg_union_read_bytes(ptr, rem, &width, sizeof(uint16_t), ctx);
	rtpg_union_read_bytes(ptr, rem, &height, sizeof(uint16_t), ctx);
	stats = rtpg_union_stats_alloc(b->uniontype, width, height);
	npix = (size_t)width * (size_t)height;

	rtpg_union_read_bytes(ptr, rem, &nnz, sizeof(uint32_t), ctx);
	if ((size_t)nnz > npix)
		elog(ERROR, "%s: Invalid statistical entry count %u for grid %ux%u", ctx, nnz, width, height);

	if (b->uniontype == UT_STDDEV)
	{
		for (k = 0; k < nnz; k++)
		{
			uint32_t pidx = 0;
			rtpg_union_welford w = {0};

			rtpg_union_read_bytes(ptr, rem, &pidx, sizeof(uint32_t), ctx);
			if ((size_t)pidx >= npix)
				elog(ERROR, "%s: Invalid pixel index %u in statistical state", ctx, pidx);
			if (stats->welford[pidx].count != 0)
				elog(ERROR, "%s: Duplicate pixel index %u in statistical state", ctx, pidx);
			rtpg_union_read_bytes(ptr, rem, &w.count, sizeof(uint64_t), ctx);
			if (w.count == 0)
				elog(ERROR, "%s: Invalid zero sample count in statistical state", ctx);
			rtpg_union_read_bytes(ptr, rem, &w.mean, sizeof(double), ctx);
			rtpg_union_read_bytes(ptr, rem, &w.m2, sizeof(double), ctx);
			stats->welford[pidx] = w;
		}
	}
	else
	{
		for (k = 0; k < nnz; k++)
		{
			uint32_t pidx = 0;
			uint32_t cnt = 0;
			size_t nbytes;

			rtpg_union_read_bytes(ptr, rem, &pidx, sizeof(uint32_t), ctx);
			if ((size_t)pidx >= npix)
				elog(ERROR, "%s: Invalid pixel index %u in statistical state", ctx, pidx);
			if (stats->samples[pidx].vals)
				elog(ERROR, "%s: Duplicate pixel index %u in statistical state", ctx, pidx);
			rtpg_union_read_bytes(ptr, rem, &cnt, sizeof(uint32_t), ctx);
			if (cnt == 0 || (size_t)cnt > MaxAllocSize / sizeof(double))
				elog(ERROR, "%s: Invalid sample count %u in statistical state", ctx, cnt);
			nbytes = (size_t)cnt * sizeof(double);
			if (*rem < nbytes)
				elog(ERROR, "%s: Truncated serialized aggregate state", ctx);
			stats->samples[pidx].vals = palloc(nbytes);
			memcpy(stats->samples[pidx].vals, *ptr, nbytes);
			*ptr += nbytes;
			*rem -= nbytes;
			stats->samples[pidx].count = cnt;
			stats->samples[pidx].cap = cnt;
		}
	}

	b->stats = stats;
}

static void
rtpg_union_stats_combine(rtpg_union_band_arg b1, const struct rtpg_union_band_arg_t *b2, rt_raster extent_only)
{
	rt_raster src_rast;
	const rtpg_union_stats *s2;
	int off_x = 0;
	int off_y = 0;
	uint16_t y;
	uint16_t x;

	src_rast = b2 ? (b2->raster ? b2->raster[0] : NULL) : extent_only;
	if (rt_raster_is_empty(src_rast))
		return;

	if (!rtpg_union_stats_expand_extent(b1, src_rast, &off_x, &off_y))
		elog(ERROR, "RASTER_union_combinefn: Could not combine statistical raster extents");

	if (!b2 || !b2->stats)
		return;

	s2 = b2->stats;
	if (s2->width != rt_raster_get_width(src_rast) || s2->height != rt_raster_get_height(src_rast))
		elog(ERROR, "RASTER_union_combinefn: Statistical state dimensions do not match raster extent");

	if (b1->uniontype == UT_STDDEV)
	{
		for (y = 0; y < s2->height; y++)
		{
			size_t dst_row = (size_t)(off_y + y) * b1->stats->width + (size_t)off_x;
			size_t src_row = (size_t)y * s2->width;

			CHECK_FOR_INTERRUPTS();
			for (x = 0; x < s2->width; x++)
				rtpg_union_welford_merge(&b1->stats->welford[dst_row + x], &s2->welford[src_row + x]);
		}
	}
	else
	{
		for (y = 0; y < s2->height; y++)
		{
			size_t dst_row = (size_t)(off_y + y) * b1->stats->width + (size_t)off_x;
			size_t src_row = (size_t)y * s2->width;

			CHECK_FOR_INTERRUPTS();
			for (x = 0; x < s2->width; x++)
				rtpg_union_samples_merge(&b1->stats->samples[dst_row + x], &s2->samples[src_row + x]);
		}
	}
}

/* Accumulate a single raster into iwr (must be called in aggcontext). */
static void
rtpg_union_accumulate(rtpg_union_arg iwr, rt_raster raster, int nbnodata, const char *caller)
{
	rt_raster _raster = NULL;
	rt_band _band = NULL;
	bool success = true;
	int isempty[2] = {0};
	int hasband[2] = {0};
	double _offset[4] = {0.};
	rt_iterator itrset;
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

	itrset = palloc(sizeof(struct rt_iterator_t) * 2);
	if (itrset == NULL)
		elog(ERROR, "%s: Could not allocate memory for iterator arguments", caller);

	/* by band to UNION */
	for (uint32_t i = 0; i < iwr->numband; i++)
	{
		rtpg_union_band_arg band = &iwr->bandarg[i];
		bool first_input = false;

		if (rtpg_union_is_stats_type(band->uniontype))
		{
			rtpg_union_stats_accumulate(band, raster, nbnodata, caller);
			continue;
		}

		/* by raster */
		for (uint32_t j = 0; j < band->numraster; j++)
		{
			rt_raster working = iwr->bandarg[i].raster[j];
			rt_band input;
			bool full_working, full_input, copy_lines;

			iraster = NULL;
			reuserast = 0;

			utype = rtpg_union_pass_type(band->uniontype, j);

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
					elog(ERROR, "%s: Could not create internal raster", caller);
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
				elog(ERROR, "%s: Could not run raster iterator function", caller);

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
						elog(ERROR, "%s: Could not add new band to internal raster", caller);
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
							elog(ERROR,
							     "%s: Could not get pixel line from band of working raster",
							     caller);

						POSTGIS_RT_DEBUGF(4,
								  "Setting pixel line at (x, y, length) = (%d, %d, %d)",
								  (int)_offset[0],
								  (int)_offset[1] + y,
								  nvals);
						if (!rt_band_set_pixel_line(
							iband, (int)_offset[0], (int)_offset[1] + y, vals, nvals))
							elog(ERROR,
							     "%s: Could not set pixel line to band of internal raster",
							     caller);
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
						elog(ERROR,
						     "%s: Could not get pixel line from band of working raster",
						     caller);

					POSTGIS_RT_DEBUGF(4,
							  "Setting pixel line at (x, y, length) = (%d, %d, %d)",
							  (int)_offset[2],
							  (int)_offset[3] + y,
							  nvals);
					if (!rt_band_set_pixel_line(
						iband, (int)_offset[2], (int)_offset[3] + y, vals, nvals))
						elog(ERROR,
						     "%s: Could not set pixel line to band of internal raster",
						     caller);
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
			if (!reuserast)
				rt_raster_destroy_with_bands(iwr->bandarg[i].raster[j]);
			iwr->bandarg[i].raster[j] = _raster;
		}
	}

	pfree(itrset);
	if (raster)
		rt_raster_destroy_with_bands(raster);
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
	int nband = 1;
	int nargs = 0;
	int nbnodata = 0; /* 1 if adding bands */

	char *utypename = NULL;
	rtpg_union_type utype = UT_LAST;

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
		iwr = rtpg_union_arg_init(aggcontext);
		if (iwr == NULL)
		{
			MemoryContextSwitchTo(oldcontext);
			elog(ERROR, "RASTER_union_transfn: Could not allocate memory for state variable");
			PG_RETURN_NULL();
		}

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
				POSTGIS_RT_DEBUG(4, "Processing arg 3 as UNION type");
				nbnodata = 1;

				MemoryContextSwitchTo(oldcontext);
				utypename = text_to_cstring(PG_GETARG_TEXT_P(2));
				MemoryContextSwitchTo(aggcontext);
				utype = rtpg_uniontype_index_from_name(rtpg_strtoupper(utypename));
				POSTGIS_RT_DEBUGF(4, "Union type: %s", utypename);

				POSTGIS_RT_DEBUGF(4, "iwr->numband: %u", iwr->numband);
				if (!rtpg_union_init_bandarg_text(iwr, raster, utype))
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

		if (!rtpg_union_ensure_rasters(iwr))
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

	rtpg_union_accumulate(iwr, raster, nbnodata, "RASTER_union_transfn");
	if (pgraster)
		PG_FREE_IF_COPY(pgraster, 1);

	/* switch back to local context */
	MemoryContextSwitchTo(oldcontext);

	POSTGIS_RT_DEBUG(3, "Finished");

	PG_RETURN_POINTER(iwr);
}

/* ST_AsRasterAgg transition function sharing ST_Union's accumulator state. */
PG_FUNCTION_INFO_V1(RASTER_asRasterAgg_transfn);
Datum
RASTER_asRasterAgg_transfn(PG_FUNCTION_ARGS)
{
	MemoryContext aggcontext;
	MemoryContext oldcontext;
	rtpg_union_arg iwr = NULL;
	GSERIALIZED *gser = NULL;
	rt_pgraster *ref_pgraster = NULL;
	rt_raster ref_raster = NULL;
	rt_raster raster = NULL;
	char *pixeltype = NULL;
	char *utypename = NULL;
	bool has_val = false;
	double val = 1.0;
	bool has_nodata = false;
	double nodataval = 0.0;
	bool touched = false;
	bool has_ref = false;
	double scale_x = 0.0, scale_y = 0.0, ul_x = 0.0, ul_y = 0.0, skew_x = 0.0, skew_y = 0.0;
	int32_t ref_srid = SRID_UNKNOWN;
	rtpg_union_type utype = UT_LAST;

	if (!AggCheckCallContext(fcinfo, &aggcontext))
		elog(ERROR, "RASTER_asRasterAgg_transfn: Cannot be called in a non-aggregate context");

	if (!PG_ARGISNULL(0))
		iwr = (rtpg_union_arg)PG_GETARG_POINTER(0);

	if (!PG_ARGISNULL(6))
		utypename = text_to_cstring(PG_GETARG_TEXT_P(6));

	if (!PG_ARGISNULL(1))
	{
		if (!PG_ARGISNULL(3))
		{
			ref_pgraster = (rt_pgraster *)PG_DETOAST_DATUM_SLICE(
			    PG_GETARG_DATUM(3), 0, sizeof(struct rt_raster_serialized_t));
			ref_raster = rt_raster_deserialize(ref_pgraster, TRUE);
			if (!ref_raster)
			{
				PG_FREE_IF_COPY(ref_pgraster, 3);
				if (utypename)
					pfree(utypename);
				elog(ERROR, "RASTER_asRasterAgg_transfn: Could not deserialize reference raster");
			}
			scale_x = rt_raster_get_x_scale(ref_raster);
			scale_y = rt_raster_get_y_scale(ref_raster);
			ul_x = rt_raster_get_x_offset(ref_raster);
			ul_y = rt_raster_get_y_offset(ref_raster);
			skew_x = rt_raster_get_x_skew(ref_raster);
			skew_y = rt_raster_get_y_skew(ref_raster);
			ref_srid = rt_raster_get_srid(ref_raster);
			has_ref = true;
			rt_raster_destroy(ref_raster);
			PG_FREE_IF_COPY(ref_pgraster, 3);
		}

		if (!PG_ARGISNULL(2))
		{
			has_val = true;
			val = PG_GETARG_FLOAT8(2);
		}

		if (!PG_ARGISNULL(4))
		{
			char *raw = text_to_cstring(PG_GETARG_TEXT_P(4));
			pixeltype = rtpg_trim(raw);
			if (pixeltype != raw)
				pfree(raw);
		}

		if (!PG_ARGISNULL(5))
		{
			has_nodata = true;
			nodataval = PG_GETARG_FLOAT8(5);
		}

		if (!PG_ARGISNULL(7))
			touched = PG_GETARG_BOOL(7);

		gser = PG_GETARG_GSERIALIZED_P(1);
		raster = rtpg_asraster_from_ref(gser,
						has_ref,
						scale_x,
						scale_y,
						ul_x,
						ul_y,
						skew_x,
						skew_y,
						ref_srid,
						pixeltype,
						has_val,
						val,
						has_nodata,
						nodataval,
						touched);
		PG_FREE_IF_COPY(gser, 1);
		if (pixeltype)
			pfree(pixeltype);
	}

	if (!raster && !utypename)
	{
		if (iwr == NULL)
			PG_RETURN_NULL();
		PG_RETURN_POINTER(iwr);
	}

	oldcontext = MemoryContextSwitchTo(aggcontext);

	if (iwr == NULL)
	{
		iwr = rtpg_union_arg_init(aggcontext);
		if (iwr == NULL)
		{
			if (raster)
				rt_raster_destroy_with_bands(raster);
			MemoryContextSwitchTo(oldcontext);
			if (utypename)
				pfree(utypename);
			elog(ERROR, "RASTER_asRasterAgg_transfn: Could not allocate memory for state variable");
		}
	}

	if (utypename != NULL)
	{
		rtpg_strtoupper(utypename);
		utype = utypename[0] != '\0' ? rtpg_uniontype_index_from_name(utypename) : UT_LAST;
		if (iwr->bandarg != NULL && iwr->bandarg[0].uniontype != utype)
		{
			if (raster)
				rt_raster_destroy_with_bands(raster);
			MemoryContextSwitchTo(oldcontext);
			pfree(utypename);
			elog(ERROR,
			     "RASTER_asRasterAgg_transfn: Cannot change union operation within an aggregate group");
		}
		if (!rtpg_union_init_bandarg_text(iwr, raster, utype))
		{
			if (raster)
				rt_raster_destroy_with_bands(raster);
			MemoryContextSwitchTo(oldcontext);
			pfree(utypename);
			elog(ERROR, "RASTER_asRasterAgg_transfn: Could not allocate memory for band information");
		}
		if (!rtpg_union_ensure_rasters(iwr))
		{
			if (raster)
				rt_raster_destroy_with_bands(raster);
			MemoryContextSwitchTo(oldcontext);
			pfree(utypename);
			elog(ERROR, "RASTER_asRasterAgg_transfn: Could not allocate memory for working raster(s)");
		}
	}

	if (raster != NULL)
	{
		if (iwr->numband > 0)
			rtpg_union_accumulate(iwr, raster, 1, "RASTER_asRasterAgg_transfn");
		else
			rt_raster_destroy_with_bands(raster);
	}

	MemoryContextSwitchTo(oldcontext);
	if (utypename)
		pfree(utypename);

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
		bool is_stats = rtpg_union_is_stats_type(band->uniontype);
		bool finalize =
		    is_stats || band->uniontype == UT_SUM || band->uniontype == UT_MEAN || band->uniontype == UT_RANGE;

		if (is_stats)
		{
			if (!band->has_input || !band->stats)
				continue;

			if (!rtpg_union_stats_finalize(band, &_raster))
			{
				pfree(itrset);
				rtpg_union_arg_destroy(iwr);
				if (_rtn != NULL)
					rt_raster_destroy_with_bands(_rtn);
				elog(ERROR, "RASTER_union_finalfn: Could not finalize statistical union band");
				PG_RETURN_NULL();
			}
			if (!_raster)
				continue;
		}
		else
		{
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

				success = rtpg_union_iterator(itrset,
							      band,
							      band->uniontype,
							      pixtype,
							      hasnodata,
							      nodataval,
							      NULL,
							      false,
							      NULL,
							      &_raster);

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
	dst->stats = rtpg_union_stats_copy(src->stats, src->uniontype);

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

		if (rtpg_union_is_stats_type(b->uniontype))
			rtpg_union_stats_serialize(&buf, b);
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
					rt_raster_destroy_with_bands(raw);
					pfree(pgr);
				}
			}

			if (rtpg_union_is_stats_type(b->uniontype))
				rtpg_union_stats_deserialize(&ptr, &rem, b, "RASTER_union_deserialfn");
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
	/* The aligned merge tests both inputs against nd1. Two markers
	 * within FLT_EPSILON can classify the same pixel differently. */
	return nd1 == nd2 || (isnan(nd1) && isnan(nd2));
}

static inline int64_t
rtpg_union_read_int(const uint8_t *p, rt_pixtype pt)
{
	switch (pt)
	{
	case PT_8BSI: {
		int8_t v;
		memcpy(&v, p, sizeof(v));
		return v;
	}
	case PT_8BUI: {
		uint8_t v;
		memcpy(&v, p, sizeof(v));
		return v;
	}
	case PT_16BSI: {
		int16_t v;
		memcpy(&v, p, sizeof(v));
		return v;
	}
	case PT_16BUI: {
		uint16_t v;
		memcpy(&v, p, sizeof(v));
		return v;
	}
	case PT_32BSI: {
		int32_t v;
		memcpy(&v, p, sizeof(v));
		return v;
	}
	case PT_32BUI: {
		uint32_t v;
		memcpy(&v, p, sizeof(v));
		return v;
	}
	default:
		return 0;
	}
}

static inline void
rtpg_union_write_int(uint8_t *p, rt_pixtype pt, int64_t val)
{
	switch (pt)
	{
	case PT_8BSI: {
		int8_t v = (int8_t)val;
		memcpy(p, &v, sizeof(v));
		break;
	}
	case PT_8BUI: {
		uint8_t v = (uint8_t)val;
		memcpy(p, &v, sizeof(v));
		break;
	}
	case PT_16BSI: {
		int16_t v = (int16_t)val;
		memcpy(p, &v, sizeof(v));
		break;
	}
	case PT_16BUI: {
		uint16_t v = (uint16_t)val;
		memcpy(p, &v, sizeof(v));
		break;
	}
	case PT_32BSI: {
		int32_t v = (int32_t)val;
		memcpy(p, &v, sizeof(v));
		break;
	}
	case PT_32BUI: {
		uint32_t v = (uint32_t)val;
		memcpy(p, &v, sizeof(v));
		break;
	}
	default:
		break;
	}
}

static inline int64_t
rtpg_union_cast_int_nodata(double nd, rt_pixtype pt)
{
	long long nd_ll = llround(nd);
	switch (pt)
	{
	case PT_8BSI:
		return (int8_t)nd_ll;
	case PT_8BUI:
		return (uint8_t)nd_ll;
	case PT_16BSI:
		return (int16_t)nd_ll;
	case PT_16BUI:
		return (uint16_t)nd_ll;
	case PT_32BSI:
		return (int32_t)nd_ll;
	case PT_32BUI:
		return (uint32_t)nd_ll;
	default:
		return 0;
	}
}

static inline void
rtpg_union_merge_int_row(uint8_t *drow,
			 const uint8_t *srow,
			 uint16_t width,
			 rtpg_union_type utype,
			 bool h1,
			 bool h2,
			 double nd1,
			 rt_pixtype pt)
{
	size_t elem_sz = (size_t)rt_pixtype_size(pt);
	int64_t ndv = rtpg_union_cast_int_nodata(nd1, pt);

	for (uint16_t x = 0; x < width; x++)
	{
		size_t off = (size_t)x * elem_sz;
		int64_t sv = rtpg_union_read_int(srow + off, pt);
		int64_t dv;

		if (h2 && sv == ndv)
			continue;

		dv = rtpg_union_read_int(drow + off, pt);
		if (utype == UT_LAST)
			dv = sv;
		else if (utype == UT_FIRST)
		{
			if (h1 && dv == ndv)
				dv = sv;
			else
				continue;
		}
		else if (utype == UT_MIN)
			dv = (h1 && dv == ndv) || sv < dv ? sv : dv;
		else if (utype == UT_MAX)
			dv = (h1 && dv == ndv) || sv > dv ? sv : dv;

		rtpg_union_write_int(drow + off, pt, dv);
	}
}

static inline bool
rtpg_union_merge_flt_row(uint8_t *drow,
			 const uint8_t *srow,
			 uint16_t width,
			 rtpg_union_type utype,
			 bool h1,
			 bool h2,
			 double nd1,
			 bool is_f64)
{
	bool nd_nan = h1 && isnan(nd1);
	size_t elem_sz = is_f64 ? sizeof(double) : sizeof(float);

	for (uint16_t x = 0; x < width; x++)
	{
		size_t off = (size_t)x * elem_sz;
		double sv, dv;
		bool s_is_nd, d_is_nd;

		if (is_f64)
			memcpy(&sv, srow + off, sizeof(double));
		else
		{
			float f;
			memcpy(&f, srow + off, sizeof(float));
			sv = (double)f;
		}
		s_is_nd = h2 && (nd_nan ? isnan(sv) : FLT_EQ(sv, nd1));
		if (s_is_nd)
			continue;

		if (is_f64)
			memcpy(&dv, drow + off, sizeof(double));
		else
		{
			float f;
			memcpy(&f, drow + off, sizeof(float));
			dv = (double)f;
		}
		d_is_nd = h1 && (nd_nan ? isnan(dv) : FLT_EQ(dv, nd1));

		if (utype == UT_SUM)
		{
			if (d_is_nd)
				dv = sv;
			else
			{
				double sum = dv + sv;
				if ((isinf(sum) && isfinite(dv) && isfinite(sv)) || (h1 && FLT_EQ(sum, nd1)))
					return false;
				dv = sum;
			}
		}
		else if (utype == UT_LAST)
			dv = sv;
		else if (utype == UT_FIRST)
		{
			if (d_is_nd)
				dv = sv;
			else
				continue;
		}
		else if (utype == UT_MIN)
			dv = d_is_nd ? sv : float8_min(dv, sv);
		else if (utype == UT_MAX)
			dv = d_is_nd ? sv : float8_max(dv, sv);

		if (is_f64)
			memcpy(drow + off, &dv, sizeof(double));
		else
		{
			float f = (float)dv;
			memcpy(drow + off, &f, sizeof(float));
		}
	}
	return true;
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
					rtpg_union_merge_int_row(drow, srow, w2_w, utype, h1, h2, nd1, PT_8BSI);
					break;
				case PT_8BUI:
					rtpg_union_merge_int_row(drow, srow, w2_w, utype, h1, h2, nd1, PT_8BUI);
					break;
				case PT_16BSI:
					rtpg_union_merge_int_row(drow, srow, w2_w, utype, h1, h2, nd1, PT_16BSI);
					break;
				case PT_16BUI:
					rtpg_union_merge_int_row(drow, srow, w2_w, utype, h1, h2, nd1, PT_16BUI);
					break;
				case PT_32BSI:
					rtpg_union_merge_int_row(drow, srow, w2_w, utype, h1, h2, nd1, PT_32BSI);
					break;
				case PT_32BUI:
					rtpg_union_merge_int_row(drow, srow, w2_w, utype, h1, h2, nd1, PT_32BUI);
					break;
				case PT_32BF:
					if (!rtpg_union_merge_flt_row(drow, srow, w2_w, utype, h1, h2, nd1, false))
					{
						if (!reuserast)
							rt_raster_destroy_with_bands(dst);
						return false;
					}
					break;
				case PT_64BF:
					if (!rtpg_union_merge_flt_row(drow, srow, w2_w, utype, h1, h2, nd1, true))
					{
						if (!reuserast)
							rt_raster_destroy_with_bands(dst);
						return false;
					}
					break;
				default:
					if (!reuserast)
						rt_raster_destroy_with_bands(dst);
					return false;
				}
			}
		}
	}

	if (h1 && (!rt_band_get_isnodata_flag(bw1) || !all_nodata2))
		rt_band_set_isnodata_flag(bdst, 0);

	if (!reuserast)
	{
		rt_raster_destroy_with_bands(w1);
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
		rt_raster_destroy_with_bands(w1);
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

	rt_raster_destroy_with_bands(w1);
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

		if (rtpg_union_is_stats_type(b1->uniontype))
		{
			rtpg_union_stats_combine(b1, b2, NULL);
			continue;
		}

		for (uint32_t j = 0; j < b1->numraster; j++)
		{
			rtpg_union_type utype = rtpg_union_pass_type(b1->uniontype, j);

			rtpg_union_merge_working(itrset, b1, j, utype, b2->raster ? b2->raster[j] : NULL, b2->scaled);
		}
	}

	if (state1->numband > state2->numband)
	{
		rt_raster src_ext =
		    (state2->numband > 0 && state2->bandarg[0].numraster > 0 && state2->bandarg[0].raster)
			? state2->bandarg[0].raster[0]
			: NULL;
		if (!rt_raster_is_empty(src_ext))
		{
			rt_raster placeholder = rt_raster_clone(src_ext, 0);
			for (uint32_t i = state2->numband; i < state1->numband; i++)
			{
				rtpg_union_band_arg b1 = &state1->bandarg[i];

				if (rtpg_union_is_stats_type(b1->uniontype))
				{
					rtpg_union_stats_combine(b1, NULL, placeholder);
					continue;
				}
				for (uint32_t j = 0; j < b1->numraster; j++)
				{
					rtpg_union_type utype = rtpg_union_pass_type(b1->uniontype, j);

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


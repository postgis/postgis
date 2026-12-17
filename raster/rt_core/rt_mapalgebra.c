/*
 *
 * WKTRaster - Raster Types for PostGIS
 *
 * Copyright (C) 2011-2013 Regents of the University of California
 *   <bkpark@ucdavis.edu>
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 * Copyright (C) 2010-2011 Jorge Arevalo <jorge.arevalo@deimos-space.com>
 * Copyright (C) 2010-2011 David Zwarg <dzwarg@azavea.com>
 * Copyright (C) 2009-2011 Pierre Racine <pierre.racine@sbf.ulaval.ca>
 * Copyright (C) 2009-2011 Mateusz Loskot <mateusz@loskot.net>
 * Copyright (C) 2008-2009 Sandro Santilli <strk@kbt.io>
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

#include "librtcore.h"
#include "librtcore_internal.h"

/******************************************************************************
 * rt_band_reclass()
 ******************************************************************************/

static inline double
rt_band_reclass_round_integer(rt_pixtype pixtype, double nv)
{
	switch (pixtype)
	{
	case PT_1BB:
	case PT_2BUI:
	case PT_4BUI:
	case PT_8BSI:
	case PT_8BUI:
	case PT_16BSI:
	case PT_16BUI:
	case PT_32BSI:
	case PT_32BUI:
		return round(nv);
	default:
		return nv;
	}
}

/* Keep the ordinary reclassification operation order for the same rounding.
 * Halve the endpoints before subtracting when the full span would overflow. */
static double
rt_grayscale_scale(double value, double minimum, double maximum)
{
	if (value <= minimum)
		return 0;
	if (value >= maximum)
		return 255;

	/* The rounded limit can equal maximum even if the span overflows. */
	if (minimum < 0 && maximum >= DBL_MAX + minimum)
	{
		double offset = value * 0.5 - minimum * 0.5;
		double span = maximum * 0.5 - minimum * 0.5;
		return (offset / span) * 255;
	}

	double offset = value - minimum;
	double span = maximum - minimum;
	if (offset >= DBL_MAX / 255)
		return (offset / span) * 255;

	return (offset * 255) / span;
}

static rt_band
rt_band_reclass_impl(rt_band srcband,
		     rt_pixtype pixtype,
		     uint32_t hasnodata,
		     double nodataval,
		     rt_reclassexpr *exprset,
		     int exprcount,
		     bool grayscale_range)
{
	rt_band band = NULL;
	uint16_t width = 0;
	uint16_t height = 0;
	size_t memsize = 0;
	void *mem = NULL;
	uint32_t src_hasnodata = 0;
	double src_nodataval = 0.0;
	int isnodata = 0;

	int rtn;
	uint32_t x;
	uint32_t y;
	int i;
	double or = 0;
	double ov = 0;
	double nr = 0;
	double nv = 0;
	int do_nv = 0;
	rt_reclassexpr expr = NULL;

	assert(NULL != srcband);
	assert(NULL != exprset && exprcount > 0);
	RASTER_DEBUGF(4, "exprcount = %d", exprcount);
	RASTER_DEBUGF(4, "exprset @ %p", exprset);

	/* source nodata */
	src_hasnodata = rt_band_get_hasnodata_flag(srcband);
	if (src_hasnodata)
		rt_band_get_nodata(srcband, &src_nodataval);

	/* size of memory block to allocate */
	width = rt_band_get_width(srcband);
	height = rt_band_get_height(srcband);
	if (!rt_band_data_size(__func__, width, height, rt_pixtype_size_for(__func__, pixtype), SIZE_MAX, &memsize))
		return NULL;
	mem = rtalloc(memsize);
	if (!mem)
	{
		rterror("rt_band_reclass: Could not allocate memory for band");
		return 0;
	}

	band = rt_band_new_inline(width, height, pixtype, hasnodata, nodataval, mem);
	if (!band)
	{
		rterror("rt_band_reclass: Could not create new band");
		rtdealloc(mem);
		return 0;
	}
	rt_band_set_ownsdata_flag(band, 1); /* we DO own this data!!! */
	rt_band_init_value(band, hasnodata ? nodataval : 0.0);

	RASTER_DEBUGF(3, "rt_band_reclass: new band @ %p", band);

	for (x = 0; x < width; x++)
	{
		for (y = 0; y < height; y++)
		{
			rtn = rt_band_get_pixel(srcband, x, y, &ov, &isnodata);

			/* error getting value, skip */
			if (rtn != ES_NONE)
			{
				RASTER_DEBUGF(3, "Cannot get value at %d, %d", x, y);
				continue;
			}
			/* Grayscale initializes non-finite channel pixels to NODATA. */
			if (grayscale_range && !isfinite(ov))
				continue;
			RASTER_DEBUGF(4, "(x, y, ov, isnodata) = (%d, %d, %f, %d)", x, y, ov, isnodata);

			do
			{
				do_nv = 0;

				/* no data*/
				if (hasnodata && isnodata)
				{
					do_nv = 1;
					break;
				}

				for (i = 0; i < exprcount; i++)
				{
					expr = exprset[i];

					/* ov matches min and max*/
					if (FLT_EQ(expr->src.min, ov) && FLT_EQ(expr->src.max, ov))
					{
						do_nv = 1;
						break;
					}

					/* process min */
					if ((expr->src.exc_min && (expr->src.min > ov || FLT_EQ(expr->src.min, ov))) ||
					    (expr->src.inc_min && (expr->src.min < ov || FLT_EQ(expr->src.min, ov))) ||
					    (expr->src.min < ov))
					{
						/* process max */
						if ((expr->src.exc_max &&
						     (ov > expr->src.max || FLT_EQ(expr->src.max, ov))) ||
						    (expr->src.inc_max &&
						     (ov < expr->src.max || FLT_EQ(expr->src.max, ov))) ||
						    (ov < expr->src.max))
						{
							do_nv = 1;
							break;
						}
					}
				}
			} while (0);

			/* no expression matched, do not continue */
			if (!do_nv)
				continue;
			RASTER_DEBUGF(3, "Using exprset[%d] unless NODATA", i);

			/* converting a value from one range to another range
			OldRange = (OldMax - OldMin)
			NewRange = (NewMax - NewMin)
			NewValue = (((OldValue - OldMin) * NewRange) / OldRange) + NewMin
			*/

			/* NODATA */
			if (hasnodata && isnodata)
			{
				nv = nodataval;
			}
			else if (grayscale_range)
			{
				nv = rt_grayscale_scale(ov, expr->src.min, expr->src.max);
			}
			/*
				"src" min and max is the same, prevent division by zero
				set nv to "dst" min, which should be the same as "dst" max
			*/
			else if (FLT_EQ(expr->src.max, expr->src.min))
			{
				nv = expr->dst.min;
			}
			else
			{
				or = expr->src.max - expr->src.min;
				nr = expr->dst.max - expr->dst.min;
				nv = (((ov - expr->src.min) * nr) / or) + expr->dst.min;

				/* if dst range is from high to low */
				if (expr->dst.min > expr->dst.max)
				{
					if (nv > expr->dst.min)
						nv = expr->dst.min;
					else if (nv < expr->dst.max)
						nv = expr->dst.max;
				}
				/* if dst range is from low to high */
				else
				{
					if (nv < expr->dst.min)
						nv = expr->dst.min;
					else if (nv > expr->dst.max)
						nv = expr->dst.max;
				}
			}

			/* round the value for integers */
			nv = rt_band_reclass_round_integer(pixtype, nv);

			RASTER_DEBUGF(4,
				      "(%d, %d) ov: %f or: %f - %f nr: %f - %f nv: %f",
				      x,
				      y,
				      ov,
				      (NULL != expr) ? expr->src.min : 0,
				      (NULL != expr) ? expr->src.max : 0,
				      (NULL != expr) ? expr->dst.min : 0,
				      (NULL != expr) ? expr->dst.max : 0,
				      nv);
			if (rt_band_set_pixel(band, x, y, nv, NULL) != ES_NONE)
			{
				rterror("rt_band_reclass: Could not assign value to new band");
				rt_band_destroy(band);
				rtdealloc(mem);
				return 0;
			}

			expr = NULL;
		}
	}

	return band;
}

/**
 * Returns new band with values reclassified
 *
 * @param srcband : the band who's values will be reclassified
 * @param pixtype : pixel type of the new band
 * @param hasnodata : indicates if the band has a nodata value
 * @param nodataval : nodata value for the new band
 * @param exprset : array of rt_reclassexpr structs
 * @param exprcount : number of elements in expr
 *
 * @return a new rt_band or NULL on error
 */
rt_band
rt_band_reclass(rt_band srcband,
		rt_pixtype pixtype,
		uint32_t hasnodata,
		double nodataval,
		rt_reclassexpr *exprset,
		int exprcount)
{ return rt_band_reclass_impl(srcband, pixtype, hasnodata, nodataval, exprset, exprcount, false); }

rt_band
rt_band_reclass_grayscale(rt_band srcband)
{
	double minimum = INFINITY;
	double maximum = -INFINITY;
	bool hasnodata = rt_band_get_hasnodata_flag(srcband);
	int width = rt_band_get_width(srcband);
	int height = rt_band_get_height(srcband);

	/* Non-finite values cannot participate in an 8-bit luminance. Treat
	 * them as missing regardless of the source band's NODATA metadata. */
	if (!rt_band_get_isnodata_flag(srcband))
	{
		for (int y = 0; y < height; y++)
		{
			for (int x = 0; x < width; x++)
			{
				double value;
				int isnodata;
				if (rt_band_get_pixel(srcband, x, y, &value, &isnodata) != ES_NONE)
					return NULL;
				if (isnodata || !isfinite(value))
				{
					hasnodata = true;
					continue;
				}
				if (value < minimum)
					minimum = value;
				if (value > maximum)
					maximum = value;
			}
		}
	}
	if (minimum > maximum)
		minimum = maximum = 0;

	struct rt_reclassexpr_t range = {
	    .src = {.min = minimum, .max = maximum, .inc_min = 1, .inc_max = 1},
	    .dst = {.min = 0, .max = 255},
	};
	rt_reclassexpr expr = &range;
	/* The intermediate band keeps white (255) distinct from NODATA (256). */
	return rt_band_reclass_impl(srcband, hasnodata ? PT_16BUI : PT_8BUI, hasnodata, 256, &expr, 1, true);
}

/*
 * Pre-sorting the classpairs allows us to use bsearch
 * on the array of classpairs in the pixel reclassification
 * step later on.
 */
static int
rt_classpair_cmp(const void *aptr, const void *bptr)
{
	struct rt_classpair_t *a = (struct rt_classpair_t *)aptr;
	struct rt_classpair_t *b = (struct rt_classpair_t *)bptr;
	if (a->src < b->src)
		return -1;
	else if (a->src > b->src)
		return 1;
	else
		return 0;
}

/**
 * Returns new band with values reclassified
 *
 * @param srcband : the band who's values will be reclassified
 * @param map : rt_reclassmap with src->dst mappings
 * @param hasnodata : indicates if the user is supplying a nodata
 * @param nodataval : user supplied nodata value for the new band
 *
 * @return a new rt_band or NULL on error
 */
rt_band
rt_band_reclass_exact(rt_band srcband, rt_reclassmap map, uint32_t hasnodata, double nodataval)
{
	rt_band band = NULL;
	uint16_t width = 0;
	uint16_t height = 0;
	size_t memsize = 0;
	void *mem = NULL;
	uint32_t src_hasnodata = 0;
	rt_pixtype pixtype;

	assert(NULL != srcband);
	assert(NULL != map);

	/* Validate that the map has consistent array lengths */
	if (map->count == 0)
		rterror("%s: reclassification map must contain at least one class pair", __func__);

	/* Need a nodataval from somewhere */
	src_hasnodata = rt_band_get_hasnodata_flag(srcband);
	if (!(src_hasnodata || hasnodata))
		rterror("%s: source band missing nodata value and nodata value not supplied", __func__);

	/*
	 * Use the nodata value of the input in the case where user
	 * does not supply a nodataval
	 */
	if (!hasnodata && src_hasnodata)
	{
		rt_band_get_nodata(srcband, &nodataval);
		hasnodata = src_hasnodata;
	}

	/* size of memory block to allocate */
	width = rt_band_get_width(srcband);
	height = rt_band_get_height(srcband);
	pixtype = map->dsttype;
	if (!rt_band_data_size(__func__, width, height, rt_pixtype_size_for(__func__, pixtype), SIZE_MAX, &memsize))
		return NULL;
	mem = rtalloc(memsize);
	if (!mem)
	{
		rterror("%s: Could not allocate memory for band", __func__);
		return NULL;
	}

	band = rt_band_new_inline(width, height, pixtype, hasnodata, nodataval, mem);
	if (!band)
	{
		rterror("%s: Could not add band to raster. Aborting", __func__);
		rtdealloc(mem);
		return NULL;
	}
	rt_band_set_ownsdata_flag(band, 1); /* we own this data */

	/*
	 * apply nodata as baseline value and then only
	 * map in values that match our map
	 */
	rt_band_init_value(band, nodataval);

	/*
	 * Put the rt_classpairs in order of source value
	 * so we can bsearch them
	 */
	qsort(map->pairs, map->count, sizeof(struct rt_classpair_t), rt_classpair_cmp);

	for (uint32_t x = 0; x < width; x++)
	{
		for (uint32_t y = 0; y < height; y++)
		{
			int isnodata;
			double nv = nodataval;
			struct rt_classpair_t query = {0.0, 0.0};
			struct rt_classpair_t *rslt;

			/* get pixel, skip on error */
			if (rt_band_get_pixel(srcband, x, y, &query.src, &isnodata) != ES_NONE)
				continue;

			/* output was already initialized to nodataval */
			if (isnodata)
				continue;
			/*
			 * Look for pixel value in map.
			 * If not in map, skip, leaving the nodata value in place.
			 * Otherwise continue and replace with new value
			 */
			rslt = bsearch(&query, map->pairs, map->count, sizeof(struct rt_classpair_t), rt_classpair_cmp);
			if (!rslt)
				continue;
			else
				nv = rslt->dst;

			/* round the new value for integer pixel types */
			nv = rt_band_reclass_round_integer(pixtype, nv);

			if (rt_band_set_pixel(band, x, y, nv, NULL) != ES_NONE)
			{
				rterror("%s: Could not assign value to new band", __func__);
				rt_band_destroy(band);
				rtdealloc(mem);
				return NULL;
			}
		}
	}

	return band;
}

/******************************************************************************
 * rt_raster_iterator()
 ******************************************************************************/

struct _rti_mask_cell {
	uint16_t row, col;
};

typedef struct _rti_iterator_arg_t *_rti_iterator_arg;
struct _rti_iterator_arg_t {
	uint32_t count;

	rt_raster *raster;
	int *isempty;
	double **offset;
	int *width;
	int *height;

	struct {
		rt_band *rtband;
		int *hasnodata;
		int *isnodata;
		double *nodataval;
		double *minval;
	} band;

	struct {
		uint32_t rows;
		uint32_t columns;
	} dimension;

	struct {
		double **values;
		int **nodata;
	} empty;

	struct _rti_mask_cell *cells;
	uint32_t ncell;
	bool sparse;
	bool optimize_weighted_zeros;
	bool previous_window_interior;

	uint8_t *dynamic_nodata_pixels;
	rt_iterator_arg arg;
};

static _rti_iterator_arg
_rti_iterator_arg_init()
{
	_rti_iterator_arg _param;

	_param = rtalloc(sizeof(struct _rti_iterator_arg_t));
	if (_param == NULL)
	{
		rterror("_rti_iterator_arg_init: Could not allocate memory for _rti_iterator_arg");
		return NULL;
	}

	_param->count = 0;

	_param->raster = NULL;
	_param->isempty = NULL;
	_param->offset = NULL;
	_param->width = NULL;
	_param->height = NULL;

	_param->band.rtband = NULL;
	_param->band.hasnodata = NULL;
	_param->band.isnodata = NULL;
	_param->band.nodataval = NULL;
	_param->band.minval = NULL;

	_param->dimension.rows = 0;
	_param->dimension.columns = 0;

	_param->empty.values = NULL;
	_param->empty.nodata = NULL;
	_param->dynamic_nodata_pixels = NULL;

	_param->cells = NULL;
	_param->ncell = 0;
	_param->sparse = false;
	_param->optimize_weighted_zeros = false;
	_param->previous_window_interior = false;
	_param->arg = NULL;

	return _param;
}

static void
_rti_iterator_arg_destroy(_rti_iterator_arg _param)
{
	uint32_t i = 0;

	if (_param->cells)
		rtdealloc(_param->cells);
	if (_param->raster != NULL)
		rtdealloc(_param->raster);
	if (_param->isempty != NULL)
		rtdealloc(_param->isempty);
	if (_param->width != NULL)
		rtdealloc(_param->width);
	if (_param->height != NULL)
		rtdealloc(_param->height);

	if (_param->band.rtband != NULL)
		rtdealloc(_param->band.rtband);
	if (_param->band.hasnodata != NULL)
		rtdealloc(_param->band.hasnodata);
	if (_param->band.isnodata != NULL)
		rtdealloc(_param->band.isnodata);
	if (_param->band.nodataval != NULL)
		rtdealloc(_param->band.nodataval);
	if (_param->band.minval != NULL)
		rtdealloc(_param->band.minval);

	if (_param->offset != NULL)
	{
		for (i = 0; i < _param->count; i++)
		{
			if (_param->offset[i] == NULL)
				continue;
			rtdealloc(_param->offset[i]);
		}
		rtdealloc(_param->offset);
	}

	if (_param->empty.values != NULL)
	{
		for (i = 0; i < _param->dimension.rows; i++)
		{
			if (_param->empty.values[i] == NULL)
				continue;
			rtdealloc(_param->empty.values[i]);
		}
		rtdealloc(_param->empty.values);
	}
	if (_param->empty.nodata != NULL)
	{
		for (i = 0; i < _param->dimension.rows; i++)
		{
			if (_param->empty.nodata[i] == NULL)
				continue;
			rtdealloc(_param->empty.nodata[i]);
		}
		rtdealloc(_param->empty.nodata);
	}

	if (_param->dynamic_nodata_pixels)
		rtdealloc(_param->dynamic_nodata_pixels);

	if (_param->arg != NULL)
	{
		if (_param->arg->values != NULL)
			rtdealloc(_param->arg->values);
		if (_param->arg->nodata != NULL)
			rtdealloc(_param->arg->nodata);
		if (_param->arg->src_pixel != NULL)
		{
			for (i = 0; i < _param->count; i++)
			{
				if (_param->arg->src_pixel[i] == NULL)
					continue;
				rtdealloc(_param->arg->src_pixel[i]);
			}

			rtdealloc(_param->arg->src_pixel);
		}

		rtdealloc(_param->arg);
	}

	rtdealloc(_param);
}

static rt_errorstate
_rti_iterator_fail(_rti_iterator_arg _param, rt_band rtnband, rt_raster rtnrast, const char *message)
{
	_rti_iterator_arg_destroy(_param);
	if (rtnband)
		rt_band_destroy(rtnband);
	rt_raster_destroy(rtnrast);
	if (message)
		rterror("rt_raster_iterator: %s", message);
	return ES_ERROR;
}

static bool
_rti_pixel_is_marked(const uint8_t *mask, size_t pixel)
{ return (mask[pixel >> 3] & (1u << (pixel & 7))) != 0; }

static void
_rti_mark_pixel(uint8_t *mask, size_t pixel)
{ mask[pixel >> 3] |= 1u << (pixel & 7); }

/* Use magnitude bits as consecutive keys for finite floats of magnitude >= 2. */
#define RT_NODATA_FLOAT32_FIRST 0x40000000u
#define RT_NODATA_FLOAT32_COUNT (0x7f800000u - RT_NODATA_FLOAT32_FIRST)
#define RT_NODATA_FLOAT16_MAX 0x7bff
#define RT_NODATA_FLOAT16_NAN (2 * RT_NODATA_FLOAT16_MAX + 1)

static double
_rti_nodata_candidate(rt_pixtype pixtype, double minimum, size_t index)
{
	switch (pixtype)
	{
	case PT_16BF: {
		if (index == RT_NODATA_FLOAT16_NAN)
			return NAN;
		int32_t key = (int32_t)index - RT_NODATA_FLOAT16_MAX;
		uint16_t bits = key < 0 ? 0x8000 | -key : key;
		return rt_util_float16_to_float(bits);
	}
	case PT_32BF: {
		uint32_t bits = RT_NODATA_FLOAT32_FIRST + (index % RT_NODATA_FLOAT32_COUNT);
		if (index >= RT_NODATA_FLOAT32_COUNT)
			bits |= 0x80000000u;
		float value;
		memcpy(&value, &bits, sizeof(value));
		return value;
	}
	case PT_64BF:
		return index + 1;
	default:
		return minimum + index;
	}
}

static void
_rti_mark_nodata_candidates(uint8_t *used, size_t count, rt_pixtype pixtype, double minimum, double value)
{
	if (pixtype == PT_16BF)
	{
		if (isnan(value))
		{
			_rti_mark_pixel(used, RT_NODATA_FLOAT16_NAN);
			return;
		}
		/* Half-float subnormals are 2^-24 apart. With the band comparison
		 * tolerance of 2^-23, at most two neighbours on each side collide. */
		uint16_t bits = rt_util_float_to_float16(value);
		int32_t magnitude = bits & 0x7fffu;
		int32_t key = RT_NODATA_FLOAT16_MAX + (bits & 0x8000u ? -magnitude : magnitude);
		for (int32_t i = key - 2; i <= key + 2; i++)
		{
			if (i >= 0 && i < RT_NODATA_FLOAT16_NAN &&
			    FLT_EQ(value, _rti_nodata_candidate(pixtype, minimum, i)))
				_rti_mark_pixel(used, i);
		}
		return;
	}

	double key;
	if (pixtype == PT_32BF)
	{
		/* From 2 onwards, adjacent IEEE float32 values differ by more
		 * than FLT_EPSILON. The predecessor of 2 can still collide. */
		float abs_value = fabs(value);
		if (!isfinite(abs_value) || abs_value < 2.0 - FLT_EPSILON)
			return;
		abs_value = fmaxf(abs_value, 2.0f);
		uint32_t bits;
		memcpy(&bits, &abs_value, sizeof(bits));
		key = bits - RT_NODATA_FLOAT32_FIRST;
		if (signbit(value))
			key += RT_NODATA_FLOAT32_COUNT;
	}
	else if (pixtype == PT_64BF)
	{
		double nearest_integer = round(value);
		if (!FLT_EQ(nearest_integer, value))
			return;
		key = nearest_integer - 1;
	}
	else
		key = value - minimum;

	if (key >= 0 && key < count)
		_rti_mark_pixel(used, (size_t)key);
}

/*
 * GDAL mask bands compare both float and double samples with a relative
 * tolerance of 2 * FLT_EPSILON * abs(sample + marker). Keep a marker in
 * the middle of an empty group of 32 consecutive floats. Even
 * after rounding a double to float, the nearest sample in another group
 * is over 15 float steps away, while the tolerance is at most 8 steps.
 * Starting at 2 also avoids PostGIS's absolute tolerance. Stay below
 * 2^103 so adding the marker to FLT_MAX cannot overflow the GDAL sum.
 */
#define RT_MASK_GROUP_SIZE 32u
#define RT_MASK_GROUP_COUNT (2 * ((0x73000000u - RT_NODATA_FLOAT32_FIRST) / RT_MASK_GROUP_SIZE))

static double
_rti_mask_candidate(size_t index)
{
	uint32_t bits = RT_NODATA_FLOAT32_FIRST + (index / 2) * RT_MASK_GROUP_SIZE + RT_MASK_GROUP_SIZE / 2;
	float value;
	memcpy(&value, &bits, sizeof(value));
	return (index & 1) ? -value : value;
}

static void
_rti_mark_mask_candidate(uint8_t *used, size_t count, double value)
{
	if (!(fabs(value) >= 2.0 && fabs(value) < 0x1p103))
		return;

	float sample = (float)fabs(value);
	uint32_t bits;
	memcpy(&bits, &sample, sizeof(bits));
	size_t index = 2 * ((bits - RT_NODATA_FLOAT32_FIRST) / RT_MASK_GROUP_SIZE) + (value < 0);
	if (index < count)
		_rti_mark_pixel(used, index);
}

/* Each valid stored pixel blocks at most one candidate except for half-float,
 * whose entire domain fits in a small bitmap. Even the largest candidate
 * bitmap uses at most one bit per output pixel for the other types. */
static bool
_rti_find_unused_nodata(rt_band band,
			const uint8_t *missing,
			const uint8_t *selected,
			size_t candidate_count,
			double *sentinel)
{
	rt_pixtype pixtype = rt_band_get_pixtype(band);
	double minimum = rt_pixtype_get_min_value(pixtype);
	size_t width = rt_band_get_width(band);
	size_t output_count = width * rt_band_get_height(band);
	bool wide_mask = selected && (pixtype == PT_32BF || pixtype == PT_64BF);
	bool nan_used = false;
	size_t limit = wide_mask ? RT_MASK_GROUP_COUNT : SIZE_MAX;

	*sentinel = minimum;
	switch (pixtype)
	{
	case PT_1BB:
		limit = 2;
		break;
	case PT_2BUI:
		limit = 4;
		break;
	case PT_4BUI:
		limit = 16;
		break;
	case PT_8BSI:
	case PT_8BUI:
		limit = 256;
		break;
	case PT_16BSI:
	case PT_16BUI:
		limit = 65536;
		break;
	case PT_16BF:
		candidate_count = RT_NODATA_FLOAT16_NAN + 1;
		break;
	case PT_32BF:
		/* A band has at most UINT32_MAX bytes. Both signs together
		 * give more candidates than a four-byte band can have pixels. */
		if (!wide_mask)
			limit = 2 * (size_t)RT_NODATA_FLOAT32_COUNT;
		break;
	default:
		break;
	}

	if (candidate_count > limit)
		candidate_count = limit;

	size_t bytes = (candidate_count - 1) / 8 + 1;
	uint8_t *used = rtalloc(bytes);
	if (!used)
	{
		rterror("Could not allocate NODATA candidate mask");
		return false;
	}
	memset(used, 0, bytes);

	bool minimum_used = false;
	for (size_t pixel = 0; pixel < output_count; pixel++)
	{
		if (selected && !(pixel & 0xffff))
			LW_ON_INTERRUPT(rtdealloc(used); return false);
		if (selected ? !selected[pixel] : _rti_pixel_is_marked(missing, pixel))
			continue;
		double value;
		if (rt_band_get_pixel(band, pixel % width, pixel / width, &value, NULL) != ES_NONE)
		{
			rtdealloc(used);
			rterror("Could not read output pixel for NODATA selection");
			return false;
		}
		if (wide_mask)
		{
			nan_used |= isnan(value);
			_rti_mark_mask_candidate(used, candidate_count, value);
			continue;
		}
		/* The band's NODATA comparison also checks clamped values,
		 * so a selected infinity rules out the finite half-float limit. */
		if (selected && pixtype == PT_16BF)
			value = rt_util_clamp_to_16F(value);
		minimum_used |= FLT_EQ(value, minimum);
		_rti_mark_nodata_candidates(used, candidate_count, pixtype, minimum, value);
	}

	size_t index = 0;
	if (wide_mask || minimum_used)
	{
		while (index < candidate_count && _rti_pixel_is_marked(used, index))
			index++;
		if (index < candidate_count)
			*sentinel =
			    wide_mask ? _rti_mask_candidate(index) : _rti_nodata_candidate(pixtype, minimum, index);
	}
	rtdealloc(used);
	if (index < candidate_count)
		return true;
	if (wide_mask && !nan_used)
	{
		*sentinel = NAN;
		return true;
	}
	return false;
}

bool
rt_band_find_masked_nodata(rt_band band, const uint8_t *selected, double *nodata)
{
	size_t count = (size_t)rt_band_get_width(band) * rt_band_get_height(band);
	if (!count || !selected)
		return false;
	return _rti_find_unused_nodata(band, NULL, selected, count, nodata);
}

static rt_errorstate
_rti_materialize_dynamic_nodata(_rti_iterator_arg _param,
				rt_band rtnband,
				size_t width,
				size_t output_pixel_count,
				size_t dynamic_nodata_count)
{
	double output_nodata = rt_band_get_min_value(rtnband);
	if (dynamic_nodata_count < output_pixel_count &&
	    !_rti_find_unused_nodata(rtnband,
				     _param->dynamic_nodata_pixels,
				     NULL,
				     output_pixel_count - dynamic_nodata_count + 1,
				     &output_nodata))
	{
		rterror("rt_raster_iterator: No unused pixel value is available for output NODATA");
		return ES_ERROR;
	}

	for (size_t pixel = 0; pixel < output_pixel_count; pixel++)
	{
		if (!_rti_pixel_is_marked(_param->dynamic_nodata_pixels, pixel))
			continue;
		if (rt_band_set_pixel(rtnband, pixel % width, pixel / width, output_nodata, NULL) != ES_NONE)
		{
			rterror("Could not materialize output NODATA pixel");
			return ES_ERROR;
		}
	}

	if (rt_band_set_nodata(rtnband, output_nodata, NULL) != ES_NONE)
	{
		rterror("Could not set output NODATA value");
		return ES_ERROR;
	}

	if (dynamic_nodata_count == output_pixel_count && rt_band_set_isnodata_flag(rtnband, 1) != ES_NONE)
	{
		rterror("Could not mark all-NODATA output band");
		return ES_ERROR;
	}

	return ES_NONE;
}

static int
_rti_iterator_arg_populate(_rti_iterator_arg _param,
			   rt_iterator itrset,
			   uint16_t itrcount,
			   uint16_t distancex,
			   uint16_t distancey,
			   rt_mask mask,
			   int *allnull,
			   int *allempty)
{
	int i = 0;
	int hasband = 0;

	_param->count = itrcount;
	_param->dimension.columns = mask && mask->has_origin ? mask->dimx : distancex * 2 + 1;
	_param->dimension.rows = mask && mask->has_origin ? mask->dimy : distancey * 2 + 1;

	/* allocate memory for children */
	_param->raster = rtalloc(sizeof(rt_raster) * itrcount);
	_param->isempty = rtalloc(sizeof(int) * itrcount);
	_param->width = rtalloc(sizeof(int) * itrcount);
	_param->height = rtalloc(sizeof(int) * itrcount);

	_param->offset = rtalloc(sizeof(double *) * itrcount);

	_param->band.rtband = rtalloc(sizeof(rt_band) * itrcount);
	_param->band.hasnodata = rtalloc(sizeof(int) * itrcount);
	_param->band.isnodata = rtalloc(sizeof(int) * itrcount);
	_param->band.nodataval = rtalloc(sizeof(double) * itrcount);
	_param->band.minval = rtalloc(sizeof(double) * itrcount);

	if (_param->raster == NULL || _param->isempty == NULL || _param->width == NULL || _param->height == NULL ||
	    _param->offset == NULL || _param->band.rtband == NULL || _param->band.hasnodata == NULL ||
	    _param->band.isnodata == NULL || _param->band.nodataval == NULL || _param->band.minval == NULL)
	{
		rterror("_rti_iterator_arg_populate: Could not allocate memory for children of _rti_iterator_arg");
		return 0;
	}

	*allnull = 0;
	*allempty = 0;

	/*
		check input rasters
			not empty, band # is valid
			copy raster pointers and set flags
	*/
	for (i = 0; i < itrcount; i++)
	{
		/* initialize elements */
		_param->raster[i] = NULL;
		_param->isempty[i] = 0;
		_param->width[i] = 0;
		_param->height[i] = 0;

		_param->offset[i] = NULL;

		_param->band.rtband[i] = NULL;
		_param->band.hasnodata[i] = 0;
		_param->band.isnodata[i] = 0;
		_param->band.nodataval[i] = 0;
		_param->band.minval[i] = 0;

		/* set isempty */
		if (itrset[i].raster == NULL)
		{
			_param->isempty[i] = 1;

			(*allnull)++;
			(*allempty)++;

			continue;
		}
		else if (rt_raster_is_empty(itrset[i].raster))
		{
			_param->isempty[i] = 1;

			(*allempty)++;

			continue;
		}

		/* check band number */
		hasband = rt_raster_has_band(itrset[i].raster, itrset[i].nband);
		if (!hasband)
		{
			if (!itrset[i].nbnodata)
			{
				rterror(
				    "_rti_iterator_arg_populate: Band %d not found for raster %d", itrset[i].nband, i);
				return 0;
			}
			else
			{
				RASTER_DEBUGF(4, "Band %d not found for raster %d. Using NODATA", itrset[i].nband, i);
			}
		}

		_param->raster[i] = itrset[i].raster;
		if (hasband)
		{
			_param->band.rtband[i] = rt_raster_get_band(itrset[i].raster, itrset[i].nband);
			if (_param->band.rtband[i] == NULL)
			{
				rterror("_rti_iterator_arg_populate: Could not get band %d for raster %d",
					itrset[i].nband,
					i);
				return 0;
			}

			/* hasnodata */
			_param->band.hasnodata[i] = rt_band_get_hasnodata_flag(_param->band.rtband[i]);

			/* hasnodata = TRUE */
			if (_param->band.hasnodata[i])
			{
				/* nodataval */
				rt_band_get_nodata(_param->band.rtband[i], &(_param->band.nodataval[i]));

				/* isnodata */
				_param->band.isnodata[i] = rt_band_get_isnodata_flag(_param->band.rtband[i]);
			}
			/* hasnodata = FALSE */
			else
			{
				/* minval */
				_param->band.minval[i] = rt_band_get_min_value(_param->band.rtband[i]);
			}
		}

		/* width, height */
		_param->width[i] = rt_raster_get_width(_param->raster[i]);
		_param->height[i] = rt_raster_get_height(_param->raster[i]);

		/* init offset */
		_param->offset[i] = rtalloc(sizeof(double) * 2);
		if (_param->offset[i] == NULL)
		{
			rterror("_rti_iterator_arg_populate: Could not allocate memory for offsets");
			return 0;
		}
	}

	return 1;
}

static int
_rti_iterator_arg_empty_init(_rti_iterator_arg _param)
{
	uint32_t x = 0;
	uint32_t y = 0;

	_param->empty.values = rtalloc(sizeof(double *) * _param->dimension.rows);
	_param->empty.nodata = rtalloc(sizeof(int *) * _param->dimension.rows);
	if (_param->empty.values == NULL || _param->empty.nodata == NULL)
	{
		rterror("_rti_iterator_arg_empty_init: Could not allocate memory for empty values and NODATA");
		return 0;
	}

	for (y = 0; y < _param->dimension.rows; y++)
	{
		_param->empty.values[y] = rtalloc(sizeof(double) * _param->dimension.columns);
		_param->empty.nodata[y] = rtalloc(sizeof(int) * _param->dimension.columns);

		if (_param->empty.values[y] == NULL || _param->empty.nodata[y] == NULL)
		{
			rterror(
			    "_rti_iterator_arg_empty_init: Could not allocate memory for elements of empty values and NODATA");
			return 0;
		}

		for (x = 0; x < _param->dimension.columns; x++)
		{
			_param->empty.values[y][x] = 0;
			_param->empty.nodata[y][x] = 1;
		}
	}

	return 1;
}

static int
_rti_iterator_arg_callback_init(_rti_iterator_arg _param)
{
	uint32_t i = 0;

	_param->arg = rtalloc(sizeof(struct rt_iterator_arg_t));
	if (_param->arg == NULL)
	{
		rterror("_rti_iterator_arg_callback_init: Could not allocate memory for rt_iterator_arg");
		return 0;
	}

	_param->arg->values = NULL;
	_param->arg->nodata = NULL;
	_param->arg->src_pixel = NULL;

	/* initialize argument components */
	_param->arg->values = rtalloc(sizeof(double **) * _param->count);
	_param->arg->nodata = rtalloc(sizeof(int **) * _param->count);
	_param->arg->src_pixel = rtalloc(sizeof(int *) * _param->count);
	if (_param->arg->values == NULL || _param->arg->nodata == NULL || _param->arg->src_pixel == NULL)
	{
		rterror("_rti_iterator_arg_callback_init: Could not allocate memory for element of rt_iterator_arg");
		return 0;
	}
	memset(_param->arg->values, 0, sizeof(double **) * _param->count);
	memset(_param->arg->nodata, 0, sizeof(int **) * _param->count);

	/* initialize pos */
	for (i = 0; i < _param->count; i++)
	{

		_param->arg->src_pixel[i] = rtalloc(sizeof(int) * 2);
		if (_param->arg->src_pixel[i] == NULL)
		{
			rterror(
			    "_rti_iterator_arg_callback_init: Could not allocate memory for position elements of rt_iterator_arg");
			return 0;
		}
		memset(_param->arg->src_pixel[i], 0, sizeof(int) * 2);
	}

	_param->arg->rasters = _param->count;
	_param->arg->rows = _param->dimension.rows;
	_param->arg->columns = _param->dimension.columns;

	_param->arg->dst_pixel[0] = 0;
	_param->arg->dst_pixel[1] = 0;

	return 1;
}

static void
_rti_iterator_arg_callback_clean(_rti_iterator_arg _param)
{
	uint32_t i = 0;
	uint32_t y = 0;

	for (i = 0; i < _param->count; i++)
	{
		RASTER_DEBUGF(5, "empty at @ %p", _param->empty.values);
		RASTER_DEBUGF(5, "values at @ %p", _param->arg->values[i]);

		if (_param->arg->values[i] == _param->empty.values)
		{
			_param->arg->values[i] = NULL;
			_param->arg->nodata[i] = NULL;

			continue;
		}

		for (y = 0; y < _param->dimension.rows; y++)
		{
			rtdealloc(_param->arg->values[i][y]);
			rtdealloc(_param->arg->nodata[i][y]);
		}

		rtdealloc(_param->arg->values[i]);
		rtdealloc(_param->arg->nodata[i]);

		_param->arg->values[i] = NULL;
		_param->arg->nodata[i] = NULL;
	}
}

static inline bool
_rti_prefill_weight(const double *weight)
{
	static const double zero = 0.0;

	/* Only positive zero can be prefilled without changing the callback value. */
	return memcmp(weight, &zero, sizeof(zero)) == 0;
}

static inline bool
_rti_mask_needs_pixel(_rti_iterator_arg param, rt_mask mask, uint16_t row, uint16_t col)
{
	if (mask->nodata[row][col])
		return false;

	/* Keep the legacy tolerance for an unweighted (binary) mask.
	 * A weight is a multiplier: even a tiny nonzero value contributes. */
	if (!mask->weighted)
		return !FLT_EQ(mask->values[row][col], 0.0);
	return !param->optimize_weighted_zeros || !_rti_prefill_weight(&mask->values[row][col]);
}

/* Index only masks where we can skip at least as many cells as we visit.
 * The callback still receives a full rectangle, initialized to NoData once. */
static rt_errorstate
_rti_index_mask(_rti_iterator_arg param, rt_mask mask)
{
	const uint32_t limit = (uint32_t)mask->dimx * mask->dimy / 2;
	uint32_t count = 0;
	size_t bytes;

	for (uint16_t row = 0; row < mask->dimy; row++)
	{
		LW_ON_INTERRUPT(return ES_ERROR);
		for (uint16_t col = 0; col < mask->dimx; col++)
			if (_rti_mask_needs_pixel(param, mask, row, col) && ++count > limit)
			{
				param->optimize_weighted_zeros = false;
				return ES_NONE;
			}
	}

	param->sparse = true;
	if (!count)
		return ES_NONE;
	if (!rt_util_size_mul(count, sizeof(*param->cells), &bytes))
		return ES_ERROR;

	param->cells = rtalloc(bytes);
	if (!param->cells)
		return ES_ERROR;

	for (uint16_t row = 0; row < mask->dimy; row++)
	{
		LW_ON_INTERRUPT(return ES_ERROR);
		for (uint16_t col = 0; col < mask->dimx; col++)
		{
			if (!_rti_mask_needs_pixel(param, mask, row, col))
				continue;
			param->cells[param->ncell].row = row;
			param->cells[param->ncell++].col = col;
		}
	}
	return ES_NONE;
}

static inline rt_errorstate
_rti_read_mask_cell(_rti_iterator_arg param, rt_mask mask, int64_t left, int64_t top, uint16_t row, uint16_t col)
{
	const int64_t sx = left + col;
	const int64_t sy = top + row;
	double *value = &param->empty.values[row][col];
	int *nodata = &param->empty.nodata[row][col];

	*nodata = 1;
	if (sx < 0 || sx >= param->width[0] || sy < 0 || sy >= param->height[0])
		return ES_NONE;
	if (rt_band_get_pixel(param->band.rtband[0], (int)sx, (int)sy, value, nodata) != ES_NONE)
		return ES_ERROR;
	if (!*nodata && mask->weighted)
		*value *= mask->values[row][col];
	return ES_NONE;
}

/* Reuse the same callback window for centered and explicitly anchored masks. */
static rt_errorstate
_rti_read_mask_window(_rti_iterator_arg param, rt_mask mask, int x, int y)
{
	const int64_t left = (int64_t)x - (mask->has_origin ? mask->origin_x : mask->dimx / 2);
	const int64_t top = (int64_t)y - (mask->has_origin ? mask->origin_y : mask->dimy / 2);
	const bool interior =
	    left >= 0 && top >= 0 && left + mask->dimx <= param->width[0] && top + mask->dimy <= param->height[0];

	/* On unsigned bands without NoData, a positive zero is known without a
	 * pixel read. Seed these positions as zero for interior windows. At edges,
	 * restore NoData only where the source window falls outside the raster. */
	if (param->optimize_weighted_zeros)
	{
		if (!interior || !param->previous_window_interior)
		{
			for (uint16_t row = 0; row < mask->dimy; row++)
			{
				LW_ON_INTERRUPT(return ES_ERROR);
				for (uint16_t col = 0; col < mask->dimx; col++)
				{
					if (mask->nodata[row][col] || !_rti_prefill_weight(&mask->values[row][col]))
						continue;
					const int64_t sx = left + col;
					const int64_t sy = top + row;
					param->empty.values[row][col] = 0;
					param->empty.nodata[row][col] = !interior && (sx < 0 || sx >= param->width[0] ||
										      sy < 0 || sy >= param->height[0]);
				}
			}
		}
		param->previous_window_interior = interior;
	}

	if (param->sparse)
	{
		for (uint32_t i = 0; i < param->ncell; i++)
		{
			const struct _rti_mask_cell *cell = &param->cells[i];
			LW_ON_INTERRUPT(return ES_ERROR);
			if (_rti_read_mask_cell(param, mask, left, top, cell->row, cell->col) != ES_NONE)
				return ES_ERROR;
		}
	}
	else
	{
		for (uint16_t row = 0; row < mask->dimy; row++)
		{
			LW_ON_INTERRUPT(return ES_ERROR);
			for (uint16_t col = 0; col < mask->dimx; col++)
			{
				if (_rti_mask_needs_pixel(param, mask, row, col) &&
				    _rti_read_mask_cell(param, mask, left, top, row, col) != ES_NONE)
					return ES_ERROR;
			}
		}
	}

	param->arg->values[0] = param->empty.values;
	param->arg->nodata[0] = param->empty.nodata;
	return ES_NONE;
}

/**
 * n-raster iterator.
 * The raster returned should be freed by the caller
 *
 * @param itrset : set of rt_iterator objects.
 * @param itrcount : number of objects in itrset.
 * @param extenttype : type of extent for the output raster.
 * @param customextent : raster specifying custom extent.
 * is only used if extenttype is ET_CUSTOM.
 * @param pixtype : the desired pixel type of the output raster's band.
 * @param hasnodata : indicates if the band has nodata value
 * @param nodataval : the nodata value, will be appropriately
 * truncated to fit the pixtype size.
 * @param distancex : the number of pixels around the specified pixel
 * along the X axis
 * @param distancey : the number of pixels around the specified pixel
 * along the Y axis
 * @param mask : the object of mask
 * @param userarg : pointer to any argument that is passed as-is to callback.
 * @param callback : callback function for actual processing of pixel values.
 * @param *rtnraster : return one band raster from iterator process
 *
 * The callback function _must_ have the following signature.
 *
 *    int FNAME(rt_iterator_arg arg, void *userarg, double *value, int *nodata)
 *
 * The callback function _must_ return zero (error) or non-zero (success)
 * indicating whether the function ran successfully.
 * The parameters passed to the callback function are as follows.
 *
 * - rt_iterator_arg arg: struct containing pixel values, NODATA flags and metadata
 * - void *userarg: NULL or calling function provides to rt_raster_iterator() for use by callback function
 * - double *value: value of pixel to be burned by rt_raster_iterator()
 * - int *nodata: 0 for a value, 1 for NODATA (or minval when hasnodata is 0),
 *   or RT_ITERATOR_ENABLE_NODATA to request dynamic collision-free output
 *   NODATA. Mixing 1 and RT_ITERATOR_ENABLE_NODATA when hasnodata is 0 is
 *   rejected.
 *
 * @return ES_NONE on success, ES_ERROR on error
 */
rt_errorstate
rt_raster_iterator(rt_iterator itrset,
		   uint16_t itrcount,
		   rt_extenttype extenttype,
		   rt_raster customextent,
		   rt_pixtype pixtype,
		   uint8_t hasnodata,
		   double nodataval,
		   uint16_t distancex,
		   uint16_t distancey,
		   rt_mask mask,
		   void *userarg,
		   int (*callback)(rt_iterator_arg arg, void *userarg, double *value, int *nodata),
		   rt_raster *rtnraster)
{
	/* output raster */
	rt_raster rtnrast = NULL;
	/* output raster's band */
	rt_band rtnband = NULL;

	/* working raster */
	rt_raster rast = NULL;

	_rti_iterator_arg _param = NULL;
	int allnull = 0;
	int allempty = 0;
	int aligned = 0;
	double offset[4] = {0.};
	rt_pixel npixels;

	int i = 0;
	int64_t status = 0;
	int inextent = 0;
	int x = 0;
	int y = 0;
	int _x = 0;
	int _y = 0;

	int _width = 0;
	int _height = 0;

	double minval;
	double value;
	int isnodata;
	int nodata;
	int pixel_nodata;
	bool burned_minval_for_nodata = false;
	size_t output_pixel_count;
	size_t dynamic_nodata_count = 0;
	/* The expression overloads accept at most two input rasters. */
	double single_values[2];
	int single_nodatas[2];
	double *single_value_rows[2] = {&single_values[0], &single_values[1]};
	int *single_nodata_rows[2] = {&single_nodatas[0], &single_nodatas[1]};
	bool single_pixel_path = itrcount <= 2 && distancex == 0 && distancey == 0 && !mask;
	bool mask_window;

	RASTER_DEBUG(3, "Starting...");

	assert(itrset != NULL && itrcount > 0);
	assert(rtnraster != NULL);

	/* init rtnraster to NULL */
	*rtnraster = NULL;

	if (mask && mask->has_origin &&
	    (itrcount != 1 || mask->origin_x >= mask->dimx || mask->origin_y >= mask->dimy || !mask->values ||
	     !mask->nodata))
	{
		rterror("rt_raster_iterator: Invalid single-raster mask origin");
		return ES_ERROR;
	}

	/* check that callback function is not NULL */
	if (callback == NULL)
	{
		rterror("rt_raster_iterator: Callback function not provided");
		return ES_ERROR;
	}

	/* check that custom extent is provided if extenttype = ET_CUSTOM */
	if (extenttype == ET_CUSTOM && rt_raster_is_empty(customextent))
	{
		rterror("rt_raster_iterator: Custom extent cannot be empty if extent type is ET_CUSTOM");
		return ES_ERROR;
	}

	/* check that pixtype != PT_END */
	if (pixtype == PT_END)
	{
		rterror("rt_raster_iterator: Pixel type cannot be PT_END");
		return ES_ERROR;
	}

	/* initialize _param */
	if ((_param = _rti_iterator_arg_init()) == NULL)
	{
		rterror("rt_raster_iterator: Could not initialize internal variables");
		return ES_ERROR;
	}

	/* fill _param */
	if (!_rti_iterator_arg_populate(_param, itrset, itrcount, distancex, distancey, mask, &allnull, &allempty))
	{
		rterror("rt_raster_iterator: Could not populate for internal variables");
		_rti_iterator_arg_destroy(_param);
		return ES_ERROR;
	}

	/* shortcut if all null, return NULL */
	if (allnull == itrcount)
	{
		RASTER_DEBUG(3, "all rasters are NULL, returning NULL");

		_rti_iterator_arg_destroy(_param);

		return ES_NONE;
	}
	/* shortcut if all empty, return empty raster */
	else if (allempty == itrcount)
	{
		RASTER_DEBUG(3, "all rasters are empty, returning empty raster");

		_rti_iterator_arg_destroy(_param);

		rtnrast = rt_raster_new(0, 0);
		if (rtnrast == NULL)
		{
			rterror("rt_raster_iterator: Could not create empty raster");
			return ES_ERROR;
		}
		rt_raster_set_scale(rtnrast, 0, 0);

		*rtnraster = rtnrast;
		return ES_NONE;
	}

	/* check that all rasters are aligned */
	RASTER_DEBUG(3, "checking alignment of all rasters");
	rast = NULL;

	/* find raster to use as reference */
	/* use custom if provided */
	if (extenttype == ET_CUSTOM)
	{
		RASTER_DEBUG(4, "using custom extent as reference raster");
		rast = customextent;
	}
	/* use first valid one in _param->raster */
	else
	{
		for (i = 0; i < itrcount; i++)
		{
			if (!_param->isempty[i])
			{
				RASTER_DEBUGF(4, "using raster at index %d as reference raster", i);
				rast = _param->raster[i];
				break;
			}
		}
	}

	/* no rasters found, SHOULD NEVER BE HERE! */
	if (rast == NULL)
	{
		rterror("rt_raster_iterator: Could not find reference raster to use for alignment tests");

		_rti_iterator_arg_destroy(_param);

		return ES_ERROR;
	}

	do
	{
		aligned = 1;

		/* check custom first if set. also skip if rasters are the same */
		if (extenttype == ET_CUSTOM && rast != customextent)
		{
			if (rt_raster_same_alignment(rast, customextent, &aligned, NULL) != ES_NONE)
			{
				rterror(
				    "rt_raster_iterator: Could not test for alignment between reference raster and custom extent");

				_rti_iterator_arg_destroy(_param);

				return ES_ERROR;
			}

			RASTER_DEBUGF(5, "custom extent alignment: %d", aligned);
			if (!aligned)
				break;
		}

		for (i = 0; i < itrcount; i++)
		{
			/* skip NULL rasters and if rasters are the same */
			if (_param->isempty[i] || rast == _param->raster[i])
				continue;

			if (rt_raster_same_alignment(rast, _param->raster[i], &aligned, NULL) != ES_NONE)
			{
				rterror(
				    "rt_raster_iterator: Could not test for alignment between reference raster and raster %d",
				    i);

				_rti_iterator_arg_destroy(_param);

				return ES_ERROR;
			}
			RASTER_DEBUGF(5, "raster at index %d alignment: %d", i, aligned);

			/* abort checking since a raster isn't aligned */
			if (!aligned)
				break;
		}
	} while (0);

	/* not aligned, error */
	if (!aligned)
	{
		rterror(
		    "rt_raster_iterator: The set of rasters provided (custom extent included, if appropriate) do not have the same alignment");

		_rti_iterator_arg_destroy(_param);

		return ES_ERROR;
	}

	/* use extenttype to build output raster (no bands though) */
	i = -1;
	switch (extenttype)
	{
	case ET_INTERSECTION:
	case ET_UNION:
		/* make copy of first "real" raster */
		rtnrast = rtalloc(sizeof(struct rt_raster_t));
		if (rtnrast == NULL)
		{
			rterror("rt_raster_iterator: Could not allocate memory for output raster");

			_rti_iterator_arg_destroy(_param);

			return ES_ERROR;
		}

		for (i = 0; i < itrcount; i++)
		{
			if (!_param->isempty[i])
			{
				memcpy(rtnrast, _param->raster[i], sizeof(struct rt_raster_t));
				break;
			}
		}
		rtnrast->numBands = 0;
		rtnrast->bands = NULL;

		/* get extent of output raster */
		rast = NULL;
		for (i = i + 1; i < itrcount; i++)
		{
			if (_param->isempty[i])
				continue;

			status = rt_raster_from_two_rasters(rtnrast, _param->raster[i], extenttype, &rast, NULL);
			rtdealloc(rtnrast);

			if (rast == NULL || status != ES_NONE)
			{
				rterror("rt_raster_iterator: Could not compute %s extent of rasters",
					extenttype == ET_UNION ? "union" : "intersection");

				_rti_iterator_arg_destroy(_param);

				return ES_ERROR;
			}
			else if (rt_raster_is_empty(rast))
			{
				rtinfo("rt_raster_iterator: Computed raster for %s extent is empty",
				       extenttype == ET_UNION ? "union" : "intersection");

				_rti_iterator_arg_destroy(_param);

				*rtnraster = rast;
				return ES_NONE;
			}

			rtnrast = rast;
			rast = NULL;
		}

		break;
	/*
		first, second and last have similar checks
		and continue into custom
	*/
	case ET_FIRST:
		i = 0;
		/* FALLTHROUGH */
	case ET_SECOND:
		if (i < 0)
		{
			if (itrcount < 2)
				i = 0;
			else
				i = 1;
		}
		/* FALLTHROUGH */
	case ET_LAST:
		if (i < 0)
			i = itrcount - 1;

		/* input raster is null, return NULL */
		if (_param->raster[i] == NULL)
		{
			RASTER_DEBUGF(3,
				      "returning NULL as %s raster is NULL and extent type is ET_%s",
				      (i == 0 ? "first" : (i == 1 ? "second" : "last")),
				      (i == 0 ? "FIRST" : (i == 1 ? "SECOND" : "LAST")));

			_rti_iterator_arg_destroy(_param);

			return ES_NONE;
		}
		/* input raster is empty, return empty raster */
		else if (_param->isempty[i])
		{
			RASTER_DEBUGF(3,
				      "returning empty raster as %s raster is empty and extent type is ET_%s",
				      (i == 0 ? "first" : (i == 1 ? "second" : "last")),
				      (i == 0 ? "FIRST" : (i == 1 ? "SECOND" : "LAST")));

			_rti_iterator_arg_destroy(_param);

			rtnrast = rt_raster_new(0, 0);
			if (rtnrast == NULL)
			{
				rterror("rt_raster_iterator: Could not create empty raster");
				return ES_ERROR;
			}
			rt_raster_set_scale(rtnrast, 0, 0);

			*rtnraster = rtnrast;
			return ES_NONE;
		}
		/* FALLTHROUGH */
	/* copy the custom extent raster */
	case ET_CUSTOM:
		rtnrast = rtalloc(sizeof(struct rt_raster_t));
		if (rtnrast == NULL)
		{
			rterror("rt_raster_iterator: Could not allocate memory for output raster");

			_rti_iterator_arg_destroy(_param);

			return ES_ERROR;
		}

		switch (extenttype)
		{
		case ET_CUSTOM:
			memcpy(rtnrast, customextent, sizeof(struct rt_raster_t));
			break;
		/* first, second, last */
		default:
			memcpy(rtnrast, _param->raster[i], sizeof(struct rt_raster_t));
			break;
		}
		rtnrast->numBands = 0;
		rtnrast->bands = NULL;
		break;
	}

	_width = rt_raster_get_width(rtnrast);
	_height = rt_raster_get_height(rtnrast);
	if (!rt_util_size_mul(_width, _height, &output_pixel_count))
		return _rti_iterator_fail(_param, NULL, rtnrast, "Invalid output raster dimensions");

	RASTER_DEBUGF(
	    4,
	    "rtnrast (width, height, ulx, uly, scalex, scaley, skewx, skewy, srid) = (%d, %d, %f, %f, %f, %f, %f, %f, %d)",
	    _width,
	    _height,
	    rt_raster_get_x_offset(rtnrast),
	    rt_raster_get_y_offset(rtnrast),
	    rt_raster_get_x_scale(rtnrast),
	    rt_raster_get_y_scale(rtnrast),
	    rt_raster_get_x_skew(rtnrast),
	    rt_raster_get_y_skew(rtnrast),
	    rt_raster_get_srid(rtnrast));

	/* init values and NODATA for use with empty rasters */
	if (!_rti_iterator_arg_empty_init(_param))
	{
		rterror("rt_raster_iterator: Could not initialize empty values and NODATA");

		_rti_iterator_arg_destroy(_param);
		rt_raster_destroy(rtnrast);

		return ES_ERROR;
	}

	mask_window = mask && itrcount == 1 && mask->values && mask->nodata &&
		      mask->dimx == _param->dimension.columns && mask->dimy == _param->dimension.rows;
	if (mask_window && _param->band.rtband[0] && !_param->band.isnodata[0])
	{
		rt_pixtype pixtype = rt_band_get_pixtype(_param->band.rtband[0]);
		bool unsigned_integer = pixtype == PT_1BB || pixtype == PT_2BUI || pixtype == PT_4BUI ||
					pixtype == PT_8BUI || pixtype == PT_16BUI || pixtype == PT_32BUI;

		_param->optimize_weighted_zeros = mask->weighted && !_param->band.hasnodata[0] && unsigned_integer;
		if (_rti_index_mask(_param, mask) != ES_NONE)
		{
			rterror("rt_raster_iterator: Could not index mask");
			_rti_iterator_arg_destroy(_param);
			rt_raster_destroy(rtnrast);
			return ES_ERROR;
		}
	}

	/* create output band */
	if (rt_raster_generate_new_band(rtnrast, pixtype, nodataval, hasnodata, nodataval, 0) < 0)
	{
		rterror("rt_raster_iterator: Could not add new band to output raster");

		_rti_iterator_arg_destroy(_param);
		rt_raster_destroy(rtnrast);

		return ES_ERROR;
	}

	/* get output band */
	rtnband = rt_raster_get_band(rtnrast, 0);
	if (rtnband == NULL)
	{
		rterror("rt_raster_iterator: Could not get new band from output raster");

		_rti_iterator_arg_destroy(_param);
		rt_raster_destroy(rtnrast);

		return ES_ERROR;
	}

	/* output band's minimum value */
	minval = rt_band_get_min_value(rtnband);

	/* initialize argument for callback function */
	if (!_rti_iterator_arg_callback_init(_param))
	{
		rterror("rt_raster_iterator: Could not initialize callback function argument");

		_rti_iterator_arg_destroy(_param);
		rt_band_destroy(rtnband);
		rt_raster_destroy(rtnrast);

		return ES_ERROR;
	}

	/* fill _param->offset */
	for (i = 0; i < itrcount; i++)
	{
		if (_param->isempty[i])
			continue;

		status = rt_raster_from_two_rasters(rtnrast, _param->raster[i], ET_FIRST, &rast, offset);
		rtdealloc(rast);
		if (status != ES_NONE)
		{
			rterror("rt_raster_iterator: Could not compute raster offsets");

			_rti_iterator_arg_destroy(_param);
			rt_band_destroy(rtnband);
			rt_raster_destroy(rtnrast);

			return ES_ERROR;
		}

		_param->offset[i][0] = offset[2];
		_param->offset[i][1] = offset[3];
		RASTER_DEBUGF(4, "rast %d offset: %f %f", i, offset[2], offset[3]);
	}

	/* loop over each pixel (POI) of output raster */
	/* _x,_y are for output raster */
	/* x,y are for input raster */
	for (_y = 0; _y < _height; _y++)
	{
		for (_x = 0; _x < _width; _x++)
		{
			RASTER_DEBUGF(4, "iterating output pixel (x, y) = (%d, %d)", _x, _y);
			_param->arg->dst_pixel[0] = _x;
			_param->arg->dst_pixel[1] = _y;
			bool missing_source_pixel = false;

			/* loop through each input raster */
			for (i = 0; i < itrcount; i++)
			{
				RASTER_DEBUGF(4, "raster %d", i);

				/*
					empty raster
					OR band does not exist and flag set to use NODATA
					OR band is NODATA
				*/
				if (_param->isempty[i] || (_param->band.rtband[i] == NULL && itrset[i].nbnodata) ||
				    _param->band.isnodata[i])
				{
					RASTER_DEBUG(
					    4,
					    "empty raster, band does not exist or band is NODATA. using empty values and NODATA");

					/* Explicit origins include source coordinates even for empty windows. */
					if (mask_window && mask->has_origin && _param->offset[i])
					{
						_param->arg->src_pixel[i][0] = _x - (int)_param->offset[i][0];
						_param->arg->src_pixel[i][1] = _y - (int)_param->offset[i][1];
					}

					_param->arg->values[i] = _param->empty.values;
					_param->arg->nodata[i] = _param->empty.nodata;
					missing_source_pixel = true;

					continue;
				}

				/* input raster's X,Y */
				x = _x - (int)_param->offset[i][0];
				y = _y - (int)_param->offset[i][1];
				RASTER_DEBUGF(4, "source pixel (x, y) = (%d, %d)", x, y);

				_param->arg->src_pixel[i][0] = x;
				_param->arg->src_pixel[i][1] = y;

				if (mask_window)
				{
					/* A mask can hide the source pixel without making it missing. */
					missing_source_pixel =
					    x < 0 || x >= _param->width[i] || y < 0 || y >= _param->height[i];
					if (!missing_source_pixel && _param->band.hasnodata[i])
					{
						if (rt_band_get_pixel(
							_param->band.rtband[i], x, y, &value, &isnodata) != ES_NONE)
							return _rti_iterator_fail(
							    _param,
							    rtnband,
							    rtnrast,
							    "Could not get the pixel value of band");
						missing_source_pixel = isnodata != 0;
					}
					if (_rti_read_mask_window(_param, mask, x, y) != ES_NONE)
					{
						rterror("rt_raster_iterator: Could not read masked neighborhood");
						_rti_iterator_arg_destroy(_param);
						rt_band_destroy(rtnband);
						rt_raster_destroy(rtnrast);
						return ES_ERROR;
					}
					continue;
				}

				/* neighborhood */
				npixels = NULL;
				uint32_t pixel_count = 0;
				/* One-dimensional masks still require a neighborhood on the
				 * non-zero axis; otherwise the callback sees only the center
				 * pixel and NULLs for the rest of the row or column. */
				if (distancex > 0 || distancey > 0)
				{
					RASTER_DEBUG(4, "getting neighborhood");

					pixel_count = rt_band_get_nearest_pixel(
					    _param->band.rtband[i], x, y, distancex, distancey, 1, &npixels);
				}

				/* get value of POI */
				/* get pixel's value */
				if ((x >= 0 && x < _param->width[i]) && (y >= 0 && y < _param->height[i]))
				{
					RASTER_DEBUG(4, "getting value of POI");
					if (rt_band_get_pixel(_param->band.rtband[i], x, y, &value, &isnodata) !=
					    ES_NONE)
					{
						rterror("rt_raster_iterator: Could not get the pixel value of band");

						_rti_iterator_arg_destroy(_param);
						rt_band_destroy(rtnband);
						rt_raster_destroy(rtnrast);

						return ES_ERROR;
					}
					inextent = 1;
				}
				/* outside band extent, set to NODATA */
				else
				{
					RASTER_DEBUG(4, "Outside band extent, setting value to NODATA");
					/* has NODATA, use NODATA */
					if (_param->band.hasnodata[i])
						value = _param->band.nodataval[i];
					/* no NODATA, use min possible value */
					else
						value = _param->band.minval[i];

					inextent = 0;
					isnodata = 1;
				}

				pixel_nodata = ((!_param->band.hasnodata[i] && inextent) || !isnodata) ? 0 : 1;
				missing_source_pixel |= pixel_nodata != 0;

				/* A 1x1 callback window needs no pixel record or conversion. */
				if (single_pixel_path)
				{
					single_values[i] = pixel_nodata ? 0 : value;
					single_nodatas[i] = pixel_nodata;
					_param->arg->values[i] = &single_value_rows[i];
					_param->arg->nodata[i] = &single_nodata_rows[i];
					continue;
				}

				/* add pixel to neighborhood */
				pixel_count++;
				if (pixel_count > 1)
					npixels = (rt_pixel)rtrealloc(npixels, sizeof(struct rt_pixel_t) * pixel_count);
				else
					npixels = (rt_pixel)rtalloc(sizeof(struct rt_pixel_t));

				if (npixels == NULL)
				{
					rterror("rt_raster_iterator: Could not reallocate memory for neighborhood");

					_rti_iterator_arg_destroy(_param);
					rt_band_destroy(rtnband);
					rt_raster_destroy(rtnrast);

					return ES_ERROR;
				}

				npixels[pixel_count - 1].x = x;
				npixels[pixel_count - 1].y = y;
				npixels[pixel_count - 1].nodata = pixel_nodata;
				npixels[pixel_count - 1].value = value;
				RASTER_DEBUGF(4, "value, nodata: %f, %d", value, npixels[pixel_count - 1].nodata);

				/* convert set of rt_pixel to 2D array */
				status = rt_pixel_set_to_array(npixels,
							       pixel_count,
							       mask,
							       x,
							       y,
							       distancex,
							       distancey,
							       &(_param->arg->values[i]),
							       &(_param->arg->nodata[i]),
							       NULL,
							       NULL);
				rtdealloc(npixels);
				if (status != ES_NONE)
				{
					rterror("rt_raster_iterator: Could not create 2D array of neighborhood");

					_rti_iterator_arg_destroy(_param);
					rt_band_destroy(rtnband);
					rt_raster_destroy(rtnrast);

					return ES_ERROR;
				}
			}

			/* callback */
			_param->arg->missing_source_pixel = missing_source_pixel;
			RASTER_DEBUG(4, "calling callback function");
			value = 0;
			nodata = 0;
			status = callback(_param->arg, userarg, &value, &nodata);

			/* free memory from callback */
			if (!single_pixel_path)
				_rti_iterator_arg_callback_clean(_param);

			/* handle callback status */
			if (status == 0)
			{
				rterror("rt_raster_iterator: Callback function returned an error");

				_rti_iterator_arg_destroy(_param);
				rt_band_destroy(rtnband);
				rt_raster_destroy(rtnrast);

				return ES_ERROR;
			}

			/* burn value to pixel */
			status = ES_NONE;
			bool deferred = nodata == RT_ITERATOR_ENABLE_NODATA;
			if (!hasnodata && nodata &&
			    (deferred ? burned_minval_for_nodata : !!_param->dynamic_nodata_pixels))
				return _rti_iterator_fail(
				    _param,
				    rtnband,
				    rtnrast,
				    "Cannot mix static minval fallback and dynamic NODATA selection");

			if (!hasnodata && deferred)
			{
				size_t pixel = (size_t)_y * _width + _x;

				if (!_param->dynamic_nodata_pixels)
				{
					size_t mask_bytes = (output_pixel_count - 1) / 8 + 1;

					_param->dynamic_nodata_pixels = rtalloc(mask_bytes);
					if (!_param->dynamic_nodata_pixels)
						return _rti_iterator_fail(
						    _param, rtnband, rtnrast, "Could not allocate dynamic NODATA mask");
					memset(_param->dynamic_nodata_pixels, 0, mask_bytes);
				}
				_rti_mark_pixel(_param->dynamic_nodata_pixels, pixel);
				dynamic_nodata_count++;
				RASTER_DEBUGF(4, "deferring NODATA pixel (%d, %d)", _x, _y);
			}
			else if (!nodata)
			{
				status = rt_band_set_pixel(rtnband, _x, _y, value, NULL);
				RASTER_DEBUGF(4, "burning pixel (%d, %d) with value: %f", _x, _y, value);
			}
			else if (!hasnodata)
			{
				burned_minval_for_nodata = true;
				status = rt_band_set_pixel(rtnband, _x, _y, minval, NULL);
				RASTER_DEBUGF(4, "burning pixel (%d, %d) with minval: %f", _x, _y, minval);
			}
			else
			{
				RASTER_DEBUGF(4, "NOT burning pixel (%d, %d)", _x, _y);
			}
			if (status != ES_NONE)
			{
				rterror("rt_raster_iterator: Could not set pixel value");

				_rti_iterator_arg_destroy(_param);
				rt_band_destroy(rtnband);
				rt_raster_destroy(rtnrast);

				return ES_ERROR;
			}
		}
	}

	if (_param->dynamic_nodata_pixels &&
	    _rti_materialize_dynamic_nodata(_param, rtnband, _width, output_pixel_count, dynamic_nodata_count) !=
		ES_NONE)
		return _rti_iterator_fail(_param, rtnband, rtnrast, NULL);

	/* lots of cleanup */
	_rti_iterator_arg_destroy(_param);

	*rtnraster = rtnrast;
	return ES_NONE;
}

/******************************************************************************
 * rt_raster_colormap()
 ******************************************************************************/

typedef struct _rti_colormap_arg_t *_rti_colormap_arg;
struct _rti_colormap_arg_t {
	rt_raster raster;
	rt_band band;

	rt_colormap_entry nodataentry;
	int hasnodata;
	double nodataval;

	int nexpr;
	rt_reclassexpr *expr;

	int npos;
	uint16_t *pos;
};

static _rti_colormap_arg
_rti_colormap_arg_init(rt_raster raster)
{
	_rti_colormap_arg arg = NULL;

	arg = rtalloc(sizeof(struct _rti_colormap_arg_t));
	if (arg == NULL)
	{
		rterror("_rti_colormap_arg_init: Could not allocate memory for _rti_color_arg");
		return NULL;
	}

	arg->band = NULL;
	arg->nodataentry = NULL;
	arg->hasnodata = 0;
	arg->nodataval = 0;

	if (raster == NULL)
		arg->raster = NULL;
	/* raster provided */
	else
	{
		arg->raster = rt_raster_clone(raster, 0);
		if (arg->raster == NULL)
		{
			rterror("_rti_colormap_arg_init: Could not create output raster");
			return NULL;
		}
	}

	arg->nexpr = 0;
	arg->expr = NULL;

	arg->npos = 0;
	arg->pos = NULL;

	return arg;
}

static void
_rti_colormap_arg_destroy(_rti_colormap_arg arg)
{
	int i = 0;

	if (arg->raster != NULL)
	{
		rt_band band = NULL;

		for (i = rt_raster_get_num_bands(arg->raster) - 1; i >= 0; i--)
		{
			band = rt_raster_get_band(arg->raster, i);
			if (band != NULL)
				rt_band_destroy(band);
		}

		rt_raster_destroy(arg->raster);
	}

	if (arg->expr != NULL)
	{
		for (i = 0; i < arg->nexpr; i++)
		{
			if (arg->expr[i] == NULL)
				break;
			rtdealloc(arg->expr[i]);
		}
		rtdealloc(arg->expr);
	}

	if (arg->npos)
		rtdealloc(arg->pos);

	rtdealloc(arg);
	arg = NULL;
}

/**
 * Returns a new raster with up to four 8BUI bands (RGBA) from
 * applying a colormap to the user-specified band of the
 * input raster.
 *
 * @param raster: input raster
 * @param nband: 0-based index of the band to process with colormap
 * @param colormap: rt_colormap object of colormap to apply to band
 *
 * @return new raster or NULL on error
 */
rt_raster
rt_raster_colormap(rt_raster raster, int nband, rt_colormap colormap)
{
	_rti_colormap_arg arg = NULL;
	rt_raster rtnraster = NULL;
	rt_band band = NULL;
	int i = 0;
	int j = 0;
	int k = 0;

	assert(colormap != NULL);

	/* empty raster */
	if (rt_raster_is_empty(raster))
		return NULL;

	/* no colormap entries */
	if (colormap->nentry < 1)
	{
		rterror("rt_raster_colormap: colormap must have at least one entry");
		return NULL;
	}

	/* nband is valid */
	if (!rt_raster_has_band(raster, nband))
	{
		rterror("rt_raster_colormap: raster has no band at index %d", nband);
		return NULL;
	}

	band = rt_raster_get_band(raster, nband);
	if (band == NULL)
	{
		rterror("rt_raster_colormap: Could not get band at index %d", nband);
		return NULL;
	}

	/* init internal variables */
	arg = _rti_colormap_arg_init(raster);
	if (arg == NULL)
	{
		rterror("rt_raster_colormap: Could not initialize internal variables");
		return NULL;
	}

	/* handle NODATA */
	if (rt_band_get_hasnodata_flag(band))
	{
		arg->hasnodata = 1;
		rt_band_get_nodata(band, &(arg->nodataval));
	}

	/* # of colors */
	if (colormap->ncolor < 1)
	{
		rterror("rt_raster_colormap: At least one color must be provided");
		_rti_colormap_arg_destroy(arg);
		return NULL;
	}
	else if (colormap->ncolor > 4)
	{
		rtinfo("More than four colors indicated. Using only the first four colors");
		colormap->ncolor = 4;
	}

	/* find non-NODATA entries */
	arg->npos = 0;
	arg->pos = rtalloc(sizeof(uint16_t) * colormap->nentry);
	if (arg->pos == NULL)
	{
		rterror("rt_raster_colormap: Could not allocate memory for valid entries");
		_rti_colormap_arg_destroy(arg);
		return NULL;
	}
	for (i = 0, j = 0; i < colormap->nentry; i++)
	{
		/* special handling for NODATA entries */
		if (colormap->entry[i].isnodata)
		{
			/* first NODATA entry found, use it */
			if (arg->nodataentry == NULL)
				arg->nodataentry = &(colormap->entry[i]);
			else
				rtwarn(
				    "More than one colormap entry found for NODATA value. Only using first NOTDATA entry");

			continue;
		}

		(arg->npos)++;
		arg->pos[j++] = i;
	}

	/* INTERPOLATE and only one non-NODATA entry */
	if (colormap->method == CM_INTERPOLATE && arg->npos < 2)
	{
		rtwarn("Method INTERPOLATE requires at least two non-NODATA colormap entries. Using NEAREST instead");
		colormap->method = CM_NEAREST;
	}

	/* NODATA entry but band has no NODATA value */
	if (!arg->hasnodata && arg->nodataentry != NULL)
	{
		rtinfo("Band at index %d has no NODATA value. Ignoring NODATA entry", nband);
		arg->nodataentry = NULL;
	}

	/* allocate expr */
	arg->nexpr = arg->npos;

	/* INTERPOLATE needs one less than the number of entries */
	if (colormap->method == CM_INTERPOLATE)
		arg->nexpr -= 1;
	/* EXACT requires a no matching expression */
	else if (colormap->method == CM_EXACT)
		arg->nexpr += 1;

	/* NODATA entry exists, add expression */
	if (arg->nodataentry != NULL)
		arg->nexpr += 1;
	arg->expr = rtalloc(sizeof(rt_reclassexpr) * arg->nexpr);
	if (arg->expr == NULL)
	{
		rterror("rt_raster_colormap: Could not allocate memory for reclass expressions");
		_rti_colormap_arg_destroy(arg);
		return NULL;
	}
	RASTER_DEBUGF(4, "nexpr = %d", arg->nexpr);
	RASTER_DEBUGF(4, "expr @ %p", arg->expr);

	for (i = 0; i < arg->nexpr; i++)
	{
		arg->expr[i] = rtalloc(sizeof(struct rt_reclassexpr_t));
		if (arg->expr[i] == NULL)
		{
			rterror("rt_raster_colormap: Could not allocate memory for reclass expression");
			_rti_colormap_arg_destroy(arg);
			return NULL;
		}
	}

	/* reclassify bands */
	/* by # of colors */
	for (i = 0; i < colormap->ncolor; i++)
	{
		k = 0;

		/* handle NODATA entry first */
		if (arg->nodataentry != NULL)
		{
			arg->expr[k]->src.min = arg->nodataentry->value;
			arg->expr[k]->src.max = arg->nodataentry->value;
			arg->expr[k]->src.inc_min = 1;
			arg->expr[k]->src.inc_max = 1;
			arg->expr[k]->src.exc_min = 0;
			arg->expr[k]->src.exc_max = 0;

			arg->expr[k]->dst.min = arg->nodataentry->color[i];
			arg->expr[k]->dst.max = arg->nodataentry->color[i];

			arg->expr[k]->dst.inc_min = 1;
			arg->expr[k]->dst.inc_max = 1;
			arg->expr[k]->dst.exc_min = 0;
			arg->expr[k]->dst.exc_max = 0;

			RASTER_DEBUGF(4,
				      "NODATA expr[%d]->src (min, max, in, ix, en, ex) = (%f, %f, %d, %d, %d, %d)",
				      k,
				      arg->expr[k]->src.min,
				      arg->expr[k]->src.max,
				      arg->expr[k]->src.inc_min,
				      arg->expr[k]->src.inc_max,
				      arg->expr[k]->src.exc_min,
				      arg->expr[k]->src.exc_max);
			RASTER_DEBUGF(4,
				      "NODATA expr[%d]->dst (min, max, in, ix, en, ex) = (%f, %f, %d, %d, %d, %d)",
				      k,
				      arg->expr[k]->dst.min,
				      arg->expr[k]->dst.max,
				      arg->expr[k]->dst.inc_min,
				      arg->expr[k]->dst.inc_max,
				      arg->expr[k]->dst.exc_min,
				      arg->expr[k]->dst.exc_max);

			k++;
		}

		/* by non-NODATA entry */
		for (j = 0; j < arg->npos; j++)
		{
			if (colormap->method == CM_INTERPOLATE)
			{
				if (j == arg->npos - 1)
					continue;

				arg->expr[k]->src.min = colormap->entry[arg->pos[j + 1]].value;
				arg->expr[k]->src.inc_min = 1;
				arg->expr[k]->src.exc_min = 0;

				arg->expr[k]->src.max = colormap->entry[arg->pos[j]].value;
				arg->expr[k]->src.inc_max = 1;
				arg->expr[k]->src.exc_max = 0;

				arg->expr[k]->dst.min = colormap->entry[arg->pos[j + 1]].color[i];
				arg->expr[k]->dst.max = colormap->entry[arg->pos[j]].color[i];

				arg->expr[k]->dst.inc_min = 1;
				arg->expr[k]->dst.exc_min = 0;

				arg->expr[k]->dst.inc_max = 1;
				arg->expr[k]->dst.exc_max = 0;
			}
			else if (colormap->method == CM_NEAREST)
			{

				/* NOT last entry */
				if (j != arg->npos - 1)
				{
					arg->expr[k]->src.min = ((colormap->entry[arg->pos[j]].value -
								  colormap->entry[arg->pos[j + 1]].value) /
								 2.) +
								colormap->entry[arg->pos[j + 1]].value;
					arg->expr[k]->src.inc_min = 0;
					arg->expr[k]->src.exc_min = 0;
				}
				/* last entry */
				else
				{
					arg->expr[k]->src.min = colormap->entry[arg->pos[j]].value;
					arg->expr[k]->src.inc_min = 1;
					arg->expr[k]->src.exc_min = 1;
				}

				/* NOT first entry */
				if (j > 0)
				{
					arg->expr[k]->src.max = arg->expr[k - 1]->src.min;
					arg->expr[k]->src.inc_max = 1;
					arg->expr[k]->src.exc_max = 0;
				}
				/* first entry */
				else
				{
					arg->expr[k]->src.max = colormap->entry[arg->pos[j]].value;
					arg->expr[k]->src.inc_max = 1;
					arg->expr[k]->src.exc_max = 1;
				}

				arg->expr[k]->dst.min = colormap->entry[arg->pos[j]].color[i];
				arg->expr[k]->dst.inc_min = 1;
				arg->expr[k]->dst.exc_min = 0;

				arg->expr[k]->dst.max = colormap->entry[arg->pos[j]].color[i];
				arg->expr[k]->dst.inc_max = 1;
				arg->expr[k]->dst.exc_max = 0;
			}
			else if (colormap->method == CM_EXACT)
			{
				arg->expr[k]->src.min = colormap->entry[arg->pos[j]].value;
				arg->expr[k]->src.inc_min = 1;
				arg->expr[k]->src.exc_min = 0;

				arg->expr[k]->src.max = colormap->entry[arg->pos[j]].value;
				arg->expr[k]->src.inc_max = 1;
				arg->expr[k]->src.exc_max = 0;

				arg->expr[k]->dst.min = colormap->entry[arg->pos[j]].color[i];
				arg->expr[k]->dst.inc_min = 1;
				arg->expr[k]->dst.exc_min = 0;

				arg->expr[k]->dst.max = colormap->entry[arg->pos[j]].color[i];
				arg->expr[k]->dst.inc_max = 1;
				arg->expr[k]->dst.exc_max = 0;
			}

			RASTER_DEBUGF(4,
				      "expr[%d]->src (min, max, in, ix, en, ex) = (%f, %f, %d, %d, %d, %d)",
				      k,
				      arg->expr[k]->src.min,
				      arg->expr[k]->src.max,
				      arg->expr[k]->src.inc_min,
				      arg->expr[k]->src.inc_max,
				      arg->expr[k]->src.exc_min,
				      arg->expr[k]->src.exc_max);

			RASTER_DEBUGF(4,
				      "expr[%d]->dst (min, max, in, ix, en, ex) = (%f, %f, %d, %d, %d, %d)",
				      k,
				      arg->expr[k]->dst.min,
				      arg->expr[k]->dst.max,
				      arg->expr[k]->dst.inc_min,
				      arg->expr[k]->dst.inc_max,
				      arg->expr[k]->dst.exc_min,
				      arg->expr[k]->dst.exc_max);

			k++;
		}

		/* EXACT has one last expression for catching all uncaught values */
		if (colormap->method == CM_EXACT)
		{
			arg->expr[k]->src.min = 0;
			arg->expr[k]->src.inc_min = 1;
			arg->expr[k]->src.exc_min = 1;

			arg->expr[k]->src.max = 0;
			arg->expr[k]->src.inc_max = 1;
			arg->expr[k]->src.exc_max = 1;

			arg->expr[k]->dst.min = 0;
			arg->expr[k]->dst.inc_min = 1;
			arg->expr[k]->dst.exc_min = 0;

			arg->expr[k]->dst.max = 0;
			arg->expr[k]->dst.inc_max = 1;
			arg->expr[k]->dst.exc_max = 0;

			RASTER_DEBUGF(4,
				      "expr[%d]->src (min, max, in, ix, en, ex) = (%f, %f, %d, %d, %d, %d)",
				      k,
				      arg->expr[k]->src.min,
				      arg->expr[k]->src.max,
				      arg->expr[k]->src.inc_min,
				      arg->expr[k]->src.inc_max,
				      arg->expr[k]->src.exc_min,
				      arg->expr[k]->src.exc_max);

			RASTER_DEBUGF(4,
				      "expr[%d]->dst (min, max, in, ix, en, ex) = (%f, %f, %d, %d, %d, %d)",
				      k,
				      arg->expr[k]->dst.min,
				      arg->expr[k]->dst.max,
				      arg->expr[k]->dst.inc_min,
				      arg->expr[k]->dst.inc_max,
				      arg->expr[k]->dst.exc_min,
				      arg->expr[k]->dst.exc_max);

			k++;
		}

		/* call rt_band_reclass */
		arg->band = rt_band_reclass(band, PT_8BUI, 0, 0, arg->expr, arg->nexpr);
		if (arg->band == NULL)
		{
			rterror("rt_raster_colormap: Could not reclassify band");
			_rti_colormap_arg_destroy(arg);
			return NULL;
		}

		/* add reclassified band to raster */
		if (rt_raster_add_band(arg->raster, arg->band, rt_raster_get_num_bands(arg->raster)) < 0)
		{
			rterror("rt_raster_colormap: Could not add reclassified band to output raster");
			_rti_colormap_arg_destroy(arg);
			return NULL;
		}
	}

	rtnraster = arg->raster;
	arg->raster = NULL;
	_rti_colormap_arg_destroy(arg);

	return rtnraster;
}

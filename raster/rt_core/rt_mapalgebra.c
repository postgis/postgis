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
	bool isnodata = false;

	bool success;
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
		rterror("Could not allocate memory for band");
		return 0;
	}

	band = rt_band_new_inline(width, height, pixtype, hasnodata, nodataval, mem);
	if (!band)
	{
		rterror("Could not create new band");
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
			success = rt_band_get_pixel(srcband, x, y, &ov, &isnodata);

			/* error getting value, skip */
			if (!success)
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
			if (!rt_band_set_pixel(band, x, y, nv, NULL))
			{
				rterror("Could not assign value to new band");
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
				bool isnodata;
				if (!rt_band_get_pixel(srcband, x, y, &value, &isnodata))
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
		rterror("reclassification map must contain at least one class pair");

	/* Need a nodataval from somewhere */
	src_hasnodata = rt_band_get_hasnodata_flag(srcband);
	if (!(src_hasnodata || hasnodata))
		rterror("source band missing nodata value and nodata value not supplied");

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
		rterror("Could not allocate memory for band");
		return NULL;
	}

	band = rt_band_new_inline(width, height, pixtype, hasnodata, nodataval, mem);
	if (!band)
	{
		rterror("Could not add band to raster. Aborting");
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
			bool isnodata;
			double nv = nodataval;
			struct rt_classpair_t query = {0.0, 0.0};
			struct rt_classpair_t *rslt;

			/* get pixel, skip on error */
			if (!rt_band_get_pixel(srcband, x, y, &query.src, &isnodata))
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

			if (!rt_band_set_pixel(band, x, y, nv, NULL))
			{
				rterror("Could not assign value to new band");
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
		bool *hasnodata;
		bool *isnodata;
		double *nodataval;
		double *minval;
	} band;

	struct {
		uint32_t rows;
		uint32_t columns;
	} dimension;

	struct {
		double **values;
		bool **nodata;
	} empty;

	struct _rti_mask_cell *cells;
	uint32_t ncell;
	bool sparse;
	bool optimize_weighted_zeros;
	bool previous_window_interior;

	uint8_t *dynamic_nodata_pixels;
	double *single_values;
	bool *single_nodatas;
	double **single_value_rows;
	bool **single_nodata_rows;
	rt_iterator_arg arg;
};

static _rti_iterator_arg
_rti_iterator_arg_init()
{
	_rti_iterator_arg _param;

	_param = rtalloc(sizeof(struct _rti_iterator_arg_t));
	if (_param == NULL)
	{
		rterror("Could not allocate memory for _rti_iterator_arg");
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
	_param->single_values = NULL;
	_param->single_nodatas = NULL;
	_param->single_value_rows = NULL;
	_param->single_nodata_rows = NULL;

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
	if (_param->single_values)
		rtdealloc(_param->single_values);
	if (_param->single_nodatas)
		rtdealloc(_param->single_nodatas);
	if (_param->single_value_rows)
		rtdealloc(_param->single_value_rows);
	if (_param->single_nodata_rows)
		rtdealloc(_param->single_nodata_rows);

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

static bool
_rti_iterator_fail(_rti_iterator_arg _param, rt_band rtnband, rt_raster rtnrast, const char *message)
{
	_rti_iterator_arg_destroy(_param);
	if (rtnband)
		rt_band_destroy(rtnband);
	rt_raster_destroy(rtnrast);
	if (message)
		rterror_func("rt_raster_iterator", "%s", message);
	return false;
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
			double *sentinel,
			bool *exhausted)
{
	rt_pixtype pixtype = rt_band_get_pixtype(band);
	double minimum = rt_pixtype_get_min_value(pixtype);
	size_t width = rt_band_get_width(band);
	size_t output_count = width * rt_band_get_height(band);
	bool wide_mask = selected && (pixtype == PT_32BF || pixtype == PT_64BF);
	bool nan_used = false;
	size_t limit = wide_mask ? RT_MASK_GROUP_COUNT : SIZE_MAX;

	*sentinel = minimum;
	if (exhausted)
		*exhausted = false;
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
		if (!(pixel & 0xffff))
			LW_ON_INTERRUPT(rtdealloc(used); return false);
		if ((selected && !selected[pixel]) || (!selected && missing && _rti_pixel_is_marked(missing, pixel)))
			continue;
		double value;
		if (!rt_band_get_pixel(band, pixel % width, pixel / width, &value, NULL))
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
	if (exhausted)
		*exhausted = true;
	return false;
}

bool
rt_band_find_masked_nodata_checked(rt_band band, const uint8_t *selected, double *nodata, bool *exhausted)
{
	size_t count;

	if (exhausted)
		*exhausted = false;
	if (!band || !selected || !nodata)
		return false;
	count = (size_t)rt_band_get_width(band) * rt_band_get_height(band);
	if (!count)
		return false;
	return _rti_find_unused_nodata(band, NULL, selected, count, nodata, exhausted);
}

bool
rt_band_find_masked_nodata(rt_band band, const uint8_t *selected, double *nodata)
{
	size_t count = (size_t)rt_band_get_width(band) * rt_band_get_height(band);
	if (!count || !selected)
		return false;
	return _rti_find_unused_nodata(band, NULL, selected, count, nodata, NULL);
}

bool
rt_band_find_unused_nodata(rt_band band, double *nodata)
{
	size_t count;

	if (!band || !nodata)
		return false;

	count = (size_t)rt_band_get_width(band) * rt_band_get_height(band);
	if (!count)
		return false;
	return _rti_find_unused_nodata(band, NULL, NULL, count + 1, nodata, NULL);
}

static bool
_rti_materialize_dynamic_nodata(const uint8_t *missing,
				rt_band rtnband,
				size_t width,
				size_t output_pixel_count,
				size_t dynamic_nodata_count)
{
	double output_nodata = rt_band_get_min_value(rtnband);
	if (dynamic_nodata_count < output_pixel_count &&
	    !_rti_find_unused_nodata(
		rtnband, missing, NULL, output_pixel_count - dynamic_nodata_count + 1, &output_nodata, NULL))
	{
		rterror_func("rt_raster_iterator", "No unused pixel value is available for output NODATA");
		return false;
	}

	for (size_t pixel = 0; pixel < output_pixel_count; pixel++)
	{
		if (!(pixel & 0xffff))
			LW_ON_INTERRUPT(return false);
		if (!_rti_pixel_is_marked(missing, pixel))
			continue;
		if (!rt_band_set_pixel(rtnband, pixel % width, pixel / width, output_nodata, NULL))
		{
			rterror("Could not materialize output NODATA pixel");
			return false;
		}
	}

	if (!rt_band_set_nodata(rtnband, output_nodata, NULL))
	{
		rterror("Could not set output NODATA value");
		return false;
	}

	if (dynamic_nodata_count == output_pixel_count && !rt_band_set_isnodata_flag(rtnband, 1))
	{
		rterror("Could not mark all-NODATA output band");
		return false;
	}

	return true;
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
	/* A missing band may abort setup before later offsets are visited. */
	if (_param->offset)
		memset(_param->offset, 0, sizeof(double *) * itrcount);

	_param->band.rtband = rtalloc(sizeof(rt_band) * itrcount);
	_param->band.hasnodata = rtalloc(sizeof(*_param->band.hasnodata) * itrcount);
	_param->band.isnodata = rtalloc(sizeof(*_param->band.isnodata) * itrcount);
	_param->band.nodataval = rtalloc(sizeof(double) * itrcount);
	_param->band.minval = rtalloc(sizeof(double) * itrcount);

	if (_param->raster == NULL || _param->isempty == NULL || _param->width == NULL || _param->height == NULL ||
	    _param->offset == NULL || _param->band.rtband == NULL || _param->band.hasnodata == NULL ||
	    _param->band.isnodata == NULL || _param->band.nodataval == NULL || _param->band.minval == NULL)
	{
		rterror("Could not allocate memory for children of _rti_iterator_arg");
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

		_param->band.rtband[i] = NULL;
		_param->band.hasnodata[i] = false;
		_param->band.isnodata[i] = false;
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
				rterror("Band %d not found for raster %d", itrset[i].nband, i);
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
				rterror("Could not get band %d for raster %d", itrset[i].nband, i);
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
			rterror("Could not allocate memory for offsets");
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
	_param->empty.nodata = rtalloc(sizeof(*_param->empty.nodata) * _param->dimension.rows);
	if (_param->empty.values == NULL || _param->empty.nodata == NULL)
	{
		rterror("Could not allocate memory for empty values and NODATA");
		return 0;
	}

	for (y = 0; y < _param->dimension.rows; y++)
	{
		_param->empty.values[y] = rtalloc(sizeof(double) * _param->dimension.columns);
		_param->empty.nodata[y] = rtalloc(sizeof(*_param->empty.nodata[y]) * _param->dimension.columns);

		if (_param->empty.values[y] == NULL || _param->empty.nodata[y] == NULL)
		{
			rterror("Could not allocate memory for elements of empty values and NODATA");
			return 0;
		}

		for (x = 0; x < _param->dimension.columns; x++)
		{
			_param->empty.values[y][x] = 0;
			_param->empty.nodata[y][x] = true;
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
		rterror("Could not allocate memory for rt_iterator_arg");
		return 0;
	}

	_param->arg->values = NULL;
	_param->arg->nodata = NULL;
	_param->arg->src_pixel = NULL;

	/* initialize argument components */
	_param->arg->values = rtalloc(sizeof(double **) * _param->count);
	_param->arg->nodata = rtalloc(sizeof(*_param->arg->nodata) * _param->count);
	_param->arg->src_pixel = rtalloc(sizeof(int *) * _param->count);
	if (_param->arg->values == NULL || _param->arg->nodata == NULL || _param->arg->src_pixel == NULL)
	{
		rterror("Could not allocate memory for element of rt_iterator_arg");
		return 0;
	}
	memset(_param->arg->values, 0, sizeof(double **) * _param->count);
	memset(_param->arg->nodata, 0, sizeof(*_param->arg->nodata) * _param->count);

	/* initialize pos */
	for (i = 0; i < _param->count; i++)
	{

		_param->arg->src_pixel[i] = rtalloc(sizeof(int) * 2);
		if (_param->arg->src_pixel[i] == NULL)
		{
			rterror("Could not allocate memory for position elements of rt_iterator_arg");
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
static bool
_rti_index_mask(_rti_iterator_arg param, rt_mask mask)
{
	const uint32_t limit = (uint32_t)mask->dimx * mask->dimy / 2;
	uint32_t count = 0;
	size_t bytes;

	for (uint16_t row = 0; row < mask->dimy; row++)
	{
		LW_ON_INTERRUPT(return false);
		for (uint16_t col = 0; col < mask->dimx; col++)
			if (_rti_mask_needs_pixel(param, mask, row, col) && ++count > limit)
			{
				param->optimize_weighted_zeros = false;
				return true;
			}
	}

	param->sparse = true;
	if (!count)
		return true;
	if (!rt_util_size_mul(count, sizeof(*param->cells), &bytes))
		return false;

	param->cells = rtalloc(bytes);
	if (!param->cells)
		return false;

	for (uint16_t row = 0; row < mask->dimy; row++)
	{
		LW_ON_INTERRUPT(return false);
		for (uint16_t col = 0; col < mask->dimx; col++)
		{
			if (!_rti_mask_needs_pixel(param, mask, row, col))
				continue;
			param->cells[param->ncell].row = row;
			param->cells[param->ncell++].col = col;
		}
	}
	return true;
}

static inline bool
_rti_read_mask_cell(_rti_iterator_arg param, rt_mask mask, int64_t left, int64_t top, uint16_t row, uint16_t col)
{
	const int64_t sx = left + col;
	const int64_t sy = top + row;
	double *value = &param->empty.values[row][col];
	bool *nodata = &param->empty.nodata[row][col];

	*nodata = 1;
	if (sx < 0 || sx >= param->width[0] || sy < 0 || sy >= param->height[0])
		return true;
	if (!rt_band_get_pixel(param->band.rtband[0], (int)sx, (int)sy, value, nodata))
		return false;
	if (!*nodata && mask->weighted)
		*value *= mask->values[row][col];
	return true;
}

/* Reuse the same callback window for centered and explicitly anchored masks. */
static bool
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
				LW_ON_INTERRUPT(return false);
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
			LW_ON_INTERRUPT(return false);
			if (!_rti_read_mask_cell(param, mask, left, top, cell->row, cell->col))
				return false;
		}
	}
	else
	{
		for (uint16_t row = 0; row < mask->dimy; row++)
		{
			LW_ON_INTERRUPT(return false);
			for (uint16_t col = 0; col < mask->dimx; col++)
			{
				if (_rti_mask_needs_pixel(param, mask, row, col) &&
				    !_rti_read_mask_cell(param, mask, left, top, row, col))
					return false;
			}
		}
	}

	param->arg->values[0] = param->empty.values;
	param->arg->nodata[0] = param->empty.nodata;
	return true;
}

static bool
_rti_prepare_grid(const char *caller,
		  rt_iterator itrset,
		  uint16_t itrcount,
		  rt_extenttype extenttype,
		  rt_raster customextent,
		  uint16_t distancex,
		  uint16_t distancey,
		  rt_mask mask,
		  _rti_iterator_arg *param_out,
		  rt_raster *rtnrast_out,
		  size_t *output_pixel_count_out)
{
	_rti_iterator_arg _param = NULL;
	rt_raster rtnrast = NULL;
	rt_raster rast = NULL;
	int allnull = 0;
	int allempty = 0;
	bool aligned = false;
	double offset[4] = {0.};
	int i = 0;
	bool success;
	int _width = 0;
	int _height = 0;
	size_t output_pixel_count = 0;

	*param_out = NULL;
	*rtnrast_out = NULL;
	*output_pixel_count_out = 0;

	/* check that custom extent is provided if extenttype = ET_CUSTOM */
	if (extenttype == ET_CUSTOM && rt_raster_is_empty(customextent))
	{
		rterror_func(caller, "Custom extent cannot be empty if extent type is ET_CUSTOM");
		return false;
	}

	/* initialize _param */
	if ((_param = _rti_iterator_arg_init()) == NULL)
	{
		rterror_func(caller, "Could not initialize internal variables");
		return false;
	}

	/* fill _param */
	if (!_rti_iterator_arg_populate(_param, itrset, itrcount, distancex, distancey, mask, &allnull, &allempty))
	{
		rterror_func(caller, "Could not populate for internal variables");
		_rti_iterator_arg_destroy(_param);
		return false;
	}

	/* shortcut if all null, return NULL */
	if (allnull == itrcount)
	{
		RASTER_DEBUG(3, "all rasters are NULL, returning NULL");

		_rti_iterator_arg_destroy(_param);

		return true;
	}
	/* shortcut if all empty, return empty raster */
	else if (allempty == itrcount)
	{
		RASTER_DEBUG(3, "all rasters are empty, returning empty raster");

		_rti_iterator_arg_destroy(_param);

		rtnrast = rt_raster_new(0, 0);
		if (rtnrast == NULL)
		{
			rterror_func(caller, "Could not create empty raster");
			return false;
		}
		rt_raster_set_scale(rtnrast, 0, 0);

		*rtnrast_out = rtnrast;
		return true;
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
		rterror_func(caller, "Could not find reference raster to use for alignment tests");

		_rti_iterator_arg_destroy(_param);

		return false;
	}

	do
	{
		aligned = true;

		/* check custom first if set. also skip if rasters are the same */
		if (extenttype == ET_CUSTOM && rast != customextent)
		{
			aligned = rt_raster_same_alignment(rast, customextent, NULL);
			RASTER_DEBUGF(5, "custom extent alignment: %d", aligned);
			if (!aligned)
				break;
		}

		for (i = 0; i < itrcount; i++)
		{
			/* skip NULL rasters and if rasters are the same */
			if (_param->isempty[i] || rast == _param->raster[i])
				continue;

			aligned = rt_raster_same_alignment(rast, _param->raster[i], NULL);
			RASTER_DEBUGF(5, "raster at index %d alignment: %d", i, aligned);

			/* abort checking since a raster isn't aligned */
			if (!aligned)
				break;
		}
	} while (0);

	/* not aligned, error */
	if (!aligned)
	{
		rterror_func(
		    caller,
		    "The set of rasters provided (custom extent included, if appropriate) do not have the same alignment");

		_rti_iterator_arg_destroy(_param);

		return false;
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
			rterror_func(caller, "Could not allocate memory for output raster");

			_rti_iterator_arg_destroy(_param);

			return false;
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

			success = rt_raster_from_two_rasters(rtnrast, _param->raster[i], extenttype, &rast, NULL);
			rtdealloc(rtnrast);

			if (!rast || !success)
			{
				rterror_func(caller,
					     "Could not compute %s extent of rasters",
					     extenttype == ET_UNION ? "union" : "intersection");

				_rti_iterator_arg_destroy(_param);

				return false;
			}
			else if (rt_raster_is_empty(rast))
			{
				rtinfo("rt_raster_iterator: Computed raster for %s extent is empty",
				       extenttype == ET_UNION ? "union" : "intersection");

				_rti_iterator_arg_destroy(_param);

				*rtnrast_out = rast;
				return true;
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

			return true;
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
				rterror_func(caller, "Could not create empty raster");
				return false;
			}
			rt_raster_set_scale(rtnrast, 0, 0);

			*rtnrast_out = rtnrast;
			return true;
		}
		/* FALLTHROUGH */
	/* copy the custom extent raster */
	case ET_CUSTOM:
		rtnrast = rtalloc(sizeof(struct rt_raster_t));
		if (rtnrast == NULL)
		{
			rterror_func(caller, "Could not allocate memory for output raster");

			_rti_iterator_arg_destroy(_param);

			return false;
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
	{
		_rti_iterator_arg_destroy(_param);
		rt_raster_destroy(rtnrast);
		rterror_func(caller, "Invalid output raster dimensions");
		return false;
	}

	/* fill _param->offset */
	for (i = 0; i < itrcount; i++)
	{
		if (_param->isempty[i])
			continue;

		success = rt_raster_from_two_rasters(rtnrast, _param->raster[i], ET_FIRST, &rast, offset);
		rtdealloc(rast);
		if (!success)
		{
			rterror_func(caller, "Could not compute raster offsets");

			_rti_iterator_arg_destroy(_param);
			rt_raster_destroy(rtnrast);

			return false;
		}

		_param->offset[i][0] = offset[2];
		_param->offset[i][1] = offset[3];
		RASTER_DEBUGF(4, "rast %d offset: %f %f", i, offset[2], offset[3]);
	}

	*param_out = _param;
	*rtnrast_out = rtnrast;
	*output_pixel_count_out = output_pixel_count;
	return true;
}

static bool
_rti_grid_init(rt_iterator itrset,
	       uint16_t itrcount,
	       rt_extenttype extenttype,
	       rt_raster customextent,
	       const char *caller,
	       rt_raster_grid *rtngrid,
	       rt_raster *empty)
{
	_rti_iterator_arg _param = NULL;
	rt_raster rtnrast = NULL;
	size_t output_pixel_count = 0;
	rt_raster_grid grid = NULL;

	assert(itrset != NULL && itrcount > 0);
	assert(rtngrid != NULL);

	*rtngrid = NULL;

	if (!_rti_prepare_grid(caller ? caller : "rt_raster_grid_init",
			       itrset,
			       itrcount,
			       extenttype,
			       customextent,
			       0,
			       0,
			       NULL,
			       &_param,
			       &rtnrast,
			       &output_pixel_count))
		return false;

	if (!_param)
	{
		if (empty)
			*empty = rtnrast;
		else if (rtnrast)
			rt_raster_destroy(rtnrast);
		return true;
	}

	grid = rtalloc(sizeof(struct rt_raster_grid_t));
	if (!grid)
	{
		_rti_iterator_arg_destroy(_param);
		rt_raster_destroy(rtnrast);
		rterror("Could not allocate memory for rt_raster_grid");
		return false;
	}

	grid->count = itrcount;
	grid->width = rt_raster_get_width(rtnrast);
	grid->height = rt_raster_get_height(rtnrast);
	grid->extent = rtnrast;
	grid->bands = rtalloc(sizeof(rt_band) * itrcount);
	grid->band_width = rtalloc(sizeof(int) * itrcount);
	grid->band_height = rtalloc(sizeof(int) * itrcount);
	grid->hasnodata = rtalloc(sizeof(bool) * itrcount);
	grid->offset_x = rtalloc(sizeof(int64_t) * itrcount);
	grid->offset_y = rtalloc(sizeof(int64_t) * itrcount);
	if (!grid->bands || !grid->band_width || !grid->band_height || !grid->hasnodata || !grid->offset_x ||
	    !grid->offset_y)
	{
		_rti_iterator_arg_destroy(_param);
		rt_raster_grid_destroy(grid);
		rterror("Could not allocate memory for rt_raster_grid arrays");
		return false;
	}

	for (uint32_t i = 0; i < itrcount; i++)
	{
		if (_param->isempty[i] || _param->band.rtband[i] == NULL || _param->band.isnodata[i])
		{
			grid->bands[i] = NULL;
			grid->band_width[i] = 0;
			grid->band_height[i] = 0;
			grid->hasnodata[i] = true;
			grid->offset_x[i] = 0;
			grid->offset_y[i] = 0;
		}
		else
		{
			double ox = _param->offset[i][0];
			double oy = _param->offset[i][1];
			if (!isfinite(ox) || ox < (double)INT64_MIN || ox >= -(double)INT64_MIN || !isfinite(oy) ||
			    oy < (double)INT64_MIN || oy >= -(double)INT64_MIN)
			{
				_rti_iterator_arg_destroy(_param);
				rt_raster_grid_destroy(grid);
				rterror("Raster offset out of range");
				return false;
			}
			grid->bands[i] = _param->band.rtband[i];
			grid->band_width[i] = _param->width[i];
			grid->band_height[i] = _param->height[i];
			grid->hasnodata[i] = _param->band.hasnodata[i];
			grid->offset_x[i] = (int64_t)ox;
			grid->offset_y[i] = (int64_t)oy;
		}
	}

	_rti_iterator_arg_destroy(_param);
	*rtngrid = grid;
	return true;
}

bool
rt_raster_grid_init(rt_iterator itrset,
		    uint16_t itrcount,
		    rt_extenttype extenttype,
		    rt_raster customextent,
		    const char *caller,
		    rt_raster_grid *rtngrid)
{ return _rti_grid_init(itrset, itrcount, extenttype, customextent, caller, rtngrid, NULL); }

void
rt_raster_grid_destroy(rt_raster_grid grid)
{
	if (!grid)
		return;
	if (grid->extent)
		rt_raster_destroy(grid->extent);
	if (grid->bands)
		rtdealloc(grid->bands);
	if (grid->band_width)
		rtdealloc(grid->band_width);
	if (grid->band_height)
		rtdealloc(grid->band_height);
	if (grid->hasnodata)
		rtdealloc(grid->hasnodata);
	if (grid->offset_x)
		rtdealloc(grid->offset_x);
	if (grid->offset_y)
		rtdealloc(grid->offset_y);
	rtdealloc(grid);
}

static bool
_rti_pixel_rows(rt_raster_grid grid,
		rt_band dst,
		rt_pixel_callback callback,
		void *userarg,
		double *vals,
		bool *nodata,
		bool zero_fill,
		uint8_t *missing)
{
	struct rt_band_t row = *dst;
	double *out = vals + grid->count;
	uint8_t *valid = (uint8_t *)(nodata + grid->count);
	bool floating = dst->pixtype == PT_32BF || dst->pixtype == PT_64BF;
	size_t stride = (size_t)grid->width * rt_pixtype_size_for(__func__, dst->pixtype);
	size_t deferred = 0;
	row.height = 1;
	for (uint16_t y = 0; y < grid->height; y++)
	{
		uint16_t valid_count = 0;
		for (uint16_t x = 0; x < grid->width; x++)
		{
			if (!(x & 255))
				LW_ON_INTERRUPT(return false);
			bool out_nodata = false;
			for (uint16_t i = 0; i < grid->count; i++)
			{
				int64_t ox = grid->offset_x[i], oy = grid->offset_y[i];
				/* Check first, since subtracting a distant offset can overflow. */
				nodata[i] = !grid->bands[i] || ox > x || ox <= x - grid->band_width[i] || oy > y ||
					    oy <= y - grid->band_height[i];
				if (!nodata[i] &&
				    !rt_band_get_pixel(grid->bands[i], x - ox, y - oy, &vals[i], &nodata[i]))
					return false;
				if (nodata[i])
					vals[i] = 0;
			}
			out[x] = 0;
			if (!callback(vals, nodata, grid->count, x, y, userarg, &out[x], &out_nodata))
			{
				rterror("Callback function returned an error");
				return false;
			}
			/* Match the setter's NODATA test on the corrected double, before rounding to 32BF. */
			if (floating && !out_nodata)
			{
				if (dst->pixtype == PT_32BF && dst->hasnodata)
					rt_band_corrected_clamped_value(dst, out[x], &out[x], NULL);
				if (dst->isnodata && !rt_band_clamped_value_is_nodata(dst, out[x]))
					dst->isnodata = false;
				if (dst->pixtype == PT_32BF)
					out[x] = rt_util_clamp_to_32F(out[x]);
			}
			if (out_nodata && missing)
			{
				_rti_mark_pixel(missing, (size_t)y * grid->width + x);
				deferred++;
			}
			/* Keep rt_band_init_value's zero fill for near-zero markers.
			 * Dynamic markers also need a placeholder until all rows are written. */
			if (out_nodata && zero_fill)
				out[x] = 0;
			valid[x] = !out_nodata || zero_fill;
			valid_count += valid[x];
		}
		/* A second initialization with the rounded marker can turn small values into zero. */
		if (!valid_count)
			continue;
		row.data.mem = (uint8_t *)dst->data.mem + y * stride;
		if (!rt_band_write_masked(&row, out, valid, valid_count < grid->width, false, NULL))
			return false;
		if (!floating)
			dst->isnodata &= row.isnodata;
	}
	return !deferred ||
	       _rti_materialize_dynamic_nodata(missing, dst, grid->width, (size_t)grid->width * grid->height, deferred);
}

bool
rt_raster_pixel_op(rt_iterator itrset,
		   uint16_t itrcount,
		   rt_extenttype extenttype,
		   rt_raster customextent,
		   rt_pixtype pixtype,
		   uint8_t hasnodata,
		   double nodataval,
		   void *userarg,
		   rt_pixel_callback callback,
		   rt_raster *rtnraster)
{
	rt_raster_grid grid;
	*rtnraster = NULL;
	if (!callback || pixtype == PT_END || !itrcount || !itrset || extenttype > ET_CUSTOM)
	{
		rterror("Invalid pixel operation arguments");
		return false;
	}
	/* Keep the iterator's alignment diagnostics when switching callback paths. */
	if (!_rti_grid_init(itrset, itrcount, extenttype, customextent, "rt_raster_iterator", &grid, rtnraster))
		return false;
	if (!grid)
		return true;
	size_t band_bytes;
	int pixbytes = rt_pixtype_size_for(__func__, pixtype);
	if (!rt_band_data_size(__func__, grid->width, grid->height, pixbytes, RT_MAX_ALLOC_SIZE, &band_bytes) ||
	    rt_raster_generate_new_band(grid->extent, pixtype, nodataval, hasnodata, nodataval, 0) < 0)
	{
		rt_raster_grid_destroy(grid);
		return false;
	}
	rt_band dst = rt_raster_get_band(grid->extent, 0);
	double *vals = rtalloc((itrcount + grid->width) * sizeof(double));
	bool *nodata = rtalloc(itrcount * sizeof(bool) + grid->width);
	size_t bytes = ((size_t)grid->width * grid->height + 7) / 8;
	uint8_t *missing = hasnodata ? NULL : rtalloc(bytes);
	bool success = vals && nodata && (hasnodata || missing);
	if (missing)
		memset(missing, 0, bytes);
	if (success)
		success = _rti_pixel_rows(
		    grid, dst, callback, userarg, vals, nodata, !hasnodata || FLT_EQ(nodataval, 0.0), missing);
	else
		rterror("Could not allocate pixel operation buffers");
	if (vals)
		rtdealloc(vals);
	if (nodata)
		rtdealloc(nodata);
	if (missing)
		rtdealloc(missing);
	if (success)
	{
		*rtnraster = grid->extent;
		grid->extent = NULL;
	}
	else
		rt_band_destroy(dst);
	rt_raster_grid_destroy(grid);
	return success;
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
 * @return true on success, false on error
 */
bool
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

	_rti_iterator_arg _param = NULL;
	rt_pixel npixels;

	int i = 0;
	int callback_result = 0;
	bool success;
	int inextent = 0;
	int x = 0;
	int y = 0;
	int _x = 0;
	int _y = 0;

	int _width = 0;
	int _height = 0;

	double minval;
	double value;
	bool isnodata;
	int nodata;
	bool pixel_nodata;
	bool burned_minval_for_nodata = false;
	size_t output_pixel_count;
	size_t dynamic_nodata_count = 0;
	bool single_pixel_path = distancex == 0 && distancey == 0 && !mask;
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
		rterror("Invalid single-raster mask origin");
		return false;
	}

	/* check that callback function is not NULL */
	if (callback == NULL)
	{
		rterror("Callback function not provided");
		return false;
	}

	/* check that pixtype != PT_END */
	if (pixtype == PT_END)
	{
		rterror("Pixel type cannot be PT_END");
		return false;
	}

	if (!_rti_prepare_grid("rt_raster_iterator",
			       itrset,
			       itrcount,
			       extenttype,
			       customextent,
			       distancex,
			       distancey,
			       mask,
			       &_param,
			       &rtnrast,
			       &output_pixel_count))
		return false;

	if (!_param)
	{
		*rtnraster = rtnrast;
		return true;
	}

	_width = rt_raster_get_width(rtnrast);
	_height = rt_raster_get_height(rtnrast);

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
		rterror("Could not initialize empty values and NODATA");

		_rti_iterator_arg_destroy(_param);
		rt_raster_destroy(rtnrast);

		return false;
	}

	mask_window = mask && itrcount == 1 && mask->values && mask->nodata &&
		      mask->dimx == _param->dimension.columns && mask->dimy == _param->dimension.rows;
	if (mask_window && _param->band.rtband[0] && !_param->band.isnodata[0])
	{
		rt_pixtype pixtype = rt_band_get_pixtype(_param->band.rtband[0]);
		bool unsigned_integer = pixtype == PT_1BB || pixtype == PT_2BUI || pixtype == PT_4BUI ||
					pixtype == PT_8BUI || pixtype == PT_16BUI || pixtype == PT_32BUI;

		_param->optimize_weighted_zeros = mask->weighted && !_param->band.hasnodata[0] && unsigned_integer;
		if (!_rti_index_mask(_param, mask))
		{
			rterror("Could not index mask");
			_rti_iterator_arg_destroy(_param);
			rt_raster_destroy(rtnrast);
			return false;
		}
	}

	/* create output band */
	if (rt_raster_generate_new_band(rtnrast, pixtype, nodataval, hasnodata, nodataval, 0) < 0)
	{
		rterror("Could not add new band to output raster");

		_rti_iterator_arg_destroy(_param);
		rt_raster_destroy(rtnrast);

		return false;
	}

	/* get output band */
	rtnband = rt_raster_get_band(rtnrast, 0);
	if (rtnband == NULL)
	{
		rterror("Could not get new band from output raster");

		_rti_iterator_arg_destroy(_param);
		rt_raster_destroy(rtnrast);

		return false;
	}

	/* output band's minimum value */
	minval = rt_band_get_min_value(rtnband);

	/* initialize argument for callback function */
	if (!_rti_iterator_arg_callback_init(_param))
	{
		rterror("Could not initialize callback function argument");

		_rti_iterator_arg_destroy(_param);
		rt_band_destroy(rtnband);
		rt_raster_destroy(rtnrast);

		return false;
	}

	if (single_pixel_path)
	{
		_param->single_values = rtalloc(sizeof(double) * itrcount);
		_param->single_nodatas = rtalloc(sizeof(bool) * itrcount);
		_param->single_value_rows = rtalloc(sizeof(double *) * itrcount);
		_param->single_nodata_rows = rtalloc(sizeof(bool *) * itrcount);
		if (!_param->single_values || !_param->single_nodatas || !_param->single_value_rows ||
		    !_param->single_nodata_rows)
			return _rti_iterator_fail(
			    _param, rtnband, rtnrast, "Could not allocate single-pixel row buffers");
		for (uint32_t k = 0; k < itrcount; k++)
		{
			_param->single_value_rows[k] = &_param->single_values[k];
			_param->single_nodata_rows[k] = &_param->single_nodatas[k];
		}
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
						if (!rt_band_get_pixel(_param->band.rtband[i], x, y, &value, &isnodata))
							return _rti_iterator_fail(
							    _param,
							    rtnband,
							    rtnrast,
							    "Could not get the pixel value of band");
						missing_source_pixel = isnodata;
					}
					if (!_rti_read_mask_window(_param, mask, x, y))
					{
						rterror("Could not read masked neighborhood");
						return _rti_iterator_fail(_param, rtnband, rtnrast, NULL);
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
					if (!rt_band_get_pixel(_param->band.rtband[i], x, y, &value, &isnodata))
					{
						rterror("Could not get the pixel value of band");
						return _rti_iterator_fail(_param, rtnband, rtnrast, NULL);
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
					isnodata = true;
				}

				pixel_nodata = (_param->band.hasnodata[i] || !inextent) && isnodata;
				missing_source_pixel |= pixel_nodata;

				/* A 1x1 callback window needs no pixel record or conversion. */
				if (single_pixel_path)
				{
					_param->single_values[i] = pixel_nodata ? 0 : value;
					_param->single_nodatas[i] = pixel_nodata;
					_param->arg->values[i] = &_param->single_value_rows[i];
					_param->arg->nodata[i] = &_param->single_nodata_rows[i];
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
					rterror("Could not reallocate memory for neighborhood");
					return _rti_iterator_fail(_param, rtnband, rtnrast, NULL);
				}

				npixels[pixel_count - 1].x = x;
				npixels[pixel_count - 1].y = y;
				npixels[pixel_count - 1].nodata = pixel_nodata;
				npixels[pixel_count - 1].value = value;
				RASTER_DEBUGF(4, "value, nodata: %f, %d", value, npixels[pixel_count - 1].nodata);

				/* convert set of rt_pixel to 2D array */
				success = rt_pixel_set_to_array(npixels,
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
				if (!success)
				{
					rterror("Could not create 2D array of neighborhood");
					return _rti_iterator_fail(_param, rtnband, rtnrast, NULL);
				}
			}

			/* callback */
			_param->arg->missing_source_pixel = missing_source_pixel;
			RASTER_DEBUG(4, "calling callback function");
			value = 0;
			nodata = 0;
			callback_result = callback(_param->arg, userarg, &value, &nodata);

			/* free memory from callback */
			if (!single_pixel_path)
				_rti_iterator_arg_callback_clean(_param);

			/* handle callback status */
			if (callback_result == 0)
			{
				rterror("Callback function returned an error");
				return _rti_iterator_fail(_param, rtnband, rtnrast, NULL);
			}

			/* burn value to pixel */
			bool set_pixel_success = true;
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
				set_pixel_success = rt_band_set_pixel(rtnband, _x, _y, value, NULL);
				RASTER_DEBUGF(4, "burning pixel (%d, %d) with value: %f", _x, _y, value);
			}
			else if (!hasnodata)
			{
				burned_minval_for_nodata = true;
				set_pixel_success = rt_band_set_pixel(rtnband, _x, _y, minval, NULL);
				RASTER_DEBUGF(4, "burning pixel (%d, %d) with minval: %f", _x, _y, minval);
			}
			else
			{
				RASTER_DEBUGF(4, "NOT burning pixel (%d, %d)", _x, _y);
			}
			if (!set_pixel_success)
			{
				rterror("Could not set pixel value");
				return _rti_iterator_fail(_param, rtnband, rtnrast, NULL);
			}
		}
	}

	if (_param->dynamic_nodata_pixels &&
	    !_rti_materialize_dynamic_nodata(
		_param->dynamic_nodata_pixels, rtnband, _width, output_pixel_count, dynamic_nodata_count))
		return _rti_iterator_fail(_param, rtnband, rtnrast, NULL);

	/* lots of cleanup */
	_rti_iterator_arg_destroy(_param);

	*rtnraster = rtnrast;
	return true;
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
		rterror("Could not allocate memory for _rti_color_arg");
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
			rterror("Could not create output raster");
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
}

static void
set_constant_destination(rt_reclassexpr expr, double value)
{ expr->dst = (struct rt_reclassrange){.min = value, .max = value, .inc_min = 1, .inc_max = 1}; }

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
		rterror("colormap must have at least one entry");
		return NULL;
	}

	/* nband is valid */
	if (!rt_raster_has_band(raster, nband))
	{
		rterror("raster has no band at index %d", nband);
		return NULL;
	}

	band = rt_raster_get_band(raster, nband);
	if (band == NULL)
	{
		rterror("Could not get band at index %d", nband);
		return NULL;
	}

	/* init internal variables */
	arg = _rti_colormap_arg_init(raster);
	if (arg == NULL)
	{
		rterror("Could not initialize internal variables");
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
		rterror("At least one color must be provided");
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
		rterror("Could not allocate memory for valid entries");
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
		rterror("Could not allocate memory for reclass expressions");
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
			rterror("Could not allocate memory for reclass expression");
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

			set_constant_destination(arg->expr[k], arg->nodataentry->color[i]);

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

				set_constant_destination(arg->expr[k], colormap->entry[arg->pos[j]].color[i]);
			}
			else if (colormap->method == CM_EXACT)
			{
				arg->expr[k]->src.min = colormap->entry[arg->pos[j]].value;
				arg->expr[k]->src.inc_min = 1;
				arg->expr[k]->src.exc_min = 0;

				arg->expr[k]->src.max = colormap->entry[arg->pos[j]].value;
				arg->expr[k]->src.inc_max = 1;
				arg->expr[k]->src.exc_max = 0;

				set_constant_destination(arg->expr[k], colormap->entry[arg->pos[j]].color[i]);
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

			set_constant_destination(arg->expr[k], 0);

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
			rterror("Could not reclassify band");
			_rti_colormap_arg_destroy(arg);
			return NULL;
		}

		/* add reclassified band to raster */
		if (rt_raster_add_band(arg->raster, arg->band, rt_raster_get_num_bands(arg->raster)) < 0)
		{
			rterror("Could not add reclassified band to output raster");
			_rti_colormap_arg_destroy(arg);
			return NULL;
		}
	}

	rtnraster = arg->raster;
	arg->raster = NULL;
	_rti_colormap_arg_destroy(arg);

	return rtnraster;
}

/******************************************************************************
 * rt_band_convolve()
 ******************************************************************************/

static inline double
_rt_convolve_zero(double value)
{
	uint64_t bits;

	/* Clear -0.0 in integer bits so -fno-signed-zeros cannot fold it away. */
	memcpy(&bits, &value, sizeof(bits));
	if ((bits << 1) == 0)
		bits = 0;
	memcpy(&value, &bits, sizeof(bits));
	return value;
}

static bool
_rt_convolve_1d(const double *in_val,
		const double *in_w,
		double *out_val,
		double *out_w,
		uint16_t width,
		uint16_t height,
		const double *kernel,
		uint16_t klen,
		bool along_x)
{
	uint16_t radius = (klen - 1U) / 2U;
	uint16_t outer_len = along_x ? height : width;
	uint16_t line_len = along_x ? width : height;
	size_t step = along_x ? 1U : width;

	/* When a uniform kernel covers the whole line, every output pixel gets the same sum
	 * (left-to-right addition differs slightly in rounding order from center-out). */
	if (radius >= line_len - 1U)
	{
		double k0 = kernel[0];
		bool uniform = true;
		for (uint16_t i = 1; i < klen; i++)
		{
			if (kernel[i] != k0)
			{
				uniform = false;
				break;
			}
		}
		if (uniform)
		{
			for (uint16_t outer = 0; outer < outer_len; outer++)
			{
				size_t line_offset = along_x ? (size_t)outer * width : outer;
				double vsum = 0.0, wsum = 0.0;

				LW_ON_INTERRUPT(return false);
				for (uint16_t p = 0; p < line_len; p++)
				{
					size_t src = line_offset + (size_t)p * step;
					if ((p & 4095U) == 0)
						LW_ON_INTERRUPT(return false);
					vsum += in_val[src] * k0;
					if (in_w)
						wsum += in_w[src] * k0;
				}
				for (uint16_t p = 0; p < line_len; p++)
				{
					size_t dst = line_offset + (size_t)p * step;
					out_val[dst] = vsum;
					if (out_w)
						out_w[dst] = wsum;
				}
			}
			return true;
		}
	}

	for (uint16_t outer = 0; outer < outer_len; outer++)
	{
		size_t line_offset = along_x ? (size_t)outer * width : outer;

		LW_ON_INTERRUPT(return false);
		for (uint16_t p = 0; p < line_len; p++)
		{
			size_t dst = line_offset + (size_t)p * step;
			uint16_t max_d = p > (line_len - 1U - p) ? p : (line_len - 1U - p);
			double vsum = in_val[dst] * kernel[radius];
			double wsum = in_w ? in_w[dst] * kernel[radius] : 0.0;

			if ((p & 1023U) == 0)
				LW_ON_INTERRUPT(return false);
			if (max_d > radius)
				max_d = radius;

			for (uint16_t d = 1; d <= max_d; d++)
			{
				size_t off = (size_t)d * step;

				if ((d & 4095U) == 0)
					LW_ON_INTERRUPT(return false);

				vsum += ((p >= d) ? in_val[dst - off] * kernel[radius - d] : 0.0) +
					((p + d < line_len) ? in_val[dst + off] * kernel[radius + d] : 0.0);
				if (in_w)
					wsum += ((p >= d) ? in_w[dst - off] * kernel[radius - d] : 0.0) +
						((p + d < line_len) ? in_w[dst + off] * kernel[radius + d] : 0.0);
			}
			out_val[dst] = vsum;
			if (out_w)
				out_w[dst] = wsum;
		}
	}
	return true;
}

static inline void
_rt_band_accum_sample(double v,
		      bool missing,
		      double *val_out,
		      uint8_t *valid_out,
		      bool *any_missing,
		      bool *any_valid,
		      bool *all_finite,
		      double *bmin,
		      double *bmax)
{
	if (missing)
	{
		*val_out = 0.0;
		*valid_out = 0;
		*any_missing = true;
		return;
	}
	*val_out = v;
	*valid_out = 1;
	*any_valid = true;
	if (!isfinite(v))
		*all_finite = false;
	else
	{
		if (v < *bmin)
			*bmin = v;
		if (v > *bmax)
			*bmax = v;
	}
}

bool
rt_band_read_samples(rt_band src,
		     double **vals_out,
		     uint8_t **valid_out,
		     bool *any_missing_out,
		     bool *all_nodata_out,
		     bool *all_finite_out,
		     double *bmin_out,
		     double *bmax_out)
{
	uint16_t width = rt_band_get_width(src);
	uint16_t height = rt_band_get_height(src);
	size_t ncells = (size_t)width * height, dbytes = 0;
	double *vals;
	uint8_t *valid;
	bool any_missing = false, any_valid = false, all_finite = true;
	double bmin = INFINITY, bmax = -INFINITY;

	if (rt_band_get_isnodata_flag(src))
	{
		*vals_out = NULL;
		*valid_out = NULL;
		*any_missing_out = ncells > 0;
		*all_nodata_out = true;
		if (all_finite_out)
			*all_finite_out = true;
		return true;
	}
	if (!rt_band_data_size(__func__, width, height, sizeof(double), SIZE_MAX, &dbytes))
		return false;

	vals = rtalloc(dbytes);
	valid = rtalloc(ncells ? ncells : 1U);
	if (!vals || !valid)
	{
		if (vals)
			rtdealloc(vals);
		if (valid)
			rtdealloc(valid);
		rterror("Out of memory reading band samples");
		return false;
	}

	if (!rt_band_is_offline(src) && rt_band_get_data(src) != NULL &&
	    (rt_band_get_pixtype(src) == PT_8BUI || rt_band_get_pixtype(src) == PT_16BSI ||
	     rt_band_get_pixtype(src) == PT_16BUI || rt_band_get_pixtype(src) == PT_32BSI ||
	     rt_band_get_pixtype(src) == PT_32BF || rt_band_get_pixtype(src) == PT_64BF))
	{
		rt_pixtype pt = rt_band_get_pixtype(src);
		const uint8_t *data = rt_band_get_data(src);
		bool hasnodata = rt_band_get_hasnodata_flag(src) != 0;
		double nd = 0.0;
		float nd_f = 0.0f;
		bool nd_f_ok = false;

		if (hasnodata)
		{
			rt_band_get_nodata(src, &nd);
			if (pt == PT_32BF && isfinite(nd) && fabs(nd) <= (double)FLT_MAX)
			{
				nd_f = (float)nd;
				nd_f_ok = true;
			}
		}

		for (size_t idx = 0; idx < ncells; idx++)
		{
			double v = 0.0;
			bool missing;

			if ((idx & 65535U) == 0)
				LW_ON_INTERRUPT(rtdealloc(vals); rtdealloc(valid); return false);

			switch (pt)
			{
			case PT_8BUI:
				v = data[idx];
				break;
			case PT_16BSI:
				v = ((const int16_t *)data)[idx];
				break;
			case PT_16BUI:
				v = ((const uint16_t *)data)[idx];
				break;
			case PT_32BSI:
				v = ((const int32_t *)data)[idx];
				break;
			case PT_32BF:
				v = ((const float *)data)[idx];
				break;
			case PT_64BF:
				v = ((const double *)data)[idx];
				break;
			default:
				break;
			}
			if (!hasnodata)
				missing = false;
			else if (pt == PT_64BF)
				missing = FLT_EQ(v, nd);
			else if (pt == PT_32BF && nd_f_ok && isfinite(v))
				missing = FLT_EQ(v, nd) || FLT_EQ((float)v, nd_f);
			else
				missing = rt_band_clamped_value_is_nodata(src, v);
			_rt_band_accum_sample(
			    v, missing, &vals[idx], &valid[idx], &any_missing, &any_valid, &all_finite, &bmin, &bmax);
		}
	}
	else
	{
		for (uint16_t y = 0; y < height; y++)
		{
			LW_ON_INTERRUPT(rtdealloc(vals); rtdealloc(valid); return false);
			for (uint16_t x = 0; x < width; x++)
			{
				double v = 0.0;
				bool missing = false;
				size_t idx = (size_t)y * width + x;

				if (!rt_band_get_pixel(src, x, y, &v, &missing))
				{
					rtdealloc(vals);
					rtdealloc(valid);
					return false;
				}
				_rt_band_accum_sample(
				    v, missing, &vals[idx], &valid[idx], &any_missing, &any_valid, &all_finite, &bmin, &bmax);
			}
		}
	}

	if (!any_valid)
	{
		rtdealloc(vals);
		rtdealloc(valid);
		vals = NULL;
		valid = NULL;
	}
	*vals_out = vals;
	*valid_out = valid;
	*any_missing_out = any_missing;
	*all_nodata_out = !any_valid;
	if (all_finite_out)
		*all_finite_out = all_finite;
	if (bmin_out)
		*bmin_out = bmin;
	if (bmax_out)
		*bmax_out = bmax;
	return true;
}

static bool
_rt_convolve_2d_centered(const double *vals,
			 const uint8_t *valid,
			 uint16_t width,
			 uint16_t height,
			 const double *kernel,
			 uint16_t kwidth,
			 uint16_t kheight,
			 double scale,
			 bool add_center,
			 bool skip_nonfinite,
			 double *out_vals,
			 bool *overflowed)
{
	int32_t rx = (int32_t)(kwidth / 2U);
	int32_t ry = (int32_t)(kheight / 2U);

	for (uint16_t y = 0; y < height; y++)
	{
		int32_t sy0 = (int32_t)y > ry ? (int32_t)y - ry : 0;
		int32_t sy1 = (int32_t)y + ry < height ? (int32_t)y + ry : (int32_t)height - 1;

		LW_ON_INTERRUPT(return false);
		for (uint16_t x = 0; x < width; x++)
		{
			size_t idx = (size_t)y * width + x;
			double center = vals[idx];
			int32_t sx0 = (int32_t)x > rx ? (int32_t)x - rx : 0;
			int32_t sx1 = (int32_t)x + rx < width ? (int32_t)x + rx : (int32_t)width - 1;
			bool need_scale = isfinite(center) && fabs(center) > 0x1p1010;
			double sum = 0.0, term, out;

			if (!valid[idx] || (skip_nonfinite && !isfinite(center)))
			{
				out_vals[idx] = (skip_nonfinite && add_center) ? NAN : 0.0;
				continue;
			}
			if (scale == 0.0)
			{
				out_vals[idx] = add_center ? center : 0.0;
				continue;
			}

			for (int32_t sy = sy0; sy <= sy1 && !need_scale && isfinite(center); sy++)
			{
				size_t krow = (size_t)(sy - (int32_t)y + ry) * kwidth;
				size_t srow = (size_t)sy * width;

				for (int32_t sx = sx0; sx <= sx1; sx++)
				{
					size_t nidx = srow + (size_t)sx;
					double k = kernel[krow + (size_t)(sx - (int32_t)x + rx)];

					if (k != 0.0 && valid[nidx] && isfinite(vals[nidx]) &&
					    fabs(vals[nidx]) > 0x1p1010)
					{
						need_scale = true;
						break;
					}
				}
			}

			for (int32_t sy = sy0; sy <= sy1; sy++)
			{
				size_t krow = (size_t)(sy - (int32_t)y + ry) * kwidth;
				size_t srow = (size_t)sy * width;

				for (int32_t sx = sx0; sx <= sx1; sx++)
				{
					size_t nidx = srow + (size_t)sx;
					double k = kernel[krow + (size_t)(sx - (int32_t)x + rx)];
					double diff;

					if (k == 0.0 || (sx == (int32_t)x && sy == (int32_t)y) || !valid[nidx] ||
					    (skip_nonfinite && !isfinite(vals[nidx])))
						continue;
					diff = need_scale ? (vals[nidx] * 0x1p-6 - center * 0x1p-6)
							  : (vals[nidx] - center);
					sum += k * diff;
				}
			}

			if (need_scale)
				term = (fabs(scale) < 1.0) ? ((scale * 64.0) * sum) : ((scale * sum) * 64.0);
			else
				term = scale * sum;
			out = add_center ? (center + term) : term;
			if (!isfinite(out) && isfinite(center) && isfinite(sum))
			{
				if (overflowed)
					*overflowed = true;
				return false;
			}
			out_vals[idx] = out;
		}
	}
	return true;
}

bool
rt_band_write_masked(rt_band dst,
		     const double *vals,
		     const uint8_t *valid,
		     bool any_missing,
		     bool all_nodata,
		     bool *nodata_exhausted)
{
	uint16_t width = rt_band_get_width(dst);
	uint16_t height = rt_band_get_height(dst);
	size_t ncells = (size_t)width * height;
	rt_pixtype dst_pt = rt_band_get_pixtype(dst);
	int dst_hasnodata = rt_band_get_hasnodata_flag(dst);
	void *dst_data = !rt_band_is_offline(dst) ? rt_band_get_data(dst) : NULL;
	double marker = 0.0;

	if (dst_hasnodata)
		rt_band_get_nodata(dst, &marker);
	else
		marker = rt_pixtype_get_min_value(dst_pt);

	if (nodata_exhausted)
		*nodata_exhausted = false;
	if (all_nodata)
	{
		if (!dst_hasnodata && !rt_band_set_nodata(dst, marker, NULL))
			return false;
		rt_band_init_value(dst, marker);
		rt_band_set_isnodata_flag(dst, 1);
		return true;
	}

	if (!any_missing && dst_data && (dst_pt == PT_32BF || dst_pt == PT_64BF))
	{
		if (dst_pt == PT_64BF)
			memcpy(dst_data, vals, ncells * sizeof(double));
		else
		{
			float *fp = (float *)dst_data;
			for (size_t i = 0; i < ncells; i++)
				fp[i] = (float)vals[i];
		}
		rt_band_set_isnodata_flag(dst, 0);
		return true;
	}

	if (dst_data && (dst_pt == PT_32BF || dst_pt == PT_64BF))
	{
		if (dst_pt == PT_32BF)
		{
			float *fp = (float *)dst_data;
			for (size_t i = 0; i < ncells; i++)
				if (valid[i])
					fp[i] = (float)vals[i];
		}
		else
		{
			double *dp = (double *)dst_data;
			for (size_t i = 0; i < ncells; i++)
				if (valid[i])
					dp[i] = vals[i];
		}
		rt_band_set_isnodata_flag(dst, 0);
	}
	else
	{
		for (uint16_t y = 0; y < height; y++)
		{
			LW_ON_INTERRUPT(return false);
			for (uint16_t x = 0; x < width; x++)
			{
				size_t idx = (size_t)y * width + x;

				if (valid[idx] && !rt_band_set_pixel(dst, x, y, vals[idx], NULL))
					return false;
			}
		}
	}
	if (!any_missing)
		return true;

	if (!dst_hasnodata)
	{
		if (!rt_band_find_masked_nodata(dst, valid, &marker))
		{
			if (nodata_exhausted)
				*nodata_exhausted = true;
			return false;
		}
		if (!rt_band_set_nodata(dst, marker, NULL))
			return false;
	}
	if (dst_data && (dst_pt == PT_32BF || dst_pt == PT_64BF))
	{
		if (dst_pt == PT_32BF)
		{
			float *fp = (float *)dst_data;
			float mf = (float)marker;
			for (size_t i = 0; i < ncells; i++)
				if (!valid[i])
					fp[i] = mf;
		}
		else
		{
			double *dp = (double *)dst_data;
			for (size_t i = 0; i < ncells; i++)
				if (!valid[i])
					dp[i] = marker;
		}
	}
	else
	{
		for (uint16_t y = 0; y < height; y++)
		{
			LW_ON_INTERRUPT(return false);
			for (uint16_t x = 0; x < width; x++)
			{
				size_t idx = (size_t)y * width + x;

				if (!valid[idx] && !rt_band_set_pixel(dst, x, y, marker, NULL))
					return false;
			}
		}
	}
	return true;
}

struct rt_convolve_bufs {
	double *vals;
	double *weights;
	double *tmp_val;
	double *tmp_w;
	uint8_t *valid;
};

static void
rt_convolve_bufs_free(struct rt_convolve_bufs *b)
{
	if (b->valid)
		rtdealloc(b->valid);
	if (b->tmp_w)
		rtdealloc(b->tmp_w);
	if (b->tmp_val)
		rtdealloc(b->tmp_val);
	if (b->weights)
		rtdealloc(b->weights);
	if (b->vals)
		rtdealloc(b->vals);
}

static bool
_rt_band_convolve_work(struct rt_convolve_bufs *b,
		       rt_band src,
		       rt_band dst,
		       const double *kx,
		       const double *ky,
		       const bool *knull,
		       uint16_t kwidth,
		       uint16_t kheight,
		       uint16_t width,
		       uint16_t height,
		       bool separable,
		       bool normalize)
{
	size_t dbytes = (size_t)width * height * sizeof(double);
	int dst_hasnodata = rt_band_get_hasnodata_flag(dst);
	double dst_nodata = dst_hasnodata ? 0.0 : rt_band_get_min_value(dst);
	double bmin = INFINITY, bmax = -INFINITY;
	bool any_missing = false, all_nodata = false, all_finite = true;
	bool clamp_minmax = false, all_missing = true;
	bool run_x = separable && (kwidth > 1 || kx[0] != 1.0);
	bool run_y = separable && (kheight > 1 || ky[0] != 1.0);
	double *vals, *weights, *tmp_val = NULL, *tmp_w = NULL;

	if (!rt_band_read_samples(src, &b->vals, &b->valid, &any_missing, &all_nodata, &all_finite, &bmin, &bmax))
		return false;

	if (dst_hasnodata)
		rt_band_get_nodata(dst, &dst_nodata);

	if (all_nodata)
	{
		if (normalize)
		{
			if (!dst_hasnodata)
			{
				rterror_func("RASTER_nMapAlgebra", "Callback returned NULL but output raster has no NODATA value");
				return false;
			}
			rt_band_init_value(dst, dst_nodata);
			rt_band_set_isnodata_flag(dst, 1);
			return true;
		}
		for (uint16_t y = 0; y < height; y++)
		{
			LW_ON_INTERRUPT(return false);
			for (uint16_t x = 0; x < width; x++)
				if (!rt_band_set_pixel(dst, x, y, 0.0, NULL))
					return false;
		}
		return true;
	}

	if (normalize)
	{
		b->weights = rtalloc(dbytes);
		if (!b->weights)
		{
			rterror_func("rt_band_convolve", "Out of memory reading band samples");
			return false;
		}
		for (size_t i = 0, n = (size_t)width * height; i < n; i++)
			b->weights[i] = b->valid[i] ? 1.0 : 0.0;
	}
	rtdealloc(b->valid);
	b->valid = NULL;

	if (!separable || run_x || run_y)
	{
		b->tmp_val = rtalloc(dbytes);
		if (normalize)
			b->tmp_w = rtalloc(dbytes);
		if (!b->tmp_val || (normalize && !b->tmp_w))
		{
			rterror_func("rt_band_convolve", "Out of memory allocating convolution buffer");
			return false;
		}
		tmp_val = b->tmp_val;
		tmp_w = b->tmp_w;
	}
	vals = b->vals;
	weights = b->weights;

	if (separable)
	{
		double *sw;

		if (run_x)
		{
			if (!_rt_convolve_1d(vals, weights, tmp_val, tmp_w, width, height, kx, kwidth, true))
				return false;
			sw = vals;
			vals = tmp_val;
			tmp_val = sw;
			sw = weights;
			weights = tmp_w;
			tmp_w = sw;
		}
		if (run_y)
		{
			if (!_rt_convolve_1d(vals, weights, tmp_val, tmp_w, width, height, ky, kheight, false))
				return false;
			sw = vals;
			vals = tmp_val;
			tmp_val = sw;
			sw = weights;
			weights = tmp_w;
			tmp_w = sw;
		}
	}
	else
	{
		int32_t rx = (int32_t)(kwidth / 2U);
		int32_t ry = (int32_t)(kheight / 2U);
		double *sw;

		for (uint16_t y = 0; y < height; y++)
		{
			int32_t sy0 = (int32_t)y > ry ? (int32_t)y - ry : 0;
			int32_t sy1 = (int32_t)y + ry < height ? (int32_t)y + ry : (int32_t)height - 1;

			LW_ON_INTERRUPT(return false);
			for (uint16_t x = 0; x < width; x++)
			{
				int32_t sx0 = (int32_t)x > rx ? (int32_t)x - rx : 0;
				int32_t sx1 = (int32_t)x + rx < width ? (int32_t)x + rx : (int32_t)width - 1;
				double vsum = 0.0, wsum = 0.0;

				if ((x & 1023U) == 0)
					LW_ON_INTERRUPT(return false);
				for (int32_t sy = sy0; sy <= sy1; sy++)
				{
					size_t krow = (size_t)(sy - (int32_t)y + ry) * kwidth;
					size_t srow = (size_t)sy * width;

					for (int32_t sx = sx0; sx <= sx1; sx++)
					{
						size_t kidx = krow + (size_t)(sx - (int32_t)x + rx);

						if (knull && knull[kidx])
							continue;
						vsum += vals[srow + sx] * kx[kidx];
						if (normalize)
							wsum += weights[srow + sx] * kx[kidx];
					}
				}
				tmp_val[(size_t)y * width + x] = vsum;
				if (normalize)
					tmp_w[(size_t)y * width + x] = wsum;
			}
		}
		sw = vals;
		vals = tmp_val;
		tmp_val = sw;
		sw = weights;
		weights = tmp_w;
		tmp_w = sw;
	}
	b->vals = vals;
	b->tmp_val = tmp_val;
	b->weights = weights;
	b->tmp_w = tmp_w;

	if (normalize && all_finite)
	{
		size_t n = separable ? kwidth : (size_t)kwidth * kheight;

		clamp_minmax = true;
		for (size_t i = 0; i < n && clamp_minmax; i++)
			clamp_minmax = (!separable && knull && knull[i]) || kx[i] >= 0.0;
		for (uint16_t i = 0; separable && i < kheight && clamp_minmax; i++)
			clamp_minmax = ky[i] >= 0.0;
	}

	if (normalize && dst_hasnodata)
		rt_band_init_value(dst, dst_nodata);
	for (uint16_t y = 0; y < height; y++)
	{
		LW_ON_INTERRUPT(return false);
		for (uint16_t x = 0; x < width; x++)
		{
			size_t idx = (size_t)y * width + x;
			double out;

			if (!normalize)
			{
				if (!rt_band_set_pixel(dst, x, y, _rt_convolve_zero(vals[idx]), NULL))
					return false;
				continue;
			}
			if (!(weights[idx] > 0.0))
			{
				if (!dst_hasnodata)
				{
					rterror_func("RASTER_nMapAlgebra", "Callback returned NULL but output raster has no NODATA value");
					return false;
				}
				continue;
			}
			out = vals[idx] / weights[idx];
			if (isnan(out) && dst_hasnodata && isnan(dst_nodata))
				continue;
			if (clamp_minmax && !isnan(out))
				out = out < bmin ? bmin : (out > bmax ? bmax : out);
			if (!rt_band_set_pixel(dst, x, y, _rt_convolve_zero(out), NULL))
				return false;
			all_missing = false;
		}
	}
	if (normalize && all_missing && dst_hasnodata)
		rt_band_set_isnodata_flag(dst, 1);
	return true;
}

bool
rt_band_convolve(rt_band src,
		 rt_band dst,
		 const double *kx,
		 const double *ky,
		 const bool *knull,
		 uint16_t kwidth,
		 uint16_t kheight,
		 bool separable,
		 bool normalize)
{
	struct rt_convolve_bufs bufs = {0};
	uint16_t width, height;
	bool ok;

	if (!src || !dst || !kx || (separable && !ky) || rt_band_get_width(src) != rt_band_get_width(dst) ||
	    rt_band_get_height(src) != rt_band_get_height(dst) || kwidth == 0 || (kwidth & 1U) == 0 || kheight == 0 ||
	    (kheight & 1U) == 0)
	{
		rterror("Invalid band or kernel dimensions");
		return false;
	}

	width = rt_band_get_width(src);
	height = rt_band_get_height(src);
	if (width == 0 || height == 0)
		return true;

	ok = _rt_band_convolve_work(
	    &bufs, src, dst, kx, ky, knull, kwidth, kheight, width, height, separable, normalize);
	rt_convolve_bufs_free(&bufs);
	return ok;
}

bool
rt_band_convolve_centered(rt_band src,
			  rt_band dst,
			  const double *kernel,
			  uint16_t kwidth,
			  uint16_t kheight,
			  double scale,
			  bool add_center,
			  bool *overflowed,
			  bool *nodata_exhausted)
{
	uint16_t width, height;
	double *vals = NULL, *out_vals = NULL;
	uint8_t *valid = NULL;
	bool any_missing = false, all_nodata = false, ok = false;

	if (overflowed)
		*overflowed = false;
	if (nodata_exhausted)
		*nodata_exhausted = false;
	if (!src || !dst || !kernel || rt_band_get_width(src) != rt_band_get_width(dst) ||
	    rt_band_get_height(src) != rt_band_get_height(dst) || kwidth == 0 || (kwidth & 1U) == 0 || kheight == 0 ||
	    (kheight & 1U) == 0)
	{
		rterror("Invalid band or kernel dimensions");
		return false;
	}

	width = rt_band_get_width(src);
	height = rt_band_get_height(src);
	if (width == 0 || height == 0)
		return true;
	if (!rt_band_read_samples(src, &vals, &valid, &any_missing, &all_nodata, NULL, NULL, NULL))
		return false;

	if (all_nodata)
		return rt_band_write_masked(dst, NULL, NULL, any_missing, true, nodata_exhausted);

	out_vals = rtalloc((size_t)width * height * sizeof(double));
	if (!out_vals)
		rterror("Out of memory allocating output buffer");
	else if (_rt_convolve_2d_centered(
		     vals, valid, width, height, kernel, kwidth, kheight, scale, add_center, false, out_vals, overflowed))
		ok = rt_band_write_masked(dst, out_vals, valid, any_missing, false, nodata_exhausted);

	if (out_vals)
		rtdealloc(out_vals);
	rtdealloc(vals);
	rtdealloc(valid);
	return ok;
}

static double
_rt_edge_nodata_for_pixtype(rt_pixtype pixtype)
{
	switch (pixtype)
	{
	case PT_2BUI:
		return 3.0;
	case PT_4BUI:
		return 15.0;
	case PT_8BUI:
		return 255.0;
	case PT_16BUI:
		return 65535.0;
	case PT_32BUI:
		return 4294967295.0;
	case PT_16BF:
		return -8192.0;
	case PT_8BSI:
	case PT_16BSI:
	case PT_32BSI:
		return -1.0;
	default:
		return -9999.0;
	}
}

static bool
_rt_canny_hysteresis(uint8_t *cls, uint16_t width, uint16_t height)
{
	size_t ncells = (size_t)width * height;
	size_t cap = ncells < 256 ? ncells : 256, top = 0;
	uint32_t *stack = rtalloc((cap ? cap : 1U) * sizeof(*stack));

	if (!stack)
		return false;

	for (size_t i = 0; i < ncells; i++)
	{
		if (cls[i] != 3)
			continue;
		if (top == cap)
		{
			cap *= 2;
			stack = rtrealloc(stack, cap * sizeof(*stack));
			if (!stack)
				return false;
		}
		stack[top++] = (uint32_t)i;
	}

	while (top)
	{
		uint32_t cell = stack[--top];
		uint16_t col = (uint16_t)(cell % width), row = (uint16_t)(cell / width);
		uint16_t x0 = col ? col - 1U : 0U, y0 = row ? row - 1U : 0U;
		uint16_t x1 = col + 1U < width ? col + 1U : width - 1U;
		uint16_t y1 = row + 1U < height ? row + 1U : height - 1U;

		if ((top & 1023U) == 0)
			LW_ON_INTERRUPT(rtdealloc(stack); return false);
		for (uint16_t ny = y0; ny <= y1; ny++)
		{
			for (uint16_t nx = x0; nx <= x1; nx++)
			{
				size_t nidx = (size_t)ny * width + nx;

				if (cls[nidx] != 2)
					continue;
				cls[nidx] = 3;
				if (top == cap)
				{
					cap *= 2;
					stack = rtrealloc(stack, cap * sizeof(*stack));
					if (!stack)
						return false;
				}
				stack[top++] = (uint32_t)nidx;
			}
		}
	}

	rtdealloc(stack);
	return true;
}

struct rt_edge_detect_bufs {
	double *vals;
	double *gx;
	double *gy;
	uint8_t *valid;
	uint8_t *dir;
	uint8_t *cls;
};

static void
rt_edge_detect_bufs_free(struct rt_edge_detect_bufs *b)
{
	if (b->cls)
		rtdealloc(b->cls);
	if (b->dir)
		rtdealloc(b->dir);
	if (b->gy)
		rtdealloc(b->gy);
	if (b->gx)
		rtdealloc(b->gx);
	if (b->vals)
		rtdealloc(b->vals);
	if (b->valid)
		rtdealloc(b->valid);
}

static bool
_rt_band_edge_detect_work(struct rt_edge_detect_bufs *b,
			  rt_band src,
			  rt_band dst,
			  uint16_t width,
			  uint16_t height,
			  bool canny,
			  double low_threshold,
			  double high_threshold,
			  bool *overflowed,
			  bool *nodata_1bb)
{
	static const double gauss_diff[9] = {1, 2, 1, 2, 0, 2, 1, 2, 1};
	static const double sobel_x[9] = {-1, 0, 1, -2, 0, 2, -1, 0, 1};
	static const double sobel_y[9] = {-1, -2, -1, 0, 0, 0, 1, 2, 1};
	static const int8_t dir_dx[4] = {1, 1, 0, -1};
	static const int8_t dir_dy[4] = {0, 1, 1, 1};
	size_t ncells = (size_t)width * height;
	double *vals, *gx, *gy, *mag;
	uint8_t *valid, *dir = NULL, *cls = NULL;
	double mag_limit = INFINITY;
	bool any_missing = false, all_nodata = false;

	if (!rt_band_read_samples(src, &b->vals, &b->valid, &any_missing, &all_nodata, NULL, NULL, NULL))
		return false;
	vals = b->vals;
	valid = b->valid;

	if (any_missing)
	{
		rt_pixtype pixtype = rt_band_get_pixtype(dst);
		double nodata;

		if (pixtype == PT_1BB)
		{
			if (nodata_1bb)
				*nodata_1bb = true;
			return false;
		}
		nodata = _rt_edge_nodata_for_pixtype(pixtype);
		if (!rt_band_set_nodata(dst, nodata, NULL))
			return false;
		rt_band_init_value(dst, nodata);
		if (!canny && nodata > 0.0)
			mag_limit = nodata - 1.0;
	}

	if (all_nodata)
	{
		rt_band_set_isnodata_flag(dst, 1);
		return true;
	}

	b->gx = rtalloc(ncells * sizeof(*b->gx));
	b->gy = rtalloc(ncells * sizeof(*b->gy));
	if (canny)
	{
		b->dir = rtalloc(ncells * sizeof(*b->dir));
		b->cls = rtalloc(ncells * sizeof(*b->cls));
	}
	if (!b->gx || !b->gy || (canny && (!b->dir || !b->cls)))
	{
		rterror_func("rt_band_edge_detect", "Out of memory allocating edge detection buffers");
		return false;
	}
	gx = b->gx;
	gy = b->gy;
	dir = b->dir;
	cls = b->cls;

	if (canny)
	{
		/* Smooth into the spare X buffer, then reuse the original samples for Gx. */
		if (!_rt_convolve_2d_centered(
			vals, valid, width, height, gauss_diff, 3, 3, 1.0 / 16.0, true, true, gx, NULL))
			return false;
		vals = gx;
		gx = b->vals;
	}

	if (!_rt_convolve_2d_centered(vals, valid, width, height, sobel_x, 3, 3, 1.0, false, true, gx, overflowed) ||
	    !_rt_convolve_2d_centered(vals, valid, width, height, sobel_y, 3, 3, 1.0, false, true, gy, overflowed))
		return false;

	if (!canny)
	{
		for (uint16_t y = 0; y < height; y++)
		{
			LW_ON_INTERRUPT(return false);
			for (uint16_t x = 0; x < width; x++)
			{
				size_t idx = (size_t)y * width + x;
				double gmag;

				if (!valid[idx])
					continue;
				gmag = hypot(gx[idx], gy[idx]);
				if (isinf(gmag))
				{
					if (overflowed)
						*overflowed = true;
					return false;
				}
				if (gmag > mag_limit)
					gmag = mag_limit;
				if (!rt_band_set_pixel(dst, x, y, gmag, NULL))
					return false;
			}
		}
		return true;
	}

	/* Both gradients are complete. The smoothed samples are no longer needed. */
	mag = vals;
	memset(cls, 0, ncells * sizeof(*cls));
	for (size_t i = 0; i < ncells; i++)
	{
		double m = hypot(gx[i], gy[i]);
		double angle;

		if (isinf(m))
		{
			if (overflowed)
				*overflowed = true;
			return false;
		}
		mag[i] = m;
		angle = atan2(gy[i], gx[i]) * (180.0 / M_PI);
		if (angle < 0.0)
			angle += 180.0;
		if (isnan(angle) || angle < 22.5 || angle >= 157.5)
			dir[i] = 0;
		else if (angle < 67.5)
			dir[i] = 1;
		else if (angle < 112.5)
			dir[i] = 2;
		else
			dir[i] = 3;
	}

	for (uint16_t y = 0; y < height; y++)
	{
		LW_ON_INTERRUPT(return false);
		for (uint16_t x = 0; x < width; x++)
		{
			size_t idx = (size_t)y * width + x;
			double m = mag[idx], m1 = 0.0, m2 = 0.0;
			int x1 = (int)x - dir_dx[dir[idx]], y1 = (int)y - dir_dy[dir[idx]];
			int x2 = (int)x + dir_dx[dir[idx]], y2 = (int)y + dir_dy[dir[idx]];

			if (!valid[idx] || !isfinite(m) || m <= 0.0)
				continue;
			if (x1 >= 0 && x1 < width && y1 >= 0 && y1 < height)
			{
				size_t i1 = (size_t)y1 * width + (size_t)x1;
				if (valid[i1] && isfinite(mag[i1]))
					m1 = mag[i1];
			}
			if (x2 >= 0 && x2 < width && y2 >= 0 && y2 < height)
			{
				size_t i2 = (size_t)y2 * width + (size_t)x2;
				if (valid[i2] && isfinite(mag[i2]))
					m2 = mag[i2];
			}
			if (m > m1 && m >= m2)
				cls[idx] = m >= high_threshold ? 3 : (m >= low_threshold ? 2 : 0);
		}
	}

	if (!_rt_canny_hysteresis(cls, width, height))
		return false;

	for (uint16_t y = 0; y < height; y++)
	{
		LW_ON_INTERRUPT(return false);
		for (uint16_t x = 0; x < width; x++)
		{
			size_t idx = (size_t)y * width + x;

			if (valid[idx] && !rt_band_set_pixel(dst, x, y, cls[idx] == 3 ? 1.0 : 0.0, NULL))
				return false;
		}
	}
	return true;
}

bool
rt_band_edge_detect(rt_band src,
		    rt_band dst,
		    bool canny,
		    double low_threshold,
		    double high_threshold,
		    bool *overflowed,
		    bool *nodata_1bb)
{
	struct rt_edge_detect_bufs bufs = {0};
	uint16_t width, height;
	bool ok;

	if (overflowed)
		*overflowed = false;
	if (nodata_1bb)
		*nodata_1bb = false;
	if (!src || !dst || rt_band_get_width(src) != rt_band_get_width(dst) ||
	    rt_band_get_height(src) != rt_band_get_height(dst))
	{
		rterror("Invalid band dimensions");
		return false;
	}

	width = rt_band_get_width(src);
	height = rt_band_get_height(src);
	if (width == 0 || height == 0)
		return true;

	ok = _rt_band_edge_detect_work(
	    &bufs, src, dst, width, height, canny, low_threshold, high_threshold, overflowed, nodata_1bb);
	rt_edge_detect_bufs_free(&bufs);
	return ok;
}

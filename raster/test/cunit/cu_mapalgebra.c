/*
 * PostGIS Raster - Raster Types for PostGIS
 *
 * Copyright (C) 2012 Regents of the University of California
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

#include "CUnit/Basic.h"
#include "cu_tester.h"

/* Trac #1058: pixel callbacks see aligned values and missing pixels. */
typedef struct pixel_op_context_t {
	uint16_t count;
	rt_extenttype extent;
	int origin;
	uint16_t width;
	double first;
	uint32_t calls;
} pixel_op_context;

static bool
pixel_op_check(const double *vals,
	       const bool *nodata,
	       uint16_t count,
	       uint32_t x,
	       uint32_t y,
	       void *userarg,
	       double *out_val,
	       bool *out_nodata)
{
	pixel_op_context *ctx = userarg;
	double sum = 0;
	if (!ctx)
		return false;
	int world_x = ctx->origin + (int)x;
	CU_ASSERT_EQUAL(count, ctx->count);
	CU_ASSERT_EQUAL(ctx->calls, y * ctx->width + x);
	for (uint16_t i = 0; i < count; i++)
	{
		bool missing = world_x < i || world_x >= i + 2 || (i == 0 && world_x == 1);
		CU_ASSERT_EQUAL(nodata[i], missing);
		CU_ASSERT_DOUBLE_EQUAL(vals[i], missing ? 0 : 10 + i, DBL_EPSILON);
		sum += vals[i];
	}
	ctx->calls++;
	*out_val = sum;
	*out_nodata = false;
	return true;
}

static bool
pixel_op_nodata(const double *vals,
		const bool *nodata,
		uint16_t count,
		uint32_t x,
		uint32_t y,
		void *userarg,
		double *out_val,
		bool *out_nodata)
{
	*out_val = 0;
	*out_nodata = x == 1;
	return true;
}

static void
test_raster_pixel_op(void)
{
	struct rt_iterator_t inputs[3];
	rt_raster rasters[3], custom = rt_raster_new(3, 2), result = NULL;
	pixel_op_context cases[] = {
	    {1, ET_FIRST, 0, 2, 10, 0},
	    {2, ET_INTERSECTION, 1, 1, 11, 0},
	    {3, ET_UNION, 0, 4, 10, 0},
	    {3, ET_FIRST, 0, 2, 10, 0},
	    {3, ET_SECOND, 1, 2, 11, 0},
	    {3, ET_LAST, 2, 2, 23, 0},
	    {3, ET_CUSTOM, -1, 3, 0, 0},
	};

	for (int i = 0; i < 3; i++)
	{
		rt_band band;
		rasters[i] = rt_raster_new(2, 2);
		rt_raster_set_offsets(rasters[i], i, 0);
		rt_raster_set_scale(rasters[i], 1, -1);
		band = cu_add_band(rasters[i], PT_32BF, 1, 99);
		CU_ASSERT_PTR_NOT_NULL_FATAL(band);
		for (int y = 0; y < 2; y++)
		{
			CU_ASSERT_TRUE(rt_band_set_pixel(band, 0, y, 10 + i, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(band, 1, y, i == 0 ? 99 : 10 + i, NULL));
		}
		inputs[i] = (struct rt_iterator_t){.raster = rasters[i], .nband = 0, .nbnodata = 1};
	}
	rt_raster_set_offsets(custom, -1, 0);
	rt_raster_set_scale(custom, 1, -1);
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		pixel_op_context *ctx = &cases[i];
		double value;
		CU_ASSERT_TRUE(rt_raster_pixel_op(
		    inputs, ctx->count, ctx->extent, custom, PT_32BF, 1, 99, ctx, pixel_op_check, &result));
		CU_ASSERT_PTR_NOT_NULL_FATAL(result);
		CU_ASSERT_EQUAL(rt_raster_get_width(result), ctx->width);
		CU_ASSERT_EQUAL(rt_raster_get_x_offset(result), ctx->origin);
		CU_ASSERT_EQUAL(ctx->calls, 2 * ctx->width);
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(result, 0), 0, 1, &value, NULL));
		CU_ASSERT_DOUBLE_EQUAL(value, ctx->first, DBL_EPSILON);
		cu_free_raster(result);
		result = NULL;
	}
	CU_ASSERT_TRUE(rt_raster_pixel_op(inputs, 1, ET_FIRST, NULL, PT_32BF, 0, 0, NULL, pixel_op_nodata, &result));
	CU_ASSERT_PTR_NOT_NULL_FATAL(result);
	{
		double value;
		bool missing;
		rt_band band = rt_raster_get_band(result, 0);
		CU_ASSERT_TRUE(rt_band_get_pixel(band, 0, 1, &value, &missing));
		CU_ASSERT_FALSE(missing);
		CU_ASSERT_DOUBLE_EQUAL(value, 0, DBL_EPSILON);
		CU_ASSERT_TRUE(rt_band_get_pixel(band, 1, 1, &value, &missing));
		CU_ASSERT_TRUE(missing);
	}
	cu_free_raster(result);
	result = NULL;
	rt_raster_set_offsets(rasters[1], 10, 0);
	CU_ASSERT_TRUE(
	    rt_raster_pixel_op(inputs, 2, ET_INTERSECTION, NULL, PT_32BF, 1, 99, NULL, pixel_op_check, &result));
	CU_ASSERT_PTR_NOT_NULL_FATAL(result);
	CU_ASSERT_TRUE(rt_raster_is_empty(result));
	cu_free_raster(result);
	result = NULL;
	inputs[0].nband = 9;
	inputs[0].nbnodata = 0;
	CU_ASSERT_FALSE(rt_raster_pixel_op(inputs, 3, ET_FIRST, NULL, PT_32BF, 1, 99, NULL, pixel_op_check, &result));
	CU_ASSERT_PTR_NULL(result);
	inputs[0].nband = 0;
	inputs[0].nbnodata = 1;
	CU_ASSERT_FALSE(rt_raster_pixel_op(inputs, 1, ET_FIRST, NULL, PT_32BF, 1, 99, NULL, pixel_op_check, &result));
	CU_ASSERT_PTR_NULL(result);
	for (int i = 0; i < 3; i++)
		cu_free_raster(rasters[i]);
	cu_free_raster(custom);
}

static uint32_t iterator_allocations;

static void *
iterator_count_allocator(size_t size)
{
	iterator_allocations++;
	return default_rt_allocator(size);
}

static void *
iterator_count_reallocator(void *mem, size_t size)
{
	iterator_allocations++;
	return default_rt_reallocator(mem, size);
}

static int
iterator_count_callback(rt_iterator_arg arg, void *userarg, double *value, int *nodata)
{ return 1; }

static uint32_t
iterator_allocations_for_size(uint16_t size, uint16_t raster_count, bool pixel_op)
{
	rt_raster raster = rt_raster_new(size, size);
	rt_band band;
	struct rt_iterator_t iterators[2];
	rt_raster result = NULL;
	uint32_t allocations;
	band = cu_add_band(raster, PT_32BF, 0, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(band);
	for (uint16_t i = 0; i < raster_count; i++)
		iterators[i] = (struct rt_iterator_t){.raster = raster, .nband = 0, .nbnodata = 1};
	iterator_allocations = 0;
	rt_set_handlers(iterator_count_allocator,
			iterator_count_reallocator,
			default_rt_deallocator,
			default_rt_error_handler,
			default_rt_info_handler,
			default_rt_warning_handler);
	if (pixel_op)
	{
		CU_ASSERT_TRUE(rt_raster_pixel_op(
		    iterators, raster_count, ET_FIRST, NULL, PT_32BF, 1, 0, NULL, pixel_op_nodata, &result));
	}
	else
	{
		CU_ASSERT_TRUE(rt_raster_iterator(iterators,
						  raster_count,
						  ET_FIRST,
						  NULL,
						  PT_32BF,
						  1,
						  0,
						  0,
						  0,
						  NULL,
						  NULL,
						  iterator_count_callback,
						  &result));
	}
	allocations = iterator_allocations;
	cu_install_raster_handlers();
	cu_free_raster(result);
	cu_free_raster(raster);
	return allocations;
}

typedef struct iterator_nodata_observations_t {
	uint32_t count;
	double values[3];
	bool nodata[3];
} iterator_nodata_observations;

static int
iterator_nodata_callback(rt_iterator_arg arg, void *userarg, double *value, int *nodata)
{
	iterator_nodata_observations *observations = userarg;

	CU_ASSERT_PTR_NOT_NULL_FATAL(arg);
	CU_ASSERT_PTR_NOT_NULL_FATAL(observations);
	CU_ASSERT_PTR_NOT_NULL_FATAL(value);
	CU_ASSERT_PTR_NOT_NULL_FATAL(nodata);
	if (observations->count >= sizeof(observations->values) / sizeof(observations->values[0]))
	{
		CU_FAIL("iterator callback exceeded observation capacity");
		return 0;
	}
	observations->values[observations->count] = arg->values[0][0][0];
	observations->nodata[observations->count] = arg->nodata[0][0][0];
	observations->count++;
	*value = 1;
	return 1;
}

static void
test_single_pixel_iterator_nodata_value(void)
{
	rt_raster raster = rt_raster_new(2, 1);
	rt_raster extent = rt_raster_new(3, 1);
	rt_band band;
	rt_iterator iterator = rtalloc(sizeof(struct rt_iterator_t));
	rt_raster result = NULL;
	iterator_nodata_observations observations = {0};

	band = cu_add_band(raster, PT_32BF, 1, 99);
	CU_ASSERT_PTR_NOT_NULL_FATAL(band);
	CU_ASSERT_TRUE(rt_band_set_pixel(band, 0, 0, 7, NULL));
	CU_ASSERT_TRUE(rt_band_set_pixel(band, 1, 0, 99, NULL));
	iterator->raster = raster;
	iterator->nband = 0;
	iterator->nbnodata = 1;
	CU_ASSERT_TRUE(rt_raster_iterator(iterator,
					  1,
					  ET_CUSTOM,
					  extent,
					  PT_32BF,
					  1,
					  0,
					  0,
					  0,
					  NULL,
					  &observations,
					  iterator_nodata_callback,
					  &result));
	CU_ASSERT_EQUAL(observations.count, 3);
	CU_ASSERT_DOUBLE_EQUAL(observations.values[0], 7, DBL_EPSILON);
	CU_ASSERT_FALSE(observations.nodata[0]);
	CU_ASSERT_DOUBLE_EQUAL(observations.values[1], 0, DBL_EPSILON);
	CU_ASSERT_TRUE(observations.nodata[1]);
	CU_ASSERT_DOUBLE_EQUAL(observations.values[2], 0, DBL_EPSILON);
	CU_ASSERT_TRUE(observations.nodata[2]);
	cu_free_raster(result);
	cu_free_raster(extent);
	cu_free_raster(raster);
	rtdealloc(iterator);
}

static void
test_single_pixel_iterator_allocation_count(void)
{
	for (uint16_t raster_count = 1; raster_count <= 2; raster_count++)
	{
		uint32_t small = iterator_allocations_for_size(8, raster_count, false);
		uint32_t large = iterator_allocations_for_size(64, raster_count, false);
		CU_ASSERT_EQUAL(small, large);
		small = iterator_allocations_for_size(8, raster_count, true);
		large = iterator_allocations_for_size(64, raster_count, true);
		CU_ASSERT_EQUAL(small, large);
	}
}

typedef struct _callback_userargs_t* _callback_userargs;
struct _callback_userargs_t {
	uint16_t rasters;
	uint32_t rows;
	uint32_t columns;
};

/* callback for 1 raster, 0 distance, FIRST or SECOND or LAST or UNION or INTERSECTION */
static int
testRasterIterator1_callback(rt_iterator_arg arg, void *userarg, double *value, int *nodata)
{
	_callback_userargs _userarg = (_callback_userargs) userarg;

	/* check that we're getting what we expect from userarg */
	CU_ASSERT_EQUAL(arg->rasters, _userarg->rasters);
	CU_ASSERT_EQUAL(arg->rows, _userarg->rows);
	CU_ASSERT_EQUAL(arg->columns, _userarg->columns);

	/* 0,0 */
	if (
		arg->dst_pixel[0] == 0 &&
		arg->dst_pixel[1] == 0
	) {
		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][0][0], 0, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][0][0]);
	}
	/* 4,4 */
	else if (
		arg->dst_pixel[0] == 4 &&
		arg->dst_pixel[1] == 4
	) {
		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][0][0], 24, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][0][0]);
	}
	/* 1,1 */
	else if (
		arg->dst_pixel[0] == 1 &&
		arg->dst_pixel[1] == 1
	) {
		CU_ASSERT_TRUE(arg->nodata[0][0][0]);
	}
	/* 2,2 */
	else if (
		arg->dst_pixel[0] == 2 &&
		arg->dst_pixel[1] == 2
	) {
		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][0][0], 12, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][0][0]);
	}
	/* 3,1 */
	else if (
		arg->dst_pixel[0] == 3 &&
		arg->dst_pixel[1] == 1
	) {
		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][0][0], 8, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][0][0]);
	}
	/* 1,0 */
	else if (
		arg->dst_pixel[0] == 1 &&
		arg->dst_pixel[1] == 0
	) {
		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][0][0], 1, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][0][0]);
	}

	return 1;
}

/* callback for 2 raster, 0 distance, UNION */
static int
testRasterIterator2_callback(rt_iterator_arg arg, void *userarg, double *value, int *nodata)
{
	_callback_userargs _userarg = (_callback_userargs) userarg;

	/* check that we're getting what we expect from userarg */
	CU_ASSERT_EQUAL(arg->rasters, _userarg->rasters);
	CU_ASSERT_EQUAL(arg->rows, _userarg->rows);
	CU_ASSERT_EQUAL(arg->columns, _userarg->columns);

	/* 0,0 */
	if (
		arg->dst_pixel[0] == 0 &&
		arg->dst_pixel[1] == 0
	) {
		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][0][0], 0, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][0][0]);

		CU_ASSERT_TRUE(arg->nodata[1][0][0]);
	}
	/* 4,4 */
	else if (
		arg->dst_pixel[0] == 4 &&
		arg->dst_pixel[1] == 4
	) {
		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][0][0], 24, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][0][0]);

		CU_ASSERT_DOUBLE_EQUAL(arg->values[1][0][0], 118, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[1][0][0]);
	}
	/* 1,1 */
	else if (
		arg->dst_pixel[0] == 1 &&
		arg->dst_pixel[1] == 1
	) {
		CU_ASSERT_TRUE(arg->nodata[0][0][0]);

		CU_ASSERT_DOUBLE_EQUAL(arg->values[1][0][0], 100, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[1][0][0]);
	}
	/* 2,2 */
	else if (
		arg->dst_pixel[0] == 2 &&
		arg->dst_pixel[1] == 2
	) {
		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][0][0], 12, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][0][0]);

		CU_ASSERT_DOUBLE_EQUAL(arg->values[1][0][0], 106, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[1][0][0]);
	}
	/* 3,1 */
	else if (
		arg->dst_pixel[0] == 3 &&
		arg->dst_pixel[1] == 1
	) {
		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][0][0], 8, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][0][0]);

		CU_ASSERT_DOUBLE_EQUAL(arg->values[1][0][0], 102, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[1][0][0]);
	}
	/* 1,0 */
	else if (
		arg->dst_pixel[0] == 1 &&
		arg->dst_pixel[1] == 0
	) {
		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][0][0], 1, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][0][0]);

		CU_ASSERT_TRUE(arg->nodata[1][0][0]);
	}
	/* 1,3 */
	else if (
		arg->dst_pixel[0] == 1 &&
		arg->dst_pixel[1] == 3
	) {
		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][0][0], 16, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][0][0]);

		CU_ASSERT_TRUE(arg->nodata[1][0][0]);
	}
	/* 5,0 */
	else if (
		arg->dst_pixel[0] == 5 &&
		arg->dst_pixel[1] == 0
	) {
		CU_ASSERT_TRUE(arg->nodata[0][0][0]);

		CU_ASSERT_TRUE(arg->nodata[1][0][0]);
	}

	return 1;
}

/* callback for 2 raster, 0 distance, INTERSECTION */
static int
testRasterIterator3_callback(rt_iterator_arg arg, void *userarg, double *value, int *nodata)
{
	_callback_userargs _userarg = (_callback_userargs) userarg;

	/* check that we're getting what we expect from userarg */
	CU_ASSERT_EQUAL(arg->rasters, _userarg->rasters);
	CU_ASSERT_EQUAL(arg->rows, _userarg->rows);
	CU_ASSERT_EQUAL(arg->columns, _userarg->columns);

	/* 0,0 */
	if (
		arg->dst_pixel[0] == 0 &&
		arg->dst_pixel[1] == 0
	) {
		CU_ASSERT_TRUE(arg->nodata[0][0][0]);

		CU_ASSERT_DOUBLE_EQUAL(arg->values[1][0][0], 100, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[1][0][0]);
	}
	/* 0,3 */
	else if (
		arg->dst_pixel[0] == 0 &&
		arg->dst_pixel[1] == 3
	) {
		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][0][0], 21, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][0][0]);

		CU_ASSERT_DOUBLE_EQUAL(arg->values[1][0][0], 115, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[1][0][0]);
	}
	/* 3,0 */
	else if (
		arg->dst_pixel[0] == 3 &&
		arg->dst_pixel[1] == 0
	) {
		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][0][0], 9, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][0][0]);

		CU_ASSERT_DOUBLE_EQUAL(arg->values[1][0][0], 103, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[1][0][0]);
	}
	/* 3,3 */
	else if (
		arg->dst_pixel[0] == 3 &&
		arg->dst_pixel[1] == 3
	) {
		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][0][0], 24, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][0][0]);

		CU_ASSERT_DOUBLE_EQUAL(arg->values[1][0][0], 118, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[1][0][0]);
	}
	/* 0,2 */
	else if (
		arg->dst_pixel[0] == 0 &&
		arg->dst_pixel[1] == 2
	) {
		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][0][0], 16, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][0][0]);

		CU_ASSERT_TRUE(arg->nodata[1][0][0]);
	}

	return 1;
}

/* callback for 2 raster, 0 distance, FIRST */
static int
testRasterIterator4_callback(rt_iterator_arg arg, void *userarg, double *value, int *nodata)
{
	_callback_userargs _userarg = (_callback_userargs) userarg;

	/* check that we're getting what we expect from userarg */
	CU_ASSERT_EQUAL(arg->rasters, _userarg->rasters);
	CU_ASSERT_EQUAL(arg->rows, _userarg->rows);
	CU_ASSERT_EQUAL(arg->columns, _userarg->columns);

	/* 0,0 */
	if (
		arg->dst_pixel[0] == 0 &&
		arg->dst_pixel[1] == 0
	) {
		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][0][0], 0, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][0][0]);

		CU_ASSERT_TRUE(arg->nodata[1][0][0]);
	}
	/* 4,4 */
	else if (
		arg->dst_pixel[0] == 4 &&
		arg->dst_pixel[1] == 4
	) {
		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][0][0], 24, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][0][0]);

		CU_ASSERT_DOUBLE_EQUAL(arg->values[1][0][0], 118, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[1][0][0]);
	}
	/* 4,1 */
	else if (
		arg->dst_pixel[0] == 4 &&
		arg->dst_pixel[1] == 1
	) {
		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][0][0], 9, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][0][0]);

		CU_ASSERT_DOUBLE_EQUAL(arg->values[1][0][0], 103, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[1][0][0]);
	}
	/* 4,0 */
	else if (
		arg->dst_pixel[0] == 4 &&
		arg->dst_pixel[1] == 0
	) {
		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][0][0], 4, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][0][0]);

		CU_ASSERT_TRUE(arg->nodata[1][0][0]);
	}

	return 1;
}

/* callback for 2 raster, 0 distance, SECOND or LAST */
static int
testRasterIterator5_callback(rt_iterator_arg arg, void *userarg, double *value, int *nodata)
{
	_callback_userargs _userarg = (_callback_userargs) userarg;

	/* check that we're getting what we expect from userarg */
	CU_ASSERT_EQUAL(arg->rasters, _userarg->rasters);
	CU_ASSERT_EQUAL(arg->rows, _userarg->rows);
	CU_ASSERT_EQUAL(arg->columns, _userarg->columns);

	/* 0,0 */
	if (
		arg->dst_pixel[0] == 0 &&
		arg->dst_pixel[1] == 0
	) {
		CU_ASSERT_TRUE(arg->nodata[0][0][0]);

		CU_ASSERT_DOUBLE_EQUAL(arg->values[1][0][0], 100, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[1][0][0]);
	}
	/* 4,4 */
	else if (
		arg->dst_pixel[0] == 4 &&
		arg->dst_pixel[1] == 4
	) {
		CU_ASSERT_TRUE(arg->nodata[0][0][0]);

		CU_ASSERT_DOUBLE_EQUAL(arg->values[1][0][0], 124, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[1][0][0]);
	}
	/* 4,1 */
	else if (
		arg->dst_pixel[0] == 4 &&
		arg->dst_pixel[1] == 1
	) {
		CU_ASSERT_TRUE(arg->nodata[0][0][0]);

		CU_ASSERT_DOUBLE_EQUAL(arg->values[1][0][0], 109, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[1][0][0]);
	}
	/* 0,2 */
	else if (
		arg->dst_pixel[0] == 0 &&
		arg->dst_pixel[1] == 2
	) {
		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][0][0], 16, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][0][0]);

		CU_ASSERT_TRUE(arg->nodata[1][0][0]);
	}

	return 1;
}

/* callback for 2 raster, 0 distance, CUSTOM */
static int
testRasterIterator6_callback(rt_iterator_arg arg, void *userarg, double *value, int *nodata)
{
	_callback_userargs _userarg = (_callback_userargs) userarg;

	/* check that we're getting what we expect from userarg */
	CU_ASSERT_EQUAL(arg->rasters, _userarg->rasters);
	CU_ASSERT_EQUAL(arg->rows, _userarg->rows);
	CU_ASSERT_EQUAL(arg->columns, _userarg->columns);

	/* 0,0 */
	if (
		arg->dst_pixel[0] == 0 &&
		arg->dst_pixel[1] == 0
	) {
		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][0][0], 16, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][0][0]);

		CU_ASSERT_TRUE(arg->nodata[1][0][0]);
	}
	/* 1,0 */
	else if (
		arg->dst_pixel[0] == 1 &&
		arg->dst_pixel[1] == 0
	) {
		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][0][0], 17, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][0][0]);

		CU_ASSERT_DOUBLE_EQUAL(arg->values[1][0][0], 111, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[1][0][0]);
	}
	/* 0,1 */
	else if (
		arg->dst_pixel[0] == 0 &&
		arg->dst_pixel[1] == 1
	) {
		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][0][0], 21, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][0][0]);

		CU_ASSERT_DOUBLE_EQUAL(arg->values[1][0][0], 115, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[1][0][0]);
	}
	/* 1,1 */
	else if (
		arg->dst_pixel[0] == 1 &&
		arg->dst_pixel[1] == 1
	) {
		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][0][0], 22, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][0][0]);

		CU_ASSERT_DOUBLE_EQUAL(arg->values[1][0][0], 116, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[1][0][0]);
	}

	return 1;
}

/* callback for 2 raster, 1 distance, CUSTOM */
static int
testRasterIterator7_callback(rt_iterator_arg arg, void *userarg, double *value, int *nodata)
{
	_callback_userargs _userarg = (_callback_userargs) userarg;

	/* check that we're getting what we expect from userarg */
	CU_ASSERT_EQUAL(arg->rasters, _userarg->rasters);
	CU_ASSERT_EQUAL(arg->rows, _userarg->rows);
	CU_ASSERT_EQUAL(arg->columns, _userarg->columns);

	/* 0,0 */
	if (
		arg->dst_pixel[0] == 0 &&
		arg->dst_pixel[1] == 0
	) {
		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][1][1], 16, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][1][1]);

		CU_ASSERT_TRUE(arg->nodata[1][1][1]);

		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][0][0], 10, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][0][0]);

		CU_ASSERT_TRUE(arg->nodata[1][0][0]);
	}
	/* 1,0 */
	else if (
		arg->dst_pixel[0] == 1 &&
		arg->dst_pixel[1] == 0
	) {
		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][1][1], 17, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][1][1]);

		CU_ASSERT_DOUBLE_EQUAL(arg->values[1][1][1], 111, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[1][1][1]);

		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][2][2], 23, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][2][2]);

		CU_ASSERT_DOUBLE_EQUAL(arg->values[1][2][2], 117, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[1][2][2]);
	}
	/* 0,1 */
	else if (
		arg->dst_pixel[0] == 0 &&
		arg->dst_pixel[1] == 1
	) {
		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][1][1], 21, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][1][1]);

		CU_ASSERT_DOUBLE_EQUAL(arg->values[1][1][1], 115, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[1][1][1]);

		CU_ASSERT_TRUE(arg->nodata[0][2][0]);

		CU_ASSERT_TRUE(arg->nodata[1][2][0]);
	}
	/* 1,1 */
	else if (
		arg->dst_pixel[0] == 1 &&
		arg->dst_pixel[1] == 1
	) {
		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][1][1], 22, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][1][1]);

		CU_ASSERT_DOUBLE_EQUAL(arg->values[1][1][1], 116, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[1][1][1]);

		CU_ASSERT_DOUBLE_EQUAL(arg->values[0][0][0], 16, DBL_EPSILON);
		CU_ASSERT_FALSE(arg->nodata[0][0][0]);

		CU_ASSERT_TRUE(arg->nodata[1][0][0]);
	}

	return 1;
}

static void test_raster_iterator(void) {
	rt_raster rast1;
	rt_raster rast2;
	rt_raster rast3;

	int num = 2;

	rt_raster rtn = NULL;
	rt_band band;
	int maxX = 5;
	int maxY = 5;
	rt_iterator itrset;
	_callback_userargs userargs;
	int x = 0;
	int y = 0;

	rast1 = rt_raster_new(maxX, maxY);
	CU_ASSERT(rast1 != NULL);

	rt_raster_set_offsets(rast1, 0, 0);
	rt_raster_set_scale(rast1, 1, -1);

	band = cu_add_band(rast1, PT_32BUI, 1, 6);
	CU_ASSERT(band != NULL);

	for (y = 0; y < maxY; y++) {
		for (x = 0; x < maxX; x++) {
			rt_band_set_pixel(band, x, y, x + (y * maxX), NULL);
		}
	}

	rast2 = rt_raster_new(maxX, maxY);
	CU_ASSERT(rast2 != NULL);

	rt_raster_set_offsets(rast2, 1, -1);
	rt_raster_set_scale(rast2, 1, -1);

	band = cu_add_band(rast2, PT_32BUI, 1, 110);
	CU_ASSERT(band != NULL);

	for (y = 0; y < maxY; y++) {
		for (x = 0; x < maxX; x++) {
			rt_band_set_pixel(band, x, y, (x + (y * maxX)) + 100, NULL);
		}
	}

	rast3 = rt_raster_new(2, 2);
	CU_ASSERT(rast3 != NULL);

	rt_raster_set_offsets(rast3, 1, -3);
	rt_raster_set_scale(rast3, 1, -1);

	/* allocate user args */
	userargs = rtalloc(sizeof(struct _callback_userargs_t));
	CU_ASSERT(userargs != NULL);

	/* allocate itrset */
	itrset = rtalloc(sizeof(struct rt_iterator_t) * num);
	CU_ASSERT(itrset != NULL);
	itrset[0].raster = rast1;
	itrset[0].nband = 0;
	itrset[0].nbnodata = 1;
	itrset[1].raster = rast2;
	itrset[1].nband = 0;
	itrset[1].nbnodata = 1;

	/* 1 raster, 0 distance, FIRST or SECOND or LAST or UNION or INTERSECTION */
	userargs->rasters = 1;
	userargs->rows = 1;
	userargs->columns = 1;

	CU_ASSERT_TRUE(rt_raster_iterator(itrset,
					  1,
					  ET_INTERSECTION,
					  NULL,
					  PT_32BUI,
					  1,
					  0,
					  0,
					  0,
					  NULL,
					  userargs,
					  testRasterIterator1_callback,
					  &rtn));
	CU_ASSERT_EQUAL(rt_raster_get_width(rtn), 5);
	CU_ASSERT_EQUAL(rt_raster_get_height(rtn), 5);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_offset(rtn), 0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_offset(rtn), 0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_scale(rtn), 1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_scale(rtn), -1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_skew(rtn), 0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_skew(rtn), 0, DBL_EPSILON);
	CU_ASSERT_EQUAL(rt_raster_get_srid(rtn), 0);

	if (rtn != NULL) cu_free_raster(rtn);
	rtn = NULL;

	/* 1 raster, 0 distance, FIRST or SECOND or LAST or UNION or INTERSECTION */
	userargs->rasters = 1;
	userargs->rows = 1;
	userargs->columns = 1;

	CU_ASSERT_TRUE(rt_raster_iterator(
	    itrset, 1, ET_UNION, NULL, PT_32BUI, 1, 0, 0, 0, NULL, userargs, testRasterIterator1_callback, &rtn));
	CU_ASSERT_EQUAL(rt_raster_get_width(rtn), 5);
	CU_ASSERT_EQUAL(rt_raster_get_height(rtn), 5);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_offset(rtn), 0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_offset(rtn), 0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_scale(rtn), 1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_scale(rtn), -1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_skew(rtn), 0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_skew(rtn), 0, DBL_EPSILON);
	CU_ASSERT_EQUAL(rt_raster_get_srid(rtn), 0);

	if (rtn != NULL) cu_free_raster(rtn);
	rtn = NULL;

	/* 2 raster, 0 distance, UNION */
	userargs->rasters = 2;
	userargs->rows = 1;
	userargs->columns = 1;

	CU_ASSERT_TRUE(rt_raster_iterator(
	    itrset, 2, ET_UNION, NULL, PT_32BUI, 1, 0, 0, 0, NULL, userargs, testRasterIterator2_callback, &rtn));
	CU_ASSERT_EQUAL(rt_raster_get_width(rtn), 6);
	CU_ASSERT_EQUAL(rt_raster_get_height(rtn), 6);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_offset(rtn), 0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_offset(rtn), 0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_scale(rtn), 1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_scale(rtn), -1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_skew(rtn), 0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_skew(rtn), 0, DBL_EPSILON);
	CU_ASSERT_EQUAL(rt_raster_get_srid(rtn), 0);

	if (rtn != NULL) cu_free_raster(rtn);
	rtn = NULL;

	/* 2 raster, 0 distance, INTERSECTION */
	CU_ASSERT_TRUE(rt_raster_iterator(itrset,
					  2,
					  ET_INTERSECTION,
					  NULL,
					  PT_32BUI,
					  1,
					  0,
					  0,
					  0,
					  NULL,
					  userargs,
					  testRasterIterator3_callback,
					  &rtn));
	CU_ASSERT_EQUAL(rt_raster_get_width(rtn), 4);
	CU_ASSERT_EQUAL(rt_raster_get_height(rtn), 4);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_offset(rtn), 1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_offset(rtn), -1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_scale(rtn), 1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_scale(rtn), -1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_skew(rtn), 0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_skew(rtn), 0, DBL_EPSILON);
	CU_ASSERT_EQUAL(rt_raster_get_srid(rtn), 0);

	if (rtn != NULL) cu_free_raster(rtn);
	rtn = NULL;

	/* 2 raster, 0 distance, FIRST */
	CU_ASSERT_TRUE(rt_raster_iterator(
	    itrset, 2, ET_FIRST, NULL, PT_32BUI, 1, 0, 0, 0, NULL, userargs, testRasterIterator4_callback, &rtn));
	CU_ASSERT_EQUAL(rt_raster_get_width(rtn), 5);
	CU_ASSERT_EQUAL(rt_raster_get_height(rtn), 5);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_offset(rtn), 0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_offset(rtn), 0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_scale(rtn), 1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_scale(rtn), -1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_skew(rtn), 0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_skew(rtn), 0, DBL_EPSILON);
	CU_ASSERT_EQUAL(rt_raster_get_srid(rtn), 0);

	if (rtn != NULL) cu_free_raster(rtn);
	rtn = NULL;

	/* 2 raster, 0 distance, LAST or SECOND */
	CU_ASSERT_TRUE(rt_raster_iterator(
	    itrset, 2, ET_LAST, NULL, PT_32BUI, 1, 0, 0, 0, NULL, userargs, testRasterIterator5_callback, &rtn));
	CU_ASSERT_EQUAL(rt_raster_get_width(rtn), 5);
	CU_ASSERT_EQUAL(rt_raster_get_height(rtn), 5);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_offset(rtn), 1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_offset(rtn), -1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_scale(rtn), 1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_scale(rtn), -1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_skew(rtn), 0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_skew(rtn), 0, DBL_EPSILON);
	CU_ASSERT_EQUAL(rt_raster_get_srid(rtn), 0);

	if (rtn != NULL) cu_free_raster(rtn);
	rtn = NULL;

	/* 2 raster, 0 distance, CUSTOM */
	CU_ASSERT_TRUE(rt_raster_iterator(
	    itrset, 2, ET_CUSTOM, rast3, PT_32BUI, 1, 0, 0, 0, NULL, userargs, testRasterIterator6_callback, &rtn));
	CU_ASSERT_EQUAL(rt_raster_get_width(rtn), 2);
	CU_ASSERT_EQUAL(rt_raster_get_height(rtn), 2);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_offset(rtn), 1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_offset(rtn), -3, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_scale(rtn), 1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_scale(rtn), -1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_skew(rtn), 0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_skew(rtn), 0, DBL_EPSILON);
	CU_ASSERT_EQUAL(rt_raster_get_srid(rtn), 0);

	if (rtn != NULL) cu_free_raster(rtn);
	rtn = NULL;

	/* 2 raster, 1 distance, CUSTOM */
	userargs->rasters = 2;
	userargs->rows = 3;
	userargs->columns = 3;

	CU_ASSERT_TRUE(rt_raster_iterator(
	    itrset, 2, ET_CUSTOM, rast3, PT_32BUI, 1, 0, 1, 1, NULL, userargs, testRasterIterator7_callback, &rtn));
	CU_ASSERT_EQUAL(rt_raster_get_width(rtn), 2);
	CU_ASSERT_EQUAL(rt_raster_get_height(rtn), 2);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_offset(rtn), 1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_offset(rtn), -3, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_scale(rtn), 1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_scale(rtn), -1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_skew(rtn), 0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_skew(rtn), 0, DBL_EPSILON);
	CU_ASSERT_EQUAL(rt_raster_get_srid(rtn), 0);

	if (rtn != NULL) cu_free_raster(rtn);
	rtn = NULL;

	rtdealloc(userargs);
	rtdealloc(itrset);

	cu_free_raster(rast1);
	cu_free_raster(rast2);
	cu_free_raster(rast3);

	if (rtn != NULL) cu_free_raster(rtn);
}

static void test_band_reclass(void) {
	rt_reclassexpr *exprset;

	rt_raster raster;
	rt_band band;
	uint16_t x;
	uint16_t y;
	double nodata;
	int cnt = 2;
	int i = 0;
	rt_band newband;
	double val;

	raster = rt_raster_new(100, 10);
	CU_ASSERT(raster != NULL); /* or we're out of virtual memory */
	band = cu_add_band(raster, PT_16BUI, 0, 0);
	CU_ASSERT(band != NULL);
	rt_band_set_nodata(band, 0, NULL);

	for (x = 0; x < 100; x++) {
		for (y = 0; y < 10; y++) {
			CU_ASSERT_TRUE(rt_band_set_pixel(band, x, y, x * y + (x + y), NULL));
		}
	}

	rt_band_get_nodata(band, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0, DBL_EPSILON);

	exprset = rtalloc(cnt * sizeof(rt_reclassexpr));
	CU_ASSERT(exprset != NULL);

	for (i = 0; i < cnt; i++) {
		exprset[i] = rtalloc(sizeof(struct rt_reclassexpr_t));
		CU_ASSERT(exprset[i] != NULL);

		if (i == 0) {
			/* nodata */
			exprset[i]->src.min = 0;
			exprset[i]->src.inc_min = 0;
			exprset[i]->src.exc_min = 0;

			exprset[i]->src.max = 0;
			exprset[i]->src.inc_max = 0;
			exprset[i]->src.exc_max = 0;

			exprset[i]->dst.min = 0;
			exprset[i]->dst.max = 0;
		}
		else {
			/* range */
			exprset[i]->src.min = 0;
			exprset[i]->src.inc_min = 0;
			exprset[i]->src.exc_min = 0;

			exprset[i]->src.max = 1000;
			exprset[i]->src.inc_max = 1;
			exprset[i]->src.exc_max = 0;

			exprset[i]->dst.min = 1;
			exprset[i]->dst.max = 255;
		}
	}

	newband = rt_band_reclass(band, PT_8BUI, 0, 0, exprset, cnt);
	CU_ASSERT(newband != NULL);

	CU_ASSERT_TRUE(rt_band_get_pixel(newband, 0, 0, &val, NULL));
	CU_ASSERT_DOUBLE_EQUAL(val, 0, DBL_EPSILON);

	CU_ASSERT_TRUE(rt_band_get_pixel(newband, 49, 5, &val, NULL));
	CU_ASSERT_DOUBLE_EQUAL(val, 77, DBL_EPSILON);

	CU_ASSERT_TRUE(rt_band_get_pixel(newband, 99, 9, &val, NULL));
	CU_ASSERT_DOUBLE_EQUAL(val, 255, DBL_EPSILON);

	for (i = cnt - 1; i >= 0; i--) rtdealloc(exprset[i]);
	rtdealloc(exprset);
	cu_free_raster(raster);

	rt_band_destroy(newband);
}

static void test_raster_colormap(void) {
	rt_raster raster;
	rt_raster rtn;
	rt_band band;
	int x;
	int y;
	rt_colormap colormap = NULL;
	double value;
	bool nodata;

	raster = rt_raster_new(9, 9);
	CU_ASSERT(raster != NULL); /* or we're out of virtual memory */
	band = cu_add_band(raster, PT_8BUI, 0, 0);
	CU_ASSERT(band != NULL);
	rt_band_set_nodata(band, 0, NULL);

	for (y = 0; y < 9; y++) {
		for (x = 0; x < 9; x++) {
			rt_band_set_pixel(band, x, y, x, NULL);
		}
	}

	colormap = (rt_colormap) rtalloc(sizeof(struct rt_colormap_t));
	CU_ASSERT(colormap != NULL);
	colormap->nentry = 3;
	colormap->entry = (rt_colormap_entry) rtalloc(sizeof(struct rt_colormap_entry_t) * colormap->nentry);
	CU_ASSERT(colormap->entry != NULL);

	colormap->entry[0].isnodata = false;
	colormap->entry[0].value = 8;
	colormap->entry[0].color[0] = 255;
	colormap->entry[0].color[1] = 255;
	colormap->entry[0].color[2] = 255;
	colormap->entry[0].color[3] = 255;

	colormap->entry[1].isnodata = false;
	colormap->entry[1].value = 3;
	colormap->entry[1].color[0] = 127;
	colormap->entry[1].color[1] = 127;
	colormap->entry[1].color[2] = 127;
	colormap->entry[1].color[3] = 255;

	colormap->entry[2].isnodata = false;
	colormap->entry[2].value = 0;
	colormap->entry[2].color[0] = 0;
	colormap->entry[2].color[1] = 0;
	colormap->entry[2].color[2] = 0;
	colormap->entry[2].color[3] = 255;

	/* 2 colors, 3 entries, INTERPOLATE */
	colormap->ncolor = 2;
	colormap->method = CM_INTERPOLATE;

	rtn = rt_raster_colormap(
		raster, 0,
		colormap
	);
	CU_ASSERT(rtn != NULL);
	CU_ASSERT_EQUAL(rt_raster_get_num_bands(rtn), colormap->ncolor);

	band = rt_raster_get_band(rtn, 0);
	CU_ASSERT(band != NULL);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 0, 0, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 0, DBL_EPSILON);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 3, 0, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 127, DBL_EPSILON);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 8, 0, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 255, DBL_EPSILON);

	cu_free_raster(rtn);

	/* 4 colors, 3 entries, INTERPOLATE */
	colormap->ncolor = 4;

	rtn = rt_raster_colormap(
		raster, 0,
		colormap
	);
	CU_ASSERT(rtn != NULL);
	CU_ASSERT_EQUAL(rt_raster_get_num_bands(rtn), colormap->ncolor);
	cu_free_raster(rtn);

	/* 4 colors, 3 entries, EXACT */
	colormap->method = CM_EXACT;

	rtn = rt_raster_colormap(
		raster, 0,
		colormap
	);
	CU_ASSERT(rtn != NULL);
	CU_ASSERT_EQUAL(rt_raster_get_num_bands(rtn), colormap->ncolor);

	band = rt_raster_get_band(rtn, 0);
	CU_ASSERT(band != NULL);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 0, 0, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 0, DBL_EPSILON);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 3, 0, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 127, DBL_EPSILON);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 8, 0, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 255, DBL_EPSILON);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 1, 0, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 0, DBL_EPSILON);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 7, 0, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 0, DBL_EPSILON);

	cu_free_raster(rtn);

	/* 4 colors, 3 entries, NEAREST */
	colormap->method = CM_NEAREST;

	rtn = rt_raster_colormap(
		raster, 0,
		colormap
	);
	CU_ASSERT(rtn != NULL);
	CU_ASSERT_EQUAL(rt_raster_get_num_bands(rtn), colormap->ncolor);

	band = rt_raster_get_band(rtn, 0);
	CU_ASSERT(band != NULL);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 0, 0, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 0, DBL_EPSILON);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 3, 0, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 127, DBL_EPSILON);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 8, 0, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 255, DBL_EPSILON);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 1, 0, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 0, DBL_EPSILON);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 2, 0, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 127, DBL_EPSILON);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 4, 0, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 127, DBL_EPSILON);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 7, 0, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 255, DBL_EPSILON);

	cu_free_raster(rtn);

	/* 4 colors, 2 entries, NEAREST */
	colormap->nentry = 2;
	colormap->method = CM_NEAREST;

	rtn = rt_raster_colormap(
		raster, 0,
		colormap
	);
	CU_ASSERT(rtn != NULL);
	CU_ASSERT_EQUAL(rt_raster_get_num_bands(rtn), colormap->ncolor);

	band = rt_raster_get_band(rtn, 0);
	CU_ASSERT(band != NULL);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 0, 0, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 127, DBL_EPSILON);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 3, 0, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 127, DBL_EPSILON);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 8, 0, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 255, DBL_EPSILON);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 1, 0, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 127, DBL_EPSILON);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 2, 0, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 127, DBL_EPSILON);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 4, 0, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 127, DBL_EPSILON);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 7, 0, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 255, DBL_EPSILON);

	cu_free_raster(rtn);

	rtdealloc(colormap->entry);
	rtdealloc(colormap);

	cu_free_raster(raster);

	/* new set of tests */
	raster = rt_raster_new(10, 10);
	CU_ASSERT(raster != NULL); /* or we're out of virtual memory */
	band = cu_add_band(raster, PT_8BUI, 0, 0);
	CU_ASSERT(band != NULL);
	rt_band_set_nodata(band, 0, NULL);

	for (y = 0; y < 10; y++) {
		for (x = 0; x < 10; x++) {
			rt_band_set_pixel(band, x, y, (x * y) + x, NULL);
		}
	}

	colormap = (rt_colormap) rtalloc(sizeof(struct rt_colormap_t));
	CU_ASSERT(colormap != NULL);
	colormap->nentry = 10;
	colormap->entry = (rt_colormap_entry) rtalloc(sizeof(struct rt_colormap_entry_t) * colormap->nentry);
	CU_ASSERT(colormap->entry != NULL);

	colormap->entry[0].isnodata = false;
	colormap->entry[0].value = 90;
	colormap->entry[0].color[0] = 255;
	colormap->entry[0].color[1] = 255;
	colormap->entry[0].color[2] = 255;
	colormap->entry[0].color[3] = 255;

	colormap->entry[1].isnodata = false;
	colormap->entry[1].value = 80;
	colormap->entry[1].color[0] = 255;
	colormap->entry[1].color[1] = 227;
	colormap->entry[1].color[2] = 227;
	colormap->entry[1].color[3] = 255;

	colormap->entry[2].isnodata = false;
	colormap->entry[2].value = 70;
	colormap->entry[2].color[0] = 255;
	colormap->entry[2].color[1] = 198;
	colormap->entry[2].color[2] = 198;
	colormap->entry[2].color[3] = 255;

	colormap->entry[3].isnodata = false;
	colormap->entry[3].value = 60;
	colormap->entry[3].color[0] = 255;
	colormap->entry[3].color[1] = 170;
	colormap->entry[3].color[2] = 170;
	colormap->entry[3].color[3] = 255;

	colormap->entry[4].isnodata = false;
	colormap->entry[4].value = 50;
	colormap->entry[4].color[0] = 255;
	colormap->entry[4].color[1] = 142;
	colormap->entry[4].color[2] = 142;
	colormap->entry[4].color[3] = 255;

	colormap->entry[5].isnodata = false;
	colormap->entry[5].value = 40;
	colormap->entry[5].color[0] = 255;
	colormap->entry[5].color[1] = 113;
	colormap->entry[5].color[2] = 113;
	colormap->entry[5].color[3] = 255;

	colormap->entry[6].isnodata = false;
	colormap->entry[6].value = 30;
	colormap->entry[6].color[0] = 255;
	colormap->entry[6].color[1] = 85;
	colormap->entry[6].color[2] = 85;
	colormap->entry[6].color[3] = 255;

	colormap->entry[7].isnodata = false;
	colormap->entry[7].value = 20;
	colormap->entry[7].color[0] = 255;
	colormap->entry[7].color[1] = 57;
	colormap->entry[7].color[2] = 57;
	colormap->entry[7].color[3] = 255;

	colormap->entry[8].isnodata = false;
	colormap->entry[8].value = 10;
	colormap->entry[8].color[0] = 255;
	colormap->entry[8].color[1] = 28;
	colormap->entry[8].color[2] = 28;
	colormap->entry[8].color[3] = 255;

	colormap->entry[9].isnodata = false;
	colormap->entry[9].value = 0;
	colormap->entry[9].color[0] = 255;
	colormap->entry[9].color[1] = 0;
	colormap->entry[9].color[2] = 0;
	colormap->entry[9].color[3] = 255;

	/* 2 colors, 3 entries, INTERPOLATE */
	colormap->ncolor = 4;
	colormap->method = CM_INTERPOLATE;

	rtn = rt_raster_colormap(
		raster, 0,
		colormap
	);
	CU_ASSERT(rtn != NULL);
	CU_ASSERT_EQUAL(rt_raster_get_num_bands(rtn), colormap->ncolor);

	band = rt_raster_get_band(rtn, 2);
	CU_ASSERT(band != NULL);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 0, 0, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 0, DBL_EPSILON);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 5, 0, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 14, DBL_EPSILON);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 6, 0, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 17, DBL_EPSILON);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 9, 0, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 25, DBL_EPSILON);

	CU_ASSERT_TRUE(rt_band_get_pixel(band, 2, 4, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 28, DBL_EPSILON);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 3, 4, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 43, DBL_EPSILON);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 4, 4, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 57, DBL_EPSILON);

	CU_ASSERT_TRUE(rt_band_get_pixel(band, 6, 9, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 170, DBL_EPSILON);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 7, 9, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 198, DBL_EPSILON);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 8, 9, &value, &nodata));
	CU_ASSERT_DOUBLE_EQUAL(value, 227, DBL_EPSILON);

	cu_free_raster(rtn);

	rtdealloc(colormap->entry);
	rtdealloc(colormap);

	cu_free_raster(raster);
}

struct dynamic_nodata_case_ctx {
	uint16_t width;
	const double *outputs;
	const int *nodata_modes;
};

static int
dynamic_nodata_test_callback(rt_iterator_arg arg, void *userarg, double *value, int *nodata)
{
	const struct dynamic_nodata_case_ctx *ctx = userarg;
	size_t idx = (size_t)arg->dst_pixel[1] * ctx->width + (size_t)arg->dst_pixel[0];
	double out = ctx->outputs[idx];

	if (ctx->nodata_modes && ctx->nodata_modes[idx])
		*nodata = ctx->nodata_modes[idx];
	else if (isnan(out))
		*nodata = RT_ITERATOR_ENABLE_NODATA;
	else
		*value = out;

	return 1;
}

static void
test_iterator_dynamic_nodata_collision_free(void)
{
	static const double out_16bui[] = {0.0, NAN};
	static const double out_16bf[] = {-(double)POSTGIS_RT_16F_MAX, NAN};
	static const double out_32bf[] = {-(double)FLT_MAX, 2.0 - FLT_EPSILON, NAN};
	static const double out_64bf[] = {-DBL_MAX, 1.0 + FLT_EPSILON / 2, NAN};
	static const double out_1bb_ok[] = {0.0, NAN};
	static const double out_1bb_full[] = {0.0, 1.0, NAN};
	static const double out_all_nodata[] = {NAN, NAN, NAN, NAN};
	static const double out_multibyte[] = {
	    0.0,
	    NAN,
	    2.0,
	    3.0,
	    4.0,
	    5.0,
	    6.0,
	    7.0,
	    8.0,
	    NAN,
	    10.0,
	    11.0,
	    12.0,
	    NAN,
	    14.0,
	};
	static const double out_mix[] = {1.0, 2.0};
	static const int modes_static_then_dynamic[] = {1, RT_ITERATOR_ENABLE_NODATA};
	static const int modes_dynamic_then_static[] = {RT_ITERATOR_ENABLE_NODATA, 1};
	const struct {
		rt_pixtype pixtype;
		uint16_t width;
		uint16_t height;
		const double *outputs;
		const int *nodata_modes;
		bool expected_success;
		int check_nodataval;
		double expected_nodataval;
		int expected_isnodata_band;
	} cases[] = {
	    {PT_16BUI, 2, 1, out_16bui, NULL, true, 1, 1.0, 0},
	    {PT_16BF, 2, 1, out_16bf, NULL, true, 0, 0.0, 0},
	    {PT_32BF, 3, 1, out_32bf, NULL, true, 1, 2.0 + 2 * FLT_EPSILON, 0},
	    {PT_64BF, 3, 1, out_64bf, NULL, true, 1, 2.0, 0},
	    {PT_1BB, 2, 1, out_1bb_ok, NULL, true, 1, 1.0, 0},
	    {PT_1BB, 3, 1, out_1bb_full, NULL, false, 0, 0.0, 0},
	    {PT_16BUI, 2, 2, out_all_nodata, NULL, true, 1, 0.0, 1},
	    {PT_16BUI, 5, 3, out_multibyte, NULL, true, 1, 1.0, 0},
	    {PT_16BUI, 2, 1, out_mix, modes_static_then_dynamic, false, 0, 0.0, 0},
	    {PT_16BUI, 2, 1, out_mix, modes_dynamic_then_static, false, 0, 0.0, 0},
	};

	for (size_t idx = 0; idx < sizeof(cases) / sizeof(cases[0]); idx++)
	{
		rt_raster raster = rt_raster_new(cases[idx].width, cases[idx].height);
		rt_band band = cu_add_band(raster, cases[idx].pixtype, 0, 0);
		struct rt_iterator_t iterator = {.raster = raster, .nband = 0, .nbnodata = 1};
		struct dynamic_nodata_case_ctx ctx = {
		    .width = cases[idx].width,
		    .outputs = cases[idx].outputs,
		    .nodata_modes = cases[idx].nodata_modes,
		};
		rt_raster result = NULL;
		double nodataval = 0;

		CU_ASSERT_PTR_NOT_NULL_FATAL(band);
		CU_ASSERT_EQUAL(rt_raster_iterator(&iterator,
						   1,
						   ET_FIRST,
						   NULL,
						   cases[idx].pixtype,
						   0,
						   0,
						   0,
						   0,
						   NULL,
						   &ctx,
						   dynamic_nodata_test_callback,
						   &result),
				cases[idx].expected_success);

		if (!cases[idx].expected_success)
		{
			CU_ASSERT_PTR_NULL(result);
			cu_free_raster(raster);
			continue;
		}

		CU_ASSERT_PTR_NOT_NULL_FATAL(result);
		band = rt_raster_get_band(result, 0);
		CU_ASSERT_EQUAL(rt_band_get_hasnodata_flag(band), 1);
		CU_ASSERT_EQUAL(rt_band_get_isnodata_flag(band), cases[idx].expected_isnodata_band);
		if (cases[idx].check_nodataval)
		{
			CU_ASSERT_TRUE(rt_band_get_nodata(band, &nodataval));
			CU_ASSERT_DOUBLE_EQUAL(nodataval, cases[idx].expected_nodataval, DBL_EPSILON);
		}
		for (uint16_t y = 0; y < cases[idx].height; y++)
		{
			for (uint16_t x = 0; x < cases[idx].width; x++)
			{
				double val = 0;
				bool isnodata = false;
				double expected = cases[idx].outputs[(size_t)y * cases[idx].width + x];

				CU_ASSERT_TRUE(rt_band_get_pixel(band, x, y, &val, &isnodata));
				if (isnan(expected))
				{
					CU_ASSERT_EQUAL(isnodata, 1);
				}
				else
				{
					CU_ASSERT_EQUAL(isnodata, 0);
					CU_ASSERT_DOUBLE_EQUAL(
					    val, expected, cases[idx].pixtype == PT_32BF ? FLT_EPSILON : DBL_EPSILON);
				}
			}
		}
		cu_free_raster(result);
		cu_free_raster(raster);
	}
}

static uint32_t convolve_interrupt_calls;

static void
convolve_request_interrupt(void)
{
	if (++convolve_interrupt_calls >= 2)
		lwgeom_request_interrupt();
}

static void
test_band_convolve(void)
{
	rt_raster src_rast = rt_raster_new(4, 3), dst_rast = rt_raster_new(4, 3), ref_rast = rt_raster_new(4, 3);
	rt_band src = cu_add_band(src_rast, PT_32BF, 1, -9999.0);
	rt_band dst = cu_add_band(dst_rast, PT_64BF, 1, -9999.0);
	rt_band ref = cu_add_band(ref_rast, PT_64BF, 1, -9999.0);
	const double vals[12] = {1, 2, -9999, 4, 5, 6, 7, 8, 9, 10, 11, 12};
	const double k3x3[9] = {0, 1, 99, 2, 3, 0, -1, 0, 2};
	const bool knull[9] = {false, false, true, false, false, false, false, true, false};
	double k[3], k2d[9], wsum = 0.0;

	for (uint16_t y = 0; y < 3; y++)
		for (uint16_t x = 0; x < 4; x++)
			CU_ASSERT_TRUE(rt_band_set_pixel(src, x, y, vals[y * 4 + x], NULL));

	/* 2D unnormalized convolution with NULL kernel cells */
	CU_ASSERT_TRUE(rt_band_convolve(src, dst, k3x3, NULL, knull, 3, 3, false, false));
	for (uint16_t y = 0; y < 3; y++)
		for (uint16_t x = 0; x < 4; x++)
		{
			double expected = 0.0, got = 0.0;
			bool isn = false;

			for (int ky = 0; ky < 3; ky++)
				for (int kx = 0; kx < 3; kx++)
				{
					int sx = (int)x + kx - 1, sy = (int)y + ky - 1;
					size_t ki = (size_t)ky * 3 + (size_t)kx;

					if (!knull[ki] && sx >= 0 && sx < 4 && sy >= 0 && sy < 3 &&
					    vals[sy * 4 + sx] != -9999.0)
						expected += vals[sy * 4 + sx] * k3x3[ki];
				}
			CU_ASSERT_TRUE(rt_band_get_pixel(dst, x, y, &got, &isn));
			CU_ASSERT_FALSE(isn);
			CU_ASSERT_DOUBLE_EQUAL(got, expected, 1e-12);
		}

	/* Separable normalized Gaussian matches 2D normalized reference */
	for (int d = 0; d < 3; d++)
		wsum += (k[d] = exp(-(double)((d - 1) * (d - 1)) / 2.0));
	for (int d = 0; d < 3; d++)
		k[d] /= wsum;
	for (int y = 0; y < 3; y++)
		for (int x = 0; x < 3; x++)
			k2d[y * 3 + x] = k[y] * k[x];

	CU_ASSERT_TRUE(rt_band_convolve(src, dst, k, k, NULL, 3, 3, true, true));
	CU_ASSERT_TRUE(rt_band_convolve(src, ref, k2d, NULL, NULL, 3, 3, false, true));
	for (uint16_t y = 0; y < 3; y++)
		for (uint16_t x = 0; x < 4; x++)
		{
			double a = 0.0, b = 0.0;
			bool na = false, nb = false;
			CU_ASSERT_TRUE(rt_band_get_pixel(dst, x, y, &a, &na));
			CU_ASSERT_TRUE(rt_band_get_pixel(ref, x, y, &b, &nb));
			CU_ASSERT_FALSE(na);
			CU_ASSERT_FALSE(nb);
			CU_ASSERT_DOUBLE_EQUAL(a, b, 1e-12);
		}

	/* All-NODATA: normalized keeps NODATA, unnormalized writes 0; constant 255 never overshoots */
	rt_band_init_value(src, -9999.0);
	rt_band_set_isnodata_flag(src, 1);
	CU_ASSERT_TRUE(rt_band_convolve(src, dst, k, k, NULL, 3, 3, true, true));
	CU_ASSERT_EQUAL(rt_band_get_isnodata_flag(dst), 1);
	CU_ASSERT_TRUE(rt_band_convolve(src, dst, k2d, NULL, NULL, 3, 3, false, false));
	CU_ASSERT_EQUAL(rt_band_get_isnodata_flag(dst), 0);
	{
		double v = -1.0;
		bool isn = true;
		CU_ASSERT_TRUE(rt_band_get_pixel(dst, 0, 0, &v, &isn));
		CU_ASSERT_FALSE(isn);
		CU_ASSERT_DOUBLE_EQUAL(v, 0.0, DBL_EPSILON);
	}
	rt_band_init_value(src, 255.0);
	rt_band_set_isnodata_flag(src, 0);
	CU_ASSERT_TRUE(rt_band_convolve(src, dst, k, k, NULL, 3, 3, true, true));
	for (uint16_t y = 0; y < 3; y++)
		for (uint16_t x = 0; x < 4; x++)
		{
			double v = 0.0;
			bool isn = true;
			CU_ASSERT_TRUE(rt_band_get_pixel(dst, x, y, &v, &isn));
			CU_ASSERT_TRUE(v <= 255.0);
			CU_ASSERT_DOUBLE_EQUAL(v, 255.0, DBL_EPSILON);
		}

	/* Missing normalized windows fail without dst NODATA; NaN follows dst NODATA sentinel */
	{
		rt_raster nd_rast = rt_raster_new(4, 3);
		rt_band nd_dst = cu_add_band(nd_rast, PT_64BF, 0, 0.0);
		double v = 0.0;
		bool isn = true;

		rt_band_init_value(src, -9999.0);
		rt_band_set_isnodata_flag(src, 1);
		CU_ASSERT_FALSE(rt_band_convolve(src, nd_dst, k, k, NULL, 3, 3, true, true));

		rt_band_set_isnodata_flag(src, 0);
		rt_band_set_pixel(src, 0, 0, NAN, NULL);
		CU_ASSERT_TRUE(rt_band_convolve(src, dst, k, k, NULL, 3, 3, true, true));
		CU_ASSERT_TRUE(rt_band_get_pixel(dst, 0, 0, &v, &isn));
		CU_ASSERT_FALSE(isn);
		CU_ASSERT_TRUE(isnan(v));

		cu_free_raster(nd_rast);
	}

	/* 1x1 -0.0 emits +0.0 bits even under -fno-signed-zeros; constant DBL_MAX stays finite */
	{
		rt_raster z_rast = rt_raster_new(1, 1), zo_rast = rt_raster_new(1, 1);
		rt_raster m_rast = rt_raster_new(3, 1), mo_rast = rt_raster_new(3, 1);
		rt_band z_src = cu_add_band(z_rast, PT_64BF, 1, NAN), z_dst = cu_add_band(zo_rast, PT_64BF, 1, NAN);
		rt_band m_src = cu_add_band(m_rast, PT_64BF, 1, NAN), m_dst = cu_add_band(mo_rast, PT_64BF, 1, NAN);
		double k1 = 1.0, v = 0.0;
		uint64_t bits = 1;
		bool isn = true;

		rt_band_set_pixel(z_src, 0, 0, -0.0, NULL);
		CU_ASSERT_TRUE(rt_band_convolve(z_src, z_dst, &k1, &k1, NULL, 1, 1, true, true));
		CU_ASSERT_TRUE(rt_band_get_pixel(z_dst, 0, 0, &v, &isn));
		CU_ASSERT_FALSE(isn);
		memcpy(&bits, &v, sizeof(bits));
		CU_ASSERT_EQUAL(bits, 0);

		rt_band_init_value(m_src, DBL_MAX);
		CU_ASSERT_TRUE(rt_band_convolve(m_src, m_dst, k, &k1, NULL, 3, 1, true, true));
		CU_ASSERT_TRUE(rt_band_get_pixel(m_dst, 1, 0, &v, &isn));
		CU_ASSERT_FALSE(isn);
		CU_ASSERT_DOUBLE_EQUAL(v, DBL_MAX, 0.0);

		cu_free_raster(z_rast);
		cu_free_raster(zo_rast);
		cu_free_raster(m_rast);
		cu_free_raster(mo_rast);
	}

	cu_free_raster(src_rast);
	cu_free_raster(dst_rast);
	cu_free_raster(ref_rast);
}

static void
test_band_convolve_interrupt(void)
{
	rt_raster src_rast = rt_raster_new(256, 256), dst_rast = rt_raster_new(256, 256);
	rt_band src = cu_add_band(src_rast, PT_32BF, 0, 0.0), dst = cu_add_band(dst_rast, PT_64BF, 1, NAN);
	const double k3[3] = {0.25, 0.5, 0.25};
	const double k3x3[9] = {1, 1, 1, 1, 1, 1, 1, 1, 1};
	lwinterrupt_callback *prev;

	rt_band_init_value(src, 1.0);
	convolve_interrupt_calls = 0;
	prev = lwgeom_register_interrupt_callback(convolve_request_interrupt);
	CU_ASSERT_FALSE(rt_band_convolve(src, dst, k3, k3, NULL, 3, 3, true, true));
	lwgeom_register_interrupt_callback(prev);
	lwgeom_cancel_interrupt();
	CU_ASSERT_TRUE(convolve_interrupt_calls >= 2);

	convolve_interrupt_calls = 0;
	prev = lwgeom_register_interrupt_callback(convolve_request_interrupt);
	CU_ASSERT_FALSE(rt_band_convolve(src, dst, k3x3, NULL, NULL, 3, 3, false, false));
	lwgeom_register_interrupt_callback(prev);
	lwgeom_cancel_interrupt();
	CU_ASSERT_TRUE(convolve_interrupt_calls >= 2);

	cu_free_raster(src_rast);
	cu_free_raster(dst_rast);
}

static void
test_band_find_unused_nodata(void)
{
	rt_raster rast = rt_raster_new(16, 1);
	rt_band band = cu_add_band(rast, PT_64BF, 0, 0);
	rt_raster full_rast = rt_raster_new(2, 1);
	rt_band full_band = cu_add_band(full_rast, PT_1BB, 0, 0);
	const double values[16] = {
	    -DBL_MAX, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.0, 11.0, 12.0, 0.99999998, NAN, INFINITY};
	double marker = 0.0;

	CU_ASSERT_PTR_NOT_NULL_FATAL(band);
	CU_ASSERT_PTR_NOT_NULL_FATAL(full_band);
	for (uint16_t x = 0; x < 16; x++)
		CU_ASSERT_TRUE(rt_band_set_pixel(band, x, 0, values[x], NULL));

	CU_ASSERT_TRUE(rt_band_find_unused_nodata(band, &marker));
	CU_ASSERT_DOUBLE_EQUAL(marker, 13.0, 0.0);
	for (uint16_t x = 0; x < 16; x++)
		CU_ASSERT_FALSE(FLT_EQ(marker, values[x]));

	lwgeom_request_interrupt();
	CU_ASSERT_FALSE(rt_band_find_unused_nodata(band, &marker));
	lwgeom_cancel_interrupt();

	CU_ASSERT_TRUE(rt_band_set_pixel(full_band, 0, 0, 0.0, NULL));
	CU_ASSERT_TRUE(rt_band_set_pixel(full_band, 1, 0, 1.0, NULL));
	CU_ASSERT_FALSE(rt_band_find_unused_nodata(full_band, &marker));
	CU_ASSERT_FALSE(rt_band_find_unused_nodata(NULL, &marker));

	cu_free_raster(rast);
	cu_free_raster(full_rast);
}

static void
test_band_convolve_uniform(void)
{
	rt_raster src_rast = rt_raster_new(32768, 1), dst_rast = rt_raster_new(32768, 1);
	rt_band src = cu_add_band(src_rast, PT_64BF, 1, NAN), dst = cu_add_band(dst_rast, PT_64BF, 1, NAN);
	double *k = rtalloc(65535 * sizeof(double)), v = 0.0;
	bool isn = true;

	for (uint32_t i = 0; i < 65535; i++)
		k[i] = 1.0 / 65535.0;
	rt_band_init_value(src, 4.0);
	rt_band_set_pixel(src, 0, 0, 0.0, NULL);
	rt_band_set_pixel(src, 32767, 0, NAN, NULL);
	CU_ASSERT_TRUE(rt_band_convolve(src, dst, k, k, NULL, 65535, 65535, true, true));
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 100, 0, &v, &isn));
	CU_ASSERT_FALSE(isn);
	CU_ASSERT_DOUBLE_EQUAL(v, (32766.0 * 4.0) / 32767.0, 1e-12);
	rtdealloc(k);
	cu_free_raster(src_rast);
	cu_free_raster(dst_rast);
}

static void
test_band_convolve_centered(void)
{
	static const double umm[9] = {1, 1, 1, 1, 0, 1, 1, 1, 1};
	rt_raster src_rast = rt_raster_new(3, 3), dst_rast = rt_raster_new(3, 3);
	rt_band src = cu_add_band(src_rast, PT_64BF, 1, -9999.0);
	rt_band dst = cu_add_band(dst_rast, PT_64BF, 0, -9999.0);
	rt_raster full_src_r = rt_raster_new(5, 1), full_dst_r = rt_raster_new(5, 1);
	rt_band full_src = cu_add_band(full_src_r, PT_4BUI, 1, 15.0);
	rt_band full_dst = cu_add_band(full_dst_r, PT_2BUI, 0, 0.0);
	bool overflowed = false, exhausted = false, isn = false;
	double v = 0.0;

	/* Impulse at center with one NODATA neighbor (substituted by center). */
	rt_band_init_value(src, 1.0);
	rt_band_set_pixel(src, 1, 1, 5.0, NULL);
	rt_band_set_pixel(src, 0, 0, -9999.0, NULL);
	CU_ASSERT_TRUE(rt_band_convolve_centered(src, dst, umm, 3, 3, -1.0 / 9.0, true, &overflowed, &exhausted));
	CU_ASSERT_FALSE(overflowed);
	CU_ASSERT_FALSE(exhausted);
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 0, 0, &v, &isn) && isn);
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 1, 1, &v, &isn) && !isn);
	CU_ASSERT_DOUBLE_EQUAL(v, 5.0 + (-1.0 / 9.0) * 7.0 * (1.0 - 5.0), 1e-12);

	/* Large finite values: zero overflow on flat & high-contrast regions. */
	rt_band_init_value(src, 1e308);
	CU_ASSERT_TRUE(rt_band_convolve_centered(src, dst, umm, 3, 3, -1.0 / 9.0, true, &overflowed, &exhausted));
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 1, 1, &v, &isn) && !isn);
	CU_ASSERT_DOUBLE_EQUAL(v, 1e308, 1e294);

	/* True arithmetic overflow reports overflowed=true cleanly. */
	rt_band_set_pixel(src, 0, 0, -1e308, NULL);
	CU_ASSERT_FALSE(rt_band_convolve_centered(src, dst, umm, 3, 3, -1e10, true, &overflowed, &exhausted));
	CU_ASSERT_TRUE(overflowed);

	/* Exhausted unsigned NODATA domain sets exhausted=true. */
	rt_band_set_pixel(full_src, 0, 0, 0.0, NULL);
	rt_band_set_pixel(full_src, 1, 0, 1.0, NULL);
	rt_band_set_pixel(full_src, 2, 0, 2.0, NULL);
	rt_band_set_pixel(full_src, 3, 0, 3.0, NULL);
	rt_band_set_pixel(full_src, 4, 0, 15.0, NULL);
	CU_ASSERT_FALSE(rt_band_convolve_centered(full_src, full_dst, umm, 3, 3, 0.0, true, &overflowed, &exhausted));
	CU_ASSERT_TRUE(exhausted);

	/* All-NODATA band sets destination NODATA cleanly even when dst had hasnodata=0. */
	rt_band_set_isnodata_flag(src, 1);
	CU_ASSERT_TRUE(rt_band_convolve_centered(src, dst, umm, 3, 3, -1.0 / 9.0, true, &overflowed, &exhausted));
	CU_ASSERT_TRUE(rt_band_get_isnodata_flag(dst));

	cu_free_raster(src_rast);
	cu_free_raster(dst_rast);
	cu_free_raster(full_src_r);
	cu_free_raster(full_dst_r);
}

static void
test_band_edge_detect(void)
{
	rt_raster src_rast = rt_raster_new(5, 5), dst_rast = rt_raster_new(5, 5);
	rt_band src = cu_add_band(src_rast, PT_64BF, 1, -9999.0);
	rt_band dst_sobel = cu_add_band(dst_rast, PT_64BF, 0, 0.0);
	rt_band dst_canny = cu_add_band(dst_rast, PT_8BUI, 0, 0.0);
	rt_raster bb_rast = rt_raster_new(5, 5);
	rt_band dst_1bb = cu_add_band(bb_rast, PT_1BB, 0, 0.0);
	bool overflowed = false, nodata_1bb = false, isn = false;
	double v = 0.0;

	/* Vertical step 1..3: middle column has horizontal Sobel magnitude 8. */
	for (uint16_t y = 0; y < 5; y++)
	{
		for (uint16_t x = 0; x < 5; x++)
			rt_band_set_pixel(src, x, y, x < 2 ? 1.0 : 3.0, NULL);
	}
	CU_ASSERT_TRUE(rt_band_edge_detect(src, dst_sobel, false, 10.0, 20.0, &overflowed, &nodata_1bb));
	CU_ASSERT_TRUE(rt_band_get_pixel(dst_sobel, 2, 2, &v, &isn) && !isn);
	CU_ASSERT_DOUBLE_EQUAL(v, 8.0, 1e-12);
	CU_ASSERT_TRUE(rt_band_edge_detect(src, dst_canny, true, 1.0, 3.0, &overflowed, &nodata_1bb));
	CU_ASSERT_TRUE(rt_band_get_pixel(dst_canny, 1, 2, &v, &isn) && !isn && v == 1.0);
	CU_ASSERT_TRUE(rt_band_get_pixel(dst_canny, 3, 2, &v, &isn) && !isn && v == 0.0);

	/* NODATA center returns NODATA, and PT_1BB rejects NODATA input cleanly. */
	rt_band_set_pixel(src, 0, 0, -9999.0, NULL);
	CU_ASSERT_TRUE(rt_band_edge_detect(src, dst_sobel, false, 10.0, 20.0, &overflowed, &nodata_1bb));
	CU_ASSERT_TRUE(rt_band_get_pixel(dst_sobel, 0, 0, &v, &isn) && isn);
	CU_ASSERT_FALSE(rt_band_edge_detect(src, dst_1bb, true, 10.0, 20.0, &overflowed, &nodata_1bb));
	CU_ASSERT_TRUE(nodata_1bb);

	/* Overflow detection on true >DBL_MAX gradient. */
	rt_band_init_value(src, 0.0);
	for (uint16_t y = 0; y < 5; y++)
		rt_band_set_pixel(src, 2, y, 1e308, NULL);
	CU_ASSERT_FALSE(rt_band_edge_detect(src, dst_sobel, false, 10.0, 20.0, &overflowed, &nodata_1bb));
	CU_ASSERT_TRUE(overflowed);

	cu_free_raster(src_rast);
	cu_free_raster(dst_rast);
	cu_free_raster(bb_rast);
}

static void
test_band_elevation(void)
{
	rt_raster src_rast = rt_raster_new(3, 3), dst_rast = rt_raster_new(3, 3);
	rt_band src = cu_add_band(src_rast, PT_64BF, 0, 0.0);
	rt_band dst = cu_add_band(dst_rast, PT_64BF, 0, 0.0);
	double gt[6] = {0.0, 5.0, 0.0, 0.0, 0.0, -5.0};
	double gt_skew[6] = {0.0, 3.0, 0.0, 0.0, 4.0, 5.0};
	double gt_unit[6] = {0.0, 1.0, 0.0, 0.0, 0.0, -1.0};
	double gt_zero[6] = {0.0, 0.0, 0.0, 0.0, 0.0, -1.0};
	const double esri_vals[9] = {2450, 2461, 2483, 2452, 2461, 2483, 2447, 2455, 2477};
	rt_elevation_params p = {0};
	bool div_zero = false, nodata_1bb = false, isn = false;
	double v = 0.0;

	/* Flat plane HillShade -> 255 * cos(45 deg). */
	rt_band_init_value(src, 1.0);
	p = (rt_elevation_params){.op = RT_ELEV_HILLSHADE, .azimuth = 0.0, .altitude = 45.0, .max_bright = 255.0, .scale = 1.0};
	CU_ASSERT_TRUE(rt_band_elevation(src, dst, gt, &p, &div_zero, &nodata_1bb));
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 1, 1, &v, &isn) && !isn);
	CU_ASSERT_DOUBLE_EQUAL(v, 180.3122292, 1e-6);
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 0, 0, &v, &isn) && isn);

	/* Flat Aspect -> -1 even for RADIANS. */
	cu_free_raster(dst_rast);
	dst_rast = rt_raster_new(3, 3);
	dst = cu_add_band(dst_rast, PT_64BF, 0, 0.0);
	p = (rt_elevation_params){.op = RT_ELEV_ASPECT, .units = RT_ELEV_UNITS_RADIANS};
	CU_ASSERT_TRUE(rt_band_elevation(src, dst, gt_unit, &p, &div_zero, &nodata_1bb));
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 1, 1, &v, &isn) && !isn);
	CU_ASSERT_DOUBLE_EQUAL(v, -1.0, 1e-9);

	/* Esri 3x3 known HillShade (154.0287) + skewed geotransform parity. */
	for (uint16_t y = 0; y < 3; y++)
		for (uint16_t x = 0; x < 3; x++)
			rt_band_set_pixel(src, x, y, esri_vals[y * 3 + x], NULL);
	cu_free_raster(dst_rast);
	dst_rast = rt_raster_new(3, 3);
	dst = cu_add_band(dst_rast, PT_64BF, 0, 0.0);
	p = (rt_elevation_params){.op = RT_ELEV_HILLSHADE, .azimuth = 315.0, .altitude = 45.0, .max_bright = 255.0, .scale = 1.0};
	CU_ASSERT_TRUE(rt_band_elevation(src, dst, gt, &p, &div_zero, &nodata_1bb));
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 1, 1, &v, &isn) && !isn);
	CU_ASSERT_DOUBLE_EQUAL(v, 154.0287, 1e-4);

	/* Multidirectional HillShade: flat terrain, NaN azimuth ignored, Esri 3x3, and max_bright=0. */
	rt_band_init_value(src, 1.0);
	p = (rt_elevation_params){.op = RT_ELEV_HILLSHADE,
				  .azimuth = NAN,
				  .altitude = 45.0,
				  .max_bright = 255.0,
				  .scale = 1.0,
				  .multidirectional = true};
	CU_ASSERT_TRUE(rt_band_elevation(src, dst, gt, &p, &div_zero, &nodata_1bb));
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 1, 1, &v, &isn) && !isn);
	CU_ASSERT_DOUBLE_EQUAL(v, 180.3122292, 1e-6);

	for (uint16_t y = 0; y < 3; y++)
		for (uint16_t x = 0; x < 3; x++)
			rt_band_set_pixel(src, x, y, esri_vals[y * 3 + x], NULL);
	CU_ASSERT_TRUE(rt_band_elevation(src, dst, gt, &p, &div_zero, &nodata_1bb));
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 1, 1, &v, &isn) && !isn);
	{
		/* Analytical GDAL 4-direction check on esri_vals with pixsize=5, scale=1, alt=45. */
		const double dirs[4] = {225.0, 270.0, 315.0, 360.0};
		double dx = ((2483 + 2.0 * 2483 + 2477) - (2450 + 2.0 * 2452 + 2447)) / 40.0;
		double dy = ((2447 + 2.0 * 2455 + 2477) - (2450 + 2.0 * 2461 + 2483)) / 40.0;
		double r = hypot(dx, dy);
		double aspect = atan2(-dx, dy);
		double sin_alt = sin(45.0 * (M_PI / 180.0));
		double cos_alt = cos(45.0 * (M_PI / 180.0));
		double denom = hypot(1.0, r);
		double total = 0.0;

		for (int i = 0; i < 4; i++)
		{
			double ca = cos(aspect - dirs[i] * (M_PI / 180.0));
			double illum = (sin_alt + cos_alt * r * ca) / denom;
			if (illum > 0.0)
				total += ca * ca * illum;
		}
		CU_ASSERT_DOUBLE_EQUAL(v, 0.5 * 255.0 * total, 1e-9);
	}

	p.max_bright = 0.0;
	CU_ASSERT_TRUE(rt_band_elevation(src, dst, gt, &p, &div_zero, &nodata_1bb));
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 1, 1, &v, &isn) && !isn);
	CU_ASSERT_DOUBLE_EQUAL(v, 0.0, 1e-12);

	/* Custom-extent offset mapping: 2x2 output shifted to (1,1) picks center at (0,0) and edge NODATA at (1,1). */
	{
		rt_raster ext_rast = rt_raster_new(2, 2);
		rt_band ext_dst = cu_add_band(ext_rast, PT_64BF, 0, 0.0);
		p.max_bright = 255.0;
		CU_ASSERT_TRUE(
		    rt_band_elevation_extent(src, ext_dst, gt, 1, 1, 1, 0, 0, 1, &p, &div_zero, &nodata_1bb));
		CU_ASSERT_TRUE(rt_band_get_pixel(ext_dst, 0, 0, &v, &isn) && !isn);
		CU_ASSERT_TRUE(v > 0.0);
		CU_ASSERT_TRUE(rt_band_get_pixel(ext_dst, 1, 1, &v, &isn) && isn);
		cu_free_raster(ext_rast);
	}

	/* Mismatched src/dst dimensions without grid must fail cleanly without OOB writes. */
	{
		rt_raster small_rast = rt_raster_new(1, 1);
		rt_band small_dst = cu_add_band(small_rast, PT_64BF, 0, 0.0);
		CU_ASSERT_FALSE(rt_band_elevation(src, small_dst, gt, &p, &div_zero, &nodata_1bb));
		cu_free_raster(small_rast);
	}

	/* Restore single-direction HillShade for skewed geotransform parity check. */
	p = (rt_elevation_params){
	    .op = RT_ELEV_HILLSHADE, .azimuth = 315.0, .altitude = 45.0, .max_bright = 255.0, .scale = 1.0};

	cu_free_raster(dst_rast);
	dst_rast = rt_raster_new(3, 3);
	dst = cu_add_band(dst_rast, PT_64BF, 0, 0.0);
	CU_ASSERT_TRUE(rt_band_elevation(src, dst, gt_skew, &p, &div_zero, &nodata_1bb));
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 1, 1, &v, &isn) && !isn);
	CU_ASSERT_DOUBLE_EQUAL(v, 154.0287, 1e-4);

	/* Slope (degrees/radians/percent) on tilted ramp z = x + 3*y. */
	for (uint16_t y = 0; y < 3; y++)
		for (uint16_t x = 0; x < 3; x++)
			rt_band_set_pixel(src, x, y, (double)(x + 3 * y), NULL);
	p = (rt_elevation_params){.op = RT_ELEV_SLOPE, .units = RT_ELEV_UNITS_PERCENT, .scale = 1.0};
	CU_ASSERT_TRUE(rt_band_elevation(src, dst, gt_unit, &p, &div_zero, &nodata_1bb));
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 1, 1, &v, &isn) && !isn);
	CU_ASSERT_DOUBLE_EQUAL(v, 100.0 * sqrt(10.0), 1e-6);
	p.units = RT_ELEV_UNITS_DEGREES;
	CU_ASSERT_TRUE(rt_band_elevation(src, dst, gt_unit, &p, &div_zero, &nodata_1bb));
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 1, 1, &v, &isn) && !isn);
	CU_ASSERT_DOUBLE_EQUAL(v, atan(sqrt(10.0)) * (180.0 / M_PI), 1e-6);

	/* TPI, TRI, Roughness on centered bump z(1,1) = 9, others = 1. */
	rt_band_init_value(src, 1.0);
	rt_band_set_pixel(src, 1, 1, 9.0, NULL);
	p = (rt_elevation_params){.op = RT_ELEV_TPI};
	CU_ASSERT_TRUE(rt_band_elevation(src, dst, gt_unit, &p, &div_zero, &nodata_1bb));
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 1, 1, &v, &isn) && !isn);
	CU_ASSERT_DOUBLE_EQUAL(v, 8.0, 1e-9);
	p.op = RT_ELEV_TRI;
	CU_ASSERT_TRUE(rt_band_elevation(src, dst, gt_unit, &p, &div_zero, &nodata_1bb));
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 1, 1, &v, &isn) && !isn);
	CU_ASSERT_DOUBLE_EQUAL(v, 8.0, 1e-9);
	p.op = RT_ELEV_ROUGHNESS;
	CU_ASSERT_TRUE(rt_band_elevation(src, dst, gt_unit, &p, &div_zero, &nodata_1bb));
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 1, 1, &v, &isn) && !isn);
	CU_ASSERT_DOUBLE_EQUAL(v, 8.0, 1e-9);

	/* Division by zero on Slope & HillShade when pixwidth == 0. */
	p = (rt_elevation_params){.op = RT_ELEV_SLOPE, .scale = 1.0};
	CU_ASSERT_FALSE(rt_band_elevation(src, dst, gt_zero, &p, &div_zero, &nodata_1bb));
	CU_ASSERT_TRUE(div_zero);

	/* interpolate_nodata + 1BB NODATA error. */
	cu_free_raster(src_rast);
	cu_free_raster(dst_rast);
	src_rast = rt_raster_new(3, 3);
	src = cu_add_band(src_rast, PT_64BF, 1, -9999.0);
	rt_band_init_value(src, 10.0);
	rt_band_set_pixel(src, 0, 0, -9999.0, NULL);

	dst_rast = rt_raster_new(3, 3);
	dst = cu_add_band(dst_rast, PT_64BF, 1, -9999.0);
	p = (rt_elevation_params){.op = RT_ELEV_HILLSHADE, .azimuth = 315.0, .altitude = 45.0, .max_bright = 255.0, .scale = 1.0, .interpolate_nodata = true};
	CU_ASSERT_TRUE(rt_band_elevation(src, dst, gt, &p, &div_zero, &nodata_1bb));
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 1, 1, &v, &isn) && !isn);
	CU_ASSERT_DOUBLE_EQUAL(v, 180.3122292, 1e-6);

	cu_free_raster(dst_rast);
	dst_rast = rt_raster_new(3, 3);
	dst = cu_add_band(dst_rast, PT_1BB, 0, 0.0);
	rt_band_set_pixel(src, 2, 2, 11.0, NULL);
	p = (rt_elevation_params){.op = RT_ELEV_ROUGHNESS, .interpolate_nodata = false};
	CU_ASSERT_FALSE(rt_band_elevation(src, dst, gt_unit, &p, &div_zero, &nodata_1bb));
	CU_ASSERT_TRUE(nodata_1bb);

	cu_free_raster(src_rast);
	cu_free_raster(dst_rast);
}

static void
test_band_cast_shadow(void)
{
	double gt[6] = {0.0, 1.0, 0.0, 0.0, 0.0, -1.0};
	double singular_gt[6] = {0.0, 0.0, 0.0, 0.0, 0.0, -1.0};
	rt_raster src_rast = rt_raster_new(5, 5), dst_rast = rt_raster_new(5, 5);
	rt_band src = cu_add_band(src_rast, PT_64BF, 1, -9999.0);
	rt_band dst = cu_add_band(dst_rast, PT_32BF, 0, 0.0);
	rt_raster bb_rast = rt_raster_new(5, 5);
	rt_band dst_1bb = cu_add_band(bb_rast, PT_1BB, 0, 0.0);
	bool exhausted = false, isn = false;
	double v = 0.0;

	/* Flat plane is fully lit everywhere including border pixels. */
	rt_band_init_value(src, 10.0);
	CU_ASSERT_TRUE(rt_band_cast_shadow(src, dst, gt, 270.0, 45.0, 255.0, 1.0, 0.0, NULL, &exhausted));
	CU_ASSERT_FALSE(exhausted);
	for (uint16_t y = 0; y < 5; y++)
	{
		for (uint16_t x = 0; x < 5; x++)
		{
			CU_ASSERT_TRUE(rt_band_get_pixel(dst, x, y, &v, &isn) && !isn);
			CU_ASSERT_DOUBLE_EQUAL(v, 255.0, 1e-6);
		}
	}

	/* Ridge at x=1 (z=2) casts shadow to x=2 (hor=45 deg) and x=3 (hor=26.565 deg at low alt). */
	rt_band_init_value(src, 0.0);
	for (uint16_t y = 0; y < 5; y++)
		rt_band_set_pixel(src, 1, y, 2.0, NULL);
	/* Sun from West (270 deg) at 45 deg: x=2 has dz=2, d=1 -> hor=63.43 > 45 (shadow); x=3 has dz=2, d=2 -> hor=45 >= 45 (shadow); x=4 has dz=2, d=3 -> hor=33.69 < 45 (lit). */
	CU_ASSERT_TRUE(rt_band_cast_shadow(src, dst, gt, 270.0, 45.0, 255.0, 1.0, 0.0, NULL, &exhausted));
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 1, 2, &v, &isn) && !isn && v == 255.0);
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 2, 2, &v, &isn) && !isn && v == 0.0);
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 3, 2, &v, &isn) && !isn && v == 0.0);
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 4, 2, &v, &isn) && !isn && v == 255.0);

	/* Penumbra: at x=3, hor_deg == 45.0 == altitude -> smoothstep(0.5) = 0.5 * 255 = 127.5. */
	CU_ASSERT_TRUE(rt_band_cast_shadow(src, dst, gt, 270.0, 45.0, 255.0, 1.0, 5.0, NULL, &exhausted));
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 3, 2, &v, &isn) && !isn);
	CU_ASSERT_DOUBLE_EQUAL(v, 127.5, 1e-4);

	/* max_distance = 1.5 prevents x=3 from seeing ridge at x=1 (distance 2.0). */
	{
		double md = 1.5;
		CU_ASSERT_TRUE(rt_band_cast_shadow(src, dst, gt, 270.0, 45.0, 255.0, 1.0, 0.0, &md, &exhausted));
		CU_ASSERT_TRUE(rt_band_get_pixel(dst, 2, 2, &v, &isn) && !isn && v == 0.0);
		CU_ASSERT_TRUE(rt_band_get_pixel(dst, 3, 2, &v, &isn) && !isn && v == 255.0);
	}

	/* NODATA preservation & 1BB exhaustion. */
	rt_band_set_pixel(src, 0, 0, -9999.0, NULL);
	CU_ASSERT_TRUE(rt_band_cast_shadow(src, dst, gt, 270.0, 45.0, 255.0, 1.0, 0.0, NULL, &exhausted));
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 0, 0, &v, &isn) && isn);
	CU_ASSERT_FALSE(rt_band_cast_shadow(src, dst_1bb, gt, 270.0, 45.0, 1.0, 1.0, 0.0, NULL, &exhausted));
	CU_ASSERT_TRUE(exhausted);

	/* Invalid parameters rejected cleanly. */
	CU_ASSERT_FALSE(rt_band_cast_shadow(src, dst, singular_gt, 270.0, 45.0, 255.0, 1.0, 0.0, NULL, &exhausted));
	CU_ASSERT_FALSE(rt_band_cast_shadow(src, dst, gt, 270.0, 45.0, 255.0, 0.0, 0.0, NULL, &exhausted));
	CU_ASSERT_FALSE(rt_band_cast_shadow(src, dst, gt, 270.0, 45.0, 255.0, 1.0, -1.0, NULL, &exhausted));

	cu_free_raster(src_rast);
	cu_free_raster(dst_rast);
	cu_free_raster(bb_rast);
}

static void
test_band_sky_view_factor(void)
{
	double gt[6] = {0.0, 1.0, 0.0, 0.0, 0.0, -1.0};
	rt_raster src_rast = rt_raster_new(5, 5), dst_rast = rt_raster_new(5, 5);
	rt_band src = cu_add_band(src_rast, PT_64BF, 1, -9999.0);
	rt_band dst = cu_add_band(dst_rast, PT_32BF, 0, 0.0);
	bool exhausted = false, isn = false;
	double v_pit = 0.0, v_peak = 0.0;

	/* Flat plane has SVF == 1.0 everywhere. */
	rt_band_init_value(src, 5.0);
	CU_ASSERT_TRUE(rt_band_sky_view_factor(src, dst, gt, 16, NULL, 1.0, &exhausted));
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 2, 2, &v_peak, &isn) && !isn);
	CU_ASSERT_DOUBLE_EQUAL(v_peak, 1.0, 1e-6);

	/* Pit at (2, 2) surrounded by z=1 walls vs peak at (2, 2) above z=0 plane. */
	rt_band_init_value(src, 1.0);
	rt_band_set_pixel(src, 2, 2, 0.0, NULL);
	CU_ASSERT_TRUE(rt_band_sky_view_factor(src, dst, gt, 8, NULL, 1.0, &exhausted));
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 2, 2, &v_pit, &isn) && !isn);
	CU_ASSERT_TRUE(v_pit > 0.0 && v_pit < 1.0);

	rt_band_init_value(src, 0.0);
	rt_band_set_pixel(src, 2, 2, 5.0, NULL);
	CU_ASSERT_TRUE(rt_band_sky_view_factor(src, dst, gt, 8, NULL, 1.0, &exhausted));
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 2, 2, &v_peak, &isn) && !isn);
	CU_ASSERT_DOUBLE_EQUAL(v_peak, 1.0, 1e-6);
	CU_ASSERT_TRUE(v_pit < v_peak);

	/* Invalid directions rejected cleanly. */
	CU_ASSERT_FALSE(rt_band_sky_view_factor(src, dst, gt, 0, NULL, 1.0, &exhausted));

	cu_free_raster(src_rast);
	cu_free_raster(dst_rast);
}

static void
test_horizon_large_block_skip_and_skew(void)
{
	/* 40x40 triggers both 8x8 and 32x32 apron block-skip grids. */
	double gt[6] = {0.0, 1.0, 0.0, 0.0, 0.0, -1.0};
	double rot_gt[6] = {0.0, 0.8, 0.6, 0.0, 0.6, -0.8};
	rt_raster src_rast = rt_raster_new(40, 40), dst_rast = rt_raster_new(40, 40);
	rt_band src = cu_add_band(src_rast, PT_64BF, 1, -9999.0);
	rt_band dst = cu_add_band(dst_rast, PT_64BF, 0, 0.0);
	bool exhausted = false, isn = false;
	double v = 0.0;

	/* Smooth cross-slope y with a single 1-px tall tower at (5, 20) and adjacent NODATA. */
	for (uint16_t y = 0; y < 40; y++)
		for (uint16_t x = 0; x < 40; x++)
			rt_band_set_pixel(src, x, y, 0.2 * (double)y, NULL);
	rt_band_set_pixel(src, 5, 20, 20.0, NULL);
	rt_band_set_pixel(src, 6, 20, -9999.0, NULL);

	/* Cardinal West 270 at 45 deg: tower at x=5 (z=20, terrain at y=20 is 4.0) shadows up to d=16 (x=21). */
	CU_ASSERT_TRUE(rt_band_cast_shadow(src, dst, gt, 270.0, 45.0, 1.0, 1.0, 0.0, NULL, &exhausted));
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 6, 20, &v, &isn) && isn);
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 10, 20, &v, &isn) && !isn && v == 0.0);
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 21, 20, &v, &isn) && !isn && v == 0.0);
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 22, 20, &v, &isn) && !isn && v == 1.0);
	/* Unoccluded cross-slope at y=21 stays lit everywhere (no staircase self-shadowing). */
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 35, 21, &v, &isn) && !isn && v == 1.0);

	/* Altitude == 0 -> all valid shadow; Altitude == 90 -> all valid lit. */
	CU_ASSERT_TRUE(rt_band_cast_shadow(src, dst, gt, 293.0, 0.0, 10.0, 1.0, 0.0, NULL, &exhausted));
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 35, 21, &v, &isn) && !isn && v == 0.0);
	CU_ASSERT_TRUE(rt_band_cast_shadow(src, dst, gt, 293.0, 90.0, 10.0, 1.0, 0.0, NULL, &exhausted));
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 10, 20, &v, &isn) && !isn && v == 10.0);

	/* Bounded max_distance in SVF: far tall peak (x=1, z=100) vs shorter near peak (x=5, z=10) seen from x=6. */
	rt_band_init_value(src, 0.0);
	rt_band_set_pixel(src, 1, 20, 100.0, NULL);
	rt_band_set_pixel(src, 5, 20, 10.0, NULL);
	{
		double md = 3.0;
		double svf_near = 0.0, svf_full = 0.0;
		CU_ASSERT_TRUE(rt_band_sky_view_factor(src, dst, gt, 4, &md, 1.0, &exhausted));
		CU_ASSERT_TRUE(rt_band_get_pixel(dst, 6, 20, &svf_near, &isn) && !isn);
		CU_ASSERT_TRUE(rt_band_sky_view_factor(src, dst, gt, 4, NULL, 1.0, &exhausted));
		CU_ASSERT_TRUE(rt_band_get_pixel(dst, 6, 20, &svf_full, &isn) && !isn);
		/* West horizon slope with md=3 is 10/1 -> sin=10/sqrt(101); full sees x=1 at 100/5=20 -> sin=20/sqrt(401). */
		CU_ASSERT_DOUBLE_EQUAL(svf_near, 1.0 - (10.0 / sqrt(101.0)) * 0.25, 1e-6);
		CU_ASSERT_DOUBLE_EQUAL(svf_full, 1.0 - (20.0 / sqrt(401.0)) * 0.25, 1e-6);
		CU_ASSERT_TRUE(svf_full < svf_near);
	}

	/* Rotated geotransform still runs cleanly without singular failure. */
	CU_ASSERT_TRUE(rt_band_sky_view_factor(src, dst, rot_gt, 8, NULL, 1.0, &exhausted));
	CU_ASSERT_TRUE(rt_band_get_pixel(dst, 6, 20, &v, &isn) && !isn && v > 0.0 && v < 1.0);

	/* 48x48 urban-blocks + tilted cross-slope: verify arbitrary angle (250 deg) with envelope prefilter
	 * matches direct per-pixel ray-marching within 1e-12 on all 2304 pixels. */
	{
		rt_raster s48 = rt_raster_new(48, 48), d48 = rt_raster_new(48, 48);
		rt_band bsrc = cu_add_band(s48, PT_64BF, 0, 0.0);
		rt_band bdst = cu_add_band(d48, PT_64BF, 0, 0.0);
		const double *zarr;
		double az = 250.0 * (M_PI / 180.0);
		double sc = -1.0, sr = -(cos(az) / sin(az)); /* since ux = sin(az) < 0, uy = cos(az) < 0, gt=[0,1,0,0,0,-1] -> dcol=sin, drow=-cos */
		/* Actually gt=[0,1,0,0,0,-1]: dcol=sin(az), drow=cos(az); dominant is col (-1): step_col=-1, step_row=-cos/sin = -cot(250)= -0.36397 */
		double step_col = -1.0;
		double step_row = -cos(az) / (-sin(az)); /* sin(250) < 0 => / fabs(sin(250)) gives step_row = cos(250)/fabs(sin(250)) */
		double sd = hypot(step_col, step_row);
		double alt = 25.0, pen = 1.5, md = 20.0;
		uint32_t kmax = (uint32_t)floor(md / sd);
		while ((double)(kmax + 1U) * sd <= md) kmax++;

		for (uint16_t y = 0; y < 48; y++)
			for (uint16_t x = 0; x < 48; x++)
			{
				double hval = 0.25 * (double)y + 0.05 * (double)x;
				if ((x >= 10 && x <= 14 && y >= 10 && y <= 25) || (x == 28 && y == 22) ||
				    (x >= 30 && x <= 38 && y >= 15 && y <= 32))
					hval += 15.0;
				rt_band_set_pixel(bsrc, x, y, hval, NULL);
			}
		zarr = (const double *)rt_band_get_data(bsrc);
		for (int mode = 0; mode < 2; mode++)
		{
			double use_pen = (mode == 0) ? 0.0 : pen;
			double tan_alt = tan(alt * (M_PI / 180.0));
			CU_ASSERT_TRUE(rt_band_cast_shadow(bsrc, bdst, gt, 250.0, alt, 255.0, 1.0, use_pen, &md, &exhausted));
			for (uint16_t y = 0; y < 48; y++)
			{
				for (uint16_t x = 0; x < 48; x++)
				{
					double z0 = zarr[(size_t)y * 48 + x], max_tan = 0.0, expv, gotv = 0.0;
					bool gis = false;
					for (uint32_t k = 1; k <= kmax; k++)
					{
						double fx = (double)x + (double)k * step_col;
						double fy = (double)y + (double)k * step_row;
						uint16_t x0, y0;
						double ty, zv, t;
						if (fx < -1e-9 || fy < -1e-9 || fx > 47.0 + 1e-9 || fy > 47.0 + 1e-9)
							break;
						if (fx < 0.0) fx = 0.0;
						if (fy < 0.0) fy = 0.0;
						if (fx > 47.0) fx = 47.0;
						if (fy > 47.0) fy = 47.0;
						x0 = (uint16_t)fx;
						y0 = (uint16_t)fy;
						ty = fy - (double)y0;
						zv = (ty > 0.0 && y0 + 1 < 48)
							 ? (zarr[(size_t)y0 * 48 + x0] + ty * (zarr[(size_t)(y0 + 1) * 48 + x0] - zarr[(size_t)y0 * 48 + x0]))
							 : zarr[(size_t)y0 * 48 + x0];
						t = (zv - z0) / ((double)k * sd);
						if (t > max_tan) max_tan = t;
					}
					if (use_pen == 0.0)
						expv = (max_tan >= tan_alt) ? 0.0 : 255.0;
					else
					{
						double u = (alt - (atan(max_tan) * (180.0 / M_PI) - use_pen)) / (2.0 * use_pen);
						expv = u <= 0.0 ? 0.0 : (u >= 1.0 ? 255.0 : 255.0 * (u * u * (3.0 - 2.0 * u)));
					}
					CU_ASSERT_TRUE(rt_band_get_pixel(bdst, x, y, &gotv, &gis) && !gis);
					CU_ASSERT_DOUBLE_EQUAL(gotv, expv, 1e-9);
				}
			}
		}
		cu_free_raster(s48);
		cu_free_raster(d48);
		(void)sc;
		(void)sr;
	}

	cu_free_raster(src_rast);
	cu_free_raster(dst_rast);
}

/* Fast sample reads must apply the same NODATA rule as single-pixel reads. */
static void
test_elevation_nodata_tolerance(void)
{
	const rt_pixtype types[] = {PT_16BF, PT_32BF, PT_64BF};
	const rt_elevation_params params = {.op = RT_ELEV_SLOPE, .scale = 1.0};

	for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++)
	{
		rt_raster rast = rt_raster_new(3, 3);
		rt_band src = cu_add_band(rast, types[i], 0, 0.0);
		rt_band dst = cu_add_band(rast, PT_32BF, 0, 0.0);
		double value;
		bool missing;

		rt_band_init_value(src, 5.0);
		CU_ASSERT_TRUE(rt_band_set_pixel(src, 1, 1, 0x1p-24, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(src, 2, 1, 0x1p-22, NULL));
		CU_ASSERT_TRUE(rt_band_set_nodata(src, 0.0, NULL));
		CU_ASSERT_TRUE(rt_band_get_pixel(src, 1, 1, &value, &missing) && missing);
		CU_ASSERT_TRUE(rt_band_get_pixel(src, 2, 1, &value, &missing) && !missing);
		CU_ASSERT_TRUE(rt_band_elevation(src, dst, NULL, &params, NULL, NULL));
		CU_ASSERT_TRUE(rt_band_get_pixel(dst, 1, 1, &value, &missing) && missing);
		CU_ASSERT_TRUE(rt_band_get_pixel(dst, 2, 1, &value, &missing) && !missing);
		cu_free_raster(rast);
	}
}

/* register tests */
void mapalgebra_suite_setup(void);
void mapalgebra_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("mapalgebra", NULL, NULL);
	PG_ADD_TEST(suite, test_raster_iterator);
	PG_ADD_TEST(suite, test_raster_pixel_op);
	PG_ADD_TEST(suite, test_single_pixel_iterator_allocation_count);
	PG_ADD_TEST(suite, test_single_pixel_iterator_nodata_value);
	PG_ADD_TEST(suite, test_iterator_dynamic_nodata_collision_free);
	PG_ADD_TEST(suite, test_band_reclass);
	PG_ADD_TEST(suite, test_raster_colormap);
	PG_ADD_TEST(suite, test_band_convolve);
	PG_ADD_TEST(suite, test_band_convolve_interrupt);
	PG_ADD_TEST(suite, test_band_find_unused_nodata);
	PG_ADD_TEST(suite, test_band_convolve_uniform);
	PG_ADD_TEST(suite, test_band_convolve_centered);
	PG_ADD_TEST(suite, test_band_edge_detect);
	PG_ADD_TEST(suite, test_band_elevation);
	PG_ADD_TEST(suite, test_elevation_nodata_tolerance);
	PG_ADD_TEST(suite, test_band_cast_shadow);
	PG_ADD_TEST(suite, test_band_sky_view_factor);
	PG_ADD_TEST(suite, test_horizon_large_block_skip_and_skew);
}

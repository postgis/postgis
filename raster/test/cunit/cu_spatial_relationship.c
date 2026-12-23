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

#include <string.h>

static inline void
cu_assert_false_no_error(CU_BOOL cond, const char *expr, const char *file, int line)
{
	CU_assertImplementation(!cond, (unsigned int)line, expr, file, "", CU_FALSE);
	CU_assertImplementation(strcmp(cu_error_msg, "") == 0,
				(unsigned int)line,
				"CU_ASSERT_STRING_EQUAL(cu_error_msg, \"\")",
				file,
				"",
				CU_FALSE);
}

#define CU_ASSERT_FALSE_NO_ERROR(expr) \
	((cu_error_msg_reset()), \
	 cu_assert_false_no_error((CU_BOOL)(expr), "CU_ASSERT_FALSE(" #expr ")", __FILE__, __LINE__))

static int intersects_interrupt_callback_count = 0;

static void
intersects_request_interrupt(void)
{
	intersects_interrupt_callback_count++;
	if (intersects_interrupt_callback_count >= 2)
		lwgeom_request_interrupt();
}

static void
test_raster_geos_overlaps(void)
{
	rt_raster rast1;
	rt_raster rast2;
	rt_band band1;
	rt_band band2;
	double nodata;

	/*
		rast1

		(-1, -1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(1, 1)
	*/
	rast1 = rt_raster_new(2, 2);
	CU_ASSERT(rast1 != NULL);
	rt_raster_set_scale(rast1, 1, 1);
	rt_raster_set_offsets(rast1, -1, -1);

	band1 = cu_add_band(rast1, PT_8BUI, 1, 0);
	CU_ASSERT(band1 != NULL);
	rt_band_set_nodata(band1, 0, NULL);
	rt_band_set_pixel(band1, 0, 0, 1, NULL);
	rt_band_set_pixel(band1, 0, 1, 1, NULL);
	rt_band_set_pixel(band1, 1, 0, 1, NULL);
	rt_band_set_pixel(band1, 1, 1, 1, NULL);

	rt_band_get_nodata(band1, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0., DBL_EPSILON);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_overlaps(rast1, 0, rast1, 0));

	/*
		rast2

		(0, 0)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(2, 2)
	*/
	rast2 = rt_raster_new(2, 2);
	CU_ASSERT(rast2 != NULL);
	rt_raster_set_scale(rast2, 1, 1);

	band2 = cu_add_band(rast2, PT_8BUI, 1, 0);
	CU_ASSERT(band2 != NULL);
	rt_band_set_nodata(band2, 0, NULL);
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	rt_band_get_nodata(band2, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0., DBL_EPSILON);

	CU_ASSERT(rt_raster_overlaps(rast1, 0, rast2, 0));

	CU_ASSERT(rt_raster_overlaps(rast1, -1, rast2, -1));

	/*
		rast2

		(0, 0)
						+-+-+
						|0|1|
						+-+-+
						|1|1|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_overlaps(rast1, 0, rast2, 0));

	/*
		rast2

		(0, 0)
						+-+-+
						|1|0|
						+-+-+
						|1|1|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 0, NULL);

	CU_ASSERT(rt_raster_overlaps(rast1, 0, rast2, 0));

	/*
		rast2

		(0, 0)
						+-+-+
						|0|0|
						+-+-+
						|0|1|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 1, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_overlaps(rast1, 0, rast2, 0));

	/*
		rast2

		(0, 0)
						+-+-+
						|0|0|
						+-+-+
						|0|0|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 1, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_overlaps(rast1, 0, rast2, 0));

	/*
		rast2

		(2, 0)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(4, 2)
	*/
	rt_raster_set_offsets(rast2, 2, 0);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_overlaps(rast1, 0, rast2, 0));

	/*
		rast2

		(0.1, 0.1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(0.9, 0.9)
	*/
	rt_raster_set_offsets(rast2, 0.1, 0.1);
	rt_raster_set_scale(rast2, 0.4, 0.4);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_overlaps(rast1, 0, rast2, 0));

	/*
		rast2

		(-0.1, 0.1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(0.9, 0.9)
	*/
	rt_raster_set_offsets(rast2, -0.1, 0.1);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_overlaps(rast1, 0, rast2, 0));

	cu_free_raster(rast2);

	/*
		rast2

		(0, 0)
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
									(3, 3)
	*/
	rast2 = rt_raster_new(3, 3);
	CU_ASSERT(rast2 != NULL);
	rt_raster_set_scale(rast2, 1, 1);

	band2 = cu_add_band(rast2, PT_8BUI, 1, 0);
	CU_ASSERT(band2 != NULL);
	rt_band_set_nodata(band2, 0, NULL);
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 2, 1, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 1, NULL);
	rt_band_set_pixel(band2, 2, 2, 1, NULL);

	rt_band_get_nodata(band2, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0., DBL_EPSILON);

	CU_ASSERT(rt_raster_overlaps(rast1, 0, rast2, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
									(1, 1)
	*/
	rt_raster_set_offsets(rast2, -2, -2);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 2, 1, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 1, NULL);
	rt_band_set_pixel(band2, 2, 2, 1, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_overlaps(rast1, 0, rast2, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|0|1|1|
						+-+-+-+
						|1|0|1|
						+-+-+-+
						|1|1|0|
						+-+-+-+
									(1, 1)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 2, 1, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 1, NULL);
	rt_band_set_pixel(band2, 2, 2, 0, NULL);

	CU_ASSERT(rt_raster_overlaps(rast1, 0, rast2, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|0|1|1|
						+-+-+-+
						|1|0|0|
						+-+-+-+
						|1|0|0|
						+-+-+-+
									(1, 1)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 2, 0, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 0, NULL);
	rt_band_set_pixel(band2, 2, 2, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_overlaps(rast1, 0, rast2, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|0|1|0|
						+-+-+-+
						|1|0|0|
						+-+-+-+
						|0|0|0|
						+-+-+-+
									(1, 1)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 0, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 2, 0, NULL);
	rt_band_set_pixel(band2, 2, 0, 0, NULL);
	rt_band_set_pixel(band2, 2, 1, 0, NULL);
	rt_band_set_pixel(band2, 2, 2, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_overlaps(rast1, 0, rast2, 0));

	cu_free_raster(rast2);

	/* skew tests */
	/* rast2 (skewed by -0.5, 0.5) */
	rast2 = rt_raster_new(3, 3);
	CU_ASSERT(rast2 != NULL);
	rt_raster_set_scale(rast2, 1, 1);
	rt_raster_set_skews(rast2, -0.5, 0.5);

	band2 = cu_add_band(rast2, PT_8BUI, 1, 0);
	CU_ASSERT(band2 != NULL);
	rt_band_set_nodata(band2, 0, NULL);
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 2, NULL);
	rt_band_set_pixel(band2, 0, 2, 3, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 2, NULL);
	rt_band_set_pixel(band2, 1, 2, 3, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 2, NULL);
	rt_band_set_pixel(band2, 2, 2, 3, NULL);

	CU_ASSERT(rt_raster_overlaps(rast1, 0, rast2, 0));

	/* rast2 (skewed by -1, 1) */
	rt_raster_set_skews(rast2, -1, 1);

	CU_ASSERT(rt_raster_overlaps(rast1, 0, rast2, 0));

	/* rast2 (skewed by 1, -1) */
	rt_raster_set_skews(rast2, 1, -1);

	CU_ASSERT(rt_raster_overlaps(rast1, 0, rast2, 0));

	cu_free_raster(rast2);
	cu_free_raster(rast1);
}

static void
test_raster_geos_touches(void)
{
	rt_raster rast1;
	rt_raster rast2;
	rt_band band1;
	rt_band band2;
	double nodata;

	/*
		rast1

		(-1, -1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(1, 1)
	*/
	rast1 = rt_raster_new(2, 2);
	CU_ASSERT(rast1 != NULL);
	rt_raster_set_scale(rast1, 1, 1);
	rt_raster_set_offsets(rast1, -1, -1);

	band1 = cu_add_band(rast1, PT_8BUI, 1, 0);
	CU_ASSERT(band1 != NULL);
	rt_band_set_nodata(band1, 0, NULL);
	rt_band_set_pixel(band1, 0, 0, 1, NULL);
	rt_band_set_pixel(band1, 0, 1, 1, NULL);
	rt_band_set_pixel(band1, 1, 0, 1, NULL);
	rt_band_set_pixel(band1, 1, 1, 1, NULL);

	rt_band_get_nodata(band1, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0., DBL_EPSILON);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_touches(rast1, 0, rast1, 0));

	/*
		rast2

		(0, 0)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(2, 2)
	*/
	rast2 = rt_raster_new(2, 2);
	CU_ASSERT(rast2 != NULL);
	rt_raster_set_scale(rast2, 1, 1);

	band2 = cu_add_band(rast2, PT_8BUI, 1, 0);
	CU_ASSERT(band2 != NULL);
	rt_band_set_nodata(band2, 0, NULL);
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	rt_band_get_nodata(band2, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0., DBL_EPSILON);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_touches(rast1, 0, rast2, 0));

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_touches(rast1, -1, rast2, -1));

	/*
		rast2

		(0, 0)
						+-+-+
						|0|1|
						+-+-+
						|1|1|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);

	CU_ASSERT(rt_raster_touches(rast1, 0, rast2, 0));

	/*
		rast2

		(0, 0)
						+-+-+
						|1|0|
						+-+-+
						|1|1|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_touches(rast1, 0, rast2, 0));

	/*
		rast2

		(0, 0)
						+-+-+
						|0|0|
						+-+-+
						|0|1|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 1, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 0, NULL);

	CU_ASSERT(rt_raster_touches(rast1, 0, rast2, 0));

	/*
		rast2

		(0, 0)
						+-+-+
						|0|0|
						+-+-+
						|0|0|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 1, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_touches(rast1, 0, rast2, 0));

	/*
		rast2

		(2, 0)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(4, 2)
	*/
	rt_raster_set_offsets(rast2, 2, 0);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_touches(rast1, 0, rast2, 0));

	/*
		rast2

		(0, 1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(2, 3)
	*/
	rt_raster_set_offsets(rast2, 0, 1);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	CU_ASSERT(rt_raster_touches(rast1, 0, rast2, 0));

	/*
		rast2

		(-1, 1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(1, 3)
	*/
	rt_raster_set_offsets(rast2, -1, 1);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	CU_ASSERT(rt_raster_touches(rast1, 0, rast2, 0));

	/*
		rast2

		(0.1, 0.1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(0.9, 0.9)
	*/
	rt_raster_set_offsets(rast2, 0.1, 0.1);
	rt_raster_set_scale(rast2, 0.4, 0.4);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_touches(rast1, 0, rast2, 0));

	/*
		rast2

		(-0.1, 0.1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(0.9, 0.9)
	*/
	rt_raster_set_offsets(rast2, -0.1, 0.1);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_touches(rast1, 0, rast2, 0));

	cu_free_raster(rast2);

	/*
		rast2

		(0, 0)
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
									(3, 3)
	*/
	rast2 = rt_raster_new(3, 3);
	CU_ASSERT(rast2 != NULL);
	rt_raster_set_scale(rast2, 1, 1);

	band2 = cu_add_band(rast2, PT_8BUI, 1, 0);
	CU_ASSERT(band2 != NULL);
	rt_band_set_nodata(band2, 0, NULL);
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 2, 1, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 1, NULL);
	rt_band_set_pixel(band2, 2, 2, 1, NULL);

	rt_band_get_nodata(band2, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0., DBL_EPSILON);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_touches(rast1, 0, rast2, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
									(1, 1)
	*/
	rt_raster_set_offsets(rast2, -2, -2);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 2, 1, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 1, NULL);
	rt_band_set_pixel(band2, 2, 2, 1, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_touches(rast1, 0, rast2, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|0|1|1|
						+-+-+-+
						|1|0|1|
						+-+-+-+
						|1|1|0|
						+-+-+-+
									(1, 1)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 2, 1, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 1, NULL);
	rt_band_set_pixel(band2, 2, 2, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_touches(rast1, 0, rast2, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|0|1|1|
						+-+-+-+
						|1|0|0|
						+-+-+-+
						|1|0|0|
						+-+-+-+
									(1, 1)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 2, 0, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 0, NULL);
	rt_band_set_pixel(band2, 2, 2, 0, NULL);

	CU_ASSERT(rt_raster_touches(rast1, 0, rast2, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|0|1|0|
						+-+-+-+
						|1|0|0|
						+-+-+-+
						|0|0|0|
						+-+-+-+
									(1, 1)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 0, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 2, 0, NULL);
	rt_band_set_pixel(band2, 2, 0, 0, NULL);
	rt_band_set_pixel(band2, 2, 1, 0, NULL);
	rt_band_set_pixel(band2, 2, 2, 0, NULL);

	CU_ASSERT(rt_raster_touches(rast1, 0, rast2, 0));

	cu_free_raster(rast2);

	/* skew tests */
	/* rast2 (skewed by -0.5, 0.5) */
	rast2 = rt_raster_new(3, 3);
	CU_ASSERT(rast2 != NULL);
	rt_raster_set_scale(rast2, 1, 1);
	rt_raster_set_skews(rast2, -0.5, 0.5);

	band2 = cu_add_band(rast2, PT_8BUI, 1, 0);
	CU_ASSERT(band2 != NULL);
	rt_band_set_nodata(band2, 0, NULL);
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 2, NULL);
	rt_band_set_pixel(band2, 0, 2, 3, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 2, NULL);
	rt_band_set_pixel(band2, 1, 2, 3, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 2, NULL);
	rt_band_set_pixel(band2, 2, 2, 3, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_touches(rast1, 0, rast2, 0));

	/* rast2 (skewed by -1, 1) */
	rt_raster_set_skews(rast2, -1, 1);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_touches(rast1, 0, rast2, 0));

	/* rast2 (skewed by 1, -1) */
	rt_raster_set_skews(rast2, 1, -1);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_touches(rast1, 0, rast2, 0));

	cu_free_raster(rast2);
	cu_free_raster(rast1);
}

static void
test_raster_geos_contains(void)
{
	rt_raster rast1;
	rt_raster rast2;
	rt_band band1;
	rt_band band2;
	double nodata;

	/*
		rast1

		(-1, -1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(1, 1)
	*/
	rast1 = rt_raster_new(2, 2);
	CU_ASSERT(rast1 != NULL);
	rt_raster_set_scale(rast1, 1, 1);
	rt_raster_set_offsets(rast1, -1, -1);

	band1 = cu_add_band(rast1, PT_8BUI, 1, 0);
	CU_ASSERT(band1 != NULL);
	rt_band_set_nodata(band1, 0, NULL);
	rt_band_set_pixel(band1, 0, 0, 1, NULL);
	rt_band_set_pixel(band1, 0, 1, 1, NULL);
	rt_band_set_pixel(band1, 1, 0, 1, NULL);
	rt_band_set_pixel(band1, 1, 1, 1, NULL);

	rt_band_get_nodata(band1, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0., DBL_EPSILON);

	CU_ASSERT(rt_raster_contains(rast1, 0, rast1, 0));

	/*
		rast2

		(0, 0)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(2, 2)
	*/
	rast2 = rt_raster_new(2, 2);
	CU_ASSERT(rast2 != NULL);
	rt_raster_set_scale(rast2, 1, 1);

	band2 = cu_add_band(rast2, PT_8BUI, 1, 0);
	CU_ASSERT(band2 != NULL);
	rt_band_set_nodata(band2, 0, NULL);
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	rt_band_get_nodata(band2, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0., DBL_EPSILON);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains(rast1, 0, rast2, 0));

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains(rast1, -1, rast2, -1));

	/*
		rast2

		(0, 0)
						+-+-+
						|0|1|
						+-+-+
						|1|1|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains(rast1, 0, rast2, 0));

	/*
		rast2

		(0, 0)
						+-+-+
						|1|0|
						+-+-+
						|1|1|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains(rast1, 0, rast2, 0));

	/*
		rast2

		(0, 0)
						+-+-+
						|0|0|
						+-+-+
						|0|1|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 1, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains(rast1, 0, rast2, 0));

	/*
		rast2

		(0, 0)
						+-+-+
						|0|0|
						+-+-+
						|0|0|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 1, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains(rast1, 0, rast2, 0));

	/*
		rast2

		(2, 0)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(4, 2)
	*/
	rt_raster_set_offsets(rast2, 2, 0);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains(rast1, 0, rast2, 0));

	/*
		rast2

		(0, 1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(2, 3)
	*/
	rt_raster_set_offsets(rast2, 0, 1);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains(rast1, 0, rast2, 0));

	/*
		rast2

		(-1, 1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(1, 3)
	*/
	rt_raster_set_offsets(rast2, -1, 1);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains(rast1, 0, rast2, 0));

	/*
		rast2

		(0.1, 0.1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(0.9, 0.9)
	*/
	rt_raster_set_offsets(rast2, 0.1, 0.1);
	rt_raster_set_scale(rast2, 0.4, 0.4);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	CU_ASSERT(rt_raster_contains(rast1, 0, rast2, 0));

	/*
		rast2

		(-0.1, 0.1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(0.9, 0.9)
	*/
	rt_raster_set_offsets(rast2, -0.1, 0.1);

	CU_ASSERT(rt_raster_contains(rast1, 0, rast2, 0));

	cu_free_raster(rast2);

	/*
		rast2

		(0, 0)
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
									(3, 3)
	*/
	rast2 = rt_raster_new(3, 3);
	CU_ASSERT(rast2 != NULL);
	rt_raster_set_scale(rast2, 1, 1);

	band2 = cu_add_band(rast2, PT_8BUI, 1, 0);
	CU_ASSERT(band2 != NULL);
	rt_band_set_nodata(band2, 0, NULL);
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 2, 1, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 1, NULL);
	rt_band_set_pixel(band2, 2, 2, 1, NULL);

	rt_band_get_nodata(band2, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0., DBL_EPSILON);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains(rast1, 0, rast2, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
									(1, 1)
	*/
	rt_raster_set_offsets(rast2, -2, -2);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 2, 1, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 1, NULL);
	rt_band_set_pixel(band2, 2, 2, 1, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains(rast1, 0, rast2, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|0|1|1|
						+-+-+-+
						|1|0|1|
						+-+-+-+
						|1|1|0|
						+-+-+-+
									(1, 1)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 2, 1, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 1, NULL);
	rt_band_set_pixel(band2, 2, 2, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains(rast1, 0, rast2, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|0|1|1|
						+-+-+-+
						|1|0|0|
						+-+-+-+
						|1|0|0|
						+-+-+-+
									(1, 1)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 2, 0, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 0, NULL);
	rt_band_set_pixel(band2, 2, 2, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains(rast1, 0, rast2, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|0|1|0|
						+-+-+-+
						|1|0|0|
						+-+-+-+
						|0|0|0|
						+-+-+-+
									(1, 1)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 0, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 2, 0, NULL);
	rt_band_set_pixel(band2, 2, 0, 0, NULL);
	rt_band_set_pixel(band2, 2, 1, 0, NULL);
	rt_band_set_pixel(band2, 2, 2, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains(rast1, 0, rast2, 0));

	cu_free_raster(rast2);

	/* skew tests */
	/* rast2 (skewed by -0.5, 0.5) */
	rast2 = rt_raster_new(3, 3);
	CU_ASSERT(rast2 != NULL);
	rt_raster_set_scale(rast2, 1, 1);
	rt_raster_set_skews(rast2, -0.5, 0.5);

	band2 = cu_add_band(rast2, PT_8BUI, 1, 0);
	CU_ASSERT(band2 != NULL);
	rt_band_set_nodata(band2, 0, NULL);
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 2, NULL);
	rt_band_set_pixel(band2, 0, 2, 3, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 2, NULL);
	rt_band_set_pixel(band2, 1, 2, 3, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 2, NULL);
	rt_band_set_pixel(band2, 2, 2, 3, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains(rast1, 0, rast2, 0));

	/* rast2 (skewed by -1, 1) */
	rt_raster_set_skews(rast2, -1, 1);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains(rast1, 0, rast2, 0));

	/* rast2 (skewed by 1, -1) */
	rt_raster_set_skews(rast2, 1, -1);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains(rast1, 0, rast2, 0));

	cu_free_raster(rast2);
	cu_free_raster(rast1);
}

static void
test_raster_geos_contains_properly(void)
{
	rt_raster rast1;
	rt_raster rast2;
	rt_band band1;
	rt_band band2;
	double nodata;

	/*
		rast1

		(-1, -1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(1, 1)
	*/
	rast1 = rt_raster_new(2, 2);
	CU_ASSERT(rast1 != NULL);
	rt_raster_set_scale(rast1, 1, 1);
	rt_raster_set_offsets(rast1, -1, -1);

	band1 = cu_add_band(rast1, PT_8BUI, 1, 0);
	CU_ASSERT(band1 != NULL);
	rt_band_set_nodata(band1, 0, NULL);
	rt_band_set_pixel(band1, 0, 0, 1, NULL);
	rt_band_set_pixel(band1, 0, 1, 1, NULL);
	rt_band_set_pixel(band1, 1, 0, 1, NULL);
	rt_band_set_pixel(band1, 1, 1, 1, NULL);

	rt_band_get_nodata(band1, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0., DBL_EPSILON);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains_properly(rast1, 0, rast1, 0));

	/*
		rast2

		(0, 0)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(2, 2)
	*/
	rast2 = rt_raster_new(2, 2);
	CU_ASSERT(rast2 != NULL);
	rt_raster_set_scale(rast2, 1, 1);

	band2 = cu_add_band(rast2, PT_8BUI, 1, 0);
	CU_ASSERT(band2 != NULL);
	rt_band_set_nodata(band2, 0, NULL);
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	rt_band_get_nodata(band2, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0., DBL_EPSILON);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains_properly(rast1, 0, rast2, 0));

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains_properly(rast1, -1, rast2, -1));

	/*
		rast2

		(0, 0)
						+-+-+
						|0|1|
						+-+-+
						|1|1|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains_properly(rast1, 0, rast2, 0));

	/*
		rast2

		(0, 0)
						+-+-+
						|1|0|
						+-+-+
						|1|1|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains_properly(rast1, 0, rast2, 0));

	/*
		rast2

		(0, 0)
						+-+-+
						|0|0|
						+-+-+
						|0|1|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 1, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains_properly(rast1, 0, rast2, 0));

	/*
		rast2

		(0, 0)
						+-+-+
						|0|0|
						+-+-+
						|0|0|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 1, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains_properly(rast1, 0, rast2, 0));

	/*
		rast2

		(2, 0)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(4, 2)
	*/
	rt_raster_set_offsets(rast2, 2, 0);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains_properly(rast1, 0, rast2, 0));

	/*
		rast2

		(0, 1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(2, 3)
	*/
	rt_raster_set_offsets(rast2, 0, 1);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains_properly(rast1, 0, rast2, 0));

	/*
		rast2

		(-1, 1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(1, 3)
	*/
	rt_raster_set_offsets(rast2, -1, 1);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains_properly(rast1, 0, rast2, 0));

	/*
		rast2

		(0.1, 0.1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(0.9, 0.9)
	*/
	rt_raster_set_offsets(rast2, 0.1, 0.1);
	rt_raster_set_scale(rast2, 0.4, 0.4);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	CU_ASSERT(rt_raster_contains_properly(rast1, 0, rast2, 0));

	/*
		rast2

		(-0.1, 0.1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(0.9, 0.9)
	*/
	rt_raster_set_offsets(rast2, -0.1, 0.1);

	CU_ASSERT(rt_raster_contains_properly(rast1, 0, rast2, 0));

	cu_free_raster(rast2);

	/*
		rast2

		(0, 0)
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
									(3, 3)
	*/
	rast2 = rt_raster_new(3, 3);
	CU_ASSERT(rast2 != NULL);
	rt_raster_set_scale(rast2, 1, 1);

	band2 = cu_add_band(rast2, PT_8BUI, 1, 0);
	CU_ASSERT(band2 != NULL);
	rt_band_set_nodata(band2, 0, NULL);
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 2, 1, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 1, NULL);
	rt_band_set_pixel(band2, 2, 2, 1, NULL);

	rt_band_get_nodata(band2, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0., DBL_EPSILON);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains_properly(rast1, 0, rast2, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
									(1, 1)
	*/
	rt_raster_set_offsets(rast2, -2, -2);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 2, 1, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 1, NULL);
	rt_band_set_pixel(band2, 2, 2, 1, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains_properly(rast1, 0, rast2, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|0|1|1|
						+-+-+-+
						|1|0|1|
						+-+-+-+
						|1|1|0|
						+-+-+-+
									(1, 1)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 2, 1, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 1, NULL);
	rt_band_set_pixel(band2, 2, 2, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains_properly(rast1, 0, rast2, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|0|1|1|
						+-+-+-+
						|1|0|0|
						+-+-+-+
						|1|0|0|
						+-+-+-+
									(1, 1)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 2, 0, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 0, NULL);
	rt_band_set_pixel(band2, 2, 2, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains_properly(rast1, 0, rast2, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|0|1|0|
						+-+-+-+
						|1|0|0|
						+-+-+-+
						|0|0|0|
						+-+-+-+
									(1, 1)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 0, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 2, 0, NULL);
	rt_band_set_pixel(band2, 2, 0, 0, NULL);
	rt_band_set_pixel(band2, 2, 1, 0, NULL);
	rt_band_set_pixel(band2, 2, 2, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains_properly(rast1, 0, rast2, 0));

	cu_free_raster(rast2);

	/* skew tests */
	/* rast2 (skewed by -0.5, 0.5) */
	rast2 = rt_raster_new(3, 3);
	CU_ASSERT(rast2 != NULL);
	rt_raster_set_scale(rast2, 1, 1);
	rt_raster_set_skews(rast2, -0.5, 0.5);

	band2 = cu_add_band(rast2, PT_8BUI, 1, 0);
	CU_ASSERT(band2 != NULL);
	rt_band_set_nodata(band2, 0, NULL);
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 2, NULL);
	rt_band_set_pixel(band2, 0, 2, 3, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 2, NULL);
	rt_band_set_pixel(band2, 1, 2, 3, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 2, NULL);
	rt_band_set_pixel(band2, 2, 2, 3, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains_properly(rast1, 0, rast2, 0));

	/* rast2 (skewed by -1, 1) */
	rt_raster_set_skews(rast2, -1, 1);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains_properly(rast1, 0, rast2, 0));

	/* rast2 (skewed by 1, -1) */
	rt_raster_set_skews(rast2, 1, -1);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_contains_properly(rast1, 0, rast2, 0));

	cu_free_raster(rast2);
	cu_free_raster(rast1);
}

static void
test_raster_geos_covers(void)
{
	rt_raster rast1;
	rt_raster rast2;
	rt_band band1;
	rt_band band2;
	double nodata;

	/*
		rast1

		(-1, -1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(1, 1)
	*/
	rast1 = rt_raster_new(2, 2);
	CU_ASSERT(rast1 != NULL);
	rt_raster_set_scale(rast1, 1, 1);
	rt_raster_set_offsets(rast1, -1, -1);

	band1 = cu_add_band(rast1, PT_8BUI, 1, 0);
	CU_ASSERT(band1 != NULL);
	rt_band_set_nodata(band1, 0, NULL);
	rt_band_set_pixel(band1, 0, 0, 1, NULL);
	rt_band_set_pixel(band1, 0, 1, 1, NULL);
	rt_band_set_pixel(band1, 1, 0, 1, NULL);
	rt_band_set_pixel(band1, 1, 1, 1, NULL);

	rt_band_get_nodata(band1, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0., DBL_EPSILON);

	CU_ASSERT(rt_raster_covers(rast1, 0, rast1, 0));

	/*
		rast2

		(0, 0)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(2, 2)
	*/
	rast2 = rt_raster_new(2, 2);
	CU_ASSERT(rast2 != NULL);
	rt_raster_set_scale(rast2, 1, 1);

	band2 = cu_add_band(rast2, PT_8BUI, 1, 0);
	CU_ASSERT(band2 != NULL);
	rt_band_set_nodata(band2, 0, NULL);
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	rt_band_get_nodata(band2, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0., DBL_EPSILON);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_covers(rast1, 0, rast2, 0));

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_covers(rast1, -1, rast2, -1));

	/*
		rast2

		(0, 0)
						+-+-+
						|0|1|
						+-+-+
						|1|1|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_covers(rast1, 0, rast2, 0));

	/*
		rast2

		(0, 0)
						+-+-+
						|1|0|
						+-+-+
						|1|1|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_covers(rast1, 0, rast2, 0));

	/*
		rast2

		(0, 0)
						+-+-+
						|0|0|
						+-+-+
						|0|1|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 1, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_covers(rast1, 0, rast2, 0));

	/*
		rast2

		(0, 0)
						+-+-+
						|0|0|
						+-+-+
						|0|0|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 1, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_covers(rast1, 0, rast2, 0));

	/*
		rast2

		(2, 0)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(4, 2)
	*/
	rt_raster_set_offsets(rast2, 2, 0);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_covers(rast1, 0, rast2, 0));

	/*
		rast2

		(0, 1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(2, 3)
	*/
	rt_raster_set_offsets(rast2, 0, 1);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_covers(rast1, 0, rast2, 0));

	/*
		rast2

		(-1, 1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(1, 3)
	*/
	rt_raster_set_offsets(rast2, -1, 1);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_covers(rast1, 0, rast2, 0));

	/*
		rast2

		(0.1, 0.1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(0.9, 0.9)
	*/
	rt_raster_set_offsets(rast2, 0.1, 0.1);
	rt_raster_set_scale(rast2, 0.4, 0.4);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	CU_ASSERT(rt_raster_covers(rast1, 0, rast2, 0));

	/*
		rast2

		(-0.1, 0.1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(0.9, 0.9)
	*/
	rt_raster_set_offsets(rast2, -0.1, 0.1);

	CU_ASSERT(rt_raster_covers(rast1, 0, rast2, 0));

	cu_free_raster(rast2);

	/*
		rast2

		(0, 0)
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
									(3, 3)
	*/
	rast2 = rt_raster_new(3, 3);
	CU_ASSERT(rast2 != NULL);
	rt_raster_set_scale(rast2, 1, 1);

	band2 = cu_add_band(rast2, PT_8BUI, 1, 0);
	CU_ASSERT(band2 != NULL);
	rt_band_set_nodata(band2, 0, NULL);
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 2, 1, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 1, NULL);
	rt_band_set_pixel(band2, 2, 2, 1, NULL);

	rt_band_get_nodata(band2, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0., DBL_EPSILON);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_covers(rast1, 0, rast2, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
									(1, 1)
	*/
	rt_raster_set_offsets(rast2, -2, -2);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 2, 1, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 1, NULL);
	rt_band_set_pixel(band2, 2, 2, 1, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_covers(rast1, 0, rast2, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|0|1|1|
						+-+-+-+
						|1|0|1|
						+-+-+-+
						|1|1|0|
						+-+-+-+
									(1, 1)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 2, 1, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 1, NULL);
	rt_band_set_pixel(band2, 2, 2, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_covers(rast1, 0, rast2, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|0|1|1|
						+-+-+-+
						|1|0|0|
						+-+-+-+
						|1|0|0|
						+-+-+-+
									(1, 1)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 2, 0, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 0, NULL);
	rt_band_set_pixel(band2, 2, 2, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_covers(rast1, 0, rast2, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|0|1|0|
						+-+-+-+
						|1|0|0|
						+-+-+-+
						|0|0|0|
						+-+-+-+
									(1, 1)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 0, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 2, 0, NULL);
	rt_band_set_pixel(band2, 2, 0, 0, NULL);
	rt_band_set_pixel(band2, 2, 1, 0, NULL);
	rt_band_set_pixel(band2, 2, 2, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_covers(rast1, 0, rast2, 0));

	cu_free_raster(rast2);

	/* skew tests */
	/* rast2 (skewed by -0.5, 0.5) */
	rast2 = rt_raster_new(3, 3);
	CU_ASSERT(rast2 != NULL);
	rt_raster_set_scale(rast2, 1, 1);
	rt_raster_set_skews(rast2, -0.5, 0.5);

	band2 = cu_add_band(rast2, PT_8BUI, 1, 0);
	CU_ASSERT(band2 != NULL);
	rt_band_set_nodata(band2, 0, NULL);
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 2, NULL);
	rt_band_set_pixel(band2, 0, 2, 3, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 2, NULL);
	rt_band_set_pixel(band2, 1, 2, 3, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 2, NULL);
	rt_band_set_pixel(band2, 2, 2, 3, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_covers(rast1, 0, rast2, 0));

	/* rast2 (skewed by -1, 1) */
	rt_raster_set_skews(rast2, -1, 1);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_covers(rast1, 0, rast2, 0));

	/* rast2 (skewed by 1, -1) */
	rt_raster_set_skews(rast2, 1, -1);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_covers(rast1, 0, rast2, 0));

	cu_free_raster(rast2);
	cu_free_raster(rast1);
}

static void
test_raster_geos_covered_by(void)
{
	rt_raster rast1;
	rt_raster rast2;
	rt_band band1;
	rt_band band2;
	double nodata;

	/*
		rast1

		(-1, -1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(1, 1)
	*/
	rast1 = rt_raster_new(2, 2);
	CU_ASSERT(rast1 != NULL);
	rt_raster_set_scale(rast1, 1, 1);
	rt_raster_set_offsets(rast1, -1, -1);

	band1 = cu_add_band(rast1, PT_8BUI, 1, 0);
	CU_ASSERT(band1 != NULL);
	rt_band_set_nodata(band1, 0, NULL);
	rt_band_set_pixel(band1, 0, 0, 1, NULL);
	rt_band_set_pixel(band1, 0, 1, 1, NULL);
	rt_band_set_pixel(band1, 1, 0, 1, NULL);
	rt_band_set_pixel(band1, 1, 1, 1, NULL);

	rt_band_get_nodata(band1, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0., DBL_EPSILON);

	CU_ASSERT(rt_raster_coveredby(rast1, 0, rast1, 0));

	/*
		rast2

		(0, 0)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(2, 2)
	*/
	rast2 = rt_raster_new(2, 2);
	CU_ASSERT(rast2 != NULL);
	rt_raster_set_scale(rast2, 1, 1);

	band2 = cu_add_band(rast2, PT_8BUI, 1, 0);
	CU_ASSERT(band2 != NULL);
	rt_band_set_nodata(band2, 0, NULL);
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	rt_band_get_nodata(band2, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0., DBL_EPSILON);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_coveredby(rast2, 0, rast1, 0));

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_coveredby(rast2, -1, rast1, -1));

	/*
		rast2

		(0, 0)
						+-+-+
						|0|1|
						+-+-+
						|1|1|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_coveredby(rast2, 0, rast1, 0));

	/*
		rast2

		(0, 0)
						+-+-+
						|1|0|
						+-+-+
						|1|1|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_coveredby(rast2, 0, rast1, 0));

	/*
		rast2

		(0, 0)
						+-+-+
						|0|0|
						+-+-+
						|0|1|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 1, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_coveredby(rast2, 0, rast1, 0));

	/*
		rast2

		(0, 0)
						+-+-+
						|0|0|
						+-+-+
						|0|0|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 1, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_coveredby(rast2, 0, rast1, 0));

	/*
		rast2

		(2, 0)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(4, 2)
	*/
	rt_raster_set_offsets(rast2, 2, 0);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_coveredby(rast2, 0, rast1, 0));

	/*
		rast2

		(0, 1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(2, 3)
	*/
	rt_raster_set_offsets(rast2, 0, 1);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_coveredby(rast2, 0, rast1, 0));

	/*
		rast2

		(-1, 1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(1, 3)
	*/
	rt_raster_set_offsets(rast2, -1, 1);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_coveredby(rast2, 0, rast1, 0));

	/*
		rast2

		(0.1, 0.1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(0.9, 0.9)
	*/
	rt_raster_set_offsets(rast2, 0.1, 0.1);
	rt_raster_set_scale(rast2, 0.4, 0.4);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	CU_ASSERT(rt_raster_coveredby(rast2, 0, rast1, 0));

	/*
		rast2

		(-0.1, 0.1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(0.9, 0.9)
	*/
	rt_raster_set_offsets(rast2, -0.1, 0.1);

	CU_ASSERT(rt_raster_coveredby(rast2, 0, rast1, 0));

	cu_free_raster(rast2);

	/*
		rast2

		(0, 0)
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
									(3, 3)
	*/
	rast2 = rt_raster_new(3, 3);
	CU_ASSERT(rast2 != NULL);
	rt_raster_set_scale(rast2, 1, 1);

	band2 = cu_add_band(rast2, PT_8BUI, 1, 0);
	CU_ASSERT(band2 != NULL);
	rt_band_set_nodata(band2, 0, NULL);
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 2, 1, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 1, NULL);
	rt_band_set_pixel(band2, 2, 2, 1, NULL);

	rt_band_get_nodata(band2, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0., DBL_EPSILON);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_coveredby(rast2, 0, rast1, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
									(1, 1)
	*/
	rt_raster_set_offsets(rast2, -2, -2);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 2, 1, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 1, NULL);
	rt_band_set_pixel(band2, 2, 2, 1, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_coveredby(rast2, 0, rast1, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|0|1|1|
						+-+-+-+
						|1|0|1|
						+-+-+-+
						|1|1|0|
						+-+-+-+
									(1, 1)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 2, 1, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 1, NULL);
	rt_band_set_pixel(band2, 2, 2, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_coveredby(rast2, 0, rast1, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|0|1|1|
						+-+-+-+
						|1|0|0|
						+-+-+-+
						|1|0|0|
						+-+-+-+
									(1, 1)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 2, 0, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 0, NULL);
	rt_band_set_pixel(band2, 2, 2, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_coveredby(rast2, 0, rast1, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|0|1|0|
						+-+-+-+
						|1|0|0|
						+-+-+-+
						|0|0|0|
						+-+-+-+
									(1, 1)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 0, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 2, 0, NULL);
	rt_band_set_pixel(band2, 2, 0, 0, NULL);
	rt_band_set_pixel(band2, 2, 1, 0, NULL);
	rt_band_set_pixel(band2, 2, 2, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_coveredby(rast2, 0, rast1, 0));

	cu_free_raster(rast2);

	/* skew tests */
	/* rast2 (skewed by -0.5, 0.5) */
	rast2 = rt_raster_new(3, 3);
	CU_ASSERT(rast2 != NULL);
	rt_raster_set_scale(rast2, 1, 1);
	rt_raster_set_skews(rast2, -0.5, 0.5);

	band2 = cu_add_band(rast2, PT_8BUI, 1, 0);
	CU_ASSERT(band2 != NULL);
	rt_band_set_nodata(band2, 0, NULL);
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 2, NULL);
	rt_band_set_pixel(band2, 0, 2, 3, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 2, NULL);
	rt_band_set_pixel(band2, 1, 2, 3, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 2, NULL);
	rt_band_set_pixel(band2, 2, 2, 3, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_coveredby(rast2, 0, rast1, 0));

	/* rast2 (skewed by -1, 1) */
	rt_raster_set_skews(rast2, -1, 1);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_coveredby(rast2, 0, rast1, 0));

	/* rast2 (skewed by 1, -1) */
	rt_raster_set_skews(rast2, 1, -1);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_coveredby(rast2, 0, rast1, 0));

	cu_free_raster(rast2);
	cu_free_raster(rast1);
}

static void
test_raster_within_distance(void)
{
	rt_raster rast1;
	rt_raster rast2;
	rt_band band1;
	rt_band band2;
	double nodata;

	/*
		rast1

		(-1, -1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(1, 1)
	*/
	rast1 = rt_raster_new(2, 2);
	CU_ASSERT(rast1 != NULL);
	rt_raster_set_scale(rast1, 1, 1);
	rt_raster_set_offsets(rast1, -1, -1);

	band1 = cu_add_band(rast1, PT_8BUI, 1, 0);
	CU_ASSERT(band1 != NULL);
	rt_band_set_nodata(band1, 0, NULL);
	rt_band_set_pixel(band1, 0, 0, 1, NULL);
	rt_band_set_pixel(band1, 0, 1, 1, NULL);
	rt_band_set_pixel(band1, 1, 0, 1, NULL);
	rt_band_set_pixel(band1, 1, 1, 1, NULL);

	rt_band_get_nodata(band1, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0., DBL_EPSILON);

	CU_ASSERT(rt_raster_within_distance(rast1, 0, rast1, 0, 0.));

	cu_error_msg_reset();
	CU_ASSERT(!rt_raster_within_distance(rast1, 0, rast1, 0, -1.));
	CU_ASSERT_STRING_EQUAL(cu_error_msg, "rt_raster_distance_within: Distance cannot be less than zero");
	cu_error_msg_reset();

	/*
		rast2

		(0, 0)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(2, 2)
	*/
	rast2 = rt_raster_new(2, 2);
	CU_ASSERT(rast2 != NULL);
	rt_raster_set_scale(rast2, 1, 1);

	band2 = cu_add_band(rast2, PT_8BUI, 1, 0);
	CU_ASSERT(band2 != NULL);
	rt_band_set_nodata(band2, 0, NULL);
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	rt_band_get_nodata(band2, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0., DBL_EPSILON);

	CU_ASSERT(rt_raster_within_distance(rast1, 0, rast2, 0, 0.));

	CU_ASSERT(rt_raster_within_distance(rast1, 0, rast2, 0, 1.));

	CU_ASSERT(rt_raster_within_distance(rast1, -1, rast2, -1, 2.));

	/*
		rast2

		(0, 0)
						+-+-+
						|0|1|
						+-+-+
						|1|1|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);

	CU_ASSERT(rt_raster_within_distance(rast1, 0, rast2, 0, 0.));

	/*
		rast2

		(0, 0)
						+-+-+
						|1|0|
						+-+-+
						|1|1|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 0, NULL);

	CU_ASSERT(rt_raster_within_distance(rast1, 0, rast2, 0, 0.));

	/*
		rast2

		(0, 0)
						+-+-+
						|0|0|
						+-+-+
						|0|1|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 1, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 0, NULL);

	CU_ASSERT(rt_raster_within_distance(rast1, 0, rast2, 0, 0));

	/*
		rast2

		(0, 0)
						+-+-+
						|0|0|
						+-+-+
						|0|0|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 1, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_within_distance(rast1, 0, rast2, 0, 0));

	/*
		rast2

		(2, 0)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(4, 2)
	*/
	rt_raster_set_offsets(rast2, 2, 0);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_within_distance(rast1, 0, rast2, 0, 0));

	CU_ASSERT(rt_raster_within_distance(rast1, 0, rast2, 0, 1.1));

	/*
		rast2

		(0.1, 0.1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(0.9, 0.9)
	*/
	rt_raster_set_offsets(rast2, 0.1, 0.1);
	rt_raster_set_scale(rast2, 0.4, 0.4);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	CU_ASSERT(rt_raster_within_distance(rast1, 0, rast2, 0, 0));

	/*
		rast2

		(-0.1, 0.1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(0.9, 0.9)
	*/
	rt_raster_set_offsets(rast2, -0.1, 0.1);

	CU_ASSERT(rt_raster_within_distance(rast1, 0, rast2, 0, 0));

	cu_free_raster(rast2);

	/*
		rast2

		(0, 0)
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
									(3, 3)
	*/
	rast2 = rt_raster_new(3, 3);
	CU_ASSERT(rast2 != NULL);
	rt_raster_set_scale(rast2, 1, 1);

	band2 = cu_add_band(rast2, PT_8BUI, 1, 0);
	CU_ASSERT(band2 != NULL);
	rt_band_set_nodata(band2, 0, NULL);
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 2, 1, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 1, NULL);
	rt_band_set_pixel(band2, 2, 2, 1, NULL);

	rt_band_get_nodata(band2, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0., DBL_EPSILON);

	CU_ASSERT(rt_raster_within_distance(rast1, 0, rast2, 0, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
									(1, 1)
	*/
	rt_raster_set_offsets(rast2, -2, -2);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 2, 1, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 1, NULL);
	rt_band_set_pixel(band2, 2, 2, 1, NULL);

	CU_ASSERT(rt_raster_within_distance(rast1, 0, rast2, 0, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|0|1|1|
						+-+-+-+
						|1|0|1|
						+-+-+-+
						|1|1|0|
						+-+-+-+
									(1, 1)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 2, 1, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 1, NULL);
	rt_band_set_pixel(band2, 2, 2, 0, NULL);

	CU_ASSERT(rt_raster_within_distance(rast1, 0, rast2, 0, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|0|1|1|
						+-+-+-+
						|1|0|0|
						+-+-+-+
						|1|0|0|
						+-+-+-+
									(1, 1)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 2, 0, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 0, NULL);
	rt_band_set_pixel(band2, 2, 2, 0, NULL);

	CU_ASSERT(rt_raster_within_distance(rast1, 0, rast2, 0, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|0|1|0|
						+-+-+-+
						|1|0|0|
						+-+-+-+
						|0|0|0|
						+-+-+-+
									(1, 1)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 0, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 2, 0, NULL);
	rt_band_set_pixel(band2, 2, 0, 0, NULL);
	rt_band_set_pixel(band2, 2, 1, 0, NULL);
	rt_band_set_pixel(band2, 2, 2, 0, NULL);

	CU_ASSERT(rt_raster_within_distance(rast1, 0, rast2, 0, 0));

	/*
		rast2

		(-10, -1)
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
									(-7, 2)
	*/
	rt_raster_set_offsets(rast2, -10, -1);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 2, 1, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 1, NULL);
	rt_band_set_pixel(band2, 2, 2, 1, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_within_distance(rast1, 0, rast2, 0, 5));

	CU_ASSERT(rt_raster_within_distance(rast1, 0, rast2, 0, 6));

	cu_free_raster(rast2);

	/* skew tests */
	/* rast2 (skewed by -0.5, 0.5) */
	rast2 = rt_raster_new(3, 3);
	CU_ASSERT(rast2 != NULL);
	rt_raster_set_scale(rast2, 1, 1);
	rt_raster_set_skews(rast2, -0.5, 0.5);

	band2 = cu_add_band(rast2, PT_8BUI, 1, 0);
	CU_ASSERT(band2 != NULL);
	rt_band_set_nodata(band2, 0, NULL);
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 2, NULL);
	rt_band_set_pixel(band2, 0, 2, 3, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 2, NULL);
	rt_band_set_pixel(band2, 1, 2, 3, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 2, NULL);
	rt_band_set_pixel(band2, 2, 2, 3, NULL);

	CU_ASSERT(rt_raster_within_distance(rast1, 0, rast2, 0, 0));

	/* rast2 (skewed by -1, 1) */
	rt_raster_set_skews(rast2, -1, 1);

	CU_ASSERT(rt_raster_within_distance(rast1, 0, rast2, 0, 0));

	/* rast2 (skewed by 1, -1) */
	rt_raster_set_skews(rast2, 1, -1);

	CU_ASSERT(rt_raster_within_distance(rast1, 0, rast2, 0, 0));

	cu_free_raster(rast2);
	cu_free_raster(rast1);
}

static void
test_raster_fully_within_distance(void)
{
	rt_raster rast1;
	rt_raster rast2;
	rt_band band1;
	rt_band band2;
	double nodata;

	/*
		rast1

		(-1, -1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(1, 1)
	*/
	rast1 = rt_raster_new(2, 2);
	CU_ASSERT(rast1 != NULL);
	rt_raster_set_scale(rast1, 1, 1);
	rt_raster_set_offsets(rast1, -1, -1);

	band1 = cu_add_band(rast1, PT_8BUI, 1, 0);
	CU_ASSERT(band1 != NULL);
	rt_band_set_nodata(band1, 0, NULL);
	rt_band_set_pixel(band1, 0, 0, 1, NULL);
	rt_band_set_pixel(band1, 0, 1, 1, NULL);
	rt_band_set_pixel(band1, 1, 0, 1, NULL);
	rt_band_set_pixel(band1, 1, 1, 1, NULL);

	rt_band_get_nodata(band1, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0., DBL_EPSILON);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_fully_within_distance(rast1, 0, rast1, 0, 0.));

	cu_error_msg_reset();
	CU_ASSERT(!rt_raster_fully_within_distance(rast1, 0, rast1, 0, -1.));
	CU_ASSERT_STRING_EQUAL(cu_error_msg, "rt_raster_fully_within_distance: Distance cannot be less than zero");
	cu_error_msg_reset();

	/*
		rast2

		(0, 0)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(2, 2)
	*/
	rast2 = rt_raster_new(2, 2);
	CU_ASSERT(rast2 != NULL);
	rt_raster_set_scale(rast2, 1, 1);

	band2 = cu_add_band(rast2, PT_8BUI, 1, 0);
	CU_ASSERT(band2 != NULL);
	rt_band_set_nodata(band2, 0, NULL);
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	rt_band_get_nodata(band2, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0., DBL_EPSILON);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_fully_within_distance(rast1, 0, rast2, 0, 0.));

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_fully_within_distance(rast1, 0, rast2, 0, 1.));

	CU_ASSERT(rt_raster_fully_within_distance(rast1, -1, rast2, -1, 5.));

	/*
		rast2

		(0, 0)
						+-+-+
						|0|1|
						+-+-+
						|1|1|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_fully_within_distance(rast1, 0, rast2, 0, 2.));

	/*
		rast2

		(0, 0)
						+-+-+
						|1|0|
						+-+-+
						|1|1|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 0, NULL);

	CU_ASSERT(rt_raster_fully_within_distance(rast1, 0, rast2, 0, 5.));

	/*
		rast2

		(0, 0)
						+-+-+
						|0|0|
						+-+-+
						|0|1|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 1, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 0, NULL);

	CU_ASSERT(rt_raster_fully_within_distance(rast1, 0, rast2, 0, 5));

	/*
		rast2

		(0, 0)
						+-+-+
						|0|0|
						+-+-+
						|0|0|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 1, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_fully_within_distance(rast1, 0, rast2, 0, 10));

	/*
		rast2

		(2, 0)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(4, 2)
	*/
	rt_raster_set_offsets(rast2, 2, 0);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_fully_within_distance(rast1, 0, rast2, 0, 0));

	CU_ASSERT(rt_raster_fully_within_distance(rast1, 0, rast2, 0, 5.9));

	/*
		rast2

		(0.1, 0.1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(0.9, 0.9)
	*/
	rt_raster_set_offsets(rast2, 0.1, 0.1);
	rt_raster_set_scale(rast2, 0.4, 0.4);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	CU_ASSERT(rt_raster_fully_within_distance(rast1, 0, rast2, 0, 3));

	/*
		rast2

		(-0.1, 0.1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(0.9, 0.9)
	*/
	rt_raster_set_offsets(rast2, -0.1, 0.1);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_fully_within_distance(rast1, 0, rast2, 0, 2));

	cu_free_raster(rast2);

	/*
		rast2

		(0, 0)
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
									(3, 3)
	*/
	rast2 = rt_raster_new(3, 3);
	CU_ASSERT(rast2 != NULL);
	rt_raster_set_scale(rast2, 1, 1);

	band2 = cu_add_band(rast2, PT_8BUI, 1, 0);
	CU_ASSERT(band2 != NULL);
	rt_band_set_nodata(band2, 0, NULL);
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 2, 1, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 1, NULL);
	rt_band_set_pixel(band2, 2, 2, 1, NULL);

	rt_band_get_nodata(band2, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0., DBL_EPSILON);

	CU_ASSERT(rt_raster_fully_within_distance(rast1, 0, rast2, 0, 6));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
									(1, 1)
	*/
	rt_raster_set_offsets(rast2, -2, -2);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 2, 1, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 1, NULL);
	rt_band_set_pixel(band2, 2, 2, 1, NULL);

	CU_ASSERT(rt_raster_fully_within_distance(rast1, 0, rast2, 0, 4.25));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|0|1|1|
						+-+-+-+
						|1|0|1|
						+-+-+-+
						|1|1|0|
						+-+-+-+
									(1, 1)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 2, 1, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 1, NULL);
	rt_band_set_pixel(band2, 2, 2, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_fully_within_distance(rast1, 0, rast2, 0, 3.5));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|0|1|1|
						+-+-+-+
						|1|0|0|
						+-+-+-+
						|1|0|0|
						+-+-+-+
									(1, 1)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 2, 0, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 0, NULL);
	rt_band_set_pixel(band2, 2, 2, 0, NULL);

	CU_ASSERT(rt_raster_fully_within_distance(rast1, 0, rast2, 0, 3.65));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|0|1|0|
						+-+-+-+
						|1|0|0|
						+-+-+-+
						|0|0|0|
						+-+-+-+
									(1, 1)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 0, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 2, 0, NULL);
	rt_band_set_pixel(band2, 2, 0, 0, NULL);
	rt_band_set_pixel(band2, 2, 1, 0, NULL);
	rt_band_set_pixel(band2, 2, 2, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_fully_within_distance(rast1, 0, rast2, 0, 3.6));

	/*
		rast2

		(-10, -1)
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
									(-7, 2)
	*/
	rt_raster_set_offsets(rast2, -10, -1);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 2, 1, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 1, NULL);
	rt_band_set_pixel(band2, 2, 2, 1, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_fully_within_distance(rast1, 0, rast2, 0, 5));

	CU_ASSERT(rt_raster_fully_within_distance(rast1, 0, rast2, 0, 11.5));

	cu_free_raster(rast2);

	/* skew tests */
	/* rast2 (skewed by -0.5, 0.5) */
	rast2 = rt_raster_new(3, 3);
	CU_ASSERT(rast2 != NULL);
	rt_raster_set_scale(rast2, 1, 1);
	rt_raster_set_skews(rast2, -0.5, 0.5);

	band2 = cu_add_band(rast2, PT_8BUI, 1, 0);
	CU_ASSERT(band2 != NULL);
	rt_band_set_nodata(band2, 0, NULL);
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 2, NULL);
	rt_band_set_pixel(band2, 0, 2, 3, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 2, NULL);
	rt_band_set_pixel(band2, 1, 2, 3, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 2, NULL);
	rt_band_set_pixel(band2, 2, 2, 3, NULL);

	CU_ASSERT(rt_raster_fully_within_distance(rast1, 0, rast2, 0, 6.1));

	/* rast2 (skewed by -1, 1) */
	rt_raster_set_skews(rast2, -1, 1);

	CU_ASSERT(rt_raster_fully_within_distance(rast1, 0, rast2, 0, 7.1));

	/* rast2 (skewed by 1, -1) */
	rt_raster_set_skews(rast2, 1, -1);

	CU_ASSERT(rt_raster_fully_within_distance(rast1, 0, rast2, 0, 8));

	cu_free_raster(rast2);
	cu_free_raster(rast1);
}

static void
test_raster_intersects(void)
{
	rt_raster rast1;
	rt_raster rast2;
	rt_band band1;
	rt_band band2;
	double nodata;

	/*
		rast1

		(-1, -1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(1, 1)
	*/
	rast1 = rt_raster_new(2, 2);
	CU_ASSERT(rast1 != NULL);
	rt_raster_set_scale(rast1, 1, 1);
	rt_raster_set_offsets(rast1, -1, -1);

	band1 = cu_add_band(rast1, PT_8BUI, 1, 0);
	CU_ASSERT(band1 != NULL);
	rt_band_set_nodata(band1, 0, NULL);
	rt_band_set_pixel(band1, 0, 0, 1, NULL);
	rt_band_set_pixel(band1, 0, 1, 1, NULL);
	rt_band_set_pixel(band1, 1, 0, 1, NULL);
	rt_band_set_pixel(band1, 1, 1, 1, NULL);

	rt_band_get_nodata(band1, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0., DBL_EPSILON);

	/*
		rast2

		(0, 0)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(2, 2)
	*/
	rast2 = rt_raster_new(2, 2);
	CU_ASSERT(rast2 != NULL);
	rt_raster_set_scale(rast2, 1, 1);

	band2 = cu_add_band(rast2, PT_8BUI, 1, 0);
	CU_ASSERT(band2 != NULL);
	rt_band_set_nodata(band2, 0, NULL);
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	rt_band_get_nodata(band2, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0., DBL_EPSILON);

	CU_ASSERT(rt_raster_intersects(rast1, 0, rast2, 0));

	CU_ASSERT(rt_raster_intersects(rast1, -1, rast2, -1));

	/*
		rast2

		(0, 0)
						+-+-+
						|0|1|
						+-+-+
						|1|1|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);

	CU_ASSERT(rt_raster_intersects(rast1, 0, rast2, 0));

	/*
		rast2

		(0, 0)
						+-+-+
						|1|0|
						+-+-+
						|1|1|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 0, NULL);

	CU_ASSERT(rt_raster_intersects(rast1, 0, rast2, 0));

	/*
		rast2

		(0, 0)
						+-+-+
						|0|0|
						+-+-+
						|0|1|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 1, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 0, NULL);

	CU_ASSERT(rt_raster_intersects(rast1, 0, rast2, 0));

	/*
		rast2

		(0, 0)
						+-+-+
						|0|0|
						+-+-+
						|0|0|
						+-+-+
								(2, 2)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 1, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_intersects(rast1, 0, rast2, 0));

	/*
		rast2

		(2, 0)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(4, 2)
	*/
	rt_raster_set_offsets(rast2, 2, 0);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	CU_ASSERT_FALSE_NO_ERROR(rt_raster_intersects(rast1, 0, rast2, 0));

	/*
		rast2

		(0.1, 0.1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(0.9, 0.9)
	*/
	rt_raster_set_offsets(rast2, 0.1, 0.1);
	rt_raster_set_scale(rast2, 0.4, 0.4);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);

	CU_ASSERT(rt_raster_intersects(rast1, 0, rast2, 0));

	/*
		rast2

		(-0.1, 0.1)
						+-+-+
						|1|1|
						+-+-+
						|1|1|
						+-+-+
								(0.9, 0.9)
	*/
	rt_raster_set_offsets(rast2, -0.1, 0.1);

	CU_ASSERT(rt_raster_intersects(rast1, 0, rast2, 0));

	cu_free_raster(rast2);

	/*
		rast2

		(0, 0)
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
									(3, 3)
	*/
	rast2 = rt_raster_new(3, 3);
	CU_ASSERT(rast2 != NULL);
	rt_raster_set_scale(rast2, 1, 1);

	band2 = cu_add_band(rast2, PT_8BUI, 1, 0);
	CU_ASSERT(band2 != NULL);
	rt_band_set_nodata(band2, 0, NULL);
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 2, 1, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 1, NULL);
	rt_band_set_pixel(band2, 2, 2, 1, NULL);

	rt_band_get_nodata(band2, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0., DBL_EPSILON);

	CU_ASSERT(rt_raster_intersects(rast1, 0, rast2, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
						|1|1|1|
						+-+-+-+
									(1, 1)
	*/
	rt_raster_set_offsets(rast2, -2, -2);

	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 1, NULL);
	rt_band_set_pixel(band2, 1, 2, 1, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 1, NULL);
	rt_band_set_pixel(band2, 2, 2, 1, NULL);

	CU_ASSERT(rt_raster_intersects(rast1, 0, rast2, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|0|1|1|
						+-+-+-+
						|1|0|1|
						+-+-+-+
						|1|1|0|
						+-+-+-+
									(1, 1)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 2, 1, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 1, NULL);
	rt_band_set_pixel(band2, 2, 2, 0, NULL);

	CU_ASSERT(rt_raster_intersects(rast1, 0, rast2, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|0|1|1|
						+-+-+-+
						|1|0|0|
						+-+-+-+
						|1|0|0|
						+-+-+-+
									(1, 1)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 1, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 2, 0, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 0, NULL);
	rt_band_set_pixel(band2, 2, 2, 0, NULL);

	CU_ASSERT(rt_raster_intersects(rast1, 0, rast2, 0));

	/*
		rast2

		(-2, -2)
						+-+-+-+
						|0|1|0|
						+-+-+-+
						|1|0|0|
						+-+-+-+
						|0|0|0|
						+-+-+-+
									(1, 1)
	*/
	rt_band_set_pixel(band2, 0, 0, 0, NULL);
	rt_band_set_pixel(band2, 0, 1, 1, NULL);
	rt_band_set_pixel(band2, 0, 2, 0, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 0, NULL);
	rt_band_set_pixel(band2, 1, 2, 0, NULL);
	rt_band_set_pixel(band2, 2, 0, 0, NULL);
	rt_band_set_pixel(band2, 2, 1, 0, NULL);
	rt_band_set_pixel(band2, 2, 2, 0, NULL);

	CU_ASSERT(rt_raster_intersects(rast1, 0, rast2, 0));

	cu_free_raster(rast2);

	/* skew tests */
	/* rast2 (skewed by -0.5, 0.5) */
	rast2 = rt_raster_new(3, 3);
	CU_ASSERT(rast2 != NULL);
	rt_raster_set_scale(rast2, 1, 1);
	rt_raster_set_skews(rast2, -0.5, 0.5);

	band2 = cu_add_band(rast2, PT_8BUI, 1, 0);
	CU_ASSERT(band2 != NULL);
	rt_band_set_nodata(band2, 0, NULL);
	rt_band_set_pixel(band2, 0, 0, 1, NULL);
	rt_band_set_pixel(band2, 0, 1, 2, NULL);
	rt_band_set_pixel(band2, 0, 2, 3, NULL);
	rt_band_set_pixel(band2, 1, 0, 1, NULL);
	rt_band_set_pixel(band2, 1, 1, 2, NULL);
	rt_band_set_pixel(band2, 1, 2, 3, NULL);
	rt_band_set_pixel(band2, 2, 0, 1, NULL);
	rt_band_set_pixel(band2, 2, 1, 2, NULL);
	rt_band_set_pixel(band2, 2, 2, 3, NULL);

	CU_ASSERT(rt_raster_intersects(rast1, 0, rast2, 0));

	/* rast2 (skewed by -1, 1) */
	rt_raster_set_skews(rast2, -1, 1);

	CU_ASSERT(rt_raster_intersects(rast1, 0, rast2, 0));

	/* rast2 (skewed by 1, -1) */
	rt_raster_set_skews(rast2, 1, -1);

	CU_ASSERT(rt_raster_intersects(rast1, 0, rast2, 0));

	cu_free_raster(rast2);
	cu_free_raster(rast1);

	/* North-up small raster inside or touching large raster cells across NoData */
	{
		rt_raster small = rt_raster_new(1, 1);
		rt_raster large = rt_raster_new(1, 2);
		rt_band sband;
		rt_band lband;

		CU_ASSERT_PTR_NOT_NULL(small);
		CU_ASSERT_PTR_NOT_NULL(large);

		rt_raster_set_scale(small, 1, -1);
		rt_raster_set_offsets(small, 1, 10);
		sband = cu_add_band(small, PT_8BUI, 0, 0);
		CU_ASSERT_PTR_NOT_NULL(sband);
		rt_band_set_pixel(sband, 0, 0, 8, NULL);

		rt_raster_set_scale(large, 10, -10);
		rt_raster_set_offsets(large, 0, 20);
		lband = cu_add_band(large, PT_8BUI, 1, 0);
		CU_ASSERT_PTR_NOT_NULL(lband);
		rt_band_set_pixel(lband, 0, 0, 8, NULL);
		rt_band_set_pixel(lband, 0, 1, 0, NULL);

		/* Shared edge at y=10 with valid upper cell of large raster. */
		CU_ASSERT(rt_raster_intersects(small, 0, large, 0));
		CU_ASSERT(rt_raster_intersects(large, 0, small, 0));

		/* Gap at y=9.5 inside lower NoData cell must not intersect. */
		rt_raster_set_offsets(small, 1, 9.5);
		CU_ASSERT_FALSE_NO_ERROR(rt_raster_intersects(small, 0, large, 0));
		CU_ASSERT_FALSE_NO_ERROR(rt_raster_intersects(large, 0, small, 0));

		/* Overlap at y=10.5 with valid upper cell. */
		rt_raster_set_offsets(small, 1, 10.5);
		CU_ASSERT(rt_raster_intersects(small, 0, large, 0));
		CU_ASSERT(rt_raster_intersects(large, 0, small, 0));

		/* Unused NoData on small band must match the no-NoData band results. */
		rt_band_set_nodata(sband, 0, NULL);
		rt_raster_set_offsets(small, 1, 10);
		CU_ASSERT(rt_raster_intersects(small, 0, large, 0));
		CU_ASSERT(rt_raster_intersects(large, 0, small, 0));
		rt_raster_set_offsets(small, 1, 9.5);
		CU_ASSERT_FALSE_NO_ERROR(rt_raster_intersects(small, 0, large, 0));
		CU_ASSERT_FALSE_NO_ERROR(rt_raster_intersects(large, 0, small, 0));

		/* Corner contact at (0, 0) against valid lower-left cell. */
		rt_raster_set_offsets(small, -1, 0);
		rt_band_set_pixel(lband, 0, 1, 8, NULL);
		CU_ASSERT(rt_raster_intersects(small, 0, large, 0));
		CU_ASSERT(rt_raster_intersects(large, 0, small, 0));

		/* 90-degree rotated small raster touching along y=10. */
		rt_raster_set_scale(small, 0, 0);
		rt_raster_set_skews(small, 1, -1);
		rt_raster_set_offsets(small, 1, 10);
		rt_band_set_pixel(lband, 0, 1, 0, NULL);
		CU_ASSERT(rt_raster_intersects(small, 0, large, 0));
		CU_ASSERT(rt_raster_intersects(large, 0, small, 0));

		/* 1/16 gap inside lower NoData cell must not intersect. */
		rt_raster_set_scale(small, 1, -1);
		rt_raster_set_skews(small, 0, 0);
		rt_raster_set_offsets(small, 0, 9.9375);
		CU_ASSERT_FALSE_NO_ERROR(rt_raster_intersects(small, 0, large, 0));
		CU_ASSERT_FALSE_NO_ERROR(rt_raster_intersects(large, 0, small, 0));

		cu_free_raster(large);
		cu_free_raster(small);
	}

	/* Rotated/skewed overlaps, edges, corners, and sparse 12x12 inside 1x1 cell */
	{
		rt_raster a = rt_raster_new(1, 1);
		rt_raster b = rt_raster_new(1, 1);
		rt_raster sparse = rt_raster_new(12, 12);
		rt_band ab, bb, sb;

		CU_ASSERT_PTR_NOT_NULL(a);
		CU_ASSERT_PTR_NOT_NULL(b);
		CU_ASSERT_PTR_NOT_NULL(sparse);

		ab = cu_add_band(a, PT_8BUI, 0, 0);
		bb = cu_add_band(b, PT_8BUI, 0, 0);
		sb = cu_add_band(sparse, PT_8BUI, 1, 0);
		CU_ASSERT_PTR_NOT_NULL(ab);
		CU_ASSERT_PTR_NOT_NULL(bb);
		CU_ASSERT_PTR_NOT_NULL(sb);
		rt_band_set_pixel(ab, 0, 0, 7, NULL);
		rt_band_set_pixel(bb, 0, 0, 8, NULL);
		rt_band_set_pixel(sb, 5, 5, 1, NULL);

		/* rotated-area */
		rt_raster_set_offsets(a, -0.25, 1.0625);
		rt_raster_set_scale(a, 1, -1);
		rt_raster_set_skews(a, 0, 0);
		rt_raster_set_offsets(b, 0, 0);
		rt_raster_set_scale(b, 0.75, -0.75);
		rt_raster_set_skews(b, 1, 1);
		CU_ASSERT(rt_raster_intersects(a, 0, b, 0));
		CU_ASSERT(rt_raster_intersects(b, 0, a, 0));

		/* skew-edge */
		rt_raster_set_offsets(a, -1, 1);
		rt_raster_set_scale(a, 1, -1);
		rt_raster_set_skews(a, 2, -1);
		rt_raster_set_offsets(b, 0, 0);
		rt_raster_set_scale(b, 1, -1);
		rt_raster_set_skews(b, 2, -1);
		CU_ASSERT(rt_raster_intersects(a, 0, b, 0));
		CU_ASSERT(rt_raster_intersects(b, 0, a, 0));

		/* rotated-point */
		rt_raster_set_offsets(a, 0, 0);
		rt_raster_set_scale(a, 0, 0);
		rt_raster_set_skews(a, 1, 1);
		CU_ASSERT(rt_raster_intersects(a, 0, b, 0));
		CU_ASSERT(rt_raster_intersects(b, 0, a, 0));

		/* Repeat with unused NoData sentinel on both bands. */
		rt_band_set_nodata(ab, 0, NULL);
		rt_band_set_nodata(bb, 0, NULL);
		CU_ASSERT(rt_raster_intersects(a, 0, b, 0));
		CU_ASSERT(rt_raster_intersects(b, 0, a, 0));

		/* Sparse 12x12 with a single live cell inside 10x10 cell of b. */
		rt_raster_set_offsets(sparse, -1, 11);
		rt_raster_set_scale(sparse, 1, -1);
		rt_raster_set_offsets(b, 0, 10);
		rt_raster_set_scale(b, 10, -10);
		rt_raster_set_skews(b, 0, 0);
		CU_ASSERT(rt_raster_intersects(sparse, 0, b, 0));
		CU_ASSERT(rt_raster_intersects(b, 0, sparse, 0));

		cu_free_raster(sparse);
		cu_free_raster(b);
		cu_free_raster(a);
	}

	/* Large-origin exact SAT cancellation cases (rev3-cancel-product). */
	{
		const double scales[2] = {1e8, 1e12};
		const double dys[3] = {-2.0, -1.0, 0.0};
		const bool expected[3] = {false, false, true};

		for (uint32_t s = 0; s < 2; s++)
		{
			double n = scales[s];
			rt_raster a = rt_raster_new(1, 2);
			rt_raster b = rt_raster_new(1, 1);
			rt_band ab;
			rt_band bb;

			CU_ASSERT_PTR_NOT_NULL_FATAL(a);
			CU_ASSERT_PTR_NOT_NULL_FATAL(b);
			ab = cu_add_band(a, PT_8BUI, 1, 0);
			bb = cu_add_band(b, PT_8BUI, 1, 0);
			CU_ASSERT_PTR_NOT_NULL_FATAL(ab);
			CU_ASSERT_PTR_NOT_NULL_FATAL(bb);

			rt_raster_set_offsets(a, n, -n - 1.0);
			rt_raster_set_scale(a, n + 1.0, n + 1.0);
			rt_raster_set_skews(a, -n, n);
			rt_band_set_pixel(ab, 0, 1, 1, NULL);

			rt_raster_set_scale(b, 1.0, -1.0);
			rt_raster_set_skews(b, 0.0, 0.0);
			rt_band_set_pixel(bb, 0, 0, 1, NULL);

			for (uint32_t d = 0; d < 3; d++)
			{
				rt_raster_set_offsets(b, n, n + dys[d]);
				if (expected[d])
				{
					CU_ASSERT(rt_raster_intersects(a, 0, b, 0));
					CU_ASSERT(rt_raster_intersects(b, 0, a, 0));
				}
				else
				{
					CU_ASSERT_FALSE_NO_ERROR(rt_raster_intersects(a, 0, b, 0));
					CU_ASSERT_FALSE_NO_ERROR(rt_raster_intersects(b, 0, a, 0));
				}
			}

			cu_free_raster(b);
			cu_free_raster(a);
		}
	}

	/* Skewed sliver scanline clipping and LW_ON_INTERRUPT cancellation. */
	{
		const uint16_t n = 64;
		rt_raster sliver = rt_raster_new(n, 1);
		rt_raster grid = rt_raster_new(n, n);
		rt_band sb;
		rt_band gb;
		lwinterrupt_callback *previous_callback;

		CU_ASSERT_PTR_NOT_NULL_FATAL(sliver);
		CU_ASSERT_PTR_NOT_NULL_FATAL(grid);
		sb = cu_add_band(sliver, PT_8BUI, 1, 0);
		gb = cu_add_band(grid, PT_8BUI, 1, 0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(sb);
		CU_ASSERT_PTR_NOT_NULL_FATAL(gb);

		for (uint16_t c = 0; c < n; c++)
			rt_band_set_pixel(sb, c, 0, 1, NULL);
		rt_raster_set_offsets(sliver, 0.0, (double)n);
		rt_raster_set_scale(sliver, 1.0, -(double)n);
		rt_raster_set_skews(sliver, (double)n, 0.0);

		rt_raster_set_offsets(grid, 0.0, (double)n);
		rt_raster_set_scale(grid, 1.0, -1.0);
		rt_raster_set_skews(grid, 0.0, 0.0);
		rt_band_set_pixel(gb, 0, n - 1, 1, NULL);

		CU_ASSERT_FALSE_NO_ERROR(rt_raster_intersects(sliver, 0, grid, 0));
		CU_ASSERT_FALSE_NO_ERROR(rt_raster_intersects(grid, 0, sliver, 0));

		/* Put an intersecting live pixel at (n-1, 0) and interrupt before reaching it. */
		rt_band_set_pixel(gb, n - 1, 0, 1, NULL);
		CU_ASSERT(rt_raster_intersects(sliver, 0, grid, 0));

		intersects_interrupt_callback_count = 0;
		previous_callback = lwgeom_register_interrupt_callback(intersects_request_interrupt);
		CU_ASSERT_FALSE_NO_ERROR(rt_raster_intersects(sliver, 0, grid, 0));
		lwgeom_register_interrupt_callback(previous_callback);
		lwgeom_cancel_interrupt();
		CU_ASSERT(intersects_interrupt_callback_count >= 2);

		cu_free_raster(grid);
		cu_free_raster(sliver);
	}
}

static void
test_raster_same_alignment(void)
{
	rt_raster rast1;
	rt_raster rast2;
	bool aligned;
	char *reason;

	rast1 = rt_raster_new(2, 2);
	CU_ASSERT(rast1 != NULL);
	rt_raster_set_scale(rast1, 1, 1);

	rast2 = rt_raster_new(10, 10);
	CU_ASSERT(rast2 != NULL);
	rt_raster_set_scale(rast2, 1, 1);

	aligned = rt_raster_same_alignment(rast1, rast2, NULL);
	CU_ASSERT(aligned);

	rt_raster_set_scale(rast2, 0.1, 0.1);
	aligned = rt_raster_same_alignment(rast1, rast2, &reason);
	CU_ASSERT(!aligned);
	CU_ASSERT_STRING_EQUAL(reason, "The rasters have different scales on the X axis");
	rt_raster_set_scale(rast2, 1, 1);

	rt_raster_set_skews(rast2, -0.5, 0.5);
	aligned = rt_raster_same_alignment(rast1, rast2, &reason);
	CU_ASSERT(!aligned);
	CU_ASSERT_STRING_EQUAL(reason, "The rasters have different skews on the X axis");
	rt_raster_set_skews(rast2, 0, 0);

	rt_raster_set_offsets(rast2, 1, 1);
	aligned = rt_raster_same_alignment(rast1, rast2, NULL);
	CU_ASSERT(aligned);

	rt_raster_set_offsets(rast2, 2, 3);
	aligned = rt_raster_same_alignment(rast1, rast2, NULL);
	CU_ASSERT(aligned);

	rt_raster_set_offsets(rast2, 0.1, 0.1);
	aligned = rt_raster_same_alignment(rast1, rast2, &reason);
	CU_ASSERT(!aligned);
	CU_ASSERT_STRING_EQUAL(reason, "The rasters (pixel corner coordinates) are not aligned");

	rt_raster_set_srid(rast1, 4269);
	rt_raster_set_scale(rast1, 9.259259252584582e-05, -9.259259252584056e-05);
	rt_raster_set_skews(rast1, 0, 0);
	rt_raster_set_offsets(rast1, -95.63944444404353, 41.78759259228624);
	rt_raster_set_srid(rast2, 4269);
	rt_raster_set_scale(rast2, 9.259259260902374e-05, -9.259259252584056e-05);
	rt_raster_set_skews(rast2, 0, 0);
	rt_raster_set_offsets(rast2, -96.76907407407123, 41.991296295843085);

	aligned = rt_raster_same_alignment(rast1, rast2, &reason);
	CU_ASSERT(!aligned);
	CU_ASSERT_STRING_EQUAL(reason, "The rasters (pixel corner coordinates) are not aligned");
	aligned = rt_raster_same_alignment(rast2, rast1, &reason);
	CU_ASSERT(!aligned);
	CU_ASSERT_STRING_EQUAL(reason, "The rasters (pixel corner coordinates) are not aligned");

	rt_raster_set_srid(rast1, 0);
	rt_raster_set_scale(rast1, 1, 1);
	rt_raster_set_offsets(rast1, 0, 0);
	rt_raster_set_srid(rast2, 0);
	rt_raster_set_scale(rast2, 1 + 5e-8, 1);
	rt_raster_set_offsets(rast2, 100, 0);

	aligned = rt_raster_same_alignment(rast1, rast2, &reason);
	CU_ASSERT(!aligned);
	CU_ASSERT_STRING_EQUAL(reason, "The rasters (pixel corner coordinates) are not aligned");
	aligned = rt_raster_same_alignment(rast2, rast1, &reason);
	CU_ASSERT(!aligned);
	CU_ASSERT_STRING_EQUAL(reason, "The rasters (pixel corner coordinates) are not aligned");

	/* Singular geotransform must raise an error and leave reason NULL. */
	{
		double singular_gt[6] = {0, 1, 2, 0, 2, 4};
		double invertible_gt[6] = {0, -1, 2, 0, 2, 4};

		rt_raster_set_geotransform_matrix(rast1, singular_gt);
		rt_raster_set_geotransform_matrix(rast2, singular_gt);
		reason = "stale";
		cu_error_msg_reset();
		aligned = rt_raster_same_alignment(rast1, rast2, &reason);
		CU_ASSERT_FALSE(aligned);
		CU_ASSERT_PTR_NULL(reason);
		CU_ASSERT_STRING_EQUAL(
		    cu_error_msg,
		    "rt_raster_same_alignment: Could not get raster coordinates from spatial coordinates");

		/* Also catch singular rast1 when rast2 is invertible with opposite-sign scaleX. */
		rt_raster_set_geotransform_matrix(rast2, invertible_gt);
		reason = "stale";
		cu_error_msg_reset();
		aligned = rt_raster_same_alignment(rast1, rast2, &reason);
		CU_ASSERT_FALSE(aligned);
		CU_ASSERT_PTR_NULL(reason);
		CU_ASSERT_STRING_EQUAL(
		    cu_error_msg,
		    "rt_raster_same_alignment: Could not get raster coordinates from spatial coordinates");
		cu_error_msg_reset();
	}

	cu_free_raster(rast2);
	cu_free_raster(rast1);
}

/* register tests */
void spatial_relationship_suite_setup(void);
void
spatial_relationship_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("spatial_relationship", NULL, NULL);
	PG_ADD_TEST(suite, test_raster_geos_overlaps);
	PG_ADD_TEST(suite, test_raster_geos_touches);
	PG_ADD_TEST(suite, test_raster_geos_contains);
	PG_ADD_TEST(suite, test_raster_geos_contains_properly);
	PG_ADD_TEST(suite, test_raster_geos_covers);
	PG_ADD_TEST(suite, test_raster_geos_covered_by);
	PG_ADD_TEST(suite, test_raster_within_distance);
	PG_ADD_TEST(suite, test_raster_fully_within_distance);
	PG_ADD_TEST(suite, test_raster_intersects);
	PG_ADD_TEST(suite, test_raster_same_alignment);
}

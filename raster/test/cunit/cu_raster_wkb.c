/*
 * PostGIS Raster - Raster Types for PostGIS
 *
 * Copyright (C) 2012 Regents of the University of California
 *   <bkpark@ucdavis.edu>
 * Copyright (C) 2009  Sandro Santilli <strk@kbt.io>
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
#include <math.h>

static void test_raster_wkb(void) {
	/* will use default allocators and message handlers */
	rt_raster raster = NULL;
	const char *hexwkb = NULL;
	const char *out = NULL;
	uint32_t len = 0;
	int i = 0;

	/* ------------------------------------------------------ */
	/* No bands, 7x8 - little endian                          */
	/* ------------------------------------------------------ */

	hexwkb =
"01"               /* little endian (uint8 ndr) */
"0000"             /* version (uint16 0) */
"0000"             /* nBands (uint16 0) */
"000000000000F03F" /* scaleX (float64 1) */
"0000000000000040" /* scaleY (float64 2) */
"0000000000000840" /* ipX (float64 3) */
"0000000000001040" /* ipY (float64 4) */
"0000000000001440" /* skewX (float64 5) */
"0000000000001840" /* skewY (float64 6) */
"0A000000"         /* SRID (int32 10) */
"0700"             /* width (uint16 7) */
"0800"             /* height (uint16 8) */
	;

	raster = rt_raster_from_hexwkb(hexwkb, strlen(hexwkb));
	CU_ASSERT(raster != NULL);
	CU_ASSERT_EQUAL(rt_raster_get_num_bands(raster), 0);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_scale(raster), 1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_scale(raster), 2, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_offset(raster), 3, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_offset(raster), 4, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_skew(raster), 5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_skew(raster), 6, DBL_EPSILON);
	CU_ASSERT_EQUAL(rt_raster_get_srid(raster), 10);
	CU_ASSERT_EQUAL(rt_raster_get_width(raster), 7);
	CU_ASSERT_EQUAL(rt_raster_get_height(raster), 8);

	out  = rt_raster_to_hexwkb(raster, FALSE, &len);
/*
	printf(" in hexwkb len: %d\n", strlen(hexwkb));
	printf("out hexwkb len: %d\n", len);
	printf(" in hexwkb: %s\n", hexwkb);
	printf("out hexwkb: %s\n", out);
*/
	CU_ASSERT_EQUAL(len, strlen(hexwkb));
/* would depend on machine endian...
	CU_ASSERT_STRING_EQUAL(hexwkb, out);
*/
	free((/*no const*/ void*)out);

	{
		void *serialized;
		rt_raster rast2;

		serialized = rt_raster_serialize(raster);
		rast2 = rt_raster_deserialize(serialized, FALSE);

		cu_free_raster(rast2);
		free(serialized);
	}

	cu_free_raster(raster);

	/* ------------------------------------------------------ */
	/* No bands, 7x8 - big endian                             */
	/* ------------------------------------------------------ */

	hexwkb =
"00"               /* big endian (uint8 xdr) */
"0000"             /* version (uint16 0) */
"0000"             /* nBands (uint16 0) */
"3FF0000000000000" /* scaleX (float64 1) */
"4000000000000000" /* scaleY (float64 2) */
"4008000000000000" /* ipX (float64 3) */
"4010000000000000" /* ipY (float64 4) */
"4014000000000000" /* skewX (float64 5) */
"4018000000000000" /* skewY (float64 6) */
"0000000A"         /* SRID (int32 10) */
"0007"             /* width (uint16 7) */
"0008"             /* height (uint16 8) */
	;

	raster = rt_raster_from_hexwkb(hexwkb, strlen(hexwkb));
	CU_ASSERT(raster != NULL);
	CU_ASSERT_EQUAL(rt_raster_get_num_bands(raster), 0);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_scale(raster), 1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_scale(raster), 2, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_offset(raster), 3, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_offset(raster), 4, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_skew(raster), 5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_skew(raster), 6, DBL_EPSILON);
	CU_ASSERT_EQUAL(rt_raster_get_srid(raster), 10);
	CU_ASSERT_EQUAL(rt_raster_get_width(raster), 7);
	CU_ASSERT_EQUAL(rt_raster_get_height(raster), 8);

	out  = rt_raster_to_hexwkb(raster, FALSE, &len);
/*
	printf(" in hexwkb len: %u\n", (uint32_t) strlen(hexwkb));
	printf("out hexwkb len: %u\n", len);
	printf(" in hexwkb: %s\n", hexwkb);
	printf("out hexwkb: %s\n", out);
*/
	CU_ASSERT_EQUAL(len, strlen(hexwkb));
/* would depend on machine endian...
	CU_ASSERT_STRING_EQUAL(hexwkb, out);
*/

	cu_free_raster(raster);
	free((/*no const*/ void*)out);

	/* ------------------------------------------------------ */
	/* 1x1, little endian, band0(1bb)                         */
	/* ------------------------------------------------------ */

	hexwkb =
"01"               /* little endian (uint8 ndr) */
"0000"             /* version (uint16 0) */
"0100"             /* nBands (uint16 1) */
"000000000000F03F" /* scaleX (float64 1) */
"0000000000000040" /* scaleY (float64 2) */
"0000000000000840" /* ipX (float64 3) */
"0000000000001040" /* ipY (float64 4) */
"0000000000001440" /* skewX (float64 5) */
"0000000000001840" /* skewY (float64 6) */
"0A000000"         /* SRID (int32 10) */
"0100"             /* width (uint16 1) */
"0100"             /* height (uint16 1) */
"40"               /* First band type (1BB, in memory, hasnodata) */
"00"               /* nodata value (0) */
"01"               /* pix(0,0) == 1 */
	;

	raster = rt_raster_from_hexwkb(hexwkb, strlen(hexwkb));
	CU_ASSERT(raster != NULL);
	CU_ASSERT_EQUAL(rt_raster_get_num_bands(raster), 1);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_scale(raster), 1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_scale(raster), 2, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_offset(raster), 3, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_offset(raster), 4, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_skew(raster), 5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_skew(raster), 6, DBL_EPSILON);
	CU_ASSERT_EQUAL(rt_raster_get_srid(raster), 10);
	CU_ASSERT_EQUAL(rt_raster_get_width(raster), 1);
	CU_ASSERT_EQUAL(rt_raster_get_height(raster), 1);
	{
		double val;
		rt_band band = rt_raster_get_band(raster, 0);
		CU_ASSERT(band != NULL);
		CU_ASSERT_EQUAL(rt_band_get_pixtype(band), PT_1BB);
		CU_ASSERT(!rt_band_is_offline(band));
		CU_ASSERT(rt_band_get_hasnodata_flag(band));
		rt_band_get_nodata(band, &val);
		CU_ASSERT_DOUBLE_EQUAL(val, 0, DBL_EPSILON);
		CU_ASSERT_TRUE(rt_band_get_pixel(band, 0, 0, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 1, DBL_EPSILON);
	}

	out  = rt_raster_to_hexwkb(raster, FALSE, &len);
/*
	printf(" in hexwkb len: %u\n", (uint32_t) strlen(hexwkb));
	printf("out hexwkb len: %u\n", len);
*/
	CU_ASSERT_EQUAL(len, strlen(hexwkb));
/* would depend on machine endian...
	CU_ASSERT_STRING_EQUAL(hexwkb, out);
*/

	cu_free_raster(raster);
	free((/*no const*/ void*)out);

	/* ------------------------------------------------------ */
	/* 3x2, big endian, band0(8BSI)                           */
	/* ------------------------------------------------------ */

	hexwkb =
"01"               /* little endian (uint8 ndr) */
"0000"             /* version (uint16 0) */
"0100"             /* nBands (uint16 1) */
"000000000000F03F" /* scaleX (float64 1) */
"0000000000000040" /* scaleY (float64 2) */
"0000000000000840" /* ipX (float64 3) */
"0000000000001040" /* ipY (float64 4) */
"0000000000001440" /* skewX (float64 5) */
"0000000000001840" /* skewY (float64 6) */
"0A000000"         /* SRID (int32 10) */
"0300"             /* width (uint16 3) */
"0200"             /* height (uint16 2) */
"43"               /* First band type (8BSI, in memory, hasnodata) */
"FF"               /* nodata value (-1) */
"FF"               /* pix(0,0) == -1 */
"00"               /* pix(1,0) ==  0 */
"01"               /* pix(2,0) == 1 */
"7F"               /* pix(0,1) == 127 */
"0A"               /* pix(1,1) == 10 */
"02"               /* pix(2,1) == 2 */
	;

	raster = rt_raster_from_hexwkb(hexwkb, strlen(hexwkb));
	CU_ASSERT(raster != NULL);
	CU_ASSERT_EQUAL(rt_raster_get_num_bands(raster), 1);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_scale(raster), 1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_scale(raster), 2, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_offset(raster), 3, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_offset(raster), 4, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_skew(raster), 5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_skew(raster), 6, DBL_EPSILON);
	CU_ASSERT_EQUAL(rt_raster_get_srid(raster), 10);
	CU_ASSERT_EQUAL(rt_raster_get_width(raster), 3);
	CU_ASSERT_EQUAL(rt_raster_get_height(raster), 2);
	{
		double val;

		rt_band band = rt_raster_get_band(raster, 0);
		CU_ASSERT(band != NULL);
		CU_ASSERT_EQUAL(rt_band_get_pixtype(band), PT_8BSI);
		CU_ASSERT(!rt_band_is_offline(band));
		CU_ASSERT(rt_band_get_hasnodata_flag(band));
		rt_band_get_nodata(band, &val);
		CU_ASSERT_DOUBLE_EQUAL(val, -1, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 0, 0, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, -1, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 1, 0, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 0, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 2, 0, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 1, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 0, 1, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 127, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 1, 1, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 10, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 2, 1, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 2, DBL_EPSILON);
	}

	out  = rt_raster_to_hexwkb(raster, FALSE, &len);
/*
	printf(" in hexwkb len: %u\n", (uint32_t) strlen(hexwkb));
	printf("out hexwkb len: %u\n", len);
*/
	CU_ASSERT_EQUAL(len, strlen(hexwkb));
/* would depend on machine endian...
	CU_ASSERT_STRING_EQUAL(hexwkb, out);
*/

	free((/*no const*/ void*)out);

	{
		void *serialized;
		rt_raster rast2;

		serialized = rt_raster_serialize(raster);
		rast2 = rt_raster_deserialize(serialized, FALSE);

		cu_free_raster(rast2);
		free(serialized);

	}

	cu_free_raster(raster);

	/* ------------------------------------------------------ */
	/* 3x2, little endian, band0(16BSI)                       */
	/* ------------------------------------------------------ */

	hexwkb =
"01"               /* little endian (uint8 ndr) */
"0000"             /* version (uint16 0) */
"0100"             /* nBands (uint16 1) */
"000000000000F03F" /* scaleX (float64 1) */
"0000000000000040" /* scaleY (float64 2) */
"0000000000000840" /* ipX (float64 3) */
"0000000000001040" /* ipY (float64 4) */
"0000000000001440" /* skewX (float64 5) */
"0000000000001840" /* skewY (float64 6) */
"0A000000"         /* SRID (int32 10) */
"0300"             /* width (uint16 3) */
"0200"             /* height (uint16 2) */
"05"               /* First band type (16BSI, in memory) */
"FFFF"               /* nodata value (-1) */
"FFFF"               /* pix(0,0) == -1 */
"0000"               /* pix(1,0) ==  0 */
"F0FF"               /* pix(2,0) == -16 */
"7F00"               /* pix(0,1) == 127 */
"0A00"               /* pix(1,1) == 10 */
"0200"               /* pix(2,1) == 2 */
	;

	raster = rt_raster_from_hexwkb(hexwkb, strlen(hexwkb));
	CU_ASSERT(raster != NULL);
	CU_ASSERT_EQUAL(rt_raster_get_num_bands(raster), 1);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_scale(raster), 1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_scale(raster), 2, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_offset(raster), 3, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_offset(raster), 4, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_skew(raster), 5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_skew(raster), 6, DBL_EPSILON);
	CU_ASSERT_EQUAL(rt_raster_get_srid(raster), 10);
	CU_ASSERT_EQUAL(rt_raster_get_width(raster), 3);
	CU_ASSERT_EQUAL(rt_raster_get_height(raster), 2);
	{
		double val;
		rt_band band = rt_raster_get_band(raster, 0);
		CU_ASSERT(band != NULL);
		CU_ASSERT_EQUAL(rt_band_get_pixtype(band), PT_16BSI);
		CU_ASSERT(!rt_band_is_offline(band));
		CU_ASSERT(!rt_band_get_hasnodata_flag(band));

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 0, 0, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, -1, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 1, 0, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 0, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 2, 0, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, -16, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 0, 1, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 127, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 1, 1, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 10, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 2, 1, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 2, DBL_EPSILON);
	}

	out  = rt_raster_to_hexwkb(raster, FALSE, &len);
/*
	printf(" in hexwkb len: %u\n", (uint32_t) strlen(hexwkb));
	printf("out hexwkb len: %u\n", len);
*/
	CU_ASSERT_EQUAL(len, strlen(hexwkb));
/* would depend on machine endian
	CU_ASSERT_STRING_EQUAL(hexwkb, out);
*/

	cu_free_raster(raster);
	free((/*no const*/ void*)out);

	/* ------------------------------------------------------ */
	/* 3x2, big endian, band0(16BSI)                          */
	/* ------------------------------------------------------ */

	hexwkb =
"00"               /* big endian (uint8 xdr) */
"0000"             /* version (uint16 0) */
"0001"             /* nBands (uint16 1) */
"3FF0000000000000" /* scaleX (float64 1) */
"4000000000000000" /* scaleY (float64 2) */
"4008000000000000" /* ipX (float64 3) */
"4010000000000000" /* ipY (float64 4) */
"4014000000000000" /* skewX (float64 5) */
"4018000000000000" /* skewY (float64 6) */
"0000000A"         /* SRID (int32 10) */
"0003"             /* width (uint16 3) */
"0002"             /* height (uint16 2) */
"05"               /* First band type (16BSI, in memory) */
"FFFF"             /* nodata value (-1) */
"FFFF"             /* pix(0,0) == -1 */
"0000"             /* pix(1,0) ==  0 */
"FFF0"             /* pix(2,0) == -16 */
"007F"             /* pix(0,1) == 127 */
"000A"             /* pix(1,1) == 10 */
"0002"             /* pix(2,1) == 2 */
	;

	raster = rt_raster_from_hexwkb(hexwkb, strlen(hexwkb));
	CU_ASSERT(raster != NULL);
	CU_ASSERT_EQUAL(rt_raster_get_num_bands(raster), 1);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_scale(raster), 1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_scale(raster), 2, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_offset(raster), 3, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_offset(raster), 4, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_skew(raster), 5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_skew(raster), 6, DBL_EPSILON);
	CU_ASSERT_EQUAL(rt_raster_get_srid(raster), 10);
	CU_ASSERT_EQUAL(rt_raster_get_width(raster), 3);
	CU_ASSERT_EQUAL(rt_raster_get_height(raster), 2);
	{
		double val;
		rt_band band = rt_raster_get_band(raster, 0);
		CU_ASSERT(band != NULL);
		CU_ASSERT_EQUAL(rt_band_get_pixtype(band), PT_16BSI);
		CU_ASSERT(!rt_band_is_offline(band));
		CU_ASSERT(!rt_band_get_hasnodata_flag(band));

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 0, 0, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, -1, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 1, 0, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 0, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 2, 0, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, -16, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 0, 1, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 127, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 1, 1, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 10, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 2, 1, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 2, DBL_EPSILON);
	}

	out  = rt_raster_to_hexwkb(raster, FALSE, &len);
/*
	printf(" in hexwkb len: %u\n", (uint32_t) strlen(hexwkb));
	printf("out hexwkb len: %u\n", len);
*/
	CU_ASSERT_EQUAL(len, strlen(hexwkb));
/* would depend on machine endian
	CU_ASSERT_STRING_EQUAL(hexwkb, out);
*/

	cu_free_raster(raster);
	free((/*no const*/ void*)out);

	/* ------------------------------------------------------ */
	/* 3x2, bit endian, band0(16BSI ext: 3;/tmp/t.tif)        */
	/* ------------------------------------------------------ */

	hexwkb =
"00"               /* big endian (uint8 xdr) */
"0000"             /* version (uint16 0) */
"0001"             /* nBands (uint16 1) */
"3FF0000000000000" /* scaleX (float64 1) */
"4000000000000000" /* scaleY (float64 2) */
"4008000000000000" /* ipX (float64 3) */
"4010000000000000" /* ipY (float64 4) */
"4014000000000000" /* skewX (float64 5) */
"4018000000000000" /* skewY (float64 6) */
"0000000A"         /* SRID (int32 10) */
"0003"             /* width (uint16 3) */
"0002"             /* height (uint16 2) */
"C5"               /* First band type (16BSI, on disk, hasnodata) */
"FFFF"             /* nodata value (-1) */
"03"               /* ext band num == 3 */
/* ext band path == /tmp/t.tif */
"2F746D702F742E74696600"
	;

	raster = rt_raster_from_hexwkb(hexwkb, strlen(hexwkb));
	CU_ASSERT(raster != NULL);
	CU_ASSERT_EQUAL(rt_raster_get_num_bands(raster), 1);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_scale(raster), 1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_scale(raster), 2, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_offset(raster), 3, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_offset(raster), 4, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_skew(raster), 5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_skew(raster), 6, DBL_EPSILON);
	CU_ASSERT_EQUAL(rt_raster_get_srid(raster), 10);
	CU_ASSERT_EQUAL(rt_raster_get_width(raster), 3);
	CU_ASSERT_EQUAL(rt_raster_get_height(raster), 2);
	{
		double val;
		uint8_t bandnum = 0;
		rt_band band = rt_raster_get_band(raster, 0);
		CU_ASSERT(band != NULL);
		CU_ASSERT_EQUAL(rt_band_get_pixtype(band), PT_16BSI);
		CU_ASSERT(rt_band_is_offline(band));
		CU_ASSERT(rt_band_get_hasnodata_flag(band));
		rt_band_get_nodata(band, &val);
		CU_ASSERT_DOUBLE_EQUAL(val, -1, DBL_EPSILON);
		CU_ASSERT_STRING_EQUAL(rt_band_get_ext_path(band), "/tmp/t.tif");
		CU_ASSERT_TRUE(rt_band_get_ext_band_num(band, &bandnum));
		CU_ASSERT_EQUAL(bandnum, 3);
	}

	out  = rt_raster_to_hexwkb(raster, FALSE, &len);
/*
	printf(" in hexwkb len: %u\n", (uint32_t) strlen(hexwkb));
	printf("out hexwkb len: %u\n", len);
*/
	CU_ASSERT_EQUAL(len, strlen(hexwkb));
/* would depend on machine endian
	CU_ASSERT_STRING_EQUAL(hexwkb, out);
*/

	cu_free_raster(raster);
	free((/*no const*/ void*)out);

	/* ------------------------------------------------------ */
	/* 1x3, little endian, band0 16BSI, nodata 1, srid -1     */
	/* ------------------------------------------------------ */

	hexwkb =
"01"               /* little endian (uint8 ndr) */
"0000"             /* version (uint16 0) */
"0100"             /* nBands (uint16 1) */
"0000000000805640" /* scaleX (float64 90.0) */
"00000000008056C0" /* scaleY (float64 -90.0) */
"000000001C992D41" /* ipX (float64 969870.0) */
"00000000E49E2341" /* ipY (float64 642930.0) */
"0000000000000000" /* skewX (float64 0) */
"0000000000000000" /* skewY (float64 0) */
"FFFFFFFF"         /* SRID (int32 -1) */
"0300"             /* width (uint16 3) */
"0100"             /* height (uint16 1) */
"45"               /* First band type (16BSI, in memory, hasnodata) */
"0100"             /* nodata value (1) */
"0100"             /* pix(0,0) == 1 */
"B401"             /* pix(1,0) == 436 */
"AF01"             /* pix(2,0) == 431 */
	;

	raster = rt_raster_from_hexwkb(hexwkb, strlen(hexwkb));
	CU_ASSERT(raster != NULL);
	CU_ASSERT_EQUAL(rt_raster_get_num_bands(raster), 1);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_scale(raster), 90, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_scale(raster), -90, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_offset(raster), 969870.0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_offset(raster), 642930.0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_skew(raster), 0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_skew(raster), 0, DBL_EPSILON);
	CU_ASSERT_EQUAL(rt_raster_get_srid(raster), 0);
	CU_ASSERT_EQUAL(rt_raster_get_width(raster), 3);
	CU_ASSERT_EQUAL(rt_raster_get_height(raster), 1);
	{
		double val;
		rt_band band = rt_raster_get_band(raster, 0);
		CU_ASSERT(band != NULL);
		CU_ASSERT_EQUAL(rt_band_get_pixtype(band), PT_16BSI);
		CU_ASSERT(!rt_band_is_offline(band));
		CU_ASSERT(rt_band_get_hasnodata_flag(band));
		rt_band_get_nodata(band, &val);
		CU_ASSERT_DOUBLE_EQUAL(val, 1, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 0, 0, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 1, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 1, 0, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 436, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 2, 0, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 431, DBL_EPSILON);
	}

	out  = rt_raster_to_hexwkb(raster, FALSE, &len);
/*
	printf(" in hexwkb len: %d\n", strlen(hexwkb));
	printf("out hexwkb len: %d\n", len);
	printf(" in hexwkb: %s\n", hexwkb);
	printf("out hexwkb: %s\n", out);
*/
	CU_ASSERT_EQUAL(len, strlen(hexwkb));
/* would depend on machine endian
	CU_ASSERT_STRING_EQUAL(hexwkb, out);
*/
	free((/*no const*/ void*)out);

	{
		void *serialized;
		rt_raster rast2;

		serialized = rt_raster_serialize(raster);
		rast2 = rt_raster_deserialize(serialized, FALSE);

		cu_free_raster(rast2);
		free(serialized);
	}

	cu_free_raster(raster);

	/* ------------------------------------------------------ */
	/* 5x5, little endian, 3 x band 8BUI (RGB),               */
	/* nodata 0, srid -1                                      */
	/* Test case completes regress/bug_test_car5.sql          */
	/* Test case repeated 4 times to mimic 4 tiles insertion  */
	/* ------------------------------------------------------ */
	for (i = 0; i < 5; ++i)
	{

	hexwkb =
"01"	              /* little endian (uint8 ndr) */
"0000"              /* version (uint16 0) */
"0300"              /* nBands (uint16 3) */
"9A9999999999A93F"  /* scaleX (float64 0.050000) */
"9A9999999999A9BF"  /* scaleY (float64 -0.050000) */
"000000E02B274A41"  /* ipX (float64 3427927.750000) */
"0000000077195641"  /* ipY (float64 5793244.000000) */
"0000000000000000"  /* skewX (float64 0.000000) */
"0000000000000000"  /* skewY (float64 0.000000) */
"FFFFFFFF"          /* srid (int32 -1) */
"0500"              /* width (uint16 5) */
"0500"              /* height (uint16 5) */
"44"                /* 1st band pixel type (8BUI, in memory, hasnodata) */
"00"                /* 1st band nodata 0 */
"FDFEFDFEFEFDFEFEFDF9FAFEFEFCF9FBFDFEFEFDFCFAFEFEFE" /* 1st band pixels */
"44"                /* 2nd band pixel type (8BUI, in memory, hasnodata) */
"00"                /* 2nd band nodata 0 */
"4E627AADD16076B4F9FE6370A9F5FE59637AB0E54F58617087" /* 2nd band pixels */
"44"                /* 3rd band pixel type (8BUI, in memory, hasnodata) */
"00"                /* 3rd band nodata 0 */
"46566487A1506CA2E3FA5A6CAFFBFE4D566DA4CB3E454C5665" /* 3rd band pixels */
;

	raster = rt_raster_from_hexwkb(hexwkb, strlen(hexwkb));
	CU_ASSERT(raster != NULL);
	CU_ASSERT_EQUAL(rt_raster_get_num_bands(raster), 3);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_scale(raster), 0.05, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_scale(raster), -0.05, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_offset(raster), 3427927.75, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_offset(raster), 5793244.00, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_skew(raster), 0.0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_skew(raster), 0.0, DBL_EPSILON);
	CU_ASSERT_EQUAL(rt_raster_get_srid(raster), 0);
	CU_ASSERT_EQUAL(rt_raster_get_width(raster), 5);
	CU_ASSERT_EQUAL(rt_raster_get_height(raster), 5);
	{
		/* Test 1st band */
		double val;
		rt_band band = rt_raster_get_band(raster, 0);
		CU_ASSERT(band != NULL);
		CU_ASSERT_EQUAL(rt_band_get_pixtype(band), PT_8BUI);
		CU_ASSERT(!rt_band_is_offline(band));
		CU_ASSERT(rt_band_get_hasnodata_flag(band));
		rt_band_get_nodata(band, &val);
		CU_ASSERT_DOUBLE_EQUAL(val, 0, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 0, 0, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 253, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 1, 0, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 254, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 2, 0, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 253, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 3, 0, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 254, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 4, 0, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 254, DBL_EPSILON);
	}

	{
		/* Test 2nd band */
		double val;
		rt_band band = rt_raster_get_band(raster, 1);
		CU_ASSERT(band != NULL);
		CU_ASSERT_EQUAL(rt_band_get_pixtype(band), PT_8BUI);
		CU_ASSERT(!rt_band_is_offline(band));
		CU_ASSERT(rt_band_get_hasnodata_flag(band));
		rt_band_get_nodata(band, &val);
		CU_ASSERT_DOUBLE_EQUAL(val, 0, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 0, 0, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 78, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 1, 0, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 98, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 2, 0, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 122, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 3, 0, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 173, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 4, 0, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 209, DBL_EPSILON);
	}

	{
		/* Test 3rd band */
		double val;
		rt_band band = rt_raster_get_band(raster, 2);
		CU_ASSERT(band != NULL);
		CU_ASSERT_EQUAL(rt_band_get_pixtype(band), PT_8BUI);
		CU_ASSERT(!rt_band_is_offline(band));
		CU_ASSERT(rt_band_get_hasnodata_flag(band));
		rt_band_get_nodata(band, &val);
		CU_ASSERT_DOUBLE_EQUAL(val, 0, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 0, 0, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 70, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 1, 0, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 86, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 2, 0, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 100, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 3, 0, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 135, DBL_EPSILON);

		CU_ASSERT_TRUE(rt_band_get_pixel(band, 4, 0, &val, NULL));
		CU_ASSERT_DOUBLE_EQUAL(val, 161, DBL_EPSILON);
	}

	out  = rt_raster_to_hexwkb(raster, FALSE, &len);
/*
	printf(" in hexwkb len: %u\n", (uint32_t) strlen(hexwkb));
	printf("out hexwkb len: %u\n", len);
*/
	CU_ASSERT_EQUAL(len, strlen(hexwkb));
/* would depend on machine endian
	CU_ASSERT_STRING_EQUAL(hexwkb, out);
*/

	free((/*no const*/ void*)out);
	{
		void *serialized;
		rt_raster rast2;

		serialized = rt_raster_serialize(raster);
		rast2 = rt_raster_deserialize(serialized, FALSE);

		cu_free_raster(rast2);
		free(serialized);
	}
	cu_free_raster(raster);

	} /* for-loop running car5 tests */

	/* ------------------------------------------------------ */
	/* TODO: New test cases	                                  */
	/* ------------------------------------------------------ */

	/* new test case */

	/* ------------------------------------------------------ */
	/*  Success summary                                       */
	/* ------------------------------------------------------ */

/*
	printf("All tests successful !\n");
*/
}

static void
test_raster_wkb_bad_offline_band(void)
{
	/* A one-character missing path with huge dimensions must fail before the
	 * writer sizes an in-db payload from those dimensions. */
	const char *hexwkb =
	    "01000001000000000000019F860100019F8601000000000086860AFFFFFFFFFF"
	    "0086A00A000000003200019F86000000000000003C0AFFFFFFFFFF0086A00A00"
	    "7800";
	rt_raster raster = rt_raster_from_hexwkb(hexwkb, strlen(hexwkb));
	uint32_t size = 0;
	uint8_t *wkb = NULL;
	CU_ASSERT_PTR_NOT_NULL(raster);
	if (!raster)
		return;
	wkb = rt_raster_to_wkb(raster, TRUE, &size);
	CU_ASSERT_PTR_NULL(wkb);
	if (raster)
		cu_free_raster(raster);
}

static void
test_raster_wkb_offline_roundtrip(void)
{
	/* A structurally valid offline band remains serializable as offline WKB.
	 * Materializing a missing source must fail cleanly instead of memcpy(NULL). */
	const char *hexwkb =
	    "00000000013FF000000000000040000000000000004008000000000000"
	    "4010000000000000401400000000000040180000000000000000000A"
	    "00030002C5FFFF032F6E6F6E6578697374656E742F742E74696600";
	rt_raster raster = rt_raster_from_hexwkb(hexwkb, strlen(hexwkb));
	uint32_t size = 0;
	uint8_t *wkb;
	CU_ASSERT_PTR_NOT_NULL(raster);
	if (!raster)
		return;
	wkb = rt_raster_to_wkb(raster, FALSE, &size);
	CU_ASSERT_PTR_NOT_NULL(wkb);
	CU_ASSERT_EQUAL(size, 84);
	rtdealloc(wkb);
	wkb = rt_raster_to_wkb(raster, TRUE, &size);
	CU_ASSERT_PTR_NULL(wkb);
	cu_free_raster(raster);
}

static void
test_raster_hexwkb_all_byte_values(void)
{
	rt_raster raster = rt_raster_new(256, 1);
	CU_ASSERT_PTR_NOT_NULL_FATAL(raster);
	rt_band band = cu_add_band(raster, PT_8BUI, FALSE, 0);
	uint8_t *pixels = rt_band_get_data(band);
	char expected[513];

	for (uint32_t i = 0; i < 256; i++)
	{
		pixels[i] = (uint8_t)i;
		snprintf(expected + 2 * i, 3, "%02X", i);
	}

	uint32_t size = 0;
	char *hexwkb = rt_raster_to_hexwkb(raster, FALSE, &size);
	CU_ASSERT_PTR_NOT_NULL(hexwkb);
	if (hexwkb)
	{
		CU_ASSERT_EQUAL(strlen(hexwkb), size);
		CU_ASSERT_TRUE(size > sizeof(expected) - 1);
		if (size > sizeof(expected) - 1)
			CU_ASSERT_STRING_EQUAL(hexwkb + size - (sizeof(expected) - 1), expected);
		rtdealloc(hexwkb);
	}
	cu_free_raster(raster);
}

static void
check_nodata_roundtrip(rt_pixtype pixtype, double nodataval, double expected, bool check_nan, bool check_neg_zero)
{
	rt_raster raster;
	int pixsize;
	size_t datasize;
	void *mem;
	rt_band band;
	void *ser;
	rt_raster from_ser;
	uint32_t wkbsize = 0;
	uint8_t *wkb;
	rt_raster from_wkb;
	rt_raster copies[2];

	raster = rt_raster_new(2, 1);
	CU_ASSERT_PTR_NOT_NULL_FATAL(raster);
	pixsize = rt_pixtype_size(pixtype);
	CU_ASSERT_TRUE_FATAL(pixsize > 0);
	datasize = (size_t)pixsize * 2;
	mem = rtalloc(datasize);
	CU_ASSERT_PTR_NOT_NULL_FATAL(mem);
	memset(mem, 0, datasize);

	band = rt_band_new_inline(2, 1, pixtype, 1, nodataval, mem);
	CU_ASSERT_PTR_NOT_NULL_FATAL(band);
	rt_band_set_ownsdata_flag(band, 1);
	CU_ASSERT_TRUE(rt_raster_add_band(raster, band, 0) >= 0);

	/* Sub-byte and integer pixel roundtrip sanity */
	if (pixtype == PT_1BB)
	{
		CU_ASSERT_TRUE(rt_band_set_pixel(band, 1, 0, 1, NULL));
	}
	else if (pixtype == PT_2BUI)
	{
		CU_ASSERT_TRUE(rt_band_set_pixel(band, 1, 0, 3, NULL));
	}
	else if (pixtype == PT_4BUI)
	{
		CU_ASSERT_TRUE(rt_band_set_pixel(band, 1, 0, 15, NULL));
	}

	ser = rt_raster_serialize(raster);
	CU_ASSERT_PTR_NOT_NULL_FATAL(ser);
	from_ser = rt_raster_deserialize(ser, FALSE);
	CU_ASSERT_PTR_NOT_NULL_FATAL(from_ser);

	wkb = rt_raster_to_wkb(raster, FALSE, &wkbsize);
	CU_ASSERT_PTR_NOT_NULL_FATAL(wkb);
	from_wkb = rt_raster_from_wkb(wkb, wkbsize);
	CU_ASSERT_PTR_NOT_NULL_FATAL(from_wkb);

	copies[0] = from_ser;
	copies[1] = from_wkb;
	for (uint32_t i = 0; i < 2; i++)
	{
		double got = 0.0;
		rt_band b = rt_raster_get_band(copies[i], 0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(b);
		CU_ASSERT_EQUAL(rt_band_get_pixtype(b), pixtype);
		CU_ASSERT_TRUE(rt_band_get_hasnodata_flag(b));
		CU_ASSERT_TRUE(rt_band_get_nodata(b, &got));
		if (check_nan)
		{
			CU_ASSERT_TRUE(isnan(got));
		}
		else if (check_neg_zero)
		{
			uint64_t got_bits = 0;
			memcpy(&got_bits, &got, sizeof(got_bits));
			CU_ASSERT_EQUAL(got_bits, UINT64_C(0x8000000000000000));
		}
		else
		{
			CU_ASSERT_DOUBLE_EQUAL(got, expected, 1e-6);
		}

		if (pixtype == PT_1BB || pixtype == PT_2BUI || pixtype == PT_4BUI)
		{
			double pix = 0.0;
			bool isnodata = false;
			double want_pix = (pixtype == PT_1BB) ? 1.0 : ((pixtype == PT_2BUI) ? 3.0 : 15.0);
			CU_ASSERT_TRUE(rt_band_get_pixel(b, 1, 0, &pix, &isnodata));
			CU_ASSERT_DOUBLE_EQUAL(pix, want_pix, 0.0);
		}
	}

	cu_free_raster(from_wkb);
	rtdealloc(wkb);
	cu_free_raster(from_ser);
	rtdealloc(ser);
	cu_free_raster(raster);
}

static void
test_raster_wkb_and_serialize_nodata(void)
{
	static const struct {
		rt_pixtype pixtype;
		double nodata;
	} cases[] = {
	    {PT_1BB, 1.0},
	    {PT_2BUI, 2.0},
	    {PT_4BUI, 9.0},
	    {PT_8BSI, -42.0},
	    {PT_8BUI, 200.0},
	    {PT_16BSI, -12345.0},
	    {PT_16BUI, 54321.0},
	    {PT_32BSI, -1234567.0},
	    {PT_32BUI, 3000000000.0},
	    {PT_16BF, 1.5},
	    {PT_32BF, -3.25},
	    {PT_64BF, 1e-12},
	};
	volatile uint64_t neg_zero_bits = UINT64_C(0x8000000000000000);
	uint64_t bits = neg_zero_bits;
	double neg_zero = 0.0;
	memcpy(&neg_zero, &bits, sizeof(neg_zero));

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
		check_nodata_roundtrip(cases[i].pixtype, cases[i].nodata, cases[i].nodata, false, false);

	check_nodata_roundtrip(PT_16BF, NAN, 0.0, true, false);
	check_nodata_roundtrip(PT_32BF, NAN, 0.0, true, false);
	check_nodata_roundtrip(PT_64BF, NAN, 0.0, true, false);

	check_nodata_roundtrip(PT_16BF, neg_zero, 0.0, false, true);
	check_nodata_roundtrip(PT_32BF, neg_zero, 0.0, false, true);
	check_nodata_roundtrip(PT_64BF, neg_zero, 0.0, false, true);
}

/* register tests */
void raster_wkb_suite_setup(void);
void raster_wkb_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("raster_wkb", NULL, NULL);
	PG_ADD_TEST(suite, test_raster_wkb);
	PG_ADD_TEST(suite, test_raster_hexwkb_all_byte_values);
	PG_ADD_TEST(suite, test_raster_wkb_bad_offline_band);
	PG_ADD_TEST(suite, test_raster_wkb_offline_roundtrip);
	PG_ADD_TEST(suite, test_raster_wkb_and_serialize_nodata);
}


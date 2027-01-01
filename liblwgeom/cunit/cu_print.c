/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 * Copyright 2008 Paul Ramsey
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "CUnit/Basic.h"

#include "liblwgeom_internal.h"
#include "cu_tester.h"
#include "ryu/d2s_intrinsics.h"

static void
test_lwpoint_to_latlon_assert_format(char *point_wkt, const char *format, const char *expected)
{
	LWPOINT *test_point = (LWPOINT *)lwgeom_from_wkt(point_wkt, LW_PARSER_CHECK_NONE);
	int num_old_failures, num_new_failures;
	char *actual;
	cu_error_msg_reset();
	actual = lwpoint_to_latlon(test_point, format);
	if (0 != strlen(cu_error_msg))
	{
		printf("\nAssert failed:\n\tFormat [%s] generated an error: %s\n", format, cu_error_msg);
		CU_FAIL();
	}
	num_old_failures = CU_get_number_of_failures();
	ASSERT_STRING_EQUAL(actual, expected);
	num_new_failures = CU_get_number_of_failures();
	if (num_new_failures > num_old_failures)
	{
		printf("\nAssert failed:\n\t%s\t(actual)\n\t%s\t(expected)\n", actual, expected);
	}
	lwfree(actual);
	lwpoint_free(test_point);
}
static void
test_lwpoint_to_latlon_assert_error(char *point_wkt, const char *format)
{
	LWPOINT *test_point = (LWPOINT *)lwgeom_from_wkt(point_wkt, LW_PARSER_CHECK_NONE);
	cu_error_msg_reset();
	char *tmp = lwpoint_to_latlon(test_point, format);
	lwfree(tmp);
	if (0 == strlen(cu_error_msg))
	{
		printf("\nAssert failed:\n\tFormat [%s] did not generate an error.\n", format);
		CU_FAIL();
	}
	else
	{
		cu_error_msg_reset();
	}
	lwpoint_free(test_point);
}

static void
test_lwpoint_from_latlon_assert(const char *input, double expected_x, double expected_y)
{
	LWPOINT *actual;
	POINT2D pt;

	cu_error_msg_reset();
	actual = lwpoint_from_latlon(input);
	if (0 != strlen(cu_error_msg))
	{
		printf("\nAssert failed:\n\tInput [%s] generated an error: %s\n", input, cu_error_msg);
		CU_FAIL();
		return;
	}

	CU_ASSERT_PTR_NOT_NULL_FATAL(actual);
	CU_ASSERT_EQUAL(actual->srid, 4326);
	CU_ASSERT_TRUE(lwpoint_getPoint2d_p(actual, &pt));
	CU_ASSERT_DOUBLE_EQUAL(pt.x, expected_x, 1e-9);
	CU_ASSERT_DOUBLE_EQUAL(pt.y, expected_y, 1e-9);
	lwpoint_free(actual);
}

static void
test_lwpoint_from_latlon_parts_assert(const char *lat, const char *lon, double expected_x, double expected_y)
{
	LWPOINT *actual;
	POINT2D pt;

	cu_error_msg_reset();
	actual = lwpoint_from_latlon_parts(lat, lon);
	if (0 != strlen(cu_error_msg))
	{
		printf("\nAssert failed:\n\tInput [%s] [%s] generated an error: %s\n", lat, lon, cu_error_msg);
		CU_FAIL();
		return;
	}

	CU_ASSERT_PTR_NOT_NULL_FATAL(actual);
	CU_ASSERT_EQUAL(actual->srid, 4326);
	CU_ASSERT_TRUE(lwpoint_getPoint2d_p(actual, &pt));
	CU_ASSERT_DOUBLE_EQUAL(pt.x, expected_x, 1e-9);
	CU_ASSERT_DOUBLE_EQUAL(pt.y, expected_y, 1e-9);
	lwpoint_free(actual);
}

static void
test_lwpoint_from_latlon_assert_error(const char *input)
{
	LWPOINT *actual;

	cu_error_msg_reset();
	actual = lwpoint_from_latlon(input);
	CU_ASSERT_PTR_NULL(actual);
	lwpoint_free(actual);
	if (0 == strlen(cu_error_msg))
	{
		printf("\nAssert failed:\n\tInput [%s] did not generate an error.\n", input);
		CU_FAIL();
	}
	else
		cu_error_msg_reset();
}

static void
test_lwpoint_from_latlon_parts_assert_error(const char *lat, const char *lon)
{
	LWPOINT *actual;

	cu_error_msg_reset();
	actual = lwpoint_from_latlon_parts(lat, lon);
	CU_ASSERT_PTR_NULL(actual);
	lwpoint_free(actual);
	if (0 == strlen(cu_error_msg))
	{
		printf("\nAssert failed:\n\tInput [%s] [%s] did not generate an error.\n", lat, lon);
		CU_FAIL();
	}
	else
		cu_error_msg_reset();
}

static void
test_lwpoint_from_latlon_template(void)
{
	POINT2D pt;
	LWPOINT *point;
	cu_error_msg_reset();
	point = lwpoint_from_latlon_template("4812.2321 12043.1234", NULL, "DDMM.MMMM");
	CU_ASSERT_PTR_NOT_NULL_FATAL(point);
	CU_ASSERT_TRUE(lwpoint_getPoint2d_p(point, &pt));
	CU_ASSERT_DOUBLE_EQUAL(pt.x, 120 + 43.1234 / 60, 1e-9);
	CU_ASSERT_DOUBLE_EQUAL(pt.y, 48 + 12.2321 / 60, 1e-9);
	lwpoint_free(point);
	point = lwpoint_from_latlon_template("481232.132", "1202314.123", "DDMMSS.SSS");
	CU_ASSERT_PTR_NOT_NULL_FATAL(point);
	CU_ASSERT_TRUE(lwpoint_getPoint2d_p(point, &pt));
	CU_ASSERT_DOUBLE_EQUAL(pt.x, 120 + 23.0 / 60 + 14.123 / 3600, 1e-9);
	CU_ASSERT_DOUBLE_EQUAL(pt.y, 48 + 12.0 / 60 + 32.132 / 3600, 1e-9);
	lwpoint_free(point);
	point = lwpoint_make2d(4326, -171.42857142857142, -85.71428571428571);
	char *formatted = lwpoint_to_latlon(point, "D.DDDDDDDDDDDDDDDC");
	lwpoint_free(point);
	point = lwpoint_from_latlon_template(formatted, NULL, "D.DDDDDDDDDDDDDDDC");
	CU_ASSERT_PTR_NOT_NULL_FATAL(point);
	CU_ASSERT_TRUE(lwpoint_getPoint2d_p(point, &pt));
	CU_ASSERT_EQUAL(pt.x, -171.42857142857142);
	CU_ASSERT_EQUAL(pt.y, -85.71428571428571);
	lwpoint_free(point);
	lwfree(formatted);
	point = lwpoint_make2d(4326, 40.125, 0.0632);
	formatted = lwpoint_to_latlon(point, "D°M.MMMMMMMMMMMMMMM'C");
	lwpoint_free(point);
	point = lwpoint_from_latlon_template(formatted, NULL, "D°M.MMMMMMMMMMMMMMM'C");
	CU_ASSERT_PTR_NOT_NULL_FATAL(point);
	CU_ASSERT_TRUE(lwpoint_getPoint2d_p(point, &pt));
	CU_ASSERT_EQUAL(pt.y, 0.0632);
	lwpoint_free(point);
	lwfree(formatted);
	point = lwpoint_from_latlon_template(
	    "0°31'0.000000000000000\"N 40°7'30.000000000000000\"E", NULL, "D°M'S.SSSSSSSSSSSSSSS\"C");
	CU_ASSERT_PTR_NOT_NULL_FATAL(point);
	CU_ASSERT_TRUE(lwpoint_getPoint2d_p(point, &pt));
	CU_ASSERT_EQUAL(pt.y, 31.0 / 60);
	CU_ASSERT_EQUAL(pt.x, 40.125);
	lwpoint_free(point);
	/* Both axes must carry into the next minute and preserve their signs. */
	const char *boundary_format = "D°M'S.SSSSSSSSSS\"C";
	point = lwpoint_make2d(4326, -61.0 / 60, 61.0 / 60);
	formatted = lwpoint_to_latlon(point, boundary_format);
	CU_ASSERT_STRING_EQUAL(formatted, "1°1'0.0000000000\"N 1°1'0.0000000000\"W");
	lwpoint_free(point);
	point = lwpoint_from_latlon_template(formatted, NULL, boundary_format);
	CU_ASSERT_PTR_NOT_NULL_FATAL(point);
	CU_ASSERT_TRUE(lwpoint_getPoint2d_p(point, &pt));
	CU_ASSERT_EQUAL(pt.x, -61.0 / 60);
	CU_ASSERT_EQUAL(pt.y, 61.0 / 60);
	char *again = lwpoint_to_latlon(point, boundary_format);
	CU_ASSERT_STRING_EQUAL(again, formatted);
	lwfree(again);
	lwfree(formatted);
	lwpoint_free(point);
	point = lwpoint_from_latlon_template("10123.456 000.000", NULL, "DMSS.SSS");
	CU_ASSERT_PTR_NULL(point);
	CU_ASSERT(strlen(cu_error_msg) > 0);
	cu_error_msg_reset();
}

static void
test_lwpoint_to_latlon_precise_seconds(void)
{
	/* These expected values are independent of the template parser. */
	test_lwpoint_to_latlon_assert_format(
	    "POINT(-40.125 31.125)", "D:M:S.SSSSSSSSC", "31:7:30.00000000N 40:7:30.00000000W");
	test_lwpoint_to_latlon_assert_format(
	    "POINT(0 -0.9999999999999999)", "D:M:S.SSSSSSSSSSC", "1:0:0.0000000000S 0:0:0.0000000000E");
	test_lwpoint_to_latlon_assert_format(
	    "POINT(-40.125 31.125)", "D:M:S.SSSSSSSSSSSSC", "31:7:30.000000000000N 40:7:30.000000000000W");
	/* Rounding the scaled product would carry the latitude too early. */
	test_lwpoint_to_latlon_assert_format(
	    "POINT(0 0.016666666665277777)", "D:M:S.SSSSSSSSC", "0:0:59.99999999N 0:0:0.00000000E");
	/* Round once from the coordinate, including both sides of a minute carry. */
	test_lwpoint_to_latlon_assert_format(
	    "POINT(-0.049999999998611114 0.049999999998611114)", "D:M:S.SSSSSSSSC", "0:3:0.00000000N 0:3:0.00000000W");
	test_lwpoint_to_latlon_assert_format(
	    "POINT(-0.1499999999998611 0.1499999999998611)", "D:M:S.SSSSSSSSSC", "0:8:59.999999999N 0:8:59.999999999W");
	test_lwpoint_to_latlon_assert_format(
	    "POINT(-0.0003662109375 0.0001220703125)", "D:M:S.SSSSSSSSC", "0:0:0.43945312N 0:0:1.31835938W");
	/* A geometry can contain signed zero even with a compass token. */
	test_lwpoint_to_latlon_assert_format("POINT(0 -0)", "D:M:S.SSSSSSSSC", "-0:-0:-0.00000000N 0:0:0.00000000E");
	/* Retain historical rounding at the lower precisions. */
	test_lwpoint_to_latlon_assert_format("POINT(0 0.016652777777777777)", "D:M:S.SC", "0:1:0.0N 0:0:0.0E");
}

static void
test_lwpoint_from_latlon_signed_zero(void)
{
	/* #2564: Use literal formatter output so the compiler cannot
	 * drop the sign of a zero in the test input. */
	LWPOINT *point = lwpoint_from_latlon_template("-0:-0:-0N 30:0:0E", NULL, "D:M:SC");
	CU_ASSERT_PTR_NOT_NULL_FATAL(point);
	CU_ASSERT_EQUAL(lwpoint_get_x(point), 30);
	CU_ASSERT_EQUAL(lwpoint_get_y(point), 0);
	lwpoint_free(point);

	point = lwpoint_from_latlon_template("12:0:0N", "-0:-0:-0E", "D:M:SC");
	CU_ASSERT_PTR_NOT_NULL_FATAL(point);
	CU_ASSERT_EQUAL(lwpoint_get_x(point), 0);
	CU_ASSERT_EQUAL(lwpoint_get_y(point), 12);
	lwpoint_free(point);

	/* No formatter output has signs on just the first and last fields. */
	cu_error_msg_reset();
	point = lwpoint_from_latlon_template("-0:0:-0N 30:0:0E", NULL, "D:M:SC");
	CU_ASSERT_PTR_NULL(point);
	CU_ASSERT(strlen(cu_error_msg) > 0);
	cu_error_msg_reset();
}

static void
test_lwpoint_from_latlon_precise_seconds(void)
{
	/* Adding minutes and seconds separately can round the longitude down.
	 * The latitude needs the adjacent double even with nested division. */
	const char *format = "D°M'S.SSSSSSSSSSSS\"C";
	LWPOINT *input = lwpoint_make2d(4326, -5.649548890570687, 1.784207366782544);
	char *text = lwpoint_to_latlon(input, format);
	LWPOINT *parsed = lwpoint_from_latlon_template(text, NULL, format);
	CU_ASSERT_PTR_NOT_NULL(parsed);
	if (parsed)
	{
		char *roundtrip = lwpoint_to_latlon(parsed, format);
		CU_ASSERT_STRING_EQUAL(roundtrip, text);
		lwfree(roundtrip);
		lwpoint_free(parsed);
	}
	lwfree(text);
	lwpoint_free(input);
	cu_error_msg_reset();
}

static void
test_lwpoint_from_latlon_whole_minutes(void)
{
	const char *format = "D:M:S.SSSSSSSSSSSSC";
	const int minutes[] = {95, 96, 100, 110, 115};

	for (size_t i = 0; i < sizeof(minutes) / sizeof(minutes[0]); i++)
	{
		double coordinate = minutes[i] / 60.0;
		LWPOINT *point = lwpoint_make2d(4326, -coordinate, coordinate);
		char *text = lwpoint_to_latlon(point, format);
		LWPOINT *parsed = lwpoint_from_latlon_template(text, NULL, format);
		CU_ASSERT_PTR_NOT_NULL(parsed);
		if (parsed)
		{
			char *roundtrip = lwpoint_to_latlon(parsed, format);
			CU_ASSERT_STRING_EQUAL(roundtrip, text);
			lwfree(roundtrip);
			lwpoint_free(parsed);
		}
		lwfree(text);
		lwpoint_free(point);
	}
}

static void
test_lwpoint_from_latlon_locale(void)
{
	char *saved = strdup(setlocale(LC_NUMERIC, NULL));
	if (setlocale(LC_NUMERIC, "be_BY.utf8"))
	{
		LWPOINT *original = lwpoint_make2d(4326, 45.123456789, -12.345678901);
		char *text = lwpoint_to_latlon(original, "D.DDDDDDDDDC");
		LWPOINT *parsed = lwpoint_from_latlon_template(text, NULL, "D.DDDDDDDDDC");
		POINT2D pt;
		CU_ASSERT_PTR_NOT_NULL(parsed);
		if (parsed)
		{
			CU_ASSERT_TRUE(lwpoint_getPoint2d_p(parsed, &pt));
			CU_ASSERT_DOUBLE_EQUAL(pt.x, 45.123456789, 1e-9);
			CU_ASSERT_DOUBLE_EQUAL(pt.y, -12.345678901, 1e-9);
			lwpoint_free(parsed);
		}
		lwfree(text);
		lwpoint_free(original);
	}
	setlocale(LC_NUMERIC, saved);
	free(saved);
}

static void
test_lwpoint_from_latlon(void)
{
	test_lwpoint_from_latlon_assert(
	    "31\xC2\xB0"
	    "55'12.000\"N 98\xC2\xB0"
	    "58'48.000\"W",
	    -98.98,
	    31.92);
	test_lwpoint_from_latlon_parts_assert(
	    "31\xC2\xB0"
	    "55'12.000\"N",
	    "98\xC2\xB0"
	    "58'48.000\"W",
	    -98.98,
	    31.92);
	test_lwpoint_from_latlon_assert(
	    "the coordinates were 122\xC2\xB0"
	    "36'52.5\" W and 32\xC2\xB0"
	    "18'23.1\" N",
	    -122.614583333333,
	    32.306416666667);
	test_lwpoint_from_latlon_assert("+32.30642, -122.61458", -122.61458, 32.30642);
	test_lwpoint_from_latlon_assert("N40:26:46.302 W079:58:55.903", -79.982195277778, 40.446195);
	test_lwpoint_from_latlon_assert("-0°-0'-0.000\"N 30°0'0.000\"E", 30, 0);
	test_lwpoint_from_latlon_assert_error("-0°-0'-1.000\"N 30°0'0.000\"E");
	test_lwpoint_from_latlon_assert_error("-1°-0'-0.000\"N 30°0'0.000\"E");
	test_lwpoint_from_latlon_assert_error("N32°23′45 and 12W");
	test_lwpoint_from_latlon_assert_error("N32 degrees 23 minutes 45 and 12W");
	test_lwpoint_from_latlon_assert_error("N32 23 45 | 12W");
	test_lwpoint_from_latlon_assert("N32°23′45 and 12°30′00W", -12.5, 32.395833333333);
	test_lwpoint_from_latlon_assert("0 0 -0 30", -0.5, 0.0);
	test_lwpoint_from_latlon_parts_assert(
	    "-0\xC2\xB0"
	    "30'",
	    "-0\xC2\xB0"
	    "30'",
	    -0.5,
	    -0.5);
	test_lwpoint_from_latlon_assert("N40 79W", -79.0, 40.0);
	test_lwpoint_from_latlon_assert("N40 26 46.302 079 58 55.903W", -79.982195277778, 40.446195);
	test_lwpoint_from_latlon_assert("122:36:52.5W N32:18:23.1", -122.614583333333, 32.306416666667);
	test_lwpoint_from_latlon_assert("44 8.156, -72 16.194", -72.2699, 44.135933333333);
	test_lwpoint_from_latlon_assert("32 18.385N 122 36.875W", -122.614583333333, 32.306416666667);
	test_lwpoint_from_latlon_assert("+32N -12W", -12.0, 32.0);
	test_lwpoint_from_latlon_assert_error("+32S 12E");
	test_lwpoint_from_latlon_parts_assert_error("32N", "W+12");
	test_lwpoint_from_latlon_assert_error("-32N 12E");
	test_lwpoint_from_latlon_assert("32,12", 12.0, 32.0);
	test_lwpoint_from_latlon_assert_error("32,5 12,5");
	test_lwpoint_from_latlon_parts_assert_error("32,5", "12,5");
	test_lwpoint_from_latlon_assert_error("southern latitude 40° and western longitude 79°");
	test_lwpoint_from_latlon_parts_assert_error("southern latitude 40°", "western longitude 79°");
	test_lwpoint_from_latlon_parts_assert_error("40°N", "occidental 79°");
	test_lwpoint_from_latlon_assert_error("40 cities 79 towns");
	test_lwpoint_from_latlon_assert_error("longitude 40 and latitude 79");
	test_lwpoint_from_latlon_assert("latitude 40 and longitude 79", 79, 40);
	test_lwpoint_from_latlon_assert("S latitude 40° and W longitude 79°", -79, -40);
	test_lwpoint_from_latlon_assert("LATITUDE 40S LONGITUDE 79W", -79, -40);
	/* Seconds cannot take the place of minutes or degrees. */
	test_lwpoint_from_latlon_assert_error("40 degrees 30 arcseconds S, 79 degrees 15 arcseconds W");
	test_lwpoint_from_latlon_parts_assert_error("40°30 秒 S", "79°15 秒 W");
	test_lwpoint_from_latlon_assert_error("79°15 arcsec W, 40°30 arcsec S");
	test_lwpoint_from_latlon_assert_error("30 arcseconds S, 15 arcseconds W");
	test_lwpoint_from_latlon_assert_error("40°30′15 分 S, 79°15′30 分 W");
	test_lwpoint_from_latlon_assert_error("40°30 segundos S, 79°15 segundos W");
	test_lwpoint_from_latlon_parts_assert_error("S40°30 unknown", "W79°15 unknown");
	test_lwpoint_from_latlon_assert_error("40°30′15″S 经, 79°15′30″W 纬");
	test_lwpoint_from_latlon_assert("40°30 arcminutes S, 79°15 arcminutes W", -79.25, -40.5);
	test_lwpoint_from_latlon_assert(
	    "40°0′30 arcseconds S, 79°0′15 arcseconds W", -79 - 15.0 / 3600, -40 - 30.0 / 3600);
	test_lwpoint_from_latlon_parts_assert(
	    "40°0 分 30 秒 S", "79°0 分 15 秒 W", -79 - 15.0 / 3600, -40 - 30.0 / 3600);
	test_lwpoint_from_latlon_assert("79°0′15 秒 W, 40°0′30 秒 S", -79 - 15.0 / 3600, -40 - 30.0 / 3600);
	test_lwpoint_from_latlon_assert_error("32 South, 12 WEST");
	test_lwpoint_from_latlon_parts_assert_error("North 32", "12 east");
	test_lwpoint_from_latlon_assert_error("12.3.4");
	test_lwpoint_from_latlon_assert_error("40-79");
	test_lwpoint_from_latlon_assert_error("0030.0N 0045.0W");
	test_lwpoint_from_latlon_assert_error("90.000000000000001N 0E");
	test_lwpoint_from_latlon_assert_error("0N 180.000000000000001E");
	test_lwpoint_from_latlon_assert_error("0030N 0045W");
	test_lwpoint_from_latlon_assert_error("030:0S 045:0W");
	test_lwpoint_from_latlon_parts_assert_error("30:0S", "0045:0W");
	test_lwpoint_from_latlon_assert_error("40°030.000S 79°015.000W");
	test_lwpoint_from_latlon_parts_assert_error("40°030.000S", "79°015.000W");
	test_lwpoint_from_latlon_assert_error("79°015.000W, 40°030.000S");
	test_lwpoint_from_latlon_assert_error("40°0′030S 79°0′015W");
	test_lwpoint_from_latlon_assert("040°030′S 0079°015′W", -79.25, -40.5);
	test_lwpoint_from_latlon_assert("040°00′030″S 0079°00′015″W", -79 - 15.0 / 3600, -40 - 30.0 / 3600);
	test_lwpoint_from_latlon_assert("04:03S 005:06W", -5.1, -4.05);
	test_lwpoint_from_latlon_assert_error(
	    "32.5\xC2\xB0"
	    "30' N 122.5\xC2\xB0"
	    "30' W");
	test_lwpoint_from_latlon_assert_error("1e2 2e2");
	test_lwpoint_from_latlon_assert_error("1.2 3.4 5.6 7.8");
	test_lwpoint_from_latlon_assert_error(
	    "32\xC2\xB0"
	    "23.45' N 122.61458\xC2\xB0"
	    " W");
	test_lwpoint_from_latlon_assert_error(
	    "32.30642\xC2\xB0"
	    " NE 122.61458\xC2\xB0"
	    " W");
	test_lwpoint_from_latlon_assert_error("1e2n");
	test_lwpoint_from_latlon_assert_error("1.5e+2n");
	test_lwpoint_from_latlon_assert_error("1e-2s");
	test_lwpoint_from_latlon_assert_error("1e.5n");
	test_lwpoint_from_latlon_parts_assert_error("30 15", "1e2");
	test_lwpoint_from_latlon_parts_assert_error("40 N 30", "79 W");
	test_lwpoint_from_latlon_parts_assert_error("40 N 30", "79 15 W");
	test_lwpoint_from_latlon_assert_error("40 N 30");
	/* #2564: a DMS and a degrees axis must not be read as two DM axes. */
	test_lwpoint_from_latlon_assert("40 dS 79 dW", -79, -40);
	test_lwpoint_from_latlon_parts_assert("40 degS", "79 degW", -79, -40);
	test_lwpoint_from_latlon_assert("40 度S 79 度W", -79, -40);
	test_lwpoint_from_latlon_assert("40 degreeS 79 degreeW", -79, -40);
	test_lwpoint_from_latlon_assert("40 DEGREES 79 DEGREES", 79, 40);
	test_lwpoint_from_latlon_assert_error("˗40.5 ˗79.25");
	test_lwpoint_from_latlon_parts_assert_error("˗40°30′", "˗79°15′");
	test_lwpoint_from_latlon_assert_error("˗40.5N, ˗79.25E");
	test_lwpoint_from_latlon_parts_assert_error("˖40.5S", "˖79.25W");
	test_lwpoint_from_latlon_assert_error("-40½° -79¼°");
	test_lwpoint_from_latlon_assert_error("４０.5S, ７９.25W");
	test_lwpoint_from_latlon_parts_assert_error("４０.5S", "７９.25W");
	test_lwpoint_from_latlon_parts_assert_error("๔๐ .5S", "๗๙ .25W");
	test_lwpoint_from_latlon_assert_error("40.5S ٤ 79.25W");
	test_lwpoint_from_latlon_assert("-40.5 -79.25", -79.25, -40.5);
	test_lwpoint_from_latlon_parts_assert("40˚30′S", "79度15′W", -79.25, -40.5);
	test_lwpoint_from_latlon_assert_error("﹣40.5 ﹣79.5");
	test_lwpoint_from_latlon_parts_assert_error("﹣40.5", "﹣79.5");
	test_lwpoint_from_latlon_assert_error("﹣40.5N ﹣79.5E");
	test_lwpoint_from_latlon_assert_error("40.5°Ｓ 79.5°Ｗ");
	test_lwpoint_from_latlon_parts_assert_error("40.5°ｓ", "79.5°ｗ");
	test_lwpoint_from_latlon_assert_error("40 oS 79 oW");
	test_lwpoint_from_latlon_assert_error("40 OS 79 OW");
	test_lwpoint_from_latlon_assert_error("40 os 79 ow");
	test_lwpoint_from_latlon_assert_error("40 fooS 79 fooW");
	test_lwpoint_from_latlon_assert_error("S40°W, 79°");
	test_lwpoint_from_latlon_assert_error("S40°W & 79°");
	test_lwpoint_from_latlon_assert_error("40° & W79°S");
	test_lwpoint_from_latlon_assert_error("S40°W，79°");
	test_lwpoint_from_latlon_assert_error("40°，W79°S");
	test_lwpoint_from_latlon_assert_error("S40°30′W • 79°15′");
	test_lwpoint_from_latlon_assert_error("40:30、W79:15S");
	test_lwpoint_from_latlon_assert("S40° & W79°", -79, -40);
	test_lwpoint_from_latlon_assert("40°W，79°S", -40, -79);
	test_lwpoint_from_latlon_assert_error("N32 23 45:, 12W");
	test_lwpoint_from_latlon_assert_error("N32 23 45: , 12W");
	test_lwpoint_from_latlon_assert_error("32 23 45:, 12");
	test_lwpoint_from_latlon_parts_assert_error("32 23", "45: , 12");
	test_lwpoint_from_latlon_assert_error("N32 23 45: & 12W");
	test_lwpoint_from_latlon_assert_error("40deg.30minS 79deg.15minW");
	test_lwpoint_from_latlon_assert("40deg. 30minS 79deg. 15minW", -79.25, -40.5);
	test_lwpoint_from_latlon_assert("S. 40°, W. 79°", -79, -40);
	test_lwpoint_from_latlon_assert_error("40°, W79°S");
	test_lwpoint_from_latlon_assert_error("40°, S W 79°");
	test_lwpoint_from_latlon_assert_error("S40°30′W, 79°10′");
	test_lwpoint_from_latlon_assert_error("40:30, S79:10W");
	test_lwpoint_from_latlon_assert_error("S40°W and 79°");
	test_lwpoint_from_latlon_assert_error("40° / W79°S");
	test_lwpoint_from_latlon_assert_error("S40°W; 79°");
	test_lwpoint_from_latlon_assert("S40°, W79°", -79, -40);
	test_lwpoint_from_latlon_assert("40°W, 79°S", -40, -79);
	test_lwpoint_from_latlon_assert("40 degrees, 30 minutes S, 79 degrees, 15 minutes W", -79.25, -40.5);
	test_lwpoint_from_latlon_parts_assert_error("Sdeg. 40", "Wdeg. 79");
	test_lwpoint_from_latlon_parts_assert_error("Sdeg: +40", "Wdeg: +79");
	test_lwpoint_from_latlon_assert_error("SLat: 40° and WLon: 79°");
	test_lwpoint_from_latlon_parts_assert_error("slat: 40°", "wlon: 79°");
	test_lwpoint_from_latlon_assert_error("40° in SLat and 79° in WLon");
	test_lwpoint_from_latlon_assert("S Lat: 40° and W Lon: 79°", -79, -40);
	test_lwpoint_from_latlon_assert_error("40Sdeg 79Wdeg");
	test_lwpoint_from_latlon_parts_assert_error("40Sdeg", "79Wdeg");
	test_lwpoint_from_latlon_parts_assert_error("40sdeg", "79wdeg");
	test_lwpoint_from_latlon_assert_error("40 Sdeg 79 Wdeg");
	test_lwpoint_from_latlon_assert_error("40 sdeg 79 wdeg");
	test_lwpoint_from_latlon_assert_error("40Wdeg 79Sdeg");
	test_lwpoint_from_latlon_assert_error("+40Sdeg +79Wdeg");
	test_lwpoint_from_latlon_assert_error("40°SLat 79°WLon");
	test_lwpoint_from_latlon_assert_error("40°S纬 79°W经");
	test_lwpoint_from_latlon_assert("40°S 纬 79°W 经", -79, -40);
	test_lwpoint_from_latlon_parts_assert("40°S 緯", "79°W 經", -79, -40);
	test_lwpoint_from_latlon_assert_error("Sdeg40 Wdeg79");
	test_lwpoint_from_latlon_parts_assert_error("Sdeg+40", "Wdeg+79");
	test_lwpoint_from_latlon_parts_assert_error("Sdeg .40", "Wdeg .79");
	test_lwpoint_from_latlon_parts_assert_error("SLat 40", "WLon 79");
	test_lwpoint_from_latlon_parts_assert_error("S纬 40", "W经 79");
	test_lwpoint_from_latlon_parts_assert_error("LatS40", "LonW79");
	test_lwpoint_from_latlon_assert("40degS 79degW", -79, -40);
	test_lwpoint_from_latlon_assert("S40deg W79deg", -79, -40);
	test_lwpoint_from_latlon_assert("40S° 79W°", -79, -40);
	test_lwpoint_from_latlon_assert("40°S Lat 79°W Lon", -79, -40);
	test_lwpoint_from_latlon_assert_error("40 ᵒS 79 ᵒW");
	test_lwpoint_from_latlon_assert_error("40 ᵒW 79 ᵒS");
	test_lwpoint_from_latlon_assert_error("40 (ᵒS) 79 (ᵒW)");
	test_lwpoint_from_latlon_assert_error("40 (oS) 79 (oW)");
	test_lwpoint_from_latlon_assert_error("+40 ᵒS +79 ᵒW");
	test_lwpoint_from_latlon_parts_assert_error("40 ᵒS", "79 ᵒW");
	test_lwpoint_from_latlon_parts_assert_error("40 degréS", "79 degréW");
	test_lwpoint_from_latlon_parts_assert_error("40度30 分S", "79度10 分W");
	test_lwpoint_from_latlon_assert_error("40°30′0 秒s 79°10′0 秒w");
	test_lwpoint_from_latlon_assert("40 ᵒ S 79 ᵒ W", -79, -40);
	test_lwpoint_from_latlon_assert("shown on the map at 40°S and 79°W", -79, -40);
	test_lwpoint_from_latlon_assert("40°S and 79°W on the map", -79, -40);
	test_lwpoint_from_latlon_parts_assert_error("40 oS", "79 oW");
	test_lwpoint_from_latlon_parts_assert("40 degs", "79 deg", 79, 40);
	test_lwpoint_from_latlon_parts_assert("40° 30 mins", "79° 10 minutes", 79 + 10.0 / 60, 40.5);
	test_lwpoint_from_latlon_parts_assert("40° 30 minS", "79° 10 minutes", 79 + 10.0 / 60, -40.5);
	test_lwpoint_from_latlon_assert_error("N32°23′45 ... 12W");
	test_lwpoint_from_latlon_assert_error("N32°23′45 . and 12W");
	test_lwpoint_from_latlon_assert_error("N32°23′45 12W");
	test_lwpoint_from_latlon_assert("N32°23′.45 12°30′.25W", -12.500069444444444, 32.38345833333333);
	test_lwpoint_from_latlon_assert_error("40oS 79oW");
	test_lwpoint_from_latlon_assert_error("N32 23 45 , 12W");
	test_lwpoint_from_latlon_assert_error("32° , 12 23 45");
	test_lwpoint_from_latlon_assert_error("N32 23 :45 12W");
	test_lwpoint_from_latlon_assert_error("N32 ° 23 ′ 45 ″ 12W");
	test_lwpoint_from_latlon_assert_error("N32 23 45ʺ, 12W");
	test_lwpoint_from_latlon_assert_error("N32 23 45 / 12W");
	test_lwpoint_from_latlon_assert("40dS 79dW", -79, -40);
	test_lwpoint_from_latlon_parts_assert("40dS", "79dW", -79, -40);
	test_lwpoint_from_latlon_assert("40dW 79dS", -40, -79);
	test_lwpoint_from_latlon_assert("40.5degS 79.5degW", -79.5, -40.5);
	test_lwpoint_from_latlon_assert("40° 30minS, 79° 30minW", -79.5, -40.5);
	test_lwpoint_from_latlon_assert("40° 30′ 10secS, 79° 30′ 10secW", -79.502777777778, -40.502777777778);
	test_lwpoint_from_latlon_assert("40 degrees 79 degrees", 79, 40);
	test_lwpoint_from_latlon_assert_error("+40dS 79dW");
	test_lwpoint_from_latlon_assert_error("40degNE 79degSW");
	test_lwpoint_from_latlon_assert_error("N32°23’45”, 12W");
	test_lwpoint_from_latlon_assert_error("N32 23 45” 12W");
	test_lwpoint_from_latlon_assert_error("32°, 12 23 45");
	test_lwpoint_from_latlon_assert_error("32 degrees, 12 23 45");
	test_lwpoint_from_latlon_assert_error("32 deg., 12 23 45");
	test_lwpoint_from_latlon_assert("N32°23’45”, 12°30’0”W", -12.5, 32.395833333333);
	test_lwpoint_from_latlon_assert_error("N32°23′45″ 12°W");
	test_lwpoint_from_latlon_assert_error("N32:23:45 12W");
	test_lwpoint_from_latlon_assert_error("32:23:45, 12");
	test_lwpoint_from_latlon_assert_error("32, 12:23:45");
	test_lwpoint_from_latlon_assert_error("N32 23 45, 12W");
	test_lwpoint_from_latlon_assert_error("N32 degrees 23 minutes 45 seconds 12 degrees W");
	test_lwpoint_from_latlon_assert_error("32.30642° NE 122.61458° SW");
	test_lwpoint_from_latlon_assert_error("−32.5 −12.5");
	test_lwpoint_from_latlon_assert("N32:23:45 12:30:00W", -12.5, 32.395833333333);
	test_lwpoint_from_latlon_assert("N32:23 12:30W", -12.5, 32.383333333333);
	test_lwpoint_from_latlon_assert(
	    "2 degrees, 19 minutes, 30 seconds to the S 3 degrees, 14 minutes, 3 seconds to the W",
	    -3.234166666667,
	    -2.325);
	test_lwpoint_from_latlon_assert_error("32° 12°23'45\"");
	test_lwpoint_from_latlon_assert_error("32 23 45″ 12");
	test_lwpoint_from_latlon_assert("N32°23′45″ 12°30′0″W", -12.5, 32.395833333333);
	test_lwpoint_from_latlon_assert("N32°23′ 12°30′W", -12.5, 32.383333333333);
	test_lwpoint_from_latlon_assert_error("30 -0 12 0");
	test_lwpoint_from_latlon_assert_error(
	    "30\xC2\xB0"
	    "0'-0\"N 12\xC2\xB0"
	    "0'0\"E");
	test_lwpoint_from_latlon_assert(
	    "90\xC2\xB0"
	    "0'0\"N 180\xC2\xB0"
	    "0'0\"E",
	    180.0,
	    90.0);
	test_lwpoint_from_latlon_assert_error("91 0");
	test_lwpoint_from_latlon_assert_error("0 181");
	test_lwpoint_from_latlon_assert_error(
	    "90\xC2\xB0"
	    "0'0.000000003\"N 0\xC2\xB0"
	    "0'0\"E");
	test_lwpoint_from_latlon_assert_error(
	    "90\xC2\xB0"
	    "0'0.000000000000001\"N 0\xC2\xB0"
	    "0'0\"E");
	test_lwpoint_from_latlon_assert_error(
	    "30\xC2\xB0"
	    "60' 0\xC2\xB0"
	    "0'");
	test_lwpoint_from_latlon_assert_error(
	    "Hauptstra\xC3\x9F"
	    "e 12, 32 N");
	test_lwpoint_from_latlon_assert_error(
	    "S\xC3\xBC"
	    "d 32, 12 W");
	test_lwpoint_from_latlon_assert(
	    "32\xC2\xB0 N, 12\xC2\xB0 E (Stra\xC3\x9F"
	    "e)",
	    12.0,
	    32.0);
	test_lwpoint_from_latlon_assert(
	    "S\xC3\xBC"
	    "d 32\xC2\xB0 N, 12\xC2\xB0 W",
	    -12.0,
	    32.0);
	test_lwpoint_from_latlon_assert(
	    "32\xC2\xB0"
	    "15\xE2\x80\xB2"
	    "10\xE2\x80\xB3N 12\xC2\xB0"
	    "30\xE2\x80\xB2"
	    "0\xE2\x80\xB3"
	    "E",
	    12.5,
	    32.252777777778);
	test_lwpoint_from_latlon_assert("Cafe\xCC\x81 32\xC2\xB0 N, 12\xC2\xB0 E", 12.0, 32.0);
	test_lwpoint_from_latlon_assert("N\xCC\x83 32\xC2\xB0 N, 12\xC2\xB0 E", 12.0, 32.0);
	test_lwpoint_from_latlon_assert_error("N\xCC\x83 32, 12 E");
}

/*
** Test points around the globe using the default format.  Null and empty string both mean use the default.
*/
static void
test_lwpoint_to_latlon_default_format(void)
{
	test_lwpoint_to_latlon_assert_format("POINT(0 0)",
					     NULL,
					     "0\xC2\xB0"
					     "0'0.000\"N 0\xC2\xB0"
					     "0'0.000\"E");
	test_lwpoint_to_latlon_assert_format("POINT(45.4545 12.34567)",
					     "",
					     "12\xC2\xB0"
					     "20'44.412\"N 45\xC2\xB0"
					     "27'16.200\"E");
	test_lwpoint_to_latlon_assert_format("POINT(180 90)",
					     NULL,
					     "90\xC2\xB0"
					     "0'0.000\"N 180\xC2\xB0"
					     "0'0.000\"E");
	test_lwpoint_to_latlon_assert_format("POINT(181 91)",
					     "",
					     "89\xC2\xB0"
					     "0'0.000\"N 1\xC2\xB0"
					     "0'0.000\"E");
	test_lwpoint_to_latlon_assert_format("POINT(180.0001 90.0001)",
					     NULL,
					     "89\xC2\xB0"
					     "59'59.640\"N 0\xC2\xB0"
					     "0'0.360\"E");
	test_lwpoint_to_latlon_assert_format("POINT(45.4545 -12.34567)",
					     "",
					     "12\xC2\xB0"
					     "20'44.412\"S 45\xC2\xB0"
					     "27'16.200\"E");
	test_lwpoint_to_latlon_assert_format("POINT(180 -90)",
					     NULL,
					     "90\xC2\xB0"
					     "0'0.000\"S 180\xC2\xB0"
					     "0'0.000\"E");
	test_lwpoint_to_latlon_assert_format("POINT(181 -91)",
					     "",
					     "89\xC2\xB0"
					     "0'0.000\"S 1\xC2\xB0"
					     "0'0.000\"E");
	test_lwpoint_to_latlon_assert_format("POINT(180.0001 -90.0001)",
					     NULL,
					     "89\xC2\xB0"
					     "59'59.640\"S 0\xC2\xB0"
					     "0'0.360\"E");
	test_lwpoint_to_latlon_assert_format("POINT(-45.4545 12.34567)",
					     "",
					     "12\xC2\xB0"
					     "20'44.412\"N 45\xC2\xB0"
					     "27'16.200\"W");
	test_lwpoint_to_latlon_assert_format("POINT(-180 90)",
					     NULL,
					     "90\xC2\xB0"
					     "0'0.000\"N 180\xC2\xB0"
					     "0'0.000\"W");
	test_lwpoint_to_latlon_assert_format("POINT(-181 91)",
					     "",
					     "89\xC2\xB0"
					     "0'0.000\"N 1\xC2\xB0"
					     "0'0.000\"W");
	test_lwpoint_to_latlon_assert_format("POINT(-180.0001 90.0001)",
					     NULL,
					     "89\xC2\xB0"
					     "59'59.640\"N 0\xC2\xB0"
					     "0'0.360\"W");
	test_lwpoint_to_latlon_assert_format("POINT(-45.4545 -12.34567)",
					     "",
					     "12\xC2\xB0"
					     "20'44.412\"S 45\xC2\xB0"
					     "27'16.200\"W");
	test_lwpoint_to_latlon_assert_format("POINT(-180 -90)",
					     NULL,
					     "90\xC2\xB0"
					     "0'0.000\"S 180\xC2\xB0"
					     "0'0.000\"W");
	test_lwpoint_to_latlon_assert_format("POINT(-181 -91)",
					     "",
					     "89\xC2\xB0"
					     "0'0.000\"S 1\xC2\xB0"
					     "0'0.000\"W");
	test_lwpoint_to_latlon_assert_format("POINT(-180.0001 -90.0001)",
					     NULL,
					     "89\xC2\xB0"
					     "59'59.640\"S 0\xC2\xB0"
					     "0'0.360\"W");
	test_lwpoint_to_latlon_assert_format("POINT(-2348982391.123456 -238749827.34879)",
					     "",
					     "12\xC2\xB0"
					     "39'4.356\"N 31\xC2\xB0"
					     "7'24.442\"W");
	/* See https://trac.osgeo.org/postgis/ticket/3688 */
	test_lwpoint_to_latlon_assert_format("POINT (76.6 -76.6)",
					     NULL,
					     "76\xC2\xB0"
					     "36'0.000\"S 76\xC2\xB0"
					     "36'0.000\"E");
}

/*
 * Test all possible combinations of the orders of the parameters.
 */
static void
test_lwpoint_to_latlon_format_orders(void)
{
	test_lwpoint_to_latlon_assert_format("POINT(-45.4545 -12.34567)", "C DD MM SS", "S 12 20 44 W 45 27 16");
	test_lwpoint_to_latlon_assert_format("POINT(-45.4545 -12.34567)", "C DD SS MM", "S 12 44 20 W 45 16 27");
	test_lwpoint_to_latlon_assert_format("POINT(-45.4545 -12.34567)", "C MM DD SS", "S 20 12 44 W 27 45 16");
	test_lwpoint_to_latlon_assert_format("POINT(-45.4545 -12.34567)", "C MM SS DD", "S 20 44 12 W 27 16 45");
	test_lwpoint_to_latlon_assert_format("POINT(-45.4545 -12.34567)", "C SS DD MM", "S 44 12 20 W 16 45 27");
	test_lwpoint_to_latlon_assert_format("POINT(-45.4545 -12.34567)", "C SS MM DD", "S 44 20 12 W 16 27 45");

	test_lwpoint_to_latlon_assert_format("POINT(-45.4545 -12.34567)", "DD C MM SS", "12 S 20 44 45 W 27 16");
	test_lwpoint_to_latlon_assert_format("POINT(-45.4545 -12.34567)", "DD C SS MM", "12 S 44 20 45 W 16 27");
	test_lwpoint_to_latlon_assert_format("POINT(-45.4545 -12.34567)", "MM C DD SS", "20 S 12 44 27 W 45 16");
	test_lwpoint_to_latlon_assert_format("POINT(-45.4545 -12.34567)", "MM C SS DD", "20 S 44 12 27 W 16 45");
	test_lwpoint_to_latlon_assert_format("POINT(-45.4545 -12.34567)", "SS C DD MM", "44 S 12 20 16 W 45 27");
	test_lwpoint_to_latlon_assert_format("POINT(-45.4545 -12.34567)", "SS C MM DD", "44 S 20 12 16 W 27 45");

	test_lwpoint_to_latlon_assert_format("POINT(-45.4545 -12.34567)", "DD MM C SS", "12 20 S 44 45 27 W 16");
	test_lwpoint_to_latlon_assert_format("POINT(-45.4545 -12.34567)", "DD SS C MM", "12 44 S 20 45 16 W 27");
	test_lwpoint_to_latlon_assert_format("POINT(-45.4545 -12.34567)", "MM DD C SS", "20 12 S 44 27 45 W 16");
	test_lwpoint_to_latlon_assert_format("POINT(-45.4545 -12.34567)", "MM SS C DD", "20 44 S 12 27 16 W 45");
	test_lwpoint_to_latlon_assert_format("POINT(-45.4545 -12.34567)", "SS DD C MM", "44 12 S 20 16 45 W 27");
	test_lwpoint_to_latlon_assert_format("POINT(-45.4545 -12.34567)", "SS MM C DD", "44 20 S 12 16 27 W 45");

	test_lwpoint_to_latlon_assert_format("POINT(-45.4545 -12.34567)", "DD MM SS C", "12 20 44 S 45 27 16 W");
	test_lwpoint_to_latlon_assert_format("POINT(-45.4545 -12.34567)", "DD SS MM C", "12 44 20 S 45 16 27 W");
	test_lwpoint_to_latlon_assert_format("POINT(-45.4545 -12.34567)", "MM DD SS C", "20 12 44 S 27 45 16 W");
	test_lwpoint_to_latlon_assert_format("POINT(-45.4545 -12.34567)", "MM SS DD C", "20 44 12 S 27 16 45 W");
	test_lwpoint_to_latlon_assert_format("POINT(-45.4545 -12.34567)", "SS DD MM C", "44 12 20 S 16 45 27 W");
	test_lwpoint_to_latlon_assert_format("POINT(-45.4545 -12.34567)", "SS MM DD C", "44 20 12 S 16 27 45 W");
}

/*
 * Test with and without the optional parameters.
 */
static void
test_lwpoint_to_latlon_optional_format(void)
{
	test_lwpoint_to_latlon_assert_format("POINT(21.9999999 1)", "D-M-S-C", "1-0-0-N 22-0-0-E");
	test_lwpoint_to_latlon_assert_format("POINT(21.99999999999 1)", "D-M-S-C", "1-0-0-N 22-0-0-E");

	test_lwpoint_to_latlon_assert_format("POINT(-45.4545 -12.34567)", "DD.DDD", "-12.346 -45.455");
	test_lwpoint_to_latlon_assert_format("POINT(-45.4545 -12.34567)", "DD.DDD C", "12.346 S 45.455 W");
	test_lwpoint_to_latlon_assert_format(
	    "POINT(-45.4545 -12.34567)", "DD.DDD MM.MMM", "-12.000 20.740 -45.000 27.270");
	test_lwpoint_to_latlon_assert_format(
	    "POINT(-45.4545 -12.34567)", "DD.DDD MM.MMM C", "12.000 20.740 S 45.000 27.270 W");
	test_lwpoint_to_latlon_assert_format(
	    "POINT(-45.4545 -12.34567)", "DD.DDD MM.MMM SS.SSS", "-12.000 20.000 44.412 -45.000 27.000 16.200");
	test_lwpoint_to_latlon_assert_format(
	    "POINT(-45.4545 -12.34567)", "DD.DDD MM.MMM SS.SSS C", "12.000 20.000 44.412 S 45.000 27.000 16.200 W");
}

static void
test_lwpoint_to_latlon_oddball_formats(void)
{
	test_lwpoint_to_latlon_assert_format(
	    "POINT(-45.4545 -12.34567)", "DD.DDDMM.MMMSS.SSSC", "12.00020.00044.412S 45.00027.00016.200W");
	test_lwpoint_to_latlon_assert_format("POINT(-45.4545 -12.34567)", "DDMM.MMM", "-1220.740 -4527.270");
	/* "##." will be printed as "##" */
	test_lwpoint_to_latlon_assert_format("POINT(-45.4545 -12.34567)", "DD.MM.MMM", "-1220.740 -4527.270");
}

/*
 * Test using formats that should produce errors.
 */
static void
test_lwpoint_to_latlon_bad_formats(void)
{
	test_lwpoint_to_latlon_assert_error("POINT(1.23456 7.89012)", "DD.DDD SS.SSS");
	test_lwpoint_to_latlon_assert_error("POINT(1.23456 7.89012)", "MM.MMM SS.SSS");
	test_lwpoint_to_latlon_assert_error("POINT(1.23456 7.89012)", "DD.DDD SS.SSS DD");
	test_lwpoint_to_latlon_assert_error("POINT(1.23456 7.89012)", "DD MM SS MM");
	test_lwpoint_to_latlon_assert_error("POINT(1.23456 7.89012)", "DD MM SS SS");
	test_lwpoint_to_latlon_assert_error("POINT(1.23456 7.89012)", "C DD.DDD C");
	test_lwpoint_to_latlon_assert_error("POINT(1.23456 7.89012)",
					    "C \xC2"
					    "DD.DDD");
	test_lwpoint_to_latlon_assert_error("POINT(1.23456 7.89012)", "C DD.DDD \xC2");
	test_lwpoint_to_latlon_assert_error("POINT(1.23456 7.89012)",
					    "C DD\x80"
					    "MM ");
	test_lwpoint_to_latlon_assert_error("POINT(1.23456 7.89012)",
					    "C DD \xFF"
					    "MM");
	test_lwpoint_to_latlon_assert_error("POINT(1.23456 7.89012)",
					    "C DD \xB0"
					    "MM");
	test_lwpoint_to_latlon_assert_error(
	    "POINT(1.23456 7.89012)",
	    "DD.DDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDD");
	test_lwpoint_to_latlon_assert_error(
	    "POINT(1.23456 7.89012)",
	    "DD.DDD jjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjjj");
}

char result[OUT_DOUBLE_BUFFER_SIZE] = {0};

static inline void
assert_lwprint_equal(double d, int precision, const char *expected, const char *file, int line)
{
	lwprint_double(d, precision, result);
	assert_string_equal(result, expected, file, line);
}

#define assert_lwprint_equal(d, precision, expected) \
	assert_lwprint_equal((d), (precision), (expected), __FILE__, __LINE__)

static void
test_lwprint(void)
{
	static const int precision_start = -1;               /* Check for negatives */
	static const int precision_end = OUT_MAX_DIGITS + 2; /* Ask for more digits than available in all cases */

	/* Negative zero should be printed as 0 */
	for (int i = precision_start; i < precision_end; i++)
		assert_lwprint_equal(-0, i, "0");

	/*  2 = 0x4000000000000000
	 * -2 = 0xC000000000000000
	 * Both with exact representation, so we should never see extra digits
	 */
	for (int i = precision_start; i < precision_end; i++)
	{
		assert_lwprint_equal(2.0, i, "2");
		assert_lwprint_equal(-2.0, i, "-2");
	}

	/* 0.3 doesn't have an exact representation but it's the shortest representation for 0x3FD3333333333333
	 * 2.99999999999999988897769753748E-1 = 0x3FD3333333333333
	 */
	assert_lwprint_equal(0.3, 0, "0");
	for (int i = 1; i < precision_end; i++)
	{
		assert_lwprint_equal(0.3, i, "0.3");
		assert_lwprint_equal(2.99999999999999988897769753748E-1, i, "0.3");
	}

	/* 2.5 has an exact representation (0x4004000000000000) */
	assert_lwprint_equal(2.5, 0, "2");
	for (int i = 1; i < precision_end; i++)
	{
		assert_lwprint_equal(2.5, i, "2.5");
	}

	/* Test trailing zeros and rounding
	 * 0.0000000298023223876953125 == 0x3E60000000000000 == 2.98023223876953125E-8
	 */
	assert_lwprint_equal(0.0000000298023223876953125, -1, "0");
	assert_lwprint_equal(0.0000000298023223876953125, 0, "0");
	assert_lwprint_equal(0.0000000298023223876953125, 1, "0");
	assert_lwprint_equal(0.0000000298023223876953125, 2, "0");
	assert_lwprint_equal(0.0000000298023223876953125, 3, "0");
	assert_lwprint_equal(0.0000000298023223876953125, 4, "0");
	assert_lwprint_equal(0.0000000298023223876953125, 5, "0");
	assert_lwprint_equal(0.0000000298023223876953125, 6, "0");
	assert_lwprint_equal(0.0000000298023223876953125, 7, "0");
	assert_lwprint_equal(0.0000000298023223876953125, 8, "0.00000003");
	assert_lwprint_equal(0.0000000298023223876953125, 9, "0.00000003");
	assert_lwprint_equal(0.0000000298023223876953125, 10, "0.0000000298");
	assert_lwprint_equal(0.0000000298023223876953125, 11, "0.0000000298");
	assert_lwprint_equal(0.0000000298023223876953125, 12, "0.000000029802");
	assert_lwprint_equal(0.0000000298023223876953125, 13, "0.0000000298023");
	assert_lwprint_equal(0.0000000298023223876953125, 14, "0.00000002980232");
	assert_lwprint_equal(0.0000000298023223876953125, 15, "0.000000029802322");
	assert_lwprint_equal(0.0000000298023223876953125, 16, "0.0000000298023224");
	assert_lwprint_equal(0.0000000298023223876953125, 17, "0.00000002980232239");
	assert_lwprint_equal(0.0000000298023223876953125, 18, "0.000000029802322388");
	assert_lwprint_equal(0.0000000298023223876953125, 19, "0.0000000298023223877");
	assert_lwprint_equal(0.0000000298023223876953125, 20, "0.0000000298023223877");
	assert_lwprint_equal(0.0000000298023223876953125, 21, "0.000000029802322387695");
	assert_lwprint_equal(0.0000000298023223876953125, 22, "0.0000000298023223876953");
	assert_lwprint_equal(0.0000000298023223876953125, 23, "0.00000002980232238769531");
	assert_lwprint_equal(0.0000000298023223876953125, 24, "0.000000029802322387695312");
	assert_lwprint_equal(0.0000000298023223876953125, 40, "0.000000029802322387695312");

	/* Negative 0 after rounding should be printed as 0 */
	assert_lwprint_equal(-0.0005, 0, "0");
	assert_lwprint_equal(-0.0005, 1, "0");
	assert_lwprint_equal(-0.0005, 2, "0");
	assert_lwprint_equal(-0.0005, 3, "0");
	assert_lwprint_equal(-0.0005, 4, "-0.0005");

	/* Rounding on the first decimal digit */
	assert_lwprint_equal(-2.5, 0, "-2");
	assert_lwprint_equal(-1.5, 0, "-2");
	assert_lwprint_equal(-0.99, 0, "-1");
	assert_lwprint_equal(-0.5, 0, "0");
	assert_lwprint_equal(-0.01, 0, "0");
	assert_lwprint_equal(0.5, 0, "0");
	assert_lwprint_equal(0.99, 0, "1");
	assert_lwprint_equal(1.5, 0, "2");
	assert_lwprint_equal(2.5, 0, "2");

	/* Check rounding */
	assert_lwprint_equal(0.035, 2, "0.04");
	assert_lwprint_equal(0.045, 2, "0.04");
	assert_lwprint_equal(0.04500000000000001, 2, "0.05");
	assert_lwprint_equal(0.077, 2, "0.08");
	assert_lwprint_equal(0.087, 2, "0.09");
	assert_lwprint_equal(1.05, 1, "1");
	assert_lwprint_equal(1.005, 2, "1");
	assert_lwprint_equal(2.05, 1, "2");
	assert_lwprint_equal(2.005, 2, "2");

	for (int i = 0; i < 16; i++)
		assert_lwprint_equal(-0.99999999999999988898, i, "-1");
	for (int i = 16; i < 20; i++)
		assert_lwprint_equal(-0.99999999999999988898, i, "-0.9999999999999999");

	for (int i = 0; i < 16; i++)
		assert_lwprint_equal(0.99999999999999977796, i, "1");
	for (int i = 16; i < 20; i++)
		assert_lwprint_equal(0.99999999999999977796, i, "0.9999999999999998");

	assert_lwprint_equal(0.0999999999999999916733273153113, 0, "0");
	assert_lwprint_equal(-0.0999999999999999916733273153113, 0, "0");
	for (int i = 1; i < 15; i++)
	{
		assert_lwprint_equal(0.0999999999999999916733273153113, i, "0.1");
		assert_lwprint_equal(-0.0999999999999999916733273153113, i, "-0.1");
	}

	assert_lwprint_equal(0.00999999999999999847, 0, "0");
	assert_lwprint_equal(-0.00999999999999999847, 0, "0");
	assert_lwprint_equal(0.00999999999999999847, 1, "0");
	assert_lwprint_equal(-0.00999999999999999847, 1, "0");
	for (int i = 2; i < 15; i++)
	{
		assert_lwprint_equal(0.00999999999999999847, i, "0.01");
		assert_lwprint_equal(-0.00999999999999999847, i, "-0.01");
	}

	/* Test regression changes (output that changed in the tests vs 3.0) */
	/* There is at most 17 significative digits */
	assert_lwprint_equal(-123456789012345.12345678, 20, "-123456789012345.12");
	assert_lwprint_equal(123456789012345.12345678, 20, "123456789012345.12");

	/* Precision is respected (as number of decimal digits) */
	assert_lwprint_equal(92115.51207431706, 12, "92115.51207431706");
	assert_lwprint_equal(463412.82600000006, 12, "463412.82600000006");
	assert_lwprint_equal(463462.2069374289, 12, "463462.2069374289");
	assert_lwprint_equal(-115.17281600000001, OUT_DEFAULT_DECIMAL_DIGITS, "-115.17281600000001");
	assert_lwprint_equal(-115.17281600000001, 12, "-115.172816");
	assert_lwprint_equal(36.11464599999999, OUT_DEFAULT_DECIMAL_DIGITS, "36.11464599999999");
	assert_lwprint_equal(36.11464599999999, 12, "36.114646");
	assert_lwprint_equal(400000, 0, "400000");
	assert_lwprint_equal(400000, 12, "400000");
	assert_lwprint_equal(400000, 20, "400000");
	assert_lwprint_equal(5.0833333333333330372738600999582558870316, 15, "5.083333333333333");
	assert_lwprint_equal(1.4142135623730951, 15, "1.414213562373095");
	assert_lwprint_equal(143.62025166838282, 15, "143.62025166838282");
	assert_lwprint_equal(-30.037497356076827, 15, "-30.037497356076827");
	assert_lwprint_equal(142.92857147299705, 15, "142.92857147299705");
	assert_lwprint_equal(-32.75101196874403, 15, "-32.75101196874403");

	/* Note about this:
	 * 149.57565307617187 == 0x4062B26BC0000000
	 * 149.57565307617188 == 0x4062B26BC0000000
	 *
	 * 0x4062B26BC0000000 == 149.575653076171875
	 * Both if we consider "round to nearest, ties to even" (which is what we use)
	 * or "round to nearest, ties away from zero":
	 * 75 => 80 => 8 for the last digit
	 *
	 * It acts the same way in PostgreSQL:
		# Select '149.57565307617187'::float8, '149.575653076171875'::float8, '149.57565307617188'::float8;
			   float8       |       float8       |       float8
		--------------------+--------------------+--------------------
		 149.57565307617188 | 149.57565307617188 | 149.57565307617188
		(1 row)
	 */
	assert_lwprint_equal(149.57565307617187, 15, "149.57565307617188");
	assert_lwprint_equal(-149.57565307617187, 15, "-149.57565307617188");

	/* Shortest representation is used */
	assert_lwprint_equal(7000109.9999999990686774253845214843750000000000, 8, "7000110");
	assert_lwprint_equal(7000109.9999999990686774253845214843750000000000, 12, "7000109.999999999");

	/* SnapToGrid by itself is not enough to limit output decimals */
	const double d = 526355.92112222222;
	const double gridsize = 0.00001;
	const double gridded = rint(d / gridsize) * gridsize; /* Formula from ptarray_grid_in_place */
	assert_lwprint_equal(gridded, 15, "526355.9211200001");
	assert_lwprint_equal(gridded, 5, "526355.92112");

	/* Test the change towards scientific notation */
	assert_lwprint_equal(nextafter(OUT_MAX_DOUBLE, 0), OUT_MAX_DIGITS, "999999999999999.9");
	assert_lwprint_equal(nextafter(-OUT_MAX_DOUBLE, 0), OUT_MAX_DIGITS, "-999999999999999.9");
	assert_lwprint_equal(OUT_MAX_DOUBLE, OUT_MAX_DIGITS, "1e+15");
	assert_lwprint_equal(-OUT_MAX_DOUBLE, OUT_MAX_DIGITS, "-1e+15");
	assert_lwprint_equal(nextafter(OUT_MAX_DOUBLE, INFINITY), OUT_MAX_DIGITS, "1.0000000000000001e+15");
	assert_lwprint_equal(nextafter(-OUT_MAX_DOUBLE, -INFINITY), OUT_MAX_DIGITS, "-1.0000000000000001e+15");

	assert_lwprint_equal(nextafter(OUT_MIN_DOUBLE, 0), OUT_MAX_DIGITS, "9.999999999999999e-9");
	assert_lwprint_equal(nextafter(-OUT_MIN_DOUBLE, 0), OUT_MAX_DIGITS, "-9.999999999999999e-9");
	assert_lwprint_equal(OUT_MIN_DOUBLE, OUT_MAX_DIGITS, "1e-8");
	assert_lwprint_equal(-OUT_MIN_DOUBLE, OUT_MAX_DIGITS, "-1e-8");
	assert_lwprint_equal(nextafter(OUT_MIN_DOUBLE, INFINITY), OUT_MAX_DIGITS, "0.000000010000000000000002");
	assert_lwprint_equal(nextafter(-OUT_MIN_DOUBLE, -INFINITY), OUT_MAX_DIGITS, "-0.000000010000000000000002");

	/* Big numbers that use scientific notation respect the precision parameter */
	assert_lwprint_equal(9e+300, 0, "9e+300");
	assert_lwprint_equal(9e+300, 15, "9e+300");
	assert_lwprint_equal(-9e+300, 0, "-9e+300");
	assert_lwprint_equal(-9e+300, 15, "-9e+300");
	assert_lwprint_equal(9.000000000000001e+300, 0, "9e+300");
	assert_lwprint_equal(9.000000000000001e+300, 15, "9.000000000000001e+300");
	assert_lwprint_equal(-9.000000000000001e+300, 0, "-9e+300");
	assert_lwprint_equal(-9.000000000000001e+300, 15, "-9.000000000000001e+300");

	assert_lwprint_equal(6917529027641081856.0, 17, "6.917529027641082e+18");
	assert_lwprint_equal(6917529027641081856.0, 16, "6.917529027641082e+18");
	assert_lwprint_equal(6917529027641081856.0, 15, "6.917529027641082e+18");
	assert_lwprint_equal(6917529027641081856.0, 14, "6.91752902764108e+18");
	assert_lwprint_equal(6917529027641081856.0, 13, "6.9175290276411e+18");
	assert_lwprint_equal(6917529027641081856.0, 12, "6.917529027641e+18");
	assert_lwprint_equal(6917529027641081856.0, 11, "6.91752902764e+18");
	assert_lwprint_equal(6917529027641081856.0, 10, "6.9175290276e+18");
	assert_lwprint_equal(6917529027641081856.0, 9, "6.917529028e+18");
	assert_lwprint_equal(6917529027641081856.0, 8, "6.91752903e+18");
	assert_lwprint_equal(6917529027641081856.0, 7, "6.917529e+18");
	assert_lwprint_equal(6917529027641081856.0, 6, "6.917529e+18");
	assert_lwprint_equal(6917529027641081856.0, 5, "6.91753e+18");
	assert_lwprint_equal(6917529027641081856.0, 4, "6.9175e+18");
	assert_lwprint_equal(6917529027641081856.0, 3, "6.918e+18");
	assert_lwprint_equal(6917529027641081856.0, 2, "6.92e+18");
	assert_lwprint_equal(6917529027641081856.0, 1, "6.9e+18");
	assert_lwprint_equal(6917529027641081856.0, 0, "7e+18");

	/* Test special values (+-inf, NaNs) */
	for (int i = precision_start; i < precision_end; i++)
	{
		assert_lwprint_equal(NAN, i, "NaN");
		assert_lwprint_equal(INFINITY, i, "Infinity");
		assert_lwprint_equal(-INFINITY, i, "-Infinity");
	}

	/* Extremes */
	assert_lwprint_equal(2.2250738585072014e-308, OUT_MAX_DIGITS, "2.2250738585072014e-308");
	assert_lwprint_equal(1.7976931348623157e+308, OUT_MAX_DIGITS, "1.7976931348623157e+308");  /* Max */
	assert_lwprint_equal(2.9802322387695312E-8, OUT_MAX_DIGITS, "0.000000029802322387695312"); /* Trailing zeros */
}

/* Helper to test roundtrip of lwprint_double when using enough precision digits (OUT_MAX_DIGITS) */
static inline void
cu_assert_lwprint_roundtrip(double d, const char *file, int line)
{
	char s[OUT_DOUBLE_BUFFER_SIZE] = {0};
	double parsed;

	lwprint_double(d, OUT_MAX_DIGITS, s);
	parsed = atof(s);
	if (parsed != d)
		fprintf(stderr, "[%s:%d]\n Expected: %g\n Obtained: %g\n", file, line, d, parsed);
	CU_assertImplementation(parsed == d, line, "assert_lwprint_roundtrip", file, NULL, CU_FALSE);
}

#define assert_lwprint_roundtrip(d) cu_assert_lwprint_roundtrip((d), __FILE__, __LINE__)

static void
test_lwprint_roundtrip(void)
{
	/* Test roundtrip with the first value outside the range that's always printed as zero */
	assert_lwprint_roundtrip(nextafter(FP_TOLERANCE, 1));
	assert_lwprint_roundtrip(nextafter(-FP_TOLERANCE, -1));

	/* Test roundtrip in around the switch to scientific notation */
	assert_lwprint_roundtrip(nextafter(OUT_MAX_DOUBLE, 0));
	assert_lwprint_roundtrip(nextafter(-OUT_MAX_DOUBLE, 0));
	assert_lwprint_roundtrip(OUT_MAX_DOUBLE);
	assert_lwprint_roundtrip(OUT_MAX_DOUBLE);
	assert_lwprint_roundtrip(nextafter(OUT_MAX_DOUBLE, INFINITY));
	assert_lwprint_roundtrip(nextafter(-OUT_MAX_DOUBLE, -INFINITY));

	/* Test some numbers */
	assert_lwprint_roundtrip(0);
	assert_lwprint_roundtrip(0.0000000298023223876953125);
	assert_lwprint_roundtrip(0.3);
	assert_lwprint_roundtrip(0.5);
	assert_lwprint_roundtrip(7000109.9999999990686774253845214843750000000000);
	assert_lwprint_roundtrip(6917529027641081856.0);
	assert_lwprint_roundtrip(9e+300);
	assert_lwprint_roundtrip(-9e+300);
	assert_lwprint_roundtrip(9.000000000000001e+300);
	assert_lwprint_roundtrip(-9.000000000000001e+300);

	/* Even if we write the **same** number differently as the (compiler) input the roundtrip is guaranteed */
	assert_lwprint_roundtrip(149.57565307617187);
	assert_lwprint_roundtrip(149.57565307617188);
	assert_lwprint_roundtrip(-149.57565307617187);
	assert_lwprint_roundtrip(-149.57565307617188);

	/* Extremes */
	assert_lwprint_roundtrip(2.2250738585072014e-308); /* We normalize small numbers to 0 */
	assert_lwprint_roundtrip(1.7976931348623157e+308);
	assert_lwprint_roundtrip(2.9802322387695312E-8);

	/* Special cases */
	assert_lwprint_roundtrip(-0); /* -0 is considered equal to 0 */

	/* Disabled because Windows / MinGW doesn't like them (#4735)
	 * 	assert_lwprint_roundtrip(INFINITY);
	 *  assert_lwprint_roundtrip(-INFINITY);
	 */

	/* nan is never equal to nan
	 * assert_lwprint_roundtrip(NAN);
	 */
}

static void
test_ryu_pow5factor(void)
{
	CU_ASSERT_EQUAL(pow5Factor(1ull), 0);
	CU_ASSERT_EQUAL(pow5Factor(2ull), 0);
	CU_ASSERT_EQUAL(pow5Factor(5ull), 1);
	CU_ASSERT_EQUAL(pow5Factor(10ull), 1);
	CU_ASSERT_EQUAL(pow5Factor(25ull), 2);
	CU_ASSERT_EQUAL(pow5Factor(125ull), 3);
	CU_ASSERT_EQUAL(pow5Factor(3125ull), 5);
	CU_ASSERT_EQUAL(pow5Factor(42ull), 0);
	CU_ASSERT_EQUAL(pow5Factor(42 * 5 * 5 * 5ull), 3);
	CU_ASSERT_EQUAL(pow5Factor(7450580596923828125ull), 27);
	CU_ASSERT_EQUAL(pow5Factor(18446744073709551615ull), 1);
	CU_ASSERT_EQUAL(pow5Factor(18446744073709551614ull), 0);
}

static void
test_lwgeom_summary_nested_polygon(void)
{
	LWGEOM *geom = lwgeom_from_wkt("POLYGON((0 0,1 0,1 1,0 0))", LW_PARSER_CHECK_NONE);
	char *summary = lwgeom_summary(geom, 512);
	CU_ASSERT_PTR_NOT_NULL(strstr(summary, "ring 0 has 4 points"));
	lwfree(summary);
	lwgeom_free(geom);
}

/*
** Callback used by the test harness to register the tests in this file.
*/
void print_suite_setup(void);
void
print_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("printing", NULL, NULL);
	PG_ADD_TEST(suite, test_lwpoint_to_latlon_default_format);
	PG_ADD_TEST(suite, test_lwpoint_to_latlon_precise_seconds);
	PG_ADD_TEST(suite, test_lwpoint_to_latlon_format_orders);
	PG_ADD_TEST(suite, test_lwpoint_to_latlon_optional_format);
	PG_ADD_TEST(suite, test_lwpoint_to_latlon_oddball_formats);
	PG_ADD_TEST(suite, test_lwpoint_to_latlon_bad_formats);
	PG_ADD_TEST(suite, test_lwgeom_summary_nested_polygon);
	PG_ADD_TEST(suite, test_lwpoint_from_latlon);
	PG_ADD_TEST(suite, test_lwpoint_from_latlon_template);
	PG_ADD_TEST(suite, test_lwpoint_from_latlon_signed_zero);
	PG_ADD_TEST(suite, test_lwpoint_from_latlon_precise_seconds);
	PG_ADD_TEST(suite, test_lwpoint_from_latlon_whole_minutes);
	PG_ADD_TEST(suite, test_lwpoint_from_latlon_locale);
	PG_ADD_TEST(suite, test_lwprint);
	PG_ADD_TEST(suite, test_lwprint_roundtrip);
	PG_ADD_TEST(suite, test_ryu_pow5factor);
}

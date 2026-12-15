/*
 * PostGIS Raster - Raster Types for PostGIS
 *
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 * Copyright (C) 2013 Regents of the University of California
 *   <bkpark@ucdavis.edu>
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
#include "../../loader/rtloader_encoding.h"

#ifdef POSTGIS_PGSQL_VERSION
/* Keep server headers out of this GDAL-linked frontend test: both define stat. */
enum
{
	TEST_PG_UTF8 = 6,
	TEST_PG_SJIS = 35
};
#endif

static void
test_ascii_casefold_preserves_multibyte_trail(void)
{
#ifdef POSTGIS_PGSQL_VERSION
	char value[] = {'R', (char)0x83, 'A', '\0'};
	rtloader_ascii_strtolower_encoding(value, TEST_PG_SJIS);
	CU_ASSERT_EQUAL(value[0], 'r');
	CU_ASSERT_EQUAL((unsigned char)value[1], 0x83);
	CU_ASSERT_EQUAL(value[2], 'A');

	char utf8[] = "Foldßİ列";
	rtloader_ascii_strtolower_encoding(utf8, TEST_PG_UTF8);
	CU_ASSERT_STRING_EQUAL(utf8, "foldßİ列");
#endif
}

static void
test_raster_basename(void)
{
	CU_ASSERT_STRING_EQUAL(rtloader_basename("tile.tif"), "tile.tif");
	CU_ASSERT_STRING_EQUAL(rtloader_basename("/tile.tif"), "tile.tif");
#ifdef _WIN32
	CU_ASSERT_STRING_EQUAL(rtloader_basename("C:\\tiles/more\\a.tif"), "a.tif");
	CU_ASSERT_STRING_EQUAL(rtloader_basename("C:\\tiles/a.tif"), "a.tif");
#else
	CU_ASSERT_STRING_EQUAL(rtloader_basename("/tiles/a\\b.tif"), "a\\b.tif");
	CU_ASSERT_STRING_EQUAL(rtloader_basename("bostonaerials2008\\tile.jpg"), "bostonaerials2008\\tile.jpg");
#endif
}

static void
test_rgb_to_hsv(void)
{
	double rgb[3] = {0, 0, 0};
	double hsv[3] = {0, 0, 0};

	rt_util_rgb_to_hsv(rgb, hsv);
	CU_ASSERT_DOUBLE_EQUAL(hsv[0], 0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(hsv[1], 0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(hsv[2], 0, DBL_EPSILON);

	rgb[0] = 0;
	rgb[1] = 0;
	rgb[2] = 1;
	rt_util_rgb_to_hsv(rgb, hsv);
	CU_ASSERT_DOUBLE_EQUAL(hsv[0], 2 / 3., DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(hsv[1], 1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(hsv[2], 1, DBL_EPSILON);

	rgb[0] = 0;
	rgb[1] = 0.25;
	rgb[2] = 0.5;
	rt_util_rgb_to_hsv(rgb, hsv);
	CU_ASSERT_DOUBLE_EQUAL(hsv[0], 7 / 12., DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(hsv[1], 1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(hsv[2], 0.5, DBL_EPSILON);

	rgb[0] = 0.5;
	rgb[1] = 1;
	rgb[2] = 0.5;
	rt_util_rgb_to_hsv(rgb, hsv);
	CU_ASSERT_DOUBLE_EQUAL(hsv[0], 1 / 3., DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(hsv[1], 0.5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(hsv[2], 1, DBL_EPSILON);

	rgb[0] = 0.2;
	rgb[1] = 0.4;
	rgb[2] = 0.4;
	rt_util_rgb_to_hsv(rgb, hsv);
	CU_ASSERT_DOUBLE_EQUAL(hsv[0], 0.5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(hsv[1], 0.5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(hsv[2], 0.4, DBL_EPSILON);
}

static void
test_hsv_to_rgb(void)
{
	double hsv[3] = {0, 0, 0};
	double rgb[3] = {0, 0, 0};

	rt_util_hsv_to_rgb(hsv, rgb);
	CU_ASSERT_DOUBLE_EQUAL(rgb[0], 0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rgb[1], 0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rgb[2], 0, DBL_EPSILON);

	hsv[0] = 2 / 3.;
	hsv[1] = 1;
	hsv[2] = 1;
	rt_util_hsv_to_rgb(hsv, rgb);
	CU_ASSERT_DOUBLE_EQUAL(rgb[0], 0., DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rgb[1], 0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rgb[2], 1, DBL_EPSILON);

	hsv[0] = 7 / 12.;
	hsv[1] = 1;
	hsv[2] = 0.5;
	rt_util_hsv_to_rgb(hsv, rgb);
	CU_ASSERT_DOUBLE_EQUAL(rgb[0], 0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rgb[1], 0.25, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rgb[2], 0.5, DBL_EPSILON);

	hsv[0] = 1 / 3.;
	hsv[1] = 0.5;
	hsv[2] = 1;
	rt_util_hsv_to_rgb(hsv, rgb);
	CU_ASSERT_DOUBLE_EQUAL(rgb[0], 0.5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rgb[1], 1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rgb[2], 0.5, DBL_EPSILON);

	hsv[0] = 0.5;
	hsv[1] = 0.5;
	hsv[2] = 0.4;
	rt_util_hsv_to_rgb(hsv, rgb);
	CU_ASSERT_DOUBLE_EQUAL(rgb[0], 0.2, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rgb[1], 0.4, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rgb[2], 0.4, DBL_EPSILON);
}

static void
test_util_gdal_open(void)
{
	extern char *gdal_enabled_drivers;
	char *saved_drivers = gdal_enabled_drivers;
	/* The legacy VSICURL gate also covers local VSI paths. */
	const char *path = "/vsisubfile/0," POSTGIS_TOP_SRC_DIR "/raster/test/regress/loader/testraster.tif";
	GDALDatasetH ds;

	rt_util_gdal_register_all(1);

	/* all drivers disabled */
	gdal_enabled_drivers = GDAL_DISABLE_ALL;
	ds = rt_util_gdal_open("/tmp/foo", GA_ReadOnly, 0);
	CU_ASSERT(ds == NULL);

	gdal_enabled_drivers = "GTiff " GDAL_VSICURL;
	rt_util_gdal_set_vsi_enabled(false);
	cu_error_msg_reset();
	ds = rt_util_gdal_open(path, GA_ReadOnly, 0);
#if POSTGIS_GDAL_VERSION >= 30600
	CU_ASSERT_PTR_NOT_NULL(ds);
#else
	CU_ASSERT_PTR_NULL(ds);
	CU_ASSERT_STRING_EQUAL(cu_error_msg, "rt_util_gdal_open: Cannot open VSICURL file. VSICURL disabled");
#endif
	if (ds)
		GDALClose(ds);

	/* GDAL before 3.6 cannot prove this nested path is local. */
	rt_util_gdal_set_vsi_enabled(true);
	gdal_enabled_drivers = "GTiff " GDAL_VSICURL;
	cu_error_msg_reset();
	ds = rt_util_gdal_open(path, GA_ReadOnly, 0);
	CU_ASSERT_PTR_NOT_NULL(ds);
	if (ds)
		GDALClose(ds);

	cu_error_msg_reset();
	gdal_enabled_drivers = saved_drivers;
	rt_util_gdal_set_vsi_enabled(true);
}

static void
test_util_gdal_path_policy(void)
{
	extern char *gdal_enabled_drivers;
	char *saved_drivers = gdal_enabled_drivers;
	const char *local_zip =
	    "/vsizip/" POSTGIS_TOP_SRC_DIR "/raster/test/regress/loader/testraster.zip/testraster.tif";
	static const char *const nested_handlers[] = {
	    "/vsizip//vsis3/bucket/a.zip/a.tif",
	    "/vsitar//vsigs/b/a.tar/a.tif",
	    "/vsisubfile/0_100,/vsis3/bucket/a.tif",
	};

	gdal_enabled_drivers = "GTiff";
	rt_util_gdal_set_vsi_enabled(false);
	CU_ASSERT_FALSE(rt_util_gdal_vsi_allowed(NULL));
	for (uint32_t i = 0; i < 3; i++)
		CU_ASSERT_FALSE(rt_util_gdal_vsi_allowed(nested_handlers[i]));
#if POSTGIS_GDAL_VERSION >= 30600
	CU_ASSERT_TRUE(rt_util_gdal_vsi_allowed(local_zip));
#else
	/* Without VSIIsLocal(), even a local archive cannot be distinguished safely. */
	CU_ASSERT_FALSE(rt_util_gdal_vsi_allowed(local_zip));
#endif
	CU_ASSERT_TRUE(rt_util_gdal_vsi_allowed("/vsimem/a.tif"));
	CU_ASSERT_TRUE(rt_util_gdal_vsi_allowed("/tmp/a.tif"));

	gdal_enabled_drivers = "GTiff VSICURL";
	rt_util_gdal_set_vsi_enabled(true);
	for (uint32_t i = 0; i < 3; i++)
		CU_ASSERT_TRUE(rt_util_gdal_vsi_allowed(nested_handlers[i]));

	gdal_enabled_drivers = saved_drivers;
	rt_util_gdal_set_vsi_enabled(true);
}

/* register tests */
void misc_suite_setup(void);
void
misc_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("misc", NULL, NULL);
	PG_ADD_TEST(suite, test_rgb_to_hsv);
	PG_ADD_TEST(suite, test_ascii_casefold_preserves_multibyte_trail);
	PG_ADD_TEST(suite, test_raster_basename);
	PG_ADD_TEST(suite, test_hsv_to_rgb);
	PG_ADD_TEST(suite, test_util_gdal_open);
	PG_ADD_TEST(suite, test_util_gdal_path_policy);
}

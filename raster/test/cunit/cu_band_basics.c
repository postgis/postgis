/*
 * PostGIS Raster - Raster Types for PostGIS
 *
 * Copyright (C) 2018 Bborie Park <dustymugs@gmail.com>
 * Copyright (C) 2012 Regents of the University of California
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
#include "gdal_version.h"

static void
test_band_metadata(void)
{
	rt_raster rast = NULL;
	uint8_t *data = NULL;
	rt_band band = NULL;
	int width = 5;
	int height = 5;
	bool temp = false;
	double val = 0;
	char *path = POSTGIS_TOP_SRC_DIR "/raster/test/regress/loader/testraster.tif";
	uint8_t extband = 0;
	int x;
	int y;

	/* inline band */
	data = rtalloc(sizeof(uint8_t) * width * height);
	CU_ASSERT_PTR_NOT_NULL_FATAL(data);
	memset(data, 0, sizeof(uint8_t) * width * height);

	band = rt_band_new_inline(width, height, PT_8BUI, 0, 0, data);
	CU_ASSERT_PTR_NOT_NULL_FATAL(band);

	/* isoffline */
	CU_ASSERT(!rt_band_is_offline(band));

	CU_ASSERT_EQUAL(rt_band_get_file_size(band), 0);
	CU_ASSERT_EQUAL(rt_band_get_file_timestamp(band), 0);

	/* data */
	CU_ASSERT(rt_band_get_data(band) != NULL);

	/* ownsdata */
	CU_ASSERT(!rt_band_get_ownsdata_flag(band));
	rt_band_set_ownsdata_flag(band, 1);
	CU_ASSERT(rt_band_get_ownsdata_flag(band));

	/* dimensions */
	CU_ASSERT_EQUAL(rt_band_get_width(band), width);
	CU_ASSERT_EQUAL(rt_band_get_height(band), height);

	/* pixtype */
	CU_ASSERT_EQUAL(rt_band_get_pixtype(band), PT_8BUI);

	/* hasnodata */
	CU_ASSERT(!rt_band_get_hasnodata_flag(band));
	rt_band_set_hasnodata_flag(band, 1);
	CU_ASSERT(rt_band_get_hasnodata_flag(band));

	/* nodataval */
	CU_ASSERT_TRUE(rt_band_set_nodata(band, 0, &temp));
	CU_ASSERT(!temp);
	CU_ASSERT_TRUE(rt_band_get_nodata(band, &val));
	CU_ASSERT_DOUBLE_EQUAL(val, 0, DBL_EPSILON);

	/* clamped nodataval */
	CU_ASSERT_TRUE(rt_band_set_nodata(band, -1, &temp));
	CU_ASSERT(temp);
	CU_ASSERT_TRUE(rt_band_get_nodata(band, &val));
	CU_ASSERT_DOUBLE_EQUAL(val, 0, DBL_EPSILON);

	/* isnodata */
	CU_ASSERT(!rt_band_get_isnodata_flag(band));
	CU_ASSERT_TRUE(rt_band_check_is_nodata(band));
	CU_ASSERT(rt_band_get_isnodata_flag(band));

	rt_band_destroy(band);
	band = NULL;
	data = NULL;
	rast = NULL;

	/* offline band */
	width = 10;
	height = 10;
	band = rt_band_new_offline(width, height, PT_8BUI, 0, 0, 2, path);
	CU_ASSERT_PTR_NOT_NULL_FATAL(band);

	rast = rt_raster_new(width, height);
	CU_ASSERT(rast != NULL);
	rt_raster_set_offsets(rast, 80, 80);
	CU_ASSERT_NOT_EQUAL(rt_raster_add_band(rast, band, 0), -1);

	/* isoffline */
	CU_ASSERT(rt_band_is_offline(band));

	/* ext path */
	CU_ASSERT_STRING_EQUAL(rt_band_get_ext_path(band), path);

	CU_ASSERT_EQUAL(rt_band_get_file_size(band), 13674);
	CU_ASSERT_NOT_EQUAL(rt_band_get_file_timestamp(band), 0);

	/* ext band number */
	CU_ASSERT_TRUE(rt_band_get_ext_band_num(band, &extband));
	CU_ASSERT_EQUAL(extband, 2);

	/* band data */
	CU_ASSERT_TRUE(rt_band_load_offline_data(band));
	CU_ASSERT(rt_band_get_data(band) != NULL);

	for (x = 0; x < width; x++)
	{
		for (y = 0; y < height; y++)
		{
			CU_ASSERT_TRUE(rt_band_get_pixel(band, x, y, &val, NULL));
			CU_ASSERT_DOUBLE_EQUAL(val, 0, 1.);
		}
	}

	/* test rt_band_check_is_nodata */
	rtdealloc(band->data.offline.mem);
	band->data.offline.mem = NULL;
	CU_ASSERT_FALSE(rt_band_check_is_nodata(band));

	cu_free_raster(rast);
}

#if GDAL_VERSION_NUM >= 3090000
static uint32_t gdal_network_mock_calls;

/* GDAL's VSI plugin stat callback: the int result and -1 for failure are its contract. */
static int
test_vsi_mock_stat(void *user_data, const char *filename, VSIStatBufL *stat_buf, int flags)
{
	(void)user_data;
	(void)filename;
	(void)stat_buf;
	(void)flags;
	gdal_network_mock_calls++;
	return -1;
}

static void *
test_vsi_mock_open(void *user_data, const char *filename, const char *access)
{
	(void)user_data;
	(void)filename;
	(void)access;
	gdal_network_mock_calls++;
	return NULL;
}

static void
test_band_metadata_stat_policy(void)
{
	const char *path = "/vsicurl/http://example.invalid/mock-postgis-stat-test.tif";
	rt_band band = rt_band_new_offline(1, 1, PT_8BUI, 0, 0, 0, path);
	extern bool enable_outdb_rasters;
	extern char *gdal_enabled_drivers;
	bool saved_outdb = enable_outdb_rasters;
	char *saved_drivers = gdal_enabled_drivers;

	CU_ASSERT_PTR_NOT_NULL_FATAL(band);
	enable_outdb_rasters = true;
	gdal_enabled_drivers = "GTiff";
	rt_util_gdal_set_vsi_enabled(false);
	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(rt_util_gdal_open(path, GA_ReadOnly, 0));
	CU_ASSERT_STRING_EQUAL(cu_error_msg, "rt_util_gdal_open: Cannot open VSICURL file. VSICURL disabled");
	cu_error_msg_reset();
	CU_ASSERT_EQUAL(rt_band_get_file_size(band), 0);
	CU_ASSERT_STRING_EQUAL(cu_error_msg, "rt_band_get_file_size: Cannot stat VSICURL file. VSICURL disabled");
	cu_error_msg_reset();
	CU_ASSERT_EQUAL(rt_band_get_file_timestamp(band), 0);
	CU_ASSERT_STRING_EQUAL(cu_error_msg, "rt_band_get_file_timestamp: Cannot stat VSICURL file. VSICURL disabled");

	/* Enabling VSICURL makes the path eligible; no network I/O is attempted. */
	gdal_enabled_drivers = "GTiff VSICURL";
	rt_util_gdal_set_vsi_enabled(true);
	CU_ASSERT_TRUE(rt_util_gdal_vsi_allowed(path));

	rt_band_destroy(band);
	enable_outdb_rasters = saved_outdb;
	gdal_enabled_drivers = saved_drivers;
	rt_util_gdal_set_vsi_enabled(true);
}

static void
test_gdal_network_handler_policy(void)
{
	static const char *const paths[] = {
	    "/vsizip//vsis3/bucket/a.zip/a.tif",
	    "/vsitar//vsigs/b/a.tar/a.tif",
	    "/vsisubfile/0_100,/vsis3/bucket/a.tif",
	};
	extern char *gdal_enabled_drivers;
	char *saved_drivers = gdal_enabled_drivers;
	const char *local_zip =
	    "/vsizip/" POSTGIS_TOP_SRC_DIR "/raster/test/regress/loader/testraster.zip/testraster.tif";
	VSIFilesystemPluginCallbacksStruct *callbacks = VSIAllocFilesystemPluginCallbacksStruct();
	callbacks->pUserData = &gdal_network_mock_calls;
	callbacks->stat = test_vsi_mock_stat;
	callbacks->open = test_vsi_mock_open;
	CU_ASSERT_EQUAL(VSIInstallPluginHandler("/vsis3/", callbacks), 0);
	CU_ASSERT_EQUAL(VSIInstallPluginHandler("/vsigs/", callbacks), 0);
	rt_util_gdal_register_all(1);

	gdal_enabled_drivers = "GTiff";
	rt_util_gdal_set_vsi_enabled(false);
	for (uint32_t i = 0; i < 3; i++)
	{
		uint32_t calls = gdal_network_mock_calls;
		CU_ASSERT_FALSE(rt_util_gdal_vsi_allowed(paths[i]));
		cu_error_msg_reset();
		CU_ASSERT_PTR_NULL(rt_util_gdal_open(paths[i], GA_ReadOnly, 0));
		CU_ASSERT_STRING_EQUAL(cu_error_msg, "rt_util_gdal_open: Cannot open VSICURL file. VSICURL disabled");
		CU_ASSERT_EQUAL(gdal_network_mock_calls, calls);
	}
	CU_ASSERT_TRUE(rt_util_gdal_vsi_allowed(local_zip));

	gdal_enabled_drivers = "GTiff VSICURL";
	rt_util_gdal_set_vsi_enabled(true);
	for (uint32_t i = 0; i < 3; i++)
	{
		uint32_t calls = gdal_network_mock_calls;
		CU_ASSERT_TRUE(rt_util_gdal_vsi_allowed(paths[i]));
		CU_ASSERT_PTR_NULL(rt_util_gdal_open(paths[i], GA_ReadOnly, 0));
		CU_ASSERT_TRUE(gdal_network_mock_calls > calls);
	}

	gdal_enabled_drivers = saved_drivers;
	rt_util_gdal_set_vsi_enabled(true);
	CU_ASSERT_EQUAL(VSIRemovePluginHandler("/vsis3/"), 0);
	CU_ASSERT_EQUAL(VSIRemovePluginHandler("/vsigs/"), 0);
	VSIFreeFilesystemPluginCallbacksStruct(callbacks);
}

#endif

static void
test_band_pixtype_1BB(void)
{
	rt_pixtype pixtype = PT_1BB;
	uint8_t *data = NULL;
	rt_band band = NULL;
	int width = 5;
	int height = 5;
	bool success = false;
	bool clamped = false;
	double val = 0;
	int x;
	int y;

	/* inline band */
	data = rtalloc(rt_pixtype_size(pixtype) * width * height);
	CU_ASSERT_PTR_NOT_NULL_FATAL(data);
	memset(data, 0, rt_pixtype_size(pixtype) * width * height);

	band = rt_band_new_inline(width, height, pixtype, 0, 0, data);
	CU_ASSERT_PTR_NOT_NULL_FATAL(band);
	rt_band_set_ownsdata_flag(band, 1);
	CU_ASSERT(rt_band_get_ownsdata_flag(band));

	success = rt_band_set_nodata(band, 1, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);

	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 1, DBL_EPSILON);
	success = rt_band_set_nodata(band, 0, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 0, DBL_EPSILON);

	success = rt_band_set_nodata(band, 2, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(clamped);

	success = rt_band_set_nodata(band, 3, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(clamped);

	success = rt_band_set_pixel(band, 0, 0, 2, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(clamped);

	success = rt_band_set_pixel(band, 0, 0, 3, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(clamped);

	for (x = 0; x < rt_band_get_width(band); ++x)
	{
		for (y = 0; y < rt_band_get_height(band); ++y)
		{
			success = rt_band_set_pixel(band, x, y, 1, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 1, DBL_EPSILON);

			success = rt_band_set_pixel(band, x, y, 0, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 0, DBL_EPSILON);
		}
	}

	rt_band_destroy(band);
}

static void
test_band_pixtype_2BUI(void)
{
	rt_pixtype pixtype = PT_2BUI;
	uint8_t *data = NULL;
	rt_band band = NULL;
	int width = 5;
	int height = 5;
	bool success = false;
	bool clamped = false;
	double val = 0;
	int x;
	int y;

	/* inline band */
	data = rtalloc(rt_pixtype_size(pixtype) * width * height);
	CU_ASSERT_PTR_NOT_NULL_FATAL(data);
	memset(data, 0, rt_pixtype_size(pixtype) * width * height);

	band = rt_band_new_inline(width, height, pixtype, 0, 0, data);
	CU_ASSERT_PTR_NOT_NULL_FATAL(band);
	rt_band_set_ownsdata_flag(band, 1);
	CU_ASSERT(rt_band_get_ownsdata_flag(band));

	success = rt_band_set_nodata(band, 1, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 1, DBL_EPSILON);

	success = rt_band_set_nodata(band, 0, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 0, DBL_EPSILON);

	success = rt_band_set_nodata(band, 2, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 2, DBL_EPSILON);

	success = rt_band_set_nodata(band, 3, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 3, DBL_EPSILON);

	success = rt_band_set_nodata(band, 4, &clamped); /* invalid: out of range */
	CU_ASSERT_TRUE(success);
	CU_ASSERT(clamped);

	success = rt_band_set_nodata(band, 5, &clamped); /* invalid: out of range */
	CU_ASSERT_TRUE(success);
	CU_ASSERT(clamped);

	success = rt_band_set_pixel(band, 0, 0, 4, &clamped); /* out of range */
	CU_ASSERT_TRUE(success);
	CU_ASSERT(clamped);

	success = rt_band_set_pixel(band, 0, 0, 5, &clamped); /* out of range */
	CU_ASSERT_TRUE(success);
	CU_ASSERT(clamped);

	for (x = 0; x < rt_band_get_width(band); ++x)
	{
		for (y = 0; y < rt_band_get_height(band); ++y)
		{
			success = rt_band_set_pixel(band, x, y, 1, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 1, DBL_EPSILON);

			success = rt_band_set_pixel(band, x, y, 2, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 2, DBL_EPSILON);

			success = rt_band_set_pixel(band, x, y, 3, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 3, DBL_EPSILON);
		}
	}

	rt_band_destroy(band);
}

static void
test_band_pixtype_4BUI(void)
{
	rt_pixtype pixtype = PT_4BUI;
	uint8_t *data = NULL;
	rt_band band = NULL;
	int width = 5;
	int height = 5;
	bool success = false;
	bool clamped = false;
	double val = 0;
	int x;
	int y;

	/* inline band */
	data = rtalloc(rt_pixtype_size(pixtype) * width * height);
	CU_ASSERT_PTR_NOT_NULL_FATAL(data);
	memset(data, 0, rt_pixtype_size(pixtype) * width * height);

	band = rt_band_new_inline(width, height, pixtype, 0, 0, data);
	CU_ASSERT_PTR_NOT_NULL_FATAL(band);
	rt_band_set_ownsdata_flag(band, 1);
	CU_ASSERT(rt_band_get_ownsdata_flag(band));

	success = rt_band_set_nodata(band, 1, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 1, DBL_EPSILON);

	success = rt_band_set_nodata(band, 0, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 0, DBL_EPSILON);

	success = rt_band_set_nodata(band, 2, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 2, DBL_EPSILON);

	success = rt_band_set_nodata(band, 4, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 4, DBL_EPSILON);

	success = rt_band_set_nodata(band, 8, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 8, DBL_EPSILON);

	success = rt_band_set_nodata(band, 15, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 15, DBL_EPSILON);

	success = rt_band_set_nodata(band, 16, &clamped); /* out of value range */
	CU_ASSERT_TRUE(success);
	CU_ASSERT(clamped);

	success = rt_band_set_nodata(band, 17, &clamped); /* out of value range */
	CU_ASSERT_TRUE(success);
	CU_ASSERT(clamped);

	success = rt_band_set_pixel(band, 0, 0, 35, &clamped); /* out of value range */
	CU_ASSERT_TRUE(success);
	CU_ASSERT(clamped);

	for (x = 0; x < rt_band_get_width(band); ++x)
	{
		for (y = 0; y < rt_band_get_height(band); ++y)
		{
			success = rt_band_set_pixel(band, x, y, 1, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 1, DBL_EPSILON);

			success = rt_band_set_pixel(band, x, y, 3, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 3, DBL_EPSILON);

			success = rt_band_set_pixel(band, x, y, 7, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 7, DBL_EPSILON);

			success = rt_band_set_pixel(band, x, y, 15, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 15, DBL_EPSILON);
		}
	}

	rt_band_destroy(band);
}

static void
test_band_pixtype_8BUI(void)
{
	rt_pixtype pixtype = PT_8BUI;
	uint8_t *data = NULL;
	rt_band band = NULL;
	int width = 5;
	int height = 5;
	bool success = false;
	bool clamped = false;
	double val = 0;
	int x;
	int y;

	/* inline band */
	data = rtalloc(rt_pixtype_size(pixtype) * width * height);
	CU_ASSERT_PTR_NOT_NULL_FATAL(data);
	memset(data, 0, rt_pixtype_size(pixtype) * width * height);

	band = rt_band_new_inline(width, height, pixtype, 0, 0, data);
	CU_ASSERT_PTR_NOT_NULL_FATAL(band);
	rt_band_set_ownsdata_flag(band, 1);
	CU_ASSERT(rt_band_get_ownsdata_flag(band));

	success = rt_band_set_nodata(band, 1, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 1, DBL_EPSILON);

	success = rt_band_set_nodata(band, 0, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 0, DBL_EPSILON);

	success = rt_band_set_nodata(band, 2, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 2, DBL_EPSILON);

	success = rt_band_set_nodata(band, 4, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 4, DBL_EPSILON);

	success = rt_band_set_nodata(band, 8, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 8, DBL_EPSILON);

	success = rt_band_set_nodata(band, 15, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 15, DBL_EPSILON);

	success = rt_band_set_nodata(band, 31, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 31, DBL_EPSILON);

	success = rt_band_set_nodata(band, 255, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 255, DBL_EPSILON);

	success = rt_band_set_nodata(band, 256, &clamped); /* out of value range */
	CU_ASSERT_TRUE(success);
	CU_ASSERT(clamped);

	success = rt_band_set_pixel(band, 0, 0, 256, &clamped); /* out of value range */
	CU_ASSERT_TRUE(success);
	CU_ASSERT(clamped);

	for (x = 0; x < rt_band_get_width(band); ++x)
	{
		for (y = 0; y < rt_band_get_height(band); ++y)
		{
			success = rt_band_set_pixel(band, x, y, 31, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 31, DBL_EPSILON);

			success = rt_band_set_pixel(band, x, y, 255, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 255, DBL_EPSILON);

			success = rt_band_set_pixel(band, x, y, 1, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 1, DBL_EPSILON);
		}
	}

	rt_band_destroy(band);
}

static void
test_band_pixtype_8BSI(void)
{
	rt_pixtype pixtype = PT_8BSI;
	uint8_t *data = NULL;
	rt_band band = NULL;
	int width = 5;
	int height = 5;
	bool success = false;
	bool clamped = false;
	double val = 0;
	int x;
	int y;

	/* inline band */
	data = rtalloc(rt_pixtype_size(pixtype) * width * height);
	CU_ASSERT_PTR_NOT_NULL_FATAL(data);
	memset(data, 0, rt_pixtype_size(pixtype) * width * height);

	band = rt_band_new_inline(width, height, pixtype, 0, 0, data);
	CU_ASSERT_PTR_NOT_NULL_FATAL(band);
	rt_band_set_ownsdata_flag(band, 1);
	CU_ASSERT(rt_band_get_ownsdata_flag(band));

	success = rt_band_set_nodata(band, 1, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 1, DBL_EPSILON);

	success = rt_band_set_nodata(band, 0, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 0, DBL_EPSILON);

	success = rt_band_set_nodata(band, 2, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 2, DBL_EPSILON);

	success = rt_band_set_nodata(band, 4, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 4, DBL_EPSILON);

	success = rt_band_set_nodata(band, 8, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 8, DBL_EPSILON);

	success = rt_band_set_nodata(band, 15, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 15, DBL_EPSILON);

	success = rt_band_set_nodata(band, 31, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 31, DBL_EPSILON);

	success = rt_band_set_nodata(band, -127, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, -127, DBL_EPSILON);

	success = rt_band_set_nodata(band, 127, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 127, DBL_EPSILON);

	/* out of range (-127..127) */
	success = rt_band_set_nodata(band, -129, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(clamped);

	/* out of range (-127..127) */
	success = rt_band_set_nodata(band, 129, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(clamped);

	/* out of range (-127..127) */
	success = rt_band_set_pixel(band, 0, 0, -129, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(clamped);

	/* out of range (-127..127) */
	success = rt_band_set_pixel(band, 0, 0, 129, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(clamped);

	for (x = 0; x < rt_band_get_width(band); ++x)
	{
		for (y = 0; y < rt_band_get_height(band); ++y)
		{
			success = rt_band_set_pixel(band, x, y, 31, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 31, DBL_EPSILON);

			success = rt_band_set_pixel(band, x, y, 1, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 1, DBL_EPSILON);

			success = rt_band_set_pixel(band, x, y, -127, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, -127, DBL_EPSILON);

			success = rt_band_set_pixel(band, x, y, 127, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 127, DBL_EPSILON);
		}
	}

	rt_band_destroy(band);
}

static void
test_band_pixtype_16BUI(void)
{
	rt_pixtype pixtype = PT_16BUI;
	uint8_t *data = NULL;
	rt_band band = NULL;
	int width = 5;
	int height = 5;
	bool success = false;
	bool clamped = false;
	double val = 0;
	int x;
	int y;

	/* inline band */
	data = rtalloc(rt_pixtype_size(pixtype) * width * height);
	CU_ASSERT_PTR_NOT_NULL_FATAL(data);
	memset(data, 0, rt_pixtype_size(pixtype) * width * height);

	band = rt_band_new_inline(width, height, pixtype, 0, 0, data);
	CU_ASSERT_PTR_NOT_NULL_FATAL(band);
	rt_band_set_ownsdata_flag(band, 1);
	CU_ASSERT(rt_band_get_ownsdata_flag(band));

	success = rt_band_set_nodata(band, 1, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 1, DBL_EPSILON);

	success = rt_band_set_nodata(band, 0, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 0, DBL_EPSILON);

	success = rt_band_set_nodata(band, 31, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 31, DBL_EPSILON);

	success = rt_band_set_nodata(band, 255, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 255, DBL_EPSILON);

	success = rt_band_set_nodata(band, 65535, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 65535, DBL_EPSILON);

	success = rt_band_set_nodata(band, 65536, &clamped); /* out of range */
	CU_ASSERT_TRUE(success);
	CU_ASSERT(clamped);

	/* out of value range */
	success = rt_band_set_pixel(band, 0, 0, 65536, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(clamped);

	/* out of dimensions range */
	success = rt_band_set_pixel(band, rt_band_get_width(band), 0, 0, &clamped);
	CU_ASSERT_FALSE(success);

	for (x = 0; x < rt_band_get_width(band); ++x)
	{
		for (y = 0; y < rt_band_get_height(band); ++y)
		{
			success = rt_band_set_pixel(band, x, y, 255, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 255, DBL_EPSILON);

			success = rt_band_set_pixel(band, x, y, 65535, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 65535, DBL_EPSILON);
		}
	}

	rt_band_destroy(band);
}

static void
test_band_pixtype_16BSI(void)
{
	rt_pixtype pixtype = PT_16BSI;
	uint8_t *data = NULL;
	rt_band band = NULL;
	int width = 5;
	int height = 5;
	bool success = false;
	bool clamped = false;
	double val = 0;
	int x;
	int y;

	/* inline band */
	data = rtalloc(rt_pixtype_size(pixtype) * width * height);
	CU_ASSERT_PTR_NOT_NULL_FATAL(data);
	memset(data, 0, rt_pixtype_size(pixtype) * width * height);

	band = rt_band_new_inline(width, height, pixtype, 0, 0, data);
	CU_ASSERT_PTR_NOT_NULL_FATAL(band);
	rt_band_set_ownsdata_flag(band, 1);
	CU_ASSERT(rt_band_get_ownsdata_flag(band));

	success = rt_band_set_nodata(band, 1, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 1, DBL_EPSILON);

	success = rt_band_set_nodata(band, 0, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 0, DBL_EPSILON);

	success = rt_band_set_nodata(band, 31, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 31, DBL_EPSILON);

	success = rt_band_set_nodata(band, 255, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 255, DBL_EPSILON);

	success = rt_band_set_nodata(band, -32767, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, -32767, DBL_EPSILON);

	success = rt_band_set_nodata(band, 32767, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 32767, DBL_EPSILON);

	/* out of range (-32767..32767) */
	success = rt_band_set_nodata(band, -32769, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(clamped);

	/* out of range (-32767..32767) */
	success = rt_band_set_nodata(band, 32769, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(clamped);

	/* out of range (-32767..32767) */
	success = rt_band_set_pixel(band, 0, 0, -32769, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(clamped);

	/* out of range (-32767..32767) */
	success = rt_band_set_pixel(band, 0, 0, 32769, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(clamped);

	/* out of dimensions range */
	success = rt_band_set_pixel(band, rt_band_get_width(band), 0, 0, NULL);
	CU_ASSERT_FALSE(success);

	for (x = 0; x < rt_band_get_width(band); ++x)
	{
		for (y = 0; y < rt_band_get_height(band); ++y)
		{
			success = rt_band_set_pixel(band, x, y, 255, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 255, DBL_EPSILON);

			success = rt_band_set_pixel(band, x, y, -32767, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, -32767, DBL_EPSILON);

			success = rt_band_set_pixel(band, x, y, 32767, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 32767, DBL_EPSILON);
		}
	}

	rt_band_destroy(band);
}

static void
test_band_pixtype_32BUI(void)
{
	rt_pixtype pixtype = PT_32BUI;
	uint8_t *data = NULL;
	rt_band band = NULL;
	int width = 5;
	int height = 5;
	bool success = false;
	bool clamped = false;
	double val = 0;
	int x;
	int y;

	/* inline band */
	data = rtalloc(rt_pixtype_size(pixtype) * width * height);
	CU_ASSERT_PTR_NOT_NULL_FATAL(data);
	memset(data, 0, rt_pixtype_size(pixtype) * width * height);

	band = rt_band_new_inline(width, height, pixtype, 0, 0, data);
	CU_ASSERT_PTR_NOT_NULL_FATAL(band);
	rt_band_set_ownsdata_flag(band, 1);
	CU_ASSERT(rt_band_get_ownsdata_flag(band));

	success = rt_band_set_nodata(band, 1, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 1, DBL_EPSILON);

	success = rt_band_set_nodata(band, 0, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 0, DBL_EPSILON);

	success = rt_band_set_nodata(band, 65535, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 65535, DBL_EPSILON);

	success = rt_band_set_nodata(band, 4294967295UL, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 4294967295UL, DBL_EPSILON);

	/* out of range */
	success = rt_band_set_nodata(band, 4294967296ULL, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(clamped);

	/* out of value range */
	success = rt_band_set_pixel(band, 0, 0, 4294967296ULL, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(clamped);

	/* out of dimensions range */
	success = rt_band_set_pixel(band, rt_band_get_width(band), 0, 4294967296ULL, NULL);
	CU_ASSERT_FALSE(success);

	for (x = 0; x < rt_band_get_width(band); ++x)
	{
		for (y = 0; y < rt_band_get_height(band); ++y)
		{
			success = rt_band_set_pixel(band, x, y, 1, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 1, DBL_EPSILON);

			success = rt_band_set_pixel(band, x, y, 0, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 0, DBL_EPSILON);

			success = rt_band_set_pixel(band, x, y, 65535, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 65535, DBL_EPSILON);

			success = rt_band_set_pixel(band, x, y, 4294967295UL, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 4294967295UL, DBL_EPSILON);
		}
	}

	rt_band_destroy(band);
}

static void
test_band_pixtype_32BSI(void)
{
	rt_pixtype pixtype = PT_32BSI;
	uint8_t *data = NULL;
	rt_band band = NULL;
	int width = 5;
	int height = 5;
	bool success = false;
	bool clamped = false;
	double val = 0;
	int x;
	int y;

	/* inline band */
	data = rtalloc(rt_pixtype_size(pixtype) * width * height);
	CU_ASSERT_PTR_NOT_NULL_FATAL(data);
	memset(data, 0, rt_pixtype_size(pixtype) * width * height);

	band = rt_band_new_inline(width, height, pixtype, 0, 0, data);
	CU_ASSERT_PTR_NOT_NULL_FATAL(band);
	rt_band_set_ownsdata_flag(band, 1);
	CU_ASSERT(rt_band_get_ownsdata_flag(band));

	success = rt_band_set_nodata(band, 1, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 1, DBL_EPSILON);

	success = rt_band_set_nodata(band, 0, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 0, DBL_EPSILON);

	success = rt_band_set_nodata(band, 65535, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 65535, DBL_EPSILON);

	success = rt_band_set_nodata(band, 2147483647, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	/*printf("32BSI pix is %ld\n", (long int)val);*/
	CU_ASSERT_DOUBLE_EQUAL(val, 2147483647, DBL_EPSILON);

	/* out of range */
	success = rt_band_set_nodata(band, 2147483648UL, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(clamped);

	/* out of value range */
	success = rt_band_set_pixel(band, 0, 0, 2147483648UL, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(clamped);

	/* out of dimensions range */
	success = rt_band_set_pixel(band, rt_band_get_width(band), 0, 0, NULL);
	CU_ASSERT_FALSE(success);

	for (x = 0; x < rt_band_get_width(band); ++x)
	{
		for (y = 0; y < rt_band_get_height(band); ++y)
		{
			success = rt_band_set_pixel(band, x, y, 1, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 1, DBL_EPSILON);

			success = rt_band_set_pixel(band, x, y, 0, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 0, DBL_EPSILON);

			success = rt_band_set_pixel(band, x, y, 65535, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 65535, DBL_EPSILON);

			success = rt_band_set_pixel(band, x, y, 2147483647, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 2147483647, DBL_EPSILON);
		}
	}

	rt_band_destroy(band);
}

static void
test_band_pixtype_32BF(void)
{
	rt_pixtype pixtype = PT_32BF;
	uint8_t *data = NULL;
	rt_band band = NULL;
	int width = 5;
	int height = 5;
	bool success = false;
	bool clamped = false;
	double val = 0;
	int x;
	int y;

	/* inline band */
	data = rtalloc(rt_pixtype_size(pixtype) * width * height);
	CU_ASSERT_PTR_NOT_NULL_FATAL(data);
	memset(data, 0, rt_pixtype_size(pixtype) * width * height);

	band = rt_band_new_inline(width, height, pixtype, 0, 0, data);
	CU_ASSERT_PTR_NOT_NULL_FATAL(band);
	rt_band_set_ownsdata_flag(band, 1);
	CU_ASSERT(rt_band_get_ownsdata_flag(band));

	success = rt_band_set_nodata(band, 1, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 1, DBL_EPSILON);

	success = rt_band_set_nodata(band, 0, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 0, DBL_EPSILON);

	success = rt_band_set_nodata(band, 65535.5, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 65535.5, DBL_EPSILON);

	success = rt_band_set_nodata(band, 0.006, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 0.0060000000521540, DBL_EPSILON);

	for (x = 0; x < rt_band_get_width(band); ++x)
	{
		for (y = 0; y < rt_band_get_height(band); ++y)
		{
			success = rt_band_set_pixel(band, x, y, 1, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 1, DBL_EPSILON);

			success = rt_band_set_pixel(band, x, y, 0, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 0, DBL_EPSILON);

			success = rt_band_set_pixel(band, x, y, 65535.5, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 65535.5, DBL_EPSILON);

			success = rt_band_set_pixel(band, x, y, 0.006, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 0.0060000000521540, DBL_EPSILON);
		}
	}

	rt_band_destroy(band);
}

static void
test_band_pixtype_64BF(void)
{
	rt_pixtype pixtype = PT_64BF;
	uint8_t *data = NULL;
	rt_band band = NULL;
	int width = 5;
	int height = 5;
	bool success = false;
	bool clamped = false;
	double val = 0;
	int x;
	int y;

	/* inline band */
	data = rtalloc(rt_pixtype_size(pixtype) * width * height);
	CU_ASSERT_PTR_NOT_NULL_FATAL(data);
	memset(data, 0, rt_pixtype_size(pixtype) * width * height);

	band = rt_band_new_inline(width, height, pixtype, 0, 0, data);
	CU_ASSERT_PTR_NOT_NULL_FATAL(band);
	rt_band_set_ownsdata_flag(band, 1);
	CU_ASSERT(rt_band_get_ownsdata_flag(band));

	success = rt_band_set_nodata(band, 1, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 1, DBL_EPSILON);

	success = rt_band_set_nodata(band, 0, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 0, DBL_EPSILON);

	success = rt_band_set_nodata(band, 65535.56, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 65535.56, DBL_EPSILON);

	success = rt_band_set_nodata(band, 0.006, &clamped);
	CU_ASSERT_TRUE(success);
	CU_ASSERT(!clamped);
	rt_band_get_nodata(band, &val);
	CU_ASSERT_DOUBLE_EQUAL(val, 0.006, DBL_EPSILON);

	for (x = 0; x < rt_band_get_width(band); ++x)
	{
		for (y = 0; y < rt_band_get_height(band); ++y)
		{
			success = rt_band_set_pixel(band, x, y, 1, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 1, DBL_EPSILON);

			success = rt_band_set_pixel(band, x, y, 0, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 0, DBL_EPSILON);

			success = rt_band_set_pixel(band, x, y, 65535.56, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 65535.56, DBL_EPSILON);

			success = rt_band_set_pixel(band, x, y, 0.006, NULL);
			CU_ASSERT_TRUE(success);
			success = rt_band_get_pixel(band, x, y, &val, NULL);
			CU_ASSERT_TRUE(success);
			CU_ASSERT_DOUBLE_EQUAL(val, 0.006, DBL_EPSILON);
		}
	}

	rt_band_destroy(band);
}

static void
test_band_get_pixel_line(void)
{
	rt_raster rast;
	rt_band band;
	int maxX = 5;
	int maxY = 5;
	int x = 0;
	int y = 0;
	void *vals = NULL;
	uint16_t nvals = 0;
	bool success = false;

	rast = rt_raster_new(maxX, maxY);
	CU_ASSERT(rast != NULL);

	rt_raster_set_scale(rast, 1, -1);

	band = cu_add_band(rast, PT_8BSI, 0, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(band);

	for (y = 0; y < maxY; y++)
	{
		for (x = 0; x < maxX; x++)
			rt_band_set_pixel(band, x, y, x + (y * maxX), NULL);
	}

	success = rt_band_get_pixel_line(band, 0, 0, maxX, &vals, &nvals);
	CU_ASSERT_TRUE(success);
	CU_ASSERT_EQUAL(nvals, maxX);
	CU_ASSERT_EQUAL(((int8_t *)vals)[3], 3);
	rtdealloc(vals);

	success = rt_band_get_pixel_line(band, 4, 4, maxX, &vals, &nvals);
	CU_ASSERT_TRUE(success);
	CU_ASSERT_EQUAL(nvals, 1);
	CU_ASSERT_EQUAL(((int8_t *)vals)[0], 24);
	rtdealloc(vals);

	success = rt_band_get_pixel_line(band, maxX, maxY, maxX, &vals, &nvals);
	CU_ASSERT_FALSE(success);

	cu_free_raster(rast);
}

static void
test_band_new_offline_from_path(void)
{
	rt_band band = NULL;
	int width = 10;
	int height = 10;
	char *path = POSTGIS_TOP_SRC_DIR "/raster/test/regress/loader/testraster.tif";
	uint8_t extband = 0;

	/* offline band */
	band = rt_band_new_offline_from_path(width, height, 0, 0, 2, path, FALSE);
	CU_ASSERT_PTR_NOT_NULL_FATAL(band);

	/* isoffline */
	CU_ASSERT(rt_band_is_offline(band));

	/* ext path */
	CU_ASSERT_STRING_EQUAL(rt_band_get_ext_path(band), path);

	/* ext band number */
	CU_ASSERT_TRUE(rt_band_get_ext_band_num(band, &extband));
	CU_ASSERT_EQUAL(extband, 1);

	/* test rt_band_check_is_nodata */
	CU_ASSERT_FALSE(rt_band_check_is_nodata(band));

	/* dimensions */
	CU_ASSERT_EQUAL(rt_band_get_width(band), width);
	CU_ASSERT_EQUAL(rt_band_get_height(band), height);

	rt_band_destroy(band);

	{
		extern bool enable_outdb_rasters;
		bool enabled = enable_outdb_rasters;

		enable_outdb_rasters = false;
		band = rt_band_new_offline_from_path(width, height, 0, 0, 2, path, FALSE);
		CU_ASSERT(band == NULL);

		enable_outdb_rasters = enabled;
	}
}

static void
test_band_load_offline_singular_geotransform(void)
{
	rt_raster rast = NULL;
	rt_band band = NULL;
	char *path = POSTGIS_TOP_SRC_DIR "/raster/test/regress/loader/testraster.tif";
	double singular_gt[6] = {0, 1, 2, 0, 2, 4};
	GDALDatasetH *ds_list = NULL;
	int before_count = 0;
	int after_count = 0;

	band = rt_band_new_offline(10, 10, PT_8BUI, 0, 0, 0, path);
	CU_ASSERT_PTR_NOT_NULL_FATAL(band);

	rast = rt_raster_new(10, 10);
	CU_ASSERT_PTR_NOT_NULL_FATAL(rast);
	rt_raster_set_geotransform_matrix(rast, singular_gt);
	CU_ASSERT_NOT_EQUAL(rt_raster_add_band(rast, band, 0), -1);

	GDALGetOpenDatasets(&ds_list, &before_count);
	cu_error_msg_reset();
	CU_ASSERT_FALSE(rt_band_load_offline_data(band));
	GDALGetOpenDatasets(&ds_list, &after_count);
	CU_ASSERT_EQUAL(after_count, before_count);
	CU_ASSERT_PTR_NULL(band->data.offline.mem);
	CU_ASSERT_STRING_EQUAL(cu_error_msg, "rt_band_load_offline_data: Could not get offsets of out-db raster");
	cu_error_msg_reset();

	cu_free_raster(rast);

	{
		const char *singular_vrt =
		    POSTGIS_TOP_SRC_DIR "/raster/test/regress/loader/LoaderStopsOnSingularAlignment.vrt";
		rt_raster vrt_rast = rt_raster_new(90, 50);
		rt_band vrt_band = rt_band_new_offline(90, 50, PT_8BUI, 0, 0, 0, singular_vrt);

		CU_ASSERT_PTR_NOT_NULL_FATAL(vrt_rast);
		CU_ASSERT_PTR_NOT_NULL_FATAL(vrt_band);
		rt_raster_set_geotransform_matrix(vrt_rast, singular_gt);
		CU_ASSERT_NOT_EQUAL(rt_raster_add_band(vrt_rast, vrt_band, 0), -1);

		GDALGetOpenDatasets(&ds_list, &before_count);
		cu_error_msg_reset();
		CU_ASSERT_FALSE(rt_band_load_offline_data(vrt_band));
		GDALGetOpenDatasets(&ds_list, &after_count);
		CU_ASSERT_EQUAL(after_count, before_count);
		CU_ASSERT_PTR_NULL(vrt_band->data.offline.mem);
		CU_ASSERT_STRING_EQUAL(
		    cu_error_msg,
		    "rt_band_load_offline_data: Could not test alignment of in-db representation of out-db raster");
		cu_error_msg_reset();

		cu_free_raster(vrt_rast);
	}
}

static void
test_offline_band_index_limits(void)
{
	rt_band band = NULL;
	uint8_t extband = 0;
	int width = 1;
	int height = 1;
	char *small_path = POSTGIS_TOP_SRC_DIR "/raster/test/regress/loader/testraster.tif";
	char *path = POSTGIS_TOP_SRC_DIR "/raster/test/regress/loader/OutDBBandIndex257.tif";

	/* Zero-based 255 is the last source band representable in storage. */
	band = rt_band_new_offline(width, height, PT_8BUI, 0, 0, 255, small_path);
	CU_ASSERT_PTR_NOT_NULL(band);
	if (band)
	{
		CU_ASSERT_TRUE(rt_band_get_ext_band_num(band, &extband));
		CU_ASSERT_EQUAL(extband, 255);
		rt_band_destroy(band);
	}

	/* Zero-based 256 must not wrap around to band zero. */
	band = rt_band_new_offline(width, height, PT_8BUI, 0, 0, 256, small_path);
	CU_ASSERT(band == NULL);

	/* One-based 256 remains valid as the last representable external band. */
	band = rt_band_new_offline_from_path(width, height, 0, 0, 256, path, FALSE);
	CU_ASSERT_PTR_NOT_NULL(band);
	if (band)
	{
		CU_ASSERT_TRUE(rt_band_get_ext_band_num(band, &extband));
		CU_ASSERT_EQUAL(extband, 255);
		rt_band_destroy(band);
	}

	/* One-based 257 previously wrapped to one and silently selected that band. */
	band = rt_band_new_offline_from_path(width, height, 0, 0, 257, path, FALSE);
	CU_ASSERT(band == NULL);
}

static void
test_band_clamp_nodata(void)
{
	double out = 0.0;

	CU_ASSERT_TRUE(rt_util_clamp_nodata(PT_8BUI, -9999.0, &out));
	CU_ASSERT_DOUBLE_EQUAL(out, 0.0, 0.0);

	CU_ASSERT_TRUE(rt_util_clamp_nodata(PT_16BSI, 0.5, &out));
	CU_ASSERT_DOUBLE_EQUAL(out, 0.0, 0.0);

	CU_ASSERT_TRUE(rt_util_clamp_nodata(PT_16BF, -9.9, &out));
	CU_ASSERT_DOUBLE_EQUAL(out, (double)rt_util_float16_to_float(rt_util_float_to_float16(-9.9F)), 0.0);

	CU_ASSERT_TRUE(rt_util_clamp_nodata(PT_32BF, -9999.9, &out));
	CU_ASSERT_DOUBLE_EQUAL(out, (double)(float)-9999.9, 0.0);

	CU_ASSERT_TRUE(rt_util_clamp_nodata(PT_64BF, -9999.9, &out));
	CU_ASSERT_DOUBLE_EQUAL(out, -9999.9, 0.0);

	CU_ASSERT_TRUE(rt_util_clamp_nodata(PT_32BF, NAN, &out));
	CU_ASSERT_TRUE(isnan(out));

	CU_ASSERT_TRUE(rt_util_clamp_nodata(PT_64BF, NAN, &out));
	CU_ASSERT_TRUE(isnan(out));

	CU_ASSERT_FALSE(rt_util_clamp_nodata(PT_END, 0.0, &out));
	CU_ASSERT_FALSE(rt_util_clamp_nodata(PT_8BUI, 0.0, NULL));
}

static void
test_band_check_is_nodata_interrupt(void)
{
	rt_raster rast = rt_raster_new(1, 2048);
	rt_band band = cu_add_band(rast, PT_8BUI, 1, 7);

	CU_ASSERT_PTR_NOT_NULL_FATAL(band);
	rt_band_init_value(band, 7);
	rt_band_set_isnodata_flag(band, 0);

	lwgeom_request_interrupt();
	CU_ASSERT_FALSE(rt_band_check_is_nodata(band));
	lwgeom_cancel_interrupt();
	CU_ASSERT_FALSE(rt_band_get_isnodata_flag(band));

	CU_ASSERT_TRUE(rt_band_check_is_nodata(band));
	CU_ASSERT_TRUE(rt_band_get_isnodata_flag(band));

	cu_free_raster(rast);
}

/* register tests */
void band_basics_suite_setup(void);
void
band_basics_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("band_basics", NULL, NULL);
	PG_ADD_TEST(suite, test_band_metadata);
#if GDAL_VERSION_NUM >= 3090000
	PG_ADD_TEST(suite, test_band_metadata_stat_policy);
	PG_ADD_TEST(suite, test_gdal_network_handler_policy);
#endif
	PG_ADD_TEST(suite, test_band_pixtype_1BB);
	PG_ADD_TEST(suite, test_band_pixtype_2BUI);
	PG_ADD_TEST(suite, test_band_pixtype_4BUI);
	PG_ADD_TEST(suite, test_band_pixtype_8BUI);
	PG_ADD_TEST(suite, test_band_pixtype_8BSI);
	PG_ADD_TEST(suite, test_band_pixtype_16BUI);
	PG_ADD_TEST(suite, test_band_pixtype_16BSI);
	PG_ADD_TEST(suite, test_band_pixtype_32BUI);
	PG_ADD_TEST(suite, test_band_pixtype_32BSI);
	PG_ADD_TEST(suite, test_band_pixtype_32BF);
	PG_ADD_TEST(suite, test_band_pixtype_64BF);
	PG_ADD_TEST(suite, test_band_get_pixel_line);
	PG_ADD_TEST(suite, test_band_new_offline_from_path);
	PG_ADD_TEST(suite, test_band_load_offline_singular_geotransform);
	PG_ADD_TEST(suite, test_offline_band_index_limits);
	PG_ADD_TEST(suite, test_band_clamp_nodata);
	PG_ADD_TEST(suite, test_band_check_is_nodata_interrupt);
}

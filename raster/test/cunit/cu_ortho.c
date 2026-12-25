/*
 * PostGIS Raster - Raster Types for PostGIS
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

#include <math.h>
#include <string.h>

#include "CUnit/Basic.h"
#include "cu_tester.h"

static rt_raster
cu_ortho_make_dsm(uint16_t w, uint16_t h, double scale, double z_val, int32_t srid)
{
	rt_raster rast = rt_raster_new(w, h);
	int idx;
	CU_ASSERT_PTR_NOT_NULL_FATAL(rast);
	rt_raster_set_offsets(rast, 0.0, (double)h * scale);
	rt_raster_set_scale(rast, scale, -scale);
	rt_raster_set_srid(rast, srid);
	idx = rt_raster_generate_new_band(rast, PT_32BF, z_val, 1, -9999.0, 0);
	CU_ASSERT_EQUAL_FATAL(idx, 0);
	return rast;
}

static rt_raster
cu_ortho_make_photo(uint16_t w, uint16_t h)
{
	rt_raster rast = rt_raster_new(w, h);
	int idx;
	rt_band band;
	uint16_t x, y;
	CU_ASSERT_PTR_NOT_NULL_FATAL(rast);
	idx = rt_raster_generate_new_band(rast, PT_8BUI, 0.0, 0, 0.0, 0);
	CU_ASSERT_EQUAL_FATAL(idx, 0);
	band = rt_raster_get_band(rast, 0);
	for (y = 0; y < h; y++)
	{
		for (x = 0; x < w; x++)
		{
			double v = (double)(1 + ((x + y * 10) % 250));
			CU_ASSERT_TRUE(rt_band_set_pixel(band, x, y, v, NULL));
		}
	}
	return rast;
}

static uint32_t
cu_ortho_count_valid(rt_raster rast)
{
	uint16_t w = rt_raster_get_width(rast);
	uint16_t h = rt_raster_get_height(rast);
	rt_band band;
	uint32_t cnt = 0;
	uint16_t x, y;
	if (w == 0 || h == 0 || rt_raster_get_num_bands(rast) == 0)
		return 0;
	band = rt_raster_get_band(rast, 0);
	for (y = 0; y < h; y++)
	{
		for (x = 0; x < w; x++)
		{
			double v = 0.0;
			bool nd = false;
			if (rt_band_get_pixel(band, x, y, &v, &nd) && !nd)
				cnt++;
		}
	}
	return cnt;
}

static void
test_ortho_nadir_flat(void)
{
	rt_raster src = cu_ortho_make_photo(10, 10);
	rt_raster dsm = cu_ortho_make_dsm(20, 20, 1.0, 0.0, 32635);
	rt_ortho_camera cam = {
	    .cam_x = 10.0,
	    .cam_y = 10.0,
	    .cam_z = 10.0,
	    .yaw_deg = 0.0,
	    .pitch_deg = -90.0,
	    .roll_deg = 0.0,
	    .focal_px = 10.0,
	    .max_pixel_size = 10.0,
	    .out_pixel_size = 0.0,
	    .resample = RT_NEAREST,
	    .check_occlusion = true,
	    .include_quality_bands = true,
	};
	bool failed = false;
	char err[128] = {0};
	rt_band ob, sb;
	int x, y;
	double q = 0.0;
	bool nd = false;

	rt_raster out = rt_raster_orthorectify(src, dsm, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	CU_ASSERT_EQUAL(rt_raster_get_srid(out), 32635);
	CU_ASSERT_EQUAL(rt_raster_get_width(out), 10);
	CU_ASSERT_EQUAL(rt_raster_get_height(out), 10);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_offset(out), 5.0, 1e-6);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_offset(out), 15.0, 1e-6);

	/* At (9.5, 10.5), the ray is 0.5 m off-axis in each direction. */
	CU_ASSERT_EQUAL_FATAL(rt_raster_get_num_bands(out), 5);
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 1), 4, 4, &q, &nd));
	CU_ASSERT_FALSE(nd);
	CU_ASSERT_DOUBLE_EQUAL(q, 1.0, 1e-5);
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 2), 4, 4, &q, &nd));
	CU_ASSERT_FALSE(nd);
	CU_ASSERT_DOUBLE_EQUAL(q, 1.0, 1e-5);
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 3), 4, 4, &q, &nd));
	CU_ASSERT_FALSE(nd);
	CU_ASSERT_DOUBLE_EQUAL(q, atan(sqrt(0.5) / 10.0) * 180.0 / M_PI, 1e-4);
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 4), 4, 4, &q, &nd));
	CU_ASSERT_FALSE(nd);
	CU_ASSERT_DOUBLE_EQUAL(q, sqrt(100.5), 1e-4);

	/* Center-aligned nadir projection preserves exact pixel grid */
	ob = rt_raster_get_band(out, 0);
	sb = rt_raster_get_band(src, 0);
	for (y = 0; y < 10; y++)
	{
		for (x = 0; x < 10; x++)
		{
			double ov = 0.0, sv = 0.0;
			bool ortho_nd = false, snd = false;
			CU_ASSERT_TRUE(rt_band_get_pixel(ob, x, y, &ov, &ortho_nd));
			CU_ASSERT_TRUE(rt_band_get_pixel(sb, x, y, &sv, &snd));
			CU_ASSERT_FALSE(ortho_nd);
			CU_ASSERT_DOUBLE_EQUAL(ov, sv, 1e-6);
		}
	}

	rt_raster_destroy_with_bands(out);
	rt_raster_destroy_with_bands(src);
	rt_raster_destroy_with_bands(dsm);
}

static void
test_ortho_oblique_horizon_cutoff(void)
{
	rt_raster src = cu_ortho_make_photo(20, 20);
	rt_raster dsm = cu_ortho_make_dsm(100, 100, 1.0, 0.0, 32635);
	rt_ortho_camera cam = {
	    .cam_x = 50.0,
	    .cam_y = 5.0,
	    .cam_z = 5.0,
	    .yaw_deg = 0.0,
	    .pitch_deg = -15.0,
	    .roll_deg = 0.0,
	    .focal_px = 15.0,
	    .max_pixel_size = 2.0,
	    .out_pixel_size = 0.0,
	    .resample = RT_BILINEAR,
	    .check_occlusion = false,
	};
	bool failed = false;
	char err[128] = {0};

	uint32_t valid_tight, valid_wide;
	uint16_t h_tight, h_wide;
	rt_raster out_wide;
	rt_raster out_tight = rt_raster_orthorectify(src, dsm, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out_tight);
	valid_tight = cu_ortho_count_valid(out_tight);
	h_tight = rt_raster_get_height(out_tight);

	cam.max_pixel_size = 5.0;
	out_wide = rt_raster_orthorectify(src, dsm, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out_wide);
	valid_wide = cu_ortho_count_valid(out_wide);
	h_wide = rt_raster_get_height(out_wide);

	CU_ASSERT_TRUE(valid_tight > 0);
	CU_ASSERT_TRUE(valid_wide > valid_tight);
	CU_ASSERT_TRUE(h_wide > h_tight);

	rt_raster_destroy_with_bands(out_tight);
	rt_raster_destroy_with_bands(out_wide);
	rt_raster_destroy_with_bands(src);
	rt_raster_destroy_with_bands(dsm);
}

static void
test_ortho_occlusion(void)
{
	rt_raster src = cu_ortho_make_photo(20, 20);
	rt_raster dsm = cu_ortho_make_dsm(40, 40, 1.0, 0.0, 32635);
	rt_band db = rt_raster_get_band(dsm, 0);

	/* Camera south of the wall at y = 10, z = 12 looking north & slightly down */
	rt_ortho_camera cam = {
	    .cam_x = 20.0,
	    .cam_y = 10.0,
	    .cam_z = 12.0,
	    .yaw_deg = 0.0,
	    .pitch_deg = -35.0,
	    .roll_deg = 0.0,
	    .focal_px = 15.0,
	    .max_pixel_size = 10.0,
	    .out_pixel_size = 0.0,
	    .resample = RT_NEAREST,
	    .check_occlusion = true,
	};
	bool failed = false;
	char err[128] = {0};
	rt_raster out_no_occ;
	rt_raster out_occ;
	int x;

	/* Put an east-west wall at y_px = 20, height = 10m. */
	for (x = 0; x < 40; x++)
		CU_ASSERT_TRUE(rt_band_set_pixel(db, x, 20, 10.0, NULL));
	out_occ = rt_raster_orthorectify(src, dsm, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out_occ);

	cam.check_occlusion = false;
	out_no_occ = rt_raster_orthorectify(src, dsm, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out_no_occ);

	CU_ASSERT_TRUE(cu_ortho_count_valid(out_no_occ) > cu_ortho_count_valid(out_occ));

	rt_raster_destroy_with_bands(out_occ);
	rt_raster_destroy_with_bands(out_no_occ);
	rt_raster_destroy_with_bands(src);
	rt_raster_destroy_with_bands(dsm);
}

static void
test_ortho_custom_pixel_size(void)
{
	rt_raster src = cu_ortho_make_photo(10, 10);
	rt_raster dsm = cu_ortho_make_dsm(20, 20, 2.0, 0.0, 32635);
	rt_ortho_camera cam = {
	    .cam_x = 20.0,
	    .cam_y = 20.0,
	    .cam_z = 20.0,
	    .yaw_deg = 0.0,
	    .pitch_deg = -90.0,
	    .roll_deg = 0.0,
	    .focal_px = 10.0,
	    .max_pixel_size = 10.0,
	    .out_pixel_size = 1.0,
	    .resample = RT_BILINEAR,
	    .check_occlusion = false,
	};
	bool failed = false;
	char err[128] = {0};

	rt_raster out = rt_raster_orthorectify(src, dsm, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_scale(out), 1.0, 1e-6);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_scale(out), -1.0, 1e-6);
	CU_ASSERT_EQUAL(rt_raster_get_width(out), 20);
	CU_ASSERT_EQUAL(rt_raster_get_height(out), 20);

	rt_raster_destroy_with_bands(out);
	rt_raster_destroy_with_bands(src);
	rt_raster_destroy_with_bands(dsm);
}

static void
test_ortho_empty_and_errors(void)
{
	rt_raster src = cu_ortho_make_photo(10, 10);
	rt_raster dsm = cu_ortho_make_dsm(20, 20, 1.0, 0.0, 32635);
	rt_ortho_camera cam = {
	    .cam_x = 10.0,
	    .cam_y = 10.0,
	    .cam_z = 10.0,
	    .yaw_deg = 0.0,
	    .pitch_deg = 60.0, /* Looking up at sky */
	    .roll_deg = 0.0,
	    .focal_px = 20.0,
	    .max_pixel_size = 10.0,
	    .out_pixel_size = 0.0,
	    .resample = RT_BILINEAR,
	    .check_occlusion = true,
	};
	bool failed = false;
	char err[128] = {0};

	rt_raster out = rt_raster_orthorectify(src, dsm, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	CU_ASSERT_EQUAL(rt_raster_get_width(out), 0);
	CU_ASSERT_EQUAL(rt_raster_get_height(out), 0);
	CU_ASSERT_EQUAL(rt_raster_get_srid(out), 32635);
	rt_raster_destroy_with_bands(out);

	/* Invalid focal length */
	cam.pitch_deg = -90.0;
	cam.focal_px = 0.0;
	out = rt_raster_orthorectify(src, dsm, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_TRUE(failed);
	CU_ASSERT_PTR_NULL(out);

	/* Invalid DSM band */
	cam.focal_px = 10.0;
	out = rt_raster_orthorectify(src, dsm, 5, &cam, &failed, err, sizeof(err));
	CU_ASSERT_TRUE(failed);
	CU_ASSERT_PTR_NULL(out);

	rt_raster_destroy_with_bands(src);
	rt_raster_destroy_with_bands(dsm);
}

/* All cases sample the centre of the photo at ground (10.5, 10.5, 0).
 * The 45-degree camera gives depth/focal = 1/sqrt(2). The normal
 * camera on the 30-degree slope gives depth/focal = 1/sqrt(3). */
static void
cu_ortho_quality_case(double slope, double incidence, double max_size, bool quality, bool valid)
{
	rt_raster src = cu_ortho_make_photo(20, 20);
	rt_raster dsm = cu_ortho_make_dsm(30, 30, 1.0, 0.0, 32635);
	rt_band db = rt_raster_get_band(dsm, 0);
	rt_ortho_camera cam = {
	    .cam_x = 10.5,
	    .cam_y = 5.5,
	    .cam_z = 5.0,
	    .yaw_deg = 0.0,
	    .pitch_deg = -45.0,
	    .roll_deg = 0.0,
	    .focal_px = 10.0,
	    .max_pixel_size = max_size,
	    .out_pixel_size = 1.0,
	    .resample = RT_NEAREST,
	    .check_occlusion = false,
	    .include_quality_bands = quality,
	};
	bool failed = false, nd = true, filled = true;
	char err[128] = {0};
	rt_raster out;
	int x, y;
	uint16_t row, col, band;
	double value = 0.0, perp = 0.0, para = 0.0;
	double depth_gsd = M_SQRT1_2;

	if (incidence == 0.0)
	{
		cam.cam_y = 10.5 - 5.0 / sqrt(3.0);
		cam.pitch_deg = -60.0;
		depth_gsd = 1.0 / sqrt(3.0);
	}

	for (row = 0; row < 30; row++)
		for (col = 0; col < 30; col++)
			if (!rt_band_set_pixel(db, col, row, slope * (29.5 - row - 10.5), NULL))
				filled = false;
	CU_ASSERT_TRUE_FATAL(filled);
	out = rt_raster_orthorectify(src, dsm, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	x = (int)floor(10.5 - rt_raster_get_x_offset(out));
	y = (int)floor(rt_raster_get_y_offset(out) - 10.5);
	if (x >= 0 && y >= 0 && x < rt_raster_get_width(out) && y < rt_raster_get_height(out) &&
	    rt_raster_get_num_bands(out) > 0)
	{
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), x, y, &value, &nd));
		CU_ASSERT_EQUAL(!nd, valid);
		if (valid && quality)
		{
			CU_ASSERT_EQUAL_FATAL(rt_raster_get_num_bands(out), 5);
			for (band = 1; band < 5; band++)
			{
				rt_band q = rt_raster_get_band(out, band);
				double nodata = 0.0;
				CU_ASSERT_EQUAL(rt_band_get_pixtype(q), PT_32BF);
				CU_ASSERT_TRUE(rt_band_get_nodata(q, &nodata));
				CU_ASSERT_DOUBLE_EQUAL(nodata, -1.0, 1e-6);
			}
			CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 1), x, y, &perp, &nd));
			CU_ASSERT_FALSE(nd);
			CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 2), x, y, &para, &nd));
			CU_ASSERT_FALSE(nd);
			CU_ASSERT_DOUBLE_EQUAL(perp, depth_gsd, 1e-5);
			CU_ASSERT_DOUBLE_EQUAL(para, depth_gsd / cos(incidence * M_PI / 180.0), 1e-5);
			if (slope == 0.0)
				CU_ASSERT_DOUBLE_EQUAL(para / perp, sqrt(2.0), 1e-5);
			CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 3), x, y, &value, &nd));
			CU_ASSERT_FALSE(nd);
			CU_ASSERT_DOUBLE_EQUAL(value, incidence, 1e-4);
			CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 4), x, y, &value, &nd));
			CU_ASSERT_FALSE(nd);
			CU_ASSERT_DOUBLE_EQUAL(value, hypot(cam.cam_y - 10.5, cam.cam_z), 1e-4);
		}
	}
	else
		CU_ASSERT_FALSE(valid);
	rt_raster_destroy_with_bands(out);
	rt_raster_destroy_with_bands(src);
	rt_raster_destroy_with_bands(dsm);
}

static void
test_ortho_quality_bands(void)
{
	cu_ortho_quality_case(0.0, 45.0, 10.0, true, true);
	cu_ortho_quality_case(1.0 / sqrt(3.0), 0.0, 10.0, true, true);
	cu_ortho_quality_case(-1.0 / sqrt(3.0), 75.0, 10.0, true, true);
	/* Grazing: 3D GSD is 2.732 m, horizontal GSD only 2.366 m. */
	cu_ortho_quality_case(1.0 / sqrt(3.0), 15.0, 1.0, false, true);
	cu_ortho_quality_case(-1.0 / sqrt(3.0), 75.0, 2.5, true, false);
	cu_ortho_quality_case(-1.0 / sqrt(3.0), 75.0, 2.5, false, false);
}

/* The plane is specified in world coordinates, not DSM grid coordinates. */
static void
test_ortho_skewed_slope(void)
{
	rt_raster src = cu_ortho_make_photo(20, 20);
	rt_raster dsm = cu_ortho_make_dsm(30, 30, 1.0, 0.0, 32635);
	rt_band db = rt_raster_get_band(dsm, 0);
	rt_ortho_camera cam = {
	    .cam_x = 13.65,
	    .cam_y = 21.6,
	    .cam_z = 10.0,
	    .yaw_deg = 0.0,
	    .pitch_deg = -90.0,
	    .roll_deg = 0.0,
	    .focal_px = 10.0,
	    .max_pixel_size = 10.0,
	    .resample = RT_NEAREST,
	    .include_quality_bands = true,
	};
	rt_raster out;
	uint16_t row, col;
	bool filled = true, failed = false, nd = true;
	char err[128] = {0};
	double cx = 0.0, cy = 0.0, value = 0.0;

	rt_raster_set_skews(dsm, 0.3, 0.2);
	for (row = 0; row < 30; row++)
		for (col = 0; col < 30; col++)
		{
			double wx = col + 0.5 + 0.3 * (row + 0.5);
			double wy = 30.0 - (row + 0.5) + 0.2 * (col + 0.5);
			if (!rt_band_set_pixel(db, col, row, 0.2 * (wx - 13.65) + 0.3 * (wy - 21.6), NULL))
				filled = false;
		}
	CU_ASSERT_TRUE_FATAL(filled);
	out = rt_raster_orthorectify(src, dsm, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	CU_ASSERT_EQUAL_FATAL(rt_raster_get_num_bands(out), 5);
	CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_rasterpoint(out, 13.65, 21.6, &cx, &cy, NULL));
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 3), (int)floor(cx), (int)floor(cy), &value, &nd));
	CU_ASSERT_FALSE(nd);
	CU_ASSERT_DOUBLE_EQUAL(value, atan(sqrt(0.2 * 0.2 + 0.3 * 0.3)) * 180.0 / M_PI, 1e-4);
	rt_raster_destroy_with_bands(out);
	rt_raster_destroy_with_bands(src);
	rt_raster_destroy_with_bands(dsm);
}

static void
test_ortho_black_pixels_and_datum_invariance(void)
{
	/* Unmarked 8BUI source containing all valid 0 (black) pixels must remain valid */
	rt_raster src = rt_raster_new(10, 10);

	rt_raster dsm = cu_ortho_make_dsm(20, 20, 1.0, 0.0, 32635);
	rt_ortho_camera cam = {
	    .cam_x = 10.0,
	    .cam_y = 10.0,
	    .cam_z = 10.0,
	    .yaw_deg = 0.0,
	    .pitch_deg = -90.0,
	    .roll_deg = 0.0,
	    .focal_px = 10.0,
	    .max_pixel_size = 10.0,
	    .out_pixel_size = 0.0,
	    .resample = RT_NEAREST,
	    .check_occlusion = false,
	};
	bool failed = false;
	char err[128] = {0};
	rt_raster out;

	CU_ASSERT_PTR_NOT_NULL_FATAL(src);
	CU_ASSERT_EQUAL_FATAL(rt_raster_generate_new_band(src, PT_8BUI, 0.0, 0, 0.0, 0), 0);
	out = rt_raster_orthorectify(src, dsm, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	CU_ASSERT_EQUAL(cu_ortho_count_valid(out), 100);
	rt_raster_destroy_with_bands(out);
	rt_raster_destroy_with_bands(src);
	rt_raster_destroy_with_bands(dsm);

	/* Custom grid 1m over coarse 10m DSM still captures 8x8m footprint between centers */
	{
		rt_raster src2 = cu_ortho_make_photo(8, 8);
		rt_raster dsm_coarse = cu_ortho_make_dsm(4, 4, 10.0, 0.0, 32635);
		rt_ortho_camera cam2 = {
		    .cam_x = 20.0,
		    .cam_y = 20.0,
		    .cam_z = 10.0,
		    .yaw_deg = 0.0,
		    .pitch_deg = -90.0,
		    .roll_deg = 0.0,
		    .focal_px = 10.0,
		    .max_pixel_size = 10.0,
		    .out_pixel_size = 1.0,
		    .resample = RT_NEAREST,
		    .check_occlusion = false,
		};
		out = rt_raster_orthorectify(src2, dsm_coarse, 0, &cam2, &failed, err, sizeof(err));
		CU_ASSERT_FALSE(failed);
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		CU_ASSERT_EQUAL(rt_raster_get_width(out), 8);
		CU_ASSERT_EQUAL(rt_raster_get_height(out), 8);
		rt_raster_destroy_with_bands(out);
		rt_raster_destroy_with_bands(src2);
		rt_raster_destroy_with_bands(dsm_coarse);
	}

	/* Native-grid occlusion must catch sub-cell bilinear ridges missed by midpoints. */
	{
		rt_raster dsm_occ = cu_ortho_make_dsm(8, 8, 1.0, 0.0, 32635);
		rt_band b = rt_raster_get_band(dsm_occ, 0);
		rt_raster src_occ = cu_ortho_make_photo(10, 10);
		rt_raster out;
		bool failed = false;
		char err[256] = "";
		rt_ortho_camera cam_occ = {
		    .cam_x = 5.5,
		    .cam_y = 4.5,
		    .cam_z = 48.0,
		    .yaw_deg = -126.8698976,
		    .pitch_deg = -84.0,
		    .roll_deg = 0.0,
		    .focal_px = 10.0,
		    .max_pixel_size = 100.0,
		    .out_pixel_size = 0.0,
		    .resample = RT_NEAREST,
		    .check_occlusion = true,
		};
		double v = 0.0;
		bool nd = false;

		rt_band_set_pixel(b, 4, 4, 34.75, NULL);
		rt_band_set_pixel(b, 4, 3, 40.75, NULL);
		out = rt_raster_orthorectify(src_occ, dsm_occ, 0, &cam_occ, &failed, err, sizeof(err));
		CU_ASSERT_FALSE(failed);
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		CU_ASSERT_TRUE_FATAL(rt_raster_get_width(out) > 0 && rt_raster_get_height(out) > 0);
		{
			double ox = 0.0, oy = 0.0;
			bool excluded = true;
			/* The ridge pixel itself must survive so exclusion is not a trivial empty crop. */
			CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_cell(out, 4.5, 4.5, &ox, &oy, NULL));
			CU_ASSERT_TRUE_FATAL(ox >= 0 && oy >= 0 && ox < rt_raster_get_width(out) &&
					     oy < rt_raster_get_height(out));
			CU_ASSERT_TRUE(
			    rt_band_get_pixel(rt_raster_get_band(out, 0), (int)floor(ox), (int)floor(oy), &v, &nd));
			CU_ASSERT_FALSE(nd);

			CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_cell(out, 1.5, 1.5, &ox, &oy, NULL));
			if (ox >= 0 && oy >= 0 && ox < rt_raster_get_width(out) && oy < rt_raster_get_height(out))
			{
				CU_ASSERT_TRUE(rt_band_get_pixel(
				    rt_raster_get_band(out, 0), (int)floor(ox), (int)floor(oy), &v, &nd));
				excluded = nd;
			}
			CU_ASSERT_TRUE(excluded);
		}
		rt_raster_destroy_with_bands(out);

		/* Unoccluded positive control: (1.5, 1.5) must be valid when occlusion is off. */
		cam_occ.check_occlusion = false;
		out = rt_raster_orthorectify(src_occ, dsm_occ, 0, &cam_occ, &failed, err, sizeof(err));
		CU_ASSERT_FALSE(failed);
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		CU_ASSERT_TRUE_FATAL(rt_raster_get_width(out) > 0 && rt_raster_get_height(out) > 0);
		{
			double ox = 0.0, oy = 0.0;
			CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_cell(out, 1.5, 1.5, &ox, &oy, NULL));
			CU_ASSERT_TRUE_FATAL(ox >= 0 && oy >= 0 && ox < rt_raster_get_width(out) &&
					     oy < rt_raster_get_height(out));
			CU_ASSERT_TRUE(
			    rt_band_get_pixel(rt_raster_get_band(out, 0), (int)floor(ox), (int)floor(oy), &v, &nd));
			CU_ASSERT_FALSE(nd);
		}
		rt_raster_destroy_with_bands(out);
		rt_raster_destroy_with_bands(src_occ);
		rt_raster_destroy_with_bands(dsm_occ);
	}

	/* Finer output pixel_size on a valid 1x1 DSM must preserve coverage. */
	{
		rt_raster dsm1 = cu_ortho_make_dsm(1, 1, 1.0, 0.0, 32635);
		rt_raster src1 = cu_ortho_make_photo(10, 10);
		rt_raster out;
		bool failed = false;
		char err[256] = "";
		rt_ortho_camera cam1 = {
		    .cam_x = 0.5,
		    .cam_y = 0.5,
		    .cam_z = 10.0,
		    .yaw_deg = 0.0,
		    .pitch_deg = -90.0,
		    .roll_deg = 0.0,
		    .focal_px = 10.0,
		    .max_pixel_size = 10.0,
		    .out_pixel_size = 0.5,
		    .resample = RT_NEAREST,
		    .check_occlusion = false,
		};

		out = rt_raster_orthorectify(src1, dsm1, 0, &cam1, &failed, err, sizeof(err));
		CU_ASSERT_FALSE(failed);
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		CU_ASSERT_EQUAL(rt_raster_get_width(out), 2);
		CU_ASSERT_EQUAL(rt_raster_get_height(out), 2);
		rt_raster_destroy_with_bands(out);
		rt_raster_destroy_with_bands(src1);
		rt_raster_destroy_with_bands(dsm1);
	}

	/* Flat boundary stencil [0,0,2] must preserve flat slope (0 deg incidence). */
	{
		rt_raster dsm3 = cu_ortho_make_dsm(3, 2, 1.0, 0.0, 32635);
		rt_band b = rt_raster_get_band(dsm3, 0);
		rt_raster src3 = cu_ortho_make_photo(10, 10);
		rt_raster out;
		bool failed = false;
		char err[256] = "";
		rt_ortho_camera cam3 = {
		    .cam_x = 1.25,
		    .cam_y = 1.75,
		    .cam_z = 10.0,
		    .yaw_deg = 0.0,
		    .pitch_deg = -90.0,
		    .roll_deg = 0.0,
		    .focal_px = 10.0,
		    .max_pixel_size = 1.1,
		    .out_pixel_size = 0.5,
		    .resample = RT_NEAREST,
		    .check_occlusion = false,
		    .include_quality_bands = true,
		};
		double off_norm = 0.0;
		bool nd = false;

		rt_band_set_pixel(b, 2, 0, 2.0, NULL);
		rt_band_set_pixel(b, 2, 1, 2.0, NULL);
		out = rt_raster_orthorectify(src3, dsm3, 0, &cam3, &failed, err, sizeof(err));
		CU_ASSERT_FALSE(failed);
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		CU_ASSERT_TRUE_FATAL(rt_raster_get_width(out) > 0 && rt_raster_get_height(out) > 0);
		CU_ASSERT_EQUAL_FATAL(rt_raster_get_num_bands(out), 5);
		{
			double ox = 0.0, oy = 0.0;
			CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_cell(out, 1.25, 1.75, &ox, &oy, NULL));
			CU_ASSERT_TRUE_FATAL(ox >= 0 && oy >= 0 && ox < rt_raster_get_width(out) &&
					     oy < rt_raster_get_height(out));
			CU_ASSERT_TRUE(rt_band_get_pixel(
			    rt_raster_get_band(out, 3), (int)floor(ox), (int)floor(oy), &off_norm, &nd));
			CU_ASSERT_FALSE(nd);
			CU_ASSERT_DOUBLE_EQUAL(off_norm, 0.0, 1e-3);
		}
		rt_raster_destroy_with_bands(out);
		rt_raster_destroy_with_bands(src3);
		rt_raster_destroy_with_bands(dsm3);
	}
}

/* Native and explicit pixel_size=1 grids must compute identical visibility masks
 * and quality metrics at coincident DSM sample centers, including boundary columns. */
static void
test_ortho_native_vs_unit_grid_slope_parity(void)
{
	rt_raster src = cu_ortho_make_photo(10, 10);
	rt_raster dsm = cu_ortho_make_dsm(3, 3, 1.0, 0.0, 32635);
	rt_band db = rt_raster_get_band(dsm, 0);
	rt_ortho_camera cam = {
	    .cam_x = 2.5,
	    .cam_y = 1.5,
	    .cam_z = 12.0,
	    .yaw_deg = 0.0,
	    .pitch_deg = -90.0,
	    .roll_deg = 0.0,
	    .focal_px = 10.0,
	    .max_pixel_size = 1.2,
	    .out_pixel_size = 0.0,
	    .resample = RT_NEAREST,
	    .check_occlusion = false,
	    .include_quality_bands = true,
	};
	bool failed = false;
	char err[128] = {0};
	rt_raster out_native, out_unit;
	uint16_t r, c;
	double ox = 0.0, oy = 0.0, v = 0.0;
	bool nd = false;

	for (r = 0; r < 3; r++)
		for (c = 0; c < 3; c++)
			CU_ASSERT_TRUE(rt_band_set_pixel(db, c, r, (double)c, NULL));

	out_native = rt_raster_orthorectify(src, dsm, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out_native);

	cam.out_pixel_size = 1.0;
	out_unit = rt_raster_orthorectify(src, dsm, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out_unit);

	CU_ASSERT_EQUAL(rt_raster_get_width(out_native), rt_raster_get_width(out_unit));
	CU_ASSERT_EQUAL(rt_raster_get_height(out_native), rt_raster_get_height(out_unit));
	CU_ASSERT_EQUAL(cu_ortho_count_valid(out_native), cu_ortho_count_valid(out_unit));
	CU_ASSERT_TRUE(cu_ortho_count_valid(out_native) == 0);

	/* Raise cutoff above sqrt(2) so boundary column (2.5, 1.5) survives with identical 45 deg incidence. */
	rt_raster_destroy_with_bands(out_native);
	rt_raster_destroy_with_bands(out_unit);
	cam.max_pixel_size = 2.0;
	cam.out_pixel_size = 0.0;
	out_native = rt_raster_orthorectify(src, dsm, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out_native);

	cam.out_pixel_size = 1.0;
	out_unit = rt_raster_orthorectify(src, dsm, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out_unit);

	CU_ASSERT_EQUAL(cu_ortho_count_valid(out_native), cu_ortho_count_valid(out_unit));
	CU_ASSERT_TRUE_FATAL(cu_ortho_count_valid(out_native) > 0);
	CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_cell(out_native, 2.5, 1.5, &ox, &oy, NULL));
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out_native, 3), (int)floor(ox), (int)floor(oy), &v, &nd));
	CU_ASSERT_FALSE(nd);
	CU_ASSERT_DOUBLE_EQUAL(v, 45.0, 1e-3);
	CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_cell(out_unit, 2.5, 1.5, &ox, &oy, NULL));
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out_unit, 3), (int)floor(ox), (int)floor(oy), &v, &nd));
	CU_ASSERT_FALSE(nd);
	CU_ASSERT_DOUBLE_EQUAL(v, 45.0, 1e-3);

	rt_raster_destroy_with_bands(out_native);
	rt_raster_destroy_with_bands(out_unit);
	rt_raster_destroy_with_bands(src);
	rt_raster_destroy_with_bands(dsm);
}

/* A 0.5 m ridge above a 1000 m rising ray must still occlude the target cell,
 * while a ridge 0.5 m below the ray must remain visible. */
static void
test_ortho_small_ridge_high_ray_occlusion(void)
{
	rt_raster src = cu_ortho_make_photo(20, 20);
	rt_raster dsm = cu_ortho_make_dsm(5, 3, 250.0, 0.0, 32635);
	rt_band db = rt_raster_get_band(dsm, 0);
	rt_ortho_camera cam = {
	    .cam_x = 1125.0,
	    .cam_y = 375.0,
	    .cam_z = 1000.0,
	    .yaw_deg = -90.0,
	    .pitch_deg = -45.0,
	    .roll_deg = 0.0,
	    .focal_px = 100.0,
	    .max_pixel_size = 100.0,
	    .out_pixel_size = 0.0,
	    .resample = RT_NEAREST,
	    .check_occlusion = true,
	};
	bool failed = false, nd = false;
	char err[128] = {0};
	rt_raster out;
	uint16_t r;
	double ox = 0.0, oy = 0.0, v = 0.0;

	/* Ridge 0.5 m above the midpoint height (500 m) blocks (125, 375, 0) while the ridge survives. */
	for (r = 0; r < 3; r++)
		CU_ASSERT_TRUE(rt_band_set_pixel(db, 2, r, 500.5, NULL));
	out = rt_raster_orthorectify(src, dsm, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	CU_ASSERT_TRUE_FATAL(rt_raster_get_width(out) > 0 && rt_raster_get_height(out) > 0);
	/* Require the ridge pixel (625, 375) itself to survive in the output crop. */
	CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_cell(out, 625.0, 375.0, &ox, &oy, NULL));
	CU_ASSERT_TRUE_FATAL(ox >= 0 && oy >= 0 && ox < rt_raster_get_width(out) && oy < rt_raster_get_height(out));
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), (int)floor(ox), (int)floor(oy), &v, &nd));
	CU_ASSERT_FALSE(nd);
	CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_cell(out, 125.0, 375.0, &ox, &oy, NULL));
	{
		bool excluded = true;
		if (ox >= 0 && oy >= 0 && ox < rt_raster_get_width(out) && oy < rt_raster_get_height(out))
		{
			CU_ASSERT_TRUE(
			    rt_band_get_pixel(rt_raster_get_band(out, 0), (int)floor(ox), (int)floor(oy), &v, &nd));
			excluded = nd;
		}
		CU_ASSERT_TRUE(excluded);
	}
	rt_raster_destroy_with_bands(out);

	/* Positive control 1: unoccluded sees (125, 375, 0). */
	cam.check_occlusion = false;
	out = rt_raster_orthorectify(src, dsm, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	CU_ASSERT_TRUE_FATAL(rt_raster_get_width(out) > 0 && rt_raster_get_height(out) > 0);
	CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_cell(out, 125.0, 375.0, &ox, &oy, NULL));
	CU_ASSERT_TRUE_FATAL(ox >= 0 && oy >= 0 && ox < rt_raster_get_width(out) && oy < rt_raster_get_height(out));
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), (int)floor(ox), (int)floor(oy), &v, &nd));
	CU_ASSERT_FALSE(nd);
	rt_raster_destroy_with_bands(out);

	/* Positive control 2: ridge 0.5 m below the midpoint (499.5 m) does NOT occlude. */
	for (r = 0; r < 3; r++)
		CU_ASSERT_TRUE(rt_band_set_pixel(db, 2, r, 499.5, NULL));
	cam.check_occlusion = true;
	out = rt_raster_orthorectify(src, dsm, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	CU_ASSERT_TRUE_FATAL(rt_raster_get_width(out) > 0 && rt_raster_get_height(out) > 0);
	CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_cell(out, 125.0, 375.0, &ox, &oy, NULL));
	CU_ASSERT_TRUE_FATAL(ox >= 0 && oy >= 0 && ox < rt_raster_get_width(out) && oy < rt_raster_get_height(out));
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), (int)floor(ox), (int)floor(oy), &v, &nd));
	CU_ASSERT_FALSE(nd);
	rt_raster_destroy_with_bands(out);

	rt_raster_destroy_with_bands(src);
	rt_raster_destroy_with_bands(dsm);
}

/* Snapping a near-center sample to z=0 next to a steep slope must also snap
 * its occlusion ray origin so tight tolerance never causes false self-occlusion. */
static void
test_ortho_snapped_origin_no_self_occlusion(void)
{
	rt_raster src = cu_ortho_make_photo(10, 10);
	rt_raster dsm = cu_ortho_make_dsm(2, 2, 1.0, 0.0, 32635);
	rt_band db = rt_raster_get_band(dsm, 0);
	rt_ortho_camera cam = {
	    .cam_x = 0.25,
	    .cam_y = 1.5,
	    .cam_z = 5.0,
	    .yaw_deg = 0.0,
	    .pitch_deg = -90.0,
	    .roll_deg = 0.0,
	    .focal_px = 10.0,
	    .max_pixel_size = 10.0,
	    .out_pixel_size = 1.000001,
	    .resample = RT_NEAREST,
	    .check_occlusion = true,
	};
	bool failed = false, nd = false;
	char err[128] = {0};
	rt_raster out;
	double ox = 0.0, oy = 0.0, v = 0.0;

	CU_ASSERT_TRUE(rt_band_set_pixel(db, 1, 0, 20.0, NULL));
	CU_ASSERT_TRUE(rt_band_set_pixel(db, 1, 1, 20.0, NULL));

	out = rt_raster_orthorectify(src, dsm, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	CU_ASSERT_TRUE_FATAL(rt_raster_get_width(out) > 0 && rt_raster_get_height(out) > 0);
	/* Row 0 snaps both axes; row 1 snaps X only. Neither may falsely self-occlude. */
	CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_cell(out, 0.5, 1.5, &ox, &oy, NULL));
	CU_ASSERT_TRUE_FATAL(ox >= 0 && oy >= 0 && ox < rt_raster_get_width(out) && oy < rt_raster_get_height(out));
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), (int)floor(ox), (int)floor(oy), &v, &nd));
	CU_ASSERT_FALSE(nd);
	CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_cell(out, 0.5, 0.5, &ox, &oy, NULL));
	CU_ASSERT_TRUE_FATAL(ox >= 0 && oy >= 0 && ox < rt_raster_get_width(out) && oy < rt_raster_get_height(out));
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), (int)floor(ox), (int)floor(oy), &v, &nd));
	CU_ASSERT_FALSE(nd);

	rt_raster_destroy_with_bands(out);
	rt_raster_destroy_with_bands(src);
	rt_raster_destroy_with_bands(dsm);
}

/* Snapping a pixel inside a row must not mutate the row Y coordinate for later columns. */
static void
test_ortho_row_wy_immutable_across_snap(void)
{
	rt_raster src = cu_ortho_make_photo(10, 10);
	rt_raster dsm_valid = cu_ortho_make_dsm(2, 2, 1.0, 0.0, 32635);
	rt_raster dsm_hole = cu_ortho_make_dsm(2, 2, 1.0, 0.0, 32635);
	rt_ortho_camera cam = {
	    .cam_x = 1.0,
	    .cam_y = 1.49999975,
	    .cam_z = 10.0,
	    .yaw_deg = 0.0,
	    .pitch_deg = -90.0,
	    .roll_deg = 0.0,
	    .focal_px = 10.0,
	    .max_pixel_size = 10.0,
	    .out_pixel_size = 1.000001,
	    .resample = RT_NEAREST,
	    .check_occlusion = false,
	};
	bool failed = false, nd1 = true, nd2 = true;
	char err[128] = {0};
	rt_raster out_valid, out_hole;
	double ox = 0.0, oy = 0.0, v1 = 0.0, v2 = 0.0;

	CU_ASSERT_TRUE(rt_band_set_pixel(rt_raster_get_band(dsm_hole, 0), 0, 0, -9999.0, NULL));

	out_valid = rt_raster_orthorectify(src, dsm_valid, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out_valid);

	out_hole = rt_raster_orthorectify(src, dsm_hole, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out_hole);

	CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_cell(out_valid, 1.5, 1.5, &ox, &oy, NULL));
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out_valid, 0), (int)floor(ox), (int)floor(oy), &v1, &nd1));
	CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_cell(out_hole, 1.5, 1.5, &ox, &oy, NULL));
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out_hole, 0), (int)floor(ox), (int)floor(oy), &v2, &nd2));
	CU_ASSERT_FALSE(nd1);
	CU_ASSERT_FALSE(nd2);
	CU_ASSERT_DOUBLE_EQUAL(v1, v2, 1e-6);

	rt_raster_destroy_with_bands(out_valid);
	rt_raster_destroy_with_bands(out_hole);
	rt_raster_destroy_with_bands(src);
	rt_raster_destroy_with_bands(dsm_valid);
	rt_raster_destroy_with_bands(dsm_hole);
}

/* Partial-NODATA diagonal occlusion: terrain 10s/(1+s) exceeds ray 9s near s=0.05
 * even when endpoint/midpoint samples miss the ridge. */
static void
test_ortho_partial_nodata_diagonal_occlusion(void)
{
	rt_raster src = cu_ortho_make_photo(10, 10);
	rt_raster dsm = cu_ortho_make_dsm(4, 4, 1.0, 0.0, 32635);
	rt_band db = rt_raster_get_band(dsm, 0);
	rt_ortho_camera cam = {
	    .cam_x = 3.5,
	    .cam_y = 0.5,
	    .cam_z = 18.0,
	    .yaw_deg = 0.0,
	    .pitch_deg = -90.0,
	    .roll_deg = 0.0,
	    .focal_px = 10.0,
	    .max_pixel_size = 0.0,
	    .out_pixel_size = 0.0,
	    .resample = RT_NEAREST,
	    .check_occlusion = true,
	};
	bool failed = false, nd = false;
	char err[128] = {0};
	rt_raster out;
	double ox = 0.0, oy = 0.0, v = 0.0;

	CU_ASSERT_TRUE(rt_band_set_pixel(db, 2, 1, 5.0, NULL));
	CU_ASSERT_TRUE(rt_band_set_pixel(db, 1, 2, 5.0, NULL));
	CU_ASSERT_TRUE(rt_band_set_pixel(db, 2, 2, -9999.0, NULL));

	out = rt_raster_orthorectify(src, dsm, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	CU_ASSERT_TRUE_FATAL(rt_raster_get_width(out) > 0 && rt_raster_get_height(out) > 0);
	/* Ridge cell (2.5, 2.5) must survive; target (1.5, 2.5) must be occluded. */
	CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_cell(out, 2.5, 2.5, &ox, &oy, NULL));
	CU_ASSERT_TRUE_FATAL(ox >= 0 && oy >= 0 && ox < rt_raster_get_width(out) && oy < rt_raster_get_height(out));
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), (int)floor(ox), (int)floor(oy), &v, &nd));
	CU_ASSERT_FALSE(nd);
	{
		bool excluded = true;
		CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_cell(out, 1.5, 2.5, &ox, &oy, NULL));
		if (ox >= 0 && oy >= 0 && ox < rt_raster_get_width(out) && oy < rt_raster_get_height(out))
		{
			CU_ASSERT_TRUE(
			    rt_band_get_pixel(rt_raster_get_band(out, 0), (int)floor(ox), (int)floor(oy), &v, &nd));
			excluded = nd;
		}
		CU_ASSERT_TRUE(excluded);
	}
	rt_raster_destroy_with_bands(out);

	/* Positive control: unoccluded sees (1.5, 2.5). */
	cam.check_occlusion = false;
	out = rt_raster_orthorectify(src, dsm, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	CU_ASSERT_TRUE_FATAL(rt_raster_get_width(out) > 0 && rt_raster_get_height(out) > 0);
	CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_cell(out, 1.5, 2.5, &ox, &oy, NULL));
	CU_ASSERT_TRUE_FATAL(ox >= 0 && oy >= 0 && ox < rt_raster_get_width(out) && oy < rt_raster_get_height(out));
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), (int)floor(ox), (int)floor(oy), &v, &nd));
	CU_ASSERT_FALSE(nd);

	rt_raster_destroy_with_bands(out);
	rt_raster_destroy_with_bands(src);
	rt_raster_destroy_with_bands(dsm);
}

/* Tiny positive bilinear weight (wsum ~ 1e-12) must still trigger occlusion. */
static void
test_ortho_partial_nodata_tiny_weight_occlusion(void)
{
	rt_raster src = cu_ortho_make_photo(10, 10);
	rt_raster dsm = cu_ortho_make_dsm(3, 2, 1.0, -9999.0, 32635);
	rt_band db = rt_raster_get_band(dsm, 0);
	rt_ortho_camera cam = {
	    .cam_x = 2.5,
	    .cam_y = 1.5 - ldexp(1.0, -37),
	    .cam_z = 20.0,
	    .yaw_deg = 0.0,
	    .pitch_deg = -90.0,
	    .roll_deg = 0.0,
	    .focal_px = 10.0,
	    .max_pixel_size = 10.0,
	    .out_pixel_size = 0.0,
	    .resample = RT_NEAREST,
	    .check_occlusion = true,
	};
	bool failed = false, nd = false;
	char err[128] = {0};
	rt_raster out;
	double ox = 0.0, oy = 0.0, v = 0.0;

	CU_ASSERT_TRUE(rt_band_set_pixel(db, 0, 0, 0.0, NULL));
	CU_ASSERT_TRUE(rt_band_set_pixel(db, 2, 1, 13.0, NULL));

	out = rt_raster_orthorectify(src, dsm, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	CU_ASSERT_TRUE_FATAL(rt_raster_get_width(out) > 0 && rt_raster_get_height(out) > 0);
	/* Ridge cell (2.5, 0.5) survives; target (0.5, 1.5) is occluded by tiny-weight corner. */
	CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_cell(out, 2.5, 0.5, &ox, &oy, NULL));
	CU_ASSERT_TRUE_FATAL(ox >= 0 && oy >= 0 && ox < rt_raster_get_width(out) && oy < rt_raster_get_height(out));
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), (int)floor(ox), (int)floor(oy), &v, &nd));
	CU_ASSERT_FALSE(nd);
	{
		bool excluded = true;
		CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_cell(out, 0.5, 1.5, &ox, &oy, NULL));
		if (ox >= 0 && oy >= 0 && ox < rt_raster_get_width(out) && oy < rt_raster_get_height(out))
		{
			CU_ASSERT_TRUE(
			    rt_band_get_pixel(rt_raster_get_band(out, 0), (int)floor(ox), (int)floor(oy), &v, &nd));
			excluded = nd;
		}
		CU_ASSERT_TRUE(excluded);
	}
	rt_raster_destroy_with_bands(out);

	/* Positive control: unoccluded sees (0.5, 1.5). */
	cam.check_occlusion = false;
	out = rt_raster_orthorectify(src, dsm, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	CU_ASSERT_TRUE_FATAL(rt_raster_get_width(out) > 0 && rt_raster_get_height(out) > 0);
	CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_cell(out, 0.5, 1.5, &ox, &oy, NULL));
	CU_ASSERT_TRUE_FATAL(ox >= 0 && oy >= 0 && ox < rt_raster_get_width(out) && oy < rt_raster_get_height(out));
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), (int)floor(ox), (int)floor(oy), &v, &nd));
	CU_ASSERT_FALSE(nd);

	rt_raster_destroy_with_bands(out);
	rt_raster_destroy_with_bands(src);
	rt_raster_destroy_with_bands(dsm);
}

/* Factored bilinear evaluation must not produce cancellation residue (e.g.
 * ratio 4.0 from 2^-52/2^-54) at a zero-weight endpoint next to NODATA. */
static void
test_ortho_partial_nodata_zero_weight_endpoint(void)
{
	rt_raster src = cu_ortho_make_photo(10, 10);
	rt_raster dsm = cu_ortho_make_dsm(3, 1, 1.0, 3.0, 32635);
	rt_band db = rt_raster_get_band(dsm, 0);
	rt_ortho_camera cam = {
	    .cam_x = 2.4,
	    .cam_y = 0.5,
	    .cam_z = 4.0,
	    .yaw_deg = 0.0,
	    .pitch_deg = -90.0,
	    .roll_deg = 0.0,
	    .focal_px = 2.0,
	    .max_pixel_size = 10.0,
	    .out_pixel_size = 0.0,
	    .resample = RT_NEAREST,
	    .check_occlusion = true,
	};
	bool failed = false, nd = false;
	char err[128] = {0};
	rt_raster out;
	double ox = 0.0, oy = 0.0, v = 0.0;

	CU_ASSERT_TRUE(rt_band_set_pixel(db, 1, 0, -9999.0, NULL));
	CU_ASSERT_TRUE(rt_band_set_pixel(db, 2, 0, 3.5, NULL));

	out = rt_raster_orthorectify(src, dsm, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	CU_ASSERT_TRUE_FATAL(rt_raster_get_width(out) > 0 && rt_raster_get_height(out) > 0);
	CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_cell(out, 0.5, 0.5, &ox, &oy, NULL));
	CU_ASSERT_TRUE_FATAL(ox >= 0 && oy >= 0 && ox < rt_raster_get_width(out) && oy < rt_raster_get_height(out));
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), (int)floor(ox), (int)floor(oy), &v, &nd));
	CU_ASSERT_FALSE(nd);
	CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_cell(out, 2.5, 0.5, &ox, &oy, NULL));
	CU_ASSERT_TRUE_FATAL(ox >= 0 && oy >= 0 && ox < rt_raster_get_width(out) && oy < rt_raster_get_height(out));
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), (int)floor(ox), (int)floor(oy), &v, &nd));
	CU_ASSERT_FALSE(nd);

	rt_raster_destroy_with_bands(out);
	rt_raster_destroy_with_bands(src);
	rt_raster_destroy_with_bands(dsm);
}

/* Prepending 32,768 NODATA rows must not lose tiny displacements when
 * evaluating factored bilinear weights in stencil-local coordinates. */
static void
test_ortho_partial_nodata_translated_tiny_weight_occlusion(void)
{
	rt_raster src = cu_ortho_make_photo(10, 10);
	rt_raster dsm = cu_ortho_make_dsm(3, 32770, 1.0, -9999.0, 32635);
	rt_band db = rt_raster_get_band(dsm, 0);
	rt_ortho_camera cam = {
	    .cam_x = 4.5,
	    .cam_y = 1.5 - ldexp(1.0, -37),
	    .cam_z = 40.0,
	    .yaw_deg = 0.0,
	    .pitch_deg = -90.0,
	    .roll_deg = 0.0,
	    .focal_px = 10.0,
	    .max_pixel_size = 10.0,
	    .out_pixel_size = 0.0,
	    .resample = RT_NEAREST,
	    .check_occlusion = true,
	};
	bool failed = false, nd = false;
	char err[128] = {0};
	rt_raster out;
	double ox = 0.0, oy = 0.0, v = 0.0;

	CU_ASSERT_TRUE(rt_band_set_pixel(db, 0, 32768, 0.0, NULL));
	CU_ASSERT_TRUE(rt_band_set_pixel(db, 2, 32769, 13.0, NULL));

	out = rt_raster_orthorectify(src, dsm, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	CU_ASSERT_TRUE_FATAL(rt_raster_get_width(out) > 0 && rt_raster_get_height(out) > 0);
	/* Ridge cell (2.5, 0.5) survives; target (0.5, 1.5) is occluded. */
	CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_cell(out, 2.5, 0.5, &ox, &oy, NULL));
	CU_ASSERT_TRUE_FATAL(ox >= 0 && oy >= 0 && ox < rt_raster_get_width(out) && oy < rt_raster_get_height(out));
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), (int)floor(ox), (int)floor(oy), &v, &nd));
	CU_ASSERT_FALSE(nd);
	{
		bool excluded = true;
		CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_cell(out, 0.5, 1.5, &ox, &oy, NULL));
		if (ox >= 0 && oy >= 0 && ox < rt_raster_get_width(out) && oy < rt_raster_get_height(out))
		{
			CU_ASSERT_TRUE(
			    rt_band_get_pixel(rt_raster_get_band(out, 0), (int)floor(ox), (int)floor(oy), &v, &nd));
			excluded = nd;
		}
		CU_ASSERT_TRUE(excluded);
	}
	rt_raster_destroy_with_bands(out);

	/* Positive control: unoccluded sees (0.5, 1.5). */
	cam.check_occlusion = false;
	out = rt_raster_orthorectify(src, dsm, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	CU_ASSERT_TRUE_FATAL(rt_raster_get_width(out) > 0 && rt_raster_get_height(out) > 0);
	CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_cell(out, 0.5, 1.5, &ox, &oy, NULL));
	CU_ASSERT_TRUE_FATAL(ox >= 0 && oy >= 0 && ox < rt_raster_get_width(out) && oy < rt_raster_get_height(out));
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), (int)floor(ox), (int)floor(oy), &v, &nd));
	CU_ASSERT_FALSE(nd);

	rt_raster_destroy_with_bands(out);
	rt_raster_destroy_with_bands(src);
	rt_raster_destroy_with_bands(dsm);
}

/* Band N+4 (slant_range) is exact Euclidean distance ||X - C|| and is
 * independent of surface tilt. */
static void
test_ortho_quality_slant_range_tilt_invariant(void)
{
	rt_raster src = cu_ortho_make_photo(10, 10);
	rt_raster dsm_flat = cu_ortho_make_dsm(3, 3, 1.0, 0.0, 32635);
	rt_raster dsm_tilt = cu_ortho_make_dsm(3, 3, 1.0, 0.0, 32635);
	rt_ortho_camera cam = {
	    .cam_x = 0.0,
	    .cam_y = 0.0,
	    .cam_z = 100.0,
	    .yaw_deg = 90.0,
	    .pitch_deg = -45.0,
	    .roll_deg = 0.0,
	    .focal_px = 10.0,
	    .max_pixel_size = 50.0,
	    .out_pixel_size = 1.0,
	    .resample = RT_NEAREST,
	    .check_occlusion = false,
	    .include_quality_bands = true,
	};
	bool failed = false, nd = false;
	char err[128] = {0};
	rt_raster out_flat, out_tilt;
	double sr_flat = 0.0, sr_tilt = 0.0, ang_flat = 0.0, ang_tilt = 0.0;
	double ox = 0.0, oy = 0.0;
	uint16_t r, c;

	rt_raster_set_offsets(dsm_flat, 98.5, 1.5);
	rt_raster_set_offsets(dsm_tilt, 98.5, 1.5);
	/* Tilt around ground (100, 0, 0) so center stays at z=0 while normal rotates. */
	for (r = 0; r < 3; r++)
		for (c = 0; c < 3; c++)
			CU_ASSERT_TRUE(
			    rt_band_set_pixel(rt_raster_get_band(dsm_tilt, 0), c, r, 0.5 * ((double)c - 1.0), NULL));

	out_flat = rt_raster_orthorectify(src, dsm_flat, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out_flat);
	CU_ASSERT_EQUAL_FATAL(rt_raster_get_num_bands(out_flat), 5);
	CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_cell(out_flat, 100.0, 0.0, &ox, &oy, NULL));
	CU_ASSERT_TRUE(
	    rt_band_get_pixel(rt_raster_get_band(out_flat, 3), (int)floor(ox), (int)floor(oy), &ang_flat, &nd));
	CU_ASSERT_FALSE(nd);
	CU_ASSERT_TRUE(
	    rt_band_get_pixel(rt_raster_get_band(out_flat, 4), (int)floor(ox), (int)floor(oy), &sr_flat, &nd));
	CU_ASSERT_FALSE(nd);
	CU_ASSERT_DOUBLE_EQUAL(sr_flat, 141.421356, 1e-4);

	out_tilt = rt_raster_orthorectify(src, dsm_tilt, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out_tilt);
	CU_ASSERT_EQUAL_FATAL(rt_raster_get_num_bands(out_tilt), 5);
	CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_cell(out_tilt, 100.0, 0.0, &ox, &oy, NULL));
	CU_ASSERT_TRUE(
	    rt_band_get_pixel(rt_raster_get_band(out_tilt, 3), (int)floor(ox), (int)floor(oy), &ang_tilt, &nd));
	CU_ASSERT_FALSE(nd);
	CU_ASSERT_TRUE(
	    rt_band_get_pixel(rt_raster_get_band(out_tilt, 4), (int)floor(ox), (int)floor(oy), &sr_tilt, &nd));
	CU_ASSERT_FALSE(nd);
	CU_ASSERT_TRUE(fabs(ang_tilt - ang_flat) > 10.0);
	CU_ASSERT_DOUBLE_EQUAL(sr_tilt, sr_flat, 1e-4);

	rt_raster_destroy_with_bands(out_flat);
	rt_raster_destroy_with_bands(out_tilt);
	rt_raster_destroy_with_bands(src);
	rt_raster_destroy_with_bands(dsm_flat);
	rt_raster_destroy_with_bands(dsm_tilt);
}

/* Vertically mirrored translated tiny-weight case: stencil row selection must
 * stay exact in cell-local coordinates regardless of ray direction. */
static void
test_ortho_partial_nodata_translated_mirrored_occlusion(void)
{
	rt_raster src = cu_ortho_make_photo(10, 10);
	rt_raster dsm = cu_ortho_make_dsm(3, 32770, 1.0, -9999.0, 32635);
	rt_band db = rt_raster_get_band(dsm, 0);
	rt_ortho_camera cam = {
	    .cam_x = 4.5,
	    .cam_y = 0.5 + ldexp(1.0, -37),
	    .cam_z = 40.0,
	    .yaw_deg = 0.0,
	    .pitch_deg = -90.0,
	    .roll_deg = 0.0,
	    .focal_px = 10.0,
	    .max_pixel_size = 10.0,
	    .out_pixel_size = 0.0,
	    .resample = RT_NEAREST,
	    .check_occlusion = true,
	};
	bool failed = false, nd = false;
	char err[128] = {0};
	rt_raster out;
	double ox = 0.0, oy = 0.0, v = 0.0;

	CU_ASSERT_TRUE(rt_band_set_pixel(db, 0, 32769, 0.0, NULL));
	CU_ASSERT_TRUE(rt_band_set_pixel(db, 2, 32768, 13.0, NULL));

	out = rt_raster_orthorectify(src, dsm, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	CU_ASSERT_TRUE_FATAL(rt_raster_get_width(out) > 0 && rt_raster_get_height(out) > 0);
	/* Ridge cell (2.5, 1.5) survives; target (0.5, 0.5) is occluded. */
	CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_cell(out, 2.5, 1.5, &ox, &oy, NULL));
	CU_ASSERT_TRUE_FATAL(ox >= 0 && oy >= 0 && ox < rt_raster_get_width(out) && oy < rt_raster_get_height(out));
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), (int)floor(ox), (int)floor(oy), &v, &nd));
	CU_ASSERT_FALSE(nd);
	{
		bool excluded = true;
		CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_cell(out, 0.5, 0.5, &ox, &oy, NULL));
		if (ox >= 0 && oy >= 0 && ox < rt_raster_get_width(out) && oy < rt_raster_get_height(out))
		{
			CU_ASSERT_TRUE(
			    rt_band_get_pixel(rt_raster_get_band(out, 0), (int)floor(ox), (int)floor(oy), &v, &nd));
			excluded = nd;
		}
		CU_ASSERT_TRUE(excluded);
	}
	rt_raster_destroy_with_bands(out);

	/* Positive control: unoccluded sees (0.5, 0.5). */
	cam.check_occlusion = false;
	out = rt_raster_orthorectify(src, dsm, 0, &cam, &failed, err, sizeof(err));
	CU_ASSERT_FALSE(failed);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	CU_ASSERT_TRUE_FATAL(rt_raster_get_width(out) > 0 && rt_raster_get_height(out) > 0);
	CU_ASSERT_TRUE_FATAL(rt_raster_geopoint_to_cell(out, 0.5, 0.5, &ox, &oy, NULL));
	CU_ASSERT_TRUE_FATAL(ox >= 0 && oy >= 0 && ox < rt_raster_get_width(out) && oy < rt_raster_get_height(out));
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), (int)floor(ox), (int)floor(oy), &v, &nd));
	CU_ASSERT_FALSE(nd);

	rt_raster_destroy_with_bands(out);
	rt_raster_destroy_with_bands(src);
	rt_raster_destroy_with_bands(dsm);
}

void ortho_suite_setup(void);
void
ortho_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("ortho", NULL, NULL);
	PG_ADD_TEST(suite, test_ortho_nadir_flat);
	PG_ADD_TEST(suite, test_ortho_oblique_horizon_cutoff);
	PG_ADD_TEST(suite, test_ortho_occlusion);
	PG_ADD_TEST(suite, test_ortho_custom_pixel_size);
	PG_ADD_TEST(suite, test_ortho_empty_and_errors);
	PG_ADD_TEST(suite, test_ortho_quality_bands);
	PG_ADD_TEST(suite, test_ortho_skewed_slope);
	PG_ADD_TEST(suite, test_ortho_black_pixels_and_datum_invariance);
	PG_ADD_TEST(suite, test_ortho_native_vs_unit_grid_slope_parity);
	PG_ADD_TEST(suite, test_ortho_small_ridge_high_ray_occlusion);
	PG_ADD_TEST(suite, test_ortho_snapped_origin_no_self_occlusion);
	PG_ADD_TEST(suite, test_ortho_row_wy_immutable_across_snap);
	PG_ADD_TEST(suite, test_ortho_partial_nodata_diagonal_occlusion);
	PG_ADD_TEST(suite, test_ortho_partial_nodata_tiny_weight_occlusion);
	PG_ADD_TEST(suite, test_ortho_partial_nodata_zero_weight_endpoint);
	PG_ADD_TEST(suite, test_ortho_partial_nodata_translated_tiny_weight_occlusion);
	PG_ADD_TEST(suite, test_ortho_quality_slant_range_tilt_invariant);
	PG_ADD_TEST(suite, test_ortho_partial_nodata_translated_mirrored_occlusion);
}

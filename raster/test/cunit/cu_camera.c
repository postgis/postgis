/*
 *
 * WKTRaster - Raster Types for PostGIS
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

static size_t cu_cam_alloc_count = 0;
static size_t cu_cam_realloc_count = 0;

static void *
cu_cam_counting_alloc(size_t size)
{
	cu_cam_alloc_count++;
	return default_rt_allocator(size);
}

static void *
cu_cam_counting_realloc(void *mem, size_t size)
{
	cu_cam_realloc_count++;
	return default_rt_reallocator(mem, size);
}

static void
cu_cam_install_counting_alloc(void)
{
	cu_cam_alloc_count = 0;
	cu_cam_realloc_count = 0;
	rt_set_handlers(cu_cam_counting_alloc,
			cu_cam_counting_realloc,
			default_rt_deallocator,
			NULL,
			default_rt_info_handler,
			default_rt_warning_handler);
}

static void
cu_cam_project(const rt_camera_pose *cam,
	       uint32_t width,
	       uint32_t height,
	       double x,
	       double y,
	       double z,
	       double *u_out,
	       double *v_out)
{
	double psi = cam->yaw_deg * (M_PI / 180.0);
	double th = cam->pitch_deg * (M_PI / 180.0);
	double ph = cam->roll_deg * (M_PI / 180.0);
	double sy = sin(psi), cy = cos(psi);
	double sp = sin(th), cp = cos(th);
	double sr = sin(ph), cr = cos(ph);
	double r[3], d[3], f[3], p[3];
	double xc, yc, zc, xn, yn, r2, radial;

	r[0] = cr * cy + sr * sp * sy;
	r[1] = -cr * sy + sr * sp * cy;
	r[2] = -sr * cp;
	d[0] = -sr * cy + cr * sp * sy;
	d[1] = sr * sy + cr * sp * cy;
	d[2] = -cr * cp;
	f[0] = cp * sy;
	f[1] = cp * cy;
	f[2] = sp;

	p[0] = x - cam->cam_x;
	p[1] = y - cam->cam_y;
	p[2] = z - cam->cam_z;
	xc = r[0] * p[0] + r[1] * p[1] + r[2] * p[2];
	yc = d[0] * p[0] + d[1] * p[1] + d[2] * p[2];
	zc = f[0] * p[0] + f[1] * p[1] + f[2] * p[2];

	CU_ASSERT_TRUE_FATAL(zc > 0.0);
	xn = xc / zc;
	yn = yc / zc;
	r2 = xn * xn + yn * yn;
	radial = 1.0 + cam->k1 * r2;
	*u_out = (double)width * 0.5 + cam->focal_px * radial * xn;
	*v_out = (double)height * 0.5 + cam->focal_px * radial * yn;
}

static rt_raster
cu_make_hill_dsm(uint16_t w, uint16_t h, double ulx, double uly, double px, double py)
{
	rt_raster rast = rt_raster_new(w, h);
	rt_band band;
	uint16_t x, y;

	CU_ASSERT_PTR_NOT_NULL_FATAL(rast);
	rt_raster_set_offsets(rast, ulx, uly);
	rt_raster_set_scale(rast, px, py);
	band = cu_add_band(rast, PT_32BF, 1, -9999.0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(band);

	for (y = 0; y < h; y++)
	{
		for (x = 0; x < w; x++)
		{
			double dx = ((double)x - (double)w * 0.5) / 10.0;
			double dy = ((double)y - (double)h * 0.5) / 10.0;
			double z = 100.0 + 40.0 * exp(-0.15 * (dx * dx + dy * dy)) + 0.5 * (double)x - 0.3 * (double)y;
			rt_band_set_pixel(band, x, y, z, NULL);
		}
	}
	return rast;
}

static double
cu_hill_z(uint16_t w, uint16_t h, double ulx, double uly, double px, double py, double x, double y)
{
	double gx = (x - ulx) / px - 0.5;
	double gy = (y - uly) / py - 0.5;
	double dx = (gx - (double)w * 0.5) / 10.0;
	double dy = (gy - (double)h * 0.5) / 10.0;
	return 100.0 + 40.0 * exp(-0.15 * (dx * dx + dy * dy)) + 0.5 * gx - 0.3 * gy;
}

static void
test_camera_ray_nadir_and_misses(void)
{
	rt_raster dsm = cu_make_hill_dsm(64, 64, 0.0, 640.0, 10.0, -10.0);
	rt_band band = rt_raster_get_band(dsm, 0);
	rt_camera_pose cam;
	bool hit = false;
	double hx = 0.0, hy = 0.0, hz = 0.0, expected_z;

	memset(&cam, 0, sizeof(cam));
	cam.cam_x = 320.0;
	cam.cam_y = 320.0;
	cam.cam_z = 500.0;
	cam.yaw_deg = 0.0;
	cam.pitch_deg = -90.0;
	cam.roll_deg = 0.0;
	cam.focal_px = 800.0;
	cam.k1 = 0.0;

	/* Center nadir pixel should hit directly beneath camera. */
	CU_ASSERT_TRUE(rt_camera_ray(dsm, 0, &cam, 500.0, 400.0, 1000, 800, &hit, &hx, &hy, &hz));
	CU_ASSERT_TRUE(hit);
	expected_z = cu_hill_z(64, 64, 0.0, 640.0, 10.0, -10.0, 320.0, 320.0);
	CU_ASSERT_DOUBLE_EQUAL(hx, 320.0, 1e-4);
	CU_ASSERT_DOUBLE_EQUAL(hy, 320.0, 1e-4);
	CU_ASSERT_DOUBLE_EQUAL(hz, expected_z, 0.1);

	/* Looking up into the sky must miss. */
	cam.pitch_deg = 20.0;
	CU_ASSERT_TRUE(rt_camera_ray(dsm, 0, &cam, 500.0, 400.0, 1000, 800, &hit, &hx, &hy, &hz));
	CU_ASSERT_FALSE(hit);

	/* Looking horizontally off-DSM above terrain must miss. */
	cam.pitch_deg = 0.0;
	CU_ASSERT_TRUE(rt_camera_ray(dsm, 0, &cam, 500.0, 400.0, 1000, 800, &hit, &hx, &hy, &hz));
	CU_ASSERT_FALSE(hit);

	/* Looking horizontally away from DSM below max terrain exercises slab clipping. */
	cam.cam_x = -100.0;
	cam.cam_y = 320.0;
	cam.cam_z = 50.0;
	cam.yaw_deg = 270.0;
	cam.pitch_deg = 0.0;
	CU_ASSERT_TRUE(rt_camera_ray(dsm, 0, &cam, 500.0, 400.0, 1000, 800, &hit, &hx, &hy, &hz));
	CU_ASSERT_FALSE(hit);

	cam.cam_x = 320.0;
	cam.cam_y = 320.0;
	cam.cam_z = 500.0;
	cam.yaw_deg = 0.0;

	/* Out-of-bounds band index returns miss cleanly. */
	cam.pitch_deg = -90.0;
	CU_ASSERT_TRUE(rt_camera_ray(dsm, 3, &cam, 500.0, 400.0, 1000, 800, &hit, &hx, &hy, &hz));
	CU_ASSERT_FALSE(hit);

	/* NODATA cell beneath nadir ray must return miss. */
	rt_band_set_pixel(band, 31, 31, -9999.0, NULL);
	rt_band_set_pixel(band, 32, 32, -9999.0, NULL);
	rt_band_set_pixel(band, 31, 32, -9999.0, NULL);
	rt_band_set_pixel(band, 32, 31, -9999.0, NULL);
	CU_ASSERT_TRUE(rt_camera_ray(dsm, 0, &cam, 500.0, 400.0, 1000, 800, &hit, &hx, &hy, &hz));
	CU_ASSERT_FALSE(hit);

	/* Extreme negative k1 past barrel fold must miss cleanly. */
	cam.k1 = -2.0;
	CU_ASSERT_TRUE(rt_camera_ray(dsm, 0, &cam, 999.0, 799.0, 1000, 800, &hit, &hx, &hy, &hz));
	CU_ASSERT_FALSE(hit);

	cu_free_raster(dsm);
}

static void
test_camera_ray_oblique_distortion_and_utm(void)
{
	double ulx = 500000.0, uly = 4600640.0;
	rt_raster dsm = cu_make_hill_dsm(64, 64, ulx, uly, 10.0, -10.0);
	rt_camera_pose true_cam, solved;
	rt_camera_gcp gcps[9];
	static const double offsets[9][2] = {
		{180.0, 180.0}, {320.0, 180.0}, {460.0, 180.0},
		{180.0, 320.0}, {320.0, 320.0}, {460.0, 320.0},
		{180.0, 460.0}, {320.0, 460.0}, {460.0, 460.0}
	};
	int i;

	memset(&true_cam, 0, sizeof(true_cam));
	true_cam.cam_x = ulx + 120.0;
	true_cam.cam_y = uly - 520.0;
	true_cam.cam_z = 480.0;
	true_cam.yaw_deg = 42.0;
	true_cam.pitch_deg = -48.0;
	true_cam.roll_deg = 7.5;
	true_cam.focal_px = 900.0;
	true_cam.k1 = -0.12;

	for (i = 0; i < 9; i++)
	{
		double wx = ulx + offsets[i][0];
		double wy = uly - offsets[i][1];
		double wz = cu_hill_z(64, 64, ulx, uly, 10.0, -10.0, wx, wy);
		double u, v, hx = 0.0, hy = 0.0, hz = 0.0;
		bool hit = false;

		cu_cam_project(&true_cam, 1280, 960, wx, wy, wz, &u, &v);
		CU_ASSERT_TRUE(rt_camera_ray(dsm, 0, &true_cam, u, v, 1280, 960, &hit, &hx, &hy, &hz));
		CU_ASSERT_TRUE(hit);
		CU_ASSERT_DOUBLE_EQUAL(hx, wx, 0.2);
		CU_ASSERT_DOUBLE_EQUAL(hy, wy, 0.2);
		CU_ASSERT_DOUBLE_EQUAL(hz, wz, 0.2);

		gcps[i].u = u;
		gcps[i].v = v;
		gcps[i].x = hx;
		gcps[i].y = hy;
		gcps[i].z = hz;
	}

	/* Solve camera pose + focal + k1 from ray-cast GCPs with no initial hints. */
	{
		rt_camera_pose init;
		memset(&init, 0, sizeof(init));
		memset(&solved, 0, sizeof(solved));
		CU_ASSERT_TRUE(rt_solve_camera(gcps, 9, 1280, 960, false, false, false, false, true, true, &init, &solved));
		CU_ASSERT_TRUE(solved.rms_px < 0.1);
		CU_ASSERT_DOUBLE_EQUAL(solved.cam_x, true_cam.cam_x, 0.5);
		CU_ASSERT_DOUBLE_EQUAL(solved.cam_y, true_cam.cam_y, 0.5);
		CU_ASSERT_DOUBLE_EQUAL(solved.cam_z, true_cam.cam_z, 0.5);
		CU_ASSERT_DOUBLE_EQUAL(solved.yaw_deg, true_cam.yaw_deg, 0.2);
		CU_ASSERT_DOUBLE_EQUAL(solved.pitch_deg, true_cam.pitch_deg, 0.2);
		CU_ASSERT_DOUBLE_EQUAL(solved.roll_deg, true_cam.roll_deg, 0.2);
		CU_ASSERT_DOUBLE_EQUAL(solved.focal_px, true_cam.focal_px, 1.0);
		CU_ASSERT_DOUBLE_EQUAL(solved.k1, true_cam.k1, 0.005);

		/* Fixed k1 via initial->k1 must propagate to all DLT/homography candidates. */
		memset(&init, 0, sizeof(init));
		init.focal_px = true_cam.focal_px;
		init.k1 = true_cam.k1;
		memset(&solved, 0, sizeof(solved));
		CU_ASSERT_TRUE(rt_solve_camera(gcps, 9, 1280, 960, false, false, false, true, false, false, &init, &solved));
		CU_ASSERT_TRUE(solved.rms_px < 0.1);
		CU_ASSERT_DOUBLE_EQUAL(solved.k1, true_cam.k1, 1e-12);
		CU_ASSERT_DOUBLE_EQUAL(solved.cam_x, true_cam.cam_x, 0.5);
		CU_ASSERT_DOUBLE_EQUAL(solved.cam_y, true_cam.cam_y, 0.5);
		CU_ASSERT_DOUBLE_EQUAL(solved.cam_z, true_cam.cam_z, 0.5);
	}

	/* Non-flagged NaN/Inf cells in 64BF (true IEEE Inf, not clamped FLT_MAX)
	 * must not poison block-max bounds or ray hits. */
	{
		rt_raster dsm64 = rt_raster_new(8, 8);
		rt_band band64;
		bool hit = false;
		double hx = 0.0, hy = 0.0, hz = 0.0;
		rt_camera_pose nadir;
		uint16_t rx, ry;

		CU_ASSERT_PTR_NOT_NULL_FATAL(dsm64);
		rt_raster_set_offsets(dsm64, 0.0, 8.0);
		rt_raster_set_scale(dsm64, 1.0, -1.0);
		band64 = cu_add_band(dsm64, PT_64BF, 1, -9999.0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(band64);
		for (ry = 0; ry < 8; ry++)
			for (rx = 0; rx < 8; rx++)
				rt_band_set_pixel(band64, rx, ry, 50.0, NULL);

		rt_band_set_pixel(band64, 0, 0, INFINITY, NULL);
		rt_band_set_pixel(band64, 1, 0, NAN, NULL);
		rt_band_set_pixel(band64, 2, 0, -INFINITY, NULL);

		memset(&nadir, 0, sizeof(nadir));
		nadir.cam_x = 4.5;
		nadir.cam_y = 3.5;
		nadir.cam_z = 200.0;
		nadir.pitch_deg = -90.0;
		nadir.focal_px = 800.0;
		CU_ASSERT_TRUE(rt_camera_ray(dsm64, 0, &nadir, 640.0, 480.0, 1280, 960, &hit, &hx, &hy, &hz));
		CU_ASSERT_TRUE(hit);
		CU_ASSERT_DOUBLE_EQUAL(hz, 50.0, 1e-9);

		/* Nadir ray directly over +Inf cell must miss. */
		nadir.cam_x = 0.5;
		nadir.cam_y = 7.5;
		CU_ASSERT_TRUE(rt_camera_ray(dsm64, 0, &nadir, 640.0, 480.0, 1280, 960, &hit, &hx, &hy, &hz));
		CU_ASSERT_FALSE(hit);

		/* Oblique ray passing over valid cells with +Inf/-Inf/NaN in same block. */
		nadir.cam_x = 3.5;
		nadir.cam_y = 3.5;
		nadir.cam_z = 52.0;
		nadir.yaw_deg = 90.0;
		nadir.pitch_deg = -45.0;
		CU_ASSERT_TRUE(rt_camera_ray(dsm64, 0, &nadir, 640.0, 480.0, 1280, 960, &hit, &hx, &hy, &hz));
		CU_ASSERT_TRUE(hit);
		CU_ASSERT_DOUBLE_EQUAL(hx, 5.5, 1e-6);
		CU_ASSERT_DOUBLE_EQUAL(hz, 50.0, 1e-6);

		rt_raster_destroy_with_bands(dsm64);
	}

	cu_free_raster(dsm);
}

static void
test_solve_camera_coplanar_and_noise(void)
{
	rt_camera_pose true_cam, init, solved;
	rt_camera_gcp gcps[6];
	static const double pts[6][2] = {
		{-80.0, -60.0}, {80.0, -60.0}, {80.0, 60.0},
		{-80.0, 60.0}, {0.0, -20.0}, {20.0, 30.0}
	};
	static const double noise[6][2] = {
		{0.25, -0.15}, {-0.20, 0.30}, {0.10, 0.22},
		{-0.30, -0.10}, {0.15, -0.25}, {-0.05, 0.18}
	};
	int i;

	/* Pure nadir, coplanar flat ground, minimum 4 GCPs. */
	memset(&true_cam, 0, sizeof(true_cam));
	true_cam.cam_x = 12.0;
	true_cam.cam_y = -8.0;
	true_cam.cam_z = 260.0;
	true_cam.yaw_deg = 0.0;
	true_cam.pitch_deg = -90.0;
	true_cam.roll_deg = 0.0;
	true_cam.focal_px = 700.0;
	true_cam.k1 = 0.0;

	for (i = 0; i < 6; i++)
	{
		gcps[i].x = pts[i][0];
		gcps[i].y = pts[i][1];
		gcps[i].z = 50.0;
		cu_cam_project(&true_cam, 1000, 800, gcps[i].x, gcps[i].y, gcps[i].z, &gcps[i].u, &gcps[i].v);
	}

	memset(&init, 0, sizeof(init));
	init.focal_px = 700.0;
	memset(&solved, 0, sizeof(solved));
	CU_ASSERT_TRUE(rt_solve_camera(gcps, 4, 1000, 800, false, false, false, true, false, false, &init, &solved));
	CU_ASSERT_TRUE(solved.rms_px < 0.01);
	CU_ASSERT_DOUBLE_EQUAL(solved.cam_x, true_cam.cam_x, 0.1);
	CU_ASSERT_DOUBLE_EQUAL(solved.cam_y, true_cam.cam_y, 0.1);
	CU_ASSERT_DOUBLE_EQUAL(solved.cam_z, true_cam.cam_z, 0.1);
	CU_ASSERT_DOUBLE_EQUAL(solved.pitch_deg, -90.0, 0.05);

	/* Add small image noise on 6 points and verify stable convergence. */
	for (i = 0; i < 6; i++)
	{
		gcps[i].u += noise[i][0];
		gcps[i].v += noise[i][1];
	}
	CU_ASSERT_TRUE(rt_solve_camera(gcps, 6, 1000, 800, false, false, false, true, false, false, &init, &solved));
	CU_ASSERT_TRUE(solved.rms_px < 0.5);
	CU_ASSERT_DOUBLE_EQUAL(solved.cam_x, true_cam.cam_x, 2.0);
	CU_ASSERT_DOUBLE_EQUAL(solved.cam_y, true_cam.cam_y, 2.0);
	CU_ASSERT_DOUBLE_EQUAL(solved.cam_z, true_cam.cam_z, 2.0);
}

static void
test_solve_camera_errors(void)
{
	rt_camera_gcp gcps[4];
	rt_camera_pose init, solved;
	int i;

	memset(&init, 0, sizeof(init));
	memset(&solved, 0, sizeof(solved));

	/* Insufficient GCPs. */
	for (i = 0; i < 4; i++)
	{
		gcps[i].x = (double)i * 10.0;
		gcps[i].y = (double)i * 20.0;
		gcps[i].z = (double)i * 5.0;
		gcps[i].u = 100.0 + (double)i * 40.0;
		gcps[i].v = 100.0 + (double)i * 30.0;
	}
	cu_error_msg_reset();
	CU_ASSERT_FALSE(rt_solve_camera(gcps, 3, 800, 600, false, false, false, false, false, false, &init, &solved));

	/* Collinear 3D and 2D GCPs. */
	cu_error_msg_reset();
	CU_ASSERT_FALSE(rt_solve_camera(gcps, 4, 800, 600, false, false, false, false, false, false, &init, &solved));

	/* Non-finite GCP coordinate (genuinely non-collinear layout). */
	gcps[0].x = 0.0;   gcps[0].y = 0.0;   gcps[0].z = 0.0;   gcps[0].u = 100.0; gcps[0].v = 100.0;
	gcps[1].x = 100.0; gcps[1].y = 0.0;   gcps[1].z = 0.0;   gcps[1].u = 500.0; gcps[1].v = 100.0;
	gcps[2].x = 100.0; gcps[2].y = 100.0; gcps[2].z = 0.0;   gcps[2].u = 500.0; gcps[2].v = 400.0;
	gcps[3].x = 0.0;   gcps[3].y = 100.0; gcps[3].z = NAN;   gcps[3].u = 100.0; gcps[3].v = 400.0;
	cu_error_msg_reset();
	CU_ASSERT_FALSE(rt_solve_camera(gcps, 4, 800, 600, false, false, false, false, false, false, &init, &solved));
	CU_ASSERT_PTR_NOT_NULL(strstr(cu_error_msg, "finite"));

	/* Invalid focal length (genuinely non-collinear layout). */
	gcps[3].z = 0.0;
	init.focal_px = -100.0;
	cu_error_msg_reset();
	CU_ASSERT_FALSE(rt_solve_camera(gcps, 4, 800, 600, false, false, false, true, false, false, &init, &solved));
	CU_ASSERT_PTR_NOT_NULL(strstr(cu_error_msg, "focal"));

	/* Reject NODATA-adjacent underground false intersection. */
	{
		rt_raster dsm = rt_raster_new(3, 1);
		rt_band band;
		rt_camera_pose cam;
		bool hit = true;
		double hx = 0.0, hy = 0.0, hz = 0.0;

		CU_ASSERT_PTR_NOT_NULL_FATAL(dsm);
		rt_raster_set_offsets(dsm, 0.0, 1.0);
		rt_raster_set_scale(dsm, 1.0, -1.0);
		band = cu_add_band(dsm, PT_32BF, 1, -9999.0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(band);
		rt_band_set_pixel(band, 0, 0, -9999.0, NULL);
		rt_band_set_pixel(band, 1, 0, 10.0, NULL);
		rt_band_set_pixel(band, 2, 0, 10.0, NULL);
		memset(&cam, 0, sizeof(cam));
		cam.cam_x = 1.25;
		cam.cam_y = 0.5;
		cam.cam_z = 10.125;
		cam.yaw_deg = 90.0;
		cam.pitch_deg = -45.0;
		cam.focal_px = 100.0;
		CU_ASSERT_TRUE(rt_camera_ray(dsm, 0, &cam, 0.5, 0.5, 1, 1, &hit, &hx, &hy, &hz));
		CU_ASSERT_FALSE(hit);
		/* Also reject with a distant high cell inflating global DSM tolerance. */
		rt_band_set_pixel(band, 2, 0, 5010.0, NULL);
		cam.cam_z = 10.24;
		CU_ASSERT_TRUE(rt_camera_ray(dsm, 0, &cam, 0.5, 0.5, 1, 1, &hit, &hx, &hy, &hz));
		CU_ASSERT_FALSE(hit);

		/* Oblique downward ray starting strictly underground on flat terrain
		 * (9.9999999995 vs 10.0) must miss rather than snapping to s_hit = 0. */
		rt_band_set_pixel(band, 2, 0, 10.0, NULL);
		cam.cam_x = 1.5;
		cam.cam_y = 0.5;
		cam.cam_z = 9.9999999995;
		CU_ASSERT_TRUE(rt_camera_ray(dsm, 0, &cam, 0.5, 0.5, 1, 1, &hit, &hx, &hy, &hz));
		CU_ASSERT_FALSE(hit);

		rt_raster_destroy_with_bands(dsm);
	}
}

static void
test_camera_ray_regressions(void)
{
	/* 1. Downward nadir ray from strictly below surface must miss even when
	 *    a distant cell inflates global DSM elevation range. */
	{
		rt_raster dsm = rt_raster_new(3, 1);
		rt_band band;
		rt_camera_pose cam;
		bool hit = true;
		double hx = 0.0, hy = 0.0, hz = 0.0;

		CU_ASSERT_PTR_NOT_NULL_FATAL(dsm);
		rt_raster_set_offsets(dsm, 0.0, 1.0);
		rt_raster_set_scale(dsm, 1.0, -1.0);
		band = cu_add_band(dsm, PT_32BF, 1, -9999.0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(band);
		rt_band_set_pixel(band, 0, 0, 10.0, NULL);
		rt_band_set_pixel(band, 1, 0, 10.0, NULL);
		rt_band_set_pixel(band, 2, 0, 5010.0, NULL);

		memset(&cam, 0, sizeof(cam));
		cam.cam_x = 0.5;
		cam.cam_y = 0.5;
		cam.cam_z = 9.999;
		cam.pitch_deg = -90.0;
		cam.focal_px = 100.0;
		CU_ASSERT_TRUE(rt_camera_ray(dsm, 0, &cam, 0.5, 0.5, 1, 1, &hit, &hx, &hy, &hz));
		CU_ASSERT_FALSE(hit);

		rt_raster_destroy_with_bands(dsm);
	}

	/* 2. NODATA zero-weight neighbor symmetry at middle cell center. */
	{
		rt_raster left_nd = rt_raster_new(3, 1);
		rt_raster right_nd = rt_raster_new(3, 1);
		rt_band bl, br;
		rt_camera_pose cam;
		bool hit_l = false, hit_r = false;
		double hxl = 0.0, hyl = 0.0, hzl = 0.0;
		double hxr = 0.0, hyr = 0.0, hzr = 0.0;

		CU_ASSERT_PTR_NOT_NULL_FATAL(left_nd);
		CU_ASSERT_PTR_NOT_NULL_FATAL(right_nd);
		rt_raster_set_offsets(left_nd, 0.0, 1.0);
		rt_raster_set_scale(left_nd, 1.0, -1.0);
		rt_raster_set_offsets(right_nd, 0.0, 1.0);
		rt_raster_set_scale(right_nd, 1.0, -1.0);
		bl = cu_add_band(left_nd, PT_32BF, 1, -9999.0);
		br = cu_add_band(right_nd, PT_32BF, 1, -9999.0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(bl);
		CU_ASSERT_PTR_NOT_NULL_FATAL(br);

		rt_band_set_pixel(bl, 0, 0, -9999.0, NULL);
		rt_band_set_pixel(bl, 1, 0, 10.0, NULL);
		rt_band_set_pixel(bl, 2, 0, 10.0, NULL);

		rt_band_set_pixel(br, 0, 0, 10.0, NULL);
		rt_band_set_pixel(br, 1, 0, 10.0, NULL);
		rt_band_set_pixel(br, 2, 0, -9999.0, NULL);

		memset(&cam, 0, sizeof(cam));
		cam.cam_x = 1.5;
		cam.cam_y = 0.5;
		cam.cam_z = 50.0;
		cam.pitch_deg = -90.0;
		cam.focal_px = 100.0;

		CU_ASSERT_TRUE(rt_camera_ray(left_nd, 0, &cam, 0.5, 0.5, 1, 1, &hit_l, &hxl, &hyl, &hzl));
		CU_ASSERT_TRUE(rt_camera_ray(right_nd, 0, &cam, 0.5, 0.5, 1, 1, &hit_r, &hxr, &hyr, &hzr));
		CU_ASSERT_TRUE(hit_l);
		CU_ASSERT_TRUE(hit_r);
		CU_ASSERT_DOUBLE_EQUAL(hzl, 10.0, 1e-9);
		CU_ASSERT_DOUBLE_EQUAL(hzr, 10.0, 1e-9);

		rt_raster_destroy_with_bands(left_nd);
		rt_raster_destroy_with_bands(right_nd);
	}

	/* 3. 64BF checkerboard [0, 1e308; 1e308, 0] must not overflow to -Inf. */
	{
		rt_raster dsm = rt_raster_new(2, 2);
		rt_band band;
		rt_camera_pose cam;
		bool hit = false;
		double hx = 0.0, hy = 0.0, hz = 0.0;

		CU_ASSERT_PTR_NOT_NULL_FATAL(dsm);
		rt_raster_set_offsets(dsm, 0.0, 2.0);
		rt_raster_set_scale(dsm, 1.0, -1.0);
		band = cu_add_band(dsm, PT_64BF, 1, -9999.0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(band);
		rt_band_set_pixel(band, 0, 0, 0.0, NULL);
		rt_band_set_pixel(band, 1, 0, 1e308, NULL);
		rt_band_set_pixel(band, 0, 1, 1e308, NULL);
		rt_band_set_pixel(band, 1, 1, 0.0, NULL);

		memset(&cam, 0, sizeof(cam));
		cam.cam_x = 1.0;
		cam.cam_y = 1.0;
		cam.cam_z = 6e307;
		cam.pitch_deg = -90.0;
		cam.focal_px = 100.0;
		CU_ASSERT_TRUE(rt_camera_ray(dsm, 0, &cam, 0.5, 0.5, 1, 1, &hit, &hx, &hy, &hz));
		CU_ASSERT_TRUE(hit);
		CU_ASSERT_TRUE(isfinite(hz));
		CU_ASSERT_DOUBLE_EQUAL(hz, 5e307, 1e300);

		cam.cam_z = 1e307;
		CU_ASSERT_TRUE(rt_camera_ray(dsm, 0, &cam, 0.5, 0.5, 1, 1, &hit, &hx, &hy, &hz));
		CU_ASSERT_FALSE(hit);

		/* Oblique/horizontal ray across quad where expanded mixed term overflows. */
		cam.cam_x = 0.5;
		cam.cam_y = 1.25;
		cam.cam_z = 5e307;
		cam.yaw_deg = 90.0;
		cam.pitch_deg = 0.0;
		CU_ASSERT_TRUE(rt_camera_ray(dsm, 0, &cam, 0.5, 0.5, 1, 1, &hit, &hx, &hy, &hz));
		CU_ASSERT_TRUE(hit);
		CU_ASSERT_TRUE(isfinite(hx) && isfinite(hy) && isfinite(hz));
		CU_ASSERT_DOUBLE_EQUAL(hx, 1.0, 1e-6);
		CU_ASSERT_DOUBLE_EQUAL(hz, 5e307, 1e300);

		/* Finite 64BF checkerboard [0, 1e200; 1e200, 0] diagonal horizontal ray:
		 * qa/qb/qc are finite (5e199, -1e200, 3.75e199) so discriminant must be
		 * normalized before squaring to avoid Inf - Inf. */
		rt_band_set_pixel(band, 0, 0, 0.0, NULL);
		rt_band_set_pixel(band, 1, 0, 1e200, NULL);
		rt_band_set_pixel(band, 0, 1, 1e200, NULL);
		rt_band_set_pixel(band, 1, 1, 0.0, NULL);
		cam.cam_x = 0.5;
		cam.cam_y = 1.5;
		cam.cam_z = 3.75e199;
		cam.yaw_deg = 135.0;
		cam.pitch_deg = 0.0;
		/* First sub-segment ends at cell boundary (1.0, 1.0), so the crossing
		 * at sub-segment fraction 0.5 lies at (0.75, 1.25, 3.75e199). */
		CU_ASSERT_TRUE(rt_camera_ray(dsm, 0, &cam, 0.5, 0.5, 1, 1, &hit, &hx, &hy, &hz));
		CU_ASSERT_TRUE(hit);
		CU_ASSERT_TRUE(isfinite(hx) && isfinite(hy) && isfinite(hz));
		CU_ASSERT_DOUBLE_EQUAL(hx, 0.75, 1e-6);
		CU_ASSERT_DOUBLE_EQUAL(hy, 1.25, 1e-6);
		CU_ASSERT_DOUBLE_EQUAL(hz, 3.75e199, 1e193);

		/* [[0, A], [A, A]] with A=1.28e308: expanded qc adds 9.6e307 + 9.6e307
		 * and overflows before cancellation unless scaled upfront. */
		{
			double big_a = 1.28e308;
			rt_band_set_pixel(band, 0, 0, 0.0, NULL);
			rt_band_set_pixel(band, 1, 0, big_a, NULL);
			rt_band_set_pixel(band, 0, 1, big_a, NULL);
			rt_band_set_pixel(band, 1, 1, big_a, NULL);
			cam.cam_x = 1.25;
			cam.cam_y = 0.75;
			cam.cam_z = 1.24e308;
			cam.yaw_deg = 90.0;
			cam.pitch_deg = 0.0;
			hit = false;
			CU_ASSERT_TRUE(rt_camera_ray(dsm, 0, &cam, 0.5, 0.5, 1, 1, &hit, &hx, &hy, &hz));
			CU_ASSERT_TRUE(hit);
			CU_ASSERT_TRUE(isfinite(hx) && isfinite(hy) && isfinite(hz));
			CU_ASSERT_DOUBLE_EQUAL(hx, 1.375, 1e-6);
			CU_ASSERT_DOUBLE_EQUAL(hy, 0.75, 1e-6);
			CU_ASSERT_DOUBLE_EQUAL(hz, 1.24e308, 1e301);
		}

		rt_raster_destroy_with_bands(dsm);
	}

	/* 3b. Oblique NODATA zero-weight reflection symmetry on 3x3 raster. */
	{
		rt_raster left_nd = rt_raster_new(3, 3);
		rt_raster right_nd = rt_raster_new(3, 3);
		rt_band bl, br;
		rt_camera_pose cam;
		bool hit_l = false, hit_r = false;
		double hxl = 0.0, hyl = 0.0, hzl = 0.0;
		double hxr = 0.0, hyr = 0.0, hzr = 0.0;
		uint16_t row;

		CU_ASSERT_PTR_NOT_NULL_FATAL(left_nd);
		CU_ASSERT_PTR_NOT_NULL_FATAL(right_nd);
		rt_raster_set_offsets(left_nd, 0.0, 3.0);
		rt_raster_set_scale(left_nd, 1.0, -1.0);
		rt_raster_set_offsets(right_nd, 0.0, 3.0);
		rt_raster_set_scale(right_nd, 1.0, -1.0);
		bl = cu_add_band(left_nd, PT_32BF, 1, -9999.0);
		br = cu_add_band(right_nd, PT_32BF, 1, -9999.0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(bl);
		CU_ASSERT_PTR_NOT_NULL_FATAL(br);
		for (row = 0; row < 3; row++)
		{
			rt_band_set_pixel(bl, 0, row, -9999.0, NULL);
			rt_band_set_pixel(bl, 1, row, 10.0, NULL);
			rt_band_set_pixel(bl, 2, row, 10.0, NULL);

			rt_band_set_pixel(br, 0, row, 10.0, NULL);
			rt_band_set_pixel(br, 1, row, 10.0, NULL);
			rt_band_set_pixel(br, 2, row, -9999.0, NULL);
		}

		memset(&cam, 0, sizeof(cam));
		cam.cam_x = 1.5;
		cam.cam_y = 0.5;
		cam.cam_z = 10.75;
		cam.yaw_deg = 0.0;
		cam.pitch_deg = -45.0;
		cam.focal_px = 100.0;

		CU_ASSERT_TRUE(rt_camera_ray(left_nd, 0, &cam, 0.5, 0.5, 1, 1, &hit_l, &hxl, &hyl, &hzl));
		CU_ASSERT_TRUE(rt_camera_ray(right_nd, 0, &cam, 0.5, 0.5, 1, 1, &hit_r, &hxr, &hyr, &hzr));
		CU_ASSERT_TRUE(hit_l);
		CU_ASSERT_TRUE(hit_r);
		CU_ASSERT_DOUBLE_EQUAL(hxl, 1.5, 1e-6);
		CU_ASSERT_DOUBLE_EQUAL(hyl, 1.25, 1e-6);
		CU_ASSERT_DOUBLE_EQUAL(hzl, 10.0, 1e-6);
		CU_ASSERT_DOUBLE_EQUAL(hxr, 1.5, 1e-6);
		CU_ASSERT_DOUBLE_EQUAL(hyr, 1.25, 1e-6);
		CU_ASSERT_DOUBLE_EQUAL(hzr, 10.0, 1e-6);

		/* Southbound counterpart (yaw 180, sin(pi) remainder must be zeroed). */
		cam.cam_x = 1.5;
		cam.cam_y = 2.5;
		cam.cam_z = 11.25;
		cam.yaw_deg = 180.0;
		cam.pitch_deg = -45.0;
		hit_l = false;
		hit_r = false;
		CU_ASSERT_TRUE(rt_camera_ray(left_nd, 0, &cam, 0.5, 0.5, 1, 1, &hit_l, &hxl, &hyl, &hzl));
		CU_ASSERT_TRUE(rt_camera_ray(right_nd, 0, &cam, 0.5, 0.5, 1, 1, &hit_r, &hxr, &hyr, &hzr));
		CU_ASSERT_TRUE(hit_l);
		CU_ASSERT_TRUE(hit_r);
		CU_ASSERT_DOUBLE_EQUAL(hxl, 1.5, 1e-6);
		CU_ASSERT_DOUBLE_EQUAL(hyl, 1.25, 1e-6);
		CU_ASSERT_DOUBLE_EQUAL(hzl, 10.0, 1e-6);
		CU_ASSERT_DOUBLE_EQUAL(hxr, 1.5, 1e-6);
		CU_ASSERT_DOUBLE_EQUAL(hyr, 1.25, 1e-6);
		CU_ASSERT_DOUBLE_EQUAL(hzr, 10.0, 1e-6);

		rt_raster_destroy_with_bands(left_nd);
		rt_raster_destroy_with_bands(right_nd);
	}

	/* 3c. Coarse pixel scales (1e15, -1e15) must NOT misclassify a -45 deg
	 *     oblique ray as vertical. */
	{
		rt_raster dsm = rt_raster_new(4, 4);
		rt_band band;
		rt_camera_pose cam;
		bool hit = false;
		double hx = 0.0, hy = 0.0, hz = 0.0;
		uint16_t rx, ry;

		CU_ASSERT_PTR_NOT_NULL_FATAL(dsm);
		rt_raster_set_offsets(dsm, 0.0, 4e15);
		rt_raster_set_scale(dsm, 1e15, -1e15);
		band = cu_add_band(dsm, PT_32BF, 1, -9999.0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(band);
		for (ry = 0; ry < 4; ry++)
			for (rx = 0; rx < 4; rx++)
				rt_band_set_pixel(band, rx, ry, 10.0, NULL);

		memset(&cam, 0, sizeof(cam));
		cam.cam_x = 1.5e15;
		cam.cam_y = 2.5e15;
		cam.cam_z = 20.0;
		cam.yaw_deg = 0.0;
		cam.pitch_deg = -45.0;
		cam.focal_px = 100.0;
		CU_ASSERT_TRUE(rt_camera_ray(dsm, 0, &cam, 0.5, 0.5, 1, 1, &hit, &hx, &hy, &hz));
		CU_ASSERT_TRUE(hit);
		CU_ASSERT_DOUBLE_EQUAL(hx, 1.5e15, 1e9);
		CU_ASSERT_DOUBLE_EQUAL(hy, 2.5e15 + 10.0, 1e-3);
		CU_ASSERT_DOUBLE_EQUAL(hz, 10.0, 1e-6);

		rt_raster_destroy_with_bands(dsm);
	}

	/* 4. Vertical ray on raster whose full double buffer exceeds MaxAllocSize
	 *    (16384 x 8192 * 8 = 1 GiB) must succeed without full-band alloc. */
	{
		rt_raster big = rt_raster_new(16384, 8192);
		rt_band band;
		rt_camera_pose cam;
		bool hit = false;
		double hx = 0.0, hy = 0.0, hz = 0.0;

		CU_ASSERT_PTR_NOT_NULL_FATAL(big);
		rt_raster_set_offsets(big, 0.0, 8192.0);
		rt_raster_set_scale(big, 1.0, -1.0);
		band = cu_add_band(big, PT_8BUI, 1, 0.0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(band);
		rt_band_set_pixel(band, 100, 100, 42.0, NULL);

		memset(&cam, 0, sizeof(cam));
		cam.cam_x = 100.5;
		cam.cam_y = 8091.5;
		cam.cam_z = 500.0;
		cam.pitch_deg = -90.0;
		cam.focal_px = 800.0;
		CU_ASSERT_TRUE(rt_camera_ray(big, 0, &cam, 0.5, 0.5, 1, 1, &hit, &hx, &hy, &hz));
		CU_ASSERT_TRUE(hit);
		CU_ASSERT_DOUBLE_EQUAL(hz, 42.0, 1e-9);

		/* Fine pixel size (1/32): cos(-pi/2) remainder * 32 > 1e-15 in pixel
		 * coords, so verticality must be detected in world coords to stay on
		 * the direct 2x2 fast path without tripping MaxAllocSize. */
		rt_raster_set_offsets(big, 0.0, 256.0);
		rt_raster_set_scale(big, 1.0 / 32.0, -1.0 / 32.0);
		cam.cam_x = 100.5 / 32.0;
		cam.cam_y = 256.0 - 100.5 / 32.0;
		cam.cam_z = 500.0;
		cam.pitch_deg = -90.0;
		hit = false;
		CU_ASSERT_TRUE(rt_camera_ray(big, 0, &cam, 0.5, 0.5, 1, 1, &hit, &hx, &hy, &hz));
		CU_ASSERT_TRUE(hit);
		CU_ASSERT_DOUBLE_EQUAL(hz, 42.0, 1e-9);

		/* Oblique ray on 16384 x 8192 raster must succeed in O(1) memory
		 * without full-band allocation or tripping MaxAllocSize. */
		cam.pitch_deg = -45.0;
		cam.yaw_deg = 90.0;
		hit = false;
		cu_error_msg_reset();
		cu_cam_install_counting_alloc();
		CU_ASSERT_TRUE(rt_camera_ray(big, 0, &cam, 0.5, 0.5, 1, 1, &hit, &hx, &hy, &hz));
		cu_install_raster_handlers();
		CU_ASSERT_EQUAL(cu_cam_alloc_count, 0);
		CU_ASSERT_EQUAL(cu_cam_realloc_count, 0);
		CU_ASSERT_FALSE(hit);

		rt_raster_destroy_with_bands(big);
	}
}

static void
test_solve_camera_identifiability_and_convergence(void)
{
	/* 1. Fronto-parallel coplanar points with solve_focal=true are
	 *    unidentifiable (depth/focal scale ambiguity) and must be rejected. */
	{
		rt_camera_gcp gcps[4];
		rt_camera_pose init, solved;
		static const double xz[4][2] = {
			{-1.0, -1.0}, {1.0, -1.0}, {1.0, 1.0}, {-1.0, 1.0}
		};
		int i;

		for (i = 0; i < 4; i++)
		{
			gcps[i].x = xz[i][0];
			gcps[i].y = 0.0;
			gcps[i].z = xz[i][1];
			gcps[i].u = 500.0 + 100.0 * xz[i][0];
			gcps[i].v = 500.0 - 100.0 * xz[i][1];
		}

		memset(&init, 0, sizeof(init));
		memset(&solved, 0, sizeof(solved));
		init.cam_x = 0.0;
		init.cam_y = -10.0;
		init.cam_z = 0.0;
		init.yaw_deg = 0.0;
		init.pitch_deg = 0.0;
		init.focal_px = 1000.0;
		cu_error_msg_reset();
		CU_ASSERT_FALSE(
		    rt_solve_camera(gcps, 4, 1000, 1000, true, true, true, true, true, false, &init, &solved));
		CU_ASSERT_PTR_NOT_NULL(strstr(cu_error_msg, "degenerate"));

		init.cam_y = -20.0;
		init.focal_px = 2000.0;
		cu_error_msg_reset();
		CU_ASSERT_FALSE(
		    rt_solve_camera(gcps, 4, 1000, 1000, true, true, true, true, true, false, &init, &solved));
		CU_ASSERT_PTR_NOT_NULL(strstr(cu_error_msg, "degenerate"));
	}

	/* 2. Initial focal length and k1 bounds must be enforced upfront. */
	{
		rt_camera_gcp gcps[4];
		rt_camera_pose init, solved;

		gcps[0].x = 0.0;   gcps[0].y = 0.0;   gcps[0].z = 0.0; gcps[0].u = 100.0; gcps[0].v = 100.0;
		gcps[1].x = 100.0; gcps[1].y = 0.0;   gcps[1].z = 0.0; gcps[1].u = 500.0; gcps[1].v = 100.0;
		gcps[2].x = 100.0; gcps[2].y = 100.0; gcps[2].z = 0.0; gcps[2].u = 500.0; gcps[2].v = 400.0;
		gcps[3].x = 0.0;   gcps[3].y = 100.0; gcps[3].z = 0.0; gcps[3].u = 100.0; gcps[3].v = 400.0;

		memset(&init, 0, sizeof(init));
		memset(&solved, 0, sizeof(solved));
		init.focal_px = 0.5;
		cu_error_msg_reset();
		CU_ASSERT_FALSE(
		    rt_solve_camera(gcps, 4, 800, 600, false, false, false, true, false, false, &init, &solved));
		CU_ASSERT_PTR_NOT_NULL(strstr(cu_error_msg, "focal"));

		init.focal_px = 1e9;
		cu_error_msg_reset();
		CU_ASSERT_FALSE(
		    rt_solve_camera(gcps, 4, 800, 600, false, false, false, true, false, false, &init, &solved));
		CU_ASSERT_PTR_NOT_NULL(strstr(cu_error_msg, "focal"));

		init.focal_px = 800.0;
		init.k1 = 1.5;
		cu_error_msg_reset();
		CU_ASSERT_FALSE(
		    rt_solve_camera(gcps, 4, 800, 600, false, false, false, true, false, true, &init, &solved));
		CU_ASSERT_PTR_NOT_NULL(strstr(cu_error_msg, "k1"));
	}

	/* 3. Unsatisfiable/contradictory GCPs that fail to converge must not be
	 *    reported as solved. */
	{
		rt_camera_gcp gcps[6];
		rt_camera_pose init, solved;

		gcps[0].x = 0.0;   gcps[0].y = 0.0;   gcps[0].z = 0.0;  gcps[0].u = 100.0; gcps[0].v = 100.0;
		gcps[1].x = 10.0;  gcps[1].y = 0.0;   gcps[1].z = 0.0;  gcps[1].u = 900.0; gcps[1].v = 900.0;
		gcps[2].x = 0.0;   gcps[2].y = 10.0;  gcps[2].z = 0.0;  gcps[2].u = 900.0; gcps[2].v = 100.0;
		gcps[3].x = 10.0;  gcps[3].y = 10.0;  gcps[3].z = 0.0;  gcps[3].u = 100.0; gcps[3].v = 900.0;
		gcps[4].x = 5.0;   gcps[4].y = 5.0;   gcps[4].z = 50.0; gcps[4].u = 10.0;  gcps[4].v = 10.0;
		gcps[5].x = 5.0;   gcps[5].y = 5.0;   gcps[5].z = -50.0; gcps[5].u = 990.0; gcps[5].v = 990.0;

		memset(&init, 0, sizeof(init));
		memset(&solved, 0, sizeof(solved));
		init.focal_px = 500.0;
		init.k1 = 0.999;
		cu_error_msg_reset();
		CU_ASSERT_FALSE(
		    rt_solve_camera(gcps, 6, 1000, 1000, false, false, false, true, false, true, &init, &solved));
	}

	/* 4. Nadir fallback gimbal-lock regression: Euler gradient vanishes at
	 *    (0, 0, 1) pitch=-90 despite SO(3) rotation gradient -80000; solver
	 *    must not falsely converge at 200 px RMS. */
	{
		rt_camera_gcp gcps[4];
		rt_camera_pose init, solved;
		bool ok;

		gcps[0].x = 1.0;  gcps[0].y = 1.0;  gcps[0].z = 0.0; gcps[0].u = 600.0; gcps[0].v = 600.0;
		gcps[1].x = 1.0;  gcps[1].y = -1.0; gcps[1].z = 0.0; gcps[1].u = 600.0; gcps[1].v = 400.0;
		gcps[2].x = -1.0; gcps[2].y = 1.0;  gcps[2].z = 0.0; gcps[2].u = 400.0; gcps[2].v = 200.0;
		gcps[3].x = -1.0; gcps[3].y = -1.0; gcps[3].z = 0.0; gcps[3].u = 400.0; gcps[3].v = 800.0;

		memset(&init, 0, sizeof(init));
		memset(&solved, 0, sizeof(solved));
		init.focal_px = 100.0;
		cu_error_msg_reset();
		ok = rt_solve_camera(gcps, 4, 1000, 1000, false, false, false, true, false, false, &init, &solved);
		CU_ASSERT_FALSE(ok);
		CU_ASSERT_PTR_NOT_NULL(strstr(cu_error_msg, "converge"));
	}

	/* 5. Near-nadir pitch (-89.9999995 deg) must preserve tilt across
	 *    basis-to-angle conversion instead of rounding to exactly -90 deg. */
	{
		rt_camera_pose true_cam, init, solved;
		rt_camera_gcp gcps[6];
		static const double pts[6][2] = {
			{-80.0, -60.0}, {80.0, -60.0}, {80.0, 60.0},
			{-80.0, 60.0}, {0.0, -20.0}, {20.0, 30.0}
		};
		int i;

		memset(&true_cam, 0, sizeof(true_cam));
		true_cam.cam_x = 12.0;
		true_cam.cam_y = -8.0;
		true_cam.cam_z = 260.0;
		true_cam.yaw_deg = 25.0;
		true_cam.pitch_deg = -89.9999995;
		true_cam.roll_deg = 0.0;
		true_cam.focal_px = 700.0;
		true_cam.k1 = 0.0;
		for (i = 0; i < 6; i++)
		{
			gcps[i].x = pts[i][0];
			gcps[i].y = pts[i][1];
			gcps[i].z = 0.0;
			cu_cam_project(&true_cam, 1000, 800, gcps[i].x, gcps[i].y, gcps[i].z, &gcps[i].u, &gcps[i].v);
		}
		init = true_cam;
		memset(&solved, 0, sizeof(solved));
		CU_ASSERT_TRUE(rt_solve_camera(gcps, 6, 1000, 800, true, true, true, true, false, false, &init, &solved));
		CU_ASSERT_TRUE(solved.rms_px < 1e-6);
		CU_ASSERT_TRUE(solved.pitch_deg > -90.0);
		CU_ASSERT_DOUBLE_EQUAL(solved.pitch_deg, -89.9999995, 1e-7);
	}

	/* 6. O(1)-memory check: oblique and vertical rt_camera_ray perform zero
	 *    heap allocations via rtalloc/rtrealloc. */
	{
		rt_raster dsm = cu_make_hill_dsm(64, 64, 0.0, 640.0, 10.0, -10.0);
		rt_camera_pose cam;
		bool hit = false;
		double hx = 0.0, hy = 0.0, hz = 0.0;

		memset(&cam, 0, sizeof(cam));
		cam.cam_x = 120.0;
		cam.cam_y = 120.0;
		cam.cam_z = 480.0;
		cam.yaw_deg = 42.0;
		cam.pitch_deg = -48.0;
		cam.focal_px = 900.0;

		cu_cam_install_counting_alloc();
		CU_ASSERT_TRUE(rt_camera_ray(dsm, 0, &cam, 640.0, 480.0, 1280, 960, &hit, &hx, &hy, &hz));
		cu_install_raster_handlers();
		CU_ASSERT_TRUE(hit);
		CU_ASSERT_EQUAL(cu_cam_alloc_count, 0);
		CU_ASSERT_EQUAL(cu_cam_realloc_count, 0);

		cu_free_raster(dsm);
	}

	/* 7. Folded Brown distortion (k1 = -0.5, f = 300, r = 1) must be rejected
	 *    cleanly instead of reporting near-zero RMS for a non-invertible lens. */
	{
		rt_camera_pose true_cam, init, solved;
		rt_camera_gcp gcps[6];
		static const double xy[6][2] = {
			{-1.0, 0.0}, {1.0, 0.0}, {0.0, -1.0},
			{0.0, 1.0}, {-0.5, -0.5}, {0.5, 0.5}
		};
		int i;

		memset(&true_cam, 0, sizeof(true_cam));
		true_cam.cam_x = 0.0;
		true_cam.cam_y = 0.0;
		true_cam.cam_z = 1.0;
		true_cam.yaw_deg = 0.0;
		true_cam.pitch_deg = -90.0;
		true_cam.focal_px = 300.0;
		true_cam.k1 = -0.5;
		for (i = 0; i < 6; i++)
		{
			gcps[i].x = xy[i][0];
			gcps[i].y = xy[i][1];
			gcps[i].z = 0.0;
			cu_cam_project(&true_cam, 1000, 1000, gcps[i].x, gcps[i].y, gcps[i].z, &gcps[i].u, &gcps[i].v);
		}
		init = true_cam;
		memset(&solved, 0, sizeof(solved));
		cu_error_msg_reset();
		CU_ASSERT_FALSE(
		    rt_solve_camera(gcps, 6, 1000, 1000, true, true, true, true, false, false, &init, &solved));
	}

	/* 8. Nadir-over-flat-ground focal/altitude degeneracy rejected cleanly
	 *    when solve_focal = true. */
	{
		rt_camera_pose true_cam, init, solved;
		rt_camera_gcp gcps[4];
		static const double xy[4][2] = {
			{-50.0, -50.0}, {50.0, -50.0}, {50.0, 50.0}, {-50.0, 50.0}
		};
		int i;

		memset(&true_cam, 0, sizeof(true_cam));
		true_cam.cam_x = 0.0;
		true_cam.cam_y = 0.0;
		true_cam.cam_z = 200.0;
		true_cam.pitch_deg = -90.0;
		true_cam.focal_px = 800.0;
		for (i = 0; i < 4; i++)
		{
			gcps[i].x = xy[i][0];
			gcps[i].y = xy[i][1];
			gcps[i].z = 50.0;
			cu_cam_project(&true_cam, 1000, 1000, gcps[i].x, gcps[i].y, gcps[i].z, &gcps[i].u, &gcps[i].v);
		}
		init = true_cam;
		memset(&solved, 0, sizeof(solved));
		cu_error_msg_reset();
		CU_ASSERT_FALSE(
		    rt_solve_camera(gcps, 4, 1000, 1000, true, true, true, true, true, false, &init, &solved));
		CU_ASSERT_PTR_NOT_NULL(strstr(cu_error_msg, "degenerate"));
	}

	/* 9. Interrupt propagates immediately out of candidate loops without retrying. */
	{
		rt_camera_pose init, solved;
		rt_camera_gcp gcps[6];
		static const double xy[6][2] = {
			{-80.0, -60.0}, {80.0, -60.0}, {80.0, 60.0},
			{-80.0, 60.0}, {0.0, -20.0}, {20.0, 30.0}
		};
		int i;

		for (i = 0; i < 6; i++)
		{
			gcps[i].x = xy[i][0];
			gcps[i].y = xy[i][1];
			gcps[i].z = (i & 1) ? 10.0 : 0.0;
			gcps[i].u = 500.0 + 3.0 * xy[i][0];
			gcps[i].v = 400.0 - 3.0 * xy[i][1];
		}
		memset(&init, 0, sizeof(init));
		memset(&solved, 0, sizeof(solved));
		cu_error_msg_reset();
		lwgeom_request_interrupt();
		CU_ASSERT_FALSE(
		    rt_solve_camera(gcps, 6, 1000, 800, false, false, false, false, true, false, &init, &solved));
		CU_ASSERT_PTR_NOT_NULL(strstr(cu_error_msg, "interrupted"));
	}
}

void camera_suite_setup(void);
void
camera_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("camera", NULL, NULL);
	PG_ADD_TEST(suite, test_camera_ray_nadir_and_misses);
	PG_ADD_TEST(suite, test_camera_ray_oblique_distortion_and_utm);
	PG_ADD_TEST(suite, test_solve_camera_coplanar_and_noise);
	PG_ADD_TEST(suite, test_solve_camera_errors);
	PG_ADD_TEST(suite, test_camera_ray_regressions);
	PG_ADD_TEST(suite, test_solve_camera_identifiability_and_convergence);
}

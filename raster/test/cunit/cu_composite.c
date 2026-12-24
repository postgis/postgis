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
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <sys/mman.h>
#include <unistd.h>
#endif

#include "CUnit/Basic.h"
#include "cu_tester.h"

static rt_raster
cu_make_raster(uint16_t w, uint16_t h, double ipx, double ipy, int32_t srid)
{
	rt_raster rast = rt_raster_new(w, h);
	CU_ASSERT_PTR_NOT_NULL_FATAL(rast);
	rt_raster_set_offsets(rast, ipx, ipy);
	rt_raster_set_scale(rast, 1.0, -1.0);
	rt_raster_set_srid(rast, srid);
	return rast;
}

static void
cu_fill_band(rt_band band, double val)
{
	uint16_t w = rt_band_get_width(band);
	uint16_t h = rt_band_get_height(band);
	for (uint16_t y = 0; y < h; y++)
		for (uint16_t x = 0; x < w; x++)
			CU_ASSERT_TRUE(rt_band_set_pixel(band, x, y, val, NULL));
}

static void
test_blend_mode_parsing(void)
{
	rt_blend_mode mode = RT_BLEND_ADD;

	CU_ASSERT_TRUE(rt_blend_mode_from_string("over", &mode));
	CU_ASSERT_EQUAL(mode, RT_BLEND_OVER);
	CU_ASSERT_TRUE(rt_blend_mode_from_string("OVER", &mode));
	CU_ASSERT_EQUAL(mode, RT_BLEND_OVER);
	CU_ASSERT_TRUE(rt_blend_mode_from_string("MuLtIpLy", &mode));
	CU_ASSERT_EQUAL(mode, RT_BLEND_MULTIPLY);
	CU_ASSERT_TRUE(rt_blend_mode_from_string("screen", &mode));
	CU_ASSERT_EQUAL(mode, RT_BLEND_SCREEN);
	CU_ASSERT_TRUE(rt_blend_mode_from_string("Overlay", &mode));
	CU_ASSERT_EQUAL(mode, RT_BLEND_OVERLAY);
	CU_ASSERT_TRUE(rt_blend_mode_from_string("soft_light", &mode));
	CU_ASSERT_EQUAL(mode, RT_BLEND_SOFT_LIGHT);
	CU_ASSERT_TRUE(rt_blend_mode_from_string("SOFT_LIGHT", &mode));
	CU_ASSERT_EQUAL(mode, RT_BLEND_SOFT_LIGHT);
	CU_ASSERT_TRUE(rt_blend_mode_from_string("add", &mode));
	CU_ASSERT_EQUAL(mode, RT_BLEND_ADD);

	CU_ASSERT_FALSE(rt_blend_mode_from_string(NULL, &mode));
	CU_ASSERT_FALSE(rt_blend_mode_from_string("over", NULL));
	CU_ASSERT_FALSE(rt_blend_mode_from_string("", &mode));
	CU_ASSERT_FALSE(rt_blend_mode_from_string("soft-light", &mode));
	CU_ASSERT_FALSE(rt_blend_mode_from_string("over ", &mode));
	CU_ASSERT_FALSE(rt_blend_mode_from_string("darken", &mode));
}

static void
test_composite_validation_and_empty(void)
{
	rt_raster dst = cu_make_raster(3, 3, 0.0, 0.0, 4326);
	rt_raster src = cu_make_raster(3, 3, 0.0, 0.0, 4326);
	rt_raster empty_dim = cu_make_raster(0, 0, 0.0, 0.0, 4326);
	rt_raster empty_band = cu_make_raster(3, 3, 0.0, 0.0, 4326);
	rt_raster mis_srid = cu_make_raster(3, 3, 0.0, 0.0, 3857);
	rt_raster mis_grid = cu_make_raster(3, 3, 0.5, 0.0, 4326);
	rt_raster disjoint = cu_make_raster(2, 2, 10.0, -10.0, 4326);
	double v = 0.0;

	cu_add_band(dst, PT_8BUI, 1, 0.0);
	cu_add_band(dst, PT_8BUI, 1, 0.0);
	cu_add_band(dst, PT_8BUI, 1, 0.0);
	cu_fill_band(rt_raster_get_band(dst, 0), 40.0);

	cu_add_band(src, PT_8BUI, 1, 0.0);
	cu_add_band(src, PT_8BUI, 1, 0.0);
	cu_fill_band(rt_raster_get_band(src, 0), 90.0);

	cu_add_band(mis_srid, PT_8BUI, 1, 0.0);
	cu_add_band(mis_grid, PT_8BUI, 1, 0.0);
	cu_add_band(disjoint, PT_8BUI, 1, 0.0);
	cu_fill_band(rt_raster_get_band(disjoint, 0), 200.0);

	/* Invalid arguments */
	cu_error_msg_reset();
	CU_ASSERT_FALSE(rt_raster_composite(NULL, src, RT_BLEND_OVER, 1.0, 0.0));
	CU_ASSERT_FALSE(rt_raster_composite(dst, NULL, RT_BLEND_OVER, 1.0, 0.0));
	CU_ASSERT_FALSE(rt_raster_composite(dst, src, (rt_blend_mode)99, 1.0, 0.0));
	CU_ASSERT_FALSE(rt_raster_composite(dst, src, RT_BLEND_OVER, -0.1, 0.0));
	CU_ASSERT_FALSE(rt_raster_composite(dst, src, RT_BLEND_OVER, 1.1, 0.0));
	CU_ASSERT_FALSE(rt_raster_composite(dst, src, RT_BLEND_OVER, NAN, 0.0));
	CU_ASSERT_FALSE(rt_raster_composite(dst, src, RT_BLEND_OVER, 1.0, -1.0));
	CU_ASSERT_FALSE(rt_raster_composite(dst, src, RT_BLEND_OVER, 1.0, INFINITY));

	/* Incompatible band count: 2 onto 3 */
	CU_ASSERT_FALSE(rt_raster_composite(dst, src, RT_BLEND_OVER, 1.0, 0.0));

	/* SRID and alignment mismatches */
	CU_ASSERT_FALSE(rt_raster_composite(dst, mis_srid, RT_BLEND_OVER, 1.0, 0.0));
	CU_ASSERT_FALSE(rt_raster_composite(dst, mis_grid, RT_BLEND_OVER, 1.0, 0.0));

	/* Empty / 0-band rasters are clean no-ops */
	CU_ASSERT_TRUE(rt_raster_composite(dst, empty_dim, RT_BLEND_OVER, 1.0, 0.0));
	CU_ASSERT_TRUE(rt_raster_composite(empty_dim, dst, RT_BLEND_OVER, 1.0, 0.0));
	CU_ASSERT_TRUE(rt_raster_composite(dst, empty_band, RT_BLEND_OVER, 1.0, 0.0));
	CU_ASSERT_TRUE(rt_raster_composite(empty_band, dst, RT_BLEND_OVER, 1.0, 0.0));

	/* Disjoint aligned raster is a clean no-op */
	CU_ASSERT_TRUE(rt_raster_composite(dst, disjoint, RT_BLEND_OVER, 1.0, 0.0));
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(dst, 0), 0, 0, &v, NULL));
	CU_ASSERT_DOUBLE_EQUAL(v, 40.0, 1e-9);

	cu_free_raster(dst);
	cu_free_raster(src);
	cu_free_raster(empty_dim);
	cu_free_raster(empty_band);
	cu_free_raster(mis_srid);
	cu_free_raster(mis_grid);
	cu_free_raster(disjoint);
}

static void
test_composite_blend_modes(void)
{
	const double d8 = 100.0;
	const double s8 = 200.0;
	const double op = 0.5;
	const double dn = d8 / 255.0;
	const double sn = s8 / 255.0;
	double expected_over = round(d8 * (1.0 - op) + s8 * op);
	double expected_add = round(d8 + s8 * op);
	double expected_mul = round((dn * (1.0 - op) + (dn * sn) * op) * 255.0);
	double expected_scr = round((dn * (1.0 - op) + (dn + sn - dn * sn) * op) * 255.0);
	double f_ovl = (dn < 0.5) ? (2.0 * dn * sn) : (1.0 - 2.0 * (1.0 - dn) * (1.0 - sn));
	double expected_ovl = round((dn * (1.0 - op) + f_ovl * op) * 255.0);
	double d_lum = (dn <= 0.25) ? (((16.0 * dn - 12.0) * dn + 4.0) * dn) : sqrt(dn);
	double f_sl = (sn <= 0.5) ? (dn - (1.0 - 2.0 * sn) * dn * (1.0 - dn)) : (dn + (2.0 * sn - 1.0) * (d_lum - dn));
	double expected_sl = round((dn * (1.0 - op) + f_sl * op) * 255.0);

	rt_blend_mode modes[6] = {
	    RT_BLEND_OVER, RT_BLEND_ADD, RT_BLEND_MULTIPLY, RT_BLEND_SCREEN, RT_BLEND_OVERLAY, RT_BLEND_SOFT_LIGHT};
	double expected[6] = {expected_over, expected_add, expected_mul, expected_scr, expected_ovl, expected_sl};

	for (int i = 0; i < 6; i++)
	{
		rt_raster dst = cu_make_raster(2, 2, 0.0, 0.0, 0);
		rt_raster src = cu_make_raster(2, 2, 0.0, 0.0, 0);
		double v = 0.0;

		cu_add_band(dst, PT_8BUI, 1, 0.0);
		cu_add_band(src, PT_8BUI, 1, 0.0);
		cu_fill_band(rt_raster_get_band(dst, 0), d8);
		cu_fill_band(rt_raster_get_band(src, 0), s8);

		CU_ASSERT_TRUE(rt_raster_composite(dst, src, modes[i], op, 0.0));
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(dst, 0), 1, 1, &v, NULL));
		CU_ASSERT_DOUBLE_EQUAL(v, expected[i], 1e-9);

		cu_free_raster(dst);
		cu_free_raster(src);
	}

	/* Float precision preservation on 64BF */
	{
		rt_raster dst = cu_make_raster(2, 2, 0.0, 0.0, 0);
		rt_raster src = cu_make_raster(2, 2, 0.0, 0.0, 0);
		double v = 0.0;

		cu_add_band(dst, PT_64BF, 1, -9999.0);
		cu_add_band(src, PT_64BF, 1, -9999.0);
		cu_fill_band(rt_raster_get_band(dst, 0), 0.2);
		cu_fill_band(rt_raster_get_band(src, 0), 0.8);

		CU_ASSERT_TRUE(rt_raster_composite(dst, src, RT_BLEND_SOFT_LIGHT, 1.0, 0.0));
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(dst, 0), 0, 0, &v, NULL));
		{
			double dl = ((16.0 * 0.2 - 12.0) * 0.2 + 4.0) * 0.2;
			double exp_val = 0.2 + (2.0 * 0.8 - 1.0) * (dl - 0.2);
			CU_ASSERT_DOUBLE_EQUAL(v, exp_val, 1e-12);
		}

		cu_free_raster(dst);
		cu_free_raster(src);
	}
}

static void
test_composite_band_mapping_and_nodata(void)
{
	/* 1. 4-band RGBA onto 3-band RGB + NODATA reveal + NODATA source skip */
	{
		rt_raster dst = cu_make_raster(3, 3, 0.0, 0.0, 0);
		rt_raster src = cu_make_raster(2, 2, 1.0, -1.0, 0);
		rt_band d0, d1, d2, s0, s1, s2, sa;
		double v = 0.0;
		bool nd = false;

		d0 = cu_add_band(dst, PT_8BUI, 1, 0.0);
		d1 = cu_add_band(dst, PT_8BUI, 1, 0.0);
		d2 = cu_add_band(dst, PT_8BUI, 1, 0.0);
		cu_fill_band(d0, 100.0);
		cu_fill_band(d1, 100.0);
		cu_fill_band(d2, 100.0);
		/* Make (2,2) in dst NODATA across all bands */
		CU_ASSERT_TRUE(rt_band_set_pixel(d0, 2, 2, 0.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(d1, 2, 2, 0.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(d2, 2, 2, 0.0, NULL));

		s0 = cu_add_band(src, PT_8BUI, 1, 0.0);
		s1 = cu_add_band(src, PT_8BUI, 1, 0.0);
		s2 = cu_add_band(src, PT_8BUI, 1, 0.0);
		sa = cu_add_band(src, PT_8BUI, 1, 254.0);
		cu_fill_band(s0, 200.0);
		cu_fill_band(s1, 40.0);
		cu_fill_band(s2, 20.0);
		/* (0,0) in src -> dst (1,1): alpha 255 -> full src */
		CU_ASSERT_TRUE(rt_band_set_pixel(sa, 0, 0, 255.0, NULL));
		/* (1,0) in src -> dst (2,1): alpha 0 -> keep dst */
		CU_ASSERT_TRUE(rt_band_set_pixel(sa, 1, 0, 0.0, NULL));
		/* (0,1) in src -> dst (1,2): alpha NODATA -> keep dst */
		CU_ASSERT_TRUE(rt_band_set_pixel(sa, 0, 1, 254.0, NULL));
		/* (1,1) in src -> dst (2,2) which is NODATA: alpha 128 -> direct write src */
		CU_ASSERT_TRUE(rt_band_set_pixel(sa, 1, 1, 128.0, NULL));

		CU_ASSERT_TRUE(rt_raster_composite(dst, src, RT_BLEND_OVER, 1.0, 0.0));

		CU_ASSERT_TRUE(rt_band_get_pixel(d0, 1, 1, &v, &nd));
		CU_ASSERT_FALSE(nd);
		CU_ASSERT_DOUBLE_EQUAL(v, 200.0, 1e-9);

		CU_ASSERT_TRUE(rt_band_get_pixel(d0, 2, 1, &v, &nd));
		CU_ASSERT_DOUBLE_EQUAL(v, 100.0, 1e-9);

		CU_ASSERT_TRUE(rt_band_get_pixel(d0, 1, 2, &v, &nd));
		CU_ASSERT_DOUBLE_EQUAL(v, 100.0, 1e-9);

		CU_ASSERT_TRUE(rt_band_get_pixel(d0, 2, 2, &v, &nd));
		CU_ASSERT_FALSE(nd);
		CU_ASSERT_DOUBLE_EQUAL(v, 200.0, 1e-9);
		CU_ASSERT_TRUE(rt_band_get_pixel(d1, 2, 2, &v, &nd));
		CU_ASSERT_DOUBLE_EQUAL(v, 40.0, 1e-9);

		cu_free_raster(dst);
		cu_free_raster(src);
	}

	/* 2. 1-band broadcast onto 3-band + whole-band isnodata cleared */
	{
		rt_raster dst = cu_make_raster(2, 2, 0.0, 0.0, 0);
		rt_raster src = cu_make_raster(2, 2, 0.0, 0.0, 0);
		rt_band d0, d1, d2, s0;
		double v = 0.0;
		bool nd = false;

		d0 = cu_add_band(dst, PT_8BUI, 1, 0.0);
		d1 = cu_add_band(dst, PT_8BUI, 1, 0.0);
		d2 = cu_add_band(dst, PT_8BUI, 1, 0.0);
		rt_band_set_isnodata_flag(d0, 1);
		rt_band_set_isnodata_flag(d1, 1);
		rt_band_set_isnodata_flag(d2, 1);

		s0 = cu_add_band(src, PT_8BUI, 1, 0.0);
		CU_ASSERT_TRUE(rt_band_set_pixel(s0, 1, 0, 77.0, NULL));

		CU_ASSERT_TRUE(rt_raster_composite(dst, src, RT_BLEND_OVER, 1.0, 0.0));
		CU_ASSERT_FALSE(rt_band_get_isnodata_flag(d0));
		CU_ASSERT_TRUE(rt_band_get_pixel(d0, 0, 0, &v, &nd));
		CU_ASSERT_TRUE(nd);
		CU_ASSERT_TRUE(rt_band_get_pixel(d0, 1, 0, &v, &nd));
		CU_ASSERT_FALSE(nd);
		CU_ASSERT_DOUBLE_EQUAL(v, 77.0, 1e-9);
		CU_ASSERT_TRUE(rt_band_get_pixel(d2, 1, 0, &v, &nd));
		CU_ASSERT_DOUBLE_EQUAL(v, 77.0, 1e-9);

		cu_free_raster(dst);
		cu_free_raster(src);
	}
}

static void
test_composite_feathering_edt(void)
{
	const double feathers[] = {0.0, 0.25, 0.5, 0.75, 1.0, 2.0, 3.0, 5.0};

	for (size_t f = 0; f < sizeof(feathers) / sizeof(feathers[0]); f++)
	{
		rt_raster dst = cu_make_raster(15, 15, 0.0, 0.0, 0);
		rt_raster src = cu_make_raster(15, 15, 0.0, 0.0, 0);
		rt_band d0 = cu_add_band(dst, PT_64BF, 1, -1.0);
		rt_band s0 = cu_add_band(src, PT_64BF, 1, -1.0);
		double edge_v = 0.0;
		double top_edge_v = 0.0;
		double top_inner_v = 0.0;
		double hole_adj_v = 0.0;
		double hole_diag_v = 0.0;
		double center_v = 0.0;
		double expected_d1 = 100.0;
		double expected_d2 = 100.0;
		double expected_diag = 100.0;

		if (feathers[f] > 0.0)
		{
			double t1 = fmin(1.0, fmax(0.0, (1.0 - 0.5) / feathers[f]));
			double t2 = fmin(1.0, fmax(0.0, (2.0 - 0.5) / feathers[f]));
			double td = fmin(1.0, fmax(0.0, (sqrt(2.0) - 0.5) / feathers[f]));
			expected_d1 = 100.0 * t1 * t1 * (3.0 - 2.0 * t1);
			expected_d2 = 100.0 * t2 * t2 * (3.0 - 2.0 * t2);
			expected_diag = 100.0 * td * td * (3.0 - 2.0 * td);
		}

		cu_fill_band(d0, 0.0);
		cu_fill_band(s0, 100.0);
		/* Interior NODATA hole at (10, 10) */
		CU_ASSERT_TRUE(rt_band_set_pixel(s0, 10, 10, -1.0, NULL));

		CU_ASSERT_TRUE(rt_raster_composite(dst, src, RT_BLEND_OVER, 1.0, feathers[f]));

		/* Edge pixel (0, 7) has horizontal distance 1.0. */
		CU_ASSERT_TRUE(rt_band_get_pixel(d0, 0, 7, &edge_v, NULL));
		CU_ASSERT_DOUBLE_EQUAL(edge_v, expected_d1, 1e-9);
		if (feathers[f] <= 0.5)
		{
			CU_ASSERT_DOUBLE_EQUAL(edge_v, 100.0, 1e-9);
		}
		else
		{
			CU_ASSERT_TRUE(edge_v > 0.0 && edge_v < 100.0);
		}

		/* Top edge pixel (7, 0) has vertical distance 1.0; (7, 1) has distance 2.0. */
		CU_ASSERT_TRUE(rt_band_get_pixel(d0, 7, 0, &top_edge_v, NULL));
		CU_ASSERT_DOUBLE_EQUAL(top_edge_v, expected_d1, 1e-9);
		CU_ASSERT_TRUE(rt_band_get_pixel(d0, 7, 1, &top_inner_v, NULL));
		CU_ASSERT_DOUBLE_EQUAL(top_inner_v, expected_d2, 1e-9);

		/* Neighbor of interior NODATA hole at (9, 10) has distance 1.0; diagonal (9, 9) has sqrt(2). */
		CU_ASSERT_TRUE(rt_band_get_pixel(d0, 9, 10, &hole_adj_v, NULL));
		CU_ASSERT_DOUBLE_EQUAL(hole_adj_v, edge_v, 1e-9);
		CU_ASSERT_TRUE(rt_band_get_pixel(d0, 9, 9, &hole_diag_v, NULL));
		CU_ASSERT_DOUBLE_EQUAL(hole_diag_v, expected_diag, 1e-9);

		/* Deep interior pixel (6, 5) has d >= 6 >= feather + 0.5 -> full 100.0 */
		CU_ASSERT_TRUE(rt_band_get_pixel(d0, 6, 5, &center_v, NULL));
		CU_ASSERT_DOUBLE_EQUAL(center_v, 100.0, 1e-9);

		cu_free_raster(dst);
		cu_free_raster(src);
	}

	/* Non-broadcast 3-band fixture with changing validity masks (catches stale EDT reuse) */
	{
		rt_raster dst = cu_make_raster(5, 5, 0.0, 0.0, 0);
		rt_raster src = cu_make_raster(5, 5, 0.0, 0.0, 0);
		rt_band d0 = cu_add_band(dst, PT_64BF, 1, -1.0);
		rt_band d1 = cu_add_band(dst, PT_64BF, 1, -1.0);
		rt_band d2 = cu_add_band(dst, PT_64BF, 1, -1.0);
		rt_band s0 = cu_add_band(src, PT_64BF, 1, -1.0);
		rt_band s1 = cu_add_band(src, PT_64BF, 1, -1.0);
		rt_band s2 = cu_add_band(src, PT_64BF, 1, -1.0);
		double v0 = 0.0;
		double v1 = 0.0;
		double v2 = 0.0;
		double t1 = (1.0 - 0.5) / 2.0;
		double expected_d1 = 100.0 * t1 * t1 * (3.0 - 2.0 * t1);

		cu_fill_band(d0, 0.0);
		cu_fill_band(d1, 0.0);
		cu_fill_band(d2, 0.0);
		cu_fill_band(s0, 100.0);
		cu_fill_band(s1, 100.0);
		cu_fill_band(s2, 100.0);
		/* Band 1 adds an interior hole at (2, 1); band 2 is valid everywhere again. */
		CU_ASSERT_TRUE(rt_band_set_pixel(s1, 2, 1, -1.0, NULL));

		CU_ASSERT_TRUE(rt_raster_composite(dst, src, RT_BLEND_OVER, 1.0, 2.0));
		CU_ASSERT_TRUE(rt_band_get_pixel(d0, 2, 2, &v0, NULL));
		CU_ASSERT_TRUE(rt_band_get_pixel(d1, 2, 2, &v1, NULL));
		CU_ASSERT_TRUE(rt_band_get_pixel(d2, 2, 2, &v2, NULL));
		CU_ASSERT_DOUBLE_EQUAL(v0, 100.0, 1e-9);
		CU_ASSERT_DOUBLE_EQUAL(v1, expected_d1, 1e-9);
		CU_ASSERT_DOUBLE_EQUAL(v2, 100.0, 1e-9);

		cu_free_raster(dst);
		cu_free_raster(src);
	}
}

static void
test_composite_expand(void)
{
	/* Case 1: src inside dst -> no allocation */
	{
		rt_raster dst = cu_make_raster(4, 4, 0.0, 0.0, 0);
		rt_raster src = cu_make_raster(2, 2, 1.0, -1.0, 0);
		rt_raster out = NULL;

		cu_add_band(dst, PT_8BUI, 1, 0.0);
		cu_add_band(src, PT_8BUI, 1, 0.0);
		CU_ASSERT_TRUE(rt_raster_composite_expand(dst, src, &out));
		CU_ASSERT_PTR_EQUAL(out, dst);

		cu_free_raster(dst);
		cu_free_raster(src);
	}

	/* Case 2: src extends upper-left and lower-right; dst has no nodata */
	{
		rt_raster dst = cu_make_raster(2, 2, 1.0, -1.0, 4326);
		rt_raster src = cu_make_raster(4, 4, 0.0, 0.0, 4326);
		rt_raster out = NULL;
		rt_band ob;
		double v = 0.0;
		bool nd = false;

		cu_fill_band(cu_add_band(dst, PT_8BUI, 0, 0.0), 50.0);
		cu_fill_band(cu_add_band(src, PT_8BUI, 1, 0.0), 150.0);

		CU_ASSERT_TRUE(rt_raster_composite_expand(dst, src, &out));
		CU_ASSERT_PTR_NOT_EQUAL(out, dst);
		CU_ASSERT_EQUAL(rt_raster_get_width(out), 4);
		CU_ASSERT_EQUAL(rt_raster_get_height(out), 4);
		CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_offset(out), 0.0, 1e-9);
		CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_offset(out), 0.0, 1e-9);

		ob = rt_raster_get_band(out, 0);
		CU_ASSERT_TRUE(rt_band_get_pixel(ob, 0, 0, &v, &nd));
		CU_ASSERT_TRUE(nd);
		CU_ASSERT_TRUE(rt_band_get_pixel(ob, 1, 1, &v, &nd));
		CU_ASSERT_FALSE(nd);
		CU_ASSERT_DOUBLE_EQUAL(v, 50.0, 1e-9);

		CU_ASSERT_TRUE(rt_raster_composite(out, src, RT_BLEND_OVER, 0.5, 0.0));
		/* Corner (0,0) was NODATA -> direct src 150; (1,1) was 50 -> 50*0.5 + 150*0.5 = 100 */
		CU_ASSERT_TRUE(rt_band_get_pixel(ob, 0, 0, &v, &nd));
		CU_ASSERT_DOUBLE_EQUAL(v, 150.0, 1e-9);
		CU_ASSERT_TRUE(rt_band_get_pixel(ob, 1, 1, &v, &nd));
		CU_ASSERT_DOUBLE_EQUAL(v, 100.0, 1e-9);

		cu_free_raster(out);
		cu_free_raster(dst);
		cu_free_raster(src);
	}
}

#ifndef _WIN32
static bool
cu_open_shared_pair(uint8_t **m1_out, uint8_t **m2_out)
{
	const char *tmpdir = getenv("TMPDIR");
	char tmpl[512];
	int n;
	int fd;
	uint8_t *m1;
	uint8_t *m2;

	*m1_out = MAP_FAILED;
	*m2_out = MAP_FAILED;

	if (!tmpdir || tmpdir[0] == '\0')
		tmpdir = "/tmp";
	n = snprintf(tmpl, sizeof(tmpl), "%s/postgis_cu_composite_XXXXXX", tmpdir);
	if (n < 0 || (size_t)n >= sizeof(tmpl))
		return false;

	fd = mkstemp(tmpl);
	if (fd < 0)
		return false;
	if (unlink(tmpl) != 0)
	{
		close(fd);
		return false;
	}
	if (ftruncate(fd, 4096) != 0)
	{
		close(fd);
		return false;
	}
	m1 = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	m2 = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	close(fd);
	if (m1 == MAP_FAILED || m2 == MAP_FAILED)
	{
		if (m1 != MAP_FAILED)
			munmap(m1, 4096);
		if (m2 != MAP_FAILED)
			munmap(m2, 4096);
		return false;
	}

	*m1_out = m1;
	*m2_out = m2;
	return true;
}
#endif

static bool
cu_attach_src_and_dst(rt_raster src,
		      rt_raster dst,
		      bool alpha_overlap,
		      uint16_t src_w,
		      uint16_t src_h,
		      uint8_t *sdata,
		      rt_band overlap_band,
		      rt_band d0)
{
	rt_band s0 = NULL;

	if (!src || !dst || !overlap_band || !d0)
	{
		rt_band_destroy(overlap_band);
		rt_band_destroy(d0);
		return false;
	}

	if (alpha_overlap)
	{
		s0 = rt_band_new_inline(src_w, src_h, PT_8BUI, 0, 0.0, sdata);
		if (!s0 || rt_raster_add_band(src, s0, 0) != 0)
		{
			rt_band_destroy(s0);
			rt_band_destroy(overlap_band);
			rt_band_destroy(d0);
			return false;
		}
		if (rt_raster_add_band(src, overlap_band, 1) != 1)
		{
			rt_band_destroy(overlap_band);
			rt_band_destroy(d0);
			return false;
		}
	}
	else if (rt_raster_add_band(src, overlap_band, 0) != 0)
	{
		rt_band_destroy(overlap_band);
		rt_band_destroy(d0);
		return false;
	}

	if (rt_raster_add_band(dst, d0, 0) != 0)
	{
		rt_band_destroy(d0);
		return false;
	}
	return true;
}

static void
cu_check_offline_overlap(double feather, bool alpha_overlap)
{
	const char *path = POSTGIS_TOP_SRC_DIR "/raster/test/regress/loader/testraster.tif";
	uint8_t first_val = alpha_overlap ? 255 : 10;
	uint8_t expected_last = (feather == 0.0) ? first_val : 20;
	uint8_t sdata[90 * 50];
	rt_raster src = cu_make_raster(90, 50, 0.0, 0.0, 0);
	rt_raster dst = cu_make_raster(89, 50, 0.0, 0.0, 0);
	rt_band oband = rt_band_new_offline(90, 50, PT_8BUI, 1, 0.0, 0, path);
	rt_band s0 = NULL;
	rt_band d0 = NULL;
	uint8_t *cached = NULL;
	bool ok = false;

	rt_raster_set_scale(src, 1.0, 1.0);
	rt_raster_set_scale(dst, 1.0, 1.0);
	if (alpha_overlap)
	{
		memset(sdata, 255, sizeof(sdata));
		s0 = rt_band_new_inline(90, 50, PT_8BUI, 0, 0.0, sdata);
		if (oband && s0 && rt_raster_add_band(src, s0, 0) == 0 && rt_raster_add_band(src, oband, 1) == 1)
			ok = true;
		else
		{
			if (rt_raster_get_num_bands(src) == 0)
				rt_band_destroy(s0);
			if (rt_raster_get_num_bands(src) < 2)
				rt_band_destroy(oband);
		}
	}
	else if (oband && rt_raster_add_band(src, oband, 0) == 0)
		ok = true;
	else
		rt_band_destroy(oband);

	if (ok)
		cached = rt_band_get_data(oband);
	if (!ok || !cached)
	{
		cu_free_raster(dst);
		cu_free_raster(src);
		CU_FAIL_FATAL("offline overlap fixture setup failed");
	}

	memset(cached, 0, 90 * 50);
	cached[0] = first_val;
	cached[1] = 0;
	cached[2] = 20;

	d0 = rt_band_new_inline(89, 50, PT_8BUI, 1, 0.0, cached + 1);
	if (!d0 || rt_raster_add_band(dst, d0, 0) != 0)
	{
		rt_band_destroy(d0);
		cu_free_raster(dst);
		cu_free_raster(src);
		CU_FAIL_FATAL("offline destination band setup failed");
	}

	CU_ASSERT_TRUE(rt_raster_composite(dst, src, RT_BLEND_OVER, 1.0, feather));
	if (!alpha_overlap)
		CU_ASSERT_EQUAL(cached[0], 10);
	CU_ASSERT_EQUAL(cached[1], first_val);
	CU_ASSERT_EQUAL(cached[2], expected_last);

	cu_free_raster(dst);
	cu_free_raster(src);
}

#ifndef _WIN32
static void
cu_check_shared_overlap(double feather, bool alpha_overlap)
{
	uint8_t *m1 = MAP_FAILED;
	uint8_t *m2 = MAP_FAILED;
	uint8_t sdata[2] = {255, 255};
	uint8_t first_val = alpha_overlap ? 255 : 10;
	uint8_t expected_last = (feather == 0.0) ? first_val : 20;
	rt_raster src;
	rt_raster dst;
	rt_band oband;
	rt_band d0;

	CU_ASSERT_TRUE_FATAL(cu_open_shared_pair(&m1, &m2));
	m1[0] = first_val;
	m1[1] = 0;
	m1[2] = 20;

	src = rt_raster_new(2, 1);
	dst = rt_raster_new(2, 1);
	if (!src || !dst)
	{
		rt_raster_destroy(dst);
		rt_raster_destroy(src);
		munmap(m1, 4096);
		munmap(m2, 4096);
		CU_FAIL_FATAL("MAP_SHARED raster allocation failed");
	}
	rt_raster_set_offsets(src, 0.0, 0.0);
	rt_raster_set_scale(src, 1.0, -1.0);
	rt_raster_set_srid(src, 0);
	rt_raster_set_offsets(dst, 0.0, 0.0);
	rt_raster_set_scale(dst, 1.0, -1.0);
	rt_raster_set_srid(dst, 0);

	oband = rt_band_new_inline(2, 1, PT_8BUI, 1, 0.0, m1);
	d0 = rt_band_new_inline(2, 1, PT_8BUI, 1, 0.0, m2 + 1);
	if (!cu_attach_src_and_dst(src, dst, alpha_overlap, 2, 1, sdata, oband, d0))
	{
		cu_free_raster(dst);
		cu_free_raster(src);
		munmap(m1, 4096);
		munmap(m2, 4096);
		CU_FAIL_FATAL("MAP_SHARED fixture setup failed");
	}

	CU_ASSERT_TRUE(rt_raster_composite(dst, src, RT_BLEND_OVER, 1.0, feather));
	if (!alpha_overlap)
		CU_ASSERT_EQUAL(m1[0], 10);
	CU_ASSERT_EQUAL(m1[1], first_val);
	CU_ASSERT_EQUAL(m1[2], expected_last);

	cu_free_raster(dst);
	cu_free_raster(src);
	CU_ASSERT_EQUAL(munmap(m1, 4096), 0);
	CU_ASSERT_EQUAL(munmap(m2, 4096), 0);
}
#endif

static void
test_composite_overlapping_storage(void)
{
	const double feathers[] = {0.0, 0.25, 0.5, nextafter(0.5, 1.0), 0.75};

	for (size_t f = 0; f < sizeof(feathers) / sizeof(feathers[0]); f++)
	{
		for (int alpha_mode = 0; alpha_mode <= 1; alpha_mode++)
		{
			bool alpha_overlap = (alpha_mode != 0);
			uint8_t first_val = alpha_overlap ? 255 : 10;
			uint8_t buf[3] = {first_val, 0, 20};
			uint8_t sdata[2] = {255, 255};
			uint8_t expected_last = (feathers[f] == 0.0) ? first_val : 20;
			rt_raster src = cu_make_raster(2, 1, 0.0, 0.0, 0);
			rt_raster dst = cu_make_raster(2, 1, 0.0, 0.0, 0);
			rt_band oband = rt_band_new_inline(2, 1, PT_8BUI, 1, 0.0, buf);
			rt_band d0 = rt_band_new_inline(2, 1, PT_8BUI, 1, 0.0, buf + 1);

			if (!cu_attach_src_and_dst(src, dst, alpha_overlap, 2, 1, sdata, oband, d0))
			{
				cu_free_raster(dst);
				cu_free_raster(src);
				CU_FAIL_FATAL("inline overlap fixture setup failed");
			}

			CU_ASSERT_TRUE(rt_raster_composite(dst, src, RT_BLEND_OVER, 1.0, feathers[f]));
			if (!alpha_overlap)
				CU_ASSERT_EQUAL(buf[0], 10);
			CU_ASSERT_EQUAL(buf[1], first_val);
			CU_ASSERT_EQUAL(buf[2], expected_last);

			cu_free_raster(dst);
			cu_free_raster(src);

			cu_check_offline_overlap(feathers[f], alpha_overlap);
#ifndef _WIN32
			cu_check_shared_overlap(feathers[f], alpha_overlap);
#endif
		}
	}

	/* Single-source broadcast reuse with overlapping storage on dst band 0 */
	for (size_t f = 0; f < sizeof(feathers) / sizeof(feathers[0]); f++)
	{
		uint8_t buf[3] = {10, 0, 20};
		uint8_t d1buf[2] = {42, 42};
		uint8_t expected_last = (feathers[f] == 0.0) ? 10 : 20;
		uint8_t expected_d1_1 = (feathers[f] == 0.0) ? 10 : 42;
		double w0 = 1.0;
		uint8_t expected_d1_0;
		rt_raster src = cu_make_raster(2, 1, 0.0, 0.0, 0);
		rt_raster dst = cu_make_raster(2, 1, 0.0, 0.0, 0);
		rt_band s0 = rt_band_new_inline(2, 1, PT_8BUI, 1, 0.0, buf);
		rt_band d0 = rt_band_new_inline(2, 1, PT_8BUI, 1, 0.0, buf + 1);
		rt_band d1 = rt_band_new_inline(2, 1, PT_8BUI, 1, 0.0, d1buf);

		if (feathers[f] > 0.5)
		{
			double t0 = fmin(1.0, fmax(0.0, (1.0 - 0.5) / feathers[f]));
			w0 = t0 * t0 * (3.0 - 2.0 * t0);
		}
		expected_d1_0 = (uint8_t)llround(42.0 * (1.0 - w0) + 10.0 * w0);

		CU_ASSERT_PTR_NOT_NULL_FATAL(s0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(d0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(d1);
		CU_ASSERT_EQUAL(rt_raster_add_band(src, s0, 0), 0);
		CU_ASSERT_EQUAL(rt_raster_add_band(dst, d0, 0), 0);
		CU_ASSERT_EQUAL(rt_raster_add_band(dst, d1, 1), 1);

		CU_ASSERT_TRUE(rt_raster_composite(dst, src, RT_BLEND_OVER, 1.0, feathers[f]));
		CU_ASSERT_EQUAL(buf[0], 10);
		CU_ASSERT_EQUAL(buf[1], 10);
		CU_ASSERT_EQUAL(buf[2], expected_last);
		CU_ASSERT_EQUAL(d1buf[0], expected_d1_0);
		CU_ASSERT_EQUAL(d1buf[1], expected_d1_1);

		cu_free_raster(dst);
		cu_free_raster(src);
	}

	/* Shared band handle whose isnodata flag is cleared by an earlier band */
	for (size_t f = 0; f < sizeof(feathers) / sizeof(feathers[0]); f++)
	{
		uint8_t buf[3] = {10, 0, 20};
		uint8_t sdata[2] = {10, 0};
		uint8_t expected_last = (feathers[f] == 0.0) ? 10 : 20;
		rt_raster src = cu_make_raster(2, 1, 0.0, 0.0, 0);
		rt_raster dst = cu_make_raster(2, 1, 0.0, 0.0, 0);
		rt_band s0 = rt_band_new_inline(2, 1, PT_8BUI, 1, 0.0, sdata);
		rt_band shared = rt_band_new_inline(2, 1, PT_8BUI, 1, 0.0, buf);
		rt_band d1 = rt_band_new_inline(2, 1, PT_8BUI, 1, 0.0, buf + 1);

		CU_ASSERT_PTR_NOT_NULL_FATAL(s0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(shared);
		CU_ASSERT_PTR_NOT_NULL_FATAL(d1);
		rt_band_set_isnodata_flag(shared, 1);
		CU_ASSERT_EQUAL(rt_raster_add_band(src, s0, 0), 0);
		CU_ASSERT_EQUAL(rt_raster_add_band(src, shared, 1), 1);
		CU_ASSERT_EQUAL(rt_raster_add_band(dst, shared, 0), 0);
		CU_ASSERT_EQUAL(rt_raster_add_band(dst, d1, 1), 1);

		CU_ASSERT_TRUE(rt_raster_composite(dst, src, RT_BLEND_OVER, 1.0, feathers[f]));
		CU_ASSERT_EQUAL(buf[0], 10);
		CU_ASSERT_EQUAL(buf[1], 10);
		CU_ASSERT_EQUAL(buf[2], expected_last);

		/* Destroy each band handle exactly once. */
		rt_band_destroy(s0);
		rt_band_destroy(shared);
		rt_band_destroy(d1);
		rt_raster_destroy(dst);
		rt_raster_destroy(src);
	}

	/* All-NODATA source with positive feather still consumes a pending interrupt */
	for (size_t f = 0; f < sizeof(feathers) / sizeof(feathers[0]); f++)
	{
		if (feathers[f] == 0.0)
			continue;
		uint8_t sbuf[2] = {0, 0};
		uint8_t dbuf[2] = {1, 2};
		rt_raster src = cu_make_raster(2, 1, 0.0, 0.0, 0);
		rt_raster dst = cu_make_raster(2, 1, 0.0, 0.0, 0);
		rt_band s0 = rt_band_new_inline(2, 1, PT_8BUI, 1, 0.0, sbuf);
		rt_band d0 = rt_band_new_inline(2, 1, PT_8BUI, 1, 0.0, dbuf);

		CU_ASSERT_PTR_NOT_NULL_FATAL(s0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(d0);
		rt_band_set_isnodata_flag(s0, 1);
		CU_ASSERT_EQUAL(rt_raster_add_band(src, s0, 0), 0);
		CU_ASSERT_EQUAL(rt_raster_add_band(dst, d0, 0), 0);

		lwgeom_request_interrupt();
		CU_ASSERT_FALSE(rt_raster_composite(dst, src, RT_BLEND_OVER, 1.0, feathers[f]));
		/* Interrupt must already be consumed by the first call. */
		CU_ASSERT_TRUE(rt_raster_composite(dst, src, RT_BLEND_OVER, 1.0, feathers[f]));
		lwgeom_cancel_interrupt();

		cu_free_raster(dst);
		cu_free_raster(src);
	}
}

void composite_suite_setup(void);
void
composite_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("composite", NULL, NULL);
	PG_ADD_TEST(suite, test_blend_mode_parsing);
	PG_ADD_TEST(suite, test_composite_validation_and_empty);
	PG_ADD_TEST(suite, test_composite_blend_modes);
	PG_ADD_TEST(suite, test_composite_band_mapping_and_nodata);
	PG_ADD_TEST(suite, test_composite_feathering_edt);
	PG_ADD_TEST(suite, test_composite_overlapping_storage);
	PG_ADD_TEST(suite, test_composite_expand);
}

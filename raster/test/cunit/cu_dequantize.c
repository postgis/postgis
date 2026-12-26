/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This is free software; you can redistribute it and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#include <math.h>
#include <stdio.h>
#include <string.h>
#include "CUnit/Basic.h"
#include "cu_tester.h"

static rt_raster
make_ramp_raster(uint16_t width, uint16_t height, rt_pixtype pt, int hasnodata, double nodata, const double *vals)
{
	rt_raster rast = rt_raster_new(width, height);
	rt_band band;
	uint16_t y, x;

	CU_ASSERT_PTR_NOT_NULL_FATAL(rast);
	band = cu_add_band(rast, pt, hasnodata, nodata);
	for (y = 0; y < height; y++)
	{
		for (x = 0; x < width; x++)
		{
			rt_band_set_pixel(band, (int)x, (int)y, vals[(size_t)y * width + x], NULL);
		}
	}
	return rast;
}

static rt_raster
make_reflect_x(rt_raster src)
{
	uint16_t w = rt_raster_get_width(src);
	uint16_t h = rt_raster_get_height(src);
	uint16_t nb = rt_raster_get_num_bands(src);
	rt_raster dst = rt_raster_new(w, h);
	uint16_t b, y, x;

	CU_ASSERT_PTR_NOT_NULL_FATAL(dst);
	for (b = 0; b < nb; b++)
	{
		rt_band sb = rt_raster_get_band(src, (int)b);
		double nd = 0.0;
		int has_nd = rt_band_get_hasnodata_flag(sb);
		rt_band db;

		if (has_nd)
			rt_band_get_nodata(sb, &nd);
		db = cu_add_band(dst, rt_band_get_pixtype(sb), has_nd, nd);
		for (y = 0; y < h; y++)
		{
			for (x = 0; x < w; x++)
			{
				double v = 0.0;
				bool is_nd = false;
				rt_band_get_pixel(sb, (int)(w - 1 - x), (int)y, &v, &is_nd);
				rt_band_set_pixel(db, (int)x, (int)y, is_nd ? nd : v, NULL);
			}
		}
	}
	return dst;
}

static rt_raster
make_transpose(rt_raster src)
{
	uint16_t w = rt_raster_get_width(src);
	uint16_t h = rt_raster_get_height(src);
	uint16_t nb = rt_raster_get_num_bands(src);
	rt_raster dst = rt_raster_new(h, w);
	uint16_t b, y, x;

	CU_ASSERT_PTR_NOT_NULL_FATAL(dst);
	for (b = 0; b < nb; b++)
	{
		rt_band sb = rt_raster_get_band(src, (int)b);
		double nd = 0.0;
		int has_nd = rt_band_get_hasnodata_flag(sb);
		rt_band db;

		if (has_nd)
			rt_band_get_nodata(sb, &nd);
		db = cu_add_band(dst, rt_band_get_pixtype(sb), has_nd, nd);
		for (y = 0; y < h; y++)
		{
			for (x = 0; x < w; x++)
			{
				double v = 0.0;
				bool is_nd = false;
				rt_band_get_pixel(sb, (int)x, (int)y, &v, &is_nd);
				rt_band_set_pixel(db, (int)y, (int)x, is_nd ? nd : v, NULL);
			}
		}
	}
	return dst;
}

static void
test_dequantize_roundtrip_and_edges(void)
{
	/* Ramp with |delta q| >= 2 cliff between columns 5 and 6. */
	const uint16_t w = 12, h = 4;
	const int16_t row[12] = {10, 10, 11, 11, 12, 12, 14, 14, 15, 15, 16, 16};
	rt_raster src = rt_raster_new(w, h);
	rt_band sb, db;
	rt_raster out;
	uint16_t y, x;

	sb = cu_add_band(src, PT_16BSI, 0, 0.0);
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++)
			rt_band_set_pixel(sb, (int)x, (int)y, (double)row[x], NULL);

	out = rt_raster_dequantize(src, PT_32BF, NULL);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	db = rt_raster_get_band(out, 0);
	CU_ASSERT_EQUAL(rt_band_get_pixtype(db), PT_32BF);

	for (y = 0; y < h; y++)
	{
		for (x = 0; x < w; x++)
		{
			double v = 0.0;
			bool is_nd = false;
			rt_band_get_pixel(db, (int)x, (int)y, &v, &is_nd);
			CU_ASSERT_FALSE(is_nd);
			/* Exact original-code round-trip. */
			CU_ASSERT_EQUAL((int32_t)llround(v), (int32_t)row[x]);
			CU_ASSERT_TRUE(v > (double)row[x] - 0.5 && v < (double)row[x] + 0.5);
		}
		/* Both endpoints of the |delta q| = 2 edge (x=5 and x=6) stay exact. */
		{
			double v5 = 0.0, v6 = 0.0;
			bool nd5 = false, nd6 = false;
			rt_band_get_pixel(db, 5, (int)y, &v5, &nd5);
			rt_band_get_pixel(db, 6, (int)y, &v6, &nd6);
			CU_ASSERT_DOUBLE_EQUAL(v5, 12.0, 0.0);
			CU_ASSERT_DOUBLE_EQUAL(v6, 14.0, 0.0);
		}
	}

	cu_free_raster(out);
	cu_free_raster(src);
}

static void
test_dequantize_constant_and_two_level(void)
{
	const uint16_t w = 8, h = 4;
	rt_raster c_rast = rt_raster_new(w, h);
	rt_raster t_rast = rt_raster_new(w, h);
	rt_band cb, tb, outb;
	rt_raster out;
	uint16_t y, x;

	cb = cu_add_band(c_rast, PT_8BUI, 0, 0.0);
	tb = cu_add_band(t_rast, PT_8BUI, 0, 0.0);
	for (y = 0; y < h; y++)
	{
		for (x = 0; x < w; x++)
		{
			rt_band_set_pixel(cb, (int)x, (int)y, 42.0, NULL);
			rt_band_set_pixel(tb, (int)x, (int)y, x < 4 ? 100.0 : 101.0, NULL);
		}
	}

	out = rt_raster_dequantize(c_rast, PT_32BF, NULL);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	outb = rt_raster_get_band(out, 0);
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++)
		{
			double v = 0.0;
			bool nd = false;
			rt_band_get_pixel(outb, (int)x, (int)y, &v, &nd);
			CU_ASSERT_DOUBLE_EQUAL(v, 42.0, 0.0);
		}
	cu_free_raster(out);

	out = rt_raster_dequantize(t_rast, PT_32BF, NULL);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	outb = rt_raster_get_band(out, 0);
	for (y = 0; y < h; y++)
		for (x = 0; x < w; x++)
		{
			double v = 0.0;
			bool nd = false;
			rt_band_get_pixel(outb, (int)x, (int)y, &v, &nd);
			CU_ASSERT_DOUBLE_EQUAL(v, x < 4 ? 100.0 : 101.0, 0.0);
		}
	cu_free_raster(out);

	cu_free_raster(c_rast);
	cu_free_raster(t_rast);
}

static void
test_dequantize_nodata_barrier_and_exact_sentinel(void)
{
	/* A wall of NODATA splits a ramp into two 2-level halves that must not communicate. */
	const double vals[7] = {10, 10, 11, -9999, 11, 12, 12};
	rt_raster src = make_ramp_raster(7, 1, PT_16BSI, 1, -9999.0, vals);
	rt_raster out = rt_raster_dequantize(src, PT_32BF, NULL);
	rt_band outb;
	uint16_t x;

	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	outb = rt_raster_get_band(out, 0);
	for (x = 0; x < 7; x++)
	{
		double v = 0.0;
		bool is_nd = false;
		rt_band_get_pixel(outb, (int)x, 0, &v, &is_nd);
		if (x == 3)
		{
			CU_ASSERT_TRUE(is_nd);
		}
		else
		{
			CU_ASSERT_FALSE(is_nd);
			CU_ASSERT_DOUBLE_EQUAL(v, vals[x], 0.0);
		}
	}
	cu_free_raster(out);
	cu_free_raster(src);

	/* All-NODATA band preserves isnodata flag. */
	src = rt_raster_new(3, 3);
	{
		rt_band b = cu_add_band(src, PT_16BSI, 1, -32768.0);
		rt_band_set_isnodata_flag(b, 1);
	}
	out = rt_raster_dequantize(src, PT_32BF, NULL);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	CU_ASSERT_TRUE(rt_band_get_isnodata_flag(rt_raster_get_band(out, 0)));
	cu_free_raster(out);
	cu_free_raster(src);
}

static void
test_dequantize_symmetry(void)
{
	/* Asymmetric 2D surface with 1-code terraces, hard edge, and NODATA hole. */
	const uint16_t w = 10, h = 8;
	rt_raster src = rt_raster_new(w, h);
	rt_band sb = cu_add_band(src, PT_8BUI, 1, 255.0);
	rt_raster rx, tr, out, out_rx, out_tr;
	rt_band ob, orxb, otrb;
	uint16_t y, x;

	for (y = 0; y < h; y++)
	{
		for (x = 0; x < w; x++)
		{
			int32_t v = 10 + (int32_t)(x / 2) + (int32_t)(y / 3);
			if (x == 7 && y == 2)
				v = 255; /* NODATA */
			else if (x >= 8 && y >= 5)
				v += 3; /* hard edge */
			rt_band_set_pixel(sb, (int)x, (int)y, (double)v, NULL);
		}
	}

	rx = make_reflect_x(src);
	tr = make_transpose(src);
	out = rt_raster_dequantize(src, PT_32BF, NULL);
	out_rx = rt_raster_dequantize(rx, PT_32BF, NULL);
	out_tr = rt_raster_dequantize(tr, PT_32BF, NULL);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out_rx);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out_tr);

	ob = rt_raster_get_band(out, 0);
	orxb = rt_raster_get_band(out_rx, 0);
	otrb = rt_raster_get_band(out_tr, 0);

	for (y = 0; y < h; y++)
	{
		for (x = 0; x < w; x++)
		{
			float v0 = ((const float *)rt_band_get_data(ob))[(size_t)y * w + x];
			float vx = ((const float *)rt_band_get_data(orxb))[(size_t)y * w + (w - 1 - x)];
			float vt = ((const float *)rt_band_get_data(otrb))[(size_t)x * h + y];
			CU_ASSERT_EQUAL(memcmp(&v0, &vx, sizeof(float)), 0);
			CU_ASSERT_EQUAL(memcmp(&v0, &vt, sizeof(float)), 0);
		}
	}

	cu_free_raster(out_tr);
	cu_free_raster(out_rx);
	cu_free_raster(out);
	cu_free_raster(tr);
	cu_free_raster(rx);
	cu_free_raster(src);
}

static void
test_dequantize_rgb_alpha_and_scale257(void)
{
	/* Exact 257 scaling on pinned anchors (0, 1, 128, 255) and untouched alpha. */
	const uint16_t w = 4, h = 1;
	const uint8_t anchors[4] = {0, 1, 128, 255};
	const uint8_t alphas[4] = {0, 64, 128, 255};
	rt_raster src = rt_raster_new(w, h);
	rt_band b0, b1, b2, ba;
	rt_raster out;
	uint16_t x;

	b0 = cu_add_band(src, PT_8BUI, 0, 0.0);
	b1 = cu_add_band(src, PT_8BUI, 0, 0.0);
	b2 = cu_add_band(src, PT_8BUI, 0, 0.0);
	ba = cu_add_band(src, PT_8BUI, 0, 0.0);
	for (x = 0; x < w; x++)
	{
		rt_band_set_pixel(b0, (int)x, 0, (double)anchors[x], NULL);
		rt_band_set_pixel(b1, (int)x, 0, (double)anchors[x], NULL);
		rt_band_set_pixel(b2, (int)x, 0, (double)anchors[x], NULL);
		rt_band_set_pixel(ba, (int)x, 0, (double)alphas[x], NULL);
	}

	out = rt_raster_dequantize(src, PT_16BUI, NULL);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	for (x = 0; x < w; x++)
	{
		uint16_t expected = (uint16_t)(257U * anchors[x]);
		uint16_t expected_a = (uint16_t)(257U * alphas[x]);
		CU_ASSERT_EQUAL(((const uint16_t *)rt_band_get_data(rt_raster_get_band(out, 0)))[x], expected);
		CU_ASSERT_EQUAL(((const uint16_t *)rt_band_get_data(rt_raster_get_band(out, 3)))[x], expected_a);
	}
	cu_free_raster(out);
	cu_free_raster(src);

	/* Alpha band must stay strictly 257*a even across smooth RGB ramps. */
	src = rt_raster_new(12, 1);
	b0 = cu_add_band(src, PT_8BUI, 0, 0.0);
	b1 = cu_add_band(src, PT_8BUI, 0, 0.0);
	b2 = cu_add_band(src, PT_8BUI, 0, 0.0);
	ba = cu_add_band(src, PT_8BUI, 0, 0.0);
	for (x = 0; x < 12; x++)
	{
		uint16_t step = x / 3;
		double q = 100.0 + (double)step;
		rt_band_set_pixel(b0, (int)x, 0, q, NULL);
		rt_band_set_pixel(b1, (int)x, 0, q, NULL);
		rt_band_set_pixel(b2, (int)x, 0, q, NULL);
		rt_band_set_pixel(ba, (int)x, 0, 128.0, NULL);
	}
	out = rt_raster_dequantize(src, PT_16BUI, NULL);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	for (x = 0; x < 12; x++)
	{
		CU_ASSERT_EQUAL(((const uint16_t *)rt_band_get_data(rt_raster_get_band(out, 3)))[x], 32896U);
	}
	/* Interior RGB pixel should move off exact multiple of 257. */
	CU_ASSERT_NOT_EQUAL(((const uint16_t *)rt_band_get_data(rt_raster_get_band(out, 0)))[3],
			    (uint16_t)(257U * 101U));
	cu_free_raster(out);
	cu_free_raster(src);
}

static void
test_dequantize_protect_shoreline(void)
{
	/* Elevation ramp crossing 0: protect z == 0 cells to keep exact shoreline contour. */
	const double vals[12] = {-1, -1, -1, 0, 0, 0, 0, 0, 1, 1, 1, 1};
	const double mask[12] = {0, 0, 0, 1, 1, 1, 1, 1, 0, 0, 0, 0};
	rt_raster src = make_ramp_raster(12, 1, PT_16BSI, 0, 0.0, vals);
	rt_raster prot = make_ramp_raster(12, 1, PT_8BUI, 0, 0.0, mask);
	rt_raster out_unprot, out_prot;
	rt_band bp;
	uint16_t x;

	out_unprot = rt_raster_dequantize(src, PT_32BF, NULL);
	out_prot = rt_raster_dequantize(src, PT_32BF, prot);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out_unprot);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out_prot);

	/* Without protect, x=3 moves below 0. */
	CU_ASSERT_TRUE(((const float *)rt_band_get_data(rt_raster_get_band(out_unprot, 0)))[3] < 0.0f);

	/* With protect, every z=0 pixel stays strictly 0.0f. */
	bp = rt_raster_get_band(out_prot, 0);
	for (x = 3; x <= 7; x++)
	{
		CU_ASSERT_DOUBLE_EQUAL((double)((const float *)rt_band_get_data(bp))[x], 0.0, 0.0);
	}

	cu_free_raster(out_prot);
	cu_free_raster(out_unprot);
	cu_free_raster(prot);
	cu_free_raster(src);
}

static void
test_dequantize_16bui_high_float32_boundary(void)
{
	/* Near 65535, float32 ULP is 1/256 so q + 255/512 rounds to q + 0.5 unless clamped. */
	const uint16_t w = 300, h = 1;
	rt_raster src = rt_raster_new(w, h);
	rt_band sb = cu_add_band(src, PT_16BUI, 0, 0.0);
	rt_raster out;
	const float *data;
	uint16_t x;

	for (x = 0; x < w; x++)
	{
		double q;
		if (x < 1)
			q = 65532.0;
		else if (x < 299)
			q = 65533.0;
		else
			q = 65534.0;
		rt_band_set_pixel(sb, (int)x, 0, q, NULL);
	}

	out = rt_raster_dequantize(src, PT_32BF, NULL);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	data = (const float *)rt_band_get_data(rt_raster_get_band(out, 0));

	for (x = 0; x < w; x++)
	{
		double expected = (x < 1) ? 65532.0 : (x < 299 ? 65533.0 : 65534.0);
		CU_ASSERT_TRUE((double)data[x] > expected - 0.5 && (double)data[x] < expected + 0.5);
		CU_ASSERT_EQUAL((int32_t)llround((double)data[x]), (int32_t)expected);
	}

	cu_free_raster(out);
	cu_free_raster(src);
}

static void
test_dequantize_linear_ramps(void)
{
	const uint16_t widths[3] = {20, 32, 50};
	size_t idx;

	for (idx = 0; idx < 3; idx++)
	{
		uint16_t tw = widths[idx];
		uint16_t w = (uint16_t)(tw * 5U);
		rt_raster src = rt_raster_new(w, 1);
		rt_band sb = cu_add_band(src, PT_16BSI, 0, 0.0);
		rt_raster out;
		const float *data;
		double max_err = 0.0;
		double true_slope = 1.0 / (double)tw;
		uint16_t x;

		for (x = 0; x < w; x++)
		{
			uint16_t step = x / tw;
			rt_band_set_pixel(sb, (int)x, 0, (double)(100 + step), NULL);
		}

		out = rt_raster_dequantize(src, PT_32BF, NULL);
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		data = (const float *)rt_band_get_data(rt_raster_get_band(out, 0));

		/* Check recovered interior slope across the center terrace [2*tw, 3*tw]
		 * (away from unbracketed outer extrema). */
		for (x = (uint16_t)(2U * tw - 1U); x < (uint16_t)(3U * tw); x++)
		{
			double d = (double)data[x + 1] - (double)data[x];
			double err = fabs(d - true_slope);
			if (err > max_err)
				max_err = err;
		}
		CU_ASSERT_TRUE(max_err < 1e-3);

		cu_free_raster(out);
		cu_free_raster(src);
	}
}

static void
test_dequantize_errors_and_interrupt(void)
{
	rt_raster src, prot, bad;
	double gt[6] = {0.0, 1.0, 0.0, 0.0, 0.0, -1.0};

	/* Invalid output pixel type */
	src = rt_raster_new(4, 4);
	cu_add_band(src, PT_8BUI, 0, 0.0);
	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(rt_raster_dequantize(src, PT_8BUI, NULL));

	/* 2-band rejected */
	cu_add_band(src, PT_8BUI, 0, 0.0);
	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(rt_raster_dequantize(src, PT_16BUI, NULL));

	/* Mixed band types rejected (3 bands) */
	cu_add_band(src, PT_16BUI, 0, 0.0);
	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(rt_raster_dequantize(src, PT_16BUI, NULL));
	cu_free_raster(src);

	/* Misaligned protect geotransform rejected */
	src = rt_raster_new(4, 4);
	rt_raster_set_geotransform_matrix(src, gt);
	cu_add_band(src, PT_16BSI, 0, 0.0);

	prot = rt_raster_new(4, 4);
	gt[5] = 1.0; /* flipped Y scale */
	rt_raster_set_geotransform_matrix(prot, gt);
	cu_add_band(prot, PT_8BUI, 0, 0.0);
	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(rt_raster_dequantize(src, PT_32BF, prot));
	cu_free_raster(prot);

	/* Multi-band protect rejected */
	prot = rt_raster_new(4, 4);
	gt[5] = -1.0;
	rt_raster_set_geotransform_matrix(prot, gt);
	cu_add_band(prot, PT_8BUI, 0, 0.0);
	cu_add_band(prot, PT_8BUI, 0, 0.0);
	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(rt_raster_dequantize(src, PT_32BF, prot));
	cu_free_raster(prot);

	/* SRID mismatch rejected */
	prot = rt_raster_new(4, 4);
	rt_raster_set_geotransform_matrix(prot, gt);
	rt_raster_set_srid(prot, 4326);
	cu_add_band(prot, PT_8BUI, 0, 0.0);
	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(rt_raster_dequantize(src, PT_32BF, prot));
	cu_free_raster(prot);

	/* Pre-requested interrupt returns NULL cleanly. */
	lwgeom_request_interrupt();
	bad = rt_raster_dequantize(src, PT_32BF, NULL);
	lwgeom_cancel_interrupt();
	CU_ASSERT_PTR_NULL(bad);

	cu_free_raster(src);
}

static void
assert_exact_residuals(uint16_t w, const double *vals, const double *mask, const int32_t *expected_r)
{
	rt_raster src = make_ramp_raster(w, 1, PT_8BUI, 0, 0.0, vals);
	rt_raster prot = mask ? make_ramp_raster(w, 1, PT_8BUI, 0, 0.0, mask) : NULL;
	rt_raster out = rt_raster_dequantize(src, PT_32BF, prot);
	const float *data;
	uint16_t x;

	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	data = (const float *)rt_band_get_data(rt_raster_get_band(out, 0));
	for (x = 0; x < w; x++)
	{
		int32_t got = (int32_t)llround(((double)data[x] - vals[x]) * 65536.0);
		CU_ASSERT_EQUAL(got, expected_r[x]);
	}
	cu_free_raster(out);
	if (prot)
		cu_free_raster(prot);
	cu_free_raster(src);
}

static void
test_dequantize_exact_j2_and_float_masks(void)
{
	const double v1[4] = {10, 11, 11, 12};
	const int32_t r1[4] = {32640, -13653, 13653, -32640};
	const double v2[4] = {10, 10, 11, 12};
	const int32_t r2[4] = {10923, 29127, -3598, -32640};
	const double v3[5] = {10, 11, 11, 11, 12};
	const double m3[5] = {1, 0, 0, 0, 1};
	const int32_t r3[5] = {0, -31554, 0, 31554, 0};
	rt_raster src, prot, out;
	rt_band b0, b1, b2, pb;
	const float *fdata;
	uint16_t x;

	/* Exact fixed-point J2 residual vectors (catch pass count, rounding, clamp, span guard). */
	assert_exact_residuals(4, v1, NULL, r1);
	assert_exact_residuals(4, v2, NULL, r2);
	assert_exact_residuals(5, v3, m3, r3);

	/* Blue-only |delta q| = 2 jump must pin both endpoints in all 3 RGB channels
	 * (R=G=[10,11,12,12,13,14], B=[10,11,12,14,15,16] catches missing pinning even with edge removal). */
	{
		static const uint8_t rg[6] = {10, 11, 12, 12, 13, 14};
		static const uint8_t bl[6] = {10, 11, 12, 14, 15, 16};

		src = rt_raster_new(6, 1);
		b0 = cu_add_band(src, PT_8BUI, 0, 0.0);
		b1 = cu_add_band(src, PT_8BUI, 0, 0.0);
		b2 = cu_add_band(src, PT_8BUI, 0, 0.0);
		for (x = 0; x < 6; x++)
		{
			rt_band_set_pixel(b0, (int)x, 0, (double)rg[x], NULL);
			rt_band_set_pixel(b1, (int)x, 0, (double)rg[x], NULL);
			rt_band_set_pixel(b2, (int)x, 0, (double)bl[x], NULL);
		}
		out = rt_raster_dequantize(src, PT_16BUI, NULL);
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		CU_ASSERT_EQUAL(((const uint16_t *)rt_band_get_data(rt_raster_get_band(out, 0)))[2],
				(uint16_t)(257U * 12U));
		CU_ASSERT_EQUAL(((const uint16_t *)rt_band_get_data(rt_raster_get_band(out, 0)))[3],
				(uint16_t)(257U * 12U));
		CU_ASSERT_EQUAL(((const uint16_t *)rt_band_get_data(rt_raster_get_band(out, 1)))[2],
				(uint16_t)(257U * 12U));
		CU_ASSERT_EQUAL(((const uint16_t *)rt_band_get_data(rt_raster_get_band(out, 1)))[3],
				(uint16_t)(257U * 12U));
		CU_ASSERT_EQUAL(((const uint16_t *)rt_band_get_data(rt_raster_get_band(out, 2)))[2],
				(uint16_t)(257U * 12U));
		CU_ASSERT_EQUAL(((const uint16_t *)rt_band_get_data(rt_raster_get_band(out, 2)))[3],
				(uint16_t)(257U * 14U));
		cu_free_raster(out);
		cu_free_raster(src);
	}

	/* Alpha NODATA must block RGB propagation across the missing pixel. */
	{
		static const uint8_t rgb[5] = {10, 10, 11, 11, 12};
		static const uint8_t alpha[5] = {255, 255, 0, 255, 255};
		rt_band ba;

		src = rt_raster_new(5, 1);
		b0 = cu_add_band(src, PT_8BUI, 0, 0.0);
		b1 = cu_add_band(src, PT_8BUI, 0, 0.0);
		b2 = cu_add_band(src, PT_8BUI, 0, 0.0);
		ba = cu_add_band(src, PT_8BUI, 1, 0.0);
		for (x = 0; x < 5; x++)
		{
			rt_band_set_pixel(b0, (int)x, 0, (double)rgb[x], NULL);
			rt_band_set_pixel(b1, (int)x, 0, (double)rgb[x], NULL);
			rt_band_set_pixel(b2, (int)x, 0, (double)rgb[x], NULL);
			rt_band_set_pixel(ba, (int)x, 0, (double)alpha[x], NULL);
		}
		out = rt_raster_dequantize(src, PT_16BUI, NULL);
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		CU_ASSERT_EQUAL(((const uint16_t *)rt_band_get_data(rt_raster_get_band(out, 0)))[0], 2570U);
		CU_ASSERT_EQUAL(((const uint16_t *)rt_band_get_data(rt_raster_get_band(out, 0)))[1], 2570U);
		cu_free_raster(out);
		cu_free_raster(src);
	}

	/* 8BUI -> 16BUI maps sentinel 7 -> 1799 alongside valid 255 -> 65535. */
	{
		const double nd_vals[4] = {7, 10, 255, 12};
		double nd_out = 0.0;
		bool is_nd = false;
		double val_out = 0.0;

		src = make_ramp_raster(4, 1, PT_8BUI, 1, 7.0, nd_vals);
		out = rt_raster_dequantize(src, PT_16BUI, NULL);
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		b0 = rt_raster_get_band(out, 0);
		CU_ASSERT_TRUE(rt_band_get_nodata(b0, &nd_out));
		CU_ASSERT_DOUBLE_EQUAL(nd_out, 1799.0, 0.0);
		rt_band_get_pixel(b0, 0, 0, &val_out, &is_nd);
		CU_ASSERT_TRUE(is_nd);
		CU_ASSERT_EQUAL(((const uint16_t *)rt_band_get_data(b0))[2], 65535U);
		cu_free_raster(out);
		cu_free_raster(src);
	}

	/* 32BF protect mask with true IEEE +Infinity NODATA (via HexWKB) must NOT pin pixel 2. */
	{
		static const char inf_hexwkb[] =
		    "0100000100000000000000F03F000000000000F0BF000000000000000000000000000000000000000000000000000000000000000000000000040001004A0000807F00000000000000000000807F00000000";
		double gt[6] = {0.0, 1.0, 0.0, 0.0, 0.0, -1.0};

		src = make_ramp_raster(4, 1, PT_8BUI, 0, 0.0, v1);
		rt_raster_set_geotransform_matrix(src, gt);
		prot = rt_raster_from_hexwkb(inf_hexwkb, (uint32_t)(sizeof(inf_hexwkb) - 1U));
		CU_ASSERT_PTR_NOT_NULL_FATAL(prot);
		out = rt_raster_dequantize(src, PT_32BF, prot);
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		fdata = (const float *)rt_band_get_data(rt_raster_get_band(out, 0));
		CU_ASSERT_EQUAL((int32_t)llround(((double)fdata[2] - 11.0) * 65536.0), 13653);
		cu_free_raster(out);
		cu_free_raster(prot);
	}

	/* 16BF protect mask with subnormal 2^-24 set via rt_band_set_pixel (leaving cached
	 * band->isnodata = true under FLT_EQ) and NODATA 0 MUST still pin pixel 2. */
	prot = rt_raster_new(4, 1);
	{
		double gt[6] = {0.0, 1.0, 0.0, 0.0, 0.0, -1.0};
		rt_raster_set_geotransform_matrix(prot, gt);
	}
	pb = cu_add_band(prot, PT_16BF, 1, 0.0);
	rt_band_set_pixel(pb, 2, 0, ldexp(1.0, -24), NULL);
	out = rt_raster_dequantize(src, PT_32BF, prot);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	fdata = (const float *)rt_band_get_data(rt_raster_get_band(out, 0));
	CU_ASSERT_DOUBLE_EQUAL((double)fdata[2], 11.0, 0.0);
	cu_free_raster(out);
	cu_free_raster(prot);
	cu_free_raster(src);
}

static void
test_dequantize_rgb_rgba_32bf(void)
{
	const rt_pixtype pts[2] = {PT_8BUI, PT_16BUI};
	const double bases[2] = {100.0, 65531.0};
	const double maxvals[2] = {255.0, 65535.0};
	const double alphas[2] = {128.0, 32768.0};
	size_t p;

	for (p = 0; p < 2; p++)
	{
		rt_pixtype pt = pts[p];
		double base = bases[p];
		double maxv = maxvals[p];
		double alpha = alphas[p];
		uint16_t nb, b, x;
		rt_raster src, out;

		for (nb = 3; nb <= 4; nb++)
		{
			const float *d0;
			bool moved = false;

			src = rt_raster_new(12, 1);
			for (b = 0; b < nb; b++)
			{
				rt_band band = cu_add_band(src, pt, b == 3 ? 1 : 0, 0.0);
				for (x = 0; x < 12; x++)
				{
					uint16_t step = x / 3;
					double v = (b == 3) ? (x == 10 ? 0.0 : alpha) : (base + (double)step);
					rt_band_set_pixel(band, (int)x, 0, v, NULL);
				}
			}

			out = rt_raster_dequantize(src, PT_32BF, NULL);
			CU_ASSERT_PTR_NOT_NULL_FATAL(out);
			CU_ASSERT_EQUAL(rt_raster_get_num_bands(out), nb);
			for (b = 0; b < nb; b++)
				CU_ASSERT_EQUAL(rt_band_get_pixtype(rt_raster_get_band(out, (int)b)), PT_32BF);

			d0 = (const float *)rt_band_get_data(rt_raster_get_band(out, 0));
			for (x = 0; x < 12; x++)
			{
				uint16_t step = x / 3;
				double expected = base + (double)step;
				if (nb == 4 && x == 10)
				{
					double v = 0.0;
					bool is_nd = false;
					rt_band_get_pixel(rt_raster_get_band(out, 3), (int)x, 0, &v, &is_nd);
					CU_ASSERT_TRUE(is_nd);
					rt_band_get_pixel(rt_raster_get_band(out, 0), (int)x, 0, &v, &is_nd);
					CU_ASSERT_FALSE(is_nd);
					CU_ASSERT_DOUBLE_EQUAL(v, expected, 0.0);
					continue;
				}
				CU_ASSERT_TRUE((double)d0[x] >= 0.0 && (double)d0[x] <= maxv);
				CU_ASSERT_EQUAL((int32_t)llround((double)d0[x]), (int32_t)expected);
				if (d0[x] != (float)expected)
					moved = true;
				if (nb == 4)
				{
					const float *da = (const float *)rt_band_get_data(rt_raster_get_band(out, 3));
					CU_ASSERT_DOUBLE_EQUAL((double)da[x], alpha, 0.0);
				}
			}
			CU_ASSERT_TRUE(moved);
			cu_free_raster(out);
			cu_free_raster(src);
		}

		/* Empty raster preserves band count, 32BF pixel type, and NODATA sentinel. */
		src = rt_raster_new(0, 0);
		for (b = 0; b < 4; b++)
			cu_add_band(src, pt, 1, b == 3 ? 0.0 : maxv);
		out = rt_raster_dequantize(src, PT_32BF, NULL);
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		CU_ASSERT_EQUAL(rt_raster_get_num_bands(out), 4);
		for (b = 0; b < 4; b++)
		{
			rt_band ob = rt_raster_get_band(out, (int)b);
			double nd = -1.0;
			CU_ASSERT_EQUAL(rt_band_get_pixtype(ob), PT_32BF);
			CU_ASSERT_TRUE(rt_band_get_hasnodata_flag(ob));
			CU_ASSERT_TRUE(rt_band_get_nodata(ob, &nd));
			CU_ASSERT_DOUBLE_EQUAL(nd, b == 3 ? 0.0 : maxv, 0.0);
		}
		cu_free_raster(out);
		cu_free_raster(src);
	}

	/* 3-band/4-band 32BF cross-channel hard-edge pinning and alpha-as-barrier. */
	{
		static const uint16_t rg[6] = {10, 11, 12, 12, 13, 14};
		static const uint16_t bl[6] = {10, 11, 12, 14, 15, 16};
		uint16_t x;
		rt_raster src = rt_raster_new(6, 1);
		rt_band b0 = cu_add_band(src, PT_16BUI, 0, 0.0);
		rt_band b1 = cu_add_band(src, PT_16BUI, 0, 0.0);
		rt_band b2 = cu_add_band(src, PT_16BUI, 0, 0.0);
		rt_raster out;

		for (x = 0; x < 6; x++)
		{
			rt_band_set_pixel(b0, (int)x, 0, (double)rg[x], NULL);
			rt_band_set_pixel(b1, (int)x, 0, (double)rg[x], NULL);
			rt_band_set_pixel(b2, (int)x, 0, (double)bl[x], NULL);
		}
		out = rt_raster_dequantize(src, PT_32BF, NULL);
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		CU_ASSERT_DOUBLE_EQUAL(
		    (double)((const float *)rt_band_get_data(rt_raster_get_band(out, 0)))[2], 12.0, 0.0);
		CU_ASSERT_DOUBLE_EQUAL(
		    (double)((const float *)rt_band_get_data(rt_raster_get_band(out, 0)))[3], 12.0, 0.0);
		CU_ASSERT_DOUBLE_EQUAL(
		    (double)((const float *)rt_band_get_data(rt_raster_get_band(out, 2)))[2], 12.0, 0.0);
		CU_ASSERT_DOUBLE_EQUAL(
		    (double)((const float *)rt_band_get_data(rt_raster_get_band(out, 2)))[3], 14.0, 0.0);
		cu_free_raster(out);
		cu_free_raster(src);
	}

	/* Rejected multi-band combinations: 16BUI->16BUI, 16BSI->32BF, mixed 8BUI/16BUI->32BF. */
	{
		rt_raster bad = rt_raster_new(2, 2);
		cu_add_band(bad, PT_16BUI, 0, 0.0);
		cu_add_band(bad, PT_16BUI, 0, 0.0);
		cu_add_band(bad, PT_16BUI, 0, 0.0);
		cu_error_msg_reset();
		CU_ASSERT_PTR_NULL(rt_raster_dequantize(bad, PT_16BUI, NULL));
		cu_free_raster(bad);

		bad = rt_raster_new(2, 2);
		cu_add_band(bad, PT_16BSI, 0, 0.0);
		cu_add_band(bad, PT_16BSI, 0, 0.0);
		cu_add_band(bad, PT_16BSI, 0, 0.0);
		cu_error_msg_reset();
		CU_ASSERT_PTR_NULL(rt_raster_dequantize(bad, PT_32BF, NULL));
		cu_free_raster(bad);

		bad = rt_raster_new(2, 2);
		cu_add_band(bad, PT_8BUI, 0, 0.0);
		cu_add_band(bad, PT_8BUI, 0, 0.0);
		cu_add_band(bad, PT_8BUI, 0, 0.0);
		cu_add_band(bad, PT_16BUI, 0, 0.0);
		cu_error_msg_reset();
		CU_ASSERT_PTR_NULL(rt_raster_dequantize(bad, PT_32BF, NULL));
		cu_free_raster(bad);
	}
}

void dequantize_suite_setup(void);
void
dequantize_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("dequantize", NULL, NULL);
	PG_ADD_TEST(suite, test_dequantize_roundtrip_and_edges);
	PG_ADD_TEST(suite, test_dequantize_constant_and_two_level);
	PG_ADD_TEST(suite, test_dequantize_nodata_barrier_and_exact_sentinel);
	PG_ADD_TEST(suite, test_dequantize_symmetry);
	PG_ADD_TEST(suite, test_dequantize_rgb_alpha_and_scale257);
	PG_ADD_TEST(suite, test_dequantize_rgb_rgba_32bf);
	PG_ADD_TEST(suite, test_dequantize_protect_shoreline);
	PG_ADD_TEST(suite, test_dequantize_16bui_high_float32_boundary);
	PG_ADD_TEST(suite, test_dequantize_linear_ramps);
	PG_ADD_TEST(suite, test_dequantize_errors_and_interrupt);
	PG_ADD_TEST(suite, test_dequantize_exact_j2_and_float_masks);
}

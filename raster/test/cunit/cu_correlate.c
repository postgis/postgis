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
#include <stdint.h>

#include "CUnit/Basic.h"
#include "cu_tester.h"

static rt_raster
cu_corr_make_gaussian(uint16_t w, uint16_t h, double cx, double cy, double sigma2, double offset, double amp)
{
	rt_raster rast = rt_raster_new(w, h);
	rt_band band;
	uint16_t y;
	uint16_t x;

	CU_ASSERT_PTR_NOT_NULL_FATAL(rast);
	rt_raster_set_scale(rast, 1.0, -1.0);
	band = cu_add_band(rast, PT_64BF, 1, -9999.0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(band);

	for (y = 0; y < h; y++)
	{
		for (x = 0; x < w; x++)
		{
			double dx = (double)x - cx;
			double dy = (double)y - cy;
			double v = offset + amp * exp(-(dx * dx + dy * dy) / sigma2);

			CU_ASSERT_TRUE(rt_band_set_pixel(band, x, y, v, NULL));
		}
	}

	return rast;
}

static void
test_correlate_exact_integer_shift(void)
{
	rt_raster r1 = cu_corr_make_gaussian(20, 20, 10.0, 10.0, 6.0, 0.0, 10.0);
	rt_raster r2 = cu_corr_make_gaussian(20, 20, 13.0, 8.0, 6.0, 5.0, 2.5);
	rt_correlate_result res;

	CU_ASSERT_TRUE(rt_raster_correlate(r1, r2, 6, 0, 0, &res));
	CU_ASSERT_TRUE(res.has_result);
	CU_ASSERT_DOUBLE_EQUAL(res.dx, 3.0, 1e-6);
	CU_ASSERT_DOUBLE_EQUAL(res.dy, -2.0, 1e-6);
	CU_ASSERT_DOUBLE_EQUAL(res.score, 1.0, 1e-6);
	CU_ASSERT_EQUAL(res.overlap_pixels, 17 * 18);

	/* Reversed argument order flips sign of shift. */
	CU_ASSERT_TRUE(rt_raster_correlate(r2, r1, 6, 0, 0, &res));
	CU_ASSERT_TRUE(res.has_result);
	CU_ASSERT_DOUBLE_EQUAL(res.dx, -3.0, 1e-6);
	CU_ASSERT_DOUBLE_EQUAL(res.dy, 2.0, 1e-6);
	CU_ASSERT_DOUBLE_EQUAL(res.score, 1.0, 1e-6);
	CU_ASSERT_EQUAL(res.overlap_pixels, 17 * 18);

	cu_free_raster(r1);
	cu_free_raster(r2);
}

static void
test_correlate_subpixel_shift(void)
{
	rt_raster r1 = cu_corr_make_gaussian(24, 24, 12.0, 12.0, 8.0, 0.0, 1.0);
	rt_raster r2 = cu_corr_make_gaussian(24, 24, 12.5, 11.75, 8.0, 0.0, 1.0);
	rt_correlate_result res;

	CU_ASSERT_TRUE(rt_raster_correlate(r1, r2, 4, 0, 0, &res));
	CU_ASSERT_TRUE(res.has_result);
	CU_ASSERT_DOUBLE_EQUAL(res.dx, 0.5, 0.08);
	CU_ASSERT_DOUBLE_EQUAL(res.dy, -0.25, 0.08);
	CU_ASSERT_TRUE(res.score > 0.99 && res.score <= 1.0);

	cu_free_raster(r1);
	cu_free_raster(r2);
}

static void
test_correlate_zero_shift_and_negative(void)
{
	rt_raster r1 = cu_corr_make_gaussian(12, 12, 5.0, 5.0, 4.0, 0.0, 1.0);
	rt_raster r2 = cu_corr_make_gaussian(12, 12, 5.0, 5.0, 4.0, 10.0, -3.0);
	rt_correlate_result res;

	CU_ASSERT_TRUE(rt_raster_correlate(r1, r2, 0, 0, 0, &res));
	CU_ASSERT_TRUE(res.has_result);
	CU_ASSERT_DOUBLE_EQUAL(res.dx, 0.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(res.dy, 0.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(res.score, -1.0, 1e-12);
	CU_ASSERT_EQUAL(res.overlap_pixels, 144);

	cu_free_raster(r1);
	cu_free_raster(r2);
}

static void
test_correlate_nodata_and_nonfinite_masking(void)
{
	rt_raster r1 = cu_corr_make_gaussian(16, 16, 8.0, 8.0, 6.0, 0.0, 1.0);
	rt_raster r2 = cu_corr_make_gaussian(16, 16, 10.0, 9.0, 6.0, 0.0, 1.0);
	rt_band b1 = rt_raster_get_band(r1, 0);
	rt_band b2 = rt_raster_get_band(r2, 0);
	rt_correlate_result res;

	/* Inject NODATA, NaN, and Inf outliers that would wreck unmasked NCC. */
	CU_ASSERT_TRUE(rt_band_set_pixel(b1, 0, 0, -9999.0, NULL));
	CU_ASSERT_TRUE(rt_band_set_pixel(b1, 1, 0, NAN, NULL));
	CU_ASSERT_TRUE(rt_band_set_pixel(b1, 2, 0, INFINITY, NULL));
	CU_ASSERT_TRUE(rt_band_set_pixel(b2, 3, 1, -9999.0, NULL));
	CU_ASSERT_TRUE(rt_band_set_pixel(b2, 4, 1, -INFINITY, NULL));
	CU_ASSERT_TRUE(rt_band_set_pixel(b2, 5, 1, NAN, NULL));

	CU_ASSERT_TRUE(rt_raster_correlate(r1, r2, 4, 0, 0, &res));
	CU_ASSERT_TRUE(res.has_result);
	CU_ASSERT_DOUBLE_EQUAL(res.dx, 2.0, 1e-6);
	CU_ASSERT_DOUBLE_EQUAL(res.dy, 1.0, 1e-6);
	CU_ASSERT_DOUBLE_EQUAL(res.score, 1.0, 1e-6);
	/* At (sx=2, sy=1), overlap box is x1 in [0..13], y1 in [0..14] = 14*15 = 210.
	 * Masked in r1: (0,0),(1,0),(2,0); in r2 at x1=x2-2,y1=y2-1: (1,0),(2,0),(3,0).
	 * Union has 4 unique excluded cells -> 206 valid overlap pixels. */
	CU_ASSERT_EQUAL(res.overlap_pixels, 206);

	cu_free_raster(r1);
	cu_free_raster(r2);
}

static void
test_correlate_degenerate_and_errors(void)
{
	rt_raster r_const1 = rt_raster_new(6, 6);
	rt_raster r_const2 = rt_raster_new(6, 6);
	rt_raster r_tiny1 = cu_corr_make_gaussian(2, 1, 0.0, 0.0, 1.0, 0.0, 1.0);
	rt_raster r_tiny2 = cu_corr_make_gaussian(2, 1, 0.0, 0.0, 1.0, 0.0, 1.0);
	rt_raster r_empty = rt_raster_new(0, 0);
	rt_raster r_allnd = rt_raster_new(4, 4);
	rt_band bc1;
	rt_band bc2;
	rt_band bnd;
	rt_correlate_result res;
	uint16_t x;
	uint16_t y;

	CU_ASSERT_PTR_NOT_NULL_FATAL(r_const1);
	CU_ASSERT_PTR_NOT_NULL_FATAL(r_const2);
	CU_ASSERT_PTR_NOT_NULL_FATAL(r_empty);
	CU_ASSERT_PTR_NOT_NULL_FATAL(r_allnd);

	bc1 = cu_add_band(r_const1, PT_64BF, 0, 0.0);
	bc2 = cu_add_band(r_const2, PT_64BF, 0, 0.0);
	bnd = cu_add_band(r_allnd, PT_32BF, 1, -9999.0);
	for (y = 0; y < 6; y++)
	{
		for (x = 0; x < 6; x++)
		{
			/* 0.1 tests exact zero-variance rejection despite binary rounding. */
			CU_ASSERT_TRUE(rt_band_set_pixel(bc1, x, y, 0.1, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(bc2, x, y, 0.1, NULL));
		}
	}
	for (y = 0; y < 4; y++)
		for (x = 0; x < 4; x++)
			CU_ASSERT_TRUE(rt_band_set_pixel(bnd, x, y, -9999.0, NULL));

	/* Zero variance */
	CU_ASSERT_TRUE(rt_raster_correlate(r_const1, r_const2, 2, 0, 0, &res));
	CU_ASSERT_FALSE(res.has_result);
	CU_ASSERT_EQUAL(res.overlap_pixels, 36);

	/* Insufficient overlap (< 4 pixels) */
	CU_ASSERT_TRUE(rt_raster_correlate(r_tiny1, r_tiny2, 2, 0, 0, &res));
	CU_ASSERT_FALSE(res.has_result);
	CU_ASSERT_EQUAL(res.overlap_pixels, 2);

	/* Empty / NULL / all-NODATA */
	CU_ASSERT_TRUE(rt_raster_correlate(r_empty, r_const1, 2, 0, 0, &res));
	CU_ASSERT_FALSE(res.has_result);
	CU_ASSERT_EQUAL(res.overlap_pixels, 0);

	CU_ASSERT_TRUE(rt_raster_correlate(NULL, r_const1, 2, 0, 0, &res));
	CU_ASSERT_FALSE(res.has_result);
	CU_ASSERT_EQUAL(res.overlap_pixels, 0);

	CU_ASSERT_TRUE(rt_raster_correlate(r_allnd, r_const1, 2, 0, 0, &res));
	CU_ASSERT_FALSE(res.has_result);
	CU_ASSERT_EQUAL(res.overlap_pixels, 0);

	/* Error cases */
	CU_ASSERT_FALSE(rt_raster_correlate(r_const1, r_const2, 2, 0, 0, NULL));
	cu_error_msg_reset();
	CU_ASSERT_FALSE(rt_raster_correlate(r_const1, r_const2, -1, 0, 0, &res));
	cu_error_msg_reset();
	CU_ASSERT_FALSE(rt_raster_correlate(r_const1, r_const2, 1, 1, 0, &res));
	cu_error_msg_reset();
	CU_ASSERT_FALSE(rt_raster_correlate(r_const1, r_const2, 1, 0, 2, &res));
	cu_error_msg_reset();

	cu_free_raster(r_const1);
	cu_free_raster(r_const2);
	cu_free_raster(r_tiny1);
	cu_free_raster(r_tiny2);
	cu_free_raster(r_empty);
	cu_free_raster(r_allnd);
}

static void
test_correlate_large_offset_stability_and_multiband(void)
{
	rt_raster r1 = cu_corr_make_gaussian(16, 16, 7.0, 7.0, 5.0, 1e9, 1.0);
	rt_raster r2 = cu_corr_make_gaussian(16, 16, 7.0, 7.0, 5.0, 0.0, 0.0);
	rt_band b2;
	rt_correlate_result res;
	uint16_t y;
	uint16_t x;

	b2 = cu_add_band(r2, PT_64BF, 0, 0.0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(b2);
	for (y = 0; y < 16; y++)
	{
		for (x = 0; x < 16; x++)
		{
			double dx = (double)x - 9.0;
			double dy = (double)y - 6.0;
			double v = 1e9 + 2.0 * exp(-(dx * dx + dy * dy) / 5.0);

			CU_ASSERT_TRUE(rt_band_set_pixel(b2, x, y, v, NULL));
		}
	}

	/* Band 0 of r2 is constant zero -> no result; band 1 matches r1 band 0. */
	CU_ASSERT_TRUE(rt_raster_correlate(r1, r2, 4, 0, 0, &res));
	CU_ASSERT_FALSE(res.has_result);

	CU_ASSERT_TRUE(rt_raster_correlate(r1, r2, 4, 0, 1, &res));
	CU_ASSERT_TRUE(res.has_result);
	CU_ASSERT_DOUBLE_EQUAL(res.dx, 2.0, 1e-6);
	CU_ASSERT_DOUBLE_EQUAL(res.dy, -1.0, 1e-6);
	CU_ASSERT_DOUBLE_EQUAL(res.score, 1.0, 1e-6);

	/* Huge max_shift is safely clamped to overlap range. */
	CU_ASSERT_TRUE(rt_raster_correlate(r1, r2, 100000, 0, 1, &res));
	CU_ASSERT_TRUE(res.has_result);
	CU_ASSERT_DOUBLE_EQUAL(res.dx, 2.0, 1e-6);
	CU_ASSERT_DOUBLE_EQUAL(res.dy, -1.0, 1e-6);

	cu_free_raster(r1);
	cu_free_raster(r2);
}

static int corr_interrupt_calls = 0;

static void
corr_request_interrupt_on_eval(void)
{
	corr_interrupt_calls++;
	/* Calls 1-2 occur inside rt_band_read_samples(); 3-4 occur in correlation loops. */
	if (corr_interrupt_calls == 4)
		lwgeom_request_interrupt();
}

static void
test_correlate_interrupt(void)
{
	rt_raster r1 = cu_corr_make_gaussian(10, 10, 5.0, 5.0, 4.0, 0.0, 1.0);
	rt_raster r2 = cu_corr_make_gaussian(10, 10, 6.0, 5.0, 4.0, 0.0, 1.0);
	rt_correlate_result res;
	lwinterrupt_callback *prev;

	corr_interrupt_calls = 0;
	prev = lwgeom_register_interrupt_callback(corr_request_interrupt_on_eval);
	CU_ASSERT_FALSE(rt_raster_correlate(r1, r2, 2, 0, 0, &res));
	lwgeom_register_interrupt_callback(prev);
	CU_ASSERT_EQUAL(corr_interrupt_calls, 4);
	/* Interrupt flag must already be consumed by the first call. */
	CU_ASSERT_TRUE(rt_raster_correlate(r1, r2, 2, 0, 0, &res));
	CU_ASSERT_TRUE(res.has_result);
	lwgeom_cancel_interrupt();

	cu_free_raster(r1);
	cu_free_raster(r2);
}

static void
test_correlate_tie_break_and_extreme_scales(void)
{
	/* Periodic 4x2 self-correlation must choose (0, 0) with overlap 8 over (0, -1) with overlap 4. */
	{
		rt_raster r = rt_raster_new(4, 2);
		rt_band b = cu_add_band(r, PT_64BF, 0, 0.0);
		rt_correlate_result res;
		uint16_t x;
		uint16_t y;

		CU_ASSERT_PTR_NOT_NULL_FATAL(r);
		rt_raster_set_scale(r, 1.0, -1.0);
		for (y = 0; y < 2; y++)
			for (x = 0; x < 4; x++)
				CU_ASSERT_TRUE(rt_band_set_pixel(b, x, y, (x & 1U) ? 1.0 : 0.0, NULL));

		CU_ASSERT_TRUE(rt_raster_correlate(r, r, 1, 0, 0, &res));
		CU_ASSERT_TRUE(res.has_result);
		CU_ASSERT_DOUBLE_EQUAL(res.dx, 0.0, 1e-12);
		CU_ASSERT_DOUBLE_EQUAL(res.dy, 0.0, 1e-12);
		CU_ASSERT_DOUBLE_EQUAL(res.score, 1.0, 1e-12);
		CU_ASSERT_EQUAL(res.overlap_pixels, 8);
		cu_free_raster(r);
	}

	/* Extreme finite magnitudes (1e200 and 1e-200) must not overflow or underflow variance. */
	{
		double scales[2] = {1e200, 1e-200};
		int s;

		for (s = 0; s < 2; s++)
		{
			rt_raster r = rt_raster_new(4, 1);
			rt_band b = cu_add_band(r, PT_64BF, 0, 0.0);
			rt_correlate_result res;

			CU_ASSERT_PTR_NOT_NULL_FATAL(r);
			rt_raster_set_scale(r, 1.0, -1.0);
			CU_ASSERT_TRUE(rt_band_set_pixel(b, 0, 0, 0.0, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b, 1, 0, scales[s], NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b, 2, 0, 0.0, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b, 3, 0, scales[s], NULL));

			CU_ASSERT_TRUE(rt_raster_correlate(r, r, 0, 0, 0, &res));
			CU_ASSERT_TRUE(res.has_result);
			CU_ASSERT_DOUBLE_EQUAL(res.dx, 0.0, 1e-12);
			CU_ASSERT_DOUBLE_EQUAL(res.dy, 0.0, 1e-12);
			CU_ASSERT_DOUBLE_EQUAL(res.score, 1.0, 1e-12);
			CU_ASSERT_EQUAL(res.overlap_pixels, 4);
			cu_free_raster(r);
		}
	}

	/* Opposite-sign finite 64BF values whose raw difference overflows double (2e308 > DBL_MAX). */
	{
		int masked;

		for (masked = 0; masked < 2; masked++)
		{
			uint16_t width = masked ? 6 : 5;
			uint16_t off = masked ? 1 : 0;
			rt_raster r = rt_raster_new(width, 1);
			rt_band b = cu_add_band(r, PT_64BF, masked, masked ? -9999.0 : 0.0);
			int32_t max_shift;

			CU_ASSERT_PTR_NOT_NULL_FATAL(r);
			rt_raster_set_scale(r, 1.0, -1.0);
			if (masked)
				CU_ASSERT_TRUE(rt_band_set_pixel(b, 0, 0, -9999.0, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b, off + 0, 0, -1e308, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b, off + 1, 0, 0.0, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b, off + 2, 0, 0.0, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b, off + 3, 0, 0.0, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b, off + 4, 0, 1e308, NULL));

			for (max_shift = 0; max_shift <= 1; max_shift++)
			{
				rt_correlate_result res;

				CU_ASSERT_TRUE(rt_raster_correlate(r, r, max_shift, 0, 0, &res));
				CU_ASSERT_TRUE(res.has_result);
				CU_ASSERT_DOUBLE_EQUAL(res.dx, 0.0, 1e-12);
				CU_ASSERT_DOUBLE_EQUAL(res.dy, 0.0, 1e-12);
				CU_ASSERT_DOUBLE_EQUAL(res.score, 1.0, 1e-12);
				CU_ASSERT_EQUAL(res.overlap_pixels, 5);
			}
			cu_free_raster(r);
		}
	}
}

/*
 * Exact reference brute-force NCC oracle used to verify FFT equivalence.
 * Mirrors two-pass anchor-shifted evaluation with half-scale overflow guard
 * and identical tie-breaking + parabolic refinement.
 */
static void
cu_corr_ref_accum(double val, double anchor, int *half_scale, double *max_abs, double *sum)
{
	double d = *half_scale ? (0.5 * val - 0.5 * anchor) : (val - anchor);
	double ad;

	if (!isfinite(d))
	{
		*half_scale = 1;
		*max_abs *= 0.5;
		d = 0.5 * val - 0.5 * anchor;
	}
	ad = fabs(d);
	if (ad > *max_abs)
	{
		if (*max_abs > 0.0)
			*sum *= *max_abs / ad;
		*max_abs = ad;
	}
	if (*max_abs > 0.0)
		*sum += d / *max_abs;
}

static int
cu_corr_ref_eval(rt_band b1, rt_band b2, int64_t sx, int64_t sy, double *score_out, int64_t *overlap_out)
{
	int64_t w1 = rt_band_get_width(b1);
	int64_t h1 = rt_band_get_height(b1);
	int64_t w2 = rt_band_get_width(b2);
	int64_t h2 = rt_band_get_height(b2);
	int64_t x1_start = (-sx > 0) ? -sx : 0;
	int64_t x1_end = (w2 - sx < w1) ? (w2 - sx) : w1;
	int64_t y1_start = (-sy > 0) ? -sy : 0;
	int64_t y1_end = (h2 - sy < h1) ? (h2 - sy) : h1;
	int64_t y1;
	int64_t x1;
	int64_t n = 0;
	int has_first = 0;
	int any_diff_a = 0;
	int any_diff_b = 0;
	int half_a = 0;
	int half_b = 0;
	double a0 = 0.0;
	double b0 = 0.0;
	double max_a = 0.0;
	double max_b = 0.0;
	double sum_a = 0.0;
	double sum_b = 0.0;
	double mean_a;
	double mean_b;
	double s_aa = 0.0;
	double s_bb = 0.0;
	double s_ab = 0.0;
	double denom;
	double score;

	*overlap_out = 0;
	if (x1_start >= x1_end || y1_start >= y1_end)
		return 0;

	for (y1 = y1_start; y1 < y1_end; y1++)
	{
		for (x1 = x1_start; x1 < x1_end; x1++)
		{
			double a = 0.0;
			double b = 0.0;
			bool nd1 = false;
			bool nd2 = false;

			rt_band_get_pixel(b1, (int)x1, (int)y1, &a, &nd1);
			rt_band_get_pixel(b2, (int)(x1 + sx), (int)(y1 + sy), &b, &nd2);
			if (nd1 || nd2 || !isfinite(a) || !isfinite(b))
				continue;
			if (!has_first)
			{
				a0 = a;
				b0 = b;
				has_first = 1;
				n++;
				continue;
			}
			if (a != a0)
				any_diff_a = 1;
			if (b != b0)
				any_diff_b = 1;
			cu_corr_ref_accum(a, a0, &half_a, &max_a, &sum_a);
			cu_corr_ref_accum(b, b0, &half_b, &max_b, &sum_b);
			n++;
		}
	}

	*overlap_out = n;
	if (n < 4 || !any_diff_a || !any_diff_b || max_a <= 0.0 || max_b <= 0.0)
		return 0;

	mean_a = sum_a / (double)n;
	mean_b = sum_b / (double)n;

	{
		double inv_a = (max_a >= 1e-300 && max_a <= 1e300) ? (1.0 / max_a) : 0.0;
		double inv_b = (max_b >= 1e-300 && max_b <= 1e300) ? (1.0 / max_b) : 0.0;

		for (y1 = y1_start; y1 < y1_end; y1++)
		{
			for (x1 = x1_start; x1 < x1_end; x1++)
			{
				double a = 0.0;
				double b = 0.0;
				bool nd1 = false;
				bool nd2 = false;
				double raw_a;
				double raw_b;
				double da;
				double db;

				rt_band_get_pixel(b1, (int)x1, (int)y1, &a, &nd1);
				rt_band_get_pixel(b2, (int)(x1 + sx), (int)(y1 + sy), &b, &nd2);
				if (nd1 || nd2 || !isfinite(a) || !isfinite(b))
					continue;
				raw_a = half_a ? (0.5 * a - 0.5 * a0) : (a - a0);
				raw_b = half_b ? (0.5 * b - 0.5 * b0) : (b - b0);
				da = ((inv_a > 0.0) ? (raw_a * inv_a) : (raw_a / max_a)) - mean_a;
				db = ((inv_b > 0.0) ? (raw_b * inv_b) : (raw_b / max_b)) - mean_b;
				s_aa += da * da;
				s_bb += db * db;
				s_ab += da * db;
			}
		}
	}

	if (s_aa <= 0.0 || s_bb <= 0.0)
		return 0;
	{
		double prod = s_aa * s_bb;
		denom = (isfinite(prod) && prod > 0.0) ? sqrt(prod) : (sqrt(s_aa) * sqrt(s_bb));
	}
	score = s_ab / denom;
	if (score > 1.0)
		score = 1.0;
	else if (score < -1.0)
		score = -1.0;
	*score_out = (score == 0.0) ? 0.0 : score;
	return 1;
}

static void
cu_corr_ref_parabola(double s_neg, double s0, double s_pos, double *offset_out, double *delta_out)
{
	double denom = s_neg - 2.0 * s0 + s_pos;
	double offset;
	double delta;

	*offset_out = 0.0;
	*delta_out = 0.0;
	if (!isfinite(denom) || denom >= 0.0)
		return;
	offset = 0.5 * (s_neg - s_pos) / denom;
	if (offset > 0.5)
		offset = 0.5;
	else if (offset < -0.5)
		offset = -0.5;
	delta = 0.5 * (s_pos - s_neg) * offset + 0.5 * denom * offset * offset;
	if (delta < 0.0)
		delta = 0.0;
	*offset_out = offset;
	*delta_out = delta;
}

static void
cu_corr_ref_run(rt_raster r1, rt_raster r2, int32_t max_shift, rt_correlate_result *out)
{
	rt_band b1 = rt_raster_get_band(r1, 0);
	rt_band b2 = rt_raster_get_band(r2, 0);
	int64_t w1 = rt_band_get_width(b1);
	int64_t h1 = rt_band_get_height(b1);
	int64_t w2 = rt_band_get_width(b2);
	int64_t h2 = rt_band_get_height(b2);
	int64_t sx_min = (-(int64_t)max_shift > -(w1 - 1)) ? -(int64_t)max_shift : -(w1 - 1);
	int64_t sx_max = ((int64_t)max_shift < (w2 - 1)) ? (int64_t)max_shift : (w2 - 1);
	int64_t sy_min = (-(int64_t)max_shift > -(h1 - 1)) ? -(int64_t)max_shift : -(h1 - 1);
	int64_t sy_max = ((int64_t)max_shift < (h2 - 1)) ? (int64_t)max_shift : (h2 - 1);
	int64_t sx;
	int64_t sy;
	int has_best = 0;
	int64_t best_sx = 0;
	int64_t best_sy = 0;
	int64_t best_ov = 0;
	int64_t max_ov = 0;
	double best_score = -2.0;
	double off_x = 0.0;
	double off_y = 0.0;
	double delta_x = 0.0;
	double delta_y = 0.0;

	out->dx = 0.0;
	out->dy = 0.0;
	out->score = 0.0;
	out->overlap_pixels = 0;
	out->has_result = false;

	for (sy = sy_min; sy <= sy_max; sy++)
	{
		for (sx = sx_min; sx <= sx_max; sx++)
		{
			double sc = 0.0;
			int64_t ov = 0;
			int ok = cu_corr_ref_eval(b1, b2, sx, sy, &sc, &ov);

			if (ov > max_ov)
				max_ov = ov;
			if (!ok)
				continue;
			if (!has_best || sc > best_score ||
			    (sc == best_score &&
			     (ov > best_ov ||
			      (ov == best_ov && (sx * sx + sy * sy) < (best_sx * best_sx + best_sy * best_sy)))))
			{
				has_best = 1;
				best_score = sc;
				best_sx = sx;
				best_sy = sy;
				best_ov = ov;
			}
		}
	}

	if (!has_best)
	{
		out->overlap_pixels = max_ov;
		return;
	}

	if (best_score < 1.0 - 1e-12 && best_sx > sx_min && best_sx < sx_max)
	{
		double sn = 0.0;
		double sp = 0.0;
		int64_t ov = 0;
		if (cu_corr_ref_eval(b1, b2, best_sx - 1, best_sy, &sn, &ov) &&
		    cu_corr_ref_eval(b1, b2, best_sx + 1, best_sy, &sp, &ov))
			cu_corr_ref_parabola(sn, best_score, sp, &off_x, &delta_x);
	}
	if (best_score < 1.0 - 1e-12 && best_sy > sy_min && best_sy < sy_max)
	{
		double sn = 0.0;
		double sp = 0.0;
		int64_t ov = 0;
		if (cu_corr_ref_eval(b1, b2, best_sx, best_sy - 1, &sn, &ov) &&
		    cu_corr_ref_eval(b1, b2, best_sx, best_sy + 1, &sp, &ov))
			cu_corr_ref_parabola(sn, best_score, sp, &off_y, &delta_y);
	}

	out->dx = (double)best_sx + off_x;
	out->dy = (double)best_sy + off_y;
	out->score = best_score + delta_x + delta_y;
	if (out->score > 1.0)
		out->score = 1.0;
	else if (out->score < -1.0)
		out->score = -1.0;
	out->overlap_pixels = best_ov;
	out->has_result = true;
}

static void
cu_corr_assert_equiv(rt_raster r1, rt_raster r2, int32_t max_shift, double tol)
{
	rt_correlate_result got;
	rt_correlate_result exp_res;

	CU_ASSERT_TRUE(rt_raster_correlate(r1, r2, max_shift, 0, 0, &got));
	cu_corr_ref_run(r1, r2, max_shift, &exp_res);
	CU_ASSERT_EQUAL(got.has_result, exp_res.has_result);
	CU_ASSERT_EQUAL(got.overlap_pixels, exp_res.overlap_pixels);
	if (exp_res.has_result)
	{
		CU_ASSERT_DOUBLE_EQUAL(got.dx, exp_res.dx, tol);
		CU_ASSERT_DOUBLE_EQUAL(got.dy, exp_res.dy, tol);
		CU_ASSERT_DOUBLE_EQUAL(got.score, exp_res.score, tol);
	}
}

static uint32_t
cu_corr_lcg(uint32_t *state)
{
	*state = (*state * 1664525U) + 1013904223U;
	return *state;
}

static double
cu_corr_tex(double x, double y)
{
	return sin(x * 0.27) * cos(y * 0.31) + 0.5 * sin((x + y) * 0.19) +
	       0.3 * exp(-((x - 9.0) * (x - 9.0) + (y - 7.0) * (y - 7.0)) / 18.0);
}

static void
test_correlate_fft_equivalence(void)
{
	uint32_t seed = 42U;
	uint16_t x;
	uint16_t y;

	/* 1. Non-power-of-2 unmasked & masked (random holes + border cutout) */
	{
		rt_raster r1 = rt_raster_new(29, 23);
		rt_raster r2 = rt_raster_new(29, 23);
		rt_band b1 = cu_add_band(r1, PT_64BF, 0, 0.0);
		rt_band b2 = cu_add_band(r2, PT_64BF, 0, 0.0);

		for (y = 0; y < 23; y++)
		{
			for (x = 0; x < 29; x++)
			{
				CU_ASSERT_TRUE(rt_band_set_pixel(b1, x, y, cu_corr_tex((double)x, (double)y), NULL));
				CU_ASSERT_TRUE(
				    rt_band_set_pixel(b2, x, y, cu_corr_tex((double)x - 4.0, (double)y + 3.0), NULL));
			}
		}
		cu_corr_assert_equiv(r1, r2, 6, 1e-9);
		cu_free_raster(r1);
		cu_free_raster(r2);
	}

	{
		rt_raster r1 = rt_raster_new(27, 19);
		rt_raster r2 = rt_raster_new(27, 19);
		rt_band b1 = cu_add_band(r1, PT_64BF, 1, -9999.0);
		rt_band b2 = cu_add_band(r2, PT_64BF, 1, -9999.0);

		for (y = 0; y < 19; y++)
		{
			for (x = 0; x < 27; x++)
			{
				int hole1 = (x < 2 || y == 0 || (cu_corr_lcg(&seed) % 5U) == 0U);
				int hole2 = (x > 24 || (cu_corr_lcg(&seed) % 6U) == 0U);
				double v1 = hole1 ? -9999.0 : cu_corr_tex((double)x, (double)y);
				double v2 =
				    hole2 ? -9999.0 : (3.0 + 2.0 * cu_corr_tex((double)x - 3.0, (double)y - 2.0));

				CU_ASSERT_TRUE(rt_band_set_pixel(b1, x, y, v1, NULL));
				CU_ASSERT_TRUE(rt_band_set_pixel(b2, x, y, v2, NULL));
			}
		}
		/* Sparse non-finite entries in masked FFT path */
		CU_ASSERT_TRUE(rt_band_set_pixel(b1, 10, 8, NAN, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b2, 12, 9, INFINITY, NULL));
		cu_corr_assert_equiv(r1, r2, 5, 1e-9);
		cu_free_raster(r1);
		cu_free_raster(r2);
	}

	/* 2. Rectangular different-sized rasters (unmasked and masked) */
	{
		rt_raster r1 = rt_raster_new(31, 17);
		rt_raster r2 = rt_raster_new(19, 25);
		rt_band b1 = cu_add_band(r1, PT_64BF, 1, -9999.0);
		rt_band b2 = cu_add_band(r2, PT_64BF, 0, 0.0);

		for (y = 0; y < 17; y++)
			for (x = 0; x < 31; x++)
				CU_ASSERT_TRUE(rt_band_set_pixel(b1, x, y, cu_corr_tex((double)x, (double)y), NULL));
		for (y = 0; y < 25; y++)
			for (x = 0; x < 19; x++)
				CU_ASSERT_TRUE(
				    rt_band_set_pixel(b2, x, y, cu_corr_tex((double)x + 3.0, (double)y - 2.0), NULL));
		cu_corr_assert_equiv(r1, r2, 6, 1e-9);

		/* Add sparse NODATA to trigger Padfield masked path on different sizes. */
		CU_ASSERT_TRUE(rt_band_set_pixel(b1, 5, 4, -9999.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b1, 14, 9, -9999.0, NULL));
		cu_corr_assert_equiv(r1, r2, 6, 1e-9);
		cu_free_raster(r1);
		cu_free_raster(r2);
	}

	/* 3. Extreme magnitudes (1e200, 1e-200, +/-1e308, huge DC offset 1e9) over FFT path (max_shift=4) */
	{
		double scales[4] = {1e200, 1e-200, 1.0, 1e-3};
		double offsets[4] = {0.0, 0.0, 1e9, 0.0};
		int c;

		for (c = 0; c < 4; c++)
		{
			rt_raster r1 = rt_raster_new(21, 19);
			rt_raster r2 = rt_raster_new(21, 19);
			rt_band b1 = cu_add_band(r1, PT_64BF, c == 3, c == 3 ? -9999.0 : 0.0);
			rt_band b2 = cu_add_band(r2, PT_64BF, c == 3, c == 3 ? -9999.0 : 0.0);

			for (y = 0; y < 19; y++)
			{
				for (x = 0; x < 21; x++)
				{
					double v1 = offsets[c] + scales[c] * cu_corr_tex((double)x, (double)y);
					double v2 =
					    offsets[c] + scales[c] * cu_corr_tex((double)x - 2.0, (double)y + 1.0);

					CU_ASSERT_TRUE(rt_band_set_pixel(b1, x, y, v1, NULL));
					CU_ASSERT_TRUE(rt_band_set_pixel(b2, x, y, v2, NULL));
				}
			}
			if (c == 3)
			{
				CU_ASSERT_TRUE(rt_band_set_pixel(b1, 0, 0, -9999.0, NULL));
				CU_ASSERT_TRUE(rt_band_set_pixel(b2, 20, 18, -9999.0, NULL));
			}
			cu_corr_assert_equiv(r1, r2, 4, 1e-9);
			cu_free_raster(r1);
			cu_free_raster(r2);
		}
	}

	/* +/-1e308 overflow guard over FFT path (unmasked and masked) */
	{
		int masked;

		for (masked = 0; masked < 2; masked++)
		{
			rt_raster r1 = rt_raster_new(16, 12);
			rt_raster r2 = rt_raster_new(16, 12);
			rt_band b1 = cu_add_band(r1, PT_64BF, masked, masked ? -9999.0 : 0.0);
			rt_band b2 = cu_add_band(r2, PT_64BF, masked, masked ? -9999.0 : 0.0);

			for (y = 0; y < 12; y++)
			{
				for (x = 0; x < 16; x++)
				{
					double t1 = cu_corr_tex((double)x, (double)y) > 0.0 ? 1e308 : -1e308;
					double t2 =
					    cu_corr_tex((double)x - 2.0, (double)y - 1.0) > 0.0 ? 1e308 : -1e308;

					CU_ASSERT_TRUE(rt_band_set_pixel(b1, x, y, t1, NULL));
					CU_ASSERT_TRUE(rt_band_set_pixel(b2, x, y, t2, NULL));
				}
			}
			if (masked)
				CU_ASSERT_TRUE(rt_band_set_pixel(b1, 3, 2, -9999.0, NULL));
			cu_corr_assert_equiv(r1, r2, 4, 1e-9);
			cu_free_raster(r1);
			cu_free_raster(r2);
		}
	}

	/* 4. Constant band & outlier pixel & periodic tie-break over FFT path */
	{
		rt_raster rc1 = rt_raster_new(16, 16);
		rt_raster rc2 = rt_raster_new(16, 16);
		rt_band bc1 = cu_add_band(rc1, PT_64BF, 1, -9999.0);
		rt_band bc2 = cu_add_band(rc2, PT_64BF, 1, -9999.0);

		for (y = 0; y < 16; y++)
		{
			for (x = 0; x < 16; x++)
			{
				CU_ASSERT_TRUE(rt_band_set_pixel(bc1, x, y, 0.25, NULL));
				CU_ASSERT_TRUE(rt_band_set_pixel(bc2, x, y, 0.75, NULL));
			}
		}
		cu_corr_assert_equiv(rc1, rc2, 4, 1e-9);
		CU_ASSERT_TRUE(rt_band_set_pixel(bc1, 0, 0, -9999.0, NULL));
		cu_corr_assert_equiv(rc1, rc2, 4, 1e-9);
		cu_free_raster(rc1);
		cu_free_raster(rc2);
	}

	/* Constant patch inside larger image with outlier pixel */
	{
		rt_raster ro1 = rt_raster_new(18, 18);
		rt_raster ro2 = rt_raster_new(18, 18);
		rt_band bo1 = cu_add_band(ro1, PT_64BF, 0, 0.0);
		rt_band bo2 = cu_add_band(ro2, PT_64BF, 0, 0.0);

		for (y = 0; y < 18; y++)
		{
			for (x = 0; x < 18; x++)
			{
				CU_ASSERT_TRUE(rt_band_set_pixel(bo1, x, y, cu_corr_tex((double)x, (double)y), NULL));
				CU_ASSERT_TRUE(
				    rt_band_set_pixel(bo2, x, y, cu_corr_tex((double)x - 2.0, (double)y + 2.0), NULL));
			}
		}
		CU_ASSERT_TRUE(rt_band_set_pixel(bo1, 6, 6, 1e4, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(bo2, 8, 4, 1e4, NULL));
		cu_corr_assert_equiv(ro1, ro2, 4, 1e-9);
		cu_free_raster(ro1);
		cu_free_raster(ro2);
	}

	/* Periodic tie-break over FFT path (must pick (0, 0) with largest overlap). */
	{
		rt_raster rp = rt_raster_new(20, 20);
		rt_band bp = cu_add_band(rp, PT_64BF, 0, 0.0);

		for (y = 0; y < 20; y++)
			for (x = 0; x < 20; x++)
				CU_ASSERT_TRUE(rt_band_set_pixel(bp, x, y, ((x + y) & 1U) ? 1.0 : -1.0, NULL));
		cu_corr_assert_equiv(rp, rp, 5, 1e-9);
		cu_free_raster(rp);
	}

	/*
	 * Excluded-outlier regression (unmasked and masked): an excluded 1e10
	 * outlier dwarfs global max_abs so the true score == 1.0 overlap falls
	 * below FFT var_eps, while non-excluded shifts pass var_eps with a lower
	 * score. Exact verification of low-variance shifts must still find (4, 4).
	 */
	{
		int masked;

		for (masked = 0; masked < 2; masked++)
		{
			rt_raster ro1 = rt_raster_new(16, 16);
			rt_raster ro2 = rt_raster_new(16, 16);
			rt_band bo1 = cu_add_band(ro1, PT_64BF, masked, masked ? -9999.0 : 0.0);
			rt_band bo2 = cu_add_band(ro2, PT_64BF, masked, masked ? -9999.0 : 0.0);
			rt_correlate_result res;

			for (y = 0; y < 16; y++)
			{
				for (x = 0; x < 16; x++)
				{
					double v1 = (x < 3 && y < 3) ? cu_corr_tex((double)x, (double)y) : 0.0;
					double v2 = (x >= 4 && x < 7 && y >= 4 && y < 7)
							? cu_corr_tex((double)(x - 4), (double)(y - 4))
							: 0.0;

					CU_ASSERT_TRUE(rt_band_set_pixel(bo1, x, y, v1, NULL));
					CU_ASSERT_TRUE(rt_band_set_pixel(bo2, x, y, v2, NULL));
				}
			}
			CU_ASSERT_TRUE(rt_band_set_pixel(bo1, 15, 15, 1e10, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(bo2, 0, 0, 1e10, NULL));
			if (masked)
				CU_ASSERT_TRUE(rt_band_set_pixel(bo1, 0, 15, -9999.0, NULL));

			cu_corr_assert_equiv(ro1, ro2, 6, 1e-9);
			CU_ASSERT_TRUE(rt_raster_correlate(ro1, ro2, 6, 0, 0, &res));
			CU_ASSERT_TRUE(res.has_result);
			CU_ASSERT_DOUBLE_EQUAL(res.dx, 4.0, 1e-12);
			CU_ASSERT_DOUBLE_EQUAL(res.dy, 4.0, 1e-12);
			CU_ASSERT_DOUBLE_EQUAL(res.score, 1.0, 1e-12);

			cu_free_raster(ro1);
			cu_free_raster(ro2);
		}
	}

	/*
	 * Near-unity top-32 eviction regression: >32 higher-overlap periodic
	 * shifts include a tiny perturbation at x2=16 (score ~ 1 - 1e-11), while
	 * (dx=17, dy=0) excludes x2=16 for an exact score == 1.0 match.
	 */
	{
		rt_raster rn1 = rt_raster_new(80, 80);
		rt_raster rn2 = rt_raster_new(80, 80);
		rt_band bn1 = cu_add_band(rn1, PT_64BF, 0, 0.0);
		rt_band bn2 = cu_add_band(rn2, PT_64BF, 0, 0.0);
		rt_correlate_result res;

		for (y = 0; y < 80; y++)
		{
			for (x = 0; x < 80; x++)
			{
				double v1 = (x & 1U) ? 1.0 : 0.0;
				double v2 = (((int)x - 17) & 1) ? 1.0 : 0.0;

				if (x == 16)
					v2 += (y & 1U) ? 1e-5 : -1e-5;
				CU_ASSERT_TRUE(rt_band_set_pixel(bn1, x, y, v1, NULL));
				CU_ASSERT_TRUE(rt_band_set_pixel(bn2, x, y, v2, NULL));
			}
		}

		CU_ASSERT_TRUE(rt_raster_correlate(rn1, rn2, 18, 0, 0, &res));
		CU_ASSERT_TRUE(res.has_result);
		CU_ASSERT_DOUBLE_EQUAL(res.dx, 17.0, 1e-12);
		CU_ASSERT_DOUBLE_EQUAL(res.dy, 0.0, 1e-12);
		CU_ASSERT_DOUBLE_EQUAL(res.score, 1.0, 1e-12);
		CU_ASSERT_EQUAL(res.overlap_pixels, 63 * 80);

		cu_free_raster(rn1);
		cu_free_raster(rn2);
	}

	/*
	 * Moderate-outlier condition-number regression (unmasked and masked):
	 * B[0]=20000 inflates global FFT energy while keeping local overlap
	 * variance above var_eps; B[95]=1.00001 perturbs lower shifts so only
	 * dx=96 achieves exact score == 1.0. FFT error bound must route dx=96
	 * to exact verification instead of letting rounding evict it from top-32.
	 */
	{
		int masked;

		for (masked = 0; masked < 2; masked++)
		{
			uint16_t width = masked ? 129 : 128;
			rt_raster rc1 = rt_raster_new(width, 1);
			rt_raster rc2 = rt_raster_new(width, 1);
			rt_band bc1 = cu_add_band(rc1, PT_64BF, masked, masked ? -9999.0 : 0.0);
			rt_band bc2 = cu_add_band(rc2, PT_64BF, masked, masked ? -9999.0 : 0.0);
			rt_correlate_result res;

			for (x = 0; x < 128; x++)
			{
				double v = (x & 1U) ? 1.0 : 0.0;

				CU_ASSERT_TRUE(rt_band_set_pixel(bc1, x, 0, v, NULL));
				CU_ASSERT_TRUE(rt_band_set_pixel(bc2, x, 0, v, NULL));
			}
			CU_ASSERT_TRUE(rt_band_set_pixel(bc2, 0, 0, 20000.0, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(bc2, 95, 0, 1.00001, NULL));
			if (masked)
			{
				CU_ASSERT_TRUE(rt_band_set_pixel(bc1, 128, 0, -9999.0, NULL));
				CU_ASSERT_TRUE(rt_band_set_pixel(bc2, 128, 0, -9999.0, NULL));
			}

			cu_corr_assert_equiv(rc1, rc2, 96, 1e-9);
			CU_ASSERT_TRUE(rt_raster_correlate(rc1, rc2, 96, 0, 0, &res));
			CU_ASSERT_TRUE(res.has_result);
			CU_ASSERT_DOUBLE_EQUAL(res.dx, 96.0, 1e-12);
			CU_ASSERT_DOUBLE_EQUAL(res.dy, 0.0, 1e-12);
			CU_ASSERT_DOUBLE_EQUAL(res.score, 1.0, 1e-12);
			CU_ASSERT_EQUAL(res.overlap_pixels, 32);

			cu_free_raster(rc1);
			cu_free_raster(rc2);
		}
	}

	/*
	 * Large-width prefix-sum error-bound regression (unmasked):
	 * A[i] = i % 2 vs B[i] = 1024 + 4096 * (i % 2) with B[0] = 8388608,
	 * B[1] = 0, B[16381] = 5117 over width 49152 and max_shift = 16382.
	 * Only dx = 16382 excludes B[16381] for exact score == 1.0; two-phase
	 * branch-and-bound with prefix-sum accumulation error term must find it.
	 */
	{
		rt_raster rw1 = rt_raster_new(49152, 1);
		rt_raster rw2 = rt_raster_new(49152, 1);
		rt_band bw1 = cu_add_band(rw1, PT_64BF, 0, 0.0);
		rt_band bw2 = cu_add_band(rw2, PT_64BF, 0, 0.0);
		rt_correlate_result res;

		for (x = 0; x < 49152; x++)
		{
			CU_ASSERT_TRUE(rt_band_set_pixel(bw1, x, 0, (x & 1U) ? 1.0 : 0.0, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(bw2, x, 0, (x & 1U) ? 5120.0 : 1024.0, NULL));
		}
		CU_ASSERT_TRUE(rt_band_set_pixel(bw2, 0, 0, 8388608.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(bw2, 1, 0, 0.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(bw2, 16381, 0, 5117.0, NULL));

		CU_ASSERT_TRUE(rt_raster_correlate(rw1, rw2, 16382, 0, 0, &res));
		CU_ASSERT_TRUE(res.has_result);
		CU_ASSERT_DOUBLE_EQUAL(res.dx, 16382.0, 1e-12);
		CU_ASSERT_DOUBLE_EQUAL(res.dy, 0.0, 1e-12);
		CU_ASSERT_DOUBLE_EQUAL(res.score, 1.0, 1e-12);
		CU_ASSERT_EQUAL(res.overlap_pixels, 32770);

		cu_free_raster(rw1);
		cu_free_raster(rw2);
	}

	/* 5. Subpixel shift & exact integer match over FFT path */
	{
		rt_raster r1 = cu_corr_make_gaussian(24, 24, 12.0, 12.0, 8.0, 0.0, 1.0);
		rt_raster r2 = cu_corr_make_gaussian(24, 24, 15.5, 9.75, 8.0, 2.0, 3.0);
		rt_raster r3 = cu_corr_make_gaussian(24, 24, 16.0, 9.0, 8.0, -5.0, 1.5);
		rt_correlate_result res;

		cu_corr_assert_equiv(r1, r2, 6, 1e-9);
		cu_corr_assert_equiv(r1, r3, 6, 1e-9);

		CU_ASSERT_TRUE(rt_raster_correlate(r1, r3, 6, 0, 0, &res));
		CU_ASSERT_TRUE(res.has_result);
		CU_ASSERT_DOUBLE_EQUAL(res.dx, 4.0, 1e-12);
		CU_ASSERT_DOUBLE_EQUAL(res.dy, -3.0, 1e-12);
		CU_ASSERT_DOUBLE_EQUAL(res.score, 1.0, 1e-12);

		cu_free_raster(r1);
		cu_free_raster(r2);
		cu_free_raster(r3);
	}
}

static int corr_fft_interrupt_calls = 0;

static void
corr_request_interrupt_on_fft(void)
{
	corr_fft_interrupt_calls++;
	if (corr_fft_interrupt_calls == 8)
		lwgeom_request_interrupt();
}

static void
test_correlate_fft_interrupt(void)
{
	rt_raster r1 = cu_corr_make_gaussian(40, 40, 20.0, 20.0, 12.0, 0.0, 1.0);
	rt_raster r2 = cu_corr_make_gaussian(40, 40, 23.0, 18.0, 12.0, 0.0, 1.0);
	rt_correlate_result res;
	lwinterrupt_callback *prev;

	corr_fft_interrupt_calls = 0;
	prev = lwgeom_register_interrupt_callback(corr_request_interrupt_on_fft);
	CU_ASSERT_FALSE(rt_raster_correlate(r1, r2, 6, 0, 0, &res));
	lwgeom_register_interrupt_callback(prev);
	CU_ASSERT_TRUE(corr_fft_interrupt_calls >= 8);
	lwgeom_cancel_interrupt();

	/* Subsequent un-interrupted call succeeds. */
	CU_ASSERT_TRUE(rt_raster_correlate(r1, r2, 6, 0, 0, &res));
	CU_ASSERT_TRUE(res.has_result);
	CU_ASSERT_DOUBLE_EQUAL(res.dx, 3.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(res.dy, -2.0, 1e-12);

	cu_free_raster(r1);
	cu_free_raster(r2);
}

void correlate_suite_setup(void);
void
correlate_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("correlate", NULL, NULL);
	PG_ADD_TEST(suite, test_correlate_exact_integer_shift);
	PG_ADD_TEST(suite, test_correlate_subpixel_shift);
	PG_ADD_TEST(suite, test_correlate_zero_shift_and_negative);
	PG_ADD_TEST(suite, test_correlate_nodata_and_nonfinite_masking);
	PG_ADD_TEST(suite, test_correlate_degenerate_and_errors);
	PG_ADD_TEST(suite, test_correlate_large_offset_stability_and_multiband);
	PG_ADD_TEST(suite, test_correlate_interrupt);
	PG_ADD_TEST(suite, test_correlate_tie_break_and_extreme_scales);
	PG_ADD_TEST(suite, test_correlate_fft_equivalence);
	PG_ADD_TEST(suite, test_correlate_fft_interrupt);
}

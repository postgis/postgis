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

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "CUnit/Basic.h"
#include "cu_tester.h"
#include "librtcore_internal.h"

static int
rn_cmp_double(const void *pa, const void *pb)
{
	double a = *(const double *)pa;
	double b = *(const double *)pb;
	return (a > b) - (a < b);
}

static double
rn_sorted_median(const double *vals, size_t n)
{
	size_t mid = n / 2;
	return n % 2 ? vals[mid] : 0.5 * vals[mid - 1] + 0.5 * vals[mid];
}

static void
rn_check_median_mad(const double *vals, size_t n)
{
	double *scratch = malloc(n * sizeof(*scratch));
	double med = -123.25, mad = -123.25, med_only = -123.25;
	double expected_med, expected_mad;

	CU_ASSERT_PTR_NOT_NULL_FATAL(scratch);
	memcpy(scratch, vals, n * sizeof(*scratch));
	qsort(scratch, n, sizeof(*scratch), rn_cmp_double);
	expected_med = rn_sorted_median(scratch, n);
	for (size_t i = 0; i < n; i++)
		scratch[i] = fabs(vals[i] - expected_med);
	qsort(scratch, n, sizeof(*scratch), rn_cmp_double);
	expected_mad = rn_sorted_median(scratch, n);

	CU_ASSERT_TRUE(rt_radnorm_median_mad(vals, n, scratch, &med, &mad));
	CU_ASSERT_TRUE(rt_radnorm_median_mad(vals, n, scratch, &med_only, NULL));
	free(scratch);

	CU_ASSERT_DOUBLE_EQUAL(med, expected_med, 0.0);
	CU_ASSERT_DOUBLE_EQUAL(mad, expected_mad, 0.0);
	CU_ASSERT_DOUBLE_EQUAL(med_only, expected_med, 0.0);
}

static void
test_radnorm_median_mad(void)
{
	double vals[1025];
	double adv[2049];
	const size_t n = sizeof(vals) / sizeof(*vals);
	const size_t adv_n = sizeof(adv) / sizeof(*adv);

	rn_check_median_mad((const double[]){7}, 1);
	rn_check_median_mad((const double[]){9, -3}, 2);
	rn_check_median_mad((const double[]){5, -7, 1, 0, 1}, 5);
	rn_check_median_mad((const double[]){8, -3, 1, 13, 20, 10}, 6);

	/* Extreme finite values. */
	rn_check_median_mad((const double[]){DBL_MAX}, 1);
	rn_check_median_mad((const double[]){-DBL_MAX}, 1);
	rn_check_median_mad((const double[]){DBL_TRUE_MIN}, 1);
	rn_check_median_mad((const double[]){0.0}, 1);
	rn_check_median_mad((const double[]){DBL_MAX, -DBL_MAX}, 2);
	rn_check_median_mad((const double[]){DBL_TRUE_MIN, 2.0 * DBL_TRUE_MIN}, 2);
	rn_check_median_mad((const double[]){DBL_MAX, 0.0, -DBL_MAX, 0.0, DBL_TRUE_MIN}, 5);

	for (size_t i = 0; i < n; i++)
		vals[i] = 7;
	rn_check_median_mad(vals, n - 1);
	for (size_t i = 0; i < n; i++)
		vals[i] = (double)i;
	rn_check_median_mad(vals, n);
	for (size_t i = 0; i < n; i++)
		vals[i] = (double)(n - i);
	rn_check_median_mad(vals, n - 1);
	for (size_t i = 0; i < n; i++)
		vals[i] = (double)(i <= n / 2 ? i : n - i - 1);
	rn_check_median_mad(vals, n);
	for (size_t i = 0; i < n; i++)
		vals[i] = (double)(i % 3);
	rn_check_median_mad(vals, n - 1);
	for (size_t i = 0; i < n; i++)
		vals[i] = (double)((i * 619) % n);
	rn_check_median_mad(vals, n - 1);

	/* Larger median-of-3 killer and alternating sawtooth to exercise median-of-medians. */
	for (size_t i = 0; i < adv_n; i++)
	{
		size_t half = adv_n / 2;
		if (i < half)
			adv[i] = (double)(i % 2 == 0 ? 2 * i + 1 : adv_n - 2 * i);
		else
			adv[i] = (double)(2 * (i - half) + 2);
	}
	rn_check_median_mad(adv, adv_n);
	for (size_t i = 0; i < adv_n; i++)
		adv[i] = (double)(i <= adv_n / 2 ? i : adv_n - 1 - i);
	rn_check_median_mad(adv, adv_n);
	for (size_t i = 0; i < adv_n; i++)
		adv[i] = (double)(i % 2 == 0 ? i / 2 : adv_n - 1 - i / 2);
	rn_check_median_mad(adv, adv_n);
}

static uint32_t rn_interrupt_calls;

static void
rn_interrupt_select(void)
{
	if (++rn_interrupt_calls == 2)
		lwgeom_request_interrupt();
}

static void
test_radnorm_median_mad_interrupt(void)
{
	double vals[4096] = {0}, scratch[4096], med = -1, mad = -1;
	lwinterrupt_callback *prev;

	lwgeom_request_interrupt();
	CU_ASSERT_FALSE(rt_radnorm_median_mad(vals, 0, scratch, &med, &mad));
	lwgeom_cancel_interrupt();

	/* The second callback on this input occurs during partitioning. */
	rn_interrupt_calls = 0;
	prev = lwgeom_register_interrupt_callback(rn_interrupt_select);
	CU_ASSERT_FALSE(rt_radnorm_median_mad(vals, 4096, scratch, &med, &mad));
	lwgeom_register_interrupt_callback(prev);
	lwgeom_cancel_interrupt();
	CU_ASSERT_EQUAL(med, -1);
	CU_ASSERT_EQUAL(mad, -1);
	CU_ASSERT_TRUE(rt_radnorm_median_mad(vals, 4096, scratch, &med, &mad));
	CU_ASSERT_EQUAL(med, 0);
	CU_ASSERT_EQUAL(mad, 0);
}

static rt_raster
rn_make_raster(uint16_t w, uint16_t h, double ipx, double ipy, double sx, double sy, int32_t srid)
{
	rt_raster rast = rt_raster_new(w, h);
	CU_ASSERT_PTR_NOT_NULL_FATAL(rast);
	rt_raster_set_offsets(rast, ipx, ipy);
	rt_raster_set_scale(rast, sx, sy);
	rt_raster_set_srid(rast, srid);
	return rast;
}

static void
test_radnorm_method_parsing(void)
{
	rt_radnorm_method method = RT_RADNORM_HISTOGRAM;

	CU_ASSERT_TRUE(rt_radnorm_method_from_string("linear", &method));
	CU_ASSERT_EQUAL(method, RT_RADNORM_LINEAR);
	CU_ASSERT_TRUE(rt_radnorm_method_from_string("LINEAR", &method));
	CU_ASSERT_EQUAL(method, RT_RADNORM_LINEAR);
	CU_ASSERT_TRUE(rt_radnorm_method_from_string("mean_std", &method));
	CU_ASSERT_EQUAL(method, RT_RADNORM_MEAN_STD);
	CU_ASSERT_TRUE(rt_radnorm_method_from_string("Mean_Std", &method));
	CU_ASSERT_EQUAL(method, RT_RADNORM_MEAN_STD);
	CU_ASSERT_TRUE(rt_radnorm_method_from_string("histogram", &method));
	CU_ASSERT_EQUAL(method, RT_RADNORM_HISTOGRAM);
	CU_ASSERT_TRUE(rt_radnorm_method_from_string("HISTOGRAM", &method));
	CU_ASSERT_EQUAL(method, RT_RADNORM_HISTOGRAM);

	CU_ASSERT_FALSE(rt_radnorm_method_from_string(NULL, &method));
	CU_ASSERT_FALSE(rt_radnorm_method_from_string("linear", NULL));
	CU_ASSERT_FALSE(rt_radnorm_method_from_string("", &method));
	CU_ASSERT_FALSE(rt_radnorm_method_from_string("mean-std", &method));
	CU_ASSERT_FALSE(rt_radnorm_method_from_string("quantile", &method));
}

static void
test_radnorm_linear_exact_and_outliers(void)
{
	rt_raster rast = rn_make_raster(10, 4, 0.0, 0.0, 1.0, -1.0, 32637);
	rt_raster ref = rn_make_raster(10, 4, 0.0, 0.0, 1.0, -1.0, 32637);
	rt_band b_src = cu_add_band(rast, PT_32BF, 0, 0.0);
	rt_band b_ref = cu_add_band(ref, PT_32BF, 0, 0.0);
	rt_raster out = NULL;
	rt_band b_out;
	uint32_t y;
	uint32_t x;

	/* Exact relationship y = 1.5 * x + 20.0. */
	for (y = 0; y < 4U; y++)
	{
		for (x = 0; x < 10U; x++)
		{
			double xv = 10.0 + (double)(y * 10U + x) * 2.0;
			double yv = 1.5 * xv + 20.0;
			CU_ASSERT_TRUE(rt_band_set_pixel(b_src, (int)x, (int)y, xv, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, (int)x, (int)y, yv, NULL));
		}
	}

	CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_LINEAR, NULL, 0, &out));
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	b_out = rt_raster_get_band(out, 0);
	for (y = 0; y < 4U; y++)
	{
		for (x = 0; x < 10U; x++)
		{
			double expected = 1.5 * (10.0 + (double)(y * 10U + x) * 2.0) + 20.0;
			double actual = 0.0;
			bool nd = false;
			CU_ASSERT_TRUE(rt_band_get_pixel(b_out, (int)x, (int)y, &actual, &nd));
			CU_ASSERT_FALSE(nd);
			CU_ASSERT_DOUBLE_EQUAL(actual, expected, 1e-4);
		}
	}
	cu_free_raster(out);
	out = NULL;

	/* Inject 20% extreme cloud/glint outliers at low x; Huber must recover the inlier line. */
	for (x = 0; x < 8U; x++)
	{
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, (int)x, 0, 250.0, NULL));
	}
	CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_LINEAR, NULL, 0, &out));
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	b_out = rt_raster_get_band(out, 0);
	for (y = 1; y < 4U; y++)
	{
		for (x = 0; x < 10U; x++)
		{
			double expected = 1.5 * (10.0 + (double)(y * 10U + x) * 2.0) + 20.0;
			double actual = 0.0;
			bool nd = false;
			CU_ASSERT_TRUE(rt_band_get_pixel(b_out, (int)x, (int)y, &actual, &nd));
			CU_ASSERT_FALSE(nd);
			CU_ASSERT_DOUBLE_EQUAL(actual, expected, 0.5);
		}
	}

	cu_free_raster(out);
	cu_free_raster(rast);
	cu_free_raster(ref);
}

static void
test_radnorm_linear_rma_gross_outliers_and_eiv(void)
{
	/* (a) Noise-free y = 2 * x + 10 with 20% gross 1e5 outliers recovers a ~= 2.0, c ~= 10.0. */
	{
		rt_raster rast = rn_make_raster(10, 5, 0.0, 0.0, 1.0, -1.0, 32637);
		rt_raster ref = rn_make_raster(10, 5, 0.0, 0.0, 1.0, -1.0, 32637);
		rt_band b_src = cu_add_band(rast, PT_64BF, 0, 0.0);
		rt_band b_ref = cu_add_band(ref, PT_64BF, 0, 0.0);
		rt_raster out = NULL;
		rt_band b_out;
		double v0 = 0.0;
		double v1 = 0.0;
		bool nd = false;
		uint32_t y;
		uint32_t x;

		for (y = 0; y < 5U; y++)
		{
			for (x = 0; x < 10U; x++)
			{
				uint32_t idx = y * 10U + x;
				double xv = 10.0 + (double)idx * 2.0;
				double yv = (idx < 10U) ? 1e5 : (2.0 * xv + 10.0);
				CU_ASSERT_TRUE(rt_band_set_pixel(b_src, (int)x, (int)y, xv, NULL));
				CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, (int)x, (int)y, yv, NULL));
			}
		}

		CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_LINEAR, NULL, 0, &out));
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		b_out = rt_raster_get_band(out, 0);
		for (y = 1; y < 5U; y++)
		{
			for (x = 0; x < 10U; x++)
			{
				double xv = 10.0 + (double)(y * 10U + x) * 2.0;
				double expected = 2.0 * xv + 10.0;
				double actual = 0.0;
				CU_ASSERT_TRUE(rt_band_get_pixel(b_out, (int)x, (int)y, &actual, &nd));
				CU_ASSERT_FALSE(nd);
				CU_ASSERT_DOUBLE_EQUAL(actual, expected, 1e-4);
			}
		}
		CU_ASSERT_TRUE(rt_band_get_pixel(b_out, 0, 0, &v0, &nd));
		CU_ASSERT_TRUE(rt_band_get_pixel(b_out, 9, 4, &v1, &nd));
		CU_ASSERT_DOUBLE_EQUAL((v1 - v0) / (108.0 - 10.0), 2.0, 1e-6);
		CU_ASSERT_DOUBLE_EQUAL(v0 - 2.0 * 10.0, 10.0, 1e-4);

		cu_free_raster(out);
		cu_free_raster(rast);
		cu_free_raster(ref);
	}

	/*
	 * (b) Noisy errors-in-variables (r ~= 0.55): bounded-weight RMA preserves
	 * reference stddev instead of attenuating slope by r as OLS would.
	 */
	{
		const uint32_t w = 40U;
		const uint32_t h = 25U;
		const uint32_t n = w * h;
		rt_raster rast = rn_make_raster(w, h, 0.0, 0.0, 1.0, -1.0, 32637);
		rt_raster ref = rn_make_raster(w, h, 0.0, 0.0, 1.0, -1.0, 32637);
		rt_band b_src = cu_add_band(rast, PT_64BF, 0, 0.0);
		rt_band b_ref = cu_add_band(ref, PT_64BF, 0, 0.0);
		rt_raster out = NULL;
		rt_band b_out;
		uint64_t state = 0x9e3779b97f4a7c15ULL;
		double mx = 0.0, my = 0.0, mo = 0.0;
		double sxx = 0.0, syy = 0.0, sxy = 0.0, soo = 0.0;
		double r_corr, std_ref, std_out;
		uint32_t i;

		for (i = 0; i < n; i++)
		{
			double u[6];
			double z_sig, ex, ey, xv, yv;
			uint32_t k;

			/* Deterministic pseudo-Gaussian samples (sum of 12 uniforms - 6) via xorshift64*. */
			for (k = 0; k < 6U; k++)
			{
				double acc = 0.0;
				uint32_t j;
				for (j = 0; j < 12U; j++)
				{
					state ^= state >> 12;
					state ^= state << 25;
					state ^= state >> 27;
					acc += (double)((state * 2685821657736338717ULL) >> 11) *
					       (1.0 / 9007199254740992.0);
				}
				u[k] = acc - 6.0;
			}
			z_sig = 100.0 + 30.0 * u[0];
			ex = 27.0 * u[1];
			ey = 27.0 * u[2];
			xv = z_sig + ex;
			yv = 1.5 * z_sig + 50.0 + 1.5 * ey;
			CU_ASSERT_TRUE(rt_band_set_pixel(b_src, (int)(i % w), (int)(i / w), xv, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, (int)(i % w), (int)(i / w), yv, NULL));
		}

		CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_LINEAR, NULL, 0, &out));
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		b_out = rt_raster_get_band(out, 0);

		for (i = 0; i < n; i++)
		{
			double xv = 0.0, yv = 0.0, ov = 0.0;
			bool nd = false;
			double inv_k = 1.0 / (double)(i + 1U);
			double dx, dy, do_;
			CU_ASSERT_TRUE(rt_band_get_pixel(b_src, (int)(i % w), (int)(i / w), &xv, &nd));
			CU_ASSERT_TRUE(rt_band_get_pixel(b_ref, (int)(i % w), (int)(i / w), &yv, &nd));
			CU_ASSERT_TRUE(rt_band_get_pixel(b_out, (int)(i % w), (int)(i / w), &ov, &nd));
			dx = xv - mx;
			dy = yv - my;
			do_ = ov - mo;
			mx += dx * inv_k;
			my += dy * inv_k;
			mo += do_ * inv_k;
			sxx += dx * (xv - mx);
			syy += dy * (yv - my);
			sxy += dx * (yv - my);
			soo += do_ * (ov - mo);
		}
		r_corr = sxy / sqrt(sxx * syy);
		std_ref = sqrt(syy / (double)n);
		std_out = sqrt(soo / (double)n);
		/* Confirm errors-in-variables regime near r ~= 0.55 and zero r-attenuation of contrast. */
		CU_ASSERT_TRUE(r_corr > 0.45 && r_corr < 0.65);
		CU_ASSERT_TRUE(fabs(std_out - std_ref) / std_ref < 0.08);

		cu_free_raster(out);
		cu_free_raster(rast);
		cu_free_raster(ref);
	}
}

static void
test_radnorm_linear_fallbacks(void)
{
	rt_raster rast = rn_make_raster(5, 4, 0.0, 0.0, 1.0, -1.0, 0);
	rt_raster ref = rn_make_raster(5, 4, 0.0, 0.0, 1.0, -1.0, 0);
	rt_band b_src = cu_add_band(rast, PT_32BF, 0, 0.0);
	rt_band b_ref = cu_add_band(ref, PT_32BF, 0, 0.0);
	rt_raster out = NULL;
	rt_band b_out;
	uint32_t y;
	uint32_t x;

	/* Negative slope y = -2*x + 200 -> fallback to median shift (a = 1, c = med(y) - med(x)). */
	for (y = 0; y < 4U; y++)
	{
		for (x = 0; x < 5U; x++)
		{
			double xv = 10.0 + (double)(y * 5U + x);
			double yv = -2.0 * xv + 200.0;
			CU_ASSERT_TRUE(rt_band_set_pixel(b_src, (int)x, (int)y, xv, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, (int)x, (int)y, yv, NULL));
		}
	}
	CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_LINEAR, NULL, 0, &out));
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	b_out = rt_raster_get_band(out, 0);
	/* med(x) = 19.5, med(y) = 161.0 -> shift = 141.5 */
	{
		double v0 = 0.0;
		double v1 = 0.0;
		bool nd = false;
		CU_ASSERT_TRUE(rt_band_get_pixel(b_out, 0, 0, &v0, &nd));
		CU_ASSERT_DOUBLE_EQUAL(v0, 10.0 + 141.5, 1e-4);
		CU_ASSERT_TRUE(rt_band_get_pixel(b_out, 4, 3, &v1, &nd));
		CU_ASSERT_DOUBLE_EQUAL(v1, 29.0 + 141.5, 1e-4);
	}
	cu_free_raster(out);
	out = NULL;

	/* Constant input x = 50, y = 80 -> pure shift to 80. */
	for (y = 0; y < 4U; y++)
	{
		for (x = 0; x < 5U; x++)
		{
			CU_ASSERT_TRUE(rt_band_set_pixel(b_src, (int)x, (int)y, 50.0, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, (int)x, (int)y, 80.0, NULL));
		}
	}
	CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_LINEAR, NULL, 0, &out));
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	b_out = rt_raster_get_band(out, 0);
	for (y = 0; y < 4U; y++)
	{
		for (x = 0; x < 5U; x++)
		{
			double v = 0.0;
			bool nd = false;
			CU_ASSERT_TRUE(rt_band_get_pixel(b_out, (int)x, (int)y, &v, &nd));
			CU_ASSERT_DOUBLE_EQUAL(v, 80.0, 1e-4);
		}
	}

	cu_free_raster(out);
	cu_free_raster(rast);
	cu_free_raster(ref);
}

static void
test_radnorm_mean_std(void)
{
	rt_raster rast = rn_make_raster(4, 2, 0.0, 0.0, 1.0, -1.0, 0);
	rt_raster ref = rn_make_raster(4, 2, 0.0, 0.0, 1.0, -1.0, 0);
	rt_band b_src = cu_add_band(rast, PT_64BF, 0, 0.0);
	rt_band b_ref = cu_add_band(ref, PT_64BF, 0, 0.0);
	rt_raster out = NULL;
	rt_band b_out;
	double mean_out = 0.0;
	double var_out = 0.0;
	double mean_ref = 0.0;
	double var_ref = 0.0;
	uint32_t i;

	for (i = 0; i < 8U; i++)
	{
		double xv = (double)(i + 1U) * 10.0;
		double yv = 3.0 * xv + 25.0;
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, (int)(i % 4U), (int)(i / 4U), xv, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, (int)(i % 4U), (int)(i / 4U), yv, NULL));
		mean_ref += yv;
	}
	mean_ref /= 8.0;
	for (i = 0; i < 8U; i++)
	{
		double yv = 3.0 * ((double)(i + 1U) * 10.0) + 25.0;
		var_ref += (yv - mean_ref) * (yv - mean_ref);
	}
	var_ref /= 8.0;

	CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_MEAN_STD, NULL, 0, &out));
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	b_out = rt_raster_get_band(out, 0);
	for (i = 0; i < 8U; i++)
	{
		double v = 0.0;
		bool nd = false;
		CU_ASSERT_TRUE(rt_band_get_pixel(b_out, (int)(i % 4U), (int)(i / 4U), &v, &nd));
		mean_out += v;
	}
	mean_out /= 8.0;
	for (i = 0; i < 8U; i++)
	{
		double v = 0.0;
		bool nd = false;
		CU_ASSERT_TRUE(rt_band_get_pixel(b_out, (int)(i % 4U), (int)(i / 4U), &v, &nd));
		var_out += (v - mean_out) * (v - mean_out);
	}
	var_out /= 8.0;
	CU_ASSERT_DOUBLE_EQUAL(mean_out, mean_ref, 1e-9);
	CU_ASSERT_DOUBLE_EQUAL(sqrt(var_out), sqrt(var_ref), 1e-9);
	cu_free_raster(out);
	out = NULL;

	/* Constant input -> pure shift. */
	for (i = 0; i < 8U; i++)
	{
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, (int)(i % 4U), (int)(i / 4U), 42.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, (int)(i % 4U), (int)(i / 4U), 99.0, NULL));
	}
	CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_MEAN_STD, NULL, 0, &out));
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	b_out = rt_raster_get_band(out, 0);
	for (i = 0; i < 8U; i++)
	{
		double v = 0.0;
		bool nd = false;
		CU_ASSERT_TRUE(rt_band_get_pixel(b_out, (int)(i % 4U), (int)(i / 4U), &v, &nd));
		CU_ASSERT_DOUBLE_EQUAL(v, 99.0, 1e-9);
	}

	cu_free_raster(out);
	cu_free_raster(rast);
	cu_free_raster(ref);
}

static void
test_radnorm_histogram_monotonic(void)
{
	rt_raster rast = rn_make_raster(10, 1, 0.0, 0.0, 1.0, -1.0, 0);
	rt_raster ref = rn_make_raster(10, 1, 0.0, 0.0, 1.0, -1.0, 0);
	rt_band b_src = cu_add_band(rast, PT_64BF, 0, 0.0);
	rt_band b_ref = cu_add_band(ref, PT_64BF, 0, 0.0);
	rt_raster out = NULL;
	rt_band b_out;
	double prev = -1e30;
	uint32_t x;

	/* Non-linear tone curve: y = (x / 10)^2 * 100 */
	for (x = 0; x < 10U; x++)
	{
		double xv = (double)(x + 1U);
		double yv = (xv / 10.0) * (xv / 10.0) * 100.0;
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, (int)x, 0, xv, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, (int)x, 0, yv, NULL));
	}

	CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_HISTOGRAM, NULL, 0, &out));
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	b_out = rt_raster_get_band(out, 0);
	for (x = 0; x < 10U; x++)
	{
		double expected = ((double)(x + 1U) / 10.0) * ((double)(x + 1U) / 10.0) * 100.0;
		double actual = 0.0;
		bool nd = false;
		CU_ASSERT_TRUE(rt_band_get_pixel(b_out, (int)x, 0, &actual, &nd));
		CU_ASSERT_TRUE(actual >= prev);
		CU_ASSERT_DOUBLE_EQUAL(actual, expected, 1e-9);
		prev = actual;
	}

	cu_free_raster(out);
	cu_free_raster(rast);
	cu_free_raster(ref);
}

static void
test_radnorm_multires_rotated_overlap(void)
{
	/* High-res rotated input (4x4, rotated 90 deg) over coarse ref (2x2, scale 2, -2). */
	rt_raster rast = rn_make_raster(4, 4, 0.0, 0.0, 0.0, 0.0, 32637);
	rt_raster ref = rn_make_raster(2, 2, 0.0, 4.0, 2.0, -2.0, 32637);
	double gt_rot[6] = {0.0, 0.0, 1.0, 0.0, 1.0, 0.0};
	rt_band b_src = cu_add_band(rast, PT_32BF, 0, 0.0);
	rt_band b_ref = cu_add_band(ref, PT_32BF, 0, 0.0);
	rt_raster out = NULL;
	rt_band b_out;
	uint32_t y;
	uint32_t x;

	rt_raster_set_geotransform_matrix(rast, gt_rot);

	/* Ref has a smooth linear ramp in world space: ref(wx, wy) = 2 * wx + 10. */
	CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 0, 0, 12.0, NULL));
	CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 1, 0, 16.0, NULL));
	CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 0, 1, 12.0, NULL));
	CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 1, 1, 16.0, NULL));

	/* Input is scaled down by 0.5 of ref: src(wx, wy) = 0.5 * ref(wx, wy) -> linear recovers a=2, c=0. */
	for (y = 0; y < 4U; y++)
	{
		for (x = 0; x < 4U; x++)
		{
			double wx = (double)y + 0.5;
			double ref_val = 2.0 * wx + 10.0;
			CU_ASSERT_TRUE(rt_band_set_pixel(b_src, (int)x, (int)y, 0.5 * ref_val, NULL));
		}
	}

	CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_LINEAR, NULL, 0, &out));
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	b_out = rt_raster_get_band(out, 0);
	for (y = 0; y < 4U; y++)
	{
		for (x = 0; x < 4U; x++)
		{
			double wx = (double)y + 0.5;
			double expected = 2.0 * wx + 10.0;
			double actual = 0.0;
			bool nd = false;
			CU_ASSERT_TRUE(rt_band_get_pixel(b_out, (int)x, (int)y, &actual, &nd));
			CU_ASSERT_DOUBLE_EQUAL(actual, expected, 1e-3);
		}
	}

	cu_free_raster(out);
	cu_free_raster(rast);
	cu_free_raster(ref);
}

static void
test_radnorm_sample_cap(void)
{
	const uint16_t width = 1001, height = 1000;
	rt_raster rast = rn_make_raster(width, height, 0.25, 0.0, 1.0, -1.0, 0);
	rt_raster ref = rn_make_raster(width + 1, height, 0.0, 0.0, 1.0, -1.0, 0);
	rt_band b_src = cu_add_band(rast, PT_8BUI, 1, 0.0);
	rt_band b_ref = cu_add_band(ref, PT_8BUI, 0, 0.0);
	uint8_t *ref_data = rt_band_get_data(b_ref);

	CU_ASSERT_PTR_NOT_NULL_FATAL(ref_data);
	rt_band_init_value(b_src, 25.0);
	for (uint32_t y = 0; y < height; y++)
		for (uint32_t x = 0; x <= width; x++)
			ref_data[y * (width + 1U) + x] = (x + y) % 2 ? 120 : 40;

	/*
	 * Above the sample cap, take every second valid pair. The quarter-pixel
	 * offset gives 60 on even positions and 100 on odd ones. Skipping the
	 * second source pixel switches the parity for the remaining pairs.
	 */
	for (uint32_t masked = 0; masked < 2; masked++)
	{
		rt_raster out = NULL;
		double actual = 0.0;
		bool nd = false;

		if (masked)
			CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 1, 0, 0.0, NULL));
		CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_LINEAR, NULL, 0, &out));
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		rt_band b_out = rt_raster_get_band(out, 0);
		CU_ASSERT_TRUE(rt_band_get_pixel(b_out, 0, 0, &actual, &nd));
		CU_ASSERT_FALSE(nd);
		CU_ASSERT_EQUAL(actual, masked ? 100.0 : 60.0);
		if (masked)
		{
			CU_ASSERT_TRUE(rt_band_get_pixel(b_out, 1, 0, &actual, &nd));
			CU_ASSERT_TRUE(nd);
		}
		cu_free_raster(out);
	}

	cu_free_raster(rast);
	cu_free_raster(ref);
}

static void
test_radnorm_zero_overlap_and_nodata_multiband(void)
{
	/* Zero overlap -> exact copy. */
	rt_raster rast = rn_make_raster(3, 3, 0.0, 0.0, 1.0, -1.0, 32637);
	rt_raster ref_far = rn_make_raster(3, 3, 100.0, 100.0, 1.0, -1.0, 32637);
	rt_raster ref = rn_make_raster(3, 3, 0.0, 0.0, 1.0, -1.0, 32637);
	rt_band src_b1 = cu_add_band(rast, PT_8BUI, 1, 0.0);
	rt_band src_b2 = cu_add_band(rast, PT_8BUI, 1, 0.0);
	rt_band src_b3 = cu_add_band(rast, PT_8BUI, 1, 0.0);
	rt_band src_b4 = cu_add_band(rast, PT_8BUI, 1, 0.0);
	rt_band ref_far_b1 = cu_add_band(ref_far, PT_8BUI, 1, 0.0);
	rt_band ref_b1 = cu_add_band(ref, PT_8BUI, 1, 0.0);
	rt_band ref_b2 = cu_add_band(ref, PT_8BUI, 1, 0.0);
	rt_band ref_b3 = cu_add_band(ref, PT_8BUI, 1, 0.0);
	rt_raster out = NULL;
	uint32_t y;
	uint32_t x;

	for (y = 0; y < 3U; y++)
	{
		for (x = 0; x < 3U; x++)
		{
			double v = (double)(y * 3U + x + 1U) * 10.0;
			if (x == 0U && y == 0U)
			{
				CU_ASSERT_TRUE(rt_band_set_pixel(src_b1, 0, 0, 0.0, NULL));
				CU_ASSERT_TRUE(rt_band_set_pixel(src_b2, 0, 0, 0.0, NULL));
				CU_ASSERT_TRUE(rt_band_set_pixel(src_b3, 0, 0, 0.0, NULL));
				CU_ASSERT_TRUE(rt_band_set_pixel(src_b4, 0, 0, 0.0, NULL));
			}
			else
			{
				CU_ASSERT_TRUE(rt_band_set_pixel(src_b1, (int)x, (int)y, v, NULL));
				CU_ASSERT_TRUE(rt_band_set_pixel(src_b2, (int)x, (int)y, v, NULL));
				CU_ASSERT_TRUE(rt_band_set_pixel(src_b3, (int)x, (int)y, v, NULL));
				CU_ASSERT_TRUE(rt_band_set_pixel(src_b4, (int)x, (int)y, 7.0, NULL));
			}
			CU_ASSERT_TRUE(rt_band_set_pixel(ref_far_b1, (int)x, (int)y, 200.0, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(ref_b1, (int)x, (int)y, v + 50.0, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(ref_b2, (int)x, (int)y, v + 60.0, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(ref_b3, (int)x, (int)y, v + 70.0, NULL));
		}
	}

	CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref_far, RT_RADNORM_LINEAR, NULL, 0, &out));
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	{
		rt_band ob1 = rt_raster_get_band(out, 0);
		double v = 0.0;
		bool nd = false;
		CU_ASSERT_TRUE(rt_band_get_pixel(ob1, 1, 1, &v, &nd));
		CU_ASSERT_DOUBLE_EQUAL(v, 50.0, 1e-6);
		CU_ASSERT_TRUE(rt_band_get_pixel(ob1, 0, 0, &v, &nd));
		CU_ASSERT_TRUE(nd);
	}
	cu_free_raster(out);
	out = NULL;

	/* Overlap with 4-band rast vs 3-band ref: bands 1..3 normalized, band 4 preserved verbatim, NODATA preserved. */
	CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_LINEAR, NULL, 0, &out));
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	CU_ASSERT_EQUAL(rt_raster_get_num_bands(out), 4U);
	{
		rt_band ob1 = rt_raster_get_band(out, 0);
		rt_band ob2 = rt_raster_get_band(out, 1);
		rt_band ob3 = rt_raster_get_band(out, 2);
		rt_band ob4 = rt_raster_get_band(out, 3);
		double v = 0.0;
		bool nd = false;

		CU_ASSERT_TRUE(rt_band_get_pixel(ob1, 0, 0, &v, &nd));
		CU_ASSERT_TRUE(nd);
		CU_ASSERT_TRUE(rt_band_get_pixel(ob1, 1, 1, &v, &nd));
		CU_ASSERT_DOUBLE_EQUAL(v, 100.0, 1e-6);
		CU_ASSERT_TRUE(rt_band_get_pixel(ob2, 1, 1, &v, &nd));
		CU_ASSERT_DOUBLE_EQUAL(v, 110.0, 1e-6);
		CU_ASSERT_TRUE(rt_band_get_pixel(ob3, 1, 1, &v, &nd));
		CU_ASSERT_DOUBLE_EQUAL(v, 120.0, 1e-6);
		/* Extra band 4 preserved verbatim */
		CU_ASSERT_TRUE(rt_band_get_pixel(ob4, 1, 1, &v, &nd));
		CU_ASSERT_FALSE(nd);
		CU_ASSERT_DOUBLE_EQUAL(v, 7.0, 1e-6);
		CU_ASSERT_TRUE(rt_band_get_pixel(ob4, 0, 0, &v, &nd));
		CU_ASSERT_TRUE(nd);
	}

	/* Shift into declared NODATA=0 must shift to 1 instead of turning valid pixels into NODATA. */
	cu_free_raster(out);
	out = NULL;
	for (y = 0; y < 3U; y++)
	{
		for (x = 0; x < 3U; x++)
		{
			CU_ASSERT_TRUE(rt_band_set_pixel(src_b1, (int)x, (int)y, 10.0, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(ref_b1, (int)x, (int)y, 1.0, NULL));
		}
	}
	CU_ASSERT_TRUE(rt_band_set_pixel(ref_b1, 1, 1, 1.0, NULL));
	{
		int32_t b1[1] = {1};
		CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_LINEAR, b1, 1, &out));
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		/* Verify band 2 was untouched when bands=[1]. */
		{
			double v = 0.0;
			bool nd = false;
			CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 1), 1, 1, &v, &nd));
			CU_ASSERT_DOUBLE_EQUAL(v, 50.0, 1e-6);
		}
	}

	cu_free_raster(out);
	cu_free_raster(rast);
	cu_free_raster(ref_far);
	cu_free_raster(ref);
}

static void
test_radnorm_nodata_collision_avoidance(void)
{
	rt_raster rast = rn_make_raster(3, 1, 0.0, 0.0, 1.0, -1.0, 0);
	rt_raster ref = rn_make_raster(3, 1, 0.0, 0.0, 1.0, -1.0, 0);
	rt_band b_src = cu_add_band(rast, PT_8BUI, 1, 0.0);
	rt_band b_ref = cu_add_band(ref, PT_8BUI, 0, 0.0);
	rt_raster out = NULL;
	rt_band b_out;
	double v = 0.0;
	bool nd = false;

	/* src = [10, 20, 30], ref = [0, 10, 20] -> exact shift -10 maps 10 -> 0 (NODATA!). */
	CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 0, 0, 10.0, NULL));
	CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 1, 0, 20.0, NULL));
	CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 2, 0, 30.0, NULL));
	CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 0, 0, 0.0, NULL));
	CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 1, 0, 10.0, NULL));
	CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 2, 0, 20.0, NULL));

	CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_LINEAR, NULL, 0, &out));
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	b_out = rt_raster_get_band(out, 0);
	CU_ASSERT_TRUE(rt_band_get_pixel(b_out, 0, 0, &v, &nd));
	CU_ASSERT_FALSE(nd);
	CU_ASSERT_DOUBLE_EQUAL(v, 1.0, 1e-6);
	CU_ASSERT_TRUE(rt_band_get_pixel(b_out, 1, 0, &v, &nd));
	CU_ASSERT_DOUBLE_EQUAL(v, 10.0, 1e-6);
	CU_ASSERT_TRUE(rt_band_get_pixel(b_out, 2, 0, &v, &nd));
	CU_ASSERT_DOUBLE_EQUAL(v, 20.0, 1e-6);

	cu_free_raster(out);
	cu_free_raster(rast);
	cu_free_raster(ref);

	/* Float NODATA=0 collision avoidance under PostGIS FLT_EQ/DBL_EQ semantics. */
	{
		rt_pixtype ftypes[3] = {PT_16BF, PT_32BF, PT_64BF};
		uint32_t t;
		for (t = 0; t < 3U; t++)
		{
			rast = rn_make_raster(3, 1, 0.0, 0.0, 1.0, -1.0, 0);
			ref = rn_make_raster(3, 1, 0.0, 0.0, 1.0, -1.0, 0);
			b_src = cu_add_band(rast, ftypes[t], 1, 0.0);
			b_ref = cu_add_band(ref, ftypes[t], 0, 0.0);
			CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 0, 0, 10.0, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 1, 0, 20.0, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 2, 0, 30.0, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 0, 0, 0.0, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 1, 0, 10.0, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 2, 0, 20.0, NULL));
			out = NULL;
			CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_LINEAR, NULL, 0, &out));
			CU_ASSERT_PTR_NOT_NULL_FATAL(out);
			b_out = rt_raster_get_band(out, 0);
			CU_ASSERT_TRUE(rt_band_get_pixel(b_out, 0, 0, &v, &nd));
			CU_ASSERT_FALSE(nd);
			CU_ASSERT_TRUE(fabs(v) > 0.0);
			cu_free_raster(out);
			cu_free_raster(rast);
			cu_free_raster(ref);
		}
	}

	/* Extreme PT_64BF histogram values must not overflow or produce NaN/UB. */
	{
		rast = rn_make_raster(3, 1, 0.0, 0.0, 1.0, -1.0, 0);
		ref = rn_make_raster(2, 1, 0.0, 0.0, 1.0, -1.0, 0);
		b_src = cu_add_band(rast, PT_64BF, 0, 0.0);
		b_ref = cu_add_band(ref, PT_64BF, 0, 0.0);
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 0, 0, -1e308, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 1, 0, 1e308, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 2, 0, 9e307, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 0, 0, 10.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 1, 0, 20.0, NULL));
		out = NULL;
		CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_HISTOGRAM, NULL, 0, &out));
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		b_out = rt_raster_get_band(out, 0);
		CU_ASSERT_TRUE(rt_band_get_pixel(b_out, 2, 0, &v, &nd));
		CU_ASSERT_TRUE(isfinite(v));
		CU_ASSERT_TRUE(v >= 10.0 && v <= 20.0);
		cu_free_raster(out);
		cu_free_raster(rast);
		cu_free_raster(ref);
	}

	/* PT_16BF NODATA=1.0 (exact collision) and POSTGIS_RT_16F_MAX collision must stay valid. */
	{
		rast = rn_make_raster(2, 1, 0.0, 0.0, 1.0, -1.0, 0);
		ref = rn_make_raster(2, 1, 0.0, 0.0, 1.0, -1.0, 0);
		b_src = cu_add_band(rast, PT_16BF, 1, 1.0);
		b_ref = cu_add_band(ref, PT_16BF, 0, 0.0);
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 0, 0, 10.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 1, 0, 10.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 0, 0, 1.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 1, 0, 1.0, NULL));
		out = NULL;
		CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_LINEAR, NULL, 0, &out));
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		b_out = rt_raster_get_band(out, 0);
		CU_ASSERT_TRUE(rt_band_get_pixel(b_out, 0, 0, &v, &nd));
		CU_ASSERT_FALSE(nd);
		CU_ASSERT_FALSE(rt_pixtype_compare_clamped_values(PT_16BF, v, 1.0));
		CU_ASSERT_DOUBLE_EQUAL(v, 1.0, 0.01);
		cu_free_raster(out);
		cu_free_raster(rast);
		cu_free_raster(ref);

		/* Verify PT_16BF collision at POSTGIS_RT_16F_MAX (65504.0). */
		{
			rast = rn_make_raster(2, 1, 0.0, 0.0, 1.0, -1.0, 0);
			ref = rn_make_raster(2, 1, 0.0, 0.0, 1.0, -1.0, 0);
			b_src = cu_add_band(rast, PT_16BF, 1, (double)POSTGIS_RT_16F_MAX);
			b_ref = cu_add_band(ref, PT_16BF, 0, 0.0);
			CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 0, 0, 10.0, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 1, 0, 10.0, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 0, 0, (double)POSTGIS_RT_16F_MAX, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 1, 0, (double)POSTGIS_RT_16F_MAX, NULL));
			out = NULL;
			CU_ASSERT_TRUE(
			    rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_LINEAR, NULL, 0, &out));
			CU_ASSERT_PTR_NOT_NULL_FATAL(out);
			b_out = rt_raster_get_band(out, 0);
			CU_ASSERT_TRUE(rt_band_get_pixel(b_out, 0, 0, &v, &nd));
			CU_ASSERT_FALSE(nd);
			CU_ASSERT_FALSE(rt_pixtype_compare_clamped_values(PT_16BF, v, (double)POSTGIS_RT_16F_MAX));
			CU_ASSERT_TRUE(v > 60000.0);
			cu_free_raster(out);
			cu_free_raster(rast);
			cu_free_raster(ref);
		}
	}

	/* Constant DBL_MAX bilinear neighborhood must remain finite. */
	{
		rast = rn_make_raster(1, 1, 0.5, 1.5, 1.0, -1.0, 0);
		ref = rn_make_raster(2, 2, 0.0, 2.0, 1.0, -1.0, 0);
		b_src = cu_add_band(rast, PT_64BF, 0, 0.0);
		b_ref = cu_add_band(ref, PT_64BF, 0, 0.0);
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 0, 0, 1.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 0, 0, DBL_MAX, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 1, 0, DBL_MAX, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 0, 1, DBL_MAX, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 1, 1, DBL_MAX, NULL));
		out = NULL;
		CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_LINEAR, NULL, 0, &out));
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 0, 0, &v, &nd));
		CU_ASSERT_TRUE(isfinite(v));
		CU_ASSERT_DOUBLE_EQUAL(v, DBL_MAX, DBL_MAX * 1e-12);
		cu_free_raster(out);
		cu_free_raster(rast);
		cu_free_raster(ref);
	}

	/* Nonzero 32BF/64BF NODATA histogram ordering boundary check (B+2e, B+4e). */
	{
		double e = (double)FLT_EPSILON;
		double bases[2] = {2.0, 1073741824.0};
		rt_pixtype pts[2] = {PT_32BF, PT_64BF};
		uint32_t k;
		for (k = 0; k < 2U; k++)
		{
			double ndv = bases[k] + 2.0 * e;
			double y1 = bases[k] + 4.0 * e;
			double v0 = 0.0, v1 = 0.0;
			rast = rn_make_raster(2, 1, 0.0, 0.0, 1.0, -1.0, 0);
			ref = rn_make_raster(2, 1, 0.0, 0.0, 1.0, -1.0, 0);
			b_src = cu_add_band(rast, pts[k], 1, ndv);
			b_ref = cu_add_band(ref, pts[k], 0, 0.0);
			CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 0, 0, 1.0, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 1, 0, 2.0, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 0, 0, ndv, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 1, 0, y1, NULL));
			out = NULL;
			CU_ASSERT_TRUE(
			    rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_HISTOGRAM, NULL, 0, &out));
			CU_ASSERT_PTR_NOT_NULL_FATAL(out);
			CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 0, 0, &v0, &nd));
			CU_ASSERT_FALSE(nd);
			CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 1, 0, &v1, &nd));
			CU_ASSERT_FALSE(nd);
			CU_ASSERT_TRUE(v0 <= v1);
			cu_free_raster(out);
			cu_free_raster(rast);
			cu_free_raster(ref);
		}
	}

	/* Prediction overflow & zero-shift cancellation guards (linear & mean_std). */
	{
		double v0 = 0.0, v1 = 0.0, v2 = 0.0;
		rt_radnorm_method methods[2] = {RT_RADNORM_LINEAR, RT_RADNORM_MEAN_STD};
		uint32_t m;
		for (m = 0; m < 2U; m++)
		{
			rast = rn_make_raster(3, 1, 0.0, 0.0, 1.0, -1.0, 0);
			ref = rn_make_raster(2, 1, 0.0, 0.0, 1.0, -1.0, 0);
			b_src = cu_add_band(rast, PT_64BF, 0, 0.0);
			b_ref = cu_add_band(ref, PT_64BF, 0, 0.0);
			CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 0, 0, -0.5, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 1, 0, 0.5, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 2, 0, 1e308, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 0, 0, -0.25, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 1, 0, 0.25, NULL));
			out = NULL;
			CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, methods[m], NULL, 0, &out));
			CU_ASSERT_PTR_NOT_NULL_FATAL(out);
			CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 2, 0, &v2, &nd));
			CU_ASSERT_DOUBLE_EQUAL(v2, 5e307, 1e297);
			cu_free_raster(out);
			cu_free_raster(rast);
			cu_free_raster(ref);

			rast = rn_make_raster(2, 1, 0.0, 0.0, 1.0, -1.0, 0);
			ref = rn_make_raster(1, 1, 0.0, 0.0, 1.0, -1.0, 0);
			b_src = cu_add_band(rast, PT_64BF, 0, 0.0);
			b_ref = cu_add_band(ref, PT_64BF, 0, 0.0);
			CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 0, 0, 1e20, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 1, 0, 1.0, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 0, 0, 1e20, NULL));
			out = NULL;
			CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, methods[m], NULL, 0, &out));
			CU_ASSERT_PTR_NOT_NULL_FATAL(out);
			CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 0, 0, &v0, &nd));
			CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 1, 0, &v1, &nd));
			CU_ASSERT_DOUBLE_EQUAL(v0, 1e20, 1e10);
			CU_ASSERT_DOUBLE_EQUAL(v1, 1.0, 1e-9);
			cu_free_raster(out);
			cu_free_raster(rast);
			cu_free_raster(ref);
		}

		/* r5 counterexamples: [2^60,1]->[2^60,1], 8BUI [120,0,15]->[132,0], [-A,0,1.75A]->[-A,0]. */
		{
			double big = ldexp(1.0, 60);
			double bigA = ldexp(1.0, 1023);
			rast = rn_make_raster(2, 1, 0.0, 0.0, 1.0, -1.0, 0);
			ref = rn_make_raster(2, 1, 0.0, 0.0, 1.0, -1.0, 0);
			b_src = cu_add_band(rast, PT_64BF, 0, 0.0);
			b_ref = cu_add_band(ref, PT_64BF, 0, 0.0);
			CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 0, 0, big, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 1, 0, 1.0, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 0, 0, big, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 1, 0, 1.0, NULL));
			out = NULL;
			CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_LINEAR, NULL, 0, &out));
			CU_ASSERT_PTR_NOT_NULL_FATAL(out);
			CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 1, 0, &v1, &nd));
			CU_ASSERT_DOUBLE_EQUAL(v1, 1.0, 1e-9);
			cu_free_raster(out);
			cu_free_raster(rast);
			cu_free_raster(ref);

			for (m = 0; m < 2U; m++)
			{
				rast = rn_make_raster(3, 1, 0.0, 0.0, 1.0, -1.0, 0);
				ref = rn_make_raster(2, 1, 0.0, 0.0, 1.0, -1.0, 0);
				b_src = cu_add_band(rast, PT_8BUI, 0, 0.0);
				b_ref = cu_add_band(ref, PT_8BUI, 0, 0.0);
				CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 0, 0, 120.0, NULL));
				CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 1, 0, 0.0, NULL));
				CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 2, 0, 15.0, NULL));
				CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 0, 0, 132.0, NULL));
				CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 1, 0, 0.0, NULL));
				out = NULL;
				CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, methods[m], NULL, 0, &out));
				CU_ASSERT_PTR_NOT_NULL_FATAL(out);
				CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 2, 0, &v2, &nd));
				CU_ASSERT_DOUBLE_EQUAL(v2, 17.0, 1e-9);
				cu_free_raster(out);
				cu_free_raster(rast);
				cu_free_raster(ref);

				rast = rn_make_raster(3, 1, 0.0, 0.0, 1.0, -1.0, 0);
				ref = rn_make_raster(2, 1, 0.0, 0.0, 1.0, -1.0, 0);
				b_src = cu_add_band(rast, PT_64BF, 0, 0.0);
				b_ref = cu_add_band(ref, PT_64BF, 0, 0.0);
				CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 0, 0, -bigA, NULL));
				CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 1, 0, 0.0, NULL));
				CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 2, 0, 1.75 * bigA, NULL));
				CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 0, 0, -bigA, NULL));
				CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 1, 0, 0.0, NULL));
				out = NULL;
				CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, methods[m], NULL, 0, &out));
				CU_ASSERT_PTR_NOT_NULL_FATAL(out);
				CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 2, 0, &v2, &nd));
				CU_ASSERT_DOUBLE_EQUAL(v2, 1.75 * bigA, bigA * 1e-12);
				cu_free_raster(out);
				cu_free_raster(rast);
				cu_free_raster(ref);
			}

			/* Coincident 1x1 centers with different resolutions (24.5, -0.5). */
			rast = rn_make_raster(1, 1, 24.0, 0.0, 1.0, -1.0, 0);
			ref = rn_make_raster(1, 1, 0.0, 0.0, 49.0, -1.0, 0);
			b_src = cu_add_band(rast, PT_64BF, 0, 0.0);
			b_ref = cu_add_band(ref, PT_64BF, 0, 0.0);
			CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 0, 0, 10.0, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 0, 0, 20.0, NULL));
			out = NULL;
			CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_LINEAR, NULL, 0, &out));
			CU_ASSERT_PTR_NOT_NULL_FATAL(out);
			CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 0, 0, &v0, &nd));
			CU_ASSERT_DOUBLE_EQUAL(v0, 20.0, 1e-9);
			cu_free_raster(out);
			cu_free_raster(rast);
			cu_free_raster(ref);
		}
	}

	/* Aligned shifted-origin tiles (4 cm pixels at UTM 4650000) must match directly. */
	{
		rast = rn_make_raster(3, 1, 500000.04, 4650000.0, 0.04, -0.04, 32637);
		ref = rn_make_raster(4, 1, 500000.0, 4650000.0, 0.04, -0.04, 32637);
		b_src = cu_add_band(rast, PT_32BF, 0, 0.0);
		b_ref = cu_add_band(ref, PT_32BF, 0, 0.0);
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 0, 0, 10.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 1, 0, 20.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 2, 0, 30.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 0, 0, 100.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 1, 0, 110.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 2, 0, 120.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 3, 0, 130.0, NULL));
		out = NULL;
		CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_LINEAR, NULL, 0, &out));
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 0, 0, &v, &nd));
		CU_ASSERT_DOUBLE_EQUAL(v, 110.0, 1e-4);
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 2, 0, &v, &nd));
		CU_ASSERT_DOUBLE_EQUAL(v, 130.0, 1e-4);
		cu_free_raster(out);
		cu_free_raster(rast);
		cu_free_raster(ref);
	}

	/* Extreme mean_std and linear arithmetic stability repros. */
	{
		double v0 = 0.0, v1 = 0.0, v2 = 0.0;
		/* mean_std: [-0.5, 0.5] -> [1e308, 1.1e308] */
		rast = rn_make_raster(2, 1, 0.0, 0.0, 1.0, -1.0, 0);
		ref = rn_make_raster(2, 1, 0.0, 0.0, 1.0, -1.0, 0);
		b_src = cu_add_band(rast, PT_64BF, 0, 0.0);
		b_ref = cu_add_band(ref, PT_64BF, 0, 0.0);
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 0, 0, -0.5, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 1, 0, 0.5, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 0, 0, 1e308, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 1, 0, 1.1e308, NULL));
		out = NULL;
		CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_MEAN_STD, NULL, 0, &out));
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 0, 0, &v0, &nd));
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 1, 0, &v1, &nd));
		CU_ASSERT_DOUBLE_EQUAL(v0, 1e308, 1e298);
		CU_ASSERT_DOUBLE_EQUAL(v1, 1.1e308, 1e298);
		cu_free_raster(out);
		cu_free_raster(rast);
		cu_free_raster(ref);

		/* mean_std: [-1.5e308, 1.5e308, 1.5e308] -> [-3, 3, 3] */
		rast = rn_make_raster(3, 1, 0.0, 0.0, 1.0, -1.0, 0);
		ref = rn_make_raster(3, 1, 0.0, 0.0, 1.0, -1.0, 0);
		b_src = cu_add_band(rast, PT_64BF, 0, 0.0);
		b_ref = cu_add_band(ref, PT_64BF, 0, 0.0);
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 0, 0, -1.5e308, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 1, 0, 1.5e308, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 2, 0, 1.5e308, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 0, 0, -3.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 1, 0, 3.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 2, 0, 3.0, NULL));
		out = NULL;
		CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_MEAN_STD, NULL, 0, &out));
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 0, 0, &v0, &nd));
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 1, 0, &v1, &nd));
		CU_ASSERT_DOUBLE_EQUAL(v0, -3.0, 1e-9);
		CU_ASSERT_DOUBLE_EQUAL(v1, 3.0, 1e-9);
		cu_free_raster(out);
		cu_free_raster(rast);
		cu_free_raster(ref);

		/* linear: [-1e200, 1e200] -> [-10, 10] and singleton [1e20] -> [5] */
		rast = rn_make_raster(2, 1, 0.0, 0.0, 1.0, -1.0, 0);
		ref = rn_make_raster(2, 1, 0.0, 0.0, 1.0, -1.0, 0);
		b_src = cu_add_band(rast, PT_64BF, 0, 0.0);
		b_ref = cu_add_band(ref, PT_64BF, 0, 0.0);
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 0, 0, -1e200, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 1, 0, 1e200, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 0, 0, -10.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 1, 0, 10.0, NULL));
		out = NULL;
		CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_LINEAR, NULL, 0, &out));
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 0, 0, &v0, &nd));
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 1, 0, &v1, &nd));
		CU_ASSERT_DOUBLE_EQUAL(v0, -10.0, 1e-9);
		CU_ASSERT_DOUBLE_EQUAL(v1, 10.0, 1e-9);
		cu_free_raster(out);
		cu_free_raster(rast);
		cu_free_raster(ref);

		rast = rn_make_raster(1, 1, 0.0, 0.0, 1.0, -1.0, 0);
		ref = rn_make_raster(1, 1, 0.0, 0.0, 1.0, -1.0, 0);
		b_src = cu_add_band(rast, PT_64BF, 0, 0.0);
		b_ref = cu_add_band(ref, PT_64BF, 0, 0.0);
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 0, 0, 1e20, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 0, 0, 5.0, NULL));
		out = NULL;
		CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_LINEAR, NULL, 0, &out));
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 0, 0, &v0, &nd));
		CU_ASSERT_DOUBLE_EQUAL(v0, 5.0, 1e-9);
		cu_free_raster(out);
		cu_free_raster(rast);
		cu_free_raster(ref);

		/* Overflow clamping: 8BUI [1,2,20] vs 64BF [1e307,2e307] -> [255,255,255]. */
		rast = rn_make_raster(3, 1, 0.0, 0.0, 1.0, -1.0, 0);
		ref = rn_make_raster(2, 1, 0.0, 0.0, 1.0, -1.0, 0);
		b_src = cu_add_band(rast, PT_8BUI, 0, 0.0);
		b_ref = cu_add_band(ref, PT_64BF, 0, 0.0);
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 0, 0, 1.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 1, 0, 2.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 2, 0, 20.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 0, 0, 1e307, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 1, 0, 2e307, NULL));
		out = NULL;
		CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_LINEAR, NULL, 0, &out));
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 0, 0, &v0, &nd));
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 1, 0, &v1, &nd));
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 2, 0, &v2, &nd));
		CU_ASSERT_DOUBLE_EQUAL(v0, 255.0, 1e-9);
		CU_ASSERT_DOUBLE_EQUAL(v1, 255.0, 1e-9);
		CU_ASSERT_DOUBLE_EQUAL(v2, 255.0, 1e-9);
		cu_free_raster(out);
		cu_free_raster(rast);
		cu_free_raster(ref);

		/* Histogram monotonic ordering with float NODATA=0 across 16BF/32BF/64BF. */
		{
			rt_pixtype ftypes[3] = {PT_16BF, PT_32BF, PT_64BF};
			uint32_t t;
			for (t = 0; t < 3U; t++)
			{
				double yvals[3] = {0.0, 1.5e-7, 5e-7};
				if (ftypes[t] == PT_16BF)
				{
					yvals[1] = 2.0e-7;
					yvals[2] = 5.0e-7;
				}
				rast = rn_make_raster(3, 1, 0.0, 0.0, 1.0, -1.0, 0);
				ref = rn_make_raster(3, 1, 0.0, 0.0, 1.0, -1.0, 0);
				b_src = cu_add_band(rast, ftypes[t], 1, 0.0);
				b_ref = cu_add_band(ref, ftypes[t], 0, 0.0);
				CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 0, 0, 1.0, NULL));
				CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 1, 0, 2.0, NULL));
				CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 2, 0, 3.0, NULL));
				CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 0, 0, yvals[0], NULL));
				CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 1, 0, yvals[1], NULL));
				CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 2, 0, yvals[2], NULL));
				out = NULL;
				CU_ASSERT_TRUE(
				    rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_HISTOGRAM, NULL, 0, &out));
				CU_ASSERT_PTR_NOT_NULL_FATAL(out);
				CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 0, 0, &v0, &nd));
				CU_ASSERT_FALSE(nd);
				CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 1, 0, &v1, &nd));
				CU_ASSERT_FALSE(nd);
				CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 2, 0, &v2, &nd));
				CU_ASSERT_FALSE(nd);
				CU_ASSERT_TRUE(v0 <= v1 && v1 <= v2);
				cu_free_raster(out);
				cu_free_raster(rast);
				cu_free_raster(ref);
			}
		}
	}

	/* Histogram endpoint tie [5,5,5]->[10,20,30] maps to midpoint 20; singleton clamps. */
	{
		rast = rn_make_raster(3, 1, 0.0, 0.0, 1.0, -1.0, 0);
		ref = rn_make_raster(3, 1, 0.0, 0.0, 1.0, -1.0, 0);
		b_src = cu_add_band(rast, PT_64BF, 0, 0.0);
		b_ref = cu_add_band(ref, PT_64BF, 0, 0.0);
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 0, 0, 5.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 1, 0, 5.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 2, 0, 5.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 0, 0, 10.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 1, 0, 20.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 2, 0, 30.0, NULL));
		out = NULL;
		CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_HISTOGRAM, NULL, 0, &out));
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 0, 0, &v, &nd));
		CU_ASSERT_DOUBLE_EQUAL(v, 20.0, 1e-9);
		cu_free_raster(out);
		cu_free_raster(rast);
		cu_free_raster(ref);

		rast = rn_make_raster(3, 1, 0.0, 0.0, 1.0, -1.0, 0);
		ref = rn_make_raster(1, 1, 0.0, 0.0, 1.0, -1.0, 0);
		b_src = cu_add_band(rast, PT_64BF, 0, 0.0);
		b_ref = cu_add_band(ref, PT_64BF, 0, 0.0);
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 0, 0, 10.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 1, 0, 20.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 2, 0, 30.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 0, 0, 5.0, NULL));
		out = NULL;
		CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_HISTOGRAM, NULL, 0, &out));
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 2, 0, &v, &nd));
		CU_ASSERT_DOUBLE_EQUAL(v, 5.0, 1e-9);
		cu_free_raster(out);
		cu_free_raster(rast);
		cu_free_raster(ref);
	}

	/* Identical grid with large origin and small scale must preserve border pixels. */
	{
		rast = rn_make_raster(1, 3, 500000.0, 4650000.0, 1.0, -0.01, 32637);
		ref = rn_make_raster(1, 3, 500000.0, 4650000.0, 1.0, -0.01, 32637);
		b_src = cu_add_band(rast, PT_64BF, 0, 0.0);
		b_ref = cu_add_band(ref, PT_64BF, 0, 0.0);
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 0, 0, 10.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 0, 1, 20.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 0, 2, 30.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 0, 0, 110.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 0, 1, 120.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 0, 2, 130.0, NULL));
		out = NULL;
		CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_LINEAR, NULL, 0, &out));
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 0, 2, &v, &nd));
		CU_ASSERT_DOUBLE_EQUAL(v, 130.0, 1e-9);
		cu_free_raster(out);
		cu_free_raster(rast);
		cu_free_raster(ref);
	}

	/* Extreme finite PT_64BF mean_std must rescale instead of overflowing m2. */
	{
		rast = rn_make_raster(2, 1, 0.0, 0.0, 1.0, -1.0, 0);
		ref = rn_make_raster(2, 1, 0.0, 0.0, 1.0, -1.0, 0);
		b_src = cu_add_band(rast, PT_64BF, 0, 0.0);
		b_ref = cu_add_band(ref, PT_64BF, 0, 0.0);
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 0, 0, -1.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_src, 1, 0, 1.0, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 0, 0, -1e200, NULL));
		CU_ASSERT_TRUE(rt_band_set_pixel(b_ref, 1, 0, 1e200, NULL));
		out = NULL;
		CU_ASSERT_TRUE(rt_raster_radiometric_normalize(rast, ref, RT_RADNORM_MEAN_STD, NULL, 0, &out));
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 1, 0, &v, &nd));
		CU_ASSERT_DOUBLE_EQUAL(v, 1e200, 1e190);
		cu_free_raster(out);
		cu_free_raster(rast);
		cu_free_raster(ref);
	}
}

static void
test_radnorm_errors(void)
{
	rt_raster rast = rn_make_raster(2, 2, 0.0, 0.0, 1.0, -1.0, 32637);
	rt_raster ref_srid = rn_make_raster(2, 2, 0.0, 0.0, 1.0, -1.0, 4326);
	rt_raster ref_sing = rn_make_raster(2, 2, 0.0, 0.0, 0.0, 0.0, 32637);
	rt_raster ref_ok = rn_make_raster(2, 2, 0.0, 0.0, 1.0, -1.0, 32637);
	rt_raster out = NULL;
	int32_t dup_bands[2] = {1, 1};
	int32_t oob_bands[1] = {2};
	int32_t zero_bands[1] = {0};

	cu_add_band(rast, PT_8BUI, 0, 0.0);
	cu_add_band(ref_srid, PT_8BUI, 0, 0.0);
	cu_add_band(ref_sing, PT_8BUI, 0, 0.0);
	cu_add_band(ref_ok, PT_8BUI, 0, 0.0);

	CU_ASSERT_FALSE(rt_raster_radiometric_normalize(NULL, ref_ok, RT_RADNORM_LINEAR, NULL, 0, &out));
	CU_ASSERT_FALSE(rt_raster_radiometric_normalize(rast, NULL, RT_RADNORM_LINEAR, NULL, 0, &out));
	CU_ASSERT_FALSE(rt_raster_radiometric_normalize(rast, ref_ok, (rt_radnorm_method)99, NULL, 0, &out));
	CU_ASSERT_FALSE(rt_raster_radiometric_normalize(rast, ref_srid, RT_RADNORM_LINEAR, NULL, 0, &out));
	CU_ASSERT_FALSE(rt_raster_radiometric_normalize(rast, ref_sing, RT_RADNORM_LINEAR, NULL, 0, &out));
	CU_ASSERT_FALSE(rt_raster_radiometric_normalize(rast, ref_ok, RT_RADNORM_LINEAR, dup_bands, 2, &out));
	CU_ASSERT_FALSE(rt_raster_radiometric_normalize(rast, ref_ok, RT_RADNORM_LINEAR, oob_bands, 1, &out));
	CU_ASSERT_FALSE(rt_raster_radiometric_normalize(rast, ref_ok, RT_RADNORM_LINEAR, zero_bands, 1, &out));
	CU_ASSERT_FALSE(rt_raster_radiometric_normalize(rast, ref_ok, RT_RADNORM_LINEAR, dup_bands, 0, &out));

	cu_free_raster(rast);
	cu_free_raster(ref_srid);
	cu_free_raster(ref_sing);
	cu_free_raster(ref_ok);
}

void radnorm_suite_setup(void);
void
radnorm_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("radnorm", NULL, NULL);
	CU_add_test(suite, "test_radnorm_median_mad", test_radnorm_median_mad);
	CU_add_test(suite, "test_radnorm_median_mad_interrupt", test_radnorm_median_mad_interrupt);
	CU_add_test(suite, "test_radnorm_method_parsing", test_radnorm_method_parsing);
	CU_add_test(suite, "test_radnorm_linear_exact_and_outliers", test_radnorm_linear_exact_and_outliers);
	CU_add_test(
	    suite, "test_radnorm_linear_rma_gross_outliers_and_eiv", test_radnorm_linear_rma_gross_outliers_and_eiv);
	CU_add_test(suite, "test_radnorm_linear_fallbacks", test_radnorm_linear_fallbacks);
	CU_add_test(suite, "test_radnorm_mean_std", test_radnorm_mean_std);
	CU_add_test(suite, "test_radnorm_histogram_monotonic", test_radnorm_histogram_monotonic);
	CU_add_test(suite, "test_radnorm_multires_rotated_overlap", test_radnorm_multires_rotated_overlap);
	CU_add_test(suite, "test_radnorm_sample_cap", test_radnorm_sample_cap);
	CU_add_test(suite, "test_radnorm_zero_overlap_and_nodata_multiband", test_radnorm_zero_overlap_and_nodata_multiband);
	CU_add_test(suite, "test_radnorm_nodata_collision_avoidance", test_radnorm_nodata_collision_avoidance);
	CU_add_test(suite, "test_radnorm_errors", test_radnorm_errors);
}

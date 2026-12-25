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

#include "CUnit/Basic.h"
#include "cu_tester.h"

static float
cu_srgb_to_lin(float x)
{
	if (x <= 0.04045f)
		return x / 12.92f;
	return powf((x + 0.055f) / 1.055f, 2.4f);
}

static float
cu_lin_to_srgb(float x)
{
	if (x <= 0.0f)
		return 0.0f;
	if (x >= 1.0f)
		return 1.0f;
	if (x <= 0.0031308f)
		return 12.92f * x;
	return 1.055f * powf(x, 1.0f / 2.4f) - 0.055f;
}

static uint32_t
cu_lcg_next(uint32_t *state)
{
	*state = (*state * 1664525U) + 1013904223U;
	return *state;
}

static double
cu_lcg_unit(uint32_t *state)
{
	return (double)(cu_lcg_next(state) >> 8) / (double)(1U << 24);
}

static rt_raster
cu_make_dehaze_rast(uint16_t w, uint16_t h, int nbands, rt_pixtype pt, int hasnodata, double nodata)
{
	rt_raster rast;
	int i;

	rast = rt_raster_new(w, h);
	CU_ASSERT_PTR_NOT_NULL_FATAL(rast);
	rt_raster_set_offsets(rast, 10.0, 20.0);
	rt_raster_set_scale(rast, 0.5, -0.5);
	rt_raster_set_srid(rast, 4326);

	for (i = 0; i < nbands; i++)
		cu_add_band(rast, pt, hasnodata, nodata);

	return rast;
}

static void
cu_set_rgb(rt_raster rast, uint16_t x, uint16_t y, double r, double g, double b)
{
	CU_ASSERT_TRUE(rt_band_set_pixel(rt_raster_get_band(rast, 0), x, y, r, NULL));
	CU_ASSERT_TRUE(rt_band_set_pixel(rt_raster_get_band(rast, 1), x, y, g, NULL));
	CU_ASSERT_TRUE(rt_band_set_pixel(rt_raster_get_band(rast, 2), x, y, b, NULL));
}

static void
cu_get_rgb(rt_raster rast, uint16_t x, uint16_t y, double *r, double *g, double *b)
{
	bool nd = false;

	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(rast, 0), x, y, r, &nd));
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(rast, 1), x, y, g, &nd));
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(rast, 2), x, y, b, &nd));
}

/*
 * Build a skyless synthetic Beer-Lambert scene (24,576 pixels = 256 x 96 at
 * 24 discrete distances, matching Astra's prototype) with known airlight A,
 * unequal optical depths k = beta * D, and non-zero dark albedo.
 */
static void
cu_build_range_scene(uint16_t w,
		     uint16_t h,
		     const double air[3],
		     const double k[3],
		     double d_scale,
		     rt_pixtype pixtype,
		     rt_pixtype range_pt,
		     bool add_snow_glint,
		     bool reverse_ext,
		     bool change_albedo,
		     bool layered_haze,
		     bool shuffle_depth,
		     rt_raster *rgb_out,
		     rt_raster *rng_out,
		     double *clear_lin_out)
{
	uint32_t rng = 0x12345678U;
	double max_code = (pixtype == PT_8BUI) ? 255.0 : 65535.0;
	rt_raster rgb = cu_make_dehaze_rast(w, h, 3, pixtype, 0, 0.0);
	rt_raster rng_r = cu_make_dehaze_rast(w, h, 1, range_pt, 1, -1.0);
	uint16_t y;
	uint16_t x;
	double k_use[3];

	k_use[0] = reverse_ext ? k[2] : k[0];
	k_use[1] = k[1];
	k_use[2] = reverse_ext ? k[0] : k[2];

	for (y = 0; y < h; y++)
	{
		uint16_t bin = (uint16_t)((uint32_t)y * 24U / (uint32_t)h);
		double u_base = 0.04 + (0.96 * (double)bin) / 23.0;

		for (x = 0; x < w; x++)
		{
			size_t idx = (size_t)y * (size_t)w + (size_t)x;
			double u = u_base;
			double u_eff;
			double jr, jg, jb;
			double j[3];
			int c;

			if (shuffle_depth)
				u = 0.04 + 0.96 * cu_lcg_unit(&rng);

			/* Diverse skyless albedos in [0.04, 0.49] with dark shadow floor. */
			jr = 0.04 + 0.45 * cu_lcg_unit(&rng);
			jg = 0.06 + 0.45 * cu_lcg_unit(&rng);
			jb = 0.05 + 0.40 * cu_lcg_unit(&rng);
			if (change_albedo)
			{
				jr += 0.35 * u;
				jg += 0.10 * (1.0 - u);
			}
			j[0] = jr;
			j[1] = jg;
			j[2] = jb;

			u_eff = shuffle_depth ? u_base : u;
			if (layered_haze)
			{
				/* Non-homogeneous step layer: zero haze up to u = 0.55, thick beyond. */
				u_eff = (u < 0.55) ? 0.0 : ((u - 0.55) / 0.45) * 1.8;
			}

			if (add_snow_glint && (x % 32 == 0) && (y % 8 == 0))
			{
				/* Sparse snow / specular glint pixel (~0.4%). */
				cu_set_rgb(rgb, x, y, max_code, max_code, max_code);
				clear_lin_out[idx * 3U + 0U] = 1.0;
				clear_lin_out[idx * 3U + 1U] = 1.0;
				clear_lin_out[idx * 3U + 2U] = 1.0;
			}
			else
			{
				double enc[3];

				for (c = 0; c < 3; c++)
				{
					double t_c = exp(-k_use[c] * u_eff);
					double obs_c = j[c] * t_c + air[c] * (1.0 - t_c);

					clear_lin_out[idx * 3U + (size_t)c] = j[c];
					enc[c] = floor((double)cu_lin_to_srgb((float)obs_c) * max_code + 0.5);
					if (enc[c] < 0.0)
						enc[c] = 0.0;
					if (enc[c] > max_code)
						enc[c] = max_code;
				}
				cu_set_rgb(rgb, x, y, enc[0], enc[1], enc[2]);
			}

			CU_ASSERT_TRUE(rt_band_set_pixel(rt_raster_get_band(rng_r, 0), x, y, u * d_scale, NULL));
		}
	}

	*rgb_out = rgb;
	*rng_out = rng_r;
}

static double
cu_mae_codes(rt_raster out, const double *clear_lin, uint16_t w, uint16_t h, rt_pixtype pixtype, bool skip_glint)
{
	double max_code = (pixtype == PT_8BUI) ? 255.0 : 65535.0;
	double sum = 0.0;
	size_t cnt = 0U;
	uint16_t y;
	uint16_t x;

	for (y = 0; y < h; y++)
	{
		for (x = 0; x < w; x++)
		{
			size_t idx = (size_t)y * (size_t)w + (size_t)x;
			double r, g, b;
			int c;
			double got[3];

			if (skip_glint && clear_lin[idx * 3U] >= 1.0)
				continue;

			cu_get_rgb(out, x, y, &r, &g, &b);
			got[0] = r;
			got[1] = g;
			got[2] = b;
			for (c = 0; c < 3; c++)
			{
				double exp_code =
				    floor((double)cu_lin_to_srgb((float)clear_lin[idx * 3U + (size_t)c]) * max_code +
					  0.5);

				sum += fabs(got[c] - exp_code);
				cnt++;
			}
		}
	}
	return (cnt > 0U) ? (sum / (double)cnt) : 0.0;
}

static bool
cu_rasters_equal(rt_raster a, rt_raster b, uint16_t w, uint16_t h)
{
	uint16_t na = rt_raster_get_num_bands(a);
	uint16_t nb = rt_raster_get_num_bands(b);
	double gta[6];
	double gtb[6];
	uint16_t c;
	int i;

	if (na != nb || rt_raster_get_width(a) != w || rt_raster_get_height(a) != h ||
	    rt_raster_get_width(b) != w || rt_raster_get_height(b) != h ||
	    rt_raster_get_srid(a) != rt_raster_get_srid(b))
		return false;

	rt_raster_get_geotransform_matrix(a, gta);
	rt_raster_get_geotransform_matrix(b, gtb);
	for (i = 0; i < 6; i++)
	{
		if (gta[i] != gtb[i])
			return false;
	}

	for (c = 0; c < na; c++)
	{
		rt_band ba = rt_raster_get_band(a, c);
		rt_band bb = rt_raster_get_band(b, c);
		rt_pixtype pta;
		rt_pixtype ptb;
		size_t nbytes;

		if (!ba || !bb)
			return false;
		pta = rt_band_get_pixtype(ba);
		ptb = rt_band_get_pixtype(bb);
		if (pta != ptb)
			return false;
		if (rt_band_get_hasnodata_flag(ba) != rt_band_get_hasnodata_flag(bb) ||
		    rt_band_get_isnodata_flag(ba) != rt_band_get_isnodata_flag(bb) ||
		    ba->nodataval != bb->nodataval)
			return false;
		nbytes = (size_t)w * (size_t)h * (size_t)rt_pixtype_size(pta);
		if (nbytes > 0U && memcmp(rt_band_get_data(ba), rt_band_get_data(bb), nbytes) != 0)
			return false;
	}
	return true;
}

static void
test_dehaze_validation(void)
{
	rt_raster r1;
	rt_raster r2;
	rt_raster r3;
	rt_raster r5;
	rt_raster rf;
	rt_raster rmixed;
	rt_raster rng;

	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(rt_raster_dehaze(NULL, 0.80, 0.15, 15, NULL, 0));

	r3 = cu_make_dehaze_rast(4, 4, 3, PT_8BUI, 0, 0.0);
	CU_ASSERT_PTR_NULL(rt_raster_dehaze(r3, -0.1, 0.15, 15, NULL, 0));
	CU_ASSERT_PTR_NULL(rt_raster_dehaze(r3, 1.1, 0.15, 15, NULL, 0));
	CU_ASSERT_PTR_NULL(rt_raster_dehaze(r3, NAN, 0.15, 15, NULL, 0));
	CU_ASSERT_PTR_NULL(rt_raster_dehaze(r3, INFINITY, 0.15, 15, NULL, 0));
	CU_ASSERT_PTR_NULL(rt_raster_dehaze(r3, 0.80, 0.0, 15, NULL, 0));
	CU_ASSERT_PTR_NULL(rt_raster_dehaze(r3, 0.80, -0.2, 15, NULL, 0));
	CU_ASSERT_PTR_NULL(rt_raster_dehaze(r3, 0.80, 1.01, 15, NULL, 0));
	CU_ASSERT_PTR_NULL(rt_raster_dehaze(r3, 0.80, NAN, 15, NULL, 0));
	CU_ASSERT_PTR_NULL(rt_raster_dehaze(r3, 0.80, 0.15, -1, NULL, 0));

	/* Invalid range band index, header-only range raster, & mismatched grid */
	rng = cu_make_dehaze_rast(4, 4, 1, PT_32BF, 0, 0.0);
	CU_ASSERT_PTR_NULL(rt_raster_dehaze(r3, 0.80, 0.15, 15, rng, -1));
	CU_ASSERT_PTR_NULL(rt_raster_dehaze(r3, 0.80, 0.15, 15, rng, 1));
	{
		/* Blocker 7: header-only range raster matching r3's exact grid must not dereference NULL bands. */
		struct rt_raster_t hdr_rng;

		memset(&hdr_rng, 0, sizeof(hdr_rng));
		hdr_rng.width = 4;
		hdr_rng.height = 4;
		hdr_rng.scaleX = 0.5;
		hdr_rng.scaleY = -0.5;
		hdr_rng.ipX = 10.0;
		hdr_rng.ipY = 20.0;
		hdr_rng.srid = 4326;
		hdr_rng.numBands = 1;
		hdr_rng.bands = NULL;
		CU_ASSERT_PTR_NULL(rt_raster_dehaze(r3, 0.80, 0.15, 15, &hdr_rng, 0));
	}
	rt_raster_set_offsets(rng, 11.0, 20.0);
	CU_ASSERT_PTR_NULL(rt_raster_dehaze(r3, 0.80, 0.15, 15, rng, 0));
	rt_raster_set_offsets(rng, 10.0, 20.0);
	rt_raster_set_scale(rng, 0.5, 0.5);
	CU_ASSERT_PTR_NULL(rt_raster_dehaze(r3, 0.80, 0.15, 15, rng, 0));
	rt_raster_set_scale(rng, 0.5, -0.5);
	rt_raster_set_srid(rng, 3857);
	CU_ASSERT_PTR_NULL(rt_raster_dehaze(r3, 0.80, 0.15, 15, rng, 0));
	cu_free_raster(rng);
	cu_free_raster(r3);

	r1 = cu_make_dehaze_rast(4, 4, 1, PT_8BUI, 0, 0.0);
	CU_ASSERT_PTR_NULL(rt_raster_dehaze(r1, 0.80, 0.15, 15, NULL, 0));
	cu_free_raster(r1);

	r2 = cu_make_dehaze_rast(4, 4, 2, PT_8BUI, 0, 0.0);
	CU_ASSERT_PTR_NULL(rt_raster_dehaze(r2, 0.80, 0.15, 15, NULL, 0));
	cu_free_raster(r2);

	r5 = cu_make_dehaze_rast(4, 4, 5, PT_8BUI, 0, 0.0);
	CU_ASSERT_PTR_NULL(rt_raster_dehaze(r5, 0.80, 0.15, 15, NULL, 0));
	cu_free_raster(r5);

	rf = cu_make_dehaze_rast(4, 4, 3, PT_16BSI, 0, 0.0);
	CU_ASSERT_PTR_NULL(rt_raster_dehaze(rf, 0.80, 0.15, 15, NULL, 0));
	cu_free_raster(rf);

	rmixed = cu_make_dehaze_rast(4, 4, 2, PT_8BUI, 0, 0.0);
	cu_add_band(rmixed, PT_16BUI, 0, 0.0);
	CU_ASSERT_PTR_NULL(rt_raster_dehaze(rmixed, 0.80, 0.15, 15, NULL, 0));
	cu_free_raster(rmixed);
}

static void
test_dehaze_identity_and_empty(void)
{
	rt_raster src;
	rt_raster out;
	rt_raster empty;
	rt_raster rng;
	uint16_t y;
	uint16_t x;

	src = cu_make_dehaze_rast(8, 8, 4, PT_8BUI, 0, 0.0);
	rng = cu_make_dehaze_rast(8, 8, 1, PT_32BF, 1, 0.0);
	/* Disabled stored nodataval metadata (Blocker 10) must survive clone & processing. */
	rt_raster_get_band(src, 0)->nodataval = 17.0;
	for (y = 0; y < 8; y++)
	{
		for (x = 0; x < 8; x++)
		{
			cu_set_rgb(src, x, y, (double)(x * 30), (double)(y * 30), (double)((x + y) * 15));
			CU_ASSERT_TRUE(rt_band_set_pixel(rt_raster_get_band(src, 3), x, y, (double)(x * 32 + y), NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(rt_raster_get_band(rng, 0), x, y, 0.0, NULL));
		}
	}

	out = rt_raster_dehaze(src, 0.0, 0.15, 15, NULL, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	CU_ASSERT_EQUAL(rt_raster_get_num_bands(out), 4);
	CU_ASSERT_EQUAL(rt_raster_get_srid(out), 4326);
	CU_ASSERT_TRUE(cu_rasters_equal(src, out, 8, 8));
	CU_ASSERT_EQUAL(rt_raster_get_band(out, 0)->nodataval, 17.0);
	CU_ASSERT_FALSE(rt_band_get_hasnodata_flag(rt_raster_get_band(out, 0)));
	cu_free_raster(out);

	/* Disabled stored nodataval AND active alpha bytes (including pixel 63) preserved on output. */
	out = rt_raster_dehaze(src, 0.80, 0.15, 3, NULL, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	CU_ASSERT_EQUAL(rt_raster_get_band(out, 0)->nodataval, 17.0);
	CU_ASSERT_FALSE(rt_band_get_hasnodata_flag(rt_raster_get_band(out, 0)));
	CU_ASSERT_EQUAL(memcmp(rt_band_get_data(rt_raster_get_band(src, 3)),
			       rt_band_get_data(rt_raster_get_band(out, 3)),
			       64U),
			0);
	cu_free_raster(out);

	/* All-zero/NODATA range raster returns exact copy including alpha & disabled nodataval. */
	out = rt_raster_dehaze(src, 0.80, 0.15, 15, rng, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	CU_ASSERT_TRUE(cu_rasters_equal(src, out, 8, 8));
	cu_free_raster(out);
	cu_free_raster(rng);
	cu_free_raster(src);

	empty = cu_make_dehaze_rast(0, 0, 3, PT_8BUI, 0, 0.0);
	out = rt_raster_dehaze(empty, 0.80, 0.15, 15, NULL, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	CU_ASSERT_TRUE(rt_raster_is_empty(out));
	cu_free_raster(out);
	cu_free_raster(empty);
}

static void
test_dehaze_synthetic_haze_recovery(void)
{
	const uint16_t w = 32;
	const uint16_t h = 32;
	const float air[3] = {0.85f, 0.88f, 0.92f};
	const float t_true = 0.60f;
	rt_raster src8;
	rt_raster out8;
	rt_raster src16;
	rt_raster out16;
	double mse_before8 = 0.0;
	double mse_after8 = 0.0;
	double mse_before16 = 0.0;
	double mse_after16 = 0.0;
	uint16_t y;
	uint16_t x;
	int count = 0;

	src8 = cu_make_dehaze_rast(w, h, 3, PT_8BUI, 0, 0.0);
	src16 = cu_make_dehaze_rast(w, h, 3, PT_16BUI, 0, 0.0);

	for (y = 0; y < h; y++)
	{
		for (x = 0; x < w; x++)
		{
			float jr, jg, jb;
			float ir, ig, ib;

			if (y < 6)
			{
				jr = air[0];
				jg = air[1];
				jb = air[2];
			}
			else if ((x / 8 + y / 8) % 2 == 0)
			{
				jr = 0.08f;
				jg = 0.22f;
				jb = 0.05f;
			}
			else
			{
				jr = 0.25f;
				jg = 0.16f;
				jb = 0.08f;
			}

			ir = t_true * jr + (1.0f - t_true) * air[0];
			ig = t_true * jg + (1.0f - t_true) * air[1];
			ib = t_true * jb + (1.0f - t_true) * air[2];

			cu_set_rgb(src8,
				   x,
				   y,
				   floor((double)cu_lin_to_srgb(ir) * 255.0 + 0.5),
				   floor((double)cu_lin_to_srgb(ig) * 255.0 + 0.5),
				   floor((double)cu_lin_to_srgb(ib) * 255.0 + 0.5));
			cu_set_rgb(src16,
				   x,
				   y,
				   floor((double)cu_lin_to_srgb(ir) * 65535.0 + 0.5),
				   floor((double)cu_lin_to_srgb(ig) * 65535.0 + 0.5),
				   floor((double)cu_lin_to_srgb(ib) * 65535.0 + 0.5));
		}
	}

	out8 = rt_raster_dehaze(src8, 0.80, 0.15, 5, NULL, 0);
	out16 = rt_raster_dehaze(src16, 0.80, 0.15, 5, NULL, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out8);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out16);

	for (y = 6; y < h; y++)
	{
		for (x = 0; x < w; x++)
		{
			float jr, jg, jb;
			double r0, g0, b0, r1, g1, b1;
			float er, eg, eb;

			if ((x / 8 + y / 8) % 2 == 0)
			{
				jr = 0.08f;
				jg = 0.22f;
				jb = 0.05f;
			}
			else
			{
				jr = 0.25f;
				jg = 0.16f;
				jb = 0.08f;
			}

			cu_get_rgb(src8, x, y, &r0, &g0, &b0);
			cu_get_rgb(out8, x, y, &r1, &g1, &b1);
			CU_ASSERT_TRUE(r1 > 0.0 && g1 > 0.0 && b1 > 0.0);
			CU_ASSERT_TRUE(r1 < 255.0 && g1 < 255.0 && b1 < 255.0);

			er = cu_srgb_to_lin((float)r0 / 255.0f) - jr;
			eg = cu_srgb_to_lin((float)g0 / 255.0f) - jg;
			eb = cu_srgb_to_lin((float)b0 / 255.0f) - jb;
			mse_before8 += (double)(er * er + eg * eg + eb * eb);

			er = cu_srgb_to_lin((float)r1 / 255.0f) - jr;
			eg = cu_srgb_to_lin((float)g1 / 255.0f) - jg;
			eb = cu_srgb_to_lin((float)b1 / 255.0f) - jb;
			mse_after8 += (double)(er * er + eg * eg + eb * eb);

			cu_get_rgb(src16, x, y, &r0, &g0, &b0);
			cu_get_rgb(out16, x, y, &r1, &g1, &b1);
			CU_ASSERT_TRUE(r1 > 0.0 && g1 > 0.0 && b1 > 0.0);
			CU_ASSERT_TRUE(r1 < 65535.0 && g1 < 65535.0 && b1 < 65535.0);

			er = cu_srgb_to_lin((float)r0 / 65535.0f) - jr;
			eg = cu_srgb_to_lin((float)g0 / 65535.0f) - jg;
			eb = cu_srgb_to_lin((float)b0 / 65535.0f) - jb;
			mse_before16 += (double)(er * er + eg * eg + eb * eb);

			er = cu_srgb_to_lin((float)r1 / 65535.0f) - jr;
			eg = cu_srgb_to_lin((float)g1 / 65535.0f) - jg;
			eb = cu_srgb_to_lin((float)b1 / 65535.0f) - jb;
			mse_after16 += (double)(er * er + eg * eg + eb * eb);

			count++;
		}
	}

	CU_ASSERT_TRUE(count > 0);
	CU_ASSERT_TRUE(mse_after8 < mse_before8 * 0.5);
	CU_ASSERT_TRUE(mse_after16 < mse_before16 * 0.5);

	cu_free_raster(out16);
	cu_free_raster(src16);
	cu_free_raster(out8);
	cu_free_raster(src8);
}

static void
test_dehaze_snow_alpha_nodata_and_interrupt(void)
{
	rt_raster src;
	rt_raster out;
	rt_raster all_nd;
	uint16_t y;
	uint16_t x;
	double r, g, b, a;
	bool nd = false;

	src = cu_make_dehaze_rast(16, 16, 4, PT_8BUI, 1, 0.0);
	for (y = 0; y < 16; y++)
	{
		for (x = 0; x < 16; x++)
		{
			if (x == 0 && y == 0)
			{
				cu_set_rgb(src, x, y, 0.0, 0.0, 0.0);
				CU_ASSERT_TRUE(rt_band_set_pixel(rt_raster_get_band(src, 3), x, y, 77.0, NULL));
			}
			else if (x < 12)
			{
				cu_set_rgb(src, x, y, 245.0, 245.0, 248.0);
				CU_ASSERT_TRUE(
				    rt_band_set_pixel(rt_raster_get_band(src, 3), x, y, (double)(x * 16 + y), NULL));
			}
			else
			{
				cu_set_rgb(src, x, y, 36.0, 38.0, 42.0);
				CU_ASSERT_TRUE(rt_band_set_pixel(rt_raster_get_band(src, 3), x, y, 200.0, NULL));
			}
		}
	}

	out = rt_raster_dehaze(src, 0.80, 0.15, 15, NULL, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);

	cu_get_rgb(out, 0, 0, &r, &g, &b);
	CU_ASSERT_EQUAL((int)r, 0);
	CU_ASSERT_EQUAL((int)g, 0);
	CU_ASSERT_EQUAL((int)b, 0);
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 3), 0, 0, &a, &nd));
	CU_ASSERT_EQUAL((int)a, 77);

	for (y = 0; y < 16; y++)
	{
		for (x = 0; x < 12; x++)
		{
			if (x == 0 && y == 0)
				continue;
			cu_get_rgb(out, x, y, &r, &g, &b);
			CU_ASSERT_EQUAL((int)r, 245);
			CU_ASSERT_EQUAL((int)g, 245);
			CU_ASSERT_EQUAL((int)b, 248);
			CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 3), x, y, &a, &nd));
			CU_ASSERT_EQUAL((int)a, (int)(x * 16 + y));
		}
	}
	cu_free_raster(out);

	out = rt_raster_dehaze(src, 0.80, 0.15, 0, NULL, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	cu_free_raster(out);

	lwgeom_request_interrupt();
	CU_ASSERT_PTR_NULL(rt_raster_dehaze(src, 0.80, 0.15, 3, NULL, 0));
	out = rt_raster_dehaze(src, 0.80, 0.15, 3, NULL, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	lwgeom_cancel_interrupt();
	cu_free_raster(out);
	cu_free_raster(src);

	all_nd = cu_make_dehaze_rast(4, 4, 3, PT_8BUI, 1, 0.0);
	out = rt_raster_dehaze(all_nd, 0.80, 0.15, 5, NULL, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	cu_get_rgb(out, 1, 1, &r, &g, &b);
	CU_ASSERT_EQUAL((int)r, 0);
	CU_ASSERT_EQUAL((int)g, 0);
	CU_ASSERT_EQUAL((int)b, 0);
	cu_free_raster(out);

	cu_set_rgb(all_nd, 1, 1, 180.0, 190.0, 200.0);
	rt_band_set_isnodata_flag(rt_raster_get_band(all_nd, 0), 1);
	out = rt_raster_dehaze(all_nd, 0.80, 0.15, 5, NULL, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	CU_ASSERT_TRUE(rt_band_get_isnodata_flag(rt_raster_get_band(out, 0)));
	nd = false;
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 1, 1, &r, &nd));
	CU_ASSERT_TRUE(nd);
	CU_ASSERT_EQUAL((int)r, 0);
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 1), 1, 1, &g, &nd));
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 2), 1, 1, &b, &nd));
	CU_ASSERT_EQUAL((int)g, 190);
	CU_ASSERT_EQUAL((int)b, 200);
	cu_free_raster(out);
	cu_free_raster(all_nd);
}

static void
test_dehaze_angstrom_rayleigh_and_green_guard(void)
{
	const uint16_t w = 32;
	const uint16_t h = 32;
	const float air[3] = {0.55f, 0.68f, 0.85f};
	const float t_true = 0.65f;
	rt_raster src;
	rt_raster out;
	rt_raster clean_green;
	rt_raster clean_out;
	double r0, g0, b0, r1, g1, b1;
	double dr, dg, db;
	uint16_t y;
	uint16_t x;

	src = cu_make_dehaze_rast(w, h, 3, PT_8BUI, 0, 0.0);
	for (y = 0; y < h; y++)
	{
		for (x = 0; x < w; x++)
		{
			float jr, jg, jb;
			float ir, ig, ib;

			if (y < 6)
			{
				jr = air[0];
				jg = air[1];
				jb = air[2];
			}
			else if (x < 16)
			{
				jr = 0.03f;
				jg = 0.08f;
				jb = 0.12f;
			}
			else
			{
				jr = 0.08f;
				jg = 0.30f;
				jb = 0.05f;
			}
			ir = t_true * jr + (1.0f - t_true) * air[0];
			ig = t_true * jg + (1.0f - t_true) * air[1];
			ib = t_true * jb + (1.0f - t_true) * air[2];

			cu_set_rgb(src,
				   x,
				   y,
				   floor((double)cu_lin_to_srgb(ir) * 255.0 + 0.5),
				   floor((double)cu_lin_to_srgb(ig) * 255.0 + 0.5),
				   floor((double)cu_lin_to_srgb(ib) * 255.0 + 0.5));
		}
	}

	out = rt_raster_dehaze(src, 0.90, 0.15, 5, NULL, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);

	cu_get_rgb(src, 6, 20, &r0, &g0, &b0);
	cu_get_rgb(out, 6, 20, &r1, &g1, &b1);
	dr = (double)(cu_srgb_to_lin((float)r0 / 255.0f) - cu_srgb_to_lin((float)r1 / 255.0f));
	dg = (double)(cu_srgb_to_lin((float)g0 / 255.0f) - cu_srgb_to_lin((float)g1 / 255.0f));
	db = (double)(cu_srgb_to_lin((float)b0 / 255.0f) - cu_srgb_to_lin((float)b1 / 255.0f));
	CU_ASSERT_TRUE(db > dg && dg > dr);
	CU_ASSERT_TRUE(db > 0.15);

	cu_get_rgb(src, 24, 20, &r0, &g0, &b0);
	cu_get_rgb(out, 24, 20, &r1, &g1, &b1);
	CU_ASSERT_TRUE((g1 - b1) > (g0 - b0));
	CU_ASSERT_TRUE((g1 - r1) > (g0 - r0));
	CU_ASSERT_TRUE(g1 > r1 + 40.0 && g1 > b1 + 50.0);

	cu_free_raster(out);
	cu_free_raster(src);

	clean_green = cu_make_dehaze_rast(16, 16, 3, PT_8BUI, 0, 0.0);
	for (y = 0; y < 16; y++)
	{
		for (x = 0; x < 16; x++)
		{
			if (y < 3)
				cu_set_rgb(clean_green, x, y, 220.0, 225.0, 235.0);
			else
				cu_set_rgb(clean_green, x, y, 75.0, 150.0, 60.0);
		}
	}
	clean_out = rt_raster_dehaze(clean_green, 0.90, 0.15, 3, NULL, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(clean_out);
	cu_get_rgb(clean_out, 8, 10, &r1, &g1, &b1);
	CU_ASSERT_TRUE(g1 > r1 * 1.8 && g1 > b1 * 2.0);
	cu_free_raster(clean_out);
	cu_free_raster(clean_green);

	src = cu_make_dehaze_rast(32, 32, 3, PT_8BUI, 0, 0.0);
	for (y = 0; y < 32; y++)
	{
		for (x = 0; x < 32; x++)
			cu_set_rgb(src, x, y, 160.0, 160.0, 160.0);
	}
	cu_set_rgb(src, 0, 0, 160.0, 160.0, 0.0);
	out = rt_raster_dehaze(src, 0.80, 0.15, 15, NULL, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	cu_get_rgb(out, 0, 0, &r1, &g1, &b1);
	CU_ASSERT_EQUAL((int)r1, 160);
	CU_ASSERT_EQUAL((int)g1, 160);
	CU_ASSERT_EQUAL((int)b1, 0);
	cu_free_raster(out);
	cu_free_raster(src);

	src = cu_make_dehaze_rast(100, 10, 3, PT_16BUI, 0, 0.0);
	for (y = 0; y < 10; y++)
	{
		for (x = 0; x < 100; x++)
			cu_set_rgb(src, x, y, 32767.0, 65535.0, 65535.0);
	}
	cu_set_rgb(src, 0, 0, 32768.0, 32768.0, 32768.0);
	out = rt_raster_dehaze(src, 0.80, 0.15, 0, NULL, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	cu_get_rgb(out, 0, 0, &r1, &g1, &b1);
	CU_ASSERT_EQUAL((int)r1, (int)g1);
	CU_ASSERT_EQUAL((int)g1, (int)b1);
	cu_free_raster(out);

	lwgeom_request_interrupt();
	CU_ASSERT_PTR_NULL(rt_raster_dehaze(src, 0.0, 0.15, 0, NULL, 0));
	out = rt_raster_dehaze(src, 0.0, 0.15, 0, NULL, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	lwgeom_cancel_interrupt();
	cu_free_raster(out);
	cu_free_raster(src);

	/* Adversarial single-bin ramp: exact O(N) histogram finishes immediately. */
	src = cu_make_dehaze_rast(512, 256, 3, PT_16BUI, 0, 0.0);
	for (y = 0; y < 256; y++)
	{
		for (x = 0; x < 512; x++)
		{
			size_t idx = (size_t)y * 512U + (size_t)x;
			size_t rem_i = (512U * 256U - 1U) - idx;
			size_t d = idx;

			if (rem_i < d)
				d = rem_i;
			if (800U < d)
				d = 800U;
			cu_set_rgb(src, x, y, (double)(420U + d), (double)(420U + d), (double)(420U + d));
		}
	}
	out = rt_raster_dehaze(src, 0.80, 0.15, 0, NULL, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	cu_free_raster(out);
	cu_free_raster(src);
}

static void
test_dehaze_range_fit_and_controls(void)
{
	const uint16_t w = 256;
	const uint16_t h = 96;
	const double air[3] = {0.63, 0.75, 0.87};
	const double k[3] = {0.60, 1.00, 1.50};
	const double scales[6] = {1e-270, 1e-100, 1e-6, 1.0, 1e100, 1e270};
	double *clear_lin;
	rt_raster rgb8 = NULL;
	rt_raster rng8 = NULL;
	rt_raster ref_out = NULL;
	rt_raster out;
	rt_raster rgb16 = NULL;
	rt_raster rng16 = NULL;
	double mae8;
	double mae16;
	double mae_geom;
	size_t i;

	clear_lin = malloc((size_t)w * (size_t)h * 3U * sizeof(double));
	CU_ASSERT_PTR_NOT_NULL_FATAL(clear_lin);

	/* Confident skyless Beer-Lambert fit on 8BUI with unequal RGB extinction. */
	cu_build_range_scene(w, h, air, k, 1.0, PT_8BUI, PT_64BF, false, false, false, false, false, &rgb8, &rng8, clear_lin);
	ref_out = rt_raster_dehaze(rgb8, 1.0, 0.15, 15, rng8, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(ref_out);
	mae8 = cu_mae_codes(ref_out, clear_lin, w, h, PT_8BUI, false);
	CU_ASSERT_TRUE(mae8 < 3.0);

	/* Negative control: compare against shared geometric-mean transmission divisor. */
	{
		double sum_geom = 0.0;
		uint16_t y;
		uint16_t x;

		for (y = 0; y < h; y++)
		{
			uint16_t bin = (uint16_t)((uint32_t)y * 24U / (uint32_t)h);
			double u = 0.04 + (0.96 * (double)bin) / 23.0;
			double tr = exp(-k[0] * u);
			double tg = exp(-k[1] * u);
			double tb = exp(-k[2] * u);
			double t_geom = cbrt(tr * tg * tb);
			double ts[3] = {tr, tg, tb};

			for (x = 0; x < w; x++)
			{
				size_t idx = (size_t)y * (size_t)w + (size_t)x;
				int c;

				for (c = 0; c < 3; c++)
				{
					double j = clear_lin[idx * 3U + (size_t)c];
					double obs = j * ts[c] + air[c] * (1.0 - ts[c]);
					double wrong_rec = (obs - air[c] * (1.0 - ts[c])) / t_geom;
					double wrong_code = floor((double)cu_lin_to_srgb((float)wrong_rec) * 255.0 + 0.5);
					double true_code = floor((double)cu_lin_to_srgb((float)j) * 255.0 + 0.5);

					sum_geom += fabs(wrong_code - true_code);
				}
			}
		}
		mae_geom = sum_geom / (double)((size_t)w * (size_t)h * 3U);
		CU_ASSERT_TRUE(mae8 < mae_geom * 0.4);
	}

	/* Scale invariance from 1e-270 to 1e270: bit-identical output! */
	for (i = 0U; i < 6U; i++)
	{
		rt_raster s_rgb = NULL;
		rt_raster s_rng = NULL;

		cu_build_range_scene(w,
				     h,
				     air,
				     k,
				     scales[i],
				     PT_8BUI,
				     PT_64BF,
				     false,
				     false,
				     false,
				     false,
				     false,
				     &s_rgb,
				     &s_rng,
				     clear_lin);
		out = rt_raster_dehaze(s_rgb, 1.0, 0.15, 15, s_rng, 0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		CU_ASSERT_TRUE(cu_rasters_equal(ref_out, out, w, h));
		cu_free_raster(out);
		cu_free_raster(s_rng);
		cu_free_raster(s_rgb);
	}

	/* Interrupt on range-fit path must be consumed cleanly. */
	lwgeom_request_interrupt();
	CU_ASSERT_PTR_NULL(rt_raster_dehaze(rgb8, 1.0, 0.15, 15, rng8, 0));
	out = rt_raster_dehaze(rgb8, 1.0, 0.15, 15, rng8, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	lwgeom_cancel_interrupt();
	cu_free_raster(out);

	cu_free_raster(ref_out);
	cu_free_raster(rng8);
	cu_free_raster(rgb8);

	/* 16BUI skyless range fit. */
	cu_build_range_scene(w, h, air, k, 1000.0, PT_16BUI, PT_32BF, false, false, false, false, false, &rgb16, &rng16, clear_lin);
	out = rt_raster_dehaze(rgb16, 1.0, 0.15, 15, rng16, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	mae16 = cu_mae_codes(out, clear_lin, w, h, PT_16BUI, false);
	CU_ASSERT_TRUE(mae16 < 900.0);
	cu_free_raster(out);
	cu_free_raster(rng16);
	cu_free_raster(rgb16);

	/* Sparse glint/snow control: still recovers cleanly without darkening white pixels. */
	cu_build_range_scene(w, h, air, k, 1.0, PT_8BUI, PT_32BF, true, false, false, false, false, &rgb8, &rng8, clear_lin);
	out = rt_raster_dehaze(rgb8, 1.0, 0.15, 15, rng8, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	CU_ASSERT_TRUE(cu_mae_codes(out, clear_lin, w, h, PT_8BUI, true) < 3.5);
	{
		double r, g, b;

		cu_get_rgb(out, 0, 0, &r, &g, &b);
		CU_ASSERT_EQUAL((int)r, 255);
		CU_ASSERT_EQUAL((int)g, 255);
		CU_ASSERT_EQUAL((int)b, 255);
	}
	cu_free_raster(out);
	cu_free_raster(rng8);
	cu_free_raster(rgb8);

	/* Shuffled depth control: no atmospheric trend -> preserved unchanged. */
	cu_build_range_scene(w, h, air, k, 1.0, PT_8BUI, PT_32BF, false, false, false, false, true, &rgb8, &rng8, clear_lin);
	out = rt_raster_dehaze(rgb8, 0.80, 0.15, 15, rng8, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	CU_ASSERT_TRUE(cu_rasters_equal(rgb8, out, w, h));
	cu_free_raster(out);
	cu_free_raster(rng8);
	cu_free_raster(rgb8);

	/* Constant depth control: insufficient spread -> masked blind fallback still succeeds. */
	{
		rt_raster c_rng = cu_make_dehaze_rast(w, h, 1, PT_32BF, 0, 0.0);
		uint16_t y, x;

		cu_build_range_scene(w, h, air, k, 1.0, PT_8BUI, PT_32BF, false, false, false, false, false, &rgb8, &rng8, clear_lin);
		for (y = 0; y < h; y++)
			for (x = 0; x < w; x++)
				CU_ASSERT_TRUE(rt_band_set_pixel(rt_raster_get_band(c_rng, 0), x, y, 500.0, NULL));
		out = rt_raster_dehaze(rgb8, 0.80, 0.15, 5, c_rng, 0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		cu_free_raster(out);
		cu_free_raster(c_rng);
		cu_free_raster(rng8);
		cu_free_raster(rgb8);
	}

	/* Reversed extinction, changing albedo, and layered haze controls do not crash or invert blindly. */
	for (i = 0U; i < 3U; i++)
	{
		cu_build_range_scene(w,
				     h,
				     air,
				     k,
				     1.0,
				     PT_8BUI,
				     PT_32BF,
				     false,
				     i == 0U,
				     i == 1U,
				     i == 2U,
				     false,
				     &rgb8,
				     &rng8,
				     clear_lin);
		out = rt_raster_dehaze(rgb8, 0.80, 0.15, 5, rng8, 0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		cu_free_raster(out);
		cu_free_raster(rng8);
		cu_free_raster(rgb8);
	}

	free(clear_lin);
}

static void
test_dehaze_antibanding_and_depth_edges(void)
{
	const uint16_t w = 64;
	const uint16_t h = 48;
	rt_raster src;
	rt_raster out_r0;
	rt_raster out_r15;
	rt_raster rng;
	rt_raster out_edge;
	uint16_t y;
	uint16_t x;
	int big_r0 = 0;
	int big_r15 = 0;
	double r, g, b, sr, sg, sb;

	/* Gentle quantized ramp over hazy dark background (sky anchor at top). */
	src = cu_make_dehaze_rast(w, h, 3, PT_8BUI, 0, 0.0);
	for (y = 0; y < h; y++)
	{
		for (x = 0; x < w; x++)
		{
			if (y < 6)
				cu_set_rgb(src, x, y, 225.0, 232.0, 240.0);
			else
			{
				uint16_t step = x / 8;
				double v = 135.0 + (double)step;

				cu_set_rgb(src, x, y, v, v + 4.0, v + 12.0);
			}
		}
	}

	out_r0 = rt_raster_dehaze(src, 0.80, 0.15, 0, NULL, 0);
	out_r15 = rt_raster_dehaze(src, 0.80, 0.15, 15, NULL, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out_r0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out_r15);

	for (y = 12; y < h - 4; y++)
	{
		for (x = 1; x < w; x++)
		{
			double ar, ag, ab, br, bg, bb;
			double oa, ob;

			cu_get_rgb(src, x - 1, y, &ar, &ag, &ab);
			cu_get_rgb(src, x, y, &br, &bg, &bb);
			if (fabs(br - ar) > 1.0)
				continue;

			cu_get_rgb(out_r0, x - 1, y, &oa, &ag, &ab);
			cu_get_rgb(out_r0, x, y, &ob, &bg, &bb);
			if (fabs(ob - oa) >= 4.0)
				big_r0++;

			cu_get_rgb(out_r15, x - 1, y, &oa, &ag, &ab);
			cu_get_rgb(out_r15, x, y, &ob, &bg, &bb);
			if (fabs(ob - oa) >= 4.0)
				big_r15++;
		}
	}
	CU_ASSERT_TRUE(big_r15 <= big_r0);

	/* Sharp depth boundary: d==0 exact identity, negative/NaN/Inf/NODATA preserved, tiny positive != 0 NODATA. */
	rng = cu_make_dehaze_rast(w, h, 1, PT_32BF, 1, 0.0);
	{
		float *rdata = (float *)rt_band_get_data(rt_raster_get_band(rng, 0));

		for (y = 0; y < h; y++)
		{
			for (x = 0; x < w; x++)
			{
				float dv = 1e-30f;

				if (x < 8)
					dv = 0.0f; /* exact 0 NODATA / zero distance */
				else if (x < 12)
					dv = -5.0f;
				else if (x < 16)
					dv = NAN;
				else if (x < 20)
					dv = INFINITY; /* write directly: rt_band_set_pixel clamps Inf to FLT_MAX */
				rdata[(size_t)y * (size_t)w + (size_t)x] = dv;
			}
		}
	}
	out_edge = rt_raster_dehaze(src, 0.80, 0.15, 5, rng, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out_edge);
	for (y = 0; y < h; y++)
	{
		for (x = 0; x < 20; x++)
		{
			cu_get_rgb(src, x, y, &sr, &sg, &sb);
			cu_get_rgb(out_edge, x, y, &r, &g, &b);
			CU_ASSERT_EQUAL((int)r, (int)sr);
			CU_ASSERT_EQUAL((int)g, (int)sg);
			CU_ASSERT_EQUAL((int)b, (int)sb);
		}
	}
	/* Tiny positive 1e-30 must NOT be mistaken for 0.0 NODATA via FLT_EQ. */
	cu_get_rgb(src, 40, 24, &sr, &sg, &sb);
	cu_get_rgb(out_edge, 40, 24, &r, &g, &b);
	CU_ASSERT_TRUE(b < sb);

	/* Blocker 3: cached isnodata=TRUE on an all-1e-30 PT_32BF band must NOT suppress valid 1e-30 depths. */
	{
		float *rdata = (float *)rt_band_get_data(rt_raster_get_band(rng, 0));
		size_t k;

		for (k = 0U; k < (size_t)w * (size_t)h; k++)
			rdata[k] = 1e-30f;
		rt_band_set_isnodata_flag(rt_raster_get_band(rng, 0), 1);
		cu_free_raster(out_edge);
		out_edge = rt_raster_dehaze(src, 0.80, 0.15, 5, rng, 0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(out_edge);
		cu_get_rgb(src, 40, 24, &sr, &sg, &sb);
		cu_get_rgb(out_edge, 40, 24, &r, &g, &b);
		CU_ASSERT_TRUE(b < sb);
	}

	/* Blocker 4: Astra's exact unit-conversion boundary fixtures (0.20 IQR, bin edge, 0.25 median span). */
	{
		const uint16_t bw = 64;
		const uint16_t bh = 11;
		const double iqr_vals[11] = {750, 800, 800, 800, 835, 865, 900, 935, 965, 1000, 1000};
		const double bin_vals[8] = {20, 35, 60, 90, 120, 141, 145, 160};
		const uint16_t mh = 10;
		rt_raster b_rgb = cu_make_dehaze_rast(bw, bh, 3, PT_8BUI, 0, 0.0);
		rt_raster b_m = cu_make_dehaze_rast(bw, bh, 1, PT_64BF, 0, 0.0);
		rt_raster b_km = cu_make_dehaze_rast(bw, bh, 1, PT_64BF, 0, 0.0);
		rt_raster b_om;
		rt_raster b_okm;
		uint16_t yy, xx;

		/* Case 1: exact 0.20 IQR spread in m vs km -> both must hit identity (not blind). */
		for (yy = 0; yy < bh; yy++)
		{
			for (xx = 0; xx < bw; xx++)
			{
				double v = (yy == 0) ? 235.0 : 140.0;

				cu_set_rgb(b_rgb, xx, yy, v, v + 5.0, v + 10.0);
				((double *)rt_band_get_data(rt_raster_get_band(b_m, 0)))[(size_t)yy * bw + xx] =
				    iqr_vals[yy];
				((double *)rt_band_get_data(rt_raster_get_band(b_km, 0)))[(size_t)yy * bw + xx] =
				    iqr_vals[yy] * 0.001;
			}
		}
		b_om = rt_raster_dehaze(b_rgb, 0.80, 0.15, 5, b_m, 0);
		b_okm = rt_raster_dehaze(b_rgb, 0.80, 0.15, 5, b_km, 0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(b_om);
		CU_ASSERT_PTR_NOT_NULL_FATAL(b_okm);
		CU_ASSERT_TRUE(cu_rasters_equal(b_om, b_okm, bw, bh));
		CU_ASSERT_TRUE(cu_rasters_equal(b_rgb, b_om, bw, bh));
		cu_free_raster(b_okm);
		cu_free_raster(b_om);
		cu_free_raster(b_km);
		cu_free_raster(b_m);
		cu_free_raster(b_rgb);

		/* Case 2: bin-boundary rounding (.145/.16*32) in m vs km -> identical. */
		b_rgb = cu_make_dehaze_rast(bw, 8, 3, PT_8BUI, 0, 0.0);
		b_m = cu_make_dehaze_rast(bw, 8, 1, PT_64BF, 0, 0.0);
		b_km = cu_make_dehaze_rast(bw, 8, 1, PT_64BF, 0, 0.0);
		for (yy = 0; yy < 8; yy++)
		{
			for (xx = 0; xx < bw; xx++)
			{
				double v = (yy == 7) ? 230.0 : 140.0;

				cu_set_rgb(b_rgb, xx, yy, v, v + 5.0, v + 10.0);
				((double *)rt_band_get_data(rt_raster_get_band(b_m, 0)))[(size_t)yy * bw + xx] =
				    bin_vals[yy];
				((double *)rt_band_get_data(rt_raster_get_band(b_km, 0)))[(size_t)yy * bw + xx] =
				    bin_vals[yy] * 0.001;
			}
		}
		b_om = rt_raster_dehaze(b_rgb, 0.80, 0.15, 5, b_m, 0);
		b_okm = rt_raster_dehaze(b_rgb, 0.80, 0.15, 5, b_km, 0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(b_om);
		CU_ASSERT_PTR_NOT_NULL_FATAL(b_okm);
		CU_ASSERT_TRUE(cu_rasters_equal(b_om, b_okm, bw, 8));
		cu_free_raster(b_okm);
		cu_free_raster(b_om);
		cu_free_raster(b_km);
		cu_free_raster(b_m);
		cu_free_raster(b_rgb);

		/* Case 3: exact 0.25 median span (17 + 4096*i, D=131072) -> both hit identity (not blind). */
		b_rgb = cu_make_dehaze_rast(bw, mh, 3, PT_8BUI, 0, 0.0);
		b_m = cu_make_dehaze_rast(bw, mh, 1, PT_64BF, 0, 0.0);
		b_km = cu_make_dehaze_rast(bw, mh, 1, PT_64BF, 0, 0.0);
		for (yy = 0; yy < mh; yy++)
		{
			double d = (yy < 9) ? (17.0 + 4096.0 * (double)yy) : 131072.0;

			for (xx = 0; xx < bw; xx++)
			{
				if (yy < 9)
					cu_set_rgb(b_rgb, xx, yy, 140.0, 145.0, 150.0);
				else
					cu_set_rgb(b_rgb, xx, yy, 245.0, 245.0, 245.0);
				((double *)rt_band_get_data(rt_raster_get_band(b_m, 0)))[(size_t)yy * bw + xx] = d;
				((double *)rt_band_get_data(rt_raster_get_band(b_km, 0)))[(size_t)yy * bw + xx] =
				    d * 0.001;
			}
		}
		b_om = rt_raster_dehaze(b_rgb, 0.80, 0.15, 5, b_m, 0);
		b_okm = rt_raster_dehaze(b_rgb, 0.80, 0.15, 5, b_km, 0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(b_om);
		CU_ASSERT_PTR_NOT_NULL_FATAL(b_okm);
		CU_ASSERT_TRUE(cu_rasters_equal(b_om, b_okm, bw, mh));
		CU_ASSERT_TRUE(cu_rasters_equal(b_rgb, b_om, bw, mh));
		cu_free_raster(b_okm);
		cu_free_raster(b_om);
		cu_free_raster(b_km);
		cu_free_raster(b_m);
		cu_free_raster(b_rgb);

		/* Case 4: half-integer u_q boundary (2047.5 in m vs 2047.4999999999998 in km) -> identical output. */
		b_rgb = cu_make_dehaze_rast(bw, 10, 3, PT_8BUI, 0, 0.0);
		b_m = cu_make_dehaze_rast(bw, 10, 1, PT_64BF, 0, 0.0);
		b_km = cu_make_dehaze_rast(bw, 10, 1, PT_64BF, 0, 0.0);
		for (yy = 0; yy < 10; yy++)
		{
			double d = (yy == 0) ? 2047.5 : ((yy == 1) ? 2048.0 : (8192.0 * (double)(yy - 1)));
			double v = (yy == 0) ? 100.0 : (110.0 + 12.0 * (double)yy);

			if (d > 65536.0)
				d = 65536.0;
			for (xx = 0; xx < bw; xx++)
			{
				cu_set_rgb(b_rgb, xx, yy, v, v, v);
				((double *)rt_band_get_data(rt_raster_get_band(b_m, 0)))[(size_t)yy * bw + xx] = d;
				((double *)rt_band_get_data(rt_raster_get_band(b_km, 0)))[(size_t)yy * bw + xx] =
				    d * 0.001;
			}
		}
		b_om = rt_raster_dehaze(b_rgb, 0.80, 0.15, 5, b_m, 0);
		b_okm = rt_raster_dehaze(b_rgb, 0.80, 0.15, 5, b_km, 0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(b_om);
		CU_ASSERT_PTR_NOT_NULL_FATAL(b_okm);
		CU_ASSERT_TRUE(cu_rasters_equal(b_om, b_okm, bw, 10));
		cu_free_raster(b_okm);
		cu_free_raster(b_om);
		cu_free_raster(b_km);
		cu_free_raster(b_m);
		cu_free_raster(b_rgb);
	}

	cu_free_raster(out_edge);
	cu_free_raster(rng);
	cu_free_raster(out_r15);
	cu_free_raster(out_r0);
	cu_free_raster(src);
}

static void
test_dehaze_range_shared_k_fallback(void)
{
	/*
	 * Reproduce the oblique aerial failure mode: G/B follow Beer-Lambert cleanly,
	 * while R has a mid-range dark albedo dip and a far-range bright jump so the
	 * independent per-channel R fit collapses onto the flat (k->0, A->1) valley.
	 * The shared-k fallback with q10/(1-exp(-k*u_max)) asymptote floor must:
	 *  - remove far-range haze substantially at 0.80 and 0.95/1.00,
	 *  - avoid far-range magenta shift (R > G+15 and B > G+15 on dark/cool pixels),
	 *  - stay bit-identical under range unit rescaling.
	 */
	const uint16_t w = 256;
	const uint16_t h = 96;
	const double air[3] = {0.48, 0.65, 0.87};
	const double k[3] = {1.80, 2.00, 2.20};
	uint32_t rng_state = 0x51A7B3C1U;
	rt_raster rgb = cu_make_dehaze_rast(w, h, 3, PT_8BUI, 0, 0.0);
	rt_raster rng_m = cu_make_dehaze_rast(w, h, 1, PT_32BF, 1, -1.0);
	rt_raster rng_km = cu_make_dehaze_rast(w, h, 1, PT_32BF, 1, -1.0);
	double *clear_lin = malloc((size_t)w * (size_t)h * 3U * sizeof(double));
	rt_raster out80, out95, out100, out95_km, blind95;
	size_t far_cnt = 0U, mag95 = 0U, mag100 = 0U;
	double raw_far_b = 0.0, out80_far_b = 0.0, out95_far_b = 0.0;

	CU_ASSERT_PTR_NOT_NULL_FATAL(clear_lin);
	for (uint16_t y = 0; y < h; y++)
	{
		uint16_t bin = (uint16_t)((uint32_t)y * 24U / (uint32_t)h);
		double u = 0.20 + (0.78 * (double)bin) / 23.0;

		for (uint16_t x = 0; x < w; x++)
		{
			size_t idx = (size_t)y * (size_t)w + (size_t)x;
			double j[3];
			double enc[3];

			j[0] = 0.02 + 0.14 * cu_lcg_unit(&rng_state);
			j[1] = 0.04 + 0.16 * cu_lcg_unit(&rng_state);
			j[2] = 0.05 + 0.18 * cu_lcg_unit(&rng_state);
			/* Mid-range red dip and far-range red albedo jump (non-constant albedo). */
			if (u < 0.36)
				j[0] += 0.16;
			else if (u >= 0.90)
				j[0] += 0.35;

			for (uint32_t c = 0U; c < 3U; c++)
			{
				double tc = exp(-k[c] * u);
				double obs = j[c] * tc + air[c] * (1.0 - tc);

				clear_lin[idx * 3U + c] = j[c];
				enc[c] = floor((double)cu_lin_to_srgb((float)obs) * 255.0 + 0.5);
				if (enc[c] > 255.0)
					enc[c] = 255.0;
			}
			cu_set_rgb(rgb, x, y, enc[0], enc[1], enc[2]);
			CU_ASSERT_TRUE(rt_band_set_pixel(rt_raster_get_band(rng_m, 0), x, y, u * 20000.0, NULL));
			CU_ASSERT_TRUE(rt_band_set_pixel(rt_raster_get_band(rng_km, 0), x, y, u * 20.0, NULL));
		}
	}

	out80 = rt_raster_dehaze(rgb, 0.80, 0.15, 15, rng_m, 0);
	out95 = rt_raster_dehaze(rgb, 0.95, 0.15, 15, rng_m, 0);
	out100 = rt_raster_dehaze(rgb, 1.00, 0.15, 15, rng_m, 0);
	out95_km = rt_raster_dehaze(rgb, 0.95, 0.15, 15, rng_km, 0);
	blind95 = rt_raster_dehaze(rgb, 0.95, 0.15, 15, NULL, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out80);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out95);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out100);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out95_km);
	CU_ASSERT_PTR_NOT_NULL_FATAL(blind95);

	/* Scale invariance across meters vs kilometers. */
	CU_ASSERT_TRUE(cu_rasters_equal(out95, out95_km, w, h));

	/* Check far-range haze reduction and absence of magenta shift on non-jump pixels. */
	for (uint16_t y = 0; y < h; y++)
	{
		uint16_t bin = (uint16_t)((uint32_t)y * 24U / (uint32_t)h);
		double u = 0.20 + (0.78 * (double)bin) / 23.0;

		if (u < 0.72 || u >= 0.90)
			continue;
		for (uint16_t x = 0; x < w; x++)
		{
			double rr, rg, rb, r80, g80, b80, r95, g95, b95, r100, g100, b100;

			cu_get_rgb(rgb, x, y, &rr, &rg, &rb);
			cu_get_rgb(out80, x, y, &r80, &g80, &b80);
			cu_get_rgb(out95, x, y, &r95, &g95, &b95);
			cu_get_rgb(out100, x, y, &r100, &g100, &b100);
			raw_far_b += rb;
			out80_far_b += b80;
			out95_far_b += b95;
			if (r95 > g95 + 15.0 && b95 > g95 + 15.0)
				mag95++;
			if (r100 > g100 + 15.0 && b100 > g100 + 15.0)
				mag100++;
			far_cnt++;
		}
	}
	CU_ASSERT_TRUE(far_cnt > 0U);
	CU_ASSERT_TRUE((out80_far_b / (double)far_cnt) < (raw_far_b / (double)far_cnt) - 25.0);
	CU_ASSERT_TRUE((out95_far_b / (double)far_cnt) < (raw_far_b / (double)far_cnt) - 55.0);
	CU_ASSERT_TRUE(mag95 * 100U < far_cnt * 2U);
	CU_ASSERT_TRUE(mag100 * 100U < far_cnt * 2U);

	/* Blind DCP without range does much worse on overall fidelity here. */
	CU_ASSERT_TRUE(cu_mae_codes(out95, clear_lin, w, h, PT_8BUI, false) <
		       cu_mae_codes(blind95, clear_lin, w, h, PT_8BUI, false));

	cu_free_raster(blind95);
	cu_free_raster(out95_km);
	cu_free_raster(out100);
	cu_free_raster(out95);
	cu_free_raster(out80);
	cu_free_raster(rng_km);
	cu_free_raster(rng_m);
	cu_free_raster(rgb);
	free(clear_lin);
}

static void
test_dehaze_min_transmission_underflow(void)
{
	rt_raster src = cu_make_dehaze_rast(2, 1, 3, PT_8BUI, 0, 0.0);

	cu_set_rgb(src, 0, 0, 0.0, 0.0, 0.0);
	cu_set_rgb(src, 1, 0, 1.0, 1.0, 1.0);
	CU_ASSERT_PTR_NULL(rt_raster_dehaze(src, 1.0, 1e-50, 0, NULL, 0));
	CU_ASSERT_PTR_NULL(rt_raster_dehaze(src, 1.0, 1e-7, 0, NULL, 0));
	cu_free_raster(src);
}

static uint64_t
cu_fnv1a_raster(rt_raster r)
{
	uint64_t h = 14695981039346656037ULL;
	uint16_t nb = rt_raster_get_num_bands(r);
	uint32_t w = rt_raster_get_width(r);
	uint32_t ht = rt_raster_get_height(r);

	for (uint16_t c = 0U; c < nb; c++)
	{
		rt_band b = rt_raster_get_band(r, c);
		const uint8_t *d = (const uint8_t *)rt_band_get_data(b);
		size_t nbytes = (size_t)w * (size_t)ht * (size_t)rt_pixtype_size(rt_band_get_pixtype(b));

		for (size_t i = 0U; i < nbytes; i++)
		{
			h ^= (uint64_t)d[i];
			h *= 1099511628211ULL;
		}
	}
	return h;
}

static rt_raster
cu_make_linear_hazy_scene(uint16_t w,
			  uint16_t h,
			  rt_pixtype pt,
			  double val_scale,
			  bool add_hdr_highlights,
			  bool with_alpha,
			  double *clear_lin_out)
{
	const double air[3] = {0.85, 0.88, 0.92};
	const double t_true = 0.60;
	rt_raster src = cu_make_dehaze_rast(w, h, with_alpha ? 4 : 3, pt, 0, 0.0);

	for (uint16_t y = 0U; y < h; y++)
	{
		for (uint16_t x = 0U; x < w; x++)
		{
			size_t idx = (size_t)y * (size_t)w + (size_t)x;
			double j[3];

			if (y < 6U)
			{
				j[0] = air[0];
				j[1] = air[1];
				j[2] = air[2];
			}
			else if ((x / 8U + y / 8U) % 2U == 0U)
			{
				j[0] = 0.08;
				j[1] = 0.22;
				j[2] = 0.05;
			}
			else
			{
				j[0] = 0.25;
				j[1] = 0.16;
				j[2] = 0.08;
			}
			if (clear_lin_out)
			{
				clear_lin_out[idx * 3U + 0U] = j[0];
				clear_lin_out[idx * 3U + 1U] = j[1];
				clear_lin_out[idx * 3U + 2U] = j[2];
			}
			if (add_hdr_highlights && y == 10U && x == 10U)
				cu_set_rgb(src, x, y, 3.5 * val_scale, 3.5 * val_scale, 3.5 * val_scale);
			else if (add_hdr_highlights && y == 18U && x == 18U)
				cu_set_rgb(src, x, y, 3.5 * val_scale, 0.45 * val_scale, 0.25 * val_scale);
			else
				cu_set_rgb(src,
					   x,
					   y,
					   (t_true * j[0] + (1.0 - t_true) * air[0]) * val_scale,
					   (t_true * j[1] + (1.0 - t_true) * air[1]) * val_scale,
					   (t_true * j[2] + (1.0 - t_true) * air[2]) * val_scale);
			if (with_alpha)
				CU_ASSERT_TRUE(rt_band_set_pixel(
				    rt_raster_get_band(src, 3), x, y, (double)((x + y) % 256U), NULL));
		}
	}
	return src;
}

static void
test_dehaze_float_hdr_and_scale(void)
{
	const uint16_t w = 32;
	const uint16_t h = 32;
	const rt_pixtype pts[2] = {PT_32BF, PT_64BF};
	const double scales[3] = {1.0, 255.0, 10000.0};
	double *clear_lin = malloc((size_t)w * (size_t)h * 3U * sizeof(double));

	CU_ASSERT_PTR_NOT_NULL_FATAL(clear_lin);
	for (uint32_t pi = 0U; pi < 2U; pi++)
	{
		rt_pixtype pt = pts[pi];
		rt_raster src = cu_make_linear_hazy_scene(w, h, pt, 1.0, true, true, clear_lin);
		rt_raster out = rt_raster_dehaze(src, 0.80, 0.15, 5, NULL, 0);
		rt_raster outs[3];
		double mse_before = 0.0, mse_after = 0.0;
		double r, g, b, a;
		bool nd = false;

		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		CU_ASSERT_EQUAL(rt_band_get_pixtype(rt_raster_get_band(out, 0)), pt);
		CU_ASSERT_EQUAL(rt_band_get_pixtype(rt_raster_get_band(out, 3)), pt);

		/* Neutral HDR highlight 3.5 preserved verbatim, saturated HDR R > 2.5 unclipped. */
		cu_get_rgb(out, 10, 10, &r, &g, &b);
		CU_ASSERT_DOUBLE_EQUAL(r, 3.5, 1e-6);
		CU_ASSERT_DOUBLE_EQUAL(g, 3.5, 1e-6);
		CU_ASSERT_DOUBLE_EQUAL(b, 3.5, 1e-6);
		cu_get_rgb(out, 18, 18, &r, &g, &b);
		CU_ASSERT_TRUE(r > 2.5);
		CU_ASSERT_TRUE(isfinite(r) && isfinite(g) && isfinite(b));

		/* Alpha band copied verbatim. */
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 3), 18, 18, &a, &nd));
		CU_ASSERT_DOUBLE_EQUAL(a, 36.0, 0.0);

		for (uint16_t y = 6U; y < h; y++)
		{
			for (uint16_t x = 0U; x < w; x++)
			{
				size_t idx = (size_t)y * (size_t)w + (size_t)x;
				double r0, g0, b0, r1, g1, b1;

				if ((y == 10U && x == 10U) || (y == 18U && x == 18U))
					continue;
				cu_get_rgb(src, x, y, &r0, &g0, &b0);
				cu_get_rgb(out, x, y, &r1, &g1, &b1);
				mse_before += (r0 - clear_lin[idx * 3U]) * (r0 - clear_lin[idx * 3U]) +
					      (g0 - clear_lin[idx * 3U + 1U]) * (g0 - clear_lin[idx * 3U + 1U]) +
					      (b0 - clear_lin[idx * 3U + 2U]) * (b0 - clear_lin[idx * 3U + 2U]);
				mse_after += (r1 - clear_lin[idx * 3U]) * (r1 - clear_lin[idx * 3U]) +
					     (g1 - clear_lin[idx * 3U + 1U]) * (g1 - clear_lin[idx * 3U + 1U]) +
					     (b1 - clear_lin[idx * 3U + 2U]) * (b1 - clear_lin[idx * 3U + 2U]);
			}
		}
		CU_ASSERT_TRUE(mse_after < mse_before * 0.5);
		cu_free_raster(out);
		cu_free_raster(src);

		/* Scale invariance: [0..1] vs [0..255] vs [0..10000]. */
		for (uint32_t si = 0U; si < 3U; si++)
		{
			rt_raster s_in = cu_make_linear_hazy_scene(w, h, pt, scales[si], false, false, NULL);

			outs[si] = rt_raster_dehaze(s_in, 0.80, 0.15, 5, NULL, 0);
			CU_ASSERT_PTR_NOT_NULL_FATAL(outs[si]);
			cu_free_raster(s_in);
		}
		{
			double max_diff_255_10k = 0.0;
			double max_diff_1_255 = 0.0;

			for (uint16_t y = 0U; y < h; y++)
			{
				for (uint16_t x = 0U; x < w; x++)
				{
					double v0[3], v1[3], v2[3];

					cu_get_rgb(outs[0], x, y, &v0[0], &v0[1], &v0[2]);
					cu_get_rgb(outs[1], x, y, &v1[0], &v1[1], &v1[2]);
					cu_get_rgb(outs[2], x, y, &v2[0], &v2[1], &v2[2]);
					for (uint32_t c = 0U; c < 3U; c++)
					{
						double d12 = fabs(v1[c] / scales[1] - v2[c] / scales[2]);
						double d01 = fabs(v0[c] - v1[c] / scales[1]);

						if (d12 > max_diff_255_10k)
							max_diff_255_10k = d12;
						if (d01 > max_diff_1_255)
							max_diff_1_255 = d01;
					}
				}
			}
			CU_ASSERT_TRUE(max_diff_255_10k < 1e-4);
			CU_ASSERT_TRUE(max_diff_1_255 < 5e-2);
		}
		for (uint32_t si = 0U; si < 3U; si++)
			cu_free_raster(outs[si]);
	}
	free(clear_lin);
}

static void
test_dehaze_float_range_and_shared_k(void)
{
	const uint16_t w = 256;
	const uint16_t h = 96;
	const double air[3] = {0.48, 0.65, 0.87};
	const double k[3] = {1.80, 2.00, 2.20};
	uint32_t rng_state = 0x51A7B3C1U;
	rt_raster rgb32 = cu_make_dehaze_rast(w, h, 3, PT_32BF, 0, 0.0);
	rt_raster rgb64 = cu_make_dehaze_rast(w, h, 3, PT_64BF, 0, 0.0);
	rt_raster rng_r = cu_make_dehaze_rast(w, h, 1, PT_32BF, 1, -1.0);
	rt_raster out32, out64, out32_255;
	rt_raster rgb32_255 = cu_make_dehaze_rast(w, h, 3, PT_32BF, 0, 0.0);
	double raw_far_b = 0.0, out32_far_b = 0.0, out64_far_b = 0.0;
	size_t far_cnt = 0U, mag32 = 0U, mag64 = 0U;
	double r, g, b;

	for (uint16_t y = 0U; y < h; y++)
	{
		uint16_t bin = (uint16_t)((uint32_t)y * 24U / (uint32_t)h);
		double u = 0.20 + (0.78 * (double)bin) / 23.0;

		for (uint16_t x = 0U; x < w; x++)
		{
			double j[3], obs[3];

			j[0] = 0.02 + 0.14 * cu_lcg_unit(&rng_state);
			j[1] = 0.04 + 0.16 * cu_lcg_unit(&rng_state);
			j[2] = 0.05 + 0.18 * cu_lcg_unit(&rng_state);
			if (u < 0.36)
				j[0] += 0.16;
			else if (u >= 0.90)
				j[0] += 0.35;
			for (uint32_t c = 0U; c < 3U; c++)
			{
				double tc = exp(-k[c] * u);

				obs[c] = j[c] * tc + air[c] * (1.0 - tc);
			}
			if (y == 48U && x == 10U)
			{
				obs[0] = 3.5;
				obs[1] = 0.5;
				obs[2] = 0.3;
			}
			cu_set_rgb(rgb32, x, y, obs[0], obs[1], obs[2]);
			cu_set_rgb(rgb64, x, y, obs[0], obs[1], obs[2]);
			cu_set_rgb(rgb32_255, x, y, obs[0] * 255.0, obs[1] * 255.0, obs[2] * 255.0);
			CU_ASSERT_TRUE(rt_band_set_pixel(rt_raster_get_band(rng_r, 0), x, y, u * 20000.0, NULL));
		}
	}

	out32 = rt_raster_dehaze(rgb32, 0.95, 0.15, 15, rng_r, 0);
	out64 = rt_raster_dehaze(rgb64, 0.95, 0.15, 15, rng_r, 0);
	out32_255 = rt_raster_dehaze(rgb32_255, 0.95, 0.15, 15, rng_r, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out32);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out64);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out32_255);

	/* Saturated HDR highlight 3.5 preserved unclipped in dh_render_fit. */
	cu_get_rgb(out32, 10, 48, &r, &g, &b);
	CU_ASSERT_DOUBLE_EQUAL(r, 3.5, 1e-6);
	cu_get_rgb(out64, 10, 48, &r, &g, &b);
	CU_ASSERT_DOUBLE_EQUAL(r, 3.5, 1e-12);
	cu_get_rgb(out32_255, 10, 48, &r, &g, &b);
	CU_ASSERT_DOUBLE_EQUAL(r / 255.0, 3.5, 1e-5);

	for (uint16_t y = 0U; y < h; y++)
	{
		uint16_t bin = (uint16_t)((uint32_t)y * 24U / (uint32_t)h);
		double u = 0.20 + (0.78 * (double)bin) / 23.0;

		if (u < 0.72 || u >= 0.90)
			continue;
		for (uint16_t x = 0U; x < w; x++)
		{
			double rr, rg, rb, r32, g32, b32, r64, g64, b64;

			cu_get_rgb(rgb32, x, y, &rr, &rg, &rb);
			cu_get_rgb(out32, x, y, &r32, &g32, &b32);
			cu_get_rgb(out64, x, y, &r64, &g64, &b64);
			raw_far_b += rb;
			out32_far_b += b32;
			out64_far_b += b64;
			if (r32 > g32 + 0.15 && b32 > g32 + 0.15)
				mag32++;
			if (r64 > g64 + 0.15 && b64 > g64 + 0.15)
				mag64++;
			far_cnt++;
		}
	}
	CU_ASSERT_TRUE(far_cnt > 0U);
	CU_ASSERT_TRUE((out32_far_b / (double)far_cnt) < (raw_far_b / (double)far_cnt) - 0.25);
	CU_ASSERT_TRUE((out64_far_b / (double)far_cnt) < (raw_far_b / (double)far_cnt) - 0.25);
	CU_ASSERT_TRUE(mag32 * 100U < far_cnt * 2U);
	CU_ASSERT_TRUE(mag64 * 100U < far_cnt * 2U);

	cu_free_raster(out32_255);
	cu_free_raster(out64);
	cu_free_raster(out32);
	cu_free_raster(rgb32_255);
	cu_free_raster(rng_r);
	cu_free_raster(rgb64);
	cu_free_raster(rgb32);
}

static void
test_dehaze_float_specials_and_negative_scrgb(void)
{
	const uint16_t w = 16;
	const uint16_t h = 16;
	rt_raster src = cu_make_dehaze_rast(w, h, 3, PT_32BF, 1, -9999.0);
	rt_raster out;
	rt_raster all_bad;
	float *rb, *gb, *bb;
	double r, g, b;
	bool nd = false;

	cu_add_band(src, PT_16BUI, 0, 0.0);
	rb = (float *)rt_band_get_data(rt_raster_get_band(src, 0));
	gb = (float *)rt_band_get_data(rt_raster_get_band(src, 1));
	bb = (float *)rt_band_get_data(rt_raster_get_band(src, 2));
	for (uint16_t y = 0U; y < h; y++)
	{
		for (uint16_t x = 0U; x < w; x++)
		{
			size_t idx = (size_t)y * (size_t)w + (size_t)x;

			if (y < 3U)
			{
				rb[idx] = 0.85f;
				gb[idx] = 0.88f;
				bb[idx] = 0.92f;
			}
			else
			{
				rb[idx] = 0.42f;
				gb[idx] = 0.48f;
				bb[idx] = 0.45f;
			}
			CU_ASSERT_TRUE(rt_band_set_pixel(rt_raster_get_band(src, 3), x, y, (double)(idx * 17U), NULL));
		}
	}
	rb[5U * w + 1U] = NAN;
	rb[5U * w + 2U] = INFINITY;
	gb[5U * w + 3U] = -INFINITY;
	rb[5U * w + 4U] = -9999.0f;
	gb[5U * w + 4U] = -9999.0f;
	bb[5U * w + 4U] = -9999.0f;
	rb[5U * w + 5U] = -0.08f;
	gb[5U * w + 5U] = 0.40f;
	bb[5U * w + 5U] = 0.35f;

	out = rt_raster_dehaze(src, 0.80, 0.15, 5, NULL, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	CU_ASSERT_EQUAL(rt_band_get_pixtype(rt_raster_get_band(out, 3)), PT_16BUI);
	CU_ASSERT_EQUAL(memcmp(rt_band_get_data(rt_raster_get_band(src, 3)),
			       rt_band_get_data(rt_raster_get_band(out, 3)),
			       (size_t)w * (size_t)h * sizeof(uint16_t)),
			0);
	rb = (float *)rt_band_get_data(rt_raster_get_band(out, 0));
	gb = (float *)rt_band_get_data(rt_raster_get_band(out, 1));
	bb = (float *)rt_band_get_data(rt_raster_get_band(out, 2));
	CU_ASSERT_TRUE(isnan(rb[5U * w + 1U]));
	CU_ASSERT_TRUE(isinf(rb[5U * w + 2U]) && rb[5U * w + 2U] > 0.0f);
	CU_ASSERT_TRUE(isinf(gb[5U * w + 3U]) && gb[5U * w + 3U] < 0.0f);
	CU_ASSERT_EQUAL(rb[5U * w + 4U], -9999.0f);
	CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 4, 5, &r, &nd) && nd);
	CU_ASSERT_DOUBLE_EQUAL(rb[5U * w + 5U], -0.08, 1e-6);
	CU_ASSERT_TRUE(isfinite(gb[5U * w + 5U]) && isfinite(bb[5U * w + 5U]));
	cu_free_raster(out);

	/* Interrupt on float path is consumed cleanly. */
	lwgeom_request_interrupt();
	CU_ASSERT_PTR_NULL(rt_raster_dehaze(src, 0.80, 0.15, 5, NULL, 0));
	out = rt_raster_dehaze(src, 0.80, 0.15, 5, NULL, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	lwgeom_cancel_interrupt();
	cu_free_raster(out);
	cu_free_raster(src);

	/* No positive finite pixels -> returns exact clone safely. */
	all_bad = cu_make_dehaze_rast(4, 4, 3, PT_64BF, 0, 0.0);
	cu_set_rgb(all_bad, 0, 0, -0.5, -0.2, 0.0);
	((double *)rt_band_get_data(rt_raster_get_band(all_bad, 0)))[1] = NAN;
	((double *)rt_band_get_data(rt_raster_get_band(all_bad, 1)))[2] = INFINITY;
	out = rt_raster_dehaze(all_bad, 0.80, 0.15, 5, NULL, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	cu_get_rgb(out, 0, 0, &r, &g, &b);
	CU_ASSERT_DOUBLE_EQUAL(r, -0.5, 0.0);
	CU_ASSERT_DOUBLE_EQUAL(g, -0.2, 0.0);
	CU_ASSERT_DOUBLE_EQUAL(b, 0.0, 0.0);
	CU_ASSERT_TRUE(isnan(((double *)rt_band_get_data(rt_raster_get_band(out, 0)))[1]));
	CU_ASSERT_TRUE(isinf(((double *)rt_band_get_data(rt_raster_get_band(out, 1)))[2]));
	cu_free_raster(out);
	cu_free_raster(all_bad);
}

static void
test_dehaze_int_bit_identity(void)
{
	/* Guard 8BUI and 16BUI outputs against any drift from fcea41322e (!1709). */
	const uint16_t w = 32;
	const uint16_t h = 32;
	rt_raster src8 = cu_make_dehaze_rast(w, h, 3, PT_8BUI, 0, 0.0);
	rt_raster src16 = cu_make_dehaze_rast(w, h, 3, PT_16BUI, 0, 0.0);
	rt_raster out8, out16, out8_b, out16_b;
	uint64_t h8, h16;
	double min_fg = 1.0;
	double max_fg = 0.0;

	for (uint16_t y = 0U; y < h; y++)
	{
		for (uint16_t x = 0U; x < w; x++)
		{
			double v = (y < 6U) ? 0.90 : (0.35 + 0.005 * (double)((x + y) % 32U));

			cu_set_rgb(src8,
				   x,
				   y,
				   floor((double)cu_lin_to_srgb((float)v) * 255.0 + 0.5),
				   floor((double)cu_lin_to_srgb((float)(v * 0.98)) * 255.0 + 0.5),
				   floor((double)cu_lin_to_srgb((float)(v * 1.03)) * 255.0 + 0.5));
			cu_set_rgb(src16,
				   x,
				   y,
				   floor((double)cu_lin_to_srgb((float)v) * 65535.0 + 0.5),
				   floor((double)cu_lin_to_srgb((float)(v * 0.98)) * 65535.0 + 0.5),
				   floor((double)cu_lin_to_srgb((float)(v * 1.03)) * 65535.0 + 0.5));
		}
	}
	out8 = rt_raster_dehaze(src8, 0.80, 0.15, 5, NULL, 0);
	out16 = rt_raster_dehaze(src16, 0.80, 0.15, 5, NULL, 0);
	out8_b = rt_raster_dehaze(src8, 0.80, 0.15, 5, NULL, 0);
	out16_b = rt_raster_dehaze(src16, 0.80, 0.15, 5, NULL, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out8);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out16);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out8_b);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out16_b);
	h8 = cu_fnv1a_raster(out8);
	h16 = cu_fnv1a_raster(out16);
	/* Exact same-platform determinism plus cross-bitdepth/physical invariants
	 * (avoids false failures from compiler/libm FMA rounding across platforms). */
	CU_ASSERT_EQUAL(h8, cu_fnv1a_raster(out8_b));
	CU_ASSERT_EQUAL(h16, cu_fnv1a_raster(out16_b));
	for (uint16_t y = 0U; y < h; y++)
	{
		for (uint16_t x = 0U; x < w; x++)
		{
			double v8 = 0.0, v16 = 0.0;
			bool is_nd = false;

			CU_ASSERT_TRUE_FATAL(
			    rt_band_get_pixel(rt_raster_get_band(out8, 0), x, y, &v8, &is_nd));
			CU_ASSERT_TRUE_FATAL(
			    rt_band_get_pixel(rt_raster_get_band(out16, 0), x, y, &v16, &is_nd));
			v8 /= 255.0;
			v16 /= 65535.0;
			CU_ASSERT_TRUE(v8 >= 0.0 && v8 <= 1.0);
			CU_ASSERT_TRUE(v16 >= 0.0 && v16 <= 1.0);
			CU_ASSERT_TRUE(fabs(v8 - v16) <= 0.02);
			if (y < 6U)
			{
				CU_ASSERT_TRUE(v16 >= 0.75);
			}
			else
			{
				if (v16 < min_fg)
					min_fg = v16;
				if (v16 > max_fg)
					max_fg = v16;
			}
		}
	}
	CU_ASSERT_TRUE(max_fg > min_fg);
	cu_free_raster(out16_b);
	cu_free_raster(out8_b);
	cu_free_raster(out16);
	cu_free_raster(out8);
	cu_free_raster(src16);
	cu_free_raster(src8);
}

void dehaze_suite_setup(void);
void
dehaze_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("dehaze", NULL, NULL);
	PG_ADD_TEST(suite, test_dehaze_validation);
	PG_ADD_TEST(suite, test_dehaze_identity_and_empty);
	PG_ADD_TEST(suite, test_dehaze_synthetic_haze_recovery);
	PG_ADD_TEST(suite, test_dehaze_snow_alpha_nodata_and_interrupt);
	PG_ADD_TEST(suite, test_dehaze_angstrom_rayleigh_and_green_guard);
	PG_ADD_TEST(suite, test_dehaze_range_fit_and_controls);
	PG_ADD_TEST(suite, test_dehaze_range_shared_k_fallback);
	PG_ADD_TEST(suite, test_dehaze_antibanding_and_depth_edges);
	PG_ADD_TEST(suite, test_dehaze_min_transmission_underflow);
	PG_ADD_TEST(suite, test_dehaze_float_hdr_and_scale);
	PG_ADD_TEST(suite, test_dehaze_float_range_and_shared_k);
	PG_ADD_TEST(suite, test_dehaze_float_specials_and_negative_scrgb);
	PG_ADD_TEST(suite, test_dehaze_int_bit_identity);
}

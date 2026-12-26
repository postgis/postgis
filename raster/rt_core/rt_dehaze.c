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

#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "librtcore_internal.h"

#define RT_DEHAZE_LUMA_R 0.2126f
#define RT_DEHAZE_LUMA_G 0.7152f
#define RT_DEHAZE_LUMA_B 0.0722f
#define RT_DEHAZE_SHADOW_KEEP 0.96f
#define RT_DEHAZE_GUIDED_EPS 1e-3f
#define RT_DEHAZE_HI_KNEE (182.0f / 255.0f)
#define RT_DEHAZE_HI_WHITE (240.0f / 255.0f)
#define RT_DEHAZE_GAIN_KNEE 0.15f
#define RT_DEHAZE_DARK_SENT 2.0f
#define RT_DEHAZE_DARK_SENT_INT 65536.0f

#define RT_DEHAZE_RANGE_BINS 32U
#define RT_DEHAZE_BIN_WQ 2048U
#define RT_DEHAZE_U_SCALE 65536U
#define RT_DEHAZE_K_CANDS 513U /* k = 0, 1/128, ..., 4 */
#define RT_DEHAZE_K_MAX_W 64U  /* 0.5 in k steps */
#define RT_DEHAZE_A_MAX_W 0.25
#define RT_DEHAZE_MIN_BIN_N 64U
#define RT_DEHAZE_MIN_BINS 8U
#define RT_DEHAZE_MIN_MED_Q 16384U /* 0.25 * 65536 */
#define RT_DEHAZE_EXP_MIN (-1075)
#define RT_DEHAZE_EXP_BINS 2101U

typedef enum {
	RANGE_BLIND = 0,
	RANGE_IDENTITY,
	RANGE_FIT,
	RANGE_HYBRID
} range_mode_t;

typedef struct {
	const void *data;
	rt_pixtype pixtype;
	bool has_nd;
	bool band_is_nd;
	double nd_val;
} range_view_t;

typedef struct {
	rt_raster src;
	uint32_t w, h, max_dim, max_int, white_thresh;
	uint16_t nbands;
	size_t n;
	rt_pixtype pixtype;
	const void *src_data[3];
	bool has_nd[3];
	double nd_val[3];
	bool raw_has_nd[3];
	double raw_nd_val[3];
	bool is_float;
	double white_ref, inv_white_ref;
	float scale, inv_scale;
	rt_raster dq_rast;
	const uint16_t *dq_data[3];
	range_view_t rview;
	bool use_range;
} dehaze_src_t;

typedef struct {
	range_mode_t mode;
	double d_scale, fit_k[3], fit_air[3];
	uint32_t env_count;
	double env_u[RT_DEHAZE_RANGE_BINS];
	float env_q10[3][RT_DEHAZE_RANGE_BINS];
} range_model_t;

typedef struct {
	uint32_t u_hist[RT_DEHAZE_RANGE_BINS][RT_DEHAZE_BIN_WQ + 1U];
	uint32_t rgb_hi[RT_DEHAZE_RANGE_BINS][3][256];
	uint32_t rgb_lo[RT_DEHAZE_RANGE_BINS][3][2][256];
	uint32_t bin_total[RT_DEHAZE_RANGE_BINS];
	uint32_t bin_kept[RT_DEHAZE_RANGE_BINS];
	uint32_t bin_rej[RT_DEHAZE_RANGE_BINS];
	uint32_t tgt_hi[RT_DEHAZE_RANGE_BINS][3][2];
	uint64_t tgt_lo_rank[RT_DEHAZE_RANGE_BINS][3][2];
} range_hists_t;

typedef struct {
	uint32_t nbins;
	double u[RT_DEHAZE_RANGE_BINS], w[RT_DEHAZE_RANGE_BINS];
	double q10[3][RT_DEHAZE_RANGE_BINS], q50[3][RT_DEHAZE_RANGE_BINS];
	double err[3][RT_DEHAZE_K_CANDS], air[3][RT_DEHAZE_K_CANDS], sum_w;
} solver_ctx_t;

typedef struct {
	float *lin[3], *dc_smooth[3];
	float *guide, *mean_i, *mean_ii, *dark_src, *dark, *tmp_f, *gf_mean_p, *gf_mean_ip;
	uint8_t *valid;
	uint32_t *dq_idx, *prefix_cnt, *box_cnt;
	double *prefix_sum, *box_sum;
} dehaze_bufs_t;

static bool
dh_size_mul(size_t a, size_t b, size_t *out)
{
	if (a != 0U && b > SIZE_MAX / a)
		return false;
	*out = a * b;
	return true;
}

static bool
dh_size_add(size_t a, size_t b, size_t *out)
{
	if (b > SIZE_MAX - a)
		return false;
	*out = a + b;
	return true;
}

static bool
dh_grids_match(rt_raster a, rt_raster b)
{
	double gta[6], gtb[6];
	int i;

	if (rt_raster_get_width(a) != rt_raster_get_width(b) ||
	    rt_raster_get_height(a) != rt_raster_get_height(b) ||
	    rt_raster_get_srid(a) != rt_raster_get_srid(b))
		return false;
	rt_raster_get_geotransform_matrix(a, gta);
	rt_raster_get_geotransform_matrix(b, gtb);
	for (i = 0; i < 6; i++)
		if (!isfinite(gta[i]) || !isfinite(gtb[i]) || gta[i] != gtb[i])
			return false;
	return true;
}

static bool
dh_is_float_pt(rt_pixtype pt)
{ return pt == PT_32BF || pt == PT_64BF; }

static bool
dh_norm_nd(rt_pixtype pt, bool raw_has_nd, double raw_nd, bool *has_nd, double *nd_val)
{
	*has_nd = raw_has_nd;
	*nd_val = 0.0;
	if (!raw_has_nd)
		return true;
	if (pt == PT_16BF)
	{
		if (!isfinite(raw_nd) || fabs(raw_nd) > (double)POSTGIS_RT_16F_MAX)
			*has_nd = false;
		else
			*nd_val = rt_util_float16_to_float(rt_util_float_to_float16((float)raw_nd));
	}
	else if (pt == PT_32BF)
	{
		if (!isfinite(raw_nd) || fabs(raw_nd) > (double)FLT_MAX)
			*has_nd = false;
		else
			*nd_val = (double)(float)raw_nd;
	}
	else if (pt == PT_64BF)
	{
		if (!isfinite(raw_nd))
			*has_nd = false;
		else
			*nd_val = raw_nd;
	}
	else if (pt >= PT_END)
		return false;
	else
		*nd_val = raw_nd;
	return true;
}

static uint32_t
dh_read(const void *d, rt_pixtype pt, size_t i)
{
	return (pt == PT_8BUI) ? (uint32_t)((const uint8_t *)d)[i] : (uint32_t)((const uint16_t *)d)[i];
}

static double
dh_read_f(const void *d, rt_pixtype pt, size_t i)
{ return (pt == PT_32BF) ? (double)((const float *)d)[i] : ((const double *)d)[i]; }

static void
dh_write(void *d, rt_pixtype pt, size_t i, uint32_t v)
{
	if (pt == PT_8BUI)
		((uint8_t *)d)[i] = (uint8_t)v;
	else
		((uint16_t *)d)[i] = (uint16_t)v;
}

static void
dh_write_f(void *d, rt_pixtype pt, size_t i, double v)
{
	if (pt == PT_32BF)
		((float *)d)[i] = (float)v;
	else
		((double *)d)[i] = v;
}

static void
dh_copy_px(void *dst, const void *src, rt_pixtype pt, size_t i)
{
	size_t ps = (size_t)rt_pixtype_size(pt);

	memcpy((uint8_t *)dst + i * ps, (const uint8_t *)src + i * ps, ps);
}

static double
dh_avoid_nd_f(double v, rt_pixtype pt, bool has_nd, double nd_val)
{
	if (pt == PT_32BF)
	{
		float fv = (float)v;

		if (has_nd && (double)fv == nd_val)
		{
			float nv = (fv < FLT_MAX) ? nextafterf(fv, FLT_MAX) : nextafterf(fv, -FLT_MAX);

			if (isfinite(nv))
				fv = nv;
		}
		return (double)fv;
	}
	if (has_nd && v == nd_val)
	{
		double nv = (v < DBL_MAX) ? nextafter(v, DBL_MAX) : nextafter(v, -DBL_MAX);

		if (isfinite(nv))
			return nv;
	}
	return v;
}

static uint32_t
dh_float_to_bucket16(double v, double inv_white)
{
	double x = v * inv_white;

	if (x <= 0.0)
		return 0U;
	if (x >= 1.0)
		return 65535U;
	return (uint32_t)floor(x * 65535.0 + 0.5);
}

static bool
dh_rgb_valid_f(const dehaze_src_t *s, size_t idx, double raw_f[3])
{
	bool ok = true;

	for (uint32_t c = 0U; c < 3U; c++)
	{
		raw_f[c] = dh_read_f(s->src_data[c], s->pixtype, idx);
		if (!isfinite(raw_f[c]) || (s->has_nd[c] && raw_f[c] == s->nd_val[c]))
			ok = false;
	}
	return ok;
}

static uint32_t
dh_min3(const uint32_t v[3])
{
	uint32_t m = (v[0] < v[1]) ? v[0] : v[1];

	return (v[2] < m) ? v[2] : m;
}

static bool
dh_rgb_valid(const dehaze_src_t *s, size_t idx, uint32_t raw[3])
{
	bool ok = true;
	int c;

	if (s->is_float)
	{
		double raw_f[3];

		if (!dh_rgb_valid_f(s, idx, raw_f))
		{
			raw[0] = raw[1] = raw[2] = 0U;
			return false;
		}
		for (c = 0; c < 3; c++)
			raw[c] = dh_float_to_bucket16(raw_f[c], s->inv_white_ref);
		return true;
	}
	for (c = 0; c < 3; c++)
	{
		raw[c] = dh_read(s->src_data[c], s->pixtype, idx);
		if (s->has_nd[c] && (double)raw[c] == s->nd_val[c])
			ok = false;
	}
	return ok;
}

static bool
dh_is_highlight(const dehaze_src_t *s, const uint32_t raw[3])
{
	uint32_t mx = (raw[0] > raw[1]) ? raw[0] : raw[1];

	if (raw[2] > mx)
		mx = raw[2];
	return dh_min3(raw) >= s->white_thresh || mx >= s->max_int;
}

static double
dh_srgb_to_lin_d(double x)
{
	if (x <= 0.0)
		return 0.0;
	if (x >= 1.0)
		return 1.0;
	return (x <= 0.04045) ? (x / 12.92) : pow((x + 0.055) / 1.055, 2.4);
}

static float
dh_lin_to_srgb(float x)
{
	if (x <= 0.0f)
		return 0.0f;
	if (x >= 1.0f)
		return 1.0f;
	return (x <= 0.0031308f) ? (12.92f * x) : (1.055f * powf(x, 1.0f / 2.4f) - 0.055f);
}

static float
dh_smoothstep(float x)
{
	if (x <= 0.0f)
		return 0.0f;
	if (x >= 1.0f)
		return 1.0f;
	return x * x * (3.0f - 2.0f * x);
}

static float
dh_highlight_gain(float peak, float gain)
{
	float headroom = (1.0f - peak < 1e-6f) ? 1e-6f : (1.0f - peak);
	float lift = (gain > 1.0f) ? (gain - 1.0f) : 0.0f;
	float ratio = lift * peak / headroom;

	if (ratio > RT_DEHAZE_GAIN_KNEE)
	{
		float span = 1.0f - RT_DEHAZE_GAIN_KNEE;

		return 1.0f + lift * ((RT_DEHAZE_GAIN_KNEE - span * expm1f(-(ratio - RT_DEHAZE_GAIN_KNEE) / span)) / ratio);
	}
	return gain;
}

static bool
dh_copy_bytes(uint8_t *dst, const uint8_t *src, size_t nbytes)
{
	size_t off = 0U;

	while (off < nbytes)
	{
		size_t chunk = (nbytes - off > 4096U) ? 4096U : (nbytes - off);

		LW_ON_INTERRUPT(return false);
		memcpy(dst + off, src + off, chunk);
		off += chunk;
	}
	return true;
}

static rt_band
dh_copy_band_int(rt_band sb)
{
	rt_band rtn;
	uint32_t w, h;
	rt_pixtype pt;
	size_t n = 0U, bytes = 0U;
	uint8_t *dst;
	const uint8_t *src;

	if (!sb)
		return NULL;
	if (rt_band_is_offline(sb))
	{
		LW_ON_INTERRUPT(return NULL);
		return rt_band_duplicate(sb);
	}
	w = rt_band_get_width(sb);
	h = rt_band_get_height(sb);
	pt = rt_band_get_pixtype(sb);
	src = (const uint8_t *)rt_band_get_data(sb);
	if (!src || !dh_size_mul((size_t)w, (size_t)h, &n) || !dh_size_mul(n, (size_t)rt_pixtype_size(pt), &bytes))
		return NULL;
	dst = rtalloc(bytes ? bytes : 1U);
	if (!dst || !dh_copy_bytes(dst, src, bytes))
	{
		if (dst)
			rtdealloc(dst);
		return NULL;
	}
	rtn = rt_band_new_inline((uint16_t)w, (uint16_t)h, pt, 0, 0.0, dst);
	if (!rtn)
	{
		rtdealloc(dst);
		return NULL;
	}
	rt_band_set_ownsdata_flag(rtn, 1);
	rtn->nodataval = sb->nodataval;
	if (sb->hasnodata)
	{
		rtn->hasnodata = 1;
		rtn->isnodata = sb->isnodata;
	}
	LW_ON_INTERRUPT(rt_band_destroy(rtn); return NULL);
	return rtn;
}

static rt_raster
dh_clone_checked(rt_raster src)
{
	uint32_t w = rt_raster_get_width(src), h = rt_raster_get_height(src);
	uint16_t nb = rt_raster_get_num_bands(src), c;
	size_t n = 0U, total = 0U;
	double gt[6];
	rt_raster out;

	LW_ON_INTERRUPT(return NULL);
	if (w == 0U || h == 0U || rt_raster_is_empty(src))
	{
		out = rt_raster_clone(src, 1);
		if (!out)
			return NULL;
		LW_ON_INTERRUPT(rt_raster_destroy_with_bands(out); return NULL);
		return out;
	}
	if (!dh_size_mul((size_t)w, (size_t)h, &n))
		return NULL;
	for (c = 0U; c < nb; c++)
	{
		rt_band b = rt_raster_get_band(src, c);
		size_t bb = 0U;

		if (b && !rt_band_is_offline(b) &&
		    (!dh_size_mul(n, (size_t)rt_pixtype_size(rt_band_get_pixtype(b)), &bb) ||
		     !dh_size_add(total, bb, &total) || total > (size_t)RT_MAX_ALLOC_SIZE))
		{
			rterror("rt_raster_dehaze: Raster dimensions exceed allocation limit");
			return NULL;
		}
	}
	out = rt_raster_new(w, h);
	if (!out)
		return NULL;
	rt_raster_get_geotransform_matrix(src, gt);
	rt_raster_set_geotransform_matrix(out, gt);
	rt_raster_set_srid(out, rt_raster_get_srid(src));
	for (c = 0U; c < nb; c++)
	{
		rt_band dup;

		LW_ON_INTERRUPT(rt_raster_destroy_with_bands(out); return NULL);
		dup = dh_copy_band_int(rt_raster_get_band(src, c));
		if (!dup || rt_raster_add_band(out, dup, (int)c) < 0)
		{
			if (dup)
				rt_band_destroy(dup);
			rt_raster_destroy_with_bands(out);
			return NULL;
		}
	}
	LW_ON_INTERRUPT(rt_raster_destroy_with_bands(out); return NULL);
	return out;
}

/* Exact-sentinel range band reader; avoids FLT_EQ and avoids clamping infinite sentinels into finite maxima. */
static bool
dh_init_range_view(rt_band band, range_view_t *v)
{
	double nd = 0.0;

	memset(v, 0, sizeof(*v));
	v->pixtype = rt_band_get_pixtype(band);
	v->data = rt_band_get_data(band);
	if (!v->data)
	{
		v->band_is_nd = rt_band_get_isnodata_flag(band);
		return v->band_is_nd;
	}
	v->has_nd = rt_band_get_hasnodata_flag(band);
	if (!v->has_nd)
		return true;
	rt_band_get_nodata(band, &nd);
	return dh_norm_nd(v->pixtype, v->has_nd, nd, &v->has_nd, &v->nd_val);
}

static int
dh_read_range(const range_view_t *v, size_t idx, double *out_d)
{
	double val;

	if (v->band_is_nd)
		return 0;
	switch (v->pixtype)
	{
	case PT_1BB: case PT_2BUI: case PT_4BUI: case PT_8BUI:
		val = (double)((const uint8_t *)v->data)[idx]; break;
	case PT_8BSI: val = (double)((const int8_t *)v->data)[idx]; break;
	case PT_16BSI: val = (double)((const int16_t *)v->data)[idx]; break;
	case PT_16BUI: val = (double)((const uint16_t *)v->data)[idx]; break;
	case PT_16BF: val = (double)rt_util_float16_to_float(((const uint16_t *)v->data)[idx]); break;
	case PT_32BSI: val = (double)((const int32_t *)v->data)[idx]; break;
	case PT_32BUI: val = (double)((const uint32_t *)v->data)[idx]; break;
	case PT_32BF: val = (double)((const float *)v->data)[idx]; break;
	case PT_64BF: val = ((const double *)v->data)[idx]; break;
	default: return 0;
	}
	if (!isfinite(val) || (v->has_nd && val == v->nd_val) || val < 0.0)
		return 0;
	if (val == 0.0)
		return 1;
	*out_d = val;
	return 2; /* positive finite non-NODATA */
}

static uint32_t
dh_bin_of(double d, double d98)
{
	uint32_t b = (uint32_t)floor((d / d98) * (double)RT_DEHAZE_RANGE_BINS + 1e-12);

	return (b >= RT_DEHAZE_RANGE_BINS) ? (RT_DEHAZE_RANGE_BINS - 1U) : b;
}

static bool
dh_in_scope(const dehaze_src_t *s, size_t i, int32_t fbin, double d98, double *out_d, bool select_rgb)
{
	if (select_rgb)
	{
		double raw_f[3];
		double mx;

		if (!dh_rgb_valid_f(s, i, raw_f))
			return false;
		mx = fmax(raw_f[0], fmax(raw_f[1], raw_f[2]));
		if (!(mx > 0.0))
			return false;
		*out_d = mx;
		return true;
	}
	{
		uint32_t raw[3];

		if (!dh_rgb_valid(s, i, raw) || dh_read_range(&s->rview, i, out_d) != 2)
			return false;
		return fbin < 0 ||
		       (*out_d <= d98 && !dh_is_highlight(s, raw) && (int32_t)dh_bin_of(*out_d, d98) == fbin);
	}
}

/* Zero-bit-cast exact O(N) quantile selection via frexp() exponent + 7 radix passes on ldexp(m, 53). */
static bool
dh_select_d(const dehaze_src_t *s, uint64_t rank, int32_t fbin, double d98, bool select_rgb, double *out, bool *intr)
{
	uint64_t exp_hist[RT_DEHAZE_EXP_BINS], prefix = 0ULL, mask = 0ULL, rem = rank;
	int te = 0, pass;
	size_t i;
	uint32_t bk;

	memset(exp_hist, 0, sizeof(exp_hist));
	for (i = 0U; i < s->n; i++)
	{
		double d = 0.0;
		int e = 0, ei;

		if ((i & 4095U) == 0U)
			LW_ON_INTERRUPT(*intr = true; return false);
		if (!dh_in_scope(s, i, fbin, d98, &d, select_rgb))
			continue;
		(void)frexp(d, &e);
		ei = e - RT_DEHAZE_EXP_MIN;
		exp_hist[(ei < 0) ? 0 : (((uint32_t)ei >= RT_DEHAZE_EXP_BINS) ? (int)(RT_DEHAZE_EXP_BINS - 1U) : ei)]++;
	}
	for (bk = 0U; bk < RT_DEHAZE_EXP_BINS; bk++)
	{
		if (rem < exp_hist[bk]) { te = (int)bk + RT_DEHAZE_EXP_MIN; break; }
		rem -= exp_hist[bk];
	}
	for (pass = 0; pass < 7; pass++)
	{
		uint64_t hist[256];
		unsigned int sh = (unsigned int)((6 - pass) * 8), ch = 0U;

		memset(hist, 0, sizeof(hist));
		for (i = 0U; i < s->n; i++)
		{
			double d = 0.0, m;
			int e = 0;
			uint64_t mant;

			if ((i & 4095U) == 0U)
				LW_ON_INTERRUPT(*intr = true; return false);
			if (!dh_in_scope(s, i, fbin, d98, &d, select_rgb))
				continue;
			m = frexp(d, &e);
			if (e != te)
				continue;
			mant = (uint64_t)ldexp(m, 53);
			if ((mant & mask) == prefix)
				hist[(unsigned int)((mant >> sh) & 0xFFULL)]++;
		}
		for (bk = 0U; bk < 256U; bk++)
		{
			if (rem < hist[bk]) { ch = bk; break; }
			rem -= hist[bk];
		}
		prefix |= ((uint64_t)ch << sh);
		mask |= (0xFFULL << sh);
	}
	*out = ldexp((double)prefix, te - 53);
	return true;
}

static bool
dh_compute_white_ref(dehaze_src_t *s, bool *has_pos, bool *intr)
{
	size_t n_pos = 0U;
	double p95 = 0.0, p99 = 0.0;

	*has_pos = false;
	for (size_t i = 0U; i < s->n; i++)
	{
		double mx = 0.0;

		if ((i & 4095U) == 0U)
			LW_ON_INTERRUPT(*intr = true; return false);
		if (dh_in_scope(s, i, -1, 0.0, &mx, true))
			n_pos++;
	}
	if (n_pos == 0U)
		return true;
	*has_pos = true;
	if (!dh_select_d(s, ((uint64_t)(n_pos - 1U) * 95ULL) / 100ULL, -1, 0.0, true, &p95, intr))
		return false;
	if (p95 <= 1.2)
		s->white_ref = 1.0;
	else
	{
		if (!dh_select_d(s, ((uint64_t)(n_pos - 1U) * 99ULL) / 100ULL, -1, 0.0, true, &p99, intr))
			return false;
		s->white_ref = (p99 > 0.0 && isfinite(p99)) ? p99 : 1.0;
	}
	s->inv_white_ref = 1.0 / s->white_ref;
	return true;
}

static double
dh_eval_q(const double *q, const double *t, const double *w, uint32_t nb, double a, double jlo, double jhi)
{
	double val[RT_DEHAZE_RANGE_BINS], bw[RT_DEHAZE_RANGE_BINS], tw = 0.0, cw = 0.0, jp, cost = 0.0;
	uint32_t i;

	if (nb == 0U || nb > RT_DEHAZE_RANGE_BINS)
		return 0.0;

	for (i = 0U; i < nb; i++)
	{
		val[i] = (q[i] - a * (1.0 - t[i])) / t[i];
		bw[i] = w[i] * t[i];
		tw += bw[i];
	}
	for (i = 1U; i < nb; i++)
	{
		double kv = val[i], kw = bw[i];
		uint32_t j = i;

		while (j > 0U && kv < val[j - 1U])
		{
			val[j] = val[j - 1U];
			bw[j] = bw[j - 1U];
			j--;
		}
		val[j] = kv;
		bw[j] = kw;
	}
	jp = val[nb - 1U];
	for (i = 0U; i < nb; i++)
	{
		cw += bw[i];
		if (cw * 2.0 >= tw) { jp = val[i]; break; }
	}
	jp = (jp < jlo) ? jlo : ((jp > jhi) ? jhi : jp);
	for (i = 0U; i < nb; i++)
		cost += w[i] * fabs(q[i] - a * (1.0 - t[i]) - jp * t[i]);
	return cost;
}

static double
dh_eval_ak(const solver_ctx_t *ctx, uint32_t c, const double *t, double a)
{
	return dh_eval_q(ctx->q10[c], t, ctx->w, ctx->nbins, a, 0.0, a) +
	       dh_eval_q(ctx->q50[c], t, ctx->w, ctx->nbins, a, 0.0, 1.0);
}

static void
dh_prefix_min(const double *pe, const double *ce, const bool *ok, double *oe, uint32_t *oi)
{
	uint32_t ik;

	oe[0] = (ok[0] && (!pe || pe[0] < DBL_MAX)) ? ((pe ? pe[0] : 0.0) + ce[0]) : DBL_MAX;
	oi[0] = 0U;
	for (ik = 1U; ik < RT_DEHAZE_K_CANDS; ik++)
	{
		double v = (ok[ik] && (!pe || pe[ik] < DBL_MAX)) ? ((pe ? pe[ik] : 0.0) + ce[ik]) : DBL_MAX;

		oe[ik] = (v < oe[ik - 1U]) ? v : oe[ik - 1U];
		oi[ik] = (v < oe[ik - 1U]) ? ik : oi[ik - 1U];
	}
}

static bool
dh_solve_range(solver_ctx_t *ctx, uint32_t max_int, bool allow_hdr_air, range_model_t *m, bool *intr)
{
	const double phi = 0.6180339887498949;
	const double a_max = allow_hdr_air ? 2.0 : 1.0;
	bool in_s[3][RT_DEHAZE_K_CANDS], all_ok = true;
	uint32_t trend_n = 0U, ord[3] = {RT_DEHAZE_K_CANDS, RT_DEHAZE_K_CANDS, RT_DEHAZE_K_CANDS}, ik, c;
	double q_floor = (2.0 * ctx->sum_w) / (4.0 * (double)max_int);

	memset(in_s, 0, sizeof(in_s));
	for (ik = 0U; ik < RT_DEHAZE_K_CANDS; ik++)
	{
		double k = (double)ik / 128.0, t[RT_DEHAZE_RANGE_BINS] = {0};
		uint32_t i;

		if ((ik & 15U) == 0U)
			LW_ON_INTERRUPT(*intr = true; return false);
		for (i = 0U; i < ctx->nbins; i++)
			t[i] = exp(-k * ctx->u[i]);
		for (c = 0U; c < 3U; c++)
		{
			double lo = 0.0, hi = a_max, x1 = hi - phi * (hi - lo), x2 = lo + phi * (hi - lo);
			double f1 = dh_eval_ak(ctx, c, t, x1), f2 = dh_eval_ak(ctx, c, t, x2);
			int st;

			for (st = 0; st < 30; st++)
			{
				if (f1 <= f2) { hi = x2; x2 = x1; f2 = f1; x1 = hi - phi * (hi - lo); f1 = dh_eval_ak(ctx, c, t, x1); }
				else { lo = x1; x1 = x2; f1 = f2; x2 = lo + phi * (hi - lo); f2 = dh_eval_ak(ctx, c, t, x2); }
			}
			ctx->air[c][ik] = (f1 <= f2) ? x1 : x2;
			ctx->err[c][ik] = (f1 <= f2) ? f1 : f2;
		}
	}

	for (c = 0U; c < 3U; c++)
	{
		double e0 = ctx->err[c][0], emin = e0, thr, alo = a_max + 1.0, ahi = -1.0;
		uint32_t eidx = 0U, klo = RT_DEHAZE_K_CANDS, khi = 0U;
		bool trend;

		for (ik = 1U; ik < RT_DEHAZE_K_CANDS; ik++)
			if (ctx->err[c][ik] < emin) { emin = ctx->err[c][ik]; eidx = ik; }
		trend = (e0 > 0.0) && (2.0 * emin <= e0) && (eidx > 0U);
		trend_n += trend ? 1U : 0U;
		thr = emin + ((emin * 0.25 > q_floor) ? (emin * 0.25) : q_floor);
		for (ik = 0U; ik < RT_DEHAZE_K_CANDS; ik++)
		{
			if (ctx->err[c][ik] <= thr)
			{
				in_s[c][ik] = true;
				if (ik < klo) klo = ik;
				if (ik > khi) khi = ik;
				if (ctx->air[c][ik] < alo) alo = ctx->air[c][ik];
				if (ctx->air[c][ik] > ahi) ahi = ctx->air[c][ik];
			}
		}
		if (!(trend && klo <= khi && (khi - klo) <= RT_DEHAZE_K_MAX_W && (ahi - alo) <= RT_DEHAZE_A_MAX_W &&
		      klo > 0U && khi < RT_DEHAZE_K_CANDS - 1U && alo > 1e-6 && ahi < a_max - 1e-6))
			all_ok = false;
	}

	for (c = 0U; c < 3U; c++)
		for (ik = (c == 0U) ? 0U : ord[c - 1U]; ik < RT_DEHAZE_K_CANDS; ik++)
			if (in_s[c][ik]) { ord[c] = ik; break; }

	if (all_ok && ord[2] < RT_DEHAZE_K_CANDS)
	{
		double pr_e[RT_DEHAZE_K_CANDS], prg_e[RT_DEHAZE_K_CANDS], best = DBL_MAX;
		uint32_t pr_i[RT_DEHAZE_K_CANDS], prg_i[RT_DEHAZE_K_CANDS], bkr = 0U, bkg = 0U, bkb = 0U;

		dh_prefix_min(NULL, ctx->err[0], in_s[0], pr_e, pr_i);
		dh_prefix_min(pr_e, ctx->err[1], in_s[1], prg_e, prg_i);
		for (ik = 0U; ik < RT_DEHAZE_K_CANDS; ik++)
		{
			double tot = (in_s[2][ik] && prg_e[ik] < DBL_MAX) ? (prg_e[ik] + ctx->err[2][ik]) : DBL_MAX;

			if (tot < best) { best = tot; bkb = ik; bkg = prg_i[ik]; bkr = pr_i[bkg]; }
		}
		if (best < DBL_MAX && bkr > 0U && bkb < RT_DEHAZE_K_CANDS - 1U)
		{
			m->mode = RANGE_FIT;
			m->fit_k[0] = (double)bkr / 128.0; m->fit_k[1] = (double)bkg / 128.0; m->fit_k[2] = (double)bkb / 128.0;
			m->fit_air[0] = ctx->air[0][bkr]; m->fit_air[1] = ctx->air[1][bkg]; m->fit_air[2] = ctx->air[2][bkb];
			return true;
		}
	}

	if (trend_n >= 2U)
	{
		uint32_t en = 0U, i;

		/* When independent per-channel fits stay loose (e.g. a mid-range albedo dip or
		 * far-range jump creates a flat k*A valley in one channel), fall back to a shared
		 * Beer-Lambert extinction k minimizing the summed RGB L1 error. Floor each channel's
		 * asymptote by max(q10) / (1 - exp(-k * u_max)) so an albedo jump cannot place A
		 * below the observed far-range dark quantile and cause a magenta/red blowup. */
		if (ord[2] < RT_DEHAZE_K_CANDS)
		{
			double e0_tot = ctx->err[0][0] + ctx->err[1][0] + ctx->err[2][0];
			double best_tot = DBL_MAX;
			uint32_t best_ik = 0U;

			for (uint32_t jk = 1U; jk < RT_DEHAZE_K_CANDS - 1U; jk++)
			{
				double tot = ctx->err[0][jk] + ctx->err[1][jk] + ctx->err[2][jk];

				if (tot < best_tot)
				{
					best_tot = tot;
					best_ik = jk;
				}
			}
			if (best_ik > 0U && 2.5 * best_tot <= e0_tot)
			{
				double k = (double)best_ik / 128.0;
				double vmax = -expm1(-k * ctx->u[ctx->nbins - 1U]);
				double air_s[3];
				bool air_ok = (vmax > 1e-9);

				for (uint32_t ch = 0U; ch < 3U && air_ok; ch++)
				{
					double qmax = 0.0;
					double a_floor;

					for (uint32_t bi = 0U; bi < ctx->nbins; bi++)
						if (ctx->q10[ch][bi] > qmax)
							qmax = ctx->q10[ch][bi];
					a_floor = qmax / vmax;
					air_s[ch] = (ctx->air[ch][best_ik] > a_floor) ? ctx->air[ch][best_ik] : a_floor;
					if (!(air_s[ch] > 1e-6 && air_s[ch] < a_max - 1e-6))
						air_ok = false;
				}
				if (air_ok)
				{
					m->mode = RANGE_FIT;
					for (uint32_t ch = 0U; ch < 3U; ch++)
					{
						m->fit_k[ch] = k;
						m->fit_air[ch] = air_s[ch];
					}
					return true;
				}
			}
		}

		m->mode = RANGE_HYBRID;
		for (i = 0U; i < ctx->nbins; i++)
		{
			if (en > 0U && ctx->u[i] <= m->env_u[en - 1U])
			{
				for (c = 0U; c < 3U; c++)
					if ((float)ctx->q10[c][i] < m->env_q10[c][en - 1U])
						m->env_q10[c][en - 1U] = (float)ctx->q10[c][i];
			}
			else
			{
				m->env_u[en] = ctx->u[i];
				for (c = 0U; c < 3U; c++)
					m->env_q10[c][en] = (float)ctx->q10[c][i];
				en++;
			}
		}
		m->env_count = en;
		return true;
	}
	m->mode = RANGE_IDENTITY;
	return true;
}

static uint32_t
dh_hist_q(const uint32_t *h, uint32_t len, uint64_t rank)
{
	uint32_t i;

	for (i = 0U; i < len; i++)
	{
		if (rank < (uint64_t)h[i])
			return i;
		rank -= (uint64_t)h[i];
	}
	return len - 1U;
}

static bool
dh_bin_ok(const range_hists_t *h, uint32_t b)
{
	return h->bin_kept[b] >= RT_DEHAZE_MIN_BIN_N && (uint64_t)h->bin_rej[b] * 4ULL <= (uint64_t)h->bin_total[b];
}

static bool
dh_fit_range(const dehaze_src_t *s, range_model_t *m, bool *has_pos, bool *intr)
{
	range_hists_t *h = NULL;
	solver_ctx_t *ctx = NULL;
	size_t n_pos = 0U, i;
	double d98 = 0.0, d10 = 0.0, d90 = 0.0, sd98;
	uint32_t umin = RT_DEHAZE_U_SCALE + 1U, umax = 0U, nk = 0U, oi = 0U, b, c, p;
	int de = 0;
	bool ok = false;

	memset(m, 0, sizeof(*m));
	m->mode = RANGE_BLIND;
	*has_pos = false;
	for (i = 0U; i < s->n; i++)
	{
		double d = 0.0;

		if ((i & 4095U) == 0U)
			LW_ON_INTERRUPT(*intr = true; return false);
		if (dh_in_scope(s, i, -1, 0.0, &d, false))
			n_pos++;
	}
	if (n_pos == 0U)
		return true;
	*has_pos = true;
	if (n_pos < (size_t)RT_DEHAZE_MIN_BINS * RT_DEHAZE_MIN_BIN_N)
		return true;
	if (!dh_select_d(s, ((uint64_t)(n_pos - 1U) * 98ULL) / 100ULL, -1, 0.0, false, &d98, intr) ||
	    !dh_select_d(s, ((uint64_t)(n_pos - 1U) * 10ULL) / 100ULL, -1, 0.0, false, &d10, intr) ||
	    !dh_select_d(s, ((uint64_t)(n_pos - 1U) * 90ULL) / 100ULL, -1, 0.0, false, &d90, intr))
		return false;
	if (!(d98 > 0.0) || !isfinite(d98))
		return true;
	m->d_scale = d98;
	sd98 = frexp(d98, &de);
	if (5.0 * (ldexp(d90, -de) - ldexp(d10, -de)) < sd98 * (1.0 - 1e-12))
		return true;

	h = rtalloc(sizeof(*h));
	ctx = rtalloc(sizeof(*ctx));
	if (!h || !ctx)
	{
		if (h) rtdealloc(h);
		if (ctx) rtdealloc(ctx);
		rterror("rt_raster_dehaze: Out of memory allocating range estimator");
		return false;
	}
	memset(h, 0, sizeof(*h));
	memset(ctx, 0, sizeof(*ctx));

	for (i = 0U; i < s->n; i++)
	{
		uint32_t raw[3], bin, blo, uq;
		double d = 0.0;

		if ((i & 4095U) == 0U)
			LW_ON_INTERRUPT(*intr = true; rtdealloc(ctx); rtdealloc(h); return false);
		if (!dh_rgb_valid(s, i, raw) || dh_read_range(&s->rview, i, &d) != 2 || d > d98)
			continue;
		bin = dh_bin_of(d, d98);
		blo = bin * RT_DEHAZE_BIN_WQ;
		uq = (uint32_t)floor((d / d98) * (double)RT_DEHAZE_U_SCALE + 0.5 + 1e-12);
		uq = (uq < blo) ? blo : ((uq > blo + RT_DEHAZE_BIN_WQ) ? (blo + RT_DEHAZE_BIN_WQ) : uq);
		h->bin_total[bin]++;
		if (dh_is_highlight(s, raw)) { h->bin_rej[bin]++; continue; }
		h->bin_kept[bin]++;
		h->u_hist[bin][uq - blo]++;
		for (c = 0U; c < 3U; c++)
			h->rgb_hi[bin][c][(s->pixtype == PT_8BUI) ? raw[c] : (raw[c] >> 8)]++;
	}

	for (b = 0U; b < RT_DEHAZE_RANGE_BINS; b++)
	{
		uint32_t kept = h->bin_kept[b], umed;

		if (!dh_bin_ok(h, b))
			continue;
		umed = b * RT_DEHAZE_BIN_WQ + dh_hist_q(h->u_hist[b], RT_DEHAZE_BIN_WQ + 1U, (uint64_t)(kept - 1U) / 2ULL);
		ctx->u[nk] = (double)umed / (double)RT_DEHAZE_U_SCALE;
		ctx->w[nk] = (umed >= 49152U) ? 2.0 : 1.0;
		ctx->sum_w += ctx->w[nk];
		if (umed < umin) umin = umed;
		if (umed > umax) umax = umed;
		for (c = 0U; c < 3U; c++)
			for (p = 0U; p < 2U; p++)
			{
				uint64_t rem = ((uint64_t)(kept - 1U) * (p ? 50ULL : 10ULL)) / 100ULL;
				uint32_t bk;

				for (bk = 0U; bk < 256U; bk++)
				{
					if (rem < (uint64_t)h->rgb_hi[b][c][bk])
					{
						h->tgt_hi[b][c][p] = bk;
						h->tgt_lo_rank[b][c][p] = rem;
						break;
					}
					rem -= (uint64_t)h->rgb_hi[b][c][bk];
				}
			}
		nk++;
	}

	if (nk < RT_DEHAZE_MIN_BINS) { rtdealloc(ctx); rtdealloc(h); return true; }
	if ((umax - umin) < RT_DEHAZE_MIN_MED_Q)
	{
		bool span_ok = false;

		if ((umax - umin) + 2U >= RT_DEHAZE_MIN_MED_Q)
		{
			uint32_t bl = RT_DEHAZE_RANGE_BINS, bh = 0U;
			double dl = 0.0, dh = 0.0;

			for (b = 0U; b < RT_DEHAZE_RANGE_BINS; b++)
				if (dh_bin_ok(h, b)) { if (b < bl) bl = b; bh = b; }
			if (bl < bh)
			{
				if (!dh_select_d(s,
						 (uint64_t)(h->bin_kept[bl] - 1U) / 2ULL,
						 (int32_t)bl,
						 d98,
						 false,
						 &dl,
						 intr) ||
				    !dh_select_d(
					s, (uint64_t)(h->bin_kept[bh] - 1U) / 2ULL, (int32_t)bh, d98, false, &dh, intr))
				{
					rtdealloc(ctx); rtdealloc(h); return false;
				}
				span_ok = (4.0 * (ldexp(dh, -de) - ldexp(dl, -de)) >= sd98 * (1.0 - 1e-12));
			}
		}
		if (!span_ok) { rtdealloc(ctx); rtdealloc(h); return true; }
	}

	if (s->pixtype != PT_8BUI)
	{
		for (i = 0U; i < s->n; i++)
		{
			uint32_t raw[3], bin;
			double d = 0.0;

			if ((i & 4095U) == 0U)
				LW_ON_INTERRUPT(*intr = true; rtdealloc(ctx); rtdealloc(h); return false);
			if (!dh_rgb_valid(s, i, raw) || dh_read_range(&s->rview, i, &d) != 2 || d > d98 || dh_is_highlight(s, raw))
				continue;
			bin = dh_bin_of(d, d98);
			if (!dh_bin_ok(h, bin))
				continue;
			for (c = 0U; c < 3U; c++)
				for (p = 0U; p < 2U; p++)
					if ((raw[c] >> 8) == h->tgt_hi[bin][c][p])
						h->rgb_lo[bin][c][p][raw[c] & 0xFFU]++;
		}
	}

	for (b = 0U; b < RT_DEHAZE_RANGE_BINS; b++)
	{
		if (!dh_bin_ok(h, b))
			continue;
		for (c = 0U; c < 3U; c++)
		{
			uint32_t c10 = (s->pixtype == PT_8BUI) ? h->tgt_hi[b][c][0]
							       : ((h->tgt_hi[b][c][0] << 8) | dh_hist_q(h->rgb_lo[b][c][0], 256U, h->tgt_lo_rank[b][c][0]));
			uint32_t c50 = (s->pixtype == PT_8BUI) ? h->tgt_hi[b][c][1]
							       : ((h->tgt_hi[b][c][1] << 8) | dh_hist_q(h->rgb_lo[b][c][1], 256U, h->tgt_lo_rank[b][c][1]));

			double q10n = (double)c10 / (double)s->max_int;
			double q50n = (double)c50 / (double)s->max_int;

			ctx->q10[c][oi] = s->is_float ? q10n : dh_srgb_to_lin_d(q10n);
			ctx->q50[c][oi] = s->is_float ? q50n : dh_srgb_to_lin_d(q50n);
		}
		oi++;
	}
	ctx->nbins = oi;
	rtdealloc(h);
	ok = dh_solve_range(ctx, s->max_int, s->is_float, m, intr);
	rtdealloc(ctx);
	return ok;
}

static float
dh_env_q10(const range_model_t *m, uint32_t c, double u)
{
	uint32_t i;

	if (m->env_count == 0U) return 1.0f;
	if (u <= m->env_u[0]) return m->env_q10[c][0];
	if (u >= m->env_u[m->env_count - 1U]) return m->env_q10[c][m->env_count - 1U];
	for (i = 0U; i + 1U < m->env_count; i++)
		if (u <= m->env_u[i + 1U])
		{
			double sp = m->env_u[i + 1U] - m->env_u[i];
			double t = (sp > 0.0) ? ((u - m->env_u[i]) / sp) : 0.0;

			return (float)((1.0 - t) * m->env_q10[c][i] + t * m->env_q10[c][i + 1U]);
		}
	return m->env_q10[c][m->env_count - 1U];
}

static void
dh_free_bufs(dehaze_bufs_t *b)
{
	void *p[20] = {b->lin[0], b->lin[1], b->lin[2], b->dc_smooth[0], b->dc_smooth[1], b->dc_smooth[2],
		       b->guide, b->mean_i, b->mean_ii, b->dark_src, b->dark, b->tmp_f, b->gf_mean_p,
		       b->gf_mean_ip, b->valid, b->dq_idx, b->prefix_sum, b->prefix_cnt, b->box_sum, b->box_cnt};
	int i;

	for (i = 0; i < 20; i++)
		if (p[i]) rtdealloc(p[i]);
	memset(b, 0, sizeof(*b));
}

static bool
dh_alloc_bufs(dehaze_bufs_t *b, size_t n, uint32_t md, bool box)
{
	size_t bf = 0U, bd = 0U, bu32 = 0U, mp = 0U, sd = 0U, sp = 0U, sc = 0U, tot = 0U, tmp = 0U;
	int c;

	memset(b, 0, sizeof(*b));
	if (n == 0U || !dh_size_add((size_t)md, 1U, &mp) || !dh_size_mul(n, sizeof(float), &bf) ||
	    !dh_size_mul(n, sizeof(double), &bd) || !dh_size_mul(n, sizeof(uint32_t), &bu32) ||
	    !dh_size_mul((size_t)md, sizeof(uint32_t), &sd) || !dh_size_mul(mp, sizeof(double), &sp) ||
	    !dh_size_mul(mp, sizeof(uint32_t), &sc) || bd > (size_t)RT_MAX_ALLOC_SIZE ||
	    !dh_size_mul(bf, 9U, &tmp) || !dh_size_add(tot, tmp, &tot) || !dh_size_add(tot, n, &tot) ||
	    !dh_size_add(tot, sd, &tot) || !dh_size_add(tot, sp, &tot) || !dh_size_add(tot, sc, &tot) ||
	    (box && (!dh_size_mul(bf, 5U, &tmp) || !dh_size_add(tot, tmp, &tot) ||
		     !dh_size_add(tot, bd, &tot) || !dh_size_add(tot, bu32, &tot))) ||
	    tot > (size_t)RT_MAX_ALLOC_SIZE)
	{
		rterror("rt_raster_dehaze: Raster dimensions exceed allocation limit");
		return false;
	}
	for (c = 0; c < 3; c++)
	{
		b->lin[c] = rtalloc(bf);
		b->dc_smooth[c] = rtalloc(bf);
		if (!b->lin[c] || !b->dc_smooth[c]) { dh_free_bufs(b); return false; }
	}
	b->dark_src = rtalloc(bf); b->dark = rtalloc(bf); b->tmp_f = rtalloc(bf);
	b->valid = rtalloc(n); b->dq_idx = rtalloc(sd); b->prefix_sum = rtalloc(sp); b->prefix_cnt = rtalloc(sc);
	if (!b->dark_src || !b->dark || !b->tmp_f || !b->valid || !b->dq_idx || !b->prefix_sum || !b->prefix_cnt)
	{ dh_free_bufs(b); return false; }
	if (box)
	{
		b->guide = rtalloc(bf); b->mean_i = rtalloc(bf); b->mean_ii = rtalloc(bf);
		b->gf_mean_p = rtalloc(bf); b->gf_mean_ip = rtalloc(bf);
		b->box_sum = rtalloc(bd); b->box_cnt = rtalloc(bu32);
		if (!b->guide || !b->mean_i || !b->mean_ii || !b->gf_mean_p || !b->gf_mean_ip || !b->box_sum || !b->box_cnt)
		{ dh_free_bufs(b); return false; }
	}
	return true;
}

static void
dh_min_1d(const float *in, float *out, size_t stride, uint32_t len, uint32_t rad, uint32_t *dq)
{
	uint32_t er, hd = 0U, tl = 0U, i, j;

	if (len == 0U) return;
	if (rad == 0U || len == 1U)
	{
		for (i = 0U; i < len; i++) out[(size_t)i * stride] = in[(size_t)i * stride];
		return;
	}
	er = (rad >= len) ? (len - 1U) : rad;
	for (j = 0U; j < er; j++)
	{
		float v = in[(size_t)j * stride];

		while (tl > hd && in[(size_t)dq[tl - 1U] * stride] >= v) tl--;
		dq[tl++] = j;
	}
	for (i = 0U; i < len; i++)
	{
		uint32_t hi = i + er, lo = (i > er) ? (i - er) : 0U;

		if (hi < len)
		{
			float v = in[(size_t)hi * stride];

			while (tl > hd && in[(size_t)dq[tl - 1U] * stride] >= v) tl--;
			dq[tl++] = hi;
		}
		while (hd < tl && dq[hd] < lo) hd++;
		out[(size_t)i * stride] = in[(size_t)dq[hd] * stride];
	}
}

static bool
dh_dark_ch(dehaze_bufs_t *b, uint32_t w, uint32_t h, uint32_t rad)
{
	uint32_t y, x;

	if (rad == 0U)
		return dh_copy_bytes((uint8_t *)b->dark, (const uint8_t *)b->dark_src, (size_t)w * h * sizeof(float));
	for (y = 0U; y < h; y++)
	{
		LW_ON_INTERRUPT(return false);
		dh_min_1d(b->dark_src + (size_t)y * w, b->tmp_f + (size_t)y * w, 1U, w, rad, b->dq_idx);
	}
	for (x = 0U; x < w; x++)
	{
		LW_ON_INTERRUPT(return false);
		dh_min_1d(b->tmp_f + x, b->dark + x, (size_t)w, h, rad, b->dq_idx);
	}
	return true;
}

static uint32_t
dh_code_clamped(const dehaze_bufs_t *b, size_t i, uint32_t max_int)
{
	uint32_t code = (uint32_t)b->dark[i];

	return (code > max_int) ? max_int : code;
}

static bool
dh_air_scan(const dehaze_bufs_t *b, size_t n, uint32_t max_int, int32_t hi_filter, uint32_t hist[256], bool *intr)
{
	bool is16 = (max_int > 255U);
	size_t i;

	memset(hist, 0, 256U * sizeof(uint32_t));
	for (i = 0U; i < n; i++)
	{
		if ((i & 4095U) == 0U)
			LW_ON_INTERRUPT(*intr = true; return false);
		if (b->valid[i])
		{
			uint32_t code = dh_code_clamped(b, i, max_int);

			if (hi_filter < 0)
				hist[is16 ? (code >> 8) : code]++;
			else if ((int32_t)(code >> 8) == hi_filter)
				hist[code & 0xFFU]++;
		}
	}
	return true;
}

static uint32_t
dh_hist_top(const uint32_t hist[256], size_t target, size_t *acc_out)
{
	size_t acc = 0U;
	int bk;

	for (bk = 255; bk >= 0; bk--)
	{
		if (acc + hist[bk] >= target)
		{
			if (acc_out)
				*acc_out = acc;
			return (uint32_t)bk;
		}
		acc += hist[bk];
	}
	if (acc_out)
		*acc_out = acc;
	return 0U;
}

/* Exact O(N) two-stage 256-bin integer dark-channel airlight histogram. */
static bool
dh_airlight(const dehaze_bufs_t *b, size_t n, size_t n_valid, uint32_t max_int, float air[3], bool *intr)
{
	uint32_t hist[256], t_hi, t_code;
	size_t top_k = (size_t)ceil((double)n_valid * 0.001), i, acc = 0U, cnt = 0U;
	double sum[3] = {0.0, 0.0, 0.0};
	int c;

	if (top_k < 1U)
		top_k = 1U;
	if (!dh_air_scan(b, n, max_int, -1, hist, intr))
		return false;
	t_hi = dh_hist_top(hist, top_k, &acc);
	if (max_int <= 255U)
		t_code = t_hi;
	else
	{
		if (!dh_air_scan(b, n, max_int, (int32_t)t_hi, hist, intr))
			return false;
		t_code = (t_hi << 8) | dh_hist_top(hist, top_k - acc, NULL);
	}
	for (i = 0U; i < n; i++)
	{
		if ((i & 4095U) == 0U)
			LW_ON_INTERRUPT(*intr = true; return false);
		if (b->valid[i] && dh_code_clamped(b, i, max_int) >= t_code)
		{
			for (c = 0; c < 3; c++)
				sum[c] += (double)b->lin[c][i];
			cnt++;
		}
	}
	if (cnt == 0U)
		return false;
	for (c = 0; c < 3; c++)
		air[c] = (float)(sum[c] / (double)cnt);
	if (RT_DEHAZE_LUMA_R * air[0] + RT_DEHAZE_LUMA_G * air[1] + RT_DEHAZE_LUMA_B * air[2] <= 1e-4f)
		return false;
	for (c = 0; c < 3; c++)
		air[c] = (air[c] < 1e-4f) ? 1e-4f : ((air[c] > 1.0f) ? 1.0f : air[c]);
	return true;
}

static bool
dh_box_mean(dehaze_bufs_t *b, const float *src, float *dst, uint32_t w, uint32_t h, uint32_t rad)
{
	uint32_t er, y, x;

	if (rad == 0U)
		return (dst == src) || dh_copy_bytes((uint8_t *)dst, (const uint8_t *)src, (size_t)w * h * sizeof(float));
	er = (rad >= w) ? (w - 1U) : rad;
	for (y = 0U; y < h; y++)
	{
		size_t row = (size_t)y * w;

		LW_ON_INTERRUPT(return false);
		b->prefix_sum[0] = 0.0; b->prefix_cnt[0] = 0U;
		for (x = 0U; x < w; x++)
		{
			b->prefix_sum[x + 1U] = b->prefix_sum[x] + (b->valid[row + x] ? (double)src[row + x] : 0.0);
			b->prefix_cnt[x + 1U] = b->prefix_cnt[x] + (b->valid[row + x] ? 1U : 0U);
		}
		for (x = 0U; x < w; x++)
		{
			uint32_t lo = (x > er) ? (x - er) : 0U, hi = (x + er < w) ? (x + er) : (w - 1U);

			b->box_sum[row + x] = b->prefix_sum[hi + 1U] - b->prefix_sum[lo];
			b->box_cnt[row + x] = b->prefix_cnt[hi + 1U] - b->prefix_cnt[lo];
		}
	}
	er = (rad >= h) ? (h - 1U) : rad;
	for (x = 0U; x < w; x++)
	{
		LW_ON_INTERRUPT(return false);
		b->prefix_sum[0] = 0.0; b->prefix_cnt[0] = 0U;
		for (y = 0U; y < h; y++)
		{
			b->prefix_sum[y + 1U] = b->prefix_sum[y] + b->box_sum[(size_t)y * w + x];
			b->prefix_cnt[y + 1U] = b->prefix_cnt[y] + b->box_cnt[(size_t)y * w + x];
		}
		for (y = 0U; y < h; y++)
		{
			uint32_t lo = (y > er) ? (y - er) : 0U, hi = (y + er < h) ? (y + er) : (h - 1U);
			uint32_t cnt = b->prefix_cnt[hi + 1U] - b->prefix_cnt[lo];

			dst[(size_t)y * w + x] = cnt ? (float)((b->prefix_sum[hi + 1U] - b->prefix_sum[lo]) / cnt) : 0.0f;
		}
	}
	return true;
}

static bool
dh_guided_filter(dehaze_bufs_t *b, const float *p, float *out, uint32_t w, uint32_t h, uint32_t rad)
{
	size_t n = (size_t)w * h, i;

	if (rad == 0U)
		return dh_copy_bytes((uint8_t *)out, (const uint8_t *)p, n * sizeof(float));
	for (i = 0U; i < n; i++)
	{
		if ((i & 4095U) == 0U) LW_ON_INTERRUPT(return false);
		b->tmp_f[i] = b->valid[i] ? (b->guide[i] * p[i]) : 0.0f;
	}
	if (!dh_box_mean(b, p, b->gf_mean_p, w, h, rad) || !dh_box_mean(b, b->tmp_f, b->gf_mean_ip, w, h, rad))
		return false;
	for (i = 0U; i < n; i++)
	{
		if ((i & 4095U) == 0U) LW_ON_INTERRUPT(return false);
		if (b->valid[i])
		{
			float vi = b->mean_ii[i] - b->mean_i[i] * b->mean_i[i];
			float a = (b->gf_mean_ip[i] - b->mean_i[i] * b->gf_mean_p[i]) /
				  (((vi > 0.0f) ? vi : 0.0f) + RT_DEHAZE_GUIDED_EPS);

			b->tmp_f[i] = a;
			b->dark_src[i] = b->gf_mean_p[i] - a * b->mean_i[i];
		}
		else { b->tmp_f[i] = 0.0f; b->dark_src[i] = 0.0f; }
	}
	if (!dh_box_mean(b, b->tmp_f, b->tmp_f, w, h, rad) || !dh_box_mean(b, b->dark_src, b->dark_src, w, h, rad))
		return false;
	for (i = 0U; i < n; i++)
	{
		if ((i & 4095U) == 0U) LW_ON_INTERRUPT(return false);
		out[i] = b->valid[i] ? (b->tmp_f[i] * b->guide[i] + b->dark_src[i]) : 0.0f;
	}
	return true;
}

static void
dh_free_dq(dehaze_src_t *s)
{
	if (s->dq_rast)
	{
		rt_raster_destroy_with_bands(s->dq_rast);
		s->dq_rast = NULL;
	}
	s->dq_data[0] = s->dq_data[1] = s->dq_data[2] = NULL;
}

static bool
dh_dequant_8b_raster(dehaze_src_t *s)
{
	rt_raster rgb8;
	rt_raster dq;
	int c;

	if (s->pixtype != PT_8BUI)
		return true;
	LW_ON_INTERRUPT(return false);
	rgb8 = rt_raster_new((uint16_t)s->w, (uint16_t)s->h);
	if (!rgb8)
		return false;
	for (c = 0; c < 3; c++)
	{
		rt_band sb = rt_raster_get_band(s->src, (uint16_t)c);
		rt_band wb = rt_band_new_inline((uint16_t)s->w,
						(uint16_t)s->h,
						PT_8BUI,
						s->has_nd[c] ? 1U : 0U,
						s->has_nd[c] ? s->nd_val[c] : 0.0,
						rt_band_get_data(sb));

		if (!wb || rt_raster_add_band(rgb8, wb, c) < 0)
		{
			if (wb)
				rt_band_destroy(wb);
			rt_raster_destroy_with_bands(rgb8);
			return false;
		}
	}
	dq = rt_raster_dequantize(rgb8, PT_16BUI, NULL);
	rt_raster_destroy_with_bands(rgb8);
	if (!dq)
		return false;
	LW_ON_INTERRUPT(rt_raster_destroy_with_bands(dq); return false);
	for (c = 0; c < 3; c++)
	{
		rt_band db = rt_raster_get_band(dq, (uint16_t)c);

		if (!db || !rt_band_get_data(db))
		{
			rt_raster_destroy_with_bands(dq);
			return false;
		}
		s->dq_data[c] = (const uint16_t *)rt_band_get_data(db);
	}
	s->dq_rast = dq;
	return true;
}

static void
dh_safeguards(const float obs[3], const float air[3], float drop[3])
{
	int c;

	for (c = 0; c < 3; c++)
	{
		float lim = (obs[c] <= 0.0f) ? 0.0f : (RT_DEHAZE_SHADOW_KEEP * obs[c]) / air[c];

		if (drop[c] > lim) drop[c] = lim;
	}
	if (drop[1] > drop[2]) drop[1] = drop[2];
	if (drop[0] > drop[1]) drop[0] = drop[1];
}

static uint32_t
dh_quant(float lin, float scale, uint32_t max_int, bool has_nd, double nd_val)
{
	double sc = floor((double)dh_lin_to_srgb(lin) * (double)scale + 0.5);
	uint32_t out = (uint32_t)((sc < 0.0) ? 0.0 : ((sc > (double)max_int) ? (double)max_int : sc));

	if (has_nd && (double)out == nd_val)
		out = (out < max_int) ? (out + 1U) : ((out > 0U) ? (out - 1U) : 0U);
	return out;
}

static rt_raster
dh_create_out(const dehaze_src_t *s, void *dst_data[3])
{
	size_t bb = 0U, tot = 0U, ps = (size_t)rt_pixtype_size(s->pixtype);
	double gt[6];
	rt_raster dst;
	int c;

	if (!dh_size_mul(s->n, ps, &bb) || !dh_size_mul(bb, 3U, &tot) || tot > (size_t)RT_MAX_ALLOC_SIZE)
		return NULL;
	if (s->nbands == 4)
	{
		rt_band ab = rt_raster_get_band(s->src, 3);
		size_t abytes = 0U;

		if (ab && !rt_band_is_offline(ab) &&
		    (!dh_size_mul(s->n, (size_t)rt_pixtype_size(rt_band_get_pixtype(ab)), &abytes) ||
		     !dh_size_add(tot, abytes, &tot) || tot > (size_t)RT_MAX_ALLOC_SIZE))
			return NULL;
	}
	dst = rt_raster_new(s->w, s->h);
	if (!dst) return NULL;
	rt_raster_get_geotransform_matrix(s->src, gt);
	rt_raster_set_geotransform_matrix(dst, gt);
	rt_raster_set_srid(dst, rt_raster_get_srid(s->src));
	for (c = 0; c < 3; c++)
	{
		void *mem = rtalloc(bb);
		rt_band b = mem ? rt_band_new_inline(s->w,
						     s->h,
						     s->pixtype,
						     s->raw_has_nd[c] ? 1 : 0,
						     s->raw_has_nd[c] ? s->raw_nd_val[c] : 0.0,
						     mem)
				: NULL;

		if (!b) { if (mem) rtdealloc(mem); rt_raster_destroy_with_bands(dst); return NULL; }
		if (!s->raw_has_nd[c])
			b->nodataval = s->raw_nd_val[c];
		rt_band_set_ownsdata_flag(b, 1);
		if (rt_raster_add_band(dst, b, c) < 0)
		{ rt_band_destroy(b); rt_raster_destroy_with_bands(dst); return NULL; }
		dst_data[c] = mem;
	}
	if (s->nbands == 4)
	{
		rt_band ab = dh_copy_band_int(rt_raster_get_band(s->src, 3));

		if (!ab || rt_raster_add_band(dst, ab, 3) < 0)
		{ if (ab) rt_band_destroy(ab); rt_raster_destroy_with_bands(dst); return NULL; }
	}
	return dst;
}

static rt_raster
dh_render_fit(const dehaze_src_t *s, const range_model_t *m, double strength, double min_t)
{
	void *dd[3];
	rt_raster dst = dh_create_out(s, dd);
	uint32_t y, x;
	int c;

	if (!dst) return NULL;
	for (y = 0U; y < s->h; y++)
	{
		LW_ON_INTERRUPT(rt_raster_destroy_with_bands(dst); return NULL);
		for (x = 0U; x < s->w; x++)
		{
			size_t idx = (size_t)y * s->w + x;
			uint32_t raw[3] = {0U, 0U, 0U};
			double raw_f[3] = {0.0, 0.0, 0.0};
			double d = 0.0, u, ht, f_base, v[3], obs[3], f_ch[3];
			bool valid;
			float min_n;

			valid = s->is_float ? dh_rgb_valid_f(s, idx, raw_f) : dh_rgb_valid(s, idx, raw);
			if (!valid || dh_read_range(&s->rview, idx, &d) != 2)
			{
				for (c = 0; c < 3; c++)
					dh_copy_px(dd[c], s->src_data[c], s->pixtype, idx);
				continue;
			}
			u = (d / m->d_scale > 1.0) ? 1.0 : (d / m->d_scale);
			if (s->is_float)
			{
				for (c = 0; c < 3; c++)
					obs[c] = raw_f[c] * s->inv_white_ref;
				min_n = (float)fmin(obs[0], fmin(obs[1], obs[2]));
			}
			else
			{
				for (c = 0; c < 3; c++)
					obs[c] = s->dq_data[c] ? dh_srgb_to_lin_d((double)s->dq_data[c][idx] / 65535.0)
							       : dh_srgb_to_lin_d((double)raw[c] / (double)s->max_int);
				min_n = (float)dh_min3(raw) * s->inv_scale;
			}
			ht = dh_smoothstep((min_n - RT_DEHAZE_HI_KNEE) / (RT_DEHAZE_HI_WHITE - RT_DEHAZE_HI_KNEE));
			f_base = strength * (1.0 - ht);
			for (c = 0; c < 3; c++)
			{
				double vc = -expm1(-m->fit_k[c] * u);

				v[c] = (vc > 0.0) ? vc : 0.0;
				if (v[c] > 0.0)
				{
					double lim = (1.0 - min_t) / v[c];

					if (lim < f_base)
						f_base = lim;
				}
			}
			/* Apply shadow/highlight headroom clamps per channel so a dark-red water or
			 * forest pixel does not freeze green/blue haze removal into an electric cyan cast. */
			for (c = 0; c < 3; c++)
			{
				double ac = m->fit_air[c], fc = f_base;

				if (v[c] > 0.0)
				{
					double lim;

					if (ac > 0.0 &&
					    (lim = (double)RT_DEHAZE_SHADOW_KEEP * obs[c] / (ac * v[c])) < fc)
						fc = lim;
					if (1.0 - ac > 0.0 && (lim = (1.0 - obs[c]) / ((1.0 - ac) * v[c])) < fc)
						fc = lim;
				}
				f_ch[c] = (fc > 0.0) ? fc : 0.0;
			}
			if (f_base <= 0.0 || v[2] <= 1e-9)
			{
				for (c = 0; c < 3; c++)
					dh_copy_px(dd[c], s->src_data[c], s->pixtype, idx);
				continue;
			}
			for (c = 0; c < 3; c++)
			{
				double fv = f_ch[c] * v[c];
				double rec;

				if (s->is_float)
				{
					if (fv <= 0.0 || obs[c] < 0.0 || obs[c] > 1.0)
					{
						dh_copy_px(dd[c], s->src_data[c], s->pixtype, idx);
						continue;
					}
					rec = (1.0 - fv > 1e-9) ? ((obs[c] - m->fit_air[c] * fv) / (1.0 - fv)) : obs[c];
					if (rec < 0.0)
						rec = 0.0;
					dh_write_f(
					    dd[c],
					    s->pixtype,
					    idx,
					    dh_avoid_nd_f(rec * s->white_ref, s->pixtype, s->has_nd[c], s->nd_val[c]));
				}
				else
				{
					rec = (1.0 - fv > 1e-9) ? ((obs[c] - m->fit_air[c] * fv) / (1.0 - fv)) : obs[c];
					rec = (rec < 0.0) ? 0.0 : ((rec > 1.0) ? 1.0 : rec);
					dh_write(
					    dd[c],
					    s->pixtype,
					    idx,
					    dh_quant((float)rec, s->scale, s->max_int, s->has_nd[c], s->nd_val[c]));
				}
			}
		}
	}
	LW_ON_INTERRUPT(rt_raster_destroy_with_bands(dst); return NULL);
	return dst;
}

static bool
dh_init_src(dehaze_src_t *s, rt_raster src, double strength, double min_t, int32_t rad,
	    rt_raster rng, int32_t rng_band, bool *any_nd)
{
	int c;

	memset(s, 0, sizeof(*s));
	*any_nd = false;
	if (!src || !isfinite(strength) || strength < 0.0 || strength > 1.0 ||
	    !isfinite(min_t) || min_t < 1e-6 || min_t > 1.0 || rad < 0)
	{ rterror("rt_raster_dehaze: Invalid parameters"); return false; }
	s->src = src;
	s->nbands = rt_raster_get_num_bands(src);
	if ((s->nbands != 3 && s->nbands != 4) || !src->bands)
	{ rterror("rt_raster_dehaze: Raster must have 3 (RGB) or 4 (RGBA) loaded bands"); return false; }
	for (c = 0; c < 3; c++)
	{
		rt_band b = rt_raster_get_band(src, (uint16_t)c);
		rt_pixtype bpt;

		if (!b || rt_band_is_offline(b))
		{ rterror("rt_raster_dehaze: RGB band %d missing or offline", c + 1); return false; }
		bpt = rt_band_get_pixtype(b);
		if ((bpt != PT_8BUI && bpt != PT_16BUI && !dh_is_float_pt(bpt)) || (c > 0 && bpt != s->pixtype))
		{
			rterror("rt_raster_dehaze: RGB bands must share 8BUI, 16BUI, 32BF, or 64BF pixel type");
			return false;
		}
		s->pixtype = bpt;
		s->raw_has_nd[c] = rt_band_get_hasnodata_flag(b);
		s->raw_nd_val[c] = b->nodataval;
		(void)dh_norm_nd(bpt, s->raw_has_nd[c], s->raw_nd_val[c], &s->has_nd[c], &s->nd_val[c]);
		if (rt_band_get_isnodata_flag(b)) *any_nd = true;
		s->src_data[c] = rt_band_get_data(b);
	}
	if (s->nbands == 4 && !rt_raster_get_band(src, 3))
	{ rterror("rt_raster_dehaze: Missing alpha band 4"); return false; }
	if (rng)
	{
		uint16_t rnb = rt_raster_get_num_bands(rng);
		rt_band rb;

		if (rnb == 0 || rng_band < 0 || rng_band >= (int32_t)rnb || !rng->bands || !dh_grids_match(src, rng))
		{ rterror("rt_raster_dehaze: Invalid or mismatched range_rast/range_band"); return false; }
		rb = rt_raster_get_band(rng, (uint16_t)rng_band);
		if (!rb || rt_band_is_offline(rb))
		{ rterror("rt_raster_dehaze: Range band missing or offline"); return false; }
		if (rt_raster_is_empty(rng)) s->rview.band_is_nd = true;
		else if (!dh_init_range_view(rb, &s->rview))
		{ rterror("rt_raster_dehaze: Could not read range band data"); return false; }
		s->use_range = true;
	}
	s->w = rt_raster_get_width(src);
	s->h = rt_raster_get_height(src);
	s->max_dim = (s->w > s->h) ? s->w : s->h;
	s->is_float = dh_is_float_pt(s->pixtype);
	s->max_int = (s->pixtype == PT_8BUI) ? 255U : 65535U;
	s->white_thresh = (s->pixtype == PT_8BUI) ? 240U : 61680U;
	s->white_ref = 1.0;
	s->inv_white_ref = 1.0;
	s->scale = (float)s->max_int;
	s->inv_scale = 1.0f / s->scale;
	return true;
}

rt_raster
rt_raster_dehaze(rt_raster src, double strength, double min_transmission, int32_t radius,
		 rt_raster range_rast, int32_t range_band)
{
	dehaze_src_t s;
	range_model_t rm;
	dehaze_bufs_t bufs;
	void *dd[3];
	rt_raster dst;
	bool any_nd = false, intr = false;
	float mt = (float)min_transmission, max_drop = 1.0f - mt, air[3];
	size_t n_valid = 0U, i;
	uint32_t y, x;
	int c;

	if (!dh_init_src(&s, src, strength, min_transmission, radius, range_rast, range_band, &any_nd))
		return NULL;
	if (s.w == 0U || s.h == 0U || rt_raster_is_empty(src))
		return dh_clone_checked(src);
	for (c = 0; c < 3; c++)
		if (!s.src_data[c]) { rterror("rt_raster_dehaze: Missing pixel data in RGB band %d", c + 1); return NULL; }
	if (strength == 0.0 || any_nd)
		return dh_clone_checked(src);
	if (!dh_size_mul((size_t)s.w, (size_t)s.h, &s.n))
	{ rterror("rt_raster_dehaze: Raster dimensions exceed allocation limit"); return NULL; }
	if (s.is_float)
	{
		bool has_pos_rgb = false;

		if (!dh_compute_white_ref(&s, &has_pos_rgb, &intr))
			return NULL;
		if (!has_pos_rgb)
			return dh_clone_checked(src);
	}
	memset(&rm, 0, sizeof(rm));
	rm.mode = RANGE_BLIND;
	if (s.use_range)
	{
		bool has_pos = false;

		if (s.rview.band_is_nd) return dh_clone_checked(src);
		if (!dh_fit_range(&s, &rm, &has_pos, &intr)) return NULL;
		if (!has_pos || rm.mode == RANGE_IDENTITY) return dh_clone_checked(src);
		if (rm.mode == RANGE_FIT)
		{
			if (!s.is_float && !dh_dequant_8b_raster(&s))
				return NULL;
			dst = dh_render_fit(&s, &rm, strength, min_transmission);
			dh_free_dq(&s);
			return dst;
		}
	}

	LW_ON_INTERRUPT(return NULL);
	if (!s.is_float && !dh_dequant_8b_raster(&s))
		return NULL;
	if (!dh_alloc_bufs(&bufs, s.n, s.max_dim, radius > 0))
	{
		dh_free_dq(&s);
		return NULL;
	}

	for (y = 0U; y < s.h; y++)
	{
		LW_ON_INTERRUPT(dh_free_dq(&s); dh_free_bufs(&bufs); return NULL);
		for (x = 0U; x < s.w; x++)
		{
			size_t idx = (size_t)y * s.w + x;
			uint32_t raw[3];
			double d = 0.0;
			bool ok;

			if (s.is_float)
			{
				double raw_f[3];

				ok = dh_rgb_valid_f(&s, idx, raw_f) &&
				     (!s.use_range || dh_read_range(&s.rview, idx, &d) == 2);
				bufs.valid[idx] = ok ? 1U : 0U;
				if (!ok)
				{
					for (c = 0; c < 3; c++)
						bufs.lin[c][idx] = 0.0f;
					bufs.dark_src[idx] = RT_DEHAZE_DARK_SENT_INT;
				}
				else
				{
					double min_n = fmin(raw_f[0], fmin(raw_f[1], raw_f[2]));

					for (c = 0; c < 3; c++)
						bufs.lin[c][idx] = (float)(raw_f[c] * s.inv_white_ref);
					bufs.dark_src[idx] = (float)dh_float_to_bucket16(min_n, s.inv_white_ref);
					n_valid++;
				}
			}
			else
			{
				ok = dh_rgb_valid(&s, idx, raw) &&
				     (!s.use_range || dh_read_range(&s.rview, idx, &d) == 2);
				bufs.valid[idx] = ok ? 1U : 0U;
				if (!ok)
				{
					for (c = 0; c < 3; c++)
						bufs.lin[c][idx] = 0.0f;
					bufs.dark_src[idx] = RT_DEHAZE_DARK_SENT_INT;
				}
				else
				{
					for (c = 0; c < 3; c++)
						bufs.lin[c][idx] =
						    s.dq_data[c]
							? (float)dh_srgb_to_lin_d((double)s.dq_data[c][idx] / 65535.0)
							: (float)dh_srgb_to_lin_d((double)raw[c] / 65535.0);
					bufs.dark_src[idx] = (float)dh_min3(raw);
					n_valid++;
				}
			}
		}
	}
	dh_free_dq(&s);
	if (n_valid == 0U || !dh_dark_ch(&bufs, s.w, s.h, (uint32_t)radius) ||
	    !dh_airlight(&bufs, s.n, n_valid, s.max_int, air, &intr))
	{
		dh_free_bufs(&bufs);
		return (n_valid == 0U || !intr) ? dh_clone_checked(src) : NULL;
	}

	if (radius > 0)
	{
		for (i = 0U; i < s.n; i++)
		{
			if ((i & 4095U) == 0U) LW_ON_INTERRUPT(dh_free_bufs(&bufs); return NULL);
			if (bufs.valid[i])
			{
				float g0 = bufs.lin[0][i], g1 = bufs.lin[1][i], g2 = bufs.lin[2][i];

				if (s.is_float)
				{
					g0 = (g0 < 0.0f) ? 0.0f : ((g0 > 1.0f) ? 1.0f : g0);
					g1 = (g1 < 0.0f) ? 0.0f : ((g1 > 1.0f) ? 1.0f : g1);
					g2 = (g2 < 0.0f) ? 0.0f : ((g2 > 1.0f) ? 1.0f : g2);
				}
				bufs.guide[i] = RT_DEHAZE_LUMA_R * g0 + RT_DEHAZE_LUMA_G * g1 + RT_DEHAZE_LUMA_B * g2;
			}
			else
				bufs.guide[i] = 0.0f;
			bufs.tmp_f[i] = bufs.guide[i] * bufs.guide[i];
		}
		if (!dh_box_mean(&bufs, bufs.guide, bufs.mean_i, s.w, s.h, (uint32_t)radius) ||
		    !dh_box_mean(&bufs, bufs.tmp_f, bufs.mean_ii, s.w, s.h, (uint32_t)radius))
		{ dh_free_bufs(&bufs); return NULL; }
	}
	for (c = 0; c < 3; c++)
	{
		float ia = 1.0f / air[c];

		for (i = 0U; i < s.n; i++)
		{
			float dc;

			if ((i & 4095U) == 0U) LW_ON_INTERRUPT(dh_free_bufs(&bufs); return NULL);
			dc = bufs.lin[c][i] * ia;
			if (dc < 0.0f)
				dc = 0.0f;
			else if (dc > 1.0f)
				dc = 1.0f;
			bufs.dark_src[i] = bufs.valid[i] ? dc : RT_DEHAZE_DARK_SENT;
		}
		if (!dh_dark_ch(&bufs, s.w, s.h, (uint32_t)radius)) { dh_free_bufs(&bufs); return NULL; }
		for (i = 0U; i < s.n; i++)
		{
			if ((i & 4095U) == 0U) LW_ON_INTERRUPT(dh_free_bufs(&bufs); return NULL);
			bufs.dark[i] = (!bufs.valid[i] || bufs.dark[i] > 1.0f) ? 1.0f : ((bufs.dark[i] < 0.0f) ? 0.0f : bufs.dark[i]);
		}
		if (!dh_guided_filter(&bufs, bufs.dark, bufs.dc_smooth[c], s.w, s.h, (uint32_t)radius))
		{ dh_free_bufs(&bufs); return NULL; }
	}

	dst = dh_create_out(&s, dd);
	if (!dst) { dh_free_bufs(&bufs); return NULL; }
	for (y = 0U; y < s.h; y++)
	{
		LW_ON_INTERRUPT(rt_raster_destroy_with_bands(dst); dh_free_bufs(&bufs); return NULL);
		for (x = 0U; x < s.w; x++)
		{
			size_t idx = (size_t)y * s.w + x;
			uint32_t raw[3] = {0U, 0U, 0U};
			float ht, drop[3], obs[3], clr[3], rec[3], tp = 1.0f, tc, pk = 0.0f, rpk = 0.0f, g, ro, min_n;

			if (!bufs.valid[idx])
			{
				for (c = 0; c < 3; c++)
					dh_copy_px(dd[c], s.src_data[c], s.pixtype, idx);
				continue;
			}
			for (c = 0; c < 3; c++)
				obs[c] = bufs.lin[c][idx];
			if (s.is_float)
				min_n = fminf(obs[0], fminf(obs[1], obs[2]));
			else
			{
				for (c = 0; c < 3; c++)
					raw[c] = dh_read(s.src_data[c], s.pixtype, idx);
				min_n = (float)dh_min3(raw) * s.inv_scale;
			}

			ht = dh_smoothstep((min_n - RT_DEHAZE_HI_KNEE) / (RT_DEHAZE_HI_WHITE - RT_DEHAZE_HI_KNEE));
			for (c = 0; c < 3; c++)
			{
				float d = (float)strength * bufs.dc_smooth[c][idx] * (1.0f - ht);

				drop[c] = (d < 0.0f) ? 0.0f : ((d > max_drop) ? max_drop : d);
			}
			dh_safeguards(obs, air, drop);
			if (rm.mode == RANGE_HYBRID)
			{
				double dv = 0.0;

				if (dh_read_range(&s.rview, idx, &dv) == 2)
				{
					double u = (dv / rm.d_scale > 1.0) ? 1.0 : (dv / rm.d_scale);
					float lam = 1.0f;

					for (c = 0; c < 3; c++)
					{
						float den = air[c] * drop[c];

						if (den > 0.0f)
						{
							float lim = (float)strength * dh_env_q10(&rm, (uint32_t)c, u) / den;

							if (lim < 0.0f) lim = 0.0f;
							if (lim < lam) lam = lim;
						}
					}
					for (c = 0; c < 3; c++) drop[c] *= lam;
				}
			}
			if (drop[2] <= 1e-7f)
			{
				for (c = 0; c < 3; c++)
					dh_copy_px(dd[c], s.src_data[c], s.pixtype, idx);
				continue;
			}
			for (c = 0; c < 3; c++)
			{
				float t = 1.0f - drop[c];

				tp *= (t < mt) ? mt : ((t > 1.0f) ? 1.0f : t);
			}
			tc = cbrtf(tp);
			tc = (tc < mt) ? mt : ((tc > 1.0f) ? 1.0f : tc);
			for (c = 0; c < 3; c++)
			{
				clr[c] = obs[c] - drop[c] * air[c];
				if (clr[c] < 0.0f) clr[c] = 0.0f;
				rec[c] = clr[c] / tc;
				if (clr[c] > pk) pk = clr[c];
				if (rec[c] > rpk) rpk = rec[c];
			}
			g = rpk / ((pk > 1e-7f) ? pk : 1e-7f);
			ro = dh_highlight_gain(pk, g) / ((g > 1e-7f) ? g : 1e-7f);
			for (c = 0; c < 3; c++)
			{
				if (s.is_float)
				{
					if (obs[c] < 0.0f)
						dh_copy_px(dd[c], s.src_data[c], s.pixtype, idx);
					else
					{
						double val = (double)rec[c] * (double)ro * s.white_ref;

						if (!isfinite(val))
							dh_copy_px(dd[c], s.src_data[c], s.pixtype, idx);
						else
							dh_write_f(
							    dd[c],
							    s.pixtype,
							    idx,
							    dh_avoid_nd_f(val, s.pixtype, s.has_nd[c], s.nd_val[c]));
					}
				}
				else
					dh_write(dd[c],
						 s.pixtype,
						 idx,
						 dh_quant(rec[c] * ro, s.scale, s.max_int, s.has_nd[c], s.nd_val[c]));
			}
		}
	}
	dh_free_bufs(&bufs);
	LW_ON_INTERRUPT(rt_raster_destroy_with_bands(dst); return NULL);
	return dst;
}

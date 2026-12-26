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
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "librtcore.h"
#include "librtcore_internal.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/*
 * Minimum number of mutually valid overlapping samples required to accept a
 * correlation score. Fewer than 4 points leave at most 2 degrees of freedom
 * after mean-centering and normalization, yielding spurious |r| == 1 peaks
 * from collinear or near-constant patches (e.g. 2 points always give |r| = 1).
 */
#define RT_CORRELATE_MIN_OVERLAP 4

/*
 * Below this shift-grid count (e.g. max_shift <= 2 -> 5x5 = 25 shifts), the
 * direct spatial scan beats FFT setup and transform overhead.
 */
#define RT_CORRELATE_FFT_MIN_SHIFTS 25

/*
 * Number of highest-scoring FFT candidates re-evaluated with the exact
 * two-pass anchor-shifted _rt_corr_eval_shift() scorer. This eliminates FFT
 * rounding error and catches near-tied peaks while keeping verification O(1)
 * in the size of the search window.
 */
#define RT_CORRELATE_TOPK 32

/*
 * Minimum normalized FFT variance accepted during Pass 1 candidate ranking.
 * Shifts below this threshold are skipped in Pass 1 and checked directly
 * with exact _rt_corr_eval_shift() in Pass 2 so excluded outliers cannot hide
 * a valid peak; if top-K yields zero valid exact scores, rt_raster_correlate()
 * falls back to the exact spatial scan.
 */
#define RT_CORRELATE_FFT_VAR_EPS 1e-10

struct _rt_corr_buf {
	double *vals;
	uint8_t *valid;
	uint16_t width;
	uint16_t height;
	bool any_missing;
	bool all_nodata;
};

struct _rt_corr_range {
	int64_t sx_min;
	int64_t sx_max;
	int64_t sy_min;
	int64_t sy_max;
};

struct _rt_corr_cand {
	double score;
	int64_t sx;
	int64_t sy;
	int64_t overlap;
};

struct _rt_corr_norm {
	double anchor;
	double max_abs;
	double mean;
	bool half_scale;
	bool is_const;
};

static void
_rt_corr_buf_free(struct _rt_corr_buf *buf)
{
	if (!buf)
		return;
	if (buf->vals)
	{
		rtdealloc(buf->vals);
		buf->vals = NULL;
	}
	if (buf->valid)
	{
		rtdealloc(buf->valid);
		buf->valid = NULL;
	}
}

static bool
_rt_corr_mul_overflow(size_t a, size_t b, size_t *out)
{
	if (a == 0 || b == 0)
	{
		*out = 0;
		return false;
	}
	if (a > SIZE_MAX / b)
		return true;
	*out = a * b;
	return false;
}

static bool
_rt_corr_next_pow2(size_t v, size_t *out)
{
	size_t p = 1;

	if (v <= 1)
	{
		*out = 1;
		return true;
	}
	while (p < v)
	{
		if (p > SIZE_MAX / 2)
			return false;
		p <<= 1;
	}
	*out = p;
	return true;
}

/*
 * Materialize one band into owned double/validity arrays (freed via
 * _rt_corr_buf_free()).
 *
 * Beyond the band's declared NODATA mask, non-finite IEEE-754 values (NaN,
 * +Inf, -Inf) are cleared out of buf->valid because a single non-finite sample
 * would poison the shifted sums and centered covariance for every shift whose
 * overlap window contains it. When every sample is excluded, the buffers are
 * released immediately and buf->all_nodata is set so callers short-circuit.
 */
static bool
_rt_corr_read_band(rt_band band, struct _rt_corr_buf *buf)
{
	bool all_finite = true;
	size_t ncells;
	size_t idx;
	bool any_valid = false;

	buf->vals = NULL;
	buf->valid = NULL;
	buf->width = rt_band_get_width(band);
	buf->height = rt_band_get_height(band);
	buf->any_missing = false;
	buf->all_nodata = true;

	if (buf->width == 0 || buf->height == 0)
		return true;

	if (!rt_band_read_samples(
		band, &buf->vals, &buf->valid, &buf->any_missing, &buf->all_nodata, &all_finite, NULL, NULL))
		return false;

	if (buf->all_nodata || all_finite)
		return true;

	/* Exclude non-finite values even when not flagged as NODATA. */
	ncells = (size_t)buf->width * (size_t)buf->height;
	for (idx = 0; idx < ncells; idx++)
	{
		if ((idx & 4095U) == 0U)
			LW_ON_INTERRUPT(_rt_corr_buf_free(buf); return false);
		if (buf->valid[idx])
		{
			if (!isfinite(buf->vals[idx]))
			{
				buf->valid[idx] = 0;
				buf->any_missing = true;
			}
			else
			{
				any_valid = true;
			}
		}
	}

	if (!any_valid)
	{
		_rt_corr_buf_free(buf);
		buf->all_nodata = true;
	}

	return true;
}

/*
 * Strict winner ordering shared by FFT top-K ranking and exact verification:
 * higher score wins; ties break toward larger overlap_pixels, then smallest
 * squared displacement (closest to zero shift), then earliest (sy, sx) scan
 * coordinate so order is independent of candidate evaluation sequence.
 */
static bool
_rt_corr_better(double score,
		int64_t overlap,
		int64_t sx,
		int64_t sy,
		double ref_score,
		int64_t ref_overlap,
		int64_t ref_sx,
		int64_t ref_sy)
{
	int64_t d2;
	int64_t ref_d2;

	if (score != ref_score)
		return score > ref_score;
	if (overlap != ref_overlap)
		return overlap > ref_overlap;
	d2 = sx * sx + sy * sy;
	ref_d2 = ref_sx * ref_sx + ref_sy * ref_sy;
	if (d2 != ref_d2)
		return d2 < ref_d2;
	if (sy != ref_sy)
		return sy < ref_sy;
	return sx < ref_sx;
}

/*
 * Finalize the Pearson normalized cross-correlation coefficient:
 *
 *   r = S_ab / sqrt(S_aa * S_bb)
 *
 * where S_aa, S_bb, S_ab are the mean-centered sums of squares and cross
 * products computed over the n valid overlapping pixels.
 *
 * Guards:
 *   - n < RT_CORRELATE_MIN_OVERLAP rejects degenerate low-overlap shifts.
 *   - !any_diff_a / !any_diff_b and s_aa <= 0 / s_bb <= 0 catch zero-variance
 *     (constant) patches where the denominator vanishes, even if rounding
 *     produces a tiny non-zero residual in shifted subtraction.
 *   - sqrt(s_aa) * sqrt(s_bb) avoids overflowing s_aa * s_bb at large
 *     magnitudes compared to sqrt(s_aa * s_bb).
 *   - Results are clamped to [-1, 1] to absorb 1-ULP rounding overshoot and
 *     normalized so -0.0 becomes +0.0.
 */
static bool
_rt_corr_finalize_score(int64_t n,
			double sum_a,
			double sum_b,
			bool any_diff_a,
			bool any_diff_b,
			double s_aa,
			double s_bb,
			double s_ab,
			double *score_out)
{
	double denom;
	double score;

	if (n < RT_CORRELATE_MIN_OVERLAP || !any_diff_a || !any_diff_b)
		return false;
	if (!isfinite(sum_a) || !isfinite(sum_b))
		return false;
	if (!isfinite(s_aa) || !isfinite(s_bb) || !isfinite(s_ab))
		return false;
	if (s_aa <= 0.0 || s_bb <= 0.0)
		return false;

	{
		double prod = s_aa * s_bb;
		denom = (isfinite(prod) && prod > 0.0) ? sqrt(prod) : (sqrt(s_aa) * sqrt(s_bb));
	}
	if (!isfinite(denom) || denom <= 0.0)
		return false;

	score = s_ab / denom;
	if (!isfinite(score))
		return false;
	if (score > 1.0)
		score = 1.0;
	else if (score < -1.0)
		score = -1.0;

	*score_out = (score == 0.0) ? 0.0 : score;
	return true;
}

/*
 * Accumulate one anchor-shifted sample into the running max-scaled sum.
 *
 * When finite opposite-sign subtraction (val - anchor) overflows double
 * (e.g. 1e308 - (-1e308)), switch permanently to half-scaled differences
 * (0.5 * val - 0.5 * anchor) and halve max_abs. Because sum is stored
 * normalized by max_abs, halving max_abs preserves the previously accumulated
 * sum ratio without re-scanning earlier samples.
 */
static void
_rt_corr_accum(double val, double anchor, bool *half_scale, double *max_abs, double *sum)
{
	double d = *half_scale ? (0.5 * val - 0.5 * anchor) : (val - anchor);
	double ad;

	if (!isfinite(d))
	{
		*half_scale = true;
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

/*
 * Return a usable reciprocal 1.0 / max_abs only when max_abs is safely away
 * from subnormal/overflow boundaries so multiplying preserves full precision.
 */
static double
_rt_corr_safe_inv(double max_abs)
{ return (max_abs >= 1e-300 && max_abs <= 1e300) ? (1.0 / max_abs) : 0.0; }

static double
_rt_corr_scaled_diff(double val, double anchor, bool half_scale, double max_abs, double inv_max_abs)
{
	double d = half_scale ? (0.5 * val - 0.5 * anchor) : (val - anchor);

	return (inv_max_abs > 0.0) ? (d * inv_max_abs) : (d / max_abs);
}

/*
 * Evaluate masked normalized cross-correlation (NCC) at integer shift (sx, sy),
 * where pixel (x1, y1) in b1 is paired with pixel (x1 + sx, y1 + sy) in b2.
 *
 * Numerical stability (two-pass anchor-shifted algorithm with running scaling):
 *   A single-pass textbook formula (sum(ab) - n*mean_a*mean_b) suffers
 *   catastrophic cancellation when signals have a large DC offset relative to
 *   their local contrast (e.g. elevation around 3000 m with +/-1 m relief, or
 *   16-bit radiance values with small texture). Instead, we anchor on the
 *   first valid pair (a0, b0) and accumulate in two passes:
 *     Pass 1: track running maximum absolute deviation (max_a, max_b) and
 *             rescale sum_a/sum_b whenever a larger deviation arrives so
 *             every accumulated term stays in [-1, 1], preventing overflow
 *             at extreme magnitudes (e.g. 1e200) and underflow (e.g. 1e-200).
 *             If finite opposite-sign subtraction (v - v0) overflows double
 *             (e.g. -1e308 and 1e308), _rt_corr_accum() switches permanently
 *             to half-scaled differences (0.5*v - 0.5*v0) and halves max_abs.
 *     Pass 2: form centered residuals ((v - v0) / max_abs) - mean (using a
 *             precomputed reciprocal when max_abs is in safe normal range),
 *             then accumulate S_aa, S_bb, S_ab in O(1)-bounded range.
 *   This is mathematically invariant to arbitrary additive offsets and
 *   positive scales while keeping S_aa and S_bb strictly non-negative.
 *   Tracking any_diff_a/b separately detects constant patches whose
 *   floating-point residuals would otherwise masquerade as real variance.
 *
 * Interrupts: LW_ON_INTERRUPT is polled every 64 rows so large overlaps
 * respond promptly to query cancellation without paying per-pixel overhead.
 * On cancellation, *interrupted is set so the caller releases buffers cleanly
 * instead of treating cancellation as an invalid shift.
 */
static bool
_rt_corr_eval_shift(const struct _rt_corr_buf *b1,
		    const struct _rt_corr_buf *b2,
		    int64_t sx,
		    int64_t sy,
		    double *score_out,
		    int64_t *overlap_out,
		    bool *interrupted)
{
	int64_t w1 = (int64_t)b1->width;
	int64_t h1 = (int64_t)b1->height;
	int64_t w2 = (int64_t)b2->width;
	int64_t h2 = (int64_t)b2->height;
	int64_t x1_start = (-sx > 0) ? -sx : 0;
	int64_t x1_end = (w2 - sx < w1) ? (w2 - sx) : w1;
	int64_t y1_start = (-sy > 0) ? -sy : 0;
	int64_t y1_end = (h2 - sy < h1) ? (h2 - sy) : h1;
	int64_t y1;
	int64_t x;
	int64_t nx = x1_end - x1_start;
	int64_t n = 0;
	bool has_first = false;
	bool any_diff_a = false;
	bool any_diff_b = false;
	bool half_scale_a = false;
	bool half_scale_b = false;
	double a0 = 0.0;
	double b0 = 0.0;
	double max_a = 0.0;
	double max_b = 0.0;
	double inv_max_a;
	double inv_max_b;
	double sum_a = 0.0;
	double sum_b = 0.0;
	double mean_a;
	double mean_b;
	double s_aa = 0.0;
	double s_bb = 0.0;
	double s_ab = 0.0;

	if (nx <= 0 || y1_start >= y1_end)
	{
		*overlap_out = 0;
		return false;
	}

	if (!b1->any_missing && !b2->any_missing)
	{
		n = nx * (y1_end - y1_start);
		*overlap_out = n;
		if (n < RT_CORRELATE_MIN_OVERLAP)
			return false;

		a0 = b1->vals[(size_t)y1_start * (size_t)w1 + (size_t)x1_start];
		b0 = b2->vals[(size_t)(y1_start + sy) * (size_t)w2 + (size_t)(x1_start + sx)];

		for (y1 = y1_start; y1 < y1_end; y1++)
		{
			const double *row1 = b1->vals + (size_t)y1 * (size_t)w1 + (size_t)x1_start;
			const double *row2 = b2->vals + (size_t)(y1 + sy) * (size_t)w2 + (size_t)(x1_start + sx);

			if (((y1 - y1_start) & 63) == 0)
				LW_ON_INTERRUPT(*interrupted = true; return false);

			for (x = 0; x < nx; x++)
			{
				if (row1[x] != a0)
					any_diff_a = true;
				if (row2[x] != b0)
					any_diff_b = true;
				_rt_corr_accum(row1[x], a0, &half_scale_a, &max_a, &sum_a);
				_rt_corr_accum(row2[x], b0, &half_scale_b, &max_b, &sum_b);
			}
		}

		if (!any_diff_a || !any_diff_b || max_a <= 0.0 || max_b <= 0.0 || !isfinite(max_a) ||
		    !isfinite(max_b) || !isfinite(sum_a) || !isfinite(sum_b))
			return false;

		inv_max_a = _rt_corr_safe_inv(max_a);
		inv_max_b = _rt_corr_safe_inv(max_b);
		mean_a = sum_a / (double)n;
		mean_b = sum_b / (double)n;

		for (y1 = y1_start; y1 < y1_end; y1++)
		{
			const double *row1 = b1->vals + (size_t)y1 * (size_t)w1 + (size_t)x1_start;
			const double *row2 = b2->vals + (size_t)(y1 + sy) * (size_t)w2 + (size_t)(x1_start + sx);

			if (((y1 - y1_start) & 63) == 0)
				LW_ON_INTERRUPT(*interrupted = true; return false);

			for (x = 0; x < nx; x++)
			{
				double da = _rt_corr_scaled_diff(row1[x], a0, half_scale_a, max_a, inv_max_a) - mean_a;
				double db = _rt_corr_scaled_diff(row2[x], b0, half_scale_b, max_b, inv_max_b) - mean_b;

				s_aa += da * da;
				s_bb += db * db;
				s_ab += da * db;
			}
		}

		return _rt_corr_finalize_score(n, sum_a, sum_b, any_diff_a, any_diff_b, s_aa, s_bb, s_ab, score_out);
	}

	/* Masked pass 1: count valid pairs and compute shifted sums. */
	for (y1 = y1_start; y1 < y1_end; y1++)
	{
		size_t off1 = (size_t)y1 * (size_t)w1 + (size_t)x1_start;
		size_t off2 = (size_t)(y1 + sy) * (size_t)w2 + (size_t)(x1_start + sx);
		const double *row1 = b1->vals + off1;
		const uint8_t *vrow1 = b1->valid + off1;
		const double *row2 = b2->vals + off2;
		const uint8_t *vrow2 = b2->valid + off2;

		if (((y1 - y1_start) & 63) == 0)
			LW_ON_INTERRUPT(*interrupted = true; return false);

		for (x = 0; x < nx; x++)
		{
			double a;
			double b;

			if (!vrow1[x] || !vrow2[x])
				continue;

			a = row1[x];
			b = row2[x];
			if (!has_first)
			{
				a0 = a;
				b0 = b;
				has_first = true;
				n++;
				continue;
			}
			if (a != a0)
				any_diff_a = true;
			if (b != b0)
				any_diff_b = true;
			_rt_corr_accum(a, a0, &half_scale_a, &max_a, &sum_a);
			_rt_corr_accum(b, b0, &half_scale_b, &max_b, &sum_b);
			n++;
		}
	}

	*overlap_out = n;
	if (n < RT_CORRELATE_MIN_OVERLAP || !any_diff_a || !any_diff_b || max_a <= 0.0 || max_b <= 0.0 ||
	    !isfinite(max_a) || !isfinite(max_b) || !isfinite(sum_a) || !isfinite(sum_b))
		return false;

	inv_max_a = _rt_corr_safe_inv(max_a);
	inv_max_b = _rt_corr_safe_inv(max_b);
	mean_a = sum_a / (double)n;
	mean_b = sum_b / (double)n;

	/* Masked pass 2: centered variance and covariance. */
	for (y1 = y1_start; y1 < y1_end; y1++)
	{
		size_t off1 = (size_t)y1 * (size_t)w1 + (size_t)x1_start;
		size_t off2 = (size_t)(y1 + sy) * (size_t)w2 + (size_t)(x1_start + sx);
		const double *row1 = b1->vals + off1;
		const uint8_t *vrow1 = b1->valid + off1;
		const double *row2 = b2->vals + off2;
		const uint8_t *vrow2 = b2->valid + off2;

		if (((y1 - y1_start) & 63) == 0)
			LW_ON_INTERRUPT(*interrupted = true; return false);

		for (x = 0; x < nx; x++)
		{
			double da;
			double db;

			if (!vrow1[x] || !vrow2[x])
				continue;

			da = _rt_corr_scaled_diff(row1[x], a0, half_scale_a, max_a, inv_max_a) - mean_a;
			db = _rt_corr_scaled_diff(row2[x], b0, half_scale_b, max_b, inv_max_b) - mean_b;
			s_aa += da * da;
			s_bb += db * db;
			s_ab += da * db;
		}
	}

	return _rt_corr_finalize_score(n, sum_a, sum_b, any_diff_a, any_diff_b, s_aa, s_bb, s_ab, score_out);
}

/*
 * Global anchor-shift normalization executed once before entering FFT paths.
 *
 * Maps every valid pixel into [-1, 1] using the same half-scale overflow guard
 * as _rt_corr_accum(), then computes the global valid mean so the signals fed
 * into the FFT are zero-mean and O(1)-bounded. This removes large DC offsets
 * (e.g. 1e9 + tiny texture) and prevents double overflow/underflow at 1e+/-308
 * or 1e+/-200 before squaring inside Padfield's or prefix-sum variance terms.
 */
static bool
_rt_corr_norm_band(const struct _rt_corr_buf *buf, struct _rt_corr_norm *norm, bool *interrupted)
{
	size_t ncells = (size_t)buf->width * (size_t)buf->height;
	size_t i;
	int64_t count = 0;
	bool has_first = false;
	bool any_diff = false;
	double anchor = 0.0;
	double max_abs = 0.0;
	double sum = 0.0;
	bool half_scale = false;

	norm->anchor = 0.0;
	norm->max_abs = 0.0;
	norm->mean = 0.0;
	norm->half_scale = false;
	norm->is_const = false;

	for (i = 0; i < ncells; i++)
	{
		double v;

		if ((i & 4095U) == 0U)
			LW_ON_INTERRUPT(*interrupted = true; return false);

		if (buf->any_missing && !buf->valid[i])
			continue;

		v = buf->vals[i];
		if (!has_first)
		{
			anchor = v;
			has_first = true;
			count++;
			continue;
		}
		if (v != anchor)
			any_diff = true;
		_rt_corr_accum(v, anchor, &half_scale, &max_abs, &sum);
		count++;
	}

	if (!has_first || !any_diff || max_abs <= 0.0 || !isfinite(max_abs) || !isfinite(sum))
	{
		norm->is_const = true;
		return true;
	}

	norm->anchor = anchor;
	norm->max_abs = max_abs;
	norm->half_scale = half_scale;
	norm->mean = sum / (double)count;
	return isfinite(norm->mean);
}

/*
 * Precompute exact radix-2 twiddle factors cos(-2*pi*k/max_n),
 * sin(-2*pi*k/max_n) for k in [0, max_n/2). Sharing one table across every
 * butterfly stage avoids trigonometric recurrence drift and removes cos()/sin()
 * calls from the inner FFT loops.
 */
static bool
_rt_corr_fft_twiddles(size_t max_n, double **tw_re_out, double **tw_im_out)
{
	size_t half = max_n >> 1;
	size_t bytes;
	double *tw_re;
	double *tw_im;
	double step;
	size_t k;

	*tw_re_out = NULL;
	*tw_im_out = NULL;
	if (half == 0)
		return true;

	if (_rt_corr_mul_overflow(half, sizeof(double), &bytes) || bytes > RT_MAX_ALLOC_SIZE)
		return false;

	tw_re = (double *)rtalloc(bytes);
	tw_im = (double *)rtalloc(bytes);
	if (!tw_re || !tw_im)
	{
		if (tw_re)
			rtdealloc(tw_re);
		if (tw_im)
			rtdealloc(tw_im);
		return false;
	}

	step = -2.0 * M_PI / (double)max_n;
	for (k = 0; k < half; k++)
	{
		double angle = step * (double)k;
		tw_re[k] = cos(angle);
		tw_im[k] = sin(angle);
	}

	*tw_re_out = tw_re;
	*tw_im_out = tw_im;
	return true;
}

/*
 * In-place iterative radix-2 Cooley-Tukey 1D complex FFT of power-of-2 length n.
 *
 * Step 1 (bit-reversal permutation): reorder inputs so each butterfly stage
 * operates on contiguous halves of size len/2.
 *
 * Step 2 (decimation-in-time butterflies): combine pairs (u, v) = (x[i+j],
 * w * x[i+j+half]) into (u + v, u - v). The forward transform uses W_N^k =
 * exp(-2*pi*i*k/N); the inverse transform conjugates the twiddle imaginary
 * part (exp(+2*pi*i*k/N)) and multiplies by exact power-of-2 reciprocal 1/n.
 *
 * Step 3 (twiddle lookup): stride = tw_max_n / len indexes the precomputed
 * table of length tw_max_n/2 exactly with zero angle accumulation drift.
 */
static void
_rt_corr_fft1d(double *re, double *im, size_t n, const double *tw_re, const double *tw_im, size_t tw_max_n, int inverse)
{
	size_t i;
	size_t j = 0;
	size_t len;
	double sign = inverse ? -1.0 : 1.0;

	if (n < 2 || !tw_re || !tw_im)
		return;

	/* Bit-reversal permutation. */
	for (i = 1; i < n; i++)
	{
		size_t bit = n >> 1;

		while (j & bit)
		{
			j ^= bit;
			bit >>= 1;
		}
		j ^= bit;

		if (i < j)
		{
			double tr = re[i];
			double ti = im[i];

			re[i] = re[j];
			im[i] = im[j];
			re[j] = tr;
			im[j] = ti;
		}
	}

	/* Iterative butterfly stages of size 2, 4, 8, ..., n. */
	for (len = 2; len <= n; len <<= 1)
	{
		size_t half = len >> 1;
		size_t stride = tw_max_n / len;

		for (i = 0; i < n; i += len)
		{
			size_t tw_idx = 0;
			size_t k;

			for (k = 0; k < half; k++)
			{
				size_t p = i + k;
				size_t q = p + half;
				double wr = tw_re[tw_idx];
				double wi = sign * tw_im[tw_idx];
				double vr = re[q] * wr - im[q] * wi;
				double vi = re[q] * wi + im[q] * wr;
				double ur = re[p];
				double ui = im[p];

				re[p] = ur + vr;
				im[p] = ui + vi;
				re[q] = ur - vr;
				im[q] = ui - vi;
				tw_idx += stride;
			}
		}
	}

	if (inverse)
	{
		double inv_n = 1.0 / (double)n;

		for (i = 0; i < n; i++)
		{
			re[i] *= inv_n;
			im[i] *= inv_n;
		}
	}
}

/*
 * Separable 2D complex FFT on row-major split arrays (re, im) of size nx * ny.
 *
 * Rows are transformed in place. Columns are copied into contiguous scratch
 * vectors (tmp_re, tmp_im) so power-of-2 column strides do not suffer L1/L2
 * set-associativity conflict misses. LW_ON_INTERRUPT is polled every 32 rows
 * and columns so large transforms cancel promptly.
 */
static bool
_rt_corr_fft2d(double *re,
	       double *im,
	       size_t nx,
	       size_t ny,
	       const double *tw_re,
	       const double *tw_im,
	       size_t tw_max_n,
	       double *tmp_re,
	       double *tmp_im,
	       int inverse,
	       bool *interrupted)
{
	size_t x;
	size_t y;

	for (y = 0; y < ny; y++)
	{
		size_t off = y * nx;

		if ((y & 31U) == 0U)
			LW_ON_INTERRUPT(*interrupted = true; return false);

		_rt_corr_fft1d(re + off, im + off, nx, tw_re, tw_im, tw_max_n, inverse);
	}

	if (ny <= 1)
		return true;

	for (x = 0; x < nx; x++)
	{
		if ((x & 31U) == 0U)
			LW_ON_INTERRUPT(*interrupted = true; return false);

		for (y = 0; y < ny; y++)
		{
			size_t idx = y * nx + x;
			tmp_re[y] = re[idx];
			tmp_im[y] = im[idx];
		}

		_rt_corr_fft1d(tmp_re, tmp_im, ny, tw_re, tw_im, tw_max_n, inverse);

		for (y = 0; y < ny; y++)
		{
			size_t idx = y * nx + x;
			re[idx] = tmp_re[y];
			im[idx] = tmp_im[y];
		}
	}

	return true;
}

/*
 * Unpack the DFTs A(u,v) and B(u,v) of two real signals packed as z = a + i*b
 * at bin (idx) and its conjugate-symmetric partner (idx2).
 */
static void
_rt_corr_unpack_pair(const double *zr,
		     const double *zi,
		     size_t idx,
		     size_t idx2,
		     double *ar,
		     double *ai,
		     double *br,
		     double *bi)
{
	double r1 = zr[idx];
	double i1 = zi[idx];
	double r2 = zr[idx2];
	double i2 = zi[idx2];

	*ar = 0.5 * (r1 + r2);
	*ai = 0.5 * (i1 - i2);
	*br = 0.5 * (i1 + i2);
	*bi = 0.5 * (r2 - r1);
}

/*
 * Insert an FFT candidate into the descending sorted top-K list without
 * snapping near-unity scores (near-perfect shifts are verified directly via
 * _rt_corr_consider_exact() so they cannot evict a true exact 1.0 match).
 */
static void
_rt_corr_cand_push(struct _rt_corr_cand *cands, size_t *ncands, double score, int64_t overlap, int64_t sx, int64_t sy)
{
	size_t pos;
	size_t count = *ncands;
	double rank_score = score;

	if (!isfinite(rank_score))
		return;
	if (rank_score > 1.0)
		rank_score = 1.0;
	else if (rank_score < -1.0)
		rank_score = -1.0;

	if (count == RT_CORRELATE_TOPK)
	{
		const struct _rt_corr_cand *last = &cands[RT_CORRELATE_TOPK - 1];

		if (!_rt_corr_better(rank_score, overlap, sx, sy, last->score, last->overlap, last->sx, last->sy))
			return;
		pos = RT_CORRELATE_TOPK - 1;
	}
	else
	{
		pos = count;
		count++;
		*ncands = count;
	}

	while (pos > 0)
	{
		const struct _rt_corr_cand *prev = &cands[pos - 1];

		if (!_rt_corr_better(rank_score, overlap, sx, sy, prev->score, prev->overlap, prev->sx, prev->sy))
			break;
		cands[pos] = *prev;
		pos--;
	}

	cands[pos].score = rank_score;
	cands[pos].overlap = overlap;
	cands[pos].sx = sx;
	cands[pos].sy = sy;
}

/*
 * Build 2D prefix sums (P, P2) of normalized values f and f^2 for an unmasked
 * band. Size is (w + 1) * (h + 1) with zero top row and left column so any
 * overlap rectangle sum is retrieved in O(1) with four lookups.
 */
static bool
_rt_corr_build_prefix(const struct _rt_corr_buf *buf,
		      const struct _rt_corr_norm *norm,
		      double *p1,
		      double *p2,
		      bool *interrupted)
{
	size_t w = (size_t)buf->width;
	size_t h = (size_t)buf->height;
	size_t stride = w + 1;
	double inv_max = _rt_corr_safe_inv(norm->max_abs);
	size_t y;
	size_t x;

	memset(p1, 0, stride * sizeof(double));
	memset(p2, 0, stride * sizeof(double));

	for (y = 0; y < h; y++)
	{
		const double *vals = buf->vals + y * w;
		double *r1 = p1 + (y + 1) * stride;
		double *pr1 = p1 + y * stride;
		double *r2 = p2 + (y + 1) * stride;
		double *pr2 = p2 + y * stride;
		double row_s1 = 0.0;
		double row_s2 = 0.0;

		if ((y & 63U) == 0U)
			LW_ON_INTERRUPT(*interrupted = true; return false);

		r1[0] = 0.0;
		r2[0] = 0.0;
		for (x = 0; x < w; x++)
		{
			double f =
			    _rt_corr_scaled_diff(vals[x], norm->anchor, norm->half_scale, norm->max_abs, inv_max) -
			    norm->mean;

			row_s1 += f;
			row_s2 += f * f;
			r1[x + 1] = pr1[x + 1] + row_s1;
			r2[x + 1] = pr2[x + 1] + row_s2;
		}
	}

	return true;
}

static double
_rt_corr_rect_sum(const double *p, size_t stride, int64_t x0, int64_t y0, int64_t x1, int64_t y1)
{
	return p[(size_t)y1 * stride + (size_t)x1] - p[(size_t)y0 * stride + (size_t)x1] -
	       p[(size_t)y1 * stride + (size_t)x0] + p[(size_t)y0 * stride + (size_t)x0];
}

/*
 * Choose the minimal power-of-2 transform dimensions (nx, ny) that avoid
 * circular wrap-around aliasing for every shift in [sx_min, sx_max] x
 * [sy_min, sy_max].
 *
 * Since pixel differences x2 - x1 span [-(w1 - 1), w2 - 1], requiring
 *   nx >= max(sx_max + w1, w2 - sx_min)
 * guarantees no shift sx in [sx_min, sx_max] collides modulo nx with any
 * out-of-range difference (and is always <= w1 + w2 - 1).
 */
static bool
_rt_corr_fft_dims(const struct _rt_corr_buf *b1,
		  const struct _rt_corr_buf *b2,
		  const struct _rt_corr_range *rng,
		  size_t *nx_out,
		  size_t *ny_out)
{
	int64_t req_x1 = rng->sx_max + (int64_t)b1->width;
	int64_t req_x2 = (int64_t)b2->width - rng->sx_min;
	int64_t req_x = (req_x1 > req_x2) ? req_x1 : req_x2;
	int64_t req_y1 = rng->sy_max + (int64_t)b1->height;
	int64_t req_y2 = (int64_t)b2->height - rng->sy_min;
	int64_t req_y = (req_y1 > req_y2) ? req_y1 : req_y2;

	if (req_x < 1 || req_y < 1)
		return false;
	if (!_rt_corr_next_pow2((size_t)req_x, nx_out) || !_rt_corr_next_pow2((size_t)req_y, ny_out))
		return false;
	return true;
}

/*
 * Compute a safe byte allocation size for n double elements, failing if the
 * product overflows or exceeds RT_MAX_ALLOC_SIZE.
 */
static bool
_rt_corr_check_bytes(size_t count, size_t elem_size, size_t *bytes_out)
{
	size_t bytes;

	if (_rt_corr_mul_overflow(count, elem_size, &bytes) || bytes > RT_MAX_ALLOC_SIZE)
		return false;
	*bytes_out = bytes;
	return true;
}

static bool
_rt_corr_add_budget(size_t *total, size_t add)
{
	if (add > RT_MAX_ALLOC_SIZE || *total > RT_MAX_ALLOC_SIZE - add)
		return false;
	*total += add;
	return true;
}

/*
 * Free a NULL-safe list of double buffers.
 */
static void
_rt_corr_free_ptrs(double **ptrs, size_t count)
{
	size_t i;

	for (i = 0; i < count; i++)
	{
		if (ptrs[i])
		{
			rtdealloc(ptrs[i]);
			ptrs[i] = NULL;
		}
	}
}

/*
 * Directly verify a single shift with exact two-pass _rt_corr_eval_shift() and
 * update the running exact winner. Used for variance-uncertain shifts (so an
 * excluded outlier cannot hide a valid peak behind global normalization) and
 * for near-unity FFT scores (so >K higher-overlap near-1.0 shifts cannot
 * evict a unique exact 1.0 peak).
 */
static bool
_rt_corr_consider_exact(const struct _rt_corr_buf *b1,
			const struct _rt_corr_buf *b2,
			int64_t sx,
			int64_t sy,
			int64_t n_est,
			bool *has_best,
			double *best_score,
			int64_t *best_sx,
			int64_t *best_sy,
			int64_t *best_overlap,
			bool *interrupted)
{
	double score = 0.0;
	int64_t overlap = 0;

	if (*has_best && *best_score == 1.0 &&
	    !_rt_corr_better(1.0, n_est, sx, sy, *best_score, *best_overlap, *best_sx, *best_sy))
		return true;

	if (_rt_corr_eval_shift(b1, b2, sx, sy, &score, &overlap, interrupted))
	{
		if (!*has_best ||
		    _rt_corr_better(score, overlap, sx, sy, *best_score, *best_overlap, *best_sx, *best_sy))
		{
			*has_best = true;
			*best_score = score;
			*best_sx = sx;
			*best_sy = sy;
			*best_overlap = overlap;
		}
	}

	return !*interrupted;
}

/*
 * Estimate the worst-case binary64 FFT scoring error from the ratio of global
 * normalized signal energy to local overlap variance. When an excluded outlier
 * inflates global energy so the local overlap loses precision (even if it
 * stays above var_eps), this condition-number bound trips and routes the shift
 * directly through exact _rt_corr_eval_shift().
 */
static double
_rt_corr_fft_err_bound(double e1_total, double e2_total, double var1, double var2, double eps_fft)
{
	double r1 = e1_total / var1;
	double r2 = e2_total / var2;
	double scale = (r1 > r2) ? r1 : r2;

	if (!isfinite(scale) || scale < 1.0)
		return INFINITY;
	return eps_fft * scale;
}

/*
 * Compute a conservative per-unit FFT rounding bound from the already
 * overflow-checked transform size nfft and (for the unmasked prefix-sum path)
 * the maximum band pixel count prefix_n_max.
 *
 * The 64 * log2(nfft) term bounds radix-2 Cooley-Tukey butterfly error; the
 * 4 * prefix_n_max term bounds 2D prefix-sum accumulation error. Note that
 * identical periodic ties separated by < 2^-50 relative to a global outlier
 * can fall inside FFT's rounding band; the two-phase branch-and-bound pass
 * handles them whenever fft_err spans best_exact_score.
 */
static double
_rt_corr_fft_eps(size_t nfft, double prefix_n_max)
{
	size_t n = nfft;
	double log2_n = 1.0;

	while (n > 1)
	{
		n >>= 1;
		log2_n += 1.0;
	}
	return DBL_EPSILON * (64.0 * log2_n + 4.0 * prefix_n_max);
}

static bool
_rt_corr_in_cands(const struct _rt_corr_cand *cands, size_t ncands, int64_t sx, int64_t sy)
{
	size_t k;

	for (k = 0; k < ncands; k++)
	{
		if (cands[k].sx == sx && cands[k].sy == sy)
			return true;
	}
	return false;
}

static bool
_rt_corr_verify_cands(const struct _rt_corr_buf *b1,
		      const struct _rt_corr_buf *b2,
		      const struct _rt_corr_cand *cands,
		      size_t ncands,
		      bool *has_best,
		      double *best_score,
		      int64_t *best_sx,
		      int64_t *best_sy,
		      int64_t *best_overlap,
		      bool *interrupted)
{
	size_t k;

	for (k = 0; k < ncands; k++)
	{
		LW_ON_INTERRUPT(*interrupted = true; return false);

		if (!_rt_corr_consider_exact(b1,
					     b2,
					     cands[k].sx,
					     cands[k].sy,
					     cands[k].overlap,
					     has_best,
					     best_score,
					     best_sx,
					     best_sy,
					     best_overlap,
					     interrupted))
			return false;
	}
	return true;
}

/*
 * Return true when an FFT shift's upper bound (fft_score + fft_err) can beat
 * or tie-break-win against the currently held exact winner.
 */
static bool
_rt_corr_bnb_may_beat(double fft_score,
		      double fft_err,
		      int64_t n,
		      int64_t sx,
		      int64_t sy,
		      double best_score,
		      int64_t best_overlap,
		      int64_t best_sx,
		      int64_t best_sy)
{
	double score_hi = fft_score + fft_err;

	if (!isfinite(score_hi))
		return true;
	if (score_hi > 1.0)
		score_hi = 1.0;
	if (score_hi > best_score)
		return true;
	if (score_hi == best_score)
		return _rt_corr_better(best_score, n, sx, sy, best_score, best_overlap, best_sx, best_sy);
	return false;
}

/*
 * Unmasked FFT search: 2D prefix sums supply N, S1, S2, S11, S22 in O(1) per
 * shift, while ONE real-pair packed 2D FFT (1 forward + 1 inverse = 2 FFTs
 * total) yields S12 = (f1 xcorr f2) for every shift simultaneously.
 *
 * Returns true if FFT completed (even if zero candidates survived, in which
 * case *ncands_out == 0 and caller checks *has_best_out), or false if
 * interrupted or memory budget exceeded (check *interrupted to distinguish
 * cancellation from spatial fallback).
 */
static bool
_rt_corr_fft_search_unmasked(const struct _rt_corr_buf *b1,
			     const struct _rt_corr_buf *b2,
			     const struct _rt_corr_norm *n1,
			     const struct _rt_corr_norm *n2,
			     const struct _rt_corr_range *rng,
			     size_t nx,
			     size_t ny,
			     struct _rt_corr_cand *cands,
			     size_t *ncands_out,
			     bool *has_best_out,
			     double *best_score_out,
			     int64_t *best_sx_out,
			     int64_t *best_sy_out,
			     int64_t *best_overlap_out,
			     int64_t *max_overlap_out,
			     bool *interrupted)
{
	size_t nfft;
	size_t max_n = (nx > ny) ? nx : ny;
	size_t s1 = (size_t)b1->width + 1;
	size_t s2 = (size_t)b2->width + 1;
	size_t c_p1;
	size_t c_p2;
	size_t b_fft;
	size_t b_p1;
	size_t b_p2;
	size_t b_tmp;
	size_t b_tw;
	size_t budget = 0;
	double *zr = NULL;
	double *zi = NULL;
	double *p1 = NULL;
	double *p11 = NULL;
	double *p2 = NULL;
	double *p22 = NULL;
	double *tmp_re = NULL;
	double *tmp_im = NULL;
	double *tw_re = NULL;
	double *tw_im = NULL;
	double *ptrs[10];
	double inv_max1 = _rt_corr_safe_inv(n1->max_abs);
	double inv_max2 = _rt_corr_safe_inv(n2->max_abs);
	double e1_total;
	double e2_total;
	double var_eps1;
	double var_eps2;
	double eps_fft;
	double prefix_n_max = fmax((double)b1->width * (double)b1->height, (double)b2->width * (double)b2->height);
	int64_t w1 = (int64_t)b1->width;
	int64_t h1 = (int64_t)b1->height;
	int64_t w2 = (int64_t)b2->width;
	int64_t h2 = (int64_t)b2->height;
	int64_t max_overlap = 0;
	size_t ncands = 0;
	size_t x;
	size_t y;
	int64_t sx;
	int64_t sy;

	*ncands_out = 0;
	*max_overlap_out = 0;

	if (_rt_corr_mul_overflow(nx, ny, &nfft) || !_rt_corr_check_bytes(nfft, sizeof(double), &b_fft))
		return false;
	eps_fft = _rt_corr_fft_eps(nfft, prefix_n_max);
	if (_rt_corr_mul_overflow(s1, (size_t)b1->height + 1, &c_p1) ||
	    !_rt_corr_check_bytes(c_p1, sizeof(double), &b_p1))
		return false;
	if (_rt_corr_mul_overflow(s2, (size_t)b2->height + 1, &c_p2) ||
	    !_rt_corr_check_bytes(c_p2, sizeof(double), &b_p2))
		return false;
	if (!_rt_corr_check_bytes(ny, sizeof(double), &b_tmp) ||
	    !_rt_corr_check_bytes(max_n >> 1, sizeof(double), &b_tw))
		return false;

	if (!_rt_corr_add_budget(&budget, b_fft) || !_rt_corr_add_budget(&budget, b_fft) ||
	    !_rt_corr_add_budget(&budget, b_p1) || !_rt_corr_add_budget(&budget, b_p1) ||
	    !_rt_corr_add_budget(&budget, b_p2) || !_rt_corr_add_budget(&budget, b_p2) ||
	    !_rt_corr_add_budget(&budget, b_tmp) || !_rt_corr_add_budget(&budget, b_tmp) ||
	    !_rt_corr_add_budget(&budget, b_tw) || !_rt_corr_add_budget(&budget, b_tw))
		return false;

	zr = (double *)rtalloc(b_fft);
	zi = (double *)rtalloc(b_fft);
	p1 = (double *)rtalloc(b_p1);
	p11 = (double *)rtalloc(b_p1);
	p2 = (double *)rtalloc(b_p2);
	p22 = (double *)rtalloc(b_p2);
	tmp_re = (double *)rtalloc(b_tmp);
	tmp_im = (double *)rtalloc(b_tmp);
	ptrs[0] = zr;
	ptrs[1] = zi;
	ptrs[2] = p1;
	ptrs[3] = p11;
	ptrs[4] = p2;
	ptrs[5] = p22;
	ptrs[6] = tmp_re;
	ptrs[7] = tmp_im;
	ptrs[8] = NULL;
	ptrs[9] = NULL;

	if (!zr || !zi || !p1 || !p11 || !p2 || !p22 || !tmp_re || !tmp_im ||
	    !_rt_corr_fft_twiddles(max_n, &tw_re, &tw_im))
	{
		ptrs[8] = tw_re;
		ptrs[9] = tw_im;
		_rt_corr_free_ptrs(ptrs, 10);
		return false;
	}
	ptrs[8] = tw_re;
	ptrs[9] = tw_im;

	if (!_rt_corr_build_prefix(b1, n1, p1, p11, interrupted) ||
	    !_rt_corr_build_prefix(b2, n2, p2, p22, interrupted))
	{
		_rt_corr_free_ptrs(ptrs, 10);
		return false;
	}

	/* Guard against global prefix-sum cancellation error. */
	e1_total = p11[(size_t)b1->height * s1 + (size_t)b1->width];
	e2_total = p22[(size_t)b2->height * s2 + (size_t)b2->width];
	var_eps1 = RT_CORRELATE_FFT_VAR_EPS * fmax(1.0, e1_total);
	var_eps2 = RT_CORRELATE_FFT_VAR_EPS * fmax(1.0, e2_total);

	/* Pack normalized zero-mean f1 into Re(z) and f2 into Im(z). */
	memset(zr, 0, b_fft);
	memset(zi, 0, b_fft);
	for (y = 0; y < (size_t)b1->height; y++)
	{
		const double *vals = b1->vals + y * (size_t)b1->width;
		double *row = zr + y * nx;

		if ((y & 63U) == 0U)
			LW_ON_INTERRUPT(*interrupted = true; _rt_corr_free_ptrs(ptrs, 10); return false);

		for (x = 0; x < (size_t)b1->width; x++)
			row[x] =
			    _rt_corr_scaled_diff(vals[x], n1->anchor, n1->half_scale, n1->max_abs, inv_max1) - n1->mean;
	}
	for (y = 0; y < (size_t)b2->height; y++)
	{
		const double *vals = b2->vals + y * (size_t)b2->width;
		double *row = zi + y * nx;

		if ((y & 63U) == 0U)
			LW_ON_INTERRUPT(*interrupted = true; _rt_corr_free_ptrs(ptrs, 10); return false);

		for (x = 0; x < (size_t)b2->width; x++)
			row[x] =
			    _rt_corr_scaled_diff(vals[x], n2->anchor, n2->half_scale, n2->max_abs, inv_max2) - n2->mean;
	}

	/* Forward FFT yields both F1 and F2 via conjugate symmetry. */
	if (!_rt_corr_fft2d(zr, zi, nx, ny, tw_re, tw_im, max_n, tmp_re, tmp_im, 0, interrupted))
	{
		_rt_corr_free_ptrs(ptrs, 10);
		return false;
	}

	/*
	 * In-place conj(F1) * F2 by conjugate pairs (u, v) <-> (u2, v2).
	 * Because f1 and f2 are real, f1 xcorr f2 is real, so replacing both
	 * paired bins simultaneously avoids allocating a second complex buffer.
	 */
	for (y = 0; y < ny; y++)
	{
		size_t y2 = (y == 0) ? 0 : (ny - y);

		if ((y & 31U) == 0U)
			LW_ON_INTERRUPT(*interrupted = true; _rt_corr_free_ptrs(ptrs, 10); return false);

		if (y2 < y)
			continue;

		for (x = 0; x < nx; x++)
		{
			size_t x2 = (x == 0) ? 0 : (nx - x);
			size_t idx = y * nx + x;
			size_t idx2 = y2 * nx + x2;
			double f1r, f1i, f2r, f2i;
			double cr, ci;

			if (y2 == y && x2 < x)
				continue;

			_rt_corr_unpack_pair(zr, zi, idx, idx2, &f1r, &f1i, &f2r, &f2i);
			cr = f1r * f2r + f1i * f2i;
			ci = f1r * f2i - f1i * f2r;

			zr[idx] = cr;
			zi[idx] = ci;
			if (idx2 != idx)
			{
				zr[idx2] = cr;
				zi[idx2] = -ci;
			}
		}
	}

	/* Inverse FFT yields S12(sx, sy) in zr[(sy mod ny) * nx + (sx mod nx)]. */
	if (!_rt_corr_fft2d(zr, zi, nx, ny, tw_re, tw_im, max_n, tmp_re, tmp_im, 1, interrupted))
	{
		_rt_corr_free_ptrs(ptrs, 10);
		return false;
	}

	/*
	 * Two-phase branch-and-bound over [sx_min, sx_max] x [sy_min, sy_max]:
	 *   Pass 1 collects the top-K FFT candidates without exact evaluation.
	 *   Verify those K candidates to establish a tight best_exact_score.
	 *   Pass 2 evaluates exact _rt_corr_eval_shift() only for shifts that
	 *   are variance-uncertain, non-finite, or whose error-bounded upper
	 *   score (fft_score + fft_err) can beat or tie-break-win against it.
	 */
	for (sy = rng->sy_min; sy <= rng->sy_max; sy++)
	{
		int64_t y1_start = (-sy > 0) ? -sy : 0;
		int64_t y1_end = (h2 - sy < h1) ? (h2 - sy) : h1;
		int64_t ny_ov = y1_end - y1_start;
		size_t iy = (sy >= 0) ? (size_t)sy : ((size_t)ny + (size_t)sy);

		if ((sy & 31) == 0)
			LW_ON_INTERRUPT(*interrupted = true; _rt_corr_free_ptrs(ptrs, 10); return false);

		if (ny_ov <= 0)
			continue;

		for (sx = rng->sx_min; sx <= rng->sx_max; sx++)
		{
			int64_t x1_start = (-sx > 0) ? -sx : 0;
			int64_t x1_end = (w2 - sx < w1) ? (w2 - sx) : w1;
			int64_t nx_ov = x1_end - x1_start;
			int64_t n;
			size_t ix;
			double s_1;
			double s_2;
			double s_11;
			double s_22;
			double s_12;
			double var1;
			double var2;
			double cov12;
			double inv_n;
			double denom;
			double fft_score;

			if (nx_ov <= 0)
				continue;

			n = nx_ov * ny_ov;
			if (n > max_overlap)
				max_overlap = n;
			if (n < RT_CORRELATE_MIN_OVERLAP)
				continue;

			s_1 = _rt_corr_rect_sum(p1, s1, x1_start, y1_start, x1_end, y1_end);
			s_11 = _rt_corr_rect_sum(p11, s1, x1_start, y1_start, x1_end, y1_end);
			s_2 = _rt_corr_rect_sum(p2, s2, x1_start + sx, y1_start + sy, x1_end + sx, y1_end + sy);
			s_22 = _rt_corr_rect_sum(p22, s2, x1_start + sx, y1_start + sy, x1_end + sx, y1_end + sy);
			inv_n = 1.0 / (double)n;
			var1 = s_11 - s_1 * s_1 * inv_n;
			var2 = s_22 - s_2 * s_2 * inv_n;
			if (!isfinite(var1) || !isfinite(var2) || var1 <= var_eps1 || var2 <= var_eps2)
				continue;

			ix = (sx >= 0) ? (size_t)sx : ((size_t)nx + (size_t)sx);
			s_12 = zr[iy * nx + ix];
			cov12 = s_12 - s_1 * s_2 * inv_n;
			denom = sqrt(var1) * sqrt(var2);
			if (!isfinite(cov12) || !isfinite(denom) || denom <= 0.0)
				continue;
			fft_score = cov12 / denom;
			if (!isfinite(fft_score))
				continue;

			_rt_corr_cand_push(cands, &ncands, fft_score, n, sx, sy);
		}
	}

	if (!_rt_corr_verify_cands(b1,
				   b2,
				   cands,
				   ncands,
				   has_best_out,
				   best_score_out,
				   best_sx_out,
				   best_sy_out,
				   best_overlap_out,
				   interrupted))
	{
		_rt_corr_free_ptrs(ptrs, 10);
		return false;
	}

	/* If top-K yielded zero valid exact scores, fall back to spatial scan. */
	if (!*has_best_out)
	{
		_rt_corr_free_ptrs(ptrs, 10);
		*ncands_out = 0;
		*max_overlap_out = max_overlap;
		return true;
	}

	/* Pass 2: branch-and-bound exact check for uncertain or potentially better shifts. */
	for (sy = rng->sy_min; sy <= rng->sy_max; sy++)
	{
		int64_t y1_start = (-sy > 0) ? -sy : 0;
		int64_t y1_end = (h2 - sy < h1) ? (h2 - sy) : h1;
		int64_t ny_ov = y1_end - y1_start;
		size_t iy = (sy >= 0) ? (size_t)sy : ((size_t)ny + (size_t)sy);

		if ((sy & 31) == 0)
			LW_ON_INTERRUPT(*interrupted = true; _rt_corr_free_ptrs(ptrs, 10); return false);

		if (ny_ov <= 0)
			continue;

		for (sx = rng->sx_min; sx <= rng->sx_max; sx++)
		{
			int64_t x1_start = (-sx > 0) ? -sx : 0;
			int64_t x1_end = (w2 - sx < w1) ? (w2 - sx) : w1;
			int64_t nx_ov = x1_end - x1_start;
			int64_t n;
			size_t ix;
			double s_1;
			double s_2;
			double s_11;
			double s_22;
			double s_12;
			double var1;
			double var2;
			double cov12;
			double inv_n;
			double denom;
			double fft_score;
			double fft_err;
			bool need_exact;

			if (nx_ov <= 0)
				continue;

			n = nx_ov * ny_ov;
			if (n < RT_CORRELATE_MIN_OVERLAP || _rt_corr_in_cands(cands, ncands, sx, sy))
				continue;

			s_1 = _rt_corr_rect_sum(p1, s1, x1_start, y1_start, x1_end, y1_end);
			s_11 = _rt_corr_rect_sum(p11, s1, x1_start, y1_start, x1_end, y1_end);
			s_2 = _rt_corr_rect_sum(p2, s2, x1_start + sx, y1_start + sy, x1_end + sx, y1_end + sy);
			s_22 = _rt_corr_rect_sum(p22, s2, x1_start + sx, y1_start + sy, x1_end + sx, y1_end + sy);
			inv_n = 1.0 / (double)n;
			var1 = s_11 - s_1 * s_1 * inv_n;
			var2 = s_22 - s_2 * s_2 * inv_n;

			if (!isfinite(var1) || !isfinite(var2) || var1 <= var_eps1 || var2 <= var_eps2)
			{
				need_exact = true;
			}
			else
			{
				ix = (sx >= 0) ? (size_t)sx : ((size_t)nx + (size_t)sx);
				s_12 = zr[iy * nx + ix];
				cov12 = s_12 - s_1 * s_2 * inv_n;
				denom = sqrt(var1) * sqrt(var2);
				fft_score = (isfinite(cov12) && isfinite(denom) && denom > 0.0) ? (cov12 / denom) : NAN;
				fft_err = _rt_corr_fft_err_bound(e1_total, e2_total, var1, var2, eps_fft);
				need_exact = !isfinite(fft_score) || !isfinite(fft_err) ||
					     _rt_corr_bnb_may_beat(fft_score,
								   fft_err,
								   n,
								   sx,
								   sy,
								   *best_score_out,
								   *best_overlap_out,
								   *best_sx_out,
								   *best_sy_out);
			}

			if (need_exact && !_rt_corr_consider_exact(b1,
								   b2,
								   sx,
								   sy,
								   n,
								   has_best_out,
								   best_score_out,
								   best_sx_out,
								   best_sy_out,
								   best_overlap_out,
								   interrupted))
			{
				_rt_corr_free_ptrs(ptrs, 10);
				return false;
			}
		}
	}

	_rt_corr_free_ptrs(ptrs, 10);
	*ncands_out = ncands;
	*max_overlap_out = max_overlap;
	return true;
}

/*
 * Extract a shift-window slice from an inverse-FFT output plane into a compact
 * contiguous array indexed by (sy - sy_min) * n_sx + (sx - sx_min).
 */
static void
_rt_corr_extract_shifts(const double *plane,
			size_t nx,
			size_t ny,
			const struct _rt_corr_range *rng,
			size_t n_sx,
			double *dst)
{
	int64_t sy;
	int64_t sx;
	size_t row_idx = 0;

	for (sy = rng->sy_min; sy <= rng->sy_max; sy++, row_idx++)
	{
		size_t iy = (sy >= 0) ? (size_t)sy : ((size_t)ny + (size_t)sy);
		const double *src_row = plane + iy * nx;
		double *dst_row = dst + row_idx * n_sx;
		size_t col_idx = 0;

		for (sx = rng->sx_min; sx <= rng->sx_max; sx++, col_idx++)
		{
			size_t ix = (sx >= 0) ? (size_t)sx : ((size_t)nx + (size_t)sx);
			dst_row[col_idx] = src_row[ix];
		}
	}
}

/*
 * Combine two real cross-correlations into one complex inverse FFT buffer:
 *   W(u,v) = conj(A1)*B1 + i * conj(A2)*B2
 * so IFFT(W) yields Re = (a1 xcorr b1) and Im = (a2 xcorr b2) simultaneously.
 */
static void
_rt_corr_pack_xcorr(const double *a1r_buf,
		    const double *a1i_buf,
		    bool a1_first,
		    const double *b1r_buf,
		    const double *b1i_buf,
		    bool b1_first,
		    const double *a2r_buf,
		    const double *a2i_buf,
		    bool a2_first,
		    const double *b2r_buf,
		    const double *b2i_buf,
		    bool b2_first,
		    size_t nx,
		    size_t ny,
		    double *wr,
		    double *wi,
		    bool *interrupted)
{
	size_t y;
	size_t x;

	for (y = 0; y < ny; y++)
	{
		size_t y2 = (y == 0) ? 0 : (ny - y);

		if ((y & 31U) == 0U)
			LW_ON_INTERRUPT(*interrupted = true; return);

		for (x = 0; x < nx; x++)
		{
			size_t x2 = (x == 0) ? 0 : (nx - x);
			size_t idx = y * nx + x;
			size_t idx2 = y2 * nx + x2;
			double p0r, p0i, p1r, p1i;
			double a1r, a1i, b1r, b1i;
			double a2r, a2i, b2r, b2i;
			double c1r, c1i, c2r, c2i;

			_rt_corr_unpack_pair(a1r_buf, a1i_buf, idx, idx2, &p0r, &p0i, &p1r, &p1i);
			a1r = a1_first ? p0r : p1r;
			a1i = a1_first ? p0i : p1i;

			_rt_corr_unpack_pair(b1r_buf, b1i_buf, idx, idx2, &p0r, &p0i, &p1r, &p1i);
			b1r = b1_first ? p0r : p1r;
			b1i = b1_first ? p0i : p1i;

			_rt_corr_unpack_pair(a2r_buf, a2i_buf, idx, idx2, &p0r, &p0i, &p1r, &p1i);
			a2r = a2_first ? p0r : p1r;
			a2i = a2_first ? p0i : p1i;

			_rt_corr_unpack_pair(b2r_buf, b2i_buf, idx, idx2, &p0r, &p0i, &p1r, &p1i);
			b2r = b2_first ? p0r : p1r;
			b2i = b2_first ? p0i : p1i;

			c1r = a1r * b1r + a1i * b1i;
			c1i = a1r * b1i - a1i * b1r;
			c2r = a2r * b2r + a2i * b2i;
			c2i = a2r * b2i - a2i * b2r;

			wr[idx] = c1r - c2i;
			wi[idx] = c1i + c2r;
		}
	}
}

/*
 * Masked Padfield (2012) FFT search using real-pair packing:
 *
 *   Forward FFTs (3 total instead of 6):
 *     Zm = FFT(M1 + i*M2)       -> validity masks
 *     Zf = FFT(f1 + i*f2)       -> normalized zero-mean values (0 on NODATA)
 *     Zq = FFT(f1^2 + i*f2^2)   -> squared values (0 on NODATA)
 *
 *   Inverse FFTs (3 total instead of 6):
 *     W0 = IFFT(conj(FM1)*FM2 + i * conj(Ff1)*Ff2)  -> Re = N,   Im = S12
 *     W1 = IFFT(conj(Ff1)*FM2 + i * conj(FM1)*Ff2)  -> Re = S1,  Im = S2
 *     W2 = IFFT(conj(Fq1)*FM2 + i * conj(FM1)*Fq2)  -> Re = S11, Im = S22
 *
 *   For every shift with rounded N >= RT_CORRELATE_MIN_OVERLAP:
 *     var1  = S11 - S1^2 / N
 *     var2  = S22 - S2^2 / N
 *     cov12 = S12 - S1*S2 / N
 *     r     = cov12 / (sqrt(var1) * sqrt(var2))
 *
 * All six shift-domain surfaces are extracted into compact shift arrays after
 * each inverse FFT so only a single reusable inverse work buffer (wr, wi) is
 * needed instead of three full-size FFT planes.
 */
static bool
_rt_corr_fft_search_masked(const struct _rt_corr_buf *b1,
			   const struct _rt_corr_buf *b2,
			   const struct _rt_corr_norm *n1,
			   const struct _rt_corr_norm *n2,
			   const struct _rt_corr_range *rng,
			   size_t nx,
			   size_t ny,
			   struct _rt_corr_cand *cands,
			   size_t *ncands_out,
			   bool *has_best_out,
			   double *best_score_out,
			   int64_t *best_sx_out,
			   int64_t *best_sy_out,
			   int64_t *best_overlap_out,
			   int64_t *max_overlap_out,
			   bool *interrupted)
{
	size_t nfft;
	size_t max_n = (nx > ny) ? nx : ny;
	size_t n_sx = (size_t)(rng->sx_max - rng->sx_min + 1);
	size_t n_sy = (size_t)(rng->sy_max - rng->sy_min + 1);
	size_t n_shifts;
	size_t b_fft;
	size_t b_shift;
	size_t b_tmp;
	size_t b_tw;
	size_t budget = 0;
	double *mr = NULL;
	double *mi = NULL;
	double *fr = NULL;
	double *fi = NULL;
	double *qr = NULL;
	double *qi = NULL;
	double *wr = NULL;
	double *wi = NULL;
	double *s_n = NULL;
	double *s_12 = NULL;
	double *s_1 = NULL;
	double *s_2 = NULL;
	double *s_11 = NULL;
	double *s_22 = NULL;
	double *tmp_re = NULL;
	double *tmp_im = NULL;
	double *tw_re = NULL;
	double *tw_im = NULL;
	double *ptrs[18];
	double inv_max1 = _rt_corr_safe_inv(n1->max_abs);
	double inv_max2 = _rt_corr_safe_inv(n2->max_abs);
	double e1_total = 0.0;
	double e2_total = 0.0;
	double count1 = 0.0;
	double count2 = 0.0;
	double e1_bound;
	double e2_bound;
	double eps_fft;
	int64_t max_overlap = 0;
	size_t ncands = 0;
	size_t y;
	size_t x;
	size_t idx;
	int64_t sy;
	int64_t sx;

	*ncands_out = 0;
	*max_overlap_out = 0;

	if (_rt_corr_mul_overflow(nx, ny, &nfft) || !_rt_corr_check_bytes(nfft, sizeof(double), &b_fft))
		return false;
	eps_fft = _rt_corr_fft_eps(nfft, 0.0);
	if (_rt_corr_mul_overflow(n_sx, n_sy, &n_shifts) || !_rt_corr_check_bytes(n_shifts, sizeof(double), &b_shift))
		return false;
	if (!_rt_corr_check_bytes(ny, sizeof(double), &b_tmp) ||
	    !_rt_corr_check_bytes(max_n >> 1, sizeof(double), &b_tw))
		return false;

	if (b_fft > RT_MAX_ALLOC_SIZE / 8 || b_shift > RT_MAX_ALLOC_SIZE / 6 || b_tmp > RT_MAX_ALLOC_SIZE / 2 ||
	    b_tw > RT_MAX_ALLOC_SIZE / 2)
		return false;
	if (!_rt_corr_add_budget(&budget, 8 * b_fft) || !_rt_corr_add_budget(&budget, 6 * b_shift) ||
	    !_rt_corr_add_budget(&budget, 2 * b_tmp) || !_rt_corr_add_budget(&budget, 2 * b_tw))
		return false;

	memset(ptrs, 0, sizeof(ptrs));
	mr = (double *)rtalloc(b_fft);
	mi = (double *)rtalloc(b_fft);
	fr = (double *)rtalloc(b_fft);
	fi = (double *)rtalloc(b_fft);
	qr = (double *)rtalloc(b_fft);
	qi = (double *)rtalloc(b_fft);
	wr = (double *)rtalloc(b_fft);
	wi = (double *)rtalloc(b_fft);
	s_n = (double *)rtalloc(b_shift);
	s_12 = (double *)rtalloc(b_shift);
	s_1 = (double *)rtalloc(b_shift);
	s_2 = (double *)rtalloc(b_shift);
	s_11 = (double *)rtalloc(b_shift);
	s_22 = (double *)rtalloc(b_shift);
	tmp_re = (double *)rtalloc(b_tmp);
	tmp_im = (double *)rtalloc(b_tmp);
	ptrs[0] = mr;
	ptrs[1] = mi;
	ptrs[2] = fr;
	ptrs[3] = fi;
	ptrs[4] = qr;
	ptrs[5] = qi;
	ptrs[6] = wr;
	ptrs[7] = wi;
	ptrs[8] = s_n;
	ptrs[9] = s_12;
	ptrs[10] = s_1;
	ptrs[11] = s_2;
	ptrs[12] = s_11;
	ptrs[13] = s_22;
	ptrs[14] = tmp_re;
	ptrs[15] = tmp_im;

	if (!mr || !mi || !fr || !fi || !qr || !qi || !wr || !wi || !s_n || !s_12 || !s_1 || !s_2 || !s_11 || !s_22 ||
	    !tmp_re || !tmp_im || !_rt_corr_fft_twiddles(max_n, &tw_re, &tw_im))
	{
		ptrs[16] = tw_re;
		ptrs[17] = tw_im;
		_rt_corr_free_ptrs(ptrs, 18);
		return false;
	}
	ptrs[16] = tw_re;
	ptrs[17] = tw_im;

	memset(mr, 0, b_fft);
	memset(mi, 0, b_fft);
	memset(fr, 0, b_fft);
	memset(fi, 0, b_fft);
	memset(qr, 0, b_fft);
	memset(qi, 0, b_fft);

	/* Populate b1 into real components and b2 into imaginary components. */
	for (y = 0; y < (size_t)b1->height; y++)
	{
		size_t src_off = y * (size_t)b1->width;
		size_t dst_off = y * nx;

		if ((y & 63U) == 0U)
			LW_ON_INTERRUPT(*interrupted = true; _rt_corr_free_ptrs(ptrs, 18); return false);

		for (x = 0; x < (size_t)b1->width; x++)
		{
			double f;

			if (b1->any_missing && !b1->valid[src_off + x])
				continue;

			f = _rt_corr_scaled_diff(
				b1->vals[src_off + x], n1->anchor, n1->half_scale, n1->max_abs, inv_max1) -
			    n1->mean;
			mr[dst_off + x] = 1.0;
			fr[dst_off + x] = f;
			qr[dst_off + x] = f * f;
			e1_total += f * f;
			count1 += 1.0;
		}
	}

	for (y = 0; y < (size_t)b2->height; y++)
	{
		size_t src_off = y * (size_t)b2->width;
		size_t dst_off = y * nx;

		if ((y & 63U) == 0U)
			LW_ON_INTERRUPT(*interrupted = true; _rt_corr_free_ptrs(ptrs, 18); return false);

		for (x = 0; x < (size_t)b2->width; x++)
		{
			double f;

			if (b2->any_missing && !b2->valid[src_off + x])
				continue;

			f = _rt_corr_scaled_diff(
				b2->vals[src_off + x], n2->anchor, n2->half_scale, n2->max_abs, inv_max2) -
			    n2->mean;
			mi[dst_off + x] = 1.0;
			fi[dst_off + x] = f;
			qi[dst_off + x] = f * f;
			e2_total += f * f;
			count2 += 1.0;
		}
	}

	/*
	 * Bound f1*f2, f^2*M (using |f| <= 2 after global-mean subtraction so
	 * ||f^2||_2 <= 2*sqrt(e_total)), and S1*S2/n / S^2/n cancellation terms
	 * for Padfield's masked FFT ratios.
	 */
	e1_bound = fmax(e1_total, 2.0 * sqrt(e1_total * count2));
	e2_bound = fmax(e2_total, 2.0 * sqrt(e2_total * count1));

	/* 3 forward packed 2D FFTs. */
	if (!_rt_corr_fft2d(mr, mi, nx, ny, tw_re, tw_im, max_n, tmp_re, tmp_im, 0, interrupted) ||
	    !_rt_corr_fft2d(fr, fi, nx, ny, tw_re, tw_im, max_n, tmp_re, tmp_im, 0, interrupted) ||
	    !_rt_corr_fft2d(qr, qi, nx, ny, tw_re, tw_im, max_n, tmp_re, tmp_im, 0, interrupted))
	{
		_rt_corr_free_ptrs(ptrs, 18);
		return false;
	}

	/* Inverse 1: N = M1 xcorr M2, S12 = f1 xcorr f2. */
	_rt_corr_pack_xcorr(mr, mi, true, mr, mi, false, fr, fi, true, fr, fi, false, nx, ny, wr, wi, interrupted);
	if (*interrupted || !_rt_corr_fft2d(wr, wi, nx, ny, tw_re, tw_im, max_n, tmp_re, tmp_im, 1, interrupted))
	{
		_rt_corr_free_ptrs(ptrs, 18);
		return false;
	}
	_rt_corr_extract_shifts(wr, nx, ny, rng, n_sx, s_n);
	_rt_corr_extract_shifts(wi, nx, ny, rng, n_sx, s_12);

	/* Inverse 2: S1 = f1 xcorr M2, S2 = M1 xcorr f2. */
	_rt_corr_pack_xcorr(fr, fi, true, mr, mi, false, mr, mi, true, fr, fi, false, nx, ny, wr, wi, interrupted);
	if (*interrupted || !_rt_corr_fft2d(wr, wi, nx, ny, tw_re, tw_im, max_n, tmp_re, tmp_im, 1, interrupted))
	{
		_rt_corr_free_ptrs(ptrs, 18);
		return false;
	}
	_rt_corr_extract_shifts(wr, nx, ny, rng, n_sx, s_1);
	_rt_corr_extract_shifts(wi, nx, ny, rng, n_sx, s_2);

	/* Inverse 3: S11 = f1^2 xcorr M2, S22 = M1 xcorr f2^2. */
	_rt_corr_pack_xcorr(qr, qi, true, mr, mi, false, mr, mi, true, qr, qi, false, nx, ny, wr, wi, interrupted);
	if (*interrupted || !_rt_corr_fft2d(wr, wi, nx, ny, tw_re, tw_im, max_n, tmp_re, tmp_im, 1, interrupted))
	{
		_rt_corr_free_ptrs(ptrs, 18);
		return false;
	}
	_rt_corr_extract_shifts(wr, nx, ny, rng, n_sx, s_11);
	_rt_corr_extract_shifts(wi, nx, ny, rng, n_sx, s_22);

	/*
	 * Two-phase branch-and-bound over Padfield (2012) masked NCC surface:
	 *   Pass 1 collects top-K FFT candidates without exact evaluation.
	 *   Verify those K candidates to establish a tight best_exact_score.
	 *   Pass 2 evaluates exact _rt_corr_eval_shift() only for shifts that
	 *   are variance-uncertain, non-finite, or whose error-bounded upper
	 *   score (fft_score + fft_err) can beat or tie-break-win against it.
	 */
	idx = 0;
	for (sy = rng->sy_min; sy <= rng->sy_max; sy++)
	{
		if ((sy & 31) == 0)
			LW_ON_INTERRUPT(*interrupted = true; _rt_corr_free_ptrs(ptrs, 18); return false);

		for (sx = rng->sx_min; sx <= rng->sx_max; sx++, idx++)
		{
			double n_raw = s_n[idx];
			int64_t n;
			double inv_n;
			double var1;
			double var2;
			double cov12;
			double var_eps1;
			double var_eps2;
			double denom;
			double fft_score;

			if (!isfinite(n_raw))
				continue;
			n = (int64_t)llround(n_raw);
			if (n > max_overlap)
				max_overlap = n;
			if (n < RT_CORRELATE_MIN_OVERLAP)
				continue;

			inv_n = 1.0 / (double)n;
			var1 = s_11[idx] - s_1[idx] * s_1[idx] * inv_n;
			var2 = s_22[idx] - s_2[idx] * s_2[idx] * inv_n;
			var_eps1 = RT_CORRELATE_FFT_VAR_EPS * fmax(1.0, s_11[idx]);
			var_eps2 = RT_CORRELATE_FFT_VAR_EPS * fmax(1.0, s_22[idx]);
			if (!isfinite(var1) || !isfinite(var2) || var1 <= var_eps1 || var2 <= var_eps2)
				continue;

			cov12 = s_12[idx] - s_1[idx] * s_2[idx] * inv_n;
			denom = sqrt(var1) * sqrt(var2);
			if (!isfinite(cov12) || !isfinite(denom) || denom <= 0.0)
				continue;
			fft_score = cov12 / denom;
			if (!isfinite(fft_score))
				continue;

			_rt_corr_cand_push(cands, &ncands, fft_score, n, sx, sy);
		}
	}

	if (!_rt_corr_verify_cands(b1,
				   b2,
				   cands,
				   ncands,
				   has_best_out,
				   best_score_out,
				   best_sx_out,
				   best_sy_out,
				   best_overlap_out,
				   interrupted))
	{
		_rt_corr_free_ptrs(ptrs, 18);
		return false;
	}

	if (!*has_best_out)
	{
		_rt_corr_free_ptrs(ptrs, 18);
		*ncands_out = 0;
		*max_overlap_out = max_overlap;
		return true;
	}

	/* Pass 2: branch-and-bound exact check for uncertain or potentially better shifts. */
	idx = 0;
	for (sy = rng->sy_min; sy <= rng->sy_max; sy++)
	{
		if ((sy & 31) == 0)
			LW_ON_INTERRUPT(*interrupted = true; _rt_corr_free_ptrs(ptrs, 18); return false);

		for (sx = rng->sx_min; sx <= rng->sx_max; sx++, idx++)
		{
			double n_raw = s_n[idx];
			int64_t n;
			double inv_n;
			double var1;
			double var2;
			double cov12;
			double var_eps1;
			double var_eps2;
			double denom;
			double fft_score;
			double fft_err;
			bool need_exact;

			if (!isfinite(n_raw))
				continue;
			n = (int64_t)llround(n_raw);
			if (n < RT_CORRELATE_MIN_OVERLAP || _rt_corr_in_cands(cands, ncands, sx, sy))
				continue;

			inv_n = 1.0 / (double)n;
			var1 = s_11[idx] - s_1[idx] * s_1[idx] * inv_n;
			var2 = s_22[idx] - s_2[idx] * s_2[idx] * inv_n;
			var_eps1 = RT_CORRELATE_FFT_VAR_EPS * fmax(1.0, s_11[idx]);
			var_eps2 = RT_CORRELATE_FFT_VAR_EPS * fmax(1.0, s_22[idx]);

			if (!isfinite(var1) || !isfinite(var2) || var1 <= var_eps1 || var2 <= var_eps2)
			{
				need_exact = true;
			}
			else
			{
				cov12 = s_12[idx] - s_1[idx] * s_2[idx] * inv_n;
				denom = sqrt(var1) * sqrt(var2);
				fft_score = (isfinite(cov12) && isfinite(denom) && denom > 0.0) ? (cov12 / denom) : NAN;
				fft_err = _rt_corr_fft_err_bound(e1_bound, e2_bound, var1, var2, eps_fft);
				if (isfinite(fft_err) && isfinite(denom) && denom > 0.0)
				{
					double d_s1 = sqrt(e1_total * count2);
					double d_s2 = sqrt(e2_total * count1);
					double abs_s1 = fabs(s_1[idx]);
					double abs_s2 = fabs(s_2[idx]);
					double cross_err = eps_fft * (abs_s2 * d_s1 + abs_s1 * d_s2) * inv_n / denom;
					double v_cancel = eps_fft * (2.0 * abs_s1 * d_s1 * inv_n / var1 +
								     2.0 * abs_s2 * d_s2 * inv_n / var2);

					fft_err += cross_err + v_cancel;
				}
				need_exact = !isfinite(fft_score) || !isfinite(fft_err) ||
					     _rt_corr_bnb_may_beat(fft_score,
								   fft_err,
								   n,
								   sx,
								   sy,
								   *best_score_out,
								   *best_overlap_out,
								   *best_sx_out,
								   *best_sy_out);
			}

			if (need_exact && !_rt_corr_consider_exact(b1,
								   b2,
								   sx,
								   sy,
								   n,
								   has_best_out,
								   best_score_out,
								   best_sx_out,
								   best_sy_out,
								   best_overlap_out,
								   interrupted))
			{
				_rt_corr_free_ptrs(ptrs, 18);
				return false;
			}
		}
	}

	_rt_corr_free_ptrs(ptrs, 18);
	*ncands_out = ncands;
	*max_overlap_out = max_overlap;
	return true;
}

/*
 * Direct exact spatial search over [sx_min, sx_max] x [sy_min, sy_max].
 * Used for small shift windows (<= RT_CORRELATE_FFT_MIN_SHIFTS), when FFT
 * buffers exceed RT_MAX_ALLOC_SIZE, or as a fallback when FFT screening yields
 * zero verified candidates.
 */
static bool
_rt_corr_spatial_search(const struct _rt_corr_buf *b1,
			const struct _rt_corr_buf *b2,
			const struct _rt_corr_range *rng,
			bool *has_best_out,
			double *best_score_out,
			int64_t *best_sx_out,
			int64_t *best_sy_out,
			int64_t *best_overlap_out,
			int64_t *max_overlap_out,
			bool *interrupted)
{
	int64_t sy;
	int64_t sx;
	bool has_best = false;
	double best_score = -2.0;
	int64_t best_sx = 0;
	int64_t best_sy = 0;
	int64_t best_overlap = 0;
	int64_t max_overlap_seen = 0;

	for (sy = rng->sy_min; sy <= rng->sy_max; sy++)
	{
		for (sx = rng->sx_min; sx <= rng->sx_max; sx++)
		{
			double score = 0.0;
			int64_t overlap = 0;
			bool ok;

			LW_ON_INTERRUPT(*interrupted = true; return false);

			ok = _rt_corr_eval_shift(b1, b2, sx, sy, &score, &overlap, interrupted);
			if (*interrupted)
				return false;
			if (overlap > max_overlap_seen)
				max_overlap_seen = overlap;

			if (!ok)
				continue;

			if (!has_best ||
			    _rt_corr_better(score, overlap, sx, sy, best_score, best_overlap, best_sx, best_sy))
			{
				has_best = true;
				best_score = score;
				best_sx = sx;
				best_sy = sy;
				best_overlap = overlap;
			}
		}
	}

	*has_best_out = has_best;
	*best_score_out = best_score;
	*best_sx_out = best_sx;
	*best_sy_out = best_sy;
	*best_overlap_out = best_overlap;
	*max_overlap_out = max_overlap_seen;
	return true;
}

/*
 * Fit a 1D parabola through three equally spaced correlation scores
 * (f(-1), f(0), f(+1)) = (s_neg, s0, s_pos) centered at the integer peak:
 *
 *   f(t) = a*t^2 + b*t + c,   a = (s_neg - 2*s0 + s_pos) / 2,
 *                             b = (s_pos - s_neg) / 2,
 *                             c = s0.
 *
 * Requiring denom = 2*a < 0 guarantees strict concavity (a true local maximum).
 * The vertex lies at:
 *
 *   t* = -b / (2*a) = 0.5 * (s_neg - s_pos) / denom
 *
 * clamped to [-0.5, 0.5] so subpixel refinement cannot cross into an adjacent
 * integer shift's Voronoi cell. The peak height gain over s0 is evaluated at
 * the clipped offset.
 */
static void
_rt_corr_parabolic_axis(double s_neg, double s0, double s_pos, double *offset_out, double *delta_out)
{
	double denom = s_neg - 2.0 * s0 + s_pos;
	double diff;
	double offset;
	double delta;

	*offset_out = 0.0;
	*delta_out = 0.0;

	if (!isfinite(s_neg) || !isfinite(s0) || !isfinite(s_pos) || !isfinite(denom) || denom >= 0.0)
		return;

	diff = s_neg - s_pos;
	offset = 0.5 * diff / denom;
	if (!isfinite(offset))
		return;
	if (offset > 0.5)
		offset = 0.5;
	else if (offset < -0.5)
		offset = -0.5;

	/* Evaluate the fitted parabola at the clipped offset, not the unclipped vertex. */
	delta = 0.5 * (s_pos - s_neg) * offset + 0.5 * denom * offset * offset;
	if (!isfinite(delta) || delta < 0.0)
		delta = 0.0;

	*offset_out = offset;
	*delta_out = delta;
}

static bool
_rt_corr_refine_axis(const struct _rt_corr_buf *b1,
		     const struct _rt_corr_buf *b2,
		     int64_t best_sx,
		     int64_t best_sy,
		     int64_t step_x,
		     int64_t step_y,
		     double best_score,
		     double *offset_out,
		     double *delta_out,
		     bool *interrupted)
{
	double s_neg = 0.0;
	double s_pos = 0.0;
	int64_t ov_neg = 0;
	int64_t ov_pos = 0;
	bool ok_neg;
	bool ok_pos = false;

	ok_neg = _rt_corr_eval_shift(b1, b2, best_sx - step_x, best_sy - step_y, &s_neg, &ov_neg, interrupted);
	if (*interrupted)
		return false;
	if (ok_neg)
	{
		ok_pos = _rt_corr_eval_shift(b1, b2, best_sx + step_x, best_sy + step_y, &s_pos, &ov_pos, interrupted);
		if (*interrupted)
			return false;
	}
	if (ok_neg && ok_pos)
		_rt_corr_parabolic_axis(s_neg, best_score, s_pos, offset_out, delta_out);
	return true;
}

/*
 * Fast masked overlap count max over [sx_min, sx_max] x [sy_min, sy_max] when
 * one band is globally constant so no valid correlation exists, yet callers
 * still expect overlap_pixels to report the maximum valid overlap seen.
 */
static int64_t
_rt_corr_max_overlap_const(const struct _rt_corr_buf *b1,
			   const struct _rt_corr_buf *b2,
			   const struct _rt_corr_range *rng,
			   bool *interrupted)
{
	int64_t w1 = (int64_t)b1->width;
	int64_t h1 = (int64_t)b1->height;
	int64_t w2 = (int64_t)b2->width;
	int64_t h2 = (int64_t)b2->height;
	int64_t max_ov = 0;
	int64_t sy;
	int64_t sx;

	if (!b1->any_missing && !b2->any_missing)
	{
		int64_t mw = (w1 < w2) ? w1 : w2;
		int64_t mh = (h1 < h2) ? h1 : h2;
		return mw * mh;
	}

	for (sy = rng->sy_min; sy <= rng->sy_max; sy++)
	{
		int64_t y1_start = (-sy > 0) ? -sy : 0;
		int64_t y1_end = (h2 - sy < h1) ? (h2 - sy) : h1;

		for (sx = rng->sx_min; sx <= rng->sx_max; sx++)
		{
			int64_t x1_start = (-sx > 0) ? -sx : 0;
			int64_t x1_end = (w2 - sx < w1) ? (w2 - sx) : w1;
			int64_t nx = x1_end - x1_start;
			int64_t ov = 0;
			int64_t y1;

			if (nx <= 0 || y1_start >= y1_end)
				continue;

			for (y1 = y1_start; y1 < y1_end; y1++)
			{
				const uint8_t *v1 = (b1->any_missing && b1->valid)
							? (b1->valid + (size_t)y1 * (size_t)w1 + (size_t)x1_start)
							: NULL;
				const uint8_t *v2 =
				    (b2->any_missing && b2->valid)
					? (b2->valid + (size_t)(y1 + sy) * (size_t)w2 + (size_t)(x1_start + sx))
					: NULL;
				int64_t x;

				if (((y1 - y1_start) & 63) == 0)
					LW_ON_INTERRUPT(*interrupted = true; return 0);

				if (v1 && v2)
				{
					for (x = 0; x < nx; x++)
						ov += (v1[x] & v2[x]);
				}
				else if (v1)
				{
					for (x = 0; x < nx; x++)
						ov += v1[x];
				}
				else if (v2)
				{
					for (x = 0; x < nx; x++)
						ov += v2[x];
				}
			}

			if (ov > max_ov)
				max_ov = ov;
		}
	}

	return max_ov;
}

bool
rt_raster_correlate(rt_raster rast1,
		    rt_raster rast2,
		    int32_t max_shift,
		    uint16_t band1,
		    uint16_t band2,
		    rt_correlate_result *result)
{
	rt_band b1_raw;
	rt_band b2_raw;
	struct _rt_corr_buf b1;
	struct _rt_corr_buf b2;
	struct _rt_corr_range rng;
	int64_t n_shifts;
	bool has_best = false;
	bool interrupted = false;
	bool fft_done = false;
	int64_t best_sx = 0;
	int64_t best_sy = 0;
	int64_t best_overlap = 0;
	int64_t max_overlap_seen = 0;
	double best_score = -2.0;
	double off_x = 0.0;
	double off_y = 0.0;
	double delta_x = 0.0;
	double delta_y = 0.0;
	double refined_score;
	double dx_val;
	double dy_val;

	if (!result)
		return false;

	result->dx = 0.0;
	result->dy = 0.0;
	result->score = 0.0;
	result->overlap_pixels = 0;
	result->has_result = false;

	if (max_shift < 0)
	{
		rterror("max_shift must be non-negative");
		return false;
	}

	if (!rast1 || !rast2 || rt_raster_is_empty(rast1) || rt_raster_is_empty(rast2))
		return true;

	if (band1 >= rt_raster_get_num_bands(rast1))
	{
		rterror("band %u does not exist in reference raster", (unsigned)band1 + 1U);
		return false;
	}
	if (band2 >= rt_raster_get_num_bands(rast2))
	{
		rterror("band %u does not exist in moving raster", (unsigned)band2 + 1U);
		return false;
	}

	b1_raw = rt_raster_get_band(rast1, band1);
	b2_raw = rt_raster_get_band(rast2, band2);
	if (!b1_raw || !b2_raw)
	{
		rterror("Could not access raster band");
		return false;
	}

	b1.vals = NULL;
	b1.valid = NULL;
	b2.vals = NULL;
	b2.valid = NULL;

	if (!_rt_corr_read_band(b1_raw, &b1))
	{
		_rt_corr_buf_free(&b1);
		return false;
	}
	if (b1.all_nodata)
	{
		_rt_corr_buf_free(&b1);
		return true;
	}

	if (!_rt_corr_read_band(b2_raw, &b2))
	{
		_rt_corr_buf_free(&b1);
		_rt_corr_buf_free(&b2);
		return false;
	}
	if (b2.all_nodata)
	{
		_rt_corr_buf_free(&b1);
		_rt_corr_buf_free(&b2);
		return true;
	}

	rng.sx_min = -((int64_t)b1.width - 1);
	if (-(int64_t)max_shift > rng.sx_min)
		rng.sx_min = -(int64_t)max_shift;
	rng.sx_max = (int64_t)b2.width - 1;
	if ((int64_t)max_shift < rng.sx_max)
		rng.sx_max = (int64_t)max_shift;

	rng.sy_min = -((int64_t)b1.height - 1);
	if (-(int64_t)max_shift > rng.sy_min)
		rng.sy_min = -(int64_t)max_shift;
	rng.sy_max = (int64_t)b2.height - 1;
	if ((int64_t)max_shift < rng.sy_max)
		rng.sy_max = (int64_t)max_shift;

	n_shifts = (rng.sx_max - rng.sx_min + 1) * (rng.sy_max - rng.sy_min + 1);

	/*
	 * Hybrid search strategy:
	 *   1. Small shift grids (<= 25 shifts) run directly in spatial domain.
	 *   2. Larger shift grids run global anchor-shift normalization once, then
	 *      either the unmasked 2D prefix-sum + 2-FFT path or Padfield (2012)
	 *      masked 6-FFT path (with real-pair packing).
	 *   3. Top-K (32) FFT candidates are re-evaluated with exact two-pass
	 *      _rt_corr_eval_shift() to eliminate rounding error and preserve
	 *      exact tie-breaking.
	 *   4. If FFT exceeds RT_MAX_ALLOC_SIZE or yields zero verified candidates
	 *      (e.g. an extreme outlier dwarfed global max_abs), fall back cleanly
	 *      to the exact spatial scan.
	 */
	if (n_shifts > RT_CORRELATE_FFT_MIN_SHIFTS)
	{
		struct _rt_corr_norm n1;
		struct _rt_corr_norm n2;
		size_t nx = 0;
		size_t ny = 0;

		if (!_rt_corr_norm_band(&b1, &n1, &interrupted) || !_rt_corr_norm_band(&b2, &n2, &interrupted))
		{
			_rt_corr_buf_free(&b1);
			_rt_corr_buf_free(&b2);
			return false;
		}

		if (n1.is_const || n2.is_const)
		{
			max_overlap_seen = _rt_corr_max_overlap_const(&b1, &b2, &rng, &interrupted);
			_rt_corr_buf_free(&b1);
			_rt_corr_buf_free(&b2);
			if (interrupted)
				return false;
			result->overlap_pixels = max_overlap_seen;
			return true;
		}

		if (_rt_corr_fft_dims(&b1, &b2, &rng, &nx, &ny))
		{
			struct _rt_corr_cand cands[RT_CORRELATE_TOPK];
			size_t ncands = 0;
			bool ok_fft;

			if (!b1.any_missing && !b2.any_missing)
				ok_fft = _rt_corr_fft_search_unmasked(&b1,
								      &b2,
								      &n1,
								      &n2,
								      &rng,
								      nx,
								      ny,
								      cands,
								      &ncands,
								      &has_best,
								      &best_score,
								      &best_sx,
								      &best_sy,
								      &best_overlap,
								      &max_overlap_seen,
								      &interrupted);
			else
				ok_fft = _rt_corr_fft_search_masked(&b1,
								    &b2,
								    &n1,
								    &n2,
								    &rng,
								    nx,
								    ny,
								    cands,
								    &ncands,
								    &has_best,
								    &best_score,
								    &best_sx,
								    &best_sy,
								    &best_overlap,
								    &max_overlap_seen,
								    &interrupted);

			if (interrupted)
			{
				_rt_corr_buf_free(&b1);
				_rt_corr_buf_free(&b2);
				return false;
			}

			if (ok_fft && has_best)
				fft_done = true;
		}
	}

	if (!fft_done)
	{
		if (!_rt_corr_spatial_search(&b1,
					     &b2,
					     &rng,
					     &has_best,
					     &best_score,
					     &best_sx,
					     &best_sy,
					     &best_overlap,
					     &max_overlap_seen,
					     &interrupted))
		{
			_rt_corr_buf_free(&b1);
			_rt_corr_buf_free(&b2);
			return false;
		}
	}

	if (!has_best)
	{
		_rt_corr_buf_free(&b1);
		_rt_corr_buf_free(&b2);
		result->overlap_pixels = max_overlap_seen;
		return true;
	}

	/*
	 * 2D separable parabolic subpixel refinement around an interior peak.
	 *
	 * Skip refinement for an exact match (best_score >= 1.0 - 1e-12): at
	 * adjacent shifts (+1 / -1), the overlap rectangle shrinks and clips
	 * different borders on each side, so s_neg and s_pos can be asymmetric
	 * even for an exact integer translation. Fitting a parabola across those
	 * asymmetrically clipped scores would pull the reported peak off its
	 * exact integer coordinate.
	 */
	if (best_score < 1.0 - 1e-12 && best_sx > rng.sx_min && best_sx < rng.sx_max)
	{
		if (!_rt_corr_refine_axis(&b1, &b2, best_sx, best_sy, 1, 0, best_score, &off_x, &delta_x, &interrupted))
		{
			_rt_corr_buf_free(&b1);
			_rt_corr_buf_free(&b2);
			return false;
		}
	}

	if (best_score < 1.0 - 1e-12 && best_sy > rng.sy_min && best_sy < rng.sy_max)
	{
		if (!_rt_corr_refine_axis(&b1, &b2, best_sx, best_sy, 0, 1, best_score, &off_y, &delta_y, &interrupted))
		{
			_rt_corr_buf_free(&b1);
			_rt_corr_buf_free(&b2);
			return false;
		}
	}

	_rt_corr_buf_free(&b1);
	_rt_corr_buf_free(&b2);

	refined_score = best_score + delta_x + delta_y;
	if (refined_score > 1.0)
		refined_score = 1.0;
	else if (refined_score < -1.0)
		refined_score = -1.0;

	dx_val = (double)best_sx + off_x;
	dy_val = (double)best_sy + off_y;
	result->dx = (dx_val == 0.0) ? 0.0 : dx_val;
	result->dy = (dy_val == 0.0) ? 0.0 : dy_val;
	result->score = (refined_score == 0.0) ? 0.0 : refined_score;
	result->overlap_pixels = best_overlap;
	result->has_result = true;

	return true;
}

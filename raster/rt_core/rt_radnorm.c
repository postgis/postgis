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

#include <ctype.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "librtcore.h"
#include "librtcore_internal.h"

#define RT_RADNORM_MAX_SAMPLES 1000000U
#define RT_RADNORM_HUBER_MAX_ITERS 15U
#define RT_RADNORM_HUBER_K 1.345
#define RT_RADNORM_MAD_SCALE 1.4826

typedef struct
{
	double x0;
	double y0;
	double sx;
	double sy;
	double slope;
	double intercept;
	double gain;
	double offset;
	double *x_sorted;
	double *y_sorted;
	size_t n;
	bool identity;
	bool shift_only;
	bool has_direct_affine;
	rt_radnorm_method method;
} rt_radnorm_model;

static bool
_rt_radnorm_str_eq_ci(const char *a, const char *b)
{
	size_t i = 0;

	if (!a || !b)
		return false;

	while (a[i] != '\0' && b[i] != '\0')
	{
		if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i]))
			return false;
		i++;
	}
	return a[i] == '\0' && b[i] == '\0';
}

bool
rt_radnorm_method_from_string(const char *str, rt_radnorm_method *method)
{
	if (!str || !method)
		return false;

	if (_rt_radnorm_str_eq_ci(str, "linear"))
	{
		*method = RT_RADNORM_LINEAR;
		return true;
	}
	if (_rt_radnorm_str_eq_ci(str, "mean_std"))
	{
		*method = RT_RADNORM_MEAN_STD;
		return true;
	}
	if (_rt_radnorm_str_eq_ci(str, "histogram"))
	{
		*method = RT_RADNORM_HISTOGRAM;
		return true;
	}
	return false;
}

bool
rt_radnorm_is_supported_pixtype(rt_pixtype pixtype)
{
	switch (pixtype)
	{
	case PT_8BSI:
	case PT_8BUI:
	case PT_16BSI:
	case PT_16BUI:
	case PT_32BSI:
	case PT_32BUI:
	case PT_16BF:
	case PT_32BF:
	case PT_64BF:
		return true;
	default:
		return false;
	}
}

bool
rt_radnorm_invert_geotransform(const double gt[6], double igt[6])
{
	double det;
	double scale_mag;
	double inv_det;
	double tmp[6];
	uint32_t i;

	if (!gt)
		return false;

	for (i = 0; i < 6U; i++)
	{
		if (!isfinite(gt[i]))
			return false;
	}

	if ((gt[1] * gt[1] + gt[4] * gt[4]) == 0.0 || (gt[2] * gt[2] + gt[5] * gt[5]) == 0.0)
		return false;

	det = gt[1] * gt[5] - gt[2] * gt[4];
	scale_mag = fmax(fabs(gt[1] * gt[5]), fabs(gt[2] * gt[4]));
	if (!isfinite(det) || fabs(det) <= 1e-15 * scale_mag)
		return false;

	inv_det = 1.0 / det;
	tmp[1] = gt[5] * inv_det;
	tmp[2] = -gt[2] * inv_det;
	tmp[4] = -gt[4] * inv_det;
	tmp[5] = gt[1] * inv_det;
	tmp[0] = -(tmp[1] * gt[0] + tmp[2] * gt[3]);
	tmp[3] = -(tmp[4] * gt[0] + tmp[5] * gt[3]);

	for (i = 0; i < 6U; i++)
	{
		if (!isfinite(tmp[i]))
			return false;
	}

	if (igt)
		memcpy(igt, tmp, sizeof(tmp));

	return true;
}

static bool
_rt_radnorm_gt_finite(const double gt[6])
{
	uint32_t i;

	if (!gt)
		return false;

	for (i = 0; i < 6U; i++)
	{
		if (!isfinite(gt[i]))
			return false;
	}
	return true;
}

static int
_rt_radnorm_cmp_double(const void *pa, const void *pb)
{
	double a = *(const double *)pa;
	double b = *(const double *)pb;

	return (a > b) - (a < b);
}

static bool
_rt_radnorm_alloc_doubles(size_t count, double **out)
{
	size_t bytes = 0;
	double *ptr;

	if (!out)
		return false;
	*out = NULL;

	if (count == 0)
		return true;

	if (!rt_util_size_mul(count, sizeof(double), &bytes) || bytes > RT_MAX_ALLOC_SIZE)
	{
		rterror("Requested sample buffer exceeds maximum allocation size");
		return false;
	}

	ptr = rtalloc(bytes);
	if (!ptr)
	{
		rterror("Out of memory allocating sample buffer");
		return false;
	}
	*out = ptr;
	return true;
}

static void
_rt_radnorm_model_clear(rt_radnorm_model *model)
{
	if (!model)
		return;
	if (model->x_sorted)
	{
		rtdealloc(model->x_sorted);
		model->x_sorted = NULL;
	}
	if (model->y_sorted)
	{
		rtdealloc(model->y_sorted);
		model->y_sorted = NULL;
	}
	model->n = 0;
}

static inline void
_rt_radnorm_swap(double *a, double *b)
{
	double tmp = *a;
	*a = *b;
	*b = tmp;
}

static void
_rt_radnorm_sort_small(double *v, size_t n)
{
	for (size_t i = 1; i < n; i++)
	{
		double value = v[i];
		size_t j = i;
		while (j && v[j - 1] > value)
		{
			v[j] = v[j - 1];
			j--;
		}
		v[j] = value;
	}
}

/**
 * Place the kth smallest value at v[k], with no larger value to its left.
 * Bound the total work of median-of-three pivots, then use median-of-medians
 * to keep even adversarial inputs linear. Only pivot selection recurses.
 */
static bool
_rt_radnorm_select(double *v, size_t n, size_t k)
{
	size_t budget = 4 * n;

	while (n > 16)
	{
		size_t lo = 0, hi = n, i = 0;
		double pivot;

		if (budget >= n)
		{
			size_t m = n / 2;
			budget -= n;
			if (v[0] > v[m])
				_rt_radnorm_swap(&v[0], &v[m]);
			if (v[0] > v[n - 1])
				_rt_radnorm_swap(&v[0], &v[n - 1]);
			if (v[m] > v[n - 1])
				_rt_radnorm_swap(&v[m], &v[n - 1]);
			pivot = v[m];
		}
		else
		{
			/* Gather the medians of disjoint groups of five in the prefix. */
			size_t groups = n / 5;
			for (size_t j = 0; j < groups; j++)
			{
				if ((j & 1023U) == 0)
					LW_ON_INTERRUPT(return false);
				_rt_radnorm_sort_small(v + 5 * j, 5);
				_rt_radnorm_swap(&v[j], &v[5 * j + 2]);
			}
			if (!_rt_radnorm_select(v, groups, groups / 2))
				return false;
			pivot = v[groups / 2];
		}

		/* Discard the entire equal range at once, including on flat bands. */
		while (i < hi)
		{
			if (((hi - i) & 4095U) == 0)
				LW_ON_INTERRUPT(return false);
			if (v[i] < pivot)
				_rt_radnorm_swap(&v[i++], &v[lo++]);
			else if (v[i] > pivot)
				_rt_radnorm_swap(&v[i], &v[--hi]);
			else
				i++;
		}
		if (k < lo)
			n = lo;
		else if (k >= hi)
		{
			v += hi;
			n -= hi;
			k -= hi;
		}
		else
			return true;
	}
	_rt_radnorm_sort_small(v, n);
	return true;
}

static bool
_rt_radnorm_median(double *v, size_t n, double *out)
{
	const size_t mid = n / 2;

	if (!n)
	{
		LW_ON_INTERRUPT(return false);
		*out = 0.0;
		return true;
	}

	if (!_rt_radnorm_select(v, n, mid))
		return false;

	LW_ON_INTERRUPT(return false);
	if (n % 2)
		*out = v[mid];
	else
	{
		/* Selection leaves the lower middle value somewhere in the left half. */
		double lower = v[mid - 1];
		for (size_t i = 0; i < mid - 1; i++)
		{
			if ((i & 4095U) == 0)
				LW_ON_INTERRUPT(return false);
			if (v[i] > lower)
				lower = v[i];
		}
		*out = 0.5 * lower + 0.5 * v[mid];
	}
	return true;
}

/** Compute the median and optional MAD using a scratch buffer of n doubles. */
bool
rt_radnorm_median_mad(const double *vals, size_t n, double *scratch, double *med_out, double *mad_out)
{
	double med;

	if (n)
		memcpy(scratch, vals, n * sizeof(double));
	if (!_rt_radnorm_median(scratch, n, &med))
		return false;
	if (mad_out)
	{
		for (size_t i = 0; i < n; i++)
		{
			if ((i & 4095U) == 0)
				LW_ON_INTERRUPT(return false);
			scratch[i] = fabs(vals[i] - med);
		}
		if (!_rt_radnorm_median(scratch, n, mad_out))
			return false;
	}
	*med_out = med;
	return true;
}

/*
 * Strict bilinear sampling of ref_band at continuous raster coordinates (rx, ry).
 * Pixel center (0, 0) lies at (0.5, 0.5). Exact pixel-center hits (including
 * border pixels on identical grids) read only the single hit pixel; otherwise
 * all contributing (nonzero-weight) neighbors must be in bounds, valid, and finite.
 * A NULL output requests only the validity check.
 */
static bool
_rt_radnorm_sample_bilinear(rt_band ref_band,
			    uint16_t ref_w,
			    uint16_t ref_h,
			    double rx,
			    double ry,
			    double *val_out)
{
	double cx;
	double cy;
	double fx;
	double fy;
	double v00 = 0.0;
	double v10 = 0.0;
	double v01 = 0.0;
	double v11 = 0.0;
	bool nd = false;
	int x0;
	int y0;
	int x1;
	int y1;

	if (!isfinite(rx) || !isfinite(ry) || ref_w == 0U || ref_h == 0U)
		return false;

	cx = rx - 0.5;
	cy = ry - 0.5;
	{
		/* Absorb inverse-geotransform ULP roundoff on coincident outer pixel centers without snapping interior weights. */
		double tol_x = 16.0 * DBL_EPSILON * fmax(1.0, (double)ref_w);
		double tol_y = 16.0 * DBL_EPSILON * fmax(1.0, (double)ref_h);
		if (cx < -tol_x || cy < -tol_y || cx > (double)(ref_w - 1U) + tol_x ||
		    cy > (double)(ref_h - 1U) + tol_y)
			return false;
		if (cx < 0.0)
			cx = 0.0;
		else if (cx > (double)(ref_w - 1U))
			cx = (double)(ref_w - 1U);
		if (cy < 0.0)
			cy = 0.0;
		else if (cy > (double)(ref_h - 1U))
			cy = (double)(ref_h - 1U);
	}

	x0 = (int)floor(cx);
	y0 = (int)floor(cy);
	fx = cx - (double)x0;
	fy = cy - (double)y0;

	x1 = (fx > 0.0) ? x0 + 1 : x0;
	y1 = (fy > 0.0) ? y0 + 1 : y0;

	if (x0 < 0 || y0 < 0 || x1 >= (int)ref_w || y1 >= (int)ref_h)
		return false;

	if (!rt_band_get_pixel(ref_band, x0, y0, &v00, &nd) || nd || !isfinite(v00))
		return false;

	if (fx > 0.0)
	{
		if (!rt_band_get_pixel(ref_band, x1, y0, &v10, &nd) || nd || !isfinite(v10))
			return false;
	}
	if (fy > 0.0)
	{
		if (!rt_band_get_pixel(ref_band, x0, y1, &v01, &nd) || nd || !isfinite(v01))
			return false;
	}
	if (fx > 0.0 && fy > 0.0)
	{
		if (!rt_band_get_pixel(ref_band, x1, y1, &v11, &nd) || nd || !isfinite(v11))
			return false;
	}

	/* The clamped interpolation below is always finite for finite neighbors. */
	if (!val_out)
		return true;

	{
		double scale = fmax(fmax(fabs(v00), fabs(v10)), fmax(fabs(v01), fabs(v11)));
		if (scale == 0.0)
			*val_out = 0.0;
		else
		{
			double s = (1.0 - fx) * (1.0 - fy) * (v00 / scale) + fx * (1.0 - fy) * (v10 / scale) +
				   (1.0 - fx) * fy * (v01 / scale) + fx * fy * (v11 / scale);
			if (s > 1.0)
				s = 1.0;
			else if (s < -1.0)
				s = -1.0;
			*val_out = s * scale;
		}
	}
	return isfinite(*val_out);
}

static bool
_rt_radnorm_overlap_pixel(rt_band src_band,
			  rt_band ref_band,
			  uint16_t ref_w,
			  uint16_t ref_h,
			  const double gt_rast[6],
			  const double igt_ref[6],
			  bool aligned_grid,
			  const int32_t grid_offset[2],
			  uint32_t x,
			  uint32_t y,
			  double *xv_out,
			  double *yv_out)
{
	double sx;
	double sy;
	double wx;
	double wy;
	double rx;
	double ry;
	double xv = 0.0;
	double yv = 0.0;
	bool nd = false;

	if (!rt_band_get_pixel(src_band, (int)x, (int)y, &xv, &nd) || nd || !isfinite(xv))
		return false;
	if (xv_out)
		*xv_out = xv;

	/* Exact rational grid offsets bypass world-coordinate round trips on aligned tiles. */
	if (aligned_grid)
	{
		int64_t rxi = (int64_t)x + (int64_t)grid_offset[0];
		int64_t ryi = (int64_t)y + (int64_t)grid_offset[1];
		if (rxi < 0 || ryi < 0 || rxi >= (int64_t)ref_w || ryi >= (int64_t)ref_h)
			return false;
		if (!rt_band_get_pixel(ref_band, (int)rxi, (int)ryi, &yv, &nd) || nd || !isfinite(yv))
			return false;
		if (yv_out)
			*yv_out = yv;
		return true;
	}

	sx = (double)x + 0.5;
	sy = (double)y + 0.5;
	wx = gt_rast[0] + sx * gt_rast[1] + sy * gt_rast[2];
	wy = gt_rast[3] + sx * gt_rast[4] + sy * gt_rast[5];
	if (!isfinite(wx) || !isfinite(wy))
		return false;

	rx = igt_ref[0] + wx * igt_ref[1] + wy * igt_ref[2];
	ry = igt_ref[3] + wx * igt_ref[4] + wy * igt_ref[5];
	return _rt_radnorm_sample_bilinear(ref_band, ref_w, ref_h, rx, ry, yv_out);
}

/*
 * Collect up to RT_RADNORM_MAX_SAMPLES valid overlap pairs using deterministic
 * strided subsampling when the total valid overlap exceeds the cap.
 */
static bool
_rt_radnorm_collect_samples(rt_band src_band,
			    rt_band ref_band,
			    uint16_t src_w,
			    uint16_t src_h,
			    uint16_t ref_w,
			    uint16_t ref_h,
			    const double gt_rast[6],
			    const double igt_ref[6],
			    bool aligned_grid,
			    const int32_t grid_offset[2],
			    double **xs_out,
			    double **ys_out,
			    size_t *n_out)
{
	uint64_t total_cells = (uint64_t)src_w * (uint64_t)src_h;
	uint64_t valid_total = 0;
	uint64_t stride = 1;
	uint64_t seen = 0;
	size_t cap;
	size_t n = 0;
	double *xs = NULL;
	double *ys = NULL;
	uint32_t y;
	uint32_t x;

	*xs_out = NULL;
	*ys_out = NULL;
	*n_out = 0;

	if (total_cells == 0 || rt_band_get_isnodata_flag(src_band) || rt_band_get_isnodata_flag(ref_band))
		return true;

	if (total_cells > (uint64_t)RT_RADNORM_MAX_SAMPLES)
	{
		for (y = 0; y < src_h; y++)
		{
			LW_ON_INTERRUPT(return false);
			for (x = 0; x < src_w; x++)
			{
				if (_rt_radnorm_overlap_pixel(src_band,
							      ref_band,
							      ref_w,
							      ref_h,
							      gt_rast,
							      igt_ref,
							      aligned_grid,
							      grid_offset,
							      x,
							      y,
							      NULL,
							      NULL))
					valid_total++;
			}
		}
		if (valid_total == 0)
			return true;
		if (valid_total > (uint64_t)RT_RADNORM_MAX_SAMPLES)
		{
			stride = (valid_total + (uint64_t)RT_RADNORM_MAX_SAMPLES - 1U) /
				 (uint64_t)RT_RADNORM_MAX_SAMPLES;
			cap = (size_t)((valid_total + stride - 1U) / stride);
		}
		else
		{
			cap = (size_t)valid_total;
		}
	}
	else
	{
		cap = (size_t)total_cells;
	}

	if (!_rt_radnorm_alloc_doubles(cap, &xs) || !_rt_radnorm_alloc_doubles(cap, &ys))
	{
		if (xs)
			rtdealloc(xs);
		if (ys)
			rtdealloc(ys);
		return false;
	}

	for (y = 0; y < src_h && n < cap; y++)
	{
		LW_ON_INTERRUPT(rtdealloc(xs); rtdealloc(ys); return false);
		for (x = 0; x < src_w && n < cap; x++)
		{
			double xv = 0.0;
			double yv = 0.0;
			bool take = (seen == n * stride);

			/* With full overlap the count pass already validated every skipped pixel. */
			if (!take && valid_total == total_cells)
			{
				seen++;
				continue;
			}
			if (!_rt_radnorm_overlap_pixel(src_band,
						       ref_band,
						       ref_w,
						       ref_h,
						       gt_rast,
						       igt_ref,
						       aligned_grid,
						       grid_offset,
						       x,
						       y,
						       take ? &xv : NULL,
						       take ? &yv : NULL))
				continue;

			if (take)
			{
				xs[n] = xv;
				ys[n] = yv;
				n++;
			}
			seen++;
		}
	}

	if (n == 0)
	{
		rtdealloc(xs);
		rtdealloc(ys);
		return true;
	}

	*xs_out = xs;
	*ys_out = ys;
	*n_out = n;
	return true;
}

static bool
_rt_radnorm_fit_mean_std(rt_band src_band,
			 rt_band ref_band,
			 uint16_t src_w,
			 uint16_t src_h,
			 uint16_t ref_w,
			 uint16_t ref_h,
			 const double gt_rast[6],
			 const double igt_ref[6],
			 bool aligned_grid,
			 const int32_t grid_offset[2],
			 rt_radnorm_model *model)
{
	uint64_t count = 0;
	double max_abs_x = 0.0;
	double max_abs_y = 0.0;
	double sx;
	double sy;
	double smx = 0.0;
	double smy = 0.0;
	double sm2x = 0.0;
	double sm2y = 0.0;
	double sstd_x;
	double sstd_y;
	double eps_sstd;
	uint32_t y;
	uint32_t x;

	if (src_w == 0U || src_h == 0U || rt_band_get_isnodata_flag(src_band) || rt_band_get_isnodata_flag(ref_band))
	{
		model->identity = true;
		return true;
	}

	/* Pass 1: count valid overlap and find max magnitudes so Welford never overflows. */
	for (y = 0; y < src_h; y++)
	{
		LW_ON_INTERRUPT(return false);
		for (x = 0; x < src_w; x++)
		{
			double xv = 0.0;
			double yv = 0.0;
			if (!_rt_radnorm_overlap_pixel(src_band,
						       ref_band,
						       ref_w,
						       ref_h,
						       gt_rast,
						       igt_ref,
						       aligned_grid,
						       grid_offset,
						       x,
						       y,
						       &xv,
						       &yv))
				continue;

			count++;
			if (fabs(xv) > max_abs_x)
				max_abs_x = fabs(xv);
			if (fabs(yv) > max_abs_y)
				max_abs_y = fabs(yv);
		}
	}

	if (count == 0)
	{
		model->identity = true;
		return true;
	}

	sx = (max_abs_x > 0.0) ? max_abs_x : 1.0;
	sy = (max_abs_y > 0.0) ? max_abs_y : 1.0;

	/* Pass 2: Welford mean/variance in normalized [-1, 1] units. */
	count = 0;
	for (y = 0; y < src_h; y++)
	{
		LW_ON_INTERRUPT(return false);
		for (x = 0; x < src_w; x++)
		{
			double xv = 0.0;
			double yv = 0.0;
			double nx;
			double ny;
			double dx;
			double dy;

			if (!_rt_radnorm_overlap_pixel(src_band,
						       ref_band,
						       ref_w,
						       ref_h,
						       gt_rast,
						       igt_ref,
						       aligned_grid,
						       grid_offset,
						       x,
						       y,
						       &xv,
						       &yv))
				continue;

			count++;
			nx = xv / sx;
			ny = yv / sy;
			dx = nx - smx;
			smx += dx / (double)count;
			sm2x += dx * (nx - smx);
			dy = ny - smy;
			smy += dy / (double)count;
			sm2y += dy * (ny - smy);
		}
	}

	model->identity = false;
	model->x0 = smx * sx;
	model->y0 = smy * sy;
	model->sx = sx;
	model->sy = sy;
	sstd_x = sqrt(fmax(0.0, sm2x / (double)count));
	sstd_y = sqrt(fmax(0.0, sm2y / (double)count));
	eps_sstd = 1e-9 * fmax(1.0 / sx, fabs(smx));

	if (count < 2U || !isfinite(sstd_x) || sstd_x <= eps_sstd || !isfinite(sstd_y))
	{
		model->shift_only = true;
		model->slope = 1.0;
	}
	else
	{
		model->shift_only = false;
		model->slope = sstd_y / sstd_x;
		if (!isfinite(model->slope))
		{
			model->shift_only = true;
			model->slope = 1.0;
		}
		else
		{
			double g = model->slope * (sy / sx);
			if (isfinite(g) && g != 0.0)
			{
				model->has_direct_affine = true;
				model->gain = g;
				model->offset = model->y0;
			}
		}
	}

	return true;
}

static bool
_rt_radnorm_weighted_rma(const double *nx,
			 const double *ny,
			 size_t n,
			 bool weighted,
			 double a,
			 double c,
			 double delta,
			 double *a_out,
			 double *c_out)
{
	double sw = 0.0;
	double wx = 0.0;
	double wy = 0.0;
	double wsxx = 0.0;
	double wsyy = 0.0;
	double wsxy = 0.0;
	size_t i;

	for (i = 0; i < n; i++)
	{
		double w = 1.0;
		double prev_sw;
		double ratio;
		double dx;
		double dy;

		if (weighted)
		{
			double r = fabs(ny[i] - (a * nx[i] + c));
			if (r > delta)
			{
				/*
				 * Squared Huber weights keep w_i * (x_i - mu_x)^2 and
				 * w_i * (y_i - mu_y)^2 strictly bounded for gross outliers.
				 */
				double t = delta / r;
				w = t * t;
			}
		}
		if (w <= 0.0)
			continue;

		prev_sw = sw;
		sw += w;
		if (sw <= 0.0)
			continue;
		ratio = w / sw;
		dx = nx[i] - wx;
		dy = ny[i] - wy;
		wx += dx * ratio;
		wy += dy * ratio;
		wsxx += prev_sw * ratio * dx * dx;
		wsyy += prev_sw * ratio * dy * dy;
		wsxy += prev_sw * ratio * dx * dy;
	}

	if (sw <= 0.0 || !isfinite(wsxx) || !isfinite(wsyy) || !isfinite(wsxy) || wsxy <= 0.0 ||
	    (wsxx / sw) <= 1e-18 * wx * wx || (wsyy / sw) <= 1e-18 * wy * wy)
		return false;

	*a_out = sqrt(wsyy / wsxx);
	*c_out = wy - (*a_out) * wx;
	return isfinite(*a_out) && isfinite(*c_out) && *a_out > 0.0;
}

static bool
_rt_radnorm_linear_model(const double *xs,
			 const double *ys,
			 size_t n,
			 double *nx,
			 double *ny,
			 double *scratch,
			 rt_radnorm_model *model)
{
	double max_abs_x = 0.0;
	double max_abs_y = 0.0;
	double sx;
	double sy;
	double nmed_x = 0.0;
	double nmed_y = 0.0;
	double mad_x = 0.0;
	double mad_y = 0.0;
	double y_scale;
	double a = -1.0;
	double c = 0.0;

	for (size_t i = 0; i < n; i++)
	{
		if (fabs(xs[i]) > max_abs_x)
			max_abs_x = fabs(xs[i]);
		if (fabs(ys[i]) > max_abs_y)
			max_abs_y = fabs(ys[i]);
	}

	sx = (max_abs_x > 0.0) ? max_abs_x : 1.0;
	sy = (max_abs_y > 0.0) ? max_abs_y : 1.0;

	/* Normalize inputs into [-1, 1] so Welford sums and IRLS cannot overflow/underflow. */
	for (size_t i = 0; i < n; i++)
	{
		nx[i] = xs[i] / sx;
		ny[i] = ys[i] / sy;
	}

	if (!rt_radnorm_median_mad(nx, n, scratch, &nmed_x, &mad_x) ||
	    !rt_radnorm_median_mad(ny, n, scratch, &nmed_y, &mad_y))
		return false;

	y_scale = fmax(mad_y, fabs(nmed_y));
	if (y_scale <= 0.0)
		y_scale = 1.0;

	/*
	 * Initialize robust bounded-weight Reduced Major Axis (RMA) from median
	 * and positive MAD ratio. When either MAD vanishes (e.g. tied exact line),
	 * fall back directly to unweighted RMA.
	 */
	if (mad_x > 1e-12 * fabs(nmed_x) && mad_y > 1e-12 * fabs(nmed_y) && isfinite(mad_y / mad_x) &&
	    isfinite(nmed_y - (mad_y / mad_x) * nmed_x))
	{
		a = mad_y / mad_x;
		c = nmed_y - a * nmed_x;

		for (uint32_t iter = 0; iter < RT_RADNORM_HUBER_MAX_ITERS; iter++)
		{
			double mad_r;
			double max_r = 0.0;
			double sigma;
			double delta;
			double new_a = 0.0;
			double new_c = 0.0;
			double da;
			double dc;

			LW_ON_INTERRUPT(return false);

			for (size_t i = 0; i < n; i++)
			{
				double r = fabs(ny[i] - (a * nx[i] + c));
				scratch[i] = r;
				if (r > max_r)
					max_r = r;
			}
			if (max_r <= 1e-12 * y_scale)
				break;

			/* Zero-centered residual scale 1.4826 * median(|r|) is standard in Huber IRLS. */
			if (!_rt_radnorm_median(scratch, n, &mad_r))
				return false;
			sigma = RT_RADNORM_MAD_SCALE * mad_r;
			if (!isfinite(sigma) || sigma <= 0.0)
				sigma = 1e-9 * y_scale;
			delta = RT_RADNORM_HUBER_K * sigma;

			if (!_rt_radnorm_weighted_rma(nx, ny, n, true, a, c, delta, &new_a, &new_c))
			{
				a = -1.0;
				break;
			}

			da = fabs(new_a - a);
			dc = fabs(new_c - c);
			a = new_a;
			c = new_c;

			/* Scale-invariant convergence check (gross outliers can make normalized a << 1). */
			if (da <= 1e-7 * fabs(a) && dc <= 1e-7 * fmax(fabs(c), y_scale))
				break;
		}
	}
	else if (!_rt_radnorm_weighted_rma(nx, ny, n, false, 0.0, 0.0, 0.0, &a, &c))
	{
		a = -1.0;
	}

	/* Only the shift fallback needs medians in the original units. */
	if (!isfinite(a) || !isfinite(c) || a <= 0.0)
	{
		model->shift_only = true;
		if (!rt_radnorm_median_mad(xs, n, scratch, &model->x0, NULL) ||
		    !rt_radnorm_median_mad(ys, n, scratch, &model->y0, NULL))
			return false;
	}
	else
	{
		double g = a * (sy / sx);
		double off = c * sy;
		model->shift_only = false;
		model->sx = sx;
		model->sy = sy;
		model->slope = a;
		model->intercept = c;
		if (isfinite(g) && g != 0.0 && isfinite(off))
		{
			model->x0 = 0.0;
			model->y0 = off;
			model->gain = g;
			model->has_direct_affine = true;
		}
	}
	return true;
}

static bool
_rt_radnorm_fit_linear(const double *xs, const double *ys, size_t n, rt_radnorm_model *model)
{
	double *nx = NULL;
	double *ny = NULL;
	double *scratch = NULL;
	bool ok;

	if (n == 0)
	{
		model->identity = true;
		return true;
	}

	model->identity = false;

	if (n == 1)
	{
		LW_ON_INTERRUPT(return false);
		model->shift_only = true;
		model->x0 = xs[0];
		model->y0 = ys[0];
		return true;
	}

	ok = _rt_radnorm_alloc_doubles(n, &nx) && _rt_radnorm_alloc_doubles(n, &ny) &&
	     _rt_radnorm_alloc_doubles(n, &scratch) && _rt_radnorm_linear_model(xs, ys, n, nx, ny, scratch, model);

	if (nx)
		rtdealloc(nx);
	if (ny)
		rtdealloc(ny);
	if (scratch)
		rtdealloc(scratch);
	return ok;
}

static bool
_rt_radnorm_fit_histogram(const double *xs, const double *ys, size_t n, rt_radnorm_model *model)
{
	double *x_sorted = NULL;
	double *y_sorted = NULL;

	if (n == 0)
	{
		model->identity = true;
		return true;
	}

	if (!_rt_radnorm_alloc_doubles(n, &x_sorted) || !_rt_radnorm_alloc_doubles(n, &y_sorted))
	{
		if (x_sorted)
			rtdealloc(x_sorted);
		if (y_sorted)
			rtdealloc(y_sorted);
		return false;
	}

	memcpy(x_sorted, xs, n * sizeof(double));
	memcpy(y_sorted, ys, n * sizeof(double));
	qsort(x_sorted, n, sizeof(double), _rt_radnorm_cmp_double);
	LW_ON_INTERRUPT(rtdealloc(x_sorted); rtdealloc(y_sorted); return false);
	qsort(y_sorted, n, sizeof(double), _rt_radnorm_cmp_double);
	LW_ON_INTERRUPT(rtdealloc(x_sorted); rtdealloc(y_sorted); return false);

	model->identity = false;
	model->x_sorted = x_sorted;
	model->y_sorted = y_sorted;
	model->n = n;
	return true;
}

static double
_rt_radnorm_eval_histogram(const rt_radnorm_model *model, double v)
{
	const double *xs = model->x_sorted;
	const double *ys = model->y_sorted;
	size_t n = model->n;
	size_t lo = 0;
	size_t hi = n;
	size_t mid;
	size_t idx;
	double pos;
	double frac;

	if (n == 1U)
		return ys[0];

	if (v < xs[0])
		return ys[0];
	if (v > xs[n - 1U])
		return ys[n - 1U];

	/* Lower bound: first index where xs[lo] >= v. */
	while (lo < hi)
	{
		mid = lo + ((hi - lo) >> 1U);
		if (xs[mid] < v)
			lo = mid + 1U;
		else
			hi = mid;
	}

	if (xs[lo] == v)
	{
		/* Upper bound minus one: last index where xs[ub - 1] == v. */
		size_t ub_lo = lo + 1U;
		size_t ub_hi = n;
		while (ub_lo < ub_hi)
		{
			mid = ub_lo + ((ub_hi - ub_lo) >> 1U);
			if (xs[mid] <= v)
				ub_lo = mid + 1U;
			else
				ub_hi = mid;
		}
		pos = 0.5 * ((double)lo + (double)(ub_lo - 1U));
	}
	else
	{
		size_t k0 = lo - 1U;
		double span = xs[lo] - xs[k0];
		double t;

		/* Scale by 0.5 when subtracting extreme finite doubles would overflow. */
		if (!isfinite(span) || span <= 0.0)
		{
			double h0 = 0.5 * xs[k0];
			double h1 = 0.5 * xs[lo];
			double hspan = h1 - h0;
			t = (isfinite(hspan) && hspan > 0.0) ? ((0.5 * v - h0) / hspan) : 0.0;
		}
		else
		{
			double diff = v - xs[k0];
			t = isfinite(diff) ? (diff / span) : ((0.5 * v - 0.5 * xs[k0]) / (0.5 * span));
		}
		if (!isfinite(t) || t < 0.0)
			t = 0.0;
		else if (t > 1.0)
			t = 1.0;
		pos = (double)k0 + t;
	}

	if (!isfinite(pos) || pos <= 0.0)
		return ys[0];
	if (pos >= (double)(n - 1U))
		return ys[n - 1U];

	idx = (size_t)floor(pos);
	if (idx >= n - 1U)
		return ys[n - 1U];
	frac = pos - (double)idx;
	/* Convex combination avoids overflow when ys[idx + 1] - ys[idx] exceeds DBL_MAX. */
	return (1.0 - frac) * ys[idx] + frac * ys[idx + 1U];
}

static double
_rt_radnorm_eval(const rt_radnorm_model *model, double v)
{
	double vn;
	double res;

	switch (model->method)
	{
	case RT_RADNORM_LINEAR:
		if (model->shift_only)
			return (model->x0 == model->y0) ? v : ((v - model->x0) + model->y0);
		vn = v / model->sx;
		if (isfinite(vn))
		{
			res = (model->slope * vn + model->intercept) * model->sy;
			if (isfinite(res))
				return res;
		}
		if (model->has_direct_affine)
		{
			double p = v * model->gain;
			if (isfinite(p))
				return p + model->y0;
		}
		return (model->slope * vn + model->intercept) * model->sy;
	case RT_RADNORM_MEAN_STD:
		if (model->shift_only)
			return (model->x0 == model->y0) ? v : ((v - model->x0) + model->y0);
		vn = v / model->sx;
		if (isfinite(vn))
		{
			res = ((vn - model->x0 / model->sx) * model->slope + model->y0 / model->sy) * model->sy;
			if (isfinite(res))
				return res;
		}
		if (model->has_direct_affine)
		{
			double dx = v - model->x0;
			double p = isfinite(dx) ? (dx * model->gain) : (v * model->gain);
			if (isfinite(p))
				return isfinite(dx) ? (p + model->y0) : ((p - model->x0 * model->gain) + model->y0);
		}
		return ((vn - model->x0 / model->sx) * model->slope + model->y0 / model->sy) * model->sy;
	case RT_RADNORM_HISTOGRAM:
		return _rt_radnorm_eval_histogram(model, v);
	}
	return v;
}

static void
_rt_radnorm_int_bounds(rt_pixtype pt, int64_t *min_out, int64_t *max_out)
{
	switch (pt)
	{
	case PT_8BSI:
		*min_out = SCHAR_MIN;
		*max_out = SCHAR_MAX;
		break;
	case PT_8BUI:
		*min_out = 0;
		*max_out = UCHAR_MAX;
		break;
	case PT_16BSI:
		*min_out = SHRT_MIN;
		*max_out = SHRT_MAX;
		break;
	case PT_16BUI:
		*min_out = 0;
		*max_out = USHRT_MAX;
		break;
	case PT_32BSI:
		*min_out = INT_MIN;
		*max_out = INT_MAX;
		break;
	case PT_32BUI:
		*min_out = 0;
		*max_out = UINT_MAX;
		break;
	default:
		*min_out = 0;
		*max_out = 0;
		break;
	}
}

static double
_rt_radnorm_roundtrip_float(rt_pixtype pt, double v)
{
	if (pt == PT_16BF)
	{
		float fv = rt_util_clamp_to_16F(v);
		return (double)rt_util_float16_to_float(rt_util_float_to_float16(fv));
	}
	if (pt == PT_32BF)
		return (double)rt_util_clamp_to_32F(v);
	return v;
}

static double
_rt_radnorm_float_outside_nodata(rt_pixtype pt, double nodata, double nd_c, bool move_down)
{
	double edge;
	double cand;

	if (pt == PT_16BF)
	{
		uint16_t base = rt_util_float_to_float16((float)nd_c);
		uint32_t k;
		for (k = 1U; k <= 8U; k++)
		{
			uint16_t alt;
			int is_neg = (base & 0x8000U) != 0U;
			/* Step strictly away from zero when moving outward along same sign. */
			if ((move_down && is_neg) || (!move_down && !is_neg))
				alt = (uint16_t)(base + k);
			else if ((base & 0x7fffU) >= k)
				alt = (uint16_t)(base - k);
			else
				alt = (uint16_t)((move_down ? 0x8000U : 0x0000U) + (k - (base & 0x7fffU)));

			if ((alt & 0x7c00U) == 0x7c00U)
				continue;
			cand = (double)rt_util_float16_to_float(alt);
			if (isfinite(cand) && !rt_pixtype_compare_clamped_values(pt, cand, nodata))
				return cand;
		}
		return nd_c;
	}

	/*
	 * Place candidate strictly on the nearest non-NODATA side of the FLT_EQ
	 * tolerance band [nd - FLT_EPSILON, nd + FLT_EPSILON] so ordering relative
	 * to every valid neighbor value is preserved.
	 */
	edge = move_down ? (nd_c - (double)FLT_EPSILON) : (nd_c + (double)FLT_EPSILON);
	if (pt == PT_32BF)
	{
		float fe = rt_util_clamp_to_32F(edge);
		/* Keep fe when rounding already placed it strictly outside the FLT_EQ band. */
		float fcand = fe;
		if (!isfinite(fcand) || rt_pixtype_compare_clamped_values(pt, (double)fcand, nodata))
			fcand = move_down ? nextafterf(fe, -FLT_MAX) : nextafterf(fe, FLT_MAX);
		if (!isfinite(fcand) || rt_pixtype_compare_clamped_values(pt, (double)fcand, nodata))
			fcand = move_down ? nextafterf(rt_util_clamp_to_32F(nd_c), -FLT_MAX)
					  : nextafterf(rt_util_clamp_to_32F(nd_c), FLT_MAX);
		if (!isfinite(fcand) || rt_pixtype_compare_clamped_values(pt, (double)fcand, nodata))
			fcand = move_down ? nextafterf(rt_util_clamp_to_32F(nd_c), FLT_MAX)
					  : nextafterf(rt_util_clamp_to_32F(nd_c), -FLT_MAX);
		return (double)fcand;
	}

	cand = edge;
	if (!isfinite(cand) || rt_pixtype_compare_clamped_values(pt, cand, nodata))
		cand = move_down ? nextafter(edge, -DBL_MAX) : nextafter(edge, DBL_MAX);
	if (!isfinite(cand) || rt_pixtype_compare_clamped_values(pt, cand, nodata))
		cand = move_down ? nextafter(nd_c, -DBL_MAX) : nextafter(nd_c, DBL_MAX);
	if (!isfinite(cand) || rt_pixtype_compare_clamped_values(pt, cand, nodata))
		cand = move_down ? nextafter(nd_c, DBL_MAX) : nextafter(nd_c, -DBL_MAX);
	return cand;
}

static double
_rt_radnorm_pack_output(rt_pixtype pt, bool hasnodata, double nodata, double val)
{
	if (isnan(val))
		return val;

	if (pt == PT_16BF || pt == PT_32BF || pt == PT_64BF)
	{
		double dv = isinf(val) ? ((pt == PT_16BF)   ? ((val > 0.0) ? POSTGIS_RT_16F_MAX : -POSTGIS_RT_16F_MAX)
					  : (pt == PT_32BF) ? ((val > 0.0) ? (double)FLT_MAX : -(double)FLT_MAX)
							    : ((val > 0.0) ? DBL_MAX : -DBL_MAX))
				       : _rt_radnorm_roundtrip_float(pt, val);

		/*
		 * PostGIS compares float NODATA (including 64BF) using FLT_EQ (FLT_EPSILON),
		 * and clamps infinite markers on 16BF/32BF. Check candidates after encoding
		 * to the target float width so half-float rounding cannot collide back.
		 */
		if (hasnodata && !isnan(nodata) && rt_pixtype_compare_clamped_values(pt, dv, nodata))
		{
			double nd_c = _rt_radnorm_roundtrip_float(pt, nodata);
			bool move_down = dv < nd_c;
			double cand = _rt_radnorm_float_outside_nodata(pt, nodata, nd_c, move_down);
			if (!isfinite(cand) || rt_pixtype_compare_clamped_values(pt, cand, nodata))
				cand = _rt_radnorm_float_outside_nodata(pt, nodata, nd_c, !move_down);
			dv = cand;
		}
		return dv;
	}

	{
		int64_t imin = 0;
		int64_t imax = 0;
		double dmin;
		double dmax;
		int64_t iv;

		_rt_radnorm_int_bounds(pt, &imin, &imax);
		dmin = (double)imin;
		dmax = (double)imax;

		if (isinf(val))
			iv = (val > 0.0) ? imax : imin;
		else
		{
			double rounded = round(val);
			if (rounded < dmin)
				rounded = dmin;
			else if (rounded > dmax)
				rounded = dmax;
			iv = (int64_t)rounded;
		}

		if (hasnodata && isfinite(nodata) && nodata >= dmin && nodata <= dmax)
		{
			int64_t nd_iv = (int64_t)round(nodata);
			if (iv == nd_iv)
			{
				if (iv < imax && (iv == imin || val >= (double)iv))
					iv += 1;
				else if (iv > imin)
					iv -= 1;
				else
					iv += 1;
			}
		}
		return (double)iv;
	}
}

static bool
_rt_radnorm_apply_band(rt_band src_band, rt_band dst_band, const rt_radnorm_model *model)
{
	uint16_t width = rt_band_get_width(src_band);
	uint16_t height = rt_band_get_height(src_band);
	rt_pixtype pt = rt_band_get_pixtype(dst_band);
	bool hasnodata = rt_band_get_hasnodata_flag(dst_band) != 0;
	double nodata = 0.0;
	uint32_t y;
	uint32_t x;

	if (model->identity)
		return true;

	if (hasnodata)
		rt_band_get_nodata(dst_band, &nodata);

	for (y = 0; y < height; y++)
	{
		LW_ON_INTERRUPT(return false);
		for (x = 0; x < width; x++)
		{
			double xv = 0.0;
			double outv;
			bool nd = false;

			if (!rt_band_get_pixel(src_band, (int)x, (int)y, &xv, &nd) || nd || !isfinite(xv))
				continue;

			outv = _rt_radnorm_eval(model, xv);
			if (isnan(outv))
				continue;

			outv = _rt_radnorm_pack_output(pt, hasnodata, nodata, outv);
			if (!rt_band_set_pixel(dst_band, (int)x, (int)y, outv, NULL))
				return false;
		}
	}

	return true;
}

static bool
_rt_radnorm_normalize_band(rt_band src_band,
			   rt_band dst_band,
			   rt_band ref_band,
			   const double gt_rast[6],
			   const double igt_ref[6],
			   bool aligned_grid,
			   const int32_t grid_offset[2],
			   rt_radnorm_method method)
{
	uint16_t src_w = rt_band_get_width(src_band);
	uint16_t src_h = rt_band_get_height(src_band);
	uint16_t ref_w = rt_band_get_width(ref_band);
	uint16_t ref_h = rt_band_get_height(ref_band);
	rt_radnorm_model model;
	double *xs = NULL;
	double *ys = NULL;
	size_t n = 0;
	bool ok = false;

	memset(&model, 0, sizeof(model));
	model.method = method;
	model.identity = true;

	if (method == RT_RADNORM_MEAN_STD)
	{
		ok = _rt_radnorm_fit_mean_std(
		    src_band, ref_band, src_w, src_h, ref_w, ref_h, gt_rast, igt_ref, aligned_grid, grid_offset, &model);
	}
	else
	{
		if (!_rt_radnorm_collect_samples(src_band,
						 ref_band,
						 src_w,
						 src_h,
						 ref_w,
						 ref_h,
						 gt_rast,
						 igt_ref,
						 aligned_grid,
						 grid_offset,
						 &xs,
						 &ys,
						 &n))
			return false;

		if (method == RT_RADNORM_LINEAR)
			ok = _rt_radnorm_fit_linear(xs, ys, n, &model);
		else if (method == RT_RADNORM_HISTOGRAM)
			ok = _rt_radnorm_fit_histogram(xs, ys, n, &model);

		if (xs)
			rtdealloc(xs);
		if (ys)
			rtdealloc(ys);
	}

	if (ok)
		ok = _rt_radnorm_apply_band(src_band, dst_band, &model);

	_rt_radnorm_model_clear(&model);
	return ok;
}

bool
rt_raster_radiometric_normalize(rt_raster rast,
				rt_raster ref,
				rt_radnorm_method method,
				const int32_t *bands,
				uint32_t nbands,
				rt_raster *out_rast)
{
	uint16_t rast_nbands;
	uint16_t ref_nbands;
	uint16_t max_band;
	uint32_t sel_count = 0;
	int32_t *sel_bands = NULL;
	uint8_t *seen = NULL;
	double gt_rast[6];
	double gt_ref[6];
	double igt_ref[6];
	rt_raster out = NULL;
	uint32_t i;

	if (!rast || !ref || !out_rast)
	{
		rterror("Invalid NULL raster argument");
		return false;
	}
	*out_rast = NULL;

	if (method != RT_RADNORM_LINEAR && method != RT_RADNORM_MEAN_STD && method != RT_RADNORM_HISTOGRAM)
	{
		rterror("Unknown normalization method");
		return false;
	}

	if (rt_raster_get_srid(rast) != rt_raster_get_srid(ref))
	{
		rterror("Rasters must have the same SRID");
		return false;
	}

	rt_raster_get_geotransform_matrix(rast, gt_rast);
	rt_raster_get_geotransform_matrix(ref, gt_ref);

	if (!_rt_radnorm_gt_finite(gt_rast))
	{
		rterror("Input raster geotransform must be finite");
		return false;
	}

	if (!rt_radnorm_invert_geotransform(gt_ref, igt_ref))
	{
		rterror("Reference raster geotransform is not invertible");
		return false;
	}

	rast_nbands = rt_raster_get_num_bands(rast);
	ref_nbands = rt_raster_get_num_bands(ref);
	max_band = (rast_nbands < ref_nbands) ? rast_nbands : ref_nbands;

	if (bands)
	{
		if (nbands == 0U)
		{
			rterror("bands array must not be empty");
			return false;
		}
		sel_count = nbands;
		sel_bands = rtalloc(sizeof(int32_t) * sel_count);
		if (!sel_bands)
		{
			rterror("Out of memory allocating band list");
			return false;
		}
		if (max_band > 0U)
		{
			seen = rtalloc(max_band);
			if (!seen)
			{
				rtdealloc(sel_bands);
				rterror("Out of memory allocating band mask");
				return false;
			}
			memset(seen, 0, max_band);
		}
		for (i = 0; i < sel_count; i++)
		{
			int32_t b = bands[i];
			if (b < 1 || b > (int32_t)max_band)
			{
				if (seen)
					rtdealloc(seen);
				rtdealloc(sel_bands);
				rterror("Band index %d is out of range (1..%u)", b, max_band);
				return false;
			}
			if (seen[b - 1])
			{
				rtdealloc(seen);
				rtdealloc(sel_bands);
				rterror("Duplicate band index %d in bands array", b);
				return false;
			}
			seen[b - 1] = 1U;
			sel_bands[i] = b;
		}
		if (seen)
			rtdealloc(seen);
	}
	else if (max_band > 0U)
	{
		sel_count = max_band;
		sel_bands = rtalloc(sizeof(int32_t) * sel_count);
		if (!sel_bands)
		{
			rterror("Out of memory allocating band list");
			return false;
		}
		for (i = 0; i < sel_count; i++)
			sel_bands[i] = (int32_t)(i + 1U);
	}

	/* Validate selected bands before cloning or touching pixel data. */
	for (i = 0; i < sel_count; i++)
	{
		int32_t b = sel_bands[i];
		rt_band src_band = rt_raster_get_band(rast, b - 1);
		rt_band ref_band = rt_raster_get_band(ref, b - 1);
		rt_pixtype src_pt;
		rt_pixtype ref_pt;

		if (!src_band || !ref_band)
		{
			rtdealloc(sel_bands);
			rterror("Could not access band %d", b);
			return false;
		}
		if (rt_band_is_offline(src_band) || rt_band_is_offline(ref_band))
		{
			rtdealloc(sel_bands);
			rterror("Offline (out-db) bands are not supported on band %d", b);
			return false;
		}
		src_pt = rt_band_get_pixtype(src_band);
		ref_pt = rt_band_get_pixtype(ref_band);
		if (!rt_radnorm_is_supported_pixtype(src_pt) || !rt_radnorm_is_supported_pixtype(ref_pt))
		{
			rtdealloc(sel_bands);
			rterror("Unsupported pixel type on band %d", b);
			return false;
		}
	}

	out = rt_raster_clone(rast, rast_nbands > 0U ? 1U : 0U);
	if (!out)
	{
		if (sel_bands)
			rtdealloc(sel_bands);
		return false;
	}

	{
		int32_t grid_offset[2] = {0, 0};
		bool aligned_grid = rt_raster_copy_grid_offset(ref, rast, grid_offset);

		for (i = 0; i < sel_count; i++)
		{
			int32_t b = sel_bands[i];
			rt_band src_band = rt_raster_get_band(rast, b - 1);
			rt_band dst_band = rt_raster_get_band(out, b - 1);
			rt_band ref_band = rt_raster_get_band(ref, b - 1);

			if (!_rt_radnorm_normalize_band(
				src_band, dst_band, ref_band, gt_rast, igt_ref, aligned_grid, grid_offset, method))
			{
				rt_raster_destroy_with_bands(out);
				rtdealloc(sel_bands);
				return false;
			}
		}
	}

	if (sel_bands)
		rtdealloc(sel_bands);
	*out_rast = out;
	return true;
}

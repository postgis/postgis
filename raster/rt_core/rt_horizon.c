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

#include "librtcore.h"
#include "librtcore_internal.h"

struct _rt_horizon_ray
{
	double step_col;
	double step_row;
	double step_dist;
	double inv_sc;
	double inv_sr;
	uint32_t k_max;
	bool is_int;
};

struct _rt_horizon_ctx
{
	uint16_t width;
	uint16_t height;
	double det;
	double eff_max_dist;
	double bmax;
	bool any_missing;
	bool all_finite;
	double *vals;
	uint8_t *valid;
	double *out_vals;
	uint16_t bw8;
	uint16_t bh8;
	double *blk8;
	uint16_t bw32;
	uint16_t bh32;
	double *blk32;
};

static bool
_rt_horizon_validate_gt(const double gt[6], double *det_out)
{
	double det, scale_mag;

	if (!gt)
		return false;
	if (!isfinite(gt[1]) || !isfinite(gt[2]) || !isfinite(gt[4]) || !isfinite(gt[5]))
		return false;
	if ((gt[1] * gt[1] + gt[4] * gt[4]) == 0.0 || (gt[2] * gt[2] + gt[5] * gt[5]) == 0.0)
		return false;
	det = gt[1] * gt[5] - gt[2] * gt[4];
	scale_mag = fmax(fabs(gt[1] * gt[5]), fabs(gt[2] * gt[4]));
	if (!isfinite(det) || fabs(det) <= 1e-15 * scale_mag)
		return false;
	*det_out = det;
	return true;
}

static void
_rt_horizon_ray_init(const double gt[6],
		     double det,
		     uint16_t width,
		     uint16_t height,
		     double az_deg,
		     double max_distance,
		     struct _rt_horizon_ray *ray)
{
	double az = fmod(az_deg, 360.0);
	double az_rad, ux, uy, dcol, drow, m, steps;
	uint32_t max_grid = (uint32_t)(width > height ? width : height);

	if (az < 0.0)
		az += 360.0;
	az_rad = az * (M_PI / 180.0);

	/* Azimuth is clockwise from North: 0=+Y, 90=+X. */
	ux = sin(az_rad);
	uy = cos(az_rad);
	if (fabs(ux) < 1e-12)
		ux = 0.0;
	if (fabs(uy) < 1e-12)
		uy = 0.0;

	dcol = (gt[5] * ux - gt[2] * uy) / det;
	drow = (-gt[4] * ux + gt[1] * uy) / det;
	m = fmax(fabs(dcol), fabs(drow));

	ray->step_col = dcol / m;
	ray->step_row = drow / m;
	if (fabs(ray->step_col) < 1e-12)
		ray->step_col = 0.0;
	else if (fabs(fabs(ray->step_col) - 1.0) < 1e-12)
		ray->step_col = copysign(1.0, ray->step_col);
	if (fabs(ray->step_row) < 1e-12)
		ray->step_row = 0.0;
	else if (fabs(fabs(ray->step_row) - 1.0) < 1e-12)
		ray->step_row = copysign(1.0, ray->step_row);

	ray->is_int = (ray->step_col == 0.0 || fabs(ray->step_col) == 1.0) &&
		      (ray->step_row == 0.0 || fabs(ray->step_row) == 1.0);
	ray->inv_sc = (ray->step_col != 0.0) ? (1.0 / fabs(ray->step_col)) : INFINITY;
	ray->inv_sr = (ray->step_row != 0.0) ? (1.0 / fabs(ray->step_row)) : INFINITY;

	ray->step_dist = hypot(gt[1] * ray->step_col + gt[2] * ray->step_row,
			       gt[4] * ray->step_col + gt[5] * ray->step_row);

	steps = (ray->step_dist > 0.0) ? (max_distance / ray->step_dist) : 0.0;
	ray->k_max = (!isfinite(steps) || steps >= (double)max_grid)
			 ? max_grid
			 : (steps <= 0.0 ? 0U : (uint32_t)floor(steps));
	if (ray->step_dist > 0.0 && isfinite(max_distance))
	{
		while (ray->k_max < max_grid && (double)(ray->k_max + 1U) * ray->step_dist <= max_distance)
			ray->k_max++;
		while (ray->k_max > 0U && (double)ray->k_max * ray->step_dist > max_distance)
			ray->k_max--;
	}
}

static inline double
_rt_horizon_sample(const struct _rt_horizon_ctx *ctx, double fx, double fy, bool *ok)
{
	uint16_t width = ctx->width, height = ctx->height;
	const double *vals = ctx->vals;
	const uint8_t *valid = ctx->valid;
	uint16_t x0, y0, x1, y1;
	double tx, ty;
	size_t r0, r1;

	if (fx < 0.0)
		fx = 0.0;
	else if (fx > (double)(width - 1U))
		fx = (double)(width - 1U);
	if (fy < 0.0)
		fy = 0.0;
	else if (fy > (double)(height - 1U))
		fy = (double)(height - 1U);

	x0 = (uint16_t)fx;
	y0 = (uint16_t)fy;
	tx = fx - (double)x0;
	ty = fy - (double)y0;

	if (!ctx->any_missing && ctx->all_finite)
	{
		double a, b;

		*ok = true;
		x1 = (tx > 0.0 && x0 + 1U < width) ? (x0 + 1U) : x0;
		y1 = (ty > 0.0 && y0 + 1U < height) ? (y0 + 1U) : y0;
		r0 = (size_t)y0 * width;
		if (x1 == x0 && y1 == y0)
			return vals[r0 + x0];
		r1 = (size_t)y1 * width;
		a = vals[r0 + x0] + tx * (vals[r0 + x1] - vals[r0 + x0]);
		b = vals[r1 + x0] + tx * (vals[r1 + x1] - vals[r1 + x0]);
		return a + ty * (b - a);
	}

	if (tx < 1e-9)
		tx = 0.0;
	else if (tx > 1.0 - 1e-9 && x0 + 1U < width)
	{
		x0++;
		tx = 0.0;
	}
	if (ty < 1e-9)
		ty = 0.0;
	else if (ty > 1.0 - 1e-9 && y0 + 1U < height)
	{
		y0++;
		ty = 0.0;
	}

	x1 = (tx > 0.0 && x0 + 1U < width) ? (x0 + 1U) : x0;
	y1 = (ty > 0.0 && y0 + 1U < height) ? (y0 + 1U) : y0;
	r0 = (size_t)y0 * width;

	if (tx == 0.0 && ty == 0.0)
	{
		size_t idx = r0 + x0;
		*ok = valid[idx] && isfinite(vals[idx]);
		return *ok ? vals[idx] : 0.0;
	}

	r1 = (size_t)y1 * width;
	{
		bool v00 = valid[r0 + x0] && isfinite(vals[r0 + x0]);
		bool v10 = (x1 == x0) ? v00 : (valid[r0 + x1] && isfinite(vals[r0 + x1]));
		bool v01 = (y1 == y0) ? v00 : (valid[r1 + x0] && isfinite(vals[r1 + x0]));
		bool v11 = (x1 == x0) ? v01 : ((y1 == y0) ? v10 : (valid[r1 + x1] && isfinite(vals[r1 + x1])));

		if (v00 && v10 && v01 && v11)
		{
			double a = vals[r0 + x0] + tx * (vals[r0 + x1] - vals[r0 + x0]);
			double b = vals[r1 + x0] + tx * (vals[r1 + x1] - vals[r1 + x0]);
			*ok = true;
			return a + ty * (b - a);
		}
	}

	{
		uint16_t nx = (tx >= 0.5) ? x1 : x0;
		uint16_t ny = (ty >= 0.5) ? y1 : y0;
		size_t nidx = (size_t)ny * width + nx;

		*ok = valid[nidx] && isfinite(vals[nidx]);
		return *ok ? vals[nidx] : 0.0;
	}
}

static inline uint32_t
_rt_axis_exit_steps(double pos, uint32_t block_idx, double step, double inv_step, uint32_t bsize, uint16_t lim)
{
	double s;

	if (step > 0.0)
	{
		double edge = (double)((block_idx + 1U) * bsize);
		double span = (edge > (double)(lim - 1U) ? (double)lim : edge) - pos;
		s = floor(span * inv_step - 1e-9);
		return (s > 0.0) ? (uint32_t)s : 0U;
	}
	if (step < 0.0)
	{
		double edge = (double)(block_idx * bsize);
		s = floor((pos - edge) * inv_step - 1e-9);
		return (s > 0.0) ? (uint32_t)s : 0U;
	}
	return UINT32_MAX;
}

static inline uint32_t
_rt_horizon_tile_exit_steps(double fx, double fy, const struct _rt_horizon_ray *ray, uint32_t shift, uint16_t w, uint16_t h)
{
	uint32_t bx = (uint32_t)fx >> shift;
	uint32_t by = (uint32_t)fy >> shift;
	uint32_t bsize = 1U << shift;
	uint32_t dkx = _rt_axis_exit_steps(fx, bx, ray->step_col, ray->inv_sc, bsize, w);
	uint32_t dky = _rt_axis_exit_steps(fy, by, ray->step_row, ray->inv_sr, bsize, h);
	uint32_t m = dkx < dky ? dkx : dky;

	return m == UINT32_MAX ? 1U : (1U + m);
}

static inline void
_rt_axis_k_limit(uint16_t pos, uint16_t lim, double step, double inv_step, uint32_t *k_limit)
{
	double span_k;

	if (step > 0.0)
		span_k = ((double)(lim - 1U) - (double)pos) * inv_step + 1e-9;
	else if (step < 0.0)
		span_k = (double)pos * inv_step + 1e-9;
	else
		return;

	if (span_k < (double)*k_limit)
		*k_limit = span_k <= 0.0 ? 0U : (uint32_t)floor(span_k);
}

static double
_rt_horizon_march_ray(const struct _rt_horizon_ctx *ctx,
		      uint16_t x,
		      uint16_t y,
		      double z0,
		      double z_factor,
		      const struct _rt_horizon_ray *ray,
		      double stop_tan,
		      double lower_target_tan)
{
	uint16_t width = ctx->width, height = ctx->height;
	uint32_t k_limit = ray->k_max;
	double max_tan = 0.0;
	bool check_bmax = ctx->all_finite && isfinite(ctx->bmax - z0);
	double max_rem_dz = check_bmax ? (ctx->bmax - z0) * z_factor : 0.0;
	double thresh = fmax(max_tan, lower_target_tan);
	bool fast_x = !ctx->any_missing && ctx->all_finite && fabs(ray->step_col) == 1.0 && fabs(ray->step_row) < 1.0;
	bool fast_y = !ctx->any_missing && ctx->all_finite && fabs(ray->step_row) == 1.0 && fabs(ray->step_col) < 1.0;
	int step_ix = ray->step_col > 0.0 ? 1 : -1;
	int step_iy = ray->step_row > 0.0 ? 1 : -1;
	uint32_t k = 1U;

	if (k_limit == 0U || (check_bmax && max_rem_dz <= 0.0))
		return 0.0;

	_rt_axis_k_limit(x, width, ray->step_col, ray->inv_sc, &k_limit);
	_rt_axis_k_limit(y, height, ray->step_row, ray->inv_sr, &k_limit);

	while (k <= k_limit)
	{
		double d = (double)k * ray->step_dist;
		double fx = (double)x + (double)k * ray->step_col;
		double fy = (double)y + (double)k * ray->step_row;
		uint32_t burst = k_limit - k + 1U;

		if (check_bmax && max_rem_dz <= thresh * d * (1.0 - 1e-12) &&
		    (max_tan >= lower_target_tan || max_rem_dz < lower_target_tan * d * (1.0 - 1e-12)))
			break;

		if (ctx->blk8 && fx >= 0.0 && fy >= 0.0)
		{
			uint16_t bx8 = (uint16_t)((uint32_t)fx >> 3);
			uint16_t by8 = (uint16_t)((uint32_t)fy >> 3);

			if (ctx->blk32 && (bx8 >> 2) < ctx->bw32 && (by8 >> 2) < ctx->bh32)
			{
				double bm32 = ctx->blk32[(size_t)(by8 >> 2) * ctx->bw32 + (bx8 >> 2)];
				double rem32 = (bm32 - z0) * z_factor;
				if (!isfinite(bm32) || rem32 <= thresh * d * (1.0 - 1e-12))
				{
					k += _rt_horizon_tile_exit_steps(fx, fy, ray, 5, width, height);
					continue;
				}
			}
			if (bx8 < ctx->bw8 && by8 < ctx->bh8)
			{
				double bm8 = ctx->blk8[(size_t)by8 * ctx->bw8 + bx8];
				double rem8 = (bm8 - z0) * z_factor;
				uint32_t dk = _rt_horizon_tile_exit_steps(fx, fy, ray, 3, width, height);
				if (!isfinite(bm8) || rem8 <= thresh * d * (1.0 - 1e-12))
				{
					k += dk;
					continue;
				}
				if (dk < burst)
					burst = dk;
			}
		}

		for (uint32_t b = 0U; b < burst; b++, k++, d += ray->step_dist, fx += ray->step_col, fy += ray->step_row)
		{
			double z, dz, t;
			bool sample_ok = false;

			if (fast_x)
			{
				uint16_t ix = (uint16_t)((int32_t)x + step_ix * (int32_t)k);
				double cy = fy < 0.0 ? 0.0 : (fy > (double)(height - 1U) ? (double)(height - 1U) : fy);
				uint16_t y0 = (uint16_t)cy;
				double ty = cy - (double)y0;
				size_t p0 = (size_t)y0 * width + ix;

				z = (ty > 0.0 && y0 + 1U < height)
					? (ctx->vals[p0] + ty * (ctx->vals[p0 + width] - ctx->vals[p0]))
					: ctx->vals[p0];
				sample_ok = true;
			}
			else if (fast_y)
			{
				uint16_t iy = (uint16_t)((int32_t)y + step_iy * (int32_t)k);
				double cx = fx < 0.0 ? 0.0 : (fx > (double)(width - 1U) ? (double)(width - 1U) : fx);
				uint16_t x0 = (uint16_t)cx;
				double tx = cx - (double)x0;
				size_t p0 = (size_t)iy * width + x0;

				z = (tx > 0.0 && x0 + 1U < width)
					? (ctx->vals[p0] + tx * (ctx->vals[p0 + 1U] - ctx->vals[p0]))
					: ctx->vals[p0];
				sample_ok = true;
			}
			else
			{
				z = _rt_horizon_sample(ctx, fx, fy, &sample_ok);
			}
			if (!sample_ok)
				continue;

			dz = z - z0;
			if (dz <= 0.0)
				continue;
			if ((dz * z_factor) <= max_tan * d * (1.0 - 1e-12))
				continue;

			t = (dz * z_factor) / d;
			if (t > max_tan)
			{
				max_tan = t;
				if (max_tan > thresh)
					thresh = max_tan;
				if (max_tan >= stop_tan)
					return max_tan;
			}
		}
	}

	return max_tan;
}

static void
_rt_horizon_build_blocks(struct _rt_horizon_ctx *ctx)
{
	uint16_t w = ctx->width, h = ctx->height;

	if (!ctx->all_finite || (w < 16U && h < 16U))
		return;

	ctx->bw8 = (uint16_t)((w + 7U) >> 3);
	ctx->bh8 = (uint16_t)((h + 7U) >> 3);
	ctx->blk8 = rtalloc((size_t)ctx->bw8 * ctx->bh8 * sizeof(double));
	if (!ctx->blk8)
		return;

	for (uint16_t by = 0; by < ctx->bh8; by++)
	{
		uint16_t y0 = (uint16_t)(by << 3);
		uint16_t y1 = (uint16_t)(y0 + 8U < h ? y0 + 8U : h - 1U);

		for (uint16_t bx = 0; bx < ctx->bw8; bx++)
		{
			uint16_t x0 = (uint16_t)(bx << 3);
			uint16_t x1 = (uint16_t)(x0 + 8U < w ? x0 + 8U : w - 1U);
			double bm = -INFINITY;

			for (uint16_t yy = y0; yy <= y1; yy++)
			{
				size_t row = (size_t)yy * w;
				for (uint16_t xx = x0; xx <= x1; xx++)
				{
					size_t idx = row + xx;
					if (ctx->valid[idx] && ctx->vals[idx] > bm)
						bm = ctx->vals[idx];
				}
			}
			ctx->blk8[(size_t)by * ctx->bw8 + bx] = bm;
		}
	}

	if (ctx->bw8 >= 4U || ctx->bh8 >= 4U)
	{
		ctx->bw32 = (uint16_t)((ctx->bw8 + 3U) >> 2);
		ctx->bh32 = (uint16_t)((ctx->bh8 + 3U) >> 2);
		ctx->blk32 = rtalloc((size_t)ctx->bw32 * ctx->bh32 * sizeof(double));
		if (ctx->blk32)
		{
			for (uint16_t by = 0; by < ctx->bh32; by++)
			{
				uint16_t y0 = (uint16_t)(by << 2);
				uint16_t y1 = (uint16_t)(y0 + 3U < ctx->bh8 ? y0 + 3U : ctx->bh8 - 1U);

				for (uint16_t bx = 0; bx < ctx->bw32; bx++)
				{
					uint16_t x0 = (uint16_t)(bx << 2);
					uint16_t x1 = (uint16_t)(x0 + 3U < ctx->bw8 ? x0 + 3U : ctx->bw8 - 1U);
					double bm = -INFINITY;

					for (uint16_t yy = y0; yy <= y1; yy++)
					{
						size_t row = (size_t)yy * ctx->bw8;
						for (uint16_t xx = x0; xx <= x1; xx++)
						{
							double v = ctx->blk8[row + xx];
							if (v > bm)
								bm = v;
						}
					}
					ctx->blk32[(size_t)by * ctx->bw32 + bx] = bm;
				}
			}
		}
	}
}

static void
_rt_horizon_ctx_free(struct _rt_horizon_ctx *ctx)
{
	if (ctx->blk32)
		rtdealloc(ctx->blk32);
	if (ctx->blk8)
		rtdealloc(ctx->blk8);
	if (ctx->out_vals)
		rtdealloc(ctx->out_vals);
	if (ctx->vals)
		rtdealloc(ctx->vals);
	if (ctx->valid)
		rtdealloc(ctx->valid);
	memset(ctx, 0, sizeof(*ctx));
}

static bool
_rt_horizon_prepare(rt_band src,
		    rt_band dst,
		    const double gt[6],
		    const double *max_distance,
		    double scale,
		    bool *nodata_exhausted,
		    struct _rt_horizon_ctx *ctx,
		    bool *done_early_out)
{
	double w, h, d1, d2;
	size_t dbytes = 0;
	bool all_nodata = false;

	memset(ctx, 0, sizeof(*ctx));
	ctx->bmax = -INFINITY;
	ctx->all_finite = true;
	if (nodata_exhausted)
		*nodata_exhausted = false;
	*done_early_out = false;

	if (!src || !dst || rt_band_get_width(src) != rt_band_get_width(dst) ||
	    rt_band_get_height(src) != rt_band_get_height(dst))
	{
		rterror("Invalid source or destination band");
		return false;
	}
	if (!isfinite(scale) || scale <= 0.0)
	{
		rterror("Scale must be finite and greater than zero");
		return false;
	}
	if (max_distance && (!isfinite(*max_distance) || *max_distance <= 0.0))
	{
		rterror("max_distance must be finite and greater than zero");
		return false;
	}

	ctx->width = rt_band_get_width(src);
	ctx->height = rt_band_get_height(src);
	if (ctx->width == 0 || ctx->height == 0)
	{
		*done_early_out = true;
		return true;
	}
	if (!_rt_horizon_validate_gt(gt, &ctx->det))
	{
		rterror("Raster geotransform is singular or has zero pixel size");
		return false;
	}

	w = (double)(ctx->width - 1U);
	h = (double)(ctx->height - 1U);
	d1 = hypot(gt[1] * w + gt[2] * h, gt[4] * w + gt[5] * h);
	d2 = hypot(gt[1] * w - gt[2] * h, gt[4] * w - gt[5] * h);
	ctx->eff_max_dist = max_distance ? *max_distance : fmax(d1, d2);

	if (!rt_band_read_samples(
		src, &ctx->vals, &ctx->valid, &ctx->any_missing, &all_nodata, &ctx->all_finite, NULL, &ctx->bmax))
		return false;

	if (all_nodata)
	{
		*done_early_out = true;
		return rt_band_write_masked(dst, NULL, NULL, ctx->any_missing, true, nodata_exhausted);
	}

	if (!rt_band_data_size(__func__, ctx->width, ctx->height, sizeof(double), SIZE_MAX, &dbytes) ||
	    !(ctx->out_vals = rtalloc(dbytes)))
	{
		_rt_horizon_ctx_free(ctx);
		rterror("Out of memory allocating horizon output buffer");
		return false;
	}

	return true;
}

/* Iterate every downstream integer line along (-dx_up, -dy_up) exactly once. */
typedef void (*_rt_line_fn)(int32_t sx, int32_t sy, int dx_dn, int dy_dn, void *arg);

static bool
_rt_horizon_walk_int_lines(uint16_t width, uint16_t height, const struct _rt_horizon_ray *ray, _rt_line_fn fn, void *arg)
{
	int dx_dn = -(int)lrint(ray->step_col);
	int dy_dn = -(int)lrint(ray->step_row);
	int32_t w = width, h = height;

	if (dx_dn != 0)
	{
		int32_t sx = (dx_dn > 0) ? 0 : (w - 1);
		for (int32_t y = 0; y < h; y++)
		{
			LW_ON_INTERRUPT(return false);
			fn(sx, y, dx_dn, dy_dn, arg);
		}
		if (dy_dn != 0)
		{
			int32_t sy = (dy_dn > 0) ? 0 : (h - 1);
			int32_t x_lo = (dx_dn > 0) ? 1 : 0;
			int32_t x_hi = (dx_dn > 0) ? (w - 1) : (w - 2);
			for (int32_t x = x_lo; x <= x_hi; x++)
			{
				LW_ON_INTERRUPT(return false);
				fn(x, sy, dx_dn, dy_dn, arg);
			}
		}
	}
	else
	{
		int32_t sy = (dy_dn > 0) ? 0 : (h - 1);
		for (int32_t x = 0; x < w; x++)
		{
			LW_ON_INTERRUPT(return false);
			fn(x, sy, 0, dy_dn, arg);
		}
	}
	return true;
}

struct _rt_cs_line_arg
{
	const struct _rt_horizon_ctx *ctx;
	double z_factor;
	double tan_alt;
	double max_bright;
	double step_dist;
	uint32_t k_max;
	double *out_vals;
	uint32_t *dq_k;
	double *dq_z;
};

static void
_rt_cs_int_line_crisp(int32_t x, int32_t y, int dx_dn, int dy_dn, void *varg)
{
	struct _rt_cs_line_arg *a = (struct _rt_cs_line_arg *)varg;
	const struct _rt_horizon_ctx *ctx = a->ctx;
	uint16_t w = ctx->width, h = ctx->height;
	uint32_t head = 0, tail = 0, k = 0;
	double drop = a->step_dist * a->tan_alt;

	while (x >= 0 && x < w && y >= 0 && y < h)
	{
		size_t idx = (size_t)y * w + (size_t)x;

		while (head < tail && k - a->dq_k[head] > a->k_max)
			head++;

		if (!ctx->valid[idx] || !isfinite(ctx->vals[idx]))
		{
			a->out_vals[idx] = 0.0;
		}
		else
		{
			double zs = ctx->vals[idx] * a->z_factor;
			bool shadowed = (head < tail) &&
					((a->dq_z[head] - zs) >= (double)(k - a->dq_k[head]) * drop);

			a->out_vals[idx] = shadowed ? 0.0 : a->max_bright;
			while (tail > head && (a->dq_z[tail - 1U] - zs) <= (double)(k - a->dq_k[tail - 1U]) * drop)
				tail--;
			a->dq_k[tail] = k;
			a->dq_z[tail] = zs;
			tail++;
		}
		x += dx_dn;
		y += dy_dn;
		k++;
	}
}

struct _rt_svf_line_arg
{
	const struct _rt_horizon_ctx *ctx;
	double z_factor;
	double step_dist;
	double inv_dirs;
	double *out_vals;
	double *hs;
	double *hz;
};

static void
_rt_svf_int_line(int32_t x, int32_t y, int dx_dn, int dy_dn, void *varg)
{
	struct _rt_svf_line_arg *a = (struct _rt_svf_line_arg *)varg;
	const struct _rt_horizon_ctx *ctx = a->ctx;
	uint16_t w = ctx->width, h = ctx->height;
	uint32_t top = 0, k = 0;

	while (x >= 0 && x < w && y >= 0 && y < h)
	{
		size_t idx = (size_t)y * w + (size_t)x;

		if (ctx->valid[idx] && isfinite(ctx->vals[idx]))
		{
			double z0 = ctx->vals[idx];
			double sk = (double)k * a->step_dist;
			double max_tan = 0.0;

			if (top > 0U)
			{
				uint32_t lo = 0U, hi = top - 1U;

				while (lo < hi)
				{
					uint32_t mid = lo + (hi - lo) / 2U;
					double m_cur = (a->hz[mid] - z0) / (sk - a->hs[mid]);
					double m_next = (a->hz[mid + 1U] - z0) / (sk - a->hs[mid + 1U]);

					if (m_next >= m_cur)
						lo = mid + 1U;
					else
						hi = mid;
				}
				max_tan = ((a->hz[lo] - z0) * a->z_factor) / (sk - a->hs[lo]);
				if (max_tan > 0.0)
					a->out_vals[idx] += (isfinite(max_tan) ? (max_tan / hypot(1.0, max_tan)) : 1.0) * a->inv_dirs;
			}

			while (top >= 2U)
			{
				double s1 = a->hs[top - 2U], z1 = a->hz[top - 2U];
				double s2 = a->hs[top - 1U], z2 = a->hz[top - 1U];

				if ((z0 - z2) / (sk - s2) >= (z2 - z1) / (s2 - s1))
					top--;
				else
					break;
			}
			a->hs[top] = sk;
			a->hz[top] = z0;
			top++;
		}
		x += dx_dn;
		y += dy_dn;
		k++;
	}
}

static bool
_rt_cs_envelope_prefilter(const struct _rt_horizon_ctx *ctx,
			  const struct _rt_horizon_ray *ray,
			  double z_factor,
			  double lower_target_tan,
			  double stop_tan,
			  double max_bright,
			  double penumbra,
			  double altitude,
			  double *out_vals,
			  uint8_t *resolved)
{
	bool dom_x = fabs(ray->step_col) == 1.0;
	uint16_t main_len = dom_x ? ctx->width : ctx->height;
	uint16_t cross_len = dom_x ? ctx->height : ctx->width;
	int32_t dn = dom_x ? (ray->step_col > 0.0 ? -1 : 1) : (ray->step_row > 0.0 ? -1 : 1);
	double s_lat = dom_x ? (-ray->step_row) : (-ray->step_col);
	int32_t main_start = (dn > 0) ? 0 : (int32_t)main_len - 1;
	double min_r0 = (s_lat > 0.0) ? (-(double)(main_len - 1U) * s_lat) : 0.0;
	double max_r0 = (double)(cross_len - 1U) - ((s_lat < 0.0) ? (double)(main_len - 1U) * s_lat : 0.0);
	int32_t r_min = (int32_t)floor(min_r0) - 1;
	int32_t r_max = (int32_t)ceil(max_r0) + 1;
	double drop_lo = ray->step_dist * lower_target_tan;
	double drop_hi = isfinite(stop_tan) ? (ray->step_dist * stop_tan) : INFINITY;
	bool can_resolve_lit = (lower_target_tan > 0.0) && (penumbra == 0.0 || altitude >= penumbra);
	bool can_resolve_shd = isfinite(stop_tan);
	double eps_scale = fabs(ctx->bmax) * z_factor + 1.0;
	uint32_t *uk_k = rtalloc((size_t)main_len * sizeof(*uk_k));
	double *uk_z = rtalloc((size_t)main_len * sizeof(*uk_z));
	uint32_t *lk_k = can_resolve_shd ? rtalloc((size_t)main_len * sizeof(*lk_k)) : NULL;
	double *lk_z = can_resolve_shd ? rtalloc((size_t)main_len * sizeof(*lk_z)) : NULL;
	bool ok = true;

	if (!uk_k || !uk_z || (can_resolve_shd && (!lk_k || !lk_z)))
	{
		if (uk_k)
			rtdealloc(uk_k);
		if (uk_z)
			rtdealloc(uk_z);
		if (lk_k)
			rtdealloc(lk_k);
		if (lk_z)
			rtdealloc(lk_z);
		return true;
	}

	for (int32_t r = r_min; r <= r_max; r++)
	{
		uint32_t u_head = 0, u_tail = 0;
		uint32_t l_head = 0, l_tail = 0;

		LW_ON_INTERRUPT({
			ok = false;
			break;
		});
		for (uint32_t k = 0; k < main_len; k++)
		{
			int32_t cm = main_start + (int32_t)k * dn;
			double f_c = (double)r + (double)k * s_lat;
			int32_t c0 = (int32_t)floor(f_c);
			int32_t c_target = (int32_t)ceil(f_c);
			int32_t clo = c0 - 1, chi = c0 + 2;
			double z_hi = -INFINITY, z_lo = INFINITY;
			bool has_in = false, touches_oob = (clo < 0 || chi >= (int32_t)cross_len);

			while (u_head < u_tail && k - uk_k[u_head] > ray->k_max)
				u_head++;
			if (can_resolve_shd)
			{
				while (l_head < l_tail && k - lk_k[l_head] > ray->k_max)
					l_head++;
			}

			if (c_target >= 0 && c_target < (int32_t)cross_len)
			{
				double lat_back = (double)c_target - (double)k * s_lat;
				if ((int32_t)floor(lat_back) == r)
				{
					size_t idx = dom_x ? ((size_t)c_target * ctx->width + (size_t)cm)
							   : ((size_t)cm * ctx->width + (size_t)c_target);
					if (!resolved[idx])
					{
						double zs = ctx->vals[idx] * z_factor;
						double eps = 1e-8 * (fabs(zs) + eps_scale);

						if (can_resolve_shd && l_head < l_tail &&
						    (lk_z[l_head] - (double)(k - lk_k[l_head]) * drop_hi) >= zs + eps)
						{
							out_vals[idx] = 0.0;
							resolved[idx] = 1;
						}
						else if (can_resolve_lit &&
							 (u_head == u_tail ||
							  (uk_z[u_head] - (double)(k - uk_k[u_head]) * drop_lo) <
							      zs - eps))
						{
							out_vals[idx] = max_bright;
							resolved[idx] = 1;
						}
					}
				}
			}

			for (int32_t cc = (clo < 0 ? 0 : clo); cc <= (chi >= (int32_t)cross_len ? (int32_t)cross_len - 1 : chi);
			     cc++)
			{
				size_t idx = dom_x ? ((size_t)cc * ctx->width + (size_t)cm)
						   : ((size_t)cm * ctx->width + (size_t)cc);
				double v = ctx->vals[idx] * z_factor;
				if (v > z_hi)
					z_hi = v;
				if (v < z_lo)
					z_lo = v;
				has_in = true;
			}
			if (has_in)
			{
				while (u_tail > u_head &&
				       (uk_z[u_tail - 1U] - z_hi) <= (double)(k - uk_k[u_tail - 1U]) * drop_lo)
					u_tail--;
				uk_k[u_tail] = k;
				uk_z[u_tail] = z_hi;
				u_tail++;

				if (can_resolve_shd && !touches_oob)
				{
					while (l_tail > l_head &&
					       (lk_z[l_tail - 1U] - z_lo) <= (double)(k - lk_k[l_tail - 1U]) * drop_hi)
						l_tail--;
					lk_k[l_tail] = k;
					lk_z[l_tail] = z_lo;
					l_tail++;
				}
			}
		}
	}

	if (lk_z)
		rtdealloc(lk_z);
	if (lk_k)
		rtdealloc(lk_k);
	rtdealloc(uk_z);
	rtdealloc(uk_k);
	return ok;
}

static bool
_rt_cs_run_crisp_int(struct _rt_horizon_ctx *ctx,
		     const struct _rt_horizon_ray *ray,
		     double z_factor,
		     double tan_alt,
		     double max_bright,
		     bool *ran_out)
{
	size_t max_len = (size_t)ctx->width + (size_t)ctx->height;
	uint32_t *dq_k = rtalloc(max_len * sizeof(*dq_k));
	double *dq_z = rtalloc(max_len * sizeof(*dq_z));
	bool walked = true;

	*ran_out = false;
	if (dq_k && dq_z)
	{
		struct _rt_cs_line_arg arg = {
		    ctx, z_factor, tan_alt, max_bright, ray->step_dist, ray->k_max, ctx->out_vals, dq_k, dq_z};
		walked = _rt_horizon_walk_int_lines(ctx->width, ctx->height, ray, _rt_cs_int_line_crisp, &arg);
		*ran_out = true;
	}
	if (dq_k)
		rtdealloc(dq_k);
	if (dq_z)
		rtdealloc(dq_z);
	return walked;
}

static bool
_rt_cs_run_raymarch(struct _rt_horizon_ctx *ctx,
		    const struct _rt_horizon_ray *ray,
		    double z_factor,
		    double tan_alt,
		    double stop_tan,
		    double lower_target_tan,
		    double max_bright,
		    double penumbra,
		    double altitude)
{
	uint8_t *resolved = NULL;

	if (!ray->is_int && !ctx->any_missing && ctx->all_finite && isfinite(z_factor) && ray->k_max > 8U &&
	    ctx->width >= 16U && ctx->height >= 16U && fabs(ctx->bmax) * z_factor < 1e100 &&
	    (fabs(ray->step_col) == 1.0 || fabs(ray->step_row) == 1.0) &&
	    (!isfinite(stop_tan) || ray->step_dist * stop_tan < 1e100))
	{
		size_t ncells = (size_t)ctx->width * ctx->height;
		resolved = rtalloc(ncells);
		if (resolved)
		{
			memset(resolved, 0, ncells);
			if (!_rt_cs_envelope_prefilter(ctx,
						       ray,
						       z_factor,
						       lower_target_tan,
						       stop_tan,
						       max_bright,
						       penumbra,
						       altitude,
						       ctx->out_vals,
						       resolved))
			{
				rtdealloc(resolved);
				return false;
			}
		}
	}

	_rt_horizon_build_blocks(ctx);

	for (uint16_t y = 0; y < ctx->height; y++)
	{
		LW_ON_INTERRUPT(if (resolved) rtdealloc(resolved); return false);
		for (uint16_t x = 0; x < ctx->width; x++)
		{
			size_t idx = (size_t)y * ctx->width + x;
			double z0 = ctx->vals[idx];
			double max_tan;

			if (resolved && resolved[idx])
				continue;
			if (!ctx->valid[idx] || !isfinite(z0))
			{
				ctx->out_vals[idx] = 0.0;
				continue;
			}
			max_tan = _rt_horizon_march_ray(ctx, x, y, z0, z_factor, ray, stop_tan, lower_target_tan);
			if (penumbra == 0.0)
			{
				ctx->out_vals[idx] = (max_tan >= tan_alt) ? 0.0 : max_bright;
			}
			else if (max_tan >= stop_tan)
			{
				ctx->out_vals[idx] = 0.0;
			}
			else if (lower_target_tan > 0.0 && max_tan <= lower_target_tan && altitude >= penumbra)
			{
				ctx->out_vals[idx] = max_bright;
			}
			else
			{
				double hor_deg = atan(max_tan) * (180.0 / M_PI);
				double u = (altitude - (hor_deg - penumbra)) / (2.0 * penumbra);

				if (u <= 0.0)
					ctx->out_vals[idx] = 0.0;
				else if (u >= 1.0)
					ctx->out_vals[idx] = max_bright;
				else
					ctx->out_vals[idx] = max_bright * (u * u * (3.0 - 2.0 * u));
			}
		}
	}

	if (resolved)
		rtdealloc(resolved);
	return true;
}

static bool
_rt_svf_run_int_hull(struct _rt_horizon_ctx *ctx,
		     const struct _rt_horizon_ray *rays,
		     int32_t directions,
		     double z_factor,
		     double inv_dirs,
		     bool *ran_out)
{
	size_t max_len = (size_t)ctx->width + (size_t)ctx->height;
	double *hs = rtalloc(max_len * sizeof(*hs));
	double *hz = rtalloc(max_len * sizeof(*hz));
	bool ok = true;

	*ran_out = false;
	if (hs && hz)
	{
		*ran_out = true;
		for (int32_t i = 0; i < directions; i++)
		{
			struct _rt_svf_line_arg arg = {
			    ctx, z_factor, rays[i].step_dist, inv_dirs, ctx->out_vals, hs, hz};
			if (!rays[i].is_int)
				continue;
			if (!_rt_horizon_walk_int_lines(ctx->width, ctx->height, &rays[i], _rt_svf_int_line, &arg))
			{
				ok = false;
				break;
			}
		}
	}
	if (hz)
		rtdealloc(hz);
	if (hs)
		rtdealloc(hs);
	return ok;
}

static bool
_rt_svf_run_raymarch(struct _rt_horizon_ctx *ctx,
		     const struct _rt_horizon_ray *rays,
		     int32_t directions,
		     double z_factor,
		     double inv_dirs,
		     bool skip_int)
{
	_rt_horizon_build_blocks(ctx);
	for (uint16_t y = 0; y < ctx->height; y++)
	{
		LW_ON_INTERRUPT(return false);
		for (uint16_t x = 0; x < ctx->width; x++)
		{
			size_t idx = (size_t)y * ctx->width + x;
			double z0 = ctx->vals[idx];

			if (!ctx->valid[idx] || !isfinite(z0))
				continue;

			for (int32_t i = 0; i < directions; i++)
			{
				double max_tan;

				if (skip_int && rays[i].is_int)
					continue;
				if ((i & 63) == 0)
					LW_ON_INTERRUPT(return false);
				max_tan = _rt_horizon_march_ray(ctx, x, y, z0, z_factor, &rays[i], INFINITY, 0.0);
				if (max_tan > 0.0)
					ctx->out_vals[idx] +=
					    (isfinite(max_tan) ? (max_tan / hypot(1.0, max_tan)) : 1.0) * inv_dirs;
			}
		}
	}
	return true;
}

bool
rt_band_cast_shadow(rt_band src,
		    rt_band dst,
		    const double gt[6],
		    double azimuth,
		    double altitude,
		    double max_bright,
		    double scale,
		    double penumbra,
		    const double *max_distance,
		    bool *nodata_exhausted)
{
	struct _rt_horizon_ctx ctx;
	struct _rt_horizon_ray ray;
	bool done_early = false, ok = false, crisp_ran = false;
	double z_factor, tan_alt, stop_tan, lower_target_tan;

	if (!isfinite(azimuth) || !isfinite(altitude) || !isfinite(max_bright) || max_bright < 0.0 ||
	    !isfinite(penumbra) || penumbra < 0.0)
	{
		rterror("Invalid ST_CastShadow numeric parameter");
		return false;
	}
	if (!_rt_horizon_prepare(src, dst, gt, max_distance, scale, nodata_exhausted, &ctx, &done_early))
		return false;
	if (done_early)
		return true;

	if (altitude < 0.0)
		altitude = 0.0;
	else if (altitude > 90.0)
		altitude = 90.0;

	z_factor = 1.0 / scale;
	_rt_horizon_ray_init(gt, ctx.det, ctx.width, ctx.height, azimuth, ctx.eff_max_dist, &ray);

	if ((altitude <= 0.0 || altitude >= 90.0) && penumbra == 0.0)
	{
		double fill = (altitude <= 0.0) ? 0.0 : max_bright;
		size_t n = (size_t)ctx.width * ctx.height;
		for (size_t i = 0; i < n; i++)
			ctx.out_vals[i] = (ctx.valid[i] && isfinite(ctx.vals[i])) ? fill : 0.0;
		ok = rt_band_write_masked(dst, ctx.out_vals, ctx.valid, ctx.any_missing, false, nodata_exhausted);
		_rt_horizon_ctx_free(&ctx);
		return ok;
	}

	tan_alt = (altitude < 90.0) ? tan(altitude * (M_PI / 180.0)) : INFINITY;
	if (penumbra == 0.0 && ray.is_int && ctx.all_finite && isfinite(z_factor) && ray.k_max > 0U &&
	    ray.step_dist * tan_alt < 1e100 && fabs(ctx.bmax) * z_factor < 1e100)
	{
		ok = _rt_cs_run_crisp_int(&ctx, &ray, z_factor, tan_alt, max_bright, &crisp_ran);
		if (!ok || crisp_ran)
		{
			if (ok)
				ok = rt_band_write_masked(
				    dst, ctx.out_vals, ctx.valid, ctx.any_missing, false, nodata_exhausted);
			_rt_horizon_ctx_free(&ctx);
			return ok;
		}
	}

	if (penumbra > 0.0)
	{
		double hi = altitude + penumbra;
		double lo = altitude - penumbra;

		stop_tan = (hi < 90.0) ? tan(hi * (M_PI / 180.0)) : INFINITY;
		lower_target_tan = (lo > 0.0) ? tan(lo * (M_PI / 180.0)) : 0.0;
	}
	else
	{
		stop_tan = tan_alt;
		lower_target_tan = tan_alt;
	}

	ok = _rt_cs_run_raymarch(
	    &ctx, &ray, z_factor, tan_alt, stop_tan, lower_target_tan, max_bright, penumbra, altitude);
	if (ok)
		ok = rt_band_write_masked(dst, ctx.out_vals, ctx.valid, ctx.any_missing, false, nodata_exhausted);
	_rt_horizon_ctx_free(&ctx);
	return ok;
}

bool
rt_band_sky_view_factor(rt_band src,
			rt_band dst,
			const double gt[6],
			int32_t directions,
			const double *max_distance,
			double scale,
			bool *nodata_exhausted)
{
	struct _rt_horizon_ctx ctx;
	bool done_early = false, ok = true, any_non_int = false, hull_ran = false;
	double z_factor, inv_dirs;
	struct _rt_horizon_ray *rays;
	size_t ncells;

	if (directions < 1)
	{
		rterror("directions must be at least 1");
		return false;
	}

	if (!_rt_horizon_prepare(src, dst, gt, max_distance, scale, nodata_exhausted, &ctx, &done_early))
		return false;
	if (done_early)
		return true;

	rays = rtalloc((size_t)directions * sizeof(*rays));
	if (!rays)
	{
		rterror("Out of memory allocating SVF ray descriptors");
		_rt_horizon_ctx_free(&ctx);
		return false;
	}

	for (int32_t i = 0; i < directions; i++)
	{
		double az = (360.0 * (double)i) / (double)directions;
		_rt_horizon_ray_init(gt, ctx.det, ctx.width, ctx.height, az, ctx.eff_max_dist, &rays[i]);
		if (max_distance || !rays[i].is_int)
			any_non_int = true;
	}

	z_factor = 1.0 / scale;
	inv_dirs = 1.0 / (double)directions;
	ncells = (size_t)ctx.width * ctx.height;
	memset(ctx.out_vals, 0, ncells * sizeof(double));

	/* O(W*H log |H|) exact upper convex hull pass for unbounded integer rays. */
	if (!max_distance)
	{
		ok = _rt_svf_run_int_hull(&ctx, rays, directions, z_factor, inv_dirs, &hull_ran);
		if (ok && !hull_ran)
			any_non_int = true;
	}

	if (ok && any_non_int)
		ok = _rt_svf_run_raymarch(&ctx, rays, directions, z_factor, inv_dirs, !max_distance && hull_ran);

	if (ok)
	{
		for (size_t idx = 0; idx < ncells; idx++)
		{
			if (!ctx.valid[idx] || !isfinite(ctx.vals[idx]))
				ctx.out_vals[idx] = 0.0;
			else
			{
				double svf = 1.0 - ctx.out_vals[idx];
				ctx.out_vals[idx] = svf < 0.0 ? 0.0 : (svf > 1.0 ? 1.0 : svf);
			}
		}
		ok = rt_band_write_masked(dst, ctx.out_vals, ctx.valid, ctx.any_missing, false, nodata_exhausted);
	}

	rtdealloc(rays);
	_rt_horizon_ctx_free(&ctx);
	return ok;
}

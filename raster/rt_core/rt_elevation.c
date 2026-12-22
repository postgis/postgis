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

static bool
_rt_idw_interpolate_3x3(const double *vals,
			const uint8_t *valid,
			uint16_t width,
			uint16_t height,
			double **vals_out,
			uint8_t **valid_out)
{
	size_t ncells = (size_t)width * height, dbytes = 0;
	double *iv;
	uint8_t *im;

	if (!rt_band_data_size(__func__, width, height, sizeof(double), SIZE_MAX, &dbytes))
		return false;

	iv = rtalloc(dbytes);
	im = rtalloc(ncells ? ncells : 1U);
	if (!iv || !im)
	{
		if (iv)
			rtdealloc(iv);
		if (im)
			rtdealloc(im);
		rterror("Out of memory allocating IDW interpolation buffer");
		return false;
	}

	memcpy(iv, vals, dbytes);
	memcpy(im, valid, ncells ? ncells : 1U);

	for (uint16_t y = 0; y < height; y++)
	{
		int32_t y0 = y > 0 ? (int32_t)y - 1 : 0;
		int32_t y1 = y + 1 < height ? (int32_t)y + 1 : (int32_t)height - 1;

		LW_ON_INTERRUPT(rtdealloc(iv); rtdealloc(im); return false);
		for (uint16_t x = 0; x < width; x++)
		{
			size_t idx = (size_t)y * width + x;
			int32_t x0, x1;
			double z0 = 0.0, ws = 0.0;

			if (valid[idx])
				continue;

			x0 = x > 0 ? (int32_t)x - 1 : 0;
			x1 = x + 1 < width ? (int32_t)x + 1 : (int32_t)width - 1;
			for (int32_t ny = y0; ny <= y1; ny++)
			{
				for (int32_t nx = x0; nx <= x1; nx++)
				{
					size_t nidx = (size_t)ny * width + (size_t)nx;
					double w;

					if ((nx == (int32_t)x && ny == (int32_t)y) || !valid[nidx])
						continue;
					w = (nx != (int32_t)x && ny != (int32_t)y) ? M_SQRT1_2 : 1.0;
					z0 += vals[nidx] * w;
					ws += w;
				}
			}
			if (ws > 0.0)
			{
				iv[idx] = z0 / ws;
				im[idx] = 1;
			}
		}
	}

	*vals_out = iv;
	*valid_out = im;
	return true;
}

static inline double
_rt_elev_eval_3x3(const rt_elevation_params *p,
		  const double z[9],
		  double pixwidth,
		  double pixheight)
{
	double dz_dx, dz_dy, val;

	switch (p->op)
	{
	case RT_ELEV_SLOPE:
		dz_dx = ((z[2] + 2.0 * z[5] + z[8]) - (z[0] + 2.0 * z[3] + z[6])) / pixwidth;
		dz_dy = ((z[6] + 2.0 * z[7] + z[8]) - (z[0] + 2.0 * z[1] + z[2])) / pixheight;
		val = hypot(dz_dx, dz_dy) / (8.0 * p->scale);
		if (p->units == RT_ELEV_UNITS_PERCENT)
			return 100.0 * val;
		val = atan(val);
		return (p->units == RT_ELEV_UNITS_RADIANS) ? val : val * (180.0 / M_PI);
	case RT_ELEV_ASPECT:
		dz_dx = (z[2] + 2.0 * z[5] + z[8]) - (z[0] + 2.0 * z[3] + z[6]);
		dz_dy = (z[6] + 2.0 * z[7] + z[8]) - (z[0] + 2.0 * z[1] + z[2]);
		if (dz_dx == 0.0 && dz_dy == 0.0)
			return -1.0;
		val = atan2(dz_dy, -dz_dx);
		val = (val > M_PI_2) ? (2.5 * M_PI - val) : (M_PI_2 - val);
		if (val == 2.0 * M_PI)
			val = 0.0;
		return (p->units == RT_ELEV_UNITS_RADIANS) ? val : val * (180.0 / M_PI);
	case RT_ELEV_TPI:
		return z[4] - (z[0] + z[1] + z[2] + z[3] + z[5] + z[6] + z[7] + z[8]) / 8.0;
	case RT_ELEV_TRI:
		return (fabs(z[0] - z[4]) + fabs(z[1] - z[4]) + fabs(z[2] - z[4]) +
			fabs(z[3] - z[4]) + fabs(z[5] - z[4]) + fabs(z[6] - z[4]) +
			fabs(z[7] - z[4]) + fabs(z[8] - z[4])) / 8.0;
	case RT_ELEV_ROUGHNESS: {
		double min_v = z[0], max_v = z[0];
		for (int k = 1; k < 9; k++)
		{
			if (z[k] < min_v)
				min_v = z[k];
			else if (z[k] > max_v)
				max_v = z[k];
		}
		return max_v - min_v;
	}
	default:
		return 0.0;
	}
}

typedef struct {
	int64_t off_x;
	int64_t off_y;
	int step_xx;
	int step_xy;
	int step_yx;
	int step_yy;
} rt_elev_grid;

typedef struct {
	double inv_8w;
	double inv_8h;
	double abs_scale;
	double scale_sq;
	double sign_scale;
	double inv_scale;
	double cos_zen;
	double sin_zen;
	double cos_az;
	double sin_az;
	double sin_alt;
	double cos_alt;
	double half_bright;
	double max_bright;
	double cos_a[4];
	double sin_a[4];
	bool multidirectional;
} rt_hillshade_ctx;

static void
_rt_hillshade_ctx_init(const rt_elevation_params *params, double pixwidth, double pixheight, rt_hillshade_ctx *ctx)
{
	static const double md_az_deg[4] = {225.0, 270.0, 315.0, 360.0};
	double zen_rad = (90.0 - params->altitude) * (M_PI / 180.0);
	double alt_rad = params->altitude * (M_PI / 180.0);

	ctx->inv_8w = 1.0 / (8.0 * pixwidth);
	ctx->inv_8h = 1.0 / (8.0 * pixheight);
	ctx->abs_scale = fabs(params->scale);
	ctx->scale_sq = params->scale * params->scale;
	ctx->sign_scale = (params->scale < 0.0) ? -1.0 : 1.0;
	ctx->inv_scale = 1.0 / params->scale;
	ctx->cos_zen = cos(zen_rad);
	ctx->sin_zen = sin(zen_rad);
	ctx->sin_alt = sin(alt_rad);
	ctx->cos_alt = cos(alt_rad);
	ctx->half_bright = 0.5 * params->max_bright;
	ctx->max_bright = params->max_bright;
	ctx->multidirectional = params->multidirectional;

	if (params->multidirectional)
	{
		ctx->cos_az = 0.0;
		ctx->sin_az = 0.0;
		for (int i = 0; i < 4; i++)
		{
			double a_rad = md_az_deg[i] * (M_PI / 180.0);
			ctx->cos_a[i] = cos(a_rad);
			ctx->sin_a[i] = sin(a_rad);
		}
	}
	else
	{
		double az_deg = 360.0 - params->azimuth + 90.0;
		double az_rad;

		if (az_deg >= 360.0)
			az_deg -= 360.0;
		az_rad = az_deg * (M_PI / 180.0);
		ctx->cos_az = cos(az_rad);
		ctx->sin_az = sin(az_rad);
		for (int i = 0; i < 4; i++)
		{
			ctx->cos_a[i] = 0.0;
			ctx->sin_a[i] = 0.0;
		}
	}
}

static inline double
_rt_hillshade_eval(const rt_hillshade_ctx *ctx, const double *r0, const double *r1, const double *r2, uint16_t x)
{
	double dz_dx =
	    ((r0[x + 1] + 2.0 * r1[x + 1] + r2[x + 1]) - (r0[x - 1] + 2.0 * r1[x - 1] + r2[x - 1])) * ctx->inv_8w;
	double dz_dy = ((r2[x - 1] + 2.0 * r2[x] + r2[x + 1]) - (r0[x - 1] + 2.0 * r0[x] + r0[x + 1])) * ctx->inv_8h;
	double shade;

	if (ctx->multidirectional)
	{
		/*
		 * GDAL-compatible 4-azimuth (225, 270, 315, 360 deg)
		 * cos^2(A - a_i) weighting with sum(w_i) == 2.0.
		 */
		double dx = dz_dx * ctx->inv_scale;
		double dy = dz_dy * ctx->inv_scale;
		double r = hypot(dx, dy);

		if (r == 0.0)
			shade = ctx->max_bright * ctx->sin_alt;
		else
		{
			double denom = hypot(1.0, r);
			double total = 0.0;

			for (int i = 0; i < 4; i++)
			{
				double c = (dy * ctx->cos_a[i] - dx * ctx->sin_a[i]) / r;
				double illum = (ctx->sin_alt + ctx->cos_alt * r * c) / denom;

				if (illum > 0.0)
					total += c * c * illum;
			}
			shade = ctx->half_bright * total;
		}
	}
	else
	{
		shade = ctx->max_bright *
			(ctx->cos_zen * ctx->abs_scale +
			 ctx->sin_zen * ctx->sign_scale * (ctx->sin_az * dz_dy - ctx->cos_az * dz_dx)) /
			sqrt(ctx->scale_sq + dz_dx * dz_dx + dz_dy * dz_dy);
	}
	return shade < 0.0 ? 0.0 : shade;
}

typedef struct {
	double *vals;
	double *interp_vals;
	double *out_vals;
	uint8_t *valid;
	uint8_t *interp_valid;
	uint8_t *out_valid;
} rt_elevation_bufs;

static void
rt_elevation_bufs_free(rt_elevation_bufs *bufs)
{
	if (bufs->out_valid)
		rtdealloc(bufs->out_valid);
	if (bufs->out_vals)
		rtdealloc(bufs->out_vals);
	if (bufs->interp_valid)
		rtdealloc(bufs->interp_valid);
	if (bufs->interp_vals)
		rtdealloc(bufs->interp_vals);
	if (bufs->valid)
		rtdealloc(bufs->valid);
	if (bufs->vals)
		rtdealloc(bufs->vals);
}

static bool
_rt_band_elevation_work(rt_band src,
			rt_band dst,
			const double gt[6],
			const rt_elev_grid *grid,
			const rt_elevation_params *params,
			bool *div_zero,
			bool *nodata_1bb,
			rt_elevation_bufs *bufs)
{
	uint16_t width = rt_band_get_width(src);
	uint16_t height = rt_band_get_height(src);
	uint16_t dst_w = rt_band_get_width(dst);
	uint16_t dst_h = rt_band_get_height(dst);
	size_t dst_ncells = (size_t)dst_w * dst_h, dbytes = 0;
	double pixwidth = gt ? hypot(gt[1], gt[4]) : 1.0;
	double pixheight = gt ? hypot(gt[2], gt[5]) : 1.0;
	const double *src_vals;
	const uint8_t *src_valid;
	bool any_missing = false, all_nodata = false;
	bool is_identity;
	size_t n_valid_out = 0;

	if (!grid)
	{
		if (dst_w != width || dst_h != height)
		{
			rterror_func("rt_band_elevation", "Source and destination band dimensions must match");
			return false;
		}
		is_identity = true;
	}
	else
	{
		is_identity = (grid->off_x == 0 && grid->off_y == 0 && grid->step_xx == 1 && grid->step_xy == 0 &&
			       grid->step_yx == 0 && grid->step_yy == 1 && dst_w == width && dst_h == height);
	}

	if (!is_identity && params->op != RT_ELEV_HILLSHADE)
		return false;

	if ((params->op == RT_ELEV_HILLSHADE &&
	     (width < 3 || height < 3 || (!params->multidirectional && isnan(params->azimuth)) ||
	      isnan(params->altitude) || isnan(params->max_bright) || isnan(params->scale))) ||
	    (params->op == RT_ELEV_SLOPE && isnan(params->scale)))
		return rt_band_write_masked(dst, NULL, NULL, true, true, nodata_1bb);

	if ((params->op == RT_ELEV_HILLSHADE || params->op == RT_ELEV_SLOPE) &&
	    (pixwidth == 0.0 || pixheight == 0.0 || params->scale == 0.0))
	{
		if (div_zero)
			*div_zero = true;
		return false;
	}

	if (!rt_band_read_samples(src, &bufs->vals, &bufs->valid, &any_missing, &all_nodata, NULL, NULL, NULL))
		return false;
	if (all_nodata)
		return rt_band_write_masked(dst, NULL, NULL, true, true, nodata_1bb);

	if (params->interpolate_nodata && any_missing)
	{
		if (!_rt_idw_interpolate_3x3(
			bufs->vals, bufs->valid, width, height, &bufs->interp_vals, &bufs->interp_valid))
			return false;
		src_vals = bufs->interp_vals;
		src_valid = bufs->interp_valid;
	}
	else
	{
		src_vals = bufs->vals;
		src_valid = bufs->valid;
	}

	if (!rt_band_data_size(__func__, dst_w, dst_h, sizeof(double), SIZE_MAX, &dbytes))
		return false;
	bufs->out_vals = rtalloc(dbytes);
	bufs->out_valid = rtalloc(dst_ncells ? dst_ncells : 1U);
	if (!bufs->out_vals || !bufs->out_valid)
	{
		rterror_func("rt_band_elevation", "Out of memory allocating elevation output buffer");
		return false;
	}
	memset(bufs->out_valid, 0, dst_ncells);

	if (params->op == RT_ELEV_HILLSHADE)
	{
		rt_hillshade_ctx ctx;

		_rt_hillshade_ctx_init(params, pixwidth, pixheight, &ctx);
		if (is_identity)
		{
			for (uint16_t y = 1; y + 1 < height; y++)
			{
				const double *r0 = src_vals + (size_t)(y - 1) * width;
				const double *r1 = r0 + width;
				const double *r2 = r1 + width;
				const uint8_t *v0 = src_valid + (size_t)(y - 1) * width;
				const uint8_t *v1 = v0 + width;
				const uint8_t *v2 = v1 + width;
				double *dst_row = bufs->out_vals + (size_t)y * width;
				uint8_t *dvalid = bufs->out_valid + (size_t)y * width;

				LW_ON_INTERRUPT(return false);
				for (uint16_t x = 1; x + 1 < width; x++)
				{
					if (!(v0[x - 1] & v0[x] & v0[x + 1] & v1[x - 1] & v1[x] & v1[x + 1] &
					      v2[x - 1] & v2[x] & v2[x + 1]))
						continue;
					dst_row[x] = _rt_hillshade_eval(&ctx, r0, r1, r2, x);
					dvalid[x] = 1;
					n_valid_out++;
				}
			}
		}
		else
		{
			for (uint16_t dy = 0; dy < dst_h; dy++)
			{
				double *dst_row = bufs->out_vals + (size_t)dy * dst_w;
				uint8_t *dvalid = bufs->out_valid + (size_t)dy * dst_w;

				LW_ON_INTERRUPT(return false);
				for (uint16_t dx = 0; dx < dst_w; dx++)
				{
					int64_t sx =
					    grid->off_x + (int64_t)dx * grid->step_xx + (int64_t)dy * grid->step_yx;
					int64_t sy =
					    grid->off_y + (int64_t)dx * grid->step_xy + (int64_t)dy * grid->step_yy;
					uint16_t ux;
					const double *r0, *r1, *r2;
					const uint8_t *v0, *v1, *v2;

					if (sx < 1 || sx + 1 >= (int64_t)width || sy < 1 || sy + 1 >= (int64_t)height)
						continue;
					ux = (uint16_t)sx;
					v0 = src_valid + (size_t)(sy - 1) * width;
					v1 = v0 + width;
					v2 = v1 + width;
					if (!(v0[ux - 1] & v0[ux] & v0[ux + 1] & v1[ux - 1] & v1[ux] & v1[ux + 1] &
					      v2[ux - 1] & v2[ux] & v2[ux + 1]))
						continue;
					r0 = src_vals + (size_t)(sy - 1) * width;
					r1 = r0 + width;
					r2 = r1 + width;
					dst_row[dx] = _rt_hillshade_eval(&ctx, r0, r1, r2, ux);
					dvalid[dx] = 1;
					n_valid_out++;
				}
			}
		}
	}
	else
	{
		for (uint16_t y = 0; y < height; y++)
		{
			LW_ON_INTERRUPT(return false);
			for (uint16_t x = 0; x < width; x++)
			{
				size_t idx = (size_t)y * width + x;
				double z[9], c;
				int k = 0;

				if (!src_valid[idx])
					continue;
				c = src_vals[idx];
				for (int dy = -1; dy <= 1; dy++)
				{
					int32_t ny = (int32_t)y + dy;
					for (int dx = -1; dx <= 1; dx++, k++)
					{
						int32_t nx = (int32_t)x + dx;
						if (ny >= 0 && ny < (int32_t)height &&
						    nx >= 0 && nx < (int32_t)width)
						{
							size_t nidx = (size_t)ny * width + (size_t)nx;
							z[k] = src_valid[nidx] ? src_vals[nidx] : c;
						}
						else
							z[k] = c;
					}
				}
				bufs->out_vals[idx] = _rt_elev_eval_3x3(params, z, pixwidth, pixheight);
				bufs->out_valid[idx] = 1;
				n_valid_out++;
			}
		}
	}

	return rt_band_write_masked(
	    dst, bufs->out_vals, bufs->out_valid, n_valid_out < dst_ncells, n_valid_out == 0, nodata_1bb);
}

static bool
_rt_band_elevation_run(rt_band src,
		       rt_band dst,
		       const double gt[6],
		       const rt_elev_grid *grid,
		       const rt_elevation_params *params,
		       bool *div_zero,
		       bool *nodata_1bb)
{
	rt_elevation_bufs bufs = {0};
	bool ok;

	if (div_zero)
		*div_zero = false;
	if (nodata_1bb)
		*nodata_1bb = false;
	if (!params)
		return false;

	ok = _rt_band_elevation_work(src, dst, gt, grid, params, div_zero, nodata_1bb, &bufs);
	rt_elevation_bufs_free(&bufs);
	return ok;
}

bool
rt_band_elevation(rt_band src,
		  rt_band dst,
		  const double gt[6],
		  const rt_elevation_params *params,
		  bool *div_zero,
		  bool *nodata_1bb)
{ return _rt_band_elevation_run(src, dst, gt, NULL, params, div_zero, nodata_1bb); }

bool
rt_band_elevation_extent(rt_band src,
			 rt_band dst,
			 const double gt[6],
			 int64_t off_x,
			 int64_t off_y,
			 int step_xx,
			 int step_xy,
			 int step_yx,
			 int step_yy,
			 const rt_elevation_params *params,
			 bool *div_zero,
			 bool *nodata_1bb)
{
	rt_elev_grid grid = {off_x, off_y, step_xx, step_xy, step_yx, step_yy};
	return _rt_band_elevation_run(src, dst, gt, &grid, params, div_zero, nodata_1bb);
}

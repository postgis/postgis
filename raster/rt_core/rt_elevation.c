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
			const rt_elevation_params *params,
			bool *div_zero,
			bool *nodata_1bb,
			rt_elevation_bufs *bufs)
{
	uint16_t width = rt_band_get_width(src);
	uint16_t height = rt_band_get_height(src);
	size_t ncells = (size_t)width * height, dbytes = 0;
	double pixwidth = gt ? hypot(gt[1], gt[4]) : 1.0;
	double pixheight = gt ? hypot(gt[2], gt[5]) : 1.0;
	const double *src_vals;
	const uint8_t *src_valid;
	bool any_missing = false, all_nodata = false;
	size_t n_valid_out = 0;

	if ((params->op == RT_ELEV_HILLSHADE &&
	     (width < 3 || height < 3 || isnan(params->azimuth) || isnan(params->altitude) ||
	      isnan(params->max_bright) || isnan(params->scale))) ||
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

	if (!rt_band_data_size(__func__, width, height, sizeof(double), SIZE_MAX, &dbytes))
		return false;
	bufs->out_vals = rtalloc(dbytes);
	bufs->out_valid = rtalloc(ncells ? ncells : 1U);
	if (!bufs->out_vals || !bufs->out_valid)
	{
		rterror_func("rt_band_elevation", "Out of memory allocating elevation output buffer");
		return false;
	}
	memset(bufs->out_valid, 0, ncells);

	if (params->op == RT_ELEV_HILLSHADE)
	{
		double az_deg = 360.0 - params->azimuth + 90.0;
		double az_rad, zen_rad, cos_zen, sin_zen, cos_az, sin_az;
		double inv_8w = 1.0 / (8.0 * pixwidth), inv_8h = 1.0 / (8.0 * pixheight);
		double abs_scale = fabs(params->scale);
		double scale_sq = params->scale * params->scale;
		double sign_scale = (params->scale < 0.0) ? -1.0 : 1.0;

		if (az_deg >= 360.0)
			az_deg -= 360.0;
		az_rad = az_deg * (M_PI / 180.0);
		zen_rad = (90.0 - params->altitude) * (M_PI / 180.0);
		cos_zen = cos(zen_rad);
		sin_zen = sin(zen_rad);
		cos_az = cos(az_rad);
		sin_az = sin(az_rad);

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
				double dz_dx, dz_dy, shade;

				if (!(v0[x - 1] & v0[x] & v0[x + 1] & v1[x - 1] & v1[x] & v1[x + 1] &
				      v2[x - 1] & v2[x] & v2[x + 1]))
					continue;
				dz_dx = ((r0[x + 1] + 2.0 * r1[x + 1] + r2[x + 1]) -
					 (r0[x - 1] + 2.0 * r1[x - 1] + r2[x - 1])) *
					inv_8w;
				dz_dy = ((r2[x - 1] + 2.0 * r2[x] + r2[x + 1]) -
					 (r0[x - 1] + 2.0 * r0[x] + r0[x + 1])) *
					inv_8h;
				shade = params->max_bright *
					(cos_zen * abs_scale +
					 sin_zen * sign_scale * (sin_az * dz_dy - cos_az * dz_dx)) /
					sqrt(scale_sq + dz_dx * dz_dx + dz_dy * dz_dy);
				dst_row[x] = shade < 0.0 ? 0.0 : shade;
				dvalid[x] = 1;
				n_valid_out++;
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
	    dst, bufs->out_vals, bufs->out_valid, n_valid_out < ncells, n_valid_out == 0, nodata_1bb);
}

bool
rt_band_elevation(rt_band src,
		  rt_band dst,
		  const double gt[6],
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

	ok = _rt_band_elevation_work(src, dst, gt, params, div_zero, nodata_1bb, &bufs);
	rt_elevation_bufs_free(&bufs);
	return ok;
}

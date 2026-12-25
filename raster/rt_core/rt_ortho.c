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
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "librtcore.h"
#include "librtcore_internal.h"
#include "lwgeodetic.h"

#define ORTHO_BLOCK_SHIFT 4
#define ORTHO_BLOCK_SIZE (1 << ORTHO_BLOCK_SHIFT)
#define ORTHO_MAX_PIXELS (64ULL * 1024ULL * 1024ULL)
#define ORTHO_MAX_WORKING_BYTES (1024ULL * 1024ULL * 1024ULL)
#define ORTHO_QUALITY_NODATA (-1.0)

struct ortho_basis {
	double rx, ry, rz; /* image right (+u) in ENU */
	double dx, dy, dz; /* image down (+v) in ENU */
	double fx, fy, fz; /* optical forward (+z_c) in ENU */
	double cx, cy;     /* principal point in pixel coords (center = W/2, H/2) */
	double focal_px;
};

struct ortho_dsm_cache {
	int32_t x0, y0;
	uint32_t w, h;
	uint16_t full_w, full_h;
	uint32_t bw, bh;
	double *z;
	double *block_max;
	double min_z;
	double max_z;
	bool has_valid;
};

enum ortho_quality_band
{
	ORTHO_GSD_PERP_M,
	ORTHO_GSD_PARA_M,
	ORTHO_OFF_NORMAL_DEG,
	ORTHO_SLANT_RANGE,
	ORTHO_QUALITY_BANDS
};

struct ortho_quality {
	float bands[ORTHO_QUALITY_BANDS];
};

struct ortho_valid_map {
	int32_t x0, y0;
	uint32_t w, h;
	double *u;
	double *v;
	struct ortho_quality *quality;
	uint8_t *valid;
	int32_t min_ox, max_ox;
	int32_t min_oy, max_oy;
	uint64_t valid_count;
};

static uint64_t
ortho_nodata_mask_bytes(rt_pixtype pt, uint64_t npx)
{
	switch (pt)
	{
	case PT_1BB:
	case PT_2BUI:
		return 1ULL;
	case PT_4BUI:
		return 2ULL;
	case PT_8BSI:
	case PT_8BUI:
		return 32ULL;
	case PT_16BSI:
	case PT_16BUI:
	case PT_16BF:
		return 8192ULL;
	default:
		return npx / 8ULL + 1ULL;
	}
}

static void
ortho_set_err(char *err_msg, size_t err_msg_sz, const char *msg)
{
	if (err_msg && err_msg_sz > 0)
		snprintf(err_msg, err_msg_sz, "%s", msg);
}

static inline int32_t
ortho_clamp_i32(double val, int32_t lo, int32_t hi)
{
	if (!isfinite(val))
		return val > 0.0 ? hi : lo;
	if (val <= (double)lo)
		return lo;
	if (val >= (double)hi)
		return hi;
	return (int32_t)val;
}

/*
 * Build the camera orthonormal basis and pinhole intrinsics mapping ENU
 * (+X East, +Y North, +Z Up) deltas p = X - C into camera coordinates
 * (x_c, y_c, z_c) = (r.p, d.p, f.p).
 *
 * Rotation sequence:
 *   1. yaw   psi   : clockwise from North (+Y) about +Z -> h = (sin psi, cos psi, 0),
 *                    horizontal right r1 = (cos psi, -sin psi, 0).
 *   2. pitch theta : elevation around r1 (-90 nadir, 0 horizon, +90 zenith) ->
 *                    f = cos(theta)*h + sin(theta)*Z, d1 = sin(theta)*h - cos(theta)*Z.
 *   3. roll  phi   : clockwise around optical forward axis f ->
 *                    r = cos(phi)*r1 + sin(phi)*d1, d = -sin(phi)*r1 + cos(phi)*d1.
 *
 * Rows (r, d, f) form the world-to-camera rotation matrix R. When flip_x is
 * set (EXIF orientations 2, 4, 5, 7), negate r after roll to mirror +u.
 */
static void
ortho_build_basis(const rt_ortho_camera *cam, uint16_t src_w, uint16_t src_h, struct ortho_basis *b)
{
	double psi = cam->yaw_deg * (M_PI / 180.0);
	double theta = cam->pitch_deg * (M_PI / 180.0);
	double phi = cam->roll_deg * (M_PI / 180.0);

	double s_psi = sin(psi), c_psi = cos(psi);
	double s_th = sin(theta), c_th = cos(theta);
	double s_ph = sin(phi), c_ph = cos(phi);

	/* Horizontal forward (clockwise from +Y North) and right vectors */
	double hx = s_psi, hy = c_psi;
	double r1x = c_psi, r1y = -s_psi;
	double d1x = s_th * hx;
	double d1y = s_th * hy;
	double d1z = -c_th;

	/* Pitch around r1: -90 nadir (0,0,-1), 0 horizon, +90 zenith */
	b->fx = c_th * hx;
	b->fy = c_th * hy;
	b->fz = s_th;

	/* Roll clockwise around optical forward axis f */
	b->rx = c_ph * r1x + s_ph * d1x;
	b->ry = c_ph * r1y + s_ph * d1y;
	b->rz = s_ph * d1z;
	if (cam->flip_x)
	{
		b->rx = -b->rx;
		b->ry = -b->ry;
		b->rz = -b->rz;
	}

	b->dx = -s_ph * r1x + c_ph * d1x;
	b->dy = -s_ph * r1y + c_ph * d1y;
	b->dz = c_ph * d1z;

	b->cx = (double)src_w * 0.5;
	b->cy = (double)src_h * 0.5;
	b->focal_px = cam->focal_px;
}

static inline double
ortho_dsm_at(const struct ortho_dsm_cache *dc, int32_t ix, int32_t iy)
{
	int32_t lx = ix - dc->x0;
	int32_t ly = iy - dc->y0;
	if (lx < 0 || ly < 0 || (uint32_t)lx >= dc->w || (uint32_t)ly >= dc->h)
		return NAN;
	return dc->z[(size_t)ly * dc->w + (size_t)lx];
}

static void
ortho_dsm_cache_free(struct ortho_dsm_cache *dc)
{
	if (dc->z)
	{
		rtdealloc(dc->z);
		dc->z = NULL;
	}
	if (dc->block_max)
	{
		rtdealloc(dc->block_max);
		dc->block_max = NULL;
	}
}

static bool
ortho_dsm_cache_init(rt_band dsm_band,
		     uint16_t full_w,
		     uint16_t full_h,
		     int32_t x0,
		     int32_t y0,
		     int32_t x1,
		     int32_t y1,
		     bool build_blocks,
		     struct ortho_dsm_cache *dc,
		     char *err_msg,
		     size_t err_msg_sz)
{
	uint32_t w, h, ly;
	double *z;

	memset(dc, 0, sizeof(*dc));
	dc->full_w = full_w;
	dc->full_h = full_h;
	if (x1 < x0 || y1 < y0)
		return true;

	w = (uint32_t)(x1 - x0 + 1);
	h = (uint32_t)(y1 - y0 + 1);
	if ((uint64_t)w * (uint64_t)h > ORTHO_MAX_PIXELS)
	{
		ortho_set_err(err_msg, err_msg_sz, "DSM working window exceeds maximum supported pixel count");
		return false;
	}

	z = rtalloc(sizeof(double) * (size_t)w * (size_t)h);
	if (!z)
	{
		ortho_set_err(err_msg, err_msg_sz, "Out of memory allocating DSM cache");
		return false;
	}

	dc->x0 = x0;
	dc->y0 = y0;
	dc->w = w;
	dc->h = h;
	dc->z = z;
	dc->min_z = DBL_MAX;
	dc->max_z = -DBL_MAX;
	dc->has_valid = false;

	for (ly = 0; ly < h; ly++)
	{
		int32_t iy = y0 + (int32_t)ly;
		double *row = z + (size_t)ly * w;
		uint32_t lx;
		LW_ON_INTERRUPT({
			ortho_dsm_cache_free(dc);
			ortho_set_err(err_msg, err_msg_sz, "Interrupted while caching DSM");
			return false;
		});
		for (lx = 0; lx < w; lx++)
		{
			double val = 0.0;
			bool nodata = false;
			if (!rt_band_get_pixel(dsm_band, x0 + (int32_t)lx, iy, &val, &nodata))
			{
				ortho_dsm_cache_free(dc);
				ortho_set_err(err_msg, err_msg_sz, "Failed reading DSM pixel value");
				return false;
			}
			if (nodata || !isfinite(val))
			{
				row[lx] = NAN;
			}
			else
			{
				row[lx] = val;
				if (val < dc->min_z)
					dc->min_z = val;
				if (val > dc->max_z)
					dc->max_z = val;
				dc->has_valid = true;
			}
		}
	}

	if (build_blocks && dc->has_valid)
	{
		uint32_t bw = (w + ORTHO_BLOCK_SIZE - 1) >> ORTHO_BLOCK_SHIFT;
		uint32_t bh = (h + ORTHO_BLOCK_SIZE - 1) >> ORTHO_BLOCK_SHIFT;
		double *bmax = rtalloc(sizeof(double) * (size_t)bw * (size_t)bh);
		uint32_t by;
		if (!bmax)
		{
			ortho_dsm_cache_free(dc);
			ortho_set_err(err_msg, err_msg_sz, "Out of memory allocating DSM block pyramid");
			return false;
		}
		for (by = 0; by < bh; by++)
		{
			uint32_t bx;
			for (bx = 0; bx < bw; bx++)
			{
				double m = -DBL_MAX;
				bool found = false;
				/* Include a 1-cell apron so bilinear occlusion samples near a block
				 * boundary never skip a neighboring cell's elevation peak. */
				uint32_t ly_start = (by << ORTHO_BLOCK_SHIFT);
				uint32_t lx_start = (bx << ORTHO_BLOCK_SHIFT);
				uint32_t ly_end = (by + 1) << ORTHO_BLOCK_SHIFT;
				uint32_t lx_end = (bx + 1) << ORTHO_BLOCK_SHIFT;
				if (ly_start > 0)
					ly_start--;
				if (lx_start > 0)
					lx_start--;
				if (ly_end < h)
					ly_end++;
				if (lx_end < w)
					lx_end++;
				if (ly_end > h)
					ly_end = h;
				if (lx_end > w)
					lx_end = w;
				for (ly = ly_start; ly < ly_end; ly++)
				{
					const double *row = z + (size_t)ly * w;
					uint32_t lx;
					for (lx = lx_start; lx < lx_end; lx++)
					{
						double v = row[lx];
						if (!isnan(v) && (!found || v > m))
						{
							m = v;
							found = true;
						}
					}
				}
				bmax[(size_t)by * bw + bx] = found ? m : NAN;
			}
		}
		dc->bw = bw;
		dc->bh = bh;
		dc->block_max = bmax;
	}

	return true;
}

static void
ortho_dsm_gradient_cell(const struct ortho_dsm_cache *dc,
			int32_t ix,
			int32_t iy,
			const double igt[6],
			double *zx_out,
			double *zy_out)
{
	double zc = ortho_dsm_at(dc, ix, iy);
	double zl = ortho_dsm_at(dc, ix - 1, iy);
	double zr = ortho_dsm_at(dc, ix + 1, iy);
	double zu = ortho_dsm_at(dc, ix, iy - 1);
	double zd = ortho_dsm_at(dc, ix, iy + 1);

	double dz_dc = 0.0;
	double dz_dr = 0.0;
	if (!isnan(zl) && !isnan(zr))
		dz_dc = 0.5 * (zr - zl);
	else if (!isnan(zr))
		dz_dc = zr - zc;
	else if (!isnan(zl))
		dz_dc = zc - zl;

	if (!isnan(zu) && !isnan(zd))
		dz_dr = 0.5 * (zd - zu);
	else if (!isnan(zd))
		dz_dr = zd - zc;
	else if (!isnan(zu))
		dz_dr = zc - zu;

	*zx_out = dz_dc * igt[1] + dz_dr * igt[4];
	*zy_out = dz_dc * igt[2] + dz_dr * igt[5];
}

/* Bilinear DSM value AND exact analytical surface gradient (zx, zy) of the same
 * interpolant. Rejects any sample outside the full DSM extent [0, full_w) x [0, full_h). */
static bool
ortho_dsm_sample_and_grad_bilinear(const struct ortho_dsm_cache *dc,
				   double *fx_io,
				   double *fy_io,
				   const double igt[6],
				   double *z_out,
				   double *zx_out,
				   double *zy_out)
{
	double fx = *fx_io;
	double fy = *fy_io;
	double cx, cy, rx, ry, tx, ty;
	int32_t x0, y0;
	double vals[4], w[4], dw_dc[4], dw_dr[4];
	double sum = 0.0, wsum = 0.0;
	double dsum_dc = 0.0, dwsum_dc = 0.0;
	double dsum_dr = 0.0, dwsum_dr = 0.0;
	double z, dz_dc, dz_dr;
	uint32_t k;

	if (fx < 0.0 || fy < 0.0 || fx >= (double)dc->full_w || fy >= (double)dc->full_h)
		return false;

	/* Require the containing DSM cell itself to be valid so inverse-transform
	 * rounding never fills NODATA holes when requesting native resolution. */
	if (isnan(ortho_dsm_at(dc, (int32_t)floor(fx), (int32_t)floor(fy))))
		return false;

	cx = fx - 0.5;
	cy = fy - 0.5;
	rx = round(cx);
	ry = round(cy);
	if (fabs(cx - rx) <= 1e-6)
	{
		cx = rx;
		*fx_io = rx + 0.5;
	}
	if (fabs(cy - ry) <= 1e-6)
	{
		cy = ry;
		*fy_io = ry + 0.5;
	}
	x0 = (int32_t)floor(cx);
	y0 = (int32_t)floor(cy);
	tx = cx - (double)x0;
	ty = cy - (double)y0;

	/* Clamp stencil indices at physical DSM boundaries so fine output grids
	 * preserve valid edge coverage (including 1x1 DSMs), while genuine interior
	 * NODATA holes still return false. At coincident DSM cell centers, reuse
	 * ortho_dsm_gradient_cell so native and explicit pixel_size grids compute
	 * identical slopes and visibility masks. */
	if (fabs(cx - rx) <= 1e-6 && fabs(cy - ry) <= 1e-6)
	{
		int32_t ix = (int32_t)rx;
		int32_t iy = (int32_t)ry;
		double zc = ortho_dsm_at(dc, ix, iy);
		if (isnan(zc))
			return false;
		*z_out = zc;
		ortho_dsm_gradient_cell(dc, ix, iy, igt, zx_out, zy_out);
		return true;
	}

	{
		int32_t cx0 = ortho_clamp_i32(x0, 0, (int32_t)dc->full_w - 1);
		int32_t cx1 = ortho_clamp_i32(x0 + 1, 0, (int32_t)dc->full_w - 1);
		int32_t cy0 = ortho_clamp_i32(y0, 0, (int32_t)dc->full_h - 1);
		int32_t cy1 = ortho_clamp_i32(y0 + 1, 0, (int32_t)dc->full_h - 1);
		vals[0] = (double)ortho_dsm_at(dc, cx0, cy0);
		vals[1] = (double)ortho_dsm_at(dc, cx1, cy0);
		vals[2] = (double)ortho_dsm_at(dc, cx0, cy1);
		vals[3] = (double)ortho_dsm_at(dc, cx1, cy1);

		w[0] = (1.0 - tx) * (1.0 - ty);
		w[1] = tx * (1.0 - ty);
		w[2] = (1.0 - tx) * ty;
		w[3] = tx * ty;

		dw_dc[0] = -(1.0 - ty);
		dw_dc[1] = (1.0 - ty);
		dw_dc[2] = -ty;
		dw_dc[3] = ty;
		dw_dr[0] = -(1.0 - tx);
		dw_dr[1] = -tx;
		dw_dr[2] = (1.0 - tx);
		dw_dr[3] = tx;

		for (k = 0; k < 4; k++)
		{
			if (isnan(vals[k]))
			{
				/* Tolerate tiny inverse-transform rounding (e.g. 0.4999999851 at cell edges). */
				if (w[k] > 1e-6)
					return false;
				continue;
			}
			sum += w[k] * vals[k];
			wsum += w[k];
			dsum_dc += dw_dc[k] * vals[k];
			dwsum_dc += dw_dc[k];
			dsum_dr += dw_dr[k] * vals[k];
			dwsum_dr += dw_dr[k];
		}

		if (wsum <= 0.0)
			return false;

		z = sum / wsum;
		dz_dc = (dsum_dc * wsum - sum * dwsum_dc) / (wsum * wsum);
		dz_dr = (dsum_dr * wsum - sum * dwsum_dr) / (wsum * wsum);

		if (isnan(vals[0]) || isnan(vals[1]) || isnan(vals[2]) || isnan(vals[3]))
		{
			ortho_dsm_gradient_cell(dc, (int32_t)floor(fx), (int32_t)floor(fy), igt, zx_out, zy_out);
			*z_out = z;
			return true;
		}
	}

	*z_out = z;
	*zx_out = dz_dc * igt[1] + dz_dr * igt[4];
	*zy_out = dz_dc * igt[2] + dz_dr * igt[5];
	return true;
}

/* Exact Amanatides-Woo 2D grid traversal from target (start_fx, start_fy, start_z)
 * toward camera (cam_fx, cam_fy, cam_z). Never skips intersected terrain cells, and
 * uses the 16x16 block-max pyramid with strict forward progress. */
static bool
ortho_is_occluded(const struct ortho_dsm_cache *dc,
		  double start_fx,
		  double start_fy,
		  double start_z,
		  double cam_fx,
		  double cam_fy,
		  double cam_z,
		  bool bilinear_dsm,
		  bool *interrupted)
{
	double dfx = cam_fx - start_fx;
	double dfy = cam_fy - start_fy;
	double dz = cam_z - start_z;
	double dist_px = hypot(dfx, dfy);

	double lx0 = start_fx - (double)dc->x0;
	double ly0 = start_fy - (double)dc->y0;
	bool has_dx = fabs(dfx) > 1e-12;
	bool has_dy = fabs(dfy) > 1e-12;
	double inv_dx = has_dx ? (1.0 / dfx) : 0.0;
	double inv_dy = has_dy ? (1.0 / dfy) : 0.0;

	double t_min, t_max;
	int32_t cx, cy;
	int32_t step_x = dfx >= 0.0 ? 1 : -1;
	int32_t step_y = dfy >= 0.0 ? 1 : -1;
	double t_delta_x = has_dx ? fabs(inv_dx) : DBL_MAX;
	double t_delta_y = has_dy ? fabs(inv_dy) : DBL_MAX;
	double t_next_x, t_next_y, t;
	/* Tight translation-invariant vertical tolerance (independent of absolute elevation datum) */
	double tol = 1e-6 * fmax(1.0, fabs(dz));
	double max_z = dc->max_z;
	double eps_t = 1e-12;
	uint32_t steps = 0;

	if (interrupted)
		*interrupted = false;

	if (dist_px <= 1e-9)
		return false;

	if (bilinear_dsm)
	{
		t_min = 1e-9;
		t_max = 1.0;
	}
	else
	{
		/* Start immediately upon exiting the origin DSM cell so adjacent ridges
		 * right next to the target cell are never skipped. */
		int32_t start_cx = (int32_t)floor(lx0);
		int32_t start_cy = (int32_t)floor(ly0);
		double t_exit_x =
		    has_dx ? (((double)(dfx >= 0.0 ? (start_cx + 1) : start_cx) - lx0) * inv_dx) : DBL_MAX;
		double t_exit_y =
		    has_dy ? (((double)(dfy >= 0.0 ? (start_cy + 1) : start_cy) - ly0) * inv_dy) : DBL_MAX;
		t_min = ((t_exit_x < t_exit_y) ? t_exit_x : t_exit_y) + 1e-9;
		t_max = 1.0 - (0.5 / dist_px);
	}
	if (t_min < 0.0)
		t_min = 0.0;
	if (t_min >= t_max)
		return false;

	/* Clip [t_min, t_max] to cache bounds [0, w] x [0, h] */
	if (has_dx)
	{
		double tx1 = (0.0 - lx0) * inv_dx;
		double tx2 = ((double)dc->w - lx0) * inv_dx;
		if (tx1 > tx2)
		{
			double tmp = tx1;
			tx1 = tx2;
			tx2 = tmp;
		}
		if (tx1 > t_min)
			t_min = tx1;
		if (tx2 < t_max)
			t_max = tx2;
	}
	else if (lx0 < 0.0 || lx0 >= (double)dc->w)
	{
		return false;
	}

	if (has_dy)
	{
		double ty1 = (0.0 - ly0) * inv_dy;
		double ty2 = ((double)dc->h - ly0) * inv_dy;
		if (ty1 > ty2)
		{
			double tmp = ty1;
			ty1 = ty2;
			ty2 = tmp;
		}
		if (ty1 > t_min)
			t_min = ty1;
		if (ty2 < t_max)
			t_max = ty2;
	}
	else if (ly0 < 0.0 || ly0 >= (double)dc->h)
	{
		return false;
	}

	if (t_min >= t_max)
		return false;

	cx = ortho_clamp_i32(floor(lx0 + dfx * t_min), 0, (int32_t)dc->w - 1);
	cy = ortho_clamp_i32(floor(ly0 + dfy * t_min), 0, (int32_t)dc->h - 1);
	t_next_x = has_dx ? (((double)(dfx >= 0.0 ? (cx + 1) : cx) - lx0) * inv_dx) : DBL_MAX;
	t_next_y = has_dy ? (((double)(dfy >= 0.0 ? (cy + 1) : cy) - ly0) * inv_dy) : DBL_MAX;
	t = t_min;

	while (t < t_max && cx >= 0 && cy >= 0 && (uint32_t)cx < dc->w && (uint32_t)cy < dc->h)
	{
		double t_ray_enter = t;
		double z_ray_enter = start_z + dz * t_ray_enter;
		double t_cell_exit, t_mid;
		if ((++steps & 1023U) == 0U)
		{
			LW_ON_INTERRUPT({
				if (interrupted)
					*interrupted = true;
				return false;
			});
		}
		if (dz > 0.0 && z_ray_enter > max_z + tol)
			return false;

		/* Fast 16x16 block-max skip with strict forward progress */
		if (dc->block_max)
		{
			uint32_t bx = (uint32_t)cx >> ORTHO_BLOCK_SHIFT;
			uint32_t by = (uint32_t)cy >> ORTHO_BLOCK_SHIFT;
			double bm = dc->block_max[(size_t)by * dc->bw + bx];
			double t_exit = t_max;
			double z_exit, z_lo;

			if (has_dx)
			{
				double ex = (dfx > 0.0) ? (double)((bx + 1) << ORTHO_BLOCK_SHIFT)
							: (double)(bx << ORTHO_BLOCK_SHIFT);
				double te = (ex - lx0) * inv_dx;
				if (te < t_exit)
					t_exit = te;
			}
			if (has_dy)
			{
				double ey = (dfy > 0.0) ? (double)((by + 1) << ORTHO_BLOCK_SHIFT)
							: (double)(by << ORTHO_BLOCK_SHIFT);
				double te = (ey - ly0) * inv_dy;
				if (te < t_exit)
					t_exit = te;
			}

			z_exit = start_z + dz * t_exit;
			z_lo = (z_ray_enter < z_exit) ? z_ray_enter : z_exit;
			if (t_exit > t + eps_t && (isnan(bm) || z_lo > (double)bm + tol))
			{
				t = t_exit + eps_t;
				if (t >= t_max)
					break;
				cx = ortho_clamp_i32(floor(lx0 + dfx * t), 0, (int32_t)dc->w - 1);
				cy = ortho_clamp_i32(floor(ly0 + dfy * t), 0, (int32_t)dc->h - 1);
				t_next_x = has_dx ? (((double)(dfx >= 0.0 ? (cx + 1) : cx) - lx0) * inv_dx) : DBL_MAX;
				t_next_y = has_dy ? (((double)(dfy >= 0.0 ? (cy + 1) : cy) - ly0) * inv_dy) : DBL_MAX;
				continue;
			}
		}

		t_cell_exit = (t_next_x < t_next_y) ? t_next_x : t_next_y;
		if (t_cell_exit > t_max)
			t_cell_exit = t_max;
		/* Compare terrain height against the ray height at the cell midpoint.
		 * In custom bilinear output mode, sample the same bilinear DSM surface so
		 * sub-cell output points never self-occlude on coarse DSM step edges. */
		t_mid = 0.5 * (t_ray_enter + t_cell_exit);

		if (bilinear_dsm)
		{
			/* Split the cell segment at bilinear stencil half-cell boundaries so
			 * each sub-interval stays inside one bilinear quad; check exact quadratic
			 * maxima for valid quads and 3-point weighted average on partial NODATA. */
			double knots[4];
			uint32_t nk = 0;
			uint32_t i;
			knots[nk++] = t_ray_enter;
			if (has_dx)
			{
				double thx = ((double)cx + 0.5 - lx0) * inv_dx;
				if (thx > t_ray_enter + 1e-12 && thx < t_cell_exit - 1e-12)
					knots[nk++] = thx;
			}
			if (has_dy)
			{
				double thy = ((double)cy + 0.5 - ly0) * inv_dy;
				if (thy > t_ray_enter + 1e-12 && thy < t_cell_exit - 1e-12)
					knots[nk++] = thy;
			}
			knots[nk++] = t_cell_exit;
			if (nk == 4 && knots[1] > knots[2])
			{
				double tmp = knots[1];
				knots[1] = knots[2];
				knots[2] = tmp;
			}

			for (i = 0; i + 1 < nk; i++)
			{
				double t0 = knots[i];
				double t1 = knots[i + 1];
				double L = t1 - t0;
				double t_m = 0.5 * (t0 + t1);
				int32_t gx = dc->x0 + cx;
				int32_t gy = dc->y0 + cy;
				int32_t sx0 = gx + (((start_fx - ((double)gx + 0.5)) + dfx * t_m) < 0.0 ? -1 : 0);
				int32_t sy0 = gy + (((start_fy - ((double)gy + 0.5)) + dfy * t_m) < 0.0 ? -1 : 0);
				double z00 = ortho_dsm_at(dc, sx0, sy0);
				double z10 = ortho_dsm_at(dc, sx0 + 1, sy0);
				double z01 = ortho_dsm_at(dc, sx0, sy0 + 1);
				double z11 = ortho_dsm_at(dc, sx0 + 1, sy0 + 1);

				if (!isnan(z00) && !isnan(z10) && !isnan(z01) && !isnan(z11))
				{
					double u0 = (start_fx - ((double)sx0 + 0.5)) + dfx * t0;
					double v0 = (start_fy - ((double)sy0 + 0.5)) + dfy * t0;
					double c0 = z00;
					double c1 = z10 - z00;
					double c2 = z01 - z00;
					double c3 = z00 - z10 - z01 + z11;
					double A = c3 * dfx * dfy;
					double B = (c1 + c3 * v0) * dfx + (c2 + c3 * u0) * dfy - dz;
					double C = c0 + c1 * u0 + c2 * v0 + c3 * u0 * v0 - (start_z + dz * t0);
					if (C > tol || C + B * L + A * L * L > tol)
						return true;
					if (A < -1e-18)
					{
						double dt = -B / (2.0 * A);
						if (dt > 0.0 && dt < L && (C + B * dt + A * dt * dt) > tol)
							return true;
					}
				}
				else
				{
					/* Exact degree-3 test over [0, L]: since wsum(dt) > 0 on valid
					 * segments, zsum/wsum > r(dt) iff P(dt) = zsum - wsum*r > 0.
					 * Check endpoints and the real roots of quadratic P'(dt) = 0. */
					double u0 = (start_fx - ((double)sx0 + 0.5)) + dfx * t0;
					double v0 = (start_fy - ((double)sy0 + 0.5)) + dfy * t0;
					double zv[4] = {z00, z10, z01, z11};
					double a[4] = {1.0 - u0, u0, 1.0 - u0, u0};
					double b[4] = {-dfx, dfx, -dfx, dfx};
					double c[4] = {1.0 - v0, 1.0 - v0, v0, v0};
					double d[4] = {-dfy, -dfy, dfy, dfy};
					double W0 = 0.0, W1 = 0.0, W2 = 0.0;
					double Z1 = 0.0, Z2 = 0.0;
					double R0 = start_z + dz * t0 + tol;
					double R1 = dz;
					double p1, p2, p3, A_d, B_d, C_d;
					double dts[4];
					uint32_t ndt = 0, k, s;

					for (k = 0; k < 4; k++)
					{
						double w0, w1, w2;
						if (isnan(zv[k]))
							continue;
						w0 = a[k] * c[k];
						w1 = a[k] * d[k] + b[k] * c[k];
						w2 = b[k] * d[k];
						W0 += w0;
						W1 += w1;
						W2 += w2;
						Z1 += zv[k] * w1;
						Z2 += zv[k] * w2;
					}
					p1 = Z1 - W1 * R0 - W0 * R1;
					p2 = Z2 - W2 * R0 - W1 * R1;
					p3 = -W2 * R1;
					A_d = 3.0 * p3;
					B_d = 2.0 * p2;
					C_d = p1;

					dts[ndt++] = 0.0;
					dts[ndt++] = L;
					if (fabs(A_d) > 1e-18)
					{
						double disc = B_d * B_d - 4.0 * A_d * C_d;
						if (disc >= 0.0)
						{
							double sdisc = sqrt(disc);
							double q = -0.5 * (B_d + (B_d >= 0.0 ? sdisc : -sdisc));
							double r1 =
							    (fabs(q) > 1e-30) ? (q / A_d) : (-B_d / (2.0 * A_d));
							double r2 = (fabs(q) > 1e-30) ? (C_d / q) : r1;
							if (r1 > 0.0 && r1 < L)
								dts[ndt++] = r1;
							if (r2 > 0.0 && r2 < L && r2 != r1)
								dts[ndt++] = r2;
						}
					}
					else if (fabs(B_d) > 1e-18)
					{
						double r1 = -C_d / B_d;
						if (r1 > 0.0 && r1 < L)
							dts[ndt++] = r1;
					}

					for (s = 0; s < ndt; s++)
					{
						double dt = dts[s];
						double t_s = t0 + dt;
						double u = u0 + dt * dfx;
						double v = v0 + dt * dfy;
						double w[4] = {
						    (1.0 - u) * (1.0 - v), u * (1.0 - v), (1.0 - u) * v, u * v};
						double wsum = 0.0, zsum = 0.0;
						double z_ray_s = start_z + dz * t_s;
						for (k = 0; k < 4; k++)
						{
							if (!isnan(zv[k]) && w[k] > 0.0)
							{
								wsum += w[k];
								zsum += w[k] * zv[k];
							}
						}
						if (wsum > 0.0 && (zsum - wsum * (z_ray_s + tol)) > 0.0)
							return true;
					}
				}
			}
		}
		else
		{
			double z_ray_mid = start_z + dz * t_mid;
			double z_terrain = dc->z[(size_t)cy * dc->w + (uint32_t)cx];
			if (!isnan(z_terrain) && z_terrain > z_ray_mid + tol)
				return true;
		}

		if (t_next_x < t_next_y)
		{
			t = t_next_x;
			t_next_x += t_delta_x;
			cx += step_x;
		}
		else if (t_next_y < t_next_x)
		{
			t = t_next_y;
			t_next_y += t_delta_y;
			cy += step_y;
		}
		else
		{
			t = t_next_x;
			t_next_x += t_delta_x;
			t_next_y += t_delta_y;
			cx += step_x;
			cy += step_y;
		}
	}

	return false;
}

/*
 * Project a DSM surface point X = (x, y, z) with slope (zx, zy) into the photo.
 * Rejects points behind the camera (zc <= 0), on back-facing slopes
 * (facing <= 0), outside [0, src_w) x [0, src_h), or exceeding max_pixel_size.
 *
 * Geometric derivation of the 4 quality bands (gsd_perp_m, gsd_para_m,
 * off_normal_deg, slant_range):
 *   - Let p = X - C, upward surface normal n = (-zx, -zy, 1) with length
 *     normal_len = ||n||, and facing = -dot(p, n) = px*zx + py*zy - pz.
 *   - In camera frame, ray q = (xn, yn, 1) and normal n_c = (nu, nv, nw) satisfy
 *     dot(q, n_c) = -den where den = facing / zc > 0.
 *   - Differentiating the ray/tangent-plane intersection wrt pixel (u, v) gives
 *     Jacobian J = (depth_gsd / den) * [c_u, c_v] with columns
 *       c_u = den*e_u + nu*q,  c_v = den*e_v + nv*q,  depth_gsd = zc / focal_px.
 *   - Its larger singular value yields the worst-case stretch GSD:
 *       gsd_para_m = depth_gsd * (sigma_max / den).
 *   - Because c_u x c_v = -den * n_c has length den * normal_len, the smaller
 *     singular value satisfies sigma_min = den * normal_len / sigma_max, giving
 *       gsd_perp_m = depth_gsd * (normal_len / sigma_max).
 *   - Incidence angle off the surface normal is acos(den / (normal_len * ||q||)):
 *     0 deg = perpendicular to the slope, 90 deg = grazing horizon.
 *   - Slant range is the Euclidean camera-to-ground distance zc * ||q|| = ||X - C||
 *     in the common horizontal/vertical CRS units (independent of surface tilt).
 */
static bool
ortho_project_point(const struct ortho_basis *b,
		    const rt_ortho_camera *cam,
		    uint16_t src_w,
		    uint16_t src_h,
		    double x,
		    double y,
		    double z,
		    double zx,
		    double zy,
		    double *u_out,
		    double *v_out,
		    struct ortho_quality *quality)
{
	double px = x - cam->cam_x;
	double py = y - cam->cam_y;
	double pz = z - cam->cam_z;
	double facing = px * zx + py * zy - pz;
	double zc = px * b->fx + py * b->fy + pz * b->fz;
	double depth_gsd, inv_zc, xn, yn, u, v;
	double max_gsd_tol = cam->max_pixel_size * (1.0 + 1e-12);

	if (!(facing > 0.0) || !(zc > 1e-6))
		return false;

	/* The tangent plane has a direction at constant camera depth, whose GSD
	 * is depth/focal length. This bounds the largest GSD from below. */
	depth_gsd = zc / b->focal_px;
	if (cam->max_pixel_size > 0.0 && depth_gsd > max_gsd_tol)
		return false;

	inv_zc = 1.0 / zc;
	xn = (px * b->rx + py * b->ry + pz * b->rz) * inv_zc;
	yn = (px * b->dx + py * b->dy + pz * b->dz) * inv_zc;
	u = b->cx + b->focal_px * xn;
	v = b->cy + b->focal_px * yn;
	if (!(u >= 0.0 && u < (double)src_w && v >= 0.0 && v < (double)src_h))
		return false;

	if (cam->max_pixel_size > 0.0 || quality)
	{
		/* Form the 2x2 Gram matrix G = [c_u, c_v]^T [c_u, c_v] with den factored
		 * out to avoid premature division near grazing slopes. The larger
		 * eigenvalue gives sigma^2 = 0.5 * (a + c + hypot(a - c, 2*b_dot)). */
		double nu = -zx * b->rx - zy * b->ry + b->rz;
		double nv = -zx * b->dx - zy * b->dy + b->dz;
		double den = facing * inv_zc;
		double ux = den + xn * nu, uy = yn * nu;
		double vx = xn * nv, vy = den + yn * nv;
		double a = ux * ux + uy * uy + nu * nu;
		double c = vx * vx + vy * vy + nv * nv;
		double b_dot = ux * vx + uy * vy + nu * nv;
		double sigma = sqrt(0.5 * (a + c + hypot(a - c, 2.0 * b_dot)));
		double gsd_para = depth_gsd * (sigma / den);

		if (!isfinite(gsd_para) || (cam->max_pixel_size > 0.0 && gsd_para > max_gsd_tol))
			return false;

		if (quality)
		{
			double normal_len = hypot(hypot(zx, zy), 1.0);
			double ray_len = hypot(hypot(xn, yn), 1.0);
			double cos_normal = (den / normal_len) / ray_len;

			/* Cross-product identity: ||c_u x c_v|| = den * normal_len = sigma_max * sigma_min. */
			quality->bands[ORTHO_GSD_PERP_M] = (float)(depth_gsd * (normal_len / sigma));
			quality->bands[ORTHO_GSD_PARA_M] = (float)gsd_para;
			quality->bands[ORTHO_OFF_NORMAL_DEG] = (float)rad2deg(acos(fmin(1.0, cos_normal)));
			quality->bands[ORTHO_SLANT_RANGE] = (float)(zc * ray_len);
		}
	}

	*u_out = u;
	*v_out = v;
	return true;
}

static rt_raster
ortho_empty_raster(int32_t srid)
{
	rt_raster empty = rt_raster_new(0, 0);
	if (empty)
		rt_raster_set_srid(empty, srid);
	return empty;
}

static void
ortho_valid_map_free(struct ortho_valid_map *vm)
{
	if (vm->u)
		rtdealloc(vm->u);
	if (vm->v)
		rtdealloc(vm->v);
	if (vm->quality)
		rtdealloc(vm->quality);
	if (vm->valid)
		rtdealloc(vm->valid);
	memset(vm, 0, sizeof(*vm));
}

static bool
ortho_valid_map_alloc(struct ortho_valid_map *vm, int32_t x0, int32_t y0, uint32_t w, uint32_t h, bool include_quality)
{
	size_t n = (size_t)w * (size_t)h;
	memset(vm, 0, sizeof(*vm));
	vm->x0 = x0;
	vm->y0 = y0;
	vm->w = w;
	vm->h = h;
	vm->u = rtalloc(sizeof(double) * n);
	vm->v = rtalloc(sizeof(double) * n);
	vm->valid = rtalloc(n);
	if (include_quality)
		vm->quality = rtalloc(sizeof(*vm->quality) * n);
	if (!vm->u || !vm->v || !vm->valid || (include_quality && !vm->quality))
	{
		ortho_valid_map_free(vm);
		return false;
	}
	memset(vm->valid, 0, n);
	vm->min_ox = INT32_MAX;
	vm->min_oy = INT32_MAX;
	vm->max_ox = INT32_MIN;
	vm->max_oy = INT32_MIN;
	return true;
}

static void
ortho_valid_map_record(struct ortho_valid_map *vm,
		       size_t pos,
		       int32_t ox,
		       int32_t oy,
		       double u,
		       double v,
		       const struct ortho_quality *quality)
{
	vm->u[pos] = u;
	vm->v[pos] = v;
	if (vm->quality)
		vm->quality[pos] = *quality;
	vm->valid[pos] = 1;
	vm->valid_count++;
	if (ox < vm->min_ox)
		vm->min_ox = ox;
	if (ox > vm->max_ox)
		vm->max_ox = ox;
	if (oy < vm->min_oy)
		vm->min_oy = oy;
	if (oy > vm->max_oy)
		vm->max_oy = oy;
}

static void
ortho_seed_bbox_pt(double wx, double wy, double *min_wx, double *max_wx, double *min_wy, double *max_wy, bool *any_seed)
{
	if (!isfinite(wx) || !isfinite(wy))
		return;
	if (wx < *min_wx)
		*min_wx = wx;
	if (wx > *max_wx)
		*max_wx = wx;
	if (wy < *min_wy)
		*min_wy = wy;
	if (wy > *max_wy)
		*max_wy = wy;
	*any_seed = true;
}

static void
ortho_expand_bbox_frustum(const struct ortho_basis *b,
			  const rt_ortho_camera *cam,
			  uint16_t src_w,
			  uint16_t src_h,
			  double min_z,
			  double max_z,
			  double max_r,
			  double *min_wx,
			  double *max_wx,
			  double *min_wy,
			  double *max_wy,
			  bool *any_seed)
{
	/* Bound the exact 5-vertex camera frustum pyramid truncated at depth d_max
	 * and clipped against the horizontal DSM elevation slab [min_z, max_z]. */
	double d_max = max_r;
	double V[5][3];
	const double cu[4] = {0.0, (double)src_w, (double)src_w, 0.0};
	const double cv[4] = {0.0, 0.0, (double)src_h, (double)src_h};
	static const uint8_t edges[8][2] = {{0, 1}, {0, 2}, {0, 3}, {0, 4}, {1, 2}, {2, 3}, {3, 4}, {4, 1}};
	const double z_planes[2] = {min_z, max_z};
	uint32_t i, e;

	if (cam->max_pixel_size > 0.0)
	{
		double d_gsd = b->focal_px * cam->max_pixel_size * (1.0 + 1e-12);
		if (d_gsd < d_max)
			d_max = d_gsd;
	}
	d_max *= (1.0 + 1e-9);

	V[0][0] = cam->cam_x;
	V[0][1] = cam->cam_y;
	V[0][2] = cam->cam_z;

	for (i = 0; i < 4; i++)
	{
		double xn = (cu[i] - b->cx) / b->focal_px;
		double yn = (cv[i] - b->cy) / b->focal_px;
		V[i + 1][0] = cam->cam_x + d_max * (b->fx + xn * b->rx + yn * b->dx);
		V[i + 1][1] = cam->cam_y + d_max * (b->fy + xn * b->ry + yn * b->dy);
		V[i + 1][2] = cam->cam_z + d_max * (b->fz + xn * b->rz + yn * b->dz);
	}

	for (i = 0; i < 5; i++)
	{
		if (V[i][2] >= min_z && V[i][2] <= max_z)
			ortho_seed_bbox_pt(V[i][0], V[i][1], min_wx, max_wx, min_wy, max_wy, any_seed);
	}

	for (e = 0; e < 8; e++)
	{
		uint32_t a = edges[e][0];
		uint32_t bb = edges[e][1];
		double dz_e = V[bb][2] - V[a][2];
		uint32_t p;
		if (fabs(dz_e) <= 1e-15)
			continue;
		for (p = 0; p < 2; p++)
		{
			double zp = z_planes[p];
			if ((V[a][2] - zp) * (V[bb][2] - zp) <= 0.0)
			{
				double t = (zp - V[a][2]) / dz_e;
				if (t < 0.0)
					t = 0.0;
				else if (t > 1.0)
					t = 1.0;
				ortho_seed_bbox_pt(V[a][0] + t * (V[bb][0] - V[a][0]),
						   V[a][1] + t * (V[bb][1] - V[a][1]),
						   min_wx,
						   max_wx,
						   min_wy,
						   max_wy,
						   any_seed);
			}
		}
	}
}

/*
 * Inverse-projection pixel sampling pass: for every valid output cell mapped to
 * source coordinates (u, v) in vm, sample each source band via RT_BILINEAR or
 * RT_NEAREST (falling back to RT_NEAREST on 1-bit PT_1BB bands) and write the
 * result through rt_band_write_masked.
 *
 * NODATA invariants:
 *   - Unmapped cells, off-image edges, and source NODATA samples set valid=0.
 *   - Source NODATA values are preserved unless bilinear interpolation produces
 *     a valid sample colliding with that marker (nd_collision), in which case
 *     the output band clears hasnodata so rt_band_write_masked selects a free
 *     value without silently punching holes in valid imagery.
 *   - Optional quality bands (PT_32BF, NODATA=-1) are populated only at pixels
 *     where at least one source band yielded a valid sample.
 */
static bool
ortho_fill_output(rt_raster src,
		  rt_raster out,
		  const struct ortho_valid_map *vm,
		  const rt_ortho_camera *cam,
		  char *err_msg,
		  size_t err_msg_sz)
{
	uint16_t nbands = rt_raster_get_num_bands(src);
	uint16_t out_w = rt_raster_get_width(out);
	uint16_t out_h = rt_raster_get_height(out);
	uint16_t src_w = rt_raster_get_width(src);
	uint16_t src_h = rt_raster_get_height(src);
	double u_max = (double)src_w - 1e-9;
	double v_max = (double)src_h - 1e-9;
	size_t ncells = (size_t)out_w * (size_t)out_h;

	double *vals = rtalloc(sizeof(double) * ncells);
	uint8_t *valid = rtalloc(ncells);
	uint8_t *any_src_valid = cam->include_quality_bands ? rtalloc(ncells) : NULL;
	uint16_t b;
	if (!vals || !valid || (cam->include_quality_bands && !any_src_valid))
	{
		if (vals)
			rtdealloc(vals);
		if (valid)
			rtdealloc(valid);
		if (any_src_valid)
			rtdealloc(any_src_valid);
		ortho_set_err(err_msg, err_msg_sz, "Out of memory allocating output band buffers");
		return false;
	}
	if (any_src_valid)
		memset(any_src_valid, 0, ncells);

	for (b = 0; b < nbands; b++)
	{
		rt_band src_band = rt_raster_get_band(src, b);
		rt_band dst_band;
		rt_pixtype pt;
		rt_resample_type band_resample;
		bool src_has_nd;
		double nodata = 0.0;
		int idx;
		bool any_missing = false;
		bool all_nodata = true;
		bool nd_collision = false;
		bool exhausted = false;
		uint16_t oy;

		if (!src_band)
		{
			rtdealloc(vals);
			rtdealloc(valid);
			if (any_src_valid)
				rtdealloc(any_src_valid);
			ortho_set_err(err_msg, err_msg_sz, "Could not read source raster band");
			return false;
		}
		pt = rt_band_get_pixtype(src_band);
		/* Keep 1-bit boolean bands exact by sampling nearest-neighbor instead of
		 * interpolating fractional values that collide with the binary range. */
		band_resample = (pt == PT_1BB && cam->resample == RT_BILINEAR) ? RT_NEAREST : cam->resample;
		src_has_nd = rt_band_get_hasnodata_flag(src_band);
		if (src_has_nd)
			rt_band_get_nodata(src_band, &nodata);

		/* Preserve source NODATA when set; otherwise leave unmarked so rt_band_write_masked
		 * chooses a collision-free marker without clobbering valid black (0) pixels. */
		idx = rt_raster_generate_new_band(out, pt, 0.0, src_has_nd ? 1 : 0, nodata, (int)b);
		if (idx < 0)
		{
			rtdealloc(vals);
			rtdealloc(valid);
			if (any_src_valid)
				rtdealloc(any_src_valid);
			ortho_set_err(err_msg, err_msg_sz, "Could not allocate output raster band");
			return false;
		}
		dst_band = rt_raster_get_band(out, (uint16_t)idx);

		for (oy = 0; oy < out_h; oy++)
		{
			int32_t ly = (vm->min_oy + (int32_t)oy) - vm->y0;
			size_t vm_row = (size_t)ly * vm->w;
			size_t out_row = (size_t)oy * out_w;
			uint16_t ox;
			LW_ON_INTERRUPT({
				rtdealloc(vals);
				rtdealloc(valid);
				if (any_src_valid)
					rtdealloc(any_src_valid);
				ortho_set_err(err_msg, err_msg_sz, "Interrupted while resampling orthorectified image");
				return false;
			});
			for (ox = 0; ox < out_w; ox++)
			{
				int32_t lx = (vm->min_ox + (int32_t)ox) - vm->x0;
				size_t vpos = vm_row + (uint32_t)lx;
				size_t opos = out_row + ox;
				double u, v, val = 0.0;
				bool is_nd = false;
				if (!vm->valid[vpos])
				{
					valid[opos] = 0;
					vals[opos] = 0.0;
					any_missing = true;
					continue;
				}

				u = vm->u[vpos];
				v = vm->v[vpos];
				if (u > u_max)
					u = u_max;
				if (v > v_max)
					v = v_max;

				if (!rt_band_get_pixel_resample(src_band, u, v, band_resample, &val, &is_nd))
				{
					rtdealloc(vals);
					rtdealloc(valid);
					if (any_src_valid)
						rtdealloc(any_src_valid);
					ortho_set_err(err_msg, err_msg_sz, "Failed reading source raster pixel value");
					return false;
				}
				if (is_nd)
				{
					valid[opos] = 0;
					vals[opos] = 0.0;
					any_missing = true;
					continue;
				}
				/* Round interpolated integer pixels so constant-value regions like
				 * 0.9999999999999999 are not truncated down to 0 by rt_band_set_pixel. */
				if (band_resample == RT_BILINEAR && pt != PT_32BF && pt != PT_64BF && pt != PT_16BF)
					val = round(val);
				if (pt == PT_16BF)
					rt_util_clamp_nodata(pt, val, &val);
				/* If bilinear interpolation produces a valid sample that collides with the
				 * source NODATA marker (e.g. mean of -1 and 1 with NODATA=0), let
				 * rt_band_write_masked pick a collision-free marker instead of losing it. */
				if (band_resample == RT_BILINEAR && src_has_nd &&
				    rt_band_clamped_value_is_nodata(src_band, val))
					nd_collision = true;
				valid[opos] = 1;
				vals[opos] = val;
				if (any_src_valid)
					any_src_valid[opos] = 1;
				all_nodata = false;
			}
		}

		if (nd_collision)
			rt_band_set_hasnodata_flag(dst_band, 0);

		if (!rt_band_write_masked(dst_band, vals, valid, any_missing, all_nodata, &exhausted))
		{
			rtdealloc(vals);
			rtdealloc(valid);
			if (any_src_valid)
				rtdealloc(any_src_valid);
			ortho_set_err(err_msg,
				      err_msg_sz,
				      exhausted ? "Pixel type has no free value to represent NODATA"
						: "Could not write output raster band");
			return false;
		}
	}

	rtdealloc(vals);
	rtdealloc(valid);

	if (cam->include_quality_bands)
	{
		rt_band qbands[ORTHO_QUALITY_BANDS];
		float *qdata[ORTHO_QUALITY_BANDS];
		bool any_written = false;
		int q;
		uint16_t oy;

		for (q = 0; q < ORTHO_QUALITY_BANDS; q++)
		{
			int idx = rt_raster_generate_nodata_band(out, PT_32BF, ORTHO_QUALITY_NODATA, nbands + q);
			if (idx < 0)
			{
				rtdealloc(any_src_valid);
				ortho_set_err(err_msg, err_msg_sz, "Could not allocate quality output band");
				return false;
			}
			qbands[q] = rt_raster_get_band(out, (uint16_t)idx);
			qdata[q] = (float *)rt_band_get_data(qbands[q]);
		}
		for (oy = 0; oy < out_h; oy++)
		{
			int32_t ly = (vm->min_oy + (int32_t)oy) - vm->y0;
			size_t vm_row = (size_t)ly * vm->w;
			size_t out_row = (size_t)oy * out_w;
			uint16_t ox;
			LW_ON_INTERRUPT({
				rtdealloc(any_src_valid);
				ortho_set_err(
				    err_msg, err_msg_sz, "Interrupted while writing orthorectification quality bands");
				return false;
			});
			for (ox = 0; ox < out_w; ox++)
			{
				int32_t lx = (vm->min_ox + (int32_t)ox) - vm->x0;
				size_t vpos = vm_row + (uint32_t)lx;
				size_t opos = out_row + ox;
				const struct ortho_quality *quality = &vm->quality[vpos];
				if (!vm->valid[vpos] || !any_src_valid[opos])
					continue;
				for (q = 0; q < ORTHO_QUALITY_BANDS; q++)
				{
					if (qdata[q])
						qdata[q][opos] = quality->bands[q];
					else
						rt_band_set_pixel(qbands[q], (int)ox, (int)oy, quality->bands[q], NULL);
				}
				any_written = true;
			}
		}
		if (any_written)
			for (q = 0; q < ORTHO_QUALITY_BANDS; q++)
				rt_band_set_isnodata_flag(qbands[q], 0);
		rtdealloc(any_src_valid);
	}

	return true;
}

rt_raster
rt_raster_orthorectify(rt_raster src,
		       rt_raster dsm,
		       int dsm_band_idx,
		       const rt_ortho_camera *cam,
		       bool *failed,
		       char *err_msg,
		       size_t err_msg_sz)
{
	uint16_t src_w, src_h, nbands, dsm_w, dsm_h;
	int32_t dsm_srid;
	rt_band dsm_band;
	double dsm_gt[6], dsm_igt[6], out_gt[6];
	struct ortho_basis basis;
	double cam_fx = 0.0, cam_fy = 0.0;
	int32_t dsm_max_x, dsm_max_y;
	int32_t win_x0 = 0, win_y0 = 0, win_x1, win_y1;
	struct ortho_dsm_cache dc;
	struct ortho_valid_map vm;
	int64_t out_w64, out_h64;
	rt_raster out;

	if (failed)
		*failed = false;

	if (!src || !dsm || !cam)
	{
		if (failed)
			*failed = true;
		ortho_set_err(err_msg, err_msg_sz, "NULL raster or camera input");
		return NULL;
	}

	src_w = rt_raster_get_width(src);
	src_h = rt_raster_get_height(src);
	nbands = rt_raster_get_num_bands(src);
	dsm_w = rt_raster_get_width(dsm);
	dsm_h = rt_raster_get_height(dsm);
	dsm_srid = rt_raster_get_srid(dsm);

	if (src_w == 0 || src_h == 0 || nbands == 0 || dsm_w == 0 || dsm_h == 0)
		return ortho_empty_raster(dsm_srid);

	if (cam->include_quality_bands && nbands > UINT16_MAX - ORTHO_QUALITY_BANDS)
	{
		if (failed)
			*failed = true;
		ortho_set_err(err_msg, err_msg_sz, "Adding quality bands would exceed maximum raster band count");
		return NULL;
	}

	if (dsm_band_idx < 0 || dsm_band_idx >= rt_raster_get_num_bands(dsm))
	{
		if (failed)
			*failed = true;
		ortho_set_err(err_msg, err_msg_sz, "DSM band index out of range");
		return NULL;
	}

	if (!isfinite(cam->cam_x) || !isfinite(cam->cam_y) || !isfinite(cam->cam_z) || !isfinite(cam->yaw_deg) ||
	    !isfinite(cam->pitch_deg) || !isfinite(cam->roll_deg) || !isfinite(cam->focal_px) || cam->focal_px <= 0.0 ||
	    !isfinite(cam->max_pixel_size) || cam->max_pixel_size < 0.0 || !isfinite(cam->out_pixel_size) ||
	    cam->out_pixel_size < 0.0)
	{
		if (failed)
			*failed = true;
		ortho_set_err(err_msg, err_msg_sz, "Invalid non-finite or non-positive camera parameter");
		return NULL;
	}

	dsm_band = rt_raster_get_band(dsm, (uint16_t)dsm_band_idx);
	if (!dsm_band)
	{
		if (failed)
			*failed = true;
		ortho_set_err(err_msg, err_msg_sz, "Could not read DSM band");
		return NULL;
	}

	rt_raster_get_geotransform_matrix(dsm, dsm_gt);
	if (!rt_raster_get_inverse_geotransform_matrix(dsm, dsm_gt, dsm_igt))
	{
		if (failed)
			*failed = true;
		ortho_set_err(err_msg, err_msg_sz, "DSM geotransform is singular");
		return NULL;
	}

	ortho_build_basis(cam, src_w, src_h, &basis);

	if (!rt_raster_geopoint_to_rasterpoint(dsm, cam->cam_x, cam->cam_y, &cam_fx, &cam_fy, dsm_igt))
	{
		if (failed)
			*failed = true;
		ortho_set_err(err_msg, err_msg_sz, "Could not transform camera position to DSM grid");
		return NULL;
	}

	/* Restrict DSM caching window safely (never casting out-of-range doubles to int32_t).
	 * Bound the maximum horizontal reach from the camera by the max_pixel_size
	 * depth limit along the corner half-diagonal ray. */
	dsm_max_x = (int32_t)dsm_w - 1;
	dsm_max_y = (int32_t)dsm_h - 1;
	win_x1 = dsm_max_x;
	win_y1 = dsm_max_y;
	if (cam->max_pixel_size > 0.0)
	{
		double tan_half_diag = hypot((double)src_w, (double)src_h) / (2.0 * cam->focal_px);
		double r_bound = cam->focal_px * cam->max_pixel_size * hypot(1.0, tan_half_diag);
		double rx_px = r_bound * hypot(dsm_igt[1], dsm_igt[2]) + 2.0;
		double ry_px = r_bound * hypot(dsm_igt[4], dsm_igt[5]) + 2.0;
		double lo_x = floor(cam_fx - rx_px);
		double hi_x = ceil(cam_fx + rx_px);
		double lo_y = floor(cam_fy - ry_px);
		double hi_y = ceil(cam_fy + ry_px);

		if (hi_x < 0.0 || lo_x > (double)dsm_max_x || hi_y < 0.0 || lo_y > (double)dsm_max_y)
			return ortho_empty_raster(dsm_srid);

		win_x0 = ortho_clamp_i32(lo_x, 0, dsm_max_x);
		win_x1 = ortho_clamp_i32(hi_x, 0, dsm_max_x);
		win_y0 = ortho_clamp_i32(lo_y, 0, dsm_max_y);
		win_y1 = ortho_clamp_i32(hi_y, 0, dsm_max_y);
	}

	if (win_x1 < win_x0 || win_y1 < win_y0)
		return ortho_empty_raster(dsm_srid);

	/* Preflight working-memory usage before allocating large DSM and projection buffers. */
	{
		uint64_t win_w = (uint64_t)((int64_t)win_x1 - (int64_t)win_x0 + 1);
		uint64_t win_h = (uint64_t)((int64_t)win_y1 - (int64_t)win_y0 + 1);
		uint64_t win_px = win_w * win_h;
		uint64_t dc_bytes_per_px = (uint64_t)sizeof(double);
		uint64_t vm_bytes_per_px = (uint64_t)(sizeof(double) * 2 + sizeof(uint8_t) +
						      (cam->include_quality_bands ? sizeof(struct ortho_quality) : 0));
		uint64_t max_dc_px = ORTHO_MAX_WORKING_BYTES / dc_bytes_per_px;
		uint64_t dc_bytes;
		if (win_px > ORTHO_MAX_PIXELS || win_px > max_dc_px)
		{
			if (failed)
				*failed = true;
			ortho_set_err(err_msg, err_msg_sz, "DSM working window exceeds maximum supported memory");
			return NULL;
		}
		dc_bytes = win_px * dc_bytes_per_px;
		if (cam->check_occlusion)
		{
			uint64_t bw = (win_w + ORTHO_BLOCK_SIZE - 1) >> ORTHO_BLOCK_SHIFT;
			uint64_t bh = (win_h + ORTHO_BLOCK_SIZE - 1) >> ORTHO_BLOCK_SHIFT;
			uint64_t blk_bytes = bw * bh * (uint64_t)sizeof(double);
			if (blk_bytes > ORTHO_MAX_WORKING_BYTES - dc_bytes)
			{
				if (failed)
					*failed = true;
				ortho_set_err(
				    err_msg, err_msg_sz, "DSM working window exceeds maximum supported memory");
				return NULL;
			}
			dc_bytes += blk_bytes;
		}
		if (cam->out_pixel_size <= 0.0 && win_px > (ORTHO_MAX_WORKING_BYTES - dc_bytes) / vm_bytes_per_px)
		{
			if (failed)
				*failed = true;
			ortho_set_err(err_msg, err_msg_sz, "Projection buffers exceed maximum supported memory");
			return NULL;
		}
	}

	if (!ortho_dsm_cache_init(
		dsm_band, dsm_w, dsm_h, win_x0, win_y0, win_x1, win_y1, cam->check_occlusion, &dc, err_msg, err_msg_sz))
	{
		if (failed)
			*failed = true;
		return NULL;
	}

	if (!dc.has_valid)
	{
		ortho_dsm_cache_free(&dc);
		return ortho_empty_raster(dsm_srid);
	}

	if (cam->out_pixel_size <= 0.0)
	{
		/* Native DSM-grid mode: inverse-project every valid DSM cell center
		 * (ix+0.5, iy+0.5) using cell-center gradients and bilinear sub-quad
		 * occlusion, then crop output to the tight valid bounding box. */
		uint32_t ly;
		if (!ortho_valid_map_alloc(&vm, dc.x0, dc.y0, dc.w, dc.h, cam->include_quality_bands))
		{
			ortho_dsm_cache_free(&dc);
			if (failed)
				*failed = true;
			ortho_set_err(err_msg, err_msg_sz, "Out of memory allocating projection buffers");
			return NULL;
		}

		for (ly = 0; ly < dc.h; ly++)
		{
			int32_t iy = dc.y0 + (int32_t)ly;
			double fy = (double)iy + 0.5;
			uint32_t lx;
			LW_ON_INTERRUPT({
				ortho_valid_map_free(&vm);
				ortho_dsm_cache_free(&dc);
				if (failed)
					*failed = true;
				ortho_set_err(err_msg, err_msg_sz, "Interrupted during orthorectification");
				return NULL;
			});
			for (lx = 0; lx < dc.w; lx++)
			{
				size_t pos = (size_t)ly * dc.w + lx;
				double zf = dc.z[pos];
				int32_t ix = dc.x0 + (int32_t)lx;
				double fx = (double)ix + 0.5;
				double wx = 0.0, wy = 0.0;
				double zx = 0.0, zy = 0.0;
				double u, v;
				struct ortho_quality quality;
				if (isnan(zf))
					continue;
				rt_raster_cell_to_geopoint(dsm, fx, fy, &wx, &wy, dsm_gt);
				ortho_dsm_gradient_cell(&dc, ix, iy, dsm_igt, &zx, &zy);
				if (!ortho_project_point(&basis,
							 cam,
							 src_w,
							 src_h,
							 wx,
							 wy,
							 (double)zf,
							 zx,
							 zy,
							 &u,
							 &v,
							 vm.quality ? &quality : NULL))
					continue;
				if (cam->check_occlusion)
				{
					bool interrupted = false;
					bool occluded = ortho_is_occluded(
					    &dc, fx, fy, (double)zf, cam_fx, cam_fy, cam->cam_z, true, &interrupted);
					if (interrupted)
					{
						ortho_valid_map_free(&vm);
						ortho_dsm_cache_free(&dc);
						if (failed)
							*failed = true;
						ortho_set_err(
						    err_msg, err_msg_sz, "Interrupted during orthorectification");
						return NULL;
					}
					if (occluded)
						continue;
				}

				ortho_valid_map_record(&vm, pos, ix, iy, u, v, &quality);
			}
		}

		if (vm.valid_count == 0)
		{
			ortho_valid_map_free(&vm);
			ortho_dsm_cache_free(&dc);
			return ortho_empty_raster(dsm_srid);
		}

		memcpy(out_gt, dsm_gt, sizeof(out_gt));
		rt_raster_cell_to_geopoint(dsm, (double)vm.min_ox, (double)vm.min_oy, &out_gt[0], &out_gt[3], dsm_gt);
	}
	else
	{
		/* Custom output pixel size mode: evaluate at arbitrary output cell
		 * centers using a single bilinear DSM interpolant and its exact
		 * analytical gradient, with quadratic sub-quad occlusion checks so
		 * finer output grids never self-occlude on coarse DSM step edges. */
		double dsm_min_wx = DBL_MAX, dsm_max_wx = -DBL_MAX;
		double dsm_min_wy = DBL_MAX, dsm_max_wy = -DBL_MAX;
		double cx_corners[4] = {
		    (double)dc.x0, (double)(dc.x0 + (int32_t)dc.w), (double)dc.x0, (double)(dc.x0 + (int32_t)dc.w)};
		double cy_corners[4] = {
		    (double)dc.y0, (double)dc.y0, (double)(dc.y0 + (int32_t)dc.h), (double)(dc.y0 + (int32_t)dc.h)};
		double min_wx = DBL_MAX, min_wy = DBL_MAX;
		double max_wx = -DBL_MAX, max_wy = -DBL_MAX;
		bool any_seed = false;
		double max_cam_dist = 0.0;
		double z_ext[2] = {dc.min_z, dc.max_z};
		double ps = cam->out_pixel_size;
		double gx0_d, gx1_d, gy0_d, gy1_d, base_ulx, base_uly;
		uint64_t gw, gh;
		uint32_t k, oy;

		for (k = 0; k < 4; k++)
		{
			double wx = 0.0, wy = 0.0;
			rt_raster_cell_to_geopoint(dsm, cx_corners[k], cy_corners[k], &wx, &wy, dsm_gt);
			if (wx < dsm_min_wx)
				dsm_min_wx = wx;
			if (wx > dsm_max_wx)
				dsm_max_wx = wx;
			if (wy < dsm_min_wy)
				dsm_min_wy = wy;
			if (wy > dsm_max_wy)
				dsm_max_wy = wy;
		}

		/* Cap frustum depth by the maximum forward-axis projection of any corner
		 * of the DSM 3D elevation box. */
		for (k = 0; k < 4; k++)
		{
			double wx = 0.0, wy = 0.0;
			uint32_t zi;
			rt_raster_cell_to_geopoint(dsm, cx_corners[k], cy_corners[k], &wx, &wy, dsm_gt);
			for (zi = 0; zi < 2; zi++)
			{
				double dx = wx - cam->cam_x;
				double dy = wy - cam->cam_y;
				double dz = z_ext[zi] - cam->cam_z;
				double d = dx * basis.fx + dy * basis.fy + dz * basis.fz;
				if (d > max_cam_dist)
					max_cam_dist = d;
			}
		}
		if (max_cam_dist <= 0.0)
		{
			ortho_dsm_cache_free(&dc);
			return ortho_empty_raster(dsm_srid);
		}
		ortho_expand_bbox_frustum(&basis,
					  cam,
					  src_w,
					  src_h,
					  dc.min_z,
					  dc.max_z,
					  max_cam_dist,
					  &min_wx,
					  &max_wx,
					  &min_wy,
					  &max_wy,
					  &any_seed);

		if (any_seed)
		{
			if (min_wx < dsm_min_wx)
				min_wx = dsm_min_wx;
			if (max_wx > dsm_max_wx)
				max_wx = dsm_max_wx;
			if (min_wy < dsm_min_wy)
				min_wy = dsm_min_wy;
			if (max_wy > dsm_max_wy)
				max_wy = dsm_max_wy;
		}

		if (!any_seed || max_wx < min_wx || max_wy < min_wy)
		{
			ortho_dsm_cache_free(&dc);
			return ortho_empty_raster(dsm_srid);
		}

		gx0_d = ceil((min_wx - dsm_gt[0]) / ps - 0.5);
		gx1_d = floor((max_wx - dsm_gt[0]) / ps + 0.5);
		gy0_d = ceil((dsm_gt[3] - max_wy) / ps - 0.5);
		gy1_d = floor((dsm_gt[3] - min_wy) / ps + 0.5);
		if (!isfinite(gx0_d) || !isfinite(gx1_d) || !isfinite(gy0_d) || !isfinite(gy1_d))
		{
			ortho_dsm_cache_free(&dc);
			if (failed)
				*failed = true;
			ortho_set_err(err_msg, err_msg_sz, "Requested output pixel_size produces a raster too large");
			return NULL;
		}
		if (gx1_d <= gx0_d || gy1_d <= gy0_d)
		{
			ortho_dsm_cache_free(&dc);
			return ortho_empty_raster(dsm_srid);
		}
		if (gx1_d - gx0_d > (double)UINT16_MAX || gy1_d - gy0_d > (double)UINT16_MAX)
		{
			ortho_dsm_cache_free(&dc);
			if (failed)
				*failed = true;
			ortho_set_err(err_msg, err_msg_sz, "Requested output pixel_size produces a raster too large");
			return NULL;
		}

		base_ulx = dsm_gt[0] + gx0_d * ps;
		base_uly = dsm_gt[3] - gy0_d * ps;
		gw = (uint64_t)(gx1_d - gx0_d);
		gh = (uint64_t)(gy1_d - gy0_d);
		if (gw == 0 || gh == 0)
		{
			ortho_dsm_cache_free(&dc);
			return ortho_empty_raster(dsm_srid);
		}
		if (gw > UINT16_MAX || gh > UINT16_MAX || gw * gh > ORTHO_MAX_PIXELS)
		{
			ortho_dsm_cache_free(&dc);
			if (failed)
				*failed = true;
			ortho_set_err(err_msg, err_msg_sz, "Requested output pixel_size produces a raster too large");
			return NULL;
		}
		{
			uint64_t dc_bytes =
			    (uint64_t)dc.w * (uint64_t)dc.h * (uint64_t)sizeof(double) +
			    (dc.block_max ? (uint64_t)dc.bw * (uint64_t)dc.bh * (uint64_t)sizeof(double) : 0ULL);
			uint64_t vm_bytes_per_px =
			    (uint64_t)(sizeof(double) * 2 + sizeof(uint8_t) +
				       (cam->include_quality_bands ? sizeof(struct ortho_quality) : 0));
			if (dc_bytes >= ORTHO_MAX_WORKING_BYTES ||
			    gw * gh > (ORTHO_MAX_WORKING_BYTES - dc_bytes) / vm_bytes_per_px)
			{
				ortho_dsm_cache_free(&dc);
				if (failed)
					*failed = true;
				ortho_set_err(
				    err_msg, err_msg_sz, "Requested output pixel_size produces a raster too large");
				return NULL;
			}
		}

		if (!ortho_valid_map_alloc(&vm, 0, 0, (uint32_t)gw, (uint32_t)gh, cam->include_quality_bands))
		{
			ortho_dsm_cache_free(&dc);
			if (failed)
				*failed = true;
			ortho_set_err(err_msg, err_msg_sz, "Out of memory allocating projection buffers");
			return NULL;
		}

		for (oy = 0; oy < vm.h; oy++)
		{
			double row_wy = base_uly - ((double)oy + 0.5) * ps;
			uint32_t ox;
			LW_ON_INTERRUPT({
				ortho_valid_map_free(&vm);
				ortho_dsm_cache_free(&dc);
				if (failed)
					*failed = true;
				ortho_set_err(err_msg, err_msg_sz, "Interrupted during orthorectification");
				return NULL;
			});
			for (ox = 0; ox < vm.w; ox++)
			{
				double pwx = base_ulx + ((double)ox + 0.5) * ps;
				double pwy = row_wy;
				double fx = 0.0, fy = 0.0;
				double z = 0.0, zx = 0.0, zy = 0.0;
				double u, v;
				struct ortho_quality quality;
				size_t pos = (size_t)oy * vm.w + ox;
				rt_raster_geopoint_to_rasterpoint(dsm, pwx, pwy, &fx, &fy, dsm_igt);
				{
					double orig_fx = fx, orig_fy = fy;
					if (!ortho_dsm_sample_and_grad_bilinear(&dc, &fx, &fy, dsm_igt, &z, &zx, &zy))
						continue;
					if (fx != orig_fx || fy != orig_fy)
						rt_raster_cell_to_geopoint(dsm, fx, fy, &pwx, &pwy, dsm_gt);
				}
				if (!ortho_project_point(&basis,
							 cam,
							 src_w,
							 src_h,
							 pwx,
							 pwy,
							 z,
							 zx,
							 zy,
							 &u,
							 &v,
							 vm.quality ? &quality : NULL))
					continue;
				if (cam->check_occlusion)
				{
					bool interrupted = false;
					bool occluded = ortho_is_occluded(
					    &dc, fx, fy, z, cam_fx, cam_fy, cam->cam_z, true, &interrupted);
					if (interrupted)
					{
						ortho_valid_map_free(&vm);
						ortho_dsm_cache_free(&dc);
						if (failed)
							*failed = true;
						ortho_set_err(
						    err_msg, err_msg_sz, "Interrupted during orthorectification");
						return NULL;
					}
					if (occluded)
						continue;
				}

				ortho_valid_map_record(&vm, pos, (int32_t)ox, (int32_t)oy, u, v, &quality);
			}
		}

		if (vm.valid_count == 0)
		{
			ortho_valid_map_free(&vm);
			ortho_dsm_cache_free(&dc);
			return ortho_empty_raster(dsm_srid);
		}

		out_gt[0] = base_ulx + (double)vm.min_ox * ps;
		out_gt[1] = ps;
		out_gt[2] = 0.0;
		out_gt[3] = base_uly - (double)vm.min_oy * ps;
		out_gt[4] = 0.0;
		out_gt[5] = -ps;
	}

	ortho_dsm_cache_free(&dc);

	out_w64 = (int64_t)vm.max_ox - (int64_t)vm.min_ox + 1;
	out_h64 = (int64_t)vm.max_oy - (int64_t)vm.min_oy + 1;
	if (out_w64 > UINT16_MAX || out_h64 > UINT16_MAX)
	{
		ortho_valid_map_free(&vm);
		if (failed)
			*failed = true;
		ortho_set_err(err_msg, err_msg_sz, "Orthorectified raster dimensions exceed 65535 pixels");
		return NULL;
	}

	/* Enforce the working-memory ceiling across the retained projection map,
	 * the resampling buffers in ortho_fill_output(), and the worst-case
	 * per-band NODATA candidate mask allocated by _rti_find_unused_nodata(). */
	{
		uint64_t vm_px = (uint64_t)vm.w * (uint64_t)vm.h;
		uint64_t vm_bytes_per_px = (uint64_t)(sizeof(double) * 2 + sizeof(uint8_t) +
						      (cam->include_quality_bands ? sizeof(struct ortho_quality) : 0));
		uint64_t vm_bytes = vm_px * vm_bytes_per_px;
		uint64_t fill_bytes_per_px =
		    (uint64_t)(sizeof(double) + sizeof(uint8_t) + (cam->include_quality_bands ? sizeof(uint8_t) : 0));
		uint64_t npx = (uint64_t)out_w64 * (uint64_t)out_h64;
		uint64_t max_nodata_bytes = 0;
		uint16_t bi;
		for (bi = 0; bi < nbands; bi++)
		{
			rt_band sb = rt_raster_get_band(src, bi);
			if (sb && (!rt_band_get_hasnodata_flag(sb) || cam->resample == RT_BILINEAR))
			{
				uint64_t nb = ortho_nodata_mask_bytes(rt_band_get_pixtype(sb), npx);
				if (nb > max_nodata_bytes)
					max_nodata_bytes = nb;
			}
		}
		if (vm_bytes >= ORTHO_MAX_WORKING_BYTES || max_nodata_bytes > ORTHO_MAX_WORKING_BYTES - vm_bytes ||
		    npx > (ORTHO_MAX_WORKING_BYTES - vm_bytes - max_nodata_bytes) / fill_bytes_per_px)
		{
			ortho_valid_map_free(&vm);
			if (failed)
				*failed = true;
			ortho_set_err(err_msg, err_msg_sz, "Resampling buffers exceed maximum supported memory");
			return NULL;
		}
	}

	/* Reject outputs whose aggregate serialized band payload would approach
	 * PostgreSQL's 1 GiB varlena limit before allocating bands. */
	{
		uint64_t bytes_per_px = cam->include_quality_bands ? (uint64_t)ORTHO_QUALITY_BANDS * 4ULL : 0ULL;
		uint64_t npx = (uint64_t)out_w64 * (uint64_t)out_h64;
		uint16_t bi;
		for (bi = 0; bi < nbands; bi++)
		{
			rt_band sb = rt_raster_get_band(src, bi);
			if (sb)
				bytes_per_px += (uint64_t)rt_pixtype_size(rt_band_get_pixtype(sb));
		}
		if (bytes_per_px > 0 && npx > 1000000000ULL / bytes_per_px)
		{
			ortho_valid_map_free(&vm);
			if (failed)
				*failed = true;
			ortho_set_err(err_msg, err_msg_sz, "Orthorectified raster exceeds maximum serialized size");
			return NULL;
		}
	}

	out = rt_raster_new((uint16_t)out_w64, (uint16_t)out_h64);
	if (!out)
	{
		ortho_valid_map_free(&vm);
		if (failed)
			*failed = true;
		ortho_set_err(err_msg, err_msg_sz, "Out of memory creating output raster");
		return NULL;
	}
	rt_raster_set_srid(out, dsm_srid);
	rt_raster_set_geotransform_matrix(out, out_gt);

	if (!ortho_fill_output(src, out, &vm, cam, err_msg, err_msg_sz))
	{
		ortho_valid_map_free(&vm);
		rt_raster_destroy_with_bands(out);
		if (failed)
			*failed = true;
		return NULL;
	}

	ortho_valid_map_free(&vm);
	return out;
}

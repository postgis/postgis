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
#include <string.h>

#include "librtcore.h"
#include "librtcore_internal.h"
#include "lwgeom_log.h"

#define CAM_DEG2RAD (M_PI / 180.0)
#define CAM_RAD2DEG (180.0 / M_PI)
#define CAM_MAX_RAY_DIST 1e9
#define CAM_DEPTH_MIN 1e-6
#define CAM_FOCAL_MIN 1.0
#define CAM_FOCAL_MAX 1e8
#define CAM_K1_MAX 1.0
#define CAM_IDENT_COND_MIN 1e-9

typedef struct cam_basis_t
{
	double r[3]; /* image right (+u) in ENU */
	double d[3]; /* image down (+v) in ENU */
	double f[3]; /* optical forward (+z_c) in ENU */
} cam_basis;

static bool
cam_check_interrupt(bool *interrupted_out)
{
	LW_ON_INTERRUPT({
		if (interrupted_out)
			*interrupted_out = true;
		return true;
	});
	return false;
}

static double
cam_clamp(double v, double lo, double hi)
{
	if (v < lo)
		return lo;
	if (v > hi)
		return hi;
	return v;
}

static int32_t
cam_clamp_i32(double v, int32_t lo, int32_t hi)
{
	if (!isfinite(v))
		return v > 0.0 ? hi : lo;
	if (v <= (double)lo)
		return lo;
	if (v >= (double)hi)
		return hi;
	return (int32_t)v;
}

static double
cam_wrap_yaw(double yaw_deg)
{
	double y = fmod(yaw_deg, 360.0);
	if (y < 0.0)
		y += 360.0;
	if (y >= 360.0)
		y = 0.0;
	return y;
}

static double
cam_wrap_roll(double roll_deg)
{
	double r = fmod(roll_deg + 180.0, 360.0);
	if (r < 0.0)
		r += 360.0;
	r -= 180.0;
	if (r <= -180.0)
		r = 180.0;
	return r;
}

/*
 * Build camera orthonormal basis in right-handed ENU coordinates so forward
 * projection and inverse ray casting share the exact same yaw/pitch/roll
 * convention.
 * exact same ENU (+X East, +Y North, +Z Up) <-> camera convention:
 *   yaw   psi   : clockwise from North (+Y) about +Z
 *   pitch theta : elevation from horizontal (-90 nadir, 0 horizon, +90 zenith)
 *   roll  phi   : clockwise about the optical forward axis (+z_c)
 *
 * Rows of the world-to-camera rotation R are (r, d, f) mapping ENU deltas
 * p = X - C into camera coordinates (x_c, y_c, z_c) = (r.p, d.p, f.p), where
 * +x_c points image-right (+u), +y_c image-down (+v), and +z_c along the bore
 * sight into the scene.
 */
static void
cam_build_basis(double yaw_deg, double pitch_deg, double roll_deg, cam_basis *b)
{
	double psi = yaw_deg * CAM_DEG2RAD;
	double theta = pitch_deg * CAM_DEG2RAD;
	double phi = roll_deg * CAM_DEG2RAD;
	double sy = sin(psi), cy = cos(psi);
	double sp = sin(theta), cp = cos(theta);
	double sr = sin(phi), cr = cos(phi);

	b->r[0] = cr * cy + sr * sp * sy;
	b->r[1] = -cr * sy + sr * sp * cy;
	b->r[2] = -sr * cp;

	b->d[0] = -sr * cy + cr * sp * sy;
	b->d[1] = sr * sy + cr * sp * cy;
	b->d[2] = -cr * cp;

	b->f[0] = cp * sy;
	b->f[1] = cp * cy;
	b->f[2] = sp;
}

static void cam_cross3(const double a[3], const double b[3], double out[3]);

/*
 * Apply an intrinsic SO(3) body-frame rotation step omega = (wr, wd, wf) rad
 * corresponding to the tangent perturbation dp_cam = -omega x p_cam used in
 * the Levenberg-Marquardt Jacobian and identifiability check:
 *   R_new = exp(-[omega]_x) * R
 *
 * Rotating the camera basis directly avoids Euler gimbal lock at nadir/zenith
 * (pitch = +/-90 deg), where yaw and roll coincide and yield a zero Euler
 * gradient despite a nonzero SO(3) descent direction.
 */
static void
cam_apply_so3_step(const cam_basis *b_in, double wr, double wd, double wf, cam_basis *b_out)
{
	double v[3];
	double theta2, theta, k1, k2;
	double c0[3], c1[3], c2[3];
	double *cols[3];
	int j;

	v[0] = -wr;
	v[1] = -wd;
	v[2] = -wf;
	theta2 = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
	theta = sqrt(theta2);
	if (theta < 1e-6)
	{
		k1 = 1.0 - theta2 / 6.0;
		k2 = 0.5 - theta2 / 24.0;
	}
	else
	{
		k1 = sin(theta) / theta;
		k2 = (1.0 - cos(theta)) / theta2;
	}

	cols[0] = c0;
	cols[1] = c1;
	cols[2] = c2;
	for (j = 0; j < 3; j++)
	{
		double u[3], vxu[3], vxvxu[3];
		u[0] = b_in->r[j];
		u[1] = b_in->d[j];
		u[2] = b_in->f[j];
		cam_cross3(v, u, vxu);
		cam_cross3(v, vxu, vxvxu);
		cols[j][0] = u[0] + k1 * vxu[0] + k2 * vxvxu[0];
		cols[j][1] = u[1] + k1 * vxu[1] + k2 * vxvxu[1];
		cols[j][2] = u[2] + k1 * vxu[2] + k2 * vxvxu[2];
	}

	for (j = 0; j < 3; j++)
	{
		b_out->r[j] = cols[j][0];
		b_out->d[j] = cols[j][1];
		b_out->f[j] = cols[j][2];
	}

	/* Re-orthonormalize onto SO(3) (f unit, r = d x f unit, d = f x r). */
	{
		double flen = sqrt(b_out->f[0] * b_out->f[0] + b_out->f[1] * b_out->f[1] + b_out->f[2] * b_out->f[2]);
		double rtmp[3], rlen;
		if (flen > 0.0)
		{
			b_out->f[0] /= flen;
			b_out->f[1] /= flen;
			b_out->f[2] /= flen;
		}
		cam_cross3(b_out->d, b_out->f, rtmp);
		rlen = sqrt(rtmp[0] * rtmp[0] + rtmp[1] * rtmp[1] + rtmp[2] * rtmp[2]);
		if (rlen > 0.0)
		{
			b_out->r[0] = rtmp[0] / rlen;
			b_out->r[1] = rtmp[1] / rlen;
			b_out->r[2] = rtmp[2] / rlen;
		}
		cam_cross3(b_out->f, b_out->r, b_out->d);
	}
}

static void
cam_angles_from_basis(const cam_basis *b, double *yaw_out, double *pitch_out, double *roll_out)
{
	/* Use atan2(fz, hypot(fx, fy)) instead of asin(fz) so near-nadir/zenith
	 * pitches (e.g. -89.9999995 deg) keep full precision instead of rounding
	 * to exactly +/-90 deg when |fz| rounds to 1.0 in binary64. */
	double pitch = atan2(b->f[2], hypot(b->f[0], b->f[1])) * CAM_RAD2DEG;
	double yaw, roll;

	if (fabs(b->f[0]) < 1e-9 && fabs(b->f[1]) < 1e-9)
	{
		/* Gimbal lock at nadir/zenith (pitch = +/-90 deg): f lies along +/-Z,
		 * so yaw and roll become collinear rotations about the vertical axis.
		 * Fix roll = 0 and absorb the combined azimuth into yaw. */
		roll = 0.0;
		yaw = atan2(-b->r[1], b->r[0]) * CAM_RAD2DEG;
	}
	else
	{
		yaw = atan2(b->f[0], b->f[1]) * CAM_RAD2DEG;
		roll = atan2(-b->r[2], -b->d[2]) * CAM_RAD2DEG;
	}

	*yaw_out = cam_wrap_yaw(yaw);
	*pitch_out = cam_clamp(pitch, -90.0, 90.0);
	*roll_out = cam_wrap_roll(roll);
}

/*
 * Unproject pixel (u, v) to a unit ENU ray direction, inverting Brown radial
 * distortion k1:
 *   forward: (xd, yd) = (xn, yn) * (1 + k1 * r_n^2),  r_n^2 = xn^2 + yn^2
 *
 * Writing (xn, yn) = s * (xd, yd) with c = k1 * r_d^2 reduces inversion to the
 * depressed cubic g(s) = s * (1 + c * s^2) - 1 = 0, solved via Newton-Raphson
 * with derivative g'(s) = 1 + 3 * c * s^2.
 *
 * Returns false if the pixel lies past the barrel distortion fold or Newton
 * fails to converge onto the invertible inner branch.
 */
static bool
cam_pixel_ray(const rt_camera_pose *cam,
	      const cam_basis *b,
	      double cx,
	      double cy,
	      double u,
	      double v,
	      double ray_out[3])
{
	double xd = (u - cx) / cam->focal_px;
	double yd = (v - cy) / cam->focal_px;
	double xn = xd;
	double yn = yd;
	double rx, ry, rz, len;

	if (cam->k1 != 0.0)
	{
		double r2d = xd * xd + yd * yd;
		double cubic = cam->k1 * r2d;
		double scale;
		int it;

		/*
		 * For barrel distortion (k1 < 0, c < 0), g(s) reaches its local maximum
		 * at s_max = 1 / sqrt(-3c) where g'(s_max) = 0. A positive real root
		 * exists iff g(s_max) = 2/(3*sqrt(-3c)) - 1 >= 0, i.e. 4 + 27c >= 0.
		 * Beyond that fold the lens map bends back inward and is non-invertible.
		 */
		if (cubic < 0.0 && (4.0 + 27.0 * cubic) < -1e-12)
			return false;

		scale = (cubic > 1.0) ? cbrt(1.0 / cubic) : 1.0;
		for (it = 0; it < 20; it++)
		{
			double sq = cubic * scale * scale;
			double denom = 1.0 + 3.0 * sq;
			double fn, step, s_next;

			if (fabs(denom) < 1e-12)
				break;
			fn = scale * (1.0 + sq) - 1.0;
			step = fn / denom;
			s_next = scale - step;
			if (cubic < 0.0)
			{
				/* Keep iterates strictly inside the monotone inner branch
				 * (0 < s <= s_max, g'(s) >= 0) so Newton cannot jump across
				 * the fold onto the unphysical outer root. */
				double s_max = 1.0 / sqrt(-3.0 * cubic);
				if (s_next > s_max)
					s_next = 0.5 * (scale + s_max);
			}
			scale = s_next;
			if (fabs(step) < 1e-14 * (1.0 + fabs(scale)))
				break;
		}
		if (!isfinite(scale) || scale <= 0.0)
			return false;
		if (fabs(scale * (1.0 + cubic * scale * scale) - 1.0) > 1e-6)
			return false;
		/* Reject solutions resting on the folded branch where g'(s) < 0. */
		if (1.0 + 3.0 * cubic * scale * scale < -1e-6)
			return false;

		xn = xd * scale;
		yn = yd * scale;
	}

	rx = xn * b->r[0] + yn * b->d[0] + b->f[0];
	ry = xn * b->r[1] + yn * b->d[1] + b->f[1];
	rz = xn * b->r[2] + yn * b->d[2] + b->f[2];
	len = sqrt(rx * rx + ry * ry + rz * rz);
	if (!isfinite(len) || len <= 0.0)
		return false;

	ray_out[0] = rx / len;
	ray_out[1] = ry / len;
	ray_out[2] = rz / len;
	return true;
}

/*
 * Convex-combination bilinear interpolation. Unlike the expanded
 * z00 + d10*tx + d01*ty + mixed*tx*ty form, this cannot overflow to +/-Inf on
 * extreme 64BF checkerboards such as [0, 1e308; 1e308, 0].
 */
static double
cam_bilerp_safe(double z00, double z10, double z01, double z11, double tx, double ty)
{
	double w00 = (1.0 - tx) * (1.0 - ty);
	double w10 = tx * (1.0 - ty);
	double w01 = (1.0 - tx) * ty;
	double w11 = tx * ty;
	double z = 0.0;

	if (w00 > 0.0)
		z += w00 * z00;
	if (w10 > 0.0)
		z += w10 * z10;
	if (w01 > 0.0)
		z += w01 * z01;
	if (w11 > 0.0)
		z += w11 * z11;
	return z;
}

/*
 * Direct O(1)-memory band cell sampler. Demotes NODATA and non-finite IEEE
 * NaN/Inf values to invalid so callers match rt_band.c bilinear semantics
 * without materializing the full band on the heap.
 */
static bool
cam_band_sample_cell(rt_band band, int32_t cx, int32_t cy, double *val_out, bool *valid_out)
{
	double v = 0.0;
	bool nodata = false;

	if (!rt_band_get_pixel(band, cx, cy, &v, &nodata))
		return false;
	if (nodata || !isfinite(v))
	{
		*valid_out = false;
		*val_out = 0.0;
	}
	else
	{
		*valid_out = true;
		*val_out = v;
	}
	return true;
}

/*
 * Sample bilinear elevation and exact gradient (dz/dfx, dz/dfy) directly from
 * the band with outer half-cell boundary replication.
 *
 * Zero-weight NODATA corners are ignored so reflection across a cell center
 * produces identical results for [10, 10, NODATA] and [NODATA, 10, 10].
 * Returns false only on hard read error; *valid_out reports hit vs NODATA.
 */
static bool
cam_band_sample_grad(rt_band band,
		     uint32_t w,
		     uint32_t h,
		     double fx,
		     double fy,
		     double *z_out,
		     double *dz_dc_out,
		     double *dz_dr_out,
		     bool *valid_out)
{
	double mx, my, tx, ty, w00, w10, w01, w11;
	double z00 = 0.0, z10 = 0.0, z01 = 0.0, z11 = 0.0;
	bool v00 = false, v10 = false, v01 = false, v11 = false;
	double z = 0.0, dz_dc = 0.0, dz_dr = 0.0;
	int32_t x0, y0, i0, i1, j0, j1;

	*valid_out = false;
	if (fx < 0.0 || fy < 0.0 || fx > (double)w || fy > (double)h)
		return true;

	mx = fx - 0.5;
	my = fy - 0.5;
	x0 = (int32_t)floor(mx);
	y0 = (int32_t)floor(my);
	tx = cam_clamp(mx - (double)x0, 0.0, 1.0);
	ty = cam_clamp(my - (double)y0, 0.0, 1.0);

	i0 = x0 < 0 ? 0 : (x0 >= (int32_t)w ? (int32_t)w - 1 : x0);
	i1 = (x0 + 1) < 0 ? 0 : ((x0 + 1) >= (int32_t)w ? (int32_t)w - 1 : (x0 + 1));
	j0 = y0 < 0 ? 0 : (y0 >= (int32_t)h ? (int32_t)h - 1 : y0);
	j1 = (y0 + 1) < 0 ? 0 : ((y0 + 1) >= (int32_t)h ? (int32_t)h - 1 : (y0 + 1));

	if (!cam_band_sample_cell(band, i0, j0, &z00, &v00) ||
	    !cam_band_sample_cell(band, i1, j0, &z10, &v10) ||
	    !cam_band_sample_cell(band, i0, j1, &z01, &v01) ||
	    !cam_band_sample_cell(band, i1, j1, &z11, &v11))
		return false;

	w00 = (1.0 - tx) * (1.0 - ty);
	w10 = tx * (1.0 - ty);
	w01 = (1.0 - tx) * ty;
	w11 = tx * ty;

	/* Reject only when a corner with strictly positive interpolation weight
	 * is NODATA or non-finite. */
	if ((w00 > 0.0 && !v00) || (w10 > 0.0 && !v10) ||
	    (w01 > 0.0 && !v01) || (w11 > 0.0 && !v11))
		return true;

	if (w00 > 0.0)
		z += w00 * z00;
	if (w10 > 0.0)
		z += w10 * z10;
	if (w01 > 0.0)
		z += w01 * z01;
	if (w11 > 0.0)
		z += w11 * z11;
	if (!isfinite(z))
		return true;

	if (x0 >= 0 && x0 < (int32_t)w - 1)
	{
		bool r0_ok = (ty >= 1.0) || (v00 && v10);
		bool r1_ok = (ty <= 0.0) || (v01 && v11);
		if (r0_ok && r1_ok)
		{
			double gx0 = (ty < 1.0) ? (z10 - z00) * (1.0 - ty) : 0.0;
			double gx1 = (ty > 0.0) ? (z11 - z01) * ty : 0.0;
			double g = gx0 + gx1;
			if (isfinite(g))
				dz_dc = g;
		}
	}
	if (y0 >= 0 && y0 < (int32_t)h - 1)
	{
		bool c0_ok = (tx >= 1.0) || (v00 && v01);
		bool c1_ok = (tx <= 0.0) || (v10 && v11);
		if (c0_ok && c1_ok)
		{
			double gy0 = (tx < 1.0) ? (z01 - z00) * (1.0 - tx) : 0.0;
			double gy1 = (tx > 0.0) ? (z11 - z10) * tx : 0.0;
			double g = gy0 + gy1;
			if (isfinite(g))
				dz_dr = g;
		}
	}

	*z_out = z;
	*dz_dc_out = dz_dc;
	*dz_dr_out = dz_dr;
	*valid_out = true;
	return true;
}

/*
 * Test ray segment [ta, tb] within a single bilinear quad anchored at cell
 * centers (x0+0.5, y0+0.5). Returns:
 *   1 = hit (with Newton-polished *t_hit_out)
 *   0 = no hit / NODATA quad skipped (continue marching)
 *  -1 = terminate with miss (entered valid quad underground or bad residual)
 *  -2 = hard band read error
 *
 * Inside the quad, z(tx, ty) = z00 + d10*tx + d01*ty + mixed*tx*ty. Along the
 * linear segment s in [0, 1] from (ax, ay, az) to (bx, by, bz), the vertical
 * residual h(s) = z_ray(s) - z_dsm(s) = qa*s^2 + qb*s + qc is at most quadratic
 * with qa = -mixed*dx*dy.
 */
static int
cam_dsm_subseg_hit(rt_band band,
		   uint32_t w,
		   uint32_t h,
		   double ox,
		   double oy,
		   double cam_z,
		   double dfx,
		   double dfy,
		   double rz,
		   double ta,
		   double tb,
		   double *t_hit_out)
{
	double tm = 0.5 * (ta + tb);
	double mx = ox + dfx * tm - 0.5;
	double my = oy + dfy * tm - 0.5;
	int32_t x0 = (int32_t)floor(mx);
	int32_t y0 = (int32_t)floor(my);
	double z00 = 0.0, z10 = 0.0, z01 = 0.0, z11 = 0.0;
	double ax, ay, bx, by, dx, dy, az, bz;
	double d10, d01, mixed, qa = 0.0, qb = 0.0, qc = 0.0;
	double s_hit = -1.0;
	double t_hit;
	int it;
	int32_t i0, i1, j0, j1;
	bool v00 = false, v10 = false, v01 = false, v11 = false;
	bool need_left, need_right, need_top, need_bot;
	bool need00, need10, need01, need11;

	ax = cam_clamp((ox + dfx * ta - 0.5) - (double)x0, 0.0, 1.0);
	ay = cam_clamp((oy + dfy * ta - 0.5) - (double)y0, 0.0, 1.0);
	bx = cam_clamp((ox + dfx * tb - 0.5) - (double)x0, 0.0, 1.0);
	by = cam_clamp((oy + dfy * tb - 0.5) - (double)y0, 0.0, 1.0);

	i0 = x0 < 0 ? 0 : (x0 >= (int32_t)w ? (int32_t)w - 1 : x0);
	i1 = (x0 + 1) < 0 ? 0 : ((x0 + 1) >= (int32_t)w ? (int32_t)w - 1 : (x0 + 1));
	j0 = y0 < 0 ? 0 : (y0 >= (int32_t)h ? (int32_t)h - 1 : y0);
	j1 = (y0 + 1) < 0 ? 0 : ((y0 + 1) >= (int32_t)h ? (int32_t)h - 1 : (y0 + 1));

	if (!cam_band_sample_cell(band, i0, j0, &z00, &v00) ||
	    !cam_band_sample_cell(band, i1, j0, &z10, &v10) ||
	    !cam_band_sample_cell(band, i0, j1, &z01, &v01) ||
	    !cam_band_sample_cell(band, i1, j1, &z11, &v11))
		return -2;

	/* Require validity only for corners with strictly positive bilinear weight
	 * somewhere on [ta, tb], keeping oblique reflection symmetry consistent with
	 * vertical sampling (e.g. [10, 10, NODATA] vs [NODATA, 10, 10] along x=1.5). */
	need_left = (ax < 1.0 || bx < 1.0);
	need_right = (ax > 0.0 || bx > 0.0);
	need_top = (ay < 1.0 || by < 1.0);
	need_bot = (ay > 0.0 || by > 0.0);
	need00 = need_left && need_top;
	need10 = need_right && need_top;
	need01 = need_left && need_bot;
	need11 = need_right && need_bot;

	/* Skip quads touching NODATA/non-finite corners cleanly; if the ray goes
	 * underground across the gap, entry into the next valid quad catches
	 * az < za_s and terminates with miss (-1). */
	if ((need00 && !v00) || (need10 && !v10) || (need01 && !v01) || (need11 && !v11))
		return 0;

	/* Replicate active edge onto any zero-weight inactive edge so NODATA
	 * sentinels never affect d10, d01, mixed, or final residual verification. */
	if (!need_right)
	{
		z10 = z00;
		z11 = z01;
	}
	else if (!need_left)
	{
		z00 = z10;
		z01 = z11;
	}
	if (!need_bot)
	{
		z01 = z00;
		z11 = z10;
	}
	else if (!need_top)
	{
		z00 = z01;
		z10 = z11;
	}

	dx = bx - ax;
	dy = by - ay;
	az = cam_z + rz * ta;
	bz = cam_z + rz * tb;
	if (!isfinite(az) || !isfinite(bz))
		return -1;

	/* Exact overflow-safe underground rejection before forming the quadratic:
	 * any ray entering a valid quad strictly beneath the surface must miss
	 * (including after crossing a NODATA gap). */
	{
		double za_s = cam_bilerp_safe(z00, z10, z01, z11, ax, ay);
		if (!isfinite(za_s) || az < za_s)
			return -1;
		if (az == za_s)
			s_hit = 0.0;
	}

	if (s_hit < 0.0)
	{
		/* Always scale corner elevations and ray endpoint elevations before
		 * forming d10, d01, mixed, qa, qb, qc so finite large 64BF values
		 * (e.g. [[0, 1.28e308], [1.28e308, 1.28e308]]) cannot overflow during
		 * intermediate sums before cancellation. */
		double z_scale = fmax(fmax(fabs(z00), fabs(z10)), fmax(fabs(z01), fabs(z11)));
		z_scale = fmax(z_scale, fmax(fabs(az), fabs(bz)));
		if (!isfinite(z_scale))
			return -1;
		if (z_scale == 0.0)
		{
			s_hit = 0.0;
		}
		else
		{
			double sz00 = z00 / z_scale;
			double sz10 = z10 / z_scale;
			double sz01 = z01 / z_scale;
			double sz11 = z11 / z_scale;
			double saz = az / z_scale;
			double sbz = bz / z_scale;
			double sdz = sbz - saz;

			d10 = sz10 - sz00;
			d01 = sz01 - sz00;
			mixed = sz11 - sz01 - d10;
			qc = saz - (sz00 + d10 * ax + d01 * ay + mixed * ax * ay);
			qb = sdz - (d10 * dx + d01 * dy + mixed * (ax * dy + ay * dx));
			qa = -mixed * dx * dy;
			if (!isfinite(qa) || !isfinite(qb) || !isfinite(qc))
				return -1;
		}
	}

	if (s_hit < 0.0)
	{
		/* Normalize quadratic coefficients before computing the discriminant so
		 * extreme finite elevations cannot overflow qb*qb - 4*qa*qc into Inf - Inf. */
		double q_scale = fmax(fabs(qa), fmax(fabs(qb), fabs(qc)));
		if (!isfinite(q_scale) || q_scale <= 0.0)
			return 0;
		qa /= q_scale;
		qb /= q_scale;
		qc /= q_scale;

		if (fabs(qa) <= 1e-12 * (fabs(qb) + fabs(qc) + 1.0))
		{
			/* Planar or axis-aligned quad segment: solve linear descending crossing. */
			if (qb < 0.0)
			{
				double r = -qc / qb;
				if (r >= -1e-10 && r <= 1.0 + 1e-10)
					s_hit = cam_clamp(r, 0.0, 1.0);
			}
		}
		else
		{
			/* Citardauq form avoids catastrophic cancellation when |4*qa*qc| << qb^2;
			 * keep the earliest root inside [0, 1]. */
			double disc = qb * qb - 4.0 * qa * qc;
			if (disc >= 0.0)
			{
				double sq = sqrt(disc);
				double q_tmp = (qb >= 0.0) ? -0.5 * (qb + sq) : -0.5 * (qb - sq);
				double best = 2.0;

				if (fabs(q_tmp) > 0.0)
				{
					double r1 = q_tmp / qa;
					double r2 = qc / q_tmp;
					if (r1 >= -1e-10 && r1 <= 1.0 + 1e-10 && r1 < best)
						best = r1;
					if (r2 >= -1e-10 && r2 <= 1.0 + 1e-10 && r2 < best)
						best = r2;
				}
				if (best <= 1.0 + 1e-10)
					s_hit = cam_clamp(best, 0.0, 1.0);
			}
		}
	}

	if (s_hit < 0.0)
		return 0;

	/* Safeguarded Newton polish on the exact bilinear surface using the
	 * analytic terrain gradient (dz/dfx, dz/dfy). Stops on convergence,
	 * near-tangent rays (|dfdt| ~ 0), or steps escaping [ta, tb]. */
	t_hit = ta + s_hit * (tb - ta);
	for (it = 0; it < 6; it++)
	{
		double z_s, dz_dc, dz_dr, fx_t, fy_t, fval, dfdt, step, t_next;
		bool valid = false;

		fx_t = ox + dfx * t_hit;
		fy_t = oy + dfy * t_hit;
		if (!cam_band_sample_grad(band, w, h, fx_t, fy_t, &z_s, &dz_dc, &dz_dr, &valid))
			return -2;
		if (!valid)
			return -1;
		fval = (cam_z + rz * t_hit) - z_s;
		if (!isfinite(fval) || fabs(fval) < 1e-10)
			break;
		dfdt = rz - (dz_dc * dfx + dz_dr * dfy);
		if (!isfinite(dfdt) || fabs(dfdt) < 1e-12)
			break;
		step = fval / dfdt;
		t_next = t_hit - step;
		if (!isfinite(t_next) || t_next < ta || t_next > tb)
			break;
		t_hit = t_next;
		if (fabs(step) < 1e-12 * (1.0 + t_hit))
			break;
	}

	/* Verify the final hit actually lies on the bilinear quad surface using a
	 * local tolerance independent of distant DSM elevation extremes. */
	{
		double fx_t = ox + dfx * t_hit;
		double fy_t = oy + dfy * t_hit;
		double ux = cam_clamp((fx_t - 0.5) - (double)x0, 0.0, 1.0);
		double uy = cam_clamp((fy_t - 0.5) - (double)y0, 0.0, 1.0);
		double z_s = cam_bilerp_safe(z00, z10, z01, z11, ux, uy);
		double z_ray = cam_z + rz * t_hit;
		double res_tol;

		if (!isfinite(z_s) || !isfinite(z_ray))
			return -1;
		res_tol = 1e-6 * fmax(1.0, fabs(z_s));
		if (fabs(z_ray - z_s) > res_tol)
			return -1;
	}

	*t_hit_out = t_hit;
	return 1;
}

static bool
cam_slab_clip(double pos, double slope, double hi, double *t_min_io, double *t_max_io)
{
	if (slope == 0.0 || !isfinite(1.0 / slope))
		return (pos >= 0.0 && pos <= hi);

	{
		double t1 = (0.0 - pos) / slope;
		double t2 = (hi - pos) / slope;
		if (t1 > t2)
		{
			double tmp = t1;
			t1 = t2;
			t2 = tmp;
		}
		if (t1 > *t_min_io)
			*t_min_io = t1;
		if (t2 < *t_max_io)
			*t_max_io = t2;
	}
	return (*t_min_io <= *t_max_io);
}

bool
rt_camera_ray(rt_raster dsm,
	      int32_t dsm_band,
	      const rt_camera_pose *cam,
	      double u,
	      double v,
	      uint32_t width,
	      uint32_t height,
	      bool *hit_out,
	      double *x_out,
	      double *y_out,
	      double *z_out)
{
	rt_band band;
	uint32_t w, h;
	double gt[6], igt[6];
	double ray[3];
	double ox, oy, dfx, dfy;
	double t_min, t_max, t;
	double t_next_x, t_next_y, t_delta_x, t_delta_y;
	int32_t cx, cy, step_x, step_y;
	bool has_dx, has_dy;
	cam_basis b;
	uint32_t iter = 0;

	if (!dsm || !cam || !hit_out || !x_out || !y_out || !z_out)
	{
		rterror("NULL argument");
		return false;
	}
	*hit_out = false;
	*x_out = NAN;
	*y_out = NAN;
	*z_out = NAN;

	if (width == 0 || height == 0 || !isfinite(cam->cam_x) || !isfinite(cam->cam_y) || !isfinite(cam->cam_z) ||
	    !isfinite(cam->yaw_deg) || !isfinite(cam->pitch_deg) || !isfinite(cam->roll_deg) ||
	    !isfinite(cam->focal_px) || cam->focal_px <= 0.0 || !isfinite(cam->k1) || !isfinite(u) || !isfinite(v))
	{
		rterror("Invalid camera parameters");
		return false;
	}

	if (dsm_band < 0 || (uint32_t)dsm_band >= rt_raster_get_num_bands(dsm))
		return true;

	w = rt_raster_get_width(dsm);
	h = rt_raster_get_height(dsm);
	if (w == 0 || h == 0)
		return true;

	band = rt_raster_get_band(dsm, dsm_band);
	if (!band)
		return true;

	rt_raster_get_geotransform_matrix(dsm, gt);
	if (!rt_raster_get_inverse_geotransform_matrix(NULL, gt, igt))
	{
		rterror("DSM geotransform is singular");
		return false;
	}

	cam_build_basis(cam->yaw_deg, cam->pitch_deg, cam->roll_deg, &b);
	if (!cam_pixel_ray(cam, &b, (double)width * 0.5, (double)height * 0.5, u, v, ray))
		return true;

	/* Convert camera origin and ray direction to DSM pixel space without
	 * catastrophic cancellation on large projected coordinates. */
	ox = (cam->cam_x - gt[0]) * igt[1] + (cam->cam_y - gt[3]) * igt[2];
	oy = (cam->cam_x - gt[0]) * igt[4] + (cam->cam_y - gt[3]) * igt[5];
	dfx = ray[0] * igt[1] + ray[1] * igt[2];
	dfy = ray[0] * igt[4] + ray[1] * igt[5];

	if (!isfinite(ox) || !isfinite(oy) || !isfinite(dfx) || !isfinite(dfy))
		return true;

	/* Detect verticality strictly in world coordinates (before pixel scaling)
	 * so cos(-pi/2) remainders on fine-resolution rasters still take the
	 * direct 2x2 neighborhood fast path without misclassifying coarse-pixel
	 * oblique rays as vertical. */
	if (fabs(ray[0]) <= 1e-15 && fabs(ray[1]) <= 1e-15)
	{
		double z_g = 0.0, dz_dc = 0.0, dz_dr = 0.0;
		bool valid = false;

		if (ray[2] >= 0.0 || rt_band_get_isnodata_flag(band))
			return true;
		if (!cam_band_sample_grad(band, w, h, ox, oy, &z_g, &dz_dc, &dz_dr, &valid))
			return false;
		/* Reject any intersection strictly above the camera (behind ray origin). */
		if (valid && isfinite(z_g) && cam->cam_z >= z_g)
		{
			*hit_out = true;
			*x_out = cam->cam_x;
			*y_out = cam->cam_y;
			*z_out = z_g;
		}
		return true;
	}

	/* Canonicalize stationary pixel-space components relative to the total
	 * pixel-space speed (matching rt_horizon.c) and zero them for both DDA
	 * traversal and bilinear interpolation so sin(pi)/cos(pi/2) remainders
	 * preserve exact reflection symmetry across cell centers. */
	{
		double df_len = hypot(dfx, dfy);
		if (!isfinite(df_len) || df_len <= 0.0)
			return true;
		has_dx = (fabs(dfx) > 1e-12 * df_len);
		has_dy = (fabs(dfy) > 1e-12 * df_len);
		if (!has_dx)
			dfx = 0.0;
		if (!has_dy)
			dfy = 0.0;
	}

	/* Clip ray against DSM raster extent [0, w] x [0, h] before stepping. */
	t_min = 0.0;
	t_max = CAM_MAX_RAY_DIST;
	if (!cam_slab_clip(ox, dfx, (double)w, &t_min, &t_max) ||
	    !cam_slab_clip(oy, dfy, (double)h, &t_min, &t_max) ||
	    t_min >= t_max)
		return true;

	if (rt_band_get_isnodata_flag(band))
		return true;

	/*
	 * O(1)-memory direct 2D Amanatides-Woo DDA traversal across raster cells
	 * [cx, cx+1) x [cy, cy+1). t_next_x / t_next_y track the ray parameter to
	 * the next column/row grid line, advancing by t_delta_x / t_delta_y per
	 * cell crossed without heap allocation.
	 */
	step_x = dfx >= 0.0 ? 1 : -1;
	step_y = dfy >= 0.0 ? 1 : -1;
	t_delta_x = has_dx ? fabs(1.0 / dfx) : DBL_MAX;
	t_delta_y = has_dy ? fabs(1.0 / dfy) : DBL_MAX;

	cx = cam_clamp_i32(floor(ox + dfx * t_min), 0, (int32_t)w - 1);
	cy = cam_clamp_i32(floor(oy + dfy * t_min), 0, (int32_t)h - 1);
	t_next_x = has_dx ? (((double)(dfx >= 0.0 ? (cx + 1) : cx) - ox) / dfx) : DBL_MAX;
	t_next_y = has_dy ? (((double)(dfy >= 0.0 ? (cy + 1) : cy) - oy) / dfy) : DBL_MAX;
	t = t_min;

	while (t < t_max && cx >= 0 && cy >= 0 && (uint32_t)cx < w && (uint32_t)cy < h)
	{
		double t_cell_exit;
		double bps[4];
		int nbp = 2, i;

		if ((++iter & 63U) == 0U && cam_check_interrupt(NULL))
			return false;

		t_cell_exit = t_next_x < t_next_y ? t_next_x : t_next_y;
		if (t_cell_exit > t_max)
			t_cell_exit = t_max;

		/* Split the DDA cell interval at bilinear half-cell lines (cx+0.5, cy+0.5)
		 * so each of the resulting (up to 3) sub-segments lies strictly inside
		 * a single bilinear quad anchored at four pixel centers. */
		bps[0] = t;
		bps[1] = t_cell_exit;
		if (has_dx)
		{
			double tx = ((double)cx + 0.5 - ox) / dfx;
			if (tx > t + 1e-12 && tx < t_cell_exit - 1e-12)
				bps[nbp++] = tx;
		}
		if (has_dy)
		{
			double ty = ((double)cy + 0.5 - oy) / dfy;
			if (ty > t + 1e-12 && ty < t_cell_exit - 1e-12)
				bps[nbp++] = ty;
		}
		for (i = 0; i < nbp - 1; i++)
		{
			int j;
			for (j = i + 1; j < nbp; j++)
			{
				if (bps[j] < bps[i])
				{
					double tmp = bps[i];
					bps[i] = bps[j];
					bps[j] = tmp;
				}
			}
		}

		for (i = 0; i < nbp - 1; i++)
		{
			double t_hit = 0.0;
			int res;

			if (bps[i + 1] <= bps[i] + 1e-15)
				continue;
			res = cam_dsm_subseg_hit(
			    band, w, h, ox, oy, cam->cam_z, dfx, dfy, ray[2], bps[i], bps[i + 1], &t_hit);
			if (res == -2)
				return false;
			if (res > 0)
			{
				double hx = cam->cam_x + ray[0] * t_hit;
				double hy = cam->cam_y + ray[1] * t_hit;
				double hz = cam->cam_z + ray[2] * t_hit;
				if (isfinite(hx) && isfinite(hy) && isfinite(hz))
				{
					*hit_out = true;
					*x_out = hx;
					*y_out = hy;
					*z_out = hz;
				}
				return true;
			}
			if (res < 0)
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

	return true;
}

/* -------------------------------------------------------------------- */
/*  Linear algebra helpers for camera resection (strict C90, no goto)   */
/* -------------------------------------------------------------------- */

static void
cam_cross3(const double a[3], const double b[3], double out[3])
{
	out[0] = a[1] * b[2] - a[2] * b[1];
	out[1] = a[2] * b[0] - a[0] * b[2];
	out[2] = a[0] * b[1] - a[1] * b[0];
}

static double
cam_dot3(const double a[3], const double b[3])
{
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static double
cam_det3(const double m[3][3])
{
	return m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) -
	       m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
	       m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
}

/*
 * Jacobi symmetric eigendecomposition for n <= 12.
 * Returns eigenvalues in evals[0..n-1] and column eigenvectors in evecs[row * n + col].
 */
static bool
cam_jacobi_eigen(int n, const double *a_in, double *evals, double *evecs)
{
	double a[144];
	int i, j, p, q, iter;

	if (n <= 0 || n > 12)
		return false;

	memcpy(a, a_in, (size_t)n * (size_t)n * sizeof(double));
	for (i = 0; i < n; i++)
	{
		for (j = 0; j < n; j++)
			evecs[i * n + j] = (i == j) ? 1.0 : 0.0;
	}

	for (iter = 0; iter < 100 * n * n; iter++)
	{
		double max_off = 0.0;
		double app, aqq, apq, tau, t, c, s;

		p = 0;
		q = 1;
		for (i = 0; i < n; i++)
		{
			for (j = i + 1; j < n; j++)
			{
				double v = fabs(a[i * n + j]);
				if (v > max_off)
				{
					max_off = v;
					p = i;
					q = j;
				}
			}
		}
		if (max_off <= 1e-15)
			break;

		app = a[p * n + p];
		aqq = a[q * n + q];
		apq = a[p * n + q];
		if (fabs(apq) <= 1e-30)
			continue;

		tau = (aqq - app) / (2.0 * apq);
		t = (tau >= 0.0) ? (1.0 / (tau + sqrt(1.0 + tau * tau)))
				 : (-1.0 / (-tau + sqrt(1.0 + tau * tau)));
		c = 1.0 / sqrt(1.0 + t * t);
		s = t * c;

		a[p * n + p] = app - t * apq;
		a[q * n + q] = aqq + t * apq;
		a[p * n + q] = 0.0;
		a[q * n + p] = 0.0;

		for (i = 0; i < n; i++)
		{
			if (i != p && i != q)
			{
				double aip = a[i * n + p];
				double aiq = a[i * n + q];
				a[i * n + p] = c * aip - s * aiq;
				a[p * n + i] = a[i * n + p];
				a[i * n + q] = s * aip + c * aiq;
				a[q * n + i] = a[i * n + q];
			}
		}
		for (i = 0; i < n; i++)
		{
			double vip = evecs[i * n + p];
			double viq = evecs[i * n + q];
			evecs[i * n + p] = c * vip - s * viq;
			evecs[i * n + q] = s * vip + c * viq;
		}
	}

	for (i = 0; i < n; i++)
		evals[i] = a[i * n + i];

	/* Sort ascending by eigenvalue */
	for (i = 0; i < n - 1; i++)
	{
		int min_k = i;
		for (j = i + 1; j < n; j++)
		{
			if (evals[j] < evals[min_k])
				min_k = j;
		}
		if (min_k != i)
		{
			double tmp = evals[i];
			evals[i] = evals[min_k];
			evals[min_k] = tmp;
			for (j = 0; j < n; j++)
			{
				tmp = evecs[j * n + i];
				evecs[j * n + i] = evecs[j * n + min_k];
				evecs[j * n + min_k] = tmp;
			}
		}
	}

	return true;
}

/*
 * Gaussian elimination with partial pivoting for n <= 8.
 */
static bool
cam_solve_linear(int n, const double *a_in, const double *b_in, double *x)
{
	double a[64];
	double b[8];
	int i, j, k;

	if (n <= 0 || n > 8)
		return false;

	memcpy(a, a_in, (size_t)n * (size_t)n * sizeof(double));
	memcpy(b, b_in, (size_t)n * sizeof(double));

	for (i = 0; i < n; i++)
	{
		int pivot = i;
		double max_v = fabs(a[i * n + i]);
		for (k = i + 1; k < n; k++)
		{
			double v = fabs(a[k * n + i]);
			if (v > max_v)
			{
				max_v = v;
				pivot = k;
			}
		}
		if (!isfinite(max_v) || max_v < 1e-18)
			return false;
		if (pivot != i)
		{
			double tmp;
			for (j = i; j < n; j++)
			{
				tmp = a[i * n + j];
				a[i * n + j] = a[pivot * n + j];
				a[pivot * n + j] = tmp;
			}
			tmp = b[i];
			b[i] = b[pivot];
			b[pivot] = tmp;
		}
		for (k = i + 1; k < n; k++)
		{
			double factor = a[k * n + i] / a[i * n + i];
			a[k * n + i] = 0.0;
			for (j = i + 1; j < n; j++)
				a[k * n + j] -= factor * a[i * n + j];
			b[k] -= factor * b[i];
		}
	}

	for (i = n - 1; i >= 0; i--)
	{
		double sum = b[i];
		for (j = i + 1; j < n; j++)
			sum -= a[i * n + j] * x[j];
		x[i] = sum / a[i * n + i];
		if (!isfinite(x[i]))
			return false;
	}
	return true;
}

/*
 * Nearest rotation matrix in SO(3) via polar decomposition of M (3x3).
 */
static bool
cam_orthogonalize_rot(const double m[3][3], cam_basis *b_out)
{
	double mtm[9];
	double evals[3];
	double evecs[9];
	double inv_sqrt[3][3];
	double r[3][3];
	int i, j, k;

	for (i = 0; i < 3; i++)
	{
		for (j = 0; j < 3; j++)
		{
			double s = 0.0;
			for (k = 0; k < 3; k++)
				s += m[k][i] * m[k][j];
			mtm[i * 3 + j] = s;
		}
	}
	if (!cam_jacobi_eigen(3, mtm, evals, evecs))
		return false;
	if (evals[0] <= 1e-12 * fmax(evals[2], 1.0))
		return false;

	for (i = 0; i < 3; i++)
	{
		for (j = 0; j < 3; j++)
		{
			double s = 0.0;
			for (k = 0; k < 3; k++)
				s += evecs[i * 3 + k] * (1.0 / sqrt(evals[k])) * evecs[j * 3 + k];
			inv_sqrt[i][j] = s;
		}
	}
	for (i = 0; i < 3; i++)
	{
		for (j = 0; j < 3; j++)
		{
			double s = 0.0;
			for (k = 0; k < 3; k++)
				s += m[i][k] * inv_sqrt[k][j];
			r[i][j] = s;
		}
	}
	if (cam_det3(r) < 0.0)
	{
		for (i = 0; i < 3; i++)
			for (j = 0; j < 3; j++)
				r[i][j] = -r[i][j];
	}
	for (j = 0; j < 3; j++)
	{
		b_out->r[j] = r[0][j];
		b_out->d[j] = r[1][j];
		b_out->f[j] = r[2][j];
	}
	return true;
}

static bool
cam_eval_residuals_basis(const rt_camera_gcp *local_gcps,
			 size_t ngcps,
			 double cx,
			 double cy,
			 double cam_x,
			 double cam_y,
			 double cam_z,
			 const cam_basis *b,
			 double focal_px,
			 double k1,
			 bool *all_in_front_out,
			 double *sse_out,
			 bool *interrupted_out)
{
	size_t i;
	double sse = 0.0;
	bool all_front = true;

	for (i = 0; i < ngcps; i++)
	{
		double px = local_gcps[i].x - cam_x;
		double py = local_gcps[i].y - cam_y;
		double pz = local_gcps[i].z - cam_z;
		double p[3];
		double xc, yc, zc, depth, xn, yn, r2, radial, u, v, du, dv;

		if ((i & 1023U) == 0U && cam_check_interrupt(interrupted_out))
			return false;

		p[0] = px;
		p[1] = py;
		p[2] = pz;
		xc = cam_dot3(b->r, p);
		yc = cam_dot3(b->d, p);
		zc = cam_dot3(b->f, p);
		if (zc <= CAM_DEPTH_MIN)
			all_front = false;
		depth = zc > CAM_DEPTH_MIN ? zc : CAM_DEPTH_MIN;
		xn = xc / depth;
		yn = yc / depth;
		r2 = xn * xn + yn * yn;
		radial = 1.0 + fmax(k1 * r2, -1.0 / 3.0);
		u = cx + focal_px * radial * xn;
		v = cy + focal_px * radial * yn;
		du = u - local_gcps[i].u;
		dv = v - local_gcps[i].v;
		if (!isfinite(du) || !isfinite(dv))
			return false;
		sse += du * du + dv * dv;
	}

	if (all_in_front_out)
		*all_in_front_out = all_front;
	*sse_out = sse;
	return isfinite(sse);
}

static bool
cam_eval_residuals(const rt_camera_gcp *local_gcps,
		   size_t ngcps,
		   double cx,
		   double cy,
		   const rt_camera_pose *pose,
		   bool *all_in_front_out,
		   double *sse_out,
		   bool *interrupted_out)
{
	cam_basis b;
	cam_build_basis(pose->yaw_deg, pose->pitch_deg, pose->roll_deg, &b);
	return cam_eval_residuals_basis(local_gcps,
					ngcps,
					cx,
					cy,
					pose->cam_x,
					pose->cam_y,
					pose->cam_z,
					&b,
					pose->focal_px,
					pose->k1,
					all_in_front_out,
					sse_out,
					interrupted_out);
}

/*
 * 3D Direct Linear Transformation (DLT) initializer for non-coplanar scenes
 * with n >= 6 GCPs. Solves the homogeneous 12-unknown normalized camera system
 * K^-1 P X = [M | t] X via the smallest eigenvector of A^T A, using isotropic
 * centroid/scale normalization (Hartley-Zisserman) for numerical conditioning.
 *
 * Enforces det(M) > 0 for right-handed chirality, projects M onto SO(3) via
 * polar decomposition, recovers camera center C = mean - R^T t, and rejects
 * solutions that place any GCP behind the camera. Coplanar scenes make A rank-
 * deficient and fall through to cam_init_homography.
 */
static bool
cam_init_dlt3d(const rt_camera_gcp *local_gcps,
	       size_t ngcps,
	       double cx,
	       double cy,
	       double f0,
	       rt_camera_pose *cand_out,
	       bool *interrupted_out)
{
	double ata[144];
	double evals[12];
	double evecs[144];
	double mean[3] = {0.0, 0.0, 0.0};
	double sum_r2 = 0.0;
	double s_p, m_raw[3][3], t_raw[3], m_scale, t[3], c_p[3];
	cam_basis b;
	size_t i;
	int r, c;
	int front_count = 0;

	if (ngcps < 6)
		return false;

	for (i = 0; i < ngcps; i++)
	{
		if ((i & 1023U) == 0U && cam_check_interrupt(interrupted_out))
			return false;
		mean[0] += local_gcps[i].x;
		mean[1] += local_gcps[i].y;
		mean[2] += local_gcps[i].z;
	}
	mean[0] /= (double)ngcps;
	mean[1] /= (double)ngcps;
	mean[2] /= (double)ngcps;

	for (i = 0; i < ngcps; i++)
	{
		double dx = local_gcps[i].x - mean[0];
		double dy = local_gcps[i].y - mean[1];
		double dz = local_gcps[i].z - mean[2];
		if ((i & 1023U) == 0U && cam_check_interrupt(interrupted_out))
			return false;
		sum_r2 += dx * dx + dy * dy + dz * dz;
	}
	s_p = sqrt(sum_r2 / (double)ngcps);
	if (!isfinite(s_p) || s_p <= 1e-12)
		return false;

	memset(ata, 0, sizeof(ata));
	for (i = 0; i < ngcps; i++)
	{
		double qx = (local_gcps[i].x - mean[0]) / s_p;
		double qy = (local_gcps[i].y - mean[1]) / s_p;
		double qz = (local_gcps[i].z - mean[2]) / s_p;
		double xn = (local_gcps[i].u - cx) / f0;
		double yn = (local_gcps[i].v - cy) / f0;
		double row0[12];
		double row1[12];

		if ((i & 1023U) == 0U && cam_check_interrupt(interrupted_out))
			return false;

		row0[0] = qx;
		row0[1] = qy;
		row0[2] = qz;
		row0[3] = 1.0;
		row0[4] = 0.0;
		row0[5] = 0.0;
		row0[6] = 0.0;
		row0[7] = 0.0;
		row0[8] = -xn * qx;
		row0[9] = -xn * qy;
		row0[10] = -xn * qz;
		row0[11] = -xn;

		row1[0] = 0.0;
		row1[1] = 0.0;
		row1[2] = 0.0;
		row1[3] = 0.0;
		row1[4] = qx;
		row1[5] = qy;
		row1[6] = qz;
		row1[7] = 1.0;
		row1[8] = -yn * qx;
		row1[9] = -yn * qy;
		row1[10] = -yn * qz;
		row1[11] = -yn;

		for (r = 0; r < 12; r++)
		{
			for (c = r; c < 12; c++)
			{
				ata[r * 12 + c] += row0[r] * row0[c] + row1[r] * row1[c];
			}
		}
	}
	for (r = 0; r < 12; r++)
		for (c = 0; c < r; c++)
			ata[r * 12 + c] = ata[c * 12 + r];

	if (!cam_jacobi_eigen(12, ata, evals, evecs))
		return false;

	for (r = 0; r < 3; r++)
	{
		for (c = 0; c < 3; c++)
			m_raw[r][c] = evecs[(r * 4 + c) * 12 + 0];
		t_raw[r] = evecs[(r * 4 + 3) * 12 + 0];
	}

	m_scale = sqrt((m_raw[0][0] * m_raw[0][0] + m_raw[0][1] * m_raw[0][1] + m_raw[0][2] * m_raw[0][2] +
			m_raw[1][0] * m_raw[1][0] + m_raw[1][1] * m_raw[1][1] + m_raw[1][2] * m_raw[1][2] +
			m_raw[2][0] * m_raw[2][0] + m_raw[2][1] * m_raw[2][1] + m_raw[2][2] * m_raw[2][2]) /
		       3.0);
	if (!isfinite(m_scale) || m_scale <= 1e-12)
		return false;

	if (cam_det3(m_raw) < 0.0)
		m_scale = -m_scale;

	for (r = 0; r < 3; r++)
	{
		for (c = 0; c < 3; c++)
			m_raw[r][c] /= m_scale;
		t[r] = (t_raw[r] / m_scale) * s_p;
	}

	if (!cam_orthogonalize_rot(m_raw, &b))
		return false;

	c_p[0] = mean[0] - (b.r[0] * t[0] + b.d[0] * t[1] + b.f[0] * t[2]);
	c_p[1] = mean[1] - (b.r[1] * t[0] + b.d[1] * t[1] + b.f[1] * t[2]);
	c_p[2] = mean[2] - (b.r[2] * t[0] + b.d[2] * t[1] + b.f[2] * t[2]);

	for (i = 0; i < ngcps; i++)
	{
		double p[3];
		if ((i & 1023U) == 0U && cam_check_interrupt(interrupted_out))
			return false;
		p[0] = local_gcps[i].x - c_p[0];
		p[1] = local_gcps[i].y - c_p[1];
		p[2] = local_gcps[i].z - c_p[2];
		if (cam_dot3(b.f, p) > CAM_DEPTH_MIN)
			front_count++;
	}
	if ((size_t)front_count < ngcps)
		return false;

	memset(cand_out, 0, sizeof(*cand_out));
	cand_out->cam_x = c_p[0];
	cand_out->cam_y = c_p[1];
	cand_out->cam_z = c_p[2];
	cam_angles_from_basis(&b, &cand_out->yaw_deg, &cand_out->pitch_deg, &cand_out->roll_deg);
	cand_out->focal_px = f0;
	cand_out->k1 = 0.0;
	return isfinite(cand_out->cam_x) && isfinite(cand_out->cam_y) && isfinite(cand_out->cam_z);
}

/*
 * Planar homography initializer using the two dominant PCA axes (e1, e2) of the
 * centered 3D GCPs. Handles coplanar/near-coplanar terrain (including tilted
 * planes, not just z = const) and the minimum n == 4 case where 3D DLT is
 * underdetermined.
 *
 * Solves the 9-unknown homography H = [h1 h2 h3] from normalized plane coords
 * to calibrated image rays (xn, yn) via the smallest eigenvector of A^T A. Both
 * overall sign flips (+/-H) are evaluated; the cheiral solution placing every
 * GCP in front of the camera with lowest reprojection SSE wins.
 */
static bool
cam_init_homography(const rt_camera_gcp *local_gcps,
		    size_t ngcps,
		    double cx,
		    double cy,
		    double f0,
		    const double e1[3],
		    const double e2[3],
		    const double e3[3],
		    rt_camera_pose *cand_out,
		    bool *interrupted_out)
{
	double ata[81];
	double evals[9];
	double evecs[81];
	double h[3][3];
	double h1[3], h2[3], h3[3], n1, n2, scale;
	double rp[3][3], rw[3][3], tp[3], cp[3];
	double e_mat[3][3];
	double sum_r2 = 0.0, s_h;
	cam_basis b;
	size_t i;
	int r, c, k, sign_try;
	double best_sse = DBL_MAX;
	bool found = false;

	for (i = 0; i < ngcps; i++)
	{
		double p[3];
		double px, py;
		if ((i & 1023U) == 0U && cam_check_interrupt(interrupted_out))
			return false;
		p[0] = local_gcps[i].x;
		p[1] = local_gcps[i].y;
		p[2] = local_gcps[i].z;
		px = cam_dot3(p, e1);
		py = cam_dot3(p, e2);
		sum_r2 += px * px + py * py;
	}
	s_h = sqrt(sum_r2 / (double)ngcps);
	if (!isfinite(s_h) || s_h <= 1e-12)
		return false;

	memset(ata, 0, sizeof(ata));
	for (i = 0; i < ngcps; i++)
	{
		double p[3];
		double px, py, xn, yn;
		double row0[9];
		double row1[9];

		if ((i & 1023U) == 0U && cam_check_interrupt(interrupted_out))
			return false;

		p[0] = local_gcps[i].x;
		p[1] = local_gcps[i].y;
		p[2] = local_gcps[i].z;
		px = cam_dot3(p, e1) / s_h;
		py = cam_dot3(p, e2) / s_h;
		xn = (local_gcps[i].u - cx) / f0;
		yn = (local_gcps[i].v - cy) / f0;

		row0[0] = px;
		row0[1] = py;
		row0[2] = 1.0;
		row0[3] = 0.0;
		row0[4] = 0.0;
		row0[5] = 0.0;
		row0[6] = -xn * px;
		row0[7] = -xn * py;
		row0[8] = -xn;

		row1[0] = 0.0;
		row1[1] = 0.0;
		row1[2] = 0.0;
		row1[3] = px;
		row1[4] = py;
		row1[5] = 1.0;
		row1[6] = -yn * px;
		row1[7] = -yn * py;
		row1[8] = -yn;

		for (r = 0; r < 9; r++)
			for (c = r; c < 9; c++)
				ata[r * 9 + c] += row0[r] * row0[c] + row1[r] * row1[c];
	}
	for (r = 0; r < 9; r++)
		for (c = 0; c < r; c++)
			ata[r * 9 + c] = ata[c * 9 + r];

	if (!cam_jacobi_eigen(9, ata, evals, evecs))
		return false;

	for (r = 0; r < 3; r++)
		for (c = 0; c < 3; c++)
			h[r][c] = evecs[(r * 3 + c) * 9 + 0];

	for (r = 0; r < 3; r++)
	{
		e_mat[r][0] = e1[r];
		e_mat[r][1] = e2[r];
		e_mat[r][2] = e3[r];
	}

	for (sign_try = 0; sign_try < 2; sign_try++)
	{
		double sgn = (sign_try == 0) ? 1.0 : -1.0;
		rt_camera_pose cand;
		bool all_front = false;
		double sse = 0.0;

		for (r = 0; r < 3; r++)
		{
			h1[r] = sgn * h[r][0];
			h2[r] = sgn * h[r][1];
			h3[r] = sgn * h[r][2];
		}
		n1 = sqrt(cam_dot3(h1, h1));
		n2 = sqrt(cam_dot3(h2, h2));
		scale = 0.5 * (n1 + n2);
		if (!isfinite(scale) || scale <= 1e-12 || n1 <= 1e-12 || n2 <= 1e-12)
			continue;

		for (r = 0; r < 3; r++)
		{
			rp[r][0] = h1[r] / n1;
			rp[r][1] = h2[r] / n2;
			tp[r] = (h3[r] / scale) * s_h;
		}
		{
			double col0[3], col1[3], col2[3];
			for (r = 0; r < 3; r++)
			{
				col0[r] = rp[r][0];
				col1[r] = rp[r][1];
			}
			cam_cross3(col0, col1, col2);
			for (r = 0; r < 3; r++)
				rp[r][2] = col2[r];
		}

		/* Map plane-frame rotation R_p back to world frame via R_w = R_p * E^T,
		 * then polar-orthogonalize onto SO(3) to absorb scale/noise asymmetry
		 * between h1 and h2. */
		for (r = 0; r < 3; r++)
		{
			for (c = 0; c < 3; c++)
			{
				double s = 0.0;
				for (k = 0; k < 3; k++)
					s += rp[r][k] * e_mat[c][k];
				rw[r][c] = s;
			}
		}
		if (!cam_orthogonalize_rot(rw, &b))
			continue;

		cp[0] = -(b.r[0] * tp[0] + b.d[0] * tp[1] + b.f[0] * tp[2]);
		cp[1] = -(b.r[1] * tp[0] + b.d[1] * tp[1] + b.f[1] * tp[2]);
		cp[2] = -(b.r[2] * tp[0] + b.d[2] * tp[1] + b.f[2] * tp[2]);

		memset(&cand, 0, sizeof(cand));
		cand.cam_x = cp[0];
		cand.cam_y = cp[1];
		cand.cam_z = cp[2];
		cam_angles_from_basis(&b, &cand.yaw_deg, &cand.pitch_deg, &cand.roll_deg);
		cand.focal_px = f0;
		cand.k1 = 0.0;

		if (!cam_eval_residuals(local_gcps, ngcps, cx, cy, &cand, &all_front, &sse, interrupted_out))
		{
			if (interrupted_out && *interrupted_out)
				return false;
			continue;
		}
		if (all_front && sse < best_sse)
		{
			best_sse = sse;
			*cand_out = cand;
			found = true;
		}
	}

	return found;
}

/*
 * Verify that all GCPs remain in front of the camera and strictly inside the
 * invertible (unclamped) barrel-distortion domain, returning exact SSE.
 */
static bool
cam_eval_unclamped_invertible(const rt_camera_gcp *local_gcps,
			      size_t ngcps,
			      double cx,
			      double cy,
			      const rt_camera_pose *pose,
			      double *sse_out,
			      bool *interrupted_out)
{
	cam_basis b;
	double sse = 0.0;
	size_t i;

	cam_build_basis(pose->yaw_deg, pose->pitch_deg, pose->roll_deg, &b);
	for (i = 0; i < ngcps; i++)
	{
		double p[3];
		double xc, yc, zc, xn, yn, r2, radial, u, v, du, dv;

		if ((i & 1023U) == 0U && cam_check_interrupt(interrupted_out))
			return false;

		p[0] = local_gcps[i].x - pose->cam_x;
		p[1] = local_gcps[i].y - pose->cam_y;
		p[2] = local_gcps[i].z - pose->cam_z;
		xc = cam_dot3(b.r, p);
		yc = cam_dot3(b.d, p);
		zc = cam_dot3(b.f, p);
		if (zc <= CAM_DEPTH_MIN)
			return false;
		xn = xc / zc;
		yn = yc / zc;
		r2 = xn * xn + yn * yn;
		/* Reject points on or past the barrel distortion fold so the
		 * forward projection stays consistent with cam_pixel_ray(). */
		if (1.0 + 3.0 * pose->k1 * r2 <= 1e-9)
			return false;
		radial = 1.0 + pose->k1 * r2;
		u = cx + pose->focal_px * radial * xn;
		v = cy + pose->focal_px * radial * yn;
		du = u - local_gcps[i].u;
		dv = v - local_gcps[i].v;
		if (!isfinite(du) || !isfinite(dv))
			return false;
		sse += du * du + dv * dv;
	}
	*sse_out = sse;
	return isfinite(sse);
}

/*
 * Evaluate the 2 x nparams analytic Jacobian row (and optional residual) for a
 * single GCP under the body-frame SO(3) tangent rotation basis.
 *
 * When clamp_fold is false, rejects points with zc <= CAM_DEPTH_MIN (used by
 * cam_check_identifiable after unclamped invertibility has been verified).
 * When clamp_fold is true, clamps depth at CAM_DEPTH_MIN and radial factor at
 * the barrel fold limit (1 + 3*k1*r^2 = 0) with zeroed fold-region derivatives.
 */
static bool
cam_eval_gcp_jacobian(const rt_camera_gcp *gcp,
		      double cx,
		      double cy,
		      double cam_x,
		      double cam_y,
		      double cam_z,
		      const cam_basis *b,
		      double focal_px,
		      double k1,
		      int focal_idx,
		      int k1_idx,
		      bool clamp_fold,
		      double jrow[2][8],
		      double res_out[2])
{
	double p[3];
	double xc, yc, zc, depth, xn, yn, r2, phys, radial;
	double ju_xn, ju_yn, jv_xn, jv_yn;
	double jcam[2][3];
	int c;

	p[0] = gcp->x - cam_x;
	p[1] = gcp->y - cam_y;
	p[2] = gcp->z - cam_z;
	xc = cam_dot3(b->r, p);
	yc = cam_dot3(b->d, p);
	zc = cam_dot3(b->f, p);
	if (!clamp_fold && zc <= CAM_DEPTH_MIN)
		return false;

	depth = (zc > CAM_DEPTH_MIN) ? zc : CAM_DEPTH_MIN;
	xn = xc / depth;
	yn = yc / depth;
	r2 = xn * xn + yn * yn;
	if (clamp_fold)
	{
		phys = (1.0 + 3.0 * k1 * r2 > 0.0) ? 1.0 : 0.0;
		radial = 1.0 + fmax(k1 * r2, -1.0 / 3.0);
	}
	else
	{
		phys = 1.0;
		radial = 1.0 + k1 * r2;
	}

	if (res_out)
	{
		res_out[0] = (cx + focal_px * radial * xn) - gcp->u;
		res_out[1] = (cy + focal_px * radial * yn) - gcp->v;
	}

	ju_xn = focal_px * (radial + 2.0 * k1 * phys * xn * xn);
	ju_yn = focal_px * (2.0 * k1 * phys * xn * yn);
	jv_xn = ju_yn;
	jv_yn = focal_px * (radial + 2.0 * k1 * phys * yn * yn);

	/* Chain-rule partials wrt camera-frame coords (xc, yc, zc);
	 * zero dzc term when clamped at CAM_DEPTH_MIN to match residual eval. */
	jcam[0][0] = ju_xn / depth;
	jcam[0][1] = ju_yn / depth;
	jcam[0][2] = (zc > CAM_DEPTH_MIN) ? (-(ju_xn * xn + ju_yn * yn) / depth) : 0.0;
	jcam[1][0] = jv_xn / depth;
	jcam[1][1] = jv_yn / depth;
	jcam[1][2] = (zc > CAM_DEPTH_MIN) ? (-(jv_xn * xn + jv_yn * yn) / depth) : 0.0;

	/* d(u,v) / d(cam_pos) = -J_cam * R since p_cam = R * (X - C). */
	for (c = 0; c < 3; c++)
	{
		jrow[0][c] = -(jcam[0][0] * b->r[c] + jcam[0][1] * b->d[c] + jcam[0][2] * b->f[c]);
		jrow[1][c] = -(jcam[1][0] * b->r[c] + jcam[1][1] * b->d[c] + jcam[1][2] * b->f[c]);
	}

	/* Gimbal-lock-free body-frame SO(3) tangent perturbations
	 * dp_cam = -omega x p_cam (matches cam_apply_so3_step):
	 *   omega_r -> (0, zc, -yc)
	 *   omega_d -> (-zc, 0, xc)
	 *   omega_f -> (yc, -xc, 0) */
	jrow[0][3] = jcam[0][1] * zc - jcam[0][2] * yc;
	jrow[1][3] = jcam[1][1] * zc - jcam[1][2] * yc;
	jrow[0][4] = -jcam[0][0] * zc + jcam[0][2] * xc;
	jrow[1][4] = -jcam[1][0] * zc + jcam[1][2] * xc;
	jrow[0][5] = jcam[0][0] * yc - jcam[0][1] * xc;
	jrow[1][5] = jcam[1][0] * yc - jcam[1][1] * xc;

	if (focal_idx >= 0)
	{
		jrow[0][focal_idx] = radial * xn;
		jrow[1][focal_idx] = radial * yn;
	}
	if (k1_idx >= 0)
	{
		jrow[0][k1_idx] = focal_px * r2 * phys * xn;
		jrow[1][k1_idx] = focal_px * r2 * phys * yn;
	}
	return true;
}

/*
 * Check that all requested camera parameters are independently identifiable
 * from the GCPs by inspecting the eigenvalues of the column-normalized normal
 * matrix C = D^-1 J^T J D^-1.
 */
static bool
cam_check_identifiable(const rt_camera_gcp *local_gcps,
		       size_t ngcps,
		       const rt_camera_pose *pose,
		       bool solve_focal,
		       bool solve_distortion,
		       bool *interrupted_out)
{
	int nparams = 6 + (solve_focal ? 1 : 0) + (solve_distortion ? 1 : 0);
	int focal_idx = solve_focal ? 6 : -1;
	int k1_idx = solve_distortion ? (solve_focal ? 7 : 6) : -1;
	double jtj[64];
	double corr[64] = {0.0};
	double scale[8];
	double evals[8];
	double evecs[64];
	cam_basis b;
	size_t i;
	int r, c;

	memset(jtj, 0, sizeof(jtj));
	cam_build_basis(pose->yaw_deg, pose->pitch_deg, pose->roll_deg, &b);

	for (i = 0; i < ngcps; i++)
	{
		double jrow[2][8];

		if ((i & 1023U) == 0U && cam_check_interrupt(interrupted_out))
			return false;
		if (!cam_eval_gcp_jacobian(&local_gcps[i],
					   0.0,
					   0.0,
					   pose->cam_x,
					   pose->cam_y,
					   pose->cam_z,
					   &b,
					   pose->focal_px,
					   pose->k1,
					   focal_idx,
					   k1_idx,
					   false,
					   jrow,
					   NULL))
			return false;

		for (r = 0; r < nparams; r++)
		{
			double g0 = jrow[0][r];
			double g1 = jrow[1][r];
			for (c = r; c < nparams; c++)
				jtj[r * nparams + c] += g0 * jrow[0][c] + g1 * jrow[1][c];
		}
	}

	for (r = 0; r < nparams; r++)
	{
		scale[r] = sqrt(jtj[r * nparams + r]);
		if (!isfinite(scale[r]) || scale[r] <= 1e-12)
			return false;
	}

	for (r = 0; r < nparams; r++)
	{
		for (c = r; c < nparams; c++)
		{
			double v = jtj[r * nparams + c] / (scale[r] * scale[c]);
			if (!isfinite(v))
				return false;
			corr[r * nparams + c] = v;
			corr[c * nparams + r] = v;
		}
	}

	if (!cam_jacobi_eigen(nparams, corr, evals, evecs))
		return false;
	if (!isfinite(evals[0]) || !isfinite(evals[nparams - 1]) || evals[nparams - 1] <= 0.0)
		return false;
	return (evals[0] > CAM_IDENT_COND_MIN * evals[nparams - 1]);
}

/*
 * Damped Levenberg-Marquardt bundle adjustment for a single camera pose with
 * analytic Jacobians and column-scaled Marquardt damping.
 *
 * Parameter vector / Jacobian column layout (nparams = 6, 7, or 8):
 *   cols 0..2      : camera center (cam_x, cam_y, cam_z) in centroid-shifted ENU
 *   cols 3..5      : body-frame SO(3) tangent rotation (omega_r, omega_d, omega_f) in radians
 *   col  focal_idx : focal_px (6 if solve_focal, else -1)
 *   col  k1_idx    : Brown radial k1 (7 if both solved, 6 if k1 only, else -1)
 *
 * Residuals are (u_proj - u_obs, v_proj - v_obs) in pixels. Columns are
 * normalized by their L2 norm before adding lambda * max(diag, 1) so damping
 * is dimensionless across meters, radians, pixels, and distortion coefficient.
 */
static bool
cam_lm_optimize(const rt_camera_gcp *local_gcps,
		size_t ngcps,
		double cx,
		double cy,
		bool solve_focal,
		bool solve_distortion,
		rt_camera_pose *pose_io,
		double *sse_out,
		bool *interrupted_out,
		bool *degenerate_out)
{
	int nparams = 6 + (solve_focal ? 1 : 0) + (solve_distortion ? 1 : 0);
	int focal_idx = solve_focal ? 6 : -1;
	int k1_idx = solve_distortion ? (solve_focal ? 7 : 6) : -1;
	rt_camera_pose cur = *pose_io;
	cam_basis cur_b;
	double cur_sse = 0.0;
	bool cur_front = false;
	bool converged = false;
	double lambda = 1e-3;
	int iter;

	if (interrupted_out)
		*interrupted_out = false;
	if (degenerate_out)
		*degenerate_out = false;
	if (!isfinite(cur.focal_px) || cur.focal_px < CAM_FOCAL_MIN || cur.focal_px > CAM_FOCAL_MAX)
		return false;
	if (!isfinite(cur.k1) || fabs(cur.k1) > CAM_K1_MAX)
		return false;
	cam_build_basis(cur.yaw_deg, cur.pitch_deg, cur.roll_deg, &cur_b);
	if (!cam_eval_residuals_basis(local_gcps,
				      ngcps,
				      cx,
				      cy,
				      cur.cam_x,
				      cur.cam_y,
				      cur.cam_z,
				      &cur_b,
				      cur.focal_px,
				      cur.k1,
				      &cur_front,
				      &cur_sse,
				      interrupted_out))
		return false;

	for (iter = 0; iter < 120; iter++)
	{
		double jtj[64];
		double jtr[8];
		double col_norm2[8];
		double scale[8];
		double jtj_s[64] = {0.0};
		double jtr_s[8] = {0.0};
		double dp_s[8] = {0.0};
		size_t i;
		int r, c, attempt;
		bool accepted = false;
		double max_grad = 0.0;

		if (cam_check_interrupt(interrupted_out))
			return false;

		memset(jtj, 0, sizeof(jtj));
		memset(jtr, 0, sizeof(jtr));
		memset(col_norm2, 0, sizeof(col_norm2));

		for (i = 0; i < ngcps; i++)
		{
			double jrow[2][8];
			double res[2];

			if ((i & 1023U) == 0U && cam_check_interrupt(interrupted_out))
				return false;
			cam_eval_gcp_jacobian(&local_gcps[i],
					      cx,
					      cy,
					      cur.cam_x,
					      cur.cam_y,
					      cur.cam_z,
					      &cur_b,
					      cur.focal_px,
					      cur.k1,
					      focal_idx,
					      k1_idx,
					      true,
					      jrow,
					      res);

			for (r = 0; r < nparams; r++)
			{
				double g0 = jrow[0][r];
				double g1 = jrow[1][r];
				col_norm2[r] += g0 * g0 + g1 * g1;
				jtr[r] += g0 * res[0] + g1 * res[1];
				for (c = r; c < nparams; c++)
					jtj[r * nparams + c] += g0 * jrow[0][c] + g1 * jrow[1][c];
			}
		}

		for (r = 0; r < nparams; r++)
		{
			scale[r] = sqrt(col_norm2[r]);
			if (!isfinite(scale[r]) || scale[r] < 1e-6)
				scale[r] = 1.0;
			if (fabs(jtr[r] / scale[r]) > max_grad)
				max_grad = fabs(jtr[r] / scale[r]);
		}
		if (max_grad < 1e-8)
		{
			converged = true;
			break;
		}

		for (attempt = 0; attempt < 16; attempt++)
		{
			rt_camera_pose trial = cur;
			cam_basis trial_b;
			double trial_sse = 0.0;
			bool trial_front = false;
			double step_norm = 0.0;

			if (cam_check_interrupt(interrupted_out))
				return false;

			for (r = 0; r < nparams; r++)
			{
				for (c = r; c < nparams; c++)
				{
					double v = jtj[r * nparams + c] / (scale[r] * scale[c]);
					if (r == c)
						v += lambda * fmax(v, 1.0);
					jtj_s[r * nparams + c] = v;
					jtj_s[c * nparams + r] = v;
				}
				jtr_s[r] = -jtr[r] / scale[r];
			}

			if (!cam_solve_linear(nparams, jtj_s, jtr_s, dp_s))
			{
				lambda *= 10.0;
				if (lambda > 1e14)
					break;
				continue;
			}

			for (r = 0; r < nparams; r++)
				step_norm += dp_s[r] * dp_s[r];
			step_norm = sqrt(step_norm);

			trial.cam_x += dp_s[0] / scale[0];
			trial.cam_y += dp_s[1] / scale[1];
			trial.cam_z += dp_s[2] / scale[2];
			cam_apply_so3_step(&cur_b,
					   dp_s[3] / scale[3],
					   dp_s[4] / scale[4],
					   dp_s[5] / scale[5],
					   &trial_b);
			if (focal_idx >= 0)
			{
				double nf = trial.focal_px + dp_s[focal_idx] / scale[focal_idx];
				if (!isfinite(nf) || nf < CAM_FOCAL_MIN || nf > CAM_FOCAL_MAX)
				{
					lambda *= 10.0;
					if (lambda > 1e14)
						break;
					continue;
				}
				trial.focal_px = nf;
			}
			if (k1_idx >= 0)
			{
				double nk = trial.k1 + dp_s[k1_idx] / scale[k1_idx];
				if (!isfinite(nk) || fabs(nk) > CAM_K1_MAX)
				{
					lambda *= 10.0;
					if (lambda > 1e14)
						break;
					continue;
				}
				trial.k1 = nk;
			}

			/* Accept only strictly lower SSE that preserves cheirality
			 * (all GCPs in front of camera once achieved); relax lambda by
			 * 0.25 on success, tighten by 10x on rejection. */
			if (cam_eval_residuals_basis(local_gcps,
						     ngcps,
						     cx,
						     cy,
						     trial.cam_x,
						     trial.cam_y,
						     trial.cam_z,
						     &trial_b,
						     trial.focal_px,
						     trial.k1,
						     &trial_front,
						     &trial_sse,
						     interrupted_out) &&
			    (trial_front || !cur_front) &&
			    trial_sse < cur_sse)
			{
				double rel = (cur_sse - trial_sse) / fmax(cur_sse, 1e-12);
				cur = trial;
				cur_b = trial_b;
				cur_sse = trial_sse;
				cur_front = trial_front;
				lambda = fmax(lambda * 0.25, 1e-12);
				accepted = true;
				if (rel < 1e-14 && step_norm < 1e-10)
				{
					converged = true;
					iter = 120;
					break;
				}
				break;
			}
			if (interrupted_out && *interrupted_out)
				return false;
			lambda *= 10.0;
			if (lambda > 1e14)
				break;
		}
		if (!accepted)
			break;
	}

	if (!converged || !cur_front || !isfinite(cur_sse))
		return false;

	cam_angles_from_basis(&cur_b, &cur.yaw_deg, &cur.pitch_deg, &cur.roll_deg);

	/* Reject folded/clamped distortion solutions and recompute true SSE. */
	if (!cam_eval_unclamped_invertible(local_gcps, ngcps, cx, cy, &cur, &cur_sse, interrupted_out))
		return false;

	/* Reject poses whose requested parameters are collinear/unidentifiable. */
	if (!cam_check_identifiable(local_gcps, ngcps, &cur, solve_focal, solve_distortion, interrupted_out))
	{
		if (degenerate_out && !(interrupted_out && *interrupted_out))
			*degenerate_out = true;
		return false;
	}

	*pose_io = cur;
	*sse_out = cur_sse;
	return true;
}

static bool
cam_check_nondegenerate(const rt_camera_gcp *local_gcps,
			size_t ngcps,
			double e1[3],
			double e2[3],
			double e3[3],
			bool *coplanar_out,
			bool *interrupted_out)
{
	double cov3[9] = {0.0};
	double eval3[3], evec3[9];
	double mu = 0.0, mv = 0.0;
	double cxx = 0.0, cxy = 0.0, cyy = 0.0;
	double tr, disc, l0, l1;
	size_t i;
	int r, c;

	for (i = 0; i < ngcps; i++)
	{
		double p[3];
		if ((i & 1023U) == 0U && cam_check_interrupt(interrupted_out))
			return false;
		p[0] = local_gcps[i].x;
		p[1] = local_gcps[i].y;
		p[2] = local_gcps[i].z;
		for (r = 0; r < 3; r++)
			for (c = 0; c < 3; c++)
				cov3[r * 3 + c] += p[r] * p[c];
		mu += local_gcps[i].u;
		mv += local_gcps[i].v;
	}
	if (!cam_jacobi_eigen(3, cov3, eval3, evec3))
		return false;

	if (eval3[2] <= 1e-18 || eval3[1] <= 1e-12 * eval3[2])
		return false;

	*coplanar_out = (eval3[0] <= 1e-6 * eval3[2]);

	/* Eigenvectors are sorted ascending: e1 = largest, e2 = second, e3 = e1 x e2. */
	for (r = 0; r < 3; r++)
	{
		e1[r] = evec3[r * 3 + 2];
		e2[r] = evec3[r * 3 + 1];
	}
	cam_cross3(e1, e2, e3);

	mu /= (double)ngcps;
	mv /= (double)ngcps;
	for (i = 0; i < ngcps; i++)
	{
		double du = local_gcps[i].u - mu;
		double dv = local_gcps[i].v - mv;
		if ((i & 1023U) == 0U && cam_check_interrupt(interrupted_out))
			return false;
		cxx += du * du;
		cxy += du * dv;
		cyy += dv * dv;
	}
	tr = cxx + cyy;
	disc = sqrt(fmax(0.0, (cxx - cyy) * (cxx - cyy) + 4.0 * cxy * cxy));
	l0 = 0.5 * (tr + disc);
	l1 = 0.5 * (tr - disc);
	if (l0 <= 1e-18 || l1 <= 1e-12 * l0)
		return false;

	return true;
}

bool
rt_solve_camera(const rt_camera_gcp *gcps,
		size_t ngcps,
		uint32_t width,
		uint32_t height,
		bool has_initial_pos,
		bool has_initial_yaw,
		bool has_initial_pitch,
		bool has_initial_focal,
		bool solve_focal,
		bool solve_distortion,
		const rt_camera_pose *initial,
		rt_camera_pose *pose_out)
{
	int nparams = 6 + (solve_focal ? 1 : 0) + (solve_distortion ? 1 : 0);
	rt_camera_gcp *local_gcps = NULL;
	double mean_x = 0.0, mean_y = 0.0, mean_z = 0.0;
	double world_span = 0.0, img_span = 0.0;
	double cx, cy, f0;
	double e1[3], e2[3], e3[3];
	bool coplanar = false;
	bool interrupted = false;
	bool any_degenerate = false;
	rt_camera_pose cands[8];
	int ncands = 0;
	rt_camera_pose best_pose;
	double best_sse = DBL_MAX;
	bool solved = false;
	size_t i;
	int k;

	if (!gcps || !initial || !pose_out)
	{
		rterror("NULL argument");
		return false;
	}
	if (width == 0 || height == 0)
	{
		rterror("width and height must be positive");
		return false;
	}
	if (ngcps < 4)
	{
		rterror("at least 4 GCPs are required");
		return false;
	}
	if (2U * ngcps < (size_t)nparams)
	{
		rterror("insufficient GCPs for requested parameters");
		return false;
	}

	if (!isfinite(initial->roll_deg) || !isfinite(initial->k1))
	{
		rterror("initial roll and k1 must be finite");
		return false;
	}
	if (fabs(initial->k1) > CAM_K1_MAX)
	{
		rterror("initial k1 must be within [-1, 1]");
		return false;
	}
	if (has_initial_pos && (!isfinite(initial->cam_x) || !isfinite(initial->cam_y) || !isfinite(initial->cam_z)))
	{
		rterror("initial_pos must be finite");
		return false;
	}
	if (has_initial_yaw && !isfinite(initial->yaw_deg))
	{
		rterror("initial yaw must be finite");
		return false;
	}
	if (has_initial_pitch && !isfinite(initial->pitch_deg))
	{
		rterror("initial pitch must be finite");
		return false;
	}
	if (has_initial_focal &&
	    (!isfinite(initial->focal_px) || initial->focal_px < CAM_FOCAL_MIN || initial->focal_px > CAM_FOCAL_MAX))
	{
		rterror("focal_length must be finite and within [1, 1e8]");
		return false;
	}

	for (i = 0; i < ngcps; i++)
	{
		if ((i & 1023U) == 0U && cam_check_interrupt(&interrupted))
		{
			rterror("camera pose solve interrupted");
			return false;
		}
		if (!isfinite(gcps[i].u) || !isfinite(gcps[i].v) ||
		    !isfinite(gcps[i].x) || !isfinite(gcps[i].y) || !isfinite(gcps[i].z))
		{
			rterror("all GCP coordinates must be finite");
			return false;
		}
		mean_x += gcps[i].x;
		mean_y += gcps[i].y;
		mean_z += gcps[i].z;
	}
	mean_x /= (double)ngcps;
	mean_y /= (double)ngcps;
	mean_z /= (double)ngcps;

	/* Subtract the world GCP centroid before initialization and optimization
	 * to prevent catastrophic cancellation on large projected CRS coordinates
	 * (e.g. UTM northings ~1e6-1e7 m) and improve normal-equation conditioning. */
	if (ngcps > RT_MAX_ALLOC_SIZE / sizeof(rt_camera_gcp))
	{
		rterror("GCP buffer exceeds maximum allocation size");
		return false;
	}
	local_gcps = rtalloc(sizeof(rt_camera_gcp) * ngcps);
	if (!local_gcps)
	{
		rterror("Out of memory allocating GCP buffer");
		return false;
	}

	cx = (double)width * 0.5;
	cy = (double)height * 0.5;
	for (i = 0; i < ngcps; i++)
	{
		double dx = gcps[i].x - mean_x;
		double dy = gcps[i].y - mean_y;
		double dz = gcps[i].z - mean_z;
		double r_w = sqrt(dx * dx + dy * dy + dz * dz);
		double r_i = hypot(gcps[i].u - cx, gcps[i].v - cy);
		if ((i & 1023U) == 0U && cam_check_interrupt(&interrupted))
		{
			rtdealloc(local_gcps);
			rterror("camera pose solve interrupted");
			return false;
		}
		local_gcps[i].u = gcps[i].u;
		local_gcps[i].v = gcps[i].v;
		local_gcps[i].x = dx;
		local_gcps[i].y = dy;
		local_gcps[i].z = dz;
		if (r_w > world_span)
			world_span = r_w;
		if (r_i > img_span)
			img_span = r_i;
	}

	if (!cam_check_nondegenerate(local_gcps, ngcps, e1, e2, e3, &coplanar, &interrupted))
	{
		rtdealloc(local_gcps);
		if (interrupted)
			rterror("camera pose solve interrupted");
		else
			rterror("GCPs are collinear or degenerate");
		return false;
	}

	/* Default focal length: 35 mm equivalent on full-frame diagonal. */
	f0 = has_initial_focal ? initial->focal_px
			       : hypot((double)width, (double)height) * 35.0 / hypot(36.0, 24.0);
	f0 = cam_clamp(f0, CAM_FOCAL_MIN, CAM_FOCAL_MAX);

	/* Candidate 1: caller-supplied pose (with geometric fill for omitted fields). */
	if (has_initial_pos || has_initial_yaw || has_initial_pitch)
	{
		rt_camera_pose c;
		double dist = f0 * world_span / fmax(img_span, 1.0);

		memset(&c, 0, sizeof(c));
		c.focal_px = f0;
		c.roll_deg = initial->roll_deg;
		c.k1 = initial->k1;
		if (has_initial_pos)
		{
			c.cam_x = initial->cam_x - mean_x;
			c.cam_y = initial->cam_y - mean_y;
			c.cam_z = initial->cam_z - mean_z;
			if (has_initial_yaw && has_initial_pitch)
			{
				c.yaw_deg = initial->yaw_deg;
				c.pitch_deg = cam_clamp(initial->pitch_deg, -90.0, 90.0);
			}
			else
			{
				double dlen = sqrt(c.cam_x * c.cam_x + c.cam_y * c.cam_y + c.cam_z * c.cam_z);
				if (dlen > 1e-9)
				{
					double fx = -c.cam_x / dlen;
					double fy = -c.cam_y / dlen;
					double fz = -c.cam_z / dlen;
					c.yaw_deg = has_initial_yaw ? initial->yaw_deg : cam_wrap_yaw(atan2(fx, fy) * CAM_RAD2DEG);
					c.pitch_deg = has_initial_pitch ? cam_clamp(initial->pitch_deg, -90.0, 90.0)
									: asin(cam_clamp(fz, -1.0, 1.0)) * CAM_RAD2DEG;
				}
				else
				{
					c.yaw_deg = has_initial_yaw ? initial->yaw_deg : 0.0;
					c.pitch_deg = has_initial_pitch ? cam_clamp(initial->pitch_deg, -90.0, 90.0) : -90.0;
				}
			}
		}
		else
		{
			cam_basis b;
			c.yaw_deg = has_initial_yaw ? initial->yaw_deg : 0.0;
			c.pitch_deg = has_initial_pitch ? cam_clamp(initial->pitch_deg, -90.0, 90.0) : -90.0;
			cam_build_basis(c.yaw_deg, c.pitch_deg, c.roll_deg, &b);
			c.cam_x = -dist * b.f[0];
			c.cam_y = -dist * b.f[1];
			c.cam_z = -dist * b.f[2];
		}
		cands[ncands++] = c;
	}

	/* Candidate 2: 3D DLT (when non-coplanar and n >= 6). */
	if (!coplanar && ngcps >= 6)
	{
		rt_camera_pose dlt;
		if (cam_init_dlt3d(local_gcps, ngcps, cx, cy, f0, &dlt, &interrupted))
		{
			dlt.k1 = initial->k1;
			cands[ncands++] = dlt;
		}
		if (interrupted)
		{
			rtdealloc(local_gcps);
			rterror("camera pose solve interrupted");
			return false;
		}
	}

	/* Candidate 3: Planar homography DLT (handles coplanar terrain and n == 4). */
	{
		rt_camera_pose hom;
		if (cam_init_homography(local_gcps, ngcps, cx, cy, f0, e1, e2, e3, &hom, &interrupted))
		{
			hom.k1 = initial->k1;
			cands[ncands++] = hom;
		}
		if (interrupted)
		{
			rtdealloc(local_gcps);
			rterror("camera pose solve interrupted");
			return false;
		}
	}

	/* Candidate 4: Nadir centroid fallback. */
	{
		rt_camera_pose fallback;
		double dist = f0 * world_span / fmax(img_span, 1.0);
		memset(&fallback, 0, sizeof(fallback));
		fallback.cam_x = 0.0;
		fallback.cam_y = 0.0;
		fallback.cam_z = fmax(dist, 1.0);
		fallback.yaw_deg = 0.0;
		fallback.pitch_deg = -90.0;
		fallback.roll_deg = initial->roll_deg;
		fallback.focal_px = f0;
		fallback.k1 = initial->k1;
		cands[ncands++] = fallback;
	}

	/* If solving focal length without an explicit initial guess, also seed
	 * wider and narrower focal candidates for robustness. */
	if (solve_focal && !has_initial_focal && ncands > 0)
	{
		double factors[2] = {0.6, 1.6};
		int fi;
		for (fi = 0; fi < 2 && ncands < 8; fi++)
		{
			rt_camera_pose alt;
			double f_alt = cam_clamp(f0 * factors[fi], CAM_FOCAL_MIN, CAM_FOCAL_MAX);
			if (!coplanar && ngcps >= 6 &&
			    cam_init_dlt3d(local_gcps, ngcps, cx, cy, f_alt, &alt, &interrupted))
			{
				alt.k1 = initial->k1;
				cands[ncands++] = alt;
			}
			else if (!interrupted &&
				 cam_init_homography(local_gcps, ngcps, cx, cy, f_alt, e1, e2, e3, &alt, &interrupted))
			{
				alt.k1 = initial->k1;
				cands[ncands++] = alt;
			}
			if (interrupted)
			{
				rtdealloc(local_gcps);
				rterror("camera pose solve interrupted");
				return false;
			}
		}
	}

	memset(&best_pose, 0, sizeof(best_pose));
	for (k = 0; k < ncands; k++)
	{
		rt_camera_pose trial = cands[k];
		double trial_sse = 0.0;
		bool degenerate = false;

		interrupted = false;
		if (cam_lm_optimize(local_gcps,
				    ngcps,
				    cx,
				    cy,
				    solve_focal,
				    solve_distortion,
				    &trial,
				    &trial_sse,
				    &interrupted,
				    &degenerate))
		{
			if (!solved || trial_sse < best_sse)
			{
				best_pose = trial;
				best_sse = trial_sse;
				solved = true;
			}
		}
		if (degenerate)
			any_degenerate = true;
		if (interrupted)
		{
			rtdealloc(local_gcps);
			rterror("camera pose solve interrupted");
			return false;
		}
		if (solved && best_sse < 1e-6 * (double)ngcps)
			break;
	}

	rtdealloc(local_gcps);
	if (!solved)
	{
		if (any_degenerate)
			rterror("camera parameters are degenerate or unidentifiable for the given GCPs");
		else
			rterror("failed to converge to a valid camera pose");
		return false;
	}

	best_pose.cam_x += mean_x;
	best_pose.cam_y += mean_y;
	best_pose.cam_z += mean_z;
	best_pose.rms_px = sqrt(best_sse / (double)ngcps);
	if (!isfinite(best_pose.cam_x) || !isfinite(best_pose.cam_y) || !isfinite(best_pose.cam_z) ||
	    !isfinite(best_pose.yaw_deg) || !isfinite(best_pose.pitch_deg) || !isfinite(best_pose.roll_deg) ||
	    !isfinite(best_pose.focal_px) || !isfinite(best_pose.k1) || !isfinite(best_pose.rms_px))
	{
		rterror("solved camera pose contains non-finite values");
		return false;
	}

	*pose_out = best_pose;
	return true;
}

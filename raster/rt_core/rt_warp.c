/*
 *
 * WKTRaster - Raster Types for PostGIS
 *
 * Copyright (C) 2013 Bborie Park <dustymugs@gmail.com>
 * Copyright (C) 2011-2013 Regents of the University of California
 *   <bkpark@ucdavis.edu>
 * Copyright (C) 2010-2011 Jorge Arevalo <jorge.arevalo@deimos-space.com>
 * Copyright (C) 2010-2011 David Zwarg <dzwarg@azavea.com>
 * Copyright (C) 2009-2011 Pierre Racine <pierre.racine@sbf.ulaval.ca>
 * Copyright (C) 2009-2011 Mateusz Loskot <mateusz@loskot.net>
 * Copyright (C) 2008-2009 Sandro Santilli <strk@kbt.io>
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

#include "../../postgis_config.h"

#include <math.h>

#include "librtcore.h"
#include "librtcore_internal.h"

/******************************************************************************
 * rt_raster_gdal_warp()
 ******************************************************************************/

typedef struct _rti_warp_arg_t *_rti_warp_arg;
struct _rti_warp_arg_t {

	struct {
		GDALDriverH drv;
		GDALDatasetH ds;
		char *srs;
		int destroy_drv;
	} src, dst;

	GDALWarpOptions *wopts;

	struct {
		struct {
			char **item;
			int len;
		} option;

		struct {
			void *transform;
			void *imgproj;
			void *approx;
		} arg;

		GDALTransformerFunc func;
	} transform;
};

static _rti_warp_arg
_rti_warp_arg_init()
{
	_rti_warp_arg arg = NULL;

	arg = rtalloc(sizeof(struct _rti_warp_arg_t));
	if (!arg)
	{
		rterror("Could not allocate memory for _rti_warp_arg");
		return NULL;
	}

	arg->src.drv = NULL;
	arg->src.destroy_drv = 0;
	arg->src.ds = NULL;
	arg->src.srs = NULL;

	arg->dst.drv = NULL;
	arg->dst.destroy_drv = 0;
	arg->dst.ds = NULL;
	arg->dst.srs = NULL;

	arg->wopts = NULL;

	arg->transform.option.item = NULL;
	arg->transform.option.len = 0;

	arg->transform.arg.transform = NULL;
	arg->transform.arg.imgproj = NULL;
	arg->transform.arg.approx = NULL;

	arg->transform.func = NULL;

	return arg;
}

/*
 * Use ceiling semantics so fractional output dimensions cover the source
 * extent, but keep nearly integral dimensions rounded for compatibility.
 */
static int
_rti_warp_ceil_dimension(double extent_size, double scale)
{
	double pixels;
	double rounded;

	if (scale == 0.0 || isnan(scale))
	{
		rterror("Scale cannot be zero");
		return 0;
	}

	pixels = fabs(extent_size) / scale;
	rounded = floor(pixels + 0.5);

	if (FLT_EQ(pixels, rounded))
		return (int)fmax(rounded, 1);

	return (int)fmax(ceil(pixels), 1);
}

static bool
_rti_warp_nonzero(const double *value)
{ return value && !isnan(*value) && *value != 0.0; }

/*
 * Bound the source envelope in raster coordinates. For an aligned extent,
 * reduce the anchor to its fractional cell coordinates to avoid cancellation
 * when an equivalent grid origin is far from the source. The inverse
 * helpers in rt_raster.c use double precision and geopoint_to_cell also
 * rounds each point before we can distinguish lower and upper bounds.
 */
static const char *
_rti_warp_fit_extent(rt_envelope *extent, double gt[6], bool aligned, bool fit_scale, int dim[2])
{
	const long double kx = gt[2], ky = gt[4];
	if (fit_scale)
	{
		const long double w = extent->MaxX - extent->MinX, h = extent->MaxY - extent->MinY;
		const long double area = fabsl((long double)gt[1] * gt[5] - kx * ky);
		if (w * fabsl(gt[5]) + h * fabsl(kx) > dim[0] * area ||
		    h * fabsl(gt[1]) + w * fabsl(ky) > dim[1] * area)
		{
			/* Allow room for the shear across the full width and height. */
			gt[1] = (w + dim[1] * fabsl(kx)) / dim[0];
			gt[5] = -(h + dim[0] * fabsl(ky)) / dim[1];
		}
	}

	const long double sx = gt[1], sy = gt[5], det = sx * sy - kx * ky;
	if (!isfinite(det) || fabsl(det) <= 4 * DBL_EPSILON * (fabsl(sx * sy) + fabsl(kx * ky)))
		return "Cannot align a singular raster transform";

	/* Take the remainder before division can round away the grid phase. */
	const long double grid_col = fmodl(gt[0] * sy - gt[3] * kx, det) / det;
	const long double grid_row = fmodl(gt[3] * sx - gt[0] * ky, det) / det;
	const long double origin_x = grid_col * sx + grid_row * kx;
	const long double origin_y = grid_col * ky + grid_row * sy;
	const long double x[2] = {extent->MinX - origin_x, extent->MaxX - origin_x};
	const long double y[2] = {extent->MinY - origin_y, extent->MaxY - origin_y};
	const long double inv_x[2] = {sy, -ky}, inv_y[2] = {-kx, sx};
	long double lower[2];

	for (uint32_t axis = 0; axis < 2; axis++)
	{
		long double min = INFINITY, max = -INFINITY;
		for (uint32_t i = 0; i < 4; i++)
		{
			const long double a = x[i % 2] * inv_x[axis], b = y[i / 2] * inv_y[axis];
			long double cell = (a + b) / det;
			const long double nearest = roundl(cell);
			const long double error =
			    DBL_EPSILON * fabsl(cell) + 4 * LDBL_EPSILON * (fabsl(a) + fabsl(b)) / fabsl(det);
			if (fabsl(cell - nearest) <= error)
				cell = nearest;
			min = fminl(min, cell);
			max = fmaxl(max, cell);
		}

		lower[axis] = aligned ? floorl(min) : min;
		if (!dim[axis])
		{
			const long double span = max - min;
			/* Keep the historical unaligned padding where it fits. */
			const long double size =
			    aligned ? ceill(max) - lower[axis] : (span == UINT16_MAX ? span : floorl(span) + 1);
			if (!(size >= 1 && size <= UINT16_MAX))
				return "Aligned raster dimensions exceed the supported range";
			dim[axis] = size;
		}
	}

	extent->UpperLeftX = origin_x + lower[0] * sx + lower[1] * kx;
	extent->UpperLeftY = origin_y + lower[0] * ky + lower[1] * sy;
	return NULL;
}

static void
_rti_warp_destroy_unattached_transformer(_rti_warp_arg arg)
{
	if (arg->transform.func == GDALApproxTransform)
	{
		if (arg->transform.arg.approx)
		{
			GDALDestroyApproxTransformer(arg->transform.arg.approx);
			arg->transform.arg.approx = NULL;
		}
	}
	else if (arg->transform.arg.imgproj)
	{
		GDALDestroyGenImgProjTransformer(arg->transform.arg.imgproj);
		arg->transform.arg.imgproj = NULL;
	}
	arg->transform.arg.transform = NULL;
}

static void
_rti_warp_mixed_cleanup(uint32_t *nodata_bands,
			uint32_t *data_bands,
			int *group_index,
			bool *group_has_nodata,
			rt_raster a,
			rt_raster b,
			rt_raster c)
{
	if (a)
		rt_raster_destroy_with_bands(a);
	if (b)
		rt_raster_destroy_with_bands(b);
	if (c)
		rt_raster_destroy_with_bands(c);
	if (nodata_bands)
		rtdealloc(nodata_bands);
	if (data_bands)
		rtdealloc(data_bands);
	if (group_index)
		rtdealloc(group_index);
	if (group_has_nodata)
		rtdealloc(group_has_nodata);
}

static void
_rti_warp_arg_destroy(_rti_warp_arg arg)
{
	int i = 0;

	if (arg->dst.ds)
		GDALClose(arg->dst.ds);
	if (arg->dst.srs)
		CPLFree(arg->dst.srs);

	if (arg->dst.drv && arg->dst.destroy_drv)
		GDALDestroyDriver(arg->dst.drv);

	if (arg->src.ds)
		GDALClose(arg->src.ds);
	if (arg->src.srs)
		CPLFree(arg->src.srs);

	if (arg->src.drv && arg->src.destroy_drv)
	{
		GDALDeregisterDriver(arg->src.drv);
		GDALDestroyDriver(arg->src.drv);
	}

	if (arg->transform.func == GDALApproxTransform)
	{
		if (arg->transform.arg.imgproj)
			GDALDestroyGenImgProjTransformer(arg->transform.arg.imgproj);
	}

	if (arg->wopts)
		GDALDestroyWarpOptions(arg->wopts);

	if (arg->transform.option.len > 0 && arg->transform.option.item)
	{
		for (i = 0; i < arg->transform.option.len; i++)
		{
			if (arg->transform.option.item[i])
				rtdealloc(arg->transform.option.item[i]);
		}
		rtdealloc(arg->transform.option.item);
	}

	rtdealloc(arg);
}

/* Map PostGIS pixel types without a native GDAL equivalent on older GDAL to a lossless wider type. */
static GDALDataType
_rti_warp_gdal_datatype(rt_pixtype pt)
{
#if POSTGIS_GDAL_VERSION < 31100
	if (pt == PT_16BF)
		return GDT_Float32;
#endif
	return rt_util_pixtype_to_gdal_datatype(pt);
}

static bool
_rti_warp_rasterio_alg(GDALResampleAlg resample_alg, rt_pixtype pt, GDALRIOResampleAlg *rio_alg)
{
	GDALDataType gdal_pt = _rti_warp_gdal_datatype(pt);
	if (gdal_pt == GDT_Unknown || rt_util_gdal_datatype_to_pixtype(gdal_pt) == PT_END)
		return false;

	if (resample_alg == GRA_NearestNeighbour)
	{
		*rio_alg = GRIORA_NearestNeighbour;
		return true;
	}
	/*
	 * Non-nearest GDALRasterIOEx resampling differs from GDALWarp on kernel
	 * scaling, boundary padding, integer rounding, and nodata weighting. Only
	 * 64-bit float Average and RMS match GDALWarp across all sizes and nodata
	 * patterns when contained within the source grid, and only on GDAL >= 3.8
	 * where GDALGetOvrWorkDataType() preserves GDT_Float64 instead of
	 * truncating through GDT_Float32.
	 */
#if POSTGIS_GDAL_VERSION >= 30800
	if (pt == PT_64BF && resample_alg == GRA_Average)
	{
		*rio_alg = GRIORA_Average;
		return true;
	}
	if (pt == PT_64BF && resample_alg == GRA_RMS)
	{
		*rio_alg = GRIORA_RMS;
		return true;
	}
#endif
	return false;
}

static bool
_rti_warp_can_rasterio_nearest(rt_raster raster,
			       const char *src_srs,
			       const char *dst_srs,
			       const double *skew_x,
			       const double *skew_y,
			       GDALResampleAlg resample_alg,
			       rt_raster exact_grid)
{
	double gt[6];
	uint16_t numBands;

	if (resample_alg != GRA_NearestNeighbour)
		return false;
	if (src_srs && dst_srs && strcmp(src_srs, dst_srs) != 0)
		return false;
	if (_rti_warp_nonzero(skew_x) || _rti_warp_nonzero(skew_y))
		return false;

	rt_raster_get_geotransform_matrix(raster, gt);
	if (gt[2] != 0.0 || gt[4] != 0.0 || gt[1] == 0.0 || gt[5] == 0.0)
		return false;

	if (exact_grid)
	{
		rt_raster_get_geotransform_matrix(exact_grid, gt);
		if (gt[2] != 0.0 || gt[4] != 0.0 || gt[1] == 0.0 || gt[5] == 0.0)
			return false;
	}

	numBands = rt_raster_get_num_bands(raster);
	for (uint16_t i = 0; i < numBands; i++)
	{
		GDALRIOResampleAlg rio_alg;
		rt_band band = rt_raster_get_band(raster, i);
		if (!band || !_rti_warp_rasterio_alg(resample_alg, rt_band_get_pixtype(band), &rio_alg))
			return false;
	}
	return true;
}

static double
_rti_warp_snap_edge(double value, double bound, double tol)
{
	if (fabs(value) <= tol)
		return 0.0;
	if (fabs(value - bound) <= tol)
		return bound;
	return value;
}

static void
_rti_warp_copy_nearest_pixel(uint8_t *dst_data,
			     rt_pixtype out_pt,
			     const uint8_t *src_data,
			     rt_pixtype src_pt,
			     size_t dst_idx,
			     size_t src_idx,
			     size_t pixbytes)
{
	if (src_pt == PT_8BSI && out_pt == PT_16BSI)
		((int16_t *)dst_data)[dst_idx] = (int16_t)((const int8_t *)src_data)[src_idx];
	else if (src_pt == PT_16BF && out_pt == PT_32BF)
	{
		uint16_t raw;
		float fval;
		memcpy(&raw, src_data + src_idx * sizeof(raw), sizeof(raw));
		fval = rt_util_float16_to_float(raw);
		memcpy(dst_data + dst_idx * sizeof(fval), &fval, sizeof(fval));
	}
	else
		memcpy(dst_data + dst_idx * pixbytes, src_data + src_idx * pixbytes, pixbytes);
}

static void
_rti_warp_axis_window(double off,
		      double step,
		      int dst_dim,
		      int src_dim,
		      bool allow_oob,
		      int *dst_begin,
		      int *dst_end,
		      bool *inside)
{
	double tol = 16.0 * DBL_EPSILON * (double)src_dim;
	double u0 = _rti_warp_snap_edge(off, (double)src_dim, tol);
	double u1 = _rti_warp_snap_edge(off + (double)dst_dim * step, (double)src_dim, tol);
	double lo = step > 0.0 ? u0 : u1;
	double hi = step > 0.0 ? u1 : u0;

	if (lo >= 0.0 && hi <= (double)src_dim)
	{
		*dst_begin = 0;
		*dst_end = dst_dim;
		*inside = true;
		return;
	}

	*inside = false;
	if (!allow_oob)
	{
		*dst_begin = 0;
		*dst_end = 0;
		return;
	}

	int b = 0;
	int e = dst_dim;
	if (step > 0.0)
	{
		if (u0 < 0.0)
			b = (int)ceil(-off / step);
		if (u1 > (double)src_dim)
			e = (int)floor(((double)src_dim - off) / step);
		while (b < e && _rti_warp_snap_edge(off + (double)b * step, (double)src_dim, tol) < 0.0)
			b++;
		while (e > b && _rti_warp_snap_edge(off + (double)e * step, (double)src_dim, tol) > (double)src_dim)
			e--;
	}
	else
	{
		if (u0 > (double)src_dim)
			b = (int)ceil(((double)src_dim - off) / step);
		if (u1 < 0.0)
			e = (int)floor(-off / step);
		while (b < e && _rti_warp_snap_edge(off + (double)b * step, (double)src_dim, tol) > (double)src_dim)
			b++;
		while (e > b && _rti_warp_snap_edge(off + (double)e * step, (double)src_dim, tol) < 0.0)
			e--;
	}
	if (b < 0)
		b = 0;
	if (e > dst_dim)
		e = dst_dim;
	*dst_begin = b;
	*dst_end = e > b ? e : b;
}

static bool
_rti_warp_try_rasterio(rt_raster raster,
		       GDALDatasetH src_ds,
		       const double src_gt[6],
		       const double dst_gt[6],
		       const int dim[2],
		       GDALResampleAlg resample_alg,
		       rt_raster *out_rast,
		       bool *failed,
		       char *err_msg,
		       size_t err_msg_sz)
{
	*out_rast = NULL;
	*failed = false;
	if (err_msg && err_msg_sz > 0)
		err_msg[0] = '\0';

	if (dim[0] <= 0 || dim[1] <= 0 || dim[0] > UINT16_MAX || dim[1] > UINT16_MAX)
		return false;
	if (src_gt[2] != 0.0 || src_gt[4] != 0.0 || dst_gt[2] != 0.0 || dst_gt[4] != 0.0)
		return false;
	if (src_gt[1] == 0.0 || src_gt[5] == 0.0 || dst_gt[1] == 0.0 || dst_gt[5] == 0.0)
		return false;

	int src_w = rt_raster_get_width(raster);
	int src_h = rt_raster_get_height(raster);
	if (src_w <= 0 || src_h <= 0)
		return false;

	uint16_t numBands = rt_raster_get_num_bands(raster);
	for (uint16_t i = 0; i < numBands; i++)
	{
		GDALRIOResampleAlg rio_alg;
		rt_band band = rt_raster_get_band(raster, i);
		if (!band || !_rti_warp_rasterio_alg(resample_alg, rt_band_get_pixtype(band), &rio_alg))
			return false;
	}

	double step_x = dst_gt[1] / src_gt[1];
	double step_y = dst_gt[5] / src_gt[5];
	double off_x = (dst_gt[0] - src_gt[0]) / src_gt[1];
	double off_y = (dst_gt[3] - src_gt[3]) / src_gt[5];
	if (!isfinite(step_x) || !isfinite(step_y) || !isfinite(off_x) || !isfinite(off_y))
		return false;

	bool allow_oob = (resample_alg == GRA_NearestNeighbour);
	int dx0 = 0, dx1 = 0, dy0 = 0, dy1 = 0;
	bool full_x = false, full_y = false;
	_rti_warp_axis_window(off_x, step_x, dim[0], src_w, allow_oob, &dx0, &dx1, &full_x);
	_rti_warp_axis_window(off_y, step_y, dim[1], src_h, allow_oob, &dy0, &dy1, &full_y);
	if (!allow_oob && (!full_x || !full_y))
		return false;

	bool has_interior = (dx0 < dx1 && dy0 < dy1);
	bool full_cover = (dx0 == 0 && dx1 == dim[0] && dy0 == 0 && dy1 == dim[1]);

	double dfXOff = 0.0, dfYOff = 0.0, dfXSize = 0.0, dfYSize = 0.0;
	int nxoff = 0, nyoff = 0, nxsize = 0, nysize = 0;
	bool use_fp_win = false;
	if (has_interior)
	{
		double tol_x = 16.0 * DBL_EPSILON * (double)src_w;
		double tol_y = 16.0 * DBL_EPSILON * (double)src_h;
		double ux0 = _rti_warp_snap_edge(off_x + (double)dx0 * step_x, (double)src_w, tol_x);
		double ux1 = _rti_warp_snap_edge(off_x + (double)dx1 * step_x, (double)src_w, tol_x);
		double uy0 = _rti_warp_snap_edge(off_y + (double)dy0 * step_y, (double)src_h, tol_y);
		double uy1 = _rti_warp_snap_edge(off_y + (double)dy1 * step_y, (double)src_h, tol_y);
		dfXOff = step_x > 0.0 ? ux0 : ux1;
		dfXSize = step_x > 0.0 ? (ux1 - ux0) : (ux0 - ux1);
		dfYOff = step_y > 0.0 ? uy0 : uy1;
		dfYSize = step_y > 0.0 ? (uy1 - uy0) : (uy0 - uy1);
		if (dfXOff < 0.0)
		{
			dfXSize += dfXOff;
			dfXOff = 0.0;
		}
		if (dfYOff < 0.0)
		{
			dfYSize += dfYOff;
			dfYOff = 0.0;
		}
		if (dfXOff + dfXSize > (double)src_w)
		{
			dfXSize = (double)src_w - dfXOff;
			while (dfXOff + dfXSize > (double)src_w && dfXSize > 0.0)
				dfXSize = nextafter(dfXSize, 0.0);
		}
		if (dfYOff + dfYSize > (double)src_h)
		{
			dfYSize = (double)src_h - dfYOff;
			while (dfYOff + dfYSize > (double)src_h && dfYSize > 0.0)
				dfYSize = nextafter(dfYSize, 0.0);
		}

		if (dfXSize <= 0.0 || dfYSize <= 0.0)
		{
			has_interior = false;
			full_cover = false;
		}
		else
		{
			nxoff = (int)floor(dfXOff);
			nyoff = (int)floor(dfYOff);
			nxsize = (int)ceil(dfXOff + dfXSize) - nxoff;
			nysize = (int)ceil(dfYOff + dfYSize) - nyoff;
			if (nxoff < 0 || nyoff < 0 || nxoff + nxsize > src_w || nyoff + nysize > src_h || nxsize <= 0 ||
			    nysize <= 0)
				return false;
			use_fp_win = (dfXOff != (double)nxoff || dfYOff != (double)nyoff || dfXSize != (double)nxsize ||
				      dfYSize != (double)nysize);
		}
	}

	rt_raster dst = rt_raster_new(dim[0], dim[1]);
	if (!dst)
	{
		if (err_msg && err_msg_sz > 0)
			snprintf(err_msg, err_msg_sz, "Out of memory allocating raster");
		*failed = true;
		return false;
	}
	double gt_copy[6];
	memcpy(gt_copy, dst_gt, sizeof(gt_copy));
	rt_raster_set_geotransform_matrix(dst, gt_copy);

	for (uint16_t i = 0; i < numBands; i++)
	{
		LW_ON_INTERRUPT(rt_raster_destroy_with_bands(dst); *failed = true; return false;);

		rt_band src_band = rt_raster_get_band(raster, i);
		rt_pixtype pt = rt_band_get_pixtype(src_band);
		GDALRIOResampleAlg rio_alg = GRIORA_NearestNeighbour;
		_rti_warp_rasterio_alg(resample_alg, pt, &rio_alg);

		GDALDataType gdal_pt = _rti_warp_gdal_datatype(pt);
		rt_pixtype out_pt = rt_util_gdal_datatype_to_pixtype(gdal_pt);
		int pixbytes;
		size_t band_bytes = 0;

		if (out_pt == PT_END)
		{
			rt_raster_destroy_with_bands(dst);
			*failed = true;
			return false;
		}
		pixbytes = rt_pixtype_size_for(__func__, out_pt);
		if (pixbytes < 1)
		{
			rt_raster_destroy_with_bands(dst);
			*failed = true;
			return false;
		}
		if (!rt_util_size_mul((size_t)dim[0], (size_t)dim[1], &band_bytes) ||
		    !rt_util_size_mul(band_bytes, (size_t)pixbytes, &band_bytes) || band_bytes > RT_MAX_ALLOC_SIZE)
		{
			if (err_msg && err_msg_sz > 0)
				snprintf(err_msg, err_msg_sz, "Raster dimensions are too large for band data");
			rt_raster_destroy_with_bands(dst);
			*failed = true;
			return false;
		}

		bool hasnodata = rt_band_get_hasnodata_flag(src_band) != FALSE;
		double nodata = 0.0;
		int idx;
		if (hasnodata)
		{
			rt_band_get_nodata(src_band, &nodata);
			idx = rt_raster_generate_nodata_band(dst, out_pt, nodata, i);
		}
		else
		{
			idx = rt_raster_generate_new_band(dst, out_pt, 0.0, 0, 0.0, i);
		}
		if (idx < 0)
		{
			if (err_msg && err_msg_sz > 0)
				snprintf(err_msg, err_msg_sz, "Could not allocate output band");
			rt_raster_destroy_with_bands(dst);
			*failed = true;
			return false;
		}
		rt_band dst_band = rt_raster_get_band(dst, idx);
		uint8_t *dst_data = rt_band_get_data(dst_band);

		if (has_interior)
		{
			GDALRasterBandH hband = GDALGetRasterBand(src_ds, (int)(i + 1));
			if (!hband)
			{
				if (err_msg && err_msg_sz > 0)
					snprintf(err_msg, err_msg_sz, "Could not get GDAL source band %u", i);
				rt_raster_destroy_with_bands(dst);
				*failed = true;
				return false;
			}

			int iw = dx1 - dx0;
			int ih = dy1 - dy0;
			size_t psz = (size_t)pixbytes;
			GSpacing pspace = step_x < 0.0 ? -(GSpacing)psz : (GSpacing)psz;
			GSpacing lspace =
			    step_y < 0.0 ? -(GSpacing)((size_t)dim[0] * psz) : (GSpacing)((size_t)dim[0] * psz);
			uint8_t *base = dst_data + ((size_t)dy0 * (size_t)dim[0] + (size_t)dx0) * psz;
			if (step_x < 0.0)
				base += (size_t)(iw - 1) * psz;
			if (step_y < 0.0)
				base += (size_t)(ih - 1) * (size_t)dim[0] * psz;

			GDALRasterIOExtraArg extra;
			INIT_RASTERIO_EXTRA_ARG(extra);
			extra.eResampleAlg = rio_alg;
			extra.pfnProgress = rt_util_gdal_progress_func;
			extra.pProgressData = (void *)"GDALRasterIO";
			if (use_fp_win)
			{
				extra.bFloatingPointWindowValidity = TRUE;
				extra.dfXOff = dfXOff;
				extra.dfYOff = dfYOff;
				extra.dfXSize = dfXSize;
				extra.dfYSize = dfYSize;
			}

			if (GDALRasterIOEx(hband,
					   GF_Read,
					   nxoff,
					   nyoff,
					   nxsize,
					   nysize,
					   base,
					   iw,
					   ih,
					   gdal_pt,
					   pspace,
					   lspace,
					   &extra) != CE_None)
			{
				if (err_msg && err_msg_sz > 0)
					snprintf(err_msg, err_msg_sz, "Could not resample raster");
				rt_raster_destroy_with_bands(dst);
				*failed = true;
				return false;
			}
		}

		if (!full_cover)
		{
			const uint8_t *src_data = NULL;
			for (int dy = 0; dy < dim[1]; dy++)
			{
				LW_ON_INTERRUPT(rt_raster_destroy_with_bands(dst); *failed = true; return false;);
				double cy = off_y + ((double)dy + 0.5) * step_y;
				if (cy < 0.0 || cy >= (double)src_h)
					continue;
				int sy = (int)floor(cy);
				bool in_y = (has_interior && dy >= dy0 && dy < dy1);
				for (int dx = 0; dx < dim[0]; dx++)
				{
					if (in_y && dx == dx0)
					{
						dx = dx1 - 1;
						continue;
					}
					double cx = off_x + ((double)dx + 0.5) * step_x;
					if (cx < 0.0 || cx >= (double)src_w)
						continue;
					if (!src_data)
					{
						src_data = rt_band_get_data(src_band);
						if (!src_data)
						{
							if (err_msg && err_msg_sz > 0)
								snprintf(err_msg,
									 err_msg_sz,
									 "Could not load source band data");
							rt_raster_destroy_with_bands(dst);
							*failed = true;
							return false;
						}
					}
					int sx = (int)floor(cx);
					_rti_warp_copy_nearest_pixel(dst_data,
								     out_pt,
								     src_data,
								     pt,
								     (size_t)dy * (size_t)dim[0] + (size_t)dx,
								     (size_t)sy * (size_t)src_w + (size_t)sx,
								     (size_t)pixbytes);
				}
			}
		}

		if (hasnodata)
			rt_band_set_isnodata_flag(dst_band, 0);
	}

	*out_rast = dst;
	return true;
}

/**
 * Return a warped raster using GDAL Warp API.
 * When non-zero skew values are requested, the output extent is computed
 * via rt_raster_compute_skewed_raster().
 */
static rt_raster
_rti_raster_gdal_warp(rt_raster raster,
		      const char *src_srs,
		      const char *dst_srs,
		      double *scale_x,
		      double *scale_y,
		      int *width,
		      int *height,
		      double *ul_xw,
		      double *ul_yw,
		      double *grid_xw,
		      double *grid_yw,
		      double *skew_x,
		      double *skew_y,
		      GDALResampleAlg resample_alg,
		      double max_err,
		      rt_raster exact_grid)
{
	CPLErr cplerr;
	char *dst_options[] = {"SUBCLASS=VRTWarpedDataset", NULL};
	const char *init_dest_nodata_option = "INIT_DEST=NO_DATA";
#if POSTGIS_GDAL_VERSION >= 30302
	const char *unified_src_nodata_option = "UNIFIED_SRC_NODATA=PARTIAL";
#else
	const char *unified_src_nodata_option = "UNIFIED_SRC_NODATA=NO";
#endif
	_rti_warp_arg arg = NULL;

	uint16_t nodata_count = 0;
	uint16_t has_nodata_count = 0;

	GDALRasterBandH band;
	rt_band rtband = NULL;
	rt_pixtype pt = PT_END;
	GDALDataType gdal_pt = GDT_Unknown;
	double nodata = 0.0;

	double _gt[6] = {0};
	double src_gt[6] = {0};
	double dst_extent[4];
	rt_envelope extent;

	int _dim[2] = {0};
	int suggested_dim[2] = {0};
	double _skew[2] = {0};
	double _scale[2] = {0};
	int ul_user = 0;
	int aligned_extent = 0;

	rt_raster rast = NULL;
	rt_raster nodata_src = NULL;
	rt_raster data_src = NULL;
	rt_raster nodata_warp = NULL;
	rt_raster data_warp = NULL;
	rt_raster src = NULL;
	uint32_t *nodata_bands = NULL;
	uint32_t *data_bands = NULL;
	int *group_index = NULL;
	bool *group_has_nodata = NULL;
	int i = 0;
	uint16_t numBands = 0;
	int nodata_pos = 0;
	int data_pos = 0;
	int use_init_dest_nodata = 0;

	int default_geotransform = 0;

	RASTER_DEBUG(3, "rt_raster_gdal_warp: starting");

	assert(raster);

	numBands = rt_raster_get_num_bands(raster);
	for (i = 0; i < numBands; i++)
	{
		rtband = rt_raster_get_band(raster, i);
		if (!rtband)
		{
			rterror("Could not get band %d for checking nodata state", i);
			return NULL;
		}
		if (rt_band_get_hasnodata_flag(rtband) != FALSE)
			has_nodata_count++;
	}

	if (has_nodata_count > 0 && has_nodata_count < numBands &&
	    !_rti_warp_can_rasterio_nearest(raster, src_srs, dst_srs, skew_x, skew_y, resample_alg, exact_grid))
	{
		nodata_bands = rtalloc(sizeof(uint32_t) * has_nodata_count);
		data_bands = rtalloc(sizeof(uint32_t) * (numBands - has_nodata_count));
		group_index = rtalloc(sizeof(int) * numBands);
		group_has_nodata = rtalloc(sizeof(*group_has_nodata) * numBands);
		if (!nodata_bands || !data_bands || !group_index || !group_has_nodata)
		{
			_rti_warp_mixed_cleanup(
			    nodata_bands, data_bands, group_index, group_has_nodata, NULL, NULL, NULL);
			rterror("Could not allocate mixed nodata band mapping");
			return NULL;
		}

		for (i = 0; i < numBands; i++)
		{
			rtband = rt_raster_get_band(raster, i);
			if (rt_band_get_hasnodata_flag(rtband) != FALSE)
			{
				nodata_bands[nodata_pos] = i;
				group_index[i] = nodata_pos++;
				group_has_nodata[i] = true;
			}
			else
			{
				data_bands[data_pos] = i;
				group_index[i] = data_pos++;
				group_has_nodata[i] = false;
			}
		}

		nodata_src = rt_raster_from_band(raster, nodata_bands, has_nodata_count);
		data_src = rt_raster_from_band(raster, data_bands, numBands - has_nodata_count);
		if (!nodata_src || !data_src)
		{
			_rti_warp_mixed_cleanup(
			    nodata_bands, data_bands, group_index, group_has_nodata, nodata_src, data_src, NULL);
			rterror("Could not split mixed nodata raster");
			return NULL;
		}

		nodata_warp = _rti_raster_gdal_warp(nodata_src,
						    src_srs,
						    dst_srs,
						    scale_x,
						    scale_y,
						    width,
						    height,
						    ul_xw,
						    ul_yw,
						    grid_xw,
						    grid_yw,
						    skew_x,
						    skew_y,
						    resample_alg,
						    max_err,
						    exact_grid);
		data_warp = _rti_raster_gdal_warp(data_src,
						  src_srs,
						  dst_srs,
						  scale_x,
						  scale_y,
						  width,
						  height,
						  ul_xw,
						  ul_yw,
						  grid_xw,
						  grid_yw,
						  skew_x,
						  skew_y,
						  resample_alg,
						  max_err,
						  exact_grid);
		rt_raster_destroy_with_bands(nodata_src);
		rt_raster_destroy_with_bands(data_src);
		if (!nodata_warp || !data_warp)
		{
			_rti_warp_mixed_cleanup(
			    nodata_bands, data_bands, group_index, group_has_nodata, nodata_warp, data_warp, NULL);
			rterror("Could not warp mixed nodata raster groups");
			return NULL;
		}

		rast = rt_raster_clone(nodata_warp, 0);
		if (!rast)
		{
			_rti_warp_mixed_cleanup(
			    nodata_bands, data_bands, group_index, group_has_nodata, nodata_warp, data_warp, NULL);
			rterror("Could not create mixed nodata output raster");
			return NULL;
		}

		for (i = 0; i < numBands; i++)
		{
			src = group_has_nodata[i] ? nodata_warp : data_warp;
			if (rt_raster_copy_band(rast, src, group_index[i], i) < 0)
			{
				_rti_warp_mixed_cleanup(nodata_bands,
							data_bands,
							group_index,
							group_has_nodata,
							nodata_warp,
							data_warp,
							rast);
				rterror("Could not merge warped mixed nodata band");
				return NULL;
			}
		}

		_rti_warp_mixed_cleanup(
		    nodata_bands, data_bands, group_index, group_has_nodata, nodata_warp, data_warp, NULL);

		RASTER_DEBUG(3, "rt_raster_gdal_warp: done");
		return rast;
	}

	arg = _rti_warp_arg_init();
	if (!arg)
	{
		rterror("Could not initialize internal variables");
		return NULL;
	}

	if (max_err < 0.)
		max_err = 0.125;

	/* handle srs */
	if (src_srs)
	{
		if (dst_srs && strcmp(src_srs, dst_srs) != 0)
		{
			RASTER_DEBUG(4, "rt_raster_gdal_warp: Warp includes reprojection");
			arg->src.srs = rt_util_gdal_convert_sr(src_srs, 0);
			arg->dst.srs = rt_util_gdal_convert_sr(dst_srs, 0);
			if (!arg->src.srs || !arg->dst.srs)
			{
				_rti_warp_arg_destroy(arg);
				rterror("Could not convert srs values to GDAL accepted format");
				return NULL;
			}
		}
	}
	else if (dst_srs)
	{
		_rti_warp_arg_destroy(arg);
		rterror("SRS required for input raster if SRS provided for warped raster");
		return NULL;
	}

	/* load raster into GDAL MEM dataset */
	arg->src.ds =
	    rt_raster_to_gdal_mem(raster, arg->src.srs, NULL, NULL, 0, &(arg->src.drv), &(arg->src.destroy_drv));
	if (!arg->src.ds)
	{
		_rti_warp_arg_destroy(arg);
		rterror("Could not convert raster to GDAL MEM format");
		return NULL;
	}

	rt_raster_get_geotransform_matrix(raster, src_gt);

	/*
	 * Give GDAL the affine transform explicitly for default rasters, which
	 * dataset-based discovery may treat as ungeoreferenced.
	 */
	if (!exact_grid && !src_srs && !dst_srs && rt_raster_get_srid(raster) == SRID_UNKNOWN)
	{
		default_geotransform = FLT_EQ(src_gt[0], 0.0) && FLT_EQ(src_gt[3], 0.0) && FLT_EQ(src_gt[1], 1.0) &&
				       FLT_EQ(src_gt[5], -1.0) && FLT_EQ(src_gt[2], 0.0) && FLT_EQ(src_gt[4], 0.0);
		if (default_geotransform)
			rtwarn("Raster has default geotransform. Adjusting metadata for use of GDAL Warp API");
	}

	/* set transform options */
	if (arg->src.srs || arg->dst.srs)
	{
		arg->transform.option.len = 2;
		arg->transform.option.item = rtalloc(sizeof(char *) * (arg->transform.option.len + 1));
		if (!arg->transform.option.item)
		{
			_rti_warp_arg_destroy(arg);
			rterror("Could not allocate memory for transform options");
			return NULL;
		}
		memset(arg->transform.option.item, 0, sizeof(char *) * (arg->transform.option.len + 1));

		for (i = 0; i < arg->transform.option.len; i++)
		{
			const char *srs = i ? arg->dst.srs : arg->src.srs;
			const char *lbl = i ? "DST_SRS=" : "SRC_SRS=";
			size_t sz = sizeof(char) * (strlen(lbl) + 1);
			if (srs)
				sz += strlen(srs);
			arg->transform.option.item[i] = (char *)rtalloc(sz);
			if (!arg->transform.option.item[i])
			{
				_rti_warp_arg_destroy(arg);
				rterror("Could not allocate memory for transform options");
				return NULL;
			}
			sprintf(arg->transform.option.item[i], "%s%s", lbl, srs ? srs : "");
		}
	}
	else
		arg->transform.option.len = 0;

	/* An exact target supplies both dimensions and the full affine transform. */
	if (exact_grid)
	{
		_dim[0] = rt_raster_get_width(exact_grid);
		_dim[1] = rt_raster_get_height(exact_grid);
		rt_raster_get_geotransform_matrix(exact_grid, _gt);
	}
	else
	{
		/* transformation object for building dst dataset */
		arg->transform.arg.transform =
		    default_geotransform
			? GDALCreateGenImgProjTransformer3(NULL, src_gt, NULL, NULL)
			: GDALCreateGenImgProjTransformer2(arg->src.ds, NULL, arg->transform.option.item);
		if (!arg->transform.arg.transform)
		{
			_rti_warp_arg_destroy(arg);
			rterror("Could not create GDAL transformation object");
			return NULL;
		}

		/* get approximate output georeferenced bounds and resolution */
		cplerr = GDALSuggestedWarpOutput2(arg->src.ds,
						  GDALGenImgProjTransform,
						  arg->transform.arg.transform,
						  _gt,
						  &(_dim[0]),
						  &(_dim[1]),
						  dst_extent,
						  0);
		if (cplerr != CE_None)
		{
			GDALDestroyGenImgProjTransformer(arg->transform.arg.transform);
			arg->transform.arg.transform = NULL;
			_rti_warp_arg_destroy(arg);
			rterror("Could not get GDAL suggested warp output");
			return NULL;
		}
		suggested_dim[0] = _dim[0];
		suggested_dim[1] = _dim[1];
		GDALDestroyGenImgProjTransformer(arg->transform.arg.transform);
		arg->transform.arg.transform = NULL;

		_dim[0] = 0;
		_dim[1] = 0;

		extent.MinX = dst_extent[0];
		extent.MinY = dst_extent[1];
		extent.MaxX = dst_extent[2];
		extent.MaxY = dst_extent[3];
		extent.UpperLeftX = dst_extent[0];
		extent.UpperLeftY = dst_extent[3];
		/* scale and width/height are mutually exclusive */
		if ((scale_x || scale_y) && (width || height))
		{
			_rti_warp_arg_destroy(arg);
			rterror("Scale X/Y and width/height are mutually exclusive");
			return NULL;
		}

		if (width)
		{
			_dim[0] = abs(*width);
			_scale[0] = fabs((extent.MaxX - extent.MinX) / _dim[0]);
		}
		if (height)
		{
			_dim[1] = abs(*height);
			_scale[1] = fabs((extent.MaxY - extent.MinY) / _dim[1]);
		}

		if (_rti_warp_nonzero(scale_x) && _rti_warp_nonzero(scale_y))
		{
			_scale[0] = fabs(*scale_x);
			_scale[1] = fabs(*scale_y);
			if (!src_srs || !dst_srs || strcmp(src_srs, dst_srs) == 0)
			{
				if (!rt_raster_get_envelope(raster, &extent))
				{
					_rti_warp_arg_destroy(arg);
					rterror("Could not get source raster envelope");
					return NULL;
				}
			}
		}
		else if (!scale_x != !scale_y)
		{
			_rti_warp_arg_destroy(arg);
			rterror("Both X and Y scale values must be provided");
			return NULL;
		}

		/* scale not defined: use suggested */
		if ((_scale[0] == 0.0 || isnan(_scale[0])) && (_scale[1] == 0.0 || isnan(_scale[1])))
		{
			_scale[0] = fabs(_gt[1]);
			_scale[1] = fabs(_gt[5]);
			if (src_srs && dst_srs && strcmp(src_srs, dst_srs) != 0 && !skew_x && !skew_y)
			{
				_dim[0] = suggested_dim[0];
				_dim[1] = suggested_dim[1];
			}
		}

		RASTER_DEBUGF(4, "rt_raster_gdal_warp: Using scale: %f x %f", _scale[0], -1 * _scale[1]);

		/* Preserve the axis convention used by each warp path. */
		const bool flip[2] = {scale_x && *scale_x < 0.0, scale_y && *scale_y > 0.0};
		const double *requested_skew[2] = {skew_x, skew_y};
		for (uint32_t axis = 0; axis < 2; axis++)
		{
			if (requested_skew[axis])
				_skew[axis] = flip[default_geotransform ? 1 - axis : axis] ? -*requested_skew[axis]
											   : *requested_skew[axis];
		}

		RASTER_DEBUGF(4, "rt_raster_gdal_warp: Using skew: %f x %f", _skew[0], _skew[1]);

		aligned_extent = default_geotransform && grid_xw && grid_yw && !ul_xw && !ul_yw && !width && !height;
		const bool skewed = _rti_warp_nonzero(&_skew[0]) || _rti_warp_nonzero(&_skew[1]);
		if (default_geotransform && (aligned_extent || skewed))
		{
			double grid_gt[6] = {aligned_extent ? *grid_xw : 0,
					     _scale[0],
					     _skew[0],
					     aligned_extent ? *grid_yw : 0,
					     _skew[1],
					     -_scale[1]};
			if (!rt_raster_get_envelope(raster, &extent))
			{
				_rti_warp_arg_destroy(arg);
				return NULL;
			}
			const bool fit_scale = _dim[0] && _dim[1] && !grid_xw && !grid_yw && !ul_xw && !ul_yw;
			const char *error = _rti_warp_fit_extent(&extent, grid_gt, aligned_extent, fit_scale, _dim);
			if (error)
			{
				_rti_warp_arg_destroy(arg);
				rterror("%s", error);
				return NULL;
			}
			_scale[0] = grid_gt[1];
			_scale[1] = -grid_gt[5];
		}
		else if (skewed)
		{
			double ulx = 0.0, uly = 0.0;
			int sw = 0, sh = 0, skew_rc;

			skew_rc = rt_raster_compute_skewed_grid(extent, _skew, _scale, &ulx, &uly, &sw, &sh);
			if (skew_rc <= 0)
			{
				_rti_warp_arg_destroy(arg);
				if (skew_rc == 0)
					rterror("Could not compute skewed extent");
				return NULL;
			}

			if (!_dim[0])
				_dim[0] = sw;
			if (!_dim[1])
				_dim[1] = sh;

			extent.UpperLeftX = ulx;
			extent.UpperLeftY = uly;
		}

		/* dimensions not defined, compute from extent */
		if (!_dim[0])
			_dim[0] = _rti_warp_ceil_dimension(extent.MaxX - extent.MinX, _scale[0]);
		if (!_dim[1])
			_dim[1] = _rti_warp_ceil_dimension(extent.MaxY - extent.MinY, _scale[1]);

		if (_dim[0] < 0 || _dim[1] < 0 || _dim[0] > 65535 || _dim[1] > 65535)
		{
			_rti_warp_arg_destroy(arg);
			rterror_func("rt_raster_new",
				     "Dimensions requested exceed the maximum (65535 x 65535) permitted for a raster");
			return NULL;
		}

		/* temporary raster */
		rast = rt_raster_new(_dim[0], _dim[1]);
		if (!rast)
		{
			_rti_warp_arg_destroy(arg);
			rterror("Out of memory allocating temporary raster");
			return NULL;
		}

		rt_raster_set_offsets(rast, extent.UpperLeftX, extent.UpperLeftY);
		rt_raster_set_scale(rast, _scale[0], -_scale[1]);
		rt_raster_set_skews(rast, _skew[0], _skew[1]);

		rt_raster_get_geotransform_matrix(rast, _gt);
		RASTER_DEBUGF(3,
			      "rt_raster_gdal_warp: Temp raster geotransform: %f,%f,%f,%f,%f,%f",
			      _gt[0],
			      _gt[1],
			      _gt[2],
			      _gt[3],
			      _gt[4],
			      _gt[5]);

		/* user-defined upper-left corner */
		if (ul_xw && ul_yw)
		{
			ul_user = 1;
			rt_raster_set_offsets(rast, *ul_xw, *ul_yw);
			extent.UpperLeftX = *ul_xw;
			extent.UpperLeftY = *ul_yw;
		}
		else if (!ul_xw != !ul_yw)
		{
			rt_raster_destroy(rast);
			_rti_warp_arg_destroy(arg);
			rterror("Both X and Y upper-left corner values must be provided");
			return NULL;
		}

		/* alignment only considered if upper-left corner not provided */
		if (!aligned_extent && !ul_user && (grid_xw || grid_yw))
		{
			if (!grid_xw != !grid_yw)
			{
				rt_raster_destroy(rast);
				_rti_warp_arg_destroy(arg);
				rterror("Both X and Y alignment values must be provided");
				return NULL;
			}

			RASTER_DEBUGF(4, "Aligning extent to user-specified grid: %f, %f", *grid_xw, *grid_yw);

			do
			{
				double _r[2] = {0};
				double _w[2] = {0};
				if (FLT_EQ(*grid_xw, extent.UpperLeftX) && FLT_EQ(*grid_yw, extent.UpperLeftY))
				{
					RASTER_DEBUG(3, "Skipping raster alignment as it is already aligned to grid");
					break;
				}

				extent.UpperLeftX = rast->ipX;
				extent.UpperLeftY = rast->ipY;
				rt_raster_set_offsets(rast, *grid_xw, *grid_yw);

				/* process upper-left corner */
				if (!rt_raster_geopoint_to_cell(
					rast, extent.UpperLeftX, extent.UpperLeftY, &(_r[0]), &(_r[1]), NULL))
				{
					rt_raster_destroy(rast);
					_rti_warp_arg_destroy(arg);
					rterror("Could not compute raster pixel for spatial coordinates");
					return NULL;
				}

				if (!rt_raster_cell_to_geopoint(rast, _r[0], _r[1], &(_w[0]), &(_w[1]), NULL))
				{
					rt_raster_destroy(rast);
					_rti_warp_arg_destroy(arg);
					rterror("Could not compute spatial coordinates for raster pixel");
					return NULL;
				}

				const int *requested_dim[2] = {width, height};
				uint16_t *dim[2] = {&rast->width, &rast->height};
				double *scale[2] = {&rast->scaleX, &rast->scaleY};
				const double origin[2] = {extent.UpperLeftX, extent.UpperLeftY};
				for (uint32_t axis = 0; axis < 2; axis++)
				{
					if (!FLT_NEQ(_w[axis], origin[axis]))
						continue;
					if (!requested_dim[axis])
					{
						if (*dim[axis] == UINT16_MAX)
						{
							rt_raster_destroy(rast);
							_rti_warp_arg_destroy(arg);
							rterror("Aligned raster dimensions exceed the supported range");
							return NULL;
						}
						(*dim[axis])++;
					}
					else
					{
						/* A fixed dimension implies that the scale is adjustable. */
						double corner[2];
						GDALApplyGeoTransform(_gt,
								      axis == 0 ? *dim[axis] : 0,
								      axis == 1 ? *dim[axis] : 0,
								      &corner[0],
								      &corner[1]);
						const double adjusted = fabs((corner[axis] - _w[axis]) / *dim[axis]);
						*scale[axis] = axis == 0 ? adjusted : -adjusted;
					}
				}

				rt_raster_set_offsets(rast, _w[0], _w[1]);
				RASTER_DEBUGF(4, "aligned offsets: %f x %f", _w[0], _w[1]);
			} while (0);
		}

		/* get key attributes */
		_dim[0] = rast->width;
		_dim[1] = rast->height;
		rt_raster_get_geotransform_matrix(rast, _gt);

		const double *requested_scale[2] = {scale_x, scale_y};
		for (uint32_t axis = 0; axis < 2; axis++)
		{
			if (!flip[axis])
				continue;

			if (default_geotransform)
			{
				/* Reverse the full pixel or line vector. */
				for (uint32_t offset = 0; offset < 6; offset += 3)
				{
					double *step = &_gt[offset + axis + 1];
					if (!ul_user)
						_gt[offset] += _dim[axis] * *step;
					*step = -*step;
				}
			}
			else
			{
				/* Preserve the historical signed-scale placement for georeferenced inputs. */
				double corner[2];
				GDALApplyGeoTransform(_gt,
						      axis == 0 ? _dim[axis] : 0,
						      axis == 1 ? _dim[axis] : 0,
						      &corner[0],
						      &corner[1]);
				const uint32_t offset = 3 * axis;
				_gt[offset] = corner[axis];
				_gt[offset + axis + 1] = *requested_scale[axis];
				if (_rti_warp_nonzero(requested_skew[axis]))
					_gt[offset + 2 - axis] = *requested_skew[axis];
			}
		}
		rt_raster_destroy(rast);
		rast = NULL;
	}

	RASTER_DEBUGF(3,
		      "rt_raster_gdal_warp: Final geotransform: %f,%f,%f,%f,%f,%f",
		      _gt[0],
		      _gt[1],
		      _gt[2],
		      _gt[3],
		      _gt[4],
		      _gt[5]);
	RASTER_DEBUGF(3, "rt_raster_gdal_warp: Raster dimensions: %d x %d", _dim[0], _dim[1]);

	if (_dim[0] == 0 || _dim[1] == 0)
	{
		_rti_warp_arg_destroy(arg);
		rterror("The width (%d) or height (%d) of the warped raster is zero", _dim[0], _dim[1]);
		return NULL;
	}

	if (_dim[0] < 0 || _dim[1] < 0 || _dim[0] > 65535 || _dim[1] > 65535)
	{
		_rti_warp_arg_destroy(arg);
		rterror_func("rt_raster_new",
			     "Dimensions requested exceed the maximum (65535 x 65535) permitted for a raster");
		return NULL;
	}

	/* Guard total band byte size before both RasterIO and WarpedVRT paths so
	 * rt_raster_generate_new_band cannot longjmp while GDAL datasets are open. */
	for (i = 0; i < numBands; i++)
	{
		rt_pixtype pt, out_pt;
		GDALDataType gdal_pt;
		int pixbytes;
		size_t band_bytes = 0;

		rtband = rt_raster_get_band(raster, i);
		if (!rtband)
		{
			_rti_warp_arg_destroy(arg);
			rterror_func("rt_raster_gdal_warp", "Could not get band %d for checking dimensions", i);
			return NULL;
		}
		pt = rt_band_get_pixtype(rtband);
		gdal_pt = _rti_warp_gdal_datatype(pt);
		out_pt = rt_util_gdal_datatype_to_pixtype(gdal_pt);
		if (out_pt == PT_END)
		{
			_rti_warp_arg_destroy(arg);
			rterror_func("rt_raster_gdal_warp", "Unknown pixel type for GDAL band");
			return NULL;
		}
		pixbytes = rt_pixtype_size_for("rt_raster_gdal_warp", out_pt);
		if (pixbytes < 1 || !rt_util_size_mul((size_t)_dim[0], (size_t)_dim[1], &band_bytes) ||
		    !rt_util_size_mul(band_bytes, (size_t)pixbytes, &band_bytes) || band_bytes > RT_MAX_ALLOC_SIZE)
		{
			_rti_warp_arg_destroy(arg);
			rterror_func("rt_raster_gdal_warp", "Raster dimensions are too large for band data");
			return NULL;
		}
	}

	if (!arg->src.srs && !arg->dst.srs)
	{
		bool rio_failed = false;
		char rio_err[128] = "";
		if (_rti_warp_try_rasterio(raster,
					   arg->src.ds,
					   src_gt,
					   _gt,
					   _dim,
					   resample_alg,
					   &rast,
					   &rio_failed,
					   rio_err,
					   sizeof(rio_err)))
		{
			_rti_warp_arg_destroy(arg);
			RASTER_DEBUG(3, "rt_raster_gdal_warp: done via GDALRasterIOEx");
			return rast;
		}
		if (rio_failed)
		{
			_rti_warp_arg_destroy(arg);
			if (rio_err[0] != '\0')
				rterror_func("rt_raster_gdal_warp", "%s", rio_err);
			return NULL;
		}
	}

	/* load VRT driver */
	if (!rt_util_gdal_driver_registered("VRT"))
	{
		GDALRegister_VRT();
		arg->dst.destroy_drv = 1;
	}
	arg->dst.drv = GDALGetDriverByName("VRT");
	if (!arg->dst.drv)
	{
		_rti_warp_arg_destroy(arg);
		rterror("Could not load the output GDAL VRT driver");
		return NULL;
	}
	/* create dst dataset */
	arg->dst.ds = GDALCreate(arg->dst.drv, "", _dim[0], _dim[1], 0, GDT_Byte, dst_options);
	/* VRTWarpedDataset GDALCreate re-registers VRT if absent; deregister right
	 * afterward so subsequent rterror() longjmp paths cannot leave it enabled. */
	if (arg->dst.destroy_drv)
		GDALDeregisterDriver(arg->dst.drv);
	if (!arg->dst.ds)
	{
		_rti_warp_arg_destroy(arg);
		rterror("Could not create GDAL VRT dataset");
		return NULL;
	}

	/* set dst srs */
	if (arg->dst.srs)
	{
		cplerr = GDALSetProjection(arg->dst.ds, arg->dst.srs);
		if (cplerr != CE_None)
		{
			_rti_warp_arg_destroy(arg);
			rterror("Could not set projection");
			return NULL;
		}
	}

	/* set dst geotransform */
	cplerr = GDALSetGeoTransform(arg->dst.ds, _gt);
	if (cplerr != CE_None)
	{
		_rti_warp_arg_destroy(arg);
		rterror("Could not set geotransform");
		return NULL;
	}

	/* add bands */
	for (i = 0; i < numBands; i++)
	{
		rtband = rt_raster_get_band(raster, i);
		if (!rtband)
		{
			_rti_warp_arg_destroy(arg);
			rterror("Could not get band %d for adding to VRT dataset", i);
			return NULL;
		}

		pt = rt_band_get_pixtype(rtband);
		gdal_pt = _rti_warp_gdal_datatype(pt);
		if (gdal_pt == GDT_Unknown)
			rtwarn("rt_raster_gdal_warp: Unknown pixel type for band %d", i);

		cplerr = GDALAddBand(arg->dst.ds, gdal_pt, NULL);
		if (cplerr != CE_None)
		{
			_rti_warp_arg_destroy(arg);
			rterror("Could not add band to VRT dataset");
			return NULL;
		}

		band = GDALGetRasterBand(arg->dst.ds, i + 1);
		if (!band)
		{
			_rti_warp_arg_destroy(arg);
			rterror("Could not get GDAL band for additional processing");
			return NULL;
		}

		if (rt_band_get_hasnodata_flag(rtband) != FALSE)
		{
			nodata_count++;
			rt_band_get_nodata(rtband, &nodata);
			if (GDALSetRasterNoDataValue(band, nodata) != CE_None)
				rtwarn("rt_raster_gdal_warp: Could not set nodata value for band %d", i);
		}
	}

	/* create transformation object */
	arg->transform.arg.transform = arg->transform.arg.imgproj =
	    default_geotransform || (exact_grid && !arg->src.srs && !arg->dst.srs)
		? GDALCreateGenImgProjTransformer3(NULL, src_gt, NULL, _gt)
		: GDALCreateGenImgProjTransformer2(arg->src.ds, arg->dst.ds, arg->transform.option.item);
	if (!arg->transform.arg.transform)
	{
		_rti_warp_arg_destroy(arg);
		rterror("Could not create GDAL transformation object");
		return NULL;
	}
	arg->transform.func = GDALGenImgProjTransform;

	if (max_err > 0.0)
	{
		arg->transform.arg.transform = arg->transform.arg.approx =
		    GDALCreateApproxTransformer(GDALGenImgProjTransform, arg->transform.arg.imgproj, max_err);
		if (!arg->transform.arg.transform)
		{
			_rti_warp_destroy_unattached_transformer(arg);
			_rti_warp_arg_destroy(arg);
			rterror("Could not create GDAL approximate transformation object");
			return NULL;
		}
		arg->transform.func = GDALApproxTransform;
	}

	/* warp options */
	arg->wopts = GDALCreateWarpOptions();
	if (!arg->wopts)
	{
		_rti_warp_destroy_unattached_transformer(arg);
		_rti_warp_arg_destroy(arg);
		rterror("Could not create GDAL warp options object");
		return NULL;
	}

	arg->wopts->eResampleAlg = resample_alg;
	arg->wopts->hSrcDS = arg->src.ds;
	arg->wopts->hDstDS = arg->dst.ds;
	arg->wopts->pfnTransformer = arg->transform.func;
	arg->wopts->pTransformerArg = arg->transform.arg.transform;
	/* Route long GDAL warp operations through the registered interrupt hook. */
	arg->wopts->pfnProgress = rt_util_gdal_progress_func;
	arg->wopts->pProgressArg = (void *)"GDALWarp";
	/*
	 * GDAL 3.11 warns, and later treats as an error, when INIT_DEST=NO_DATA
	 * is requested without destination nodata values for every band.
	 */
	use_init_dest_nodata = numBands > 0 && nodata_count == numBands;
	arg->wopts->papszWarpOptions = (char **)CPLMalloc(sizeof(char *) * (use_init_dest_nodata ? 3 : 2));
	i = 0;
	if (use_init_dest_nodata)
	{
		arg->wopts->papszWarpOptions[i] =
		    (char *)CPLMalloc(sizeof(char) * (strlen(init_dest_nodata_option) + 1));
		strcpy(arg->wopts->papszWarpOptions[i++], init_dest_nodata_option);
	}
	arg->wopts->papszWarpOptions[i] = (char *)CPLMalloc(sizeof(char) * (strlen(unified_src_nodata_option) + 1));
	strcpy(arg->wopts->papszWarpOptions[i++], unified_src_nodata_option);
	arg->wopts->papszWarpOptions[i] = NULL;

	/* band mapping */
	arg->wopts->nBandCount = numBands;
	arg->wopts->panSrcBands = (int *)CPLMalloc(sizeof(int) * arg->wopts->nBandCount);
	arg->wopts->panDstBands = (int *)CPLMalloc(sizeof(int) * arg->wopts->nBandCount);
	for (i = 0; i < arg->wopts->nBandCount; i++)
		arg->wopts->panDstBands[i] = arg->wopts->panSrcBands[i] = i + 1;

	/*
	 * When every band declares nodata, pass the explicit vector to GDAL.
	 * Mixed-band rasters keep their intrinsic per-band nodata metadata; a
	 * synthetic value for bands without nodata can collide with valid pixels.
	 */
	if (numBands > 0 && nodata_count == numBands)
	{
		arg->wopts->padfSrcNoDataReal = (double *)CPLMalloc(numBands * sizeof(double));
		arg->wopts->padfDstNoDataReal = (double *)CPLMalloc(numBands * sizeof(double));
		arg->wopts->padfSrcNoDataImag = (double *)CPLMalloc(numBands * sizeof(double));
		arg->wopts->padfDstNoDataImag = (double *)CPLMalloc(numBands * sizeof(double));
		if (!arg->wopts->padfSrcNoDataReal || !arg->wopts->padfDstNoDataReal ||
		    !arg->wopts->padfSrcNoDataImag || !arg->wopts->padfDstNoDataImag)
		{
			_rti_warp_destroy_unattached_transformer(arg);
			_rti_warp_arg_destroy(arg);
			rterror("Out of memory allocating nodata mapping");
			return NULL;
		}
		for (i = 0; i < numBands; i++)
		{
			band = rt_raster_get_band(raster, i);
			if (!band)
			{
				_rti_warp_destroy_unattached_transformer(arg);
				_rti_warp_arg_destroy(arg);
				rterror("Could not process bands for nodata values");
				return NULL;
			}
			rt_band_get_nodata(band, &(arg->wopts->padfSrcNoDataReal[i]));
			arg->wopts->padfDstNoDataReal[i] = arg->wopts->padfSrcNoDataReal[i];
			arg->wopts->padfDstNoDataImag[i] = arg->wopts->padfSrcNoDataImag[i] = 0.0;
		}
	}

	/* warp */
	cplerr = GDALInitializeWarpedVRT(arg->dst.ds, arg->wopts);
	if (cplerr != CE_None)
	{
		_rti_warp_arg_destroy(arg);
		rterror("Could not warp raster");
		return NULL;
	}
	GDALFlushCache(arg->dst.ds);

	/* convert to raster */
	rast = rt_raster_from_gdal_dataset(arg->dst.ds);
	_rti_warp_arg_destroy(arg);

	if (!rast)
	{
		rterror("Could not convert warped dataset to raster");
		return NULL;
	}

	RASTER_DEBUG(3, "rt_raster_gdal_warp: done");
	return rast;
}

rt_raster
rt_raster_gdal_warp(rt_raster raster,
		    const char *src_srs,
		    const char *dst_srs,
		    double *scale_x,
		    double *scale_y,
		    int *width,
		    int *height,
		    double *ul_xw,
		    double *ul_yw,
		    double *grid_xw,
		    double *grid_yw,
		    double *skew_x,
		    double *skew_y,
		    GDALResampleAlg resample_alg,
		    double max_err)
{
	return _rti_raster_gdal_warp(raster,
				     src_srs,
				     dst_srs,
				     scale_x,
				     scale_y,
				     width,
				     height,
				     ul_xw,
				     ul_yw,
				     grid_xw,
				     grid_yw,
				     skew_x,
				     skew_y,
				     resample_alg,
				     max_err,
				     NULL);
}

rt_raster
rt_raster_gdal_warp_to_grid(rt_raster raster,
			    rt_raster grid,
			    const char *src_srs,
			    const char *dst_srs,
			    GDALResampleAlg resample_alg,
			    double max_err)
{
	double gt[6], inverse[6];

	rt_raster_get_geotransform_matrix(grid, gt);
	for (int i = 0; i < 6; i++)
	{
		if (!isfinite(gt[i]))
		{
			rterror("Reference raster geotransform must be finite");
			return NULL;
		}
	}
	if (!GDALInvGeoTransform(gt, inverse))
	{
		rterror("Reference raster geotransform is singular");
		return NULL;
	}

	return _rti_raster_gdal_warp(raster,
				     src_srs,
				     dst_srs,
				     NULL,
				     NULL,
				     NULL,
				     NULL,
				     NULL,
				     NULL,
				     NULL,
				     NULL,
				     NULL,
				     NULL,
				     resample_alg,
				     max_err,
				     grid);
}

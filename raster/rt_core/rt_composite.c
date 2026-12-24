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
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "librtcore.h"
#include "librtcore_internal.h"

#define RT_DT_INF 1e18

static bool
rt_composite_ascii_eq_ci(const char *a, const char *b)
{
	while (*a && *b)
	{
		if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
			return false;
		a++;
		b++;
	}
	return *a == '\0' && *b == '\0';
}

bool
rt_blend_mode_from_string(const char *str, rt_blend_mode *mode)
{
	if (!str || !mode)
		return false;

	if (rt_composite_ascii_eq_ci(str, "over"))
		*mode = RT_BLEND_OVER;
	else if (rt_composite_ascii_eq_ci(str, "multiply"))
		*mode = RT_BLEND_MULTIPLY;
	else if (rt_composite_ascii_eq_ci(str, "screen"))
		*mode = RT_BLEND_SCREEN;
	else if (rt_composite_ascii_eq_ci(str, "overlay"))
		*mode = RT_BLEND_OVERLAY;
	else if (rt_composite_ascii_eq_ci(str, "soft_light"))
		*mode = RT_BLEND_SOFT_LIGHT;
	else if (rt_composite_ascii_eq_ci(str, "add"))
		*mode = RT_BLEND_ADD;
	else
		return false;

	return true;
}

static bool
rt_composite_is_int_pixtype(rt_pixtype pt)
{ return pt != PT_16BF && pt != PT_32BF && pt != PT_64BF; }

static double
rt_composite_pixtype_scale(rt_pixtype pt)
{
	switch (pt)
	{
	case PT_2BUI:
		return 3.0;
	case PT_4BUI:
		return 15.0;
	case PT_8BUI:
		return 255.0;
	case PT_16BUI:
		return 65535.0;
	case PT_32BUI:
		return (double)UINT32_MAX;
	case PT_1BB:
	case PT_8BSI:
	case PT_16BSI:
	case PT_32BSI:
	case PT_16BF:
	case PT_32BF:
	case PT_64BF:
	default:
		return 1.0;
	}
}

typedef struct rt_composite_band_view_t {
	rt_band band;
	const uint8_t *cdata;
	uint8_t *mdata;
	rt_pixtype pixtype;
	double nodataval;
	double scale;
	bool hasnodata;
	bool isnodata;
	bool is_int;
} rt_composite_band_view;

static bool
rt_composite_init_band_view(rt_band band, bool writable, rt_composite_band_view *view)
{
	void *data;

	if (!band)
	{
		rterror("rt_raster_composite: Missing raster band");
		return false;
	}

	if (writable && rt_band_is_offline(band))
	{
		rterror("rt_raster_composite: OFFDB destination bands are not supported");
		return false;
	}

	view->band = band;
	view->pixtype = rt_band_get_pixtype(band);
	view->hasnodata = rt_band_get_hasnodata_flag(band) != 0;
	view->isnodata = rt_band_get_isnodata_flag(band) != 0;
	view->nodataval = 0.0;
	if (view->hasnodata)
		rt_band_get_nodata(band, &view->nodataval);
	view->scale = rt_composite_pixtype_scale(view->pixtype);
	view->is_int = rt_composite_is_int_pixtype(view->pixtype);
	view->cdata = NULL;
	view->mdata = NULL;

	if (view->isnodata && !writable)
		return true;

	data = rt_band_get_data(band);
	if (!data)
	{
		rterror("rt_raster_composite: Could not access band pixel data");
		return false;
	}

	if (writable)
		view->mdata = (uint8_t *)data;
	view->cdata = (const uint8_t *)data;
	return true;
}

static inline double
rt_composite_read_value(const rt_composite_band_view *view, size_t offset, bool *is_nodata)
{
	double val = 0.0;
	const uint8_t *data = view->cdata;

	if (view->isnodata)
	{
		*is_nodata = true;
		return view->nodataval;
	}

	switch (view->pixtype)
	{
	case PT_1BB:
	case PT_2BUI:
	case PT_4BUI:
	case PT_8BUI:
		val = (double)data[offset];
		break;
	case PT_8BSI: {
		int8_t v = (int8_t)data[offset];
		val = (double)v;
		break;
	}
	case PT_16BSI: {
		int16_t v;
		memcpy(&v, data + offset * sizeof(v), sizeof(v));
		val = (double)v;
		break;
	}
	case PT_16BUI: {
		uint16_t v;
		memcpy(&v, data + offset * sizeof(v), sizeof(v));
		val = (double)v;
		break;
	}
	case PT_32BSI: {
		int32_t v;
		memcpy(&v, data + offset * sizeof(v), sizeof(v));
		val = (double)v;
		break;
	}
	case PT_32BUI: {
		uint32_t v;
		memcpy(&v, data + offset * sizeof(v), sizeof(v));
		val = (double)v;
		break;
	}
	case PT_16BF: {
		uint16_t v;
		memcpy(&v, data + offset * sizeof(v), sizeof(v));
		val = rt_util_float16_to_float(v);
		break;
	}
	case PT_32BF: {
		float v;
		memcpy(&v, data + offset * sizeof(v), sizeof(v));
		val = (double)v;
		break;
	}
	case PT_64BF: {
		memcpy(&val, data + offset * sizeof(val), sizeof(val));
		break;
	}
	default:
		val = 0.0;
		break;
	}

	if (view->hasnodata)
	{
		if (view->is_int)
			*is_nodata = (val == view->nodataval);
		else
			*is_nodata = FLT_EQ(val, view->nodataval);
	}
	else
	{
		*is_nodata = false;
	}

	return val;
}

static inline void
rt_composite_write_value(rt_composite_band_view *view, size_t offset, double raw_val)
{
	double val = raw_val;
	uint8_t *data = view->mdata;

	if (view->is_int && isfinite(val))
		val = round(val);

	/*
	 * Avoid turning a valid blended non-NODATA result into the band's NODATA
	 * sentinel solely due to rounding/clamping.
	 */
	if (view->hasnodata && view->pixtype != PT_64BF)
	{
		if (fabs(raw_val - view->nodataval) > 1e-12 && rt_band_clamped_value_is_nodata(view->band, val) != 0)
		{
			double corrected = val;
			bool was_corrected = false;
			if (rt_band_corrected_clamped_value(view->band, raw_val, &corrected, &was_corrected) &&
			    was_corrected)
				val = corrected;
		}
	}

	switch (view->pixtype)
	{
	case PT_1BB:
		data[offset] = rt_util_clamp_to_1BB(val);
		break;
	case PT_2BUI:
		data[offset] = rt_util_clamp_to_2BUI(val);
		break;
	case PT_4BUI:
		data[offset] = rt_util_clamp_to_4BUI(val);
		break;
	case PT_8BSI:
		data[offset] = (uint8_t)rt_util_clamp_to_8BSI(val);
		break;
	case PT_8BUI:
		data[offset] = rt_util_clamp_to_8BUI(val);
		break;
	case PT_16BSI: {
		int16_t v = rt_util_clamp_to_16BSI(val);
		memcpy(data + offset * sizeof(v), &v, sizeof(v));
		break;
	}
	case PT_16BUI: {
		uint16_t v = rt_util_clamp_to_16BUI(val);
		memcpy(data + offset * sizeof(v), &v, sizeof(v));
		break;
	}
	case PT_32BSI: {
		int32_t v = rt_util_clamp_to_32BSI(val);
		memcpy(data + offset * sizeof(v), &v, sizeof(v));
		break;
	}
	case PT_32BUI: {
		uint32_t v = rt_util_clamp_to_32BUI(val);
		memcpy(data + offset * sizeof(v), &v, sizeof(v));
		break;
	}
	case PT_16BF: {
		uint16_t v = rt_util_float_to_float16(rt_util_clamp_to_16F(val));
		memcpy(data + offset * sizeof(v), &v, sizeof(v));
		break;
	}
	case PT_32BF: {
		float v = rt_util_clamp_to_32F(val);
		memcpy(data + offset * sizeof(v), &v, sizeof(v));
		break;
	}
	case PT_64BF:
		memcpy(data + offset * sizeof(val), &val, sizeof(val));
		break;
	default:
		break;
	}
}

static inline double
rt_composite_clamp01(double v)
{ return fmin(1.0, fmax(0.0, v)); }

static inline double
rt_composite_blend_pixel(rt_blend_mode mode, double d, double s, double a, double dst_scale, double src_scale)
{
	double dn;
	double sn;
	double f;

	if (mode == RT_BLEND_OVER)
		return d * (1.0 - a) + s * a;
	if (mode == RT_BLEND_ADD)
		return d + s * a;

	dn = rt_composite_clamp01(d / dst_scale);
	sn = rt_composite_clamp01(s / src_scale);
	switch (mode)
	{
	case RT_BLEND_MULTIPLY:
		f = dn * sn;
		break;
	case RT_BLEND_SCREEN:
		f = dn + sn - dn * sn;
		break;
	case RT_BLEND_OVERLAY:
		f = (dn < 0.5) ? (2.0 * dn * sn) : (1.0 - 2.0 * (1.0 - dn) * (1.0 - sn));
		break;
	case RT_BLEND_SOFT_LIGHT: {
		double d_lum;
		d_lum = (dn <= 0.25) ? (((16.0 * dn - 12.0) * dn + 4.0) * dn) : sqrt(dn);
		f = (sn <= 0.5) ? (dn - (1.0 - 2.0 * sn) * dn * (1.0 - dn)) : (dn + (2.0 * sn - 1.0) * (d_lum - dn));
		break;
	}
	default:
		return d;
	}
	return (dn * (1.0 - a) + f * a) * dst_scale;
}

/*
 * 1D squared Euclidean distance transform (Felzenszwalb & Huttenlocher 2012).
 * Computes d[q] = min_p ((q - p)^2 + f[p]) for 0 <= q < n in O(n) time.
 * Caller supplies scratch buffers v[n] and z[n + 1].
 */
static void
rt_composite_edt_1d(const double *f, double *d, int n, int *v, double *z)
{
	int k = -1;

	for (int q = 0; q < n; q++)
	{
		if (f[q] >= RT_DT_INF)
			continue;

		while (k >= 0)
		{
			double s =
			    ((f[q] + (double)q * q) - (f[v[k]] + (double)v[k] * v[k])) / (2.0 * (double)(q - v[k]));
			if (s <= z[k])
				k--;
			else
			{
				z[k + 1] = s;
				break;
			}
		}

		if (k < 0)
		{
			k = 0;
			v[0] = q;
			z[0] = -RT_DT_INF;
			z[1] = RT_DT_INF;
		}
		else
		{
			k++;
			v[k] = q;
			z[k + 1] = RT_DT_INF;
		}
	}

	if (k < 0)
	{
		for (int q = 0; q < n; q++)
			d[q] = RT_DT_INF;
		return;
	}

	{
		int idx = 0;
		for (int q = 0; q < n; q++)
		{
			double delta;
			while (z[idx + 1] < (double)q)
				idx++;
			delta = (double)q - (double)v[idx];
			d[q] = delta * delta + f[v[idx]];
		}
	}
}

static void
rt_composite_free_edt_scratch(double *grid, double *col_in, double *col_out, double *z, int *v)
{
	if (grid)
		rtdealloc(grid);
	if (col_in)
		rtdealloc(col_in);
	if (col_out)
		rtdealloc(col_out);
	if (z)
		rtdealloc(z);
	if (v)
		rtdealloc(v);
}

/*
 * Build 2D squared Euclidean distance grid of size (w + 2) x (h + 2) where
 * 0-padded border and invalid source pixels have distance 0.
 */
static bool
rt_composite_compute_edt_2d(const uint8_t *valid_mask, uint16_t w, uint16_t h, double **dist2_out)
{
	size_t pw = (size_t)w + 2;
	size_t ph = (size_t)h + 2;
	size_t grid_cells;
	size_t grid_bytes;
	int max_dim = (int)(pw > ph ? pw : ph);
	double *grid = NULL;
	double *col_in = NULL;
	double *col_out = NULL;
	double *z = NULL;
	int *v = NULL;

	*dist2_out = NULL;

	if (!rt_util_size_mul(pw, ph, &grid_cells) || !rt_util_size_mul(grid_cells, sizeof(double), &grid_bytes))
	{
		rterror_func("rt_raster_composite", "Feathering buffer size overflow");
		return false;
	}

	grid = rtalloc(grid_bytes);
	col_in = rtalloc(sizeof(double) * (size_t)max_dim);
	col_out = rtalloc(sizeof(double) * (size_t)max_dim);
	z = rtalloc(sizeof(double) * ((size_t)max_dim + 1));
	v = rtalloc(sizeof(int) * (size_t)max_dim);
	if (!grid || !col_in || !col_out || !z || !v)
	{
		rt_composite_free_edt_scratch(grid, col_in, col_out, z, v);
		rterror_func("rt_raster_composite", "Out of memory allocating feathering distance buffers");
		return false;
	}

	/* Pass 1: transform each padded mask row directly into the grid. */
	for (size_t x = 0; x < pw; x++)
	{
		grid[x] = 0.0;
		grid[(ph - 1) * pw + x] = 0.0;
	}
	col_in[0] = col_in[pw - 1] = 0.0;
	for (uint16_t sy = 0; sy < h; sy++)
	{
		double *row = grid + (size_t)(sy + 1) * pw;
		const uint8_t *mrow = valid_mask + (size_t)sy * w;
		LW_ON_INTERRUPT({
			rt_composite_free_edt_scratch(grid, col_in, col_out, z, v);
			return false;
		});
		for (uint16_t sx = 0; sx < w; sx++)
			col_in[sx + 1] = mrow[sx] ? RT_DT_INF : 0.0;
		rt_composite_edt_1d(col_in, row, (int)pw, v, z);
	}

	/* Pass 2: vertical 1D EDT down each interior column. */
	for (size_t px = 1; px < pw - 1; px++)
	{
		LW_ON_INTERRUPT({
			rt_composite_free_edt_scratch(grid, col_in, col_out, z, v);
			return false;
		});
		for (size_t py = 0; py < ph; py++)
			col_in[py] = grid[py * pw + px];
		rt_composite_edt_1d(col_in, col_out, (int)ph, v, z);
		for (size_t py = 0; py < ph; py++)
			grid[py * pw + px] = col_out[py];
	}

	rt_composite_free_edt_scratch(NULL, col_in, col_out, z, v);
	*dist2_out = grid;
	return true;
}

static void
rt_composite_build_validity_mask(const rt_composite_band_view *src_view,
				 const rt_composite_band_view *alpha_view,
				 uint16_t w,
				 uint16_t h,
				 uint8_t *mask)
{
	size_t n = (size_t)w * h;

	if (src_view->isnodata || (alpha_view && alpha_view->isnodata))
	{
		memset(mask, 0, n);
		return;
	}

	if (!src_view->hasnodata && (!alpha_view || !alpha_view->hasnodata))
	{
		memset(mask, 1, n);
		return;
	}

	for (size_t i = 0; i < n; i++)
	{
		bool s_nd = false;
		(void)rt_composite_read_value(src_view, i, &s_nd);
		if (s_nd)
		{
			mask[i] = 0;
			continue;
		}
		if (alpha_view)
		{
			bool a_nd = false;
			(void)rt_composite_read_value(alpha_view, i, &a_nd);
			if (a_nd)
			{
				mask[i] = 0;
				continue;
			}
		}
		mask[i] = 1;
	}
}

static bool
rt_composite_validate_pair(rt_raster dst, rt_raster src, bool *is_noop, double *fx_out, double *fy_out)
{
	char *reason = NULL;
	uint16_t dst_nb;
	uint16_t src_nb;
	double fx = 0.0;
	double fy = 0.0;

	*is_noop = false;

	if (!dst || !src)
	{
		rterror_func("rt_raster_composite", "Input raster cannot be NULL");
		return false;
	}

	dst_nb = rt_raster_get_num_bands(dst);
	src_nb = rt_raster_get_num_bands(src);
	if (rt_raster_is_empty(dst) || rt_raster_is_empty(src) || dst_nb == 0 || src_nb == 0)
	{
		*is_noop = true;
		return true;
	}

	if (!rt_raster_same_alignment(dst, src, &reason))
	{
		rterror_func("rt_raster_composite",
			     "Rasters do not have the same alignment: %s",
			     reason ? reason : "alignment mismatch");
		return false;
	}

	if (FLT_NEQ(rt_raster_get_x_scale(dst), rt_raster_get_x_scale(src)) ||
	    FLT_NEQ(rt_raster_get_y_scale(dst), rt_raster_get_y_scale(src)))
	{
		rterror_func("rt_raster_composite", "Rasters must have matching scale signs");
		return false;
	}

	if (!(src_nb == dst_nb || (src_nb == 1 && dst_nb > 1) || src_nb == dst_nb + 1))
	{
		rterror_func(
		    "rt_raster_composite", "Incompatible band counts (dst has %u, src has %u)", dst_nb, src_nb);
		return false;
	}

	if (!rt_raster_geopoint_to_rasterpoint(dst, src->ipX, src->ipY, &fx, &fy, NULL) || !isfinite(fx) ||
	    !isfinite(fy))
	{
		rterror_func("rt_raster_composite", "Could not compute relative raster offset");
		return false;
	}

	*fx_out = fx;
	*fy_out = fy;
	return true;
}

static rt_pixtype
rt_composite_promoted_pixtype(rt_pixtype pt)
{
	if (pt <= PT_8BUI)
		return PT_16BSI;
	if (pt <= PT_16BUI)
		return PT_32BSI;
	return PT_64BF;
}

static bool
rt_composite_copy_band_pixels(rt_band dst_band, rt_band src_band, int64_t off_x, int64_t off_y)
{
	uint16_t src_w = rt_band_get_width(src_band);
	uint16_t src_h = rt_band_get_height(src_band);
	uint16_t dst_w = rt_band_get_width(dst_band);
	rt_pixtype src_pt = rt_band_get_pixtype(src_band);
	rt_pixtype dst_pt = rt_band_get_pixtype(dst_band);

	if (rt_band_get_isnodata_flag(src_band))
	{
		rt_band_set_isnodata_flag(dst_band, 1);
		return true;
	}

	if (src_pt == dst_pt)
	{
		const uint8_t *sdata = (const uint8_t *)rt_band_get_data(src_band);
		uint8_t *ddata = (uint8_t *)rt_band_get_data(dst_band);
		int pixbytes = rt_pixtype_size_for(__func__, src_pt);
		size_t row_bytes;

		if (!sdata || !ddata || pixbytes < 1)
			return false;

		row_bytes = (size_t)src_w * (size_t)pixbytes;
		for (uint16_t y = 0; y < src_h; y++)
		{
			size_t doff = ((size_t)(off_y + y) * dst_w + (size_t)off_x) * (size_t)pixbytes;
			size_t soff = (size_t)y * row_bytes;
			memcpy(ddata + doff, sdata + soff, row_bytes);
		}
		rt_band_set_isnodata_flag(dst_band, 0);
		return true;
	}

	for (uint16_t y = 0; y < src_h; y++)
	{
		for (uint16_t x = 0; x < src_w; x++)
		{
			double val = 0.0;
			bool nd = false;
			if (!rt_band_get_pixel(src_band, x, y, &val, &nd))
				return false;
			if (!nd && !rt_band_set_pixel(dst_band, (int)(off_x + x), (int)(off_y + y), val, NULL))
				return false;
		}
	}
	return true;
}

bool
rt_raster_composite_expand(rt_raster dst, rt_raster src, rt_raster *out_rast)
{
	bool is_noop = false;
	double fx = 0.0;
	double fy = 0.0;
	int64_t dx;
	int64_t dy;
	int64_t dst_w;
	int64_t dst_h;
	int64_t src_w;
	int64_t src_h;
	int64_t min_x;
	int64_t min_y;
	int64_t max_x;
	int64_t max_y;
	uint64_t new_w;
	uint64_t new_h;
	double gt[6] = {0.0};
	rt_raster expanded = NULL;
	uint16_t dst_nb;

	if (!out_rast)
	{
		rterror("rt_raster_composite_expand: out_rast cannot be NULL");
		return false;
	}
	*out_rast = dst;

	if (!rt_composite_validate_pair(dst, src, &is_noop, &fx, &fy))
		return false;
	if (is_noop)
		return true;

	if (fabs(fx) > (double)(INT64_MAX / 4) || fabs(fy) > (double)(INT64_MAX / 4))
	{
		rterror("rt_raster_composite: Composite extent exceeds maximum raster dimensions (65535 x 65535)");
		return false;
	}

	dx = llround(fx);
	dy = llround(fy);
	dst_w = (int64_t)rt_raster_get_width(dst);
	dst_h = (int64_t)rt_raster_get_height(dst);
	src_w = (int64_t)rt_raster_get_width(src);
	src_h = (int64_t)rt_raster_get_height(src);

	min_x = dx < 0 ? dx : 0;
	min_y = dy < 0 ? dy : 0;
	max_x = (dx + src_w > dst_w) ? (dx + src_w) : dst_w;
	max_y = (dy + src_h > dst_h) ? (dy + src_h) : dst_h;

	if (min_x == 0 && min_y == 0 && max_x == dst_w && max_y == dst_h)
		return true;

	new_w = (uint64_t)(max_x - min_x);
	new_h = (uint64_t)(max_y - min_y);
	if (new_w > UINT16_MAX || new_h > UINT16_MAX)
	{
		rterror("rt_raster_composite: Composite extent exceeds maximum raster dimensions (65535 x 65535)");
		return false;
	}

	rt_raster_get_geotransform_matrix(dst, gt);
	if (!rt_raster_cell_to_geopoint(dst, (double)min_x, (double)min_y, &gt[0], &gt[3], gt))
	{
		rterror("rt_raster_composite: Could not compute expanded raster origin");
		return false;
	}

	expanded = rt_raster_new((uint32_t)new_w, (uint32_t)new_h);
	if (!expanded)
	{
		rterror("rt_raster_composite: Could not allocate expanded raster");
		return false;
	}
	rt_raster_set_srid(expanded, rt_raster_get_srid(dst));
	rt_raster_set_geotransform_matrix(expanded, gt);

	dst_nb = rt_raster_get_num_bands(dst);
	for (uint16_t b = 0; b < dst_nb; b++)
	{
		rt_band old_band = rt_raster_get_band(dst, b);
		rt_band new_band = NULL;
		rt_pixtype pt;
		double nodataval = 0.0;

		if (!old_band || rt_band_is_offline(old_band))
		{
			rt_raster_destroy_with_bands(expanded);
			rterror("rt_raster_composite: OFFDB or missing destination band cannot be expanded");
			return false;
		}

		pt = rt_band_get_pixtype(old_band);
		if (rt_band_get_hasnodata_flag(old_band))
		{
			rt_band_get_nodata(old_band, &nodataval);
		}
		else if (!rt_band_find_unused_nodata(old_band, &nodataval))
		{
			pt = rt_composite_promoted_pixtype(pt);
			nodataval = (pt == PT_64BF) ? NAN : rt_pixtype_get_min_value(pt);
		}

		if (rt_raster_generate_new_band(expanded, pt, nodataval, 1, nodataval, b) < 0)
		{
			rt_raster_destroy_with_bands(expanded);
			rterror("rt_raster_composite: Could not allocate expanded raster band");
			return false;
		}

		new_band = rt_raster_get_band(expanded, b);
		if (!new_band || !rt_composite_copy_band_pixels(new_band, old_band, -min_x, -min_y))
		{
			rt_raster_destroy_with_bands(expanded);
			rterror("rt_raster_composite: Could not copy pixels into expanded raster");
			return false;
		}
	}

	*out_rast = expanded;
	return true;
}

static bool
rt_composite_band_pair(rt_composite_band_view *dst_view,
		       const rt_composite_band_view *src_view,
		       const rt_composite_band_view *alpha_view,
		       const double *dist2,
		       const uint8_t *valid_mask,
		       uint16_t dst_w,
		       uint16_t src_w,
		       int64_t dx,
		       int64_t dy,
		       int64_t sx_min,
		       int64_t sx_max,
		       int64_t sy_min,
		       int64_t sy_max,
		       rt_blend_mode mode,
		       double opacity,
		       double feather)
{
	bool wrote_valid = false;
	size_t dt_stride = (size_t)src_w + 2;

	if (src_view->isnodata || (alpha_view && alpha_view->isnodata))
	{
		if (feather > 0.0 && !dist2)
			LW_ON_INTERRUPT(return false);
		return true;
	}

	for (int64_t sy = sy_min; sy < sy_max; sy++)
	{
		int64_t drow_y = dy + sy;
		size_t srow_off = (size_t)sy * src_w;
		size_t drow_off = (size_t)drow_y * dst_w;
		const double *dt_row = dist2 ? (dist2 + (size_t)(sy + 1) * dt_stride + 1) : NULL;

		LW_ON_INTERRUPT(return false);

		for (int64_t sx = sx_min; sx < sx_max; sx++)
		{
			size_t soff = srow_off + (size_t)sx;
			size_t doff = drow_off + (size_t)(dx + sx);
			bool s_nd = false;
			bool d_nd = false;
			double s_val;
			double d_val;
			double alpha = opacity;
			double out_val;

			if (valid_mask && !valid_mask[soff])
				continue;

			s_val = rt_composite_read_value(src_view, soff, &s_nd);
			if (s_nd)
				continue;

			if (alpha_view)
			{
				bool a_nd = false;
				double a_raw = rt_composite_read_value(alpha_view, soff, &a_nd);
				if (a_nd)
					continue;
				alpha *= rt_composite_clamp01(a_raw / alpha_view->scale);
			}

			if (dt_row)
			{
				double dist = sqrt(dt_row[sx]);
				double t = rt_composite_clamp01((dist - 0.5) / feather);
				double w = t * t * (3.0 - 2.0 * t);
				alpha *= w;
			}

			alpha = rt_composite_clamp01(alpha);
			if (alpha <= 0.0)
				continue;

			if (dst_view->isnodata)
			{
				if (dst_view->hasnodata)
					rt_band_init_value(dst_view->band, dst_view->nodataval);
				dst_view->isnodata = false;
				rt_band_set_isnodata_flag(dst_view->band, 0);
			}

			d_val = rt_composite_read_value(dst_view, doff, &d_nd);
			if (d_nd)
				out_val = s_val;
			else
				out_val = rt_composite_blend_pixel(
				    mode, d_val, s_val, alpha, dst_view->scale, src_view->scale);

			rt_composite_write_value(dst_view, doff, out_val);
			wrote_valid = true;
		}
	}

	if (wrote_valid)
		rt_band_set_isnodata_flag(dst_view->band, 0);

	return true;
}

static void
rt_composite_free_feather_state(uint8_t *cur_mask, uint8_t *prev_mask, double *dist2)
{
	if (cur_mask)
		rtdealloc(cur_mask);
	if (prev_mask)
		rtdealloc(prev_mask);
	if (dist2)
		rtdealloc(dist2);
}

bool
rt_raster_composite(rt_raster dst, rt_raster src, rt_blend_mode mode, double opacity, double feather)
{
	bool is_noop = false;
	double fx = 0.0;
	double fy = 0.0;
	int64_t dx;
	int64_t dy;
	int64_t sx_min;
	int64_t sx_max;
	int64_t sy_min;
	int64_t sy_max;
	uint16_t dst_w;
	uint16_t dst_h;
	uint16_t src_w;
	uint16_t src_h;
	uint16_t dst_nb;
	uint16_t src_nb;
	bool has_alpha;
	bool broadcast;
	rt_composite_band_view alpha_view;
	uint8_t *cur_mask = NULL;
	uint8_t *prev_mask = NULL;
	double *dist2 = NULL;

	if (mode < RT_BLEND_OVER || mode > RT_BLEND_ADD)
	{
		rterror_func("rt_raster_composite", "Invalid blend mode %d", (int)mode);
		return false;
	}

	if (!isfinite(opacity) || opacity < 0.0 || opacity > 1.0)
	{
		rterror_func("rt_raster_composite", "Opacity must be finite and in [0.0, 1.0]");
		return false;
	}

	if (!isfinite(feather) || feather < 0.0)
	{
		rterror_func("rt_raster_composite", "Feather must be finite and >= 0.0");
		return false;
	}

	if (!rt_composite_validate_pair(dst, src, &is_noop, &fx, &fy))
		return false;
	if (is_noop)
		return true;

	dst_w = rt_raster_get_width(dst);
	dst_h = rt_raster_get_height(dst);
	src_w = rt_raster_get_width(src);
	src_h = rt_raster_get_height(src);
	dst_nb = rt_raster_get_num_bands(dst);
	src_nb = rt_raster_get_num_bands(src);

	if (fabs(fx) > (double)(INT64_MAX / 4) || fabs(fy) > (double)(INT64_MAX / 4))
		return true;

	dx = llround(fx);
	dy = llround(fy);

	sx_min = dx < 0 ? -dx : 0;
	sy_min = dy < 0 ? -dy : 0;
	sx_max = ((int64_t)src_w < (int64_t)dst_w - dx) ? (int64_t)src_w : ((int64_t)dst_w - dx);
	sy_max = ((int64_t)src_h < (int64_t)dst_h - dy) ? (int64_t)src_h : ((int64_t)dst_h - dy);
	if (sx_min >= sx_max || sy_min >= sy_max || opacity == 0.0)
		return true;

	has_alpha = (src_nb == dst_nb + 1);
	broadcast = (src_nb == 1 && dst_nb > 1);

	if (has_alpha)
	{
		if (!rt_composite_init_band_view(rt_raster_get_band(src, dst_nb), false, &alpha_view))
			return false;
		if (alpha_view.isnodata)
			return true;
	}

	bool use_mask = (feather > 0.0);
	bool use_edt = use_mask && (feather > 0.5);

	/* Valid pixels are at least one pixel from the nearest invalid
	 * pixel or padded border. For 0 < feather <= 0.5 their weight is 1,
	 * so skip EDT and keep only a pre-write validity mask snapshot.
	 * Allocate validity masks before the band loop. */
	if (use_mask)
	{
		size_t mask_bytes;
		if (!rt_util_size_mul(src_w, src_h, &mask_bytes))
		{
			rterror("rt_raster_composite: Feathering mask size overflow");
			return false;
		}
		cur_mask = rtalloc(mask_bytes);
		if (use_edt)
			prev_mask = rtalloc(mask_bytes);
		if (!cur_mask || (use_edt && !prev_mask))
		{
			rt_composite_free_feather_state(cur_mask, prev_mask, dist2);
			rterror("rt_raster_composite: Out of memory allocating validity masks");
			return false;
		}
	}

	for (uint16_t b = 0; b < dst_nb; b++)
	{
		rt_composite_band_view dst_view;
		rt_composite_band_view src_view;
		const uint8_t *band_mask = NULL;
		uint16_t src_b = broadcast ? 0 : b;
		bool ok;

		if (!rt_composite_init_band_view(rt_raster_get_band(dst, b), true, &dst_view) ||
		    !rt_composite_init_band_view(rt_raster_get_band(src, src_b), false, &src_view))
		{
			rt_composite_free_feather_state(cur_mask, prev_mask, dist2);
			return false;
		}

		if (use_edt)
		{
			if (!broadcast || b == 0)
			{
				size_t mask_bytes = (size_t)src_w * src_h;
				rt_composite_build_validity_mask(
				    &src_view, has_alpha ? &alpha_view : NULL, src_w, src_h, cur_mask);

				if (!dist2 || memcmp(cur_mask, prev_mask, mask_bytes) != 0)
				{
					if (dist2)
					{
						rtdealloc(dist2);
						dist2 = NULL;
					}
					if (!rt_composite_compute_edt_2d(cur_mask, src_w, src_h, &dist2))
					{
						rt_composite_free_feather_state(cur_mask, prev_mask, dist2);
						return false;
					}
					/* Keep the mask paired with dist2. Refill the old buffer next. */
					uint8_t *tmp = prev_mask;
					prev_mask = cur_mask;
					cur_mask = tmp;
				}
			}
		}
		else if (use_mask)
		{
			if (!broadcast || b == 0)
				rt_composite_build_validity_mask(
				    &src_view, has_alpha ? &alpha_view : NULL, src_w, src_h, cur_mask);
			band_mask = cur_mask;
		}

		ok = rt_composite_band_pair(&dst_view,
					    &src_view,
					    has_alpha ? &alpha_view : NULL,
					    dist2,
					    band_mask,
					    dst_w,
					    src_w,
					    dx,
					    dy,
					    sx_min,
					    sx_max,
					    sy_min,
					    sy_max,
					    mode,
					    opacity,
					    feather);
		if (!ok)
		{
			rt_composite_free_feather_state(cur_mask, prev_mask, dist2);
			return false;
		}
	}

	rt_composite_free_feather_state(cur_mask, prev_mask, dist2);
	return true;
}

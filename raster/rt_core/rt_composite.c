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
	else if (rt_composite_ascii_eq_ci(str, "min_band"))
		*mode = RT_BLEND_MIN_BAND;
	else if (rt_composite_ascii_eq_ci(str, "max_band"))
		*mode = RT_BLEND_MAX_BAND;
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
		else if (view->pixtype == PT_64BF)
			*is_nodata = FLT_EQ(val, view->nodataval);
		else
			*is_nodata = (rt_band_clamped_value_is_nodata(view->band, val) != 0);
	}
	else
	{
		*is_nodata = false;
	}

	return val;
}

static inline double
rt_composite_read_value_masked(const rt_composite_band_view *view,
			       size_t offset,
			       const uint8_t *valid_mask,
			       bool *is_nodata)
{
	if (valid_mask)
	{
		bool dummy = false;
		double val = rt_composite_read_value(view, offset, &dummy);
		*is_nodata = (valid_mask[offset] == 0);
		return val;
	}
	return rt_composite_read_value(view, offset, is_nodata);
}

static inline void
rt_composite_write_value_ex(rt_composite_band_view *view, size_t offset, double raw_val, bool skip_nodata_correction)
{
	double val = raw_val;
	uint8_t *data = view->mdata;

	if (view->is_int && isfinite(val))
		val = round(val);

	/*
	 * Avoid turning a valid blended non-NODATA result into the band's NODATA
	 * sentinel solely due to rounding/clamping when no external validity mask
	 * tracks pixel validity.
	 */
	if (!skip_nodata_correction && view->hasnodata && view->pixtype != PT_64BF)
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
rt_composite_feather_weight(double dist2_val, double feather)
{
	double dist;
	double t;

	/*
	 * Unseeded EDT cells retain RT_DT_INF (no competing seam anywhere on
	 * the grid); keep full weight instead of blending against a finite
	 * sentinel distance when feather is very large.
	 */
	if (dist2_val >= RT_DT_INF)
		return 1.0;

	dist = sqrt(dist2_val);
	t = rt_composite_clamp01((dist - 0.5) / feather);
	return t * t * (3.0 - 2.0 * t);
}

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
 * Seed a 1-pixel padded border cell of the 2D Euclidean distance transform.
 *
 * For standard Porter-Duff blending (dst_score_view == NULL), every exterior
 * border cell is seeded with 0 so layer edges feather smoothly inward.
 *
 * For quality-guided seam compositing (dst_score_view != NULL), a border cell
 * represents a pixel just outside src's footprint. If that cell lies outside
 * dst's canvas or holds NODATA / non-finite score, seeding it with 0 would
 * falsely treat an outer canvas edge or empty void as a competing seam and
 * attenuate valid mosaic pixels. Seeding only valid finite dst overhang cells
 * with 0 (and all others with RT_DT_INF) confines feathering strictly to true
 * seamlines where dst remains present behind src.
 */
static bool
rt_composite_dst_cell_competes(const rt_composite_band_view *dst_views,
			       uint8_t *const *dst_valid_masks,
			       uint16_t score_b,
			       bool dst_any_data_has_nodata,
			       const rt_composite_band_view *dst_score_view,
			       uint16_t dst_w,
			       uint16_t dst_h,
			       int64_t dst_x,
			       int64_t dst_y)
{
	size_t doff;
	bool d_nd = false;
	double d_val;

	if (dst_x < 0 || dst_y < 0 || dst_x >= (int64_t)dst_w || dst_y >= (int64_t)dst_h)
		return false;
	if (!dst_score_view)
		return false;
	if (!dst_valid_masks && dst_score_view->isnodata)
		return false;

	doff = (size_t)dst_y * dst_w + (size_t)dst_x;
	d_val = rt_composite_read_value_masked(
	    dst_score_view, doff, dst_valid_masks ? dst_valid_masks[score_b] : NULL, &d_nd);
	if (d_nd || !isfinite(d_val))
		return false;
	if (dst_valid_masks)
	{
		for (uint16_t b = 0; b < score_b; b++)
			if (dst_valid_masks[b][doff])
				return true;
		return false;
	}
	if (!dst_any_data_has_nodata || !dst_views)
		return true;

	for (uint16_t b = 0; b < score_b; b++)
	{
		bool v_nd = false;
		if (dst_views[b].isnodata)
			continue;
		(void)rt_composite_read_value(&dst_views[b], doff, &v_nd);
		if (!v_nd)
			return true;
	}
	return false;
}

static double
rt_composite_border_seed(const rt_composite_band_view *dst_views,
			 uint8_t *const *dst_valid_masks,
			 uint16_t score_b,
			 bool dst_any_data_has_nodata,
			 const rt_composite_band_view *dst_score_view,
			 uint16_t dst_w,
			 uint16_t dst_h,
			 int64_t dst_x,
			 int64_t dst_y)
{
	if (!dst_score_view)
		return 0.0;
	return rt_composite_dst_cell_competes(dst_views,
					      dst_valid_masks,
					      score_b,
					      dst_any_data_has_nodata,
					      dst_score_view,
					      dst_w,
					      dst_h,
					      dst_x,
					      dst_y)
		   ? 0.0
		   : RT_DT_INF;
}

/*
 * Build 2D squared Euclidean distance grid of size (w + 2) x (h + 2) where
 * invalid source pixels have distance 0. When dst_score_view is NULL, the
 * 1-pixel padded border is seeded with 0; for quality-guided seam compositing,
 * border cells are seeded with 0 only where dst extends outside src with a
 * valid finite score so outer canvas edges are not feathered.
 */
static bool
rt_composite_compute_edt_2d(const uint8_t *valid_mask,
			    const rt_composite_band_view *dst_views,
			    uint8_t *const *dst_valid_masks,
			    uint16_t score_b,
			    bool dst_any_data_has_nodata,
			    const rt_composite_band_view *dst_score_view,
			    uint16_t dst_w,
			    uint16_t dst_h,
			    int64_t dx,
			    int64_t dy,
			    uint16_t w,
			    uint16_t h,
			    double **dist2_out)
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
	size_t x;
	size_t px;
	size_t py;
	uint16_t sy;
	uint16_t sx;

	*dist2_out = NULL;

	if (!rt_util_size_mul(pw, ph, &grid_cells) || !rt_util_size_mul(grid_cells, sizeof(double), &grid_bytes))
	{
		rterror_func("rt_raster_composite", "Feathering buffer size overflow");
		return false;
	}
	if (grid_bytes > RT_MAX_ALLOC_SIZE)
	{
		rterror_func("rt_raster_composite", "Feathering buffer size exceeds maximum allocation size");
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

	/*
	 * Pass 1: separable Felzenszwalb-Huttenlocher 1D squared EDT along each
	 * padded row directly into grid. In score mode, interior losing pixels
	 * outside dst's bounds are also set to RT_DT_INF so overhang clipping
	 * cannot act as a seam seed.
	 */
	if (dst_score_view)
	{
		for (x = 0; x < pw; x++)
			col_in[x] = rt_composite_border_seed(dst_views,
							     dst_valid_masks,
							     score_b,
							     dst_any_data_has_nodata,
							     dst_score_view,
							     dst_w,
							     dst_h,
							     dx + (int64_t)x - 1,
							     dy - 1);
		rt_composite_edt_1d(col_in, grid, (int)pw, v, z);
		for (x = 0; x < pw; x++)
			col_in[x] = rt_composite_border_seed(dst_views,
							     dst_valid_masks,
							     score_b,
							     dst_any_data_has_nodata,
							     dst_score_view,
							     dst_w,
							     dst_h,
							     dx + (int64_t)x - 1,
							     dy + (int64_t)h);
		rt_composite_edt_1d(col_in, grid + (ph - 1) * pw, (int)pw, v, z);
	}
	else
	{
		for (x = 0; x < pw; x++)
		{
			grid[x] = 0.0;
			grid[(ph - 1) * pw + x] = 0.0;
		}
	}
	for (sy = 0; sy < h; sy++)
	{
		double *row = grid + (size_t)(sy + 1) * pw;
		const uint8_t *mrow = valid_mask + (size_t)sy * w;
		int64_t dst_y = dy + (int64_t)sy;
		bool row_in_dst = (!dst_score_view || (dst_y >= 0 && dst_y < (int64_t)dst_h));
		LW_ON_INTERRUPT({
			rt_composite_free_edt_scratch(grid, col_in, col_out, z, v);
			return false;
		});
		col_in[0] = rt_composite_border_seed(dst_views,
						     dst_valid_masks,
						     score_b,
						     dst_any_data_has_nodata,
						     dst_score_view,
						     dst_w,
						     dst_h,
						     dx - 1,
						     dst_y);
		col_in[pw - 1] = rt_composite_border_seed(dst_views,
							  dst_valid_masks,
							  score_b,
							  dst_any_data_has_nodata,
							  dst_score_view,
							  dst_w,
							  dst_h,
							  dx + (int64_t)w,
							  dst_y);
		for (sx = 0; sx < w; sx++)
		{
			if (mrow[sx])
				col_in[sx + 1] = RT_DT_INF;
			else if (dst_score_view)
			{
				int64_t dst_x = dx + (int64_t)sx;
				if (!row_in_dst || dst_x < 0 || dst_x >= (int64_t)dst_w)
					col_in[sx + 1] = RT_DT_INF;
				else
					col_in[sx + 1] = rt_composite_dst_cell_competes(dst_views,
											dst_valid_masks,
											score_b,
											dst_any_data_has_nodata,
											dst_score_view,
											dst_w,
											dst_h,
											dst_x,
											dst_y)
							     ? 0.0
							     : RT_DT_INF;
			}
			else
				col_in[sx + 1] = 0.0;
		}
		rt_composite_edt_1d(col_in, row, (int)pw, v, z);
	}

	/* Pass 2: vertical 1D EDT down each interior column. */
	for (px = 1; px < pw - 1; px++)
	{
		LW_ON_INTERRUPT({
			rt_composite_free_edt_scratch(grid, col_in, col_out, z, v);
			return false;
		});
		for (py = 0; py < ph; py++)
			col_in[py] = grid[py * pw + px];
		rt_composite_edt_1d(col_in, col_out, (int)ph, v, z);
		for (py = 0; py < ph; py++)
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

/*
 * Check that the serialized form (header + per-band type/padding/nodata
 * overhead + payload + 8-byte alignment padding) fits within PostgreSQL's
 * RT_MAX_ALLOC_SIZE limit before allocating canvas bands.
 */
static bool
rt_composite_check_serialized_size(uint16_t w, uint16_t h, uint16_t nb, const rt_pixtype *pts)
{
	size_t size = sizeof(struct rt_raster_serialized_t);

	for (uint16_t b = 0; b < nb; b++)
	{
		int pixbytes = rt_pixtype_size_for(__func__, pts[b]);
		size_t payload = 0;
		size_t overhead;

		if (pixbytes < 1)
			return false;
		overhead = 2 * rt_util_size_from_signed(pixbytes);
		if (!rt_band_data_size(__func__, w, h, pixbytes, RT_MAX_ALLOC_SIZE, &payload) ||
		    !rt_util_size_add(&size, overhead, RT_MAX_ALLOC_SIZE) ||
		    !rt_util_size_add(&size, payload, RT_MAX_ALLOC_SIZE) ||
		    !rt_util_size_add(&size, (8 - size % 8) % 8, RT_MAX_ALLOC_SIZE))
		{
			rterror("rt_raster_composite: Raster serialized size exceeds maximum allocation size");
			return false;
		}
	}
	return true;
}

void
rt_raster_composite_free_valid_masks(uint8_t **valid_masks, uint16_t nbands)
{
	if (!valid_masks)
		return;
	for (uint16_t b = 0; b < nbands; b++)
		if (valid_masks[b])
			rtdealloc(valid_masks[b]);
	rtdealloc(valid_masks);
}

bool
rt_raster_composite_init_valid_masks(rt_raster rast, uint8_t ***valid_masks_out)
{
	uint16_t w;
	uint16_t h;
	uint16_t nb;
	size_t ncells;
	uint8_t **masks;

	if (!rast || !valid_masks_out)
		return false;

	*valid_masks_out = NULL;
	w = rt_raster_get_width(rast);
	h = rt_raster_get_height(rast);
	nb = rt_raster_get_num_bands(rast);
	if (nb == 0 || !rt_util_size_mul(w, h, &ncells) || ncells > RT_MAX_ALLOC_SIZE)
	{
		rterror("rt_raster_composite: Validity mask size exceeds maximum allocation size");
		return false;
	}

	masks = rtalloc(sizeof(uint8_t *) * nb);
	if (!masks)
	{
		rterror("rt_raster_composite: Out of memory allocating validity mask table");
		return false;
	}
	memset(masks, 0, sizeof(uint8_t *) * nb);

	for (uint16_t b = 0; b < nb; b++)
	{
		rt_composite_band_view view;
		masks[b] = rtalloc(ncells);
		if (!masks[b])
		{
			rt_raster_composite_free_valid_masks(masks, nb);
			rterror("rt_raster_composite: Out of memory allocating validity mask");
			return false;
		}
		if (!rt_composite_init_band_view(rt_raster_get_band(rast, b), false, &view))
		{
			rt_raster_composite_free_valid_masks(masks, nb);
			return false;
		}
		if (view.isnodata)
			memset(masks[b], 0, ncells);
		else if (!view.hasnodata)
			memset(masks[b], 1, ncells);
		else
		{
			for (size_t i = 0; i < ncells; i++)
			{
				bool nd = false;
				if ((i & 0xffff) == 0)
					LW_ON_INTERRUPT({
						rt_raster_composite_free_valid_masks(masks, nb);
						return false;
					});
				(void)rt_composite_read_value(&view, i, &nd);
				masks[b][i] = nd ? 0 : 1;
			}
		}
	}

	*valid_masks_out = masks;
	return true;
}

/*
 * Return true when every value representable in src_pt can be stored without
 * rounding or range loss in dst_pt. Expansion promotes undeclared-NODATA
 * bands (including 1BB/2BUI/4BUI/8BSI/8BUI -> 16BSI and 16BSI/16BUI -> 32BSI)
 * to hold an out-of-range sentinel, so matching narrower score layers must
 * remain accepted after promotion. Unsigned-to-signed widening requires
 * strictly more bits (e.g. 8BUI -> 16BSI, not 8BSI), and signed-to-unsigned
 * is never lossless because negative scores would clamp.
 */
static bool
rt_composite_score_widening_lossless(rt_pixtype src_pt, rt_pixtype dst_pt)
{
	if (dst_pt == src_pt || dst_pt == PT_64BF)
		return true;

	switch (src_pt)
	{
	case PT_1BB:
		return dst_pt == PT_2BUI || dst_pt == PT_4BUI || dst_pt == PT_8BSI || dst_pt == PT_8BUI ||
		       dst_pt == PT_16BSI || dst_pt == PT_16BUI || dst_pt == PT_32BSI || dst_pt == PT_32BUI;
	case PT_2BUI:
		return dst_pt == PT_4BUI || dst_pt == PT_8BSI || dst_pt == PT_8BUI || dst_pt == PT_16BSI ||
		       dst_pt == PT_16BUI || dst_pt == PT_32BSI || dst_pt == PT_32BUI;
	case PT_4BUI:
		return dst_pt == PT_8BSI || dst_pt == PT_8BUI || dst_pt == PT_16BSI || dst_pt == PT_16BUI ||
		       dst_pt == PT_32BSI || dst_pt == PT_32BUI;
	case PT_8BUI:
		return dst_pt == PT_16BSI || dst_pt == PT_16BUI || dst_pt == PT_32BSI || dst_pt == PT_32BUI;
	case PT_8BSI:
		return dst_pt == PT_16BSI || dst_pt == PT_32BSI;
	case PT_16BUI:
		return dst_pt == PT_32BSI || dst_pt == PT_32BUI;
	case PT_16BSI:
		return dst_pt == PT_32BSI;
	default:
		return false;
	}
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

static bool
rt_composite_expand_impl(rt_raster dst,
			 rt_raster src,
			 uint8_t *const *valid_masks,
			 rt_raster *out_rast,
			 uint8_t ***new_valid_out)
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
	rt_pixtype *plan_pts = NULL;
	double *plan_nd = NULL;
	int *plan_has_nd = NULL;
	uint8_t **new_valid = NULL;
	uint16_t dst_nb;

	if (!out_rast)
	{
		rterror("rt_raster_composite_expand: out_rast cannot be NULL");
		return false;
	}
	*out_rast = dst;
	if (new_valid_out)
		*new_valid_out = (uint8_t **)valid_masks;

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

	dst_nb = rt_raster_get_num_bands(dst);
	plan_pts = rtalloc(sizeof(rt_pixtype) * dst_nb);
	plan_nd = rtalloc(sizeof(double) * dst_nb);
	plan_has_nd = rtalloc(sizeof(int) * dst_nb);
	if (!plan_pts || !plan_nd || !plan_has_nd)
	{
		if (plan_pts)
			rtdealloc(plan_pts);
		if (plan_nd)
			rtdealloc(plan_nd);
		if (plan_has_nd)
			rtdealloc(plan_has_nd);
		rterror("rt_raster_composite: Out of memory planning expanded raster");
		return false;
	}

	for (uint16_t b = 0; b < dst_nb; b++)
	{
		rt_band old_band = rt_raster_get_band(dst, b);
		if (!old_band || rt_band_is_offline(old_band))
		{
			rtdealloc(plan_pts);
			rtdealloc(plan_nd);
			rtdealloc(plan_has_nd);
			rterror("rt_raster_composite: OFFDB or missing destination band cannot be expanded");
			return false;
		}
		plan_pts[b] = rt_band_get_pixtype(old_band);
		if (rt_band_get_hasnodata_flag(old_band))
		{
			plan_has_nd[b] = 1;
			rt_band_get_nodata(old_band, &plan_nd[b]);
		}
		else if (valid_masks)
		{
			/*
			 * When per-band validity masks track empty cells externally,
			 * keep the declared pixel type unchanged so blend saturation,
			 * intensity normalization, and PNG export match the input.
			 */
			plan_has_nd[b] = 0;
			plan_nd[b] = 0.0;
		}
		else
		{
			plan_has_nd[b] = 1;
			if (!rt_band_find_unused_nodata(old_band, &plan_nd[b]))
			{
				plan_pts[b] = rt_composite_promoted_pixtype(plan_pts[b]);
				plan_nd[b] =
				    (plan_pts[b] == PT_64BF) ? NAN : rt_pixtype_get_min_value(plan_pts[b]);
			}
		}
	}

	if (!rt_composite_check_serialized_size((uint16_t)new_w, (uint16_t)new_h, dst_nb, plan_pts))
	{
		rtdealloc(plan_pts);
		rtdealloc(plan_nd);
		rtdealloc(plan_has_nd);
		return false;
	}

	if (valid_masks && new_valid_out)
	{
		size_t new_cells = 0;
		if (!rt_util_size_mul((size_t)new_w, (size_t)new_h, &new_cells) || new_cells > RT_MAX_ALLOC_SIZE)
		{
			rtdealloc(plan_pts);
			rtdealloc(plan_nd);
			rtdealloc(plan_has_nd);
			rterror("rt_raster_composite: Expanded validity mask exceeds maximum allocation size");
			return false;
		}
		new_valid = rtalloc(sizeof(uint8_t *) * dst_nb);
		if (!new_valid)
		{
			rtdealloc(plan_pts);
			rtdealloc(plan_nd);
			rtdealloc(plan_has_nd);
			rterror("rt_raster_composite: Out of memory allocating expanded validity mask table");
			return false;
		}
		memset(new_valid, 0, sizeof(uint8_t *) * dst_nb);
		for (uint16_t b = 0; b < dst_nb; b++)
		{
			new_valid[b] = rtalloc(new_cells);
			if (!new_valid[b])
			{
				rt_raster_composite_free_valid_masks(new_valid, dst_nb);
				rtdealloc(plan_pts);
				rtdealloc(plan_nd);
				rtdealloc(plan_has_nd);
				rterror("rt_raster_composite: Out of memory allocating expanded validity mask");
				return false;
			}
			memset(new_valid[b], 0, new_cells);
			for (int64_t y = 0; y < dst_h; y++)
			{
				memcpy(new_valid[b] + (size_t)(y - min_y) * (size_t)new_w + (size_t)(-min_x),
				       valid_masks[b] + (size_t)y * (size_t)dst_w,
				       (size_t)dst_w);
			}
		}
	}

	rt_raster_get_geotransform_matrix(dst, gt);
	if (!rt_raster_cell_to_geopoint(dst, (double)min_x, (double)min_y, &gt[0], &gt[3], gt))
	{
		rt_raster_composite_free_valid_masks(new_valid, dst_nb);
		rtdealloc(plan_pts);
		rtdealloc(plan_nd);
		rtdealloc(plan_has_nd);
		rterror("rt_raster_composite: Could not compute expanded raster origin");
		return false;
	}

	expanded = rt_raster_new((uint32_t)new_w, (uint32_t)new_h);
	if (!expanded)
	{
		rt_raster_composite_free_valid_masks(new_valid, dst_nb);
		rtdealloc(plan_pts);
		rtdealloc(plan_nd);
		rtdealloc(plan_has_nd);
		rterror("rt_raster_composite: Could not allocate expanded raster");
		return false;
	}
	rt_raster_set_srid(expanded, rt_raster_get_srid(dst));
	rt_raster_set_geotransform_matrix(expanded, gt);

	for (uint16_t b = 0; b < dst_nb; b++)
	{
		rt_band old_band = rt_raster_get_band(dst, b);
		rt_band new_band = NULL;

		if (rt_raster_generate_new_band(
			expanded, plan_pts[b], plan_nd[b], (uint32_t)plan_has_nd[b], plan_nd[b], b) < 0)
		{
			rt_raster_destroy_with_bands(expanded);
			rt_raster_composite_free_valid_masks(new_valid, dst_nb);
			rtdealloc(plan_pts);
			rtdealloc(plan_nd);
			rtdealloc(plan_has_nd);
			rterror("rt_raster_composite: Could not allocate expanded raster band");
			return false;
		}

		new_band = rt_raster_get_band(expanded, b);
		if (!new_band || !rt_composite_copy_band_pixels(new_band, old_band, -min_x, -min_y))
		{
			rt_raster_destroy_with_bands(expanded);
			rt_raster_composite_free_valid_masks(new_valid, dst_nb);
			rtdealloc(plan_pts);
			rtdealloc(plan_nd);
			rtdealloc(plan_has_nd);
			rterror("rt_raster_composite: Could not copy pixels into expanded raster");
			return false;
		}
	}

	rtdealloc(plan_pts);
	rtdealloc(plan_nd);
	rtdealloc(plan_has_nd);
	*out_rast = expanded;
	if (new_valid_out)
		*new_valid_out = new_valid;
	return true;
}

bool
rt_raster_composite_expand_masked(rt_raster dst,
				  rt_raster src,
				  uint8_t *const *valid_masks,
				  rt_raster *out_rast,
				  uint8_t ***new_valid_out)
{ return rt_composite_expand_impl(dst, src, valid_masks, out_rast, new_valid_out); }

bool
rt_raster_composite_expand(rt_raster dst, rt_raster src, rt_raster *out_rast)
{ return rt_composite_expand_impl(dst, src, NULL, out_rast, NULL); }

static bool
rt_composite_band_pair(rt_composite_band_view *dst_view,
		       uint8_t *dst_valid,
		       const rt_composite_band_view *src_view,
		       const double *src_snap,
		       const uint8_t *src_nd_snap,
		       const rt_composite_band_view *alpha_view,
		       const double *alpha_snap,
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
	size_t ov_w = (size_t)(sx_max - sx_min);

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
			size_t ov_off = (size_t)(sy - sy_min) * ov_w + (size_t)(sx - sx_min);
			bool s_nd = false;
			bool d_nd = false;
			double s_val;
			double d_val;
			double alpha = opacity;
			double out_val;

			if (valid_mask && !valid_mask[soff])
				continue;

			if (src_snap)
			{
				if (src_nd_snap && src_nd_snap[ov_off])
					continue;
				s_val = src_snap[ov_off];
			}
			else
			{
				s_val = rt_composite_read_value(src_view, soff, &s_nd);
				if (s_nd)
					continue;
			}

			if (alpha_snap)
			{
				alpha *= alpha_snap[ov_off];
			}
			else if (alpha_view)
			{
				bool a_nd = false;
				double a_raw = rt_composite_read_value(alpha_view, soff, &a_nd);
				if (a_nd)
					continue;
				alpha *= rt_composite_clamp01(a_raw / alpha_view->scale);
			}

			if (dt_row)
				alpha *= rt_composite_feather_weight(dt_row[sx], feather);

			alpha = rt_composite_clamp01(alpha);
			if (alpha <= 0.0)
				continue;

			if (dst_view->isnodata)
			{
				if (!dst_valid && dst_view->hasnodata)
					rt_band_init_value(dst_view->band, dst_view->nodataval);
				dst_view->isnodata = false;
				rt_band_set_isnodata_flag(dst_view->band, 0);
			}

			/*
			 * Bypass reading dst when opaque source-over fully replaces it.
			 * Besides avoiding a destination fetch, this keeps non-finite dst
			 * values (NaN/Inf) from poisoning the result via d * (1.0 - 1.0).
			 */
			if (mode == RT_BLEND_OVER && alpha >= 1.0)
				out_val = s_val;
			else
			{
				d_val = rt_composite_read_value_masked(dst_view, doff, dst_valid, &d_nd);
				if (d_nd)
					out_val = s_val;
				else
					out_val = rt_composite_blend_pixel(
					    mode, d_val, s_val, alpha, dst_view->scale, src_view->scale);
			}

			rt_composite_write_value_ex(dst_view, doff, out_val, dst_valid != NULL);
			if (dst_valid)
				dst_valid[doff] = 1;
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

static void
rt_composite_free_score_state(rt_composite_band_view *dst_views,
			      rt_composite_band_view *src_views,
			      uint16_t score_b,
			      double **src_snaps,
			      uint8_t **src_nd_snaps,
			      uint8_t *win_mask,
			      double *win_scores,
			      double *win_alphas,
			      double *dist2)
{
	if (src_snaps)
	{
		for (uint16_t b = 0; b < score_b; b++)
			if (src_snaps[b])
				rtdealloc(src_snaps[b]);
		rtdealloc(src_snaps);
	}
	if (src_nd_snaps)
	{
		for (uint16_t b = 0; b < score_b; b++)
			if (src_nd_snaps[b])
				rtdealloc(src_nd_snaps[b]);
		rtdealloc(src_nd_snaps);
	}
	if (dst_views)
		rtdealloc(dst_views);
	if (src_views)
		rtdealloc(src_views);
	if (win_scores)
		rtdealloc(win_scores);
	if (win_alphas)
		rtdealloc(win_alphas);
	rt_composite_free_feather_state(win_mask, NULL, dist2);
}

/*
 * Quality-guided seam compositing ('min_band' / 'max_band').
 *
 * Band convention: band index score_b = dst_nb - 1 is the trailing per-pixel
 * score band (for example, ground sample distance or clarity metric), while
 * bands [0, score_b) are the data bands. When src carries an extra band
 * (src_nb == dst_nb + 1), alpha_view points to band dst_nb as a separate layer
 * alpha mask; src's score band remains penultimate at score_b.
 *
 * Four-phase invariant preserving exact scores and alias safety:
 *   1. Pre-write snapshot allocation: always snapshot winning source imagery,
 *      scores (and normalized alphas when alpha_view is present) over the
 *      overlap window before any write. Virtual-address overlap checks miss
 *      distinct MAP_SHARED mappings, and mutating aliased source imagery
 *      mid-loop can turn a later pixel into NODATA so its score commits
 *      without its data write.
 *   2. Winner-map construction: evaluate each overlap pixel once into win_mask.
 *      A finite, non-NODATA src score beats dst when dst is NODATA/non-finite,
 *      or strictly improves on dst (< for min_band, > for max_band). Pixels
 *      whose src data bands are all NODATA are skipped so ghost scores without
 *      imagery cannot win a seam.
 *   3. Data-band compositing: for feather > 0.5, run the 2D squared EDT over
 *      win_mask with border seeding restricted to valid finite dst overhang
 *      cells (so outer canvas edges do not feather). Composite only data bands
 *      [0, score_b) via RT_BLEND_OVER with smoothstep seam weight
 *      w(t) = t^2 * (3 - 2*t), t = clamp01((sqrt(dist2) - 0.5) / feather).
 *   4. Score-band update: exclude score_b from Porter-Duff blending and write
 *      the exact winning source score last, gated by alpha > 0 after opacity,
 *      layer alpha, and seam weight. Blending a score (e.g. GSD or elevation
 *      rank) would corrupt the physical metric used by subsequent layers in the
 *      mosaic fold.
 *
 * Memory ownership: dst_views, src_views, src_snaps, src_nd_snaps, win_mask,
 * win_scores, optional win_alphas, and dist2 are all allocated here and freed
 * via rt_composite_free_score_state() on every exit path; alpha_view is
 * borrowed.
 */
static bool
rt_composite_score_layers(rt_raster dst,
			  rt_raster src,
			  uint8_t *const *dst_valid_masks,
			  bool is_min,
			  const rt_composite_band_view *alpha_view,
			  uint16_t dst_w,
			  uint16_t dst_h,
			  uint16_t src_w,
			  uint16_t src_h,
			  uint16_t dst_nb,
			  int64_t dx,
			  int64_t dy,
			  int64_t sx_min,
			  int64_t sx_max,
			  int64_t sy_min,
			  int64_t sy_max,
			  double opacity,
			  double feather)
{
	uint16_t score_b = (uint16_t)(dst_nb - 1);
	rt_composite_band_view dst_score_view;
	rt_composite_band_view src_score_view;
	rt_composite_band_view *dst_views = NULL;
	rt_composite_band_view *src_views = NULL;
	double **src_snaps = NULL;
	uint8_t **src_nd_snaps = NULL;
	uint8_t *win_mask = NULL;
	double *win_scores = NULL;
	double *win_alphas = NULL;
	double *dist2 = NULL;
	size_t mask_bytes;
	size_t view_bytes;
	size_t snap_ptr_bytes;
	size_t nd_ptr_bytes;
	size_t ov_w = (size_t)(sx_max - sx_min);
	size_t ov_h = (size_t)(sy_max - sy_min);
	size_t ov_cells;
	size_t score_bytes;
	size_t dt_stride = (size_t)src_w + 2;
	bool dst_any_data_has_nodata = false;
	bool any_win = false;
	bool wrote_score = false;
	bool use_edt = (feather > 0.5);
	uint16_t b;
	int64_t sy;
	int64_t sx;

	if (!rt_composite_init_band_view(rt_raster_get_band(dst, score_b), true, &dst_score_view) ||
	    !rt_composite_init_band_view(rt_raster_get_band(src, score_b), false, &src_score_view))
		return false;

	if (!rt_composite_score_widening_lossless(src_score_view.pixtype, dst_score_view.pixtype))
	{
		rterror_func(
		    "rt_raster_composite",
		    "Blend mode '%s' requires matching score band pixel types or a wider lossless destination score band",
		    is_min ? "min_band" : "max_band");
		return false;
	}

	if (src_score_view.isnodata)
	{
		if (feather > 0.0)
			LW_ON_INTERRUPT(return false);
		return true;
	}

	if (!rt_util_size_mul(src_w, src_h, &mask_bytes) ||
	    !rt_util_size_mul(score_b, sizeof(rt_composite_band_view), &view_bytes) ||
	    !rt_util_size_mul(score_b, sizeof(double *), &snap_ptr_bytes) ||
	    !rt_util_size_mul(score_b, sizeof(uint8_t *), &nd_ptr_bytes) ||
	    !rt_util_size_mul(ov_w, ov_h, &ov_cells) || !rt_util_size_mul(ov_cells, sizeof(double), &score_bytes))
	{
		rterror_func("rt_raster_composite", "Composite buffer size overflow");
		return false;
	}
	if (mask_bytes > RT_MAX_ALLOC_SIZE || view_bytes > RT_MAX_ALLOC_SIZE || snap_ptr_bytes > RT_MAX_ALLOC_SIZE ||
	    nd_ptr_bytes > RT_MAX_ALLOC_SIZE || ov_cells > RT_MAX_ALLOC_SIZE || score_bytes > RT_MAX_ALLOC_SIZE)
	{
		rterror_func("rt_raster_composite", "Composite buffer size exceeds maximum allocation size");
		return false;
	}

	dst_views = rtalloc(view_bytes);
	src_views = rtalloc(view_bytes);
	src_snaps = rtalloc(snap_ptr_bytes);
	src_nd_snaps = rtalloc(nd_ptr_bytes);
	win_mask = rtalloc(mask_bytes);
	win_scores = rtalloc(score_bytes);
	if (alpha_view)
		win_alphas = rtalloc(score_bytes);
	if (!dst_views || !src_views || !src_snaps || !src_nd_snaps || !win_mask || !win_scores ||
	    (alpha_view && !win_alphas))
	{
		rt_composite_free_score_state(
		    dst_views, src_views, 0, src_snaps, src_nd_snaps, win_mask, win_scores, win_alphas, dist2);
		rterror_func("rt_raster_composite", "Out of memory allocating score compositing buffers");
		return false;
	}
	memset(src_snaps, 0, snap_ptr_bytes);
	memset(src_nd_snaps, 0, nd_ptr_bytes);

	for (b = 0; b < score_b; b++)
	{
		if (!rt_composite_init_band_view(rt_raster_get_band(dst, b), true, &dst_views[b]) ||
		    !rt_composite_init_band_view(rt_raster_get_band(src, b), false, &src_views[b]))
		{
			rt_composite_free_score_state(dst_views,
						      src_views,
						      score_b,
						      src_snaps,
						      src_nd_snaps,
						      win_mask,
						      win_scores,
						      win_alphas,
						      dist2);
			return false;
		}
		if (dst_views[b].isnodata || dst_views[b].hasnodata)
			dst_any_data_has_nodata = true;
		if (!src_views[b].isnodata)
		{
			src_snaps[b] = rtalloc(score_bytes);
			if (src_views[b].hasnodata)
				src_nd_snaps[b] = rtalloc(ov_cells);
			if (!src_snaps[b] || (src_views[b].hasnodata && !src_nd_snaps[b]))
			{
				rt_composite_free_score_state(dst_views,
							      src_views,
							      score_b,
							      src_snaps,
							      src_nd_snaps,
							      win_mask,
							      win_scores,
							      win_alphas,
							      dist2);
				rterror_func("rt_raster_composite",
					     "Out of memory allocating source imagery snapshot buffers");
				return false;
			}
		}
	}

	memset(win_mask, 0, mask_bytes);

	/*
	 * Snapshot winning pixels before mutating any destination band so
	 * self-aliasing storage or partial-band updates cannot alter which
	 * layer wins a pixel mid-loop.
	 */
	for (sy = sy_min; sy < sy_max; sy++)
	{
		int64_t drow_y = dy + sy;
		size_t srow_off = (size_t)sy * src_w;
		size_t drow_off = (size_t)drow_y * dst_w;
		size_t ov_row_off = (size_t)(sy - sy_min) * ov_w;

		LW_ON_INTERRUPT({
			rt_composite_free_score_state(dst_views,
						      src_views,
						      score_b,
						      src_snaps,
						      src_nd_snaps,
						      win_mask,
						      win_scores,
						      win_alphas,
						      dist2);
			return false;
		});

		for (sx = sx_min; sx < sx_max; sx++)
		{
			size_t soff = srow_off + (size_t)sx;
			size_t doff = drow_off + (size_t)(dx + sx);
			size_t ov_off = ov_row_off + (size_t)(sx - sx_min);
			bool s_nd = false;
			bool d_nd = false;
			bool score_wins = false;
			bool any_data_valid = false;
			double s_score;
			double d_score;
			double a_norm = 1.0;

			if (((sx - sx_min) & 1023) == 0)
				LW_ON_INTERRUPT({
					rt_composite_free_score_state(dst_views,
								      src_views,
								      score_b,
								      src_snaps,
								      src_nd_snaps,
								      win_mask,
								      win_scores,
								      win_alphas,
								      dist2);
					return false;
				});

			s_score = rt_composite_read_value(&src_score_view, soff, &s_nd);
			if (s_nd || !isfinite(s_score))
				continue;

			if (alpha_view)
			{
				bool a_nd = false;
				double a_raw = rt_composite_read_value(alpha_view, soff, &a_nd);
				if (a_nd)
					continue;
				a_norm = rt_composite_clamp01(a_raw / alpha_view->scale);
				if (a_norm <= 0.0)
					continue;
			}

			d_score = rt_composite_read_value_masked(
			    &dst_score_view, doff, dst_valid_masks ? dst_valid_masks[score_b] : NULL, &d_nd);
			if (!d_nd && isfinite(d_score) && (dst_valid_masks || dst_any_data_has_nodata))
			{
				bool dst_any_data_valid = false;
				for (b = 0; b < score_b; b++)
				{
					bool v_nd = false;
					if (dst_valid_masks)
					{
						if (dst_valid_masks[b][doff])
						{
							dst_any_data_valid = true;
							break;
						}
						continue;
					}
					if (dst_views[b].isnodata)
						continue;
					(void)rt_composite_read_value(&dst_views[b], doff, &v_nd);
					if (!v_nd)
					{
						dst_any_data_valid = true;
						break;
					}
				}
				if (!dst_any_data_valid)
					d_nd = true;
			}
			if (d_nd || !isfinite(d_score))
				score_wins = true;
			else if (is_min)
				score_wins = (s_score < d_score);
			else
				score_wins = (s_score > d_score);

			if (!score_wins)
				continue;

			/*
			 * Snapshot source imagery while checking that at least one
			 * data band is valid so aliased destination writes cannot
			 * mutate a later source pixel into NODATA and detach the
			 * committed score from its imagery write.
			 */
			for (b = 0; b < score_b; b++)
			{
				bool v_nd = false;
				double v_val;
				if (src_views[b].isnodata)
					continue;
				v_val = rt_composite_read_value(&src_views[b], soff, &v_nd);
				if (src_nd_snaps[b])
					src_nd_snaps[b][ov_off] = v_nd ? 1 : 0;
				src_snaps[b][ov_off] = v_val;
				if (!v_nd)
					any_data_valid = true;
			}

			if (!any_data_valid)
				continue;

			if (!dst_valid_masks && dst_score_view.hasnodata &&
			    (dst_score_view.pixtype == PT_64BF
				 ? FLT_EQ(s_score, dst_score_view.nodataval)
				 : (rt_band_clamped_value_is_nodata(dst_score_view.band, s_score) != 0)))
			{
				double dst_nd = dst_score_view.nodataval;
				rt_composite_free_score_state(dst_views,
							      src_views,
							      score_b,
							      src_snaps,
							      src_nd_snaps,
							      win_mask,
							      win_scores,
							      win_alphas,
							      dist2);
				rterror_func(
				    "rt_raster_composite",
				    "Winning score %g collides with destination score band NODATA value %g",
				    s_score,
				    dst_nd);
				return false;
			}

			win_mask[soff] = 1;
			win_scores[ov_off] = s_score;
			if (win_alphas)
				win_alphas[ov_off] = a_norm;
			any_win = true;
		}
	}

	if (!any_win)
	{
		rt_composite_free_score_state(dst_views,
					      src_views,
					      score_b,
					      src_snaps,
					      src_nd_snaps,
					      win_mask,
					      win_scores,
					      win_alphas,
					      dist2);
		return true;
	}

	if (use_edt)
	{
		if (!rt_composite_compute_edt_2d(win_mask,
						 dst_views,
						 dst_valid_masks,
						 score_b,
						 dst_any_data_has_nodata,
						 &dst_score_view,
						 dst_w,
						 dst_h,
						 dx,
						 dy,
						 src_w,
						 src_h,
						 &dist2))
		{
			rt_composite_free_score_state(dst_views,
						      src_views,
						      score_b,
						      src_snaps,
						      src_nd_snaps,
						      win_mask,
						      win_scores,
						      win_alphas,
						      dist2);
			return false;
		}
	}

	/*
	 * For the unmasked public wrapper (dst_valid_masks == NULL), validate
	 * the exact post-blend imagery values against each destination band's
	 * declared NODATA sentinel before mutating any destination pixel so
	 * neither raw nor blended results silently disappear into NODATA.
	 */
	if (!dst_valid_masks)
	{
		for (sy = sy_min; sy < sy_max; sy++)
		{
			int64_t drow_y = dy + sy;
			size_t srow_off = (size_t)sy * src_w;
			size_t drow_off = (size_t)drow_y * dst_w;
			size_t ov_row_off = (size_t)(sy - sy_min) * ov_w;
			const double *dt_row = dist2 ? (dist2 + (size_t)(sy + 1) * dt_stride + 1) : NULL;

			LW_ON_INTERRUPT({
				rt_composite_free_score_state(dst_views,
							      src_views,
							      score_b,
							      src_snaps,
							      src_nd_snaps,
							      win_mask,
							      win_scores,
							      win_alphas,
							      dist2);
				return false;
			});

			for (sx = sx_min; sx < sx_max; sx++)
			{
				size_t soff = srow_off + (size_t)sx;
				size_t doff = drow_off + (size_t)(dx + sx);
				size_t ov_off = ov_row_off + (size_t)(sx - sx_min);
				double alpha = opacity;

				if (!win_mask[soff])
					continue;
				if (win_alphas)
					alpha *= win_alphas[ov_off];
				if (dt_row)
					alpha *= rt_composite_feather_weight(dt_row[sx], feather);
				alpha = rt_composite_clamp01(alpha);
				if (alpha <= 0.0)
					continue;

				for (b = 0; b < score_b; b++)
				{
					double s_val;
					double out_val;
					double check_val;
					if (src_views[b].isnodata || !dst_views[b].hasnodata)
						continue;
					if (src_nd_snaps[b] && src_nd_snaps[b][ov_off])
						continue;
					s_val = src_snaps[b][ov_off];
					if (alpha >= 1.0)
						out_val = s_val;
					else
					{
						bool d_nd = false;
						double d_val = rt_composite_read_value(&dst_views[b], doff, &d_nd);
						if (d_nd)
							out_val = s_val;
						else
							out_val = rt_composite_blend_pixel(RT_BLEND_OVER,
											   d_val,
											   s_val,
											   alpha,
											   dst_views[b].scale,
											   src_views[b].scale);
					}
					check_val =
					    (dst_views[b].is_int && isfinite(out_val)) ? round(out_val) : out_val;
					if (dst_views[b].pixtype != PT_64BF &&
					    fabs(out_val - dst_views[b].nodataval) > 1e-12 &&
					    rt_band_clamped_value_is_nodata(dst_views[b].band, check_val) != 0)
					{
						double corrected = check_val;
						bool was_corrected = false;
						if (rt_band_corrected_clamped_value(
							dst_views[b].band, out_val, &corrected, &was_corrected) &&
						    was_corrected)
							check_val = corrected;
					}
					if (dst_views[b].pixtype == PT_16BF)
						check_val = rt_util_float16_to_float(
						    rt_util_float_to_float16(rt_util_clamp_to_16F(check_val)));
					else if (dst_views[b].pixtype == PT_32BF)
						check_val = (double)rt_util_clamp_to_32F(check_val);
					if (dst_views[b].pixtype == PT_64BF
						? FLT_EQ(check_val, dst_views[b].nodataval)
						: (rt_band_clamped_value_is_nodata(dst_views[b].band, check_val) != 0))
					{
						double dst_nd = dst_views[b].nodataval;
						uint16_t bad_band = (uint16_t)(b + 1);
						rt_composite_free_score_state(dst_views,
									      src_views,
									      score_b,
									      src_snaps,
									      src_nd_snaps,
									      win_mask,
									      win_scores,
									      win_alphas,
									      dist2);
						rterror_func(
						    "rt_raster_composite",
						    "Winning pixel value %g in band %u collides with destination band NODATA value %g",
						    check_val,
						    (unsigned)bad_band,
						    dst_nd);
						return false;
					}
				}
			}
		}
	}

	/*
	 * Composite data bands [0, score_b) only; the trailing score band is
	 * excluded here so it is never alpha-blended with dst's score metric.
	 */
	for (b = 0; b < score_b; b++)
	{
		bool ok = rt_composite_band_pair(&dst_views[b],
						 dst_valid_masks ? dst_valid_masks[b] : NULL,
						 &src_views[b],
						 src_snaps[b],
						 src_nd_snaps[b],
						 alpha_view,
						 win_alphas,
						 dist2,
						 win_mask,
						 dst_w,
						 src_w,
						 dx,
						 dy,
						 sx_min,
						 sx_max,
						 sy_min,
						 sy_max,
						 RT_BLEND_OVER,
						 opacity,
						 feather);
		if (!ok)
		{
			rt_composite_free_score_state(dst_views,
						      src_views,
						      score_b,
						      src_snaps,
						      src_nd_snaps,
						      win_mask,
						      win_scores,
						      win_alphas,
						      dist2);
			return false;
		}
	}

	/*
	 * Write the exact winning score into band score_b last, after all data
	 * bands have finished reading dst/src. Using the same alpha > 0 gate
	 * keeps score ownership consistent with the blended data footprint
	 * while preserving unblended score precision for subsequent layers.
	 */
	for (sy = sy_min; sy < sy_max; sy++)
	{
		int64_t drow_y = dy + sy;
		size_t srow_off = (size_t)sy * src_w;
		size_t drow_off = (size_t)drow_y * dst_w;
		size_t ov_row_off = (size_t)(sy - sy_min) * ov_w;
		const double *dt_row = dist2 ? (dist2 + (size_t)(sy + 1) * dt_stride + 1) : NULL;

		LW_ON_INTERRUPT({
			rt_composite_free_score_state(dst_views,
						      src_views,
						      score_b,
						      src_snaps,
						      src_nd_snaps,
						      win_mask,
						      win_scores,
						      win_alphas,
						      dist2);
			return false;
		});

		for (sx = sx_min; sx < sx_max; sx++)
		{
			size_t soff = srow_off + (size_t)sx;
			size_t doff = drow_off + (size_t)(dx + sx);
			size_t ov_off = ov_row_off + (size_t)(sx - sx_min);
			double s_score;
			double alpha = opacity;

			if (!win_mask[soff])
				continue;

			s_score = win_scores[ov_off];
			if (win_alphas)
				alpha *= win_alphas[ov_off];

			if (dt_row)
				alpha *= rt_composite_feather_weight(dt_row[sx], feather);

			alpha = rt_composite_clamp01(alpha);
			if (alpha <= 0.0)
				continue;

			if (dst_score_view.isnodata)
			{
				if (!dst_valid_masks && dst_score_view.hasnodata &&
				    rt_band_get_isnodata_flag(dst_score_view.band))
					rt_band_init_value(dst_score_view.band, dst_score_view.nodataval);
				dst_score_view.isnodata = false;
				rt_band_set_isnodata_flag(dst_score_view.band, 0);
			}

			rt_composite_write_value_ex(&dst_score_view, doff, s_score, dst_valid_masks != NULL);
			if (dst_valid_masks)
				dst_valid_masks[score_b][doff] = 1;
			wrote_score = true;
		}
	}

	if (wrote_score)
		rt_band_set_isnodata_flag(dst_score_view.band, 0);

	rt_composite_free_score_state(
	    dst_views, src_views, score_b, src_snaps, src_nd_snaps, win_mask, win_scores, win_alphas, dist2);
	return true;
}

bool
rt_raster_composite_masked(rt_raster dst,
			   rt_raster src,
			   rt_blend_mode mode,
			   double opacity,
			   double feather,
			   uint8_t *const *dst_valid_masks)
{
	bool is_noop = false;
	bool is_score_mode = false;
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

	if (mode < RT_BLEND_OVER || mode > RT_BLEND_MAX_BAND)
	{
		rterror_func("rt_raster_composite", "Invalid blend mode %d", (int)mode);
		return false;
	}

	is_score_mode = (mode == RT_BLEND_MIN_BAND || mode == RT_BLEND_MAX_BAND);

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

	/*
	 * Quality-guided seam modes reserve the trailing band for the per-pixel
	 * score, so a 1-band input has no data band left to composite and must
	 * be rejected before indexing score_b = dst_nb - 1.
	 */
	if (is_score_mode && (dst_nb < 2 || src_nb < 2))
	{
		rterror_func("rt_raster_composite",
			     "Blend mode '%s' requires at least 2 bands (data band(s) and score band)",
			     mode == RT_BLEND_MIN_BAND ? "min_band" : "max_band");
		return false;
	}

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

	if (is_score_mode)
		return rt_composite_score_layers(dst,
						 src,
						 dst_valid_masks,
						 mode == RT_BLEND_MIN_BAND,
						 has_alpha ? &alpha_view : NULL,
						 dst_w,
						 dst_h,
						 src_w,
						 src_h,
						 dst_nb,
						 dx,
						 dy,
						 sx_min,
						 sx_max,
						 sy_min,
						 sy_max,
						 opacity,
						 feather);

	{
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
			if (mask_bytes > RT_MAX_ALLOC_SIZE)
			{
				rterror("rt_raster_composite: Feathering mask size exceeds maximum allocation size");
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
						if (!rt_composite_compute_edt_2d(cur_mask,
										 NULL,
										 NULL,
										 0,
										 false,
										 NULL,
										 dst_w,
										 dst_h,
										 dx,
										 dy,
										 src_w,
										 src_h,
										 &dist2))
						{
							rt_composite_free_feather_state(cur_mask, prev_mask, dist2);
							return false;
						}
						/* Keep the mask paired with dist2. Refill the old buffer next. */
						{
							uint8_t *tmp = prev_mask;
							prev_mask = cur_mask;
							cur_mask = tmp;
						}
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
						    dst_valid_masks ? dst_valid_masks[b] : NULL,
						    &src_view,
						    NULL,
						    NULL,
						    has_alpha ? &alpha_view : NULL,
						    NULL,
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
	}

	rt_composite_free_feather_state(cur_mask, prev_mask, dist2);
	return true;
}

bool
rt_raster_composite(rt_raster dst, rt_raster src, rt_blend_mode mode, double opacity, double feather)
{ return rt_raster_composite_masked(dst, src, mode, opacity, feather, NULL); }

static bool
rt_composite_pick_promoted_float_nodata(const rt_composite_band_view *view,
					const uint8_t *valid_mask,
					size_t ncells,
					double *nodata_out)
{
	bool has_nan = false;
	double cand = -DBL_MAX;

	for (size_t i = 0; i < ncells; i++)
	{
		bool dummy = false;
		double v;
		if ((i & 0xffff) == 0)
			LW_ON_INTERRUPT(return false);
		if (!valid_mask[i])
			continue;
		v = rt_composite_read_value(view, i, &dummy);
		if (isnan(v))
		{
			has_nan = true;
			break;
		}
	}
	if (!has_nan)
	{
		*nodata_out = NAN;
		return true;
	}

	for (uint64_t k = 0; cand < 0.0 && isfinite(cand); k++, cand = nextafter(cand, 0.0))
	{
		bool used = false;
		if ((k & 0xffff) == 0)
			LW_ON_INTERRUPT(return false);
		for (size_t i = 0; i < ncells; i++)
		{
			bool dummy = false;
			double v;
			if ((i & 0xffff) == 0)
				LW_ON_INTERRUPT(return false);
			if (!valid_mask[i])
				continue;
			v = rt_composite_read_value(view, i, &dummy);
			if (FLT_EQ(v, cand))
			{
				used = true;
				break;
			}
		}
		if (!used)
		{
			*nodata_out = cand;
			return true;
		}
	}
	rterror("rt_raster_composite: Could not select collision-free promoted NODATA value");
	return false;
}

static void
rt_composite_free_finalize_plan(rt_pixtype *plan_pts,
				double *plan_nd,
				int *plan_has_nd,
				bool *plan_all_nd,
				bool *plan_any_gap)
{
	if (plan_pts)
		rtdealloc(plan_pts);
	if (plan_nd)
		rtdealloc(plan_nd);
	if (plan_has_nd)
		rtdealloc(plan_has_nd);
	if (plan_all_nd)
		rtdealloc(plan_all_nd);
	if (plan_any_gap)
		rtdealloc(plan_any_gap);
}

bool
rt_raster_composite_finalize_masked(rt_raster rast, uint8_t *const *valid_masks, rt_raster *out_rast)
{
	uint16_t w;
	uint16_t h;
	uint16_t nb;
	size_t ncells;
	bool need_clone = false;
	rt_pixtype *plan_pts = NULL;
	double *plan_nd = NULL;
	int *plan_has_nd = NULL;
	bool *plan_all_nd = NULL;
	bool *plan_any_gap = NULL;
	rt_raster out = NULL;
	double gt[6] = {0.0};

	if (!rast || !valid_masks || !out_rast)
		return false;

	*out_rast = rast;
	w = rt_raster_get_width(rast);
	h = rt_raster_get_height(rast);
	nb = rt_raster_get_num_bands(rast);
	ncells = (size_t)w * (size_t)h;
	if (nb == 0 || ncells == 0)
		return true;

	plan_pts = rtalloc(sizeof(rt_pixtype) * nb);
	plan_nd = rtalloc(sizeof(double) * nb);
	plan_has_nd = rtalloc(sizeof(int) * nb);
	plan_all_nd = rtalloc(sizeof(bool) * nb);
	plan_any_gap = rtalloc(sizeof(bool) * nb);
	if (!plan_pts || !plan_nd || !plan_has_nd || !plan_all_nd || !plan_any_gap)
	{
		if (plan_pts)
			rtdealloc(plan_pts);
		if (plan_nd)
			rtdealloc(plan_nd);
		if (plan_has_nd)
			rtdealloc(plan_has_nd);
		if (plan_all_nd)
			rtdealloc(plan_all_nd);
		if (plan_any_gap)
			rtdealloc(plan_any_gap);
		rterror("rt_raster_composite: Out of memory planning finalized raster");
		return false;
	}

	for (uint16_t b = 0; b < nb; b++)
	{
		rt_band band = rt_raster_get_band(rast, b);
		rt_composite_band_view view;
		bool any_valid = false;
		bool any_gap = false;
		bool any_collision = false;

		if (!rt_composite_init_band_view(band, true, &view))
		{
			rtdealloc(plan_pts);
			rtdealloc(plan_nd);
			rtdealloc(plan_has_nd);
			rtdealloc(plan_all_nd);
			rtdealloc(plan_any_gap);
			return false;
		}

		plan_pts[b] = view.pixtype;
		plan_has_nd[b] = view.hasnodata ? 1 : 0;
		plan_nd[b] = view.hasnodata ? view.nodataval : 0.0;

		for (size_t i = 0; i < ncells; i++)
		{
			if ((i & 0xffff) == 0)
				LW_ON_INTERRUPT({
					rtdealloc(plan_pts);
					rtdealloc(plan_nd);
					rtdealloc(plan_has_nd);
					rtdealloc(plan_all_nd);
					rtdealloc(plan_any_gap);
					return false;
				});
			if (valid_masks[b][i])
			{
				any_valid = true;
				if (view.hasnodata && !any_collision)
				{
					bool dummy = false;
					double v = rt_composite_read_value(&view, i, &dummy);
					if (view.pixtype == PT_64BF
						? FLT_EQ(v, view.nodataval)
						: (rt_band_clamped_value_is_nodata(band, v) != 0))
						any_collision = true;
				}
			}
			else
			{
				any_gap = true;
			}
		}

		plan_all_nd[b] = !any_valid;
		plan_any_gap[b] = any_gap;

		if (!any_valid)
		{
			if (!view.hasnodata)
			{
				plan_has_nd[b] = 1;
				plan_nd[b] = rt_pixtype_get_min_value(view.pixtype);
				need_clone = true;
			}
		}
		else if (!any_gap)
		{
			if (any_collision)
			{
				plan_has_nd[b] = 0;
				plan_nd[b] = 0.0;
				need_clone = true;
			}
		}
		else if (!view.hasnodata || any_collision)
		{
			double marker = 0.0;
			bool exhausted = false;
			plan_has_nd[b] = 1;
			if (rt_band_find_masked_nodata_checked(band, valid_masks[b], &marker, &exhausted))
			{
				plan_nd[b] = marker;
			}
			else if (!exhausted)
			{
				rt_composite_free_finalize_plan(
				    plan_pts, plan_nd, plan_has_nd, plan_all_nd, plan_any_gap);
				return false;
			}
			else
			{
				plan_pts[b] = rt_composite_promoted_pixtype(view.pixtype);
				if (plan_pts[b] == PT_64BF)
				{
					if (!rt_composite_pick_promoted_float_nodata(
						&view, valid_masks[b], ncells, &plan_nd[b]))
					{
						rt_composite_free_finalize_plan(
						    plan_pts, plan_nd, plan_has_nd, plan_all_nd, plan_any_gap);
						return false;
					}
				}
				else
				{
					plan_nd[b] = rt_pixtype_get_min_value(plan_pts[b]);
				}
			}
			need_clone = true;
		}
	}

	if (!need_clone)
	{
		for (uint16_t b = 0; b < nb; b++)
		{
			rt_band band = rt_raster_get_band(rast, b);
			rt_composite_band_view view;
			if (!rt_composite_init_band_view(band, true, &view))
			{
				rtdealloc(plan_pts);
				rtdealloc(plan_nd);
				rtdealloc(plan_has_nd);
				rtdealloc(plan_all_nd);
				rtdealloc(plan_any_gap);
				return false;
			}
			if (plan_all_nd[b])
			{
				rt_band_init_value(band, plan_nd[b]);
				rt_band_set_isnodata_flag(band, 1);
			}
			else
			{
				if (plan_any_gap[b])
				{
					for (size_t i = 0; i < ncells; i++)
					{
						if (!valid_masks[b][i])
							rt_composite_write_value_ex(&view, i, plan_nd[b], true);
					}
				}
				rt_band_set_isnodata_flag(band, 0);
			}
		}
		rtdealloc(plan_pts);
		rtdealloc(plan_nd);
		rtdealloc(plan_has_nd);
		rtdealloc(plan_all_nd);
		rtdealloc(plan_any_gap);
		return true;
	}

	if (!rt_composite_check_serialized_size(w, h, nb, plan_pts))
	{
		rtdealloc(plan_pts);
		rtdealloc(plan_nd);
		rtdealloc(plan_has_nd);
		rtdealloc(plan_all_nd);
		rtdealloc(plan_any_gap);
		return false;
	}

	out = rt_raster_new(w, h);
	if (!out)
	{
		rtdealloc(plan_pts);
		rtdealloc(plan_nd);
		rtdealloc(plan_has_nd);
		rtdealloc(plan_all_nd);
		rtdealloc(plan_any_gap);
		rterror("rt_raster_composite: Could not allocate finalized raster");
		return false;
	}
	rt_raster_get_geotransform_matrix(rast, gt);
	rt_raster_set_srid(out, rt_raster_get_srid(rast));
	rt_raster_set_geotransform_matrix(out, gt);

	for (uint16_t b = 0; b < nb; b++)
	{
		rt_band src_band = rt_raster_get_band(rast, b);
		rt_band dst_band = NULL;
		rt_composite_band_view src_view;
		rt_composite_band_view dst_view;

		if (rt_raster_generate_new_band(out, plan_pts[b], plan_nd[b], (uint32_t)plan_has_nd[b], plan_nd[b], b) <
		    0)
		{
			rt_raster_destroy_with_bands(out);
			rtdealloc(plan_pts);
			rtdealloc(plan_nd);
			rtdealloc(plan_has_nd);
			rtdealloc(plan_all_nd);
			rtdealloc(plan_any_gap);
			rterror("rt_raster_composite: Could not allocate finalized raster band");
			return false;
		}
		dst_band = rt_raster_get_band(out, b);
		if (plan_all_nd[b])
		{
			rt_band_set_isnodata_flag(dst_band, 1);
			continue;
		}
		if (!rt_composite_init_band_view(src_band, false, &src_view) ||
		    !rt_composite_init_band_view(dst_band, true, &dst_view))
		{
			rt_raster_destroy_with_bands(out);
			rtdealloc(plan_pts);
			rtdealloc(plan_nd);
			rtdealloc(plan_has_nd);
			rtdealloc(plan_all_nd);
			rtdealloc(plan_any_gap);
			return false;
		}
		{
			int copy_bytes = rt_pixtype_size_for(__func__, src_view.pixtype);
			for (size_t i = 0; i < ncells; i++)
			{
				if ((i & 0xffff) == 0)
					LW_ON_INTERRUPT({
						rt_raster_destroy_with_bands(out);
						rt_composite_free_finalize_plan(
						    plan_pts, plan_nd, plan_has_nd, plan_all_nd, plan_any_gap);
						return false;
					});
				if (valid_masks[b][i])
				{
					if (src_view.cdata && src_view.pixtype == dst_view.pixtype && copy_bytes >= 1)
					{
						/* Preserve exact raw bits (e.g. +Inf/-Inf/NaN in 16BF/32BF) without clamping. */
						memcpy(dst_view.mdata + i * (size_t)copy_bytes,
						       src_view.cdata + i * (size_t)copy_bytes,
						       (size_t)copy_bytes);
					}
					else
					{
						bool dummy = false;
						double v = rt_composite_read_value(&src_view, i, &dummy);
						rt_composite_write_value_ex(&dst_view, i, v, true);
					}
				}
				else
				{
					rt_composite_write_value_ex(&dst_view, i, plan_nd[b], true);
				}
			}
		}
		rt_band_set_isnodata_flag(dst_band, 0);
	}

	rtdealloc(plan_pts);
	rtdealloc(plan_nd);
	rtdealloc(plan_has_nd);
	rtdealloc(plan_all_nd);
	rtdealloc(plan_any_gap);
	*out_rast = out;
	return true;
}

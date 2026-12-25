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
#include <string.h>

#include "librtcore.h"
#include "librtcore_internal.h"

#define DQ_SCALE 65536LL
#define DQ_HALF_SCALE 32768LL
#define DQ_R_LIMIT 32640 /* 255 / 512 * 65536 */

#define DQ_LINK_L (1U << 0)
#define DQ_LINK_R (1U << 1)
#define DQ_LINK_U (1U << 2)
#define DQ_LINK_D (1U << 3)
#define DQ_VALID (1U << 4)
#define DQ_PINNED (1U << 5)
#define DQ_VISITED (1U << 6)

typedef struct {
	const void *data;
	rt_pixtype pt;
	bool hasnodata;
	bool isnodata;
	double nodata;
} dq_band_view;

typedef struct {
	uint8_t *flags;
	int16_t *r;
	uint32_t *dist_lo;
	uint32_t *dist_hi;
	uint32_t *queue;
} dq_workspace;

static inline int64_t
_dq_round_div(int64_t num, int64_t den)
{
	if (num >= 0)
		return (num + den / 2) / den;
	return -((-num + den / 2) / den);
}

static inline int16_t
_dq_clamp_r(int64_t v)
{
	if (v < -DQ_R_LIMIT)
		return (int16_t)(-DQ_R_LIMIT);
	if (v > DQ_R_LIMIT)
		return (int16_t)DQ_R_LIMIT;
	return (int16_t)v;
}

static inline int32_t
_dq_read_q(const dq_band_view *v, uint32_t idx)
{
	switch (v->pt)
	{
	case PT_8BUI:
		return (int32_t)((const uint8_t *)v->data)[idx];
	case PT_16BSI:
		return (int32_t)((const int16_t *)v->data)[idx];
	case PT_16BUI:
		return (int32_t)((const uint16_t *)v->data)[idx];
	default:
		return 0;
	}
}

static inline bool
_dq_is_valid(const dq_band_view *v, uint32_t idx)
{
	if (v->isnodata)
		return false;
	if (!v->hasnodata)
		return true;
	/* Exact stored-sentinel comparison: uint8_t, int16_t, uint16_t are exact in double. */
	return (double)_dq_read_q(v, idx) != v->nodata;
}

static void
_dq_view_init(rt_band band, dq_band_view *v)
{
	double nd = 0.0;

	v->pt = rt_band_get_pixtype(band);
	v->isnodata = rt_band_get_isnodata_flag(band) != 0;
	v->hasnodata = rt_band_get_hasnodata_flag(band) != 0;
	v->data = rt_band_get_data(band);
	v->nodata = 0.0;
	if (v->hasnodata && rt_band_get_nodata(band, &nd))
		v->nodata = nd;
	else
		v->hasnodata = false;
}

static void
_dq_workspace_free(dq_workspace *ws)
{
	if (ws->queue)
		rtdealloc(ws->queue);
	if (ws->dist_hi)
		rtdealloc(ws->dist_hi);
	if (ws->dist_lo)
		rtdealloc(ws->dist_lo);
	if (ws->r)
		rtdealloc(ws->r);
	if (ws->flags)
		rtdealloc(ws->flags);
	memset(ws, 0, sizeof(*ws));
}

static bool
_dq_workspace_alloc(dq_workspace *ws, uint16_t width, uint16_t height)
{
	size_t ncells = (size_t)width * height;
	size_t b_u8 = 0, b_i16 = 0, b_u32 = 0;

	memset(ws, 0, sizeof(*ws));
	if (ncells > RT_MAX_ALLOC_SIZE / 15U || ncells > (size_t)UINT32_MAX)
	{
		rterror_func("rt_raster_dequantize", "Raster is too large to dequantize");
		return false;
	}
	if (!rt_band_data_size("rt_raster_dequantize", width, height, (int)sizeof(uint8_t), RT_MAX_ALLOC_SIZE, &b_u8) ||
	    !rt_band_data_size(
		"rt_raster_dequantize", width, height, (int)sizeof(int16_t), RT_MAX_ALLOC_SIZE, &b_i16) ||
	    !rt_band_data_size("rt_raster_dequantize", width, height, (int)sizeof(uint32_t), RT_MAX_ALLOC_SIZE, &b_u32))
		return false;

	ws->flags = rtalloc(b_u8);
	ws->r = rtalloc(b_i16);
	ws->dist_lo = rtalloc(b_u32);
	ws->dist_hi = rtalloc(b_u32);
	ws->queue = rtalloc(b_u32);
	if (!ws->flags || !ws->r || !ws->dist_lo || !ws->dist_hi || !ws->queue)
	{
		_dq_workspace_free(ws);
		rterror_func("rt_raster_dequantize", "Out of memory allocating workspace");
		return false;
	}
	return true;
}

static bool
_dq_validate_types(const dq_band_view *bands, uint16_t nbands, rt_pixtype output_type, uint16_t *nch_out)
{
	uint16_t c;

	if (output_type != PT_32BF && output_type != PT_16BUI)
	{
		rterror_func("rt_raster_dequantize", "Output pixel type must be 32BF or 16BUI");
		return false;
	}

	if (nbands == 1)
	{
		if (output_type == PT_32BF)
		{
			if (bands[0].pt != PT_8BUI && bands[0].pt != PT_16BSI && bands[0].pt != PT_16BUI)
			{
				rterror_func("rt_raster_dequantize",
					     "Single-band 32BF output supports only 8BUI, 16BSI, or 16BUI input");
				return false;
			}
		}
		else if (bands[0].pt != PT_8BUI)
		{
			rterror_func("rt_raster_dequantize", "16BUI output supports only 8BUI input");
			return false;
		}
		*nch_out = 1;
		return true;
	}

	if (nbands == 3 || nbands == 4)
	{
		rt_pixtype in_pt = bands[0].pt;

		if (output_type == PT_32BF)
		{
			if (in_pt != PT_8BUI && in_pt != PT_16BUI)
			{
				rterror_func("rt_raster_dequantize",
					     "Multi-band RGB/RGBA 32BF output supports only 8BUI or 16BUI input");
				return false;
			}
		}
		else if (in_pt != PT_8BUI)
		{
			rterror_func("rt_raster_dequantize",
				     "Multi-band RGB/RGBA 16BUI output requires all bands to be 8BUI");
			return false;
		}
		for (c = 1; c < nbands; c++)
		{
			if (bands[c].pt != in_pt)
			{
				rterror_func(
				    "rt_raster_dequantize",
				    "Multi-band RGB/RGBA dequantization requires all bands to share the same pixel type");
				return false;
			}
		}
		*nch_out = 3;
		return true;
	}

	rterror_func("rt_raster_dequantize", "Input raster must have 1 band, or 3 (RGB) / 4 (RGBA) bands");
	return false;
}

static bool
_dq_validate_protect(rt_raster src, rt_raster protect)
{
	double gt_src[6], gt_prot[6];
	uint16_t pw, ph;
	rt_band pband;
	int k;

	if (rt_raster_get_num_bands(protect) != 1)
	{
		rterror_func("rt_raster_dequantize", "Protect raster must have exactly 1 band");
		return false;
	}
	pband = rt_raster_get_band(protect, 0);
	if (!pband)
	{
		rterror_func("rt_raster_dequantize", "Protect raster band is missing");
		return false;
	}
	if (rt_band_is_offline(pband))
	{
		rterror_func("rt_raster_dequantize", "Out-db protect bands are not supported");
		return false;
	}
	pw = rt_raster_get_width(protect);
	ph = rt_raster_get_height(protect);
	if (pw != rt_raster_get_width(src) || ph != rt_raster_get_height(src))
	{
		rterror_func("rt_raster_dequantize", "Protect raster dimensions must match input raster");
		return false;
	}
	if (rt_raster_get_srid(protect) != rt_raster_get_srid(src))
	{
		rterror_func("rt_raster_dequantize", "Protect raster SRID must match input raster");
		return false;
	}
	rt_raster_get_geotransform_matrix(src, gt_src);
	rt_raster_get_geotransform_matrix(protect, gt_prot);
	for (k = 0; k < 6; k++)
	{
		if (gt_src[k] != gt_prot[k])
		{
			rterror_func("rt_raster_dequantize",
				     "Protect raster geotransform must exactly match input raster");
			return false;
		}
	}
	return true;
}

static bool
_dq_apply_protect(rt_band pband, uint16_t width, uint16_t height, uint8_t *flags)
{
	rt_pixtype pt;
	bool hasnodata;
	double nd = 0.0;
	const void *data;
	uint16_t y, x;
	uint32_t idx;

	pt = rt_band_get_pixtype(pband);
	hasnodata = rt_band_get_hasnodata_flag(pband) != 0;
	if (hasnodata && !rt_band_get_nodata(pband, &nd))
		hasnodata = false;
	data = rt_band_get_data(pband);

	/* For floating-point protect bands, bypass the cached band->isnodata flag because
	 * rt_band_set_pixel uses FLT_EQ when deciding whether to clear it (e.g. 16BF 2^-24 vs 0). */
	if (data && (pt == PT_16BF || pt == PT_32BF || pt == PT_64BF))
	{
		uint32_t ncells = (uint32_t)((size_t)width * height);

		for (idx = 0; idx < ncells; idx++)
		{
			double v = 0.0;
			bool missing;

			if ((idx & 65535U) == 0)
				LW_ON_INTERRUPT(return false);

			if (pt == PT_16BF)
				v = (double)rt_util_float16_to_float(((const uint16_t *)data)[idx]);
			else if (pt == PT_32BF)
				v = (double)((const float *)data)[idx];
			else
				v = ((const double *)data)[idx];

			missing = hasnodata && ((isnan(nd) && isnan(v)) || v == nd);
			if (!missing && v != 0.0)
				flags[idx] |= DQ_PINNED;
		}
		return true;
	}

	if (rt_band_get_isnodata_flag(pband))
		return true;

	for (y = 0; y < height; y++)
	{
		LW_ON_INTERRUPT(return false);
		for (x = 0; x < width; x++)
		{
			double v = 0.0;
			bool missing;

			if (!rt_band_get_pixel(pband, (int)x, (int)y, &v, NULL))
			{
				rterror_func("rt_raster_dequantize", "Failed to read protect raster pixel");
				return false;
			}
			missing = hasnodata && ((isnan(nd) && isnan(v)) || v == nd);
			if (!missing && v != 0.0)
			{
				idx = (uint32_t)((size_t)y * width + x);
				flags[idx] |= DQ_PINNED;
			}
		}
	}
	return true;
}

static bool
_dq_edge_allowed(const dq_band_view *bands, uint16_t nch, uint32_t i, uint32_t j)
{
	uint16_t c;

	for (c = 0; c < nch; c++)
	{
		int32_t d = _dq_read_q(&bands[c], j) - _dq_read_q(&bands[c], i);
		if (d < -1 || d > 1)
			return false;
	}
	return true;
}

static bool
_dq_build_graph(const dq_band_view *bands,
		uint16_t nbands,
		uint16_t nch,
		uint16_t width,
		uint16_t height,
		uint8_t *flags)
{
	size_t ncells = (size_t)width * height;
	uint32_t i, j;
	uint16_t y, x, c;

	memset(flags, 0, ncells);

	for (i = 0; i < (uint32_t)ncells; i++)
	{
		bool ok = true;

		if ((i & 65535U) == 0)
			LW_ON_INTERRUPT(return false);

		/* Include alpha NODATA (when present) as a hard barrier; edge jump gating uses nch (RGB only). */
		for (c = 0; c < nbands; c++)
		{
			if (!_dq_is_valid(&bands[c], i))
			{
				ok = false;
				break;
			}
		}
		if (ok)
			flags[i] = DQ_VALID;
	}

	for (y = 0; y < height; y++)
	{
		uint32_t row = (uint32_t)y * width;

		LW_ON_INTERRUPT(return false);
		for (x = 0; x < width; x++)
		{
			i = row + x;
			if (!(flags[i] & DQ_VALID))
				continue;

			if (x + 1 < width)
			{
				j = i + 1;
				if (flags[j] & DQ_VALID)
				{
					if (_dq_edge_allowed(bands, nch, i, j))
					{
						flags[i] |= DQ_LINK_R;
						flags[j] |= DQ_LINK_L;
					}
					else
					{
						flags[i] |= DQ_PINNED;
						flags[j] |= DQ_PINNED;
					}
				}
			}

			if (y + 1 < height)
			{
				j = i + width;
				if (flags[j] & DQ_VALID)
				{
					if (_dq_edge_allowed(bands, nch, i, j))
					{
						flags[i] |= DQ_LINK_D;
						flags[j] |= DQ_LINK_U;
					}
					else
					{
						flags[i] |= DQ_PINNED;
						flags[j] |= DQ_PINNED;
					}
				}
			}
		}
	}

	return true;
}

static bool
_dq_bfs_distance(const dq_band_view *band,
		 uint16_t width,
		 size_t ncells,
		 const uint8_t *flags,
		 int32_t step,
		 uint32_t *dist,
		 uint32_t *queue)
{
	uint32_t head = 0, tail = 0;
	uint32_t i;

	memset(dist, 0, ncells * sizeof(uint32_t));

	for (i = 0; i < (uint32_t)ncells; i++)
	{
		uint8_t f;
		int32_t target;
		bool seed = false;

		if ((i & 65535U) == 0)
			LW_ON_INTERRUPT(return false);

		f = flags[i];
		if ((f & (DQ_VALID | DQ_PINNED)) != DQ_VALID)
			continue;

		target = _dq_read_q(band, i) + step;
		if ((f & DQ_LINK_L) && _dq_read_q(band, i - 1) == target)
			seed = true;
		else if ((f & DQ_LINK_R) && _dq_read_q(band, i + 1) == target)
			seed = true;
		else if ((f & DQ_LINK_U) && _dq_read_q(band, i - width) == target)
			seed = true;
		else if ((f & DQ_LINK_D) && _dq_read_q(band, i + width) == target)
			seed = true;

		if (seed)
		{
			dist[i] = 1U;
			queue[tail++] = i;
		}
	}

	while (head < tail)
	{
		uint8_t f;
		int32_t qi;
		uint32_t next_d;

		if ((head & 65535U) == 0)
			LW_ON_INTERRUPT(return false);

		i = queue[head++];
		f = flags[i];
		qi = _dq_read_q(band, i);
		next_d = dist[i] + 1U;

		if (f & DQ_LINK_L)
		{
			uint32_t j = i - 1;
			if ((flags[j] & (DQ_VALID | DQ_PINNED)) == DQ_VALID && dist[j] == 0 &&
			    _dq_read_q(band, j) == qi)
			{
				dist[j] = next_d;
				queue[tail++] = j;
			}
		}
		if (f & DQ_LINK_R)
		{
			uint32_t j = i + 1;
			if ((flags[j] & (DQ_VALID | DQ_PINNED)) == DQ_VALID && dist[j] == 0 &&
			    _dq_read_q(band, j) == qi)
			{
				dist[j] = next_d;
				queue[tail++] = j;
			}
		}
		if (f & DQ_LINK_U)
		{
			uint32_t j = i - width;
			if ((flags[j] & (DQ_VALID | DQ_PINNED)) == DQ_VALID && dist[j] == 0 &&
			    _dq_read_q(band, j) == qi)
			{
				dist[j] = next_d;
				queue[tail++] = j;
			}
		}
		if (f & DQ_LINK_D)
		{
			uint32_t j = i + width;
			if ((flags[j] & (DQ_VALID | DQ_PINNED)) == DQ_VALID && dist[j] == 0 &&
			    _dq_read_q(band, j) == qi)
			{
				dist[j] = next_d;
				queue[tail++] = j;
			}
		}
	}

	return true;
}

static bool
_dq_reconstruct_band(const dq_band_view *band, uint16_t width, size_t ncells, dq_workspace *ws)
{
	uint8_t *flags = ws->flags;
	uint32_t *active = ws->dist_hi; /* Reuse dist_hi after BFS initialization. */
	int16_t *r = ws->r;
	uint32_t *dist_lo = ws->dist_lo;
	uint32_t *dist_hi = ws->dist_hi;
	uint32_t *queue = ws->queue;
	uint32_t n_active = 0;
	uint32_t i, k;
	int16_t *r_src, *r_dst;
	int pass;

	if (!_dq_bfs_distance(band, width, ncells, flags, -1, dist_lo, queue) ||
	    !_dq_bfs_distance(band, width, ncells, flags, 1, dist_hi, queue))
		return false;

	/* Initialize fractional corrections from lower/upper geodesic distances. */
	for (i = 0; i < (uint32_t)ncells; i++)
	{
		uint32_t a, b;

		if ((i & 65535U) == 0)
			LW_ON_INTERRUPT(return false);

		flags[i] &= (uint8_t)(~DQ_VISITED);
		a = dist_lo[i];
		b = dist_hi[i];
		if ((flags[i] & (DQ_VALID | DQ_PINNED)) == DQ_VALID && a > 0 && b > 0)
		{
			int64_t num = DQ_HALF_SCALE * ((int64_t)a - (int64_t)b);
			int64_t den = (int64_t)a + (int64_t)b - 1;
			r[i] = _dq_clamp_r(_dq_round_div(num, den));
		}
		else
		{
			r[i] = 0;
		}
	}

	/* Component-span guard: leave free regions spanning < 3 consecutive code levels at r = 0. */
	for (i = 0; i < (uint32_t)ncells; i++)
	{
		uint32_t head, tail;
		int32_t min_q, max_q;
		uint32_t nb[4];
		uint32_t nnb;

		if ((i & 65535U) == 0)
			LW_ON_INTERRUPT(return false);

		if ((flags[i] & (DQ_VALID | DQ_PINNED | DQ_VISITED)) != DQ_VALID)
			continue;

		head = 0;
		tail = 0;
		flags[i] |= DQ_VISITED;
		queue[tail++] = i;
		min_q = _dq_read_q(band, i);
		max_q = min_q;

		while (head < tail)
		{
			uint32_t u = queue[head++];
			uint8_t f = flags[u];
			uint32_t m;

			if ((head & 65535U) == 0)
				LW_ON_INTERRUPT(return false);

			nnb = 0;
			if (f & DQ_LINK_L)
				nb[nnb++] = u - 1;
			if (f & DQ_LINK_R)
				nb[nnb++] = u + 1;
			if (f & DQ_LINK_U)
				nb[nnb++] = u - width;
			if (f & DQ_LINK_D)
				nb[nnb++] = u + width;

			for (m = 0; m < nnb; m++)
			{
				uint32_t v = nb[m];
				int32_t qv = _dq_read_q(band, v);

				if (qv < min_q)
					min_q = qv;
				if (qv > max_q)
					max_q = qv;
				if ((flags[v] & (DQ_VALID | DQ_PINNED | DQ_VISITED)) == DQ_VALID)
				{
					flags[v] |= DQ_VISITED;
					queue[tail++] = v;
				}
			}
		}

		if (max_q - min_q < 2)
		{
			for (k = 0; k < tail; k++)
			{
				if ((k & 65535U) == 0)
					LW_ON_INTERRUPT(return false);
				r[queue[k]] = 0;
			}
		}
		else
		{
			for (k = 0; k < tail; k++)
			{
				if ((k & 65535U) == 0)
					LW_ON_INTERRUPT(return false);
				active[n_active++] = queue[k];
			}
		}
	}

	if (n_active == 0)
		return true;

	/* Reuse dist_lo (4 B/px) as the second Jacobi buffer (2 B/px). */
	r_src = r;
	r_dst = (int16_t *)dist_lo;
	memset(r_dst, 0, ncells * sizeof(int16_t));

	for (pass = 0; pass < 2; pass++)
	{
		int16_t *tmp;

		for (k = 0; k < n_active; k++)
		{
			uint32_t u = active[k];
			uint8_t f = flags[u];
			int32_t qi = _dq_read_q(band, u);
			int64_t sum = (int64_t)r_src[u];
			int64_t deg = 0;

			if ((k & 65535U) == 0)
				LW_ON_INTERRUPT(return false);

			if (f & DQ_LINK_L)
			{
				uint32_t v = u - 1;
				sum += DQ_SCALE * ((int64_t)_dq_read_q(band, v) - qi) + r_src[v];
				deg++;
			}
			if (f & DQ_LINK_R)
			{
				uint32_t v = u + 1;
				sum += DQ_SCALE * ((int64_t)_dq_read_q(band, v) - qi) + r_src[v];
				deg++;
			}
			if (f & DQ_LINK_U)
			{
				uint32_t v = u - width;
				sum += DQ_SCALE * ((int64_t)_dq_read_q(band, v) - qi) + r_src[v];
				deg++;
			}
			if (f & DQ_LINK_D)
			{
				uint32_t v = u + width;
				sum += DQ_SCALE * ((int64_t)_dq_read_q(band, v) - qi) + r_src[v];
				deg++;
			}

			r_dst[u] = _dq_clamp_r(_dq_round_div(sum, 1 + deg));
		}

		tmp = r_src;
		r_src = r_dst;
		r_dst = tmp;
	}

	return true;
}

static bool
_dq_write_band_32bf(const dq_band_view *src,
		    uint16_t width,
		    uint16_t height,
		    const int16_t *r,
		    rt_raster out_rast,
		    int band_idx)
{
	size_t ncells = (size_t)width * height;
	size_t bytes = 0;
	float *out_data;
	rt_band dst_band;
	float nd_f = 0.0f;
	uint32_t i;

	if (!rt_band_data_size("rt_raster_dequantize", width, height, (int)sizeof(float), RT_MAX_ALLOC_SIZE, &bytes))
		return false;
	out_data = rtalloc(bytes);
	if (!out_data)
	{
		rterror_func("rt_raster_dequantize", "Out of memory allocating output band");
		return false;
	}

	if (src->hasnodata && isfinite(src->nodata) && fabs(src->nodata) <= (double)FLT_MAX)
		nd_f = (float)src->nodata;

	if (src->isnodata)
	{
		for (i = 0; i < (uint32_t)ncells; i++)
		{
			if ((i & 65535U) == 0)
				LW_ON_INTERRUPT(rtdealloc(out_data); return false);
			out_data[i] = nd_f;
		}
	}
	else
	{
		for (i = 0; i < (uint32_t)ncells; i++)
		{
			int32_t qi;
			float fq, fval, lo, hi;

			if ((i & 65535U) == 0)
				LW_ON_INTERRUPT(rtdealloc(out_data); return false);

			if (!_dq_is_valid(src, i))
			{
				out_data[i] = nd_f;
				continue;
			}
			qi = _dq_read_q(src, i);
			if (r)
			{
				fq = (float)qi;
				fval = (float)((double)qi + (double)r[i] / (double)DQ_SCALE);
				/* Clamp inside (q - 0.5, q + 0.5) so float32 rounds back to q near 65535. */
				hi = fq + 0.5f;
				lo = fq - 0.5f;
				if (fval >= hi)
					fval = nextafterf(hi, fq);
				else if (fval <= lo)
					fval = nextafterf(lo, fq);
				out_data[i] = fval;
			}
			else
			{
				out_data[i] = (float)qi;
			}
		}
	}

	dst_band = rt_band_new_inline(width, height, PT_32BF, src->hasnodata, (double)nd_f, (uint8_t *)out_data);
	if (!dst_band)
	{
		rtdealloc(out_data);
		rterror_func("rt_raster_dequantize", "Could not create output band");
		return false;
	}
	rt_band_set_ownsdata_flag(dst_band, 1);
	if (src->isnodata)
		rt_band_set_isnodata_flag(dst_band, 1);
	if (rt_raster_add_band(out_rast, dst_band, band_idx) < 0)
	{
		rt_band_destroy(dst_band);
		rterror_func("rt_raster_dequantize", "Could not add output band");
		return false;
	}
	return true;
}

static bool
_dq_write_band_16bui(const dq_band_view *src,
		     uint16_t width,
		     uint16_t height,
		     const int16_t *r,
		     rt_raster out_rast,
		     int band_idx)
{
	size_t ncells = (size_t)width * height;
	size_t bytes = 0;
	uint16_t *out_data;
	rt_band dst_band;
	bool out_hasnodata = false;
	uint16_t nd_u16 = 0;
	uint32_t i;

	if (!rt_band_data_size("rt_raster_dequantize", width, height, (int)sizeof(uint16_t), RT_MAX_ALLOC_SIZE, &bytes))
		return false;
	out_data = rtalloc(bytes);
	if (!out_data)
	{
		rterror_func("rt_raster_dequantize", "Out of memory allocating output band");
		return false;
	}

	if (src->hasnodata && isfinite(src->nodata) && src->nodata >= 0.0 && src->nodata <= 255.0 &&
	    floor(src->nodata) == src->nodata)
	{
		out_hasnodata = true;
		nd_u16 = (uint16_t)(257U * (uint32_t)src->nodata);
	}
	else if (src->isnodata)
	{
		out_hasnodata = true;
		nd_u16 = 0;
	}

	if (src->isnodata)
	{
		for (i = 0; i < (uint32_t)ncells; i++)
		{
			if ((i & 65535U) == 0)
				LW_ON_INTERRUPT(rtdealloc(out_data); return false);
			out_data[i] = nd_u16;
		}
	}
	else
	{
		for (i = 0; i < (uint32_t)ncells; i++)
		{
			int32_t qi;
			int64_t v;

			if ((i & 65535U) == 0)
				LW_ON_INTERRUPT(rtdealloc(out_data); return false);

			if (!_dq_is_valid(src, i))
			{
				out_data[i] = nd_u16;
				continue;
			}
			qi = _dq_read_q(src, i);
			if (r)
			{
				v = 257LL * (int64_t)qi + _dq_round_div(257LL * (int64_t)r[i], DQ_SCALE);
				if (v < 0)
					v = 0;
				else if (v > 65535)
					v = 65535;
				out_data[i] = (uint16_t)v;
			}
			else
			{
				out_data[i] = (uint16_t)(257U * (uint32_t)qi);
			}
		}
	}

	dst_band = rt_band_new_inline(width, height, PT_16BUI, out_hasnodata, (double)nd_u16, (uint8_t *)out_data);
	if (!dst_band)
	{
		rtdealloc(out_data);
		rterror_func("rt_raster_dequantize", "Could not create output band");
		return false;
	}
	rt_band_set_ownsdata_flag(dst_band, 1);
	if (src->isnodata)
		rt_band_set_isnodata_flag(dst_band, 1);
	if (rt_raster_add_band(out_rast, dst_band, band_idx) < 0)
	{
		rt_band_destroy(dst_band);
		rterror_func("rt_raster_dequantize", "Could not add output band");
		return false;
	}
	return true;
}

rt_raster
rt_raster_dequantize(rt_raster src, rt_pixtype output_type, rt_raster protect)
{
	uint16_t width, height, nbands, nch = 0, c;
	size_t ncells;
	dq_band_view views[4];
	dq_workspace ws;
	rt_raster out_rast = NULL;
	bool ok = true;

	if (!src)
	{
		rterror_func("rt_raster_dequantize", "Input raster is NULL");
		return NULL;
	}

	width = rt_raster_get_width(src);
	height = rt_raster_get_height(src);
	nbands = rt_raster_get_num_bands(src);

	if (protect && !_dq_validate_protect(src, protect))
		return NULL;

	if (output_type != PT_32BF && output_type != PT_16BUI)
	{
		rterror_func("rt_raster_dequantize", "Output pixel type must be 32BF or 16BUI");
		return NULL;
	}

	if (nbands == 0)
	{
		if (width == 0 || height == 0)
			return rt_raster_clone(src, 0);
		rterror_func("rt_raster_dequantize", "Input raster must have at least 1 band");
		return NULL;
	}
	if (nbands > 4)
	{
		rterror_func("rt_raster_dequantize", "Input raster must have 1 band, or 3 (RGB) / 4 (RGBA) bands");
		return NULL;
	}

	for (c = 0; c < nbands; c++)
	{
		rt_band band = rt_raster_get_band(src, (int)c);
		if (!band)
		{
			rterror_func("rt_raster_dequantize", "Input raster band is missing");
			return NULL;
		}
		if (rt_band_is_offline(band))
		{
			rterror_func("rt_raster_dequantize", "Out-db raster bands are not supported");
			return NULL;
		}
		_dq_view_init(band, &views[c]);
		if (width > 0 && height > 0 && !views[c].isnodata && !views[c].data)
		{
			rterror_func("rt_raster_dequantize", "Input raster band data is missing");
			return NULL;
		}
	}

	if (!_dq_validate_types(views, nbands, output_type, &nch))
		return NULL;

	if (width == 0 || height == 0)
	{
		out_rast = rt_raster_clone(src, 0);
		if (!out_rast)
		{
			rterror_func("rt_raster_dequantize", "Could not allocate output raster");
			return NULL;
		}
		for (c = 0; c < nbands; c++)
		{
			rt_band dst_band;
			bool out_nd = false;
			double nd_val = 0.0;

			if (output_type == PT_32BF)
			{
				out_nd = views[c].hasnodata;
				nd_val = out_nd ? (double)(float)views[c].nodata : 0.0;
			}
			else if (views[c].hasnodata && isfinite(views[c].nodata) && views[c].nodata >= 0.0 &&
				 views[c].nodata <= 255.0 && floor(views[c].nodata) == views[c].nodata)
			{
				out_nd = true;
				nd_val = 257.0 * views[c].nodata;
			}
			dst_band = rt_band_new_inline(width, height, output_type, out_nd, nd_val, NULL);
			if (!dst_band || rt_raster_add_band(out_rast, dst_band, (int)c) < 0)
			{
				if (dst_band)
					rt_band_destroy(dst_band);
				rt_raster_destroy_with_bands(out_rast);
				rterror_func("rt_raster_dequantize", "Could not create empty output band");
				return NULL;
			}
		}
		return out_rast;
	}

	ncells = (size_t)width * height;
	if (!_dq_workspace_alloc(&ws, width, height))
		return NULL;

	out_rast = rt_raster_clone(src, 0);
	if (!out_rast)
	{
		_dq_workspace_free(&ws);
		rterror_func("rt_raster_dequantize", "Could not allocate output raster");
		return NULL;
	}

	ok = _dq_build_graph(views, nbands, nch, width, height, ws.flags);
	if (ok && protect)
		ok = _dq_apply_protect(rt_raster_get_band(protect, 0), width, height, ws.flags);

	for (c = 0; ok && c < nch; c++)
	{
		ok = _dq_reconstruct_band(&views[c], width, ncells, &ws);
		if (!ok)
			break;
		if (output_type == PT_32BF)
			ok = _dq_write_band_32bf(&views[c], width, height, ws.r, out_rast, (int)c);
		else
			ok = _dq_write_band_16bui(&views[c], width, height, ws.r, out_rast, (int)c);
	}

	/* Alpha band on 4-band RGBA is preserved cleanly with zero inferred fractional opacity. */
	if (ok && nbands == 4)
	{
		if (output_type == PT_32BF)
			ok = _dq_write_band_32bf(&views[3], width, height, NULL, out_rast, 3);
		else
			ok = _dq_write_band_16bui(&views[3], width, height, NULL, out_rast, 3);
	}

	_dq_workspace_free(&ws);
	if (!ok)
	{
		rt_raster_destroy_with_bands(out_rast);
		return NULL;
	}
	return out_rast;
}

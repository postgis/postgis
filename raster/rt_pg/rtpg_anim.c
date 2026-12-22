/*
 * Ordered raster animation export (APNG and lossless/lossy WebP) using GDAL
 * with temporal delta optimization (duplicate-frame coalescing, dirty-rect
 * cropping, and transparent static-pixel masking).
 *
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <postgres.h>
#include <fmgr.h>
#include <miscadmin.h>
#include <catalog/pg_type.h>
#include <nodes/pg_list.h>
#include <utils/array.h>
#include <utils/builtins.h>
#include <utils/lsyscache.h>
#include <utils/memutils.h>
#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <string.h>

#include "rtpostgis.h"
#include "rtpg_internal.h"

#define RTPG_WEBP_MAX_DIMENSION 16383
#if POSTGIS_GDAL_VERSION >= 31200
#define RTPG_APNG_MAX_DELAY_NUM 65535u
#define RTPG_PNG_SIG_LEN 8
#endif

#define RTPG_ANIM_DISPOSE_NONE 0u
#define RTPG_ANIM_BLEND_SOURCE 0u
#define RTPG_ANIM_BLEND_OVER 1u

#if POSTGIS_GDAL_VERSION >= 31200
static const uint8_t rtpg_png_sig[RTPG_PNG_SIG_LEN] = {
	0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a
};

static const uint8_t rtpg_png_iend[12] = {
	0x00, 0x00, 0x00, 0x00,
	'I', 'E', 'N', 'D',
	0xae, 0x42, 0x60, 0x82
};
#endif

typedef enum {
	RTPG_ANIM_APNG = 0,
	RTPG_ANIM_WEBP = 1
} rtpg_anim_kind;

typedef struct {
	uint16_t delay_num;
	uint16_t delay_den;
	uint32_t delay_ms;
	uint16_t x_off;
	uint16_t y_off;
	uint16_t frame_w;
	uint16_t frame_h;
	uint8_t dispose_op;
	uint8_t blend_op;
	size_t size;
	uint8_t data[FLEXIBLE_ARRAY_MEMBER];
} rtpg_anim_frame;

typedef struct {
	rtpg_anim_kind kind;
	uint16_t width;
	uint16_t height;
	int32_t srid;
	uint16_t num_bands;
	uint8_t sample_bytes;
	rt_pixtype pixtypes[4];
	bool has_nodata;
	bool band_has_nodata[4];
	double band_nodata[4];
	double transform[6];
	int64_t duration_ms;
	size_t total_size;
	List *frames;
	uint8_t *prev_pixels;
	bool apng_promoted_alpha;
	bool webp_lossy;
	int n_user_opts;
	char **user_opts;
	char **gdal_opts_frame0;
	char **gdal_opts_delta;
} rtpg_anim_state;

typedef struct {
	size_t offset;
	uint32_t len;
} rtpg_chunk_span;

#if POSTGIS_GDAL_VERSION >= 31200
typedef struct {
	size_t ihdr_offset;
	rtpg_chunk_span *pre_idat;
	size_t n_pre_idat;
	rtpg_chunk_span *idats;
	size_t n_idats;
} rtpg_png_parsed;
#endif

typedef struct {
	rtpg_chunk_span *chunks;
	size_t n_chunks;
	size_t bitstream_size;
	bool has_alpha;
} rtpg_webp_parsed;

#if POSTGIS_GDAL_VERSION >= 31200
static uint32_t rtpg_png_crc_table[256];
static bool rtpg_png_crc_ready = false;

static void
rtpg_png_crc_init(void)
{
	if (rtpg_png_crc_ready)
		return;
	for (uint32_t n = 0; n < 256; n++)
	{
		uint32_t c = n;
		for (int k = 0; k < 8; k++)
			c = (c & 1u) ? (0xedb88320u ^ (c >> 1)) : (c >> 1);
		rtpg_png_crc_table[n] = c;
	}
	rtpg_png_crc_ready = true;
}

static uint32_t
rtpg_png_crc32(const uint8_t *buf, size_t len)
{
	uint32_t c = 0xffffffffu;

	rtpg_png_crc_init();
	for (size_t i = 0; i < len; i++)
		c = rtpg_png_crc_table[(c ^ buf[i]) & 0xffu] ^ (c >> 8);
	return c ^ 0xffffffffu;
}

static inline uint32_t
rtpg_read_be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static inline void
rtpg_write_be32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static inline void
rtpg_write_be16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v >> 8);
	p[1] = (uint8_t)v;
}
#endif

static inline uint32_t
rtpg_read_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void
rtpg_write_le32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

static inline void
rtpg_write_le24(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
}

#if POSTGIS_GDAL_VERSION >= 31200
static uint32_t
rtpg_gcd_u32(uint32_t a, uint32_t b)
{
	while (b != 0)
	{
		uint32_t t = a % b;
		a = b;
		b = t;
	}
	return a;
}
#endif

static const char *
rtpg_anim_name(rtpg_anim_kind kind)
{
	return (kind == RTPG_ANIM_APNG) ? "ST_AsAPNG" : "ST_AsWebP";
}

static const char *
rtpg_anim_driver(rtpg_anim_kind kind)
{
	return (kind == RTPG_ANIM_APNG) ? "PNG" : "WEBP";
}

static void
rtpg_anim_validate_delay(rtpg_anim_kind kind, rtpg_anim_state *state, PG_FUNCTION_ARGS,
			 uint32_t *delay_ms_out, uint16_t *delay_num_out, uint16_t *delay_den_out)
{
	int32_t delay;

	if (kind == RTPG_ANIM_APNG)
	{
#if POSTGIS_GDAL_VERSION >= 31200
		uint32_t g, num, den;

		if (PG_ARGISNULL(2) || (delay = PG_GETARG_INT32(2)) < 1)
			elog(ERROR, "ST_AsAPNG delay must be at least 1 millisecond");
		g = rtpg_gcd_u32((uint32_t)delay, 1000u);
		num = (uint32_t)delay / g;
		den = 1000u / g;
		if (num > RTPG_APNG_MAX_DELAY_NUM)
			elog(ERROR, "ST_AsAPNG delay %d ms exceeds the 16-bit APNG numerator limit", delay);
		*delay_ms_out = (uint32_t)delay;
		*delay_num_out = (uint16_t)num;
		*delay_den_out = (uint16_t)den;
#endif
	}
	else
	{
		if (PG_ARGISNULL(2) || (delay = PG_GETARG_INT32(2)) < 1 || delay > 0xffffff)
			elog(ERROR, "ST_AsWebP delay must be between 1 and 16777215 milliseconds");
		if (state && state->duration_ms > INT_MAX - delay)
			elog(ERROR, "ST_AsWebP animation exceeds the timestamp limit");
		*delay_ms_out = (uint32_t)delay;
		*delay_num_out = 0;
		*delay_den_out = 0;
	}
}

static void
rtpg_anim_validate_bands(rtpg_anim_kind kind,
			 rt_raster rast,
			 rt_pixtype pixtypes[4],
			 bool band_has_nodata[4],
			 double band_nodata[4],
			 bool *has_nodata_out,
			 uint16_t *num_bands_out,
			 uint8_t *sample_bytes_out)
{
	uint16_t count = rt_raster_get_num_bands(rast);
	bool any_nodata = false;
	uint8_t sbytes = 1;

	if (kind == RTPG_ANIM_APNG)
	{
		if (count < 1 || count > 4)
			elog(ERROR, "ST_AsAPNG requires 1, 2, 3, or 4 bands");
		for (uint16_t i = 0; i < count; i++)
		{
			rt_band band = rt_raster_get_band(rast, i);
			rt_pixtype pt;

			if (!band || rt_band_is_offline(band))
				elog(ERROR, "ST_AsAPNG requires in-db 8BUI or 16BUI bands");
			pt = rt_band_get_pixtype(band);
			if (pt != PT_8BUI && pt != PT_16BUI)
				elog(ERROR, "ST_AsAPNG requires in-db 8BUI or 16BUI bands");
			if (i > 0 && pt != pixtypes[0])
				elog(ERROR, "ST_AsAPNG requires all bands to have the same pixel type");
			if (pt == PT_16BUI)
				sbytes = 2;
			pixtypes[i] = pt;
			band_has_nodata[i] = rt_band_get_hasnodata_flag(band);
			if (band_has_nodata[i])
			{
				any_nodata = true;
				rt_band_get_nodata(band, &band_nodata[i]);
			}
			else
				band_nodata[i] = 0.0;
		}
	}
	else
	{
		if (count != 3 && count != 4)
			elog(ERROR, "ST_AsWebP requires three RGB or four RGBA bands");
		for (uint16_t i = 0; i < count; i++)
		{
			rt_band band = rt_raster_get_band(rast, i);
			rt_pixtype pt;

			if (!band || rt_band_is_offline(band))
				elog(ERROR, "ST_AsWebP requires in-db 8BUI bands");
			pt = rt_band_get_pixtype(band);
			if (pt != PT_8BUI)
				elog(ERROR, "ST_AsWebP requires in-db 8BUI bands");
			pixtypes[i] = pt;
			band_has_nodata[i] = rt_band_get_hasnodata_flag(band);
			if (band_has_nodata[i])
			{
				any_nodata = true;
				rt_band_get_nodata(band, &band_nodata[i]);
			}
			else
				band_nodata[i] = 0.0;
		}
	}
	*has_nodata_out = any_nodata;
	*num_bands_out = count;
	*sample_bytes_out = sbytes;
}

static char **
rtpg_anim_extract_options(const char *fn_name, ArrayType *array, int *n_out)
{
	Oid etype;
	int16 typlen;
	bool typbyval;
	char typalign;
	Datum *elems = NULL;
	bool *nulls = NULL;
	int n = 0;
	int j = 0;
	char **opts = NULL;

	if (!array)
	{
		*n_out = 0;
		return NULL;
	}

	etype = ARR_ELEMTYPE(array);
	if (etype != TEXTOID)
		elog(ERROR, "%s options must be a text[] array", fn_name);

	get_typlenbyvalalign(etype, &typlen, &typbyval, &typalign);
	deconstruct_array(array, etype, typlen, typbyval, typalign, &elems, &nulls, &n);
	if (n <= 0)
	{
		*n_out = 0;
		return NULL;
	}

	opts = palloc(sizeof(char *) * (size_t)(n + 1));
	for (int i = 0; i < n; i++)
	{
		text *t;
		char *s;

		if (nulls[i])
			continue;
		t = (text *)DatumGetPointer(elems[i]);
		if (!t)
			continue;
		s = rtpg_trim(text_to_cstring(t));
		if (strlen(s) > 0)
			opts[j++] = pstrdup(s);
	}
	opts[j] = NULL;
	*n_out = j;
	if (j == 0)
	{
		pfree(opts);
		return NULL;
	}
	return opts;
}

static char **
rtpg_anim_build_opts(MemoryContext ctx, char *const *base, int n_base, const char *extra)
{
	int count = n_base + (extra ? 1 : 0);
	char **out;

	if (count == 0)
		return NULL;

	out = MemoryContextAlloc(ctx, sizeof(char *) * (size_t)(count + 1));
	for (int i = 0; i < n_base; i++)
		out[i] = MemoryContextStrdup(ctx, base[i]);
	if (extra)
		out[n_base] = MemoryContextStrdup(ctx, extra);
	out[count] = NULL;
	return out;
}

static void
rtpg_anim_init_options(rtpg_anim_state *state, MemoryContext ctx, char **opts, int n_opts)
{
	bool has_webp_lossless = false;
	bool webp_lossy = false;

	state->n_user_opts = n_opts;
	if (n_opts > 0)
	{
		state->user_opts = MemoryContextAlloc(ctx, sizeof(char *) * (size_t)(n_opts + 1));
		for (int i = 0; i < n_opts; i++)
			state->user_opts[i] = MemoryContextStrdup(ctx, opts[i]);
		state->user_opts[n_opts] = NULL;
	}

	for (int i = 0; i < n_opts; i++)
	{
		if (pg_strncasecmp(opts[i], "LOSSLESS=", 9) == 0)
		{
			const char *val = opts[i] + 9;
			has_webp_lossless = true;
			if (pg_strcasecmp(val, "NO") == 0 ||
			    pg_strcasecmp(val, "FALSE") == 0 ||
			    strcmp(val, "0") == 0)
				webp_lossy = true;
			else
				webp_lossy = false;
		}
	}

	state->webp_lossy = (state->kind == RTPG_ANIM_WEBP) ? webp_lossy : false;

	if (state->kind == RTPG_ANIM_WEBP)
	{
		const char *extra = has_webp_lossless ? NULL : "LOSSLESS=YES";
		state->gdal_opts_frame0 = rtpg_anim_build_opts(ctx, state->user_opts, n_opts, extra);
		state->gdal_opts_delta = state->gdal_opts_frame0;
	}
	else
	{
		state->gdal_opts_frame0 = rtpg_anim_build_opts(ctx, state->user_opts, n_opts, NULL);
		state->gdal_opts_delta = state->gdal_opts_frame0;
	}
}

static void
rtpg_anim_check_options_match(rtpg_anim_kind kind, rtpg_anim_state *state, char **opts, int n_opts)
{
	if (n_opts != state->n_user_opts)
		elog(ERROR, "%s requires the same options for all frames", rtpg_anim_name(kind));
	for (int i = 0; i < n_opts; i++)
	{
		if (strcmp(opts[i], state->user_opts[i]) != 0)
			elog(ERROR, "%s requires the same options for all frames", rtpg_anim_name(kind));
	}
}

static rtpg_anim_frame *
rtpg_anim_encode_frame(rtpg_anim_kind kind,
		       rt_raster rast,
		       MemoryContext context,
		       uint16_t x_off,
		       uint16_t y_off,
		       uint16_t frame_w,
		       uint16_t frame_h,
		       uint8_t blend_op,
		       uint32_t delay_ms,
		       uint16_t delay_num,
		       uint16_t delay_den,
		       char **gdal_opts)
{
	const char *fn_name = rtpg_anim_name(kind);
	const char *driver = rtpg_anim_driver(kind);
	uint8_t *gdal = NULL;
	uint64_t gdal_size = 0;
	rtpg_anim_frame *frame;

	rt_util_gdal_register_all(0);
	if (!rt_util_gdal_driver_registered(driver))
		elog(ERROR, "%s requires GDAL driver %s to be enabled in postgis.gdal_enabled_drivers",
		     fn_name, driver);

	gdal = rt_raster_to_gdal(rast, NULL, (char *)driver, gdal_opts, &gdal_size);
	if (!gdal)
		elog(ERROR, "%s could not encode frame with GDAL %s driver", fn_name, driver);

	if (gdal_size == 0 || gdal_size > MaxAllocSize - offsetof(rtpg_anim_frame, data))
	{
		CPLFree(gdal);
		elog(ERROR, "%s frame exceeds the allocation limit", fn_name);
	}

	frame = MemoryContextAlloc(context, offsetof(rtpg_anim_frame, data) + (size_t)gdal_size);
	frame->delay_num = delay_num;
	frame->delay_den = delay_den;
	frame->delay_ms = delay_ms;
	frame->x_off = x_off;
	frame->y_off = y_off;
	frame->frame_w = frame_w;
	frame->frame_h = frame_h;
	frame->dispose_op = RTPG_ANIM_DISPOSE_NONE;
	frame->blend_op = blend_op;
	frame->size = (size_t)gdal_size;
	memcpy(frame->data, gdal, (size_t)gdal_size);
	CPLFree(gdal);

	return frame;
}

static rtpg_anim_frame *
rtpg_anim_encode_sub(rtpg_anim_state *state,
		     MemoryContext context,
		     const uint8_t *const *src_planes,
		     uint16_t x_off,
		     uint16_t y_off,
		     uint16_t sub_w,
		     uint16_t sub_h,
		     bool add_alpha,
		     bool mask_unchanged,
		     const uint8_t *const *prev_planes,
		     uint8_t blend_op,
		     uint32_t delay_ms,
		     uint16_t delay_num,
		     uint16_t delay_den,
		     char **gdal_opts)
{
	uint16_t n_src = state->num_bands;
	uint16_t n_out = add_alpha ? (uint16_t)(n_src + 1) : n_src;
	uint8_t sbytes = state->sample_bytes;
	rt_pixtype pt = state->pixtypes[0];
	size_t npix = (size_t)sub_w * sub_h;
	size_t plane_bytes = npix * sbytes;
	uint8_t *bufs[4] = {NULL, NULL, NULL, NULL};
	rt_raster sub;
	rtpg_anim_frame *frame;

	sub = rt_raster_new(sub_w, sub_h);
	if (!sub)
		elog(ERROR, "%s could not allocate sub-raster", rtpg_anim_name(state->kind));
	rt_raster_set_srid(sub, state->srid);

	for (uint16_t b = 0; b < n_out; b++)
	{
		uint32_t hasnodata = (!mask_unchanged && !add_alpha && b < n_src && state->band_has_nodata[b]) ? 1u : 0u;
		double nodataval = hasnodata ? state->band_nodata[b] : 0.0;
		rt_band band;

		bufs[b] = palloc(plane_bytes);
		band = rt_band_new_inline(sub_w, sub_h, pt, hasnodata, nodataval, bufs[b]);
		if (!band || rt_raster_add_band(sub, band, b) < 0)
		{
			rt_raster_destroy_with_bands(sub);
			for (uint16_t k = 0; k <= b; k++)
			{
				if (bufs[k])
					pfree(bufs[k]);
			}
			elog(ERROR, "%s could not attach sub-raster band", rtpg_anim_name(state->kind));
		}
	}

	if (!mask_unchanged)
	{
		size_t row_bytes = (size_t)sub_w * sbytes;
		size_t stride_bytes = (size_t)state->width * sbytes;

		for (uint16_t b = 0; b < n_src; b++)
		{
			const uint8_t *src = src_planes[b] + ((size_t)y_off * state->width + x_off) * sbytes;
			uint8_t *dst = bufs[b];

			for (uint16_t dy = 0; dy < sub_h; dy++)
				memcpy(dst + (size_t)dy * row_bytes, src + (size_t)dy * stride_bytes, row_bytes);
		}
		if (add_alpha)
		{
			if (sbytes == 1)
				memset(bufs[n_src], 0xff, npix);
			else
			{
				uint16_t *a16 = (uint16_t *)bufs[n_src];
				for (size_t i = 0; i < npix; i++)
					a16[i] = 0xffffu;
			}
		}
	}
	else
	{
		for (uint16_t dy = 0; dy < sub_h; dy++)
		{
			size_t s_row = (size_t)(y_off + dy) * state->width + x_off;
			size_t d_row = (size_t)dy * sub_w;

			for (uint16_t dx = 0; dx < sub_w; dx++)
			{
				size_t s_idx = s_row + dx;
				size_t d_idx = d_row + dx;
				bool same = true;

				if (sbytes == 1)
				{
					for (uint16_t b = 0; b < n_src; b++)
					{
						if (src_planes[b][s_idx] != prev_planes[b][s_idx])
						{
							same = false;
							break;
						}
					}
					if (same)
					{
						for (uint16_t b = 0; b < n_out; b++)
							bufs[b][d_idx] = 0;
					}
					else
					{
						for (uint16_t b = 0; b < n_src; b++)
							bufs[b][d_idx] = src_planes[b][s_idx];
						if (add_alpha)
							bufs[n_src][d_idx] = 0xffu;
					}
				}
				else
				{
					for (uint16_t b = 0; b < n_src; b++)
					{
						const uint16_t *cp = (const uint16_t *)src_planes[b];
						const uint16_t *pp = (const uint16_t *)prev_planes[b];
						if (cp[s_idx] != pp[s_idx])
						{
							same = false;
							break;
						}
					}
					if (same)
					{
						for (uint16_t b = 0; b < n_out; b++)
							((uint16_t *)bufs[b])[d_idx] = 0;
					}
					else
					{
						for (uint16_t b = 0; b < n_src; b++)
							((uint16_t *)bufs[b])[d_idx] = ((const uint16_t *)src_planes[b])[s_idx];
						if (add_alpha)
							((uint16_t *)bufs[n_src])[d_idx] = 0xffffu;
					}
				}
			}
		}
	}

	frame = rtpg_anim_encode_frame(state->kind, sub, context,
				       x_off, y_off, sub_w, sub_h, blend_op,
				       delay_ms, delay_num, delay_den, gdal_opts);

	rt_raster_destroy_with_bands(sub);
	for (uint16_t b = 0; b < n_out; b++)
		pfree(bufs[b]);

	return frame;
}

static void
rtpg_anim_scan_diff(const rtpg_anim_state *state,
		    const uint8_t *const *cur_planes,
		    const uint8_t *const *prev_planes,
		    uint16_t *min_x_out,
		    uint16_t *min_y_out,
		    uint16_t *max_x_out,
		    uint16_t *max_y_out,
		    size_t *changed_count_out,
		    bool *all_changed_opaque_out)
{
	uint16_t w = state->width;
	uint16_t h = state->height;
	uint16_t nb = state->num_bands;
	uint8_t sbytes = state->sample_bytes;
	bool has_alpha = (nb == 2 || nb == 4);
	uint16_t min_x = w, min_y = h, max_x = 0, max_y = 0;
	size_t changed = 0;
	bool opaque = true;

	for (uint16_t y = 0; y < h; y++)
	{
		size_t row = (size_t)y * w;

		if ((y & 255u) == 0)
			CHECK_FOR_INTERRUPTS();

		for (uint16_t x = 0; x < w; x++)
		{
			size_t idx = row + x;
			bool diff = false;

			if (sbytes == 1)
			{
				for (uint16_t b = 0; b < nb; b++)
				{
					if (cur_planes[b][idx] != prev_planes[b][idx])
					{
						diff = true;
						break;
					}
				}
				if (diff && has_alpha && cur_planes[nb - 1][idx] != 0xffu)
					opaque = false;
			}
			else
			{
				for (uint16_t b = 0; b < nb; b++)
				{
					const uint16_t *cp = (const uint16_t *)cur_planes[b];
					const uint16_t *pp = (const uint16_t *)prev_planes[b];
					if (cp[idx] != pp[idx])
					{
						diff = true;
						break;
					}
				}
				if (diff && has_alpha && ((const uint16_t *)cur_planes[nb - 1])[idx] != 0xffffu)
					opaque = false;
			}

			if (diff)
			{
				if (x < min_x)
					min_x = x;
				if (x > max_x)
					max_x = x;
				if (y < min_y)
					min_y = y;
				if (y > max_y)
					max_y = y;
				changed++;
			}
		}
	}

	*min_x_out = min_x;
	*min_y_out = min_y;
	*max_x_out = max_x;
	*max_y_out = max_y;
	*changed_count_out = changed;
	*all_changed_opaque_out = opaque;
}

static void
rtpg_anim_update_prev(rtpg_anim_state *state,
		      const uint8_t *const *cur_planes,
		      uint16_t min_x,
		      uint16_t min_y,
		      uint16_t max_x,
		      uint16_t max_y)
{
	size_t n_pixels = (size_t)state->width * state->height;
	size_t sbytes = state->sample_bytes;
	size_t stride_bytes = (size_t)state->width * sbytes;
	size_t row_bytes = (size_t)(max_x - min_x + 1) * sbytes;

	for (uint16_t b = 0; b < state->num_bands; b++)
	{
		uint8_t *dst_plane = state->prev_pixels + (size_t)b * n_pixels * sbytes;
		const uint8_t *src_plane = cur_planes[b];

		for (uint16_t y = min_y; y <= max_y; y++)
		{
			size_t off = (size_t)y * stride_bytes + (size_t)min_x * sbytes;
			memcpy(dst_plane + off, src_plane + off, row_bytes);
		}
	}
}

static bool
rtpg_anim_try_coalesce_duplicate(rtpg_anim_state *state, uint32_t delay_ms)
{
	rtpg_anim_frame *prev = (rtpg_anim_frame *)llast(state->frames);

	if (state->kind == RTPG_ANIM_WEBP)
	{
		if (prev->delay_ms > 0xffffffu - delay_ms)
			return false;
		prev->delay_ms += delay_ms;
		return true;
	}
	else
	{
#if POSTGIS_GDAL_VERSION >= 31200
		uint64_t sum = (uint64_t)prev->delay_ms + (uint64_t)delay_ms;
		uint32_t g, num, den;

		if (sum > UINT32_MAX)
			return false;
		g = rtpg_gcd_u32((uint32_t)sum, 1000u);
		num = (uint32_t)sum / g;
		den = 1000u / g;
		if (num > RTPG_APNG_MAX_DELAY_NUM)
			return false;
		prev->delay_ms = (uint32_t)sum;
		prev->delay_num = (uint16_t)num;
		prev->delay_den = (uint16_t)den;
		return true;
#else
		return false;
#endif
	}
}

static Datum
rtpg_anim_transfn(PG_FUNCTION_ARGS, rtpg_anim_kind kind, bool with_options)
{
	const char *fn_name = rtpg_anim_name(kind);
	MemoryContext context, old;
	rtpg_anim_state *state = PG_ARGISNULL(0) ? NULL : (rtpg_anim_state *)PG_GETARG_POINTER(0);
	rt_pgraster *serialized;
	rt_raster rast;
	uint16_t width, height, num_bands;
	uint8_t sample_bytes = 1;
	int32_t srid;
	rt_pixtype pixtypes[4] = {PT_END, PT_END, PT_END, PT_END};
	bool band_has_nodata[4] = {false, false, false, false};
	double band_nodata[4] = {0.0, 0.0, 0.0, 0.0};
	bool has_nodata = false;
	double transform[6];
	uint32_t delay_ms = 0;
	uint16_t delay_num = 0, delay_den = 0;
	ArrayType *opt_array = NULL;
	char **parsed_opts = NULL;
	int n_parsed_opts = 0;
	const uint8_t *cur_planes[4] = {NULL, NULL, NULL, NULL};
	rtpg_anim_frame *frame = NULL;

	if (!AggCheckCallContext(fcinfo, &context))
		elog(ERROR, "%s transition called outside aggregate", fn_name);

	CHECK_FOR_INTERRUPTS();

	if (PG_ARGISNULL(1))
	{
		if (!state)
			PG_RETURN_NULL();
		PG_RETURN_POINTER(state);
	}

	rtpg_anim_validate_delay(kind, state, fcinfo, &delay_ms, &delay_num, &delay_den);

	if (with_options && !PG_ARGISNULL(3))
		opt_array = PG_GETARG_ARRAYTYPE_P(3);
	parsed_opts = rtpg_anim_extract_options(fn_name, opt_array, &n_parsed_opts);

	serialized = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(1));
	rast = rt_raster_deserialize(serialized, FALSE);
	if (!rast)
	{
		if ((Pointer)serialized != DatumGetPointer(PG_GETARG_DATUM(1)))
			pfree(serialized);
		elog(ERROR, "Could not deserialize raster for %s", fn_name);
	}

	width = rt_raster_get_width(rast);
	height = rt_raster_get_height(rast);
	if (rt_raster_is_empty(rast) || width == 0 || height == 0 ||
	    (kind == RTPG_ANIM_WEBP && (width > RTPG_WEBP_MAX_DIMENSION || height > RTPG_WEBP_MAX_DIMENSION)))
	{
		rt_raster_destroy_with_bands(rast);
		if ((Pointer)serialized != DatumGetPointer(PG_GETARG_DATUM(1)))
			pfree(serialized);
		if (kind == RTPG_ANIM_WEBP)
			elog(ERROR, "ST_AsWebP width and height must be between 1 and %d", RTPG_WEBP_MAX_DIMENSION);
		elog(ERROR, "ST_AsAPNG requires a non-empty raster");
	}

	rtpg_anim_validate_bands(kind, rast, pixtypes, band_has_nodata, band_nodata,
				 &has_nodata, &num_bands, &sample_bytes);

	srid = rt_raster_get_srid(rast);
	rt_raster_get_geotransform_matrix(rast, transform);
	for (uint32_t i = 0; i < 6; i++)
	{
		if (!isfinite(transform[i]))
		{
			rt_raster_destroy_with_bands(rast);
			if ((Pointer)serialized != DatumGetPointer(PG_GETARG_DATUM(1)))
				pfree(serialized);
			elog(ERROR, "%s requires the same finite geotransform for all frames", fn_name);
		}
	}

	if (!state)
	{
		size_t npixels = (size_t)width * height;
		size_t plane_bytes;

		if (npixels > SIZE_MAX / (size_t)num_bands / (size_t)sample_bytes)
		{
			rt_raster_destroy_with_bands(rast);
			if ((Pointer)serialized != DatumGetPointer(PG_GETARG_DATUM(1)))
				pfree(serialized);
			elog(ERROR, "%s frame dimensions exceed memory limits", fn_name);
		}
		plane_bytes = npixels * sample_bytes;

		state = MemoryContextAllocZero(context, sizeof(*state));
		state->kind = kind;
		state->width = width;
		state->height = height;
		state->srid = srid;
		state->num_bands = num_bands;
		state->sample_bytes = sample_bytes;
		state->has_nodata = has_nodata;
		memcpy(state->pixtypes, pixtypes, sizeof(pixtypes));
		memcpy(state->band_has_nodata, band_has_nodata, sizeof(band_has_nodata));
		memcpy(state->band_nodata, band_nodata, sizeof(band_nodata));
		memcpy(state->transform, transform, sizeof(transform));

		rtpg_anim_init_options(state, context, parsed_opts, n_parsed_opts);

		state->prev_pixels = MemoryContextAllocHuge(context, plane_bytes * num_bands);
		for (uint16_t b = 0; b < num_bands; b++)
		{
			const uint8_t *data = (const uint8_t *)rt_band_get_data(rt_raster_get_band(rast, b));
			memcpy(state->prev_pixels + (size_t)b * plane_bytes, data, plane_bytes);
		}

		frame = rtpg_anim_encode_frame(kind, rast, context,
					       0, 0, width, height, RTPG_ANIM_BLEND_SOURCE,
					       delay_ms, delay_num, delay_den, state->gdal_opts_frame0);
	}
	else
	{
		const uint8_t *prev_planes[4] = {NULL, NULL, NULL, NULL};
		size_t npixels = (size_t)width * height;
		size_t plane_bytes = npixels * sample_bytes;
		uint16_t min_x = 0, min_y = 0, max_x = 0, max_y = 0;
		size_t changed_count = 0;
		bool all_changed_opaque = true;

		if (state->width != width || state->height != height || state->srid != srid)
		{
			rt_raster_destroy_with_bands(rast);
			if ((Pointer)serialized != DatumGetPointer(PG_GETARG_DATUM(1)))
				pfree(serialized);
			elog(ERROR, "%s requires the same dimensions and SRID for all frames", fn_name);
		}
		if (state->num_bands != num_bands ||
		    memcmp(state->pixtypes, pixtypes, sizeof(rt_pixtype) * num_bands) != 0)
		{
			rt_raster_destroy_with_bands(rast);
			if ((Pointer)serialized != DatumGetPointer(PG_GETARG_DATUM(1)))
				pfree(serialized);
			elog(ERROR, "%s requires the same band count and pixel types for all frames", fn_name);
		}
		for (uint32_t i = 0; i < 6; i++)
		{
			if (transform[i] != state->transform[i])
			{
				rt_raster_destroy_with_bands(rast);
				if ((Pointer)serialized != DatumGetPointer(PG_GETARG_DATUM(1)))
					pfree(serialized);
				elog(ERROR, "%s requires the same finite geotransform for all frames", fn_name);
			}
		}
		rtpg_anim_check_options_match(kind, state, parsed_opts, n_parsed_opts);

		for (uint16_t b = 0; b < num_bands; b++)
		{
			cur_planes[b] = (const uint8_t *)rt_band_get_data(rt_raster_get_band(rast, b));
			prev_planes[b] = state->prev_pixels + (size_t)b * plane_bytes;
		}

		rtpg_anim_scan_diff(state, cur_planes, prev_planes,
				    &min_x, &min_y, &max_x, &max_y,
				    &changed_count, &all_changed_opaque);

		if (changed_count == 0)
		{
			if (rtpg_anim_try_coalesce_duplicate(state, delay_ms))
			{
				state->duration_ms += delay_ms;
				rt_raster_destroy_with_bands(rast);
				if ((Pointer)serialized != DatumGetPointer(PG_GETARG_DATUM(1)))
					pfree(serialized);
				PG_RETURN_POINTER(state);
			}
			frame = rtpg_anim_encode_sub(state, context, cur_planes,
						     0, 0, 1, 1,
						     state->apng_promoted_alpha, false, NULL,
						     RTPG_ANIM_BLEND_SOURCE,
						     delay_ms, delay_num, delay_den,
						     state->gdal_opts_delta);
		}
		else
		{
			uint16_t sub_w, sub_h;
			size_t rect_pixels, unchanged_in_rect;
			rtpg_anim_frame *cand1;
			rtpg_anim_frame *cand2 = NULL;

			if (kind == RTPG_ANIM_WEBP)
			{
				min_x &= ~1u;
				min_y &= ~1u;
			}
			sub_w = (uint16_t)(max_x - min_x + 1);
			sub_h = (uint16_t)(max_y - min_y + 1);
			rect_pixels = (size_t)sub_w * sub_h;
			unchanged_in_rect = rect_pixels - changed_count;

			if (kind == RTPG_ANIM_APNG && !state->webp_lossy &&
			    all_changed_opaque && unchanged_in_rect * 2 >= rect_pixels &&
			    (num_bands == 2 || num_bands == 4 || state->apng_promoted_alpha))
			{
				frame = rtpg_anim_encode_sub(state, context, cur_planes,
							     min_x, min_y, sub_w, sub_h,
							     state->apng_promoted_alpha, true, prev_planes,
							     RTPG_ANIM_BLEND_OVER,
							     delay_ms, delay_num, delay_den,
							     state->gdal_opts_delta);
			}
			else
			{
				cand1 = rtpg_anim_encode_sub(state, context, cur_planes,
							     min_x, min_y, sub_w, sub_h,
							     state->apng_promoted_alpha, false, NULL,
							     RTPG_ANIM_BLEND_SOURCE,
							     delay_ms, delay_num, delay_den,
							     state->gdal_opts_delta);

				if (!state->webp_lossy && all_changed_opaque && unchanged_in_rect > 0)
				{
					if (kind == RTPG_ANIM_WEBP)
					{
						bool add_alpha = (num_bands == 3);
						cand2 = rtpg_anim_encode_sub(state, context, cur_planes,
									     min_x, min_y, sub_w, sub_h,
									     add_alpha, true, prev_planes,
									     RTPG_ANIM_BLEND_OVER,
									     delay_ms, delay_num, delay_den,
									     state->gdal_opts_delta);
						if (cand2->size < cand1->size)
						{
							pfree(cand1);
							frame = cand2;
						}
						else
						{
							pfree(cand2);
							frame = cand1;
						}
					}
					else if (num_bands == 2 || num_bands == 4 || state->apng_promoted_alpha)
					{
						cand2 = rtpg_anim_encode_sub(state, context, cur_planes,
									     min_x, min_y, sub_w, sub_h,
									     state->apng_promoted_alpha, true, prev_planes,
									     RTPG_ANIM_BLEND_OVER,
									     delay_ms, delay_num, delay_den,
									     state->gdal_opts_delta);
						if (cand2->size < cand1->size)
						{
							pfree(cand1);
							frame = cand2;
						}
						else
						{
							pfree(cand2);
							frame = cand1;
						}
					}
					else if (!state->has_nodata &&
						 list_length(state->frames) == 1 &&
						 unchanged_in_rect * 10 >= rect_pixels * 2)
					{
						cand2 = rtpg_anim_encode_sub(state, context, cur_planes,
									     min_x, min_y, sub_w, sub_h,
									     true, true, prev_planes,
									     RTPG_ANIM_BLEND_OVER,
									     delay_ms, delay_num, delay_den,
									     state->gdal_opts_delta);
						if (cand2->size * 10 < cand1->size * 9)
						{
							rtpg_anim_frame *old_f0 = (rtpg_anim_frame *)linitial(state->frames);
							rtpg_anim_frame *new_f0;

							new_f0 = rtpg_anim_encode_sub(state, context, prev_planes,
										      0, 0, width, height,
										      true, false, NULL,
										      RTPG_ANIM_BLEND_SOURCE,
										      old_f0->delay_ms,
										      old_f0->delay_num,
										      old_f0->delay_den,
										      state->gdal_opts_delta);
							if (new_f0->size > old_f0->size &&
							    new_f0->size - old_f0->size > MaxAllocSize - state->total_size)
							{
								pfree(new_f0);
								pfree(cand2);
								frame = cand1;
							}
							else
							{
								state->total_size = (state->total_size - old_f0->size) + new_f0->size;
								lfirst(list_head(state->frames)) = new_f0;
								pfree(old_f0);
								pfree(cand1);
								state->apng_promoted_alpha = true;
								frame = cand2;
							}
						}
						else
						{
							pfree(cand2);
							frame = cand1;
						}
					}
					else
						frame = cand1;
				}
				else
					frame = cand1;
			}

			rtpg_anim_update_prev(state, cur_planes, min_x, min_y, max_x, max_y);
		}
	}

	rt_raster_destroy_with_bands(rast);
	if ((Pointer)serialized != DatumGetPointer(PG_GETARG_DATUM(1)))
		pfree(serialized);

	if (frame->size > MaxAllocSize - state->total_size)
		elog(ERROR, "%s animation exceeds the bytea limit", fn_name);

	state->duration_ms += delay_ms;
	state->total_size += frame->size;

	old = MemoryContextSwitchTo(context);
	state->frames = lappend(state->frames, frame);
	MemoryContextSwitchTo(old);

	PG_RETURN_POINTER(state);
}

#if POSTGIS_GDAL_VERSION >= 31200
static uint8_t *
rtpg_png_write_chunk(uint8_t *dst, const char type[4], const uint8_t *payload, uint32_t len)
{
	uint32_t crc;

	rtpg_write_be32(dst, len);
	memcpy(dst + 4, type, 4);
	if (len > 0 && payload != NULL)
		memcpy(dst + 8, payload, len);
	crc = rtpg_png_crc32(dst + 4, (size_t)len + 4);
	rtpg_write_be32(dst + 8 + len, crc);
	return dst + 12 + len;
}

static uint8_t *
rtpg_apng_write_fctl(uint8_t *dst, uint32_t seq, const rtpg_anim_frame *f)
{
	uint8_t body[26];

	rtpg_write_be32(body + 0, seq);
	rtpg_write_be32(body + 4, f->frame_w);
	rtpg_write_be32(body + 8, f->frame_h);
	rtpg_write_be32(body + 12, f->x_off);
	rtpg_write_be32(body + 16, f->y_off);
	rtpg_write_be16(body + 20, f->delay_num);
	rtpg_write_be16(body + 22, f->delay_den);
	body[24] = f->dispose_op;
	body[25] = f->blend_op;
	return rtpg_png_write_chunk(dst, "fcTL", body, sizeof(body));
}

static void
rtpg_png_parse(const uint8_t *data, size_t size, rtpg_png_parsed *out)
{
	size_t pos = RTPG_PNG_SIG_LEN;
	size_t cap_pre = 4, cap_idat = 4;
	bool seen_ihdr = false, seen_idat = false, seen_iend = false;

	memset(out, 0, sizeof(*out));
	if (size < RTPG_PNG_SIG_LEN + 25 || memcmp(data, rtpg_png_sig, RTPG_PNG_SIG_LEN) != 0)
		elog(ERROR, "ST_AsAPNG received invalid PNG output from GDAL");

	out->pre_idat = palloc(sizeof(rtpg_chunk_span) * cap_pre);
	out->idats = palloc(sizeof(rtpg_chunk_span) * cap_idat);

	while (pos <= size && size - pos >= 12)
	{
		uint32_t len = rtpg_read_be32(data + pos);
		const uint8_t *type = data + pos + 4;

		if (len > 0x7fffffffu || len > size - pos - 12)
			elog(ERROR, "ST_AsAPNG encountered truncated PNG chunk");

		if (!seen_ihdr)
		{
			if (pos != RTPG_PNG_SIG_LEN || memcmp(type, "IHDR", 4) != 0 || len != 13)
				elog(ERROR, "ST_AsAPNG expected IHDR as first PNG chunk");
			out->ihdr_offset = pos;
			seen_ihdr = true;
		}
		else if (memcmp(type, "IDAT", 4) == 0)
		{
			if (out->n_idats == cap_idat)
			{
				cap_idat *= 2;
				out->idats = repalloc(out->idats, sizeof(rtpg_chunk_span) * cap_idat);
			}
			out->idats[out->n_idats++] = (rtpg_chunk_span){pos, len};
			seen_idat = true;
		}
		else if (memcmp(type, "IEND", 4) == 0)
		{
			if (len != 0)
				elog(ERROR, "ST_AsAPNG encountered invalid PNG IEND chunk");
			seen_iend = true;
			break;
		}
		else if (!seen_idat && memcmp(type, "acTL", 4) != 0 && memcmp(type, "fcTL", 4) != 0)
		{
			if (out->n_pre_idat == cap_pre)
			{
				cap_pre *= 2;
				out->pre_idat = repalloc(out->pre_idat, sizeof(rtpg_chunk_span) * cap_pre);
			}
			out->pre_idat[out->n_pre_idat++] = (rtpg_chunk_span){pos, len};
		}

		pos += (size_t)len + 12;
	}

	if (!seen_ihdr || !seen_idat || !seen_iend)
		elog(ERROR, "ST_AsAPNG received incomplete PNG stream from GDAL");
}

static bytea *
rtpg_apng_assemble(rtpg_anim_state *state)
{
	int nframes = list_length(state->frames);
	rtpg_anim_frame *frame0 = (rtpg_anim_frame *)linitial(state->frames);
	rtpg_png_parsed *parsed;
	size_t out_size = 0;
	uint32_t seq = 0;
	bytea *result;
	uint8_t *dst;
	uint8_t actl[8];
	ListCell *cell;
	int idx = 0;

	if (nframes == 1)
	{
		if (frame0->size > MaxAllocSize - VARHDRSZ)
			elog(ERROR, "ST_AsAPNG animation exceeds the bytea limit");
		result = palloc(VARHDRSZ + frame0->size);
		SET_VARSIZE(result, VARHDRSZ + frame0->size);
		memcpy(VARDATA(result), frame0->data, frame0->size);
		return result;
	}

	parsed = palloc(sizeof(rtpg_png_parsed) * (size_t)nframes);
	foreach (cell, state->frames)
	{
		rtpg_anim_frame *f = (rtpg_anim_frame *)lfirst(cell);
		const uint8_t *ihdr;

		CHECK_FOR_INTERRUPTS();
		rtpg_png_parse(f->data, f->size, &parsed[idx]);
		ihdr = f->data + parsed[idx].ihdr_offset + 8;
		if (rtpg_read_be32(ihdr) != f->frame_w || rtpg_read_be32(ihdr + 4) != f->frame_h)
			elog(ERROR, "ST_AsAPNG frame IHDR dimensions do not match frame rect");
		if (idx > 0 &&
		    memcmp(frame0->data + parsed[0].ihdr_offset + 8 + 8, ihdr + 8, 5) != 0)
			elog(ERROR, "ST_AsAPNG requires compatible PNG pixel formats across all frames");
		idx++;
	}

	/* Signature + IHDR (25) + pre-IDAT chunks + acTL (20) + frame 0 fcTL (38) */
	out_size = RTPG_PNG_SIG_LEN + 25 + 20 + 38 + sizeof(rtpg_png_iend);
	for (size_t i = 0; i < parsed[0].n_pre_idat; i++)
		out_size += (size_t)parsed[0].pre_idat[i].len + 12;
	for (size_t i = 0; i < parsed[0].n_idats; i++)
	{
		size_t chunk_bytes = (size_t)parsed[0].idats[i].len + 12;
		if (chunk_bytes > MaxAllocSize - VARHDRSZ - out_size)
			elog(ERROR, "ST_AsAPNG animation exceeds the bytea limit");
		out_size += chunk_bytes;
	}
	for (int k = 1; k < nframes; k++)
	{
		if (38 > MaxAllocSize - VARHDRSZ - out_size)
			elog(ERROR, "ST_AsAPNG animation exceeds the bytea limit");
		out_size += 38; /* fcTL */
		for (size_t i = 0; i < parsed[k].n_idats; i++)
		{
			uint32_t idat_len = parsed[k].idats[i].len;
			size_t fdat_bytes;

			if (idat_len > 0x7fffffffu - 4)
				elog(ERROR, "ST_AsAPNG frame exceeds PNG chunk limit");
			fdat_bytes = (size_t)idat_len + 16; /* 12-byte chunk + 4-byte seq */
			if (fdat_bytes > MaxAllocSize - VARHDRSZ - out_size)
				elog(ERROR, "ST_AsAPNG animation exceeds the bytea limit");
			out_size += fdat_bytes;
		}
	}

	result = palloc(VARHDRSZ + out_size);
	SET_VARSIZE(result, VARHDRSZ + out_size);
	dst = (uint8_t *)VARDATA(result);

	memcpy(dst, rtpg_png_sig, RTPG_PNG_SIG_LEN);
	dst += RTPG_PNG_SIG_LEN;

	memcpy(dst, frame0->data + parsed[0].ihdr_offset, 25);
	dst += 25;

	for (size_t i = 0; i < parsed[0].n_pre_idat; i++)
	{
		size_t len = (size_t)parsed[0].pre_idat[i].len + 12;
		memcpy(dst, frame0->data + parsed[0].pre_idat[i].offset, len);
		dst += len;
	}

	rtpg_write_be32(actl + 0, (uint32_t)nframes);
	rtpg_write_be32(actl + 4, 0); /* infinite loop */
	dst = rtpg_png_write_chunk(dst, "acTL", actl, sizeof(actl));

	dst = rtpg_apng_write_fctl(dst, seq++, frame0);
	for (size_t i = 0; i < parsed[0].n_idats; i++)
	{
		size_t len = (size_t)parsed[0].idats[i].len + 12;
		memcpy(dst, frame0->data + parsed[0].idats[i].offset, len);
		dst += len;
	}

	idx = 0;
	foreach (cell, state->frames)
	{
		rtpg_anim_frame *f = (rtpg_anim_frame *)lfirst(cell);

		if (idx > 0)
		{
			CHECK_FOR_INTERRUPTS();
			if (seq > UINT32_MAX - 1)
				elog(ERROR, "ST_AsAPNG sequence number overflow");
			dst = rtpg_apng_write_fctl(dst, seq++, f);
			for (size_t i = 0; i < parsed[idx].n_idats; i++)
			{
				uint32_t idat_len = parsed[idx].idats[i].len;
				const uint8_t *idat_payload = f->data + parsed[idx].idats[i].offset + 8;
				uint32_t crc;

				static const uint8_t fdat_tag[4] = {'f', 'd', 'A', 'T'};

				if (seq == UINT32_MAX)
					elog(ERROR, "ST_AsAPNG sequence number overflow");
				rtpg_write_be32(dst, idat_len + 4);
				memcpy(dst + 4, fdat_tag, 4);
				rtpg_write_be32(dst + 8, seq++);
				memcpy(dst + 12, idat_payload, idat_len);
				crc = rtpg_png_crc32(dst + 4, (size_t)idat_len + 8);
				rtpg_write_be32(dst + 12 + idat_len, crc);
				dst += 16 + (size_t)idat_len;
			}
		}
		idx++;
	}

	memcpy(dst, rtpg_png_iend, sizeof(rtpg_png_iend));
	Assert((size_t)((dst + sizeof(rtpg_png_iend)) - (uint8_t *)VARDATA(result)) == out_size);

	for (int k = 0; k < nframes; k++)
	{
		pfree(parsed[k].pre_idat);
		pfree(parsed[k].idats);
	}
	pfree(parsed);

	return result;
}
#endif /* POSTGIS_GDAL_VERSION >= 31200 */

static void
rtpg_webp_parse(const uint8_t *data, size_t size, rtpg_webp_parsed *out)
{
	uint32_t riff_len;
	size_t riff_end;
	size_t pos = 12;
	size_t cap = 4;
	bool has_image_chunk = false;

	memset(out, 0, sizeof(*out));
	if (size < 12 || memcmp(data, "RIFF", 4) != 0 || memcmp(data + 8, "WEBP", 4) != 0)
		elog(ERROR, "ST_AsWebP received invalid WebP output from GDAL");

	riff_len = rtpg_read_le32(data + 4);
	if (riff_len < 4 || riff_len > size - 8)
		elog(ERROR, "ST_AsWebP encountered truncated RIFF container");
	riff_end = 8 + (size_t)riff_len;

	out->chunks = palloc(sizeof(rtpg_chunk_span) * cap);
	while (pos < riff_end)
	{
		const uint8_t *tag;
		uint32_t chunk_len;
		size_t pad, padded_chunk_size;

		if (riff_end - pos < 8)
			elog(ERROR, "ST_AsWebP encountered truncated RIFF chunk header");
		tag = data + pos;
		chunk_len = rtpg_read_le32(data + pos + 4);
		if (chunk_len > riff_end - pos - 8)
			elog(ERROR, "ST_AsWebP encountered truncated RIFF chunk payload");

		pad = (size_t)(chunk_len & 1u);
		padded_chunk_size = 8 + (size_t)chunk_len + pad;

		if (memcmp(tag, "VP8L", 4) == 0 || memcmp(tag, "ALPH", 4) == 0 || memcmp(tag, "VP8 ", 4) == 0)
		{
			if (memcmp(tag, "ALPH", 4) == 0)
				out->has_alpha = true;
			else
			{
				has_image_chunk = true;
				if (memcmp(tag, "VP8L", 4) == 0 && chunk_len >= 5 &&
				    data[pos + 8] == 0x2f && (data[pos + 8 + 4] & 0x10) != 0)
					out->has_alpha = true;
			}
			if (out->n_chunks == cap)
			{
				cap *= 2;
				out->chunks = repalloc(out->chunks, sizeof(rtpg_chunk_span) * cap);
			}
			out->chunks[out->n_chunks++] = (rtpg_chunk_span){pos, chunk_len};
			out->bitstream_size += padded_chunk_size;
		}
		else if (memcmp(tag, "VP8X", 4) != 0 && memcmp(tag, "ICCP", 4) != 0 &&
			 memcmp(tag, "EXIF", 4) != 0 && memcmp(tag, "XMP ", 4) != 0)
		{
			elog(ERROR, "ST_AsWebP encountered unexpected RIFF chunk in GDAL output");
		}

		pos += 8 + (size_t)chunk_len;
		if (pad && pos < riff_end)
			pos += pad;
	}

	if (!has_image_chunk)
		elog(ERROR, "ST_AsWebP found no image bitstream in GDAL output");
}

static bytea *
rtpg_webp_assemble(rtpg_anim_state *state)
{
	int nframes = list_length(state->frames);
	rtpg_anim_frame *frame0 = (rtpg_anim_frame *)linitial(state->frames);
	rtpg_webp_parsed *parsed;
	bool has_alpha = false;
	size_t out_size;
	bytea *result;
	uint8_t *dst;
	ListCell *cell;
	int idx = 0;

	if (nframes == 1)
	{
		if (frame0->size > MaxAllocSize - VARHDRSZ)
			elog(ERROR, "ST_AsWebP animation exceeds the bytea limit");
		result = palloc(VARHDRSZ + frame0->size);
		SET_VARSIZE(result, VARHDRSZ + frame0->size);
		memcpy(VARDATA(result), frame0->data, frame0->size);
		return result;
	}

	parsed = palloc(sizeof(rtpg_webp_parsed) * (size_t)nframes);
	/* 12-byte RIFF/WEBP + 18-byte VP8X + 14-byte ANIM */
	out_size = 12 + 18 + 14;
	foreach (cell, state->frames)
	{
		rtpg_anim_frame *f = (rtpg_anim_frame *)lfirst(cell);
		size_t anmf_payload_size, anmf_total_size;

		CHECK_FOR_INTERRUPTS();
		rtpg_webp_parse(f->data, f->size, &parsed[idx]);
		if (parsed[idx].has_alpha)
			has_alpha = true;
		anmf_payload_size = 16 + parsed[idx].bitstream_size;
		anmf_total_size = 8 + anmf_payload_size + (anmf_payload_size & 1u);
		if (anmf_total_size > MaxAllocSize - VARHDRSZ - out_size)
			elog(ERROR, "ST_AsWebP animation exceeds the bytea limit");
		out_size += anmf_total_size;
		idx++;
	}

	result = palloc(VARHDRSZ + out_size);
	SET_VARSIZE(result, VARHDRSZ + out_size);
	dst = (uint8_t *)VARDATA(result);

	/* RIFF header */
	memcpy(dst, "RIFF", 4);
	rtpg_write_le32(dst + 4, (uint32_t)(out_size - 8));
	memcpy(dst + 8, "WEBP", 4);
	dst += 12;

	/* VP8X chunk */
	memcpy(dst, "VP8X", 4);
	rtpg_write_le32(dst + 4, 10);
	rtpg_write_le32(dst + 8, 0x02u | (has_alpha ? 0x10u : 0u));
	rtpg_write_le24(dst + 12, (uint32_t)state->width - 1u);
	rtpg_write_le24(dst + 15, (uint32_t)state->height - 1u);
	dst += 18;

	/* ANIM chunk */
	memcpy(dst, "ANIM", 4);
	rtpg_write_le32(dst + 4, 6);
	memset(dst + 8, 0, 6); /* bg_color = 0, loop_count = 0 (infinite) */
	dst += 14;

	idx = 0;
	foreach (cell, state->frames)
	{
		rtpg_anim_frame *f = (rtpg_anim_frame *)lfirst(cell);
		size_t anmf_payload_size = 16 + parsed[idx].bitstream_size;

		CHECK_FOR_INTERRUPTS();
		memcpy(dst, "ANMF", 4);
		rtpg_write_le32(dst + 4, (uint32_t)anmf_payload_size);
		rtpg_write_le24(dst + 8, (uint32_t)f->x_off / 2u);
		rtpg_write_le24(dst + 11, (uint32_t)f->y_off / 2u);
		rtpg_write_le24(dst + 14, (uint32_t)f->frame_w - 1u);
		rtpg_write_le24(dst + 17, (uint32_t)f->frame_h - 1u);
		rtpg_write_le24(dst + 20, f->delay_ms);
		/* ANMF flags: bit 0 = dispose (0 = none), bit 1 = blend (0 = alpha OVER, 1 = do not blend SOURCE) */
		dst[23] = (f->blend_op == RTPG_ANIM_BLEND_OVER) ? 0x00u : 0x02u;
		dst += 24;

		for (size_t i = 0; i < parsed[idx].n_chunks; i++)
		{
			rtpg_chunk_span span = parsed[idx].chunks[i];
			size_t raw_chunk_size = 8 + (size_t)span.len;

			memcpy(dst, f->data + span.offset, raw_chunk_size);
			dst += raw_chunk_size;
			if (span.len & 1u)
				*dst++ = 0;
		}
		if (anmf_payload_size & 1u)
			*dst++ = 0;
		idx++;
	}

	Assert((size_t)(dst - (uint8_t *)VARDATA(result)) == out_size);

	for (int k = 0; k < nframes; k++)
		pfree(parsed[k].chunks);
	pfree(parsed);

	return result;
}

PG_FUNCTION_INFO_V1(RASTER_asAPNG_transfn);
Datum
RASTER_asAPNG_transfn(PG_FUNCTION_ARGS)
{
#if POSTGIS_GDAL_VERSION < 31200
	elog(
	    ERROR,
	    "The GDAL version this PostGIS binary was compiled against (%d) doesn't support 'ST_AsAPNG' function (3.12.0+ required)",
	    POSTGIS_GDAL_VERSION);
	PG_RETURN_NULL();
#else
	return rtpg_anim_transfn(fcinfo, RTPG_ANIM_APNG, false);
#endif
}

PG_FUNCTION_INFO_V1(RASTER_asAPNG_opts_transfn);
Datum
RASTER_asAPNG_opts_transfn(PG_FUNCTION_ARGS)
{
#if POSTGIS_GDAL_VERSION < 31200
	elog(
	    ERROR,
	    "The GDAL version this PostGIS binary was compiled against (%d) doesn't support 'ST_AsAPNG' function (3.12.0+ required)",
	    POSTGIS_GDAL_VERSION);
	PG_RETURN_NULL();
#else
	return rtpg_anim_transfn(fcinfo, RTPG_ANIM_APNG, true);
#endif
}

PG_FUNCTION_INFO_V1(RASTER_asAPNG_finalfn);
Datum
RASTER_asAPNG_finalfn(PG_FUNCTION_ARGS)
{
#if POSTGIS_GDAL_VERSION < 31200
	elog(
	    ERROR,
	    "The GDAL version this PostGIS binary was compiled against (%d) doesn't support 'ST_AsAPNG' function (3.12.0+ required)",
	    POSTGIS_GDAL_VERSION);
	PG_RETURN_NULL();
#else
	rtpg_anim_state *state = (rtpg_anim_state *)PG_GETARG_POINTER(0);
	PG_RETURN_BYTEA_P(rtpg_apng_assemble(state));
#endif
}

PG_FUNCTION_INFO_V1(RASTER_asWebP_transfn);
Datum
RASTER_asWebP_transfn(PG_FUNCTION_ARGS)
{
	return rtpg_anim_transfn(fcinfo, RTPG_ANIM_WEBP, false);
}

PG_FUNCTION_INFO_V1(RASTER_asWebP_opts_transfn);
Datum
RASTER_asWebP_opts_transfn(PG_FUNCTION_ARGS)
{
	return rtpg_anim_transfn(fcinfo, RTPG_ANIM_WEBP, true);
}

PG_FUNCTION_INFO_V1(RASTER_asWebP_finalfn);
Datum
RASTER_asWebP_finalfn(PG_FUNCTION_ARGS)
{
	rtpg_anim_state *state = (rtpg_anim_state *)PG_GETARG_POINTER(0);
	PG_RETURN_BYTEA_P(rtpg_webp_assemble(state));
}

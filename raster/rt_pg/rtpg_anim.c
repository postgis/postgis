/*
 * Ordered raster animation export (APNG and lossless WebP) using GDAL.
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <postgres.h>
#include <fmgr.h>
#include <miscadmin.h>
#include <nodes/pg_list.h>
#include <utils/memutils.h>
#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <string.h>

#include "rtpostgis.h"

#define RTPG_WEBP_MAX_DIMENSION 16383
#define RTPG_APNG_MAX_DELAY_NUM 65535u
#define RTPG_PNG_SIG_LEN 8

static const uint8_t rtpg_png_sig[RTPG_PNG_SIG_LEN] = {
	0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a
};

static const uint8_t rtpg_png_iend[12] = {
	0x00, 0x00, 0x00, 0x00,
	'I', 'E', 'N', 'D',
	0xae, 0x42, 0x60, 0x82
};

typedef enum {
	RTPG_ANIM_APNG = 0,
	RTPG_ANIM_WEBP = 1
} rtpg_anim_kind;

typedef struct {
	uint16_t delay_num;
	uint16_t delay_den;
	uint32_t delay_ms;
	size_t size;
	uint8_t data[FLEXIBLE_ARRAY_MEMBER];
} rtpg_anim_frame;

typedef struct {
	rtpg_anim_kind kind;
	uint16_t width;
	uint16_t height;
	int32_t srid;
	uint16_t num_bands;
	rt_pixtype pixtypes[4];
	double transform[6];
	int64_t duration_ms;
	size_t total_size;
	List *frames;
} rtpg_anim_state;

typedef struct {
	size_t offset;
	uint32_t len;
} rtpg_chunk_span;

typedef struct {
	size_t ihdr_offset;
	rtpg_chunk_span *pre_idat;
	size_t n_pre_idat;
	rtpg_chunk_span *idats;
	size_t n_idats;
} rtpg_png_parsed;

typedef struct {
	rtpg_chunk_span *chunks;
	size_t n_chunks;
	size_t bitstream_size;
	bool has_alpha;
} rtpg_webp_parsed;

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
rtpg_anim_validate_bands(rtpg_anim_kind kind, rt_raster rast, rt_pixtype pixtypes[4], uint16_t *num_bands_out)
{
	uint16_t count = rt_raster_get_num_bands(rast);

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
			pixtypes[i] = pt;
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
		}
	}
	*num_bands_out = count;
}

static rtpg_anim_frame *
rtpg_anim_encode_frame(rtpg_anim_kind kind, rt_raster rast, MemoryContext context,
		       uint32_t delay_ms, uint16_t delay_num, uint16_t delay_den)
{
	const char *fn_name = rtpg_anim_name(kind);
	const char *driver = rtpg_anim_driver(kind);
	char *webp_opts[] = {(char *)"LOSSLESS=YES", NULL};
	char **opts = (kind == RTPG_ANIM_WEBP) ? webp_opts : NULL;
	uint8_t *gdal = NULL;
	uint64_t gdal_size = 0;
	rtpg_anim_frame *frame;

	rt_util_gdal_register_all(0);
	if (!rt_util_gdal_driver_registered(driver))
		elog(ERROR, "%s requires GDAL driver %s to be enabled in postgis.gdal_enabled_drivers",
		     fn_name, driver);

	gdal = rt_raster_to_gdal(rast, NULL, (char *)driver, opts, &gdal_size);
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
	frame->size = (size_t)gdal_size;
	memcpy(frame->data, gdal, (size_t)gdal_size);
	CPLFree(gdal);

	return frame;
}

static Datum
rtpg_anim_transfn(PG_FUNCTION_ARGS, rtpg_anim_kind kind)
{
	const char *fn_name = rtpg_anim_name(kind);
	MemoryContext context, old;
	rtpg_anim_state *state = PG_ARGISNULL(0) ? NULL : (rtpg_anim_state *)PG_GETARG_POINTER(0);
	rt_pgraster *serialized;
	rt_raster rast;
	uint16_t width, height, num_bands;
	int32_t srid;
	rt_pixtype pixtypes[4] = {PT_END, PT_END, PT_END, PT_END};
	double transform[6];
	uint32_t delay_ms = 0;
	uint16_t delay_num = 0, delay_den = 0;
	rtpg_anim_frame *frame;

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

	rtpg_anim_validate_bands(kind, rast, pixtypes, &num_bands);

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
		state = MemoryContextAllocZero(context, sizeof(*state));
		state->kind = kind;
		state->width = width;
		state->height = height;
		state->srid = srid;
		state->num_bands = num_bands;
		memcpy(state->pixtypes, pixtypes, sizeof(pixtypes));
		memcpy(state->transform, transform, sizeof(transform));
	}
	else
	{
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
	}

	frame = rtpg_anim_encode_frame(kind, rast, context, delay_ms, delay_num, delay_den);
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
rtpg_apng_write_fctl(uint8_t *dst, uint32_t seq, uint32_t width, uint32_t height,
		     uint16_t delay_num, uint16_t delay_den)
{
	uint8_t body[26];

	rtpg_write_be32(body + 0, seq);
	rtpg_write_be32(body + 4, width);
	rtpg_write_be32(body + 8, height);
	rtpg_write_be32(body + 12, 0);
	rtpg_write_be32(body + 16, 0);
	rtpg_write_be16(body + 20, delay_num);
	rtpg_write_be16(body + 22, delay_den);
	body[24] = 0; /* APNG_DISPOSE_OP_NONE */
	body[25] = 0; /* APNG_BLEND_OP_SOURCE */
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

		CHECK_FOR_INTERRUPTS();
		rtpg_png_parse(f->data, f->size, &parsed[idx]);
		if (idx > 0 &&
		    memcmp(frame0->data + parsed[0].ihdr_offset + 8,
			   f->data + parsed[idx].ihdr_offset + 8, 13) != 0)
			elog(ERROR, "ST_AsAPNG requires identical PNG headers across all frames");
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

	dst = rtpg_apng_write_fctl(dst, seq++, state->width, state->height,
				   frame0->delay_num, frame0->delay_den);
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
			dst = rtpg_apng_write_fctl(dst, seq++, state->width, state->height,
						   f->delay_num, f->delay_den);
			for (size_t i = 0; i < parsed[idx].n_idats; i++)
			{
				uint32_t idat_len = parsed[idx].idats[i].len;
				const uint8_t *idat_payload = f->data + parsed[idx].idats[i].offset + 8;
				uint32_t crc;

				if (seq == UINT32_MAX)
					elog(ERROR, "ST_AsAPNG sequence number overflow");
				rtpg_write_be32(dst, idat_len + 4);
				memcpy(dst + 4, "fdAT", 4);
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
	dst += sizeof(rtpg_png_iend);
	Assert((size_t)(dst - (uint8_t *)VARDATA(result)) == out_size);

	for (int k = 0; k < nframes; k++)
	{
		pfree(parsed[k].pre_idat);
		pfree(parsed[k].idats);
	}
	pfree(parsed);

	return result;
}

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
		rtpg_write_le24(dst + 8, 0); /* frame X / 2 */
		rtpg_write_le24(dst + 11, 0); /* frame Y / 2 */
		rtpg_write_le24(dst + 14, (uint32_t)state->width - 1u);
		rtpg_write_le24(dst + 17, (uint32_t)state->height - 1u);
		rtpg_write_le24(dst + 20, f->delay_ms);
		dst[23] = 0x02; /* disposal = none (0), blend = do not blend (1 << 1) */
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
	return rtpg_anim_transfn(fcinfo, RTPG_ANIM_APNG);
}

PG_FUNCTION_INFO_V1(RASTER_asAPNG_finalfn);
Datum
RASTER_asAPNG_finalfn(PG_FUNCTION_ARGS)
{
	rtpg_anim_state *state = (rtpg_anim_state *)PG_GETARG_POINTER(0);
	PG_RETURN_BYTEA_P(rtpg_apng_assemble(state));
}

PG_FUNCTION_INFO_V1(RASTER_asWebP_transfn);
Datum
RASTER_asWebP_transfn(PG_FUNCTION_ARGS)
{
	return rtpg_anim_transfn(fcinfo, RTPG_ANIM_WEBP);
}

PG_FUNCTION_INFO_V1(RASTER_asWebP_finalfn);
Datum
RASTER_asWebP_finalfn(PG_FUNCTION_ARGS)
{
	rtpg_anim_state *state = (rtpg_anim_state *)PG_GETARG_POINTER(0);
	PG_RETURN_BYTEA_P(rtpg_webp_assemble(state));
}

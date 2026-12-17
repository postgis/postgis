/*
 *
 * WKTRaster - Raster Types for PostGIS
 *
 * Copyright (C) 2011-2013 Regents of the University of California
 *   <bkpark@ucdavis.edu>
 * Copyright (C) 2010-2011 Jorge Arevalo <jorge.arevalo@deimos-space.com>
 * Copyright (C) 2010-2011 David Zwarg <dzwarg@azavea.com>
 * Copyright (C) 2009-2011 Pierre Racine <pierre.racine@sbf.ulaval.ca>
 * Copyright (C) 2009-2011 Mateusz Loskot <mateusz@loskot.net>
 * Copyright (C) 2008-2009 Sandro Santilli <strk@kbt.io>
 * Copyright (C) 2025-2026 Darafei Praliaskouski <me@komzpa.net>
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
#include "rt_serialize.h"

#include <inttypes.h>
#include <stdarg.h>

static rt_band rt_band_from_wkb_fail(rt_band band, char *errbuf, size_t errbuf_sz, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));

static rt_band
rt_band_from_wkb_fail(rt_band band, char *errbuf, size_t errbuf_sz, const char *fmt, ...)
{
	va_list ap;

	if (errbuf && errbuf_sz > 0)
	{
		va_start(ap, fmt);
		vsnprintf(errbuf, errbuf_sz, fmt, ap);
		va_end(ap);
	}
	rt_band_destroy(band);
	return NULL;
}

/* Read band from WKB as at start of band */
static rt_band
rt_band_from_wkb(uint16_t width,
		 uint16_t height,
		 const uint8_t **ptr,
		 const uint8_t *end,
		 uint8_t littleEndian,
		 char *errbuf,
		 size_t errbuf_sz)
{
	rt_band band = NULL;
	int pixbytes = 0;
	uint8_t type = 0;
	size_t sz = 0;
	size_t v = 0;

	assert(NULL != ptr);
	assert(NULL != end);

	band = rtalloc(sizeof(struct rt_band_t));
	if (!band)
		return rt_band_from_wkb_fail(
		    NULL, errbuf, errbuf_sz, "rt_band_from_wkb: Out of memory allocating rt_band during WKB parsing");
	memset(band, 0, sizeof(struct rt_band_t));
	band->ownsdata = 0; /* assume we don't own data */

	if (end - *ptr < 1)
		return rt_band_from_wkb_fail(band,
					     errbuf,
					     errbuf_sz,
					     "%s: Premature end of WKB on band reading (%s:%d)",
					     __func__,
					     __FILE__,
					     __LINE__);
	type = read_uint8(ptr);

	band->pixtype = type & BANDTYPE_PIXTYPE_MASK;
	if (band->pixtype > PT_64BF)
		return rt_band_from_wkb_fail(
		    band, errbuf, errbuf_sz, "%s: Invalid pixtype %d", __func__, band->pixtype);
	pixbytes = rt_pixtype_size(band->pixtype);
	if (pixbytes < 1)
		return rt_band_from_wkb_fail(
		    band, errbuf, errbuf_sz, "%s: Invalid pixtype %d", __func__, band->pixtype);
	band->offline = BANDTYPE_IS_OFFDB(type) ? 1 : 0;
	band->hasnodata = BANDTYPE_HAS_NODATA(type) ? 1 : 0;
	band->isnodata = band->hasnodata ? (BANDTYPE_IS_NODATA(type) ? 1 : 0) : 0;
	band->width = width;
	band->height = height;

	RASTER_DEBUGF(3,
		      " Band pixtype:%s, offline:%d, hasnodata:%d",
		      rt_pixtype_name(band->pixtype),
		      band->offline,
		      band->hasnodata);

	/* A zero-width or zero-height inline band ends after its NoData value. */
	if (pixbytes > end - *ptr)
		return rt_band_from_wkb_fail(
		    band, errbuf, errbuf_sz, "%s: Premature end of WKB on band novalue reading", __func__);

	/* Read nodata value */
	switch (band->pixtype)
	{
	case PT_1BB: {
		band->nodataval = ((int)read_uint8(ptr)) & 0x01;
		break;
	}
	case PT_2BUI: {
		band->nodataval = ((int)read_uint8(ptr)) & 0x03;
		break;
	}
	case PT_4BUI: {
		band->nodataval = ((int)read_uint8(ptr)) & 0x0F;
		break;
	}
	case PT_8BSI: {
		band->nodataval = read_int8(ptr);
		break;
	}
	case PT_8BUI: {
		band->nodataval = read_uint8(ptr);
		break;
	}
	case PT_16BSI: {
		band->nodataval = read_int16(ptr, littleEndian);
		break;
	}
	case PT_16BUI: {
		band->nodataval = read_uint16(ptr, littleEndian);
		break;
	}
	case PT_32BSI: {
		band->nodataval = read_int32(ptr, littleEndian);
		break;
	}
	case PT_32BUI: {
		band->nodataval = read_uint32(ptr, littleEndian);
		break;
	}
	case PT_16BF: {
		band->nodataval = rt_util_float16_to_float(read_uint16(ptr, littleEndian));
		break;
	}
	case PT_32BF: {
		band->nodataval = read_float32(ptr, littleEndian);
		break;
	}
	case PT_64BF: {
		band->nodataval = read_float64(ptr, littleEndian);
		break;
	}
	default: {
		return rt_band_from_wkb_fail(
		    band, errbuf, errbuf_sz, "rt_band_from_wkb: Unknown pixeltype %d", band->pixtype);
	}
	}

	RASTER_DEBUGF(3, " Nodata value: %g, pixbytes: %d, ptr @ %p, end @ %p", band->nodataval, pixbytes, *ptr, end);

	if (band->offline)
	{
		if (end - *ptr <= 1)
			return rt_band_from_wkb_fail(band,
						     errbuf,
						     errbuf_sz,
						     "%s: Premature end of WKB on offline band number reading (%s:%d)",
						     __func__,
						     __FILE__,
						     __LINE__);

		band->data.offline.bandNum = read_int8(ptr);
		band->data.offline.mem = NULL;

		{
			const uint8_t *pathend;

			/* Check for a NULL terminator without reading past end. */
			pathend = memchr(*ptr, '\0', rt_util_size_from_signed(end - *ptr));
			if (!pathend)
				return rt_band_from_wkb_fail(band,
							     errbuf,
							     errbuf_sz,
							     "%s: Premature end of WKB on band offline path reading",
							     __func__);
			sz = rt_util_size_from_signed(pathend - *ptr);

			/* we never own offline band data */
			band->ownsdata = 0;

			band->data.offline.path = rtalloc(sz + 1);
			if (!band->data.offline.path)
				return rt_band_from_wkb_fail(band,
							     errbuf,
							     errbuf_sz,
							     "%s: Out of memory allocating for offline path of band",
							     __func__);

			memcpy(band->data.offline.path, *ptr, sz);
			band->data.offline.path[sz] = '\0';

			RASTER_DEBUGF(3, "OFFDB band path is %s (size is %zu)", band->data.offline.path, sz);

			*ptr += sz + 1;

			/* TODO: How could we know if the offline band is a nodata band? */
			/* trust in the force */
			/*band->isnodata = FALSE;*/
		}

		return band;
	}

	/* This is an on-disk band */
	if (width > 0 && height > 0 && (size_t)width * height > SIZE_MAX / (size_t)pixbytes)
		return rt_band_from_wkb_fail(
		    band, errbuf, errbuf_sz, "%s: Band dimensions overflow buffer size", __func__);
	sz = (size_t)width * height * (size_t)pixbytes;
	if (sz > rt_util_size_from_signed(end - *ptr))
		return rt_band_from_wkb_fail(band,
					     errbuf,
					     errbuf_sz,
					     "%s: Premature end of WKB on band data reading (%s:%d)",
					     __func__,
					     __FILE__,
					     __LINE__);

	/* Inline bands need a non-NULL data pointer even if malloc(0) returns NULL. */
	band->data.mem = rtalloc(sz ? sz : 1);
	if (!band->data.mem)
		return rt_band_from_wkb_fail(
		    band, errbuf, errbuf_sz, "rt_band_from_wkb: Out of memory during band creation in WKB parser");

	band->ownsdata = 1;
	if (!sz)
		return band;

	memcpy(band->data.mem, *ptr, sz);
	*ptr += sz;

	/* Should now flip values if > 8bit and
	 * littleEndian != isMachineLittleEndian */
	if (pixbytes > 1)
	{
		if (isMachineLittleEndian() != littleEndian)
		{
			void (*flipper)(uint8_t *) = 0;
			uint8_t *flipme = NULL;

			if (pixbytes == 2)
				flipper = flip_endian_16;
			else if (pixbytes == 4)
				flipper = flip_endian_32;
			else if (pixbytes == 8)
				flipper = flip_endian_64;
			else
				return rt_band_from_wkb_fail(
				    band, errbuf, errbuf_sz, "rt_band_from_wkb: Unexpected pix bytes %d", pixbytes);

			flipme = band->data.mem;
			sz = (size_t)width * height;
			for (v = 0; v < sz; ++v)
			{
				flipper(flipme);
				flipme += pixbytes;
			}
		}
	}
	/* And should check for invalid values for < 8bit types */
	else if (band->pixtype == PT_1BB || band->pixtype == PT_2BUI || band->pixtype == PT_4BUI)
	{
		uint8_t maxVal = band->pixtype == PT_1BB ? 1 : (band->pixtype == PT_2BUI ? 3 : 15);
		uint8_t val;

		sz = (size_t)width * height;
		for (v = 0; v < sz; ++v)
		{
			val = ((uint8_t *)band->data.mem)[v];
			if (val > maxVal)
				return rt_band_from_wkb_fail(band,
							     errbuf,
							     errbuf_sz,
							     "rt_band_from_wkb: Invalid value %d for pixel of type %s",
							     val,
							     rt_pixtype_name(band->pixtype));
		}
	}

	/* And we should check if the band is a nodata band */
	/* TODO: No!! This is too slow */
	/*rt_band_check_is_nodata(band);*/

	return band;
}

/* -4 for size, +1 for endian */
#define RT_WKB_HDR_SZ (sizeof(struct rt_raster_serialized_t) - 4 + 1)

static rt_raster
rt_raster_from_wkb_internal(const uint8_t *wkb, uint32_t wkbsize, int strict)
{
	const uint8_t *ptr = wkb;
	const uint8_t *wkbend = NULL;
	rt_raster rast = NULL;
	uint8_t endian = 0;
	uint16_t version = 0;

	assert(NULL != ptr);

	/* Check that wkbsize is >= sizeof(rt_raster_serialized) */
	if (wkbsize < RT_WKB_HDR_SZ)
	{
		rterror("rt_raster_from_wkb: wkb size (%" PRIu32 ") < min size (%zu)", wkbsize, RT_WKB_HDR_SZ);
		return NULL;
	}
	wkbend = wkb + wkbsize;

	RASTER_DEBUGF(3, "Parsing header from wkb position %zu (expected 0)", d_binptr_to_pos(ptr, wkbend, wkbsize));

	CHECK_BINPTR_POSITION(ptr, wkbend, wkbsize, 0);

	/* Read endianness */
	endian = *ptr;
	ptr += 1;
	if (strict && endian > 1)
	{
		rterror("rt_raster_from_wkb: Invalid endianness %d", endian);
		return NULL;
	}

	/* Read version of protocol */
	version = read_uint16(&ptr, endian);
	if (version != 0)
	{
		rterror("rt_raster_from_wkb: WKB version %d unsupported", version);
		return NULL;
	}

	/* Read other components of raster header */
	rast = rtalloc(sizeof(*rast));
	if (!rast)
	{
		rterror("rt_raster_from_wkb: Out of memory allocating raster for wkb input");
		return NULL;
	}

	rast->numBands = read_uint16(&ptr, endian);
	rast->scaleX = read_float64(&ptr, endian);
	rast->scaleY = read_float64(&ptr, endian);
	rast->ipX = read_float64(&ptr, endian);
	rast->ipY = read_float64(&ptr, endian);
	rast->skewX = read_float64(&ptr, endian);
	rast->skewY = read_float64(&ptr, endian);
	rast->srid = clamp_srid(read_int32(&ptr, endian));
	rast->width = read_uint16(&ptr, endian);
	rast->height = read_uint16(&ptr, endian);

	/* Consistency checking, should have been checked before */
	assert(ptr <= wkbend);

	RASTER_DEBUGF(3, "rt_raster_from_wkb: Raster numBands: %d", rast->numBands);
	RASTER_DEBUGF(3, "rt_raster_from_wkb: Raster scale: %gx%g", rast->scaleX, rast->scaleY);
	RASTER_DEBUGF(3, "rt_raster_from_wkb: Raster ip: %gx%g", rast->ipX, rast->ipY);
	RASTER_DEBUGF(3, "rt_raster_from_wkb: Raster skew: %gx%g", rast->skewX, rast->skewY);
	RASTER_DEBUGF(3, "rt_raster_from_wkb: Raster srid: %d", rast->srid);
	RASTER_DEBUGF(3, "rt_raster_from_wkb: Raster dims: %dx%d", rast->width, rast->height);
	RASTER_DEBUGF(3,
		      "Parsing raster header finished at wkb position %zu (expected 61)",
		      d_binptr_to_pos(ptr, wkbend, wkbsize));

	CHECK_BINPTR_POSITION(ptr, wkbend, wkbsize, 61);

	/* Read all bands of raster */
	if (rast->numBands)
	{
		rast->bands = (rt_band *)rtalloc(sizeof(rt_band) * rast->numBands);
		if (!rast->bands)
		{
			rt_raster_destroy(rast);
			rterror("rt_raster_from_wkb: Out of memory allocating bands for WKB raster decoding");
			return NULL;
		}

		/* ptr should now point to start of first band */
		/* we should have checked this before */
		assert(ptr <= wkbend);

		for (uint32_t i = 0; i < rast->numBands; ++i)
		{
			char band_err[256] = "";
			rt_band band;

			RASTER_DEBUGF(
			    3, "Parsing band %u from wkb position %zu", i, d_binptr_to_pos(ptr, wkbend, wkbsize));

			band = rt_band_from_wkb(
			    rast->width, rast->height, &ptr, wkbend, endian, band_err, sizeof(band_err));
			if (!band)
			{
				/* Only the first i slots hold bands. Release them before rterror can longjmp. */
				rast->numBands = i;
				rt_raster_destroy_with_bands(rast);
				rterror("%s",
					band_err[0] ? band_err : "rt_raster_from_wkb: Error reading WKB form of band");
				return NULL;
			}

			band->raster = rast;
			rast->bands[i] = band;
		}
	}
	else
	{
		rast->bands = NULL;
	}

	/* Here ptr should have been left to right after last used byte */
	if (ptr != wkbend)
	{
		if (strict)
		{
			size_t delta = (size_t)(ptr < wkbend ? wkbend - ptr : ptr - wkbend);
			int unparsed = (ptr < wkbend);

			rt_raster_destroy_with_bands(rast);
			if (unparsed)
				rterror("rt_raster_from_wkb: %zu bytes of WKB remained unparsed", delta);
			else
				rterror("rt_raster_from_wkb: We parsed %zu bytes more than available", delta);
			return NULL;
		}

		if (ptr < wkbend)
			rtwarn("%zu bytes of WKB remained unparsed", (size_t)(wkbend - ptr));
		else
			rtwarn("We parsed %zu bytes more then available!", (size_t)(ptr - wkbend));
	}

	return rast;
}

rt_raster
rt_raster_from_wkb(const uint8_t *wkb, uint32_t wkbsize)
{ return rt_raster_from_wkb_internal(wkb, wkbsize, FALSE); }

rt_raster
rt_raster_from_wkb_strict(const uint8_t *wkb, uint32_t wkbsize)
{ return rt_raster_from_wkb_internal(wkb, wkbsize, TRUE); }

rt_raster
rt_raster_from_hexwkb(const char *hexwkb, uint32_t hexwkbsize)
{
	rt_raster ret = NULL;
	uint8_t *wkb = NULL;
	uint32_t wkbsize = 0;
	uint32_t i = 0;

	assert(NULL != hexwkb);

	RASTER_DEBUGF(3, "input wkb: %s", hexwkb);
	RASTER_DEBUGF(3, "input wkbsize: %d", hexwkbsize);

	if (hexwkbsize % 2)
	{
		rterror("rt_raster_from_hexwkb: Raster HEXWKB input must have an even number of characters");
		return NULL;
	}
	wkbsize = hexwkbsize / 2;

	wkb = rtalloc(wkbsize);
	if (!wkb)
	{
		rterror("rt_raster_from_hexwkb: Out of memory allocating memory for decoding HEXWKB");
		return NULL;
	}

	/* parse full hex */
	for (i = 0; i < wkbsize; ++i)
	{
		wkb[i] = parse_hex((char *)&(hexwkb[i * 2]));
	}

	ret = rt_raster_from_wkb(wkb, wkbsize);
	rtdealloc(wkb); /* as long as rt_raster_from_wkb copies memory */

	return ret;
}

static uint32_t
rt_raster_wkb_size(rt_raster raster, int outasin)
{
	size_t size = RT_WKB_HDR_SZ;

	assert(raster);

	for (uint32_t i = 0; i < raster->numBands; ++i)
	{
		rt_band band = raster->bands[i];
		int pixbytes = rt_pixtype_size_for(__func__, band->pixtype);
		size_t payload;
		size_t overhead;

		if (pixbytes < 1)
			return 0;

		overhead = 1 + rt_util_size_from_signed(pixbytes); /* type byte and nodata */
		if (!outasin && band->offline)
		{
			overhead += 2; /* band number and path terminator */
			payload = strlen(band->data.offline.path);
		}
		else if (!rt_band_data_size(__func__, raster->width, raster->height, pixbytes, SIZE_MAX, &payload))
			return 0;

		if (!rt_util_size_add(&size, overhead, UINT32_MAX) || !rt_util_size_add(&size, payload, UINT32_MAX))
		{
			rterror("%s: Raster WKB size exceeds maximum representable size", __func__);
			return 0;
		}
	}

	return (uint32_t)size;
}

/**
 * Return this raster in WKB form
 *
 * @param raster : the raster
 * @param outasin : if TRUE, out-db bands are treated as in-db
 * @param wkbsize : will be set to the size of returned wkb form
 *
 * @return WKB of raster or NULL on error
 */
uint8_t *
rt_raster_to_wkb(rt_raster raster, int outasin, uint32_t *wkbsize)
{

#if POSTGIS_DEBUG_LEVEL > 0
	const uint8_t *wkbend = NULL;
#endif

	uint8_t *wkb = NULL;
	uint8_t *ptr = NULL;
	uint8_t littleEndian = isMachineLittleEndian();

	assert(NULL != raster);
	assert(NULL != wkbsize);

	/* Fail before sizing an in-db representation from dimensions when an
	 * out-db source cannot be read. */
	if (outasin)
	{
		for (uint32_t i = 0; i < raster->numBands; ++i)
		{
			rt_band band = raster->bands[i];
			if (band->offline && !rt_band_get_data(band))
				return NULL;
		}
	}

	RASTER_DEBUG(2, "rt_raster_to_wkb: about to call rt_raster_wkb_size");

	*wkbsize = rt_raster_wkb_size(raster, outasin);
	RASTER_DEBUGF(3, "rt_raster_to_wkb: found size: %u", *wkbsize);
	if (*wkbsize == 0)
		return NULL;

	wkb = (uint8_t *)rtalloc(*wkbsize);
	if (!wkb)
	{
		rterror("rt_raster_to_wkb: Out of memory allocating WKB for raster");
		return NULL;
	}

	ptr = wkb;

#if POSTGIS_DEBUG_LEVEL > 2
	wkbend = ptr + (*wkbsize);
#endif
	RASTER_DEBUGF(
	    3, "Writing raster header to wkb on position %zu (expected 0)", d_binptr_to_pos(ptr, wkbend, *wkbsize));

	/* Write endianness */
	*ptr = littleEndian;
	ptr += 1;

	/* Write version(size - (end - ptr)) */
	write_uint16(&ptr, littleEndian, 0);

	/* Copy header (from numBands up) */
	memcpy(ptr, &(raster->numBands), sizeof(struct rt_raster_serialized_t) - 6);
	ptr += sizeof(struct rt_raster_serialized_t) - 6;

	RASTER_DEBUGF(
	    3, "Writing bands header to wkb position %zu (expected 61)", d_binptr_to_pos(ptr, wkbend, *wkbsize));

	/* Serialize bands now */
	for (uint32_t i = 0; i < raster->numBands; ++i)
	{
		rt_band band = raster->bands[i];
		rt_pixtype pixtype = band->pixtype;
		int pixbytes = rt_pixtype_size_for(__func__, pixtype);

		RASTER_DEBUGF(3, "Writing WKB for band %u", i);
		RASTER_DEBUGF(3, "Writing band pixel type to wkb position %zu", d_binptr_to_pos(ptr, wkbend, *wkbsize));

		if (pixbytes < 1)
		{
			rtdealloc(wkb);
			return NULL;
		}

		/* Add band type */
		*ptr = band->pixtype;
		if (!outasin && band->offline)
			*ptr |= BANDTYPE_FLAG_OFFDB;
		if (band->hasnodata)
			*ptr |= BANDTYPE_FLAG_HASNODATA;
		if (band->isnodata)
			*ptr |= BANDTYPE_FLAG_ISNODATA;
		ptr += 1;

#if 0
		/* no padding required for WKB */
		/* Add padding (if needed) */
		if (pixbytes > 1) {
			memset(ptr, '\0', pixbytes - 1);
			ptr += pixbytes - 1;
		}
		/* Consistency checking (ptr is pixbytes-aligned) */
		assert(!(((uint64_t) ptr) % pixbytes));
#endif

		RASTER_DEBUGF(3, "Writing band nodata to wkb position %zu", d_binptr_to_pos(ptr, wkbend, *wkbsize));

		/* Add nodata value */
		switch (pixtype)
		{
		case PT_1BB:
		case PT_2BUI:
		case PT_4BUI:
		case PT_8BUI: {
			uint8_t v = band->nodataval;
			*ptr = v;
			ptr += 1;
			break;
		}
		case PT_8BSI: {
			int8_t v = band->nodataval;
			*ptr = (uint8_t)v;
			ptr += 1;
			break;
		}
		case PT_16BSI: {
			int16_t v = band->nodataval;
			memcpy(ptr, &v, 2);
			ptr += 2;
			break;
		}
		case PT_16BUI: {
			uint16_t v = band->nodataval;
			memcpy(ptr, &v, 2);
			ptr += 2;
			break;
		}
		case PT_32BSI: {
			int32_t v = band->nodataval;
			memcpy(ptr, &v, 4);
			ptr += 4;
			break;
		}
		case PT_32BUI: {
			uint32_t v = band->nodataval;
			memcpy(ptr, &v, 4);
			ptr += 4;
			break;
		}
		case PT_16BF: {
			uint16_t v = rt_util_float_to_float16((float)band->nodataval);
			memcpy(ptr, &v, 2);
			ptr += 2;
			break;
		}
		case PT_32BF: {
			float v = band->nodataval;
			memcpy(ptr, &v, 4);
			ptr += 4;
			break;
		}
		case PT_64BF: {
			memcpy(ptr, &band->nodataval, 8);
			ptr += 8;
			break;
		}
		default:
			rterror("rt_raster_to_wkb: Fatal error caused by unknown pixel type. Aborting.");
			rtdealloc(wkb);
			abort(); /* shouldn't happen */
			return 0;
		}

#if 0
		/* no padding for WKB */
		/* Consistency checking (ptr is pixbytes-aligned) */
		assert(!((uint64_t) ptr % pixbytes));
#endif

		if (!outasin && band->offline)
		{
			/* Write band number */
			*ptr = band->data.offline.bandNum;
			ptr += 1;

			/* Write path */
			strcpy((char *)ptr, band->data.offline.path);
			ptr += strlen(band->data.offline.path) + 1;
		}
		else
		{
			/* Write data */
			size_t datasize;
			if (!rt_band_data_size(__func__, raster->width, raster->height, pixbytes, SIZE_MAX, &datasize))
			{
				rtdealloc(wkb);
				return NULL;
			}
			RASTER_DEBUGF(4, "rt_raster_to_wkb: Copying %zu bytes", datasize);

			{
				void *data = rt_band_get_data(band);
				if (datasize > 0 && !data)
				{
					rterror("rt_raster_to_wkb: Could not read offline band data");
					rtdealloc(wkb);
					return NULL;
				}
				if (datasize > 0)
					memcpy(ptr, data, datasize);
			}

			ptr += datasize;
		}

#if 0
		/* no padding for WKB */
		/* Pad up to 8-bytes boundary */
		while ((uint64_t) ptr % 8) {
			*ptr = 0;
			++ptr;
		}

		/* Consistency checking (ptr is pixbytes-aligned) */
		assert(!((uint64_t) ptr % pixbytes));
#endif
	}

	return wkb;
}

char *
rt_raster_to_hexwkb(rt_raster raster, int outasin, uint32_t *hexwkbsize)
{
	uint8_t *wkb = NULL;
	char *hexwkb = NULL;
	uint32_t wkbsize = 0;
	size_t hexsize;
	size_t allocsize;

	assert(raster);
	assert(hexwkbsize);
	*hexwkbsize = 0;

	RASTER_DEBUG(2, "rt_raster_to_hexwkb: calling rt_raster_to_wkb");

	wkb = rt_raster_to_wkb(raster, outasin, &wkbsize);

	RASTER_DEBUG(3, "rt_raster_to_hexwkb: rt_raster_to_wkb returned");
	if (!wkb)
		return NULL;

	allocsize = 1; /* trailing NUL */
	if (!rt_util_size_mul(wkbsize, 2, &hexsize) || !rt_util_size_add(&allocsize, hexsize, UINT32_MAX))
	{
		rterror("%s: Raster hex WKB size exceeds maximum representable size", __func__);
		rtdealloc(wkb);
		return NULL;
	}
	hexwkb = rtalloc(allocsize);
	if (!hexwkb)
	{
		rterror("rt_raster_to_hexwkb: Out of memory hexifying raster WKB");
		rtdealloc(wkb);
		return NULL;
	}
	*hexwkbsize = (uint32_t)hexsize;

	/* Copy one pair per input byte. memcpy keeps the character order on either
	 * endian and lets the compiler load and store the pair together.
	 */
	static const char hexpairs[] =
	    "000102030405060708090A0B0C0D0E0F"
	    "101112131415161718191A1B1C1D1E1F"
	    "202122232425262728292A2B2C2D2E2F"
	    "303132333435363738393A3B3C3D3E3F"
	    "404142434445464748494A4B4C4D4E4F"
	    "505152535455565758595A5B5C5D5E5F"
	    "606162636465666768696A6B6C6D6E6F"
	    "707172737475767778797A7B7C7D7E7F"
	    "808182838485868788898A8B8C8D8E8F"
	    "909192939495969798999A9B9C9D9E9F"
	    "A0A1A2A3A4A5A6A7A8A9AAABACADAEAF"
	    "B0B1B2B3B4B5B6B7B8B9BABBBCBDBEBF"
	    "C0C1C2C3C4C5C6C7C8C9CACBCCCDCECF"
	    "D0D1D2D3D4D5D6D7D8D9DADBDCDDDEDF"
	    "E0E1E2E3E4E5E6E7E8E9EAEBECEDEEEF"
	    "F0F1F2F3F4F5F6F7F8F9FAFBFCFDFEFF";
	for (size_t i = 0; i < wkbsize; i++)
		memcpy(hexwkb + 2 * i, hexpairs + 2 * wkb[i], 2);
	hexwkb[hexsize] = '\0';

	rtdealloc(wkb); /* we don't need this anymore */

	RASTER_DEBUGF(3, "rt_raster_to_hexwkb: output wkb: %s", hexwkb);
	return hexwkb;
}

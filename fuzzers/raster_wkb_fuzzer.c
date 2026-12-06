/******************************************************************************
 *
 * Project:  PostGIS
 * Purpose:  Fuzz raster WKB and HEXWKB input and canonical WKB round trips
 *
 *****************************************************************************
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 *****************************************************************************
 */

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "librtcore.h"

static void
rt_message_handler_noop(const char *fmt, va_list ap)
{
	(void)fmt;
	(void)ap;
}

static void
rt_error_handler(const char *fmt, va_list ap)
{
	(void)fmt;
	(void)ap;
	/* Raster core reports parse errors through this callback and then returns
	 * through its normal cleanup path; do not longjmp across its allocations.
	 */
}

int
LLVMFuzzerInitialize(int *argc, char ***argv)
{
	(void)argc;
	(void)argv;
	rt_set_handlers(malloc, realloc, free, rt_error_handler, rt_message_handler_noop, rt_message_handler_noop);
	return 0;
}

static void
destroy_raster_with_bands(rt_raster raster)
{
	if (!raster)
		return;

	for (uint16_t i = 0; i < rt_raster_get_num_bands(raster); i++)
		rt_band_destroy(rt_raster_get_band(raster, i));
	rt_raster_destroy(raster);
}

static void
check_wkb_roundtrip(const uint8_t *data, uint32_t size)
{
	rt_raster raster = rt_raster_from_wkb(data, size);
	if (!raster)
		return;

	uint32_t encoded_size = 0;
	/* Keep out-db bands as file references; materializing them would turn this
	 * WKB parser fuzzer into a GDAL file-opening fuzzer. */
	uint8_t *encoded = rt_raster_to_wkb(raster, FALSE, &encoded_size);
	destroy_raster_with_bands(raster);
	if (!encoded)
		return;

	raster = rt_raster_from_wkb(encoded, encoded_size);
	destroy_raster_with_bands(raster);
	rtdealloc(encoded);
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size > 100000 || size > UINT32_MAX)
		return 0;

	check_wkb_roundtrip(data, (uint32_t)size);

	/* HEXWKB is fuzzed as its own byte input so odd lengths and non-hex bytes
	 * reach the same parser used by raster text input.
	 */
	rt_raster raster = rt_raster_from_hexwkb((const char *)data, (uint32_t)size);
	destroy_raster_with_bands(raster);
	return 0;
}

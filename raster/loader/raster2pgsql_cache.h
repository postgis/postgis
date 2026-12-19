/*
 * PostGIS raster loader cache sizing
 * Copyright 2026 Darafei Praliaskouski <me@komzpa.net>
 * Licensed under the GNU General Public License, version 2 or later.
 */

#ifndef RASTER2PGSQL_CACHE_H
#define RASTER2PGSQL_CACHE_H

#include <stdbool.h>
#include <stdint.h>

/* Leave usable RAM for GDAL decoding, tile buffers and other processes. */
static inline uint64_t
raster2pgsql_cache_limit(uint64_t current, uint64_t usable_ram, bool user_configured)
{
	uint64_t limit = usable_ram / 4;
	return user_configured || limit < current ? current : limit;
}

/* Count the working set for one band, bounded by the remaining cache budget. */
static inline uint64_t
raster2pgsql_cache_band_size(uint32_t width,
			     uint32_t height,
			     uint32_t tile_height,
			     uint32_t block_width,
			     uint32_t block_height,
			     uint32_t pixel_bytes,
			     bool aligned,
			     uint64_t budget)
{
	uint64_t columns, image_rows, last, rows, blocks, pixels, per_block;
	/* Allow for GDAL's cache bookkeeping and allocation alignment per block. */
	const uint64_t overhead = 256;

	if (!width || !height || !tile_height || !block_width || !block_height || !pixel_bytes)
		return 0;

	columns = ((uint64_t)width + block_width - 1) / block_width;
	image_rows = ((uint64_t)height + block_height - 1) / block_height;
	/* A tile row starting inside a source block can straddle an extra block. */
	last = (uint64_t)tile_height - 1 + (aligned ? 0 : block_height - 1);
	rows = last / block_height + 1;
	blocks = columns * (rows < image_rows ? rows : image_rows);
	pixels = (uint64_t)block_width * block_height;
	per_block = budget / blocks;
	if (per_block < overhead || pixels > (per_block - overhead) / pixel_bytes)
		return budget;

	return blocks * (pixels * pixel_bytes + overhead);
}

#endif

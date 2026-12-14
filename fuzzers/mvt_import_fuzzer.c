/******************************************************************************
 *
 * Project:  PostGIS
 * Purpose:  Fuzz Mapbox Vector Tile 2.x decoding and inverse projection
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

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#ifdef HAVE_LIBPROTOBUF
#include "fuzzer_jmp.h"
#include "liblwgeom.h"
#include "mvt_decode.h"

static postgis_fuzzer_jmp_buf mvt_fuzzer_jmp_buf;
static VectorTile__Tile *mvt_fuzzer_current_tile = NULL;
static void **mvt_fuzzer_ptrs = NULL;
static size_t mvt_fuzzer_count = 0;
static size_t mvt_fuzzer_capacity = 0;

static int
mvt_fuzzer_track_add(void *ptr)
{
	void **new_ptrs;
	size_t new_capacity;

	if (mvt_fuzzer_count == mvt_fuzzer_capacity)
	{
		new_capacity = mvt_fuzzer_capacity ? mvt_fuzzer_capacity * 2 : 64;
		new_ptrs = (void **)realloc(mvt_fuzzer_ptrs, new_capacity * sizeof(void *));
		if (!new_ptrs)
			return 0;
		mvt_fuzzer_ptrs = new_ptrs;
		mvt_fuzzer_capacity = new_capacity;
	}
	mvt_fuzzer_ptrs[mvt_fuzzer_count++] = ptr;
	return 1;
}

static void
mvt_fuzzer_track_remove(void *ptr)
{
	for (size_t i = 0; i < mvt_fuzzer_count; i++)
	{
		if (mvt_fuzzer_ptrs[i] == ptr)
		{
			mvt_fuzzer_ptrs[i] = mvt_fuzzer_ptrs[--mvt_fuzzer_count];
			return;
		}
	}
}

static void
mvt_fuzzer_cleanup_allocations(void)
{
	for (size_t i = 0; i < mvt_fuzzer_count; i++)
		free(mvt_fuzzer_ptrs[i]);
	mvt_fuzzer_count = 0;
}

static void *
mvt_fuzzer_malloc(size_t size)
{
	void *ptr = malloc(size);
	if (ptr && !mvt_fuzzer_track_add(ptr))
	{
		free(ptr);
		return NULL;
	}
	return ptr;
}

static void *
mvt_fuzzer_realloc(void *ptr, size_t size)
{
	void *new_ptr;

	if (!ptr)
		return mvt_fuzzer_malloc(size);
	if (size == 0)
	{
		mvt_fuzzer_track_remove(ptr);
		free(ptr);
		return NULL;
	}
	new_ptr = realloc(ptr, size);
	if (!new_ptr)
		return NULL;
	for (size_t i = 0; i < mvt_fuzzer_count; i++)
	{
		if (mvt_fuzzer_ptrs[i] == ptr)
		{
			mvt_fuzzer_ptrs[i] = new_ptr;
			return new_ptr;
		}
	}
	if (!mvt_fuzzer_track_add(new_ptr))
	{
		free(new_ptr);
		return NULL;
	}
	return new_ptr;
}

static void
mvt_fuzzer_free(void *ptr)
{
	if (!ptr)
		return;
	mvt_fuzzer_track_remove(ptr);
	free(ptr);
}

static void
mvt_fuzzer_notice_reporter(const char *fmt, va_list ap)
{
	(void)fmt;
	(void)ap;
}

static void
mvt_fuzzer_error_reporter(const char *fmt, va_list ap)
{
	(void)fmt;
	(void)ap;
	mvt_fuzzer_cleanup_allocations();
	POSTGIS_FUZZER_LONGJMP(mvt_fuzzer_jmp_buf);
}

int
LLVMFuzzerInitialize(int *argc, char ***argv)
{
	(void)argc;
	(void)argv;
	lwgeom_set_handlers(mvt_fuzzer_malloc,
			    mvt_fuzzer_realloc,
			    mvt_fuzzer_free,
			    mvt_fuzzer_error_reporter,
			    mvt_fuzzer_notice_reporter);
	return 0;
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static const GBOX web_mercator_bounds = {
	    .flags = 0,
	    .xmin = -20037508.342789244,
	    .xmax = 20037508.342789244,
	    .ymin = -20037508.342789244,
	    .ymax = 20037508.342789244,
	};

	if (size > 100000)
		return 0;

	if (POSTGIS_FUZZER_SETJMP(mvt_fuzzer_jmp_buf))
	{
		if (mvt_fuzzer_current_tile)
		{
			vector_tile__tile__free_unpacked(mvt_fuzzer_current_tile, NULL);
			mvt_fuzzer_current_tile = NULL;
		}
		mvt_fuzzer_cleanup_allocations();
		return 0;
	}

	mvt_fuzzer_current_tile = vector_tile__tile__unpack(NULL, size, data);
	if (!mvt_fuzzer_current_tile)
		return 0;

	for (size_t i = 0; i < mvt_fuzzer_current_tile->n_layers; i++)
	{
		const VectorTile__Tile__Layer *layer = mvt_fuzzer_current_tile->layers[i];
		if (!layer || layer->version != 2 || !layer->extent)
			continue;
		for (size_t j = 0; j < layer->n_features; j++)
		{
			const VectorTile__Tile__Feature *feature = layer->features[j];
			const char *err = NULL;
			LWGEOM *geom;

			if (!feature)
				continue;
			(void)mvt_validate_feature_tags(layer, feature, NULL, &err);
			geom = mvt_decode_geometry(feature, 65536, NULL, &err);
			if (!geom)
				continue;
			(void)mvt_unproject_geometry(geom, &web_mercator_bounds, layer->extent, 3857, &err);
			lwgeom_free(geom);
		}
	}

	vector_tile__tile__free_unpacked(mvt_fuzzer_current_tile, NULL);
	mvt_fuzzer_current_tile = NULL;
	mvt_fuzzer_cleanup_allocations();
	return 0;
}
#else
int
LLVMFuzzerInitialize(int *argc, char ***argv)
{
	(void)argc;
	(void)argv;
	return 0;
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	(void)data;
	(void)size;
	return 0;
}
#endif

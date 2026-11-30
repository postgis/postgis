/******************************************************************************
 *
 * Project:  PostGIS
 * Purpose:  Fuzz KMeans cluster assignment invariants for valid geometries
 *
 ****************************************************************************
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 ****************************************************************************/

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

extern "C" {
#include "geos_stub.h"
#include "proj_stub.h"
}

#include "liblwgeom_fuzzer.hpp"

extern "C" int
LLVMFuzzerInitialize(int * /*argc*/, char *** /*argv*/)
{
	postgis_lwgeom_fuzzer_initialize();
	return 0;
}

extern "C" int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size > 1024 * 1024)
		return 0;

	if (!POSTGIS_LWGEOM_FUZZER_SETJMP())
	{
		LWGEOM *input = lwgeom_from_wkb(data, size, LW_PARSER_CHECK_NONE);
		if (input && !lwgeom_is_empty(input))
		{
			const LWGEOM *geoms[64];
			uint32_t n = 0;
			if (lwgeom_is_collection(input))
			{
				const LWCOLLECTION *collection = lwgeom_as_lwcollection(input);
				for (uint32_t i = 0; i < collection->ngeoms && n < 64; i++)
					if (lwgeom_get_type(collection->geoms[i]) == POINTTYPE &&
					    !lwgeom_is_empty(collection->geoms[i]))
						geoms[n++] = collection->geoms[i];
			}
			else if (lwgeom_get_type(input) == POINTTYPE)
				geoms[n++] = input;

			if (n)
			{
				uint32_t k = (data[size - 1] % n) + 1;
				int *clusters = lwgeom_cluster_kmeans(geoms, n, k, 0.0);
				if (clusters)
				{
					/* Invariant: every non-empty input geometry has a cluster id in [0, k). */
					for (uint32_t i = 0; i < n; i++)
						if (clusters[i] < 0 || (uint32_t)clusters[i] >= k)
						{
							fprintf(stderr,
								"KMeans returned a cluster id outside [0, k)\n");
							abort();
						}
					lwfree(clusters);
				}
			}
			lwgeom_free(input);
		}
	}
	postgis_lwgeom_fuzzer_cleanup_allocations();
	return 0;
}

/******************************************************************************
 *
 * Project:  PostGIS
 * Purpose:  Fuzzer for WKB geometry round-trip invariants
 *
 ******************************************************************************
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
#include <string.h>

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
		if (input)
		{
			lwvarlena_t *first = lwgeom_to_wkb_varlena(input, WKB_NDR | WKB_EXTENDED);
			LWGEOM *decoded = NULL;
			if (first)
				decoded = lwgeom_from_wkb(
				    (uint8_t *)first->data, LWSIZE_GET(first->size) - LWVARHDRSZ, LW_PARSER_CHECK_NONE);
			if (decoded)
			{
				lwvarlena_t *second = lwgeom_to_wkb_varlena(decoded, WKB_NDR | WKB_EXTENDED);
				/* Invariant: canonical WKB is byte-identical after one decode/encode cycle. */
				if (!second || LWSIZE_GET(second->size) != LWSIZE_GET(first->size) ||
				    memcmp(first->data, second->data, LWSIZE_GET(first->size) - LWVARHDRSZ) != 0)
				{
					fprintf(stderr, "WKB canonical round trip changed the encoded geometry\n");
					abort();
				}
				lwfree(second);
			}
			lwgeom_free(decoded);
			lwfree(first);
			lwgeom_free(input);
		}
	}
	postgis_lwgeom_fuzzer_cleanup_allocations();
	return 0;
}

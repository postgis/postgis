/******************************************************************************
 *
 * Project:  PostGIS
 * Purpose:  Fuzzer for COLLADA XML import and export round-trip
 *
 ******************************************************************************
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public Licence. See the COPYING file.
 *
 ****************************************************************************/

#include <stddef.h>
#include <stdint.h>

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

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *buf, size_t len);

int
LLVMFuzzerTestOneInput(const uint8_t *buf, size_t len)
{
	if (!POSTGIS_LWGEOM_FUZZER_SETJMP())
	{
		LWGEOM *lwgeom = lwgeom_from_collada(reinterpret_cast<const char *>(buf), len, 0);
		if (lwgeom != NULL)
		{
			lwvarlena_t *exported = lwgeom_to_collada(lwgeom, 15);
			lwfree(exported);
			lwgeom_free(lwgeom);
		}
	}
	postgis_lwgeom_fuzzer_cleanup_allocations();
	return 0;
}

/**********************************************************************
 *
 * PostGIS Raster loader
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#include "raster2pgsql.h"
#include "lwascii.h"
#ifdef POSTGIS_PGSQL_VERSION
#include <libpq-fe.h>
#endif

#ifdef POSTGIS_PGSQL_VERSION
void
rtloader_ascii_strtolower_encoding(char *str, int encoding)
{
	while (*str)
	{
		int width = PQmblenBounded(str, encoding);
		if (width == 1)
			*str = lw_ascii_tolower(*str);
		str += width;
	}
}
#endif

void
rtloader_ascii_strtolower(char *str)
{
#ifdef POSTGIS_PGSQL_VERSION
	rtloader_ascii_strtolower_encoding(str, PQenv2encoding());
#else
	/* Without PostgreSQL support, preserve non-ASCII bytes unchanged. */
	while (*str)
	{
		if ((unsigned char)*str < 0x80)
			*str = lw_ascii_tolower(*str);
		str++;
	}
#endif
}

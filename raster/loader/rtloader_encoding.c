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
#include <string.h>
#ifdef POSTGIS_PGSQL_VERSION
#include <libpq-fe.h>
#endif

/* On Unix a backslash is part of the filename. Windows accepts either
 * separator, including paths with a mixture of both. */
const char *
rtloader_basename(const char *path)
{
	const char *slash = strrchr(path, '/');
	const char *name = slash ? slash + 1 : path;
#ifdef _WIN32
	slash = strrchr(name, '\\');
	if (slash)
		name = slash + 1;
#endif
	return name;
}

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

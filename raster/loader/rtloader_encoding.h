/**********************************************************************
 *
 * PostGIS Raster loader
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#ifndef RTLOADER_ENCODING_H
#define RTLOADER_ENCODING_H

void rtloader_ascii_strtolower(char *str);
const char *rtloader_basename(const char *path);

#ifdef POSTGIS_PGSQL_VERSION
void rtloader_ascii_strtolower_encoding(char *str, int encoding);
#endif

#endif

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

#include <stdbool.h>
#include <stddef.h>

void rtloader_ascii_strtolower(char *str);
int rtloader_client_encoding(void);
size_t rtloader_client_char_width(const char *str, int encoding);
bool rtloader_identifiers_equal(const char *a, const char *b, int encoding);
const char *rtloader_basename(const char *path);

#ifdef POSTGIS_PGSQL_VERSION
void rtloader_ascii_strtolower_encoding(char *str, int encoding);
#endif

#endif

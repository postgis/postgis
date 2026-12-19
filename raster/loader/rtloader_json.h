/**********************************************************************
 *
 * PostGIS Raster loader
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#ifndef RTLOADER_JSON_H
#define RTLOADER_JSON_H

#include "stringbuffer.h"
#include "cpl_hash_set.h"

void rtloader_json_escape(stringbuffer_t *json, const char *str, size_t length);
void rtloader_json_document(stringbuffer_t *json, const char *str);
void rtloader_json_domain(stringbuffer_t *json, const char *domain, char **items);
void rtloader_json_tags(stringbuffer_t *json, CPLHashSet *root_keys, char **defaults, char **exif);

#endif

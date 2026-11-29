/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#ifndef PGIS_PROJ_H
#define PGIS_PROJ_H

#include <proj.h>

bool pgis_proj_file_policy_available(void);
PJ_CONTEXT *pgis_proj_context(void);
PJ_CONTEXT *pgis_proj_context_for_role(bool can_read_files);
bool pgis_proj_can_read_server_files(void);
PJ_CONTEXT *pgis_proj_text_context(void);

#endif

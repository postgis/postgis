/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 *
 * PostGIS is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 2 of the License, or
 * (at your option) any later version.
 *
 * PostGIS is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with PostGIS.  If not, see <http://www.gnu.org/licenses/>.
 *
 **********************************************************************
 *
 * Copyright (C) 2010 Sandro Santilli <strk@kbt.io>
 *
 **********************************************************************/


#include "postgres.h"
#include "fmgr.h"
#include "utils/builtins.h"

#include "../postgis_config.h"
#include "lwgeom_geos.h"
#include "lwgeom_pg.h"

#define RELATE_MATCH_ERROR_SIZE 256

/* GEOS calls this before returning its error sentinel. Report the SQL error
 * after releasing the context, outside the GEOS stack. */
static void
relate_match_error(const char *message, void *userdata)
{ strlcpy(userdata, message, RELATE_MATCH_ERROR_SIZE); }

Datum ST_RelateMatch(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_RelateMatch);
Datum
ST_RelateMatch(PG_FUNCTION_ARGS)
{
	text *mat_text = PG_GETARG_TEXT_PP(0);
	text *pat_text = PG_GETARG_TEXT_PP(1);
	char *mat = text_to_cstring(mat_text);
	char *pat = text_to_cstring(pat_text);
	char error[RELATE_MATCH_ERROR_SIZE] = "";
	GEOSContextHandle_t ctx = GEOS_init_r();
	int result;

	if (!ctx)
		elog(ERROR, "Could not initialize GEOS context");

	GEOSContext_setErrorMessageHandler_r(ctx, relate_match_error, error);
	result = GEOSRelatePatternMatch_r(ctx, mat, pat);
	GEOS_finish_r(ctx);

	pfree(mat);
	pfree(pat);
	PG_FREE_IF_COPY(mat_text, 0);
	PG_FREE_IF_COPY(pat_text, 1);

	if (result == 2)
	{
		lwpgerror("GEOSRelatePatternMatch: %s", error);
		PG_RETURN_NULL();
	}

	PG_RETURN_BOOL(result);
}

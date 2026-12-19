/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * https://postgis.net
 * Copyright 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This is free software; you can redistribute it and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#include "postgres.h"
#include "mb/pg_wchar.h"

#include "../postgis_config.h"
#include "lwgeom_pg.h"
#include "liblwgeom.h"
#include "liblwgeom_internal.h"

Datum ST_GeomFromCollada(PG_FUNCTION_ARGS);

PG_FUNCTION_INFO_V1(ST_GeomFromCollada);
Datum
ST_GeomFromCollada(PG_FUNCTION_ARGS)
{
	text *input;
	int32_t srid;
	size_t len;
	unsigned char *bytes;
	unsigned char *utf8;
	pgis_xml_parse_ctx *ctx;
	const char *errdetail = NULL;
	LWGEOM *geom;
	GSERIALIZED *result;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	input = PG_GETARG_TEXT_PP(0);
	srid = clamp_srid(PG_GETARG_INT32(1));
	len = VARSIZE_ANY_EXHDR(input);
	bytes = (unsigned char *)VARDATA_ANY(input);

	utf8 = pg_do_encoding_conversion(bytes, (int)len, GetDatabaseEncoding(), PG_UTF8);
	if (utf8 != bytes)
		len = strlen((const char *)utf8);

	ctx = pgis_xml_parse_begin();
	geom = lwgeom_from_collada_internal(
	    (const char *)utf8, len, srid, &errdetail, pgis_xml_parse_set_cleanup, ctx);
	result = pgis_xml_parse_finish(ctx, geom);

	if (utf8 != bytes)
		pfree(utf8);
	PG_FREE_IF_COPY(input, 0);

	if (!result)
	{
		if (errdetail && strcmp(errdetail, "could not allocate XML parser") == 0)
			ereport(ERROR, (errcode(ERRCODE_OUT_OF_MEMORY), errmsg("could not allocate XML parser")));
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("invalid COLLADA document"),
			 errdetail_internal("%s", errdetail ? errdetail : "invalid COLLADA document")));
	}

	PG_RETURN_POINTER(result);
}

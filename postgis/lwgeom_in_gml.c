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
 * Copyright 2009 - 2010 Oslandia
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 **********************************************************************/

#include "postgres.h"
#include "executor/spi.h"
#include "miscadmin.h"

#include "../postgis_config.h"
#include "lwgeom_pg.h"
#include "lwgeom_cache.h"
#include "pgis_proj.h"
#include "liblwgeom.h"

Datum geom_from_gml(PG_FUNCTION_ARGS);

static PJ_CONTEXT *
pgis_gml_proj_context(void *userdata)
{
	(void)userdata;
	return pgis_proj_context();
}

/**
 * Look up the SRID and resolve axis order for authority URNs.
 * Short EPSG identifiers always use XY, so they only need the existence check.
 */
static bool
pgis_gml_lookup_srs(void *userdata, int32_t srid, bool authority_order, bool *reverse_axis)
{
	char query[256];
	int err;
	bool found;

	(void)userdata;
	postgis_initialize_cache();

	if (SPI_connect() != SPI_OK_CONNECT)
		lwpgerror("Could not connect to SPI manager");

	snprintf(query, sizeof(query), "SELECT srtext FROM %s WHERE srid=%d", postgis_spatial_ref_sys(), srid);
	err = SPI_execute(query, true, 1);
	if (err < 0)
		lwpgerror("Error looking up GML coordinate system (%d)", err);

	found = SPI_processed > 0;
	*reverse_axis =
	    found && authority_order &&
	    !postgis_srs_axis_order_is_gis_friendly(SPI_getvalue(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 1));
	SPI_finish();
	return found;
}

/**
 * Parse a GML geometry fragment and return a serialized PostGIS geometry.
 */
PG_FUNCTION_INFO_V1(geom_from_gml);
Datum
geom_from_gml(PG_FUNCTION_ARGS)
{
	text *xml_input;
	int32_t root_srid;
	pgis_xml_parse_ctx *ctx;
	LWGEOM *lwgeom;
	GSERIALIZED *geom;
	LWGML_OPTIONS opts = {0};

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	xml_input = PG_GETARG_TEXT_PP(0);
	root_srid = PG_GETARG_INT32(1);

	/* Release foreign libxml2/PROJ handles via MemoryContext reset callback, not PG_TRY (#6165). */
	ctx = pgis_xml_parse_begin();
	opts.userdata = ctx;
	opts.lookup_srs = pgis_gml_lookup_srs;
	opts.proj_context = pgis_gml_proj_context;
	opts.check_stack = check_stack_depth;
	opts.set_cleanup = pgis_xml_parse_set_cleanup;

	lwgeom = lwgeom_from_gml_opts(VARDATA_ANY(xml_input), VARSIZE_ANY_EXHDR(xml_input), &opts);
	if (lwgeom && root_srid != SRID_UNKNOWN)
		lwgeom->srid = root_srid;

	geom = pgis_xml_parse_finish(ctx, lwgeom);
	PG_FREE_IF_COPY(xml_input, 0);
	if (!geom)
		PG_RETURN_NULL();

	PG_RETURN_POINTER(geom);
}

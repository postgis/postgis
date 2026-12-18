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
 **********************************************************************/

#include "postgres.h"

#include "../postgis_config.h"
#include "lwgeom_pg.h"
#include "liblwgeom.h"
#include "liblwgeom_internal.h"

Datum ST_GeomFromMARC21(PG_FUNCTION_ARGS);

PG_FUNCTION_INFO_V1(ST_GeomFromMARC21);
Datum
ST_GeomFromMARC21(PG_FUNCTION_ARGS)
{
	text *xml_input;
	pgis_xml_parse_ctx *ctx;
	LWGEOM *lwgeom;
	GSERIALIZED *geom;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	xml_input = PG_GETARG_TEXT_PP(0);
	ctx = pgis_xml_parse_begin();
	lwgeom = lwgeom_from_marc21_internal(
	    VARDATA_ANY(xml_input), VARSIZE_ANY_EXHDR(xml_input), pgis_xml_parse_set_cleanup, ctx);
	geom = pgis_xml_parse_finish(ctx, lwgeom);
	PG_FREE_IF_COPY(xml_input, 0);
	if (!geom)
		PG_RETURN_NULL();

	PG_RETURN_POINTER(geom);
}

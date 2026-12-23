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
 * Copyright 2008 Paul Ramsey <pramsey@cleverelephant.ca>
 *
 **********************************************************************/


#ifndef LWGEOM_GEOS_H_
#define LWGEOM_GEOS_H_ 1

#include "../liblwgeom/lwgeom_geos.h" /* for GEOSGeom */
#include "liblwgeom.h" /* for GSERIALIZED */
#include "lwgeom_pg.h" /* for lwpgerror */
#include "utils/array.h" /* for ArrayType */

/*
** Public prototypes for GEOS utility functions.
*/

GSERIALIZED *GEOS2POSTGIS(GEOSGeom geom, uint8_t want3d);
GEOSGeometry *POSTGIS2GEOS(const GSERIALIZED *g);
GEOSGeometry** ARRAY2GEOS(ArrayType* array, uint32_t nelems, int* is3d, int* srid);
LWGEOM** ARRAY2LWGEOM(ArrayType* array, uint32_t nelems, int* is3d, int* srid);

Datum geos_intersects(PG_FUNCTION_ARGS);
Datum geos_intersection(PG_FUNCTION_ARGS);
Datum geos_difference(PG_FUNCTION_ARGS);
Datum geos_geomunion(PG_FUNCTION_ARGS);
Datum LWGEOM_area_polygon(PG_FUNCTION_ARGS);
Datum LWGEOM_mindistance2d(PG_FUNCTION_ARGS);
Datum ST_3DDistance(PG_FUNCTION_ARGS);


/* Return NULL on GEOS error
 *
 * Prints error message only if it was not for interruption, in which
 * case we let PostgreSQL deal with the error.
 */
static inline Datum
handle_geos_error(FunctionCallInfo fcinfo, const char *label)
{
	if (!strstr(lwgeom_geos_errmsg, "InterruptedException"))
		lwpgerror("%s: %s", label, lwgeom_geos_errmsg);
	PG_RETURN_NULL();
}

#if POSTGIS_DEBUG_LEVEL > 0
static inline void
postgis_geos_debug_wkt(int level,
		       const char *file,
		       const char *func,
		       int line,
		       const char *prefix,
		       const GEOSGeometry *g)
{
	char *wkt = GEOSGeomToWKT_r(lwgeom_geos_context(), g);
	postgis_debug(level, file, func, line, "%s%s", prefix ? prefix : "", wkt ? wkt : "(null)");
	if (wkt)
		GEOSFree_r(lwgeom_geos_context(), wkt);
}

#define POSTGIS_GEOS_DEBUG_WKT(level, prefix, g) \
	(__extension__({ \
		const int dbg_lvl_ = (level); \
		((POSTGIS_DEBUG_LEVEL >= dbg_lvl_ && message_level_is_interesting(postgis_debug_elevel(dbg_lvl_))) \
		     ? postgis_geos_debug_wkt(dbg_lvl_, __FILE__, __func__, __LINE__, (prefix), (g)) \
		     : (void)0); \
	}))
#else
#define POSTGIS_GEOS_DEBUG_WKT(level, prefix, g) ((void)0)
#endif

#endif /* LWGEOM_GEOS_H_ */

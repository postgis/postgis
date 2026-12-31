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
 * Copyright 2011 Sandro Santilli <strk@kbt.io>
 * Copyright 2018 Darafei Praliaskouski <me@komzpa.net>
 *
 **********************************************************************/

#ifndef _LWGEOM_GEOS_H
#define _LWGEOM_GEOS_H 1

#if POSTGIS_GEOS_VERSION < 31300
/* See https://github.com/libgeos/geos/pull/1097 */
typedef void (*GEOSMessageHandler)(const char *fmt, ...) __attribute__ (( format(printf, 1, 2) ));
#endif

#define GEOS_USE_ONLY_R_API
#include "geos_c.h"

#include "liblwgeom.h"
#include "lwgeom_log.h"
#include "lwunionfind.h"

/*
** Public prototypes for GEOS utility functions.
*/
LWGEOM* GEOS2LWGEOM(const GEOSGeometry* geom, uint8_t want3d);
GEOSGeometry* LWGEOM2GEOS(const LWGEOM* g, uint8_t autofix);
GEOSGeometry *lwmpoly_to_geos_checked(const LWCOLLECTION *polygons);
GEOSGeometry* GBOX2GEOS(const GBOX* g);
GEOSGeometry* make_geos_point(double x, double y);
GEOSGeometry* make_geos_segment(double x1, double y1, double x2, double y2);
void geos_destroy_array(size_t count, GEOSGeometry *const *geoms);

int cluster_intersecting(GEOSGeometry **geoms, uint32_t num_geoms, GEOSGeometry ***clusterGeoms, uint32_t *num_clusters);
int union_intersecting_pairs(GEOSGeometry** geoms, uint32_t num_geoms, UNIONFIND* uf);
int union_related_pairs(GEOSGeometry** geoms, uint32_t num_geoms, const char* im, UNIONFIND* uf);
int union_geography_pairs(LWGEOM **geoms, uint32_t count, UNIONFIND *uf, const SPHEROID *spheroid, double tolerance);
int cluster_geography(LWGEOM **geoms,
		      uint32_t count,
		      const SPHEROID *spheroid,
		      double tolerance,
		      LWGEOM ***clusters,
		      uint32_t *nclusters);
int cluster_within_distance(LWGEOM **geoms, uint32_t num_geoms, double tolerance, LWGEOM ***clusterGeoms, uint32_t *num_clusters);
int union_dbscan(LWGEOM **geoms,
		 uint32_t num_geoms,
		 UNIONFIND *uf,
		 double eps,
		 uint32_t min_points,
		 uint8_t **is_in_cluster_ret);

/* The PostgreSQL callers own the index so they can also free it on ERROR. */
struct DBSCANIndex;
struct DBSCANIndex *dbscan_index_create(void);
void dbscan_index_destroy(struct DBSCANIndex *index);
int union_dbscan_with_index(struct DBSCANIndex *index,
			    LWGEOM **geoms,
			    uint32_t num_geoms,
			    UNIONFIND *uf,
			    double eps,
			    uint32_t min_points,
			    uint8_t **in_a_cluster_ret);
int cluster_within_distance_with_index(struct DBSCANIndex *index,
				       LWGEOM **geoms,
				       uint32_t num_geoms,
				       double tolerance,
				       LWGEOM ***clusterGeoms,
				       uint32_t *num_clusters);

POINTARRAY* ptarray_from_GEOSCoordSeq(const GEOSCoordSequence* cs, uint8_t want3d);

GEOSContextHandle_t lwgeom_geos_context(void);
void lwgeom_geos_init(GEOSMessageHandler notice);
void lwgeom_geos_finish(void);
extern _Thread_local char lwgeom_geos_errmsg[];
extern void lwgeom_geos_error(const char* fmt, ...) __attribute__ ((format (printf, 1, 2)));


/*
 * Debug macros
 */
#if POSTGIS_DEBUG_LEVEL > 0

static inline void
lwdebug_geos(const char *file, const char *func, int line, const GEOSGeometry *geom, const char *msg)
{
	GEOSWKTWriter *wktwriter = GEOSWKTWriter_create_r(lwgeom_geos_context());
	char *wkt = GEOSWKTWriter_write_r(lwgeom_geos_context(), wktwriter, geom);
	lwdebug(1, "[%s:%s:%d] %s (GEOS): %s", file, func, line, msg, wkt);
	GEOSFree_r(lwgeom_geos_context(), wkt);
	GEOSWKTWriter_destroy_r(lwgeom_geos_context(), wktwriter);
}

/* Display a notice and a WKT representation of a geometry
 * at the given debug level */
#define LWDEBUGGEOS(level, geom, msg) \
	((POSTGIS_DEBUG_LEVEL >= (level)) ? lwdebug_geos(__FILE__, __func__, __LINE__, (geom), (msg)) : (void)0)

#else /* POSTGIS_DEBUG_LEVEL <= 0 */

/* Empty prototype that can be optimised away by the compiler
 * for non-debug builds */
#define LWDEBUGGEOS(level, geom, msg) \
        ((void) 0)

#endif /*POSTGIS_DEBUG_LEVEL <= 0 */

#endif /* _LWGEOM_GEOS_H */

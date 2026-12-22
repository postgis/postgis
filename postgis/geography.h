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
 * Copyright 2009 Paul Ramsey <pramsey@cleverelephant.ca>
 *
 **********************************************************************/

/**********************************************************************
**  Useful functions for all GSERIALIZED handlers.
**  TODO: Move to common.h in pgcommon
*/

/* Default distance in meters for geography_intersects. */
#define GEOGRAPHY_INTERSECTS_TOLERANCE 5e-14

/* A distance threshold defines the entire connected-component graph. */
void geography_cluster_check_tolerance(double tolerance, const double *previous);

/* Check that the typmod matches the flags on the lwgeom */
GSERIALIZED *postgis_valid_typmod(GSERIALIZED *gser, int32_t typmod);
/* Check that the type is legal in geography (no curves please!) */
void geography_valid_type(uint8_t type);
/* Compute centroid point for a geography geometry (NULL if empty/degenerate) */
LWPOINT *geography_centroid_point(const LWGEOM *lwgeom, bool use_spheroid, const char *caller);

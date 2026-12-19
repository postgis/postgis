/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Decode Mapbox Vector Tile 2.x geometries and properties without PostgreSQL dependencies. */

#ifndef MVT_DECODE_H
#define MVT_DECODE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "liblwgeom.h"
#include "vector_tile.pb-c.h"

typedef void (*mvt_interrupt_cb)(void);

LWGEOM *mvt_decode_geometry(const VectorTile__Tile__Feature *feature,
			    size_t max_points,
			    mvt_interrupt_cb check_interrupt,
			    const char **err);

bool mvt_unproject_geometry(LWGEOM *geom, const GBOX *bounds, uint32_t extent, int32_t srid, const char **err);

bool mvt_validate_feature_tags(const VectorTile__Tile__Layer *layer,
			       const VectorTile__Tile__Feature *feature,
			       mvt_interrupt_cb check_interrupt,
			       const char **err);

#endif

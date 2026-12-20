/**********************************************************************
 * PostGIS - Spatial Types for PostgreSQL
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 * Distributed under the GNU General Public Licence. See COPYING.
 **********************************************************************/
#ifndef LWT_REPAIR_PATCH_H
#define LWT_REPAIR_PATCH_H

#include "liblwgeom_topo.h"
#define LWT_REPAIR_DEFAULT_MAX_ELEMENTS 4096

/* Borrowed arrays. Include endpoint nodes and fixed context. IDs are
 * positive. NULL flags mean all false. referenced marks externally used
 * nodes, e.g. nodes in TopoGeometry relations. All geometries share SRID
 * and dimensionality (XY or XYZ). Face and next-edge fields are ignored. */
typedef struct {
	const LWT_ISO_NODE *nodes;
	uint32_t nnodes;
	const LWT_ISO_EDGE *edges;
	uint32_t nedges;
	const bool *fixed;
	const bool *referenced;
	bool hasz;
	bool snap_close;
} LWT_REPAIR_INPUT;

/* NULL selects 4096 elements and 2^24 segment pairs. Callers may
 * lower either ceiling. Each array and each input/output segment count
 * is capped separately. The pair ceiling applies to each noding or
 * verification pass (S * (S + N)) and each symmetric certificate. */
typedef struct {
	uint32_t max_elements;
	uint64_t max_segment_pairs;
} LWT_REPAIR_LIMITS;

typedef enum
{
	LWT_REPAIR_OK,
	LWT_REPAIR_INVALID,
	LWT_REPAIR_Z_CONFLICT,
	LWT_REPAIR_ENDPOINT,
	LWT_REPAIR_NONREPRESENTABLE,
	LWT_REPAIR_FIXED,
	LWT_REPAIR_NONPLANAR,
	LWT_REPAIR_DISPLACEMENT,
	LWT_REPAIR_LIMIT
} LWT_REPAIR_STATUS;

typedef struct {
	LWT_ELEMID old_node, new_node;
	LWPOINT *geom;
} LWT_REPAIR_NODE;

typedef struct {
	LWT_ELEMID old_edge, new_edge_slot;
	uint32_t ordinal;
	int8_t direction;
	double source_start, source_end, displacement;
} LWT_REPAIR_EDGE;

/* Complete geometric replacement, including unchanged rows. New nodes
 * have old_node = 0. Negative IDs are local slots, independent of direction.
 * An edge_map row references edges[].edge_id. Ordinals start at 1 in old
 * traversal order. Reverse the rows and negate direction for a negative
 * reference. Source positions are original zero-based vertex indices plus
 * segment fraction. Displacement is a certified upper bound in XY units.
 * A zero-length edge absorbed into its endpoint has no descendants. */
typedef struct {
	LWT_REPAIR_STATUS status;
	LWT_ELEMID id1, id2;
	LWT_REPAIR_NODE *node_map;
	uint32_t nnode_map;
	LWT_ISO_EDGE *edges;
	uint32_t nedges;
	LWT_REPAIR_EDGE *edge_map;
	uint32_t nedge_map;
} LWT_REPAIR_PATCH;

/* Always initializes result. On refusal only status and offending IDs
 * are populated. Release owned output with _lwt_FreeRepairPatch. */
bool _lwt_PlanRepairPatch(const LWT_REPAIR_INPUT *input,
			  double tolerance,
			  const LWT_REPAIR_LIMITS *limits,
			  LWT_REPAIR_PATCH *result);
/* Replay and compare the canonical plan including signed traversal. */
bool _lwt_CheckRepairPatch(const LWT_REPAIR_INPUT *input, const LWT_REPAIR_PATCH *patch, double tolerance);
void _lwt_FreeRepairPatch(LWT_REPAIR_PATCH *patch);

/*
 * RepairPlanPatch implements topology._RepairPlanPatch in PostgreSQL.
 * Parallel arrays describe nodes (id, geometry, referenced) and edges
 * (id, start node, end node, geometry, fixed), followed by hasz and tolerance.
 *
 * The JSONB result carries the numeric status, id1 and id2, and arrays of
 * node_map, edges and edge_map records. IDs are integers and geometries are
 * hex-encoded little-endian EWKB. A refusal leaves all three arrays empty.
 * Planning reads no tables and allocates no persistent IDs.
 */
#endif

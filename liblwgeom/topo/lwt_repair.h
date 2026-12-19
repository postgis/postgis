/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 *
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#ifndef LWT_REPAIR_H
#define LWT_REPAIR_H

#include "liblwgeom_topo.h"

/*
 * Face repair planning.
 *
 * The planner trusts edge geometry and next_left_edge/next_right_edge,
 * and rebuilds the faces around a set of seed edges from them. It only
 * reads the topology: new faces get the symbolic identifiers -1, -2, ...
 * and applying the plan is left to the caller.
 *
 * A cell is a counterclockwise ring (its shell) plus the clockwise and
 * zero-area rings directly inside it. The region read is closed over
 * face labels: when a ring of it carries a bounded face label, every
 * edge labelled with that face is read too. The other sides of the
 * edges read are walked to know where they lie, without following their
 * labels. The universal face is never enumerated, and what lies beyond
 * is assumed valid.
 *
 * What an old face was is told by the edges that separate it from
 * another face. An edge with one label on both sides separates nothing:
 * the cells on its sides were parts of one old face, whoever the label
 * names. An edge with two labels puts each of them on the cell of its
 * side. The universe is the universal face, and a face that is not read
 * is what it says. The labels put on one old region form a group:
 *
 *  - one face owns the cells it alone is put on: KEEP, or SPLIT,
 *  - several faces put on one cell and nowhere else are a MERGE,
 *  - a shell that was a part of the universal face is a CREATE,
 *  - a face named on no separating side owns nothing: ORPHAN,
 *  - anything else contradicts the old labels and is refused, unless
 *    no face of the group is in a TopoGeometry.
 *
 * For an old face or a merge group F this is the cell membership x with
 * x(universe) = 0 and, over every edge,
 *   x(left cell) - x(right cell) = [left label in F] - [right label in F]
 * accepted only when it exists, is 0 or 1 everywhere, and no other
 * face has a cell of it.
 *
 * A shell taken from the universal face or from a face that is not read
 * is searched by its box for the rings lying in it, as their labels
 * cannot find them.
 */

typedef enum
{
	/* next_left_edge/next_right_edge close no ring at edge_id, or one
	 * without area that is not a tree of edges walked around, or the
	 * edge has no geometry or a negative identifier */
	LWT_REPAIR_BAD_RING = 1,
	/* more than max_edges edges are needed */
	LWT_REPAIR_EDGE_LIMIT,
	/* face_id is put on cells together with other faces: several faces
	 * on several cells, or on the cell of a face that is not read.
	 * edge_id is where face_id demands a cell. */
	LWT_REPAIR_AMBIGUOUS,
	/* the boundary of face_id does not close: a cell of it was the
	 * universal face too. edge_id is the smallest edge that joins them
	 * or puts the face on the universe. */
	LWT_REPAIR_OPEN_BOUNDARY,
	/* face_id owns no cell and cannot be retired, as a TopoGeometry is
	 * made of it. edge_id is the smallest edge naming it. */
	LWT_REPAIR_ORPHAN_REFERENCED
} LWT_REPAIR_REASON;

typedef enum
{
	/* new_face is old_face */
	LWT_REPAIR_KEEP = 1,
	/* old_face is the union of its SPLIT new faces */
	LWT_REPAIR_SPLIT,
	/* new_face is the union of its MERGE old faces */
	LWT_REPAIR_MERGE,
	/* old_face is in no TopoGeometry and owns no cell, what is left of
	 * it lies in new_face */
	LWT_REPAIR_ORPHAN,
	/* new_face was a part of the universal face, old_face is 0 */
	LWT_REPAIR_CREATE,
	/* old_face keeps the cell where it labels the longest shell part */
	LWT_REPAIR_EVIDENCE
} LWT_REPAIR_ROLE;

/*
 * A face row to insert, or one whose mbr is to update. A row to insert
 * is a new face (face_id < 0) or an old one that is kept and has no
 * row (face_id > 0).
 */
typedef struct {
	LWT_ELEMID face_id;
	GBOX mbr;
	bool insert;
} LWT_REPAIR_FACE;

/* An edge with the face labels it shall have */
typedef struct {
	LWT_ELEMID edge_id;
	LWT_ELEMID face_left;
	LWT_ELEMID face_right;
} LWT_REPAIR_FACE_EDGE;

typedef struct {
	LWT_ELEMID old_face;
	LWT_ELEMID new_face;
	LWT_REPAIR_ROLE role;
} LWT_REPAIR_LINEAGE;

/* face_id and edge_id are 0 when the reason has none */
typedef struct {
	LWT_REPAIR_REASON reason;
	LWT_ELEMID face_id;
	LWT_ELEMID edge_id;
} LWT_REPAIR_REFUSAL;

/*
 * All arrays are sorted: faces by face_id, retired ascending, edges by
 * edge_id, lineage by (old_face, new_face), refusals by (face_id, edge_id).
 *
 * A plan is refused as a whole: when num_refusals is not 0 every other
 * array is empty. BAD_RING and EDGE_LIMIT have no face.
 */
typedef struct {
	LWT_REPAIR_FACE *faces;
	uint64_t num_faces;
	/* old faces to delete once edges and lineage are applied */
	LWT_ELEMID *retired;
	uint64_t num_retired;
	LWT_REPAIR_FACE_EDGE *edges;
	uint64_t num_edges;
	LWT_REPAIR_LINEAGE *lineage;
	uint64_t num_lineage;
	LWT_REPAIR_REFUSAL *refusals;
	uint64_t num_refusals;
} LWT_REPAIR_PLAN;

/*
 * Plan the repair of the faces around the given edges.
 *
 * @param seed_edges edges whose face labels are suspect
 * @param unreferenced_faces faces no TopoGeometry is made of. Only these
 *        may be retired without a cell, and only among them may shell
 *        length settle what would otherwise be refused.
 * @param max_edges how many edges may be kept, 0 for the built-in bound.
 *        Edges are fetched by identifier only while they fit. The edges
 *        of a face come in one backend result, which is checked while it
 *        is read, and a box is never asked for more than fit.
 *
 * @return the plan, to release with _lwt_RepairPlanFree,
 *         or NULL after lwerror on backend failure
 */
LWT_REPAIR_PLAN *_lwt_RepairPlanFaces(LWT_TOPOLOGY *topo,
				      const LWT_ELEMID *seed_edges,
				      uint64_t num_seed_edges,
				      const LWT_ELEMID *unreferenced_faces,
				      uint64_t num_unreferenced_faces,
				      uint64_t max_edges);

LWT_REPAIR_PLAN *_lwt_RepairPlanFacesForBatch(LWT_TOPOLOGY *topo,
					      const LWT_ELEMID *seed_edges,
					      uint64_t num_seed_edges,
					      uint64_t max_edges);

void _lwt_RepairPlanFree(LWT_REPAIR_PLAN *plan);

#endif /* LWT_REPAIR_H */

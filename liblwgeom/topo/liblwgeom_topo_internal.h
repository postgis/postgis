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
 * Copyright (C) 2015 Sandro Santilli <strk@kbt.io>
 *
 **********************************************************************/

#ifndef LIBLWGEOM_TOPO_INTERNAL_H
#define LIBLWGEOM_TOPO_INTERNAL_H 1

#include "../postgis_config.h"

#include "liblwgeom.h"
#include "liblwgeom_topo.h"

#include <stdio.h>
#include <inttypes.h> /* for PRId64 */
#include <math.h>

#ifdef WIN32
#define LWTFMT_ELEMID "lld"
#else
#define LWTFMT_ELEMID PRId64
#endif

static inline uint64_t
_lwt_hash_u64(uint64_t x)
{
	x ^= x >> 33;
	x *= UINT64_C(0xff51afd7ed558ccd);
	x ^= x >> 33;
	x *= UINT64_C(0xc4ceb9fe1a85ec53);
	x ^= x >> 33;
	return x;
}

/************************************************************************
 *
 * Generic SQL handler
 *
 ************************************************************************/

/*
 * Use in backend implementation to print error from backend
 */

#define PGTOPO_BE_ERROR() \
	lwerror("[%s:%d] Backend error: %s", __FILE__, __LINE__, lwt_be_lastErrorMessage(topo->be_iface))

#define PGTOPO_BE_ERRORF(msg, ...) \
	lwerror("[%s:%d] Backend error (" msg "): %s", \
		__FILE__, \
		__LINE__, \
		__VA_ARGS__, \
		lwt_be_lastErrorMessage(topo->be_iface))

struct LWT_BE_IFACE_T {
	const LWT_BE_DATA *data;
	const LWT_BE_CALLBACKS *cb;
	/* Private to PostGIS. Reused edges are signed in the direction of the
	 * old edge. second is zero when the old edge retains its other half. */
	int (*updateTopoGeomEdgeReuse)(const LWT_BE_TOPOLOGY *topo,
				       LWT_ELEMID old_edge,
				       LWT_ELEMID first,
				       LWT_ELEMID second);
};

/* Contacts in traversal coordinates on the first (nonzero) segment.
 * A positive overlap has two endpoints. A proper crossing is rounded once
 * from its exact rational coordinates, independent of segment order. */
typedef struct {
	POINT4D point;
	double fraction;
} LWT_SEGMENT_CONTACT;

uint32_t _lwt_segment_contacts(const POINT4D *start,
			       const POINT4D *end,
			       const POINT2D *c,
			       const POINT2D *d,
			       LWT_SEGMENT_CONTACT contacts[2],
			       bool *exact);
int lwt_pt_on_segment_exact(const POINT2D *a, const POINT2D *b, const POINT2D *p);
int _lwt_dot_sign_robust(const POINT2D *a, const POINT2D *b, const POINT2D *c);
void _lwt_segment_dist_sqr_bounds(const POINT2D *c,
				  const POINT2D *a,
				  const POINT2D *b,
				  double *dist_sqr_out,
				  double *lo_out,
				  double *hi_out);
GBOX _lwt_segment_box(const POINT2D *a, const POINT2D *b);
bool _lwt_box_meets_segment(const GBOX *box, const POINT2D *a, const POINT2D *b);
bool _lwt_finite_xy(const POINTARRAY *pa, GBOX *box);

static inline bool
_lwt_IsValidTopoSnapTolerance(double tol)
{ return isfinite(tol) && (tol >= 0.0 || tol == -1.0); }

int _lwt_compare_elemid(const void *a, const void *b);

const char *lwt_be_lastErrorMessage(const LWT_BE_IFACE *be);

LWT_BE_TOPOLOGY *lwt_be_loadTopologyByName(LWT_BE_IFACE *be, const char *name);

int lwt_be_freeTopology(LWT_TOPOLOGY *topo);

LWT_ISO_NODE *lwt_be_getNodeWithinDistance2D(LWT_TOPOLOGY *topo,
					     const LWPOINT *pt,
					     double dist,
					     uint64_t *numelems,
					     int fields,
					     int64_t limit);

LWT_ISO_NODE *lwt_be_getNodeById(LWT_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t *numelems, int fields);

LWT_ISO_EDGE *
lwt_be_getEdgeWithinBox2D(const LWT_TOPOLOGY *topo, const GBOX *box, uint64_t *numelems, int fields, uint64_t limit);
LWT_ISO_FACE *
lwt_be_getFaceWithinBox2D(const LWT_TOPOLOGY *topo, const GBOX *box, uint64_t *numelems, int fields, uint64_t limit);

void _lwt_release_faces(LWT_ISO_FACE *faces, int num_faces);
void _lwt_release_edges(LWT_ISO_EDGE *edges, int num_edges);
int lwt_be_updateEdgesById(LWT_TOPOLOGY *topo, const LWT_ISO_EDGE *edges, int numedges, int upd_fields);
int lwt_be_insertFaces(LWT_TOPOLOGY *topo, LWT_ISO_FACE *face, uint64_t numelems);

LWT_ELEMID lwt_be_ExistsCoincidentNode(LWT_TOPOLOGY *topo, const LWPOINT *pt);
int lwt_be_insertNodes(LWT_TOPOLOGY *topo, LWT_ISO_NODE *node, uint64_t numelems);

LWT_ELEMID lwt_be_ExistsEdgeIntersectingPoint(LWT_TOPOLOGY *topo, const LWPOINT *pt);

LWT_ELEMID lwt_be_getNextEdgeId(LWT_TOPOLOGY *topo);
LWT_ISO_EDGE *lwt_be_getEdgeById(LWT_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t *numelems, int fields);
LWT_ISO_EDGE *
lwt_be_getEdgeByFace(LWT_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t *numelems, int fields, const GBOX *box);
LWT_ISO_FACE *lwt_be_getFaceById(LWT_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t *numelems, int fields);
LWT_ELEMID *lwt_be_getRingEdges(LWT_TOPOLOGY *topo, LWT_ELEMID edge, uint64_t *numedges, uint64_t limit);
LWT_ISO_EDGE *lwt_be_getEdgeWithinDistance2D(LWT_TOPOLOGY *topo,
					     const LWPOINT *pt,
					     double dist,
					     uint64_t *numelems,
					     int fields,
					     int64_t limit);
LWT_ISO_EDGE *lwt_be_getEdgeByNode(LWT_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t *numelems, int fields);
int lwt_be_insertEdges(LWT_TOPOLOGY *topo, LWT_ISO_EDGE *edge, uint64_t numelems);
int lwt_be_updateEdges(LWT_TOPOLOGY *topo,
		       const LWT_ISO_EDGE *sel_edge,
		       int sel_fields,
		       const LWT_ISO_EDGE *upd_edge,
		       int upd_fields,
		       const LWT_ISO_EDGE *exc_edge,
		       int exc_fields);
int lwt_be_deleteEdges(LWT_TOPOLOGY *topo, const LWT_ISO_EDGE *sel_edge, int sel_fields);

int
lwt_be_updateTopoGeomEdgeSplit(LWT_TOPOLOGY *topo, LWT_ELEMID split_edge, LWT_ELEMID new_edge1, LWT_ELEMID new_edge2);

LWT_ELEMID *_lwt_FindFacesCoveredByPolygon(LWT_TOPOLOGY *topo, const LWPOLY *poly, double tol, int *nfaces);
int _lwt_EdgeMoveWillHitStagedEdges(LWLINE *oldedge, LWLINE *newedge, LWLINE **staged_edges, int staged_edge_count);
LWGEOM *_lwt_node_line_with_edges(const LWGEOM *noded, LWGEOM **edges, int nedges);
uint64_t _lwt_get_segment_dist_mpq_calls(void);
void _lwt_reset_segment_dist_mpq_calls(void);

typedef struct {
	POINT2D pt;
	LWT_ELEMID node;
} LWT_NODED_ENDPOINT;

typedef struct {
	LWT_NODED_ENDPOINT *slots;
	LWT_ELEMID *node_slots;
	uint32_t count;
	uint32_t capacity;
} _lwt_NodedEndpoints;

typedef struct {
	LWT_ELEMID edge_id;
	uint32_t version;
	uint8_t nchildren;
	uint32_t child_idx[2];
	int8_t child_dir[2];
} LWT_EdgeVersionNode;

typedef struct {
	LWT_ELEMID edge_id;
	uint32_t current_idx;
	uint32_t initial_idx;
	bool created_in_call;
	bool was_split;
	bool deleted;
} LWT_EdgeMapEntry;

typedef struct {
	LWT_EdgeVersionNode *nodes;
	uint32_t nnodes;
	uint32_t nodes_cap;
	LWT_EdgeMapEntry *slots;
	uint32_t count;
	uint32_t capacity;
} LWT_EdgeHistory;

typedef struct {
	uint32_t node_idx;
	int8_t dir;
} LWT_EdgeHistoryRef;

typedef struct {
	LWT_ELEMID old_edge;
	LWT_ELEMID *pieces;
	uint32_t npieces;
} LWT_EDGE_SPLIT_DETAIL;

void _lwt_EdgeHistoryFree(LWT_EdgeHistory *h);
uint32_t _lwt_EdgeHistoryGetCurrent(LWT_EdgeHistory *h, LWT_ELEMID edge_id);
uint32_t _lwt_EdgeHistoryRecordCreated(LWT_EdgeHistory *h, LWT_ELEMID edge_id);
void _lwt_EdgeHistoryRecordSplit(LWT_EdgeHistory *h,
				 LWT_ELEMID old_edge_id,
				 LWT_ELEMID part0_id,
				 int8_t part0_dir,
				 LWT_ELEMID part1_id,
				 int8_t part1_dir);
LWT_ELEMID *
_lwt_EdgeHistoryExpandRefs(const LWT_EdgeHistory *h, const LWT_EdgeHistoryRef *refs, uint32_t nrefs, int *out_count);
LWT_EDGE_SPLIT_DETAIL *_lwt_EdgeHistoryExportSplits(const LWT_EdgeHistory *h, uint32_t *nsplits_out);
void _lwt_FreeEdgeSplitDetails(LWT_EDGE_SPLIT_DETAIL *splits, uint32_t nsplits);
LWT_ELEMID *_lwt_AddLineSnapExistingWithSplits(LWT_TOPOLOGY *topo,
					       LWLINE *line,
					       double tol,
					       int *nedges,
					       int max_edges,
					       bool automatic,
					       bool snap_existing_edges,
					       LWT_EDGE_SPLIT_DETAIL **splits_out,
					       uint32_t *nsplits_out);

int _lwt_SnapCrossingEdgesToEndpoints(LWT_TOPOLOGY *topo,
				      const LWT_ELEMID nid[2],
				      const double repairTol[2],
				      LWT_ISO_EDGE **cross_edges,
				      int ncross,
				      int *num_new_edges);

LWT_ELEMID _lwt_NodedEndpointsFind(const _lwt_NodedEndpoints *seen, const POINT2D *pt);
bool _lwt_NodedEndpointsHasNode(const _lwt_NodedEndpoints *seen, LWT_ELEMID node);
void _lwt_NodedEndpointsAdd(_lwt_NodedEndpoints *seen, const POINT2D *pt, LWT_ELEMID node);
void _lwt_NodedEndpointsFree(_lwt_NodedEndpoints *seen);

/* Exact streaming orientation of a ring pushed vertex by vertex, first
 * vertex repeated at the end. Pushed points must outlive the next two
 * pushes. Finish gives 1 for CCW, -1 for CW and 0 for zero area. */
typedef struct LWT_ORIENT_ACC_T LWT_ORIENT_ACC;
LWT_ORIENT_ACC *_lwt_orient_acc_new(void);
void _lwt_orient_acc_free(LWT_ORIENT_ACC *acc);
bool _lwt_orient_acc_push(LWT_ORIENT_ACC *acc, const POINT2D *pt);
int _lwt_orient_acc_finish(const LWT_ORIENT_ACC *acc);

int _lwt_ptarray_winding_robust(const POINTARRAY *pa, const POINT2D *pt, int *wn);

uint32_t _lwt_CountLoadGeometryLinework(const LWGEOM *geom, uint32_t limit);
void _lwt_LoadGeometryWithBatch(LWT_TOPOLOGY *topo, LWGEOM *geom, double tol, bool allow_batch);

/************************************************************************
 *
 * Internal objects
 *
 ************************************************************************/

struct LWT_TOPOLOGY_T {
	const LWT_BE_IFACE *be_iface;
	LWT_BE_TOPOLOGY *be_topo;
	int32_t srid;
	double precision;
	int hasZ;
};

#endif /* LIBLWGEOM_TOPO_INTERNAL_H */

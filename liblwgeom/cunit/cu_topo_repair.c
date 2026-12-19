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

#include <stdlib.h>
#include <string.h>
#include "CUnit/Basic.h"
#include "cu_tester.h"
#include "liblwgeom_internal.h"
#include "stringbuffer.h"
#include "topo/liblwgeom_topo_internal.h"
#include "topo/lwt_repair.h"

#define REPAIR_MAX 8

typedef struct {
	LWT_ELEMID start, end, left, right, next_left, next_right;
	const char *wkt;
} RepairEdge;

/* Read-only topology in memory. Edge and face identifiers are 1 + index. */
typedef struct {
	LWT_ISO_EDGE edges[REPAIR_MAX];
	LWT_ISO_FACE faces[REPAIR_MAX];
	GBOX boxes[REPAIR_MAX];
	uint32_t nedges, nfaces;
	/* rows handed out */
	uint32_t edge_reads[REPAIR_MAX], face_reads[REPAIR_MAX];
	/* getEdgeByFace calls without and with a box, getFaceWithinBox2D
	 * and getEdgeWithinBox2D calls, getEdgeByFace calls naming face 0 */
	uint32_t closures, probes, point_queries, scans, universe_reads;
	bool fail;
} RepairBackend;

/* Rectangle cut by chord 7 into faces 1 (west) and 2 (east), and the
 * closed edge 8 around face 3 far away */
static const RepairEdge rect_edges[] = {{1, 2, 1, 0, 7, -6, "LINESTRING(0 0,5 0)"},
					{2, 3, 2, 0, 3, -1, "LINESTRING(5 0,10 0)"},
					{3, 4, 2, 0, 4, -2, "LINESTRING(10 0,10 10)"},
					{4, 5, 2, 0, -7, -3, "LINESTRING(10 10,5 10)"},
					{5, 6, 1, 0, 6, -4, "LINESTRING(5 10,0 10)"},
					{6, 1, 1, 0, 1, -5, "LINESTRING(0 10,0 0)"},
					{2, 5, 1, 2, 5, 2, "LINESTRING(5 0,5 10)"},
					{7, 7, 3, 0, 8, -8, "LINESTRING(20 0,22 0,22 2,20 2,20 0)"}};
static const double rect_faces[][4] = {{0, 0, 5, 10}, {5, 0, 10, 10}, {20, 0, 22, 2}};

/* Face 1 between edges 1, 2 and closed edge 3, face 2 between closed
 * edges 3 and 4, face 3 in closed edge 4, and closed edge 5 around
 * face 4 far away */
static const RepairEdge nested_edges[] = {{1, 2, 1, 0, 2, -2, "LINESTRING(0 0,10 0,10 10,0 10)"},
					  {2, 1, 1, 0, 1, -1, "LINESTRING(0 10,0 0)"},
					  {3, 3, 2, 1, 3, -3, "LINESTRING(2 2,8 2,8 8,2 8,2 2)"},
					  {4, 4, 3, 2, 4, -4, "LINESTRING(4 4,6 4,6 6,4 6,4 4)"},
					  {5, 5, 4, 0, 5, -5, "LINESTRING(20 0,22 0,22 2,20 2,20 0)"}};
static const double nested_faces[][4] = {{0, 0, 10, 10}, {2, 2, 8, 8}, {4, 4, 6, 6}, {20, 0, 22, 2}};

/* Edges 1, 2 and 3 are a line dangling in face 1, which closed edge 5
 * bounds. Edge 4 closes a ring over edge 2, around face 2. */
static const RepairEdge ring_edges[] = {{1, 2, 1, 1, -4, 1, "LINESTRING(2 2,4 2)"},
					{2, 3, 2, 1, 4, -1, "LINESTRING(4 2,6 2)"},
					{3, 4, 1, 1, -3, -2, "LINESTRING(6 2,8 2)"},
					{3, 2, 2, 1, 2, 3, "LINESTRING(6 2,6 4,4 4,4 2)"},
					{5, 5, 1, 0, 5, -5, "LINESTRING(0 0,10 0,10 10,0 10,0 0)"}};
static const double ring_faces[][4] = {{0, 0, 10, 10}, {4, 2, 6, 4}};

/* A closed edge around the square from (0 0) to (10 10), and loops to put with it */
#define REPAIR_SQUARE "LINESTRING(0 0,10 0,10 10,0 10,0 0)"
#define REPAIR_INNER "LINESTRING(4 4,6 4,6 6,4 6,4 4)"
#define REPAIR_APART "LINESTRING(20 0,22 0,22 2,20 2,20 0)"
static const double square_faces[][4] = {{0, 0, 10, 10}, {4, 4, 6, 6}, {20, 0, 22, 2}};

/* Put an edge at 1 + index */
static void
repair_set_edge(RepairBackend *be, uint32_t i, RepairEdge edge)
{
	if (be->edges[i].geom)
		lwline_free(be->edges[i].geom);
	be->edges[i] = (LWT_ISO_EDGE){i + 1,
				      edge.start,
				      edge.end,
				      edge.left,
				      edge.right,
				      edge.next_left,
				      edge.next_right,
				      lwgeom_as_lwline(lwgeom_from_wkt(edge.wkt, LW_PARSER_CHECK_NONE))};
}

static void
repair_backend_init(RepairBackend *be,
		    const RepairEdge *edges,
		    uint32_t nedges,
		    const double (*faces)[4],
		    uint32_t nfaces)
{
	memset(be, 0, sizeof(*be));
	be->nedges = nedges;
	be->nfaces = nfaces;
	for (uint32_t i = 0; i < nedges; i++)
		repair_set_edge(be, i, edges[i]);
	for (uint32_t i = 0; i < nfaces; i++)
	{
		be->boxes[i] =
		    (GBOX){.xmin = faces[i][0], .ymin = faces[i][1], .xmax = faces[i][2], .ymax = faces[i][3]};
		be->faces[i] = (LWT_ISO_FACE){i + 1, &be->boxes[i]};
	}
}

static void
repair_backend_free(RepairBackend *be)
{
	for (uint32_t i = 0; i < be->nedges; i++)
		lwline_free(be->edges[i].geom);
}

static const char *
repair_error(const LWT_BE_DATA *be)
{
	(void)be;
	return "mock failure";
}

static bool
repair_listed(LWT_ELEMID id, const LWT_ELEMID *ids, uint64_t n)
{
	if (!ids)
		return false;
	for (uint64_t i = 0; i < n; i++)
		if (ids[i] == id)
			return true;
	return false;
}

/* Edges with the given identifiers, or having the given faces on a side, or all */
static LWT_ISO_EDGE *
repair_edges(const LWT_BE_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t *count, bool by_face, const GBOX *box)
{
	RepairBackend *be = (RepairBackend *)topo;
	LWT_ISO_EDGE *out = lwalloc(sizeof(LWT_ISO_EDGE) * REPAIR_MAX);
	uint64_t n = 0;

	for (uint32_t i = 0; i < be->nedges; i++)
	{
		const LWT_ISO_EDGE *e = &be->edges[i];
		GBOX edge_box;
		bool wanted = !ids || repair_listed(by_face ? e->face_left : e->edge_id, ids, *count) ||
			      (by_face && repair_listed(e->face_right, ids, *count));

		ptarray_calculate_gbox_cartesian(e->geom->points, &edge_box);
		if (!wanted || (box && !gbox_overlaps_2d(box, &edge_box)))
			continue;
		out[n] = *e;
		out[n++].geom = lwline_clone_deep(e->geom);
		be->edge_reads[i]++;
	}
	*count = n;
	return out;
}

static LWT_ISO_EDGE *
repair_getEdgeById(const LWT_BE_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t *count, int fields)
{
	(void)fields;
	return repair_edges(topo, ids, count, false, NULL);
}

static LWT_ISO_EDGE *
repair_getEdgeByFace(const LWT_BE_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t *count, int fields, const GBOX *box)
{
	RepairBackend *be = (RepairBackend *)topo;

	(void)fields;
	if (be->fail)
	{
		*count = UINT64_MAX;
		return NULL;
	}
	if (box)
		be->probes++;
	else
		be->closures++;
	be->universe_reads += repair_listed(0, ids, *count);
	return repair_edges(topo, ids, count, true, box);
}

static LWT_ISO_EDGE *
repair_getEdgeWithinBox2D(const LWT_BE_TOPOLOGY *topo, const GBOX *box, uint64_t *count, int fields, int limit)
{
	(void)fields;
	(void)limit;
	((RepairBackend *)topo)->scans++;
	return repair_edges(topo, NULL, count, false, box);
}

/* Faces with the given identifiers, or whose mbr overlaps the box */
static LWT_ISO_FACE *
repair_faces(const LWT_BE_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t *count, const GBOX *box)
{
	RepairBackend *be = (RepairBackend *)topo;
	LWT_ISO_FACE *out = lwalloc(sizeof(LWT_ISO_FACE) * REPAIR_MAX);
	uint64_t n = 0;

	for (uint32_t i = 0; i < be->nfaces; i++)
	{
		const LWT_ISO_FACE *f = &be->faces[i];

		if (box && !(f->mbr && gbox_overlaps_2d(box, f->mbr)))
			continue;
		if (!box && !repair_listed(f->face_id, ids, *count))
			continue;
		out[n].face_id = f->face_id;
		out[n++].mbr = f->mbr ? gbox_copy(f->mbr) : NULL;
		be->face_reads[i]++;
	}
	*count = n;
	return out;
}

static LWT_ISO_FACE *
repair_getFaceById(const LWT_BE_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t *count, int fields)
{
	(void)fields;
	return repair_faces(topo, ids, count, NULL);
}

static LWT_ISO_FACE *
repair_getFaceWithinBox2D(const LWT_BE_TOPOLOGY *topo, const GBOX *box, uint64_t *count, int fields, int limit)
{
	(void)fields;
	(void)limit;
	((RepairBackend *)topo)->point_queries++;
	return repair_faces(topo, NULL, count, box);
}

/* Follow the links from a half-edge, like the recursive backend query does */
static LWT_ELEMID *
repair_getRingEdges(const LWT_BE_TOPOLOGY *topo, LWT_ELEMID edge, uint64_t *count, int limit)
{
	const RepairBackend *be = (const RepairBackend *)topo;
	LWT_ELEMID *ring = lwalloc(sizeof(LWT_ELEMID) * 2 * REPAIR_MAX);
	LWT_ELEMID h = edge;
	uint64_t n = 0;

	(void)limit;
	do
	{
		const LWT_ISO_EDGE *e = &be->edges[llabs(h) - 1];
		ring[n++] = h;
		h = h < 0 ? e->next_right : e->next_left;
	} while (h != edge && n < 2 * be->nedges);
	*count = n;
	return ring;
}

static const LWT_BE_CALLBACKS repair_callbacks = {.lastErrorMessage = repair_error,
						  .getEdgeById = repair_getEdgeById,
						  .getEdgeByFace = repair_getEdgeByFace,
						  .getEdgeWithinBox2D = repair_getEdgeWithinBox2D,
						  .getFaceById = repair_getFaceById,
						  .getFaceWithinBox2D = repair_getFaceWithinBox2D,
						  .getRingEdges = repair_getRingEdges};
static const LWT_BE_IFACE repair_iface = {.cb = &repair_callbacks};

/* A zero-terminated identifier list */
#define IDS(...) (const LWT_ELEMID[]){__VA_ARGS__, 0}

/* Plan as text, one "kind values;" per row in plan order, NULL without a plan */
static char *
repair_plan_mode(RepairBackend *be,
		 const LWT_ELEMID *seeds,
		 const LWT_ELEMID *unreferenced,
		 uint64_t max_edges,
		 bool batch)
{
	static const char *const roles[] = {"", "keep", "split", "merge", "orphan", "create", "evidence"};
	static const char *const reasons[] = {
	    "", "bad_ring", "edge_limit", "ambiguous", "open_boundary", "orphan_referenced"};
	LWT_TOPOLOGY topo = {.be_iface = &repair_iface, .be_topo = (LWT_BE_TOPOLOGY *)be};
	uint64_t nseeds = 0, nunreferenced = 0;
	stringbuffer_t *sb;
	LWT_REPAIR_PLAN *plan;
	char *text;

	while (seeds[nseeds])
		nseeds++;
	while (unreferenced && unreferenced[nunreferenced])
		nunreferenced++;
	plan = batch ? _lwt_RepairPlanFacesForBatch(&topo, seeds, nseeds, max_edges)
		     : _lwt_RepairPlanFaces(&topo, seeds, nseeds, unreferenced, nunreferenced, max_edges);
	if (!plan)
		return NULL;

	sb = stringbuffer_create();
	for (uint64_t i = 0; i < plan->num_faces; i++)
	{
		const GBOX *box = &plan->faces[i].mbr;
		stringbuffer_aprintf(sb,
				     "%s %" LWTFMT_ELEMID " %g %g %g %g;",
				     plan->faces[i].insert ? "insert" : "update",
				     plan->faces[i].face_id,
				     box->xmin,
				     box->ymin,
				     box->xmax,
				     box->ymax);
	}
	for (uint64_t i = 0; i < plan->num_retired; i++)
		stringbuffer_aprintf(sb, "retire %" LWTFMT_ELEMID ";", plan->retired[i]);
	for (uint64_t i = 0; i < plan->num_edges; i++)
		stringbuffer_aprintf(sb,
				     "edge %" LWTFMT_ELEMID " %" LWTFMT_ELEMID " %" LWTFMT_ELEMID ";",
				     plan->edges[i].edge_id,
				     plan->edges[i].face_left,
				     plan->edges[i].face_right);
	for (uint64_t i = 0; i < plan->num_lineage; i++)
		stringbuffer_aprintf(sb,
				     "%s %" LWTFMT_ELEMID " %" LWTFMT_ELEMID ";",
				     roles[plan->lineage[i].role],
				     plan->lineage[i].old_face,
				     plan->lineage[i].new_face);
	for (uint64_t i = 0; i < plan->num_refusals; i++)
		stringbuffer_aprintf(sb,
				     "%s %" LWTFMT_ELEMID " %" LWTFMT_ELEMID ";",
				     reasons[plan->refusals[i].reason],
				     plan->refusals[i].face_id,
				     plan->refusals[i].edge_id);
	text = stringbuffer_getstringcopy(sb);
	stringbuffer_destroy(sb);
	_lwt_RepairPlanFree(plan);
	return text;
}

static char *
repair_plan(RepairBackend *be, const LWT_ELEMID *seeds, const LWT_ELEMID *unreferenced, uint64_t max_edges)
{ return repair_plan_mode(be, seeds, unreferenced, max_edges, false); }

static inline void
cu_check_plan_mode(RepairBackend *be,
		   const LWT_ELEMID *seeds,
		   const LWT_ELEMID *unreferenced,
		   uint64_t max_edges,
		   bool batch,
		   const char *expected,
		   const char *file,
		   int line)
{
	char *text = repair_plan_mode(be, seeds, unreferenced, max_edges, batch);
	assert_string_equal(text, expected, file, line);
	if (text)
		lwfree(text);
}

#define CHECK_PLAN(be, seeds, unreferenced, max_edges, expected) \
	cu_check_plan_mode((be), (seeds), (unreferenced), (max_edges), false, (expected), __FILE__, __LINE__)

#define CHECK_BATCH_PLAN(be, seeds, max_edges, expected) \
	cu_check_plan_mode((be), (seeds), NULL, (max_edges), true, (expected), __FILE__, __LINE__)

/* No plan, and an error holding the message */
static inline void
cu_check_error(RepairBackend *be, const LWT_ELEMID *seeds, const char *message, const char *file, int line)
{
	cu_error_msg_reset();
	CU_assertImplementation(repair_plan(be, seeds, NULL, 0) == NULL,
				(unsigned int)line,
				"repair_plan(...) == NULL",
				file,
				"",
				CU_FALSE);
	CU_assertImplementation(strstr(cu_error_msg, message) != NULL,
				(unsigned int)line,
				"strstr(cu_error_msg, message) != NULL",
				file,
				"",
				CU_FALSE);
	cu_error_msg_reset();
}

#define CHECK_ERROR(be, seeds, message) cu_check_error((be), (seeds), (message), __FILE__, __LINE__)

/* #5859: the ring over edge 2 got face 2, but edge 2 kept face 1 on both
 * sides, so face 2 cannot be built from the edges that know it */
static void
test_repair_broken_face(void)
{
	RepairBackend be;

	repair_backend_init(&be, ring_edges, 5, ring_faces, 2);
	be.edges[1].face_left = 1;
	be.boxes[1].ymax = 3;
	/* Face 1 keeps its longer shell at edge 5, edge 4 keeps the ring for face 2 */
	CHECK_PLAN(&be, IDS(2), IDS(1, 2), 0, "update 2 4 2 6 4;edge 2 2 1;evidence 1 1;evidence 2 2;");
	/* Faces that TopoGeometries are made of are not weighed */
	CHECK_PLAN(&be, IDS(2), NULL, 0, "ambiguous 1 5;ambiguous 2 4;");
	CHECK_PLAN(&be, IDS(2), IDS(2), 0, "ambiguous 1 5;ambiguous 2 4;");

	/* No edge knows face 2. Face 1 stays where edge 5 still separates it
	 * from another face, though edges 2 and 4 come first. */
	be.edges[3].face_left = 1;
	CHECK_PLAN(&be, IDS(2), NULL, 0, "insert -1 4 2 6 4;edge 2 -1 1;edge 4 -1 1;split 1 -1;split 1 1;");
	repair_backend_free(&be);
}

/* Mixed face labeling in ring, where the face has multiple shells */
static void
test_repair_mixed_labels(void)
{
	RepairBackend be;

	/* Edge 1 of the west ring names face 2, the shell of the east ring */
	repair_backend_init(&be, rect_edges, 8, rect_faces, 3);
	be.edges[0].face_left = 2;
	CHECK_PLAN(&be, IDS(1), NULL, 0, "ambiguous 1 5;ambiguous 2 1;");
	CHECK_PLAN(&be, IDS(1), IDS(1, 2), 0, "edge 1 1 0;evidence 1 1;evidence 2 2;");

	/* The east ring names face 1 as well, only chord 7 still knows face 2.
	 * Face 1 is weighed once, for the west ring where it has more. */
	be.edges[0].face_left = be.edges[1].face_left = be.edges[2].face_left = be.edges[3].face_left = 1;
	CHECK_PLAN(&be, IDS(1), NULL, 0, "ambiguous 1 1;ambiguous 2 7;");
	CHECK_PLAN(&be, IDS(1), IDS(1, 2), 0, "edge 2 2 0;edge 3 2 0;edge 4 2 0;evidence 1 1;evidence 2 2;");
	repair_backend_free(&be);
}

static void
test_repair_holes(void)
{
	RepairBackend be;

	repair_backend_init(&be, nested_edges, 5, nested_faces, 4);
	CHECK_PLAN(&be, IDS(3, 4), NULL, 0, "keep 1 1;keep 2 2;keep 3 3;");
	/* Edge 4 names face 1 around it and lies in face 2. Their edges
	 * close around no set of cells: both are refused, */
	be.edges[3].face_right = 1;
	CHECK_PLAN(&be, IDS(3, 4), NULL, 0, "ambiguous 1 1;ambiguous 2 3;");
	/* unless no TopoGeometry is made of them: each stays in its shell */
	CHECK_PLAN(&be, IDS(3, 4), IDS(1, 2), 0, "edge 4 3 2;evidence 1 1;evidence 2 2;keep 3 3;");
	/* Face 2 is not read from edge 4, and found from the other side of edge 3 */
	CHECK_PLAN(&be, IDS(4), IDS(1, 2), 0, "ambiguous 1 1;ambiguous 2 3;");

	/* Edge 5 names face 1 around it and lies in the universal face */
	be.edges[3].face_right = 2;
	be.edges[4].face_right = 1;
	CHECK_PLAN(&be, IDS(5), NULL, 0, "open_boundary 1 5;");
	CHECK_PLAN(&be, IDS(5), IDS(1), 0, "edge 5 4 0;evidence 1 1;keep 4 4;");
	/* A face named there only owns nothing */
	be.edges[4].face_right = 9;
	CHECK_PLAN(&be, IDS(5), NULL, 0, "open_boundary 9 5;");
	CHECK_PLAN(&be, IDS(5), IDS(9), 0, "retire 9;edge 5 4 0;keep 4 4;orphan 9 0;");

	/* A shell with the universal face inside gets a new face */
	be.edges[4].face_right = be.edges[4].face_left = 0;
	be.nfaces = 3;
	CHECK_PLAN(&be, IDS(5), NULL, 0, "insert -1 20 0 22 2;edge 5 -1 0;create 0 -1;");
	repair_backend_free(&be);
}

static void
test_repair_split_merge_refuse(void)
{
	RepairBackend be;

	repair_backend_init(&be, rect_edges, 8, rect_faces, 3);
	CHECK_PLAN(&be, IDS(7), NULL, 0, "keep 1 1;keep 2 2;");
	CHECK_PLAN(&be, IDS(7), NULL, 7, "keep 1 1;keep 2 2;");
	CHECK_PLAN(&be, IDS(7), NULL, 6, "edge_limit 0 0;");
	CHECK_PLAN(&be, IDS(0), NULL, 0, "");
	CHECK_ERROR(&be, IDS(REPAIR_MAX + 1), "non-existent edge 9");
	be.fail = true;
	CHECK_ERROR(&be, IDS(7), "mock failure");
	be.fail = false;

	/* Merge: faces 1 and 4 share the west ring and are nowhere else */
	be.edges[4].face_left = be.edges[5].face_left = 4;
	CHECK_PLAN(&be, IDS(5), NULL, 0, "retire 4;edge 5 1 0;edge 6 1 0;merge 1 1;merge 4 1;");

	/* Open boundary: the west ring is face 1, and universal face at edge 6 */
	be.edges[4].face_left = 1;
	be.edges[5].face_left = 0;
	CHECK_PLAN(&be, IDS(6), NULL, 0, "open_boundary 1 6;");
	CHECK_PLAN(&be, IDS(6), IDS(1), 0, "edge 6 1 0;evidence 1 1;");

	/* Bad ring: edge 5 is followed by edge 3, which starts elsewhere */
	be.edges[5].face_left = 1;
	be.edges[4].next_left = 3;
	CHECK_PLAN(&be, IDS(7), NULL, 0, "bad_ring 0 3;");
	repair_backend_free(&be);

	/* Split: chord 7 was added, and face 1 still is on both of its sides */
	repair_backend_init(&be, rect_edges, 8, rect_faces, 1);
	be.boxes[0].xmax = 10;
	be.edges[1].face_left = be.edges[2].face_left = be.edges[3].face_left = be.edges[6].face_right = 1;
	CHECK_PLAN(&be,
		   IDS(7),
		   NULL,
		   0,
		   "insert -1 5 0 10 10;update 1 0 0 5 10;edge 2 -1 0;edge 3 -1 0;edge 4 -1 0;edge 7 1 -1;"
		   "split 1 -1;split 1 1;");
	repair_backend_free(&be);
}

/* The cells an old face owns are those its separating edges close
 * around, whatever the edges with one label on both sides name */
static void
test_repair_boundary_proof(void)
{
	/* Edge 1 is the square and edge 2 a loop, each with its labels */
	static const struct {
		const char *loop;
		LWT_ELEMID left1, right1, left2, right2;
		const char *expected;
	} loops[] = {
	    /* A loop apart naming face 1 on both sides is no part of face 1 */
	    {REPAIR_APART, 1, 0, 1, 1, "insert -1 20 0 22 2;edge 2 -1 0;create 0 -1;keep 1 1;"},
	    /* A loop in face 1 splits it, whatever it names on both sides */
	    {REPAIR_INNER, 1, 0, 0, 0, "insert -1 4 4 6 6;edge 2 -1 1;split 1 -1;split 1 1;"},
	    {REPAIR_INNER, 1, 0, 1, 1, "insert -1 4 4 6 6;edge 2 -1 1;split 1 -1;split 1 1;"},
	};
	/* The square is made of the arcs 1 and 2, each with its labels */
	static const struct {
		LWT_ELEMID left1, right1, left2, right2;
		const char *expected;
	} arcs[] = {
	    /* Arc 1 separates nothing: face 1 owns nothing, and the boundary of face 2 is open there */
	    {1, 1, 2, 0, "orphan_referenced 1 1;open_boundary 2 1;"},
	    /* Neither face closes alone, both do together */
	    {1, 0, 2, 0, "retire 2;edge 2 1 0;merge 1 1;merge 2 1;"},
	};
	static const double arc_faces[][4] = {{0, 0, 10, 10}, {0, 0, 10, 10}};
	RepairBackend be;

	for (size_t i = 0; i < sizeof(loops) / sizeof(loops[0]); i++)
	{
		const RepairEdge edges[] = {{1, 1, loops[i].left1, loops[i].right1, 1, -1, REPAIR_SQUARE},
					    {2, 2, loops[i].left2, loops[i].right2, 2, -2, loops[i].loop}};

		repair_backend_init(&be, edges, 2, square_faces, 1);
		CHECK_PLAN(&be, IDS(1, 2), NULL, 0, loops[i].expected);
		/* The same when face 1 is found from the loop */
		CHECK_PLAN(&be, IDS(2), NULL, 0, loops[i].expected);
		CU_ASSERT_EQUAL(be.universe_reads, 0);
		repair_backend_free(&be);
	}
	for (size_t i = 0; i < sizeof(arcs) / sizeof(arcs[0]); i++)
	{
		const RepairEdge edges[] = {{1, 2, arcs[i].left1, arcs[i].right1, 2, -2, "LINESTRING(0 0,10 0,10 10)"},
					    {2, 1, arcs[i].left2, arcs[i].right2, 1, -1, "LINESTRING(10 10,0 10,0 0)"}};

		repair_backend_init(&be, edges, 2, arc_faces, 2);
		CHECK_PLAN(&be, IDS(1), NULL, 0, arcs[i].expected);
		repair_backend_free(&be);
	}

	/* Chord 7 names face 3 on both sides: it splits face 1, and face 3
	 * stays around edge 8 */
	repair_backend_init(&be, rect_edges, 8, rect_faces, 3);
	be.boxes[0].xmax = 10;
	be.edges[1].face_left = be.edges[2].face_left = be.edges[3].face_left = 1;
	be.edges[6].face_left = be.edges[6].face_right = 3;
	CHECK_PLAN(&be,
		   IDS(7),
		   NULL,
		   0,
		   "insert -1 5 0 10 10;update 1 0 0 5 10;edge 2 -1 0;edge 3 -1 0;edge 4 -1 0;edge 7 1 -1;"
		   "split 1 -1;split 1 1;keep 3 3;");
	repair_backend_free(&be);
}

/* Faces without a cell, face rows, and what a refusal leaves of a plan */
static void
test_repair_orphans_and_rows(void)
{
	/* An edge alone names face 2 on both sides */
	static const RepairEdge alone = {1, 2, 2, 2, -1, 1, "LINESTRING(30 0,31 0)"};
	/* A closed edge folded onto itself bounds no area and is no tree */
	static const RepairEdge folded = {1, 1, 2, 0, 1, -1, "LINESTRING(12 2,13 2,12 2)"};
	RepairBackend be;

	/* A face a TopoGeometry is made of cannot end in the universal face */
	repair_backend_init(&be, &alone, 1, square_faces, 3);
	CHECK_PLAN(&be, IDS(1), NULL, 0, "orphan_referenced 2 1;");
	CHECK_PLAN(&be, IDS(1), IDS(2), 0, "retire 2;edge 1 0 0;orphan 2 0;");
	CHECK_ERROR(&be, IDS(INT64_MIN), "non-existent edge -9223372036854775808");
	repair_set_edge(&be, 0, folded);
	CHECK_PLAN(&be, IDS(1), IDS(2), 0, "bad_ring 0 1;");
	repair_backend_free(&be);

	/* Edge 8 names face 3 on both sides. The refusal of face 3 leaves
	 * nothing of the plan for the valid faces 1 and 2. */
	repair_backend_init(&be, rect_edges, 8, rect_faces, 3);
	be.edges[7].face_right = 3;
	CHECK_PLAN(&be, IDS(7, 8), NULL, 0, "orphan_referenced 3 8;");
	CHECK_PLAN(&be,
		   IDS(7, 8),
		   IDS(3),
		   0,
		   "insert -1 20 0 22 2;retire 3;edge 8 -1 0;create 0 -1;keep 1 1;keep 2 2;orphan 3 -1;");

	/* A kept face without a row gets one, a row without mbr gets it */
	be.edges[7].face_right = 0;
	be.nfaces = 1;
	CHECK_PLAN(&be, IDS(7), NULL, 0, "insert 2 5 0 10 10;keep 1 1;keep 2 2;");
	be.nfaces = 3;
	be.faces[1].mbr = NULL;
	CHECK_PLAN(&be, IDS(7), NULL, 0, "update 2 5 0 10 10;keep 1 1;keep 2 2;");
	be.faces[1].mbr = &be.boxes[1];

	/* Edge 1 names face 2, and so does a long line dangling in the
	 * west ring from its corner. The line has that ring on both sides
	 * and is no evidence: face 1 keeps the west ring for the rest of it. */
	be.edges[0].face_left = 2;
	be.edges[5].next_left = 8;
	repair_set_edge(&be, 7, (RepairEdge){1, 8, 2, 2, -8, 1, "LINESTRING(0 0,1 9,2 1,3 9,4 1)"});
	CHECK_PLAN(&be, IDS(1), NULL, 0, "ambiguous 1 5;ambiguous 2 1;");
	CHECK_PLAN(&be, IDS(1), IDS(1, 2), 0, "edge 1 1 0;edge 8 1 1;evidence 1 1;evidence 2 2;");
	repair_backend_free(&be);
}

/* A new face takes the rings lying in it, found without their labels */
static void
test_repair_enclosed(void)
{
	/* The square has the universal face on both sides, and so has the
	 * outside of the loop around face 2 in it */
	static const RepairEdge edges[] = {{1, 1, 0, 0, 1, -1, REPAIR_SQUARE}, {2, 2, 2, 0, 2, -2, REPAIR_INNER}};
	static const double faces[][4] = {{50, 50, 51, 51}, {4, 4, 6, 6}};
	RepairBackend be;

	repair_backend_init(&be, edges, 2, faces, 2);
	CHECK_PLAN(&be, IDS(1), NULL, 0, "insert -1 0 0 10 10;edge 1 -1 0;edge 2 2 -1;create 0 -1;");
	/* One box search, the universal face is not enumerated and face 2 is not read */
	CU_ASSERT_EQUAL(be.scans, 1);
	CU_ASSERT_EQUAL(be.universe_reads + be.closures, 0);
	CU_ASSERT_EQUAL(be.edge_reads[1], 2);
	/* Both edges are kept */
	CHECK_PLAN(&be, IDS(1), NULL, 2, "insert -1 0 0 10 10;edge 1 -1 0;edge 2 2 -1;create 0 -1;");
	CHECK_PLAN(&be, IDS(1), NULL, 1, "edge_limit 0 0;");
	repair_backend_free(&be);

	/* Edge 4 names face 3 on both sides: its ring is a part of face 2
	 * around it, which is not read. The outside of edge 6 named face 2
	 * rightly, and is found in the new face. */
	repair_backend_init(&be, nested_edges, 5, nested_faces, 4);
	be.edges[3].face_right = 3;
	be.nedges = 6;
	repair_set_edge(&be, 5, (RepairEdge){6, 6, 5, 2, 6, -6, "LINESTRING(4.5 4.5,5.5 4.5,5.5 5.5,4.5 5.5,4.5 4.5)"});
	CHECK_PLAN(&be, IDS(4), NULL, 0, "orphan_referenced 3 4;");
	CHECK_PLAN(&be,
		   IDS(4),
		   IDS(3),
		   0,
		   "insert -1 4 4 6 6;retire 3;edge 4 -1 2;edge 6 5 -1;split 2 -1;split 2 2;orphan 3 -1;");
	CU_ASSERT_EQUAL(be.universe_reads, 0);
	repair_backend_free(&be);

	/* The east ring names the universal face inside. It is found from
	 * the other side of chord 7 and gets a face. */
	repair_backend_init(&be, rect_edges, 8, rect_faces, 1);
	be.edges[1].face_left = be.edges[2].face_left = be.edges[3].face_left = be.edges[6].face_right = 0;
	CHECK_PLAN(&be,
		   IDS(1),
		   NULL,
		   0,
		   "insert -1 5 0 10 10;edge 2 -1 0;edge 3 -1 0;edge 4 -1 0;edge 7 1 -1;create 0 -1;keep 1 1;");
	/* A negative face is no label */
	be.edges[6].face_right = -1;
	CHECK_PLAN(&be, IDS(1), NULL, 0, "bad_ring 0 7;");
	repair_backend_free(&be);
}

/* Only what the repaired faces touch is read */
static void
test_repair_locality(void)
{
	RepairBackend be;

	/* Face 1 is split. Edge 8 and the leftover rows of faces 2 and 3 stay unread. */
	repair_backend_init(&be, rect_edges, 8, rect_faces, 3);
	be.edges[1].face_left = be.edges[2].face_left = be.edges[3].face_left = be.edges[6].face_right = 1;
	CHECK_PLAN(&be,
		   IDS(7),
		   NULL,
		   0,
		   "insert -1 5 0 10 10;edge 2 -1 0;edge 3 -1 0;edge 4 -1 0;edge 7 1 -1;split 1 -1;split 1 1;");
	CU_ASSERT_EQUAL(be.edge_reads[7], 0);
	CU_ASSERT_EQUAL(be.face_reads[1] + be.face_reads[2], 0);
	CU_ASSERT_EQUAL(be.closures, 1);
	CU_ASSERT_EQUAL(be.probes + be.point_queries, 0);
	repair_backend_free(&be);

	/* The hole of edge 4 names the universal face. Faces 1 and 2 around
	 * it are probed along a ray to the east and never read whole. */
	repair_backend_init(&be, nested_edges, 5, nested_faces, 4);
	be.edges[3].face_right = 0;
	CHECK_PLAN(&be, IDS(4), NULL, 0, "open_boundary 2 4;");
	CU_ASSERT_EQUAL(be.closures, 1);
	CU_ASSERT_EQUAL(be.probes, 2);
	CU_ASSERT_EQUAL(be.point_queries, 1);
	CU_ASSERT_EQUAL(be.edge_reads[0], 1);
	CU_ASSERT_EQUAL(be.edge_reads[1], 0);
	CU_ASSERT_EQUAL(be.edge_reads[2], 2);
	CU_ASSERT_EQUAL(be.edge_reads[4], 0);
	CU_ASSERT_EQUAL(be.face_reads[3], 0);
	repair_backend_free(&be);
}

/* Batch face resolution with unlabelled (-1) edges */
static void
test_repair_batch_unlabelled(void)
{
	/* Closed square with dangling interior stick, both unlabelled (-1) */
	static const RepairEdge dangling_linked[] = {
	    {1, 1, -1, -1, 2, -1, REPAIR_SQUARE},
	    {1, 2, -1, -1, -2, 1, "LINESTRING(0 0,2 2)"},
	};
	/* New unlabelled loop inside unread face 1 */
	static const RepairEdge inside_unread[] = {
	    {1, 1, 1, 0, 1, -1, REPAIR_SQUARE},
	    {2, 2, -1, -1, 2, -2, REPAIR_INNER},
	};
	/* New unlabelled moat enclosing unread island face 2 */
	static const RepairEdge moat[] = {
	    {1, 1, -1, -1, 1, -1, REPAIR_SQUARE},
	    {2, 2, 2, 0, 2, -2, REPAIR_INNER},
	};
	/* Existing CCW square (2,2)-(8,8) (face 1 inside, face 0 outside)
	 * enclosed by new unlabelled (0,0)-(10,10) and containing new unlabelled
	 * (4,4)-(6,6): both sides of edge 1 match distinct scan groups. */
	static const RepairEdge nested_both_sides[] = {
	    {1, 1, 1, 0, 1, -1, "LINESTRING(2 2,8 2,8 8,2 8,2 2)"},
	    {2, 2, -1, -1, 2, -2, REPAIR_SQUARE},
	    {3, 3, -1, -1, 3, -3, REPAIR_INNER},
	};
	RepairBackend be;

	repair_backend_init(&be, dangling_linked, 2, NULL, 0);
	CHECK_BATCH_PLAN(&be, IDS(1, 2), 0, "insert -1 0 0 10 10;edge 1 -1 0;edge 2 -1 -1;create 0 -1;");
	repair_backend_free(&be);

	/* Split existing face 1 by unlabelled chord 7 */
	repair_backend_init(&be, rect_edges, 7, rect_faces, 1);
	be.boxes[0] = (GBOX){.xmin = 0, .ymin = 0, .xmax = 10, .ymax = 10};
	be.edges[1].face_left = be.edges[2].face_left = be.edges[3].face_left = 1;
	be.edges[6].face_left = be.edges[6].face_right = -1;
	CHECK_BATCH_PLAN(
	    &be,
	    IDS(7),
	    0,
	    "insert -1 5 0 10 10;update 1 0 0 5 10;edge 2 -1 0;edge 3 -1 0;edge 4 -1 0;edge 7 1 -1;split 1 -1;split 1 1;");
	repair_backend_free(&be);

	repair_backend_init(&be, inside_unread, 2, square_faces, 1);
	CHECK_BATCH_PLAN(&be, IDS(2), 0, "insert -1 4 4 6 6;edge 2 -1 1;split 1 -1;split 1 1;");
	repair_backend_free(&be);

	repair_backend_init(&be, moat, 2, square_faces, 2);
	CHECK_BATCH_PLAN(&be, IDS(1), 0, "insert -1 0 0 10 10;edge 1 -1 0;edge 2 2 -1;create 0 -1;");
	repair_backend_free(&be);

	repair_backend_init(&be, nested_both_sides, 3, square_faces, 1);
	be.boxes[0] = (GBOX){.xmin = 2, .ymin = 2, .xmax = 8, .ymax = 8};
	CHECK_BATCH_PLAN(
	    &be,
	    IDS(2, 3),
	    0,
	    "insert -2 4 4 6 6;insert -1 0 0 10 10;edge 1 1 -1;edge 2 -1 0;edge 3 -2 1;create 0 -1;split 1 -2;split 1 1;");
	repair_backend_free(&be);

	/* Two tiny distant shells must skip the combined union_box scan. */
	{
		static const RepairEdge distant_shells[] = {
		    {1, 1, -1, -1, 1, -1, "LINESTRING(0 0,1 0,1 1,0 1,0 0)"},
		    {2, 2, -1, -1, 2, -2, "LINESTRING(100 0,101 0,101 1,100 1,100 0)"},
		};
		repair_backend_init(&be, distant_shells, 2, NULL, 0);
		CHECK_BATCH_PLAN(
		    &be,
		    IDS(1, 2),
		    0,
		    "insert -2 100 0 101 1;insert -1 0 0 1 1;edge 1 -1 0;edge 2 -2 0;create 0 -2;create 0 -1;");
		CU_ASSERT_EQUAL(be.scans, 2);
		repair_backend_free(&be);
	}
}

typedef struct {
	LWT_ISO_EDGE edges[21];
	uint32_t scans;
	uint32_t tree_candidates;
} GridBackend;

static LWT_ISO_EDGE *
grid_getEdgeById(const LWT_BE_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t *count, int fields)
{
	const GridBackend *be = (const GridBackend *)topo;
	LWT_ISO_EDGE *out = lwalloc(sizeof(LWT_ISO_EDGE) * 21);
	uint64_t n = 0;
	uint32_t i;

	(void)fields;
	for (i = 0; i < 21; i++)
	{
		if (!repair_listed(be->edges[i].edge_id, ids, *count))
			continue;
		out[n] = be->edges[i];
		out[n].geom = lwline_clone_deep(be->edges[i].geom);
		n++;
	}
	*count = n;
	return out;
}

static LWT_ISO_EDGE *
grid_getEdgeByFace(const LWT_BE_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t *count, int fields, const GBOX *box)
{
	(void)topo;
	(void)ids;
	(void)fields;
	(void)box;
	*count = 0;
	return NULL;
}

static LWT_ISO_EDGE *
grid_getEdgeWithinBox2D(const LWT_BE_TOPOLOGY *topo, const GBOX *box, uint64_t *count, int fields, int limit)
{
	GridBackend *be = (GridBackend *)topo;
	LWT_ISO_EDGE *out = lwalloc(sizeof(LWT_ISO_EDGE) * 21);
	uint64_t n = 0;
	uint32_t i;

	(void)fields;
	(void)limit;
	be->scans++;
	for (i = 0; i < 21; i++)
	{
		GBOX eb;
		ptarray_calculate_gbox_cartesian(be->edges[i].geom->points, &eb);
		if (box && !gbox_overlaps_2d(box, &eb))
			continue;
		out[n] = be->edges[i];
		out[n].geom = lwline_clone_deep(be->edges[i].geom);
		if (be->edges[i].face_left == 1 || be->edges[i].face_right == 0)
			be->tree_candidates++;
		n++;
	}
	*count = n;
	return out;
}

static LWT_ISO_FACE *
grid_getFaceById(const LWT_BE_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t *count, int fields)
{
	LWT_ISO_FACE *out;
	(void)topo;
	(void)fields;
	if (!repair_listed(1, ids, *count))
	{
		*count = 0;
		return NULL;
	}
	out = lwalloc(sizeof(LWT_ISO_FACE));
	out[0].face_id = 1;
	out[0].mbr = lwalloc(sizeof(GBOX));
	*out[0].mbr = (GBOX){.xmin = 0.25, .ymin = 0.25, .xmax = 1.25, .ymax = 1.25};
	*count = 1;
	return out;
}

static LWT_ISO_FACE *
grid_getFaceWithinBox2D(const LWT_BE_TOPOLOGY *topo, const GBOX *box, uint64_t *count, int fields, int limit)
{
	(void)topo;
	(void)box;
	(void)fields;
	(void)limit;
	*count = 0;
	return NULL;
}

static LWT_ELEMID *
grid_getRingEdges(const LWT_BE_TOPOLOGY *topo, LWT_ELEMID edge, uint64_t *count, int limit)
{
	LWT_ELEMID *ring = lwalloc(sizeof(LWT_ELEMID));
	(void)topo;
	(void)limit;
	ring[0] = edge;
	*count = 1;
	return ring;
}

/* Exercise the nscan > 16 GEOS STRtree scan branch under Valgrind, including
 * an existing labelled island (edge 21, face 1/0) so GEOSSTRtree_query_r runs. */
static void
test_repair_batch_strtree(void)
{
	static const LWT_BE_CALLBACKS grid_cb = {
	    .getEdgeById = grid_getEdgeById,
	    .getEdgeByFace = grid_getEdgeByFace,
	    .getEdgeWithinBox2D = grid_getEdgeWithinBox2D,
	    .getFaceById = grid_getFaceById,
	    .getFaceWithinBox2D = grid_getFaceWithinBox2D,
	    .getRingEdges = grid_getRingEdges,
	};
	static const LWT_BE_IFACE grid_iface = {.cb = &grid_cb};
	GridBackend be;
	LWT_TOPOLOGY topo = {.be_iface = &grid_iface, .be_topo = (LWT_BE_TOPOLOGY *)&be};
	LWT_ELEMID seeds[20];
	LWT_REPAIR_PLAN *plan;
	uint32_t i;

	memset(&be, 0, sizeof(be));
	for (i = 0; i < 20; i++)
	{
		char wkt[256];
		uint32_t row = i / 5;
		LWT_ELEMID eid = (LWT_ELEMID)i + 1;
		double x = (double)(i % 5) * 2.0;
		double y = (double)row * 2.0;
		snprintf(wkt,
			 sizeof(wkt),
			 "LINESTRING(%g %g,%g %g,%g %g,%g %g,%g %g)",
			 x,
			 y,
			 x + 1.5,
			 y,
			 x + 1.5,
			 y + 1.5,
			 x,
			 y + 1.5,
			 x,
			 y);
		be.edges[i] = (LWT_ISO_EDGE){
		    eid, eid, eid, -1, -1, eid, -eid, lwgeom_as_lwline(lwgeom_from_wkt(wkt, LW_PARSER_CHECK_NONE))};
		seeds[i] = eid;
	}
	/* Existing labelled island inside square 0 (0..1.5, 0..1.5). */
	be.edges[20] =
	    (LWT_ISO_EDGE){21,
			   21,
			   21,
			   1,
			   0,
			   21,
			   -21,
			   lwgeom_as_lwline(lwgeom_from_wkt(
			       "LINESTRING(0.25 0.25,1.25 0.25,1.25 1.25,0.25 1.25,0.25 0.25)", LW_PARSER_CHECK_NONE))};

	plan = _lwt_RepairPlanFacesForBatch(&topo, seeds, 20, 0);
	CU_ASSERT_PTR_NOT_NULL(plan);
	if (plan)
	{
		LWT_ELEMID sq0_face = 0;
		bool found_island = false;
		LWT_ELEMID island_left = -999;
		LWT_ELEMID island_right = -999;
		uint64_t ei;

		CU_ASSERT_EQUAL(plan->num_refusals, 0);
		CU_ASSERT_EQUAL(plan->num_faces, 20);
		CU_ASSERT_EQUAL(be.scans, 1);
		CU_ASSERT_EQUAL(be.tree_candidates, 1);
		for (ei = 0; ei < plan->num_edges; ei++)
		{
			if (plan->edges[ei].edge_id == 1)
				sq0_face = plan->edges[ei].face_left;
			else if (plan->edges[ei].edge_id == 21)
			{
				found_island = true;
				island_left = plan->edges[ei].face_left;
				island_right = plan->edges[ei].face_right;
			}
		}
		CU_ASSERT_TRUE(sq0_face < 0);
		CU_ASSERT_TRUE(found_island);
		CU_ASSERT_EQUAL(island_left, 1);
		CU_ASSERT_EQUAL(island_right, sq0_face);
		_lwt_RepairPlanFree(plan);
	}

	for (i = 0; i < 21; i++)
		lwline_free(be.edges[i].geom);
}

void topo_repair_suite_setup(void);
void
topo_repair_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("topo_repair", NULL, NULL);
	PG_ADD_TEST(suite, test_repair_broken_face);
	PG_ADD_TEST(suite, test_repair_mixed_labels);
	PG_ADD_TEST(suite, test_repair_holes);
	PG_ADD_TEST(suite, test_repair_split_merge_refuse);
	PG_ADD_TEST(suite, test_repair_boundary_proof);
	PG_ADD_TEST(suite, test_repair_orphans_and_rows);
	PG_ADD_TEST(suite, test_repair_enclosed);
	PG_ADD_TEST(suite, test_repair_locality);
	PG_ADD_TEST(suite, test_repair_batch_unlabelled);
	PG_ADD_TEST(suite, test_repair_batch_strtree);
}

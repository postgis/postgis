/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#include "CUnit/Basic.h"
#include "cu_tester.h"

/* Exercise private queue helpers without widening the topology API.
 * The gserialized suites use the same implementation-inclusion pattern. */
#include "topo/lwgeom_topo.c"

#define MAX_NODES 4
#define MAX_PIECES 5

typedef struct {
	const char *name;
	const char *line;
	uint32_t nnodes;
	struct {
		LWT_ELEMID id;
		double x, y;
	} nodes[MAX_NODES];
	LWT_ELEMID ends[2];
	uint32_t npieces;
	const char *pieces[MAX_PIECES];
	LWT_ELEMID pins[MAX_PIECES + 1];
} Fixture;

static bool
check_node_hit_fixture(const Fixture *f)
{
	LWLINE *line = lwgeom_as_lwline(lwgeom_from_wkt(f->line, LW_PARSER_CHECK_ALL));
	LWT_ISO_NODE nodes[MAX_NODES] = {0};
	LWT_AddLineQueue queue = {0};
	LWT_AddLineWork item = {.geom = lwline_as_lwgeom(line), .decimation_done = true, .contact_idx = {7, 8}};
	bool passed;

	for (uint32_t i = 0; i < f->nnodes; i++)
	{
		nodes[i].node_id = f->nodes[i].id;
		nodes[i].geom = lwpoint_make2d(0, f->nodes[i].x, f->nodes[i].y);
	}
	bool split = _lwt_SplitEdgeByNodeHitsAndQueue(&queue, &item, line, f->ends, 23, nodes, f->nnodes);
	passed = split == (f->npieces > 1) && queue.count == f->npieces;
	if (passed)
	{
		for (uint32_t i = 0; i < f->npieces; i++)
		{
			/* Queue is a stack; the last entry is the first input piece. */
			const LWT_AddLineWork *work = &queue.work[queue.count - 1 - i];
			LWGEOM *expected = lwgeom_from_wkt(f->pieces[i], LW_PARSER_CHECK_ALL);
			passed = passed && lwgeom_same(expected, work->geom) && work->pinned_nid[0] == f->pins[i] &&
				 work->pinned_nid[1] == f->pins[i + 1] && work->contact_idx[0] == (i == 0 ? 7 : -1) &&
				 work->contact_idx[1] == (i + 1 == f->npieces ? 8 : -1) && work->owned &&
				 work->decimation_done && work->checked_topo_rev == 23;
			lwgeom_free(expected);
		}
	}
	if (!passed)
		fprintf(stderr,
			"%s: split=%d, pieces=%" PRIu64 " (expected %u)\n",
			f->name,
			split,
			queue.count,
			f->npieces);
	_lwt_AddLineQueueFree(&queue);
	lwline_free(line);
	for (uint32_t i = 0; i < f->nnodes; i++)
		lwpoint_free(nodes[i].geom);
	return passed;
}

static bool
check_decimation_phase(double tol)
{
	/* No points are removed, so the helper cannot access the NULL backend. */
	LWLINE *line = lwgeom_as_lwline(lwgeom_from_wkt("LINESTRING(0 0,2 0,4 1)", LW_PARSER_CHECK_ALL));
	LWLINE *edge = line;
	LWGEOM *tmp = NULL;
	LWT_AddLineQueue queue = {0};
	LWT_AddLineWork item = {.geom = lwline_as_lwgeom(line), .contact_idx = {-1, -1}};
	LWT_AddLineEdgeResult result = {0};
	LWT_ELEMID nid[2] = {1, 3};
	bool decimated = false;
	bool finished =
	    _lwt_DecimateAndCheckEdge(NULL, &queue, NULL, &item, &edge, &tmp, nid, tol, false, &result, &decimated);
	bool passed =
	    !finished && !decimated && !tmp && edge == line && item.decimation_done == (tol > 0.0) && queue.count == 0;

	_lwt_AddLineQueueFree(&queue);
	lwline_free(line);
	return passed;
}

static void
test_node_hits(void)
{
	const Fixture fixtures[] = {
	    {"interior vertex",
	     "LINESTRING(0 0,1 0,2 1)",
	     1,
	     {{2, 1, 0}},
	     {1, 3},
	     2,
	     {"LINESTRING(0 0,1 0)", "LINESTRING(1 0,2 1)"},
	     {1, 2, 3}},
	    {"reversed vertex",
	     "LINESTRING(2 1,1 0,0 0)",
	     1,
	     {{2, 1, 0}},
	     {3, 1},
	     2,
	     {"LINESTRING(2 1,1 0)", "LINESTRING(1 0,0 0)"},
	     {3, 2, 1}},
	    {"last interior vertex",
	     "LINESTRING(0 0,1 0,2 1,3 1)",
	     1,
	     {{3, 2, 1}},
	     {1, 4},
	     2,
	     {"LINESTRING(0 0,1 0,2 1)", "LINESTRING(2 1,3 1)"},
	     {1, 3, 4}},
	    {"adjacent interior vertices",
	     "LINESTRING(0 0,1 0,2 1,3 1)",
	     2,
	     {{2, 1, 0}, {3, 2, 1}},
	     {1, 4},
	     3,
	     {"LINESTRING(0 0,1 0)", "LINESTRING(1 0,2 1)", "LINESTRING(2 1,3 1)"},
	     {1, 2, 3, 4}},
	    {"vertex and segment hits out of order",
	     "LINESTRING(0 0,2 0,4 2)",
	     3,
	     {{2, 2, 0}, {3, 3, 1}, {4, 1, 0}},
	     {1, 5},
	     4,
	     {"LINESTRING(0 0,1 0)", "LINESTRING(1 0,2 0)", "LINESTRING(2 0,3 1)", "LINESTRING(3 1,4 2)"},
	     {1, 4, 2, 3, 5}},
	    {"ring vertex hits",
	     "LINESTRING(0 0,2 0,2 2,0 2,0 0)",
	     2,
	     {{2, 2, 0}, {3, 0, 2}},
	     {1, 1},
	     3,
	     {"LINESTRING(0 0,2 0)", "LINESTRING(2 0,2 2,0 2)", "LINESTRING(0 2,0 0)"},
	     {1, 2, 3, 1}},
	    {"repeated interior vertex",
	     "LINESTRING(0 0,1 0,1 0,1 0,2 1)",
	     1,
	     {{2, 1, 0}},
	     {1, 3},
	     2,
	     {"LINESTRING(0 0,1 0)", "LINESTRING(1 0,2 1)"},
	     {1, 2, 3}},
	    {"Z vertex preservation",
	     "LINESTRING Z(0 0 5,1 0 6,2 1 7)",
	     1,
	     {{2, 1, 0}},
	     {1, 3},
	     2,
	     {"LINESTRING Z(0 0 5,1 0 6)", "LINESTRING Z(1 0 6,2 1 7)"},
	     {1, 2, 3}},
	    {"ZM vertex preservation",
	     "LINESTRING ZM(0 0 5 10,1 0 6 20,2 1 7 30)",
	     1,
	     {{2, 1, 0}},
	     {1, 3},
	     2,
	     {"LINESTRING ZM(0 0 5 10,1 0 6 20)", "LINESTRING ZM(1 0 6 20,2 1 7 30)"},
	     {1, 2, 3}},
	    {"segment hit",
	     "LINESTRING(0 0,2 0)",
	     1,
	     {{2, 1, 0}},
	     {1, 3},
	     2,
	     {"LINESTRING(0 0,1 0)", "LINESTRING(1 0,2 0)"},
	     {1, 2, 3}},
	    {"multiple segment hits",
	     "LINESTRING(0 0,4 0)",
	     3,
	     {{4, 3, 0}, {2, 1, 0}, {3, 2, 0}},
	     {1, 5},
	     4,
	     {"LINESTRING(0 0,1 0)", "LINESTRING(1 0,2 0)", "LINESTRING(2 0,3 0)", "LINESTRING(3 0,4 0)"},
	     {1, 2, 3, 4, 5}},
	    {"M segment interpolation",
	     "LINESTRING M(0 0 10,2 0 30)",
	     1,
	     {{2, 1, 0}},
	     {1, 3},
	     2,
	     {"LINESTRING M(0 0 10,1 0 20)", "LINESTRING M(1 0 20,2 0 30)"},
	     {1, 2, 3}},
	    {"ZM segment interpolation",
	     "LINESTRING ZM(0 0 5 10,2 0 7 30)",
	     1,
	     {{2, 1, 0}},
	     {1, 3},
	     2,
	     {"LINESTRING ZM(0 0 5 10,1 0 6 20)", "LINESTRING ZM(1 0 6 20,2 0 7 30)"},
	     {1, 2, 3}},
	    {"endpoint nodes only", "LINESTRING(0 0,1 0,2 1)", 2, {{1, 0, 0}, {3, 2, 1}}, {1, 3}, 0, {0}, {0}},
	    {"no intersection", "LINESTRING(0 0,1 0,2 1)", 1, {{2, 1, 1}}, {1, 3}, 0, {0}, {0}},
	    {"no candidate nodes", "LINESTRING(0 0,1 0,2 1)", 0, {{0, 0, 0}}, {1, 3}, 0, {0}, {0}}};
	for (uint32_t i = 0; i < sizeof(fixtures) / sizeof(fixtures[0]); i++)
		CU_assertImplementation(
		    check_node_hit_fixture(&fixtures[i]), __LINE__, fixtures[i].name, __FILE__, __func__, CU_FALSE);
}

static void
test_zero_tolerance_decimation_phase(void)
{ CU_ASSERT_TRUE(check_decimation_phase(0.0)); }

static void
test_positive_tolerance_decimation_phase(void)
{ CU_ASSERT_TRUE(check_decimation_phase(1.0)); }

static void
test_motion_boundary_node_rule(void)
{
	const struct {
		const char *name;
		const char *wkt;
		int collision;
	} cases[] = {{"closed neighbour, shared endpoint", "LINESTRING(0 0,-2 0,-2 -2,0 0)", 0},
		     {"closed neighbour, reversed", "LINESTRING(0 0,-2 -2,-2 0,0 0)", 0},
		     {"open neighbour, shared endpoint", "LINESTRING(0 0,-2 0,-2 -2)", 0},
		     {"closed neighbour, interior vertex touch", "LINESTRING(0 -1,1 0,2 -1,0 -1)", 1},
		     {"closed neighbour, proper crossing", "LINESTRING(0 -1,1 0.5,2 -1,0 -1)", 1},
		     {"closed neighbour, inside sweep", "LINESTRING(0 0,0.5 0.1,0.5 0.2,0 0)", 1},
		     {"closed neighbour, boundary overlap", "LINESTRING(0 0,2 0,2 -1,0 0)", 1},
		     {"non-exempt node at endpoint", "POINT(0 0)", 1},
		     {"non-exempt node on boundary", "POINT(1 0)", 1},
		     {"disjoint node", "POINT(3 3)", 0}};
	LWGEOM *sweep = lwgeom_from_wkt("POLYGON((0 0,2 0,1 1,0 0))", LW_PARSER_CHECK_ALL);
	GEOSGeometry *sweep_g;

	lwgeom_geos_init(lwnotice);
	sweep_g = LWGEOM2GEOS(sweep, 0);
	lwgeom_free(sweep);
	CU_ASSERT_PTR_NOT_NULL_FATAL(sweep_g);
	for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		LWGEOM *neighbour = lwgeom_from_wkt(cases[i].wkt, LW_PARSER_CHECK_ALL);
		int collision = _lwt_MotionPolyRelatesDisjoint(sweep_g, neighbour, "FF*F*****");
		CU_assertImplementation(
		    collision == cases[i].collision, __LINE__, cases[i].name, __FILE__, __func__, CU_FALSE);
		lwgeom_free(neighbour);
	}
	GEOSGeom_destroy_r(lwgeom_geos_context(), sweep_g);
}

static void
test_cached_crossing_repair_budget(void)
{
	/* Captured seed 117 state: the crossing already resolves to node 25,
	 * but edge 41 still has to be attached to that node. */
	LWLINE *input = lwgeom_as_lwline(
	    lwgeom_from_wkt("LINESTRING(2.5 -0.50000000000002,-0.5 -3.49999999999998)", LW_PARSER_CHECK_ALL));
	LWLINE *child =
	    lwgeom_as_lwline(lwgeom_from_wkt("LINESTRING(1.3479999999999694 -1.4039999999999855,"
					     "0.02465931213495498 -2.9049318624269924)",
					     LW_PARSER_CHECK_ALL));
	LWLINE *crossed =
	    lwgeom_as_lwline(lwgeom_from_wkt("LINESTRING(1.3479999999999817 -1.4039999999999866,"
					     "-1.5132450331125686 -1.1655629139072692)",
					     LW_PARSER_CHECK_ALL));
	LWPOINT *node = lwpoint_make2d(0, 1.347999999999976, -1.403999999999978);
	const POINT2D *point = getPoint2d_cp(child->points, 0);
	_lwt_NodedEndpoints seen = {0};
	LWT_EndpointRepairBudget first = _lwt_AddLineEndpointRepairBudget(child->points, 0, input->points, 0.5);
	_lwt_NodedEndpointsAdd(&seen, point, 25);
	LWT_EndpointRepairBudget cached = _lwt_AddLineEndpointRepairBudget(child->points, 0, input->points, 0.5);
	double distance = lwgeom_mindistance2d(lwline_as_lwgeom(crossed), lwpoint_as_lwgeom(node));
	/* The old cache-hit branch discarded the segment and adjacent-vertex
	 * scales. That radius cannot attach this edge to the resolved node. */
	double discarded = _lwt_AddLineEndpointRepairTol(point, point, 0.0, false);

	CU_ASSERT_EQUAL(_lwt_NodedEndpointsFind(&seen, point), 25);
	CU_ASSERT_TRUE(distance > discarded);
	CU_ASSERT_TRUE(distance <= cached.repair_tol);
	CU_ASSERT_EQUAL(cached.segment, 1);
	CU_ASSERT_FALSE(cached.exact_node_snap);
	CU_ASSERT_DOUBLE_EQUAL(cached.repair_tol, first.repair_tol, 0.0);
	CU_ASSERT_DOUBLE_EQUAL(cached.segment_tol, 3.49999999999998 * 3.6e-15, 1e-28);

	_lwt_NodedEndpointsFree(&seen);
	lwpoint_free(node);
	lwline_free(crossed);
	lwline_free(child);
	lwline_free(input);
}

static void
test_original_endpoint_repair_budget(void)
{
	LWLINE *input = lwgeom_as_lwline(lwgeom_from_wkt("LINESTRING(0 0,1e12 1)", LW_PARSER_CHECK_ALL));
	LWT_EndpointRepairBudget start = _lwt_AddLineEndpointRepairBudget(input->points, 0, input->points, 0.0);
	LWT_EndpointRepairBudget end = _lwt_AddLineEndpointRepairBudget(input->points, 1, input->points, 0.0);

	/* Original endpoints never inherit the distant adjacent vertex's
	 * scale, and explicit-zero input retains its exact node search. */
	CU_ASSERT_TRUE(start.exact_node_snap);
	CU_ASSERT_TRUE(end.exact_node_snap);
	CU_ASSERT_DOUBLE_EQUAL(start.segment_tol, 0.0, 0.0);
	CU_ASSERT_DOUBLE_EQUAL(end.segment_tol, 0.0, 0.0);
	CU_ASSERT_DOUBLE_EQUAL(start.repair_tol, 3.6e-15, 1e-28);
	CU_ASSERT_DOUBLE_EQUAL(end.repair_tol, FP_TOLERANCE, 0.0);
	lwline_free(input);
}

typedef struct {
	LWT_ISO_EDGE edge;
	LWT_ISO_NODE node;
} ContactAttachmentFixture;

static LWT_ISO_EDGE *
contact_attachment_get_edge(const LWT_BE_TOPOLOGY *backend, const LWT_ELEMID *ids, uint64_t *count, int fields)
{
	const ContactAttachmentFixture *fixture = (const ContactAttachmentFixture *)backend;
	(void)fields;
	if (*count != 1 || ids[0] != fixture->edge.edge_id)
	{
		*count = 0;
		return NULL;
	}
	LWT_ISO_EDGE *edge = lwalloc(sizeof(*edge));
	*edge = fixture->edge;
	edge->geom = lwgeom_as_lwline(lwgeom_clone_deep(lwline_as_lwgeom(fixture->edge.geom)));
	return edge;
}

static LWT_ISO_NODE *
contact_attachment_get_node(const LWT_BE_TOPOLOGY *backend, const LWT_ELEMID *ids, uint64_t *count, int fields)
{
	const ContactAttachmentFixture *fixture = (const ContactAttachmentFixture *)backend;
	(void)fields;
	if (*count != 1 || ids[0] != fixture->node.node_id)
	{
		*count = 0;
		return NULL;
	}
	LWT_ISO_NODE *node = lwalloc(sizeof(*node));
	*node = fixture->node;
	node->geom = lwgeom_as_lwpoint(lwgeom_clone_deep(lwpoint_as_lwgeom(fixture->node.geom)));
	return node;
}

static void
test_contact_attachment_status(void)
{
	const struct {
		const char *name;
		const char *line;
		LWT_ELEMID ends[2], node;
		POINT2D point, contact;
		uint32_t segment;
		double tolerance;
		int attached;
	} cases[] = {
	    {"node beyond repair budget", "LINESTRING(0 0,1 0)", {1, 2}, 3, {0.5, 1}, {0.5, 0}, 0, 0.125, 0},
	    {"incident edge, different segment", "LINESTRING(0 0,3 0,3 1,0 1)", {1, 2}, 1, {0, 0}, {1, 1}, 2, 0.125, 0},
	    {"incident segment, remote contact", "LINESTRING(0 0,10 0)", {1, 2}, 1, {0, 0}, {5, 0}, 0, 0.125, 0},
	    {"attached start", "LINESTRING(0 0,10 0)", {1, 2}, 1, {0, 0}, {0, 0}, 0, 0.125, 1},
	    {"attached end", "LINESTRING(0 0,3 0,3 1,0 1)", {1, 2}, 2, {0, 1}, {0, 1}, 2, 0.125, 1},
	    {"closed edge, remote segment", "LINESTRING(0 0,2 0,2 2,0 0)", {1, 1}, 1, {0, 0}, {2, 1}, 1, 0.125, 0},
	    {"closed edge, attached endpoint", "LINESTRING(0 0,2 0,2 2,0 0)", {1, 1}, 1, {0, 0}, {0, 0}, 0, 0.125, 1},
	    {"attached within repair budget", "LINESTRING(0 0,10 0)", {1, 2}, 1, {0, 0}, {0.0625, 0}, 0, 0.125, 1},
	    {"zero budget, distinct nearby contact", "LINESTRING(0 0,1 0)", {1, 2}, 1, {0, 0}, {1e-200, 0}, 0, 0, 0}};
	LWT_BE_CALLBACKS callbacks = {.getEdgeById = contact_attachment_get_edge,
				      .getNodeById = contact_attachment_get_node};
	LWT_BE_IFACE interface = {.cb = &callbacks};
	const LWT_SnapContext snap = {.split_faces = 1};
	for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		ContactAttachmentFixture fixture = {
		    .edge = {.edge_id = 7, .start_node = cases[i].ends[0], .end_node = cases[i].ends[1]},
		    .node = {.node_id = cases[i].node}};
		fixture.edge.geom = lwgeom_as_lwline(lwgeom_from_wkt(cases[i].line, LW_PARSER_CHECK_ALL));
		fixture.node.geom = lwpoint_make2d(0, cases[i].point.x, cases[i].point.y);
		LWT_TOPOLOGY topo = {.be_iface = &interface, .be_topo = (LWT_BE_TOPOLOGY *)&fixture};
		LWT_NodedContact contact = {
		    .coord = cases[i].contact, .edge_id = 7, .edge_seg = cases[i].segment, .is_proper_cross = true};
		int created = 0;
		bool changed = false;
		int attached = _lwt_EnsureContactEdgeSplitAtNode(
		    &topo, cases[i].node, &contact, &snap, cases[i].tolerance, &created, &changed);
		CU_assertImplementation(
		    attached == cases[i].attached, __LINE__, cases[i].name, __FILE__, __func__, CU_FALSE);
		CU_ASSERT_EQUAL(created, 0);
		CU_ASSERT_FALSE(changed);
		lwline_free(fixture.edge.geom);
		lwpoint_free(fixture.node.geom);
	}
}

static uint32_t cleanup_edge_reads;

static LWT_ISO_EDGE *
cleanup_get_edge(const LWT_BE_TOPOLOGY *backend, const LWT_ELEMID *ids, uint64_t *count, int fields)
{
	cleanup_edge_reads++;
	return contact_attachment_get_edge(backend, ids, count, fields);
}

static void
test_component_cleanup_certificate(void)
{
	LWLINE *input = lwgeom_as_lwline(lwgeom_from_wkt("LINESTRING(0 0,3 0)", LW_PARSER_CHECK_ALL));
	LWGEOM *pending = lwgeom_from_wkt("LINESTRING(2 0,3 0)", LW_PARSER_CHECK_ALL);
	LWGEOM *trial = lwgeom_from_wkt("LINESTRING(1 0,2 0)", LW_PARSER_CHECK_ALL);
	LWLINE *completed = lwgeom_as_lwline(lwgeom_from_wkt("LINESTRING(0 0,1 0)", LW_PARSER_CHECK_ALL));
	ContactAttachmentFixture fixture = {.edge = {.edge_id = 7, .geom = completed}};
	LWT_BE_CALLBACKS callbacks = {.getEdgeById = cleanup_get_edge};
	LWT_BE_IFACE interface = {.cb = &callbacks};
	LWT_TOPOLOGY topo = {.be_iface = &interface, .be_topo = (LWT_BE_TOPOLOGY *)&fixture};
	LWT_EdgeHistory history = {0};
	uint32_t version = _lwt_EdgeHistoryGetCurrent(&history, 7);
	/* Repeated/reversed returned IDs must not duplicate the backend request. */
	LWT_EdgeHistoryRef refs[] = {{version, 1}, {version, -1}};
	LWT_AddLineWork work = {.geom = pending};
	LWT_AddLineQueue queue = {.input = input, .input_refs = refs, .ninput_refs = 2, .work = &work, .count = 1};
	bool certified = false;
	CU_ASSERT_TRUE(_lwt_CertifyComponentCleanup(&topo, &queue, &history, trial, 0.1, &certified));
	CU_ASSERT_TRUE(certified);
	CU_ASSERT_EQUAL(input->points->npoints, 2);
	CU_ASSERT_EQUAL(lwgeom_as_lwline(pending)->points->npoints, 2);
	CU_ASSERT_EQUAL(completed->points->npoints, 2);

	/* Checking only the candidate would miss the pending and completed parts. */
	queue.count = 0;
	CU_ASSERT_TRUE(_lwt_CertifyComponentCleanup(&topo, &queue, &history, trial, 0.1, &certified));
	CU_ASSERT_FALSE(certified);
	queue.count = 1;
	queue.ninput_refs = 0;
	CU_ASSERT_TRUE(_lwt_CertifyComponentCleanup(&topo, &queue, &history, trial, 0.1, &certified));
	CU_ASSERT_FALSE(certified);

	/* An unproved trial must be declined, not accepted or reported as an error. */
	queue.count = 100000;
	CU_ASSERT_TRUE(_lwt_CertifyComponentCleanup(&topo, &queue, &history, trial, 0.1, &certified));
	CU_ASSERT_FALSE(certified);

	/* The source alone exceeds the certificate budget. Do not expand its
	 * references or fetch completed edges when success is already unprovable. */
	POINTARRAY *points = ptarray_construct(false, false, 100002);
	for (uint32_t i = 0; i < points->npoints; i++)
	{
		POINT4D point = {.x = 3.0 * i / (points->npoints - 1), .y = 0};
		ptarray_set_point4d(points, i, &point);
	}
	LWLINE *long_input = lwline_construct(0, NULL, points);
	queue.input = long_input;
	queue.count = 1;
	queue.ninput_refs = 2;
	uint32_t before = cleanup_edge_reads;
	CU_ASSERT_TRUE(_lwt_CertifyComponentCleanup(&topo, &queue, &history, trial, 0.1, &certified));
	CU_ASSERT_FALSE(certified);
	CU_ASSERT_EQUAL(cleanup_edge_reads, before);
	lwline_free(long_input);

	_lwt_EdgeHistoryFree(&history);
	lwline_free(completed);
	lwgeom_free(trial);
	lwgeom_free(pending);
	lwline_free(input);
}

static void
test_cleanup_tolerance(void)
{
	const struct {
		const char *input;
		const char *expected;
	} fixtures[] = {{"LINESTRING(0.5 2.5,-2.5 1.5,-3 1,-2 2)", "LINESTRING(0.5 2.5,-2.5 1.5,-3 1,-2 2)"},
			{"LINESTRING(0.5 2.5,0.5 2.5,-2.5 1.5,-3 1,-2 2)", "LINESTRING(0.5 2.5,-2.5 1.5,-3 1,-2 2)"},
			{"LINESTRING Z(0.5 2.5 10,-2.5 1.5 11,-3 1 12,-2 2 13)",
			 "LINESTRING Z(0.5 2.5 10,-2.5 1.5 11,-3 1 12,-2 2 13)"},
			{"LINESTRING(0 0,0.5 0.5,2 0)", "LINESTRING(0 0,2 0)"},
			{"LINESTRING(0 0,2 0)", "LINESTRING(0 0,2 0)"}};
	for (uint32_t i = 0; i < sizeof(fixtures) / sizeof(fixtures[0]); ++i)
	{
		LWLINE *input = lwgeom_as_lwline(lwgeom_from_wkt(fixtures[i].input, LW_PARSER_CHECK_ALL));
		LWGEOM *expected = lwgeom_from_wkt(fixtures[i].expected, LW_PARSER_CHECK_ALL);
		LWLINE *clean = _lwt_CleanLineForLoading(input, 1.0);
		CU_ASSERT(lwgeom_same(lwline_as_lwgeom(clean), expected));
		CU_ASSERT(_lwt_LineworkWithinTolerance(
		    lwline_as_lwgeom(input), lwline_as_lwgeom(clean), 1.0, UINT64_C(100000)));
		lwline_free(clean);
		lwline_free(input);
		lwgeom_free(expected);
	}
}

static void
test_snap_segment_preserves_ordinates(void)
{
	const struct {
		const char *input;
		const char *expected;
	} fixtures[] = {
	    {"LINESTRING Z (0 0 11, 0.5 0 22)", "LINESTRING Z (0.125 0.125 11, 0.625 0.125 22)"},
	    {"LINESTRING M (0 0 33, 0.5 0 44)", "LINESTRING M (0.125 0.125 33, 0.625 0.125 44)"},
	    {"LINESTRING ZM (0 0 11 33, 0.5 0 22 44)", "LINESTRING ZM (0.125 0.125 11 33, 0.625 0.125 22 44)"}};
	LWGEOM *target = lwgeom_from_wkt("LINESTRING ZM (0.125 0.125 91 92, 0.625 0.125 93 94)", LW_PARSER_CHECK_ALL);
	LWT_ISO_EDGE edge = {.geom = lwgeom_as_lwline(target)};
	LWT_ISO_EDGE *edges[] = {&edge};
	const LWT_ADDLINE_NEARBY_STATE state = {.nearbyedgecount = 1, .nearby_edges = edges};

	for (uint32_t i = 0; i < sizeof(fixtures) / sizeof(fixtures[0]); i++)
	{
		LWGEOM *input = lwgeom_from_wkt(fixtures[i].input, LW_PARSER_CHECK_ALL);
		LWGEOM *original = lwgeom_clone_deep(input);
		LWGEOM *expected = lwgeom_from_wkt(fixtures[i].expected, LW_PARSER_CHECK_ALL);
		LWGEOM *candidate = NULL;

		CU_ASSERT_TRUE(_lwt_SnapSegmentToVertices(lwgeom_as_lwline(input), &state, 1.0, &candidate));
		CU_ASSERT_TRUE(candidate && lwgeom_same(candidate, expected));
		CU_ASSERT_TRUE(lwgeom_same(input, original));
		lwgeom_free(candidate);
		lwgeom_free(expected);
		lwgeom_free(original);
		lwgeom_free(input);
	}
	LWGEOM *trial;
	lwgeom_request_interrupt();
	CU_ASSERT_FALSE(_lwt_SnapSegmentToVertices(edge.geom, &state, 1.0, &trial));
	lwgeom_cancel_interrupt();
	CU_ASSERT_PTR_NULL(trial);
	lwgeom_free(target);
}

static void
test_robust_point_in_ring(void)
{
	LWLINE *ring = lwgeom_as_lwline(lwgeom_from_wkt(
	    "LINESTRING(199999998.00000003 200000000,133333333.55555555 133333334.22222222,100000000.5 100000001.5,199999998.00000003 200000000)",
	    LW_PARSER_CHECK_NONE));
	POINT2D inside = {100000001.0, 100000002.0};
	POINT2D boundary = {100000000.5, 100000001.5};
	POINT2D outside = {100000000.0, 100000002.0};
	LWLINE *sq = lwgeom_as_lwline(lwgeom_from_wkt("LINESTRING(0 0,2 0,2 2,0 2,0 0)", LW_PARSER_CHECK_NONE));
	POINT2D sq_in = {1.0, 1.0};
	POINT2D sq_close_bnd = {0.0, 1.0};
	POINT2D sq_out = {3.0, 1.0};

	CU_ASSERT_PTR_NOT_NULL_FATAL(ring);
	CU_ASSERT_EQUAL(_lwt_ptarray_contains_point_robust(ring->points, &inside, false), LW_INSIDE);
	CU_ASSERT_EQUAL(_lwt_ptarray_contains_point_robust(ring->points, &boundary, false), LW_BOUNDARY);
	CU_ASSERT_EQUAL(_lwt_ptarray_contains_point_robust(ring->points, &outside, false), LW_OUTSIDE);

	CU_ASSERT_EQUAL(_lwt_ptarray_contains_point_robust(sq->points, &sq_in, true), LW_INSIDE);
	CU_ASSERT_EQUAL(_lwt_ptarray_contains_point_robust(sq->points, &sq_close_bnd, true), LW_BOUNDARY);
	CU_ASSERT_EQUAL(_lwt_ptarray_contains_point_robust(sq->points, &sq_out, true), LW_OUTSIDE);

	lwline_free(ring);
	lwline_free(sq);
}

static bool
collection_has_line_wkt(const LWCOLLECTION *col, const char *wkt)
{
	LWGEOM *expected = lwgeom_from_wkt(wkt, LW_PARSER_CHECK_NONE);
	bool found = false;

	for (uint32_t i = 0; i < col->ngeoms; i++)
	{
		if (lwgeom_same(col->geoms[i], expected))
		{
			found = true;
			break;
		}
	}
	lwgeom_free(expected);
	return found;
}

static void
test_orient_lines_from_reference(void)
{
	LWGEOM *folded_tail = lwgeom_from_wkt("LINESTRING(0 0,1 0,0 0,0 1)", LW_PARSER_CHECK_NONE);
	LWGEOM *noded = _lwt_NodeLineForLoading(folded_tail);
	LWCOLLECTION *col = lwgeom_as_lwcollection(noded);

	CU_ASSERT_PTR_NOT_NULL_FATAL(col);
	CU_ASSERT_EQUAL(col->ngeoms, 2);
	CU_ASSERT_TRUE(collection_has_line_wkt(col, "LINESTRING(0 0,1 0)"));
	CU_ASSERT_TRUE(collection_has_line_wkt(col, "LINESTRING(0 0,0 1)"));

	LWCOLLECTION *pieces = NULL;
	int self_ret = _lwt_SelfNodeLineComponent(lwgeom_as_lwline(folded_tail), &pieces);
	CU_ASSERT_EQUAL(self_ret, 2);
	CU_ASSERT_PTR_NOT_NULL_FATAL(pieces);
	CU_ASSERT_EQUAL(pieces->ngeoms, 2);
	CU_ASSERT_TRUE(collection_has_line_wkt(pieces, "LINESTRING(0 0,1 0)"));
	CU_ASSERT_TRUE(collection_has_line_wkt(pieces, "LINESTRING(0 0,0 1)"));
	lwcollection_free(pieces);

	/* Pure fold preserves first traversal direction (0 0 -> 1 0). */
	LWGEOM *pure_fold = lwgeom_from_wkt("LINESTRING(0 0,1 0,0 0)", LW_PARSER_CHECK_NONE);
	LWGEOM *fold_noded = _lwt_NodeLineForLoading(pure_fold);
	LWGEOM *fold_expected = lwgeom_from_wkt("LINESTRING(0 0,1 0)", LW_PARSER_CHECK_NONE);
	CU_ASSERT_PTR_NOT_NULL(fold_noded);
	if (lwgeom_is_collection(fold_noded))
	{
		LWCOLLECTION *fcol = lwgeom_as_lwcollection(fold_noded);
		CU_ASSERT_EQUAL(fcol->ngeoms, 1);
		CU_ASSERT_TRUE(lwgeom_same(fcol->geoms[0], fold_expected));
	}
	else
	{
		CU_ASSERT_TRUE(lwgeom_same(fold_noded, fold_expected));
	}

	/* Pass 2 fallback: slight snapped perturbation with reversed direction flips back. */
	LWGEOM *ref = lwgeom_from_wkt("LINESTRING(0 0,10 0)", LW_PARSER_CHECK_NONE);
	LWGEOM *drifted_rev = lwgeom_from_wkt("LINESTRING(10 1e-12,0 1e-12)", LW_PARSER_CHECK_NONE);
	LWGEOM *drifted_expected = lwgeom_from_wkt("LINESTRING(0 1e-12,10 1e-12)", LW_PARSER_CHECK_NONE);
	_lwt_OrientLinesFromReference(drifted_rev, ref);
	CU_ASSERT_TRUE(lwgeom_same(drifted_rev, drifted_expected));

	/* Merged folded input keeps uniquely traversed tail direction. */
	LWGEOM *merged_rev = lwgeom_from_wkt("LINESTRING(2 0,1 0,0 0)", LW_PARSER_CHECK_NONE);
	LWGEOM *fold_ref = lwgeom_from_wkt("LINESTRING(1 0,0 0,2 0)", LW_PARSER_CHECK_NONE);
	LWGEOM *merged_expected = lwgeom_from_wkt("LINESTRING(0 0,1 0,2 0)", LW_PARSER_CHECK_NONE);
	_lwt_OrientLinesFromReference(merged_rev, fold_ref);
	CU_ASSERT_TRUE(lwgeom_same(merged_rev, merged_expected));

	/* Overlap-length weighting: 1-unit backward hook does not override 10-unit forward edge. */
	LWGEOM *hook_probe = lwgeom_from_wkt("LINESTRING(20 0,10 0,0 0)", LW_PARSER_CHECK_NONE);
	LWGEOM *hook_ref = lwgeom_from_wkt("LINESTRING(0 0,2 1,2 0,1 0,1 -1,10 0,20 0)", LW_PARSER_CHECK_NONE);
	LWGEOM *hook_expected = lwgeom_from_wkt("LINESTRING(0 0,10 0,20 0)", LW_PARSER_CHECK_NONE);
	_lwt_OrientLinesFromReference(hook_probe, hook_ref);
	CU_ASSERT_TRUE(lwgeom_same(hook_probe, hook_expected));
	lwgeom_free(hook_expected);
	lwgeom_free(hook_ref);
	lwgeom_free(hook_probe);

	/* Underflow-safe Pass 2 fallback: closer antiparallel ref wins down to 1e-300 in both orders. */
	static const double tiny_ys[] = {1e-9, 1e-150, 1e-200, 1e-300};
	for (uint32_t yi = 0; yi < sizeof(tiny_ys) / sizeof(tiny_ys[0]); yi++)
	{
		double y = tiny_ys[yi];
		for (int order = 0; order < 2; order++)
		{
			POINTARRAY *cpa = ptarray_construct(false, false, 2);
			POINTARRAY *rpa_far = ptarray_construct(false, false, 2);
			POINTARRAY *rpa_near = ptarray_construct(false, false, 2);
			POINT4D p;
			LWCOLLECTION *col_ref = lwcollection_construct_empty(MULTILINETYPE, SRID_UNKNOWN, false, false);
			LWGEOM *probe;
			LWLINE *expected_line;

			p = (POINT4D){0.0, y, 0.0, 0.0};
			ptarray_set_point4d(cpa, 0, &p);
			p = (POINT4D){4.0, y, 0.0, 0.0};
			ptarray_set_point4d(cpa, 1, &p);
			probe = lwline_as_lwgeom(lwline_construct(SRID_UNKNOWN, NULL, cpa));

			p = (POINT4D){0.0, 0.0, 0.0, 0.0};
			ptarray_set_point4d(rpa_far, 0, &p);
			p = (POINT4D){4.0, 0.0, 0.0, 0.0};
			ptarray_set_point4d(rpa_far, 1, &p);

			p = (POINT4D){4.0, 1.125 * y, 0.0, 0.0};
			ptarray_set_point4d(rpa_near, 0, &p);
			p = (POINT4D){0.0, 1.125 * y, 0.0, 0.0};
			ptarray_set_point4d(rpa_near, 1, &p);

			if (order == 0)
			{
				lwcollection_add_lwgeom(
				    col_ref, lwline_as_lwgeom(lwline_construct(SRID_UNKNOWN, NULL, rpa_far)));
				lwcollection_add_lwgeom(
				    col_ref, lwline_as_lwgeom(lwline_construct(SRID_UNKNOWN, NULL, rpa_near)));
			}
			else
			{
				lwcollection_add_lwgeom(
				    col_ref, lwline_as_lwgeom(lwline_construct(SRID_UNKNOWN, NULL, rpa_near)));
				lwcollection_add_lwgeom(
				    col_ref, lwline_as_lwgeom(lwline_construct(SRID_UNKNOWN, NULL, rpa_far)));
			}

			expected_line = lwline_construct(SRID_UNKNOWN, NULL, ptarray_clone_deep(cpa));
			ptarray_reverse_in_place(expected_line->points);

			_lwt_OrientLinesFromReference(probe, lwcollection_as_lwgeom(col_ref));
			CU_ASSERT_TRUE(lwgeom_same(probe, lwline_as_lwgeom(expected_line)));

			lwline_free(expected_line);
			lwgeom_free(probe);
			lwcollection_free(col_ref);
		}
	}

	/* BVH multi-segment orientation: reversed split piece of 200-point zigzag flips back. */
	POINTARRAY *zref_pa = ptarray_construct(false, false, 200);
	POINTARRAY *zpart_pa = ptarray_construct(false, false, 120);
	for (uint32_t zi = 0; zi < 200; zi++)
	{
		POINT4D zp = {(double)zi, (double)(zi % 2), 0.0, 0.0};
		ptarray_set_point4d(zref_pa, zi, &zp);
	}
	for (uint32_t zi = 0; zi < 120; zi++)
	{
		POINT4D zp = {(double)(119 - zi), (double)((119 - zi) % 2), 0.0, 0.0};
		ptarray_set_point4d(zpart_pa, zi, &zp);
	}
	LWGEOM *zref = lwline_as_lwgeom(lwline_construct(SRID_UNKNOWN, NULL, zref_pa));
	LWGEOM *zpart = lwline_as_lwgeom(lwline_construct(SRID_UNKNOWN, NULL, zpart_pa));
	LWGEOM *zpart_rev = lwgeom_reverse(zpart);
	_lwt_OrientLinesFromReference(zpart, zref);
	CU_ASSERT_TRUE(lwgeom_same(zpart, zpart_rev));

	lwgeom_free(zpart_rev);
	lwgeom_free(zpart);
	lwgeom_free(zref);
	lwgeom_free(merged_expected);
	lwgeom_free(fold_ref);
	lwgeom_free(merged_rev);
	lwgeom_free(drifted_expected);
	lwgeom_free(drifted_rev);
	lwgeom_free(ref);
	lwgeom_free(fold_expected);
	lwgeom_free(fold_noded);
	lwgeom_free(pure_fold);
	lwgeom_free(noded);
	lwgeom_free(folded_tail);
}

static int
topo_internal_suite_init(void)
{
	lwgeom_geos_init(lwnotice);
	return 0;
}

void
topo_internal_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("topology_internal", topo_internal_suite_init, NULL);
	PG_ADD_TEST(suite, test_node_hits);
	PG_ADD_TEST(suite, test_zero_tolerance_decimation_phase);
	PG_ADD_TEST(suite, test_positive_tolerance_decimation_phase);
	PG_ADD_TEST(suite, test_motion_boundary_node_rule);
	PG_ADD_TEST(suite, test_cached_crossing_repair_budget);
	PG_ADD_TEST(suite, test_original_endpoint_repair_budget);
	PG_ADD_TEST(suite, test_contact_attachment_status);
	PG_ADD_TEST(suite, test_cleanup_tolerance);
	PG_ADD_TEST(suite, test_component_cleanup_certificate);
	PG_ADD_TEST(suite, test_snap_segment_preserves_ordinates);
	PG_ADD_TEST(suite, test_robust_point_in_ring);
	PG_ADD_TEST(suite, test_orient_lines_from_reference);
}

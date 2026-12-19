/**********************************************************************
 * PostGIS - Spatial Types for PostgreSQL
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 * Distributed under the GNU General Public Licence. See COPYING.
 **********************************************************************/

#include "CUnit/Basic.h"
#include "cu_tester.h"
#include "lwgeom_geos.h"
#include "topo/lwt_repair_patch.h"
#include "topo/lwt_tolerance.h"

#define COUNT(a) (sizeof(a) / sizeof(*(a)))

static LWT_ISO_NODE
repair_node(LWT_ELEMID id, const char *wkt)
{ return (LWT_ISO_NODE){.node_id = id, .geom = lwgeom_as_lwpoint(lwgeom_from_wkt(wkt, LW_PARSER_CHECK_NONE))}; }

static LWT_ISO_EDGE
repair_edge(LWT_ELEMID id, LWT_ELEMID start, LWT_ELEMID end, const char *wkt)
{
	return (LWT_ISO_EDGE){.edge_id = id,
			      .start_node = start,
			      .end_node = end,
			      .geom = lwgeom_as_lwline(lwgeom_from_wkt(wkt, LW_PARSER_CHECK_NONE))};
}

static void
free_repair_input(const LWT_REPAIR_INPUT *input)
{
	for (uint32_t i = 0; i < input->nnodes; i++)
		lwpoint_free(input->nodes[i].geom);
	for (uint32_t i = 0; i < input->nedges; i++)
		lwline_free(input->edges[i].geom);
}

static bool
plan_repair(const LWT_REPAIR_INPUT *input, double tolerance, LWT_REPAIR_PATCH *patch)
{
	bool success = _lwt_PlanRepairPatch(input, tolerance, NULL, patch);
	CU_ASSERT_TRUE(success);
	if (success)
	{
		CU_ASSERT_EQUAL(patch->status, LWT_REPAIR_OK);
		CU_ASSERT_TRUE(_lwt_CheckRepairPatch(input, patch, tolerance));
	}
	else
	{
		fprintf(stderr, "repair status %d\n", patch->status);
	}
	return success;
}

static void
assert_refused(const LWT_REPAIR_INPUT *input,
	       double tolerance,
	       const LWT_REPAIR_LIMITS *limits,
	       LWT_REPAIR_STATUS status)
{
	LWT_REPAIR_PATCH patch;
	CU_ASSERT_FALSE(_lwt_PlanRepairPatch(input, tolerance, limits, &patch));
	CU_ASSERT_EQUAL(patch.status, status);
	CU_ASSERT_FALSE(patch.node_map || patch.edges || patch.edge_map);
	CU_ASSERT_EQUAL(patch.nnode_map + patch.nedges + patch.nedge_map, 0);
	_lwt_FreeRepairPatch(&patch);
}

static const LWT_ISO_EDGE *
patch_edge(const LWT_REPAIR_PATCH *patch, LWT_ELEMID id)
{
	for (uint32_t i = 0; i < patch->nedges; i++)
		if (patch->edges[i].edge_id == id)
			return &patch->edges[i];
	return NULL;
}

static void
assert_crossing(const LWT_REPAIR_INPUT *input, const LWT_REPAIR_PATCH *patch, double tolerance)
{
	LWT_ELEMID contact = 0;
	CU_ASSERT_EQUAL(patch->nnode_map, input->nnodes + 1);
	CU_ASSERT_EQUAL(patch->nedges, input->nedges * 2);
	CU_ASSERT_EQUAL(patch->nedge_map, input->nedges * 2);
	for (uint32_t i = 0; i < patch->nnode_map; i++)
	{
		const LWT_REPAIR_NODE *node = &patch->node_map[i];
		if (node->old_node == 0)
		{
			POINT2D point;
			CU_ASSERT_EQUAL(contact, 0);
			CU_ASSERT_TRUE_FATAL(getPoint2d_p(node->geom->point, 0, &point));
			CU_ASSERT_DOUBLE_EQUAL(point.x, 1.0 / 3, tolerance);
			CU_ASSERT_DOUBLE_EQUAL(point.y, 1.0 / 3, tolerance);
			contact = node->new_node;
		}
	}
	CU_ASSERT_TRUE(contact < 0);
	for (uint32_t i = 0; i < input->nedges; i++)
	{
		const LWT_ISO_EDGE *source = &input->edges[i];
		LWGEOM *halves[2];
		uint32_t n = 0;
		for (uint32_t j = 0; j < patch->nedge_map; j++)
		{
			const LWT_REPAIR_EDGE *map = &patch->edge_map[j];
			if (map->old_edge != source->edge_id)
				continue;
			const LWT_ISO_EDGE *edge = patch_edge(patch, map->new_edge_slot);
			CU_ASSERT_PTR_NOT_NULL_FATAL(edge);
			CU_ASSERT_TRUE(edge->start_node == contact || edge->end_node == contact);
			CU_ASSERT_TRUE_FATAL(n < COUNT(halves));
			halves[n++] = (LWGEOM *)edge->geom;
		}
		CU_ASSERT_EQUAL_FATAL(n, COUNT(halves));
		LWCOLLECTION linework = {.type = MULTILINETYPE, .geoms = halves, .ngeoms = n, .maxgeoms = n};
		CU_ASSERT_TRUE(
		    _lwt_LineworkWithinTolerance((LWGEOM *)source->geom, (LWGEOM *)&linework, tolerance, UINT64_MAX));
	}
}

static void
test_repair_crossing(void)
{
	LWT_ISO_NODE nodes[] = {
	    repair_node(1, "POINT(0 0)"),
	    repair_node(2, "POINT(1 1)"),
	    repair_node(3, "POINT(0 1)"),
	    repair_node(4, "POINT(1 -1)"),
	    repair_node(5, "POINT(0 -1)"),
	    repair_node(6, "POINT(1 3)"),
	};
	LWT_ISO_EDGE edges[] = {
	    repair_edge(10, 1, 2, "LINESTRING(0 0,1 1)"),
	    repair_edge(20, 3, 4, "LINESTRING(0 1,1 -1)"),
	    repair_edge(30, 5, 6, "LINESTRING(0 -1,1 3)"),
	};
	const double tolerance = 1e-12;
	LWT_REPAIR_INPUT input = {.nodes = nodes, .nnodes = 4, .edges = edges, .nedges = 2};
	LWT_REPAIR_PATCH patch, reversed;

	/* #5862-style crossing. The common point cannot be stored at zero tolerance. */
	assert_refused(&input, 0, NULL, LWT_REPAIR_NONREPRESENTABLE);
	assert_refused(&input, 1e-20, NULL, LWT_REPAIR_DISPLACEMENT);
	if (plan_repair(&input, tolerance, &patch))
		assert_crossing(&input, &patch, tolerance);
	_lwt_FreeRepairPatch(&patch);
	const bool fixed[] = {true, false};
	input.fixed = fixed;
	assert_refused(&input, tolerance, NULL, LWT_REPAIR_FIXED);
	input.fixed = NULL;

	/* #4758 / #6121. All three contacts must use one node in either input order. */
	input.nnodes = COUNT(nodes);
	input.nedges = COUNT(edges);
	if (plan_repair(&input, tolerance, &patch))
	{
		assert_crossing(&input, &patch, tolerance);
		LWT_ISO_NODE reversed_nodes[] = {nodes[5], nodes[4], nodes[3], nodes[2], nodes[1], nodes[0]};
		LWT_ISO_EDGE reversed_edges[] = {edges[2], edges[1], edges[0]};
		LWT_REPAIR_INPUT reversed_input = input;
		reversed_input.nodes = reversed_nodes;
		reversed_input.edges = reversed_edges;
		if (plan_repair(&reversed_input, tolerance, &reversed))
			CU_ASSERT_TRUE(_lwt_CheckRepairPatch(&input, &reversed, tolerance));
		_lwt_FreeRepairPatch(&reversed);

		CU_ASSERT_FALSE(_lwt_CheckRepairPatch(&input, &patch, 0));
	}
	_lwt_FreeRepairPatch(&patch);
	free_repair_input(&input);
}

static void
test_repair_self_node(void)
{
	LWT_ISO_NODE nodes[] = {repair_node(1, "POINT(0 0)"), repair_node(2, "POINT(2 0)")};
	LWT_ISO_EDGE edge = repair_edge(10, 1, 2, "LINESTRING(0 0,2 2,0 2,2 0)");
	LWT_REPAIR_INPUT input = {.nodes = nodes, .nnodes = COUNT(nodes), .edges = &edge, .nedges = 1};
	LWT_REPAIR_PATCH patch;

	CU_ASSERT_FALSE(lwgeom_is_simple((LWGEOM *)edge.geom));
	if (plan_repair(&input, 0, &patch))
	{
		CU_ASSERT_EQUAL(patch.nnode_map, 3);
		CU_ASSERT_EQUAL(patch.nedges, 3);
		CU_ASSERT_EQUAL(patch.nedge_map, 3);
		uint32_t loops = 0;
		for (uint32_t i = 0; i < patch.nedges; i++)
		{
			CU_ASSERT_TRUE(lwgeom_is_simple((LWGEOM *)patch.edges[i].geom));
			loops += patch.edges[i].start_node == patch.edges[i].end_node;
		}
		CU_ASSERT_EQUAL(loops, 1);
		/* Reversing a loop preserves connectivity and set coverage. */
		if (patch.nedge_map == 3)
		{
			patch.edge_map[1].direction *= -1;
			CU_ASSERT_FALSE(_lwt_CheckRepairPatch(&input, &patch, 0));
			patch.edge_map[1].direction *= -1;
			patch.edge_map[0].source_end = patch.edge_map[1].source_start = 0.25;
			CU_ASSERT_FALSE(_lwt_CheckRepairPatch(&input, &patch, 0));
		}
	}
	_lwt_FreeRepairPatch(&patch);
	free_repair_input(&input);
}

static void
test_repair_nodes(void)
{
	LWT_ISO_NODE nodes[] = {
	    repair_node(1, "POINT(0 0)"),
	    repair_node(2, "POINT(4 0)"),
	    repair_node(3, "POINT(2 0)"),
	    repair_node(4, "POINT(2 -0)"),
	};
	LWT_ISO_EDGE edges[] = {
	    repair_edge(10, 1, 2, "LINESTRING(0 0,0 0,4 0,4 0)"),
	    repair_edge(20, 3, 4, "LINESTRING(2 0,2 0)"),
	};
	const bool referenced[] = {false, false, false, true};
	LWT_REPAIR_INPUT input = {
	    .nodes = nodes, .nnodes = COUNT(nodes), .edges = edges, .nedges = COUNT(edges), .referenced = referenced};
	LWT_REPAIR_PATCH patch;

	if (plan_repair(&input, 0, &patch))
	{
		CU_ASSERT_EQUAL(patch.nnode_map, COUNT(nodes));
		CU_ASSERT_EQUAL(patch.nedges, 2);
		CU_ASSERT_EQUAL(patch.nedge_map, 2);
		uint32_t merged = 0;
		for (uint32_t i = 0; i < patch.nnode_map; i++)
			merged += patch.node_map[i].old_node == 3 && patch.node_map[i].new_node == 4;
		/* Equal XY with opposite zero signs must also give stable EWKB. */
		LWT_ISO_NODE swapped[] = {nodes[0], nodes[1], nodes[3], nodes[2]};
		const bool flags[] = {false, false, true, false};
		LWT_REPAIR_INPUT reverse = input;
		reverse.nodes = swapped;
		reverse.referenced = flags;
		CU_ASSERT_TRUE(_lwt_CheckRepairPatch(&reverse, &patch, 0));
		CU_ASSERT_EQUAL(merged, 1);
		for (uint32_t i = 0; i < patch.nedges; i++)
		{
			CU_ASSERT_TRUE(patch.edges[i].start_node == 4 || patch.edges[i].end_node == 4);
			CU_ASSERT_EQUAL(patch.edges[i].geom->points->npoints, 2);
		}
		for (uint32_t i = 0; i < patch.nedge_map; i++)
			CU_ASSERT_EQUAL(patch.edge_map[i].old_edge, 10);
	}
	_lwt_FreeRepairPatch(&patch);
	free_repair_input(&input);
}

static void
test_repair_bad_geometries(void)
{
	LWT_ISO_NODE nodes[] = {
	    repair_node(1, "POINT(0 0)"),
	    repair_node(2, "POINT(4 0)"),
	    repair_node(3, "POINT(0 0.125)"),
	    repair_node(4, "POINT(4 0.125)"),
	};
	LWT_ISO_EDGE edge = repair_edge(10, 1, 2, "LINESTRING(0 0.125,4 0.125)");
	LWT_REPAIR_INPUT input = {.nodes = nodes, .nnodes = 2, .edges = &edge, .nedges = 1};
	LWT_REPAIR_PATCH patch;

	assert_refused(&input, 0, NULL, LWT_REPAIR_ENDPOINT);
	if (plan_repair(&input, 0.125, &patch) && patch.nedges == 1)
	{
		CU_ASSERT_EQUAL(getPoint4d(patch.edges[0].geom->points, 0).y, 0);
		CU_ASSERT_EQUAL(getPoint4d(edge.geom->points, 0).y, 0.125);
		CU_ASSERT_EQUAL(patch.edge_map[0].displacement, 0.125);
		FLAGS_SET_Z(patch.edges[0].geom->flags, 1);
		CU_ASSERT_FALSE(_lwt_CheckRepairPatch(&input, &patch, 0.125));
		FLAGS_SET_Z(patch.edges[0].geom->flags, 0);
	}
	_lwt_FreeRepairPatch(&patch);

	/* Existing nodes at the actual endpoints allow an exact FK repair. */
	input.nnodes = COUNT(nodes);
	if (plan_repair(&input, 0, &patch))
	{
		const LWT_ISO_EDGE *result = patch_edge(&patch, 10);
		CU_ASSERT_PTR_NOT_NULL(result);
		if (result)
		{
			CU_ASSERT_EQUAL(result->start_node, 3);
			CU_ASSERT_EQUAL(result->end_node, 4);
			CU_ASSERT_TRUE(lwline_same(result->geom, edge.geom));
		}
	}
	_lwt_FreeRepairPatch(&patch);

	lwline_free(edge.geom);
	edge = repair_edge(10, 1, 2, "LINESTRING(0 0,NaN 0,4 0)");
	assert_refused(&input, 0.125, NULL, LWT_REPAIR_INVALID);
	lwline_free(edge.geom);
	edge = repair_edge(10, 1, 2, "LINESTRING(0 0,Inf 0,4 0)");
	assert_refused(&input, 0.125, NULL, LWT_REPAIR_INVALID);
	lwline_free(edge.geom);
	edge = repair_edge(10, 1, 2, "LINESTRING EMPTY");
	assert_refused(&input, 0.125, NULL, LWT_REPAIR_INVALID);
	free_repair_input(&input);
}

static void
test_repair_overlap(void)
{
	LWT_ISO_NODE nodes[] = {
	    repair_node(1, "POINT(0 0)"),
	    repair_node(2, "POINT(4 0)"),
	    repair_node(3, "POINT(3 0)"),
	    repair_node(4, "POINT(1 0)"),
	    repair_node(5, "POINT(0 2)"),
	    repair_node(6, "POINT(4 2)"),
	};
	LWT_ISO_EDGE edges[] = {
	    repair_edge(10, 1, 2, "LINESTRING(0 0,4 0)"),
	    repair_edge(20, 3, 4, "LINESTRING(3 0,1 0)"),
	    repair_edge(30, 5, 6, "LINESTRING(0 2,4 2)"),
	};
	const bool fixed[] = {false, false, true};
	LWT_REPAIR_INPUT input = {
	    .nodes = nodes, .nnodes = COUNT(nodes), .edges = edges, .nedges = COUNT(edges), .fixed = fixed};
	const LWT_REPAIR_LIMITS limits = {.max_elements = 100, .max_segment_pairs = 0};
	LWT_REPAIR_PATCH patch;

	assert_refused(&input, 0, &limits, LWT_REPAIR_LIMIT);
	if (plan_repair(&input, 0, &patch))
	{
		CU_ASSERT_EQUAL(patch.nedges, 4);
		CU_ASSERT_EQUAL(patch.nedge_map, 5);
		const LWT_ISO_EDGE *fixed_edge = patch_edge(&patch, 30);
		CU_ASSERT_PTR_NOT_NULL(fixed_edge);
		if (fixed_edge)
		{
			CU_ASSERT_EQUAL(fixed_edge->start_node, 5);
			CU_ASSERT_EQUAL(fixed_edge->end_node, 6);
			CU_ASSERT_TRUE(lwline_same(fixed_edge->geom, edges[2].geom));
		}
		uint32_t shared = 0;
		for (uint32_t i = 0; i < patch.nedge_map; i++)
		{
			LWT_REPAIR_EDGE *map = &patch.edge_map[i];
			if (map->old_edge == 10 && map->ordinal == 1)
				CU_ASSERT_EQUAL(map->new_edge_slot, 10);
			if (map->old_edge != 20)
				continue;
			CU_ASSERT_EQUAL(map->new_edge_slot, 20);
			for (uint32_t j = 0; j < patch.nedge_map; j++)
			{
				LWT_REPAIR_EDGE *other = &patch.edge_map[j];
				if (other->old_edge != 10 || other->new_edge_slot != map->new_edge_slot)
					continue;
				shared++;
				CU_ASSERT_EQUAL(other->ordinal, 2);
				CU_ASSERT_EQUAL(map->ordinal, 1);
				CU_ASSERT_EQUAL(other->direction, -1);
				CU_ASSERT_EQUAL(map->direction, 1);
				map->direction = -map->direction;
				CU_ASSERT_FALSE(_lwt_CheckRepairPatch(&input, &patch, 0));
				map->direction = -map->direction;
			}
		}
		CU_ASSERT_EQUAL(shared, 1);
	}
	_lwt_FreeRepairPatch(&patch);
	free_repair_input(&input);
}

static void
test_repair_z(void)
{
	LWT_ISO_NODE nodes[] = {
	    repair_node(1, "POINT Z(0 0 0)"),
	    repair_node(2, "POINT Z(5 5 5)"),
	    repair_node(3, "POINT Z(0 2 0)"),
	    repair_node(4, "POINT Z(2 0 2)"),
	};
	LWT_ISO_EDGE edges[] = {
	    repair_edge(10, 1, 2, "LINESTRING Z(0 0 0,5 5 5)"),
	    repair_edge(20, 3, 4, "LINESTRING Z(0 2 0,2 0 2)"),
	};
	LWT_REPAIR_INPUT input = {
	    .nodes = nodes, .nnodes = COUNT(nodes), .edges = edges, .nedges = COUNT(edges), .hasz = true};
	LWT_REPAIR_PATCH patch;

	if (plan_repair(&input, 0, &patch))
	{
		CU_ASSERT_EQUAL(patch.nnode_map, 5);
		CU_ASSERT_EQUAL(patch.nedges, 4);
		for (uint32_t i = 0; i < patch.nnode_map; i++)
		{
			if (patch.node_map[i].old_node == 0)
			{
				POINT4D point = getPoint4d(patch.node_map[i].geom->point, 0);
				CU_ASSERT_TRUE(lwgeom_has_z((LWGEOM *)patch.node_map[i].geom));
				CU_ASSERT_EQUAL(point.z, 1);
			}
		}
	}
	_lwt_FreeRepairPatch(&patch);

	lwpoint_free(nodes[2].geom);
	lwpoint_free(nodes[3].geom);
	lwline_free(edges[1].geom);
	nodes[2] = repair_node(3, "POINT Z(0 2 2)");
	nodes[3] = repair_node(4, "POINT Z(2 0 4)");
	edges[1] = repair_edge(20, 3, 4, "LINESTRING Z(0 2 2,2 0 4)");
	assert_refused(&input, 0, NULL, LWT_REPAIR_Z_CONFLICT);
	free_repair_input(&input);
}

static void
test_repair_snap_crossing(void)
{
	/* Snapping both ends first would erase the crossing at (1,0). */
	LWT_ISO_NODE nodes[] = {repair_node(1, "POINT(0 0.125)"),
				repair_node(2, "POINT(2 0.125)"),
				repair_node(3, "POINT(1 -1)"),
				repair_node(4, "POINT(1 0.0625)")};
	LWT_ISO_EDGE edges[] = {repair_edge(10, 1, 2, "LINESTRING(0 0,2 0)"),
				repair_edge(20, 3, 4, "LINESTRING(1 -1,1 0.0625)")};
	LWT_REPAIR_INPUT input = {.nodes = nodes, .nnodes = 4, .edges = edges, .nedges = 2};
	LWT_REPAIR_PATCH patch;
	if (plan_repair(&input, 0.125, &patch))
	{
		CU_ASSERT_EQUAL(patch.nedges, 4);
		CU_ASSERT_EQUAL(patch.nnode_map, 5);
		if (patch.nnode_map == 5)
		{
			POINT4D pt = getPoint4d(patch.node_map[4].geom->point, 0);
			CU_ASSERT_EQUAL(pt.x, 1);
			CU_ASSERT_EQUAL(pt.y, 0);
		}
	}
	_lwt_FreeRepairPatch(&patch);
	free_repair_input(&input);
}

static void
test_repair_joint_endpoints(void)
{
	LWT_ISO_NODE nodes[] = {repair_node(1, "POINT(0 0.125)"),
				repair_node(2, "POINT(4 0.125)"),
				repair_node(3, "POINT(0 -0.125)"),
				repair_node(4, "POINT(4 -0.125)")};
	LWT_ISO_EDGE edges[] = {repair_edge(10, 1, 2, "LINESTRING(0 0,4 0)"),
				repair_edge(20, 3, 4, "LINESTRING(0 0,4 0)")};
	LWT_REPAIR_INPUT input = {.nodes = nodes, .nnodes = 4, .edges = edges, .nedges = 2};
	LWT_REPAIR_PATCH patch;
	/* Both moves pass separate displacement checks but tear the overlap apart. */
	assert_refused(&input, 0.125, NULL, LWT_REPAIR_ENDPOINT);
	edges[1].start_node = 1;
	edges[1].end_node = 2;
	if (plan_repair(&input, 0.125, &patch))
	{
		CU_ASSERT_EQUAL(patch.nedges, 1);
		CU_ASSERT_EQUAL(patch.nedge_map, 2);
	}
	_lwt_FreeRepairPatch(&patch);
	lwline_free(edges[1].geom);
	edges[1] = repair_edge(20, 1, 4, "LINESTRING(0 0,4 -0.125)");
	if (plan_repair(&input, 0.125, &patch))
	{
		CU_ASSERT_EQUAL(patch.nedges, 2);
		CU_ASSERT_EQUAL(patch.nnode_map, 4);
	}
	_lwt_FreeRepairPatch(&patch);
	free_repair_input(&input);
}

static void
test_repair_no_nodes(void)
{
	/* Edges without any node have missing endpoints, whatever their SRID. */
	LWT_ISO_EDGE edges[] = {repair_edge(10, 1, 2, "SRID=4326;LINESTRING(0 0,1 0)")};
	LWT_REPAIR_INPUT input = {.edges = edges, .nedges = COUNT(edges)};
	assert_refused(&input, 0, NULL, LWT_REPAIR_ENDPOINT);
	assert_refused(&input, 0.125, NULL, LWT_REPAIR_ENDPOINT);
	free_repair_input(&input);
}

static void
test_repair_snap_merged(void)
{
	/* Snapping to a merged node publishes the survivor's zero sign. */
	LWT_ISO_NODE nodes[] = {
	    repair_node(1, "POINT(0 1)"), repair_node(3, "POINT(-0 0)"), repair_node(4, "POINT(0 0)")};
	LWT_ISO_EDGE edges[] = {repair_edge(10, 3, 1, "LINESTRING(0.0625 0,0 1)")};
	const bool referenced[] = {false, false, true};
	LWT_REPAIR_INPUT input = {
	    .nodes = nodes, .nnodes = COUNT(nodes), .edges = edges, .nedges = COUNT(edges), .referenced = referenced};
	LWT_REPAIR_PATCH patch;
	if (plan_repair(&input, 0.125, &patch))
	{
		const LWT_ISO_EDGE *result = patch_edge(&patch, 10);
		CU_ASSERT_PTR_NOT_NULL(result);
		if (result)
		{
			/* Compare bits: -fno-signed-zeros may fold signbit(). */
			uint64_t bits;
			memcpy(&bits, &getPoint2d_cp(result->geom->points, 0)->x, sizeof(bits));
			CU_ASSERT_EQUAL(result->start_node, 4);
			CU_ASSERT_EQUAL(bits, 0);
		}
	}
	_lwt_FreeRepairPatch(&patch);
	free_repair_input(&input);
}

static int
cleanup_repair_suite(void)
{
	lwgeom_geos_finish();
	return 0;
}

static void
test_repair_fixed_overlap(void)
{
	LWT_ISO_NODE nodes[] = {repair_node(1, "POINT(0 0)"), repair_node(2, "POINT(4 0)")};
	LWT_ISO_EDGE edges[] = {repair_edge(10, 1, 2, "LINESTRING(0 0,2 1,4 0)"),
				repair_edge(20, 2, 1, "LINESTRING(4 0,2 1,-0 0)")};
	const bool fixed[] = {false, true};
	LWT_REPAIR_INPUT input = {.nodes = nodes, .nnodes = 2, .edges = edges, .nedges = 2, .fixed = fixed};
	LWT_REPAIR_PATCH patch;
	if (plan_repair(&input, 0, &patch))
	{
		CU_ASSERT_EQUAL(patch.nedges, 1);
		CU_ASSERT_PTR_NOT_NULL(patch_edge(&patch, 20));
		CU_ASSERT_EQUAL(patch.nedge_map, 2);
	}
	_lwt_FreeRepairPatch(&patch);
	free_repair_input(&input);
}

static void
test_repair_snap_close_nodes_and_collapse(void)
{
	/* Referenced node wins over close incident node; exact dist == tol does not merge. */
	LWT_ISO_NODE nodes[] = {
	    repair_node(1, "POINT(20 0)"),
	    repair_node(2, "POINT(25 0)"),
	    repair_node(3, "POINT(25.003 0)"),
	    repair_node(4, "POINT(30 0)"),
	    repair_node(5, "POINT(25 4)"),
	    repair_node(6, "POINT(40 0)"),
	    repair_node(7, "POINT(40.0625 0)"),
	};
	LWT_ISO_EDGE edges[] = {
	    repair_edge(10, 1, 2, "LINESTRING(20 0,25 0)"),
	    repair_edge(20, 2, 3, "LINESTRING(25 0,25.003 0)"),
	    repair_edge(30, 3, 4, "LINESTRING(25.003 0,30 0)"),
	    repair_edge(40, 3, 5, "LINESTRING(25.003 0,25 4)"),
	};
	const bool referenced[] = {false, false, true, false, false, false, false};
	LWT_REPAIR_INPUT input = {
	    .nodes = nodes,
	    .nnodes = COUNT(nodes),
	    .edges = edges,
	    .nedges = COUNT(edges),
	    .referenced = referenced,
	    .snap_close = true,
	};
	LWT_REPAIR_PATCH patch;

	if (plan_repair(&input, 0.0625, &patch))
	{
		int merged_2_to_3 = 0, exact_boundary_untouched = 0;
		for (uint32_t i = 0; i < patch.nnode_map; i++)
		{
			if (patch.node_map[i].old_node == 2 && patch.node_map[i].new_node == 3)
				merged_2_to_3++;
			if (patch.node_map[i].old_node == 7 && patch.node_map[i].new_node == 7)
				exact_boundary_untouched++;
		}
		CU_ASSERT_EQUAL(merged_2_to_3, 1);
		CU_ASSERT_EQUAL(exact_boundary_untouched, 1);
		CU_ASSERT_PTR_NULL(patch_edge(&patch, 20));
		CU_ASSERT_EQUAL(patch.nedges, 3);
		CU_ASSERT_EQUAL(patch.nedge_map, 3);
	}
	_lwt_FreeRepairPatch(&patch);

	/* Fixed-edge endpoint stays pinned and absorbs a close non-fixed node. */
	const bool fixed[] = {true, false, false, false};
	input.fixed = fixed;
	input.referenced = NULL;
	if (plan_repair(&input, 0.0625, &patch))
	{
		int merged_3_to_2 = 0;
		for (uint32_t i = 0; i < patch.nnode_map; i++)
			if (patch.node_map[i].old_node == 3 && patch.node_map[i].new_node == 2)
				merged_3_to_2++;
		CU_ASSERT_EQUAL(merged_3_to_2, 1);
		CU_ASSERT_PTR_NOT_NULL(patch_edge(&patch, 10));
	}
	_lwt_FreeRepairPatch(&patch);
	free_repair_input(&input);
}

static void
test_repair_snap_close_segments_and_vertices(void)
{
	/* Sliver interior vertex (5, 0.001) snaps onto bottom segment (0,0)->(10,0),
	 * merging edges 10 and 20; node 5 at (25, 0.005) snaps onto V-bend;
	 * close interior vertices on 30/40 resolve without cross-insertion. */
	LWT_ISO_NODE nodes[] = {
	    repair_node(1, "POINT(0 0)"),
	    repair_node(2, "POINT(10 0)"),
	    repair_node(3, "POINT(20 1)"),
	    repair_node(4, "POINT(30 1)"),
	    repair_node(5, "POINT(25 0)"),
	    repair_node(6, "POINT(25 -2)"),
	    repair_node(7, "POINT(40 0)"),
	    repair_node(8, "POINT(50 0)"),
	};
	LWT_ISO_EDGE edges[] = {
	    repair_edge(10, 1, 2, "LINESTRING(0 0,10 0)"),
	    repair_edge(20, 1, 2, "LINESTRING(0 0,5 0.001,10 0)"),
	    repair_edge(30, 3, 4, "LINESTRING(20 1,25 0.005,30 1)"),
	    repair_edge(40, 5, 6, "LINESTRING(25 0,25 -2)"),
	    repair_edge(50, 7, 8, "LINESTRING(40 0,45 0.001,50 0)"),
	    repair_edge(60, 7, 8, "LINESTRING(40 0,45 0.002,50 0)"),
	};
	LWT_REPAIR_INPUT input = {
	    .nodes = nodes,
	    .nnodes = COUNT(nodes),
	    .edges = edges,
	    .nedges = COUNT(edges),
	    .snap_close = true,
	};
	LWT_REPAIR_PATCH patch;

	if (plan_repair(&input, 0.01, &patch))
	{
		const LWT_ISO_EDGE *e30 = patch_edge(&patch, 30);
		CU_ASSERT_EQUAL(patch.nnode_map, COUNT(nodes));
		CU_ASSERT_EQUAL(patch.nedges, 5);
		CU_ASSERT_EQUAL(patch.nedge_map, 7);
		CU_ASSERT_PTR_NOT_NULL(e30);
		if (e30)
			CU_ASSERT_TRUE(e30->start_node == 5 || e30->end_node == 5);
	}
	_lwt_FreeRepairPatch(&patch);

	/* Strictly smaller tolerance leaves 0.001 pairs untouched. */
	if (plan_repair(&input, 0.0005, &patch))
	{
		CU_ASSERT_EQUAL(patch.nedges, COUNT(edges));
		CU_ASSERT_EQUAL(patch.nedge_map, COUNT(edges));
	}
	_lwt_FreeRepairPatch(&patch);
	free_repair_input(&input);
}

static void
test_repair_snap_close_ring_and_fixed_vertex(void)
{
	/* Normal closed ring must not collapse; introducing an interior split on
	 * a fixed edge refuses cleanly with LWT_REPAIR_FIXED. */
	LWT_ISO_NODE nodes[] = {
	    repair_node(1, "POINT(0 0)"),
	    repair_node(2, "POINT(0 0.004)"),
	    repair_node(3, "POINT(10 0)"),
	};
	LWT_ISO_EDGE edges[] = {
	    repair_edge(10, 1, 1, "LINESTRING(0 0,10 0,10 10,0 10,0 0)"),
	    repair_edge(20, 2, 3, "LINESTRING(0 0.004,5 -0.002,10 0)"),
	};
	const bool fixed[] = {false, true};
	LWT_REPAIR_INPUT input = {
	    .nodes = nodes,
	    .nnodes = 1,
	    .edges = edges,
	    .nedges = 1,
	    .snap_close = true,
	};
	LWT_REPAIR_PATCH patch;

	if (plan_repair(&input, 0.01, &patch))
	{
		CU_ASSERT_EQUAL(patch.nedges, 1);
		CU_ASSERT_PTR_NOT_NULL(patch_edge(&patch, 10));
	}
	_lwt_FreeRepairPatch(&patch);

	input.nnodes = COUNT(nodes);
	input.nedges = COUNT(edges);
	input.fixed = fixed;
	assert_refused(&input, 0.01, NULL, LWT_REPAIR_FIXED);
	free_repair_input(&input);
}

void topo_repair_patch_suite_setup(void);
void
topo_repair_patch_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("topo_repair_patch", NULL, cleanup_repair_suite);
	PG_ADD_TEST(suite, test_repair_crossing);
	PG_ADD_TEST(suite, test_repair_self_node);
	PG_ADD_TEST(suite, test_repair_nodes);
	PG_ADD_TEST(suite, test_repair_bad_geometries);
	PG_ADD_TEST(suite, test_repair_overlap);
	PG_ADD_TEST(suite, test_repair_z);
	PG_ADD_TEST(suite, test_repair_snap_crossing);
	PG_ADD_TEST(suite, test_repair_fixed_overlap);
	PG_ADD_TEST(suite, test_repair_joint_endpoints);
	PG_ADD_TEST(suite, test_repair_no_nodes);
	PG_ADD_TEST(suite, test_repair_snap_merged);
	PG_ADD_TEST(suite, test_repair_snap_close_nodes_and_collapse);
	PG_ADD_TEST(suite, test_repair_snap_close_segments_and_vertices);
	PG_ADD_TEST(suite, test_repair_snap_close_ring_and_fixed_vertex);
}

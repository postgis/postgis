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
 * Copyright (C) 2015-2026 Sandro Santilli <strk@kbt.io>
 * Copyright (C) 2025-2026 Darafei Praliaskouski <me@komzpa.net>
 *
 **********************************************************************/

#include "../postgis_config.h"

// #define POSTGIS_DEBUG_LEVEL 1
// #define POSTGIS_DEBUG_GEOMETRY_WKB 1
#include "lwgeom_log.h"

#include "liblwgeom_internal.h"
#include "liblwgeom_topo_internal.h"
#include "lwt_node_edges.h"
#include "lwt_edgeend_star.h"
#include "lwgeom_geos.h"

#include <gmp.h>

#include <float.h>
#include <inttypes.h>
#include <math.h>
#include <string.h>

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

static bool
_lwt_describe_point(const LWPOINT *pt, char *buf, size_t bufsize)
{
	POINT2D p;

	if (!pt || !pt->point || !pt->point->npoints)
		return false;

	getPoint2d_p(pt->point, 0, &p);
	snprintf(buf, bufsize, " at POINT(%.15g %.15g)", p.x, p.y);
	return true;
}

static int
_lwt_compare_elemid(const void *a, const void *b)
{
	const LWT_ELEMID *ea = a;
	const LWT_ELEMID *eb = b;

	if (*ea < *eb)
		return -1;
	if (*ea > *eb)
		return 1;
	return 0;
}

static void
_lwt_sort_unique_elemids(LWT_ELEMID *ids, uint64_t *num_ids)
{
	uint64_t i;
	uint64_t unique_count;

	if (*num_ids < 2)
		return;

	qsort(ids, *num_ids, sizeof(LWT_ELEMID), _lwt_compare_elemid);

	unique_count = 1;
	for (i = 1; i < *num_ids; ++i)
	{
		if (ids[i] != ids[unique_count - 1])
			ids[unique_count++] = ids[i];
	}
	*num_ids = unique_count;
}

typedef struct {
	LWT_ELEMID *ids;
	uint64_t num_ids;
} LWT_RING_EDGE_IDS;

typedef struct {
	LWT_ISO_EDGE *edges;
	uint64_t numfaceedges;
	LWT_ISO_EDGE *sorted_edges;
	uint8_t *visited;
	LWT_ELEMID *boundary_edge_ids;
	LWT_RING_EDGE_IDS *linked_rings;
	uint64_t linked_ring_count;
	LWT_RING_EDGE_IDS *minimal_rings;
	uint64_t minimal_ring_count;
	LWT_ISO_EDGE *boundary_edges;
	LWT_ELEMID *missing_edge_ids;
	LWT_ISO_EDGE *missing_edges;
	uint64_t num_missing_edges;
} LWT_FACE_GEOM_BUFFERS;

static void
_lwt_release_ring_list(LWT_RING_EDGE_IDS **rings, uint64_t *num_rings)
{
	if (rings && *rings)
	{
		for (uint64_t i = 0; i < *num_rings; ++i)
			lwfree((*rings)[i].ids);
		lwfree(*rings);
		*rings = NULL;
	}
	if (num_rings)
		*num_rings = 0;
}

static void
_lwt_release_face_geometry_buffers(LWT_FACE_GEOM_BUFFERS *buf)
{
	_lwt_release_ring_list(&buf->linked_rings, &buf->linked_ring_count);
	_lwt_release_ring_list(&buf->minimal_rings, &buf->minimal_ring_count);
	if (buf->boundary_edge_ids)
	{
		lwfree(buf->boundary_edge_ids);
		buf->boundary_edge_ids = NULL;
	}
	if (buf->visited)
	{
		lwfree(buf->visited);
		buf->visited = NULL;
	}
	if (buf->sorted_edges)
	{
		lwfree(buf->sorted_edges);
		buf->sorted_edges = NULL;
	}
	if (buf->missing_edge_ids)
	{
		lwfree(buf->missing_edge_ids);
		buf->missing_edge_ids = NULL;
	}
	if (buf->boundary_edges)
	{
		lwfree(buf->boundary_edges);
		buf->boundary_edges = NULL;
	}
	if (buf->missing_edges)
	{
		_lwt_release_edges(buf->missing_edges, buf->num_missing_edges);
		buf->missing_edges = NULL;
		buf->num_missing_edges = 0;
	}
	if (buf->edges)
	{
		_lwt_release_edges(buf->edges, buf->numfaceedges);
		buf->edges = NULL;
		buf->numfaceedges = 0;
	}
}

static int
_lwt_compare_edge_id(const void *a, const void *b)
{
	const LWT_ISO_EDGE *ea = a;
	const LWT_ISO_EDGE *eb = b;

	if (ea->edge_id < eb->edge_id)
		return -1;
	if (ea->edge_id > eb->edge_id)
		return 1;
	return 0;
}

static const LWT_ISO_EDGE *
_lwt_find_edge_by_id(const LWT_ISO_EDGE *edges, uint64_t num_edges, LWT_ELEMID edge_id)
{
	uint64_t lower = 0;
	uint64_t upper = num_edges;

	while (lower < upper)
	{
		uint64_t middle = lower + (upper - lower) / 2;

		if (edges[middle].edge_id < edge_id)
			lower = middle + 1;
		else
			upper = middle;
	}

	if (lower < num_edges && edges[lower].edge_id == edge_id)
		return &edges[lower];
	return NULL;
}

/*
 * Follow a ring using next-edge links already present in a sorted edge set.
 * Return NULL when the ring leaves that set or contains invalid links, so the
 * caller can ask the backend for the complete ring (needed for stale labels).
 */
static LWT_ELEMID *
_lwt_get_ring_edges_from_edges(const LWT_ISO_EDGE *edges, uint64_t num_edges, LWT_ELEMID seed, uint64_t *num_ring_edges)
{
	LWT_ELEMID *ring_edges;
	LWT_ELEMID current = seed;
	uint64_t max_steps = num_edges > UINT64_MAX / 2 ? UINT64_MAX : num_edges * 2;
	uint64_t capacity = max_steps < 8 ? max_steps : 8;
	uint64_t i;

	*num_ring_edges = 0;
	if (!num_edges)
		return NULL;

	ring_edges = lwalloc(sizeof(LWT_ELEMID) * capacity);
	for (i = 0; i < max_steps; ++i)
	{
		const LWT_ISO_EDGE *edge = _lwt_find_edge_by_id(edges, num_edges, llabs(current));
		LWT_ELEMID next;

		if (!edge)
		{
			lwfree(ring_edges);
			return NULL;
		}

		if (i == capacity)
		{
			capacity = capacity > max_steps / 2 ? max_steps : capacity * 2;
			ring_edges = lwrealloc(ring_edges, sizeof(LWT_ELEMID) * capacity);
		}
		ring_edges[i] = current;
		next = current < 0 ? edge->next_right : edge->next_left;
		if (!next)
		{
			lwfree(ring_edges);
			return NULL;
		}
		if (next == seed)
		{
			*num_ring_edges = i + 1;
			return ring_edges;
		}
		current = next;
	}

	lwfree(ring_edges);
	return NULL;
}

static uint64_t
_lwt_find_elemid_index(const LWT_ELEMID *ids, uint64_t num_ids, LWT_ELEMID id)
{
	uint64_t lower = 0;
	uint64_t upper = num_ids;

	while (lower < upper)
	{
		uint64_t middle = lower + (upper - lower) / 2;

		if (ids[middle] < id)
			lower = middle + 1;
		else
			upper = middle;
	}

	if (lower < num_ids && ids[lower] == id)
		return lower;
	return UINT64_MAX;
}

static int
_lwt_append_ring_ids(LWT_RING_EDGE_IDS **rings,
		     uint64_t *num_rings,
		     uint64_t *capacity,
		     const LWT_ELEMID *ids,
		     uint64_t num_ids)
{
	LWT_ELEMID *copy;

	if (!num_ids)
		return LW_TRUE;

	if (*num_rings == *capacity)
	{
		*capacity = *capacity ? *capacity * 2 : 8;
		*rings = *rings ? lwrealloc(*rings, sizeof(LWT_RING_EDGE_IDS) * (*capacity))
				: lwalloc(sizeof(LWT_RING_EDGE_IDS) * (*capacity));
	}

	copy = lwalloc(sizeof(LWT_ELEMID) * num_ids);
	memcpy(copy, ids, sizeof(LWT_ELEMID) * num_ids);
	(*rings)[*num_rings].ids = copy;
	(*rings)[*num_rings].num_ids = num_ids;
	++(*num_rings);
	return LW_TRUE;
}

typedef struct {
	LWT_ELEMID edge_id;
	uint64_t node_idx;
} LWT_RING_STACK_ITEM;

/*
 * Decompose a linked maximal ring into minimal simple rings while canceling
 * adjacent opposite edge pairs (+e, -e) produced by attached dangling edges.
 */
static int
_lwt_split_linked_ring(const LWT_RING_EDGE_IDS *ring,
		       const LWT_ISO_EDGE *edges,
		       uint64_t num_edges,
		       LWT_RING_EDGE_IDS **out_rings,
		       uint64_t *num_out_rings,
		       uint64_t *out_capacity)
{
	LWT_ELEMID *start_nodes;
	LWT_ELEMID *nodes_sorted;
	LWT_ELEMID prev_end_node = 0;
	int has_duplicate = LW_FALSE;
	uint64_t num_unique;
	uint64_t *stack_pos;
	LWT_RING_STACK_ITEM *stack;
	LWT_ELEMID *cycle_ids;
	uint64_t stack_len = 0;
	uint64_t start_off = 0;
	uint64_t i;
	int err = LW_FALSE;

	if (!ring->num_ids)
		return LW_FALSE;

	start_nodes = lwalloc(sizeof(LWT_ELEMID) * ring->num_ids);
	for (i = 0; i < ring->num_ids; ++i)
	{
		LWT_ELEMID signed_edge_id = ring->ids[i];
		const LWT_ISO_EDGE *edge = _lwt_find_edge_by_id(edges, num_edges, llabs(signed_edge_id));
		LWT_ELEMID start_node;
		LWT_ELEMID end_node;

		if (!edge)
		{
			lwfree(start_nodes);
			return LW_FALSE;
		}
		start_node = signed_edge_id < 0 ? edge->end_node : edge->start_node;
		end_node = signed_edge_id < 0 ? edge->start_node : edge->end_node;
		if (start_node <= 0 || end_node <= 0 || (i > 0 && start_node != prev_end_node))
		{
			lwfree(start_nodes);
			return LW_FALSE;
		}
		start_nodes[i] = start_node;
		prev_end_node = end_node;
	}
	if (prev_end_node != start_nodes[0])
	{
		lwfree(start_nodes);
		return LW_FALSE;
	}

	if (ring->num_ids == 1)
	{
		int ok = _lwt_append_ring_ids(out_rings, num_out_rings, out_capacity, ring->ids, ring->num_ids);
		lwfree(start_nodes);
		return ok;
	}

	nodes_sorted = lwalloc(sizeof(LWT_ELEMID) * ring->num_ids);
	memcpy(nodes_sorted, start_nodes, sizeof(LWT_ELEMID) * ring->num_ids);
	qsort(nodes_sorted, ring->num_ids, sizeof(LWT_ELEMID), _lwt_compare_elemid);
	for (i = 1; i < ring->num_ids; ++i)
	{
		if (nodes_sorted[i] == nodes_sorted[i - 1])
		{
			has_duplicate = LW_TRUE;
			break;
		}
	}

	if (!has_duplicate)
	{
		int ok = _lwt_append_ring_ids(out_rings, num_out_rings, out_capacity, ring->ids, ring->num_ids);
		lwfree(nodes_sorted);
		lwfree(start_nodes);
		return ok;
	}

	num_unique = ring->num_ids;
	_lwt_sort_unique_elemids(nodes_sorted, &num_unique);
	stack_pos = lwalloc(sizeof(uint64_t) * num_unique);
	for (i = 0; i < num_unique; ++i)
		stack_pos[i] = UINT64_MAX;
	stack = lwalloc(sizeof(LWT_RING_STACK_ITEM) * ring->num_ids);
	cycle_ids = lwalloc(sizeof(LWT_ELEMID) * ring->num_ids);

	for (i = 0; i < ring->num_ids; ++i)
	{
		LWT_ELEMID signed_edge_id = ring->ids[i];
		uint64_t node_idx = _lwt_find_elemid_index(nodes_sorted, num_unique, start_nodes[i]);

		if (node_idx == UINT64_MAX)
		{
			err = LW_TRUE;
			break;
		}

		if (stack_len > 0 && stack[stack_len - 1].edge_id == -signed_edge_id)
		{
			--stack_len;
			stack_pos[stack[stack_len].node_idx] = UINT64_MAX;
			continue;
		}

		if (stack_pos[node_idx] != UINT64_MAX)
		{
			uint64_t pop_start = stack_pos[node_idx];
			uint64_t cycle_len = stack_len - pop_start;
			uint64_t p;

			for (p = 0; p < cycle_len; ++p)
			{
				cycle_ids[p] = stack[pop_start + p].edge_id;
				stack_pos[stack[pop_start + p].node_idx] = UINT64_MAX;
			}
			stack_len = pop_start;
			_lwt_append_ring_ids(out_rings, num_out_rings, out_capacity, cycle_ids, cycle_len);

			if (stack_len > 0 && stack[stack_len - 1].edge_id == -signed_edge_id)
			{
				--stack_len;
				stack_pos[stack[stack_len].node_idx] = UINT64_MAX;
				continue;
			}
		}

		stack_pos[node_idx] = stack_len;
		stack[stack_len].edge_id = signed_edge_id;
		stack[stack_len].node_idx = node_idx;
		++stack_len;
	}

	if (!err)
	{
		while (stack_len - start_off >= 2 && stack[start_off].edge_id == -stack[stack_len - 1].edge_id)
		{
			++start_off;
			--stack_len;
		}

		if (stack_len > start_off)
		{
			uint64_t rem_len = stack_len - start_off;
			uint64_t p;

			for (p = 0; p < rem_len; ++p)
				cycle_ids[p] = stack[start_off + p].edge_id;
			_lwt_append_ring_ids(out_rings, num_out_rings, out_capacity, cycle_ids, rem_len);
		}
	}

	lwfree(cycle_ids);
	lwfree(stack);
	lwfree(stack_pos);
	lwfree(nodes_sorted);
	lwfree(start_nodes);
	return !err;
}

static POINTARRAY *
_lwt_make_ring_pointarray(const LWT_RING_EDGE_IDS *ring, const LWT_ISO_EDGE *edges, uint64_t num_edges, int *isccw)
{
	POINTARRAY *ring_points = NULL;
	uint64_t i;

	if (!ring->num_ids)
		return NULL;

	for (i = 0; i < ring->num_ids; ++i)
	{
		LWT_ELEMID signed_edge_id = ring->ids[i];
		const LWT_ISO_EDGE *edge = _lwt_find_edge_by_id(edges, num_edges, llabs(signed_edge_id));
		POINTARRAY *edge_points;
		POINTARRAY *oriented_points = NULL;

		if (!edge || !edge->geom || !edge->geom->points || !edge->geom->points->npoints)
		{
			if (ring_points)
				ptarray_free(ring_points);
			return NULL;
		}
		edge_points = edge->geom->points;

		if (ring_points)
		{
			const POINT2D *ring_end = getPoint2d_cp(ring_points, ring_points->npoints - 1);
			const POINT2D *edge_start = signed_edge_id < 0
							? getPoint2d_cp(edge_points, edge_points->npoints - 1)
							: getPoint2d_cp(edge_points, 0);

			if (FLAGS_GET_ZM(ring_points->flags) != FLAGS_GET_ZM(edge_points->flags) ||
			    !P2D_SAME_STRICT(ring_end, edge_start))
			{
				ptarray_free(ring_points);
				return NULL;
			}
		}

		if (signed_edge_id < 0)
		{
			oriented_points = ptarray_clone_deep(edge_points);
			ptarray_reverse_in_place(oriented_points);
			edge_points = oriented_points;
		}

		if (!ring_points)
			ring_points = ptarray_clone_deep(edge_points);
		else
			ptarray_append_ptarray(ring_points, edge_points, 0);

		if (oriented_points)
			ptarray_free(oriented_points);
	}

	if (!ptarray_is_closed_2d(ring_points))
	{
		ptarray_free(ring_points);
		return NULL;
	}

	if (isccw)
		*isccw = lwt_IsTopoRingCCW(ring_points);
	return ring_points;
}

/*********************************************************************
 *
 * Backend iface
 *
 ********************************************************************/

LWT_BE_IFACE *
lwt_CreateBackendIface(const LWT_BE_DATA *data)
{
	LWT_BE_IFACE *iface = lwalloc(sizeof(LWT_BE_IFACE));
	iface->data = data;
	iface->cb = NULL;
	return iface;
}

void
lwt_BackendIfaceRegisterCallbacks(LWT_BE_IFACE *iface, const LWT_BE_CALLBACKS *cb)
{
	iface->cb = cb;
}

void
lwt_FreeBackendIface(LWT_BE_IFACE *iface)
{
	lwfree(iface);
}

/*********************************************************************
 *
 * Backend wrappers
 *
 ********************************************************************/

#define CHECKCB(be, method) \
	do \
	{ \
		if (!(be)->cb || !(be)->cb->method) \
			lwerror("Callback " #method " not registered by backend"); \
	} while (0)

#define CB0(be, method) \
	CHECKCB(be, method); \
	return (be)->cb->method((be)->data)

#define CB1(be, method, a1) \
	CHECKCB(be, method); \
	return (be)->cb->method((be)->data, a1)

#define CBT0(to, method) \
	CHECKCB((to)->be_iface, method); \
	return (to)->be_iface->cb->method((to)->be_topo)

#define CBT1(to, method, a1) \
	CHECKCB((to)->be_iface, method); \
	return (to)->be_iface->cb->method((to)->be_topo, a1)

#define CBT2(to, method, a1, a2) \
	CHECKCB((to)->be_iface, method); \
	return (to)->be_iface->cb->method((to)->be_topo, a1, a2)

#define CBT3(to, method, a1, a2, a3) \
	CHECKCB((to)->be_iface, method); \
	return (to)->be_iface->cb->method((to)->be_topo, a1, a2, a3)

#define CBT4(to, method, a1, a2, a3, a4) \
	CHECKCB((to)->be_iface, method); \
	return (to)->be_iface->cb->method((to)->be_topo, a1, a2, a3, a4)

#define CBT5(to, method, a1, a2, a3, a4, a5) \
	CHECKCB((to)->be_iface, method); \
	return (to)->be_iface->cb->method((to)->be_topo, a1, a2, a3, a4, a5)

#define CBT6(to, method, a1, a2, a3, a4, a5, a6) \
	CHECKCB((to)->be_iface, method); \
	return (to)->be_iface->cb->method((to)->be_topo, a1, a2, a3, a4, a5, a6)

const char *
lwt_be_lastErrorMessage(const LWT_BE_IFACE *be)
{
	CB0(be, lastErrorMessage);
}

LWT_BE_TOPOLOGY *
lwt_be_loadTopologyByName(LWT_BE_IFACE *be, const char *name)
{
	CB1(be, loadTopologyByName, name);
}

static int
lwt_be_topoGetSRID(LWT_TOPOLOGY *topo)
{
	CBT0(topo, topoGetSRID);
}

static double
lwt_be_topoGetPrecision(LWT_TOPOLOGY *topo)
{
	CBT0(topo, topoGetPrecision);
}

static int
lwt_be_topoHasZ(LWT_TOPOLOGY *topo)
{
	CBT0(topo, topoHasZ);
}

int
lwt_be_freeTopology(LWT_TOPOLOGY *topo)
{
	CBT0(topo, freeTopology);
}

LWT_ISO_NODE *
lwt_be_getNodeById(LWT_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t *numelems, int fields)
{
	CBT3(topo, getNodeById, ids, numelems, fields);
}

LWT_ISO_NODE *
lwt_be_getNodeWithinDistance2D(LWT_TOPOLOGY *topo,
			       const LWPOINT *pt,
			       double dist,
			       uint64_t *numelems,
			       int fields,
			       int64_t limit)
{
	CBT5(topo, getNodeWithinDistance2D, pt, dist, numelems, fields, limit);
}

static LWT_ISO_NODE *
lwt_be_getNodeWithinBox2D(const LWT_TOPOLOGY *topo, const GBOX *box, uint64_t *numelems, int fields, uint64_t limit)
{
	CBT4(topo, getNodeWithinBox2D, box, numelems, fields, limit);
}

LWT_ISO_EDGE *
lwt_be_getEdgeWithinBox2D(const LWT_TOPOLOGY *topo, const GBOX *box, uint64_t *numelems, int fields, uint64_t limit)
{
	CBT4(topo, getEdgeWithinBox2D, box, numelems, fields, limit);
}

LWT_ISO_FACE *
lwt_be_getFaceWithinBox2D(const LWT_TOPOLOGY *topo, const GBOX *box, uint64_t *numelems, int fields, uint64_t limit)
{
	CBT4(topo, getFaceWithinBox2D, box, numelems, fields, limit);
}

int
lwt_be_insertNodes(LWT_TOPOLOGY *topo, LWT_ISO_NODE *node, uint64_t numelems)
{
	CBT2(topo, insertNodes, node, numelems);
}

int
lwt_be_insertFaces(LWT_TOPOLOGY *topo, LWT_ISO_FACE *face, uint64_t numelems)
{
	CBT2(topo, insertFaces, face, numelems);
}

static int
lwt_be_deleteFacesById(const LWT_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t numelems)
{
	CBT2(topo, deleteFacesById, ids, numelems);
}

static int
lwt_be_deleteNodesById(const LWT_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t numelems)
{
	CBT2(topo, deleteNodesById, ids, numelems);
}

LWT_ELEMID
lwt_be_getNextEdgeId(LWT_TOPOLOGY *topo)
{
	CBT0(topo, getNextEdgeId);
}

LWT_ISO_EDGE *
lwt_be_getEdgeById(LWT_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t *numelems, int fields)
{
	CBT3(topo, getEdgeById, ids, numelems, fields);
}

static LWT_ISO_FACE *
lwt_be_getFaceById(LWT_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t *numelems, int fields)
{
	CBT3(topo, getFaceById, ids, numelems, fields);
}

LWT_ISO_EDGE *
lwt_be_getEdgeByNode(LWT_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t *numelems, int fields)
{
	CBT3(topo, getEdgeByNode, ids, numelems, fields);
}

static LWT_ISO_EDGE *
lwt_be_getEdgeByFace(LWT_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t *numelems, int fields, const GBOX *box)
{
	CBT4(topo, getEdgeByFace, ids, numelems, fields, box);
}

static LWT_ISO_NODE *
lwt_be_getNodeByFace(LWT_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t *numelems, int fields, const GBOX *box)
{
	CBT4(topo, getNodeByFace, ids, numelems, fields, box);
}

LWT_ISO_EDGE *
lwt_be_getEdgeWithinDistance2D(LWT_TOPOLOGY *topo,
			       const LWPOINT *pt,
			       double dist,
			       uint64_t *numelems,
			       int fields,
			       int64_t limit)
{
	CBT5(topo, getEdgeWithinDistance2D, pt, dist, numelems, fields, limit);
}

int
lwt_be_insertEdges(LWT_TOPOLOGY *topo, LWT_ISO_EDGE *edge, uint64_t numelems)
{
	CBT2(topo, insertEdges, edge, numelems);
}

int
lwt_be_updateEdges(LWT_TOPOLOGY *topo,
		   const LWT_ISO_EDGE *sel_edge,
		   int sel_fields,
		   const LWT_ISO_EDGE *upd_edge,
		   int upd_fields,
		   const LWT_ISO_EDGE *exc_edge,
		   int exc_fields)
{
	CBT6(topo, updateEdges, sel_edge, sel_fields, upd_edge, upd_fields, exc_edge, exc_fields);
}

static int
lwt_be_updateNodes(LWT_TOPOLOGY *topo,
		   const LWT_ISO_NODE *sel_node,
		   int sel_fields,
		   const LWT_ISO_NODE *upd_node,
		   int upd_fields,
		   const LWT_ISO_NODE *exc_node,
		   int exc_fields)
{
	CBT6(topo, updateNodes, sel_node, sel_fields, upd_node, upd_fields, exc_node, exc_fields);
}

static uint64_t
lwt_be_updateFacesById(LWT_TOPOLOGY *topo, const LWT_ISO_FACE *faces, uint64_t numfaces)
{
	CBT2(topo, updateFacesById, faces, numfaces);
}

int
lwt_be_updateEdgesById(LWT_TOPOLOGY *topo, const LWT_ISO_EDGE *edges, int numedges, int upd_fields)
{
	CBT3(topo, updateEdgesById, edges, numedges, upd_fields);
}

static int
lwt_be_updateNodesById(LWT_TOPOLOGY *topo, const LWT_ISO_NODE *nodes, int numnodes, int upd_fields)
{
	CBT3(topo, updateNodesById, nodes, numnodes, upd_fields);
}

int
lwt_be_deleteEdges(LWT_TOPOLOGY *topo, const LWT_ISO_EDGE *sel_edge, int sel_fields)
{
	CBT2(topo, deleteEdges, sel_edge, sel_fields);
}

int
lwt_be_updateTopoGeomEdgeSplit(LWT_TOPOLOGY *topo, LWT_ELEMID split_edge, LWT_ELEMID new_edge1, LWT_ELEMID new_edge2)
{
	CBT3(topo, updateTopoGeomEdgeSplit, split_edge, new_edge1, new_edge2);
}

static int
lwt_be_updateTopoGeomFaceSplit(LWT_TOPOLOGY *topo, LWT_ELEMID split_face, LWT_ELEMID new_face1, LWT_ELEMID new_face2)
{
	CBT3(topo, updateTopoGeomFaceSplit, split_face, new_face1, new_face2);
}

static int
lwt_be_checkTopoGeomRemEdge(LWT_TOPOLOGY *topo, LWT_ELEMID edge_id, LWT_ELEMID face_left, LWT_ELEMID face_right)
{
	CBT3(topo, checkTopoGeomRemEdge, edge_id, face_left, face_right);
}

static int
lwt_be_checkTopoGeomRemIsoEdge(LWT_TOPOLOGY *topo, LWT_ELEMID edge_id)
{
	CBT1(topo, checkTopoGeomRemIsoEdge, edge_id);
}

static int
lwt_be_checkTopoGeomRemNode(LWT_TOPOLOGY *topo, LWT_ELEMID node_id, LWT_ELEMID eid1, LWT_ELEMID eid2)
{
	CBT3(topo, checkTopoGeomRemNode, node_id, eid1, eid2);
}

static int
lwt_be_checkTopoGeomRemIsoNode(LWT_TOPOLOGY *topo, LWT_ELEMID node_id)
{
	CBT1(topo, checkTopoGeomRemIsoNode, node_id);
}

static int
lwt_be_updateTopoGeomFaceHeal(LWT_TOPOLOGY *topo, LWT_ELEMID face1, LWT_ELEMID face2, LWT_ELEMID newface)
{
	CBT3(topo, updateTopoGeomFaceHeal, face1, face2, newface);
}

static int
lwt_be_updateTopoGeomEdgeHeal(LWT_TOPOLOGY *topo, LWT_ELEMID edge1, LWT_ELEMID edge2, LWT_ELEMID newedge)
{
	CBT3(topo, updateTopoGeomEdgeHeal, edge1, edge2, newedge);
}

static LWT_ELEMID *
lwt_be_getRingEdges(LWT_TOPOLOGY *topo, LWT_ELEMID edge, uint64_t *numedges, uint64_t limit)
{
	CBT3(topo, getRingEdges, edge, numedges, limit);
}

static int
lwt_be_hasGetShorterRingEdges(const LWT_TOPOLOGY *topo)
{
	return topo->be_iface && topo->be_iface->cb && topo->be_iface->cb->getShorterRingEdges != NULL;
}

static LWT_ELEMID *
lwt_be_getShorterRingEdges(LWT_TOPOLOGY *topo,
			   LWT_ELEMID edge,
			   uint64_t *numedges,
			   LWT_ELEMID *out_sedge,
			   LWT_ELEMID **out_other_edges)
{
	CBT4(topo, getShorterRingEdges, edge, numedges, out_sedge, out_other_edges);
}

LWT_ELEMID
lwt_be_ExistsCoincidentNode(LWT_TOPOLOGY *topo, const LWPOINT *pt)
{
	uint64_t exists = 0;
	lwt_be_getNodeWithinDistance2D(topo, pt, 0, &exists, 0, -1);
	if (exists == UINT64_MAX)
	{
		PGTOPO_BE_ERROR();
		return 0;
	}
	return exists;
}

LWT_ELEMID
lwt_be_ExistsEdgeIntersectingPoint(LWT_TOPOLOGY *topo, const LWPOINT *pt)
{
	uint64_t exists = 0;
	lwt_be_getEdgeWithinDistance2D(topo, pt, 0, &exists, 0, -1);
	if (exists == UINT64_MAX)
	{
		PGTOPO_BE_ERROR();
		return 0;
	}
	return exists;
}

static LWT_ISO_EDGE *
lwt_be_getClosestEdge(const LWT_TOPOLOGY *topo, const LWPOINT *pt, uint64_t *numelems, int fields)
{
	CBT3(topo, getClosestEdge, pt, numelems, fields);
}

static GBOX *
lwt_be_computeFaceMBR(const LWT_TOPOLOGY *topo, LWT_ELEMID face)
{
	CBT1(topo, computeFaceMBR, face);
}

/************************************************************************
 *
 * Utility functions
 *
 ************************************************************************/

void
_lwt_release_faces(LWT_ISO_FACE *faces, int num_faces)
{
	int i;
	for (i = 0; i < num_faces; ++i)
	{
		if (faces[i].mbr)
			lwfree(faces[i].mbr);
	}
	lwfree(faces);
}

void
_lwt_release_edges(LWT_ISO_EDGE *edges, int num_edges)
{
	int i;
	for (i = 0; i < num_edges; ++i)
	{
		if (edges[i].geom)
			lwline_free(edges[i].geom);
	}
	lwfree(edges);
}

static void
_lwt_release_nodes(LWT_ISO_NODE *nodes, int num_nodes)
{
	int i;
	for (i = 0; i < num_nodes; ++i)
	{
		if (nodes[i].geom)
			lwpoint_free(nodes[i].geom);
	}
	lwfree(nodes);
}

/************************************************************************
 *
 * API implementation
 *
 ************************************************************************/

LWT_TOPOLOGY *
lwt_LoadTopology(LWT_BE_IFACE *iface, const char *name)
{
	LWT_BE_TOPOLOGY *be_topo;
	LWT_TOPOLOGY *topo;

	be_topo = lwt_be_loadTopologyByName(iface, name);
	if (!be_topo)
	{
		// lwerror("Could not load topology from backend: %s",
		lwerror("%s", lwt_be_lastErrorMessage(iface));
		return NULL;
	}
	topo = lwalloc(sizeof(LWT_TOPOLOGY));
	topo->be_iface = iface;
	topo->be_topo = be_topo;
	topo->srid = lwt_be_topoGetSRID(topo);
	topo->hasZ = lwt_be_topoHasZ(topo);
	topo->precision = lwt_be_topoGetPrecision(topo);

	return topo;
}

int32_t
lwt_GetTopologySRID(const LWT_TOPOLOGY *topo)
{ return topo->srid; }

void
lwt_FreeTopology(LWT_TOPOLOGY *topo)
{
	if (!lwt_be_freeTopology(topo))
	{
		lwnotice("Could not release backend topology memory: %s", lwt_be_lastErrorMessage(topo->be_iface));
	}
	lwfree(topo);
}

/**
 * @param checkFace if non zero will check the given face
 *        for really containing the point or determine the
 *        face when given face is -1. Use 0 to simply use
 *        the given face value, no matter what (effectively
 *        allowing adding a non-isolated point when used
 *        with face=-1).
 */
static LWT_ELEMID
_lwt_AddIsoNode(LWT_TOPOLOGY *topo, LWT_ELEMID face, LWPOINT *pt, int skipISOChecks, int checkFace)
{
	LWT_ELEMID foundInFace = -1;
	char locinfo[128] = "";
	const char *locsuffix = _lwt_describe_point(pt, locinfo, sizeof(locinfo)) ? locinfo : "";

	if (lwpoint_is_empty(pt))
	{
		lwerror("Cannot add empty point as isolated node");
		return -1;
	}

	if (!skipISOChecks)
	{
		if (lwt_be_ExistsCoincidentNode(topo, pt)) /*x*/
		{
			lwerror("SQL/MM Spatial exception - coincident node%s", locsuffix);
			return -1;
		}
		if (lwt_be_ExistsEdgeIntersectingPoint(topo, pt)) /*x*/
		{
			lwerror("SQL/MM Spatial exception - edge crosses node.%s", locsuffix);
			return -1;
		}
	}

	if (checkFace && (face == -1 || !skipISOChecks))
	{
		foundInFace = lwt_GetFaceContainingPoint(topo, pt); /*x*/
		if (foundInFace == -1)
		{
			PGTOPO_BE_ERROR();
			return -1;
		}
	}

	if (face == -1)
	{
		face = foundInFace;
	}
	else if (!skipISOChecks && foundInFace != face)
	{
#if 0
    lwerror("SQL/MM Spatial exception - within face %d (not %d)",
            foundInFace, face);
#else
		lwerror("SQL/MM Spatial exception - not within face");
#endif
		return -1;
	}

	LWT_ISO_NODE node;
	node.node_id = -1;
	node.containing_face = face;
	node.geom = pt;
	if (!lwt_be_insertNodes(topo, &node, 1))
	{
		PGTOPO_BE_ERROR();
		return -1;
	}

	return node.node_id;
}

LWT_ELEMID
lwt_AddIsoNode(LWT_TOPOLOGY *topo, LWT_ELEMID face, LWPOINT *pt, int skipISOChecks)
{
	return _lwt_AddIsoNode(topo, face, pt, skipISOChecks, 1);
}

/**
 * Exact sign of the 2D cross product (b1-b0) x (a1-a0).
 *
 * The computation is carried out with exact rational arithmetic using
 * the GNU Multiple Precision Library, so the sign cannot be fooled by
 * floating point cancellation or overflow.
 *
 * Only finite coordinates are representable in the rationals; non-finite
 * inputs raise lwerror before any GMP allocation so no SIGFPE or heap leak
 * can occur.
 *
 * @return -1, 0 or 1, the sign of the exact cross product
 */
static int
lwt_vector_cross_exact(const POINT2D *a0, const POINT2D *a1, const POINT2D *b0, const POINT2D *b1)
{
	mpq_t xa0, ya0, xa1, ya1, xb0, yb0, xb1, yb1;
	mpq_t ax, ay, bx, by, t1, t2;
	int side;

	if (!isfinite(a0->x) || !isfinite(a0->y) || !isfinite(a1->x) || !isfinite(a1->y) || !isfinite(b0->x) ||
	    !isfinite(b0->y) || !isfinite(b1->x) || !isfinite(b1->y))
	{
		lwerror("Non-finite coordinate in lwt_vector_cross_exact");
		return 0;
	}

	mpq_init(xa0);
	mpq_init(ya0);
	mpq_init(xa1);
	mpq_init(ya1);
	mpq_init(xb0);
	mpq_init(yb0);
	mpq_init(xb1);
	mpq_init(yb1);
	mpq_init(ax);
	mpq_init(ay);
	mpq_init(bx);
	mpq_init(by);
	mpq_init(t1);
	mpq_init(t2);

	/* Exact conversion of the double coordinates to rationals */
	mpq_set_d(xa0, a0->x);
	mpq_set_d(ya0, a0->y);
	mpq_set_d(xa1, a1->x);
	mpq_set_d(ya1, a1->y);
	mpq_set_d(xb0, b0->x);
	mpq_set_d(yb0, b0->y);
	mpq_set_d(xb1, b1->x);
	mpq_set_d(yb1, b1->y);

	/* a = a1 - a0, b = b1 - b0 */
	mpq_sub(ax, xa1, xa0);
	mpq_sub(ay, ya1, ya0);
	mpq_sub(bx, xb1, xb0);
	mpq_sub(by, yb1, yb0);

	/* t1 = bx * ay - ax * by */
	mpq_mul(t1, bx, ay);
	mpq_mul(t2, ax, by);
	mpq_sub(t1, t1, t2);

	side = mpq_sgn(t1);

	mpq_clear(xa0);
	mpq_clear(ya0);
	mpq_clear(xa1);
	mpq_clear(ya1);
	mpq_clear(xb0);
	mpq_clear(yb0);
	mpq_clear(xb1);
	mpq_clear(yb1);
	mpq_clear(ax);
	mpq_clear(ay);
	mpq_clear(bx);
	mpq_clear(by);
	mpq_clear(t1);
	mpq_clear(t2);

	return side;
}

/*
 * Static error bound for the floating point filter of the orientation
 * predicate, from Jonathan Shewchuk's adaptive robust predicates
 * (constant ccwerrboundA there). It is (3 + 16 * epsilon) * epsilon with
 * epsilon the unit roundoff of a double. Shewchuk uses half of
 * DBL_EPSILON as epsilon, so using DBL_EPSILON here only makes the bound
 * more conservative, which means the exact fallback is used a bit more
 * often but never incorrectly skipped.
 */
#define LWT_ORIENT2D_ERRBOUND ((3.0 + 16.0 * DBL_EPSILON) * DBL_EPSILON)

/**
 * Sign of the 2D cross product (b1-b0) x (a1-a0).
 *
 * Evaluated in double precision with Shewchuk's rigorous rounding-error
 * filter, falling back to exact rational arithmetic on cancellation,
 * underflow, overflow, or non-finite inputs.
 *
 * @return -1, 0 or 1, the sign of the exact cross product
 */
static int
lwt_vector_cross_robust(const POINT2D *a0, const POINT2D *a1, const POINT2D *b0, const POINT2D *b1)
{
	double ax, ay, bx, by;
	double detleft, detright, det, detsum, errbound;

	ax = a1->x - a0->x;
	ay = a1->y - a0->y;
	bx = b1->x - b0->x;
	by = b1->y - b0->y;

	detleft = bx * ay;
	detright = ax * by;
	det = detleft - detright;

	if (!isfinite(det))
		return lwt_vector_cross_exact(a0, a1, b0, b1);

	if (detleft > 0.0)
	{
		if (detright < 0.0)
			return SIGNUM(det); /* no cancellation, sign is safe */
		if (detright == 0.0)
		{
			if (ax != 0.0 && by != 0.0)
				return lwt_vector_cross_exact(a0, a1, b0, b1); /* product underflow */
			return 1;
		}
		if (detleft < DBL_MIN || detright < DBL_MIN)
			return lwt_vector_cross_exact(a0, a1, b0, b1); /* subnormal product underflow */
		detsum = detleft + detright;
	}
	else if (detleft < 0.0)
	{
		if (detright > 0.0)
			return SIGNUM(det); /* no cancellation, sign is safe */
		if (detright == 0.0)
		{
			if (ax != 0.0 && by != 0.0)
				return lwt_vector_cross_exact(a0, a1, b0, b1); /* product underflow */
			return -1;
		}
		if (detleft > -DBL_MIN || detright > -DBL_MIN)
			return lwt_vector_cross_exact(a0, a1, b0, b1); /* subnormal product underflow */
		detsum = -detleft - detright;
	}
	else
	{
		if (bx != 0.0 && ay != 0.0)
			return lwt_vector_cross_exact(a0, a1, b0, b1); /* product underflow */
		if (detright > 0.0)
			return -1;
		if (detright < 0.0)
			return 1;
		return lwt_vector_cross_exact(a0, a1, b0, b1);
	}

	errbound = LWT_ORIENT2D_ERRBOUND * detsum;
	if (errbound >= DBL_MIN && (det > errbound || -det > errbound))
		return SIGNUM(det);

	return lwt_vector_cross_exact(a0, a1, b0, b1);
}

/**
 * Sign of the 2D cross product (q-p1) x (p2-p1), that is the orientation
 * of q with respect to the directed segment (p1,p2).
 *
 * @return -1, 0 or 1, the sign of the exact cross product
 */
static int
lwt_segment_side_robust(const POINT2D *p1, const POINT2D *p2, const POINT2D *q)
{
	/*
	 * A point equal to a segment endpoint is trivially on its line, and
	 * this is a very common case for topologically connected edges, so it
	 * is worth short-circuiting before any arithmetic (for finite points).
	 */
	if (isfinite(p1->x) && isfinite(p1->y) && isfinite(p2->x) && isfinite(p2->y) &&
	    ((q->x == p1->x && q->y == p1->y) || (q->x == p2->x && q->y == p2->y)))
		return 0;

	return lwt_vector_cross_robust(p1, p2, p1, q);
}

/*
 * Compare the directions of the rays a0->a1 and b0->b1
 * by azimuth (clockwise from north), exactly.
 *
 * Rounded azimuths of nearly parallel rays can be equal, or ordered
 * against their geometry, which made the edge links around a node
 * disagree with faces derived from the edge geometries.
 *
 * @return -1 if a0->a1 comes first clockwise from north, 1 if b0->b1 does,
 *         0 if both rays have the same direction
 */
int
lwt_edgeEnd_compareDirections(const POINT2D *a0, const POINT2D *a1, const POINT2D *b0, const POINT2D *b1)
{
	/* rays with azimuth in [0, PI) come first */
	int ha = (a1->x > a0->x || (a1->x == a0->x && a1->y > a0->y)) ? 0 : 1;
	int hb = (b1->x > b0->x || (b1->x == b0->x && b1->y > b0->y)) ? 0 : 1;
	if (ha != hb)
		return ha < hb ? -1 : 1;
	/* b on the right of a is clockwise from a */
	return -lwt_vector_cross_robust(a0, a1, b0, b1);
}

int
lwt_edgeEnd_compareDirection(const POINT2D *node, const POINT2D *a, const POINT2D *b)
{ return lwt_edgeEnd_compareDirections(node, a, node, b); }

/**
 * Is P in the extent (bounding box) of the (A1,A2) segment?
 *
 * All the comparisons are exact.
 */
static int
lwt_pt_in_extent(const POINT2D *A1, const POINT2D *A2, const POINT2D *P)
{
	return (P->x >= FP_MIN(A1->x, A2->x) && P->x <= FP_MAX(A1->x, A2->x) && P->y >= FP_MIN(A1->y, A2->y) &&
		P->y <= FP_MAX(A1->y, A2->y));
}

/**
 * Is P on the (A1,A2) segment, evaluated with exact arithmetic?
 *
 * A point is on the segment when its exact orientation with respect
 * to it is zero and it is within its extent.
 */
static int
lwt_pt_on_segment_exact(const POINT2D *A1, const POINT2D *A2, const POINT2D *P)
{
	if (lwt_segment_side_robust(A1, A2, P) != 0)
		return LW_FALSE;

	/* The point is on the segment line, check it's within its extent */
	return lwt_pt_in_extent(A1, A2, P);
}

static inline GBOX
_lwt_segment_box(const POINT2D *a, const POINT2D *b)
{
	return (GBOX){.xmin = FP_MIN(a->x, b->x),
		      .xmax = FP_MAX(a->x, b->x),
		      .ymin = FP_MIN(a->y, b->y),
		      .ymax = FP_MAX(a->y, b->y)};
}

static bool
_lwt_box_meets_segment(const GBOX *box, const POINT2D *a, const POINT2D *b)
{
	return FP_MAX(a->x, b->x) >= box->xmin && FP_MIN(a->x, b->x) <= box->xmax && FP_MAX(a->y, b->y) >= box->ymin &&
	       FP_MIN(a->y, b->y) <= box->ymax;
}

/**
 * How do segments (P1,P2) and (Q1,Q2) with overlapping boxes intersect?
 *
 * The orientation tests are exact (see lwt_segment_side_robust), so the
 * result is not affected by floating point cancellation. The extent and
 * segment bounding box comparisons are plain double comparisons, which
 * are exact, and collinear segments are ordered by comparing one
 * coordinate, which is exact too. Only finite coordinates are supported.
 *
 * The intersection point, when the segments intersect on a single
 * point, is never computed: any such point is a vertex of one of
 * the two segments, so it is copied verbatim from the segment
 * coordinates into ipoint. Copying an existing double does not
 * round anything, the point compares exactly against the vertex it
 * came from.
 *
 * @param P1 first point of the first segment
 * @param P2 second point of the first segment
 * @param Q1 first point of the second segment
 * @param Q2 second point of the second segment
 * @param ipoint storage for the intersection point, set when the returned
 *               value is #LWSEG_INTERSECT_POINT
 * @param overlap optional storage for the two endpoints of a positive overlap
 *
 * @return one of the #LWSEGMENT_INTERSECTION values
 */
static int
lwt_segment_intersection_in_box(const POINT2D *P1,
				const POINT2D *P2,
				const POINT2D *Q1,
				const POINT2D *Q2,
				POINT2D *ipoint,
				POINT2D overlap[2])
{
	int s11, s12, s21, s22;
	int zeroP, zeroQ;
	int vertical;
	double a1, a2, b1, b2;
	double alo, ahi, blo, bhi, lo, hi;

	zeroP = P2D_SAME_STRICT(P1, P2);
	zeroQ = P2D_SAME_STRICT(Q1, Q2);

	/* Zero length segments, if they intersect, do it on their single point */
	if (zeroP || zeroQ)
	{
		if (zeroP && zeroQ)
		{
			if (!P2D_SAME_STRICT(P1, Q1))
				return LWSEG_INTERSECT_NONE;
		}
		else if (zeroP)
		{
			if (!lwt_pt_on_segment_exact(Q1, Q2, P1))
				return LWSEG_INTERSECT_NONE;
		}
		else
		{
			if (!lwt_pt_on_segment_exact(P1, P2, Q1))
				return LWSEG_INTERSECT_NONE;
		}

		*ipoint = zeroP ? *P1 : *Q1;
		return LWSEG_INTERSECT_POINT;
	}

	/* Are both endpoints of the second segment on the same side of the first? */
	s11 = lwt_segment_side_robust(P1, P2, Q1);
	s12 = lwt_segment_side_robust(P1, P2, Q2);
	if ((s11 > 0 && s12 > 0) || (s11 < 0 && s12 < 0))
		return LWSEG_INTERSECT_NONE;

	/* Are both endpoints of the first segment on the same side of the second? */
	s21 = lwt_segment_side_robust(Q1, Q2, P1);
	s22 = lwt_segment_side_robust(Q1, Q2, P2);
	if ((s21 > 0 && s22 > 0) || (s21 < 0 && s22 < 0))
		return LWSEG_INTERSECT_NONE;

	/*
	 * Both endpoints of the second segment are on the line of the first,
	 * the segments are collinear and the intersection is their overlap.
	 *
	 * The orientation tests above are exact, so collinearity here is exact.
	 * The four points can then be ordered along the line by comparing one
	 * coordinate: on a non-vertical line distinct points have distinct
	 * abscissas, on a vertical one distinct ordinates. Comparing the actual
	 * coordinates is exact, and avoids the rational projections and the
	 * associated multi-precision arithmetic.
	 */
	if (s11 == 0 && s12 == 0)
	{
		vertical = (P1->x == P2->x);
		a1 = vertical ? P1->y : P1->x;
		a2 = vertical ? P2->y : P2->x;
		b1 = vertical ? Q1->y : Q1->x;
		b2 = vertical ? Q2->y : Q2->x;

		alo = FP_MIN(a1, a2);
		ahi = FP_MAX(a1, a2);
		blo = FP_MIN(b1, b2);
		bhi = FP_MAX(b1, b2);

		lo = FP_MAX(alo, blo);
		hi = FP_MIN(ahi, bhi);

		/* No overlap at all */
		if (lo > hi)
			return LWSEG_INTERSECT_NONE;

		/* The segments are collinear and share a positive length */
		if (lo < hi)
		{
			/* Copy the endpoints. Even the midpoint can round onto a shared node. */
			if (overlap)
			{
				overlap[0] = alo >= blo ? (a1 == alo ? *P1 : *P2) : (b1 == blo ? *Q1 : *Q2);
				overlap[1] = ahi <= bhi ? (a1 == ahi ? *P1 : *P2) : (b1 == bhi ? *Q1 : *Q2);
			}
			return LWSEG_INTERSECT_OVERLAP;
		}

		/*
		** The segments touch on a single point. With non-zero-length
		** exactly collinear segments this point is one of the four segment
		** endpoints, copied verbatim, never computed: no rounding of the
		** intersection point is involved.
		*/
		if (a1 == lo)
			*ipoint = *P1;
		else if (a2 == lo)
			*ipoint = *P2;
		else if (b1 == lo)
			*ipoint = *Q1;
		else
			*ipoint = *Q2;

		return LWSEG_INTERSECT_POINT;
	}

	/*
	 * The segments are not collinear, they intersect on a single point.
	 * When that point is not a vertex of either segment it is interior
	 * to both of them. The on-segment tests are exact.
	 */
	if (s11 == 0 && lwt_pt_in_extent(P1, P2, Q1))
	{
		*ipoint = *Q1;
		return LWSEG_INTERSECT_POINT;
	}

	if (s12 == 0 && lwt_pt_in_extent(P1, P2, Q2))
	{
		*ipoint = *Q2;
		return LWSEG_INTERSECT_POINT;
	}

	if (s21 == 0 && lwt_pt_in_extent(Q1, Q2, P1))
	{
		*ipoint = *P1;
		return LWSEG_INTERSECT_POINT;
	}

	if (s22 == 0 && lwt_pt_in_extent(Q1, Q2, P2))
	{
		*ipoint = *P2;
		return LWSEG_INTERSECT_POINT;
	}

	return LWSEG_INTERSECT_CROSS;
}

static int
lwt_segment_intersection_exact(const POINT2D *p0,
			       const POINT2D *p1,
			       const POINT2D *q0,
			       const POINT2D *q1,
			       POINT2D *ipoint)
{
	GBOX box = _lwt_segment_box(p0, p1);
	if (!_lwt_box_meets_segment(&box, q0, q1))
		return LWSEG_INTERSECT_NONE;
	return lwt_segment_intersection_in_box(p0, p1, q0, q1, ipoint, NULL);
}

typedef struct {
	enum LWSEGMENT_INTERSECTION kind;
	uint32_t edge_segment;
	uint32_t input_segment;
	POINT2D overlap[2];
	POINT2D point;
} lwt_intersection_witness;

static bool
_lwt_IsLineEndpoint(const POINT2D *point, const POINTARRAY *pa)
{
	const POINT2D *start = getPoint2d_cp(pa, 0);
	const POINT2D *end = getPoint2d_cp(pa, pa->npoints - 1);
	return P2D_SAME_STRICT(point, start) || P2D_SAME_STRICT(point, end);
}

static inline bool
_lwt_finite_xy(const POINTARRAY *pa, GBOX *box)
{
	const POINT2D *start = getPoint2d_cp(pa, 0);
	double xmin = start->x, xmax = start->x, ymin = start->y, ymax = start->y;
	for (uint32_t i = 0; i < pa->npoints; ++i)
	{
		const POINT2D *p = getPoint2d_cp(pa, i);
		if (!isfinite(p->x) || !isfinite(p->y))
			return false;
		if (box)
		{
			xmin = FP_MIN(xmin, p->x);
			xmax = FP_MAX(xmax, p->x);
			ymin = FP_MIN(ymin, p->y);
			ymax = FP_MAX(ymax, p->y);
		}
	}
	if (box)
		*box = (GBOX){.xmin = xmin, .xmax = xmax, .ymin = ymin, .ymax = ymax};
	return true;
}

static void _lwt_describe_intersection(const lwt_intersection_witness *witness,
				       const POINTARRAY *edge,
				       const POINTARRAY *input,
				       char *buf,
				       size_t bufsize);

/* A run of identical vertices is one junction. Keep the physical
 * index of the outgoing segment so it can be found in the geometry. */
static uint32_t
_lwt_incident_segments(const POINTARRAY *pa, uint32_t segment, const POINT2D *point, uint32_t indices[2])
{
	indices[0] = segment;
	if (!P2D_SAME_STRICT(point, getPoint2d_cp(pa, segment + 1)))
		return 1;

	for (uint32_t i = segment + 2; i < pa->npoints; ++i)
	{
		if (P2D_SAME_STRICT(point, getPoint2d_cp(pa, i)))
			continue;
		indices[1] = i - 1;
		return 2;
	}
	return 1;
}

/* A touch at a vertex may start an overlap on the outgoing segment
 * of either line. Only those incident pairs can extend this contact. */
static void
_lwt_check_adjacent_overlap(lwt_intersection_witness *w, const POINTARRAY *edge, const POINTARRAY *input)
{
	uint32_t edges[2], inputs[2];
	uint32_t ne = _lwt_incident_segments(edge, w->edge_segment, &w->point, edges);
	uint32_t ni = _lwt_incident_segments(input, w->input_segment, &w->point, inputs);
	for (uint32_t i = 0; i < ne; ++i)
	{
		for (uint32_t j = 0; j < ni; ++j)
		{
			if (i == 0 && j == 0)
				continue;
			uint32_t a = edges[i], b = inputs[j];
			POINT2D pt;
			if (lwt_segment_intersection_in_box(getPoint2d_cp(edge, a),
							    getPoint2d_cp(edge, a + 1),
							    getPoint2d_cp(input, b),
							    getPoint2d_cp(input, b + 1),
							    &pt,
							    w->overlap) == LWSEG_INTERSECT_OVERLAP)
			{
				w->kind = LWSEG_INTERSECT_OVERLAP;
				w->edge_segment = a;
				w->input_segment = b;
				return;
			}
		}
	}
}

/* Skip leading duplicates but keep a point for a wholly collapsed line. */
static uint32_t
_lwt_first_segment(const POINTARRAY *pa)
{
	const POINT2D *start = getPoint2d_cp(pa, 0);
	for (uint32_t i = 1; i < pa->npoints - 1; ++i)
		if (!P2D_SAME_STRICT(start, getPoint2d_cp(pa, i)))
			return i - 1;
	return pa->npoints - 2;
}

/**
 * Do two lines intersect anywhere but on a point shared by both of their
 * boundaries, evaluated with exact arithmetic?
 *
 * Only 2D coordinates are considered.
 *
 * The orientation tests are exact (see lwt_segment_side_robust and
 * lwt_segment_intersection_exact above), so that floating point
 * cancellation between far-away coordinates cannot make a disjoint pair
 * of lines look like an intersecting one. Well conditioned inputs are
 * handled by a floating point filter, so the exact rational arithmetic
 * is only entered for the rare ambiguous cases.
 *
 * Coordinates that are not finite (NaN or Inf) can make the robust
 * orientation predicate fail; lines with such coordinates are reported
 * as having a non-boundary intersection, which makes the caller reject
 * them as crossing.
 *
 * @param line1 stored edge
 * @param line2 input line
 * @param witness optional output for finite lines, recording the kind and
 *        segment indices of the rejecting contact, including an overlap
 *        incident to a touching vertex
 *
 * @return true for a non-boundary intersection or non-finite coordinates,
 *         false otherwise
 */
static bool
_lwt_non_boundary_intersection(const LWLINE *line1, const LWLINE *line2, lwt_intersection_witness *witness)
{
	const POINTARRAY *pa1, *pa2;
	POINT2D ipoint;

	if (!line1 || !line2)
		return false;

	pa1 = line1->points;
	pa2 = line2->points;

	/* Lines without segments can't intersect anything */
	if (!pa1 || !pa2 || pa1->npoints < 2 || pa2->npoints < 2)
		return false;

	GBOX extent;
	/* Keep the stored segment outermost for early exit. For many
	 * disjoint pairs the second line's extent saves a whole inner loop. */
	bool use_extent = pa1->npoints > 2;
	GBOX *input_extent = use_extent ? &extent : NULL;
	/* Nonfinite coordinates reject the edit without a printable point. */
	if (!_lwt_finite_xy(pa1, NULL) || !_lwt_finite_xy(pa2, input_extent))
		return true;

	uint32_t first1 = _lwt_first_segment(pa1), first2 = _lwt_first_segment(pa2);
	for (uint32_t i1 = first1; i1 < pa1->npoints - 1; ++i1)
	{
		const POINT2D *p1 = getPoint2d_cp(pa1, i1);
		const POINT2D *p2 = getPoint2d_cp(pa1, i1 + 1);
		if ((i1 != first1 && P2D_SAME_STRICT(p1, p2)) ||
		    (use_extent && !_lwt_box_meets_segment(&extent, p1, p2)))
			continue;
		GBOX box = _lwt_segment_box(p1, p2);

		for (uint32_t i2 = first2; i2 < pa2->npoints - 1; ++i2)
		{
			const POINT2D *q1 = getPoint2d_cp(pa2, i2);
			const POINT2D *q2 = getPoint2d_cp(pa2, i2 + 1);
			int inter;

			if (!_lwt_box_meets_segment(&box, q1, q2) || (i2 != first2 && P2D_SAME_STRICT(q1, q2)))
				continue;
			inter =
			    lwt_segment_intersection_in_box(p1, p2, q1, q2, &ipoint, witness ? witness->overlap : NULL);

			if (inter == LWSEG_INTERSECT_NONE ||
			    (inter == LWSEG_INTERSECT_POINT && _lwt_IsLineEndpoint(&ipoint, pa1) &&
			     _lwt_IsLineEndpoint(&ipoint, pa2)))
				continue;
			if (witness)
			{
				witness->kind = inter;
				witness->edge_segment = i1;
				witness->input_segment = i2;
				if (inter == LWSEG_INTERSECT_POINT)
				{
					witness->point = ipoint;
					_lwt_check_adjacent_overlap(witness, pa1, pa2);
				}
			}
			return true;
		}
	}

	return false;
}

/**
 * Return 1 if the lines intersect in 2D outside their shared endpoints
 * or contain non-finite coordinates, and 0 otherwise.
 */
int
lwt_LineHaveNonBoundary2DIntersection(const LWLINE *line1, const LWLINE *line2)
{ return _lwt_non_boundary_intersection(line1, line2, NULL); }

static bool
_lwt_lines_geos_equal(const LWLINE *a, const LWLINE *b)
{
	GEOSGeometry *ga, *gb;
	int eq;

	lwgeom_geos_init(lwnotice);
	ga = LWGEOM2GEOS(lwline_as_lwgeom(a), 0);
	if (!ga)
		return false;
	gb = LWGEOM2GEOS(lwline_as_lwgeom(b), 0);
	if (!gb)
	{
		GEOSGeom_destroy_r(lwgeom_geos_context(), ga);
		return false;
	}
	eq = GEOSEquals_r(lwgeom_geos_context(), ga, gb);
	GEOSGeom_destroy_r(lwgeom_geos_context(), ga);
	GEOSGeom_destroy_r(lwgeom_geos_context(), gb);
	return eq == 1;
}

/*
 * Return true if a crossing between snapped_geom and other_edge can be deferred
 * because snapping other_edge to snap_pt within snap_tol resolves every
 * non-boundary intersection (either disjoint interiors or coalescing halves).
 */
/*
 * Snap an edge geometry to prj within tol and split it at prj.
 * Returns 1 with a 2-component collection in *out_split, 0 if prj snapped to
 * an existing endpoint (no split), or -1 on error.
 */
static int
_lwt_SnapAndSplitEdge(const LWLINE *geom, LWGEOM *prj, double tol, bool raise_error, LWGEOM **out_split)
{
	const POINT2D *pt = getPoint2d_cp(lwgeom_as_lwpoint(prj)->point, 0);
	LWGEOM *snapE = lwgeom_snap(lwline_as_lwgeom(geom), prj, tol);
	LWGEOM *splitE = NULL;
	int status = 0;

	*out_split = NULL;
	if (snapE && lwgeom_get_type(snapE) == LINETYPE)
	{
		const POINTARRAY *points = lwgeom_as_lwline(snapE)->points;
		if (points->npoints >= 2 && !p2d_same(pt, getPoint2d_cp(points, 0)) &&
		    !p2d_same(pt, getPoint2d_cp(points, points->npoints - 1)))
		{
			splitE = lwgeom_split(snapE, prj);
			status = 1;
		}
	}
	if (snapE)
		lwgeom_free(snapE);
	if (status == 0)
		return 0;

	LWDEBUGG(1, splitE, "Split edge");
	LWCOLLECTION *splitC = lwgeom_as_lwcollection(splitE);
	if (!splitC || splitC->ngeoms != 2)
	{
		uint32_t ngeoms = splitC ? splitC->ngeoms : 0;
		if (splitE)
			lwgeom_free(splitE);
		if (raise_error)
			lwerror("Split of edge resulted in %u components", ngeoms);
		return -1;
	}

	*out_split = splitE;
	return 1;
}

static bool
_lwt_CanDeferCosnappedCrossing(const LWLINE *snapped_geom,
			      const LWT_ISO_EDGE *other_edge,
			      const LWPOINT *snap_pt,
			      double snap_tol,
			      bool *merges_at_start,
			      bool *merges_at_end)
{
	LWGEOM *c_split = NULL, *k_split = NULL;
	LWCOLLECTION *c_col, *k_col;
	POINT2D g_start, g_end;
	bool ok = true;

	if (merges_at_start)
		*merges_at_start = false;
	if (merges_at_end)
		*merges_at_end = false;

	if (!other_edge || !other_edge->geom || !snap_pt)
		return false;
	if (_lwt_SnapAndSplitEdge(other_edge->geom, lwpoint_as_lwgeom(snap_pt), snap_tol, false, &k_split) <= 0)
		return false;

	c_split = lwgeom_split(lwline_as_lwgeom(snapped_geom), lwpoint_as_lwgeom(snap_pt));
	c_col = lwgeom_as_lwcollection(c_split);
	k_col = lwgeom_as_lwcollection(k_split);

	if (!c_col || c_col->ngeoms != 2 || !k_col || k_col->ngeoms != 2)
	{
		if (c_split)
			lwgeom_free(c_split);
		lwgeom_free(k_split);
		return false;
	}

	getPoint2d_p(snapped_geom->points, 0, &g_start);
	getPoint2d_p(snapped_geom->points, snapped_geom->points->npoints - 1, &g_end);

	for (uint32_t ca = 0; ca < 2 && ok; ca++)
	{
		const LWLINE *cline = lwgeom_as_lwline(c_col->geoms[ca]);
		if (!cline || cline->points->npoints < 2)
		{
			ok = false;
			break;
		}
		for (uint32_t kb = 0; kb < 2; kb++)
		{
			const LWLINE *kline = lwgeom_as_lwline(k_col->geoms[kb]);
			if (!kline || kline->points->npoints < 2)
			{
				ok = false;
				break;
			}
			if (lwt_LineHaveNonBoundary2DIntersection(cline, kline))
			{
				if (!_lwt_lines_geos_equal(cline, kline))
				{
					ok = false;
					break;
				}
				const POINT2D *cs = getPoint2d_cp(cline->points, 0);
				const POINT2D *ce = getPoint2d_cp(cline->points, cline->points->npoints - 1);
				if (merges_at_start && (P2D_SAME_STRICT(cs, &g_start) || P2D_SAME_STRICT(ce, &g_start)))
					*merges_at_start = true;
				if (merges_at_end && (P2D_SAME_STRICT(cs, &g_end) || P2D_SAME_STRICT(ce, &g_end)))
					*merges_at_end = true;
			}
		}
	}

	lwgeom_free(c_split);
	lwgeom_free(k_split);
	return ok;
}

static const LWT_ISO_EDGE *
_lwt_FindCosnappedEdgeById(const LWT_ISO_EDGE *cosnapped, uint64_t num_cosnapped, LWT_ELEMID edge_id)
{
	for (uint64_t i = 0; i < num_cosnapped; ++i)
	{
		if (cosnapped[i].edge_id == edge_id)
			return &cosnapped[i];
	}
	return NULL;
}

/*
 * Check if geom has a non-boundary intersection with any edge other than myself.
 * Returns 1 if crossing (and populates crossing_id / locinfo when non-NULL),
 * 0 if clean, -1 on backend/corrupt error (lwerror already invoked).
 */
static int
_lwt_FindCrossingEdge_cosnapped(LWT_TOPOLOGY *topo,
				const LWLINE *geom,
				LWT_ELEMID myself,
				LWT_ELEMID *crossing_id,
				char *locinfo,
				size_t locinfo_size,
				const LWT_ISO_EDGE *cosnapped,
				uint64_t num_cosnapped,
				const LWPOINT *snap_pt,
				double snap_tol,
				const GBOX *search_box)
{
	uint64_t num_edges;
	LWT_ISO_EDGE *edges;
	const GBOX *edgebox;

	if (search_box)
		edgebox = search_box;
	else
	{
		lwgeom_add_bbox(lwline_as_lwgeom(geom));
		edgebox = lwgeom_get_bbox(lwline_as_lwgeom(geom));
	}

	edges = lwt_be_getEdgeWithinBox2D(topo, edgebox, &num_edges, LWT_COL_EDGE_ALL, 0);
	LWDEBUGF(1, "lwt_be_getEdgeWithinBox2D returned %" PRIu64 " edges", num_edges);
	if (num_edges == UINT64_MAX)
	{
		PGTOPO_BE_ERROR();
		return -1;
	}
	for (uint64_t i = 0; i < num_edges; ++i)
	{
		LWT_ISO_EDGE *edge = &(edges[i]);
		LWT_ELEMID edge_id = edge->edge_id;

		if (edge_id == myself)
			continue;

		if (!edge->geom)
		{
			_lwt_release_edges(edges, num_edges);
			lwerror("Edge %" LWTFMT_ELEMID " has NULL geometry!", edge_id);
			return -1;
		}

		/* check if the edge has a non-boundary-boundary intersection with our edge */
		lwt_intersection_witness witness = {0};
		lwt_intersection_witness *wanted = locinfo && locinfo_size ? &witness : NULL;
		if (_lwt_non_boundary_intersection(edge->geom, geom, wanted))
		{
			const LWT_ISO_EDGE *co =
			    num_cosnapped ? _lwt_FindCosnappedEdgeById(cosnapped, num_cosnapped, edge_id) : NULL;
			if (co && _lwt_CanDeferCosnappedCrossing(geom, co, snap_pt, snap_tol, NULL, NULL))
			{
				LWDEBUGF(1,
					 "Deferring crossing with co-snapped edge %" LWTFMT_ELEMID,
					 edge_id);
				continue;
			}
			if (crossing_id)
				*crossing_id = edge_id;
			if (locinfo && locinfo_size > 0)
			{
				locinfo[0] = '\0';
				_lwt_describe_intersection(
				    &witness, edge->geom->points, geom->points, locinfo, locinfo_size);
			}
			_lwt_release_edges(edges, num_edges);
			return 1;
		}

		LWDEBUGF(2, "Edge %" LWTFMT_ELEMID " analysis completed, it does no harm", edge_id);
	}
	LWDEBUGF(1, "No edge crossing detected among the %" PRIu64 " candidate edges", num_edges);
	if (edges)
		_lwt_release_edges(edges, num_edges);

	return 0;
}

static int
_lwt_FindCrossingEdge(LWT_TOPOLOGY *topo,
		      const LWLINE *geom,
		      LWT_ELEMID myself,
		      LWT_ELEMID *crossing_id,
		      char *locinfo,
		      size_t locinfo_size)
{
	return _lwt_FindCrossingEdge_cosnapped(
	    topo, geom, myself, crossing_id, locinfo, locinfo_size, NULL, 0, NULL, 0.0, NULL);
}

static void
_lwt_ReportEdgeCrossing(LWT_ELEMID edge_id, const char *location)
{
	lwerror("SQL/MM Spatial exception - non-boundary intersection with edge %" LWTFMT_ELEMID "%s%s",
		edge_id,
		*location ? " at or near " : "",
		location);
}

/*
 * Check that an edge does not cross an existing node and
 * does not have non-boundary intersection with existing edge
 *
 * @param myself the id of an edge to skip, if any
 *               (for ChangeEdgeGeom). Can use 0 for none.
 *
 * Return -1 on cross or error, 0 if everything is fine.
 * Note that before returning -1, lwerror is invoked...
 */
static int
_lwt_CheckEdgeCrossing_cosnapped(LWT_TOPOLOGY *topo,
				 LWT_ELEMID start_node,
				 LWT_ELEMID end_node,
				 const LWLINE *geom,
				 LWT_ELEMID myself,
				 const LWT_ISO_EDGE *cosnapped,
				 uint64_t num_cosnapped,
				 const LWPOINT *snap_pt,
				 double snap_tol,
				 const GBOX *search_box)
{
	uint64_t i, num_nodes;
	LWT_ISO_NODE *nodes;
	const GBOX *edgebox;
	LWT_ELEMID crossing_id = 0;
	char locinfo[2 * (OUT_DOUBLE_BUFFER_SIZE) + 128] = "";
	int cross;

	edgebox = search_box ? search_box : lwgeom_get_bbox(lwline_as_lwgeom(geom));

	/* loop over each node within the edge's gbox */
	nodes = lwt_be_getNodeWithinBox2D(topo, edgebox, &num_nodes, LWT_COL_NODE_ALL, 0);
	LWDEBUGF(1, "lwt_be_getNodeWithinBox2D returned %" PRIu64 " nodes", num_nodes);
	if (num_nodes == UINT64_MAX)
	{
		PGTOPO_BE_ERROR();
		return -1;
	}
	for (i = 0; i < num_nodes; ++i)
	{
		POINT2D p;
		LWT_ISO_NODE *node = &(nodes[i]);
		LWT_ELEMID node_id = node->node_id;

		/* skip boundary nodes */
		if (node_id == start_node)
			continue;
		if (node_id == end_node)
			continue;

		if (!node->geom || !node->geom->point || !node->geom->point->npoints)
		{
			_lwt_release_nodes(nodes, num_nodes);
			lwerror("Internal error: lwt_be_getNodeWithinBox2D returned node %" LWTFMT_ELEMID
				" with no vertices",
				node_id);
			return -1;
		}

		getPoint2d_p(node->geom->point, 0, &p);
		int contains = ptarray_contains_point_partial(geom->points, &p, LW_FALSE, NULL) == LW_BOUNDARY;
		if (contains)
		{
			snprintf(locinfo, sizeof(locinfo), " at POINT(%.15g %.15g)", p.x, p.y);
			_lwt_release_nodes(nodes, num_nodes);
			lwerror("SQL/MM Spatial exception - geometry crosses a node%s", locinfo);
			return -1;
		}
	}
	if (nodes)
		_lwt_release_nodes(nodes, num_nodes);
	/* may be NULL if num_nodes == 0 */

	cross = _lwt_FindCrossingEdge_cosnapped(topo,
						geom,
						myself,
						&crossing_id,
						locinfo,
						sizeof(locinfo),
						cosnapped,
						num_cosnapped,
						snap_pt,
						snap_tol,
						search_box);
	if (cross < 0)
		return -1;
	if (cross > 0)
	{
		_lwt_ReportEdgeCrossing(crossing_id, locinfo);
		return -1;
	}

	return 0;
}

static int
_lwt_CheckEdgeCrossing(LWT_TOPOLOGY *topo,
		       LWT_ELEMID start_node,
		       LWT_ELEMID end_node,
		       const LWLINE *geom,
		       LWT_ELEMID myself)
{
	return _lwt_CheckEdgeCrossing_cosnapped(topo, start_node, end_node, geom, myself, NULL, 0, NULL, 0.0, NULL);
}

static int
_lwt_MotionPolyRelatesDisjoint(const GEOSGeometry *motion_poly_g, const LWGEOM *geom, const char *pattern)
{
	GEOSGeometry *geom_g;
	char *relate;
	int match;

	geom_g = LWGEOM2GEOS(geom, 0);
	if (!geom_g)
	{
		lwerror("Could not convert geometry to GEOS: %s", lwgeom_geos_errmsg);
		return -1;
	}

	relate = GEOSRelate_r(lwgeom_geos_context(), motion_poly_g, geom_g);
	GEOSGeom_destroy_r(lwgeom_geos_context(), geom_g);
	if (!relate)
	{
		lwerror("GEOSRelate error: %s", lwgeom_geos_errmsg);
		return -1;
	}

	match = GEOSRelatePatternMatch_r(lwgeom_geos_context(), relate, pattern);
	GEOSFree_r(lwgeom_geos_context(), relate);
	if (match == 2)
	{
		lwerror("GEOSRelatePatternMatch error: %s", lwgeom_geos_errmsg);
		return -1;
	}

	return match ? 0 : 1;
}

static POINTARRAY *
_lwt_BuildOpenEdgeMotionRing(LWLINE *oldedge, LWLINE *newedge)
{
	POINTARRAY *motion_range = ptarray_force_dims(oldedge->points, 0, 0, 0, 0);
	POINTARRAY *reverse_newedge = ptarray_force_dims(newedge->points, 0, 0, 0, 0);

	ptarray_reverse_in_place(reverse_newedge);
	ptarray_append_ptarray(motion_range, reverse_newedge, 0);
	ptarray_free(reverse_newedge);

	if (!ptarray_is_closed_2d(motion_range) || motion_range->npoints <= 3)
	{
		ptarray_free(motion_range);
		return NULL;
	}

	return motion_range;
}

static bool
_lwt_PtarraySpanBox2D(const POINTARRAY *pa, uint32_t start, uint32_t end, GBOX *box)
{
	const POINT2D *pt;

	if (!pa || start > end || end >= pa->npoints)
		return false;

	pt = getPoint2d_cp(pa, start);
	gbox_init(box);
	box->xmin = box->xmax = pt->x;
	box->ymin = box->ymax = pt->y;

	for (uint32_t i = start + 1; i <= end; ++i)
	{
		pt = getPoint2d_cp(pa, i);
		if (pt->x < box->xmin)
			box->xmin = pt->x;
		if (pt->x > box->xmax)
			box->xmax = pt->x;
		if (pt->y < box->ymin)
			box->ymin = pt->y;
		if (pt->y > box->ymax)
			box->ymax = pt->y;
	}
	return true;
}

/*
 * Compute 2D bounding boxes strictly covering the changed span between
 * oldpa and newpa after stripping shared 2D prefix and suffix vertices.
 * Returns false if oldpa and newpa are 2D-identical (or empty).
 */
static bool
_lwt_ComputeChangedEdgeBoxes(const POINTARRAY *oldpa,
			     const POINTARRAY *newpa,
			     GBOX *changed_old_box,
			     GBOX *changed_new_box,
			     GBOX *changed_union_box)
{
	uint32_t old_n, new_n, min_n, prefix = 0, suffix = 0, max_suffix;
	uint32_t old_start, old_end, new_start, new_end;
	GBOX obox, nbox;

	if (!oldpa || !newpa || oldpa->npoints == 0 || newpa->npoints == 0)
		return false;

	old_n = oldpa->npoints;
	new_n = newpa->npoints;
	min_n = old_n < new_n ? old_n : new_n;

	while (prefix < min_n)
	{
		const POINT2D *op = getPoint2d_cp(oldpa, prefix);
		const POINT2D *np = getPoint2d_cp(newpa, prefix);
		if (!P2D_SAME_STRICT(op, np))
			break;
		prefix++;
	}

	if (prefix == old_n && prefix == new_n)
		return false;

	max_suffix = (old_n - prefix) < (new_n - prefix) ? (old_n - prefix) : (new_n - prefix);
	while (suffix < max_suffix)
	{
		const POINT2D *op = getPoint2d_cp(oldpa, old_n - 1 - suffix);
		const POINT2D *np = getPoint2d_cp(newpa, new_n - 1 - suffix);
		if (!P2D_SAME_STRICT(op, np))
			break;
		suffix++;
	}

	old_start = (prefix > 0) ? (prefix - 1) : 0;
	old_end = (suffix > 0) ? (old_n - suffix) : (old_n - 1);
	new_start = (prefix > 0) ? (prefix - 1) : 0;
	new_end = (suffix > 0) ? (new_n - suffix) : (new_n - 1);

	if (!_lwt_PtarraySpanBox2D(oldpa, old_start, old_end, &obox) ||
	    !_lwt_PtarraySpanBox2D(newpa, new_start, new_end, &nbox))
		return false;

	if (changed_old_box)
		*changed_old_box = obox;
	if (changed_new_box)
		*changed_new_box = nbox;
	if (changed_union_box)
		gbox_union(&obox, &nbox, changed_union_box);
	return true;
}

static int
_lwt_MotionPolyToGEOS(LWGEOM *motion_poly, GEOSGeometry **out_g, GBOX *out_box, bool *out_has_box)
{
	LWCOLLECTION *extracted = NULL;
	LWGEOM *target = motion_poly;

	*out_g = NULL;
	if (out_has_box)
		*out_has_box = false;

	if (lwgeom_get_type(motion_poly) == COLLECTIONTYPE)
	{
		extracted = lwcollection_extract(lwgeom_as_lwcollection(motion_poly), POLYGONTYPE);
		target = lwcollection_as_lwgeom(extracted);
	}

	if (!lwgeom_is_empty(target) && lwgeom_dimension(target) >= 2)
	{
		if (out_box)
		{
			gbox_init(out_box);
			if (lwgeom_calculate_gbox_cartesian(target, out_box) == LW_SUCCESS && out_has_box)
				*out_has_box = true;
		}
		lwgeom_geos_init(lwnotice);
		*out_g = LWGEOM2GEOS(target, 0);
		if (!*out_g)
		{
			if (extracted)
				lwcollection_free(extracted);
			lwgeom_free(motion_poly);
			lwerror("Could not convert edge motion range to GEOS: %s", lwgeom_geos_errmsg);
			return -1;
		}
	}

	if (extracted)
		lwcollection_free(extracted);
	lwgeom_free(motion_poly);
	return 0;
}

static int
_lwt_MakeOpenEdgeMotionGEOS(int32_t srid,
			    POINTARRAY *motion_range,
			    GEOSGeometry **out_g,
			    GBOX *out_box,
			    bool *out_has_box)
{
	LWLINE *motion_bounds = lwline_construct(srid, NULL, motion_range);
	LWGEOM *motion_poly_bare = (LWGEOM *)lwpoly_from_lwlines(motion_bounds, 0, NULL);
	LWGEOM *motion_poly;

	lwline_free(motion_bounds);
	*out_g = NULL;
	if (out_has_box)
		*out_has_box = false;
	motion_poly = lwgeom_make_valid(motion_poly_bare);
	lwgeom_free(motion_poly_bare);
	if (!motion_poly)
	{
		lwerror("Could not build edge motion range");
		return -1;
	}

	return _lwt_MotionPolyToGEOS(motion_poly, out_g, out_box, out_has_box);
}

static LWGEOM *
_lwt_BuildClosedEdgePoly2D(LWLINE *edge, const char *err_msg)
{
	LWGEOM *edge2d = lwgeom_force_2d(lwline_as_lwgeom(edge));
	LWGEOM *poly_bare;
	LWGEOM *poly;

	if (!edge2d)
	{
		lwerror("%s", err_msg);
		return NULL;
	}

	poly_bare = (LWGEOM *)lwpoly_from_lwlines(lwgeom_as_lwline(edge2d), 0, NULL);
	lwgeom_free(edge2d);
	poly = lwgeom_make_valid(poly_bare);
	lwgeom_free(poly_bare);
	if (!poly)
		lwerror("%s", err_msg);

	return poly;
}

static int
_lwt_BuildClosedEdgeMotionGEOS(LWLINE *oldedge,
			       LWLINE *newedge,
			       GEOSGeometry **out_g,
			       GBOX *out_box,
			       bool *out_has_box)
{
	LWGEOM *oldpoly;
	LWGEOM *newpoly;
	LWGEOM *motion_poly;

	*out_g = NULL;
	if (out_has_box)
		*out_has_box = false;
	if (oldedge->points->npoints < 4 || newedge->points->npoints < 4 || !ptarray_is_closed_2d(newedge->points))
		return 0;

	oldpoly = _lwt_BuildClosedEdgePoly2D(oldedge, "Could not build old closed edge polygon");
	if (!oldpoly)
		return -1;

	newpoly = _lwt_BuildClosedEdgePoly2D(newedge, "Could not build new closed edge polygon");
	if (!newpoly)
	{
		lwgeom_free(oldpoly);
		return -1;
	}

	motion_poly = lwgeom_symdifference(oldpoly, newpoly);
	lwgeom_free(oldpoly);
	lwgeom_free(newpoly);
	if (!motion_poly)
	{
		lwerror("Could not build closed edge motion range");
		return -1;
	}

	return _lwt_MotionPolyToGEOS(motion_poly, out_g, out_box, out_has_box);
}

static int
_lwt_BuildEdgeMotionGEOS(int32_t srid,
			 LWLINE *oldedge,
			 LWLINE *newedge,
			 GEOSGeometry **out_g,
			 GBOX *out_box,
			 bool *out_has_box)
{
	*out_g = NULL;
	if (out_has_box)
		*out_has_box = false;
	if (ptarray_is_closed_2d(oldedge->points))
		return _lwt_BuildClosedEdgeMotionGEOS(oldedge, newedge, out_g, out_box, out_has_box);

	POINTARRAY *motion_range = _lwt_BuildOpenEdgeMotionRing(oldedge, newedge);
	return motion_range ? _lwt_MakeOpenEdgeMotionGEOS(srid, motion_range, out_g, out_box, out_has_box) : 0;
}

static bool
_lwt_IdInList(LWT_ELEMID id, const LWT_ELEMID *ids, size_t n_ids)
{
	if (!ids)
		return false;
	for (size_t i = 0; i < n_ids; ++i)
	{
		if (ids[i] == id)
			return true;
	}
	return false;
}

static bool
_lwt_EdgeInPtrList(LWT_ELEMID id, const LWT_ISO_EDGE *const *edges, size_t n_edges)
{
	if (!edges)
		return false;
	for (size_t i = 0; i < n_edges; ++i)
	{
		if (edges[i] && edges[i]->edge_id == id)
			return true;
	}
	return false;
}

/*
 * Check whether moving oldedge to newedge collides with any non-exempt node
 * or edge in the swept motion region.
 * Returns 0 if clear, 1 on collision (populating collision_id / collision_is_node),
 * or -1 on backend/GEOS error (lwerror already invoked).
 */
static int
_lwt_CheckEdgeMotionSweep(LWT_TOPOLOGY *topo,
			  LWT_ELEMID edge_id,
			  LWT_ELEMID start_node,
			  LWT_ELEMID end_node,
			  LWLINE *oldedge,
			  LWLINE *newedge,
			  const LWLINE *split0,
			  const LWLINE *split1,
			  LWT_ELEMID snap_node_id,
			  const POINT2D *snap_pt,
			  const LWT_ISO_EDGE *const *existing_edges,
			  size_t n_existing,
			  const LWT_ELEMID *cosnap_ids,
			  size_t n_cosnap,
			  bool skip_cosnap_edges,
			  bool check_all_nodes_in_motion,
			  LWT_ELEMID *collision_id,
			  bool *collision_is_node)
{
	GBOX mbox;
	bool has_mbox = false;
	LWT_ISO_NODE *nodes;
	GEOSGeometry *motion_poly_g = NULL;
	POINTARRAY *motion_range = NULL;
	uint64_t numnodes = 0;
	int isclosed = start_node == end_node;
	int status = 0;

	status = _lwt_BuildEdgeMotionGEOS(topo->srid, oldedge, newedge, &motion_poly_g, &mbox, &has_mbox);
	if (status < 0)
		return -1;

	if (!has_mbox)
	{
		if (!_lwt_ComputeChangedEdgeBoxes(oldedge->points, newedge->points, NULL, NULL, &mbox))
		{
			if (motion_poly_g)
				GEOSGeom_destroy_r(lwgeom_geos_context(), motion_poly_g);
			return 0;
		}
	}

	if (!check_all_nodes_in_motion && !isclosed)
		motion_range = _lwt_BuildOpenEdgeMotionRing(oldedge, newedge);

	nodes = lwt_be_getNodeWithinBox2D(topo, &mbox, &numnodes, LWT_COL_NODE_ALL, 0);
	LWDEBUGF(1, "lwt_be_getNodeWithinBox2D returned %" PRIu64 " nodes", numnodes);
	if (numnodes == UINT64_MAX)
	{
		if (motion_range)
			ptarray_free(motion_range);
		if (motion_poly_g)
			GEOSGeom_destroy_r(lwgeom_geos_context(), motion_poly_g);
		PGTOPO_BE_ERROR();
		return -1;
	}

	for (uint64_t i = 0; i < numnodes; ++i)
	{
		LWT_ISO_NODE *node = &(nodes[i]);
		LWT_ELEMID node_id = node->node_id;
		const POINT2D *pt;
		int hit = 0;

		if (node_id == start_node || node_id == end_node)
			continue;
		if (snap_node_id && node_id == snap_node_id)
			continue;

		if (!node->geom || !node->geom->point || !node->geom->point->npoints)
		{
			lwerror("Internal error: lwt_be_getNodeWithinBox2D returned node %" LWTFMT_ELEMID
				" with no vertices",
				node_id);
			status = -1;
			break;
		}

		pt = getPoint2d_cp(node->geom->point, 0);
		if (snap_pt && p2d_same(pt, snap_pt))
			continue;

		if (ptarray_contains_point_partial(newedge->points, pt, LW_FALSE, NULL) == LW_BOUNDARY)
			hit = 1;
		else if (check_all_nodes_in_motion)
		{
			if (motion_poly_g)
				hit = _lwt_MotionPolyRelatesDisjoint(
				    motion_poly_g, lwpoint_as_lwgeom(node->geom), "FF*F*****");
		}
		else
		{
			int old_contains =
			    ptarray_contains_point_partial(oldedge->points, pt, isclosed, NULL) == LW_INSIDE;
			int new_contains =
			    ptarray_contains_point_partial(newedge->points, pt, isclosed, NULL) == LW_INSIDE;
			if (old_contains != new_contains || (motion_range && node->containing_face != -1 &&
							     ptarray_contains_point(motion_range, pt) != LW_OUTSIDE))
				hit = 1;
		}

		if (hit)
		{
			status = hit;
			if (hit > 0)
			{
				if (collision_id)
					*collision_id = node_id;
				if (collision_is_node)
					*collision_is_node = true;
			}
			break;
		}
	}

	if (motion_range)
		ptarray_free(motion_range);
	if (nodes)
		_lwt_release_nodes(nodes, numnodes);

	if (status == 0 && motion_poly_g)
	{
		uint64_t numedges = 0;
		LWT_ISO_EDGE *edges = lwt_be_getEdgeWithinBox2D(topo, &mbox, &numedges, LWT_COL_EDGE_ALL, 0);
		LWDEBUGF(1, "lwt_be_getEdgeWithinBox2D returned %" PRIu64 " edges", numedges);
		if (numedges == UINT64_MAX)
		{
			GEOSGeom_destroy_r(lwgeom_geos_context(), motion_poly_g);
			PGTOPO_BE_ERROR();
			return -1;
		}

		for (uint64_t i = 0; i < numedges; ++i)
		{
			LWT_ISO_EDGE *e = &(edges[i]);
			const char *pattern = "FF*F*****";
			int collision;

			if (e->edge_id == edge_id || _lwt_EdgeInPtrList(e->edge_id, existing_edges, n_existing))
				continue;
			if (!e->geom)
			{
				lwerror("Edge %" LWTFMT_ELEMID " has NULL geometry!", e->edge_id);
				status = -1;
				break;
			}
			if (cosnap_ids && _lwt_IdInList(e->edge_id, cosnap_ids, n_cosnap))
			{
				if (skip_cosnap_edges)
					continue;
				if (split0 && split1 && !lwt_LineHaveNonBoundary2DIntersection(split0, e->geom) &&
				    !lwt_LineHaveNonBoundary2DIntersection(split1, e->geom))
				{
					LWDEBUGF(1,
						 "Allowing boundary-only overlap with co-snapped edge %" LWTFMT_ELEMID,
						 e->edge_id);
					pattern = "FF*******";
				}
			}

			collision = _lwt_MotionPolyRelatesDisjoint(motion_poly_g, lwline_as_lwgeom(e->geom), pattern);
			if (collision)
			{
				status = collision;
				if (collision > 0)
				{
					if (collision_id)
						*collision_id = e->edge_id;
					if (collision_is_node)
						*collision_is_node = false;
				}
				break;
			}
		}
		if (edges)
			_lwt_release_edges(edges, numedges);
	}

	if (motion_poly_g)
		GEOSGeom_destroy_r(lwgeom_geos_context(), motion_poly_g);
	return status;
}

static int
_lwt_EdgeMoveWillHitNode(LWT_TOPOLOGY *topo,
			 LWT_ELEMID edge_id,
			 LWT_ELEMID start_node,
			 LWT_ELEMID end_node,
			 LWLINE *oldedge,
			 LWLINE *newedge)
{
	return _lwt_CheckEdgeMotionSweep(topo,
					 edge_id,
					 start_node,
					 end_node,
					 oldedge,
					 newedge,
					 NULL,
					 NULL,
					 0,
					 NULL,
					 NULL,
					 0,
					 NULL,
					 0,
					 false,
					 false,
					 NULL,
					 NULL);
}

int
_lwt_EdgeMoveWillHitStagedEdges(LWLINE *oldedge, LWLINE *newedge, LWLINE **staged_edges, int staged_edge_count)
{
	GEOSGeometry *motion_poly_g = NULL;
	GBOX mbox;
	bool has_mbox = false;
	bool has_motion_box = false;
	bool has_overlap = false;
	int i;

	if (staged_edge_count <= 0)
		return 0;

	has_mbox = _lwt_ComputeChangedEdgeBoxes(oldedge->points, newedge->points, NULL, NULL, &mbox);
	if (!has_mbox)
		return 0;

	for (i = 0; i < staged_edge_count; i++)
	{
		const GBOX *stagedbox;
		if (!staged_edges[i])
			continue;
		stagedbox = lwgeom_get_bbox(lwline_as_lwgeom(staged_edges[i]));
		if (stagedbox && !gbox_overlaps_2d(&mbox, stagedbox))
			continue;
		has_overlap = true;
		break;
	}
	if (!has_overlap)
		return 0;

	if (_lwt_BuildEdgeMotionGEOS(oldedge->srid, oldedge, newedge, &motion_poly_g, &mbox, &has_motion_box) < 0)
		return -1;

	if (!motion_poly_g)
		return 0;

	for (i = 0; i < staged_edge_count; i++)
	{
		const GBOX *stagedbox;
		int collision;
		if (!staged_edges[i])
			continue;

		if (has_motion_box)
		{
			stagedbox = lwgeom_get_bbox(lwline_as_lwgeom(staged_edges[i]));
			if (stagedbox && !gbox_overlaps_2d(&mbox, stagedbox))
				continue;
		}

		collision =
		    _lwt_MotionPolyRelatesDisjoint(motion_poly_g, lwline_as_lwgeom(staged_edges[i]), "FF*F*****");
		if (collision != 0)
		{
			GEOSGeom_destroy_r(lwgeom_geos_context(), motion_poly_g);
			return collision;
		}
	}

	GEOSGeom_destroy_r(lwgeom_geos_context(), motion_poly_g);
	return 0;
}

LWT_ELEMID
lwt_AddIsoEdge(LWT_TOPOLOGY *topo, LWT_ELEMID startNode, LWT_ELEMID endNode, const LWLINE *geom)
{
	uint64_t num_nodes;
	uint64_t i;
	LWT_ISO_EDGE newedge;
	LWT_ISO_NODE *endpoints;
	LWT_ELEMID containing_face = -1;
	LWT_ELEMID node_ids[2];
	LWT_ISO_NODE updated_nodes[2];
	int skipISOChecks = 0;
	POINT2D p1, p2;

	/* NOT IN THE SPECS:
	 * A closed edge is never isolated (as it forms a face)
	 */
	if (startNode == endNode)
	{
		lwerror("Closed edges would not be isolated, try lwt_AddEdgeNewFaces");
		return -1;
	}

	if (!skipISOChecks)
	{
		/* Acurve must be simple */
		if (!lwgeom_is_simple(lwline_as_lwgeom(geom)))
		{
			lwerror("SQL/MM Spatial exception - curve not simple");
			return -1;
		}
	}

	/*
	 * Check for:
	 *    existence of nodes
	 *    nodes faces match
	 * Extract:
	 *    nodes face id
	 *    nodes geoms
	 */
	num_nodes = 2;
	node_ids[0] = startNode;
	node_ids[1] = endNode;
	endpoints = lwt_be_getNodeById(topo, node_ids, &num_nodes, LWT_COL_NODE_ALL);
	if (num_nodes == UINT64_MAX)
	{
		PGTOPO_BE_ERROR();
		return -1;
	}
	else if (num_nodes < 2)
	{
		if (num_nodes)
			_lwt_release_nodes(endpoints, num_nodes);
		lwerror("SQL/MM Spatial exception - non-existent node");
		return -1;
	}
	for (i = 0; i < num_nodes; ++i)
	{
		const LWT_ISO_NODE *n = &(endpoints[i]);
		if (n->containing_face == -1)
		{
			_lwt_release_nodes(endpoints, num_nodes);
			lwerror("SQL/MM Spatial exception - not isolated node");
			return -1;
		}
		if (containing_face == -1)
			containing_face = n->containing_face;
		else if (containing_face != n->containing_face)
		{
			_lwt_release_nodes(endpoints, num_nodes);
			lwerror("SQL/MM Spatial exception - nodes in different faces");
			return -1;
		}

		if (!skipISOChecks)
		{
			if (n->node_id == startNode)
			{
				/* l) Check that start point of acurve match start node geoms. */
				getPoint2d_p(geom->points, 0, &p1);
				getPoint2d_p(n->geom->point, 0, &p2);
				if (!P2D_SAME_STRICT(&p1, &p2))
				{
					_lwt_release_nodes(endpoints, num_nodes);
					lwerror(
					    "SQL/MM Spatial exception - "
					    "start node not geometry start point.");
					return -1;
				}
			}
			else
			{
				/* m) Check that end point of acurve match end node geoms. */
				getPoint2d_p(geom->points, geom->points->npoints - 1, &p1);
				getPoint2d_p(n->geom->point, 0, &p2);
				if (!P2D_SAME_STRICT(&p1, &p2))
				{
					_lwt_release_nodes(endpoints, num_nodes);
					lwerror(
					    "SQL/MM Spatial exception - "
					    "end node not geometry end point.");
					return -1;
				}
			}
		}
	}

	if (num_nodes)
		_lwt_release_nodes(endpoints, num_nodes);

	if (!skipISOChecks)
	{
		if (_lwt_CheckEdgeCrossing(topo, startNode, endNode, geom, 0))
		{
			/* would have called lwerror already, leaking :( */
			return -1;
		}
	}

	/*
	 * All checks passed, time to prepare the new edge
	 */

	newedge.edge_id = lwt_be_getNextEdgeId(topo);
	if (newedge.edge_id == -1)
	{
		PGTOPO_BE_ERROR();
		return -1;
	}

	/* TODO: this should likely be an exception instead ! */
	if (containing_face == -1)
		containing_face = 0;

	newedge.start_node = startNode;
	newedge.end_node = endNode;
	newedge.face_left = newedge.face_right = containing_face;
	newedge.next_left = -newedge.edge_id;
	newedge.next_right = newedge.edge_id;
	newedge.geom = (LWLINE *)geom; /* const cast.. */

	int ret = lwt_be_insertEdges(topo, &newedge, 1);
	if (ret == -1)
	{
		PGTOPO_BE_ERROR();
		return -1;
	}
	else if (ret == 0)
	{
		lwerror("Insertion of split edge failed (no reason)");
		return -1;
	}

	/*
	 * Update Node containing_face values
	 *
	 * the nodes anode and anothernode are no more isolated
	 * because now there is an edge connecting them
	 */
	updated_nodes[0].node_id = startNode;
	updated_nodes[0].containing_face = -1;
	updated_nodes[1].node_id = endNode;
	updated_nodes[1].containing_face = -1;
	ret = lwt_be_updateNodesById(topo, updated_nodes, 2, LWT_COL_NODE_CONTAINING_FACE);
	if (ret == -1)
	{
		PGTOPO_BE_ERROR();
		return -1;
	}

	return newedge.edge_id;
}

static LWCOLLECTION *
_lwt_SplitLineByPointAtSegment(const LWLINE *line, const LWPOINT *pt, uint32_t seg, LWPOINT **snapped_pt)
{
	POINT4D projected;
	POINTARRAY *pa;
	LWPOINT *snapped;
	LWCOLLECTION *split_col;
	LWMLINE *split_lines;
	int result;

	/* Reuse the shared splitter for single-pass projection, dimensional interpolation, and part creation. */
	split_lines = lwmline_construct_empty(line->srid, FLAGS_GET_Z(line->flags), FLAGS_GET_M(line->flags));
	result = lwline_split_by_point_to_segment(line, pt, split_lines, seg, &projected);
	if (result < 2)
	{
		lwgeom_free((LWGEOM *)split_lines);
		lwerror("SQL/MM Spatial exception - point not on edge");
		return NULL;
	}

	pa = ptarray_construct(FLAGS_GET_Z(pt->flags), FLAGS_GET_M(pt->flags), 1);
	ptarray_set_point4d(pa, 0, &projected);
	snapped = lwpoint_construct(pt->srid, NULL, pa);

	split_lines->type = COLLECTIONTYPE;
	lwgeom_set_srid((LWGEOM *)split_lines, line->srid);
	split_col = (LWCOLLECTION *)split_lines;
	*snapped_pt = snapped;
	return split_col;
}

static LWCOLLECTION *
_lwt_EdgeSplit(LWT_TOPOLOGY *topo,
	       LWT_ELEMID edge,
	       const LWPOINT *pt,
	       int skipISOChecks,
	       int snapToPrecision,
	       LWT_ISO_EDGE **oldedge,
	       LWPOINT **snapped_pt)
{
	LWGEOM *split;
	LWCOLLECTION *split_col;
	uint64_t i;

	if (snapped_pt)
		*snapped_pt = NULL;

	/* Get edge */
	i = 1;
	LWDEBUG(1, "calling lwt_be_getEdgeById");
	*oldedge = lwt_be_getEdgeById(topo, &edge, &i, LWT_COL_EDGE_ALL);
	LWDEBUGF(1, "lwt_be_getEdgeById returned %p", *oldedge);
	LWDEBUGG(2, lwline_as_lwgeom(oldedge[0]->geom), "Edge to be split");
	if (!*oldedge)
	{
		LWDEBUGF(1, "lwt_be_getEdgeById returned NULL and set i=%" PRIu64 "", i);
		if (i == UINT64_MAX)
		{
			PGTOPO_BE_ERROR();
			return NULL;
		}
		else if (i == 0)
		{
			lwerror("SQL/MM Spatial exception - non-existent edge");
			return NULL;
		}
		else
		{
			lwerror(
			    "Backend coding error: getEdgeById callback returned NULL "
			    "but numelements output parameter has value %" PRIu64 "(expected 0 or 1)",
			    i);
			return NULL;
		}
	}

	/*
	 *  - check if a coincident node already exists
	 */
	if (!skipISOChecks)
	{
		LWDEBUG(1, "calling lwt_be_ExistsCoincidentNode");
		if (lwt_be_ExistsCoincidentNode(topo, pt)) /*x*/
		{
			LWDEBUG(1, "lwt_be_ExistsCoincidentNode returned");
			_lwt_release_edges(*oldedge, 1);
			lwerror("SQL/MM Spatial exception - coincident node");
			return NULL;
		}
		LWDEBUG(1, "lwt_be_ExistsCoincidentNode returned");
	}

	/*
	 * When requested, topology precision allows a nearby split point to snap
	 * to the closest segment. Other edge split operations retain exact
	 * incidence semantics.
	 */
	if (snapToPrecision && topo->precision > 0)
	{
		POINT4D q;
		POINT2D q2d;
		double dist;
		uint32_t seg;

		if (lwpoint_getPoint4d_p(pt, &q) && (*oldedge)->geom && (*oldedge)->geom->points &&
		    (*oldedge)->geom->points->npoints >= 2)
		{
			q2d.x = q.x;
			q2d.y = q.y;
			seg = ptarray_closest_segment_2d((*oldedge)->geom->points, &q2d, &dist);

			if (dist > 0 && dist <= topo->precision)
			{
				LWPOINT *snapped = NULL;
				split_col = _lwt_SplitLineByPointAtSegment((*oldedge)->geom, pt, seg, &snapped);
				if (!split_col)
				{
					lwpoint_free(snapped);
					_lwt_release_edges(*oldedge, 1);
					return NULL;
				}
				if (!skipISOChecks && lwt_be_ExistsCoincidentNode(topo, snapped))
				{
					lwpoint_free(snapped);
					_lwt_release_edges(*oldedge, 1);
					lwcollection_free(split_col);
					lwerror("SQL/MM Spatial exception - coincident node");
					return NULL;
				}
				if (snapped_pt)
					*snapped_pt = snapped;
				else
					lwpoint_free(snapped);
				return split_col;
			}
		}
	}

	/* Split edge exactly when no precision snap was needed. */
	split = lwgeom_split((LWGEOM *)(*oldedge)->geom, (LWGEOM *)pt);
	if (!split)
	{
		_lwt_release_edges(*oldedge, 1);
		lwerror("could not split edge by point ?");
		return NULL;
	}
	split_col = lwgeom_as_lwcollection(split);
	if (!split_col)
	{
		_lwt_release_edges(*oldedge, 1);
		lwgeom_free(split);
		lwerror("lwgeom_as_lwcollection returned NULL");
		return NULL;
	}
	if (split_col->ngeoms < 2)
	{
		LWDEBUGG(1, lwpoint_as_lwgeom(pt), "Unable to split edge by point");
		_lwt_release_edges(*oldedge, 1);
		lwgeom_free(split);
		lwerror("SQL/MM Spatial exception - point not on edge");
		return NULL;
	}

	/* The edge splitter interpolates Z along the edge. Use the same
	 * coordinate for the node, including when the supplied point has a
	 * different Z at the same XY. */
	if (snapped_pt && FLAGS_GET_Z(pt->flags) && FLAGS_GET_Z(split_col->flags))
	{
		const LWLINE *first = lwgeom_as_lwline(split_col->geoms[0]);
		*snapped_pt = lwline_get_lwpoint(first, first->points->npoints - 1);
		(*snapped_pt)->srid = pt->srid;
	}

#if POSTGIS_DEBUG_LEVEL > 1
	{
		size_t sz;
		char *wkt = lwgeom_to_wkt((LWGEOM *)split_col, WKT_EXTENDED, 2, &sz);
		LWDEBUGF(1, "returning split col: %s", wkt);
		lwfree(wkt);
	}
#endif
	return split_col;
}

/*
 * Remap next_right and next_left references pointing to -old_edge_id at
 * end_node to -new_edge_id, excluding new_edge_id itself.
 */
static int
_lwt_RemapSplitEdgeEndLinks(LWT_TOPOLOGY *topo, LWT_ELEMID old_edge_id, LWT_ELEMID end_node, LWT_ELEMID new_edge_id)
{
	LWT_ISO_EDGE excedge = {0};

	excedge.edge_id = new_edge_id;
	for (int side = 0; side < 2; ++side)
	{
		LWT_ISO_EDGE seledge = {0};
		LWT_ISO_EDGE updedge = {0};
		int sel_fields;
		int upd_field;

		if (side == 0)
		{
			updedge.next_right = -new_edge_id;
			seledge.next_right = -old_edge_id;
			seledge.start_node = end_node;
			sel_fields = LWT_COL_EDGE_NEXT_RIGHT | LWT_COL_EDGE_START_NODE;
			upd_field = LWT_COL_EDGE_NEXT_RIGHT;
		}
		else
		{
			updedge.next_left = -new_edge_id;
			seledge.next_left = -old_edge_id;
			seledge.end_node = end_node;
			sel_fields = LWT_COL_EDGE_NEXT_LEFT | LWT_COL_EDGE_END_NODE;
			upd_field = LWT_COL_EDGE_NEXT_LEFT;
		}

		if (lwt_be_updateEdges(
			topo, &seledge, sel_fields, &updedge, upd_field, &excedge, LWT_COL_EDGE_EDGE_ID) == -1)
		{
			PGTOPO_BE_ERROR();
			return -1;
		}
	}

	return 0;
}

/* Assign the node coordinate to the connecting endpoints of the two parts. */
static void
_lwt_SetSplitNode(const LWCOLLECTION *split, const LWPOINT *node)
{
	POINT4D pt;
	LWLINE *first = lwgeom_as_lwline(split->geoms[0]);
	LWLINE *second = lwgeom_as_lwline(split->geoms[1]);
	getPoint4d_p(node->point, 0, &pt);
	lwline_setPoint4d(first, first->points->npoints - 1, &pt);
	lwline_setPoint4d(second, 0, &pt);
}

static LWT_ELEMID
_lwt_ModEdgeSplit(LWT_TOPOLOGY *topo,
		  LWT_ELEMID edge,
		  LWPOINT *pt,
		  int skipISOChecks,
		  bool use_point_z,
		  double *split_z)
{
	LWT_ISO_NODE node;
	LWT_ISO_EDGE *oldedge = NULL;
	LWCOLLECTION *split_col;
	LWPOINT *snapped_pt = NULL;
	const LWGEOM *oldedge_geom;
	const LWGEOM *newedge_geom;
	LWT_ISO_EDGE newedge1 = {0};
	LWT_ISO_EDGE updedge = {0};
	int ret;

	split_col = _lwt_EdgeSplit(topo, edge, pt, skipISOChecks, 0, &oldedge, &snapped_pt);
	if (!split_col)
		return -1; /* should have raised an exception */
	oldedge_geom = split_col->geoms[0];
	newedge_geom = split_col->geoms[1];
	/* Make sure the SRID is set on the subgeom */
	((LWGEOM *)oldedge_geom)->srid = split_col->srid;
	((LWGEOM *)newedge_geom)->srid = split_col->srid;

	/* Add new node, getting new id back */
	node.node_id = -1;
	node.containing_face = -1; /* means not-isolated */
	node.geom = use_point_z || !snapped_pt ? pt : snapped_pt;
	if (use_point_z && snapped_pt)
		_lwt_SetSplitNode(split_col, node.geom);
	if (split_z)
		*split_z = lwpoint_get_z(node.geom);
	ret = lwt_be_insertNodes(topo, &node, 1);
	lwpoint_free(snapped_pt);
	if (!ret)
	{
		_lwt_release_edges(oldedge, 1);
		lwcollection_free(split_col);
		PGTOPO_BE_ERROR();
		return -1;
	}
	if (node.node_id == -1)
	{
		/* should have been set by backend */
		_lwt_release_edges(oldedge, 1);
		lwcollection_free(split_col);
		lwerror(
		    "Backend coding error: "
		    "insertNodes callback did not return node_id");
		return -1;
	}

	/* Insert the new edge */
	newedge1.edge_id = lwt_be_getNextEdgeId(topo);
	if (newedge1.edge_id == -1)
	{
		_lwt_release_edges(oldedge, 1);
		lwcollection_free(split_col);
		PGTOPO_BE_ERROR();
		return -1;
	}
	newedge1.start_node = node.node_id;
	newedge1.end_node = oldedge->end_node;
	newedge1.face_left = oldedge->face_left;
	newedge1.face_right = oldedge->face_right;
	newedge1.next_left = oldedge->next_left == -oldedge->edge_id ? -newedge1.edge_id : oldedge->next_left;
	newedge1.next_right = -oldedge->edge_id;
	newedge1.geom = lwgeom_as_lwline(newedge_geom);
	/* lwgeom_split of a line should only return lines ... */
	if (!newedge1.geom)
	{
		_lwt_release_edges(oldedge, 1);
		lwcollection_free(split_col);
		lwerror("first geometry in lwgeom_split output is not a line");
		return -1;
	}
	ret = lwt_be_insertEdges(topo, &newedge1, 1);
	if (ret == -1)
	{
		_lwt_release_edges(oldedge, 1);
		lwcollection_free(split_col);
		PGTOPO_BE_ERROR();
		return -1;
	}
	else if (ret == 0)
	{
		_lwt_release_edges(oldedge, 1);
		lwcollection_free(split_col);
		lwerror("Insertion of split edge failed (no reason)");
		return -1;
	}

	/* Update the old edge */
	updedge.geom = lwgeom_as_lwline(oldedge_geom);
	/* lwgeom_split of a line should only return lines ... */
	if (!updedge.geom)
	{
		_lwt_release_edges(oldedge, 1);
		lwcollection_free(split_col);
		lwerror("second geometry in lwgeom_split output is not a line");
		return -1;
	}
	updedge.next_left = newedge1.edge_id;
	updedge.end_node = node.node_id;
	ret = lwt_be_updateEdges(topo,
				 oldedge,
				 LWT_COL_EDGE_EDGE_ID,
				 &updedge,
				 LWT_COL_EDGE_GEOM | LWT_COL_EDGE_NEXT_LEFT | LWT_COL_EDGE_END_NODE,
				 NULL,
				 0);
	if (ret == -1)
	{
		_lwt_release_edges(oldedge, 1);
		lwcollection_free(split_col);
		PGTOPO_BE_ERROR();
		return -1;
	}
	else if (ret == 0)
	{
		_lwt_release_edges(oldedge, 1);
		lwcollection_free(split_col);
		lwerror("Edge being split (%" LWTFMT_ELEMID ") disappeared during operations?", oldedge->edge_id);
		return -1;
	}
	else if (ret > 1)
	{
		_lwt_release_edges(oldedge, 1);
		lwcollection_free(split_col);
		lwerror("More than a single edge found with id %" LWTFMT_ELEMID " !", oldedge->edge_id);
		return -1;
	}

	/* Update all next edge references to match new layout (ST_ModEdgeSplit) */
	if (_lwt_RemapSplitEdgeEndLinks(topo, oldedge->edge_id, oldedge->end_node, newedge1.edge_id) < 0)
	{
		_lwt_release_edges(oldedge, 1);
		lwcollection_free(split_col);
		return -1;
	}

	/* Update TopoGeometries composition */
	ret = lwt_be_updateTopoGeomEdgeSplit(topo, oldedge->edge_id, newedge1.edge_id, -1);
	if (!ret)
	{
		_lwt_release_edges(oldedge, 1);
		lwcollection_free(split_col);
		PGTOPO_BE_ERROR();
		return -1;
	}

	_lwt_release_edges(oldedge, 1);
	lwcollection_free(split_col);

	/* return new node id */
	return node.node_id;
}

LWT_ELEMID
lwt_ModEdgeSplit(LWT_TOPOLOGY *topo, LWT_ELEMID edge, LWPOINT *pt, int skipISOChecks)
{ return _lwt_ModEdgeSplit(topo, edge, pt, skipISOChecks, false, NULL); }

LWT_ELEMID
lwt_NewEdgesSplit(LWT_TOPOLOGY *topo, LWT_ELEMID edge, LWPOINT *pt, int skipISOChecks)
{
	LWT_ISO_NODE node;
	LWT_ISO_EDGE *oldedge = NULL;
	LWCOLLECTION *split_col;
	LWPOINT *snapped_pt = NULL;
	const LWGEOM *oldedge_geom;
	const LWGEOM *newedge_geom;
	LWT_ISO_EDGE newedges[2] = {{0}};
	LWT_ISO_EDGE seledge = {0}, updedge = {0};
	int ret;

	split_col = _lwt_EdgeSplit(topo, edge, pt, skipISOChecks, 1, &oldedge, &snapped_pt);
	if (!split_col)
		return -1; /* should have raised an exception */
	oldedge_geom = split_col->geoms[0];
	newedge_geom = split_col->geoms[1];
	/* Make sure the SRID is set on the subgeom */
	((LWGEOM *)oldedge_geom)->srid = split_col->srid;
	((LWGEOM *)newedge_geom)->srid = split_col->srid;

	/* Add new node, getting new id back */
	node.node_id = -1;
	node.containing_face = -1; /* means not-isolated */
	node.geom = snapped_pt ? snapped_pt : pt;
	if (!lwt_be_insertNodes(topo, &node, 1))
	{
		if (snapped_pt)
			lwpoint_free(snapped_pt);
		_lwt_release_edges(oldedge, 1);
		lwcollection_free(split_col);
		PGTOPO_BE_ERROR();
		return -1;
	}
	if (snapped_pt)
		lwpoint_free(snapped_pt);
	if (node.node_id == -1)
	{
		_lwt_release_edges(oldedge, 1);
		lwcollection_free(split_col);
		/* should have been set by backend */
		lwerror(
		    "Backend coding error: "
		    "insertNodes callback did not return node_id");
		return -1;
	}

	/* Delete the old edge */
	seledge.edge_id = edge;
	ret = lwt_be_deleteEdges(topo, &seledge, LWT_COL_EDGE_EDGE_ID);
	if (ret == -1)
	{
		_lwt_release_edges(oldedge, 1);
		lwcollection_free(split_col);
		PGTOPO_BE_ERROR();
		return -1;
	}

	/* Get new edges identifiers */
	newedges[0].edge_id = lwt_be_getNextEdgeId(topo);
	if (newedges[0].edge_id == -1)
	{
		_lwt_release_edges(oldedge, 1);
		lwcollection_free(split_col);
		PGTOPO_BE_ERROR();
		return -1;
	}
	newedges[1].edge_id = lwt_be_getNextEdgeId(topo);
	if (newedges[1].edge_id == -1)
	{
		_lwt_release_edges(oldedge, 1);
		lwcollection_free(split_col);
		PGTOPO_BE_ERROR();
		return -1;
	}

	/* Define the first new edge (to new node) */
	newedges[0].start_node = oldedge->start_node;
	newedges[0].end_node = node.node_id;
	newedges[0].face_left = oldedge->face_left;
	newedges[0].face_right = oldedge->face_right;
	newedges[0].next_left = newedges[1].edge_id;
	if (oldedge->next_right == edge)
		newedges[0].next_right = newedges[0].edge_id;
	else if (oldedge->next_right == -edge)
		newedges[0].next_right = -newedges[1].edge_id;
	else
		newedges[0].next_right = oldedge->next_right;
	newedges[0].geom = lwgeom_as_lwline(oldedge_geom);
	/* lwgeom_split of a line should only return lines ... */
	if (!newedges[0].geom)
	{
		_lwt_release_edges(oldedge, 1);
		lwcollection_free(split_col);
		lwerror("first geometry in lwgeom_split output is not a line");
		return -1;
	}

	/* Define the second new edge (from new node) */
	newedges[1].start_node = node.node_id;
	newedges[1].end_node = oldedge->end_node;
	newedges[1].face_left = oldedge->face_left;
	newedges[1].face_right = oldedge->face_right;
	newedges[1].next_right = -newedges[0].edge_id;
	if (oldedge->next_left == -edge)
		newedges[1].next_left = -newedges[1].edge_id;
	else if (oldedge->next_left == edge)
		newedges[1].next_left = newedges[0].edge_id;
	else
		newedges[1].next_left = oldedge->next_left;
	newedges[1].geom = lwgeom_as_lwline(newedge_geom);
	/* lwgeom_split of a line should only return lines ... */
	if (!newedges[1].geom)
	{
		_lwt_release_edges(oldedge, 1);
		lwcollection_free(split_col);
		lwerror("second geometry in lwgeom_split output is not a line");
		return -1;
	}

	/* Insert both new edges */
	ret = lwt_be_insertEdges(topo, newedges, 2);
	if (ret == -1)
	{
		_lwt_release_edges(oldedge, 1);
		PGTOPO_BE_ERROR();
		return -1;
	}
	else if (ret == 0)
	{
		_lwt_release_edges(oldedge, 1);
		lwcollection_free(split_col);
		lwerror("Insertion of split edge failed (no reason)");
		return -1;
	}

	/* Update all next edge references pointing to old edge id */

	updedge.next_right = newedges[0].edge_id;
	seledge.next_right = edge;
	seledge.start_node = oldedge->start_node;
	ret = lwt_be_updateEdges(topo,
				 &seledge,
				 LWT_COL_EDGE_NEXT_RIGHT | LWT_COL_EDGE_START_NODE,
				 &updedge,
				 LWT_COL_EDGE_NEXT_RIGHT,
				 NULL,
				 0);
	if (ret == -1)
	{
		_lwt_release_edges(oldedge, 1);
		lwcollection_free(split_col);
		PGTOPO_BE_ERROR();
		return -1;
	}

	updedge.next_right = -newedges[1].edge_id;
	seledge.next_right = -edge;
	seledge.start_node = oldedge->end_node;
	ret = lwt_be_updateEdges(topo,
				 &seledge,
				 LWT_COL_EDGE_NEXT_RIGHT | LWT_COL_EDGE_START_NODE,
				 &updedge,
				 LWT_COL_EDGE_NEXT_RIGHT,
				 NULL,
				 0);
	if (ret == -1)
	{
		_lwt_release_edges(oldedge, 1);
		lwcollection_free(split_col);
		PGTOPO_BE_ERROR();
		return -1;
	}

	updedge.next_left = newedges[0].edge_id;
	seledge.next_left = edge;
	seledge.end_node = oldedge->start_node;
	ret = lwt_be_updateEdges(
	    topo, &seledge, LWT_COL_EDGE_NEXT_LEFT | LWT_COL_EDGE_END_NODE, &updedge, LWT_COL_EDGE_NEXT_LEFT, NULL, 0);
	if (ret == -1)
	{
		_lwt_release_edges(oldedge, 1);
		lwcollection_free(split_col);
		PGTOPO_BE_ERROR();
		return -1;
	}

	updedge.next_left = -newedges[1].edge_id;
	seledge.next_left = -edge;
	seledge.end_node = oldedge->end_node;
	ret = lwt_be_updateEdges(
	    topo, &seledge, LWT_COL_EDGE_NEXT_LEFT | LWT_COL_EDGE_END_NODE, &updedge, LWT_COL_EDGE_NEXT_LEFT, NULL, 0);
	if (ret == -1)
	{
		_lwt_release_edges(oldedge, 1);
		lwcollection_release(split_col);
		PGTOPO_BE_ERROR();
		return -1;
	}

	/* Update TopoGeometries composition */
	ret = lwt_be_updateTopoGeomEdgeSplit(topo, oldedge->edge_id, newedges[0].edge_id, newedges[1].edge_id);
	if (!ret)
	{
		_lwt_release_edges(oldedge, 1);
		lwcollection_free(split_col);
		PGTOPO_BE_ERROR();
		return -1;
	}

	_lwt_release_edges(oldedge, 1);
	lwcollection_free(split_col);

	/* return new node id */
	return node.node_id;
}

/* Data structure used by AddEdgeX functions */
typedef struct edgeend_t {
	/* Signed identifier of next clockwise edge (+outgoing,-incoming) */
	LWT_ELEMID nextCW;
	/* Identifier of face between this edgeend and next CW edge */
	LWT_ELEMID cwFace;
	/* Signed identifier of next counterclockwise edge (+outgoing,-incoming) */
	LWT_ELEMID nextCCW;
	/* Identifier of face between this edgeend and next CCW edge */
	LWT_ELEMID ccwFace;
	int was_isolated;
	POINT2D np;  /* node point of edgeend */
	POINT2D myp; /* first point of edgeend geometry distinct from np */
} edgeend;

/* Set the direction of an edgeend, returns 0 on non-finite or collapsed input */
static int
_lwt_EdgeEndSetDirection(edgeend *ee, const POINT2D *node, const POINT2D *p)
{
	if (!isfinite(node->x) || !isfinite(node->y) || !isfinite(p->x) || !isfinite(p->y) ||
	    (node->x == p->x && node->y == p->y))
		return 0;
	ee->np = *node;
	ee->myp = *p;
	return 1;
}

/*
 * Get first distinct vertex from endpoint
 * @param pa the pointarray to seek points in
 * @param ref the point we want to search a distinct one
 * @param from vertex index to start from (will really start from "from"+dir)
 * @param dir  1 to go forward
 *            -1 to go backward
 * @return 1 on success, 0 if edge is collapsed (no distinct points)
 */
static int
_lwt_FirstDistinctVertex2D(const POINTARRAY *pa, const POINT2D *ref, int from, int dir, POINT2D *op)
{
	int i, toofar, inc;
	POINT2D fp;

	if (dir > 0)
	{
		toofar = pa->npoints;
		inc = 1;
	}
	else
	{
		toofar = -1;
		inc = -1;
	}

	LWDEBUGF(2, "first point is index %d", from);
	fp = *ref; /* getPoint2d_p(pa, from, &fp); */
	for (i = from + inc; i != toofar; i += inc)
	{
		LWDEBUGF(2, "testing point %d", i);
		getPoint2d_p(pa, i, op); /* pick next point */
		if (P2D_SAME_STRICT(op, &fp))
			continue; /* equal to startpoint */
		/* this is a good one, neither same of start nor of end point */
		return 1; /* found */
	}

	/* no distinct vertices found */
	return 0;
}

/*
 * Return non-zero on failure (lwerror is invoked in that case)
 * Possible failures:
 *  -1 no two distinct vertices exist
 *  -2 azimuth computation failed
 */
static int
_lwt_InitEdgeEndByLine(edgeend *fee, edgeend *lee, LWLINE *edge, POINT2D *fp, POINT2D *lp)
{
	POINTARRAY *pa = edge->points;
	POINT2D pt;

	fee->nextCW = fee->nextCCW = lee->nextCW = lee->nextCCW = 0;
	fee->cwFace = fee->ccwFace = lee->cwFace = lee->ccwFace = -1;

	/* Compute azimuth of first edge end */
	LWDEBUG(1, "computing azimuth of first edge end");
	if (!_lwt_FirstDistinctVertex2D(pa, fp, 0, 1, &pt))
	{
		lwerror("Invalid edge (no two distinct vertices exist)");
		return -1;
	}
	if (!_lwt_EdgeEndSetDirection(fee, fp, &pt))
	{
		lwerror("error computing azimuth of first edgeend [%.15g %.15g,%.15g %.15g]", fp->x, fp->y, pt.x, pt.y);
		return -2;
	}
	LWDEBUGF(1, "direction of first edge end is [%.15g %.15g,%.15g %.15g]", fp->x, fp->y, pt.x, pt.y);

	/* Compute direction of second edge end */
	LWDEBUG(1, "computing direction of second edge end");
	if (!_lwt_FirstDistinctVertex2D(pa, lp, pa->npoints - 1, -1, &pt))
	{
		lwerror("Invalid edge (no two distinct vertices exist)");
		return -1;
	}
	if (!_lwt_EdgeEndSetDirection(lee, lp, &pt))
	{
		lwerror("error computing azimuth of last edgeend [%.15g %.15g,%.15g %.15g]", lp->x, lp->y, pt.x, pt.y);
		return -2;
	}
	LWDEBUGF(1, "direction of last edge end is [%.15g %.15g,%.15g %.15g]", lp->x, lp->y, pt.x, pt.y);

	return 0;
}

/*
 * Position of edge end p around a node going clockwise from the reference
 * edge end of data: 0 for the ends following it or sharing its direction,
 * 1 for the ends preceding it.
 */
static int
_lwt_EdgeEndGroup(const edgeend *data, const POINT2D *p)
{
	int cmp = lwt_edgeEnd_compareDirection(&data->np, &data->myp, p);
	return cmp > 0 ? 1 : 0;
}

/*
 * Compare two edge ends by their clockwise distance from the reference
 * edge end of data, exactly.
 */
static int
_lwt_EdgeEndCompareFrom(const edgeend *data, const POINT2D *a, LWT_ELEMID asid, const POINT2D *b, LWT_ELEMID bsid)
{
	int ga = _lwt_EdgeEndGroup(data, a);
	int gb = _lwt_EdgeEndGroup(data, b);
	int cmp;
	if (ga != gb)
		return ga < gb ? -1 : 1;
	cmp = lwt_edgeEnd_compareDirection(&data->np, a, b);
	if (cmp)
		return cmp;
	return asid < bsid ? -1 : asid > bsid ? 1 : 0;
}

/*
 * Find the first edges encountered going clockwise and counterclockwise
 * around a node, starting from the given edge end, and take
 * note of the face on both sides.
 *
 * Edge ends are ordered by the exact direction of their first segment
 * (lwt_edgeEnd_compareDirection), and edge ends sharing a direction by
 * signed edge id, as ValidateTopology does.  Comparing rounded azimuths
 * linked nearly parallel edge ends in an order that disagreed with their
 * geometry, so faces derived from the geometry ended up inconsistent with
 * the edge links.
 *
 * @param topo the topology to load edges from
 * @param node the identifier of the node to analyze
 * @param data input (np, myp) / output (nextCW, nextCCW) parameter
 * @param other edgeend, if also incident to given node (closed edge).
 * @param myedge_id identifier of the edge id that data belongs to
 * @return number of incident edges found
 *
 */
static int
_lwt_FindAdjacentEdges_skip(LWT_TOPOLOGY *topo,
			    LWT_ELEMID node,
			    edgeend *data,
			    edgeend *other,
			    LWT_ELEMID myedge_id,
			    const LWT_ELEMID *skip_sids,
			    size_t n_skip)
{
	LWT_ISO_EDGE *edges;
	uint64_t numedges = 1;
	uint64_t i;
	bool found = false;
	POINT2D cwp, ccwp;
	LWT_ELEMID cwsid = 0, ccwsid = 0;

	data->nextCW = data->nextCCW = 0;
	data->cwFace = data->ccwFace = -1;

	if (other)
	{
		/* The other end of a closed edge: nextCW/nextCCW 0 stand for it */
		cwp = ccwp = other->myp;
		cwsid = ccwsid = 0;
		found = true;
		LWDEBUGF(1,
			 "Other edge end has cwFace=%" LWTFMT_ELEMID " and ccwFace=%" LWTFMT_ELEMID,
			 other->cwFace,
			 other->ccwFace);
	}

	LWDEBUGF(1,
		 "Looking for edges incident to node %" LWTFMT_ELEMID " and adjacent to [%.15g %.15g,%.15g %.15g]",
		 node,
		 data->np.x,
		 data->np.y,
		 data->myp.x,
		 data->myp.y);

	/* Get incident edges */
	edges = lwt_be_getEdgeByNode(topo, &node, &numedges, LWT_COL_EDGE_ALL);
	if (numedges == UINT64_MAX)
	{
		PGTOPO_BE_ERROR();
		return 0;
	}

	LWDEBUGF(1, "getEdgeByNode returned %" PRIu64 " edges", numedges);

	/* For each incident edge-end (1 or 2): */
	for (i = 0; i < numedges; ++i)
	{
		LWT_ISO_EDGE *edge;
		LWGEOM *g;
		LWGEOM *cleangeom;
		POINT2D p1, p2;
		POINTARRAY *pa;

		edge = &(edges[i]);

		if (edge->edge_id == myedge_id)
			continue;

		g = lwline_as_lwgeom(edge->geom);
		/* NOTE: remove_repeated_points call could be replaced by
		 * some other mean to pick two distinct points for endpoints */
		cleangeom = lwgeom_remove_repeated_points(g, 0);
		pa = lwgeom_as_lwline(cleangeom)->points;

		if (pa->npoints < 2)
		{
			LWT_ELEMID id = edge->edge_id;
			_lwt_release_edges(edges, numedges);
			lwgeom_free(cleangeom);
			lwerror("corrupted topology: edge %" LWTFMT_ELEMID " does not have two distinct points", id);
			return -1;
		}

		for (int outgoing = 1; outgoing >= 0; --outgoing)
		{
			LWT_ELEMID sid;
			if (outgoing ? edge->start_node != node : edge->end_node != node)
				continue;
			if (outgoing)
			{
				getPoint2d_p(pa, 0, &p1);
				p2 = p1;
				if (!_lwt_FirstDistinctVertex2D(pa, &p1, 0, 1, &p2))
				{
					LWT_ELEMID id = edge->edge_id;
					_lwt_release_edges(edges, numedges);
					lwgeom_free(cleangeom);
					lwerror("Edge %" LWTFMT_ELEMID
						" has no distinct vertices: [%.15g %.15g,%.15g %.15g]: ",
						id,
						p1.x,
						p1.y,
						p2.x,
						p2.y);
					return -1;
				}
				sid = edge->edge_id;
			}
			else
			{
				getPoint2d_p(pa, pa->npoints - 1, &p1);
				p2 = p1;
				if (!_lwt_FirstDistinctVertex2D(pa, &p1, pa->npoints - 1, -1, &p2))
				{
					LWT_ELEMID id = edge->edge_id;
					_lwt_release_edges(edges, numedges);
					lwgeom_free(cleangeom);
					lwerror("Edge %" LWTFMT_ELEMID
						" has no distinct vertices: [%.15g %.15g,%.15g %.15g]: ",
						id,
						p1.x,
						p1.y,
						p2.x,
						p2.y);
					return -1;
				}
				sid = -edge->edge_id;
			}
			if (n_skip && skip_sids)
			{
				bool skip_end = false;
				for (size_t s = 0; s < n_skip; ++s)
				{
					if (skip_sids[s] == sid)
					{
						skip_end = true;
						break;
					}
				}
				if (skip_end)
					continue;
			}
			LWDEBUGF(1,
				 "edge end %" LWTFMT_ELEMID " on node %" LWTFMT_ELEMID " is [%.15g %.15g,%.15g %.15g]",
				 sid,
				 node,
				 p1.x,
				 p1.y,
				 p2.x,
				 p2.y);

			/* Faces on the clockwise and counterclockwise side of this end */
			LWT_ELEMID cwSideFace = outgoing ? edge->face_left : edge->face_right;
			LWT_ELEMID ccwSideFace = outgoing ? edge->face_right : edge->face_left;

			if (!found || _lwt_EdgeEndCompareFrom(data, &p2, sid, &cwp, cwsid) < 0)
			{
				data->nextCW = sid;
				data->cwFace = cwSideFace;
				cwp = p2;
				cwsid = sid;
			}
			if (!found || _lwt_EdgeEndCompareFrom(data, &p2, sid, &ccwp, ccwsid) > 0)
			{
				data->nextCCW = sid;
				data->ccwFace = ccwSideFace;
				ccwp = p2;
				ccwsid = sid;
			}
			found = true;
		}

		lwgeom_free(cleangeom);
	}
	if (numedges)
		_lwt_release_edges(edges, numedges);

	LWDEBUGF(1,
		 "edges adjacent to [%.15g %.15g,%.15g %.15g]"
		 " (incident to node %" LWTFMT_ELEMID
		 ")"
		 ": CW:%" LWTFMT_ELEMID " CCW:%" LWTFMT_ELEMID,
		 data->np.x,
		 data->np.y,
		 data->myp.x,
		 data->myp.y,
		 node,
		 data->nextCW,
		 data->nextCCW);

	if (myedge_id < 1 && numedges && data->cwFace != data->ccwFace)
	{
		if (data->cwFace != -1 && data->ccwFace != -1)
		{
			lwerror("Corrupted topology: adjacent edges %" LWTFMT_ELEMID " and %" LWTFMT_ELEMID
				" bind different face (%" LWTFMT_ELEMID " and %" LWTFMT_ELEMID ")",
				data->nextCW,
				data->nextCCW,
				data->cwFace,
				data->ccwFace);
			return -1;
		}
	}

	/* Return number of incident edges found */
	return numedges;
}

static int
_lwt_FindAdjacentEdges(LWT_TOPOLOGY *topo, LWT_ELEMID node, edgeend *data, edgeend *other, LWT_ELEMID myedge_id)
{
	return _lwt_FindAdjacentEdges_skip(topo, node, data, other, myedge_id, NULL, 0);
}

/*
 * Get a point internal to the line and write it into the "ip"
 * parameter
 *
 * return 0 on failure (line is empty or collapsed), 1 otherwise
 */
static int
_lwt_GetInteriorEdgePoint(const LWLINE *edge, POINT2D *ip)
{
	uint32_t i;
	POINT2D fp, lp, tp;
	POINTARRAY *pa = edge->points;

	if (pa->npoints < 2)
		return 0; /* empty or structurally collapsed */

	getPoint2d_p(pa, 0, &fp);               /* save first point */
	getPoint2d_p(pa, pa->npoints - 1, &lp); /* save last point */
	for (i = 1; i < pa->npoints - 1; ++i)
	{
		getPoint2d_p(pa, i, &tp); /* pick next point */
		if (P2D_SAME_STRICT(&tp, &fp))
			continue; /* equal to startpoint */
		if (P2D_SAME_STRICT(&tp, &lp))
			continue; /* equal to endpoint */
		/* this is a good one, neither same of start nor of end point */
		*ip = tp;
		return 1; /* found */
	}

	/* no distinct vertex found */

	/* interpolate if start point != end point */

	if (P2D_SAME_STRICT(&fp, &lp))
		return 0; /* no distinct points in edge */

	ip->x = fp.x + ((lp.x - fp.x) * 0.5);
	ip->y = fp.y + ((lp.y - fp.y) * 0.5);

	return 1;
}

typedef struct {
	mpf_t sum;
	mpf_t tmp;
	mpf_t x0;
	mpf_t x;
	mpf_t dy;
	const POINT2D *p1;
	const POINT2D *p2;
	uint64_t count;
	bool initialized;
} LWT_ORIENT_ACC;

static void
_lwt_orient_acc_init(LWT_ORIENT_ACC *acc)
{
	acc->p1 = NULL;
	acc->p2 = NULL;
	acc->count = 0;
	acc->initialized = false;
}

static void
_lwt_orient_acc_clear(LWT_ORIENT_ACC *acc)
{
	if (!acc->initialized)
		return;
	mpf_clear(acc->dy);
	mpf_clear(acc->x);
	mpf_clear(acc->x0);
	mpf_clear(acc->tmp);
	mpf_clear(acc->sum);
	acc->initialized = false;
}

static inline bool
_lwt_orient_acc_push(LWT_ORIENT_ACC *acc, const POINT2D *pt)
{
	if (!isfinite(pt->x) || !isfinite(pt->y))
		return false;

	if (acc->count == 0)
	{
		acc->p1 = pt;
		acc->count = 1;
		return true;
	}
	if (acc->count == 1)
	{
		acc->p2 = pt;
		acc->count = 2;
		return true;
	}

	if (!acc->initialized)
	{
		mpf_init2(acc->sum, 64);
		mpf_init2(acc->tmp, 64);
		mpf_init2(acc->x0, 64);
		mpf_init2(acc->x, 64);
		mpf_init2(acc->dy, 64);
		mpf_set_d(acc->sum, 0.0);
		mpf_set_d(acc->x0, acc->p1->x);
		acc->initialized = true;
	}

	mpf_set_d(acc->x, acc->p2->x);
	mpf_sub(acc->x, acc->x, acc->x0);
	mpf_set_d(acc->dy, acc->p1->y);
	mpf_set_d(acc->tmp, pt->y);
	mpf_sub(acc->dy, acc->dy, acc->tmp);
	mpf_mul(acc->tmp, acc->x, acc->dy);
	mpf_add(acc->sum, acc->sum, acc->tmp);
	acc->p1 = acc->p2;
	acc->p2 = pt;
	acc->count++;
	return true;
}

static int
_lwt_orient_acc_finish(const LWT_ORIENT_ACC *acc)
{
	int cmp;

	if (acc->count < 3)
		return 0;

	cmp = mpf_cmp_ui(acc->sum, 0);
	if (cmp < 0)
		return 1;
	if (cmp > 0)
		return -1;
	return 0;
}

/*
 * Return ring orientation:
 *   1 if CCW (strictly positive signed area)
 *  -1 if CW (strictly negative signed area)
 *   0 if zero signed area (degenerate/collapsed ring)
 */
static int
_lwt_TopoRingOrientation(const POINTARRAY *pa)
{
	LWT_ORIENT_ACC acc;
	int orient;

	if (!pa || pa->npoints < 3)
		return 0;

	_lwt_orient_acc_init(&acc);
	for (uint32_t i = 0; i < pa->npoints; i++)
	{
		if (!_lwt_orient_acc_push(&acc, getPoint2d_cp(pa, i)))
		{
			_lwt_orient_acc_clear(&acc);
			return ptarray_isccw(pa) ? 1 : -1;
		}
	}

	orient = _lwt_orient_acc_finish(&acc);
	_lwt_orient_acc_clear(&acc);
	return orient;
}

int
lwt_IsTopoRingCCW(const POINTARRAY *pa)
{ return _lwt_TopoRingOrientation(pa) > 0; }

/*
 * @param isccw will be set to 1 if the ring is CounterClockwise, 0 otherwise
 * @param ringbox if not null will be set to the bounding box of the ring
 *
 */
static POINTARRAY *
_lwt_BuildRingPointArray(LWT_TOPOLOGY *topo,
			 LWT_ELEMID *signed_edge_ids,
			 uint64_t num_signed_edge_ids,
			 LWT_ELEMID replace_edge_id,
			 LWLINE *replace_edge,
			 int *isccw,
			 GBOX *ringbox)
{
	LWT_ELEMID *edge_ids;
	uint64_t numedges, j, i;
	LWT_ISO_EDGE *ring_edges;
	POINTARRAY *full_ring_pa = NULL;

	/* Construct a polygon using edges of the ring */
	numedges = 0;
	edge_ids = lwalloc(sizeof(LWT_ELEMID) * num_signed_edge_ids);
	for (i = 0; i < num_signed_edge_ids; ++i)
	{
		LWT_ELEMID absid = llabs(signed_edge_ids[i]);
		int found = 0;
		/* Do not add the same edge twice */
		for (j = 0; j < numedges; ++j)
		{
			if (edge_ids[j] == absid)
			{
				found = 1;
				break;
			}
		}
		if (!found)
		{
			edge_ids[numedges++] = absid;
		}
	}
	i = numedges;
	ring_edges = lwt_be_getEdgeById(topo, edge_ids, &i, LWT_COL_EDGE_EDGE_ID | LWT_COL_EDGE_GEOM);
	lwfree(edge_ids);
	if (i == UINT64_MAX)
	{
		PGTOPO_BE_ERROR();
		return NULL;
	}
	else if (i != numedges)
	{
		_lwt_release_edges(ring_edges, i);
		lwerror("Unexpected error: %" LWTFMT_ELEMID " edges found when expecting %" PRIu64, i, numedges);
		return NULL;
	}

	/* Compute BBOX */
	if (ringbox)
	{
		for (i = 0; i < numedges; ++i)
		{
			GBOX edgebox;
			const POINTARRAY *pa = (replace_edge && ring_edges[i].edge_id == replace_edge_id)
						   ? replace_edge->points
						   : ring_edges[i].geom->points;
			if (LW_SUCCESS != ptarray_calculate_gbox_cartesian(pa, &edgebox))
			{
				_lwt_release_edges(ring_edges, numedges);
				lwerror("Could not calculate bounding box of edge %" LWTFMT_ELEMID,
					ring_edges[i].edge_id);
				return NULL;
			}
			if (0 == i)
				gbox_duplicate(&edgebox, ringbox);
			else
				gbox_merge(&edgebox, ringbox);
		}
	}

	/* Build the ring using the already fetched edges. Sorting lets the shared
	 * point-array builder find each edge without another backend query.
	 */
	qsort(ring_edges, numedges, sizeof(LWT_ISO_EDGE), _lwt_compare_edge_id);
	LWT_ISO_EDGE *replaced_slot = NULL;
	LWLINE *orig_replaced_geom = NULL;
	int ring_isccw = 0;
	if (replace_edge)
	{
		replaced_slot = (LWT_ISO_EDGE *)_lwt_find_edge_by_id(ring_edges, numedges, replace_edge_id);
		if (replaced_slot)
		{
			orig_replaced_geom = replaced_slot->geom;
			replaced_slot->geom = replace_edge;
		}
	}
	LWT_RING_EDGE_IDS ring = {signed_edge_ids, num_signed_edge_ids};
	full_ring_pa = _lwt_make_ring_pointarray(&ring, ring_edges, numedges, &ring_isccw);
	if (replaced_slot)
		replaced_slot->geom = orig_replaced_geom;
	_lwt_release_edges(ring_edges, numedges);
	if (!full_ring_pa)
	{
		lwerror("Corrupted topology: ring of edge %" LWTFMT_ELEMID " could not be assembled",
			signed_edge_ids[0]);
		return NULL;
	}
	if (isccw)
		*isccw = ring_isccw;

	return full_ring_pa;
}

static LWPOLY *
_lwt_MakeRingShell(LWT_TOPOLOGY *topo,
		   LWT_ELEMID *signed_edge_ids,
		   uint64_t num_signed_edge_ids,
		   int *isccw,
		   GBOX *ringbox)
{
	POINTARRAY *full_ring_pa =
	    _lwt_BuildRingPointArray(topo, signed_edge_ids, num_signed_edge_ids, 0, NULL, isccw, ringbox);
	if (!full_ring_pa)
	{
		return NULL;
	}
	POINTARRAY **points = lwalloc(sizeof(POINTARRAY *));
	if (!points)
	{
		ptarray_free(full_ring_pa);
		lwerror("Could not allocate ring shell rings array");
		return NULL;
	}
	points[0] = full_ring_pa;

	/* NOTE: the ring may very well have collapsed components,
	 *       which would make it topologically invalid
	 */
	LWPOLY *shell = lwpoly_construct(0, 0, 1, points);

	return shell;
}

static int
_lwt_RingWindingWithReplacement(LWT_TOPOLOGY *topo,
				LWT_ELEMID replace_edge_id,
				LWLINE *replace_edge,
				LWT_ELEMID *signed_edge_ids,
				uint64_t num_signed_edge_ids,
				int *isccw)
{
	POINTARRAY *full_ring_pa =
	    _lwt_BuildRingPointArray(topo, signed_edge_ids, num_signed_edge_ids, replace_edge_id, replace_edge, isccw, NULL);
	if (!full_ring_pa)
		return -1;

	ptarray_free(full_ring_pa);
	return 0;
}

static int
_lwt_FindEdgeAdjacentEnds(LWT_TOPOLOGY *topo,
			  LWT_ELEMID start_node,
			  LWT_ELEMID end_node,
			  int isclosed,
			  LWT_ELEMID edge_id,
			  LWLINE *edge,
			  POINT2D *p1,
			  POINT2D *p2,
			  edgeend *span,
			  edgeend *epan)
{
	edgeend *other_span = isclosed ? epan : NULL;
	edgeend *other_epan = isclosed ? span : NULL;

	if (_lwt_InitEdgeEndByLine(span, epan, edge, p1, p2))
		return -1;
	if (_lwt_FindAdjacentEdges(topo, start_node, span, other_span, edge_id) < 0)
		return -1;
	if (_lwt_FindAdjacentEdges(topo, end_node, epan, other_epan, edge_id) < 0)
		return -1;
	return 0;
}

static int
_lwt_EdgeMoveWillChangeAdjacentEdges(LWT_TOPOLOGY *topo,
				     LWT_ELEMID edge_id,
				     LWT_ELEMID start_node,
				     LWT_ELEMID end_node,
				     LWT_ELEMID face_left,
				     LWT_ELEMID face_right,
				     LWLINE *oldedge,
				     LWLINE *newedge)
{
	POINT2D p1, p2, pt;
	int isclosed = start_node == end_node;
	edgeend span_pre, epan_pre;
	edgeend span_post, epan_post;

	getPoint2d_p(oldedge->points, 0, &p1);
	getPoint2d_p(oldedge->points, oldedge->points->npoints - 1, &p2);

	if (!_lwt_FirstDistinctVertex2D(newedge->points, &p1, 0, 1, &pt) ||
	    !_lwt_FirstDistinctVertex2D(newedge->points, &p2, newedge->points->npoints - 1, -1, &pt))
		return 1;

	if (isclosed)
	{
		if (!_lwt_GetInteriorEdgePoint(newedge, &pt))
			return 1;
		if (ptarray_isccw(oldedge->points) != ptarray_isccw(newedge->points))
			return 1;
	}

	if (_lwt_FindEdgeAdjacentEnds(
		topo, start_node, end_node, isclosed, edge_id, oldedge, &p1, &p2, &span_pre, &epan_pre) < 0)
		return -1;

	if (!isclosed && face_left != face_right && span_pre.nextCW == span_pre.nextCCW &&
	    epan_pre.nextCW == epan_pre.nextCCW)
	{
		uint64_t num_signed_edge_ids;
		LWT_ELEMID *signed_edge_ids;
		int old_isccw;
		int new_isccw;

		signed_edge_ids = lwt_be_getRingEdges(topo, edge_id, &num_signed_edge_ids, 0);
		if (!signed_edge_ids)
		{
			PGTOPO_BE_ERROR();
			return -1;
		}

		if (_lwt_RingWindingWithReplacement(
			topo, edge_id, oldedge, signed_edge_ids, num_signed_edge_ids, &old_isccw) < 0 ||
		    _lwt_RingWindingWithReplacement(
			topo, edge_id, newedge, signed_edge_ids, num_signed_edge_ids, &new_isccw) < 0)
		{
			lwfree(signed_edge_ids);
			return -1;
		}
		lwfree(signed_edge_ids);

		if (old_isccw != new_isccw)
			return 1;
	}

	if (_lwt_FindEdgeAdjacentEnds(
		topo, start_node, end_node, isclosed, edge_id, newedge, &p1, &p2, &span_post, &epan_post) < 0)
		return -1;

	if (span_pre.nextCW != span_post.nextCW || span_pre.nextCCW != span_post.nextCCW ||
	    epan_pre.nextCW != epan_post.nextCW || epan_pre.nextCCW != epan_post.nextCCW)
		return 1;

	return 0;
}

/*
 * Add a split face by walking on the edge side.
 *
 * @param topo the topology to act upon
 * @param sedge edge id and walking side and direction
 *              (forward,left:positive backward,right:negative)
 * @param face the face in which the edge identifier is known to be
 * @param mbr_only do not create a new face but update MBR of the current
 *
 * @return:
 *    -1: if mbr_only was requested
 *     0: if the edge does not form a ring
 *    -1: if it is impossible to create a face on the requested side
 *        ( new face on the side is the universe )
 *    -2: error
 *   >0 : id of newly added face
 */
#define LWT_RING_EDGE_STACK_CAP 32
#define LWT_RING_EDGE_FWD 0x1
#define LWT_RING_EDGE_BWD 0x2

typedef struct {
	uint64_t edge_id;
	uint8_t mask;
} LWT_RING_EDGE_SLOT;

typedef struct {
	LWT_RING_EDGE_SLOT stack_slots[LWT_RING_EDGE_STACK_CAP];
	LWT_RING_EDGE_SLOT *slots;
	uint64_t capacity;
} LWT_RING_EDGE_INDEX;

/*
 * Index signed ring edge IDs into an open-addressed hash table mapping
 * |edge_id| -> orientation bitmask (bit 0 = forward, bit 1 = backward).
 */
static void
_lwt_RingEdgeIndexInit(LWT_RING_EDGE_INDEX *idx, const LWT_ELEMID *signed_edges, uint64_t num_edges)
{
	uint64_t cap = LWT_RING_EDGE_STACK_CAP;

	if (!num_edges)
	{
		idx->slots = NULL;
		idx->capacity = 0;
		return;
	}

	while (cap / 2 < num_edges && cap <= (UINT64_C(1) << 62))
		cap <<= 1;

	if (cap <= LWT_RING_EDGE_STACK_CAP)
		idx->slots = idx->stack_slots;
	else
		idx->slots = lwalloc(sizeof(LWT_RING_EDGE_SLOT) * cap);

	memset(idx->slots, 0, sizeof(LWT_RING_EDGE_SLOT) * cap);
	idx->capacity = cap;

	for (uint64_t k = 0; k < num_edges; ++k)
	{
		LWT_ELEMID seid = signed_edges[k];
		uint64_t key;
		uint8_t bit;
		uint64_t pos;

		if (!seid)
			continue;
		key = seid > 0 ? (uint64_t)seid : (uint64_t)0 - (uint64_t)seid;
		bit = seid > 0 ? LWT_RING_EDGE_FWD : LWT_RING_EDGE_BWD;
		pos = _lwt_hash_u64(key) & (cap - 1);
		while (idx->slots[pos].edge_id && idx->slots[pos].edge_id != key)
			pos = (pos + 1) & (cap - 1);
		idx->slots[pos].edge_id = key;
		idx->slots[pos].mask |= bit;
	}
}

static inline uint8_t
_lwt_RingEdgeIndexLookup(const LWT_RING_EDGE_INDEX *idx, LWT_ELEMID edge_id)
{
	uint64_t key;
	uint64_t pos;

	if (edge_id <= 0 || !idx->slots)
		return 0;

	key = (uint64_t)edge_id;
	pos = _lwt_hash_u64(key) & (idx->capacity - 1);
	while (idx->slots[pos].edge_id)
	{
		if (idx->slots[pos].edge_id == key)
			return idx->slots[pos].mask;
		pos = (pos + 1) & (idx->capacity - 1);
	}
	return 0;
}

static void
_lwt_RingEdgeIndexFree(LWT_RING_EDGE_INDEX *idx)
{
	if (idx->slots && idx->slots != idx->stack_slots)
		lwfree(idx->slots);
	idx->slots = NULL;
	idx->capacity = 0;
}

/*
 * Add a split face using a pre-walked ring (and optional equal-length
 * opposite ring for tie-breaking toward CCW).
 * Caller retains ownership of signed_edge_ids and alt_signed_edge_ids.
 */
static LWT_ELEMID
_lwt_AddFaceSplitWithRing(LWT_TOPOLOGY *topo,
			  LWT_ELEMID sedge,
			  LWT_ELEMID face,
			  int mbr_only,
			  LWT_ELEMID *signed_edge_ids,
			  uint64_t num_signed_edge_ids,
			  LWT_ELEMID *alt_signed_edge_ids,
			  LWT_ELEMID *out_used_sedge,
			  int *skip_other_mbr)
{
	uint64_t numfaceedges, i;
	int newface_outside;
	LWT_ISO_EDGE *edges;
	LWT_ELEMID *active_edges = signed_edge_ids;
	LWT_ELEMID active_sedge = sedge;

	if (skip_other_mbr)
		*skip_other_mbr = 0;
	if (out_used_sedge)
		*out_used_sedge = sedge;

	/* You can't get to the other side of an edge forming a ring */
	for (i = 0; i < num_signed_edge_ids; ++i)
	{
		if (active_edges[i] == -active_sedge)
		{
			/* No split here */
			LWDEBUG(1, "not a ring");
			return 0;
		}
	}

	LWDEBUGF(1, "Edge %" LWTFMT_ELEMID " split face %" LWTFMT_ELEMID " (mbr_only:%d)", active_sedge, face, mbr_only);

	/*
	 * Construct a polygon using edges of the ring
	 *
	 * NOTE: this possibly includes dangling edges
	 *
	 */
	int isccw = 0;
	GBOX ringbox;
	LWPOLY *shell = _lwt_MakeRingShell(topo, active_edges, num_signed_edge_ids, &isccw, &ringbox);
	if (!shell)
	{
		/* ring_edges should be NULL */
		lwerror("Could not create ring shell: %s", lwt_be_lastErrorMessage(topo->be_iface));
		return -2;
	}
	LWDEBUGF(1, "Ring of edge %" LWTFMT_ELEMID " is %sclockwise", active_sedge, isccw ? "counter" : "");

	/* If both sides of a universe split have equal ring length and this side is
	 * CW, switch to the opposite CCW side before creating any face.
	 */
	if (!mbr_only && face == 0 && !isccw && alt_signed_edge_ids)
	{
		int alt_isccw = 0;
		GBOX alt_ringbox;
		LWPOLY *alt_shell =
		    _lwt_MakeRingShell(topo, alt_signed_edge_ids, num_signed_edge_ids, &alt_isccw, &alt_ringbox);
		if (!alt_shell)
		{
			lwpoly_free(shell);
			lwerror("Could not create ring shell: %s", lwt_be_lastErrorMessage(topo->be_iface));
			return -2;
		}
		if (alt_isccw)
		{
			lwpoly_free(shell);
			shell = alt_shell;
			isccw = alt_isccw;
			ringbox = alt_ringbox;
			active_sedge = -active_sedge;
			active_edges = alt_signed_edge_ids;
			if (out_used_sedge)
				*out_used_sedge = active_sedge;
		}
		else
		{
			lwpoly_free(alt_shell);
		}
	}

	const GBOX *shellbox = &ringbox;
	const POINTARRAY *pa = shell->rings[0];

	if (face == 0)
	{
		/* Edge split the universe face */
		if (!isccw)
		{
			lwpoly_free(shell);
			/* Face on the left side of this ring is the universe face.
			 * Next call (for the other side) should create the split face
			 */
			LWDEBUG(1,
				"The left face of this clockwise ring is the universe, "
				"won't create a new face there");
			return -1;
		}
	}

	if (mbr_only && face != 0)
	{
		if (isccw)
		{
			{
				LWT_ISO_FACE updface;
				updface.face_id = face;
				updface.mbr = (GBOX *)shellbox; /* const cast, we won't free it, later */
				int ret = lwt_be_updateFacesById(topo, &updface, 1);
				if (ret == -1)
				{
					lwpoly_free(shell); /* NOTE: owns shellbox above */
					PGTOPO_BE_ERROR();
					return -2;
				}
				if (ret != 1)
				{
					lwpoly_free(shell); /* NOTE: owns shellbox above */
					lwerror("Unexpected error: %d faces found when expecting 1", ret);
					return -2;
				}
			}
		}
		lwpoly_free(shell); /* NOTE: owns shellbox above */
		return -1;          /* mbr only was requested */
	}

	LWT_ISO_FACE *oldface = NULL;
	LWT_ISO_FACE newface;
	newface.face_id = -1;
	if (face != 0 && (!isccw || skip_other_mbr != NULL))
	{
		/* Fetch oldface MBR either because newface is on the outside (!isccw)
		 * or to check whether the new interior face's bbox is strictly inside
		 * oldface->mbr so the remaining ring's mbr_only walk can be skipped.
		 */
		uint64_t nfaces = 1;
		oldface = lwt_be_getFaceById(
		    topo, &face, &nfaces, !isccw ? LWT_COL_FACE_ALL : LWT_COL_FACE_MBR);
		if (nfaces == UINT64_MAX)
		{
			lwpoly_free(shell); /* NOTE: owns shellbox */
			PGTOPO_BE_ERROR();
			return -2;
		}
		if (nfaces != 1)
		{
			lwpoly_free(shell); /* NOTE: owns shellbox */
			lwerror("Unexpected error: %" PRIu64 " faces found when expecting 1", nfaces);
			return -2;
		}
		if (!isccw)
		{
			newface.mbr = oldface->mbr;
		}
		else
		{
			if (oldface->mbr &&
			    ringbox.xmin > oldface->mbr->xmin && ringbox.xmax < oldface->mbr->xmax &&
			    ringbox.ymin > oldface->mbr->ymin && ringbox.ymax < oldface->mbr->ymax)
			{
				*skip_other_mbr = 1;
			}
			_lwt_release_faces(oldface, 1);
			oldface = NULL;
			newface.mbr = (GBOX *)shellbox;
		}
	}
	else
	{
		newface.mbr = (GBOX *)shellbox; /* const cast, we won't free it, later */
	}

	/* Insert the new face */
	int ret = lwt_be_insertFaces(topo, &newface, 1);
	if (ret == -1)
	{
		if (oldface)
			_lwt_release_faces(oldface, 1);
		lwpoly_free(shell); /* NOTE: owns shellbox */
		PGTOPO_BE_ERROR();
		return -2;
	}
	if (ret != 1)
	{
		if (oldface)
			_lwt_release_faces(oldface, 1);
		lwpoly_free(shell); /* NOTE: owns shellbox */
		lwerror("Unexpected error: %d faces inserted when expecting 1", ret);
		return -2;
	}
	if (oldface)
	{
		newface.mbr = NULL; /* it is a reference to oldface mbr... */
		_lwt_release_faces(oldface, 1);
	}

	/* Update side location of new face edges */

	/* We want the new face to be on the left, if possible */
	if (face != 0 && !isccw)
	{ /* ring is clockwise in a real face */
		/* face shrunk, must update all non-contained edges and nodes */
		LWDEBUG(1, "New face is on the outside of the ring, updating rings in former shell");
		newface_outside = 1;
		/* newface is outside */
	}
	else
	{
		LWDEBUG(1, "New face is on the inside of the ring, updating forward edges in new ring");
		newface_outside = 0;
		/* newface is inside */
	}

	/* Update edges bounding the old face */
	/* (1) fetch all edges where left_face or right_face is = oldface */
	int fields = LWT_COL_EDGE_EDGE_ID | LWT_COL_EDGE_FACE_LEFT | LWT_COL_EDGE_FACE_RIGHT | LWT_COL_EDGE_GEOM;
	numfaceedges = 1;
	edges = lwt_be_getEdgeByFace(topo, &face, &numfaceedges, fields, newface.mbr);
	if (numfaceedges == UINT64_MAX)
	{
		lwpoly_free(shell);
		PGTOPO_BE_ERROR();
		return -2;
	}
	LWDEBUGF(1,
		 "_lwt_AddFaceSplit: lwt_be_getEdgeByFace(%" LWTFMT_ELEMID ") returned %" PRIu64 " edges",
		 face,
		 numfaceedges);

	if (numfaceedges)
	{
		LWT_RING_EDGE_INDEX ring_index;

		_lwt_RingEdgeIndexInit(&ring_index, active_edges, num_signed_edge_ids);
		/* A dangling edge can be traversed in both directions by the ring.
		 * Record which sides move, then write each edge only once. */
		uint8_t *sides = lwalloc0(numfaceedges * sizeof(*sides));

		/* (2) loop over the results and: */
		for (i = 0; i < numfaceedges; ++i)
		{
			LWT_ISO_EDGE *e = &(edges[i]);
			uint8_t ring_mask;
			int contains;
			POINT2D ep;

			/* On the boundary, the direction of traversal determines the side. */
			ring_mask = _lwt_RingEdgeIndexLookup(&ring_index, e->edge_id);
			if (ring_mask)
			{
				sides[i] = ring_mask;
				continue;
			}

			/* Check if the edge is inside the new face */

			if (!getPoint2d_p(e->geom->points, 0, &ep))
			{
				LWT_ELEMID edge_id = e->edge_id;
				_lwt_RingEdgeIndexFree(&ring_index);
				lwpoly_free(shell);
				lwfree(sides);
				_lwt_release_edges(edges, numfaceedges);
				lwerror("Edge %" LWTFMT_ELEMID " is empty", edge_id);
				return -2;
			}

			contains = gbox_contains_point2d(shellbox, &ep) == LW_TRUE ? LW_INSIDE : LW_OUTSIDE;
			contains = contains == LW_INSIDE ? ptarray_contains_point(pa, &ep) : contains;

			LWDEBUGF(1,
				 "Edge %" LWTFMT_ELEMID " first point %s new ring",
				 e->edge_id,
				 (contains == LW_INSIDE    ? "inside"
				  : contains == LW_OUTSIDE ? "outside"
							   : "on boundary of"));

			/* (2.2) skip edges (NOT, if newface_outside) contained in ring */
			if (newface_outside)
			{
				if (contains != LW_OUTSIDE)
				{
					LWDEBUGF(1,
						 "Edge %" LWTFMT_ELEMID " not outside of the new ring, not updating it",
						 e->edge_id);
					continue;
				}
			}
			else
			{
				if (contains != LW_INSIDE)
				{
					LWDEBUGF(1,
						 "Edge %" LWTFMT_ELEMID " not inside the new ring, not updating it",
						 e->edge_id);
					continue;
				}
			}

			/* Off the ring, replace only references to the face being split. */
			if (e->face_left == face)
				sides[i] |= LWT_RING_EDGE_FWD;
			if (e->face_right == face)
				sides[i] |= LWT_RING_EDGE_BWD;
		}

		_lwt_RingEdgeIndexFree(&ring_index);

		/* The backend accepts one field mask per batch. Reuse one array
		 * for left-only, right-only and double-sided updates. */
		LWT_ISO_EDGE *updates = lwalloc(sizeof(*updates) * numfaceedges);
		for (int mask = 1; mask <= (LWT_RING_EDGE_FWD | LWT_RING_EDGE_BWD); ++mask)
		{
			int count = 0;
			int update_fields = 0;
			if (mask & LWT_RING_EDGE_FWD)
				update_fields |= LWT_COL_EDGE_FACE_LEFT;
			if (mask & LWT_RING_EDGE_BWD)
				update_fields |= LWT_COL_EDGE_FACE_RIGHT;

			for (i = 0; i < numfaceedges; ++i)
			{
				if (sides[i] != mask)
					continue;
				updates[count].edge_id = edges[i].edge_id;
				updates[count].face_left = updates[count].face_right = newface.face_id;
				++count;
			}
			if (!count)
				continue;
			ret = lwt_be_updateEdgesById(topo, updates, count, update_fields);
			if (ret != count)
			{
				lwpoly_free(shell);
				lwfree(sides);
				lwfree(updates);
				_lwt_release_edges(edges, numfaceedges);
				if (ret < 0)
					PGTOPO_BE_ERROR();
				else
					lwerror("Unexpected error: %d edges updated when expecting %d", ret, count);
				return -2;
			}
		}
		lwfree(updates);
		lwfree(sides);
		_lwt_release_edges(edges, numfaceedges);
	}

	/* Update isolated nodes which are now in new face */
	uint64_t numisonodes = 1;
	fields = LWT_COL_NODE_NODE_ID | LWT_COL_NODE_GEOM;
	LWT_ISO_NODE *nodes = lwt_be_getNodeByFace(topo, &face, &numisonodes, fields, newface.mbr);
	if (numisonodes == UINT64_MAX)
	{
		lwpoly_free(shell);
		PGTOPO_BE_ERROR();
		return -2;
	}
	if (numisonodes)
	{
		LWT_ISO_NODE *updated_nodes = lwalloc(sizeof(LWT_ISO_NODE) * numisonodes);
		int nodes_to_update = 0;
		for (i = 0; i < numisonodes; ++i)
		{
			LWT_ISO_NODE *n = &(nodes[i]);
			const POINT2D *pt = getPoint2d_cp(n->geom->point, 0);
			int contains = ptarray_contains_point(pa, pt) == LW_INSIDE;
			LWDEBUGF(1,
				 "Node %" LWTFMT_ELEMID " is %scontained in new ring, newface is %s",
				 n->node_id,
				 contains ? "" : "not ",
				 newface_outside ? "outside" : "inside");
			if (newface_outside)
			{
				if (contains)
				{
					LWDEBUGF(1,
						 "Node %" LWTFMT_ELEMID " contained in an hole of the new face",
						 n->node_id);
					continue;
				}
			}
			else
			{
				if (!contains)
				{
					LWDEBUGF(
					    1, "Node %" LWTFMT_ELEMID " not contained in the face shell", n->node_id);
					continue;
				}
			}
			updated_nodes[nodes_to_update].node_id = n->node_id;
			updated_nodes[nodes_to_update++].containing_face = newface.face_id;
			LWDEBUGF(1, "Node %" LWTFMT_ELEMID " will be updated", n->node_id);
		}
		_lwt_release_nodes(nodes, numisonodes);
		if (nodes_to_update)
		{
			int ret =
			    lwt_be_updateNodesById(topo, updated_nodes, nodes_to_update, LWT_COL_NODE_CONTAINING_FACE);
			if (ret == -1)
			{
				lwfree(updated_nodes);
				lwpoly_free(shell);
				PGTOPO_BE_ERROR();
				return -2;
			}
		}
		lwfree(updated_nodes);
	}

	lwpoly_free(shell);

	return newface.face_id;
}

static LWT_ELEMID
_lwt_AddFaceSplitEx(LWT_TOPOLOGY *topo, LWT_ELEMID sedge, LWT_ELEMID face, int mbr_only, int *skip_other_mbr)
{
	uint64_t num_signed_edge_ids;
	LWT_ELEMID *signed_edge_ids;
	LWT_ELEMID ret;

	signed_edge_ids = lwt_be_getRingEdges(topo, sedge, &num_signed_edge_ids, 0);
	if (!signed_edge_ids)
	{
		// PGTOPO_BE_ERRORF("no ring edges for edge %" LWTFMT_ELEMID, sedge);
		PGTOPO_BE_ERROR();
		return -2;
	}
	LWDEBUGF(1, "getRingEdges returned %" PRIu64 " edges", num_signed_edge_ids);

	ret = _lwt_AddFaceSplitWithRing(
	    topo, sedge, face, mbr_only, signed_edge_ids, num_signed_edge_ids, NULL, NULL, skip_other_mbr);
	lwfree(signed_edge_ids);
	return ret;
}

static LWT_ELEMID
_lwt_AddFaceSplit(LWT_TOPOLOGY *topo, LWT_ELEMID sedge, LWT_ELEMID face, int mbr_only)
{
	return _lwt_AddFaceSplitEx(topo, sedge, face, mbr_only, NULL);
}

typedef enum {
	LWT_FACE_SPLIT_NONE = -1,
	LWT_FACE_SPLIT_NEW_FACES = 0,
	LWT_FACE_SPLIT_MOD_LEFT = 1,
	LWT_FACE_SPLIT_MOD_SHORTER = 2
} LWT_FACE_SPLIT_MODE;

/**
 * @param modFace face splitting mode:
 *    LWT_FACE_SPLIT_NEW_FACES   - replace split face with two new faces
 *    LWT_FACE_SPLIT_MOD_LEFT    - modify split face, adding new face on left side (SQL/MM)
 *    LWT_FACE_SPLIT_MOD_SHORTER - modify split face, adding new face on shorter ring side
 *    LWT_FACE_SPLIT_NONE        - do not check at all for face splitting
 *
 */
static LWT_ELEMID
_lwt_AddEdge(LWT_TOPOLOGY *topo,
	     LWT_ELEMID start_node,
	     LWT_ELEMID end_node,
	     LWLINE *geom,
	     int skipChecks,
	     LWT_FACE_SPLIT_MODE modFace)
{
	LWT_ISO_EDGE newedge;
	LWGEOM *cleangeom;
	edgeend span; /* start point analysis */
	edgeend epan; /* end point analysis */
	POINT2D p1, pn, p2;
	POINTARRAY *pa;
	LWT_ELEMID node_ids[2];
	const LWPOINT *start_node_geom = NULL;
	const LWPOINT *end_node_geom = NULL;
	uint64_t num_nodes;
	LWT_ISO_NODE *endpoints;
	uint64_t i;
	LWT_ELEMID prev_left;
	LWT_ELEMID prev_right;
	LWT_ISO_EDGE seledge;
	LWT_ISO_EDGE updedge;

	if (!skipChecks)
	{
		/* curve must be simple */
		if (!lwgeom_is_simple(lwline_as_lwgeom(geom)))
		{
			lwerror("SQL/MM Spatial exception - curve not simple");
			return -1;
		}
	}

	newedge.start_node = start_node;
	newedge.end_node = end_node;
	newedge.geom = geom;
	newedge.face_left = -1;
	newedge.face_right = -1;
	LWT_ELEMID isoFace = -1; /* containing face of isolated endpoints */
	/* TODO: should do the repeated points removal in 2D space */
	cleangeom = lwgeom_remove_repeated_points(lwline_as_lwgeom(geom), 0);

	pa = lwgeom_as_lwline(cleangeom)->points;
	if (pa->npoints < 2)
	{
		lwgeom_free(cleangeom);
		lwerror("Invalid edge (no two distinct vertices exist)");
		return -1;
	}

	/* Initialize endpoint info (some of that ) */
	span.cwFace = span.ccwFace = epan.cwFace = epan.ccwFace = -1;

	/* Compute azimuth of first edge end on start node */
	getPoint2d_p(pa, 0, &p1);
	if (!_lwt_FirstDistinctVertex2D(pa, &p1, 0, 1, &pn))
	{
		lwgeom_free(cleangeom);
		lwerror("Invalid edge (no two distinct vertices exist)");
		return -1;
	}
	if (!_lwt_EdgeEndSetDirection(&span, &p1, &pn))
	{
		lwgeom_free(cleangeom);
		lwerror("error computing azimuth of first edgeend [%.15g %.15g,%.15g %.15g]", p1.x, p1.y, pn.x, pn.y);
		return -1;
	}
	LWDEBUGF(1, "edge's start node is %g,%g", p1.x, p1.y);

	/* Compute azimuth of last edge end on end node */
	getPoint2d_p(pa, pa->npoints - 1, &p2);
	if (!_lwt_FirstDistinctVertex2D(pa, &p2, pa->npoints - 1, -1, &pn))
	{
		lwgeom_free(cleangeom);
		/* This should never happen as we checked the edge while computing first edgend */
		lwerror("Invalid clean edge (no two distinct vertices exist) - should not happen");
		return -1;
	}
	lwgeom_free(cleangeom);
	if (!_lwt_EdgeEndSetDirection(&epan, &p2, &pn))
	{
		lwerror("error computing azimuth of last edgeend [%.15g %.15g,%.15g %.15g]", p2.x, p2.y, pn.x, pn.y);
		return -1;
	}
	LWDEBUGF(1, "edge's end node is %g,%g", p2.x, p2.y);

	/*
	 * Check endpoints existence, match with Curve geometry
	 * and get face information (if any)
	 */

	if (start_node != end_node)
	{
		num_nodes = 2;
		node_ids[0] = start_node;
		node_ids[1] = end_node;
	}
	else
	{
		num_nodes = 1;
		node_ids[0] = start_node;
	}

	endpoints = lwt_be_getNodeById(topo, node_ids, &num_nodes, LWT_COL_NODE_ALL);
	if (num_nodes == UINT64_MAX)
	{
		PGTOPO_BE_ERROR();
		return -1;
	}
	for (i = 0; i < num_nodes; ++i)
	{
		LWT_ISO_NODE *node = &(endpoints[i]);
		if (modFace != LWT_FACE_SPLIT_NONE && node->containing_face != -1)
		{
			if (isoFace == -1)
			{
				isoFace = node->containing_face;
			}
			else if (isoFace != node->containing_face)
			{
				LWT_ELEMID containing_face = node->containing_face;
				_lwt_release_nodes(endpoints, num_nodes);
				lwerror(
				    "SQL/MM Spatial exception - geometry crosses an edge"
				    " (endnodes in faces %" LWTFMT_ELEMID " and %" LWTFMT_ELEMID ")",
				    isoFace,
				    containing_face);
				return -1;
			}
		}

		LWDEBUGF(1,
			 "Node %" LWTFMT_ELEMID ", with geom %p (looking for %" LWTFMT_ELEMID " and %" LWTFMT_ELEMID
			 ")",
			 node->node_id,
			 node->geom,
			 start_node,
			 end_node);
		if (node->node_id == start_node)
		{
			start_node_geom = node->geom;
		}
		if (node->node_id == end_node)
		{
			end_node_geom = node->geom;
		}
	}

	if (!skipChecks)
	{
		if (!start_node_geom)
		{
			if (num_nodes)
				_lwt_release_nodes(endpoints, num_nodes);
			lwerror("SQL/MM Spatial exception - non-existent node");
			return -1;
		}
		else
		{
			pa = start_node_geom->point;
			getPoint2d_p(pa, 0, &pn);
			if (!P2D_SAME_STRICT(&pn, &p1))
			{
				if (num_nodes)
					_lwt_release_nodes(endpoints, num_nodes);
				lwerror(
				    "SQL/MM Spatial exception"
				    " - start node not geometry start point."
				    //" - start node not geometry start point (%g,%g != %g,%g).", pn.x, pn.y, p1.x, p1.y
				);
				return -1;
			}
		}

		if (!end_node_geom)
		{
			if (num_nodes)
				_lwt_release_nodes(endpoints, num_nodes);
			lwerror("SQL/MM Spatial exception - non-existent node");
			return -1;
		}
		else
		{
			pa = end_node_geom->point;
			getPoint2d_p(pa, 0, &pn);
			if (!P2D_SAME_STRICT(&pn, &p2))
			{
				if (num_nodes)
					_lwt_release_nodes(endpoints, num_nodes);
				lwerror(
				    "SQL/MM Spatial exception"
				    " - end node not geometry end point."
				    //" - end node not geometry end point (%g,%g != %g,%g).", pn.x, pn.y, p2.x, p2.y
				);
				return -1;
			}
		}

	} /* ! skipChecks */

	if (endpoints)
		_lwt_release_nodes(endpoints, num_nodes);

	if (!skipChecks && _lwt_CheckEdgeCrossing(topo, start_node, end_node, geom, 0))
		return -1;

	/*
	 * All checks passed, time to prepare the new edge
	 */

	newedge.edge_id = lwt_be_getNextEdgeId(topo);
	if (newedge.edge_id == -1)
	{
		PGTOPO_BE_ERROR();
		return -1;
	}

	/* Find adjacent edges to each endpoint */
	int isclosed = start_node == end_node;
	int found;
	found = _lwt_FindAdjacentEdges(topo, start_node, &span, isclosed ? &epan : NULL, -1);
	if (found)
	{
		span.was_isolated = 0;
		newedge.next_right = span.nextCW ? span.nextCW : -newedge.edge_id;
		prev_left = span.nextCCW ? -span.nextCCW : newedge.edge_id;
		LWDEBUGF(1,
			 "New edge %" LWTFMT_ELEMID
			 " is connected on start node, "
			 "next_right is %" LWTFMT_ELEMID ", prev_left is %" LWTFMT_ELEMID,
			 newedge.edge_id,
			 newedge.next_right,
			 prev_left);
		if (modFace != LWT_FACE_SPLIT_NONE)
		{
			if (newedge.face_right == -1)
			{
				newedge.face_right = span.cwFace;
			}
			if (newedge.face_left == -1)
			{
				newedge.face_left = span.ccwFace;
			}
		}
	}
	else
	{
		span.was_isolated = 1;
		newedge.next_right = isclosed ? -newedge.edge_id : newedge.edge_id;
		prev_left = isclosed ? newedge.edge_id : -newedge.edge_id;
		LWDEBUGF(1,
			 "New edge %" LWTFMT_ELEMID
			 " is isolated on start node, "
			 "next_right is %" LWTFMT_ELEMID ", prev_left is %" LWTFMT_ELEMID,
			 newedge.edge_id,
			 newedge.next_right,
			 prev_left);
	}

	found = _lwt_FindAdjacentEdges(topo, end_node, &epan, isclosed ? &span : NULL, -1);
	if (found)
	{
		epan.was_isolated = 0;
		newedge.next_left = epan.nextCW ? epan.nextCW : newedge.edge_id;
		prev_right = epan.nextCCW ? -epan.nextCCW : -newedge.edge_id;
		LWDEBUGF(1,
			 "New edge %" LWTFMT_ELEMID
			 " is connected on end node, "
			 "next_left is %" LWTFMT_ELEMID ", prev_right is %" LWTFMT_ELEMID,
			 newedge.edge_id,
			 newedge.next_left,
			 prev_right);
		if (modFace != LWT_FACE_SPLIT_NONE)
		{
			if (newedge.face_right == -1)
			{
				newedge.face_right = epan.ccwFace;
			}
			else if (newedge.face_right != epan.ccwFace)
			{
				/* side-location conflict */
				lwerror(
				    "Side-location conflict: "
				    "new edge starts in face"
				    " %" LWTFMT_ELEMID
				    " and ends in face"
				    " %" LWTFMT_ELEMID,
				    newedge.face_right,
				    epan.ccwFace);
				return -1;
			}
			if (newedge.face_left == -1)
			{
				newedge.face_left = epan.cwFace;
			}
			else if (newedge.face_left != epan.cwFace)
			{
				/* side-location conflict */
				lwerror(
				    "Side-location conflict: "
				    "new edge starts in face"
				    " %" LWTFMT_ELEMID
				    " and ends in face"
				    " %" LWTFMT_ELEMID,
				    newedge.face_left,
				    epan.cwFace);
				return -1;
			}
		}
	}
	else
	{
		epan.was_isolated = 1;
		newedge.next_left = isclosed ? newedge.edge_id : -newedge.edge_id;
		prev_right = isclosed ? -newedge.edge_id : newedge.edge_id;
		LWDEBUGF(1,
			 "New edge %" LWTFMT_ELEMID
			 " is isolated on end node, "
			 "next_left is %" LWTFMT_ELEMID ", prev_right is %" LWTFMT_ELEMID,
			 newedge.edge_id,
			 newedge.next_left,
			 prev_right);
	}

	/*
	 * An edge with no connected endpoint lies in the face containing its
	 * isolated endpoints.  When an endpoint is connected, the faces come
	 * from the exact order of the edges around it instead: the containing
	 * face of an isolated endpoint was computed from distances, which
	 * cannot tell nearly coincident edges apart, and it used to override
	 * the connected start node silently.
	 */
	if (modFace != LWT_FACE_SPLIT_NONE && newedge.face_left == -1 && newedge.face_right == -1)
		newedge.face_left = newedge.face_right = isoFace;
	/*
	 * A side facing the other end of a closed edge has no face (-1):
	 * the edge has the same face on both sides then.
	 */
	else if (modFace != LWT_FACE_SPLIT_NONE && newedge.face_left == -1)
		newedge.face_left = newedge.face_right;
	else if (modFace != LWT_FACE_SPLIT_NONE && newedge.face_right == -1)
		newedge.face_right = newedge.face_left;

	/*
	 * If we don't have faces setup by now we must have encountered
	 * a malformed topology (no containing_face on isolated nodes, no
	 * left/right faces on adjacent edges or mismatching values)
	 */
	if (modFace != LWT_FACE_SPLIT_NONE)
	{
		if (newedge.face_left != newedge.face_right)
		{
			lwerror("Left(%" LWTFMT_ELEMID ")/right(%" LWTFMT_ELEMID
				")"
				" faces mismatch: invalid topology ?",
				newedge.face_left,
				newedge.face_right);
			return -1;
		}
		else if (newedge.face_left == -1)
		{
			lwerror(
			    "Could not derive edge face from linked primitives:"
			    " invalid topology ?");
			return -1;
		}
	}

	/*
	 * Insert the new edge, and update all linking
	 */

	int ret = lwt_be_insertEdges(topo, &newedge, 1);
	if (ret == -1)
	{
		PGTOPO_BE_ERROR();
		return -1;
	}
	else if (ret == 0)
	{
		lwerror("Insertion of split edge failed (no reason)");
		return -1;
	}

	int updfields;

	/* Link prev_left to us
	 * (if it's not us already) */
	if (llabs(prev_left) != newedge.edge_id)
	{
		if (prev_left > 0)
		{
			/* its next_left_edge is us */
			updfields = LWT_COL_EDGE_NEXT_LEFT;
			updedge.next_left = newedge.edge_id;
			seledge.edge_id = prev_left;
		}
		else
		{
			/* its next_right_edge is us */
			updfields = LWT_COL_EDGE_NEXT_RIGHT;
			updedge.next_right = newedge.edge_id;
			seledge.edge_id = -prev_left;
		}

		ret = lwt_be_updateEdges(topo, &seledge, LWT_COL_EDGE_EDGE_ID, &updedge, updfields, NULL, 0);
		if (ret == -1)
		{
			PGTOPO_BE_ERROR();
			return -1;
		}
	}

	/* Link prev_right to us
	 * (if it's not us already) */
	if (llabs(prev_right) != newedge.edge_id)
	{
		if (prev_right > 0)
		{
			/* its next_left_edge is -us */
			updfields = LWT_COL_EDGE_NEXT_LEFT;
			updedge.next_left = -newedge.edge_id;
			seledge.edge_id = prev_right;
		}
		else
		{
			/* its next_right_edge is -us */
			updfields = LWT_COL_EDGE_NEXT_RIGHT;
			updedge.next_right = -newedge.edge_id;
			seledge.edge_id = -prev_right;
		}

		ret = lwt_be_updateEdges(topo, &seledge, LWT_COL_EDGE_EDGE_ID, &updedge, updfields, NULL, 0);
		if (ret == -1)
		{
			PGTOPO_BE_ERROR();
			return -1;
		}
	}

	/* NOT IN THE SPECS...
	 * set containing_face = null for start_node and end_node
	 * if they where isolated
	 *
	 */
	LWT_ISO_NODE updnode, selnode;
	updnode.containing_face = -1;
	if (span.was_isolated)
	{
		selnode.node_id = start_node;
		ret = lwt_be_updateNodes(
		    topo, &selnode, LWT_COL_NODE_NODE_ID, &updnode, LWT_COL_NODE_CONTAINING_FACE, NULL, 0);
		if (ret == -1)
		{
			PGTOPO_BE_ERROR();
			return -1;
		}
	}
	if (epan.was_isolated)
	{
		selnode.node_id = end_node;
		ret = lwt_be_updateNodes(
		    topo, &selnode, LWT_COL_NODE_NODE_ID, &updnode, LWT_COL_NODE_CONTAINING_FACE, NULL, 0);
		if (ret == -1)
		{
			PGTOPO_BE_ERROR();
			return -1;
		}
	}

	/* Check face splitting, if required */

	if (modFace != LWT_FACE_SPLIT_NONE)
	{

		if (!isclosed && (epan.was_isolated || span.was_isolated))
		{
			LWDEBUG(1, "New edge is dangling, so it cannot split any face");
			return newedge.edge_id; /* no split */
		}

		LWT_ELEMID newface1 = -1;
		LWT_ELEMID newface = -1;

		/* IDEA: avoid building edge ring if input is closed, which means we
		 *       know in advance it splits a face */

		if (modFace == LWT_FACE_SPLIT_NEW_FACES)
		{
			newface1 = _lwt_AddFaceSplit(topo, -newedge.edge_id, newedge.face_left, 0);
			if (newface1 == 0)
			{
				LWDEBUG(1, "New edge does not split any face");
				return newedge.edge_id; /* no split */
			}
			newface = _lwt_AddFaceSplit(topo, newedge.edge_id, newedge.face_left, 0);
		}
		else if ((newedge.face_left == 0 || modFace == LWT_FACE_SPLIT_MOD_SHORTER) &&
			 lwt_be_hasGetShorterRingEdges(topo))
		{
			uint64_t num_short = 0;
			LWT_ELEMID short_sedge = newedge.edge_id;
			LWT_ELEMID used_sedge = newedge.edge_id;
			LWT_ELEMID *other_edges = NULL;
			LWT_ELEMID *short_edges = lwt_be_getShorterRingEdges(
			    topo, newedge.edge_id, &num_short, &short_sedge, &other_edges);
			int skip_other_mbr = 0;

			if (num_short == UINT64_MAX)
			{
				if (other_edges)
					lwfree(other_edges);
				PGTOPO_BE_ERROR();
				return -1;
			}
			if (num_short == 0)
			{
				if (other_edges)
					lwfree(other_edges);
				LWDEBUG(1, "New edge does not split any face");
				return newedge.edge_id; /* no split */
			}

			newface = _lwt_AddFaceSplitWithRing(topo,
							    short_sedge,
							    newedge.face_left,
							    0,
							    short_edges,
							    num_short,
							    other_edges,
							    &used_sedge,
							    newedge.face_left != 0 ? &skip_other_mbr : NULL);
			if (newface == -2)
			{
				lwfree(short_edges);
				if (other_edges)
					lwfree(other_edges);
				return -1;
			}
			if (newface == 0)
			{
				lwfree(short_edges);
				if (other_edges)
					lwfree(other_edges);
				LWDEBUG(1, "New edge does not split any face");
				return newedge.edge_id; /* no split */
			}

			if (newface < 0)
			{
				lwfree(short_edges);
				/* Face on short_sedge side is the universe face; the opposite
				 * side must form the bounded split face.
				 */
				if (other_edges)
				{
					newface = _lwt_AddFaceSplitWithRing(topo,
									    -short_sedge,
									    newedge.face_left,
									    0,
									    other_edges,
									    num_short,
									    NULL,
									    NULL,
									    NULL);
					lwfree(other_edges);
					other_edges = NULL;
				}
				else
				{
					newface = _lwt_AddFaceSplit(topo, -short_sedge, newedge.face_left, 0);
				}
				if (newface == -2)
					return -1;
				if (newface < 0)
					return newedge.edge_id; /* no split */
			}
			else if (newedge.face_left != 0 && !skip_other_mbr)
			{
				LWT_ELEMID other_sedge = -used_sedge;
				LWT_ELEMID *other_ring =
				    (other_sedge == -short_sedge) ? other_edges
				    : (other_sedge == short_sedge) ? short_edges
								   : NULL;
				int ret_mbr;
				if (other_ring)
				{
					ret_mbr = _lwt_AddFaceSplitWithRing(topo,
									    other_sedge,
									    newedge.face_left,
									    1,
									    other_ring,
									    num_short,
									    NULL,
									    NULL,
									    NULL);
				}
				else
				{
					ret_mbr = _lwt_AddFaceSplit(topo, other_sedge, newedge.face_left, 1);
				}
				lwfree(short_edges);
				if (other_edges)
					lwfree(other_edges);
				if (ret_mbr == -2)
					return -1;
			}
			else
			{
				lwfree(short_edges);
				if (other_edges)
					lwfree(other_edges);
			}
		}
		else
		{
			int skip_other_mbr = 0;
			newface = _lwt_AddFaceSplitEx(topo,
						      newedge.edge_id,
						      newedge.face_left,
						      0,
						      newedge.face_left != 0 ? &skip_other_mbr : NULL);
			if (newface == -2)
				return -1;
			if (newface == 0)
			{
				LWDEBUG(1, "New edge does not split any face");
				return newedge.edge_id; /* no split */
			}

			if (newface < 0)
			{
				/* face on the left is the universe face */
				/* must be forming a maximal ring in universal face */
				newface = _lwt_AddFaceSplit(topo, -newedge.edge_id, newedge.face_left, 0);
				if (newface == -2)
					return -1;
				if (newface < 0)
					return newedge.edge_id; /* no split */
			}
			else if (newedge.face_left != 0 && !skip_other_mbr)
			{
				if (_lwt_AddFaceSplit(topo, -newedge.edge_id, newedge.face_left, 1) == -2)
					return -1;
			}
		}

		/*
		 * Update topogeometries, if needed
		 */
		if (newedge.face_left != 0)
		{
			ret = lwt_be_updateTopoGeomFaceSplit(topo, newedge.face_left, newface, newface1);
			if (ret == 0)
			{
				PGTOPO_BE_ERROR();
				return -1;
			}

			if (modFace == LWT_FACE_SPLIT_NEW_FACES)
			{
				/* drop old face from the face table */
				ret = lwt_be_deleteFacesById(topo, &(newedge.face_left), 1);
				if (ret == -1)
				{
					PGTOPO_BE_ERROR();
					return -1;
				}
			}
		}

	} // end of face split checking

	return newedge.edge_id;
}

LWT_ELEMID
lwt_AddEdgeModFace(LWT_TOPOLOGY *topo, LWT_ELEMID start_node, LWT_ELEMID end_node, LWLINE *geom, int skipChecks)
{
	return _lwt_AddEdge(topo, start_node, end_node, geom, skipChecks, LWT_FACE_SPLIT_MOD_LEFT);
}

LWT_ELEMID
lwt_AddEdgeNewFaces(LWT_TOPOLOGY *topo, LWT_ELEMID start_node, LWT_ELEMID end_node, LWLINE *geom, int skipChecks)
{
	return _lwt_AddEdge(topo, start_node, end_node, geom, skipChecks, LWT_FACE_SPLIT_NEW_FACES);
}

static int
_lwt_shell_contains_point(const POINTARRAY *shell, const GEOSPreparedGeometry *prep_shell, const POINT2D *pt)
{
	if (!prep_shell)
		return ptarray_contains_point(shell, pt);

#if POSTGIS_GEOS_VERSION >= 31200
	{
		int res = GEOSPreparedContainsXY_r(lwgeom_geos_context(), prep_shell, pt->x, pt->y);
		if (res == 1)
			return LW_INSIDE;
		if (res == 0)
		{
			res = GEOSPreparedIntersectsXY_r(lwgeom_geos_context(), prep_shell, pt->x, pt->y);
			if (res == 1)
				return LW_BOUNDARY;
			if (res == 0)
				return LW_OUTSIDE;
		}
		return LW_OUTSIDE;
	}
#else
	{
		GEOSCoordSequence *gseq = GEOSCoordSeq_create_r(lwgeom_geos_context(), 1, 2);
		GEOSGeometry *gpt;
		int res;

		if (!gseq)
			return LW_OUTSIDE;
		GEOSCoordSeq_setXY_r(lwgeom_geos_context(), gseq, 0, pt->x, pt->y);
		gpt = GEOSGeom_createPoint_r(lwgeom_geos_context(), gseq);
		if (!gpt)
		{
			GEOSCoordSeq_destroy_r(lwgeom_geos_context(), gseq);
			return LW_OUTSIDE;
		}
		res = GEOSPreparedContains_r(lwgeom_geos_context(), prep_shell, gpt);
		if (res == 1)
		{
			GEOSGeom_destroy_r(lwgeom_geos_context(), gpt);
			return LW_INSIDE;
		}
		if (res == 0)
		{
			res = GEOSPreparedIntersects_r(lwgeom_geos_context(), prep_shell, gpt);
			GEOSGeom_destroy_r(lwgeom_geos_context(), gpt);
			if (res == 1)
				return LW_BOUNDARY;
			if (res == 0)
				return LW_OUTSIDE;
		}
		else
		{
			GEOSGeom_destroy_r(lwgeom_geos_context(), gpt);
		}
		return LW_OUTSIDE;
	}
#endif
}

static int
_lwt_hole_inside_shell(const POINTARRAY *shell,
		       const GEOSPreparedGeometry *prep_shell,
		       const POINTARRAY *hole,
		       uint32_t *shell_touch_count)
{
	uint32_t k;
	int has_inside = LW_FALSE;
	POINT2D p0, prev;

	*shell_touch_count = 0;
	if (hole->npoints < 2)
		return LW_FALSE;

	getPoint2d_p(hole, 0, &p0);
	prev = p0;

	for (k = 0; k < hole->npoints - 1; ++k)
	{
		POINT2D pt;
		int loc;

		getPoint2d_p(hole, k, &pt);
		if (k > 0)
		{
			if (pt.x == prev.x && pt.y == prev.y)
				continue;
			if (k == hole->npoints - 2 && pt.x == p0.x && pt.y == p0.y)
				continue;
		}
		prev = pt;

		loc = _lwt_shell_contains_point(shell, prep_shell, &pt);
		if (loc == LW_OUTSIDE)
			return LW_FALSE;
		if (loc == LW_BOUNDARY)
		{
			++(*shell_touch_count);
			if (*shell_touch_count >= 2)
				return LW_FALSE;
		}
		else if (loc == LW_INSIDE)
		{
			has_inside = LW_TRUE;
		}
	}

	if (!has_inside)
	{
		for (k = 0; k < hole->npoints - 1; ++k)
		{
			POINT2D p1, p2, mid;
			int loc;

			getPoint2d_p(hole, k, &p1);
			getPoint2d_p(hole, k + 1, &p2);
			mid.x = p1.x + 0.5 * (p2.x - p1.x);
			mid.y = p1.y + 0.5 * (p2.y - p1.y);
			loc = _lwt_shell_contains_point(shell, prep_shell, &mid);
			if (loc == LW_OUTSIDE)
				return LW_FALSE;
			if (loc == LW_INSIDE)
			{
				has_inside = LW_TRUE;
				break;
			}
		}
	}

	return has_inside;
}

static uint64_t
_lwt_dsu_find(uint64_t *parent, uint64_t x)
{
	while (parent[x] != x)
	{
		parent[x] = parent[parent[x]];
		x = parent[x];
	}
	return x;
}

#define LWT_HOLE_STR_LEAF_CAP 16

typedef struct {
	double cx2;
	double cy2;
	uint64_t idx;
} LWT_HOLE_SORT_ITEM;

typedef struct {
	GBOX box;
	uint64_t first;
	uint32_t count;
	uint8_t is_leaf;
} LWT_HOLE_STR_NODE;

static int
_lwt_compare_hole_x(const void *a, const void *b)
{
	const LWT_HOLE_SORT_ITEM *ia = a;
	const LWT_HOLE_SORT_ITEM *ib = b;

	if (ia->cx2 < ib->cx2)
		return -1;
	if (ia->cx2 > ib->cx2)
		return 1;
	if (ia->idx < ib->idx)
		return -1;
	if (ia->idx > ib->idx)
		return 1;
	return 0;
}

static int
_lwt_compare_hole_y(const void *a, const void *b)
{
	const LWT_HOLE_SORT_ITEM *ia = a;
	const LWT_HOLE_SORT_ITEM *ib = b;

	if (ia->cy2 < ib->cy2)
		return -1;
	if (ia->cy2 > ib->cy2)
		return 1;
	if (ia->idx < ib->idx)
		return -1;
	if (ia->idx > ib->idx)
		return 1;
	return 0;
}

static void
_lwt_gbox_expand_2d(GBOX *dst, const GBOX *src)
{
	if (src->xmin < dst->xmin)
		dst->xmin = src->xmin;
	if (src->ymin < dst->ymin)
		dst->ymin = src->ymin;
	if (src->xmax > dst->xmax)
		dst->xmax = src->xmax;
	if (src->ymax > dst->ymax)
		dst->ymax = src->ymax;
}

static void
_lwt_str_sort_items(LWT_HOLE_SORT_ITEM *items, uint64_t n)
{
	uint64_t num_groups, slices, groups_per_slice, items_per_slice, pos;

	if (n <= LWT_HOLE_STR_LEAF_CAP)
		return;

	qsort(items, n, sizeof(LWT_HOLE_SORT_ITEM), _lwt_compare_hole_x);

	num_groups = (n + LWT_HOLE_STR_LEAF_CAP - 1) / LWT_HOLE_STR_LEAF_CAP;
	slices = (uint64_t)ceil(sqrt((double)num_groups));
	if (slices < 1)
		slices = 1;
	groups_per_slice = (num_groups + slices - 1) / slices;
	items_per_slice = groups_per_slice * LWT_HOLE_STR_LEAF_CAP;

	for (pos = 0; pos < n; pos += items_per_slice)
	{
		uint64_t len = (n - pos < items_per_slice) ? (n - pos) : items_per_slice;
		if (len > 1)
			qsort(items + pos, len, sizeof(LWT_HOLE_SORT_ITEM), _lwt_compare_hole_y);
	}
}

static GEOSGeometry *
_lwt_get_hole_geos(const LWT_TOPOLOGY *topo,
		   POINTARRAY *const *holes,
		   GEOSGeometry **hole_geos,
		   uint64_t idx,
		   int *geos_initialized)
{
	if (!*geos_initialized)
	{
		lwgeom_geos_init(lwnotice);
		*geos_initialized = LW_TRUE;
	}
	if (!hole_geos[idx])
	{
		POINTARRAY *hole_rings[1] = {holes[idx]};
		LWPOLY hole_poly = {
		    .bbox = NULL,
		    .rings = hole_rings,
		    .srid = topo->srid,
		    .flags = lwflags(FLAGS_GET_Z(holes[idx]->flags), FLAGS_GET_M(holes[idx]->flags), 0),
		    .type = POLYGONTYPE,
		    .pad = {0},
		    .nrings = 1,
		    .maxrings = 1};
		hole_geos[idx] = LWGEOM2GEOS((const LWGEOM *)&hole_poly, 0);
	}
	return hole_geos[idx];
}

static int
_lwt_check_hole_pairs(const LWT_TOPOLOGY *topo,
		      POINTARRAY *const *holes,
		      const GBOX *hole_boxes,
		      uint64_t nholes,
		      uint64_t *dsu_parent,
		      int *geos_initialized)
{
	LWT_HOLE_SORT_ITEM *items;
	uint64_t *leaf_hole_ids;
	LWT_HOLE_STR_NODE *nodes;
	uint64_t *child_node_ids;
	GEOSGeometry **hole_geos = NULL;
	uint64_t total_nodes = 0;
	uint64_t child_pos = 0;
	uint64_t cur_start = 0;
	uint64_t cur_count = 0;
	uint64_t root_idx;
	uint64_t max_pair_checks;
	uint64_t candidate_pairs = 0;
	uint64_t pos, i;
	int ok = LW_TRUE;

	if (nholes < 2)
		return LW_TRUE;

	max_pair_checks = (nholes < 64) ? 256 : (nholes * 2);

	items = lwalloc(sizeof(LWT_HOLE_SORT_ITEM) * nholes);
	leaf_hole_ids = lwalloc(sizeof(uint64_t) * nholes);
	nodes = lwalloc(sizeof(LWT_HOLE_STR_NODE) * nholes);
	child_node_ids = lwalloc(sizeof(uint64_t) * nholes);

	/* Level 0: STR-pack hole bounding boxes into leaf nodes without GEOS calls */
	for (i = 0; i < nholes; ++i)
	{
		items[i].cx2 = 0.5 * hole_boxes[i].xmin + 0.5 * hole_boxes[i].xmax;
		items[i].cy2 = 0.5 * hole_boxes[i].ymin + 0.5 * hole_boxes[i].ymax;
		items[i].idx = i;
	}
	_lwt_str_sort_items(items, nholes);
	for (i = 0; i < nholes; ++i)
		leaf_hole_ids[i] = items[i].idx;

	for (pos = 0; pos < nholes; pos += LWT_HOLE_STR_LEAF_CAP)
	{
		uint32_t count = (uint32_t)((nholes - pos < LWT_HOLE_STR_LEAF_CAP) ? (nholes - pos) : LWT_HOLE_STR_LEAF_CAP);
		LWT_HOLE_STR_NODE *node = &nodes[total_nodes++];
		uint32_t k;

		node->first = pos;
		node->count = count;
		node->is_leaf = 1;
		node->box = hole_boxes[leaf_hole_ids[pos]];
		for (k = 1; k < count; ++k)
			_lwt_gbox_expand_2d(&node->box, &hole_boxes[leaf_hole_ids[pos + k]]);
	}

	/* Build internal STR levels bottom-up until a single root remains */
	cur_start = 0;
	cur_count = total_nodes;
	while (cur_count > 1)
	{
		uint64_t next_start = total_nodes;

		for (i = 0; i < cur_count; ++i)
		{
			const LWT_HOLE_STR_NODE *child = &nodes[cur_start + i];
			items[i].cx2 = 0.5 * child->box.xmin + 0.5 * child->box.xmax;
			items[i].cy2 = 0.5 * child->box.ymin + 0.5 * child->box.ymax;
			items[i].idx = cur_start + i;
		}
		_lwt_str_sort_items(items, cur_count);
		for (i = 0; i < cur_count; ++i)
			child_node_ids[child_pos + i] = items[i].idx;

		for (pos = 0; pos < cur_count; pos += LWT_HOLE_STR_LEAF_CAP)
		{
			uint32_t count =
			    (uint32_t)((cur_count - pos < LWT_HOLE_STR_LEAF_CAP) ? (cur_count - pos) : LWT_HOLE_STR_LEAF_CAP);
			LWT_HOLE_STR_NODE *node = &nodes[total_nodes++];
			uint32_t k;

			node->first = child_pos + pos;
			node->count = count;
			node->is_leaf = 0;
			node->box = nodes[child_node_ids[node->first]].box;
			for (k = 1; k < count; ++k)
				_lwt_gbox_expand_2d(&node->box, &nodes[child_node_ids[node->first + k]].box);
		}

		child_pos += cur_count;
		cur_start = next_start;
		cur_count = total_nodes - next_start;
	}
	root_idx = cur_start;

	/* Pass 1 (pure C, zero GEOS calls): count overlapping bbox candidate pairs */
	for (i = 0; i < nholes && ok; ++i)
	{
		uint64_t stack[512];
		int sp = 0;

		if (!gbox_overlaps_2d(&hole_boxes[i], &nodes[root_idx].box))
			continue;
		stack[sp++] = root_idx;

		while (sp > 0 && ok)
		{
			uint64_t node_idx = stack[--sp];
			const LWT_HOLE_STR_NODE *node = &nodes[node_idx];
			uint32_t k;

			if (node->is_leaf)
			{
				for (k = 0; k < node->count; ++k)
				{
					uint64_t j = leaf_hole_ids[node->first + k];

					if (j <= i)
						continue;
					if (!gbox_overlaps_2d(&hole_boxes[i], &hole_boxes[j]))
						continue;

					++candidate_pairs;
					if (candidate_pairs > max_pair_checks)
					{
						ok = LW_FALSE;
						break;
					}
				}
			}
			else
			{
				for (k = 0; k < node->count; ++k)
				{
					uint64_t child_idx = child_node_ids[node->first + k];
					if (gbox_overlaps_2d(&hole_boxes[i], &nodes[child_idx].box))
						stack[sp++] = child_idx;
				}
			}
		}
	}

	/* Pass 2: only when 0 < candidate_pairs <= max_pair_checks */
	if (ok && candidate_pairs > 0)
	{
		hole_geos = lwalloc(sizeof(GEOSGeometry *) * nholes);
		memset(hole_geos, 0, sizeof(GEOSGeometry *) * nholes);

		for (i = 0; i < nholes && ok; ++i)
		{
			uint64_t stack[512];
			int sp = 0;

			if (!gbox_overlaps_2d(&hole_boxes[i], &nodes[root_idx].box))
				continue;
			stack[sp++] = root_idx;

			while (sp > 0 && ok)
			{
				uint64_t node_idx = stack[--sp];
				const LWT_HOLE_STR_NODE *node = &nodes[node_idx];
				uint32_t k;

				if (node->is_leaf)
				{
					for (k = 0; k < node->count; ++k)
					{
						uint64_t j = leaf_hole_ids[node->first + k];
						GEOSGeometry *ga, *gb;
						char *rel;

						if (j <= i)
							continue;
						if (!gbox_overlaps_2d(&hole_boxes[i], &hole_boxes[j]))
							continue;

						ga = _lwt_get_hole_geos(topo, holes, hole_geos, i, geos_initialized);
						gb = _lwt_get_hole_geos(topo, holes, hole_geos, j, geos_initialized);
						if (!ga || !gb)
						{
							ok = LW_FALSE;
							break;
						}
						rel = GEOSRelate_r(lwgeom_geos_context(), ga, gb);
						if (!rel || rel[0] != 'F' || rel[1] != 'F' || rel[3] != 'F' ||
						    (rel[4] != 'F' && rel[4] != '0'))
						{
							if (rel)
								GEOSFree_r(lwgeom_geos_context(), rel);
							ok = LW_FALSE;
							break;
						}
						if (rel[4] == '0')
						{
							GEOSGeometry *inter =
							    GEOSIntersection_r(lwgeom_geos_context(), ga, gb);
							uint64_t r1, r2;

							if (!inter || GEOSGeomTypeId_r(lwgeom_geos_context(), inter) !=
									  GEOS_POINT)
							{
								if (inter)
									GEOSGeom_destroy_r(lwgeom_geos_context(),
											   inter);
								GEOSFree_r(lwgeom_geos_context(), rel);
								ok = LW_FALSE;
								break;
							}
							GEOSGeom_destroy_r(lwgeom_geos_context(), inter);

							r1 = _lwt_dsu_find(dsu_parent, i + 1);
							r2 = _lwt_dsu_find(dsu_parent, j + 1);
							if (r1 == r2)
							{
								GEOSFree_r(lwgeom_geos_context(), rel);
								ok = LW_FALSE;
								break;
							}
							dsu_parent[r2] = r1;
						}
						GEOSFree_r(lwgeom_geos_context(), rel);
					}
				}
				else
				{
					for (k = 0; k < node->count; ++k)
					{
						uint64_t child_idx = child_node_ids[node->first + k];
						if (gbox_overlaps_2d(&hole_boxes[i], &nodes[child_idx].box))
							stack[sp++] = child_idx;
					}
				}
			}
		}
	}

	if (hole_geos)
	{
		for (i = 0; i < nholes; ++i)
		{
			if (hole_geos[i])
				GEOSGeom_destroy_r(lwgeom_geos_context(), hole_geos[i]);
		}
		lwfree(hole_geos);
	}
	lwfree(child_node_ids);
	lwfree(nodes);
	lwfree(leaf_hole_ids);
	lwfree(items);

	return ok;
}

static LWGEOM *
_lwt_FaceByEdges(LWT_TOPOLOGY *topo, LWT_ISO_EDGE *edges, uint64_t numfaceedges)
{
	LWGEOM *outg;
	LWCOLLECTION *bounds;
	LWGEOM **geoms = lwalloc(sizeof(LWGEOM *) * numfaceedges);
	uint64_t i, validedges = 0;

	for (i = 0; i < numfaceedges; ++i)
	{
		geoms[validedges++] = lwline_as_lwgeom(edges[i].geom);
	}
	if (!validedges)
	{
		/* Face has no valid boundary edges, we'll return EMPTY, see
		 * https://trac.osgeo.org/postgis/ticket/3221 */
		if (numfaceedges)
			lwfree(geoms);
		LWDEBUG(1, "_lwt_FaceByEdges returning empty polygon");
		return lwpoly_as_lwgeom(lwpoly_construct_empty(topo->srid, topo->hasZ, 0));
	}
	bounds = lwcollection_construct(MULTILINETYPE,
					topo->srid,
					NULL, /* gbox */
					validedges,
					geoms);
	outg = lwgeom_buildarea(lwcollection_as_lwgeom(bounds));
	lwcollection_release(bounds);
	lwfree(geoms);
#if 0
  {
  size_t sz;
  char *wkt = lwgeom_to_wkt(outg, WKT_EXTENDED, 2, &sz);
  LWDEBUGF(1, "_lwt_FaceByEdges returning area: %s", wkt);
  lwfree(wkt);
  }
#endif
	return outg;
}

static LWGEOM *
_lwt_get_face_geometry(LWT_TOPOLOGY *topo, LWT_ELEMID faceid, bool shell_only)
{
	LWT_FACE_GEOM_BUFFERS buf = {0};
	LWT_ISO_FACE *face;
	LWPOLY *out;
	LWGEOM *outg;
	uint64_t i, j, edgeid;
	int fields;
	uint64_t boundary_edge_count = 0;
	uint64_t boundary_edge_capacity = 0;
	uint64_t linked_ring_capacity = 0;
	int construction_failed = LW_FALSE;

	if (faceid == 0)
	{
		lwerror("SQL/MM Spatial exception - universal face has no geometry");
		return NULL;
	}

	/* Construct the face geometry */
	buf.numfaceedges = 1;
	fields = LWT_COL_EDGE_GEOM | LWT_COL_EDGE_EDGE_ID | LWT_COL_EDGE_START_NODE | LWT_COL_EDGE_END_NODE |
		 LWT_COL_EDGE_FACE_LEFT | LWT_COL_EDGE_FACE_RIGHT | LWT_COL_EDGE_NEXT_LEFT | LWT_COL_EDGE_NEXT_RIGHT;
	buf.edges = lwt_be_getEdgeByFace(topo, &faceid, &buf.numfaceedges, fields, NULL);
	if (buf.numfaceedges == UINT64_MAX)
	{
		PGTOPO_BE_ERROR();
		return NULL;
	}
	LWDEBUGF(1, "lwt_GetFaceGeometry: lwt_be_getEdgeByFace returned %" PRIu64 " edges", buf.numfaceedges);

	if (buf.numfaceedges == 0)
	{
		i = 1;
		face = lwt_be_getFaceById(topo, &faceid, &i, LWT_COL_FACE_FACE_ID);
		if (i == UINT64_MAX)
		{
			PGTOPO_BE_ERROR();
			return NULL;
		}
		if (i == 0)
		{
			lwerror("SQL/MM Spatial exception - non-existent face.");
			return NULL;
		}
		lwfree(face);
		if (i > 1)
		{
			lwerror("Corrupted topology: multiple face records have face_id=%" LWTFMT_ELEMID, faceid);
			return NULL;
		}
		/* Face has no boundary edges, we'll return EMPTY, see
		 * https://trac.osgeo.org/postgis/ticket/3221 */
		lwnotice("Corrupted topology: face %" LWTFMT_ELEMID " has no associated edges.", faceid);
		out = lwpoly_construct_empty(topo->srid, topo->hasZ, 0);
		return lwpoly_as_lwgeom(out);
	}
	edgeid = buf.edges[0].edge_id;
	buf.sorted_edges = lwalloc(sizeof(LWT_ISO_EDGE) * buf.numfaceedges);
	memcpy(buf.sorted_edges, buf.edges, sizeof(LWT_ISO_EDGE) * buf.numfaceedges);
	qsort(buf.sorted_edges, buf.numfaceedges, sizeof(LWT_ISO_EDGE), _lwt_compare_edge_id);
	buf.visited = lwalloc(sizeof(uint8_t) * buf.numfaceedges);
	memset(buf.visited, 0, sizeof(uint8_t) * buf.numfaceedges);

	for (i = 0; i < buf.numfaceedges; ++i)
	{
		LWT_ELEMID seed_edges[2];
		uint64_t num_seed_edges = 0;

		/* Same-face edges are interior linework, not boundary rings. */
		if (buf.edges[i].face_left == faceid && buf.edges[i].face_right == faceid)
			continue;
		if (buf.edges[i].face_left == faceid)
			seed_edges[num_seed_edges++] = buf.edges[i].edge_id;
		if (buf.edges[i].face_right == faceid)
			seed_edges[num_seed_edges++] = -buf.edges[i].edge_id;

		for (j = 0; j < num_seed_edges; ++j)
		{
			LWT_ELEMID seed_edge = seed_edges[j];
			LWT_ELEMID seed_edge_abs = llabs(seed_edge);
			const LWT_ISO_EDGE *seed_edge_record =
			    _lwt_find_edge_by_id(buf.sorted_edges, buf.numfaceedges, seed_edge_abs);
			LWT_ELEMID *signed_edge_ids;
			uint64_t num_signed_edge_ids;
			uint64_t k;

			if (seed_edge_record && buf.visited[seed_edge_record - buf.sorted_edges])
				continue;

			signed_edge_ids = _lwt_get_ring_edges_from_edges(
			    buf.sorted_edges, buf.numfaceedges, seed_edge, &num_signed_edge_ids);
			if (!signed_edge_ids)
				signed_edge_ids = lwt_be_getRingEdges(topo, seed_edge, &num_signed_edge_ids, 0);
			if (!signed_edge_ids || num_signed_edge_ids == UINT64_MAX)
			{
				const char *errmsg = lwt_be_lastErrorMessage(topo->be_iface);
				if (errmsg &&
				    (strncmp(errmsg, "Corrupted topology:", 19) == 0 || strstr(errmsg, "NULL next_")))
					construction_failed = LW_TRUE;
				else
				{
					_lwt_release_face_geometry_buffers(&buf);
					PGTOPO_BE_ERROR();
					return NULL;
				}
				break;
			}
			if (!num_signed_edge_ids)
			{
				lwfree(signed_edge_ids);
				construction_failed = LW_TRUE;
				break;
			}

			for (k = 0; k < num_signed_edge_ids; ++k)
			{
				const LWT_ISO_EDGE *ring_edge =
				    _lwt_find_edge_by_id(buf.sorted_edges, buf.numfaceedges, llabs(signed_edge_ids[k]));
				if (ring_edge)
					buf.visited[ring_edge - buf.sorted_edges] = 1;
			}

			if (boundary_edge_capacity < boundary_edge_count + num_signed_edge_ids)
			{
				uint64_t needed = boundary_edge_count + num_signed_edge_ids;
				uint64_t new_capacity = boundary_edge_capacity ? boundary_edge_capacity : 16;
				while (new_capacity < needed)
					new_capacity = new_capacity > UINT64_MAX / 2 ? needed : new_capacity * 2;
				boundary_edge_capacity = new_capacity;
				if (buf.boundary_edge_ids)
					buf.boundary_edge_ids = lwrealloc(buf.boundary_edge_ids,
									  sizeof(LWT_ELEMID) * boundary_edge_capacity);
				else
					buf.boundary_edge_ids = lwalloc(sizeof(LWT_ELEMID) * boundary_edge_capacity);
			}

			for (k = 0; k < num_signed_edge_ids; ++k)
				buf.boundary_edge_ids[boundary_edge_count++] = llabs(signed_edge_ids[k]);

			if (buf.linked_ring_count == linked_ring_capacity)
			{
				linked_ring_capacity = linked_ring_capacity ? linked_ring_capacity * 2 : 8;
				buf.linked_rings =
				    buf.linked_rings
					? lwrealloc(buf.linked_rings, sizeof(LWT_RING_EDGE_IDS) * linked_ring_capacity)
					: lwalloc(sizeof(LWT_RING_EDGE_IDS) * linked_ring_capacity);
			}
			buf.linked_rings[buf.linked_ring_count].ids = signed_edge_ids;
			buf.linked_rings[buf.linked_ring_count].num_ids = num_signed_edge_ids;
			++buf.linked_ring_count;
		}
		if (construction_failed)
			break;
	}

	if (construction_failed || !boundary_edge_count)
	{
		outg = _lwt_FaceByEdges(topo, buf.edges, buf.numfaceedges);
	}
	else
	{
		uint64_t num_boundary_edges;
		uint64_t minimal_ring_capacity = 0;
		POINTARRAY **face_rings = NULL;
		uint64_t face_ring_count = 1;
		int direct_construction_failed = LW_FALSE;

		if (boundary_edge_count > 1)
			_lwt_sort_unique_elemids(buf.boundary_edge_ids, &boundary_edge_count);
		num_boundary_edges = boundary_edge_count;
		buf.boundary_edges = lwalloc(sizeof(LWT_ISO_EDGE) * num_boundary_edges);
		buf.missing_edge_ids = lwalloc(sizeof(LWT_ELEMID) * num_boundary_edges);
		for (i = 0; i < num_boundary_edges; ++i)
		{
			const LWT_ISO_EDGE *edge =
			    _lwt_find_edge_by_id(buf.sorted_edges, buf.numfaceedges, buf.boundary_edge_ids[i]);
			if (edge)
				buf.boundary_edges[i] = *edge;
			else
				buf.missing_edge_ids[buf.num_missing_edges++] = buf.boundary_edge_ids[i];
		}
		if (buf.num_missing_edges)
		{
			uint64_t expected_missing_edges = buf.num_missing_edges;
			buf.missing_edges = lwt_be_getEdgeById(topo,
							       buf.missing_edge_ids,
							       &buf.num_missing_edges,
							       LWT_COL_EDGE_EDGE_ID | LWT_COL_EDGE_START_NODE |
								   LWT_COL_EDGE_END_NODE | LWT_COL_EDGE_GEOM);
			if (buf.num_missing_edges == UINT64_MAX)
			{
				_lwt_release_face_geometry_buffers(&buf);
				PGTOPO_BE_ERROR();
				return NULL;
			}
			if (buf.num_missing_edges != expected_missing_edges)
			{
				_lwt_release_face_geometry_buffers(&buf);
				lwerror("Unexpected number of missing boundary edges returned");
				return NULL;
			}
			qsort(buf.missing_edges, buf.num_missing_edges, sizeof(LWT_ISO_EDGE), _lwt_compare_edge_id);
			for (i = 0; i < num_boundary_edges; ++i)
			{
				if (!_lwt_find_edge_by_id(buf.sorted_edges, buf.numfaceedges, buf.boundary_edge_ids[i]))
				{
					const LWT_ISO_EDGE *edge = _lwt_find_edge_by_id(
					    buf.missing_edges, buf.num_missing_edges, buf.boundary_edge_ids[i]);
					if (!edge)
					{
						_lwt_release_face_geometry_buffers(&buf);
						lwerror("Boundary edge missing after fetch");
						return NULL;
					}
					buf.boundary_edges[i] = *edge;
				}
			}
		}

		for (i = 0; i < buf.linked_ring_count; ++i)
		{
			if (!_lwt_split_linked_ring(&buf.linked_rings[i],
						    buf.boundary_edges,
						    num_boundary_edges,
						    &buf.minimal_rings,
						    &buf.minimal_ring_count,
						    &minimal_ring_capacity))
			{
				direct_construction_failed = LW_TRUE;
				break;
			}
		}

		if (!direct_construction_failed)
		{
			face_rings = lwalloc(sizeof(POINTARRAY *) * (buf.minimal_ring_count + 1));
			memset(face_rings, 0, sizeof(POINTARRAY *) * (buf.minimal_ring_count + 1));
			for (i = 0; i < buf.minimal_ring_count; ++i)
			{
				int isccw;
				const LWT_ISO_EDGE *seed_edge;
				LWT_ELEMID seed_signed_edge_id = buf.minimal_rings[i].ids[0];
				POINT4D seed_start;
				uint64_t k;
				POINTARRAY *ring_points = _lwt_make_ring_pointarray(
				    &buf.minimal_rings[i], buf.boundary_edges, num_boundary_edges, &isccw);

				if (!ring_points || ring_points->npoints < 4)
				{
					if (ring_points)
						ptarray_free(ring_points);
					direct_construction_failed = LW_TRUE;
					break;
				}
				for (k = 1; k < buf.minimal_rings[i].num_ids; ++k)
					if (llabs(buf.minimal_rings[i].ids[k]) < llabs(seed_signed_edge_id))
						seed_signed_edge_id = buf.minimal_rings[i].ids[k];
				seed_edge = _lwt_find_edge_by_id(
				    buf.boundary_edges, num_boundary_edges, llabs(seed_signed_edge_id));
				getPoint4d_p(seed_edge->geom->points,
					     seed_signed_edge_id > 0 ? seed_edge->geom->points->npoints - 1 : 0,
					     &seed_start);
				ptarray_scroll_in_place(ring_points, &seed_start);
				ptarray_reverse_in_place(ring_points);
				if (isccw)
				{
					if (face_rings[0])
					{
						ptarray_free(ring_points);
						direct_construction_failed = LW_TRUE;
						break;
					}
					face_rings[0] = ring_points;
				}
				else
					face_rings[face_ring_count++] = ring_points;
			}
			if (!face_rings[0])
				direct_construction_failed = LW_TRUE;
		}

		/* For a valid face the unique counterclockwise minimal ring is
		 * the shell. The complete polygon additionally needs hole checks. */
		if (shell_only && !direct_construction_failed)
		{
			LWGEOM *shell = lwline_as_lwgeom(lwline_construct(topo->srid, NULL, face_rings[0]));
			for (i = 1; i < face_ring_count; ++i)
				ptarray_free(face_rings[i]);
			lwfree(face_rings);
			_lwt_release_face_geometry_buffers(&buf);
			return shell;
		}

		if (!direct_construction_failed && face_ring_count > 1)
		{
			GBOX shell_box;
			uint64_t nholes = face_ring_count - 1;
			GBOX *hole_boxes = NULL;

			if (ptarray_calculate_gbox_cartesian(face_rings[0], &shell_box) != LW_SUCCESS)
			{
				direct_construction_failed = LW_TRUE;
			}
			else
			{
				hole_boxes = lwalloc(sizeof(GBOX) * nholes);
				for (i = 1; i < face_ring_count; ++i)
				{
					if (ptarray_calculate_gbox_cartesian(face_rings[i], &hole_boxes[i - 1]) != LW_SUCCESS ||
					    !gbox_contains_2d(&shell_box, &hole_boxes[i - 1]))
					{
						direct_construction_failed = LW_TRUE;
						break;
					}
				}
			}

			if (!direct_construction_failed)
			{
				GEOSGeometry *geos_shell = NULL;
				const GEOSPreparedGeometry *prep_shell = NULL;
				uint64_t *dsu_parent = NULL;
				int geos_initialized = LW_FALSE;

				if (face_rings[0]->npoints > 64)
				{
					POINTARRAY *shell_rings[1] = {face_rings[0]};
					LWPOLY shell_poly = {
					    .bbox = NULL,
					    .rings = shell_rings,
					    .srid = topo->srid,
					    .flags = lwflags(FLAGS_GET_Z(face_rings[0]->flags),
							     FLAGS_GET_M(face_rings[0]->flags),
							     0),
					    .type = POLYGONTYPE,
					    .pad = {0},
					    .nrings = 1,
					    .maxrings = 1};

					lwgeom_geos_init(lwnotice);
					geos_initialized = LW_TRUE;
					geos_shell = LWGEOM2GEOS((const LWGEOM *)&shell_poly, 0);
					if (geos_shell)
						prep_shell = GEOSPrepare_r(lwgeom_geos_context(), geos_shell);
					if (!prep_shell)
						direct_construction_failed = LW_TRUE;
				}

				if (!direct_construction_failed)
				{
					dsu_parent = lwalloc(sizeof(uint64_t) * (nholes + 1));
					for (i = 0; i <= nholes; ++i)
						dsu_parent[i] = i;

					for (i = 1; i < face_ring_count; ++i)
					{
						uint32_t shell_touch_count = 0;
						if (!_lwt_hole_inside_shell(
							face_rings[0], prep_shell, face_rings[i], &shell_touch_count))
						{
							direct_construction_failed = LW_TRUE;
							break;
						}
						if (shell_touch_count == 1)
						{
							uint64_t r0 = _lwt_dsu_find(dsu_parent, 0);
							uint64_t rh = _lwt_dsu_find(dsu_parent, i);
							if (r0 != rh)
								dsu_parent[rh] = r0;
						}
					}
				}

				if (prep_shell)
					GEOSPreparedGeom_destroy_r(lwgeom_geos_context(), prep_shell);
				if (geos_shell)
					GEOSGeom_destroy_r(lwgeom_geos_context(), geos_shell);

				if (!direct_construction_failed && nholes >= 2)
				{
					if (!_lwt_check_hole_pairs(
						topo, &face_rings[1], hole_boxes, nholes, dsu_parent, &geos_initialized))
						direct_construction_failed = LW_TRUE;
				}

				if (dsu_parent)
					lwfree(dsu_parent);
			}

			if (hole_boxes)
				lwfree(hole_boxes);
		}

		if (direct_construction_failed)
		{
			if (face_rings)
			{
				for (i = 0; i <= buf.minimal_ring_count; ++i)
					if (face_rings[i])
						ptarray_free(face_rings[i]);
				lwfree(face_rings);
			}
			outg = _lwt_FaceByEdges(topo, buf.boundary_edges, num_boundary_edges);
		}
		else
		{
			out = lwpoly_construct(topo->srid, NULL, face_ring_count, face_rings);
			outg = lwpoly_as_lwgeom(out);
		}
	}

	_lwt_release_face_geometry_buffers(&buf);

	if (!outg)
	{
		/* Face did have edges but no polygon could be constructed
		 * with that material, sounds like a corrupted topology..
		 *
		 * We'll return EMPTY, see
		 * https://trac.osgeo.org/postgis/ticket/3221 */
		lwnotice("Corrupted topology: face %" LWTFMT_ELEMID
			 " could not be constructed only from edges "
			 "knowing about it (like edge %" LWTFMT_ELEMID ").",
			 faceid,
			 edgeid);
		out = lwpoly_construct_empty(topo->srid, topo->hasZ, 0);
		return lwpoly_as_lwgeom(out);
	}

	return outg;
}

LWGEOM *
lwt_GetFaceGeometry(LWT_TOPOLOGY *topo, LWT_ELEMID faceid)
{ return _lwt_get_face_geometry(topo, faceid, false); }

LWGEOM *
lwt_GetFaceExteriorRing(LWT_TOPOLOGY *topo, LWT_ELEMID faceid)
{
	LWGEOM *geom = _lwt_get_face_geometry(topo, faceid, true);
	LWGEOM *shell = NULL;

	if (!geom || geom->type == LINETYPE)
		return geom;

	/* The general polygonizer can return an empty polygon or several
	 * polygons for a corrupt face. */
	if (geom->type == POLYGONTYPE)
	{
		LWPOLY *poly = lwgeom_as_lwpoly(geom);
		if (lwpoly_is_empty(poly))
			shell = lwline_as_lwgeom(
			    lwline_construct_empty(poly->srid, lwgeom_has_z(geom), lwgeom_has_m(geom)));
		else
			shell =
			    lwline_as_lwgeom(lwline_construct(poly->srid, NULL, ptarray_clone_deep(poly->rings[0])));
	}
	else if (geom->type == MULTIPOLYGONTYPE)
	{
		LWGEOM *rings = lwmline_as_lwgeom(lwmpoly_exterior_rings(lwgeom_as_lwmpoly(geom)));
		shell = lwgeom_clone_deep(rings);
		lwgeom_free(rings);
	}
	lwgeom_free(geom);
	return shell;
}

/*
 * Check in-memory whether (x, y) lies strictly inside the face bounded by
 * edges[0..numfaceedges-1] (including holes and dangling edges) without any
 * SPI queries or polygonization. Any point within boundary_tol of any edge
 * (including dangling edges) is rejected so returned points strictly satisfy
 * ST_ContainsProperly(face_geom, pt).
 */
static int
_lwt_PointInFaceEdges(LWT_ELEMID faceid,
		      const LWT_ISO_EDGE *edges,
		      uint64_t numfaceedges,
		      double x,
		      double y,
		      double boundary_tol)
{
	POINT2D pt = {x, y};
	double tol_sq = boundary_tol * boundary_tol;
	bool inside = false;
	bool has_boundary = false;

	for (uint64_t k = 0; k < numfaceedges; k++)
	{
		LWLINE *edge = edges[k].geom;
		const GBOX *box;
		const POINTARRAY *pa;
		uint32_t nseg;
		bool is_boundary_edge;

		if (!edge || !edge->points || edge->points->npoints < 2)
			continue;

		is_boundary_edge = (edges[k].face_left != edges[k].face_right) &&
				   (edges[k].face_left == faceid || edges[k].face_right == faceid);
		if (is_boundary_edge)
			has_boundary = true;

		box = lwgeom_get_bbox(lwline_as_lwgeom(edge));
		if (box)
		{
			if (y < box->ymin - boundary_tol || y > box->ymax + boundary_tol)
				continue;
			if (x > box->xmax + boundary_tol)
				continue;
			if (!is_boundary_edge && x < box->xmin - boundary_tol)
				continue;
		}

		pa = edge->points;
		nseg = pa->npoints - 1;
		for (uint32_t s = 0; s < nseg; s++)
		{
			POINT2D p0, p1;
			bool in_extent;
			bool crosses_y;

			getPoint2d_p(pa, s, &p0);
			getPoint2d_p(pa, s + 1, &p1);

			if (distance2d_sqr_pt_seg(&pt, &p0, &p1) <= tol_sq)
				return 0;

			in_extent = lwt_pt_in_extent(&p0, &p1, &pt);
			crosses_y = is_boundary_edge && ((p0.y > y) != (p1.y > y));
			if (in_extent || crosses_y)
			{
				/*
				 * lwt_segment_side_robust(p0, p1, pt) returns the sign of
				 * (pt - p0) x (p1 - p0), which is opposite to (p1 - p0) x (pt - p0):
				 * negative when pt is strictly left of an upward segment (p1.y > p0.y),
				 * positive when pt is strictly left of a downward segment (p1.y < p0.y).
				 */
				int orient = lwt_segment_side_robust(&p0, &p1, &pt);
				if (orient == 0)
					return 0;
				if (crosses_y && ((p1.y > p0.y && orient < 0) || (p1.y < p0.y && orient > 0)))
					inside = !inside;
			}
		}
	}

	return (has_boundary && inside) ? 1 : 0;
}

static int
_lwt_SampleFacePoint(LWT_TOPOLOGY *topo,
		     LWT_ELEMID faceid,
		     const LWT_ISO_EDGE *edges,
		     uint64_t numfaceedges,
		     LWGEOM **out)
{
	enum
	{
		MAX_SAMPLED_EDGES = 8,
		MAX_SAMPLED_SEGMENTS_PER_EDGE = 4,
		MAX_CANDIDATE_CHECKS = 128,
		MAX_PROBES_PER_SEG = 10
	};
	uint64_t edge_step = numfaceedges > MAX_SAMPLED_EDGES ? numfaceedges / MAX_SAMPLED_EDGES : 1;
	uint64_t sampled_edges = 0;
	int candidate_checks = 0;

	*out = NULL;
	for (uint64_t i = 0;
	     i < numfaceedges && sampled_edges < MAX_SAMPLED_EDGES && candidate_checks < MAX_CANDIDATE_CHECKS;)
	{
		LWLINE *edge = edges[i].geom;
		int side;
		if ((edges[i].face_left == faceid && edges[i].face_right == faceid) ||
		    (edges[i].face_left != faceid && edges[i].face_right != faceid) || !edge ||
		    edge->points->npoints < 2)
		{
			i++;
			continue;
		}
		side = edges[i].face_left == faceid ? 1 : -1;
		sampled_edges++;
		i += edge_step;

		uint32_t nseg = edge->points->npoints - 1;
		uint32_t seg_step = nseg > MAX_SAMPLED_SEGMENTS_PER_EDGE ? nseg / MAX_SAMPLED_SEGMENTS_PER_EDGE : 1;
		uint32_t sampled_segs = 0;
		for (uint32_t j = 0; j < nseg && sampled_segs < MAX_SAMPLED_SEGMENTS_PER_EDGE &&
				     candidate_checks < MAX_CANDIDATE_CHECKS;
		     j += seg_step)
		{
			POINT2D p0, p1;
			getPoint2d_p(edge->points, j, &p0);
			getPoint2d_p(edge->points, j + 1, &p1);
			double dx = p1.x - p0.x;
			double dy = p1.y - p0.y;
			double length = hypot(dx, dy);
			if (!(length > 0) || !isfinite(length))
				continue;

			sampled_segs++;
			double mx = p0.x + dx / 2;
			double my = p0.y + dy / 2;
			double nx = -dy / length * side;
			double ny = dx / length * side;
			double offset = length / 8;
			for (int attempt = 0; attempt < MAX_PROBES_PER_SEG && candidate_checks < MAX_CANDIDATE_CHECKS;
			     attempt++, offset /= 2)
			{
				double x = mx + nx * offset;
				double y = my + ny * offset;
				if (!isfinite(x) || !isfinite(y) || (x == mx && y == my))
					break;

				double boundary_tolerance = FP_MAX(1.0, FP_MAX(fabs(x), fabs(y))) * 1e-12;
				if (offset <= boundary_tolerance)
					break;

				candidate_checks++;
				if (_lwt_PointInFaceEdges(faceid, edges, numfaceedges, x, y, boundary_tolerance))
				{
					*out = lwpoint_as_lwgeom(lwpoint_make2d(topo->srid, x, y));
					return 1;
				}
			}
		}
	}
	return 0;
}

LWGEOM *
lwt_GetFacePoint(LWT_TOPOLOGY *topo, LWT_ELEMID faceid)
{
	uint64_t numfaceedges = 1;
	LWT_ISO_EDGE *edges;
	int fields = LWT_COL_EDGE_GEOM | LWT_COL_EDGE_FACE_LEFT | LWT_COL_EDGE_FACE_RIGHT;
	LWGEOM *point = NULL;

	if (faceid == 0)
	{
		lwerror("SQL/MM Spatial exception - universal face has no geometry");
		return NULL;
	}

	edges = lwt_be_getEdgeByFace(topo, &faceid, &numfaceedges, fields, NULL);
	if (numfaceedges == UINT64_MAX)
	{
		PGTOPO_BE_ERROR();
		return NULL;
	}
	if (numfaceedges == 0)
	{
		uint64_t count = 1;
		LWT_ISO_FACE *face = lwt_be_getFaceById(topo, &faceid, &count, LWT_COL_FACE_FACE_ID);
		if (count == UINT64_MAX)
		{
			PGTOPO_BE_ERROR();
			return NULL;
		}
		if (count == 0)
		{
			lwerror("SQL/MM Spatial exception - non-existent face.");
			return NULL;
		}
		lwfree(face);
		if (count > 1)
		{
			lwerror("Corrupted topology: multiple face records have face_id=%" LWTFMT_ELEMID, faceid);
			return NULL;
		}
		lwnotice("Corrupted topology: face %" LWTFMT_ELEMID " has no associated edges.", faceid);
		LWGEOM *empty_face = lwpoly_as_lwgeom(lwpoly_construct_empty(topo->srid, topo->hasZ, 0));
		point = lwgeom_pointonsurface(empty_face);
		lwgeom_free(empty_face);
		return point;
	}

	/*
	 * An edge midpoint offset toward its face is a cheap interior-point
	 * candidate. Validate it strictly in-memory against the face's edges via
	 * Jordan ray-casting and boundary-distance checks to avoid extra SPI
	 * queries and polygonization in the common case.
	 */
	int rc = _lwt_SampleFacePoint(topo, faceid, edges, numfaceedges, &point);
	_lwt_release_edges(edges, numfaceedges);
	if (rc != 0)
		return point;

	/*
	 * Fall back to full face polygonization + PointOnSurface for corrupt
	 * faces or geometries too narrow to admit a sampled offset candidate.
	 */
	LWGEOM *face = lwt_GetFaceGeometry(topo, faceid);
	if (!face)
		return NULL;
	point = lwgeom_pointonsurface(face);
	lwgeom_free(face);
	return point;
}

/* Reverse values in array between "from" and "to" inclusive indexes */
static void
_lwt_ReverseElemidArray(LWT_ELEMID *ary, uint64_t from, uint64_t to)
{
	while (from < to)
	{
		LWT_ELEMID t = ary[from];
		ary[from++] = ary[to];
		ary[to--] = t;
	}
}

/* Rotate values in array between "from" (inclusive)
 * and "to" (exclusive) indexes, so that "rotidx" is
 * the new value at "from" */
static void
_lwt_RotateElemidArray(LWT_ELEMID *ary, uint64_t from, uint64_t to, uint64_t rotidx)
{
	uint64_t bounds[3][2];

	if (rotidx <= from || rotidx >= to)
		return;

	bounds[0][0] = from;
	bounds[0][1] = rotidx - 1;
	bounds[1][0] = rotidx;
	bounds[1][1] = to - 1;
	bounds[2][0] = from;
	bounds[2][1] = to - 1;
	for (uint8_t i = 0; i < 3; ++i)
		_lwt_ReverseElemidArray(ary, bounds[i][0], bounds[i][1]);
}

typedef struct {
	LWT_ELEMID *ids;
	uint64_t num_ids;
	uint8_t rank;
} LWT_FACE_EDGE_RING;

static void
_lwt_release_face_edge_rings(LWT_FACE_EDGE_RING *rings, uint64_t num_rings)
{
	if (rings)
	{
		for (uint64_t i = 0; i < num_rings; ++i)
			lwfree(rings[i].ids);
		lwfree(rings);
	}
}

static int
_lwt_compare_face_edge_ring(const void *a, const void *b)
{
	const LWT_FACE_EDGE_RING *ra = a;
	const LWT_FACE_EDGE_RING *rb = b;
	LWT_ELEMID ida;
	LWT_ELEMID idb;

	if (ra->rank != rb->rank)
		return ra->rank < rb->rank ? -1 : 1;

	ida = llabs(ra->ids[0]);
	idb = llabs(rb->ids[0]);
	if (ida != idb)
		return ida < idb ? -1 : 1;

	if (ra->ids[0] != rb->ids[0])
		return ra->ids[0] < rb->ids[0] ? -1 : 1;

	return 0;
}

static void
_lwt_scroll_ring_to_min_edge(LWT_ELEMID *ary, uint64_t from, uint64_t to)
{
	LWT_ELEMID minid = 0;
	uint64_t minidx = from;

	if (to - from <= 1)
		return;

	for (uint64_t k = from; k < to; ++k)
	{
		LWT_ELEMID id = llabs(ary[k]);
		if (!minid || id < minid)
		{
			minid = id;
			minidx = k;
		}
	}
	if (minidx != from)
		_lwt_RotateElemidArray(ary, from, to, minidx);
}

/*
 * Walk a directed face ring: check that every half-edge lies on face_id and
 * is walked once (marking visited[]), that nodes and endpoints chain into a
 * closed ring, and stream the ring vertices into acc. Sets *nonfinite when a
 * vertex cannot be streamed, leaving the orientation to the caller.
 *
 * Walking directed topology links directly avoids polygonize vertex
 * deduplication, which previously caused vertex-count advances in
 * lwt_GetFaceEdges to skip edges containing repeated consecutive vertices.
 *
 * The caller owns acc and clears it once, whatever this returns.
 */
static bool
_lwt_walk_face_ring(const LWT_ELEMID *ring_ids,
		    uint64_t num_ring_edges,
		    const LWT_ISO_EDGE *edges,
		    uint64_t numfaceedges,
		    LWT_ELEMID face_id,
		    uint8_t *visited,
		    LWT_ORIENT_ACC *acc,
		    bool *nonfinite)
{
	LWT_ELEMID first_snode = 0;
	LWT_ELEMID prev_enode = 0;
	uint8_t first_flags = 0;
	const POINT2D *first_pt = NULL;
	const POINT2D *prev_end = NULL;

	for (uint64_t k = 0; k < num_ring_edges; ++k)
	{
		LWT_ELEMID se = ring_ids[k];
		LWT_ELEMID absid = llabs(se);
		const LWT_ISO_EDGE *edge = _lwt_find_edge_by_id(edges, numfaceedges, absid);
		ptrdiff_t idx;
		LWT_ELEMID side_face;
		uint8_t side_bit;
		LWT_ELEMID snode;
		LWT_ELEMID enode;
		const POINTARRAY *edge_points;
		const POINT2D *edge_start;
		const POINT2D *edge_end;

		if (!edge || !edge->geom || !edge->geom->points || edge->geom->points->npoints < 2)
		{
			return false;
		}

		idx = edge - edges;
		if (se > 0)
		{
			side_face = edge->face_left;
			side_bit = 0x01;
			snode = edge->start_node;
			enode = edge->end_node;
		}
		else
		{
			side_face = edge->face_right;
			side_bit = 0x02;
			snode = edge->end_node;
			enode = edge->start_node;
		}
		if (side_face != face_id || (visited[idx] & side_bit))
		{
			return false;
		}
		visited[idx] |= side_bit;

		if (snode <= 0 || enode <= 0 || (k > 0 && snode != prev_enode))
		{
			return false;
		}
		if (k == 0)
			first_snode = snode;
		prev_enode = enode;

		edge_points = edge->geom->points;
		if (se > 0)
		{
			edge_start = getPoint2d_cp(edge_points, 0);
			edge_end = getPoint2d_cp(edge_points, edge_points->npoints - 1);
		}
		else
		{
			edge_start = getPoint2d_cp(edge_points, edge_points->npoints - 1);
			edge_end = getPoint2d_cp(edge_points, 0);
		}

		if (k == 0)
		{
			first_flags = edge_points->flags;
			first_pt = edge_start;
		}
		else if (FLAGS_GET_ZM(first_flags) != FLAGS_GET_ZM(edge_points->flags) ||
			 !P2D_SAME_STRICT(prev_end, edge_start))
		{
			return false;
		}
		prev_end = edge_end;

		/* Stream orientation directly over edge vertices without allocating a merged POINTARRAY. */
		if (!*nonfinite)
		{
			if (se > 0)
			{
				uint32_t j_start = (k == 0) ? 0 : 1;
				for (uint32_t j = j_start; j < edge_points->npoints; ++j)
				{
					if (!_lwt_orient_acc_push(acc, getPoint2d_cp(edge_points, j)))
					{
						*nonfinite = true;
						break;
					}
				}
			}
			else
			{
				uint32_t j_start = (k == 0) ? (edge_points->npoints - 1) : (edge_points->npoints - 2);
				for (uint32_t j = j_start;; --j)
				{
					if (!_lwt_orient_acc_push(acc, getPoint2d_cp(edge_points, j)))
					{
						*nonfinite = true;
						break;
					}
					if (j == 0)
						break;
				}
			}
		}
	}

	/* Same numeric comparison as the joins above, so -0 closes against 0. */
	return prev_enode == first_snode && P2D_SAME_STRICT(first_pt, prev_end);
}

/*
 * Validate a directed face ring (see _lwt_walk_face_ring), classify it as
 * shell, hole or zero-area, and scroll ring_ids so its smallest absolute
 * edge_id appears first.
 */
static bool
_lwt_classify_and_scroll_face_ring(LWT_ELEMID *ring_ids,
				   uint64_t num_ring_edges,
				   const LWT_ISO_EDGE *edges,
				   uint64_t numfaceedges,
				   LWT_ELEMID face_id,
				   uint8_t *visited,
				   uint8_t *rank_out)
{
	LWT_ORIENT_ACC acc;
	bool nonfinite = false;
	bool ok;
	int orient = 0;

	if (!num_ring_edges)
		return false;

	_lwt_orient_acc_init(&acc);
	ok = _lwt_walk_face_ring(ring_ids, num_ring_edges, edges, numfaceedges, face_id, visited, &acc, &nonfinite);
	if (ok && !nonfinite)
		orient = _lwt_orient_acc_finish(&acc);
	_lwt_orient_acc_clear(&acc);
	if (!ok)
		return false;

	if (nonfinite)
	{
		LWT_RING_EDGE_IDS ring_desc = {ring_ids, num_ring_edges};
		POINTARRAY *pa = _lwt_make_ring_pointarray(&ring_desc, edges, numfaceedges, NULL);

		if (!pa)
			return false;
		orient = _lwt_TopoRingOrientation(pa);
		ptarray_free(pa);
	}

	/* Bounded faces list CCW shell first; universal face lists CW outer rings first. */
	if (face_id != 0)
		*rank_out = orient > 0 ? 0 : (orient < 0 ? 1 : 2);
	else
		*rank_out = orient < 0 ? 0 : (orient > 0 ? 1 : 2);

	_lwt_scroll_ring_to_min_edge(ring_ids, 0, num_ring_edges);

	return true;
}

/*
 * Attempt to derive ordered signed face edges directly from directed topology
 * links (next_left_edge / next_right_edge / face_left / face_right).
 *
 * Returns:
 *   >= 0  number of signed edge IDs written to *out
 *   -1    directed links cannot build the face (e.g. unlinked AddEdge+AddFace
 *         topologies or broken links); caller may fall back to polygonization
 *   -2    hard error (lwerror already raised)
 */
static int
_lwt_GetFaceEdgesByLinks(const LWT_ISO_EDGE *edges, uint64_t numfaceedges, LWT_ELEMID face_id, LWT_ELEMID **out)
{
	uint8_t *visited = lwalloc(sizeof(uint8_t) * numfaceedges);
	LWT_FACE_EDGE_RING *rings = NULL;
	uint64_t num_rings = 0;
	uint64_t rings_cap = 0;
	uint64_t total_edges = 0;
	uint64_t max_edges = INT_MAX;
	int ret = 0;

	memset(visited, 0, sizeof(uint8_t) * numfaceedges);

	for (uint64_t i = 0; i < numfaceedges && ret == 0; ++i)
	{
		LWT_ELEMID seeds[2];
		uint8_t nseeds = 0;

		/* Dangling edges have face_id on both sides, so walk both directed sides. */
		if (edges[i].face_left == face_id && !(visited[i] & 0x01))
			seeds[nseeds++] = edges[i].edge_id;
		if (edges[i].face_right == face_id && !(visited[i] & 0x02))
			seeds[nseeds++] = -edges[i].edge_id;

		for (uint8_t s = 0; s < nseeds; ++s)
		{
			LWT_ELEMID seed = seeds[s];
			uint8_t seed_bit = seed > 0 ? 0x01 : 0x02;
			uint64_t num_ring_edges = 0;
			LWT_ELEMID *ring_ids;
			uint8_t rank = 0;

			/* A prior seed in this edge (e.g., an isolated excursion) may visit the opposite side. */
			if (visited[i] & seed_bit)
				continue;

			ring_ids = _lwt_get_ring_edges_from_edges(edges, numfaceedges, seed, &num_ring_edges);
			if (!ring_ids || !num_ring_edges ||
			    !_lwt_classify_and_scroll_face_ring(
				ring_ids, num_ring_edges, edges, numfaceedges, face_id, visited, &rank))
			{
				if (ring_ids)
					lwfree(ring_ids);
				ret = -1;
				break;
			}

			if (num_rings == rings_cap)
			{
				rings_cap = rings_cap ? rings_cap * 2 : 4;
				rings = rings ? lwrealloc(rings, sizeof(LWT_FACE_EDGE_RING) * rings_cap)
					      : lwalloc(sizeof(LWT_FACE_EDGE_RING) * rings_cap);
			}
			rings[num_rings].ids = ring_ids;
			rings[num_rings].num_ids = num_ring_edges;
			rings[num_rings].rank = rank;
			++num_rings;

			if (total_edges > UINT64_MAX - num_ring_edges || total_edges + num_ring_edges > max_edges)
			{
				lwerror("Too many edges in face %" LWTFMT_ELEMID, face_id);
				ret = -2;
				break;
			}
			total_edges += num_ring_edges;
		}
	}

	if (ret == 0 && total_edges > 0)
	{
		LWT_ELEMID *seid = lwalloc(sizeof(LWT_ELEMID) * total_edges);
		uint64_t pos = 0;

		if (num_rings > 1)
			qsort(rings, num_rings, sizeof(LWT_FACE_EDGE_RING), _lwt_compare_face_edge_ring);

		for (uint64_t r = 0; r < num_rings; ++r)
		{
			memcpy(seid + pos, rings[r].ids, sizeof(LWT_ELEMID) * rings[r].num_ids);
			pos += rings[r].num_ids;
		}
		*out = seid;
		ret = total_edges;
	}

	_lwt_release_face_edge_rings(rings, num_rings);
	lwfree(visited);
	return ret;
}

static bool
_lwt_EdgeMatchesRing(const POINTARRAY *ring, uint32_t from, const POINTARRAY *epa, bool forward)
{
	POINT2D p1, pt, p2;
	uint32_t n = epa->npoints;

	getPoint2d_p(ring, from, &p1);
	getPoint2d_p(epa, forward ? 0 : n - 1, &p2);
	if (!P2D_SAME_STRICT(&p1, &p2))
		return false;

	getPoint2d_p(ring, from + 1, &pt);
	for (uint32_t step = 1; step < n; ++step)
	{
		getPoint2d_p(epa, forward ? step : n - 1 - step, &p2);
		if (P2D_SAME_STRICT(&p1, &p2))
			continue;
		return P2D_SAME_STRICT(&pt, &p2);
	}
	return false;
}

static bool
_lwt_FindNextRingEdge(const POINTARRAY *ring,
		      uint32_t from,
		      const LWT_ISO_EDGE *edges,
		      uint64_t numedges,
		      uint64_t *edgeno_out,
		      bool *forward)
{
	for (uint64_t i = 0; i < numedges; ++i)
	{
		const LWT_ISO_EDGE *isoe = &(edges[i]);
		POINTARRAY *epa;

		if (isoe->face_left == isoe->face_right || !isoe->geom || !isoe->geom->points)
			continue;
		epa = isoe->geom->points;
		if (epa->npoints < 2)
			continue;

		if (_lwt_EdgeMatchesRing(ring, from, epa, true))
		{
			*edgeno_out = i;
			*forward = true;
			return true;
		}
		if (_lwt_EdgeMatchesRing(ring, from, epa, false))
		{
			*edgeno_out = i;
			*forward = false;
			return true;
		}
	}

	return false;
}

static uint32_t
_lwt_AdvanceRingVertex(const POINTARRAY *ring, uint32_t j, const POINTARRAY *epa, bool forward)
{
	uint32_t n = epa->npoints;

	for (uint32_t step = 1; step < n && j + 1 < ring->npoints; ++step)
	{
		uint32_t eidx = forward ? step : (n - 1 - step);
		POINT2D ep, cur, next;

		getPoint2d_p(epa, eidx, &ep);
		getPoint2d_p(ring, j + 1, &next);
		if (P2D_SAME_STRICT(&ep, &next))
		{
			++j;
			continue;
		}
		getPoint2d_p(ring, j, &cur);
		if (P2D_SAME_STRICT(&ep, &cur))
			continue;
		break;
	}
	return j;
}

static int
_lwt_GetFaceEdgesByPolygonize(LWT_TOPOLOGY *topo,
			      LWT_ISO_EDGE *edges,
			      uint64_t numfaceedges,
			      LWT_ELEMID face_id,
			      LWT_ELEMID **out)
{
	LWGEOM *face = _lwt_FaceByEdges(topo, edges, numfaceedges);
	LWPOLY *facepoly;
	LWT_ELEMID *seid;
	uint64_t nseid = 0;
	uint64_t prevseid = 0;

	if (!face)
	{
		lwerror("Corrupted topology: unable to build geometry of face %" LWTFMT_ELEMID " from its %" PRIu64
			" edges",
			face_id,
			numfaceedges);
		return -1;
	}

	if (lwgeom_is_empty(face))
	{
		lwgeom_free(face);
		return 0;
	}

	if (face_id)
		lwgeom_reverse_in_place(face);

	facepoly = lwgeom_as_lwpoly(face);
	if (!facepoly)
	{
		lwgeom_free(face);
		lwerror("Geometry of face %" LWTFMT_ELEMID " is not a polygon", face_id);
		return -1;
	}

	seid = lwalloc(sizeof(LWT_ELEMID) * numfaceedges);

	for (uint32_t i = 0; i < facepoly->nrings; ++i)
	{
		const POINTARRAY *ring = facepoly->rings[i];
		uint32_t j = 0;

		while (ring->npoints > 1 && j < ring->npoints - 1)
		{
			bool forward = true;
			uint64_t edgeno = 0;
			LWT_ISO_EDGE *nextedge;
			uint32_t nextj = 0;

			if (!_lwt_FindNextRingEdge(ring, j, edges, numfaceedges, &edgeno, &forward))
			{
				lwgeom_free(face);
				lwfree(seid);
				lwerror("No edge (among %" PRIu64
					") found to be defining geometry of face %" LWTFMT_ELEMID,
					numfaceedges,
					face_id);
				return -1;
			}

			nextedge = &(edges[edgeno]);
			nextj = _lwt_AdvanceRingVertex(ring, j, nextedge->geom->points, forward);
			if (nextj <= j)
			{
				lwgeom_free(face);
				lwfree(seid);
				lwerror("Corrupted topology: unable to advance along face %" LWTFMT_ELEMID " ring",
					face_id);
				return -1;
			}
			j = nextj;

			seid[nseid++] = nextedge->face_left == face_id ? nextedge->edge_id : -nextedge->edge_id;
			nextedge->face_left = nextedge->face_right = -1;
		}

		_lwt_scroll_ring_to_min_edge(seid, prevseid, nseid);
		prevseid = nseid;
	}

	lwgeom_free(face);
	*out = seid;
	return nseid;
}

int
lwt_GetFaceEdges(LWT_TOPOLOGY *topo, LWT_ELEMID face_id, LWT_ELEMID **out)
{
	LWT_ISO_EDGE *edges;
	uint64_t numfaceedges = 1;
	int fields = LWT_COL_EDGE_EDGE_ID | LWT_COL_EDGE_START_NODE | LWT_COL_EDGE_END_NODE | LWT_COL_EDGE_FACE_LEFT |
		     LWT_COL_EDGE_FACE_RIGHT | LWT_COL_EDGE_NEXT_LEFT | LWT_COL_EDGE_NEXT_RIGHT | LWT_COL_EDGE_GEOM;
	int rc;

	*out = NULL;

	/* Get list of face edges */
	edges = lwt_be_getEdgeByFace(topo, &face_id, &numfaceedges, fields, NULL);
	if (numfaceedges == UINT64_MAX)
	{
		PGTOPO_BE_ERROR();
		return -1;
	}
	if (!numfaceedges)
		return 0; /* no edges in output */
	LWDEBUGF(1, "lwt_GetFaceEdges: lwt_be_getEdgeByFace returned %" PRIu64 " edges", numfaceedges);

	qsort(edges, numfaceedges, sizeof(LWT_ISO_EDGE), _lwt_compare_edge_id);

	rc = _lwt_GetFaceEdgesByLinks(edges, numfaceedges, face_id, out);
	if (rc == -1)
		rc = _lwt_GetFaceEdgesByPolygonize(topo, edges, numfaceedges, face_id, out);
	else if (rc == -2)
		rc = -1;

	_lwt_release_edges(edges, numfaceedges);
	return rc;
}

/*
 * Recompute and persist MBRs for unique bounded faces (face_id > 0).
 */
static int
_lwt_UpdateFaceMBRs(LWT_TOPOLOGY *topo, const LWT_ELEMID *face_ids, size_t n_faces)
{
	LWT_ISO_FACE *faces;
	size_t n_update = 0;
	int status = 0;

	if (!face_ids || !n_faces)
		return 0;

	faces = lwalloc(sizeof(LWT_ISO_FACE) * n_faces);
	for (size_t i = 0; i < n_faces && status == 0; ++i)
	{
		LWT_ELEMID fid = face_ids[i];
		bool seen = false;
		GBOX *updated_box;

		if (fid <= 0)
			continue;
		for (size_t j = 0; j < n_update; ++j)
		{
			if (faces[j].face_id == fid)
			{
				seen = true;
				break;
			}
		}
		if (seen)
			continue;

		updated_box = lwt_be_computeFaceMBR(topo, fid);
		if (!updated_box)
		{
			lwerror("Corrupted topology: face %" LWTFMT_ELEMID " has no bbox", fid);
			status = -1;
			break;
		}
		faces[n_update].face_id = fid;
		faces[n_update].mbr = updated_box;
		n_update++;
	}

	if (status == 0 && n_update)
	{
		uint64_t updated_faces = lwt_be_updateFacesById(topo, faces, n_update);
		if (updated_faces == UINT64_MAX)
		{
			PGTOPO_BE_ERROR();
			status = -1;
		}
		else if (updated_faces != n_update)
		{
			lwerror(
			    "Unexpected error: %" PRIu64 " faces updated when expecting %zu", updated_faces, n_update);
			status = -1;
		}
	}

	for (size_t j = 0; j < n_update; ++j)
		lwfree(faces[j].mbr);
	lwfree(faces);
	return status;
}

static int
_lwt_ChangeEdgeGeom_internal(LWT_TOPOLOGY *topo,
			     LWT_ELEMID edge_id,
			     LWLINE *geom,
			     const LWT_ISO_EDGE *cosnapped,
			     uint64_t num_cosnapped,
			     const LWPOINT *snap_pt,
			     double snap_tol)
{
	LWT_ISO_EDGE *oldedge;
	LWT_ISO_EDGE newedge;
	POINT2D p1, p2, pt;
	uint64_t i;
	int isclosed = 0;
	int leftRingIsCCW = -1;

	/* curve must be simple */
	if (!lwgeom_is_simple(lwline_as_lwgeom(geom)))
	{
		lwerror("SQL/MM Spatial exception - curve not simple");
		return -1;
	}

	i = 1;
	oldedge = lwt_be_getEdgeById(topo, &edge_id, &i, LWT_COL_EDGE_ALL);
	if (!oldedge)
	{
		LWDEBUGF(1,
			 "lwt_ChangeEdgeGeom: "
			 "lwt_be_getEdgeById returned NULL and set i=%" PRIu64 "",
			 i);
		if (i == UINT64_MAX)
		{
			PGTOPO_BE_ERROR();
			return -1;
		}
		else if (i == 0)
		{
			lwerror("SQL/MM Spatial exception - non-existent edge %" LWTFMT_ELEMID, edge_id);
			return -1;
		}
		else
		{
			lwerror(
			    "Backend coding error: getEdgeById callback returned NULL "
			    "but numelements output parameter has value %" PRIu64
			    " "
			    "(expected 0 or 1)",
			    i);
			return -1;
		}
	}

	LWDEBUGF(1,
		 "lwt_ChangeEdgeGeom: "
		 "old edge has %d points, new edge has %d points",
		 oldedge->geom->points->npoints,
		 geom->points->npoints);

	/*
	 * e) Check StartPoint consistency
	 */
	getPoint2d_p(oldedge->geom->points, 0, &p1);
	getPoint2d_p(geom->points, 0, &pt);
	if (!P2D_SAME_STRICT(&p1, &pt))
	{
		_lwt_release_edges(oldedge, 1);
		lwerror(
		    "SQL/MM Spatial exception - "
		    "start node not geometry start point.");
		return -1;
	}

	/*
	 * f) Check EndPoint consistency
	 */
	if (oldedge->geom->points->npoints < 2)
	{
		_lwt_release_edges(oldedge, 1);
		lwerror("Corrupted topology: edge %" LWTFMT_ELEMID " has less than 2 vertices", oldedge->edge_id);
		return -1;
	}
	getPoint2d_p(oldedge->geom->points, oldedge->geom->points->npoints - 1, &p2);
	if (geom->points->npoints < 2)
	{
		_lwt_release_edges(oldedge, 1);
		lwerror("Invalid edge: less than 2 vertices");
		return -1;
	}
	getPoint2d_p(geom->points, geom->points->npoints - 1, &pt);
	if (!P2D_SAME_STRICT(&pt, &p2))
	{
		_lwt_release_edges(oldedge, 1);
		lwerror(
		    "SQL/MM Spatial exception - "
		    "end node not geometry end point.");
		return -1;
	}

	/* Not in the specs:
	 * if the edge is closed, check we didn't change winding !
	 *       (should be part of isomorphism checking)
	 */
	if (oldedge->start_node == oldedge->end_node)
	{
		isclosed = 1;
#if 1 /* TODO: this is actually bogus as a test */
		/* check for valid edge (distinct vertices must exist) */
		if (!_lwt_GetInteriorEdgePoint(geom, &pt))
		{
			_lwt_release_edges(oldedge, 1);
			lwerror("Invalid edge (no two distinct vertices exist)");
			return -1;
		}
#endif

		if (ptarray_isccw(oldedge->geom->points) != ptarray_isccw(geom->points))
		{
			_lwt_release_edges(oldedge, 1);
			lwerror("Edge twist at node POINT(%g %g)", p1.x, p1.y);
			return -1;
		}
	}

	GBOX changed_new_box, mbox;
	bool has_2d_change =
	    _lwt_ComputeChangedEdgeBoxes(oldedge->geom->points, geom->points, NULL, &changed_new_box, &mbox);

	if (has_2d_change &&
	    _lwt_CheckEdgeCrossing_cosnapped(topo,
					     oldedge->start_node,
					     oldedge->end_node,
					     geom,
					     edge_id,
					     cosnapped,
					     num_cosnapped,
					     snap_pt,
					     snap_tol,
					     &changed_new_box))
	{
		/* would have called lwerror already, leaking :( */
		_lwt_release_edges(oldedge, 1);
		return -1;
	}

	LWDEBUG(1,
		"lwt_ChangeEdgeGeom: "
		"edge crossing check passed ");

	/*
	 * Not in the specs:
	 * Check topological isomorphism
	 */

	/* Check that the "motion range" doesn't include any node */
	LWT_ISO_NODE *nodes = NULL;
	uint64_t numnodes = 0;
	if (has_2d_change)
	{
		nodes = lwt_be_getNodeWithinBox2D(topo, &mbox, &numnodes, LWT_COL_NODE_ALL, 0);
		LWDEBUGF(1, "lwt_be_getNodeWithinBox2D returned %" PRIu64 " nodes", numnodes);
		if (numnodes == UINT64_MAX)
		{
			_lwt_release_edges(oldedge, 1);
			PGTOPO_BE_ERROR();
			return -1;
		}
	}
	/* Sweeping isolated nodes in face 0 does not change their face. */
	const int isolated_in_universal_face = oldedge->face_left == 0 && oldedge->face_right == 0 &&
					       oldedge->next_left == -edge_id && oldedge->next_right == edge_id;
	// 3. if any node beside endnodes are found:
	if (numnodes > (1 + isclosed ? 0 : 1))
	{
		{
			//   3.2. bail out if any node is in one and not the other
			for (i = 0; i < numnodes; ++i)
			{
				LWT_ISO_NODE *n = &(nodes[i]);
				if (n->node_id == oldedge->start_node)
					continue;
				if (n->node_id == oldedge->end_node)
					continue;
				if (isolated_in_universal_face && n->containing_face == 0)
					continue;
				const POINT2D *pt = getPoint2d_cp(n->geom->point, 0);
				int ocont = ptarray_contains_point_partial(oldedge->geom->points, pt, isclosed, NULL) ==
					    LW_INSIDE;
				int ncont =
				    ptarray_contains_point_partial(geom->points, pt, isclosed, NULL) == LW_INSIDE;
				if (ocont != ncont)
				{
					size_t sz;
					char *wkt = lwgeom_to_wkt(lwpoint_as_lwgeom(n->geom), WKT_ISO, 15, &sz);
					_lwt_release_nodes(nodes, numnodes);
					lwerror("Edge motion collision at %s", wkt);
					lwfree(wkt); /* would not necessarely reach this point */
					return -1;
				}
			}
		}
	}
	if (numnodes)
		_lwt_release_nodes(nodes, numnodes);

	LWDEBUG(1, "nodes containment check passed");

	/*
	 * Check edge adjacency before
	 * TODO: can be optimized to gather azimuths of all edge ends once
	 */

	LWT_ELEMID *skip_start_sids = NULL;
	LWT_ELEMID *skip_end_sids = NULL;
	size_t n_skip_start = 0;
	size_t n_skip_end = 0;
	if (num_cosnapped > 0 && snap_pt)
	{
		skip_start_sids = lwalloc(sizeof(LWT_ELEMID) * 2 * num_cosnapped);
		skip_end_sids = lwalloc(sizeof(LWT_ELEMID) * 2 * num_cosnapped);
		for (uint64_t ci = 0; ci < num_cosnapped; ++ci)
		{
			const LWT_ISO_EDGE *co = &cosnapped[ci];
			bool shares_start =
			    (co->start_node == oldedge->start_node || co->end_node == oldedge->start_node);
			bool shares_end =
			    (co->start_node == oldedge->end_node || co->end_node == oldedge->end_node);
			if (!shares_start && !shares_end)
				continue;
			bool ms = false, me = false;
			if (!_lwt_CanDeferCosnappedCrossing(geom, co, snap_pt, snap_tol, &ms, &me))
				continue;
			if (ms)
			{
				if (co->start_node == oldedge->start_node)
					skip_start_sids[n_skip_start++] = co->edge_id;
				if (co->end_node == oldedge->start_node)
					skip_start_sids[n_skip_start++] = -co->edge_id;
			}
			if (me)
			{
				if (co->start_node == oldedge->end_node)
					skip_end_sids[n_skip_end++] = co->edge_id;
				if (co->end_node == oldedge->end_node)
					skip_end_sids[n_skip_end++] = -co->edge_id;
			}
		}
	}

	edgeend span_pre, epan_pre;
	/* initialize span_pre and epan_pre with existing edge */
	int res = _lwt_InitEdgeEndByLine(&span_pre, &epan_pre, oldedge->geom, &p1, &p2);
	if (res)
	{
		if (skip_start_sids)
			lwfree(skip_start_sids);
		if (skip_end_sids)
			lwfree(skip_end_sids);
		return -1; /* lwerror should have been raised */
	}
	_lwt_FindAdjacentEdges_skip(
	    topo, oldedge->start_node, &span_pre, isclosed ? &epan_pre : NULL, edge_id, skip_start_sids, n_skip_start);
	_lwt_FindAdjacentEdges_skip(
	    topo, oldedge->end_node, &epan_pre, isclosed ? &span_pre : NULL, edge_id, skip_end_sids, n_skip_end);

	LWDEBUGF(1,
		 "edges adjacent to old edge are %" LWTFMT_ELEMID " and %" LWTFMT_ELEMID
		 " (first point), %" LWTFMT_ELEMID " and %" LWTFMT_ELEMID " (last point)",
		 span_pre.nextCW,
		 span_pre.nextCCW,
		 epan_pre.nextCW,
		 epan_pre.nextCCW);

	/* If the same edge is both on CW and CCW direction on both start
	 * and end points we need to verify winding of the left and right
	 * rings to verify we didn't twist.
	 * See https://trac.osgeo.org/postgis/ticket/5787
	 *
	 * NOTE: this could probably replace the "isclosed" test.
	 *
	 * NOTE: if either start or end node had different CW and CCW
	 *       edges a twist would be caught in the previous check.
	 */
	uint64_t twist_ring_num = 0;
	LWT_ELEMID *twist_ring_edges = NULL;

	if (!isclosed && oldedge->face_left != oldedge->face_right && span_pre.nextCW != 0 &&
	    span_pre.nextCW == span_pre.nextCCW && epan_pre.nextCW != 0 && epan_pre.nextCW == epan_pre.nextCCW)
	{
		{
			LWPOLY *shell;

			LWDEBUG(1, "Twist check before");
			twist_ring_edges = lwt_be_getRingEdges(topo, edge_id, &twist_ring_num, 0);
			/* Get winding of left face ring */
			if (!twist_ring_edges)
			{
				if (skip_start_sids)
					lwfree(skip_start_sids);
				if (skip_end_sids)
					lwfree(skip_end_sids);
				// PGTOPO_BE_ERRORF("no ring edges for edge %" LWTFMT_ELEMID, sedge);
				PGTOPO_BE_ERROR();
				return -1;
			}
			LWDEBUGF(1, "getRingEdges returned %" PRIu64 " edges", twist_ring_num);

			shell = _lwt_MakeRingShell(topo, twist_ring_edges, twist_ring_num, &leftRingIsCCW, NULL);
			lwpoly_free(shell); /* TODO: don't build it at all */

			LWDEBUGF(1,
				 "Ring of edge %" LWTFMT_ELEMID " is %sclockwise",
				 edge_id,
				 leftRingIsCCW ? "counter" : "");
		}
	}

	/* update edge geometry */
	newedge.edge_id = edge_id;
	newedge.geom = geom;
	res = lwt_be_updateEdgesById(topo, &newedge, 1, LWT_COL_EDGE_GEOM);
	if (res == -1)
	{
		if (twist_ring_edges)
			lwfree(twist_ring_edges);
		if (skip_start_sids)
			lwfree(skip_start_sids);
		if (skip_end_sids)
			lwfree(skip_end_sids);
		_lwt_release_edges(oldedge, 1);
		PGTOPO_BE_ERROR();
		return -1;
	}
	if (!res)
	{
		if (twist_ring_edges)
			lwfree(twist_ring_edges);
		if (skip_start_sids)
			lwfree(skip_start_sids);
		if (skip_end_sids)
			lwfree(skip_end_sids);
		_lwt_release_edges(oldedge, 1);
		lwerror("Unexpected error: %" PRIu64 " edges updated when expecting 1", i);
		return -1;
	}

	/*
	 * Check edge adjacency after
	 */
	edgeend span_post, epan_post;
	/* initialize span_post and epan_post */
	res = _lwt_InitEdgeEndByLine(&span_post, &epan_post, geom, &p1, &p2);
	if (res)
	{
		if (twist_ring_edges)
			lwfree(twist_ring_edges);
		if (skip_start_sids)
			lwfree(skip_start_sids);
		if (skip_end_sids)
			lwfree(skip_end_sids);
		return -1; /* lwerror should have been raised */
	}
	_lwt_FindAdjacentEdges_skip(
	    topo, oldedge->start_node, &span_post, isclosed ? &epan_post : NULL, edge_id, skip_start_sids, n_skip_start);
	_lwt_FindAdjacentEdges_skip(
	    topo, oldedge->end_node, &epan_post, isclosed ? &span_post : NULL, edge_id, skip_end_sids, n_skip_end);
	if (skip_start_sids)
		lwfree(skip_start_sids);
	if (skip_end_sids)
		lwfree(skip_end_sids);

	LWDEBUGF(1,
		 "edges adjacent to new edge are %" LWTFMT_ELEMID " and %" LWTFMT_ELEMID
		 " (first point), %" LWTFMT_ELEMID " and %" LWTFMT_ELEMID " (last point)",
		 span_pre.nextCW,
		 span_pre.nextCCW,
		 epan_pre.nextCW,
		 epan_pre.nextCCW);

	/* Bail out if next CW or CCW edge on start node changed */
	if (span_pre.nextCW != span_post.nextCW || span_pre.nextCCW != span_post.nextCCW)
	{
		{
			LWT_ELEMID nid = oldedge->start_node;
			if (twist_ring_edges)
				lwfree(twist_ring_edges);
			_lwt_release_edges(oldedge, 1);
			lwerror("Edge changed disposition around start node %" LWTFMT_ELEMID, nid);
			return -1;
		}
	}

	/* Bail out if next CW or CCW edge on end node changed */
	if (epan_pre.nextCW != epan_post.nextCW || epan_pre.nextCCW != epan_post.nextCCW)
	{
		{
			LWT_ELEMID nid = oldedge->end_node;
			if (twist_ring_edges)
				lwfree(twist_ring_edges);
			_lwt_release_edges(oldedge, 1);
			lwerror("Edge changed disposition around end node %" LWTFMT_ELEMID, nid);
			return -1;
		}
	}

	/* Check winding of left face ring did not change */
	if (leftRingIsCCW != -1)
	{
		{
			int isCCW;

			LWDEBUG(1, "Twist check after");
			if (_lwt_RingWindingWithReplacement(
				topo, edge_id, geom, twist_ring_edges, twist_ring_num, &isCCW) < 0)
			{
				lwfree(twist_ring_edges);
				_lwt_release_edges(oldedge, 1);
				return -1;
			}
			lwfree(twist_ring_edges);
			twist_ring_edges = NULL;

			if (isCCW != leftRingIsCCW)
			{
				_lwt_release_edges(oldedge, 1);
				lwerror("Edge ring changes winding");
				return -1;
			}
		}
	}

	/*
	-- Update faces MBR of left and right faces
	-- TODO: think about ways to optimize this part, like see if
	--       the old edge geometry participated in the definition
	--       of the current MBR (for shrinking) or the new edge MBR
	--       would be larger than the old face MBR...
	--
	*/
	LWGEOM *oldgeom = lwline_as_lwgeom(oldedge->geom);
	LWGEOM *newgeom = lwline_as_lwgeom(geom);
	lwgeom_refresh_bbox(oldgeom); /* Ensure we use a fit mbr, see #5709 -- TODO: fix this at lower level */
	lwgeom_refresh_bbox(newgeom); /* Ensure we use a fit mbr, see #5709 -- TODO: fix this at lower level */
	const GBOX *oldbox = lwgeom_get_bbox(oldgeom);
	const GBOX *newbox = lwgeom_get_bbox(newgeom);
	if (!gbox_same(oldbox, newbox))
	{
		LWT_ELEMID face_ids[2] = {oldedge->face_left, oldedge->face_right};
		if (_lwt_UpdateFaceMBRs(topo, face_ids, 2) < 0)
		{
			_lwt_release_edges(oldedge, 1);
			return -1;
		}
	}
	else
	{
		LWDEBUG(1, "BBOX of changed edge did not change");
	}

	LWDEBUG(1, "all done, cleaning up edges");

	_lwt_release_edges(oldedge, 1);
	return 0; /* success */
}

int
lwt_ChangeEdgeGeom(LWT_TOPOLOGY *topo, LWT_ELEMID edge_id, LWLINE *geom)
{
	return _lwt_ChangeEdgeGeom_internal(topo, edge_id, geom, NULL, 0, NULL, 0.0);
}

/* Only return CONTAINING_FACE in the node object */
static LWT_ISO_NODE *
_lwt_GetIsoNode(LWT_TOPOLOGY *topo, LWT_ELEMID nid)
{
	LWT_ISO_NODE *node;
	uint64_t n = 1;

	node = lwt_be_getNodeById(topo, &nid, &n, LWT_COL_NODE_CONTAINING_FACE);
	if (n == UINT64_MAX)
	{
		PGTOPO_BE_ERROR();
		return 0;
	}
	if (n < 1)
	{
		lwerror("SQL/MM Spatial exception - non-existent node");
		return 0;
	}
	if (node->containing_face == -1)
	{
		lwfree(node);
		lwerror("SQL/MM Spatial exception - not isolated node");
		return 0;
	}

	return node;
}

int
lwt_MoveIsoNode(LWT_TOPOLOGY *topo, LWT_ELEMID nid, LWPOINT *pt)
{
	LWT_ISO_NODE *node;
	int ret;
	int newPointFace;

	node = _lwt_GetIsoNode(topo, nid);
	if (!node)
		return -1;

	if (lwt_be_ExistsCoincidentNode(topo, pt))
	{
		lwfree(node);
		lwerror("SQL/MM Spatial exception - coincident node");
		return -1;
	}

	if (lwt_be_ExistsEdgeIntersectingPoint(topo, pt))
	{
		lwfree(node);
		lwerror("SQL/MM Spatial exception - edge crosses node.");
		return -1;
	}

	/* Check that the new point is in the same containing face !
	 * See https://trac.osgeo.org/postgis/ticket/3232 */
	newPointFace = lwt_GetFaceContainingPoint(topo, pt);
	if (newPointFace == -1)
	{
		PGTOPO_BE_ERROR();
		return -1;
	}
	if (node->containing_face != newPointFace)
	{
		lwfree(node);
		lwerror("Cannot move isolated node across faces");
		return -1;
	}

	node->node_id = nid;
	node->geom = pt;
	ret = lwt_be_updateNodesById(topo, node, 1, LWT_COL_NODE_GEOM);
	if (ret == -1)
	{
		lwfree(node);
		PGTOPO_BE_ERROR();
		return -1;
	}

	lwfree(node);
	return 0;
}

int
lwt_RemoveIsoNode(LWT_TOPOLOGY *topo, LWT_ELEMID nid)
{
	LWT_ISO_NODE *node;
	int n = 1;

	node = _lwt_GetIsoNode(topo, nid);
	if (!node)
		return -1;

	n = lwt_be_deleteNodesById(topo, &nid, n);
	if (n == -1)
	{
		lwfree(node);
		PGTOPO_BE_ERROR();
		return -1;
	}
	if (n != 1)
	{
		lwfree(node);
		lwerror("Unexpected error: %d nodes deleted when expecting 1", n);
		return -1;
	}

	if (!lwt_be_checkTopoGeomRemIsoNode(topo, nid))
	{
		lwfree(node);
		lwerror("%s", lwt_be_lastErrorMessage(topo->be_iface));
		return -1;
	}

	lwfree(node);
	return 0; /* success */
}

int
lwt_RemIsoEdge(LWT_TOPOLOGY *topo, LWT_ELEMID id)
{
	LWT_ISO_EDGE deledge;
	LWT_ISO_EDGE *edge;
	LWT_ELEMID nid[2];
	LWT_ISO_NODE upd_node[2];
	LWT_ELEMID containing_face;
	uint64_t n = 1;
	uint64_t i;

	edge = lwt_be_getEdgeById(topo,
				  &id,
				  &n,
				  LWT_COL_EDGE_START_NODE | LWT_COL_EDGE_END_NODE | LWT_COL_EDGE_FACE_LEFT |
				      LWT_COL_EDGE_FACE_RIGHT);
	if (!edge)
	{
		PGTOPO_BE_ERROR();
		return -1;
	}
	if (!n)
	{
		lwerror("SQL/MM Spatial exception - non-existent edge");
		return -1;
	}
	if (n > 1)
	{
		lwfree(edge);
		lwerror("Corrupted topology: more than a single edge have id %" LWTFMT_ELEMID, id);
		return -1;
	}

	if (edge[0].face_left != edge[0].face_right)
	{
		lwfree(edge);
		lwerror("SQL/MM Spatial exception - not isolated edge");
		return -1;
	}
	containing_face = edge[0].face_left;

	nid[0] = edge[0].start_node;
	nid[1] = edge[0].end_node;
	lwfree(edge);

	n = 2;
	edge = lwt_be_getEdgeByNode(topo, nid, &n, LWT_COL_EDGE_EDGE_ID);
	if ((n == UINT64_MAX) || (edge == NULL))
	{
		PGTOPO_BE_ERROR();
		return -1;
	}
	for (i = 0; i < n; ++i)
	{
		if (edge[i].edge_id != id)
		{
			lwfree(edge);
			lwerror("SQL/MM Spatial exception - not isolated edge");
			return -1;
		}
	}
	lwfree(edge);

	deledge.edge_id = id;
	n = lwt_be_deleteEdges(topo, &deledge, LWT_COL_EDGE_EDGE_ID);
	if (n == UINT64_MAX)
	{
		PGTOPO_BE_ERROR();
		return -1;
	}
	if (n != 1)
	{
		lwerror("Unexpected error: %" PRIu64 " edges deleted when expecting 1", n);
		return -1;
	}

	upd_node[0].node_id = nid[0];
	upd_node[0].containing_face = containing_face;
	n = 1;
	if (nid[1] != nid[0])
	{
		upd_node[1].node_id = nid[1];
		upd_node[1].containing_face = containing_face;
		++n;
	}
	n = lwt_be_updateNodesById(topo, upd_node, n, LWT_COL_NODE_CONTAINING_FACE);
	if (n == UINT64_MAX)
	{
		PGTOPO_BE_ERROR();
		return -1;
	}

	/* Check that the edge can be safely removed
	 * See https://trac.osgeo.org/postgis/ticket/3248
	 */
	if (!lwt_be_checkTopoGeomRemIsoEdge(topo, id))
	{
		lwerror("%s", lwt_be_lastErrorMessage(topo->be_iface));
		return -1;
	}

	return 0; /* success */
}

/* Used by _lwt_RemEdge to update edge face ref on face merge
 *
 * @param of old face id (never 0 as you cannot remove face 0)
 * @param nf new face id
 * @return true on success, false on backend error
 */
static bool
_lwt_UpdateEdgeFaceRef(LWT_TOPOLOGY *topo, LWT_ELEMID of, LWT_ELEMID nf)
{
	const LWT_BE_CALLBACKS *callbacks = topo->be_iface->cb;
	LWT_ISO_EDGE sel_edge, upd_edge;

	assert(of != 0);
	if (callbacks && callbacks->updateMergedFaceEdges)
		return callbacks->updateMergedFaceEdges(topo->be_topo, of, nf);

	/* Backends without a combined update return a row count for each side.
	 * Zero is valid when no edges reference the retired face on that side. */
	sel_edge.face_left = of;
	upd_edge.face_left = nf;
	if (lwt_be_updateEdges(topo, &sel_edge, LWT_COL_EDGE_FACE_LEFT, &upd_edge, LWT_COL_EDGE_FACE_LEFT, NULL, 0) < 0)
		return false;

	sel_edge.face_right = of;
	upd_edge.face_right = nf;
	return lwt_be_updateEdges(
		   topo, &sel_edge, LWT_COL_EDGE_FACE_RIGHT, &upd_edge, LWT_COL_EDGE_FACE_RIGHT, NULL, 0) >= 0;
}

/* Used by _lwt_RemEdge to update node face ref on healing
 *
 * @param of old face id (never 0 as you cannot remove face 0)
 * @param nf new face id
 * @return 0 on success, -1 on backend error
 */
static int
_lwt_UpdateNodeFaceRef(LWT_TOPOLOGY *topo, LWT_ELEMID of, LWT_ELEMID nf)
{
	LWT_ISO_NODE sel, upd;
	int ret;

	assert(of != 0);

	/* Update face_left for all edges still referencing old face */
	sel.containing_face = of;
	upd.containing_face = nf;
	ret = lwt_be_updateNodes(topo, &sel, LWT_COL_NODE_CONTAINING_FACE, &upd, LWT_COL_NODE_CONTAINING_FACE, NULL, 0);
	if (ret == -1)
		return -1;

	return 0;
}

/* Used by lwt_RemEdgeModFace and lwt_RemEdgeNewFaces
 *
 * Returns -1 on error, identifier of the face that takes up the space
 * previously occupied by the removed edge if modFace is 1, identifier of
 * the created face (0 if none) if modFace is 0.
 */
static LWT_ELEMID
_lwt_RemEdge(LWT_TOPOLOGY *topo, LWT_ELEMID edge_id, int modFace)
{
	uint64_t i, nedges, nfaces, fields;
	LWT_ISO_EDGE *edge = NULL;
	LWT_ISO_EDGE *upd_edge = NULL;
	LWT_ISO_EDGE *upd_edge_left = NULL;
	int nedge_left = 0;
	LWT_ISO_EDGE *upd_edge_right = NULL;
	int nedge_right = 0;
	LWT_ISO_NODE upd_node[2];
	int nnode = 0;
	LWT_ISO_FACE *faces = NULL;
	LWT_ISO_FACE newface;
	LWT_ELEMID node_ids[2];
	LWT_ELEMID face_ids[2];
	int fnode_edges = 0; /* number of edges on the first node (excluded
			      * the one being removed ) */
	int lnode_edges = 0; /* number of edges on the last node (excluded
			      * the one being removed ) */

	newface.face_id = 0;

	i = 1;
	edge = lwt_be_getEdgeById(topo, &edge_id, &i, LWT_COL_EDGE_ALL);
	if (!edge)
	{
		LWDEBUGF(1, "lwt_be_getEdgeById returned NULL and set i=%" PRIu64 "", i);
		if (i == UINT64_MAX)
		{
			PGTOPO_BE_ERROR();
			return -1;
		}
		else if (i == 0)
		{
			lwerror("SQL/MM Spatial exception - non-existent edge %" LWTFMT_ELEMID, edge_id);
			return -1;
		}
		else
		{
			lwerror(
			    "Backend coding error: getEdgeById callback returned NULL "
			    "but numelements output parameter has value %" PRIu64
			    " "
			    "(expected 0 or 1)",
			    i);
			return -1;
		}
	}

	if (!lwt_be_checkTopoGeomRemEdge(topo, edge_id, edge->face_left, edge->face_right))
	{
		lwerror("%s", lwt_be_lastErrorMessage(topo->be_iface));
		return -1;
	}

	LWDEBUG(1, "Updating next_{right,left}_face of ring edges...");

	/* Update edge linking */

	nedges = 0;
	node_ids[nedges++] = edge->start_node;
	if (edge->end_node != edge->start_node)
	{
		node_ids[nedges++] = edge->end_node;
	}
	fields = LWT_COL_EDGE_EDGE_ID | LWT_COL_EDGE_START_NODE | LWT_COL_EDGE_END_NODE | LWT_COL_EDGE_NEXT_LEFT |
		 LWT_COL_EDGE_NEXT_RIGHT;
	upd_edge = lwt_be_getEdgeByNode(topo, &(node_ids[0]), &nedges, fields);
	if (nedges == UINT64_MAX)
	{
		PGTOPO_BE_ERROR();
		return -1;
	}
	nedge_left = nedge_right = 0;
	/*
	 * Every incident edge can contribute one entry to either set. Size for
	 * the number returned by the backend instead of assuming a valid topology.
	 */
	upd_edge_left = lwalloc(sizeof(LWT_ISO_EDGE) * (nedges ? nedges : 1));
	upd_edge_right = lwalloc(sizeof(LWT_ISO_EDGE) * (nedges ? nedges : 1));
	for (i = 0; i < nedges; ++i)
	{
		LWT_ISO_EDGE *e = &(upd_edge[i]);
		if (e->edge_id == edge_id)
			continue;
		if (e->start_node == edge->start_node || e->end_node == edge->start_node)
		{
			++fnode_edges;
		}
		if (e->start_node == edge->end_node || e->end_node == edge->end_node)
		{
			++lnode_edges;
		}
		if (e->next_left == -edge_id)
		{
			upd_edge_left[nedge_left].edge_id = e->edge_id;
			upd_edge_left[nedge_left++].next_left =
			    edge->next_left != edge_id ? edge->next_left : edge->next_right;
		}
		else if (e->next_left == edge_id)
		{
			upd_edge_left[nedge_left].edge_id = e->edge_id;
			upd_edge_left[nedge_left++].next_left =
			    edge->next_right != -edge_id ? edge->next_right : edge->next_left;
		}

		if (e->next_right == -edge_id)
		{
			upd_edge_right[nedge_right].edge_id = e->edge_id;
			upd_edge_right[nedge_right++].next_right =
			    edge->next_left != edge_id ? edge->next_left : edge->next_right;
		}
		else if (e->next_right == edge_id)
		{
			upd_edge_right[nedge_right].edge_id = e->edge_id;
			upd_edge_right[nedge_right++].next_right =
			    edge->next_right != -edge_id ? edge->next_right : edge->next_left;
		}
	}

	int update_result = 0;
	if (nedge_left)
	{
		LWDEBUGF(1, "updating %d 'next_left' edges", nedge_left);
		/* update edges in upd_edge_left set next_left */
		update_result = lwt_be_updateEdgesById(topo, &(upd_edge_left[0]), nedge_left, LWT_COL_EDGE_NEXT_LEFT);
	}
	if (update_result != -1 && nedge_right)
	{
		LWDEBUGF(1, "updating %d 'next_right' edges", nedge_right);
		/* update edges in upd_edge_right set next_right */
		update_result =
		    lwt_be_updateEdgesById(topo, &(upd_edge_right[0]), nedge_right, LWT_COL_EDGE_NEXT_RIGHT);
	}
	lwfree(upd_edge_left);
	lwfree(upd_edge_right);
	if (update_result == -1)
	{
		_lwt_release_edges(edge, 1);
		lwfree(upd_edge);
		PGTOPO_BE_ERROR();
		return -1;
	}
	LWDEBUGF(1, "releasing %" PRIu64 " updateable edges in %p", nedges, upd_edge);
	lwfree(upd_edge);

	/* Id of face that will take up all the space previously
	 * taken by left and right faces of the edge */
	LWT_ELEMID floodface;

	/* Find floodface, and update its mbr if != 0 */
	if (edge->face_left == edge->face_right)
	{
		floodface = edge->face_right;
	}
	else
	{
		/* Two faces healed */
		if (edge->face_left == 0 || edge->face_right == 0)
		{
			floodface = 0;
			LWDEBUG(1, "floodface is universe");
		}
		else
		{
			/* we choose right face as the face that will remain
			 * to be symmetric with ST_AddEdgeModFace */
			floodface = edge->face_right;
			LWDEBUGF(1, "floodface is %" LWTFMT_ELEMID, floodface);
			/* update mbr of floodface as union of mbr of both faces */
			face_ids[0] = edge->face_left;
			face_ids[1] = edge->face_right;
			nfaces = 2;
			fields = LWT_COL_FACE_ALL;
			faces = lwt_be_getFaceById(topo, face_ids, &nfaces, fields);
			if (nfaces == UINT64_MAX)
			{
				PGTOPO_BE_ERROR();
				return -1;
			}
			GBOX *box1 = NULL;
			GBOX *box2 = NULL;
			for (i = 0; i < nfaces; ++i)
			{
				if (faces[i].face_id == edge->face_left)
				{
					if (!box1)
						box1 = faces[i].mbr;
					else
					{
						i = edge->face_left;
						_lwt_release_edges(edge, 1);
						_lwt_release_faces(faces, nfaces);
						lwerror(
						    "corrupted topology: more than 1 face have face_id=%" LWTFMT_ELEMID,
						    i);
						return -1;
					}
				}
				else if (faces[i].face_id == edge->face_right)
				{
					if (!box2)
						box2 = faces[i].mbr;
					else
					{
						i = edge->face_right;
						_lwt_release_edges(edge, 1);
						_lwt_release_faces(faces, nfaces);
						lwerror(
						    "corrupted topology: more than 1 face have face_id=%" LWTFMT_ELEMID,
						    i);
						return -1;
					}
				}
				else
				{
					i = faces[i].face_id;
					_lwt_release_edges(edge, 1);
					_lwt_release_faces(faces, nfaces);
					lwerror(
					    "Backend coding error: getFaceById returned face "
					    "with non-requested id %" LWTFMT_ELEMID,
					    i);
					return -1;
				}
			}
			if (!box1)
			{
				i = edge->face_left;
				_lwt_release_edges(edge, 1);
				if (nfaces)
					_lwt_release_faces(faces, nfaces);
				lwerror("corrupted topology: no face have face_id=%" LWTFMT_ELEMID
					" (left face for edge %" LWTFMT_ELEMID ")",
					i,
					edge_id);
				return -1;
			}
			if (!box2)
			{
				i = edge->face_right;
				_lwt_release_edges(edge, 1);
				if (nfaces)
					_lwt_release_faces(faces, nfaces);
				lwerror("corrupted topology: no face have face_id=%" LWTFMT_ELEMID
					" (right face for edge %" LWTFMT_ELEMID ")",
					i,
					edge_id);
				return -1;
			}
			gbox_merge(box2, box1); /* box1 is now the union of the two */
			newface.mbr = box1;
			if (modFace)
			{
				newface.face_id = floodface;
				int result = lwt_be_updateFacesById(topo, &newface, 1);
				_lwt_release_faces(faces, 2);
				if (result == -1)
				{
					_lwt_release_edges(edge, 1);
					PGTOPO_BE_ERROR();
					return -1;
				}
				if (result != 1)
				{
					_lwt_release_edges(edge, 1);
					lwerror("Unexpected error: %d faces updated when expecting 1", result);
					return -1;
				}
			}
			else
			{
				/* New face replaces the old two faces */
				newface.face_id = -1;
				int result = lwt_be_insertFaces(topo, &newface, 1);
				_lwt_release_faces(faces, 2);
				if (result == -1)
				{
					_lwt_release_edges(edge, 1);
					PGTOPO_BE_ERROR();
					return -1;
				}
				if (result != 1)
				{
					_lwt_release_edges(edge, 1);
					lwerror("Unexpected error: %d faces inserted when expecting 1", result);
					return -1;
				}
				floodface = newface.face_id;
			}
		}

		/* Update face references for edges and nodes still referencing
		 * the removed face(s) */

		if (edge->face_left != floodface)
		{
			if (!_lwt_UpdateEdgeFaceRef(topo, edge->face_left, floodface))
			{
				_lwt_release_edges(edge, 1);
				PGTOPO_BE_ERROR();
				return -1;
			}
			if (-1 == _lwt_UpdateNodeFaceRef(topo, edge->face_left, floodface))
			{
				_lwt_release_edges(edge, 1);
				PGTOPO_BE_ERROR();
				return -1;
			}
		}

		if (edge->face_right != floodface)
		{
			if (!_lwt_UpdateEdgeFaceRef(topo, edge->face_right, floodface))
			{
				_lwt_release_edges(edge, 1);
				PGTOPO_BE_ERROR();
				return -1;
			}
			if (-1 == _lwt_UpdateNodeFaceRef(topo, edge->face_right, floodface))
			{
				_lwt_release_edges(edge, 1);
				PGTOPO_BE_ERROR();
				return -1;
			}
		}

		/* Update topogeoms on heal */
		if (!lwt_be_updateTopoGeomFaceHeal(topo, edge->face_right, edge->face_left, floodface))
		{
			_lwt_release_edges(edge, 1);
			lwerror("%s", lwt_be_lastErrorMessage(topo->be_iface));
			return -1;
		}
	} /* two faces healed */

	/* Delete the edge */
	int result = lwt_be_deleteEdges(topo, edge, LWT_COL_EDGE_EDGE_ID);
	if (result == -1)
	{
		_lwt_release_edges(edge, 1);
		PGTOPO_BE_ERROR();
		return -1;
	}

	/* If any of the edge nodes remained isolated, set
	 * containing_face = floodface
	 */
	if (!fnode_edges)
	{
		upd_node[nnode].node_id = edge->start_node;
		upd_node[nnode].containing_face = floodface;
		++nnode;
	}
	if (edge->end_node != edge->start_node && !lnode_edges)
	{
		upd_node[nnode].node_id = edge->end_node;
		upd_node[nnode].containing_face = floodface;
		++nnode;
	}
	if (nnode)
	{
		int result = lwt_be_updateNodesById(topo, upd_node, nnode, LWT_COL_NODE_CONTAINING_FACE);
		if (result == -1)
		{
			_lwt_release_edges(edge, 1);
			PGTOPO_BE_ERROR();
			return -1;
		}
	}

	if (edge->face_left != edge->face_right)
	/* or there'd be no face to remove */
	{
		LWT_ELEMID ids[2];
		int nids = 0;
		if (edge->face_right != floodface)
			ids[nids++] = edge->face_right;
		if (edge->face_left != floodface)
			ids[nids++] = edge->face_left;
		int result = lwt_be_deleteFacesById(topo, ids, nids);
		if (result == -1)
		{
			_lwt_release_edges(edge, 1);
			PGTOPO_BE_ERROR();
			return -1;
		}
	}

	_lwt_release_edges(edge, 1);
	return modFace ? floodface : newface.face_id;
}

LWT_ELEMID
lwt_RemEdgeModFace(LWT_TOPOLOGY *topo, LWT_ELEMID edge_id)
{
	return _lwt_RemEdge(topo, edge_id, 1);
}

LWT_ELEMID
lwt_RemEdgeNewFace(LWT_TOPOLOGY *topo, LWT_ELEMID edge_id)
{
	return _lwt_RemEdge(topo, edge_id, 0);
}

static LWT_ELEMID
_lwt_HealEdges(LWT_TOPOLOGY *topo, LWT_ELEMID eid1, LWT_ELEMID eid2, int modEdge, int direction)
{
	LWT_ELEMID ids[2];
	LWT_ELEMID commonnode = -1;
	int caseno = 0;
	LWT_ISO_EDGE *node_edges;
	uint64_t num_node_edges;
	LWT_ISO_EDGE *edges;
	LWT_ISO_EDGE *e1 = NULL;
	LWT_ISO_EDGE *e2 = NULL;
	LWT_ISO_EDGE newedge, updedge, seledge;
	uint64_t nedges, i;
	int e1freenode;
	int e2sign, e2freenode;
	POINTARRAY *pa;
	char buf[256];
	char *ptr;
	size_t bufleft = 256;

	ptr = buf;

	/* NOT IN THE SPECS: see if the same edge is given twice.. */
	if (eid1 == eid2)
	{
		lwerror("Cannot heal edge %" LWTFMT_ELEMID " with itself, try with another", eid1);
		return -1;
	}
	ids[0] = eid1;
	ids[1] = eid2;
	nedges = 2;
	edges = lwt_be_getEdgeById(topo, ids, &nedges, LWT_COL_EDGE_ALL);
	if ((nedges == UINT64_MAX) || (edges == NULL))
	{
		PGTOPO_BE_ERROR();
		return -1;
	}
	for (i = 0; i < nedges; ++i)
	{
		if (edges[i].edge_id == eid1)
		{
			if (e1)
			{
				_lwt_release_edges(edges, nedges);
				lwerror("Corrupted topology: multiple edges have id %" LWTFMT_ELEMID, eid1);
				return -1;
			}
			e1 = &(edges[i]);
		}
		else if (edges[i].edge_id == eid2)
		{
			if (e2)
			{
				_lwt_release_edges(edges, nedges);
				lwerror("Corrupted topology: multiple edges have id %" LWTFMT_ELEMID, eid2);
				return -1;
			}
			e2 = &(edges[i]);
		}
	}
	if (!e1)
	{
		_lwt_release_edges(edges, nedges);
		lwerror("SQL/MM Spatial exception - non-existent edge %" LWTFMT_ELEMID, eid1);
		return -1;
	}
	if (!e2)
	{
		_lwt_release_edges(edges, nedges);
		lwerror("SQL/MM Spatial exception - non-existent edge %" LWTFMT_ELEMID, eid2);
		return -1;
	}

	/* NOT IN THE SPECS: See if any of the two edges are closed. */
	if (e1->start_node == e1->end_node)
	{
		_lwt_release_edges(edges, nedges);
		lwerror("Edge %" LWTFMT_ELEMID " is closed, cannot heal to edge %" LWTFMT_ELEMID, eid1, eid2);
		return -1;
	}
	if (e2->start_node == e2->end_node)
	{
		_lwt_release_edges(edges, nedges);
		lwerror("Edge %" LWTFMT_ELEMID " is closed, cannot heal to edge %" LWTFMT_ELEMID, eid2, eid1);
		return -1;
	}

	/*
	 * The last two edges of a ring share both nodes. EdgeMerge must
	 * remove the node it just reached: e1's end for a forward walk,
	 * its start for a backward walk. SQL/MM heals (direction == 0)
	 * can try the other node if the first is a junction.
	 */
	if (direction >= 0 && e1->end_node == e2->start_node)
	{
		commonnode = e1->end_node;
		caseno = 1;
	}
	else if (direction >= 0 && e1->end_node == e2->end_node)
	{
		commonnode = e1->end_node;
		caseno = 2;
	}
	/* Check if any other edge is connected to the common node, if found */
	if (commonnode != -1)
	{
		num_node_edges = 1;
		node_edges = lwt_be_getEdgeByNode(topo, &commonnode, &num_node_edges, LWT_COL_EDGE_EDGE_ID);
		if (num_node_edges == UINT64_MAX)
		{
			_lwt_release_edges(edges, nedges);
			PGTOPO_BE_ERROR();
			return -1;
		}
		for (i = 0; i < num_node_edges; ++i)
		{
			int r;
			if (node_edges[i].edge_id == eid1)
				continue;
			if (node_edges[i].edge_id == eid2)
				continue;
			commonnode = -1;
			/* append to string, for error message */
			if (bufleft > 0)
			{
				r = snprintf(
				    ptr, bufleft, "%s%" LWTFMT_ELEMID, (ptr == buf ? "" : ","), node_edges[i].edge_id);
				if (r >= (int)bufleft)
				{
					bufleft = 0;
					buf[252] = '.';
					buf[253] = '.';
					buf[254] = '.';
					buf[255] = '\0';
				}
				else
				{
					bufleft -= r;
					ptr += r;
				}
			}
		}
		lwfree(node_edges);
	}

	if (commonnode == -1 && direction <= 0)
	{
		if (e1->start_node == e2->start_node)
		{
			commonnode = e1->start_node;
			caseno = 3;
		}
		else if (e1->start_node == e2->end_node)
		{
			commonnode = e1->start_node;
			caseno = 4;
		}
		/* Check if any other edge is connected to the common node, if found */
		if (commonnode != -1)
		{
			num_node_edges = 1;
			node_edges = lwt_be_getEdgeByNode(topo, &commonnode, &num_node_edges, LWT_COL_EDGE_EDGE_ID);
			if (num_node_edges == UINT64_MAX)
			{
				_lwt_release_edges(edges, nedges);
				PGTOPO_BE_ERROR();
				return -1;
			}
			for (i = 0; i < num_node_edges; ++i)
			{
				int r;
				if (node_edges[i].edge_id == eid1)
					continue;
				if (node_edges[i].edge_id == eid2)
					continue;
				commonnode = -1;
				/* append to string, for error message */
				if (bufleft > 0)
				{
					r = snprintf(ptr,
						     bufleft,
						     "%s%" LWTFMT_ELEMID,
						     (ptr == buf ? "" : ","),
						     node_edges[i].edge_id);
					if (r >= (int)bufleft)
					{
						bufleft = 0;
						buf[252] = '.';
						buf[253] = '.';
						buf[254] = '.';
						buf[255] = '\0';
					}
					else
					{
						bufleft -= r;
						ptr += r;
					}
				}
			}
			if (num_node_edges)
				lwfree(node_edges);
		}
	}

	if (commonnode == -1)
	{
		_lwt_release_edges(edges, nedges);
		if (ptr != buf)
		{
			lwerror("SQL/MM Spatial exception - other edges connected (%s)", buf);
		}
		else
		{
			lwerror("SQL/MM Spatial exception - non-connected edges");
		}
		return -1;
	}

	if (!lwt_be_checkTopoGeomRemNode(topo, commonnode, eid1, eid2))
	{
		_lwt_release_edges(edges, nedges);
		lwerror("%s", lwt_be_lastErrorMessage(topo->be_iface));
		return -1;
	}

	/* Construct the geometry of the new edge */
	switch (caseno)
	{
	case 1: /* e1.end = e2.start */
		pa = ptarray_clone_deep(e1->geom->points);
		// pa = ptarray_merge(pa, e2->geom->points);
		ptarray_append_ptarray(pa, e2->geom->points, 0);
		newedge.start_node = e1->start_node;
		newedge.end_node = e2->end_node;
		newedge.next_left = e2->next_left;
		newedge.next_right = e1->next_right;
		e1freenode = 1;
		e2freenode = -1;
		e2sign = 1;
		break;
	case 2: /* e1.end = e2.end */
	{
		POINTARRAY *pa2;
		pa2 = ptarray_clone_deep(e2->geom->points);
		ptarray_reverse_in_place(pa2);
		pa = ptarray_clone_deep(e1->geom->points);
		// pa = ptarray_merge(e1->geom->points, pa);
		ptarray_append_ptarray(pa, pa2, 0);
		ptarray_free(pa2);
		newedge.start_node = e1->start_node;
		newedge.end_node = e2->start_node;
		newedge.next_left = e2->next_right;
		newedge.next_right = e1->next_right;
		e1freenode = 1;
		e2freenode = 1;
		e2sign = -1;
		break;
	}
	case 3: /* e1.start = e2.start */
		pa = ptarray_clone_deep(e2->geom->points);
		ptarray_reverse_in_place(pa);
		// pa = ptarray_merge(pa, e1->geom->points);
		ptarray_append_ptarray(pa, e1->geom->points, 0);
		newedge.end_node = e1->end_node;
		newedge.start_node = e2->end_node;
		newedge.next_left = e1->next_left;
		newedge.next_right = e2->next_left;
		e1freenode = -1;
		e2freenode = -1;
		e2sign = -1;
		break;
	case 4: /* e1.start = e2.end */
		pa = ptarray_clone_deep(e2->geom->points);
		// pa = ptarray_merge(pa, e1->geom->points);
		ptarray_append_ptarray(pa, e1->geom->points, 0);
		newedge.end_node = e1->end_node;
		newedge.start_node = e2->start_node;
		newedge.next_left = e1->next_left;
		newedge.next_right = e2->next_right;
		e1freenode = -1;
		e2freenode = 1;
		e2sign = 1;
		break;
	default:
		pa = NULL;
		e1freenode = 0;
		e2freenode = 0;
		e2sign = 0;
		_lwt_release_edges(edges, nedges);
		lwerror("Coding error: caseno=%d should never happen", caseno);
		return -1;
		break;
	}
	newedge.geom = lwline_construct(topo->srid, NULL, pa);

	if (modEdge)
	{
		/* Update data of the first edge */
		newedge.edge_id = eid1;
		int result =
		    lwt_be_updateEdgesById(topo,
					   &newedge,
					   1,
					   LWT_COL_EDGE_NEXT_LEFT | LWT_COL_EDGE_NEXT_RIGHT | LWT_COL_EDGE_START_NODE |
					       LWT_COL_EDGE_END_NODE | LWT_COL_EDGE_GEOM);
		if (result == -1)
		{
			lwline_free(newedge.geom);
			_lwt_release_edges(edges, nedges);
			PGTOPO_BE_ERROR();
			return -1;
		}
		else if (result != 1)
		{
			lwline_free(newedge.geom);
			if (edges)
				_lwt_release_edges(edges, nedges);
			lwerror("Unexpected error: %" PRIu64 " edges updated when expecting 1", i);
			return -1;
		}
	}
	else
	{
		/* Add new edge */
		newedge.edge_id = -1;
		newedge.face_left = e1->face_left;
		newedge.face_right = e1->face_right;
		int result = lwt_be_insertEdges(topo, &newedge, 1);
		if (result == -1)
		{
			lwline_free(newedge.geom);
			_lwt_release_edges(edges, nedges);
			PGTOPO_BE_ERROR();
			return -1;
		}
		else if (result == 0)
		{
			lwline_free(newedge.geom);
			_lwt_release_edges(edges, nedges);
			lwerror("Insertion of split edge failed (no reason)");
			return -1;
		}
	}
	lwline_free(newedge.geom);

	/*
	-- Update next_left_edge/next_right_edge for
	-- any edge having them still pointing at the edge being removed
	-- (eid2 only when modEdge, or both otherwise)
	--
	-- NOTE:
	-- e#freenode is 1 when edge# end node was the common node
	-- and -1 otherwise. This gives the sign of possibly found references
	-- to its "free" (non connected to other edge) endnode.
	-- e2sign is -1 if edge1 direction is opposite to edge2 direction,
	-- or 1 otherwise.
	--
	*/

	/* update edges connected to e2's boundary from their end node */
	seledge.next_left = e2freenode * eid2;
	updedge.next_left = e2freenode * newedge.edge_id * e2sign;
	int result =
	    lwt_be_updateEdges(topo, &seledge, LWT_COL_EDGE_NEXT_LEFT, &updedge, LWT_COL_EDGE_NEXT_LEFT, NULL, 0);
	if (result == -1)
	{
		_lwt_release_edges(edges, nedges);
		PGTOPO_BE_ERROR();
		return -1;
	}

	/* update edges connected to e2's boundary from their start node */
	seledge.next_right = e2freenode * eid2;
	updedge.next_right = e2freenode * newedge.edge_id * e2sign;
	result =
	    lwt_be_updateEdges(topo, &seledge, LWT_COL_EDGE_NEXT_RIGHT, &updedge, LWT_COL_EDGE_NEXT_RIGHT, NULL, 0);
	if (result == -1)
	{
		_lwt_release_edges(edges, nedges);
		PGTOPO_BE_ERROR();
		return -1;
	}

	if (!modEdge)
	{
		/* update edges connected to e1's boundary from their end node */
		seledge.next_left = e1freenode * eid1;
		updedge.next_left = e1freenode * newedge.edge_id;
		result = lwt_be_updateEdges(
		    topo, &seledge, LWT_COL_EDGE_NEXT_LEFT, &updedge, LWT_COL_EDGE_NEXT_LEFT, NULL, 0);
		if (result == -1)
		{
			_lwt_release_edges(edges, nedges);
			PGTOPO_BE_ERROR();
			return -1;
		}

		/* update edges connected to e1's boundary from their start node */
		seledge.next_right = e1freenode * eid1;
		updedge.next_right = e1freenode * newedge.edge_id;
		result = lwt_be_updateEdges(
		    topo, &seledge, LWT_COL_EDGE_NEXT_RIGHT, &updedge, LWT_COL_EDGE_NEXT_RIGHT, NULL, 0);
		if (result == -1)
		{
			_lwt_release_edges(edges, nedges);
			PGTOPO_BE_ERROR();
			return -1;
		}
	}

	/* delete the edges (only second on modEdge or both) */
	result = lwt_be_deleteEdges(topo, e2, LWT_COL_EDGE_EDGE_ID);
	if (result == -1)
	{
		_lwt_release_edges(edges, nedges);
		PGTOPO_BE_ERROR();
		return -1;
	}
	if (!modEdge)
	{
		result = lwt_be_deleteEdges(topo, e1, LWT_COL_EDGE_EDGE_ID);
		if (result == -1)
		{
			_lwt_release_edges(edges, nedges);
			PGTOPO_BE_ERROR();
			return -1;
		}
	}

	_lwt_release_edges(edges, nedges);

	/* delete the common node */
	result = lwt_be_deleteNodesById(topo, &commonnode, 1);
	if (result == -1)
	{
		PGTOPO_BE_ERROR();
		return -1;
	}

	/*
	--
	-- NOT IN THE SPECS:
	-- Drop composition rows involving second
	-- edge, as the first edge took its space,
	-- and all affected TopoGeom have been previously checked
	-- for being composed by both edges.
	*/
	if (!lwt_be_updateTopoGeomEdgeHeal(topo, eid1, eid2, newedge.edge_id))
	{
		lwerror("%s", lwt_be_lastErrorMessage(topo->be_iface));
		return -1;
	}

	return modEdge ? commonnode : newedge.edge_id;
}

int
lwt_EdgeMerge(LWT_TOPOLOGY *topo, LWT_ELEMID signed_edge)
{
	const int fields = LWT_COL_EDGE_EDGE_ID | LWT_COL_EDGE_START_NODE | LWT_COL_EDGE_END_NODE;
	const int direction = signed_edge > 0 ? 1 : -1;
	LWT_ELEMID id, origin, node;
	LWT_ISO_EDGE *edges;
	uint64_t count = 1;

	if (!signed_edge || signed_edge == INT64_MIN)
	{
		lwerror("Invalid signed edge identifier %" LWTFMT_ELEMID, signed_edge);
		return 0;
	}
	id = llabs(signed_edge);
	edges = lwt_be_getEdgeById(topo, &id, &count, fields);
	if (count == UINT64_MAX)
	{
		PGTOPO_BE_ERROR();
		return 0;
	}
	if (!edges || count != 1)
	{
		if (edges)
			lwfree(edges);
		lwerror("Expected one edge with id %" LWTFMT_ELEMID ", found %" PRIu64, id, count);
		return 0;
	}
	/*
	 * Keep the original edge and grow it at one end. The other end
	 * is fixed, even when the walk comes back to it on a ring.
	 */
	origin = direction > 0 ? edges->start_node : edges->end_node;
	node = direction > 0 ? edges->end_node : edges->start_node;
	lwfree(edges);

	while (node != origin)
	{
		LWT_ISO_EDGE next;
		LW_ON_INTERRUPT(return 0);
		count = 1;
		edges = lwt_be_getEdgeByNode(topo, &node, &count, fields);
		if (count == UINT64_MAX)
		{
			PGTOPO_BE_ERROR();
			return 0;
		}
		if (!edges || !count)
		{
			lwerror("No incident edge at node %" LWTFMT_ELEMID, node);
			return 0;
		}
		/*
		 * The backend counts edge records, not ends. We need the
		 * retained edge and exactly one way out. A loop at this node
		 * adds two ends, making it a junction even with two records.
		 */
		if (count != 2)
		{
			lwfree(edges);
			break;
		}
		next = edges[edges[0].edge_id == id ? 1 : 0];
		lwfree(edges);
		if (next.start_node == next.end_node)
			break;

		/*
		 * Modifying the first edge also updates the TopoGeometry
		 * relations. The second edge disappears, so use the saved
		 * endpoints to advance, regardless of its stored direction.
		 */
		if (_lwt_HealEdges(topo, id, next.edge_id, 1, direction) < 0)
			return 0;
		node = next.start_node == node ? next.end_node : next.start_node;
	}
	return 1;
}

LWT_ELEMID
lwt_ModEdgeHeal(LWT_TOPOLOGY *topo, LWT_ELEMID e1, LWT_ELEMID e2)
{ return _lwt_HealEdges(topo, e1, e2, 1, 0); }

LWT_ELEMID
lwt_NewEdgeHeal(LWT_TOPOLOGY *topo, LWT_ELEMID e1, LWT_ELEMID e2)
{ return _lwt_HealEdges(topo, e1, e2, 0, 0); }

LWT_ELEMID
lwt_GetNodeByPoint(LWT_TOPOLOGY *topo, LWPOINT *pt, double tol)
{
	LWT_ISO_NODE *elem;
	uint64_t num;
	int flds = LWT_COL_NODE_NODE_ID;
	LWT_ELEMID id = 0;
	POINT2D qp; /* query point */

	if (!getPoint2d_p(pt->point, 0, &qp))
	{
		lwerror("Empty query point");
		return -1;
	}
	elem = lwt_be_getNodeWithinDistance2D(topo, pt, tol, &num, flds, 2);
	if (num == UINT64_MAX)
	{
		PGTOPO_BE_ERROR();
		return -1;
	}
	else if (num)
	{
		if (num > 1)
		{
			_lwt_release_nodes(elem, num);
			lwerror("Two or more nodes found");
			return -1;
		}
		id = elem[0].node_id;
		_lwt_release_nodes(elem, num);
	}

	return id;
}

LWT_ELEMID
lwt_GetEdgeByPoint(LWT_TOPOLOGY *topo, LWPOINT *pt, double tol)
{
	LWT_ISO_EDGE *elem;
	uint64_t num;
	int flds = LWT_COL_EDGE_EDGE_ID;
	LWT_ELEMID id = 0;
	LWGEOM *qp = lwpoint_as_lwgeom(pt); /* query point */

	if (lwgeom_is_empty(qp))
	{
		lwerror("Empty query point");
		return -1;
	}
	elem = lwt_be_getEdgeWithinDistance2D(topo, pt, tol, &num, flds, 2);
	if (num == UINT64_MAX)
	{
		PGTOPO_BE_ERROR();
		return -1;
	}
	else if (num)
	{
		if (num > 1)
		{
			_lwt_release_edges(elem, num);
			lwerror("Two or more edges found");
			return -1;
		}
		id = elem[0].edge_id;
		_lwt_release_edges(elem, num);
	}

	return id;
}

LWT_ELEMID
lwt_GetFaceByPoint(LWT_TOPOLOGY *topo, const LWPOINT *pt, double tol)
{
	LWT_ELEMID id = 0;
	LWT_ISO_EDGE *elem;
	uint64_t num, i;
	int flds = LWT_COL_EDGE_EDGE_ID | LWT_COL_EDGE_GEOM | LWT_COL_EDGE_FACE_LEFT | LWT_COL_EDGE_FACE_RIGHT;
	LWGEOM *qp = lwpoint_as_lwgeom(pt);

	id = lwt_GetFaceContainingPoint(topo, pt);
	if (id == -1)
	{
		PGTOPO_BE_ERROR();
		return -1;
	}

	if (id > 0)
	{
		return id;
	}

	if (tol == 0)
	{
		return id;
	}

	LWDEBUG(1,
		"No face properly contains query point,"
		" looking for edges");

	/* Not in a face, may be in universe or on edge, let's check
	 * for distance */
	/* NOTE: we never pass a tolerance of 0 to avoid ever using
	 * ST_Within, which doesn't include endpoints matches */
	elem = lwt_be_getEdgeWithinDistance2D(topo, pt, tol ? tol : 1e-5, &num, flds, 0);
	if (num == UINT64_MAX)
	{
		PGTOPO_BE_ERROR();
		return -1;
	}
	for (i = 0; i < num; ++i)
	{
		LWT_ISO_EDGE *e = &(elem[i]);
		LWT_ELEMID eface = 0;
		LWGEOM *geom;
		double dist;

		if (!e->geom)
		{
			_lwt_release_edges(elem, num);
			lwnotice("Corrupted topology: edge %" LWTFMT_ELEMID " has null geometry", e->edge_id);
			continue;
		}

		/* don't consider dangling edges */
		if (e->face_left == e->face_right)
		{
			LWDEBUGF(1, "Edge %" LWTFMT_ELEMID " is dangling, won't consider it", e->edge_id);
			continue;
		}

		geom = lwline_as_lwgeom(e->geom);
		dist = lwgeom_mindistance2d_tolerance(geom, qp, tol);

		LWDEBUGF(1, "Distance from edge %" LWTFMT_ELEMID " is %g (tol=%g)", e->edge_id, dist, tol);

		/* we won't consider edges too far */
		if (dist > tol)
			continue;
		if (e->face_left == 0)
		{
			eface = e->face_right;
		}
		else if (e->face_right == 0)
		{
			eface = e->face_left;
		}
		else
		{
			_lwt_release_edges(elem, num);
			lwerror("Two or more faces found");
			return -1;
		}

		if (id && id != eface)
		{
			_lwt_release_edges(elem, num);
			lwerror("Two or more faces found"
#if 0 /* debugging */
              " (%" LWTFMT_ELEMID
              " and %" LWTFMT_ELEMID ")", id, eface
#endif
			);
			return -1;
		}
		else
			id = eface;
	}
	if (num)
		_lwt_release_edges(elem, num);

	return id;
}

/* Return the smallest delta that can perturb
 * the given value */
static inline double
_lwt_minToleranceDouble(double d)
{
	double ret = 3.6 * pow(10, -(15 - log10(d ? d : 1.0)));
	return ret;
}

/* Return the smallest delta that can perturb
 * the maximum absolute value of a geometry ordinate
 */
static double
_lwt_minTolerance(LWGEOM *g)
{
	const GBOX *gbox;
	double max;
	double ret;

	gbox = lwgeom_get_bbox(g);
	if (!gbox)
		return 0; /* empty */
	max = FP_ABS(gbox->xmin);
	if (max < FP_ABS(gbox->xmax))
		max = FP_ABS(gbox->xmax);
	if (max < FP_ABS(gbox->ymin))
		max = FP_ABS(gbox->ymin);
	if (max < FP_ABS(gbox->ymax))
		max = FP_ABS(gbox->ymax);

	ret = _lwt_minToleranceDouble(max);

	return ret;
}

#define _LWT_MINTOLERANCE(topo, geom) (topo->precision ? topo->precision : _lwt_minTolerance(geom))

typedef struct scored_node_t {
	LWT_ISO_NODE *node;
	double score;
} scored_node;

static int
compare_scored_node(const void *si1, const void *si2)
{
	const scored_node *a = si1;
	const scored_node *b = si2;
	if (a->score < b->score)
		return -1;
	else if (a->score > b->score)
		return 1;
	else if (a->node->node_id < b->node->node_id)
		return -1;
	else if (a->node->node_id > b->node->node_id)
		return 1;
	else
		return 0;
}

typedef struct scored_edge_t {
	LWT_ISO_EDGE *edge;
	double score;
} scored_edge;

static int
compare_scored_edge(const void *si1, const void *si2)
{
	const scored_edge *a = si1;
	const scored_edge *b = si2;
	if (a->score < b->score)
		return -1;
	else if (a->score > b->score)
		return 1;
	else if (a->edge->edge_id < b->edge->edge_id)
		return -1;
	else if (a->edge->edge_id > b->edge->edge_id)
		return 1;
	else
		return 0;
}

/* Return identifier of an equal edge, 0 if none or -1 on error
 * (and lwerror gets called on error)
 *
 * If an equal edge is found, specify, in "forward" variable whether
 * the edge is also equal direction-wise
 *
 */
static LWT_ELEMID
_lwt_GetEqualEdge(LWT_TOPOLOGY *topo, LWLINE *edge, int *forward)
{
	LWT_ELEMID id;
	LWT_ISO_EDGE *edges;
	uint64_t num, i;
	const GBOX *qbox = lwgeom_get_bbox(lwline_as_lwgeom(edge));
	GEOSGeometry *edgeg;
	const int flds = LWT_COL_EDGE_EDGE_ID | LWT_COL_EDGE_GEOM;

	edges = lwt_be_getEdgeWithinBox2D(topo, qbox, &num, flds, 0);
	if (num == UINT64_MAX)
	{
		PGTOPO_BE_ERROR();
		return -1;
	}
	if (num)
	{
		lwgeom_geos_init(lwnotice);

		edgeg = LWGEOM2GEOS(lwline_as_lwgeom(edge), 0);
		if (!edgeg)
		{
			_lwt_release_edges(edges, num);
			lwerror("Could not convert edge geometry to GEOS: %s", lwgeom_geos_errmsg);
			return -1;
		}
		for (i = 0; i < num; ++i)
		{
			LWT_ISO_EDGE *e = &(edges[i]);
			LWGEOM *g = lwline_as_lwgeom(e->geom);
			GEOSGeometry *gg;
			int equals;
			gg = LWGEOM2GEOS(g, 0);
			if (!gg)
			{
				GEOSGeom_destroy_r(lwgeom_geos_context(), edgeg);
				_lwt_release_edges(edges, num);
				lwerror("Could not convert edge geometry to GEOS: %s", lwgeom_geos_errmsg);
				return -1;
			}
			equals = GEOSEquals_r(lwgeom_geos_context(), gg, edgeg);
			GEOSGeom_destroy_r(lwgeom_geos_context(), gg);
			if (equals == 2)
			{
				GEOSGeom_destroy_r(lwgeom_geos_context(), edgeg);
				_lwt_release_edges(edges, num);
				lwerror("GEOSEquals exception: %s", lwgeom_geos_errmsg);
				return -1;
			}
			if (equals)
			{
				id = e->edge_id;
				/* Check if direction also matches */
				if (forward)
				{
					/* If input line is closed, we use winding order */
					if (lwline_is_closed(edge))
					{
						if (ptarray_isccw(edge->points) == ptarray_isccw(e->geom->points))
						{
							*forward = 1;
						}
						else
						{
							*forward = 0;
						}
					}
					else
					{
						/* Input line is not closed, checking fist point is enough */
						if (memcmp(getPoint_internal(edge->points, 0),
							   getPoint_internal(e->geom->points, 0),
							   sizeof(POINT2D)) == 0)
						{
							*forward = 1;
						}
						else
						{
							*forward = 0;
						}
					}
				}
				GEOSGeom_destroy_r(lwgeom_geos_context(), edgeg);
				_lwt_release_edges(edges, num);
				return id;
			}
		}
		GEOSGeom_destroy_r(lwgeom_geos_context(), edgeg);
		_lwt_release_edges(edges, num);
	}

	return 0;
}

/**
 * Check the motion of a snapped edge, invoke lwerror if the movement
 * hits any other edge or node
 *
 * @param topo the Topology we are working on
 * @param splitC the result of the edge being split
 * @param edge the edge before the split/snap
 * @param existingEdge an edge on which one component of the split edge collapsed, or null if no collapse happened.
 * @param splitNodeEdges all edges attached to the split node
 *
 * TODO: check that newSplitEdgeLine retains its position in the edge end star (see ticket #5786)
 * TODO: check that the motion range does not contain any node
 *
 */
/*
 * Verify that snapping edge to splitC does not sweep over any non-participant
 * node or edge (rejecting swept collisions before any topology mutation).
 */
static int
_lwt_SnapEdge_checkMotion(LWT_TOPOLOGY *topo,
			  const LWCOLLECTION *splitC,
			  const LWT_ISO_EDGE *edge,
			  const LWT_ISO_EDGE *const *existingEdges,
			  size_t n_existing,
			  LWT_ELEMID snap_node_id,
			  const POINT2D *snap_pt,
			  const LWT_ELEMID *cosnap_ids,
			  size_t n_cosnap,
			  bool skip_cosnap_edges)
{
	LWLINE *split0 = lwgeom_as_lwline(splitC->geoms[0]);
	LWLINE *split1 = lwgeom_as_lwline(splitC->geoms[1]);
	POINTARRAY *new_pa = ptarray_clone_deep(split0->points);
	LWLINE *new_line;
	LWT_ELEMID bad_id = 0;
	bool bad_is_node = false;
	int status;

	if (!new_pa || LW_SUCCESS != ptarray_append_ptarray(new_pa, split1->points, 0))
	{
		if (new_pa)
			ptarray_free(new_pa);
		lwerror("Could not build snapped edge geometry");
		return -1;
	}
	new_line = lwline_construct(topo->srid, NULL, new_pa);

	status = _lwt_CheckEdgeMotionSweep(topo,
					   edge->edge_id,
					   edge->start_node,
					   edge->end_node,
					   edge->geom,
					   new_line,
					   split0,
					   split1,
					   snap_node_id,
					   snap_pt,
					   existingEdges,
					   n_existing,
					   cosnap_ids,
					   n_cosnap,
					   skip_cosnap_edges,
					   true,
					   &bad_id,
					   &bad_is_node);
	lwline_free(new_line);
	if (status > 0)
	{
		lwerror("snapping edge %" LWTFMT_ELEMID " to new node moves it past %s %" LWTFMT_ELEMID,
			edge->edge_id,
			bad_is_node ? "node" : "edge",
			bad_id);
		return -1;
	}
	return status;
}

/*
 * Snap an edge to an existing node and split it there.
 * Return number of newly created edges (0 or 1) on success, -1 on error.
 */
static int
_lwt_SnapEdgeToExistingNode_cosnapped(LWT_TOPOLOGY *topo,
				      LWT_ISO_NODE *node,
				      LWT_ISO_EDGE *edge, /* known to require an update from DB for the edge linking and
							     face labelling - geometry is fine */
				      double tol,
				      const LWT_ELEMID *cosnap_ids,
				      size_t n_cosnap)
{
	LWGEOM *prj = lwpoint_as_lwgeom(node->geom);
	const POINT2D *pt = getPoint2d_cp(lwgeom_as_lwpoint(prj)->point, 0);
	LWGEOM *splitE = NULL;
	int snap_res;

	LWDEBUGF(1, "Experimental handling of within-tolerance edge %" LWTFMT_ELEMID, edge->edge_id);
	snap_res = _lwt_SnapAndSplitEdge(edge->geom, prj, tol, true, &splitE);
	if (snap_res <= 0)
		return snap_res;

	LWCOLLECTION *splitC = lwgeom_as_lwcollection(splitE);

	/* An existing node supplies the Z of the cut in both halves. */
	if (FLAGS_GET_Z(prj->flags) && FLAGS_GET_Z(splitC->flags))
		_lwt_SetSplitNode(splitC, node->geom);

	LWT_NODE_EDGES *firstNodeEdges = lwt_nodeEdges_loadFromDB(topo, edge->start_node, LWT_COL_EDGE_ALL);
	if (!firstNodeEdges)
	{
		lwerror("No edges found in DB to be incident to split edge's first node");
		return -1;
	}
	LWT_NODE_EDGES *lastNodeEdges = lwt_nodeEdges_loadFromDB(topo, edge->end_node, LWT_COL_EDGE_ALL);
	if (!lastNodeEdges)
	{
		lwerror("No edges found in DB to be incident to split edge's last node");
		return -1;
	}
	LWT_NODE_EDGES *splitNodeEdges = lwt_nodeEdges_loadFromDB(topo, node->node_id, LWT_COL_EDGE_ALL);
	if (!splitNodeEdges)
	{
		lwerror("No edges found in DB to be incident to split node");
		return -1;
	}

	/* Update split edge reference as it was possibly changed by previous call */
	for (uint64_t t = 0; t < firstNodeEdges->numEdges; t++)
	{
		if (firstNodeEdges->edges[t].edge_id == edge->edge_id)
		{
			edge = &(firstNodeEdges->edges[t]);
			break;
		}
	}

	LWDEBUGF(1,
		 "Split edge %" LWTFMT_ELEMID " start condition: next_right:%" LWTFMT_ELEMID
		 ", next_left:%" LWTFMT_ELEMID ", face_right:%" LWTFMT_ELEMID ", face_left:%" LWTFMT_ELEMID
		 ", start_node:%" LWTFMT_ELEMID ", end_node:%" LWTFMT_ELEMID,
		 edge->edge_id,
		 edge->next_right,
		 edge->next_left,
		 edge->face_right,
		 edge->face_left,
		 edge->start_node,
		 edge->end_node);

	int ret;

	uint64_t n;
	LWT_ELEMID replacedBy[2];
	LWT_ISO_EDGE *existingEdges[2];
	// int replacedByForward[2];
	edgeend splitNodeEdgeEnds[2];
	for (n = 0; n < 2; ++n)
	{
		int forward;
		/* TODO: directly get full existing edge rather than just id * */
		LWT_ELEMID existingEdgeId = _lwt_GetEqualEdge(topo, lwgeom_as_lwline(splitC->geoms[n]), &forward);
		if (existingEdgeId == -1)
		{
			/* probably too late, due to internal lwerror */
			return -1;
		}
		existingEdges[n] = NULL;
		if (existingEdgeId == 0)
		{
			LWDEBUGF(1, "Split component %" PRIu64 " is a new edge, computing edgeEndInfo", n);
			{
				// Compute nextCW and nextCCW of the split edge now
				// incident to the split point

				POINT2D op; /* other point */
				if (n == 1)
				{
					ret = _lwt_FirstDistinctVertex2D(
					    lwgeom_as_lwline(splitC->geoms[1])->points, // const POINTARRAY* pa,
					    pt,                                         // POINT2D *ref,
					    0,                                          // int from,
					    1,                                          // int dir,
					    &op                                         // POINT2D *op
					);
					if (!ret)
					{
						lwerror("No distinct vertices found on second part of split edge");
						return -1; /* lwerror should have been raised */
					}
				}
				else
				{
					const POINTARRAY *pa = lwgeom_as_lwline(splitC->geoms[0])->points;
					ret = _lwt_FirstDistinctVertex2D(pa,              // const POINTARRAY* pa,
									 pt,              // POINT2D *ref,
									 pa->npoints - 1, // int from,
									 -1,              // int dir,
									 &op              // POINT2D *op
					);
					if (!ret)
					{
						lwerror("No distinct vertices found on first part of split edge");
						return -1; /* lwerror should have been raised */
					}
				}
				if (!_lwt_EdgeEndSetDirection(&(splitNodeEdgeEnds[n]), pt, &op))
				{
					lwerror("error computing azimuth of split endpoint [%.15g %.15g,%.15g %.15g]",
						op.x,
						op.y,
						pt->x,
						pt->y);
					return -1;
				}
				LWDEBUGF(1,
					 "Direction of split component %" PRIu64 " edgeend [%.15g %.15g,%.15g %.15g]",
					 n,
					 op.x,
					 op.y,
					 pt->x,
					 pt->y);
				ret = _lwt_FindAdjacentEdges(topo, node->node_id, &(splitNodeEdgeEnds[n]), NULL, -1);
				if (!ret)
				{
					lwerror("Unexpected backend return: _lwt_FindAdjacentEdges(%" LWTFMT_ELEMID
						") found no edges when we previously split edge %" LWTFMT_ELEMID
						"d on it",
						node->node_id,
						edge->edge_id);
					return -1;
				}
				LWDEBUGF(1,
					 "Component %" PRIu64 " of split edge %" LWTFMT_ELEMID
					 " next CW is %" LWTFMT_ELEMID ", next CCW is %" LWTFMT_ELEMID,
					 n,
					 edge->edge_id,
					 splitNodeEdgeEnds[n].nextCW,
					 splitNodeEdgeEnds[n].nextCCW);
			}
		}
		else
		{
			LWDEBUGF(1,
				 "Split component %" PRIu64 " matches existing edge %" LWTFMT_ELEMID " (%s)",
				 n,
				 existingEdgeId,
				 forward ? "forward" : "backward");
			/* Get existing edge */
			for (uint64_t t = 0; t < splitNodeEdges->numEdges; t++)
			{
				if (splitNodeEdges->edges[t].edge_id == existingEdgeId)
				{
					existingEdges[n] = &(splitNodeEdges->edges[t]);
					break;
				}
			}
			if (existingEdges[n] == NULL)
			{
				lwerror("could not find edge %" LWTFMT_ELEMID
					" in database, but _lwt_GetEqualEdges said it was there",
					existingEdgeId);
				return -1;
			}
		}

		replacedBy[n] = existingEdgeId;
	}

	if (-1 == _lwt_SnapEdge_checkMotion(topo,
					    splitC,
					    edge,
					    (const LWT_ISO_EDGE *const *)existingEdges,
					    2,
					    node->node_id,
					    NULL,
					    cosnap_ids,
					    n_cosnap,
					    false))
		return -1;

	LWT_ISO_EDGE updatedEdge = {0};
	int updateFlags;
	LWT_ISO_EDGE selEdge = {0};

	if ((replacedBy[0] != 0 && replacedBy[1] == 0) || (replacedBy[1] != 0 && replacedBy[0] == 0))
	{
		/* One side of the snapped edge collapsed to an existing edge */

		LWT_ISO_EDGE *existingEdge;
		edgeend *splitNodeEdgeEndInfo;
		LWLINE *newSplitEdgeLine;
		int splitNodeNewEdgeOutgoing; // The new split edge goes out of the split node

		if (replacedBy[1] == 0)
		/* First part of edge is the existing edge */
		{
			existingEdge = existingEdges[0];
			newSplitEdgeLine = lwgeom_as_lwline(splitC->geoms[1]);
			splitNodeEdgeEndInfo = &(splitNodeEdgeEnds[1]);
			splitNodeNewEdgeOutgoing = 1;
		}
		else
		/* Second part of edge is the existing edge */
		{
			existingEdge = existingEdges[1];
			newSplitEdgeLine = lwgeom_as_lwline(splitC->geoms[0]);
			splitNodeEdgeEndInfo = &(splitNodeEdgeEnds[0]);
			splitNodeNewEdgeOutgoing = 0;
		}

		LWDEBUGF(1,
			 "Existing edge %" LWTFMT_ELEMID " (post-modEdgeSplit) next_right:%" LWTFMT_ELEMID
			 ", next_left:%" LWTFMT_ELEMID ", face_right:%" LWTFMT_ELEMID ", face_left:%" LWTFMT_ELEMID,
			 existingEdge->edge_id,
			 existingEdge->next_right,
			 existingEdge->next_left,
			 existingEdge->face_right,
			 existingEdge->face_left);

		/*****
		 *
		 * Update edge linking
		 *
		 */

		/*
		 * Update next CW / CCW edges on split node
		 * (fix linking on split node)
		 */

		/* Update next CCW edge */
		{
			LWT_ELEMID nextEdge, sideFace;
			if (splitNodeNewEdgeOutgoing)
			{
				nextEdge = edge->edge_id;
				sideFace = edge->face_left;
			}
			else
			{
				nextEdge = -edge->edge_id;
				sideFace = edge->face_right;
			}

			LWDEBUGF(1,
				 "Setting nextEdge/sideFace of CCW edge %" LWTFMT_ELEMID " to %" LWTFMT_ELEMID
				 "/%" LWTFMT_ELEMID,
				 splitNodeEdgeEndInfo->nextCCW,
				 nextEdge,
				 sideFace);

			if (splitNodeEdgeEndInfo->nextCCW > 0)
			{
				selEdge.edge_id = splitNodeEdgeEndInfo->nextCCW;
				updatedEdge.next_right = nextEdge;
				updatedEdge.face_right = sideFace;
				updateFlags = LWT_COL_EDGE_NEXT_RIGHT | LWT_COL_EDGE_FACE_RIGHT;
				LWDEBUGF(1,
					 "Will update next_right/face_right of outgoing CCW edge %" LWTFMT_ELEMID
					 " to %" LWTFMT_ELEMID "/%" LWTFMT_ELEMID,
					 selEdge.edge_id,
					 nextEdge,
					 sideFace);
			}
			else
			{
				selEdge.edge_id = -splitNodeEdgeEndInfo->nextCCW;
				updatedEdge.next_left = nextEdge;
				updatedEdge.face_left = sideFace;
				updateFlags = LWT_COL_EDGE_NEXT_LEFT | LWT_COL_EDGE_FACE_LEFT;
				LWDEBUGF(1,
					 "Will update next_left/face_left of incoming CCW edge %" LWTFMT_ELEMID
					 " to %" LWTFMT_ELEMID "/%" LWTFMT_ELEMID,
					 selEdge.edge_id,
					 nextEdge,
					 sideFace);
			}

			ret = lwt_be_updateEdges(
			    topo, &selEdge, LWT_COL_EDGE_EDGE_ID, &updatedEdge, updateFlags, NULL, 0);
			if (ret == -1)
			{
				PGTOPO_BE_ERROR();
				return -1;
			}
			else if (ret == 0)
			{
				lwerror("Edge %" LWTFMT_ELEMID " disappeared during operations", selEdge.edge_id);
				return -1;
			}
			else if (ret > 1)
			{
				lwerror("More than a single edge found with id %" LWTFMT_ELEMID
					" ! (corrupted topology?)",
					selEdge.edge_id);
				return -1;
			}
		}

		/* Update next CW edge on split node */
		{
			LWT_ELEMID sideFace;
			if (splitNodeNewEdgeOutgoing)
			{
				sideFace = edge->face_right;
			}
			else
			{
				sideFace = edge->face_left;
			}

			LWDEBUGF(1,
				 "Setting sideFace of CW edge %" LWTFMT_ELEMID " to %" LWTFMT_ELEMID,
				 splitNodeEdgeEndInfo->nextCW,
				 sideFace);

			if (splitNodeEdgeEndInfo->nextCW > 0)
			{
				selEdge.edge_id = splitNodeEdgeEndInfo->nextCW;
				updatedEdge.face_left = sideFace;
				updateFlags = LWT_COL_EDGE_FACE_LEFT;
				LWDEBUGF(1,
					 "Updating left_face of edge %" LWTFMT_ELEMID
					 ", outgoing next CW of new split edge on split node",
					 selEdge.edge_id);
			}
			else
			{
				selEdge.edge_id = -splitNodeEdgeEndInfo->nextCW;
				updatedEdge.face_right = sideFace;
				updateFlags = LWT_COL_EDGE_FACE_RIGHT;
				LWDEBUGF(1,
					 "Updating right_face of edge %" LWTFMT_ELEMID
					 ", incoming next CW of new split edge on split node",
					 selEdge.edge_id);
			}

			ret = lwt_be_updateEdges(
			    topo, &selEdge, LWT_COL_EDGE_EDGE_ID, &updatedEdge, updateFlags, NULL, 0);
			if (ret == -1)
			{
				PGTOPO_BE_ERROR();
				return -1;
			}
			else if (ret == 0)
			{
				lwerror("Edge %" LWTFMT_ELEMID " disappeared during operations", selEdge.edge_id);
				return -1;
			}
			else if (ret > 1)
			{
				lwerror("More than a single edge found with edge_id %" LWTFMT_ELEMID
					" ! (corrupted topology?)",
					selEdge.edge_id);
				return -1;
			}
		}

		/*
		 * Update links to now-disappeared edgeend
		 * on the node originally in common with
		 * the existing node
		 */

		LWT_ISO_EDGE *nextCCWEdge = NULL;
		int nextCCWEdgeIsIncoming = 0;
		int collapsedEdgeIsIncoming;

		LWT_ELEMID commonNodeID;

		LWT_NODE_EDGES *commonNodeEdges;
		if (replacedBy[0])
		{
			commonNodeEdges = firstNodeEdges;
			commonNodeID = edge->start_node;
			collapsedEdgeIsIncoming = 0;
		}
		else
		{
			commonNodeEdges = lastNodeEdges;
			commonNodeID = edge->end_node;
			collapsedEdgeIsIncoming = 1;
		}

		// Update next CCW edge
		{
			LWT_ELEMID signedCollapsedEdgeID = collapsedEdgeIsIncoming ? -edge->edge_id : edge->edge_id;

			LWDEBUGF(1,
				 "Looking for next CCW edge of split edge %" LWTFMT_ELEMID
				 " on common node %" LWTFMT_ELEMID " having %" PRIu64 " attached edges",
				 edge->edge_id,
				 commonNodeID,
				 commonNodeEdges->numEdges);

			/* Find next CCW edge */
			for (uint64_t t = 0; t < commonNodeEdges->numEdges; t++)
			{
				LWT_ISO_EDGE *et = &(commonNodeEdges->edges[t]);

				LWDEBUGF(1,
					 "common node edge %" LWTFMT_ELEMID " has next_left:%" LWTFMT_ELEMID
					 " next_right:%" LWTFMT_ELEMID,
					 et->edge_id,
					 et->next_left,
					 et->next_right);

				if (et->start_node == commonNodeID && et->next_right == signedCollapsedEdgeID)
				{
					nextCCWEdge = et;
					nextCCWEdgeIsIncoming = 0;
					break;
				}
				if (et->end_node == commonNodeID && et->next_left == signedCollapsedEdgeID)
				{
					nextCCWEdge = et;
					nextCCWEdgeIsIncoming = 1;
					break;
				}
			}
			if (!nextCCWEdge)
			{
				lwerror("Could not find nextCCW edge on common node %" LWTFMT_ELEMID, commonNodeID);
				return -1;
			}

			LWDEBUGF(1,
				 "Next CCW edge of split edge %" LWTFMT_ELEMID " on common node %" LWTFMT_ELEMID
				 " is (%s) %" LWTFMT_ELEMID,
				 edge->edge_id,
				 commonNodeID,
				 nextCCWEdgeIsIncoming ? "incoming" : "outgoing",
				 nextCCWEdge->edge_id);

			if (nextCCWEdge->edge_id == existingEdge->edge_id)
			{
				LWDEBUG(1, "Next CCW edge is existing/collapse edge, will not update here");
			}
			else
			{
				/*
				 *  TODO: the nextCCW is only of interest IFF the collapse
				 *        happened clockwise!
				 *
				 *  just update to the split edge id (positive or negative
				 *  depending on whether it was outgoing or incoming in the
				 *  common node)
				 */
				LWT_ELEMID newNextEdge = existingEdge->start_node == commonNodeID
							     ? existingEdge->edge_id
							     : -existingEdge->edge_id;

				selEdge.edge_id = nextCCWEdge->edge_id;
				if (nextCCWEdgeIsIncoming)
				{
					updatedEdge.next_left = newNextEdge;
					updateFlags = LWT_COL_EDGE_NEXT_LEFT;
					LWDEBUGF(1,
						 "Updating next_left of incoming next CCW edge %" LWTFMT_ELEMID
						 " to %" LWTFMT_ELEMID,
						 selEdge.edge_id,
						 newNextEdge);
				}
				else
				{
					updatedEdge.next_right = newNextEdge;
					updateFlags = LWT_COL_EDGE_NEXT_RIGHT;
					LWDEBUGF(1,
						 "Updating next_right of outgoing next CCW edge %" LWTFMT_ELEMID
						 " to %" LWTFMT_ELEMID,
						 selEdge.edge_id,
						 newNextEdge);
				}
				ret = lwt_be_updateEdges(
				    topo, &selEdge, LWT_COL_EDGE_EDGE_ID, &updatedEdge, updateFlags, NULL, 0);
				if (ret == -1)
				{
					PGTOPO_BE_ERROR();
					return -1;
				}
				else if (ret == 0)
				{
					lwerror("Edge %" LWTFMT_ELEMID " disappeared during operations",
						selEdge.edge_id);
					return -1;
				}
				else if (ret > 1)
				{
					lwerror("More than a single edge found with next_left %" LWTFMT_ELEMID
						" ! (corrupted topology?)",
						selEdge.next_left);
					return -1;
				}
			}
		}

		/*****
		 *
		 * Update the existing edge our split edge collapsed to
		 *
		 */

		selEdge.edge_id = existingEdge->edge_id;
		updateFlags = 0;
		if (existingEdge->next_left == edge->edge_id)
		{
			updatedEdge.next_left = edge->next_right;
			updateFlags |= LWT_COL_EDGE_NEXT_LEFT;
			LWDEBUGF(1,
				 "Will update next_left of existing edge %" LWTFMT_ELEMID " to %" LWTFMT_ELEMID,
				 selEdge.edge_id,
				 updatedEdge.next_left);
		}
		if (existingEdge->next_right == edge->edge_id)
		{
			updatedEdge.next_right = edge->next_right;
			updateFlags |= LWT_COL_EDGE_NEXT_RIGHT;
			LWDEBUGF(1,
				 "Will update next_right of existing edge %" LWTFMT_ELEMID " to %" LWTFMT_ELEMID,
				 selEdge.edge_id,
				 updatedEdge.next_right);
		}
		if (existingEdge->next_left == -edge->edge_id)
		{
			updatedEdge.next_left = edge->next_left;
			updateFlags |= LWT_COL_EDGE_NEXT_LEFT;
			LWDEBUGF(1,
				 "Will update next_left of existing edge %" LWTFMT_ELEMID " to %" LWTFMT_ELEMID,
				 selEdge.edge_id,
				 updatedEdge.next_left);
		}
		if (existingEdge->next_right == -edge->edge_id)
		{
			updatedEdge.next_right = edge->next_left;
			updateFlags |= LWT_COL_EDGE_NEXT_RIGHT;
			LWDEBUGF(1,
				 "Will update next_right of existing edge %" LWTFMT_ELEMID " to %" LWTFMT_ELEMID,
				 selEdge.edge_id,
				 updatedEdge.next_right);
		}
		if (updateFlags)
		{
			ret = lwt_be_updateEdges(
			    topo, &selEdge, LWT_COL_EDGE_EDGE_ID, &updatedEdge, updateFlags, NULL, 0);
			if (ret == -1)
			{
				PGTOPO_BE_ERROR();
				return -1;
			}
			else if (ret == 0)
			{
				lwerror("Edge being split (%" LWTFMT_ELEMID ") disappeared during operations?",
					selEdge.edge_id);
				return -1;
			}
			else if (ret > 1)
			{
				lwerror("More than a single edge found with id %" LWTFMT_ELEMID " !", selEdge.edge_id);
				return -1;
			}
		}

		/*****
		 *
		 * Update the split edge
		 *
		 */

		selEdge.edge_id = edge->edge_id;
		updatedEdge.geom = newSplitEdgeLine;
		updateFlags = LWT_COL_EDGE_GEOM;
		if (splitNodeNewEdgeOutgoing)
		{
			updatedEdge.start_node = node->node_id;
			updatedEdge.next_right = splitNodeEdgeEndInfo->nextCW;
			updateFlags |= LWT_COL_EDGE_START_NODE;
			updateFlags |= LWT_COL_EDGE_NEXT_RIGHT;
			LWDEBUGF(1,
				 "Updating split edge %" LWTFMT_ELEMID " start node to %" LWTFMT_ELEMID
				 " and next_right to %" LWTFMT_ELEMID,
				 selEdge.edge_id,
				 updatedEdge.start_node,
				 updatedEdge.next_right);
		}
		else
		{
			updatedEdge.end_node = node->node_id;
			updatedEdge.next_left = splitNodeEdgeEndInfo->nextCW;
			updateFlags |= LWT_COL_EDGE_END_NODE;
			updateFlags |= LWT_COL_EDGE_NEXT_LEFT;
			LWDEBUGF(1,
				 "Updating split edge %" LWTFMT_ELEMID " end node to %" LWTFMT_ELEMID
				 " and next_left to %" LWTFMT_ELEMID,
				 selEdge.edge_id,
				 updatedEdge.end_node,
				 updatedEdge.next_left);
		}

		ret = lwt_be_updateEdges(topo, &selEdge, LWT_COL_EDGE_EDGE_ID, &updatedEdge, updateFlags, NULL, 0);
		if (ret == -1)
		{
			PGTOPO_BE_ERROR();
			return -1;
		}
		else if (ret == 0)
		{
			lwerror("Edge being split (%" LWTFMT_ELEMID ") disappeared during operations?",
				selEdge.edge_id);
			return -1;
		}
		else if (ret > 1)
		{
			lwerror("More than a single edge found with id %" LWTFMT_ELEMID " !", selEdge.edge_id);
			return -1;
		}

		/************
		 *
		 * Update split-edge collapsed side face MBR, if needed
		 *
		 */

		if (edge->face_left != edge->face_right)
		{
			LWT_ELEMID face_ids[2] = {edge->face_right, edge->face_left};
			if (_lwt_UpdateFaceMBRs(topo, face_ids, 2) < 0)
				return -1;
		}

		/************
		 *
		 * Update TopoGeometries composition
		 *
		 */

		LWDEBUGF(1,
			 "Updating lineal TopoGeometry composition to add edge %" LWTFMT_ELEMID
			 " to features composed by edge %" LWTFMT_ELEMID,
			 existingEdge->edge_id,
			 edge->edge_id);
		ret = lwt_be_updateTopoGeomEdgeSplit(topo, edge->edge_id, existingEdge->edge_id, -1);
		if (!ret)
		{
			PGTOPO_BE_ERROR();
			return -1;
		}

		return 0;
	}
	else if (replacedBy[0] == 0 && replacedBy[1] == 0)
	{
		/* Neither sides of the snapped edge collapsed to an existing edge */

		/* New edge is the outgoing one, by design */
		LWT_ISO_EDGE newEdge = {0};
		newEdge.edge_id = lwt_be_getNextEdgeId(topo);
		if (newEdge.edge_id == -1)
		{
			PGTOPO_BE_ERROR();
			return -1;
		}
		newEdge.geom = lwgeom_as_lwline(splitC->geoms[1]);
		newEdge.end_node = edge->end_node;
		newEdge.start_node = node->node_id;
		/* Seed the split pair with mutual linkage; nodeStar may replace these
		 * with the actual neighboring edges below.
		 */
		newEdge.next_right = -edge->edge_id;
		if (edge->next_left == -edge->edge_id)
		{
			newEdge.next_left = -newEdge.edge_id;
		}
		else
		{
			newEdge.next_left = edge->next_left; /* unchanged */
		}
		newEdge.face_left = edge->face_left;   /* to be changed later */
		newEdge.face_right = edge->face_right; /* to be changed later */

		/* Updated edge is the incoming one, by design */
		updatedEdge.edge_id = edge->edge_id;
		updatedEdge.geom = lwgeom_as_lwline(splitC->geoms[0]);
		updatedEdge.end_node = node->node_id;
		updatedEdge.next_left = newEdge.edge_id;

		LWT_EDGEEND_STAR *nodeStar = lwt_edgeEndStar_init(node->node_id);
		for (uint64_t t = 0; t < splitNodeEdges->numEdges; t++)
		{
			lwt_edgeEndStar_addEdge(nodeStar, &(splitNodeEdges->edges[t]));
		}
		lwt_edgeEndStar_addEdge(nodeStar, &updatedEdge);
		lwt_edgeEndStar_addEdge(nodeStar, &newEdge);

		/* There cannot be anything in the middle of the two components,
		 * so both sides will give the same nextCCW and same nextCW */

		lwt_EdgeEndStar_debugPrint(nodeStar);

		const LWT_EDGEEND *ee0 = lwt_edgeEndStar_getNextCW(nodeStar, &updatedEdge, 0); // incoming
		LWDEBUGF(1,
			 "* NextCW of incoming snap-edge component is %s %" LWTFMT_ELEMID,
			 ee0->outgoing ? "outgoing" : "incoming",
			 ee0->edge->edge_id);
		if (ee0->outgoing)
		{
			updatedEdge.next_left = ee0->edge->edge_id;
		}
		else
		{
			updatedEdge.next_left = -ee0->edge->edge_id;
		}
		int splitFaceOnLeft = 1;
		if (ee0->edge->edge_id == newEdge.edge_id)
		{
			splitFaceOnLeft = 0;
		}

		const LWT_EDGEEND *ee1 = lwt_edgeEndStar_getNextCW(nodeStar, &newEdge, 1); // outgoing
		LWDEBUGF(1,
			 "* NextCW of outgoing snap-edge component is %s %" LWTFMT_ELEMID,
			 ee1->outgoing ? "outgoing" : "incoming",
			 ee1->edge->edge_id);
		if (ee1->outgoing)
		{
			newEdge.next_right = ee1->edge->edge_id;
		}
		else
		{
			newEdge.next_right = -ee1->edge->edge_id;
		}

		int ret = lwt_be_insertEdges(topo, &newEdge, 1);
		if (ret != 1)
		{
			PGTOPO_BE_ERROR();
			return -1;
		}

		/* Updating the first portion of the edge */
		selEdge.edge_id = edge->edge_id;
		ret = lwt_be_updateEdges(topo,
					 &selEdge,
					 LWT_COL_EDGE_EDGE_ID,
					 &updatedEdge,
					 LWT_COL_EDGE_NEXT_LEFT | LWT_COL_EDGE_GEOM | LWT_COL_EDGE_END_NODE,
					 NULL,
					 0);
		if (ret == -1)
		{
			PGTOPO_BE_ERROR();
			return -1;
		}
		else if (ret == 0)
		{
			lwerror("Edge being split (%" LWTFMT_ELEMID ") disappeared during operations?",
				selEdge.edge_id);
			return -1;
		}
		else if (ret > 1)
		{
			lwerror("More than a single edge found with id %" LWTFMT_ELEMID " !", selEdge.edge_id);
			return -1;
		}

		/* Update CCW edges if needed */
		ee0 = lwt_edgeEndStar_getNextCCW(nodeStar, &updatedEdge, 0); // incoming
		LWDEBUGF(1,
			 "* NextCCW of incoming snap-edge component is %s %" LWTFMT_ELEMID,
			 ee0->outgoing ? "outgoing" : "incoming",
			 ee0->edge->edge_id);
		if (ee0->edge->edge_id != newEdge.edge_id)
		{
			selEdge.edge_id = ee0->edge->edge_id;
			if (ee0->outgoing)
			{
				updatedEdge.next_right = -edge->edge_id;
				updateFlags = LWT_COL_EDGE_NEXT_RIGHT;
			}
			else
			{
				updatedEdge.next_left = -edge->edge_id;
				updateFlags = LWT_COL_EDGE_NEXT_LEFT;
			}

			LWDEBUGF(1,
				 "Updating edge %" LWTFMT_ELEMID ", %s nextCCW of incoming snap-edge",
				 selEdge.edge_id,
				 ee0->outgoing ? "outgoing" : "incoming");
			ret = lwt_be_updateEdges(
			    topo, &selEdge, LWT_COL_EDGE_EDGE_ID, &updatedEdge, updateFlags, NULL, 0);
			if (ret == -1)
			{
				PGTOPO_BE_ERROR();
				return -1;
			}
			else if (ret == 0)
			{
				lwerror("Edge being split (%" LWTFMT_ELEMID ") disappeared during operations?",
					selEdge.edge_id);
				return -1;
			}
			else if (ret > 1)
			{
				lwerror("More than a single edge found with id %" LWTFMT_ELEMID " !", selEdge.edge_id);
				return -1;
			}
		}

		/* Update CCW edge of outgoing portion if needed */
		ee1 = lwt_edgeEndStar_getNextCCW(nodeStar, &newEdge, 1); // outgoing
		LWDEBUGF(1,
			 "* NextCCW of outgoing snap-edge component is %s %" LWTFMT_ELEMID,
			 ee1->outgoing ? "outgoing" : "incoming",
			 ee1->edge->edge_id);
		if (ee1->edge->edge_id != edge->edge_id)
		{
			selEdge.edge_id = ee1->edge->edge_id;
			if (ee1->outgoing)
			{
				updatedEdge.next_right = newEdge.edge_id;
				updateFlags = LWT_COL_EDGE_NEXT_RIGHT;
			}
			else
			{
				updatedEdge.next_left = newEdge.edge_id;
				updateFlags = LWT_COL_EDGE_NEXT_LEFT;
			}

			LWDEBUGF(1,
				 "Updating edge %" LWTFMT_ELEMID ", %s nextCCW of outgoing snap-edge",
				 selEdge.edge_id,
				 ee1->outgoing ? "outgoing" : "incoming");
			ret = lwt_be_updateEdges(
			    topo, &selEdge, LWT_COL_EDGE_EDGE_ID, &updatedEdge, updateFlags, NULL, 0);
			if (ret == -1)
			{
				PGTOPO_BE_ERROR();
				return -1;
			}
			else if (ret == 0)
			{
				lwerror("Edge being split (%" LWTFMT_ELEMID ") disappeared during operations?",
					selEdge.edge_id);
				return -1;
			}
			else if (ret > 1)
			{
				lwerror("More than a single edge found with id %" LWTFMT_ELEMID " !", selEdge.edge_id);
				return -1;
			}
		}

		/* Remap references pointing to -edge->edge_id at end_node (including self-links on closed edges). */
		if (_lwt_RemapSplitEdgeEndLinks(topo, edge->edge_id, edge->end_node, newEdge.edge_id) < 0)
			return -1;

		/* Handle face split */
		LWT_ELEMID newFaceId1 = 0;
		LWT_ELEMID newFaceId2 = 0;
		LWT_ELEMID oldFaceId;
		LWT_ELEMID nonSplitFaceId;
		LWT_ELEMID signed_new = splitFaceOnLeft ? newEdge.edge_id : -newEdge.edge_id;
		LWT_ELEMID signed_old = splitFaceOnLeft ? edge->edge_id : -edge->edge_id;
		uint64_t nring1 = 0;
		LWT_ELEMID *ring1;

		if (splitFaceOnLeft)
		{
			oldFaceId = edge->face_left;
			nonSplitFaceId = edge->face_right;
		}
		else
		{
			oldFaceId = edge->face_right;
			nonSplitFaceId = edge->face_left;
		}

		ring1 = lwt_be_getRingEdges(topo, signed_new, &nring1, 0);
		if (!ring1)
		{
			PGTOPO_BE_ERROR();
			return -1;
		}

		bool old_in_ring1 = false;
		for (uint64_t ri = 0; ri < nring1; ++ri)
		{
			if (ring1[ri] == signed_old)
			{
				old_in_ring1 = true;
				break;
			}
		}

		if (oldFaceId == 0 || !old_in_ring1)
		{
			LWDEBUGF(1, "Adding face split for split side of new edge %" LWTFMT_ELEMID, signed_new);
			newFaceId1 =
			    _lwt_AddFaceSplitWithRing(topo, signed_new, oldFaceId, 0, ring1, nring1, NULL, NULL, NULL);
			LWDEBUGF(1,
				 "_lwt_AddFaceSplitWithRing(%" LWTFMT_ELEMID ") returned %" LWTFMT_ELEMID,
				 signed_new,
				 newFaceId1);
		}
		lwfree(ring1);

		if (!old_in_ring1)
		{
			LWDEBUGF(1, "Adding face split for split side of updated edge %" LWTFMT_ELEMID, signed_old);
			newFaceId2 = _lwt_AddFaceSplit(topo, signed_old, oldFaceId, 0);
			LWDEBUGF(1,
				 "_lwt_AddFaceSplit(%" LWTFMT_ELEMID ") returned %" LWTFMT_ELEMID,
				 signed_old,
				 newFaceId2);
		}
		if (newFaceId1 == -2 || newFaceId2 == -2)
			return -1;
		if (newFaceId1 < 0)
			newFaceId1 = 0;
		if (newFaceId2 < 0)
			newFaceId2 = 0;

		/************
		 *
		 * Update TopoGeometries composition
		 *
		 */

		ret = lwt_be_updateTopoGeomEdgeSplit(topo, edge->edge_id, newEdge.edge_id, -1);
		if (!ret)
		{
			PGTOPO_BE_ERROR();
			return -1;
		}

		LWDEBUGF(1,
			 "New faces %" LWTFMT_ELEMID " and %" LWTFMT_ELEMID " split from old face %" LWTFMT_ELEMID,
			 newFaceId1,
			 newFaceId2,
			 oldFaceId);
		bool oldFaceDeleted = false;
		if (newFaceId1 > 0 || newFaceId2 > 0)
		{
			ret = lwt_be_updateTopoGeomFaceSplit(
			    topo, oldFaceId, newFaceId1 ? newFaceId1 : oldFaceId, newFaceId2 ? newFaceId2 : oldFaceId);
			if (!ret)
			{
				PGTOPO_BE_ERROR();
				return -1;
			}

			if (newFaceId1 > 0 && newFaceId2 > 0 && oldFaceId != 0)
			{
				LWDEBUGF(1, "Deleting fully replaced face %" LWTFMT_ELEMID, oldFaceId);
				ret = lwt_be_deleteFacesById(topo, &oldFaceId, 1);
				if (ret == -1)
				{
					PGTOPO_BE_ERROR();
					return -1;
				}
				oldFaceDeleted = true;
			}
		}

		LWT_ELEMID refresh_faces[2] = {0, 0};
		if (oldFaceId > 0 && !oldFaceDeleted)
			refresh_faces[0] = oldFaceId;
		if (nonSplitFaceId > 0 && !(oldFaceDeleted && nonSplitFaceId == oldFaceId))
			refresh_faces[1] = nonSplitFaceId;
		if (_lwt_UpdateFaceMBRs(topo, refresh_faces, 2) < 0)
			return -1;

		return 1;
	}
	else if (replacedBy[0] != 0 && replacedBy[1] != 0)
	{
		// Edge was replaced with two existing edges

		// Sanity check
		if (edge->face_right == edge->face_left)
		{
			lwerror("Unexpectedly, dangling edge %" LWTFMT_ELEMID
				" was replaced by "
				"edges %" LWTFMT_ELEMID " and %" LWTFMT_ELEMID " when snap to node %" LWTFMT_ELEMID,
				edge->edge_id,
				replacedBy[0],
				replacedBy[1],
				node->node_id);
			return -1;
		}

		LWT_ELEMID collapsedFace = 0;
		LWT_ELEMID replacingFace = 0;

		if (FP_ABS(edge->next_right) == replacedBy[0])
		{
			/* Face on the right of the removed edge disappeared */
			// We need to update nextCW on first node and nextCCW on last node
			collapsedFace = edge->face_right;
			replacingFace = edge->face_left;
		}
		else
		{
			/* Face on the left of the removed edge disappeared */
			// We need to update nextCCW on first node and nextCW on last node
			collapsedFace = edge->face_left;
			replacingFace = edge->face_right;
		}

		// const LWT_ISO_EDGE *sp_nextCCW = 0;
		// const LWT_ISO_EDGE *ep_nextCCW = 0;

		// Update CCW edge on first node
		updateFlags = 0;
		for (uint64_t t = 0; t < firstNodeEdges->numEdges; t++)
		{
			const LWT_ISO_EDGE *in = &(firstNodeEdges->edges[t]);
			if (in->edge_id == edge->edge_id)
				continue;
			if (in->next_right == edge->edge_id)
			{
				selEdge.edge_id = in->edge_id;
				updatedEdge.next_right = edge->next_right;
				updateFlags = LWT_COL_EDGE_NEXT_RIGHT;
				if (in->face_right == collapsedFace)
				{
					updatedEdge.face_right = replacingFace;
					updateFlags |= LWT_COL_EDGE_FACE_RIGHT;
				}
				// sp_nextCCW = in;
				break;
			}
			if (in->next_left == edge->edge_id)
			{
				selEdge.edge_id = in->edge_id;
				updatedEdge.next_left = edge->next_right;
				updateFlags = LWT_COL_EDGE_NEXT_LEFT;
				if (in->face_left == collapsedFace)
				{
					updatedEdge.face_left = replacingFace;
					updateFlags |= LWT_COL_EDGE_FACE_LEFT;
				}
				// sp_nextCCW = in;
				break;
			}
		}
		if (updateFlags != 0)
		{
			LWDEBUGF(1,
				 "Updating edge %" LWTFMT_ELEMID ", %s nextCCW of outgoing snap-edge",
				 selEdge.edge_id,
				 updateFlags & LWT_COL_EDGE_NEXT_LEFT ? "incoming" : "outgoing");
			ret = lwt_be_updateEdges(
			    topo, &selEdge, LWT_COL_EDGE_EDGE_ID, &updatedEdge, updateFlags, NULL, 0);
			if (ret == -1)
			{
				PGTOPO_BE_ERROR();
				return -1;
			}
			else if (ret == 0)
			{
				lwerror("Edge being split (%" LWTFMT_ELEMID ") disappeared during operations?",
					selEdge.edge_id);
				return -1;
			}
			else if (ret > 1)
			{
				lwerror("More than a single edge found with id %" LWTFMT_ELEMID " !", selEdge.edge_id);
				return -1;
			}
		}

		// Update CCW edge on last node
		updateFlags = 0;
		for (uint64_t t = 0; t < lastNodeEdges->numEdges; t++)
		{
			const LWT_ISO_EDGE *in = &(lastNodeEdges->edges[t]);
			if (in->edge_id == edge->edge_id)
				continue;
			if (in->next_right == -edge->edge_id)
			{
				selEdge.edge_id = in->edge_id;
				updatedEdge.next_right = edge->next_left;
				updateFlags = LWT_COL_EDGE_NEXT_RIGHT;
				if (in->face_right == collapsedFace)
				{
					updatedEdge.face_right = replacingFace;
					updateFlags |= LWT_COL_EDGE_FACE_RIGHT;
				}
				break;
			}
			if (in->next_left == -edge->edge_id)
			{
				selEdge.edge_id = in->edge_id;
				updatedEdge.next_left = edge->next_left;
				updateFlags = LWT_COL_EDGE_NEXT_LEFT;
				if (in->face_left == collapsedFace)
				{
					updatedEdge.face_left = replacingFace;
					updateFlags |= LWT_COL_EDGE_FACE_LEFT;
				}
				break;
			}
		}
		if (updateFlags != 0)
		{
			LWDEBUGF(1,
				 "Updating edge %" LWTFMT_ELEMID ", %s nextCCW of incoming snap-edge",
				 selEdge.edge_id,
				 updateFlags & LWT_COL_EDGE_NEXT_LEFT ? "incoming" : "outgoing");
			ret = lwt_be_updateEdges(
			    topo, &selEdge, LWT_COL_EDGE_EDGE_ID, &updatedEdge, updateFlags, NULL, 0);
			if (ret == -1)
			{
				PGTOPO_BE_ERROR();
				return -1;
			}
			else if (ret == 0)
			{
				lwerror("Edge being split (%" LWTFMT_ELEMID ") disappeared during operations?",
					selEdge.edge_id);
				return -1;
			}
			else if (ret > 1)
			{
				lwerror("More than a single edge found with id %" LWTFMT_ELEMID " !", selEdge.edge_id);
				return -1;
			}
		}

		if (collapsedFace == edge->face_right)
		{
			// We need to update side face of nextCW on first node and nextCCW on last node
			// nextCCW on last node was done already, supposedly so we need to do nextCW
			// on first
			if (edge->next_right < 0)
			{
				selEdge.edge_id = -edge->next_right;
				updatedEdge.face_right = replacingFace;
				updateFlags = LWT_COL_EDGE_FACE_RIGHT;
			}
			else
			{
				selEdge.edge_id = edge->next_right;
				updatedEdge.face_left = replacingFace;
				updateFlags = LWT_COL_EDGE_FACE_LEFT;
			}
			LWDEBUGF(1,
				 "Updating %s face of edge %" LWTFMT_ELEMID ", %s nextCW of outgoing snap-edge",
				 updateFlags & LWT_COL_EDGE_FACE_LEFT ? "left" : "right",
				 selEdge.edge_id,
				 updateFlags & LWT_COL_EDGE_FACE_RIGHT ? "incoming" : "outgoing");
			ret = lwt_be_updateEdges(
			    topo, &selEdge, LWT_COL_EDGE_EDGE_ID, &updatedEdge, updateFlags, NULL, 0);
			if (ret == -1)
			{
				PGTOPO_BE_ERROR();
				return -1;
			}
			else if (ret == 0)
			{
				lwerror("Edge being split (%" LWTFMT_ELEMID ") disappeared during operations?",
					selEdge.edge_id);
				return -1;
			}
			else if (ret > 1)
			{
				lwerror("More than a single edge found with id %" LWTFMT_ELEMID " !", selEdge.edge_id);
				return -1;
			}
		}
		else
		{
			// We need to update side face of nextCCW on first node and nextCW on last node
			// nextCCW on first node was done already, supposedly so we need to do nextCW
			// on last
			if (edge->next_left < 0)
			{
				selEdge.edge_id = -edge->next_left;
				updatedEdge.face_right = replacingFace;
				updateFlags = LWT_COL_EDGE_FACE_RIGHT;
			}
			else
			{
				selEdge.edge_id = edge->next_left;
				updatedEdge.face_left = replacingFace;
				updateFlags = LWT_COL_EDGE_FACE_LEFT;
			}
			LWDEBUGF(1,
				 "Updating %s face of edge %" LWTFMT_ELEMID ", %s nextCW of incoming snap-edge",
				 updateFlags & LWT_COL_EDGE_FACE_LEFT ? "left" : "right",
				 selEdge.edge_id,
				 updateFlags & LWT_COL_EDGE_FACE_RIGHT ? "incoming" : "outgoing");
			ret = lwt_be_updateEdges(
			    topo, &selEdge, LWT_COL_EDGE_EDGE_ID, &updatedEdge, updateFlags, NULL, 0);
			if (ret == -1)
			{
				PGTOPO_BE_ERROR();
				return -1;
			}
			else if (ret == 0)
			{
				lwerror("Edge being split (%" LWTFMT_ELEMID ") disappeared during operations?",
					selEdge.edge_id);
				return -1;
			}
			else if (ret > 1)
			{
				lwerror("More than a single edge found with id %" LWTFMT_ELEMID " !", selEdge.edge_id);
				return -1;
			}
		}

		/* Delete the old edge */
		selEdge.edge_id = edge->edge_id;
		LWDEBUGF(1, "Deleting edge %" LWTFMT_ELEMID, selEdge.edge_id);
		ret = lwt_be_deleteEdges(topo, &selEdge, LWT_COL_EDGE_EDGE_ID);
		if (ret == -1)
		{
			PGTOPO_BE_ERROR();
			return -1;
		}

		/* Delete collapsed face */
		LWDEBUGF(1, "Deleting collapsed face %" LWTFMT_ELEMID, collapsedFace);
		int nids = 1;
		ret = lwt_be_deleteFacesById(topo, &collapsedFace, nids);
		if (ret == -1)
		{
			PGTOPO_BE_ERROR();
			return -1;
		}

		/* Delete the collapsed face from composition of TopoGeometries */
		if (!lwt_be_updateTopoGeomFaceHeal(topo, collapsedFace, -1, -1))
		{
			PGTOPO_BE_ERROR();
			return -1;
		}

		if (replacingFace > 0 && _lwt_UpdateFaceMBRs(topo, &replacingFace, 1) < 0)
			return -1;

		return 0;
	}

	// LWDEBUGF(1, "Not handling within-tolerance edge %" LWTFMT_ELEMID, edge->edge_id);
	lwerror("Don't know how to deal with edge %" LWTFMT_ELEMID " replaced by edges %" LWTFMT_ELEMID
		" and %" LWTFMT_ELEMID,
		edge->edge_id,
		replacedBy[0],
		replacedBy[1]);

	return -1;
}

static int
_lwt_SnapEdgeToExistingNode(LWT_TOPOLOGY *topo,
			    LWT_ISO_NODE *node,
			    LWT_ISO_EDGE *edge,
			    double tol)
{
	return _lwt_SnapEdgeToExistingNode_cosnapped(topo, node, edge, tol, NULL, 0);
}

/*
 *
 * Move the given point as close as possible to the
 * closest edge, snap all edges within tolerance to
 * it and split them accordingly.
 *
 * @param edges array of ISO edges with all attributes
 * @param num number of items in edges
 * @param point the point of the new node
 * @param use_point_z preserve explicit TopoGeo_AddPoint elevations on split edges
 * @param preOverlay restrict splitting to the interior of one off-point edge
 * @param moved if not-null will be set to 0 if the point was added
 *              w/out any snapping or 1 otherwise.
 * @param numSplitEdges if not-null will be set to the number of new edges
 *                      created by splitting existing edges.
 *
 * @return id of the new node, 0 if no edge was found below tolerance or -1 on error
 *
 */
static LWT_ELEMID
_lwt_SplitAllEdgesToNewNode(LWT_TOPOLOGY *topo,
			    LWT_ISO_EDGE *edges,
			    uint64_t num,
			    LWPOINT *point,
			    double tol,
			    bool preOverlay,
			    bool use_point_z,
			    int *moved,
			    int *numSplitEdges)
{
	if (numSplitEdges)
		*numSplitEdges = 0;
	if (preOverlay && num != 1)
		return 0;

	uint64_t i, j;
	int created = 0;
	scored_edge *sorted = lwalloc(sizeof(scored_edge) * num);
	LWT_ISO_EDGE *edges2 = NULL;
	LWT_ISO_NODE node;
	node.node_id = 0;         /* unneeded, but hushes a compiler warning */
	LWGEOM *prj;              /* incoming point projected to nearest node or edge */
	const POINT2D *pt = NULL; /* projected 2d point */
	LWGEOM *lwpoint = lwpoint_as_lwgeom(point);

	j = 0;
	for (i = 0; i < num; ++i)
	{
		double dist;
		LWT_ISO_EDGE *e = edges + i;
		/* TODO: use square distance */
		dist = lwgeom_mindistance2d(lwline_as_lwgeom(edges[i].geom), lwpoint_as_lwgeom(point));
		LWDEBUGF(1, "Edge %" LWTFMT_ELEMID " distance: %.15g", e->edge_id, dist);
		/* must be closer than tolerated, unless distance is zero */
		if (dist && dist >= tol)
			continue;
		/* before overlay, an edge the point lies on needs no repair */
		if (!dist && preOverlay)
			continue;
		sorted[j].edge = e;
		sorted[j++].score = dist;
	}
	if (!j)
	{
		lwfree(sorted);
		return 0;
	}

	num = j;
	qsort(sorted, num, sizeof(scored_edge), compare_scored_edge);
	edges2 = lwalloc(sizeof(LWT_ISO_EDGE) * num);
	for (j = 0, i = 0; i < num; ++i)
	{
		if (sorted[i].score == sorted[0].score)
		{
			edges2[j++] = *sorted[i].edge;
		}
		else
		{
			edges2[j++] = *sorted[i].edge;
			// lwline_free(sorted[i].edge->geom);
		}
	}
	num = j;
	lwfree(sorted);
	edges = edges2;

	/* project point to closest edge */
	prj = lwgeom_closest_point(lwline_as_lwgeom(edges[0].geom), lwpoint);
	if (preOverlay)
	{
		const POINTARRAY *pa = edges[0].geom->points;
		const POINT2D *projected = getPoint2d_cp(lwgeom_as_lwpoint(prj)->point, 0);
		if (p2d_same(projected, getPoint2d_cp(pa, 0)) ||
		    p2d_same(projected, getPoint2d_cp(pa, pa->npoints - 1)))
		{
			lwgeom_free(prj);
			lwfree(edges2);
			return 0;
		}
	}
	if (moved)
		*moved = lwgeom_same(prj, lwpoint) ? 0 : 1;
	if (lwgeom_has_z(lwpoint))
	{
		{
			/*
			-- This is a workaround for ClosestPoint lack of Z support:
			-- http://trac.osgeo.org/postgis/ticket/2033
			*/
			LWGEOM *tmp;
			double z;
			POINT4D p4d;
			LWPOINT *prjpt;
			/* add Z to "prj" */
			tmp = lwgeom_force_3dz(prj, 0);
			prjpt = lwgeom_as_lwpoint(tmp);
			getPoint4d_p(point->point, 0, &p4d);
			z = p4d.z;
			getPoint4d_p(prjpt->point, 0, &p4d);
			p4d.z = z;
			ptarray_set_point4d(prjpt->point, 0, &p4d);
			lwgeom_free(prj);
			prj = tmp;
		}
	}

	LWDEBUGG(1, prj, "Projected point");
	node.geom = lwgeom_as_lwpoint(prj);
	node.containing_face = -1; /* means not-isolated */

	LWT_ELEMID *cosnap_ids = NULL;
	size_t n_cosnap = 0;

	if (num > 1)
	{
		LWT_ELEMID *pre_cosnap = lwalloc(sizeof(LWT_ELEMID) * num);
		const POINT2D *prj_pt = getPoint2d_cp(node.geom->point, 0);
		int pre_status = 0;

		for (i = 0; i < num; ++i)
			pre_cosnap[i] = edges[i].edge_id;

		for (i = 1; i < num && pre_status == 0; ++i)
		{
			LWGEOM *splitE = NULL;
			int prep = _lwt_SnapAndSplitEdge(edges[i].geom, prj, tol, true, &splitE);
			if (prep < 0)
				pre_status = -1;
			else if (prep > 0)
				pre_status = _lwt_SnapEdge_checkMotion(topo,
								       lwgeom_as_lwcollection(splitE),
								       &edges[i],
								       NULL,
								       0,
								       0,
								       prj_pt,
								       pre_cosnap,
								       num,
								       true);
			if (splitE)
				lwgeom_free(splitE);
		}
		lwfree(pre_cosnap);
		if (pre_status < 0)
		{
			lwgeom_free(prj);
			lwfree(edges2);
			return -1;
		}
	}

	for (i = 0; i < num; ++i)
	{
		/* The point is on or near one or more edges,
		 * project it to closest edge and then split all
		 * edges to it
		 */

		LWT_ISO_EDGE *e = &(edges[i]);
		LWGEOM *g = lwline_as_lwgeom(e->geom);
		int contains;
		LWT_ELEMID edge_id = e->edge_id;

		if (i)
		{
			{
				int ret = _lwt_SnapEdgeToExistingNode_cosnapped(topo, &node, e, tol, cosnap_ids, n_cosnap);
				if (ret < 0)
				{
					lwgeom_free(prj);
					if (edges2)
						lwfree(edges2);
					if (cosnap_ids)
						lwfree(cosnap_ids);
					lwerror("Something went wrong with _lwt_SnapEdgeToExistingNode");
					return -1;
				}
				created += ret;
				if (i + 1 < num)
				{
					uint64_t nc = 1;
					LWT_ISO_EDGE *node_edges =
					    lwt_be_getEdgeByNode(topo, &node.node_id, &nc, LWT_COL_EDGE_EDGE_ID);
					if (nc != UINT64_MAX && nc > 0 && node_edges)
					{
						if (cosnap_ids)
							lwfree(cosnap_ids);
						cosnap_ids = lwalloc(sizeof(LWT_ELEMID) * nc);
						n_cosnap = (size_t)nc;
						for (uint64_t ci = 0; ci < nc; ci++)
							cosnap_ids[ci] = node_edges[ci].edge_id;
						_lwt_release_edges(node_edges, nc);
					}
				}
				continue;
			}
		}

		LWDEBUGF(1, "Splitting closest edge %" LWTFMT_ELEMID, edge_id);

		pt = getPoint2d_cp(lwgeom_as_lwpoint(prj)->point, 0);
		contains = ptarray_contains_point_partial(e->geom->points, pt, 0, NULL) == LW_BOUNDARY;
		if (!contains)
		{
			{
				LWGEOM *snapedge;
				LWLINE *snapline;

				LWDEBUGF(1, "Edge %" LWTFMT_ELEMID " does not contain projected point to it", edge_id);

#if 0
      /* In order to reduce the robustness issues, we'll pick
       * an edge that contains the projected point, if possible */
      if ( i+1 < num )
      {
        LWDEBUG(1, "But there's another to check");
        //lwgeom_free(prj);
        continue;
      }
#endif

				snapedge = lwgeom_snap(g, prj, tol);
				snapline = lwgeom_as_lwline(snapedge);

				LWDEBUGF(1, "Edge snapped with tolerance %g", tol);

				/* TODO: check if snapping did anything ? */
#if POSTGIS_DEBUG_LEVEL > 0
				{
					size_t sz;
					char *wkt1 = lwgeom_to_wkt(g, WKT_EXTENDED, 15, &sz);
					char *wkt2 = lwgeom_to_wkt(snapedge, WKT_EXTENDED, 15, &sz);
					LWDEBUGF(1, "Edge %s snapped became %s", wkt1, wkt2);
					lwfree(wkt1);
					lwfree(wkt2);
				}
#endif

				/* Keep the original topology node coordinates and retain the
				 * snapped vertex for the split. See #1631 and #5797. */
				const POINTARRAY *original = e->geom->points;
				POINTARRAY *snapped = snapline->points;
				for (uint32_t end = 0; end < 2; ++end)
				{
					uint32_t original_index = end ? original->npoints - 1 : 0;
					uint32_t snapped_index = end ? snapped->npoints - 1 : 0;
					const POINT2D *before = getPoint2d_cp(original, original_index);
					const POINT2D *after = getPoint2d_cp(snapped, snapped_index);
#if POSTGIS_DEBUG_LEVEL > 0
					const char *position = end ? "last" : "first";
					LWDEBUGF(1,
						 "Edge %s point is %g %g, snapline %s point is %g %g",
						 position,
						 before->x,
						 before->y,
						 position,
						 after->x,
						 after->y);
#endif
					if (p2d_same(before, after))
					{
						LWDEBUGF(1, "Snapping did not move %s point", position);
						continue;
					}

					LWDEBUGF(1, "Snapping moved %s point, re-adding it", position);
					POINT4D endpoint;
					getPoint4d_p(original, original_index, &endpoint);
					if (LW_SUCCESS != ptarray_insert_point(snapped, &endpoint, snapped_index + end))
					{
						lwgeom_free(prj);
						lwgeom_free(snapedge);
						lwerror("Could not preserve snapped edge endpoint");
						return -1;
					}
#if POSTGIS_DEBUG_LEVEL > 0
					{
						size_t sz;
						char *wkt = lwgeom_to_wkt(snapedge, WKT_EXTENDED, 15, &sz);
						LWDEBUGF(1, "Tweaked snapline became %s", wkt);
						lwfree(wkt);
					}
#endif
				}

				int chres;
				if (num > 1)
					chres = _lwt_ChangeEdgeGeom_internal(
					    topo, edge_id, snapline, edges + 1, num - 1, node.geom, tol);
				else
					chres = lwt_ChangeEdgeGeom(topo, edge_id, snapline);
				if (-1 == chres)
				{
					/* TODO: should have invoked lwerror already, leaking memory */
					lwgeom_free(prj);
					lwgeom_free(snapedge);
					lwerror("lwt_ChangeEdgeGeom failed");
					return -1;
				}
				lwgeom_free(snapedge);
			}
		}
#if POSTGIS_DEBUG_LEVEL > 0
		else
		{
			{
				size_t sz;
				char *wkt1 = lwgeom_to_wkt(g, WKT_EXTENDED, 15, &sz);
				char *wkt2 = lwgeom_to_wkt(prj, WKT_EXTENDED, 15, &sz);
				LWDEBUGF(1, "Edge %s contains projected point %s", wkt1, wkt2);
				lwfree(wkt1);
				lwfree(wkt2);
			}
		}
#endif

		/* TODO: pass 1 as last argument (skipChecks) ? */
		double split_z;
		bool has_z = FLAGS_GET_Z(node.geom->flags);
		node.node_id = _lwt_ModEdgeSplit(topo, edge_id, node.geom, 0, use_point_z, has_z ? &split_z : NULL);
		if (-1 == node.node_id)
		{
			/* TODO: should have invoked lwerror already, leaking memory */
			lwgeom_free(prj);
			if (cosnap_ids)
				lwfree(cosnap_ids);
			lwerror("lwt_ModEdgeSplit failed");
			return -1;
		}
		if (has_z)
		{
			POINT4D splitpt;
			getPoint4d_p(node.geom->point, 0, &splitpt);
			splitpt.z = split_z;
			ptarray_set_point4d(node.geom->point, 0, &splitpt);
		}
		created++;
		if (num > 1)
		{
			uint64_t nc = 1;
			LWT_ISO_EDGE *node_edges =
			    lwt_be_getEdgeByNode(topo, &node.node_id, &nc, LWT_COL_EDGE_EDGE_ID);
			if (nc != UINT64_MAX && nc > 0 && node_edges)
			{
				cosnap_ids = lwalloc(sizeof(LWT_ELEMID) * nc);
				n_cosnap = (size_t)nc;
				for (uint64_t ci = 0; ci < nc; ci++)
					cosnap_ids[ci] = node_edges[ci].edge_id;
				_lwt_release_edges(node_edges, nc);
			}
		}

		/*
		 * TODO: decimate the two new edges with the given tolerance ?
		 *
		 * the edge identifiers to decimate would be: edge_id and "id"
		 * The problem here is that decimation of existing edges
		 * may introduce intersections or topological inconsistencies,
		 * for example:
		 *
		 *  - A node may end up falling on the other side of the edge
		 *  - The decimated edge might intersect another existing edge
		 *
		 */
	}

	lwgeom_free(prj);

	if (cosnap_ids)
		lwfree(cosnap_ids);
	if (edges2)
		lwfree(edges2);
	if (numSplitEdges)
		*numSplitEdges = created;
	return node.node_id;
}

/*
 * @param nodeTol node snapping tolerance, or -1 for automatic computation
 * @param edgeTol edge splitting tolerance, or -1 for automatic computation
 * @param findFace if non-zero the code will determine which face
 *        contains the given point (unless it is known to be NOT
 *        isolated)
 * @param use_point_z preserve explicit TopoGeo_AddPoint elevations on split edges
 * @param preOverlay only repair an off-edge point before the line overlay
 * @param moved if not-null will be set to 0 if the point was added
 *              w/out any snapping or 1 otherwise.
 * @param numSplitEdges if not-null will be set to the number of edges
 *                      split by this point.
 */
static LWT_ELEMID
_lwt_AddPoint(LWT_TOPOLOGY *topo,
	      LWPOINT *point,
	      double nodeTol,
	      double edgeTol,
	      int findFace,
	      bool preOverlay,
	      bool use_point_z,
	      int *moved,
	      int *numSplitEdges)
{
	uint64_t num, i;
	double mindist = FLT_MAX;
	LWT_ISO_NODE *nodes, *nodes2;
	LWT_ISO_EDGE *edges;
	LWGEOM *pt = lwpoint_as_lwgeom(point);
	scored_node *sorted;
	int flds;
	LWT_ELEMID id = 0;

	/* Get tolerance, if -1 was given */
	if (nodeTol == -1)
		nodeTol = _LWT_MINTOLERANCE(topo, pt);
	if (edgeTol == -1)
		edgeTol = _LWT_MINTOLERANCE(topo, pt);

	LWDEBUGG(1, pt, "Adding point");

	/*
	-- 1. Check if any existing node is closer than the given precision
	--    and if so pick the closest
	TODO: use WithinBox2D
	*/
	flds = LWT_COL_NODE_NODE_ID | LWT_COL_NODE_GEOM;
	nodes = lwt_be_getNodeWithinDistance2D(topo, point, nodeTol, &num, flds, 0);
	if (num == UINT64_MAX)
	{
		PGTOPO_BE_ERROR();
		return -1;
	}

	if (numSplitEdges)
		*numSplitEdges = 0;

	if (num)
	{
		LWDEBUGF(1, "New point is within %.15g units of %" PRIu64 " nodes", nodeTol, num);
		/* Order by distance if there are more than a single return */
		if (num > 1)
		{
			{
				sorted = lwalloc(sizeof(scored_node) * num);
				for (i = 0; i < num; ++i)
				{
					sorted[i].node = nodes + i;
					sorted[i].score = lwgeom_mindistance2d(lwpoint_as_lwgeom(nodes[i].geom), pt);
					LWDEBUGF(1,
						 "Node %" LWTFMT_ELEMID " distance: %.15g",
						 sorted[i].node->node_id,
						 sorted[i].score);
				}
				qsort(sorted, num, sizeof(scored_node), compare_scored_node);
				nodes2 = lwalloc(sizeof(LWT_ISO_NODE) * num);
				for (i = 0; i < num; ++i)
				{
					nodes2[i] = *sorted[i].node;
				}
				lwfree(sorted);
				lwfree(nodes);
				nodes = nodes2;
			}
		}

		for (i = 0; i < num; ++i)
		{
			LWT_ISO_NODE *n = &(nodes[i]);
			LWGEOM *g = lwpoint_as_lwgeom(n->geom);
			double dist = lwgeom_mindistance2d(g, pt);
			/* TODO: move this check in the previous sort scan ... */
			/* must be closer than tolerated, unless distance is zero */
			if (dist && dist >= nodeTol)
				continue;
			if (!id || dist < mindist)
			{
				id = n->node_id;
				mindist = dist;
			}
		}
		_lwt_release_nodes(nodes, num);
		if (id)
		{
			/* found an existing node */
			if (moved)
				*moved = mindist == 0 ? 0 : 1;
			return id;
		}
	}

	lwgeom_geos_init(lwnotice);

	/*
	-- 2. Check if any existing edge falls within tolerance
	--    and if so split it by a point projected on it
	TODO: use WithinBox2D
	*/
	flds = LWT_COL_EDGE_ALL; /* EDGE_ID|LWT_COL_EDGE_GEOM;*/
	edges = lwt_be_getEdgeWithinDistance2D(topo, point, edgeTol, &num, flds, 0);
	if (num == UINT64_MAX)
	{
		PGTOPO_BE_ERROR();
		return -1;
	}
	LWDEBUGF(1, "New point is within %.15g units of %" PRIu64 " edges", edgeTol, num);
	if (num)
	{
		id = _lwt_SplitAllEdgesToNewNode(
		    topo, edges, num, point, edgeTol, preOverlay, use_point_z, moved, numSplitEdges);
		_lwt_release_edges(edges, num);
	}

	if (id == 0 && !preOverlay)
	{
		/* The point is isolated, add it as such */
		/* TODO: pass 1 as last argument (skipChecks) ? */
		id = _lwt_AddIsoNode(topo, -1, point, 0, findFace);
		if (moved)
			*moved = 0;
		if (-1 == id)
		{
			/* should have invoked lwerror already, leaking memory */
			_lwt_release_edges(edges, num);
			lwerror("lwt_AddIsoNode failed");
			return -1;
		}
	}

	return id;
}

LWT_ELEMID
lwt_AddPoint(LWT_TOPOLOGY *topo, LWPOINT *point, double tol)
{ return _lwt_AddPoint(topo, point, tol, tol, 1, false, true, NULL, NULL); }

/*
 * Return the coordinate magnitude of the input segment that a noded
 * endpoint came from (the one closest to it), so that GEOS drift of a
 * crossing is bounded by the segments that produced it.
 *
 * Using the magnitude of the whole input line instead lets a far-away
 * vertex (e.g. at 1e12) widen the repair radius of a crossing near the
 * origin enough to snap it to unrelated nodes or pull distinct edges
 * together.
 */
static double
_lwt_InputSegmentScale(const POINTARRAY *pa, const POINT2D *p, uint32_t *segment)
{
	double best = DBL_MAX;
	double scale = 0.0;

	*segment = 1;

	for (uint32_t i = 1; i < pa->npoints; ++i)
	{
		const POINT2D *a = getPoint2d_cp(pa, i - 1);
		const POINT2D *b = getPoint2d_cp(pa, i);
		double dx = b->x - a->x;
		double dy = b->y - a->y;
		double len2 = dx * dx + dy * dy;
		double r = len2 > 0 ? ((p->x - a->x) * dx + (p->y - a->y) * dy) / len2 : 0.0;
		double qx, qy, d2;

		if (r < 0)
			r = 0;
		else if (r > 1)
			r = 1;
		qx = a->x + r * dx - p->x;
		qy = a->y + r * dy - p->y;
		d2 = qx * qx + qy * qy;
		if (d2 < best)
		{
			best = d2;
			*segment = i;
			scale = FP_MAX(FP_MAX(FP_ABS(a->x), FP_ABS(a->y)), FP_MAX(FP_ABS(b->x), FP_ABS(b->y)));
		}
	}
	return scale;
}

/*
 * Nodes already assigned to noded endpoints by the current _lwt_AddLine
 * call.  Components of one noded line share their crossing points exactly,
 * so a crossing met again from the next component reuses the node chosen
 * the first time, even when that node was projected onto an existing edge
 * and no longer lies exactly at the noded coordinates.
 */
/*
 * Canonicalize -0.0 to +0.0 at the bit level so IEEE equality (p2d_same)
 * and the hash function agree even when compiled with -fno-signed-zeros.
 */
static inline uint64_t
_lwt_canonical_double_bits(double v)
{
	uint64_t bits;

	memcpy(&bits, &v, sizeof(bits));
	if (bits == UINT64_C(0x8000000000000000))
		bits = 0;
	return bits;
}

static inline POINT2D
_lwt_canonical_point2d(const POINT2D *pt)
{
	POINT2D out;
	uint64_t bx = _lwt_canonical_double_bits(pt->x);
	uint64_t by = _lwt_canonical_double_bits(pt->y);

	memcpy(&out.x, &bx, sizeof(out.x));
	memcpy(&out.y, &by, sizeof(out.y));
	return out;
}

static inline uint64_t
_lwt_hash_point2d(const POINT2D *pt)
{
	uint64_t bx = _lwt_canonical_double_bits(pt->x);
	uint64_t by = _lwt_canonical_double_bits(pt->y);
	return _lwt_hash_u64(bx) ^ (_lwt_hash_u64(by) * UINT64_C(0x9e3779b97f4a7c15));
}

static inline bool
_lwt_point2d_is_nan(const POINT2D *pt)
{ return isnan(pt->x) || isnan(pt->y); }

LWT_ELEMID
_lwt_NodedEndpointsFind(const _lwt_NodedEndpoints *seen, const POINT2D *pt)
{
	uint32_t mask;
	uint32_t idx;

	if (!seen || !seen->slots || !seen->count || !pt || _lwt_point2d_is_nan(pt))
		return 0;

	mask = seen->capacity - 1;
	idx = (uint32_t)_lwt_hash_point2d(pt) & mask;
	while (seen->slots[idx].node)
	{
		if (p2d_same(&seen->slots[idx].pt, pt))
			return seen->slots[idx].node;
		idx = (idx + 1) & mask;
	}
	return 0;
}

/* Node ID sets use open addressing. Zero marks an empty slot, and
 * capacity is a power of two with at least one free slot. */
static inline uint32_t
_lwt_NodeIdSlot(const LWT_ELEMID *slots, uint32_t capacity, LWT_ELEMID node)
{
	uint32_t mask = capacity - 1;
	uint32_t pos = (uint32_t)_lwt_hash_u64((uint64_t)node) & mask;
	while (slots[pos] && slots[pos] != node)
		pos = (pos + 1) & mask;
	return pos;
}

bool
_lwt_NodedEndpointsHasNode(const _lwt_NodedEndpoints *seen, LWT_ELEMID node)
{
	if (!seen || !seen->node_slots || !seen->count || node <= 0)
		return false;
	return seen->node_slots[_lwt_NodeIdSlot(seen->node_slots, seen->capacity, node)] == node;
}

static void
_lwt_NodedEndpointsInsertRaw(LWT_NODED_ENDPOINT *slots,
			     LWT_ELEMID *node_slots,
			     uint32_t capacity,
			     const POINT2D *pt,
			     LWT_ELEMID node)
{
	uint32_t mask = capacity - 1;
	uint32_t idx = (uint32_t)_lwt_hash_point2d(pt) & mask;

	while (slots[idx].node)
		idx = (idx + 1) & mask;
	slots[idx].pt = _lwt_canonical_point2d(pt);
	slots[idx].node = node;

	node_slots[_lwt_NodeIdSlot(node_slots, capacity, node)] = node;
}

static bool
_lwt_NodedEndpointsResize(_lwt_NodedEndpoints *seen, uint32_t new_cap)
{
	LWT_NODED_ENDPOINT *new_slots = lwalloc(sizeof(LWT_NODED_ENDPOINT) * new_cap);
	LWT_ELEMID *new_node_slots = lwalloc(sizeof(LWT_ELEMID) * new_cap);

	memset(new_slots, 0, sizeof(LWT_NODED_ENDPOINT) * new_cap);
	memset(new_node_slots, 0, sizeof(LWT_ELEMID) * new_cap);

	for (uint32_t i = 0; i < seen->capacity; ++i)
	{
		if (seen->slots && seen->slots[i].node)
			_lwt_NodedEndpointsInsertRaw(
			    new_slots, new_node_slots, new_cap, &seen->slots[i].pt, seen->slots[i].node);
	}

	if (seen->slots)
		lwfree(seen->slots);
	if (seen->node_slots)
		lwfree(seen->node_slots);
	seen->slots = new_slots;
	seen->node_slots = new_node_slots;
	seen->capacity = new_cap;
	return true;
}

void
_lwt_NodedEndpointsAdd(_lwt_NodedEndpoints *seen, const POINT2D *pt, LWT_ELEMID node)
{
	uint64_t h;
	uint32_t mask;
	uint32_t idx;

	if (!seen || !pt || node <= 0 || _lwt_point2d_is_nan(pt))
		return;

	h = _lwt_hash_point2d(pt);
	if (seen->slots)
	{
		mask = seen->capacity - 1;
		idx = (uint32_t)h & mask;
		while (seen->slots[idx].node)
		{
			if (p2d_same(&seen->slots[idx].pt, pt))
				return;
			idx = (idx + 1) & mask;
		}
		if ((uint64_t)(seen->count + 1) * 10 <= (uint64_t)seen->capacity * 7)
		{
			seen->slots[idx].pt = _lwt_canonical_point2d(pt);
			seen->slots[idx].node = node;
			seen->count++;
			seen->node_slots[_lwt_NodeIdSlot(seen->node_slots, seen->capacity, node)] = node;
			return;
		}
	}

	if (seen->capacity > (UINT32_C(1) << 30))
	{
		lwerror("Noded endpoints cache capacity overflow");
		return;
	}

	uint32_t new_cap = seen->capacity ? seen->capacity * 2 : 16;
	if (!_lwt_NodedEndpointsResize(seen, new_cap))
		return;

	_lwt_NodedEndpointsInsertRaw(seen->slots, seen->node_slots, seen->capacity, pt, node);
	seen->count++;
}

void
_lwt_NodedEndpointsFree(_lwt_NodedEndpoints *seen)
{
	if (!seen)
		return;
	if (seen->slots)
		lwfree(seen->slots);
	if (seen->node_slots)
		lwfree(seen->node_slots);
	seen->slots = NULL;
	seen->node_slots = NULL;
	seen->count = 0;
	seen->capacity = 0;
}

/*
 * Add a noded endpoint that GEOS may have computed with drift relative to
 * the input segment it lies on, by splitting only the existing edges that
 * cross that input segment and lie within maxTol of the endpoint.  Returns
 * the node id, -1 on error, or 0 when this repair does not apply (the
 * caller then adds the point with its local tolerance).
 *
 * The widened radius only exists to put a drifted crossing back onto the
 * edge that produced it, so it is handed to those edges and nothing else.
 * Rejected alternatives:
 *  - snapping to the nearest node or edge within the radius attaches the
 *    line to foreign nodes and edge endpoints;
 *  - passing the radius to _lwt_AddPoint, even capped at the distance to the
 *    crossing edge, still offers it to every node and edge in range;
 *  - min(repairTol, requestedTol), or the local radius first with a wide
 *    fallback, either brings #5722 back or does not stop the above.
 * An endpoint within the radius of another input segment may be an exact
 * self-intersection rather than a drifted crossing: widening it would merge
 * it with a nearby crossing of the same input segment.  A crossing seen again
 * from the next component is resolved by _lwt_NodedEndpoints.
 */
static LWT_ELEMID
_lwt_AddCrossingPoint(LWT_TOPOLOGY *topo,
		      const POINTARRAY *inputPoints,
		      const _lwt_NodedEndpoints *seen,
		      uint32_t segment,
		      LWPOINT *point,
		      double localTol,
		      double maxTol,
		      int *moved,
		      int *numSplitEdges)
{
	const POINT2D *pt = getPoint2d_cp(point->point, 0);
	uint64_t num = 0, found = 0;
	LWT_ISO_EDGE *edges;
	POINTARRAY *segpa;
	LWLINE *segline;
	LWT_ELEMID id = 0;
	double best = -1;
	double *dist;

	if (numSplitEdges)
		*numSplitEdges = 0;

	for (uint32_t i = 1; i < inputPoints->npoints; ++i)
	{
		const POINT2D *a = getPoint2d_cp(inputPoints, i - 1);
		const POINT2D *b = getPoint2d_cp(inputPoints, i);
		if (p2d_same(pt, a) || p2d_same(pt, b))
			return 0; /* input vertex, not a computed crossing */
		if (i != segment && distance2d_sqr_pt_seg(pt, a, b) <= maxTol * maxTol)
			return 0; /* self-intersection */
	}

	/*
	 * A node at the local scale is the exact answer.  Only count them:
	 * fetched nodes without LWT_COL_NODE_GEOM carry no geometry to free.
	 */
	lwt_be_getNodeWithinDistance2D(topo, point, localTol, &num, 0, -1);
	if (num == UINT64_MAX)
	{
		PGTOPO_BE_ERROR();
		return -1;
	}
	if (num)
		return 0;

	edges = lwt_be_getEdgeWithinDistance2D(topo, point, maxTol, &num, LWT_COL_EDGE_ALL, 0);
	if (num == UINT64_MAX)
	{
		PGTOPO_BE_ERROR();
		return -1;
	}
	if (!num)
		return 0;

	segpa = ptarray_construct_empty(0, 0, 2);
	ptarray_append_point(segpa, getPoint4d_cp(inputPoints, segment - 1), LW_TRUE);
	ptarray_append_point(segpa, getPoint4d_cp(inputPoints, segment), LW_TRUE);
	segline = lwline_construct(0, NULL, segpa);

	/*
	 * Keep only the edges that cross this input segment and, of those, the
	 * closest ones: a farther crossing edge belongs to another crossing.
	 */
	dist = lwalloc(sizeof(double) * num);
	for (uint64_t i = 0; i < num; ++i)
	{
		dist[i] = lwgeom_mindistance2d(lwline_as_lwgeom(edges[i].geom), lwpoint_as_lwgeom(point));
		if (lwgeom_mindistance2d(lwline_as_lwgeom(edges[i].geom), lwline_as_lwgeom(segline)) > 0)
			continue;
		if (best < 0 || dist[i] < best)
			best = dist[i];
	}
	lwline_free(segline);
	for (uint64_t i = 0; best >= 0 && i < num; ++i)
	{
		if (dist[i] > best + localTol)
			continue;
		if (found != i)
		{
			LWT_ISO_EDGE tmp = edges[found];
			edges[found] = edges[i];
			edges[i] = tmp;
		}
		found++;
	}
	lwfree(dist);

	/*
	 * GEOS computes one crossing per existing edge.  When this call
	 * already split some of these edges at one node for a nearby crossing,
	 * this is the same crossing: join the remaining edges to that node.
	 * Splitting them again next to it would snap the edges back and forth
	 * across each other.
	 */
	LWT_ELEMID shared = 0;
	for (uint64_t i = 0; seen && i < found && !shared; ++i)
	{
		const POINTARRAY *epa = edges[i].geom->points;
		if (edges[i].start_node > 0 && _lwt_NodedEndpointsHasNode(seen, edges[i].start_node) &&
		    distance2d_sqr_pt_pt(getPoint2d_cp(epa, 0), pt) <= maxTol * maxTol)
		{
			shared = edges[i].start_node;
		}
		else if (edges[i].end_node > 0 && _lwt_NodedEndpointsHasNode(seen, edges[i].end_node) &&
			 distance2d_sqr_pt_pt(getPoint2d_cp(epa, epa->npoints - 1), pt) <= maxTol * maxTol)
		{
			shared = edges[i].end_node;
		}
	}
	if (shared)
	{
		uint64_t nn = 1;
		int nsplit = 0;
		LWT_ISO_NODE *sharedNode = lwt_be_getNodeById(topo, &shared, &nn, LWT_COL_NODE_ALL);
		if (nn != 1)
		{
			_lwt_release_edges(edges, num);
			if (nn == UINT64_MAX)
				PGTOPO_BE_ERROR();
			else
				lwerror("Node %" LWTFMT_ELEMID " disappeared during operations", shared);
			return -1;
		}
		/* Join the closest edges first, so none is moved past another */
		scored_edge *join = lwalloc(sizeof(scored_edge) * found);
		uint64_t njoin = 0;
		for (uint64_t i = 0; i < found; ++i)
		{
			if (edges[i].start_node == shared || edges[i].end_node == shared)
				continue;
			join[njoin].edge = &edges[i];
			join[njoin++].score =
			    lwgeom_mindistance2d(lwline_as_lwgeom(edges[i].geom), lwpoint_as_lwgeom(sharedNode->geom));
		}
		qsort(join, njoin, sizeof(scored_edge), compare_scored_edge);
		for (uint64_t i = 0; i < njoin; ++i)
		{
			int ret =
			    _lwt_SnapEdgeToExistingNode(topo, sharedNode, join[i].edge, 2 * join[i].score + localTol);
			if (ret < 0)
			{
				lwfree(join);
				_lwt_release_nodes(sharedNode, 1);
				_lwt_release_edges(edges, num);
				return -1;
			}
			nsplit += ret;
		}
		lwfree(join);
		_lwt_release_nodes(sharedNode, 1);
		_lwt_release_edges(edges, num);
		*moved = 1;
		if (numSplitEdges)
			*numSplitEdges = nsplit;
		return shared;
	}

	if (found)
	{
		id = _lwt_SplitAllEdgesToNewNode(
		    topo, edges, found, point, best + localTol, false, false, moved, numSplitEdges);
	}
	_lwt_release_edges(edges, num);
	return id;
}

static double
_lwt_AddLineEndpointRepairTol(const POINT2D *point,
			      const POINT2D *adjacent,
			      double segmentRepairTol,
			      bool exactNodeSnap)
{
	double scale = FP_MAX(FP_ABS(point->x), FP_ABS(point->y));
	double adjacentScale = FP_MAX(FP_ABS(adjacent->x), FP_ABS(adjacent->y));
	double tol = FP_MAX(_lwt_minToleranceDouble(FP_MAX(scale, adjacentScale)), segmentRepairTol);

	/* Explicit-zero caller endpoints can only repair machine-scale edge drift. */
	return exactNodeSnap ? FP_MIN(tol, FP_TOLERANCE) : tol;
}

/*
 * Add a pre-noded pre-split line edge. Used by lwt_AddLine
 * Return edge id, 0 if none added (empty edge), -1 on error
 *
 * @param handleFaceSplit if non-zero the code will check
 *        if the newly added edge would split a face and if so
 *        would create new faces accordingly. Otherwise it will
 *        set left_face and right_face to null (-1)
 *
 * @param forward output parameter, will be set to 1
 *        if the returned edge has the same direction
 *        as the requested line and 0 if it goes the
 *        opposite direction. For new edges this will
 *        always be 1.
 *
 * @param numNewEdges output parameter, if not-null will be set to
 *                    the number of new edges resulting from this
 *                    incoming new edge, taking into account edges
 *                    created due to splitting of existing edges.
 * @param inputPoints original line vertices, used to distinguish input
 *                    endpoints from nodes introduced by overlay.
 * @param inputTol requested tolerance, before resolving automatic tolerance.
 *
 * Endpoint repair radius: original input endpoints keep the radius scaled
 * by their own coordinates (as before #5722), so a far vertex elsewhere in
 * the line never moves where the caller put them.  Noding-created endpoints
 * get a radius scaled by the input segment they lie on, because GEOS
 * intersection drift follows the segment coordinates, not the (possibly
 * near-zero) intersection coordinates.  That wider radius is only given to
 * the existing edges crossing that input segment (_lwt_AddCrossingPoint),
 * never to the general node and edge search, and only when
 * the endpoint does not exactly touch an existing node or edge: an exact
 * contact is already correct and must not be traded for a nearby node or
 * for pulling other edges together.
 *
 * Rejected: min(repairTol, requestedTol) for every endpoint.  With a
 * requested tolerance of 0 it reduces noded crossings to machine-scale
 * repair and brings back #5722 (crossings not shared with the existing
 * edge).  Rejected: scaling by the magnitude of the whole input line; a
 * single distant vertex then snaps crossings near the origin to unrelated
 * nodes, merges distinct crossings and moves original endpoints.
 *
 */
/*
 * Result contract for _lwt_AddLineEdge_split:
 * - edge_id: > 0 when resolved to a single existing or newly inserted edge
 *   (in which case split_pieces is NULL and forward is 1 for same direction /
 *   newly inserted, 0 for reversed); 0 when the component collapsed or was
 *   split into split_pieces; -1 on backend/topology error (lwerror already
 *   raised; caller frees nothing).
 * - num_new_edges: total edges already created in the backend during this
 *   call (endpoint-snap splits plus any newly inserted edge). Callers MUST
 *   always add num_new_edges to their running total, even when edge_id == 0.
 * - split_pieces: non-NULL only when allow_resplit is true and endpoint
 *   snapping induced a new crossing that split the edge; caller owns the
 *   LWCOLLECTION of LINESTRING pieces and must process and free it.
 */
typedef struct {
	LWT_ELEMID edge_id;
	int forward;
	int num_new_edges;
	LWCOLLECTION *split_pieces;
} LWT_AddLineEdgeResult;

static LWT_AddLineEdgeResult
_lwt_AddLineEdge_split(LWT_TOPOLOGY *topo,
		       LWLINE *edge,
		       double tol,
		       const POINTARRAY *inputPoints,
		       double inputTol,
		       _lwt_NodedEndpoints *seen,
		       int handleFaceSplit,
		       bool allow_resplit)
{
	LWT_AddLineEdgeResult res = {.edge_id = 0, .forward = -1, .num_new_edges = 0, .split_pieces = NULL};
	LWCOLLECTION *col;
	LWPOINT *start_point, *end_point;
	LWGEOM *tmp = 0, *tmp2;
	LWT_ISO_NODE *node;
	LWT_ELEMID nid[2]; /* start_node, end_node */
	LWT_ELEMID id;     /* edge id */
	POINT4D p4d;
	uint64_t nn, i;
	int moved = 0;

	LWDEBUGG(1, lwline_as_lwgeom(edge), "_lwtAddLineEdge");
	LWDEBUGF(1, "_lwtAddLineEdge with tolerance %g", tol);

	if (lwline_is_empty(edge))
	{
		lwnotice("Empty component of noded line");
		return res;
	}

	const POINTARRAY *points = edge->points;
	uint32_t last = points->npoints - 1;
	const uint32_t endpoints[] = {0, last};
	const POINT2D *inputStart = getPoint2d_cp(inputPoints, 0);
	const POINT2D *inputEnd = getPoint2d_cp(inputPoints, inputPoints->npoints - 1);
	double edgeTol[2];
	double localTol[2];
	double segmentTol[2];
	uint32_t segment[2];
	bool exactNodeSnap[2];

	for (uint32_t end = 0; end < 2; ++end)
	{
		uint32_t index = endpoints[end];
		const POINT2D *point = getPoint2d_cp(points, index);
		bool inputEndpoint = p2d_same(point, inputStart) || p2d_same(point, inputEnd);
		const POINT2D *adjacent = point;

		segmentTol[end] = 0.0;
		segment[end] = 1;
		exactNodeSnap[end] = inputTol == 0.0 && inputEndpoint;
		localTol[end] = _lwt_AddLineEndpointRepairTol(point, point, 0.0, exactNodeSnap[end]);

		/*
		 * GEOS intersections can drift at the scale of the input segment
		 * they lie on, even when their coordinates and adjacent vertices
		 * are near zero.  Original endpoints are not intersections.
		 */
		if (!inputEndpoint && !_lwt_NodedEndpointsFind(seen, point))
		{
			if (last)
				adjacent = getPoint2d_cp(points, end ? last - 1 : 1);
			segmentTol[end] =
			    _lwt_minToleranceDouble(_lwt_InputSegmentScale(inputPoints, point, &segment[end]));
		}
		edgeTol[end] = _lwt_AddLineEndpointRepairTol(point, adjacent, segmentTol[end], exactNodeSnap[end]);
	}

	/* Both ends of a closed component represent the same node. */
	if (p2d_same(getPoint2d_cp(points, 0), getPoint2d_cp(points, last)))
	{
		edgeTol[0] = edgeTol[1] = FP_MAX(edgeTol[0], edgeTol[1]);
		localTol[0] = localTol[1] = FP_MAX(localTol[0], localTol[1]);
		segment[0] = segment[1] = segmentTol[0] >= segmentTol[1] ? segment[0] : segment[1];
	}

	for (uint32_t end = 0; end < 2; ++end)
	{
		LWPOINT *point = lwline_get_lwpoint(edge, endpoints[end]);
		const POINT2D *pt = getPoint2d_cp(points, endpoints[end]);
		double nodeTol;
		int mm, pointSplitEdges;

		nid[end] = _lwt_NodedEndpointsFind(seen, pt);
		if (nid[end])
		{
			/* Re-snap: the node may have been projected onto an edge. */
			lwpoint_free(point);
			moved++;
			continue;
		}

		/* An exact contact wins over the drift repair radius. */
		if (edgeTol[end] > localTol[end] &&
		    (lwt_be_ExistsCoincidentNode(topo, point) || lwt_be_ExistsEdgeIntersectingPoint(topo, point)))
			edgeTol[end] = localTol[end];

		mm = 0;
		pointSplitEdges = 0;
		nid[end] = 0;
		if (edgeTol[end] > localTol[end])
			nid[end] = _lwt_AddCrossingPoint(topo,
							 inputPoints,
							 seen,
							 segment[end],
							 point,
							 localTol[end],
							 edgeTol[end],
							 &mm,
							 &pointSplitEdges);
		if (!nid[end])
		{
			nodeTol = exactNodeSnap[end] ? 0.0 : localTol[end];
			nid[end] = _lwt_AddPoint(
			    topo, point, nodeTol, localTol[end], handleFaceSplit, false, false, &mm, &pointSplitEdges);
		}
		lwpoint_free(point);
		if (nid[end] == -1)
		{
			res.edge_id = -1;
			return res; /* lwerror should have been called */
		}
		_lwt_NodedEndpointsAdd(seen, pt, nid[end]);
		res.num_new_edges += pointSplitEdges;
		moved += mm;
		LWDEBUGF(1,
			 "node for endpoint %u: %" LWTFMT_ELEMID " (moved ? %d; split %d edges)",
			 end,
			 nid[end],
			 mm,
			 pointSplitEdges);
	}

	/* A shared XY node supplies the edge endpoint Z even without XY drift. */
	if (moved || FLAGS_GET_Z(edge->flags))
	{
		LWDEBUG(1, "Matching line endpoints to their nodes");

		nn = nid[0] == nid[1] ? 1 : 2;
		node = lwt_be_getNodeById(topo, nid, &nn, LWT_COL_NODE_NODE_ID | LWT_COL_NODE_GEOM);
		if (nn == UINT64_MAX)
		{
			PGTOPO_BE_ERROR();
			res.edge_id = -1;
			return res;
		}
		start_point = NULL;
		end_point = NULL;
		for (i = 0; i < nn; ++i)
		{
			if (node[i].node_id == nid[0])
				start_point = node[i].geom;
			if (node[i].node_id == nid[1])
				end_point = node[i].geom;
		}
		if (!start_point || !end_point)
		{
			if (nn)
				_lwt_release_nodes(node, nn);
			lwerror(
			    "Could not find just-added nodes % " LWTFMT_ELEMID " and %" LWTFMT_ELEMID, nid[0], nid[1]);
			res.edge_id = -1;
			return res;
		}

		/* snap */

		getPoint4d_p(start_point->point, 0, &p4d);
		lwline_setPoint4d(edge, 0, &p4d);

		getPoint4d_p(end_point->point, 0, &p4d);
		lwline_setPoint4d(edge, edge->points->npoints - 1, &p4d);

		if (nn)
			_lwt_release_nodes(node, nn);
	}

	if (moved)
	{
		LWDEBUGG(1, lwline_as_lwgeom(edge), "Snapped after drifted endpoints snap");

		/* node after snap (to handle collapses) */
		tmp = lwgeom_node(lwline_as_lwgeom(edge));

		LWDEBUGG(1, tmp, "Noded after snap to drifted endpoints");

		col = lwgeom_as_lwcollection(tmp);
		if (col)
		{
			{

				LWCOLLECTION *colex = lwcollection_extract(col, LINETYPE);

				/* Check if the so-snapped edge collapsed (see #1650) */
				if (colex->ngeoms == 0)
				{
					lwcollection_free(colex);
					lwgeom_free(tmp);
					LWDEBUG(1, "Made-valid snapped edge collapsed");
					return res;
				}

				tmp2 = lwgeom_clone_deep(colex->geoms[0]);
				lwgeom_free(tmp);
				tmp = tmp2;
				edge = lwgeom_as_lwline(tmp);
				lwcollection_free(colex);
				if (!edge)
				{
					/* should never happen */
					lwerror("lwcollection_extract(LINETYPE) returned a non-line?");
					res.edge_id = -1;
					return res;
				}
			}
		}
		else
		{
			edge = lwgeom_as_lwline(tmp);
			if (!edge)
			{
				LWDEBUGF(
				    1, "Made-valid snapped edge collapsed to %s", lwtype_name(lwgeom_get_type(tmp)));
				lwgeom_free(tmp);
				return res;
			}
		}

		/*
		 * Both ends on one node and no other vertex: a component joining
		 * two crossings that were resolved to the same node collapsed.
		 */
		if (nid[0] == nid[1])
		{
			POINT2D op;
			if (!_lwt_FirstDistinctVertex2D(edge->points, getPoint2d_cp(edge->points, 0), 0, 1, &op))
			{
				LWDEBUG(1, "Snapped edge collapsed to its node");
				lwgeom_free(tmp);
				return res;
			}
		}

		/*
		 * Endpoint snapping may pull a line end across an edge that passed
		 * within tolerance; split against any newly crossed edges before adding.
		 */
		if (allow_resplit)
		{
			uint64_t ne = 0;
			LWT_ISO_EDGE *nearby_edges;
			lwgeom_add_bbox(lwline_as_lwgeom(edge));
			const GBOX *edgebox = lwgeom_get_bbox(lwline_as_lwgeom(edge));
			nearby_edges = lwt_be_getEdgeWithinBox2D(topo, edgebox, &ne, LWT_COL_EDGE_GEOM, 0);
			if (ne == UINT64_MAX)
			{
				if (tmp)
					lwgeom_free(tmp);
				PGTOPO_BE_ERROR();
				res.edge_id = -1;
				return res;
			}
			if (ne > 0 && nearby_edges)
			{
				LWGEOM **cross_geoms = lwalloc(sizeof(LWGEOM *) * ne);
				int ncross = 0;
				for (uint64_t ei = 0; ei < ne; ei++)
				{
					if (nearby_edges[ei].geom &&
					    lwt_LineHaveNonBoundary2DIntersection(nearby_edges[ei].geom, edge))
						cross_geoms[ncross++] = lwline_as_lwgeom(nearby_edges[ei].geom);
				}
				if (ncross > 0)
				{
					LWGEOM *renoded = _lwt_node_line_with_edges(
					    lwline_as_lwgeom(edge), cross_geoms, ncross);
					LWCOLLECTION *rcol = lwgeom_as_lwcollection(renoded);
					if (rcol && rcol->ngeoms > 1)
					{
						LWDEBUGF(1,
							 "Drifted endpoint snap crossed %d edges, split into %d parts",
							 ncross,
							 rcol->ngeoms);
						lwfree(cross_geoms);
						_lwt_release_edges(nearby_edges, ne);
						if (tmp)
							lwgeom_free(tmp);
						res.split_pieces = rcol;
						return res;
					}
					lwgeom_free(renoded);
				}
				lwfree(cross_geoms);
				_lwt_release_edges(nearby_edges, ne);
			}
		}
	}

	/* check if the so-snapped edge _now_ exists */
	id = _lwt_GetEqualEdge(topo, edge, &res.forward);
	LWDEBUGF(1, "_lwt_GetEqualEdge returned %" LWTFMT_ELEMID, id);
	if (id == -1)
	{
		if (tmp)
			lwgeom_free(tmp); /* probably too late, due to internal lwerror */
		res.edge_id = -1;
		return res;
	}
	if (id)
	{
		if (tmp)
			lwgeom_free(tmp); /* possibly takes "edge" down with it */
		res.edge_id = id;
		return res;
	}

	/* No previously existing edge was found, we'll check after
	 * decimating, if a tolerance was given */

	/* Remove consecutive vertices below given tolerance
	 * on edge addition */
	if (tol)
	{
		{
			tmp2 = lwline_remove_repeated_points(edge, tol);
			LWDEBUGG(2, tmp2, "Repeated-point removed");
			edge = lwgeom_as_lwline(tmp2);
			if (tmp)
				lwgeom_free(tmp);
			tmp = tmp2;

			/* A-B-A still contains the segment A-B. Reprocess it as an open
			 * edge so B gets normal endpoint snapping and edge handling. */
			if (nid[0] == nid[1] && edge->points->npoints == 3 &&
			    p2d_same(getPoint2d_cp(edge->points, 0),
				     getPoint2d_cp(edge->points, edge->points->npoints - 1)))
			{
				LWLINE *open_edge = lwgeom_as_lwline(lwgeom_clone_deep(lwline_as_lwgeom(edge)));
				open_edge->points->npoints = 2;
				LWT_AddLineEdgeResult sub = _lwt_AddLineEdge_split(topo,
										   open_edge,
										   tol,
										   inputPoints,
										   inputTol,
										   seen,
										   handleFaceSplit,
										   false);
				lwline_free(open_edge);
				lwgeom_free(tmp);
				res.num_new_edges += sub.num_new_edges;
				res.edge_id = sub.edge_id;
				res.forward = sub.forward;
				return res;
			}

			/* A two-point edge whose endpoints snapped to one node is a point. */
			if (nid[0] == nid[1] && edge->points->npoints == 2)
			{
				lwgeom_free(tmp);
				LWDEBUG(1, "Repeated-point removed edge collapsed");
				return res;
			}

			/* check if the so-decimated edge _now_ exists */
			id = _lwt_GetEqualEdge(topo, edge, &res.forward);
			LWDEBUGF(1, "_lwt_GetEqualEdge returned %" LWTFMT_ELEMID, id);
			if (id == -1)
			{
				lwgeom_free(tmp); /* probably too late, due to internal lwerror */
				res.edge_id = -1;
				return res;
			}
			if (id)
			{
				lwgeom_free(tmp); /* takes "edge" down with it */
				res.edge_id = id;
				return res;
			}
		}
	}

	/* No previously existing edge was found, we'll add one */

	/* TODO: skip checks ? */
	id = _lwt_AddEdge(
	    topo, nid[0], nid[1], edge, 0, handleFaceSplit ? LWT_FACE_SPLIT_MOD_SHORTER : LWT_FACE_SPLIT_NONE);
	LWDEBUGF(1, "_lwt_AddEdge returned %" LWTFMT_ELEMID, id);
	if (id == -1)
	{
		lwgeom_free(tmp); /* probably too late, due to internal lwerror */
		res.edge_id = -1;
		return res;
	}
	lwgeom_free(tmp); /* possibly takes "edge" down with it */

	res.num_new_edges++;
	res.forward = 1;
	res.edge_id = id;

	return res;
}

typedef struct {
	LWGEOM *geom;
	double start_pos;
	double end_pos;
} lwt_split_part;

typedef struct {
	double x;
	LWGEOM *geom;
} lwt_node_x;

static int
_lwt_compare_double(double a, double b)
{
	if (a < b)
		return -1;
	if (a > b)
		return 1;
	return 0;
}

static int
_lwt_compare_split_part(const void *a, const void *b)
{
	const lwt_split_part *pa = a;
	const lwt_split_part *pb = b;
	int cmp = _lwt_compare_double(pa->start_pos, pb->start_pos);

	return cmp ? cmp : _lwt_compare_double(pa->end_pos, pb->end_pos);
}

static int
_lwt_compare_node_x(const void *a, const void *b)
{
	const lwt_node_x *na = a;
	const lwt_node_x *nb = b;

	return _lwt_compare_double(na->x, nb->x);
}

static double
_lwt_locate_part_endpoint(const LWLINE *line, const LWGEOM *part, bool at_end)
{
	const LWLINE *part_line = lwgeom_as_lwline(part);
	POINT4D p;
	uint32_t idx;

	if (!part_line || !part_line->points->npoints)
		return DBL_MAX;

	idx = at_end ? part_line->points->npoints - 1 : 0;
	getPoint4d_p(part_line->points, idx, &p);
	return ptarray_locate_point(line->points, &p, NULL, NULL);
}

static uint32_t
_lwt_collect_nodes_in_box(const lwt_node_x *sorted_nodes,
			  uint32_t nvalid_nodes,
			  const LWGEOM *sub,
			  LWGEOM **local_geoms)
{
	GBOX box;
	uint32_t lo = 0;
	uint32_t hi = nvalid_nodes;
	uint32_t count = 0;

	if (!nvalid_nodes || lwgeom_calculate_gbox_cartesian(sub, &box) != LW_SUCCESS)
		return 0;

	while (lo < hi)
	{
		uint32_t mid = lo + (hi - lo) / 2;

		if (sorted_nodes[mid].x < box.xmin)
			lo = mid + 1;
		else
			hi = mid;
	}

	while (lo < nvalid_nodes && sorted_nodes[lo].x <= box.xmax)
	{
		const POINT2D *p = getPoint2d_cp(lwgeom_as_lwpoint(sorted_nodes[lo].geom)->point, 0);

		if (p->y >= box.ymin && p->y <= box.ymax)
			local_geoms[count++] = sorted_nodes[lo].geom;
		lo++;
	}

	return count;
}

static LWGEOM *
_lwt_split_line_by_nodes(const LWLINE *line, const LWGEOM *nodes)
{
	LWGEOM *split;
	LWCOLLECTION *parts;
	lwt_split_part *items;
	bool has_ties = false;

	split = lwgeom_split(lwline_as_lwgeom(line), nodes);
	parts = lwgeom_as_lwcollection(split);
	if (!parts || parts->ngeoms < 2)
		return split;

	items = lwalloc(sizeof(lwt_split_part) * parts->ngeoms);
	for (uint32_t i = 0; i < parts->ngeoms; i++)
	{
		items[i].geom = parts->geoms[i];
		items[i].start_pos = _lwt_locate_part_endpoint(line, parts->geoms[i], false);
		items[i].end_pos = 0.0;
	}

	qsort(items, parts->ngeoms, sizeof(lwt_split_part), _lwt_compare_split_part);

	for (uint32_t i = 1; i < parts->ngeoms; i++)
	{
		if (items[i].start_pos == items[i - 1].start_pos)
		{
			has_ties = true;
			break;
		}
	}

	if (has_ties)
	{
		bool is_closed = lwline_is_closed(line);
		uint32_t k = 0;

		while (k < parts->ngeoms)
		{
			uint32_t end = k + 1;

			while (end < parts->ngeoms && items[end].start_pos == items[k].start_pos)
				end++;
			if (end - k > 1)
			{
				for (uint32_t j = k; j < end; j++)
				{
					double end_pos = _lwt_locate_part_endpoint(line, items[j].geom, true);

					if (is_closed && FP_IS_ZERO(end_pos) && !FP_IS_ZERO(items[j].start_pos))
						end_pos = 1.0;
					items[j].end_pos = end_pos;
				}
			}
			k = end;
		}
		qsort(items, parts->ngeoms, sizeof(lwt_split_part), _lwt_compare_split_part);
	}

	for (uint32_t i = 0; i < parts->ngeoms; i++)
		parts->geoms[i] = items[i].geom;

	lwfree(items);
	return split;
}

static void
_lwt_append_split_parts(LWCOLLECTION *out, LWGEOM *split)
{
	LWCOLLECTION *sub_col = lwgeom_as_lwcollection(split);

	if (sub_col)
	{
		for (uint32_t i = 0; i < sub_col->ngeoms; i++)
		{
			sub_col->geoms[i]->srid = SRID_UNKNOWN;
			lwcollection_add_lwgeom(out, sub_col->geoms[i]);
		}
		lwfree(sub_col->geoms);
		lwfree(sub_col);
	}
	else
	{
		split->srid = SRID_UNKNOWN;
		lwcollection_add_lwgeom(out, split);
	}
}

/* Split by all nodes in one call rather than repeatedly splitting the
 * growing output collection, preserving per-component order along g. */
static LWGEOM *
_lwt_split_by_nodes(const LWGEOM *g, const LWGEOM *nodes)
{
	LWCOLLECTION *col = lwgeom_as_lwcollection(nodes);
	LWCOLLECTION *gcol;
	LWCOLLECTION *out;
	lwt_node_x *sorted_nodes = NULL;
	LWGEOM **local_geoms = NULL;
	uint32_t nvalid_nodes = 0;
	bool failed = false;

	if (!col || !col->ngeoms || g->type == LINETYPE || !(gcol = lwgeom_as_lwcollection(g)))
	{
		LWGEOM *bg;

		if (!col || !col->ngeoms)
			bg = lwgeom_clone_deep(g);
		else if (g->type == LINETYPE)
			bg = _lwt_split_line_by_nodes(lwgeom_as_lwline(g), nodes);
		else
			bg = lwgeom_split(g, nodes);

		if (bg && nodes)
			bg->srid = nodes->srid;
		return bg;
	}

	out = lwcollection_construct_empty(COLLECTIONTYPE, nodes->srid, FLAGS_GET_Z(g->flags), FLAGS_GET_M(g->flags));
	if (!gcol->ngeoms)
		return lwcollection_as_lwgeom(out);

	if (gcol->ngeoms > 1 && col->ngeoms > 4)
	{
		sorted_nodes = lwalloc(sizeof(lwt_node_x) * col->ngeoms);
		for (uint32_t i = 0; i < col->ngeoms; i++)
		{
			const LWPOINT *pt = lwgeom_as_lwpoint(col->geoms[i]);

			if (pt && !lwpoint_is_empty(pt))
			{
				const POINT2D *p = getPoint2d_cp(pt->point, 0);

				sorted_nodes[nvalid_nodes].x = p->x;
				sorted_nodes[nvalid_nodes].geom = col->geoms[i];
				nvalid_nodes++;
			}
		}
		if (nvalid_nodes > 1)
			qsort(sorted_nodes, nvalid_nodes, sizeof(lwt_node_x), _lwt_compare_node_x);
		if (nvalid_nodes)
			local_geoms = lwalloc(sizeof(LWGEOM *) * nvalid_nodes);
	}

	for (uint32_t i = 0; i < gcol->ngeoms; i++)
	{
		const LWGEOM *sub = gcol->geoms[i];
		LWGEOM *split;

		if (sub->type == LINETYPE)
		{
			const LWLINE *sub_line = lwgeom_as_lwline(sub);

			if (sorted_nodes)
			{
				uint32_t local_count =
				    _lwt_collect_nodes_in_box(sorted_nodes, nvalid_nodes, sub, local_geoms);

				if (!local_count)
				{
					split = lwgeom_clone_deep(sub);
					if (!split)
					{
						failed = true;
						break;
					}
					split->srid = SRID_UNKNOWN;
					lwcollection_add_lwgeom(out, split);
					continue;
				}
				else
				{
					LWCOLLECTION *local_mp = lwcollection_construct(
					    MULTIPOINTTYPE, nodes->srid, NULL, local_count, local_geoms);

					split = _lwt_split_line_by_nodes(sub_line, lwcollection_as_lwgeom(local_mp));
					lwcollection_release(local_mp);
				}
			}
			else
			{
				split = _lwt_split_line_by_nodes(sub_line, nodes);
			}
		}
		else
		{
			split = _lwt_split_by_nodes(sub, nodes);
		}

		if (!split)
		{
			failed = true;
			break;
		}
		_lwt_append_split_parts(out, split);
	}

	if (local_geoms)
		lwfree(local_geoms);
	if (sorted_nodes)
		lwfree(sorted_nodes);
	if (failed)
	{
		lwcollection_free(out);
		return NULL;
	}

	return lwcollection_as_lwgeom(out);
}

/*
 * Node line components against nearby topology edges using exact segment
 * intersection predicates and GMP rational intersection coordinates.
 */
typedef struct
{
	uint32_t seg;
	mpq_t t;
	POINT2D pt;
} lwt_exact_split;

typedef struct
{
	int ei;
	uint32_t idx;
} lwt_edge_seg_pair;

typedef struct
{
	int ei;
	uint32_t seg;
	uint32_t first_nz_seg;
	uint32_t last_nz_seg;
	POINT2D q0;
	POINT2D q1;
	double minx;
	double maxx;
	double miny;
	double maxy;
} lwt_edge_seg_item;

typedef struct
{
	POINT2D q0;
	POINT2D q1;
	double minx;
	double maxx;
	double miny;
	double maxy;
} lwt_near_seg;

typedef struct
{
	POINT2D q0;
	POINT2D q1;
} lwt_cross_seg;

typedef struct
{
	bool initialized;
	uint32_t cached_seg;
	mpq_t px0, py0, px1, py1, dpx, dpy;
	mpq_t qx0, qy0, qx1, qy1, dqx, dqy, rx, ry, denom, num, coord;
} lwt_seg_mpq_cache;

typedef struct
{
	const lwt_edge_seg_item **items;
	size_t count;
	size_t cap;
} lwt_edge_seg_query;

static void
_lwt_edge_seg_query_callback(void *item, void *userdata)
{
	lwt_edge_seg_query *query = (lwt_edge_seg_query *)userdata;
	if (query->count == query->cap)
	{
		size_t new_cap = query->cap ? query->cap * 2 : 32;
		query->items = query->items ? lwrealloc(query->items, sizeof(const lwt_edge_seg_item *) * new_cap)
					    : lwalloc(sizeof(const lwt_edge_seg_item *) * new_cap);
		query->cap = new_cap;
	}
	query->items[query->count++] = (const lwt_edge_seg_item *)item;
}

static double
_lwt_mpq_round_nearest(const mpq_t val, double *lo_out, double *hi_out)
{
	double d0 = mpq_get_d(val);
	double lo, hi, best;
	mpq_t qd, dlo, dhi;
	int cmp;

	mpq_init(qd);
	mpq_init(dlo);
	mpq_init(dhi);
	mpq_set_d(qd, d0);
	cmp = mpq_cmp(val, qd);

	if (cmp == 0)
	{
		lo = hi = best = d0;
	}
	else
	{
		if (cmp > 0)
		{
			lo = d0;
			hi = nextafter(d0, INFINITY);
		}
		else
		{
			lo = nextafter(d0, -INFINITY);
			hi = d0;
		}
		mpq_set_d(dlo, lo);
		mpq_sub(dlo, val, dlo);
		mpq_set_d(dhi, hi);
		mpq_sub(dhi, dhi, val);
		cmp = mpq_cmp(dlo, dhi);
		if (cmp < 0)
			best = lo;
		else if (cmp > 0)
			best = hi;
		else
		{
			uint64_t bits;
			memcpy(&bits, &lo, sizeof(bits));
			best = (bits & 1) ? hi : lo;
		}
	}

	mpq_clear(qd);
	mpq_clear(dlo);
	mpq_clear(dhi);
	if (lo_out)
		*lo_out = lo;
	if (hi_out)
		*hi_out = hi;
	return best;
}

static void
_lwt_seg_mpq_cache_clear(lwt_seg_mpq_cache *cache)
{
	if (!cache->initialized)
		return;
	mpq_clear(cache->px0);
	mpq_clear(cache->py0);
	mpq_clear(cache->px1);
	mpq_clear(cache->py1);
	mpq_clear(cache->dpx);
	mpq_clear(cache->dpy);
	mpq_clear(cache->qx0);
	mpq_clear(cache->qy0);
	mpq_clear(cache->qx1);
	mpq_clear(cache->qy1);
	mpq_clear(cache->dqx);
	mpq_clear(cache->dqy);
	mpq_clear(cache->rx);
	mpq_clear(cache->ry);
	mpq_clear(cache->denom);
	mpq_clear(cache->num);
	mpq_clear(cache->coord);
	cache->initialized = false;
}

static void
_lwt_segment_cross_point_exact_cached(lwt_seg_mpq_cache *cache,
				      uint32_t seg,
				      const POINT2D *p0,
				      const POINT2D *p1,
				      const POINT2D *q0,
				      const POINT2D *q1,
				      mpq_t t_out,
				      POINT2D *ipoint,
				      double *x_lo,
				      double *x_hi,
				      double *y_lo,
				      double *y_hi)
{
	if (!cache->initialized)
	{
		mpq_init(cache->px0);
		mpq_init(cache->py0);
		mpq_init(cache->px1);
		mpq_init(cache->py1);
		mpq_init(cache->dpx);
		mpq_init(cache->dpy);
		mpq_init(cache->qx0);
		mpq_init(cache->qy0);
		mpq_init(cache->qx1);
		mpq_init(cache->qy1);
		mpq_init(cache->dqx);
		mpq_init(cache->dqy);
		mpq_init(cache->rx);
		mpq_init(cache->ry);
		mpq_init(cache->denom);
		mpq_init(cache->num);
		mpq_init(cache->coord);
		cache->initialized = true;
		cache->cached_seg = UINT32_MAX;
	}

	if (cache->cached_seg != seg)
	{
		mpq_set_d(cache->px0, p0->x);
		mpq_set_d(cache->py0, p0->y);
		mpq_set_d(cache->px1, p1->x);
		mpq_set_d(cache->py1, p1->y);
		mpq_sub(cache->dpx, cache->px1, cache->px0);
		mpq_sub(cache->dpy, cache->py1, cache->py0);
		cache->cached_seg = seg;
	}

	mpq_set_d(cache->qx0, q0->x);
	mpq_set_d(cache->qy0, q0->y);
	mpq_set_d(cache->qx1, q1->x);
	mpq_set_d(cache->qy1, q1->y);

	mpq_sub(cache->dqx, cache->qx1, cache->qx0);
	mpq_sub(cache->dqy, cache->qy1, cache->qy0);
	mpq_sub(cache->rx, cache->qx0, cache->px0);
	mpq_sub(cache->ry, cache->qy0, cache->py0);

	mpq_mul(cache->coord, cache->dpx, cache->dqy);
	mpq_mul(cache->num, cache->dpy, cache->dqx);
	mpq_sub(cache->denom, cache->coord, cache->num);

	mpq_mul(cache->coord, cache->rx, cache->dqy);
	mpq_mul(cache->num, cache->ry, cache->dqx);
	mpq_sub(cache->num, cache->coord, cache->num);

	mpq_div(t_out, cache->num, cache->denom);

	mpq_mul(cache->coord, t_out, cache->dpx);
	mpq_add(cache->coord, cache->px0, cache->coord);
	ipoint->x = _lwt_mpq_round_nearest(cache->coord, x_lo, x_hi);

	mpq_mul(cache->coord, t_out, cache->dpy);
	mpq_add(cache->coord, cache->py0, cache->coord);
	ipoint->y = _lwt_mpq_round_nearest(cache->coord, y_lo, y_hi);
}

static int
_lwt_format_intersection_point(const POINT2D *point, char *buf, size_t bufsize)
{
	const POINT2D p = _lwt_canonical_point2d(point);
	return snprintf(buf, bufsize, "POINT(%.15g %.15g)", p.x, p.y);
}

/* Halve before adding when endpoints are large enough to overflow their sum. */
static double
_lwt_intersection_midpoint(double a, double b)
{
	if (fabs(a) > DBL_MAX / 2 || fabs(b) > DBL_MAX / 2)
		return a / 2 + b / 2;
	return (a + b) / 2;
}

/* Distinct doubles can print alike. Only the endpoint shared by the
 * two lines must match exactly. */
static bool
_lwt_prints_as_shared_endpoint(const char *point, const POINTARRAY *edge, const POINTARRAY *input)
{
	for (uint32_t i = 0; i < 2; ++i)
	{
		const POINT2D *endpoint = getPoint2d_cp(edge, i ? edge->npoints - 1 : 0);
		if (!_lwt_IsLineEndpoint(endpoint, input))
			continue;

		char text[2 * (OUT_DOUBLE_BUFFER_SIZE) + sizeof("POINT( )")];
		_lwt_format_intersection_point(endpoint, text, sizeof(text));
		if (strcmp(point, text) == 0)
			return true;
	}
	return false;
}

static void
_lwt_describe_intersection(const lwt_intersection_witness *witness,
			   const POINTARRAY *edge,
			   const POINTARRAY *input,
			   char *buf,
			   size_t bufsize)
{
	if (witness->kind == LWSEG_INTERSECT_NONE)
		return;

	POINT2D point = witness->point;
	const char *kind = NULL;
	const char *suffix = "";
	if (witness->kind == LWSEG_INTERSECT_CROSS)
	{
		/* Round the exact crossing once, only after co-snapped edges have been deferred. */
		lwt_seg_mpq_cache cache = {0};
		mpq_t t;
		uint32_t i = witness->edge_segment, j = witness->input_segment;
		mpq_init(t);
		_lwt_segment_cross_point_exact_cached(&cache,
						      i,
						      getPoint2d_cp(edge, i),
						      getPoint2d_cp(edge, i + 1),
						      getPoint2d_cp(input, j),
						      getPoint2d_cp(input, j + 1),
						      t,
						      &point,
						      NULL,
						      NULL,
						      NULL,
						      NULL);
		_lwt_seg_mpq_cache_clear(&cache);
		mpq_clear(t);
	}
	else if (witness->kind == LWSEG_INTERSECT_OVERLAP)
	{
		point.x = _lwt_intersection_midpoint(witness->overlap[0].x, witness->overlap[1].x);
		point.y = _lwt_intersection_midpoint(witness->overlap[0].y, witness->overlap[1].y);
		kind = "overlap";
	}

	int length = _lwt_format_intersection_point(&point, buf, bufsize);
	if (length < 0 || (size_t)length >= bufsize)
		return;

	if (!kind && _lwt_prints_as_shared_endpoint(buf, edge, input))
	{
		kind = witness->kind == LWSEG_INTERSECT_CROSS ? "crossing" : "touch";
		suffix = ", rounded to shared endpoint";
	}

	if (kind)
		snprintf(buf + length,
			 bufsize - length,
			 " (%s of edge segment %u and input segment %u%s)",
			 kind,
			 witness->edge_segment + 1,
			 witness->input_segment + 1,
			 suffix);
}

/*
 * Pick among the <= 4 IEEE-754 grid corners bracketing the exact crossing
 * point so that subsegments (p0, c) and (c, p1) do not acquire a spurious
 * intersection with any nearby edge segment in near_segs that (p0, p1) missed.
 */
static POINT2D
_lwt_choose_cross_corner(const POINT2D *p0,
			 const POINT2D *p1,
			 POINT2D best,
			 double x_lo,
			 double x_hi,
			 double y_lo,
			 double y_hi,
			 const lwt_near_seg *near_segs,
			 size_t near_count)
{
	POINT2D cands[4];
	int ncands = 0;
	double xs[2] = {best.x, (best.x == x_lo) ? x_hi : x_lo};
	double ys[2] = {best.y, (best.y == y_lo) ? y_hi : y_lo};
	int nx = (x_lo == x_hi) ? 1 : 2;
	int ny = (y_lo == y_hi) ? 1 : 2;
	int best_hits = INT_MAX;
	POINT2D chosen = best;
	double minx, maxx, miny, maxy, pad;

	if (nx == 1 && ny == 1)
		return best;

	for (int ix = 0; ix < nx; ix++)
		for (int iy = 0; iy < ny; iy++)
			cands[ncands++] = (POINT2D){xs[ix], ys[iy]};

	/* Order candidates closest to round-to-nearest first */
	for (int a = 1; a < ncands; a++)
	{
		POINT2D key = cands[a];
		double kd = (key.x - best.x) * (key.x - best.x) + (key.y - best.y) * (key.y - best.y);
		int b = a - 1;
		while (b >= 0)
		{
			double bd = (cands[b].x - best.x) * (cands[b].x - best.x) +
				    (cands[b].y - best.y) * (cands[b].y - best.y);
			if (bd <= kd)
				break;
			cands[b + 1] = cands[b];
			b--;
		}
		cands[b + 1] = key;
	}

	if (near_count == 0)
	{
		for (int ci = 0; ci < ncands; ci++)
		{
			if (!P2D_SAME_STRICT(&cands[ci], p0) && !P2D_SAME_STRICT(&cands[ci], p1))
				return cands[ci];
		}
		return best;
	}

	pad = 4.0 * (fabs(best.x) + fabs(best.y) + 1.0) * DBL_EPSILON;
	minx = FP_MIN(p0->x, p1->x) - pad;
	maxx = FP_MAX(p0->x, p1->x) + pad;
	miny = FP_MIN(p0->y, p1->y) - pad;
	maxy = FP_MAX(p0->y, p1->y) + pad;

	for (int ci = 0; ci < ncands; ci++)
	{
		POINT2D cand = cands[ci];
		int hits = 0;
		double c1_minx, c1_maxx, c1_miny, c1_maxy;
		double c2_minx, c2_maxx, c2_miny, c2_maxy;

		if (P2D_SAME_STRICT(&cand, p0) || P2D_SAME_STRICT(&cand, p1))
			continue;

		c1_minx = FP_MIN(p0->x, cand.x);
		c1_maxx = FP_MAX(p0->x, cand.x);
		c1_miny = FP_MIN(p0->y, cand.y);
		c1_maxy = FP_MAX(p0->y, cand.y);
		c2_minx = FP_MIN(cand.x, p1->x);
		c2_maxx = FP_MAX(cand.x, p1->x);
		c2_miny = FP_MIN(cand.y, p1->y);
		c2_maxy = FP_MAX(cand.y, p1->y);

		for (size_t ni = 0; ni < near_count; ni++)
		{
			const lwt_near_seg *ns = &near_segs[ni];
			POINT2D tmp;

			if (ns->maxx < minx || ns->minx > maxx || ns->maxy < miny || ns->miny > maxy)
				continue;

			if (!(ns->maxx < c1_minx || ns->minx > c1_maxx || ns->maxy < c1_miny || ns->miny > c1_maxy) &&
			    lwt_segment_intersection_exact(p0, &cand, &ns->q0, &ns->q1, &tmp) != LWSEG_INTERSECT_NONE)
			{
				hits++;
			}
			else if (!(ns->maxx < c2_minx || ns->minx > c2_maxx || ns->maxy < c2_miny ||
				   ns->miny > c2_maxy) &&
				 lwt_segment_intersection_exact(&cand, p1, &ns->q0, &ns->q1, &tmp) !=
				     LWSEG_INTERSECT_NONE)
			{
				hits++;
			}

			if (hits >= best_hits)
				break;
		}

		if (hits == 0)
			return cand;
		if (hits < best_hits)
		{
			best_hits = hits;
			chosen = cand;
		}
	}

	return chosen;
}

static void
_lwt_point_param_exact(const POINT2D *p0, const POINT2D *p1, const POINT2D *pt, mpq_t t_out)
{
	mpq_t a, b, c, num, den;

	mpq_init(a);
	mpq_init(b);
	mpq_init(c);
	mpq_init(num);
	mpq_init(den);

	if (p1->x != p0->x)
	{
		mpq_set_d(a, p0->x);
		mpq_set_d(b, p1->x);
		mpq_set_d(c, pt->x);
	}
	else
	{
		mpq_set_d(a, p0->y);
		mpq_set_d(b, p1->y);
		mpq_set_d(c, pt->y);
	}

	mpq_sub(num, c, a);
	mpq_sub(den, b, a);
	mpq_div(t_out, num, den);

	mpq_clear(a);
	mpq_clear(b);
	mpq_clear(c);
	mpq_clear(num);
	mpq_clear(den);
}

static int
_lwt_compare_exact_split(const void *a, const void *b)
{
	const lwt_exact_split *sa = (const lwt_exact_split *)a;
	const lwt_exact_split *sb = (const lwt_exact_split *)b;

	if (sa->seg < sb->seg)
		return -1;
	if (sa->seg > sb->seg)
		return 1;
	return mpq_cmp(sa->t, sb->t);
}

static int
_lwt_compare_edge_seg_pair(const void *a, const void *b)
{
	const lwt_edge_seg_pair *pa = (const lwt_edge_seg_pair *)a;
	const lwt_edge_seg_pair *pb = (const lwt_edge_seg_pair *)b;

	if (pa->ei < pb->ei)
		return -1;
	if (pa->ei > pb->ei)
		return 1;
	if (pa->idx < pb->idx)
		return -1;
	if (pa->idx > pb->idx)
		return 1;
	return 0;
}

static void
_lwt_push_exact_split(lwt_exact_split **splits,
		      size_t *nsplits,
		      size_t *cap,
		      uint32_t seg,
		      const mpq_t t_val,
		      const POINT2D *pt)
{
	if (*nsplits == *cap)
	{
		size_t new_cap = *cap ? (*cap) * 2 : 16;
		*splits = *splits ? lwrealloc(*splits, sizeof(lwt_exact_split) * new_cap)
				  : lwalloc(sizeof(lwt_exact_split) * new_cap);
		*cap = new_cap;
	}
	lwt_exact_split *sp = &(*splits)[(*nsplits)++];
	sp->seg = seg;
	mpq_init(sp->t);
	mpq_set(sp->t, t_val);
	sp->pt = *pt;
}

static void
_lwt_push_edge_seg_pair(lwt_edge_seg_pair **arr, size_t *n, size_t *cap, int ei, uint32_t idx)
{
	if (*n == *cap)
	{
		size_t new_cap = *cap ? (*cap) * 2 : 16;
		*arr = *arr ? lwrealloc(*arr, sizeof(lwt_edge_seg_pair) * new_cap)
			    : lwalloc(sizeof(lwt_edge_seg_pair) * new_cap);
		*cap = new_cap;
	}
	(*arr)[*n].ei = ei;
	(*arr)[*n].idx = idx;
	(*n)++;
}

static void
_lwt_push_near_seg(lwt_near_seg **arr,
		   size_t *n,
		   size_t *cap,
		   const POINT2D *q0,
		   const POINT2D *q1,
		   double minx,
		   double maxx,
		   double miny,
		   double maxy)
{
	if (*n == *cap)
	{
		size_t new_cap = *cap ? (*cap) * 2 : 32;
		*arr = *arr ? lwrealloc(*arr, sizeof(lwt_near_seg) * new_cap) : lwalloc(sizeof(lwt_near_seg) * new_cap);
		*cap = new_cap;
	}
	(*arr)[*n].q0 = *q0;
	(*arr)[*n].q1 = *q1;
	(*arr)[*n].minx = minx;
	(*arr)[*n].maxx = maxx;
	(*arr)[*n].miny = miny;
	(*arr)[*n].maxy = maxy;
	(*n)++;
}

static void
_lwt_push_cross_seg(lwt_cross_seg **arr, size_t *n, size_t *cap, const POINT2D *q0, const POINT2D *q1)
{
	if (*n == *cap)
	{
		size_t new_cap = *cap ? (*cap) * 2 : 32;
		*arr =
		    *arr ? lwrealloc(*arr, sizeof(lwt_cross_seg) * new_cap) : lwalloc(sizeof(lwt_cross_seg) * new_cap);
		*cap = new_cap;
	}
	(*arr)[*n].q0 = *q0;
	(*arr)[*n].q1 = *q1;
	(*n)++;
}

static void
_lwt_collect_near_non_isect(const POINT2D *p0,
			    const POINT2D *p1,
			    double pad_minx,
			    double pad_maxx,
			    double pad_miny,
			    double pad_maxy,
			    LWGEOM **edges,
			    int nedges,
			    lwt_near_seg **near_segs,
			    size_t *near_count,
			    size_t *near_cap)
{
	for (int ei = 0; ei < nedges; ei++)
	{
		const LWLINE *edge = lwgeom_as_lwline(edges[ei]);
		const GBOX *ebox;
		const POINTARRAY *epa;

		if (!edge || !edge->points || edge->points->npoints < 2)
			continue;
		ebox = lwgeom_get_bbox(edges[ei]);
		if (ebox && (ebox->xmax < pad_minx || ebox->xmin > pad_maxx || ebox->ymax < pad_miny ||
			     ebox->ymin > pad_maxy))
			continue;
		epa = edge->points;
		for (uint32_t j = 0; j + 1 < epa->npoints; j++)
		{
			const POINT2D *q0 = getPoint2d_cp(epa, j);
			const POINT2D *q1 = getPoint2d_cp(epa, j + 1);
			double q_minx, q_maxx, q_miny, q_maxy;
			POINT2D tmp;

			if (P2D_SAME_STRICT(q0, q1))
				continue;
			q_minx = FP_MIN(q0->x, q1->x);
			q_maxx = FP_MAX(q0->x, q1->x);
			q_miny = FP_MIN(q0->y, q1->y);
			q_maxy = FP_MAX(q0->y, q1->y);
			if (q_maxx < pad_minx || q_minx > pad_maxx || q_maxy < pad_miny || q_miny > pad_maxy)
				continue;
			if (lwt_segment_intersection_exact(p0, p1, q0, q1, &tmp) == LWSEG_INTERSECT_NONE)
				_lwt_push_near_seg(
				    near_segs, near_count, near_cap, q0, q1, q_minx, q_maxx, q_miny, q_maxy);
		}
	}
}

static void
_lwt_handle_seg_overlap_or_point(const POINT2D *p0,
				 const POINT2D *p1,
				 uint32_t s,
				 uint32_t npts,
				 int ei,
				 const POINT2D *q0,
				 const POINT2D *q1,
				 uint32_t j,
				 uint32_t first_nz_j,
				 uint32_t last_nz_j,
				 int inter,
				 const POINT2D *ipoint,
				 lwt_exact_split **splits,
				 size_t *nsplits,
				 size_t *splits_cap,
				 lwt_edge_seg_pair **overlaps,
				 size_t *noverlaps,
				 size_t *overlaps_cap,
				 lwt_edge_seg_pair **touches,
				 size_t *ntouches,
				 size_t *touches_cap)
{
	if (inter == LWSEG_INTERSECT_OVERLAP)
	{
		bool vertical = (p0->x == p1->x);
		double a0 = vertical ? p0->y : p0->x;
		double a1 = vertical ? p1->y : p1->x;
		double alo = FP_MIN(a0, a1);
		double ahi = FP_MAX(a0, a1);

		_lwt_push_edge_seg_pair(overlaps, noverlaps, overlaps_cap, ei, s);
		if (j == first_nz_j)
		{
			double b0 = vertical ? q0->y : q0->x;
			if (b0 > alo && b0 < ahi)
			{
				mpq_t t_val;
				mpq_init(t_val);
				_lwt_point_param_exact(p0, p1, q0, t_val);
				_lwt_push_exact_split(splits, nsplits, splits_cap, s, t_val, q0);
				mpq_clear(t_val);
			}
		}
		if (j == last_nz_j)
		{
			double b1 = vertical ? q1->y : q1->x;
			if (b1 > alo && b1 < ahi)
			{
				mpq_t t_val;
				mpq_init(t_val);
				_lwt_point_param_exact(p0, p1, q1, t_val);
				_lwt_push_exact_split(splits, nsplits, splits_cap, s, t_val, q1);
				mpq_clear(t_val);
			}
		}
		return;
	}

	/* LWSEG_INTERSECT_POINT */
	if (!P2D_SAME_STRICT(ipoint, p0) && !P2D_SAME_STRICT(ipoint, p1))
	{
		mpq_t t_val;
		mpq_init(t_val);
		_lwt_point_param_exact(p0, p1, ipoint, t_val);
		_lwt_push_exact_split(splits, nsplits, splits_cap, s, t_val, ipoint);
		mpq_clear(t_val);
	}
	else
	{
		uint32_t v = P2D_SAME_STRICT(ipoint, p0) ? s : s + 1;
		if (v > 0 && v + 1 < npts)
			_lwt_push_edge_seg_pair(touches, ntouches, touches_cap, ei, v);
	}
}

static void
_lwt_node_comp_with_edges(const LWLINE *comp,
			  LWGEOM **edges,
			  int nedges,
			  const uint32_t *first_nz,
			  const uint32_t *last_nz,
			  GEOSSTRtree *segment_tree,
			  lwt_edge_seg_query *query,
			  LWCOLLECTION *out)
{
	const POINTARRAY *pa = comp->points;
	uint32_t npts, nsegs;
	int hasz, hasm;
	lwt_exact_split *splits = NULL;
	size_t nsplits = 0, splits_cap = 0;
	lwt_edge_seg_pair *overlaps = NULL;
	size_t noverlaps = 0, overlaps_cap = 0;
	lwt_edge_seg_pair *touches = NULL;
	size_t ntouches = 0, touches_cap = 0;
	lwt_near_seg *near_segs = NULL;
	size_t near_cap = 0;
	lwt_cross_seg *cross_segs = NULL;
	size_t cross_cap = 0;
	lwt_seg_mpq_cache mpq_cache = {0};
	bool *split_vertex;
	bool has_vertex_split = false;
	POINTARRAY *cur;
	POINT4D p4;
	size_t sp_idx = 0;

	if (!pa || pa->npoints < 2)
		return;

	npts = pa->npoints;
	nsegs = npts - 1;
	hasz = FLAGS_GET_Z(pa->flags);
	hasm = FLAGS_GET_M(pa->flags);
	split_vertex = lwalloc0(sizeof(bool) * npts);

	for (uint32_t s = 0; s < nsegs; s++)
	{
		const POINT2D *p0 = getPoint2d_cp(pa, s);
		const POINT2D *p1 = getPoint2d_cp(pa, s + 1);
		double s_minx, s_maxx, s_miny, s_maxy;
		double seg_pad, pad_minx, pad_maxx, pad_miny, pad_maxy;
		size_t near_count = 0;
		size_t cross_count = 0;
		bool near_populated = false;

		if (P2D_SAME_STRICT(p0, p1))
			continue;

		s_minx = FP_MIN(p0->x, p1->x);
		s_maxx = FP_MAX(p0->x, p1->x);
		s_miny = FP_MIN(p0->y, p1->y);
		s_maxy = FP_MAX(p0->y, p1->y);
		/*
		 * Any rounded crossing point on (p0, p1) satisfies |best.x| <= max(|p0->x|, |p1->x|)
		 * and |best.y| <= max(|p0->y|, |p1->y|), so seg_pad strictly bounds
		 * _lwt_choose_cross_corner's 4.0 * (|best.x| + |best.y| + 1.0) * DBL_EPSILON.
		 */
		seg_pad =
		    8.0 * (FP_MAX(fabs(p0->x), fabs(p1->x)) + FP_MAX(fabs(p0->y), fabs(p1->y)) + 1.0) * DBL_EPSILON;
		pad_minx = s_minx - seg_pad;
		pad_maxx = s_maxx + seg_pad;
		pad_miny = s_miny - seg_pad;
		pad_maxy = s_maxy + seg_pad;

		if (segment_tree)
		{
			GEOSGeometry *qenv;

			query->count = 0;
			qenv = make_geos_segment(pad_minx, pad_miny, pad_maxx, pad_maxy);
			GEOSSTRtree_query_r(
			    lwgeom_geos_context(), segment_tree, qenv, _lwt_edge_seg_query_callback, query);
			GEOSGeom_destroy_r(lwgeom_geos_context(), qenv);

			for (size_t qi = 0; qi < query->count; qi++)
			{
				const lwt_edge_seg_item *item = query->items[qi];
				POINT2D ipoint;
				int inter;

				if (item->maxx < s_minx || item->minx > s_maxx || item->maxy < s_miny ||
				    item->miny > s_maxy)
				{
					_lwt_push_near_seg(&near_segs,
							   &near_count,
							   &near_cap,
							   &item->q0,
							   &item->q1,
							   item->minx,
							   item->maxx,
							   item->miny,
							   item->maxy);
					continue;
				}

				inter = lwt_segment_intersection_exact(p0, p1, &item->q0, &item->q1, &ipoint);
				if (inter == LWSEG_INTERSECT_NONE)
				{
					_lwt_push_near_seg(&near_segs,
							   &near_count,
							   &near_cap,
							   &item->q0,
							   &item->q1,
							   item->minx,
							   item->maxx,
							   item->miny,
							   item->maxy);
				}
				else if (inter == LWSEG_INTERSECT_CROSS)
				{
					_lwt_push_cross_seg(&cross_segs, &cross_count, &cross_cap, &item->q0, &item->q1);
				}
				else
				{
					_lwt_handle_seg_overlap_or_point(p0,
									 p1,
									 s,
									 npts,
									 item->ei,
									 &item->q0,
									 &item->q1,
									 item->seg,
									 item->first_nz_seg,
									 item->last_nz_seg,
									 inter,
									 &ipoint,
									 &splits,
									 &nsplits,
									 &splits_cap,
									 &overlaps,
									 &noverlaps,
									 &overlaps_cap,
									 &touches,
									 &ntouches,
									 &touches_cap);
				}
			}
			near_populated = true;
		}
		else
		{
			for (int ei = 0; ei < nedges; ei++)
			{
				const LWLINE *edge = lwgeom_as_lwline(edges[ei]);
				const GBOX *ebox;
				const POINTARRAY *epa;

				if (!edge || !edge->points || edge->points->npoints < 2)
					continue;
				ebox = lwgeom_get_bbox(edges[ei]);
				if (ebox && (ebox->xmax < s_minx || ebox->xmin > s_maxx || ebox->ymax < s_miny ||
					     ebox->ymin > s_maxy))
					continue;
				epa = edge->points;
				for (uint32_t j = 0; j + 1 < epa->npoints; j++)
				{
					const POINT2D *q0 = getPoint2d_cp(epa, j);
					const POINT2D *q1 = getPoint2d_cp(epa, j + 1);
					POINT2D ipoint;
					int inter;

					if (P2D_SAME_STRICT(q0, q1))
						continue;
					if (FP_MAX(q0->x, q1->x) < s_minx || FP_MIN(q0->x, q1->x) > s_maxx ||
					    FP_MAX(q0->y, q1->y) < s_miny || FP_MIN(q0->y, q1->y) > s_maxy)
						continue;
					inter = lwt_segment_intersection_exact(p0, p1, q0, q1, &ipoint);
					if (inter == LWSEG_INTERSECT_NONE)
						continue;
					if (inter == LWSEG_INTERSECT_CROSS)
					{
						_lwt_push_cross_seg(&cross_segs, &cross_count, &cross_cap, q0, q1);
					}
					else
					{
						_lwt_handle_seg_overlap_or_point(p0,
										 p1,
										 s,
										 npts,
										 ei,
										 q0,
										 q1,
										 j,
										 first_nz[ei],
										 last_nz[ei],
										 inter,
										 &ipoint,
										 &splits,
										 &nsplits,
										 &splits_cap,
										 &overlaps,
										 &noverlaps,
										 &overlaps_cap,
										 &touches,
										 &ntouches,
										 &touches_cap);
					}
				}
			}
		}

		if (cross_count > 0)
		{
			mpq_t t_val;
			mpq_init(t_val);
			for (size_t ci = 0; ci < cross_count; ci++)
			{
				POINT2D ipoint;
				double x_lo, x_hi, y_lo, y_hi;

				_lwt_segment_cross_point_exact_cached(&mpq_cache,
								      s,
								      p0,
								      p1,
								      &cross_segs[ci].q0,
								      &cross_segs[ci].q1,
								      t_val,
								      &ipoint,
								      &x_lo,
								      &x_hi,
								      &y_lo,
								      &y_hi);
				if (!near_populated && (x_lo != x_hi || y_lo != y_hi))
				{
					_lwt_collect_near_non_isect(p0,
								    p1,
								    pad_minx,
								    pad_maxx,
								    pad_miny,
								    pad_maxy,
								    edges,
								    nedges,
								    &near_segs,
								    &near_count,
								    &near_cap);
					near_populated = true;
				}
				ipoint = _lwt_choose_cross_corner(
				    p0, p1, ipoint, x_lo, x_hi, y_lo, y_hi, near_segs, near_count);
				if (P2D_SAME_STRICT(&ipoint, p0))
				{
					if (s > 0 && s + 1 < npts)
						split_vertex[s] = true;
				}
				else if (P2D_SAME_STRICT(&ipoint, p1))
				{
					if (s + 1 < npts - 1)
						split_vertex[s + 1] = true;
				}
				else
				{
					_lwt_push_exact_split(&splits, &nsplits, &splits_cap, s, t_val, &ipoint);
				}
			}
			mpq_clear(t_val);
		}
	}

	_lwt_seg_mpq_cache_clear(&mpq_cache);
	if (near_segs)
		lwfree(near_segs);
	if (cross_segs)
		lwfree(cross_segs);

	if (ntouches)
	{
		if (noverlaps > 1)
			qsort(overlaps, noverlaps, sizeof(lwt_edge_seg_pair), _lwt_compare_edge_seg_pair);
		for (size_t ti = 0; ti < ntouches; ti++)
		{
			int ei = touches[ti].ei;
			uint32_t v = touches[ti].idx;
			const LWLINE *edge = lwgeom_as_lwline(edges[ei]);
			const POINTARRAY *epa = edge->points;
			const POINT2D *vp = getPoint2d_cp(pa, v);
			lwt_edge_seg_pair key_prev = {ei, v - 1};
			lwt_edge_seg_pair key_next = {ei, v};

			if (split_vertex[v])
				continue;

			if (P2D_SAME_STRICT(vp, getPoint2d_cp(epa, 0)) ||
			    P2D_SAME_STRICT(vp, getPoint2d_cp(epa, epa->npoints - 1)) ||
			    !noverlaps ||
			    !bsearch(&key_prev, overlaps, noverlaps, sizeof(lwt_edge_seg_pair), _lwt_compare_edge_seg_pair) ||
			    !bsearch(&key_next, overlaps, noverlaps, sizeof(lwt_edge_seg_pair), _lwt_compare_edge_seg_pair))
			{
				split_vertex[v] = true;
				has_vertex_split = true;
			}
		}
	}

	bool changed = (nsplits > 0 || has_vertex_split);
	for (uint32_t v = 1; v + 1 < npts && !changed; v++)
	{
		if (split_vertex[v])
			changed = true;
	}

	if (!changed)
	{
		if (overlaps)
			lwfree(overlaps);
		if (touches)
			lwfree(touches);
		lwfree(split_vertex);
		lwcollection_add_lwgeom(out, lwgeom_clone_deep(lwline_as_lwgeom(comp)));
		return;
	}

	if (nsplits > 1)
		qsort(splits, nsplits, sizeof(lwt_exact_split), _lwt_compare_exact_split);

	cur = ptarray_construct_empty(hasz, hasm, 0);
	getPoint4d_p(pa, 0, &p4);
	ptarray_append_point(cur, &p4, LW_TRUE);

	for (uint32_t s = 0; s < nsegs; s++)
	{
		POINT4D a4, b4;
		POINT2D prev_pt;

		getPoint4d_p(pa, s, &a4);
		getPoint4d_p(pa, s + 1, &b4);
		prev_pt.x = a4.x;
		prev_pt.y = a4.y;

		while (sp_idx < nsplits && splits[sp_idx].seg == s)
		{
			const POINT2D *sp_pt = &splits[sp_idx].pt;
			double td = mpq_get_d(splits[sp_idx].t);
			sp_idx++;

			if (P2D_SAME_STRICT(sp_pt, &prev_pt) || (sp_pt->x == b4.x && sp_pt->y == b4.y))
				continue;

			POINT4D mid;
			mid.x = sp_pt->x;
			mid.y = sp_pt->y;
			mid.z = hasz ? a4.z + td * (b4.z - a4.z) : 0.0;
			mid.m = hasm ? a4.m + td * (b4.m - a4.m) : 0.0;

			ptarray_append_point(cur, &mid, LW_TRUE);
			if (cur->npoints >= 2)
				lwcollection_add_lwgeom(out, lwline_as_lwgeom(lwline_construct(SRID_UNKNOWN, NULL, cur)));
			else
				ptarray_free(cur);

			cur = ptarray_construct_empty(hasz, hasm, 0);
			ptarray_append_point(cur, &mid, LW_TRUE);
			prev_pt = *sp_pt;
		}

		ptarray_append_point(cur, &b4, LW_FALSE);
		if (s + 1 < nsegs && split_vertex[s + 1])
		{
			if (cur->npoints >= 2)
				lwcollection_add_lwgeom(out, lwline_as_lwgeom(lwline_construct(SRID_UNKNOWN, NULL, cur)));
			else
				ptarray_free(cur);

			cur = ptarray_construct_empty(hasz, hasm, 0);
			ptarray_append_point(cur, &b4, LW_TRUE);
		}
	}

	if (cur->npoints >= 2)
		lwcollection_add_lwgeom(out, lwline_as_lwgeom(lwline_construct(SRID_UNKNOWN, NULL, cur)));
	else
		ptarray_free(cur);

	for (size_t k = 0; k < nsplits; k++)
		mpq_clear(splits[k].t);
	if (splits)
		lwfree(splits);
	if (overlaps)
		lwfree(overlaps);
	if (touches)
		lwfree(touches);
	lwfree(split_vertex);
}

LWGEOM *
_lwt_node_line_with_edges(const LWGEOM *noded, LWGEOM **edges, int nedges)
{
	uint32_t *first_nz = NULL, *last_nz = NULL;
	uint64_t edge_segs = 0;
	GEOSSTRtree *segment_tree = NULL;
	lwt_edge_seg_item *index_items = NULL;
	GEOSGeometry **index_envelopes = NULL;
	size_t index_size = 0;
	lwt_edge_seg_query query = {NULL, 0, 0};
	LWCOLLECTION *in_col = lwgeom_as_lwcollection(noded);
	LWCOLLECTION *lines = NULL;
	LWGEOM *single_buf[1];
	LWGEOM **comp_geoms;
	uint32_t ncomps;
	uint64_t comp_segs = 0;
	LWCOLLECTION *out;
	LWGEOM *res;

	if (nedges > 0)
	{
		first_nz = lwalloc(sizeof(uint32_t) * nedges);
		last_nz = lwalloc(sizeof(uint32_t) * nedges);
		for (int ei = 0; ei < nedges; ei++)
		{
			const LWLINE *edge = lwgeom_as_lwline(edges[ei]);
			first_nz[ei] = UINT32_MAX;
			last_nz[ei] = UINT32_MAX;
			if (!edge || !edge->points || edge->points->npoints < 2)
				continue;
			lwgeom_add_bbox(edges[ei]);
			const POINTARRAY *epa = edge->points;
			for (uint32_t j = 0; j + 1 < epa->npoints; j++)
			{
				if (!P2D_SAME_STRICT(getPoint2d_cp(epa, j), getPoint2d_cp(epa, j + 1)))
				{
					if (first_nz[ei] == UINT32_MAX)
						first_nz[ei] = j;
					last_nz[ei] = j;
					edge_segs++;
				}
			}
		}
	}

	if (in_col)
	{
		lines = lwcollection_extract(in_col, LINETYPE);
		comp_geoms = lines->geoms;
		ncomps = lines->ngeoms;
	}
	else if (lwgeom_get_type(noded) == LINETYPE)
	{
		single_buf[0] = (LWGEOM *)noded;
		comp_geoms = single_buf;
		ncomps = 1;
	}
	else
	{
		comp_geoms = NULL;
		ncomps = 0;
	}

	out = lwcollection_construct_empty(
	    MULTILINETYPE, noded->srid, FLAGS_GET_Z(noded->flags), FLAGS_GET_M(noded->flags));
	if (!ncomps)
	{
		if (lines)
			lwcollection_free(lines);
		if (first_nz)
			lwfree(first_nz);
		if (last_nz)
			lwfree(last_nz);
		return lwcollection_as_lwgeom(out);
	}

	for (uint32_t ci = 0; ci < ncomps; ci++)
	{
		const LWLINE *comp = lwgeom_as_lwline(comp_geoms[ci]);
		if (comp && comp->points && comp->points->npoints >= 2)
		{
			lwgeom_add_bbox(comp_geoms[ci]);
			comp_segs += comp->points->npoints - 1;
		}
	}

	if (comp_segs > 0 && edge_segs > 0 && (edge_segs >= 64 || comp_segs * edge_segs >= 256))
	{
		size_t off = 0;
		lwgeom_geos_init(lwnotice);
		segment_tree = GEOSSTRtree_create_r(lwgeom_geos_context(), 10);
		index_size = (size_t)edge_segs;
		index_items = lwalloc(sizeof(lwt_edge_seg_item) * index_size);
		index_envelopes = lwalloc(sizeof(GEOSGeometry *) * index_size);
		for (int ei = 0; ei < nedges; ei++)
		{
			const LWLINE *edge = lwgeom_as_lwline(edges[ei]);
			if (!edge || !edge->points || edge->points->npoints < 2)
				continue;
			const POINTARRAY *epa = edge->points;
			for (uint32_t j = 0; j + 1 < epa->npoints; j++)
			{
				const POINT2D *q0 = getPoint2d_cp(epa, j);
				const POINT2D *q1 = getPoint2d_cp(epa, j + 1);
				if (P2D_SAME_STRICT(q0, q1))
					continue;
				lwt_edge_seg_item *it = &index_items[off];
				it->ei = ei;
				it->seg = j;
				it->first_nz_seg = first_nz[ei];
				it->last_nz_seg = last_nz[ei];
				it->q0 = *q0;
				it->q1 = *q1;
				it->minx = FP_MIN(q0->x, q1->x);
				it->maxx = FP_MAX(q0->x, q1->x);
				it->miny = FP_MIN(q0->y, q1->y);
				it->maxy = FP_MAX(q0->y, q1->y);
				index_envelopes[off] = make_geos_segment(q0->x, q0->y, q1->x, q1->y);
				GEOSSTRtree_insert_r(lwgeom_geos_context(), segment_tree, index_envelopes[off], it);
				off++;
			}
		}
	}

	for (uint32_t ci = 0; ci < ncomps; ci++)
	{
		const LWLINE *comp = lwgeom_as_lwline(comp_geoms[ci]);
		if (comp)
			_lwt_node_comp_with_edges(
			    comp, edges, nedges, first_nz, last_nz, segment_tree, &query, out);
	}

	if (lines)
		lwcollection_free(lines);

	if (out->ngeoms == 1)
	{
		res = out->geoms[0];
		res->srid = noded->srid;
		lwfree(out->geoms);
		lwfree(out);
	}
	else
	{
		out->srid = noded->srid;
		res = lwcollection_as_lwgeom(out);
	}

	if (segment_tree)
	{
		GEOSSTRtree_destroy_r(lwgeom_geos_context(), segment_tree);
		for (size_t i = 0; i < index_size; i++)
			GEOSGeom_destroy_r(lwgeom_geos_context(), index_envelopes[i]);
		lwfree(index_envelopes);
		lwfree(index_items);
	}
	if (query.items)
		lwfree(query.items);
	if (first_nz)
		lwfree(first_nz);
	if (last_nz)
		lwfree(last_nz);

	return res;
}

/*
 * GEOS Snap uses target vertices. Project remaining vertices to nearby
 * edge interiors before overlay, so a later node insertion need not bend
 * an existing edge past them (#5886).
 */
static void
_lwt_snap_line_vertices_to_edges(LWGEOM *line, LWGEOM **nearby, uint64_t numedges, uint64_t numnearby, double tol)
{
	LWPOINTITERATOR *it = lwpointiterator_create_rw(line);
	POINT4D point;

	while (lwpointiterator_peek(it, &point) == LW_SUCCESS)
	{
		const POINT2D xy = {point.x, point.y};
		POINT4D closest = point;
		double best = tol;

		/* Keep target vertices, including isolated nodes, ahead of interiors. */
		for (uint64_t i = 0; i < numnearby; i++)
		{
			double distance;
			if (i < numedges)
				ptarray_closest_vertex_2d(lwgeom_as_lwline(nearby[i])->points, &xy, &distance);
			else
				distance = distance2d_pt_pt(&xy, getPoint2d_cp(lwgeom_as_lwpoint(nearby[i])->point, 0));
			if (distance < tol)
			{
				best = 0;
				break;
			}
		}

		for (uint64_t i = 0; i < numedges && best; i++)
		{
			const POINTARRAY *points = lwgeom_as_lwline(nearby[i])->points;
			double distance;
			int segment = ptarray_closest_segment_2d(points, &xy, &distance);
			if (distance >= best)
				continue;

			best = distance;
			/* An exact intersection already belongs to the overlay. */
			if (!best)
			{
				closest = point;
				break;
			}

			POINT4D a, b, projected;
			getPoint4d_p(points, segment, &a);
			getPoint4d_p(points, segment + 1, &b);
			closest_point_on_segment(&point, &a, &b, &projected);
			closest.x = projected.x;
			closest.y = projected.y;
		}

		lwpointiterator_modify_next(it, &closest);
	}

	lwpointiterator_destroy(it);
}

typedef struct {
	POINT2D a;
	POINT2D b;
	bool is_vertex;
	uint32_t edge_index;
} LWT_SNAP_INDEX_ITEM;

typedef struct {
	POINT2D point;
	double tolerance_sqr;
	bool near_vertex;
	bool *near_segments;
	bool *exact_hits;
} LWT_SNAP_INDEX_QUERY;

static int
_lwt_indexed_distance_to_line(const LWGEOM *edge_geom, const GEOSGeometry *noded_g, double *distance, int *equal)
{
	GEOSGeometry *edge_g = LWGEOM2GEOS(edge_geom, 0);
	int result = GEOSDistanceIndexed_r(lwgeom_geos_context(), edge_g, noded_g, distance);
	if (result && equal && *distance == 0.0)
		*equal = GEOSEquals_r(lwgeom_geos_context(), edge_g, noded_g);
	GEOSGeom_destroy_r(lwgeom_geos_context(), edge_g);
	return result;
}

static void
_lwt_release_indexed_distance_inputs(GEOSGeometry *noded_g, LWGEOM *noded)
{
	GEOSGeom_destroy_r(lwgeom_geos_context(), noded_g);
	if (noded)
		lwgeom_free(noded);
}

static void
_lwt_snap_index_query_callback(void *item, void *userdata)
{
	LWT_SNAP_INDEX_ITEM *candidate = item;
	LWT_SNAP_INDEX_QUERY *query = userdata;
	double distance_sqr = candidate->is_vertex ? distance2d_sqr_pt_pt(&query->point, &candidate->a)
						   : distance2d_sqr_pt_seg(&query->point, &candidate->a, &candidate->b);
	if (distance_sqr < query->tolerance_sqr)
	{
		if (candidate->is_vertex)
			query->near_vertex = true;
		else
			query->near_segments[candidate->edge_index] = true;
		if (distance_sqr == 0.0)
			query->exact_hits[candidate->edge_index] = true;
	}
}

typedef struct {
	LWLINE **snapped_edges;
	int nearbyedgecount;
	LWT_ISO_EDGE **nearby_edges;
	LWGEOM **nearby;
	LWGEOM **prepass_edges;
	LWT_ISO_NODE *nodes;
	uint64_t numnodes;
	LWT_ISO_EDGE *edges;
	uint64_t numedges;
} LWT_ADDLINE_NEARBY_STATE;

static void
_lwt_CleanupAddLineState(LWT_ADDLINE_NEARBY_STATE *state, LWGEOM *noded)
{
	if (state->snapped_edges)
	{
		for (int i = 0; i < state->nearbyedgecount; i++)
		{
			if (state->snapped_edges[i])
				lwline_free(state->snapped_edges[i]);
		}
		lwfree(state->snapped_edges);
		state->snapped_edges = NULL;
	}
	if (state->nearby_edges)
	{
		lwfree(state->nearby_edges);
		state->nearby_edges = NULL;
	}
	if (state->nearby)
	{
		lwfree(state->nearby);
		state->nearby = NULL;
	}
	if (state->prepass_edges)
	{
		lwfree(state->prepass_edges);
		state->prepass_edges = NULL;
	}
	if (state->nodes)
	{
		_lwt_release_nodes(state->nodes, state->numnodes);
		state->nodes = NULL;
		state->numnodes = 0;
	}
	if (state->edges)
	{
		_lwt_release_edges(state->edges, state->numedges);
		state->edges = NULL;
		state->numedges = 0;
	}
	if (noded)
		lwgeom_free(noded);
}

static int
_lwt_PreserveSnappedEdgeZ(const LWLINE *edgeline, LWLINE *snappedline)
{
	uint32_t old_last = edgeline->points->npoints - 1;
	uint32_t new_last = snappedline->points->npoints - 1;
	uint32_t end_pairs[2][2] = {{0, 0}, {old_last, new_last}};

	for (uint32_t k = 0; k < 2; k++)
	{
		POINT4D before, after;
		POINT2D before2d, after2d;

		getPoint4d_p(edgeline->points, end_pairs[k][0], &before);
		getPoint4d_p(snappedline->points, end_pairs[k][1], &after);
		before2d.x = before.x;
		before2d.y = before.y;
		after2d.x = after.x;
		after2d.y = after.y;
		if (!P2D_SAME_STRICT(&before2d, &after2d))
			return 0;

		if (isnan(after.z))
		{
			after.z = before.z;
			ptarray_set_point4d(snappedline->points, end_pairs[k][1], &after);
		}
		else if (after.z != before.z && !(isnan(before.z) && isnan(after.z)))
		{
			return 0;
		}
	}

	for (uint32_t i = 1; i < new_last; i++)
	{
		POINT4D pt;

		getPoint4d_p(snappedline->points, i, &pt);
		if (isnan(pt.z))
		{
			POINT2D q = {pt.x, pt.y};
			double dist;
			int seg = ptarray_closest_segment_2d(edgeline->points, &q, &dist);

			if (seg < 0 || (uint32_t)seg + 1 >= edgeline->points->npoints)
			{
				pt.z = 0.0;
			}
			else
			{
				POINT4D seg_a, seg_b, proj;
				POINT4D rp = {pt.x, pt.y, 0.0, 0.0};

				getPoint4d_p(edgeline->points, (uint32_t)seg, &seg_a);
				getPoint4d_p(edgeline->points, (uint32_t)seg + 1, &seg_b);
				closest_point_on_segment(&rp, &seg_a, &seg_b, &proj);
				pt.z = isfinite(proj.z) ? proj.z : 0.0;
			}
			ptarray_set_point4d(snappedline->points, i, &pt);
		}
	}

	return 1;
}

static int
_lwt_CompareIsoEdgePtrById(const void *a, const void *b)
{
	const LWT_ISO_EDGE *ea = *(const LWT_ISO_EDGE * const *)a;
	const LWT_ISO_EDGE *eb = *(const LWT_ISO_EDGE * const *)b;

	if (ea->edge_id < eb->edge_id)
		return -1;
	if (ea->edge_id > eb->edge_id)
		return 1;
	return 0;
}

static int
_lwt_CanStageSnappedEdge(LWT_TOPOLOGY *topo,
			 const LWT_ISO_EDGE *edgeinfo,
			 LWLINE *edgeline,
			 LWLINE *snappedline,
			 LWLINE **staged_edges,
			 int staged_count)
{
	LWT_ELEMID edge_id = edgeinfo->edge_id;
	const GBOX *snappedbox;
	POINT2D before, after;
	int res;

	getPoint2d_p(edgeline->points, 0, &before);
	getPoint2d_p(snappedline->points, 0, &after);
	if (!P2D_SAME_STRICT(&before, &after))
		return 0;

	getPoint2d_p(edgeline->points, edgeline->points->npoints - 1, &before);
	getPoint2d_p(snappedline->points, snappedline->points->npoints - 1, &after);
	if (!P2D_SAME_STRICT(&before, &after))
		return 0;

	if (!lwgeom_is_simple(lwline_as_lwgeom(snappedline)))
		return 0;

	/* Avoid staging snaps that lwt_ChangeEdgeGeom would reject. */
	res = _lwt_EdgeMoveWillHitNode(topo, edge_id, edgeinfo->start_node, edgeinfo->end_node, edgeline, snappedline);
	if (res != 0)
		return res < 0 ? -1 : 0;

	res = _lwt_FindCrossingEdge(topo, snappedline, edge_id, NULL, NULL, 0);
	if (res != 0)
		return res < 0 ? -1 : 0;

	snappedbox = lwgeom_get_bbox(lwline_as_lwgeom(snappedline));
	for (int ej = 0; ej < staged_count; ej++)
	{
		const GBOX *stagedbox;
		if (!staged_edges[ej])
			continue;
		stagedbox = lwgeom_get_bbox(lwline_as_lwgeom(staged_edges[ej]));
		if (snappedbox && stagedbox && !gbox_overlaps_2d(snappedbox, stagedbox))
			continue;
		if (lwt_LineHaveNonBoundary2DIntersection(staged_edges[ej], snappedline))
			return 0;
	}

	res = _lwt_EdgeMoveWillHitStagedEdges(edgeline, snappedline, staged_edges, staged_count);
	if (res != 0)
		return res < 0 ? -1 : 0;

	res = _lwt_EdgeMoveWillChangeAdjacentEdges(topo,
						   edge_id,
						   edgeinfo->start_node,
						   edgeinfo->end_node,
						   edgeinfo->face_left,
						   edgeinfo->face_right,
						   edgeline,
						   snappedline);
	if (res != 0)
		return res < 0 ? -1 : 0;

	return 1;
}

/*
 * Both endpoints of every fetched edge are connected. Index them once
 * so we do not ask the backend about each node in the input envelope.
 * A miss is inconclusive: an edge in an invalid topology may reference
 * a node outside the edge's own bounding box.
 */
static LWT_ELEMID *
_lwt_IndexEdgeEndpoints(const LWT_ISO_EDGE *edges, uint64_t count, uint32_t *capacity)
{
	uint32_t cap = 1;
	LWT_ELEMID *slots;

	if (!count)
		return NULL;
	/* Two IDs per edge, at most half full. If the cache would exceed
	 * the allocation limit, use the backend for all candidate nodes. */
	while (cap / 4 < count)
	{
		if (cap > LW_MAX_ALLOC_SIZE / (2 * sizeof(LWT_ELEMID)))
			return NULL;
		cap *= 2;
	}
	slots = lwalloc0(cap * sizeof(LWT_ELEMID));
	for (uint64_t i = 0; i < count; ++i)
	{
		LWT_ELEMID start = edges[i].start_node, end = edges[i].end_node;
		slots[_lwt_NodeIdSlot(slots, cap, start)] = start;
		slots[_lwt_NodeIdSlot(slots, cap, end)] = end;
	}
	*capacity = cap;
	return slots;
}

static LWT_ELEMID *
_lwt_AddLine(LWT_TOPOLOGY *topo,
	     LWLINE *line,
	     double tol,
	     int *nedges,
	     int handleFaceSplit,
	     int maxNewEdges,
	     bool automatic,
	     bool snapExistingEdges)
{
	LWGEOM *geomsbuf[1];
	LWGEOM **geoms;
	uint32_t ngeoms;
	LWGEOM *noded, *tmp;
	LWCOLLECTION *col;
	LWT_ELEMID *ids;
	LWT_ADDLINE_NEARBY_STATE state = {0};
	uint64_t num;
	int num_new_edges = 0;
	uint64_t i;
	GBOX qbox;
	int input_was_closed = 0;
	double inputTol = tol;
	bool input_tol_was_zero = (tol == 0.0);
	POINT4D originalStartPoint;

	if (lwline_is_empty(line))
	{
		*nedges = 0;
		return NULL;
	}

	if (lwline_is_closed(line))
	{
		input_was_closed = 1;
		getPoint4d_p(line->points, 0, &originalStartPoint);
		LWDEBUGF(
		    1, "Input line is closed, original point is %g,%g", originalStartPoint.x, originalStartPoint.y);
	}

	*nedges = -1; /* error condition, by default */

	/* Get tolerance, if 0 was given */
	if (tol == -1)
		tol = _LWT_MINTOLERANCE(topo, (LWGEOM *)line);
	LWDEBUGF(1, "Working tolerance:%.15g", tol);
	LWDEBUGF(1, "Input line has srid=%d", line->srid);

	/* Remove consecutive vertices below given tolerance upfront */
	if (tol)
	{
		{
			LWLINE *clean = lwgeom_as_lwline(lwline_remove_repeated_points(line, tol));
			tmp = lwline_as_lwgeom(clean); /* NOTE: might collapse to non-simple */
			LWDEBUGG(1, tmp, "Repeated-point removed");
		}
	}
	else
		tmp = (LWGEOM *)line;

	/* 1. Self-node */
	noded = lwgeom_node((LWGEOM *)tmp);
	if (tmp != (LWGEOM *)line)
		lwgeom_free(tmp);
	if (!noded)
		return NULL; /* should have called lwerror already */
	LWDEBUGG(1, noded, "Noded");

	/*
	 * Inserting a start just off an edge can bend that edge into the line.
	 * Repair it before overlay so noding sees the resulting intersection.
	 * Leave exact intersections and isolated starts to the overlay.
	 */
	if (!lwgeom_is_empty(noded))
	{
		LWPOINT *start = lwline_get_lwpoint(line, 0);
		const POINT2D *point = getPoint2d_cp(line->points, 0);
		double edgeTol = _lwt_AddLineEndpointRepairTol(point, point, 0.0, input_tol_was_zero);
		double nodeTol = input_tol_was_zero ? 0.0 : edgeTol;
		/* _lwt_AddPoint initializes its output counter; preserve earlier splits. */
		int startSplitEdges = 0;
		LWT_ELEMID id =
		    _lwt_AddPoint(topo, start, nodeTol, edgeTol, handleFaceSplit, true, false, NULL, &startSplitEdges);
		lwpoint_free(start);
		if (id < 0)
		{
			lwgeom_free(noded);
			return NULL;
		}
		num_new_edges += startSplitEdges;
	}

	qbox = *lwgeom_get_bbox(lwline_as_lwgeom(line));
	LWDEBUGF(1, "Line BOX is %.15g %.15g, %.15g %.15g", qbox.xmin, qbox.ymin, qbox.xmax, qbox.ymax);
	gbox_expand(&qbox, tol);
	LWDEBUGF(1, "BOX expanded by %g is %.15g %.15g, %.15g %.15g", tol, qbox.xmin, qbox.ymin, qbox.xmax, qbox.ymax);

	int nearbyindex = 0;
	int nearbycount = 0;
	int prepass_count = 0;

	/* 2.0. Find edges falling within tol distance */
	state.edges = lwt_be_getEdgeWithinBox2D(topo, &qbox, &state.numedges, LWT_COL_EDGE_ALL, 0);
	if (state.numedges == UINT64_MAX)
	{
		lwgeom_free(noded);
		PGTOPO_BE_ERROR();
		return NULL;
	}

	/* Prepare nearby edges once for both the pre-pass and the later overlay.
	 * Bbox overlap alone is not enough: on a long input line it can otherwise
	 * make every input vertex scan every segment of unrelated edges. */
	if (state.numedges)
	{
		GEOSGeometry *noded_g = LWGEOM2GEOS(noded, 0);
		state.nearby = lwalloc(state.numedges * sizeof(LWGEOM *));
		if (snapExistingEdges)
			state.nearby_edges = lwalloc(state.numedges * sizeof(LWT_ISO_EDGE *));
		else
			state.prepass_edges = lwalloc(state.numedges * sizeof(LWGEOM *));
		for (uint64_t edge_index = 0; edge_index < state.numedges; edge_index++)
		{
			LW_ON_INTERRUPT({
				_lwt_release_indexed_distance_inputs(noded_g, NULL);
				_lwt_CleanupAddLineState(&state, noded);
				return NULL;
			});
			LWGEOM *edge_geom = lwline_as_lwgeom(state.edges[edge_index].geom);
			double distance;
			int equal = 0;
			if (0 == _lwt_indexed_distance_to_line(edge_geom, noded_g, &distance, &equal))
			{
				_lwt_release_indexed_distance_inputs(noded_g, NULL);
				_lwt_CleanupAddLineState(&state, noded);
				lwerror("GEOSDistanceIndexed error: %s", lwgeom_geos_errmsg);
				return NULL;
			}
			if (distance == 0.0 || distance < tol)
			{
				if (state.nearby_edges)
					state.nearby_edges[nearbyindex] = &(state.edges[edge_index]);
				state.nearby[nearbyindex++] = edge_geom;
			}
			/* A coincident edge needs no pre-split. A zero whole-line
			 * distance still qualifies when only part of the lines overlap. */
			if (state.prepass_edges &&
			    ((distance == 0.0 && equal == 0) || (distance > 0.0 && distance < tol)))
				state.prepass_edges[prepass_count++] = edge_geom;
		}
		_lwt_release_indexed_distance_inputs(noded_g, NULL);
		state.nearbyedgecount = nearbyindex;
	}
	if (!snapExistingEdges && tol > 0 && prepass_count > 0)
	{
		uint64_t index_size = 0;
		uint64_t index_offset = 0;
		GEOSSTRtree *segment_tree = GEOSSTRtree_create_r(lwgeom_geos_context(), 10);
		LWT_SNAP_INDEX_ITEM *index_items;
		GEOSGeometry **index_envelopes;
		for (int edge_index = 0; edge_index < prepass_count; edge_index++)
		{
			const POINTARRAY *points = lwgeom_as_lwline(state.prepass_edges[edge_index])->points;
			index_size += 2 * points->npoints - 1;
		}
		index_items = lwalloc(index_size * sizeof(LWT_SNAP_INDEX_ITEM));
		index_envelopes = lwalloc(index_size * sizeof(GEOSGeometry *));
		for (int edge_index = 0; edge_index < prepass_count; edge_index++)
		{
			const POINTARRAY *points = lwgeom_as_lwline(state.prepass_edges[edge_index])->points;
			for (uint32_t point_index = 0; point_index < points->npoints; point_index++)
			{
				LWT_SNAP_INDEX_ITEM *item = &index_items[index_offset];
				getPoint2d_p(points, point_index, &item->a);
				item->b = item->a;
				item->is_vertex = true;
				item->edge_index = edge_index;
				index_envelopes[index_offset] = make_geos_point(item->a.x, item->a.y);
				GEOSSTRtree_insert_r(
				    lwgeom_geos_context(), segment_tree, index_envelopes[index_offset], item);
				index_offset++;
				if (point_index + 1 < points->npoints)
				{
					item = &index_items[index_offset];
					item->a = *getPoint2d_cp(points, point_index);
					item->b = *getPoint2d_cp(points, point_index + 1);
					item->is_vertex = false;
					item->edge_index = edge_index;
					index_envelopes[index_offset] =
					    make_geos_segment(item->a.x, item->a.y, item->b.x, item->b.y);
					GEOSSTRtree_insert_r(
					    lwgeom_geos_context(), segment_tree, index_envelopes[index_offset], item);
					index_offset++;
				}
			}
		}
		bool *near_segments = lwalloc0(prepass_count * sizeof(bool));
		bool *exact_hits = lwalloc0(prepass_count * sizeof(bool));
		LWCOLLECTION *parts = lwgeom_as_lwcollection(noded);
		uint32_t nparts = parts ? parts->ngeoms : 1;
		LWPOINT **repair_vertices = NULL;
		size_t repair_count = 0;
		size_t repair_capacity = 0;
		for (uint32_t part = 0; part < nparts; part++)
		{
			LWGEOM *part_geom = parts ? parts->geoms[part] : noded;
			LWLINE *candidate_line = lwgeom_as_lwline(part_geom);
			if (!candidate_line)
				continue;
			for (uint32_t vertex_index = 1; vertex_index + 1 < candidate_line->points->npoints;
			     vertex_index++)
			{
				LWPOINT *vertex = lwline_get_lwpoint(candidate_line, vertex_index);
				const POINT2D *point = getPoint2d_cp(vertex->point, 0);
				memset(near_segments, 0, prepass_count * sizeof(bool));
				memset(exact_hits, 0, prepass_count * sizeof(bool));
				LWT_SNAP_INDEX_QUERY query = {
				    {point->x, point->y}, tol * tol, false, near_segments, exact_hits};
				GEOSGeometry *query_envelope =
				    make_geos_segment(point->x - tol, point->y - tol, point->x + tol, point->y + tol);
				GEOSSTRtree_query_r(lwgeom_geos_context(),
						    segment_tree,
						    query_envelope,
						    _lwt_snap_index_query_callback,
						    &query);
				GEOSGeom_destroy_r(lwgeom_geos_context(), query_envelope);
				/* Existing vertices have priority over edge interiors in the
				 * normal snap; exact hits are left to overlay. */
				int near_edge = 0;
				for (int edge_index = 0; edge_index < prepass_count && !near_edge; edge_index++)
					near_edge = near_segments[edge_index] && !exact_hits[edge_index];
				near_edge &= !query.near_vertex;
				if (!near_edge)
				{
					lwpoint_free(vertex);
					continue;
				}
				if (repair_count == repair_capacity)
				{
					repair_capacity = repair_capacity ? repair_capacity * 2 : 8;
					if (repair_vertices)
						repair_vertices = lwrealloc(repair_vertices,
									    repair_capacity * sizeof(*repair_vertices));
					else
						repair_vertices = lwalloc(repair_capacity * sizeof(*repair_vertices));
				}
				repair_vertices[repair_count++] = vertex;
			}
		}
		lwfree(near_segments);
		lwfree(exact_hits);
		GEOSSTRtree_destroy_r(lwgeom_geos_context(), segment_tree);
		for (uint64_t index = 0; index < index_size; index++)
			GEOSGeom_destroy_r(lwgeom_geos_context(), index_envelopes[index]);
		lwfree(index_envelopes);
		lwfree(index_items);
		/* Repair can fail (for example when primitive writes are refused).
		 * Release the GEOS index before any repair invokes the backend. */
		int changed = 0;
		for (size_t i = 0; i < repair_count; i++)
		{
			int split_edges = 0;
			LWT_ELEMID id = _lwt_AddPoint(
			    topo, repair_vertices[i], tol, tol, handleFaceSplit, true, false, NULL, &split_edges);
			if (id < 0)
			{
				for (; i < repair_count; i++)
					lwpoint_free(repair_vertices[i]);
				lwfree(repair_vertices);
				_lwt_CleanupAddLineState(&state, noded);
				return NULL;
			}
			num_new_edges += split_edges;
			changed |= split_edges > 0;
			lwpoint_free(repair_vertices[i]);
		}
		if (repair_vertices)
			lwfree(repair_vertices);
		if (changed)
		{
			if (state.nearby)
				lwfree(state.nearby);
			state.nearby = NULL;
			nearbyindex = 0;
			state.nearbyedgecount = 0;
			_lwt_release_edges(state.edges, state.numedges);
			state.edges = lwt_be_getEdgeWithinBox2D(topo, &qbox, &state.numedges, LWT_COL_EDGE_ALL, 0);
			if (state.numedges == UINT64_MAX)
			{
				state.edges = NULL;
				state.numedges = 0;
				_lwt_CleanupAddLineState(&state, noded);
				PGTOPO_BE_ERROR();
				return NULL;
			}
		}
	}
	if (state.prepass_edges)
	{
		lwfree(state.prepass_edges);
		state.prepass_edges = NULL;
	}
	LWDEBUGF(1,
		 "Line has %u points, its bbox intersects %" PRIu64 " edges bboxes",
		 line->points->npoints,
		 state.numedges);
	if (!state.nearby && state.numedges)
	{
		GEOSGeometry *noded_g = LWGEOM2GEOS(noded, 0);
		state.nearby = lwalloc(state.numedges * sizeof(LWGEOM *));
		for (i = 0; i < state.numedges; ++i)
		{
			LW_ON_INTERRUPT({
				_lwt_release_indexed_distance_inputs(noded_g, NULL);
				_lwt_CleanupAddLineState(&state, noded);
				return NULL;
			});
			LWGEOM *edge_geom = lwline_as_lwgeom(state.edges[i].geom);
			double distance;
			if (0 == _lwt_indexed_distance_to_line(edge_geom, noded_g, &distance, NULL))
			{
				_lwt_release_indexed_distance_inputs(noded_g, NULL);
				_lwt_CleanupAddLineState(&state, noded);
				lwerror("GEOSDistanceIndexed error: %s", lwgeom_geos_errmsg);
				return NULL;
			}
			if (distance == 0.0 || distance < tol)
				state.nearby[nearbyindex++] = edge_geom;
		}
		_lwt_release_indexed_distance_inputs(noded_g, NULL);
		state.nearbyedgecount = nearbyindex;
	}
	/* 2.1. Find isolated nodes falling within tol distance
	 *
	 * TODO: add backend-interface support for only getting isolated nodes
	 */
	state.nodes = lwt_be_getNodeWithinBox2D(topo, &qbox, &state.numnodes, LWT_COL_NODE_ALL, 0);
	if (state.numnodes == UINT64_MAX)
	{
		state.nodes = NULL;
		state.numnodes = 0;
		_lwt_CleanupAddLineState(&state, noded);
		PGTOPO_BE_ERROR();
		return NULL;
	}
	LWDEBUGF(1, "Line bbox intersects %" PRIu64 " nodes bboxes", state.numnodes);
	if (state.numnodes)
	{
		{
			/* collect those whose distance from us is < tol */
			nearbycount = state.nearbyedgecount + state.numnodes;
			state.nearby = state.nearby ? lwrealloc(state.nearby, nearbycount * sizeof(LWGEOM *))
						    : lwalloc(nearbycount * sizeof(LWGEOM *));
			int nn = 0;
			uint32_t capacity = 0;
			LWT_ELEMID *connected = _lwt_IndexEdgeEndpoints(state.edges, state.numedges, &capacity);
			for (i = 0; i < state.numnodes; ++i)
			{
				LWT_ISO_NODE *n = &(state.nodes[i]);
				if (n->containing_face == -1 && connected &&
				    connected[_lwt_NodeIdSlot(connected, capacity, n->node_id)])
					continue;
				LWGEOM *g = lwpoint_as_lwgeom(n->geom);
				double dist = lwgeom_mindistance2d(g, noded);
				/* must be closer than tolerated, unless distance is zero */
				if (dist && dist >= tol)
				{
					LWDEBUGF(1,
						 "Node %" LWTFMT_ELEMID " is %g units away, we tolerate only %g",
						 n->node_id,
						 dist,
						 tol);
					continue;
				}
				if (n->containing_face == -1)
				{
					/* AddNode can leave containing_face NULL even for an
					 * isolated node. Check incidence before skipping it. */
					uint64_t nedges = 1;
					LWT_ISO_EDGE *incident =
					    lwt_be_getEdgeByNode(topo, &n->node_id, &nedges, LWT_COL_EDGE_EDGE_ID);
					if (nedges == UINT64_MAX)
					{
						if (connected)
							lwfree(connected);
						_lwt_CleanupAddLineState(&state, noded);
						PGTOPO_BE_ERROR();
						return NULL;
					}
					if (incident)
						lwfree(incident);
					if (nedges)
						continue;
				}
				state.nearby[nearbyindex++] = g;
				nn = nn + 1;
			}
			if (connected)
				lwfree(connected);
			LWDEBUGF(1, "Found %d isolated nodes closer than tolerance (%g)", nn, tol);
		}
	}
	int nearbynodecount = nearbyindex - state.nearbyedgecount;
	nearbycount = nearbyindex;

	LWDEBUGF(1, "Number of nearby elements is %d", nearbycount);

	/* Keep nearby edges deterministic across physical scan orders */
	if (snapExistingEdges && state.nearbyedgecount > 1)
	{
		qsort(state.nearby_edges,
		      (size_t)state.nearbyedgecount,
		      sizeof(LWT_ISO_EDGE *),
		      _lwt_CompareIsoEdgePtrById);
		for (int ei = 0; ei < state.nearbyedgecount; ei++)
			state.nearby[ei] = lwline_as_lwgeom(state.nearby_edges[ei]->geom);
	}

	/* 2.1b. Optionally snap existing nearby edges to incoming line vertices */
	if (snapExistingEdges && state.nearbyedgecount && !lwgeom_is_empty(noded))
	{
		LWDEBUG(1, "Snapping intersecting edges to incoming line vertices");
		state.snapped_edges = lwalloc0(state.nearbyedgecount * sizeof(LWLINE *));
		for (int ei = 0; ei < state.nearbyedgecount; ei++)
		{
			LWGEOM *edge = state.nearby[ei];
			LWLINE *edgeline = lwgeom_as_lwline(edge);
			LWT_ISO_EDGE *edgeinfo = state.nearby_edges[ei];
			LWT_ELEMID edge_id = edgeinfo->edge_id;
			LWGEOM *snapped;
			LWLINE *snappedline;
			int ok;

			snapped = lwgeom_snap(edge, noded, tol);
			if (!snapped)
			{
				_lwt_CleanupAddLineState(&state, noded);
				lwerror("Snapping edge %" LWTFMT_ELEMID " failed", edge_id);
				return NULL;
			}
			if (!FLAGS_GET_Z(edge->flags) && FLAGS_GET_Z(snapped->flags))
			{
				LWGEOM *snapped2d = lwgeom_force_2d(snapped);
				lwgeom_free(snapped);
				snapped = snapped2d;
			}
			else if (FLAGS_GET_Z(edge->flags) && !FLAGS_GET_Z(snapped->flags))
			{
				LWGEOM *snapped3d = lwgeom_force_3dz(snapped, NAN);
				lwgeom_free(snapped);
				snapped = snapped3d;
			}
			snappedline = lwgeom_as_lwline(snapped);
			if (!snappedline || snappedline->points->npoints < 2)
			{
				lwgeom_free(snapped);
				_lwt_CleanupAddLineState(&state, noded);
				lwerror("Snapping edge %" LWTFMT_ELEMID " produced a non-linestring", edge_id);
				return NULL;
			}

			if (FLAGS_GET_Z(edge->flags) && !_lwt_PreserveSnappedEdgeZ(edgeline, snappedline))
			{
				lwgeom_free(snapped);
				continue;
			}

			if (lwgeom_same(snapped, edge))
			{
				lwgeom_free(snapped);
				continue;
			}

			ok = _lwt_CanStageSnappedEdge(topo, edgeinfo, edgeline, snappedline, state.snapped_edges, ei);
			if (ok <= 0)
			{
				lwgeom_free(snapped);
				if (ok < 0)
				{
					_lwt_CleanupAddLineState(&state, noded);
					return NULL;
				}
				continue;
			}

			state.snapped_edges[ei] = snappedline;
			state.nearby[ei] = lwline_as_lwgeom(snappedline);
		}
	}

	/* 2.2. Snap to nearby elements */
	if (nearbycount)
	{
		{
			LWCOLLECTION *col;
			LWGEOM *elems;

			col = lwcollection_construct(COLLECTIONTYPE, topo->srid, NULL, nearbycount, state.nearby);
			elems = lwcollection_as_lwgeom(col);

			LWDEBUGG(1, elems, "Collected nearby elements");

			tmp = lwgeom_snap(noded, elems, tol);
			lwgeom_free(noded);
			noded = tmp;
			LWDEBUGG(1, noded, "Elements-snapped");

			/* Run after GEOS Snap to avoid dragging projections to endpoints. */
			if (automatic && !snapExistingEdges && tol && state.nearbyedgecount)
				_lwt_snap_line_vertices_to_edges(
				    noded, state.nearby, state.nearbyedgecount, nearbycount, tol);
			if (input_was_closed)
			{
				{
					/* Recompute start point in case it moved */
					LWLINE *scrolled = lwgeom_as_lwline(noded);
					if (scrolled)
					{
						getPoint4d_p(scrolled->points, 0, &originalStartPoint);
						LWDEBUGF(1,
							 "Closed input line start point after snap %g,%g",
							 originalStartPoint.x,
							 originalStartPoint.y);
					}
				}
			}

			/* will not release the geoms array */
			lwcollection_release(col);

			/*
			-- re-node to account for ST_Snap introduced self-intersections
			-- See http://trac.osgeo.org/postgis/ticket/1714
			-- TODO: consider running UnaryUnion once after all noding
			*/
			tmp = lwgeom_unaryunion(noded);
			lwgeom_free(noded);
			noded = tmp;
			LWDEBUGG(1, noded, "Unary-unioned");
		}
	}

	/* 2.3. Node with nearby edges */
	if (state.nearbyedgecount)
	{
		{
			LWDEBUGF(1, "Line intersects %d edges", state.nearbyedgecount);
			tmp = _lwt_node_line_with_edges(noded, state.nearby, state.nearbyedgecount);
			lwgeom_free(noded);
			noded = tmp;
			LWDEBUGG(1, noded, "Exact-noded with nearby edges");

			if (input_was_closed)
			{
				{
					LWLINE *scrolled = lwgeom_as_lwline(noded);
					if (scrolled)
					{
						if (lwline_is_closed(scrolled))
						{
							ptarray_scroll_in_place(scrolled->points, &originalStartPoint);
						}
						else
						{
							LWDEBUGG(1,
								 lwline_as_lwgeom(scrolled),
								 "Closed input became non closed");
						}
					}
					else
					{
						LWDEBUGG(1, noded, "Noded line cannot be scrolled");
					}
				}
			}
		}
	}

	/* 2.4. Split by pre-existing nodes
	 *
	 * Pre-existing nodes are isolated nodes AND endpoints
	 * of intersecting edges
	 */
	int first_endpoint = nearbyindex;
	if (state.nearbyedgecount)
	{
		nearbycount += state.nearbyedgecount * 2; /* make space for endpoints */
		state.nearby = lwrealloc(state.nearby, nearbycount * sizeof(LWGEOM *));
		for (int ei = 0; ei < state.nearbyedgecount; ei++)
		{
			LWLINE *edge = lwgeom_as_lwline(state.nearby[ei]);
			LWPOINT *startNode = lwline_get_lwpoint(edge, 0);
			LWPOINT *endNode = lwline_get_lwpoint(edge, edge->points->npoints - 1);
			/* TODO: only add if within distance to noded AND if not duplicated */
			state.nearby[nearbyindex++] = lwpoint_as_lwgeom(startNode);
			nearbynodecount++;
			state.nearby[nearbyindex++] = lwpoint_as_lwgeom(endNode);
			nearbynodecount++;
		}
	}
	if (nearbynodecount)
	{
		col = lwcollection_construct(
		    MULTIPOINTTYPE, topo->srid, NULL, nearbynodecount, state.nearby + state.nearbyedgecount);
		LWGEOM *inodes = lwcollection_as_lwgeom(col);
		/* TODO: use lwgeom_split of lwgeom_union ... */
		tmp = _lwt_split_by_nodes(noded, inodes);
		lwgeom_free(noded);
		noded = tmp;
		LWDEBUGG(1, noded, "Node-split");
		/* will not release the geoms array */
		lwcollection_release(col);
		/* These points were allocated above. The earlier entries borrow backend geometries. */
		for (int i = first_endpoint; i < nearbyindex; i++)
			lwgeom_free(state.nearby[i]);
	}

	if (state.snapped_edges)
	{
		LW_ON_INTERRUPT({
			_lwt_CleanupAddLineState(&state, noded);
			return NULL;
		});
		for (int ei = 0; ei < state.nearbyedgecount; ei++)
		{
			if (!state.snapped_edges[ei])
				continue;
			if (-1 == lwt_ChangeEdgeGeom(topo, state.nearby_edges[ei]->edge_id, state.snapped_edges[ei]))
			{
				_lwt_CleanupAddLineState(&state, noded);
				lwerror("lwt_ChangeEdgeGeom failed");
				return NULL;
			}
		}
	}

	LWDEBUG(1, "Freeing up nearby elements");

	_lwt_CleanupAddLineState(&state, NULL);

	LWDEBUGG(2, noded, "Finally-noded");

	/* 3. For each (now-noded) segment, insert an edge */
	col = lwgeom_as_lwcollection(noded);
	if (col)
	{
		LWDEBUG(1, "Noded line was a collection");
		geoms = col->geoms;
		ngeoms = col->ngeoms;
	}
	else
	{
		LWDEBUG(1, "Noded line was a single geom");
		geomsbuf[0] = noded;
		geoms = geomsbuf;
		ngeoms = 1;
	}

	LWDEBUGF(1, "Line was split into %d edges", ngeoms);

	/* TODO: refactor to first add all nodes (re-snapping edges if
	 * needed) and then check all edges for existing already
	 * ( so to save a DB scan for each edge to be added )
	 */
	_lwt_NodedEndpoints seen = {0};
	uint64_t ids_cap = ngeoms > 0 ? ngeoms : 1;
	ids = lwalloc(sizeof(LWT_ELEMID) * ids_cap);
	num = 0;
	for (i = 0; i < ngeoms && (maxNewEdges < 0 || num_new_edges <= maxNewEdges); ++i)
	{
		LWT_AddLineEdgeResult res;
		LWGEOM *g = geoms[i];
		g->srid = noded->srid;

#if POSTGIS_DEBUG_LEVEL > 0
		{
			size_t sz;
			char *wkt1 = lwgeom_to_wkt(g, WKT_EXTENDED, 15, &sz);
			LWDEBUGF(1, "Component %" PRIu64 " of split line is: %s", i, wkt1);
			lwfree(wkt1);
		}
#endif

		res = _lwt_AddLineEdge_split(topo,
					     lwgeom_as_lwline(g),
					     tol,
					     line->points,
					     inputTol,
					     &seen,
					     handleFaceSplit,
					     true);
		if (res.edge_id < 0)
		{
			if (res.split_pieces)
				lwcollection_free(res.split_pieces);
			_lwt_NodedEndpointsFree(&seen);
			lwgeom_free(noded);
			lwfree(ids);
			return NULL;
		}

		num_new_edges += res.num_new_edges;

		if (res.split_pieces)
		{
			LWCOLLECTION *scol = res.split_pieces;
			for (uint32_t pi = 0;
			     pi < scol->ngeoms && (maxNewEdges < 0 || num_new_edges <= maxNewEdges);
			     ++pi)
			{
				LWGEOM *pg = scol->geoms[pi];
				LWT_AddLineEdgeResult piece_res;
				pg->srid = noded->srid;
				piece_res = _lwt_AddLineEdge_split(topo,
							      lwgeom_as_lwline(pg),
							      tol,
							      line->points,
							      inputTol,
							      &seen,
							      handleFaceSplit,
							      false);
				if (piece_res.edge_id < 0)
				{
					lwcollection_free(scol);
					_lwt_NodedEndpointsFree(&seen);
					lwgeom_free(noded);
					lwfree(ids);
					return NULL;
				}
				num_new_edges += piece_res.num_new_edges;
				if (!piece_res.edge_id)
					continue;
				if (num == ids_cap)
				{
					ids_cap *= 2;
					ids = lwrealloc(ids, sizeof(LWT_ELEMID) * ids_cap);
				}
				ids[num++] = piece_res.forward ? piece_res.edge_id : -piece_res.edge_id;
			}
			lwcollection_free(scol);
			continue;
		}

		LWDEBUGF(1,
			 "_lwt_AddLineEdge returned %" LWTFMT_ELEMID
			 " (forward ? %d), reported to create %d new edges (total new edges: %d)",
			 res.edge_id,
			 res.forward,
			 res.num_new_edges,
			 num_new_edges);

		if (!res.edge_id)
		{
			LWDEBUGF(1, "Component %" PRIu64 " of split line collapsed", i);
			continue;
		}

		LWDEBUGF(1,
			 "Component %" PRIu64 " of split line is %s edge %" LWTFMT_ELEMID,
			 i,
			 res.forward ? "forward" : "backward",
			 res.edge_id);
		if (num == ids_cap)
		{
			ids_cap *= 2;
			ids = lwrealloc(ids, sizeof(LWT_ELEMID) * ids_cap);
		}
		ids[num++] = res.forward ? res.edge_id : -res.edge_id; /* TODO: skip duplicates */
	}

	LWDEBUGG(2, noded, "Noded before free");
	_lwt_NodedEndpointsFree(&seen);
	lwgeom_free(noded);
	if (maxNewEdges >= 0 && num_new_edges > maxNewEdges)
	{
		lwfree(ids);
		lwerror("Adding line to topology requires creating more edges than the requested limit of %d",
			maxNewEdges);
		return NULL;
	}

	/* TODO: XXX remove duplicated ids if not done before */

	*nedges = num;
	return ids;
}

LWT_ELEMID *
lwt_AddLine(LWT_TOPOLOGY *topo, LWLINE *line, double tol, int *nedges, int max_new_edges)
{ return lwt_AddLineSnapExisting(topo, line, tol, nedges, max_new_edges, tol == -1, false); }

LWT_ELEMID *
lwt_AddLineWithSnap(LWT_TOPOLOGY *topo, LWLINE *line, double tol, int *nedges, int max_new_edges, bool automatic)
{ return lwt_AddLineSnapExisting(topo, line, tol, nedges, max_new_edges, automatic, false); }

LWT_ELEMID *
lwt_AddLineSnapExisting(LWT_TOPOLOGY *topo,
			LWLINE *line,
			double tol,
			int *nedges,
			int max_new_edges,
			bool automatic,
			bool snap_existing_edges)
{ return _lwt_AddLine(topo, line, tol, nedges, 1, max_new_edges, automatic, snap_existing_edges); }

LWT_ELEMID *
lwt_AddLineNoFace(LWT_TOPOLOGY *topo, LWLINE *line, double tol, int *nedges)
{ return _lwt_AddLine(topo, line, tol, nedges, 0, -1, tol == -1, false); }

static void
lwt_LoadPoint(LWT_TOPOLOGY *topo, LWPOINT *point, double tol)
{ lwt_AddPoint(topo, point, tol); }

static void
lwt_LoadLine(LWT_TOPOLOGY *topo, LWLINE *line, double tol, bool automatic)
{
	LWT_ELEMID *ids;
	int nedges;

	/* TODO: avoid allocating edge ids */
	ids = lwt_AddLineWithSnap(topo, line, tol, &nedges, -1, automatic);
	if (nedges > 0)
		lwfree(ids);
}

static void
lwt_LoadPolygon(LWT_TOPOLOGY *topo, const LWPOLY *poly, double tol, bool automatic)
{
	uint32_t i;

	/* Add each ring as an edge */
	for (i = 0; i < poly->nrings; ++i)
	{
		LWLINE *line;
		POINTARRAY *pa;

		/* TODO: avoid the clone here */
		pa = ptarray_clone(poly->rings[i]);
		line = lwline_construct(topo->srid, NULL, pa);
		lwt_LoadLine(topo, line, tol, automatic);
		lwline_free(line);
	}
}

static void
_lwt_ReleaseAddPolygonState(const GEOSPreparedGeometry *ppoly,
			    GEOSGeometry *polyg,
			    LWT_ELEMID *ids,
			    LWT_ISO_FACE *faces,
			    uint64_t nfacesinbox)
{
	if (ppoly)
		GEOSPreparedGeom_destroy_r(lwgeom_geos_context(), ppoly);
	if (polyg)
		GEOSGeom_destroy_r(lwgeom_geos_context(), polyg);
	if (ids)
		lwfree(ids);
	if (faces)
		_lwt_release_faces(faces, nfacesinbox);
}

static int
_lwt_FaceIsCoveredByPreparedPoly(LWT_TOPOLOGY *topo,
				 const GEOSPreparedGeometry *ppoly,
				 const LWT_ISO_FACE *f,
				 char *errbuf,
				 size_t errsz)
{
	LWGEOM *fg;
	GEOSGeometry *fgg, *sp;
	int covers;

	/*
	 * If the input polygon covers the whole face MBR, it necessarily
	 * covers the face itself. This avoids reconstructing full face
	 * geometry for interior faces while preserving the exact fallback
	 * path for boundary, degenerate, and universe faces.
	 */
	if (f->face_id != 0 && f->mbr && isfinite(f->mbr->xmin) && isfinite(f->mbr->xmax) && isfinite(f->mbr->ymin) &&
	    isfinite(f->mbr->ymax) && f->mbr->xmin < f->mbr->xmax && f->mbr->ymin < f->mbr->ymax)
	{
		GEOSGeometry *fenv = GBOX2GEOS(f->mbr);
		if (fenv)
		{
			covers = GEOSPreparedCovers_r(lwgeom_geos_context(), ppoly, fenv);
			GEOSGeom_destroy_r(lwgeom_geos_context(), fenv);
			if (covers == 2)
			{
				snprintf(errbuf, errsz, "PreparedCovers error: %s", lwgeom_geos_errmsg);
				return -1;
			}
			if (covers)
				return 1;
		}
	}

	/* check if a point on this face surface is covered by our polygon */
	fg = lwt_GetFaceGeometry(topo, f->face_id);
	if (!fg)
	{
		snprintf(errbuf, errsz, "Could not get geometry of face %" LWTFMT_ELEMID, f->face_id);
		return -1;
	}
	fgg = LWGEOM2GEOS(fg, 0);
	lwgeom_free(fg);
	if (!fgg)
	{
		snprintf(errbuf, errsz, "Could not convert edge geometry to GEOS: %s", lwgeom_geos_errmsg);
		return -1;
	}
	sp = GEOSPointOnSurface_r(lwgeom_geos_context(), fgg);
	GEOSGeom_destroy_r(lwgeom_geos_context(), fgg);
	if (!sp)
	{
		snprintf(errbuf, errsz, "Could not find point on face surface: %s", lwgeom_geos_errmsg);
		return -1;
	}
	covers = GEOSPreparedCovers_r(lwgeom_geos_context(), ppoly, sp);
	GEOSGeom_destroy_r(lwgeom_geos_context(), sp);
	if (covers == 2)
	{
		snprintf(errbuf, errsz, "PreparedCovers error: %s", lwgeom_geos_errmsg);
		return -1;
	}
	return covers != 0;
}

LWT_ELEMID *
_lwt_FindFacesCoveredByPolygon(LWT_TOPOLOGY *topo, const LWPOLY *poly, double tol, int *nfaces)
{
	int num;
	LWT_ISO_FACE *faces;
	uint64_t nfacesinbox;
	uint64_t j;
	LWT_ELEMID *ids = NULL;
	const GBOX *polybox;
	GBOX qbox;
	const GEOSPreparedGeometry *ppoly;
	GEOSGeometry *polyg;

	*nfaces = -1;
	polybox = lwgeom_get_bbox(lwpoly_as_lwgeom(poly));
	if (!polybox)
	{
		*nfaces = 0;
		return NULL;
	}

	qbox = *polybox;
	gbox_expand(&qbox, tol);
	faces = lwt_be_getFaceWithinBox2D(topo, &qbox, &nfacesinbox, LWT_COL_FACE_ALL, 0);
	if (nfacesinbox == UINT64_MAX)
	{
		PGTOPO_BE_ERROR();
		return NULL;
	}

	if (!nfacesinbox)
	{
		*nfaces = 0;
		return NULL;
	}

	lwgeom_geos_init(lwnotice);
	polyg = LWGEOM2GEOS(lwpoly_as_lwgeom(poly), 0);
	if (!polyg)
	{
		_lwt_ReleaseAddPolygonState(NULL, NULL, NULL, faces, nfacesinbox);
		lwerror("Could not convert poly geometry to GEOS: %s", lwgeom_geos_errmsg);
		return NULL;
	}
	ppoly = GEOSPrepare_r(lwgeom_geos_context(), polyg);
	if (!ppoly)
	{
		_lwt_ReleaseAddPolygonState(NULL, polyg, NULL, faces, nfacesinbox);
		lwerror("Could not prepare poly geometry in GEOS: %s", lwgeom_geos_errmsg);
		return NULL;
	}
	ids = lwalloc(sizeof(LWT_ELEMID) * nfacesinbox);
	num = 0;
	for (j = 0; j < nfacesinbox; ++j)
	{
		char errbuf[512];
		int covered = _lwt_FaceIsCoveredByPreparedPoly(topo, ppoly, &(faces[j]), errbuf, sizeof(errbuf));
		if (covered < 0)
		{
			_lwt_ReleaseAddPolygonState(ppoly, polyg, ids, faces, nfacesinbox);
			lwerror("%s", errbuf);
			return NULL;
		}
		if (covered)
		{
			/* TODO: avoid duplicates ? */
			ids[num++] = faces[j].face_id;
		}
	}
	if (!num)
	{
		lwfree(ids);
		ids = NULL;
	}
	_lwt_ReleaseAddPolygonState(ppoly, polyg, NULL, faces, nfacesinbox);

	/* possibly 0 if no face's surface point was found
	 * to be covered by input polygon */
	*nfaces = num;

	return ids;
}

LWT_ELEMID *
lwt_AddPolygon(LWT_TOPOLOGY *topo, LWPOLY *poly, double tol, int *nfaces)
{ return lwt_AddPolygonWithSnap(topo, poly, tol, nfaces, tol == -1); }

LWT_ELEMID *
lwt_AddPolygonWithSnap(LWT_TOPOLOGY *topo, LWPOLY *poly, double tol, int *nfaces, bool automatic)
{
	*nfaces = -1; /* error condition, by default */

	/* Nothing to add, in an empty polygon */
	if (lwpoly_is_empty(poly))
	{
		*nfaces = 0;
		return NULL;
	}

	/* Get tolerance, if 0 was given */
	if (tol == -1)
		tol = _LWT_MINTOLERANCE(topo, (LWGEOM *)poly);
	LWDEBUGF(1, "Working tolerance:%.15g", tol);

	lwt_LoadPolygon(topo, poly, tol, automatic);

	/*
	-- Find faces covered by input polygon
	-- NOTE: potential snapping changed polygon edges
	*/
	return _lwt_FindFacesCoveredByPolygon(topo, poly, tol, nfaces);
}

static int
_lwt_dot_sign_exact(const POINT2D *a, const POINT2D *b, const POINT2D *c)
{
	mpq_t ax, ay, bx, by, cx, cy, ux, uy, vx, vy, t1, t2;
	int sgn;

	if (!isfinite(a->x) || !isfinite(a->y) || !isfinite(b->x) || !isfinite(b->y) || !isfinite(c->x) ||
	    !isfinite(c->y))
	{
		lwerror("Non-finite coordinate in _lwt_dot_sign_exact");
		return 0;
	}

	mpq_init(ax);
	mpq_init(ay);
	mpq_init(bx);
	mpq_init(by);
	mpq_init(cx);
	mpq_init(cy);
	mpq_init(ux);
	mpq_init(uy);
	mpq_init(vx);
	mpq_init(vy);
	mpq_init(t1);
	mpq_init(t2);

	mpq_set_d(ax, a->x);
	mpq_set_d(ay, a->y);
	mpq_set_d(bx, b->x);
	mpq_set_d(by, b->y);
	mpq_set_d(cx, c->x);
	mpq_set_d(cy, c->y);

	mpq_sub(ux, ax, bx);
	mpq_sub(uy, ay, by);
	mpq_sub(vx, cx, bx);
	mpq_sub(vy, cy, by);

	mpq_mul(t1, ux, vx);
	mpq_mul(t2, uy, vy);
	mpq_add(t1, t1, t2);
	sgn = mpq_sgn(t1);

	mpq_clear(ax);
	mpq_clear(ay);
	mpq_clear(bx);
	mpq_clear(by);
	mpq_clear(cx);
	mpq_clear(cy);
	mpq_clear(ux);
	mpq_clear(uy);
	mpq_clear(vx);
	mpq_clear(vy);
	mpq_clear(t1);
	mpq_clear(t2);

	return sgn;
}

/**
 * Exact sign (-1, 0, 1) of the 2D dot product (a - b) . (c - b).
 */
static int
_lwt_dot_sign_robust(const POINT2D *a, const POINT2D *b, const POINT2D *c)
{
	double ux, uy, vx, vy, tx, ty, dot, errbound;

	ux = a->x - b->x;
	uy = a->y - b->y;
	vx = c->x - b->x;
	vy = c->y - b->y;

	tx = ux * vx;
	ty = uy * vy;
	dot = tx + ty;

	if (!isfinite(dot) || !isfinite(tx) || !isfinite(ty) || (ux != 0.0 && vx != 0.0 && fabs(tx) < DBL_MIN) ||
	    (uy != 0.0 && vy != 0.0 && fabs(ty) < DBL_MIN))
		return _lwt_dot_sign_exact(a, b, c);

	if (tx >= 0.0 && ty >= 0.0)
		return dot > 0.0 ? 1 : 0;
	if (tx <= 0.0 && ty <= 0.0)
		return dot < 0.0 ? -1 : 0;

	errbound = 2.0 * LWT_ORIENT2D_ERRBOUND * (fabs(tx) + fabs(ty));
	if (errbound >= DBL_MIN && (dot > errbound || -dot > errbound))
		return SIGNUM(dot);

	return _lwt_dot_sign_exact(a, b, c);
}

typedef struct
{
	int initialized;
	mpq_t cx, cy, ax, ay, bx, by;
	mpq_t ba_x, ba_y, ca_x, ca_y;
	mpq_t ab_len_sqr, dot, cross, num;
	mpq_t best_q, cand_q;
} LWT_SEG_DIST_MPQ_WS;

static uint64_t _lwt_segment_dist_mpq_calls = 0;

uint64_t
_lwt_get_segment_dist_mpq_calls(void)
{
	return _lwt_segment_dist_mpq_calls;
}

void
_lwt_reset_segment_dist_mpq_calls(void)
{
	_lwt_segment_dist_mpq_calls = 0;
}

static void
_lwt_seg_dist_mpq_ws_init(LWT_SEG_DIST_MPQ_WS *ws)
{
	if (ws->initialized)
		return;
	mpq_init(ws->cx);
	mpq_init(ws->cy);
	mpq_init(ws->ax);
	mpq_init(ws->ay);
	mpq_init(ws->bx);
	mpq_init(ws->by);
	mpq_init(ws->ba_x);
	mpq_init(ws->ba_y);
	mpq_init(ws->ca_x);
	mpq_init(ws->ca_y);
	mpq_init(ws->ab_len_sqr);
	mpq_init(ws->dot);
	mpq_init(ws->cross);
	mpq_init(ws->num);
	mpq_init(ws->best_q);
	mpq_init(ws->cand_q);
	ws->initialized = 1;
}

static void
_lwt_seg_dist_mpq_ws_clear(LWT_SEG_DIST_MPQ_WS *ws)
{
	if (!ws->initialized)
		return;
	mpq_clear(ws->cx);
	mpq_clear(ws->cy);
	mpq_clear(ws->ax);
	mpq_clear(ws->ay);
	mpq_clear(ws->bx);
	mpq_clear(ws->by);
	mpq_clear(ws->ba_x);
	mpq_clear(ws->ba_y);
	mpq_clear(ws->ca_x);
	mpq_clear(ws->ca_y);
	mpq_clear(ws->ab_len_sqr);
	mpq_clear(ws->dot);
	mpq_clear(ws->cross);
	mpq_clear(ws->num);
	mpq_clear(ws->best_q);
	mpq_clear(ws->cand_q);
	ws->initialized = 0;
}

static void
_lwt_segment_dist_sqr_mpq_ws(LWT_SEG_DIST_MPQ_WS *ws,
			     const POINT2D *c,
			     const POINT2D *a,
			     const POINT2D *b,
			     mpq_t out)
{
	if (!isfinite(c->x) || !isfinite(c->y) || !isfinite(a->x) || !isfinite(a->y) || !isfinite(b->x) ||
	    !isfinite(b->y))
	{
		lwerror("Non-finite coordinate in _lwt_segment_dist_sqr_mpq");
		return;
	}

	_lwt_seg_dist_mpq_ws_init(ws);
	_lwt_segment_dist_mpq_calls++;

	mpq_set_d(ws->cx, c->x);
	mpq_set_d(ws->cy, c->y);
	mpq_set_d(ws->ax, a->x);
	mpq_set_d(ws->ay, a->y);
	mpq_set_d(ws->bx, b->x);
	mpq_set_d(ws->by, b->y);

	mpq_sub(ws->ba_x, ws->bx, ws->ax);
	mpq_sub(ws->ba_y, ws->by, ws->ay);
	mpq_mul(ws->num, ws->ba_x, ws->ba_x);
	mpq_mul(ws->ab_len_sqr, ws->ba_y, ws->ba_y);
	mpq_add(ws->ab_len_sqr, ws->ab_len_sqr, ws->num);

	mpq_sub(ws->ca_x, ws->cx, ws->ax);
	mpq_sub(ws->ca_y, ws->cy, ws->ay);

	mpq_mul(ws->dot, ws->ca_x, ws->ba_x);
	mpq_mul(ws->num, ws->ca_y, ws->ba_y);
	mpq_add(ws->dot, ws->dot, ws->num);

	if (mpq_sgn(ws->ab_len_sqr) == 0 || mpq_sgn(ws->dot) <= 0)
	{
		mpq_mul(out, ws->ca_x, ws->ca_x);
		mpq_mul(ws->num, ws->ca_y, ws->ca_y);
		mpq_add(out, out, ws->num);
	}
	else if (mpq_cmp(ws->dot, ws->ab_len_sqr) >= 0)
	{
		mpq_sub(ws->ca_x, ws->cx, ws->bx);
		mpq_sub(ws->ca_y, ws->cy, ws->by);
		mpq_mul(out, ws->ca_x, ws->ca_x);
		mpq_mul(ws->num, ws->ca_y, ws->ca_y);
		mpq_add(out, out, ws->num);
	}
	else
	{
		mpq_mul(ws->cross, ws->ca_x, ws->ba_y);
		mpq_mul(ws->num, ws->ca_y, ws->ba_x);
		mpq_sub(ws->cross, ws->cross, ws->num);
		mpq_mul(out, ws->cross, ws->cross);
		mpq_div(out, out, ws->ab_len_sqr);
	}
}

static void
_lwt_pt_dist_sqr_bounds(const POINT2D *c, const POINT2D *a, double *lo_out, double *hi_out)
{
	double dx = c->x - a->x;
	double dy = c->y - a->y;
	double tx, ty, d2;

	if (dx == 0.0 && dy == 0.0)
	{
		*lo_out = 0.0;
		*hi_out = 0.0;
		return;
	}

	tx = dx * dx;
	ty = dy * dy;
	d2 = tx + ty;
	if (!isfinite(d2) || !isfinite(tx) || !isfinite(ty) || (dx != 0.0 && tx < DBL_MIN / DBL_EPSILON) ||
	    (dy != 0.0 && ty < DBL_MIN / DBL_EPSILON))
	{
		*lo_out = 0.0;
		*hi_out = INFINITY;
		return;
	}

	*lo_out = d2 * (1.0 - 8.0 * DBL_EPSILON);
	*hi_out = d2 * (1.0 + 8.0 * DBL_EPSILON);
}

static void
_lwt_segment_dist_sqr_bounds(const POINT2D *c,
			     const POINT2D *a,
			     const POINT2D *b,
			     double *dist_sqr_out,
			     double *lo_out,
			     double *hi_out)
{
	double dist_sqr;
	double ba_x, ba_y, ba_x2, ba_y2, ab_len_sqr;
	double ca_x, ca_y, p_dot1, p_dot2, dot_ac_ab, dot_sum;
	double e_len, len_lo, len_hi, e_dot;
	double lo, hi;
	int may_be_a, may_be_b, may_be_interior;

	if (!isfinite(c->x) || !isfinite(c->y) || !isfinite(a->x) || !isfinite(a->y) || !isfinite(b->x) ||
	    !isfinite(b->y))
	{
		*dist_sqr_out = NAN;
		*lo_out = 0.0;
		*hi_out = INFINITY;
		return;
	}

	dist_sqr = distance2d_sqr_pt_seg(c, a, b);
	*dist_sqr_out = dist_sqr;

	if (a->x == b->x && a->y == b->y)
	{
		_lwt_pt_dist_sqr_bounds(c, a, lo_out, hi_out);
		if (isfinite(dist_sqr))
		{
			*lo_out = FP_MIN(*lo_out, dist_sqr);
			*hi_out = FP_MAX(*hi_out, dist_sqr);
		}
		return;
	}

	ba_x = b->x - a->x;
	ba_y = b->y - a->y;
	ba_x2 = ba_x * ba_x;
	ba_y2 = ba_y * ba_y;
	ab_len_sqr = ba_x2 + ba_y2;

	ca_x = c->x - a->x;
	ca_y = c->y - a->y;
	p_dot1 = ca_x * ba_x;
	p_dot2 = ca_y * ba_y;
	dot_ac_ab = p_dot1 + p_dot2;
	dot_sum = fabs(p_dot1) + fabs(p_dot2);

	if (!isfinite(ab_len_sqr) || !isfinite(dot_ac_ab) || !isfinite(dot_sum) ||
	    (ba_x != 0.0 && ba_x2 < DBL_MIN / DBL_EPSILON) || (ba_y != 0.0 && ba_y2 < DBL_MIN / DBL_EPSILON) ||
	    ab_len_sqr < DBL_MIN / DBL_EPSILON ||
	    (ca_x != 0.0 && ba_x != 0.0 && fabs(p_dot1) < DBL_MIN / DBL_EPSILON) ||
	    (ca_y != 0.0 && ba_y != 0.0 && fabs(p_dot2) < DBL_MIN / DBL_EPSILON))
	{
		*lo_out = 0.0;
		*hi_out = INFINITY;
		return;
	}

	e_len = 8.0 * DBL_EPSILON * ab_len_sqr;
	len_lo = ab_len_sqr - e_len;
	len_hi = ab_len_sqr + e_len;
	if (!isfinite(len_hi) || len_lo <= 0.0)
	{
		*lo_out = 0.0;
		*hi_out = INFINITY;
		return;
	}

	e_dot = 8.0 * DBL_EPSILON * dot_sum;
	if (!isfinite(e_dot))
	{
		*lo_out = 0.0;
		*hi_out = INFINITY;
		return;
	}

	may_be_a = (dot_ac_ab <= e_dot);
	may_be_b = (dot_ac_ab >= ab_len_sqr - (e_dot + e_len));
	may_be_interior = (dot_ac_ab > -e_dot && dot_ac_ab < ab_len_sqr + (e_dot + e_len));

	lo = INFINITY;
	hi = 0.0;

	if (may_be_a)
	{
		double pa_lo, pa_hi;
		_lwt_pt_dist_sqr_bounds(c, a, &pa_lo, &pa_hi);
		lo = FP_MIN(lo, pa_lo);
		hi = FP_MAX(hi, pa_hi);
	}
	if (may_be_b)
	{
		double pb_lo, pb_hi;
		_lwt_pt_dist_sqr_bounds(c, b, &pb_lo, &pb_hi);
		lo = FP_MIN(lo, pb_lo);
		hi = FP_MAX(hi, pb_hi);
	}
	if (may_be_interior)
	{
		double cp1 = ca_x * ba_y;
		double cp2 = ca_y * ba_x;
		double s_num = cp1 - cp2;
		double cp_sum = fabs(cp1) + fabs(cp2);

		if (!isfinite(s_num) || !isfinite(cp_sum) ||
		    (ca_x != 0.0 && ba_y != 0.0 && fabs(cp1) < DBL_MIN / DBL_EPSILON) ||
		    (ca_y != 0.0 && ba_x != 0.0 && fabs(cp2) < DBL_MIN / DBL_EPSILON))
		{
			*lo_out = 0.0;
			*hi_out = INFINITY;
			return;
		}
		else
		{
			double e_s = 8.0 * DBL_EPSILON * cp_sum;
			double s_abs = fabs(s_num);
			double s_lo = (s_abs > e_s) ? (s_abs - e_s) : 0.0;
			double s_hi = s_abs + e_s;
			double s_hi_sq = s_hi * s_hi;
			double line_lo, line_hi;

			if (!isfinite(s_hi) || !isfinite(s_hi_sq) ||
			    (s_hi > 0.0 &&
			     (s_hi_sq < DBL_MIN / DBL_EPSILON || (s_hi_sq / len_lo) < DBL_MIN / DBL_EPSILON)))
			{
				*lo_out = 0.0;
				*hi_out = INFINITY;
				return;
			}

			if (s_lo == 0.0)
			{
				line_lo = 0.0;
			}
			else
			{
				double s_lo_sq = s_lo * s_lo;
				double q_lo = s_lo_sq / len_hi;
				if (s_lo_sq < DBL_MIN / DBL_EPSILON || q_lo < DBL_MIN / DBL_EPSILON)
					line_lo = 0.0;
				else
					line_lo = q_lo * (1.0 - 8.0 * DBL_EPSILON);
			}
			line_hi = (s_hi_sq / len_lo) * (1.0 + 8.0 * DBL_EPSILON);
			lo = FP_MIN(lo, line_lo);
			hi = FP_MAX(hi, line_hi);
		}
	}

	if (isfinite(dist_sqr))
	{
		lo = FP_MIN(lo, dist_sqr);
		hi = FP_MAX(hi, dist_sqr);
	}
	else
	{
		lo = 0.0;
		hi = INFINITY;
	}

	*lo_out = lo;
	*hi_out = hi;
}

static uint32_t
_lwt_closest_segment_2d_info(const POINTARRAY *pa,
			     const POINT2D *qp,
			     int *on_segment,
			     double *dist,
			     double *best_lo_out,
			     double *best_hi_out,
			     int *has_best_q_out,
			     int *used_mpq_out,
			     LWT_SEG_DIST_MPQ_WS *ws)
{
	const POINT2D *start = getPoint2d_cp(pa, 0);
	const POINT2D *end = NULL;
	uint32_t t, seg = 0;
	double mindist = DBL_MAX;
	double best_lo = DBL_MAX;
	double best_hi = DBL_MAX;
	int has_best_q = 0;
	int used_mpq = 0;

	*on_segment = 0;

	for (t = 1; t < pa->npoints; t++)
	{
		double dist_sqr, cand_lo, cand_hi;

		end = getPoint2d_cp(pa, t);
		_lwt_segment_dist_sqr_bounds(qp, start, end, &dist_sqr, &cand_lo, &cand_hi);
		if (cand_lo == 0.0 && lwt_pt_on_segment_exact(start, end, qp))
		{
			*on_segment = 1;
			if (dist)
				*dist = 0.0;
			if (best_lo_out)
				*best_lo_out = 0.0;
			if (best_hi_out)
				*best_hi_out = 0.0;
			if (has_best_q_out)
				*has_best_q_out = 0;
			if (used_mpq_out)
				*used_mpq_out = used_mpq;
			return t - 1;
		}

		if (t == 1)
		{
			seg = 0;
			mindist = dist_sqr;
			best_lo = cand_lo;
			best_hi = cand_hi;
			has_best_q = 0;
		}
		else if (cand_lo > best_hi)
		{
			/* Strictly worse in exact arithmetic */
		}
		else if (cand_hi < best_lo && cand_lo > 0.0)
		{
			seg = t - 1;
			mindist = dist_sqr;
			best_lo = cand_lo;
			best_hi = cand_hi;
			has_best_q = 0;
		}
		else
		{
			used_mpq = 1;
			if (!has_best_q)
			{
				const POINT2D *b0 = getPoint2d_cp(pa, seg);
				const POINT2D *b1 = getPoint2d_cp(pa, seg + 1);
				_lwt_segment_dist_sqr_mpq_ws(ws, qp, b0, b1, ws->best_q);
				has_best_q = 1;
			}
			_lwt_segment_dist_sqr_mpq_ws(ws, qp, start, end, ws->cand_q);
			if (mpq_cmp(ws->cand_q, ws->best_q) < 0)
			{
				seg = t - 1;
				mindist = dist_sqr;
				best_lo = cand_lo;
				best_hi = cand_hi;
				mpq_set(ws->best_q, ws->cand_q);
			}
		}

		start = end;
	}

	if (dist)
		*dist = has_best_q ? sqrt(mpq_get_d(ws->best_q)) : sqrt(mindist);
	if (best_lo_out)
		*best_lo_out = best_lo;
	if (best_hi_out)
		*best_hi_out = best_hi;
	if (has_best_q_out)
		*has_best_q_out = has_best_q;
	if (used_mpq_out)
		*used_mpq_out = used_mpq;

	return seg;
}

static int
_lwt_point_on_line_exact(const POINTARRAY *pa, const POINT2D *qp, uint32_t *seg_idx_out)
{
	uint32_t t;
	const POINT2D *start = getPoint2d_cp(pa, 0);

	for (t = 1; t < pa->npoints; t++)
	{
		const POINT2D *end = getPoint2d_cp(pa, t);
		if (lwt_pt_in_extent(start, end, qp) && lwt_segment_side_robust(start, end, qp) == 0)
		{
			if (seg_idx_out)
				*seg_idx_out = t - 1;
			return 1;
		}
		start = end;
	}
	return 0;
}

static int
_lwt_check_closest_edge(const LWT_ISO_EDGE *edge, LWT_ELEMID *bad_face)
{
	if (edge->face_left < 0)
	{
		*bad_face = edge->face_left;
		return 1;
	}
	if (edge->face_right < 0)
	{
		*bad_face = edge->face_right;
		return 2;
	}
	if (!edge->geom || !edge->geom->points || edge->geom->points->npoints < 2)
	{
		*bad_face = 0;
		return 3;
	}
	return 0;
}

static void
_lwt_report_invalid_closest_edge(int err_code, LWT_ELEMID eid, LWT_ELEMID face_id)
{
	if (err_code == 1)
		lwerror("Closest edge %" LWTFMT_ELEMID " has invalid face %" LWTFMT_ELEMID " on its left side",
			eid,
			face_id);
	else if (err_code == 2)
		lwerror("Closest edge %" LWTFMT_ELEMID " has invalid face %" LWTFMT_ELEMID " on its right side",
			eid,
			face_id);
	else
		lwerror("Corrupted topology: geometry of edge %" LWTFMT_ELEMID " is EMPTY", eid);
}

LWT_ELEMID
lwt_GetFaceContainingPoint(LWT_TOPOLOGY *topo, const LWPOINT *pt)
{
	LWT_ISO_EDGE *knn_edges;
	LWT_ISO_EDGE *closestEdge;
	LWT_ISO_EDGE *edges;
	uint64_t num_knn, numedges, i;
	uint64_t best_idx = 0;
	const POINT2D *queryPoint;
	const POINT2D *closestPointOnEdge = NULL;
	uint32_t closestSegmentIndex = 0;
	int closestSegmentSide;
	uint32_t closestPointVertex;
	const POINT2D *closestSegmentP0, *closestSegmentP1;
	LWT_ELEMID closestNode = 0;
	double best_lo = 0.0, best_hi = 0.0;
	int on_segment = 0;
	int has_incident = 0;
	LWT_ELEMID incident_face = -1;
	int has_best_q = 0;
	int dot_start;
	LWT_ELEMID containingFace = -1;
	LWT_SEG_DIST_MPQ_WS ws = {0};
	LWT_SEG_DIST_MPQ_WS cand_ws = {0};
	const int edge_fields = LWT_COL_EDGE_GEOM | LWT_COL_EDGE_EDGE_ID | LWT_COL_EDGE_START_NODE |
				LWT_COL_EDGE_END_NODE | LWT_COL_EDGE_FACE_LEFT | LWT_COL_EDGE_FACE_RIGHT;

	knn_edges = lwt_be_getClosestEdge(topo, pt, &num_knn, edge_fields);
	if (num_knn == UINT64_MAX)
	{
		PGTOPO_BE_ERROR();
		/* cberror(topo->be_data, "Error from cb_getClosestEdge"); */
		return -1;
	}
	if (num_knn == 0)
	{
		/* If there are no edges the point is in the universal face */
		return 0;
	}

	queryPoint = getPoint2d_cp(pt->point, 0);

	/*
	 * Evaluate all KNN-tied candidates returned by getClosestEdge using
	 * exact interval + mpq distance bounds and exact segment incidence.
	 */
	for (i = 0; i < num_knn; ++i)
	{
		int cand_on_seg = 0;
		int cand_has_q = 0;
		double cand_lo = 0.0, cand_hi = 0.0;
		uint32_t cand_seg;
		LWT_ELEMID bad_face = 0;
		int err_code = _lwt_check_closest_edge(&knn_edges[i], &bad_face);

		if (err_code)
		{
			LWT_ELEMID bad_eid = knn_edges[i].edge_id;
			_lwt_seg_dist_mpq_ws_clear(&cand_ws);
			_lwt_seg_dist_mpq_ws_clear(&ws);
			_lwt_release_edges(knn_edges, (int)num_knn);
			_lwt_report_invalid_closest_edge(err_code, bad_eid, bad_face);
			return -1;
		}

		cand_seg = _lwt_closest_segment_2d_info(knn_edges[i].geom->points,
							queryPoint,
							&cand_on_seg,
							NULL,
							&cand_lo,
							&cand_hi,
							&cand_has_q,
							NULL,
							(i == 0) ? &ws : &cand_ws);
		if (cand_on_seg)
		{
			if (knn_edges[i].face_left != knn_edges[i].face_right ||
			    (has_incident && knn_edges[i].face_left != incident_face))
			{
				_lwt_seg_dist_mpq_ws_clear(&cand_ws);
				_lwt_seg_dist_mpq_ws_clear(&ws);
				_lwt_release_edges(knn_edges, (int)num_knn);
				lwerror("Two or more faces found");
				return -1;
			}
			if (!has_incident)
			{
				has_incident = 1;
				incident_face = knn_edges[i].face_left;
				best_idx = i;
				closestSegmentIndex = cand_seg;
				on_segment = 1;
			}
		}
		else if (!has_incident)
		{
			if (i == 0)
			{
				best_idx = 0;
				closestSegmentIndex = cand_seg;
				best_lo = cand_lo;
				best_hi = cand_hi;
				has_best_q = cand_has_q;
			}
			else if (cand_lo > best_hi)
			{
				continue;
			}
			else if (cand_hi < best_lo && cand_lo > 0.0)
			{
				best_idx = i;
				closestSegmentIndex = cand_seg;
				best_lo = cand_lo;
				best_hi = cand_hi;
				if (cand_has_q)
				{
					_lwt_seg_dist_mpq_ws_init(&ws);
					mpq_set(ws.best_q, cand_ws.best_q);
					has_best_q = 1;
				}
				else
				{
					has_best_q = 0;
				}
			}
			else
			{
				const LWT_ISO_EDGE *best_edge = &knn_edges[best_idx];
				int cmp;

				if (!has_best_q)
				{
					const POINT2D *b0 =
					    getPoint2d_cp(best_edge->geom->points, closestSegmentIndex);
					const POINT2D *b1 =
					    getPoint2d_cp(best_edge->geom->points, closestSegmentIndex + 1);
					_lwt_segment_dist_sqr_mpq_ws(&ws, queryPoint, b0, b1, ws.best_q);
					has_best_q = 1;
				}
				if (!cand_has_q)
				{
					const POINT2D *c0 = getPoint2d_cp(knn_edges[i].geom->points, cand_seg);
					const POINT2D *c1 = getPoint2d_cp(knn_edges[i].geom->points, cand_seg + 1);
					_lwt_segment_dist_sqr_mpq_ws(&cand_ws, queryPoint, c0, c1, cand_ws.best_q);
					cand_has_q = 1;
				}

				cmp = mpq_cmp(cand_ws.best_q, ws.best_q);
				if (cmp < 0 || (cmp == 0 && knn_edges[i].edge_id < best_edge->edge_id))
				{
					best_idx = i;
					closestSegmentIndex = cand_seg;
					best_lo = cand_lo;
					best_hi = cand_hi;
					mpq_set(ws.best_q, cand_ws.best_q);
				}
			}
		}
	}

	_lwt_seg_dist_mpq_ws_clear(&cand_ws);
	_lwt_seg_dist_mpq_ws_clear(&ws);

	/*
	 * Zero-radius point-in-bbox exact-incidence fallback: if float8
	 * ST_Distance ranked an exact-incident edge past the KNN tie cutoff
	 * at extreme coordinate scale, it still overlaps queryPoint's point box.
	 */
	if (!has_incident)
	{
		GBOX pointBox;
		LWT_ISO_EDGE *pt_cands;
		uint64_t n_pt_cands = 0;
		int64_t pt_inc_idx = -1;
		uint32_t pt_inc_seg = 0;

		gbox_init(&pointBox);
		pointBox.flags = lwflags(0, 0, 0);
		pointBox.xmin = queryPoint->x;
		pointBox.xmax = queryPoint->x;
		pointBox.ymin = queryPoint->y;
		pointBox.ymax = queryPoint->y;

		pt_cands = lwt_be_getEdgeWithinBox2D(topo, &pointBox, &n_pt_cands, edge_fields, 0);
		if (n_pt_cands == UINT64_MAX)
		{
			_lwt_release_edges(knn_edges, (int)num_knn);
			PGTOPO_BE_ERROR();
			return -1;
		}

		if (pt_cands && n_pt_cands > 0)
		{
			for (i = 0; i < n_pt_cands; ++i)
			{
				int seen = 0;
				uint64_t k;
				uint32_t cand_seg = 0;
				LWT_ELEMID bad_face = 0;
				int err_code = _lwt_check_closest_edge(&pt_cands[i], &bad_face);

				if (err_code)
				{
					LWT_ELEMID bad_eid = pt_cands[i].edge_id;
					_lwt_release_edges(pt_cands, (int)n_pt_cands);
					_lwt_release_edges(knn_edges, (int)num_knn);
					_lwt_report_invalid_closest_edge(err_code, bad_eid, bad_face);
					return -1;
				}

				for (k = 0; k < num_knn; ++k)
				{
					if (knn_edges[k].edge_id == pt_cands[i].edge_id)
					{
						seen = 1;
						break;
					}
				}
				if (seen)
					continue;

				if (_lwt_point_on_line_exact(pt_cands[i].geom->points, queryPoint, &cand_seg))
				{
					if (pt_cands[i].face_left != pt_cands[i].face_right ||
					    (has_incident && pt_cands[i].face_left != incident_face))
					{
						_lwt_release_edges(pt_cands, (int)n_pt_cands);
						_lwt_release_edges(knn_edges, (int)num_knn);
						lwerror("Two or more faces found");
						return -1;
					}
					if (!has_incident)
					{
						has_incident = 1;
						incident_face = pt_cands[i].face_left;
						pt_inc_idx = (int64_t)i;
						pt_inc_seg = cand_seg;
					}
				}
			}

			if (pt_inc_idx >= 0)
			{
				lwline_free(knn_edges[best_idx].geom);
				knn_edges[best_idx] = pt_cands[pt_inc_idx];
				pt_cands[pt_inc_idx].geom = NULL;
				closestSegmentIndex = pt_inc_seg;
				on_segment = 1;
			}
			_lwt_release_edges(pt_cands, (int)n_pt_cands);
		}
		else if (pt_cands)
		{
			_lwt_release_edges(pt_cands, 0);
		}
	}

	if (best_idx != 0)
	{
		lwline_free(knn_edges[0].geom);
		knn_edges[0] = knn_edges[best_idx];
		knn_edges[best_idx].geom = NULL;
	}
	for (i = 1; i < num_knn; ++i)
	{
		if (knn_edges[i].geom)
		{
			lwline_free(knn_edges[i].geom);
			knn_edges[i].geom = NULL;
		}
	}
	closestEdge = knn_edges;

	LWDEBUGGF(2, lwline_as_lwgeom(closestEdge->geom), "Closest edge %" LWTFMT_ELEMID, closestEdge->edge_id);
	closestSegmentP0 = getPoint2d_cp(closestEdge->geom->points, closestSegmentIndex);
	closestSegmentP1 = getPoint2d_cp(closestEdge->geom->points, closestSegmentIndex + 1);
	LWDEBUGF(1,
		 "Closest segment on edge %" LWTFMT_ELEMID " is %u (on_segment %d)",
		 closestEdge->edge_id,
		 closestSegmentIndex,
		 on_segment);

	LWDEBUGF(1,
		 "Closest segment on edge %" LWTFMT_ELEMID " is LINESTRING(%g %g, %g %g)",
		 closestEdge->edge_id,
		 closestSegmentP0->x,
		 closestSegmentP0->y,
		 closestSegmentP1->x,
		 closestSegmentP1->y);

	dot_start = _lwt_dot_sign_robust(queryPoint, closestSegmentP0, closestSegmentP1);
	if (dot_start <= 0)
	{
		closestPointOnEdge = closestSegmentP0;
		closestPointVertex = closestSegmentIndex;
		if (closestSegmentIndex == 0)
		{
			closestNode = closestEdge->start_node;
		}
	}
	else if (_lwt_dot_sign_robust(queryPoint, closestSegmentP1, closestSegmentP0) <= 0)
	{
		closestPointOnEdge = closestSegmentP1;
		closestPointVertex = closestSegmentIndex + 1;
		if (closestSegmentIndex + 2 == closestEdge->geom->points->npoints)
		{
			closestNode = closestEdge->end_node;
		}
	}
	else
	{
		closestPointVertex = closestEdge->geom->points->npoints;
	}

	if (closestNode != 0)
	{
		LWDEBUGF(1, "Closest point is node %" LWTFMT_ELEMID, closestNode);
		if (P2D_SAME_STRICT(queryPoint, closestPointOnEdge))
		{
			LWDEBUGF(1, "Query point is node %" LWTFMT_ELEMID, closestNode);
			/* Query point is the node
			 *
			 * If all edges incident to the node are
			 * dangling, we can return their common
			 * side face, otherwise the point will be
			 * on multiple face boundaries
			 */
			if (closestEdge->face_left != closestEdge->face_right)
			{
				_lwt_release_edges(closestEdge, 1);
				lwerror("Two or more faces found");
				return -1;
			}
			containingFace = closestEdge->face_left;

			/* Check other incident edges */
			numedges = 1;
			edges = lwt_be_getEdgeByNode(
			    topo, &closestNode, &numedges, LWT_COL_EDGE_FACE_LEFT | LWT_COL_EDGE_FACE_RIGHT);
			if (numedges == UINT64_MAX)
			{
				PGTOPO_BE_ERROR();
				/* cberror(topo->be_data, "Error from cb_getClosestEdge"); */
				_lwt_release_edges(closestEdge, 1);
				return -1;
			}
			for (i = 0; i < numedges; ++i)
			{
				if (edges[i].face_left != containingFace || edges[i].face_right != containingFace)
				{
					_lwt_release_edges(edges, numedges);
					_lwt_release_edges(closestEdge, 1);
					lwerror("Two or more faces found");
					return -1;
				}
			}
			if (numedges < 1)
			{
				lwerror("Unexpected backend return: getEdgeByNode(%" LWTFMT_ELEMID
					") returns no edges when we previously found edge %" LWTFMT_ELEMID
					" ending on that node",
					closestNode,
					closestEdge->edge_id);
				_lwt_release_edges(edges, numedges);
				_lwt_release_edges(closestEdge, 1);
				return -1;
			}
			LWDEBUGF(1, "lwt_be_getEdgeByNode returned %" PRIu64 " edges", numedges);
			_lwt_release_edges(edges, numedges);
			_lwt_release_edges(closestEdge, 1);
			return containingFace;
		}

		/* Closest point is a node, but query point is NOT on the node */

		/* let's do azimuth computation */
		edgeend ee;
		if (!_lwt_EdgeEndSetDirection(&ee, closestPointOnEdge, queryPoint))
		{
			lwerror("error computing azimuth of query point [%.15g %.15g,%.15g %.15g]",
				closestPointOnEdge->x,
				closestPointOnEdge->y,
				queryPoint->x,
				queryPoint->y);
			_lwt_release_edges(closestEdge, 1);
			return -1;
		}

		LWDEBUGF(1, "Query point edgeend [%.15g %.15g,%.15g %.15g]", ee.np.x, ee.np.y, ee.myp.x, ee.myp.y);

		int found = _lwt_FindAdjacentEdges(topo, closestNode, &ee, NULL, -1);
		if (!found)
		{
			lwerror("Unexpected backend return: _lwt_FindAdjacentEdges(%" LWTFMT_ELEMID
				") found no edges when we previously found edge %" LWTFMT_ELEMID " ending on that node",
				closestNode,
				closestEdge->edge_id);
			_lwt_release_edges(closestEdge, 1);
			return -1;
		}

		_lwt_release_edges(closestEdge, 1);
		return ee.cwFace;
	}

	LWDEBUG(1, "Closest point is NOT a node");

	/* If this edge has the same face on the left and right sides
	 * we found the face containing our query point */
	if (closestEdge->face_left == closestEdge->face_right)
	{
		LWDEBUGF(
		    1, "Closest point is on a edge with face %" LWTFMT_ELEMID " on both sides", closestEdge->face_left);

		containingFace = closestEdge->face_left;
		_lwt_release_edges(closestEdge, 1);
		return containingFace;
	}

	/*
	 * Verify exact incidence on the closest segment before rejecting the point as
	 * lying on the boundary between two faces: ptarray_closest_segment_2d /
	 * distance2d_sqr_pt_seg can underflow or cancel to 0 for near-boundary points.
	 */
	if (on_segment || lwt_pt_on_segment_exact(closestSegmentP0, closestSegmentP1, queryPoint))
	{
		/* We checked the dangling case above */
		_lwt_release_edges(closestEdge, 1);
		lwerror("Two or more faces found");
		return -1;
	}

	/* Find on which side of the segment the query point lays */
	if (closestPointVertex != closestEdge->geom->points->npoints)
	{
		/* Closest point is a vertex of the closest segment */
		LWDEBUGF(1, "Closest point is vertex %d of closest segment", closestPointVertex);

		/*
		 * Check if rotating clockwise around the closest vertex from the
		 * incoming segment (closestPointOnEdge -> prevVertex) encounters the
		 * ray to queryPoint before the outgoing segment (closestPointOnEdge ->
		 * nextVertex), using exact direction comparison.
		 */
		uint32_t npts = closestEdge->geom->points->npoints;
		uint32_t prevVertexIndex = closestPointVertex;
		uint32_t nextVertexIndex = closestPointVertex;
		const POINT2D *prevVertex = NULL;
		const POINT2D *nextVertex = NULL;
		int is_closed = P2D_SAME_STRICT(getPoint2d_cp(closestEdge->geom->points, 0),
						getPoint2d_cp(closestEdge->geom->points, npts - 1u));
		uint32_t steps;

		for (steps = 1; steps < npts; steps++)
		{
			uint32_t idx;
			if (prevVertexIndex > 0)
				idx = prevVertexIndex - 1u;
			else if (is_closed)
				idx = npts - 2u;
			else
				break;
			const POINT2D *cand = getPoint2d_cp(closestEdge->geom->points, idx);
			prevVertexIndex = idx;
			if (!P2D_SAME_STRICT(cand, closestPointOnEdge))
			{
				prevVertex = cand;
				break;
			}
		}

		for (steps = 1; steps < npts; steps++)
		{
			uint32_t idx;
			if (nextVertexIndex + 1u < npts)
				idx = nextVertexIndex + 1u;
			else if (is_closed)
				idx = 1u;
			else
				break;
			const POINT2D *cand = getPoint2d_cp(closestEdge->geom->points, idx);
			nextVertexIndex = idx;
			if (!P2D_SAME_STRICT(cand, closestPointOnEdge))
			{
				nextVertex = cand;
				break;
			}
		}

		if (!prevVertex)
		{
			lwerror("error computing direction of segment to closest point [%.15g %.15g]",
				closestPointOnEdge->x,
				closestPointOnEdge->y);
			_lwt_release_edges(closestEdge, 1);
			return -1;
		}
		if (!nextVertex)
		{
			lwerror("error computing direction of segment from closest point [%.15g %.15g]",
				closestPointOnEdge->x,
				closestPointOnEdge->y);
			_lwt_release_edges(closestEdge, 1);
			return -1;
		}

		LWDEBUGF(1, "Previous vertex %u is POINT(%.15g %.15g)", prevVertexIndex, prevVertex->x, prevVertex->y);
		LWDEBUGF(1, "Next vertex %u is POINT(%.15g %.15g)", nextVertexIndex, nextVertex->x, nextVertex->y);

		int c_pn = lwt_edgeEnd_compareDirection(closestPointOnEdge, prevVertex, nextVertex);
		int is_left = 0;
		if (c_pn != 0)
		{
			int c_pq = lwt_edgeEnd_compareDirection(closestPointOnEdge, prevVertex, queryPoint);
			int c_qn = lwt_edgeEnd_compareDirection(closestPointOnEdge, queryPoint, nextVertex);
			int group_q = (c_pq > 0) ? 1 : 0;
			int group_n = (c_pn > 0) ? 1 : 0;

			if (group_q != group_n)
				is_left = (group_q < group_n);
			else
				is_left = (c_qn < 0);
		}

		if (is_left)
		{
			/* line to query point was encountered first, is on the left */
			containingFace = closestEdge->face_left;
		}
		else
		{
			/* line to query point was NOT encountered first, is on the right */
			containingFace = closestEdge->face_right;
		}
	}
	else
	{
		/* Closest point is internal to closest segment, use exact orientation predicate */
		LWDEBUGF(
		    1,
		    "Closest point is internal to closest segment, calling lwt_segment_side_robust((%g,%g),(%g,%g),(%g,%g)",
		    closestSegmentP0->x,
		    closestSegmentP0->y,
		    closestSegmentP1->x,
		    closestSegmentP1->y,
		    queryPoint->x,
		    queryPoint->y);

		closestSegmentSide = lwt_segment_side_robust(closestSegmentP0, closestSegmentP1, queryPoint);
		LWDEBUGF(1,
			 "Side of closest segment query point falls on: %d (%s)",
			 closestSegmentSide,
			 closestSegmentSide == -1  ? "left"
			 : closestSegmentSide == 1 ? "right"
						   : "collinear");

		if (closestSegmentSide == -1) /* left */
		{
			containingFace = closestEdge->face_left;
		}
		else if (closestSegmentSide == 1) /* right */
		{
			containingFace = closestEdge->face_right;
		}
		else
		{
			lwerror("Unexpected collinearity reported from lwt_segment_side_robust");
			_lwt_release_edges(closestEdge, 1);
			return -1;
		}
	}

	_lwt_release_edges(closestEdge, 1);
	return containingFace;
}

void
_lwt_LoadGeometryRecursive(LWT_TOPOLOGY *topo, LWGEOM *geom, double tol)
{
	switch (geom->type)
	{
	case POINTTYPE:
		lwt_LoadPoint(topo, lwgeom_as_lwpoint(geom), tol);
		return;

	case LINETYPE:
		lwt_LoadLine(topo, lwgeom_as_lwline(geom), tol, tol == -1);
		return;

	case POLYGONTYPE:
		lwt_LoadPolygon(topo, lwgeom_as_lwpoly(geom), tol, tol == -1);
		return;

	case MULTILINETYPE:
	case MULTIPOLYGONTYPE:
	case MULTIPOINTTYPE:
	case COLLECTIONTYPE: {
		LWCOLLECTION *coll;
		uint32_t i;
		coll = (LWCOLLECTION *)geom;
		for (i = 0; i < coll->ngeoms; i++)
			_lwt_LoadGeometryRecursive(topo, coll->geoms[i], tol);
		return;
	}

	default: {
		lwerror("%s: Unsupported geometry type: %s", __func__, lwtype_name(geom->type));
		return;
	}
	}
}

void
lwt_LoadGeometry(LWT_TOPOLOGY *topo, LWGEOM *geom, double tol)
{
	_lwt_LoadGeometryRecursive(topo, geom, tol);
}

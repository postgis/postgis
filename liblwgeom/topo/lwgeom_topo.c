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
#include "lwt_repair.h"
#include "lwt_tolerance.h"
#include "lwgeom_geos.h"
#include "measures.h"

#include <gmp.h>

#include <float.h>
#include <inttypes.h>
#include <math.h>
#include <string.h>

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

int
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

void
_lwt_EdgeHistoryFree(LWT_EdgeHistory *h)
{
	if (!h)
		return;
	if (h->nodes)
		lwfree(h->nodes);
	if (h->slots)
		lwfree(h->slots);
	h->nodes = NULL;
	h->slots = NULL;
	h->nnodes = 0;
	h->nodes_cap = 0;
	h->count = 0;
	h->capacity = 0;
}

static uint32_t
_lwt_EdgeHistoryAllocNode(LWT_EdgeHistory *h, LWT_ELEMID edge_id, uint32_t version)
{
	uint32_t idx;
	LWT_EdgeVersionNode *n;

	if (h->nnodes == h->nodes_cap)
	{
		uint32_t new_cap = h->nodes_cap ? h->nodes_cap * 2 : 32;
		h->nodes = h->nodes ? lwrealloc(h->nodes, sizeof(LWT_EdgeVersionNode) * new_cap)
				    : lwalloc(sizeof(LWT_EdgeVersionNode) * new_cap);
		h->nodes_cap = new_cap;
	}
	idx = h->nnodes++;
	n = &h->nodes[idx];
	n->edge_id = edge_id;
	n->version = version;
	n->nchildren = 0;
	n->child_idx[0] = 0;
	n->child_idx[1] = 0;
	n->child_dir[0] = 1;
	n->child_dir[1] = 1;
	return idx;
}

/* Return the matching entry or the first empty slot in its probe chain. */
static LWT_EdgeMapEntry *
_lwt_EdgeHistorySlot(LWT_EdgeMapEntry *slots, uint32_t capacity, LWT_ELEMID edge_id)
{
	uint32_t mask = capacity - 1;
	uint32_t pos = _lwt_hash_u64(edge_id) & mask;
	while (slots[pos].edge_id && slots[pos].edge_id != edge_id)
		pos = (pos + 1) & mask;
	return &slots[pos];
}

static void
_lwt_EdgeHistoryRehash(LWT_EdgeHistory *h, uint32_t new_cap)
{
	LWT_EdgeMapEntry *new_slots = lwalloc0(sizeof(LWT_EdgeMapEntry) * new_cap);

	for (uint32_t i = 0; i < h->capacity; i++)
	{
		if (h->slots[i].edge_id == 0)
			continue;
		*_lwt_EdgeHistorySlot(new_slots, new_cap, h->slots[i].edge_id) = h->slots[i];
	}
	if (h->slots)
		lwfree(h->slots);
	h->slots = new_slots;
	h->capacity = new_cap;
}

static LWT_EdgeMapEntry *
_lwt_EdgeHistoryFindEntry(const LWT_EdgeHistory *h, LWT_ELEMID edge_id)
{
	if (!h || !h->slots || !h->capacity || edge_id <= 0)
		return NULL;
	LWT_EdgeMapEntry *entry = _lwt_EdgeHistorySlot(h->slots, h->capacity, edge_id);
	return entry->edge_id ? entry : NULL;
}

static LWT_EdgeMapEntry *
_lwt_EdgeHistoryEnsureEntry(LWT_EdgeHistory *h, LWT_ELEMID edge_id, bool created_in_call)
{
	if (!h || edge_id <= 0)
		return NULL;
	if ((uint64_t)(h->count + 1) * 10 >= (uint64_t)h->capacity * 7)
		_lwt_EdgeHistoryRehash(h, h->capacity ? h->capacity * 2 : 32);

	LWT_EdgeMapEntry *entry = _lwt_EdgeHistorySlot(h->slots, h->capacity, edge_id);
	if (entry->edge_id)
	{
		if (created_in_call)
			entry->created_in_call = true;
		return entry;
	}

	uint32_t idx = _lwt_EdgeHistoryAllocNode(h, edge_id, 0);
	*entry = (LWT_EdgeMapEntry){
	    .edge_id = edge_id, .current_idx = idx, .initial_idx = idx, .created_in_call = created_in_call};
	h->count++;
	return entry;
}

uint32_t
_lwt_EdgeHistoryGetCurrent(LWT_EdgeHistory *h, LWT_ELEMID edge_id)
{
	LWT_EdgeMapEntry *e = _lwt_EdgeHistoryEnsureEntry(h, edge_id, false);
	return e ? e->current_idx : 0;
}

uint32_t
_lwt_EdgeHistoryRecordCreated(LWT_EdgeHistory *h, LWT_ELEMID edge_id)
{
	LWT_EdgeMapEntry *e = _lwt_EdgeHistoryEnsureEntry(h, edge_id, true);
	return e ? e->current_idx : 0;
}

void
_lwt_EdgeHistoryRecordSplit(LWT_EdgeHistory *h,
			    LWT_ELEMID old_edge_id,
			    LWT_ELEMID part0_id,
			    int8_t part0_dir,
			    LWT_ELEMID part1_id,
			    int8_t part1_dir)
{
	LWT_EdgeMapEntry *old_entry;
	uint32_t old_idx, old_ver;
	uint32_t cidx[2];
	int8_t cdir[2];
	uint32_t kept_idx = UINT32_MAX;
	LWT_ELEMID pids[2] = {part0_id, part1_id};
	int8_t pdirs[2] = {part0_dir, part1_dir};

	if (!h || old_edge_id <= 0)
		return;
	old_entry = _lwt_EdgeHistoryEnsureEntry(h, old_edge_id, false);
	if (!old_entry)
		return;
	old_idx = old_entry->current_idx;
	old_ver = h->nodes[old_idx].version;
	old_entry->was_split = true;

	for (int k = 0; k < 2; k++)
	{
		if (pids[k] == old_edge_id)
		{
			cidx[k] = _lwt_EdgeHistoryAllocNode(h, old_edge_id, old_ver + 1);
			cdir[k] = pdirs[k];
			kept_idx = cidx[k];
		}
		else
		{
			cidx[k] = _lwt_EdgeHistoryGetCurrent(h, pids[k]);
			cdir[k] = pdirs[k];
		}
	}

	old_entry = _lwt_EdgeHistoryFindEntry(h, old_edge_id);
	if (kept_idx != UINT32_MAX)
		old_entry->current_idx = kept_idx;
	else
		old_entry->deleted = true;

	h->nodes[old_idx].nchildren = 2;
	h->nodes[old_idx].child_idx[0] = cidx[0];
	h->nodes[old_idx].child_dir[0] = cdir[0];
	h->nodes[old_idx].child_idx[1] = cidx[1];
	h->nodes[old_idx].child_dir[1] = cdir[1];
}

static void
_lwt_EdgeHistoryRecordHeal(LWT_EdgeHistory *h, LWT_ELEMID removed_id)
{
	LWT_EdgeMapEntry *entry = _lwt_EdgeHistoryFindEntry(h, removed_id);
	if (!entry)
		return;
	LWT_EdgeVersionNode *node = &h->nodes[entry->current_idx];
	node->nchildren = 1;
	node->child_dir[0] = 0;
	entry->deleted = true;
}

typedef struct {
	uint32_t idx;
	int8_t dir;
} LWT_EdgeExpandFrame;

LWT_ELEMID *
_lwt_EdgeHistoryExpandRefs(const LWT_EdgeHistory *h, const LWT_EdgeHistoryRef *refs, uint32_t nrefs, int *out_count)
{
	if (nrefs > 0 && (!h || !h->nodes))
	{
		if (out_count)
			*out_count = 0;
		return NULL;
	}
	uint32_t cap = nrefs ? nrefs : 1;
	uint32_t nout = 0;
	LWT_ELEMID *out = lwalloc(sizeof(LWT_ELEMID) * cap);
	uint32_t scap = 64;
	LWT_EdgeExpandFrame *stack = lwalloc(sizeof(LWT_EdgeExpandFrame) * scap);

	for (uint32_t ri = 0; ri < nrefs; ri++)
	{
		uint32_t sp = 0;
		stack[sp++] = (LWT_EdgeExpandFrame){refs[ri].node_idx, refs[ri].dir};
		while (sp > 0)
		{
			LWT_EdgeExpandFrame cur = stack[--sp];
			if (cur.idx >= h->nnodes)
			{
				lwfree(stack);
				lwfree(out);
				if (out_count)
					*out_count = 0;
				lwerror("Corrupted edge history reference");
				return NULL;
			}
			const LWT_EdgeVersionNode *node = &h->nodes[cur.idx];
			if (node->nchildren == 0)
			{
				if (nout == cap)
				{
					cap *= 2;
					out = lwrealloc(out, sizeof(LWT_ELEMID) * cap);
				}
				out[nout++] = cur.dir > 0 ? node->edge_id : -node->edge_id;
			}
			else if (node->nchildren == 1)
			{
				if (node->child_dir[0] != 0)
				{
					if (sp + 1 > scap)
					{
						scap *= 2;
						stack = lwrealloc(stack, sizeof(LWT_EdgeExpandFrame) * scap);
					}
					stack[sp++] = (LWT_EdgeExpandFrame){
					    node->child_idx[0], (int8_t)(cur.dir * node->child_dir[0])};
				}
			}
			else
			{
				if (sp + 2 > scap)
				{
					scap *= 2;
					stack = lwrealloc(stack, sizeof(LWT_EdgeExpandFrame) * scap);
				}
				if (cur.dir > 0)
				{
					stack[sp++] = (LWT_EdgeExpandFrame){node->child_idx[1], node->child_dir[1]};
					stack[sp++] = (LWT_EdgeExpandFrame){node->child_idx[0], node->child_dir[0]};
				}
				else
				{
					stack[sp++] =
					    (LWT_EdgeExpandFrame){node->child_idx[0], (int8_t)(-node->child_dir[0])};
					stack[sp++] =
					    (LWT_EdgeExpandFrame){node->child_idx[1], (int8_t)(-node->child_dir[1])};
				}
			}
		}
	}

	lwfree(stack);
	*out_count = (int)nout;
	return out;
}

static int
_lwt_cmp_split_detail_asc(const void *a, const void *b)
{
	const LWT_EDGE_SPLIT_DETAIL *sa = (const LWT_EDGE_SPLIT_DETAIL *)a;
	const LWT_EDGE_SPLIT_DETAIL *sb = (const LWT_EDGE_SPLIT_DETAIL *)b;
	if (sa->old_edge < sb->old_edge)
		return -1;
	if (sa->old_edge > sb->old_edge)
		return 1;
	return 0;
}

LWT_EDGE_SPLIT_DETAIL *
_lwt_EdgeHistoryExportSplits(const LWT_EdgeHistory *h, uint32_t *nsplits_out)
{
	uint32_t nsplits = 0;
	LWT_EDGE_SPLIT_DETAIL *splits;

	*nsplits_out = 0;
	if (!h || !h->slots)
		return NULL;

	for (uint32_t i = 0; i < h->capacity; i++)
	{
		const LWT_EdgeMapEntry *e = &h->slots[i];
		if (e->edge_id > 0 && !e->created_in_call && e->was_split)
			nsplits++;
	}
	if (!nsplits)
		return NULL;

	splits = lwalloc(sizeof(LWT_EDGE_SPLIT_DETAIL) * nsplits);
	uint32_t si = 0;
	for (uint32_t i = 0; i < h->capacity; i++)
	{
		const LWT_EdgeMapEntry *e = &h->slots[i];
		LWT_EdgeHistoryRef ref;
		LWT_ELEMID *pieces;
		int np = 0;
		uint64_t unique_n;

		if (e->edge_id <= 0 || e->created_in_call || !e->was_split)
			continue;
		ref.node_idx = e->initial_idx;
		ref.dir = 1;
		pieces = _lwt_EdgeHistoryExpandRefs(h, &ref, 1, &np);
		for (int pi = 0; pi < np; pi++)
		{
			if (pieces[pi] < 0)
				pieces[pi] = -pieces[pi];
		}
		unique_n = (uint64_t)np;
		_lwt_sort_unique_elemids(pieces, &unique_n);
		splits[si].old_edge = e->edge_id;
		splits[si].pieces = pieces;
		splits[si].npieces = (uint32_t)unique_n;
		si++;
	}

	if (nsplits > 1)
		qsort(splits, nsplits, sizeof(LWT_EDGE_SPLIT_DETAIL), _lwt_cmp_split_detail_asc);
	*nsplits_out = nsplits;
	return splits;
}

void
_lwt_FreeEdgeSplitDetails(LWT_EDGE_SPLIT_DETAIL *splits, uint32_t nsplits)
{
	if (!splits)
		return;
	for (uint32_t i = 0; i < nsplits; i++)
	{
		if (splits[i].pieces)
			lwfree(splits[i].pieces);
	}
	lwfree(splits);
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
	num_unique = ring->num_ids;
	_lwt_sort_unique_elemids(nodes_sorted, &num_unique);

	if (num_unique == ring->num_ids)
	{
		int ok = _lwt_append_ring_ids(out_rings, num_out_rings, out_capacity, ring->ids, ring->num_ids);
		lwfree(nodes_sorted);
		lwfree(start_nodes);
		return ok;
	}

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
	iface->updateTopoGeomEdgeReuse = NULL;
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
	(((be)->cb && (be)->cb->method) ? (void)0 : lwerror("Callback " #method " not registered by backend"))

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

#define CBT8(to, method, a1, a2, a3, a4, a5, a6, a7, a8) \
	CHECKCB((to)->be_iface, method); \
	return (to)->be_iface->cb->method((to)->be_topo, a1, a2, a3, a4, a5, a6, a7, a8)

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

LWT_ISO_FACE *
lwt_be_getFaceById(LWT_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t *numelems, int fields)
{
	CBT3(topo, getFaceById, ids, numelems, fields);
}

LWT_ISO_EDGE *
lwt_be_getEdgeByNode(LWT_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t *numelems, int fields)
{
	CBT3(topo, getEdgeByNode, ids, numelems, fields);
}

LWT_ISO_EDGE *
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

LWT_ELEMID *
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

static int
lwt_be_hasGetShorterSplitRingEdges(const LWT_TOPOLOGY *topo)
{ return topo->be_iface && topo->be_iface->cb && topo->be_iface->cb->getShorterSplitRingEdges != NULL; }

static LWT_ELEMID *
lwt_be_getShorterSplitRingEdges(LWT_TOPOLOGY *topo,
				LWT_ELEMID new_edge_id,
				LWT_ELEMID pos_start,
				LWT_ELEMID pos_end,
				LWT_ELEMID neg_start,
				LWT_ELEMID neg_end,
				uint64_t *numedges,
				LWT_ELEMID *out_sedge,
				LWT_ELEMID **out_other_edges)
{
	CBT8(topo,
	     getShorterSplitRingEdges,
	     new_edge_id,
	     pos_start,
	     pos_end,
	     neg_start,
	     neg_end,
	     numedges,
	     out_sedge,
	     out_other_edges);
}

static bool
_lwt_ExistsCoincidentNodeChecked(LWT_TOPOLOGY *topo, const LWPOINT *pt, bool *error_out)
{
	uint64_t exists = 0;
	if (error_out)
		*error_out = false;
	lwt_be_getNodeWithinDistance2D(topo, pt, 0, &exists, 0, -1);
	if (exists == UINT64_MAX)
	{
		if (error_out)
			*error_out = true;
		PGTOPO_BE_ERROR();
		return false;
	}
	return exists != 0;
}

LWT_ELEMID
lwt_be_ExistsCoincidentNode(LWT_TOPOLOGY *topo, const LWPOINT *pt)
{ return _lwt_ExistsCoincidentNodeChecked(topo, pt, NULL); }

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
		lwerror("Non-finite coordinate");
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
int
lwt_pt_on_segment_exact(const POINT2D *A1, const POINT2D *A2, const POINT2D *P)
{
	if (lwt_segment_side_robust(A1, A2, P) != 0)
		return LW_FALSE;

	/* The point is on the segment line, check it's within its extent */
	return lwt_pt_in_extent(A1, A2, P);
}

/*
 * Exact-orientation point-in-ring / point-on-boundary test.
 * Uses lwt_segment_side_robust so large coordinates with small clearances
 * do not suffer floating-point cancellation into false boundary hits.
 *
 * Adds the winding of pa, walked forward, around pt to *wn and returns
 * LW_TRUE when pt lies on pa, so a ring made of several pointarrays is
 * tested by summing over its parts.
 */
int
_lwt_ptarray_winding_robust(const POINTARRAY *pa, const POINT2D *pt, int *wn)
{
	const POINT2D *seg1 = getPoint2d_cp(pa, 0);

	for (uint32_t i = 1; i < pa->npoints; i++)
	{
		const POINT2D *seg2 = getPoint2d_cp(pa, i);
		double ymin, ymax;
		int side;

		if (p2d_same(seg1, seg2))
		{
			seg1 = seg2;
			continue;
		}

		ymin = FP_MIN(seg1->y, seg2->y);
		ymax = FP_MAX(seg1->y, seg2->y);
		if (pt->y > ymax || pt->y < ymin)
		{
			seg1 = seg2;
			continue;
		}

		side = lwt_segment_side_robust(seg1, seg2, pt);
		if (side == 0 && lwt_pt_in_extent(seg1, seg2, pt))
			return LW_TRUE;

		if (side < 0 && seg1->y <= pt->y && pt->y < seg2->y)
			(*wn)++;
		else if (side > 0 && seg2->y <= pt->y && pt->y < seg1->y)
			(*wn)--;

		seg1 = seg2;
	}
	return LW_FALSE;
}

static int
_lwt_ptarray_contains_point_robust(const POINTARRAY *pa, const POINT2D *pt, bool check_closed)
{
	int wn = 0;

	if (!pa || !pa->npoints)
	{
		lwerror("called on empty pointarray");
		return LW_OUTSIDE;
	}

	if (check_closed && !p2d_same(getPoint2d_cp(pa, 0), getPoint2d_cp(pa, pa->npoints - 1)))
	{
		lwerror("called on unclosed ring");
		return LW_OUTSIDE;
	}

	if (_lwt_ptarray_winding_robust(pa, pt, &wn))
		return LW_BOUNDARY;
	return wn == 0 ? LW_OUTSIDE : LW_INSIDE;
}

GBOX
_lwt_segment_box(const POINT2D *a, const POINT2D *b)
{
	return (GBOX){.xmin = FP_MIN(a->x, b->x),
		      .xmax = FP_MAX(a->x, b->x),
		      .ymin = FP_MIN(a->y, b->y),
		      .ymax = FP_MAX(a->y, b->y)};
}

bool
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

bool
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

	GBOX extent = {0};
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
 * Split at the common target. Only the primary edge keeps a snapped
 * endpoint as a new interior vertex, as in the single-edge split path.
 */
static LWLINE *_lwt_InsertSplitTarget(const LWLINE *line, const LWPOINT *target, double tolerance);

static int
_lwt_SnapAndSplitEdge(const LWLINE *geom,
		      LWGEOM *prj,
		      double tol,
		      bool primary,
		      bool insertExactTarget,
		      bool report_errors,
		      LWCOLLECTION **split,
		      bool *splitMiss)
{
	const POINT2D *pt = getPoint2d_cp(lwgeom_as_lwpoint(prj)->point, 0);
	LWGEOM *snapped = NULL;
	const LWGEOM *line = lwline_as_lwgeom(geom);

	*split = NULL;
	if (!primary || ptarray_contains_point_partial(geom->points, pt, 0, NULL) != LW_BOUNDARY)
	{
		snapped = lwgeom_snap(line, prj, tol);
		LWLINE *snapline = snapped ? lwgeom_as_lwline(snapped) : NULL;
		if (!snapline || snapline->points->npoints < 2)
		{
			if (snapped)
				lwgeom_free(snapped);
			if (report_errors)
				lwerror("Could not snap edge to split point");
			return -1;
		}
		POINTARRAY *points = snapline->points;
		for (uint32_t end = 0; end < 2; ++end)
		{
			uint32_t index = end ? points->npoints - 1 : 0;
			if (!primary && p2d_same(pt, getPoint2d_cp(points, index)))
			{
				lwgeom_free(snapped);
				return 0;
			}
			uint32_t old_index = end ? geom->points->npoints - 1 : 0;
			const POINT2D *old = getPoint2d_cp(geom->points, old_index);
			if (primary && !p2d_same(old, getPoint2d_cp(points, index)))
			{
				POINT4D endpoint;
				getPoint4d_p(geom->points, old_index, &endpoint);
				if (ptarray_insert_point(points, &endpoint, index + end) != LW_SUCCESS)
				{
					lwgeom_free(snapped);
					lwerror("Could not preserve snapped edge endpoint");
					return -1;
				}
			}
		}
		line = snapped;
	}

	LWGEOM *parts = lwgeom_split(line, prj);
	if (snapped)
		lwgeom_free(snapped);
	LWCOLLECTION *collection = parts ? lwgeom_as_lwcollection(parts) : NULL;
	if (insertExactTarget && collection && collection->ngeoms == 1)
	{
		LWLINE *inserted = _lwt_InsertSplitTarget(geom, lwgeom_as_lwpoint(prj), tol);
		if (inserted)
		{
			lwgeom_free(parts);
			parts = lwgeom_split(lwline_as_lwgeom(inserted), prj);
			lwline_free(inserted);
			collection = parts ? lwgeom_as_lwcollection(parts) : NULL;
		}
	}
	if (!collection || collection->ngeoms != 2)
	{
		uint32_t count = collection ? collection->ngeoms : 0;
		if (parts)
			lwgeom_free(parts);
		if (splitMiss && count == 1)
			*splitMiss = true;
		else if (report_errors)
			lwerror("Split of edge resulted in %u components", count);
		return -1;
	}
	*split = collection;
	return 1;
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

static const LWT_ISO_EDGE *
_lwt_FindEdgeById(const LWT_ISO_EDGE *edges, uint64_t num_edges, LWT_ELEMID edge_id)
{
	for (uint64_t i = 0; i < num_edges; ++i)
	{
		if (edges[i].edge_id == edge_id)
			return &edges[i];
	}
	return NULL;
}

/*
 * Check if geom has a non-boundary intersection with any edge other than myself.
 * Returns 1 if crossing (and populates crossing_id / locinfo when non-NULL),
 * 0 if clean, -1 on backend/corrupt error (lwerror already invoked).
 */
static int
_lwt_FindCrossingEdgeInCandidates(const LWLINE *geom,
				  LWT_ELEMID myself,
				  LWT_ELEMID *crossing_id,
				  char *locinfo,
				  size_t locinfo_size,
				  const LWT_ELEMID *cosnapped,
				  uint64_t num_cosnapped,
				  const LWT_ISO_EDGE *edges,
				  uint64_t num_edges)
{
	for (uint64_t i = 0; i < num_edges; ++i)
	{
		const LWT_ISO_EDGE *edge = &edges[i];
		LWT_ELEMID edge_id = edge->edge_id;

		if (edge_id == myself || _lwt_IdInList(edge_id, cosnapped, num_cosnapped))
			continue;

		if (!edge->geom)
		{
			lwerror("Edge %" LWTFMT_ELEMID " has NULL geometry!", edge_id);
			return -1;
		}

		/* check if the edge has a non-boundary-boundary intersection with our edge */
		lwt_intersection_witness witness = {0};
		bool has_witness = locinfo && locinfo_size > 0;
		if (_lwt_non_boundary_intersection(edge->geom, geom, has_witness ? &witness : NULL))
		{
			if (crossing_id)
				*crossing_id = edge_id;
			if (has_witness)
				_lwt_describe_intersection(
				    &witness, edge->geom->points, geom->points, locinfo, locinfo_size);
			return 1;
		}

		LWDEBUGF(2, "Edge %" LWTFMT_ELEMID " analysis completed, it does no harm", edge_id);
	}
	LWDEBUGF(1, "No edge crossing detected among the %" PRIu64 " candidate edges", num_edges);

	return 0;
}

static int
_lwt_FindCrossingEdge_cosnapped(LWT_TOPOLOGY *topo,
				const LWLINE *geom,
				LWT_ELEMID myself,
				LWT_ELEMID *crossing_id,
				char *locinfo,
				size_t locinfo_size,
				const LWT_ELEMID *cosnapped,
				uint64_t num_cosnapped,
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
	if (locinfo && locinfo_size > 0)
		locinfo[0] = '\0';

	edges = lwt_be_getEdgeWithinBox2D(topo, edgebox, &num_edges, LWT_COL_EDGE_ALL, 0);
	LWDEBUGF(1, "lwt_be_getEdgeWithinBox2D returned %" PRIu64 " edges", num_edges);
	if (num_edges == UINT64_MAX)
	{
		PGTOPO_BE_ERROR();
		return -1;
	}
	int status = _lwt_FindCrossingEdgeInCandidates(
	    geom, myself, crossing_id, locinfo, locinfo_size, cosnapped, num_cosnapped, edges, num_edges);
	if (edges)
		_lwt_release_edges(edges, num_edges);
	return status;
}

static int
_lwt_FindCrossingEdge(LWT_TOPOLOGY *topo,
		      const LWLINE *geom,
		      LWT_ELEMID myself,
		      LWT_ELEMID *crossing_id,
		      char *locinfo,
		      size_t locinfo_size)
{ return _lwt_FindCrossingEdge_cosnapped(topo, geom, myself, crossing_id, locinfo, locinfo_size, NULL, 0, NULL); }

/*
 * ValidateTopology tests node/edge incidence with GEOS. Its orientation
 * predicate can see a node on a segment whose exact orientation is nonzero
 * when the displacement is too small for GEOS to distinguish.
 * Keep legacy rounded-side hits for snapping and motion checks, where
 * the loader can repair them. They cannot alone justify refusing a split.
 */
static bool
_lwt_PointOnEdgeSegment(const POINT2D *a, const POINT2D *b, const POINT2D *pt, bool include_rounded_side)
{
	if (P2D_SAME_STRICT(a, b) || !lwt_pt_in_extent(a, b, pt))
		return false;
	if ((include_rounded_side && lw_segment_side(a, b, pt) == 0) || lwt_segment_side_robust(a, b, pt) == 0)
		return true;
	lwgeom_geos_init(lwnotice);
	return GEOSOrientationIndex_r(lwgeom_geos_context(), a->x, a->y, b->x, b->y, pt->x, pt->y) == 0;
}

static bool
_lwt_LinePassesThroughPoint(const POINTARRAY *points, const POINT2D *pt, bool include_rounded_side)
{
	for (uint32_t i = 1; i < points->npoints; ++i)
	{
		if (_lwt_PointOnEdgeSegment(
			getPoint2d_cp(points, i - 1), getPoint2d_cp(points, i), pt, include_rounded_side))
			return true;
	}
	return false;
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
 * Return true on crossing or error, false if everything is fine.
 */
static bool
_lwt_EdgeCrosses_cosnapped(LWT_TOPOLOGY *topo,
			   LWT_ELEMID start_node,
			   LWT_ELEMID end_node,
			   const LWLINE *geom,
			   LWT_ELEMID myself,
			   const LWT_ELEMID *cosnapped,
			   uint64_t num_cosnapped,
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
		return true;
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
			return true;
		}

		getPoint2d_p(node->geom->point, 0, &p);
		if (_lwt_LinePassesThroughPoint(geom->points, &p, true))
		{
			char x[OUT_DOUBLE_BUFFER_SIZE], y[OUT_DOUBLE_BUFFER_SIZE];
			lwprint_double(p.x, OUT_MAX_DIGITS, x);
			lwprint_double(p.y, OUT_MAX_DIGITS, y);
			snprintf(locinfo, sizeof(locinfo), " at POINT(%s %s)", x, y);
			_lwt_release_nodes(nodes, num_nodes);
			lwerror("SQL/MM Spatial exception - geometry crosses a node%s", locinfo);
			return true;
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
						search_box);
	if (cross < 0)
		return true;
	if (cross > 0)
	{
		_lwt_ReportEdgeCrossing(crossing_id, locinfo);
		return true;
	}

	return false;
}

static bool
_lwt_EdgeCrosses(LWT_TOPOLOGY *topo, LWT_ELEMID start_node, LWT_ELEMID end_node, const LWLINE *geom, LWT_ELEMID myself)
{ return _lwt_EdgeCrosses_cosnapped(topo, start_node, end_node, geom, myself, NULL, 0, NULL); }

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

	/* A closed topology edge still has its start/end node as boundary.
	 * The mod-2 rule would classify a permitted touch at that shared
	 * node as a collision with the edge interior. Non-shared nodes are
	 * checked separately by the motion sweep. */
	relate = GEOSRelateBoundaryNodeRule_r(lwgeom_geos_context(), motion_poly_g, geom_g, GEOSRELATE_BNR_ENDPOINT);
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
			  LWT_ELEMID snap_node_id,
			  const POINT2D *snap_pt,
			  const LWT_ISO_EDGE *const *existing_edges,
			  size_t n_existing,
			  const LWT_ELEMID *cosnap_ids,
			  size_t n_cosnap,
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
		if (!_lwt_ComputeChangedEdgeBoxes(oldedge->points, newedge->points, NULL, &mbox))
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

		if (_lwt_ptarray_contains_point_robust(newedge->points, pt, false) == LW_BOUNDARY)
			hit = 1;
		else if (check_all_nodes_in_motion)
		{
			if (motion_poly_g)
				hit = _lwt_MotionPolyRelatesDisjoint(
				    motion_poly_g, lwpoint_as_lwgeom(node->geom), "FF*F*****");
		}
		else
		{
			/* An open edge can wind around a node more than once. */
			int old_wn = 0, new_wn = 0;
			if (_lwt_ptarray_winding_robust(oldedge->points, pt, &old_wn) ||
			    _lwt_ptarray_winding_robust(newedge->points, pt, &new_wn) || old_wn != new_wn ||
			    (motion_range && node->containing_face != -1 &&
			     _lwt_ptarray_contains_point_robust(motion_range, pt, true) != LW_OUTSIDE))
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
			if (_lwt_IdInList(e->edge_id, cosnap_ids, n_cosnap))
				continue;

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
					 0,
					 NULL,
					 NULL,
					 0,
					 NULL,
					 0,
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

	has_mbox = _lwt_ComputeChangedEdgeBoxes(oldedge->points, newedge->points, NULL, &mbox);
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

static int _lwt_FirstDistinctVertex2D(const POINTARRAY *pa, const POINT2D *ref, int from, int dir, POINT2D *op);

static LWLINE *
_lwt_SnapLineEndpointsToNodes(const LWLINE *geom,
			      bool snap_start,
			      const POINT2D *start_pt,
			      bool snap_end,
			      const POINT2D *end_pt,
			      bool check_simple)
{
	LWLINE *snapped = lwgeom_as_lwline(lwgeom_clone_deep(lwline_as_lwgeom(geom)));
	POINT2D p0, pn;
	POINT4D p4d;

	if (!snapped)
		return NULL;

	if (snap_start)
	{
		getPoint4d_p(snapped->points, 0, &p4d);
		p4d.x = start_pt->x;
		p4d.y = start_pt->y;
		ptarray_set_point4d(snapped->points, 0, &p4d);
	}
	if (snap_end)
	{
		uint32_t last = snapped->points->npoints - 1;
		getPoint4d_p(snapped->points, last, &p4d);
		p4d.x = end_pt->x;
		p4d.y = end_pt->y;
		ptarray_set_point4d(snapped->points, last, &p4d);
	}

	ptarray_remove_repeated_points_in_place(snapped->points, 0.0, 2);
	getPoint2d_p(snapped->points, 0, &p0);
	if (snapped->points->npoints < 2 || !_lwt_FirstDistinctVertex2D(snapped->points, &p0, 0, 1, &pn))
	{
		lwline_free(snapped);
		lwerror("Invalid edge (no two distinct vertices exist)");
		return NULL;
	}

	lwgeom_refresh_bbox(lwline_as_lwgeom(snapped));

	if (check_simple && !lwgeom_is_simple(lwline_as_lwgeom(snapped)))
	{
		lwline_free(snapped);
		lwerror("SQL/MM Spatial exception - curve not simple");
		return NULL;
	}

	return snapped;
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
	POINT2D snap_start_pt = {0, 0}, snap_end_pt = {0, 0};
	bool snap_start = false, snap_end = false;
	LWLINE *snapped = NULL;
	const LWLINE *work_geom = geom;

	/* NOT IN THE SPECS:
	 * A closed edge is never isolated (as it forms a face)
	 */
	if (startNode == endNode)
	{
		lwerror("Closed edges would not be isolated, try lwt_AddEdgeNewFaces");
		return -1;
	}

	if (!geom || !geom->points || geom->points->npoints < 2)
	{
		lwerror("Invalid edge: less than 2 vertices");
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
					if (topo->precision > 0 && distance2d_pt_pt(&p1, &p2) <= topo->precision)
					{
						snap_start = true;
						snap_start_pt = p2;
					}
					else
					{
						_lwt_release_nodes(endpoints, num_nodes);
						lwerror(
						    "SQL/MM Spatial exception - "
						    "start node not geometry start point.");
						return -1;
					}
				}
			}
			else
			{
				/* m) Check that end point of acurve match end node geoms. */
				getPoint2d_p(geom->points, geom->points->npoints - 1, &p1);
				getPoint2d_p(n->geom->point, 0, &p2);
				if (!P2D_SAME_STRICT(&p1, &p2))
				{
					if (topo->precision > 0 && distance2d_pt_pt(&p1, &p2) <= topo->precision)
					{
						snap_end = true;
						snap_end_pt = p2;
					}
					else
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
	}

	if (num_nodes)
		_lwt_release_nodes(endpoints, num_nodes);

	if (snap_start || snap_end)
	{
		snapped = _lwt_SnapLineEndpointsToNodes(
		    geom, snap_start, &snap_start_pt, snap_end, &snap_end_pt, !skipISOChecks);
		if (!snapped)
			return -1;
		work_geom = snapped;
	}

	if (!skipISOChecks)
	{
		if (_lwt_EdgeCrosses(topo, startNode, endNode, work_geom, 0))
		{
			if (snapped)
				lwline_free(snapped);
			return -1;
		}
	}

	/*
	 * All checks passed, time to prepare the new edge
	 */

	newedge.edge_id = lwt_be_getNextEdgeId(topo);
	if (newedge.edge_id == -1)
	{
		if (snapped)
			lwline_free(snapped);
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
	newedge.geom = (LWLINE *)work_geom; /* const cast.. */

	int ret = lwt_be_insertEdges(topo, &newedge, 1);
	if (snapped)
		lwline_free(snapped);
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

static LWCOLLECTION *
_lwt_SplitLineAtSegmentPoint(const LWLINE *line,
			     const POINT4D *pt_in,
			     uint32_t seg,
			     double snap_tol,
			     double max_offset,
			     LWPOINT **out_node_pt)
{
	const POINTARRAY *ipa = line ? line->points : NULL;
	POINT4D p1, p2, pt_interp;
	POINTARRAY *pa1, *pa2, *npa;
	LWCOLLECTION *col;
	int hasz, hasm;
	uint32_t split_idx = 0;
	bool split_at_vertex = false;

	*out_node_pt = NULL;
	if (!ipa || ipa->npoints < 2 || seg >= ipa->npoints - 1)
		return NULL;

	hasz = FLAGS_GET_Z(ipa->flags);
	hasm = FLAGS_GET_M(ipa->flags);
	getPoint4d_p(ipa, seg, &p1);
	getPoint4d_p(ipa, seg + 1, &p2);
	/* closest_point_on_segment treats sub-tolerance segments as points.
	 * A proper crossing can still be interior to such a segment. */
	if (max_offset > 0.0 || (FP_EQUALS(p1.x, p2.x) && FP_EQUALS(p1.y, p2.y)))
	{
		double offset = lw_pt_seg_project_2d(pt_in, &p1, &p2, &pt_interp, NULL);
		/* Interpolate Z/M without collapsing two ordered cuts back to one XY. */
		if (max_offset > 0.0)
		{
			if (!(offset <= max_offset))
				return NULL;
			pt_interp.x = pt_in->x;
			pt_interp.y = pt_in->y;
		}
	}
	else
		closest_point_on_segment(pt_in, &p1, &p2, &pt_interp);
	if (!hasz)
		pt_interp.z = pt_in->z;
	if (!hasm)
		pt_interp.m = pt_in->m;

	const POINT2D *start2d = getPoint2d_cp(ipa, 0);
	const POINT2D *end2d = getPoint2d_cp(ipa, ipa->npoints - 1);
	if (p2d_same((const POINT2D *)&pt_interp, start2d) || p2d_same((const POINT2D *)&pt_interp, end2d) ||
	    (snap_tol > 0.0 &&
	     ((seg == 0 && distance2d_pt_pt((const POINT2D *)&pt_interp, start2d) <= snap_tol) ||
	      (seg + 1 == ipa->npoints - 1 && distance2d_pt_pt((const POINT2D *)&pt_interp, end2d) <= snap_tol))))
		return NULL;

	if (seg > 0)
	{
		const POINT2D *v0 = getPoint2d_cp(ipa, seg);
		if (p2d_same((const POINT2D *)&pt_interp, v0) ||
		    (snap_tol > 0.0 && distance2d_pt_pt((const POINT2D *)&pt_interp, v0) <= snap_tol))
		{
			split_idx = seg;
			split_at_vertex = true;
		}
	}
	if (!split_at_vertex && seg + 1 < ipa->npoints - 1)
	{
		const POINT2D *v1 = getPoint2d_cp(ipa, seg + 1);
		if (p2d_same((const POINT2D *)&pt_interp, v1) ||
		    (snap_tol > 0.0 && distance2d_pt_pt((const POINT2D *)&pt_interp, v1) <= snap_tol))
		{
			split_idx = seg + 1;
			split_at_vertex = true;
		}
	}

	if (split_at_vertex)
	{
		getPoint4d_p(ipa, split_idx, &pt_interp);
		pa1 = ptarray_construct_empty(hasz, hasm, split_idx + 1);
		for (uint32_t i = 0; i <= split_idx; i++)
		{
			getPoint4d_p(ipa, i, &p1);
			ptarray_append_point(pa1, &p1, LW_FALSE);
		}
		pa2 = ptarray_construct_empty(hasz, hasm, ipa->npoints - split_idx);
		for (uint32_t i = split_idx; i < ipa->npoints; i++)
		{
			getPoint4d_p(ipa, i, &p1);
			ptarray_append_point(pa2, &p1, LW_FALSE);
		}
	}
	else
	{
		pa1 = ptarray_construct_empty(hasz, hasm, seg + 2);
		for (uint32_t i = 0; i <= seg; i++)
		{
			getPoint4d_p(ipa, i, &p1);
			ptarray_append_point(pa1, &p1, LW_FALSE);
		}
		ptarray_append_point(pa1, &pt_interp, LW_FALSE);

		pa2 = ptarray_construct_empty(hasz, hasm, ipa->npoints - seg);
		ptarray_append_point(pa2, &pt_interp, LW_FALSE);
		for (uint32_t i = seg + 1; i < ipa->npoints; i++)
		{
			getPoint4d_p(ipa, i, &p1);
			ptarray_append_point(pa2, &p1, LW_FALSE);
		}
	}

	npa = ptarray_construct(hasz, hasm, 1);
	ptarray_set_point4d(npa, 0, &pt_interp);
	*out_node_pt = lwpoint_construct(line->srid, NULL, npa);

	col = lwcollection_construct_empty(COLLECTIONTYPE, line->srid, hasz, hasm);
	lwcollection_add_lwgeom(col, lwline_as_lwgeom(lwline_construct(line->srid, NULL, pa1)));
	lwcollection_add_lwgeom(col, lwline_as_lwgeom(lwline_construct(line->srid, NULL, pa2)));
	return col;
}

static bool
_lwt_UpdateSplitEdge(LWT_TOPOLOGY *topo, const LWT_ISO_EDGE *edge, const LWT_ISO_EDGE *update, int fields)
{
	int count = lwt_be_updateEdges(topo, edge, LWT_COL_EDGE_EDGE_ID, update, fields, NULL, 0);
	if (count == -1)
		PGTOPO_BE_ERROR();
	else if (!count)
		lwerror("Edge being split (%" LWTFMT_ELEMID ") disappeared during operations?", edge->edge_id);
	else if (count > 1)
		lwerror("More than a single edge found with id %" LWTFMT_ELEMID " !", edge->edge_id);
	return count != -1 && count != 0 && count <= 1;
}

static LWT_ELEMID
_lwt_ModEdgeSplitApply(LWT_TOPOLOGY *topo,
		       const LWT_ISO_EDGE *oldedge,
		       LWPOINT *pt,
		       LWPOINT *snapped_pt,
		       LWCOLLECTION *split_col,
		       bool use_point_z,
		       LWT_EdgeHistory *history,
		       LWT_ELEMID *new_edge_id,
		       LWT_ELEMID isolated_node)
{
	LWT_ISO_NODE node;
	const LWGEOM *oldedge_geom;
	const LWGEOM *newedge_geom;
	LWT_ISO_EDGE newedge1 = {0};
	LWT_ISO_EDGE updedge = {0};
	int ret;

	oldedge_geom = split_col->geoms[0];
	newedge_geom = split_col->geoms[1];
	((LWGEOM *)oldedge_geom)->srid = split_col->srid;
	((LWGEOM *)newedge_geom)->srid = split_col->srid;

	/*
	 * Splitting makes each old endpoint a non-endpoint of the opposite
	 * child. Even a split at an existing vertex can expose an unresolved
	 * interior hit of this kind.
	 */
	if (oldedge->start_node != oldedge->end_node)
	{
		lwgeom_geos_init(lwnotice);
		const POINTARRAY *points = oldedge->geom->points;
		for (uint32_t end = 0; end < 2; ++end)
		{
			const POINT2D *endpoint = getPoint2d_cp(points, end ? points->npoints - 1 : 0);
			const LWLINE *child = lwgeom_as_lwline(split_col->geoms[1 - end]);
			if (child && _lwt_LinePassesThroughPoint(child->points, endpoint, false))
			{
				if (snapped_pt)
					lwpoint_free(snapped_pt);
				lwerror("SQL/MM Spatial exception - split edge crosses its former endpoint node");
				return -1;
			}
		}
	}

	/* A split at an existing isolated node only changes its face reference. */
	node.node_id = isolated_node ? isolated_node : -1;
	node.containing_face = -1; /* means not-isolated */
	node.geom = use_point_z || !snapped_pt ? pt : snapped_pt;
	if (use_point_z && snapped_pt)
		_lwt_SetSplitNode(split_col, node.geom);
	ret = isolated_node ? lwt_be_updateNodesById(topo, &node, 1, LWT_COL_NODE_CONTAINING_FACE)
			    : lwt_be_insertNodes(topo, &node, 1);
	if (snapped_pt)
		lwpoint_free(snapped_pt);
	if (ret != 1)
	{
		PGTOPO_BE_ERROR();
		return -1;
	}
	if (node.node_id == -1)
	{
		lwerror(
		    "Backend coding error: "
		    "insertNodes callback did not return node_id");
		return -1;
	}

	/* Insert the new edge */
	newedge1.edge_id = lwt_be_getNextEdgeId(topo);
	if (newedge1.edge_id == -1)
	{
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
	if (!newedge1.geom)
	{
		lwerror("first geometry in lwgeom_split output is not a line");
		return -1;
	}
	ret = lwt_be_insertEdges(topo, &newedge1, 1);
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

	/* Update the old edge */
	updedge.geom = lwgeom_as_lwline(oldedge_geom);
	if (!updedge.geom)
	{
		lwerror("second geometry in lwgeom_split output is not a line");
		return -1;
	}
	updedge.next_left = newedge1.edge_id;
	updedge.end_node = node.node_id;
	if (!_lwt_UpdateSplitEdge(
		topo, oldedge, &updedge, LWT_COL_EDGE_GEOM | LWT_COL_EDGE_NEXT_LEFT | LWT_COL_EDGE_END_NODE))
		return -1;

	/* Update all next edge references to match new layout (ST_ModEdgeSplit) */
	if (_lwt_RemapSplitEdgeEndLinks(topo, oldedge->edge_id, oldedge->end_node, newedge1.edge_id) < 0)
		return -1;

	/* Update TopoGeometries composition */
	ret = lwt_be_updateTopoGeomEdgeSplit(topo, oldedge->edge_id, newedge1.edge_id, -1);
	if (!ret)
	{
		PGTOPO_BE_ERROR();
		return -1;
	}

	if (history)
	{
		_lwt_EdgeHistoryRecordCreated(history, newedge1.edge_id);
		_lwt_EdgeHistoryRecordSplit(history, oldedge->edge_id, oldedge->edge_id, 1, newedge1.edge_id, 1);
	}
	if (new_edge_id)
		*new_edge_id = newedge1.edge_id;

	return node.node_id;
}

static LWT_ELEMID
_lwt_ModEdgeSplit_internal(LWT_TOPOLOGY *topo,
			   LWT_ELEMID edge,
			   LWPOINT *pt,
			   int skipISOChecks,
			   LWT_EdgeHistory *history)
{
	LWT_ISO_EDGE *oldedge = NULL;
	LWCOLLECTION *split_col;
	LWPOINT *snapped_pt = NULL;
	LWT_ELEMID node_id;

	split_col = _lwt_EdgeSplit(topo, edge, pt, skipISOChecks, 0, &oldedge, &snapped_pt);
	if (!split_col)
		return -1; /* should have raised an exception */

	node_id = _lwt_ModEdgeSplitApply(topo, oldedge, pt, snapped_pt, split_col, false, history, NULL, 0);
	_lwt_release_edges(oldedge, 1);
	lwcollection_free(split_col);
	return node_id;
}

LWT_ELEMID
lwt_ModEdgeSplit(LWT_TOPOLOGY *topo, LWT_ELEMID edge, LWPOINT *pt, int skipISOChecks)
{ return _lwt_ModEdgeSplit_internal(topo, edge, pt, skipISOChecks, NULL); }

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
		lwcollection_free(split_col);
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
		return -1;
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

struct LWT_ORIENT_ACC_T {
	mpf_t sum;
	mpf_t tmp;
	mpf_t x0;
	mpf_t x;
	mpf_t dy;
	const POINT2D *p1;
	const POINT2D *p2;
	uint64_t count;
	bool initialized;
};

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

LWT_ORIENT_ACC *
_lwt_orient_acc_new(void)
{
	LWT_ORIENT_ACC *acc = lwalloc(sizeof(LWT_ORIENT_ACC));
	_lwt_orient_acc_init(acc);
	return acc;
}

void
_lwt_orient_acc_free(LWT_ORIENT_ACC *acc)
{
	_lwt_orient_acc_clear(acc);
	lwfree(acc);
}

bool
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
		/*
		 * A difference of two finite doubles can span from the
		 * smallest subnormal bit up through DBL_MAX_EXP. Allow
		 * twice that span for a product and 64 extra bits for the
		 * sum. At fixed 64-bit precision, rotating the same ring
		 * can change its winding when tiny residuals cancel.
		 */
		const mp_bitcnt_t precision = 2 * (DBL_MAX_EXP - DBL_MIN_EXP + DBL_MANT_DIG + 1) + 64;
		mpf_init2(acc->sum, precision);
		mpf_init2(acc->tmp, precision);
		mpf_init2(acc->x0, precision);
		mpf_init2(acc->x, precision);
		mpf_init2(acc->dy, precision);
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

int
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

static void
_lwt_release_ring_edges(LWT_ISO_EDGE *ring_edges, uint64_t numedges, LWT_ELEMID unowned_edge_id)
{
	if (unowned_edge_id > 0)
	{
		for (uint64_t i = 0; i < numedges; ++i)
		{
			if (ring_edges[i].edge_id == unowned_edge_id)
			{
				ring_edges[i].geom = NULL;
				break;
			}
		}
	}
	_lwt_release_edges(ring_edges, numedges);
}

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
			 bool replace_is_new,
			 int *isccw,
			 GBOX *ringbox)
{
	LWT_ELEMID *edge_ids;
	uint64_t numedges, i;
	LWT_ISO_EDGE *ring_edges = NULL;
	LWT_ISO_EDGE stack_edge[1];
	bool saw_replaced = false;
	bool stack_only = false;
	POINTARRAY *full_ring_pa = NULL;

	/* Construct a polygon using edges of the ring */
	numedges = num_signed_edge_ids;
	edge_ids = lwalloc(sizeof(LWT_ELEMID) * num_signed_edge_ids);
	for (i = 0; i < num_signed_edge_ids; ++i)
		edge_ids[i] = llabs(signed_edge_ids[i]);
	_lwt_sort_unique_elemids(edge_ids, &numedges);

	if (replace_is_new && replace_edge_id > 0 && replace_edge)
	{
		uint64_t w = 0;
		for (i = 0; i < numedges; ++i)
		{
			if (edge_ids[i] == replace_edge_id)
				saw_replaced = true;
			else
				edge_ids[w++] = edge_ids[i];
		}
		numedges = w;
	}

	if (numedges > 0)
	{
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
			lwerror(
			    "Unexpected error: %" LWTFMT_ELEMID " edges found when expecting %" PRIu64, i, numedges);
			return NULL;
		}
		if (saw_replaced)
		{
			LWT_ISO_EDGE *merged = lwalloc(sizeof(LWT_ISO_EDGE) * (numedges + 1));
			memcpy(merged, ring_edges, sizeof(LWT_ISO_EDGE) * numedges);
			lwfree(ring_edges);
			memset(&merged[numedges], 0, sizeof(LWT_ISO_EDGE));
			merged[numedges].edge_id = replace_edge_id;
			merged[numedges].geom = replace_edge;
			ring_edges = merged;
			numedges++;
		}
	}
	else
	{
		lwfree(edge_ids);
		if (!saw_replaced)
		{
			lwerror("Unexpected error: empty ring edge list");
			return NULL;
		}
		memset(stack_edge, 0, sizeof(stack_edge));
		stack_edge[0].edge_id = replace_edge_id;
		stack_edge[0].geom = replace_edge;
		ring_edges = stack_edge;
		numedges = 1;
		stack_only = true;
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
				LWT_ELEMID eid = ring_edges[i].edge_id;
				if (!stack_only)
					_lwt_release_ring_edges(
					    ring_edges, numedges, replace_is_new ? replace_edge_id : 0);
				lwerror("Could not calculate bounding box of edge %" LWTFMT_ELEMID, eid);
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
	if (numedges > 1)
		qsort(ring_edges, numedges, sizeof(LWT_ISO_EDGE), _lwt_compare_edge_id);
	LWT_ISO_EDGE *replaced_slot = NULL;
	LWLINE *orig_replaced_geom = NULL;
	int ring_isccw = 0;
	if (replace_edge && !replace_is_new)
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
	if (!stack_only)
		_lwt_release_ring_edges(ring_edges, numedges, replace_is_new ? replace_edge_id : 0);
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
_lwt_MakeRingShellWithEdge(LWT_TOPOLOGY *topo,
			   LWT_ELEMID *signed_edge_ids,
			   uint64_t num_signed_edge_ids,
			   LWT_ELEMID replace_edge_id,
			   LWLINE *replace_edge,
			   bool replace_is_new,
			   int *isccw,
			   GBOX *ringbox)
{
	POINTARRAY *full_ring_pa = _lwt_BuildRingPointArray(
	    topo, signed_edge_ids, num_signed_edge_ids, replace_edge_id, replace_edge, replace_is_new, isccw, ringbox);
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
	POINTARRAY *full_ring_pa = _lwt_BuildRingPointArray(
	    topo, signed_edge_ids, num_signed_edge_ids, replace_edge_id, replace_edge, false, isccw, NULL);
	if (!full_ring_pa)
		return -1;

	ptarray_free(full_ring_pa);
	return 0;
}

typedef struct {
	LWT_ELEMID *ids[2];
	size_t count[2];
} LWT_EdgeEndSkips;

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
			  edgeend *epan,
			  const LWT_EdgeEndSkips *skip)
{
	edgeend *other_span = isclosed ? epan : NULL;
	edgeend *other_epan = isclosed ? span : NULL;

	if (_lwt_InitEdgeEndByLine(span, epan, edge, p1, p2))
		return -1;
	if (_lwt_FindAdjacentEdges_skip(topo, start_node, span, other_span, edge_id, skip->ids[0], skip->count[0]) < 0)
		return -1;
	if (_lwt_FindAdjacentEdges_skip(topo, end_node, epan, other_epan, edge_id, skip->ids[1], skip->count[1]) < 0)
		return -1;
	return 0;
}

static int
_lwt_EdgeMoveWillChangeAdjacentEdges(LWT_TOPOLOGY *topo,
				     const LWT_ISO_EDGE *edge,
				     LWLINE *oldedge,
				     LWLINE *newedge,
				     const LWT_EdgeEndSkips *skip)
{
	const LWT_EdgeEndSkips none = {0};
	LWT_ELEMID edge_id = edge->edge_id, start_node = edge->start_node, end_node = edge->end_node;
	POINT2D p1, p2, pt;
	int isclosed = start_node == end_node;
	edgeend span_pre, epan_pre;
	edgeend span_post, epan_post;

	if (!skip)
		skip = &none;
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
		topo, start_node, end_node, isclosed, edge_id, oldedge, &p1, &p2, &span_pre, &epan_pre, skip) < 0)
		return -1;

	/* As in ChangeEdgeGeom, only a surviving ring has a winding.
	 * A reused half can consume the only neighbour at an end. */
	if (!isclosed && edge->face_left != edge->face_right && span_pre.nextCW == span_pre.nextCCW &&
	    epan_pre.nextCW == epan_pre.nextCCW && (!skip->count[0] || span_pre.nextCW) &&
	    (!skip->count[1] || epan_pre.nextCW))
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
		topo, start_node, end_node, isclosed, edge_id, newedge, &p1, &p2, &span_post, &epan_post, skip) < 0)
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

typedef struct {
	LWT_ELEMID newface_id;
	GBOX newface_mbr;
	bool has_newface_mbr;
	LWPOLY *shell;
	LWT_ELEMID *active_edges;
	uint64_t num_active_edges;
	LWT_ELEMID used_sedge;
	int newface_outside;
	int skip_other_mbr;
} LWT_PreparedFaceSplit;

typedef struct {
	LWT_ELEMID edge_id;
	int fields;
	LWT_ELEMID next_left;
	LWT_ELEMID next_right;
	LWT_ELEMID face_left;
	LWT_ELEMID face_right;
} LWT_PendingEdgeUpdate;

static void
_lwt_PreparedFaceSplitFree(LWT_PreparedFaceSplit *prep)
{
	if (prep && prep->shell)
	{
		lwpoly_free(prep->shell);
		prep->shell = NULL;
	}
}

/*
 * Prepare a split face using a pre-walked ring (and optional equal-length
 * opposite ring for tie-breaking toward CCW), inserting the new face
 * record without yet updating edges or isolated nodes.
 */
static LWT_ELEMID
_lwt_PrepareFaceSplitWithRing(LWT_TOPOLOGY *topo,
			      LWT_ELEMID sedge,
			      LWT_ELEMID face,
			      int mbr_only,
			      bool prefer_ccw,
			      LWT_ELEMID *signed_edge_ids,
			      uint64_t num_signed_edge_ids,
			      LWT_ELEMID *alt_signed_edge_ids,
			      LWT_ELEMID replace_edge_id,
			      LWLINE *replace_edge,
			      bool replace_is_new,
			      LWT_ELEMID *out_used_sedge,
			      int *skip_other_mbr,
			      LWT_PreparedFaceSplit *prep)
{
	uint64_t i;
	LWT_ELEMID *active_edges = signed_edge_ids;
	LWT_ELEMID active_sedge = sedge;

	memset(prep, 0, sizeof(*prep));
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
	LWPOLY *shell = _lwt_MakeRingShellWithEdge(
	    topo, active_edges, num_signed_edge_ids, replace_edge_id, replace_edge, replace_is_new, &isccw, &ringbox);
	if (!shell)
	{
		/* ring_edges should be NULL */
		lwerror("Could not create ring shell: %s", lwt_be_lastErrorMessage(topo->be_iface));
		return -2;
	}
	LWDEBUGF(1, "Ring of edge %" LWTFMT_ELEMID " is %sclockwise", active_sedge, isccw ? "counter" : "");

	/* If both sides of a split have equal ring length and this side is CW,
	 * switch to the opposite CCW side when requested (universe or shorter-ring mode).
	 */
	if (!mbr_only && (face == 0 || prefer_ccw) && !isccw && alt_signed_edge_ids)
	{
		int alt_isccw = 0;
		GBOX alt_ringbox;
		LWPOLY *alt_shell = _lwt_MakeRingShellWithEdge(topo,
							       alt_signed_edge_ids,
							       num_signed_edge_ids,
							       replace_edge_id,
							       replace_edge,
							       replace_is_new,
							       &alt_isccw,
							       &alt_ringbox);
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
		oldface = lwt_be_getFaceById(topo, &face, &nfaces, !isccw ? LWT_COL_FACE_ALL : LWT_COL_FACE_MBR);
		if (nfaces == UINT64_MAX)
		{
			lwpoly_free(shell); /* NOTE: owns shellbox */
			PGTOPO_BE_ERROR();
			return -2;
		}
		if (nfaces != 1)
		{
			if (oldface)
				_lwt_release_faces(oldface, nfaces);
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
				prep->skip_other_mbr = 1;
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

	prep->newface_mbr = ringbox;
	if (face != 0 && !isccw)
	{
		LWDEBUG(1, "New face is on the outside of the ring, updating rings in former shell");
		prep->newface_outside = 1;
		prep->has_newface_mbr = false;
	}
	else
	{
		LWDEBUG(1, "New face is on the inside of the ring, updating forward edges in new ring");
		prep->newface_outside = 0;
		prep->has_newface_mbr = true;
	}

	prep->newface_id = newface.face_id;
	prep->shell = shell;
	prep->active_edges = active_edges;
	prep->num_active_edges = num_signed_edge_ids;
	prep->used_sedge = active_sedge;
	return newface.face_id;
}

static int
_lwt_ApplyFaceSplitToFacePrimitives(LWT_TOPOLOGY *topo,
				    LWT_ELEMID face,
				    LWT_PreparedFaceSplit *prep,
				    LWT_ELEMID skip_edge_id,
				    LWT_PendingEdgeUpdate *pending,
				    int num_pending)
{
	uint64_t numfaceedges, i;
	LWT_ISO_EDGE *edges;
	const GBOX *shellbox = &prep->newface_mbr;
	const GBOX *facebox = prep->has_newface_mbr ? &prep->newface_mbr : NULL;
	const POINTARRAY *pa = prep->shell->rings[0];

	/* Update edges bounding the old face */
	/* (1) fetch all edges where left_face or right_face is = oldface */
	int fields = LWT_COL_EDGE_EDGE_ID | LWT_COL_EDGE_FACE_LEFT | LWT_COL_EDGE_FACE_RIGHT | LWT_COL_EDGE_GEOM;
	numfaceedges = 1;
	edges = lwt_be_getEdgeByFace(topo, &face, &numfaceedges, fields, facebox);
	if (numfaceedges == UINT64_MAX)
	{
		_lwt_PreparedFaceSplitFree(prep);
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

		_lwt_RingEdgeIndexInit(&ring_index, prep->active_edges, prep->num_active_edges);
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

			if (skip_edge_id > 0 && e->edge_id == skip_edge_id)
				continue;

			/* On the boundary, the direction of traversal determines the side. */
			ring_mask = _lwt_RingEdgeIndexLookup(&ring_index, e->edge_id);
			if (ring_mask)
			{
				sides[i] = ring_mask;
			}
			else
			{
				/* Check if the edge is inside the new face */
				if (!getPoint2d_p(e->geom->points, 0, &ep))
				{
					LWT_ELEMID edge_id = e->edge_id;
					_lwt_RingEdgeIndexFree(&ring_index);
					_lwt_PreparedFaceSplitFree(prep);
					lwfree(sides);
					_lwt_release_edges(edges, numfaceedges);
					lwerror("Edge %" LWTFMT_ELEMID " is empty", edge_id);
					return -2;
				}

				contains = gbox_contains_point2d(shellbox, &ep) == LW_TRUE ? LW_INSIDE : LW_OUTSIDE;
				contains = contains == LW_INSIDE ? _lwt_ptarray_contains_point_robust(pa, &ep, true)
								 : contains;

				LWDEBUGF(1,
					 "Edge %" LWTFMT_ELEMID " first point %s new ring",
					 e->edge_id,
					 (contains == LW_INSIDE    ? "inside"
					  : contains == LW_OUTSIDE ? "outside"
								   : "on boundary of"));

				/* (2.2) skip edges (NOT, if newface_outside) contained in ring */
				if (prep->newface_outside)
				{
					if (contains != LW_OUTSIDE)
					{
						LWDEBUGF(1,
							 "Edge %" LWTFMT_ELEMID
							 " not outside of the new ring, not updating it",
							 e->edge_id);
						continue;
					}
				}
				else
				{
					if (contains != LW_INSIDE)
					{
						LWDEBUGF(1,
							 "Edge %" LWTFMT_ELEMID
							 " not inside the new ring, not updating it",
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

			if (sides[i] && pending)
			{
				for (int k = 0; k < num_pending; ++k)
				{
					if (pending[k].edge_id != e->edge_id)
						continue;
					if ((sides[i] & LWT_RING_EDGE_FWD) &&
					    !(pending[k].fields & LWT_COL_EDGE_FACE_LEFT))
					{
						pending[k].fields |= LWT_COL_EDGE_FACE_LEFT;
						pending[k].face_left = prep->newface_id;
					}
					if ((sides[i] & LWT_RING_EDGE_BWD) &&
					    !(pending[k].fields & LWT_COL_EDGE_FACE_RIGHT))
					{
						pending[k].fields |= LWT_COL_EDGE_FACE_RIGHT;
						pending[k].face_right = prep->newface_id;
					}
					sides[i] = 0;
					break;
				}
			}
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
				updates[count].face_left = updates[count].face_right = prep->newface_id;
				++count;
			}
			if (!count)
				continue;
			int ret = lwt_be_updateEdgesById(topo, updates, count, update_fields);
			if (ret != count)
			{
				_lwt_PreparedFaceSplitFree(prep);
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
	LWT_ISO_NODE *nodes = lwt_be_getNodeByFace(topo, &face, &numisonodes, fields, facebox);
	if (numisonodes == UINT64_MAX)
	{
		_lwt_PreparedFaceSplitFree(prep);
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
			int contains = _lwt_ptarray_contains_point_robust(pa, pt, true) == LW_INSIDE;
			LWDEBUGF(1,
				 "Node %" LWTFMT_ELEMID " is %scontained in new ring, newface is %s",
				 n->node_id,
				 contains ? "" : "not ",
				 prep->newface_outside ? "outside" : "inside");
			if (prep->newface_outside)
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
			updated_nodes[nodes_to_update++].containing_face = prep->newface_id;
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
				_lwt_PreparedFaceSplitFree(prep);
				PGTOPO_BE_ERROR();
				return -2;
			}
		}
		lwfree(updated_nodes);
	}

	_lwt_PreparedFaceSplitFree(prep);
	return 0;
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
	LWT_PreparedFaceSplit prep;
	LWT_ELEMID newface_id = _lwt_PrepareFaceSplitWithRing(topo,
							      sedge,
							      face,
							      mbr_only,
							      face == 0,
							      signed_edge_ids,
							      num_signed_edge_ids,
							      alt_signed_edge_ids,
							      0,
							      NULL,
							      false,
							      out_used_sedge,
							      skip_other_mbr,
							      &prep);
	if (newface_id <= 0)
		return newface_id;

	if (_lwt_ApplyFaceSplitToFacePrimitives(topo, face, &prep, 0, NULL, 0) < 0)
		return -2;

	return newface_id;
}

static void
_lwt_AddPendingPrevEdgeUpdate(LWT_PendingEdgeUpdate *pending,
			      int *n_pending,
			      LWT_ELEMID signed_prev,
			      LWT_ELEMID next_edge_val)
{
	LWT_ELEMID edge_id = llabs(signed_prev);
	int field = signed_prev > 0 ? LWT_COL_EDGE_NEXT_LEFT : LWT_COL_EDGE_NEXT_RIGHT;
	LWT_PendingEdgeUpdate *slot = NULL;

	for (int k = 0; k < *n_pending; ++k)
	{
		if (pending[k].edge_id == edge_id)
		{
			slot = &pending[k];
			break;
		}
	}
	if (!slot)
	{
		slot = &pending[(*n_pending)++];
		memset(slot, 0, sizeof(*slot));
		slot->edge_id = edge_id;
	}
	slot->fields |= field;
	if (signed_prev > 0)
		slot->next_left = next_edge_val;
	else
		slot->next_right = next_edge_val;
}

static int
_lwt_FlushPendingEdgeUpdates(LWT_TOPOLOGY *topo, LWT_PendingEdgeUpdate *pending, int n_pending)
{
	LWT_ISO_EDGE upd[2];

	if (n_pending <= 0)
		return 0;

	if (n_pending == 2 && pending[0].fields == pending[1].fields)
	{
		for (int k = 0; k < 2; ++k)
		{
			upd[k].edge_id = pending[k].edge_id;
			upd[k].next_left = pending[k].next_left;
			upd[k].next_right = pending[k].next_right;
			upd[k].face_left = pending[k].face_left;
			upd[k].face_right = pending[k].face_right;
		}
		if (lwt_be_updateEdgesById(topo, upd, 2, pending[0].fields) < 0)
		{
			PGTOPO_BE_ERROR();
			return -1;
		}
		return 0;
	}

	for (int k = 0; k < n_pending; ++k)
	{
		upd[0].edge_id = pending[k].edge_id;
		upd[0].next_left = pending[k].next_left;
		upd[0].next_right = pending[k].next_right;
		upd[0].face_left = pending[k].face_left;
		upd[0].face_right = pending[k].face_right;
		if (lwt_be_updateEdgesById(topo, &upd[0], 1, pending[k].fields) < 0)
		{
			PGTOPO_BE_ERROR();
			return -1;
		}
	}
	return 0;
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
	LWLINE *snapped = NULL;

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
		bool snap_start = false, snap_end = false;
		POINT2D snap_start_pt = {0, 0}, snap_end_pt = {0, 0};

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
				if (topo->precision > 0 && distance2d_pt_pt(&pn, &p1) <= topo->precision)
				{
					snap_start = true;
					snap_start_pt = pn;
				}
				else
				{
					if (num_nodes)
						_lwt_release_nodes(endpoints, num_nodes);
					lwerror(
					    "SQL/MM Spatial exception"
					    " - start node not geometry start point."
					    //" - start node not geometry start point (%g,%g != %g,%g).", pn.x, pn.y,
					    // p1.x, p1.y
					);
					return -1;
				}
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
				if (topo->precision > 0 && distance2d_pt_pt(&pn, &p2) <= topo->precision)
				{
					snap_end = true;
					snap_end_pt = pn;
				}
				else
				{
					if (num_nodes)
						_lwt_release_nodes(endpoints, num_nodes);
					lwerror(
					    "SQL/MM Spatial exception"
					    " - end node not geometry end point."
					    //" - end node not geometry end point (%g,%g != %g,%g).", pn.x, pn.y, p2.x,
					    // p2.y
					);
					return -1;
				}
			}
		}

		if (endpoints)
		{
			_lwt_release_nodes(endpoints, num_nodes);
			endpoints = NULL;
		}

		if (snap_start || snap_end)
		{
			snapped = _lwt_SnapLineEndpointsToNodes(
			    geom, snap_start, &snap_start_pt, snap_end, &snap_end_pt, true);
			if (!snapped)
				return -1;
			if (snap_start)
				p1 = snap_start_pt;
			if (snap_end)
				p2 = snap_end_pt;
			if (_lwt_InitEdgeEndByLine(&span, &epan, snapped, &p1, &p2))
			{
				lwline_free(snapped);
				return -1;
			}
			geom = snapped;
			newedge.geom = snapped;
		}
	} /* ! skipChecks */
	else if (endpoints)
	{
		_lwt_release_nodes(endpoints, num_nodes);
	}

	if (!skipChecks && _lwt_EdgeCrosses(topo, start_node, end_node, geom, 0))
	{
		if (snapped)
			lwline_free(snapped);
		return -1;
	}

	/*
	 * All checks passed, time to prepare the new edge
	 */

	newedge.edge_id = lwt_be_getNextEdgeId(topo);
	if (newedge.edge_id == -1)
	{
		if (snapped)
			lwline_free(snapped);
		PGTOPO_BE_ERROR();
		return -1;
	}

	/* Find adjacent edges to each endpoint */
	int isclosed = start_node == end_node;
	int found;
	found = _lwt_FindAdjacentEdges(topo, start_node, &span, isclosed ? &epan : NULL, -1);
	if (found < 0)
	{
		if (snapped)
			lwline_free(snapped);
		return -1;
	}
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
	if (found < 0)
	{
		if (snapped)
			lwline_free(snapped);
		return -1;
	}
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
				if (snapped)
					lwline_free(snapped);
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
				if (snapped)
					lwline_free(snapped);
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
			if (snapped)
				lwline_free(snapped);
			lwerror("Left(%" LWTFMT_ELEMID ")/right(%" LWTFMT_ELEMID
				")"
				" faces mismatch: invalid topology ?",
				newedge.face_left,
				newedge.face_right);
			return -1;
		}
		else if (newedge.face_left == -1)
		{
			if (snapped)
				lwline_free(snapped);
			lwerror(
			    "Could not derive edge face from linked primitives:"
			    " invalid topology ?");
			return -1;
		}
	}

	LWT_ELEMID old_face = newedge.face_left;
	bool is_isolated_loop = isclosed && span.was_isolated;
	bool dangling = !isclosed && (epan.was_isolated || span.was_isolated);
	bool can_presplit = (modFace != LWT_FACE_SPLIT_NONE) && !dangling &&
			    (is_isolated_loop || lwt_be_hasGetShorterSplitRingEdges(topo));
	LWT_ELEMID newface1 = -1;
	LWT_ELEMID newface = -1;
	LWT_ELEMID used_sedge = newedge.edge_id;
	LWT_ELEMID short_sedge = newedge.edge_id;
	LWT_PreparedFaceSplit prep0 = {0}, prep1 = {0};
	LWT_ELEMID *short_edges = NULL;
	LWT_ELEMID *other_edges = NULL;
	LWT_ELEMID *opp_edges = NULL;
	uint64_t num_short = 0;
	uint64_t num_opp = 0;
	bool free_short = false;
	bool free_opp = false;
	LWT_ELEMID loop_pos[1] = {newedge.edge_id};
	LWT_ELEMID loop_neg[1] = {-newedge.edge_id};
	int ret;

	/*
	 * Determine face splits before inserting newedge when possible so
	 * newedge is written once with its final left_face/right_face values.
	 */
	if (can_presplit)
	{
		LWT_ELEMID pos_start = newedge.next_left;
		LWT_ELEMID pos_end = prev_left;
		LWT_ELEMID neg_start = newedge.next_right;
		LWT_ELEMID neg_end = prev_right;

		if (is_isolated_loop)
		{
			if (modFace == LWT_FACE_SPLIT_NEW_FACES)
			{
				newface1 = _lwt_PrepareFaceSplitWithRing(topo,
									 -newedge.edge_id,
									 old_face,
									 0,
									 false,
									 loop_neg,
									 1,
									 NULL,
									 newedge.edge_id,
									 newedge.geom,
									 true,
									 NULL,
									 NULL,
									 &prep1);
				if (newface1 == -2)
				{
					if (snapped)
						lwline_free(snapped);
					return -1;
				}
				if (newface1 > 0)
					newedge.face_right = newface1;
				if (newface1 != 0)
				{
					newface = _lwt_PrepareFaceSplitWithRing(topo,
										newedge.edge_id,
										old_face,
										0,
										false,
										loop_pos,
										1,
										NULL,
										newedge.edge_id,
										newedge.geom,
										true,
										NULL,
										NULL,
										&prep0);
					if (newface == -2)
					{
						_lwt_PreparedFaceSplitFree(&prep1);
						if (snapped)
							lwline_free(snapped);
						return -1;
					}
					if (newface > 0)
						newedge.face_left = newface;
				}
			}
			else
			{
				bool prefer_ccw = (old_face == 0 || modFace == LWT_FACE_SPLIT_MOD_SHORTER);
				newface = _lwt_PrepareFaceSplitWithRing(topo,
									newedge.edge_id,
									old_face,
									0,
									prefer_ccw,
									loop_pos,
									1,
									loop_neg,
									newedge.edge_id,
									newedge.geom,
									true,
									&used_sedge,
									old_face != 0 ? &prep0.skip_other_mbr : NULL,
									&prep0);
				if (newface == -2)
				{
					if (snapped)
						lwline_free(snapped);
					return -1;
				}
				if (newface > 0)
				{
					short_sedge = newedge.edge_id;
					short_edges = loop_pos;
					other_edges = loop_neg;
					num_short = 1;
					if (used_sedge > 0)
						newedge.face_left = newface;
					else
						newedge.face_right = newface;
				}
			}
		}
		else if (modFace == LWT_FACE_SPLIT_NEW_FACES)
		{
			LWT_ELEMID opp_sedge = -newedge.edge_id;
			if (neg_start == -newedge.edge_id)
			{
				opp_edges = loop_neg;
				num_opp = 1;
			}
			else
			{
				opp_edges = lwt_be_getShorterSplitRingEdges(
				    topo, newedge.edge_id, 0, 0, neg_start, neg_end, &num_opp, &opp_sedge, NULL);
				free_opp = (opp_edges != NULL);
			}
			if (num_opp == UINT64_MAX)
			{
				if (snapped)
					lwline_free(snapped);
				PGTOPO_BE_ERROR();
				return -1;
			}
			if (num_opp > 0)
			{
				newface1 = _lwt_PrepareFaceSplitWithRing(topo,
									 -newedge.edge_id,
									 old_face,
									 0,
									 false,
									 opp_edges,
									 num_opp,
									 NULL,
									 newedge.edge_id,
									 newedge.geom,
									 true,
									 NULL,
									 NULL,
									 &prep1);
				if (newface1 == -2)
				{
					if (free_opp)
						lwfree(opp_edges);
					if (snapped)
						lwline_free(snapped);
					return -1;
				}
				if (newface1 > 0)
					newedge.face_right = newface1;
				if (newface1 != 0)
				{
					LWT_ELEMID pos_sedge = newedge.edge_id;
					if (pos_start == newedge.edge_id)
					{
						short_edges = loop_pos;
						num_short = 1;
					}
					else
					{
						short_edges = lwt_be_getShorterSplitRingEdges(topo,
											      newedge.edge_id,
											      pos_start,
											      pos_end,
											      0,
											      0,
											      &num_short,
											      &pos_sedge,
											      NULL);
						free_short = (short_edges != NULL);
					}
					if (num_short == UINT64_MAX)
					{
						_lwt_PreparedFaceSplitFree(&prep1);
						if (free_opp)
							lwfree(opp_edges);
						if (snapped)
							lwline_free(snapped);
						PGTOPO_BE_ERROR();
						return -1;
					}
					if (num_short > 0)
					{
						newface = _lwt_PrepareFaceSplitWithRing(topo,
											newedge.edge_id,
											old_face,
											0,
											false,
											short_edges,
											num_short,
											NULL,
											newedge.edge_id,
											newedge.geom,
											true,
											NULL,
											NULL,
											&prep0);
						if (newface == -2)
						{
							_lwt_PreparedFaceSplitFree(&prep1);
							if (free_short)
								lwfree(short_edges);
							if (free_opp)
								lwfree(opp_edges);
							if (snapped)
								lwline_free(snapped);
							return -1;
						}
						if (newface > 0)
							newedge.face_left = newface;
					}
				}
			}
			else
			{
				newface1 = 0;
			}
		}
		else if (modFace == LWT_FACE_SPLIT_MOD_LEFT && old_face != 0)
		{
			if (pos_start == newedge.edge_id)
			{
				short_edges = loop_pos;
				num_short = 1;
			}
			else
			{
				short_edges = lwt_be_getShorterSplitRingEdges(
				    topo, newedge.edge_id, pos_start, pos_end, 0, 0, &num_short, &short_sedge, NULL);
				free_short = (short_edges != NULL);
			}
			if (num_short == UINT64_MAX)
			{
				if (snapped)
					lwline_free(snapped);
				PGTOPO_BE_ERROR();
				return -1;
			}
			if (num_short > 0)
			{
				newface = _lwt_PrepareFaceSplitWithRing(topo,
									newedge.edge_id,
									old_face,
									0,
									false,
									short_edges,
									num_short,
									NULL,
									newedge.edge_id,
									newedge.geom,
									true,
									&used_sedge,
									&prep0.skip_other_mbr,
									&prep0);
				if (newface == -2)
				{
					if (free_short)
						lwfree(short_edges);
					if (snapped)
						lwline_free(snapped);
					return -1;
				}
				if (newface > 0)
					newedge.face_left = newface;
			}
			else
			{
				newface = 0;
			}
		}
		else
		{
			bool prefer_ccw = (old_face == 0 || modFace == LWT_FACE_SPLIT_MOD_SHORTER);

			if (pos_start == newedge.edge_id)
			{
				short_edges = loop_pos;
				num_short = 1;
				short_sedge = newedge.edge_id;
			}
			else if (neg_start == -newedge.edge_id)
			{
				short_edges = loop_neg;
				num_short = 1;
				short_sedge = -newedge.edge_id;
			}
			else
			{
				short_edges = lwt_be_getShorterSplitRingEdges(topo,
									      newedge.edge_id,
									      pos_start,
									      pos_end,
									      neg_start,
									      neg_end,
									      &num_short,
									      &short_sedge,
									      &other_edges);
				free_short = (short_edges != NULL);
			}
			if (num_short == UINT64_MAX)
			{
				if (other_edges)
					lwfree(other_edges);
				if (snapped)
					lwline_free(snapped);
				PGTOPO_BE_ERROR();
				return -1;
			}
			if (num_short > 0)
			{
				newface = _lwt_PrepareFaceSplitWithRing(topo,
									short_sedge,
									old_face,
									0,
									prefer_ccw,
									short_edges,
									num_short,
									other_edges,
									newedge.edge_id,
									newedge.geom,
									true,
									&used_sedge,
									old_face != 0 ? &prep0.skip_other_mbr : NULL,
									&prep0);
				if (newface == -2)
				{
					if (free_short)
						lwfree(short_edges);
					if (other_edges)
						lwfree(other_edges);
					if (snapped)
						lwline_free(snapped);
					return -1;
				}
				if (newface < 0)
				{
					/* Universe side was on short_sedge; walk opposite side. */
					LWT_ELEMID want_sedge = -short_sedge;
					LWT_ELEMID opp_start = want_sedge > 0 ? pos_start : neg_start;
					LWT_ELEMID opp_end = want_sedge > 0 ? pos_end : neg_end;
					if (free_short)
					{
						lwfree(short_edges);
						short_edges = NULL;
						free_short = false;
					}
					if (other_edges)
					{
						opp_edges = other_edges;
						num_opp = num_short;
						other_edges = NULL;
						free_opp = true;
					}
					else if ((want_sedge > 0 && pos_start == newedge.edge_id) ||
						 (want_sedge < 0 && neg_start == -newedge.edge_id))
					{
						opp_edges = want_sedge > 0 ? loop_pos : loop_neg;
						num_opp = 1;
					}
					else
					{
						LWT_ELEMID walk_sedge = want_sedge;
						opp_edges =
						    lwt_be_getShorterSplitRingEdges(topo,
										    newedge.edge_id,
										    want_sedge > 0 ? opp_start : 0,
										    want_sedge > 0 ? opp_end : 0,
										    want_sedge < 0 ? opp_start : 0,
										    want_sedge < 0 ? opp_end : 0,
										    &num_opp,
										    &walk_sedge,
										    NULL);
						free_opp = (opp_edges != NULL);
						if (num_opp == UINT64_MAX)
						{
							if (snapped)
								lwline_free(snapped);
							PGTOPO_BE_ERROR();
							return -1;
						}
					}
					if (num_opp > 0)
					{
						newface = _lwt_PrepareFaceSplitWithRing(topo,
											want_sedge,
											old_face,
											0,
											false,
											opp_edges,
											num_opp,
											NULL,
											newedge.edge_id,
											newedge.geom,
											true,
											&used_sedge,
											NULL,
											&prep0);
						if (newface == -2)
						{
							if (free_opp)
								lwfree(opp_edges);
							if (snapped)
								lwline_free(snapped);
							return -1;
						}
					}
				}
				if (newface > 0)
				{
					if (used_sedge > 0)
						newedge.face_left = newface;
					else
						newedge.face_right = newface;
				}
			}
		}
	}

	/*
	 * Insert the new edge with its final left_face/right_face values.
	 */
	ret = lwt_be_insertEdges(topo, &newedge, 1);
	if (snapped)
	{
		lwline_free(snapped);
		snapped = NULL;
	}
	if (ret == -1)
	{
		_lwt_PreparedFaceSplitFree(&prep0);
		_lwt_PreparedFaceSplitFree(&prep1);
		if (free_short)
			lwfree(short_edges);
		if (other_edges && !is_isolated_loop)
			lwfree(other_edges);
		if (free_opp)
			lwfree(opp_edges);
		PGTOPO_BE_ERROR();
		return -1;
	}
	else if (ret == 0)
	{
		_lwt_PreparedFaceSplitFree(&prep0);
		_lwt_PreparedFaceSplitFree(&prep1);
		if (free_short)
			lwfree(short_edges);
		if (other_edges && !is_isolated_loop)
			lwfree(other_edges);
		if (free_opp)
			lwfree(opp_edges);
		lwerror("Insertion of split edge failed (no reason)");
		return -1;
	}

	/* NOT IN THE SPECS...
	 * set containing_face = null for start_node and end_node
	 * if they where isolated (avoiding duplicate update on closed edges)
	 */
	if (span.was_isolated || epan.was_isolated)
	{
		LWT_ISO_NODE updnodes[2];
		int nupd = 0;
		if (span.was_isolated)
		{
			updnodes[nupd].node_id = start_node;
			updnodes[nupd].containing_face = -1;
			++nupd;
		}
		if (epan.was_isolated && end_node != start_node)
		{
			updnodes[nupd].node_id = end_node;
			updnodes[nupd].containing_face = -1;
			++nupd;
		}
		ret = lwt_be_updateNodesById(topo, updnodes, nupd, LWT_COL_NODE_CONTAINING_FACE);
		if (ret == -1)
		{
			_lwt_PreparedFaceSplitFree(&prep0);
			_lwt_PreparedFaceSplitFree(&prep1);
			if (free_short)
				lwfree(short_edges);
			if (other_edges && !is_isolated_loop)
				lwfree(other_edges);
			if (free_opp)
				lwfree(opp_edges);
			PGTOPO_BE_ERROR();
			return -1;
		}
	}

	LWT_PendingEdgeUpdate pending[2] = {0};
	int n_pending = 0;
	if (llabs(prev_left) != newedge.edge_id)
		_lwt_AddPendingPrevEdgeUpdate(pending, &n_pending, prev_left, newedge.edge_id);
	if (llabs(prev_right) != newedge.edge_id)
		_lwt_AddPendingPrevEdgeUpdate(pending, &n_pending, prev_right, -newedge.edge_id);

	if (can_presplit)
	{
		if (newface1 > 0)
		{
			if (_lwt_ApplyFaceSplitToFacePrimitives(
				topo, old_face, &prep1, newedge.edge_id, pending, n_pending) < 0)
			{
				_lwt_PreparedFaceSplitFree(&prep0);
				if (free_short)
					lwfree(short_edges);
				if (other_edges && !is_isolated_loop)
					lwfree(other_edges);
				if (free_opp)
					lwfree(opp_edges);
				return -1;
			}
		}
		if (newface > 0)
		{
			if (_lwt_ApplyFaceSplitToFacePrimitives(
				topo, old_face, &prep0, newedge.edge_id, pending, n_pending) < 0)
			{
				if (free_short)
					lwfree(short_edges);
				if (other_edges && !is_isolated_loop)
					lwfree(other_edges);
				if (free_opp)
					lwfree(opp_edges);
				return -1;
			}
		}

		if (_lwt_FlushPendingEdgeUpdates(topo, pending, n_pending) < 0)
		{
			if (free_short)
				lwfree(short_edges);
			if (other_edges && !is_isolated_loop)
				lwfree(other_edges);
			if (free_opp)
				lwfree(opp_edges);
			return -1;
		}

		if (newface > 0 && old_face != 0 && !prep0.skip_other_mbr && modFace != LWT_FACE_SPLIT_NEW_FACES)
		{
			LWT_ELEMID other_sedge = -used_sedge;
			LWT_ELEMID *other_ring = (other_sedge == -short_sedge)  ? other_edges
						 : (other_sedge == short_sedge) ? short_edges
										: NULL;
			uint64_t other_count = num_short;
			int ret_mbr;
			if (other_ring)
			{
				ret_mbr = _lwt_AddFaceSplitWithRing(
				    topo, other_sedge, old_face, 1, other_ring, other_count, NULL, NULL, NULL);
			}
			else
			{
				ret_mbr = _lwt_AddFaceSplit(topo, other_sedge, old_face, 1);
			}
			if (ret_mbr == -2)
			{
				if (free_short)
					lwfree(short_edges);
				if (other_edges && !is_isolated_loop)
					lwfree(other_edges);
				if (free_opp)
					lwfree(opp_edges);
				return -1;
			}
		}

		if (free_short)
			lwfree(short_edges);
		if (other_edges && !is_isolated_loop)
			lwfree(other_edges);
		if (free_opp)
			lwfree(opp_edges);

		if (newface <= 0 && (modFace != LWT_FACE_SPLIT_NEW_FACES || newface1 <= 0))
		{
			LWDEBUG(1, "New edge does not split any face");
			return newedge.edge_id;
		}
		if (old_face != 0)
		{
			ret = lwt_be_updateTopoGeomFaceSplit(topo, old_face, newface, newface1);
			if (ret == 0)
			{
				PGTOPO_BE_ERROR();
				return -1;
			}
			if (modFace == LWT_FACE_SPLIT_NEW_FACES)
			{
				ret = lwt_be_deleteFacesById(topo, &old_face, 1);
				if (ret == -1)
				{
					PGTOPO_BE_ERROR();
					return -1;
				}
			}
		}
		return newedge.edge_id;
	}

	if (_lwt_FlushPendingEdgeUpdates(topo, pending, n_pending) < 0)
		return -1;

	/* Check face splitting, if required (fallback when backend lacks pre-insert split walk) */

	if (modFace != LWT_FACE_SPLIT_NONE)
	{

		if (dangling)
		{
			LWDEBUG(1, "New edge is dangling, so it cannot split any face");
			return newedge.edge_id; /* no split */
		}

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
			int skip_other_mbr = 0;
			short_edges =
			    lwt_be_getShorterRingEdges(topo, newedge.edge_id, &num_short, &short_sedge, &other_edges);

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
		return _lwt_ptarray_contains_point_robust(shell, pt, true);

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
	return first_pt && prev_end && prev_enode == first_snode && P2D_SAME_STRICT(first_pt, prev_end);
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
			    "Unexpected error: %" PRIu64 " faces updated when expecting %" PRIu64,
			    updated_faces,
			    (uint64_t)n_update);
			status = -1;
		}
	}

	for (size_t j = 0; j < n_update; ++j)
		lwfree(faces[j].mbr);
	lwfree(faces);
	return status;
}

static int
_lwt_ChangeEdgeGeom_apply(LWT_TOPOLOGY *topo,
			  LWT_ELEMID edge_id,
			  LWT_ISO_EDGE *oldedge,
			  POINT2D p1,
			  POINT2D p2,
			  LWLINE *geom,
			  const LWT_ELEMID *cosnapped,
			  uint64_t num_cosnapped,
			  const LWT_ELEMID *skip_start_sids,
			  size_t n_skip_start,
			  const LWT_ELEMID *skip_end_sids,
			  size_t n_skip_end,
			  bool adj_validated)
{
	LWT_ISO_EDGE newedge;
	POINT2D pt;
	uint64_t i;
	int isclosed = 0;
	int leftRingIsCCW = -1;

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
	bool has_2d_change = _lwt_ComputeChangedEdgeBoxes(oldedge->geom->points, geom->points, &changed_new_box, &mbox);

	if (has_2d_change && _lwt_EdgeCrosses_cosnapped(topo,
							oldedge->start_node,
							oldedge->end_node,
							geom,
							edge_id,
							cosnapped,
							num_cosnapped,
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
	/* Bail out if any non-endpoint node in the motion range changes side. */
	for (i = 0; i < numnodes; ++i)
	{
		LWT_ISO_NODE *n = &(nodes[i]);
		if (n->node_id == oldedge->start_node)
			continue;
		if (n->node_id == oldedge->end_node)
			continue;
		if (isolated_in_universal_face && n->containing_face == 0)
			continue;
		const POINT2D *npt = getPoint2d_cp(n->geom->point, 0);
		/* An open edge can wind around a node more than once. Only the
		 * signed difference gives the winding of old + reverse(new). */
		int old_wn = 0, new_wn = 0;
		if (_lwt_ptarray_winding_robust(oldedge->geom->points, npt, &old_wn) ||
		    _lwt_ptarray_winding_robust(geom->points, npt, &new_wn) || old_wn != new_wn)
		{
			size_t sz;
			char *wkt = lwgeom_to_wkt(lwpoint_as_lwgeom(n->geom), WKT_ISO, 15, &sz);
			_lwt_release_nodes(nodes, numnodes);
			_lwt_release_edges(oldedge, 1);
			lwerror("Edge motion collision at %s", wkt);
			lwfree(wkt); /* would not necessarely reach this point */
			return -1;
		}
	}
	if (numnodes)
		_lwt_release_nodes(nodes, numnodes);

	LWDEBUG(1, "nodes containment check passed");

	/*
	 * Check edge adjacency before
	 * TODO: can be optimized to gather azimuths of all edge ends once
	 */

	edgeend span_pre, epan_pre;
	uint64_t twist_ring_num = 0;
	LWT_ELEMID *twist_ring_edges = NULL;

	/* adj_validated is true only when the caller just verified adjacency and
	 * ring winding on the same edge geometry and skip lists with no writes. */
	if (!adj_validated)
	{
		/* initialize span_pre and epan_pre with existing edge */
		int res = _lwt_InitEdgeEndByLine(&span_pre, &epan_pre, oldedge->geom, &p1, &p2);
		if (res)
		{
			_lwt_release_edges(oldedge, 1);
			return -1; /* lwerror should have been raised */
		}
		if (_lwt_FindAdjacentEdges_skip(topo,
						oldedge->start_node,
						&span_pre,
						isclosed ? &epan_pre : NULL,
						edge_id,
						skip_start_sids,
						n_skip_start) < 0 ||
		    _lwt_FindAdjacentEdges_skip(topo,
						oldedge->end_node,
						&epan_pre,
						isclosed ? &span_pre : NULL,
						edge_id,
						skip_end_sids,
						n_skip_end) < 0)
		{
			_lwt_release_edges(oldedge, 1);
			return -1;
		}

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
		if (!isclosed && oldedge->face_left != oldedge->face_right && span_pre.nextCW != 0 &&
		    span_pre.nextCW == span_pre.nextCCW && epan_pre.nextCW != 0 && epan_pre.nextCW == epan_pre.nextCCW)
		{
			LWDEBUG(1, "Twist check before");
			twist_ring_edges = lwt_be_getRingEdges(topo, edge_id, &twist_ring_num, 0);
			/* Get winding of left face ring */
			if (!twist_ring_edges)
			{
				_lwt_release_edges(oldedge, 1);
				PGTOPO_BE_ERROR();
				return -1;
			}
			LWDEBUGF(1, "getRingEdges returned %" PRIu64 " edges", twist_ring_num);

			if (_lwt_RingWindingWithReplacement(
				topo, 0, NULL, twist_ring_edges, twist_ring_num, &leftRingIsCCW) < 0)
			{
				lwfree(twist_ring_edges);
				_lwt_release_edges(oldedge, 1);
				return -1;
			}

			LWDEBUGF(1,
				 "Ring of edge %" LWTFMT_ELEMID " is %sclockwise",
				 edge_id,
				 leftRingIsCCW ? "counter" : "");
		}
	}

	/* update edge geometry */
	newedge.edge_id = edge_id;
	newedge.geom = geom;
	int res = lwt_be_updateEdgesById(topo, &newedge, 1, LWT_COL_EDGE_GEOM);
	if (res == -1)
	{
		if (twist_ring_edges)
			lwfree(twist_ring_edges);
		_lwt_release_edges(oldedge, 1);
		PGTOPO_BE_ERROR();
		return -1;
	}
	if (!res)
	{
		if (twist_ring_edges)
			lwfree(twist_ring_edges);
		_lwt_release_edges(oldedge, 1);
		lwerror("Unexpected error: edges updated mismatch when expecting 1");
		return -1;
	}

	if (!adj_validated)
	{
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
			_lwt_release_edges(oldedge, 1);
			return -1; /* lwerror should have been raised */
		}
		if (_lwt_FindAdjacentEdges_skip(topo,
						oldedge->start_node,
						&span_post,
						isclosed ? &epan_post : NULL,
						edge_id,
						skip_start_sids,
						n_skip_start) < 0 ||
		    _lwt_FindAdjacentEdges_skip(topo,
						oldedge->end_node,
						&epan_post,
						isclosed ? &span_post : NULL,
						edge_id,
						skip_end_sids,
						n_skip_end) < 0)
		{
			if (twist_ring_edges)
				lwfree(twist_ring_edges);
			_lwt_release_edges(oldedge, 1);
			return -1;
		}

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
			LWT_ELEMID nid = oldedge->start_node;
			if (twist_ring_edges)
				lwfree(twist_ring_edges);
			_lwt_release_edges(oldedge, 1);
			lwerror("Edge changed disposition around start node %" LWTFMT_ELEMID, nid);
			return -1;
		}

		/* Bail out if next CW or CCW edge on end node changed */
		if (epan_pre.nextCW != epan_post.nextCW || epan_pre.nextCCW != epan_post.nextCCW)
		{
			LWT_ELEMID nid = oldedge->end_node;
			if (twist_ring_edges)
				lwfree(twist_ring_edges);
			_lwt_release_edges(oldedge, 1);
			lwerror("Edge changed disposition around end node %" LWTFMT_ELEMID, nid);
			return -1;
		}

		/* Check winding of left face ring did not change */
		if (leftRingIsCCW != -1)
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
	/* Same-face edges do not participate in computeFaceMBR. */
	if (oldedge->face_left != oldedge->face_right && !gbox_same(oldbox, newbox))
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
		LWDEBUG(1, "No face MBR refresh needed");
	}

	LWDEBUG(1, "all done, cleaning up edges");

	_lwt_release_edges(oldedge, 1);
	return 0; /* success */
}

static int
_lwt_ChangeEdgeGeom_internal(LWT_TOPOLOGY *topo,
			     LWT_ELEMID edge_id,
			     LWLINE *geom,
			     const LWT_ELEMID *cosnapped,
			     uint64_t num_cosnapped,
			     const LWT_ELEMID *skip_start_sids,
			     size_t n_skip_start,
			     const LWT_ELEMID *skip_end_sids,
			     size_t n_skip_end,
			     bool adj_validated)
{
	LWT_ISO_EDGE *oldedge;
	POINT2D p1, p2, pt;
	uint64_t i;
	bool snap_start = false, snap_end = false;
	LWLINE *snapped = NULL;
	int ret;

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

	if (oldedge->geom->points->npoints < 2)
	{
		LWT_ELEMID eid = oldedge->edge_id;
		_lwt_release_edges(oldedge, 1);
		lwerror("Corrupted topology: edge %" LWTFMT_ELEMID " has less than 2 vertices", eid);
		return -1;
	}
	if (!geom->points || geom->points->npoints < 2)
	{
		_lwt_release_edges(oldedge, 1);
		lwerror("Invalid edge: less than 2 vertices");
		return -1;
	}

	/*
	 * e) Check StartPoint consistency
	 */
	getPoint2d_p(oldedge->geom->points, 0, &p1);
	getPoint2d_p(geom->points, 0, &pt);
	if (!P2D_SAME_STRICT(&p1, &pt))
	{
		if (topo->precision > 0 && distance2d_pt_pt(&p1, &pt) <= topo->precision)
		{
			snap_start = true;
		}
		else
		{
			_lwt_release_edges(oldedge, 1);
			lwerror(
			    "SQL/MM Spatial exception - "
			    "start node not geometry start point.");
			return -1;
		}
	}

	/*
	 * f) Check EndPoint consistency
	 */
	getPoint2d_p(oldedge->geom->points, oldedge->geom->points->npoints - 1, &p2);
	getPoint2d_p(geom->points, geom->points->npoints - 1, &pt);
	if (!P2D_SAME_STRICT(&pt, &p2))
	{
		if (topo->precision > 0 && distance2d_pt_pt(&pt, &p2) <= topo->precision)
		{
			snap_end = true;
		}
		else
		{
			_lwt_release_edges(oldedge, 1);
			lwerror(
			    "SQL/MM Spatial exception - "
			    "end node not geometry end point.");
			return -1;
		}
	}

	if (snap_start || snap_end)
	{
		snapped = _lwt_SnapLineEndpointsToNodes(geom, snap_start, &p1, snap_end, &p2, true);
		if (!snapped)
		{
			_lwt_release_edges(oldedge, 1);
			return -1;
		}
		geom = snapped;
	}

	ret = _lwt_ChangeEdgeGeom_apply(topo,
					edge_id,
					oldedge,
					p1,
					p2,
					geom,
					cosnapped,
					num_cosnapped,
					skip_start_sids,
					n_skip_start,
					skip_end_sids,
					n_skip_end,
					adj_validated && !snapped);
	if (snapped)
		lwline_free(snapped);
	return ret;
}

int
lwt_ChangeEdgeGeom(LWT_TOPOLOGY *topo, LWT_ELEMID edge_id, LWLINE *geom)
{ return _lwt_ChangeEdgeGeom_internal(topo, edge_id, geom, NULL, 0, NULL, 0, NULL, 0, false); }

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
		lwfree(node);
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
		lwfree(edge);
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
		_lwt_release_edges(edge, 1);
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
	LWT_ISO_EDGE *incident = lwt_be_getEdgeByNode(topo, node_ids, &nedges, fields);
	if (nedges == UINT64_MAX)
	{
		_lwt_release_edges(edge, 1);
		PGTOPO_BE_ERROR();
		return -1;
	}
	/*
	 * Keep separate batches for each field mask. Size the one-sided batches
	 * for every incident edge, and compact the two-sided batch in place.
	 */
	LWT_ISO_EDGE *upd_edge_left = lwalloc(sizeof(*incident) * (nedges ? nedges : 1));
	LWT_ISO_EDGE *upd_edge_right = lwalloc(sizeof(*incident) * (nedges ? nedges : 1));
	int nedge_left = 0, nedge_right = 0, nedge_both = 0;
	const LWT_ELEMID next_pos = edge->next_right != -edge_id ? edge->next_right : edge->next_left;
	const LWT_ELEMID next_neg = edge->next_left != edge_id ? edge->next_left : edge->next_right;
	for (uint64_t j = 0; j < nedges; ++j)
	{
		const LWT_ISO_EDGE *e = &incident[j];
		if (e->edge_id == edge_id)
			continue;
		if (e->start_node == edge->start_node || e->end_node == edge->start_node)
			++fnode_edges;
		if (e->start_node == edge->end_node || e->end_node == edge->end_node)
			++lnode_edges;

		const bool update_left = e->next_left == edge_id || e->next_left == -edge_id;
		const bool update_right = e->next_right == edge_id || e->next_right == -edge_id;
		LWT_ISO_EDGE *update;
		if (update_left && update_right)
			update = &incident[nedge_both++];
		else if (update_left)
			update = &upd_edge_left[nedge_left++];
		else if (update_right)
			update = &upd_edge_right[nedge_right++];
		else
			continue;

		update->edge_id = e->edge_id;
		if (update_left)
			update->next_left = e->next_left == -edge_id ? next_neg : next_pos;
		if (update_right)
			update->next_right = e->next_right == -edge_id ? next_neg : next_pos;
	}

	int update_result = 0;
	if (nedge_left)
	{
		LWDEBUGF(1, "updating %d 'next_left' edges", nedge_left);
		update_result = lwt_be_updateEdgesById(topo, upd_edge_left, nedge_left, LWT_COL_EDGE_NEXT_LEFT);
	}
	if (update_result != -1 && nedge_right)
	{
		LWDEBUGF(1, "updating %d 'next_right' edges", nedge_right);
		update_result = lwt_be_updateEdgesById(topo, upd_edge_right, nedge_right, LWT_COL_EDGE_NEXT_RIGHT);
	}
	if (update_result != -1 && nedge_both)
	{
		LWDEBUGF(1, "updating %d edges with both next links", nedge_both);
		update_result = lwt_be_updateEdgesById(
		    topo, incident, nedge_both, LWT_COL_EDGE_NEXT_LEFT | LWT_COL_EDGE_NEXT_RIGHT);
	}
	lwfree(upd_edge_left);
	lwfree(upd_edge_right);
	LWDEBUGF(1, "releasing %" PRIu64 " updateable edges in %p", nedges, incident);
	lwfree(incident);
	if (update_result == -1)
	{
		_lwt_release_edges(edge, 1);
		PGTOPO_BE_ERROR();
		return -1;
	}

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
				_lwt_release_edges(edge, 1);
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
			newface.face_id = modFace ? floodface : -1;
			/* Write the survivor even when its MBR is unchanged. A row lock alone
			 * lets a REPEATABLE READ writer recompute it from pre-merge edges. */
			int result;
			if (modFace)
			{
				uint64_t updated = lwt_be_updateFacesById(topo, &newface, 1);
				if (updated == UINT64_MAX)
					result = -1;
				else if (updated > INT_MAX)
					result = INT_MAX;
				else
					result = (int)updated;
			}
			else
			{
				result = lwt_be_insertFaces(topo, &newface, 1);
			}
			_lwt_release_faces(faces, nfaces);
			if (result == -1)
			{
				_lwt_release_edges(edge, 1);
				PGTOPO_BE_ERROR();
				return -1;
			}
			if (result != 1)
			{
				_lwt_release_edges(edge, 1);
				lwerror("Unexpected error: %d faces %s when expecting 1",
					result,
					modFace ? "updated" : "inserted");
				return -1;
			}
			floodface = newface.face_id;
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
			if (edges)
				lwfree(edges);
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
_lwt_minTolerance(const LWGEOM *g)
{
	GBOX box;
	const GBOX *gbox = g->bbox;
	double max;
	double ret;

	if (!gbox)
	{
		if (lwgeom_calculate_gbox(g, &box) != LW_SUCCESS)
			return 0; /* empty */
		gbox = &box;
	}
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

#define _LWT_MINTOLERANCE(topo, geom) ((topo)->precision ? (topo)->precision : _lwt_minTolerance(geom))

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
	if (tol < 0 && tol != -1)
	{
		lwerror("Tolerance must be -1 or >=0");
		return -1;
	}
	if (tol == -1)
		tol = _LWT_MINTOLERANCE(topo, lwpoint_as_lwgeom(pt));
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
	if (tol < 0 && tol != -1)
	{
		lwerror("Tolerance must be -1 or >=0");
		return -1;
	}
	if (tol == -1)
		tol = _LWT_MINTOLERANCE(topo, qp);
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
	const LWGEOM *qp = lwpoint_as_lwgeom(pt);

	if (tol < 0 && tol != -1)
	{
		lwerror("Tolerance must be -1 or >=0");
		return -1;
	}
	if (tol == -1)
		tol = _LWT_MINTOLERANCE(topo, qp);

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
			lwerror("Two or more faces found");
			return -1;
		}
		else
			id = eface;
	}
	if (num)
		_lwt_release_edges(elem, num);

	return id;
}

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

/* Join the planned halves in the original edge direction for motion checks. */
static LWLINE *
_lwt_JoinSplitEdge(const LWLINE *first, const LWLINE *second, int32_t srid)
{
	POINTARRAY *points = ptarray_clone_deep(first->points);
	if (ptarray_append_ptarray(points, second->points, 0) != LW_SUCCESS)
	{
		ptarray_free(points);
		return NULL;
	}
	return lwline_construct(srid, NULL, points);
}

/* Planned moving edges have already been checked against one another. */
static bool
_lwt_SnapEdgeMotionIsInvalid(LWT_TOPOLOGY *topo,
			     LWLINE *new_line,
			     const LWT_ISO_EDGE *edge,
			     const LWT_ISO_EDGE *const *existingEdges,
			     size_t n_existing,
			     LWT_ELEMID snap_node_id,
			     const POINT2D *snap_pt,
			     const LWT_ELEMID *cosnap_ids,
			     size_t n_cosnap,
			     bool report_errors,
			     bool *error_out)
{
	if (error_out)
		*error_out = false;
	LWT_ELEMID bad_id = 0;
	bool bad_is_node = false;
	int status = _lwt_CheckEdgeMotionSweep(topo,
					       edge->edge_id,
					       edge->start_node,
					       edge->end_node,
					       edge->geom,
					       new_line,
					       snap_node_id,
					       snap_pt,
					       existingEdges,
					       n_existing,
					       cosnap_ids,
					       n_cosnap,
					       true,
					       &bad_id,
					       &bad_is_node);
	if (status > 0)
	{
		if (report_errors)
			lwerror("snapping edge %" LWTFMT_ELEMID " to new node moves it past %s %" LWTFMT_ELEMID,
				edge->edge_id,
				bad_is_node ? "node" : "edge",
				bad_id);
		return true;
	}
	if (status < 0)
	{
		if (error_out)
			*error_out = true;
		return true;
	}
	return false;
}

static bool
_lwt_CheckLegacyEdgeReuse(LWT_TOPOLOGY *topo, const LWT_ISO_EDGE *edge, bool both_halves)
{
	/* A split would advertise reused edges as new, and a heal cannot add
	 * or reorient membership. A retained half does not heal faces. */
	if (lwt_be_checkTopoGeomRemEdge(
		topo, edge->edge_id, edge->face_left, both_halves ? edge->face_right : edge->face_left))
		return true;

	PGTOPO_BE_ERROR();
	return false;
}

static bool
_lwt_UpdateTopoGeomEdgeReuse(LWT_TOPOLOGY *topo, const LWT_ISO_EDGE *edge, LWT_ELEMID first, LWT_ELEMID second)
{
	return !topo->be_iface->updateTopoGeomEdgeReuse ||
	       topo->be_iface->updateTopoGeomEdgeReuse(topo->be_topo, edge->edge_id, first, second);
}

static bool
_lwt_UpdateCollapsedEdgeNeighbour(LWT_TOPOLOGY *topo, const LWT_ISO_EDGE *update, int fields)
{
	LWT_ISO_EDGE select = {.edge_id = update->edge_id};
	int count = lwt_be_updateEdges(topo, &select, LWT_COL_EDGE_EDGE_ID, update, fields, NULL, 0);
	if (count < 0)
		PGTOPO_BE_ERROR();
	else if (!count)
		lwerror("Edge %" LWTFMT_ELEMID " disappeared during operations", select.edge_id);
	else if (count > 1)
		lwerror("More than a single edge found with id %" LWTFMT_ELEMID " !", select.edge_id);
	return count == 1;
}

typedef struct {
	LWT_ELEMID *ids;
	uint32_t count;
	uint32_t cap;
} LWT_BATCH_NODE_LIST;

static void
_lwt_BatchNodeListPush(LWT_BATCH_NODE_LIST *list, LWT_ELEMID nid)
{
	if (list->count == list->cap)
	{
		list->cap = list->cap ? list->cap * 2 : 16;
		list->ids = list->ids ? lwrealloc(list->ids, list->cap * sizeof(LWT_ELEMID))
				      : lwalloc(list->cap * sizeof(LWT_ELEMID));
	}
	list->ids[list->count++] = nid;
}

typedef struct {
	uint32_t input_seg;
	POINT2D input_a;
	POINT2D input_b;
	bool has_input_seg;
	LWT_ELEMID edge_id;
	uint32_t edge_node_idx;
	uint32_t edge_seg;
	POINT2D coord;
	bool is_proper_cross;
	bool keep_distinct;
	bool preserve_xy;
	LWT_ELEMID resolved_node;
	int32_t next_same_pt;
} LWT_NodedContact;

typedef struct {
	int split_faces;
	LWT_EdgeHistory *history;
	bool nearest_only;           /* Repair a line endpoint without co-snapping other edges. */
	bool allow_endpoint_targets; /* Internal line-loader endpoint may search alternate float64 brackets. */
	bool speculative_zero_snap;  /* Explicit-zero single-edge repair may fall back to an isolated node. */
	LWT_BATCH_NODE_LIST *pending_nodes;
	LWT_BATCH_NODE_LIST *pending_edges;
	const LWT_NodedContact *crossing; /* A single proper crossing from the line overlay. */
	const POINT2D *crossing_adj;      /* Adjacent vertex of the current piece meeting crossing. */
} LWT_SnapContext;

typedef struct {
	LWT_NODE_EDGES *first;
	LWT_NODE_EDGES *last;
	LWT_NODE_EDGES *split;
	LWT_EDGEEND_STAR *star;
} LWT_SNAPPED_EDGE_STATE;

static bool
_lwt_FaceHasOnlyThreeEdges(LWT_TOPOLOGY *topo,
			   LWT_ELEMID face_id,
			   LWT_ELEMID e0,
			   LWT_ELEMID e1,
			   LWT_ELEMID e2,
			   bool *only_these)
{
	if (e0 <= 0 || e1 <= 0 || e2 <= 0 || e0 == e1 || e0 == e2 || e1 == e2)
	{
		*only_these = false;
		return true;
	}
	uint64_t n = 1;
	LWT_ISO_EDGE *face_edges = lwt_be_getEdgeByFace(topo, &face_id, &n, LWT_COL_EDGE_EDGE_ID, NULL);
	if (n == UINT64_MAX)
	{
		if (face_edges)
			_lwt_release_edges(face_edges, 0);
		PGTOPO_BE_ERROR();
		return false;
	}
	bool saw0 = false, saw1 = false, saw2 = false, extra = false;
	for (uint64_t i = 0; i < n; ++i)
	{
		LWT_ELEMID eid = face_edges[i].edge_id;
		if (eid == e0)
			saw0 = true;
		else if (eid == e1)
			saw1 = true;
		else if (eid == e2)
			saw2 = true;
		else
		{
			extra = true;
			break;
		}
	}
	if (face_edges)
		_lwt_release_edges(face_edges, n);
	*only_these = (n == 3 && !extra && saw0 && saw1 && saw2);
	return true;
}

/*
 * Apply the two halves at an existing node. In a co-snap, reuse[] comes from
 * the checked plan and the resulting signed IDs are written to result[].
 * A standalone split discovers existing equal edges and checks motion here.
 */
static int
_lwt_ApplySnapEdgeWithState(LWT_TOPOLOGY *topo,
			    LWT_ISO_NODE *node,
			    LWT_ISO_EDGE *edge,
			    LWCOLLECTION *splitC,
			    LWLINE *new_line,
			    const LWT_ELEMID *reuse,
			    LWT_ELEMID *result,
			    const LWT_SnapContext *snap,
			    bool motion_checked,
			    bool skip_invalid_motion,
			    bool *changed,
			    LWT_SNAPPED_EDGE_STATE *state)
{
	LWT_EdgeHistory *history = snap->history;
	const POINT2D *pt = getPoint2d_cp(node->geom->point, 0);

	LWT_NODE_EDGES *firstNodeEdges = state->first =
	    lwt_nodeEdges_loadFromDB(topo, edge->start_node, LWT_COL_EDGE_ALL);
	if (!firstNodeEdges)
	{
		lwerror("No edges found in DB to be incident to split edge's first node");
		return -1;
	}
	LWT_NODE_EDGES *lastNodeEdges = state->last = lwt_nodeEdges_loadFromDB(topo, edge->end_node, LWT_COL_EDGE_ALL);
	if (!lastNodeEdges)
	{
		lwerror("No edges found in DB to be incident to split edge's last node");
		return -1;
	}
	LWT_NODE_EDGES *splitNodeEdges = state->split = lwt_nodeEdges_loadFromDB(topo, node->node_id, LWT_COL_EDGE_ALL);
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
	LWT_ELEMID signed_replacements[2];
	edgeend splitNodeEdgeEnds[2];
	for (n = 0; n < 2; ++n)
	{
		LWT_ELEMID existingEdgeId;
		int forward = 1;
		if (reuse)
		{
			existingEdgeId = llabs(reuse[n]);
			forward = reuse[n] >= 0;
		}
		else
		{
			existingEdgeId = _lwt_GetEqualEdge(topo, lwgeom_as_lwline(splitC->geoms[n]), &forward);
			if (existingEdgeId == -1)
				return -1;
		}
		signed_replacements[n] = forward ? existingEdgeId : -existingEdgeId;
		existingEdges[n] = NULL;
		if (existingEdgeId == 0)
		{
			LWDEBUGF(1, "Split component %" PRIu64 " is a new edge", n);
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

	if (!reuse && !motion_checked)
	{
		if (skip_invalid_motion)
		{
			LWT_ELEMID bad_id = 0;
			bool bad_is_node = false;
			int mstat = _lwt_CheckEdgeMotionSweep(topo,
							      edge->edge_id,
							      edge->start_node,
							      edge->end_node,
							      edge->geom,
							      new_line,
							      node->node_id,
							      NULL,
							      (const LWT_ISO_EDGE *const *)existingEdges,
							      2,
							      NULL,
							      0,
							      true,
							      &bad_id,
							      &bad_is_node);
			if (mstat != 0)
				return mstat > 0 ? 0 : -1;
		}
		else if (_lwt_SnapEdgeMotionIsInvalid(topo,
						      new_line,
						      edge,
						      (const LWT_ISO_EDGE *const *)existingEdges,
						      2,
						      node->node_id,
						      NULL,
						      NULL,
						      0,
						      true,
						      NULL))
			return -1;
	}

	/* The co-snap plan has already checked reuse before its first write. */
	if (!reuse && !topo->be_iface->updateTopoGeomEdgeReuse && (replacedBy[0] || replacedBy[1]) &&
	    !_lwt_CheckLegacyEdgeReuse(topo, edge, replacedBy[0] && replacedBy[1]))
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

		uint64_t new_part = replacedBy[1] == 0 ? 1 : 0;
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

		/* Compute nextCW/nextCCW only for the non-reused half, where node
		 * is guaranteed non-isolated because existingEdge is incident to it. */
		{
			POINT2D op;
			const POINTARRAY *pa = newSplitEdgeLine->points;
			if (new_part == 1)
				ret = _lwt_FirstDistinctVertex2D(pa, pt, 0, 1, &op);
			else
				ret = _lwt_FirstDistinctVertex2D(pa, pt, pa->npoints - 1, -1, &op);
			if (!ret)
			{
				lwerror("No distinct vertices found on %s part of split edge",
					new_part == 1 ? "second" : "first");
				return -1;
			}
			if (!_lwt_EdgeEndSetDirection(splitNodeEdgeEndInfo, pt, &op))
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
				 new_part,
				 op.x,
				 op.y,
				 pt->x,
				 pt->y);
			ret = _lwt_FindAdjacentEdges(topo, node->node_id, splitNodeEdgeEndInfo, NULL, -1);
			if (ret < 0)
				return -1;
			if (!ret)
			{
				lwerror("Unexpected backend return: _lwt_FindAdjacentEdges(%" LWTFMT_ELEMID
					") found no edges when we previously split edge %" LWTFMT_ELEMID " on it",
					node->node_id,
					edge->edge_id);
				return -1;
			}
			LWDEBUGF(1,
				 "Component %" PRIu64 " of split edge %" LWTFMT_ELEMID " next CW is %" LWTFMT_ELEMID
				 ", next CCW is %" LWTFMT_ELEMID,
				 new_part,
				 edge->edge_id,
				 splitNodeEdgeEndInfo->nextCW,
				 splitNodeEdgeEndInfo->nextCCW);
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

		LWT_ELEMID signedCollapsedEdgeID = collapsedEdgeIsIncoming ? -edge->edge_id : edge->edge_id;

		// Update next CCW edge
		{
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

			/*
			 * Only the reused half's signed end disappears. If the old
			 * edge was closed, its other end stays at the common node.
			 */
			LWT_ELEMID successor = collapsedEdgeIsIncoming ? edge->next_left : edge->next_right;

			if (nextCCWEdge->edge_id == existingEdge->edge_id)
			{
				LWDEBUG(1, "Next CCW edge is existing/collapse edge, will not update here");
			}
			else
			{
				/*
				 * Splice out only the disappearing signed end so any
				 * intervening edge in the star remains linked.
				 */
				selEdge.edge_id = nextCCWEdge->edge_id;
				if (nextCCWEdgeIsIncoming)
				{
					updatedEdge.next_left = successor;
					updateFlags = LWT_COL_EDGE_NEXT_LEFT;
					LWDEBUGF(1,
						 "Updating next_left of incoming next CCW edge %" LWTFMT_ELEMID
						 " to %" LWTFMT_ELEMID,
						 selEdge.edge_id,
						 successor);
				}
				else
				{
					updatedEdge.next_right = successor;
					updateFlags = LWT_COL_EDGE_NEXT_RIGHT;
					LWDEBUGF(1,
						 "Updating next_right of outgoing next CCW edge %" LWTFMT_ELEMID
						 " to %" LWTFMT_ELEMID,
						 selEdge.edge_id,
						 successor);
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

			selEdge.edge_id = existingEdge->edge_id;
			updateFlags = 0;
			if (existingEdge->next_left == signedCollapsedEdgeID)
			{
				updatedEdge.next_left = successor;
				updateFlags |= LWT_COL_EDGE_NEXT_LEFT;
			}
			if (existingEdge->next_right == signedCollapsedEdgeID)
			{
				updatedEdge.next_right = successor;
				updateFlags |= LWT_COL_EDGE_NEXT_RIGHT;
			}
			if (updateFlags)
			{
				if (!_lwt_UpdateSplitEdge(topo, &selEdge, &updatedEdge, updateFlags))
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

		if (!_lwt_UpdateSplitEdge(topo, &selEdge, &updatedEdge, updateFlags))
			return -1;

		/************
		 *
		 * Update split-edge collapsed side face MBR, if needed
		 *
		 */

		if (snap->split_faces && edge->face_left != edge->face_right)
		{
			LWT_ELEMID face_ids[2] = {edge->face_right, edge->face_left};
			if (_lwt_UpdateFaceMBRs(topo, face_ids, 2) < 0)
				return -1;
		}
		else if (snap->pending_edges)
		{
			/* Record both surviving edges so batch resolution refreshes
			 * affected face MBRs even when incoming lines reuse existing edges. */
			_lwt_BatchNodeListPush(snap->pending_edges, edge->edge_id);
			_lwt_BatchNodeListPush(snap->pending_edges, existingEdge->edge_id);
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
		uint32_t equal_part = replacedBy[0] ? 0 : 1;
		if (!_lwt_UpdateTopoGeomEdgeReuse(topo, edge, signed_replacements[equal_part], 0))
		{
			PGTOPO_BE_ERROR();
			return -1;
		}
		if (result)
		{
			result[equal_part] = signed_replacements[equal_part];
			result[1 - equal_part] = edge->edge_id;
		}

		if (history)
		{
			if (replacedBy[0] != 0)
				_lwt_EdgeHistoryRecordSplit(history,
							    edge->edge_id,
							    replacedBy[0],
							    signed_replacements[0] > 0 ? 1 : -1,
							    edge->edge_id,
							    1);
			else
				_lwt_EdgeHistoryRecordSplit(history,
							    edge->edge_id,
							    edge->edge_id,
							    1,
							    replacedBy[1],
							    signed_replacements[1] > 0 ? 1 : -1);
		}

		if (changed)
			*changed = true;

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

		LWT_EDGEEND_STAR *nodeStar = state->star = lwt_edgeEndStar_init(node->node_id);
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
		if (!_lwt_UpdateSplitEdge(topo,
					  &selEdge,
					  &updatedEdge,
					  LWT_COL_EDGE_NEXT_LEFT | LWT_COL_EDGE_GEOM | LWT_COL_EDGE_END_NODE))
			return -1;

		/* Skip the peer, whose link is set by the half-edge writes above. */
		LWT_ISO_EDGE *halves[] = {&updatedEdge, &newEdge};
		const LWT_ELEMID link[] = {-edge->edge_id, newEdge.edge_id};
		for (uint32_t half = 0; half < 2; half++)
		{
			const LWT_EDGEEND *next = lwt_edgeEndStar_getNextCCW(nodeStar, halves[half], half);
			LWDEBUGF(1,
				 "* NextCCW of %s snap-edge component is %s %" LWTFMT_ELEMID,
				 half ? "outgoing" : "incoming",
				 next->outgoing ? "outgoing" : "incoming",
				 next->edge->edge_id);
			if (next->edge->edge_id == halves[1 - half]->edge_id)
				continue;

			selEdge.edge_id = next->edge->edge_id;
			if (next->outgoing)
			{
				updatedEdge.next_right = link[half];
				updateFlags = LWT_COL_EDGE_NEXT_RIGHT;
			}
			else
			{
				updatedEdge.next_left = link[half];
				updateFlags = LWT_COL_EDGE_NEXT_LEFT;
			}

			LWDEBUGF(1,
				 "Updating edge %" LWTFMT_ELEMID ", %s nextCCW of %s snap-edge",
				 selEdge.edge_id,
				 next->outgoing ? "outgoing" : "incoming",
				 half ? "outgoing" : "incoming");
			if (!_lwt_UpdateSplitEdge(topo, &selEdge, &updatedEdge, updateFlags))
				return -1;
		}

		/* Remap references pointing to -edge->edge_id at end_node (including self-links on closed edges). */
		if (_lwt_RemapSplitEdgeEndLinks(topo, edge->edge_id, edge->end_node, newEdge.edge_id) < 0)
			return -1;

		/* A formerly isolated node is now incident to both split halves. */
		if (node->containing_face != -1)
		{
			LWT_ISO_NODE upd_node = {.node_id = node->node_id, .containing_face = -1};
			if (lwt_be_updateNodesById(topo, &upd_node, 1, LWT_COL_NODE_CONTAINING_FACE) == -1)
			{
				PGTOPO_BE_ERROR();
				return -1;
			}
			node->containing_face = -1;
		}

		/* Handle face split */
		if (snap->split_faces)
		{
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
				newFaceId1 = _lwt_AddFaceSplitWithRing(
				    topo, signed_new, oldFaceId, 0, ring1, nring1, NULL, NULL, NULL);
				LWDEBUGF(1,
					 "_lwt_AddFaceSplitWithRing(%" LWTFMT_ELEMID ") returned %" LWTFMT_ELEMID,
					 signed_new,
					 newFaceId1);
			}
			lwfree(ring1);

			if (!old_in_ring1)
			{
				LWDEBUGF(
				    1, "Adding face split for split side of updated edge %" LWTFMT_ELEMID, signed_old);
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
				 "New faces %" LWTFMT_ELEMID " and %" LWTFMT_ELEMID
				 " split from old face %" LWTFMT_ELEMID,
				 newFaceId1,
				 newFaceId2,
				 oldFaceId);
			bool oldFaceDeleted = false;
			if (newFaceId1 > 0 || newFaceId2 > 0)
			{
				ret = lwt_be_updateTopoGeomFaceSplit(topo,
								     oldFaceId,
								     newFaceId1 ? newFaceId1 : oldFaceId,
								     newFaceId2 ? newFaceId2 : oldFaceId);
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
		}
		else
		{
			if (!lwt_be_updateTopoGeomEdgeSplit(topo, edge->edge_id, newEdge.edge_id, -1))
			{
				PGTOPO_BE_ERROR();
				return -1;
			}
			/* Record snapped existing edges so batch resolution still sees
			 * newly closed rings even when incoming lines reuse existing edges. */
			if (snap->pending_edges)
			{
				_lwt_BatchNodeListPush(snap->pending_edges, edge->edge_id);
				_lwt_BatchNodeListPush(snap->pending_edges, newEdge.edge_id);
			}
		}

		if (history)
		{
			_lwt_EdgeHistoryRecordCreated(history, newEdge.edge_id);
			_lwt_EdgeHistoryRecordSplit(history, edge->edge_id, edge->edge_id, 1, newEdge.edge_id, 1);
		}

		if (changed)
			*changed = true;

		if (result)
		{
			result[0] = edge->edge_id;
			result[1] = newEdge.edge_id;
		}

		return 1;
	}
	else if (replacedBy[0] != 0 && replacedBy[1] != 0)
	{
		const LWT_NODE_EDGES *ends[] = {firstNodeEdges, lastNodeEdges};
		bool unresolved_collapse = false;
		LWT_ELEMID collapsedFace = -1;
		LWT_ELEMID replacingFace = -1;

		/* Both snapped halves match existing edges. In batch mode
		 * (!snap->split_faces), the swept sliver has no registered face yet
		 * when the original edge still shares one label on both sides OR when
		 * either replacement half is still unlabelled (-1). */
		if (!snap->split_faces)
		{
			if (edge->face_right == edge->face_left)
				unresolved_collapse = true;
			else
			{
				uint32_t end;
				for (end = 0; !unresolved_collapse && end < 2; ++end)
				{
					uint64_t i;
					for (i = 0; i < ends[end]->numEdges; ++i)
					{
						const LWT_ISO_EDGE *rep = &ends[end]->edges[i];
						if ((rep->edge_id == replacedBy[0] || rep->edge_id == replacedBy[1]) &&
						    (rep->face_left < 0 || rep->face_right < 0))
						{
							unresolved_collapse = true;
							break;
						}
					}
				}
			}
		}

		/* Both snapped halves match existing edges. */
		if (edge->face_right == edge->face_left && !unresolved_collapse)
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

		if (!unresolved_collapse)
		{
			/* 1. Check if either side is proven to be a 3-edge face bounded
			 *    solely by this edge and its two replacements. */
			LWT_ELEMID rep_left[2], rep_right[2];
			for (uint32_t k = 0; k < 2; ++k)
			{
				rep_left[k] = (signed_replacements[k] > 0) ? existingEdges[k]->face_left
									   : existingEdges[k]->face_right;
				rep_right[k] = (signed_replacements[k] > 0) ? existingEdges[k]->face_right
									    : existingEdges[k]->face_left;
			}
			bool right_matches = (edge->face_right > 0 && rep_left[0] == edge->face_right &&
					      rep_left[1] == edge->face_right);
			bool left_matches =
			    (edge->face_left > 0 && rep_right[0] == edge->face_left && rep_right[1] == edge->face_left);
			bool right_only = false, left_only = false;
			if (right_matches &&
			    !_lwt_FaceHasOnlyThreeEdges(
				topo, edge->face_right, edge->edge_id, replacedBy[0], replacedBy[1], &right_only))
				return -1;
			if (left_matches &&
			    !_lwt_FaceHasOnlyThreeEdges(
				topo, edge->face_left, edge->edge_id, replacedBy[0], replacedBy[1], &left_only))
				return -1;

			if (right_only && !left_only)
			{
				collapsedFace = edge->face_right;
				replacingFace = edge->face_left;
			}
			else if (left_only && !right_only)
			{
				collapsedFace = edge->face_left;
				replacingFace = edge->face_right;
			}
			else
			{
				/* 2. Fall back to geometric winding from old to snapped line. */
				POINTARRAY *ring = _lwt_BuildOpenEdgeMotionRing(edge->geom, new_line);
				int sign = 0;
				bool valid = ptarray_signed_area_sign(ring, &sign);
				ptarray_free(ring);
				if (valid && sign != 0)
				{
					collapsedFace = sign < 0 ? edge->face_left : edge->face_right;
					replacingFace = sign < 0 ? edge->face_right : edge->face_left;
				}
				/* 3. If winding yielded zero area or universe face 0,
				 *    accept a unique positive shared-face match. */
				if (collapsedFace <= 0)
				{
					if (right_matches && !left_matches)
					{
						collapsedFace = edge->face_right;
						replacingFace = edge->face_left;
					}
					else if (left_matches && !right_matches)
					{
						collapsedFace = edge->face_left;
						replacingFace = edge->face_right;
					}
				}
			}
			if (collapsedFace <= 0)
			{
				lwerror("Could not identify collapsed face of edge %" LWTFMT_ELEMID, edge->edge_id);
				return -1;
			}
		}

		bool relabel_face =
		    (snap->split_faces || (collapsedFace >= 0 && replacingFace >= 0)) && collapsedFace >= 0;
		bool collapsed_face_survives = false;
		bool collapsed_face_has_edges = false;
		if (relabel_face)
		{
			/*
			 * Before relabelling neighbours or retiring collapsedFace, check
			 * whether any edge outside edge/replacedBy or any isolated node
			 * still references it.
			 */
			uint64_t n_face_edges = 1;
			LWT_ISO_EDGE *face_edges =
			    lwt_be_getEdgeByFace(topo, &collapsedFace, &n_face_edges, LWT_COL_EDGE_EDGE_ID, NULL);
			if (n_face_edges == UINT64_MAX)
			{
				if (face_edges)
					_lwt_release_edges(face_edges, 0);
				PGTOPO_BE_ERROR();
				return -1;
			}
			for (uint64_t i = 0; i < n_face_edges; ++i)
			{
				LWT_ELEMID fid = face_edges[i].edge_id;
				if (fid != edge->edge_id && fid != replacedBy[0] && fid != replacedBy[1])
				{
					collapsed_face_survives = true;
					collapsed_face_has_edges = true;
					break;
				}
			}
			if (face_edges)
				_lwt_release_edges(face_edges, n_face_edges);

			if (!collapsed_face_survives)
			{
				uint64_t n_face_nodes = 1;
				LWT_ISO_NODE *face_nodes = lwt_be_getNodeByFace(
				    topo, &collapsedFace, &n_face_nodes, LWT_COL_NODE_NODE_ID, NULL);
				if (n_face_nodes == UINT64_MAX)
				{
					if (face_nodes)
						_lwt_release_nodes(face_nodes, 0);
					PGTOPO_BE_ERROR();
					return -1;
				}
				if (n_face_nodes > 0)
					collapsed_face_survives = true;
				if (face_nodes)
					_lwt_release_nodes(face_nodes, n_face_nodes);
			}
		}

		for (uint32_t end = 0; end < 2; ++end)
		{
			LWT_ELEMID old_link = end ? -edge->edge_id : edge->edge_id;
			LWT_ELEMID new_link = end ? edge->next_left : edge->next_right;
			for (uint64_t i = 0; i < ends[end]->numEdges; ++i)
			{
				const LWT_ISO_EDGE *in = &ends[end]->edges[i];
				if (in->edge_id == edge->edge_id)
					continue;

				bool right = in->next_right == old_link;
				if (!right && in->next_left != old_link)
					continue;

				LWT_ISO_EDGE update = {.edge_id = in->edge_id};
				int fields;
				if (right)
				{
					update.next_right = new_link;
					fields = LWT_COL_EDGE_NEXT_RIGHT;
					if (relabel_face && !collapsed_face_survives && in->face_right == collapsedFace)
					{
						update.face_right = replacingFace;
						fields |= LWT_COL_EDGE_FACE_RIGHT;
					}
				}
				else
				{
					update.next_left = new_link;
					fields = LWT_COL_EDGE_NEXT_LEFT;
					if (relabel_face && !collapsed_face_survives && in->face_left == collapsedFace)
					{
						update.face_left = replacingFace;
						fields |= LWT_COL_EDGE_FACE_LEFT;
					}
				}
				if (!_lwt_UpdateCollapsedEdgeNeighbour(topo, &update, fields))
					return -1;
				break;
			}
		}

		if (relabel_face && !collapsed_face_survives)
		{
			/* The predecessor updates cover one side of each endpoint.
			 * Relabel the remaining side on the collapsed face's successor. */
			LWT_ELEMID successor = collapsedFace == edge->face_right ? edge->next_right : edge->next_left;
			LWT_ISO_EDGE update = {.edge_id = llabs(successor)};
			updateFlags = successor < 0 ? LWT_COL_EDGE_FACE_RIGHT : LWT_COL_EDGE_FACE_LEFT;
			if (successor < 0)
				update.face_right = replacingFace;
			else
				update.face_left = replacingFace;
			if (!_lwt_UpdateCollapsedEdgeNeighbour(topo, &update, updateFlags))
				return -1;
		}

		if (!_lwt_UpdateTopoGeomEdgeReuse(topo, edge, signed_replacements[0], signed_replacements[1]))
		{
			PGTOPO_BE_ERROR();
			return -1;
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

		if (relabel_face)
		{
			if (!collapsed_face_survives)
			{
				uint64_t n_face_edges = 1;
				LWT_ISO_EDGE *face_edges = lwt_be_getEdgeByFace(
				    topo, &collapsedFace, &n_face_edges, LWT_COL_EDGE_EDGE_ID, NULL);
				if (n_face_edges == UINT64_MAX)
				{
					if (face_edges)
						_lwt_release_edges(face_edges, 0);
					PGTOPO_BE_ERROR();
					return -1;
				}
				if (n_face_edges > 0)
				{
					collapsed_face_survives = true;
					collapsed_face_has_edges = true;
				}
				if (face_edges)
					_lwt_release_edges(face_edges, n_face_edges);
			}

			if (collapsed_face_survives)
			{
				/* Keep surviving face labels and TopoGeometry membership intact. */
				LWT_ELEMID refresh_faces[2] = {
				    collapsed_face_has_edges && collapsedFace > 0 ? collapsedFace : 0,
				    replacingFace > 0 ? replacingFace : 0};
				if (_lwt_UpdateFaceMBRs(topo, refresh_faces, 2) < 0)
					return -1;
			}
			else
			{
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
			}
		}
		else if (snap->pending_edges)
		{
			/* When an existing boundary edge between two distinct faces
			 * collapses onto unlabelled (-1/-1) replacement halves in batch
			 * mode, propagate its oriented face labels onto those halves so
			 * batch face resolution does not merge the two sides across -1. */
			if (edge->face_left >= 0 && edge->face_right >= 0 && edge->face_left != edge->face_right)
			{
				uint32_t k;
				for (k = 0; k < 2; ++k)
				{
					LWT_ELEMID rid = replacedBy[k];
					const LWT_ISO_EDGE *rep = NULL;
					uint32_t end;
					if (k == 1 && rid == replacedBy[0])
						continue;
					for (end = 0; !rep && end < 2; ++end)
					{
						uint64_t i;
						for (i = 0; i < ends[end]->numEdges; ++i)
						{
							if (ends[end]->edges[i].edge_id == rid)
							{
								rep = &ends[end]->edges[i];
								break;
							}
						}
					}
					if (rep && rep->face_left < 0 && rep->face_right < 0)
					{
						LWT_ISO_EDGE rsel = {.edge_id = rid};
						LWT_ISO_EDGE rupd = {0};
						rupd.face_left =
						    signed_replacements[k] > 0 ? edge->face_left : edge->face_right;
						rupd.face_right =
						    signed_replacements[k] > 0 ? edge->face_right : edge->face_left;
						if (!_lwt_UpdateSplitEdge(topo,
									  &rsel,
									  &rupd,
									  LWT_COL_EDGE_FACE_LEFT |
									      LWT_COL_EDGE_FACE_RIGHT))
							return -1;
					}
				}
			}
			/* Record both replacement edges so batch resolution still sees
			 * surviving edges whose faces were deferred across the collapse. */
			_lwt_BatchNodeListPush(snap->pending_edges, replacedBy[0]);
			_lwt_BatchNodeListPush(snap->pending_edges, replacedBy[1]);
		}

		if (history)
		{
			_lwt_EdgeHistoryRecordSplit(history,
						    edge->edge_id,
						    replacedBy[0],
						    signed_replacements[0] > 0 ? 1 : -1,
						    replacedBy[1],
						    signed_replacements[1] > 0 ? 1 : -1);
		}

		if (changed)
			*changed = true;

		if (result)
		{
			result[0] = signed_replacements[0];
			result[1] = signed_replacements[1];
		}

		return 0;
	}

	lwerror("Don't know how to deal with edge %" LWTFMT_ELEMID " replaced by edges %" LWTFMT_ELEMID
		" and %" LWTFMT_ELEMID,
		edge->edge_id,
		replacedBy[0],
		replacedBy[1]);

	return -1;
}

static int
_lwt_ApplySnapEdge(LWT_TOPOLOGY *topo,
		   LWT_ISO_NODE *node,
		   LWT_ISO_EDGE *edge,
		   LWCOLLECTION *split,
		   LWLINE *new_line,
		   const LWT_ELEMID *reuse,
		   LWT_ELEMID *result,
		   const LWT_SnapContext *snap,
		   bool motion_checked,
		   bool skip_invalid_motion,
		   bool *changed)
{
	LWT_SNAPPED_EDGE_STATE state = {0};
	int status = _lwt_ApplySnapEdgeWithState(topo,
						 node,
						 edge,
						 split,
						 new_line,
						 reuse,
						 result,
						 snap,
						 motion_checked,
						 skip_invalid_motion,
						 changed,
						 &state);
	/* The star borrows edge entries from the split-node snapshot. */
	if (state.star)
		lwt_edgeEndStar_release(state.star);
	if (state.split)
		lwt_nodeEdges_release(state.split);
	if (state.last)
		lwt_nodeEdges_release(state.last);
	if (state.first)
		lwt_nodeEdges_release(state.first);
	return status;
}

static bool
_lwt_SegmentWithinTol(const POINT2D *target, const POINT2D *a, const POINT2D *b, double tol)
{
	DISTPTS dl;
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	if (!lw_dist2d_pt_seg(target, a, b, &dl))
		return false;
	return dl.distance == 0.0 || dl.distance < tol;
}

/*
 * Identify interior vertices separating distinct visits to the open tol-ball
 * around target. Splitting once per gap reduces a multi-visit edge to
 * single-visit sub-edges handled by the existing co-snap machinery.
 */
static uint32_t
_lwt_FindMultiVisitSplitVertices(const POINTARRAY *pa, const POINT2D *target, double tol, uint32_t **out_splits)
{
	if (out_splits)
		*out_splits = NULL;
	if (tol <= 0.0 || !pa || pa->npoints < 3)
		return 0;

	uint32_t *splits = NULL;
	uint32_t count = 0;
	uint32_t cap = 0;
	bool seen_visit = false;
	uint32_t best_vertex = UINT32_MAX;
	double best_dist = -1.0;

	for (uint32_t i = 0; i + 1 < pa->npoints; ++i)
	{
		if (seen_visit && i > 0)
		{
			double vd = distance2d_pt_pt(target, getPoint2d_cp(pa, i));
			if (!(vd == 0.0 || vd < tol) && vd > best_dist)
			{
				best_vertex = i;
				best_dist = vd;
			}
		}
		if (_lwt_SegmentWithinTol(target, getPoint2d_cp(pa, i), getPoint2d_cp(pa, i + 1), tol))
		{
			if (seen_visit && best_vertex != UINT32_MAX)
			{
				if (out_splits)
				{
					if (count == cap)
					{
						cap = cap ? cap * 2 : 4;
						splits = splits ? lwrealloc(splits, sizeof(*splits) * cap)
								: lwalloc(sizeof(*splits) * cap);
					}
					splits[count] = best_vertex;
				}
				++count;
				best_vertex = UINT32_MAX;
				best_dist = -1.0;
			}
			seen_visit = true;
		}
	}

	if (out_splits)
		*out_splits = splits;
	return count;
}

static bool
_lwt_AnyMultiVisitEdges(const LWT_ISO_EDGE *edges, uint64_t num, const POINT2D *target, double tol)
{
	if (tol <= 0.0)
		return false;
	for (uint64_t i = 0; i < num; ++i)
	{
		if (_lwt_FindMultiVisitSplitVertices(edges[i].geom->points, target, tol, NULL) > 0)
			return true;
	}
	return false;
}

static LWT_ELEMID
_lwt_SplitEdgeAtVertex(LWT_TOPOLOGY *topo,
		       LWT_ELEMID edge_id,
		       const POINTARRAY *pa,
		       uint32_t idx,
		       int32_t srid,
		       LWT_EdgeHistory *history,
		       LWT_ELEMID *new_edge_id)
{
	POINT4D p4d;
	getPoint4d_p(pa, idx, &p4d);
	LWPOINT *pt = FLAGS_GET_Z(pa->flags) ? lwpoint_make3dz(srid, p4d.x, p4d.y, p4d.z)
					     : lwpoint_make2d(srid, p4d.x, p4d.y);
	if (!pt)
		return -1;

	LWT_ISO_EDGE *oldedge = NULL;
	LWCOLLECTION *split_col = _lwt_EdgeSplit(topo, edge_id, pt, 1, 0, &oldedge, NULL);
	if (!split_col)
	{
		lwpoint_free(pt);
		return -1;
	}
	LWT_ELEMID nid = _lwt_ModEdgeSplitApply(topo, oldedge, pt, NULL, split_col, false, history, new_edge_id, 0);
	_lwt_release_edges(oldedge, 1);
	lwcollection_free(split_col);
	lwpoint_free(pt);
	return nid;
}

static bool
_lwt_HealTempSplitNodes(LWT_TOPOLOGY *topo,
			 const LWT_ELEMID *temp_nodes,
			 size_t n_temp_nodes,
			 LWT_EdgeHistory *history,
			 size_t *healed_out)
{
	size_t healed = 0;
	for (size_t k = n_temp_nodes; k > 0; --k)
	{
		LWT_ELEMID nid = temp_nodes[k - 1];
		uint64_t n_inc = 1;
		LWT_ISO_EDGE *inc = lwt_be_getEdgeByNode(
		    topo, &nid, &n_inc, LWT_COL_EDGE_EDGE_ID | LWT_COL_EDGE_START_NODE | LWT_COL_EDGE_END_NODE);
		if (n_inc == UINT64_MAX)
		{
			PGTOPO_BE_ERROR();
			return false;
		}
		if (inc && n_inc == 2 && inc[0].edge_id != inc[1].edge_id && inc[0].start_node != inc[0].end_node &&
		    inc[1].start_node != inc[1].end_node)
		{
			LWT_ISO_EDGE e1 = inc[0].edge_id < inc[1].edge_id ? inc[0] : inc[1];
			LWT_ISO_EDGE e2 = inc[0].edge_id < inc[1].edge_id ? inc[1] : inc[0];
			int dir = (e1.end_node == nid) ? 1 : -1;
			_lwt_release_edges(inc, n_inc);
			if (_lwt_HealEdges(topo, e1.edge_id, e2.edge_id, 1, dir) < 0)
				return false;
			_lwt_EdgeHistoryRecordHeal(history, e2.edge_id);
			++healed;
		}
		else if (inc)
		{
			_lwt_release_edges(inc, n_inc);
		}
	}
	if (healed_out)
		*healed_out = healed;
	return true;
}

static bool
_lwt_ExpandMultiVisitEdges(LWT_TOPOLOGY *topo,
			   const LWT_ISO_EDGE *edges,
			   uint64_t num,
			   const POINT2D *target,
			   double tol,
			   LWT_EdgeHistory *history,
			   LWT_ISO_EDGE **expanded_out,
			   uint64_t *expanded_num_out,
			   LWT_ELEMID **temp_nodes_out,
			   size_t *n_temp_nodes_out)
{
	size_t id_cap = (size_t)num * 2 + 4;
	size_t node_cap = 4;
	LWT_ELEMID *all_ids = lwalloc(sizeof(*all_ids) * id_cap);
	LWT_ELEMID *temp_nodes = lwalloc(sizeof(*temp_nodes) * node_cap);
	size_t n_ids = 0;
	size_t n_nodes = 0;
	bool ok = true;

	for (uint64_t i = 0; i < num && ok; ++i)
	{
		if (n_ids == id_cap)
		{
			id_cap *= 2;
			all_ids = lwrealloc(all_ids, sizeof(*all_ids) * id_cap);
		}
		all_ids[n_ids++] = edges[i].edge_id;

		uint32_t *splits = NULL;
		uint32_t n_splits = _lwt_FindMultiVisitSplitVertices(edges[i].geom->points, target, tol, &splits);
		for (uint32_t s = n_splits; s > 0 && ok; --s)
		{
			LWT_ELEMID new_edge_id = 0;
			LWT_ELEMID nid = _lwt_SplitEdgeAtVertex(topo,
								edges[i].edge_id,
								edges[i].geom->points,
								splits[s - 1],
								edges[i].geom->srid,
								history,
								&new_edge_id);
			if (nid < 0 || new_edge_id <= 0)
			{
				ok = false;
				break;
			}
			if (n_ids == id_cap)
			{
				id_cap *= 2;
				all_ids = lwrealloc(all_ids, sizeof(*all_ids) * id_cap);
			}
			if (n_nodes == node_cap)
			{
				node_cap *= 2;
				temp_nodes = lwrealloc(temp_nodes, sizeof(*temp_nodes) * node_cap);
			}
			all_ids[n_ids++] = new_edge_id;
			temp_nodes[n_nodes++] = nid;
		}
		if (splits)
			lwfree(splits);
	}

	if (!ok)
	{
		_lwt_HealTempSplitNodes(topo, temp_nodes, n_nodes, history, NULL);
		lwfree(all_ids);
		lwfree(temp_nodes);
		return false;
	}

	uint64_t n_reloaded = n_ids;
	LWT_ISO_EDGE *reloaded = lwt_be_getEdgeById(topo, all_ids, &n_reloaded, LWT_COL_EDGE_ALL);
	lwfree(all_ids);
	if (!reloaded || n_reloaded != n_ids)
	{
		if (reloaded && n_reloaded != UINT64_MAX)
			_lwt_release_edges(reloaded, n_reloaded);
		if (n_reloaded == UINT64_MAX)
			PGTOPO_BE_ERROR();
		_lwt_HealTempSplitNodes(topo, temp_nodes, n_nodes, history, NULL);
		lwfree(temp_nodes);
		return false;
	}

	scored_edge *order = lwalloc(sizeof(*order) * n_reloaded);
	for (uint64_t k = 0; k < n_reloaded; ++k)
	{
		double dist = 0.0;
		ptarray_closest_segment_2d(reloaded[k].geom->points, target, &dist);
		order[k].edge = &reloaded[k];
		order[k].score = dist;
	}
	qsort(order, n_reloaded, sizeof(*order), compare_scored_edge);

	LWT_ISO_EDGE *sorted = lwalloc(sizeof(*sorted) * n_reloaded);
	for (uint64_t k = 0; k < n_reloaded; ++k)
		sorted[k] = *order[k].edge;
	lwfree(order);
	lwfree(reloaded);

	*expanded_out = sorted;
	*expanded_num_out = n_reloaded;
	*temp_nodes_out = temp_nodes;
	*n_temp_nodes_out = n_nodes;
	return true;
}

static int _lwt_SnapMultiVisitEdgeToExistingNode(LWT_TOPOLOGY *topo,
						 LWT_ISO_NODE *node,
						 LWT_ISO_EDGE *edge,
						 double tol,
						 const LWT_SnapContext *snap,
						 bool *changed);

static int
_lwt_SnapEdgeToExistingNode(LWT_TOPOLOGY *topo,
			    LWT_ISO_NODE *node,
			    LWT_ISO_EDGE *edge,
			    double tol,
			    const LWT_SnapContext *snap,
			    bool skip_invalid_motion,
			    bool *changed)
{
	if (changed)
		*changed = false;
	if (_lwt_AnyMultiVisitEdges(edge, 1, getPoint2d_cp(node->geom->point, 0), tol))
	{
		if (skip_invalid_motion)
			return 0;
		return _lwt_SnapMultiVisitEdgeToExistingNode(topo, node, edge, tol, snap, changed);
	}
	LWCOLLECTION *split;
	int status =
	    _lwt_SnapAndSplitEdge(edge->geom, lwpoint_as_lwgeom(node->geom), tol, false, false, true, &split, NULL);
	if (status <= 0)
		return status;
	/* An existing node supplies the Z of the cut in both halves. */
	if (FLAGS_GET_Z(node->geom->flags) && FLAGS_GET_Z(split->flags))
		_lwt_SetSplitNode(split, node->geom);
	LWLINE *new_line =
	    _lwt_JoinSplitEdge(lwgeom_as_lwline(split->geoms[0]), lwgeom_as_lwline(split->geoms[1]), split->srid);
	if (!new_line)
	{
		lwcollection_free(split);
		lwerror("Could not build snapped edge geometry");
		return -1;
	}
	int result = _lwt_ApplySnapEdge(
	    topo, node, edge, split, new_line, NULL, NULL, snap, false, skip_invalid_motion, changed);
	lwline_free(new_line);
	lwcollection_free(split);
	return result;
}

typedef struct {
	const LWT_ELEMID *replacement;
	bool reverse;
} LWT_COSNAP_PIECE;

typedef struct {
	LWCOLLECTION *split;
	LWLINE *line;
	LWT_COSNAP_PIECE pieces[2];
	LWT_ELEMID result[2];
} LWT_COSNAP_EDGE;

typedef struct {
	LWT_ELEMID key;
	uint64_t slot;
} LWT_COSNAP_SLOT_KEY;

/*
 * Simulated cyclic star of split-edge halves already placed around the target
 * node, kept sorted clockwise from north (matching lwt_edgeEnd_compareDirection).
 *
 * _lwt_FaceSetHas alone only checks whether two edges share any face id. When
 * stacked faces sit inside a shared outer face (universe 0 or a non-zero face),
 * an outer edge ties with an adjacent inner edge on that shared id and can be
 * split into the wrong interior sector before the intervening edges, causing
 * _lwt_FindAdjacentEdges_skip to see adjacent edges binding different faces.
 *
 * face[0] is the face immediately CCW of the ray and face[1] immediately CW
 * when looking outward from target; -1 is a wildcard (batch-mode unlabelled
 * faces or a sector disturbed by a fallback insertion).
 */
#define LWT_COSNAP_CLS_INVALID UINT64_MAX
#define LWT_COSNAP_CLS_EXISTING (UINT64_MAX - 1)

typedef struct {
	POINT2D pt;
	uint64_t cls;
	LWT_ELEMID face[2]; /* 0: ccw, 1: cw */
} LWT_COSNAP_STAR_RAY;

/* Treat -1 as a wildcard so batch-mode unlabelled faces and fallback-cleared
 * sectors stay permissive rather than rejecting valid orderings. */
static bool
_lwt_CosnapFacesMatch(LWT_ELEMID a, LWT_ELEMID b)
{ return a == b || a < 0 || b < 0; }

/* Insertion index in [0..len], or UINT64_MAX if pt shares a ray direction. */
static uint64_t
_lwt_CosnapStarLocate(const LWT_COSNAP_STAR_RAY *rays, uint64_t len, const POINT2D *target, const POINT2D *pt)
{
	uint64_t p = 0;
	while (p < len)
	{
		int c = lwt_edgeEnd_compareDirection(target, &rays[p].pt, pt);
		if (!c)
			return UINT64_MAX;
		if (c > 0)
			return p;
		p++;
	}
	return p;
}

static void
_lwt_CosnapStarInsert(LWT_COSNAP_STAR_RAY *rays, uint64_t *len, uint64_t pos, const LWT_COSNAP_STAR_RAY *ray)
{
	if (pos < *len)
		memmove(&rays[pos + 1], &rays[pos], (*len - pos) * sizeof(*rays));
	rays[pos] = *ray;
	(*len)++;
}

/*
 * Test whether splitting an edge (whose incoming/outgoing halves around target
 * are halves[0] and halves[1]) is compatible with the current partial star,
 * and optionally record that split in the star.
 *
 * mode 0: dry-run check used to rank candidates.
 * mode 2: apply the chosen edge; if it failed the strict check (fallback pick),
 *         still insert its unseen rays in azimuth order and wildcard the
 *         disturbed sector so later steps remain permissive.
 */
static bool
_lwt_CosnapStarStep(LWT_COSNAP_STAR_RAY *rays,
		    uint64_t *len,
		    const POINT2D *target,
		    const LWT_COSNAP_STAR_RAY halves[2],
		    int mode)
{
	uint64_t n = *len, idx[2] = {UINT64_MAX, UINT64_MAX};
	for (uint64_t k = 0; k < n; ++k)
		for (uint32_t j = 0; j < 2; ++j)
			if (rays[k].cls == halves[j].cls)
				idx[j] = k;

	bool ok = false;
	bool in0 = idx[0] != UINT64_MAX, in1 = idx[1] != UINT64_MAX;
	if (!in0 && !in1)
	{
		/* Neither half is placed yet: both rays must land inside the same
		 * sector (prev -> n0) so this split subdivides only one face, and
		 * their outer sides (ordered CW across north) must match it. */
		uint64_t p0 = n ? _lwt_CosnapStarLocate(rays, n, target, &halves[0].pt) : 0;
		uint64_t p1 = n ? _lwt_CosnapStarLocate(rays, n, target, &halves[1].pt) : 0;
		uint64_t n0 = p0 == n ? 0 : p0, n1 = p1 == n ? 0 : p1;
		if (!n)
			ok = lwt_edgeEnd_compareDirection(target, &halves[0].pt, &halves[1].pt) != 0;
		else if (p0 != UINT64_MAX && p1 != UINT64_MAX && n0 == n1)
		{
			uint64_t prev = n0 ? n0 - 1 : n - 1;
			/* Across north, pos == n comes CW before pos == 0. */
			int c = p0 != p1 ? (p0 > p1 ? -1 : 1)
					 : lwt_edgeEnd_compareDirection(target, &halves[0].pt, &halves[1].pt);
			uint32_t f = c < 0 ? 0 : 1;
			ok = c && _lwt_CosnapFacesMatch(rays[prev].face[1], halves[f].face[0]) &&
			     _lwt_CosnapFacesMatch(halves[1 - f].face[1], rays[n0].face[0]);
		}
		if (ok && mode)
		{
			_lwt_CosnapStarInsert(rays, len, p0, &halves[0]);
			p1 = _lwt_CosnapStarLocate(rays, *len, target, &halves[1].pt);
			if (p1 != UINT64_MAX)
				_lwt_CosnapStarInsert(rays, len, p1, &halves[1]);
		}
	}
	else if (in0 != in1)
	{
		/* One half collapses onto existing ray r: the new ray nh must enter
		 * a sector adjacent to r (side == 1 CW, side == 0 CCW) whose two
		 * bounding faces match each other and nh's outer side, mirroring the
		 * invariant enforced by _lwt_FindAdjacentEdges_skip. */
		uint64_t r = in0 ? idx[0] : idx[1];
		const LWT_COSNAP_STAR_RAY *nh = &halves[in0 ? 1 : 0];
		uint64_t pos = _lwt_CosnapStarLocate(rays, n, target, &nh->pt);
		uint64_t next = pos == n ? 0 : pos, prev = next ? next - 1 : n - 1;
		int side = prev == r ? 1 : (next == r ? 0 : -1);
		if (pos != UINT64_MAX && side >= 0)
		{
			uint64_t o = side ? next : prev;
			ok = _lwt_CosnapFacesMatch(rays[r].face[side], rays[o].face[1 - side]) &&
			     _lwt_CosnapFacesMatch(nh->face[side], rays[o].face[1 - side]);
			if (ok && mode)
			{
				rays[r].face[side] = nh->face[1 - side];
				_lwt_CosnapStarInsert(rays, len, pos, nh);
			}
		}
	}
	else if (idx[0] != idx[1])
	{
		/* Both halves reuse existing rays: they must already be adjacent on
		 * the side being swept away, so collapsing the edge replaces that
		 * sliver face with the edge's opposite face between them. */
		bool m[2];
		for (uint32_t s = 0; s < 2; ++s)
			m[s] = (idx[s] + 1) % n == idx[1 - s] &&
			       _lwt_CosnapFacesMatch(rays[idx[s]].face[1], halves[s].face[0]) &&
			       _lwt_CosnapFacesMatch(rays[idx[1 - s]].face[0], halves[1 - s].face[1]);
		ok = m[0] || m[1];
		if (ok && !mode)
			return true;
		if (ok && m[0] != m[1])
		{
			uint32_t w = m[0] ? 0 : 1;
			rays[idx[w]].face[1] = halves[w].face[1];
			rays[idx[1 - w]].face[0] = halves[1 - w].face[0];
		}
		else if (ok) /* 2-ray lens: collapse side depends on motion, leave permissive */
			rays[idx[0]].face[0] = rays[idx[0]].face[1] = rays[idx[1]].face[0] = rays[idx[1]].face[1] = -1;
	}
	if (!ok && mode == 2)
		/* Fallback pick (e.g. existing_node with unplaced neighbours): keep
		 * rays sorted and mark the disturbed sector unknown (-1). */
		for (uint32_t h = 0; h < 2; ++h)
		{
			uint64_t pos = _lwt_CosnapStarLocate(rays, *len, target, &halves[h].pt);
			if (idx[h] != UINT64_MAX || pos == UINT64_MAX)
				continue;
			if (*len)
			{
				uint64_t next = pos == *len ? 0 : pos, prev = next ? next - 1 : *len - 1;
				rays[prev].face[1] = rays[next].face[0] = -1;
			}
			LWT_COSNAP_STAR_RAY u = {.pt = halves[h].pt, .cls = halves[h].cls, .face = {-1, -1}};
			_lwt_CosnapStarInsert(rays, len, pos, &u);
		}
	return ok;
}

typedef struct {
	bool has_span;
	uint64_t sector;
	bool at_ccw_wall;
	bool at_cw_wall;
	POINT2D ccw_pt;
	uint64_t ccw_pos;
	POINT2D cw_pt;
	uint64_t cw_pos;
} LWT_COSNAP_SPAN;

/* Compare two rays placed in the same star sector, ordered CW from north.
 * When the sector wraps across north (sector == 0), insertion index n lies
 * CW before index 0. */
static int
_lwt_CosnapSectorRayCmp(const POINT2D *target,
			const POINT2D *a_pt,
			uint64_t a_pos,
			const POINT2D *b_pt,
			uint64_t b_pos,
			bool wraps_north)
{
	if (wraps_north && a_pos != b_pos)
		return a_pos > b_pos ? -1 : 1;
	return lwt_edgeEnd_compareDirection(target, a_pt, b_pt);
}

static void
_lwt_CosnapStarSpan(const LWT_COSNAP_STAR_RAY *rays,
		    uint64_t n,
		    const POINT2D *target,
		    const LWT_COSNAP_STAR_RAY halves[2],
		    LWT_COSNAP_SPAN *out)
{
	memset(out, 0, sizeof(*out));
	if (!n)
		return;
	uint64_t idx[2] = {UINT64_MAX, UINT64_MAX};
	for (uint64_t k = 0; k < n; ++k)
		for (uint32_t j = 0; j < 2; ++j)
			if (rays[k].cls == halves[j].cls)
				idx[j] = k;

	bool in0 = idx[0] != UINT64_MAX, in1 = idx[1] != UINT64_MAX;
	if (!in0 && !in1)
	{
		uint64_t p0 = _lwt_CosnapStarLocate(rays, n, target, &halves[0].pt);
		uint64_t p1 = _lwt_CosnapStarLocate(rays, n, target, &halves[1].pt);
		uint64_t s0 = p0 == n ? 0 : p0;
		uint64_t s1 = p1 == n ? 0 : p1;
		if (p0 == UINT64_MAX || p1 == UINT64_MAX || s0 != s1)
			return;
		int c = _lwt_CosnapSectorRayCmp(target, &halves[0].pt, p0, &halves[1].pt, p1, s0 == 0);
		if (!c)
			return;
		out->has_span = true;
		out->sector = s0;
		if (c < 0)
		{
			out->ccw_pt = halves[0].pt;
			out->ccw_pos = p0;
			out->cw_pt = halves[1].pt;
			out->cw_pos = p1;
		}
		else
		{
			out->ccw_pt = halves[1].pt;
			out->ccw_pos = p1;
			out->cw_pt = halves[0].pt;
			out->cw_pos = p0;
		}
	}
	else if (in0 != in1)
	{
		uint64_t existing_idx = in0 ? idx[0] : idx[1];
		const LWT_COSNAP_STAR_RAY *new_half = &halves[in0 ? 1 : 0];
		uint64_t pos = _lwt_CosnapStarLocate(rays, n, target, &new_half->pt);
		if (pos == UINT64_MAX)
			return;
		uint64_t next = pos == n ? 0 : pos;
		uint64_t prev = next ? next - 1 : n - 1;
		if (prev == existing_idx)
		{
			out->has_span = true;
			out->sector = next;
			out->at_ccw_wall = true;
			out->cw_pt = new_half->pt;
			out->cw_pos = pos;
		}
		else if (next == existing_idx)
		{
			out->has_span = true;
			out->sector = next;
			out->at_cw_wall = true;
			out->ccw_pt = new_half->pt;
			out->ccw_pos = pos;
		}
	}
}

/* True if outer's angular span in the same sector strictly encloses inner's. */
static bool
_lwt_CosnapSpanContains(const POINT2D *target, const LWT_COSNAP_SPAN *outer, const LWT_COSNAP_SPAN *inner)
{
	if (!outer->has_span || !inner->has_span || outer->sector != inner->sector)
		return false;
	bool wraps_north = (outer->sector == 0);
	bool ccw_strict = false;
	bool cw_strict = false;

	if (outer->at_ccw_wall)
		ccw_strict = !inner->at_ccw_wall;
	else if (inner->at_ccw_wall)
		return false;
	else
	{
		int cmp = _lwt_CosnapSectorRayCmp(
		    target, &outer->ccw_pt, outer->ccw_pos, &inner->ccw_pt, inner->ccw_pos, wraps_north);
		if (cmp > 0)
			return false;
		ccw_strict = (cmp < 0);
	}

	if (outer->at_cw_wall)
		cw_strict = !inner->at_cw_wall;
	else if (inner->at_cw_wall)
		return false;
	else
	{
		int cmp = _lwt_CosnapSectorRayCmp(
		    target, &inner->cw_pt, inner->cw_pos, &outer->cw_pt, outer->cw_pos, wraps_north);
		if (cmp > 0)
			return false;
		cw_strict = (cmp < 0);
	}

	return ccw_strict || cw_strict;
}

static int
_lwt_CompareCosnapSlotKey(const void *a, const void *b)
{
	const LWT_COSNAP_SLOT_KEY *ka = (const LWT_COSNAP_SLOT_KEY *)a;
	const LWT_COSNAP_SLOT_KEY *kb = (const LWT_COSNAP_SLOT_KEY *)b;
	if (ka->key < kb->key)
		return -1;
	if (ka->key > kb->key)
		return 1;
	if (ka->slot < kb->slot)
		return -1;
	if (ka->slot > kb->slot)
		return 1;
	return 0;
}

static uint64_t
_lwt_CosnapDsuFind(uint64_t *parent, uint8_t *parity, uint64_t x, uint8_t *rev_out)
{
	uint64_t root = x;
	uint8_t acc = 0;
	while (parent[root] != root)
	{
		acc ^= parity[root];
		root = parent[root];
	}
	uint64_t cur = x;
	uint8_t cur_rev = acc;
	while (parent[cur] != root)
	{
		uint64_t next = parent[cur];
		uint8_t next_rev = cur_rev ^ parity[cur];
		parent[cur] = root;
		parity[cur] = cur_rev;
		cur = next;
		cur_rev = next_rev;
	}
	*rev_out = acc;
	return root;
}

static void
_lwt_CosnapMarkSignedAdj(const LWT_COSNAP_SLOT_KEY *arr,
			 uint64_t count,
			 LWT_ELEMID key,
			 uint64_t cls_root,
			 const uint64_t *parent,
			 const uint64_t *placed_rank,
			 uint8_t *signed_adj)
{
	if (!key || !count)
		return;
	uint64_t lo = 0, hi = count;
	while (lo < hi)
	{
		uint64_t mid = lo + (hi - lo) / 2;
		if (arr[mid].key < key)
			lo = mid + 1;
		else
			hi = mid;
	}
	for (uint64_t idx = lo; idx < count && arr[idx].key == key; ++idx)
	{
		uint64_t other_slot = arr[idx].slot;
		if (parent[other_slot] == cls_root && placed_rank[other_slot / 2] == UINT64_MAX)
			signed_adj[other_slot / 2] = 1;
	}
}

static void
_lwt_FaceSetInsert(LWT_ELEMID *tab, size_t mask, LWT_ELEMID fid)
{
	if (fid < 0)
		return;
	size_t idx = (size_t)(((uint64_t)fid * 11400714819323198485ULL) & mask);
	while (tab[idx] != -1 && tab[idx] != fid)
		idx = (idx + 1) & mask;
	tab[idx] = fid;
}

static bool
_lwt_FaceSetHas(const LWT_ELEMID *tab, size_t mask, LWT_ELEMID fid)
{
	if (fid < 0)
		return false;
	size_t idx = (size_t)(((uint64_t)fid * 11400714819323198485ULL) & mask);
	while (tab[idx] != -1)
	{
		if (tab[idx] == fid)
			return true;
		idx = (idx + 1) & mask;
	}
	return false;
}

/*
 * A sweep against another moving edge compares incompatible stages of the
 * same operation. Exempt participants only after checking their final halves,
 * ordering participants so each split matches the cyclic star and adjacent
 * sector faces around the target node before binding replacements.
 */
static bool
_lwt_CheckCosnapPairs(LWT_TOPOLOGY *topo,
		      const LWT_ISO_EDGE *edges,
		      LWT_COSNAP_EDGE *plan,
		      uint64_t num,
		      const POINT2D *target,
		      uint64_t *order,
		      LWT_ELEMID existing_node_id,
		      bool report_errors,
		      bool *abort_out)
{
	bool existing_node = (existing_node_id > 0);
	if (abort_out)
		*abort_out = false;
	if (num == 0)
		return true;
	size_t max_ray_elems = LW_MAX_ALLOC_SIZE / sizeof(LWT_COSNAP_STAR_RAY);
	if (num > max_ray_elems / 2 || num > LW_MAX_ALLOC_SIZE / sizeof(LWT_COSNAP_SPAN))
		return false;

	uint64_t nslots = 2 * num;
	uint64_t *parent = lwalloc(nslots * sizeof(*parent));
	uint8_t *parity = lwalloc0(nslots * sizeof(*parity));
	for (uint64_t s = 0; s < nslots; ++s)
		parent[s] = s;

	bool has_equal = false;
	bool interrupted = false;

	for (uint64_t i = 1; i < num && !interrupted; ++i)
	{
		LW_ON_INTERRUPT({
			interrupted = true;
			break;
		});
		if (!plan[i].split)
			continue;
		for (uint64_t j = 0; j < i && !interrupted; ++j)
		{
			LW_ON_INTERRUPT({
				interrupted = true;
				break;
			});
			if (!plan[j].split)
				continue;
			for (uint32_t a = 0; a < 2; ++a)
			{
				const LWLINE *first = lwgeom_as_lwline(plan[i].split->geoms[a]);
				for (uint32_t b = 0; b < 2; ++b)
				{
					uint64_t sa = 2 * i + a;
					uint64_t sb = 2 * j + b;
					uint8_t pa = 0, pb = 0;
					uint64_t ra = _lwt_CosnapDsuFind(parent, parity, sa, &pa);
					uint64_t rb = _lwt_CosnapDsuFind(parent, parity, sb, &pb);
					if (ra == rb)
						continue;
					const LWLINE *second = lwgeom_as_lwline(plan[j].split->geoms[b]);
					if (!lwt_LineHaveNonBoundary2DIntersection(first, second))
						continue;
					if (!_lwt_lines_geos_equal(first, second))
					{
						lwfree(parity);
						lwfree(parent);
						if (report_errors)
							lwerror("snapping edges %" LWTFMT_ELEMID " and %" LWTFMT_ELEMID
								" to new node would create a non-boundary intersection",
								edges[i].edge_id,
								edges[j].edge_id);
						return false;
					}
					uint8_t rev = !P2D_SAME_STRICT(getPoint2d_cp(first->points, 0),
								       getPoint2d_cp(second->points, 0))
							  ? 1U
							  : 0U;
					parent[rb] = ra;
					parity[rb] = (uint8_t)(pa ^ pb ^ rev);
					has_equal = true;
				}
			}
		}
	}

	if (interrupted)
	{
		lwfree(parity);
		lwfree(parent);
		if (abort_out)
			*abort_out = true;
		return false;
	}

	/* 3+ co-snapped edges still need star-consistent ordering even without
	 * equal halves so outer edges are not split into interior face sectors. */
	if (!has_equal && num <= 2 && !existing_node)
	{
		lwfree(parity);
		lwfree(parent);
		for (uint64_t i = 0; i < num; ++i)
			order[i] = i;
		return true;
	}

	/* Fetch existing incident edges early (while only parent/parity exist)
	 * so any backend or capacity failure exits cleanly without a goto chain. */
	uint64_t n_inc = 0;
	LWT_ISO_EDGE *inc_edges = NULL;
	if (existing_node_id > 0)
	{
		n_inc = 1;
		inc_edges = lwt_be_getEdgeByNode(topo, &existing_node_id, &n_inc, LWT_COL_EDGE_ALL);
		if (n_inc == UINT64_MAX || n_inc > (max_ray_elems - nslots) / 2)
		{
			if (n_inc == UINT64_MAX)
				PGTOPO_BE_ERROR();
			if (inc_edges)
				_lwt_release_edges(inc_edges, n_inc == UINT64_MAX ? 0 : n_inc);
			lwfree(parity);
			lwfree(parent);
			if (abort_out)
				*abort_out = true;
			return false;
		}
	}

	for (uint64_t s = 0; s < nslots; ++s)
	{
		uint8_t p = 0;
		uint64_t r = _lwt_CosnapDsuFind(parent, parity, s, &p);
		parent[s] = r;
		parity[s] = p;
	}

	uint64_t *cls_head = lwalloc(nslots * sizeof(*cls_head));
	uint64_t *cls_next = lwalloc(nslots * sizeof(*cls_next));
	uint64_t *cls_rep = lwalloc(nslots * sizeof(*cls_rep));
	uint64_t *cls_size = lwalloc0(nslots * sizeof(*cls_size));
	for (uint64_t s = 0; s < nslots; ++s)
	{
		cls_head[s] = UINT64_MAX;
		cls_next[s] = UINT64_MAX;
		cls_rep[s] = UINT64_MAX;
	}
	for (uint64_t s = 0; s < nslots; ++s)
	{
		if (!plan[s / 2].split)
			continue;
		uint64_t r = parent[s];
		cls_next[s] = cls_head[r];
		cls_head[r] = s;
		cls_size[r]++;
	}

	LWT_COSNAP_SLOT_KEY *by_signed = lwalloc(nslots * sizeof(*by_signed));
	LWT_COSNAP_SLOT_KEY *by_next = lwalloc(nslots * sizeof(*by_next));
	uint64_t n_active_slots = 0;
	for (uint64_t i = 0; i < num; ++i)
	{
		if (!plan[i].split)
			continue;
		for (uint32_t h = 0; h < 2; ++h)
		{
			uint64_t s = 2 * i + h;
			if (cls_size[parent[s]] <= 1)
				continue;
			by_signed[n_active_slots] =
			    (LWT_COSNAP_SLOT_KEY){.key = h ? -edges[i].edge_id : edges[i].edge_id, .slot = s};
			by_next[n_active_slots] =
			    (LWT_COSNAP_SLOT_KEY){.key = h ? edges[i].next_left : edges[i].next_right, .slot = s};
			n_active_slots++;
		}
	}
	if (n_active_slots > 1)
	{
		qsort(by_signed, n_active_slots, sizeof(*by_signed), _lwt_CompareCosnapSlotKey);
		qsort(by_next, n_active_slots, sizeof(*by_next), _lwt_CompareCosnapSlotKey);
	}

	size_t face_cap = 8;
	while (face_cap < 4 * num)
	{
		if (face_cap > LW_MAX_ALLOC_SIZE / (2 * sizeof(LWT_ELEMID)))
		{
			if (inc_edges)
				_lwt_release_edges(inc_edges, n_inc);
			lwfree(by_next);
			lwfree(by_signed);
			lwfree(cls_size);
			lwfree(cls_rep);
			lwfree(cls_next);
			lwfree(cls_head);
			lwfree(parity);
			lwfree(parent);
			return false;
		}
		face_cap *= 2;
	}
	size_t face_mask = face_cap - 1;
	LWT_ELEMID *placed_faces = lwalloc(face_cap * sizeof(*placed_faces));
	for (size_t f = 0; f < face_cap; ++f)
		placed_faces[f] = -1;

	/* Precompute outward rays and sector faces around target for each split
	 * edge. Incoming half (h=0) looks backward along the edge, so CCW is
	 * face_right and CW is face_left; outgoing half (h=1) is the reverse.
	 * Mark degenerate halves with LWT_COSNAP_CLS_INVALID to skip star check. */
	LWT_COSNAP_STAR_RAY(*edge_rays)[2] = lwalloc0(num * sizeof(*edge_rays));
	LWT_COSNAP_STAR_RAY *star_rays = lwalloc((nslots + 2 * n_inc) * sizeof(*star_rays));
	uint64_t star_len = 0;
	if (inc_edges)
	{
		for (uint64_t k = 0; k < n_inc; ++k)
		{
			const LWT_ISO_EDGE *ie = &inc_edges[k];
			if (!ie->geom || !ie->geom->points)
				continue;
			const POINTARRAY *pa = ie->geom->points;
			for (int h = 0; h < 2; ++h)
			{
				LWT_ELEMID nid = h ? ie->start_node : ie->end_node;
				if (nid != existing_node_id)
					continue;
				LWT_COSNAP_STAR_RAY ray = {0};
				int from = h ? 0 : pa->npoints - 1;
				int dir = h ? 1 : -1;
				if (!_lwt_FirstDistinctVertex2D(pa, target, from, dir, &ray.pt))
					continue;
				uint64_t pos = _lwt_CosnapStarLocate(star_rays, star_len, target, &ray.pt);
				if (pos == UINT64_MAX)
					continue;
				ray.cls = LWT_COSNAP_CLS_EXISTING;
				ray.face[1 - h] = ie->face_left;
				ray.face[h] = ie->face_right;
				_lwt_CosnapStarInsert(star_rays, &star_len, pos, &ray);
			}
		}
		_lwt_release_edges(inc_edges, n_inc);
		inc_edges = NULL;
	}
	for (uint64_t i = 0; i < num; ++i)
	{
		if (!plan[i].split)
			continue;
		for (uint32_t h = 0; h < 2; ++h)
		{
			const POINTARRAY *pa = lwgeom_as_lwline(plan[i].split->geoms[h])->points;
			LWT_COSNAP_STAR_RAY *ray = &edge_rays[i][h];
			ray->cls = parent[2 * i + h];
			ray->face[1 - h] = edges[i].face_left;
			ray->face[h] = edges[i].face_right;
			int from = h ? 0 : pa->npoints - 1, dir = h ? 1 : -1;
			if (!_lwt_FirstDistinctVertex2D(pa, target, from, dir, &ray->pt))
			{
				edge_rays[i][0].cls = LWT_COSNAP_CLS_INVALID;
				break;
			}
		}
	}

	uint64_t *placed_rank = lwalloc(num * sizeof(*placed_rank));
	uint8_t *adj_halves = lwalloc0(num * sizeof(*adj_halves));
	uint8_t *signed_adj = lwalloc0(num * sizeof(*signed_adj));
	uint8_t *star_ok = lwalloc0(num * sizeof(*star_ok));
	LWT_COSNAP_SPAN *spans = lwalloc0(num * sizeof(*spans));
	for (uint64_t i = 0; i < num; ++i)
		placed_rank[i] = UINT64_MAX;

	for (uint64_t rank = 0; rank < num; ++rank)
	{
		LW_ON_INTERRUPT({
			interrupted = true;
			break;
		});
		uint64_t chosen = UINT64_MAX;
		if (rank == 0 && !existing_node)
		{
			chosen = 0;
		}
		else
		{
			if (star_len > 0)
			{
				for (uint64_t u = 0; u < num; ++u)
				{
					star_ok[u] = 0;
					spans[u].has_span = false;
					if (placed_rank[u] != UINT64_MAX || !plan[u].split ||
					    edge_rays[u][0].cls == LWT_COSNAP_CLS_INVALID)
						continue;
					if (_lwt_CosnapStarStep(star_rays, &star_len, target, edge_rays[u], 0))
					{
						star_ok[u] = 1;
						_lwt_CosnapStarSpan(
						    star_rays, star_len, target, edge_rays[u], &spans[u]);
					}
				}
			}
			int best_group = -1;
			int best_tier = -1;
			for (uint64_t u = 0; u < num && !interrupted; ++u)
			{
				if (placed_rank[u] != UINT64_MAX)
					continue;
				int tier;
				if (!plan[u].split)
					tier = 0;
				else if (!adj_halves[u])
				{
					/* Prefer edges sharing a face with an already-placed
					 * participant so bridge edges separate adjacent faces
					 * before disconnected pairs are inserted. */
					bool shares_face =
					    _lwt_FaceSetHas(placed_faces, face_mask, edges[u].face_left) ||
					    _lwt_FaceSetHas(placed_faces, face_mask, edges[u].face_right);
					tier = shares_face ? 2 : 1;
				}
				else if (adj_halves[u] == 3)
					tier = 3; /* both halves already placed */
				else if (!signed_adj[u])
					tier = 4; /* single-half equal neighbour */
				else
					tier = 5; /* single-half signed-linked neighbour */

				/* Star placement group:
				 *   2: star-consistent and unenclosed in its sector
				 *   1: star-consistent but enclosed by another candidate
				 *   0: fallback (degenerate or non-star-consistent) */
				int star_group = 0;
				if (plan[u].split && edge_rays[u][0].cls != LWT_COSNAP_CLS_INVALID)
				{
					bool ok =
					    star_len > 0
						? (star_ok[u] != 0)
						: _lwt_CosnapStarStep(star_rays, &star_len, target, edge_rays[u], 0);
					if (ok)
					{
						bool enclosed = false;
						if (star_len > 0 && spans[u].has_span)
						{
							for (uint64_t v = 0; v < num; ++v)
							{
								if (v == u || !star_ok[v] || !spans[v].has_span)
									continue;
								LW_ON_INTERRUPT({
									interrupted = true;
									break;
								});
								if (_lwt_CosnapSpanContains(
									target, &spans[v], &spans[u]))
								{
									enclosed = true;
									break;
								}
							}
						}
						star_group = enclosed ? 1 : 2;
					}
				}
				if (star_group > best_group || (star_group == best_group && tier > best_tier))
				{
					best_group = star_group;
					best_tier = tier;
					chosen = u;
				}
			}
			if (interrupted)
				break;
		}

		order[rank] = chosen;
		placed_rank[chosen] = rank;

		if (!plan[chosen].split)
			continue;

		if (edge_rays[chosen][0].cls != LWT_COSNAP_CLS_INVALID)
			_lwt_CosnapStarStep(star_rays, &star_len, target, edge_rays[chosen], 2);

		_lwt_FaceSetInsert(placed_faces, face_mask, edges[chosen].face_left);
		_lwt_FaceSetInsert(placed_faces, face_mask, edges[chosen].face_right);

		/* Bind each half of chosen to the earliest placed class representative. */
		for (uint32_t h = 0; h < 2; ++h)
		{
			uint64_t slot = 2 * chosen + h;
			uint64_t r = parent[slot];
			if (cls_size[r] <= 1)
				continue;
			if (cls_rep[r] != UINT64_MAX)
			{
				uint64_t rep = cls_rep[r];
				plan[chosen].pieces[h].replacement = &plan[rep / 2].result[rep & 1U];
				plan[chosen].pieces[h].reverse = (parity[slot] != parity[rep]);
			}
			else
			{
				cls_rep[r] = slot;
				for (uint64_t m = cls_head[r]; m != UINT64_MAX; m = cls_next[m])
				{
					if (placed_rank[m / 2] == UINT64_MAX)
						adj_halves[m / 2] |= (uint8_t)(1U << (m & 1U));
				}
			}
			LWT_ELEMID next_id = h ? edges[chosen].next_left : edges[chosen].next_right;
			LWT_ELEMID self_signed = h ? -edges[chosen].edge_id : edges[chosen].edge_id;
			_lwt_CosnapMarkSignedAdj(
			    by_signed, n_active_slots, next_id, r, parent, placed_rank, signed_adj);
			_lwt_CosnapMarkSignedAdj(
			    by_next, n_active_slots, self_signed, r, parent, placed_rank, signed_adj);
		}
	}

	lwfree(spans);
	lwfree(star_ok);
	lwfree(signed_adj);
	lwfree(adj_halves);
	lwfree(placed_rank);
	lwfree(placed_faces);
	lwfree(star_rays);
	lwfree(edge_rays);
	lwfree(by_next);
	lwfree(by_signed);
	lwfree(cls_size);
	lwfree(cls_rep);
	lwfree(cls_next);
	lwfree(cls_head);
	lwfree(parity);
	lwfree(parent);
	if (interrupted)
	{
		if (abort_out)
			*abort_out = true;
		return false;
	}
	return true;
}

typedef struct {
	LWT_COSNAP_EDGE *entries;
	uint64_t num;
	LWT_ELEMID *ids;
	size_t n_ids;
	LWT_EdgeEndSkips skip;
	uint64_t *order;
	bool primary_adj_validated;
} LWT_COSNAP_PLAN;

static const LWT_ELEMID *
_lwt_CosnapHalf(const LWT_COSNAP_EDGE *entry, uint32_t part)
{
	const LWT_ELEMID *replacement = entry->pieces[part].replacement;
	return replacement ? replacement : &entry->result[part];
}

/* Ends which become the same half are one neighbour in the final
 * embedding. Omit only the other copies when comparing cyclic order,
 * exactly as when applying the change to the primary edge. */
static void
_lwt_CosnapSkips(LWT_COSNAP_PLAN *ctx, const LWT_ISO_EDGE *edges, uint64_t i)
{
	for (uint32_t a = 0; a < 2; ++a)
	{
		const LWT_ELEMID *half = _lwt_CosnapHalf(&ctx->entries[i], a);
		ctx->skip.count[a] = 0;
		for (uint64_t j = 0; j < ctx->num; ++j)
		{
			if (i == j || !ctx->entries[j].split)
				continue;
			for (uint32_t b = 0; b < 2; ++b)
			{
				if (_lwt_CosnapHalf(&ctx->entries[j], b) != half)
					continue;
				ctx->skip.ids[a][ctx->skip.count[a]++] = b ? -edges[j].edge_id : edges[j].edge_id;
				break;
			}
		}
	}
}

/* Returns 1 if snapping edges[idx] sweeps both the old and snapped interiors
 * of another active participant inside its motion polygon, 0 if none, -1 on
 * error or interrupt. DE-9IM "F********" matches when interiors are disjoint. */
static int
_lwt_CosnapEdgeLeapfrogsPeer(int32_t srid,
			     const LWT_ISO_EDGE *edges,
			     const LWT_COSNAP_EDGE *entries,
			     uint64_t num,
			     uint64_t idx,
			     LWT_ELEMID *past_edge_id)
{
	LWLINE *new_i = entries[idx].line;
	if (!_lwt_ComputeChangedEdgeBoxes(edges[idx].geom->points, new_i->points, NULL, NULL))
		return 0;
	GEOSGeometry *motion_poly_g = NULL;
	GBOX mbox;
	bool has_mbox = false;
	if (_lwt_BuildEdgeMotionGEOS(srid, edges[idx].geom, new_i, &motion_poly_g, &mbox, &has_mbox) < 0)
		return -1;
	if (!motion_poly_g)
		return 0;
	int ret = 0;
	for (uint64_t j = 0; j < num && ret == 0; ++j)
	{
		LW_ON_INTERRUPT({
			ret = -1;
			break;
		});
		if (j == idx || !entries[j].split)
			continue;
		LWLINE *new_j = entries[j].line;
		const GBOX *old_box = lwgeom_get_bbox(lwline_as_lwgeom(edges[j].geom));
		const GBOX *new_box = lwgeom_get_bbox(lwline_as_lwgeom(new_j));
		if (has_mbox &&
		    ((old_box && !gbox_overlaps_2d(&mbox, old_box)) || (new_box && !gbox_overlaps_2d(&mbox, new_box))))
			continue;
		ret = _lwt_MotionPolyRelatesDisjoint(motion_poly_g, lwline_as_lwgeom(edges[j].geom), "F********");
		if (ret > 0)
			ret = _lwt_MotionPolyRelatesDisjoint(motion_poly_g, lwline_as_lwgeom(new_j), "F********");
		if (ret > 0 && past_edge_id)
			*past_edge_id = edges[j].edge_id;
	}
	GEOSGeom_destroy_r(lwgeom_geos_context(), motion_poly_g);
	return ret;
}

static bool
_lwt_CheckCosnapNeighbours(LWT_TOPOLOGY *topo,
			   const LWT_ISO_EDGE *edges,
			   LWT_COSNAP_PLAN *ctx,
			   const POINT2D *target,
			   bool existing_node,
			   bool report_errors,
			   bool *error_out)
{
	if (error_out)
		*error_out = false;
	const LWT_COSNAP_EDGE *plan = ctx->entries;
	const LWT_ELEMID *ids = ctx->ids;
	size_t n_ids = ctx->n_ids;
	ctx->primary_adj_validated = false;
	for (uint64_t i = 0; i < ctx->num; ++i)
	{
		if (!plan[i].split)
			continue;
		const LWT_ISO_EDGE *edge = &edges[i];
		/* The joined line bounds both halves. Test them independently
		 * so the new node is a boundary point of each half. */
		const GBOX *box = lwgeom_get_bbox(lwline_as_lwgeom(plan[i].line));
		uint64_t n_candidates;
		LWT_ISO_EDGE *candidates = lwt_be_getEdgeWithinBox2D(topo, box, &n_candidates, LWT_COL_EDGE_ALL, 0);
		if (n_candidates == UINT64_MAX)
		{
			if (error_out)
				*error_out = true;
			PGTOPO_BE_ERROR();
			return false;
		}
		LWT_ELEMID crossing;
		char locinfo[2 * (OUT_DOUBLE_BUFFER_SIZE) + 128] = "";
		int status = 0;
		for (uint32_t part = 0; part < 2 && !status; ++part)
		{
			const LWLINE *line = lwgeom_as_lwline(plan[i].split->geoms[part]);
			status = _lwt_FindCrossingEdgeInCandidates(line,
								   edge->edge_id,
								   &crossing,
								   locinfo,
								   sizeof(locinfo),
								   ids,
								   n_ids,
								   candidates,
								   n_candidates);
		}
		if (candidates)
			_lwt_release_edges(candidates, n_candidates);
		if (status < 0)
		{
			if (error_out)
				*error_out = true;
			return false;
		}
		/* Preserve the first diagnostic of ChangeEdgeGeom for a
		 * single edge, and of the motion sweep for a co-snap. */
		if ((!status || ctx->num > 1) &&
		    _lwt_ComputeChangedEdgeBoxes(edge->geom->points, plan[i].line->points, NULL, NULL) &&
		    _lwt_SnapEdgeMotionIsInvalid(
			topo, plan[i].line, edge, NULL, 0, 0, target, ids, n_ids, report_errors, error_out))
			return false;
		if (status)
		{
			if (report_errors)
				_lwt_ReportEdgeCrossing(crossing, locinfo);
			return false;
		}
		if (ctx->num > 1)
		{
			LWT_ELEMID past_id = 0;
			int hit = _lwt_CosnapEdgeLeapfrogsPeer(topo->srid, edges, plan, ctx->num, i, &past_id);
			if (hit < 0)
			{
				if (error_out)
					*error_out = true;
				return false;
			}
			if (hit > 0)
			{
				if (report_errors)
					lwerror("snapping edge %" LWTFMT_ELEMID
						" to new node moves it past edge %" LWTFMT_ELEMID,
						edge->edge_id,
						past_id);
				return false;
			}
		}
	}
	/* Leave the primary edge's skip lists in the plan for application. */
	for (uint64_t i = ctx->num; i-- > 0;)
	{
		if (!plan[i].split)
			continue;
		const LWT_ISO_EDGE *edge = &edges[i];
		_lwt_CosnapSkips(ctx, edges, i);
		if (!_lwt_ComputeChangedEdgeBoxes(edge->geom->points, plan[i].line->points, NULL, NULL))
			continue;
		int adj = _lwt_EdgeMoveWillChangeAdjacentEdges(topo, edge, edge->geom, plan[i].line, &ctx->skip);
		if (adj < 0)
		{
			if (error_out)
				*error_out = true;
			return false;
		}
		if (adj > 0)
		{
			if (report_errors)
				lwerror("Snapping edge %" LWTFMT_ELEMID " would change edge order or ring winding",
					edge->edge_id);
			return false;
		}
		if (i == 0 && !existing_node)
			ctx->primary_adj_validated = true;
	}
	return true;
}

static void
_lwt_FreeCosnapPlan(LWT_COSNAP_PLAN *ctx)
{
	if (ctx->entries)
	{
		for (uint64_t i = 0; i < ctx->num; ++i)
		{
			if (ctx->entries[i].split)
				lwcollection_free(ctx->entries[i].split);
			if (ctx->entries[i].line)
				lwline_free(ctx->entries[i].line);
		}
		lwfree(ctx->entries);
	}
	lwfree(ctx->ids);
	lwfree(ctx->skip.ids[0]);
	lwfree(ctx->skip.ids[1]);
	lwfree(ctx->order);
}

static bool
_lwt_BuildAndCheckCosnapPlan(LWT_TOPOLOGY *topo,
			     const LWT_ISO_EDGE *edges,
			     uint64_t num,
			     LWPOINT *target,
			     double tol,
			     LWT_ELEMID existing_node_id,
			     bool insertExactTarget,
			     bool use_point_z,
			     bool *preOverlayCrossing,
			     bool *splitMiss,
			     bool silent_fallback,
			     bool *defer_out,
			     bool *abort_out,
			     LWT_COSNAP_PLAN *ctx)
{
	bool existing_node = (existing_node_id > 0);
	if (abort_out)
		*abort_out = false;
	ctx->entries = lwalloc0(num * sizeof(*ctx->entries));
	ctx->num = num;
	ctx->ids = lwalloc(num * sizeof(*ctx->ids));
	ctx->skip.ids[0] = lwalloc(num * sizeof(*ctx->ids));
	ctx->skip.ids[1] = lwalloc(num * sizeof(*ctx->ids));
	ctx->order = lwalloc(num * sizeof(*ctx->order));
	for (uint64_t i = 0; i < num; ++i)
		ctx->order[i] = i;
	ctx->skip.count[0] = 0;
	ctx->skip.count[1] = 0;
	ctx->n_ids = 0;
	ctx->primary_adj_validated = false;
	if (defer_out)
		*defer_out = false;

	LWGEOM *point = lwpoint_as_lwgeom(target);
	for (uint64_t i = 0; i < num; ++i)
	{
		bool is_primary = !existing_node && (i == 0);
		bool local_miss = false;
		bool *miss_out = splitMiss ? splitMiss : (silent_fallback ? &local_miss : NULL);
		int status = _lwt_SnapAndSplitEdge(
		    edges[i].geom, point, tol, is_primary, insertExactTarget, true, &ctx->entries[i].split, miss_out);
		if (status < 0)
		{
			if (abort_out && (!miss_out || !*miss_out))
				*abort_out = true;
			return false;
		}
		if (status == 0)
			continue;
		if (FLAGS_GET_Z(target->flags) && FLAGS_GET_Z(ctx->entries[i].split->flags))
		{
			if (is_primary && !use_point_z)
			{
				const LWLINE *p0 = lwgeom_as_lwline(ctx->entries[0].split->geoms[0]);
				POINT4D split_pt, target_pt;
				getPoint4d_p(p0->points, p0->points->npoints - 1, &split_pt);
				getPoint4d_p(target->point, 0, &target_pt);
				target_pt.z = split_pt.z;
				ptarray_set_point4d(target->point, 0, &target_pt);
			}
			else
			{
				_lwt_SetSplitNode(ctx->entries[i].split, target);
			}
		}
		const LWLINE *first = lwgeom_as_lwline(ctx->entries[i].split->geoms[0]);
		const LWLINE *second = lwgeom_as_lwline(ctx->entries[i].split->geoms[1]);
		ctx->entries[i].line = _lwt_JoinSplitEdge(first, second, ctx->entries[i].split->srid);
		if (!ctx->entries[i].line)
		{
			if (abort_out)
				*abort_out = true;
			lwerror("Could not build snapped edge geometry");
			return false;
		}
		bool simple_ok = first && second && lwgeom_is_simple(lwline_as_lwgeom(first)) &&
				 lwgeom_is_simple(lwline_as_lwgeom(second)) &&
				 !lwt_LineHaveNonBoundary2DIntersection(first, second);
		if (preOverlayCrossing && (!simple_ok || (edges[i].start_node == edges[i].end_node &&
							      _lwt_TopoRingOrientation(edges[i].geom->points) !=
								  _lwt_TopoRingOrientation(ctx->entries[i].line->points))))
		{
			/* The speculative move can introduce a self-crossing or reverse
			 * a ring. Leave the unchanged edge for the line overlay. */
			if (defer_out)
				*defer_out = true;
			return false;
		}
		if (!simple_ok)
		{
			if (!silent_fallback)
				lwerror("SQL/MM Spatial exception - curve not simple");
			return false;
		}
		ctx->ids[ctx->n_ids++] = edges[i].edge_id;
	}

	if (num > 1 && !_lwt_CheckCosnapPairs(topo,
					      edges,
					      ctx->entries,
					      num,
					      getPoint2d_cp(target->point, 0),
					      ctx->order,
					      existing_node_id,
					      !silent_fallback,
					      abort_out))
		return false;

	/* A single snapped edge can move past a node or cross a
	 * stationary edge too. Defer speculative start repairs to overlay. */
	bool nb_error = false;
	if (!_lwt_CheckCosnapNeighbours(topo,
					edges,
					ctx,
					getPoint2d_cp(target->point, 0),
					existing_node,
					!silent_fallback && !preOverlayCrossing,
					&nb_error))
	{
		if (nb_error)
		{
			if (abort_out)
				*abort_out = true;
			return false;
		}
		if (preOverlayCrossing)
		{
			*preOverlayCrossing = true;
			if (defer_out)
				*defer_out = true;
		}
		return false;
	}

	/* Check the entire plan before applying writes. Legacy backends
	 * can refuse a later reuse and need not roll back earlier writes. */
	if (!topo->be_iface->updateTopoGeomEdgeReuse)
	{
		uint64_t start_idx = existing_node ? 0 : 1;
		for (uint64_t i = start_idx; i < num; ++i)
		{
			const LWT_COSNAP_PIECE *pieces = ctx->entries[i].pieces;
			if ((pieces[0].replacement || pieces[1].replacement) &&
			    !_lwt_CheckLegacyEdgeReuse(topo, &edges[i], pieces[0].replacement && pieces[1].replacement))
				return false;
		}
	}

	return true;
}

static int
_lwt_ApplyCosnapSnapEntries(LWT_TOPOLOGY *topo,
			    LWT_ISO_NODE *node,
			    LWT_ISO_EDGE *edges,
			    LWT_COSNAP_EDGE *entries,
			    const uint64_t *order,
			    uint64_t start_idx,
			    uint64_t num,
			    const LWT_SnapContext *snap,
			    bool *changed)
{
	int created = 0;
	bool any_changed = false;
	for (uint64_t pos = start_idx; pos < num; ++pos)
	{
		uint64_t i = order ? order[pos] : pos;
		LWT_COSNAP_EDGE *entry = &entries[i];
		if (!entry->split)
			continue;
		LWT_ELEMID reuse[2] = {0, 0};
		for (uint32_t part = 0; part < 2; ++part)
		{
			const LWT_COSNAP_PIECE *piece = &entry->pieces[part];
			if (piece->replacement)
				reuse[part] = piece->reverse ? -*piece->replacement : *piece->replacement;
		}
		bool piece_changed = false;
		int ret = _lwt_ApplySnapEdge(topo,
					     node,
					     &edges[i],
					     entry->split,
					     entry->line,
					     reuse,
					     entry->result,
					     snap,
					     false,
					     false,
					     &piece_changed);
		if (ret < 0)
			return -1;
		created += ret;
		any_changed |= piece_changed;
	}
	if (changed && any_changed)
		*changed = true;
	return created;
}

static int
_lwt_SnapMultiVisitEdgeToExistingNode(LWT_TOPOLOGY *topo,
				      LWT_ISO_NODE *node,
				      LWT_ISO_EDGE *edge,
				      double tol,
				      const LWT_SnapContext *snap,
				      bool *changed)
{
	const POINT2D *target = getPoint2d_cp(node->geom->point, 0);
	LWT_ISO_EDGE *expanded = NULL;
	uint64_t expanded_num = 0;
	LWT_ELEMID *temp_nodes = NULL;
	size_t n_temp_nodes = 0;
	if (!_lwt_ExpandMultiVisitEdges(
		topo, edge, 1, target, tol, snap->history, &expanded, &expanded_num, &temp_nodes, &n_temp_nodes))
		return -1;

	LWT_COSNAP_PLAN plan = {0};
	int created = -1;
	bool any_changed = false;
	if (_lwt_BuildAndCheckCosnapPlan(topo,
					 expanded,
					 expanded_num,
					 node->geom,
					 tol,
					 node->node_id,
					 false,
					 true,
					 NULL,
					 NULL,
					 false,
					 NULL,
					 NULL,
					 &plan))
	{
		created = _lwt_ApplyCosnapSnapEntries(
		    topo, node, expanded, plan.entries, plan.order, 0, expanded_num, snap, &any_changed);
	}

	size_t healed = 0;
	if (!_lwt_HealTempSplitNodes(topo, temp_nodes, n_temp_nodes, snap->history, &healed))
		created = -1;
	else if (created >= 0)
		created += (int)n_temp_nodes - (int)healed;
	if (changed && any_changed && created >= 0)
		*changed = true;

	_lwt_FreeCosnapPlan(&plan);
	_lwt_release_edges(expanded, expanded_num);
	lwfree(temp_nodes);
	return created;
}

static LWT_ELEMID
_lwt_ApplyCosnapPlan(LWT_TOPOLOGY *topo,
		     LWT_ISO_EDGE *edges,
		     LWT_COSNAP_PLAN *ctx,
		     LWT_ISO_NODE *node,
		     const LWT_SnapContext *snap,
		     bool use_point_z,
		     bool *preOverlayCrossing,
		     int *numSplitEdges)
{
	if (ptarray_contains_point_partial(edges[0].geom->points, getPoint2d_cp(node->geom->point, 0), 0, NULL) !=
	    LW_BOUNDARY)
	{
		/* Snapping to the projection can replace a bend even when the
		 * projected point is on the edge within rounding precision.
		 * Leave the original edge for overlay if the move would cross
		 * another edge. Re-noding the input cannot repair that crossing. */
		if (preOverlayCrossing)
		{
			int crossing =
			    _lwt_FindCrossingEdge(topo, ctx->entries[0].line, edges[0].edge_id, NULL, NULL, 0);
			if (crossing < 0)
				return -1;
			if (crossing > 0)
			{
				*preOverlayCrossing = true;
				return 0;
			}
		}
		if (_lwt_ChangeEdgeGeom_internal(topo,
						 edges[0].edge_id,
						 ctx->entries[0].line,
						 ctx->ids,
						 ctx->n_ids,
						 ctx->skip.ids[0],
						 ctx->skip.count[0],
						 ctx->skip.ids[1],
						 ctx->skip.count[1],
						 ctx->primary_adj_validated) < 0)
			return -1;
	}

	ctx->entries[0].result[0] = edges[0].edge_id;
	node->node_id = _lwt_ModEdgeSplitApply(topo,
					       edges,
					       node->geom,
					       NULL,
					       ctx->entries[0].split,
					       use_point_z,
					       snap->history,
					       &ctx->entries[0].result[1],
					       0);
	if (node->node_id < 0)
	{
		/* Keep the operation context for backends whose error handler returns. */
		lwerror("lwt_ModEdgeSplit failed");
		return -1;
	}

	int extra = _lwt_ApplyCosnapSnapEntries(topo, node, edges, ctx->entries, ctx->order, 1, ctx->num, snap, NULL);
	if (extra < 0)
		return -1;

	if (numSplitEdges)
		*numSplitEdges = 1 + extra;
	return node->node_id;
}

static bool _lwt_ClosestSegmentWithinToleranceExact(const POINTARRAY *points,
						    const POINT2D *point,
						    double tolerance,
						    uint32_t *segment);

static bool _lwt_TryCrossingTargets(LWT_TOPOLOGY *topo,
				    LWT_ISO_EDGE *edges,
				    uint64_t num,
				    LWPOINT *target,
				    double tol,
				    const LWT_SnapContext *snap,
				    LWT_COSNAP_PLAN *plan,
				    bool *abort_out);

static bool _lwt_TryEndpointTargets(LWT_TOPOLOGY *topo,
				    LWT_ISO_EDGE *edges,
				    uint64_t num_edges,
				    const POINT2D *source,
				    LWPOINT *target,
				    double tol,
				    bool use_point_z,
				    bool point_has_z,
				    const LWT_SnapContext *snap,
				    LWT_COSNAP_PLAN *plan,
				    bool *abort_out,
				    uint64_t *chosen_idx_out);

static LWT_ELEMID
_lwt_CosnapEdgesCore(LWT_TOPOLOGY *topo,
		     LWT_ISO_EDGE *edges,
		     uint64_t num,
		     LWPOINT *target,
		     double tol,
		     bool insertExactTarget,
		     bool use_point_z,
		     bool *preOverlayCrossing,
		     const LWT_SnapContext *snap,
		     int *numSplitEdges,
		     bool *splitMiss,
		     bool silent_fallback,
		     bool *abort_out)
{
	if (abort_out)
		*abort_out = false;
	const POINTARRAY *primary = edges[0].geom->points;
	if (num == 1 && primary->npoints == 2 &&
	    lwt_pt_on_segment_exact(
		getPoint2d_cp(primary, 0), getPoint2d_cp(primary, 1), getPoint2d_cp(target->point, 0)))
	{
		/* Splitting the existing segment cannot introduce a self-intersection. */
		LWCOLLECTION *split;
		bool local_miss = false;
		bool *miss_out = splitMiss ? splitMiss : (silent_fallback ? &local_miss : NULL);
		if (_lwt_SnapAndSplitEdge(edges[0].geom,
					  lwpoint_as_lwgeom(target),
					  tol,
					  true,
					  insertExactTarget,
					  true,
					  &split,
					  miss_out) < 0)
		{
			if (abort_out && (!miss_out || !*miss_out))
				*abort_out = true;
			return -1;
		}
		if (FLAGS_GET_Z(target->flags) && FLAGS_GET_Z(split->flags))
		{
			if (use_point_z)
				_lwt_SetSplitNode(split, target);
			else
			{
				const LWLINE *first = lwgeom_as_lwline(split->geoms[0]);
				POINT4D split_pt, target_pt;
				getPoint4d_p(first->points, first->points->npoints - 1, &split_pt);
				getPoint4d_p(target->point, 0, &target_pt);
				target_pt.z = split_pt.z;
				ptarray_set_point4d(target->point, 0, &target_pt);
			}
		}
		LWT_ELEMID id =
		    _lwt_ModEdgeSplitApply(topo, edges, target, NULL, split, use_point_z, snap->history, NULL, 0);
		lwcollection_free(split);
		if (id < 0 && abort_out)
			*abort_out = true;
		if (id >= 0 && numSplitEdges)
			*numSplitEdges = 1;
		return id;
	}

	LWT_COSNAP_PLAN plan = {0};
	bool trial = snap->crossing && !preOverlayCrossing;
	bool defer = false;
	bool abort = false;
	while (!_lwt_BuildAndCheckCosnapPlan(topo,
					     edges,
					     num,
					     target,
					     tol,
					     0,
					     insertExactTarget,
					     use_point_z,
					     preOverlayCrossing,
					     splitMiss,
					     silent_fallback || trial,
					     &defer,
					     &abort,
					     &plan))
	{
		_lwt_FreeCosnapPlan(&plan);
		if (abort)
		{
			if (abort_out)
				*abort_out = true;
			return -1;
		}
		if (!trial || (splitMiss && *splitMiss))
			return defer ? 0 : -1;

		/* The trial has made no writes. If no alternative is safe,
		 * return silently when the caller has a fallback, or validate
		 * the original plan again to report its failure. */
		if (_lwt_TryCrossingTargets(topo, edges, num, target, tol, snap, &plan, &abort))
			break;
		if (abort)
		{
			if (abort_out)
				*abort_out = true;
			return -1;
		}
		if (silent_fallback)
			return -1;
		trial = false;
	}
	LWT_ISO_NODE node = {.geom = target, .containing_face = -1};
	LWT_ELEMID id =
	    _lwt_ApplyCosnapPlan(topo, edges, &plan, &node, snap, use_point_z, preOverlayCrossing, numSplitEdges);
	_lwt_FreeCosnapPlan(&plan);
	if (id < 0 && abort_out)
		*abort_out = true;
	return id;
}

static LWT_ELEMID
_lwt_CosnapEdgesEx(LWT_TOPOLOGY *topo,
		   LWT_ISO_EDGE *edges,
		   uint64_t num,
		   LWPOINT *target,
		   double tol,
		   bool insertExactTarget,
		   bool use_point_z,
		   bool *preOverlayCrossing,
		   const LWT_SnapContext *snap,
		   int *numSplitEdges,
		   bool *splitMiss,
		   bool silent_fallback,
		   bool *abort_out)
{
	if (abort_out)
		*abort_out = false;
	bool coinc_err = false;
	if (_lwt_ExistsCoincidentNodeChecked(topo, target, &coinc_err))
	{
		if (preOverlayCrossing)
			return 0;
		if (snap->crossing && !p2d_same(&snap->crossing->coord, getPoint2d_cp(target->point, 0)))
		{
			LWT_COSNAP_PLAN plan = {0};
			bool interrupted = false;
			if (_lwt_TryCrossingTargets(topo, edges, num, target, tol, snap, &plan, &interrupted))
			{
				LWT_ISO_NODE node = {.geom = target, .containing_face = -1};
				LWT_ELEMID id = _lwt_ApplyCosnapPlan(
				    topo, edges, &plan, &node, snap, use_point_z, NULL, numSplitEdges);
				_lwt_FreeCosnapPlan(&plan);
				if (id < 0 && abort_out)
					*abort_out = true;
				return id;
			}
			if (interrupted)
			{
				if (abort_out)
					*abort_out = true;
				return -1;
			}
		}
		if (silent_fallback)
			return -1;
		lwerror("SQL/MM Spatial exception - coincident node");
		return -1;
	}
	if (coinc_err)
	{
		if (abort_out)
			*abort_out = true;
		return -1;
	}

	const POINT2D *pt = getPoint2d_cp(target->point, 0);
	if (preOverlayCrossing || !_lwt_AnyMultiVisitEdges(edges, num, pt, tol))
		return _lwt_CosnapEdgesCore(topo,
					    edges,
					    num,
					    target,
					    tol,
					    insertExactTarget,
					    use_point_z,
					    preOverlayCrossing,
					    snap,
					    numSplitEdges,
					    splitMiss,
					    silent_fallback,
					    abort_out);

	LWT_ISO_EDGE *expanded = NULL;
	uint64_t expanded_num = 0;
	LWT_ELEMID *temp_nodes = NULL;
	size_t n_temp_nodes = 0;
	if (!_lwt_ExpandMultiVisitEdges(
		topo, edges, num, pt, tol, snap->history, &expanded, &expanded_num, &temp_nodes, &n_temp_nodes))
	{
		if (abort_out)
			*abort_out = true;
		return -1;
	}

	bool allow_fallback = (tol <= FP_TOLERANCE);
	bool abort = false;
	LWT_ELEMID id = _lwt_CosnapEdgesCore(topo,
					     expanded,
					     expanded_num,
					     target,
					     tol,
					     insertExactTarget,
					     use_point_z,
					     NULL,
					     snap,
					     numSplitEdges,
					     splitMiss,
					     allow_fallback || silent_fallback,
					     &abort);
	size_t healed = 0;
	bool heal_ok = _lwt_HealTempSplitNodes(topo, temp_nodes, n_temp_nodes, snap->history, &healed);
	_lwt_release_edges(expanded, expanded_num);
	lwfree(temp_nodes);

	if (id < 0 && !abort && allow_fallback && heal_ok && (!splitMiss || !*splitMiss))
		return _lwt_CosnapEdgesCore(topo,
					    edges,
					    num,
					    target,
					    tol,
					    insertExactTarget,
					    use_point_z,
					    preOverlayCrossing,
					    snap,
					    numSplitEdges,
					    splitMiss,
					    silent_fallback,
					    abort_out);

	if (abort || !heal_ok)
	{
		if (splitMiss)
			*splitMiss = false;
		if (abort_out)
			*abort_out = true;
		if (id > 0)
			id = -1;
	}
	else if (id > 0 && numSplitEdges)
	{
		*numSplitEdges += (int)n_temp_nodes - (int)healed;
	}
	return id;
}

static LWT_ELEMID
_lwt_CosnapEdges(LWT_TOPOLOGY *topo,
		 LWT_ISO_EDGE *edges,
		 uint64_t num,
		 LWPOINT *target,
		 double tol,
		 bool insertExactTarget,
		 bool use_point_z,
		 bool *preOverlayCrossing,
		 const LWT_SnapContext *snap,
		 int *numSplitEdges,
		 bool *splitMiss)
{
	return _lwt_CosnapEdgesEx(topo,
				  edges,
				  num,
				  target,
				  tol,
				  insertExactTarget,
				  use_point_z,
				  preOverlayCrossing,
				  snap,
				  numSplitEdges,
				  splitMiss,
				  false,
				  NULL);
}

static bool _lwt_RepairProjectedPoint(const LWLINE *line, const LWPOINT *source, double tolerance, LWPOINT *projected);
static bool
_lwt_PointWithinToleranceAllEdges(const LWT_ISO_EDGE *edges, uint64_t num, const POINT2D *point, double tolerance);

static double
_lwt_InterpolateLineZ(const LWLINE *line, const POINT2D *pt)
{
	const POINTARRAY *pa = line ? line->points : NULL;
	POINT4D p_in = {.x = pt->x, .y = pt->y, .z = 0.0, .m = 0.0};
	double best_d = 0.0;
	double best_z = 0.0;

	if (!pa || pa->npoints < 2)
		return 0.0;

	for (uint32_t i = 0; i < pa->npoints - 1; i++)
	{
		POINT4D a, b, proj;
		double d;
		getPoint4d_p(pa, i, &a);
		getPoint4d_p(pa, i + 1, &b);
		closest_point_on_segment(&p_in, &a, &b, &proj);
		d = distance2d_sqr_pt_pt(pt, (const POINT2D *)&proj);
		if (i == 0 || d < best_d)
		{
			best_d = d;
			best_z = proj.z;
		}
	}
	return best_z;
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
 * @param preOverlayCrossing restrict splitting to the interior of one off-point edge
 *              when given, and set it if a crossing defers the move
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
			    bool use_point_z,
			    bool *preOverlayCrossing,
			    const LWT_SnapContext *snap,
			    int *moved,
			    int *numSplitEdges)
{
	if (numSplitEdges)
		*numSplitEdges = 0;
	if (preOverlayCrossing && num != 1)
		return 0;

	uint64_t orig_num = num;
	scored_edge *sorted = snap->nearest_only ? NULL : lwalloc(sizeof(scored_edge) * num);
	scored_edge best_edge = {0};
	LWGEOM *lwpoint = lwpoint_as_lwgeom(point);
	uint64_t j = 0;

	for (uint64_t i = 0; i < num; ++i)
	{
		double dist;
		LWT_ISO_EDGE *e = edges + i;
		/* Rank the split candidates using the splitter's segment projection.
		 * At a rounded endpoint the distance metric can rank an edge that
		 * cannot be split ahead of the edge that supplied the crossing. */
		ptarray_closest_segment_2d(e->geom->points, getPoint2d_cp(point->point, 0), &dist);
		LWDEBUGF(1, "Edge %" LWTFMT_ELEMID " distance: %.15g", e->edge_id, dist);
		/* must be closer than tolerated, unless distance is zero */
		if (dist && dist >= tol)
			continue;
		if (!tol && (snap->nearest_only || preOverlayCrossing) &&
		    _lwt_ptarray_contains_point_robust(e->geom->points, getPoint2d_cp(point->point, 0), false) !=
			LW_BOUNDARY)
			continue;
		/* before overlay, an edge the point lies on needs no repair */
		if (!dist && preOverlayCrossing)
			continue;
		scored_edge cand = {.edge = e, .score = dist};
		if (snap->nearest_only)
		{
			if (!j || compare_scored_edge(&cand, &best_edge) < 0)
				best_edge = cand;
			j++;
		}
		else
		{
			sorted[j++] = cand;
		}
	}
	if (!j)
	{
		if (sorted)
			lwfree(sorted);
		return 0;
	}

	LWT_ISO_EDGE *participants;
	if (snap->nearest_only)
	{
		num = 1;
		participants = lwalloc(sizeof(*participants));
		participants[0] = *best_edge.edge;
	}
	else
	{
		num = j;
		qsort(sorted, num, sizeof(scored_edge), compare_scored_edge);
		participants = lwalloc(sizeof(*participants) * num);
		for (uint64_t i = 0; i < num; ++i)
			participants[i] = *sorted[i].edge;
		lwfree(sorted);
	}

	LWGEOM *prj = lwgeom_closest_point(lwline_as_lwgeom(participants[0].geom), lwpoint);
	if (preOverlayCrossing)
	{
		const POINTARRAY *pa = participants[0].geom->points;
		const POINT2D *projected = getPoint2d_cp(lwgeom_as_lwpoint(prj)->point, 0);
		if (p2d_same(projected, getPoint2d_cp(pa, 0)) ||
		    p2d_same(projected, getPoint2d_cp(pa, pa->npoints - 1)))
		{
			lwgeom_free(prj);
			lwfree(participants);
			return 0;
		}
	}
	bool snapped = !lwgeom_same(prj, lwpoint);
	bool point_has_z = lwgeom_has_z(lwpoint);
	bool edge_has_z = FLAGS_GET_Z(participants[0].geom->flags);
	if (edge_has_z || point_has_z)
	{
		/*
		 * ClosestPoint drops Z (#2033). When !use_point_z (edge geometry
		 * supplies the split Z) or when the incoming point lacks Z,
		 * interpolate Z along the primary edge so snapping cannot overwrite
		 * an existing vertex Z with point->z or NaN.
		 */
		LWGEOM *tmp;
		double z;
		POINT4D p4d;
		LWPOINT *prjpt;

		if (edge_has_z && (!use_point_z || !point_has_z))
		{
			const POINT2D *projected = getPoint2d_cp(lwgeom_as_lwpoint(prj)->point, 0);
			z = _lwt_InterpolateLineZ(participants[0].geom, projected);
		}
		else
		{
			getPoint4d_p(point->point, 0, &p4d);
			z = p4d.z;
		}

		tmp = lwgeom_force_3dz(prj, 0);
		prjpt = lwgeom_as_lwpoint(tmp);
		getPoint4d_p(prjpt->point, 0, &p4d);
		p4d.z = z;
		ptarray_set_point4d(prjpt->point, 0, &p4d);
		lwgeom_free(prj);
		prj = tmp;
	}

	LWPOINT *target = lwgeom_as_lwpoint(prj);
	bool endpoint_trial = (snap->allow_endpoint_targets && tol > 0.0 && !preOverlayCrossing);
	bool spec_zero = (snap->speculative_zero_snap && tol > 0.0 && !preOverlayCrossing && num == 1);
	bool forced_moved = false;
	bool split_miss = false;
	bool abort = false;
	LWT_ELEMID id = _lwt_CosnapEdgesEx(topo,
					   participants,
					   num,
					   target,
					   tol,
					   false,
					   use_point_z,
					   preOverlayCrossing,
					   snap,
					   numSplitEdges,
					   &split_miss,
					   endpoint_trial || spec_zero,
					   &abort);
	/* A one-part split stops the plan before any topology write.
	 * Keep successful plans and their node coordinates unchanged. */
	if (split_miss && !abort)
	{
		const POINT2D *projected = getPoint2d_cp(target->point, 0);
		const POINT2D *source = getPoint2d_cp(point->point, 0);
		if (!_lwt_PointWithinToleranceAllEdges(participants, num, projected, tol))
		{
			_lwt_RepairProjectedPoint(participants[0].geom, point, tol, target);
			if (!_lwt_PointWithinToleranceAllEdges(participants, num, projected, tol) &&
			    _lwt_PointWithinToleranceAllEdges(participants, num, source, tol))
			{
				POINT4D candidate;
				getPoint4d_p(target->point, 0, &candidate);
				candidate.x = source->x;
				candidate.y = source->y;
				ptarray_set_point4d(target->point, 0, &candidate);
				lwgeom_drop_bbox(prj);
			}
			if (!use_point_z && edge_has_z && FLAGS_GET_Z(target->flags))
			{
				POINT4D repaired;
				getPoint4d_p(target->point, 0, &repaired);
				repaired.z = _lwt_InterpolateLineZ(participants[0].geom, (const POINT2D *)&repaired);
				ptarray_set_point4d(target->point, 0, &repaired);
			}
		}
		snapped = !p2d_same(projected, source);
		abort = false;
		id = _lwt_CosnapEdgesEx(topo,
					participants,
					num,
					target,
					tol,
					true,
					use_point_z,
					preOverlayCrossing,
					snap,
					numSplitEdges,
					NULL,
					endpoint_trial || spec_zero,
					&abort);
	}
	if (endpoint_trial && id < 0 && !abort)
	{
		const POINT2D *source = getPoint2d_cp(point->point, 0);
		LWT_ISO_EDGE *all_cands = NULL;
		LWT_ISO_EDGE *cands = participants;
		uint64_t cand_count = num;
		if (snap->nearest_only)
		{
			scored_edge *ranked = lwalloc(sizeof(*ranked) * orig_num);
			uint64_t k = 0;
			for (uint64_t i = 0; i < orig_num; ++i)
			{
				double dist;
				LWT_ISO_EDGE *e = edges + i;
				ptarray_closest_segment_2d(e->geom->points, source, &dist);
				if (dist && dist >= tol)
					continue;
				ranked[k++] = (scored_edge){.edge = e, .score = dist};
			}
			qsort(ranked, k, sizeof(*ranked), compare_scored_edge);
			if (k > 0)
			{
				all_cands = lwalloc(sizeof(*all_cands) * k);
				for (uint64_t i = 0; i < k; ++i)
					all_cands[i] = *ranked[i].edge;
			}
			lwfree(ranked);
			cands = all_cands;
			cand_count = k;
		}
		LWT_COSNAP_PLAN plan = {0};
		uint64_t chosen_idx = 0;
		bool found = cand_count > 0 && _lwt_TryEndpointTargets(topo,
								       cands,
								       cand_count,
								       source,
								       target,
								       tol,
								       use_point_z,
								       point_has_z,
								       snap,
								       &plan,
								       &abort,
								       &chosen_idx);
		if (found)
		{
			LWT_ISO_NODE node = {.geom = target, .containing_face = -1};
			id = _lwt_ApplyCosnapPlan(
			    topo, &cands[chosen_idx], &plan, &node, snap, use_point_z, NULL, numSplitEdges);
			_lwt_FreeCosnapPlan(&plan);
			/* An alternate plan can bend a stored edge onto the unchanged source
			 * coordinate; always re-node the current component in that case. */
			snapped = true;
			forced_moved = true;
		}
		else if (!abort)
		{
			LWT_SnapContext err_snap = *snap;
			err_snap.crossing = NULL;
			err_snap.crossing_adj = NULL;
			id = _lwt_CosnapEdges(topo,
					      participants,
					      num,
					      target,
					      tol,
					      split_miss,
					      use_point_z,
					      NULL,
					      &err_snap,
					      numSplitEdges,
					      NULL);
		}
		if (all_cands)
			lwfree(all_cands);
	}
	else if (spec_zero && id < 0 && !abort)
	{
		const POINT2D *source = getPoint2d_cp(point->point, 0);
		LWT_SnapContext bracket_snap = *snap;
		bracket_snap.allow_endpoint_targets = true;
		LWT_COSNAP_PLAN plan = {0};
		uint64_t chosen_idx = 0;
		bool found = _lwt_TryEndpointTargets(topo,
						     participants,
						     1,
						     source,
						     target,
						     tol,
						     use_point_z,
						     point_has_z,
						     &bracket_snap,
						     &plan,
						     &abort,
						     &chosen_idx);
		if (found)
		{
			LWT_ISO_NODE node = {.geom = target, .containing_face = -1};
			id = _lwt_ApplyCosnapPlan(
			    topo, participants, &plan, &node, snap, use_point_z, NULL, numSplitEdges);
			_lwt_FreeCosnapPlan(&plan);
			snapped = true;
			forced_moved = true;
		}
		else if (!abort)
		{
			bool exact_on_edge = (_lwt_ptarray_contains_point_robust(
						  participants[0].geom->points, source, false) == LW_BOUNDARY);
			if (!exact_on_edge)
			{
				id = 0;
				snapped = false;
			}
			else
			{
				LWT_SnapContext err_snap = *snap;
				err_snap.crossing = NULL;
				err_snap.crossing_adj = NULL;
				id = _lwt_CosnapEdges(topo,
						      participants,
						      num,
						      target,
						      tol,
						      split_miss,
						      use_point_z,
						      NULL,
						      &err_snap,
						      numSplitEdges,
						      NULL);
			}
		}
	}
	if (moved)
		*moved = forced_moved || (snap->crossing
					      ? !p2d_same(getPoint2d_cp(target->point, 0), getPoint2d_cp(point->point, 0))
					      : snapped);

	lwgeom_free(prj);
	lwfree(participants);
	return id;
}

/*
 * @param nodeTol node snapping tolerance, or -1 for automatic computation
 * @param edgeTol edge splitting tolerance, or -1 for automatic computation
 * With snap->split_faces set, the code will determine which face
 *        contains the given point (unless it is known to be NOT
 *        isolated)
 * @param use_point_z preserve explicit TopoGeo_AddPoint elevations on split edges
 * @param preOverlayCrossing only repair an off-edge point before the line overlay
 *              when given, and set it if a crossing defers the move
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
	      const LWT_SnapContext *snap,
	      bool use_point_z,
	      bool *preOverlayCrossing,
	      int *moved,
	      int *numSplitEdges)
{
	uint64_t num, i;
	double mindist = FLT_MAX;
	LWT_ISO_NODE *nodes;
	LWT_ISO_EDGE *edges;
	LWGEOM *pt = lwpoint_as_lwgeom(point);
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
		if (nodes)
			_lwt_release_nodes(nodes, 0);
		PGTOPO_BE_ERROR();
		return -1;
	}

	if (numSplitEdges)
		*numSplitEdges = 0;

	if (num && nodes)
	{
		LWDEBUGF(1, "New point is within %.15g units of %" PRIu64 " nodes", nodeTol, num);
		for (i = 0; i < num; ++i)
		{
			LWT_ISO_NODE *n = &(nodes[i]);
			LWGEOM *g = lwpoint_as_lwgeom(n->geom);
			double dist = lwgeom_mindistance2d(g, pt);
			LWDEBUGF(1, "Node %" LWTFMT_ELEMID " distance: %.15g", n->node_id, dist);
			/* Must be closer than tolerated (unless zero) and not NaN. */
			if (!(dist == 0.0 || dist < nodeTol))
				continue;
			if (!id || dist < mindist || (dist == mindist && n->node_id < id))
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
	else if (nodes)
	{
		_lwt_release_nodes(nodes, 0);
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
		if (edges)
			_lwt_release_edges(edges, 0);
		PGTOPO_BE_ERROR();
		return -1;
	}
	LWDEBUGF(1, "New point is within %.15g units of %" PRIu64 " edges", edgeTol, num);
	if (num && edges)
	{
		/* An explicit-zero line endpoint has already failed the exact node
		 * search. Only repair its projection to a single edge if the two
		 * repair disks (input and stored endpoint) are disjoint. Otherwise
		 * require actual contact, including before the line overlay. */
		LWT_SnapContext local_snap = *snap;
		if (nodeTol == 0.0 && edgeTol > 0.0 && (snap->nearest_only || preOverlayCrossing))
		{
			const POINTARRAY *pa = edges[0].geom->points;
			const POINT2D *p = getPoint2d_cp(point->point, 0);
			if (num > 1 || distance2d_pt_pt(p, getPoint2d_cp(pa, 0)) <= 2 * edgeTol ||
			    distance2d_pt_pt(p, getPoint2d_cp(pa, pa->npoints - 1)) <= 2 * edgeTol)
				edgeTol = 0.0;
			else if (!preOverlayCrossing)
				local_snap.speculative_zero_snap = true;
		}
		id = _lwt_SplitAllEdgesToNewNode(topo,
						 edges,
						 num,
						 point,
						 edgeTol,
						 use_point_z,
						 preOverlayCrossing,
						 &local_snap,
						 moved,
						 numSplitEdges);
		_lwt_release_edges(edges, num);
		edges = NULL;
	}
	else if (edges)
	{
		_lwt_release_edges(edges, 0);
		edges = NULL;
	}

	if (id == 0 && !preOverlayCrossing)
	{
		/* The point is isolated, add it as such */
		/* TODO: pass 1 as last argument (skipChecks) ? */
		id = _lwt_AddIsoNode(topo, -1, point, 0, snap->split_faces);
		if (moved)
			*moved = 0;
		if (-1 == id)
		{
			/* should have invoked lwerror already, leaking memory */
			lwerror("lwt_AddIsoNode failed");
			return -1;
		}
		if (id > 0 && snap->pending_nodes)
			_lwt_BatchNodeListPush(snap->pending_nodes, id);
	}

	return id;
}

LWT_ELEMID
lwt_AddPoint(LWT_TOPOLOGY *topo, LWPOINT *point, double tol)
{
	const LWT_SnapContext snap = {.split_faces = 1};
	return _lwt_AddPoint(topo, point, tol, tol, &snap, true, NULL, NULL, NULL);
}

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

/* The rounded crossing can put one of the two input pieces across
 * a neighbour missed by the original segment (#5930). */
static bool
_lwt_RoundedSplitHitsEdge(const POINT2D *a, const POINT2D *pt, const POINT2D *b, const POINTARRAY *edge)
{
	for (uint32_t i = 1; i < edge->npoints; ++i)
	{
		const POINT2D *p = getPoint2d_cp(edge, i - 1);
		const POINT2D *q = getPoint2d_cp(edge, i);
		POINT2D tmp;
		if (lwt_segment_intersection_exact(a, pt, p, q, &tmp) != LWSEG_INTERSECT_NONE ||
		    lwt_segment_intersection_exact(pt, b, p, q, &tmp) != LWSEG_INTERSECT_NONE)
			return true;
	}
	return false;
}

/*
 * Add a noded endpoint that GEOS may have computed with drift relative to
 * the input segment it lies on, by splitting crossing edges within maxTol
 * of the endpoint. Include neighbours hit by a rounded half of that
 * segment, but only a source crossing can establish a repair radius. Returns
 * the node id, -1 on error, or 0 when this repair does not apply (the
 * caller then adds the point with its local tolerance).
 *
 * The widened radius only exists to put a drifted crossing back onto the
 * edge that produced it, so it is handed to those edges here. This does not
 * exclude nearby edges from the separate rounded-corner noding check.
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
static int _lwt_FetchContactEdge(LWT_TOPOLOGY *topo,
				 const LWT_NodedContact *contact,
				 const LWT_EdgeHistory *history,
				 bool require_unique,
				 LWT_ISO_EDGE **out_edge,
				 uint32_t *out_seg);

static LWT_ELEMID
_lwt_AddCrossingPoint(LWT_TOPOLOGY *topo,
		      const POINTARRAY *inputPoints,
		      const _lwt_NodedEndpoints *seen,
		      uint32_t segment,
		      LWPOINT *point,
		      double localTol,
		      double maxTol,
		      const LWT_SnapContext *snap,
		      int *moved,
		      int *numSplitEdges,
		      bool *topologyChanged)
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
	if (topologyChanged)
		*topologyChanged = false;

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
		if (edges)
			_lwt_release_edges(edges, 0);
		PGTOPO_BE_ERROR();
		return -1;
	}
	if (!num || !edges)
	{
		if (edges)
			_lwt_release_edges(edges, 0);
		return 0;
	}

	segpa = ptarray_construct_empty(0, 0, 2);
	ptarray_append_point(segpa, getPoint4d_cp(inputPoints, segment - 1), LW_TRUE);
	ptarray_append_point(segpa, getPoint4d_cp(inputPoints, segment), LW_TRUE);
	segline = lwline_construct(0, NULL, segpa);

	/*
	 * Use the closest source crossing to bound the repair radius. A
	 * farther crossing edge belongs to another crossing. Defer the exact
	 * rounded-half check until genuine source hits establish best.
	 */
	const POINT2D *seg_a = getPoint2d_cp(inputPoints, segment - 1);
	const POINT2D *seg_b = getPoint2d_cp(inputPoints, segment);
	dist = lwalloc(sizeof(double) * num);
	uint8_t *needs_hit_check = lwalloc0(num);
	for (uint64_t i = 0; i < num; ++i)
	{
		/* Use the same projection distance for membership and split order. */
		ptarray_closest_segment_2d(edges[i].geom->points, pt, &dist[i]);
		if (lwgeom_mindistance2d(lwline_as_lwgeom(edges[i].geom), lwline_as_lwgeom(segline)) > 0)
		{
			/* Distance alone does not make this edge a participant. */
			needs_hit_check[i] = 1;
			continue;
		}
		if (best < 0 || dist[i] < best)
			best = dist[i];
	}
	lwline_free(segline);
	uint64_t best_hit_pos = UINT64_MAX;
	double best_hit_dist = -1.0;
	for (uint64_t i = 0; best >= 0 && i < num; ++i)
	{
		if (dist[i] > best + localTol)
			continue;
		if (needs_hit_check[i] && !_lwt_RoundedSplitHitsEdge(seg_a, pt, seg_b, edges[i].geom->points))
			continue;
		if (!needs_hit_check[i] && (best_hit_dist < 0.0 || dist[i] < best_hit_dist))
		{
			const POINTARRAY *epa = edges[i].geom->points;
			int cseg = ptarray_closest_segment_2d(epa, pt, NULL);
			POINT2D hit_pt;
			if (cseg >= 0 && (uint32_t)cseg + 1 < epa->npoints &&
			    lwt_segment_intersection_exact(
				seg_a, seg_b, getPoint2d_cp(epa, cseg), getPoint2d_cp(epa, cseg + 1), &hit_pt) ==
				LWSEG_INTERSECT_CROSS)
			{
				best_hit_dist = dist[i];
				best_hit_pos = found;
			}
		}
		if (found != i)
		{
			LWT_ISO_EDGE tmp = edges[found];
			edges[found] = edges[i];
			edges[i] = tmp;
		}
		found++;
	}
	lwfree(needs_hit_check);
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
		if (nn != 1 || !sharedNode)
		{
			if (sharedNode)
				_lwt_release_nodes(sharedNode, nn == UINT64_MAX ? 0 : nn);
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
		bool any_changed = false;
		for (uint64_t i = 0; i < njoin; ++i)
		{
			bool edge_changed = false;
			int ret = _lwt_SnapEdgeToExistingNode(
			    topo, sharedNode, join[i].edge, 2 * join[i].score + localTol, snap, false, &edge_changed);
			if (ret < 0)
			{
				lwfree(join);
				_lwt_release_nodes(sharedNode, 1);
				_lwt_release_edges(edges, num);
				return -1;
			}
			nsplit += ret;
			any_changed |= edge_changed;
		}
		lwfree(join);
		_lwt_release_nodes(sharedNode, 1);
		_lwt_release_edges(edges, num);
		*moved = 1;
		if (numSplitEdges)
			*numSplitEdges = nsplit;
		if (topologyChanged && any_changed)
			*topologyChanged = true;
		return shared;
	}

	if (found)
	{
		const LWT_SnapContext *use_snap = snap;
		LWT_SnapContext local_snap;
		LWT_NodedContact local_crossing;
		/* If the recorded crossing edge was excluded from found (e.g. a
		 * nearby segment hit a different edge while rounding left the
		 * recorded edge off the segment), aim _lwt_TryCrossingTargets at
		 * the closest genuine segment hit so it can still choose a safe
		 * target and participant subset instead of failing on no_primary. */
		if (found >= 1 && snap->crossing)
		{
			LWT_ISO_EDGE *crossed = NULL;
			uint32_t cseg = 0;
			int fcret = _lwt_FetchContactEdge(topo, snap->crossing, snap->history, true, &crossed, &cseg);
			if (fcret < 0)
			{
				_lwt_release_edges(edges, num);
				return -1;
			}
			bool found_primary = false;
			if (fcret > 0 && crossed)
			{
				for (uint64_t i = 0; i < found; ++i)
				{
					if (edges[i].edge_id == crossed->edge_id)
					{
						int pseg = ptarray_closest_segment_2d(
						    edges[i].geom->points, &snap->crossing->coord, NULL);
						if (pseg >= 0 && (uint32_t)pseg == cseg)
						{
							found_primary = true;
							break;
						}
					}
				}
			}
			if (crossed)
				_lwt_release_edges(crossed, 1);
			if (!found_primary)
			{
				bool retargeted = false;
				if (best_hit_pos < found)
				{
					const POINTARRAY *hpa = edges[best_hit_pos].geom->points;
					int hseg = ptarray_closest_segment_2d(hpa, &snap->crossing->coord, NULL);
					POINT2D hit_pt;
					const LWT_EdgeMapEntry *entry =
					    _lwt_EdgeHistoryFindEntry(snap->history, edges[best_hit_pos].edge_id);
					if (hseg >= 0 && (uint32_t)hseg + 1 < hpa->npoints &&
					    (!entry || !entry->deleted) &&
					    lwt_segment_intersection_exact(seg_a,
									   seg_b,
									   getPoint2d_cp(hpa, hseg),
									   getPoint2d_cp(hpa, hseg + 1),
									   &hit_pt) == LWSEG_INTERSECT_CROSS)
					{
						local_crossing = *snap->crossing;
						local_crossing.edge_id = edges[best_hit_pos].edge_id;
						local_crossing.edge_seg = (uint32_t)hseg;
						local_crossing.edge_node_idx = entry ? entry->current_idx : 0;
						local_snap = *snap;
						local_snap.crossing = &local_crossing;
						use_snap = &local_snap;
						retargeted = true;
					}
				}
				if (!retargeted)
				{
					local_snap = *snap;
					local_snap.crossing = NULL;
					local_snap.crossing_adj = NULL;
					use_snap = &local_snap;
				}
			}
		}
		id = _lwt_SplitAllEdgesToNewNode(
		    topo, edges, found, point, best + localTol, false, NULL, use_snap, moved, numSplitEdges);
		if (id > 0 && topologyChanged)
			*topologyChanged = true;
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

typedef struct {
	double local_tol;
	double edge_tol;
	double repair_tol;
	double segment_tol;
	uint32_t segment;
	bool exact_node_snap;
} LWT_EndpointRepairBudget;

/* The budget depends on geometric provenance, never on the node cache. */
static LWT_EndpointRepairBudget
_lwt_AddLineEndpointRepairBudget(const POINTARRAY *points,
				 uint32_t end,
				 const POINTARRAY *input_points,
				 double input_tol)
{
	uint32_t last = points->npoints - 1;
	const POINT2D *point = getPoint2d_cp(points, end ? last : 0);
	const POINT2D *adjacent = point;
	bool input_endpoint = p2d_same(point, getPoint2d_cp(input_points, 0)) ||
			      p2d_same(point, getPoint2d_cp(input_points, input_points->npoints - 1));
	LWT_EndpointRepairBudget budget = {.segment = 1, .exact_node_snap = input_tol == 0.0 && input_endpoint};

	budget.local_tol = _lwt_AddLineEndpointRepairTol(point, point, 0.0, budget.exact_node_snap);
	/*
	 * GEOS intersections can drift at the scale of the input segment
	 * they lie on, even when their coordinates and adjacent vertices
	 * are near zero. Original endpoints are not intersections.
	 * Reusing a cached node must not discard this original segment's
	 * repair scale: a re-queued child still has to attach every crossed
	 * edge to the node selected under that scale.
	 */
	if (!input_endpoint)
	{
		if (last)
			adjacent = getPoint2d_cp(points, end ? last - 1 : 1);
		budget.segment_tol =
		    _lwt_minToleranceDouble(_lwt_InputSegmentScale(input_points, point, &budget.segment));
	}
	budget.edge_tol = _lwt_AddLineEndpointRepairTol(point, adjacent, budget.segment_tol, budget.exact_node_snap);
	budget.repair_tol = FP_MAX(budget.local_tol, budget.edge_tol);
	return budget;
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
 * the edges hit by that segment or its rounded halves (_lwt_AddCrossingPoint),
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
 * - split_pieces: non-NULL when self-noding, #5310 A-B-A reduction, or late
 *   topology resplitting produced pieces for the work queue; caller owns the
 *   LWCOLLECTION of LINESTRING pieces and must process and free it.
 */
typedef struct {
	LWGEOM *geom;
	int32_t contact_idx[2];
} LWT_NodedPiece;

typedef struct {
	LWT_NodedPiece *pieces;
	uint32_t npieces;
	uint32_t pieces_cap;
	LWT_NodedContact *contacts;
	uint32_t ncontacts;
	uint32_t contacts_cap;
	bool preserve_crossings;
} LWT_NodedResult;

typedef struct {
	LWT_ELEMID edge_id;
	int forward;
	int num_new_edges;
	bool requeued;
} LWT_AddLineEdgeResult;

typedef struct {
	LWGEOM *geom;
	bool owned;
	bool decimation_done;
	uint64_t checked_topo_rev;
	LWT_ELEMID pinned_nid[2];
	int32_t contact_idx[2];
} LWT_AddLineWork;

typedef struct {
	LWT_EdgeHistoryRef edge;
	int32_t contact_idx;
} LWT_AddLineFaceCheck;

typedef struct {
	LWT_AddLineWork *work;
	uint64_t count;
	uint64_t cap;
	LWT_NodedContact *contacts;
	uint32_t ncontacts;
	uint32_t contacts_cap;
	LWT_AddLineFaceCheck *face_checks;
	uint32_t nface_checks;
	uint32_t face_checks_cap;
	/* Borrowed call input and completed-piece references. The references can
	 * be reallocated by the caller and are refreshed before processing work. */
	const LWLINE *input;
	const LWT_EdgeHistoryRef *input_refs;
	uint32_t ninput_refs;
} LWT_AddLineQueue;

static void
_lwt_NodedResultFree(LWT_NodedResult *res, bool free_geoms)
{
	if (!res)
		return;
	if (free_geoms && res->pieces)
	{
		for (uint32_t i = 0; i < res->npieces; i++)
		{
			if (res->pieces[i].geom)
				lwgeom_free(res->pieces[i].geom);
		}
	}
	if (res->pieces)
		lwfree(res->pieces);
	if (res->contacts)
		lwfree(res->contacts);
	res->pieces = NULL;
	res->npieces = 0;
	res->pieces_cap = 0;
	res->contacts = NULL;
	res->ncontacts = 0;
	res->contacts_cap = 0;
}

static int32_t
_lwt_NodedResultAddContact(LWT_NodedResult *res,
			   uint32_t input_seg,
			   const POINT2D *input_a,
			   const POINT2D *input_b,
			   LWT_ELEMID edge_id,
			   uint32_t edge_node_idx,
			   uint32_t edge_seg,
			   const POINT2D *coord,
			   bool is_proper_cross)
{
	LWT_NodedContact *c;

	if (!res)
		return -1;
	if (res->ncontacts == res->contacts_cap)
	{
		uint32_t new_cap = res->contacts_cap ? res->contacts_cap * 2 : 16;
		res->contacts = res->contacts ? lwrealloc(res->contacts, sizeof(LWT_NodedContact) * new_cap)
					      : lwalloc(sizeof(LWT_NodedContact) * new_cap);
		res->contacts_cap = new_cap;
	}
	c = &res->contacts[res->ncontacts];
	memset(c, 0, sizeof(*c));
	c->input_seg = input_seg;
	if (input_a && input_b)
	{
		c->input_a = *input_a;
		c->input_b = *input_b;
		c->has_input_seg = true;
	}
	c->edge_id = edge_id;
	c->edge_node_idx = edge_node_idx;
	c->edge_seg = edge_seg;
	c->coord = *coord;
	c->is_proper_cross = is_proper_cross;
	c->next_same_pt = -1;
	return (int32_t)(res->ncontacts++);
}

static void
_lwt_NodedResultAddPiece(LWT_NodedResult *res, LWGEOM *geom, int32_t c0, int32_t c1)
{
	if (!res)
	{
		if (geom)
			lwgeom_free(geom);
		return;
	}
	if (res->npieces == res->pieces_cap)
	{
		uint32_t new_cap = res->pieces_cap ? res->pieces_cap * 2 : 8;
		res->pieces = res->pieces ? lwrealloc(res->pieces, sizeof(LWT_NodedPiece) * new_cap)
					  : lwalloc(sizeof(LWT_NodedPiece) * new_cap);
		res->pieces_cap = new_cap;
	}
	res->pieces[res->npieces].geom = geom;
	res->pieces[res->npieces].contact_idx[0] = c0;
	res->pieces[res->npieces].contact_idx[1] = c1;
	res->npieces++;
}

static void
_lwt_AddLineQueuePush(LWT_AddLineQueue *queue,
		      LWGEOM *geom,
		      bool owned,
		      bool decimation_done,
		      uint64_t checked_topo_rev,
		      LWT_ELEMID nid0,
		      LWT_ELEMID nid1,
		      int32_t c0,
		      int32_t c1)
{
	if (queue->count == queue->cap)
	{
		queue->cap = queue->cap ? queue->cap * 2 : 1;
		queue->work = queue->work ? lwrealloc(queue->work, sizeof(LWT_AddLineWork) * queue->cap)
					  : lwalloc(sizeof(LWT_AddLineWork) * queue->cap);
	}
	queue->work[queue->count].geom = geom;
	queue->work[queue->count].owned = owned;
	queue->work[queue->count].decimation_done = decimation_done;
	queue->work[queue->count].checked_topo_rev = checked_topo_rev;
	queue->work[queue->count].pinned_nid[0] = nid0;
	queue->work[queue->count].pinned_nid[1] = nid1;
	queue->work[queue->count].contact_idx[0] = c0;
	queue->work[queue->count].contact_idx[1] = c1;
	queue->count++;
}

static void
_lwt_MergeEditedBox(GBOX *dst, bool *has_dst, const GBOX *add, double pad)
{
	GBOX box;
	if (!add || !dst || !has_dst)
		return;
	box = *add;
	if (pad > 0.0)
		gbox_expand(&box, pad);
	if (!*has_dst)
	{
		*dst = box;
		*has_dst = true;
	}
	else
		gbox_merge(&box, dst);
}

static int32_t
_lwt_AddLineQueueAppendContacts(LWT_AddLineQueue *queue, LWT_NodedResult *nr)
{
	int32_t base = (int32_t)queue->ncontacts;

	if (!nr || !nr->ncontacts)
		return base;
	if (queue->ncontacts + nr->ncontacts > queue->contacts_cap)
	{
		uint32_t new_cap = queue->contacts_cap ? queue->contacts_cap : 16;
		while (new_cap < queue->ncontacts + nr->ncontacts)
			new_cap *= 2;
		queue->contacts = queue->contacts ? lwrealloc(queue->contacts, sizeof(LWT_NodedContact) * new_cap)
						  : lwalloc(sizeof(LWT_NodedContact) * new_cap);
		queue->contacts_cap = new_cap;
	}
	for (uint32_t i = 0; i < nr->ncontacts; i++)
	{
		LWT_NodedContact c = nr->contacts[i];
		if (c.next_same_pt >= 0)
			c.next_same_pt += base;
		queue->contacts[queue->ncontacts + i] = c;
	}
	queue->ncontacts += nr->ncontacts;
	return base;
}

static void
_lwt_AddLineQueueFree(LWT_AddLineQueue *queue)
{
	for (uint64_t wi = 0; wi < queue->count; wi++)
	{
		if (queue->work[wi].owned)
			lwgeom_free(queue->work[wi].geom);
	}
	if (queue->work)
		lwfree(queue->work);
	if (queue->contacts)
		lwfree(queue->contacts);
	if (queue->face_checks)
		lwfree(queue->face_checks);
}

static void
_lwt_AddLineTrackFaceCheck(LWT_AddLineQueue *queue, LWT_EdgeHistory *history, LWT_ELEMID edge, int32_t contact_idx)
{
	if (queue->nface_checks == queue->face_checks_cap)
	{
		queue->face_checks_cap = queue->face_checks_cap ? 2 * queue->face_checks_cap : 1;
		size_t size = sizeof(LWT_AddLineFaceCheck) * queue->face_checks_cap;
		queue->face_checks = queue->face_checks ? lwrealloc(queue->face_checks, size) : lwalloc(size);
	}
	queue->face_checks[queue->nface_checks++] =
	    (LWT_AddLineFaceCheck){{_lwt_EdgeHistoryGetCurrent(history, edge), 1}, contact_idx};
}

/* Linked half-edges on the same ring must all advertise the same face. */
static bool
_lwt_AddLineRingHasOneFace(LWT_TOPOLOGY *topo, LWT_ELEMID seed)
{
	uint64_t nring = 0;
	LWT_ELEMID *ring = lwt_be_getRingEdges(topo, seed, &nring, 0);
	if (!ring)
	{
		PGTOPO_BE_ERROR();
		return false;
	}

	LWT_ELEMID *ids = lwalloc(sizeof(LWT_ELEMID) * nring);
	for (uint64_t i = 0; i < nring; i++)
		ids[i] = llabs(ring[i]);
	uint64_t nedges = nring;
	LWT_ISO_EDGE *edges = lwt_be_getEdgeById(
	    topo, ids, &nedges, LWT_COL_EDGE_EDGE_ID | LWT_COL_EDGE_FACE_LEFT | LWT_COL_EDGE_FACE_RIGHT);
	lwfree(ids);
	if (nedges == UINT64_MAX)
	{
		lwfree(ring);
		PGTOPO_BE_ERROR();
		return false;
	}

	bool consistent = nring && nedges;
	LWT_ELEMID face = -1;
	if (consistent)
		qsort(edges, nedges, sizeof(LWT_ISO_EDGE), _lwt_compare_edge_id);
	for (uint64_t i = 0; consistent && i < nring; i++)
	{
		const LWT_ISO_EDGE *edge = _lwt_find_edge_by_id(edges, nedges, llabs(ring[i]));
		if (!edge)
			consistent = false;
		else
		{
			LWT_ELEMID side_face = ring[i] > 0 ? edge->face_left : edge->face_right;
			if (i == 0)
				face = side_face;
			consistent = side_face == face;
		}
	}
	if (edges)
		_lwt_release_edges(edges, nedges);
	lwfree(ring);
	return consistent;
}

static const LWT_NodedContact *
_lwt_AddLineFindFaceConflict(LWT_TOPOLOGY *topo, const LWT_AddLineQueue *queue, const LWT_EdgeHistory *history)
{
	/* A later component can split the sliver or relabel one of its rings. */
	for (uint32_t i = 0; i < queue->nface_checks; i++)
	{
		const LWT_AddLineFaceCheck *check = &queue->face_checks[i];
		int nleaves;
		LWT_ELEMID *leaves = _lwt_EdgeHistoryExpandRefs(history, &check->edge, 1, &nleaves);
		bool consistent = nleaves > 0;
		for (uint32_t j = 0; consistent && j < (uint32_t)nleaves; j++)
			consistent =
			    _lwt_AddLineRingHasOneFace(topo, leaves[j]) && _lwt_AddLineRingHasOneFace(topo, -leaves[j]);
		lwfree(leaves);
		if (!consistent)
			return &queue->contacts[check->contact_idx];
	}
	return NULL;
}

static int
_lwt_HasSplitCrossingEdge(LWT_TOPOLOGY *topo, const LWLINE *split0, const LWLINE *split1, LWT_ELEMID skip_edge_id)
{
	const GBOX *b0 = lwgeom_get_bbox(lwline_as_lwgeom(split0));
	const GBOX *b1 = lwgeom_get_bbox(lwline_as_lwgeom(split1));
	GBOX ubox;
	uint64_t ne = 0;
	LWT_ISO_EDGE *edges;
	int hit = 0;

	if (b0 && b1)
	{
		ubox = *b0;
		gbox_merge(b1, &ubox);
	}
	else if (b0)
		ubox = *b0;
	else if (b1)
		ubox = *b1;
	else
		return 0;

	edges = lwt_be_getEdgeWithinBox2D(topo, &ubox, &ne, LWT_COL_EDGE_EDGE_ID | LWT_COL_EDGE_GEOM, 0);
	if (ne == UINT64_MAX)
	{
		PGTOPO_BE_ERROR();
		return -1;
	}
	for (uint64_t i = 0; i < ne && !hit; i++)
	{
		if (edges[i].edge_id == skip_edge_id || !edges[i].geom)
			continue;
		if (lwt_LineHaveNonBoundary2DIntersection(split0, edges[i].geom) ||
		    lwt_LineHaveNonBoundary2DIntersection(split1, edges[i].geom))
			hit = 1;
	}
	if (edges)
		_lwt_release_edges(edges, ne);
	return hit;
}

static int
_lwt_FetchContactEdge(LWT_TOPOLOGY *topo,
		      const LWT_NodedContact *contact,
		      const LWT_EdgeHistory *history,
		      bool require_unique,
		      LWT_ISO_EDGE **out_edge,
		      uint32_t *out_seg)
{
	LWT_ELEMID target_eid = contact ? contact->edge_id : 0;
	const LWT_EdgeMapEntry *entry;

	*out_edge = NULL;
	*out_seg = contact ? contact->edge_seg : 0;
	if (!contact || target_eid <= 0)
		return 0;

	entry = history ? _lwt_EdgeHistoryFindEntry(history, target_eid) : NULL;
	if (!entry || (entry->current_idx == contact->edge_node_idx && !entry->deleted))
	{
		uint64_t ne = 1;
		LWT_ISO_EDGE *e = lwt_be_getEdgeById(topo, &target_eid, &ne, LWT_COL_EDGE_ALL);
		if (ne == UINT64_MAX)
		{
			PGTOPO_BE_ERROR();
			return -1;
		}
		if (!e || ne != 1 || !e->geom)
		{
			if (e)
				_lwt_release_edges(e, ne);
			return 0;
		}
		*out_edge = e;
		return 1;
	}

	LWT_EdgeHistoryRef ref = {contact->edge_node_idx, 1};
	int nleaves = 0;
	LWT_ELEMID *leaves = _lwt_EdgeHistoryExpandRefs(history, &ref, 1, &nleaves);
	LWT_ELEMID *pos_ids;
	uint64_t npos = 0;
	LWT_ISO_EDGE *cands;
	double best_sqr = DBL_MAX;
	int best_idx = -1;
	uint32_t best_seg = 0;
	bool tied = false;
	double tol;

	if (nleaves <= 0)
	{
		if (leaves)
			lwfree(leaves);
		return 0;
	}
	pos_ids = lwalloc(sizeof(LWT_ELEMID) * nleaves);
	for (int i = 0; i < nleaves; i++)
	{
		LWT_ELEMID aid = leaves[i] < 0 ? -leaves[i] : leaves[i];
		if (aid > 0)
			pos_ids[npos++] = aid;
	}
	lwfree(leaves);
	if (!npos)
	{
		lwfree(pos_ids);
		return 0;
	}
	cands = lwt_be_getEdgeById(topo, pos_ids, &npos, LWT_COL_EDGE_ALL);
	lwfree(pos_ids);
	if (npos == UINT64_MAX)
	{
		PGTOPO_BE_ERROR();
		return -1;
	}
	if (!cands || !npos)
	{
		if (cands)
			_lwt_release_edges(cands, npos);
		return 0;
	}
	for (uint64_t ci = 0; ci < npos; ci++)
	{
		const POINTARRAY *epa = cands[ci].geom ? cands[ci].geom->points : NULL;
		if (!epa || epa->npoints < 2)
			continue;
		for (uint32_t j = 0; j + 1 < epa->npoints; j++)
		{
			double d2 =
			    distance2d_sqr_pt_seg(&contact->coord, getPoint2d_cp(epa, j), getPoint2d_cp(epa, j + 1));
			if (d2 < best_sqr)
			{
				best_sqr = d2;
				best_idx = (int)ci;
				best_seg = j;
				tied = false;
			}
			else if (d2 == best_sqr)
				tied = true;
		}
	}
	tol = _lwt_minToleranceDouble(FP_MAX(fabs(contact->coord.x), fabs(contact->coord.y))) * 4.0;
	if (best_idx < 0 || best_sqr > tol * tol || (require_unique && tied))
	{
		_lwt_release_edges(cands, npos);
		return 0;
	}
	*out_edge = lwalloc(sizeof(LWT_ISO_EDGE));
	**out_edge = cands[best_idx];
	cands[best_idx].geom = NULL;
	*out_seg = best_seg;
	_lwt_release_edges(cands, npos);
	return 1;
}

typedef struct {
	POINT2D pt;
	double distance;
} LWT_CrossingTarget;

/* Rank by geometry alone. Edge IDs and the direction of traversal can
 * both change when loading the very same ring. */
static int
_lwt_CompareCrossingTargets(const void *a, const void *b)
{
	const LWT_CrossingTarget *p = a, *q = b;
	if (p->distance != q->distance)
		return p->distance < q->distance ? -1 : 1;
	if (p->pt.x != q->pt.x)
		return p->pt.x < q->pt.x ? -1 : 1;
	return (p->pt.y > q->pt.y) - (p->pt.y < q->pt.y);
}

/* Hold one rounded ordinate fixed and solve for the other on the
 * segment. The grids along X and Y can be many ulps apart. Interpolate
 * from the nearer end, breaking ties the same way for a reversed edge. */
static size_t
_lwt_CrossingTargets(const POINT2D *p, const POINTARRAY *pa, LWT_CrossingTarget *out)
{
	uint32_t seg = ptarray_closest_segment_2d(pa, p, NULL);
	const POINT2D *a = getPoint2d_cp(pa, seg), *b = getPoint2d_cp(pa, seg + 1);
	double da = distance2d_pt_pt(p, a), db = distance2d_pt_pt(p, b);
	if (da > db || (da == db && (a->x > b->x || (a->x == b->x && a->y > b->y))))
	{
		const POINT2D *tmp = a;
		a = b;
		b = tmp;
	}
	size_t n = 0;
	if (a->y != b->y && p->y >= FP_MIN(a->y, b->y) && p->y <= FP_MAX(a->y, b->y))
	{
		double x = fma((p->y - a->y) / (b->y - a->y), b->x - a->x, a->x);
		if (isfinite(x))
			out[n++] = (LWT_CrossingTarget){{x, p->y}, fabs(x - p->x)};
	}
	if (a->x != b->x && p->x >= FP_MIN(a->x, b->x) && p->x <= FP_MAX(a->x, b->x))
	{
		double y = fma((p->x - a->x) / (b->x - a->x), b->y - a->y, a->y);
		if (isfinite(y))
			out[n++] = (LWT_CrossingTarget){{p->x, y}, fabs(y - p->y)};
	}
	return n;
}

static bool
_lwt_SegmentCrossesEdgeInterior(const POINT2D *a, const POINT2D *b, const POINTARRAY *pa)
{
	if (!pa || pa->npoints < 2 || P2D_SAME_STRICT(a, b))
		return false;
	POINT2D ip;
	for (uint32_t j = 0; j + 1 < pa->npoints; ++j)
	{
		if (lwt_segment_intersection_exact(a, b, getPoint2d_cp(pa, j), getPoint2d_cp(pa, j + 1), &ip) ==
		    LWSEG_INTERSECT_CROSS)
			return true;
	}
	return false;
}

static bool
_lwt_CrossingCandidateHitsStationary(const POINT2D *source,
				     const POINT2D *cand,
				     const LWT_SnapContext *snap,
				     const LWT_ISO_EDGE *edges,
				     uint64_t nmove,
				     uint64_t num)
{
	if (nmove >= num)
		return false;
	const POINT2D *s0 = NULL, *s1 = NULL;
	if (snap->crossing && snap->crossing->has_input_seg)
	{
		s0 = &snap->crossing->input_a;
		s1 = &snap->crossing->input_b;
	}
	for (uint64_t j = nmove; j < num; ++j)
	{
		const POINTARRAY *pa = edges[j].geom->points;
		if (snap->crossing_adj && _lwt_SegmentCrossesEdgeInterior(snap->crossing_adj, cand, pa) &&
		    !_lwt_SegmentCrossesEdgeInterior(snap->crossing_adj, source, pa))
			return true;
		if (s0 && s1 &&
		    ((_lwt_SegmentCrossesEdgeInterior(s0, cand, pa) &&
		      !_lwt_SegmentCrossesEdgeInterior(s0, source, pa)) ||
		     (_lwt_SegmentCrossesEdgeInterior(cand, s1, pa) &&
		      !_lwt_SegmentCrossesEdgeInterior(source, s1, pa))))
			return true;
	}
	return false;
}

static void
_lwt_PushProjectionBrackets(const POINT2D *base,
			    const POINTARRAY *pa,
			    const POINT2D *source,
			    LWT_CrossingTarget *out,
			    size_t *count)
{
	LWT_CrossingTarget proj[2];
	size_t nproj = _lwt_CrossingTargets(base, pa, proj);
	for (size_t k = 0; k < nproj; ++k)
	{
		POINT2D b[4];
		size_t nb = 0;
		if (proj[k].pt.y == base->y)
		{
			b[nb++] = (POINT2D){nextafter(proj[k].pt.x, -INFINITY), proj[k].pt.y};
			b[nb++] = (POINT2D){nextafter(proj[k].pt.x, INFINITY), proj[k].pt.y};
		}
		if (proj[k].pt.x == base->x)
		{
			b[nb++] = (POINT2D){proj[k].pt.x, nextafter(proj[k].pt.y, -INFINITY)};
			b[nb++] = (POINT2D){proj[k].pt.x, nextafter(proj[k].pt.y, INFINITY)};
		}
		for (size_t j = 0; j < nb; ++j)
		{
			if (isfinite(b[j].x) && isfinite(b[j].y))
				out[(*count)++] = (LWT_CrossingTarget){b[j], distance2d_pt_pt(source, &b[j])};
		}
	}
}

static bool
_lwt_TrySafeSubset(LWT_TOPOLOGY *topo,
		   LWT_ISO_EDGE *edges,
		   uint64_t num,
		   LWPOINT *target,
		   const POINT2D *source,
		   const POINT2D *p,
		   double tol,
		   bool use_point_z,
		   const LWT_SnapContext *snap,
		   bool check_stationary,
		   LWT_COSNAP_PLAN *plan,
		   bool *abort_out)
{
	if (abort_out)
		*abort_out = false;
	if (num <= 2)
		return false;
	LWT_COSNAP_EDGE *entries = lwalloc0(num * sizeof(*entries));
	LWT_ISO_EDGE *work = lwalloc(num * sizeof(*work));
	LWT_ELEMID *cosnap_ids = lwalloc(num * sizeof(*cosnap_ids));
	bool abort = false;

	for (uint64_t k = 0; k < num && !abort; ++k)
	{
		LW_ON_INTERRUPT({
			abort = true;
			break;
		});
		if (k > 0 && !_lwt_PointWithinToleranceAllEdges(&edges[k], 1, p, tol))
			continue;
		LWCOLLECTION *split = NULL;
		int status = _lwt_SnapAndSplitEdge(
		    edges[k].geom, lwpoint_as_lwgeom(target), tol, k == 0, true, false, &split, NULL);
		if (status <= 0)
		{
			if (split)
				lwcollection_free(split);
			if (status < 0)
				abort = true;
			else if (k == 0)
				break;
			continue;
		}
		const LWLINE *first = lwgeom_as_lwline(split->geoms[0]);
		const LWLINE *second = lwgeom_as_lwline(split->geoms[1]);
		LWLINE *line = _lwt_JoinSplitEdge(first, second, split->srid);
		bool simple_ok = line && first && second && lwgeom_is_simple(lwline_as_lwgeom(first)) &&
				 lwgeom_is_simple(lwline_as_lwgeom(second)) &&
				 !lwt_LineHaveNonBoundary2DIntersection(first, second);
		if (!simple_ok)
		{
			if (line)
				lwline_free(line);
			lwcollection_free(split);
			if (k == 0)
				break;
			continue;
		}
		entries[k].split = split;
		entries[k].line = line;
	}

	uint64_t n_active = 0;
	if (!abort && entries[0].split)
	{
		for (uint64_t k = 0; k < num; ++k)
			if (entries[k].split)
				n_active++;
	}

	for (uint64_t pass = 0; pass < num && entries[0].split && n_active > 1 && !abort; ++pass)
	{
		uint64_t n_ids = 0;
		for (uint64_t k = 0; k < num; ++k)
		{
			if (entries[k].split)
				cosnap_ids[n_ids++] = edges[k].edge_id;
		}
		bool dropped_any = false;
		for (uint64_t k = 1; k < num && !abort; ++k)
		{
			if (!entries[k].split)
				continue;
			LW_ON_INTERRUPT({
				abort = true;
				break;
			});
			bool invalid = false;
			for (uint32_t part = 0; part < 2 && !invalid; ++part)
			{
				const LWLINE *sp = lwgeom_as_lwline(entries[k].split->geoms[part]);
				int cstat = _lwt_FindCrossingEdge_cosnapped(
				    topo, sp, edges[k].edge_id, NULL, NULL, 0, cosnap_ids, n_ids, NULL);
				if (cstat < 0)
				{
					abort = true;
					break;
				}
				invalid = (cstat > 0);
			}
			if (abort)
				break;
			if (!invalid)
			{
				LWT_ELEMID bad_id = 0;
				bool bad_is_node = false;
				int mstat = _lwt_CheckEdgeMotionSweep(topo,
								      edges[k].edge_id,
								      edges[k].start_node,
								      edges[k].end_node,
								      edges[k].geom,
								      entries[k].line,
								      -1,
								      p,
								      NULL,
								      0,
								      cosnap_ids,
								      n_ids,
								      true,
								      &bad_id,
								      &bad_is_node);
				if (mstat < 0)
				{
					abort = true;
					break;
				}
				invalid = (mstat > 0);
			}
			for (uint64_t j = 0; j < k && !invalid; ++j)
			{
				if (!entries[j].split)
					continue;
				for (uint32_t pa = 0; pa < 2 && !invalid; ++pa)
				{
					const LWLINE *la = lwgeom_as_lwline(entries[j].split->geoms[pa]);
					for (uint32_t pb = 0; pb < 2 && !invalid; ++pb)
					{
						const LWLINE *lb = lwgeom_as_lwline(entries[k].split->geoms[pb]);
						if (lwt_LineHaveNonBoundary2DIntersection(la, lb) &&
						    !_lwt_lines_geos_equal(la, lb))
							invalid = true;
					}
				}
			}
			if (!invalid)
			{
				int hit = _lwt_CosnapEdgeLeapfrogsPeer(topo->srid, edges, entries, num, k, NULL);
				if (hit < 0)
				{
					abort = true;
					break;
				}
				invalid = (hit > 0);
			}
			if (invalid)
			{
				lwcollection_free(entries[k].split);
				lwline_free(entries[k].line);
				entries[k].split = NULL;
				entries[k].line = NULL;
				n_active--;
				dropped_any = true;
			}
		}
		if (!dropped_any)
			break;
	}

	uint64_t n_kept = 0;
	uint64_t n_drop = num;
	for (uint64_t k = 0; k < num; ++k)
	{
		if (entries[k].split)
			work[n_kept++] = edges[k];
		else
			work[--n_drop] = edges[k];
	}
	bool ok = false;
	if (!abort && entries[0].split && n_kept > 1 && n_kept < num &&
	    (!check_stationary || !_lwt_CrossingCandidateHitsStationary(source, p, snap, work, n_kept, num)))
	{
		ok = _lwt_BuildAndCheckCosnapPlan(
		    topo, work, n_kept, target, tol, 0, true, use_point_z, NULL, NULL, true, NULL, &abort, plan);
		if (ok)
			memcpy(edges, work, num * sizeof(*work));
		else
			_lwt_FreeCosnapPlan(plan);
	}
	for (uint64_t k = 0; k < num; ++k)
	{
		if (entries[k].split)
			lwcollection_free(entries[k].split);
		if (entries[k].line)
			lwline_free(entries[k].line);
	}
	lwfree(entries);
	if (abort_out)
		*abort_out = abort;
	lwfree(cosnap_ids);
	lwfree(work);
	return ok;
}

static void
_lwt_BuildTargetCandidateTiers(const POINT2D *source,
			       const LWT_ISO_EDGE *edges,
			       uint64_t proj_edges,
			       const POINT2D *mid_opt,
			       LWT_CrossingTarget *candidates,
			       size_t tier_start[3],
			       size_t tier_end[3])
{
	size_t count = 1;
	candidates[0] = (LWT_CrossingTarget){*source, 0};
	for (uint64_t i = 0; i < proj_edges; ++i)
		count += _lwt_CrossingTargets(source, edges[i].geom->points, candidates + count);
	size_t tier0_count = count;
	qsort(candidates, tier0_count, sizeof(*candidates), _lwt_CompareCrossingTargets);

	const POINT2D adj_pts[4] = {
	    {nextafter(source->x, -INFINITY), source->y},
	    {nextafter(source->x, INFINITY), source->y},
	    {source->x, nextafter(source->y, -INFINITY)},
	    {source->x, nextafter(source->y, INFINITY)},
	};
	const POINTARRAY *primary_pa = edges[0].geom->points;
	for (size_t a = 0; a < 4; ++a)
	{
		if (!isfinite(adj_pts[a].x) || !isfinite(adj_pts[a].y))
			continue;
		double d = distance2d_pt_pt(source, &adj_pts[a]);
		candidates[count++] = (LWT_CrossingTarget){adj_pts[a], d};
		LWT_CrossingTarget proj[2];
		size_t nproj = _lwt_CrossingTargets(&adj_pts[a], primary_pa, proj);
		for (size_t k = 0; k < nproj; ++k)
			candidates[count++] = (LWT_CrossingTarget){proj[k].pt, distance2d_pt_pt(source, &proj[k].pt)};
	}
	if (mid_opt)
		candidates[count++] = (LWT_CrossingTarget){*mid_opt, distance2d_pt_pt(source, mid_opt)};
	size_t tier1_count = count;
	if (tier1_count > tier0_count)
		qsort(candidates + tier0_count,
		      tier1_count - tier0_count,
		      sizeof(*candidates),
		      _lwt_CompareCrossingTargets);

	_lwt_PushProjectionBrackets(source, primary_pa, source, candidates, &count);
	for (size_t a = 0; a < 4; ++a)
	{
		if (!isfinite(adj_pts[a].x) || !isfinite(adj_pts[a].y))
			continue;
		_lwt_PushProjectionBrackets(&adj_pts[a], primary_pa, source, candidates, &count);
	}
	if (count > tier1_count)
		qsort(candidates + tier1_count, count - tier1_count, sizeof(*candidates), _lwt_CompareCrossingTargets);

	tier_start[0] = 0;
	tier_start[1] = tier0_count;
	tier_start[2] = tier1_count;
	tier_end[0] = tier0_count;
	tier_end[1] = tier1_count;
	tier_end[2] = count;
}

/* Try float64 target candidates for either a single edge (count == 1) or a
 * co-snap group (count > 1, including safe-subset fallback when count > 2). */
static bool
_lwt_TryEndpointCandidateSet(LWT_TOPOLOGY *topo,
			     LWT_ISO_EDGE *edges,
			     uint64_t count,
			     const POINT2D *source,
			     LWPOINT *target,
			     const POINT4D *saved,
			     double tol,
			     bool use_point_z,
			     bool point_has_z,
			     const LWT_SnapContext *snap,
			     LWT_COSNAP_PLAN *plan,
			     bool *abort_out)
{
	if (count > (LW_MAX_ALLOC_SIZE / sizeof(LWT_CrossingTarget) - 64) / 2)
		return false;

	LWT_CrossingTarget *candidates = lwalloc((64 + 2 * count) * sizeof(*candidates));
	size_t tier_start[3], tier_end[3];
	_lwt_BuildTargetCandidateTiers(source, edges, count, NULL, candidates, tier_start, tier_end);
	bool found = false;

	for (size_t tier = 0; tier < 3 && !found && !*abort_out; ++tier)
	{
		for (size_t i = tier_start[tier]; i < tier_end[tier] && candidates[i].distance <= tol && !*abort_out;
		     ++i)
		{
			LW_ON_INTERRUPT({
				*abort_out = true;
				break;
			});
			const POINT2D *p = &candidates[i].pt;
			if (i > tier_start[tier] && p2d_same(p, &candidates[i - 1].pt))
				continue;
			if (count == 1)
			{
				uint32_t closest = 0;
				if (!_lwt_ClosestSegmentWithinToleranceExact(edges[0].geom->points, p, tol, &closest))
					continue;
			}
			if (_lwt_AnyMultiVisitEdges(edges, count, p, tol))
				continue;

			POINT4D candidate = {p->x, p->y, saved->z, saved->m};
			if (FLAGS_GET_Z(target->flags) && FLAGS_GET_Z(edges[0].geom->flags) &&
			    (!use_point_z || !point_has_z))
				candidate.z = _lwt_InterpolateLineZ(edges[0].geom, p);
			ptarray_set_point4d(target->point, 0, &candidate);
			lwgeom_drop_bbox(lwpoint_as_lwgeom(target));

			bool coinc_err = false;
			if (_lwt_ExistsCoincidentNodeChecked(topo, target, &coinc_err))
				continue;
			if (coinc_err)
			{
				*abort_out = true;
				break;
			}

			if (count == 1 || _lwt_PointWithinToleranceAllEdges(edges, count, p, tol))
			{
				bool sub_abort = false;
				if (_lwt_BuildAndCheckCosnapPlan(topo,
								 edges,
								 count,
								 target,
								 tol,
								 0,
								 true,
								 use_point_z,
								 NULL,
								 NULL,
								 true,
								 NULL,
								 &sub_abort,
								 plan))
				{
					found = true;
					break;
				}
				_lwt_FreeCosnapPlan(plan);
				if (sub_abort)
				{
					*abort_out = true;
					break;
				}
			}

			if (count > 2)
			{
				uint32_t closest = 0;
				if (_lwt_ClosestSegmentWithinToleranceExact(edges[0].geom->points, p, tol, &closest))
				{
					bool sub_abort = false;
					if (_lwt_TrySafeSubset(topo,
							       edges,
							       count,
							       target,
							       source,
							       p,
							       tol,
							       use_point_z,
							       snap,
							       false,
							       plan,
							       &sub_abort))
					{
						found = true;
						break;
					}
					if (sub_abort)
					{
						*abort_out = true;
						break;
					}
				}
			}
		}
	}

	lwfree(candidates);
	return found;
}

static bool
_lwt_TryEndpointTargets(LWT_TOPOLOGY *topo,
			LWT_ISO_EDGE *edges,
			uint64_t num_edges,
			const POINT2D *source,
			LWPOINT *target,
			double tol,
			bool use_point_z,
			bool point_has_z,
			const LWT_SnapContext *snap,
			LWT_COSNAP_PLAN *plan,
			bool *abort_out,
			uint64_t *chosen_idx_out)
{
	if (abort_out)
		*abort_out = false;
	if (!snap->allow_endpoint_targets || tol <= 0.0 || !num_edges)
		return false;

	POINT4D saved;
	getPoint4d_p(target->point, 0, &saved);
	bool abort = false;

	/* Phase A: try co-snapping the full group first unless nearest_only. */
	if (!snap->nearest_only && num_edges > 1 &&
	    _lwt_TryEndpointCandidateSet(
		topo, edges, num_edges, source, target, &saved, tol, use_point_z, point_has_z, snap, plan, &abort))
	{
		if (chosen_idx_out)
			*chosen_idx_out = 0;
		return true;
	}

	/* Phase B: try each edge individually. */
	for (uint64_t e_idx = 0; e_idx < num_edges && !abort; ++e_idx)
	{
		if (_lwt_TryEndpointCandidateSet(topo,
						 &edges[e_idx],
						 1,
						 source,
						 target,
						 &saved,
						 tol,
						 use_point_z,
						 point_has_z,
						 snap,
						 plan,
						 &abort))
		{
			if (chosen_idx_out)
				*chosen_idx_out = e_idx;
			return true;
		}
	}

	/* Phase C: nearest_only fallback to group/subset co-snap when no single
	 * edge can be split cleanly. */
	if (!abort && snap->nearest_only && num_edges > 1 &&
	    _lwt_TryEndpointCandidateSet(
		topo, edges, num_edges, source, target, &saved, tol, use_point_z, point_has_z, snap, plan, &abort))
	{
		if (chosen_idx_out)
			*chosen_idx_out = 0;
		return true;
	}

	ptarray_set_point4d(target->point, 0, &saved);
	lwgeom_drop_bbox(lwpoint_as_lwgeom(target));
	if (abort_out)
		*abort_out = abort;
	return false;
}

/**
 * Find a safe representation of an isolated proper crossing, without
 * changing topology. First try the complete co-snap. If its participants
 * lie on opposite sides of a node, split just the crossed segment, treating
 * every other edge as a stationary neighbour. Never do this for a joint
 * contact or a caller-supplied point.
 */
static bool
_lwt_TryCrossingTargets(LWT_TOPOLOGY *topo,
			LWT_ISO_EDGE *edges,
			uint64_t num,
			LWPOINT *target,
			double tol,
			const LWT_SnapContext *snap,
			LWT_COSNAP_PLAN *plan,
			bool *abort_out)
{
	if (abort_out)
		*abort_out = false;
	const POINT2D *source = &snap->crossing->coord;
	if (num > (LW_MAX_ALLOC_SIZE / sizeof(LWT_CrossingTarget) - 64) / 2)
		return false;
	LWT_ISO_EDGE *crossed = NULL;
	uint32_t seg;
	int fret = _lwt_FetchContactEdge(topo, snap->crossing, snap->history, true, &crossed, &seg);
	if (fret <= 0)
	{
		if (fret < 0 && abort_out)
			*abort_out = true;
		return false;
	}
	LWT_ISO_EDGE *primary = NULL;
	for (uint64_t i = 0; i < num; ++i)
	{
		if (edges[i].edge_id == crossed->edge_id)
		{
			int closest_seg = ptarray_closest_segment_2d(edges[i].geom->points, source, NULL);
			if (closest_seg >= 0 && (uint32_t)closest_seg == seg)
				primary = &edges[i];
		}
	}
	_lwt_release_edges(crossed, 1);
	if (!primary)
		return false;

	/* Always use the leaf containing this contact as the primary,
	 * irrespective of equal-distance ties between participants. */
	LWT_ISO_EDGE saved_primary = edges[0];
	edges[0] = *primary;
	*primary = saved_primary;
	POINT2D mid_pt;
	const POINT2D *mid_opt = NULL;
	if (snap->crossing->has_input_seg)
	{
		const POINT2D *s0 = &snap->crossing->input_a;
		const POINT2D *s1 = &snap->crossing->input_b;
		mid_pt = (POINT2D){0.5 * (s0->x + s1->x), 0.5 * (s0->y + s1->y)};
		if (isfinite(mid_pt.x) && isfinite(mid_pt.y) && !p2d_same(&mid_pt, s0) && !p2d_same(&mid_pt, s1) &&
		    lwt_pt_on_segment_exact(s0, s1, &mid_pt))
			mid_opt = &mid_pt;
	}
	LWT_CrossingTarget *candidates = lwalloc((64 + 2 * num) * sizeof(*candidates));
	size_t tier_start[3], tier_end[3];
	_lwt_BuildTargetCandidateTiers(source, edges, num, mid_opt, candidates, tier_start, tier_end);

	POINT4D saved;
	getPoint4d_p(target->point, 0, &saved);
	/* Phase 0: Tier 0 (source + on-edge projections), {num, 1}.
	 * Phase 1: Tier 1 (adj_pts + projections + exact midpoint), {num, 1}.
	 * Phase 2: Tier 2 (float64 projection brackets), {num, 1}.
	 * Phase 3 (when num > 2): drop-one (num - 1) across Tiers 0..2. */
	size_t n_phases = num > 2 ? 4 : 3;
	/* Prefer candidates that do not introduce new crossings against
	 * stationary input rays (allow_hit == 0); fall back to allow_hit == 1
	 * only if all Pass-0 attempts fail, since _lwt_ResplitAgainstTopology
	 * will node any residual crossing cleanly when *moved is set. */
	bool abort = false;
	for (int allow_hit = 0; allow_hit < 2 && !abort; ++allow_hit)
	{
		bool check_stationary = (allow_hit == 0);
		for (size_t p_idx = 0; p_idx < n_phases && !abort; ++p_idx)
		{
			size_t phase = (allow_hit == 1 && n_phases == 4) ? (p_idx == 0 ? 3 : p_idx - 1) : p_idx;
			size_t t_lo = (phase == 3) ? 0 : phase;
			size_t t_hi = (phase == 3) ? 3 : phase + 1;
			uint64_t p_nmove[2] = {phase == 3 ? num - 1 : num, 1};
			size_t p_count = (phase == 3) ? 1 : (num > 1 ? 2 : 1);
			bool drop_one = (phase == 3);
			for (size_t tier = t_lo; tier < t_hi && !abort; ++tier)
			{
				for (size_t pass = 0; pass < p_count && !abort; ++pass)
				{
					uint64_t nmove = p_nmove[pass];
					if (allow_hit == 1 && !drop_one && nmove == num)
						continue;
					for (size_t i = tier_start[tier];
					     i < tier_end[tier] && candidates[i].distance <= tol && !abort;
					     ++i)
					{
						LW_ON_INTERRUPT({
							abort = true;
							break;
						});
						uint32_t closest;
						const POINT2D *p = &candidates[i].pt;
						int closest_seg;
						if (i > tier_start[tier] && p2d_same(p, &candidates[i - 1].pt))
							continue;
						closest_seg =
						    ptarray_closest_segment_2d(edges[0].geom->points, p, NULL);
						if (closest_seg < 0 || (uint32_t)closest_seg != seg ||
						    !_lwt_ClosestSegmentWithinToleranceExact(
							edges[0].geom->points, p, tol, &closest) ||
						    closest != seg)
							continue;
						POINT4D candidate = {p->x, p->y, saved.z, saved.m};
						if (FLAGS_GET_Z(target->flags))
							candidate.z = _lwt_InterpolateLineZ(edges[0].geom, p);
						ptarray_set_point4d(target->point, 0, &candidate);
						lwgeom_drop_bbox(lwpoint_as_lwgeom(target));
						bool coinc_err = false;
						if (_lwt_ExistsCoincidentNodeChecked(topo, target, &coinc_err))
							continue;
						if (coinc_err)
						{
							abort = true;
							break;
						}
						if (!drop_one)
						{
							if (!_lwt_PointWithinToleranceAllEdges(
								edges + 1, nmove - 1, p, tol) ||
							    (check_stationary &&
							     _lwt_CrossingCandidateHitsStationary(
								 source, p, snap, edges, nmove, num)))
								continue;
							bool sub_abort = false;
							if (_lwt_BuildAndCheckCosnapPlan(topo,
											 edges,
											 nmove,
											 target,
											 tol,
											 0,
											 true,
											 false,
											 NULL,
											 NULL,
											 true,
											 NULL,
											 &sub_abort,
											 plan))
							{
								lwfree(candidates);
								return true;
							}
							_lwt_FreeCosnapPlan(plan);
							if (sub_abort)
							{
								abort = true;
								break;
							}
						}
						else
						{
							bool sub_abort = false;
							if (_lwt_TrySafeSubset(topo,
									       edges,
									       num,
									       target,
									       source,
									       p,
									       tol,
									       false,
									       snap,
									       check_stationary,
									       plan,
									       &sub_abort))
							{
								lwfree(candidates);
								return true;
							}
							if (sub_abort)
							{
								abort = true;
								break;
							}
							for (uint64_t skip = 1; skip < num; ++skip)
							{
								LW_ON_INTERRUPT({
									abort = true;
									break;
								});
								LWT_ISO_EDGE saved_skip = edges[skip];
								edges[skip] = edges[num - 1];
								edges[num - 1] = saved_skip;
								if (_lwt_PointWithinToleranceAllEdges(
									edges + 1, nmove - 1, p, tol) &&
								    (!check_stationary ||
								     !_lwt_CrossingCandidateHitsStationary(
									 source, p, snap, edges, nmove, num)))
								{
									bool plan_abort = false;
									if (_lwt_BuildAndCheckCosnapPlan(topo,
													 edges,
													 nmove,
													 target,
													 tol,
													 0,
													 true,
													 false,
													 NULL,
													 NULL,
													 true,
													 NULL,
													 &plan_abort,
													 plan))
									{
										lwfree(candidates);
										return true;
									}
									_lwt_FreeCosnapPlan(plan);
									if (plan_abort)
									{
										edges[num - 1] = edges[skip];
										edges[skip] = saved_skip;
										abort = true;
										break;
									}
								}
								edges[num - 1] = edges[skip];
								edges[skip] = saved_skip;
							}
						}
					}
				}
			}
		}
	}
	*primary = edges[0];
	edges[0] = saved_primary;
	ptarray_set_point4d(target->point, 0, &saved);
	lwgeom_drop_bbox(lwpoint_as_lwgeom(target));
	lwfree(candidates);
	if (abort_out)
		*abort_out = abort;
	return false;
}

static LWT_ELEMID
_lwt_ApplyContactSplit(LWT_TOPOLOGY *topo,
		       LWT_ISO_EDGE *oldedge,
		       LWPOINT *snapped_node_pt,
		       LWCOLLECTION *split_col,
		       const LWT_SnapContext *snap,
		       LWT_ISO_NODE *existing)
{
	if (!existing && lwt_be_ExistsCoincidentNode(topo, snapped_node_pt))
		return 0;

	LWLINE *split0 = lwgeom_as_lwline(split_col->geoms[0]);
	LWLINE *split1 = lwgeom_as_lwline(split_col->geoms[1]);
	if (!split0 || !split1 || !lwgeom_is_simple(split_col->geoms[0]) || !lwgeom_is_simple(split_col->geoms[1]) ||
	    lwt_LineHaveNonBoundary2DIntersection(split0, split1))
		return 0;

	LWLINE *new_line = _lwt_JoinSplitEdge(split0, split1, topo->srid);
	if (!new_line)
		return 0;
	bool contact_existing_star = existing && existing->containing_face < 0;
	int sweep_status =
	    _lwt_CheckEdgeMotionSweep(topo,
				      oldedge->edge_id,
				      oldedge->start_node,
				      oldedge->end_node,
				      oldedge->geom,
				      new_line,
				      existing ? existing->node_id : 0,
				      contact_existing_star ? NULL : getPoint2d_cp(snapped_node_pt->point, 0),
				      NULL,
				      0,
				      NULL,
				      0,
				      true,
				      NULL,
				      NULL);
	if (!sweep_status && _lwt_ptarray_contains_point_robust(
				 oldedge->geom->points, getPoint2d_cp(snapped_node_pt->point, 0), false) != LW_BOUNDARY)
		sweep_status = _lwt_EdgeMoveWillChangeAdjacentEdges(topo, oldedge, oldedge->geom, new_line, NULL);
	if (!sweep_status)
		sweep_status = _lwt_HasSplitCrossingEdge(topo, split0, split1, oldedge->edge_id);
	if (!sweep_status && contact_existing_star)
	{
		/* Connect the halves into the existing node's edge star. */
		bool changed = false;
		int ret = _lwt_ApplySnapEdge(
		    topo, existing, oldedge, split_col, new_line, NULL, NULL, snap, true, false, &changed);
		lwline_free(new_line);
		return ret < 0 ? -1 : changed ? existing->node_id : 0;
	}
	lwline_free(new_line);
	if (sweep_status)
		return sweep_status < 0 ? -1 : 0;
	return _lwt_ModEdgeSplitApply(topo,
				      oldedge,
				      snapped_node_pt,
				      NULL,
				      split_col,
				      false,
				      snap->history,
				      NULL,
				      existing ? existing->node_id : 0);
}

/* AddNode can leave containing_face NULL even for an isolated node. */
static int
_lwt_NodeHasIncidentEdges(LWT_TOPOLOGY *topo, LWT_ELEMID id)
{
	uint64_t count = 1;
	LWT_ISO_EDGE *edges = lwt_be_getEdgeByNode(topo, &id, &count, LWT_COL_EDGE_EDGE_ID);
	if (count == UINT64_MAX)
		return -1;
	if (edges)
		lwfree(edges);
	return count != 0;
}

/*
 * Resolve a proper-crossing contact by splitting the exact crossed segment of
 * the target edge (or its surviving leaf if already split in this call),
 * keeping the edge's existing start/end nodes intact.
 * Returns >0 (new/existing node id), 0 to fall back to generic endpoint
 * resolution, or -1 on backend error.
 */
static LWT_ELEMID
_lwt_SplitEdgeAtContactSegment(LWT_TOPOLOGY *topo,
			       const LWT_NodedContact *contact,
			       double localTol,
			       bool exact_only,
			       const LWT_SnapContext *snap,
			       int *num_new_edges,
			       bool *changed)
{
	LWT_ISO_EDGE *oldedge = NULL;
	uint32_t target_seg = 0;
	int fetch_ret;
	POINT4D pt4d;
	POINTARRAY *npa;
	LWPOINT *node_pt;
	uint64_t nnear = 0;

	fetch_ret = _lwt_FetchContactEdge(topo, contact, snap->history, false, &oldedge, &target_seg);
	if (fetch_ret <= 0)
		return fetch_ret < 0 ? -1 : 0;

	/* A neighbouring edge is within the repair radius. Split only
	 * if this contact lies exactly on the current stored segment. */
	if (exact_only)
	{
		const POINTARRAY *pa = oldedge->geom->points;
		if (target_seg >= pa->npoints - 1 || !lwt_pt_on_segment_exact(getPoint2d_cp(pa, target_seg),
									      getPoint2d_cp(pa, target_seg + 1),
									      &contact->coord))
		{
			_lwt_release_edges(oldedge, 1);
			return 0;
		}
	}

	pt4d = (POINT4D){contact->coord.x, contact->coord.y, 0.0, 0.0};

	npa = ptarray_construct(topo->hasZ, 0, 1);
	ptarray_set_point4d(npa, 0, &pt4d);
	node_pt = lwpoint_construct(topo->srid, NULL, npa);

	/*
	 * Defer to an existing node within localTol when it is exact-coincident,
	 * non-incident to oldedge, or an endpoint of target_seg itself; ignore
	 * oldedge's remote endpoint if a non-adjacent segment passes near it.
	 */
	LWT_ISO_NODE *nodes = lwt_be_getNodeWithinDistance2D(topo, node_pt, localTol, &nnear, LWT_COL_NODE_ALL, 0);
	lwpoint_free(node_pt);
	if (nnear == UINT64_MAX)
	{
		if (nodes)
			_lwt_release_nodes(nodes, 0);
		_lwt_release_edges(oldedge, 1);
		PGTOPO_BE_ERROR();
		return -1;
	}
	bool defer = false;
	LWT_ISO_NODE *existing = NULL;
	for (uint64_t ni = 0; ni < nnear && nodes && !defer; ni++)
	{
		LWT_ELEMID nnid = nodes[ni].node_id;
		bool at_target_seg_end =
		    (nnid == oldedge->start_node && target_seg == 0) ||
		    (nnid == oldedge->end_node && target_seg + 1 == oldedge->geom->points->npoints - 1);
		bool coincident = nodes[ni].geom && p2d_same(getPoint2d_cp(nodes[ni].geom->point, 0), &contact->coord);
		if (contact->preserve_xy && coincident && nnear == 1)
		{
			if (at_target_seg_end)
			{
				_lwt_release_nodes(nodes, nnear);
				_lwt_release_edges(oldedge, 1);
				return nnid;
			}
			/* Reuse the node only at the specified XY. An isolated node
			 * must belong to an incident face of the edge being split. */
			int incident = nodes[ni].containing_face < 0 ? _lwt_NodeHasIncidentEdges(topo, nnid) : 0;
			if (!incident && nodes[ni].containing_face < 0)
				nodes[ni].containing_face = lwt_GetFaceContainingPoint(topo, nodes[ni].geom);
			LWT_ELEMID face = nodes[ni].containing_face;
			if (incident < 0 || (!incident && face < 0))
			{
				_lwt_release_nodes(nodes, nnear);
				_lwt_release_edges(oldedge, 1);
				if (incident < 0)
					PGTOPO_BE_ERROR();
				return -1;
			}
			if ((incident && snap->split_faces) ||
			    (!incident && (face == oldedge->face_left || face == oldedge->face_right)))
			{
				existing = &nodes[ni];
				continue;
			}
		}
		if (coincident || (nnid != oldedge->start_node && nnid != oldedge->end_node) || at_target_seg_end)
			defer = true;
	}
	LWT_ELEMID new_nid = 0;
	LWPOINT *snapped_node_pt = NULL;
	if (!defer)
	{
		LWCOLLECTION *split_col = _lwt_SplitLineAtSegmentPoint(
		    oldedge->geom,
		    &pt4d,
		    target_seg,
		    localTol,
		    contact->preserve_xy ? _lwt_minToleranceDouble(FP_MAX(fabs(pt4d.x), fabs(pt4d.y))) : 0,
		    &snapped_node_pt);
		if (split_col)
		{
			if (existing)
				_lwt_SetSplitNode(split_col, existing->geom);
			if (!exact_only || P2D_SAME_STRICT(&contact->coord, getPoint2d_cp(snapped_node_pt->point, 0)))
				new_nid = _lwt_ApplyContactSplit(topo,
								 oldedge,
								 existing ? existing->geom : snapped_node_pt,
								 split_col,
								 snap,
								 existing);
			lwpoint_free(snapped_node_pt);
			lwcollection_free(split_col);
		}
	}
	if (nodes)
		_lwt_release_nodes(nodes, nnear);
	if (new_nid > 0)
	{
		if (num_new_edges)
			*num_new_edges += 1;
		if (changed)
			*changed = true;
	}
	_lwt_release_edges(oldedge, 1);
	return new_nid;
}

/*
 * Attach the particular crossed segment to a previously selected node.
 * Return 1 when attached, 0 when the contact remains unresolved, or -1
 * after a backend error. An incident endpoint on a different segment does
 * not resolve this contact; the caller must still check its queued piece.
 */
static int
_lwt_EnsureContactEdgeSplitAtNode(LWT_TOPOLOGY *topo,
				  LWT_ELEMID node_id,
				  const LWT_NodedContact *contact,
				  const LWT_SnapContext *snap,
				  double snap_tol,
				  int *num_new_edges,
				  bool *changed)
{
	LWT_ISO_EDGE *edge = NULL;
	uint32_t seg = 0;
	int ret;
	uint64_t nn = 1;
	LWT_ISO_NODE *node;
	double dist;
	bool edge_changed = false;

	if (node_id <= 0 || !contact || !contact->is_proper_cross || contact->edge_id <= 0)
		return 0;

	ret = _lwt_FetchContactEdge(topo, contact, snap->history, false, &edge, &seg);
	if (ret <= 0)
		return ret;
	if (edge->start_node == node_id || edge->end_node == node_id)
	{
		const POINTARRAY *points = edge->geom->points;
		const POINT2D *start = getPoint2d_cp(points, 0);
		const POINT2D *end = getPoint2d_cp(points, points->npoints - 1);
		bool at_start = edge->start_node == node_id && seg == 0 &&
				hypot(contact->coord.x - start->x, contact->coord.y - start->y) <= snap_tol;
		bool at_end = edge->end_node == node_id && seg + 2 == points->npoints &&
			      hypot(contact->coord.x - end->x, contact->coord.y - end->y) <= snap_tol;
		_lwt_release_edges(edge, 1);
		return at_start || at_end;
	}

	node = lwt_be_getNodeById(topo, &node_id, &nn, LWT_COL_NODE_ALL);
	if (nn == UINT64_MAX)
	{
		if (node)
			_lwt_release_nodes(node, 0);
		_lwt_release_edges(edge, 1);
		PGTOPO_BE_ERROR();
		return -1;
	}
	if (!node || !nn || !node->geom)
	{
		if (node)
			_lwt_release_nodes(node, nn);
		_lwt_release_edges(edge, 1);
		return 0;
	}

	dist = lwgeom_mindistance2d(lwline_as_lwgeom(edge->geom), lwpoint_as_lwgeom(node->geom));
	if (dist <= snap_tol)
	{
		ret = _lwt_SnapEdgeToExistingNode(topo, node, edge, 2.0 * dist + snap_tol, snap, true, &edge_changed);
		if (ret < 0)
		{
			_lwt_release_nodes(node, nn);
			_lwt_release_edges(edge, 1);
			return -1;
		}
		if (edge_changed)
		{
			if (num_new_edges)
				*num_new_edges += ret;
			if (changed)
				*changed = true;
		}
	}

	_lwt_release_nodes(node, nn);
	_lwt_release_edges(edge, 1);
	return edge_changed ? 1 : 0;
}

static void
_lwt_QueuePushSubpieceWithPinnedEnds(LWT_AddLineQueue *queue,
				     LWGEOM *piece_geom,
				     bool decimation_done,
				     uint64_t checked_topo_rev,
				     const POINT2D *parent_start,
				     const POINT2D *parent_end,
				     const LWT_ELEMID parent_nid[2],
				     const int32_t parent_cidx[2])
{
	const LWLINE *pl = lwgeom_as_lwline(piece_geom);
	LWT_ELEMID pnid[2] = {0, 0};
	int32_t pcidx[2] = {-1, -1};

	if (pl && pl->points && pl->points->npoints >= 2)
	{
		const POINT2D *ends[2] = {
		    getPoint2d_cp(pl->points, 0),
		    getPoint2d_cp(pl->points, pl->points->npoints - 1),
		};
		bool same_parent_ends = p2d_same(parent_start, parent_end);
		for (uint32_t k = 0; k < 2; k++)
		{
			if (same_parent_ends && p2d_same(ends[k], parent_start))
			{
				pnid[k] = parent_nid[0] > 0 ? parent_nid[0] : parent_nid[1];
				pcidx[k] = parent_cidx[0] >= 0 ? parent_cidx[0] : parent_cidx[1];
			}
			else if (p2d_same(ends[k], parent_start))
			{
				pnid[k] = parent_nid[0];
				pcidx[k] = parent_cidx[0];
			}
			else if (p2d_same(ends[k], parent_end))
			{
				pnid[k] = parent_nid[1];
				pcidx[k] = parent_cidx[1];
			}
		}
	}
	_lwt_AddLineQueuePush(
	    queue, piece_geom, true, decimation_done, checked_topo_rev, pnid[0], pnid[1], pcidx[0], pcidx[1]);
}

static void
_lwt_QueuePushCollectionWithPinnedEnds(LWT_AddLineQueue *queue,
				       LWCOLLECTION *pieces,
				       bool decimation_done,
				       uint64_t checked_topo_rev,
				       const LWLINE *parent_edge,
				       const LWT_ELEMID parent_nid[2],
				       const int32_t parent_cidx[2])
{
	POINT2D pstart, pend;

	getPoint2d_p(parent_edge->points, 0, &pstart);
	getPoint2d_p(parent_edge->points, parent_edge->points->npoints - 1, &pend);
	for (uint32_t pi = pieces->ngeoms; pi > 0; pi--)
	{
		uint32_t idx = pi - 1;
		_lwt_QueuePushSubpieceWithPinnedEnds(queue,
						     pieces->geoms[idx],
						     decimation_done,
						     checked_topo_rev,
						     &pstart,
						     &pend,
						     parent_nid,
						     parent_cidx);
		pieces->geoms[idx] = NULL;
	}
	lwcollection_free(pieces);
}

typedef struct {
	GBOX box;
	const POINT2D *p0;
	const POINT2D *p1;
	double ux;
	double uy;
	double cx;
	double cy;
	uint32_t ri;
	uint32_t rs;
} LWT_RefSeg;

typedef struct {
	GBOX box;
	uint32_t start;
	uint32_t count;
	uint32_t right;
} LWT_RefBvhNode;

typedef struct {
	LWT_RefSeg *segs;
	uint32_t nsegs;
	LWT_RefBvhNode *nodes;
	uint32_t nnodes;
	bool built;
} LWT_RefSegIndex;

static bool _lwt_OrientLinesFromReference(LWGEOM *geom, const LWGEOM *ref);

static bool
_lwt_UnitDirection2D(const POINT2D *a, const POINT2D *b, double *ux, double *uy)
{
	double dx = b->x - a->x;
	double dy = b->y - a->y;
	double adx = fabs(dx);
	double ady = fabs(dy);
	double scale = adx > ady ? adx : ady;
	double norm;

	if (scale == 0.0)
		return false;

	dx /= scale;
	dy /= scale;
	norm = hypot(dx, dy);
	if (norm == 0.0)
		return false;

	*ux = dx / norm;
	*uy = dy / norm;
	return true;
}

static double
_lwt_PointToSegDist(const POINT2D *p, const POINT2D *a, const POINT2D *b, double ux, double uy)
{
	double dx = b->x - a->x;
	double dy = b->y - a->y;
	double vx = p->x - a->x;
	double vy = p->y - a->y;
	double len = hypot(dx, dy);
	double proj = vx * ux + vy * uy;

	if (proj <= 0.0)
		return hypot(vx, vy);
	if (proj >= len)
		return hypot(p->x - b->x, p->y - b->y);
	return fabs(vx * uy - vy * ux);
}

static double
_lwt_PtBoxDist(const POINT2D *p, const GBOX *box)
{
	double dx = p->x < box->xmin ? box->xmin - p->x : (p->x > box->xmax ? p->x - box->xmax : 0.0);
	double dy = p->y < box->ymin ? box->ymin - p->y : (p->y > box->ymax ? p->y - box->ymax : 0.0);
	return hypot(dx, dy);
}

static int
_lwt_CmpRefSegX(const void *a, const void *b)
{
	const LWT_RefSeg *sa = (const LWT_RefSeg *)a;
	const LWT_RefSeg *sb = (const LWT_RefSeg *)b;
	if (sa->cx < sb->cx)
		return -1;
	if (sa->cx > sb->cx)
		return 1;
	return 0;
}

static int
_lwt_CmpRefSegY(const void *a, const void *b)
{
	const LWT_RefSeg *sa = (const LWT_RefSeg *)a;
	const LWT_RefSeg *sb = (const LWT_RefSeg *)b;
	if (sa->cy < sb->cy)
		return -1;
	if (sa->cy > sb->cy)
		return 1;
	return 0;
}

static uint32_t
_lwt_RefBvhBuildNode(LWT_RefSegIndex *idx, uint32_t start, uint32_t end)
{
	uint32_t node_idx = idx->nnodes++;
	uint32_t count = end - start;
	GBOX box = idx->segs[start].box;
	int axis;
	double mid_val;
	uint32_t split;

	for (uint32_t i = start + 1; i < end; i++)
	{
		const GBOX *sb = &idx->segs[i].box;
		box.xmin = FP_MIN(box.xmin, sb->xmin);
		box.xmax = FP_MAX(box.xmax, sb->xmax);
		box.ymin = FP_MIN(box.ymin, sb->ymin);
		box.ymax = FP_MAX(box.ymax, sb->ymax);
	}

	if (count <= 16)
	{
		idx->nodes[node_idx] = (LWT_RefBvhNode){.box = box, .start = start, .count = count, .right = 0};
		return node_idx;
	}

	axis = (box.xmax - box.xmin) >= (box.ymax - box.ymin) ? 0 : 1;
	mid_val = axis == 0 ? box.xmin + (box.xmax - box.xmin) * 0.5 : box.ymin + (box.ymax - box.ymin) * 0.5;

	split = start;
	for (uint32_t i = start; i < end; i++)
	{
		double c = axis == 0 ? idx->segs[i].cx : idx->segs[i].cy;
		if (c <= mid_val)
		{
			LWT_RefSeg tmp = idx->segs[split];
			idx->segs[split] = idx->segs[i];
			idx->segs[i] = tmp;
			split++;
		}
	}

	if (split - start < count / 4 || end - split < count / 4)
	{
		qsort(idx->segs + start, count, sizeof(LWT_RefSeg), axis == 0 ? _lwt_CmpRefSegX : _lwt_CmpRefSegY);
		split = start + count / 2;
	}

	{
		uint32_t left = _lwt_RefBvhBuildNode(idx, start, split);
		uint32_t right = _lwt_RefBvhBuildNode(idx, split, end);
		idx->nodes[node_idx] = (LWT_RefBvhNode){.box = box, .start = left, .count = 0, .right = right};
	}
	return node_idx;
}

static void
_lwt_RefSegIndexBuild(LWT_RefSegIndex *idx, const LWLINE *const *refs, uint32_t nrefs)
{
	uint32_t cap = 0;

	idx->segs = NULL;
	idx->nsegs = 0;
	idx->nodes = NULL;
	idx->nnodes = 0;
	idx->built = true;

	for (uint32_t ri = 0; ri < nrefs; ri++)
	{
		const LWLINE *ref = refs[ri];
		if (ref && ref->points && ref->points->npoints >= 2)
			cap += ref->points->npoints - 1;
	}
	if (cap == 0)
		return;

	idx->segs = lwalloc(sizeof(LWT_RefSeg) * cap);
	for (uint32_t ri = 0; ri < nrefs; ri++)
	{
		const LWLINE *ref = refs[ri];
		if (!ref || !ref->points || ref->points->npoints < 2)
			continue;

		for (uint32_t rs = 0; rs + 1 < ref->points->npoints; rs++)
		{
			const POINT2D *r0 = getPoint2d_cp(ref->points, rs);
			const POINT2D *r1 = getPoint2d_cp(ref->points, rs + 1);
			double ux, uy;

			if (p2d_same(r0, r1) || !_lwt_UnitDirection2D(r0, r1, &ux, &uy))
				continue;

			idx->segs[idx->nsegs++] = (LWT_RefSeg){
			    .box = _lwt_segment_box(r0, r1),
			    .p0 = r0,
			    .p1 = r1,
			    .ux = ux,
			    .uy = uy,
			    .cx = r0->x + (r1->x - r0->x) * 0.5,
			    .cy = r0->y + (r1->y - r0->y) * 0.5,
			    .ri = ri,
			    .rs = rs,
			};
		}
	}

	if (idx->nsegs == 0)
	{
		lwfree(idx->segs);
		idx->segs = NULL;
		return;
	}

	idx->nodes = lwalloc(sizeof(LWT_RefBvhNode) * (2 * idx->nsegs));
	_lwt_RefBvhBuildNode(idx, 0, idx->nsegs);
}

static void
_lwt_RefSegIndexFree(LWT_RefSegIndex *idx)
{
	if (idx->segs)
		lwfree(idx->segs);
	if (idx->nodes)
		lwfree(idx->nodes);
	idx->segs = NULL;
	idx->nodes = NULL;
	idx->nsegs = 0;
	idx->nnodes = 0;
	idx->built = false;
}

static void
_lwt_CollectLineMembers(const LWGEOM *geom, const LWLINE ***out_lines, uint32_t *out_count, uint32_t *out_cap)
{
	if (!geom || lwgeom_is_empty(geom))
		return;

	if (geom->type == LINETYPE)
	{
		if (*out_count == *out_cap)
		{
			uint32_t new_cap = *out_cap ? (*out_cap * 2) : 8;
			const LWLINE **grown = lwalloc(sizeof(const LWLINE *) * new_cap);
			if (*out_lines)
			{
				memcpy(grown, *out_lines, sizeof(const LWLINE *) * (*out_count));
				lwfree((void *)*out_lines);
			}
			*out_lines = grown;
			*out_cap = new_cap;
		}
		(*out_lines)[(*out_count)++] = lwgeom_as_lwline(geom);
		return;
	}

	if (lwgeom_is_collection(geom))
	{
		const LWCOLLECTION *col = lwgeom_as_lwcollection(geom);
		for (uint32_t i = 0; i < col->ngeoms; i++)
			_lwt_CollectLineMembers(col->geoms[i], out_lines, out_count, out_cap);
	}
}

/*
 * Determine whether a line piece generated by GEOS noding/unioning runs opposite
 * to the reference input lines.
 *
 * Uses an O(N) fast path when the output matches a single reference line verbatim
 * or in reverse, and a BVH segment index otherwise. Each non-degenerate segment
 * checks exact overlap first; segments with no exact overlap fall back to the
 * closest collinear reference segment using overflow/underflow-safe distance.
 */
static bool
_lwt_ShouldReverseLineFromReferenceIdx(const LWLINE *comp,
				       const LWLINE *const *refs,
				       uint32_t nrefs,
				       LWT_RefSegIndex *idx,
				       bool *out_matched)
{
	double exact_only_fwd_len = 0.0;
	double exact_only_bwd_len = 0.0;
	double approx_only_fwd_len = 0.0;
	double approx_only_bwd_len = 0.0;
	bool has_first_exact = false;
	bool first_exact_fwd = true;
	uint32_t first_exact_ri = UINT32_MAX;
	uint32_t first_exact_rs = UINT32_MAX;
	bool has_first_approx = false;
	bool first_approx_fwd = true;
	uint32_t first_approx_ri = UINT32_MAX;
	uint32_t first_approx_rs = UINT32_MAX;

	if (out_matched)
		*out_matched = false;

	if (!comp || !comp->points || comp->points->npoints < 2 || nrefs == 0)
		return false;

	if (nrefs == 1 && refs[0] && refs[0]->points && comp->points->npoints == refs[0]->points->npoints)
	{
		uint32_t n = comp->points->npoints;
		bool exact_fwd = true;
		for (uint32_t i = 0; i < n; i++)
		{
			if (!p2d_same(getPoint2d_cp(comp->points, i), getPoint2d_cp(refs[0]->points, i)))
			{
				exact_fwd = false;
				break;
			}
		}
		if (exact_fwd)
		{
			if (out_matched)
				*out_matched = true;
			return false;
		}

		bool exact_rev = true;
		for (uint32_t i = 0; i < n; i++)
		{
			if (!p2d_same(getPoint2d_cp(comp->points, i), getPoint2d_cp(refs[0]->points, n - 1 - i)))
			{
				exact_rev = false;
				break;
			}
		}
		if (exact_rev)
		{
			if (out_matched)
				*out_matched = true;
			return true;
		}
	}

	if (!idx->built)
		_lwt_RefSegIndexBuild(idx, refs, nrefs);
	if (idx->nsegs == 0 || idx->nnodes == 0)
		return false;

	for (uint32_t ci = 0; ci + 1 < comp->points->npoints; ci++)
	{
		const POINT2D *c0 = getPoint2d_cp(comp->points, ci);
		const POINT2D *c1 = getPoint2d_cp(comp->points, ci + 1);
		GBOX cbox;
		bool seg_fwd = false;
		bool seg_bwd = false;
		double seg_fwd_len = 0.0;
		double seg_bwd_len = 0.0;
		uint32_t stack[64];
		uint32_t sp = 0;

		if (p2d_same(c0, c1))
			continue;

		cbox = _lwt_segment_box(c0, c1);
		stack[sp++] = 0;
		while (sp > 0)
		{
			const LWT_RefBvhNode *node = &idx->nodes[stack[--sp]];
			if (node->box.xmax < cbox.xmin || node->box.xmin > cbox.xmax || node->box.ymax < cbox.ymin ||
			    node->box.ymin > cbox.ymax)
				continue;

			if (node->count > 0)
			{
				for (uint32_t k = 0; k < node->count; k++)
				{
					const LWT_RefSeg *s = &idx->segs[node->start + k];
					POINT2D ipoint;
					POINT2D overlap[2];
					bool same_dir;
					double ovlen;

					if (s->box.xmax < cbox.xmin || s->box.xmin > cbox.xmax ||
					    s->box.ymax < cbox.ymin || s->box.ymin > cbox.ymax)
						continue;

					if (lwt_segment_intersection_in_box(c0, c1, s->p0, s->p1, &ipoint, overlap) !=
					    LWSEG_INTERSECT_OVERLAP)
						continue;

					ovlen = hypot(overlap[1].x - overlap[0].x, overlap[1].y - overlap[0].y);
					same_dir = (c1->x != c0->x) ? ((c1->x > c0->x) == (s->p1->x > s->p0->x))
								    : ((c1->y > c0->y) == (s->p1->y > s->p0->y));
					if (same_dir)
					{
						seg_fwd = true;
						if (ovlen > seg_fwd_len)
							seg_fwd_len = ovlen;
					}
					else
					{
						seg_bwd = true;
						if (ovlen > seg_bwd_len)
							seg_bwd_len = ovlen;
					}

					if (!has_first_exact || s->ri < first_exact_ri ||
					    (s->ri == first_exact_ri && s->rs < first_exact_rs))
					{
						has_first_exact = true;
						first_exact_ri = s->ri;
						first_exact_rs = s->rs;
						first_exact_fwd = same_dir;
					}
				}
			}
			else if (sp + 2 <= 64)
			{
				stack[sp++] = node->right;
				stack[sp++] = node->start;
			}
		}

		if (seg_fwd || seg_bwd)
		{
			if (seg_fwd && !seg_bwd)
				exact_only_fwd_len += seg_fwd_len;
			else if (seg_bwd && !seg_fwd)
				exact_only_bwd_len += seg_bwd_len;
			continue;
		}

		{
			double cux, cuy;
			POINT2D mid;
			double best_dist = DBL_MAX;
			bool approx_fwd = false;
			bool approx_bwd = false;
			bool found = false;
			uint32_t seg_best_ri = UINT32_MAX;
			uint32_t seg_best_rs = UINT32_MAX;
			bool seg_best_fwd = true;

			if (!_lwt_UnitDirection2D(c0, c1, &cux, &cuy))
				continue;

			mid.x = c0->x + (c1->x - c0->x) * 0.5;
			mid.y = c0->y + (c1->y - c0->y) * 0.5;

			sp = 0;
			stack[sp++] = 0;
			while (sp > 0)
			{
				const LWT_RefBvhNode *node = &idx->nodes[stack[--sp]];
				if (found && _lwt_PtBoxDist(&mid, &node->box) > best_dist)
					continue;

				if (node->count > 0)
				{
					for (uint32_t k = 0; k < node->count; k++)
					{
						const LWT_RefSeg *s = &idx->segs[node->start + k];
						double dot;
						double d;

						if (found && _lwt_PtBoxDist(&mid, &s->box) > best_dist)
							continue;

						dot = cux * s->ux + cuy * s->uy;
						if (fabs(dot) <= 0.5)
							continue;

						d = _lwt_PointToSegDist(&mid, s->p0, s->p1, s->ux, s->uy);
						if (!found || d < best_dist)
						{
							found = true;
							best_dist = d;
							approx_fwd = dot >= 0.0;
							approx_bwd = dot < 0.0;
							seg_best_ri = s->ri;
							seg_best_rs = s->rs;
							seg_best_fwd = dot >= 0.0;
						}
						else if (d == best_dist)
						{
							if (dot >= 0.0)
								approx_fwd = true;
							else
								approx_bwd = true;
							if (s->ri < seg_best_ri ||
							    (s->ri == seg_best_ri && s->rs < seg_best_rs))
							{
								seg_best_ri = s->ri;
								seg_best_rs = s->rs;
								seg_best_fwd = dot >= 0.0;
							}
						}
					}
				}
				else if (sp + 2 <= 64)
				{
					double dl = _lwt_PtBoxDist(&mid, &idx->nodes[node->start].box);
					double dr = _lwt_PtBoxDist(&mid, &idx->nodes[node->right].box);
					if (dl <= dr)
					{
						stack[sp++] = node->right;
						stack[sp++] = node->start;
					}
					else
					{
						stack[sp++] = node->start;
						stack[sp++] = node->right;
					}
				}
			}

			if (found)
			{
				double seg_len = hypot(c1->x - c0->x, c1->y - c0->y);
				if (approx_fwd && !approx_bwd)
					approx_only_fwd_len += seg_len;
				else if (approx_bwd && !approx_fwd)
					approx_only_bwd_len += seg_len;

				if (!has_first_approx || seg_best_ri < first_approx_ri ||
				    (seg_best_ri == first_approx_ri && seg_best_rs < first_approx_rs))
				{
					has_first_approx = true;
					first_approx_ri = seg_best_ri;
					first_approx_rs = seg_best_rs;
					first_approx_fwd = seg_best_fwd;
				}
			}
		}
	}

	if (out_matched)
		*out_matched = has_first_exact || has_first_approx;

	{
		double exact_tot = exact_only_fwd_len + exact_only_bwd_len;
		if (exact_tot > 0.0 && fabs(exact_only_bwd_len - exact_only_fwd_len) > exact_tot * 1e-12)
			return exact_only_bwd_len > exact_only_fwd_len;
	}
	{
		double approx_tot = approx_only_fwd_len + approx_only_bwd_len;
		if (approx_tot > 0.0 && fabs(approx_only_bwd_len - approx_only_fwd_len) > approx_tot * 1e-12)
			return approx_only_bwd_len > approx_only_fwd_len;
	}
	if (has_first_exact)
		return !first_exact_fwd;
	if (has_first_approx)
		return !first_approx_fwd;
	return false;
}

static bool
_lwt_OrientGeomLines(LWGEOM *geom, const LWLINE *const *refs, uint32_t nrefs, LWT_RefSegIndex *idx)
{
	bool any_matched = false;

	if (!geom || lwgeom_is_empty(geom) || nrefs == 0)
		return false;

	if (geom->type == LINETYPE)
	{
		LWLINE *line = lwgeom_as_lwline(geom);
		bool matched = false;
		if (_lwt_ShouldReverseLineFromReferenceIdx(line, refs, nrefs, idx, &matched))
			ptarray_reverse_in_place(line->points);
		return matched;
	}

	if (lwgeom_is_collection(geom))
	{
		LWCOLLECTION *col = lwgeom_as_lwcollection(geom);
		for (uint32_t i = 0; i < col->ngeoms; i++)
			any_matched |= _lwt_OrientGeomLines(col->geoms[i], refs, nrefs, idx);
	}
	return any_matched;
}

static bool
_lwt_OrientLinesFromReference(LWGEOM *geom, const LWGEOM *ref)
{
	const LWLINE **refs = NULL;
	uint32_t nrefs = 0;
	uint32_t cap = 0;
	bool matched = false;

	if (!geom || !ref || lwgeom_is_empty(geom) || lwgeom_is_empty(ref))
		return false;

	_lwt_CollectLineMembers(ref, &refs, &nrefs, &cap);
	if (nrefs > 0)
	{
		LWT_RefSegIndex idx = {0};
		matched = _lwt_OrientGeomLines(geom, refs, nrefs, &idx);
		_lwt_RefSegIndexFree(&idx);
	}
	if (refs)
		lwfree((void *)refs);
	return matched;
}

static int
_lwt_SelfNodeLineComponent(const LWLINE *edge, LWCOLLECTION **out_pieces)
{
	LWGEOM *self_noded;
	LWCOLLECTION *col;
	LWCOLLECTION *lines = NULL;
	LWLINE *single = NULL;
	int ret = 0;

	*out_pieces = NULL;

	if (edge->points->npoints == 2)
	{
		const POINT2D *p0 = getPoint2d_cp(edge->points, 0);
		const POINT2D *p1 = getPoint2d_cp(edge->points, 1);
		return P2D_SAME_STRICT(p0, p1) ? 1 : 0;
	}

	self_noded = lwgeom_node(lwline_as_lwgeom(edge));
	if (!self_noded)
		return -1;

	col = lwgeom_as_lwcollection(self_noded);
	if (col)
	{
		lines = lwcollection_extract(col, LINETYPE);
		if (!lines->ngeoms)
			ret = 1;
		else if (lines->ngeoms > 1)
		{
			*out_pieces = lwgeom_as_lwcollection(lwgeom_clone_deep(lwcollection_as_lwgeom(lines)));
			_lwt_OrientLinesFromReference(lwcollection_as_lwgeom(*out_pieces), lwline_as_lwgeom(edge));
			ret = 2;
		}
		else
			single = lwgeom_as_lwline(lines->geoms[0]);
	}
	else
	{
		single = lwgeom_as_lwline(self_noded);
		if (!single)
			ret = 1;
	}

	/*
	 * When lwgeom_node returns a single line, replace `edge` whenever `edge` was
	 * non-simple (e.g., an open fold/backtrack) or changed 2D closedness, and
	 * restore open direction or closed start/winding before queuing.
	 */
	if (ret == 0 && single)
	{
		bool edge_simple = lwgeom_is_simple(lwline_as_lwgeom(edge)) == LW_TRUE;
		bool edge_closed_2d =
		    p2d_same(getPoint2d_cp(edge->points, 0), getPoint2d_cp(edge->points, edge->points->npoints - 1));
		bool single_closed_2d = p2d_same(getPoint2d_cp(single->points, 0),
						 getPoint2d_cp(single->points, single->points->npoints - 1));
		if (!edge_simple || edge_closed_2d != single_closed_2d)
		{
			LWLINE *restored = lwgeom_as_lwline(lwgeom_clone_deep(lwline_as_lwgeom(single)));
			if (!single_closed_2d)
			{
				const POINT2D *e0 = getPoint2d_cp(edge->points, 0);
				const POINT2D *e1 = getPoint2d_cp(edge->points, edge->points->npoints - 1);
				const POINT2D *s0 = getPoint2d_cp(restored->points, 0);
				const POINT2D *s1 = getPoint2d_cp(restored->points, restored->points->npoints - 1);
				if (!edge_closed_2d && p2d_same(s0, e1) && p2d_same(s1, e0))
					ptarray_reverse_in_place(restored->points);
				else
					_lwt_OrientLinesFromReference(lwline_as_lwgeom(restored),
								      lwline_as_lwgeom(edge));
			}
			else if (edge_closed_2d)
			{
				POINT4D orig_start;
				bool has_start = false;
				uint32_t ptsize = ptarray_point_size(restored->points);
				getPoint4d_p(edge->points, 0, &orig_start);
				for (uint32_t vi = 0; vi < restored->points->npoints; vi++)
				{
					if (!memcmp(getPoint_internal(restored->points, vi), &orig_start, ptsize))
					{
						has_start = true;
						break;
					}
				}
				if (!has_start)
				{
					const POINT2D *e0 = getPoint2d_cp(edge->points, 0);
					for (uint32_t vi = 0; vi < restored->points->npoints; vi++)
					{
						if (p2d_same(getPoint2d_cp(restored->points, vi), e0))
						{
							getPoint4d_p(restored->points, vi, &orig_start);
							has_start = true;
							break;
						}
					}
				}
				if (has_start)
					ptarray_scroll_in_place(restored->points, &orig_start);
				if (ptarray_isccw(restored->points) != ptarray_isccw(edge->points))
					ptarray_reverse_in_place(restored->points);
			}
			LWCOLLECTION *one = lwcollection_construct_empty(
			    MULTILINETYPE, restored->srid, FLAGS_GET_Z(restored->flags), FLAGS_GET_M(restored->flags));
			lwcollection_add_lwgeom(one, lwline_as_lwgeom(restored));
			*out_pieces = one;
			ret = 2;
		}
	}

	if (lines)
		lwcollection_free(lines);
	lwgeom_free(self_noded);
	return ret;
}

/*
 * When a non-boundary intersection lies within endpoint-repair tolerance of
 * one of the component's endpoint nodes so _lwt_node_line_with_edges rounds
 * the split onto the endpoint itself, snap that crossing edge onto the node.
 */
static int
_lwt_SnapCrossingEdgesToEndpointsWithHistory(LWT_TOPOLOGY *topo,
					     const LWT_ELEMID nid[2],
					     const double repairTol[2],
					     LWT_ISO_EDGE **cross_edges,
					     int ncross,
					     const LWT_SnapContext *snap,
					     int *num_new_edges)
{
	uint64_t nn = nid[0] == nid[1] ? 1 : 2;
	LWT_ISO_NODE *nodes = lwt_be_getNodeById(topo, nid, &nn, LWT_COL_NODE_ALL);
	bool changed_any = false;
	bool err = false;

	if (nn == UINT64_MAX)
	{
		if (nodes)
			_lwt_release_nodes(nodes, 0);
		PGTOPO_BE_ERROR();
		return -1;
	}
	if (!nn || !nodes)
	{
		if (nodes)
			_lwt_release_nodes(nodes, nn);
		return 0;
	}

	for (int ci = 0; ci < ncross && !changed_any && !err; ci++)
	{
		LWT_ISO_EDGE *ce = cross_edges[ci];
		for (uint32_t end = 0; end < 2; end++)
		{
			LWT_ISO_NODE *end_node = NULL;
			bool edge_changed = false;
			double dist;
			int ret;

			if (end == 1 && nid[1] == nid[0])
				continue;
			if (ce->start_node == nid[end] || ce->end_node == nid[end])
				continue;
			for (uint64_t ni = 0; ni < nn; ni++)
			{
				if (nodes[ni].node_id == nid[end])
				{
					end_node = &nodes[ni];
					break;
				}
			}
			if (!end_node || !end_node->geom)
				continue;
			dist = lwgeom_mindistance2d(lwline_as_lwgeom(ce->geom), lwpoint_as_lwgeom(end_node->geom));
			if (dist > repairTol[end])
				continue;
			ret = _lwt_SnapEdgeToExistingNode(
			    topo, end_node, ce, 2.0 * dist + repairTol[end], snap, true, &edge_changed);
			if (ret < 0)
			{
				err = true;
				break;
			}
			if (edge_changed)
			{
				*num_new_edges += ret;
				changed_any = true;
				break;
			}
		}
	}

	_lwt_release_nodes(nodes, nn);
	return err ? -1 : (changed_any ? 1 : 0);
}

int
_lwt_SnapCrossingEdgesToEndpoints(LWT_TOPOLOGY *topo,
				  const LWT_ELEMID nid[2],
				  const double repairTol[2],
				  LWT_ISO_EDGE **cross_edges,
				  int ncross,
				  int *num_new_edges)
{
	const LWT_SnapContext snap = {.split_faces = 1};
	return _lwt_SnapCrossingEdgesToEndpointsWithHistory(
	    topo, nid, repairTol, cross_edges, ncross, &snap, num_new_edges);
}

typedef struct {
	uint32_t seg;
	double t;
	POINT4D pt;
	LWT_ELEMID node_id;
} lwt_node_seg_hit;

static int
_lwt_CompareNodeSegHit(const void *a, const void *b)
{
	const lwt_node_seg_hit *ha = (const lwt_node_seg_hit *)a;
	const lwt_node_seg_hit *hb = (const lwt_node_seg_hit *)b;

	if (ha->seg < hb->seg)
		return -1;
	if (ha->seg > hb->seg)
		return 1;
	if (ha->t < hb->t)
		return -1;
	if (ha->t > hb->t)
		return 1;
	return 0;
}

static bool
_lwt_SplitEdgeByNodeHitsAndQueue(LWT_AddLineQueue *queue,
				 const LWT_AddLineWork *item,
				 const LWLINE *edge,
				 const LWT_ELEMID nid[2],
				 uint64_t topo_rev,
				 const LWT_ISO_NODE *nodes,
				 uint64_t nn)
{
	const POINTARRAY *pa = edge ? edge->points : NULL;
	lwt_node_seg_hit *hits;
	uint32_t nhits = 0;
	uint32_t nsegs;
	int hasz, hasm;
	LWGEOM **pieces;
	LWT_ELEMID(*pnids)[2];
	int32_t (*pcidxs)[2];
	uint32_t npieces = 0;
	uint32_t hi = 0;
	POINTARRAY *cur;
	POINT4D p4;
	LWT_ELEMID cur_start_nid = nid[0];
	int32_t cur_start_cidx = item ? item->contact_idx[0] : -1;

	if (!pa || pa->npoints < 2 || !nn || !nodes)
		return false;

	nsegs = pa->npoints - 1;
	hits = lwalloc(sizeof(lwt_node_seg_hit) * nn);

	for (uint64_t ni = 0; ni < nn; ni++)
	{
		POINT4D np4;
		POINT2D p;

		if (nodes[ni].node_id == nid[0] || nodes[ni].node_id == nid[1] || !nodes[ni].geom)
			continue;
		getPoint4d_p(nodes[ni].geom->point, 0, &np4);
		p.x = np4.x;
		p.y = np4.y;
		for (uint32_t s = 0; s < nsegs; s++)
		{
			const POINT2D *a = getPoint2d_cp(pa, s);
			const POINT2D *b = getPoint2d_cp(pa, s + 1);
			double dx, dy, t;
			uint32_t hseg = s;

			if (!_lwt_PointOnEdgeSegment(a, b, &p, true))
				continue;

			dx = b->x - a->x;
			dy = b->y - a->y;
			t = fabs(dx) >= fabs(dy) ? (p.x - a->x) / dx : (p.y - a->y) / dy;
			if (t < 0.0)
				t = 0.0;
			if (t > 1.0)
				t = 1.0;
			if (p.x == b->x && p.y == b->y && s + 1 < nsegs)
			{
				hseg = s + 1;
				t = 0.0;
			}
			if ((hseg == 0 && p2d_same(&p, getPoint2d_cp(pa, 0))) ||
			    (hseg == nsegs - 1 && p2d_same(&p, getPoint2d_cp(pa, nsegs))))
				break;

			hits[nhits++] = (lwt_node_seg_hit){hseg, t, np4, nodes[ni].node_id};
			break;
		}
	}

	if (!nhits)
	{
		lwfree(hits);
		return false;
	}

	if (nhits > 1)
		qsort(hits, nhits, sizeof(lwt_node_seg_hit), _lwt_CompareNodeSegHit);

	hasz = FLAGS_GET_Z(pa->flags);
	hasm = FLAGS_GET_M(pa->flags);
	pieces = lwalloc(sizeof(LWGEOM *) * (nhits + 1));
	pnids = lwalloc(sizeof(*pnids) * (nhits + 1));
	pcidxs = lwalloc(sizeof(*pcidxs) * (nhits + 1));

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

		while (hi < nhits && hits[hi].seg == s)
		{
			POINT2D h2d = {hits[hi].pt.x, hits[hi].pt.y};
			POINT4D mid;

			/* A hit at an interior vertex belongs to the following
			 * segment at t=0. The accumulated prefix still has to end
			 * at that node; only an empty prefix is a duplicate hit. */
			if (P2D_SAME_STRICT(&h2d, &prev_pt) && cur->npoints < 2)
			{
				hi++;
				continue;
			}
			mid.x = h2d.x;
			mid.y = h2d.y;
			mid.z = hasz ? a4.z + hits[hi].t * (b4.z - a4.z) : 0.0;
			mid.m = hasm ? a4.m + hits[hi].t * (b4.m - a4.m) : 0.0;

			ptarray_append_point(cur, &mid, LW_FALSE);
			if (cur->npoints >= 2)
			{
				pieces[npieces] = lwline_as_lwgeom(lwline_construct(edge->srid, NULL, cur));
				pnids[npieces][0] = cur_start_nid;
				pnids[npieces][1] = hits[hi].node_id;
				pcidxs[npieces][0] = cur_start_cidx;
				pcidxs[npieces][1] = -1;
				npieces++;
			}
			else
			{
				ptarray_free(cur);
			}

			cur = ptarray_construct_empty(hasz, hasm, 0);
			ptarray_append_point(cur, &mid, LW_TRUE);
			cur_start_nid = hits[hi].node_id;
			cur_start_cidx = -1;
			prev_pt = h2d;
			hi++;
		}

		ptarray_append_point(cur, &b4, LW_FALSE);
	}

	if (cur->npoints >= 2)
	{
		pieces[npieces] = lwline_as_lwgeom(lwline_construct(edge->srid, NULL, cur));
		pnids[npieces][0] = cur_start_nid;
		pnids[npieces][1] = nid[1];
		pcidxs[npieces][0] = cur_start_cidx;
		pcidxs[npieces][1] = item ? item->contact_idx[1] : -1;
		npieces++;
	}
	else
	{
		ptarray_free(cur);
	}

	if (npieces > 1)
	{
		bool dec_done = item ? item->decimation_done : false;
		for (uint32_t pi = npieces; pi > 0; pi--)
		{
			uint32_t idx = pi - 1;
			_lwt_AddLineQueuePush(queue,
					      pieces[idx],
					      true,
					      dec_done,
					      topo_rev,
					      pnids[idx][0],
					      pnids[idx][1],
					      pcidxs[idx][0],
					      pcidxs[idx][1]);
		}
	}
	else
	{
		for (uint32_t pi = 0; pi < npieces; pi++)
			lwgeom_free(pieces[pi]);
		npieces = 0;
	}

	lwfree(pcidxs);
	lwfree(pnids);
	lwfree(pieces);
	lwfree(hits);
	return npieces > 1;
}

static LWGEOM *_lwt_split_by_nodes(const LWGEOM *g, const LWGEOM *nodes);
static void _lwt_node_line_with_edges_ex(const LWGEOM *noded,
					 LWGEOM **edges,
					 int nedges,
					 const LWT_ELEMID *edge_ids,
					 LWT_EdgeHistory *history,
					 LWT_NodedResult *out_res);

/* True when a two-point segment has no representable coordinate strictly
 * between its endpoints, so re-noding cannot split that piece any further. */
static bool
_lwt_PointsAdjacentInFloat64(const POINT2D *a, const POINT2D *b)
{ return (a->x == b->x || nextafter(a->x, b->x) == b->x) && (a->y == b->y || nextafter(a->y, b->y) == b->y); }

static bool
_lwt_SameInputSeg(const LWT_NodedContact *a, const LWT_NodedContact *b)
{
	return a->has_input_seg && b->has_input_seg && P2D_SAME_STRICT(&a->input_a, &b->input_a) &&
	       P2D_SAME_STRICT(&a->input_b, &b->input_b);
}

static bool
_lwt_SegmentHasNoRepresentableInterior(const LWGEOM *geom)
{
	const LWLINE *line = lwgeom_as_lwline(geom);
	const POINTARRAY *pa = line ? line->points : NULL;

	if (!pa || pa->npoints != 2)
		return false;
	return _lwt_PointsAdjacentInFloat64(getPoint2d_cp(pa, 0), getPoint2d_cp(pa, 1));
}

/*
 * Check whether an edited component (or a component following an earlier
 * topology edit) now crosses any existing edge or passes through any
 * non-endpoint node; if so, queue split pieces directly on `queue`.
 * Returns 1 if re-queued, 0 if unchanged, -1 on backend error.
 */
static int
_lwt_ResplitAgainstTopology(LWT_TOPOLOGY *topo,
			    LWT_AddLineQueue *queue,
			    const _lwt_NodedEndpoints *seen,
			    const LWT_AddLineWork *item,
			    LWLINE *edge,
			    const LWT_ELEMID nid[2],
			    const double repairTol[2],
			    bool preserve_crossings,
			    const LWT_SnapContext *snap,
			    uint64_t topo_rev,
			    GBOX *edited_box,
			    bool *has_edited_box,
			    int *num_new_edges,
			    bool *step_topo_edited)
{
	const GBOX *edgebox;
	uint64_t ne = 0;
	LWT_ISO_EDGE *nearby_edges;
	uint64_t nn = 0;
	LWT_ISO_NODE *nodes;
	bool requeued = false;
	bool dec_done = item ? item->decimation_done : false;

	lwgeom_refresh_bbox(lwline_as_lwgeom(edge));
	edgebox = lwgeom_get_bbox(lwline_as_lwgeom(edge));
	if (!edgebox)
		return 0;

	nearby_edges = lwt_be_getEdgeWithinBox2D(topo, edgebox, &ne, LWT_COL_EDGE_ALL, 0);
	if (ne == UINT64_MAX)
	{
		if (nearby_edges)
			_lwt_release_edges(nearby_edges, 0);
		PGTOPO_BE_ERROR();
		return -1;
	}
	if (ne > 0 && nearby_edges)
	{
		LWGEOM **cross_geoms = lwalloc(sizeof(LWGEOM *) * ne);
		LWT_ISO_EDGE **cross_edges = lwalloc(sizeof(LWT_ISO_EDGE *) * ne);
		LWT_ELEMID *cross_ids = lwalloc(sizeof(LWT_ELEMID) * ne);
		int ncross = 0;
		for (uint64_t ei = 0; ei < ne; ei++)
		{
			if (nearby_edges[ei].geom && lwt_LineHaveNonBoundary2DIntersection(nearby_edges[ei].geom, edge))
			{
				cross_geoms[ncross] = lwline_as_lwgeom(nearby_edges[ei].geom);
				cross_edges[ncross] = &nearby_edges[ei];
				cross_ids[ncross] = nearby_edges[ei].edge_id;
				ncross++;
			}
		}
		bool err = false;
		if (ncross > 0)
		{
			LWT_NodedResult nr = {.preserve_crossings = preserve_crossings};
			bool micro_split[2] = {false, false};
			bool topology_changed = false;

			_lwt_node_line_with_edges_ex(
			    lwline_as_lwgeom(edge), cross_geoms, ncross, cross_ids, snap->history, &nr);
			if (nr.npieces > 1)
			{
				double len_first = lwgeom_length_2d(nr.pieces[0].geom);
				double len_last = lwgeom_length_2d(nr.pieces[nr.npieces - 1].geom);
				/*
				 * A split piece within endpoint-repair tolerance of nid[0]/nid[1]
				 * would collapse back to that node and re-create the same crossing;
				 * snap the crossing edge onto the node first.
				 */
				micro_split[0] = len_first <= repairTol[0] ||
						 _lwt_SegmentHasNoRepresentableInterior(nr.pieces[0].geom);
				micro_split[1] = len_last <= repairTol[1] ||
						 _lwt_SegmentHasNoRepresentableInterior(nr.pieces[nr.npieces - 1].geom);
			}
			if (nr.npieces <= 1 || micro_split[0] || micro_split[1])
			{
				int snapped = _lwt_SnapCrossingEdgesToEndpointsWithHistory(
				    topo, nid, repairTol, cross_edges, ncross, snap, num_new_edges);
				if (snapped < 0)
					err = true;
				else if (snapped > 0)
				{
					topology_changed = true;
					_lwt_AddLineQueuePush(queue,
							      lwgeom_clone_deep(lwline_as_lwgeom(edge)),
							      true,
							      dec_done,
							      0,
							      nid[0],
							      nid[1],
							      item ? item->contact_idx[0] : -1,
							      item ? item->contact_idx[1] : -1);
					requeued = true;
				}
			}
			/*
			 * A cached contact at a pinned endpoint can be a different
			 * crossing of an incident edge. The boundary test has already
			 * excluded genuine shared endpoints. Before retrying a split
			 * whose two-point child would collapse, try the crossed segment
			 * itself with no endpoint snap.
			 */
			bool splits_piece = nr.npieces > 1;
			if (!err && !requeued && splits_piece)
			{
				const uint32_t outer[2] = {0, nr.npieces - 1};
				for (uint32_t end = 0; end < 2 && splits_piece && !err; end++)
				{
					LWT_NodedPiece *piece = &nr.pieces[outer[end]];
					int32_t ci = piece->contact_idx[1 - end];
					if (ci < 0)
						continue;

					LWT_NodedContact *contact = &nr.contacts[ci];
					if (micro_split[end])
						contact->keep_distinct = true;
					if (nr.npieces != 2 || !contact->is_proper_cross ||
					    contact->next_same_pt >= 0 ||
					    lwgeom_as_lwline(piece->geom)->points->npoints != 2 ||
					    _lwt_NodedEndpointsFind(seen, &contact->coord) != nid[end])
						continue;

					/*
					 * Only an incident edge is already considered split
					 * at this node. Other edges can still be snapped to
					 * the cached node when the queued contact is resolved.
					 */
					const LWT_ISO_EDGE *crossed =
					    _lwt_FindEdgeById(nearby_edges, ne, contact->edge_id);
					if (!crossed ||
					    (crossed->start_node != nid[end] && crossed->end_node != nid[end]))
						continue;

					LWT_ELEMID node = _lwt_SplitEdgeAtContactSegment(
					    topo, contact, 0.0, false, snap, num_new_edges, &topology_changed);
					err = node < 0;
					if (topology_changed)
						contact->resolved_node = node;
					/*
					 * Each requeue must consume an unresolved crossing or
					 * shorten the component. If the same endpoints would
					 * return with unchanged topology, leave the piece for
					 * checked insertion instead.
					 */
					splits_piece = topology_changed;
				}
			}
			if (!err && !requeued && splits_piece && seen)
			{
				for (uint32_t ci = 0; ci < nr.ncontacts; ci++)
				{
					LWT_ELEMID cached = _lwt_NodedEndpointsFind(seen, &nr.contacts[ci].coord);
					if (cached > 0 && (cached == nid[0] || cached == nid[1]))
						nr.contacts[ci].keep_distinct = true;
				}
			}
			if (topology_changed)
			{
				if (step_topo_edited)
					*step_topo_edited = true;
				_lwt_MergeEditedBox(
				    edited_box, has_edited_box, edgebox, FP_MAX(repairTol[0], repairTol[1]));
				for (int ci = 0; ci < ncross; ci++)
				{
					if (cross_geoms[ci])
					{
						lwgeom_add_bbox(cross_geoms[ci]);
						_lwt_MergeEditedBox(edited_box,
								    has_edited_box,
								    lwgeom_get_bbox(cross_geoms[ci]),
								    FP_MAX(repairTol[0], repairTol[1]));
					}
				}
			}
			if (!err && !requeued && splits_piece)
			{
				int32_t cbase = _lwt_AddLineQueueAppendContacts(queue, &nr);
				LWDEBUGF(
				    1, "Late topology check crossed %d edges, split into %u parts", ncross, nr.npieces);
				for (uint32_t pi = nr.npieces; pi > 0; pi--)
				{
					uint32_t idx = pi - 1;
					LWT_ELEMID pn0 = (idx == 0) ? nid[0] : 0;
					LWT_ELEMID pn1 = (idx == nr.npieces - 1) ? nid[1] : 0;
					int32_t pc0 = (idx == 0) ? (item ? item->contact_idx[0] : -1)
								 : (nr.pieces[idx].contact_idx[0] >= 0
									? cbase + nr.pieces[idx].contact_idx[0]
									: -1);
					int32_t pc1 = (idx == nr.npieces - 1)
							  ? (item ? item->contact_idx[1] : -1)
							  : (nr.pieces[idx].contact_idx[1] >= 0
								 ? cbase + nr.pieces[idx].contact_idx[1]
								 : -1);
					_lwt_AddLineQueuePush(
					    queue, nr.pieces[idx].geom, true, dec_done, topo_rev, pn0, pn1, pc0, pc1);
					nr.pieces[idx].geom = NULL;
				}
				_lwt_NodedResultFree(&nr, false);
				requeued = true;
			}
			else
			{
				_lwt_NodedResultFree(&nr, true);
			}
		}
		lwfree(cross_ids);
		lwfree(cross_geoms);
		lwfree(cross_edges);
		_lwt_release_edges(nearby_edges, ne);
		if (err || requeued)
			return err ? -1 : 1;
	}
	else if (nearby_edges)
	{
		_lwt_release_edges(nearby_edges, 0);
	}

	nodes = lwt_be_getNodeWithinBox2D(topo, edgebox, &nn, LWT_COL_NODE_NODE_ID | LWT_COL_NODE_GEOM, 0);
	if (nn == UINT64_MAX)
	{
		if (nodes)
			_lwt_release_nodes(nodes, 0);
		PGTOPO_BE_ERROR();
		return -1;
	}
	if (nn > 0 && nodes)
	{
		requeued = _lwt_SplitEdgeByNodeHitsAndQueue(queue, item, edge, nid, topo_rev, nodes, nn);
		_lwt_release_nodes(nodes, nn);
	}
	else if (nodes)
	{
		_lwt_release_nodes(nodes, 0);
	}

	return requeued ? 1 : 0;
}

/*
 * A component's current geometry may already have spent part of the caller's
 * tolerance. Certify a cleanup against the original input using all remaining
 * pieces and the current descendants of completed pieces. This keeps topology
 * junctions fixed while rejecting accumulated simplification error.
 * False reports a backend error; a successful call sets `certified`.
 */
static bool
_lwt_CertifyComponentCleanup(LWT_TOPOLOGY *topo,
			     const LWT_AddLineQueue *queue,
			     const LWT_EdgeHistory *history,
			     const LWGEOM *trial,
			     double tolerance,
			     bool *certified)
{
	const uint64_t max_segment_pairs = UINT64_C(100000);
	LWT_ISO_EDGE *edges = NULL;
	uint64_t nedges = 0;
	*certified = false;
	if (!queue || !queue->input || queue->count >= max_segment_pairs ||
	    (uint64_t)queue->input->points->npoints > max_segment_pairs + 1)
		return true;

	if (queue->ninput_refs)
	{
		int nids = 0;
		LWT_ELEMID *ids = _lwt_EdgeHistoryExpandRefs(history, queue->input_refs, queue->ninput_refs, &nids);
		for (int i = 0; i < nids; ++i)
			ids[i] = llabs(ids[i]);
		nedges = (uint64_t)nids;
		_lwt_sort_unique_elemids(ids, &nedges);
		if (nedges + queue->count >= max_segment_pairs)
		{
			lwfree(ids);
			return true;
		}
		uint64_t expected = nedges;
		edges = lwt_be_getEdgeById(topo, ids, &nedges, LWT_COL_EDGE_GEOM);
		lwfree(ids);
		if (nedges == UINT64_MAX)
		{
			if (edges)
				_lwt_release_edges(edges, 0);
			PGTOPO_BE_ERROR();
			return false;
		}
		if (nedges != expected || !edges)
		{
			if (edges)
				_lwt_release_edges(edges, nedges);
			return true;
		}
	}

	uint32_t ngeoms = (uint32_t)(queue->count + nedges + 1);
	LWGEOM **geoms = lwalloc(ngeoms * sizeof(*geoms));
	uint32_t next = 0;
	geoms[next++] = (LWGEOM *)trial;
	for (uint64_t i = 0; i < queue->count; ++i)
		geoms[next++] = queue->work[i].geom;
	for (uint64_t i = 0; i < nedges; ++i)
		geoms[next++] = lwline_as_lwgeom(edges[i].geom);
	LWCOLLECTION *representation = lwcollection_construct(COLLECTIONTYPE, queue->input->srid, NULL, ngeoms, geoms);
	*certified = _lwt_LineworkWithinTolerance(
	    lwline_as_lwgeom(queue->input), lwcollection_as_lwgeom(representation), tolerance, max_segment_pairs);
	/* The collection borrows the trial, queued pieces, and fetched edges. */
	lwcollection_release(representation);
	lwfree(geoms);
	if (edges)
		_lwt_release_edges(edges, nedges);
	return true;
}

/*
 * Apply late tolerance decimation and check for #5310 A-B-A reduction,
 * collapse, self-intersections, or an equal existing edge.
 * Returns true if `res` is final (edge collapsed, matched, re-queued, or failed),
 * false if the caller should proceed to topology resplit and _lwt_AddEdge.
 */
static bool
_lwt_DecimateAndCheckEdge(LWT_TOPOLOGY *topo,
			  LWT_AddLineQueue *queue,
			  const LWT_EdgeHistory *history,
			  LWT_AddLineWork *item,
			  LWLINE **edge_ptr,
			  LWGEOM **owned_tmp,
			  const LWT_ELEMID nid[2],
			  double tol,
			  bool preserve_vertices,
			  LWT_AddLineEdgeResult *res,
			  bool *decimated)
{
	LWLINE *edge = *edge_ptr;
	LWGEOM *tmp2;
	bool closed_endpoints = (nid[0] == nid[1]);

	if (!tol || (item && item->decimation_done && !preserve_vertices))
		return false;
	if (item)
		item->decimation_done = true;

	/* Preserve the certified linework while still reducing exact retraces. */
	if (!preserve_vertices)
	{
		uint32_t orig_npoints = edge->points->npoints;
		tmp2 = lwline_remove_repeated_points(edge, tol);
		LWDEBUGG(2, tmp2, "Repeated-point removed");
		*decimated = lwgeom_as_lwline(tmp2)->points->npoints < orig_npoints;
		if (*decimated)
		{
			bool certified = false;
			if (!topo || !_lwt_CertifyComponentCleanup(topo, queue, history, tmp2, tol, &certified))
			{
				lwgeom_free(tmp2);
				res->edge_id = -1;
				return true;
			}
			*decimated = certified;
		}
		if (*decimated)
		{
			edge = lwgeom_as_lwline(tmp2);
			*edge_ptr = edge;
			*owned_tmp = tmp2;
		}
		else
		{
			lwgeom_free(tmp2);
		}
	}

	/* A-B-A still contains the segment A-B. Re-queue it as an open
	 * edge so B gets normal endpoint snapping and edge handling. */
	if (closed_endpoints && edge->points->npoints == 3 &&
	    p2d_same(getPoint2d_cp(edge->points, 0), getPoint2d_cp(edge->points, edge->points->npoints - 1)))
	{
		LWLINE *open_edge = lwgeom_as_lwline(lwgeom_clone_deep(lwline_as_lwgeom(edge)));
		open_edge->points->npoints = 2;
		_lwt_AddLineQueuePush(
		    queue, lwline_as_lwgeom(open_edge), true, true, 0, nid[0], 0, item ? item->contact_idx[0] : -1, -1);
		res->requeued = true;
		return true;
	}

	/* A two-point edge whose endpoints snapped to one node is a point. */
	if (closed_endpoints && edge->points->npoints == 2)
	{
		LWDEBUG(1, "Repeated-point removed edge collapsed");
		return true;
	}

	if (*decimated)
	{
		LWCOLLECTION *pieces = NULL;
		int sn_status = _lwt_SelfNodeLineComponent(edge, &pieces);
		if (sn_status != 0)
		{
			if (sn_status < 0)
				res->edge_id = sn_status;
			else if (pieces)
			{
				static const int32_t no_cidx[2] = {-1, -1};
				_lwt_QueuePushCollectionWithPinnedEnds(
				    queue, pieces, true, 0, edge, nid, item ? item->contact_idx : no_cidx);
				res->requeued = true;
			}
			return true;
		}

		/* check if the so-decimated edge _now_ exists */
		if (!topo)
		{
			res->edge_id = -1;
			return true;
		}
		LWT_ELEMID eq_id = _lwt_GetEqualEdge(topo, edge, &res->forward);
		LWDEBUGF(1, "_lwt_GetEqualEdge returned %" LWTFMT_ELEMID, eq_id);
		if (eq_id != 0)
		{
			res->edge_id = eq_id;
			return true;
		}
	}

	return false;
}

static LWT_AddLineEdgeResult
_lwt_AddLineEdge_split(LWT_TOPOLOGY *topo,
		       LWT_AddLineQueue *queue,
		       LWT_AddLineWork *item,
		       double tol,
		       bool partial_snap,
		       const POINTARRAY *inputPoints,
		       double inputTol,
		       _lwt_NodedEndpoints *seen,
		       const LWT_SnapContext *snap,
		       uint64_t topo_rev,
		       GBOX *edited_box,
		       bool *has_edited_box,
		       bool *step_topo_edited)
{
	LWLINE *edge = lwgeom_as_lwline(item->geom);
	LWT_AddLineEdgeResult res = {.edge_id = 0, .forward = -1, .num_new_edges = 0, .requeued = false};
	LWPOINT *start_point, *end_point;
	LWGEOM *tmp = 0;
	LWT_ISO_NODE *node;
	LWT_ELEMID nid[2]; /* start_node, end_node */
	LWT_ELEMID id;     /* edge id */
	POINT4D p4d;
	uint64_t nn, i;
	int moved = 0;
	bool endpoints_changed = false;
	bool decimated = false;
	bool needs_resplit = false;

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

	double edgeTol[2];
	double localTol[2];
	double repairTol[2];
	double contactTol[2];
	double segmentTol[2];
	uint32_t segment[2];
	bool exactNodeSnap[2];

	for (uint32_t end = 0; end < 2; ++end)
	{
		LWT_EndpointRepairBudget budget = _lwt_AddLineEndpointRepairBudget(points, end, inputPoints, inputTol);
		/* A cached node still needs the segment's scale for attaching a
		 * crossed edge. At zero tolerance, retain the local budget for
		 * generic resplitting so distinct contacts are not treated as slivers. */
		bool localOnly =
		    inputTol == 0.0 && _lwt_NodedEndpointsFind(seen, getPoint2d_cp(points, endpoints[end]));
		contactTol[end] = budget.repair_tol;
		segmentTol[end] = localOnly ? 0.0 : budget.segment_tol;
		segment[end] = localOnly ? 1 : budget.segment;
		exactNodeSnap[end] = budget.exact_node_snap;
		localTol[end] = budget.local_tol;
		edgeTol[end] = localOnly ? budget.local_tol : budget.edge_tol;
		repairTol[end] = localOnly ? budget.local_tol : budget.repair_tol;
	}

	/* Both ends of a closed component represent the same node. */
	if (p2d_same(getPoint2d_cp(points, 0), getPoint2d_cp(points, last)))
	{
		edgeTol[0] = edgeTol[1] = FP_MAX(edgeTol[0], edgeTol[1]);
		localTol[0] = localTol[1] = FP_MAX(localTol[0], localTol[1]);
		repairTol[0] = repairTol[1] = FP_MAX(repairTol[0], repairTol[1]);
		contactTol[0] = contactTol[1] = FP_MAX(contactTol[0], contactTol[1]);
		segment[0] = segment[1] = segmentTol[0] >= segmentTol[1] ? segment[0] : segment[1];
	}

	for (uint32_t end = 0; end < 2; ++end)
	{
		const POINT2D *pt = getPoint2d_cp(points, endpoints[end]);
		int32_t cidx = item->contact_idx[end];
		bool keep_distinct = cidx >= 0 && queue && queue->contacts[cidx].keep_distinct;
		LWPOINT *point;
		double nodeTol;
		int mm, pointSplitEdges;

		/* Priority 1: endpoint already pinned to a topology node on a parent split. */
		if (item->pinned_nid[end] > 0)
		{
			nid[end] = item->pinned_nid[end];
			moved++;
			continue;
		}

		bool crossingChanged = false;
		mm = 0;
		pointSplitEdges = 0;
		nid[end] = 0;

		/* The coordinate cache may still map a late crossing to the parent endpoint. */
		LWT_ELEMID seen_nid = keep_distinct ? 0 : _lwt_NodedEndpointsFind(seen, pt);

		/* Priority 2: reuse cached contact resolution or resolve exact proper crossings. */
		if (cidx >= 0 && queue)
		{
			LWT_NodedContact *head = &queue->contacts[cidx];
			if (head->resolved_node > 0)
			{
				nid[end] = head->resolved_node;
				moved++;
				continue;
			}

			LWT_ELEMID resolved_nid = seen_nid;
			bool multi_edge_cluster = false;
			bool exact_contact = false;
			if (!resolved_nid && !head->preserve_xy)
			{
				uint64_t ncluster = 0;
				LWPOINT *probe = lwline_get_lwpoint(edge, endpoints[end]);
				LWT_ISO_EDGE *cluster_edges = lwt_be_getEdgeWithinDistance2D(
				    topo, probe, repairTol[end], &ncluster, LWT_COL_EDGE_EDGE_ID, 2);
				lwpoint_free(probe);
				if (cluster_edges)
					_lwt_release_edges(cluster_edges, ncluster == UINT64_MAX ? 0 : ncluster);
				if (ncluster == UINT64_MAX)
				{
					PGTOPO_BE_ERROR();
					res.edge_id = -1;
					return res;
				}
				if (ncluster > 1)
				{
					/* At explicit zero, a rounded proper crossing can
					 * still be exact on the stored edge alone. Check
					 * that segment after resolving its split history. */
					exact_contact =
					    head->is_proper_cross && head->next_same_pt < 0 &&
					    P2D_SAME_STRICT(&head->coord, pt) &&
					    (inputTol == 0.0 ||
					     lwt_pt_on_segment_exact(getPoint2d_cp(inputPoints, segment[end] - 1),
								     getPoint2d_cp(inputPoints, segment[end]),
								     pt));
					multi_edge_cluster = !exact_contact;
				}
			}

			bool contactChanged = false;
			bool contacts_attached = true;
			int contactSplitEdges = 0;
			int err_ret = 0;

			for (int32_t ci = cidx; !multi_edge_cluster && ci >= 0; ci = queue->contacts[ci].next_same_pt)
			{
				LWT_NodedContact *c = &queue->contacts[ci];
				if (!c->is_proper_cross || c->edge_id <= 0)
					continue;
				if (resolved_nid <= 0)
				{
					int rsplits = 0;
					bool rchanged = false;
					LWT_ELEMID rnid = _lwt_SplitEdgeAtContactSegment(
					    topo,
					    c,
					    (keep_distinct || exact_contact) ? 0.0 : localTol[end],
					    exact_contact,
					    snap,
					    &rsplits,
					    &rchanged);
					if (rnid < 0)
					{
						err_ret = -1;
						break;
					}
					if (rnid > 0)
					{
						resolved_nid = rnid;
						contactSplitEdges += rsplits;
						if (rchanged)
							contactChanged = true;
					}
					else
						contacts_attached = false;
				}
				else
				{
					int esplits = 0;
					bool echanged = false;
					int eret = _lwt_EnsureContactEdgeSplitAtNode(
					    topo, resolved_nid, c, snap, contactTol[end], &esplits, &echanged);
					if (eret < 0)
					{
						err_ret = -1;
						break;
					}
					if (!eret)
						contacts_attached = false;
					contactSplitEdges += esplits;
					if (echanged)
						contactChanged = true;
				}
			}

			if (!err_ret && head->preserve_xy && !resolved_nid && head->is_proper_cross &&
			    head->next_same_pt < 0 && queue && queue->contacts && contactTol[end] > 0.0)
			{
				/* Sub-ULP pinches between two edges sharing a node within
				 * minToleranceDouble cannot be split separately in float64;
				 * check read-only before mutating an adjacent contact so a
				 * premature split cannot detach the shared node. */
				double pinch_tol =
				    _lwt_minToleranceDouble(FP_MAX(fabs(head->coord.x), fabs(head->coord.y)));
				if (pinch_tol > contactTol[end])
					pinch_tol = contactTol[end];
				double pinch_tol2 = pinch_tol * pinch_tol;
				LWT_ISO_EDGE *he = NULL;
				uint32_t hseg = 0;
				int hfetch = _lwt_FetchContactEdge(topo, head, snap->history, false, &he, &hseg);
				if (hfetch < 0)
				{
					err_ret = -1;
				}
				else if (hfetch > 0)
				{
					LWT_ELEMID shared_nid = 0;
					LWT_NodedContact *shared_peer = NULL;
					double best_d2 = pinch_tol2;
					for (uint32_t oi = 0; oi < queue->ncontacts && !err_ret; ++oi)
					{
						LW_ON_INTERRUPT({
							err_ret = -1;
							break;
						});
						LWT_NodedContact *o = &queue->contacts[oi];
						if (oi == (uint32_t)cidx || !_lwt_SameInputSeg(o, head) ||
						    !o->is_proper_cross || o->edge_id <= 0 ||
						    o->edge_id == head->edge_id)
							continue;
						if (distance2d_sqr_pt_pt(&o->coord, &head->coord) > pinch_tol2 ||
						    !_lwt_PointsAdjacentInFloat64(&head->coord, &o->coord))
							continue;
						LWT_ISO_EDGE *oe = NULL;
						uint32_t oseg = 0;
						int ofetch =
						    _lwt_FetchContactEdge(topo, o, snap->history, false, &oe, &oseg);
						if (ofetch < 0)
						{
							err_ret = -1;
							break;
						}
						if (ofetch == 0)
							continue;
						LWT_ELEMID cands[2] = {he->start_node, he->end_node};
						for (uint32_t ci = 0; ci < 2 && !err_ret; ++ci)
						{
							LWT_ELEMID sn = cands[ci];
							if (sn <= 0 || (ci == 1 && sn == cands[0]))
								continue;
							if (sn != oe->start_node && sn != oe->end_node)
								continue;
							bool h_inc = (sn == he->start_node && hseg == 0) ||
								     (sn == he->end_node &&
								      hseg + 2 == he->geom->points->npoints);
							bool o_inc = (sn == oe->start_node && oseg == 0) ||
								     (sn == oe->end_node &&
								      oseg + 2 == oe->geom->points->npoints);
							if (!h_inc || !o_inc)
								continue;
							uint64_t nn = 1;
							LWT_ISO_NODE *snode =
							    lwt_be_getNodeById(topo, &sn, &nn, LWT_COL_NODE_ALL);
							if (nn == UINT64_MAX)
							{
								if (snode)
									_lwt_release_nodes(snode, 0);
								PGTOPO_BE_ERROR();
								err_ret = -1;
								break;
							}
							if (nn == 1 && snode && snode[0].geom)
							{
								const POINT2D *sp =
								    getPoint2d_cp(snode[0].geom->point, 0);
								double dh2 = distance2d_sqr_pt_pt(&head->coord, sp);
								double do2 = distance2d_sqr_pt_pt(&o->coord, sp);
								if (dh2 <= best_d2 && do2 <= pinch_tol2)
								{
									best_d2 = dh2;
									shared_nid = sn;
									shared_peer = o;
								}
							}
							if (snode)
								_lwt_release_nodes(snode, nn);
						}
						_lwt_release_edges(oe, 1);
					}
					_lwt_release_edges(he, 1);
					if (!err_ret && shared_nid > 0)
					{
						/* Both edges already terminate at shared_nid. */
						resolved_nid = shared_nid;
						contacts_attached = true;
						if (shared_peer && shared_peer->resolved_node == 0 &&
						    shared_peer->next_same_pt < 0)
						{
							shared_peer->resolved_node = shared_nid;
							_lwt_NodedEndpointsAdd(seen, &shared_peer->coord, shared_nid);
						}
					}
				}
			}
			if (!err_ret && head->preserve_xy && !resolved_nid && head->is_proper_cross &&
			    head->next_same_pt < 0 && queue && queue->contacts)
			{
				/* An adjacent separated crossing on the same input segment can block
				 * this split until it moves first (e.g. reversed traversal). */
				for (uint32_t oi = 0; oi < queue->ncontacts && !resolved_nid; ++oi)
				{
					LW_ON_INTERRUPT({
						err_ret = -1;
						break;
					});
					LWT_NodedContact *o = &queue->contacts[oi];
					if (oi == (uint32_t)cidx || !_lwt_SameInputSeg(o, head) ||
					    !o->is_proper_cross || !o->preserve_xy || o->edge_id <= 0 ||
					    o->edge_id == head->edge_id || o->resolved_node > 0 ||
					    o->next_same_pt >= 0 || p2d_same(&o->coord, &head->coord))
						continue;
					if (distance2d_sqr_pt_pt(&o->coord, pt) > contactTol[end] * contactTol[end])
						continue;
					bool is_tail = false;
					for (uint32_t ti = 0; ti < queue->ncontacts; ++ti)
					{
						if (queue->contacts[ti].next_same_pt == (int32_t)oi)
						{
							is_tail = true;
							break;
						}
					}
					if (is_tail)
						continue;
					int rsplits = 0;
					bool rchanged = false;
					LWT_ELEMID onid = _lwt_SplitEdgeAtContactSegment(
					    topo, o, 0.0, false, snap, &rsplits, &rchanged);
					if (onid < 0)
					{
						err_ret = -1;
						break;
					}
					if (onid <= 0)
						continue;
					o->resolved_node = onid;
					contactSplitEdges += rsplits;
					if (rchanged)
						contactChanged = true;
					rsplits = 0;
					rchanged = false;
					LWT_ELEMID rnid = _lwt_SplitEdgeAtContactSegment(
					    topo, head, 0.0, false, snap, &rsplits, &rchanged);
					if (rnid < 0)
					{
						err_ret = -1;
						break;
					}
					if (rnid > 0)
					{
						resolved_nid = rnid;
						contacts_attached = true;
						contactSplitEdges += rsplits;
						if (rchanged)
							contactChanged = true;
					}
				}
			}
			if (!err_ret && head->preserve_xy && !resolved_nid)
			{
				/* Fall through to Priority 3 with crossing/endpoint target
				 * search or local node snapping instead of aborting. */
				keep_distinct = false;
			}
			if (err_ret < 0)
			{
				res.edge_id = -1;
				return res;
			}
			res.num_new_edges += contactSplitEdges;
			if (contactSplitEdges > 0 || contactChanged)
			{
				if (step_topo_edited)
					*step_topo_edited = true;
				GBOX ptbox = {.xmin = pt->x, .xmax = pt->x, .ymin = pt->y, .ymax = pt->y};
				_lwt_MergeEditedBox(edited_box, has_edited_box, &ptbox, FP_MAX(repairTol[end], tol));
			}
			if (resolved_nid > 0)
			{
				nid[end] = resolved_nid;
				/* The coordinate cache selects an endpoint node. Only skip
				 * the contact chain on a later piece after every attempted
				 * contact was attached. `moved` below also forces this piece
				 * through _lwt_ResplitAgainstTopology before insertion. */
				if (contacts_attached)
					head->resolved_node = resolved_nid;
				_lwt_NodedEndpointsAdd(seen, pt, resolved_nid);
				moved++;
				LWDEBUGF(1,
					 "contact-resolved node for endpoint %u: %" LWTFMT_ELEMID " (split %d edges)",
					 end,
					 nid[end],
					 contactSplitEdges);
				continue;
			}
		}

		nid[end] = seen_nid;
		if (nid[end])
		{
			/* Re-snap: the node may have been projected onto an edge. */
			moved++;
			continue;
		}

		/* Priority 3: generic endpoint search / creation. */
		point = lwline_get_lwpoint(edge, endpoints[end]);

		/* An exact contact wins over the drift repair radius. */
		if (edgeTol[end] > localTol[end] &&
		    (lwt_be_ExistsCoincidentNode(topo, point) || lwt_be_ExistsEdgeIntersectingPoint(topo, point)))
			edgeTol[end] = localTol[end];

		crossingChanged = false;
		mm = 0;
		pointSplitEdges = 0;
		nid[end] = 0;
		LWT_SnapContext endpoint = *snap;
		endpoint.allow_endpoint_targets = !exactNodeSnap[end];
		if (!exactNodeSnap[end] && cidx >= 0 && queue && queue->contacts[cidx].is_proper_cross &&
		    queue->contacts[cidx].next_same_pt < 0 && p2d_same(pt, &queue->contacts[cidx].coord))
		{
			endpoint.crossing = &queue->contacts[cidx];
			endpoint.crossing_adj = getPoint2d_cp(points, end == 0 ? 1 : last - 1);
		}
		if (!keep_distinct && edgeTol[end] > localTol[end])
			nid[end] = _lwt_AddCrossingPoint(topo,
							 inputPoints,
							 seen,
							 segment[end],
							 point,
							 localTol[end],
							 edgeTol[end],
							 &endpoint,
							 &mm,
							 &pointSplitEdges,
							 &crossingChanged);
		if (!nid[end])
		{
			nodeTol = keep_distinct || exactNodeSnap[end] ? 0.0 : localTol[end];
			/* A line endpoint (including one already projected during overlay)
			 * may attach to the nearest edge. Proximity alone does not make
			 * other edges participants in this split. */
			endpoint.nearest_only = cidx < 0;
			nid[end] = _lwt_AddPoint(
			    topo, point, nodeTol, localTol[end], &endpoint, false, NULL, &mm, &pointSplitEdges);
		}
		lwpoint_free(point);
		if (nid[end] == -1)
		{
			res.edge_id = -1;
			return res; /* lwerror should have been called */
		}
		_lwt_NodedEndpointsAdd(seen, pt, nid[end]);
		if (cidx >= 0 && queue)
			queue->contacts[cidx].resolved_node = nid[end];
		res.num_new_edges += pointSplitEdges;
		if (pointSplitEdges > 0 || crossingChanged)
		{
			needs_resplit = true;
			if (step_topo_edited)
				*step_topo_edited = true;
			GBOX ptbox = {.xmin = pt->x, .xmax = pt->x, .ymin = pt->y, .ymax = pt->y};
			_lwt_MergeEditedBox(edited_box, has_edited_box, &ptbox, FP_MAX(repairTol[end], tol));
		}
		if (cidx >= 0 && queue && queue->contacts[cidx].is_proper_cross)
			needs_resplit = true;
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
		POINT2D old_start, old_end, new_start, new_end;

		LWDEBUG(1, "Matching line endpoints to their nodes");

		nn = nid[0] == nid[1] ? 1 : 2;
		node = lwt_be_getNodeById(topo, nid, &nn, LWT_COL_NODE_NODE_ID | LWT_COL_NODE_GEOM);
		if (nn == UINT64_MAX)
		{
			if (node)
				_lwt_release_nodes(node, 0);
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
			if (node)
				_lwt_release_nodes(node, nn);
			lwerror(
			    "Could not find just-added nodes % " LWTFMT_ELEMID " and %" LWTFMT_ELEMID, nid[0], nid[1]);
			res.edge_id = -1;
			return res;
		}

		getPoint2d_p(edge->points, 0, &old_start);
		getPoint2d_p(edge->points, edge->points->npoints - 1, &old_end);

		/* snap */

		getPoint4d_p(start_point->point, 0, &p4d);
		lwline_setPoint4d(edge, 0, &p4d);

		getPoint4d_p(end_point->point, 0, &p4d);
		lwline_setPoint4d(edge, edge->points->npoints - 1, &p4d);

		if (node)
			_lwt_release_nodes(node, nn);

		getPoint2d_p(edge->points, 0, &new_start);
		getPoint2d_p(edge->points, edge->points->npoints - 1, &new_end);
		endpoints_changed = !P2D_SAME_STRICT(&old_start, &new_start) || !P2D_SAME_STRICT(&old_end, &new_end);
	}

	if (moved)
	{
		LWDEBUGG(1, lwline_as_lwgeom(edge), "Snapped after drifted endpoints snap");

		if (endpoints_changed)
		{
			LWCOLLECTION *pieces = NULL;
			int sn_status;
			lwgeom_refresh_bbox(lwline_as_lwgeom(edge));
			sn_status = _lwt_SelfNodeLineComponent(edge, &pieces);
			if (sn_status < 0)
			{
				res.edge_id = -1;
				return res;
			}
			if (sn_status > 0)
			{
				if (pieces)
				{
					_lwt_QueuePushCollectionWithPinnedEnds(queue,
									       pieces,
									       item->decimation_done,
									       item->checked_topo_rev,
									       edge,
									       nid,
									       item->contact_idx);
					res.requeued = true;
				}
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
				return res;
			}
		}
	}

	/* check if the so-snapped edge _now_ exists */
	id = _lwt_GetEqualEdge(topo, edge, &res.forward);
	LWDEBUGF(1, "_lwt_GetEqualEdge returned %" LWTFMT_ELEMID, id);
	if (id)
	{
		res.edge_id = id;
		return res;
	}

	/* No previously existing edge was found, we'll check after
	 * decimating, if a tolerance was given.
	 * Passing 0.0 here instead of tol breaks #4757 and #5310 (rejected),
	 * and moving decimation before _lwt_GetEqualEdge would drop vertices
	 * from existing equal edges; so keep it here and re-node if it edits
	 * the geometry. */
	bool finished = _lwt_DecimateAndCheckEdge(
	    topo, queue, snap->history, item, &edge, &tmp, nid, tol, partial_snap, &res, &decimated);

	/*
	 * After endpoint snapping (`moved`, even if endpoints_changed is false
	 * because Step 2.2 lwgeom_snap may have pulled the component across edges
	 * outside Step 2.0's initial nearby set) or late decimation or an earlier
	 * component's overlapping topology edit, re-node against the current topology
	 * before calling _lwt_AddEdge.
	 */
	lwgeom_refresh_bbox(lwline_as_lwgeom(edge));
	const GBOX *edgebox = lwgeom_get_bbox(lwline_as_lwgeom(edge));
	bool overlap_edited =
	    (*has_edited_box && item->checked_topo_rev < topo_rev && edgebox && gbox_overlaps_2d(edgebox, edited_box));
	if (!finished && (moved || decimated || endpoints_changed || overlap_edited || needs_resplit))
	{
		int resplit = _lwt_ResplitAgainstTopology(topo,
							  queue,
							  seen,
							  item,
							  edge,
							  nid,
							  repairTol,
							  inputTol == 0.0,
							  snap,
							  topo_rev,
							  edited_box,
							  has_edited_box,
							  &res.num_new_edges,
							  step_topo_edited);
		if (resplit != 0)
		{
			if (resplit < 0)
				res.edge_id = resplit;
			else
				res.requeued = true;
			finished = true;
		}
	}

	/* The repair distance follows the input segment scale and can exceed
	 * the gap between two distinguishable crossings. Check the incident
	 * rings after insertion instead of refusing from the distance alone. */
	int32_t face_check_contact = -1;
	if (!finished && snap->split_faces && tol == 0.0 && edge->points->npoints == 2 && item->contact_idx[0] >= 0 &&
	    item->contact_idx[1] >= 0)
	{
		const LWT_NodedContact *start_contact = &queue->contacts[item->contact_idx[0]];
		const LWT_NodedContact *end_contact = &queue->contacts[item->contact_idx[1]];
		const POINT2D *start = getPoint2d_cp(edge->points, 0);
		const POINT2D *end = getPoint2d_cp(edge->points, 1);
		if (start_contact->is_proper_cross && end_contact->is_proper_cross &&
		    start_contact->edge_id != end_contact->edge_id &&
		    (start_contact->keep_distinct || end_contact->keep_distinct) &&
		    distance2d_pt_pt(start, end) <= FP_MAX(repairTol[0], repairTol[1]))
			face_check_contact = item->contact_idx[start_contact->keep_distinct ? 0 : 1];
	}

	if (!finished)
	{
		/* No previously existing edge was found, we'll add one */
		id = _lwt_AddEdge(topo,
				  nid[0],
				  nid[1],
				  edge,
				  0,
				  snap->split_faces ? LWT_FACE_SPLIT_MOD_SHORTER : LWT_FACE_SPLIT_NONE);
		LWDEBUGF(1, "_lwt_AddEdge returned %" LWTFMT_ELEMID, id);
		if (id == -1)
			res.edge_id = id;
		else
		{
			if (snap->history)
				_lwt_EdgeHistoryRecordCreated(snap->history, id);
			if (face_check_contact >= 0)
				_lwt_AddLineTrackFaceCheck(queue, snap->history, id, face_check_contact);
			if (step_topo_edited)
				*step_topo_edited = true;
			_lwt_MergeEditedBox(edited_box,
					    has_edited_box,
					    lwgeom_get_bbox(lwline_as_lwgeom(edge)),
					    FP_MAX(repairTol[0], repairTol[1]));
			res.num_new_edges++;
			res.forward = 1;
			res.edge_id = id;
		}
	}

	if (tmp)
		lwgeom_free(tmp); /* possibly takes "edge" down with it */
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
	LWT_ELEMID edge_id;
	uint32_t edge_node_idx;
	uint32_t edge_seg;
	const POINTARRAY *crossed; /* Borrowed. NULL for a touch or overlap. */
	double alternate;          /* Other rounding of the dominant ordinate for a proper crossing. */
	bool preserve_xy;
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
	int ei;
	uint32_t seg;
} lwt_cross_seg;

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

typedef struct {
	bool initialized;
	uint32_t cached_seg;
	mpq_t px0, py0, px1, py1, dpx, dpy;
	mpq_t qx0, qy0, qx1, qy1, dqx, dqy, rx, ry, denom, num, coord;
} lwt_seg_mpq_cache;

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

/* Interpolate before rounding t. Even 5 * (1/5) can otherwise
 * disagree with the ordinate of an existing node. */
double
_lwt_interpolate_ordinate(double a, double b, const mpq_t t)
{
	if (a == b)
		return a;
	if (!isfinite(a) || !isfinite(b))
		return a + b;

	mpq_t start, value;
	mpq_inits(start, value, NULL);
	mpq_set_d(start, a);
	mpq_set_d(value, b);
	mpq_sub(value, value, start);
	mpq_mul(value, value, t);
	mpq_add(value, value, start);
	double result = _lwt_mpq_round_nearest(value, NULL, NULL);
	mpq_clears(start, value, NULL);
	return result;
}

uint32_t
_lwt_segment_contacts(const POINT4D *start,
		      const POINT4D *end,
		      const POINT2D *c,
		      const POINT2D *d,
		      LWT_SEGMENT_CONTACT contacts[2],
		      bool *exact)
{
	const POINT2D *a = (const POINT2D *)start, *b = (const POINT2D *)end;
	POINT2D points[2];
	GBOX box = _lwt_segment_box(a, b);
	if (!_lwt_box_meets_segment(&box, c, d))
		return 0;
	int kind = lwt_segment_intersection_in_box(a, b, c, d, points, points);
	if (kind == LWSEG_INTERSECT_NONE)
		return 0;

	uint32_t count = kind == LWSEG_INTERSECT_OVERLAP ? 2 : 1;
	*exact = true;
	mpq_t t;
	mpq_init(t);
	if (kind == LWSEG_INTERSECT_CROSS)
	{
		lwt_seg_mpq_cache cache = {0};
		double xl, xh, yl, yh;
		_lwt_segment_cross_point_exact_cached(&cache, 0, a, b, c, d, t, points, &xl, &xh, &yl, &yh);
		_lwt_seg_mpq_cache_clear(&cache);
		*exact = xl == xh && yl == yh;
	}
	for (uint32_t i = 0; i < count; i++)
	{
		if (kind != LWSEG_INTERSECT_CROSS)
			_lwt_point_param_exact(a, b, &points[i], t);
		double z = start->z;
		if (!isfinite(z) || !isfinite(end->z))
			z = NAN;
		else
			z = _lwt_interpolate_ordinate(z, end->z, t);
		contacts[i] =
		    (LWT_SEGMENT_CONTACT){{points[i].x, points[i].y, z, 0}, _lwt_mpq_round_nearest(t, NULL, NULL)};
	}
	mpq_clear(t);
	return count;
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

/* Two cuts can be well separated along the input, yet each be
 * within the repair radius of the other stored segment. Avoid pulling
 * disjoint segments together. Keep the ordinary co-snap for offsets
 * below the resolution of the input segment (#5722). */
static bool
_lwt_distinct_crossings(const POINTARRAY *pa, const lwt_exact_split *a, const lwt_exact_split *b)
{
	if (!a->crossed || !b->crossed || a->edge_id == b->edge_id || mpq_equal(a->t, b->t))
		return false;
	const POINT2D *p = getPoint2d_cp(pa, a->seg), *q = getPoint2d_cp(pa, a->seg + 1);
	if (distance2d_pt_pt(&a->pt, &b->pt) <= DBL_EPSILON * distance2d_pt_pt(p, q))
		return false;
	const POINT2D *a0 = getPoint2d_cp(a->crossed, a->edge_seg), *a1 = getPoint2d_cp(a->crossed, a->edge_seg + 1);
	const POINT2D *b0 = getPoint2d_cp(b->crossed, b->edge_seg), *b1 = getPoint2d_cp(b->crossed, b->edge_seg + 1);
	double tol = _lwt_AddLineEndpointRepairTol(&a->pt, &b->pt, 0, false);
	POINT2D unused;
	return distance2d_sqr_pt_seg(&a->pt, b0, b1) < tol * tol && distance2d_sqr_pt_seg(&b->pt, a0, a1) < tol * tol &&
	       lwt_segment_intersection_exact(a0, a1, b0, b1, &unused) == LWSEG_INTERSECT_NONE;
}

/* Distinct cuts through a thin face can round to the same XY. In exact
 * parameter order choose the outer bracketing doubles, without passing
 * another cut. At most one more event fits at the original point. */
static void
_lwt_separate_crossings(const POINTARRAY *pa, lwt_exact_split *splits, size_t count)
{
	lwt_exact_split *previous = NULL;
	for (size_t i = 0; i < count;)
	{
		lwt_exact_split *a = &splits[i++];
		while (i < count && splits[i].seg == a->seg && p2d_same(&a->pt, &splits[i].pt))
			++i;
		lwt_exact_split *b = &splits[i - 1];
		if (a == b)
		{
			if (previous && previous->seg == a->seg && _lwt_distinct_crossings(pa, previous, a))
				previous->preserve_xy = a->preserve_xy = true;
			previous = a;
			continue;
		}
		previous = NULL;
		if (b - a > 2 || !a->crossed || !b->crossed || a->edge_id == b->edge_id || mpq_equal(a->t, b->t))
			continue;
		if (b - a == 2 && (!a[1].crossed || a[1].edge_id == a->edge_id || a[1].edge_id == b->edge_id ||
				   mpq_equal(a[1].t, a->t) || mpq_equal(a[1].t, b->t)))
			continue;
		const POINT2D *p0 = getPoint2d_cp(pa, a->seg), *p1 = getPoint2d_cp(pa, a->seg + 1);
		const POINT2D *prev = a > splits && a[-1].seg == a->seg ? &a[-1].pt : p0;
		const POINT2D *next = i < count && b[1].seg == a->seg ? &b[1].pt : p1;
		bool x = fabs(p1->x - p0->x) >= fabs(p1->y - p0->y);
		bool increasing = x ? p0->x < p1->x : p0->y < p1->y;
		double start = x ? prev->x : prev->y, end = x ? next->x : next->y;
		double *first = x ? &a->pt.x : &a->pt.y, *last = x ? &b->pt.x : &b->pt.y;
		double first_cut = increasing ? FP_MIN(*first, a->alternate) : FP_MAX(*first, a->alternate);
		double last_cut = increasing ? FP_MAX(*last, b->alternate) : FP_MIN(*last, b->alternate);
		bool hit_start = start == first_cut &&
				 (prev == p0 || a[-1].crossed || (x ? prev->y != a->pt.y : prev->x != a->pt.x));
		bool hit_end =
		    end == last_cut && (next == p1 || b[1].crossed || (x ? next->y != b->pt.y : next->x != b->pt.x));
		/* When a pair competes for one interior slot adjacent to a fixed
		 * segment endpoint, reserve that endpoint and step one more ULP inward. */
		bool hit_seg_start = hit_start && prev == p0;
		bool hit_seg_end = hit_end && next == p1;
		if (b - a == 1 && (hit_seg_start || hit_seg_end) && !(hit_seg_start && hit_seg_end))
		{
			double dir = increasing ? INFINITY : -INFINITY;
			if (hit_seg_start)
			{
				first_cut = *first;
				last_cut = nextafter(*last, dir);
			}
			else
			{
				first_cut = nextafter(*first, -dir);
				last_cut = *last;
			}
			hit_start = start == first_cut;
			hit_end = end == last_cut;
		}
		if (increasing ? !(start <= first_cut && first_cut < last_cut && last_cut <= end)
			       : !(start >= first_cut && first_cut > last_cut && last_cut >= end))
			continue;
		/* A cut can share XY with a fixed touch at an existing node. */
		if (hit_start || hit_end)
			continue;
		if (b - a == 2 && (first_cut == *first || last_cut == *last))
			continue;
		*first = first_cut;
		*last = last_cut;
		for (lwt_exact_split *cut = a; cut <= b; ++cut)
			cut->preserve_xy = true;
	}
}

static bool
_lwt_SeparatedCrossingIsSafe(const POINT2D *cand,
			     const lwt_exact_split *sp,
			     const POINT2D *prev,
			     LWT_ELEMID prev_eid,
			     const POINT2D *next,
			     LWT_ELEMID next_eid,
			     LWGEOM **edges,
			     int nedges,
			     const LWT_ELEMID *edge_ids)
{
	const POINT2D *q0 = getPoint2d_cp(sp->crossed, sp->edge_seg);
	const POINT2D *q1 = getPoint2d_cp(sp->crossed, sp->edge_seg + 1);
	double hminx = FP_MIN(FP_MIN(q0->x, q1->x), cand->x);
	double hmaxx = FP_MAX(FP_MAX(q0->x, q1->x), cand->x);
	double hminy = FP_MIN(FP_MIN(q0->y, q1->y), cand->y);
	double hmaxy = FP_MAX(FP_MAX(q0->y, q1->y), cand->y);
	double pminx = FP_MIN(FP_MIN(prev->x, next->x), cand->x);
	double pmaxx = FP_MAX(FP_MAX(prev->x, next->x), cand->x);
	double pminy = FP_MIN(FP_MIN(prev->y, next->y), cand->y);
	double pmaxy = FP_MAX(FP_MAX(prev->y, next->y), cand->y);
	POINT2D ip;

	for (int ei = 0; ei < nedges; ++ei)
	{
		LWT_ELEMID oeid = edge_ids ? edge_ids[ei] : 0;
		if (oeid == sp->edge_id)
			continue;
		const LWLINE *eline = lwgeom_as_lwline(edges[ei]);
		if (!eline || !eline->points || eline->points->npoints < 2)
			continue;
		const POINTARRAY *epa = eline->points;
		for (uint32_t j = 0; j + 1 < epa->npoints; ++j)
		{
			const POINT2D *o0 = getPoint2d_cp(epa, j);
			const POINT2D *o1 = getPoint2d_cp(epa, j + 1);
			if (P2D_SAME_STRICT(o0, o1))
				continue;
			double ominx = FP_MIN(o0->x, o1->x), omaxx = FP_MAX(o0->x, o1->x);
			double ominy = FP_MIN(o0->y, o1->y), omaxy = FP_MAX(o0->y, o1->y);
			if (!(omaxx < hminx || ominx > hmaxx || omaxy < hminy || ominy > hmaxy))
			{
				int k1 = lwt_segment_intersection_exact(q0, cand, o0, o1, &ip);
				int k2 = lwt_segment_intersection_exact(cand, q1, o0, o1, &ip);
				if (k1 == LWSEG_INTERSECT_CROSS || k1 == LWSEG_INTERSECT_OVERLAP ||
				    k2 == LWSEG_INTERSECT_CROSS || k2 == LWSEG_INTERSECT_OVERLAP)
					return false;
				if (P2D_SAME_STRICT(o0, q0) || P2D_SAME_STRICT(o1, q0))
				{
					const POINT2D *far = P2D_SAME_STRICT(o0, q0) ? o1 : o0;
					int orig = lwt_segment_side_robust(q0, q1, far);
					if (orig != 0 && lwt_segment_side_robust(q0, cand, far) != orig)
						return false;
				}
				if (P2D_SAME_STRICT(o0, q1) || P2D_SAME_STRICT(o1, q1))
				{
					const POINT2D *far = P2D_SAME_STRICT(o0, q1) ? o1 : o0;
					int orig = lwt_segment_side_robust(q1, q0, far);
					if (orig != 0 && lwt_segment_side_robust(q1, cand, far) != orig)
						return false;
				}
			}
			if (!(omaxx < pminx || ominx > pmaxx || omaxy < pminy || ominy > pmaxy))
			{
				if (oeid != prev_eid &&
				    lwt_segment_intersection_exact(prev, cand, o0, o1, &ip) == LWSEG_INTERSECT_CROSS)
					return false;
				if (oeid != next_eid &&
				    lwt_segment_intersection_exact(cand, next, o0, o1, &ip) == LWSEG_INTERSECT_CROSS)
					return false;
			}
		}
	}
	return true;
}

static bool
_lwt_RefineSeparatedCrossings(const POINTARRAY *pa,
			      LWGEOM **edges,
			      int nedges,
			      const LWT_ELEMID *edge_ids,
			      lwt_exact_split *splits,
			      size_t count)
{
	if (!edges || nedges <= 0)
		return true;
	for (size_t i = 0; i < count; ++i)
	{
		LW_ON_INTERRUPT(return false);
		lwt_exact_split *sp = &splits[i];
		if (!sp->preserve_xy || !sp->crossed || sp->edge_seg + 1 >= sp->crossed->npoints)
			continue;
		const POINT2D *q0 = getPoint2d_cp(sp->crossed, sp->edge_seg);
		const POINT2D *q1 = getPoint2d_cp(sp->crossed, sp->edge_seg + 1);
		if (P2D_SAME_STRICT(&sp->pt, q0) || P2D_SAME_STRICT(&sp->pt, q1))
			continue;
		const POINT2D *p0 = getPoint2d_cp(pa, sp->seg);
		const POINT2D *p1 = getPoint2d_cp(pa, sp->seg + 1);
		const POINT2D *prev = i > 0 && splits[i - 1].seg == sp->seg ? &splits[i - 1].pt : p0;
		const POINT2D *next = i + 1 < count && splits[i + 1].seg == sp->seg ? &splits[i + 1].pt : p1;
		LWT_ELEMID prev_eid = i > 0 && splits[i - 1].seg == sp->seg ? splits[i - 1].edge_id : 0;
		LWT_ELEMID next_eid = i + 1 < count && splits[i + 1].seg == sp->seg ? splits[i + 1].edge_id : 0;
		if (_lwt_SeparatedCrossingIsSafe(&sp->pt, sp, prev, prev_eid, next, next_eid, edges, nedges, edge_ids))
			continue;
		LWT_CrossingTarget cands[2];
		size_t ncands = _lwt_CrossingTargets(&sp->pt, sp->crossed, cands);
		double tol = _lwt_minToleranceDouble(FP_MAX(fabs(sp->pt.x), fabs(sp->pt.y)));
		double best_dist = DBL_MAX;
		POINT2D best_pt = sp->pt;
		bool found = false;
		bool xdom = fabs(p1->x - p0->x) >= fabs(p1->y - p0->y);
		bool increasing = xdom ? p0->x < p1->x : p0->y < p1->y;
		for (size_t c = 0; c < ncands; ++c)
		{
			const POINT2D *pt = &cands[c].pt;
			if (cands[c].distance > tol || cands[c].distance >= best_dist || P2D_SAME_STRICT(pt, q0) ||
			    P2D_SAME_STRICT(pt, q1) || P2D_SAME_STRICT(pt, prev) || P2D_SAME_STRICT(pt, next))
				continue;
			double lo = xdom ? prev->x : prev->y, mid = xdom ? pt->x : pt->y, hi = xdom ? next->x : next->y;
			if (increasing ? !(lo <= mid && mid <= hi) : !(lo >= mid && mid >= hi))
				continue;
			if (!_lwt_SeparatedCrossingIsSafe(
				pt, sp, prev, prev_eid, next, next_eid, edges, nedges, edge_ids))
				continue;
			best_dist = cands[c].distance;
			best_pt = *pt;
			found = true;
		}
		if (found)
			sp->pt = best_pt;
	}
	return true;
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
		      const POINT2D *pt,
		      LWT_ELEMID edge_id,
		      uint32_t edge_node_idx,
		      uint32_t edge_seg,
		      const POINTARRAY *crossed)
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
	sp->edge_id = edge_id;
	sp->edge_node_idx = edge_node_idx;
	sp->edge_seg = edge_seg;
	sp->crossed = crossed;
	sp->preserve_xy = false;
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
_lwt_push_cross_seg(lwt_cross_seg **arr,
		    size_t *n,
		    size_t *cap,
		    const POINT2D *q0,
		    const POINT2D *q1,
		    int ei,
		    uint32_t seg)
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
	(*arr)[*n].ei = ei;
	(*arr)[*n].seg = seg;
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
				_lwt_push_exact_split(splits, nsplits, splits_cap, s, t_val, q0, 0, 0, 0, NULL);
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
				_lwt_push_exact_split(splits, nsplits, splits_cap, s, t_val, q1, 0, 0, 0, NULL);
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
		_lwt_push_exact_split(splits, nsplits, splits_cap, s, t_val, ipoint, 0, 0, 0, NULL);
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
_lwt_AttachContactToSlot(LWT_NodedResult *nr,
			 int32_t *slot,
			 uint32_t input_seg,
			 const POINT2D *input_a,
			 const POINT2D *input_b,
			 LWT_ELEMID edge_id,
			 uint32_t edge_node_idx,
			 uint32_t edge_seg,
			 const POINT2D *coord,
			 bool is_proper_cross,
			 bool preserve_xy)
{
	int32_t cidx;
	if (!nr || !is_proper_cross || edge_id <= 0)
		return;
	cidx = _lwt_NodedResultAddContact(
	    nr, input_seg, input_a, input_b, edge_id, edge_node_idx, edge_seg, coord, is_proper_cross);
	if (cidx < 0)
		return;
	nr->contacts[cidx].preserve_xy = preserve_xy;
	nr->contacts[cidx].keep_distinct = preserve_xy;
	if (*slot < 0)
		*slot = cidx;
	else
	{
		nr->contacts[cidx].next_same_pt = nr->contacts[*slot].next_same_pt;
		nr->contacts[*slot].next_same_pt = cidx;
	}
}

static void
_lwt_EmitNodedPiece(LWCOLLECTION *out, LWT_NodedResult *nr, LWGEOM *geom, int32_t c0, int32_t c1)
{
	if (nr)
		_lwt_NodedResultAddPiece(nr, geom, c0, c1);
	else
		lwcollection_add_lwgeom(out, geom);
}

static void
_lwt_node_comp_with_edges_ex(const LWLINE *comp,
			     LWGEOM **edges,
			     int nedges,
			     const LWT_ELEMID *edge_ids,
			     LWT_EdgeHistory *history,
			     const uint32_t *first_nz,
			     const uint32_t *last_nz,
			     GEOSSTRtree *segment_tree,
			     lwt_edge_seg_query *query,
			     LWCOLLECTION *out,
			     LWT_NodedResult *nr)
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
	int32_t *vertex_contact_idx;
	POINTARRAY *cur;
	POINT4D p4;
	size_t sp_idx = 0;
	int32_t cur_start_cidx;
	bool prev_ended_at_vertex = false;

	if (!pa || pa->npoints < 2)
		return;

	npts = pa->npoints;
	nsegs = npts - 1;
	hasz = FLAGS_GET_Z(pa->flags);
	hasm = FLAGS_GET_M(pa->flags);
	split_vertex = lwalloc0(sizeof(bool) * npts);
	vertex_contact_idx = lwalloc(sizeof(int32_t) * npts);
	for (uint32_t v = 0; v < npts; v++)
		vertex_contact_idx[v] = -1;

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
					_lwt_push_cross_seg(&cross_segs,
							    &cross_count,
							    &cross_cap,
							    &item->q0,
							    &item->q1,
							    item->ei,
							    item->seg);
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
						_lwt_push_cross_seg(
						    &cross_segs, &cross_count, &cross_cap, q0, q1, ei, j);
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
				LWT_ELEMID eid = (edge_ids && cross_segs[ci].ei >= 0) ? edge_ids[cross_segs[ci].ei] : 0;
				uint32_t enode_idx =
				    (history && eid > 0) ? _lwt_EdgeHistoryGetCurrent(history, eid) : 0;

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
				bool at_start = P2D_SAME_STRICT(&ipoint, p0);
				if (at_start || P2D_SAME_STRICT(&ipoint, p1))
				{
					uint32_t vertex = at_start ? s : s + 1;
					_lwt_AttachContactToSlot(nr,
								 &vertex_contact_idx[vertex],
								 s,
								 p0,
								 p1,
								 eid,
								 enode_idx,
								 cross_segs[ci].seg,
								 &ipoint,
								 true,
								 false);
					if (vertex > 0 && vertex + 1 < npts)
						split_vertex[vertex] = true;
				}
				else
				{
					const LWLINE *crossed = lwgeom_as_lwline(edges[cross_segs[ci].ei]);
					_lwt_push_exact_split(&splits,
							      &nsplits,
							      &splits_cap,
							      s,
							      t_val,
							      &ipoint,
							      eid,
							      enode_idx,
							      cross_segs[ci].seg,
							      crossed->points);
					splits[nsplits - 1].alternate = fabs(p1->x - p0->x) >= fabs(p1->y - p0->y)
									    ? (ipoint.x == x_lo ? x_hi : x_lo)
									    : (ipoint.y == y_lo ? y_hi : y_lo);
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
				split_vertex[v] = true;
		}
	}

	bool changed = nsplits > 0;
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
		_lwt_EmitNodedPiece(out,
				    nr,
				    lwgeom_clone_deep(lwline_as_lwgeom(comp)),
				    vertex_contact_idx[0],
				    vertex_contact_idx[npts - 1]);
		lwfree(vertex_contact_idx);
		return;
	}

	if (nsplits > 1)
	{
		qsort(splits, nsplits, sizeof(lwt_exact_split), _lwt_compare_exact_split);
		if (nr && nr->preserve_crossings)
		{
			_lwt_separate_crossings(pa, splits, nsplits);
			if (!_lwt_RefineSeparatedCrossings(pa, edges, nedges, edge_ids, splits, nsplits))
			{
				for (size_t k = 0; k < nsplits; k++)
					mpq_clear(splits[k].t);
				lwfree(splits);
				if (overlaps)
					lwfree(overlaps);
				if (touches)
					lwfree(touches);
				lwfree(vertex_contact_idx);
				lwfree(split_vertex);
				return;
			}
		}
	}

	cur = ptarray_construct_empty(hasz, hasm, 0);
	getPoint4d_p(pa, 0, &p4);
	ptarray_append_point(cur, &p4, LW_TRUE);
	cur_start_cidx = vertex_contact_idx[0];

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
			const lwt_exact_split *sp = &splits[sp_idx];
			const POINT2D *sp_pt = &sp->pt;
			double td = mpq_get_d(sp->t);
			sp_idx++;

			if (P2D_SAME_STRICT(sp_pt, &prev_pt))
			{
				bool at_vertex = cur->npoints == 1;
				int32_t *slot = at_vertex ? &vertex_contact_idx[s] : &cur_start_cidx;
				int32_t old_slot = *slot;
				_lwt_AttachContactToSlot(nr,
							 slot,
							 s,
							 getPoint2d_cp(pa, s),
							 getPoint2d_cp(pa, s + 1),
							 sp->edge_id,
							 sp->edge_node_idx,
							 sp->edge_seg,
							 sp_pt,
							 !!sp->crossed,
							 sp->preserve_xy);
				cur_start_cidx = *slot;
				if (old_slot < 0 && cur_start_cidx >= 0 && nr && nr->npieces > 0 &&
				    (!at_vertex || prev_ended_at_vertex))
					nr->pieces[nr->npieces - 1].contact_idx[1] = cur_start_cidx;
				continue;
			}
			if (sp_pt->x == b4.x && sp_pt->y == b4.y)
			{
				_lwt_AttachContactToSlot(nr,
							 &vertex_contact_idx[s + 1],
							 s,
							 getPoint2d_cp(pa, s),
							 getPoint2d_cp(pa, s + 1),
							 sp->edge_id,
							 sp->edge_node_idx,
							 sp->edge_seg,
							 sp_pt,
							 !!sp->crossed,
							 sp->preserve_xy);
				continue;
			}

			int32_t split_cidx = -1;
			_lwt_AttachContactToSlot(nr,
						 &split_cidx,
						 s,
						 getPoint2d_cp(pa, s),
						 getPoint2d_cp(pa, s + 1),
						 sp->edge_id,
						 sp->edge_node_idx,
						 sp->edge_seg,
						 sp_pt,
						 !!sp->crossed,
						 sp->preserve_xy);

			POINT4D mid;
			mid.x = sp_pt->x;
			mid.y = sp_pt->y;
			mid.z = hasz ? a4.z + td * (b4.z - a4.z) : 0.0;
			mid.m = hasm ? a4.m + td * (b4.m - a4.m) : 0.0;

			ptarray_append_point(cur, &mid, LW_TRUE);
			if (cur->npoints >= 2)
				_lwt_EmitNodedPiece(out,
						    nr,
						    lwline_as_lwgeom(lwline_construct(SRID_UNKNOWN, NULL, cur)),
						    cur_start_cidx,
						    split_cidx);
			else
				ptarray_free(cur);

			cur = ptarray_construct_empty(hasz, hasm, 0);
			ptarray_append_point(cur, &mid, LW_TRUE);
			cur_start_cidx = split_cidx;
			prev_ended_at_vertex = false;
			prev_pt = *sp_pt;
		}

		ptarray_append_point(cur, &b4, LW_FALSE);
		if (s + 1 < nsegs && split_vertex[s + 1])
		{
			if (cur->npoints >= 2)
				_lwt_EmitNodedPiece(out,
						    nr,
						    lwline_as_lwgeom(lwline_construct(SRID_UNKNOWN, NULL, cur)),
						    cur_start_cidx,
						    vertex_contact_idx[s + 1]);
			else
				ptarray_free(cur);

			cur = ptarray_construct_empty(hasz, hasm, 0);
			ptarray_append_point(cur, &b4, LW_TRUE);
			cur_start_cidx = vertex_contact_idx[s + 1];
			prev_ended_at_vertex = true;
		}
		else
		{
			prev_ended_at_vertex = false;
		}
	}

	if (cur->npoints >= 2)
		_lwt_EmitNodedPiece(out,
				    nr,
				    lwline_as_lwgeom(lwline_construct(SRID_UNKNOWN, NULL, cur)),
				    cur_start_cidx,
				    vertex_contact_idx[npts - 1]);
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
	lwfree(vertex_contact_idx);
	lwfree(split_vertex);
}

static LWGEOM *
_lwt_node_line_with_edges_impl(const LWGEOM *noded,
			       LWGEOM **edges,
			       int nedges,
			       const LWT_ELEMID *edge_ids,
			       LWT_EdgeHistory *history,
			       LWT_NodedResult *out_res)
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
	LWCOLLECTION *out = NULL;
	LWGEOM *res = NULL;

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

	if (!out_res)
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
		return out ? lwcollection_as_lwgeom(out) : NULL;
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
			_lwt_node_comp_with_edges_ex(comp,
						     edges,
						     nedges,
						     edge_ids,
						     history,
						     first_nz,
						     last_nz,
						     segment_tree,
						     &query,
						     out,
						     out_res);
	}

	if (lines)
		lwcollection_free(lines);

	if (out_res)
	{
		for (uint32_t pi = 0; pi < out_res->npieces; pi++)
		{
			if (out_res->pieces[pi].geom)
				out_res->pieces[pi].geom->srid = noded->srid;
		}
	}
	else if (out->ngeoms == 1)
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

static void
_lwt_node_line_with_edges_ex(const LWGEOM *noded,
			     LWGEOM **edges,
			     int nedges,
			     const LWT_ELEMID *edge_ids,
			     LWT_EdgeHistory *history,
			     LWT_NodedResult *out_res)
{ _lwt_node_line_with_edges_impl(noded, edges, nedges, edge_ids, history, out_res); }

LWGEOM *
_lwt_node_line_with_edges(const LWGEOM *noded, LWGEOM **edges, int nedges)
{ return _lwt_node_line_with_edges_impl(noded, edges, nedges, NULL, NULL, NULL); }

/*
 * GEOS Snap uses target vertices. Project remaining vertices to nearby
 * edge interiors before overlay, so a later node insertion need not bend
 * an existing edge past them (#5886).
 */
static void
_lwt_snap_line_vertices_to_edges(LWGEOM *line,
				 LWGEOM **nearby,
				 LWT_ISO_EDGE *const *edges,
				 uint64_t numedges,
				 uint64_t numnearby,
				 double tol)
{
	LWPOINTITERATOR *it = lwpointiterator_create_rw(line);
	POINT4D point;

	while (lwpointiterator_peek(it, &point) == LW_SUCCESS)
	{
		const POINT2D xy = {point.x, point.y};
		POINT4D closest = point;
		double best = tol;
		const LWT_ISO_EDGE *best_edge = NULL;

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
			const LWT_ISO_EDGE *candidate = edges[i];
			const POINTARRAY *points = candidate->geom->points;
			double distance;
			int segment = ptarray_closest_segment_2d(points, &xy, &distance);
			/* Break ties here so the order of GEOS Snap targets stays intact. */
			if (distance > best ||
			    (distance == best && (!best_edge || candidate->edge_id >= best_edge->edge_id)))
				continue;

			best = distance;
			best_edge = candidate;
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
	if (!edge_g)
		return 0;
	int result = GEOSDistanceIndexed_r(lwgeom_geos_context(), edge_g, noded_g, distance);
	if (result && equal && *distance == 0.0)
	{
		*equal = GEOSEquals_r(lwgeom_geos_context(), edge_g, noded_g);
		if (*equal == 2)
			result = 0;
	}
	GEOSGeom_destroy_r(lwgeom_geos_context(), edge_g);
	return result;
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
_lwt_CleanupAddLineNearby(LWT_ADDLINE_NEARBY_STATE *state)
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

	res = _lwt_EdgeMoveWillChangeAdjacentEdges(topo, edgeinfo, edgeline, snappedline, NULL);
	if (res != 0)
		return res < 0 ? -1 : 0;

	return 1;
}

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

static LWT_ISO_EDGE *
_lwt_AddLineGetEdges(LWT_TOPOLOGY *topo, const GBOX *box, uint64_t *num_edges)
{
	LWT_ISO_EDGE *edges = lwt_be_getEdgeWithinBox2D(topo, box, num_edges, LWT_COL_EDGE_ALL, 0);

	/* Preserve an ID order for edge edits and for exact hits appended
	 * after snapping, regardless of the backend scan order. */
	if (edges && *num_edges > 1 && *num_edges != UINT64_MAX)
		qsort(edges, *num_edges, sizeof(LWT_ISO_EDGE), _lwt_compare_edge_id);
	return edges;
}

static bool
_lwt_AddLineCollectNearbyEdges(LWT_ADDLINE_NEARBY_STATE *state,
			       LWGEOM *noded,
			       double tol,
			       bool snap_existing_edges,
			       int *prepass_count)
{
	if (!state->numedges)
		return true;

	lwgeom_geos_init(lwnotice);
	GEOSGeometry *noded_g = LWGEOM2GEOS(noded, 0);
	if (!noded_g)
	{
		lwerror("LWGEOM2GEOS failed: %s", lwgeom_geos_errmsg);
		return false;
	}
	scored_edge *snap_order = NULL;
	bool success = true;
	bool interrupted = false;

	state->nearby = lwalloc(state->numedges * sizeof(LWGEOM *));
	state->nearby_edges = lwalloc(state->numedges * sizeof(LWT_ISO_EDGE *));
	if (prepass_count)
		state->prepass_edges = lwalloc(state->numedges * sizeof(LWGEOM *));
	if (!snap_existing_edges && tol > 0 && state->numedges > 1)
		snap_order = lwalloc(state->numedges * sizeof(scored_edge));

	for (uint64_t i = 0; i < state->numedges; i++)
	{
		LW_ON_INTERRUPT({
			interrupted = true;
			break;
		});
		LWT_ISO_EDGE *edge = &state->edges[i];
		LWGEOM *geom = lwline_as_lwgeom(edge->geom);
		double distance;
		int equal = 0;
		int *equal_out = prepass_count ? &equal : NULL;

		if (!_lwt_indexed_distance_to_line(geom, noded_g, &distance, equal_out))
		{
			success = false;
			break;
		}
		if (distance == 0.0 || distance < tol)
		{
			int index = state->nearbyedgecount++;
			state->nearby_edges[index] = edge;
			state->nearby[index] = geom;
			if (snap_order)
				snap_order[index] = (scored_edge){edge, distance};
		}
		/* A coincident edge needs no pre-split. A zero whole-line
		 * distance still qualifies when only part of the lines overlap. */
		if (prepass_count && ((distance == 0.0 && !equal) || (distance > 0.0 && distance < tol)))
			state->prepass_edges[(*prepass_count)++] = geom;
	}
	GEOSGeom_destroy_r(lwgeom_geos_context(), noded_g);

	if (snap_order)
	{
		/* GEOS Snap visits target vertices in order. Prefer edges nearest
		 * the input, with edge IDs breaking ties regardless of scan order. */
		uint32_t count = (uint32_t)state->nearbyedgecount;
		qsort(snap_order, count, sizeof(scored_edge), compare_scored_edge);
		for (uint32_t i = 0; i < count; i++)
		{
			state->nearby_edges[i] = snap_order[i].edge;
			state->nearby[i] = lwline_as_lwgeom(snap_order[i].edge->geom);
		}
		lwfree(snap_order);
	}
	if (!success)
		lwerror("GEOSDistanceIndexed error: %s", lwgeom_geos_errmsg);
	return success && !interrupted;
}

/**
 * A whole-edge snap can chain through vertices beyond tolerance. Move each
 * end of a single segment directly to its nearest vertex, keeping its Z/M.
 * Leave the trial NULL if nothing moves. Return false on interruption or error.
 */
static bool
_lwt_SnapSegmentToVertices(const LWLINE *line, const LWT_ADDLINE_NEARBY_STATE *state, double tol, LWGEOM **trial)
{
	const POINT2D *src[2] = {getPoint2d_cp(line->points, 0), getPoint2d_cp(line->points, 1)};
	const POINT2D *dest[2] = {src[0], src[1]};
	double best[2] = {tol, tol};

	*trial = NULL;
	if (!src[0] || !src[1])
		return false;

	for (int i = 0; i < state->nearbyedgecount; i++)
	{
		const POINTARRAY *pa = state->nearby_edges[i]->geom->points;
		if (!pa || !pa->serialized_pointlist)
			continue;
		for (uint32_t j = 0; j < pa->npoints; j++)
		{
			LW_ON_INTERRUPT(return false);
			const POINT2D *v = getPoint2d_cp(pa, j);
			const POINT2D *prev = j ? getPoint2d_cp(pa, j - 1) : NULL;
			for (uint32_t end = 0; end < 2; end++)
			{
				/* Leave existing contacts for exact overlay, even inside a segment. */
				if (prev && lwt_pt_in_extent(prev, v, src[end]) &&
				    lwt_segment_side_robust(prev, v, src[end]) == 0)
				{
					best[end] = 0;
					dest[end] = src[end];
					continue;
				}
				const POINT2D *p = dest[end];
				double d = distance2d_pt_pt(src[end], v);
				if (d < best[end] ||
				    (d == best[end] && d < tol && p &&
				     (v->x < p->x || (v->x == p->x && v->y < p->y))))
				{
					best[end] = d;
					dest[end] = v;
				}
			}
		}
	}

	/* Keep the closer contact (the start on a tie) instead of collapsing
	 * the segment. A vertex already at an endpoint always wins. */
	if (p2d_same(dest[0], dest[1]))
	{
		uint32_t keep = best[0] <= best[1] ? 0 : 1;
		dest[1 - keep] = src[1 - keep];
	}
	if (p2d_same(dest[0], src[0]) && p2d_same(dest[1], src[1]))
		return true;
	*trial = lwline_as_lwgeom(_lwt_SnapLineEndpointsToNodes(line, true, dest[0], true, dest[1], false));
	return !!*trial;
}

static bool
_lwt_LineNodingScaleSupported(const LWGEOM *geom)
{
	const LWCOLLECTION *parts = lwgeom_as_lwcollection(geom);
	if (parts)
	{
		for (uint32_t i = 0; i < parts->ngeoms; ++i)
			if (!_lwt_LineNodingScaleSupported(parts->geoms[i]))
				return false;
		return true;
	}

	const POINTARRAY *points = lwgeom_as_lwline(geom)->points;
	const double min = sqrt(DBL_MIN);
	for (uint32_t i = 1; i < points->npoints; ++i)
	{
		const POINT2D *a = getPoint2d_cp(points, i - 1);
		const POINT2D *b = getPoint2d_cp(points, i);
		double dx = fabs(b->x - a->x);
		double dy = fabs(b->y - a->y);
		if (dx < min && dy < min && (dx || dy) && dx * dx + dy * dy < DBL_MIN)
			return false;
	}
	return true;
}

/*
 * Squared distances can collapse distinct points on very short segments.
 * Check the cleaned input and the pieces created by noding: an intersection
 * near a vertex can introduce a short segment even when the input has none.
 * An exact orientation test alone cannot protect the subsequent GEOS calls.
 */
static LWGEOM *
_lwt_NodeLineForLoading(const LWGEOM *line)
{
	/* A single segment has no self-intersections to node. Avoid GEOS's
	 * squared-distance path when its length is below sqrt(DBL_MIN). */
	if (lwgeom_get_type(line) == LINETYPE && lwgeom_as_lwline(line)->points->npoints == 2 &&
	    !_lwt_LineNodingScaleSupported(line))
		return lwgeom_clone_deep(line);

	if (_lwt_LineNodingScaleSupported(line))
	{
		LWGEOM *noded = lwgeom_node(line);
		if (!noded)
			return NULL;
		if (_lwt_LineNodingScaleSupported(noded))
		{
			_lwt_OrientLinesFromReference(noded, line);
			return noded;
		}
		lwgeom_free(noded);
	}

	lwerror("SQL/MM Spatial exception - segment too small for topology noding");
	return NULL;
}

/*
 * Replacing the last retained vertex can compound earlier tolerance removals.
 * Certify the complete cleaned line, and keep exact cleanup only when that
 * change cannot be certified. Later cleanup uses the same original input
 * reference so successive changes cannot each spend the full tolerance.
 */
static LWLINE *
_lwt_CleanLineForLoading(const LWLINE *line, double tolerance)
{
	LWLINE *clean = lwgeom_as_lwline(lwline_remove_repeated_points(line, tolerance));
	if (tolerance > 0.0 && !lwgeom_same(lwline_as_lwgeom(line), lwline_as_lwgeom(clean)) &&
	    !_lwt_LineworkWithinTolerance(lwline_as_lwgeom(line), lwline_as_lwgeom(clean), tolerance, UINT64_C(100000)))
	{
		lwline_free(clean);
		clean = lwgeom_as_lwline(lwline_remove_repeated_points(line, 0.0));
	}
	return clean;
}

/*
 * Inputs with NaN Z fall back to lwgeom_unaryunion so OverlayNG's
 * ElevationModel still populates missing Z ordinates from adjacent vertices.
 */
static bool
_lwt_LineworkHasNanZ(const LWGEOM *geom)
{
	if (!FLAGS_GET_Z(geom->flags))
		return false;
	LWPOINTITERATOR *it = lwpointiterator_create(geom);
	POINT4D pt;
	bool has_nan = false;
	while (lwpointiterator_next(it, &pt) == LW_SUCCESS)
	{
		if (isnan(pt.z))
		{
			has_nan = true;
			break;
		}
	}
	lwpointiterator_destroy(it);
	return has_nan;
}

/*
 * Self-node snapped linework with GEOSNode + GEOSLineMerge (preserving
 * degree-2 chains without re-splitting at original endpoints like lwgeom_node).
 * Avoids OverlayNG UnaryUnion's snap-rounding fallback, which can drop snapped
 * sliver vertices by ~1 ULP and turn a snapped chain back into chords crossing
 * existing edges. Falls back to lwgeom_unaryunion for empty, non-linear, NaN-Z
 * (needing OverlayNG ElevationModel Z-fill), or sub-scale inputs, or on GEOS
 * failure.
 */
static LWGEOM *
_lwt_NodeSnappedLinework(const LWGEOM *geom)
{
	if (!geom || lwgeom_is_empty(geom) || (geom->type != LINETYPE && geom->type != MULTILINETYPE) ||
	    _lwt_LineworkHasNanZ(geom) || !_lwt_LineNodingScaleSupported(geom))
		return lwgeom_unaryunion(geom);

	lwgeom_geos_init(lwgeom_geos_error);
	GEOSContextHandle_t ctx = lwgeom_geos_context();
	GEOSGeometry *g1 = LWGEOM2GEOS(geom, 1);
	GEOSGeometry *gn = g1 ? GEOSNode_r(ctx, g1) : NULL;
	GEOSGeometry *gm = gn ? GEOSLineMerge_r(ctx, gn) : NULL;
	LWGEOM *res = gm ? GEOS2LWGEOM(gm, FLAGS_GET_Z(geom->flags)) : NULL;

	if (gm)
		GEOSGeom_destroy_r(ctx, gm);
	if (gn)
		GEOSGeom_destroy_r(ctx, gn);
	if (g1)
		GEOSGeom_destroy_r(ctx, g1);

	if (!res)
	{
		LW_ON_INTERRUPT(return NULL);
		return lwgeom_unaryunion(geom);
	}
	if (lwgeom_is_empty(res))
	{
		lwgeom_free(res);
		return lwgeom_construct_empty(LINETYPE, geom->srid, FLAGS_GET_Z(geom->flags), 0);
	}
	lwgeom_set_srid(res, geom->srid);
	return res;
}

typedef enum
{
	LWT_SHORT_LINE_CONTINUE,
	LWT_SHORT_LINE_SAME_EDGE,
	LWT_SHORT_LINE_REFUSE,
	LWT_SHORT_LINE_BACKEND_ERROR
} LWT_SHORT_LINE_RESULT;

/* Avoid noding an underflowing segment only when no other primitive can
 * interact with it; an identical edge is already the complete result. */
static LWT_SHORT_LINE_RESULT
_lwt_CheckShortLineForLoading(LWT_TOPOLOGY *topo, const LWGEOM *line, LWT_ELEMID *edge_id)
{
	GBOX box = *lwgeom_get_bbox(line);
	uint64_t num_edges = 0;
	LWT_ISO_EDGE *edges = _lwt_AddLineGetEdges(topo, &box, &num_edges);
	LWGEOM *reversed = lwgeom_reverse(line);
	bool found = false;

	if (num_edges == UINT64_MAX)
	{
		if (edges)
			_lwt_release_edges(edges, 0);
		lwgeom_free(reversed);
		return LWT_SHORT_LINE_BACKEND_ERROR;
	}

	if (num_edges == 1)
	{
		const LWGEOM *existing = lwline_as_lwgeom(edges[0].geom);
		if (lwgeom_same(existing, line))
		{
			*edge_id = edges[0].edge_id;
			found = true;
		}
		else if (lwgeom_same(existing, reversed))
		{
			*edge_id = -edges[0].edge_id;
			found = true;
		}
	}
	if (edges)
		_lwt_release_edges(edges, num_edges);
	lwgeom_free(reversed);

	if (found)
		return LWT_SHORT_LINE_SAME_EDGE;
	if (num_edges > 0)
		return LWT_SHORT_LINE_REFUSE;

	uint64_t num_nodes = 0;
	LWT_ISO_NODE *nodes = lwt_be_getNodeWithinBox2D(topo, &box, &num_nodes, LWT_COL_NODE_ALL, 0);
	if (num_nodes == UINT64_MAX)
	{
		if (nodes)
			_lwt_release_nodes(nodes, 0);
		return LWT_SHORT_LINE_BACKEND_ERROR;
	}
	if (nodes)
		_lwt_release_nodes(nodes, num_nodes);
	return num_nodes > 0 ? LWT_SHORT_LINE_REFUSE : LWT_SHORT_LINE_CONTINUE;
}

typedef struct {
	LWT_ADDLINE_NEARBY_STATE state;
	LWT_EdgeHistory history;
	LWGEOM *noded;
	LWGEOM *clean_ref;
	LWT_NodedResult init_nr;
	_lwt_NodedEndpoints seen;
	LWT_AddLineQueue queue;
	LWT_EdgeHistoryRef *refs;
} LWT_AddLineState;

static LWT_ELEMID *
_lwt_FinishAddLine(LWT_AddLineState *load, LWT_ELEMID *ids)
{
	_lwt_NodedResultFree(&load->init_nr, true);
	_lwt_AddLineQueueFree(&load->queue);
	_lwt_NodedEndpointsFree(&load->seen);
	_lwt_EdgeHistoryFree(&load->history);
	_lwt_CleanupAddLineNearby(&load->state);
	if (load->noded)
		lwgeom_free(load->noded);
	if (load->clean_ref)
		lwgeom_free(load->clean_ref);
	if (load->refs)
		lwfree(load->refs);
	return ids;
}

static LWT_ELEMID *
_lwt_AddLine(LWT_TOPOLOGY *topo,
	     LWLINE *line,
	     double tol,
	     int *nedges,
	     int handleFaceSplit,
	     int maxNewEdges,
	     bool automatic,
	     bool snapExistingEdges,
	     LWT_EDGE_SPLIT_DETAIL **splits_out,
	     uint32_t *nsplits_out,
	     LWT_BATCH_NODE_LIST *pending_nodes,
	     LWT_BATCH_NODE_LIST *pending_edges)
{
	uint32_t ngeoms;
	LWGEOM *tmp;
	LWT_AddLineState load = {0};
	const LWT_SnapContext snap = {.split_faces = handleFaceSplit,
				      .history = &load.history,
				      .pending_nodes = pending_nodes,
				      .pending_edges = pending_edges};
	LWCOLLECTION *col;
	LWT_ELEMID *ids;
	uint64_t num;
	int num_new_edges = 0;
	GBOX qbox;
	int input_was_closed = 0;
	double inputTol = tol;
	bool input_tol_was_zero = (tol == 0.0);
	bool preOverlayCrossing = false;
	POINT4D originalStartPoint;

	if (splits_out)
		*splits_out = NULL;
	if (nsplits_out)
		*nsplits_out = 0;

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
			LWLINE *clean = _lwt_CleanLineForLoading(line, tol);
			tmp = lwline_as_lwgeom(clean); /* NOTE: might collapse to non-simple */
			LWDEBUGG(1, tmp, "Repeated-point removed");
		}
	}
	else
		tmp = (LWGEOM *)line;

	/* A two-point segment below the squared-distance range can be inserted
	 * without noding only when no existing primitive can interact with it. */
	if (tol == 0.0 && lwgeom_get_type(tmp) == LINETYPE && lwgeom_as_lwline(tmp)->points->npoints == 2 &&
	    !_lwt_LineNodingScaleSupported(tmp))
	{
		LWT_ELEMID matching_edge = 0;
		LWT_SHORT_LINE_RESULT short_line_result = _lwt_CheckShortLineForLoading(topo, tmp, &matching_edge);
		if (short_line_result != LWT_SHORT_LINE_CONTINUE)
		{
			if (tmp != lwline_as_lwgeom(line))
				lwgeom_free(tmp);
			if (short_line_result == LWT_SHORT_LINE_BACKEND_ERROR)
			{
				PGTOPO_BE_ERROR();
				return NULL;
			}
			if (short_line_result == LWT_SHORT_LINE_REFUSE)
			{
				lwerror("SQL/MM Spatial exception - segment too small for topology noding");
				return NULL;
			}
			ids = lwalloc(sizeof(LWT_ELEMID));
			ids[0] = matching_edge;
			*nedges = 1;
			return ids;
		}
	}

	/* 1. Self-node */
	load.noded = _lwt_NodeLineForLoading(tmp);
	if (!load.noded)
	{
		if (tmp != lwline_as_lwgeom(line))
			lwgeom_free(tmp);
		return NULL; /* should have called lwerror already */
	}
	LWDEBUGG(1, load.noded, "Noded");

	/*
	 * Inserting a start just off an edge can bend that edge into the line.
	 * Repair it before overlay so noding sees the resulting intersection.
	 * Leave exact intersections and isolated starts to the overlay.
	 */
	if (!lwgeom_is_empty(load.noded))
	{
		LWPOINT *start = lwline_get_lwpoint(line, 0);
		const POINT2D *point = getPoint2d_cp(line->points, 0);
		double edgeTol = _lwt_AddLineEndpointRepairTol(point, point, 0.0, input_tol_was_zero);
		double nodeTol = input_tol_was_zero ? 0.0 : edgeTol;
		/* _lwt_AddPoint initializes its output counter; preserve earlier splits. */
		int startSplitEdges = 0;
		int startMoved = 0;
		LWT_ELEMID id = _lwt_AddPoint(
		    topo, start, nodeTol, edgeTol, &snap, false, &preOverlayCrossing, &startMoved, &startSplitEdges);
		lwpoint_free(start);
		if (id < 0)
		{
			if (tmp != lwline_as_lwgeom(line))
				lwgeom_free(tmp);
			return _lwt_FinishAddLine(&load, NULL);
		}
		/* An existing node leaves topology unchanged. Let overlay snap
		 * to it without introducing a new self-overlap in the input. */
		if (startSplitEdges && startMoved)
		{
			uint64_t num_nodes = 1;
			LWT_ISO_NODE *node = lwt_be_getNodeById(topo, &id, &num_nodes, LWT_COL_NODE_GEOM);
			if (num_nodes != 1 || !node)
			{
				if (node)
					_lwt_release_nodes(node, num_nodes == UINT64_MAX ? 0 : num_nodes);
				if (tmp != lwline_as_lwgeom(line))
					lwgeom_free(tmp);
				_lwt_FinishAddLine(&load, NULL);
				PGTOPO_BE_ERROR();
				return NULL;
			}

			if (tmp == lwline_as_lwgeom(line))
				tmp = lwgeom_clone_deep(tmp);

			POINTARRAY *points = lwgeom_as_lwline(tmp)->points;
			POINT4D snapped_start, node_p4d;
			getPoint4d_p(node->geom->point, 0, &node_p4d);
			getPoint4d_p(points, 0, &snapped_start);
			snapped_start.x = node_p4d.x;
			snapped_start.y = node_p4d.y;
			if (FLAGS_GET_Z(node->geom->flags) && FLAGS_GET_Z(points->flags))
				snapped_start.z = node_p4d.z;
			ptarray_set_point4d(points, 0, &snapped_start);
			if (input_was_closed)
				ptarray_set_point4d(points, points->npoints - 1, &snapped_start);
			lwgeom_drop_bbox(tmp);
			_lwt_release_nodes(node, num_nodes);

			/* Noding before the snap would retain the old, near-edge endpoint. */
			lwgeom_free(load.noded);
			load.noded = _lwt_NodeLineForLoading(tmp);
			if (!load.noded)
			{
				lwgeom_free(tmp);
				return _lwt_FinishAddLine(&load, NULL);
			}
		}
		num_new_edges += startSplitEdges;
	}

	if (tmp != lwline_as_lwgeom(line))
		load.clean_ref = tmp;

	qbox = *lwgeom_get_bbox(lwline_as_lwgeom(line));
	LWDEBUGF(1, "Line BOX is %.15g %.15g, %.15g %.15g", qbox.xmin, qbox.ymin, qbox.xmax, qbox.ymax);
	gbox_expand(&qbox, tol);
	LWDEBUGF(1, "BOX expanded by %g is %.15g %.15g, %.15g %.15g", tol, qbox.xmin, qbox.ymin, qbox.xmax, qbox.ymax);

	int prepass_count = 0;

	/* 2.0. Find edges falling within tol distance */
	load.state.edges = _lwt_AddLineGetEdges(topo, &qbox, &load.state.numedges);
	if (load.state.numedges == UINT64_MAX)
	{
		load.state.edges = NULL;
		_lwt_FinishAddLine(&load, NULL);
		PGTOPO_BE_ERROR();
		return NULL;
	}

	/* Prepare nearby edges once for both the pre-pass and the later overlay.
	 * Bbox overlap alone is not enough: on a long input line it can otherwise
	 * make every input vertex scan every segment of unrelated edges. */
	if (!_lwt_AddLineCollectNearbyEdges(
		&load.state, load.noded, tol, snapExistingEdges, snapExistingEdges ? NULL : &prepass_count))
	{
		return _lwt_FinishAddLine(&load, NULL);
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
			const POINTARRAY *points = lwgeom_as_lwline(load.state.prepass_edges[edge_index])->points;
			index_size += 2 * points->npoints - 1;
		}
		index_items = lwalloc(index_size * sizeof(LWT_SNAP_INDEX_ITEM));
		index_envelopes = lwalloc(index_size * sizeof(GEOSGeometry *));
		for (int edge_index = 0; edge_index < prepass_count; edge_index++)
		{
			const POINTARRAY *points = lwgeom_as_lwline(load.state.prepass_edges[edge_index])->points;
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
		LWCOLLECTION *parts = lwgeom_as_lwcollection(load.noded);
		uint32_t nparts = parts ? parts->ngeoms : 1;
		LWPOINT **repair_vertices = NULL;
		size_t repair_count = 0;
		size_t repair_capacity = 0;
		for (uint32_t part = 0; part < nparts; part++)
		{
			LWGEOM *part_geom = parts ? parts->geoms[part] : load.noded;
			LWLINE *candidate_line = lwgeom_as_lwline(part_geom);
			if (!candidate_line)
				continue;
			for (uint32_t vertex_index = 1; vertex_index + 1 < candidate_line->points->npoints;
			     vertex_index++)
			{
				const POINTARRAY *points = candidate_line->points;
				const POINT2D *point = getPoint2d_cp(points, vertex_index);
				const POINT2D *previous = getPoint2d_cp(points, vertex_index - 1);
				const POINT2D *next = getPoint2d_cp(points, vertex_index + 1);
				/* Leave machine-scale segments created by self-noding to
				 * overlay. A pre-split here can introduce another crossing
				 * in the same rounding neighborhood. */
				if (distance2d_pt_pt(point, previous) <=
					_lwt_AddLineEndpointRepairTol(point, previous, 0, false) ||
				    distance2d_pt_pt(point, next) <=
					_lwt_AddLineEndpointRepairTol(point, next, 0, false))
					continue;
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
					continue;
				if (repair_count == repair_capacity)
				{
					repair_capacity = repair_capacity ? repair_capacity * 2 : 8;
					if (repair_vertices)
						repair_vertices = lwrealloc(repair_vertices,
									    repair_capacity * sizeof(*repair_vertices));
					else
						repair_vertices = lwalloc(repair_capacity * sizeof(*repair_vertices));
				}
				repair_vertices[repair_count++] = lwline_get_lwpoint(candidate_line, vertex_index);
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
			    topo, repair_vertices[i], tol, tol, &snap, false, &preOverlayCrossing, NULL, &split_edges);
			if (id < 0)
			{
				for (; i < repair_count; i++)
					lwpoint_free(repair_vertices[i]);
				lwfree(repair_vertices);
				return _lwt_FinishAddLine(&load, NULL);
			}
			num_new_edges += split_edges;
			changed |= split_edges > 0;
			lwpoint_free(repair_vertices[i]);
		}
		if (repair_vertices)
			lwfree(repair_vertices);
		if (changed)
		{
			if (load.state.nearby)
			{
				lwfree(load.state.nearby);
				load.state.nearby = NULL;
			}
			if (load.state.nearby_edges)
			{
				lwfree(load.state.nearby_edges);
				load.state.nearby_edges = NULL;
			}
			load.state.nearbyedgecount = 0;
			if (load.state.edges)
				_lwt_release_edges(load.state.edges, load.state.numedges);
			load.state.edges = _lwt_AddLineGetEdges(topo, &qbox, &load.state.numedges);
			if (load.state.numedges == UINT64_MAX)
			{
				if (load.state.edges)
					_lwt_release_edges(load.state.edges, 0);
				load.state.edges = NULL;
				load.state.numedges = 0;
				_lwt_FinishAddLine(&load, NULL);
				PGTOPO_BE_ERROR();
				return NULL;
			}
		}
	}
	if (load.state.prepass_edges)
	{
		lwfree(load.state.prepass_edges);
		load.state.prepass_edges = NULL;
	}
	LWDEBUGF(1,
		 "Line has %u points, its bbox intersects %" PRIu64 " edges bboxes",
		 line->points->npoints,
		 load.state.numedges);
	if (!load.state.nearby &&
	    !_lwt_AddLineCollectNearbyEdges(&load.state, load.noded, tol, snapExistingEdges, NULL))
	{
		return _lwt_FinishAddLine(&load, NULL);
	}
	int nearbyindex = load.state.nearbyedgecount;
	/* 2.1. Find isolated nodes falling within tol distance
	 *
	 * TODO: add backend-interface support for only getting isolated nodes
	 */
	load.state.nodes = lwt_be_getNodeWithinBox2D(topo, &qbox, &load.state.numnodes, LWT_COL_NODE_ALL, 0);
	if (load.state.numnodes == UINT64_MAX)
	{
		load.state.nodes = NULL;
		load.state.numnodes = 0;
		_lwt_FinishAddLine(&load, NULL);
		PGTOPO_BE_ERROR();
		return NULL;
	}
	LWDEBUGF(1, "Line bbox intersects %" PRIu64 " nodes bboxes", load.state.numnodes);
	if (load.state.numnodes)
	{
		scored_node *sorted = NULL;
		uint64_t count = 0;
		uint32_t capacity = 0;
		LWT_ELEMID *connected = _lwt_IndexEdgeEndpoints(load.state.edges, load.state.numedges, &capacity);

		for (uint64_t i = 0; i < load.state.numnodes; i++)
		{
			LWT_ISO_NODE *node = &load.state.nodes[i];
			if (node->containing_face == -1 && connected &&
			    connected[_lwt_NodeIdSlot(connected, capacity, node->node_id)])
				continue;
			double distance = lwgeom_mindistance2d(lwpoint_as_lwgeom(node->geom), load.noded);
			if (!(distance == 0.0 || distance < tol))
				continue;
			if (node->containing_face == -1)
			{
				int incident = _lwt_NodeHasIncidentEdges(topo, node->node_id);
				if (incident < 0)
				{
					if (connected)
						lwfree(connected);
					if (sorted)
						lwfree(sorted);
					_lwt_FinishAddLine(&load, NULL);
					PGTOPO_BE_ERROR();
					return NULL;
				}
				if (incident)
					continue;
			}
			if (!sorted)
				sorted = lwalloc(load.state.numnodes * sizeof(scored_node));
			sorted[count++] = (scored_node){node, distance};
		}
		if (connected)
			lwfree(connected);
		if (sorted)
		{
			qsort(sorted, count, sizeof(scored_node), compare_scored_node);
			size_t size = (load.state.nearbyedgecount + count) * sizeof(LWGEOM *);
			load.state.nearby = load.state.nearby ? lwrealloc(load.state.nearby, size) : lwalloc(size);
			for (uint64_t i = 0; i < count; i++)
				load.state.nearby[nearbyindex++] = lwpoint_as_lwgeom(sorted[i].node->geom);
			lwfree(sorted);
		}
		LWDEBUGF(1, "Found %" PRIu64 " isolated nodes closer than tolerance (%g)", count, tol);
	}
	int nearbynodecount = nearbyindex - load.state.nearbyedgecount;
	int nearbycount = nearbyindex;

	LWDEBUGF(1, "Number of nearby elements is %d", nearbycount);

	/* 2.1b. Optionally snap existing nearby edges to incoming line vertices */
	if (snapExistingEdges && load.state.nearbyedgecount && !lwgeom_is_empty(load.noded))
	{
		LWDEBUG(1, "Snapping intersecting edges to incoming line vertices");
		load.state.snapped_edges = lwalloc0(load.state.nearbyedgecount * sizeof(LWLINE *));
		for (int ei = 0; ei < load.state.nearbyedgecount; ei++)
		{
			LWGEOM *edge = load.state.nearby[ei];
			LWLINE *edgeline = lwgeom_as_lwline(edge);
			LWT_ISO_EDGE *edgeinfo = load.state.nearby_edges[ei];
			LWT_ELEMID edge_id = edgeinfo->edge_id;
			LWGEOM *snapped;
			LWLINE *snappedline;
			int ok;

			snapped = lwgeom_snap(edge, load.noded, tol);
			if (!snapped)
			{
				_lwt_FinishAddLine(&load, NULL);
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
				_lwt_FinishAddLine(&load, NULL);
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

			ok = _lwt_CanStageSnappedEdge(
			    topo, edgeinfo, edgeline, snappedline, load.state.snapped_edges, ei);
			if (ok <= 0)
			{
				lwgeom_free(snapped);
				if (ok < 0)
				{
					return _lwt_FinishAddLine(&load, NULL);
				}
				continue;
			}

			load.state.snapped_edges[ei] = snappedline;
			load.state.nearby[ei] = lwline_as_lwgeom(snappedline);
		}
	}

	bool partial_snap = false;
	/* 2.2. Snap to nearby elements */
	if (nearbycount)
	{
		{
			LWCOLLECTION *col;
			LWGEOM *elems;

			col = lwcollection_construct(COLLECTIONTYPE, topo->srid, NULL, nearbycount, load.state.nearby);
			elems = lwcollection_as_lwgeom(col);

			LWDEBUGG(1, elems, "Collected nearby elements");

			/* A deferred move leaves the edge layout for exact overlay.
			 * Tolerance snapping can chain through nearby vertices and
			 * pull the input farther than the tolerance in this case. */
			double snapTol = preOverlayCrossing ? 0 : tol;
			LWGEOM *beforeSnap = load.noded;
			tmp = lwgeom_snap(load.noded, elems, snapTol);
			/* The collection borrows both the array and its elements. */
			lwcollection_release(col);
			if (!tmp)
			{
				return _lwt_FinishAddLine(&load, NULL);
			}
			load.noded = tmp;

			/* Run after GEOS Snap to avoid dragging projections to endpoints. */
			if (automatic && !snapExistingEdges && snapTol && load.state.nearbyedgecount)
				_lwt_snap_line_vertices_to_edges(load.noded,
								 load.state.nearby,
								 load.state.nearby_edges,
								 load.state.nearbyedgecount,
								 nearbycount,
								 snapTol);
			/* GEOS can insert a target near an already snapped segment even
			 * when it lies beyond tolerance from the caller's original line.
			 * Validate the whole trial, including automatic projections, before
			 * accepting it. Certification budget exhaustion also declines the
			 * trial: exact overlay can use the earlier line in either case. */
			const uint64_t maxSnapSegmentPairs = UINT64_C(100000);
			if (snapTol > 0.0 && !lwgeom_same(load.noded, beforeSnap) &&
			    !_lwt_LineworkWithinTolerance(lwline_as_lwgeom(line), load.noded, tol, maxSnapSegmentPairs))
			{
				lwgeom_free(load.noded);
				load.noded = beforeSnap;
				const uint32_t ntargets = (uint32_t)nearbycount;
				LWGEOM **targets = lwalloc(ntargets * sizeof(*targets));
				uint32_t accepted = 0;
				const LWGEOM *input = lwline_as_lwgeom(line);
				/* Each trial snaps the original line to the retained targets
				 * together. Snapping self-noded fragments can move the same
				 * crossing differently in each fragment. Feeding those pieces
				 * into the next trial also multiplies its work. */
				for (uint32_t target = 0; target < ntargets; target++)
				{
					targets[accepted] = load.state.nearby[target];
					LWCOLLECTION *trial_targets = lwcollection_construct(
					    COLLECTIONTYPE, topo->srid, NULL, accepted + 1, targets);
					LWGEOM *partial =
					    lwgeom_snap(input, lwcollection_as_lwgeom(trial_targets), snapTol);
					lwcollection_release(trial_targets);
					if (partial && automatic && !snapExistingEdges && load.state.nearbyedgecount)
						_lwt_snap_line_vertices_to_edges(partial,
										 load.state.nearby,
										 load.state.nearby_edges,
										 load.state.nearbyedgecount,
										 nearbycount,
										 snapTol);
					if (!partial)
						continue;

					/* Remove close consecutive vertices before overlay can
					 * turn them into fragile contacts. Keep all vertices
					 * when the reduction would break the certificate. */
					LWGEOM *clean = lwgeom_remove_repeated_points(partial, snapTol);
					if (_lwt_LineworkWithinTolerance(input, clean, tol, maxSnapSegmentPairs))
					{
						lwgeom_free(partial);
						partial = clean;
					}
					else
					{
						lwgeom_free(clean);
						if (!_lwt_LineworkWithinTolerance(
							input, partial, tol, maxSnapSegmentPairs))
						{
							lwgeom_free(partial);
							continue;
						}
					}
					if (load.noded != beforeSnap)
						lwgeom_free(load.noded);
					load.noded = partial;
					accepted++;
				}
				lwfree(targets);
				if (!accepted && !automatic && !snapExistingEdges && !input_was_closed &&
				    line->points->npoints == 2 && load.state.nearbyedgecount)
				{
					LWGEOM *retry;
					if (!_lwt_SnapSegmentToVertices(line, &load.state, snapTol, &retry))
						return _lwt_FinishAddLine(&load, NULL);
					if (retry &&
					    _lwt_LineworkWithinTolerance(input, retry, tol, maxSnapSegmentPairs))
						load.noded = retry;
					else if (retry)
						lwgeom_free(retry);
				}
				if (load.noded != beforeSnap)
				{
					partial_snap = !lwgeom_same(load.noded, input);
					if (!partial_snap)
					{
						lwgeom_free(load.noded);
						load.noded = beforeSnap;
					}
				}
			}
			if (load.noded != beforeSnap)
				lwgeom_free(beforeSnap);
			LWDEBUGG(1, load.noded, "Elements-snapped");

			if (input_was_closed)
			{
				{
					/* Recompute start point in case it moved */
					LWLINE *scrolled = lwgeom_as_lwline(load.noded);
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

			/*
			-- re-node to account for ST_Snap introduced self-intersections
			-- See http://trac.osgeo.org/postgis/ticket/1714
			-- Use GEOSNode + GEOSLineMerge instead of UnaryUnion so OverlayNG
			-- snap-rounding does not drop snapped sliver vertices.
			*/
			const LWGEOM *orient_ref = load.clean_ref ? load.clean_ref : lwline_as_lwgeom(line);
			tmp = _lwt_NodeSnappedLinework(load.noded);
			if (tmp && !_lwt_OrientLinesFromReference(tmp, orient_ref))
				_lwt_OrientLinesFromReference(tmp, load.noded);
			lwgeom_free(load.noded);
			load.noded = tmp;
			if (!load.noded)
			{
				return _lwt_FinishAddLine(&load, NULL);
			}
			LWDEBUGG(1, load.noded, "Self-noded");

			/*
			 * Step 2.2 snapping may pull the input onto an existing edge inside
			 * qbox that lay past tol before snapping; include it in state.nearby
			 * before Step 2.3 noding.
			 */
			if (tol > 0.0 && load.state.edges &&
			    load.state.numedges > (uint64_t)load.state.nearbyedgecount && !lwgeom_is_empty(load.noded))
			{
				bool *in_nearby = lwalloc0(sizeof(bool) * load.state.numedges);
				uint64_t *hits = lwalloc(sizeof(uint64_t) * load.state.numedges);
				size_t nhits = 0;
				lwgeom_geos_init(lwnotice);
				GEOSGeometry *post_g = LWGEOM2GEOS(load.noded, 0);

				for (int k = 0; k < load.state.nearbyedgecount; k++)
				{
					const LWT_ISO_EDGE *ep = load.state.nearby_edges[k];
					if (ep >= load.state.edges && ep < load.state.edges + load.state.numedges)
						in_nearby[ep - load.state.edges] = true;
				}
				if (post_g)
				{
					for (uint64_t edge_index = 0; edge_index < load.state.numedges; edge_index++)
					{
						double distance;
						if (in_nearby[edge_index])
							continue;
						LW_ON_INTERRUPT({
							lwfree(hits);
							lwfree(in_nearby);
							GEOSGeom_destroy_r(lwgeom_geos_context(), post_g);
							return _lwt_FinishAddLine(&load, NULL);
						});
						if (0 == _lwt_indexed_distance_to_line(
							     lwline_as_lwgeom(load.state.edges[edge_index].geom),
							     post_g,
							     &distance,
							     NULL))
						{
							lwfree(hits);
							lwfree(in_nearby);
							GEOSGeom_destroy_r(lwgeom_geos_context(), post_g);
							_lwt_FinishAddLine(&load, NULL);
							lwerror("GEOSDistanceIndexed error: %s", lwgeom_geos_errmsg);
							return NULL;
						}
						if (distance == 0.0)
							hits[nhits++] = edge_index;
					}
					GEOSGeom_destroy_r(lwgeom_geos_context(), post_g);
				}
				lwfree(in_nearby);
				if (nhits > 0)
				{
					uint64_t old_ne = (uint64_t)load.state.nearbyedgecount;
					uint64_t new_total = old_ne + (uint64_t)nearbynodecount + (uint64_t)nhits;
					load.state.nearby = lwrealloc(load.state.nearby, sizeof(LWGEOM *) * new_total);
					if (load.state.snapped_edges)
					{
						load.state.snapped_edges =
						    lwrealloc(load.state.snapped_edges,
							      sizeof(LWLINE *) * (old_ne + (uint64_t)nhits));
						memset(load.state.snapped_edges + old_ne, 0, sizeof(LWLINE *) * nhits);
					}
					if (nearbynodecount > 0)
						memmove(load.state.nearby + old_ne + nhits,
							load.state.nearby + old_ne,
							sizeof(LWGEOM *) * nearbynodecount);
					for (size_t hi = 0; hi < nhits; hi++)
					{
						uint64_t idx = hits[hi];
						load.state.nearby[load.state.nearbyedgecount] =
						    lwline_as_lwgeom(load.state.edges[idx].geom);
						load.state.nearby_edges[load.state.nearbyedgecount] =
						    &(load.state.edges[idx]);
						load.state.nearbyedgecount++;
						nearbyindex++;
						nearbycount++;
					}
				}
				lwfree(hits);
			}
		}
	}

	/* 2.3. Node with nearby edges */
	int noded_srid = load.noded->srid;

	if (load.state.nearbyedgecount)
	{
		LWT_ELEMID *nearby_ids = lwalloc(sizeof(LWT_ELEMID) * load.state.nearbyedgecount);

		LWDEBUGF(1, "Line intersects %d edges", load.state.nearbyedgecount);
		for (int ei = 0; ei < load.state.nearbyedgecount; ei++)
			nearby_ids[ei] = load.state.nearby_edges[ei]->edge_id;
		load.init_nr.preserve_crossings = input_tol_was_zero;
		_lwt_node_line_with_edges_ex(load.noded,
					     load.state.nearby,
					     load.state.nearbyedgecount,
					     nearby_ids,
					     &load.history,
					     &load.init_nr);
		lwfree(nearby_ids);
		lwgeom_free(load.noded);
		load.noded = NULL;

		if (input_was_closed && load.init_nr.npieces == 1)
		{
			LWLINE *scrolled = lwgeom_as_lwline(load.init_nr.pieces[0].geom);
			if (scrolled)
			{
				if (lwline_is_closed(scrolled))
				{
					ptarray_scroll_in_place(scrolled->points, &originalStartPoint);
					for (uint32_t k = 0; k < 2; k++)
					{
						int32_t ci = load.init_nr.pieces[0].contact_idx[k];
						if (ci >= 0 && ci < (int32_t)load.init_nr.ncontacts)
						{
							const POINT2D *ep = getPoint2d_cp(
							    scrolled->points, k ? scrolled->points->npoints - 1 : 0);
							if (!p2d_same(ep, &load.init_nr.contacts[ci].coord))
								load.init_nr.pieces[0].contact_idx[k] = -1;
						}
					}
				}
				else
				{
					LWDEBUGG(1, lwline_as_lwgeom(scrolled), "Closed input became non closed");
				}
			}
		}
	}
	else
	{
		col = lwgeom_as_lwcollection(load.noded);
		if (col)
		{
			for (uint32_t ci = 0; ci < col->ngeoms; ci++)
				_lwt_NodedResultAddPiece(&load.init_nr, lwgeom_clone_deep(col->geoms[ci]), -1, -1);
		}
		else if (!lwgeom_is_empty(load.noded))
		{
			_lwt_NodedResultAddPiece(&load.init_nr, lwgeom_clone_deep(load.noded), -1, -1);
		}
		lwgeom_free(load.noded);
		load.noded = NULL;
	}

	/* 2.4. Split by pre-existing nodes
	 *
	 * Pre-existing nodes are isolated nodes AND endpoints
	 * of intersecting edges
	 */
	uint32_t first_endpoint = nearbyindex;
	if (load.state.nearbyedgecount)
	{
		nearbycount += load.state.nearbyedgecount * 2; /* make space for endpoints */
		load.state.nearby = lwrealloc(load.state.nearby, nearbycount * sizeof(LWGEOM *));
		for (int ei = 0; ei < load.state.nearbyedgecount; ei++)
		{
			LWLINE *edge = lwgeom_as_lwline(load.state.nearby[ei]);
			LWPOINT *startNode = lwline_get_lwpoint(edge, 0);
			LWPOINT *endNode = lwline_get_lwpoint(edge, edge->points->npoints - 1);
			/* TODO: only add if within distance to noded AND if not duplicated */
			load.state.nearby[nearbyindex++] = lwpoint_as_lwgeom(startNode);
			nearbynodecount++;
			load.state.nearby[nearbyindex++] = lwpoint_as_lwgeom(endNode);
			nearbynodecount++;
		}
	}
	if (nearbynodecount && load.init_nr.npieces > 0)
	{
		LWT_NodedResult split_nr = {0};

		col = lwcollection_construct(
		    MULTIPOINTTYPE, topo->srid, NULL, nearbynodecount, load.state.nearby + load.state.nearbyedgecount);
		LWGEOM *inodes = lwcollection_as_lwgeom(col);

		for (uint32_t pi = 0; pi < load.init_nr.npieces; pi++)
		{
			LWT_NodedPiece piece = load.init_nr.pieces[pi];
			LWGEOM *split = _lwt_split_by_nodes(piece.geom, inodes);

			if (!split)
			{
				_lwt_NodedResultAddPiece(
				    &split_nr, piece.geom, piece.contact_idx[0], piece.contact_idx[1]);
				load.init_nr.pieces[pi].geom = NULL;
				continue;
			}
			lwgeom_free(piece.geom);
			load.init_nr.pieces[pi].geom = NULL;

			LWCOLLECTION *scol = lwgeom_as_lwcollection(split);
			if (scol)
			{
				for (uint32_t si = 0; si < scol->ngeoms; si++)
				{
					int32_t c0 = (si == 0) ? piece.contact_idx[0] : -1;
					int32_t c1 = (si == scol->ngeoms - 1) ? piece.contact_idx[1] : -1;
					if (scol->geoms[si])
						scol->geoms[si]->srid = noded_srid;
					_lwt_NodedResultAddPiece(&split_nr, scol->geoms[si], c0, c1);
					scol->geoms[si] = NULL;
				}
				lwcollection_free(scol);
			}
			else
			{
				split->srid = noded_srid;
				_lwt_NodedResultAddPiece(&split_nr, split, piece.contact_idx[0], piece.contact_idx[1]);
			}
		}

		lwcollection_release(col);
		split_nr.contacts = load.init_nr.contacts;
		split_nr.ncontacts = load.init_nr.ncontacts;
		split_nr.contacts_cap = load.init_nr.contacts_cap;
		load.init_nr.contacts = NULL;
		load.init_nr.ncontacts = 0;
		load.init_nr.contacts_cap = 0;
		_lwt_NodedResultFree(&load.init_nr, true);
		load.init_nr = split_nr;
	}
	/* The earlier entries borrow node and edge geometries. */
	for (uint32_t i = first_endpoint; i < (uint32_t)nearbyindex; i++)
		lwgeom_free(load.state.nearby[i]);

	if (load.state.snapped_edges)
	{
		LW_ON_INTERRUPT({ return _lwt_FinishAddLine(&load, NULL); });
		for (int ei = 0; ei < load.state.nearbyedgecount; ei++)
		{
			if (!load.state.snapped_edges[ei])
				continue;
			if (-1 == lwt_ChangeEdgeGeom(
				      topo, load.state.nearby_edges[ei]->edge_id, load.state.snapped_edges[ei]))
			{
				_lwt_FinishAddLine(&load, NULL);
				lwerror("lwt_ChangeEdgeGeom failed");
				return NULL;
			}
		}
	}

	LWDEBUG(1, "Freeing up nearby elements");

	_lwt_CleanupAddLineNearby(&load.state);

	/* 3. For each (now-noded) segment, insert an edge */
	ngeoms = load.init_nr.npieces;
	LWDEBUGF(1, "Line was split into %d edges", ngeoms);

	/* TODO: refactor to first add all nodes (re-snapping edges if
	 * needed) and then check all edges for existing already
	 * ( so to save a DB scan for each edge to be added )
	 */
	uint64_t refs_cap = ngeoms > 0 ? ngeoms : 1;
	uint64_t work_steps = 0;
	uint64_t max_work_steps = ngeoms;
	/* Each queued piece consumes one work token, including pieces generated by
	 * late topology re-splitting. Keep the allowance proportional to the
	 * already-noded input: the previous fixed 10000-token reserve let a single
	 * drifting piece generate thousands of edges before the guard ran. */
	max_work_steps = max_work_steps * 16 + 32;
	uint64_t topo_rev = 0;
	GBOX edited_box = {0};
	bool has_edited_box = false;
	load.refs = lwalloc(sizeof(LWT_EdgeHistoryRef) * refs_cap);
	num = 0;

	/*
	 * A LIFO stack processes each split's pieces ahead of later input components,
	 * preserving component output order. Re-queuing is intended to remove a
	 * self-intersection, drop vertices, split a component at a topology contact,
	 * or attach a crossed edge to an endpoint node. These are local reductions,
	 * not a globally decreasing work measure: subsequent endpoint snapping or
	 * topology edits can recreate intersections. The work ceiling therefore
	 * remains a guard against repeated states; increasing it does not establish
	 * progress.
	 */
	_lwt_AddLineQueueAppendContacts(&load.queue, &load.init_nr);
	for (uint32_t gi = load.init_nr.npieces; gi > 0; gi--)
	{
		uint32_t idx = gi - 1;
		_lwt_AddLineQueuePush(&load.queue,
				      load.init_nr.pieces[idx].geom,
				      true,
				      false,
				      0,
				      0,
				      0,
				      load.init_nr.pieces[idx].contact_idx[0],
				      load.init_nr.pieces[idx].contact_idx[1]);
		load.init_nr.pieces[idx].geom = NULL;
	}
	_lwt_NodedResultFree(&load.init_nr, false);

	while (load.queue.count && (maxNewEdges < 0 || num_new_edges <= maxNewEdges))
	{
		LWT_AddLineWork item = load.queue.work[--load.queue.count];
		LWGEOM *g = item.geom;
		LWT_AddLineEdgeResult res;

		if (++work_steps > max_work_steps)
		{
			if (item.owned)
				lwgeom_free(g);
			_lwt_FinishAddLine(&load, NULL);
			lwerror("TopoGeo_AddLineString component re-noding exceeded its work limit");
			return NULL;
		}

		g->srid = noded_srid;

#if POSTGIS_DEBUG_LEVEL > 0
		{
			size_t sz;
			char *wkt = lwgeom_to_wkt(g, WKT_EXTENDED, 15, &sz);
			LWDEBUGF(1, "Component %" PRIu64 " of split line is: %s", work_steps - 1, wkt);
			lwfree(wkt);
		}
#endif

		bool step_topo_edited = false;
		load.queue.input = line;
		load.queue.input_refs = load.refs;
		load.queue.ninput_refs = (uint32_t)num;
		res = _lwt_AddLineEdge_split(topo,
					     &load.queue,
					     &item,
					     tol,
					     partial_snap,
					     line->points,
					     inputTol,
					     &load.seen,
					     &snap,
					     topo_rev,
					     &edited_box,
					     &has_edited_box,
					     &step_topo_edited);
		if (step_topo_edited)
			topo_rev++;
		num_new_edges += res.num_new_edges;
		LWDEBUGF(1,
			 "_lwt_AddLineEdge returned %" LWTFMT_ELEMID
			 " (forward ? %d), reported to create %d new edges (total new edges: %d)",
			 res.edge_id,
			 res.forward,
			 res.num_new_edges,
			 num_new_edges);
		if (item.owned)
			lwgeom_free(g);
		if (res.edge_id < 0)
			return _lwt_FinishAddLine(&load, NULL);

		if (res.requeued)
			continue;

		if (!res.edge_id)
		{
			LWDEBUGF(1, "Component %" PRIu64 " of split line collapsed", work_steps - 1);
		}
		else
		{
			LWDEBUGF(1,
				 "Component %" PRIu64 " of split line is %s edge %" LWTFMT_ELEMID,
				 work_steps - 1,
				 res.forward ? "forward" : "backward",
				 res.edge_id);
		}

		if (res.edge_id)
		{
			if (num == refs_cap)
			{
				refs_cap *= 2;
				load.refs = lwrealloc(load.refs, sizeof(LWT_EdgeHistoryRef) * refs_cap);
			}
			load.refs[num].node_idx = _lwt_EdgeHistoryGetCurrent(&load.history, res.edge_id);
			load.refs[num].dir = res.forward ? 1 : -1;
			num++;
		}
	}
	(void)topo_rev;
	if (maxNewEdges >= 0 && num_new_edges > maxNewEdges)
	{
		_lwt_FinishAddLine(&load, NULL);
		lwerror("Adding line to topology requires creating more edges than the requested limit of %d",
			maxNewEdges);
		return NULL;
	}

	const LWT_NodedContact *conflict = _lwt_AddLineFindFaceConflict(topo, &load.queue, &load.history);
	if (conflict)
	{
		char x[OUT_DOUBLE_BUFFER_SIZE], y[OUT_DOUBLE_BUFFER_SIZE];
		LWT_ELEMID crossing_edge = conflict->edge_id;
		lwprint_double(conflict->coord.x, OUT_MAX_DIGITS, x);
		lwprint_double(conflict->coord.y, OUT_MAX_DIGITS, y);
		char location[2 * OUT_DOUBLE_BUFFER_SIZE + sizeof("POINT( )")];
		snprintf(location, sizeof(location), "POINT(%s %s)", x, y);
		_lwt_FinishAddLine(&load, NULL);
		_lwt_ReportEdgeCrossing(crossing_edge, location);
		return NULL;
	}

	if (splits_out && nsplits_out)
		*splits_out = _lwt_EdgeHistoryExportSplits(&load.history, nsplits_out);
	ids = _lwt_EdgeHistoryExpandRefs(&load.history, load.refs, (uint32_t)num, nedges);
	return _lwt_FinishAddLine(&load, ids);
}

LWT_ELEMID *
_lwt_AddLineSnapExistingWithSplits(LWT_TOPOLOGY *topo,
				   LWLINE *line,
				   double tol,
				   int *nedges,
				   int max_edges,
				   bool automatic,
				   bool snap_existing_edges,
				   LWT_EDGE_SPLIT_DETAIL **splits_out,
				   uint32_t *nsplits_out)
{
	return _lwt_AddLine(
	    topo, line, tol, nedges, 1, max_edges, automatic, snap_existing_edges, splits_out, nsplits_out, NULL, NULL);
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
{
	return _lwt_AddLine(
	    topo, line, tol, nedges, 1, max_new_edges, automatic, snap_existing_edges, NULL, NULL, NULL, NULL);
}

static LWT_ELEMID *
_lwt_AddLineNoFaceWithPending(LWT_TOPOLOGY *topo,
			      LWLINE *line,
			      double tol,
			      int *nedges,
			      LWT_BATCH_NODE_LIST *pending_nodes,
			      LWT_BATCH_NODE_LIST *pending_edges)
{ return _lwt_AddLine(topo, line, tol, nedges, 0, -1, tol == -1, false, NULL, NULL, pending_nodes, pending_edges); }

LWT_ELEMID *
lwt_AddLineNoFace(LWT_TOPOLOGY *topo, LWLINE *line, double tol, int *nedges)
{ return _lwt_AddLineNoFaceWithPending(topo, line, tol, nedges, NULL, NULL); }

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
				/* Fall back to PointOnSurface unless interrupted; older GEOS can
				 * throw TopologyException on invalid polygons in the MBR fast path. */
				LW_ON_INTERRUPT({
					snprintf(errbuf, errsz, "PreparedCovers error: %s", lwgeom_geos_errmsg);
					return -1;
				});
			}
			else if (covers)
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
int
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

static bool
_lwt_ClosestSegmentWithinToleranceExact(const POINTARRAY *points,
					const POINT2D *point,
					double tolerance,
					uint32_t *segment)
{
	LWT_SEG_DIST_MPQ_WS ws = {0};
	mpq_t limit;
	bool found = false;
	if (!isfinite(tolerance) || tolerance < 0)
		return false;
	_lwt_seg_dist_mpq_ws_init(&ws);
	mpq_init(limit);
	mpq_set_d(limit, tolerance);
	mpq_mul(limit, limit, limit);
	for (uint32_t i = 1; i < points->npoints; ++i)
	{
		const POINT2D *a = getPoint2d_cp(points, i - 1);
		const POINT2D *b = getPoint2d_cp(points, i);
		if (P2D_SAME_STRICT(a, b))
			continue;
		_lwt_segment_dist_sqr_mpq_ws(&ws, point, a, b, ws.cand_q);
		if (mpq_cmp(ws.cand_q, limit) <= 0 && (!found || mpq_cmp(ws.cand_q, ws.best_q) < 0))
		{
			found = true;
			*segment = i - 1;
			mpq_set(ws.best_q, ws.cand_q);
		}
	}
	mpq_clear(limit);
	_lwt_seg_dist_mpq_ws_clear(&ws);
	return found;
}

static bool
_lwt_PointWithinToleranceAllEdges(const LWT_ISO_EDGE *edges, uint64_t num, const POINT2D *point, double tolerance)
{
	for (uint64_t i = 0; i < num; ++i)
	{
		uint32_t segment;
		if (!_lwt_ClosestSegmentWithinToleranceExact(edges[i].geom->points, point, tolerance, &segment))
			return false;
	}
	return true;
}

/* Repair only a rounded closest-point witness whose recomputed distance
 * exceeds the caller's budget. Require exact squared-distance certificates
 * for the source, the edge, and the new common target. Leave the witness
 * unchanged and return false when the repair is unavailable. */
static bool
_lwt_RepairProjectedPoint(const LWLINE *line, const LWPOINT *source, double tolerance, LWPOINT *projected)
{
	const POINT2D *input = getPoint2d_cp(source->point, 0);
	const POINT2D *old = getPoint2d_cp(projected->point, 0);
	double distance;
	uint32_t segment;
	POINT4D candidate;
	LWT_SEG_DIST_MPQ_WS ws = {0};
	mpq_t limit;
	ptarray_closest_segment_2d(line->points, old, &distance);
	if (!(distance > tolerance) ||
	    !_lwt_ClosestSegmentWithinToleranceExact(line->points, input, tolerance, &segment))
		return false;
	_lwt_seg_dist_mpq_ws_init(&ws);
	mpq_init(limit);
	mpq_set_d(limit, tolerance);
	mpq_mul(limit, limit, limit);
	const POINT2D *a = getPoint2d_cp(line->points, segment);
	const POINT2D *b = getPoint2d_cp(line->points, segment + 1);
	_lwt_segment_dist_sqr_mpq_ws(&ws, input, a, b, ws.cand_q);
	getPoint4d_p(projected->point, 0, &candidate);
	if (mpq_sgn(ws.dot) <= 0)
	{
		candidate.x = a->x;
		candidate.y = a->y;
	}
	else if (mpq_cmp(ws.dot, ws.ab_len_sqr) >= 0)
	{
		candidate.x = b->x;
		candidate.y = b->y;
	}
	else
	{
		mpq_div(ws.dot, ws.dot, ws.ab_len_sqr);
		mpq_mul(ws.num, ws.dot, ws.ba_x);
		mpq_add(ws.num, ws.ax, ws.num);
		candidate.x = _lwt_mpq_round_nearest(ws.num, NULL, NULL);
		mpq_mul(ws.num, ws.dot, ws.ba_y);
		mpq_add(ws.num, ws.ay, ws.num);
		candidate.y = _lwt_mpq_round_nearest(ws.num, NULL, NULL);
	}
	_lwt_segment_dist_sqr_mpq_ws(&ws, (POINT2D *)&candidate, a, b, ws.cand_q);
	bool valid = mpq_cmp(ws.cand_q, limit) <= 0;
	_lwt_segment_dist_sqr_mpq_ws(&ws, (POINT2D *)&candidate, input, input, ws.cand_q);
	valid = valid && mpq_cmp(ws.cand_q, limit) <= 0;
	if (valid)
	{
		ptarray_set_point4d(projected->point, 0, &candidate);
		lwgeom_drop_bbox(lwpoint_as_lwgeom(projected));
	}
	mpq_clear(limit);
	_lwt_seg_dist_mpq_ws_clear(&ws);
	return valid;
}

/* Insert the checked split target as a vertex, keeping the original vertices
 * and topology endpoints. The caller must still run ChangeEdgeGeom. */
static LWLINE *
_lwt_InsertSplitTarget(const LWLINE *line, const LWPOINT *target, double tolerance)
{
	uint32_t segment;
	const POINT2D *target2d = getPoint2d_cp(target->point, 0);
	if (!_lwt_ClosestSegmentWithinToleranceExact(line->points, target2d, tolerance, &segment))
		return NULL;
	const POINT2D *a = getPoint2d_cp(line->points, segment);
	const POINT2D *b = getPoint2d_cp(line->points, segment + 1);
	POINTARRAY *points = ptarray_clone_deep(line->points);
	if (!p2d_same(target2d, a) && !p2d_same(target2d, b))
	{
		POINT4D target4d;
		getPoint4d_p(target->point, 0, &target4d);
		if (ptarray_insert_point(points, &target4d, segment + 1) != LW_SUCCESS)
		{
			ptarray_free(points);
			return NULL;
		}
	}
	return lwline_construct(line->srid, NULL, points);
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

void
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
				_lwt_release_edges(closestEdge, 1);
				PGTOPO_BE_ERROR();
				/* cberror(topo->be_data, "Error from cb_getClosestEdge"); */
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
				LWT_ELEMID eid = closestEdge->edge_id;
				_lwt_release_edges(edges, numedges);
				_lwt_release_edges(closestEdge, 1);
				lwerror("Unexpected backend return: getEdgeByNode(%" LWTFMT_ELEMID
					") returns no edges when we previously found edge %" LWTFMT_ELEMID
					" ending on that node",
					closestNode,
					eid);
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
			POINT2D cp = *closestPointOnEdge;
			_lwt_release_edges(closestEdge, 1);
			lwerror("error computing azimuth of query point [%.15g %.15g,%.15g %.15g]",
				cp.x,
				cp.y,
				queryPoint->x,
				queryPoint->y);
			return -1;
		}

		LWDEBUGF(1, "Query point edgeend [%.15g %.15g,%.15g %.15g]", ee.np.x, ee.np.y, ee.myp.x, ee.myp.y);

		int found = _lwt_FindAdjacentEdges(topo, closestNode, &ee, NULL, -1);
		if (found < 0)
		{
			_lwt_release_edges(closestEdge, 1);
			return -1;
		}
		if (!found)
		{
			LWT_ELEMID eid = closestEdge->edge_id;
			_lwt_release_edges(closestEdge, 1);
			lwerror("Unexpected backend return: _lwt_FindAdjacentEdges(%" LWTFMT_ELEMID
				") found no edges when we previously found edge %" LWTFMT_ELEMID " ending on that node",
				closestNode,
				eid);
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
			POINT2D cp = *closestPointOnEdge;
			_lwt_release_edges(closestEdge, 1);
			lwerror("error computing direction of segment to closest point [%.15g %.15g]", cp.x, cp.y);
			return -1;
		}
		if (!nextVertex)
		{
			POINT2D cp = *closestPointOnEdge;
			_lwt_release_edges(closestEdge, 1);
			lwerror("error computing direction of segment from closest point [%.15g %.15g]", cp.x, cp.y);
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
			_lwt_release_edges(closestEdge, 1);
			lwerror("Unexpected collinearity reported from lwt_segment_side_robust");
			return -1;
		}
	}

	_lwt_release_edges(closestEdge, 1);
	return containingFace;
}

#define LWT_BATCH_SQL_CHUNK 4096

typedef struct {
	LWGEOM **lines;
	uint32_t nlines;
	uint32_t lines_cap;
	LWPOINT **points;
	uint32_t npoints;
	uint32_t points_cap;
	bool point_before_line;
} LWT_LOAD_BATCH;

static void
_lwt_LoadBatchPushLine(LWT_LOAD_BATCH *b, LWGEOM *line_geom)
{
	if (b->nlines == b->lines_cap)
	{
		b->lines_cap = b->lines_cap ? b->lines_cap * 2 : 16;
		b->lines = b->lines ? lwrealloc(b->lines, b->lines_cap * sizeof(LWGEOM *))
				    : lwalloc(b->lines_cap * sizeof(LWGEOM *));
	}
	if (b->npoints > 0)
		b->point_before_line = true;
	b->lines[b->nlines++] = line_geom;
}

static void
_lwt_LoadBatchPushPoint(LWT_LOAD_BATCH *b, LWPOINT *pt)
{
	if (b->npoints == b->points_cap)
	{
		b->points_cap = b->points_cap ? b->points_cap * 2 : 16;
		b->points = b->points ? lwrealloc(b->points, b->points_cap * sizeof(LWPOINT *))
				      : lwalloc(b->points_cap * sizeof(LWPOINT *));
	}
	b->points[b->npoints++] = pt;
}

static void
_lwt_LoadBatchFreeLines(LWT_LOAD_BATCH *b)
{
	uint32_t i;

	if (b->lines)
	{
		for (i = 0; i < b->nlines; i++)
			lwgeom_free(b->lines[i]);
		lwfree(b->lines);
		b->lines = NULL;
	}
	b->nlines = 0;
	b->lines_cap = 0;
}

static void
_lwt_LoadBatchFree(LWT_LOAD_BATCH *b)
{
	_lwt_LoadBatchFreeLines(b);
	if (b->points)
	{
		lwfree(b->points);
		b->points = NULL;
	}
	b->npoints = 0;
	b->points_cap = 0;
}

static bool
_lwt_LoadBatchCollectWalk(const LWGEOM *geom,
			  LWT_LOAD_BATCH *b,
			  int32_t srid,
			  uint32_t *line_count,
			  uint32_t line_limit)
{
	if (!geom)
		return true;

	switch (geom->type)
	{
	case POINTTYPE: {
		if (b)
			_lwt_LoadBatchPushPoint(b, lwgeom_as_lwpoint(geom));
		return true;
	}
	case LINETYPE: {
		LWLINE *ln = lwgeom_as_lwline(geom);
		if (!lwline_is_empty(ln))
		{
			if (b)
			{
				POINTARRAY *pa = ptarray_clone(ln->points);
				_lwt_LoadBatchPushLine(b, lwline_as_lwgeom(lwline_construct(srid, NULL, pa)));
			}
			(*line_count)++;
		}
		return true;
	}
	case POLYGONTYPE: {
		const LWPOLY *poly = lwgeom_as_lwpoly(geom);
		uint32_t i;
		if (!lwpoly_is_empty(poly))
		{
			for (i = 0; i < poly->nrings; i++)
			{
				if (!poly->rings[i] || poly->rings[i]->npoints < 2)
					continue;
				if (b)
				{
					POINTARRAY *pa = ptarray_clone(poly->rings[i]);
					_lwt_LoadBatchPushLine(b, lwline_as_lwgeom(lwline_construct(srid, NULL, pa)));
				}
				if (++(*line_count) >= line_limit)
					return true;
			}
		}
		return true;
	}
	case MULTIPOINTTYPE:
	case MULTILINETYPE:
	case MULTIPOLYGONTYPE:
	case COLLECTIONTYPE: {
		const LWCOLLECTION *coll = (const LWCOLLECTION *)geom;
		uint32_t i;
		if (!b && geom->type == MULTIPOINTTYPE)
			return true;
		for (i = 0; i < coll->ngeoms; i++)
		{
			if (!_lwt_LoadBatchCollectWalk(coll->geoms[i], b, srid, line_count, line_limit))
				return false;
			if (*line_count >= line_limit)
				return true;
		}
		return true;
	}
	default:
		if (!b)
			return true;
		lwerror("%s: Unsupported geometry type: %s", __func__, lwtype_name(geom->type));
		return false;
	}
}

uint32_t
_lwt_CountLoadGeometryLinework(const LWGEOM *geom, uint32_t limit)
{
	uint32_t count = 0;
	if (!geom || lwgeom_is_empty(geom) || limit == 0)
		return 0;
	_lwt_LoadBatchCollectWalk(geom, NULL, SRID_UNKNOWN, &count, limit);
	return count < limit ? count : limit;
}

static bool
_lwt_LoadBatchCollect(const LWGEOM *geom, LWT_LOAD_BATCH *b, int32_t srid)
{
	uint32_t count = 0;
	return _lwt_LoadBatchCollectWalk(geom, b, srid, &count, UINT32_MAX);
}

static bool
_lwt_LoadBatchExtractNodedLines(const LWGEOM *geom, LWT_LOAD_BATCH *b, int32_t srid)
{
	if (!geom || lwgeom_is_empty(geom))
		return true;

	switch (geom->type)
	{
	case LINETYPE: {
		LWLINE *ln = lwgeom_as_lwline(geom);
		if (!lwline_is_empty(ln))
		{
			POINTARRAY *pa = ptarray_clone_deep(ln->points);
			_lwt_LoadBatchPushLine(b, lwline_as_lwgeom(lwline_construct(srid, NULL, pa)));
		}
		return true;
	}
	case MULTILINETYPE:
	case COLLECTIONTYPE: {
		const LWCOLLECTION *coll = (const LWCOLLECTION *)geom;
		uint32_t i;
		for (i = 0; i < coll->ngeoms; i++)
		{
			if (!_lwt_LoadBatchExtractNodedLines(coll->geoms[i], b, srid))
				return false;
		}
		return true;
	}
	default:
		return false;
	}
}

static bool _lwt_ResolveBatchFaces(LWT_TOPOLOGY *topo, const LWT_BATCH_NODE_LIST *pending_edges);
static bool _lwt_ResolvePendingIsoNodes(LWT_TOPOLOGY *topo, const LWT_BATCH_NODE_LIST *pending_nodes);

static void
_lwt_LoadGeometryRecursive(LWT_TOPOLOGY *topo,
			   LWGEOM *geom,
			   double tol,
			   bool no_face,
			   LWT_BATCH_NODE_LIST *pending_nodes,
			   LWT_BATCH_NODE_LIST *pending_edges,
			   bool *saw_line,
			   bool *failed)
{
	if (failed && *failed)
		return;

	switch (geom->type)
	{
	case POINTTYPE: {
		LWPOINT *pt = lwgeom_as_lwpoint(geom);
		if (!no_face || lwpoint_is_empty(pt))
			lwt_LoadPoint(topo, pt, tol);
		else
		{
			/* Flush any pending -1 or snapped edges before calling lwt_LoadPoint
			 * so snapping a point onto existing edges can split newly closed
			 * rings and update face MBRs normally. */
			if (saw_line && *saw_line)
			{
				if (!_lwt_ResolveBatchFaces(topo, pending_edges))
				{
					if (failed)
						*failed = true;
					return;
				}
				if (pending_edges)
					pending_edges->count = 0;
				if (pending_nodes)
				{
					if (!_lwt_ResolvePendingIsoNodes(topo, pending_nodes))
					{
						if (failed)
							*failed = true;
						return;
					}
					pending_nodes->count = 0;
				}
				*saw_line = false;
			}
			lwt_LoadPoint(topo, pt, tol);
		}
		return;
	}
	case LINETYPE: {
		LWLINE *line = lwgeom_as_lwline(geom);
		if (!no_face)
			lwt_LoadLine(topo, line, tol, tol == -1);
		else
		{
			int nedges = 0;
			LWT_ELEMID *ids;
			if (!lwline_is_empty(line) && saw_line)
				*saw_line = true;
			ids = _lwt_AddLineNoFaceWithPending(topo, line, tol, &nedges, pending_nodes, pending_edges);
			if (ids)
				lwfree(ids);
			if (nedges < 0 && failed)
				*failed = true;
		}
		return;
	}
	case POLYGONTYPE: {
		LWPOLY *poly = lwgeom_as_lwpoly(geom);
		uint32_t i;
		if (!no_face)
			lwt_LoadPolygon(topo, poly, tol, tol == -1);
		else
		{
			for (i = 0; i < poly->nrings; i++)
			{
				POINTARRAY *pa;
				LWLINE *line;
				int nedges = 0;
				LWT_ELEMID *ids;
				if (!poly->rings[i] || poly->rings[i]->npoints < 2)
					continue;
				if (saw_line)
					*saw_line = true;
				pa = ptarray_clone(poly->rings[i]);
				line = lwline_construct(topo->srid, NULL, pa);
				ids = _lwt_AddLineNoFaceWithPending(
				    topo, line, tol, &nedges, pending_nodes, pending_edges);
				lwline_free(line);
				if (ids)
					lwfree(ids);
				if (nedges < 0)
				{
					if (failed)
						*failed = true;
					return;
				}
			}
		}
		return;
	}
	case MULTILINETYPE:
	case MULTIPOLYGONTYPE:
	case MULTIPOINTTYPE:
	case COLLECTIONTYPE: {
		LWCOLLECTION *coll = (LWCOLLECTION *)geom;
		uint32_t i;
		for (i = 0; i < coll->ngeoms; i++)
		{
			_lwt_LoadGeometryRecursive(
			    topo, coll->geoms[i], tol, no_face, pending_nodes, pending_edges, saw_line, failed);
			if (failed && *failed)
				return;
		}
		return;
	}
	default:
		lwerror("Unsupported geometry type: %s", lwtype_name(geom->type));
		return;
	}
}

typedef struct {
	LWT_ELEMID old_face;
	const GBOX *box;
} LWT_BATCH_FACE_BOX;

static int
_lwt_BatchFaceBoxCmp(const void *a, const void *b)
{
	const LWT_BATCH_FACE_BOX *fa = (const LWT_BATCH_FACE_BOX *)a;
	const LWT_BATCH_FACE_BOX *fb = (const LWT_BATCH_FACE_BOX *)b;
	return (fa->old_face > fb->old_face) - (fa->old_face < fb->old_face);
}

static inline bool
_lwt_ResolveSymFace(LWT_ELEMID face_id, const LWT_ELEMID *sym_to_actual, uint64_t n_new_faces, LWT_ELEMID *out)
{
	uint64_t idx;

	if (face_id >= 0)
	{
		*out = face_id;
		return true;
	}
	idx = (uint64_t)(-(face_id + 1));
	if (!sym_to_actual || idx >= n_new_faces)
		return false;
	*out = sym_to_actual[idx];
	return true;
}

static bool
_lwt_ResolveBatchFaces(LWT_TOPOLOGY *topo, const LWT_BATCH_NODE_LIST *pending_edges)
{
	LWT_ELEMID minus_one = -1;
	uint64_t nseeds = 1;
	LWT_ISO_EDGE *seed_edges = lwt_be_getEdgeByFace(topo, &minus_one, &nseeds, LWT_COL_EDGE_EDGE_ID, NULL);
	LWT_ISO_EDGE *extra_edges = NULL;
	uint64_t nextra = 0;
	uint64_t total_seeds = 0;
	uint64_t nuniq = 0;
	LWT_ELEMID *seeds;
	LWT_REPAIR_PLAN *plan;
	uint64_t n_new_faces = 0, n_upd_faces = 0, n_extra_ins = 0;
	LWT_ELEMID *sym_to_actual = NULL;
	GBOX *new_face_boxes = NULL;
	LWT_ISO_FACE *new_faces = NULL;
	LWT_ISO_FACE *upd_faces = NULL;
	LWT_ISO_EDGE *upd_edges = NULL;
	LWT_ISO_NODE *upd_nodes = NULL;
	uint64_t n_upd_nodes = 0, upd_nodes_cap = 0;
	LWT_BATCH_FACE_BOX *node_boxes = NULL;
	uint64_t n_node_boxes = 0;
	uint64_t i, k, off;
	bool ok = true;

	if (nseeds == UINT64_MAX)
	{
		if (seed_edges)
			_lwt_release_edges(seed_edges, 0);
		PGTOPO_BE_ERROR();
		return false;
	}
	if (pending_edges && pending_edges->count)
	{
		nextra = pending_edges->count;
		extra_edges = lwt_be_getEdgeById(topo, pending_edges->ids, &nextra, LWT_COL_EDGE_EDGE_ID);
		if (nextra == UINT64_MAX)
		{
			if (seed_edges)
				_lwt_release_edges(seed_edges, nseeds);
			if (extra_edges)
				_lwt_release_edges(extra_edges, 0);
			PGTOPO_BE_ERROR();
			return false;
		}
	}
	total_seeds = nseeds + nextra;
	if (!total_seeds)
	{
		if (seed_edges)
			_lwt_release_edges(seed_edges, 0);
		if (extra_edges)
			_lwt_release_edges(extra_edges, 0);
		return true;
	}

	seeds = lwalloc(total_seeds * sizeof(LWT_ELEMID));
	for (i = 0; i < nseeds; i++)
		seeds[nuniq++] = seed_edges[i].edge_id;
	for (i = 0; i < nextra; i++)
		seeds[nuniq++] = extra_edges[i].edge_id;
	if (seed_edges)
		_lwt_release_edges(seed_edges, nseeds);
	if (extra_edges)
		_lwt_release_edges(extra_edges, nextra);

	_lwt_sort_unique_elemids(seeds, &nuniq);
	plan = _lwt_RepairPlanFacesForBatch(topo, seeds, nuniq, 0);
	lwfree(seeds);
	if (!plan)
		return false;

	if (plan->num_refusals)
	{
		LWT_REPAIR_REFUSAL ref = plan->refusals[0];
		_lwt_RepairPlanFree(plan);
		lwerror("Batch face registration failed (reason %d, face %" LWTFMT_ELEMID ", edge %" LWTFMT_ELEMID ")",
			(int)ref.reason,
			ref.face_id,
			ref.edge_id);
		return false;
	}

	/* Batch loading only supports creating or splitting faces; reject any
	 * merge/retirement plan before applying face or edge updates. */
	if (plan->num_retired > 0)
	{
		_lwt_RepairPlanFree(plan);
		lwerror("Batch face registration does not support face retirement");
		return false;
	}
	for (i = 0; i < plan->num_lineage; i++)
	{
		LWT_REPAIR_ROLE role = plan->lineage[i].role;
		if (role != LWT_REPAIR_KEEP && role != LWT_REPAIR_SPLIT && role != LWT_REPAIR_CREATE)
		{
			_lwt_RepairPlanFree(plan);
			lwerror("Batch face registration does not support face lineage role %d", (int)role);
			return false;
		}
	}

	for (i = 0; i < plan->num_faces; i++)
	{
		if (plan->faces[i].insert)
		{
			if (plan->faces[i].face_id < 0)
			{
				uint64_t sym_idx = (uint64_t)(-plan->faces[i].face_id - 1);
				if (sym_idx + 1 > n_new_faces)
					n_new_faces = sym_idx + 1;
			}
			else
			{
				n_extra_ins++;
			}
		}
		else
		{
			n_upd_faces++;
		}
	}

	if (n_new_faces)
	{
		uint64_t *sym_indices = lwalloc(n_new_faces * sizeof(uint64_t));
		uint64_t count = 0;

		sym_to_actual = lwalloc0(n_new_faces * sizeof(LWT_ELEMID));
		new_face_boxes = lwalloc0(n_new_faces * sizeof(GBOX));
		new_faces = lwalloc(n_new_faces * sizeof(LWT_ISO_FACE));

		for (i = 0; i < plan->num_faces; i++)
		{
			uint64_t sym_idx;
			if (!plan->faces[i].insert || plan->faces[i].face_id >= 0)
				continue;
			sym_idx = (uint64_t)(-(plan->faces[i].face_id + 1));
			new_face_boxes[sym_idx] = plan->faces[i].mbr;
			new_faces[count].face_id = -1;
			new_faces[count].mbr = &new_face_boxes[sym_idx];
			sym_indices[count] = sym_idx;
			count++;
		}

		for (off = 0; off < count; off += LWT_BATCH_SQL_CHUNK)
		{
			uint64_t chunk = count - off < LWT_BATCH_SQL_CHUNK ? count - off : LWT_BATCH_SQL_CHUNK;
			int ret = lwt_be_insertFaces(topo, new_faces + off, chunk);
			if (ret != (int)chunk)
			{
				lwfree(sym_indices);
				lwfree(new_faces);
				lwfree(new_face_boxes);
				lwfree(sym_to_actual);
				_lwt_RepairPlanFree(plan);
				PGTOPO_BE_ERROR();
				return false;
			}
		}
		for (k = 0; k < count; k++)
			sym_to_actual[sym_indices[k]] = new_faces[k].face_id;

		lwfree(sym_indices);
		lwfree(new_faces);
		new_faces = NULL;
	}

	if (n_extra_ins)
	{
		LWT_ISO_FACE *extra = lwalloc(n_extra_ins * sizeof(LWT_ISO_FACE));
		uint64_t count = 0;
		for (i = 0; i < plan->num_faces; i++)
		{
			if (!plan->faces[i].insert || plan->faces[i].face_id < 0)
				continue;
			extra[count].face_id = plan->faces[i].face_id;
			extra[count].mbr = &plan->faces[i].mbr;
			count++;
		}
		for (off = 0; off < count; off += LWT_BATCH_SQL_CHUNK)
		{
			uint64_t chunk = count - off < LWT_BATCH_SQL_CHUNK ? count - off : LWT_BATCH_SQL_CHUNK;
			int ret = lwt_be_insertFaces(topo, extra + off, chunk);
			if (ret != (int)chunk)
			{
				lwfree(extra);
				if (new_face_boxes)
					lwfree(new_face_boxes);
				if (sym_to_actual)
					lwfree(sym_to_actual);
				_lwt_RepairPlanFree(plan);
				PGTOPO_BE_ERROR();
				return false;
			}
		}
		lwfree(extra);
	}

	if (n_upd_faces)
	{
		uint64_t count = 0;
		upd_faces = lwalloc(n_upd_faces * sizeof(LWT_ISO_FACE));
		for (i = 0; i < plan->num_faces; i++)
		{
			if (plan->faces[i].insert)
				continue;
			upd_faces[count].face_id = plan->faces[i].face_id;
			upd_faces[count].mbr = &plan->faces[i].mbr;
			count++;
		}
		for (off = 0; off < count; off += LWT_BATCH_SQL_CHUNK)
		{
			uint64_t chunk = count - off < LWT_BATCH_SQL_CHUNK ? count - off : LWT_BATCH_SQL_CHUNK;
			uint64_t ret = lwt_be_updateFacesById(topo, upd_faces + off, chunk);
			if (ret != chunk)
			{
				lwfree(upd_faces);
				if (new_face_boxes)
					lwfree(new_face_boxes);
				if (sym_to_actual)
					lwfree(sym_to_actual);
				_lwt_RepairPlanFree(plan);
				PGTOPO_BE_ERROR();
				return false;
			}
		}
		lwfree(upd_faces);
		upd_faces = NULL;
	}

	if (plan->num_edges)
	{
		upd_edges = lwalloc(plan->num_edges * sizeof(LWT_ISO_EDGE));
		for (i = 0; i < plan->num_edges; i++)
		{
			LWT_ELEMID fl = plan->edges[i].face_left;
			LWT_ELEMID fr = plan->edges[i].face_right;
			upd_edges[i].edge_id = plan->edges[i].edge_id;
			if (!_lwt_ResolveSymFace(fl, sym_to_actual, n_new_faces, &upd_edges[i].face_left) ||
			    !_lwt_ResolveSymFace(fr, sym_to_actual, n_new_faces, &upd_edges[i].face_right))
			{
				lwfree(upd_edges);
				if (new_face_boxes)
					lwfree(new_face_boxes);
				if (sym_to_actual)
					lwfree(sym_to_actual);
				_lwt_RepairPlanFree(plan);
				lwerror("Batch face plan referenced missing symbolic face");
				return false;
			}
		}
		for (off = 0; off < plan->num_edges; off += LWT_BATCH_SQL_CHUNK)
		{
			uint64_t chunk =
			    plan->num_edges - off < LWT_BATCH_SQL_CHUNK ? plan->num_edges - off : LWT_BATCH_SQL_CHUNK;
			int ret = lwt_be_updateEdgesById(
			    topo, upd_edges + off, (int)chunk, LWT_COL_EDGE_FACE_LEFT | LWT_COL_EDGE_FACE_RIGHT);
			if (ret != (int)chunk)
			{
				lwfree(upd_edges);
				if (new_face_boxes)
					lwfree(new_face_boxes);
				if (sym_to_actual)
					lwfree(sym_to_actual);
				_lwt_RepairPlanFree(plan);
				PGTOPO_BE_ERROR();
				return false;
			}
		}
		lwfree(upd_edges);
		upd_edges = NULL;
	}

	/* Update TopoGeometries for split existing faces. */
	for (i = 0; i < plan->num_lineage; i++)
	{
		LWT_ELEMID old_face = plan->lineage[i].old_face;
		LWT_ELEMID new_face = plan->lineage[i].new_face;
		LWT_ELEMID actual_new;
		if (plan->lineage[i].role != LWT_REPAIR_SPLIT || old_face <= 0)
			continue;
		if (!_lwt_ResolveSymFace(new_face, sym_to_actual, n_new_faces, &actual_new))
		{
			if (new_face_boxes)
				lwfree(new_face_boxes);
			if (sym_to_actual)
				lwfree(sym_to_actual);
			_lwt_RepairPlanFree(plan);
			lwerror("Batch face plan referenced missing symbolic face");
			return false;
		}
		if (actual_new == old_face)
			continue;
		if (!lwt_be_updateTopoGeomFaceSplit(topo, old_face, actual_new, -1))
		{
			if (new_face_boxes)
				lwfree(new_face_boxes);
			if (sym_to_actual)
				lwfree(sym_to_actual);
			_lwt_RepairPlanFree(plan);
			PGTOPO_BE_ERROR();
			return false;
		}
	}

	/* Update isolated nodes that previously belonged to an old face (including
	 * universe 0) and now lie inside a newly created face. Group lineage
	 * entries by old_face first because plan->lineage is not sorted by old_face. */
	if (plan->num_lineage && new_face_boxes)
	{
		node_boxes = lwalloc(plan->num_lineage * sizeof(LWT_BATCH_FACE_BOX));
		for (i = 0; i < plan->num_lineage; i++)
		{
			LWT_REPAIR_ROLE role = plan->lineage[i].role;
			LWT_ELEMID nf = plan->lineage[i].new_face;
			if ((role == LWT_REPAIR_CREATE || role == LWT_REPAIR_SPLIT) && nf < 0)
			{
				node_boxes[n_node_boxes].old_face = plan->lineage[i].old_face;
				node_boxes[n_node_boxes].box = &new_face_boxes[-nf - 1];
				n_node_boxes++;
			}
		}
		if (n_node_boxes > 1)
			qsort(node_boxes, n_node_boxes, sizeof(LWT_BATCH_FACE_BOX), _lwt_BatchFaceBoxCmp);
	}
	for (i = 0; ok && i < n_node_boxes;)
	{
		LWT_ELEMID old_face = node_boxes[i].old_face;
		GBOX union_box = *node_boxes[i].box;
		uint64_t j = i + 1;
		uint64_t nnodes = 1;
		LWT_ISO_NODE *nodes;

		while (j < n_node_boxes && node_boxes[j].old_face == old_face)
		{
			gbox_merge(node_boxes[j].box, &union_box);
			j++;
		}
		i = j;

		nodes = lwt_be_getNodeByFace(
		    topo, &old_face, &nnodes, LWT_COL_NODE_NODE_ID | LWT_COL_NODE_GEOM, &union_box);
		if (nnodes == UINT64_MAX)
		{
			if (nodes)
				_lwt_release_nodes(nodes, 0);
			ok = false;
			PGTOPO_BE_ERROR();
			break;
		}
		for (k = 0; k < nnodes; k++)
		{
			LWT_ELEMID cf = lwt_GetFaceContainingPoint(topo, nodes[k].geom);
			if (cf < 0)
			{
				ok = false;
				break;
			}
			if (cf != old_face)
			{
				if (n_upd_nodes == upd_nodes_cap)
				{
					upd_nodes_cap = upd_nodes_cap ? upd_nodes_cap * 2 : 16;
					upd_nodes = upd_nodes
							? lwrealloc(upd_nodes, upd_nodes_cap * sizeof(LWT_ISO_NODE))
							: lwalloc(upd_nodes_cap * sizeof(LWT_ISO_NODE));
				}
				upd_nodes[n_upd_nodes].node_id = nodes[k].node_id;
				upd_nodes[n_upd_nodes].containing_face = cf;
				n_upd_nodes++;
			}
		}
		if (nodes)
			_lwt_release_nodes(nodes, nnodes);
	}
	if (node_boxes)
		lwfree(node_boxes);

	if (ok && n_upd_nodes)
	{
		for (off = 0; off < n_upd_nodes; off += LWT_BATCH_SQL_CHUNK)
		{
			uint64_t chunk =
			    n_upd_nodes - off < LWT_BATCH_SQL_CHUNK ? n_upd_nodes - off : LWT_BATCH_SQL_CHUNK;
			int ret =
			    lwt_be_updateNodesById(topo, upd_nodes + off, (int)chunk, LWT_COL_NODE_CONTAINING_FACE);
			if (ret != (int)chunk)
			{
				ok = false;
				PGTOPO_BE_ERROR();
				break;
			}
		}
	}

	if (upd_nodes)
		lwfree(upd_nodes);
	if (new_face_boxes)
		lwfree(new_face_boxes);
	if (sym_to_actual)
		lwfree(sym_to_actual);
	_lwt_RepairPlanFree(plan);
	return ok;
}

static bool
_lwt_ResolvePendingIsoNodes(LWT_TOPOLOGY *topo, const LWT_BATCH_NODE_LIST *pending_nodes)
{
	LWT_ISO_NODE *fetched;
	LWT_ISO_NODE *updates = NULL;
	uint64_t n = pending_nodes->count;
	uint64_t nupd = 0;
	uint64_t i, off;

	if (!pending_nodes->count)
		return true;

	fetched = lwt_be_getNodeById(topo, pending_nodes->ids, &n, LWT_COL_NODE_ALL);
	if (n == UINT64_MAX)
	{
		if (fetched)
			_lwt_release_nodes(fetched, 0);
		PGTOPO_BE_ERROR();
		return false;
	}
	if (!n || !fetched)
	{
		if (fetched)
			_lwt_release_nodes(fetched, 0);
		return true;
	}

	updates = lwalloc(n * sizeof(LWT_ISO_NODE));
	for (i = 0; i < n; i++)
	{
		uint64_t nedges = 1;
		LWT_ISO_EDGE *inc;
		LWT_ELEMID cf;

		if (fetched[i].containing_face != -1)
			continue;
		/* Only isolated nodes (no incident edges) need a containing_face. */
		inc = lwt_be_getEdgeByNode(topo, &fetched[i].node_id, &nedges, LWT_COL_EDGE_EDGE_ID);
		if (nedges == UINT64_MAX)
		{
			if (inc)
				_lwt_release_edges(inc, 0);
			lwfree(updates);
			_lwt_release_nodes(fetched, n);
			PGTOPO_BE_ERROR();
			return false;
		}
		if (inc)
			_lwt_release_edges(inc, nedges);
		if (nedges > 0)
			continue;

		cf = lwt_GetFaceContainingPoint(topo, fetched[i].geom);
		if (cf < 0)
		{
			lwfree(updates);
			_lwt_release_nodes(fetched, n);
			return false;
		}
		updates[nupd].node_id = fetched[i].node_id;
		updates[nupd].containing_face = cf;
		nupd++;
	}
	_lwt_release_nodes(fetched, n);

	for (off = 0; off < nupd; off += LWT_BATCH_SQL_CHUNK)
	{
		uint64_t chunk = nupd - off < LWT_BATCH_SQL_CHUNK ? nupd - off : LWT_BATCH_SQL_CHUNK;
		int ret = lwt_be_updateNodesById(topo, updates + off, (int)chunk, LWT_COL_NODE_CONTAINING_FACE);
		if (ret != (int)chunk)
		{
			lwfree(updates);
			PGTOPO_BE_ERROR();
			return false;
		}
	}
	lwfree(updates);
	return true;
}

static int
_lwt_Point2DCmp(const void *a, const void *b)
{
	const POINT2D *pa = (const POINT2D *)a;
	const POINT2D *pb = (const POINT2D *)b;
	if (pa->x != pb->x)
		return (pa->x > pb->x) - (pa->x < pb->x);
	return (pa->y > pb->y) - (pa->y < pb->y);
}

/* Unary union drops collapsed lines, but loading them individually still
 * creates a node or splits an existing edge at the repeated point. */
static bool
_lwt_LoadBatchCanNode(const LWT_LOAD_BATCH *batch)
{
	for (uint32_t i = 0; i < batch->nlines; i++)
	{
		const LWGEOM *line = batch->lines[i];
		const POINTARRAY *pa = lwgeom_as_lwline(line)->points;
		POINT2D distinct;

		if (!_lwt_FirstDistinctVertex2D(pa, getPoint2d_cp(pa, 0), 0, 1, &distinct) ||
		    !_lwt_LineNodingScaleSupported(line))
			return false;
	}
	return true;
}

static POINT2D *
_lwt_LoadBatchCollectEndpoints(const LWT_LOAD_BATCH *b, uint32_t *npts_out)
{
	POINT2D *pts;
	uint32_t i, w, n = 0;

	*npts_out = 0;
	if (!b->nlines)
		return NULL;

	pts = lwalloc(2 * (size_t)b->nlines * sizeof(POINT2D));
	for (i = 0; i < b->nlines; i++)
	{
		const LWLINE *ln = lwgeom_as_lwline(b->lines[i]);
		POINT2D p0, p1;
		if (!ln || !ln->points || ln->points->npoints < 2)
			continue;
		getPoint2d_p(ln->points, 0, &p0);
		getPoint2d_p(ln->points, ln->points->npoints - 1, &p1);
		/* Retain closed-ring start anchors as well so line merging cannot
		 * drop an original node when a closed ring shares a junction. */
		pts[n++] = p0;
		if (p0.x != p1.x || p0.y != p1.y)
			pts[n++] = p1;
	}
	if (!n)
	{
		lwfree(pts);
		return NULL;
	}
	if (n > 1)
	{
		qsort(pts, n, sizeof(POINT2D), _lwt_Point2DCmp);
		w = 1;
		for (i = 1; i < n; i++)
		{
			if (pts[i].x != pts[w - 1].x || pts[i].y != pts[w - 1].y)
				pts[w++] = pts[i];
		}
		n = w;
	}
	*npts_out = n;
	return pts;
}

static POINTARRAY *
_lwt_PtarraySlice(const POINTARRAY *src, uint32_t start, uint32_t count)
{
	size_t ptsize = ptarray_point_size(src);
	POINTARRAY *dst = ptarray_construct(FLAGS_GET_Z(src->flags), FLAGS_GET_M(src->flags), count);
	memcpy(dst->serialized_pointlist, getPoint_internal(src, start), (size_t)count * ptsize);
	return dst;
}

static POINTARRAY *
_lwt_PtarrayWrapSlice(const POINTARRAY *src, uint32_t start, uint32_t end_wrapped)
{
	/* Copy src[start .. npts-1] followed by src[1 .. end_wrapped] for closed rings. */
	uint32_t npts = src->npoints;
	uint32_t head = npts - start;
	size_t ptsize = ptarray_point_size(src);
	POINTARRAY *dst = ptarray_construct(FLAGS_GET_Z(src->flags), FLAGS_GET_M(src->flags), head + end_wrapped);
	memcpy(dst->serialized_pointlist, getPoint_internal(src, start), (size_t)head * ptsize);
	if (end_wrapped > 0)
		memcpy(dst->serialized_pointlist + (size_t)head * ptsize,
		       getPoint_internal(src, 1),
		       (size_t)end_wrapped * ptsize);
	return dst;
}

static void
_lwt_LoadBatchSplitAtEndpoints(LWT_LOAD_BATCH *batch, int32_t srid, const POINT2D *endpoints, uint32_t nendpoints)
{
	LWT_LOAD_BATCH split = {0};
	uint32_t i, k;

	if (!endpoints || !nendpoints || !batch->nlines)
		return;

	for (i = 0; i < batch->nlines; i++)
	{
		const LWLINE *ln = lwgeom_as_lwline(batch->lines[i]);
		uint32_t npts = ln && ln->points ? ln->points->npoints : 0;
		uint32_t start = 0;
		POINT2D p0, p1;
		POINTARRAY *pa;

		if (npts < 2)
			continue;

		getPoint2d_p(ln->points, 0, &p0);
		getPoint2d_p(ln->points, npts - 1, &p1);

		/* For closed rings, distinguish a single anchor (preserve as one closed
		 * edge, rotating back if merging moved the start) from multiple anchors
		 * (split into arcs between consecutive original endpoints). */
		if (npts >= 4 && p0.x == p1.x && p0.y == p1.y)
		{
			uint32_t *cuts = lwalloc((size_t)(npts - 1) * sizeof(uint32_t));
			uint32_t ncuts = 0;
			uint32_t c;

			for (k = 0; k + 1 < npts; k++)
			{
				POINT2D pt;
				getPoint2d_p(ln->points, k, &pt);
				if (bsearch(&pt, endpoints, nendpoints, sizeof(POINT2D), _lwt_Point2DCmp))
					cuts[ncuts++] = k;
			}
			if (ncuts == 0 || (ncuts == 1 && cuts[0] == 0))
			{
				pa = ptarray_clone_deep(ln->points);
				_lwt_LoadBatchPushLine(&split, lwline_as_lwgeom(lwline_construct(srid, NULL, pa)));
			}
			else if (ncuts == 1)
			{
				pa = _lwt_PtarrayWrapSlice(ln->points, cuts[0], cuts[0]);
				_lwt_LoadBatchPushLine(&split, lwline_as_lwgeom(lwline_construct(srid, NULL, pa)));
			}
			else
			{
				for (c = 0; c + 1 < ncuts; c++)
				{
					pa = _lwt_PtarraySlice(ln->points, cuts[c], cuts[c + 1] - cuts[c] + 1);
					_lwt_LoadBatchPushLine(&split,
							       lwline_as_lwgeom(lwline_construct(srid, NULL, pa)));
				}
				pa = _lwt_PtarrayWrapSlice(ln->points, cuts[ncuts - 1], cuts[0]);
				_lwt_LoadBatchPushLine(&split, lwline_as_lwgeom(lwline_construct(srid, NULL, pa)));
			}
			lwfree(cuts);
			continue;
		}

		for (k = 1; k + 1 < npts; k++)
		{
			POINT2D pt;
			getPoint2d_p(ln->points, k, &pt);
			if (bsearch(&pt, endpoints, nendpoints, sizeof(POINT2D), _lwt_Point2DCmp))
			{
				pa = _lwt_PtarraySlice(ln->points, start, k - start + 1);
				_lwt_LoadBatchPushLine(&split, lwline_as_lwgeom(lwline_construct(srid, NULL, pa)));
				start = k;
			}
		}

		pa = start == 0 ? ptarray_clone_deep(ln->points) : _lwt_PtarraySlice(ln->points, start, npts - start);
		_lwt_LoadBatchPushLine(&split, lwline_as_lwgeom(lwline_construct(srid, NULL, pa)));
	}

	_lwt_LoadBatchFreeLines(batch);
	batch->lines = split.lines;
	batch->nlines = split.nlines;
	batch->lines_cap = split.lines_cap;
}

void
_lwt_LoadGeometryWithBatch(LWT_TOPOLOGY *topo, LWGEOM *geom, double tol, bool allow_batch)
{
	LWT_LOAD_BATCH batch = {0};
	LWT_BATCH_NODE_LIST pending_nodes = {0};
	LWT_BATCH_NODE_LIST pending_edges = {0};
	LWT_ELEMID minus_one = -1;
	uint64_t pre_n = 1;
	LWT_ISO_EDGE *pre_edges;
	uint32_t i;
	bool preserve_point_order;

	if (!geom || lwgeom_is_empty(geom))
		return;

	if (!allow_batch || _lwt_CountLoadGeometryLinework(geom, 2) < 2)
	{
		_lwt_LoadGeometryRecursive(topo, geom, tol, false, NULL, NULL, NULL, NULL);
		return;
	}

	if (!_lwt_LoadBatchCollect(geom, &batch, topo->srid))
	{
		_lwt_LoadBatchFree(&batch);
		return;
	}

	/* Preserve caller-managed unlabelled edges in an open deferred transaction. */
	pre_edges = lwt_be_getEdgeByFace(topo, &minus_one, &pre_n, LWT_COL_EDGE_EDGE_ID, NULL);
	if (pre_n == UINT64_MAX)
	{
		if (pre_edges)
			_lwt_release_edges(pre_edges, 0);
		_lwt_LoadBatchFree(&batch);
		PGTOPO_BE_ERROR();
		return;
	}
	if (pre_edges)
		_lwt_release_edges(pre_edges, pre_n);
	if (pre_n > 0)
	{
		_lwt_LoadBatchFree(&batch);
		_lwt_LoadGeometryRecursive(topo, geom, tol, false, NULL, NULL, NULL, NULL);
		return;
	}

	preserve_point_order = batch.point_before_line && (topo->hasZ || tol != 0.0);
	if (preserve_point_order)
	{
		bool saw_line = false;
		bool failed = false;
		_lwt_LoadBatchFree(&batch);
		_lwt_LoadGeometryRecursive(topo, geom, tol, true, &pending_nodes, &pending_edges, &saw_line, &failed);
		if (!failed && saw_line && _lwt_ResolveBatchFaces(topo, &pending_edges))
			(void)_lwt_ResolvePendingIsoNodes(topo, &pending_nodes);
		if (pending_edges.ids)
			lwfree(pending_edges.ids);
		if (pending_nodes.ids)
			lwfree(pending_nodes.ids);
		return;
	}

	/* Pre-node and deduplicate 2D batch linework so shared boundaries are loaded once.
	 * Skip GEOS unary union when segment lengths fall below sqrt(DBL_MIN), leaving
	 * the per-line numerical safeguards in _lwt_AddLine to handle them.
	 * Also skip pre-noding when tolerance is non-zero (or automatic, tol == -1) so
	 * incoming lines snap to existing topology edges before noding against each other;
	 * otherwise unary union can introduce junctions that prevent snapping reuse. */
	if (!topo->hasZ && tol == 0.0)
	{
		LWCOLLECTION *col = lwcollection_construct(MULTILINETYPE, topo->srid, NULL, batch.nlines, batch.lines);
		LWGEOM *col_geom = lwcollection_as_lwgeom(col);
		if (_lwt_LoadBatchCanNode(&batch))
		{
			LWGEOM *u = lwgeom_unaryunion(col_geom);
			lwcollection_release(col);
			if (!u)
			{
				_lwt_LoadBatchFree(&batch);
				lwerror("Failed to node batch linework");
				return;
			}
			if (!_lwt_LineNodingScaleSupported(u))
			{
				/* Unary union introduced a sub-sqrt(DBL_MIN) segment; fall back
				 * to per-line loading so existing numerical safeguards apply. */
				lwgeom_free(u);
			}
			else
			{
				uint32_t nendpoints = 0;
				POINT2D *endpoints;
				if (!lwgeom_is_empty(u) && u->type == MULTILINETYPE)
				{
					/* Re-merge degree-2 bends split by unary union so duplicate
					 * multi-vertex lines can still reuse existing edges intact,
					 * while preserving original non-closed input endpoints. */
					LWGEOM *merged = lwgeom_linemerge(u);
					if (!merged)
					{
						lwgeom_free(u);
						_lwt_LoadBatchFree(&batch);
						lwerror("Failed to merge noded batch linework");
						return;
					}
					lwgeom_free(u);
					u = merged;
				}
				/* Collect original endpoints unconditionally because GEOSUnaryUnion
				 * itself can merge touching lines into a single LINESTRING. */
				endpoints = _lwt_LoadBatchCollectEndpoints(&batch, &nendpoints);
				_lwt_LoadBatchFreeLines(&batch);
				if (!_lwt_LoadBatchExtractNodedLines(u, &batch, topo->srid))
				{
					if (endpoints)
						lwfree(endpoints);
					lwgeom_free(u);
					_lwt_LoadBatchFree(&batch);
					lwerror("Unexpected geometry returned by batch noding");
					return;
				}
				lwgeom_free(u);
				if (endpoints)
				{
					_lwt_LoadBatchSplitAtEndpoints(&batch, topo->srid, endpoints, nendpoints);
					lwfree(endpoints);
				}
			}
		}
		else
		{
			lwcollection_release(col);
		}
	}

	for (i = 0; i < batch.nlines; i++)
	{
		int nedges = 0;
		LWT_ELEMID *ids;
		LW_ON_INTERRUPT({
			if (pending_edges.ids)
				lwfree(pending_edges.ids);
			if (pending_nodes.ids)
				lwfree(pending_nodes.ids);
			_lwt_LoadBatchFree(&batch);
			return;
		});
		ids = _lwt_AddLineNoFaceWithPending(
		    topo, lwgeom_as_lwline(batch.lines[i]), tol, &nedges, &pending_nodes, &pending_edges);
		if (ids)
			lwfree(ids);
		if (nedges < 0)
		{
			if (pending_edges.ids)
				lwfree(pending_edges.ids);
			if (pending_nodes.ids)
				lwfree(pending_nodes.ids);
			_lwt_LoadBatchFree(&batch);
			return;
		}
	}
	_lwt_LoadBatchFreeLines(&batch);

	if (_lwt_ResolveBatchFaces(topo, &pending_edges) && _lwt_ResolvePendingIsoNodes(topo, &pending_nodes))
	{
		for (i = 0; i < batch.npoints; i++)
		{
			LW_ON_INTERRUPT({
				if (pending_edges.ids)
					lwfree(pending_edges.ids);
				if (pending_nodes.ids)
					lwfree(pending_nodes.ids);
				_lwt_LoadBatchFree(&batch);
				return;
			});
			lwt_LoadPoint(topo, batch.points[i], tol);
		}
	}

	if (pending_edges.ids)
		lwfree(pending_edges.ids);
	if (pending_nodes.ids)
		lwfree(pending_nodes.ids);
	_lwt_LoadBatchFree(&batch);
}

void
lwt_LoadGeometry(LWT_TOPOLOGY *topo, LWGEOM *geom, double tol)
{ _lwt_LoadGeometryWithBatch(topo, geom, tol, true); }

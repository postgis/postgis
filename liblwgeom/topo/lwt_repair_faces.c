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

#include "../postgis_config.h"

#include "liblwgeom_internal.h"
#include "liblwgeom_topo_internal.h"
#include "lwgeom_geos.h"
#include "lwt_repair.h"
#include "lwunionfind.h"

#include <stdlib.h>
#include <string.h>

#define LWT_REPAIR_NONE UINT32_MAX
/* Edge identifiers per getEdgeById call */
#define LWT_REPAIR_BATCH 4096
/*
 * Most edges ever cached. No array or map here grows beyond 16 items
 * per cached edge and 64 more, and no item is larger than 256 bytes,
 * so this keeps every count in uint32_t and every size in size_t.
 */
#define LWT_REPAIR_MOST_EDGES ((SIZE_MAX >> 13) < (1u << 25) ? (SIZE_MAX >> 13) : (1u << 25))

/* qsort comparator ordering by two members */
#define LWT_REPAIR_ORDER(name, type, first, second) \
	static int name(const void *a, const void *b) \
	{ \
		const type *x = a, *y = b; \
		if (x->first != y->first) \
			return x->first < y->first ? -1 : 1; \
		return (x->second > y->second) - (x->second < y->second); \
	}

typedef struct {
	void *items;
	uint32_t count, capacity;
} LWT_REPAIR_ARRAY;

/* Open addressing from an identifier to an index */
typedef struct {
	LWT_ELEMID key;
	uint32_t value; /* index + 1, 0 for a free slot */
} LWT_REPAIR_SLOT;

typedef struct {
	LWT_REPAIR_SLOT *slots;
	uint32_t capacity, count;
} LWT_REPAIR_MAP;

typedef struct {
	LWT_ISO_EDGE edge;
	GBOX box;
	uint32_t ring[2]; /* rings walking +edge_id and -edge_id */
} LWT_REPAIR_CEDGE;

typedef struct {
	LWT_ELEMID start;
	LWT_ELEMID canon; /* half-edge with the smallest key */
	GBOX box;
	int orient;
	uint32_t cell;  /* NONE for a frontier hole in no walked shell */
	uint32_t outer; /* cell of the unread face around a hole, 0 without one, NONE until asked */
	/* Walked to know where it lies: its labels are not followed and
	 * the other sides of its edges are not walked */
	bool frontier;
} LWT_REPAIR_RING;

typedef enum
{
	LWT_REPAIR_FACE_NO_ID = 0,
	LWT_REPAIR_FACE_FIXED,
	LWT_REPAIR_FACE_SYMBOLIC
} LWT_REPAIR_NAMING;

typedef struct {
	LWT_ELEMID id;
	GBOX box;
	uint32_t shell; /* NONE for the universe and unread faces */
	uint32_t group; /* root label of the group the cell was a part of, NONE without one */
	LWT_REPAIR_NAMING naming;
	bool used;    /* has rings */
	bool scanned; /* its box was searched for unread rings */
} LWT_REPAIR_CELL;

typedef enum
{
	LWT_REPAIR_PENDING = 0,
	LWT_REPAIR_OWNER,
	LWT_REPAIR_GONE,
	LWT_REPAIR_REFUSED
} LWT_REPAIR_FATE;

/* An old face label. Those before LWT_REPAIR_STATE.fetched are read:
 * every edge they label is cached, with that side walked. */
typedef struct {
	LWT_ELEMID id;
	LWT_ELEMID any;   /* smallest half-edge labelled id */
	LWT_ELEMID claim; /* smallest one demanding its cell, shells first */
	uint32_t group;   /* root label of its group, NONE when it demands no cell */
	bool claim_shell, unreferenced;
	bool known, sized; /* has a face row, with the mbr */
	GBOX mbr;
	LWT_REPAIR_FATE fate;
} LWT_REPAIR_OLD;

/* What becomes of the labels demanding one old region, and of its cells */
typedef enum
{
	LWT_REPAIR_IDLE = 0,
	LWT_REPAIR_NEW,   /* universal face only: its shells are new faces */
	LWT_REPAIR_OWN,   /* one face keeps or splits */
	LWT_REPAIR_JOIN,  /* several faces merge into one cell */
	LWT_REPAIR_WEIGH, /* contradiction among unreferenced faces */
	LWT_REPAIR_REFUSE
} LWT_REPAIR_MODE;

typedef struct {
	uint32_t faces;  /* bounded labels */
	uint32_t cells;  /* walked shells */
	uint32_t cell;   /* one of them */
	uint32_t anchor; /* cell of an unread face, NONE without one */
	uint32_t keep;   /* bounded label with the smallest identifier */
	LWT_ELEMID leak; /* smallest edge where its regions leak */
	bool universe, unread, referenced;
	LWT_REPAIR_MODE mode;
} LWT_REPAIR_GROUP;

/* A walked half-edge lying in a cell, and its twin */
typedef struct {
	LWT_ELEMID h, old, twin_old;
	uint32_t cell, twin_cell; /* twin_cell is NONE when the twin lies in no cell */
	bool shell;
} LWT_REPAIR_HALF;

/* Shell length a face labels in a cell */
typedef struct {
	double length;
	LWT_ELEMID face;
	uint64_t key; /* of the half-edge, then of the shell */
	uint32_t cell, label;
} LWT_REPAIR_WEIGHT;

typedef struct {
	uint64_t key;
	uint32_t cell;
} LWT_REPAIR_KEYED;

typedef struct {
	LWT_TOPOLOGY *topo;
	uint32_t max_edges;
	bool allow_unlabelled;
	LWT_REPAIR_ARRAY edges, rings, cells, faces, queue;
	LWT_REPAIR_MAP edge_map, face_map, external_map;
	uint32_t fetched; /* faces before this one had their edges read */
	/* cells joined by edges with one label, labels demanding one of
	 * these regions, and the first label each region is demanded by */
	UNIONFIND *cuf, *luf;
	uint32_t *want;
	LWT_REPAIR_GROUP *groups; /* by root label */
	/* plan rows, lineage new_face holds a cell until the plan is built */
	LWT_REPAIR_ARRAY out_faces, retired, out_edges, lineage, refusals;
	LWT_REPAIR_REFUSAL fatal;
} LWT_REPAIR_STATE;

LWT_REPAIR_ORDER(_lwt_repair_cmp_face, LWT_REPAIR_FACE, face_id, face_id)
LWT_REPAIR_ORDER(_lwt_repair_cmp_edge, LWT_REPAIR_FACE_EDGE, edge_id, edge_id)
LWT_REPAIR_ORDER(_lwt_repair_cmp_lineage, LWT_REPAIR_LINEAGE, old_face, new_face)
LWT_REPAIR_ORDER(_lwt_repair_cmp_refusal, LWT_REPAIR_REFUSAL, face_id, edge_id)
LWT_REPAIR_ORDER(_lwt_repair_cmp_keyed, LWT_REPAIR_KEYED, key, key)

static int
_lwt_repair_cmp_id(const void *a, const void *b)
{
	const LWT_ELEMID *x = a, *y = b;
	return (*x > *y) - (*x < *y);
}

/* By cell, label and half-edge, so that lengths add up in one order */
static int
_lwt_repair_cmp_side(const void *a, const void *b)
{
	const LWT_REPAIR_WEIGHT *x = a, *y = b;
	if (x->cell != y->cell)
		return x->cell < y->cell ? -1 : 1;
	if (x->label != y->label)
		return x->label < y->label ? -1 : 1;
	return (x->key > y->key) - (x->key < y->key);
}

/* Longest first, ties go to the smaller face, then to the smaller shell */
static int
_lwt_repair_cmp_weight(const void *a, const void *b)
{
	const LWT_REPAIR_WEIGHT *x = a, *y = b;
	if (x->length != y->length)
		return x->length > y->length ? -1 : 1;
	if (x->face != y->face)
		return x->face < y->face ? -1 : 1;
	return (x->key > y->key) - (x->key < y->key);
}

static void
_lwt_repair_free(void *mem)
{
	if (mem)
		lwfree(mem);
}

/* Append a zeroed item, moving the array when it grows */
static void *
_lwt_repair_push(LWT_REPAIR_ARRAY *a, size_t size)
{
	char *items;

	if (!a->items || a->count == a->capacity)
	{
		a->capacity = a->capacity ? 2 * a->capacity : 16;
		if (a->items)
			a->items = lwrealloc(a->items, a->capacity * size);
		else
			a->items = lwalloc(a->capacity * size);
	}
	items = a->items;
	memset(items + a->count * size, 0, size);
	return items + a->count++ * size;
}

/* Sort the items and hand them over to the caller */
static void *
_lwt_repair_hand_over(LWT_REPAIR_ARRAY *a, size_t size, int (*cmp)(const void *, const void *), uint64_t *count)
{
	void *items = a->items;

	if (items)
		qsort(items, a->count, size, cmp);
	*count = a->count;
	memset(a, 0, sizeof(*a));
	return items;
}

static LWT_REPAIR_SLOT *
_lwt_repair_slot(const LWT_REPAIR_MAP *map, LWT_ELEMID key)
{
	uint32_t mask = map->capacity - 1;
	uint32_t pos = _lwt_hash_u64(key) & mask;

	while (map->slots[pos].value && map->slots[pos].key != key)
		pos = (pos + 1) & mask;
	return &map->slots[pos];
}

static uint32_t
_lwt_repair_get(const LWT_REPAIR_MAP *map, LWT_ELEMID key)
{
	if (!map->capacity)
		return LWT_REPAIR_NONE;
	/* A free slot holds 0, which gives NONE */
	return _lwt_repair_slot(map, key)->value - 1;
}

/* Map a key that is not in the map yet */
static void
_lwt_repair_put(LWT_REPAIR_MAP *map, LWT_ELEMID key, uint32_t index)
{
	LWT_REPAIR_SLOT *slot;

	/* Keeps the load under 7/10 without a product that could overflow */
	if (map->count >= map->capacity / 10 * 7)
	{
		LWT_REPAIR_MAP grown = {NULL, map->capacity ? 2 * map->capacity : 64, map->count};

		grown.slots = lwalloc0(grown.capacity * sizeof(LWT_REPAIR_SLOT));
		for (uint32_t i = 0; i < map->capacity; i++)
			if (map->slots[i].value)
				*_lwt_repair_slot(&grown, map->slots[i].key) = map->slots[i];
		_lwt_repair_free(map->slots);
		*map = grown;
	}
	slot = _lwt_repair_slot(map, key);
	slot->key = key;
	slot->value = index + 1;
	map->count++;
}

/* Edge of a half-edge. The one value without a twin gives 0, which no edge is. */
static inline LWT_ELEMID
_lwt_repair_abs(LWT_ELEMID h)
{ return h == INT64_MIN ? 0 : llabs(h); }

/* Orders half-edges by edge, forward first */
static inline uint64_t
_lwt_repair_key(LWT_ELEMID h)
{
	uint64_t edge = _lwt_repair_abs(h);
	return 2 * edge + (h < 0);
}

static inline LWT_ELEMID
_lwt_repair_label(const LWT_REPAIR_CEDGE *c, LWT_ELEMID h)
{ return h < 0 ? c->edge.face_right : c->edge.face_left; }

static inline LWT_ELEMID
_lwt_repair_next(const LWT_REPAIR_CEDGE *c, LWT_ELEMID h)
{ return h < 0 ? c->edge.next_right : c->edge.next_left; }

/* Node where walking h starts, or ends */
static inline LWT_ELEMID
_lwt_repair_node(const LWT_REPAIR_CEDGE *c, LWT_ELEMID h, bool end)
{ return (h < 0) != end ? c->edge.end_node : c->edge.start_node; }

/* Vertex j of the edge walked as h */
static inline const POINT2D *
_lwt_repair_vertex(const LWT_REPAIR_CEDGE *c, LWT_ELEMID h, uint32_t j)
{
	const POINTARRAY *pa = c->edge.geom->points;
	return getPoint2d_cp(pa, h < 0 ? pa->npoints - 1 - j : j);
}

static LWT_REPAIR_CEDGE *
_lwt_repair_half(const LWT_REPAIR_STATE *s, LWT_ELEMID h)
{
	LWT_REPAIR_CEDGE *edges = s->edges.items;
	uint32_t i = _lwt_repair_get(&s->edge_map, _lwt_repair_abs(h));
	return i == LWT_REPAIR_NONE ? NULL : &edges[i];
}

static uint64_t
_lwt_repair_cell_key(const LWT_REPAIR_STATE *s, uint32_t cell)
{
	const LWT_REPAIR_CELL *cells = s->cells.items;
	const LWT_REPAIR_RING *rings = s->rings.items;
	if (!cells || !rings)
		return 0;
	return _lwt_repair_key(rings[cells[cell].shell].canon);
}

/* Describe side i % 2 of cached edge i / 2, false when it lies in no cell */
static bool
_lwt_repair_describe(const LWT_REPAIR_STATE *s, uint32_t i, LWT_REPAIR_HALF *x)
{
	const LWT_REPAIR_CEDGE *c = (const LWT_REPAIR_CEDGE *)s->edges.items + i / 2;
	const LWT_REPAIR_RING *rings = s->rings.items;
	uint32_t r = c->ring[i % 2], t = c->ring[!(i % 2)];

	if (r == LWT_REPAIR_NONE || rings[r].cell == LWT_REPAIR_NONE)
		return false;
	x->h = i % 2 ? -c->edge.edge_id : c->edge.edge_id;
	x->old = _lwt_repair_label(c, x->h);
	x->twin_old = _lwt_repair_label(c, -x->h);
	x->cell = rings[r].cell;
	x->shell = rings[r].orient > 0;
	x->twin_cell = t == LWT_REPAIR_NONE ? LWT_REPAIR_NONE : rings[t].cell;
	return true;
}

/* An edge with one old label on both sides, lying in cells: it separates no old face */
static inline bool
_lwt_repair_joins(const LWT_REPAIR_HALF *x)
{ return x->twin_cell != LWT_REPAIR_NONE && x->old == x->twin_old; }

/* Record a refusal covering the whole call */
static bool
_lwt_repair_refuse_all(LWT_REPAIR_STATE *s, LWT_REPAIR_REASON reason, LWT_ELEMID edge_id)
{
	s->fatal.reason = reason;
	s->fatal.edge_id = edge_id;
	return false;
}

static bool
_lwt_repair_be_error(const LWT_REPAIR_STATE *s)
{
	const LWT_TOPOLOGY *topo = s->topo;
	PGTOPO_BE_ERROR();
	return false;
}

static void
_lwt_repair_enqueue(LWT_REPAIR_STATE *s, LWT_ELEMID h)
{
	LWT_ELEMID *slot = _lwt_repair_push(&s->queue, sizeof(LWT_ELEMID));
	*slot = h;
}

static void
_lwt_repair_refuse(LWT_REPAIR_STATE *s, LWT_REPAIR_REASON reason, LWT_ELEMID face_id, LWT_ELEMID edge_id)
{
	LWT_REPAIR_REFUSAL *row = _lwt_repair_push(&s->refusals, sizeof(LWT_REPAIR_REFUSAL));
	row->reason = reason;
	row->face_id = face_id;
	row->edge_id = edge_id;
}

static void
_lwt_repair_link(LWT_REPAIR_STATE *s, LWT_ELEMID old_face, uint32_t cell, LWT_REPAIR_ROLE role)
{
	LWT_REPAIR_LINEAGE *row = _lwt_repair_push(&s->lineage, sizeof(LWT_REPAIR_LINEAGE));
	row->old_face = old_face;
	row->new_face = cell;
	row->role = role;
}

static void
_lwt_repair_name(LWT_REPAIR_STATE *s, uint32_t cell, LWT_REPAIR_NAMING naming, LWT_ELEMID id)
{
	LWT_REPAIR_CELL *cells = s->cells.items;
	cells[cell].naming = naming;
	cells[cell].id = id;
}

/* Index of an old face label, noting it on first sight */
static uint32_t
_lwt_repair_note(LWT_REPAIR_STATE *s, LWT_ELEMID id)
{
	uint32_t l = _lwt_repair_get(&s->face_map, id);

	if (l == LWT_REPAIR_NONE)
	{
		LWT_REPAIR_OLD *f = _lwt_repair_push(&s->faces, sizeof(LWT_REPAIR_OLD));
		f->id = id;
		l = s->faces.count - 1;
		_lwt_repair_put(&s->face_map, id, l);
	}
	return l;
}

/* Cache an edge of a backend result, taking its geometry */
static bool
_lwt_repair_cache(LWT_REPAIR_STATE *s, LWT_ISO_EDGE *edge)
{
	LWT_REPAIR_CEDGE *c;
	LWT_ELEMID min_face = s->allow_unlabelled ? -1 : 0;

	/* Negative identifiers are directions and new faces here (except -1 in batch mode). */
	if (edge->edge_id <= 0 || edge->face_left < min_face || edge->face_right < min_face)
		return _lwt_repair_refuse_all(s, LWT_REPAIR_BAD_RING, edge->edge_id > 0 ? edge->edge_id : 0);
	if (_lwt_repair_half(s, edge->edge_id))
		return true;
	if (!edge->geom || !edge->geom->points || edge->geom->points->npoints < 2)
		return _lwt_repair_refuse_all(s, LWT_REPAIR_BAD_RING, edge->edge_id);
	if (s->edges.count >= s->max_edges)
		return _lwt_repair_refuse_all(s, LWT_REPAIR_EDGE_LIMIT, 0);

	c = _lwt_repair_push(&s->edges, sizeof(LWT_REPAIR_CEDGE));
	c->edge = *edge;
	c->ring[0] = c->ring[1] = LWT_REPAIR_NONE;
	ptarray_calculate_gbox_cartesian(edge->geom->points, &c->box);
	c->box.flags = lwflags(0, 0, 0);
	edge->geom = NULL;
	_lwt_repair_put(&s->edge_map, c->edge.edge_id, s->edges.count - 1);
	return true;
}

/* Cache a backend result, queueing the unwalked sides labelled with
 * the faces from..to-1, and release the result */
static bool
_lwt_repair_take(LWT_REPAIR_STATE *s, LWT_ISO_EDGE *edges, uint64_t n, uint32_t from, uint32_t to)
{
	bool ok = true;

	for (uint64_t i = 0; ok && i < n; i++)
	{
		ok = _lwt_repair_cache(s, &edges[i]);
		for (int side = 0; ok && side < 2; side++)
		{
			LWT_ELEMID h = side ? -edges[i].edge_id : edges[i].edge_id;
			const LWT_REPAIR_CEDGE *c = _lwt_repair_half(s, h);
			uint32_t f = _lwt_repair_get(&s->face_map, _lwt_repair_label(c, h));

			if (f >= from && f < to && c->ring[side] == LWT_REPAIR_NONE)
				_lwt_repair_enqueue(s, h);
		}
	}
	if (edges)
		_lwt_release_edges(edges, n);
	return ok;
}

/* Cache the edges with the given identifiers, signs ignored */
static bool
_lwt_repair_load(LWT_REPAIR_STATE *s, const LWT_ELEMID *ids, uint64_t n)
{
	LWT_ELEMID *missing;
	uint64_t m = 0, unique = 0;
	bool ok = true;

	if (!n)
		return true;
	missing = lwalloc(n * sizeof(LWT_ELEMID));
	for (uint64_t i = 0; i < n; i++)
		if (!_lwt_repair_half(s, ids[i]))
			missing[m++] = _lwt_repair_abs(ids[i]);
	qsort(missing, m, sizeof(LWT_ELEMID), _lwt_repair_cmp_id);
	for (uint64_t i = 0; i < m; i++)
		if (!unique || missing[unique - 1] != missing[i])
			missing[unique++] = missing[i];
	/* Refuse before fetching what cannot be kept */
	if (unique > s->max_edges - s->edges.count)
		ok = _lwt_repair_refuse_all(s, LWT_REPAIR_EDGE_LIMIT, 0);

	for (uint64_t off = 0; ok && off < unique; off += LWT_REPAIR_BATCH)
	{
		uint64_t k = unique - off < LWT_REPAIR_BATCH ? unique - off : LWT_REPAIR_BATCH;
		LWT_ISO_EDGE *edges = lwt_be_getEdgeById(s->topo, missing + off, &k, LWT_COL_EDGE_ALL);

		if (k == UINT64_MAX)
			ok = _lwt_repair_be_error(s);
		else
			ok = _lwt_repair_take(s, edges, k, 0, 0);
	}
	lwfree(missing);
	return ok;
}

static bool
_lwt_repair_load_ring(LWT_REPAIR_STATE *s, LWT_ELEMID start)
{
	uint64_t n = 0;
	LWT_ELEMID *ids = lwt_be_getRingEdges(s->topo, start, &n, 0);
	bool ok;

	if (!ids || n == UINT64_MAX)
	{
		const char *msg = lwt_be_lastErrorMessage(s->topo->be_iface);
		if (msg && (strstr(msg, "topologically non-closed") || strstr(msg, "has NULL next_")))
		{
			_lwt_repair_refuse_all(s, LWT_REPAIR_BAD_RING, _lwt_repair_abs(start));
			return true;
		}
		return _lwt_repair_be_error(s);
	}
	ok = _lwt_repair_load(s, ids, n);
	lwfree(ids);
	return ok;
}

/* A ring without area is a tree walked around: it has both sides of
 * each of its edges, and none of them is closed */
static bool
_lwt_repair_flat(const LWT_REPAIR_STATE *s, const LWT_REPAIR_RING *ring, LWT_ELEMID *bad)
{
	LWT_ELEMID h = ring->start;

	do
	{
		const LWT_REPAIR_CEDGE *c = _lwt_repair_half(s, h);

		*bad = c->edge.edge_id;
		if (c->ring[0] != c->ring[1] || c->edge.start_node == c->edge.end_node)
			return false;
		h = _lwt_repair_next(c, h);
	} while (h != ring->start);
	return true;
}

/* Walk the ring of cached half-edge start following next_left/next_right,
 * unless it is walked. A frontier ring notes no face. */
static bool
_lwt_repair_walk(LWT_REPAIR_STATE *s, LWT_ELEMID start, bool frontier)
{
	uint32_t r = s->rings.count;
	LWT_REPAIR_RING *ring;
	LWT_ORIENT_ACC *acc;
	LWT_ELEMID h = start, node = 0, bad = 0;
	bool fetched = false, ok = true;

	if (_lwt_repair_half(s, start)->ring[start < 0] != LWT_REPAIR_NONE)
		return true;
	ring = _lwt_repair_push(&s->rings, sizeof(LWT_REPAIR_RING));
	acc = _lwt_orient_acc_new();
	ring->start = ring->canon = start;
	ring->cell = ring->outer = LWT_REPAIR_NONE;
	ring->frontier = frontier;
	for (bool first = true; ok; first = false)
	{
		LWT_REPAIR_CEDGE *c = _lwt_repair_half(s, h);

		if (!c && !fetched)
		{
			fetched = true;
			ok = _lwt_repair_load_ring(s, start) && !s->fatal.reason;
			c = _lwt_repair_half(s, h);
		}
		if (!ok)
			break;
		if (!c || (!first && _lwt_repair_node(c, h, false) != node))
		{
			ok = _lwt_repair_refuse_all(s, LWT_REPAIR_BAD_RING, _lwt_repair_abs(h));
			break;
		}
		if (!first && h == start)
			break;
		if (c->ring[h < 0] != LWT_REPAIR_NONE)
		{
			ok = _lwt_repair_refuse_all(s, LWT_REPAIR_BAD_RING, c->edge.edge_id);
			break;
		}

		c->ring[h < 0] = r;
		for (uint32_t j = 0; ok && j < c->edge.geom->points->npoints; j++)
			ok = _lwt_orient_acc_push(acc, _lwt_repair_vertex(c, h, j));
		if (!ok)
		{
			_lwt_repair_refuse_all(s, LWT_REPAIR_BAD_RING, c->edge.edge_id);
			break;
		}
		if (first)
			ring->box = c->box;
		else
			gbox_merge(&c->box, &ring->box);
		if (_lwt_repair_key(h) < _lwt_repair_key(ring->canon))
			ring->canon = h;
		if (!frontier && _lwt_repair_label(c, h) > 0)
			_lwt_repair_note(s, _lwt_repair_label(c, h));
		node = _lwt_repair_node(c, h, true);
		h = _lwt_repair_next(c, h);
	}
	ring->orient = _lwt_orient_acc_finish(acc);
	_lwt_orient_acc_free(acc);
	if (ok && !ring->orient && !_lwt_repair_flat(s, ring, &bad))
		ok = _lwt_repair_refuse_all(s, LWT_REPAIR_BAD_RING, bad);
	return ok;
}

static bool
_lwt_repair_load_faces(LWT_REPAIR_STATE *s)
{
	const LWT_REPAIR_OLD *faces = s->faces.items;
	uint32_t from = s->fetched, to = s->faces.count;
	uint64_t n = to - from;
	LWT_ELEMID *ids = lwalloc(n * sizeof(LWT_ELEMID));
	LWT_ISO_EDGE *edges;

	for (uint32_t i = from; i < to; i++)
		ids[i - from] = faces[i].id;
	edges = lwt_be_getEdgeByFace(s->topo, ids, &n, LWT_COL_EDGE_ALL, NULL);
	lwfree(ids);
	s->fetched = to;
	if (n == UINT64_MAX)
		return _lwt_repair_be_error(s);
	return _lwt_repair_take(s, edges, n, from, to);
}

/* Walk the unwalked other sides of the edges of followed rings. Such a
 * side is labelled universal face or a face that is not read. */
static bool
_lwt_repair_frontier(LWT_REPAIR_STATE *s)
{
	bool ok = true;

	for (uint32_t i = 0; ok && i < 2 * s->edges.count; i++)
	{
		const LWT_REPAIR_CEDGE *c = (const LWT_REPAIR_CEDGE *)s->edges.items + i / 2;
		const LWT_REPAIR_RING *rings = s->rings.items;
		uint32_t r = c->ring[i % 2];

		if (r != LWT_REPAIR_NONE && !rings[r].frontier && c->ring[!(i % 2)] == LWT_REPAIR_NONE)
			ok = _lwt_repair_walk(s, i % 2 ? c->edge.edge_id : -c->edge.edge_id, true);
	}
	return ok;
}

/* Walk the rings of the seeds, those of every bounded face seen on
 * them, and the frontier around */
static bool
_lwt_repair_close(LWT_REPAIR_STATE *s, const LWT_ELEMID *seeds, uint64_t num_seeds)
{
	bool ok = _lwt_repair_load(s, seeds, num_seeds);

	for (uint64_t i = 0; ok && i < 2 * num_seeds; i++)
	{
		LWT_ELEMID edge = _lwt_repair_abs(seeds[i / 2]);

		if (!_lwt_repair_half(s, edge))
		{
			lwerror("Cannot plan face repair around non-existent edge %" LWTFMT_ELEMID, seeds[i / 2]);
			return false;
		}
		ok = _lwt_repair_walk(s, i % 2 ? -edge : edge, false);
	}
	while (ok && (s->queue.count || s->fetched < s->faces.count))
	{
		const LWT_ELEMID *queue = s->queue.items;

		if (!s->queue.count)
			ok = _lwt_repair_load_faces(s);
		else
			ok = _lwt_repair_walk(s, queue[--s->queue.count], false);
	}
	return ok && _lwt_repair_frontier(s);
}

static uint32_t
_lwt_repair_add_cell(LWT_REPAIR_STATE *s, LWT_ELEMID id, const GBOX *box, uint32_t shell, LWT_REPAIR_NAMING naming)
{
	LWT_REPAIR_CELL *cell = _lwt_repair_push(&s->cells, sizeof(LWT_REPAIR_CELL));
	cell->id = id;
	if (box)
		cell->box = *box;
	cell->shell = shell;
	cell->naming = naming;
	return s->cells.count - 1;
}

/* Add the winding of pa around p, negated when walked backward, true when p is on pa */
static bool
_lwt_repair_add_winding(const POINTARRAY *pa, const POINT2D *p, bool backward, int *wn)
{
	int w = 0;
	bool on = _lwt_ptarray_winding_robust(pa, p, &w);
	*wn += backward ? -w : w;
	return on;
}

static bool
_lwt_repair_ring_winding(const LWT_REPAIR_STATE *s, const LWT_REPAIR_RING *ring, const POINT2D *p, int *wn)
{
	LWT_ELEMID h = ring->start;

	do
	{
		const LWT_REPAIR_CEDGE *c = _lwt_repair_half(s, h);
		if (_lwt_repair_add_winding(c->edge.geom->points, p, h < 0, wn))
			return true;
		h = _lwt_repair_next(c, h);
	} while (h != ring->start);
	return false;
}

static GBOX
_lwt_repair_ray(const POINT2D *p, double xmax)
{
	GBOX box;

	gbox_init(&box);
	box.flags = lwflags(0, 0, 0);
	box.xmin = p->x;
	box.xmax = xmax;
	box.ymin = box.ymax = p->y;
	return box;
}

/* Test the face using the edges crossing the ray to the right of p. */
static bool
_lwt_repair_face_contains(LWT_REPAIR_STATE *s, const LWT_ISO_FACE *g, uint32_t ring, const POINT2D *p, bool *contains)
{
	GBOX ray = _lwt_repair_ray(p, g->mbr->xmax);
	uint64_t n = 1;
	LWT_ISO_EDGE *edges = lwt_be_getEdgeByFace(s->topo, &g->face_id, &n, LWT_COL_EDGE_ALL, &ray);
	int wn = 0;
	bool on = false, shared = false;

	if (n == UINT64_MAX)
		return _lwt_repair_be_error(s);
	for (uint64_t i = 0; i < n && !shared; i++)
	{
		const LWT_ISO_EDGE *e = &edges[i];
		bool backward = e->face_left != g->face_id;

		if (e->face_left == e->face_right || !e->geom ||
		    !_lwt_repair_add_winding(e->geom->points, p, backward, &wn))
			continue;
		on = true;
		/* Batch loading preserves the old face boundaries. A shared
		 * directed side lies in this face, even when p is on its boundary. */
		if (s->allow_unlabelled)
		{
			const LWT_REPAIR_CEDGE *c = _lwt_repair_half(s, e->edge_id);
			shared = c && c->ring[backward] == ring;
		}
	}
	if (edges)
		_lwt_release_edges(edges, n);
	*contains = shared || (!on && wn == 1);
	return true;
}

/* Whether box b is inside box a and is not it */
static bool
_lwt_repair_box_inside(const GBOX *a, const GBOX *b)
{ return gbox_contains_2d(a, b) && !gbox_same_2d(a, b); }

/* Innermost walked shell around a hole starting at p, 0 without one.
 * A point on a walked shell does not establish containment. */
static uint32_t
_lwt_repair_shell_around(const LWT_REPAIR_STATE *s, const LWT_REPAIR_RING *hole, const POINT2D *p)
{
	const LWT_REPAIR_CELL *cells = s->cells.items;
	const LWT_REPAIR_RING *rings = s->rings.items;
	uint32_t best = 0;

	for (uint32_t c = 1; c < s->cells.count; c++)
	{
		int wn = 0;

		if (cells[c].shell == LWT_REPAIR_NONE || !gbox_contains_2d(&cells[c].box, &hole->box))
			continue;
		if (!_lwt_repair_ring_winding(s, &rings[cells[c].shell], p, &wn) && wn &&
		    (!best || _lwt_repair_box_inside(&cells[best].box, &cells[c].box)))
			best = c;
	}
	return best;
}

/* Cell of the innermost unread face around a hole starting at p, 0
 * without one, NONE on backend error */
static uint32_t
_lwt_repair_face_around(LWT_REPAIR_STATE *s, uint32_t ring, const POINT2D *p)
{
	const LWT_REPAIR_RING *hole = (const LWT_REPAIR_RING *)s->rings.items + ring;
	GBOX box = _lwt_repair_ray(p, p->x);
	uint64_t n = 0;
	LWT_ISO_FACE *found = lwt_be_getFaceWithinBox2D(s->topo, &box, &n, LWT_COL_FACE_ALL, 0);
	const LWT_ISO_FACE *in = NULL;
	uint32_t cell = 0;
	bool ok = true;

	if (n == UINT64_MAX)
	{
		_lwt_repair_be_error(s);
		return LWT_REPAIR_NONE;
	}
	for (uint64_t i = 0; ok && i < n; i++)
	{
		const LWT_ISO_FACE *g = &found[i];
		bool contains;

		/* The shells of read faces are walked */
		if (!g->face_id || !g->mbr || _lwt_repair_get(&s->face_map, g->face_id) < s->fetched ||
		    !gbox_contains_2d(g->mbr, &hole->box) || (in && !_lwt_repair_box_inside(in->mbr, g->mbr)))
			continue;
		ok = _lwt_repair_face_contains(s, g, ring, p, &contains);
		if (ok && contains)
			in = g;
	}
	if (!ok)
		cell = LWT_REPAIR_NONE;
	else if (in)
	{
		cell = _lwt_repair_get(&s->external_map, in->face_id);
		if (cell == LWT_REPAIR_NONE)
		{
			cell = _lwt_repair_add_cell(s, in->face_id, in->mbr, LWT_REPAIR_NONE, LWT_REPAIR_FACE_FIXED);
			_lwt_repair_put(&s->external_map, in->face_id, cell);
		}
	}
	if (found)
		_lwt_release_faces(found, n);
	return cell;
}

/* One cell per shell. A hole joins the innermost walked shell or unread
 * face around it, or the universe. A frontier hole in no walked shell
 * is trusted to lie where its labels say, and stays in no cell. Runs
 * again when rings are added. */
static bool
_lwt_repair_cells(LWT_REPAIR_STATE *s)
{
	LWT_REPAIR_RING *rings = s->rings.items;

	if (!s->cells.count)
		_lwt_repair_add_cell(s, 0, NULL, LWT_REPAIR_NONE, LWT_REPAIR_FACE_FIXED);
	for (uint32_t r = 0; r < s->rings.count; r++)
		if (rings[r].orient > 0 && rings[r].cell == LWT_REPAIR_NONE)
			rings[r].cell = _lwt_repair_add_cell(s, 0, &rings[r].box, r, LWT_REPAIR_FACE_NO_ID);
	for (uint32_t r = 0; r < s->rings.count; r++)
	{
		LWT_REPAIR_RING *hole = &rings[r];
		const LWT_REPAIR_CELL *cells;
		const POINT2D *p;
		uint32_t best;

		if (hole->orient > 0)
			continue;
		p = _lwt_repair_vertex(_lwt_repair_half(s, hole->start), hole->start, 0);
		best = _lwt_repair_shell_around(s, hole, p);
		hole->cell = best ? best : LWT_REPAIR_NONE;
		if (!best && hole->frontier)
			continue;
		if (hole->outer == LWT_REPAIR_NONE)
			hole->outer = _lwt_repair_face_around(s, r, p);
		if (hole->outer == LWT_REPAIR_NONE)
			return false;
		cells = s->cells.items;
		if (!best || (hole->outer && _lwt_repair_box_inside(&cells[best].box, &cells[hole->outer].box)))
			hole->cell = hole->outer;
	}
	return true;
}

/* The label is on the cell side of a half-edge that separates two old
 * faces, or the cell is known to be that face: the old region the cell
 * was a part of was that face. Labels demanding one region are grouped. */
static void
_lwt_repair_demand(LWT_REPAIR_STATE *s, uint32_t cell, uint32_t label)
{
	LWT_REPAIR_OLD *faces = s->faces.items;
	uint32_t root = UF_find(s->cuf, cell);

	faces[label].group = label;
	if (s->want[root] == LWT_REPAIR_NONE)
		s->want[root] = label;
	else
		UF_union(s->luf, s->want[root], label);
}

static void
_lwt_repair_forget(LWT_REPAIR_STATE *s)
{
	if (s->cuf)
		UF_destroy(s->cuf);
	if (s->luf)
		UF_destroy(s->luf);
	_lwt_repair_free(s->want);
	_lwt_repair_free(s->groups);
	s->cuf = s->luf = NULL;
	s->want = NULL;
	s->groups = NULL;
}

static LWT_REPAIR_MODE
_lwt_repair_rule(const LWT_REPAIR_GROUP *g)
{
	if (!g->faces)
		return g->universe ? LWT_REPAIR_NEW : LWT_REPAIR_IDLE;
	/* A face reaching the universe, or several faces that are not
	 * exactly one cell, contradict the old labels */
	if (g->universe || (g->faces > 1 && (g->unread || g->cells != 1 || g->anchor != LWT_REPAIR_NONE)))
		return g->unread || g->referenced ? LWT_REPAIR_REFUSE : LWT_REPAIR_WEIGH;
	return g->faces == 1 ? LWT_REPAIR_OWN : LWT_REPAIR_JOIN;
}

/*
 * Find what the cells were parts of.
 *
 * Cells across an edge with one label on both sides were one old
 * region. Each region is demanded by the labels on its sides of the
 * other edges, by the universe and by the unread faces in it. A side
 * whose twin lies in no cell is trusted, and demands its label.
 *
 * With x the membership of the cells in the labels of a group and 0
 * for the universe, this solves
 *   x(left cell) - x(right cell) = [left label in group] - [right label in group]
 * over the edges: a group that is alone in its regions has the one
 * solution x = 1 there and x = 0 elsewhere, and regions demanded by
 * several groups have none, which merges the groups.
 */
static void
_lwt_repair_groups(LWT_REPAIR_STATE *s)
{
	const LWT_REPAIR_RING *rings = s->rings.items;
	LWT_REPAIR_CELL *cells = s->cells.items;
	LWT_REPAIR_OLD *faces;
	LWT_REPAIR_HALF x;
	uint32_t nc = s->cells.count, nl;

	_lwt_repair_forget(s);
	for (uint32_t c = 0; c < nc; c++)
		cells[c].used = !c;
	for (uint32_t r = 0; r < s->rings.count; r++)
		if (rings[r].cell != LWT_REPAIR_NONE)
			cells[rings[r].cell].used = true;
	/* The universal face and the unread faces around holes */
	for (uint32_t c = 0; c < nc; c++)
		if (cells[c].used && cells[c].shell == LWT_REPAIR_NONE)
			_lwt_repair_note(s, cells[c].id);
	for (uint32_t i = 0; i < 2 * s->edges.count; i++)
		if (_lwt_repair_describe(s, i, &x) && x.old >= 0)
			_lwt_repair_note(s, x.old);
	faces = s->faces.items;
	nl = s->faces.count;
	for (uint32_t l = 0; l < nl; l++)
	{
		faces[l].any = faces[l].claim = 0;
		faces[l].claim_shell = false;
		faces[l].group = LWT_REPAIR_NONE;
	}

	s->cuf = UF_create(nc);
	for (uint32_t side = 0; side < 2 * s->edges.count; side++)
	{
		if (!_lwt_repair_describe(s, side, &x))
			continue;
		if (_lwt_repair_joins(&x))
			UF_union(s->cuf, x.cell, x.twin_cell);
	}

	s->luf = UF_create(nl);
	s->want = lwalloc(nc * sizeof(uint32_t));
	memset(s->want, 0xff, nc * sizeof(uint32_t));
	for (uint32_t c = 0; c < nc; c++)
		if (cells[c].used && cells[c].shell == LWT_REPAIR_NONE)
			_lwt_repair_demand(s, c, _lwt_repair_get(&s->face_map, cells[c].id));
	for (uint32_t side = 0; side < 2 * s->edges.count; side++)
	{
		uint32_t l;
		LWT_REPAIR_OLD *f;

		if (!_lwt_repair_describe(s, side, &x) || x.old < 0)
			continue;
		l = _lwt_repair_get(&s->face_map, x.old);
		f = &faces[l];

		if (!f->any || _lwt_repair_key(x.h) < _lwt_repair_key(f->any))
			f->any = x.h;
		if (_lwt_repair_joins(&x))
			continue;
		_lwt_repair_demand(s, x.cell, l);
		if (!f->claim || x.shell > f->claim_shell ||
		    (x.shell == f->claim_shell && _lwt_repair_key(x.h) < _lwt_repair_key(f->claim)))
		{
			f->claim = x.h;
			f->claim_shell = x.shell;
		}
	}

	s->groups = lwalloc0(nl * sizeof(LWT_REPAIR_GROUP));
	for (uint32_t l = 0; l < nl; l++)
	{
		LWT_REPAIR_OLD *f = &faces[l];
		LWT_REPAIR_GROUP *g;

		s->groups[l].anchor = LWT_REPAIR_NONE;
		if (f->group == LWT_REPAIR_NONE)
			continue;
		f->group = UF_find(s->luf, l);
		g = &s->groups[f->group];
		if (!f->id)
			g->universe = true;
		else
		{
			if (!g->faces++ || f->id < faces[g->keep].id)
				g->keep = l;
			g->unread = g->unread || l >= s->fetched;
			g->referenced = g->referenced || !f->unreferenced;
		}
	}
	for (uint32_t c = 0; c < nc; c++)
	{
		uint32_t want = s->want[UF_find(s->cuf, c)];
		LWT_REPAIR_GROUP *g;

		cells[c].group = want == LWT_REPAIR_NONE ? LWT_REPAIR_NONE : UF_find(s->luf, want);
		if (!cells[c].used || cells[c].group == LWT_REPAIR_NONE)
			continue;
		g = &s->groups[cells[c].group];
		if (cells[c].shell != LWT_REPAIR_NONE)
		{
			g->cells++;
			g->cell = c;
		}
		else if (c)
			g->anchor = c;
	}
	for (uint32_t side = 0; side < 2 * s->edges.count; side++)
	{
		LWT_ELEMID edge;
		LWT_REPAIR_GROUP *g;

		if (!_lwt_repair_describe(s, side, &x))
			continue;
		edge = _lwt_repair_abs(x.h);

		/* Where a region leaks: an edge joining two cells, or a label
		 * put on the universe or on an unread face that is another */
		if (cells[x.cell].group == LWT_REPAIR_NONE || (x.old < 0 && !_lwt_repair_joins(&x)) ||
		    (_lwt_repair_joins(&x) ? x.cell == x.twin_cell
					   : cells[x.cell].shell != LWT_REPAIR_NONE || x.old == cells[x.cell].id))
			continue;
		g = &s->groups[cells[x.cell].group];
		if (!g->leak || edge < g->leak)
			g->leak = edge;
	}
	for (uint32_t l = 0; l < nl; l++)
		s->groups[l].mode = _lwt_repair_rule(&s->groups[l]);
}

/* Group of a cell, an idle one for a cell that nothing demands */
static const LWT_REPAIR_GROUP *
_lwt_repair_group(const LWT_REPAIR_STATE *s, uint32_t cell)
{
	static const LWT_REPAIR_GROUP idle = {.anchor = LWT_REPAIR_NONE};
	const LWT_REPAIR_CELL *cells = s->cells.items;
	return cells[cell].group == LWT_REPAIR_NONE ? &idle : &s->groups[cells[cell].group];
}

#define LWT_REPAIR_SCAN_COMBINED_LIMIT 65536

typedef struct {
	uint32_t group;
	const GBOX *box;
} LWT_REPAIR_SCAN_CELL;

typedef struct {
	uint32_t group;
	const GBOX *e_box;
	bool hit;
} LWT_REPAIR_SCAN_QUERY;

static void
_lwt_repair_scan_hit(void *item, void *userdata)
{
	const LWT_REPAIR_SCAN_CELL *sc = item;
	LWT_REPAIR_SCAN_QUERY *q = userdata;
	if (!q->hit && sc->group == q->group && gbox_overlaps_2d(q->e_box, sc->box))
		q->hit = true;
}

/*
 * A shell that was a part of the universe or of an unread face gets
 * another face. The rings lying directly in it are not known by their
 * labels, as neither is enumerated: find them in the box of the shell,
 * and walk their sides labelled so. Sets found when a ring was walked.
 */
static bool
_lwt_repair_scan(LWT_REPAIR_STATE *s, bool *found)
{
	const LWT_REPAIR_OLD *faces = s->faces.items;
	uint32_t rings = s->rings.count;
	bool ok = true;
	uint32_t *scan_ids = lwalloc((s->cells.count + 1) * sizeof(uint32_t));
	uint32_t nscan = 0;
	GBOX union_box = {0};
	double sum_area = 0.0;
	double union_area;
	uint32_t c, k;
	bool try_combined;

	for (c = 1; c < s->cells.count; c++)
	{
		const LWT_REPAIR_CELL *cell = (const LWT_REPAIR_CELL *)s->cells.items + c;
		const LWT_REPAIR_GROUP *g = _lwt_repair_group(s, c);
		double dx, dy;

		if (cell->shell == LWT_REPAIR_NONE || cell->scanned ||
		    !(g->mode == LWT_REPAIR_NEW || (g->mode == LWT_REPAIR_WEIGH && g->universe) ||
		      (g->mode == LWT_REPAIR_OWN && g->unread && (g->cells > 1 || g->anchor != LWT_REPAIR_NONE))))
			continue;
		if (!nscan)
			union_box = cell->box;
		else
			gbox_merge(&cell->box, &union_box);
		dx = cell->box.xmax - cell->box.xmin;
		dy = cell->box.ymax - cell->box.ymin;
		if (dx > 0.0 && dy > 0.0)
			sum_area += dx * dy;
		scan_ids[nscan++] = c;
	}

	union_area = nscan ? (union_box.xmax - union_box.xmin) * (union_box.ymax - union_box.ymin) : 0.0;
	try_combined = nscan >= 2 && isfinite(union_area) && isfinite(sum_area) &&
		       (union_area == 0.0 || (sum_area > 0.0 && union_area <= 4.0 * sum_area));

	if (try_combined)
	{
		uint64_t combined_limit =
		    s->max_edges < LWT_REPAIR_SCAN_COMBINED_LIMIT ? s->max_edges : LWT_REPAIR_SCAN_COMBINED_LIMIT;
		uint64_t n = 0;
		LWT_ISO_EDGE *edges =
		    lwt_be_getEdgeWithinBox2D(s->topo, &union_box, &n, LWT_COL_EDGE_ALL, (int)(combined_limit + 1));
		if (n == UINT64_MAX)
		{
			lwfree(scan_ids);
			return _lwt_repair_be_error(s);
		}
		if (n <= combined_limit)
		{
			LWT_REPAIR_SCAN_CELL *scells = lwalloc(nscan * sizeof(LWT_REPAIR_SCAN_CELL));
			uint8_t *hit_flags = n ? lwalloc0(2 * n * sizeof(uint8_t)) : NULL;
			GEOSGeometry **sgeoms = nscan > 16 ? lwalloc0(nscan * sizeof(GEOSGeometry *)) : NULL;
			GEOSSTRtree *tree = NULL;
			uint64_t i;

			for (k = 0; k < nscan; k++)
			{
				LWT_REPAIR_CELL *cell = (LWT_REPAIR_CELL *)s->cells.items + scan_ids[k];
				cell->scanned = true;
				scells[k].group = cell->group;
				scells[k].box = &cell->box;
			}

			/* Zero PostgreSQL allocations while GEOS objects are live so an
			 * allocation error cannot bypass GEOSSTRtree/envelope cleanup. */
			if (sgeoms)
			{
				lwgeom_geos_init(lwnotice);
				tree = GEOSSTRtree_create_r(lwgeom_geos_context(), 10);
				if (tree)
				{
					for (k = 0; k < nscan; k++)
					{
						sgeoms[k] = GBOX2GEOS(scells[k].box);
						if (!sgeoms[k])
						{
							GEOSSTRtree_destroy_r(lwgeom_geos_context(), tree);
							tree = NULL;
							break;
						}
						lwgeom_geos_errmsg[0] = '\0';
						GEOSSTRtree_insert_r(
						    lwgeom_geos_context(), tree, sgeoms[k], &scells[k]);
						if (lwgeom_geos_errmsg[0] != '\0')
						{
							GEOSSTRtree_destroy_r(lwgeom_geos_context(), tree);
							tree = NULL;
							break;
						}
					}
				}
			}

			/* Match both sides before transferring edge ownership in
			 * _lwt_repair_cache(), and release all GEOS resources before
			 * any backend/SPI call during ring walks. */
			for (i = 0; i < 2 * n; i++)
			{
				LWT_ISO_EDGE *e = &edges[i / 2];
				LWT_ELEMID label = i % 2 ? e->face_right : e->face_left;
				uint32_t l = _lwt_repair_get(&s->face_map, label);
				GBOX e_box;
				bool match = false;
				uint8_t kind = 2;

				if (l == LWT_REPAIR_NONE || (label && l < s->fetched) ||
				    faces[l].group == LWT_REPAIR_NONE)
					continue;
				if (!e->geom || !e->geom->points || e->geom->points->npoints < 2)
				{
					match = true;
					kind = 1;
				}
				else
				{
					bool used_tree = false;
					ptarray_calculate_gbox_cartesian(e->geom->points, &e_box);
					e_box.flags = lwflags(0, 0, 0);

					if (tree)
					{
						GEOSGeometry *eg = GBOX2GEOS(&e_box);
						if (eg)
						{
							LWT_REPAIR_SCAN_QUERY q = {faces[l].group, &e_box, false};
							lwgeom_geos_errmsg[0] = '\0';
							GEOSSTRtree_query_r(
							    lwgeom_geos_context(), tree, eg, _lwt_repair_scan_hit, &q);
							GEOSGeom_destroy_r(lwgeom_geos_context(), eg);
							if (lwgeom_geos_errmsg[0] != '\0')
							{
								GEOSSTRtree_destroy_r(lwgeom_geos_context(), tree);
								tree = NULL;
							}
							else
							{
								match = q.hit;
								used_tree = true;
							}
						}
					}
					if (!used_tree)
					{
						for (k = 0; k < nscan; k++)
						{
							if (scells[k].group == faces[l].group &&
							    gbox_overlaps_2d(&e_box, scells[k].box))
							{
								match = true;
								break;
							}
						}
					}
				}
				if (match)
					hit_flags[i] = kind;
			}

			if (tree)
				GEOSSTRtree_destroy_r(lwgeom_geos_context(), tree);
			if (sgeoms)
			{
				for (k = 0; k < nscan; k++)
					if (sgeoms[k])
						GEOSGeom_destroy_r(lwgeom_geos_context(), sgeoms[k]);
				lwfree(sgeoms);
			}
			lwfree(scells);

			for (i = 0; ok && i < 2 * n; i++)
			{
				LWT_ISO_EDGE *e;
				if (!hit_flags[i])
					continue;
				e = &edges[i / 2];
				ok = _lwt_repair_cache(s, e);
				if (ok && hit_flags[i] == 2)
					ok = _lwt_repair_walk(s, i % 2 ? -e->edge_id : e->edge_id, true);
			}

			if (hit_flags)
				lwfree(hit_flags);
			if (edges)
				_lwt_release_edges(edges, n);
			lwfree(scan_ids);
			*found = s->rings.count > rings;
			return ok;
		}
		if (edges)
			_lwt_release_edges(edges, n);
	}

	for (k = 0; ok && k < nscan; k++)
	{
		LWT_REPAIR_CELL *cell = (LWT_REPAIR_CELL *)s->cells.items + scan_ids[k];
		uint64_t n = 0;
		LWT_ISO_EDGE *edges;

		cell->scanned = true;
		edges = lwt_be_getEdgeWithinBox2D(s->topo, &cell->box, &n, LWT_COL_EDGE_ALL, s->max_edges + 1);
		if (n == UINT64_MAX)
		{
			lwfree(scan_ids);
			return _lwt_repair_be_error(s);
		}
		if (n > s->max_edges)
			ok = _lwt_repair_refuse_all(s, LWT_REPAIR_EDGE_LIMIT, 0);
		for (uint64_t i = 0; ok && i < 2 * n; i++)
		{
			LWT_ISO_EDGE *e = &edges[i / 2];
			LWT_ELEMID label = i % 2 ? e->face_right : e->face_left;
			uint32_t l = _lwt_repair_get(&s->face_map, label);

			if (l == LWT_REPAIR_NONE || faces[l].group != cell->group || (label && l < s->fetched))
				continue;
			ok = _lwt_repair_cache(s, e) && _lwt_repair_walk(s, i % 2 ? -e->edge_id : e->edge_id, true);
		}
		if (edges)
			_lwt_release_edges(edges, n);
	}
	lwfree(scan_ids);
	*found = s->rings.count > rings;
	return ok;
}

/* Settle contradictions among unreferenced faces by the shell length
 * each face labels in each cell. Sides of an edge lying in one cell
 * bound nothing and are not weighed. */
static void
_lwt_repair_evidence(LWT_REPAIR_STATE *s)
{
	LWT_REPAIR_OLD *faces = s->faces.items;
	const LWT_REPAIR_CELL *cells = s->cells.items;
	LWT_REPAIR_WEIGHT *w = lwalloc((2 * s->edges.count + 1) * sizeof(LWT_REPAIR_WEIGHT));
	uint32_t n = 0, m = 0;
	LWT_REPAIR_HALF x;

	for (uint32_t side = 0; side < 2 * s->edges.count; side++)
	{
		uint32_t l;

		if (!_lwt_repair_describe(s, side, &x))
			continue;
		l = _lwt_repair_get(&s->face_map, x.old);

		if (!x.shell || x.old <= 0 || x.cell == x.twin_cell || faces[l].group != cells[x.cell].group ||
		    _lwt_repair_group(s, x.cell)->mode != LWT_REPAIR_WEIGH)
			continue;
		w[n++] = (LWT_REPAIR_WEIGHT){ptarray_length_2d(_lwt_repair_half(s, x.h)->edge.geom->points),
					     x.old,
					     _lwt_repair_key(x.h),
					     x.cell,
					     l};
	}
	qsort(w, n, sizeof(LWT_REPAIR_WEIGHT), _lwt_repair_cmp_side);
	for (uint32_t i = 0; i < n; i++)
	{
		if (m && w[m - 1].cell == w[i].cell && w[m - 1].label == w[i].label)
			w[m - 1].length += w[i].length;
		else
		{
			w[m] = w[i];
			w[m++].key = _lwt_repair_cell_key(s, w[i].cell);
		}
	}
	qsort(w, m, sizeof(LWT_REPAIR_WEIGHT), _lwt_repair_cmp_weight);
	for (uint32_t i = 0; i < m; i++)
	{
		if (cells[w[i].cell].naming || faces[w[i].label].fate || w[i].length <= 0)
			continue;
		_lwt_repair_name(s, w[i].cell, LWT_REPAIR_FACE_FIXED, w[i].face);
		_lwt_repair_link(s, w[i].face, w[i].cell, LWT_REPAIR_EVIDENCE);
		faces[w[i].label].fate = LWT_REPAIR_OWNER;
	}
	lwfree(w);
}

/* Number new faces -1, -2, ... in the order of their shells */
static void
_lwt_repair_number(LWT_REPAIR_STATE *s)
{
	const LWT_REPAIR_CELL *cells = s->cells.items;
	LWT_REPAIR_KEYED *order = lwalloc(s->cells.count * sizeof(LWT_REPAIR_KEYED));
	uint32_t n = 0;
	LWT_ELEMID id = 0;

	for (uint32_t c = 0; c < s->cells.count; c++)
		if (cells[c].naming == LWT_REPAIR_FACE_SYMBOLIC)
			order[n++] = (LWT_REPAIR_KEYED){_lwt_repair_cell_key(s, c), c};
	qsort(order, n, sizeof(LWT_REPAIR_KEYED), _lwt_repair_cmp_keyed);
	for (uint32_t i = 0; i < n; i++)
		_lwt_repair_name(s, order[i].cell, LWT_REPAIR_FACE_SYMBOLIC, --id);
	lwfree(order);
}

static uint32_t
_lwt_repair_cell_of(const LWT_REPAIR_STATE *s, LWT_ELEMID h)
{
	const LWT_REPAIR_RING *rings = s->rings.items;
	return rings[_lwt_repair_half(s, h)->ring[h < 0]].cell;
}

/* Name the shells and tell what becomes of the old faces */
static void
_lwt_repair_settle(LWT_REPAIR_STATE *s)
{
	LWT_REPAIR_OLD *faces = s->faces.items;
	const LWT_REPAIR_CELL *cells = s->cells.items;
	const LWT_REPAIR_RING *rings = s->rings.items;

	for (uint32_t c = 1; c < s->cells.count; c++)
	{
		const LWT_REPAIR_GROUP *g = _lwt_repair_group(s, c);
		const LWT_REPAIR_OLD *f = &faces[g->keep];
		bool whole = g->cells == 1 && g->anchor == LWT_REPAIR_NONE;

		if (cells[c].shell == LWT_REPAIR_NONE)
			continue;
		if (g->mode == LWT_REPAIR_OWN)
		{
			/* An unread face stays what it is around its new parts */
			if (g->anchor == LWT_REPAIR_NONE && c == _lwt_repair_cell_of(s, f->claim))
				_lwt_repair_name(s, c, LWT_REPAIR_FACE_FIXED, f->id);
			else
				_lwt_repair_name(s, c, LWT_REPAIR_FACE_SYMBOLIC, 0);
			if (!whole || g->keep < s->fetched)
				_lwt_repair_link(s, f->id, c, whole ? LWT_REPAIR_KEEP : LWT_REPAIR_SPLIT);
		}
		else if (g->mode == LWT_REPAIR_JOIN)
			_lwt_repair_name(s, c, LWT_REPAIR_FACE_FIXED, f->id);
		else if (g->mode == LWT_REPAIR_IDLE)
			_lwt_repair_refuse(s, LWT_REPAIR_AMBIGUOUS, 0, _lwt_repair_abs(rings[cells[c].shell].canon));
	}
	for (uint32_t l = 0; l < s->faces.count; l++)
	{
		LWT_REPAIR_OLD *f = &faces[l];
		const LWT_REPAIR_GROUP *g = &s->groups[f->group == LWT_REPAIR_NONE ? l : f->group];

		if (!f->id || f->group == LWT_REPAIR_NONE)
			continue;
		if (g->mode == LWT_REPAIR_OWN)
		{
			f->fate = LWT_REPAIR_OWNER;
			if (g->cells && g->anchor != LWT_REPAIR_NONE)
				_lwt_repair_link(s, f->id, g->anchor, LWT_REPAIR_SPLIT);
		}
		else if (g->mode == LWT_REPAIR_JOIN)
		{
			_lwt_repair_link(s, f->id, g->cell, LWT_REPAIR_MERGE);
			f->fate = l == g->keep ? LWT_REPAIR_OWNER : LWT_REPAIR_GONE;
		}
		else if (g->mode == LWT_REPAIR_REFUSE)
		{
			_lwt_repair_refuse(s,
					   g->universe ? LWT_REPAIR_OPEN_BOUNDARY : LWT_REPAIR_AMBIGUOUS,
					   f->id,
					   g->universe && g->leak ? g->leak : _lwt_repair_abs(f->claim));
			f->fate = LWT_REPAIR_REFUSED;
		}
	}

	_lwt_repair_evidence(s);
	/* Shells of the universal face, and those no face is left for */
	for (uint32_t c = 1; c < s->cells.count; c++)
	{
		LWT_REPAIR_MODE mode = _lwt_repair_group(s, c)->mode;

		if (cells[c].shell == LWT_REPAIR_NONE || cells[c].naming ||
		    (mode != LWT_REPAIR_NEW && mode != LWT_REPAIR_WEIGH))
			continue;
		_lwt_repair_name(s, c, LWT_REPAIR_FACE_SYMBOLIC, 0);
		_lwt_repair_link(s, 0, c, LWT_REPAIR_CREATE);
	}
	/* Read faces left without a cell end where their labels lie, which
	 * a face a TopoGeometry is made of cannot */
	for (uint32_t l = 0; l < s->fetched; l++)
	{
		LWT_REPAIR_OLD *f = &faces[l];

		if (f->fate)
			continue;
		if (f->unreferenced)
		{
			_lwt_repair_link(s, f->id, _lwt_repair_cell_of(s, f->any), LWT_REPAIR_ORPHAN);
			f->fate = LWT_REPAIR_GONE;
		}
		else
			_lwt_repair_refuse(s, LWT_REPAIR_ORPHAN_REFERENCED, f->id, _lwt_repair_abs(f->any));
	}
	_lwt_repair_number(s);
}

/* New faces, kept faces without a row, and those whose stored mbr
 * differs from their shell */
static bool
_lwt_repair_face_rows(LWT_REPAIR_STATE *s)
{
	LWT_REPAIR_OLD *faces = s->faces.items;
	const LWT_REPAIR_CELL *cells = s->cells.items;
	LWT_ELEMID *ids = lwalloc((s->fetched + 1) * sizeof(LWT_ELEMID));
	LWT_ISO_FACE *found = NULL;
	uint64_t n = 0;

	for (uint32_t i = 0; i < s->fetched; i++)
		if (faces[i].fate == LWT_REPAIR_OWNER)
			ids[n++] = faces[i].id;
	if (n)
		found = lwt_be_getFaceById(s->topo, ids, &n, LWT_COL_FACE_ALL);
	lwfree(ids);
	if (n == UINT64_MAX)
		return _lwt_repair_be_error(s);
	for (uint64_t i = 0; i < n; i++)
	{
		uint32_t f = _lwt_repair_get(&s->face_map, found[i].face_id);

		if (f == LWT_REPAIR_NONE)
			continue;
		faces[f].known = true;
		if (found[i].mbr)
		{
			faces[f].mbr = *found[i].mbr;
			faces[f].sized = true;
		}
	}
	if (found)
		_lwt_release_faces(found, n);

	for (uint32_t c = 0; c < s->cells.count; c++)
	{
		LWT_REPAIR_FACE *row;
		bool insert = true;

		if (cells[c].shell == LWT_REPAIR_NONE || !cells[c].naming)
			continue;
		if (cells[c].naming == LWT_REPAIR_FACE_FIXED)
		{
			uint32_t l = _lwt_repair_get(&s->face_map, cells[c].id);

			/* Unread faces are not checked */
			if (l >= s->fetched || (faces[l].sized && gbox_same_2d(&faces[l].mbr, &cells[c].box)))
				continue;
			insert = !faces[l].known;
		}
		row = _lwt_repair_push(&s->out_faces, sizeof(LWT_REPAIR_FACE));
		row->face_id = cells[c].id;
		row->mbr = cells[c].box;
		row->insert = insert;
	}
	return true;
}

/* Face a side gets: the id of its cell, else its old label */
static LWT_ELEMID
_lwt_repair_side_face(const LWT_REPAIR_STATE *s, const LWT_REPAIR_CEDGE *c, LWT_ELEMID h)
{
	const LWT_REPAIR_RING *rings = s->rings.items;
	const LWT_REPAIR_CELL *cells = s->cells.items;
	uint32_t r = c->ring[h < 0];

	if (r == LWT_REPAIR_NONE || rings[r].cell == LWT_REPAIR_NONE || !cells[rings[r].cell].naming)
		return _lwt_repair_label(c, h);
	return cells[rings[r].cell].id;
}

static void
_lwt_repair_rows(LWT_REPAIR_STATE *s)
{
	const LWT_REPAIR_CEDGE *edges = s->edges.items;
	const LWT_REPAIR_OLD *faces = s->faces.items;
	const LWT_REPAIR_CELL *cells = s->cells.items;
	LWT_REPAIR_LINEAGE *lineage = s->lineage.items;

	for (uint32_t i = 0; i < s->edges.count; i++)
	{
		const LWT_REPAIR_CEDGE *c = &edges[i];
		LWT_ELEMID left = _lwt_repair_side_face(s, c, c->edge.edge_id);
		LWT_ELEMID right = _lwt_repair_side_face(s, c, -c->edge.edge_id);
		LWT_REPAIR_FACE_EDGE *row;

		if (left >= 0 && left == c->edge.face_left && right >= 0 && right == c->edge.face_right)
			continue;
		row = _lwt_repair_push(&s->out_edges, sizeof(LWT_REPAIR_FACE_EDGE));
		row->edge_id = c->edge.edge_id;
		row->face_left = left;
		row->face_right = right;
	}
	for (uint32_t i = 0; i < s->faces.count; i++)
	{
		if (faces[i].fate == LWT_REPAIR_GONE)
		{
			LWT_ELEMID *id = _lwt_repair_push(&s->retired, sizeof(LWT_ELEMID));
			*id = faces[i].id;
		}
	}
	for (uint32_t i = 0; i < s->lineage.count; i++)
		lineage[i].new_face = cells[lineage[i].new_face].id;
}

static void
_lwt_repair_clear(LWT_REPAIR_STATE *s)
{
	LWT_REPAIR_CEDGE *edges = s->edges.items;
	LWT_REPAIR_ARRAY *arrays[] = {&s->edges,
				      &s->rings,
				      &s->cells,
				      &s->faces,
				      &s->queue,
				      &s->out_faces,
				      &s->retired,
				      &s->out_edges,
				      &s->lineage,
				      &s->refusals};

	for (uint32_t i = 0; i < s->edges.count; i++)
		lwline_free(edges[i].edge.geom);
	for (size_t i = 0; i < sizeof(arrays) / sizeof(arrays[0]); i++)
		_lwt_repair_free(arrays[i]->items);
	_lwt_repair_free(s->edge_map.slots);
	_lwt_repair_free(s->face_map.slots);
	_lwt_repair_free(s->external_map.slots);
	_lwt_repair_forget(s);
}

static LWT_REPAIR_PLAN *
_lwt_plan_faces(LWT_TOPOLOGY *topo,
		const LWT_ELEMID *seed_edges,
		uint64_t num_seed_edges,
		const LWT_ELEMID *unreferenced_faces,
		uint64_t num_unreferenced_faces,
		uint64_t max_edges,
		bool allow_unlabelled)
{
	LWT_REPAIR_STATE s;
	LWT_REPAIR_PLAN *plan = NULL;
	bool ok, found = true;

	memset(&s, 0, sizeof(s));
	s.topo = topo;
	s.max_edges = max_edges && max_edges < LWT_REPAIR_MOST_EDGES ? max_edges : LWT_REPAIR_MOST_EDGES;
	s.allow_unlabelled = allow_unlabelled;
	ok = _lwt_repair_close(&s, seed_edges, num_seed_edges);
	for (uint64_t i = 0; ok && i < num_unreferenced_faces; i++)
	{
		LWT_REPAIR_OLD *faces = s.faces.items;
		uint32_t f = _lwt_repair_get(&s.face_map, unreferenced_faces[i]);

		if (f != LWT_REPAIR_NONE)
			faces[f].unreferenced = true;
	}
	/* Rings found in new shells may contradict what was settled */
	while (ok && found)
	{
		ok = _lwt_repair_cells(&s);
		if (ok)
		{
			_lwt_repair_groups(&s);
			ok = _lwt_repair_scan(&s, &found);
		}
	}
	if (ok)
	{
		_lwt_repair_settle(&s);
		/* A refused plan has nothing but refusals */
		if (!s.refusals.count)
		{
			ok = _lwt_repair_face_rows(&s);
			if (ok)
				_lwt_repair_rows(&s);
		}
		else
			s.lineage.count = 0;
	}
	else if (s.fatal.reason)
	{
		_lwt_repair_refuse(&s, s.fatal.reason, 0, s.fatal.edge_id);
		ok = true;
	}

	if (ok)
	{
		plan = lwalloc(sizeof(LWT_REPAIR_PLAN));
		plan->faces = _lwt_repair_hand_over(
		    &s.out_faces, sizeof(LWT_REPAIR_FACE), _lwt_repair_cmp_face, &plan->num_faces);
		plan->retired =
		    _lwt_repair_hand_over(&s.retired, sizeof(LWT_ELEMID), _lwt_repair_cmp_id, &plan->num_retired);
		plan->edges = _lwt_repair_hand_over(
		    &s.out_edges, sizeof(LWT_REPAIR_FACE_EDGE), _lwt_repair_cmp_edge, &plan->num_edges);
		plan->lineage = _lwt_repair_hand_over(
		    &s.lineage, sizeof(LWT_REPAIR_LINEAGE), _lwt_repair_cmp_lineage, &plan->num_lineage);
		plan->refusals = _lwt_repair_hand_over(
		    &s.refusals, sizeof(LWT_REPAIR_REFUSAL), _lwt_repair_cmp_refusal, &plan->num_refusals);
	}
	_lwt_repair_clear(&s);
	return plan;
}

LWT_REPAIR_PLAN *
_lwt_RepairPlanFaces(LWT_TOPOLOGY *topo,
		     const LWT_ELEMID *seed_edges,
		     uint64_t num_seed_edges,
		     const LWT_ELEMID *unreferenced_faces,
		     uint64_t num_unreferenced_faces,
		     uint64_t max_edges)
{
	return _lwt_plan_faces(
	    topo, seed_edges, num_seed_edges, unreferenced_faces, num_unreferenced_faces, max_edges, false);
}

LWT_REPAIR_PLAN *
_lwt_RepairPlanFacesForBatch(LWT_TOPOLOGY *topo,
			     const LWT_ELEMID *seed_edges,
			     uint64_t num_seed_edges,
			     uint64_t max_edges)
{ return _lwt_plan_faces(topo, seed_edges, num_seed_edges, NULL, 0, max_edges, true); }

void
_lwt_RepairPlanFree(LWT_REPAIR_PLAN *plan)
{
	if (!plan)
		return;
	_lwt_repair_free(plan->faces);
	_lwt_repair_free(plan->retired);
	_lwt_repair_free(plan->edges);
	_lwt_repair_free(plan->lineage);
	_lwt_repair_free(plan->refusals);
	lwfree(plan);
}

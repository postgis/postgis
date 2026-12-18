/**********************************************************************
 * PostGIS - Spatial Types for PostgreSQL
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 * Distributed under the GNU General Public Licence. See COPYING.
 **********************************************************************/

#include "liblwgeom_topo_internal.h"
#include "lwt_repair_patch.h"
#include "lwt_tolerance.h"

/* All contacts are measured against the same snapshot. Never feed a
 * rounded crossing or a split piece back into the segment search. */
typedef struct {
	LWT_ELEMID id;
	const LWT_ISO_EDGE *source;
	const POINTARRAY *points;
	POINT4D ends[2];
	uint32_t first, last;
	bool fixed;
} RepairEdge;

typedef struct {
	const LWT_REPAIR_INPUT *input;
	LWT_REPAIR_PATCH *patch;
	LWT_REPAIR_LIMITS limits;
	double tolerance;
	int32_t srid;
	_lwt_NodedEndpoints index;
	RepairEdge *edges;
	LWT_SEGMENT_CONTACT *contacts;
} RepairPlan;

static bool
refuse(LWT_REPAIR_PATCH *p, LWT_REPAIR_STATUS status, LWT_ELEMID a, LWT_ELEMID b)
{
	p->status = status;
	p->id1 = a;
	p->id2 = b;
	return false;
}

void
_lwt_FreeRepairPatch(LWT_REPAIR_PATCH *p)
{
	if (!p)
		return;
	for (uint32_t i = 0; i < p->nnode_map; i++)
		lwpoint_free(p->node_map[i].geom);
	for (uint32_t i = 0; i < p->nedges; i++)
		lwline_free(p->edges[i].geom);
	if (p->node_map)
		lwfree(p->node_map);
	if (p->edges)
		lwfree(p->edges);
	if (p->edge_map)
		lwfree(p->edge_map);
	*p = (LWT_REPAIR_PATCH){0};
}

static bool
valid_geom(const RepairPlan *plan, const LWGEOM *g, uint8_t type)
{
	return g && g->type == type && g->srid == plan->srid && !FLAGS_GET_M(g->flags) &&
	       FLAGS_GET_Z(g->flags) == plan->input->hasz && !lwgeom_is_empty(g) && lwgeom_isfinite(g);
}

/* The shared endpoint cache accepts positive values. Store a one-based
 * row number there, independently of the sign of a new node slot. */
static LWT_REPAIR_NODE *
node_at(RepairPlan *plan, const POINT4D *pt)
{
	LWT_ELEMID row = _lwt_NodedEndpointsFind(&plan->index, (const POINT2D *)pt);
	return row ? &plan->patch->node_map[row - 1] : NULL;
}

static bool
prepare_nodes(RepairPlan *plan)
{
	const LWT_REPAIR_INPUT *in = plan->input;
	LWT_REPAIR_PATCH *p = plan->patch;
	for (uint32_t i = 0; i < in->nnodes; i++)
	{
		const LWT_ISO_NODE *node = &in->nodes[i];
		LW_ON_INTERRUPT(return refuse(p, LWT_REPAIR_LIMIT, node->node_id, 0));
		if (node->node_id <= 0 || !valid_geom(plan, (LWGEOM *)node->geom, POINTTYPE))
			return refuse(p, LWT_REPAIR_INVALID, node->node_id, 0);
		POINT4D pt = getPoint4d(node->geom->point, 0);
		/* Temporarily carry preference rank through the ID sort. */
		uint32_t rank = in->referenced && in->referenced[i] ? 0 : 2;
		for (uint32_t j = 0; rank == 2 && j < in->nedges; j++)
			if (in->edges[j].start_node == node->node_id || in->edges[j].end_node == node->node_id)
				rank = 1;
		p->node_map[p->nnode_map++] =
		    (LWT_REPAIR_NODE){node->node_id, rank, lwpoint_make(plan->srid, in->hasz, false, &pt)};
	}
	qsort(p->node_map, p->nnode_map, sizeof(*p->node_map), _lwt_compare_elemid);
	/* First insertion wins. Prefer external references, then incident
	 * nodes, then isolated ones, in ascending ID order within each set. */
	for (uint32_t pass = 0; pass < 3; pass++)
	{
		for (uint32_t i = 0; i < in->nnodes; i++)
		{
			LWT_REPAIR_NODE *row = &p->node_map[i];
			if (!pass && i && p->node_map[i - 1].old_node == row->old_node)
				return refuse(p, LWT_REPAIR_INVALID, row->old_node, 0);
			if (row->new_node == pass)
				_lwt_NodedEndpointsAdd(&plan->index, getPoint2d_cp(row->geom->point, 0), i + 1);
		}
	}
	for (uint32_t i = 0; i < in->nnodes; i++)
	{
		LWT_REPAIR_NODE *row = &p->node_map[i];
		POINT4D pt = getPoint4d(row->geom->point, 0);
		LWT_REPAIR_NODE *owner = node_at(plan, &pt);
		if (in->hasz && getPoint4d(owner->geom->point, 0).z != pt.z)
			return refuse(p, LWT_REPAIR_Z_CONFLICT, row->old_node, owner->old_node);
		row->new_node = owner->old_node;
	}
	return true;
}

static bool
prepare_edge(RepairPlan *plan, RepairEdge *e)
{
	LWT_REPAIR_PATCH *p = plan->patch;
	const LWT_ISO_EDGE *src = e->source;
	const POINTARRAY *pa = e->points = src->geom->points;
	uint32_t last = pa->npoints - 1;
	for (uint32_t i = 0; i < 2; i++)
	{
		uint32_t v = i ? last : 0;
		LWT_ELEMID id = i ? src->end_node : src->start_node;
		POINT4D pt = getPoint4d(pa, v);
		LWT_REPAIR_NODE *n = node_at(plan, &pt);
		if (!n)
			n = bsearch(&id, p->node_map, p->nnode_map, sizeof(*n), _lwt_compare_elemid);
		if (!n)
			return refuse(p, LWT_REPAIR_ENDPOINT, e->id, id);
		POINT4D q = getPoint4d(n->geom->point, 0);
		/* A merged node publishes its survivor's signed zero bits. */
		if (n->old_node != n->new_node)
			q = getPoint4d(node_at(plan, &q)->geom->point, 0);
		if (plan->input->hasz && q.z != pt.z)
			return refuse(p, LWT_REPAIR_Z_CONFLICT, e->id, n->old_node);
		if (e->fixed && (n->new_node != id || !P2D_SAME_STRICT(&pt, &q)))
			return refuse(p, LWT_REPAIR_FIXED, e->id, id);
		if (!P2D_SAME_STRICT(&pt, &q))
		{
			/* A nearby interior segment can hide an excessive endpoint
			 * move from a whole-line coverage check. Test singletons too. */
			POINTARRAY point = {.npoints = 1, .serialized_pointlist = (uint8_t *)&pt};
			LWLINE a = {.type = LINETYPE, .points = &point},
			       b = {.type = LINETYPE, .points = n->geom->point};
			if (!plan->tolerance || !_lwt_LineworkWithinTolerance(lwline_as_lwgeom(&a),
									      lwline_as_lwgeom(&b),
									      plan->tolerance,
									      plan->limits.max_segment_pairs))
				return refuse(p, LWT_REPAIR_ENDPOINT, e->id, id);
		}
		e->ends[i] = q;
	}
	e->first = UINT32_MAX;
	for (uint32_t i = 1; i <= last; i++)
	{
		POINT4D a = getPoint4d(pa, i - 1), b = getPoint4d(pa, i);
		if (!P2D_SAME_STRICT(&a, &b))
		{
			if (e->first == UINT32_MAX)
				e->first = i - 1;
			e->last = i - 1;
		}
		else if (plan->input->hasz && a.z != b.z)
			return refuse(p, LWT_REPAIR_Z_CONFLICT, e->id, 0);
	}
	if (e->first == UINT32_MAX)
	{
		/* Only an already zero-length edge at its surviving node may go. */
		POINT4D first = getPoint4d(pa, 0);
		if (e->fixed || !P2D_SAME_STRICT(&first, e->ends) || !P2D_SAME_STRICT(&first, &e->ends[1]))
			return refuse(p, LWT_REPAIR_INVALID, e->id, 0);
		/* The surviving node is the only descendant of a collapsed edge. */
		LWLINE point = {.type = LINETYPE, .points = node_at(plan, &first)->geom->point};
		if (!_lwt_LineworkWithinTolerance(lwline_as_lwgeom(src->geom),
						  lwline_as_lwgeom(&point),
						  plan->tolerance,
						  plan->limits.max_segment_pairs))
			return refuse(p, LWT_REPAIR_DISPLACEMENT, e->id, 0);
		e->points = NULL;
	}
	return true;
}

static int
compare_contact(const void *a, const void *b)
{
	const LWT_SEGMENT_CONTACT *x = a, *y = b;
	return (x->fraction > y->fraction) - (x->fraction < y->fraction);
}

/* Compare coordinates, including Z, without distinguishing signed zeros. */
static int8_t
same_walk(const POINTARRAY *a, const POINTARRAY *b)
{
	if (a->npoints != b->npoints)
		return 0;
	bool forward = true, reverse = true;
	for (uint32_t i = 0; i < a->npoints && (forward || reverse); i++)
	{
		POINT4D p = getPoint4d(a, i), q = getPoint4d(b, i), r = getPoint4d(b, b->npoints - 1 - i);
		forward = forward && P3DZ_SAME_STRICT(&p, &q);
		reverse = reverse && P3DZ_SAME_STRICT(&p, &r);
	}
	return forward ? 1 : reverse ? -1 : 0;
}

/* A segment may meet several edges and an existing node at the same
 * position. Round from the exact rational intersection for every incident
 * segment. The same rational XY always maps to the same binary64 pair. */
static bool
collect_contacts(RepairPlan *plan, const RepairEdge *edge, uint32_t s, uint32_t *count)
{
	const POINTARRAY *original = edge->points;
	POINT4D a = getPoint4d(original, s), b = getPoint4d(original, s + 1);
	*count = 0;
	for (uint32_t i = 0; i < plan->input->nnodes; i++)
	{
		/* Use the sorted survivors, including their signed zero bits. */
		const LWT_REPAIR_NODE *node = &plan->patch->node_map[i];
		if (node->old_node != node->new_node)
			continue;
		const POINT2D *q = getPoint2d_cp(node->geom->point, 0);
		bool exact;
		*count += _lwt_segment_contacts(&a, &b, q, q, plan->contacts + *count, &exact);
	}
	for (uint32_t i = 0; i < plan->input->nedges; i++)
	{
		const RepairEdge *other = &plan->edges[i];
		const POINTARRAY *pa = other->points;
		if (!pa)
			continue;
		/* A duplicate can reuse the whole walk only if both sources
		 * agree on the same endpoint moves. */
		int8_t direction = other == edge ? 0 : same_walk(original, pa);
		if (direction)
		{
			if (!P3DZ_SAME_STRICT(&edge->ends[0], &other->ends[direction < 0]) ||
			    !P3DZ_SAME_STRICT(&edge->ends[1], &other->ends[direction > 0]))
				return refuse(plan->patch, LWT_REPAIR_ENDPOINT, edge->id, other->id);
			continue;
		}
		for (uint32_t j = 0; j + 1 < pa->npoints; j++)
		{
			if (edge == other && j == s)
				continue;
			const POINT2D *c = getPoint2d_cp(pa, j), *d = getPoint2d_cp(pa, j + 1);
			if (P2D_SAME_STRICT(c, d))
				continue;
			bool exact;
			uint32_t n = _lwt_segment_contacts(&a, &b, c, d, plan->contacts + *count, &exact);
			if (!n)
				continue;
			if (!exact && !plan->tolerance)
				return refuse(plan->patch, LWT_REPAIR_NONREPRESENTABLE, edge->id, other->id);
			/* A common endpoint may move as a group. An interior
			 * contact still pins the original position. */
			if (n == 1)
			{
				const POINT4D *pt = &plan->contacts[*count].point;
				bool at_start = s == edge->first && P2D_SAME_STRICT(pt, &a);
				bool other_start = j == other->first && P2D_SAME_STRICT(pt, c);
				if ((at_start || (s == edge->last && P2D_SAME_STRICT(pt, &b))) &&
				    (other_start || (j == other->last && P2D_SAME_STRICT(pt, d))))
				{
					if (!P3DZ_SAME_STRICT(&edge->ends[!at_start], &other->ends[!other_start]))
						return refuse(plan->patch, LWT_REPAIR_ENDPOINT, edge->id, other->id);
					continue;
				}
			}
			if (n == 1 && edge == other)
			{
				/* Repeated vertices between adjacent nonzero segments
				 * don't turn their common vertex into a split. */
				uint32_t k = FP_MIN(j, s) + 1;
				while (k < FP_MAX(j, s) &&
				       P2D_SAME_STRICT(getPoint2d_cp(pa, k), getPoint2d_cp(pa, k + 1)))
					k++;
				if (k == FP_MAX(j, s))
					continue;
			}
			*count += n;
		}
	}
	qsort(plan->contacts, *count, sizeof(*plan->contacts), compare_contact);
	return true;
}

static bool
emit_piece(RepairPlan *plan,
	   const RepairEdge *e,
	   POINTARRAY *pa,
	   LWT_ELEMID start,
	   LWT_ELEMID end,
	   uint32_t ordinal,
	   double from,
	   double to)
{
	LWT_REPAIR_PATCH *p = plan->patch;
	if (p->nedge_map >= plan->limits.max_elements)
		return refuse(p, LWT_REPAIR_LIMIT, e->id, 0);
	LWT_REPAIR_EDGE *row = &p->edge_map[p->nedge_map++];
	*row = (LWT_REPAIR_EDGE){e->id, ordinal == 1 ? e->id : -(LWT_ELEMID)p->nedge_map, ordinal, 1, from, to, 0};
	/* Overlap endpoints split both sources, so equal pieces share the
	 * same coordinate sequence in one direction or the other. */
	for (uint32_t i = 0; i < p->nedges; i++)
	{
		LWT_ISO_EDGE *out = &p->edges[i];
		int8_t direction = same_walk(out->geom->points, pa);
		if (!direction)
			continue;
		row->direction = direction;
		/* An existing first piece takes precedence over a fresh slot. */
		if (out->edge_id < 0 && ordinal == 1)
		{
			for (uint32_t j = 0; j + 1 < p->nedge_map; j++)
			{
				LWT_REPAIR_EDGE *old = &p->edge_map[j];
				if (old->new_edge_slot != out->edge_id)
					continue;
				old->new_edge_slot = e->id;
				old->direction *= row->direction;
			}
			if (row->direction < 0)
				ptarray_reverse_in_place(out->geom->points);
			out->start_node = start;
			out->end_node = end;
			out->edge_id = e->id;
			row->direction = 1;
		}
		row->new_edge_slot = out->edge_id;
		ptarray_free(pa);
		return true;
	}
	p->edges[p->nedges++] = (LWT_ISO_EDGE){.edge_id = row->new_edge_slot,
					       .start_node = start,
					       .end_node = end,
					       .geom = lwline_construct(plan->srid, NULL, pa)};
	return true;
}

static bool
split_edge(RepairPlan *plan, const RepairEdge *e)
{
	const POINTARRAY *pa = e->points;
	LWT_REPAIR_PATCH *p = plan->patch;
	POINT4D first = e->ends[0];
	LWT_ELEMID start = node_at(plan, &first)->new_node;
	POINTARRAY *piece = ptarray_construct_empty(plan->input->hasz, false, 2);
	ptarray_append_point(piece, &first, true);
	uint32_t ordinal = 0;
	double from = 0;
	for (uint32_t s = e->first; s <= e->last && !p->status; s++)
	{
		POINT4D a = getPoint4d(pa, s), b = getPoint4d(pa, s + 1);
		if (P2D_SAME_STRICT(&a, &b))
			continue;
		LW_ON_INTERRUPT(refuse(p, LWT_REPAIR_LIMIT, e->id, 0));
		if (p->status)
			break;
		uint32_t count;
		if (!collect_contacts(plan, e, s, &count))
			break;
		/* An endpoint move cannot erase an interior contact. Keep
		 * the old traversal positions, substituting only the last end. */
		if (s == e->last)
		{
			POINT4D end = e->ends[1];
			if (!P2D_SAME_STRICT(&end, &b))
			{
				if (count && P2D_SAME_STRICT(&plan->contacts[count - 1].point, &b))
				{
					refuse(p, LWT_REPAIR_ENDPOINT, e->id, e->source->end_node);
					break;
				}
				plan->contacts[count++] = (LWT_SEGMENT_CONTACT){end, 1};
				b = end;
			}
		}
		for (uint32_t i = 0; i < count; i++)
		{
			const LWT_SEGMENT_CONTACT *c = &plan->contacts[i];
			if (s == e->first && P2D_SAME_STRICT(&a, &c->point) && !P2D_SAME_STRICT(&a, &first))
			{
				refuse(p, LWT_REPAIR_ENDPOINT, e->id, e->source->start_node);
				break;
			}
			/* Distinct contacts indistinguishable in the source map
			 * cannot be published in an arbitrary qsort tie order. */
			if (i && c->fraction == plan->contacts[i - 1].fraction &&
			    !P2D_SAME_STRICT(&c->point, &plan->contacts[i - 1].point))
			{
				refuse(p, LWT_REPAIR_NONREPRESENTABLE, e->id, 0);
				break;
			}
			if (i && P2D_SAME_STRICT(&c->point, &plan->contacts[i - 1].point))
			{
				if (plan->input->hasz && c->point.z != plan->contacts[i - 1].point.z)
				{
					refuse(p, LWT_REPAIR_Z_CONFLICT, e->id, 0);
					break;
				}
				continue;
			}
			POINT4D pt = c->point;
			LWT_REPAIR_NODE *n = node_at(plan, &pt);
			if (!n)
			{
				if (p->nnode_map >= plan->limits.max_elements)
				{
					refuse(p, LWT_REPAIR_LIMIT, e->id, 0);
					break;
				}
				n = &p->node_map[p->nnode_map++];
				n->new_node = -(LWT_ELEMID)(p->nnode_map - plan->input->nnodes);
				n->geom = lwpoint_make(plan->srid, plan->input->hasz, false, &pt);
				_lwt_NodedEndpointsAdd(&plan->index, getPoint2d_cp(n->geom->point, 0), p->nnode_map);
			}
			if (plan->input->hasz && (!isfinite(pt.z) || getPoint4d(n->geom->point, 0).z != pt.z))
			{
				refuse(p, LWT_REPAIR_Z_CONFLICT, e->id, n->new_node);
				break;
			}
			pt = getPoint4d(n->geom->point, 0);
			ptarray_append_point(piece, &pt, false);
			if (piece->npoints < 2)
				continue;
			double to = s + c->fraction;
			if (!emit_piece(plan, e, piece, start, n->new_node, ++ordinal, from, to))
				break;
			start = n->new_node;
			from = to;
			piece = ptarray_construct_empty(plan->input->hasz, false, 2);
			ptarray_append_point(piece, &pt, true);
		}
		ptarray_append_point(piece, &b, false);
	}
	ptarray_free(piece);
	if (p->status)
		return false;
	if (!ordinal)
		return refuse(p, LWT_REPAIR_INVALID, e->id, 0);
	p->edge_map[p->nedge_map - 1].source_end = pa->npoints - 1;
	return true;
}

/* Test the whole directed walk, including every reuse of a shared edge.
 * A collection represents the union for the symmetric coverage predicate. */
static bool
certify_edge(RepairPlan *plan, const RepairEdge *e, LWGEOM **parts)
{
	LWT_REPAIR_PATCH *p = plan->patch;
	const POINTARRAY *pa = e->points;
	uint32_t count = 0;
	double pos = 0;
	if (!pa)
		return true;
	LWT_ELEMID node = node_at(plan, &e->ends[0])->new_node;
	for (uint32_t j = 0; j < p->nedge_map; j++)
	{
		LWT_REPAIR_EDGE *row = &p->edge_map[j];
		if (row->old_edge != e->id)
			continue;
		if (!(row->source_end > pos))
			return refuse(p, LWT_REPAIR_NONREPRESENTABLE, e->id, row->new_edge_slot);
		if (row->ordinal != count + 1 || row->source_start != pos ||
		    (row->direction != 1 && row->direction != -1))
			return refuse(p, LWT_REPAIR_INVALID, e->id, row->new_edge_slot);
		uint32_t k = 0;
		while (k < p->nedges && p->edges[k].edge_id != row->new_edge_slot)
			k++;
		if (k == p->nedges)
			return refuse(p, LWT_REPAIR_INVALID, e->id, row->new_edge_slot);
		const LWT_ISO_EDGE *part = &p->edges[k];
		LWT_ELEMID entry = row->direction > 0 ? part->start_node : part->end_node;
		if (node != entry)
			return refuse(p, LWT_REPAIR_ENDPOINT, e->id, node);
		node = row->direction > 0 ? part->end_node : part->start_node;
		pos = row->source_end;
		if (e->fixed &&
		    (part->edge_id != e->id || row->direction != 1 || !ptarray_same(pa, part->geom->points)))
			return refuse(p, LWT_REPAIR_FIXED, e->id, part->edge_id);

		parts[count++] = lwline_as_lwgeom(part->geom);
	}
	if (!count || pos != pa->npoints - 1 || node != node_at(plan, &e->ends[1])->new_node)
		return refuse(p, LWT_REPAIR_ENDPOINT, e->id, node);
	LWCOLLECTION trial = {.type = MULTILINETYPE, .ngeoms = count, .maxgeoms = count, .geoms = parts};
	const LWGEOM *orig = lwline_as_lwgeom(e->source->geom);
	uint64_t budget = plan->limits.max_segment_pairs;
	if (!_lwt_LineworkWithinTolerance(orig, (LWGEOM *)&trial, plan->tolerance, budget))
		return refuse(p, LWT_REPAIR_DISPLACEMENT, e->id, 0);
	double bound = plan->tolerance;
	if (bound && _lwt_LineworkWithinTolerance(orig, (LWGEOM *)&trial, 0, budget))
		bound = 0;
	for (uint32_t i = 0; i < p->nedge_map; i++)
	{
		LWT_REPAIR_EDGE *row = &p->edge_map[i];
		if (row->old_edge != e->id)
			continue;
		row->displacement = bound;
	}
	return true;
}

static bool
check_plan(RepairPlan *plan)
{
	LWT_REPAIR_PATCH *p = plan->patch;
	uint64_t segments = 0;
	uint32_t fixed = 0;
	for (uint32_t i = 0; i < plan->input->nedges; i++)
		fixed += plan->edges[i].fixed;
	for (uint32_t i = 0; i < p->nedges; i++)
	{
		const LWT_ISO_EDGE *e = &p->edges[i];
		LW_ON_INTERRUPT(return refuse(p, LWT_REPAIR_LIMIT, e->edge_id, 0));
		if (!e->edge_id || !valid_geom(plan, (LWGEOM *)e->geom, LINETYPE) || e->geom->points->npoints < 2)
			return refuse(p, LWT_REPAIR_INVALID, e->edge_id, 0);
		segments += e->geom->points->npoints - 1;
		if (segments > plan->limits.max_elements ||
		    segments > plan->limits.max_segment_pairs / (segments + p->nnode_map))
			return refuse(p, LWT_REPAIR_LIMIT, e->edge_id, 0);
		if (!lwgeom_is_simple(lwline_as_lwgeom(e->geom)))
			return refuse(p, LWT_REPAIR_NONPLANAR, e->edge_id, e->edge_id);
		const POINTARRAY *pa = e->geom->points;
		for (uint32_t j = 0; j < 2; j++)
		{
			POINT4D pt = getPoint4d(pa, j ? pa->npoints - 1 : 0);
			LWT_REPAIR_NODE *n = node_at(plan, &pt);
			LWT_ELEMID id = j ? e->end_node : e->start_node;
			if (!n || n->new_node != id || (plan->input->hasz && pt.z != getPoint4d(n->geom->point, 0).z))
				return refuse(p, LWT_REPAIR_ENDPOINT, e->edge_id, id);
		}
		for (uint32_t j = 0; j < p->nnode_map; j++)
		{
			LWT_REPAIR_NODE *n = &p->node_map[j];
			if (n->new_node == e->start_node || n->new_node == e->end_node)
				continue;
			const POINT2D *q = getPoint2d_cp(n->geom->point, 0);
			for (uint32_t k = 1; k < pa->npoints; k++)
				if (lwt_pt_on_segment_exact(getPoint2d_cp(pa, k - 1), getPoint2d_cp(pa, k), q))
					return refuse(p,
						      i < fixed ? LWT_REPAIR_FIXED : LWT_REPAIR_NONPLANAR,
						      e->edge_id,
						      n->new_node);
		}
		for (uint32_t j = 0; j < i; j++)
			if (p->edges[j].edge_id == e->edge_id ||
			    lwt_LineHaveNonBoundary2DIntersection(p->edges[j].geom, e->geom))
				return refuse(p,
					      j < fixed ? LWT_REPAIR_FIXED : LWT_REPAIR_NONPLANAR,
					      p->edges[j].edge_id,
					      e->edge_id);
	}
	LWGEOM **parts = lwalloc(sizeof(*parts) * (p->nedge_map + 1));

	for (uint32_t i = 0; i < plan->input->nedges && !p->status; i++)
		certify_edge(plan, &plan->edges[i], parts);

	lwfree(parts);

	return p->status == LWT_REPAIR_OK;
}

static bool
build_plan(RepairPlan *plan)
{
	const LWT_REPAIR_INPUT *in = plan->input;
	LWT_REPAIR_PATCH *p = plan->patch;
	uint32_t limit = plan->limits.max_elements;
	if (!in || !isfinite(plan->tolerance) || plan->tolerance < 0 || (in->nnodes && !in->nodes) ||
	    (in->nedges && !in->edges))
		return refuse(p, LWT_REPAIR_INVALID, 0, 0);
	if (in->nnodes > limit)
		return refuse(p, LWT_REPAIR_LIMIT, in->nodes[limit].node_id, 0);
	if (in->nedges > limit)
		return refuse(p, LWT_REPAIR_LIMIT, in->edges[limit].edge_id, 0);
	/* Without nodes, edge SRIDs are compared with each other and the
	 * missing endpoints are reported as such. */
	if (in->nnodes && in->nodes[0].geom)
		plan->srid = in->nodes[0].geom->srid;
	else if (in->nedges && in->edges[0].geom)
		plan->srid = in->edges[0].geom->srid;
	uint64_t segments = 0;
	for (uint32_t i = 0; i < in->nedges; i++)
	{
		const LWT_ISO_EDGE *src = &in->edges[i];
		if (!src->geom || src->geom->type != LINETYPE || !src->geom->points || src->geom->points->npoints < 2 ||
		    src->edge_id <= 0)
			return refuse(p, LWT_REPAIR_INVALID, src->edge_id, 0);
		segments += src->geom->points->npoints - 1;
		if (segments > limit || segments > plan->limits.max_segment_pairs / (segments + in->nnodes))
			return refuse(p, LWT_REPAIR_LIMIT, src->edge_id, 0);
		if (!valid_geom(plan, (LWGEOM *)src->geom, LINETYPE))
			return refuse(p, LWT_REPAIR_INVALID, src->edge_id, 0);
	}
	/* A source segment contributes at most two contacts per other
	 * segment and one per node. Capacity is bounded even for dense input. */
	uint64_t per_segment = 2 * segments + in->nnodes;
	uint32_t capacity = FP_MIN(limit, in->nnodes + segments * (1 + per_segment));
	p->node_map = lwalloc0(sizeof(*p->node_map) * (capacity + 1));
	if (!prepare_nodes(plan))
		return false;
	if (!in->nedges)
		return true;
	plan->edges = lwalloc0(sizeof(*plan->edges) * (in->nedges + 1));
	for (uint32_t i = 0; i < in->nedges; i++)
		plan->edges[i] = (RepairEdge){
		    .id = in->edges[i].edge_id, .source = &in->edges[i], .fixed = in->fixed && in->fixed[i]};
	qsort(plan->edges, in->nedges, sizeof(*plan->edges), _lwt_compare_elemid);
	for (uint32_t i = 0; i < in->nedges; i++)
	{
		RepairEdge *e = &plan->edges[i];
		if (i && e->id == plan->edges[i - 1].id)
			return refuse(p, LWT_REPAIR_INVALID, e->id, 0);
		if (!prepare_edge(plan, e))
			return false;
	}
	plan->contacts = lwalloc(sizeof(*plan->contacts) * (per_segment + 1));
	p->edges = lwalloc(sizeof(*p->edges) * capacity);
	p->edge_map = lwalloc(sizeof(*p->edge_map) * capacity);
	/* Fixed owners win overlaps even when their IDs are higher. */
	for (uint32_t pass = 0; pass < 2; pass++)
	{
		for (uint32_t i = 0; i < in->nedges; i++)
		{
			RepairEdge *e = &plan->edges[i];
			if (!e->points || e->fixed != (pass == 0))
				continue;
			LW_ON_INTERRUPT(return refuse(p, LWT_REPAIR_LIMIT, e->id, 0));
			if (e->fixed)
			{
				const LWT_ISO_EDGE *src = e->source;
				p->edges[p->nedges++] = (LWT_ISO_EDGE){.edge_id = e->id,
								       .start_node = src->start_node,
								       .end_node = src->end_node,
								       .geom = lwline_clone_deep(src->geom)};
				p->edge_map[p->nedge_map++] =
				    (LWT_REPAIR_EDGE){e->id, e->id, 1, 1, 0, e->points->npoints - 1, 0};
			}
			else if (!split_edge(plan, e))
				return false;
		}
	}
	return check_plan(plan);
}

bool
_lwt_PlanRepairPatch(const LWT_REPAIR_INPUT *input,
		     double tolerance,
		     const LWT_REPAIR_LIMITS *limits,
		     LWT_REPAIR_PATCH *result)
{
	const LWT_REPAIR_LIMITS defaults = {LWT_REPAIR_DEFAULT_MAX_ELEMENTS, UINT64_C(16777216)};
	RepairPlan plan = {
	    .input = input, .patch = result, .limits = limits ? *limits : defaults, .tolerance = tolerance};
	*result = (LWT_REPAIR_PATCH){0};
	plan.limits.max_elements = FP_MIN(defaults.max_elements, plan.limits.max_elements);
	plan.limits.max_segment_pairs = FP_MIN(defaults.max_segment_pairs, plan.limits.max_segment_pairs);
	bool success = build_plan(&plan);
	if (plan.edges)
		lwfree(plan.edges);
	_lwt_NodedEndpointsFree(&plan.index);
	if (plan.contacts)
		lwfree(plan.contacts);
	if (!success)
	{
		LWT_REPAIR_PATCH refusal = {.status = result->status, .id1 = result->id1, .id2 = result->id2};
		_lwt_FreeRepairPatch(result);
		*result = refusal;
	}
	return success;
}

/* Rebuild the canonical walk as well as checking its geometry. Set
 * coverage and endpoint checks alone cannot detect a reversed loop. */
bool
_lwt_CheckRepairPatch(const LWT_REPAIR_INPUT *input, const LWT_REPAIR_PATCH *p, double tolerance)
{
	LWT_REPAIR_PATCH expected;
	if (!p || p->status || p->id1 || p->id2 || (p->nnode_map && !p->node_map) || (p->nedges && !p->edges) ||
	    (p->nedge_map && !p->edge_map) || !_lwt_PlanRepairPatch(input, tolerance, NULL, &expected))
		return false;
	bool valid =
	    p->nnode_map == expected.nnode_map && p->nedges == expected.nedges && p->nedge_map == expected.nedge_map;
	for (uint32_t i = 0; valid && i < p->nnode_map; i++)
	{
		const LWT_REPAIR_NODE *a = &p->node_map[i], *b = &expected.node_map[i];
		valid = a->old_node == b->old_node && a->new_node == b->new_node && a->geom &&
			a->geom->type == POINTTYPE && a->geom->point && a->geom->srid == b->geom->srid &&
			lwgeom_same(lwpoint_as_lwgeom(a->geom), lwpoint_as_lwgeom(b->geom));
	}
	for (uint32_t i = 0; valid && i < p->nedges; i++)
	{
		const LWT_ISO_EDGE *a = &p->edges[i], *b = &expected.edges[i];
		valid = a->edge_id == b->edge_id && a->start_node == b->start_node && a->end_node == b->end_node &&
			a->geom && a->geom->type == LINETYPE && a->geom->points && a->geom->srid == b->geom->srid &&
			lwgeom_same(lwline_as_lwgeom(a->geom), lwline_as_lwgeom(b->geom));
	}
	for (uint32_t i = 0; valid && i < p->nedge_map; i++)
	{
		const LWT_REPAIR_EDGE *a = &p->edge_map[i], *b = &expected.edge_map[i];
		valid = a->old_edge == b->old_edge && a->new_edge_slot == b->new_edge_slot &&
			a->ordinal == b->ordinal && a->direction == b->direction &&
			a->source_start == b->source_start && a->source_end == b->source_end &&
			a->displacement == b->displacement;
	}
	_lwt_FreeRepairPatch(&expected);
	return valid;
}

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
 * Copyright 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 **********************************************************************/

/**
 * @file COLLADA 1.4.1 output routines.
 *
 **********************************************************************/

#include "liblwgeom_internal.h"
#include "stringbuffer.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define COLLADA_NS "http://www.collada.org/2005/11/COLLADASchema"
#define COLLADA_VERSION "1.4.1"

typedef enum {
	COLLADA_PRIM_POINTS = 0,
	COLLADA_PRIM_LINES,
	COLLADA_PRIM_TRIANGLES,
	COLLADA_PRIM_POLYLIST
} ColladaPrimKind;

typedef struct {
	double *coords;
	uint32_t nverts;
	uint32_t maxverts;
	uint32_t *indices;
	uint32_t nindices;
	uint32_t maxindices;
	uint32_t *vcounts;
	uint32_t nvcounts;
	uint32_t maxvcounts;
	ColladaPrimKind kind;
	uint32_t prim_count;
} ColladaMesh;

typedef struct {
	const LWGEOM **geoms;
	uint32_t count;
	uint32_t capacity;
	LWGEOM **owned;
	uint32_t nowned;
	uint32_t maxowned;
} ColladaGeomList;

static void
collada_mesh_init(ColladaMesh *mesh, ColladaPrimKind kind)
{
	memset(mesh, 0, sizeof(*mesh));
	mesh->kind = kind;
}

static void
collada_mesh_free(ColladaMesh *mesh)
{
	if (mesh->coords)
		lwfree(mesh->coords);
	if (mesh->indices)
		lwfree(mesh->indices);
	if (mesh->vcounts)
		lwfree(mesh->vcounts);
	memset(mesh, 0, sizeof(*mesh));
}

static bool
collada_mesh_reserve_verts(ColladaMesh *mesh, uint32_t add)
{
	size_t needed;
	size_t bytes;

	if (add > UINT32_MAX - mesh->nverts)
		return false;
	needed = (size_t)mesh->nverts + add;
	if (needed <= mesh->maxverts)
		return true;

	size_t cap = mesh->maxverts ? mesh->maxverts : 16;
	while (cap < needed)
	{
		if (cap > UINT32_MAX / 2)
		{
			cap = needed;
			break;
		}
		cap *= 2;
	}
	if (!lw_size_mul(cap, 3 * sizeof(double), &bytes) || bytes > LW_MAX_ALLOC_SIZE)
	{
		lwerror_func("lwgeom_to_collada", "vertex buffer exceeds maximum allocation size");
		return false;
	}
	mesh->coords = mesh->coords ? lwrealloc(mesh->coords, bytes) : lwalloc(bytes);
	mesh->maxverts = (uint32_t)cap;
	return true;
}

static bool
collada_mesh_push_vert(ColladaMesh *mesh, double x, double y, double z, uint32_t *out_idx)
{
	if (!isfinite(x) || !isfinite(y) || !isfinite(z))
	{
		lwerror_func("lwgeom_to_collada", "non-finite coordinate encountered");
		return false;
	}
	if (!collada_mesh_reserve_verts(mesh, 1))
		return false;
	if (x == 0.0)
		x = 0.0;
	if (y == 0.0)
		y = 0.0;
	if (z == 0.0)
		z = 0.0;
	size_t off = (size_t)mesh->nverts * 3;
	mesh->coords[off] = x;
	mesh->coords[off + 1] = y;
	mesh->coords[off + 2] = z;
	if (out_idx)
		*out_idx = mesh->nverts;
	mesh->nverts++;
	return true;
}

static bool
collada_mesh_push_pt(ColladaMesh *mesh, const POINTARRAY *pa, uint32_t i, bool hasz, uint32_t *out_idx)
{
	if (hasz)
	{
		POINT4D pt;
		getPoint4d_p(pa, i, &pt);
		return collada_mesh_push_vert(mesh, pt.x, pt.y, pt.z, out_idx);
	}
	else
	{
		POINT2D pt;
		getPoint2d_p(pa, i, &pt);
		return collada_mesh_push_vert(mesh, pt.x, pt.y, 0.0, out_idx);
	}
}

static bool
collada_mesh_push_index(ColladaMesh *mesh, uint32_t idx)
{
	size_t needed;
	size_t bytes;

	if (mesh->nindices == UINT32_MAX)
		return false;
	needed = (size_t)mesh->nindices + 1;
	if (needed > mesh->maxindices)
	{
		size_t cap = mesh->maxindices ? mesh->maxindices : 32;
		while (cap < needed)
			cap = cap > UINT32_MAX / 2 ? needed : cap * 2;
		if (!lw_size_mul(cap, sizeof(uint32_t), &bytes) || bytes > LW_MAX_ALLOC_SIZE)
		{
			lwerror_func("lwgeom_to_collada", "index buffer exceeds maximum allocation size");
			return false;
		}
		mesh->indices = mesh->indices ? lwrealloc(mesh->indices, bytes) : lwalloc(bytes);
		mesh->maxindices = (uint32_t)cap;
	}
	mesh->indices[mesh->nindices++] = idx;
	return true;
}

static bool
collada_mesh_push_vcount(ColladaMesh *mesh, uint32_t vc)
{
	size_t needed;
	size_t bytes;

	if (mesh->nvcounts == UINT32_MAX)
		return false;
	needed = (size_t)mesh->nvcounts + 1;
	if (needed > mesh->maxvcounts)
	{
		size_t cap = mesh->maxvcounts ? mesh->maxvcounts : 16;
		while (cap < needed)
			cap = cap > UINT32_MAX / 2 ? needed : cap * 2;
		if (!lw_size_mul(cap, sizeof(uint32_t), &bytes) || bytes > LW_MAX_ALLOC_SIZE)
		{
			lwerror_func("lwgeom_to_collada", "vcount buffer exceeds maximum allocation size");
			return false;
		}
		mesh->vcounts = mesh->vcounts ? lwrealloc(mesh->vcounts, bytes) : lwalloc(bytes);
		mesh->maxvcounts = (uint32_t)cap;
	}
	mesh->vcounts[mesh->nvcounts++] = vc;
	return true;
}

static bool
collada_mesh_push_triangle(ColladaMesh *mesh, uint32_t a, uint32_t b, uint32_t c)
{
	if (!collada_mesh_push_index(mesh, a) ||
	    !collada_mesh_push_index(mesh, b) ||
	    !collada_mesh_push_index(mesh, c))
		return false;
	if (mesh->kind == COLLADA_PRIM_POLYLIST)
	{
		if (!collada_mesh_push_vcount(mesh, 3))
			return false;
	}
	mesh->prim_count++;
	return true;
}

/*
 * 2D ear-clipping with hole bridging in the polygon's local Newell plane.
 * Emits triangles referencing the original 3D vertex indices so Z values
 * remain exact without reprojection distortion.
 */
typedef struct {
	double u;
	double v;
	uint32_t vidx;
	uint32_t prev;
	uint32_t next;
	bool active;
} EarNode;

typedef struct {
	uint32_t start;
	uint32_t len;
	double max_u;
	uint32_t max_pos;
} HoleSpan;

static double
collada_orient2d(const EarNode *a, const EarNode *b, const EarNode *c)
{
	return (b->u - a->u) * (c->v - a->v) - (b->v - a->v) * (c->u - a->u);
}

static double
collada_ring_area2d(const EarNode *nodes, uint32_t len)
{
	double sum = 0.0;
	for (uint32_t i = 0; i < len; i++)
	{
		uint32_t j = (i + 1) % len;
		sum += nodes[i].u * nodes[j].v - nodes[j].u * nodes[i].v;
	}
	return 0.5 * sum;
}

static bool
collada_point_in_triangle_or_edge(const EarNode *p, const EarNode *a, const EarNode *b, const EarNode *c)
{
	return collada_orient2d(a, b, p) >= 0.0 &&
	       collada_orient2d(b, c, p) >= 0.0 &&
	       collada_orient2d(c, a, p) >= 0.0;
}

static bool
collada_ear_coincident(const EarNode *p, const EarNode *q)
{
	return p->u == q->u && p->v == q->v;
}

static int
collada_cmp_hole_desc(const void *pa, const void *pb)
{
	const HoleSpan *a = (const HoleSpan *)pa;
	const HoleSpan *b = (const HoleSpan *)pb;
	if (a->max_u > b->max_u)
		return -1;
	if (a->max_u < b->max_u)
		return 1;
	return 0;
}

static void
collada_reverse_nodes(EarNode *nodes, uint32_t len)
{
	for (uint32_t i = 0; i < len / 2; i++)
	{
		EarNode tmp = nodes[i];
		nodes[i] = nodes[len - 1 - i];
		nodes[len - 1 - i] = tmp;
	}
}

typedef struct {
	EarNode *nodes;
	HoleSpan *holes;
	uint32_t *ring_order;
} ColladaEarState;

static void
collada_ear_state_free(ColladaEarState *state)
{
	lwfree(state->nodes);
	lwfree(state->holes);
	lwfree(state->ring_order);
}

static bool
collada_triangulate_poly_with_holes_work(ColladaMesh *mesh,
					 const LWPOLY *poly,
					 bool hasz,
					 uint32_t outer_len,
					 ColladaEarState *state)
{
	uint32_t nrings = poly->nrings;
	const POINTARRAY *outer_pa = poly->rings[0];
	double ox = 0.0, oy = 0.0, oz = 0.0;
	double nx = 0.0, ny = 0.0, nz = 0.0, nlen;
	double ux, uy, uz, vx, vy, vz;
	EarNode *nodes = state->nodes;
	HoleSpan *holes = state->holes;
	uint32_t *ring_order = state->ring_order;
	uint32_t n_nodes = 0;

	/* Emit outer vertices first and compute Newell normal in local coordinates. */
	uint32_t outer_base = mesh->nverts;
	for (uint32_t i = 0; i < outer_len; i++)
	{
		uint32_t idx;
		if (!collada_mesh_push_pt(mesh, outer_pa, i, hasz, &idx))
			return false;
	}
	ox = mesh->coords[(size_t)outer_base * 3];
	oy = mesh->coords[(size_t)outer_base * 3 + 1];
	oz = mesh->coords[(size_t)outer_base * 3 + 2];

	for (uint32_t i = 0; i < outer_len; i++)
	{
		uint32_t j = (i + 1) % outer_len;
		const double *pi = &mesh->coords[(size_t)(outer_base + i) * 3];
		const double *pj = &mesh->coords[(size_t)(outer_base + j) * 3];
		double xi = pi[0] - ox, yi = pi[1] - oy, zi = pi[2] - oz;
		double xj = pj[0] - ox, yj = pj[1] - oy, zj = pj[2] - oz;
		nx += (yi - yj) * (zi + zj);
		ny += (zi - zj) * (xi + xj);
		nz += (xi - xj) * (yi + yj);
	}

	nlen = sqrt(nx * nx + ny * ny + nz * nz);
	if (nlen == 0.0)
	{
		nx = 0.0;
		ny = 0.0;
		nz = 1.0;
	}
	else
	{
		nx /= nlen;
		ny /= nlen;
		nz /= nlen;
	}

	/* Keep exact XY axes when flat in Z so bridge tests suffer zero rotation error. */
	if (fabs(nx) < 1e-12 && fabs(ny) < 1e-12)
	{
		ux = 1.0;
		uy = 0.0;
		uz = 0.0;
		vx = 0.0;
		vy = nz >= 0.0 ? 1.0 : -1.0;
		vz = 0.0;
	}
	else
	{
		double hx = fabs(nx) < 0.9 ? 1.0 : 0.0;
		double hy = fabs(nx) < 0.9 ? 0.0 : 1.0;
		double hz = 0.0;
		/* u = normalize(H x N) */
		ux = hy * nz - hz * ny;
		uy = hz * nx - hx * nz;
		uz = hx * ny - hy * nx;
		double ulen = sqrt(ux * ux + uy * uy + uz * uz);
		ux /= ulen;
		uy /= ulen;
		uz /= ulen;
		/* v = N x u */
		vx = ny * uz - nz * uy;
		vy = nz * ux - nx * uz;
		vz = nx * uy - ny * ux;
	}

	for (uint32_t i = 0; i < outer_len; i++)
	{
		const double *p = &mesh->coords[(size_t)(outer_base + i) * 3];
		double dx = p[0] - ox, dy = p[1] - oy, dz = p[2] - oz;
		nodes[i].u = dx * ux + dy * uy + dz * uz;
		nodes[i].v = dx * vx + dy * vy + dz * vz;
		nodes[i].vidx = outer_base + i;
		nodes[i].active = true;
	}
	if (collada_ring_area2d(nodes, outer_len) < 0.0)
		collada_reverse_nodes(nodes, outer_len);
	n_nodes = outer_len;

	uint32_t hcount = 0;
	for (uint32_t r = 1; r < nrings; r++)
	{
		const POINTARRAY *hpa = poly->rings[r];
		uint32_t hlen;
		uint32_t hbase;

		if (!hpa || hpa->npoints < 4)
			continue;
		hlen = hpa->npoints - 1;
		hbase = mesh->nverts;
		for (uint32_t i = 0; i < hlen; i++)
		{
			uint32_t idx;
			if (!collada_mesh_push_pt(mesh, hpa, i, hasz, &idx))
				return false;
		}

		EarNode *hnodes = &nodes[n_nodes];
		for (uint32_t i = 0; i < hlen; i++)
		{
			const double *p = &mesh->coords[(size_t)(hbase + i) * 3];
			double dx = p[0] - ox, dy = p[1] - oy, dz = p[2] - oz;
			hnodes[i].u = dx * ux + dy * uy + dz * uz;
			hnodes[i].v = dx * vx + dy * vy + dz * vz;
			hnodes[i].vidx = hbase + i;
			hnodes[i].active = true;
		}
		if (collada_ring_area2d(hnodes, hlen) > 0.0)
			collada_reverse_nodes(hnodes, hlen);

		uint32_t max_pos = 0;
		for (uint32_t i = 1; i < hlen; i++)
		{
			if (hnodes[i].u > hnodes[max_pos].u ||
			    (hnodes[i].u == hnodes[max_pos].u && hnodes[i].v > hnodes[max_pos].v))
				max_pos = i;
		}

		holes[hcount].start = n_nodes;
		holes[hcount].len = hlen;
		holes[hcount].max_u = hnodes[max_pos].u;
		holes[hcount].max_pos = max_pos;
		hcount++;
		n_nodes += hlen;
	}

	qsort(holes, hcount, sizeof(HoleSpan), collada_cmp_hole_desc);

	/* Maintain current merged polygon as index list in ring_order[0..ring_len-1]. */
	uint32_t ring_len = outer_len;
	for (uint32_t i = 0; i < outer_len; i++)
		ring_order[i] = i;

	for (uint32_t h = 0; h < hcount; h++)
	{
		uint32_t m_node = holes[h].start + holes[h].max_pos;
		const EarNode *m = &nodes[m_node];
		double best_u = INFINITY;
		uint32_t best_edge_a = UINT32_MAX;
		uint32_t best_edge_b = UINT32_MAX;
		bool exact_vertex = false;

		LW_ON_INTERRUPT(return false);

		for (uint32_t i = 0; i < ring_len; i++)
		{
			uint32_t j = (i + 1) % ring_len;
			const EarNode *a = &nodes[ring_order[i]];
			const EarNode *b = &nodes[ring_order[j]];

			if (a->v == b->v)
			{
				if (a->v == m->v)
				{
					double cand_u = fmin(a->u, b->u);
					if (cand_u >= m->u && cand_u < best_u)
					{
						best_u = cand_u;
						best_edge_a = (a->u <= b->u) ? i : j;
						best_edge_b = best_edge_a;
						exact_vertex = true;
					}
				}
				continue;
			}

			if ((a->v <= m->v && b->v >= m->v) || (b->v <= m->v && a->v >= m->v))
			{
				double t = (m->v - a->v) / (b->v - a->v);
				double u_int = a->u + t * (b->u - a->u);
				if (u_int >= m->u - 1e-12 && u_int < best_u)
				{
					best_u = u_int;
					best_edge_a = i;
					best_edge_b = j;
					exact_vertex = (u_int == a->u && m->v == a->v) ||
						       (u_int == b->u && m->v == b->v);
					if (exact_vertex)
					{
						if (fabs(u_int - a->u) <= fabs(u_int - b->u) && a->v == m->v)
							best_edge_b = i;
						else if (b->v == m->v)
							best_edge_a = j;
						else
							exact_vertex = false;
					}
				}
			}
		}

		uint32_t bridge_pos = 0;
		if (best_edge_a == UINT32_MAX)
		{
			/* Fallback: nearest outer vertex to M. */
			double best_d2 = INFINITY;
			for (uint32_t i = 0; i < ring_len; i++)
			{
				const EarNode *p = &nodes[ring_order[i]];
				double du = p->u - m->u, dv = p->v - m->v;
				double d2 = du * du + dv * dv;
				if (d2 < best_d2)
				{
					best_d2 = d2;
					bridge_pos = i;
				}
			}
		}
		else if (exact_vertex)
		{
			bridge_pos = best_edge_a;
		}
		else
		{
			const EarNode *ea = &nodes[ring_order[best_edge_a]];
			const EarNode *eb = &nodes[ring_order[best_edge_b]];
			bridge_pos = (ea->u >= eb->u) ? best_edge_a : best_edge_b;
			EarNode p_node = nodes[ring_order[bridge_pos]];
			EarNode i_node = {.u = best_u, .v = m->v};

			/* Ensure triangle (M, I, P) is oriented consistently for containment test. */
			bool ccw = collada_orient2d(m, &i_node, &p_node) >= 0.0;
			double min_tan = INFINITY;
			double min_d2 = INFINITY;

			for (uint32_t i = 0; i < ring_len; i++)
			{
				if (i == best_edge_a || i == best_edge_b)
					continue;
				uint32_t iprev = (i + ring_len - 1) % ring_len;
				uint32_t inext = (i + 1) % ring_len;
				const EarNode *rnode = &nodes[ring_order[i]];
				const EarNode *rprev = &nodes[ring_order[iprev]];
				const EarNode *rnext = &nodes[ring_order[inext]];

				/* Only consider reflex vertices of the outer polygon. */
				if (collada_orient2d(rprev, rnode, rnext) > 0.0)
					continue;

				bool inside = ccw ? collada_point_in_triangle_or_edge(rnode, m, &i_node, &p_node)
						  : collada_point_in_triangle_or_edge(rnode, m, &p_node, &i_node);
				if (!inside)
					continue;

				double du = rnode->u - m->u;
				double dv = fabs(rnode->v - m->v);
				if (du < -1e-12)
					continue;
				double tan_val = du > 0.0 ? dv / du : INFINITY;
				double d2 = du * du + dv * dv;
				if (tan_val < min_tan || (tan_val == min_tan && d2 < min_d2))
				{
					min_tan = tan_val;
					min_d2 = d2;
					bridge_pos = i;
				}
			}
		}

		/* Duplicate bridge endpoints V and M so ear-clipping stays on a simple ring. */
		uint32_t v_dup = n_nodes++;
		uint32_t m_dup = n_nodes++;
		nodes[v_dup] = nodes[ring_order[bridge_pos]];
		nodes[m_dup] = nodes[m_node];

		uint32_t hlen = holes[h].len;
		uint32_t insert_count = hlen + 2;
		memmove(&ring_order[bridge_pos + 1 + insert_count],
			&ring_order[bridge_pos + 1],
			sizeof(uint32_t) * (ring_len - bridge_pos - 1));

		uint32_t write_pos = bridge_pos + 1;
		for (uint32_t k = 0; k < hlen; k++)
			ring_order[write_pos++] = holes[h].start + ((holes[h].max_pos + k) % hlen);
		ring_order[write_pos++] = m_dup;
		ring_order[write_pos++] = v_dup;
		ring_len += insert_count;
	}

	/* Link the merged ring into a doubly-linked list for ear clipping. */
	for (uint32_t i = 0; i < ring_len; i++)
	{
		uint32_t cur = ring_order[i];
		uint32_t prv = ring_order[(i + ring_len - 1) % ring_len];
		uint32_t nxt = ring_order[(i + 1) % ring_len];
		nodes[cur].prev = prv;
		nodes[cur].next = nxt;
		nodes[cur].active = true;
	}

	uint32_t cur = ring_order[0];
	uint32_t remaining = ring_len;
	bool strict_pass = true;
	uint32_t stop_node = cur;

	while (remaining > 3)
	{
		LW_ON_INTERRUPT(return false);

		uint32_t a = nodes[cur].prev;
		uint32_t c = nodes[cur].next;
		double area2 = collada_orient2d(&nodes[a], &nodes[cur], &nodes[c]);
		bool is_ear = false;

		if (strict_pass ? (area2 > 0.0) : (area2 >= 0.0))
		{
			is_ear = true;
			if (area2 > 0.0)
			{
				for (uint32_t p = nodes[c].next; p != a; p = nodes[p].next)
				{
					if (collada_ear_coincident(&nodes[p], &nodes[a]) ||
					    collada_ear_coincident(&nodes[p], &nodes[cur]) ||
					    collada_ear_coincident(&nodes[p], &nodes[c]))
						continue;
					if (collada_point_in_triangle_or_edge(&nodes[p], &nodes[a], &nodes[cur], &nodes[c]))
					{
						is_ear = false;
						break;
					}
				}
			}
		}

		if (is_ear)
		{
			if (area2 > 0.0)
			{
				if (!collada_mesh_push_triangle(mesh, nodes[a].vidx, nodes[cur].vidx, nodes[c].vidx))
					return false;
			}
			nodes[a].next = c;
			nodes[c].prev = a;
			nodes[cur].active = false;
			remaining--;
			cur = c;
			stop_node = c;
			strict_pass = true;
			continue;
		}

		cur = nodes[cur].next;
		if (cur == stop_node)
		{
			if (strict_pass)
				strict_pass = false;
			else
				break;
		}
	}

	if (remaining == 3)
	{
		uint32_t a = nodes[cur].prev;
		uint32_t c = nodes[cur].next;
		if (collada_orient2d(&nodes[a], &nodes[cur], &nodes[c]) > 0.0)
			return collada_mesh_push_triangle(mesh, nodes[a].vidx, nodes[cur].vidx, nodes[c].vidx);
		return true;
	}
	if (remaining > 3)
	{
		/* Degenerate self-intersecting fallback: emit remaining cycle as a polylist face. */
		uint32_t p = cur;
		uint32_t count = 0;
		do
		{
			if (!collada_mesh_push_index(mesh, nodes[p].vidx))
				return false;
			count++;
			p = nodes[p].next;
		} while (p != cur && count < remaining);
		if (!collada_mesh_push_vcount(mesh, count))
			return false;
		mesh->prim_count++;
	}
	return true;
}

static bool
collada_triangulate_poly_with_holes(ColladaMesh *mesh, const LWPOLY *poly, bool hasz)
{
	uint32_t nrings = poly->nrings;
	uint32_t valid_holes = 0;
	uint32_t total_pts = 0;
	uint32_t outer_len;
	const POINTARRAY *outer_pa;
	uint32_t cap_nodes = 0;
	ColladaEarState state = {0};
	bool ok;

	outer_pa = poly->rings[0];
	if (!outer_pa || outer_pa->npoints < 4)
		return true;
	outer_len = outer_pa->npoints - 1;

	for (uint32_t r = 1; r < nrings; r++)
	{
		if (poly->rings[r] && poly->rings[r]->npoints >= 4)
			valid_holes++;
	}

	/* Single valid ring requires no triangulation. */
	if (valid_holes == 0)
	{
		for (uint32_t i = 0; i < outer_len; i++)
		{
			uint32_t idx;
			if (!collada_mesh_push_pt(mesh, outer_pa, i, hasz, &idx) || !collada_mesh_push_index(mesh, idx))
				return false;
		}
		if (!collada_mesh_push_vcount(mesh, outer_len))
			return false;
		mesh->prim_count++;
		return true;
	}

	total_pts = outer_len;
	for (uint32_t r = 1; r < nrings; r++)
	{
		if (poly->rings[r] && poly->rings[r]->npoints >= 4)
		{
			uint32_t hl = poly->rings[r]->npoints - 1;
			if (hl > UINT32_MAX - total_pts)
				return false;
			total_pts += hl;
		}
	}

	/* Worst-case bridge adds 2 duplicated nodes per hole. */
	if (valid_holes > (UINT32_MAX - total_pts) / 2)
		return false;
	cap_nodes = total_pts + 2 * valid_holes;
	state.nodes = lwalloc(sizeof(EarNode) * cap_nodes);
	state.holes = lwalloc(sizeof(HoleSpan) * valid_holes);
	state.ring_order = lwalloc(sizeof(uint32_t) * cap_nodes);

	ok = collada_triangulate_poly_with_holes_work(mesh, poly, hasz, outer_len, &state);
	collada_ear_state_free(&state);
	return ok;
}

static bool
collada_build_point(ColladaMesh *mesh, const LWPOINT *pt)
{
	if (lwgeom_is_empty((const LWGEOM *)pt))
		return true;
	return collada_mesh_push_pt(mesh, pt->point, 0, FLAGS_GET_Z(pt->flags), NULL);
}

static bool
collada_build_mpoint(ColladaMesh *mesh, const LWMPOINT *mpt)
{
	bool hasz = FLAGS_GET_Z(mpt->flags);
	for (uint32_t i = 0; i < mpt->ngeoms; i++)
	{
		const LWPOINT *pt = mpt->geoms[i];
		if (!pt || lwgeom_is_empty((const LWGEOM *)pt))
			continue;
		if (!collada_mesh_push_pt(mesh, pt->point, 0, hasz || FLAGS_GET_Z(pt->flags), NULL))
			return false;
	}
	return true;
}

static bool
collada_build_line(ColladaMesh *mesh, const LWLINE *line)
{
	const POINTARRAY *pa = line->points;
	bool hasz = FLAGS_GET_Z(line->flags);
	uint32_t base;

	if (!pa || pa->npoints < 2)
		return true;
	base = mesh->nverts;
	for (uint32_t i = 0; i < pa->npoints; i++)
	{
		if (!collada_mesh_push_pt(mesh, pa, i, hasz, NULL))
			return false;
	}
	for (uint32_t i = 0; i < pa->npoints - 1; i++)
	{
		if (!collada_mesh_push_index(mesh, base + i) ||
		    !collada_mesh_push_index(mesh, base + i + 1))
			return false;
		mesh->prim_count++;
	}
	return true;
}

static bool
collada_build_mline(ColladaMesh *mesh, const LWMLINE *mline)
{
	for (uint32_t i = 0; i < mline->ngeoms; i++)
	{
		if (!collada_build_line(mesh, mline->geoms[i]))
			return false;
	}
	return true;
}

static bool
collada_build_triangle(ColladaMesh *mesh, const LWTRIANGLE *tri)
{
	bool hasz = FLAGS_GET_Z(tri->flags);
	uint32_t i0, i1, i2;

	if (!tri->points || tri->points->npoints < 3)
		return true;
	if (!collada_mesh_push_pt(mesh, tri->points, 0, hasz, &i0) ||
	    !collada_mesh_push_pt(mesh, tri->points, 1, hasz, &i1) ||
	    !collada_mesh_push_pt(mesh, tri->points, 2, hasz, &i2))
		return false;
	return collada_mesh_push_triangle(mesh, i0, i1, i2);
}

static bool
collada_build_tin(ColladaMesh *mesh, const LWTIN *tin)
{
	for (uint32_t i = 0; i < tin->ngeoms; i++)
	{
		if (!collada_build_triangle(mesh, tin->geoms[i]))
			return false;
	}
	return true;
}

static bool
collada_build_poly(ColladaMesh *mesh, const LWPOLY *poly)
{
	if (!poly || poly->nrings == 0)
		return true;
	return collada_triangulate_poly_with_holes(mesh, poly, FLAGS_GET_Z(poly->flags));
}

static bool
collada_build_mesh(const LWGEOM *geom, ColladaMesh *mesh)
{
	switch (geom->type)
	{
	case POINTTYPE:
		collada_mesh_init(mesh, COLLADA_PRIM_POINTS);
		return collada_build_point(mesh, (const LWPOINT *)geom);
	case MULTIPOINTTYPE:
		collada_mesh_init(mesh, COLLADA_PRIM_POINTS);
		return collada_build_mpoint(mesh, (const LWMPOINT *)geom);
	case LINETYPE:
		collada_mesh_init(mesh, COLLADA_PRIM_LINES);
		return collada_build_line(mesh, (const LWLINE *)geom);
	case MULTILINETYPE:
		collada_mesh_init(mesh, COLLADA_PRIM_LINES);
		return collada_build_mline(mesh, (const LWMLINE *)geom);
	case TRIANGLETYPE:
		collada_mesh_init(mesh, COLLADA_PRIM_TRIANGLES);
		return collada_build_triangle(mesh, (const LWTRIANGLE *)geom);
	case TINTYPE:
		collada_mesh_init(mesh, COLLADA_PRIM_TRIANGLES);
		return collada_build_tin(mesh, (const LWTIN *)geom);
	case POLYGONTYPE:
		collada_mesh_init(mesh, COLLADA_PRIM_POLYLIST);
		return collada_build_poly(mesh, (const LWPOLY *)geom);
	case MULTIPOLYGONTYPE: {
		const LWMPOLY *mpoly = (const LWMPOLY *)geom;
		collada_mesh_init(mesh, COLLADA_PRIM_POLYLIST);
		for (uint32_t i = 0; i < mpoly->ngeoms; i++)
		{
			if (!collada_build_poly(mesh, mpoly->geoms[i]))
				return false;
		}
		return true;
	}
	case POLYHEDRALSURFACETYPE: {
		const LWPSURFACE *psur = (const LWPSURFACE *)geom;
		collada_mesh_init(mesh, COLLADA_PRIM_POLYLIST);
		for (uint32_t i = 0; i < psur->ngeoms; i++)
		{
			if (!collada_build_poly(mesh, psur->geoms[i]))
				return false;
		}
		return true;
	}
	default:
		lwerror_func("lwgeom_to_collada", "'%s' geometry type not supported", lwtype_name(geom->type));
		return false;
	}
}

static bool
collada_geom_list_push(ColladaGeomList *list, const LWGEOM *geom, bool take_ownership)
{
	if (take_ownership)
	{
		if (list->nowned == list->maxowned)
		{
			uint32_t cap = list->maxowned ? list->maxowned * 2 : 8;
			list->owned = list->owned ? lwrealloc(list->owned, sizeof(LWGEOM *) * cap)
						  : lwalloc(sizeof(LWGEOM *) * cap);
			list->maxowned = cap;
		}
		list->owned[list->nowned++] = (LWGEOM *)geom;
	}

	if (list->count == list->capacity)
	{
		uint32_t cap = list->capacity ? list->capacity * 2 : 8;
		list->geoms = list->geoms ? lwrealloc(list->geoms, sizeof(const LWGEOM *) * cap)
					  : lwalloc(sizeof(const LWGEOM *) * cap);
		list->capacity = cap;
	}
	list->geoms[list->count++] = geom;
	return true;
}

static bool
collada_collect_geoms(const LWGEOM *geom, ColladaGeomList *list)
{
	if (!geom)
		return false;

	switch (geom->type)
	{
	case COLLECTIONTYPE: {
		const LWCOLLECTION *col = (const LWCOLLECTION *)geom;
		for (uint32_t i = 0; i < col->ngeoms; i++)
		{
			if (!collada_collect_geoms(col->geoms[i], list))
				return false;
		}
		return true;
	}
	case CIRCSTRINGTYPE:
	case COMPOUNDTYPE:
	case CURVEPOLYTYPE:
	case MULTICURVETYPE:
	case MULTISURFACETYPE:
	case NURBSCURVETYPE: {
		if (lwgeom_is_empty(geom))
			return true;
		LWGEOM *linear = lwgeom_stroke(geom, 32);
		if (!linear)
			return false;
		if (!collada_geom_list_push(list, linear, true))
		{
			lwgeom_free(linear);
			return false;
		}
		return true;
	}
	case POINTTYPE:
	case MULTIPOINTTYPE:
	case LINETYPE:
	case MULTILINETYPE:
	case POLYGONTYPE:
	case MULTIPOLYGONTYPE:
	case TRIANGLETYPE:
	case TINTYPE:
	case POLYHEDRALSURFACETYPE:
		if (lwgeom_is_empty(geom))
			return true;
		return collada_geom_list_push(list, geom, false);
	default:
		lwerror_func("lwgeom_to_collada", "'%s' geometry type not supported", lwtype_name(geom->type));
		return false;
	}
}

static bool
collada_write_mesh_sb(stringbuffer_t *sb, uint32_t geom_id, const ColladaMesh *mesh, int precision)
{
	char numbuf[OUT_DOUBLE_BUFFER_SIZE];
	size_t nfloats = (size_t)mesh->nverts * 3;

	stringbuffer_aprintf(sb, "<geometry id=\"geom%u\" name=\"geom%u\"><mesh>", geom_id, geom_id);
	stringbuffer_aprintf(sb,
			     "<source id=\"geom%u-positions\"><float_array id=\"geom%u-positions-array\" count=\"%zu\">",
			     geom_id,
			     geom_id,
			     nfloats);

	for (size_t i = 0; i < nfloats && sb->success; i++)
	{
		if (i > 0)
			stringbuffer_append_char(sb, ' ');
		int len = lwprint_double(mesh->coords[i], precision, numbuf);
		stringbuffer_append_len(sb, numbuf, (size_t)len);
	}

	stringbuffer_aprintf(
	    sb,
	    "</float_array><technique_common>"
	    "<accessor source=\"#geom%u-positions-array\" count=\"%u\" stride=\"3\">"
	    "<param name=\"X\" type=\"float\"/><param name=\"Y\" type=\"float\"/><param name=\"Z\" type=\"float\"/>"
	    "</accessor></technique_common></source>"
	    "<vertices id=\"geom%u-vertices\"><input semantic=\"POSITION\" source=\"#geom%u-positions\"/></vertices>",
	    geom_id,
	    mesh->nverts,
	    geom_id,
	    geom_id);

	if (mesh->kind == COLLADA_PRIM_LINES)
	{
		stringbuffer_aprintf(
		    sb,
		    "<lines count=\"%u\"><input semantic=\"VERTEX\" source=\"#geom%u-vertices\" offset=\"0\"/><p>",
		    mesh->prim_count,
		    geom_id);
		for (uint32_t i = 0; i < mesh->nindices && sb->success; i++)
		{
			if (i > 0)
				stringbuffer_append_char(sb, ' ');
			stringbuffer_aprintf(sb, "%u", mesh->indices[i]);
		}
		stringbuffer_append(sb, "</p></lines>");
	}
	else if (mesh->kind == COLLADA_PRIM_TRIANGLES)
	{
		stringbuffer_aprintf(
		    sb,
		    "<triangles count=\"%u\"><input semantic=\"VERTEX\" source=\"#geom%u-vertices\" offset=\"0\"/><p>",
		    mesh->prim_count,
		    geom_id);
		for (uint32_t i = 0; i < mesh->nindices && sb->success; i++)
		{
			if (i > 0)
				stringbuffer_append_char(sb, ' ');
			stringbuffer_aprintf(sb, "%u", mesh->indices[i]);
		}
		stringbuffer_append(sb, "</p></triangles>");
	}
	else if (mesh->kind == COLLADA_PRIM_POLYLIST)
	{
		stringbuffer_aprintf(
		    sb,
		    "<polylist count=\"%u\"><input semantic=\"VERTEX\" source=\"#geom%u-vertices\" offset=\"0\"/><vcount>",
		    mesh->prim_count,
		    geom_id);
		for (uint32_t i = 0; i < mesh->nvcounts && sb->success; i++)
		{
			if (i > 0)
				stringbuffer_append_char(sb, ' ');
			stringbuffer_aprintf(sb, "%u", mesh->vcounts[i]);
		}
		stringbuffer_append(sb, "</vcount><p>");
		for (uint32_t i = 0; i < mesh->nindices && sb->success; i++)
		{
			if (i > 0)
				stringbuffer_append_char(sb, ' ');
			stringbuffer_aprintf(sb, "%u", mesh->indices[i]);
		}
		stringbuffer_append(sb, "</p></polylist>");
	}

	stringbuffer_append(sb, "</mesh></geometry>");
	return sb->success;
}

typedef struct {
	ColladaGeomList list;
	ColladaMesh *meshes;
	uint32_t nmeshes;
	stringbuffer_t *sb;
} ColladaExportState;

static lwvarlena_t *
lwgeom_to_collada_work(const LWGEOM *geom, int precision, ColladaExportState *state)
{
	ColladaMesh *meshes = NULL;
	uint32_t nmeshes = 0;
	stringbuffer_t *sb = NULL;

	if (!collada_collect_geoms(geom, &state->list))
		return NULL;

	if (state->list.count > 0)
	{
		meshes = lwalloc(sizeof(ColladaMesh) * state->list.count);
		state->meshes = meshes;
		memset(meshes, 0, sizeof(ColladaMesh) * state->list.count);
		for (uint32_t i = 0; i < state->list.count; i++)
		{
			ColladaMesh tmp = {0};
			if (!collada_build_mesh(state->list.geoms[i], &tmp))
			{
				collada_mesh_free(&tmp);
				return NULL;
			}
			if (tmp.nverts == 0 || (tmp.kind != COLLADA_PRIM_POINTS && tmp.prim_count == 0))
			{
				collada_mesh_free(&tmp);
				continue;
			}
			meshes[nmeshes++] = tmp;
			state->nmeshes = nmeshes;
		}
	}

	sb = stringbuffer_create();
	state->sb = sb;
	if (!sb)
		return NULL;

	stringbuffer_append(
	    sb,
	    "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
	    "<COLLADA xmlns=\"" COLLADA_NS "\" version=\"" COLLADA_VERSION "\">"
	    "<asset><contributor><authoring_tool>PostGIS</authoring_tool></contributor>"
	    "<created>1970-01-01T00:00:00Z</created>"
	    "<modified>1970-01-01T00:00:00Z</modified>"
	    "<unit name=\"meter\" meter=\"1\"/>"
	    "<up_axis>Z_UP</up_axis></asset>");

	if (nmeshes > 0 && sb->success)
	{
		stringbuffer_append(sb, "<library_geometries>");
		for (uint32_t i = 0; i < nmeshes && sb->success; i++)
		{
			if (!collada_write_mesh_sb(sb, i, &meshes[i], precision))
				return NULL;
		}
		stringbuffer_append(sb, "</library_geometries>");

		if (sb->success)
		{
			stringbuffer_append(sb, "<library_visual_scenes><visual_scene id=\"Scene\" name=\"Scene\">");
			for (uint32_t i = 0; i < nmeshes && sb->success; i++)
			{
				stringbuffer_aprintf(
				    sb,
				    "<node id=\"node%u\" name=\"node%u\"><instance_geometry url=\"#geom%u\"/></node>",
				    i,
				    i,
				    i);
			}
			stringbuffer_append(
			    sb,
			    "</visual_scene></library_visual_scenes>"
			    "<scene><instance_visual_scene url=\"#Scene\"/></scene>");
		}
	}

	stringbuffer_append(sb, "</COLLADA>");
	return sb->success ? stringbuffer_getvarlenacopy(sb) : NULL;
}

lwvarlena_t *
lwgeom_to_collada(const LWGEOM *geom, int precision)
{
	ColladaExportState state = {0};
	lwvarlena_t *result;

	if (!geom)
		return NULL;

	result = lwgeom_to_collada_work(geom, precision, &state);
	if (state.sb)
		stringbuffer_destroy(state.sb);
	if (state.meshes)
	{
		for (uint32_t i = 0; i < state.nmeshes; i++)
			collada_mesh_free(&state.meshes[i]);
		lwfree(state.meshes);
	}
	if (state.list.owned)
	{
		for (uint32_t i = 0; i < state.list.nowned; i++)
			lwgeom_free(state.list.owned[i]);
		lwfree(state.list.owned);
	}
	if (state.list.geoms)
		lwfree(state.list.geoms);
	return result;
}

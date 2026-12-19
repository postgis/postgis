/**********************************************************************
 * PostGIS - Spatial Types for PostgreSQL
 * Copyright 2026 Darafei Praliaskouski <me@komzpa.net>
 * SPDX-License-Identifier: GPL-2.0-or-later
 **********************************************************************/

#include <float.h>
#include <math.h>
#include "liblwgeom_internal.h"

/* Each topological dimension has its own weight and first moment. This also handles
 * collections with empty components and zero-length line strings. */
typedef struct {
	long double weight, x, y, z, m;
} MOMENT;

static void
add_moment(MOMENT *sum, long double weight, POINT4D a)
{
	sum->weight += weight;
	sum->x += weight * a.x;
	sum->y += weight * a.y;
	sum->z += weight * a.z;
	sum->m += weight * a.m;
}

static bool
add_line(MOMENT *sums, const POINTARRAY *pa)
{
	POINT4D a = getPoint4d(pa, 0);

	add_moment(&sums[0], 0.5, a);
	for (uint32_t i = 1; i < pa->npoints; i++)
	{
		POINT4D b = getPoint4d(pa, i);
		/* Widen before subtracting endpoints or halving the weight. */
		long double length =
		    hypotl(hypotl((long double)b.x - a.x, (long double)b.y - a.y), (long double)b.z - a.z);
		if ((i & 1023) == 0)
			LW_ON_INTERRUPT(return false);
		if (!isfinite(length))
		{
			lwerror("ST_3DCentroid result is out of range");
			return false;
		}
		add_moment(&sums[1], length / 2, a);
		add_moment(&sums[1], length / 2, b);
		a = b;
	}
	add_moment(&sums[0], 0.5, a);
	return true;
}

/* Cross products multiply two relative coordinates. Use the same
 * wider type for those products and for the moments they weight. */
typedef struct {
	long double x, y, z;
} FACE_VECTOR;

typedef struct {
	POINT4D origin;
	FACE_VECTOR normal;
} FACE_PLANE;

static FACE_VECTOR
relative_point(const POINTARRAY *pa, uint32_t i, const POINT4D *origin)
{
	POINT4D p = getPoint4d(pa, i);
	FACE_VECTOR v = {(long double)p.x - origin->x, (long double)p.y - origin->y, (long double)p.z - origin->z};
	return v;
}

static FACE_VECTOR
cross_product(FACE_VECTOR a, FACE_VECTOR b)
{
	FACE_VECTOR v = {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
	return v;
}

/* Use the largest triangle in the exterior fan to define the plane.
 * A concave ring may have triangles with opposite signs. */
static bool
face_plane(const POINTARRAY *pa, FACE_PLANE *plane, bool *collapsed)
{
	FACE_VECTOR a = {0};
	long double largest = 0;

	plane->origin = getPoint4d(pa, 0);
	for (uint32_t i = 1; i < pa->npoints; i++)
	{
		FACE_VECTOR b = relative_point(pa, i, &plane->origin);
		FACE_VECTOR v = cross_product(a, b);
		long double len = hypotl(hypotl(v.x, v.y), v.z);
		if ((i & 1023) == 0)
			LW_ON_INTERRUPT(return false);
		if (!isfinite(len))
		{
			lwerror("ST_3DCentroid result is out of range");
			return false;
		}
		if (len > largest)
		{
			plane->normal = v;
			largest = len;
		}
		/* A visit to the origin between two spokes must not hide
		 * a change of direction in a zero-area ring. */
		if (b.x != 0 || b.y != 0 || b.z != 0)
			a = b;
	}
	*collapsed = largest == 0;
	if (*collapsed)
		return true;
	plane->normal.x /= largest;
	plane->normal.y /= largest;
	plane->normal.z /= largest;
	return true;
}

/* Signed fan areas cancel the portions outside a concave ring. Keep
 * coordinates relative to the shell origin until holes are subtracted. */
static bool
add_ring(MOMENT *face, const POINTARRAY *pa, const FACE_PLANE *plane, bool hole)
{
	const FACE_VECTOR n = plane->normal;
	const POINT4D o = plane->origin;
	FACE_VECTOR a = {0};
	MOMENT ring = {0};
	int sign;

	if (!ptarray_is_closed_z(pa))
	{
		lwerror("ST_3DCentroid requires non-degenerate planar rings");
		return false;
	}
	for (uint32_t i = 0; i < pa->npoints; i++)
	{
		FACE_VECTOR b = relative_point(pa, i, &o);
		FACE_VECTOR v = cross_product(a, b);
		long double area = (v.x * n.x + v.y * n.y + v.z * n.z) / 2;
		long double distance = b.x * n.x + b.y * n.y + b.z * n.z;
		long double scale = fabsl(b.x) + fabsl(b.y) + fabsl(b.z);
		if ((i & 1023) == 0)
			LW_ON_INTERRUPT(return false);
		/* The local coordinates are already differenced from the shell origin;
		 * using absolute coordinates here makes planarity depend on translation. */
		if (fabsl(distance) > 64 * DBL_EPSILON * scale)
		{
			lwerror("ST_3DCentroid requires planar faces");
			return false;
		}
		ring.weight += area;
		ring.x += area * (a.x + b.x) / 3;
		ring.y += area * (a.y + b.y) / 3;
		ring.z += area * (a.z + b.z) / 3;
		a = b;
	}
	if (ring.weight == 0)
	{
		lwerror("ST_3DCentroid requires non-degenerate planar rings");
		return false;
	}
	/* Normalize winding before subtracting holes. WKT does not require
	 * the holes to run opposite to the exterior ring. */
	sign = (ring.weight < 0) != hole ? -1 : 1;
	face->weight += sign * ring.weight;
	face->x += sign * ring.x;
	face->y += sign * ring.y;
	face->z += sign * ring.z;
	return true;
}

static bool
add_face(MOMENT *sums, POINTARRAY *const *rings, uint32_t nrings)
{
	FACE_PLANE plane = {0};
	MOMENT face = {0};
	MOMENT *sum = &sums[2];
	bool collapsed = false;

	if (!face_plane(rings[0], &plane, &collapsed))
		return false;
	/* No two radii span a triangle. Count a collapsed shell among
	 * the lines (or points), so a real face still takes precedence.
	 * A bow tie has non-collinear vertices and fails in add_ring. */
	if (collapsed)
	{
		if (nrings == 1 && ptarray_is_closed_z(rings[0]))
			return add_line(sums, rings[0]);
		lwerror("ST_3DCentroid requires non-degenerate planar rings");
		return false;
	}
	for (uint32_t i = 0; i < nrings; i++)
		if (!add_ring(&face, rings[i], &plane, i != 0))
			return false;
	if (!(face.weight > 0))
	{
		lwerror("ST_3DCentroid requires positive face area");
		return false;
	}
	add_moment(sum, face.weight, plane.origin);
	sum->x += face.x;
	sum->y += face.y;
	sum->z += face.z;
	return true;
}

static bool
accumulate(MOMENT *sums, const LWGEOM *g)
{
	const LWCOLLECTION *col;
	const LWPOLY *poly;

	LW_ON_INTERRUPT(return false);
	if (!lwgeom_is_collection(g) && lwgeom_is_empty(g))
		return true;

	/* Match ST_Centroid's curve approximation in LWGEOM2GEOS.
	 * Linearize only the curved member of a mixed collection. */
	if (lwgeom_type_arc(g))
	{
		bool success;
		LWGEOM *linear = lwcurve_linearize(g, 32, LW_LINEARIZE_TOLERANCE_TYPE_SEGS_PER_QUAD, 0);
		if (!linear)
			return false;
		success = accumulate(sums, linear);
		lwgeom_free(linear);
		return success;
	}

	switch (g->type)
	{
	case POINTTYPE:
		add_moment(&sums[0], 1, getPoint4d(lwgeom_as_lwpoint(g)->point, 0));
		return true;
	case LINETYPE:
		return add_line(sums, lwgeom_as_lwline(g)->points);
	case TRIANGLETYPE:
	case POLYGONTYPE:
		if (lwgeom_has_m(g))
		{
			lwerror("ST_3DCentroid does not support measured surfaces");
			return false;
		}
		if (g->type == TRIANGLETYPE)
			return add_face(sums, &lwgeom_as_lwtriangle(g)->points, 1);
		poly = lwgeom_as_lwpoly(g);
		return add_face(sums, poly->rings, poly->nrings);
	case MULTIPOINTTYPE:
	case MULTILINETYPE:
	case MULTIPOLYGONTYPE:
	case COLLECTIONTYPE:
	case POLYHEDRALSURFACETYPE:
	case TINTYPE:
		col = lwgeom_as_lwcollection(g);
		for (uint32_t i = 0; i < col->ngeoms; i++)
			if (!accumulate(sums, col->geoms[i]))
				return false;
		return true;
	default:
		lwerror("ST_3DCentroid does not support %s", lwtype_name(g->type));
		return false;
	}
}

LWPOINT *
lwgeom_centroid_3d(const LWGEOM *g)
{
	MOMENT sums[3] = {{0}};
	if (!lwgeom_isfinite(g))
	{
		lwerror("ST_3DCentroid requires finite coordinates");
		return NULL;
	}
	if (!accumulate(sums, g))
		return NULL;
	for (int i = 2; i >= 0; i--)
	{
		const MOMENT *s = &sums[i];
		if (s->weight > 0)
		{
			POINT4D p = {s->x / s->weight, s->y / s->weight, s->z / s->weight, s->m / s->weight};
			if (!isfinite(s->weight) || !isfinite(p.x) || !isfinite(p.y) || !isfinite(p.z) ||
			    !isfinite(p.m))
			{
				lwerror("ST_3DCentroid result is out of range");
				return NULL;
			}
			return lwpoint_make(g->srid, lwgeom_has_z(g), lwgeom_has_m(g), &p);
		}
	}
	return lwpoint_construct_empty(g->srid, lwgeom_has_z(g), lwgeom_has_m(g));
}

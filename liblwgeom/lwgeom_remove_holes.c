/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************
 *
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 **********************************************************************/

#include "../postgis_config.h"

#include <math.h>
#include <stdbool.h>

#include "liblwgeom.h"
#include "liblwgeom_internal.h"
#include "lwgeodetic.h"
#include "lwgeom_log.h"

typedef struct {
	uint32_t owner_idx;
	LWGEOM *ring_geom;
	POINTARRAY *ring_pa;
	GBOX box;
} RemovedHole;

typedef struct {
	RemovedHole *items;
	uint32_t count;
	uint32_t capacity;
} RemovedHoleList;

static bool
validate_area_below(double area_below)
{
	if (isnan(area_below) || area_below == -INFINITY)
	{
		lwerror_func("ST_RemoveHoles", "area threshold must be finite or positive infinity");
		return false;
	}
	return true;
}

static void
removed_holes_free(RemovedHoleList *list)
{
	for (uint32_t i = 0; i < list->count; i++)
	{
		if (list->items[i].ring_geom)
			lwgeom_free(list->items[i].ring_geom);
		else if (list->items[i].ring_pa)
			ptarray_free(list->items[i].ring_pa);
	}
	if (list->items)
		lwfree(list->items);
	list->items = NULL;
	list->count = 0;
	list->capacity = 0;
}

static void
removed_holes_push(RemovedHoleList *list,
		   uint32_t owner_idx,
		   LWGEOM *ring_geom,
		   POINTARRAY *ring_pa,
		   const SPHEROID *spheroid)
{
	if (list->count == list->capacity)
	{
		uint32_t new_cap = list->capacity ? list->capacity * 2 : 8;
		list->items = list->items ? lwrealloc(list->items, sizeof(*list->items) * new_cap)
					  : lwalloc(sizeof(*list->items) * new_cap);
		list->capacity = new_cap;
	}

	RemovedHole *dst = &list->items[list->count++];
	dst->owner_idx = owner_idx;
	dst->ring_geom = ring_geom;
	dst->ring_pa = ring_pa;
	gbox_init(&dst->box);
	if (ring_geom)
	{
		lwgeom_calculate_gbox_cartesian(ring_geom, &dst->box);
	}
	else if (spheroid)
	{
		POINTARRAY *ring_ptr = (POINTARRAY *)ring_pa;
		LWPOLY hole_poly = {
		    .type = POLYGONTYPE,
		    .flags = ring_pa->flags,
		    .srid = SRID_UNKNOWN,
		    .nrings = 1,
		    .rings = &ring_ptr,
		};
		FLAGS_SET_GEODETIC(hole_poly.flags, 1);
		lwgeom_calculate_gbox_geodetic((const LWGEOM *)&hole_poly, &dst->box);
	}
	else
	{
		ptarray_calculate_gbox_cartesian(ring_pa, &dst->box);
	}
}

static double
geodetic_ring_area(const POINTARRAY *ring, const SPHEROID *spheroid)
{
	POINTARRAY *ring_ptr = (POINTARRAY *)ring;
	LWPOLY poly = {
	    .type = POLYGONTYPE,
	    .flags = ring->flags,
	    .srid = SRID_UNKNOWN,
	    .nrings = 1,
	    .rings = &ring_ptr,
	};
	FLAGS_SET_GEODETIC(poly.flags, 1);
#ifndef PROJ_GEODESIC
	GBOX gbox;

	ptarray_calculate_gbox_geodetic(ring, &gbox);
	if (FP_GTEQ(gbox.zmax, 1.0) || FP_LTEQ(gbox.zmin, -1.0) || (gbox.zmax > 0.0 && gbox.zmin < 0.0))
	{
		SPHEROID tmp = *spheroid;
		tmp.a = tmp.b = tmp.radius;
		tmp.f = tmp.e_sq = 0.0;
		return lwgeom_area_spheroid((const LWGEOM *)&poly, &tmp);
	}
#endif
	return lwgeom_area_spheroid((const LWGEOM *)&poly, spheroid);
}

static bool
remove_poly_holes(LWPOLY *poly,
		  double area_below,
		  const SPHEROID *spheroid,
		  uint32_t owner_idx,
		  RemovedHoleList *removed)
{
	uint32_t kept = 1;
	const bool remove_all = isinf(area_below);

	if (poly->nrings <= 1)
		return false;

	/* Compact in place: exterior ring stays at index 0; removed rings are
	 * either deferred for MultiPolygon island checks or freed immediately. */
	for (uint32_t i = 1; i < poly->nrings; i++)
	{
		POINTARRAY *ring = poly->rings[i];
		double area = 0.0;

		if (!remove_all)
			area = spheroid ? geodetic_ring_area(ring, spheroid) : fabs(ptarray_signed_area(ring));

		if (remove_all || area < area_below)
		{
			if (removed)
				removed_holes_push(removed, owner_idx, NULL, ring, spheroid);
			else
				ptarray_free(ring);
		}
		else
		{
			poly->rings[kept++] = ring;
		}
	}

	if (kept == poly->nrings)
		return false;

	poly->nrings = kept;
	return true;
}

static bool
remove_curvepoly_holes(LWCURVEPOLY *cpoly, double area_below, uint32_t owner_idx, RemovedHoleList *removed)
{
	uint32_t kept = 1;
	const bool remove_all = isinf(area_below);

	if (cpoly->nrings <= 1)
		return false;

	for (uint32_t i = 1; i < cpoly->nrings; i++)
	{
		LWGEOM *ring = cpoly->rings[i];
		/* Round to the same precision as the SQL result of ST_Area. */
		if (remove_all || (double)lwcurve_ring_area_abs(ring) < area_below)
		{
			if (removed)
				removed_holes_push(removed, owner_idx, ring, NULL, NULL);
			else
				lwgeom_free(ring);
		}
		else
		{
			cpoly->rings[kept++] = ring;
		}
	}

	if (kept == cpoly->nrings)
		return false;

	cpoly->nrings = kept;
	return true;
}

static int
planar_hole_contains_point(const RemovedHole *hole, const POINT2D *pt)
{
	if (hole->ring_pa)
		return ptarray_contains_point(hole->ring_pa, pt);
	return lwgeom_contains_point(hole->ring_geom, pt);
}

static bool
planar_hole_covers_geom(const RemovedHole *hole, const LWGEOM *sub)
{
	LWGEOM *stroked = NULL;
	const POINTARRAY *ext_pa = NULL;
	bool covered = true;

	if (sub->type == POLYGONTYPE)
	{
		const LWPOLY *poly = (const LWPOLY *)sub;
		if (!poly->nrings || !poly->rings[0] || !poly->rings[0]->npoints)
			return false;
		ext_pa = poly->rings[0];
	}
	else if (sub->type == CURVEPOLYTYPE)
	{
		const LWCURVEPOLY *cpoly = (const LWCURVEPOLY *)sub;
		const LWGEOM *ext;
		if (!cpoly->nrings || !cpoly->rings[0])
			return false;
		ext = cpoly->rings[0];
		if (ext->type == LINETYPE)
		{
			ext_pa = ((const LWLINE *)ext)->points;
		}
		else
		{
			stroked = lwgeom_stroke(ext, 8);
			if (!stroked || stroked->type != LINETYPE || !((const LWLINE *)stroked)->points ||
			    !((const LWLINE *)stroked)->points->npoints)
			{
				if (stroked)
					lwgeom_free(stroked);
				return false;
			}
			ext_pa = ((const LWLINE *)stroked)->points;
		}
	}
	else
	{
		return false;
	}

	for (uint32_t i = 0; i < ext_pa->npoints; i++)
	{
		const POINT2D *p1 = getPoint2d_cp(ext_pa, i);
		if (planar_hole_contains_point(hole, p1) == LW_OUTSIDE)
		{
			covered = false;
			break;
		}
		if (i + 1 < ext_pa->npoints)
		{
			const POINT2D *p2 = getPoint2d_cp(ext_pa, i + 1);
			POINT2D mid = {(p1->x + p2->x) * 0.5, (p1->y + p2->y) * 0.5};
			if (planar_hole_contains_point(hole, &mid) == LW_OUTSIDE)
			{
				covered = false;
				break;
			}
		}
	}

	if (stroked)
		lwgeom_free(stroked);
	return covered;
}

static bool
geodetic_hole_covers_poly(const RemovedHole *hole, const LWPOLY *poly)
{
	LWPOLY hole_poly = {
	    .type = POLYGONTYPE,
	    .flags = poly->flags,
	    .srid = poly->srid,
	    .bbox = (GBOX *)&hole->box,
	    .nrings = 1,
	    .rings = (POINTARRAY **)&hole->ring_pa,
	};
	const POINTARRAY *ext;

	if (!poly->nrings || !poly->rings[0] || !poly->rings[0]->npoints || !hole->ring_pa)
		return false;

	FLAGS_SET_GEODETIC(hole_poly.flags, 1);
	ext = poly->rings[0];

	for (uint32_t i = 0; i < ext->npoints; i++)
	{
		const POINT2D *p1 = getPoint2d_cp(ext, i);
		if (lwpoly_covers_point2d(&hole_poly, p1) != LW_TRUE)
			return false;

		if (i + 1 < ext->npoints)
		{
			const POINT2D *p2 = getPoint2d_cp(ext, i + 1);
			POINT3D a, b, m;
			ll2cart(p1, &a);
			ll2cart(p2, &b);
			vector_sum(&a, &b, &m);
			if (m.x != 0.0 || m.y != 0.0 || m.z != 0.0)
			{
				GEOGRAPHIC_POINT gm;
				POINT2D mid;
				normalize(&m);
				cart2geog(&m, &gm);
				mid.x = rad2deg(gm.lon);
				mid.y = rad2deg(gm.lat);
				if (lwpoly_covers_point2d(&hole_poly, &mid) != LW_TRUE)
					return false;
			}
		}
	}
	return true;
}

static bool
geom_inside_removed_holes(const LWGEOM *sub, uint32_t sub_idx, const RemovedHoleList *holes, const SPHEROID *spheroid)
{
	GBOX sub_box;

	if (lwgeom_is_empty(sub))
		return false;

	gbox_init(&sub_box);
	if (spheroid)
		lwgeom_calculate_gbox_geodetic(sub, &sub_box);
	else
		lwgeom_calculate_gbox_cartesian(sub, &sub_box);

	for (uint32_t k = 0; k < holes->count; k++)
	{
		const RemovedHole *hole = &holes->items[k];
		if (hole->owner_idx == sub_idx)
			continue;

		if (spheroid)
		{
			if (!gbox_overlaps(&hole->box, &sub_box))
				continue;
			if (sub->type == POLYGONTYPE && geodetic_hole_covers_poly(hole, (const LWPOLY *)sub))
				return true;
		}
		else
		{
			if (!gbox_overlaps_2d(&hole->box, &sub_box))
				continue;
			if (planar_hole_covers_geom(hole, sub))
				return true;
		}
	}
	return false;
}

static bool
remove_polygon_member(LWGEOM *geom,
		      double area_below,
		      const SPHEROID *spheroid,
		      uint32_t owner_idx,
		      RemovedHoleList *removed)
{
	if (geom->type == POLYGONTYPE)
		return remove_poly_holes((LWPOLY *)geom, area_below, spheroid, owner_idx, removed);
	if (geom->type == CURVEPOLYTYPE)
	{
		if (spheroid)
			lwerror_func("ST_RemoveHoles", "curved geography polygons are not supported");
		return remove_curvepoly_holes((LWCURVEPOLY *)geom, area_below, owner_idx, removed);
	}
	return false;
}

static bool
remove_multi_holes(LWCOLLECTION *col, double area_below, const SPHEROID *spheroid)
{
	RemovedHoleList removed = {0};
	bool changed = false;

	if (col->ngeoms == 0)
		return false;

	if (col->ngeoms == 1)
		return remove_polygon_member(col->geoms[0], area_below, spheroid, 0, NULL);

	for (uint32_t i = 0; i < col->ngeoms; i++)
		changed |= remove_polygon_member(col->geoms[i], area_below, spheroid, i, &removed);

	/* Filling a hole in a MultiPolygon/MultiSurface invalidates any sibling
	 * island polygon wholly enclosed by that removed hole. */
	if (removed.count > 0)
	{
		uint32_t kept = 0;
		for (uint32_t j = 0; j < col->ngeoms; j++)
		{
			if (geom_inside_removed_holes(col->geoms[j], j, &removed, spheroid))
			{
				lwgeom_free(col->geoms[j]);
				changed = true;
			}
			else
			{
				col->geoms[kept++] = col->geoms[j];
			}
		}
		col->ngeoms = kept;
	}

	removed_holes_free(&removed);
	return changed;
}

static bool
remove_holes_recursive(LWGEOM *geom, double area_below, const SPHEROID *spheroid)
{
	switch (geom->type)
	{
	case POLYGONTYPE:
	case CURVEPOLYTYPE:
		return remove_polygon_member(geom, area_below, spheroid, 0, NULL);
	case MULTIPOLYGONTYPE:
	case MULTISURFACETYPE:
		return remove_multi_holes((LWCOLLECTION *)geom, area_below, spheroid);
	case COLLECTIONTYPE: {
		LWCOLLECTION *col = (LWCOLLECTION *)geom;
		bool changed = false;
		for (uint32_t i = 0; i < col->ngeoms; i++)
			changed |= remove_holes_recursive(col->geoms[i], area_below, spheroid);
		return changed;
	}
	default:
		return false;
	}
}

int
lwgeom_remove_holes_in_place(LWGEOM *lwgeom, double area_below, const SPHEROID *spheroid)
{
	if (!validate_area_below(area_below))
		return LW_FALSE;
	if (!lwgeom || area_below <= 0.0)
		return LW_FALSE;

	return remove_holes_recursive(lwgeom, area_below, spheroid) ? LW_TRUE : LW_FALSE;
}

static LWGEOM *
remove_holes_copy(const LWGEOM *lwgeom, double area_below, const SPHEROID *spheroid)
{
	LWGEOM *out;
	bool changed = false;

	if (!validate_area_below(area_below))
		return NULL;
	if (!lwgeom)
		return NULL;

	out = lwgeom_clone_deep(lwgeom);
	if (spheroid && !FLAGS_GET_GEODETIC(out->flags))
	{
		lwgeom_set_geodetic(out, true);
		lwgeom_drop_bbox(out);
		changed = true;
	}
	if (area_below > 0.0 && lwgeom_remove_holes_in_place(out, area_below, spheroid))
	{
		lwgeom_drop_bbox(out);
		changed = true;
	}
	if (changed && lwgeom->bbox)
		lwgeom_add_bbox(out);
	return out;
}

LWGEOM *
lwgeom_remove_holes(const LWGEOM *lwgeom, double area_below)
{ return remove_holes_copy(lwgeom, area_below, NULL); }

LWGEOM *
lwgeom_remove_holes_spheroid(const LWGEOM *lwgeom, double area_below, const SPHEROID *spheroid)
{
	SPHEROID default_spheroid;

	if (!spheroid)
	{
		spheroid_init(&default_spheroid, WGS84_MAJOR_AXIS, WGS84_MINOR_AXIS);
		spheroid = &default_spheroid;
	}
	return remove_holes_copy(lwgeom, area_below, spheroid);
}

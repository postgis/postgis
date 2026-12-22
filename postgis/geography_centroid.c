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
 * Copyright (C) 2017 Danny Götte <danny.goette@fem.tu-ilmenau.de>
 * Copyright 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 **********************************************************************/

#include "postgres.h"

#include "../postgis_config.h"

#include <math.h>

#include "liblwgeom.h"        /* For standard geometry types. */
#include "lwgeom_pg.h"        /* For pg macros. */
#include "lwgeom_transform.h" /* For SRID functions */
#include "geography.h"

Datum geography_centroid(PG_FUNCTION_ARGS);

/* internal functions */
LWPOINT *geography_centroid_from_wpoints(const int32_t srid, const POINT3DM *points, const uint32_t size);
LWPOINT *geography_centroid_from_mline(const LWMLINE *mline, SPHEROID *s);
LWPOINT *geography_centroid_from_mpoly(const LWMPOLY *mpoly, bool use_spheroid, SPHEROID *s);
LWPOINT *cart_to_lwpoint(const double_t x_sum,
			 const double_t y_sum,
			 const double_t z_sum,
			 const double_t weight_sum,
			 const int32_t srid);
static POINT3D lonlat_to_cart(const double_t raw_lon, const double_t raw_lat);

/**
 * Compute the centroid point of a non-empty geography LWGEOM.
 * Returns NULL when the geometry is empty or has only empty components.
 */
LWPOINT *
geography_centroid_point(const LWGEOM *lwgeom, bool use_spheroid, const char *caller)
{
	int32_t srid;
	SPHEROID s;

	if (!lwgeom || lwgeom_is_empty(lwgeom))
		return NULL;

	srid = lwgeom_get_srid(lwgeom);

	/* Initialize spheroid */
	spheroid_init_from_srid(srid, &s);

	/* Set to sphere if requested */
	if (!use_spheroid)
		s.a = s.b = s.radius;
	if (s.a == s.b)
		s.f = s.e_sq = 0.0;

	switch (lwgeom_get_type(lwgeom))
	{
	case POINTTYPE: {
		const LWPOINT *pt = lwgeom_as_lwpoint(lwgeom);
		if (!pt || lwpoint_is_empty(pt))
			return NULL;
		return lwpoint_make2d(srid, lwpoint_get_x(pt), lwpoint_get_y(pt));
	}

	case MULTIPOINTTYPE: {
		const LWMPOINT *mpoints = lwgeom_as_lwmpoint(lwgeom);
		uint32_t size = 0;
		POINT3DM *points;
		LWPOINT *lwpoint_out;

		if (!mpoints || mpoints->ngeoms == 0)
			return NULL;

		points = palloc(mpoints->ngeoms * sizeof(POINT3DM));

		for (uint32_t i = 0; i < mpoints->ngeoms; i++)
		{
			if (lwpoint_is_empty(mpoints->geoms[i]))
				continue;
			points[size].x = lwpoint_get_x(mpoints->geoms[i]);
			points[size].y = lwpoint_get_y(mpoints->geoms[i]);
			points[size].m = 1;
			size++;
		}

		lwpoint_out = geography_centroid_from_wpoints(srid, points, size);
		pfree(points);
		return lwpoint_out;
	}

	case LINETYPE: {
		LWLINE *line = (LWLINE *)lwgeom_as_lwline(lwgeom);
		LWMLINE mline = {.type = MULTILINETYPE,
				 .flags = lwgeom->flags,
				 .srid = srid,
				 .ngeoms = 1,
				 .maxgeoms = 1,
				 .geoms = &line};
		return geography_centroid_from_mline(&mline, &s);
	}

	case MULTILINETYPE: {
		const LWMLINE *mline = lwgeom_as_lwmline(lwgeom);
		return geography_centroid_from_mline(mline, &s);
	}

	case POLYGONTYPE: {
		LWPOLY *poly = (LWPOLY *)lwgeom_as_lwpoly(lwgeom);
		LWMPOLY mpoly = {.type = MULTIPOLYGONTYPE,
				 .flags = lwgeom->flags,
				 .srid = srid,
				 .ngeoms = 1,
				 .maxgeoms = 1,
				 .geoms = &poly};
		return geography_centroid_from_mpoly(&mpoly, use_spheroid, &s);
	}

	case MULTIPOLYGONTYPE: {
		const LWMPOLY *mpoly = lwgeom_as_lwmpoly(lwgeom);
		return geography_centroid_from_mpoly(mpoly, use_spheroid, &s);
	}

	default:
		elog(ERROR, "%s unhandled geography type", caller);
		return NULL;
	}
}

/**
 * geography_centroid(GSERIALIZED *g)
 * returns centroid as point
 */
PG_FUNCTION_INFO_V1(geography_centroid);
Datum
geography_centroid(PG_FUNCTION_ARGS)
{
	LWGEOM *lwgeom = NULL;
	LWGEOM *lwgeom_out = NULL;
	LWPOINT *lwpoint_out = NULL;
	GSERIALIZED *g = NULL;
	GSERIALIZED *g_out = NULL;
	int32_t srid;
	bool use_spheroid = true;

	/* Get our geometry object loaded into memory. */
	g = PG_GETARG_GSERIALIZED_P(0);

	if (g == NULL)
	{
		PG_RETURN_NULL();
	}

	lwgeom = lwgeom_from_gserialized(g);
	srid = lwgeom_get_srid(lwgeom);

	/* on empty input, return empty output */
	if (gserialized_is_empty(g))
	{
		LWCOLLECTION *empty = lwcollection_construct_empty(COLLECTIONTYPE, srid, 0, 0);
		lwgeom_out = lwcollection_as_lwgeom(empty);
		g_out = geography_serialize(lwgeom_out);
		PG_RETURN_POINTER(g_out);
	}

	if (lwgeom_get_type(lwgeom) == POINTTYPE)
	{
		/* centroid of a point is itself (preserving dimensions) */
		PG_RETURN_POINTER(g);
	}

	use_spheroid = PG_GETARG_BOOL(1);
	lwpoint_out = geography_centroid_point(lwgeom, use_spheroid, "ST_Centroid(geography)");

	PG_FREE_IF_COPY(g, 0);

	/* a degenerate input (e.g. only empty components) yields no centroid */
	if (!lwpoint_out)
	{
		LWCOLLECTION *empty = lwcollection_construct_empty(COLLECTIONTYPE, srid, 0, 0);
		g_out = geography_serialize(lwcollection_as_lwgeom(empty));
		PG_RETURN_POINTER(g_out);
	}

	lwgeom_out = lwpoint_as_lwgeom(lwpoint_out);
	g_out = geography_serialize(lwgeom_out);

	PG_RETURN_POINTER(g_out);
}

/**
 * Convert lat-lon-points to x-y-z-coordinates, calculate a weighted average
 * point and return lat-lon-coordinated
 */
LWPOINT *
geography_centroid_from_wpoints(const int32_t srid, const POINT3DM *points, const uint32_t size)
{
	double_t x_sum = 0;
	double_t y_sum = 0;
	double_t z_sum = 0;
	double_t weight_sum = 0;

	double_t weight = 1;
	POINT3D point;

	uint32_t i;
	if (size == 0)
		return NULL;
	for (i = 0; i < size; i++)
	{
		point = lonlat_to_cart(points[i].x, points[i].y);
		weight = points[i].m;

		x_sum += point.x * weight;
		y_sum += point.y * weight;
		z_sum += point.z * weight;

		weight_sum += weight;
	}

	return cart_to_lwpoint(x_sum, y_sum, z_sum, weight_sum, srid);
}

static POINT3D
lonlat_to_cart(const double_t raw_lon, const double_t raw_lat)
{
	double_t lat, lon;
	double_t sin_lat;

	POINT3D point;

	/* prepare coordinate for trigonometric functions from [-90, 90] -> [0, pi] */
	lat = (raw_lat + 90) / 180 * M_PI;

	/* prepare coordinate for trigonometric functions from [-180, 180] -> [-pi, pi] */
	lon = raw_lon / 180 * M_PI;

	/* calculate value only once */
	sin_lat = sinl(lat);

	/* convert to 3D cartesian coordinates */
	point.x = sin_lat * cosl(lon);
	point.y = sin_lat * sinl(lon);
	point.z = cosl(lat);

	return point;
}

LWPOINT *
cart_to_lwpoint(const double_t x_sum,
		const double_t y_sum,
		const double_t z_sum,
		const double_t weight_sum,
		const int32_t srid)
{
	double_t x, y, z, r, ratio, lon, lat;

	if (weight_sum <= 0 || !isfinite(weight_sum))
		return NULL;

	x = x_sum / weight_sum;
	y = y_sum / weight_sum;
	z = z_sum / weight_sum;

	/* x-y-z vector length */
	r = sqrtl(powl(x, 2) + powl(y, 2) + powl(z, 2));
	if (r <= 0 || !isfinite(r))
		return NULL;

	ratio = z / r;
	if (ratio > 1.0)
		ratio = 1.0;
	else if (ratio < -1.0)
		ratio = -1.0;

	lon = atan2l(y, x) * 180 / M_PI;
	lat = acosl(ratio) * 180 / M_PI - 90;

	return lwpoint_make2d(srid, lon, lat);
}

/**
 * Split lines into segments and calculate with middle of segment as weighted
 * point.
 */
LWPOINT *
geography_centroid_from_mline(const LWMLINE *mline, SPHEROID *s)
{
	double_t tolerance = 0.0;
	uint32_t size = 0;
	uint32_t i, k, j = 0;
	POINT3DM *points;
	LWPOINT *result;
	bool has_nonfinite = false;

	if (!mline || mline->ngeoms == 0)
		return NULL;

	/* get total number of points (skip empty members, which have no segments) */
	for (i = 0; i < mline->ngeoms; i++)
	{
		const LWLINE *line = mline->geoms[i];
		uint32_t np = (line && line->points) ? line->points->npoints : 0;
		size += (np ? np - 1 : 0) * 2;
	}
	if (size == 0)
		return NULL;

	points = palloc(size * sizeof(POINT3DM));

	for (i = 0; i < mline->ngeoms && !has_nonfinite; i++)
	{
		LWLINE *line = mline->geoms[i];
		if (!line || !line->points)
			continue;

		/* add both points of line segment as weighted point */
		for (k = 0; k + 1 < line->points->npoints; k++)
		{
			const POINT2D *p1 = getPoint2d_cp(line->points, k);
			const POINT2D *p2 = getPoint2d_cp(line->points, k + 1);
			double_t weight;
			LWPOINT *lwp1;
			LWPOINT *lwp2;
			LWGEOM *lwgeom1;
			LWGEOM *lwgeom2;

			if (!isfinite(p1->x) || !isfinite(p1->y) || !isfinite(p2->x) || !isfinite(p2->y))
			{
				has_nonfinite = true;
				break;
			}

			/* use line-segment length as weight */
			lwp1 = lwpoint_make2d(mline->srid, p1->x, p1->y);
			lwp2 = lwpoint_make2d(mline->srid, p2->x, p2->y);
			lwgeom1 = lwpoint_as_lwgeom(lwp1);
			lwgeom2 = lwpoint_as_lwgeom(lwp2);
			lwgeom_set_geodetic(lwgeom1, LW_TRUE);
			lwgeom_set_geodetic(lwgeom2, LW_TRUE);

			/* use point distance as weight */
			weight = lwgeom_distance_spheroid(lwgeom1, lwgeom2, s, tolerance);

			lwgeom_free(lwgeom1);
			lwgeom_free(lwgeom2);

			if (!isfinite(weight))
			{
				has_nonfinite = true;
				break;
			}

			points[j].x = p1->x;
			points[j].y = p1->y;
			points[j].m = weight;
			j++;

			points[j].x = p2->x;
			points[j].y = p2->y;
			points[j].m = weight;
			j++;
		}
	}

	result = (!has_nonfinite && j > 0) ? geography_centroid_from_wpoints(mline->srid, points, j) : NULL;
	pfree(points);
	return result;
}

/**
 * Split polygons into triangles and use centroid of the triangle with the
 * triangle area as weight to calculate the centroid of a (multi)polygon.
 */
LWPOINT *
geography_centroid_from_mpoly(const LWMPOLY *mpoly, bool use_spheroid, SPHEROID *s)
{
	uint32_t size = 0;
	uint32_t i, ir, ip, j = 0;
	POINT3DM *points;
	const POINT4D *reference_point = NULL;
	LWPOINT *result = NULL;
	bool has_nonfinite = false;

	if (!mpoly || mpoly->ngeoms == 0)
		return NULL;

	for (ip = 0; ip < mpoly->ngeoms; ip++)
	{
		const LWPOLY *poly = mpoly->geoms[ip];
		if (!poly)
			continue;
		for (ir = 0; ir < poly->nrings; ir++)
		{
			const POINTARRAY *ring = poly->rings[ir];
			uint32_t np = ring ? ring->npoints : 0;
			size += np ? np - 1 : 0;
		}
	}
	if (size == 0)
		return NULL;

	/* use the first available vertex as reference to create triangles */
	for (ip = 0; ip < mpoly->ngeoms && !reference_point; ip++)
	{
		const LWPOLY *poly = mpoly->geoms[ip];
		if (!poly)
			continue;
		for (ir = 0; ir < poly->nrings; ir++)
		{
			const POINTARRAY *ring = poly->rings[ir];
			if (ring && ring->npoints > 0)
			{
				reference_point = (const POINT4D *)getPoint2d_cp(ring, 0);
				break;
			}
		}
	}
	if (!reference_point || !isfinite(reference_point->x) || !isfinite(reference_point->y))
		return NULL;

	points = palloc(size * sizeof(POINT3DM));

	for (ip = 0; ip < mpoly->ngeoms && !has_nonfinite; ip++)
	{
		const LWPOLY *poly = mpoly->geoms[ip];
		if (!poly)
			continue;

		for (ir = 0; ir < poly->nrings && !has_nonfinite; ir++)
		{
			const POINTARRAY *ring = poly->rings[ir];
			if (!ring)
				continue;

			/* split into triangles (two points + reference point) */
			for (i = 0; i + 1 < ring->npoints; i++)
			{
				const POINT4D *p1 = (const POINT4D *)getPoint2d_cp(ring, i);
				const POINT4D *p2 = (const POINT4D *)getPoint2d_cp(ring, i + 1);
				LWPOLY *poly_tri;
				LWGEOM *geom_tri;
				double_t weight;
				POINT3DM triangle[3];
				LWPOINT *tri_centroid;
				POINTARRAY *pa;

				if (!isfinite(p1->x) || !isfinite(p1->y) || !isfinite(p2->x) || !isfinite(p2->y))
				{
					has_nonfinite = true;
					break;
				}

				pa = ptarray_construct_empty(0, 0, 4);
				ptarray_insert_point(pa, p1, 0);
				ptarray_insert_point(pa, p2, 1);
				ptarray_insert_point(pa, reference_point, 2);
				ptarray_insert_point(pa, p1, 3);

				poly_tri = lwpoly_construct_empty(mpoly->srid, 0, 0);
				lwpoly_add_ring(poly_tri, pa);

				geom_tri = lwpoly_as_lwgeom(poly_tri);
				lwgeom_set_geodetic(geom_tri, LW_TRUE);

				/* Calculate the weight of the triangle. If counter clockwise,
				 * the weight is negative (e.g. for holes in polygons)
				 */

				if (use_spheroid)
					weight = lwgeom_area_spheroid(geom_tri, s);
				else
					weight = lwgeom_area_sphere(geom_tri, s);

				lwgeom_free(geom_tri);

				if (!isfinite(weight))
				{
					has_nonfinite = true;
					break;
				}

				triangle[0].x = p1->x;
				triangle[0].y = p1->y;
				triangle[0].m = 1;

				triangle[1].x = p2->x;
				triangle[1].y = p2->y;
				triangle[1].m = 1;

				triangle[2].x = reference_point->x;
				triangle[2].y = reference_point->y;
				triangle[2].m = 1;

				/*
				 * get center of triangle; skip degenerate triangles whose
				 * spherical vector sum cancels to zero (NULL centroid)
				 */
				tri_centroid = geography_centroid_from_wpoints(mpoly->srid, triangle, 3);
				if (tri_centroid && !lwpoint_is_empty(tri_centroid))
				{
					points[j].x = lwpoint_get_x(tri_centroid);
					points[j].y = lwpoint_get_y(tri_centroid);
					points[j].m = weight;
					j++;
				}
				if (tri_centroid)
					lwpoint_free(tri_centroid);
			}
		}
	}
	result = (!has_nonfinite && j > 0) ? geography_centroid_from_wpoints(mpoly->srid, points, j) : NULL;
	pfree(points);
	return result;
}

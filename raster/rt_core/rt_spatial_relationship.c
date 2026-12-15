/*
 *
 * WKTRaster - Raster Types for PostGIS
 *
 * Copyright (C) 2011-2013 Regents of the University of California
 *   <bkpark@ucdavis.edu>
 * Copyright (C) 2010-2011 Jorge Arevalo <jorge.arevalo@deimos-space.com>
 * Copyright (C) 2010-2011 David Zwarg <dzwarg@azavea.com>
 * Copyright (C) 2009-2011 Pierre Racine <pierre.racine@sbf.ulaval.ca>
 * Copyright (C) 2009-2011 Mateusz Loskot <mateusz@loskot.net>
 * Copyright (C) 2008-2009 Sandro Santilli <strk@kbt.io>
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software Foundation,
 * Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 *
 */

#include "librtcore.h"
#include "librtcore_internal.h"

static bool
rt_raster_origin_on_grid(rt_raster grid, rt_raster rast, bool *on_grid)
{
	double xr;
	double yr;
	double xw;
	double yw;

	/* raster coordinates in context of grid raster of rast's upper-left corner */
	if (!rt_raster_geopoint_to_cell(grid, rast->ipX, rast->ipY, &xr, &yr, NULL))
	{
		rterror("rt_raster_same_alignment: Could not get raster coordinates from spatial coordinates");
		return false;
	}

	/* spatial coordinates of raster coordinates from above */
	if (!rt_raster_cell_to_geopoint(grid, xr, yr, &xw, &yw, NULL))
	{
		rterror("rt_raster_same_alignment: Could not get spatial coordinates from raster coordinates");
		return false;
	}

	RASTER_DEBUGF(4, "rast(ipX, ipxY) = (%f, %f)", rast->ipX, rast->ipY);
	RASTER_DEBUGF(4, "grid(xr, yr) = (%f, %f)", xr, yr);
	RASTER_DEBUGF(4, "grid(xw, yw) = (%f, %f)", xw, yw);

	*on_grid = FLT_EQ(xw, rast->ipX) && FLT_EQ(yw, rast->ipY);
	return true;
}

/*
 * Return whether the rasters are aligned. Errors are raised with rterror().
 *
 * @param rast1 : the first raster for alignment test
 * @param rast2 : the second raster for alignment test
 * @param reason : optional explanation of the result, set to NULL on error
 *
 * @return true if aligned; false otherwise or after a reported error
 */
bool
rt_raster_same_alignment(rt_raster rast1, rt_raster rast2, char **reason)
{
	bool aligned1 = false;
	bool aligned2 = false;

	assert(NULL != rast1);
	assert(NULL != rast2);
	if (reason)
		*reason = NULL;
	/* same srid */
	if (rt_raster_get_srid(rast1) != rt_raster_get_srid(rast2))
	{
		if (reason)
			*reason = "The rasters have different SRIDs";
		return false;
	}
	/* scales must match */
	else if (FLT_NEQ(fabs(rast1->scaleX), fabs(rast2->scaleX)))
	{
		if (reason)
			*reason = "The rasters have different scales on the X axis";
		return false;
	}
	else if (FLT_NEQ(fabs(rast1->scaleY), fabs(rast2->scaleY)))
	{
		if (reason != NULL)
			*reason = "The rasters have different scales on the Y axis";
		return false;
	}
	/* skews must match */
	else if (FLT_NEQ(rast1->skewX, rast2->skewX))
	{
		if (reason != NULL)
			*reason = "The rasters have different skews on the X axis";
		return false;
	}
	else if (FLT_NEQ(rast1->skewY, rast2->skewY))
	{
		if (reason != NULL)
			*reason = "The rasters have different skews on the Y axis";
		return false;
	}

	if (!rt_raster_origin_on_grid(rast2, rast1, &aligned1) || !rt_raster_origin_on_grid(rast1, rast2, &aligned2))
	{
		return false;
	}
	if (aligned1 && aligned2)
	{
		if (reason)
			*reason = "The rasters are aligned";
		return true;
	}

	if (reason)
		*reason = "The rasters (pixel corner coordinates) are not aligned";

	/*
	 * Scale and skew equality are tolerance based.  Requiring both origins
	 * to land on the other raster's integer grid keeps the result symmetric
	 * without accepting pairs that later directional offset calculations
	 * cannot place safely.
	 */
	return false;
}

/******************************************************************************
 * GEOS-based spatial relationship tests
 ******************************************************************************/

static bool
rt_raster_geos_spatial_relationship(rt_raster rast1,
				    int nband1,
				    rt_raster rast2,
				    int nband2,
				    rt_geos_spatial_test testtype)
{
	LWMPOLY *surface1 = NULL;
	LWMPOLY *surface2 = NULL;
	GEOSGeometry *geom1 = NULL;
	GEOSGeometry *geom2 = NULL;
	int rtn = 0;
	RASTER_DEBUG(3, "Starting");

	assert(NULL != rast1);
	assert(NULL != rast2);

	if (nband1 < 0 && nband2 < 0)
	{
		nband1 = -1;
		nband2 = -1;
	}
	else
	{
		assert(nband1 >= 0 && nband1 < rt_raster_get_num_bands(rast1));
		assert(nband2 >= 0 && nband2 < rt_raster_get_num_bands(rast2));
	}

	/* same srid */
	if (rt_raster_get_srid(rast1) != rt_raster_get_srid(rast2))
	{
		rterror("rt_raster_geos_spatial_relationship: The two rasters provided have different SRIDs");
		return false;
	}

	lwgeom_geos_init(rtinfo);

	/* get LWMPOLY of each band */
	if (!rt_raster_surface(rast1, nband1, &surface1))
	{
		rterror(
		    "rt_raster_geos_spatial_relationship: Could not get surface of the specified band from the first raster");
		return false;
	}
	if (!rt_raster_surface(rast2, nband2, &surface2))
	{
		rterror(
		    "rt_raster_geos_spatial_relationship: Could not get surface of the specified band from the second raster");
		lwmpoly_free(surface1);
		return false;
	}

	/* A missing surface has no spatial relationship. */
	if (surface1 == NULL || surface2 == NULL)
	{
		if (surface1 != NULL)
			lwmpoly_free(surface1);
		if (surface2 != NULL)
			lwmpoly_free(surface2);
		return false;
	}

	/* convert LWMPOLY to GEOSGeometry */
	geom1 = LWGEOM2GEOS(lwmpoly_as_lwgeom(surface1), 0);
	lwmpoly_free(surface1);
	if (geom1 == NULL)
	{
		rterror(
		    "rt_raster_geos_spatial_relationship: Could not convert surface of the specified band from the first raster to a GEOSGeometry");
		lwmpoly_free(surface2);
		return false;
	}

	geom2 = LWGEOM2GEOS(lwmpoly_as_lwgeom(surface2), 0);
	lwmpoly_free(surface2);
	if (geom2 == NULL)
	{
		rterror(
		    "rt_raster_geos_spatial_relationship: Could not convert surface of the specified band from the second raster to a GEOSGeometry");
		return false;
	}

	switch (testtype)
	{
	case GSR_OVERLAPS:
		rtn = GEOSOverlaps_r(lwgeom_geos_context(), geom1, geom2);
		break;
	case GSR_TOUCHES:
		rtn = GEOSTouches_r(lwgeom_geos_context(), geom1, geom2);
		break;
	case GSR_CONTAINS:
		rtn = GEOSContains_r(lwgeom_geos_context(), geom1, geom2);
		break;
	case GSR_CONTAINSPROPERLY:
		rtn = GEOSRelatePattern_r(lwgeom_geos_context(), geom1, geom2, "T**FF*FF*");
		break;
	case GSR_COVERS:
		rtn = GEOSRelatePattern_r(lwgeom_geos_context(), geom1, geom2, "******FF*");
		break;
	case GSR_COVEREDBY:
		rtn = GEOSRelatePattern_r(lwgeom_geos_context(), geom1, geom2, "**F**F***");
		break;
	default:
		rterror("rt_raster_geos_spatial_relationship: Unknown or unsupported GEOS spatial relationship test");
		GEOSGeom_destroy_r(lwgeom_geos_context(), geom1);
		GEOSGeom_destroy_r(lwgeom_geos_context(), geom2);
		return false;
	}
	GEOSGeom_destroy_r(lwgeom_geos_context(), geom1);
	GEOSGeom_destroy_r(lwgeom_geos_context(), geom2);

	/* something happened in the spatial relationship test */
	if (rtn == 2)
	{
		rterror(
		    "rt_raster_geos_spatial_relationship: Could not run the appropriate GEOS spatial relationship test");
		return false;
	}
	return rtn != 0;
}

/**
 * Return whether the rasters overlap. Errors are raised with rterror().
 *
 * @param rast1 : the first raster whose band will be tested
 * @param nband1 : the 0-based band of raster rast1 to use
 *   if value is less than zero, bands are ignored.
 *   if nband1 gte zero, nband2 must be gte zero
 * @param rast2 : the second raster whose band will be tested
 * @param nband2 : the 0-based band of raster rast2 to use
 *   if value is less than zero, bands are ignored
 *   if nband2 gte zero, nband1 must be gte zero
 *
 * @return true if the rasters overlap; false otherwise or after a reported error
 */
bool
rt_raster_overlaps(rt_raster rast1, int nband1, rt_raster rast2, int nband2)
{
	RASTER_DEBUG(3, "Starting");

	return rt_raster_geos_spatial_relationship(rast1, nband1, rast2, nband2, GSR_OVERLAPS);
}

/**
 * Return whether the rasters touch. Errors are raised with rterror().
 *
 * @param rast1 : the first raster whose band will be tested
 * @param nband1 : the 0-based band of raster rast1 to use
 *   if value is less than zero, bands are ignored.
 *   if nband1 gte zero, nband2 must be gte zero
 * @param rast2 : the second raster whose band will be tested
 * @param nband2 : the 0-based band of raster rast2 to use
 *   if value is less than zero, bands are ignored
 *   if nband2 gte zero, nband1 must be gte zero
 *
 * @return true if the rasters touch; false otherwise or after a reported error
 */
bool
rt_raster_touches(rt_raster rast1, int nband1, rt_raster rast2, int nband2)
{
	RASTER_DEBUG(3, "Starting");

	return rt_raster_geos_spatial_relationship(rast1, nband1, rast2, nband2, GSR_TOUCHES);
}

/**
 * Return whether rast1 contains rast2. Errors are raised with rterror().
 *
 * @param rast1 : the first raster whose band will be tested
 * @param nband1 : the 0-based band of raster rast1 to use
 *   if value is less than zero, bands are ignored.
 *   if nband1 gte zero, nband2 must be gte zero
 * @param rast2 : the second raster whose band will be tested
 * @param nband2 : the 0-based band of raster rast2 to use
 *   if value is less than zero, bands are ignored
 *   if nband2 gte zero, nband1 must be gte zero
 *
 * @return true if rast1 contains rast2; false otherwise or after a reported error
 */
bool
rt_raster_contains(rt_raster rast1, int nband1, rt_raster rast2, int nband2)
{
	RASTER_DEBUG(3, "Starting");

	return rt_raster_geos_spatial_relationship(rast1, nband1, rast2, nband2, GSR_CONTAINS);
}

/**
 * Return whether rast1 properly contains rast2. Errors are raised with rterror().
 *
 * @param rast1 : the first raster whose band will be tested
 * @param nband1 : the 0-based band of raster rast1 to use
 *   if value is less than zero, bands are ignored.
 *   if nband1 gte zero, nband2 must be gte zero
 * @param rast2 : the second raster whose band will be tested
 * @param nband2 : the 0-based band of raster rast2 to use
 *   if value is less than zero, bands are ignored
 *   if nband2 gte zero, nband1 must be gte zero
 *
 * @return true if rast1 properly contains rast2; false otherwise or after a reported error
 */
bool
rt_raster_contains_properly(rt_raster rast1, int nband1, rt_raster rast2, int nband2)
{
	RASTER_DEBUG(3, "Starting");

	return rt_raster_geos_spatial_relationship(rast1, nband1, rast2, nband2, GSR_CONTAINSPROPERLY);
}

/**
 * Return whether rast1 covers rast2. Errors are raised with rterror().
 *
 * @param rast1 : the first raster whose band will be tested
 * @param nband1 : the 0-based band of raster rast1 to use
 *   if value is less than zero, bands are ignored.
 *   if nband1 gte zero, nband2 must be gte zero
 * @param rast2 : the second raster whose band will be tested
 * @param nband2 : the 0-based band of raster rast2 to use
 *   if value is less than zero, bands are ignored
 *   if nband2 gte zero, nband1 must be gte zero
 *
 * @return true if rast1 covers rast2; false otherwise or after a reported error
 */
bool
rt_raster_covers(rt_raster rast1, int nband1, rt_raster rast2, int nband2)
{
	RASTER_DEBUG(3, "Starting");

	return rt_raster_geos_spatial_relationship(rast1, nband1, rast2, nband2, GSR_COVERS);
}

/**
 * Return whether rast1 is covered by rast2. Errors are raised with rterror().
 *
 * @param rast1 : the first raster whose band will be tested
 * @param nband1 : the 0-based band of raster rast1 to use
 *   if value is less than zero, bands are ignored.
 *   if nband1 gte zero, nband2 must be gte zero
 * @param rast2 : the second raster whose band will be tested
 * @param nband2 : the 0-based band of raster rast2 to use
 *   if value is less than zero, bands are ignored
 *   if nband2 gte zero, nband1 must be gte zero
 *
 * @return true if rast1 is covered by rast2; false otherwise or after a reported error
 */
bool
rt_raster_coveredby(rt_raster rast1, int nband1, rt_raster rast2, int nband2)
{
	RASTER_DEBUG(3, "Starting");

	return rt_raster_geos_spatial_relationship(rast1, nband1, rast2, nband2, GSR_COVEREDBY);
}

/**
 * Return whether rast1 is within the specified distance of rast2.
 * Errors are raised with rterror().
 *
 * @param rast1 : the first raster whose band will be tested
 * @param nband1 : the 0-based band of raster rast1 to use
 *   if value is less than zero, bands are ignored.
 *   if nband1 gte zero, nband2 must be gte zero
 * @param rast2 : the second raster whose band will be tested
 * @param nband2 : the 0-based band of raster rast2 to use
 *   if value is less than zero, bands are ignored
 *   if nband2 gte zero, nband1 must be gte zero
 * @param distance : maximum distance
 *
 * @return true if within distance; false otherwise or after a reported error
 */
bool
rt_raster_within_distance(rt_raster rast1, int nband1, rt_raster rast2, int nband2, double distance)
{
	LWMPOLY *surface = NULL;
	LWGEOM *surface1 = NULL;
	LWGEOM *surface2 = NULL;
	double mindist = 0;
	bool dwithin;

	RASTER_DEBUG(3, "Starting");

	assert(NULL != rast1);
	assert(NULL != rast2);

	if (nband1 < 0 && nband2 < 0)
	{
		nband1 = -1;
		nband2 = -1;
	}
	else
	{
		assert(nband1 >= 0 && nband1 < rt_raster_get_num_bands(rast1));
		assert(nband2 >= 0 && nband2 < rt_raster_get_num_bands(rast2));
	}


	/* same srid */
	if (rt_raster_get_srid(rast1) != rt_raster_get_srid(rast2))
	{
		rterror("rt_raster_distance_within: The two rasters provided have different SRIDs");
		return false;
	}

	/* distance cannot be less than zero */
	if (distance < 0)
	{
		rterror("rt_raster_distance_within: Distance cannot be less than zero");
		return false;
	}

	/* get LWMPOLY of each band */
	if (!rt_raster_surface(rast1, nband1, &surface))
	{
		rterror("rt_raster_distance_within: Could not get surface of the specified band from the first raster");
		return false;
	}
	surface1 = lwmpoly_as_lwgeom(surface);

	if (!rt_raster_surface(rast2, nband2, &surface))
	{
		rterror(
		    "rt_raster_distance_within: Could not get surface of the specified band from the second raster");
		lwgeom_free(surface1);
		return false;
	}
	surface2 = lwmpoly_as_lwgeom(surface);

	/* either surface is NULL, test is false */
	if (surface1 == NULL || surface2 == NULL)
	{
		if (surface1 != NULL)
			lwgeom_free(surface1);
		if (surface2 != NULL)
			lwgeom_free(surface2);
		return false;
	}

	/* get the min distance between the two surfaces */
	mindist = lwgeom_mindistance2d_tolerance(surface1, surface2, distance);

	lwgeom_free(surface1);
	lwgeom_free(surface2);

	/* if distance >= mindist, true */
	dwithin = FLT_EQ(mindist, distance) || distance > mindist;

	RASTER_DEBUGF(3, "(mindist, distance) = (%f, %f, %d)", mindist, distance, dwithin);

	return dwithin;
}

/**
 * Return whether rast1 is fully within the specified distance of rast2.
 * Errors are raised with rterror().
 *
 * @param rast1 : the first raster whose band will be tested
 * @param nband1 : the 0-based band of raster rast1 to use
 *   if value is less than zero, bands are ignored.
 *   if nband1 gte zero, nband2 must be gte zero
 * @param rast2 : the second raster whose band will be tested
 * @param nband2 : the 0-based band of raster rast2 to use
 *   if value is less than zero, bands are ignored
 *   if nband2 gte zero, nband1 must be gte zero
 * @param distance : maximum distance
 *
 * @return true if fully within distance; false otherwise or after a reported error
 */
bool
rt_raster_fully_within_distance(rt_raster rast1, int nband1, rt_raster rast2, int nband2, double distance)
{
	LWMPOLY *surface = NULL;
	LWGEOM *surface1 = NULL;
	LWGEOM *surface2 = NULL;
	double maxdist = 0;
	bool dfwithin = false;

	RASTER_DEBUG(3, "Starting");

	assert(NULL != rast1);
	assert(NULL != rast2);

	if (nband1 < 0 && nband2 < 0)
	{
		nband1 = -1;
		nband2 = -1;
	}
	else
	{
		assert(nband1 >= 0 && nband1 < rt_raster_get_num_bands(rast1));
		assert(nband2 >= 0 && nband2 < rt_raster_get_num_bands(rast2));
	}


	/* same srid */
	if (rt_raster_get_srid(rast1) != rt_raster_get_srid(rast2))
	{
		rterror("rt_raster_fully_within_distance: The two rasters provided have different SRIDs");
		return false;
	}

	/* distance cannot be less than zero */
	if (distance < 0)
	{
		rterror("rt_raster_fully_within_distance: Distance cannot be less than zero");
		return false;
	}

	/* get LWMPOLY of each band */
	if (!rt_raster_surface(rast1, nband1, &surface))
	{
		rterror(
		    "rt_raster_fully_within_distance: Could not get surface of the specified band from the first raster");
		return false;
	}
	surface1 = lwmpoly_as_lwgeom(surface);

	if (!rt_raster_surface(rast2, nband2, &surface))
	{
		rterror(
		    "rt_raster_fully_within_distance: Could not get surface of the specified band from the second raster");
		lwgeom_free(surface1);
		return false;
	}
	surface2 = lwmpoly_as_lwgeom(surface);

	/* either surface is NULL, test is false */
	if (surface1 == NULL || surface2 == NULL)
	{
		if (surface1 != NULL)
			lwgeom_free(surface1);
		if (surface2 != NULL)
			lwgeom_free(surface2);
		return false;
	}

	/* get the maximum distance between the two surfaces */
	maxdist = lwgeom_maxdistance2d_tolerance(surface1, surface2, distance);

	lwgeom_free(surface1);
	lwgeom_free(surface2);

	/* if distance >= maxdist, true */
	dfwithin = false;
	if (FLT_EQ(maxdist, distance) || distance > maxdist)
		dfwithin = true;

	RASTER_DEBUGF(3, "(maxdist, distance, dfwithin) = (%f, %f, %d)", maxdist, distance, dfwithin);

	return dfwithin;
}

/******************************************************************************
 * rt_raster_intersects()
 ******************************************************************************/

static bool
rt_raster_gt_is_finite(const double gt[6])
{
	for (uint32_t i = 0; i < 6; i++)
	{
		if (!isfinite(gt[i]))
			return false;
	}
	return true;
}

static bool
rt_raster_gt_is_zero_linear(const double gt[6])
{ return gt[1] == 0.0 && gt[2] == 0.0 && gt[4] == 0.0 && gt[5] == 0.0; }

static double
rt_raster_sat_ref(double a, double b)
{
	if ((a > 0.0 && b > 0.0) || (a < 0.0 && b < 0.0))
		return fabs(a) <= fabs(b) ? a : b;
	return 0.0;
}

static void
rt_raster_fill_quad(rt_raster rast,
		    double x0,
		    double y0,
		    double x1,
		    double y1,
		    double gt[6],
		    double corners[4][2],
		    double e1[2],
		    double e2[2])
{
	rt_raster_cell_to_geopoint(rast, x0, y0, &corners[0][0], &corners[0][1], gt);
	rt_raster_cell_to_geopoint(rast, x1, y0, &corners[1][0], &corners[1][1], gt);
	rt_raster_cell_to_geopoint(rast, x1, y1, &corners[2][0], &corners[2][1], gt);
	rt_raster_cell_to_geopoint(rast, x0, y1, &corners[3][0], &corners[3][1], gt);
	e1[0] = corners[1][0] - corners[0][0];
	e1[1] = corners[1][1] - corners[0][1];
	e2[0] = corners[3][0] - corners[0][0];
	e2[1] = corners[3][1] - corners[0][1];
}

static void
rt_dd_two_sum(double a, double b, double *sum, double *err)
{
	double s = a + b;
	double bb = s - a;
	*err = (a - (s - bb)) + (b - bb);
	*sum = s;
}

static void
rt_dd_two_diff(double a, double b, double *diff, double *err)
{ rt_dd_two_sum(a, -b, diff, err); }

static void
rt_dd_two_prod(double a, double b, double *prod, double *err)
{
	double p = a * b;
	*prod = p;
	*err = fma(a, b, -p);
}

static uint32_t
rt_dd_grow_expansion(double *e, uint32_t elen, double b)
{
	double q = b;
	uint32_t hidx = 0;

	if (b == 0.0)
		return elen;

	for (uint32_t i = 0; i < elen; i++)
	{
		double sum;
		double hh;
		rt_dd_two_sum(q, e[i], &sum, &hh);
		q = sum;
		if (hh != 0.0)
			e[hidx++] = hh;
	}
	if (q != 0.0 || hidx == 0)
		e[hidx++] = q;
	return hidx;
}

static int
rt_raster_exact_vec_cmp(const double p[2], const double q[2], const double u[2], const double v[2], bool perp)
{
	double dx[2] = {0.0, 0.0};
	double dy[2] = {0.0, 0.0};
	double ex[2] = {0.0, 0.0};
	double ey[2] = {0.0, 0.0};
	double t0[2];
	double t1[2];
	double t2[2];
	double t3[2];
	double exp[32];
	uint32_t elen = 1;
	double m_d;
	double m_e;
	double lead;

	rt_dd_two_diff(p[0], q[0], &dx[1], &dx[0]);
	rt_dd_two_diff(p[1], q[1], &dy[1], &dy[0]);
	rt_dd_two_diff(v[0], u[0], &ex[1], &ex[0]);
	rt_dd_two_diff(v[1], u[1], &ey[1], &ey[0]);

	m_d = fmax(fabs(dx[1]), fabs(dy[1]));
	m_e = fmax(fabs(ex[1]), fabs(ey[1]));
	if (m_d == 0.0 || m_e == 0.0)
		return 0;

	if (m_d > 1e120 || m_d < 1e-120 || m_e > 1e120 || m_e < 1e-120)
	{
		int exp_d = 0;
		int exp_e = 0;
		frexp(m_d, &exp_d);
		frexp(m_e, &exp_e);
		for (uint32_t i = 0; i < 2; i++)
		{
			dx[i] = ldexp(dx[i], -exp_d);
			dy[i] = ldexp(dy[i], -exp_d);
			ex[i] = ldexp(ex[i], -exp_e);
			ey[i] = ldexp(ey[i], -exp_e);
		}
	}

	if (perp)
	{
		t0[0] = dy[0];
		t0[1] = dy[1];
		t1[0] = ex[0];
		t1[1] = ex[1];
		t2[0] = -dx[0];
		t2[1] = -dx[1];
		t3[0] = ey[0];
		t3[1] = ey[1];
	}
	else
	{
		t0[0] = dx[0];
		t0[1] = dx[1];
		t1[0] = ex[0];
		t1[1] = ex[1];
		t2[0] = dy[0];
		t2[1] = dy[1];
		t3[0] = ey[0];
		t3[1] = ey[1];
	}

	exp[0] = 0.0;
	for (uint32_t i = 0; i < 2; i++)
	{
		for (uint32_t j = 0; j < 2; j++)
		{
			double prod = 0.0;
			double err = 0.0;
			if (t0[i] != 0.0 && t1[j] != 0.0)
			{
				rt_dd_two_prod(t0[i], t1[j], &prod, &err);
				elen = rt_dd_grow_expansion(exp, elen, err);
				elen = rt_dd_grow_expansion(exp, elen, prod);
			}
			if (t2[i] != 0.0 && t3[j] != 0.0)
			{
				rt_dd_two_prod(t2[i], t3[j], &prod, &err);
				elen = rt_dd_grow_expansion(exp, elen, err);
				elen = rt_dd_grow_expansion(exp, elen, prod);
			}
		}
	}

	lead = exp[elen - 1];
	if (lead > 0.0)
		return 1;
	if (lead < 0.0)
		return -1;
	return 0;
}

static bool
rt_raster_exact_axis_separated(const double a[4][2],
			       const double b[4][2],
			       const double u[2],
			       const double v[2],
			       bool perp)
{
	uint32_t ia_min = 0;
	uint32_t ia_max = 0;
	uint32_t ib_min = 0;
	uint32_t ib_max = 0;

	if (u[0] == v[0] && u[1] == v[1])
		return false;

	for (uint32_t i = 1; i < 4; i++)
	{
		if (rt_raster_exact_vec_cmp(a[i], a[ia_min], u, v, perp) < 0)
			ia_min = i;
		if (rt_raster_exact_vec_cmp(a[i], a[ia_max], u, v, perp) > 0)
			ia_max = i;
		if (rt_raster_exact_vec_cmp(b[i], b[ib_min], u, v, perp) < 0)
			ib_min = i;
		if (rt_raster_exact_vec_cmp(b[i], b[ib_max], u, v, perp) > 0)
			ib_max = i;
	}

	return rt_raster_exact_vec_cmp(a[ia_max], b[ib_min], u, v, perp) < 0 ||
	       rt_raster_exact_vec_cmp(b[ib_max], a[ia_min], u, v, perp) < 0;
}

static bool
rt_raster_quads_intersect_exact(const double a[4][2], const double b[4][2])
{
	for (uint32_t i = 0; i < 4; i++)
	{
		uint32_t j = (i + 1) & 3U;
		if (rt_raster_exact_axis_separated(a, b, a[i], a[j], true))
			return false;
		if (rt_raster_exact_axis_separated(a, b, b[i], b[j], true))
			return false;
	}

	/* Handle degenerate (collinear/segment) quads by checking along nonzero edges. */
	for (uint32_t pass = 0; pass < 2; pass++)
	{
		const double (*q)[2] = pass == 0 ? a : b;
		for (uint32_t i = 0; i < 4; i++)
		{
			uint32_t j = (i + 1) & 3U;
			if (q[i][0] == q[j][0] && q[i][1] == q[j][1])
				continue;
			if (rt_raster_exact_vec_cmp(q[(i + 2) & 3U], q[i], q[i], q[j], true) == 0 &&
			    rt_raster_exact_vec_cmp(q[(i + 3) & 3U], q[i], q[i], q[j], true) == 0 &&
			    rt_raster_exact_axis_separated(a, b, q[i], q[j], false))
				return false;
		}
	}

	return true;
}

/*
 * Test whether two closed world-space parallelograms intersect using the
 * Separating Axis Theorem on their four edge normals, falling back to exact
 * Shewchuk expansions when floating-point error makes any axis borderline.
 */
static bool
rt_raster_quads_intersect(const double a[4][2],
			  const double e_a1[2],
			  const double e_a2[2],
			  const double b[4][2],
			  const double e_b1[2],
			  const double e_b2[2])
{
	const double refx = rt_raster_sat_ref(a[0][0], b[0][0]);
	const double refy = rt_raster_sat_ref(a[0][1], b[0][1]);
	const double axes[4][2] = {
	    {-e_a1[1], e_a1[0]},
	    {-e_a2[1], e_a2[0]},
	    {-e_b1[1], e_b1[0]},
	    {-e_b2[1], e_b2[0]},
	};
	bool need_exact = false;
	double det_a = fabs(e_a1[0] * e_a2[1] - e_a1[1] * e_a2[0]);
	double mag_a = (fabs(e_a1[0]) + fabs(e_a1[1])) * (fabs(e_a2[0]) + fabs(e_a2[1]));
	double det_b = fabs(e_b1[0] * e_b2[1] - e_b1[1] * e_b2[0]);
	double mag_b = (fabs(e_b1[0]) + fabs(e_b1[1])) * (fabs(e_b2[0]) + fabs(e_b2[1]));

	if (det_a <= 64.0 * DBL_EPSILON * mag_a || det_b <= 64.0 * DBL_EPSILON * mag_b)
		need_exact = true;

	for (uint32_t k = 0; k < 4; k++)
	{
		double nx = axes[k][0];
		double ny = axes[k][1];
		double amin = 0.0;
		double amax = 0.0;
		double bmin = 0.0;
		double bmax = 0.0;
		double max_mag = 0.0;
		double tol = 0.0;

		if (nx == 0.0 && ny == 0.0)
		{
			need_exact = true;
			continue;
		}

		for (uint32_t i = 0; i < 4; i++)
		{
			double pax = (a[i][0] - refx) * nx;
			double pay = (a[i][1] - refy) * ny;
			double pbx = (b[i][0] - refx) * nx;
			double pby = (b[i][1] - refy) * ny;
			double pa = pax + pay;
			double pb = pbx + pby;
			double mag = fmax(fabs(pax) + fabs(pay), fabs(pbx) + fabs(pby));

			if (mag > max_mag)
				max_mag = mag;
			if (i == 0)
			{
				amin = amax = pa;
				bmin = bmax = pb;
			}
			else
			{
				if (pa < amin)
					amin = pa;
				else if (pa > amax)
					amax = pa;
				if (pb < bmin)
					bmin = pb;
				else if (pb > bmax)
					bmax = pb;
			}
		}

		tol = 64.0 * DBL_EPSILON * max_mag + 64.0 * DBL_MIN;
		if (!isfinite(tol) || !isfinite(amin) || !isfinite(amax) || !isfinite(bmin) || !isfinite(bmax))
		{
			need_exact = true;
			continue;
		}
		if (amax < bmin - tol || bmax < amin - tol)
			return false;
		if (amax <= bmin + tol || bmax <= amin + tol)
			need_exact = true;
	}

	if (need_exact)
		return rt_raster_quads_intersect_exact(a, b);

	return true;
}

static bool
rt_raster_uv_to_cell_bounds(uint16_t width,
			    uint16_t height,
			    const double qu[4],
			    const double qv[4],
			    uint16_t *c0,
			    uint16_t *r0,
			    uint16_t *c1,
			    uint16_t *r1)
{
	double umin = qu[0];
	double umax = qu[0];
	double vmin = qv[0];
	double vmax = qv[0];

	for (uint32_t i = 1; i < 4; i++)
	{
		if (qu[i] < umin)
			umin = qu[i];
		else if (qu[i] > umax)
			umax = qu[i];
		if (qv[i] < vmin)
			vmin = qv[i];
		else if (qv[i] > vmax)
			vmax = qv[i];
	}

	/* Widen by 1 cell so inverse-transform rounding cannot drop a touching cell. */
	double clo = floor(umin) - 1.0;
	double chi = floor(umax) + 1.0;
	double rlo = floor(vmin) - 1.0;
	double rhi = floor(vmax) + 1.0;

	if (chi < 0.0 || clo >= (double)width || rhi < 0.0 || rlo >= (double)height)
		return false;

	*c0 = (clo <= 0.0) ? 0 : (uint16_t)clo;
	*c1 = (chi >= (double)(width - 1)) ? (width - 1) : (uint16_t)chi;
	*r0 = (rlo <= 0.0) ? 0 : (uint16_t)rlo;
	*r1 = (rhi >= (double)(height - 1)) ? (height - 1) : (uint16_t)rhi;
	return *c0 <= *c1 && *r0 <= *r1;
}

static bool
rt_raster_pts_to_cell_bounds(rt_raster rast,
			     double igt[6],
			     uint16_t width,
			     uint16_t height,
			     const double pts[4][2],
			     uint16_t *c0,
			     uint16_t *r0,
			     uint16_t *c1,
			     uint16_t *r1)
{
	double qu[4];
	double qv[4];

	for (uint32_t i = 0; i < 4; i++)
	{
		if (!rt_raster_geopoint_to_rasterpoint(rast, pts[i][0], pts[i][1], &qu[i], &qv[i], igt))
			return false;
		if (!isfinite(qu[i]) || !isfinite(qv[i]))
			return false;
	}

	return rt_raster_uv_to_cell_bounds(width, height, qu, qv, c0, r0, c1, r1);
}

static bool
rt_raster_row_col_bounds(const double qu[4],
			 const double qv[4],
			 uint32_t brow,
			 uint16_t bc0,
			 uint16_t bc1,
			 uint16_t *out_c0,
			 uint16_t *out_c1)
{
	double v_lo = (double)brow - 1.0;
	double v_hi = (double)brow + 2.0;
	double umin = 0.0;
	double umax = 0.0;
	bool found = false;

	for (uint32_t i = 0; i < 4; i++)
	{
		if (qv[i] >= v_lo && qv[i] <= v_hi)
		{
			double pad = 16.0 * DBL_EPSILON * fabs(qu[i]);
			double lo = qu[i] - pad;
			double hi = qu[i] + pad;
			if (!found)
			{
				umin = lo;
				umax = hi;
				found = true;
			}
			else
			{
				if (lo < umin)
					umin = lo;
				if (hi > umax)
					umax = hi;
			}
		}

		uint32_t j = (i + 1) & 3U;
		double dv = qv[j] - qv[i];
		double du = qu[j] - qu[i];
		for (uint32_t s = 0; s < 2; s++)
		{
			double v_cut = s == 0 ? v_lo : v_hi;
			if ((qv[i] < v_cut && qv[j] > v_cut) || (qv[j] < v_cut && qv[i] > v_cut))
			{
				double t = (v_cut - qv[i]) / dv;
				double u = qu[i] + t * du;
				double pad =
				    16.0 * DBL_EPSILON * (fabs(qu[i]) + fabs(du) * (1.0 + fabs(qv[i]) / fabs(dv)));
				double lo = u - pad;
				double hi = u + pad;
				if (!found)
				{
					umin = lo;
					umax = hi;
					found = true;
				}
				else
				{
					if (lo < umin)
						umin = lo;
					if (hi > umax)
						umax = hi;
				}
			}
		}
	}

	if (!found || !isfinite(umin) || !isfinite(umax))
		return false;

	double clo = floor(umin) - 1.0;
	double chi = floor(umax) + 1.0;
	if (chi < (double)bc0 || clo > (double)bc1)
		return false;

	*out_c0 = (clo <= (double)bc0) ? bc0 : (uint16_t)clo;
	*out_c1 = (chi >= (double)bc1) ? bc1 : (uint16_t)chi;
	return *out_c0 <= *out_c1;
}

static bool
rt_raster_band_cell_is_live(rt_band band, bool hasnodata, int col, int row)
{
	double val = 0.0;
	bool isnodata = false;

	if (!hasnodata)
		return true;
	if (!rt_band_get_pixel(band, col, row, &val, &isnodata))
		return false;
	return !isnodata;
}

static bool
rt_raster_intersects_live_cells(rt_raster rastA,
				rt_band bandA,
				bool hasnodataA,
				double gtA[6],
				uint16_t ac0,
				uint16_t ar0,
				uint16_t ac1,
				uint16_t ar1,
				rt_raster rastB,
				rt_band bandB,
				bool hasnodataB,
				double gtB[6],
				double igtB[6],
				uint16_t widthB,
				uint16_t heightB)
{
	double fullB[4][2];
	double eFullB1[2] = {0.0};
	double eFullB2[2] = {0.0};
	uint64_t outer_steps = 0;

	if (!hasnodataB)
		rt_raster_fill_quad(rastB, 0.0, 0.0, (double)widthB, (double)heightB, gtB, fullB, eFullB1, eFullB2);

	for (uint32_t row = ar0; row <= ar1; row++)
	{
		LW_ON_INTERRUPT(return false);

		for (uint32_t col = ac0; col <= ac1; col++)
		{
			double quadA[4][2];
			double eA1[2] = {0.0};
			double eA2[2] = {0.0};
			double qu[4] = {0.0};
			double qv[4] = {0.0};
			uint16_t bc0 = 0;
			uint16_t br0 = 0;
			uint16_t bc1 = 0;
			uint16_t br1 = 0;

			if ((outer_steps++ & 0xFFU) == 0)
				LW_ON_INTERRUPT(return false);

			if (!rt_raster_band_cell_is_live(bandA, hasnodataA, (int)col, (int)row))
				continue;

			rt_raster_fill_quad(rastA,
					    (double)col,
					    (double)row,
					    (double)(col + 1),
					    (double)(row + 1),
					    gtA,
					    quadA,
					    eA1,
					    eA2);

			if (!hasnodataB)
			{
				if (rt_raster_quads_intersect(quadA, eA1, eA2, fullB, eFullB1, eFullB2))
					return true;
				continue;
			}

			bool mapped = true;
			for (uint32_t i = 0; i < 4; i++)
			{
				if (!rt_raster_geopoint_to_rasterpoint(
					rastB, quadA[i][0], quadA[i][1], &qu[i], &qv[i], igtB) ||
				    !isfinite(qu[i]) || !isfinite(qv[i]))
				{
					mapped = false;
					break;
				}
			}
			if (!mapped || !rt_raster_uv_to_cell_bounds(widthB, heightB, qu, qv, &bc0, &br0, &bc1, &br1))
				continue;

			for (uint32_t brow = br0; brow <= br1; brow++)
			{
				uint16_t row_bc0 = 0;
				uint16_t row_bc1 = 0;

				LW_ON_INTERRUPT(return false);

				if (!rt_raster_row_col_bounds(qu, qv, brow, bc0, bc1, &row_bc0, &row_bc1))
					continue;

				for (uint32_t bcol = row_bc0; bcol <= row_bc1; bcol++)
				{
					double quadB[4][2];
					double eB1[2] = {0.0};
					double eB2[2] = {0.0};

					if (!rt_raster_band_cell_is_live(bandB, true, (int)bcol, (int)brow))
						continue;

					rt_raster_fill_quad(rastB,
							    (double)bcol,
							    (double)brow,
							    (double)(bcol + 1),
							    (double)(brow + 1),
							    gtB,
							    quadB,
							    eB1,
							    eB2);

					if (rt_raster_quads_intersect(quadA, eA1, eA2, quadB, eB1, eB2))
						return true;
				}
			}
		}
	}

	return false;
}

static double
rt_raster_intersects_est_cost(const double gtA[6],
			      uint64_t countA,
			      const double igtB[6],
			      uint16_t bc0,
			      uint16_t br0,
			      uint16_t bc1,
			      uint16_t br1)
{
	double au_c = igtB[1] * gtA[1] + igtB[2] * gtA[4];
	double av_c = igtB[4] * gtA[1] + igtB[5] * gtA[4];
	double au_r = igtB[1] * gtA[2] + igtB[2] * gtA[5];
	double av_r = igtB[4] * gtA[2] + igtB[5] * gtA[5];
	double wB = (double)(bc1 - bc0 + 1);
	double hB = (double)(br1 - br0 + 1);
	double u_span = fmin(fabs(au_c) + fabs(au_r) + 3.0, wB);
	double v_span = fmin(fabs(av_c) + fabs(av_r) + 3.0, hB);
	double det = fabs(au_c * av_r - au_r * av_c);
	double perim = fabs(au_c) + fabs(au_r) + fabs(av_c) + fabs(av_r);
	double per_cell = fmin(u_span * v_span, det + 3.0 * perim + 9.0);

	return (double)countA * (4.0 + per_cell);
}

/**
 * Return whether the rasters intersect. Errors are raised with rterror().
 *
 * @param rast1 : the first raster whose band will be tested
 * @param nband1 : the 0-based band of raster rast1 to use
 *   if value is less than zero, bands are ignored.
 *   if nband1 gte zero, nband2 must be gte zero
 * @param rast2 : the second raster whose band will be tested
 * @param nband2 : the 0-based band of raster rast2 to use
 *   if value is less than zero, bands are ignored
 *   if nband2 gte zero, nband1 must be gte zero
 *
 * @return true if the rasters intersect; false otherwise or after a reported error
 */
bool
rt_raster_intersects(rt_raster rast1, int nband1, rt_raster rast2, int nband2)
{
	LWGEOM *hull[2] = {NULL};
	GEOSGeometry *ghull[2] = {NULL};
	bool hulls_intersected = false;
	bool have_inter_bbox = false;
	double inter_pts[4][2] = {{0.0}};

	uint16_t width1;
	uint16_t height1;
	uint16_t width2;
	uint16_t height2;
	double pixarea1;
	double pixarea2;
	rt_band band1 = NULL;
	rt_band band2 = NULL;
	bool hasnodata1 = false;
	bool hasnodata2 = false;
	double gt1[6] = {0.0};
	double gt2[6] = {0.0};
	double igt1[6] = {0.0};
	double igt2[6] = {0.0};
	uint16_t c1_0 = 0;
	uint16_t r1_0 = 0;
	uint16_t c1_1 = 0;
	uint16_t r1_1 = 0;
	uint16_t c2_0 = 0;
	uint16_t r2_0 = 0;
	uint16_t c2_1 = 0;
	uint16_t r2_1 = 0;

	RASTER_DEBUG(3, "Starting");

	assert(rast1);
	assert(rast2);

	if (nband1 < 0 && nband2 < 0)
	{
		nband1 = -1;
		nband2 = -1;
	}
	else
	{
		assert(nband1 >= 0 && nband1 < rt_raster_get_num_bands(rast1));
		assert(nband2 >= 0 && nband2 < rt_raster_get_num_bands(rast2));
	}

	/* same srid */
	if (rt_raster_get_srid(rast1) != rt_raster_get_srid(rast2))
	{
		rterror("rt_raster_intersects: The two rasters provided have different SRIDs");
		return false;
	}

	/* raster extents need to intersect */
	do
	{
		GEOSContextHandle_t ctx;
		int rtn = 1;

		lwgeom_geos_init(rtinfo);
		ctx = lwgeom_geos_context();

		if ((!rt_raster_get_convex_hull(rast1, &(hull[0]))) || !hull[0])
		{
			break;
		}
		ghull[0] = (GEOSGeometry *)LWGEOM2GEOS(hull[0], 0);
		if (!ghull[0])
		{
			lwgeom_free(hull[0]);
			break;
		}

		if ((!rt_raster_get_convex_hull(rast2, &(hull[1]))) || !hull[1])
		{
			GEOSGeom_destroy_r(ctx, ghull[0]);
			lwgeom_free(hull[0]);
			break;
		}
		ghull[1] = (GEOSGeometry *)LWGEOM2GEOS(hull[1], 0);
		if (!ghull[1])
		{
			GEOSGeom_destroy_r(ctx, ghull[0]);
			lwgeom_free(hull[1]);
			lwgeom_free(hull[0]);
			break;
		}

		rtn = GEOSIntersects_r(ctx, ghull[0], ghull[1]);
		if (rtn == 1)
		{
			GEOSGeometry *ginter = GEOSIntersection_r(ctx, ghull[0], ghull[1]);
			hulls_intersected = true;
			if (ginter)
			{
				if (GEOSisEmpty_r(ctx, ginter) == 0)
				{
					LWGEOM *lwinter = GEOS2LWGEOM(ginter, 0);
					if (lwinter)
					{
						const GBOX *gbox = lwgeom_get_bbox(lwinter);
						if (gbox)
						{
							inter_pts[0][0] = gbox->xmin;
							inter_pts[0][1] = gbox->ymin;
							inter_pts[1][0] = gbox->xmax;
							inter_pts[1][1] = gbox->ymin;
							inter_pts[2][0] = gbox->xmax;
							inter_pts[2][1] = gbox->ymax;
							inter_pts[3][0] = gbox->xmin;
							inter_pts[3][1] = gbox->ymax;
							have_inter_bbox = true;
						}
						lwgeom_free(lwinter);
					}
				}
				GEOSGeom_destroy_r(ctx, ginter);
			}
		}

		for (uint32_t i = 0; i < 2; i++)
		{
			GEOSGeom_destroy_r(ctx, ghull[i]);
			lwgeom_free(hull[i]);
		}

		if (rtn != 2)
		{
			RASTER_DEBUGF(4, "convex hulls of rasters do %sintersect", rtn != 1 ? "NOT " : "");
			if (rtn != 1)
				return false;
			if (nband1 < 0)
				return true;
		}
		else
		{
			RASTER_DEBUG(4, "GEOSIntersects() returned a 2!!!!");
		}
	} while (0);

	width1 = rt_raster_get_width(rast1);
	height1 = rt_raster_get_height(rast1);
	width2 = rt_raster_get_width(rast2);
	height2 = rt_raster_get_height(rast2);

	band1 = rt_raster_get_band(rast1, nband1 < 0 ? 0 : nband1);
	if (!band1)
	{
		rterror("rt_raster_intersects: Could not get band %d of the first raster", nband1 < 0 ? 0 : nband1);
		return false;
	}
	band2 = rt_raster_get_band(rast2, nband2 < 0 ? 0 : nband2);
	if (!band2)
	{
		rterror("rt_raster_intersects: Could not get band %d of the second raster", nband2 < 0 ? 0 : nband2);
		return false;
	}

	if (nband1 >= 0)
	{
		hasnodata1 = rt_band_get_hasnodata_flag(band1);
		hasnodata2 = rt_band_get_hasnodata_flag(band2);
	}

	/* hasnodata = true and one of the two bands is isnodata */
	if ((hasnodata1 && rt_band_get_isnodata_flag(band1)) || (hasnodata2 && rt_band_get_isnodata_flag(band2)))
	{
		RASTER_DEBUG(3, "One of the two raster bands is NODATA. The two rasters do not intersect");
		return false;
	}

	if (width1 == 0 || height1 == 0 || width2 == 0 || height2 == 0)
		return false;

	rt_raster_get_geotransform_matrix(rast1, gt1);
	rt_raster_get_geotransform_matrix(rast2, gt2);
	if (!rt_raster_gt_is_finite(gt1) || !rt_raster_gt_is_finite(gt2))
		return false;
	if (rt_raster_gt_is_zero_linear(gt1) || rt_raster_gt_is_zero_linear(gt2))
		return false;

	pixarea1 = fabs(gt1[1] * gt1[5] - gt1[2] * gt1[4]);
	pixarea2 = fabs(gt2[1] * gt2[5] - gt2[2] * gt2[4]);
	if (pixarea1 == 0.0 && pixarea2 == 0.0)
		return false;

	if (!rt_raster_get_inverse_geotransform_matrix(rast1, gt1, igt1) ||
	    !rt_raster_get_inverse_geotransform_matrix(rast2, gt2, igt2))
		return false;

	if (!hasnodata1 && !hasnodata2 && hulls_intersected)
		return true;

	if (have_inter_bbox)
	{
		if (!rt_raster_pts_to_cell_bounds(
			rast1, igt1, width1, height1, inter_pts, &c1_0, &r1_0, &c1_1, &r1_1) ||
		    !rt_raster_pts_to_cell_bounds(rast2, igt2, width2, height2, inter_pts, &c2_0, &r2_0, &c2_1, &r2_1))
			return false;
	}
	else
	{
		c1_0 = 0;
		r1_0 = 0;
		c1_1 = width1 - 1;
		r1_1 = height1 - 1;
		c2_0 = 0;
		r2_0 = 0;
		c2_1 = width2 - 1;
		r2_1 = height2 - 1;
	}

	if (hasnodata1 && !hasnodata2)
		return rt_raster_intersects_live_cells(
		    rast1, band1, true, gt1, c1_0, r1_0, c1_1, r1_1, rast2, band2, false, gt2, igt2, width2, height2);

	if (!hasnodata1 && hasnodata2)
		return rt_raster_intersects_live_cells(
		    rast2, band2, true, gt2, c2_0, r2_0, c2_1, r2_1, rast1, band1, false, gt1, igt1, width1, height1);

	uint64_t count1 = (uint64_t)(c1_1 - c1_0 + 1) * (uint64_t)(r1_1 - r1_0 + 1);
	uint64_t count2 = (uint64_t)(c2_1 - c2_0 + 1) * (uint64_t)(r2_1 - r2_0 + 1);
	double cost12 = rt_raster_intersects_est_cost(gt1, count1, igt2, c2_0, r2_0, c2_1, r2_1);
	double cost21 = rt_raster_intersects_est_cost(gt2, count2, igt1, c1_0, r1_0, c1_1, r1_1);
	if (cost12 <= cost21)
		return rt_raster_intersects_live_cells(rast1,
						       band1,
						       hasnodata1,
						       gt1,
						       c1_0,
						       r1_0,
						       c1_1,
						       r1_1,
						       rast2,
						       band2,
						       hasnodata2,
						       gt2,
						       igt2,
						       width2,
						       height2);

	return rt_raster_intersects_live_cells(rast2,
					       band2,
					       hasnodata2,
					       gt2,
					       c2_0,
					       r2_0,
					       c2_1,
					       r2_1,
					       rast1,
					       band1,
					       hasnodata1,
					       gt1,
					       igt1,
					       width1,
					       height1);
}

#if POSTGIS_GEOS_VERSION >= 31400

rt_raster
rt_raster_intersection_fractions(const rt_raster rast_in, const LWGEOM *geom)
{
	rt_raster rast_out = NULL;
	rt_envelope rast_env;
	rt_band band_out = NULL;
	int band_num;
	unsigned int width, height;
	float *geos_fractions = NULL;
	GEOSGeometry *geos_geom = NULL;
	int geos_result;

	/*  Validate inputs */
	if (!rast_in || !geom)
	{
		rterror("%s: NULL input raster or geometry provided", __func__);
		return NULL;
	}

	/* Extract raster properties */
	width = rt_raster_get_width(rast_in);
	height = rt_raster_get_height(rast_in);

	if (width == 0 || height == 0)
	{
		rterror("%s: Input raster has zero width or height", __func__);
		return NULL;
	}

	/* Get the full bounding box of the raster in world coordinates */
	if (!rt_raster_get_envelope(rast_in, &rast_env))
	{
		rterror("%s: Could not determine raster envelope", __func__);
		return NULL;
	}

	/* Shallow clone a new raster with no bands */
	rast_out = rt_raster_clone(rast_in, 0);
	/*
	 * GEOSGridIntersectionFractions is declared with a float *buf output
	 * parameter in the GEOS 3.14+ C API. Keep this band PT_32BF; using
	 * PT_64BF/double would mismatch the GEOS API rather than make it safer.
	 */
	band_num = rt_raster_generate_new_band(rast_out, /* rast */
					       PT_32BF,  /* pixel type */
					       0.0,      /* initial value */
					       0,
					       0.0, /* hasnodata, nodataval */
					       0);  /* index */
	if (band_num < 0)
	{
		rt_raster_destroy(rast_out);
		rterror("Failed to create output band");
		return NULL;
	}

	/* Get a reference to the new band */
	band_out = rt_raster_get_band(rast_out, band_num);
	if (!band_out)
	{
		rt_raster_destroy(rast_out);
		rterror("Failed to create output band");
		return NULL;
	}
	if (rt_pixtype_size(PT_32BF) != (int)sizeof(*geos_fractions))
	{
		rt_raster_destroy(rast_out);
		rterror("%s: PT_32BF size does not match GEOS float buffer", __func__);
		return NULL;
	}
	geos_fractions = rt_band_get_data(band_out);
	assert(geos_fractions != NULL);

	/* Prepare for GEOS call */
	/* Initialize GEOS to handle notices and errors */
	lwgeom_geos_init(rtinfo);

	/* Convert the PostGIS LWGEOM into a GEOS-compatible geometry */
	/* Note: lwgeom_to_geos is a common function within PostGIS for this task */
	geos_geom = LWGEOM2GEOS(geom, 0);
	if (!geos_geom)
	{
		rt_raster_destroy(rast_out);
		rterror("%s: Could not convert LWGEOM to GEOSGeometry", __func__);
		return NULL;
	}

	/* Call the core GEOS function */
	geos_result = GEOSGridIntersectionFractions_r(lwgeom_geos_context(),
						      geos_geom,
						      rast_env.MinX,
						      rast_env.MinY,
						      rast_env.MaxX,
						      rast_env.MaxY,
						      width,
						      height,
						      geos_fractions);

	/* The GEOS geometry is no longer needed after this call, so we can clean it up */
	GEOSGeom_destroy_r(lwgeom_geos_context(), geos_geom);

	/* Check if the GEOS function executed successfully (it returns 1 on success) */
	if (geos_result != 1)
	{
		rt_raster_destroy(rast_out);
		rterror("%s: GEOSGridIntersectionFractions call failed", __func__);
		return NULL;
	}

	return rast_out; /* Return the newly created raster and band*/
}
#endif /* POSTGIS_GEOS_VERSION >= 31400 */

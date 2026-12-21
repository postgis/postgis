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
 * Copyright (C) 2001-2005 Refractions Research Inc.
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 **********************************************************************/

#include "postgres.h"
#include "funcapi.h"
#include "fmgr.h"
#include "miscadmin.h"
#include "liblwgeom.h"
#include "liblwgeom_internal.h" /* For FP comparators. */
#include "lwgeom_pg.h"
#include "math.h"
#include "lwgeom_itree.h"
#include "lwtree.h"

#include "access/htup_details.h"
#include "storage/shmem.h" /* mul_size on PostgreSQL 14 */

/* Prototypes */
Datum LWGEOM_simplify2d(PG_FUNCTION_ARGS);
Datum LWGEOM_SetEffectiveArea(PG_FUNCTION_ARGS);
Datum LWGEOM_line_interpolate_point(PG_FUNCTION_ARGS);
Datum ST_LineCrossingDirection(PG_FUNCTION_ARGS);
Datum ST_Drape(PG_FUNCTION_ARGS);
Datum ST_MinimumBoundingRadius(PG_FUNCTION_ARGS);
Datum ST_MinimumBoundingCircle(PG_FUNCTION_ARGS);
Datum ST_MaximumInscribedRectangle(PG_FUNCTION_ARGS);
Datum ST_3DCentroid(PG_FUNCTION_ARGS);
Datum ST_GeometricMedian(PG_FUNCTION_ARGS);
Datum ST_GeometricMedoid(PG_FUNCTION_ARGS);
Datum ST_IsPolygonCCW(PG_FUNCTION_ARGS);
Datum ST_IsPolygonCW(PG_FUNCTION_ARGS);

/***********************************************************************
 * Simple Douglas-Peucker line simplification.
 * No checks are done to avoid introduction of self-intersections.
 * No topology relations are considered.
 *
 * --strk@kbt.io;
 ***********************************************************************/

PG_FUNCTION_INFO_V1(LWGEOM_simplify2d);
Datum
LWGEOM_simplify2d(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom = PG_GETARG_GSERIALIZED_P_COPY(0);
	double dist = PG_GETARG_FLOAT8(1);
	GSERIALIZED *result;
	int type = gserialized_get_type(geom);
	LWGEOM *in;
	bool preserve_collapsed = false;
	int modified = LW_FALSE;

	/* Can't simplify points! */
	if (type == POINTTYPE || type == MULTIPOINTTYPE)
		PG_RETURN_POINTER(geom);

	/* Handle optional argument to preserve collapsed features */
	if ((PG_NARGS() > 2) && (!PG_ARGISNULL(2)))
		preserve_collapsed = PG_GETARG_BOOL(2);

	in = lwgeom_from_gserialized(geom);

	modified = lwgeom_simplify_in_place(in, dist, preserve_collapsed);
	if (!modified)
		PG_RETURN_POINTER(geom);

	if (!in || lwgeom_is_empty(in))
		PG_RETURN_NULL();

	result = geometry_serialize(in);
	PG_RETURN_POINTER(result);
}

PG_FUNCTION_INFO_V1(LWGEOM_SetEffectiveArea);
Datum
LWGEOM_SetEffectiveArea(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom = PG_GETARG_GSERIALIZED_P(0);
	GSERIALIZED *result;
	int type = gserialized_get_type(geom);
	LWGEOM *in;
	LWGEOM *out;
	double area = 0;
	int set_area = 0;

	if (type == POINTTYPE || type == MULTIPOINTTYPE)
		PG_RETURN_POINTER(geom);

	if ((PG_NARGS() > 1) && (!PG_ARGISNULL(1)))
		area = PG_GETARG_FLOAT8(1);

	if ((PG_NARGS() > 2) && (!PG_ARGISNULL(2)))
		set_area = PG_GETARG_INT32(2);

	in = lwgeom_from_gserialized(geom);

	out = lwgeom_set_effective_area(in, set_area, area);
	if (!out)
		PG_RETURN_NULL();

	/* COMPUTE_BBOX TAINTING */
	if (in->bbox)
		lwgeom_add_bbox(out);

	result = geometry_serialize(out);
	lwgeom_free(out);
	PG_FREE_IF_COPY(geom, 0);
	PG_RETURN_POINTER(result);
}

PG_FUNCTION_INFO_V1(LWGEOM_ChaikinSmoothing);
Datum
LWGEOM_ChaikinSmoothing(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom = PG_GETARG_GSERIALIZED_P(0);
	GSERIALIZED *result;
	int type = gserialized_get_type(geom);
	LWGEOM *in;
	LWGEOM *out;
	int preserve_endpoints = 1;
	int n_iterations = 1;

	if (type == POINTTYPE || type == MULTIPOINTTYPE)
		PG_RETURN_POINTER(geom);

	if ((PG_NARGS() > 1) && (!PG_ARGISNULL(1)))
		n_iterations = PG_GETARG_INT32(1);

	if (n_iterations < 1 || n_iterations > 5)
		elog(ERROR, "Number of iterations must be between 1 and 5 : %s", __func__);

	if ((PG_NARGS() > 2) && (!PG_ARGISNULL(2)))
	{
		if (PG_GETARG_BOOL(2))
			preserve_endpoints = 1;
		else
			preserve_endpoints = 0;
	}

	in = lwgeom_from_gserialized(geom);

	out = lwgeom_chaikin(in, n_iterations, preserve_endpoints);
	if (!out)
		PG_RETURN_NULL();

	/* COMPUTE_BBOX TAINTING */
	if (in->bbox)
		lwgeom_add_bbox(out);

	result = geometry_serialize(out);
	lwgeom_free(out);
	PG_FREE_IF_COPY(geom, 0);
	PG_RETURN_POINTER(result);
}

PG_FUNCTION_INFO_V1(LWGEOM_CatmullRomSmoothing);
Datum
LWGEOM_CatmullRomSmoothing(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom = PG_GETARG_GSERIALIZED_P(0);
	GSERIALIZED *result;
	int type = gserialized_get_type(geom);
	LWGEOM *in, *out;
	int n_segments = 5;

	if (type == POINTTYPE || type == MULTIPOINTTYPE)
		PG_RETURN_POINTER(geom);

	if ((PG_NARGS() > 1) && (!PG_ARGISNULL(1)))
		n_segments = PG_GETARG_INT32(1);

	if (n_segments < 2 || n_segments > 100)
		elog(ERROR, "nSegments must be between 2 and 100: %s", __func__);

	in = lwgeom_from_gserialized(geom);
	out = lwgeom_catmull_rom(in, n_segments);
	if (!out)
		PG_RETURN_NULL();

	/* COMPUTE_BBOX TAINTING */
	if (in->bbox)
		lwgeom_add_bbox(out);

	result = geometry_serialize(out);
	lwgeom_free(out);
	PG_FREE_IF_COPY(geom, 0);
	PG_RETURN_POINTER(result);
}

/***********************************************************************
 * --strk@kbt.io;
 ***********************************************************************/

/***********************************************************************
 * Interpolate a point along a line, useful for Geocoding applications
 * SELECT line_interpolate_point( 'LINESTRING( 0 0, 2 2'::geometry, .5 )
 * returns POINT( 1 1 ).
 ***********************************************************************/
PG_FUNCTION_INFO_V1(LWGEOM_line_interpolate_point);
Datum
LWGEOM_line_interpolate_point(PG_FUNCTION_ARGS)
{
	GSERIALIZED *gser = PG_GETARG_GSERIALIZED_P(0);
	GSERIALIZED *result;
	double distance_fraction = PG_GETARG_FLOAT8(1);
	int repeat = PG_NARGS() > 2 && PG_GETARG_BOOL(2);
	int32_t srid = gserialized_get_srid(gser);
	LWLINE *lwline;
	LWGEOM *lwresult;
	POINTARRAY *opa;

	if (distance_fraction < 0 || distance_fraction > 1)
	{
		elog(ERROR, "line_interpolate_point: 2nd arg isn't within [0,1]");
		PG_FREE_IF_COPY(gser, 0);
		PG_RETURN_NULL();
	}

	if (gserialized_get_type(gser) != LINETYPE)
	{
		elog(ERROR, "line_interpolate_point: 1st arg isn't a line");
		PG_FREE_IF_COPY(gser, 0);
		PG_RETURN_NULL();
	}

	lwline = lwgeom_as_lwline(lwgeom_from_gserialized(gser));
	opa = lwline_interpolate_points(lwline, distance_fraction, repeat);

	lwgeom_free(lwline_as_lwgeom(lwline));
	PG_FREE_IF_COPY(gser, 0);

	if (opa->npoints <= 1)
	{
		lwresult = lwpoint_as_lwgeom(lwpoint_construct(srid, NULL, opa));
	}
	else
	{
		lwresult = lwmpoint_as_lwgeom(lwmpoint_construct(srid, opa));
	}

	result = geometry_serialize(lwresult);
	lwgeom_free(lwresult);

	PG_RETURN_POINTER(result);
}

/***********************************************************************
 * Interpolate a point along a line 3D version
 * --vincent.mora@oslandia.com;
 ***********************************************************************/

Datum ST_3DLineInterpolatePoint(PG_FUNCTION_ARGS);

PG_FUNCTION_INFO_V1(ST_3DLineInterpolatePoint);
Datum
ST_3DLineInterpolatePoint(PG_FUNCTION_ARGS)
{
	GSERIALIZED *gser = PG_GETARG_GSERIALIZED_P(0);
	GSERIALIZED *result;
	double distance = PG_GETARG_FLOAT8(1);
	LWLINE *line;
	LWGEOM *geom;
	LWPOINT *point;

	if (distance < 0 || distance > 1)
	{
		elog(ERROR, "line_interpolate_point: 2nd arg isn't within [0,1]");
		PG_RETURN_NULL();
	}

	if (gserialized_get_type(gser) != LINETYPE)
	{
		elog(ERROR, "line_interpolate_point: 1st arg isn't a line");
		PG_RETURN_NULL();
	}

	geom = lwgeom_from_gserialized(gser);
	line = lwgeom_as_lwline(geom);

	point = lwline_interpolate_point_3d(line, distance);

	lwgeom_free(geom);
	PG_FREE_IF_COPY(gser, 0);

	result = geometry_serialize(lwpoint_as_lwgeom(point));
	lwpoint_free(point);

	PG_RETURN_POINTER(result);
}

/***********************************************************************
 * --jsunday@rochgrp.com;
 ***********************************************************************/

/***********************************************************************
 *
 *  Grid application function for postgis.
 *
 *  WHAT IS
 *  -------
 *
 *  This is a grid application function for postgis.
 *  You use it to stick all of a geometry points to
 *  a custom grid defined by its origin and cell size
 *  in geometry units.
 *
 *  Points reduction is obtained by collapsing all
 *  consecutive points falling on the same grid node and
 *  removing all consecutive segments S1,S2 having
 *  S2.startpoint = S1.endpoint and S2.endpoint = S1.startpoint.
 *
 *  ISSUES
 *  ------
 *
 *  Only 2D is contemplated in grid application.
 *
 *  Consecutive coincident segments removal does not work
 *  on first/last segments (They are not considered consecutive).
 *
 *  Grid application occurs on a geometry subobject basis, thus no
 *  points reduction occurs for multipoint geometries.
 *
 *  USAGE TIPS
 *  ----------
 *
 *  Run like this:
 *
 *     SELECT SnapToGrid(<geometry>, <originX>, <originY>, <sizeX>, <sizeY>);
 *
 *     Grid cells are not visible on a screen as long as the screen
 *     point size is equal or bigger then the grid cell size.
 *     This assumption may be used to reduce the number of points in
 *     a map for a given display scale.
 *
 *     Keeping multiple resolution versions of the same data may be used
 *     in conjunction with MINSCALE/MAXSCALE keywords of mapserv to speed
 *     up rendering.
 *
 *     Check also the use of DP simplification to reduce grid visibility.
 *     I'm still researching about the relationship between grid size and
 *     DP epsilon values - please tell me if you know more about this.
 *
 *
 * --strk@kbt.io;
 *
 ***********************************************************************/

#define CHECK_RING_IS_CLOSE
#define SAMEPOINT(a, b) ((a)->x == (b)->x && (a)->y == (b)->y)

/* Forward declarations */
Datum LWGEOM_snaptogrid(PG_FUNCTION_ARGS);
Datum LWGEOM_snaptogrid_pointoff(PG_FUNCTION_ARGS);

PG_FUNCTION_INFO_V1(LWGEOM_snaptogrid);
Datum
LWGEOM_snaptogrid(PG_FUNCTION_ARGS)
{
	LWGEOM *in_lwgeom;
	GSERIALIZED *out_geom = NULL;
	LWGEOM *out_lwgeom;
	gridspec grid;

	GSERIALIZED *in_geom = PG_GETARG_GSERIALIZED_P(0);

	/* Set grid values to zero to start */
	memset(&grid, 0, sizeof(gridspec));

	grid.ipx = PG_GETARG_FLOAT8(1);
	grid.ipy = PG_GETARG_FLOAT8(2);
	grid.xsize = PG_GETARG_FLOAT8(3);
	grid.ysize = PG_GETARG_FLOAT8(4);

	/* Return input geometry if input geometry is empty */
	if (gserialized_is_empty(in_geom))
	{
		PG_RETURN_POINTER(in_geom);
	}

	/* Return input geometry if input grid is meaningless */
	if (grid.xsize == 0 && grid.ysize == 0 && grid.zsize == 0 && grid.msize == 0)
	{
		PG_RETURN_POINTER(in_geom);
	}

	in_lwgeom = lwgeom_from_gserialized(in_geom);

	POSTGIS_DEBUGF(3, "SnapToGrid got a %s", lwtype_name(in_lwgeom->type));

	out_lwgeom = lwgeom_grid(in_lwgeom, &grid);
	if (out_lwgeom == NULL)
		PG_RETURN_NULL();

	/* COMPUTE_BBOX TAINTING */
	if (in_lwgeom->bbox)
		lwgeom_refresh_bbox(out_lwgeom);

	POSTGIS_DEBUGF(3, "SnapToGrid made a %s", lwtype_name(out_lwgeom->type));

	out_geom = geometry_serialize(out_lwgeom);

	PG_RETURN_POINTER(out_geom);
}

#if POSTGIS_DEBUG_LEVEL >= 4
/* Print grid using given reporter */
static void
grid_print(const gridspec *grid)
{
	lwpgnotice("GRID(%g %g %g %g, %g %g %g %g)",
		   grid->ipx,
		   grid->ipy,
		   grid->ipz,
		   grid->ipm,
		   grid->xsize,
		   grid->ysize,
		   grid->zsize,
		   grid->msize);
}
#endif

PG_FUNCTION_INFO_V1(LWGEOM_snaptogrid_pointoff);
Datum
LWGEOM_snaptogrid_pointoff(PG_FUNCTION_ARGS)
{
	GSERIALIZED *in_geom, *in_point;
	LWGEOM *in_lwgeom;
	LWPOINT *in_lwpoint;
	GSERIALIZED *out_geom = NULL;
	LWGEOM *out_lwgeom;
	gridspec grid;
	/* BOX3D box3d; */
	POINT4D offsetpoint;

	in_geom = PG_GETARG_GSERIALIZED_P(0);

	/* Return input geometry if input geometry is empty */
	if (gserialized_is_empty(in_geom))
	{
		PG_RETURN_POINTER(in_geom);
	}

	in_point = PG_GETARG_GSERIALIZED_P(1);
	in_lwpoint = lwgeom_as_lwpoint(lwgeom_from_gserialized(in_point));
	if (in_lwpoint == NULL)
	{
		lwpgerror("Offset geometry must be a point");
	}

	grid.xsize = PG_GETARG_FLOAT8(2);
	grid.ysize = PG_GETARG_FLOAT8(3);
	grid.zsize = PG_GETARG_FLOAT8(4);
	grid.msize = PG_GETARG_FLOAT8(5);

	/* Take offsets from point geometry */
	getPoint4d_p(in_lwpoint->point, 0, &offsetpoint);
	grid.ipx = offsetpoint.x;
	grid.ipy = offsetpoint.y;
	grid.ipz = lwgeom_has_z((LWGEOM *)in_lwpoint) ? offsetpoint.z : 0;
	grid.ipm = lwgeom_has_m((LWGEOM *)in_lwpoint) ? offsetpoint.m : 0;

#if POSTGIS_DEBUG_LEVEL >= 4
	grid_print(&grid);
#endif

	/* Return input geometry if input grid is meaningless */
	if (grid.xsize == 0 && grid.ysize == 0 && grid.zsize == 0 && grid.msize == 0)
	{
		PG_RETURN_POINTER(in_geom);
	}

	in_lwgeom = lwgeom_from_gserialized(in_geom);

	POSTGIS_DEBUGF(3, "SnapToGrid got a %s", lwtype_name(in_lwgeom->type));

	out_lwgeom = lwgeom_grid(in_lwgeom, &grid);
	if (out_lwgeom == NULL)
		PG_RETURN_NULL();

	/* COMPUTE_BBOX TAINTING */
	if (in_lwgeom->bbox)
	{
		lwgeom_refresh_bbox(out_lwgeom);
	}

	POSTGIS_DEBUGF(3, "SnapToGrid made a %s", lwtype_name(out_lwgeom->type));

	out_geom = geometry_serialize(out_lwgeom);

	PG_RETURN_POINTER(out_geom);
}

/*
** crossingDirection(line1, line2)
**
** Determines crossing direction of line2 relative to line1.
** Only accepts LINESTRING as parameters!
*/
PG_FUNCTION_INFO_V1(ST_LineCrossingDirection);
Datum
ST_LineCrossingDirection(PG_FUNCTION_ARGS)
{
	int type1, type2, rv;
	LWLINE *l1 = NULL;
	LWLINE *l2 = NULL;
	GSERIALIZED *geom1 = PG_GETARG_GSERIALIZED_P(0);
	GSERIALIZED *geom2 = PG_GETARG_GSERIALIZED_P(1);

	gserialized_error_if_srid_mismatch(geom1, geom2, __func__);

	type1 = gserialized_get_type(geom1);
	type2 = gserialized_get_type(geom2);

	if (type1 != LINETYPE || type2 != LINETYPE)
	{
		elog(ERROR, "This function only accepts LINESTRING as arguments.");
		PG_RETURN_NULL();
	}

	l1 = lwgeom_as_lwline(lwgeom_from_gserialized(geom1));
	l2 = lwgeom_as_lwline(lwgeom_from_gserialized(geom2));

	rv = lwline_crossing_direction(l1, l2);

	PG_FREE_IF_COPY(geom1, 0);
	PG_FREE_IF_COPY(geom2, 1);

	PG_RETURN_INT32(rv);
}

/***********************************************************************
 * --strk@kbt.io
 ***********************************************************************/

Datum LWGEOM_line_substring(PG_FUNCTION_ARGS);

PG_FUNCTION_INFO_V1(LWGEOM_line_substring);
Datum
LWGEOM_line_substring(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom = PG_GETARG_GSERIALIZED_P(0);
	double from = PG_GETARG_FLOAT8(1);
	double to = PG_GETARG_FLOAT8(2);
	LWGEOM *olwgeom;
	POINTARRAY *ipa, *opa;
	GSERIALIZED *ret;
	int type = gserialized_get_type(geom);

	if (from < 0 || from > 1)
	{
		elog(ERROR, "line_interpolate_point: 2nd arg isn't within [0,1]");
		PG_RETURN_NULL();
	}

	if (to < 0 || to > 1)
	{
		elog(ERROR, "line_interpolate_point: 3rd arg isn't within [0,1]");
		PG_RETURN_NULL();
	}

	if (from > to)
	{
		elog(ERROR, "2nd arg must be smaller then 3rd arg");
		PG_RETURN_NULL();
	}

	if (type == LINETYPE)
	{
		LWLINE *iline = lwgeom_as_lwline(lwgeom_from_gserialized(geom));

		if (lwgeom_is_empty((LWGEOM *)iline))
		{
			/* TODO return empty line */
			lwline_release(iline);
			PG_FREE_IF_COPY(geom, 0);
			PG_RETURN_NULL();
		}

		ipa = iline->points;

		opa = ptarray_substring(ipa, from, to, 0);

		if (opa->npoints == 1) /* Point returned */
			olwgeom = (LWGEOM *)lwpoint_construct(iline->srid, NULL, opa);
		else
			olwgeom = (LWGEOM *)lwline_construct(iline->srid, NULL, opa);
	}
	else if (type == MULTILINETYPE)
	{
		LWMLINE *iline;
		uint32_t i = 0, g = 0;
		int homogeneous = LW_TRUE;
		LWGEOM **geoms = NULL;
		double length = 0.0, sublength = 0.0, minprop = 0.0, maxprop = 0.0;

		iline = lwgeom_as_lwmline(lwgeom_from_gserialized(geom));

		if (lwgeom_is_empty((LWGEOM *)iline))
		{
			/* TODO return empty collection */
			lwmline_release(iline);
			PG_FREE_IF_COPY(geom, 0);
			PG_RETURN_NULL();
		}

		/* Calculate the total length of the mline */
		for (i = 0; i < iline->ngeoms; i++)
		{
			LWLINE *subline = (LWLINE *)iline->geoms[i];
			if (subline->points && subline->points->npoints > 1)
				length += ptarray_length_2d(subline->points);
		}

		geoms = lwalloc(sizeof(LWGEOM *) * iline->ngeoms);

		/* Slice each sub-geometry of the multiline */
		for (i = 0; i < iline->ngeoms; i++)
		{
			LWLINE *subline = (LWLINE *)iline->geoms[i];
			double subfrom = 0.0, subto = 0.0;

			if (subline->points && subline->points->npoints > 1)
				sublength += ptarray_length_2d(subline->points);

			/* Calculate proportions for this subline */
			minprop = maxprop;
			maxprop = sublength / length;

			/* This subline doesn't reach the lowest proportion requested
			   or is beyond the highest proporton */
			if (from > maxprop || to < minprop)
				continue;

			if (from <= minprop)
				subfrom = 0.0;
			if (to >= maxprop)
				subto = 1.0;

			if (from > minprop && from <= maxprop)
				subfrom = (from - minprop) / (maxprop - minprop);

			if (to < maxprop && to >= minprop)
				subto = (to - minprop) / (maxprop - minprop);

			opa = ptarray_substring(subline->points, subfrom, subto, 0);
			if (opa && opa->npoints > 0)
			{
				if (opa->npoints == 1) /* Point returned */
				{
					geoms[g] = (LWGEOM *)lwpoint_construct(SRID_UNKNOWN, NULL, opa);
					homogeneous = LW_FALSE;
				}
				else
				{
					geoms[g] = (LWGEOM *)lwline_construct(SRID_UNKNOWN, NULL, opa);
				}
				g++;
			}
		}
		/* If we got any points, we need to return a GEOMETRYCOLLECTION */
		if (!homogeneous)
			type = COLLECTIONTYPE;

		olwgeom = (LWGEOM *)lwcollection_construct(type, iline->srid, NULL, g, geoms);
	}
	else
	{
		elog(ERROR, "line_substring: 1st arg isn't a line");
		PG_RETURN_NULL();
	}

	ret = geometry_serialize(olwgeom);
	lwgeom_free(olwgeom);
	PG_FREE_IF_COPY(geom, 0);
	PG_RETURN_POINTER(ret);
}

Datum ST_3DLineSubstring(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_3DLineSubstring);
Datum
ST_3DLineSubstring(PG_FUNCTION_ARGS)
{
	double from = PG_GETARG_FLOAT8(1);
	double to = PG_GETARG_FLOAT8(2);
	GSERIALIZED *input, *output;
	LWGEOM *line, *slice;
	uint8_t type;

	if (!isfinite(from) || from < 0 || from > 1)
		elog(ERROR, "line_substring: 2nd arg isn't within [0,1]");
	if (!isfinite(to) || to < 0 || to > 1)
		elog(ERROR, "line_substring: 3rd arg isn't within [0,1]");
	if (from > to)
		elog(ERROR, "line_substring: start fraction must not exceed end fraction");

	input = PG_GETARG_GSERIALIZED_P(0);
	type = gserialized_get_type(input);
	if (type != LINETYPE && type != MULTILINETYPE)
		elog(ERROR, "line_substring: 1st arg isn't a line");
	if (gserialized_is_empty(input))
	{
		PG_FREE_IF_COPY(input, 0);
		PG_RETURN_NULL();
	}

	line = lwgeom_from_gserialized(input);
	slice = lwgeom_substring_3d(line, from, to);
	if (!slice)
	{
		CHECK_FOR_INTERRUPTS();
		elog(ERROR, "line_substring: could not resolve chainage");
	}
	output = geometry_serialize(slice);
	lwgeom_free(slice);
	lwgeom_free(line);
	PG_FREE_IF_COPY(input, 0);
	PG_RETURN_POINTER(output);
}

/**********************************************************************
 *
 * ST_MinimumBoundingRadius
 *
 **********************************************************************/

PG_FUNCTION_INFO_V1(ST_MinimumBoundingRadius);
Datum
ST_MinimumBoundingRadius(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom;
	LWGEOM *input;
	LWBOUNDINGCIRCLE *mbc = NULL;
	LWGEOM *lwcenter;
	GSERIALIZED *center;
	TupleDesc resultTupleDesc;
	HeapTuple resultTuple;
	Datum result;
	Datum result_values[2];
	bool result_is_null[2];
	double radius = 0;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	geom = PG_GETARG_GSERIALIZED_P(0);

	/* Empty geometry?  Return POINT EMPTY with zero radius */
	if (gserialized_is_empty(geom))
	{
		lwcenter = (LWGEOM *)lwpoint_construct_empty(gserialized_get_srid(geom), LW_FALSE, LW_FALSE);
	}
	else
	{
		input = lwgeom_from_gserialized(geom);
		mbc = lwgeom_calculate_mbc(input);

		if (!(mbc && mbc->center))
		{
			lwpgerror("Error calculating minimum bounding circle.");
			lwgeom_free(input);
			PG_RETURN_NULL();
		}

		lwcenter = (LWGEOM *)lwpoint_make2d(input->srid, mbc->center->x, mbc->center->y);
		radius = mbc->radius;

		lwboundingcircle_destroy(mbc);
		lwgeom_free(input);
	}

	center = geometry_serialize(lwcenter);
	lwgeom_free(lwcenter);

	get_call_result_type(fcinfo, NULL, &resultTupleDesc);
	BlessTupleDesc(resultTupleDesc);

	result_values[0] = PointerGetDatum(center);
	result_is_null[0] = false;
	result_values[1] = Float8GetDatum(radius);
	result_is_null[1] = false;

	resultTuple = heap_form_tuple(resultTupleDesc, result_values, result_is_null);

	result = HeapTupleGetDatum(resultTuple);

	PG_RETURN_DATUM(result);
}

/**********************************************************************
 *
 * ST_MinimumBoundingCircle
 *
 **********************************************************************/

PG_FUNCTION_INFO_V1(ST_MinimumBoundingCircle);
Datum
ST_MinimumBoundingCircle(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom;
	LWGEOM *input;
	LWBOUNDINGCIRCLE *mbc = NULL;
	LWGEOM *lwcircle;
	GSERIALIZED *center;
	int segs_per_quarter;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	geom = PG_GETARG_GSERIALIZED_P(0);
	segs_per_quarter = PG_GETARG_INT32(1);

	/* Empty geometry? Return POINT EMPTY */
	if (gserialized_is_empty(geom))
	{
		lwcircle = (LWGEOM *)lwpoint_construct_empty(gserialized_get_srid(geom), LW_FALSE, LW_FALSE);
	}
	else
	{
		input = lwgeom_from_gserialized(geom);
		mbc = lwgeom_calculate_mbc(input);

		if (!(mbc && mbc->center))
		{
			lwpgerror("Error calculating minimum bounding circle.");
			lwgeom_free(input);
			PG_RETURN_NULL();
		}

		/* Zero radius? Return a point. */
		if (mbc->radius == 0)
			lwcircle = lwpoint_as_lwgeom(lwpoint_make2d(input->srid, mbc->center->x, mbc->center->y));
		else
			lwcircle = lwpoly_as_lwgeom(lwpoly_construct_circle(
			    input->srid, mbc->center->x, mbc->center->y, mbc->radius, segs_per_quarter, LW_TRUE));

		lwboundingcircle_destroy(mbc);
		lwgeom_free(input);
	}

	center = geometry_serialize(lwcircle);
	lwgeom_free(lwcircle);

	PG_RETURN_POINTER(center);
}

PG_FUNCTION_INFO_V1(ST_3DCentroid);
Datum
ST_3DCentroid(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom = PG_GETARG_GSERIALIZED_P(0);
	LWGEOM *input = lwgeom_from_gserialized(geom);
	LWPOINT *point = lwgeom_centroid_3d(input);
	GSERIALIZED *result;

	lwgeom_free(input);
	PG_FREE_IF_COPY(geom, 0);
	if (!point)
	{
		CHECK_FOR_INTERRUPTS();
		lwpgerror("Error computing 3D centroid");
		PG_RETURN_NULL();
	}
	result = geometry_serialize(lwpoint_as_lwgeom(point));
	lwpoint_free(point);
	PG_RETURN_POINTER(result);
}

PG_FUNCTION_INFO_V1(ST_GeometricMedoid);
Datum
ST_GeometricMedoid(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom = PG_GETARG_GSERIALIZED_P(0);
	LWGEOM *input = lwgeom_from_gserialized(geom);
	LWCOLLECTION *collection;
	GSERIALIZED *result;
	const bool has_z = lwgeom_has_z(input);
	/* The 2D and 3D distance routines use different initial bounds. */
	const double no_distance = has_z ? DBL_MAX : FLT_MAX;
	double *totals;
	LWGEOM **members;
	uint32_t n = 0;
	uint32_t best = 0;

	if (lwgeom_is_empty(input))
	{
		lwgeom_free(input);
		PG_FREE_IF_COPY(geom, 0);
		PG_RETURN_NULL();
	}

	/* Treat unitary inputs, including surfaces with patches, as ST_GeometryN does. */
	if (lwgeom_is_unitary(input))
	{
		lwgeom_free(input);
		PG_RETURN_POINTER(geom);
	}

	collection = lwgeom_as_lwcollection(input);
	members = palloc(mul_size(sizeof(*members), collection->ngeoms));
	for (uint32_t i = 0; i < collection->ngeoms; i++)
	{
		if (!lwgeom_is_empty(collection->geoms[i]))
			members[n++] = collection->geoms[i];
	}

	/* Add each distance to both totals instead of storing a distance matrix. */
	totals = palloc0(mul_size(sizeof(*totals), n));
	for (uint32_t i = 0; i < n; i++)
	{
		for (uint32_t j = i + 1; j < n; j++)
		{
			double distance;

			CHECK_FOR_INTERRUPTS();
			distance = has_z ? lwgeom_mindistance3d(members[i], members[j])
					 : lwgeom_mindistance2d(members[i], members[j]);
			if (!(distance < no_distance))
				lwpgerror("Could not compute distance between collection members");
			totals[i] += distance;
			totals[j] += distance;
		}
		/* Earlier rows already added the distances to members before i.
		 * The total for i is now complete. A tie keeps the first member. */
		if (totals[i] < totals[best])
			best = i;
	}

	members[best]->srid = input->srid;
	result = geometry_serialize(members[best]);
	pfree(totals);
	pfree(members);
	lwgeom_free(input);
	PG_FREE_IF_COPY(geom, 0);
	PG_RETURN_POINTER(result);
}

/**********************************************************************
 *
 * ST_GeometricMedian
 *
 **********************************************************************/

PG_FUNCTION_INFO_V1(ST_GeometricMedian);
Datum
ST_GeometricMedian(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom;
	GSERIALIZED *result;
	LWGEOM *input;
	LWPOINT *lwresult;
	static const double min_default_tolerance = 1e-8;
	double tolerance = min_default_tolerance;
	bool compute_tolerance_from_box;
	bool fail_if_not_converged;
	int max_iter;

	/* Read and validate our input arguments */
	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	compute_tolerance_from_box = PG_ARGISNULL(1);

	if (!compute_tolerance_from_box)
	{
		tolerance = PG_GETARG_FLOAT8(1);
		if (tolerance < 0)
		{
			lwpgerror("Tolerance must be positive.");
			PG_RETURN_NULL();
		}
	}

	max_iter = PG_ARGISNULL(2) ? -1 : PG_GETARG_INT32(2);
	fail_if_not_converged = PG_ARGISNULL(3) ? LW_FALSE : PG_GETARG_BOOL(3);

	if (max_iter < 0)
	{
		lwpgerror("Maximum iterations must be positive.");
		PG_RETURN_NULL();
	}

	/* OK, inputs are valid. */
	geom = PG_GETARG_GSERIALIZED_P(0);
	input = lwgeom_from_gserialized(geom);

	if (compute_tolerance_from_box)
	{
		/* Compute a default tolerance based on the smallest dimension
		 * of the geometry's bounding box.
		 */
		static const double tolerance_coefficient = 1e-6;
		const GBOX *box = lwgeom_get_bbox(input);

		if (box)
		{
			double min_dim = FP_MIN(box->xmax - box->xmin, box->ymax - box->ymin);
			if (lwgeom_has_z(input))
				min_dim = FP_MIN(min_dim, box->zmax - box->zmin);

			/* Apply a lower bound to the computed default tolerance to
			 * avoid a tolerance of zero in the case of collinear
			 * points.
			 */
			tolerance = FP_MAX(min_default_tolerance, tolerance_coefficient * min_dim);
		}
	}

	lwresult = lwgeom_median(input, tolerance, max_iter, fail_if_not_converged);
	lwgeom_free(input);

	if (!lwresult)
	{
		/* Preserve the original cancellation instead of masking it as a median error. */
		CHECK_FOR_INTERRUPTS();
		lwpgerror("Error computing geometric median.");
		PG_RETURN_NULL();
	}

	result = geometry_serialize(lwpoint_as_lwgeom(lwresult));

	PG_RETURN_POINTER(result);
}

/**********************************************************************
 *
 * ST_IsPolygonCW
 *
 **********************************************************************/

PG_FUNCTION_INFO_V1(ST_IsPolygonCW);
Datum
ST_IsPolygonCW(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom;
	LWGEOM *lwgeom;
	bool is_cw;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	geom = PG_GETARG_GSERIALIZED_P(0);
	lwgeom = lwgeom_from_gserialized(geom);
	is_cw = lwgeom_has_orientation(lwgeom, LW_CLOCKWISE);
	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 0);
	PG_RETURN_BOOL(is_cw);
}

/**********************************************************************
 *
 * ST_IsPolygonCCW
 *
 **********************************************************************/

PG_FUNCTION_INFO_V1(ST_IsPolygonCCW);
Datum
ST_IsPolygonCCW(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom;
	LWGEOM *lwgeom;
	bool is_ccw;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	geom = PG_GETARG_GSERIALIZED_P(0);
	lwgeom = lwgeom_from_gserialized(geom);
	is_ccw = lwgeom_has_orientation(lwgeom, LW_COUNTERCLOCKWISE);
	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 0);
	PG_RETURN_BOOL(is_ccw);
}

/**********************************************************************
 *
 * ST_Drape(geom, tin)
 *
 * Drape each input vertex and segment onto a TIN indexed in an R-tree. Segment
 * and triangle edges are oriented canonically so shared edges and reversed
 * lines yield identical cut points without duplicate XY vertices.
 *
 **********************************************************************/

typedef struct {
	double frac;
	POINT4D pt;
} DrapeHit;

typedef struct {
	const RECT_NODE *tree;
	DrapeHit *hits;
	size_t count, capacity;
	bool has_z, has_m;
} DrapeTinCtx;

/* 2D cross product (p - a) x (b - a); < 0 left of a -> b, 0 on line, > 0 right. */
static double
drape_cross(const POINT4D *a, const POINT4D *b, const POINT4D *p)
{ return (p->x - a->x) * (b->y - a->y) - (b->x - a->x) * (p->y - a->y); }

static bool
drape_canonical_order(const POINT4D *p, const POINT4D *q)
{ return p->x > q->x || (p->x == q->x && p->y > q->y); }

static void
drape_push_hit(DrapeTinCtx *ctx, double frac, const POINT4D *pt)
{
	if (ctx->count == ctx->capacity)
	{
		ctx->capacity *= 2;
		ctx->hits = repalloc(ctx->hits, mul_size(sizeof(*ctx->hits), ctx->capacity));
	}
	ctx->hits[ctx->count++] = (DrapeHit){.frac = frac, .pt = *pt};
}

static int
drape_hit_cmp(const void *left, const void *right)
{
	const DrapeHit *a = left;
	const DrapeHit *b = right;
	return (a->frac > b->frac) - (a->frac < b->frac);
}

/* Compute barycentric terrain Z and/or M if pt lies inside or on triangle pa. */
static bool
drape_triangle_zm(const POINTARRAY *pa, POINT4D *pt, bool has_z, bool has_m)
{
	POINT4D v[3];
	double side[3], area, wsum, denom;
	int area_sign;

	for (int i = 0; i < 3; i++)
		getPoint4d_p(pa, i, &v[i]);
	area = drape_cross(&v[0], &v[1], &v[2]);
	area_sign = area > 0 ? 1 : -1;

	for (int i = 0; i < 3; i++)
	{
		int j = (i + 1) % 3;
		bool rev = drape_canonical_order(&v[i], &v[j]);
		double s = drape_cross(&v[rev ? j : i], &v[rev ? i : j], pt);
		if (rev)
			s = -s;
		if (s != 0 && (s > 0 ? 1 : -1) != area_sign)
			return false;
		/* side[i] relative to edge (v[i], v[j]) weights opposite vertex v[(i+2)%3]. */
		side[i] = s;
	}

	wsum = side[0] + side[1] + side[2];
	denom = wsum != 0 ? wsum : area;
	if (has_z)
		pt->z = (v[0].z == v[1].z && v[1].z == v[2].z)
			    ? v[0].z
			    : (side[0] * v[2].z + side[1] * v[0].z + side[2] * v[1].z) / denom;
	if (has_m)
		pt->m = (v[0].m == v[1].m && v[1].m == v[2].m)
			    ? v[0].m
			    : (side[0] * v[2].m + side[1] * v[0].m + side[2] * v[1].m) / denom;
	return true;
}

/* Collect strictly interior triangle-edge crossings along canonical s0 -> s1. */
static void
drape_segment_triangle(DrapeTinCtx *ctx, const POINT4D *a, const POINT4D *b, bool rev_seg, const POINTARRAY *pa)
{
	const POINT4D *s0 = rev_seg ? b : a;
	const POINT4D *s1 = rev_seg ? a : b;
	const bool use_x = fabs(s1->x - s0->x) >= fabs(s1->y - s0->y);
	const double denom = use_x ? (s1->x - s0->x) : (s1->y - s0->y);
	POINT4D v[3];
	double line_side[3];

	for (int i = 0; i < 3; i++)
	{
		getPoint4d_p(pa, i, &v[i]);
		line_side[i] = drape_cross(s0, s1, &v[i]);
	}

	for (int i = 0; i < 3; i++)
	{
		int j = (i + 1) % 3;
		bool rev = drape_canonical_order(&v[i], &v[j]);
		int first = rev ? j : i;
		int last = rev ? i : j;
		double u = line_side[first];
		double w = line_side[last];
		double sa, sb, frac;

		if (u == 0 || w == 0)
		{
			/* Vertex of triangle lies collinearly on line s0 -> s1. */
			for (int k = 0; k < 2; k++)
			{
				const POINT4D *vp = k ? &v[last] : &v[first];
				if ((k ? w : u) != 0 || denom == 0)
					continue;
				frac = (use_x ? (vp->x - s0->x) : (vp->y - s0->y)) / denom;
				if (frac > 0.0 && frac < 1.0)
				{
					POINT4D pt;
					interpolate_point4d(s0, s1, &pt, frac);
					pt.x = vp->x;
					pt.y = vp->y;
					if (ctx->has_z)
						pt.z = vp->z;
					if (ctx->has_m)
						pt.m = vp->m;
					drape_push_hit(ctx, rev_seg ? 1.0 - frac : frac, &pt);
				}
			}
			continue;
		}
		if ((u > 0) == (w > 0))
			continue;

		sa = drape_cross(&v[first], &v[last], s0);
		sb = drape_cross(&v[first], &v[last], s1);
		if (sa == 0 || sb == 0 || (sa > 0) == (sb > 0))
			continue;

		frac = fabs(sa) / (fabs(sa) + fabs(sb));
		if (frac > 0.0 && frac < 1.0)
		{
			POINT4D pt;
			double fe = fabs(u) / (fabs(u) + fabs(w));
			interpolate_point4d(s0, s1, &pt, frac);
			if (v[first].x == v[last].x)
				pt.x = v[first].x;
			if (v[first].y == v[last].y)
				pt.y = v[first].y;
			if (ctx->has_z)
				pt.z = (v[first].z == v[last].z) ? v[first].z
								 : v[first].z + (v[last].z - v[first].z) * fe;
			if (ctx->has_m)
				pt.m = (v[first].m == v[last].m) ? v[first].m
								 : v[first].m + (v[last].m - v[first].m) * fe;
			drape_push_hit(ctx, rev_seg ? 1.0 - frac : frac, &pt);
		}
	}
}

/* Prune TIN R-tree against segment bbox; leaf nodes hold triangle edges referencing the parent ring. */
static void
drape_visit(DrapeTinCtx *ctx, const POINT4D *a, const POINT4D *b, bool rev_seg, const RECT_NODE *node)
{
	CHECK_FOR_INTERRUPTS();
	if (node->xmin > FP_MAX(a->x, b->x) || node->xmax < FP_MIN(a->x, b->x) ||
	    node->ymin > FP_MAX(a->y, b->y) || node->ymax < FP_MIN(a->y, b->y))
		return;

	if (node->type == RECT_NODE_LEAF_TYPE)
		lwpgerror("Expected a triangle in the TIN index");
	if (node->i.nodes[0]->type == RECT_NODE_LEAF_TYPE)
	{
		drape_segment_triangle(ctx, a, b, rev_seg, node->i.nodes[0]->l.pa);
		return;
	}
	for (uint32_t i = 0; i < node->i.num_nodes; i++)
		drape_visit(ctx, a, b, rev_seg, node->i.nodes[i]);
}

static bool
drape_point_visit(POINT4D *pt, const RECT_NODE *node, bool has_z, bool has_m)
{
	CHECK_FOR_INTERRUPTS();
	if (!node || node->xmin > pt->x || node->xmax < pt->x || node->ymin > pt->y || node->ymax < pt->y)
		return false;

	if (node->type == RECT_NODE_LEAF_TYPE)
		lwpgerror("Expected a triangle in the TIN index");
	if (node->i.nodes[0]->type == RECT_NODE_LEAF_TYPE)
		return drape_triangle_zm(node->i.nodes[0]->l.pa, pt, has_z, has_m);

	for (uint32_t i = 0; i < node->i.num_nodes; i++)
	{
		if (drape_point_visit(pt, node->i.nodes[i], has_z, has_m))
			return true;
	}
	return false;
}

/* Validate 4-vertex TIN triangle ring length, finite coordinates, and nonzero XY area. */
static void
drape_check_triangle(const LWTRIANGLE *triangle, bool has_z, bool has_m)
{
	POINT4D p[3];

	CHECK_FOR_INTERRUPTS();
	if (lwtriangle_is_empty(triangle))
		return;
	if (triangle->points->npoints != 4)
		lwpgerror("Expected three vertices and a closing point per triangle");
	for (int i = 0; i < 3; i++)
	{
		getPoint4d_p(triangle->points, i, &p[i]);
		if (!isfinite(p[i].x) || !isfinite(p[i].y) || (has_z && !isfinite(p[i].z)) ||
		    (has_m && !isfinite(p[i].m)))
			lwpgerror("TIN coordinates must be finite");
	}
	if (drape_cross(&p[0], &p[1], &p[2]) == 0)
		lwpgerror("TIN triangles must have nonzero area in XY");
}

static void
drape_tin_point_cb(POINT4D *pt, void *arg)
{
	DrapeTinCtx *ctx = arg;
	if (ctx->tree)
		drape_point_visit(pt, ctx->tree, ctx->has_z, ctx->has_m);
}

static void
drape_tin_segment_cb(const POINT4D *a, const POINT4D *b, POINTARRAY *out, void *arg)
{
	DrapeTinCtx *ctx = arg;
	bool rev_seg;
	POINT4D prev = *a;

	if (!ctx->tree || (a->x == b->x && a->y == b->y))
		return;

	ctx->count = 0;
	rev_seg = drape_canonical_order(a, b);
	drape_visit(ctx, a, b, rev_seg, ctx->tree);
	if (ctx->count == 0)
		return;

	qsort(ctx->hits, ctx->count, sizeof(DrapeHit), drape_hit_cmp);
	for (size_t i = 0; i < ctx->count; i++)
	{
		const POINT4D *pt = &ctx->hits[i].pt;
		if ((pt->x == prev.x && pt->y == prev.y) || (pt->x == b->x && pt->y == b->y))
			continue;
		ptarray_append_point(out, pt, LW_TRUE);
		prev = *pt;
	}
}

/* ST_Drape(geom geometry, tin geometry) RETURNS geometry */
PG_FUNCTION_INFO_V1(ST_Drape);
Datum
ST_Drape(PG_FUNCTION_ARGS)
{
	GSERIALIZED *ggeom = PG_GETARG_GSERIALIZED_P(0);
	GSERIALIZED *gtin = PG_GETARG_GSERIALIZED_P(1);
	LWGEOM *geom = lwgeom_from_gserialized(ggeom);
	LWTIN *tin = lwgeom_as_lwtin(lwgeom_from_gserialized(gtin));
	DrapeTinCtx ctx = {0};
	LWGEOM *draped;
	GSERIALIZED *result;
	bool tin_has_z, tin_has_m;

	if (!tin)
		lwpgerror("Expected a TIN as second argument");
	gserialized_error_if_srid_mismatch(ggeom, gtin, __func__);
	tin_has_z = FLAGS_GET_Z(tin->flags);
	tin_has_m = FLAGS_GET_M(tin->flags);
	if (!tin_has_z && !tin_has_m && !lwgeom_is_empty((LWGEOM *)tin))
		lwpgerror("Expected a TIN with Z or M coordinates");
	for (uint32_t i = 0; i < tin->ngeoms; i++)
		drape_check_triangle(tin->geoms[i], tin_has_z, tin_has_m);

	ctx.has_z = tin_has_z;
	ctx.has_m = tin_has_m;
	ctx.tree = lwgeom_is_empty((LWGEOM *)tin) ? NULL : rect_tree_from_lwgeom((LWGEOM *)tin);
	ctx.capacity = 8;
	ctx.hits = palloc(mul_size(sizeof(*ctx.hits), ctx.capacity));
	draped = lwgeom_drape(geom, tin_has_z || !tin_has_m, tin_has_m, drape_tin_point_cb, drape_tin_segment_cb, &ctx);
	pfree(ctx.hits);
	if (ctx.tree)
		rect_tree_free((RECT_NODE *)ctx.tree);
	lwgeom_free(geom);
	lwtin_free(tin);
	PG_FREE_IF_COPY(ggeom, 0);
	PG_FREE_IF_COPY(gtin, 1);
	if (!draped)
	{
		CHECK_FOR_INTERRUPTS();
		lwpgerror("ST_Drape: Failed to drape geometry");
	}
	result = geometry_serialize(draped);
	lwgeom_free(draped);
	PG_RETURN_POINTER(result);
}

/**********************************************************************
 *
 * ST_MaximumInscribedRectangle
 *
 **********************************************************************/

PG_FUNCTION_INFO_V1(ST_MaximumInscribedRectangle);
Datum
ST_MaximumInscribedRectangle(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom;
	LWGEOM *input;
	LWGEOM *rect;
	GSERIALIZED *result;
	double aspect_ratio = 0.0;
	int has_angle = 0;
	double angle = 0.0;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	if (PG_NARGS() > 1 && !PG_ARGISNULL(1))
	{
		aspect_ratio = PG_GETARG_FLOAT8(1);
		if (!isfinite(aspect_ratio) || aspect_ratio <= 0.0)
			lwpgerror("ST_MaximumInscribedRectangle: aspect_ratio must be a positive finite number");
	}

	if (PG_NARGS() > 2 && !PG_ARGISNULL(2))
	{
		angle = PG_GETARG_FLOAT8(2);
		if (!isfinite(angle))
			lwpgerror("ST_MaximumInscribedRectangle: angle must be finite");
		has_angle = 1;
	}

	geom = PG_GETARG_GSERIALIZED_P(0);
	input = lwgeom_from_gserialized(geom);
	rect = lwgeom_maximum_inscribed_rectangle(input, aspect_ratio, has_angle, angle);
	lwgeom_free(input);
	PG_FREE_IF_COPY(geom, 0);

	if (!rect)
	{
		CHECK_FOR_INTERRUPTS();
		lwpgerror("ST_MaximumInscribedRectangle: Error calculating maximum inscribed rectangle");
	}

	result = geometry_serialize(rect);
	lwgeom_free(rect);
	PG_RETURN_POINTER(result);
}

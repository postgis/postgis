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
 * Copyright 2011-2015 Sandro Santilli <strk@kbt.io>
 * Copyright 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 **********************************************************************/

#include "../postgis_config.h"
/*#define POSTGIS_DEBUG_LEVEL 4*/
#include "lwgeom_geos.h"
#include "liblwgeom_internal.h"

#include <string.h>
#include <assert.h>
#include <math.h>
#include <stdlib.h>

static LWGEOM *lwline_split_by_line(const LWLINE *lwgeom_in, const LWGEOM *blade_in);
static LWGEOM *lwline_split_by_point(const LWLINE *lwgeom_in, const LWPOINT *blade_in, double tolerance);
static LWGEOM *lwline_split_by_mpoint(const LWLINE *lwgeom_in, const LWMPOINT *blade_in, double tolerance);
static LWGEOM *lwline_split(const LWLINE *lwgeom_in, const LWGEOM *blade_in, double tolerance);
static LWGEOM *lwpoly_split_by_line(const LWPOLY *lwgeom_in, const LWGEOM *blade_in);
static LWGEOM *lwcollection_split(const LWCOLLECTION *lwcoll_in, const LWGEOM *blade_in, double tolerance);
static LWGEOM *lwpoly_split(const LWPOLY *lwpoly_in, const LWGEOM *blade_in);

typedef struct {
	POINT4D point;
	uint32_t segment;
	POINT2D position;
} LWSPLIT_CUT;

static bool lwline_find_cut(const LWLINE *line, const LWPOINT *blade, double tolerance, LWSPLIT_CUT *cut);
static int lwline_split_at(const LWLINE *line, uint32_t segment, const POINT4D *point, LWMLINE *out);
static LWGEOM *lwline_split_by_mpoint_tolerance(const LWLINE *line, const LWMPOINT *blade, double tolerance);

/* Initializes and uses GEOS internally */
static LWGEOM *
lwline_split_by_line(const LWLINE *lwline_in, const LWGEOM *blade_in)
{
	LWGEOM **components;
	LWGEOM *diff;
	LWCOLLECTION *out;
	GEOSGeometry *gdiff; /* difference */
	GEOSGeometry *g1;
	GEOSGeometry *g2;
	GBOX box1, box2;
	int ret;

	/* ASSERT blade_in is LINE or MULTILINE */
	assert(blade_in->type == LINETYPE || blade_in->type == MULTILINETYPE || blade_in->type == POLYGONTYPE ||
	       blade_in->type == MULTIPOLYGONTYPE);

	/* Possible outcomes:
	 *
	 *  1. The lines do not cross or overlap
	 *      -> Return a collection with single element
	 *  2. The lines cross
	 *      -> Return a collection of all elements resulting from the split
	 */
	/* Avoid GEOS predicates and splitting for clearly disjoint inputs. Apart
	 * from being cheaper, this preserves non-simple lines that some GEOS
	 * operations cannot safely process. */
	if (lwgeom_calculate_gbox(lwline_as_lwgeom(lwline_in), &box1) == LW_SUCCESS &&
	    lwgeom_calculate_gbox(blade_in, &box2) == LW_SUCCESS && !gbox_overlaps_2d(&box1, &box2))
	{
		components = lwalloc(sizeof(LWGEOM *));
		/* GEOS split output drops M, so keep the disjoint result's dimensions
		 * consistent when other members of the same collection are split. */
		components[0] =
		    lwline_as_lwgeom(lwline_force_dims(lwline_in, FLAGS_GET_Z(lwline_in->flags), 0, 0.0, 0.0));
		return (LWGEOM *)lwcollection_construct(COLLECTIONTYPE, lwline_in->srid, NULL, 1, components);
	}

	initGEOS(lwgeom_geos_error, lwgeom_geos_error);

	g1 = LWGEOM2GEOS((LWGEOM *)lwline_in, 0);
	if (!g1)
	{
		lwerror("LWGEOM2GEOS: %s", lwgeom_geos_errmsg);
		return NULL;
	}
	g2 = LWGEOM2GEOS(blade_in, 0);
	if (!g2)
	{
		GEOSGeom_destroy(g1);
		lwerror("LWGEOM2GEOS: %s", lwgeom_geos_errmsg);
		return NULL;
	}

	/* If blade is a polygon, pick its boundary */
	if (blade_in->type == POLYGONTYPE || blade_in->type == MULTIPOLYGONTYPE)
	{
		gdiff = GEOSBoundary(g2);
		GEOSGeom_destroy(g2);
		if (!gdiff)
		{
			GEOSGeom_destroy(g1);
			lwerror("GEOSBoundary: %s", lwgeom_geos_errmsg);
			return NULL;
		}
		g2 = gdiff;
		gdiff = NULL;
	}

	/* If interior intersection is linear we can't split */
	ret = GEOSRelatePattern(g1, g2, "1********");
	if (2 == ret)
	{
		lwerror("GEOSRelatePattern: %s", lwgeom_geos_errmsg);
		GEOSGeom_destroy(g1);
		GEOSGeom_destroy(g2);
		return NULL;
	}
	if (ret)
	{
		GEOSGeom_destroy(g1);
		GEOSGeom_destroy(g2);
		lwerror("Splitter line has linear intersection with input");
		return NULL;
	}

#if POSTGIS_GEOS_VERSION >= 31500
	/* GEOS 3.15 added an explicit splitter. Older GEOS relies on the
	 * side-effect of GEOSDifference returning the input split at the
	 * crossing points of the (non-overlapping) blade. */
	ret = GEOSIntersects(g1, g2);
	if (ret == 2)
	{
		GEOSGeom_destroy(g1);
		GEOSGeom_destroy(g2);
		lwerror("%s", lwgeom_geos_errmsg);
		return NULL;
	}
	gdiff = ret ? GEOSSplit(g1, g2) : GEOSGeom_clone(g1);
#else
	gdiff = GEOSDifference(g1, g2);
#endif
	GEOSGeom_destroy(g1);
	GEOSGeom_destroy(g2);
	if (gdiff == NULL)
	{
#if POSTGIS_GEOS_VERSION >= 31500
		lwerror("%s: %s", ret ? "GEOSSplit" : "GEOSGeom_clone", lwgeom_geos_errmsg);
#else
		lwerror("GEOSDifference: %s", lwgeom_geos_errmsg);
#endif
		return NULL;
	}

	diff = GEOS2LWGEOM(gdiff, FLAGS_GET_Z(lwline_in->flags));
	GEOSGeom_destroy(gdiff);
	if (NULL == diff)
	{
		lwerror("GEOS2LWGEOM: %s", lwgeom_geos_errmsg);
		return NULL;
	}

	out = lwgeom_as_lwcollection(diff);
	if (!out)
	{
		components = lwalloc(sizeof(LWGEOM *) * 1);
		components[0] = diff;
		out = lwcollection_construct(COLLECTIONTYPE, lwline_in->srid, NULL, 1, components);
	}
	else
	{
		/* Set SRID */
		lwgeom_set_srid((LWGEOM *)out, lwline_in->srid);
		/* Force collection type */
		out->type = COLLECTIONTYPE;
	}

	return (LWGEOM *)out;
}

static LWGEOM *
lwline_split_by_point(const LWLINE *lwline_in, const LWPOINT *blade_in, double tolerance)
{
	LWMLINE *out =
	    lwmline_construct_empty(lwline_in->srid, FLAGS_GET_Z(lwline_in->flags), FLAGS_GET_M(lwline_in->flags));
	LWSPLIT_CUT cut;
	if (tolerance > 0.0)
	{
		if (lwline_find_cut(lwline_in, blade_in, tolerance, &cut))
			lwline_split_at(lwline_in, cut.segment, &cut.point, out);
	}
	else
		lwline_split_by_point_to(lwline_in, blade_in, out);

	if (!out->ngeoms)
		lwmline_add_lwline(out, lwline_clone_deep(lwline_in));

	out->type = COLLECTIONTYPE;
	return (LWGEOM *)out;
}

static LWGEOM *
lwline_split_by_mpoint(const LWLINE *lwline_in, const LWMPOINT *mp, double tolerance)
{
	if (tolerance > 0.0)
		return lwline_split_by_mpoint_tolerance(lwline_in, mp, tolerance);

	LWMLINE *out =
	    lwmline_construct_empty(lwline_in->srid, FLAGS_GET_Z(lwline_in->flags), FLAGS_GET_M(lwline_in->flags));
	lwmline_add_lwline(out, lwline_clone_deep(lwline_in));

	for (uint32_t i = 0; i < mp->ngeoms; ++i)
	{
		for (uint32_t j = 0; j < out->ngeoms; ++j)
		{
			LWLINE *part = out->geoms[j];
			if (lwline_split_by_point_to(part, mp->geoms[i], out) == 2)
			{
				lwline_free(part);
				out->geoms[j] = out->geoms[--out->ngeoms];
			}
		}
	}

	out->type = COLLECTIONTYPE;
	return (LWGEOM *)out;
}

typedef struct {
	double mantissa;
	int exponent;
} LWSPLIT_NUMBER;

static LWSPLIT_NUMBER
lw_split_delta(double a, double b)
{
	LWSPLIT_NUMBER delta;
	double value = b - a;
	const bool overflow = !isfinite(value);
	if (overflow)
		value = 0.5 * b - 0.5 * a;
	delta.mantissa = frexp(value, &delta.exponent);
	delta.exponent += overflow;
	return delta;
}

static int
lw_split_common_exponent(LWSPLIT_NUMBER a, LWSPLIT_NUMBER b)
{ return (b.mantissa == 0.0 || (a.mantissa != 0.0 && a.exponent >= b.exponent)) ? a.exponent : b.exponent; }

static LWSPLIT_NUMBER
lw_split_product(LWSPLIT_NUMBER a, LWSPLIT_NUMBER b)
{ return (LWSPLIT_NUMBER){a.mantissa * b.mantissa, a.exponent + b.exponent}; }

static LWSPLIT_NUMBER
lw_split_sum(LWSPLIT_NUMBER a, LWSPLIT_NUMBER b)
{
	const int exponent = lw_split_common_exponent(a, b);
	return (LWSPLIT_NUMBER){ldexp(a.mantissa, a.exponent - exponent) + ldexp(b.mantissa, b.exponent - exponent),
				exponent};
}

typedef struct {
	LWSPLIT_NUMBER x, y, length;
} LWSPLIT_VECTOR;

static LWSPLIT_VECTOR
lw_split_vector(const POINT4D *a, const POINT4D *b)
{
	LWSPLIT_VECTOR v;
	v.x = lw_split_delta(a->x, b->x);
	v.y = lw_split_delta(a->y, b->y);
	v.length.exponent = lw_split_common_exponent(v.x, v.y);
	v.length.mantissa = hypot(ldexp(v.x.mantissa, v.x.exponent - v.length.exponent),
				  ldexp(v.y.mantissa, v.y.exponent - v.length.exponent));
	return v;
}

static LWSPLIT_NUMBER
lw_split_dot(LWSPLIT_VECTOR a, LWSPLIT_VECTOR b)
{ return lw_split_sum(lw_split_product(a.x, b.x), lw_split_product(a.y, b.y)); }

static double
lw_split_interpolate(double a, double b, LWSPLIT_NUMBER delta, LWSPLIT_NUMBER fraction)
{
	const LWSPLIT_NUMBER shift = lw_split_product(delta, fraction);
	const double value = a + ldexp(shift.mantissa, shift.exponent);
	if (isfinite(value))
		return value;
	const double r = ldexp(fraction.mantissa, fraction.exponent);
	return (1.0 - r) * a + r * b;
}

/**
 * Project in XY and interpolate Z and M on the input. Keep the exponent of
 * each delta separately: scaling a whole vector can erase a small offset
 * transverse to a very long segment before computing the distance.
 */
static double
lw_pt_seg_project_2d(const POINT4D *pt, const POINT4D *a, const POINT4D *b, POINT4D *projected)
{
	LWSPLIT_VECTOR ab = lw_split_vector(a, b);
	LWSPLIT_VECTOR offset = lw_split_vector(a, pt);
	LWSPLIT_NUMBER dot = lw_split_dot(offset, ab);
	const double len_sqr = ab.length.mantissa * ab.length.mantissa;

	/* Use the longitudinal position to choose an endpoint. Comparing
	 * endpoint distances can lose their difference for a far-off blade. */
	if (ldexp(dot.mantissa, dot.exponent - 2 * ab.length.exponent) > 0.5 * len_sqr)
	{
		const POINT4D *tmp = a;
		a = b;
		b = tmp;
		offset = lw_split_vector(a, pt);
		ab.x.mantissa = -ab.x.mantissa;
		ab.y.mantissa = -ab.y.mantissa;
		dot = lw_split_dot(offset, ab);
	}

	if (dot.mantissa <= 0.0)
	{
		if (projected)
			*projected = *a;
		return ldexp(offset.length.mantissa, offset.length.exponent);
	}

	if (projected)
	{
		const double length = ab.length.mantissa;
		const LWSPLIT_NUMBER fraction = {dot.mantissa / length / length, dot.exponent - 2 * ab.length.exponent};
		projected->x = lw_split_interpolate(a->x, b->x, ab.x, fraction);
		projected->y = lw_split_interpolate(a->y, b->y, ab.y, fraction);
		projected->z = lw_split_interpolate(a->z, b->z, lw_split_delta(a->z, b->z), fraction);
		projected->m = lw_split_interpolate(a->m, b->m, lw_split_delta(a->m, b->m), fraction);
	}

	LWSPLIT_NUMBER cross_y = lw_split_product(offset.y, ab.x);
	cross_y.mantissa = -cross_y.mantissa;
	const LWSPLIT_NUMBER cross = lw_split_sum(lw_split_product(offset.x, ab.y), cross_y);
	return ldexp(fabs(cross.mantissa) / ab.length.mantissa, cross.exponent - ab.length.exponent);
}

static bool
lwline_find_cut(const LWLINE *line, const LWPOINT *blade, double tolerance, LWSPLIT_CUT *cut)
{
	const POINTARRAY *points = line->points;
	POINT4D point, a, b, start, end;
	cut->segment = UINT32_MAX;
	if (points->npoints < 2 || lwpoint_is_empty(blade))
		return false;

	getPoint4d_p(blade->point, 0, &point);
	getPoint4d_p(points, 0, &a);
	double distance = tolerance;
	for (uint32_t i = 1; i < points->npoints; ++i)
	{
		getPoint4d_p(points, i, &b);
		const double candidate = lw_pt_seg_project_2d(&point, &a, &b, NULL);
		if (candidate < distance || (candidate == distance && cut->segment == UINT32_MAX))
		{
			cut->segment = i - 1;
			distance = candidate;
			start = a;
			end = b;
			if (distance == 0.0)
				break;
		}
		a = b;
	}
	if (cut->segment == UINT32_MAX)
		return false;

	lw_pt_seg_project_2d(&point, &start, &end, &cut->point);
	/* Use the dominant ordinate as the sort key within a segment. A
	 * fractional location can round to 1 even for distinct cuts. */
	const double x = end.x >= start.x ? cut->point.x : -cut->point.x;
	const double y = end.y >= start.y ? cut->point.y : -cut->point.y;
	cut->position = fabs(end.x - start.x) >= fabs(end.y - start.y) ? (POINT2D){x, y} : (POINT2D){y, x};
	return true;
}

static int
lw_split_cut_descending(const void *left, const void *right)
{
	const LWSPLIT_CUT *a = left;
	const LWSPLIT_CUT *b = right;
	if (a->segment != b->segment)
		return a->segment < b->segment ? 1 : -1;
	if (a->position.x != b->position.x)
		return a->position.x < b->position.x ? 1 : -1;
	return (a->position.y < b->position.y) - (a->position.y > b->position.y);
}

/* Copy vertices in [from, to) with optional projected endpoints. */
static POINTARRAY *
lwline_split_part(const POINTARRAY *points, uint32_t from, uint32_t to, const POINT4D *start, const POINT4D *end)
{
	POINTARRAY *part =
	    ptarray_construct_empty(FLAGS_GET_Z(points->flags), FLAGS_GET_M(points->flags), to - from + 2);
	if (start)
		ptarray_append_point(part, start, LW_FALSE);
	for (uint32_t i = from; i < to; ++i)
	{
		POINT4D point;
		getPoint4d_p(points, i, &point);
		ptarray_append_point(part, &point, LW_FALSE);
	}
	if (end)
		ptarray_append_point(part, end, LW_FALSE);
	return part;
}

static LWGEOM *
lwline_split_by_mpoint_tolerance(const LWLINE *line, const LWMPOINT *blade, double tolerance)
{
	/* Find each blade's nearest location on the original line. Selecting
	 * against previously split pieces can apply one point more than once
	 * and make the result depend on blade order. */
	LWMLINE *out = lwmline_construct_empty(line->srid, FLAGS_GET_Z(line->flags), FLAGS_GET_M(line->flags));
	if (!blade->ngeoms || line->points->npoints < 2)
	{
		lwmline_add_lwline(out, lwline_clone_deep(line));
		out->type = COLLECTIONTYPE;
		return (LWGEOM *)out;
	}

	LWSPLIT_CUT *cuts = lwalloc((size_t)blade->ngeoms * sizeof(*cuts));
	uint32_t count = 0;
	for (uint32_t i = 0; i < blade->ngeoms; ++i)
		if (lwline_find_cut(line, blade->geoms[i], tolerance, &cuts[count]))
			++count;
	qsort(cuts, count, sizeof(*cuts), lw_split_cut_descending);

	/* Emit the parts from the end of the line. Keep the original
	 * vertex indices even when the output drops consecutive repeats. */
	uint32_t end_vertex = line->points->npoints;
	const POINT4D *end = NULL;
	POINT4D first;
	getPoint4d_p(line->points, 0, &first);
	for (uint32_t i = 0; i < count; ++i)
	{
		const LWSPLIT_CUT *cut = &cuts[i];
		if ((i > 0 && lw_split_cut_descending(&cuts[i - 1], cut) == 0) ||
		    (cut->segment == 0 && cut->point.x == first.x && cut->point.y == first.y))
			continue;
		POINTARRAY *part = lwline_split_part(line->points, cut->segment + 1, end_vertex, &cut->point, end);
		if (part->npoints < 2)
		{
			ptarray_free(part);
			continue;
		}
		lwmline_add_lwline(out, lwline_construct(SRID_UNKNOWN, NULL, part));
		end_vertex = cut->segment + 1;
		end = &cut->point;
	}
	if (end)
	{
		POINTARRAY *part = lwline_split_part(line->points, 0, end_vertex, NULL, end);
		if (part->npoints >= 2)
			lwmline_add_lwline(out, lwline_construct(SRID_UNKNOWN, NULL, part));
		else
			ptarray_free(part);
	}
	else
		lwmline_add_lwline(out, lwline_clone_deep(line));
	lwfree(cuts);
	out->type = COLLECTIONTYPE;
	return (LWGEOM *)out;
}

int
lwline_split_by_point_to(const LWLINE *lwline_in, const LWPOINT *blade_in, LWMLINE *v)
{ return lwline_split_by_point_to_segment(lwline_in, blade_in, v, UINT32_MAX, NULL); }

int
lwline_split_by_point_to_segment(const LWLINE *lwline_in,
				 const LWPOINT *blade_in,
				 LWMLINE *v,
				 uint32_t seg,
				 POINT4D *projected_out)
{
	POINT4D pt, projected, a, b;
	const POINTARRAY *points = lwline_in->points;
	if (points->npoints == 0 || lwpoint_is_empty(blade_in))
		return 0;

	getPoint4d_p(blade_in->point, 0, &pt);
	const uint32_t nsegs = points->npoints - 1;
	if (seg == UINT32_MAX)
	{
		getPoint4d_p(points, 0, &a);
		for (uint32_t i = 0; i < nsegs; ++i)
		{
			getPoint4d_p(points, i + 1, &b);
			double dist = distance2d_sqr_pt_seg((POINT2D *)&pt, (POINT2D *)&a, (POINT2D *)&b);
			/* An overflowing squared distance can become NaN even
			 * off the line. Recover the incidence test in that case. */
			if (!isfinite(dist))
				dist = lw_pt_seg_project_2d(&pt, &a, &b, NULL);
			if (dist == 0.0)
			{
				seg = i;
				break;
			}
			a = b;
		}
		if (seg == UINT32_MAX)
			return nsegs == 0 ? 1 : 0;
	}
	else if (seg >= nsegs)
		return 0;

	getPoint4d_p(points, seg, &a);
	getPoint4d_p(points, seg + 1, &b);
	closest_point_on_segment(&pt, &a, &b, &projected);
	if (!projected_out)
	{
		/* Interpolation can move the blade's XY on some architectures
		 * even for an exact hit (see #3422). */
		projected.x = pt.x;
		projected.y = pt.y;
	}

	const int result = lwline_split_at(lwline_in, seg, &projected, v);
	if (result == 2 && projected_out)
		*projected_out = projected;
	return result;
}

/* Add two parts for an interior cut. Return 1 for a boundary cut, and
 * 2 when the cut produces two lines. The projected point includes Z/M. */
static int
lwline_split_at(const LWLINE *lwline_in, uint32_t seg, const POINT4D *projected, LWMLINE *v)
{
	const POINTARRAY *ipa = lwline_in->points;
	const uint32_t nsegs = ipa->npoints - 1;
	POINT4D p1, p2;
	getPoint4d_p(ipa, seg, &p1);
	getPoint4d_p(ipa, seg + 1, &p2);

	LWDEBUGF(3,
		 "Projected point:(%.15g %.15g), seg:%u, p1:(%.15g %.15g), p2:(%.15g %.15g)",
		 projected->x,
		 projected->y,
		 seg,
		 p1.x,
		 p1.y,
		 p2.x,
		 p2.y);

	/* When closest point == an endpoint, this is a boundary intersection.
	 * Compare only X and Y since projected->x/y may be forced to pt.x/y
	 * above, and Z/M may be NaN when line coordinates are very large
	 * (causing Inf/Inf in closest_point_on_segment). See #5916. */
	if (((seg == nsegs - 1) && (projected->x == p2.x) && (projected->y == p2.y)) ||
	    ((seg == 0) && (projected->x == p1.x) && (projected->y == p1.y)))
	{
		return 1;
	}

	POINTARRAY *pa1 = lwline_split_part(ipa, 0, seg + 1, NULL, projected);
	POINTARRAY *pa2 = lwline_split_part(ipa, seg + 1, ipa->npoints, projected, NULL);

	/* Reject degenerate 0- or 1-point halves (e.g. duplicate vertices near boundary). */
	if (pa1->npoints < 2 || pa2->npoints < 2)
	{
		ptarray_free(pa1);
		ptarray_free(pa2);
		/* Intersection is on the boundary */
		return 1;
	}


	lwmline_add_lwline(v, lwline_construct(SRID_UNKNOWN, NULL, pa1));
	lwmline_add_lwline(v, lwline_construct(SRID_UNKNOWN, NULL, pa2));
	return 2;
}

static LWGEOM *
lwline_split(const LWLINE *lwline_in, const LWGEOM *blade_in, double tolerance)
{
	switch (blade_in->type)
	{
	case POINTTYPE:
		return lwline_split_by_point(lwline_in, (const LWPOINT *)blade_in, tolerance);
	case MULTIPOINTTYPE:
		return lwline_split_by_mpoint(lwline_in, (const LWMPOINT *)blade_in, tolerance);

	case LINETYPE:
	case MULTILINETYPE:
	case POLYGONTYPE:
	case MULTIPOLYGONTYPE:
		return lwline_split_by_line(lwline_in, blade_in);

	default:
		lwerror("Splitting a Line by a %s is unsupported", lwtype_name(blade_in->type));
		return NULL;
	}
	return NULL;
}

/* Initializes and uses GEOS internally */
static LWGEOM *
lwpoly_split_by_line(const LWPOLY *lwpoly_in, const LWGEOM *blade_in)
{
#if POSTGIS_GEOS_VERSION >= 31500
	/* GEOS 3.15 splits polygons directly, filtering out the pieces that
	 * fall inside holes for us. On older GEOS we reproduce that logic by
	 * polygonizing the boundary unioned with the blade and discarding the
	 * pieces whose point-on-surface is not contained by the input (#else). */
	LWGEOM *split;
	LWCOLLECTION *out;
	GEOSGeometry *g1;
	GEOSGeometry *g2;
	GEOSGeometry *gsplit;
	int hasZ = FLAGS_GET_Z(lwpoly_in->flags);

	initGEOS(lwgeom_geos_error, lwgeom_geos_error);

	g1 = LWGEOM2GEOS((LWGEOM *)lwpoly_in, 0);
	if (NULL == g1)
	{
		lwerror("LWGEOM2GEOS: %s", lwgeom_geos_errmsg);
		return NULL;
	}

	g2 = LWGEOM2GEOS(blade_in, 0);
	if (NULL == g2)
	{
		GEOSGeom_destroy(g1);
		lwerror("LWGEOM2GEOS: %s", lwgeom_geos_errmsg);
		return NULL;
	}

	gsplit = GEOSSplit(g1, g2);
	GEOSGeom_destroy(g1);
	GEOSGeom_destroy(g2);
	if (NULL == gsplit)
	{
		lwerror("GEOSSplit: %s", lwgeom_geos_errmsg);
		return NULL;
	}

	split = GEOS2LWGEOM(gsplit, hasZ);
	GEOSGeom_destroy(gsplit);
	if (NULL == split)
	{
		lwerror("GEOS2LWGEOM: %s", lwgeom_geos_errmsg);
		return NULL;
	}

	/* GEOSSplit always returns a collection, but wrap defensively */
	out = lwgeom_as_lwcollection(split);
	if (!out)
	{
		LWGEOM **components = lwalloc(sizeof(LWGEOM *));
		components[0] = split;
		out = lwcollection_construct(COLLECTIONTYPE, lwpoly_in->srid, NULL, 1, components);
	}
	else
	{
		lwgeom_set_srid((LWGEOM *)out, lwpoly_in->srid);
		out->type = COLLECTIONTYPE;
	}

	return (LWGEOM *)out;
#else
	LWCOLLECTION *out;
	GEOSGeometry *g1;
	GEOSGeometry *g2;
	GEOSGeometry *g1_bounds;
	GEOSGeometry *polygons;
	const GEOSGeometry *vgeoms[1];
	int i, n;
	int hasZ = FLAGS_GET_Z(lwpoly_in->flags);

	/* Possible outcomes:
	 *
	 *  1. The line does not split the polygon
	 *      -> Return a collection with single element
	 *  2. The line does split the polygon
	 *      -> Return a collection of all elements resulting from the split
	 */

	initGEOS(lwgeom_geos_error, lwgeom_geos_error);

	g1 = LWGEOM2GEOS((LWGEOM *)lwpoly_in, 0);
	if (NULL == g1)
	{
		lwerror("LWGEOM2GEOS: %s", lwgeom_geos_errmsg);
		return NULL;
	}
	g1_bounds = GEOSBoundary(g1);
	if (NULL == g1_bounds)
	{
		GEOSGeom_destroy(g1);
		lwerror("GEOSBoundary: %s", lwgeom_geos_errmsg);
		return NULL;
	}

	g2 = LWGEOM2GEOS(blade_in, 0);
	if (NULL == g2)
	{
		GEOSGeom_destroy(g1);
		GEOSGeom_destroy(g1_bounds);
		lwerror("LWGEOM2GEOS: %s", lwgeom_geos_errmsg);
		return NULL;
	}

	vgeoms[0] = GEOSUnion(g1_bounds, g2);
	if (NULL == vgeoms[0])
	{
		GEOSGeom_destroy(g1);
		GEOSGeom_destroy(g2);
		GEOSGeom_destroy(g1_bounds);
		lwerror("GEOSUnion: %s", lwgeom_geos_errmsg);
		return NULL;
	}

	polygons = GEOSPolygonize(vgeoms, 1);
	if (NULL == polygons)
	{
		GEOSGeom_destroy(g1);
		GEOSGeom_destroy(g2);
		GEOSGeom_destroy(g1_bounds);
		GEOSGeom_destroy((GEOSGeometry *)vgeoms[0]);
		lwerror("GEOSPolygonize: %s", lwgeom_geos_errmsg);
		return NULL;
	}

#ifndef NDEBUG
	if (GEOSGeomTypeId(polygons) != COLLECTIONTYPE)
	{
		GEOSGeom_destroy(g1);
		GEOSGeom_destroy(g2);
		GEOSGeom_destroy(g1_bounds);
		GEOSGeom_destroy((GEOSGeometry *)vgeoms[0]);
		GEOSGeom_destroy(polygons);
		lwerror("%s [%d] Unexpected return from GEOSpolygonize", __FILE__, __LINE__);
		return 0;
	}
#endif

	/* We should now have all polygons, just skip
	 * the ones which are in holes of the original
	 * geometries and return the rest in a collection
	 */
	n = GEOSGetNumGeometries(polygons);
	out = lwcollection_construct_empty(COLLECTIONTYPE, lwpoly_in->srid, hasZ, 0);
	/* Allocate space for all polys */
	out->geoms = lwrealloc(out->geoms, sizeof(LWGEOM *) * n);
	assert(0 == out->ngeoms);
	for (i = 0; i < n; ++i)
	{
		GEOSGeometry *pos; /* point on surface */
		const GEOSGeometry *p = GEOSGetGeometryN(polygons, i);
		int contains;

		pos = GEOSPointOnSurface(p);
		if (!pos)
		{
			GEOSGeom_destroy(g1);
			GEOSGeom_destroy(g2);
			GEOSGeom_destroy(g1_bounds);
			GEOSGeom_destroy((GEOSGeometry *)vgeoms[0]);
			GEOSGeom_destroy(polygons);
			lwerror("GEOSPointOnSurface: %s", lwgeom_geos_errmsg);
			return NULL;
		}

		contains = GEOSContains(g1, pos);
		if (2 == contains)
		{
			GEOSGeom_destroy(g1);
			GEOSGeom_destroy(g2);
			GEOSGeom_destroy(g1_bounds);
			GEOSGeom_destroy((GEOSGeometry *)vgeoms[0]);
			GEOSGeom_destroy(polygons);
			GEOSGeom_destroy(pos);
			lwerror("GEOSContains: %s", lwgeom_geos_errmsg);
			return NULL;
		}

		GEOSGeom_destroy(pos);

		if (0 == contains)
		{
			/* Original geometry doesn't contain
			 * a point in this ring, must be an hole
			 */
			continue;
		}

		out->geoms[out->ngeoms++] = GEOS2LWGEOM(p, hasZ);
	}

	GEOSGeom_destroy(g1);
	GEOSGeom_destroy(g2);
	GEOSGeom_destroy(g1_bounds);
	GEOSGeom_destroy((GEOSGeometry *)vgeoms[0]);
	GEOSGeom_destroy(polygons);

	return (LWGEOM *)out;
#endif /* POSTGIS_GEOS_VERSION >= 31500 */
}

static LWGEOM *
lwcollection_split(const LWCOLLECTION *lwcoll_in, const LWGEOM *blade_in, double tolerance)
{
	LWGEOM **split_vector = NULL;
	LWCOLLECTION *out;
	size_t split_vector_capacity;
	size_t split_vector_size = 0;
	size_t i, j;

	split_vector_capacity = 8;
	split_vector = lwalloc(split_vector_capacity * sizeof(LWGEOM *));
	if (!split_vector)
	{
		lwerror("Out of virtual memory");
		return NULL;
	}

	for (i = 0; i < lwcoll_in->ngeoms; ++i)
	{
		LWCOLLECTION *col;
		LWGEOM *split = lwgeom_split_with_tolerance(lwcoll_in->geoms[i], blade_in, tolerance);
		/* an exception should prevent this from ever returning NULL */
		if (!split)
			return NULL;

		col = lwgeom_as_lwcollection(split);
		/* Output, if any, will always be a collection */
		assert(col);

		/* Reallocate split_vector if needed */
		if (split_vector_size + col->ngeoms > split_vector_capacity)
		{
			/* NOTE: we could be smarter on reallocations here */
			split_vector_capacity += col->ngeoms;
			split_vector = lwrealloc(split_vector, split_vector_capacity * sizeof(LWGEOM *));
			if (!split_vector)
			{
				lwerror("Out of virtual memory");
				return NULL;
			}
		}

		for (j = 0; j < col->ngeoms; ++j)
		{
			col->geoms[j]->srid = SRID_UNKNOWN; /* strip srid */
			split_vector[split_vector_size++] = col->geoms[j];
		}
		lwfree(col->geoms);
		lwfree(col);
	}

	/* Now split_vector has split_vector_size geometries */
	out = lwcollection_construct(COLLECTIONTYPE, lwcoll_in->srid, NULL, split_vector_size, split_vector);

	return (LWGEOM *)out;
}

static LWGEOM *
lwpoly_split(const LWPOLY *lwpoly_in, const LWGEOM *blade_in)
{
	switch (blade_in->type)
	{
	case MULTILINETYPE:
	case LINETYPE:
		return lwpoly_split_by_line(lwpoly_in, blade_in);
	default:
		lwerror("Splitting a Polygon by a %s is unsupported", lwtype_name(blade_in->type));
		return NULL;
	}
	return NULL;
}

/* exported */
LWGEOM *
lwgeom_split(const LWGEOM *lwgeom_in, const LWGEOM *blade_in)
{ return lwgeom_split_with_tolerance(lwgeom_in, blade_in, 0.0); }

LWGEOM *
lwgeom_split_with_tolerance(const LWGEOM *lwgeom_in, const LWGEOM *blade_in, double tolerance)
{
	switch (lwgeom_in->type)
	{
	case LINETYPE:
		return lwline_split((const LWLINE *)lwgeom_in, blade_in, tolerance);

	case POLYGONTYPE:
		return lwpoly_split((const LWPOLY *)lwgeom_in, blade_in);

	case MULTIPOLYGONTYPE:
	case MULTILINETYPE:
	case COLLECTIONTYPE:
		return lwcollection_split((const LWCOLLECTION *)lwgeom_in, blade_in, tolerance);

	default:
		lwerror("Splitting of %s geometries is unsupported", lwtype_name(lwgeom_in->type));
		return NULL;
	}
}

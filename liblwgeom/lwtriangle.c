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
 * Copyright (C) 2010 - Oslandia
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 **********************************************************************/

/* basic LWTRIANGLE manipulation */

#include <stdio.h>
#include <float.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "liblwgeom_internal.h"
#include "lwgeom_log.h"

/* construct a new LWTRIANGLE.
 * use SRID=SRID_UNKNOWN for unknown SRID (will have 8bit type's S = 0)
 */
LWTRIANGLE *
lwtriangle_construct(int32_t srid, GBOX *bbox, POINTARRAY *points)
{
	LWTRIANGLE *result;

	result = (LWTRIANGLE *)lwalloc(sizeof(LWTRIANGLE));
	result->type = TRIANGLETYPE;

	result->flags = points->flags;
	FLAGS_SET_BBOX(result->flags, bbox ? 1 : 0);

	result->srid = srid;
	result->points = points;
	result->bbox = bbox;

	return result;
}

LWTRIANGLE *
lwtriangle_construct_empty(int32_t srid, char hasz, char hasm)
{
	LWTRIANGLE *result = lwalloc(sizeof(LWTRIANGLE));
	result->type = TRIANGLETYPE;
	result->flags = lwflags(hasz, hasm, 0);
	result->srid = srid;
	result->points = ptarray_construct_empty(hasz, hasm, 1);
	result->bbox = NULL;
	return result;
}

void
lwtriangle_free(LWTRIANGLE *triangle)
{
	if (!triangle)
		return;

	if (triangle->bbox)
		lwfree(triangle->bbox);

	if (triangle->points)
		ptarray_free(triangle->points);

	lwfree(triangle);
}

void
printLWTRIANGLE(LWTRIANGLE *triangle)
{
	if (triangle->type != TRIANGLETYPE)
		lwerror("printLWTRIANGLE called with something else than a Triangle");

	lwnotice("LWTRIANGLE {");
	lwnotice("    ndims = %i", (int)FLAGS_NDIMS(triangle->flags));
	lwnotice("    SRID = %i", (int)triangle->srid);
	printPA(triangle->points);
	lwnotice("}");
}

/* @brief Clone LWTRIANGLE object. Serialized point lists are not copied.
 *
 * @see ptarray_clone
 */
LWTRIANGLE *
lwtriangle_clone(const LWTRIANGLE *g)
{
	LWDEBUGF(2, "lwtriangle_clone called with %p", g);
	return (LWTRIANGLE *)lwline_clone((const LWLINE *)g);
}

int
lwtriangle_has_orientation(const LWTRIANGLE *triangle, int orientation)
{
	return ptarray_has_orientation(triangle->points, orientation);
}

void
lwtriangle_force_orientation(LWTRIANGLE *triangle, int orientation)
{
	if (!lwtriangle_has_orientation(triangle, orientation))
		ptarray_reverse_in_place(triangle->points);
}

void
lwtriangle_release(LWTRIANGLE *lwtriangle)
{
	lwgeom_release(lwtriangle_as_lwgeom(lwtriangle));
}

/* check coordinate equality  */
char
lwtriangle_same(const LWTRIANGLE *t1, const LWTRIANGLE *t2)
{
	char r = ptarray_same(t1->points, t2->points);
	LWDEBUGF(5, "returning %d", r);
	return r;
}

static char
lwtriangle_is_repeated_points(LWTRIANGLE *triangle)
{
	char ret;
	POINTARRAY *pa;

	pa = ptarray_remove_repeated_points(triangle->points, 0.0);
	ret = ptarray_same(pa, triangle->points);
	ptarray_free(pa);

	return ret;
}

/*
 * Construct a triangle from a LWLINE being
 * the shell
 * Pointarray from input geom is cloned.
 * Input line must have 4 points, and be closed.
 */
LWTRIANGLE *
lwtriangle_from_lwline(const LWLINE *shell)
{
	LWTRIANGLE *ret;
	POINTARRAY *pa;

	if (shell->points->npoints != 4)
		lwerror("lwtriangle_from_lwline: shell must have exactly 4 points");

	if ((!FLAGS_GET_Z(shell->flags) && !ptarray_is_closed_2d(shell->points)) ||
	    (FLAGS_GET_Z(shell->flags) && !ptarray_is_closed_3d(shell->points)))
		lwerror("lwtriangle_from_lwline: shell must be closed");

	pa = ptarray_clone_deep(shell->points);
	ret = lwtriangle_construct(shell->srid, NULL, pa);

	if (lwtriangle_is_repeated_points(ret))
		lwerror("lwtriangle_from_lwline: some points are repeated in triangle");

	return ret;
}

/**
 * Find the area of the outer ring
 */
double
lwtriangle_area(const LWTRIANGLE *triangle)
{
	double area = 0.0;
	uint32_t i;
	POINT2D p1;
	POINT2D p2;

	if (!triangle->points->npoints)
		return area; /* empty triangle */

	for (i = 0; i < triangle->points->npoints - 1; i++)
	{
		getPoint2d_p(triangle->points, i, &p1);
		getPoint2d_p(triangle->points, i + 1, &p2);
		area += (p1.x * p2.y) - (p1.y * p2.x);
	}

	area /= 2.0;

	return fabs(area);
}

typedef enum
{
	LWPLANE_FIND_ORIGIN,
	LWPLANE_FIND_DIRECTION,
	LWPLANE_FIND_NORMAL,
	LWPLANE_VALIDATE
} LWPLANESLOPEPHASE;

typedef struct {
	POINT4D origin, direction, normal_point;
	POINT3D axis, axis_error, normal, normal_error;
	double axis_length;
	double distance_fraction;
	double normal_length, normal_conditioning;
	double min_grade, max_grade;
	int distance_exponent;
	LWPLANESLOPEPHASE phase;
	bool has_origin, has_direction, has_normal, has_surface, has_grade;
} LWPLANESLOPESTATE;

static double
vec3_length(POINT3D v)
{ return hypot(hypot(v.x, v.y), v.z); }

/* An infinite bound along an unused axis does not contribute to the error. */
static double
mul_abs_err(double c, double e)
{ return c == 0.0 ? 0.0 : fabs(c) * e; }

static double
vec3_abs_err_dot(POINT3D a, POINT3D b)
{ return mul_abs_err(a.x, b.x) + mul_abs_err(a.y, b.y) + mul_abs_err(a.z, b.z); }

static double
scaled_diff_error(double a, double b, double d, int exponent)
{
	/* Equal stored coordinates have an exact difference of zero. An
	 * uncertainty based on their absolute values would dwarf an otherwise
	 * well-defined short edge parallel to a coordinate axis. */
	if (a == b)
		return 0.0;

	/* Half an ulp per input, plus rounding of the subtraction. Scale the
	 * error directly so large coordinates with a small difference do not
	 * overflow before multiplication by epsilon. */
	return scalbn(fabs(a), -exponent - DBL_MANT_DIG) + scalbn(fabs(b), -exponent - DBL_MANT_DIG) +
	       scalbn(fabs(d), -DBL_MANT_DIG);
}

static double
scaled_diff(double a, double b, double d, int exponent)
{
	if (isfinite(d))
		return scalbn(d, -exponent);
	return scalbn(a, -exponent) - scalbn(b, -exponent);
}

/* Express a difference as a bounded vector times a power of two. If
 * subtraction overflowed, scale its operands before taking the difference.
 * Every caller has already checked that the input coordinates are finite. */
static POINT3D
vec3_diff_scaled(const POINT4D *a, const POINT4D *b, int *exponent)
{
	POINT3D diff = {a->x - b->x, a->y - b->y, a->z - b->z};
	double largest = fmax(fabs(diff.x), fmax(fabs(diff.y), fabs(diff.z)));

	if (isfinite(largest))
		frexp(largest, exponent);
	else
		*exponent = DBL_MAX_EXP + 1;

	return (POINT3D){
	    scaled_diff(a->x, b->x, diff.x, *exponent),
	    scaled_diff(a->y, b->y, diff.y, *exponent),
	    scaled_diff(a->z, b->z, diff.z, *exponent),
	};
}

static POINT3D
vec3_diff_error(const POINT4D *a, const POINT4D *b, POINT3D d, int exponent)
{
	return (POINT3D){
	    scaled_diff_error(a->x, b->x, d.x, exponent),
	    scaled_diff_error(a->y, b->y, d.y, exponent),
	    scaled_diff_error(a->z, b->z, d.z, exponent),
	};
}

static bool
lwgeom_point4d_lex_less(const POINT4D *a, const POINT4D *b)
{
	if (a->x != b->x)
		return a->x < b->x;
	if (a->y != b->y)
		return a->y < b->y;
	return a->z < b->z;
}

/* Use a fused multiply-add for the first product and recover the rounding
 * error of the second. Directly subtracting two rounded products loses
 * the small cross product of nearly parallel vectors. */
static double
lwgeom_product_difference(double a, double b, double c, double d)
{
	double cd = c * d;
	return fma(a, b, -cd) + fma(-c, d, cd);
}

static double
cross_component_error(double a, double b, double c, double d, double da, double db, double dc, double dd)
{ return mul_abs_err(a, db) + mul_abs_err(b, da) + mul_abs_err(c, dd) + mul_abs_err(d, dc); }

/* A nonzero product and an exactly zero product cannot cancel. Order
 * alone gives the sign of each nonzero difference, even one ulp apart. */
static bool
cross_component_has_known_sign(double a, double b, double c, double d, double da, double db, double dc, double dd)
{
	return ((a != 0.0 && b != 0.0) && ((c == 0.0 && dc == 0.0) || (d == 0.0 && dd == 0.0))) ||
	       ((c != 0.0 && d != 0.0) && ((a == 0.0 && da == 0.0) || (b == 0.0 && db == 0.0)));
}

static bool
lwgeom_slope_supported(const LWGEOM *geom)
{
	switch (geom->type)
	{
	case LINETYPE:
	case TRIANGLETYPE:
	case POLYGONTYPE:
		return true;
	case MULTILINETYPE:
	case MULTIPOLYGONTYPE:
	case POLYHEDRALSURFACETYPE:
	case TINTYPE:
	case MULTISURFACETYPE:
	case COLLECTIONTYPE: {
		const LWCOLLECTION *col = lwgeom_as_lwcollection(geom);
		for (uint32_t i = 0; i < col->ngeoms; i++)
		{
			if (!lwgeom_slope_supported(col->geoms[i]))
				return false;
		}
		return true;
	}
	default:
		return false;
	}
}

static void
lwgeom_surface_slope_try_normal(LWPLANESLOPESTATE *state, const POINT4D *p, POINT3D v, POINT3D dv, double length)
{
	POINT3D u = state->axis;
	POINT3D du = state->axis_error;
	POINT3D n = {
	    lwgeom_product_difference(u.y, v.z, u.z, v.y),
	    lwgeom_product_difference(u.z, v.x, u.x, v.z),
	    lwgeom_product_difference(u.x, v.y, u.y, v.x),
	};
	POINT3D dn = {
	    cross_component_error(u.y, v.z, u.z, v.y, du.y, dv.z, du.z, dv.y),
	    cross_component_error(u.z, v.x, u.x, v.z, du.z, dv.x, du.x, dv.z),
	    cross_component_error(u.x, v.y, u.y, v.x, du.x, dv.y, du.y, dv.x),
	};
	double nlen = vec3_length(n);
	double dnlen = vec3_length(dn);

	/* If uncertainty can erase the normal, require at least one component
	 * with a known sign. This preserves short, axis-aligned edges at large
	 * coordinate offsets without treating near-collinear inputs as planes. */
	if (!isfinite(dnlen) || nlen == 0.0)
		return;
	if (nlen <= dnlen && !cross_component_has_known_sign(u.y, v.z, u.z, v.y, du.y, dv.z, du.z, dv.y) &&
	    !cross_component_has_known_sign(u.z, v.x, u.x, v.z, du.z, dv.x, du.x, dv.z) &&
	    !cross_component_has_known_sign(u.x, v.y, u.y, v.x, du.x, dv.y, du.y, dv.x))
		return;

	double condition = nlen / (state->axis_length * length);
	if (state->has_normal &&
	    (condition < state->normal_conditioning ||
	     (condition == state->normal_conditioning && !lwgeom_point4d_lex_less(p, &state->normal_point))))
		return;

	state->normal_point = *p;
	state->normal = n;
	state->normal_error = dn;
	state->normal_length = nlen;
	state->normal_conditioning = condition;
	state->has_normal = true;
}

static bool
lwgeom_surface_slope_add_point(LWPLANESLOPESTATE *state, const POINT4D *p)
{
	if (state->phase == LWPLANE_FIND_ORIGIN)
	{
		if (!isfinite(p->x) || !isfinite(p->y) || !isfinite(p->z))
			return false;
		if (!state->has_origin || lwgeom_point4d_lex_less(p, &state->origin))
		{
			state->origin = *p;
			state->has_origin = true;
		}
		return true;
	}

	int exponent;
	POINT3D v = vec3_diff_scaled(p, &state->origin, &exponent);
	double length = vec3_length(v);
	if (length == 0)
		return true;

	if (state->phase == LWPLANE_FIND_DIRECTION)
	{
		int length_exponent;
		double fraction = frexp(length, &length_exponent);
		length_exponent += exponent;
		if (!state->has_direction || length_exponent > state->distance_exponent ||
		    (length_exponent == state->distance_exponent &&
		     (fraction > state->distance_fraction ||
		      (fraction == state->distance_fraction && lwgeom_point4d_lex_less(p, &state->direction)))))
		{
			state->direction = *p;
			state->distance_fraction = fraction;
			state->distance_exponent = length_exponent;
			state->has_direction = true;
		}
		return true;
	}

	POINT3D dv = vec3_diff_error(p, &state->origin, v, exponent);
	if (state->phase == LWPLANE_FIND_NORMAL)
	{
		lwgeom_surface_slope_try_normal(state, p, v, dv, length);
		return true;
	}

	POINT3D n = state->normal;
	double residual = fma(n.x, v.x, fma(n.y, v.y, n.z * v.z));
	double roundoff = 16.0 * DBL_EPSILON * state->normal_length * length +
			  vec3_abs_err_dot(v, state->normal_error) + vec3_abs_err_dot(n, dv) +
			  8.0 * DBL_EPSILON * (fabs(n.x * v.x) + fabs(n.y * v.y) + fabs(n.z * v.z));
	return fabs(residual) <= FP_TOLERANCE * state->normal_length * length + roundoff;
}

static bool
lwgeom_surface_slope_add_ptarray(LWPLANESLOPESTATE *state, const POINTARRAY *pa)
{
	for (uint32_t i = 0; i < pa->npoints; i++)
	{
		POINT4D p;
		if ((i & 1023) == 0)
			LW_ON_INTERRUPT(return false);
		getPoint4d_p(pa, i, &p);
		if (!lwgeom_surface_slope_add_point(state, &p))
			return false;
	}
	return true;
}

static void
lwgeom_slope_add_grade(LWPLANESLOPESTATE *state, const POINTARRAY *pa)
{
	if (pa->npoints < 2)
		return;

	POINT4D first, last;
	getPoint4d_p(pa, 0, &first);
	getPoint4d_p(pa, pa->npoints - 1, &last);
	int exponent;
	POINT3D direction = vec3_diff_scaled(&last, &first, &exponent);
	double horizontal = hypot(direction.x, direction.y);

	/* Coincident endpoints have no grade, even on a nonempty line. */
	if (horizontal == 0.0 && direction.z == 0.0)
		return;

	double grade = atan2(fabs(direction.z), horizontal);
	state->min_grade = state->has_grade ? fmin(state->min_grade, grade) : grade;
	state->max_grade = state->has_grade ? fmax(state->max_grade, grade) : grade;
	state->has_grade = true;
}

static bool
lwgeom_slope_collect_geom(LWPLANESLOPESTATE *state, const LWGEOM *geom)
{
	switch (geom->type)
	{
	case LINETYPE: {
		const POINTARRAY *pa = ((const LWLINE *)geom)->points;
		if (!lwgeom_surface_slope_add_ptarray(state, pa))
			return false;
		if (state->phase == LWPLANE_FIND_ORIGIN)
			lwgeom_slope_add_grade(state, pa);
		return true;
	}
	case TRIANGLETYPE: {
		const POINTARRAY *pa = ((const LWTRIANGLE *)geom)->points;
		state->has_surface |= pa->npoints > 0;
		return lwgeom_surface_slope_add_ptarray(state, pa);
	}
	case POLYGONTYPE: {
		const LWPOLY *poly = (const LWPOLY *)geom;
		state->has_surface |= poly->nrings > 0;
		for (uint32_t i = 0; i < poly->nrings; i++)
		{
			if (!lwgeom_surface_slope_add_ptarray(state, poly->rings[i]))
				return false;
		}
		return true;
	}
	default: {
		/* The type check has already rejected unsupported leaf types. */
		const LWCOLLECTION *col = lwgeom_as_lwcollection(geom);
		for (uint32_t i = 0; i < col->ngeoms; i++)
		{
			if (!lwgeom_slope_collect_geom(state, col->geoms[i]))
				return false;
		}
		return true;
	}
	}
}

/**
 * Compute the inclination of supported linework or planar surfaces.
 * On an unsupported type, raise an error and return false if the error
 * handler returns. Return false without writing slope for undefined slopes.
 */
bool
lwgeom_slope(const LWGEOM *geom, double *slope)
{
	LWPLANESLOPESTATE state = {0};

	if (!geom || !slope)
		return false;
	if (!lwgeom_slope_supported(geom))
	{
		lwerror("Argument must be a linear or polygonal surface geometry");
		return false;
	}

	/* Use a fixed origin and its farthest vertex as the baseline. The
	 * third pass picks the direction least parallel to that baseline.
	 * Validate all parts against this one plane, including interior rings.
	 * This keeps the result independent of the order of the faces. */
	for (LWPLANESLOPEPHASE phase = LWPLANE_FIND_ORIGIN; phase <= LWPLANE_VALIDATE; phase++)
	{
		state.phase = phase;
		if (!lwgeom_slope_collect_geom(&state, geom))
			return false;
		if (!state.has_origin || (phase == LWPLANE_FIND_DIRECTION && !state.has_direction))
			return false;
		if (phase == LWPLANE_FIND_DIRECTION)
		{
			int exponent;
			state.axis = vec3_diff_scaled(&state.direction, &state.origin, &exponent);
			state.axis_error = vec3_diff_error(&state.direction, &state.origin, state.axis, exponent);
			state.axis_length = vec3_length(state.axis);
		}
		if (phase == LWPLANE_FIND_NORMAL && !state.has_normal)
			break;
	}

	if (state.has_normal)
	{
		*slope = atan2(hypot(state.normal.x, state.normal.y), fabs(state.normal.z));
		return true;
	}

	/* Endpoint grade is only a fallback for collinear linework. */
	if (!state.has_surface && state.has_grade && state.max_grade - state.min_grade <= FP_TOLERANCE)
	{
		*slope = state.min_grade;
		return true;
	}
	return false;
}

double
lwtriangle_perimeter(const LWTRIANGLE *triangle)
{
	if (triangle->points)
		return ptarray_length(triangle->points);
	else
		return 0.0;
}

double
lwtriangle_perimeter_2d(const LWTRIANGLE *triangle)
{
	if (triangle->points)
		return ptarray_length_2d(triangle->points);
	else
		return 0.0;
}

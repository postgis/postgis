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
 * Copyright (C) 2025 PostGIS contributors
 * Basic NURBS curve support for PostGIS
 *
 **********************************************************************/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "liblwgeom_internal.h"
#include "lwgeom_log.h"

/**
 * Construct a new NURBS curve.
 *
 * Creates a NURBS (Non-Uniform Rational B-Spline) curve object from the
 * provided control points, optional weights, and optional knot vector.
 *
 * Validation and ownership:
 * - Returns NULL if degree is outside [1,10].
 * - If `weights` is non-NULL, `nweights` must equal the number of control points.
 * - If `knots` is non-NULL, `nknots` must equal npoints + degree + 1.
 * - Ownership of `points` is transferred to the returned curve (caller must not free it).
 * - `weights` and `knots`, if provided, are deep-copied into the new curve.
 *
 * Behavioral notes:
 * - If `weights` is NULL, the curve is treated as non-rational (implicit weights = 1.0).
 * - If `knots` is NULL, a uniform clamped knot vector will be generated on demand.
 *
 * @param srid Spatial reference identifier for the curve.
 * @param bbox Bounding box for the curve (can be NULL).
 * @param degree Polynomial degree of the curve (1..10).
 * @param points Control points array; ownership is transferred to the returned curve.
 * @param weights Optional weights array; copied when non-NULL.
 * @param knots Optional knot vector; copied when non-NULL.
 * @param nweights Number of entries in `weights` (must match point count if `weights` provided).
 * @param nknots Number of entries in `knots` (must equal npoints + degree + 1 if `knots` provided).
 * @return Pointer to the newly allocated LWNURBSCURVE, or NULL on invalid parameters.
 */
LWNURBSCURVE *
lwnurbscurve_construct(int32_t srid, GBOX *bbox, uint32_t degree, POINTARRAY *points,
                      const double *weights, const double *knots, uint32_t nweights, uint32_t nknots)
{
	LWNURBSCURVE *result;

	/* Validate degree: must be between 1 and 10 */
	if (degree < 1 || degree > 10)
	{
		lwerror("NURBS: degree %u outside valid range [1,10]", degree);
		return NULL;
	}

	/* Basic invariants */
	if (points && points->npoints > 0 && points->npoints < degree + 1)
	{
		lwerror("NURBS: npoints (%u) must be at least degree + 1 (%u)", points->npoints, degree + 1);
		return NULL;
	}
	if (points && weights && nweights != points->npoints)
	{
		lwerror("NURBS: nweights (%u) must equal number of control points (%u)", nweights, points->npoints);
		return NULL;
	}
	if (points && knots && nknots != points->npoints + degree + 1)
	{
		lwerror("NURBS: nknots (%u) must equal npoints + degree + 1 (%u)", nknots, points->npoints + degree + 1);
		return NULL;
	}

	/* Validate weight values */
	if (nweights > 0 && !weights)
	{
		lwerror("NURBS: weights is NULL but nweights = %u", nweights);
		return NULL;
	}
	for (uint32_t i = 0; i < nweights; i++)
	{
		if (!isfinite(weights[i]) || weights[i] <= 0.0)
		{
			lwerror("NURBS: weight[%u] = %g must be finite and > 0", i, weights[i]);
			return NULL;
		}
	}

	/* Validate knot vector monotonicity */
	if (nknots > 0 && !knots)
	{
		lwerror("NURBS: knots is NULL but nknots = %u", nknots);
		return NULL;
	}
	for (uint32_t i = 1; i < nknots; i++)
	{
		if (!isfinite(knots[i]) || knots[i] < knots[i - 1])
		{
			lwerror("NURBS: knot[%u] = %g must be finite and >= knot[%u] = %g",
			        i, knots[i], i - 1, knots[i - 1]);
			return NULL;
		}
	}

	result = lwalloc(sizeof(LWNURBSCURVE));
	result->type = NURBSCURVETYPE;
	result->srid = srid;
	result->bbox = bbox;
	result->degree = degree;
	result->nweights = nweights;
	result->nknots = nknots;

	/* Inherit dimensional flags from control points */
	if (points) {
		result->flags = points->flags;
		result->points = points; /* Take ownership - caller must not free */
	} else {
		/* Empty curve: no dimensional information available */
		result->flags = 0;
		result->points = NULL;
	}

	/* Deep copy weights array for rational NURBS */
	if (weights && nweights > 0) {
		result->weights = lwalloc(sizeof(double) * nweights);
		memcpy(result->weights, weights, sizeof(double) * nweights);
	} else {
		/* Non-rational NURBS: all weights implicitly 1.0 */
		result->weights = NULL;
	}

	/* Deep copy knot vector for explicit parameterization */
	if (knots && nknots > 0) {
		result->knots = lwalloc(sizeof(double) * nknots);
		memcpy(result->knots, knots, sizeof(double) * nknots);
	} else {
		/* No knots: uniform parameterization will be generated when needed */
		result->knots = NULL;
	}

	return result;
}

/**
 * Construct an empty NURBS curve
 *
 * Creates a valid but empty NURBS curve with specified dimensional flags.
 * Empty curves contain no control points but maintain proper structure
 * for dimensional consistency in PostGIS operations.
 *
 * @param srid Spatial reference system identifier
 * @param hasz True if curve should support Z coordinates
 * @param hasm True if curve should support M coordinates
 * @return Empty NURBS curve with specified dimensions
 */
LWNURBSCURVE *
lwnurbscurve_construct_empty(int32_t srid, char hasz, char hasm)
{
	LWNURBSCURVE *result = lwalloc(sizeof(LWNURBSCURVE));
	result->type = NURBSCURVETYPE;
	result->flags = lwflags(hasz, hasm, 0);
	result->srid = srid;
	result->bbox = NULL;
	result->degree = 1;
	result->points = ptarray_construct_empty(hasz, hasm, 1);
	result->weights = NULL;
	result->nweights = 0;
	result->knots = NULL;
	result->nknots = 0;
	return result;
}

/**
 * Free NURBS curve memory
 *
 * Recursively frees all memory associated with a NURBS curve,
 * including bounding box, control points, weights, and knot vector.
 * Safe to call with NULL pointer.
 *
 * @param curve NURBS curve to free (can be NULL)
 */
void
lwnurbscurve_free(LWNURBSCURVE *curve)
{
	if (!curve) return;

	if (curve->bbox)
		lwfree(curve->bbox);

	if (curve->points)
		ptarray_free(curve->points);

	if (curve->weights)
		lwfree(curve->weights);

	if (curve->knots)
		lwfree(curve->knots);

	lwfree(curve);
}

/**
 * Deep clone NURBS curve
 *
 * Creates a complete independent copy of a NURBS curve.
 * All arrays (points, weights, knots) are deep-copied,
 * ensuring the clone can be modified without affecting the original.
 *
 * @param curve Source NURBS curve to clone
 * @return Deep copy of the curve, or NULL if input is NULL
 */
LWNURBSCURVE *
lwnurbscurve_clone_deep(const LWNURBSCURVE *curve)
{
	if (!curve) return NULL;

	/* Deep clone control points array */
	POINTARRAY *points = curve->points ? ptarray_clone_deep(curve->points) : NULL;

	/* Clone bbox if it exists */
	GBOX *bbox = curve->bbox ? gbox_copy(curve->bbox) : NULL;

	/* lwnurbscurve_construct will deep-copy weights and knots arrays */
	LWNURBSCURVE *result = lwnurbscurve_construct(curve->srid, bbox, curve->degree, points,
	                             curve->weights, curve->knots,
	                             curve->nweights, curve->nknots);
	if (!result)
	{
		ptarray_free(points);
		if (bbox) lwfree(bbox);
	}
	return result;
}

LWNURBSCURVE *
lwnurbscurve_force_dims(const LWNURBSCURVE *curve, int hasz, int hasm, double zval, double mval)
{
	POINTARRAY *points;

	if (!curve)
		return NULL;

	if (!curve->points || curve->points->npoints == 0)
		return lwnurbscurve_construct_empty(curve->srid, hasz, hasm);

	points = ptarray_force_dims(curve->points, hasz, hasm, zval, mval);

	LWNURBSCURVE *result = lwnurbscurve_construct(curve->srid, NULL, curve->degree, points,
	                              curve->weights, curve->knots,
	                              curve->nweights, curve->nknots);
	if (!result)
	{
		ptarray_free(points);
	}
	return result;
}

/**
 * Generate uniform knot vector for NURBS curve
 *
 * Creates a clamped uniform knot vector suitable for standard NURBS curves.
 * The knot vector has:
 * - (degree+1) repeated knots at the start (value 0.0) for clamping
 * - (degree+1) repeated knots at the end (value 1.0) for clamping
 * - Internal knots uniformly distributed between 0 and 1
 *
 * This ensures the curve starts at the first control point and ends
 * at the last control point (clamped behavior).
 *
 * Mathematical constraint: nknots = npoints + degree + 1
 *
 * @param degree Polynomial degree of the curve
 * @param npoints Number of control points
 * @param nknots_out Output parameter for knot vector size
 * @return Newly allocated uniform knot vector
 */
static double *
lwnurbscurve_generate_uniform_knots(uint32_t degree, uint32_t npoints, uint32_t *nknots_out)
{
	double *knots;
	uint32_t nknots, i;

	/* Input validation to prevent underflow */
	if (degree == 0 || npoints < degree + 1) {
		if (nknots_out) *nknots_out = 0;
		return NULL;
	}

	nknots = npoints + degree + 1;

	knots = lwalloc(sizeof(double) * nknots);
	if (!knots) {
		*nknots_out = 0;
		return NULL;
	}

	/* Clamp start: first (degree+1) knots set to 0.0 */
	for (i = 0; i <= degree; i++) {
		knots[i] = 0.0;
	}

	/* Clamp end: last (degree+1) knots set to 1.0 */
	for (i = nknots - degree - 1; i < nknots; i++) {
		knots[i] = 1.0;
	}

	/* Distribute internal knots uniformly in (0,1) interval */
	if (nknots > 2 * (degree + 1)) {
		uint32_t internal_knots = nknots - 2 * (degree + 1);
		for (i = 0; i < internal_knots; i++) {
			/* Uniform distribution: 1/(n+1), 2/(n+1), ..., n/(n+1) */
			knots[degree + 1 + i] = (double)(i + 1) / (internal_knots + 1);
		}
	}

	*nknots_out = nknots;
	return knots;
}

/**
 * Retrieve a knot vector suitable for WKB serialization.
 *
 * Returns a newly-allocated knot vector for the given NURBS curve. If the curve
 * has an explicit knot vector it is deep-copied; otherwise a clamped uniform
 * knot vector is generated from the curve degree and number of control points.
 *
 * The caller is responsible for freeing the returned array. If `curve` is NULL
 * or has no control points, `*nknots_out` is set to 0 and NULL is returned.
 *
 * @param curve Source NURBS curve.
 * @param nknots_out Output location which will be set to the number of knots
 *                   in the returned array (set to 0 on NULL/empty input).
 * @return Newly allocated array of knots, or NULL for invalid/empty curves.
 */
double *
lwnurbscurve_get_or_generate_knots(const LWNURBSCURVE *curve, uint32_t *nknots_out)
{
	/* Validate input parameters */
	if (!curve || !curve->points) {
		*nknots_out = 0;
		return NULL;
	}

	/* Use explicit knot vector if available */
	if (curve->knots && curve->nknots > 0) {
		double *knots = lwalloc(sizeof(double) * curve->nknots);
		memcpy(knots, curve->knots, sizeof(double) * curve->nknots);
		*nknots_out = curve->nknots;
		return knots;
	}

	/* Generate uniform knot vector on demand */
	return lwnurbscurve_generate_uniform_knots(curve->degree, curve->points->npoints, nknots_out);
}

/**
 * Cast a NURBS curve to the generic LWGEOM type.
 *
 * This performs a safe, no-op pointer cast from LWNURBSCURVE to LWGEOM
 * so the curve can be used with APIs expecting LWGEOM without changing
 * ownership or copying data.
 *
 * @param obj NURBS curve to cast (may be NULL)
 * @return The same pointer value cast to LWGEOM*, or NULL if `obj` is NULL
 */
LWGEOM *
lwnurbscurve_as_lwgeom(const LWNURBSCURVE *obj)
{
	return (LWGEOM *)obj;
}

/**
 * Cast a generic LWGEOM to a NURBS curve.
 *
 * This performs a safe type check and cast from LWGEOM to LWNURBSCURVE.
 * Returns NULL if the input is not a NURBS curve type.
 *
 * @param lwgeom Geometry to cast (may be NULL)
 * @return The same pointer cast to LWNURBSCURVE*, or NULL if not a NURBSCURVE
 */
LWNURBSCURVE *
lwgeom_as_lwnurbscurve(const LWGEOM *lwgeom)
{
	if ( lwgeom == NULL ) return NULL;
	if ( lwgeom->type == NURBSCURVETYPE )
		return (LWNURBSCURVE *)lwgeom;
	else return NULL;
}

/**
 * Get the control points from a NURBS curve.
 *
 * Returns the POINTARRAY containing the control points that define
 * the NURBS curve. The returned pointer points directly to the curve's
 * internal data structure and should not be modified or freed.
 *
 * @param curve NURBS curve to extract control points from (must not be NULL)
 * @return Pointer to the control points array, or NULL if curve is NULL
 */
POINTARRAY *
lwnurbscurve_get_control_points(const LWNURBSCURVE *curve)
{
	if ( curve == NULL ) return NULL;
	return curve->points;
}

/**
 * Find the knot span index for parameter u (Algorithm A2.1 from "The NURBS Book").
 *
 * Uses binary search to find the knot span [u_i, u_{i+1}) containing parameter u.
 * This is the index i such that knots[i] <= u < knots[i+1].
 *
 * For a NURBS curve with n control points and degree p, the knot vector has
 * n + p + 1 knots. Valid parameter values are in [knots[p], knots[n]].
 *
 * @param degree polynomial degree of the NURBS curve
 * @param u parameter value to locate
 * @param knots knot vector array
 * @param npoints number of control points
 * @return knot span index i where knots[i] <= u < knots[i+1]
 */
static uint32_t
lwnurbscurve_find_span(uint32_t degree, double u, const double *knots, uint32_t npoints)
{
	uint32_t low, high, mid;

	/* Special case: u at end of parameter range */
	if (u >= knots[npoints]) {
		return npoints - 1;
	}

	/* Special case: u at start of parameter range */
	if (u <= knots[degree]) {
		return degree;
	}

	/* Binary search for the knot span */
	low = degree;
	high = npoints;
	mid = (low + high) / 2;

	while (u < knots[mid] || u >= knots[mid + 1]) {
		if (u < knots[mid]) {
			high = mid;
		} else {
			low = mid;
		}
		mid = (low + high) / 2;
	}

	return mid;
}

/* Clamped NURBS interpolate their end control points over nonzero end spans. */
bool
lwnurbscurve_endpoint_is_control_point(const LWNURBSCURVE *curve, bool at_end)
{
	const double *knots = curve->knots;
	if (!knots)
		return true; /* Implicit knots are uniformly clamped. */

	uint32_t npoints = curve->points->npoints;
	if (at_end)
		return knots[npoints] == knots[curve->nknots - 1] && knots[npoints - 1] < knots[npoints];
	uint32_t degree = curve->degree;
	return knots[0] == knots[degree] && knots[degree] < knots[degree + 1];
}

/**
 * Evaluates a NURBS curve at parameter t using De Boor's algorithm.
 *
 * Implements Algorithm A4.1 from "The NURBS Book" (Piegl & Tiller).
 * This iterative algorithm is O(p^2) where p is the degree, compared to
 * O(2^p) for the naive recursive Cox-de Boor approach.
 *
 * For rational NURBS, uses homogeneous coordinates (wx, wy, wz, w) throughout
 * the computation, then projects back to Cartesian coordinates at the end.
 *
 * @param curve NURBS curve to evaluate
 * @param t parameter value (typically in [0,1])
 * @return point on the curve at parameter t, or empty point if curve is invalid
 */
LWPOINT *
lwnurbscurve_evaluate(const LWNURBSCURVE *curve, double t)
{
	POINT4D result;
	uint32_t j, k;
	double *knots;
	uint32_t nknots;
	char hasz, hasm;
	LWPOINT *lwpoint;
	uint32_t span;
	uint32_t degree;
	POINT4D *temp;  /* Temporary array for De Boor algorithm */
	double alpha;
	double *weights;  /* Temporary weights array for De Boor algorithm */

	/* Validate input */
	if (!curve)
		return lwpoint_construct_empty(SRID_UNKNOWN, 0, 0);
	if (!curve->points || curve->points->npoints == 0)
		return lwpoint_construct_empty(curve->srid, FLAGS_GET_Z(curve->flags), FLAGS_GET_M(curve->flags));

	/* Get dimensional flags */
	hasz = FLAGS_GET_Z(curve->flags);
	hasm = FLAGS_GET_M(curve->flags);
	degree = curve->degree;

	/* Clamp normalized parameter t to [0,1]. */
	if (t < 0.0)
		t = 0.0;
	else if (t > 1.0)
		t = 1.0;

	/* At a clamped endpoint, return the stored coordinate exactly. A round
	 * trip through homogeneous coordinates can move it by an ulp and make
	 * a compound curve appear disconnected. */
	bool at_end = t == 1.0;
	if ((t == 0.0 || at_end) && lwnurbscurve_endpoint_is_control_point(curve, at_end))
	{
		uint32_t index = at_end ? curve->points->npoints - 1 : 0;
		getPoint4d_p(curve->points, index, &result);
		return lwpoint_make(curve->srid, hasz, hasm, &result);
	}

	/* Get knot vector for evaluation */
	knots = lwnurbscurve_get_or_generate_knots(curve, &nknots);
	if (!knots || nknots == 0) {
		lwfree(knots);
		return lwpoint_construct_empty(curve->srid, hasz, hasm);
	}

	/* Remap parameter from [0,1] to knot vector range [knots[degree], knots[npoints]] */
	t = knots[degree] + t * (knots[curve->points->npoints] - knots[degree]);

	/* Find the knot span containing parameter t (Algorithm A2.1) */
	span = lwnurbscurve_find_span(degree, t, knots, curve->points->npoints);

	/* Allocate temporary arrays for De Boor iteration (degree+1 points) */
	temp = lwalloc(sizeof(POINT4D) * (degree + 1));
	weights = lwalloc(sizeof(double) * (degree + 1));

	/* Initialize temp array with control points and weights.
	 * For rational curves: store (w*x, w*y, w*z, w) in homogeneous coordinates
	 * For non-rational: weights are 1.0 */
	for (j = 0; j <= degree; j++) {
		uint32_t cp_idx = span - degree + j;
		POINT4D cp;

		getPoint4d_p(curve->points, cp_idx, &cp);
		weights[j] = (curve->weights && cp_idx < curve->nweights) ?
		              curve->weights[cp_idx] : 1.0;

		/* Store in homogeneous coordinates (w*P) */
		temp[j].x = cp.x * weights[j];
		temp[j].y = cp.y * weights[j];
		temp[j].z = hasz ? cp.z * weights[j] : 0.0;
		temp[j].m = hasm ? cp.m * weights[j] : 0.0;
	}

	/* De Boor iteration (Algorithm A4.1) in homogeneous space */
	for (k = 1; k <= degree; k++) {
		for (j = degree; j >= k; j--) {
			uint32_t knot_idx = span - degree + j;
			double denom = knots[knot_idx + degree - k + 1] - knots[knot_idx];

			if (denom != 0.0) {
				alpha = (t - knots[knot_idx]) / denom;

				/* Linear interpolation in homogeneous space */
				temp[j].x = (1.0 - alpha) * temp[j-1].x + alpha * temp[j].x;
				temp[j].y = (1.0 - alpha) * temp[j-1].y + alpha * temp[j].y;
				if (hasz) temp[j].z = (1.0 - alpha) * temp[j-1].z + alpha * temp[j].z;
				if (hasm) temp[j].m = (1.0 - alpha) * temp[j-1].m + alpha * temp[j].m;

				/* Also interpolate weights */
				weights[j] = (1.0 - alpha) * weights[j-1] + alpha * weights[j];
			}
		}
	}

	/* Result is in temp[degree], stored in homogeneous coordinates (w*P)
	 * Project back to Cartesian by dividing by weight */
	result = temp[degree];
	if (weights[degree] != 0.0 && weights[degree] != 1.0) {
		result.x /= weights[degree];
		result.y /= weights[degree];
		if (hasz) result.z /= weights[degree];
		if (hasm) result.m /= weights[degree];
	}

	lwfree(weights);

	lwfree(temp);
	lwfree(knots);

	lwpoint = lwpoint_construct(curve->srid, NULL, ptarray_construct_empty(hasz, hasm, 1));
	ptarray_append_point(lwpoint->point, &result, LW_TRUE);
	return lwpoint;
}

/**
 * Converts a NURBS curve to a LineString by uniform sampling.
 *
 * Evaluates the NURBS curve at uniformly distributed parameter values
 * to create a piecewise linear approximation.
 *
 * @param curve NURBS curve to convert
 * @param num_segments number of segments in the resulting LineString
 * @return LineString approximation of the NURBS curve
 */
LWLINE *
lwnurbscurve_to_linestring(const LWNURBSCURVE *curve, uint32_t num_segments)
{
	POINTARRAY *pts;
	uint32_t i;
	char hasz, hasm;

	/* Get dimensional flags */
	hasz = curve ? FLAGS_GET_Z(curve->flags) : 0;
	hasm = curve ? FLAGS_GET_M(curve->flags) : 0;

	/* Validate input */
	if (!curve || !curve->points || curve->points->npoints == 0)
		return lwline_construct_empty(curve ? curve->srid : SRID_UNKNOWN, hasz, hasm);

	/* Ensure minimum number of segments */
	if (num_segments < 2) num_segments = 2;

	/* Create point array for result */
	pts = ptarray_construct_empty(hasz, hasm, num_segments + 1);

	/* Sample the curve at uniform parameter intervals */
	for (i = 0; i <= num_segments; i++) {
		double t = (double)i / num_segments;
		LWPOINT *pt = lwnurbscurve_evaluate(curve, t);
		POINT4D p4d;

		if (pt && pt->point && pt->point->npoints > 0) {
			getPoint4d_p(pt->point, 0, &p4d);
			ptarray_append_point(pts, &p4d, LW_TRUE);
		}

		if (pt) lwpoint_free(pt);
	}

	return lwline_construct(curve->srid, NULL, pts);
}

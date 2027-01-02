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
 * Copyright 2001-2006 Refractions Research Inc.
 * Copyright 2010 Nicklas Avén
 * Copyright 2012 Paul Ramsey
 * Copyright 2019 Darafei Praliaskouski
 *
 **********************************************************************/

#include <float.h>
#include <limits.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>

#include "../postgis_config.h"
// #define POSTGIS_DEBUG_LEVEL 5

#include "measures.h"
#include "lwgeom_log.h"

/*
 * Fast-filtered exact 2x2 bilinear expansion arithmetic (FMA + Shewchuk) for 2D
 * point-segment and segment-segment fallback when ordinary double arithmetic
 * cancels heavily, underflows, or overflows.
 */
static inline void
lw_two_sum(double a, double b, double *s, double *e)
{
	double x = a + b;
	double bv = x - a;
	double av = x - bv;
	*s = x;
	*e = (a - av) + (b - bv);
}

/*
 * Exact difference a - b = (s + e) * 2^shift for all finite IEEE-754 doubles
 * without overflow (shift is 0 or 1).
 */
static inline void
lw_two_diff_scaled(double a, double b, double *s, double *e, int *shift)
{
	if (fabs(a) > 0x1p1021 || fabs(b) > 0x1p1021)
	{
		if (fabs(a) > 0x1p900 && fabs(b) > 0x1p900)
		{
			a *= 0.5;
			b *= 0.5;
			*shift = 1;
			lw_two_sum(a, -b, s, e);
			return;
		}
		*shift = 0;
		if (fabs(a) >= fabs(b))
		{
			*s = a;
			*e = -b;
		}
		else
		{
			*s = -b;
			*e = a;
		}
		return;
	}
	*shift = 0;
	lw_two_sum(a, -b, s, e);
}

static int
lw_grow_expansion(double *e, int elen, double b)
{
	double q = b;
	int hidx = 0;
	for (int i = 0; i < elen; i++)
	{
		double sum, hh;
		lw_two_sum(q, e[i], &sum, &hh);
		q = sum;
		if (hh != 0.0)
			e[hidx++] = hh;
	}
	if (q != 0.0 || hidx == 0)
		e[hidx++] = q;
	return hidx;
}

static int
lw_compress_expansion(double *e, int elen)
{
	double h[32];
	double Q;
	int bottom;
	int top = 0;

	if (elen <= 1)
		return elen;

	Q = e[elen - 1];
	bottom = elen - 1;

	for (int i = elen - 2; i >= 0; i--)
	{
		double q, hh;
		lw_two_sum(Q, e[i], &q, &hh);
		if (hh != 0.0)
		{
			h[bottom--] = q;
			Q = hh;
		}
		else
		{
			Q = q;
		}
	}
	h[bottom] = Q;

	Q = h[bottom];
	for (int i = bottom + 1; i < elen; i++)
	{
		double q, hh;
		lw_two_sum(h[i], Q, &q, &hh);
		if (hh != 0.0)
			e[top++] = hh;
		Q = q;
	}
	if (Q != 0.0 || top == 0)
		e[top++] = Q;
	return top;
}

typedef struct {
	double m;
	int e;
} lw_exp_term;

static inline void
lw_push_exact_prod(lw_exp_term *terms, int *n, double x, double y, int base_e)
{
	if (x == 0.0 || y == 0.0)
		return;
	int ex, ey, ep;
	double mx = frexp(x, &ex);
	double my = frexp(y, &ey);
	double p = mx * my;
	double err = fma(mx, my, -p);
	double mp = frexp(p, &ep);
	terms[(*n)++] = (lw_exp_term){mp, ex + ey + base_e + ep};
	if (err != 0.0)
	{
		int ee;
		double me = frexp(err, &ee);
		terms[(*n)++] = (lw_exp_term){me, ex + ey + base_e + ee};
	}
}

/*
 * Evaluate exact bilinear form:
 *   F = (a1 - a0) * (b1 - b0) + sign_cd * (c1 - c0) * (d1 - d0)
 * returned as normalized val_out * 2^exp_out (val_out in [0.5, 1) or exact 0.0).
 * Exponent-windowed Shewchuk expansion avoids subnormal/overflow loss for all
 * finite binary64 inputs, including >106-bit cancellation and lo*lo products.
 */
static void
lw_bilinear_exact(double a1,
		  double a0,
		  double b1,
		  double b0,
		  double c1,
		  double c0,
		  double d1,
		  double d0,
		  double sign_cd,
		  double *val_out,
		  int *exp_out)
{
	if (!isfinite(a1) || !isfinite(a0) || !isfinite(b1) || !isfinite(b0) ||
	    !isfinite(c1) || !isfinite(c0) || !isfinite(d1) || !isfinite(d0))
	{
		*val_out = NAN;
		*exp_out = 0;
		return;
	}

	double ah, al, bh, bl, ch, cl, dh, dl;
	int sa, sb, sc, sd;
	lw_two_diff_scaled(a1, a0, &ah, &al, &sa);
	lw_two_diff_scaled(b1, b0, &bh, &bl, &sb);
	lw_two_diff_scaled(c1, c0, &ch, &cl, &sc);
	lw_two_diff_scaled(d1, d0, &dh, &dl, &sd);
	ch *= sign_cd;
	cl *= sign_cd;

	lw_exp_term terms[16];
	int n = 0;
	int sab = sa + sb;
	int scd = sc + sd;
	lw_push_exact_prod(terms, &n, ah, bh, sab);
	lw_push_exact_prod(terms, &n, ah, bl, sab);
	lw_push_exact_prod(terms, &n, al, bh, sab);
	lw_push_exact_prod(terms, &n, al, bl, sab);
	lw_push_exact_prod(terms, &n, ch, dh, scd);
	lw_push_exact_prod(terms, &n, ch, dl, scd);
	lw_push_exact_prod(terms, &n, cl, dh, scd);
	lw_push_exact_prod(terms, &n, cl, dl, scd);

	while (n > 0)
	{
		int top_e = terms[0].e;
		for (int i = 1; i < n; i++)
		{
			if (terms[i].e > top_e)
				top_e = terms[i].e;
		}

		double exp_buf[32];
		int elen = 0;
		int rem = 0;
		for (int i = 0; i < n; i++)
		{
			int de = terms[i].e - top_e;
			if (de >= -900)
				elen = lw_grow_expansion(exp_buf, elen, ldexp(terms[i].m, de));
			else
				terms[rem++] = terms[i];
		}

		elen = lw_compress_expansion(exp_buf, elen);
		if (elen == 0 || exp_buf[elen - 1] == 0.0)
		{
			n = rem;
			continue;
		}

		int lead_e;
		frexp(exp_buf[elen - 1], &lead_e);
		if (rem == 0 || lead_e > -830)
		{
			double sum = 0.0;
			int sum_e;
			for (int i = 0; i < elen; i++)
				sum += exp_buf[i];
			*val_out = frexp(sum, &sum_e);
			*exp_out = top_e + sum_e;
			return;
		}

		for (int i = 0; i < elen; i++)
		{
			if (exp_buf[i] != 0.0)
			{
				int te;
				double mt = frexp(exp_buf[i], &te);
				terms[rem++] = (lw_exp_term){mt, top_e + te};
			}
		}
		n = rem;
	}

	*val_out = 0.0;
	*exp_out = 0;
}

static int
lw_bilinear_sign(double a1, double a0, double b1, double b0, double c1, double c0, double d1, double d0, double sign_cd)
{
	double val;
	int exp;
	lw_bilinear_exact(a1, a0, b1, b0, c1, c0, d1, d0, sign_cd, &val, &exp);
	return (val > 0.0) - (val < 0.0);
}

/*
 * Exact sign of (b - a) x (c - a) = (bx - ax)(cy - ay) - (by - ay)(cx - ax).
 * Fast filter error bound: with u = 2^-53 = DBL_EPSILON / 2, each difference and
 * product adds at most u relative error plus <= DBL_TRUE_MIN/2 on underflow,
 * so |det_fp - det_exact| <= 4.01*u*(|detleft| + |detright|) + 4*DBL_MIN;
 * 4*DBL_EPSILON (= 8*u) is strictly conservative.
 */
int
lw_cross_sign_exact(const POINT2D *a, const POINT2D *b, const POINT2D *c)
{
	double ax = b->x - a->x;
	double by = c->y - a->y;
	double ay = b->y - a->y;
	double bx = c->x - a->x;
	if (fabs(ax) < 1e150 && fabs(by) < 1e150 && fabs(ay) < 1e150 && fabs(bx) < 1e150)
	{
		double detleft = ax * by;
		double detright = ay * bx;
		double det = detleft - detright;
		double err = (4.0 * DBL_EPSILON) * (fabs(detleft) + fabs(detright)) + 4.0 * DBL_MIN;
		if (isfinite(det) && isfinite(err) && fabs(det) > err)
			return (det > 0.0) - (det < 0.0);
	}
	return lw_bilinear_sign(b->x, a->x, c->y, a->y, b->y, a->y, c->x, a->x, -1.0);
}

/*
 * Exact perpendicular distance from C to infinite line AB (A != B).
 * Endpoints are canonicalized by the caller so (C, A, B) and (C, B, A) are bit-identical.
 */
static double
lw_pt_seg_perp_dist_exact(const POINT2D *C, const POINT2D *A, const POINT2D *B)
{
	double det_v;
	int det_e;
	lw_bilinear_exact(A->y, C->y, B->x, A->x, A->x, C->x, B->y, A->y, -1.0, &det_v, &det_e);
	if (det_v == 0.0)
		return 0.0;
	if (!isfinite(det_v))
		return det_v;

	double dxh, dxl, dyh, dyl;
	int sx, sy;
	lw_two_diff_scaled(B->x, A->x, &dxh, &dxl, &sx);
	lw_two_diff_scaled(B->y, A->y, &dyh, &dyl, &sy);
	int ex = (dxh != 0.0) ? (ilogb(dxh) + sx) : INT_MIN;
	int ey = (dyh != 0.0) ? (ilogb(dyh) + sy) : INT_MIN;
	int max_e = (ex > ey) ? ex : ey;
	double nx = ldexp(dxh, sx - max_e) + ldexp(dxl, sx - max_e);
	double ny = ldexp(dyh, sy - max_e) + ldexp(dyl, sy - max_e);
	double len_m = hypot(nx, ny);
	return ldexp(fabs(det_v) / len_m, det_e - max_e);
}

/*
 * Exact projection region of C onto segment AB:
 *   -1 if dot(C - A, B - A) <= 0 (closest to A)
 *    1 if dot(C - B, B - A) >= 0 (closest to B)
 *    0 if strictly interior, with exact r in (0, 1) via dot_a / (dot_a - dot_b).
 */
static int
lw_pt_seg_proj_region_exact(const POINT2D *C, const POINT2D *A, const POINT2D *B, double *t_near_out, bool *near_b_out)
{
	double va, vb;
	int ea, eb;
	lw_bilinear_exact(C->x, A->x, B->x, A->x, C->y, A->y, B->y, A->y, 1.0, &va, &ea);
	if (va <= 0.0)
		return -1;

	lw_bilinear_exact(C->x, B->x, B->x, A->x, C->y, B->y, B->y, A->y, 1.0, &vb, &eb);
	if (vb >= 0.0)
		return 1;

	if (t_near_out && isfinite(va) && isfinite(vb))
	{
		bool near_b = (eb < ea) || (eb == ea && -vb < va);
		int me = (ea > eb) ? ea : eb;
		double da = ldexp(va, ea - me);
		double db = ldexp(-vb, eb - me);
		*t_near_out = (near_b ? db : da) / (da + db);
		if (near_b_out)
			*near_b_out = near_b;
	}
	return 0;
}

/*------------------------------------------------------------------------------------------------------------
Initializing functions
The functions starting the distance-calculation processes
--------------------------------------------------------------------------------------------------------------*/

LWGEOM *
lwgeom_closest_line(const LWGEOM *lw1, const LWGEOM *lw2)
{
	return lw_dist2d_distanceline(lw1, lw2, lw1->srid, DIST_MIN);
}

LWGEOM *
lwgeom_furthest_line(const LWGEOM *lw1, const LWGEOM *lw2)
{
	return lw_dist2d_distanceline(lw1, lw2, lw1->srid, DIST_MAX);
}

LWGEOM *
lwgeom_closest_point(const LWGEOM *lw1, const LWGEOM *lw2)
{
	return lw_dist2d_distancepoint(lw1, lw2, lw1->srid, DIST_MIN);
}

LWGEOM *
lwgeom_furthest_point(const LWGEOM *lw1, const LWGEOM *lw2)
{
	return lw_dist2d_distancepoint(lw1, lw2, lw1->srid, DIST_MAX);
}

void
lw_dist2d_distpts_init(DISTPTS *dl, int mode)
{
	dl->twisted = -1;
	dl->p1.x = dl->p1.y = 0.0;
	dl->p2.x = dl->p2.y = 0.0;
	dl->mode = mode;
	dl->tolerance = 0.0;
	if (mode == DIST_MIN)
		dl->distance = FLT_MAX;
	else
		dl->distance = -1 * FLT_MAX;
}

static void
lw_dist2d_distpts_set(DISTPTS *dl, double distance, const POINT2D *p1, const POINT2D *p2)
{
	int update = (dl->mode == DIST_MIN) ? (distance < dl->distance) : (distance > dl->distance);
	if (update)
	{
		dl->distance = distance;
		dl->p1 = *p1;
		dl->p2 = *p2;
	}
}

/**
Function initializing shortestline and longestline calculations.
*/
LWGEOM *
lw_dist2d_distanceline(const LWGEOM *lw1, const LWGEOM *lw2, int32_t srid, int mode)
{
	double x1, x2, y1, y2;

	double initdistance = (mode == DIST_MIN ? DBL_MAX : -1.0);
	DISTPTS thedl;
	LWPOINT *lwpoints[2];
	LWGEOM *result;

	thedl.mode = mode;
	thedl.distance = initdistance;
	thedl.tolerance = 0.0;

	LWDEBUG(2, "lw_dist2d_distanceline is called");

	if (!lw_dist2d_comp(lw1, lw2, &thedl))
	{
		/*should never get here. all cases ought to be error handled earlier*/
		lwerror("Some unspecified error.");
		return (LWGEOM *)lwcollection_construct_empty(COLLECTIONTYPE, srid, 0, 0);
	}

	/*if thedl.distance is unchanged there where only empty geometries input*/
	if (thedl.distance == initdistance)
	{
		LWDEBUG(3, "didn't find geometries to measure between, returning null");
		result = (LWGEOM *)lwcollection_construct_empty(COLLECTIONTYPE, srid, 0, 0);
	}
	else
	{
		x1 = thedl.p1.x;
		y1 = thedl.p1.y;
		x2 = thedl.p2.x;
		y2 = thedl.p2.y;

		lwpoints[0] = lwpoint_make2d(srid, x1, y1);
		lwpoints[1] = lwpoint_make2d(srid, x2, y2);

		result = (LWGEOM *)lwline_from_ptarray(srid, 2, lwpoints);
		lwpoint_free(lwpoints[0]);
		lwpoint_free(lwpoints[1]);
	}
	return result;
}

/**
Function initializing closestpoint calculations.
*/
LWGEOM *
lw_dist2d_distancepoint(const LWGEOM *lw1, const LWGEOM *lw2, int32_t srid, int mode)
{
	double x, y;
	DISTPTS thedl;
	double initdistance = (mode == DIST_MIN ? DBL_MAX : -1.0);
	LWGEOM *result;

	thedl.mode = mode;
	thedl.distance = initdistance;
	thedl.tolerance = 0;

	LWDEBUG(2, "lw_dist2d_distancepoint is called");

	if (!lw_dist2d_comp(lw1, lw2, &thedl))
	{
		/*should never get here. all cases ought to be error handled earlier*/
		lwerror("Some unspecified error.");
		return (LWGEOM *)lwcollection_construct_empty(COLLECTIONTYPE, srid, 0, 0);
	}
	if (thedl.distance == initdistance)
	{
		LWDEBUG(3, "didn't find geometries to measure between, returning null");
		result = (LWGEOM *)lwcollection_construct_empty(COLLECTIONTYPE, srid, 0, 0);
	}
	else
	{
		x = thedl.p1.x;
		y = thedl.p1.y;
		result = (LWGEOM *)lwpoint_make2d(srid, x, y);
	}
	return result;
}

/**
Function initializing max distance calculation
*/
double
lwgeom_maxdistance2d(const LWGEOM *lw1, const LWGEOM *lw2)
{
	LWDEBUG(2, "lwgeom_maxdistance2d is called");

	return lwgeom_maxdistance2d_tolerance(lw1, lw2, 0.0);
}

/**
Function handling max distance calculations and dfullywithin calculations.
The difference is just the tolerance.
*/
double
lwgeom_maxdistance2d_tolerance(const LWGEOM *lw1, const LWGEOM *lw2, double tolerance)
{
	/*double thedist;*/
	DISTPTS thedl;
	LWDEBUG(2, "lwgeom_maxdistance2d_tolerance is called");
	thedl.mode = DIST_MAX;
	thedl.distance = -1;
	thedl.tolerance = tolerance;
	if (lw_dist2d_comp(lw1, lw2, &thedl))
		return thedl.distance;

	/*should never get here. all cases ought to be error handled earlier*/
	lwerror("Some unspecified error.");
	return -1;
}

/**
	Function initializing min distance calculation
*/
double
lwgeom_mindistance2d(const LWGEOM *lw1, const LWGEOM *lw2)
{
	return lwgeom_mindistance2d_tolerance(lw1, lw2, 0.0);
}

/**
	Function handling min distance calculations and dwithin calculations.
	The difference is just the tolerance.
*/
double
lwgeom_mindistance2d_tolerance(const LWGEOM *lw1, const LWGEOM *lw2, double tolerance)
{
	DISTPTS thedl;
	LWDEBUG(2, "lwgeom_mindistance2d_tolerance is called");
	thedl.mode = DIST_MIN;
	thedl.distance = FLT_MAX;
	thedl.tolerance = tolerance;
	if (lw_dist2d_comp(lw1, lw2, &thedl))
		return thedl.distance;
	/*should never get here. all cases ought to be error handled earlier*/
	lwerror("Some unspecified error.");
	return FLT_MAX;
}

/*------------------------------------------------------------------------------------------------------------
End of Initializing functions
--------------------------------------------------------------------------------------------------------------*/

/*------------------------------------------------------------------------------------------------------------
Preprocessing functions
Functions preparing geometries for distance-calculations
--------------------------------------------------------------------------------------------------------------*/

/**
	This function just deserializes geometries
	Bboxes is not checked here since it is the subgeometries
	bboxes we will use anyway.
*/
int
lw_dist2d_comp(const LWGEOM *lw1, const LWGEOM *lw2, DISTPTS *dl)
{
	return lw_dist2d_recursive(lw1, lw2, dl);
}

static int
lw_dist2d_is_collection(const LWGEOM *g)
{
	/* Differs from lwgeom_is_collection by not treating CURVEPOLYGON as collection */
	switch (g->type)
	{
	case TINTYPE:
	case MULTIPOINTTYPE:
	case MULTILINETYPE:
	case MULTIPOLYGONTYPE:
	case COLLECTIONTYPE:
	case MULTICURVETYPE:
	case MULTISURFACETYPE:
	case COMPOUNDTYPE:
	case POLYHEDRALSURFACETYPE:
		return LW_TRUE;
		break;

	default:
		return LW_FALSE;
	}
}

/* Check for overlapping bboxes */
static int
lw_dist2d_check_overlap(const LWGEOM *lwg1, const LWGEOM *lwg2)
{
	assert(lwg1 && lwg2 && lwg1->bbox && lwg2->bbox);

	/* Check if the geometries intersect. */
	if ((lwg1->bbox->xmax < lwg2->bbox->xmin || lwg1->bbox->xmin > lwg2->bbox->xmax ||
	     lwg1->bbox->ymax < lwg2->bbox->ymin || lwg1->bbox->ymin > lwg2->bbox->ymax))
	{
		return LW_FALSE;
	}
	return LW_TRUE;
}

/**
This is a recursive function delivering every possible combination of subgeometries
*/
int
lw_dist2d_recursive(const LWGEOM *lwg1, const LWGEOM *lwg2, DISTPTS *dl)
{
	int i, j;
	int n1 = 1;
	int n2 = 1;
	LWGEOM *g1 = NULL;
	LWGEOM *g2 = NULL;
	LWCOLLECTION *c1 = NULL;
	LWCOLLECTION *c2 = NULL;

	LWDEBUGF(2, "lw_dist2d_comp is called with type1=%d, type2=%d", lwg1->type, lwg2->type);

	if (lw_dist2d_is_collection(lwg1))
	{
		LWDEBUG(3, "First geometry is collection");
		c1 = lwgeom_as_lwcollection(lwg1);
		n1 = c1->ngeoms;
	}
	if (lw_dist2d_is_collection(lwg2))
	{
		LWDEBUG(3, "Second geometry is collection");
		c2 = lwgeom_as_lwcollection(lwg2);
		n2 = c2->ngeoms;
	}

	for (i = 0; i < n1; i++)
	{

		g1 = c1 ? c1->geoms[i] : (LWGEOM *)lwg1;

		if (!g1)
			continue;

		if (lwgeom_is_empty(g1))
			continue;

		if (lw_dist2d_is_collection(g1))
		{
			LWDEBUG(3, "Found collection inside first geometry collection, recursing");
			if (!lw_dist2d_recursive(g1, lwg2, dl))
				return LW_FALSE;
			continue;
		}
		for (j = 0; j < n2; j++)
		{
			g2 = c2 ? c2->geoms[j] : (LWGEOM *)lwg2;

			if (!g2)
				continue;

			if (lw_dist2d_is_collection(g2))
			{
				LWDEBUG(3, "Found collection inside second geometry collection, recursing");
				if (!lw_dist2d_recursive(g1, g2, dl))
					return LW_FALSE;
				continue;
			}

			if (!g1->bbox)
				lwgeom_add_bbox(g1);

			if (!g2->bbox)
				lwgeom_add_bbox(g2);

			if (lwgeom_is_empty(g2))
				continue;

			if ((dl->mode != DIST_MAX) && (!lw_dist2d_check_overlap(g1, g2)) &&
			    (g1->type == LINETYPE || g1->type == POLYGONTYPE || g1->type == TRIANGLETYPE) &&
			    (g2->type == LINETYPE || g2->type == POLYGONTYPE || g2->type == TRIANGLETYPE))
			{
				if (!lw_dist2d_distribute_fast(g1, g2, dl))
					return LW_FALSE;
			}
			else
			{
				if (!lw_dist2d_distribute_bruteforce(g1, g2, dl))
					return LW_FALSE;
				LWDEBUGF(2, "Distance so far: %.15g (%.15g tolerated)", dl->distance, dl->tolerance);
				if (dl->distance <= dl->tolerance && dl->mode == DIST_MIN)
					return LW_TRUE; /*just a check if the answer is already given*/
				LWDEBUG(2, "Not below tolerance yet");
			}
		}
	}
	return LW_TRUE;
}

int
lw_dist2d_distribute_bruteforce(const LWGEOM *lwg1, const LWGEOM *lwg2, DISTPTS *dl)
{

	int t1 = lwg1->type;
	int t2 = lwg2->type;

	switch (t1)
	{
	case POINTTYPE: {
		dl->twisted = 1;
		switch (t2)
		{
		case POINTTYPE:
			return lw_dist2d_point_point((LWPOINT *)lwg1, (LWPOINT *)lwg2, dl);
		case LINETYPE:
			return lw_dist2d_point_line((LWPOINT *)lwg1, (LWLINE *)lwg2, dl);
		case TRIANGLETYPE:
			return lw_dist2d_point_tri((LWPOINT *)lwg1, (LWTRIANGLE *)lwg2, dl);
		case POLYGONTYPE:
			return lw_dist2d_point_poly((LWPOINT *)lwg1, (LWPOLY *)lwg2, dl);
		case CIRCSTRINGTYPE:
			return lw_dist2d_point_circstring((LWPOINT *)lwg1, (LWCIRCSTRING *)lwg2, dl);
		case CURVEPOLYTYPE:
			return lw_dist2d_point_curvepoly((LWPOINT *)lwg1, (LWCURVEPOLY *)lwg2, dl);
		default:
			lwerror("Unsupported geometry type: %s", lwtype_name(t2));
			return LW_FALSE;
		}
	}
	case LINETYPE: {
		dl->twisted = 1;
		switch (t2)
		{
		case POINTTYPE:
			dl->twisted = -1;
			return lw_dist2d_point_line((LWPOINT *)lwg2, (LWLINE *)lwg1, dl);
		case LINETYPE:
			return lw_dist2d_line_line((LWLINE *)lwg1, (LWLINE *)lwg2, dl);
		case TRIANGLETYPE:
			return lw_dist2d_line_tri((LWLINE *)lwg1, (LWTRIANGLE *)lwg2, dl);
		case POLYGONTYPE:
			return lw_dist2d_line_poly((LWLINE *)lwg1, (LWPOLY *)lwg2, dl);
		case CIRCSTRINGTYPE:
			return lw_dist2d_line_circstring((LWLINE *)lwg1, (LWCIRCSTRING *)lwg2, dl);
		case CURVEPOLYTYPE:
			return lw_dist2d_line_curvepoly((LWLINE *)lwg1, (LWCURVEPOLY *)lwg2, dl);
		default:
			lwerror("Unsupported geometry type: %s", lwtype_name(t2));
			return LW_FALSE;
		}
	}
	case TRIANGLETYPE: {
		dl->twisted = 1;
		switch (t2)
		{
		case POINTTYPE:
			dl->twisted = -1;
			return lw_dist2d_point_tri((LWPOINT *)lwg2, (LWTRIANGLE *)lwg1, dl);
		case LINETYPE:
			dl->twisted = -1;
			return lw_dist2d_line_tri((LWLINE *)lwg2, (LWTRIANGLE *)lwg1, dl);
		case TRIANGLETYPE:
			return lw_dist2d_tri_tri((LWTRIANGLE *)lwg1, (LWTRIANGLE *)lwg2, dl);
		case POLYGONTYPE:
			return lw_dist2d_tri_poly((LWTRIANGLE *)lwg1, (LWPOLY *)lwg2, dl);
		case CIRCSTRINGTYPE:
			return lw_dist2d_tri_circstring((LWTRIANGLE *)lwg1, (LWCIRCSTRING *)lwg2, dl);
		case CURVEPOLYTYPE:
			return lw_dist2d_tri_curvepoly((LWTRIANGLE *)lwg1, (LWCURVEPOLY *)lwg2, dl);
		default:
			lwerror("Unsupported geometry type: %s", lwtype_name(t2));
			return LW_FALSE;
		}
	}
	case CIRCSTRINGTYPE: {
		dl->twisted = 1;
		switch (t2)
		{
		case POINTTYPE:
			dl->twisted = -1;
			return lw_dist2d_point_circstring((LWPOINT *)lwg2, (LWCIRCSTRING *)lwg1, dl);
		case LINETYPE:
			dl->twisted = -1;
			return lw_dist2d_line_circstring((LWLINE *)lwg2, (LWCIRCSTRING *)lwg1, dl);
		case TRIANGLETYPE:
			dl->twisted = -1;
			return lw_dist2d_tri_circstring((LWTRIANGLE *)lwg2, (LWCIRCSTRING *)lwg1, dl);
		case POLYGONTYPE:
			return lw_dist2d_circstring_poly((LWCIRCSTRING *)lwg1, (LWPOLY *)lwg2, dl);
		case CIRCSTRINGTYPE:
			return lw_dist2d_circstring_circstring((LWCIRCSTRING *)lwg1, (LWCIRCSTRING *)lwg2, dl);
		case CURVEPOLYTYPE:
			return lw_dist2d_circstring_curvepoly((LWCIRCSTRING *)lwg1, (LWCURVEPOLY *)lwg2, dl);
		default:
			lwerror("Unsupported geometry type: %s", lwtype_name(t2));
			return LW_FALSE;
		}
	}
	case POLYGONTYPE: {
		dl->twisted = -1;
		switch (t2)
		{
		case POINTTYPE:
			return lw_dist2d_point_poly((LWPOINT *)lwg2, (LWPOLY *)lwg1, dl);
		case LINETYPE:
			return lw_dist2d_line_poly((LWLINE *)lwg2, (LWPOLY *)lwg1, dl);
		case TRIANGLETYPE:
			return lw_dist2d_tri_poly((LWTRIANGLE *)lwg2, (LWPOLY *)lwg1, dl);
		case CIRCSTRINGTYPE:
			return lw_dist2d_circstring_poly((LWCIRCSTRING *)lwg2, (LWPOLY *)lwg1, dl);
		case POLYGONTYPE:
			dl->twisted = 1;
			return lw_dist2d_poly_poly((LWPOLY *)lwg1, (LWPOLY *)lwg2, dl);
		case CURVEPOLYTYPE:
			dl->twisted = 1;
			return lw_dist2d_poly_curvepoly((LWPOLY *)lwg1, (LWCURVEPOLY *)lwg2, dl);
		default:
			lwerror("Unsupported geometry type: %s", lwtype_name(t2));
			return LW_FALSE;
		}
	}
	case CURVEPOLYTYPE: {
		dl->twisted = -1;
		switch (t2)
		{
		case POINTTYPE:
			return lw_dist2d_point_curvepoly((LWPOINT *)lwg2, (LWCURVEPOLY *)lwg1, dl);
		case LINETYPE:
			return lw_dist2d_line_curvepoly((LWLINE *)lwg2, (LWCURVEPOLY *)lwg1, dl);
		case TRIANGLETYPE:
			return lw_dist2d_tri_curvepoly((LWTRIANGLE *)lwg2, (LWCURVEPOLY *)lwg1, dl);
		case POLYGONTYPE:
			return lw_dist2d_poly_curvepoly((LWPOLY *)lwg2, (LWCURVEPOLY *)lwg1, dl);
		case CIRCSTRINGTYPE:
			return lw_dist2d_circstring_curvepoly((LWCIRCSTRING *)lwg2, (LWCURVEPOLY *)lwg1, dl);
		case CURVEPOLYTYPE:
			dl->twisted = 1;
			return lw_dist2d_curvepoly_curvepoly((LWCURVEPOLY *)lwg1, (LWCURVEPOLY *)lwg2, dl);
		default:
			lwerror("Unsupported geometry type: %s", lwtype_name(t2));
			return LW_FALSE;
		}
	}
	default: {
		lwerror("Unsupported geometry type: %s", lwtype_name(t1));
		return LW_FALSE;
	}
	}

	return LW_FALSE;
}

/** Geometries are distributed for the new faster distance-calculations */
int
lw_dist2d_distribute_fast(LWGEOM *lwg1, LWGEOM *lwg2, DISTPTS *dl)
{
	POINTARRAY *pa1, *pa2;
	int type1 = lwg1->type;
	int type2 = lwg2->type;

	LWDEBUGF(2, "lw_dist2d_distribute_fast is called with typ1=%d, type2=%d", lwg1->type, lwg2->type);

	switch (type1)
	{
	case LINETYPE:
		pa1 = ((LWLINE *)lwg1)->points;
		break;
	case POLYGONTYPE:
		pa1 = ((LWPOLY *)lwg1)->rings[0];
		break;
	case TRIANGLETYPE:
		pa1 = ((LWTRIANGLE *)lwg1)->points;
		break;
	default:
		lwerror("Unsupported geometry1 type: %s", lwtype_name(type1));
		return LW_FALSE;
	}
	switch (type2)
	{
	case LINETYPE:
		pa2 = ((LWLINE *)lwg2)->points;
		break;
	case POLYGONTYPE:
		pa2 = ((LWPOLY *)lwg2)->rings[0];
		break;
	case TRIANGLETYPE:
		pa2 = ((LWTRIANGLE *)lwg2)->points;
		break;
	default:
		lwerror("Unsupported geometry2 type: %s", lwtype_name(type1));
		return LW_FALSE;
	}
	dl->twisted = 1;
	return lw_dist2d_fast_ptarray_ptarray(pa1, pa2, dl, lwg1->bbox, lwg2->bbox);
}

/*------------------------------------------------------------------------------------------------------------
End of Preprocessing functions
--------------------------------------------------------------------------------------------------------------*/

/*------------------------------------------------------------------------------------------------------------
Brute force functions
The old way of calculating distances, now used for:
1)	distances to points (because there shouldn't be anything to gain by the new way of doing it)
2)	distances when subgeometries geometries bboxes overlaps
--------------------------------------------------------------------------------------------------------------*/

/**
point to point calculation
*/
int
lw_dist2d_point_point(LWPOINT *point1, LWPOINT *point2, DISTPTS *dl)
{
	const POINT2D *p1 = getPoint2d_cp(point1->point, 0);
	const POINT2D *p2 = getPoint2d_cp(point2->point, 0);
	return lw_dist2d_pt_pt(p1, p2, dl);
}
/**
point to line calculation
*/
int
lw_dist2d_point_line(LWPOINT *point, LWLINE *line, DISTPTS *dl)
{
	const POINT2D *p = getPoint2d_cp(point->point, 0);
	return lw_dist2d_pt_ptarray(p, line->points, dl);
}

int
lw_dist2d_point_tri(LWPOINT *point, LWTRIANGLE *tri, DISTPTS *dl)
{
	const POINT2D *pt = getPoint2d_cp(point->point, 0);
	/* Is point inside triangle? */
	if (dl->mode == DIST_MIN && ptarray_contains_point(tri->points, pt) != LW_OUTSIDE)
	{
		lw_dist2d_distpts_set(dl, 0.0, pt, pt);
		return LW_TRUE;
	}

	return lw_dist2d_pt_ptarray(pt, tri->points, dl);
}

int
lw_dist2d_point_circstring(LWPOINT *point, LWCIRCSTRING *circ, DISTPTS *dl)
{
	const POINT2D *p;
	p = getPoint2d_cp(point->point, 0);
	return lw_dist2d_pt_ptarrayarc(p, circ->points, dl);
}

/**
 * 1. see if pt in outer boundary. if no, then treat the outer ring like a line
 * 2. if in the boundary, test to see if its in a hole.
 *    if so, then return dist to hole, else return 0 (point in polygon)
 */
int
lw_dist2d_point_poly(LWPOINT *point, LWPOLY *poly, DISTPTS *dl)
{
	const POINT2D *p = getPoint2d_cp(point->point, 0);

	/* Max distance? Check only outer ring.*/
	if (dl->mode == DIST_MAX)
		return lw_dist2d_pt_ptarray(p, poly->rings[0], dl);

	/* Return distance to outer ring if not inside it */
	if (ptarray_contains_point(poly->rings[0], p) == LW_OUTSIDE)
		return lw_dist2d_pt_ptarray(p, poly->rings[0], dl);

	/*
	 * Inside the outer ring.
	 * Scan though each of the inner rings looking to
	 * see if its inside.  If not, distance==0.
	 * Otherwise, distance = pt to ring distance
	 */
	for (uint32_t i = 1; i < poly->nrings; i++)
		if (ptarray_contains_point(poly->rings[i], p) != LW_OUTSIDE)
			return lw_dist2d_pt_ptarray(p, poly->rings[i], dl);

	/* Is inside the polygon */
	lw_dist2d_distpts_set(dl, 0.0, p, p);
	return LW_TRUE;
}

int
lw_dist2d_point_curvepoly(LWPOINT *point, LWCURVEPOLY *poly, DISTPTS *dl)
{
	const POINT2D *p = getPoint2d_cp(point->point, 0);

	if (dl->mode == DIST_MAX)
		lwerror("Cannot calculate max distance");

	/* Return distance to outer ring if not inside it */
	if (lwgeom_contains_point(poly->rings[0], p) == LW_OUTSIDE)
		return lw_dist2d_recursive((LWGEOM *)point, poly->rings[0], dl);

	/* Inside the outer ring.
	 * Scan though each of the inner rings looking to see if its inside.  If not, distance==0.
	 * Otherwise, distance = pt to ring distance.
	 */
	for (uint32_t i = 1; i < poly->nrings; i++)
		if (lwgeom_contains_point(poly->rings[i], p) == LW_INSIDE)
			return lw_dist2d_recursive((LWGEOM *)point, poly->rings[i], dl);

	/* Is inside the polygon */
	lw_dist2d_distpts_set(dl, 0.0, p, p);
	return LW_TRUE;
}

int
lw_dist2d_line_line(LWLINE *line1, LWLINE *line2, DISTPTS *dl)
{
	POINTARRAY *pa1 = line1->points;
	POINTARRAY *pa2 = line2->points;
	return lw_dist2d_ptarray_ptarray(pa1, pa2, dl);
}

int
lw_dist2d_line_tri(LWLINE *line, LWTRIANGLE *tri, DISTPTS *dl)
{
	const POINT2D *pt = getPoint2d_cp(line->points, 0);
	/* Is there a point inside triangle? */
	if (dl->mode == DIST_MIN && ptarray_contains_point(tri->points, pt) != LW_OUTSIDE)
	{
		lw_dist2d_distpts_set(dl, 0.0, pt, pt);
		return LW_TRUE;
	}

	return lw_dist2d_ptarray_ptarray(line->points, tri->points, dl);
}

int
lw_dist2d_line_circstring(LWLINE *line1, LWCIRCSTRING *line2, DISTPTS *dl)
{
	return lw_dist2d_ptarray_ptarrayarc(line1->points, line2->points, dl);
}

/**
 * line to polygon calculation
 * Brute force.
 * Test line-ring distance against each ring.
 * If there's an intersection (distance==0) then return 0 (crosses boundary).
 * Otherwise, test to see if any point is inside outer rings of polygon,
 * but not in inner rings.
 * If so, return 0  (line inside polygon),
 * otherwise return min distance to a ring (could be outside
 * polygon or inside a hole)
 */
int
lw_dist2d_line_poly(LWLINE *line, LWPOLY *poly, DISTPTS *dl)
{
	POINTARRAY *pa = line->points;
	const POINT2D *pt = getPoint2d_cp(pa, 0);

	/* Line has a point outside poly. Check distance to outer ring only. */
	if (ptarray_contains_point(poly->rings[0], pt) == LW_OUTSIDE || dl->mode == DIST_MAX)
		return lw_dist2d_ptarray_ptarray(pa, poly->rings[0], dl);

	for (uint32_t i = 1; i < poly->nrings; i++)
	{
		if (!lw_dist2d_ptarray_ptarray(pa, poly->rings[i], dl))
			return LW_FALSE;

		/* just a check if the answer is already given */
		if (dl->distance <= dl->tolerance && dl->mode == DIST_MIN)
			return LW_TRUE;
	}

	/* It's inside a hole, then the actual distance is the min ring distance */
	for (uint32_t i = 1; i < poly->nrings; i++)
		if (ptarray_contains_point(poly->rings[i], pt) != LW_OUTSIDE)
			return LW_TRUE;

	/* Not in hole, so inside polygon */
	if (dl->mode == DIST_MIN)
	{
		lw_dist2d_distpts_set(dl, 0.0, pt, pt);
	}
	return LW_TRUE;
}

int
lw_dist2d_line_curvepoly(LWLINE *line, LWCURVEPOLY *poly, DISTPTS *dl)
{
	const POINT2D *pt = getPoint2d_cp(line->points, 0);

	/* Line has a point outside curvepoly. Check distance to outer ring only. */
	if (lwgeom_contains_point(poly->rings[0], pt) == LW_OUTSIDE)
		return lw_dist2d_recursive((LWGEOM *)line, poly->rings[0], dl);

	for (uint32_t i = 1; i < poly->nrings; i++)
	{
		if (!lw_dist2d_recursive((LWGEOM *)line, poly->rings[i], dl))
			return LW_FALSE;

		/* just a check if the answer is already given */
		if (dl->distance <= dl->tolerance && dl->mode == DIST_MIN)
			return LW_TRUE;
	}

	/* It's inside a hole, then distance is actual min distance */
	for (uint32_t i = 1; i < poly->nrings; i++)
		if (lwgeom_contains_point(poly->rings[i], pt) != LW_OUTSIDE)
			return LW_TRUE;

	/* Not in hole, so inside polygon */
	if (dl->mode == DIST_MIN)
	{
		lw_dist2d_distpts_set(dl, 0.0, pt, pt);
	}
	return LW_TRUE;
}

int
lw_dist2d_tri_tri(LWTRIANGLE *tri1, LWTRIANGLE *tri2, DISTPTS *dl)
{
	POINTARRAY *pa1 = tri1->points;
	POINTARRAY *pa2 = tri2->points;
	const POINT2D *pt = getPoint2d_cp(pa2, 0);
	if (dl->mode == DIST_MIN && ptarray_contains_point(pa1, pt) != LW_OUTSIDE)
	{
		lw_dist2d_distpts_set(dl, 0.0, pt, pt);
		return LW_TRUE;
	}

	pt = getPoint2d_cp(pa1, 0);
	if (dl->mode == DIST_MIN && ptarray_contains_point(pa2, pt) != LW_OUTSIDE)
	{
		lw_dist2d_distpts_set(dl, 0.0, pt, pt);
		return LW_TRUE;
	}

	return lw_dist2d_ptarray_ptarray(pa1, pa2, dl);
}

int
lw_dist2d_tri_poly(LWTRIANGLE *tri, LWPOLY *poly, DISTPTS *dl)
{
	/* Borrow the triangle ring for the duration of the distance calculation. */
	LWPOLY view = {.bbox = tri->bbox,
		       .rings = &tri->points,
		       .srid = tri->srid,
		       .flags = tri->flags,
		       .type = POLYGONTYPE,
		       .nrings = 1,
		       .maxrings = 1};
	return lw_dist2d_poly_poly(&view, poly, dl);
}
static const POINT2D *
lw_curvering_getfirstpoint2d_cp(LWGEOM *geom, POINT2D *scratch)
{
	switch (geom->type)
	{
	case LINETYPE:
		return getPoint2d_cp(((LWLINE *)geom)->points, 0);
	case CIRCSTRINGTYPE:
		return getPoint2d_cp(((LWCIRCSTRING *)geom)->points, 0);
	case COMPOUNDTYPE: {
		LWCOMPOUND *comp = (LWCOMPOUND *)geom;
		if (comp->ngeoms == 0)
			lwerror("empty compound ring");
		return lw_curvering_getfirstpoint2d_cp(comp->geoms[0], scratch);
	}
	case NURBSCURVETYPE: {
		LWPOINT *pt = lwnurbscurve_evaluate((LWNURBSCURVE *)geom, 0.0);
		if (!scratch || !pt || !lwpoint_getPoint2d_p(pt, scratch))
		{
			lwpoint_free(pt);
			lwerror("invalid NURBSCURVE ring");
		}
		lwpoint_free(pt);
		return scratch;
	}
	default:
		lwerror("unknown type");
	}
	return NULL;
}

int
lw_dist2d_tri_curvepoly(LWTRIANGLE *tri, LWCURVEPOLY *poly, DISTPTS *dl)
{
	const POINT2D *pt = getPoint2d_cp(tri->points, 0);
	POINT2D ringpt;

	/* If we are looking for maxdistance, just check the outer rings.*/
	if (dl->mode == DIST_MAX)
		return lw_dist2d_recursive((LWGEOM *)tri, poly->rings[0], dl);

	/* Line has a point outside curvepoly. Check distance to outer ring only. */
	if (lwgeom_contains_point(poly->rings[0], pt) == LW_OUTSIDE)
	{
		if (lw_dist2d_recursive((LWGEOM *)tri, poly->rings[0], dl))
			return LW_TRUE;
		/* Maybe poly is inside triangle? */
		if (lwgeom_contains_point((LWGEOM *)tri, lw_curvering_getfirstpoint2d_cp(poly->rings[0], &ringpt)) !=
		    LW_OUTSIDE)
		{
			lw_dist2d_distpts_set(dl, 0.0, pt, pt);
			return LW_TRUE;
		}
	}

	for (uint32_t i = 1; i < poly->nrings; i++)
	{
		if (!lw_dist2d_recursive((LWGEOM *)tri, poly->rings[i], dl))
			return LW_FALSE;

		/* just a check if the answer is already given */
		if (dl->distance <= dl->tolerance && dl->mode == DIST_MIN)
			return LW_TRUE;
	}

	/* It's inside a hole, then distance is actual min distance */
	for (uint32_t i = 1; i < poly->nrings; i++)
		if (lwgeom_contains_point(poly->rings[i], pt) != LW_OUTSIDE)
			return LW_TRUE;

	/* Not in hole, so inside polygon */
	lw_dist2d_distpts_set(dl, 0.0, pt, pt);
	return LW_TRUE;
}

int
lw_dist2d_tri_circstring(LWTRIANGLE *tri, LWCIRCSTRING *line, DISTPTS *dl)
{
	POINT2D scratch;
	const POINT2D *pt = lw_curvering_getfirstpoint2d_cp((LWGEOM *)line, &scratch);
	if (ptarray_contains_point(tri->points, pt) != LW_OUTSIDE && dl->mode == DIST_MIN)
	{
		lw_dist2d_distpts_set(dl, 0.0, pt, pt);
		return LW_TRUE;
	}

	return lw_dist2d_ptarray_ptarrayarc(tri->points, line->points, dl);
}

/**
Function handling polygon to polygon calculation
1	if we are looking for maxdistance, just check the outer rings.
2	check if poly1 has first point outside poly2 and vice versa, if so, just check outer rings
3	check if first point of poly2 is in a hole of poly1. If so check outer ring of poly2 against that hole of poly1
4	check if first point of poly1 is in a hole of poly2. If so check outer ring of poly1 against that hole of poly2
5	If we have come all the way here we know that the first point of one of them is inside the other ones outer ring
and not in holes so we check which one is inside.
 */
int
lw_dist2d_poly_poly(LWPOLY *poly1, LWPOLY *poly2, DISTPTS *dl)
{
	LWDEBUG(2, "lw_dist2d_poly_poly called");

	/*1	if we are looking for maxdistance, just check the outer rings.*/
	if (dl->mode == DIST_MAX)
		return lw_dist2d_ptarray_ptarray(poly1->rings[0], poly2->rings[0], dl);

	/* 2	check if poly1 has first point outside poly2 and vice versa, if so, just check outer rings
	here it would be possible to handle the information about which one is inside which one and only search for the
	smaller ones in the bigger ones holes.*/
	const POINT2D *pt1 = getPoint2d_cp(poly1->rings[0], 0);
	const int outside = ptarray_contains_point(poly2->rings[0], pt1) == LW_OUTSIDE;
	const POINT2D *pt2 = getPoint2d_cp(poly2->rings[0], 0);
	if (outside && ptarray_contains_point(poly1->rings[0], pt2) == LW_OUTSIDE)
		return lw_dist2d_ptarray_ptarray(poly1->rings[0], poly2->rings[0], dl);

	/*3	check if first point of poly2 is in a hole of poly1. If so check outer ring of poly2 against that hole
	 * of poly1*/
	for (uint32_t i = 1; i < poly1->nrings; i++)
		if (ptarray_contains_point(poly1->rings[i], pt2) != LW_OUTSIDE)
			return lw_dist2d_ptarray_ptarray(poly1->rings[i], poly2->rings[0], dl);

	/*4	check if first point of poly1 is in a hole of poly2. If so check outer ring of poly1 against that hole
	 * of poly2*/
	for (uint32_t i = 1; i < poly2->nrings; i++)
		if (ptarray_contains_point(poly2->rings[i], pt1) != LW_OUTSIDE)
			return lw_dist2d_ptarray_ptarray(poly1->rings[0], poly2->rings[i], dl);

	/*5	If we have come all the way here we know that the first point of one of them is inside the other ones
	 * outer ring and not in holes.*/
	const POINT2D *inside = outside ? pt2 : pt1;
	lw_dist2d_distpts_set(dl, 0.0, inside, inside);
	return LW_TRUE;
}

int
lw_dist2d_poly_curvepoly(LWPOLY *poly1, LWCURVEPOLY *curvepoly2, DISTPTS *dl)
{
	LWCURVEPOLY *curvepoly1 = lwcurvepoly_construct_from_lwpoly(poly1);
	int rv = lw_dist2d_curvepoly_curvepoly(curvepoly1, curvepoly2, dl);
	lwgeom_free((LWGEOM *)curvepoly1);
	return rv;
}

int
lw_dist2d_circstring_poly(LWCIRCSTRING *circ, LWPOLY *poly, DISTPTS *dl)
{
	LWCURVEPOLY *curvepoly = lwcurvepoly_construct_from_lwpoly(poly);
	int rv = lw_dist2d_line_curvepoly((LWLINE *)circ, curvepoly, dl);
	lwgeom_free((LWGEOM *)curvepoly);
	return rv;
}

int
lw_dist2d_circstring_curvepoly(LWCIRCSTRING *circ, LWCURVEPOLY *poly, DISTPTS *dl)
{
	return lw_dist2d_line_curvepoly((LWLINE *)circ, poly, dl);
}

int
lw_dist2d_circstring_circstring(LWCIRCSTRING *line1, LWCIRCSTRING *line2, DISTPTS *dl)
{
	return lw_dist2d_ptarrayarc_ptarrayarc(line1->points, line2->points, dl);
}

int
lw_dist2d_curvepoly_curvepoly(LWCURVEPOLY *poly1, LWCURVEPOLY *poly2, DISTPTS *dl)
{
	POINT2D scratch1, scratch2;

	/*1	if we are looking for maxdistance, just check the outer rings.*/
	if (dl->mode == DIST_MAX)
		return lw_dist2d_recursive(poly1->rings[0], poly2->rings[0], dl);

	/* 2	check if poly1 has first point outside poly2 and vice versa, if so, just check outer rings
	here it would be possible to handle the information about which one is inside which one and only search for the
	smaller ones in the bigger ones holes.*/
	const POINT2D *pt1 = lw_curvering_getfirstpoint2d_cp(poly1->rings[0], &scratch1);
	const int outside = lwgeom_contains_point(poly2->rings[0], pt1) == LW_OUTSIDE;
	const POINT2D *pt2 = lw_curvering_getfirstpoint2d_cp(poly2->rings[0], &scratch2);
	if (outside && lwgeom_contains_point(poly1->rings[0], pt2) == LW_OUTSIDE)
		return lw_dist2d_recursive(poly1->rings[0], poly2->rings[0], dl);

	/*3	check if first point of poly2 is in a hole of poly1. If so check outer ring of poly2 against that hole
	 * of poly1*/
	for (uint32_t i = 1; i < poly1->nrings; i++)
		if (lwgeom_contains_point(poly1->rings[i], pt2) != LW_OUTSIDE)
			return lw_dist2d_recursive(poly1->rings[i], poly2->rings[0], dl);

	/*4	check if first point of poly1 is in a hole of poly2. If so check outer ring of poly1 against that hole
	 * of poly2*/
	for (uint32_t i = 1; i < poly2->nrings; i++)
		if (lwgeom_contains_point(poly2->rings[i], pt1) != LW_OUTSIDE)
			return lw_dist2d_recursive(poly1->rings[0], poly2->rings[i], dl);

	/*5	If we have come all the way here we know that the first point of one of them is inside the other ones
	 * outer ring and not in holes.*/
	const POINT2D *inside = outside ? pt2 : pt1;
	lw_dist2d_distpts_set(dl, 0.0, inside, inside);
	return LW_TRUE;
}

/**
 * search all the segments of pointarray to see which one is closest to p1
 * Returns minimum distance between point and pointarray
 */
int
lw_dist2d_pt_ptarray(const POINT2D *p, POINTARRAY *pa, DISTPTS *dl)
{
	const POINT2D *start, *end;
	int twist = dl->twisted;

	start = getPoint2d_cp(pa, 0);

	LWDEBUG(2, "lw_dist2d_pt_ptarray enter");

	if (!lw_dist2d_pt_pt(p, start, dl))
		return LW_FALSE;

	LWDEBUGF(2, "lw_dist2d_pt_ptarray: distance from first point ? : %.15g", dl->distance);

	for (uint32_t t = 1; t < pa->npoints; t++)
	{
		dl->twisted = twist;
		end = getPoint2d_cp(pa, t);
		if (!lw_dist2d_pt_seg(p, start, end, dl))
			return LW_FALSE;

		LWDEBUGF(2, "lw_dist2d_pt_ptarray: distance from seg %u ? : %.15g", t, dl->distance);

		if (dl->distance <= dl->tolerance && dl->mode == DIST_MIN)
			return LW_TRUE; /*just a check if the answer is already given*/
		start = end;
	}

	return LW_TRUE;
}

/**
 * Search all the arcs of pointarray to see which one is closest to p1
 * Returns minimum distance between point and arc pointarray.
 */
int
lw_dist2d_pt_ptarrayarc(const POINT2D *p, const POINTARRAY *pa, DISTPTS *dl)
{
	uint32_t t;
	const POINT2D *A1;
	const POINT2D *A2;
	const POINT2D *A3;
	int twist = dl->twisted;

	LWDEBUG(2, "lw_dist2d_pt_ptarrayarc is called");

	if (pa->npoints % 2 == 0 || pa->npoints < 3)
	{
		lwerror("Non-arc input");
		return LW_FALSE;
	}

	if (dl->mode == DIST_MAX)
	{
		lwerror("DIST_MAX mode is not supported");
		return LW_FALSE;
	}

	A1 = getPoint2d_cp(pa, 0);

	if (!lw_dist2d_pt_pt(p, A1, dl))
		return LW_FALSE;

	for (t = 1; t < pa->npoints; t += 2)
	{
		dl->twisted = twist;
		A2 = getPoint2d_cp(pa, t);
		A3 = getPoint2d_cp(pa, t + 1);

		if (lw_dist2d_pt_arc(p, A1, A2, A3, dl) == LW_FALSE)
			return LW_FALSE;

		if (dl->distance <= dl->tolerance && dl->mode == DIST_MIN)
			return LW_TRUE; /*just a check if the answer is already given*/

		A1 = A3;
	}

	return LW_TRUE;
}

/**
 * test each segment of l1 against each segment of l2.
 */
int
lw_dist2d_ptarray_ptarray(POINTARRAY *l1, POINTARRAY *l2, DISTPTS *dl)
{
	uint32_t t, u;
	const POINT2D *start, *end;
	const POINT2D *start2, *end2;
	int twist = dl->twisted;

	LWDEBUGF(2, "lw_dist2d_ptarray_ptarray called (points: %d-%d)", l1->npoints, l2->npoints);

	/*	If we are searching for maxdistance we go straight to point-point calculation since the maxdistance have
	 * to be between two vertices*/
	if (dl->mode == DIST_MAX)
	{
		for (t = 0; t < l1->npoints; t++) /*for each segment in L1 */
		{
			start = getPoint2d_cp(l1, t);
			for (u = 0; u < l2->npoints; u++) /*for each segment in L2 */
			{
				start2 = getPoint2d_cp(l2, u);
				lw_dist2d_pt_pt(start, start2, dl);
			}
		}
	}
	else
	{
		start = getPoint2d_cp(l1, 0);
		for (t = 1; t < l1->npoints; t++) /*for each segment in L1 */
		{
			end = getPoint2d_cp(l1, t);
			start2 = getPoint2d_cp(l2, 0);
			for (u = 1; u < l2->npoints; u++) /*for each segment in L2 */
			{
				end2 = getPoint2d_cp(l2, u);
				dl->twisted = twist;
				lw_dist2d_seg_seg(start, end, start2, end2, dl);
				if (dl->distance <= dl->tolerance && dl->mode == DIST_MIN)
					return LW_TRUE; /*just a check if the answer is already given*/
				start2 = end2;
			}
			start = end;
		}
	}
	return LW_TRUE;
}

/**
 * Test each segment of pa against each arc of pb for distance.
 */
int
lw_dist2d_ptarray_ptarrayarc(const POINTARRAY *pa, const POINTARRAY *pb, DISTPTS *dl)
{
	uint32_t t, u;
	const POINT2D *A1;
	const POINT2D *A2;
	const POINT2D *B1;
	const POINT2D *B2;
	const POINT2D *B3;
	int twist = dl->twisted;

	LWDEBUGF(2, "lw_dist2d_ptarray_ptarrayarc called (points: %d-%d)", pa->npoints, pb->npoints);

	if (pb->npoints % 2 == 0 || pb->npoints < 3)
	{
		lwerror("Non-arc input");
		return LW_FALSE;
	}

	if (dl->mode == DIST_MAX)
	{
		lwerror("DIST_MAX mode is not supported");
		return LW_FALSE;
	}
	else
	{
		A1 = getPoint2d_cp(pa, 0);
		for (t = 1; t < pa->npoints; t++) /* For each segment in pa */
		{
			A2 = getPoint2d_cp(pa, t);
			B1 = getPoint2d_cp(pb, 0);
			for (u = 1; u < pb->npoints; u += 2) /* For each arc in pb */
			{
				B2 = getPoint2d_cp(pb, u);
				B3 = getPoint2d_cp(pb, u + 1);
				dl->twisted = twist;

				lw_dist2d_seg_arc(A1, A2, B1, B2, B3, dl);

				/* If we've found a distance within tolerance, we're done */
				if (dl->distance <= dl->tolerance && dl->mode == DIST_MIN)
					return LW_TRUE;

				B1 = B3;
			}
			A1 = A2;
		}
	}
	return LW_TRUE;
}

/**
 * Test each arc of pa against each arc of pb for distance.
 */
int
lw_dist2d_ptarrayarc_ptarrayarc(const POINTARRAY *pa, const POINTARRAY *pb, DISTPTS *dl)
{
	uint32_t t, u;
	const POINT2D *A1;
	const POINT2D *A2;
	const POINT2D *A3;
	const POINT2D *B1;
	const POINT2D *B2;
	const POINT2D *B3;
	int twist = dl->twisted;

	LWDEBUGF(2, "lw_dist2d_ptarrayarc_ptarrayarc called (points: %d-%d)", pa->npoints, pb->npoints);

	if (pa->npoints % 2 == 0 || pa->npoints < 3 || pb->npoints % 2 == 0 || pb->npoints < 3)
	{
		lwerror("Non-arc input");
		return LW_FALSE;
	}

	if (dl->mode == DIST_MAX)
	{
		lwerror("DIST_MAX mode is not supported");
		return LW_FALSE;
	}
	else
	{
		A1 = getPoint2d_cp(pa, 0);
		for (t = 1; t < pa->npoints; t += 2) /* For each segment in pa */
		{
			A2 = getPoint2d_cp(pa, t);
			A3 = getPoint2d_cp(pa, t + 1);
			B1 = getPoint2d_cp(pb, 0);
			for (u = 1; u < pb->npoints; u += 2) /* For each arc in pb */
			{
				B2 = getPoint2d_cp(pb, u);
				B3 = getPoint2d_cp(pb, u + 1);
				dl->twisted = twist;

				lw_dist2d_arc_arc(A1, A2, A3, B1, B2, B3, dl);

				/* If we've found a distance within tolerance, we're done */
				if (dl->distance <= dl->tolerance && dl->mode == DIST_MIN)
					return LW_TRUE;

				B1 = B3;
			}
			A1 = A3;
		}
	}
	return LW_TRUE;
}

/**
 * Calculate the shortest distance between an arc and an edge.
 * Line/circle approach from http://stackoverflow.com/questions/1073336/circle-line-collision-detection
 */
int
lw_dist2d_seg_arc(const POINT2D *A1,
		  const POINT2D *A2,
		  const POINT2D *B1,
		  const POINT2D *B2,
		  const POINT2D *B3,
		  DISTPTS *dl)
{
	POINT2D C;       /* center of arc circle */
	double radius_C; /* radius of arc circle */
	POINT2D D;       /* point on A closest to C */
	double dist_C_D; /* distance from C to D */
	DISTPTS dltmp;

	/* Bail out on crazy modes */
	if (dl->mode < 0)
		lwerror("Maximum distance is not supported");

	if (p2d_same(A1, A2))
		return lw_dist2d_pt_arc(A1, B1, B2, B3, dl);

	if (lw_arc_is_pt(B1, B2, B3))
	{
		dl->twisted = -dl->twisted;
		int result = lw_dist2d_pt_seg(B1, A1, A2, dl);
		dl->twisted = -dl->twisted;
		return result;
	}

	/* Calculate center and radius of the circle. */
	radius_C = lw_arc_center(B1, B2, B3, &C);

	/* This "arc" is actually a line (B2 is collinear with B1,B3) */
	if (radius_C < 0.0)
		return lw_dist2d_seg_seg(A1, A2, B1, B3, dl);

	/* Calculate distance between the line and circle center */
	lw_dist2d_distpts_init(&dltmp, DIST_MIN);
	if (lw_dist2d_pt_seg(&C, A1, A2, &dltmp) == LW_FALSE)
		lwerror("lw_dist2d_pt_seg failed");

	D = dltmp.p1;
	dist_C_D = dltmp.distance;

	/* Check whether either circle intersection lies on both inputs. */
	if (dist_C_D < radius_C)
	{
		double length_A;      /* length of the segment A */
		POINT2D E, F;         /* points of intersection of edge A and circle(B) */
		double dist_D_EF;     /* distance from D_line to E or F (same distance both ways) */
		POINT2D D_line;       /* foot of perpendicular from C to the infinite line through A1-A2 */
		double dist_C_D_line; /* distance from C to the infinite line */
		double t;

		length_A = sqrt((A2->x - A1->x) * (A2->x - A1->x) + (A2->y - A1->y) * (A2->y - A1->y));

		/*
		 * D (from lw_dist2d_pt_seg) is clamped to the segment, but we need the
		 * foot of the perpendicular on the *infinite* line to correctly compute
		 * circle-line intersections E and F. Using the clamped endpoint gives wrong
		 * intersection points when the perpendicular falls outside the segment.
		 */
		t = ((C.x - A1->x) * (A2->x - A1->x) + (C.y - A1->y) * (A2->y - A1->y)) / (length_A * length_A);
		D_line.x = A1->x + t * (A2->x - A1->x);
		D_line.y = A1->y + t * (A2->y - A1->y);
		dist_C_D_line = sqrt((C.x - D_line.x) * (C.x - D_line.x) + (C.y - D_line.y) * (C.y - D_line.y));

		dist_D_EF = sqrt(radius_C * radius_C - dist_C_D_line * dist_C_D_line);

		/* Point of intersection E */
		E.x = D_line.x - (A2->x - A1->x) * dist_D_EF / length_A;
		E.y = D_line.y - (A2->y - A1->y) * dist_D_EF / length_A;
		/* Point of intersection F */
		F.x = D_line.x + (A2->x - A1->x) * dist_D_EF / length_A;
		F.y = D_line.y + (A2->y - A1->y) * dist_D_EF / length_A;

		/* If E is within A and within B then it's an intersection point */
		if (lw_pt_in_arc(&E, B1, B2, B3) && lw_pt_in_seg(&E, A1, A2))
		{
			lw_dist2d_distpts_set(dl, 0.0, &E, &E);
			return LW_TRUE;
		}

		/* If F is within A and within B then it's an intersection point */
		if (lw_pt_in_arc(&F, B1, B2, B3) && lw_pt_in_seg(&F, A1, A2))
		{
			lw_dist2d_distpts_set(dl, 0.0, &F, &F);
			return LW_TRUE;
		}
	}

	/* At tangency D is already on the segment, including its endpoints. */
	else if (dist_C_D == radius_C)
	{
		if (lw_pt_in_arc(&D, B1, B2, B3))
		{
			lw_dist2d_distpts_set(dl, 0.0, &D, &D);
			return LW_TRUE;
		}
	}
	/* When the segment misses the circle, the radial pair is a lower bound. */
	else
	{
		POINT2D G; /* Point on circle closest to A */
		G.x = C.x + (D.x - C.x) * radius_C / dist_C_D;
		G.y = C.y + (D.y - C.y) * radius_C / dist_C_D;

		if (lw_pt_in_arc(&G, B1, B2, B3))
			return lw_dist2d_pt_pt(&D, &G, dl);
	}

	/* The closest pair can involve an endpoint of either input. */
	lw_dist2d_pt_arc(A1, B1, B2, B3, dl);
	lw_dist2d_pt_arc(A2, B1, B2, B3, dl);
	dl->twisted = -dl->twisted;
	lw_dist2d_pt_seg(B1, A1, A2, dl);
	lw_dist2d_pt_seg(B3, A1, A2, dl);
	dl->twisted = -dl->twisted;
	return LW_TRUE;
}

int
lw_dist2d_pt_arc(const POINT2D *P, const POINT2D *A1, const POINT2D *A2, const POINT2D *A3, DISTPTS *dl)
{
	double radius_A, d, scale;
	POINT2D C; /* center of circle defined by arc A */
	POINT2D X; /* point circle(A) where line from C to P crosses */

	if (dl->mode < 0)
		lwerror("Maximum distance is not supported");

	/* What if the arc is a point? */
	if (lw_arc_is_pt(A1, A2, A3))
		return lw_dist2d_pt_pt(P, A1, dl);

	/* Calculate centers and radii of circles. */
	radius_A = lw_arc_center(A1, A2, A3, &C);

	/* This "arc" is actually a line (A2 is colinear with A1,A3) */
	if (radius_A < 0.0)
		return lw_dist2d_pt_seg(P, A1, A3, dl);

	/* Preserve exact arc vertices instead of projecting through rounded radii. */
	if (p2d_same(P, A1) || p2d_same(P, A2) || p2d_same(P, A3))
		return lw_dist2d_pt_pt(P, P, dl);

	/* Distance from point to center */
	d = distance2d_pt_pt(&C, P);

	/* P is the center of the circle */
	if (d == 0.0)
	{
		lw_dist2d_pt_pt(P, A1, dl);
		return LW_TRUE;
	}

	/* X is the point on the circle where the line from P to C crosses */
	scale = radius_A / d;
	if (isnormal(d) && isnormal(scale))
	{
		X.x = C.x + (P->x - C.x) * scale;
		X.y = C.y + (P->y - C.y) * scale;
	}
	else
	{
		double offset_x = P->x - C.x;
		double offset_y = P->y - C.y;
		double offset_scale = fmax(fabs(offset_x), fabs(offset_y));
		double scaled_x = offset_x / offset_scale;
		double scaled_y = offset_y / offset_scale;
		double scaled_d = hypot(scaled_x, scaled_y);
		X.x = C.x + (scaled_x / scaled_d) * radius_A;
		X.y = C.y + (scaled_y / scaled_d) * radius_A;
	}

	/* Is crossing point inside the arc? Or arc is actually circle? */
	if (p2d_same(A1, A3) || lw_pt_in_arc(&X, A1, A2, A3))
	{
		double radial_distance = fabs(radius_A - d);
		if (radial_distance <= dl->distance)
		{
			dl->distance = radial_distance;
			if (dl->twisted > 0)
			{
				dl->p1 = *P;
				dl->p2 = X;
			}
			else
			{
				dl->p1 = X;
				dl->p2 = *P;
			}
		}
	}
	else
	{
		/* Distance is the minimum of the distances to the arc end points */
		lw_dist2d_pt_pt(P, A1, dl);
		lw_dist2d_pt_pt(P, A3, dl);
	}
	return LW_TRUE;
}

/**
 * @brief Calculates the intersection points of a circle and line.
 *
 * This function assumes the center and test point are distinct.
 * Finds the line between the circle center and test point, and
 * the two intersection points on the circle defined by that line.
 * If those points fall within the provided arc (A1,A2,A3) then
 * the points are added to the provided array (I) and the array
 * length counter is incremented.
 *
 * @param A1   Point of arc
 * @param A2   Point of arc
 * @param A3   Point of arc
 * @param center_A   Center of arc A circle
 * @param radius_A   Radius of arc A circle
 * @param P    Point to use in calculating intersection line
 * @param I    [out] Pointer to an return value array
 * @param ni   [out] Pointer to return array size counter
 * @return int
 */
static int
lw_dist2d_circle_intersections(const POINT2D *A1,
			       const POINT2D *A2,
			       const POINT2D *A3,
			       const POINT2D *center_A,
			       double radius_A,
			       const POINT2D *P,
			       POINT2D *I,
			       uint32_t *ni)
{
	POINT2D R;

	// If the test point is on the center of the other
	// arc, some other point has to be closer, by definition.
	if (p2d_same(center_A, P))
		return 0;

	// Calculate vector from the center to the pt
	double dir_x = center_A->x - P->x;
	double dir_y = center_A->y - P->y;
	double dist = sqrt(dir_x * dir_x + dir_y * dir_y);

	// Normalize the direction vector to get a unit vector (length = 1)
	double unit_x = dir_x / dist;
	double unit_y = dir_y / dist;

	// Calculate the two intersection points on the circle
	// Point 1: Move from center_A along the unit vector by distance radius_A
	R.x = center_A->x + unit_x * radius_A;
	R.y = center_A->y + unit_y * radius_A;
	if (lw_pt_in_arc(&R, A1, A2, A3))
		I[(*ni)++] = R;

	// Point 2: Move from center_A against the unit vector by distance radius_A
	R.x = center_A->x - unit_x * radius_A;
	R.y = center_A->y - unit_y * radius_A;
	if (lw_pt_in_arc(&R, A1, A2, A3))
		I[(*ni)++] = R;

	return 0;
}

/**
 * @brief Calculates the intersection points of two overlapping circles.
 *
 * This function assumes the circles are known to intersect at one or two points.
 * Specifically, the distance 'd' between their centers must satisfy:
 * d < (rA + rB)  and  d > fabs(rA - rB)
 * If these conditions are not met, the results are undefined.
 *
 * @param cA   [in] Pointer to the center point of the first circle (A).
 * @param rA   [in] The radius of the first circle (A).
 * @param cB   [in] Pointer to the center point of the second circle (B).
 * @param rB   [in] The radius of the second circle (B).
 * @param I    [out] Pointer to an array of at least 2 POINT2D structs to store the results.
 * I[0] will contain the first intersection point.
 * If a second exists, it will be in I[1].
 * @return int The number of intersection points found (1 or 2). Returns 0 if
 * the centers are coincident or another error occurs.
 */
static uint32_t
lw_dist2d_circle_circle_intersections(const POINT2D *cA, double rA, const POINT2D *cB, double rB, POINT2D *I)
{
	// Vector from center A to center B
	double dx = cB->x - cA->x;
	double dy = cB->y - cA->y;

	// Distance between the centers
	double d = sqrt(dx * dx + dy * dy);

	// 'a' is the distance from the center of circle A to the point P,
	// which is the base of the right triangle formed by cA, P, and an intersection point.
	double a = (rA * rA - rB * rB + d * d) / (2.0 * d);

	// 'h' is the height of that right triangle.
	double h_squared = rA * rA - a * a;

	// Due to floating point errors, h_squared can be slightly negative.
	// This happens when the circles are perfectly tangent. Clamp to 0.
	if (h_squared < 0.0)
		h_squared = 0.0;

	double h = sqrt(h_squared);

	// Find the coordinates of point P
	double Px = cA->x + a * (dx / d);
	double Py = cA->y + a * (dy / d);

	// The two intersection points are found by moving from P by a distance 'h'
	// in directions perpendicular to the line connecting the centers.
	// The perpendicular vector to (dx, dy) is (-dy, dx).

	// Intersection point 1
	I[0].x = Px - h * (dy / d);
	I[0].y = Py + h * (dx / d);

	// If h is very close to 0, the circles are tangent and there's only one intersection point.
	if (FP_IS_ZERO(h))
		return 1;

	// Intersection point 2
	I[1].x = Px + h * (dy / d);
	I[1].y = Py - h * (dx / d);

	return 2;
}

int
lw_dist2d_arc_arc(const POINT2D *A1,
		  const POINT2D *A2,
		  const POINT2D *A3,
		  const POINT2D *B1,
		  const POINT2D *B2,
		  const POINT2D *B3,
		  DISTPTS *dl)
{
	POINT2D pts_A[16];            /* Points on A that might be the nearest */
	POINT2D pts_B[16];            /* Points on B that might be the nearest */
	uint32_t ai = 0, bi = 0;      /* Number of points in pts_A and pts_B */
	POINT2D center_A, center_B;   /* Center points of arcs A and B */
	double radius_A, radius_B, d; /* Radii of arcs A and B */
	int is_disjoint, is_overlapping, is_contained, is_same_center;
	POINT2D intersectionPts[2];

	if (dl->mode != DIST_MIN)
		lwerror("Only minimum distance is supported");

	/* What if one or both of our "arcs" is actually a point? */
	if (lw_arc_is_pt(B1, B2, B3) && lw_arc_is_pt(A1, A2, A3))
		return lw_dist2d_pt_pt(B1, A1, dl);
	else if (lw_arc_is_pt(B1, B2, B3))
	{
		dl->twisted = -dl->twisted;
		int result = lw_dist2d_pt_arc(B1, A1, A2, A3, dl);
		dl->twisted = -dl->twisted;
		return result;
	}
	else if (lw_arc_is_pt(A1, A2, A3))
		return lw_dist2d_pt_arc(A1, B1, B2, B3, dl);

	/* Calculate centers and radii of circles. */
	radius_A = lw_arc_center(A1, A2, A3, &center_A);
	radius_B = lw_arc_center(B1, B2, B3, &center_B);

	/* Two co-linear arcs?!? That's two segments. */
	if (radius_A < 0 && radius_B < 0)
		return lw_dist2d_seg_seg(A1, A3, B1, B3, dl);

	/* A is co-linear, delegate to lw_dist_seg_arc here. */
	if (radius_A < 0)
		return lw_dist2d_seg_arc(A1, A3, B1, B2, B3, dl);

	/* B is co-linear, delegate to lw_dist_seg_arc here. */
	if (radius_B < 0)
	{
		dl->twisted = -dl->twisted;
		int result = lw_dist2d_seg_arc(B1, B3, A1, A2, A3, dl);
		dl->twisted = -dl->twisted;
		return result;
	}

	/* Circle relationships */
	d = distance2d_pt_pt(&center_A, &center_B);
	is_disjoint = (d > (radius_A + radius_B));
	is_contained = (d < fabs(radius_A - radius_B));
	is_same_center = p2d_same(&center_A, &center_B);
	is_overlapping = !(is_disjoint || is_contained || is_same_center);

	/*
	 * Prime the array of potential closest points with the
	 * arc end points, which frequently participate in closest
	 * points.
	 */
	pts_A[ai++] = *A1;
	pts_A[ai++] = *A3;
	pts_B[bi++] = *B1;
	pts_B[bi++] = *B3;

	/*
	 * Overlapping circles might have a zero distance
	 * case if the circle intersection points are inside both
	 * arcs.
	 */
	if (is_overlapping)
	{
		/*
		 * Find the two points the circles intersect at.
		 */
		uint32_t npoints =
		    lw_dist2d_circle_circle_intersections(&center_A, radius_A, &center_B, radius_B, intersectionPts);
		for (uint32_t i = 0; i < npoints; i++)
		{
			/*
			 * If an intersection point is contained in both
			 * arcs, that is a location of zero distance, so
			 * we are done calculating.
			 */
			if (lw_pt_in_arc(&intersectionPts[i], A1, A2, A3) &&
			    lw_pt_in_arc(&intersectionPts[i], B1, B2, B3))
			{
				lw_dist2d_distpts_set(dl, 0.0, &intersectionPts[i], &intersectionPts[i]);
				return LW_TRUE;
			}
		}
	}

	/*
	 * Join the circle centers and find the places that
	 * line intersects the circles. Where those places
	 * are in the arcs, they are potential sites of the
	 * closest points.
	 */
	if (is_disjoint || is_contained || is_overlapping)
	{
		if (!is_same_center)
		{
			/* Add points on A that intersect line from center_A to center_B */
			lw_dist2d_circle_intersections(A1, A2, A3, &center_A, radius_A, &center_B, pts_A, &ai);

			/* Add points on B that intersect line from center_B to center_A */
			lw_dist2d_circle_intersections(B1, B2, B3, &center_B, radius_B, &center_A, pts_B, &bi);
		}

		/* Add points on A that intersect line to B1 */
		lw_dist2d_circle_intersections(A1, A2, A3, &center_A, radius_A, B1, pts_A, &ai);

		/* Add points on A that intersect line to B3 */
		lw_dist2d_circle_intersections(A1, A2, A3, &center_A, radius_A, B3, pts_A, &ai);

		/* Add points on B that intersect line to A1 */
		lw_dist2d_circle_intersections(B1, B2, B3, &center_B, radius_B, A1, pts_B, &bi);

		/* Add points on B that intersect line to A3 */
		lw_dist2d_circle_intersections(B1, B2, B3, &center_B, radius_B, A3, pts_B, &bi);
	}

	/*
	 * Now just brute force check all pairs of participating
	 * points, to find the pair that is closest together.
	 */
	for (uint32_t i = 0; i < ai; i++)
		for (uint32_t j = 0; j < bi; j++)
			lw_dist2d_pt_pt(&pts_A[i], &pts_B[j], dl);

	return LW_TRUE;
}

/*
 * True when the boxes of segments AB and CD are further apart than the minimum
 * distance found so far, so that the pair cannot change it. The margins are far
 * above the rounding of both sides, also where the squares underflow.
 */
static inline bool
lw_dist2d_seg_boxes_beyond(const POINT2D *A, const POINT2D *B, const POINT2D *C, const POINT2D *D, const DISTPTS *dl)
{
	double x1 = FP_MIN(C->x, D->x) - FP_MAX(A->x, B->x), x2 = FP_MIN(A->x, B->x) - FP_MAX(C->x, D->x);
	double y1 = FP_MIN(C->y, D->y) - FP_MAX(A->y, B->y), y2 = FP_MIN(A->y, B->y) - FP_MAX(C->y, D->y);
	double gx = x1 > 0.0 ? x1 : (x2 > 0.0 ? x2 : 0.0);
	double gy = y1 > 0.0 ? y1 : (y2 > 0.0 ? y2 : 0.0);
	return dl->mode == DIST_MIN && gx * gx + gy * gy > dl->distance * dl->distance * (1.0 + 1e-12) + DBL_MIN;
}

static inline bool
lw_pt_in_seg_bbox(const POINT2D *P, const POINT2D *A, const POINT2D *B)
{ return P->x >= fmin(A->x, B->x) && P->x <= fmax(A->x, B->x) && P->y >= fmin(A->y, B->y) && P->y <= fmax(A->y, B->y); }

static int
lw_dist2d_seg_seg_endpoints(const POINT2D *A, const POINT2D *B, const POINT2D *C, const POINT2D *D, DISTPTS *dl)
{
	if ((lw_dist2d_pt_seg(A, C, D, dl)) && (lw_dist2d_pt_seg(B, C, D, dl)))
	{
		/* Change the order of inputted geometries and reflect it in dl->twisted. */
		dl->twisted *= -1;
		return ((lw_dist2d_pt_seg(C, A, B, dl)) && (lw_dist2d_pt_seg(D, A, B, dl)));
	}
	return LW_FALSE;
}

/**
Finds the shortest distance between two segments.
This function is changed so it is not doing any comparison of distance
but just sending every possible combination further to lw_dist2d_pt_seg
*/
int
lw_dist2d_seg_seg(const POINT2D *A, const POINT2D *B, const POINT2D *C, const POINT2D *D, DISTPTS *dl)
{
	double s_top;
	double r_top, r_bot, r;

	if (lw_dist2d_seg_boxes_beyond(A, B, C, D, dl))
		return LW_TRUE;

	/*A and B are the same point */
	if ((A->x == B->x) && (A->y == B->y))
	{
		return lw_dist2d_pt_seg(A, C, D, dl);
	}

	/*U and V are the same point */
	if ((C->x == D->x) && (C->y == D->y))
	{
		dl->twisted = ((dl->twisted) * (-1));
		return lw_dist2d_pt_seg(D, A, B, dl);
	}

	/* AB and CD are line segments */
	/* from comp.graphics.algo

	Solving the above for r and s yields
				(Ay-Cy)(Dx-Cx)-(Ax-Cx)(Dy-Cy)
		   r = ----------------------------- (eqn 1)
				(Bx-Ax)(Dy-Cy)-(By-Ay)(Dx-Cx)

			(Ay-Cy)(Bx-Ax)-(Ax-Cx)(By-Ay)
		s = ----------------------------- (eqn 2)
			(Bx-Ax)(Dy-Cy)-(By-Ay)(Dx-Cx)
	Let P be the position vector of the intersection point, then
		P=A+r(B-A) or
		Px=Ax+r(Bx-Ax)
		Py=Ay+r(By-Ay)
	By examining the values of r & s, you can also determine some other limiting conditions:
		If 0<=r<=1 & 0<=s<=1, intersection exists
		r<0 or r>1 or s<0 or s>1 line segments do not intersect
		If the denominator in eqn 1 is zero, AB & CD are parallel
		If the numerator in eqn 1 is also zero, AB & CD are collinear.

	*/
	if (dl->mode == DIST_MAX || fmax(A->x, B->x) < fmin(C->x, D->x) || fmax(C->x, D->x) < fmin(A->x, B->x) ||
	    fmax(A->y, B->y) < fmin(C->y, D->y) || fmax(C->y, D->y) < fmin(A->y, B->y))
		return lw_dist2d_seg_seg_endpoints(A, B, C, D, dl);

	double dx1 = B->x - A->x, dy1 = B->y - A->y;
	double dx2 = D->x - C->x, dy2 = D->y - C->y;
	double acx = A->x - C->x, acy = A->y - C->y;
	double r_p1 = acy * dx2, r_p2 = acx * dy2;
	double b_p1 = dx1 * dy2, b_p2 = dy1 * dx2;
	double s_p1 = acy * dx1, s_p2 = acx * dy1;
	r_top = r_p1 - r_p2;
	r_bot = b_p1 - b_p2;
	s_top = s_p1 - s_p2;
	double r_sum = fabs(r_p1) + fabs(r_p2);
	double bot_sum = fabs(b_p1) + fabs(b_p2);
	double s_sum = fabs(s_p1) + fabs(s_p2);

	bool intersects = false;
	POINT2D theP = *A;

	/*
	 * Fast path when r_bot is well-conditioned and both numerators clear their
	 * cancellation error bounds with margin inside (0, 1); boundary, extreme
	 * scales, and near-parallel/near-collinear cases use exact bilinear signs.
	 */
	if (isfinite(dx1) && isfinite(dy1) && isfinite(dx2) && isfinite(dy2) && isfinite(acx) && isfinite(acy) &&
	    isfinite(r_bot) && isfinite(r_top) && isfinite(s_top) && isfinite(bot_sum) && isfinite(r_sum) &&
	    isfinite(s_sum) && bot_sum >= 0x1p-900 && fabs(r_bot) > bot_sum * 1e-4)
	{
		double abs_bot = fabs(r_bot);
		double err_bot = 16.0 * DBL_EPSILON * bot_sum + 16.0 * DBL_MIN;
		double err_r = 16.0 * DBL_EPSILON * r_sum + 16.0 * DBL_MIN;
		double err_s = 16.0 * DBL_EPSILON * s_sum + 16.0 * DBL_MIN;
		double r_sig = (r_bot > 0.0) ? r_top : -r_top;
		double s_sig = (r_bot > 0.0) ? s_top : -s_top;

		if (abs_bot > err_bot && r_sig > err_r && (abs_bot - r_sig) > (err_bot + err_r) && s_sig > err_s &&
		    (abs_bot - s_sig) > (err_bot + err_s))
		{
			r = r_top / r_bot;
			if (r < 0.0)
				r = 0.0;
			if (r > 1.0)
				r = 1.0;
			intersects = true;
			theP.x = A->x + r * dx1;
			theP.y = A->y + r * dy1;
		}
	}

	if (!intersects)
	{
		int pq1 = lw_cross_sign_exact(A, B, C);
		int pq2 = lw_cross_sign_exact(A, B, D);
		int qp1 = (pq1 * pq2 <= 0) ? lw_cross_sign_exact(C, D, A) : 1;
		int qp2 = (pq1 * pq2 <= 0) ? lw_cross_sign_exact(C, D, B) : 1;
		if (pq1 * pq2 > 0 || qp1 * qp2 > 0)
			return lw_dist2d_seg_seg_endpoints(A, B, C, D, dl);

		if (((A->x == C->x) && (A->y == C->y)) || ((A->x == D->x) && (A->y == D->y)))
			theP = *A;
		else if (((B->x == C->x) && (B->y == C->y)) || ((B->x == D->x) && (B->y == D->y)))
			theP = *B;
		else if (pq1 == 0 && lw_pt_in_seg_bbox(C, A, B))
			theP = *C;
		else if (pq2 == 0 && lw_pt_in_seg_bbox(D, A, B))
			theP = *D;
		else if (qp1 == 0 && lw_pt_in_seg_bbox(A, C, D))
			theP = *A;
		else if (qp2 == 0 && lw_pt_in_seg_bbox(B, C, D))
			theP = *B;
		else
		{
			/*
			 * Never interpolate using cancelled floating-point r_top / r_bot;
			 * compute the exact ratio on the shorter segment (avoiding overflow)
			 * and clamp to the overlap of both segment bounding boxes.
			 */
			bool ab_overflow = !isfinite(dx1) || !isfinite(dy1);
			bool cd_overflow = !isfinite(dx2) || !isfinite(dy2);
			double span1 = ab_overflow
					   ? fmax(fabs(0.25 * B->x - 0.25 * A->x), fabs(0.25 * B->y - 0.25 * A->y))
					   : fmax(fabs(dx1), fabs(dy1));
			double span2 = cd_overflow
					   ? fmax(fabs(0.25 * D->x - 0.25 * C->x), fabs(0.25 * D->y - 0.25 * C->y))
					   : fmax(fabs(dx2), fabs(dy2));
			const POINT2D *p0 = A, *p1 = B, *q0 = C, *q1 = D;
			if ((ab_overflow && !cd_overflow) || (ab_overflow == cd_overflow && span2 < span1))
			{
				p0 = C;
				p1 = D;
				q0 = A;
				q1 = B;
			}
			if (p0->x > p1->x || (p0->x == p1->x && p0->y > p1->y))
			{
				const POINT2D *tmp = p0;
				p0 = p1;
				p1 = tmp;
			}
			if (q0->x > q1->x || (q0->x == q1->x && q0->y > q1->y))
			{
				const POINT2D *tmp = q0;
				q0 = q1;
				q1 = tmp;
			}
			double rt, rb;
			int ert, erb;
			lw_bilinear_exact(p0->y, q0->y, q1->x, q0->x, p0->x, q0->x, q1->y, q0->y, -1.0, &rt, &ert);
			lw_bilinear_exact(p1->x, p0->x, q1->y, q0->y, p1->y, p0->y, q1->x, q0->x, -1.0, &rb, &erb);
			if (rb != 0.0)
			{
				double t = ldexp(rt / rb, ert - erb);
				if (t < 0.0)
					t = 0.0;
				else if (t > 1.0)
					t = 1.0;
				double pdx = p1->x - p0->x, pdy = p1->y - p0->y;
				if (t <= 0.5)
				{
					if (isfinite(pdx) && isfinite(pdy))
					{
						theP.x = fma(t, pdx, p0->x);
						theP.y = fma(t, pdy, p0->y);
					}
					else
					{
						theP.x = fma(1.0 - t, p0->x, t * p1->x);
						theP.y = fma(1.0 - t, p0->y, t * p1->y);
					}
				}
				else
				{
					double rt1;
					int ert1;
					lw_bilinear_exact(
					    p1->y, q0->y, q1->x, q0->x, p1->x, q0->x, q1->y, q0->y, -1.0, &rt1, &ert1);
					double s1 = ldexp(-rt1 / rb, ert1 - erb);
					if (s1 < 0.0)
						s1 = 0.0;
					else if (s1 > 0.5)
						s1 = 0.5;
					if (isfinite(pdx) && isfinite(pdy))
					{
						theP.x = fma(s1, -pdx, p1->x);
						theP.y = fma(s1, -pdy, p1->y);
					}
					else
					{
						theP.x = fma(1.0 - s1, p1->x, s1 * p0->x);
						theP.y = fma(1.0 - s1, p1->y, s1 * p0->y);
					}
				}
				/* One Newton refinement step using exact residuals fixes rounded t/s1 amplification. */
				double rq, rp;
				int erq, erp;
				lw_bilinear_exact(theP.y, q0->y, q1->x, q0->x, theP.x, q0->x, q1->y, q0->y, -1.0, &rq, &erq);
				lw_bilinear_exact(theP.x, p0->x, p1->y, p0->y, theP.y, p0->y, p1->x, p0->x, -1.0, &rp, &erp);
				double dtp = ldexp(rq / rb, erq - erb);
				double dtq = ldexp(rp / rb, erp - erb);
				double qdx = q1->x - q0->x, qdy = q1->y - q0->y;
				if (isfinite(pdx) && isfinite(pdy) && isfinite(qdx) && isfinite(qdy) && isfinite(dtp) &&
				    isfinite(dtq))
				{
					theP.x = fma(dtq, qdx, fma(dtp, pdx, theP.x));
					theP.y = fma(dtq, qdy, fma(dtp, pdy, theP.y));
				}
				double minx = fmax(fmin(A->x, B->x), fmin(C->x, D->x));
				double maxx = fmin(fmax(A->x, B->x), fmax(C->x, D->x));
				double miny = fmax(fmin(A->y, B->y), fmin(C->y, D->y));
				double maxy = fmin(fmax(A->y, B->y), fmax(C->y, D->y));
				if (theP.x < minx)
					theP.x = minx;
				else if (theP.x > maxx)
					theP.x = maxx;
				if (theP.y < miny)
					theP.y = miny;
				else if (theP.y > maxy)
					theP.y = maxy;
			}
		}
	}

	lw_dist2d_distpts_set(dl, 0, &theP, &theP);
	return LW_TRUE;
}

/*------------------------------------------------------------------------------------------------------------
End of Brute force functions
--------------------------------------------------------------------------------------------------------------*/

/*------------------------------------------------------------------------------------------------------------
New faster distance calculations
--------------------------------------------------------------------------------------------------------------*/

/**

The new faster calculation comparing pointarray to another pointarray
the arrays can come from both polygons and linestrings.
The naming is not good but comes from that it compares a
chosen selection of the points not all of them
*/
int
lw_dist2d_fast_ptarray_ptarray(POINTARRAY *l1, POINTARRAY *l2, DISTPTS *dl, GBOX *box1, GBOX *box2)
{
	/*here we define two lists to hold our calculated "z"-values and the order number in the geometry*/

	double k, thevalue;
	float deltaX, deltaY, c1m, c2m;
	POINT2D c1, c2;
	const POINT2D *theP;
	float min1X, max1X, max1Y, min1Y, min2X, max2X, max2Y, min2Y;
	uint32_t t;
	uint32_t n1 = l1->npoints;
	uint32_t n2 = l2->npoints;
	size_t list1_size, list2_size;

	LISTSTRUCT *list1, *list2;
	if (!lw_size_mul(sizeof(LISTSTRUCT), (size_t)n1, &list1_size) ||
	    !lw_size_mul(sizeof(LISTSTRUCT), (size_t)n2, &list2_size) || list1_size > LW_MAX_ALLOC_SIZE ||
	    list2_size > LW_MAX_ALLOC_SIZE)
	{
		lwerror("point count exceeds the maximum allocation size");
		return LW_FAILURE;
	}
	list1 = (LISTSTRUCT *)lwalloc(list1_size);
	list2 = (LISTSTRUCT *)lwalloc(list2_size);

	LWDEBUG(2, "lw_dist2d_fast_ptarray_ptarray is called");

	max1X = box1->xmax;
	min1X = box1->xmin;
	max1Y = box1->ymax;
	min1Y = box1->ymin;
	max2X = box2->xmax;
	min2X = box2->xmin;
	max2Y = box2->ymax;
	min2Y = box2->ymin;
	/*we want the center of the bboxes, and calculate the slope between the centerpoints*/
	c1.x = min1X + (max1X - min1X) / 2;
	c1.y = min1Y + (max1Y - min1Y) / 2;
	c2.x = min2X + (max2X - min2X) / 2;
	c2.y = min2Y + (max2Y - min2Y) / 2;

	deltaX = (c2.x - c1.x);
	deltaY = (c2.y - c1.y);

	/*Here we calculate where the line perpendicular to the center-center line crosses the axes for each vertex
	if the center-center line is vertical the perpendicular line will be horizontal and we find it's crossing the
	Y-axes with z = y-kx */
	if ((deltaX * deltaX) < (deltaY * deltaY)) /*North or South*/
	{
		k = -deltaX / deltaY;
		for (t = 0; t < n1; t++) /*for each segment in L1 */
		{
			theP = getPoint2d_cp(l1, t);
			thevalue = theP->y - (k * theP->x);
			list1[t].themeasure = thevalue;
			list1[t].pnr = t;
		}
		for (t = 0; t < n2; t++) /*for each segment in L2*/
		{
			theP = getPoint2d_cp(l2, t);
			thevalue = theP->y - (k * theP->x);
			list2[t].themeasure = thevalue;
			list2[t].pnr = t;
		}
		c1m = c1.y - (k * c1.x);
		c2m = c2.y - (k * c2.x);
	}

	/*if the center-center line is horizontal the perpendicular line will be vertical. To eliminate problems with
	 dividing by zero we are here mirroring the coordinate-system and we find it's crossing the X-axes with z =
	 x-(1/k)y */
	else /*West or East*/
	{
		k = -deltaY / deltaX;
		for (t = 0; t < n1; t++) /*for each segment in L1 */
		{
			theP = getPoint2d_cp(l1, t);
			thevalue = theP->x - (k * theP->y);
			list1[t].themeasure = thevalue;
			list1[t].pnr = t;
			/* lwnotice("l1 %d, measure=%f",t,thevalue ); */
		}
		for (t = 0; t < n2; t++) /*for each segment in L2*/
		{
			theP = getPoint2d_cp(l2, t);
			thevalue = theP->x - (k * theP->y);
			list2[t].themeasure = thevalue;
			list2[t].pnr = t;
			/* lwnotice("l2 %d, measure=%f",t,thevalue ); */
		}
		c1m = c1.x - (k * c1.y);
		c2m = c2.x - (k * c2.y);
	}

	/*we sort our lists by the calculated values*/
	qsort(list1, n1, sizeof(LISTSTRUCT), struct_cmp_by_measure);
	qsort(list2, n2, sizeof(LISTSTRUCT), struct_cmp_by_measure);

	if (c1m < c2m)
	{
		if (!lw_dist2d_pre_seg_seg(l1, l2, list1, list2, k, dl))
		{
			lwfree(list1);
			lwfree(list2);
			return LW_FALSE;
		}
	}
	else
	{
		dl->twisted = ((dl->twisted) * (-1));
		if (!lw_dist2d_pre_seg_seg(l2, l1, list2, list1, k, dl))
		{
			lwfree(list1);
			lwfree(list2);
			return LW_FALSE;
		}
	}
	lwfree(list1);
	lwfree(list2);
	return LW_TRUE;
}

int
struct_cmp_by_measure(const void *a, const void *b)
{
	LISTSTRUCT *ia = (LISTSTRUCT *)a;
	LISTSTRUCT *ib = (LISTSTRUCT *)b;
	return (ia->themeasure > ib->themeasure) ? 1 : ((ia->themeasure < ib->themeasure) ? -1 : 0);
}

/**	preparation before lw_dist2d_seg_seg. */
int
lw_dist2d_pre_seg_seg(POINTARRAY *l1, POINTARRAY *l2, LISTSTRUCT *list1, LISTSTRUCT *list2, double k, DISTPTS *dl)
{
	const POINT2D *p1, *p2, *p3, *p4, *p01, *p02;
	int pnr1, pnr2, pnr3, pnr4, n1, n2, i, u, r, twist;
	double maxmeasure;
	n1 = l1->npoints;
	n2 = l2->npoints;

	LWDEBUG(2, "lw_dist2d_pre_seg_seg is called");

	p1 = getPoint2d_cp(l1, list1[0].pnr);
	p3 = getPoint2d_cp(l2, list2[0].pnr);
	lw_dist2d_pt_pt(p1, p3, dl);
	maxmeasure = sqrt(dl->distance * dl->distance + (dl->distance * dl->distance * k * k));
	twist = dl->twisted; /*to keep the incoming order between iterations*/
	for (i = (n1 - 1); i >= 0; --i)
	{
		/*we break this iteration when we have checked every point closer to our perpendicular "checkline" than
		 * our shortest found distance*/
		if (((list2[0].themeasure - list1[i].themeasure)) > maxmeasure)
			break;
		/*because we are not iterating in the original point order we have to check the segment before and after
		 * every point*/
		for (r = -1; r <= 1; r += 2)
		{
			pnr1 = list1[i].pnr;
			p1 = getPoint2d_cp(l1, pnr1);
			if (pnr1 + r < 0)
			{
				p01 = getPoint2d_cp(l1, (n1 - 1));
				if ((p1->x == p01->x) && (p1->y == p01->y))
					pnr2 = (n1 - 1);
				else
					pnr2 = pnr1; /* if it is a line and the last and first point is not the same we
							avoid the edge between start and end this way*/
			}

			else if (pnr1 + r > (n1 - 1))
			{
				p01 = getPoint2d_cp(l1, 0);
				if ((p1->x == p01->x) && (p1->y == p01->y))
					pnr2 = 0;
				else
					pnr2 = pnr1; /* if it is a line and the last and first point is not the same we
							avoid the edge between start and end this way*/
			}
			else
				pnr2 = pnr1 + r;

			p2 = getPoint2d_cp(l1, pnr2);
			for (u = 0; u < n2; ++u)
			{
				if (((list2[u].themeasure - list1[i].themeasure)) >= maxmeasure)
					break;
				pnr3 = list2[u].pnr;
				p3 = getPoint2d_cp(l2, pnr3);
				if (pnr3 == 0)
				{
					p02 = getPoint2d_cp(l2, (n2 - 1));
					if ((p3->x == p02->x) && (p3->y == p02->y))
						pnr4 = (n2 - 1);
					else
						pnr4 = pnr3; /* if it is a line and the last and first point is not the
								same we avoid the edge between start and end this way*/
				}
				else
					pnr4 = pnr3 - 1;

				p4 = getPoint2d_cp(l2, pnr4);
				dl->twisted = twist;
				if (!lw_dist2d_selected_seg_seg(p1, p2, p3, p4, dl))
					return LW_FALSE;

				if (pnr3 >= (n2 - 1))
				{
					p02 = getPoint2d_cp(l2, 0);
					if ((p3->x == p02->x) && (p3->y == p02->y))
						pnr4 = 0;
					else
						pnr4 = pnr3; /* if it is a line and the last and first point is not the
								same we avoid the edge between start and end this way*/
				}

				else
					pnr4 = pnr3 + 1;

				p4 = getPoint2d_cp(l2, pnr4);
				dl->twisted = twist; /*we reset the "twist" for each iteration*/
				if (!lw_dist2d_selected_seg_seg(p1, p2, p3, p4, dl))
					return LW_FALSE;
				/*here we "translate" the found mindistance so it can be compared to our "z"-values*/
				maxmeasure = sqrt(dl->distance * dl->distance + (dl->distance * dl->distance * k * k));
			}
		}
	}

	return LW_TRUE;
}

/**
	This is the same function as lw_dist2d_seg_seg but
	without any calculations to determine intersection since we
	already know they do not intersect
*/
int
lw_dist2d_selected_seg_seg(const POINT2D *A, const POINT2D *B, const POINT2D *C, const POINT2D *D, DISTPTS *dl)
{
	if (lw_dist2d_seg_boxes_beyond(A, B, C, D, dl))
		return LW_TRUE;

	/*A and B are the same point */
	if ((A->x == B->x) && (A->y == B->y))
	{
		return lw_dist2d_pt_seg(A, C, D, dl);
	}
	/*U and V are the same point */

	if ((C->x == D->x) && (C->y == D->y))
	{
		dl->twisted *= -1;
		return lw_dist2d_pt_seg(D, A, B, dl);
	}

	if ((lw_dist2d_pt_seg(A, C, D, dl)) && (lw_dist2d_pt_seg(B, C, D, dl)))
	{
		/* change the order of inputted geometries and that we notice by changing sign on dl->twisted */
		dl->twisted *= -1;
		return ((lw_dist2d_pt_seg(C, A, B, dl)) && (lw_dist2d_pt_seg(D, A, B, dl)));
	}
	else
		return LW_FALSE; /* if any of the calls to lw_dist2d_pt_seg goes wrong we return false*/
}

/*------------------------------------------------------------------------------------------------------------
End of New faster distance calculations
--------------------------------------------------------------------------------------------------------------*/

/*------------------------------------------------------------------------------------------------------------
Functions in common for Brute force and new calculation
--------------------------------------------------------------------------------------------------------------*/

static int
lw_pt_seg_proj_region(const POINT2D *C,
		      const POINT2D *A,
		      const POINT2D *B,
		      double dx,
		      double dy,
		      double L2,
		      double *t_near_out,
		      bool *near_b_out)
{
	/* Canonicalize endpoints so fast and fallback paths are reversal-invariant. */
	bool swapped = (A->x > B->x || (A->x == B->x && A->y > B->y));
	const POINT2D *pa = swapped ? B : A;
	const POINT2D *pb = swapped ? A : B;
	double cdx = swapped ? -dx : dx;
	double cdy = swapped ? -dy : dy;
	double ca_x = C->x - pa->x, ca_y = C->y - pa->y;
	if (fabs(cdx) < 1e150 && fabs(cdy) < 1e150 && fabs(ca_x) < 1e150 && fabs(ca_y) < 1e150 && isfinite(L2) &&
	    L2 >= 0x1p-900)
	{
		double dot = ca_x * cdx + ca_y * cdy;
		/*
		 * Classic semi-static dot bound (~8*u = 4*DBL_EPSILON); 1e-12 + 8*DBL_MIN
		 * covers subtraction/product/sum rounding and subnormal underflow safely.
		 */
		double dot_err = 1e-12 * (fabs(ca_x * cdx) + fabs(ca_y * cdy) + L2) + 8.0 * DBL_MIN;
		if (isfinite(dot) && isfinite(dot_err))
		{
			if (dot < -dot_err)
				return swapped ? 1 : -1;
			if (dot > L2 + dot_err)
				return swapped ? -1 : 1;
			if (dot > dot_err && dot < L2 - dot_err)
			{
				if (!t_near_out)
					return 0;
				if (dot > 0.5 * L2)
				{
					double bc_x = pb->x - C->x, bc_y = pb->y - C->y;
					double dot_b = bc_x * cdx + bc_y * cdy;
					double dot_b_err =
					    1e-12 * (fabs(bc_x * cdx) + fabs(bc_y * cdy) + L2) + 8.0 * DBL_MIN;
					if (fabs(bc_x) < 1e150 && fabs(bc_y) < 1e150 && isfinite(dot_b) &&
					    isfinite(dot_b_err) && dot_b > dot_b_err)
					{
						*t_near_out = dot_b / L2;
						if (near_b_out)
							*near_b_out = !swapped;
						return 0;
					}
				}
				else
				{
					*t_near_out = dot / L2;
					if (near_b_out)
						*near_b_out = swapped;
					return 0;
				}
			}
		}
	}

	bool near_pb = false;
	int reg = lw_pt_seg_proj_region_exact(C, pa, pb, t_near_out, near_b_out ? &near_pb : NULL);
	if (near_b_out)
		*near_b_out = swapped ? !near_pb : near_pb;
	return swapped ? -reg : reg;
}

/*
 * Perpendicular distance (or squared distance when squared=true) from C to line AB.
 * Canonicalizes segment endpoints so (C, A, B) and (C, B, A) take identical paths,
 * and falls back to exact FMA-Shewchuk expansion on cancellation, underflow, or overflow.
 */
static double
lw_pt_seg_perp_dist_2d(const POINT2D *C, const POINT2D *A, const POINT2D *B, bool squared)
{
	if (A->x > B->x || (A->x == B->x && A->y > B->y))
	{
		const POINT2D *tmp = A;
		A = B;
		B = tmp;
	}
	if (A->x == B->x)
	{
		double d = fabs(C->x - A->x);
		return squared ? d * d : d;
	}
	if (A->y == B->y)
	{
		double d = fabs(C->y - A->y);
		return squared ? d * d : d;
	}

	double dx = B->x - A->x;
	double dy = B->y - A->y;
	double ay = A->y - C->y;
	double ax = A->x - C->x;
	if (fabs(dx) < 1e150 && fabs(dy) < 1e150 && fabs(ax) < 1e150 && fabs(ay) < 1e150)
	{
		double L2 = dx * dx + dy * dy;
		double detleft = ay * dx;
		double detright = ax * dy;
		double det = detleft - detright;
		double detsum = fabs(detleft) + fabs(detright);

		/* Require > ~4 bits above cancellation before trusting double cross product. */
		if (isfinite(det) && isfinite(L2) && L2 >= 0x1p-900 && fabs(det) >= 0x1p-900 &&
		    fabs(det) > detsum * 0.05)
		{
			double s_num = lw_diff_of_products(ay, dx, ax, dy);
			double dist = fabs(s_num) / sqrt(L2);
			return squared ? dist * dist : dist;
		}
	}

	double dist = lw_pt_seg_perp_dist_exact(C, A, B);
	return squared ? dist * dist : dist;
}

int
lw_dist2d_pt_seg(const POINT2D *C, const POINT2D *A, const POINT2D *B, DISTPTS *dl)
{
	POINT2D P;

	if (lw_dist2d_seg_boxes_beyond(C, C, A, B, dl))
		return LW_TRUE;

	int is_vertical = (A->x == B->x);
	int is_horizontal = (A->y == B->y);

	/*
	 * If A == B, then use pt-pt distance
	 */
	if (is_vertical && is_horizontal)
		return lw_dist2d_pt_pt(C, A, dl);

	double dx = B->x - A->x;
	double dy = B->y - A->y;
	double L2 = (dx * dx) + (dy * dy);

	/*
	 * This is for finding the maxdistance.
	 * The maxdistance have to be between two vertices,
	 * compared to mindistance which can be between two vertices.
	 */
	if (dl->mode == DIST_MAX)
	{
		double r = ((C->x - A->x) * dx + (C->y - A->y) * dy) / L2;
		if (r >= 0.5)
			return lw_dist2d_pt_pt(C, A, dl);
		else /* (r < 0.5) */
			return lw_dist2d_pt_pt(C, B, dl);
	}

	double t_near = 0.0;
	bool near_b = false;
	int region = lw_pt_seg_proj_region(C, A, B, dx, dy, L2, &t_near, &near_b);
	if (region < 0)
		return lw_dist2d_pt_pt(C, A, dl);
	if (region > 0)
		return lw_dist2d_pt_pt(C, B, dl);

	/*
	 * If the projection of point C on the segment is
	 * between A and B then we find that "point on segment"
	 * and send it to lw_dist2d_pt_pt
	 */
	if (is_horizontal)
	{
		P.x = C->x;
		P.y = A->y;
		return lw_dist2d_pt_pt(C, &P, dl);
	}
	if (is_vertical)
	{
		P.x = A->x;
		P.y = C->y;
		return lw_dist2d_pt_pt(C, &P, dl);
	}

	double dist = lw_pt_seg_perp_dist_2d(C, A, B, false);
	if (dist == 0.0)
	{
		lw_dist2d_distpts_set(dl, 0.0, C, C);
		return LW_TRUE;
	}
	if (dist < dl->distance)
	{
		dl->distance = dist;
		{
			/*
			 * Use a translation- and reversal-invariant criterion: when the
			 * perpendicular distance is orders of magnitude smaller than the
			 * distance along the segment from the nearer endpoint, stepping from C
			 * along the canonical normal avoids amplifying rounding in t_near by
			 * |B - A|. Otherwise project from the nearer endpoint with explicit
			 * fma() so normal segments match 1af7806154 bit-for-bit.
			 */
			const POINT2D *pa = A, *pb = B;
			if (pa->x > pb->x || (pa->x == pb->x && pa->y > pb->y))
			{
				const POINT2D *tmp = pa;
				pa = pb;
				pb = tmp;
			}
			double cdx = pb->x - pa->x;
			double cdy = pb->y - pa->y;
			double len = lw_hypot2d(cdx, cdy);
			double len_scale = 1.0;
			if (!isfinite(cdx) || !isfinite(cdy) || !isfinite(len))
			{
				cdx = 0.25 * pb->x - 0.25 * pa->x;
				cdy = 0.25 * pb->y - 0.25 * pa->y;
				len = lw_hypot2d(cdx, cdy);
				len_scale = 4.0;
			}
			if (len > 0.0 && isfinite(len) && dist < t_near * (1e-4 * len_scale * len))
			{
				int side = lw_cross_sign_exact(pa, pb, C);
				if (side != 0)
				{
					P.x = C->x + side * dist * (cdy / len);
					P.y = C->y - side * dist * (cdx / len);
					double minx = fmin(pa->x, pb->x), maxx = fmax(pa->x, pb->x);
					double miny = fmin(pa->y, pb->y), maxy = fmax(pa->y, pb->y);
					if (P.x < minx)
						P.x = minx;
					else if (P.x > maxx)
						P.x = maxx;
					if (P.y < miny)
						P.y = miny;
					else if (P.y > maxy)
						P.y = maxy;
				}
				else
					P = *C;
			}
			else if (isfinite(dx) && isfinite(dy))
			{
				if (!near_b)
				{
					P.x = fma(t_near, dx, A->x);
					P.y = fma(t_near, dy, A->y);
				}
				else
				{
					P.x = fma(t_near, -dx, B->x);
					P.y = fma(t_near, -dy, B->y);
				}
			}
			else if (!near_b)
			{
				P.x = fma(1.0 - t_near, A->x, t_near * B->x);
				P.y = fma(1.0 - t_near, A->y, t_near * B->y);
			}
			else
			{
				P.x = fma(1.0 - t_near, B->x, t_near * A->x);
				P.y = fma(1.0 - t_near, B->y, t_near * A->y);
			}
			if (dl->twisted > 0)
			{
				dl->p1 = *C;
				dl->p2 = P;
			}
			else
			{
				dl->p1 = P;
				dl->p2 = *C;
			}
		}
	}
	return LW_TRUE;
}

/** Compares incoming points and stores the points closest to each other or most far away from each other depending on
 * dl->mode (max or min) */
int
lw_dist2d_pt_pt(const POINT2D *thep1, const POINT2D *thep2, DISTPTS *dl)
{
	double hside = thep2->x - thep1->x;
	double vside = thep2->y - thep1->y;
	double ah = fabs(hside);
	double av = fabs(vside);
	double dist = (ah < 1e150 && av < 1e150 && (ah >= 1e-150 || av >= 1e-150 || (ah == 0.0 && av == 0.0)))
			  ? sqrt(hside * hside + vside * vside)
			  : hypot(hside, vside);

	/*multiplication with mode to handle mindistance (mode=1) and maxdistance (mode = (-1)*/
	if (((dl->distance - dist) * (dl->mode)) > 0)
	{
		dl->distance = dist;

		/* To get the points in right order. twisted is updated between 1 and (-1) every time the order is
		 * changed earlier in the chain*/
		if (dl->twisted > 0)
		{
			dl->p1 = *thep1;
			dl->p2 = *thep2;
		}
		else
		{
			dl->p1 = *thep2;
			dl->p2 = *thep1;
		}
	}
	return LW_TRUE;
}

/*------------------------------------------------------------------------------------------------------------
End of Functions in common for Brute force and new calculation
--------------------------------------------------------------------------------------------------------------*/

inline double
distance2d_pt_pt(const POINT2D *p1, const POINT2D *p2)
{
	double hside = p2->x - p1->x;
	double vside = p2->y - p1->y;

	return hypot(hside, vside);
}

/* return distance squared, useful to avoid sqrt calculations */
double
distance2d_sqr_pt_seg(const POINT2D *C, const POINT2D *A, const POINT2D *B)
{
	/*if start==end, then use pt distance */
	if ((A->x == B->x) && (A->y == B->y))
		return distance2d_sqr_pt_pt(C, A);

	double ba_x = (B->x - A->x);
	double ba_y = (B->y - A->y);
	double ab_length_sqr = (ba_x * ba_x + ba_y * ba_y);

	int region = lw_pt_seg_proj_region(C, A, B, ba_x, ba_y, ab_length_sqr, NULL, NULL);
	if (region < 0)
		return distance2d_sqr_pt_pt(C, A);
	if (region > 0)
		return distance2d_sqr_pt_pt(C, B);

	if (A->x == B->x)
	{
		double d = C->x - A->x;
		return d * d;
	}
	if (A->y == B->y)
	{
		double d = C->y - A->y;
		return d * d;
	}

	return lw_pt_seg_perp_dist_2d(C, A, B, true);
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
	double len_sqr;
} LWSPLIT_VECTOR;

static LWSPLIT_VECTOR
lw_split_vector(const POINT4D *a, const POINT4D *b)
{
	LWSPLIT_VECTOR v;
	LWSPLIT_NUMBER len2;
	v.x = lw_split_delta(a->x, b->x);
	v.y = lw_split_delta(a->y, b->y);
	v.length.exponent = lw_split_common_exponent(v.x, v.y);
	/*
	 * Compute scaled squared length via lw_split_sum/lw_split_product and
	 * IEEE sqrt() instead of libm hypot(): components are already scaled to
	 * [0, 1) so overflow/underflow cannot occur, ldexp() prevents asymmetric
	 * compiler FMA contraction, addition is X/Y-symmetric, and rounding is
	 * bit-identical across glibc, FreeBSD msun, and Apple libSystem.
	 */
	len2 = lw_split_sum(lw_split_product(v.x, v.x), lw_split_product(v.y, v.y));
	v.len_sqr = ldexp(len2.mantissa, len2.exponent - 2 * v.length.exponent);
	v.length.mantissa = sqrt(v.len_sqr);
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
 * Return the XY offset from the segment and optionally the projection and
 * distance from A along the segment. Keep the exponent of
 * each delta separately: scaling a whole vector can erase a small offset
 * transverse to a very long segment before computing the distance.
 */
double
lw_pt_seg_project_2d(const POINT4D *pt, const POINT4D *a, const POINT4D *b, POINT4D *projected, double *along)
{
	LWSPLIT_VECTOR ab = lw_split_vector(a, b);
	LWSPLIT_VECTOR offset = lw_split_vector(a, pt);
	LWSPLIT_NUMBER dot = lw_split_dot(offset, ab);
	const double len_sqr = ab.len_sqr;

	/* Calculate from the nearer endpoint to keep the short distance accurate. */
	const bool reverse = ldexp(dot.mantissa, dot.exponent - 2 * ab.length.exponent) > 0.5 * len_sqr;
	if (reverse)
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
		if (along)
			*along = reverse ? ldexp(ab.length.mantissa, ab.length.exponent) : 0;
		return ldexp(offset.length.mantissa, offset.length.exponent);
	}

	if (along)
	{
		const double length = ab.length.mantissa;
		const double from_near_end = ldexp(dot.mantissa / length, dot.exponent - ab.length.exponent);
		*along = reverse ? ldexp(length, ab.length.exponent) - from_near_end : from_near_end;
	}

	if (projected)
	{
		const LWSPLIT_NUMBER fraction = {dot.mantissa / ab.len_sqr, dot.exponent - 2 * ab.length.exponent};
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

/**
 * Compute the azimuth of segment AB in radians.
 * Return 0 on exception (same point), 1 otherwise.
 */
int
azimuth_pt_pt(const POINT2D *A, const POINT2D *B, double *d)
{
	if (A->x == B->x)
	{
		if (A->y == B->y)
		{
			return LW_FALSE;
		}
		*d = A->y < B->y ? 0.0 : M_PI;
		return LW_TRUE;
	}
	/* TODO: use M_PI_2 instead of M_PI/2 ? */
	*d = fmod(2 * M_PI + M_PI / 2 - atan2(B->y - A->y, B->x - A->x), 2 * M_PI);

	/* TODO: convert 2*M_PI to 0 ? */
	return LW_TRUE;
}

/**
 * Azimuth is angle in radians from vertical axis
 *
 */
int
project_pt(const POINT2D *P, double distance, double azimuth, POINT2D *R)
{
	const double TWOPI = 2.0 * M_PI;
	double slope;
	/* Deal with azimuth out of (-360,360) range */
	int orbits = floor(azimuth / TWOPI);
	azimuth -= TWOPI * orbits;
	/* Convert from azimuth to conventional slope */
	slope = TWOPI - azimuth + M_PI_2;
	if (slope > 0 && slope > TWOPI)
		slope -= TWOPI;
	if (slope < 0 && slope < -TWOPI)
		slope += TWOPI;

	double dx = cos(slope) * distance;
	double dy = sin(slope) * distance;
	R->x = P->x + dx;
	R->y = P->y + dy;
	return LW_TRUE;
}

/**
 * Azimuth is angle in radians from vertical axis
 *
 */
int
project_pt_pt(const POINT4D *A, const POINT4D *B, double distance, POINT4D *R)
{
	/* Convert from azimuth to conventional slope */
	double len = distance2d_pt_pt((const POINT2D *)A, (const POINT2D *)B);
	double prop = distance / len;
	double dx = (B->x - A->x) * prop;
	double dy = (B->y - A->y) * prop;
	double dz = (B->z - A->z) * prop;
	double dm = (B->m - A->m) * prop;
	R->x = B->x + dx;
	R->y = B->y + dy;
	if (isfinite(dz))
		R->z = B->z + dz;
	if (isfinite(dm))
		R->m = B->m + dm;
	return LW_TRUE;
}

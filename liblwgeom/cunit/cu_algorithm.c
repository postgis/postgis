/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 * Copyright 2008 Paul Ramsey
 * Copyright 2018, 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include "CUnit/Basic.h"

#include "liblwgeom_internal.h"
#include "cu_tester.h"

/*
** Global variables used by tests below
*/

/* Two-point objects */
POINTARRAY *pa21 = NULL;
POINTARRAY *pa22 = NULL;
LWLINE *l21 = NULL;
LWLINE *l22 = NULL;
/* Parsing support */
LWGEOM_PARSER_RESULT parse_result;

/*
** The suite initialization function.
** Create any reused objects.
*/
static int
init_cg_suite(void)
{
	pa21 = ptarray_construct(0, 0, 2);
	pa22 = ptarray_construct(0, 0, 2);
	l21 = lwline_construct(SRID_UNKNOWN, NULL, pa21);
	l22 = lwline_construct(SRID_UNKNOWN, NULL, pa22);
	return 0;
}

/*
** The suite cleanup function.
** Frees any global objects.
*/
static int
clean_cg_suite(void)
{
	if (l21)
		lwline_free(l21);
	if (l22)
		lwline_free(l22);
	return 0;
}

/*
** Test left/right side.
*/
static void
test_lw_segment_side(void)
{
	int rv = 0;
	POINT2D p1, p2, q;

	/* Vertical line at x=0 */
	p1.x = 0.0;
	p1.y = 0.0;
	p2.x = 0.0;
	p2.y = 1.0;

	/* On the left */
	q.x = -2.0;
	q.y = 1.5;
	rv = lw_segment_side(&p1, &p2, &q);
	// printf("left %g\n",rv);
	CU_ASSERT(rv < 0);

	/* On the right */
	q.x = 2.0;
	rv = lw_segment_side(&p1, &p2, &q);
	// printf("right %g\n",rv);
	CU_ASSERT(rv > 0);

	/* On the line */
	q.x = 0.0;
	rv = lw_segment_side(&p1, &p2, &q);
	// printf("on line %g\n",rv);
	CU_ASSERT_EQUAL(rv, 0);

	/*
	 * FMA contraction robustness: strictly collinear point on large diagonal
	 * must report 0 in both endpoint orders, and near-collinear point must
	 * preserve strict antisymmetry.
	 */
	p1 = (POINT2D){7.0, 7.0};
	p2 = (POINT2D){1000000.0, 1000000.0};
	q = (POINT2D){999999.9999999997, 999999.9999999997};
	CU_ASSERT_EQUAL(lw_segment_side(&p1, &p2, &q), 0);
	CU_ASSERT_EQUAL(lw_segment_side(&p2, &p1, &q), 0);

	q = (POINT2D){999999.9999999998, 999999.9999999997};
	rv = lw_segment_side(&p1, &p2, &q);
	CU_ASSERT(rv != 0);
	CU_ASSERT_EQUAL(rv, -lw_segment_side(&p2, &p1, &q));
}

static void
test_lw_arc_center(void)
{
	/* double lw_arc_center(const POINT2D *p1, const POINT2D *p2, const POINT2D *p3, POINT2D *result); */
	POINT2D c1;
	double d1;
	POINT2D p1, p2, p3;

	p1.x = 2047538.600;
	p1.y = 7268770.435;
	p2.x = 2047538.598;
	p2.y = 7268770.435;
	p3.x = 2047538.596;
	p3.y = 7268770.436;

	d1 = lw_arc_center(&p1, &p2, &p3, &c1);

	CU_ASSERT_DOUBLE_EQUAL(d1, 0.0046097720751, 0.0001);
	CU_ASSERT_DOUBLE_EQUAL(c1.x, 2047538.599, 0.001);
	CU_ASSERT_DOUBLE_EQUAL(c1.y, 7268770.4395, 0.001);

	// printf("lw_arc_center: (%12.12g, %12.12g) %12.12g\n", c1.x, c1.y, d1);
}

/*
** Test crossings side.
*/
static void
test_lw_segment_intersects(void)
{
	POINT2D p1, p2, q1, q2;

	/* P: Vertical line at x=0 */
	p1.x = 0.0;
	p1.y = 0.0;
	p2.x = 0.0;
	p2.y = 1.0;

	/* Q: Horizontal line crossing left to right */
	q1.x = -0.5;
	q1.y = 0.5;
	q2.x = 0.5;
	q2.y = 0.5;
	CU_ASSERT(lw_segment_intersects(&p1, &p2, &q1, &q2) == SEG_CROSS_RIGHT);

	/* Q: Horizontal line crossing right to left */
	q1.x = 0.5;
	q1.y = 0.5;
	q2.x = -0.5;
	q2.y = 0.5;
	CU_ASSERT(lw_segment_intersects(&p1, &p2, &q1, &q2) == SEG_CROSS_LEFT);

	/* Q: Horizontal line not crossing right to left */
	q1.x = 0.5;
	q1.y = 1.5;
	q2.x = -0.5;
	q2.y = 1.5;
	CU_ASSERT(lw_segment_intersects(&p1, &p2, &q1, &q2) == SEG_NO_INTERSECTION);

	/* Q: Horizontal line crossing at second vertex right to left */
	q1.x = 0.5;
	q1.y = 1.0;
	q2.x = -0.5;
	q2.y = 1.0;
	CU_ASSERT(lw_segment_intersects(&p1, &p2, &q1, &q2) == SEG_NO_INTERSECTION);

	/* Q: Horizontal line crossing at first vertex right to left */
	q1.x = 0.5;
	q1.y = 0.0;
	q2.x = -0.5;
	q2.y = 0.0;
	CU_ASSERT(lw_segment_intersects(&p1, &p2, &q1, &q2) == SEG_CROSS_LEFT);

	/* Q: Diagonal line with large range crossing at first vertex right to left */
	q1.x = 0.5;
	q1.y = 10.0;
	q2.x = -0.5;
	q2.y = -10.0;
	CU_ASSERT(lw_segment_intersects(&p1, &p2, &q1, &q2) == SEG_CROSS_LEFT);

	/* Q: Diagonal line with large range crossing at second vertex right to left */
	q1.x = 0.5;
	q1.y = 11.0;
	q2.x = -0.5;
	q2.y = -9.0;
	CU_ASSERT(lw_segment_intersects(&p1, &p2, &q1, &q2) == SEG_NO_INTERSECTION);

	/* Q: Horizontal touching from left at second vertex*/
	q1.x = -0.5;
	q1.y = 0.5;
	q2.x = 0.0;
	q2.y = 0.5;
	CU_ASSERT(lw_segment_intersects(&p1, &p2, &q1, &q2) == SEG_NO_INTERSECTION);

	/* Q: Horizontal touching from right at first vertex */
	q1.x = 0.0;
	q1.y = 0.5;
	q2.x = 0.5;
	q2.y = 0.5;
	CU_ASSERT(lw_segment_intersects(&p1, &p2, &q1, &q2) == SEG_CROSS_RIGHT);

	/* Q: Horizontal touching from left and far below on second vertex */
	q1.x = -0.5;
	q1.y = -10.5;
	q2.x = 0.0;
	q2.y = 0.5;
	CU_ASSERT(lw_segment_intersects(&p1, &p2, &q1, &q2) == SEG_NO_INTERSECTION);

	/* Q: Horizontal touching from right and far above on second vertex */
	q1.x = 0.5;
	q1.y = 10.5;
	q2.x = 0.0;
	q2.y = 0.5;
	CU_ASSERT(lw_segment_intersects(&p1, &p2, &q1, &q2) == SEG_NO_INTERSECTION);

	/* Q: Co-linear from top */
	q1.x = 0.0;
	q1.y = 10.0;
	q2.x = 0.0;
	q2.y = 0.5;
	CU_ASSERT(lw_segment_intersects(&p1, &p2, &q1, &q2) == SEG_COLINEAR);

	/* Q: Co-linear from bottom */
	q1.x = 0.0;
	q1.y = -10.0;
	q2.x = 0.0;
	q2.y = 0.5;
	CU_ASSERT(lw_segment_intersects(&p1, &p2, &q1, &q2) == SEG_COLINEAR);

	/* Q: Co-linear contained */
	q1.x = 0.0;
	q1.y = 0.4;
	q2.x = 0.0;
	q2.y = 0.5;
	CU_ASSERT(lw_segment_intersects(&p1, &p2, &q1, &q2) == SEG_COLINEAR);

	/* Q: Horizontal touching at end point from left */
	q1.x = -0.5;
	q1.y = 1.0;
	q2.x = 0.0;
	q2.y = 1.0;
	CU_ASSERT(lw_segment_intersects(&p1, &p2, &q1, &q2) == SEG_NO_INTERSECTION);

	/* Q: Horizontal touching at end point from right */
	q1.x = 0.0;
	q1.y = 1.0;
	q2.x = 0.0;
	q2.y = 0.5;
	CU_ASSERT(lw_segment_intersects(&p1, &p2, &q1, &q2) == SEG_COLINEAR);

	/* Q: Horizontal touching at start point from left */
	q1.x = 0.0;
	q1.y = 0.0;
	q2.x = -0.5;
	q2.y = 0.0;
	CU_ASSERT(lw_segment_intersects(&p1, &p2, &q1, &q2) == SEG_CROSS_LEFT);

	/* Q: Horizontal touching at start point from right */
	q1.x = 0.0;
	q1.y = 0.0;
	q2.x = 0.5;
	q2.y = 0.0;
	CU_ASSERT(lw_segment_intersects(&p1, &p2, &q1, &q2) == SEG_CROSS_RIGHT);
}

static void
test_lwline_crossing_short_lines(void)
{

	POINT4D p;

	/*
	** Simple test, two two-point lines
	*/

	/* Vertical line from 0,0 to 1,1 */
	p.x = 0.0;
	p.y = 0.0;
	ptarray_set_point4d(pa21, 0, &p);
	p.y = 1.0;
	ptarray_set_point4d(pa21, 1, &p);

	/* Horizontal, crossing mid-segment */
	p.x = -0.5;
	p.y = 0.5;
	ptarray_set_point4d(pa22, 0, &p);
	p.x = 0.5;
	ptarray_set_point4d(pa22, 1, &p);

	CU_ASSERT(lwline_crossing_direction(l21, l22) == LINE_CROSS_RIGHT);

	/* Horizontal, crossing at top end vertex (end crossings don't count) */
	p.x = -0.5;
	p.y = 1.0;
	ptarray_set_point4d(pa22, 0, &p);
	p.x = 0.5;
	ptarray_set_point4d(pa22, 1, &p);

	CU_ASSERT(lwline_crossing_direction(l21, l22) == LINE_NO_CROSS);

	/* Horizontal, crossing at bottom end vertex */
	p.x = -0.5;
	p.y = 0.0;
	ptarray_set_point4d(pa22, 0, &p);
	p.x = 0.5;
	ptarray_set_point4d(pa22, 1, &p);

	CU_ASSERT(lwline_crossing_direction(l21, l22) == LINE_CROSS_RIGHT);

	/* Horizontal, no crossing */
	p.x = -0.5;
	p.y = 2.0;
	ptarray_set_point4d(pa22, 0, &p);
	p.x = 0.5;
	ptarray_set_point4d(pa22, 1, &p);

	CU_ASSERT(lwline_crossing_direction(l21, l22) == LINE_NO_CROSS);

	/* Vertical, no crossing */
	p.x = -0.5;
	p.y = 0.0;
	ptarray_set_point4d(pa22, 0, &p);
	p.y = 1.0;
	ptarray_set_point4d(pa22, 1, &p);

	CU_ASSERT(lwline_crossing_direction(l21, l22) == LINE_NO_CROSS);
}

static void
test_lwline_crossing_long_lines(void)
{
	LWLINE *l51;
	LWLINE *l52;
	/*
	** More complex test, longer lines and multiple crossings
	*/
	/* Vertical line with vertices at y integers */
	l51 = (LWLINE *)lwgeom_from_wkt("LINESTRING(0 0, 0 1, 0 2, 0 3, 0 4)", LW_PARSER_CHECK_NONE);

	/* Two crossings at segment midpoints */
	l52 = (LWLINE *)lwgeom_from_wkt("LINESTRING(1 1, -1 1.5, 1 3, 1 4, 1 5)", LW_PARSER_CHECK_NONE);
	CU_ASSERT(lwline_crossing_direction(l51, l52) == LINE_MULTICROSS_END_SAME_FIRST_LEFT);
	lwline_free(l52);

	/* One crossing at interior vertex */
	l52 = (LWLINE *)lwgeom_from_wkt("LINESTRING(1 1, 0 1, -1 1, -1 2, -1 3)", LW_PARSER_CHECK_NONE);
	CU_ASSERT(lwline_crossing_direction(l51, l52) == LINE_CROSS_LEFT);
	lwline_free(l52);

	/* Two crossings at interior vertices */
	l52 = (LWLINE *)lwgeom_from_wkt("LINESTRING(1 1, 0 1, -1 1, 0 3, 1 3)", LW_PARSER_CHECK_NONE);
	CU_ASSERT(lwline_crossing_direction(l51, l52) == LINE_MULTICROSS_END_SAME_FIRST_LEFT);
	lwline_free(l52);

	/* Two crossings, one at the first vertex on at interior vertex */
	l52 = (LWLINE *)lwgeom_from_wkt("LINESTRING(1 0, 0 0, -1 1, 0 3, 1 3)", LW_PARSER_CHECK_NONE);
	CU_ASSERT(lwline_crossing_direction(l51, l52) == LINE_MULTICROSS_END_SAME_FIRST_LEFT);
	lwline_free(l52);

	/* Two crossings, one at the first vertex on the next interior vertex */
	l52 = (LWLINE *)lwgeom_from_wkt("LINESTRING(1 0, 0 0, -1 1, 0 1, 1 2)", LW_PARSER_CHECK_NONE);
	CU_ASSERT(lwline_crossing_direction(l51, l52) == LINE_MULTICROSS_END_SAME_FIRST_LEFT);
	lwline_free(l52);

	/* Three crossings, two at midpoints, one at vertex */
	l52 = (LWLINE *)lwgeom_from_wkt("LINESTRING(0.5 1, -1 0.5, 1 2, -1 2, -1 3)", LW_PARSER_CHECK_NONE);
	CU_ASSERT(lwline_crossing_direction(l51, l52) == LINE_MULTICROSS_END_LEFT);
	lwline_free(l52);

	/* One mid-point co-linear crossing */
	l52 = (LWLINE *)lwgeom_from_wkt("LINESTRING(1 1, 0 1.5, 0 2.5, -1 3, -1 4)", LW_PARSER_CHECK_NONE);
	CU_ASSERT(lwline_crossing_direction(l51, l52) == LINE_CROSS_LEFT);
	lwline_free(l52);

	/* One on-vertices co-linear crossing */
	l52 = (LWLINE *)lwgeom_from_wkt("LINESTRING(1 1, 0 1, 0 2, -1 4, -1 4)", LW_PARSER_CHECK_NONE);
	CU_ASSERT(lwline_crossing_direction(l51, l52) == LINE_CROSS_LEFT);
	lwline_free(l52);

	/* No crossing, but end on a co-linearity. */
	l52 = (LWLINE *)lwgeom_from_wkt("LINESTRING(1 1, 1 2, 1 3, 0 3, 0 4)", LW_PARSER_CHECK_NONE);
	CU_ASSERT(lwline_crossing_direction(l51, l52) == LINE_NO_CROSS);
	lwline_free(l52);

	lwline_free(l51);
}

static void
test_lwline_crossing_bugs(void)
{
	LWLINE *l1;
	LWLINE *l2;

	l1 = (LWLINE *)lwgeom_from_wkt("LINESTRING(2.99 90.16,71 74,20 140,171 154)", LW_PARSER_CHECK_NONE);
	l2 = (LWLINE *)lwgeom_from_wkt("LINESTRING(25 169,89 114,40 70,86 43)", LW_PARSER_CHECK_NONE);

	CU_ASSERT(lwline_crossing_direction(l1, l2) == LINE_MULTICROSS_END_RIGHT);
	lwline_free(l1);
	lwline_free(l2);
}

/* #5772: crossings at the same position retain encounter order. */
static void
test_lwline_crossing_tie(void)
{
	LWLINE *p = (LWLINE *)lwgeom_from_wkt("LINESTRING(-1 -1,1 1,1 -1,-1 1)", LW_PARSER_CHECK_NONE);
	LWLINE *q = (LWLINE *)lwgeom_from_wkt("LINESTRING(0 -2,0 2)", LW_PARSER_CHECK_NONE);
	CU_ASSERT_EQUAL(lwline_crossing_direction(p, q), LINE_MULTICROSS_END_SAME_FIRST_LEFT);
	lwline_free(p);
	lwline_free(q);
}

static void
test_lwpoint_set_ordinate(void)
{
	POINT4D p;

	p.x = 0.0;
	p.y = 0.0;
	p.z = 0.0;
	p.m = 0.0;

	lwpoint_set_ordinate(&p, 'X', 1.5);
	CU_ASSERT_EQUAL(p.x, 1.5);

	lwpoint_set_ordinate(&p, 'M', 2.5);
	CU_ASSERT_EQUAL(p.m, 2.5);

	lwpoint_set_ordinate(&p, 'Z', 3.5);
	CU_ASSERT_EQUAL(p.z, 3.5);
}

static void
test_lwpoint_get_ordinate(void)
{
	POINT4D p;

	p.x = 10.0;
	p.y = 20.0;
	p.z = 30.0;
	p.m = 40.0;

	CU_ASSERT_EQUAL(lwpoint_get_ordinate(&p, 'X'), 10.0);
	CU_ASSERT_EQUAL(lwpoint_get_ordinate(&p, 'Y'), 20.0);
	CU_ASSERT_EQUAL(lwpoint_get_ordinate(&p, 'Z'), 30.0);
	CU_ASSERT_EQUAL(lwpoint_get_ordinate(&p, 'M'), 40.0);
}

static void
test_point_interpolate(void)
{
	POINT4D p, q, r = {0, 0, 0, 0};
	int rv = 0;

	p.x = 10.0;
	p.y = 20.0;
	p.z = 30.0;
	p.m = 40.0;

	q.x = 20.0;
	q.y = 30.0;
	q.z = 40.0;
	q.m = 50.0;

	rv = point_interpolate(&p, &q, &r, 1, 1, 'Z', 35.0);
	CU_ASSERT_EQUAL(rv, LW_SUCCESS);
	CU_ASSERT_EQUAL(r.x, 15.0);

	rv = point_interpolate(&p, &q, &r, 1, 1, 'M', 41.0);
	CU_ASSERT_EQUAL(rv, LW_SUCCESS);
	CU_ASSERT_EQUAL(r.y, 21.0);

	rv = point_interpolate(&p, &q, &r, 1, 1, 'M', 50.0);
	CU_ASSERT_EQUAL(rv, LW_SUCCESS);
	CU_ASSERT_EQUAL(r.y, 30.0);

	rv = point_interpolate(&p, &q, &r, 1, 1, 'M', 40.0);
	CU_ASSERT_EQUAL(rv, LW_SUCCESS);
	CU_ASSERT_EQUAL(r.y, 20.0);
}

static void
test_lwline_interpolate_points(void)
{
	LWLINE *line =
	    lwgeom_as_lwline(lwgeom_from_wkt("LINESTRING ZM (0 0 3 1, 1 1 2 2, 10 10 4 3)", LW_PARSER_CHECK_NONE));
	LWLINE *line2d = lwgeom_as_lwline(lwgeom_from_wkt("LINESTRING (1 1, 3 7, 9 12)", LW_PARSER_CHECK_NONE));
	LWLINE *empty_line = lwgeom_as_lwline(lwgeom_from_wkt("LINESTRING EMPTY", LW_PARSER_CHECK_NONE));

	POINTARRAY *rpa;
	POINT4D pta;
	POINT4D ptb;
	double eps = 1e-10;

	/* Empty line gives empty point */
	rpa = lwline_interpolate_points(empty_line, 0.5, LW_TRUE);
	ASSERT_UINT_EQUAL(rpa->npoints, 0);
	ptarray_free(rpa);

	/* Get first endpoint when fraction = 0 */
	rpa = lwline_interpolate_points(line, 0, LW_TRUE);
	ASSERT_UINT_EQUAL(rpa->npoints, 1);
	pta = getPoint4d(line->points, 0);
	ptb = getPoint4d(rpa, 0);
	ASSERT_POINT4D_EQUAL(pta, ptb, eps);
	ptarray_free(rpa);

	/* Get last endpoint when fraction = 0 */
	rpa = lwline_interpolate_points(line, 1, LW_TRUE);
	ASSERT_UINT_EQUAL(rpa->npoints, 1);
	pta = getPoint4d(line->points, line->points->npoints - 1);
	ptb = getPoint4d(rpa, 0);
	ASSERT_POINT4D_EQUAL(pta, ptb, eps);
	ptarray_free(rpa);

	/* Interpolate a single point */
	/* First vertex is at 10% */
	rpa = lwline_interpolate_points(line, 0.1, LW_FALSE);
	ASSERT_UINT_EQUAL(rpa->npoints, 1);
	pta = getPoint4d(line->points, 1);
	ptb = getPoint4d(rpa, 0);
	ASSERT_POINT4D_EQUAL(pta, ptb, eps);
	ptarray_free(rpa);

	/* 5% is halfway to first vertex */
	rpa = lwline_interpolate_points(line, 0.05, LW_FALSE);
	ASSERT_UINT_EQUAL(rpa->npoints, 1);
	pta.x = 0.5;
	pta.y = 0.5;
	pta.m = 1.5;
	pta.z = 2.5;
	ptb = getPoint4d(rpa, 0);
	ASSERT_POINT4D_EQUAL(pta, ptb, eps);
	ptarray_free(rpa);

	/* Now repeat points */
	rpa = lwline_interpolate_points(line, 0.4, LW_TRUE);
	ASSERT_UINT_EQUAL(rpa->npoints, 2);
	pta.x = 4;
	pta.y = 4;
	ptb = getPoint4d(rpa, 0);
	ASSERT_POINT2D_EQUAL(pta, ptb, eps);

	pta.x = 8;
	pta.y = 8;
	ptb = getPoint4d(rpa, 1);
	ASSERT_POINT2D_EQUAL(pta, ptb, eps);
	ptarray_free(rpa);

	/* Make sure it works on 2D lines */
	rpa = lwline_interpolate_points(line2d, 0.4, LW_TRUE);
	ASSERT_UINT_EQUAL(rpa->npoints, 2);
	CU_ASSERT_FALSE(ptarray_has_z(rpa));
	CU_ASSERT_FALSE(ptarray_has_m(rpa));
	ptarray_free(rpa);

	LWLINE *stationary =
	    lwgeom_as_lwline(lwgeom_from_wkt("LINESTRING ZM (1 2 3 4, 1 2 5 6)", LW_PARSER_CHECK_NONE));
	const struct {
		char repeat;
		uint32_t count;
	} cases[] = {{LW_FALSE, 1}, {LW_TRUE, 4}};

	pta = getPoint4d(stationary->points, 1);
	for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		rpa = lwline_interpolate_points(stationary, 0.25, cases[i].repeat);
		CU_ASSERT_EQUAL_FATAL(rpa->npoints, cases[i].count);
		for (uint32_t j = 0; j < rpa->npoints; j++)
		{
			ptb = getPoint4d(rpa, j);
			ASSERT_POINT4D_EQUAL(pta, ptb, eps);
		}
		ptarray_free(rpa);
	}
	lwline_free(stationary);

	lwgeom_free(lwline_as_lwgeom(line));
	lwgeom_free(lwline_as_lwgeom(line2d));
	lwgeom_free(lwline_as_lwgeom(empty_line));
}

static void
test_lwline_interpolate_point_3d(void)
{
	LWLINE *line;
	POINT4D point;
	LWPOINT *pt;

	/* Empty line -> Empty point*/
	line = lwline_construct_empty(4326, LW_TRUE, LW_FALSE);
	pt = lwline_interpolate_point_3d(line, 0.5);
	CU_ASSERT(lwpoint_is_empty(pt));
	CU_ASSERT(lwgeom_has_z(lwpoint_as_lwgeom(pt)));
	CU_ASSERT_FALSE(lwgeom_has_m(lwpoint_as_lwgeom(pt)));
	lwpoint_free(pt);
	lwline_free(line);

	line = lwgeom_as_lwline(lwgeom_from_wkt("LINESTRING Z (0 0 0, 1 1 1, 2 2 2)", LW_PARSER_CHECK_NONE));

	/* distance = 0 -> first point */
	pt = lwline_interpolate_point_3d(line, 0);
	CU_ASSERT_TRUE(lwpoint_getPoint4d_p(pt, &point));
	CU_ASSERT_DOUBLE_EQUAL(point.x, 0, 0.0001);
	CU_ASSERT_DOUBLE_EQUAL(point.y, 0, 0.001);
	CU_ASSERT_DOUBLE_EQUAL(point.z, 0, 0.001);
	lwpoint_free(pt);

	/* distance = 1 -> last point */
	pt = lwline_interpolate_point_3d(line, 1);
	CU_ASSERT_TRUE(lwpoint_getPoint4d_p(pt, &point));
	CU_ASSERT_DOUBLE_EQUAL(point.x, 2, 0.0001);
	CU_ASSERT_DOUBLE_EQUAL(point.y, 2, 0.001);
	CU_ASSERT_DOUBLE_EQUAL(point.z, 2, 0.001);
	lwpoint_free(pt);

	/* simple where distance 50% -> second point */
	pt = lwline_interpolate_point_3d(line, 0.5);
	CU_ASSERT_TRUE(lwpoint_getPoint4d_p(pt, &point));
	CU_ASSERT_DOUBLE_EQUAL(point.x, 1, 0.0001);
	CU_ASSERT_DOUBLE_EQUAL(point.y, 1, 0.001);
	CU_ASSERT_DOUBLE_EQUAL(point.z, 1, 0.001);
	lwpoint_free(pt);

	/* simple where distance 80% -> between second and last point */
	pt = lwline_interpolate_point_3d(line, 0.8);
	CU_ASSERT_TRUE(lwpoint_getPoint4d_p(pt, &point));
	CU_ASSERT_DOUBLE_EQUAL(point.x, 1.6, 0.0001);
	CU_ASSERT_DOUBLE_EQUAL(point.y, 1.6, 0.001);
	CU_ASSERT_DOUBLE_EQUAL(point.z, 1.6, 0.001);
	lwpoint_free(pt);

	lwline_free(line);
}

static void
test_lwgeom_interpolate_point_3d(void)
{
	LWGEOM *line;
	LWPOINT *pt;
	double result;

	/* Simple diagonal line in XYZ, point at 3D midpoint */
	line = lwgeom_from_wkt("LINESTRING ZM (0 0 0 0, 10 0 10 20)", LW_PARSER_CHECK_NONE);
	pt = lwgeom_as_lwpoint(lwgeom_from_wkt("POINT Z (5 0 5)", LW_PARSER_CHECK_NONE));
	result = lwgeom_interpolate_point_3d(line, pt);
	CU_ASSERT_DOUBLE_EQUAL(result, 10.0, 1e-10);
	lwpoint_free(pt);

	/* Point offset in Y but same XZ projection: same result */
	pt = lwgeom_as_lwpoint(lwgeom_from_wkt("POINT Z (5 99 5)", LW_PARSER_CHECK_NONE));
	result = lwgeom_interpolate_point_3d(line, pt);
	CU_ASSERT_DOUBLE_EQUAL(result, 10.0, 1e-10);
	lwpoint_free(pt);
	lwgeom_free(line);

	/* Vertical line (zero XY extent): 3D projection works where 2D would not */
	line = lwgeom_from_wkt("LINESTRING ZM (0 0 0 0, 0 0 10 100)", LW_PARSER_CHECK_NONE);
	pt = lwgeom_as_lwpoint(lwgeom_from_wkt("POINT Z (5 5 5)", LW_PARSER_CHECK_NONE));
	result = lwgeom_interpolate_point_3d(line, pt);
	CU_ASSERT_DOUBLE_EQUAL(result, 50.0, 1e-10);
	lwpoint_free(pt);
	lwgeom_free(line);

	/* Point beyond end of line: clamped to end M */
	line = lwgeom_from_wkt("LINESTRING ZM (0 0 0 0, 10 0 0 100)", LW_PARSER_CHECK_NONE);
	pt = lwgeom_as_lwpoint(lwgeom_from_wkt("POINT Z (20 0 0)", LW_PARSER_CHECK_NONE));
	result = lwgeom_interpolate_point_3d(line, pt);
	CU_ASSERT_DOUBLE_EQUAL(result, 100.0, 1e-10);
	lwpoint_free(pt);
	lwgeom_free(line);

	/* Point before start of line: clamped to start M */
	line = lwgeom_from_wkt("LINESTRING ZM (0 0 0 0, 10 0 0 100)", LW_PARSER_CHECK_NONE);
	pt = lwgeom_as_lwpoint(lwgeom_from_wkt("POINT Z (-5 0 0)", LW_PARSER_CHECK_NONE));
	result = lwgeom_interpolate_point_3d(line, pt);
	CU_ASSERT_DOUBLE_EQUAL(result, 0.0, 1e-10);
	lwpoint_free(pt);
	lwgeom_free(line);
}

static void
test_lwline_clip(void)
{
	LWCOLLECTION *c;
	LWGEOM *line = NULL;
	LWGEOM *l51 = NULL;
	char *ewkt;

	/* Vertical line with vertices at y integers */
	l51 = lwgeom_from_wkt("LINESTRING(0 0, 0 1, 0 2, 0 3, 0 4)", LW_PARSER_CHECK_NONE);

	/* Clip in the middle, mid-range. */
	c = lwgeom_clip_to_ordinate_range(l51, 'Y', 1.5, 2.5, 0);
	ewkt = lwgeom_to_ewkt((LWGEOM *)c);
	// printf("c = %s\n", ewkt);
	ASSERT_STRING_EQUAL(ewkt, "MULTILINESTRING((0 1.5,0 2,0 2.5))");
	lwfree(ewkt);
	lwcollection_free(c);

	/* Clip off the top. */
	c = lwgeom_clip_to_ordinate_range(l51, 'Y', 3.5, 5.5, 0);
	ewkt = lwgeom_to_ewkt((LWGEOM *)c);
	// printf("c = %s\n", ewkt);
	ASSERT_STRING_EQUAL(ewkt, "MULTILINESTRING((0 3.5,0 4))");
	lwfree(ewkt);
	lwcollection_free(c);

	/* Clip off the bottom. */
	c = lwgeom_clip_to_ordinate_range(l51, 'Y', -1.5, 2.5, 0);
	ewkt = lwgeom_to_ewkt((LWGEOM *)c);
	// printf("c = %s\n", ewkt);
	ASSERT_STRING_EQUAL(ewkt, "MULTILINESTRING((0 0,0 1,0 2,0 2.5))");
	lwfree(ewkt);
	lwcollection_free(c);

	/* Range holds entire object. */
	c = lwgeom_clip_to_ordinate_range(l51, 'Y', -1.5, 5.5, 0);
	ewkt = lwgeom_to_ewkt((LWGEOM *)c);
	// printf("c = %s\n", ewkt);
	ASSERT_STRING_EQUAL(ewkt, "MULTILINESTRING((0 0,0 1,0 2,0 3,0 4))");
	lwfree(ewkt);
	lwcollection_free(c);

	/* Clip on vertices. */
	c = lwgeom_clip_to_ordinate_range(l51, 'Y', 1.0, 2.0, 0);
	ewkt = lwgeom_to_ewkt((LWGEOM *)c);
	// printf("c = %s\n", ewkt);
	ASSERT_STRING_EQUAL(ewkt, "MULTILINESTRING((0 1,0 2))");
	lwfree(ewkt);
	lwcollection_free(c);

	/* Clip on vertices off the bottom. */
	c = lwgeom_clip_to_ordinate_range(l51, 'Y', -1.0, 2.0, 0);
	ewkt = lwgeom_to_ewkt((LWGEOM *)c);
	// printf("c = %s\n", ewkt);
	ASSERT_STRING_EQUAL(ewkt, "MULTILINESTRING((0 0,0 1,0 2))");
	lwfree(ewkt);
	lwcollection_free(c);

	/* Clip on top. */
	c = lwgeom_clip_to_ordinate_range(l51, 'Y', -1.0, 0.0, 0);
	ewkt = lwgeom_to_ewkt((LWGEOM *)c);
	// printf("c = %s\n", ewkt);
	ASSERT_STRING_EQUAL(ewkt, "GEOMETRYCOLLECTION(POINT(0 0))");
	lwfree(ewkt);
	lwcollection_free(c);

	/* ST_LocateBetweenElevations(ST_GeomFromEWKT('LINESTRING(1 2 3, 4 5 6, 6 6 6, 1 1 1)'), 1, 2)) */
	line = lwgeom_from_wkt("LINESTRING(1 2 3, 4 5 6, 6 6 6, 1 1 1)", LW_PARSER_CHECK_NONE);
	c = lwgeom_clip_to_ordinate_range(line, 'Z', 1.0, 2.0, 0);
	ewkt = lwgeom_to_ewkt((LWGEOM *)c);
	ASSERT_STRING_EQUAL(ewkt, "MULTILINESTRING((2 2 2,1 1 1))");
	lwfree(ewkt);
	lwcollection_free(c);
	lwgeom_free(line);

	/* ST_LocateBetweenElevations('LINESTRING(1 2 3, 4 5 6, 6 6 6, 1 1 1)', 1, 2)) */
	line = lwgeom_from_wkt("LINESTRING(1 2 3, 4 5 6, 6 6 6, 1 1 1)", LW_PARSER_CHECK_NONE);
	c = lwgeom_clip_to_ordinate_range(line, 'Z', 1.0, 2.0, 0);
	ewkt = lwgeom_to_ewkt((LWGEOM *)c);
	// printf("a = %s\n", ewkt);
	ASSERT_STRING_EQUAL(ewkt, "MULTILINESTRING((2 2 2,1 1 1))");
	lwfree(ewkt);
	lwcollection_free(c);
	lwgeom_free(line);

	/* ST_LocateBetweenElevations('LINESTRING(1 2 3, 4 5 6, 6 6 6, 1 1 1)', 1, 1)) */
	line = lwgeom_from_wkt("LINESTRING(1 2 3, 4 5 6, 6 6 6, 1 1 1)", LW_PARSER_CHECK_NONE);
	c = lwgeom_clip_to_ordinate_range(line, 'Z', 1.0, 1.0, 0);
	ewkt = lwgeom_to_ewkt((LWGEOM *)c);
	// printf("b = %s\n", ewkt);
	ASSERT_STRING_EQUAL(ewkt, "GEOMETRYCOLLECTION(POINT(1 1 1))");
	lwfree(ewkt);
	lwcollection_free(c);
	lwgeom_free(line);

	/* ST_LocateBetweenElevations('LINESTRING(1 1 1, 1 2 2)', 1,1) */
	line = lwgeom_from_wkt("LINESTRING(1 1 1, 1 2 2)", LW_PARSER_CHECK_NONE);
	c = lwgeom_clip_to_ordinate_range(line, 'Z', 1.0, 1.0, 0);
	ewkt = lwgeom_to_ewkt((LWGEOM *)c);
	// printf("c = %s\n", ewkt);
	ASSERT_STRING_EQUAL(ewkt, "GEOMETRYCOLLECTION(POINT(1 1 1))");
	lwfree(ewkt);
	lwcollection_free(c);
	lwgeom_free(line);

	lwgeom_free(l51);
}

static void
test_lwpoly_clip(void)
{
	LWCOLLECTION *c;
	LWGEOM *g = NULL;
	char *ewkt;

	g = lwgeom_from_wkt(
	    "POLYGON ((0.51 -0.25, 1.27 -0.14, 1.27 0.25, 0.6 0.3, 0.7 0.7, 1.2 0.7, 0.8 0.5, 1.3 0.4, 1.2 1.2, 0.5 1.2, 0.5 -0.1, 0.3 -0.1, 0.3 1.3, -0.18 1.25, -0.17 -0.25, 0.51 -0.25))",
	    LW_PARSER_CHECK_NONE);
	c = lwgeom_clip_to_ordinate_range(g, 'X', 0.0, 1.0, 0);

	ewkt = lwgeom_to_ewkt((LWGEOM *)c);
	// printf("c = %s\n", ewkt);
	ASSERT_STRING_EQUAL(
	    ewkt,
	    "MULTIPOLYGON(((0.51 -0.25,1 -0.179078947368,1 0.270149253731,0.6 0.3,0.7 0.7,1 0.7,1 0.6,0.8 0.5,1 0.46,1 1.2,0.5 1.2,0.5 -0.1,0.3 -0.1,0.3 1.3,0 1.26875,0 -0.25,0.51 -0.25)))");
	lwfree(ewkt);
	lwcollection_free(c);
	lwgeom_free(g);

	g = lwgeom_from_wkt(
	    "MULTIPOLYGON(((0.51 -0.25,1 -0.179078947368,1 0.270149253731,0.6 0.3,0.7 0.7,1 0.7,1 0.6,0.8 0.5,1 0.46,1 1.2,0.5 1.2,0.5 -0.1,0.3 -0.1,0.3 1.3,0 1.26875,0 -0.25,0.51 -0.25)))",
	    LW_PARSER_CHECK_NONE);
	c = lwgeom_clip_to_ordinate_range(g, 'Y', 0.0, 1.0, 0);

	ewkt = lwgeom_to_ewkt((LWGEOM *)c);
	// printf("c = %s\n", ewkt);
	ASSERT_STRING_EQUAL(
	    ewkt,
	    "MULTIPOLYGON(((1 0,1 0.270149253731,0.6 0.3,0.7 0.7,1 0.7,1 0.6,0.8 0.5,1 0.46,1 1,0.5 1,0.5 0,0.3 0,0.3 1,0 1,0 0,1 0)))");
	lwfree(ewkt);
	lwcollection_free(c);
	lwgeom_free(g);
}

static void
test_lwtriangle_clip(void)
{
	LWCOLLECTION *c;
	LWGEOM *g = NULL;
	char *ewkt;

	g = lwgeom_from_wkt("TRIANGLE((0 0 0, 1 1 1, 3 2 2, 0 0 0))", LW_PARSER_CHECK_NONE);
	c = lwgeom_clip_to_ordinate_range(g, 'Z', -10.0, 4.0, 0);

	ewkt = lwgeom_to_ewkt((LWGEOM *)c);
	// printf("c = %s\n", ewkt);
	ASSERT_STRING_EQUAL(ewkt, "TIN Z (((0 0 0,1 1 1,3 2 2,0 0 0)))");
	lwfree(ewkt);
	lwcollection_free(c);
	lwgeom_free(g);

	g = lwgeom_from_wkt("TRIANGLE((0 0 0, 1 1 1, 3 2 2, 0 0 0))", LW_PARSER_CHECK_NONE);
	c = lwgeom_clip_to_ordinate_range(g, 'Z', 0.0, 1.0, 0);

	ewkt = lwgeom_to_ewkt((LWGEOM *)c);
	// printf("c = %s\n", ewkt);
	ASSERT_STRING_EQUAL(ewkt, "TIN Z (((0 0 0,1 1 1,1.5 1 1,0 0 0)))");
	lwfree(ewkt);
	lwcollection_free(c);
	lwgeom_free(g);

	g = lwgeom_from_wkt("TRIANGLE((0 0 0, 1 1 1, 3 2 3, 0 0 0))", LW_PARSER_CHECK_NONE);
	c = lwgeom_clip_to_ordinate_range(g, 'Z', 1.0, 2.0, 0);

	ewkt = lwgeom_to_ewkt((LWGEOM *)c);
	// printf("c = %s\n", ewkt);
	ASSERT_STRING_EQUAL(
	    ewkt,
	    "TIN Z (((1 1 1,2 1.5 2,2 1.333333333333 2,1 1 1)),((1 1 1,2 1.333333333333 2,1 0.666666666667 1,1 1 1)))");
	lwfree(ewkt);
	lwcollection_free(c);
	lwgeom_free(g);

	g = lwgeom_from_wkt(
	    "TIN Z (((0 0 2,0 1 2,-1 2 2,0 0 2)),((0 1 2,0 0 2,0 1 4,0 1 2)),((-1 2 2,0 1 2,1 1 2,-1 2 2)),((0 0 2,-1 2 2,-1 -1 2,0 0 2)),((0 1 4,0 0 2,0 0 4,0 1 4)),((0 1 2,0 1 4,1 1 4,0 1 2)),((1 1 2,0 1 2,1 1 4,1 1 2)),((-1 2 2,1 1 2,2 2 2,-1 2 2)),((-1 -1 2,-1 2 2,-1 -1 -1,-1 -1 2)),((0 0 2,-1 -1 2,1 0 2,0 0 2)),((0 0 4,0 0 2,1 0 2,0 0 4)),((0 1 4,0 0 4,1 0 4,0 1 4)),((1 1 4,0 1 4,1 0 4,1 1 4)),((1 1 2,1 1 4,1 0 4,1 1 2)),((2 2 2,1 1 2,2 -1 2,2 2 2)),((-1 2 2,2 2 2,-1 2 -1,-1 2 2)),((-1 -1 -1,-1 2 2,-1 2 -1,-1 -1 -1)),((-1 -1 2,-1 -1 -1,2 -1 -1,-1 -1 2)),((1 0 2,-1 -1 2,2 -1 2,1 0 2)),((0 0 4,1 0 2,1 0 4,0 0 4)),((1 1 2,1 0 4,1 0 2,1 1 2)),((2 -1 2,1 1 2,1 0 2,2 -1 2)),((2 2 2,2 -1 2,2 2 -1,2 2 2)),((-1 2 -1,2 2 2,2 2 -1,-1 2 -1)),((-1 -1 -1,-1 2 -1,2 2 -1,-1 -1 -1)),((2 -1 -1,-1 -1 -1,2 2 -1,2 -1 -1)),((-1 -1 2,2 -1 -1,2 -1 2,-1 -1 2)),((2 2 -1,2 -1 2,2 -1 -1,2 2 -1)))",
	    LW_PARSER_CHECK_NONE);
	c = lwgeom_clip_to_ordinate_range(g, 'Z', 0.0, DBL_MAX, 0);

	/* Adjust for Raspberry Pi 64-bit (Debian Buster) */
	gridspec grid = {0};
	grid.xsize = grid.ysize = grid.zsize = grid.msize = 1;
	lwgeom_grid_in_place((LWGEOM *)c, &grid);

	ewkt = lwgeom_to_ewkt((LWGEOM *)c);
	// printf("c = %s\n", ewkt);
	ASSERT_STRING_EQUAL(
	    ewkt,
	    "TIN Z (((0 0 2,0 1 2,-1 2 2,0 0 2)),((0 1 2,0 0 2,0 1 4,0 1 2)),((-1 2 2,0 1 2,1 1 2,-1 2 2)),((0 0 2,-1 2 2,-1 -1 2,0 0 2)),((0 1 4,0 0 2,0 0 4,0 1 4)),((0 1 2,0 1 4,1 1 4,0 1 2)),((1 1 2,0 1 2,1 1 4,1 1 2)),((-1 2 2,1 1 2,2 2 2,-1 2 2)),((-1 -1 2,-1 2 2,-1 0 0,-1 -1 2)),((-1 -1 2,-1 0 0,-1 -1 0,-1 -1 2)),((0 0 2,-1 -1 2,1 0 2,0 0 2)),((0 0 4,0 0 2,1 0 2,0 0 4)),((0 1 4,0 0 4,1 0 4,0 1 4)),((1 1 4,0 1 4,1 0 4,1 1 4)),((1 1 2,1 1 4,1 0 4,1 1 2)),((2 2 2,1 1 2,2 -1 2,2 2 2)),((-1 2 2,2 2 2,0 2 0,-1 2 2)),((-1 2 2,0 2 0,-1 2 0,-1 2 2)),((-1 0 0,-1 2 2,-1 2 0,-1 0 0)),((-1 -1 2,-1 -1 0,1 -1 0,-1 -1 2)),((1 0 2,-1 -1 2,2 -1 2,1 0 2)),((0 0 4,1 0 2,1 0 4,0 0 4)),((1 1 2,1 0 4,1 0 2,1 1 2)),((2 -1 2,1 1 2,1 0 2,2 -1 2)),((2 2 2,2 -1 2,2 1 0,2 2 2)),((2 2 2,2 1 0,2 2 0,2 2 2)),((0 2 0,2 2 2,2 2 0,0 2 0)),((-1 -1 2,1 -1 0,2 -1 0,-1 -1 2)),((-1 -1 2,2 -1 0,2 -1 2,-1 -1 2)),((2 1 0,2 -1 2,2 -1 0,2 1 0)))");
	lwfree(ewkt);
	lwcollection_free(c);
	lwgeom_free(g);
}

static void
test_lwmline_clip(void)
{
	LWCOLLECTION *c;
	char *ewkt;
	LWGEOM *mline = NULL;
	LWGEOM *line = NULL;

	/*
	** Set up the input line. Trivial one-member case.
	*/
	mline = lwgeom_from_wkt("MULTILINESTRING((0 0,0 1,0 2,0 3,0 4))", LW_PARSER_CHECK_NONE);

	/* Clip in the middle, mid-range. */
	c = lwgeom_clip_to_ordinate_range(mline, 'Y', 1.5, 2.5, 0);
	ewkt = lwgeom_to_ewkt((LWGEOM *)c);
	ASSERT_STRING_EQUAL(ewkt, "MULTILINESTRING((0 1.5,0 2,0 2.5))");
	lwfree(ewkt);
	lwcollection_free(c);

	lwgeom_free(mline);

	/*
	** Set up the input line. Two-member case.
	*/
	mline = lwgeom_from_wkt("MULTILINESTRING((1 0,1 1,1 2,1 3,1 4), (0 0,0 1,0 2,0 3,0 4))", LW_PARSER_CHECK_NONE);

	/* Clip off the top. */
	c = lwgeom_clip_to_ordinate_range(mline, 'Y', 3.5, 5.5, 0);
	ewkt = lwgeom_to_ewkt((LWGEOM *)c);
	ASSERT_STRING_EQUAL(ewkt, "MULTILINESTRING((1 3.5,1 4),(0 3.5,0 4))");
	lwfree(ewkt);
	lwcollection_free(c);

	lwgeom_free(mline);

	/*
	** Set up staggered input line to create multi-type output.
	*/
	mline =
	    lwgeom_from_wkt("MULTILINESTRING((1 0,1 -1,1 -2,1 -3,1 -4), (0 0,0 1,0 2,0 3,0 4))", LW_PARSER_CHECK_NONE);

	/* Clip from 0 upwards.. */
	c = lwgeom_clip_to_ordinate_range(mline, 'Y', 0.0, 2.5, 0);
	ewkt = lwgeom_to_ewkt((LWGEOM *)c);
	ASSERT_STRING_EQUAL(ewkt, "GEOMETRYCOLLECTION(POINT(1 0),LINESTRING(0 0,0 1,0 2,0 2.5))");
	lwfree(ewkt);
	lwcollection_free(c);

	lwgeom_free(mline);

	/*
	** Set up input line from MAC
	*/
	line = lwgeom_from_wkt("LINESTRING(0 0 0 0,1 1 1 1,2 2 2 2,3 3 3 3,4 4 4 4,3 3 3 5,2 2 2 6,1 1 1 7,0 0 0 8)",
			       LW_PARSER_CHECK_NONE);

	/* Clip from 3 to 3.5 */
	c = lwgeom_clip_to_ordinate_range(line, 'Z', 3.0, 3.5, 0);
	ewkt = lwgeom_to_ewkt((LWGEOM *)c);
	ASSERT_STRING_EQUAL(ewkt, "MULTILINESTRING((3 3 3 3,3.5 3.5 3.5 3.5),(3.5 3.5 3.5 4.5,3 3 3 5))");
	lwfree(ewkt);
	lwcollection_free(c);

	/* Clip from 2 to 3.5 */
	c = lwgeom_clip_to_ordinate_range(line, 'Z', 2.0, 3.5, 0);
	ewkt = lwgeom_to_ewkt((LWGEOM *)c);
	ASSERT_STRING_EQUAL(ewkt,
			    "MULTILINESTRING((2 2 2 2,3 3 3 3,3.5 3.5 3.5 3.5),(3.5 3.5 3.5 4.5,3 3 3 5,2 2 2 6))");
	lwfree(ewkt);
	lwcollection_free(c);

	/* Clip from 3 to 4 */
	c = lwgeom_clip_to_ordinate_range(line, 'Z', 3.0, 4.0, 0);
	ewkt = lwgeom_to_ewkt((LWGEOM *)c);
	ASSERT_STRING_EQUAL(ewkt, "MULTILINESTRING((3 3 3 3,4 4 4 4,3 3 3 5))");
	lwfree(ewkt);
	lwcollection_free(c);

	/* Clip from 2 to 3 */
	c = lwgeom_clip_to_ordinate_range(line, 'Z', 2.0, 3.0, 0);
	ewkt = lwgeom_to_ewkt((LWGEOM *)c);
	ASSERT_STRING_EQUAL(ewkt, "MULTILINESTRING((2 2 2 2,3 3 3 3),(3 3 3 5,2 2 2 6))");
	lwfree(ewkt);
	lwcollection_free(c);

	lwgeom_free(line);
}

static void
test_lwline_clip_big(void)
{
	POINTARRAY *pa = ptarray_construct(1, 0, 3);
	LWGEOM *line = (LWGEOM *)lwline_construct(SRID_UNKNOWN, NULL, pa);
	LWCOLLECTION *c;
	char *ewkt;
	POINT4D p;

	p.x = 0.0;
	p.y = 0.0;
	p.z = 0.0;
	ptarray_set_point4d(pa, 0, &p);

	p.x = 1.0;
	p.y = 1.0;
	p.z = 1.0;
	ptarray_set_point4d(pa, 1, &p);

	p.x = 2.0;
	p.y = 2.0;
	p.z = 2.0;
	ptarray_set_point4d(pa, 2, &p);

	c = lwgeom_clip_to_ordinate_range(line, 'Z', 0.5, 1.5, 0);
	ewkt = lwgeom_to_ewkt((LWGEOM *)c);
	// printf("c = %s\n", ewkt);
	ASSERT_STRING_EQUAL(ewkt, "MULTILINESTRING((0.5 0.5 0.5,1 1 1,1.5 1.5 1.5))");

	lwfree(ewkt);
	lwcollection_free(c);
	lwgeom_free(line);
}

static void
test_geohash_precision(void)
{
	GBOX bbox;
	GBOX bounds;
	int precision = 0;
	gbox_init(&bbox);
	gbox_init(&bounds);

	bbox.xmin = 23.0;
	bbox.xmax = 23.0;
	bbox.ymin = 25.2;
	bbox.ymax = 25.2;
	precision = lwgeom_geohash_precision(bbox, &bounds);
	// printf("\nprecision %d\n",precision);
	CU_ASSERT_EQUAL(precision, 20);

	bbox.xmin = 23.0;
	bbox.ymin = 23.0;
	bbox.xmax = 23.1;
	bbox.ymax = 23.1;
	precision = lwgeom_geohash_precision(bbox, &bounds);
	// printf("precision %d\n",precision);
	CU_ASSERT_EQUAL(precision, 3);

	bbox.xmin = 23.0;
	bbox.ymin = 23.0;
	bbox.xmax = 23.0001;
	bbox.ymax = 23.0001;
	precision = lwgeom_geohash_precision(bbox, &bounds);
	// printf("precision %d\n",precision);
	CU_ASSERT_EQUAL(precision, 7);

	/* Tiny bbox near south pole: lon-halving loop hits IEEE 754 convergence
	** before straddling the midpoint — old code hung here. */
	bbox.xmin = -72.70493954792298;
	bbox.xmax = -72.70493954792298;
	bbox.ymin = -89.90561212126683;
	bbox.ymax = -89.90561212126681;
	precision = lwgeom_geohash_precision(bbox, &bounds);
	CU_ASSERT(precision >= 0 && precision <= 20);
}

static void
test_geohash_point(void)
{
	lwvarlena_t *geohash;
	char expected_error[128];
	size_t too_large_precision = LW_MAX_ALLOC_SIZE - LWVARHDRSZ + 1;

	geohash = geohash_point(0, 0, 0);
	ASSERT_VARLENA_EQUAL(geohash, "");
	lwfree(geohash);

	geohash = geohash_point(0, 0, 16);
	// printf("\ngeohash %s\n",geohash);
	ASSERT_VARLENA_EQUAL(geohash, "s000000000000000");
	lwfree(geohash);

	geohash = geohash_point(90, 0, 16);
	// printf("\ngeohash %s\n",geohash);
	ASSERT_VARLENA_EQUAL(geohash, "w000000000000000");
	lwfree(geohash);

	geohash = geohash_point(20.012345, -20.012345, 15);
	// printf("\ngeohash %s\n",geohash);
	ASSERT_VARLENA_EQUAL(geohash, "kkqnpkue9ktbpe5");
	lwfree(geohash);

	cu_error_msg_reset();
	geohash = geohash_point(0, 0, (int)too_large_precision);
	CU_ASSERT_PTR_NULL(geohash);
	snprintf(expected_error,
		 sizeof(expected_error),
		 "geohash_point: Geohash precision is too large: %zu (maximum %zu)",
		 too_large_precision,
		 LW_MAX_ALLOC_SIZE - LWVARHDRSZ);
	ASSERT_STRING_EQUAL(cu_error_msg, expected_error);
	cu_error_msg_reset();
}

static void
test_geohash(void)
{
	LWPOINT *lwpoint = NULL;
	LWLINE *lwline = NULL;
	LWMLINE *lwmline = NULL;
	lwvarlena_t *geohash = NULL;
	lwpoint = (LWPOINT *)lwgeom_from_wkt("POINT(23.0 25.2)", LW_PARSER_CHECK_NONE);
	geohash = lwgeom_geohash((LWGEOM *)lwpoint, 0);
	// printf("\ngeohash %s\n",geohash);
	ASSERT_VARLENA_EQUAL(geohash, "ss2r77s0du7p2ewb8hmx");
	lwpoint_free(lwpoint);
	lwfree(geohash);

	lwpoint = (LWPOINT *)lwgeom_from_wkt("POINT(23.0 25.2 2.0)", LW_PARSER_CHECK_NONE);
	geohash = lwgeom_geohash((LWGEOM *)lwpoint, 0);
	// printf("geohash %s\n",geohash);
	ASSERT_VARLENA_EQUAL(geohash, "ss2r77s0du7p2ewb8hmx");
	lwpoint_free(lwpoint);
	lwfree(geohash);

	lwline = (LWLINE *)lwgeom_from_wkt("LINESTRING(23.0 23.0,23.1 23.1)", LW_PARSER_CHECK_NONE);
	geohash = lwgeom_geohash((LWGEOM *)lwline, 0);
	// printf("geohash %s\n",geohash);
	ASSERT_VARLENA_EQUAL(geohash, "ss0");
	lwline_free(lwline);
	lwfree(geohash);

	lwline = (LWLINE *)lwgeom_from_wkt("LINESTRING(23.0 23.0,23.001 23.001)", LW_PARSER_CHECK_NONE);
	geohash = lwgeom_geohash((LWGEOM *)lwline, 0);
	// printf("geohash %s\n",geohash);
	ASSERT_VARLENA_EQUAL(geohash, "ss06g7h");
	lwline_free(lwline);
	lwfree(geohash);

	lwmline = (LWMLINE *)lwgeom_from_wkt("MULTILINESTRING((23.0 23.0,23.1 23.1),(23.0 23.0,23.1 23.1))",
					     LW_PARSER_CHECK_NONE);
	geohash = lwgeom_geohash((LWGEOM *)lwmline, 0);
	// printf("geohash %s\n",geohash);
	ASSERT_VARLENA_EQUAL(geohash, "ss0");
	lwmline_free(lwmline);
	lwfree(geohash);
}

static void
test_isclosed(void)
{
	LWGEOM *geom;

	/* LINESTRING */

	/* Not Closed on 2D */
	geom = lwgeom_from_wkt("LINESTRING(1 2,3 4)", LW_PARSER_CHECK_NONE);
	CU_ASSERT(!lwline_is_closed((LWLINE *)geom));
	lwgeom_free(geom);

	/* Closed on 2D */
	geom = lwgeom_from_wkt("LINESTRING(1 2,3 4,1 2)", LW_PARSER_CHECK_NONE);
	CU_ASSERT(lwline_is_closed((LWLINE *)geom));
	lwgeom_free(geom);

	/* Not closed on 3D */
	geom = lwgeom_from_wkt("LINESTRING(1 2 3,4 5 6)", LW_PARSER_CHECK_NONE);
	CU_ASSERT(!lwline_is_closed((LWLINE *)geom));
	lwgeom_free(geom);

	/* Closed on 3D */
	geom = lwgeom_from_wkt("LINESTRING(1 2 3,4 5 6,1 2 3)", LW_PARSER_CHECK_NONE);
	CU_ASSERT(lwline_is_closed((LWLINE *)geom));
	lwgeom_free(geom);

	/* Closed on 4D, even if M is not the same */
	geom = lwgeom_from_wkt("LINESTRING(1 2 3 4,5 6 7 8,1 2 3 0)", LW_PARSER_CHECK_NONE);
	CU_ASSERT(lwline_is_closed((LWLINE *)geom));
	lwgeom_free(geom);

	/* CIRCULARSTRING */

	/* Not Closed on 2D */
	geom = lwgeom_from_wkt("CIRCULARSTRING(1 2,3 4,5 6)", LW_PARSER_CHECK_NONE);
	CU_ASSERT(!lwcircstring_is_closed((LWCIRCSTRING *)geom));
	lwgeom_free(geom);

	/* Closed on 2D */
	geom = lwgeom_from_wkt("CIRCULARSTRING(1 2,3 4,1 2)", LW_PARSER_CHECK_NONE);
	CU_ASSERT(lwcircstring_is_closed((LWCIRCSTRING *)geom));
	lwgeom_free(geom);

	/* Not closed on 3D */
	geom = lwgeom_from_wkt("CIRCULARSTRING(1 2 3,4 5 6,7 8 9)", LW_PARSER_CHECK_NONE);
	CU_ASSERT(!lwcircstring_is_closed((LWCIRCSTRING *)geom));
	lwgeom_free(geom);

	/* Closed on 3D */
	geom = lwgeom_from_wkt("CIRCULARSTRING(1 2 3,4 5 6,1 2 3)", LW_PARSER_CHECK_NONE);
	CU_ASSERT(lwcircstring_is_closed((LWCIRCSTRING *)geom));
	lwgeom_free(geom);

	/* Closed on 4D, even if M is not the same */
	geom = lwgeom_from_wkt("CIRCULARSTRING(1 2 3 4,5 6 7 8,1 2 3 0)", LW_PARSER_CHECK_NONE);
	CU_ASSERT(lwcircstring_is_closed((LWCIRCSTRING *)geom));
	lwgeom_free(geom);

	/* COMPOUNDCURVE */

	/* Not Closed on 2D */
	geom = lwgeom_from_wkt("COMPOUNDCURVE(CIRCULARSTRING(1 2,3 4,1 2),(1 2,7 8,5 6))", LW_PARSER_CHECK_NONE);
	CU_ASSERT(!lwcompound_is_closed((LWCOMPOUND *)geom));
	lwgeom_free(geom);

	geom = lwgeom_from_wkt("COMPOUNDCURVE((1 2,3 4,1 2),CIRCULARSTRING(1 2,7 8,5 6))", LW_PARSER_CHECK_NONE);
	CU_ASSERT(!lwcompound_is_closed((LWCOMPOUND *)geom));
	lwgeom_free(geom);

	/* Closed on 2D */
	geom = lwgeom_from_wkt("COMPOUNDCURVE(CIRCULARSTRING(1 2,3 4,5 6), (5 6,7 8,1 2))", LW_PARSER_CHECK_NONE);
	CU_ASSERT(lwcompound_is_closed((LWCOMPOUND *)geom));
	lwgeom_free(geom);

	geom = lwgeom_from_wkt("COMPOUNDCURVE((1 2,3 4,5 6),CIRCULARSTRING(5 6,7 8,1 2))", LW_PARSER_CHECK_NONE);
	CU_ASSERT(lwcompound_is_closed((LWCOMPOUND *)geom));
	lwgeom_free(geom);

	/* Not Closed on 3D */
	geom = lwgeom_from_wkt("COMPOUNDCURVE(CIRCULARSTRING(1 2 3,4 5 6,1 2 3),(1 2 3,7 8 9,10 11 12))",
			       LW_PARSER_CHECK_NONE);
	CU_ASSERT(!lwcompound_is_closed((LWCOMPOUND *)geom));
	lwgeom_free(geom);

	geom = lwgeom_from_wkt("COMPOUNDCURVE((1 2 3,4 5 6,1 2 3),CIRCULARSTRING(1 2 3,7 8 9,10 11 12))",
			       LW_PARSER_CHECK_NONE);
	CU_ASSERT(!lwcompound_is_closed((LWCOMPOUND *)geom));
	lwgeom_free(geom);

	/* Closed on 3D */
	geom = lwgeom_from_wkt("COMPOUNDCURVE(CIRCULARSTRING(1 2 3,4 5 6,7 8 9),(7 8 9,10 11 12,1 2 3))",
			       LW_PARSER_CHECK_NONE);
	CU_ASSERT(lwcompound_is_closed((LWCOMPOUND *)geom));
	lwgeom_free(geom);

	geom = lwgeom_from_wkt("COMPOUNDCURVE((1 2 3,4 5 6,7 8 9),CIRCULARSTRING(7 8 9,10 11 12,1 2 3))",
			       LW_PARSER_CHECK_NONE);
	CU_ASSERT(lwcompound_is_closed((LWCOMPOUND *)geom));
	lwgeom_free(geom);

	/* Closed on 4D, even if M is not the same */
	geom = lwgeom_from_wkt(
	    "COMPOUNDCURVE((1 2 3 4,5 6 7 8,9 10 11 12),CIRCULARSTRING(9 10 11 12,13 14 15 16,1 2 3 0))",
	    LW_PARSER_CHECK_NONE);
	CU_ASSERT(lwcompound_is_closed((LWCOMPOUND *)geom));
	lwgeom_free(geom);
}

static void
test_geohash_point_as_int(void)
{
	unsigned int gh;
	POINT2D p;
	unsigned long long rs;

	p.x = 50;
	p.y = 35;
	gh = geohash_point_as_int(&p);
	rs = 3440103613;
	CU_ASSERT_EQUAL(gh, rs);
	p.x = 140;
	p.y = 45;
	gh = geohash_point_as_int(&p);
	rs = 3982480893;
	CU_ASSERT_EQUAL(gh, rs);
	p.x = 140;
	p.y = 55;
	gh = geohash_point_as_int(&p);
	rs = 4166944232;
	CU_ASSERT_EQUAL(gh, rs);
}

static void
test_geohash_bbox(void)
{
	double lat[2], lon[2];

	/* SELECT ST_GeoHash(ST_SetSRID(ST_MakePoint(-126,48),4326)) */
	decode_geohash_bbox("c0w3hf1s70w3hf1s70w3", lat, lon, 100);
	CU_ASSERT_DOUBLE_EQUAL(lat[0], 48, 1e-11);
	CU_ASSERT_DOUBLE_EQUAL(lat[1], 48, 1e-11);
	CU_ASSERT_DOUBLE_EQUAL(lon[0], -126, 1e-11);
	CU_ASSERT_DOUBLE_EQUAL(lon[1], -126, 1e-11);

	cu_error_msg_reset();
	decode_geohash_bbox("@@@@@@", lat, lon, 100);
	ASSERT_STRING_EQUAL(cu_error_msg, "decode_geohash_bbox: Invalid character '@'");
}

static void
test_lwgeom_remove_repeated_points(void)
{
	LWGEOM *g, *gn;
	char *ewkt;
	char *ewkt_exp;
	int modified = LW_FALSE;

	/* Constant-coordinate multipoints exercise the zero-tolerance fast path. */
	const struct {
		const char *wkt;
		int modified;
		uint32_t vertices;
	} multipoints[] = {
	    {"MULTIPOINT(0 0,1 0,2 0,3 0,4 0,5 0,6 0,7 0)", LW_FALSE, 8},
	    {"MULTIPOINT(0 0,1 0,1 0,2 0)", LW_TRUE, 3},
	    {"MULTIPOINT(0 0,0 0,1 1,1 1)", LW_TRUE, 2},
	    {"MULTIPOINT(0 0,0 1,0 1,0 2)", LW_TRUE, 3},
	    {"MULTIPOINT(0 0,0 0,0 0)", LW_TRUE, 1},
	};
	for (uint32_t i = 0; i < sizeof(multipoints) / sizeof(multipoints[0]); i++)
	{
		g = lwgeom_from_wkt(multipoints[i].wkt, LW_PARSER_CHECK_NONE);
		modified = lwgeom_remove_repeated_points_in_place(g, 0);
		ASSERT_INT_EQUAL(modified, multipoints[i].modified);
		ASSERT_UINT_EQUAL(lwgeom_count_vertices(g), multipoints[i].vertices);
		lwgeom_free(g);
	}

	g = lwgeom_from_wkt("LINESTRING(0 0,1 1,1 1,1 1,1.707 1.707)", LW_PARSER_CHECK_NONE);
	modified = lwgeom_remove_repeated_points_in_place(g, 0.001);
	ASSERT_INT_EQUAL(modified, LW_TRUE);
	ewkt = lwgeom_to_ewkt(g);
	ASSERT_STRING_EQUAL(ewkt, "LINESTRING(0 0,1 1,1.707 1.707)");
	lwgeom_free(g);
	lwfree(ewkt);

	g = lwgeom_from_wkt("MULTIPOINT(0 0, 10 0, 10 10, 10 10, 0 10, 0 10, 0 10, 0 0, 0 0, 0 0, 5 5, 0 0, 5 5)",
			    LW_PARSER_CHECK_NONE);
	modified = lwgeom_remove_repeated_points_in_place(g, 1);
	ASSERT_INT_EQUAL(modified, LW_TRUE);
	gn = lwgeom_normalize(g);
	ewkt = lwgeom_to_ewkt(gn);
	ASSERT_STRING_EQUAL(ewkt, "MULTIPOINT(10 10,10 0,5 5,0 10,0 0)");
	lwgeom_free(g);
	lwgeom_free(gn);
	lwfree(ewkt);

	g = lwgeom_from_wkt(
	    "LINESTRING(1612830.15445 4841287.12672,1612830.15824 4841287.12674,1612829.98813 4841274.56198)",
	    LW_PARSER_CHECK_NONE);
	modified = lwgeom_remove_repeated_points_in_place(g, 0.01);
	ASSERT_INT_EQUAL(modified, LW_TRUE);
	ewkt = lwgeom_to_ewkt(g);
	ASSERT_STRING_EQUAL(ewkt, "LINESTRING(1612830.15445 4841287.12672,1612829.98813 4841274.56198)");
	lwgeom_free(g);
	lwfree(ewkt);

	/* remove points */
	g = lwgeom_from_wkt(
	    "MULTIPOINT(0 0,10 0,10 10,10 10,0 10,0 10,0 10,0 0,0 0,0 0,5 5,5 5,5 8,8 8,8 8,8 8,8 5,8 5,5 5,5 5,5 5,5 5,5 5,50 50,50 50,50 50,50 60,50 60,50 60,60 60,60 50,60 50,50 50,55 55,55 58,58 58,58 55,58 55,55 55)",
	    LW_PARSER_CHECK_NONE);
	modified = lwgeom_remove_repeated_points_in_place(g, 1);
	ASSERT_INT_EQUAL(modified, LW_TRUE);
	gn = lwgeom_normalize(g);
	ewkt = lwgeom_to_ewkt(gn);
	lwgeom_free(g);
	lwgeom_free(gn);
	/* build expected and normalize */
	g = lwgeom_from_wkt(
	    "MULTIPOINT(0 0,0 10,5 5,5 8,8 5,8 8,10 0,10 10,50 50,50 60,55 55,55 58,58 55,58 58,60 50,60 60)",
	    LW_PARSER_CHECK_NONE);
	gn = lwgeom_normalize(g);
	ewkt_exp = lwgeom_to_ewkt(gn);
	ASSERT_STRING_EQUAL(ewkt, ewkt_exp);
	lwgeom_free(g);
	lwgeom_free(gn);
	lwfree(ewkt);
	lwfree(ewkt_exp);

	g = lwgeom_from_wkt("POLYGON((0 0, 0 1, 1 1, 1 0, 0 0))", LW_PARSER_CHECK_NONE);
	modified = lwgeom_remove_repeated_points_in_place(g, 10000);
	ASSERT_INT_EQUAL(modified, LW_TRUE);
	ewkt = lwgeom_to_ewkt(g);
	ASSERT_STRING_EQUAL(ewkt, "POLYGON((0 0,1 1,1 0,0 0))");
	lwgeom_free(g);
	lwfree(ewkt);

	// Test the return value (modified or not)
	g = lwgeom_from_wkt("POINT(0 0)", LW_PARSER_CHECK_NONE);
	modified = lwgeom_remove_repeated_points_in_place(g, 10000);
	ASSERT_INT_EQUAL(modified, LW_FALSE);
	lwgeom_free(g);

	g = lwgeom_from_wkt("TRIANGLE((0 0, 5 0, 3 3, 0 0))", LW_PARSER_CHECK_NONE);
	modified = lwgeom_remove_repeated_points_in_place(g, 10000);
	ASSERT_INT_EQUAL(modified, LW_FALSE);
	lwgeom_free(g);

	g = lwgeom_from_wkt("POLYGON((0 0,0 1,1 1,1 0,0 0))", LW_PARSER_CHECK_NONE);
	modified = lwgeom_remove_repeated_points_in_place(g, 0.1);
	ASSERT_INT_EQUAL(modified, LW_FALSE);
	ewkt = lwgeom_to_ewkt(g);
	ASSERT_STRING_EQUAL(ewkt, "POLYGON((0 0,0 1,1 1,1 0,0 0))");
	lwgeom_free(g);
	lwfree(ewkt);

	g = lwgeom_from_wkt("POLYGON((0 0,0 1,1 1,1 0,0 0), (0.4 0.4, 0.4 0.4, 0.4 0.5, 0.5 0.5, 0.5 0.4, 0.4 0.4))",
			    LW_PARSER_CHECK_NONE);
	modified = lwgeom_remove_repeated_points_in_place(g, 0.1);
	ASSERT_INT_EQUAL(modified, LW_TRUE);
	ewkt = lwgeom_to_ewkt(g);
	ASSERT_STRING_EQUAL(ewkt, "POLYGON((0 0,0 1,1 1,1 0,0 0),(0.4 0.4,0.5 0.5,0.5 0.4,0.4 0.4))");
	lwgeom_free(g);
	lwfree(ewkt);

	g = lwgeom_from_wkt("GEOMETRYCOLLECTION(POINT(2 0),POLYGON((0 0,1 0,1 1,0 1,0 0)))", LW_PARSER_CHECK_NONE);
	modified = lwgeom_remove_repeated_points_in_place(g, 0.1);
	ASSERT_INT_EQUAL(modified, LW_FALSE);
	ewkt = lwgeom_to_ewkt(g);
	ASSERT_STRING_EQUAL(ewkt, "GEOMETRYCOLLECTION(POINT(2 0),POLYGON((0 0,1 0,1 1,0 1,0 0)))");
	lwgeom_free(g);
	lwfree(ewkt);

	g = lwgeom_from_wkt("GEOMETRYCOLLECTION(POINT(2 0),POLYGON((0 0, 0 1, 1 1, 1 0, 0 0)))", LW_PARSER_CHECK_NONE);
	modified = lwgeom_remove_repeated_points_in_place(g, 10000);
	ASSERT_INT_EQUAL(modified, LW_TRUE);
	ewkt = lwgeom_to_ewkt(g);
	ASSERT_STRING_EQUAL(ewkt, "GEOMETRYCOLLECTION(POINT(2 0),POLYGON((0 0,1 1,1 0,0 0)))");
	lwgeom_free(g);
	lwfree(ewkt);

	g = lwgeom_from_wkt("GEOMETRYCOLLECTION(POLYGON((0 0, 0 1, 1 1, 1 0, 0 0)),POINT(2 0))", LW_PARSER_CHECK_NONE);
	modified = lwgeom_remove_repeated_points_in_place(g, 10000);
	ASSERT_INT_EQUAL(modified, LW_TRUE);
	ewkt = lwgeom_to_ewkt(g);
	ASSERT_STRING_EQUAL(ewkt, "GEOMETRYCOLLECTION(POLYGON((0 0,1 1,1 0,0 0)),POINT(2 0))");
	lwgeom_free(g);
	lwfree(ewkt);
}

static void
test_lwgeom_simplify(void)
{
	LWGEOM *l;
	LWGEOM *g;
	char *ewkt;

	/* Simplify but only so far... */
	g = lwgeom_from_wkt("LINESTRING(0 0, 1 0, 1 1, 0 1, 0 0)", LW_PARSER_CHECK_NONE);
	l = lwgeom_simplify(g, 10, LW_TRUE);
	ewkt = lwgeom_to_ewkt(l);
	ASSERT_STRING_EQUAL(ewkt, "LINESTRING(0 0,0 0)");
	lwgeom_free(g);
	lwgeom_free(l);
	lwfree(ewkt);

	/* Simplify but only so far... */
	g = lwgeom_from_wkt("POLYGON((0 0, 1 0, 1 1, 0 1, 0 0))", LW_PARSER_CHECK_NONE);
	l = lwgeom_simplify(g, 10, LW_TRUE);
	ewkt = lwgeom_to_ewkt(l);
	ASSERT_STRING_EQUAL(ewkt, "POLYGON((0 0,1 0,1 1,0 0))");
	lwgeom_free(g);
	lwgeom_free(l);
	lwfree(ewkt);

	/* Simplify and collapse */
	g = lwgeom_from_wkt("LINESTRING(0 0, 1 0, 1 1, 0 1, 0 0)", LW_PARSER_CHECK_NONE);
	l = lwgeom_simplify(g, 10, LW_FALSE);
	CU_ASSERT_EQUAL(l, NULL);
	lwgeom_free(g);
	lwgeom_free(l);

	/* Simplify and collapse */
	g = lwgeom_from_wkt("POLYGON((0 0, 1 0, 1 1, 0 1, 0 0))", LW_PARSER_CHECK_NONE);
	l = lwgeom_simplify(g, 10, LW_FALSE);
	CU_ASSERT_EQUAL(l, NULL);
	lwgeom_free(g);
	lwgeom_free(l);

	/* Not simplifiable */
	g = lwgeom_from_wkt("LINESTRING(0 0, 50 1.00001, 100 0)", LW_PARSER_CHECK_NONE);
	l = lwgeom_simplify(g, 1.0, LW_FALSE);
	ewkt = lwgeom_to_ewkt(l);
	ASSERT_STRING_EQUAL(ewkt, "LINESTRING(0 0,50 1.00001,100 0)");
	lwgeom_free(g);
	lwgeom_free(l);
	lwfree(ewkt);

	/* Simplifiable */
	g = lwgeom_from_wkt("LINESTRING(0 0,50 0.99999,100 0)", LW_PARSER_CHECK_NONE);
	l = lwgeom_simplify(g, 1.0, LW_FALSE);
	ewkt = lwgeom_to_ewkt(l);
	ASSERT_STRING_EQUAL(ewkt, "LINESTRING(0 0,100 0)");
	lwgeom_free(g);
	lwgeom_free(l);
	lwfree(ewkt);

	/* POLYGON with multiple inner rings*/
	g = lwgeom_from_wkt(
	    "POLYGON("
	    "(0 0, 100 0, 100 100, 0 100, 0 0),"
	    "(1 1, 1 5, 5 5, 5 1, 1 1),"
	    "(20 20, 20 40, 40 40, 40 20, 20 20)"
	    ")",
	    LW_PARSER_CHECK_NONE);
	l = lwgeom_simplify(g, 10, LW_FALSE);
	ewkt = lwgeom_to_ewkt(l);
	ASSERT_STRING_EQUAL(ewkt, "POLYGON((0 0,100 0,100 100,0 100,0 0),(20 20,20 40,40 40,40 20,20 20))");
	lwgeom_free(g);
	lwgeom_free(l);
	lwfree(ewkt);

	/* Reorder inner rings: Same result */
	g = lwgeom_from_wkt(
	    "POLYGON("
	    "(0 0, 100 0, 100 100, 0 100, 0 0),"
	    "(20 20, 20 40, 40 40, 40 20, 20 20),"
	    "(1 1, 1 5, 5 5, 5 1, 1 1)"
	    ")",
	    LW_PARSER_CHECK_NONE);
	l = lwgeom_simplify(g, 10, LW_FALSE);
	ewkt = lwgeom_to_ewkt(l);
	ASSERT_STRING_EQUAL(ewkt, "POLYGON((0 0,100 0,100 100,0 100,0 0),(20 20,20 40,40 40,40 20,20 20))");
	lwgeom_free(g);
	lwgeom_free(l);
	lwfree(ewkt);

	g = lwgeom_from_wkt(
	    "POLYGON("
	    "(0 0, 100 0, 100 100, 0 100, 0 0),"
	    "(20 20, 20 40, 40 40, 40 20, 20 20),"
	    "(1 1, 1 5, 5 5, 5 1, 1 1)"
	    ")",
	    LW_PARSER_CHECK_NONE);
	l = lwgeom_simplify(g, 100, LW_FALSE);
	CU_ASSERT_EQUAL(l, NULL);
	lwgeom_free(g);
	lwgeom_free(l);
}

static void
do_median_dims_check(char *wkt, int expected_dims)
{
	LWGEOM *g = lwgeom_from_wkt(wkt, LW_PARSER_CHECK_NONE);
	LWPOINT *result = lwgeom_median(g, 1e-8, 100, LW_FALSE);

	CU_ASSERT_EQUAL(expected_dims, lwgeom_ndims((LWGEOM *)result));

	lwgeom_free(g);
	lwpoint_free(result);
}

static void
test_median_handles_3d_correctly(void)
{
	do_median_dims_check("MULTIPOINT ((1 3), (4 7), (2 9), (0 4), (2 2))", 2);
	do_median_dims_check("MULTIPOINT Z ((1 3 4), (4 7 8), (2 9 1), (0 4 4), (2 2 3))", 3);
	do_median_dims_check("MULTIPOINT M ((1 3 4), (4 7 8), (2 9 1), (0 4 4), (2 2 3))", 2);
	do_median_dims_check("MULTIPOINT ZM ((1 3 4 5), (4 7 8 6), (2 9 1 7), (0 4 4 8), (2 2 3 9))", 3);
}

static double
test_weighted_distance(const POINT4D *curr, const POINT4D *points, uint32_t npoints)
{
	double distance = 0.0;
	uint32_t i;
	for (i = 0; i < npoints; i++)
	{
		distance += distance3d_pt_pt((POINT3D *)curr, (POINT3D *)&points[i]) * points[i].m;
	}

	return distance;
}

static void
do_median_test(char *input, char *expected, int fail_if_not_converged, int iter_count)
{
	cu_error_msg_reset();
	LWGEOM *g = lwgeom_from_wkt(input, LW_PARSER_CHECK_NONE);
	LWPOINT *expected_result = NULL;
	POINT4D actual_pt = {0};
	POINT4D expected_pt = {0};
	const double tolerance = FP_TOLERANCE / 10.0;

	LWPOINT *result = lwgeom_median(g, tolerance, iter_count, fail_if_not_converged);
	int passed = LW_FALSE;

	if (expected != NULL)
	{
		expected_result = lwgeom_as_lwpoint(lwgeom_from_wkt(expected, LW_PARSER_CHECK_NONE));
		if (!lwgeom_is_empty((LWGEOM *)expected_result))
			CU_ASSERT_TRUE(lwpoint_getPoint4d_p(expected_result, &expected_pt));
	}
	if (result != NULL && !lwgeom_is_empty((LWGEOM *)result))
	{
		CU_ASSERT_TRUE(lwpoint_getPoint4d_p(result, &actual_pt));
	}

	if (result != NULL && expected != NULL) /* got something, expecting something */
	{
		passed = LW_TRUE;
		passed = passed && lwgeom_is_empty((LWGEOM *)expected_result) == lwgeom_is_empty((LWGEOM *)result);
		passed = passed && (lwgeom_has_z((LWGEOM *)expected_result) == lwgeom_has_z((LWGEOM *)result));

		if (passed && !lwgeom_is_empty((LWGEOM *)result))
		{
			if (g->type == POINTTYPE)
			{
				passed &= fabs(actual_pt.x - expected_pt.x) < tolerance;
				passed &= fabs(actual_pt.y - expected_pt.y) < tolerance;
				passed &= (!lwgeom_has_z((LWGEOM *)expected_result) ||
					   fabs(actual_pt.z - expected_pt.z) < tolerance);
				passed &= (!lwgeom_has_m((LWGEOM *)expected_result) ||
					   fabs(actual_pt.m - expected_pt.m) < tolerance);
			}
			else
			{
				/* Check that the difference between the obtained geometric
				median and the expected point is within tolerance */
				uint32_t npoints = 1;
				int input_empty = LW_TRUE;
				POINT4D *points =
				    lwmpoint_extract_points_4d(lwgeom_as_lwmpoint(g), &npoints, &input_empty);
				double distance_expected = test_weighted_distance(&expected_pt, points, npoints);
				double distance_result = test_weighted_distance(&actual_pt, points, npoints);

				passed = distance_result <= (1.0 + tolerance) * distance_expected;
				if (!passed)
				{
					printf("Diff: Got %.10f Expected %.10f\n", distance_result, distance_expected);
				}
				lwfree(points);
			}
		}

		if (!passed)
		{
			printf("median_test input %s (parsed %s) expected %s got %s\n",
			       input,
			       lwgeom_to_ewkt(g),
			       lwgeom_to_ewkt((LWGEOM *)expected_result),
			       lwgeom_to_ewkt((LWGEOM *)result));
		}
	}
	else if (result == NULL && expected == NULL) /* got nothing, expecting nothing */
	{
		passed = LW_TRUE;
	}
	else if (result != NULL && expected == NULL) /* got something, expecting nothing */
	{
		passed = LW_FALSE;
		printf("median_test input %s (parsed %s) expected NULL got %s\n",
		       input,
		       lwgeom_to_ewkt(g),
		       lwgeom_to_ewkt((LWGEOM *)result));
	}
	else if (result == NULL && expected != NULL) /* got nothing, expecting something */
	{
		passed = LW_FALSE;
		printf("%s", cu_error_msg);
		printf("median_test input %s (parsed %s) expected %s got NULL\n",
		       input,
		       lwgeom_to_ewkt(g),
		       lwgeom_to_ewkt((LWGEOM *)expected_result));
	}

	CU_ASSERT_TRUE(passed);

	lwgeom_free(g);
	lwpoint_free(expected_result);
	lwpoint_free(result);
}

static void
test_centroid_3d(void)
{
	/* The two equal-length segments have midpoints (0,0,2) and (2,0,4).
	 * Repeating the first vertex must not give it extra weight. */
	LWGEOM *line = lwgeom_from_wkt("LINESTRING Z(0 0 0,0 0 0,0 0 4,4 0 4)", LW_PARSER_CHECK_NONE);
	LWPOINT *center = lwgeom_centroid_3d(line);
	CU_ASSERT_PTR_NOT_NULL_FATAL(center);
	CU_ASSERT_DOUBLE_EQUAL(lwpoint_get_x(center), 1, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(lwpoint_get_y(center), 0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(lwpoint_get_z(center), 3, 1e-12);
	lwpoint_free(center);

	/* An interrupted computation must not yield a partial centroid. */
	lwgeom_request_interrupt();
	center = lwgeom_centroid_3d(line);
	lwgeom_cancel_interrupt();
	CU_ASSERT_PTR_NULL(center);
	lwpoint_free(center);
	lwgeom_free(line);
}

static void
test_median_robustness(void)
{
	/* A simple implementation of Weiszfeld's algorithm will fail if the median is equal
	 * to any one of the inputs, during any iteration of the algorithm.
	 *
	 * Because the algorithm uses the centroid as a starting point, this situation will
	 * occur in the test case below.
	 */
	do_median_test("MULTIPOINT ((0 -1), (0 0), (0 1))", "POINT (0 0)", LW_TRUE, 1000);

	/* Same as above but 3D, and shifter */
	do_median_test("MULTIPOINT ((1 -1 3), (1 0 2), (2 1 1))", "POINT (1 0 2)", LW_TRUE, 1000);

	/* Starting point is duplicated */
	do_median_test("MULTIPOINT ((0 -1), (0 0), (0 0), (0 1))", "POINT (0 0)", LW_TRUE, 1000);

	/* Cube */
	do_median_test(
	    "MULTIPOINT ((10 10 10), (10 20 10), (20 10 10), (20 20 10), (10 10 20), (10 20 20), (20 10 20), (20 20 20))",
	    "POINT (15 15 15)",
	    LW_TRUE,
	    1000);

	/* Some edge cases */
	do_median_test("POINT (7 6)", "POINT (7 6)", LW_TRUE, 1000);
	do_median_test("POINT (7 6 2)", "POINT (7 6 2)", LW_TRUE, 1000);
	do_median_test("MULTIPOINT ((7 6 2), EMPTY)", "POINT (7 6 2)", LW_TRUE, 1000);

	/* Empty input */
	do_median_test("MULTIPOINT EMPTY", "POINT EMPTY", LW_FALSE, 1000);
	do_median_test("MULTIPOINT (EMPTY)", "POINT EMPTY", LW_FALSE, 1000);
	do_median_test("MULTIPOINT EMPTY", "POINT EMPTY", LW_TRUE, 1000);
	do_median_test("MULTIPOINT (EMPTY)", "POINT EMPTY", LW_TRUE, 1000);
	do_median_test("MULTIPOINT ZM (1 -1 3 1, 1 0 2 7, 2 1 1 1, EMPTY)", "POINT (1 0 2)", LW_TRUE, 1000);

	/* Weighted input */
	do_median_test("MULTIPOINT ZM (1 -1 3 1, 1 0 2 7, 2 1 1 1)", "POINT (1 0 2)", LW_TRUE, 1000);
	do_median_test("MULTIPOINT ZM (-1 1 -3 1, -1 0 -2 7, -2 -1 -1 1)", "POINT (-1 0 -2)", LW_TRUE, 1000);
	do_median_test(
	    "MULTIPOINT ZM (-1 1 -3 1, -1 0 -2 7, -2 -1 -1 0.5, -2 -1 -1 0.5)", "POINT (-1 0 -2)", LW_TRUE, 1000);

	/* Point that is replaced by two half-weighted */
	do_median_test(
	    "MULTIPOINT ZM ((0 -1 0 1), (0 0 0 1), (0 1 0 0.5), (0 1 0 0.5))", "POINT (0 0 0)", LW_TRUE, 1000);
	/* Point is doubled and then erased by negative weight */
	do_median_test("MULTIPOINT ZM ((1 -1 3 1), (1 0 2 7), (2 1 1 2), (2 1 1 -1))", NULL, LW_TRUE, 1000);
	do_median_test("MULTIPOINT ZM ((1 -1 3 1), (1 0 2 7), (2 1 1 2), (2 1 1 -1))", NULL, LW_FALSE, 1000);
	/* Weightless input won't converge */
	do_median_test("MULTIPOINT ZM ((0 -1 0 0), (0 0 0 0), (0 0 0 0), (0 1 0 0))", NULL, LW_FALSE, 1000);
	do_median_test("MULTIPOINT ZM ((0 -1 0 0), (0 0 0 0), (0 0 0 0), (0 1 0 0))", NULL, LW_TRUE, 1000);
	/* Negative weight won't converge */
	do_median_test("MULTIPOINT ZM ((0 -1 0 -1), (0 0 0 -1), (0 1 0 -1))", NULL, LW_FALSE, 1000);
	do_median_test("MULTIPOINT ZM ((0 -1 0 -1), (0 0 0 -1), (0 1 0 -1))", NULL, LW_TRUE, 1000);

	/* Bind convergence too tightly */
	do_median_test("MULTIPOINT ((0 0), (1 1), (0 1), (2 2))", "POINT(0.75 1.0)", LW_FALSE, 0);
	do_median_test("MULTIPOINT ((0 0), (1 1), (0 1), (2 2))", NULL, LW_TRUE, 1);
	/* Unsupported geometry type */
	do_median_test("POLYGON((1 0,0 1,1 2,2 1,1 0))", NULL, LW_TRUE, 1000);
	do_median_test("POLYGON((1 0,0 1,1 2,2 1,1 0))", NULL, LW_FALSE, 1000);

	/* An interrupt must not return the unrefined initial centroid. */
	{
		LWGEOM *geom = lwgeom_from_wkt("MULTIPOINT((0 0),(10 0))", LW_PARSER_CHECK_NONE);
		lwgeom_request_interrupt();
		LWPOINT *result = lwgeom_median(geom, 1e-8, 100, LW_FALSE);
		lwgeom_cancel_interrupt();
		CU_ASSERT_PTR_NULL(result);
		lwpoint_free(result);
		lwgeom_free(geom);
	}

	/* Median point is included */
	do_median_test(
	    "MULTIPOINT ZM ("
	    "(1480 0 200 100),"
	    "(620 0  200 100),"
	    "(1000 0 -200 100),"
	    "(1000 0 -590 100),"
	    "(1025 0  65 100),"
	    "(1025 0 -65 100)"
	    ")",
	    "POINT (1025 0 -65)",
	    LW_TRUE,
	    10000);

#if 0
	/* Leads to invalid result (0 0 0) with 80bit (fmulp + faddp) precision. ok with 64 bit float ops */
	do_median_test("MULTIPOINT ZM ("
		"(0 0 20000 0.5),"
		"(0 0 59000 0.5),"
		"(0 -3000 -3472.22222222222262644208967685699462890625 1),"
		"(0  3000  3472.22222222222262644208967685699462890625 1),"
		"(0 0 -1644.736842105263121993630193173885345458984375 1),"
		"(0 0  1644.736842105263121993630193173885345458984375 1),"
		"(0  48000 -20000 1.3),"
		"(0 -48000 -20000 1.3)"
		")",
	"POINT (0 0 0)", LW_TRUE, 10000);
#endif

#if 0
	/* Leads to invalid result (0 0 0) with 64bit (vfmadd231sd) precision. Ok with 80 bit float ops */
	do_median_test("MULTIPOINT ZM ("
		"(0 0 20000 0.5),"
		"(0 0 59000 0.5),"
		"(0 -3000 -3472.22222222222262644208967685699462890625 1),"
		"(0  3000  3472.22222222222262644208967685699462890625 1),"
		"(0 -0.00000000000028047739569477638384522295466033823196 -1644.736842105263121993630193173885345458984375 1),"
		"(0  0.00000000000028047739569477638384522295466033823196  1644.736842105263121993630193173885345458984375 1),"
		"(0  48000 -20000 1.3),"
		"(0 -48000 -20000 1.3)"
		")",
	"POINT (0 0 0)", LW_TRUE, 10000);
#endif
}

static void
test_point_density(void)
{
	LWGEOM *geom;
	LWMPOINT *mpt;
	LWMPOINT *mpt2;
	LWPOINT *pt;
	LWPOINT *pt2;
	int eq, i;
	// char *ewkt;

	/* POLYGON */
	geom = lwgeom_from_wkt("POLYGON((0 0,1 0,1 1,0 1,0 0))", LW_PARSER_CHECK_NONE);
	mpt = lwgeom_to_points(geom, 100, 0); /* Set a zero seed to base it on Unix time and process ID */
	CU_ASSERT_EQUAL(mpt->ngeoms, 100);

	/* Run a second time with a zero seed to get a different multipoint sequence */
	mpt2 = lwgeom_to_points(geom, 100, 0);
	eq = 0;
	for (i = 0; i < 100; i++)
	{
		pt = (LWPOINT *)mpt->geoms[i];
		pt2 = (LWPOINT *)mpt2->geoms[i];
		if (lwpoint_get_x(pt) == lwpoint_get_x(pt2) && lwpoint_get_y(pt) == lwpoint_get_y(pt2))
			eq++;
	}
	CU_ASSERT_EQUAL(eq, 0);
	lwmpoint_free(mpt);
	lwmpoint_free(mpt2);
	pt = NULL;
	pt2 = NULL;

	/* Set seed to get a deterministic sequence */
	mpt = lwgeom_to_points(geom, 1000, 12345);

	/* Check to find a different multipoint sequence with different seed */
	mpt2 = lwgeom_to_points(geom, 1000, 54321);
	eq = 0;
	for (i = 0; i < 1000; i++)
	{
		pt = (LWPOINT *)mpt->geoms[i];
		pt2 = (LWPOINT *)mpt2->geoms[i];
		if (lwpoint_get_x(pt) == lwpoint_get_x(pt2) && lwpoint_get_y(pt) == lwpoint_get_y(pt2))
			eq++;
	}
	CU_ASSERT_EQUAL(eq, 0);
	lwmpoint_free(mpt2);
	pt = NULL;
	pt2 = NULL;

	/* Check to find an identical multipoint sequence with same seed */
	mpt2 = lwgeom_to_points(geom, 1000, 12345);
	eq = 0;
	for (i = 0; i < 1000; i++)
	{
		pt = (LWPOINT *)mpt->geoms[i];
		pt2 = (LWPOINT *)mpt2->geoms[i];
		if (lwpoint_get_x(pt) == lwpoint_get_x(pt2) && lwpoint_get_y(pt) == lwpoint_get_y(pt2))
			eq++;
	}
	CU_ASSERT_EQUAL(eq, 1000);
	lwmpoint_free(mpt2);
	pt = NULL;
	pt2 = NULL;

	/* Check if the 1000th point is the expected value.
	 * Note that if the RNG is not portable, this test may fail. */
	pt = (LWPOINT *)mpt->geoms[999];
	// char* ewkt = lwgeom_to_ewkt((LWGEOM*)pt);
	// printf("%s\n", ewkt);
	// lwfree(ewkt);
	CU_ASSERT_DOUBLE_EQUAL(lwpoint_get_x(pt), 0.363667838758, 1e-11);
	CU_ASSERT_DOUBLE_EQUAL(lwpoint_get_y(pt), 0.782781131175, 1e-11);
	lwmpoint_free(mpt);
	pt = NULL;

	mpt = lwgeom_to_points(geom, 0, 0);
	CU_ASSERT_EQUAL(mpt, NULL);
	lwmpoint_free(mpt);

	lwgeom_free(geom);

	/* MULTIPOLYGON */
	geom = lwgeom_from_wkt("MULTIPOLYGON(((10 0,0 10,10 20,20 10,10 0)),((0 0,5 0,5 5,0 5,0 0)))",
			       LW_PARSER_CHECK_NONE);

	mpt = lwgeom_to_points(geom, 1000, 0);
	CU_ASSERT_EQUAL(mpt->ngeoms, 1000);
	lwmpoint_free(mpt);

	mpt = lwgeom_to_points(geom, 1, 0);
	CU_ASSERT_EQUAL(mpt->ngeoms, 1);
	lwmpoint_free(mpt);

	lwgeom_free(geom);
}

static void
test_lwpoly_construct_circle(void)
{
	LWPOLY *p;
	const GBOX *g;
	const int32_t srid = 4326;
	const uint32_t segments_per_quad = 17;
	const int x = 10;
	const int y = 20;
	const int r = 5;

	/* With normal arguments you should get something circle-y */
	p = lwpoly_construct_circle(srid, x, y, r, segments_per_quad, LW_TRUE);

	ASSERT_UINT_EQUAL(lwgeom_count_vertices(lwpoly_as_lwgeom(p)), segments_per_quad * 4 + 1);
	ASSERT_INT_EQUAL(lwgeom_get_srid(lwpoly_as_lwgeom(p)), srid);
	CU_ASSERT_TRUE(ptarray_is_closed_2d(p->rings[0]));

	g = lwgeom_get_bbox(lwpoly_as_lwgeom(p));
	CU_ASSERT_DOUBLE_EQUAL(g->xmin, x - r, 0.1);
	CU_ASSERT_DOUBLE_EQUAL(g->xmax, x + r, 0.1);
	CU_ASSERT_DOUBLE_EQUAL(g->ymin, y - r, 0.1);
	CU_ASSERT_DOUBLE_EQUAL(g->ymax, y + r, 0.1);

	CU_ASSERT_DOUBLE_EQUAL(lwgeom_area(lwpoly_as_lwgeom(p)), M_PI * 5 * 5, 0.1);

	lwpoly_free(p);

	/* No segments? No circle. */
	p = lwpoly_construct_circle(srid, x, y, r, 0, LW_TRUE);
	CU_ASSERT_TRUE(p == NULL);

	/* Negative radius? No circle. */
	p = lwpoly_construct_circle(srid, x, y, -1e-3, segments_per_quad, LW_TRUE);
	CU_ASSERT_TRUE(p == NULL);

	/* Zero radius? Invalid circle */
	p = lwpoly_construct_circle(srid, x, y, 0, segments_per_quad, LW_TRUE);
	CU_ASSERT_TRUE(p != NULL);
	lwpoly_free(p);
}

static void
test_lwcurvepoly_force_clockwise_full_circle(void)
{
	LWGEOM *geom =
	    lwgeom_from_wkt("CURVEPOLYGON(CIRCULARSTRING ZM (0 0 1 10,2 0 3 20,0 0 1 10))", LW_PARSER_CHECK_NONE);
	CU_ASSERT_EQUAL(lwgeom_count_vertices(geom), 3);
	CU_ASSERT(lwgeom_has_orientation(geom, LW_COUNTERCLOCKWISE));
	CU_ASSERT(lwgeom_has_orientation(geom, LW_CLOCKWISE));

	lwgeom_force_clockwise(geom);
	CU_ASSERT(lwgeom_count_vertices(geom) == 3);
	CU_ASSERT(lwgeom_has_orientation(geom, LW_CLOCKWISE));
	CU_ASSERT(lwgeom_has_orientation(geom, LW_COUNTERCLOCKWISE));

	lwgeom_force_counterclockwise(geom);
	CU_ASSERT(lwgeom_count_vertices(geom) == 3);
	CU_ASSERT(lwgeom_has_orientation(geom, LW_CLOCKWISE));
	CU_ASSERT(lwgeom_has_orientation(geom, LW_COUNTERCLOCKWISE));
	lwgeom_free(geom);
}

static void
test_lwcurvepoly_ring_orientation(void)
{
	const char *linear[] = {"CURVEPOLYGON((0 0,1 3,2 2,0 0))",
				"CURVEPOLYGON(COMPOUNDCURVE((0 0,1 3),(1 3,2 2,0 0)))"};
	const char *nonfinite[] = {"CURVEPOLYGON((0 0,1 NaN,2 2,0 0))",
				   "CURVEPOLYGON(COMPOUNDCURVE((0 0,1 3),(1 3,2 1e700,0 0)))",
				   "CURVEPOLYGON(CIRCULARSTRING(0 0,1 NaN,0 0))"};
	const double a = ldexp(1.0, -538);
	const POINT4D factor = {a, a, 1.0, 1.0};

	for (size_t i = 0; i < sizeof(linear) / sizeof(linear[0]); i++)
	{
		LWGEOM *geom = lwgeom_from_wkt(linear[i], LW_PARSER_CHECK_ALL);
		CU_ASSERT_PTR_NOT_NULL_FATAL(geom);
		const LWGEOM *ring = lwgeom_as_lwcurvepoly(geom)->rings[0];
		lwgeom_scale(geom, &factor);

		/* The exact area is halfway between zero and the smallest subnormal. */
		CU_ASSERT_EQUAL(lwcurve_ring_area_linear(ring), 0.0);
		CU_ASSERT_TRUE(lwgeom_has_orientation(geom, LW_CLOCKWISE));
		CU_ASSERT_FALSE(lwgeom_has_orientation(geom, LW_COUNTERCLOCKWISE));

		lwgeom_force_counterclockwise(geom);
		CU_ASSERT_EQUAL(lwcurve_ring_area_linear(ring), 0.0);
		CU_ASSERT_TRUE(lwgeom_has_orientation(geom, LW_COUNTERCLOCKWISE));
		CU_ASSERT_FALSE(lwgeom_has_orientation(geom, LW_CLOCKWISE));

		lwgeom_force_clockwise(geom);
		CU_ASSERT_TRUE(lwgeom_has_orientation(geom, LW_CLOCKWISE));
		lwgeom_free(geom);
	}

	for (size_t i = 0; i < sizeof(nonfinite) / sizeof(nonfinite[0]); i++)
	{
		LWGEOM *geom = lwgeom_from_wkt(nonfinite[i], LW_PARSER_CHECK_ALL);
		CU_ASSERT_PTR_NOT_NULL_FATAL(geom);
		CU_ASSERT_FALSE(lwgeom_has_orientation(geom, LW_CLOCKWISE));
		CU_ASSERT_FALSE(lwgeom_has_orientation(geom, LW_COUNTERCLOCKWISE));
		lwgeom_free(geom);
	}
}

static void
test_kmeans(void)
{
	static int cluster_size = 100;
	static int num_clusters = 4;
	static double spread = 1.5;
	int N = cluster_size * num_clusters;
	LWGEOM **geoms;
	int i, j, k = 0;
	int *r;

	geoms = lwalloc(sizeof(LWGEOM *) * N);

	for (j = 0; j < num_clusters; j++)
	{
		for (i = 0; i < cluster_size; i++)
		{
			double u1 = 1.0 * rand() / RAND_MAX;
			double u2 = 1.0 * rand() / RAND_MAX;
			double z1 = spread * j + sqrt(-2 * log2(u1)) * cos(2 * M_PI * u2);
			double z2 = spread * j + sqrt(-2 * log2(u1)) * sin(2 * M_PI * u2);

			LWPOINT *lwp = lwpoint_make2d(SRID_UNKNOWN, z1, z2);
			geoms[k++] = lwpoint_as_lwgeom(lwp);
		}
	}

	r = lwgeom_cluster_kmeans((const LWGEOM **)geoms, N, num_clusters, 0.0);

	// for (i = 0; i < k; i++)
	// {
	// 	printf("[%d] %s\n", r[i], lwgeom_to_ewkt(geoms[i]));
	// }

	/* Clean up */
	lwfree(r);
	for (i = 0; i < k; i++)
		lwgeom_free(geoms[i]);
	lwfree(geoms);

	return;
}

static void
test_kmeans_overflowed_radius(void)
{
	LWGEOM *geoms[2];
	int *clusters;

	geoms[0] = lwpoint_as_lwgeom(lwpoint_make2d(SRID_UNKNOWN, 0, 0));
	geoms[1] = lwpoint_as_lwgeom(lwpoint_make2d(SRID_UNKNOWN, 1e155, 0));

	clusters = lwgeom_cluster_kmeans((const LWGEOM **)geoms, 2, 1, 1.0);
	CU_ASSERT_PTR_NOT_NULL(clusters);
	if (clusters)
	{
		CU_ASSERT_NOT_EQUAL(clusters[0], clusters[1]);
		lwfree(clusters);
	}

	for (uint32_t i = 0; i < 2; i++)
		lwgeom_free(geoms[i]);
}

static void
test_kmeans_explicit_weights(void)
{
	/* Point M values are ignored when explicit weights are supplied. */
	const char *wkts[6] = {
	    "POINTM(2 0 100)",
	    "POINTM(3 0 100)",
	    "POINTM(6 0 1)",
	    "POINTM(7 0 1)",
	    "LINESTRING(9 0,11 0)",
	    "POLYGON((10 -1,12 -1,12 1,10 1,10 -1))",
	};
	const double unit_w[6] = {1, 1, 1, 1, 1, 1};
	const double heavy_w[6] = {1, 1, 1, 1, 1, 100};
	LWGEOM *geoms[6];

	for (uint32_t i = 0; i < 6; i++)
		geoms[i] = lwgeom_from_wkt(wkts[i], LW_PARSER_CHECK_NONE);

	int *c_unit = lwgeom_cluster_kmeans_weighted((const LWGEOM **)geoms, 6, 2, unit_w, 0.0);
	int *c_heavy = lwgeom_cluster_kmeans_weighted((const LWGEOM **)geoms, 6, 2, heavy_w, 0.0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(c_unit);
	CU_ASSERT_PTR_NOT_NULL_FATAL(c_heavy);
	CU_ASSERT_NOT_EQUAL(c_unit[2], c_unit[3]);
	CU_ASSERT_EQUAL(c_heavy[2], c_heavy[3]);
	lwfree(c_unit);
	lwfree(c_heavy);

	/* 3D non-point geometry accepts explicit weights using its bbox center. */
	LWGEOM *g3d[2] = {
	    lwgeom_from_wkt("LINESTRING Z (0 0 0,0 0 2)", LW_PARSER_CHECK_NONE),
	    lwgeom_from_wkt("LINESTRING Z (0 0 10,0 0 12)", LW_PARSER_CHECK_NONE),
	};
	const double w3d[2] = {1, 5};
	int *c3d = lwgeom_cluster_kmeans_weighted((const LWGEOM **)g3d, 2, 1, w3d, 1.0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(c3d);
	CU_ASSERT_NOT_EQUAL(c3d[0], c3d[1]);
	lwfree(c3d);
	for (uint32_t i = 0; i < 2; i++)
		lwgeom_free(g3d[i]);
	for (uint32_t i = 0; i < 6; i++)
		lwgeom_free(geoms[i]);
}

static void
test_trim_bits_empty(void)
{
	LWPOINT point = {.type = POINTTYPE};
	LWLINE line = {.type = LINETYPE};
	LWPOLY poly = {.type = POLYGONTYPE, .nrings = 1};
	LWCOLLECTION col = {.type = COLLECTIONTYPE, .ngeoms = 1};

	lwgeom_trim_bits_in_place(NULL, 0, 0, 0, 0);
	lwgeom_trim_bits_in_place(lwpoly_as_lwgeom(&poly), 0, 0, 0, 0);
	lwgeom_trim_bits_in_place(lwcollection_as_lwgeom(&col), 0, 0, 0, 0);

	/* The same holds next to a member with coordinates and for other edits. */
	LWGEOM *members[] = {lwgeom_from_wkt("POINT(3 7)", LW_PARSER_CHECK_NONE), lwcollection_as_lwgeom(&col)};
	LWCOLLECTION outer = {.type = COLLECTIONTYPE, .ngeoms = 2, .geoms = members};
	gridspec grid = {.xsize = 1, .ysize = 1};
	lwgeom_trim_bits_in_place(lwcollection_as_lwgeom(&outer), 0, 0, 0, 0);
	lwgeom_swap_ordinates(lwcollection_as_lwgeom(&outer), LWORD_X, LWORD_Y);
	lwgeom_grid_in_place(lwcollection_as_lwgeom(&col), &grid);
	CU_ASSERT_DOUBLE_EQUAL(lwpoint_get_x(lwgeom_as_lwpoint(members[0])), 7, 0);
	lwgeom_free(members[0]);

	CU_ASSERT_TRUE(lwpoly_is_empty(&poly));
	CU_ASSERT_TRUE(lwcollection_is_empty(&col));
	lwgeom_trim_bits_in_place(lwpoint_as_lwgeom(&point), 0, 0, 0, 0);
	lwgeom_trim_bits_in_place(lwline_as_lwgeom(&line), 0, 0, 0, 0);
	CU_ASSERT_TRUE(lwpoint_is_empty(&point));
	CU_ASSERT_TRUE(lwline_is_empty(&line));
}

static void
test_trim_bits(void)
{
	POINTARRAY *pta = ptarray_construct_empty(LW_TRUE, LW_TRUE, 2);
	POINT4D pt;
	LWLINE *line;
	int precision;
	uint32_t i;

	pt.x = 1.2345678901234;
	pt.y = 2.3456789012345;
	pt.z = 3.4567890123456;
	pt.m = 4.5678901234567;

	ptarray_insert_point(pta, &pt, 0);

	pt.x *= 3;
	pt.y *= 3;
	pt.y *= 3;
	pt.z *= 3;

	ptarray_insert_point(pta, &pt, 1);

	line = lwline_construct(0, NULL, pta);

	for (precision = -15; precision <= 15; precision++)
	{
		LWLINE *line2 = (LWLINE *)lwgeom_clone_deep((LWGEOM *)line);
		lwgeom_trim_bits_in_place((LWGEOM *)line2, precision, precision, precision, precision);

		for (i = 0; i < line->points->npoints; i++)
		{
			POINT4D pt1 = getPoint4d(line->points, i);
			POINT4D pt2 = getPoint4d(line2->points, i);

			CU_ASSERT_DOUBLE_EQUAL(pt1.x, pt2.x, pow(10, -1 * precision));
			CU_ASSERT_DOUBLE_EQUAL(pt1.y, pt2.y, pow(10, -1 * precision));
			CU_ASSERT_DOUBLE_EQUAL(pt1.z, pt2.z, pow(10, -1 * precision));
			CU_ASSERT_DOUBLE_EQUAL(pt1.m, pt2.m, pow(10, -1 * precision));
		}

		lwline_free(line2);
	}

	lwline_free(line);
}

static void
test_ptarray_simplify(void)
{
	LWGEOM *geom1 = lwgeom_from_wkt("LINESTRING (2 2,3 2,4 1,3 2, 4 4)", LW_PARSER_CHECK_NONE);
	LWGEOM *geom2 = lwgeom_from_wkt("LINESTRING (2 2,3 2,4 1,3 2, 4 4)", LW_PARSER_CHECK_NONE);
	LWLINE *line1 = (LWLINE *)geom1;
	double tolerance = 0.0;
	int minpts = 2;
	ptarray_simplify_in_place(line1->points, tolerance, minpts);
	ASSERT_LWGEOM_EQUAL(geom1, geom2);
	lwgeom_free(geom1);
	lwgeom_free(geom2);
}

static void
assert_remove_holes_wkt(const char *wkt, double area_below, const char *expected_wkt)
{
	LWGEOM *in = lwgeom_from_wkt(wkt, LW_PARSER_CHECK_NONE);
	LWGEOM *out = lwgeom_remove_holes(in, area_below);
	LWGEOM *exp = lwgeom_from_wkt(expected_wkt, LW_PARSER_CHECK_NONE);
	ASSERT_LWGEOM_EQUAL(out, exp);
	lwgeom_free(in);
	lwgeom_free(out);
	lwgeom_free(exp);
}

static void
test_lwgeom_remove_holes(void)
{
	LWGEOM *empty = lwgeom_from_wkt("POLYGON EMPTY", LW_PARSER_CHECK_NONE);
	LWGEOM *out;

	/* Polygon, MultiPolygon, CurvePolygon, MultiSurface, GeometryCollection */
	assert_remove_holes_wkt("POLYGON((0 0,10 0,10 10,0 10,0 0),(1 1,2 1,2 2,1 2,1 1),(4 4,8 4,8 8,4 8,4 4))",
				2.0,
				"POLYGON((0 0,10 0,10 10,0 10,0 0),(4 4,8 4,8 8,4 8,4 4))");
	assert_remove_holes_wkt(
	    "CURVEPOLYGON((0 0,10 0,10 10,0 10,0 0),CIRCULARSTRING(1 1,2 2,3 1,2 0,1 1),CIRCULARSTRING(5 5,7 7,9 5,7 3,5 5))",
	    4.0,
	    "CURVEPOLYGON((0 0,10 0,10 10,0 10,0 0),CIRCULARSTRING(5 5,7 7,9 5,7 3,5 5))");
	assert_remove_holes_wkt("GEOMETRYCOLLECTION(POINT(1 1),POLYGON((0 0,5 0,5 5,0 5,0 0),(1 1,2 1,2 2,1 2,1 1)))",
				INFINITY,
				"GEOMETRYCOLLECTION(POINT(1 1),POLYGON((0 0,5 0,5 5,0 5,0 0)))");

	/* MultiPolygon occupied-hole island removed when hole is removed, kept when hole is kept */
	assert_remove_holes_wkt(
	    "MULTIPOLYGON(((3 3,7 3,7 7,3 7,3 3)),((0 0,10 0,10 10,0 10,0 0),(2 2,8 2,8 8,2 8,2 2)),((20 0,25 0,25 5,20 5,20 0)))",
	    50.0,
	    "MULTIPOLYGON(((0 0,10 0,10 10,0 10,0 0)),((20 0,25 0,25 5,20 5,20 0)))");
	assert_remove_holes_wkt(
	    "MULTIPOLYGON(((0 0,10 0,10 10,0 10,0 0),(2 2,8 2,8 8,2 8,2 2)),((3 3,7 3,7 7,3 7,3 3)))",
	    36.0,
	    "MULTIPOLYGON(((0 0,10 0,10 10,0 10,0 0),(2 2,8 2,8 8,2 8,2 2)),((3 3,7 3,7 7,3 7,3 3)))");

	/* Diamond island touching all 4 edges of a removed hole must also be removed */
	assert_remove_holes_wkt(
	    "MULTIPOLYGON(((0 0,10 0,10 10,0 10,0 0),(2 2,8 2,8 8,2 8,2 2)),((5 2,8 5,5 8,2 5,5 2)))",
	    40.0,
	    "MULTIPOLYGON(((0 0,10 0,10 10,0 10,0 0)))");

	/* MultiSurface curved island inside a removed curved hole */
	assert_remove_holes_wkt(
	    "MULTISURFACE(CURVEPOLYGON((-5 -5,5 -5,5 5,-5 5,-5 -5),CIRCULARSTRING(-2 0,2 0,-2 0)),CURVEPOLYGON(CIRCULARSTRING(-1 0,1 0,-1 0)))",
	    20.0,
	    "MULTISURFACE(CURVEPOLYGON((-5 -5,5 -5,5 5,-5 5,-5 -5)))");

	/* GeometryCollection preserves overlapping sibling polygons */
	assert_remove_holes_wkt(
	    "GEOMETRYCOLLECTION(POLYGON((0 0,10 0,10 10,0 10,0 0),(2 2,8 2,8 8,2 8,2 2)),POLYGON((3 3,7 3,7 7,3 7,3 3)))",
	    50.0,
	    "GEOMETRYCOLLECTION(POLYGON((0 0,10 0,10 10,0 10,0 0)),POLYGON((3 3,7 3,7 7,3 7,3 3)))");

	/* Non-positive threshold & empty input */
	out = lwgeom_remove_holes(empty, 0.0);
	ASSERT_LWGEOM_EQUAL(out, empty);
	lwgeom_free(out);
	out = lwgeom_remove_holes(empty, -5.0);
	ASSERT_LWGEOM_EQUAL(out, empty);
	lwgeom_free(out);
	CU_ASSERT_PTR_NULL(lwgeom_remove_holes(NULL, 1.0));

	/* NaN / -Inf error behavior */
	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(lwgeom_remove_holes(empty, NAN));
	ASSERT_STRING_EQUAL(cu_error_msg, "ST_RemoveHoles: area threshold must be finite or positive infinity");
	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(lwgeom_remove_holes(empty, -INFINITY));
	ASSERT_STRING_EQUAL(cu_error_msg, "ST_RemoveHoles: area threshold must be finite or positive infinity");
	cu_error_msg_reset();

	lwgeom_free(empty);
}

static void
test_lwpoint_empty_getpoint_and_clip(void)
{
	LWPOINT *empty = lwpoint_construct_empty(0, LW_TRUE, LW_TRUE);
	POINT2D p2d;
	POINT3DZ p3dz;
	POINT3DM p3dm;
	POINT4D p4d;
	LWPOINT *proj;
	LWGEOM *g;
	LWCOLLECTION *c;

	memset(&p2d, 0xA5, sizeof(p2d));
	memset(&p3dz, 0xA5, sizeof(p3dz));
	memset(&p3dm, 0xA5, sizeof(p3dm));
	memset(&p4d, 0xA5, sizeof(p4d));

	CU_ASSERT_EQUAL(lwpoint_getPoint2d_p(empty, &p2d), 0);
	CU_ASSERT_EQUAL(p2d.x, 0.0);
	CU_ASSERT_EQUAL(p2d.y, 0.0);

	CU_ASSERT_EQUAL(lwpoint_getPoint3dz_p(empty, &p3dz), 0);
	CU_ASSERT_EQUAL(p3dz.x, 0.0);
	CU_ASSERT_EQUAL(p3dz.y, 0.0);
	CU_ASSERT_EQUAL(p3dz.z, 0.0);

	CU_ASSERT_EQUAL(lwpoint_getPoint3dm_p(empty, &p3dm), 0);
	CU_ASSERT_EQUAL(p3dm.x, 0.0);
	CU_ASSERT_EQUAL(p3dm.y, 0.0);
	CU_ASSERT_EQUAL(p3dm.m, 0.0);

	CU_ASSERT_EQUAL(lwpoint_getPoint4d_p(empty, &p4d), 0);
	CU_ASSERT_EQUAL(p4d.x, 0.0);
	CU_ASSERT_EQUAL(p4d.y, 0.0);
	CU_ASSERT_EQUAL(p4d.z, 0.0);
	CU_ASSERT_EQUAL(p4d.m, 0.0);

	proj = lwpoint_project(empty, 10.0, 0.5);
	CU_ASSERT_TRUE(lwpoint_is_empty(proj));
	lwpoint_free(proj);

	proj = lwpoint_project_lwpoint(empty, empty, 10.0);
	CU_ASSERT_TRUE(lwpoint_is_empty(proj));
	lwpoint_free(proj);

	/* Clipping empty POINT or MULTIPOINT containing empty must return empty */
	c = lwgeom_clip_to_ordinate_range(lwpoint_as_lwgeom(empty), 'M', -1e300, 1e300, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(c);
	CU_ASSERT_EQUAL(c->ngeoms, 0);
	lwcollection_free(c);

	c = lwgeom_clip_to_ordinate_range(lwpoint_as_lwgeom(empty), 'Z', -1e300, 1e300, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(c);
	CU_ASSERT_EQUAL(c->ngeoms, 0);
	lwcollection_free(c);

	g = lwgeom_from_wkt("MULTIPOINT M (EMPTY, (1 2 5))", LW_PARSER_CHECK_NONE);
	c = lwgeom_clip_to_ordinate_range(g, 'M', -1e300, 1e300, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(c);
	CU_ASSERT_EQUAL(c->ngeoms, 1);
	lwcollection_free(c);
	lwgeom_free(g);

	lwpoint_free(empty);
}

/*
** Used by test harness to register the tests in this file.
*/
void algorithms_suite_setup(void);
void
algorithms_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("algorithm", init_cg_suite, clean_cg_suite);
	PG_ADD_TEST(suite, test_ptarray_simplify);
	PG_ADD_TEST(suite, test_lw_segment_side);
	PG_ADD_TEST(suite, test_lw_segment_intersects);
	PG_ADD_TEST(suite, test_lwline_crossing_short_lines);
	PG_ADD_TEST(suite, test_lwline_crossing_long_lines);
	PG_ADD_TEST(suite, test_lwline_crossing_bugs);
	PG_ADD_TEST(suite, test_lwline_crossing_tie);
	PG_ADD_TEST(suite, test_lwpoint_set_ordinate);
	PG_ADD_TEST(suite, test_lwpoint_get_ordinate);
	PG_ADD_TEST(suite, test_point_interpolate);
	PG_ADD_TEST(suite, test_lwline_interpolate_points);
	PG_ADD_TEST(suite, test_lwline_interpolate_point_3d);
	PG_ADD_TEST(suite, test_lwgeom_interpolate_point_3d);
	PG_ADD_TEST(suite, test_lwline_clip);
	PG_ADD_TEST(suite, test_lwpoly_clip);
	PG_ADD_TEST(suite, test_lwtriangle_clip);
	PG_ADD_TEST(suite, test_lwline_clip_big);
	PG_ADD_TEST(suite, test_lwmline_clip);
	PG_ADD_TEST(suite, test_geohash_point);
	PG_ADD_TEST(suite, test_geohash_precision);
	PG_ADD_TEST(suite, test_geohash);
	PG_ADD_TEST(suite, test_geohash_point_as_int);
	PG_ADD_TEST(suite, test_geohash_bbox);
	PG_ADD_TEST(suite, test_isclosed);
	PG_ADD_TEST(suite, test_lwgeom_simplify);
	PG_ADD_TEST(suite, test_lw_arc_center);
	PG_ADD_TEST(suite, test_point_density);
	PG_ADD_TEST(suite, test_kmeans);
	PG_ADD_TEST(suite, test_kmeans_overflowed_radius);
	PG_ADD_TEST(suite, test_kmeans_explicit_weights);
	PG_ADD_TEST(suite, test_median_handles_3d_correctly);
	PG_ADD_TEST(suite, test_centroid_3d);
	PG_ADD_TEST(suite, test_median_robustness);
	PG_ADD_TEST(suite, test_lwpoly_construct_circle);
	PG_ADD_TEST(suite, test_lwcurvepoly_force_clockwise_full_circle);
	PG_ADD_TEST(suite, test_lwcurvepoly_ring_orientation);
	PG_ADD_TEST(suite, test_trim_bits);
	PG_ADD_TEST(suite, test_trim_bits_empty);
	PG_ADD_TEST(suite, test_lwgeom_remove_repeated_points);
	PG_ADD_TEST(suite, test_lwgeom_remove_holes);
	PG_ADD_TEST(suite, test_lwpoint_empty_getpoint_and_clip);
}

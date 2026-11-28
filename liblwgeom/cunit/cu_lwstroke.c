/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 *
 * Copyright (C) 2017 Sandro Santilli <strk@kbt.io>
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h> /* for M_PI */
#include "CUnit/Basic.h"
#include "CUnit/CUnit.h"

#include "liblwgeom_internal.h"
#include "cu_tester.h"

/* #define SKIP_TEST_RETAIN_ANGLE 1 */

static char *
lwgeom_to_text(const LWGEOM *geom, int prec)
{
	gridspec grid;
	LWGEOM *gridded;
	char *wkt;

	memset(&grid, 0, sizeof(gridspec));
	grid.xsize = prec;
	grid.ysize = prec;
	gridded = lwgeom_grid(geom, &grid);

	wkt = lwgeom_to_wkt(gridded, WKT_ISO, 15, NULL);
	lwgeom_free(gridded);
	return wkt;
}

static void
test_lwcurve_linearize(void)
{
	LWGEOM *in;
	LWGEOM *out, *out2;
	char *str;
	int toltype;

	/***********************************************************
	 *
	 *  Segments per quadrant tolerance type
	 *
	 ***********************************************************/

	toltype = LW_LINEARIZE_TOLERANCE_TYPE_SEGS_PER_QUAD;

	/* 2 quadrants arc (180 degrees, PI radians) */
	in = lwgeom_from_text("CIRCULARSTRING(0 0,100 100,200 0)");
	/* 2 segment per quadrant */
	out = lwcurve_linearize(in, 2, toltype, 0);
	str = lwgeom_to_text(out, 2);
	ASSERT_STRING_EQUAL(str, "LINESTRING(0 0,30 70,100 100,170 70,200 0)");
	lwfree(str);
	lwgeom_free(out);

	/* 3 segment per quadrant */
	out = lwcurve_linearize(in, 3, toltype, 0);
	str = lwgeom_to_text(out, 2);
	ASSERT_STRING_EQUAL(str, "LINESTRING(0 0,14 50,50 86,100 100,150 86,186 50,200 0)");
	lwfree(str);
	lwgeom_free(out);
	/* 3.5 segment per quadrant (invalid) */
	cu_error_msg_reset();
	out = lwcurve_linearize(in, 3.5, toltype, 0);
	CU_ASSERT(!out);
	ASSERT_STRING_EQUAL(
	    cu_error_msg,
	    "angle_increment_using_segments_per_quad: segments per quadrant must be an integer value, got 3.5");
	lwgeom_free(out);
	/* -2 segment per quadrant (invalid) */
	cu_error_msg_reset();
	out = lwcurve_linearize(in, -2, toltype, 0);
	CU_ASSERT(out == NULL);
	ASSERT_STRING_EQUAL(
	    cu_error_msg, "angle_increment_using_segments_per_quad: segments per quadrant must be at least 1, got -2");
	lwgeom_free(out);
	/* 0 segment per quadrant (invalid) */
	cu_error_msg_reset();
	out = lwcurve_linearize(in, 0, toltype, 0);
	CU_ASSERT(out == NULL);
	ASSERT_STRING_EQUAL(cu_error_msg,
			    "angle_increment_using_segments_per_quad: segments per quadrant must be at least 1, got 0");
	lwgeom_free(out);
	lwgeom_free(in);

	/* 1.5 quadrants arc (145 degrees - PI*3/4 radians ) */
	in = lwgeom_from_text("CIRCULARSTRING(29.2893218813453 70.7106781186548,100 100,200 0)");
	/* 2 segment per quadrant */
	out = lwcurve_linearize(in, 2, toltype, 0);
	str = lwgeom_to_text(out, 2);
	ASSERT_STRING_EQUAL(str, "LINESTRING(30 70,100 100,170 70,200 0)");
	lwfree(str);
	lwgeom_free(out);
	/* 3 segment per quadrant - non-symmetric */
	out = lwcurve_linearize(in, 3, toltype, 0);
	str = lwgeom_to_text(out, 2);
	ASSERT_STRING_EQUAL(str, "LINESTRING(30 70,74 96,126 96,170 70,196 26,200 0)");
	lwfree(str);
	lwgeom_free(out);

	/* 3 segment per quadrant - symmetric */
	out = lwcurve_linearize(in, 3, toltype, LW_LINEARIZE_FLAG_SYMMETRIC);
	str = lwgeom_to_text(out, 2);
	ASSERT_STRING_EQUAL(str, "LINESTRING(30 70,70 96,116 98,158 80,190 46,200 0)");
	lwfree(str);
	lwgeom_free(out);

#ifndef SKIP_TEST_RETAIN_ANGLE
	/* 3 segment per quadrant - symmetric/retain_angle */
	out = lwcurve_linearize(in, 3, toltype, LW_LINEARIZE_FLAG_SYMMETRIC | LW_LINEARIZE_FLAG_RETAIN_ANGLE);
	str = lwgeom_to_text(out, 2);
	ASSERT_STRING_EQUAL(str, "LINESTRING(30 70,40 80,86 100,138 92,180 60,200 14,200 0)");
	lwfree(str);
	lwgeom_free(out);
#endif /* SKIP_TEST_RETAIN_ANGLE */

	lwgeom_free(in);

	/* A circle needs the closing point as well as all four quadrants.
	 * Check the closing chord too: #4283 used to make it twice as long. */
	in = lwgeom_from_text("CIRCULARSTRING(0 0,1 0,0 0)");
	const struct {
		uint32_t per_quad;
		int flags;
	} circles[] = {{1, 0},
		       {10, LW_LINEARIZE_FLAG_SYMMETRIC},
		       {14, 0},
		       {61, LW_LINEARIZE_FLAG_SYMMETRIC | LW_LINEARIZE_FLAG_RETAIN_ANGLE}};
	for (size_t i = 0; i < sizeof(circles) / sizeof(circles[0]); i++)
	{
		const uint32_t segments = 4 * circles[i].per_quad;
		const double chord = sin(M_PI / segments); /* Diameter is one. */
		out = lwcurve_linearize(in, circles[i].per_quad, toltype, circles[i].flags);
		const POINTARRAY *points = lwgeom_as_lwline(out)->points;
		CU_ASSERT_EQUAL(points->npoints, segments + 1);
		CU_ASSERT(ptarray_is_closed_2d(points));
		for (uint32_t j = 1; j < points->npoints; j++)
		{
			const POINT2D *a = getPoint2d_cp(points, j - 1);
			const POINT2D *b = getPoint2d_cp(points, j);
			CU_ASSERT_DOUBLE_EQUAL(distance2d_pt_pt(a, b), chord, 1e-12);
		}
		lwgeom_free(out);
	}
	lwgeom_free(in);

	/***********************************************************
	 *
	 *  Maximum deviation tolerance type
	 *
	 ***********************************************************/

	toltype = LW_LINEARIZE_TOLERANCE_TYPE_MAX_DEVIATION;

	in = lwgeom_from_text("CIRCULARSTRING(0 0,100 100,200 0)");

	/* Maximum of 10 units of difference, asymmetric */
	out = lwcurve_linearize(in, 10, toltype, 0);
	str = lwgeom_to_text(out, 2);
	ASSERT_STRING_EQUAL(str, "LINESTRING(0 0,38 78,124 98,190 42,200 0)");
	lwfree(str);
	lwgeom_free(out);
	/* Maximum of 0 units of difference (invalid) */
	cu_error_msg_reset();
	out = lwcurve_linearize(in, 0, toltype, 0);
	CU_ASSERT(out == NULL);
	ASSERT_STRING_EQUAL(cu_error_msg,
			    "angle_increment_using_max_deviation: max deviation must be bigger than 0, got 0");
	/* Maximum of -2 units of difference (invalid) */
	cu_error_msg_reset();
	out = lwcurve_linearize(in, -2, toltype, 0);
	CU_ASSERT(out == NULL);
	ASSERT_STRING_EQUAL(cu_error_msg,
			    "angle_increment_using_max_deviation: max deviation must be bigger than 0, got -2");
	/* Maximum of 10 units of difference, symmetric */
	out = lwcurve_linearize(in, 10, toltype, LW_LINEARIZE_FLAG_SYMMETRIC);
	str = lwgeom_to_text(out, 2);
	ASSERT_STRING_EQUAL(str, "LINESTRING(0 0,30 70,100 100,170 70,200 0)");
	lwfree(str);
	lwgeom_free(out);
	/* Maximum of 20 units of difference, asymmetric */
	out = lwcurve_linearize(in, 20, toltype, 0);
	str = lwgeom_to_text(out, 2);
	ASSERT_STRING_EQUAL(str, "LINESTRING(0 0,72 96,184 54,200 0)");
	lwfree(str);
	lwgeom_free(out);
	/* Maximum of 20 units of difference, symmetric */
	out = lwcurve_linearize(in, 20, toltype, LW_LINEARIZE_FLAG_SYMMETRIC);
	str = lwgeom_to_text(out, 2);
	ASSERT_STRING_EQUAL(str, "LINESTRING(0 0,50 86,150 86,200 0)");
	lwfree(str);
	lwgeom_free(out);

#ifndef SKIP_TEST_RETAIN_ANGLE
	/* Maximum of 20 units of difference, symmetric/retain angle */
	out = lwcurve_linearize(in, 20, toltype, LW_LINEARIZE_FLAG_SYMMETRIC | LW_LINEARIZE_FLAG_RETAIN_ANGLE);
	str = lwgeom_to_text(out, 2);
	ASSERT_STRING_EQUAL(str, "LINESTRING(0 0,4 28,100 100,196 28,200 0)");
	lwfree(str);
	lwgeom_free(out);
#endif /* SKIP_TEST_RETAIN_ANGLE */

	lwgeom_free(in);

	/*
	 * Clockwise ~90 degrees south-west to north-west quadrants
	 * starting at ~22 degrees west of vertical line
	 *
	 * See https://trac.osgeo.org/postgis/ticket/3772
	 */
	toltype = LW_LINEARIZE_TOLERANCE_TYPE_MAX_DEVIATION;
	in = lwgeom_from_text("CIRCULARSTRING(71.96 -65.64,22.2 -18.52,20 50)");

	/* 4 units of max deviation - symmetric */
	out = lwcurve_linearize(in, 4, toltype, LW_LINEARIZE_FLAG_SYMMETRIC);
	str = lwgeom_to_text(out, 2);
	ASSERT_STRING_EQUAL(str, "LINESTRING(72 -66,34 -38,16 4,20 50)");
	lwfree(str);
	lwgeom_free(out);
	lwgeom_free(in);

	/*
	 * Clockwise ~90 degrees north-west to south-west quadrants
	 * starting at ~22 degrees west of vertical line
	 *
	 * See https://trac.osgeo.org/postgis/ticket/3772
	 */
	toltype = LW_LINEARIZE_TOLERANCE_TYPE_MAX_DEVIATION;
	in = lwgeom_from_text("CIRCULARSTRING(20 50,22.2 -18.52,71.96 -65.64)");

	/* 4 units of max deviation - symmetric */
	out = lwcurve_linearize(in, 4, toltype, LW_LINEARIZE_FLAG_SYMMETRIC);
	str = lwgeom_to_text(out, 2);
	ASSERT_STRING_EQUAL(str, "LINESTRING(20 50,16 4,34 -38,72 -66)");
	lwfree(str);
	lwgeom_free(out);

	/* max deviation bigger than twice the radius
	 * we really only want to make sure NOT to enter
	 * an infinite loop here.
	 * See https://trac.osgeo.org/postgis/ticket/4031
	 */
	out = lwcurve_linearize(in, 500, toltype, LW_LINEARIZE_FLAG_SYMMETRIC);
	str = lwgeom_to_text(out, 2);
	ASSERT_STRING_EQUAL(str, "LINESTRING(20 50,22 -18,72 -66)");
	lwfree(str);
	lwgeom_free(out);

	lwgeom_free(in);

	/*
	 * ROBUSTNESS: big radius, small tolerance
	 * See https://trac.osgeo.org/postgis/ticket/4058
	 * NOTE: we are really only interested in not entering
	 *       an infinite loop here
	 */
	toltype = LW_LINEARIZE_TOLERANCE_TYPE_MAX_DEVIATION;
	in = lwgeom_from_text(
	    "CIRCULARSTRING("
	    "2696000.553 1125699.831999999936670, "
	    "2695950.552000000141561 1125749.833000000100583, "
	    "2695865.195999999996275 1125835.189000)");
	out = lwcurve_linearize(in, 0.0001, toltype, 0);
	str = lwgeom_to_text(out, 2);
	ASSERT_STRING_EQUAL(str, "LINESTRING(2696000 1125700,2695932 1125768,2695866 1125836)");
	lwfree(str);
	lwgeom_free(out);
	out = lwcurve_linearize(in, 0.0001, toltype, LW_LINEARIZE_FLAG_SYMMETRIC);
	str = lwgeom_to_text(out, 2);
	ASSERT_STRING_EQUAL(str, "LINESTRING(2696000 1125700,2695932 1125768,2695866 1125836)");
	lwfree(str);
	lwgeom_free(out);
#ifndef SKIP_TEST_RETAIN_ANGLE
	out = lwcurve_linearize(in, 0.0001, toltype, LW_LINEARIZE_FLAG_SYMMETRIC | LW_LINEARIZE_FLAG_RETAIN_ANGLE);
	str = lwgeom_to_text(out, 2);
	ASSERT_STRING_EQUAL(str, "LINESTRING(2696000 1125700,2695932 1125768,2695866 1125836)");
	lwfree(str);
	lwgeom_free(out);
#endif /* SKIP_TEST_RETAIN_ANGLE */
	lwgeom_free(in);

	/***********************************************************
	 *
	 *  Maximum angle tolerance type
	 *
	 ***********************************************************/

	toltype = LW_LINEARIZE_TOLERANCE_TYPE_MAX_ANGLE;

	in = lwgeom_from_text("CIRCULARSTRING(0 0,100 100,200 0)");

	/* Maximum of 45 degrees per segment, asymmetric */
	out = lwcurve_linearize(in, M_PI / 4.0, toltype, 0);
	str = lwgeom_to_text(out, 2);
	ASSERT_STRING_EQUAL(str, "LINESTRING(0 0,30 70,100 100,170 70,200 0)");
	lwfree(str);
	lwgeom_free(out);
	/* Maximum of 0 degrees per segment (invalid) */
	cu_error_msg_reset();
	out = lwcurve_linearize(in, 0, toltype, 0);
	CU_ASSERT(out == NULL);
	ASSERT_STRING_EQUAL(cu_error_msg, "angle_increment_using_max_angle: max angle must be bigger than 0, got 0");
	/* Maximum of -2 degrees per segment (invalid) */
	cu_error_msg_reset();
	out = lwcurve_linearize(in, -2, toltype, 0);
	CU_ASSERT(out == NULL);
	ASSERT_STRING_EQUAL(cu_error_msg, "angle_increment_using_max_angle: max angle must be bigger than 0, got -2");
	/* Maximum of 360 degrees per segment, just return minimum of two segments... */
	cu_error_msg_reset();
	out = lwcurve_linearize(in, M_PI * 4, toltype, 0);
	str = lwgeom_to_text(out, 2);
	ASSERT_STRING_EQUAL(str, "LINESTRING(0 0,100 100,200 0)");
	lwfree(str);
	lwgeom_free(out);
	/* Maximum of 70 degrees per segment, asymmetric */
	out = lwcurve_linearize(in, 70 * M_PI / 180, toltype, 0);
	str = lwgeom_to_text(out, 2);
	ASSERT_STRING_EQUAL(str, "LINESTRING(0 0,66 94,176 64,200 0)");
	lwfree(str);
	lwgeom_free(out);
	/* Maximum of 70 degrees per segment, symmetric */
	out = lwcurve_linearize(in, 70 * M_PI / 180, toltype, LW_LINEARIZE_FLAG_SYMMETRIC);
	str = lwgeom_to_text(out, 2);
	ASSERT_STRING_EQUAL(str, "LINESTRING(0 0,50 86,150 86,200 0)");
	lwfree(str);
	lwgeom_free(out);

#ifndef SKIP_TEST_RETAIN_ANGLE
	/* Maximum of 70 degrees, symmetric/retain angle */
	out = lwcurve_linearize(
	    in, 70 * M_PI / 180, toltype, LW_LINEARIZE_FLAG_SYMMETRIC | LW_LINEARIZE_FLAG_RETAIN_ANGLE);
	str = lwgeom_to_text(out, 2);
	ASSERT_STRING_EQUAL(str, "LINESTRING(0 0,6 34,100 100,194 34,200 0)");
	lwfree(str);
	lwgeom_free(out);
#endif /* SKIP_TEST_RETAIN_ANGLE */

	lwgeom_free(in);

	/***********************************************************
	 *
	 *  Direction neutrality
	 *
	 ***********************************************************/

	in = lwgeom_from_text("CIRCULARSTRING(71.96 -65.64,22.2 -18.52,20 50)");
	out = lwcurve_linearize(in, M_PI / 4.0, LW_LINEARIZE_TOLERANCE_TYPE_MAX_ANGLE, LW_LINEARIZE_FLAG_SYMMETRIC);
	lwgeom_reverse_in_place(in);
	out2 = lwcurve_linearize(in, M_PI / 4.0, LW_LINEARIZE_TOLERANCE_TYPE_MAX_ANGLE, LW_LINEARIZE_FLAG_SYMMETRIC);
	lwgeom_reverse_in_place(out2);
	if (!lwgeom_same(out, out2))
	{
		fprintf(stderr, "linearization is not direction neutral:\n");
		str = lwgeom_to_wkt(out, WKT_ISO, 18, NULL);
		fprintf(stderr, "OUT1: %s\n", str);
		lwfree(str);
		str = lwgeom_to_wkt(out2, WKT_ISO, 18, NULL);
		fprintf(stderr, "OUT2: %s\n", str);
		lwfree(str);
	}
	CU_ASSERT(lwgeom_same(out, out2));
	lwgeom_free(out2);
	lwgeom_free(out);
	lwgeom_free(in);
}

static void
test_lwcurve_linearize_segment_count_overflow(void)
{
	const char *arc_error =
	    "lwstroke_checked_segment_count: 3.14159e+10 segments required to meet the tolerance, at most 2147483646 are supported";
	const char *circle_error =
	    "lwstroke_checked_segment_count: 6.28319e+10 segments required to meet the tolerance, at most 2147483646 are supported";
	const struct {
		const char *wkt;
		int flags;
		const char *error;
	} cases[] = {
	    {"CIRCULARSTRING(0 0,1 1,2 0)", 0, arc_error},
	    {"CIRCULARSTRING(0 0,1 1,2 0)", LW_LINEARIZE_FLAG_SYMMETRIC, arc_error},
	    {"CIRCULARSTRING(0 0,1 1,2 0)", LW_LINEARIZE_FLAG_SYMMETRIC | LW_LINEARIZE_FLAG_RETAIN_ANGLE, arc_error},
	    {"CIRCULARSTRING(0 0,1 1,0 0)", 0, circle_error}};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		LWGEOM *in = lwgeom_from_text(cases[i].wkt);
		LWGEOM *out;

		cu_error_msg_reset();
		out = lwcurve_linearize(in, 1e-10, LW_LINEARIZE_TOLERANCE_TYPE_MAX_ANGLE, cases[i].flags);
		CU_ASSERT(!out);
		CU_ASSERT_STRING_EQUAL(cu_error_msg, cases[i].error);
		lwgeom_free(out);
		lwgeom_free(in);
	}

	/* A valid first CurvePoly ring must be released when the next arc fails. */
	{
		LWGEOM *in = lwgeom_from_text("CURVEPOLYGON(LINESTRING(0 0,0 1,1 1,0 0),CIRCULARSTRING(0 0,1 1,2 0))");
		LWGEOM *out;

		cu_error_msg_reset();
		out = lwcurve_linearize(in, 1e-10, LW_LINEARIZE_TOLERANCE_TYPE_MAX_ANGLE, 0);
		CU_ASSERT_PTR_NULL(out);
		CU_ASSERT_STRING_EQUAL(cu_error_msg, arc_error);
		lwgeom_free(out);
		lwgeom_free(in);
	}

	/* A failed arc nested in a compound and collection must unwind to CUnit. */
	LWGEOM *in =
	    lwgeom_from_text("GEOMETRYCOLLECTION(COMPOUNDCURVE(CIRCULARSTRING(0 0,1 1,2 0),LINESTRING(2 0,3 0)))");
	cu_error_msg_reset();
	LWGEOM *out = lwcurve_linearize(in, 1e-10, LW_LINEARIZE_TOLERANCE_TYPE_MAX_ANGLE, 0);
	CU_ASSERT_PTR_NULL(out);
	CU_ASSERT_STRING_EQUAL(cu_error_msg, arc_error);
	lwgeom_free(out);
	lwgeom_free(in);
}

static void
test_unstroke()
{
	LWGEOM *in, *out;
	LWGEOM *threshold_in, *threshold_stroke, *threshold_out;
	POINT2D pt;
	char *str;

	/* It would be nice if this example returned two arcs (it's the intersection of two circles)
	   but it looks like the intersection itself is too sloppy in generating the derived point
	   to accurately reconstruct the circles.
	in = lwgeom_from_text("POLYGON((0.5 0,0.471177920604846 -0.292635483024192,0.38581929876693
	-0.574025148547634,0.247204418453818 -0.833355349529403,0.0606601717798223
	-1.06066017177982,-5.44089437167602e-17 -1.11044268820754,-0.0606601717798188
	-1.06066017177982,-0.247204418453816 -0.833355349529406,-0.385819298766929 -0.574025148547639,-0.471177920604845
	-0.292635483024197,-0.5 -4.84663372329776e-15,-0.471177920604847 0.292635483024187,-0.385819298766932
	0.57402514854763,-0.247204418453821
	0.833355349529398,-0.0606601717798256 1.06066017177982,3.45538806345173e-16 1.11044268820754,0.0606601717798183 1.06066017177982,0.247204418453816
	0.833355349529407,0.385819298766929 0.574025148547638,0.471177920604845 0.292635483024196,0.5 0))"); out =
	lwgeom_unstroke(in); str = lwgeom_to_wkt(out, WKT_ISO, 8, NULL); printf("%s\n", str); ASSERT_STRING_EQUAL(str,
	"CIRCULARSTRING(-1 0,0 1,0 -1)"); lwgeom_free(in); lwgeom_free(out); lwfree(str);
	*/

	in = lwgeom_from_text("CIRCULARSTRING(-1 0,0 1,0 -1)");
	out = lwgeom_stroke(in, 8);
	lwgeom_free(in);
	in = out;
	out = lwgeom_unstroke(in);
	str = lwgeom_to_wkt(out, WKT_ISO, 8, NULL);
	// printf("%s\n", str);
	ASSERT_STRING_EQUAL(str, "CIRCULARSTRING(-1 0,0.70710678 0.70710678,0 -1)");
	lwgeom_free(out);
	lwfree(str);

	static const struct {
		const char *wkt;
		uint32_t quad_segs;
	} threshold_cases[] = {
	    {"CIRCULARSTRING(1 0,0 1,-1 0)", 16},
	    {"CIRCULARSTRING(1000000 0,0 1000000,-1000000 0)", 1000},
	    {"CIRCULARSTRING(1 0,0.7071067811865475 0.7071067811865475,0 1)", 500},
	    {"CIRCULARSTRING(501000 5000000,500707.10678118655 5000707.10678118655,500000 5001000)", 32},
	    {"CIRCULARSTRING(10 0,-10 0,10 -1e-9)", 4},
	};
	for (uint32_t i = 0; i < sizeof(threshold_cases) / sizeof(threshold_cases[0]); i++)
	{
		threshold_in = lwgeom_from_text(threshold_cases[i].wkt);
		threshold_stroke = lwgeom_stroke(threshold_in, threshold_cases[i].quad_segs);
		lwgeom_free(threshold_in);

		threshold_out = lwgeom_unstroke_with_quad_segs(threshold_stroke, threshold_cases[i].quad_segs);
		CU_ASSERT_EQUAL(threshold_out->type, CIRCSTRINGTYPE);
		lwgeom_free(threshold_out);

		threshold_out = lwgeom_unstroke_with_quad_segs(threshold_stroke, threshold_cases[i].quad_segs + 1);
		CU_ASSERT_EQUAL(threshold_out->type, LINETYPE);
		lwgeom_free(threshold_stroke);
		lwgeom_free(threshold_out);
	}
	out = lwgeom_unstroke_with_quad_segs(in, 9);
	CU_ASSERT_EQUAL(out->type, LINETYPE);
	CU_ASSERT_EQUAL(((LWLINE *)out)->points->npoints, 25);
	static const struct {
		uint32_t idx;
		double x;
		double y;
	} expected_pts[] = {{0, -1.0, 0.0}, {8, 0.0, 1.0}, {16, 1.0, 0.0}, {24, 0.0, -1.0}};
	for (uint32_t i = 0; i < sizeof(expected_pts) / sizeof(expected_pts[0]); i++)
	{
		getPoint2d_p(((LWLINE *)out)->points, expected_pts[i].idx, &pt);
		CU_ASSERT_DOUBLE_EQUAL(pt.x, expected_pts[i].x, 1e-12);
		CU_ASSERT_DOUBLE_EQUAL(pt.y, expected_pts[i].y, 1e-12);
	}
	lwgeom_free(out);

	for (uint32_t bad = 0; bad <= 1; bad++)
	{
		cu_error_msg_reset();
		out = lwgeom_unstroke_with_quad_segs(in, bad);
		CU_ASSERT(!out);
		ASSERT_STRING_EQUAL(cu_error_msg, "lwgeom_unstroke_with_quad_segs: quad_segs must be at least 2");
		cu_error_msg_reset();
	}
	lwgeom_free(in);

	in = lwgeom_from_text("COMPOUNDCURVE(CIRCULARSTRING(-1 0,0 1,0 -1),(0 -1,-1 -1))");
	out = lwgeom_stroke(in, 8);
	lwgeom_free(in);
	in = out;
	out = lwgeom_unstroke(in);
	str = lwgeom_to_wkt(out, WKT_ISO, 8, NULL);
	// printf("%s\n", str);
	ASSERT_STRING_EQUAL(str, "COMPOUNDCURVE(CIRCULARSTRING(-1 0,0.70710678 0.70710678,0 -1),(0 -1,-1 -1))");
	lwgeom_free(in);
	lwgeom_free(out);
	lwfree(str);

	in = lwgeom_from_text(
	    "COMPOUNDCURVE((-3 -3,-1 0),CIRCULARSTRING(-1 0,0 1,0 -1),(0 -1,0 -1.5,0 -2),CIRCULARSTRING(0 -2,-1 -3,1 -3),(1 -3,5 5))");
	out = lwgeom_stroke(in, 8);
	lwgeom_free(in);
	in = out;
	out = lwgeom_unstroke(in);
	str = lwgeom_to_wkt(out, WKT_ISO, 8, NULL);
	// printf("%s\n", str);
	ASSERT_STRING_EQUAL(str,
			    "COMPOUNDCURVE((-3 -3,-1 0),CIRCULARSTRING(-1 0,0.70710678 "
			    "0.70710678,0 -1),(0 -1,0 -1.5,0 -2),CIRCULARSTRING(0 "
			    "-2,-0.70710678 -3.70710678,1 -3),(1 -3,5 5))");
	lwgeom_free(in);
	lwgeom_free(out);
	lwfree(str);

	in = lwgeom_from_text("COMPOUNDCURVE(CIRCULARSTRING(-1 0,0 1,0 -1),CIRCULARSTRING(0 -1,-1 -2,1 -2))");
	out = lwgeom_stroke(in, 8);
	lwgeom_free(in);
	in = out;
	out = lwgeom_unstroke(in);
	str = lwgeom_to_wkt(out, WKT_ISO, 8, NULL);
	// printf("%s\n", str);
	ASSERT_STRING_EQUAL(str,
			    "COMPOUNDCURVE(CIRCULARSTRING(-1 0,0.70710678 0.70710678,0 "
			    "-1),CIRCULARSTRING(0 -1,-0.70710678 -2.70710678,1 -2))");
	lwgeom_free(in);
	lwgeom_free(out);
	lwfree(str);

	in = lwgeom_from_text("COMPOUNDCURVE((0 0, 1 1), CIRCULARSTRING(1 1, 2 2, 3 1), (3 1, 4 4))");
	out = lwgeom_stroke(in, 8);
	lwgeom_free(in);
	in = out;
	out = lwgeom_unstroke(in);
	str = lwgeom_to_wkt(out, WKT_ISO, 8, NULL);
	ASSERT_STRING_EQUAL(str, "COMPOUNDCURVE((0 0,1 1),CIRCULARSTRING(1 1,2 2,3 1),(3 1,4 4))");
	lwgeom_free(in);
	lwgeom_free(out);
	// printf("%s\n", str);
	lwfree(str);

	// See http://trac.osgeo.org/postgis/ticket/2425
	// and http://trac.osgeo.org/postgis/ticket/2420
	in = lwgeom_from_text("LINESTRING(0 0,10 0,10 10,0 10,0 0)");
	out = lwgeom_unstroke(in);
	str = lwgeom_to_wkt(out, WKT_ISO, 8, NULL);
	ASSERT_STRING_EQUAL(str, "LINESTRING(0 0,10 0,10 10,0 10,0 0)");
	lwgeom_free(in);
	lwgeom_free(out);
	lwfree(str);

	in = lwgeom_from_text("LINESTRING(10 10,0 10,0 0,10 0)");
	out = lwgeom_unstroke(in);
	str = lwgeom_to_wkt(out, WKT_ISO, 8, NULL);
	ASSERT_STRING_EQUAL(str, "LINESTRING(10 10,0 10,0 0,10 0)");
	// printf("%s\n", str);
	lwgeom_free(in);
	lwgeom_free(out);
	lwfree(str);

	in = lwgeom_from_text("LINESTRING(0 0,10 0,10 10,0 10)");
	out = lwgeom_unstroke(in);
	str = lwgeom_to_wkt(out, WKT_ISO, 8, NULL);
	ASSERT_STRING_EQUAL(str, "LINESTRING(0 0,10 0,10 10,0 10)");
	// printf("%s\n", str);
	lwgeom_free(in);
	lwgeom_free(out);
	lwfree(str);

	// See http://trac.osgeo.org/postgis/ticket/2412
	in = lwgeom_from_text("LINESTRING(0 0, 1 1)");
	out = lwgeom_unstroke(in);
	str = lwgeom_to_wkt(out, WKT_ISO, 8, NULL);
	// printf("%s\n", str);
	ASSERT_STRING_EQUAL(str, "LINESTRING(0 0,1 1)");
	lwgeom_free(in);
	lwgeom_free(out);
	lwfree(str);

	in = lwgeom_from_text(
	    "GEOMETRYCOLLECTION(LINESTRING(10 10,10 11),LINESTRING(10 11,11 11),LINESTRING(11 11,10 10))");
	out = lwgeom_stroke(in, 8);
	lwgeom_free(in);
	in = out;
	out = lwgeom_unstroke(in);
	str = lwgeom_to_wkt(out, WKT_ISO, 8, NULL);
	ASSERT_STRING_EQUAL(
	    str, "GEOMETRYCOLLECTION(LINESTRING(10 10,10 11),LINESTRING(10 11,11 11),LINESTRING(11 11,10 10))");
	lwgeom_free(in);
	lwgeom_free(out);
	lwfree(str);

	in = lwgeom_from_text(
	    "GEOMETRYCOLLECTION(LINESTRING(4 4,4 8),CIRCULARSTRING(4 8,6 10,8 8),LINESTRING(8 8,8 4))");
	out = lwgeom_stroke(in, 8);
	lwgeom_free(in);
	in = out;
	out = lwgeom_unstroke(in);
	str = lwgeom_to_wkt(out, WKT_ISO, 8, NULL);
	// printf("%s\n", str);
	ASSERT_STRING_EQUAL(str,
			    "GEOMETRYCOLLECTION(LINESTRING(4 4,4 8),CIRCULARSTRING(4 8,6 10,8 8),LINESTRING(8 8,8 4))");
	lwgeom_free(in);
	lwgeom_free(out);
	lwfree(str);
}

static void
test_unstroke_empty_polygon_ring(void)
{
	POINTARRAY **rings = lwalloc(sizeof(POINTARRAY *));
	LWPOLY *poly;
	LWGEOM *out;

	rings[0] = ptarray_construct_empty(LW_FALSE, LW_FALSE, 0);
	poly = lwpoly_construct(0, NULL, 1, rings);
	out = lwgeom_unstroke((LWGEOM *)poly);
	CU_ASSERT_PTR_NOT_NULL(out);
	lwgeom_free(out);
	lwgeom_free((LWGEOM *)poly);
}

static void
test_lwmsurface_linearize_polygon(void)
{
	LWGEOM *in = lwgeom_from_text("MULTISURFACE(POLYGON((0 0,0 1,1 1,1 0,0 0)))");
	LWGEOM *out = lwcurve_linearize(in, 8, LW_LINEARIZE_TOLERANCE_TYPE_SEGS_PER_QUAD, 0);
	char *str = lwgeom_to_wkt(out, WKT_ISO, 8, NULL);

	ASSERT_STRING_EQUAL(str, "MULTIPOLYGON(((0 0,0 1,1 1,1 0,0 0)))");
	lwfree(str);
	lwgeom_free(out);
	lwgeom_free(in);
}

/*
** Used by the test harness to register the tests in this file.
*/
void lwstroke_suite_setup(void);
void
lwstroke_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("lwstroke", NULL, NULL);
	PG_ADD_TEST(suite, test_lwcurve_linearize);
	PG_ADD_TEST(suite, test_lwcurve_linearize_segment_count_overflow);
	PG_ADD_TEST(suite, test_unstroke);
	PG_ADD_TEST(suite, test_unstroke_empty_polygon_ring);
	PG_ADD_TEST(suite, test_lwmsurface_linearize_polygon);
}

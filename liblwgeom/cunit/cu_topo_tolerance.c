/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 *
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * Set LWGEOM_CUNIT_SLOW=1 for large shapes and all 2 to 5000 subdivisions.
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#include <setjmp.h>
#include <stdlib.h>
#include <string.h>
#include "CUnit/Basic.h"
#include "cu_tester.h"
#include "topo/lwt_tolerance.h"

static bool
check_tolerance(const char *source, const char *target, double tolerance, uint64_t budget)
{
	LWGEOM *a = lwgeom_from_wkt(source, LW_PARSER_CHECK_NONE);
	LWGEOM *b = lwgeom_from_wkt(target, LW_PARSER_CHECK_NONE);
	bool certified = _lwt_LineworkWithinTolerance(a, b, tolerance, budget);
	lwgeom_free(a);
	lwgeom_free(b);
	return certified;
}

static void
test_linework_tolerance_certificates(void)
{
	const struct {
		const char *name, *source, *target;
		double tolerance;
		bool certified;
	} cases[] = {
	    {"split close to the small endpoint",
	     "LINESTRING(100000000 100000000,0 0)",
	     "MULTILINESTRING((100000000 100000000,1e-9 2e-9),(1e-9 2e-9,0 0))",
	     8e-10,
	     true},
	    {"split after moving one endpoint",
	     "LINESTRING(0.05 0.2000000000000004,0.15 0.2000000000000004)",
	     "MULTILINESTRING((0.05 0.2000000000000004,0.1 0.2),(0.1 0.2,0.15 0.2000000000000004))",
	     0.2000000000000004 - 0.2,
	     true},
	    {"projection inside a narrow capsule",
	     "LINESTRING(0.1 0.2000000000000004,20.1 2.7)",
	     "MULTILINESTRING((0.1 0.2,4.1 0.7),(4.1 0.7,20.1 2.7))",
	     0.2000000000000004 - 0.2,
	     true},
	    {"parallel boundary", "LINESTRING(0 0,4 0)", "LINESTRING(0 0.5,4 0.5)", 0.5, true},
	    {"bent line", "LINESTRING(0 0,2 0)", "LINESTRING(0 0,1 0.4,2 0)", 0.5, true},
	    {"collinear partition", "LINESTRING(0 0,4 0)", "MULTILINESTRING((0 0,2 0),(2 0,4 0))", 0, true},
	    {"reversed components", "LINESTRING(0 0,4 0)", "MULTILINESTRING((4 0,2 0),(2 0,0 0))", 0, true},
	    {"nested collections",
	     "LINESTRING(0 0,4 0)",
	     "GEOMETRYCOLLECTION(LINESTRING EMPTY,GEOMETRYCOLLECTION(LINESTRING(0 0,2 0)),LINESTRING(2 0,4 0))",
	     0,
	     true},
	    {"opposite sides missing, same vertices",
	     "LINESTRING(0 0,0 4,4 4,4 0)",
	     "LINESTRING(0 4,0 0,4 0,4 4)",
	     1.5,
	     false},
	    {"component gap", "LINESTRING(0 0,4 0)", "MULTILINESTRING((0 0,1 0),(3 0,4 0))", 0.5, false},
	    {"one-ULP interval gap",
	     "LINESTRING(0 0,1 0)",
	     "MULTILINESTRING((0 0,0.5 0),(0.5000000000000001 0,1 0))",
	     0,
	     false},
	    {"overlapping capsules across a two-ULP interval gap",
	     "LINESTRING(0 0,1 0)",
	     "MULTILINESTRING((0 0,0.5 0),(0.5000000000000002 0,1 0))",
	     1e-9,
	     true},
	    {"two-ULP interval gap without tolerance",
	     "LINESTRING(0 0,1 0)",
	     "MULTILINESTRING((0 0,0.5 0),(0.5000000000000002 0,1 0))",
	     0,
	     false},
	    {"snap chain", "LINESTRING(0 0,2 0)", "LINESTRING(0 0,1 0.4,1.1 0.6,2 0)", 0.5, false},
	    {"buffer simplification expansion",
	     "LINESTRING(0 0,1 0,1.005 -0.005,2 0,3 0)",
	     "LINESTRING(0 0,1 0,1.005 1,1.005 -0.005,2 0,3 0)",
	     1,
	     false},
	    {"buffer coordinate rounding",
	     "LINESTRING(10000000000000000 0,10000000000000000 10)",
	     "LINESTRING(10000000000000002 0,10000000000000002 10)",
	     1.5,
	     false},
	    {"exact interpolated coordinates",
	     "LINESTRING(10000000000000000 0,10000000000000002 2)",
	     "LINESTRING(10000000000000000 0,10000000000000000 2,10000000000000002 2)",
	     0.5,
	     false},
	    {"overflowing floating projection",
	     "LINESTRING(-1e308 0,1e308 0)",
	     "LINESTRING(-1e308 0.5,1e308 0.5)",
	     0.5,
	     true},
	    {"degenerate segment", "LINESTRING(0 0,0 0)", "LINESTRING(3 4,3 4)", 5, true},
	    {"single-point line", "LINESTRING(0 0)", "LINESTRING(3 4)", 5, true},
	    {"both empty", "LINESTRING EMPTY", "MULTILINESTRING EMPTY", 0, true},
	    {"one empty", "LINESTRING EMPTY", "LINESTRING(0 0,1 0)", 1, false},
	    {"unsupported geometry", "POINT(0 0)", "POINT(0 0)", 1, false},
	    {"non-finite XY", "LINESTRING(0 0,NaN 0)", "LINESTRING(0 0,1 0)", 1, false},
	    {"ignore Z and M", "LINESTRING ZM(0 0 1 2,2 0 3 4)", "LINESTRING Z(0 0 100,2 0 -100)", 0, true}};
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		CU_assertImplementation(check_tolerance(cases[i].source, cases[i].target, cases[i].tolerance, 100000) ==
					    cases[i].certified,
					__LINE__,
					cases[i].name,
					__FILE__,
					__func__,
					CU_FALSE);
		CU_assertImplementation(check_tolerance(cases[i].target, cases[i].source, cases[i].tolerance, 100000) ==
					    cases[i].certified,
					__LINE__,
					cases[i].name,
					__FILE__,
					__func__,
					CU_FALSE);
	}
}

typedef struct {
	const char *source, *target;
	double within, outside;
} tolerance_case;

static void
check_capsules(const tolerance_case *cases, size_t count)
{
	for (size_t i = 0; i < count; ++i)
	{
		const tolerance_case *c = &cases[i];
		CU_assertImplementation(check_tolerance(c->source, c->target, c->within, 100000),
					__LINE__,
					c->target,
					__FILE__,
					__func__,
					CU_FALSE);
		CU_ASSERT_FALSE(check_tolerance(c->source, c->target, c->outside, 100000));
	}
}

/* Swap the remaining components into each position and independently
 * reverse each line. The caller owns the geometries in their initial order. */
static void
check_orders(LWGEOM *line, LWCOLLECTION *parts, uint32_t pos, double radius, uint64_t budget, bool expected)
{
	if (pos == parts->ngeoms)
	{
		LWGEOM *multi = lwcollection_as_lwgeom(parts);
		for (uint32_t i = 0; i < 2; ++i)
		{
			CU_ASSERT_EQUAL(_lwt_LineworkWithinTolerance(line, multi, radius, budget), expected);
			CU_ASSERT_EQUAL(_lwt_LineworkWithinTolerance(multi, line, radius, budget), expected);
			lwgeom_reverse_in_place(line);
		}
		return;
	}
	LWGEOM **items = parts->geoms;
	for (uint32_t i = pos; i < parts->ngeoms; ++i)
	{
		LWGEOM *item = items[i];
		items[i] = items[pos];
		items[pos] = item;
		for (uint32_t j = 0; j < 2; ++j)
		{
			check_orders(line, parts, pos + 1, radius, budget, expected);
			lwgeom_reverse_in_place(item);
		}
		items[pos] = items[i];
		items[i] = item;
	}
}

static void
test_linework_tolerance_disjoint(void)
{
	/* The two end disks meet at x=2, or at x=1 and x=3 for three pieces. */
	const tolerance_case cases[] = {
	    {"LINESTRING(0 0,4 0)", "MULTILINESTRING((0 0,1 0),(3 0,4 0))", 1.1, 0.99},
	    {"LINESTRING(0 0,4 0)", "MULTILINESTRING((4 0,2.25 0),(1.75 0,0 0))", 0.3, 0.24},
	    {"LINESTRING(0 0,4 0)", "MULTILINESTRING((0 0,0.75 0),(1.25 0,2.75 0),(3.25 0,4 0))", 0.26, 0.2}};
	check_capsules(cases, sizeof(cases) / sizeof(cases[0]));

	/* Raising the left piece even this little opens a gap at x=6
	 * narrower than the bisection grid. Equal distances alone do not
	 * certify that the two end caps meet. */
	const char *axis = "LINESTRING(0 0,11 0)";
	CU_ASSERT_TRUE(check_tolerance(axis, "MULTILINESTRING((0 0,1 0),(10 3,11 3))", 5, UINT64_MAX));
	CU_ASSERT_FALSE(check_tolerance(axis, "MULTILINESTRING((0 1e-40,1 1e-40),(10 3,11 3))", 5, UINT64_MAX));

	/* At radius 5 the left cap extends 3 units and the right cap 4.
	 * Moving the left endpoint either side of zero changes the contact
	 * at x=3 to a narrow overlap or a gap. */
	const char *base = "LINESTRING(-1 0,8 0)";
	CU_ASSERT_TRUE(check_tolerance(base, "MULTILINESTRING((-1 4,1e-40 4),(7 3,8 3))", 5, 100000));
	CU_ASSERT_FALSE(check_tolerance(base, "MULTILINESTRING((-1 4,-1e-40 4),(7 3,8 3))", 5, 100000));

	/* Unequal ULPs at the two projections can move the only common witness. */
	const struct {
		const char *line, *pieces;
		double radius;
	} tangent[] = {
	    {"LINESTRING(0 0,4 0)", "MULTILINESTRING((0 0,1 0),(3 0,4 0))", 1},
	    {"LINESTRING(0 0,7 0)", "MULTILINESTRING((0 0,1 0),(3 0,4 0),(6 0,7 0))", 1},
	    {"LINESTRING(0 0,5 0)", "MULTILINESTRING((5 0,1.25 0),(0.25 0,0 0))", 0.5},
	    {"LINESTRING(0 0,4 0)", "MULTILINESTRING((0 0,0.5 0),(1.5 0,2.5 0),(3.5 0,4 0))", 0.5},
	    {"LINESTRING(0 0,1 0)", "MULTILINESTRING((0 0,0.375 0),(0.625 0,1 0))", 0.125},
	    {"LINESTRING(0 0,3 0)", "MULTILINESTRING((0 0,0.25 0),(0.5 0,1 0),(1.25 0,3 0))", 0.125},
	    /* Unequal offsets leave a single common point at x=4. Its
	     * parameter 4/9 need not occur among the bisection probes. */
	    {"LINESTRING(0 0,9 0)", "MULTILINESTRING((0 4,1 4),(8 3,9 3))", 5},
	    /* The extra piece projects farther along the source, but its
	     * capsule ends before x=4. The same two end caps still meet. */
	    {"LINESTRING(0 0,9 0)", "MULTILINESTRING((0 4,1 4),(8 3,9 3),(0 4.875,2 4.875))", 5},
	    /* Distinct original ends share a sampled high or low bound. */
	    {"LINESTRING(0 0,10 0)", "MULTILINESTRING((0 0,5 0),(6.000000000000001 0,10 0),(6 0,10 0))", 0.5},
	    {"LINESTRING(0 0,-10 0)", "MULTILINESTRING((0 0,-5 0),(-6.000000000000001 0,-10 0),(-6 0,-10 0))", 0.5},
	    {"LINESTRING(0 0,9 0)", "MULTILINESTRING((0 0,6.9999999999999991 0),(0 0,7 0),(8 0,9 0))", 0.5},
	    {"LINESTRING(0 0,9 0)", "MULTILINESTRING((0 0,6.9999999999999991 0),(1 0,7 0),(8 0,9 0),(1 0,7 0))", 0.5}};
	for (size_t i = 0; i < sizeof(tangent) / sizeof(tangent[0]); ++i)
	{
		double r = tangent[i].radius;
		CU_ASSERT_TRUE(check_tolerance(tangent[i].line, tangent[i].pieces, r, UINT64_MAX));
		CU_ASSERT_FALSE(check_tolerance(tangent[i].line, tangent[i].pieces, nextafter(r, 0), UINT64_MAX));
		LWGEOM *line = lwgeom_from_wkt(tangent[i].line, LW_PARSER_CHECK_NONE);
		LWGEOM *multi = lwgeom_from_wkt(tangent[i].pieces, LW_PARSER_CHECK_NONE);
		check_orders(line, lwgeom_as_lwcollection(multi), 0, r, UINT64_MAX, true);
		check_orders(line, lwgeom_as_lwcollection(multi), 0, nextafter(r, 0), UINT64_MAX, false);
		lwgeom_free(multi);
		lwgeom_free(line);
	}
}

/* At x=3 the caps about (-1,3) and (6,4) just meet the axis.
 * The third cap covers a nearby probe but ends 1e-22 too early.
 * In the last case (6,4) is inside the segment on 3x + 4y = 34. */
static void
test_linework_tolerance_contacts(void)
{
	const char *offset[] = {"-1e-40", "0", "1e-40"};
	for (size_t i = 0; i < sizeof(offset) / sizeof(*offset); ++i)
	{
		char line[80], pieces[100];
		snprintf(line, sizeof(line), "LINESTRING(-2 %s,7 %s)", offset[i], offset[i]);
		const char *pair = "MULTILINESTRING((-2 3,-1 3),(6 4,7 4))";
		const char *extra = "MULTILINESTRING((-2 3,-1 3),(6 4,7 4),(-2 4,-1e-22 4))";
		CU_ASSERT_EQUAL(check_tolerance(line, pair, 5, 100000), i != 0);
		CU_ASSERT_EQUAL(check_tolerance(line, extra, 5, 100000), i != 0);
		CU_ASSERT_EQUAL(check_tolerance(extra, line, 5, UINT64_MAX), i != 0);

		snprintf(pieces, sizeof(pieces), "MULTILINESTRING((-1 4,%s 4),(5 4.75,11 0.25))", offset[i]);
		const char *axis = "LINESTRING(-1 0,11 0)";
		CU_ASSERT_EQUAL(check_tolerance(axis, pieces, 5, 100000), i != 0);
		CU_ASSERT_EQUAL(check_tolerance(pieces, axis, 5, UINT64_MAX), i != 0);

		/* The nearest point switches from the endpoint to the
		 * interior of the sloping segment at the contact itself. */
		snprintf(line, sizeof(line), "LINESTRING(-2 %s,11 %s)", offset[i], offset[i]);
		const char *join = "MULTILINESTRING((-2 3,-1 3),(6 4,11 0.25))";
		CU_ASSERT_EQUAL(check_tolerance(line, join, 5, 100000), i != 0);
		CU_ASSERT_EQUAL(check_tolerance(join, line, 5, UINT64_MAX), i != 0);
	}
}

static void
test_linework_tolerance_crossings(void)
{
	/* Only the transverse segment covers the origin. At x=+/-0.5
	 * both it and the nearest horizontal piece are within 0.51. */
	const tolerance_case cases[] = {{"MULTILINESTRING((-4 0,4 0),(-1 -2,1 2))",
					 "MULTILINESTRING((-4 0,-1 0),(1 0,4 0),(-1 -2,1 2))",
					 0.51,
					 0.4},
					{"MULTILINESTRING((-4 0,4 0),(1 -3,-1 3))",
					 "MULTILINESTRING((1 -3,-1 3),(-4 0,-1 0),(1 0,4 0))",
					 0.51,
					 0.4},
					{"MULTILINESTRING((-2 -5,2 5),(-4 0,4 0))",
					 "MULTILINESTRING((4 0,1 0),(2 5,-2 -5),(-1 0,-4 0))",
					 0.51,
					 0.4}};
	check_capsules(cases, sizeof(cases) / sizeof(cases[0]));
}

static void
test_linework_tolerance_reentry(void)
{
	/* Opposite offsets put the farthest point halfway across the gap.
	 * The squared distances there are 5, 2 and 1.25 respectively. */
	const tolerance_case cases[] = {
	    {"LINESTRING(0 0,8 0)", "MULTILINESTRING((0 1,2 1),(6 -1,8 -1))", 2.25, 2.2},
	    {"LINESTRING(0 0,7 0)", "MULTILINESTRING((0 1,2 1),(4 -1,7 -1))", 1.42, 1.4},
	    {"LINESTRING(0 0,6 0)", "MULTILINESTRING((5 0.5,6 0.5),(0 -0.5,3 -0.5))", 1.12, 1.1}};
	check_capsules(cases, sizeof(cases) / sizeof(cases[0]));
}

static void
test_linework_tolerance_independent(void)
{
	/* Capsules overlap on the last source edge at t=1/15,
	 * the middle target edge at t=1/4 and the last source edge at t=1/10. */
	const tolerance_case cases[] = {
	    {"LINESTRING(-3 -3,8 5,5 7)", "LINESTRING(-2 2,2 -2,-6 6,-4 -8,8 -4)", 9.15, 9},
	    {"LINESTRING(-7 0,-1 -4,2 5,4 -8,3 -7)", "LINESTRING(-1 -1,-8 8,6 5,7 -5)", 8.5, 8},
	    {"LINESTRING(2 6,-2 -3,-2 7,8 8)", "LINESTRING(3 -8,3 -3,6 1,-5 -7,-2 -2)", 9.2, 9}};
	check_capsules(cases, sizeof(cases) / sizeof(cases[0]));
}

static void
test_linework_tolerance_exact_thresholds(void)
{
	const char *a = "LINESTRING(0 0,4 0)", *b = "LINESTRING(0 0.5,4 0.5)";
	CU_ASSERT_TRUE(check_tolerance(a, b, 0.5, 2));
	CU_ASSERT_FALSE(check_tolerance(a, "MULTILINESTRING((0 0,1 0),(2 0,4 0))", nextafter(0.5, 0), 100000));
	CU_ASSERT_FALSE(check_tolerance(a, b, nextafter(0.5, 0), 2));
	CU_ASSERT_FALSE(check_tolerance(a, b, NAN, 2));
	CU_ASSERT_FALSE(check_tolerance(a, b, INFINITY, 2));
	CU_ASSERT_FALSE(check_tolerance(a, b, -1, 2));

	/* Exact rationals retain distances whose squares underflow as doubles. */
	CU_ASSERT_TRUE(check_tolerance("LINESTRING(0 0,1e-300 0)",
				       "LINESTRING(0 4.9406564584124654e-324,1e-300 4.9406564584124654e-324)",
				       nextafter(0, 1),
				       2));
	CU_ASSERT_FALSE(check_tolerance(
	    "LINESTRING(0 0,1e-300 0)", "LINESTRING(0 4.9406564584124654e-324,1e-300 4.9406564584124654e-324)", 0, 2));
}

static void
test_linework_tolerance_budget(void)
{
	const char *a = "LINESTRING(0 0,4 0)", *b = "LINESTRING(0 0.25,4 0.25)";
	CU_ASSERT_FALSE(check_tolerance(a, b, 0.5, 0));
	CU_ASSERT_FALSE(check_tolerance(a, b, 0.5, 1));
	CU_ASSERT_TRUE(check_tolerance(a, b, 0.5, 2));
	CU_ASSERT_TRUE(check_tolerance("LINESTRING EMPTY", "MULTILINESTRING EMPTY", 0, 0));

	/* Two pairs and a midpoint test on each side of the gap, then
	 * two pairs for the reverse direction. */
	const char *split = "MULTILINESTRING((0 0,1 0),(3 0,4 0))";
	CU_ASSERT_FALSE(check_tolerance(a, split, 1.1, 2));
	CU_ASSERT_FALSE(check_tolerance(a, split, 1.1, 5));
	CU_ASSERT_TRUE(check_tolerance(a, split, 1.1, 6));
	/* Four segment pairs, 65 probes on both sides, four distances
	 * for the contact probe and two to verify the resulting witness. */
	const char *axis = "LINESTRING(0 0,9 0)", *caps = "MULTILINESTRING((0 4,1 4),(8 3,9 3))";
	CU_ASSERT_FALSE(check_tolerance(axis, caps, 5, 139));
	CU_ASSERT_TRUE(check_tolerance(axis, caps, 5, 140));
	/* The three ordinary pairs leave no budget for the crossing. */
	CU_ASSERT_FALSE(check_tolerance(
	    "MULTILINESTRING((-4 0,4 0),(-1 -2,1 2))", "MULTILINESTRING((-4 0,-1 0),(1 0,4 0),(-1 -2,1 2))", 0.51, 3));

	POINTARRAY *points = ptarray_construct(false, false, 1000);
	for (uint32_t i = 0; i < points->npoints; ++i)
	{
		POINT4D vertex = {i, i % 2, 0, 0};
		ptarray_set_point4d(points, i, &vertex);
	}
	LWGEOM *line = lwline_as_lwgeom(lwline_construct(0, NULL, points));
	LWGEOM *trial = lwgeom_reverse(line);
	CU_ASSERT_TRUE(_lwt_LineworkWithinTolerance(line, trial, 0.5, 100000));
	CU_ASSERT_FALSE(_lwt_LineworkWithinTolerance(line, trial, 0.5, 1000));
	lwgeom_free(trial);
	lwgeom_free(line);

	/* The split copies consume the entire union allowance. In reverse,
	 * the short piece is discarded as soon as a full match is found. */
	LWGEOM *whole = lwgeom_from_wkt("LINESTRING(0 0,2 0)", LW_PARSER_CHECK_NONE);
	LWGEOM *part = lwgeom_from_wkt("LINESTRING(0 0,0.5 0)", LW_PARSER_CHECK_NONE);
	LWGEOM *halves = lwgeom_from_wkt("LINESTRING(0 0,1 0,2 0)", LW_PARSER_CHECK_NONE);
	LWGEOM *copies[65], *pieces[] = {halves, halves, halves, halves};
	for (uint32_t i = 0; i < 64; ++i)
		copies[i] = whole;
	copies[64] = part;
	LWCOLLECTION coarse = {.type = MULTILINETYPE, .ngeoms = 65, .geoms = copies};
	LWCOLLECTION fine = {.type = MULTILINETYPE, .ngeoms = 4, .geoms = pieces};
	LWGEOM *first = lwcollection_as_lwgeom(&coarse), *second = lwcollection_as_lwgeom(&fine);
	CU_ASSERT_TRUE(_lwt_LineworkWithinTolerance(first, second, 0.125, UINT64_MAX));
	CU_ASSERT_TRUE(_lwt_LineworkWithinTolerance(second, first, 0.125, UINT64_MAX));
	lwgeom_free(halves);
	lwgeom_free(part);
	lwgeom_free(whole);
}

static void
test_linework_tolerance_endpoints(void)
{
	const char *forward = "LINESTRING(1 0,0.1 0)", *reverse = "LINESTRING(0.1 0,1 0)";
	CU_ASSERT_TRUE(check_tolerance(forward, forward, 0, 2));
	CU_ASSERT_FALSE(check_tolerance(forward, "MULTILINESTRING((1 0,0.8 0),(0.2 0,0.1 0))", 0.25, 100000));
	CU_ASSERT_TRUE(check_tolerance(reverse, reverse, 0, 2));
	CU_ASSERT_FALSE(check_tolerance(reverse, "LINESTRING(0.1 0,0.9 0)", 0.05, 2));
}

/* liblwgeom also treats a line without a point array as empty. */
static void
test_linework_tolerance_null_points(void)
{
	LWLINE empty = {.type = LINETYPE};
	LWGEOM *line = lwgeom_from_wkt("LINESTRING(0 0,1 0)", LW_PARSER_CHECK_NONE);
	CU_ASSERT_TRUE(_lwt_LineworkWithinTolerance((LWGEOM *)&empty, (LWGEOM *)&empty, 0, 1));
	CU_ASSERT_FALSE(_lwt_LineworkWithinTolerance((LWGEOM *)&empty, line, 1, 16));
	CU_ASSERT_FALSE(_lwt_LineworkWithinTolerance(line, (LWGEOM *)&empty, 1, 16));
	LWGEOM *parts = lwgeom_from_wkt("MULTILINESTRING((0 0,0.25 0),(0.75 0,1 0))", LW_PARSER_CHECK_NONE);
	LWGEOM *items[] = {lwline_as_lwgeom(&empty), parts};
	LWCOLLECTION collection = {.type = COLLECTIONTYPE, .ngeoms = 2, .geoms = items};
	CU_ASSERT_FALSE(_lwt_LineworkWithinTolerance(line, lwcollection_as_lwgeom(&collection), 0, 16));
	lwgeom_free(parts);
	lwgeom_free(line);
}

static void
test_linework_tolerance_empty(void)
{
	const char *empty = "GEOMETRYCOLLECTION(MULTILINESTRING EMPTY,LINESTRING EMPTY)";
	const char *point = "LINESTRING(1 1)";
	CU_ASSERT_TRUE(check_tolerance(empty, "LINESTRING EMPTY", 0, 0));
	CU_ASSERT_FALSE(check_tolerance("LINESTRING(0 0,1 0)", "MULTILINESTRING((0 0,0 0),EMPTY,(1 0,1 0))", 0, 16));
	CU_ASSERT_FALSE(check_tolerance(empty, empty, -1, 0));
	CU_ASSERT_FALSE(check_tolerance(empty, empty, NAN, 0));
	CU_ASSERT_FALSE(check_tolerance(empty, "POINT EMPTY", 1, 0));
	CU_ASSERT_FALSE(check_tolerance(point, empty, 1, 2));
	CU_ASSERT_FALSE(check_tolerance(empty, point, 1, 2));
	lwgeom_request_interrupt();
	bool certified = check_tolerance(empty, empty, 0, 0);
	lwgeom_cancel_interrupt();
	CU_ASSERT_FALSE(certified);
}

static void
test_linework_tolerance_scan(void)
{
	/* Each segment meets at most its predecessor before its match, in either direction. */
	const uint32_t n = 1000;
	POINTARRAY *points = ptarray_construct(false, false, n + 1);
	for (uint32_t i = 0; i <= n; i++)
	{
		POINT4D vertex = {0, i, 0, 0};
		ptarray_set_point4d(points, i, &vertex);
	}
	LWGEOM *line = lwline_as_lwgeom(lwline_construct(0, NULL, points));
	LWGEOM *trial = lwgeom_reverse(line);
	CU_ASSERT_TRUE(_lwt_LineworkWithinTolerance(line, trial, 0, 4 * n));
	lwgeom_free(trial);
	lwgeom_free(line);

	/* The first segment overlaps the second in X only. Only the four matching pairs count. */
	const char *parallel = "MULTILINESTRING((0 0,10 0),(1 1,11 1))";
	CU_ASSERT_FALSE(check_tolerance(parallel, parallel, 0, 3));
	CU_ASSERT_TRUE(check_tolerance(parallel, parallel, 0, 4));
	const char *swapped = "MULTILINESTRING((1 1,11 1),(0 0,10 0))";
	CU_ASSERT_TRUE(check_tolerance(parallel, swapped, 0, 4));

	/* Overlapping boxes cannot change which pairs fit in the budget. */
	const char *joined = "MULTILINESTRING((0 0,1 0),(1 0,2 0))";
	const char *backwards = "MULTILINESTRING((2 0,1 0),(0 0,1 0))";
	CU_ASSERT_TRUE(check_tolerance(joined, backwards, 0, 4));
	CU_ASSERT_TRUE(check_tolerance(backwards, joined, 0, 4));

	/* Three disjoint segments need one match each in both directions. */
	parallel = "MULTILINESTRING((0 0,10 0),(1 1,11 1),(2 2,12 2))";
	CU_ASSERT_FALSE(check_tolerance(parallel, parallel, 0, 5));
	CU_ASSERT_TRUE(check_tolerance(parallel, parallel, 0, 6));
}

/* Use a private, reproducible stream independent of the other suites. */
static uint32_t
tolerance_random(uint32_t *seed)
{
	*seed = *seed * 1664525u + 1013904223u;
	return *seed >> 8;
}

enum shape
{
	SQUARE,
	ELL,
	TURN,
	COMB,
	ZIGZAG,
	STAIR,
	CIRCLE,
	SPIRAL,
	STRAIGHT,
	WALK
};
static const char *shape_names[] =
    {"square", "L", "U", "comb", "zigzag", "staircase", "circle", "spiral", "straight", "walk"};

static LWGEOM *
tolerance_shape(enum shape shape, uint32_t n, bool split, bool move)
{
	uint32_t seed = 12345;
	POINTARRAY *points = ptarray_construct(false, false, n + split);
	POINT4D p = {0}, prev = {0};
	uint32_t side = (n - 1) / 4;
	for (uint32_t i = 0, j = 0; i < n; ++i)
	{
		double angle = 2 * M_PI * i / (n - 1);
		switch (shape)
		{
		case SQUARE:
			if (i <= side)
				p.x = i;
			else if (i <= 2 * side)
				p.y = i - side;
			else if (i <= 3 * side)
				p.x = 3 * side - i;
			else
				p.y = (double)side * (n - 1 - i) / (n - 1 - 3 * side);
			break;
		case ELL:
			if (i < n / 2)
				p.x = i;
			else
			{
				size_t off = i - n / 2 + 1;
				p.y = (double)off;
			}
			break;
		case TURN:
			if (i < n / 2)
				p.y = i;
			else
			{
				p.x = 1;
				p.y = n - 1 - i;
			}
			break;
		case COMB: {
			size_t q = i / 3;
			p.x = (double)q;
			p.y = i % 3 == 1;
			break;
		}
		case ZIGZAG:
			p.x = 1202 * (i % 2);
			p.y = 2 * i;
			break;
		case STAIR: {
			size_t qx = (i + 1) / 2;
			size_t qy = i / 2;
			p.x = (double)qx;
			p.y = (double)qy;
			break;
		}
		case CIRCLE:
			p.x = n * cos(angle);
			p.y = i + 1 == n ? 0 : n * sin(angle);
			break;
		case SPIRAL:
			p.x = (10 + 0.01 * i) * cos(0.1 * i);
			p.y = (10 + 0.01 * i) * sin(0.1 * i);
			break;
		case STRAIGHT:
			p.x = i;
			break;
		case WALK:
			if (i)
			{
				double bearing = 2 * M_PI * tolerance_random(&seed) / 16777216;
				p.x += cos(bearing);
				p.y += sin(bearing);
			}
			break;
		}
		POINT4D vertex = p;
		if (i == n / 2)
		{
			if (split)
			{
				POINT4D mid = {(prev.x + p.x) / 2, (prev.y + p.y) / 2, 0, 0};
				ptarray_set_point4d(points, j++, &mid);
			}
			if (move)
				vertex.x += 0.0625;
		}
		ptarray_set_point4d(points, j++, &vertex);
		prev = p;
	}
	return lwline_as_lwgeom(lwline_construct(0, NULL, points));
}

static void
test_linework_tolerance_shapes(void)
{
	/* A chord adds no vertex to the boundary of the square. */
	CU_ASSERT_FALSE(
	    check_tolerance("LINESTRING(0 0,2 0,2 2,0 2,0 0)", "LINESTRING(0 0,2 0,2 2,0 2,0 0,2 2)", 0.9, 100000));
	const uint32_t sizes[] = {402, 10002, 100002};
	const char *slow = getenv("LWGEOM_CUNIT_SLOW");
	const uint32_t count = slow && strcmp(slow, "1") == 0 ? 3 : 1;
	for (enum shape shape = SQUARE; shape <= WALK; ++shape)
	{
		for (uint32_t i = 0; i < count; ++i)
		{
			uint32_t n = sizes[i];
			LWGEOM *a = tolerance_shape(shape, n, false, false);
			for (uint32_t variant = 0; variant < 3; ++variant)
			{
				bool split = variant == 1;
				LWGEOM *b = tolerance_shape(shape, n, split, variant == 2);
				uint64_t budget = 8 * (2 * (n - 1) + split);
				bool certified = _lwt_LineworkWithinTolerance(a, b, 0.125, FP_MAX(100000, budget));
				CU_assertImplementation(
				    certified, __LINE__, shape_names[shape], __FILE__, __func__, CU_FALSE);
				/* The central vertex moves perpendicular to the vertical leg. */
				if (shape == ELL && variant == 2)
					CU_ASSERT_FALSE(_lwt_LineworkWithinTolerance(a, b, 0.05, 1000000));
				lwgeom_free(b);
			}
			lwgeom_free(a);
		}
	}
}

static void
test_linework_tolerance_partitions(void)
{
	const uint32_t lengths[] = {3, 5, 7, 10, 1000000007};
	const double origins[] = {0, 1e7, 1e-7};
	for (uint32_t i = 0; i < 5; ++i)
	{
		for (uint32_t j = 0; j < 3; ++j)
		{
			double x = origins[j];
			char line[128], split[256];
			snprintf(line, sizeof(line), "LINESTRING(%.17g 0,%.17g 0)", x, x + lengths[i]);
			snprintf(split,
				 sizeof(split),
				 "LINESTRING(%.17g 0,%.17g 0,%.17g 0,%.17g 0)",
				 x,
				 x + (lengths[i] - 2),
				 x + (lengths[i] - 1),
				 x + lengths[i]);
			CU_assertImplementation(
			    check_tolerance(line, split, 0, 100000), __LINE__, split, __FILE__, __func__, CU_FALSE);
			snprintf(split,
				 sizeof(split),
				 "MULTILINESTRING((%.17g 0,%.17g 0),(%.17g 0,%.17g 0))",
				 x,
				 x + (lengths[i] - 2),
				 x + (lengths[i] - 1),
				 x + lengths[i]);
			CU_ASSERT_FALSE(check_tolerance(line, split, 0.49, 100000));
		}
	}
}

static void
test_linework_tolerance_parallels(void)
{
	CU_ASSERT_FALSE(check_tolerance("LINESTRING(0 0,4 0)", "MULTILINESTRING((0 1,1 1),(3 1,4 1))", 1, 100000));
	const double distances[] = {0.1, 0.125, 1e-9};
	/* Translate along X so the binary64 separation in Y stays exactly d. */
	for (uint32_t i = 0; i < 3; ++i)
	{
		double d = distances[i];
		for (uint32_t j = 0; j < 2; ++j)
		{
			double x = j ? 1e7 : 0;
			char line[128], parallel[256], split[256];
			snprintf(line, sizeof(line), "LINESTRING(%.17g 0,%.17g 0)", x, x + 1.7);
			snprintf(parallel, sizeof(parallel), "LINESTRING(%.17g %.17g,%.17g %.17g)", x, d, x + 1.7, d);
			snprintf(split,
				 sizeof(split),
				 "LINESTRING(%.17g %.17g,%.17g %.17g,%.17g %.17g)",
				 x,
				 d,
				 x + 0.85,
				 d,
				 x + 1.7,
				 d);
			CU_ASSERT_TRUE(check_tolerance(line, parallel, d, 100000));
			CU_assertImplementation(
			    check_tolerance(line, split, d, 100000), __LINE__, split, __FILE__, __func__, CU_FALSE);
			CU_ASSERT_FALSE(check_tolerance(line, parallel, nextafter(d, 0), 100000));
			CU_ASSERT_FALSE(check_tolerance(line, split, nextafter(d, 0), 100000));
		}
	}
}

/* The reference works on the integer lattice before dyadic scaling.
 * For a source AB all projections have the same denominator |B-A|^2.
 * Coordinate differences are at most 80, so the denominator is <= 12800
 * and even the squared scaled cross product fits in int64_t. */
typedef struct {
	int64_t x, y;
} lattice_point;

static bool
lattice_within(lattice_point a, lattice_point b, int64_t x, int64_t y, int64_t den, int64_t radius)
{
	int64_t dx = b.x - a.x, dy = b.y - a.y;
	x -= den * a.x;
	y -= den * a.y;
	int64_t dot = dx * x + dy * y;
	int64_t length2 = dx * dx + dy * dy;
	int64_t limit = radius * radius * den * den;
	if (dot > 0 && dot < den * length2)
	{
		int64_t cross = dx * y - dy * x;
		return cross * cross <= limit * length2;
	}
	if (dot > 0)
	{
		x -= den * dx;
		y -= den * dy;
	}
	return x * x + y * y <= limit;
}

/* Brute-force union by repeated scans, independent of the tree, sort and GMP.
 * On this corpus one line is straight and the other spans it in projection.
 * A vertex outside the strip disproves coverage. Otherwise successive
 * projected vertices cover the straight line and convexity covers the bends. */
static bool
lattice_covers(const lattice_point *source, uint32_t n, const lattice_point *target, uint32_t m, int64_t radius)
{
	for (uint32_t i = 1; i < n; ++i)
	{
		lattice_point a = source[i - 1], b = source[i];
		int64_t dx = b.x - a.x, dy = b.y - a.y;
		int64_t den = dx * dx + dy * dy;
		if (!den)
			den = 1;
		int64_t end = 0;
		while (end < den)
		{
			int64_t previous = end;
			for (uint32_t j = 1; j < m; ++j)
			{
				int64_t lo = den, hi = 0;
				int64_t samples[4] = {0, den};
				for (uint32_t k = 0; k < 2; ++k)
				{
					lattice_point p = target[j - 1 + k];
					samples[k + 2] = (p.x - a.x) * dx + (p.y - a.y) * dy;
				}
				for (uint32_t k = 0; k < 4; ++k)
				{
					int64_t t = samples[k];
					if (t >= 0 && t <= den &&
					    lattice_within(target[j - 1],
							   target[j],
							   den * a.x + t * dx,
							   den * a.y + t * dy,
							   den,
							   radius))
					{
						lo = FP_MIN(lo, t);
						hi = FP_MAX(hi, t);
					}
				}
				if (lo <= end && hi > end)
					end = hi;
			}
			if (previous == end)
				return false;
		}
	}
	return true;
}

static LWGEOM *
lattice_line(const lattice_point *p, uint32_t n, double scale)
{
	POINTARRAY *points = ptarray_construct(false, false, n);
	for (uint32_t i = 0; i < n; ++i)
	{
		POINT4D vertex = {scale * p[i].x, scale * p[i].y, 0, 0};
		ptarray_set_point4d(points, i, &vertex);
	}
	return lwline_as_lwgeom(lwline_construct(0, NULL, points));
}

/* A diagonal overlaps every box on the horizontal leg. Only the
 * corner itself is shared. In the second case the diagonal covers
 * the missing unit interval together with the two adjacent disks. */
static void
test_linework_tolerance_subdivisions(void)
{
	const uint32_t sizes[] = {129, 187, 230, 2052};
	for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i)
	{
		uint32_t n = sizes[i];
		lattice_point corner[] = {{0, n == 187 ? 100 : 1000}, {n - 1, 0}, {0, 0}};
		LWGEOM *coarse = lattice_line(corner, 3, 1);
		LWGEOM *fine = tolerance_shape(STRAIGHT, n, false, false);
		POINT4D top = {0, corner[0].y, 0, 0};
		ptarray_append_point(lwgeom_as_lwline(fine)->points, &top, false);
		for (uint32_t order = 0; order < 2; ++order)
		{
			CU_ASSERT_TRUE(_lwt_LineworkWithinTolerance(coarse, fine, 0, UINT64_MAX));
			CU_ASSERT_TRUE(_lwt_LineworkWithinTolerance(coarse, fine, 0, 100000));
			lwgeom_reverse_in_place(fine);
		}
		if (n == 2052)
		{
			/* A shallow diagonal yields many partial witnesses before
			 * a single segment covers the whole source. */
			top.y = 0.25;
			ptarray_set_point4d(lwgeom_as_lwline(coarse)->points, 0, &top);
			ptarray_set_point4d(lwgeom_as_lwline(fine)->points, n, &top);
			CU_ASSERT_TRUE(_lwt_LineworkWithinTolerance(coarse, fine, 0.15, UINT64_MAX));
		}
		lwgeom_free(coarse);
		lwgeom_free(fine);

		uint32_t gap = n / 2;
		lattice_point tick[] = {{2 * gap - 3, -4}, {2 * gap + 5, 4}};
		lattice_point ends[] = {{0, 0}, {n, 0}};
		LWGEOM *whole[] = {lattice_line(ends, 2, 1), lattice_line(tick, 2, 0.5)};
		LWCOLLECTION source = {.type = MULTILINETYPE, .ngeoms = 2, .geoms = whole};
		LWGEOM *pieces[] = {tolerance_shape(STRAIGHT, gap + 1, false, false),
				    tolerance_shape(STRAIGHT, n - gap, false, false),
				    lwgeom_clone_deep(whole[1])};
		AFFINE shift = {.afac = 1, .efac = 1, .xoff = gap + 1};
		lwgeom_affine(pieces[1], &shift);
		LWCOLLECTION target = {.type = MULTILINETYPE, .ngeoms = 3, .geoms = pieces};
		for (uint32_t order = 0; order < 2; ++order)
		{
			LWGEOM *a = lwcollection_as_lwgeom(&source), *b = lwcollection_as_lwgeom(&target);
			CU_ASSERT_TRUE(_lwt_LineworkWithinTolerance(a, b, 0.4, UINT64_MAX));
			CU_ASSERT_TRUE(_lwt_LineworkWithinTolerance(a, b, 0.4, 100000));
			CU_ASSERT_FALSE(_lwt_LineworkWithinTolerance(a, b, 0.2, UINT64_MAX));
			lwgeom_reverse_in_place(b);
		}
		for (uint32_t j = 0; j < 3; ++j)
			lwgeom_free(pieces[j]);
		lwgeom_free(whole[0]);
		lwgeom_free(whole[1]);
	}

	const char *slow = getenv("LWGEOM_CUNIT_SLOW");
	if (slow && strcmp(slow, "1") == 0)
	{
		for (uint32_t n = 2; n <= 5000; ++n)
		{
			lattice_point ends[] = {{0, 0}, {n, 0}};
			LWGEOM *line = lattice_line(ends, 2, 1);
			LWGEOM *split = tolerance_shape(STRAIGHT, n + 1, false, false);
			CU_ASSERT_TRUE(_lwt_LineworkWithinTolerance(line, split, 0, UINT64_MAX));
			lwgeom_free(split);
			lwgeom_free(line);
		}
	}
}

static void
test_linework_tolerance_reference(void)
{
	uint32_t seed = 1340;
	for (uint32_t i = 0; i < 2000; ++i)
	{
		uint32_t length = 3 + tolerance_random(&seed) % 10;
		uint32_t n = 4 + tolerance_random(&seed) % 9;
		double scale = i % 2 ? 0.125 : 1;
		int64_t dx = i % 4 < 2 ? 1 : 3, dy = dx == 1 ? 0 : 4;
		int64_t width = i % 3;
		int64_t radius = width * (dx == 1 ? 1 : 5);
		lattice_point a[] = {{0, 0}, {length * dx, length * dy}}, b[12];
		for (uint32_t j = 0; j < n; ++j)
		{
			int64_t t = j == 0 ? 0 : j == n - 1 ? length : tolerance_random(&seed) % (length + 1);
			int64_t offset = tolerance_random(&seed) % (2 * width + 1) - width;
			if (j == 1)
				offset = width + (i % 5 == 0);
			b[j] = (lattice_point){t * dx - offset * dy, t * dy + offset * dx};
		}
		bool expected = lattice_covers(a, 2, b, n, radius) && lattice_covers(b, n, a, 2, radius);
		CU_ASSERT_EQUAL(expected, i % 5 != 0);
		LWGEOM *line = lattice_line(a, 2, scale);
		LWGEOM *trial = lattice_line(b, n, scale);
		bool certified = _lwt_LineworkWithinTolerance(line, trial, scale * radius, 100000);
		if (certified != expected)
			fprintf(stderr, "seed 1340 case %u expected %d got %d\n", i, expected, certified);
		CU_ASSERT_EQUAL(certified, expected);
		lwgeom_free(line);
		lwgeom_free(trial);

		/* The chord endpoints lie on the target. The midpoint of
		 * the gap is half its width away even with a detour. */
		if (i % 19 == 0)
		{
			int64_t gap = 1 + length % 5;
			lattice_point chord[] = {{0, 0}, {length + gap, 0}};
			lattice_point detour[] = {
			    {0, 0}, {1, 0}, {1, gap}, {1 + gap, gap}, {1 + gap, 0}, {length + gap, 0}};
			line = lattice_line(chord, 2, scale);
			LWGEOM *pieces[] = {lattice_line(detour, 2, scale), lattice_line(detour + 4, 2, scale)};
			LWCOLLECTION multi = {.type = MULTILINETYPE, .ngeoms = 2, .geoms = pieces};
			LWGEOM *parts = lwcollection_as_lwgeom(&multi);
			LWGEOM *bend = lattice_line(detour, 6, scale);
			LWGEOM *joined[] = {line, bend};
			LWCOLLECTION both = {.type = MULTILINETYPE, .ngeoms = 2, .geoms = joined};
			for (uint32_t k = 0; k < 2; ++k)
			{
				double tolerance = scale * gap * (k ? 0.51 : 0.49);
				CU_ASSERT_EQUAL(_lwt_LineworkWithinTolerance(line, parts, tolerance, 100000), k == 1);
				CU_ASSERT_EQUAL(_lwt_LineworkWithinTolerance(
						    lwcollection_as_lwgeom(&both), bend, tolerance, 100000),
						k == 1);
			}
			lwgeom_free(bend);
			lwgeom_free(line);
			lwgeom_free(pieces[0]);
			lwgeom_free(pieces[1]);
		}
	}
}

static void
test_linework_tolerance_all_pairs(void)
{
	uint32_t seed = 321;
	for (uint32_t i = 0; i < 2000; ++i)
	{
		uint32_t n = 2 + tolerance_random(&seed) % 12;
		bool independent = i % 2;
		uint32_t m = independent ? 2 + tolerance_random(&seed) % 12 : n;
		POINTARRAY *a = ptarray_construct(false, false, n);
		POINTARRAY *b = ptarray_construct(false, false, m);
		double scale = i % 4 < 2 ? 1 : 0.25;
		double offset = (1 + tolerance_random(&seed) % 8) * scale;
		double tolerance = i % 3 == 0 ? 0 : i % 3 == 1 ? 0.5 : offset;
		for (uint32_t j = 0; j < n + m; ++j)
		{
			POINT4D p = {
			    scale * (tolerance_random(&seed) % 16), scale * (tolerance_random(&seed) % 16), 0, 0};
			if (j < n)
				ptarray_set_point4d(a, j, &p);
			else
			{
				if (!independent)
				{
					/* Translation attains the exact bound at the extreme X vertex.
					 * Reverse order to exercise the index even at distance zero. */
					getPoint4d_p(a, n + m - 1 - j, &p);
					p.x += tolerance;
				}
				ptarray_set_point4d(b, j - n, &p);
			}
		}
		LWGEOM *source = lwline_as_lwgeom(lwline_construct(0, NULL, a));
		LWGEOM *target = lwline_as_lwgeom(lwline_construct(0, NULL, b));
		bool expected = _lwt_linework_all_pairs(source, target, tolerance);
		CU_ASSERT_EQUAL(_lwt_LineworkWithinTolerance(source, target, tolerance, 100000), expected);
		lwgeom_free(source);
		lwgeom_free(target);
	}
}

static void
test_linework_tolerance_box_limit(void)
{
	/* All boxes overlap. The independent tree limit must stop this
	 * search even with an unlimited rational budget. */
	LWGEOM *lines[2];
	for (uint32_t j = 0; j < 2; ++j)
	{
		POINTARRAY *points = ptarray_construct(false, false, 257);
		for (uint32_t i = 0; i < points->npoints; ++i)
		{
			POINT4D p = {i % 2, j * 0.25, 0, 0};
			ptarray_set_point4d(points, i, &p);
		}
		lines[j] = lwline_as_lwgeom(lwline_construct(0, NULL, points));
	}
	CU_ASSERT_TRUE(_lwt_linework_all_pairs(lines[0], lines[1], 0.5));
	CU_ASSERT_FALSE(_lwt_LineworkWithinTolerance(lines[0], lines[1], 0.5, UINT64_MAX));
	lwgeom_free(lines[0]);
	lwgeom_free(lines[1]);
}

static void
check_dense_orders(LWGEOM *line, LWGEOM **pieces, uint32_t count)
{
	LWCOLLECTION parts = {.type = MULTILINETYPE, .ngeoms = count, .geoms = pieces};
	check_orders(line, &parts, 0, 0, UINT64_MAX, true);
	check_orders(line, &parts, 0, 0, UINT64_MAX - 1, false);
	check_orders(line, &parts, 0, 0.125, UINT64_MAX, false);
}

/* Every full step needs both half steps. The tree alone permits
 * repeated full sorts even though the pair budget is unlimited. */
static void
test_linework_tolerance_dense(void)
{
	const uint32_t sizes[] = {20, 64, 66, 86, 129};
	for (uint32_t k = 0; k < sizeof(sizes) / sizeof(sizes[0]); ++k)
	{
		uint32_t n = sizes[k];
		POINTARRAY *full = ptarray_construct(false, false, n);
		POINTARRAY *half = ptarray_construct(false, false, n);
		for (uint32_t i = 0; i < n; ++i)
		{
			POINT4D a = {2 * (i % 2), 0, 0, 0};
			POINT4D b = {i % 2 ? 1 : i % 4, 0, 0, 0};
			ptarray_set_point4d(full, i, &a);
			ptarray_set_point4d(half, i, &b);
		}
		LWGEOM *line = lwline_as_lwgeom(lwline_construct(0, NULL, full));
		LWGEOM *split = lwline_as_lwgeom(lwline_construct(0, NULL, half));
		CU_ASSERT_TRUE(_lwt_linework_all_pairs(line, split, 0));
		/* Keep the independent work limit even for a huge finite budget
		 * or an unlimited search with a positive tolerance. */
		CU_ASSERT_FALSE(_lwt_LineworkWithinTolerance(line, split, 0, UINT64_MAX - 1));
		CU_ASSERT_FALSE(_lwt_LineworkWithinTolerance(line, split, 0.125, UINT64_MAX));
		CU_ASSERT_TRUE(_lwt_LineworkWithinTolerance(line, split, 0, UINT64_MAX));
		/* Reversing either dense traversal must preserve both the proof
		 * and the bounded work exits. */
		check_dense_orders(line, &split, 1);

		/* Also split the traversal without changing any segment.
		 * Enumerating all four-piece orders is expensive on dense inputs. */
		const char *slow = getenv("LWGEOM_CUNIT_SLOW");
		if (slow && strcmp(slow, "1") == 0)
		{
			LWGEOM *pieces[4];
			for (uint32_t i = 0; i < 4; ++i)
			{
				uint32_t start = i * (n - 1) / 4, end = (i + 1) * (n - 1) / 4;
				POINTARRAY *pa = ptarray_construct_copy_data(
				    false, false, end - start + 1, getPoint_internal(half, start));
				pieces[i] = lwline_as_lwgeom(lwline_construct(0, NULL, pa));
			}
			check_dense_orders(line, pieces, 4);
			for (uint32_t i = 0; i < 4; ++i)
				lwgeom_free(pieces[i]);
		}
		lwgeom_free(line);
		lwgeom_free(split);
	}
}

/* Repeated traversals defeat a bounded pair scan. Include verticals,
 * opposite directions and an isolated point on a segment interior. */
static void
test_linework_tolerance_equality(void)
{
	LWGEOM *path = lwgeom_from_wkt("LINESTRING(0 0,6 4,6 8)", LW_PARSER_CHECK_NONE);
	LWGEOM *split = lwgeom_from_wkt("LINESTRING(6 8,6 5,6 4,3 2,0 0)", LW_PARSER_CHECK_NONE);
	LWGEOM *point = lwgeom_from_wkt("LINESTRING(1.5 1)", LW_PARSER_CHECK_NONE);
	LWGEOM *parts[129];
	for (uint32_t i = 0; i < 128; ++i)
		parts[i] = split;
	parts[128] = point;
	LWCOLLECTION collection = {.type = COLLECTIONTYPE, .ngeoms = 129, .geoms = parts};
	LWGEOM *multi = lwcollection_as_lwgeom(&collection);
	CU_ASSERT_TRUE(_lwt_LineworkWithinTolerance(path, multi, 0, UINT64_MAX));
	CU_ASSERT_TRUE(_lwt_LineworkWithinTolerance(multi, path, 0, UINT64_MAX));
	POINT4D off = {1.5, nextafter(1, 2), 0, 0};
	ptarray_set_point4d(lwgeom_as_lwline(point)->points, 0, &off);
	CU_ASSERT_FALSE(_lwt_LineworkWithinTolerance(path, multi, 0, UINT64_MAX));
	CU_ASSERT_FALSE(
	    check_tolerance("LINESTRING(0 0,2 2)", "MULTILINESTRING((0 0,0.5 0.5),(1 1,2 2))", 0, UINT64_MAX));
	lwgeom_free(path);
	lwgeom_free(split);
	lwgeom_free(point);
}

static uint32_t tolerance_polls, requested_poll;

static void
interrupt_at_poll(void)
{
	if (++tolerance_polls == requested_poll)
		lwgeom_request_interrupt();
}

static void
check_tolerance_interrupt(const LWGEOM *line)
{
	lwgeom_request_interrupt();
	bool certified = _lwt_LineworkWithinTolerance(line, line, 0, UINT64_MAX);
	lwgeom_cancel_interrupt();
	CU_ASSERT_FALSE(certified);

	/* A request can also arrive after work has started. */
	tolerance_polls = 0;
	requested_poll = 2;
	lwinterrupt_callback *saved = lwgeom_register_interrupt_callback(interrupt_at_poll);
	certified = _lwt_LineworkWithinTolerance(line, line, 0, UINT64_MAX);
	lwgeom_register_interrupt_callback(saved);
	lwgeom_cancel_interrupt();
	CU_ASSERT_FALSE(certified);
	CU_ASSERT_EQUAL(tolerance_polls, 2);
	CU_ASSERT_TRUE(_lwt_LineworkWithinTolerance(line, line, 0, UINT64_MAX));
}

static void
test_linework_tolerance_interrupt(void)
{
	/* Cover both widely separated and heavily overlapping segments. */
	const uint32_t n = 4000;
	for (uint32_t overlapping_axes = 1; overlapping_axes <= 2; overlapping_axes++)
	{
		POINTARRAY *points = ptarray_construct(false, false, n + 1);
		for (uint32_t i = 0; i <= n; i++)
		{
			double y = overlapping_axes == 1 ? i : (i % 2 ? -0.5 : 0.5) * i;
			POINT4D vertex = {i % 2 ? n : 0, y, 0, 0};
			ptarray_set_point4d(points, i, &vertex);
		}
		LWGEOM *line = lwline_as_lwgeom(lwline_construct(0, NULL, points));
		check_tolerance_interrupt(line);
		lwgeom_free(line);
	}
}

static void
test_linework_tolerance_split_interrupt(void)
{
	/* A single source segment needs every target interval. Cancel at
	 * each successive poll, including while merging the intervals. */
	LWGEOM *line = lwgeom_from_wkt("LINESTRING(0 0,4096 0)", LW_PARSER_CHECK_NONE);
	LWGEOM *split = tolerance_shape(STRAIGHT, 4097, false, false);
	lwinterrupt_callback *saved = lwgeom_register_interrupt_callback(interrupt_at_poll);
	requested_poll = 0;
	tolerance_polls = 0;
	CU_ASSERT_TRUE(_lwt_LineworkWithinTolerance(line, split, 0, 8192));
	uint32_t polls = tolerance_polls;
	CU_ASSERT_TRUE(polls > 0);
	for (requested_poll = 1; requested_poll <= polls; ++requested_poll)
	{
		tolerance_polls = 0;
		CU_ASSERT_FALSE(_lwt_LineworkWithinTolerance(line, split, 0, 8192));
		CU_ASSERT_EQUAL(tolerance_polls, requested_poll);
	}
	lwgeom_register_interrupt_callback(saved);
	lwgeom_cancel_interrupt();
	lwgeom_free(split);
	lwgeom_free(line);
}

static void
test_linework_tolerance_pending(void)
{
	const char *line = "LINESTRING(0 0,1 1)";
	lwgeom_request_interrupt();
	bool certified = check_tolerance(line, line, 0, 2);
	lwgeom_cancel_interrupt();
	CU_ASSERT_FALSE(certified);
	CU_ASSERT_FALSE(check_tolerance(line, "MULTILINESTRING((0 0,0.25 0.25),(0.75 0.75,1 1))", 0, 16));
	CU_ASSERT_TRUE(check_tolerance(line, line, 0, 2));
}

static void
test_linework_tolerance_collect_interrupt(void)
{
	/* A long line exceeds the cumulative polling interval on its own. */
	POINTARRAY *points = ptarray_construct(false, false, 4097);
	for (uint32_t i = 0; i < points->npoints; i++)
	{
		POINT4D vertex = {i, 0, 0, 0};
		ptarray_set_point4d(points, i, &vertex);
	}
	LWGEOM *line = lwline_as_lwgeom(lwline_construct(0, NULL, points));
	check_tolerance_interrupt(line);
	lwgeom_free(line);

	/* With only empty members, no segment or pair checks can mask a missing poll. */
	LWLINE empty = {.type = LINETYPE};
	LWGEOM *members[4096];
	for (uint32_t i = 0; i < 4096; i++)
		members[i] = lwline_as_lwgeom(&empty);
	LWCOLLECTION collection = {.type = COLLECTIONTYPE, .ngeoms = 4096, .geoms = members};
	check_tolerance_interrupt(lwcollection_as_lwgeom(&collection));

	/* No individual collection reaches the polling interval. */
	collection.ngeoms = 64;
	LWGEOM *groups[64];
	for (uint32_t i = 0; i < 64; ++i)
		groups[i] = lwcollection_as_lwgeom(&collection);
	LWCOLLECTION nested = {.type = COLLECTIONTYPE, .ngeoms = 64, .geoms = groups};
	check_tolerance_interrupt(lwcollection_as_lwgeom(&nested));
}

static void
test_linework_tolerance_storage(void)
{
	/* Exercise the growth ceiling without allocating a gigabyte. */
	size_t limit = LW_MAX_ALLOC_SIZE / (2 * sizeof(mpq_t) + sizeof(const void *));
	CU_ASSERT_EQUAL(_lwt_tolerance_segment_limit(UINT64_MAX), limit);
	CU_ASSERT_EQUAL(_lwt_tolerance_segment_limit(limit + 1), limit);
	CU_ASSERT_EQUAL(_lwt_tolerance_segment_limit(limit - 1), limit - 1);
}

static void
test_linework_tolerance_nested_limit(void)
{
	LWGEOM *line = lwgeom_from_wkt("LINESTRING(0 0,1 0)", LW_PARSER_CHECK_NONE);
	LWGEOM *ends = lwgeom_from_wkt("MULTILINESTRING((0 0,0 0),(1 0,1 0))", LW_PARSER_CHECK_NONE);
	LWGEOM *nested = line;
	for (uint32_t depth = 1; depth <= 65; depth++)
	{
		LWCOLLECTION *outer = lwcollection_construct_empty(COLLECTIONTYPE, SRID_UNKNOWN, false, false);
		nested = lwcollection_as_lwgeom(lwcollection_add_lwgeom(outer, nested));
		if (depth == 64)
		{
			CU_ASSERT_TRUE(_lwt_LineworkWithinTolerance(nested, line, 0, 2));
			CU_ASSERT_FALSE(_lwt_LineworkWithinTolerance(nested, ends, 0, 16));
		}
	}
	CU_ASSERT_FALSE(_lwt_LineworkWithinTolerance(nested, line, 0, 2));
	lwgeom_free(ends);
	lwgeom_free(nested);
}

extern lwallocator lwalloc_var;
extern lwfreeor lwfree_var;
static lwallocator saved_lwalloc, saved_gmp_alloc;
static lwfreeor saved_lwfree;
static uint32_t allocation, refuse_at, live_blocks;
static bool gmp_started, late_lwalloc;
static size_t gmp_live, gmp_bytes;
static void (*saved_gmp_free)(void *, size_t);
static jmp_buf notice_exit;
static void *(*saved_gmp_resize)(void *, size_t, size_t);

static void *
track_gmp_resize(void *ptr, size_t old, size_t size)
{
	gmp_bytes = gmp_bytes - old + size;
	return saved_gmp_resize(ptr, old, size);
}

static void
track_gmp_free(void *ptr, size_t size)
{
	--gmp_live;
	gmp_bytes -= size;
	saved_gmp_free(ptr, size);
}

static void *
track_gmp_alloc(size_t size)
{
	gmp_started = true;
	++gmp_live;
	gmp_bytes += size;
	return saved_gmp_alloc(size);
}

static void *
track_lwalloc(size_t size)
{
	late_lwalloc |= gmp_started;
	if (++allocation == refuse_at)
		return NULL;
	++live_blocks;
	return saved_lwalloc(size);
}

static void
track_lwfree(void *ptr)
{
	if (ptr)
		--live_blocks;
	saved_lwfree(ptr);
}

typedef struct {
	uint32_t key, index;
} TOLERANCE_ITEM;

static int
compare_key(const void *left, const void *right)
{
	const TOLERANCE_ITEM *a = left, *b = right;
	return (a->key > b->key) - (a->key < b->key);
}

static void
test_linework_tolerance_sort(void)
{
	const uint32_t sizes[] = {0, 1, 2, 3, 1000};
	uint32_t seed = 19;
	TOLERANCE_ITEM items[1000], scratch[1000];
	uint32_t keys[1000];
	LWT_TOLERANCE_WORK work = {.scratch = scratch};
	for (uint32_t row = 0; row < sizeof(sizes) / sizeof(*sizes); ++row)
	{
		uint32_t n = sizes[row];
		for (uint32_t i = 0; i < n; ++i)
		{
			keys[i] = tolerance_random(&seed) % 17;
			if (i == 1)
				keys[i] = keys[0];
			items[i] = (TOLERANCE_ITEM){keys[i], i};
		}
		CU_ASSERT_TRUE(_lwt_tolerance_sort(items, n, sizeof(*items), compare_key, &work));
		/* Strictly increasing indices within a key rule out repeated
		 * items. With n distinct original items, none can be missing. */
		for (uint32_t i = 0; i < n; ++i)
		{
			CU_ASSERT_TRUE(items[i].index < n && items[i].key == keys[items[i].index]);
			if (i)
				CU_ASSERT_TRUE(
				    items[i - 1].key < items[i].key ||
				    (items[i - 1].key == items[i].key && items[i - 1].index < items[i].index));
		}
	}
}

static void
start_tracking(void)
{
	gmp_started = late_lwalloc = false;
	saved_lwalloc = lwalloc_var;
	saved_lwfree = lwfree_var;
	allocation = refuse_at = live_blocks = 0;
	lwgeom_set_handlers(track_lwalloc, NULL, track_lwfree, NULL, NULL);
	mp_get_memory_functions(&saved_gmp_alloc, &saved_gmp_resize, &saved_gmp_free);
	gmp_live = gmp_bytes = 0;
	mp_set_memory_functions(track_gmp_alloc, track_gmp_resize, track_gmp_free);
}

static void
stop_tracking(void)
{
	mp_set_memory_functions(saved_gmp_alloc, saved_gmp_resize, saved_gmp_free);
	lwgeom_set_handlers(saved_lwalloc, NULL, saved_lwfree, NULL, NULL);
}

static void
check_workspace_cleanup(void)
{
	CU_ASSERT_EQUAL(gmp_live, 0);
	CU_ASSERT_EQUAL(gmp_bytes, 0);
	CU_ASSERT_EQUAL(live_blocks, 0);
}

static void
test_linework_tolerance_sort_interrupt(void)
{
	/* Four copies of the short line need two pairs each. Both budgets
	 * cover the N + 7 segments, but only N + 8 reaches the sort.
	 * The uncovered left endpoint then stops the scan immediately. */
	enum
	{
		N = 2048
	};
	LWGEOM *line = lwgeom_from_wkt("MULTILINESTRING((-2 0,-1 0,-2 0,-1 0,-2 0),(0 0,10 0))", LW_PARSER_CHECK_NONE);
	LWGEOM *parts[N + 1];
	parts[0] = lwgeom_from_wkt("LINESTRING(-2 0,-1.5 0,-1 0)", LW_PARSER_CHECK_NONE);
	for (uint32_t i = 0; i < N; ++i)
	{
		POINTARRAY *points = ptarray_construct(false, false, 2);
		POINT4D a = {1, i * 0.125 / N, 0, 0}, b = {5, a.y, 0, 0};
		ptarray_set_point4d(points, 0, &a);
		ptarray_set_point4d(points, 1, &b);
		parts[i + 1] = lwline_as_lwgeom(lwline_construct(0, NULL, points));
	}
	LWCOLLECTION collection = {.type = MULTILINETYPE, .ngeoms = N + 1, .geoms = parts};
	LWGEOM *trial = lwcollection_as_lwgeom(&collection);
	start_tracking();
	lwinterrupt_callback *saved = lwgeom_register_interrupt_callback(interrupt_at_poll);
	requested_poll = tolerance_polls = 0;
	CU_ASSERT_FALSE(_lwt_LineworkWithinTolerance(line, trial, 0.125, N + 7));
	uint32_t before = tolerance_polls;
	check_workspace_cleanup();
	tolerance_polls = 0;
	CU_ASSERT_FALSE(_lwt_LineworkWithinTolerance(line, trial, 0.125, N + 8));
	uint32_t polls = tolerance_polls;
	/* Each of eleven passes compares N/2 pairs on these ordered keys. */
	CU_ASSERT_TRUE(polls >= before + (11 * N / 2) / 4096);
	check_workspace_cleanup();
	for (requested_poll = 1; requested_poll <= polls; ++requested_poll)
	{
		tolerance_polls = 0;
		CU_ASSERT_FALSE(_lwt_LineworkWithinTolerance(line, trial, 0.125, N + 8));
		CU_ASSERT_EQUAL(tolerance_polls, requested_poll);
		CU_ASSERT_FALSE(_lwgeom_interrupt_requested);
		check_workspace_cleanup();
	}
	lwgeom_register_interrupt_callback(saved);
	stop_tracking();
	for (uint32_t i = 0; i <= N; ++i)
		lwgeom_free(parts[i]);
	lwgeom_free(line);
}

static void
test_linework_tolerance_allocation_order(void)
{
	/* A PostgreSQL allocator may exit without returning to the GMP cleanup. */
	LWGEOM *line = lwgeom_from_wkt("LINESTRING(0 0,1 0)", LW_PARSER_CHECK_NONE);
	start_tracking();
	bool certified = _lwt_LineworkWithinTolerance(line, line, 1, 2);
	CU_ASSERT_TRUE(certified);
	CU_ASSERT_TRUE(gmp_started);
	CU_ASSERT_FALSE(late_lwalloc);
	gmp_started = false;
	check_workspace_cleanup();
	for (uint32_t i = 1; i <= 5; ++i)
	{
		refuse_at = i;
		allocation = 0;
		CU_ASSERT_FALSE(_lwt_LineworkWithinTolerance(line, line, 1, 2));
		CU_ASSERT_EQUAL(allocation, refuse_at);
		check_workspace_cleanup();
	}
	stop_tracking();
	lwgeom_free(line);

	/* Each count fits separately, but the two directions share the budget. */
	POINTARRAY *points = ptarray_construct(false, false, 1000001);
	for (uint32_t i = 0; i < points->npoints; ++i)
	{
		POINT4D vertex = {i % 2, 0, 0, 0};
		ptarray_set_point4d(points, i, &vertex);
	}
	line = lwline_as_lwgeom(lwline_construct(0, NULL, points));
	start_tracking();
	CU_ASSERT_FALSE(_lwt_LineworkWithinTolerance(line, line, 0, 1999999));
	stop_tracking();
	CU_ASSERT_EQUAL(allocation, 0);
	CU_ASSERT_FALSE(gmp_started);
	check_workspace_cleanup();
	lwgeom_free(line);
}

static void
interrupt_during_gmp(void)
{
	if (gmp_live)
		lwgeom_request_interrupt();
}

static void
leave_on_notice(const char *fmt, va_list args)
{
	(void)fmt;
	(void)args;
	longjmp(notice_exit, 1);
}

static void
test_linework_tolerance_notice(void)
{
	extern lwreporter lwnotice_var;
	lwreporter saved_notice = lwnotice_var;
	LWGEOM *line = tolerance_shape(ZIGZAG, 5000, false, false);
	LWGEOM *trial = lwgeom_reverse(line);
	start_tracking();
	lwgeom_set_handlers(NULL, NULL, NULL, NULL, leave_on_notice);
	lwinterrupt_callback *saved = lwgeom_register_interrupt_callback(interrupt_during_gmp);
	if (setjmp(notice_exit) == 0)
	{
		_lwt_LineworkWithinTolerance(line, trial, 0, 100000);
		CU_FAIL("expected non-returning interrupt notice");
	}
	lwgeom_register_interrupt_callback(saved);
	lwgeom_set_handlers(NULL, NULL, NULL, NULL, saved_notice);
	stop_tracking();
	check_workspace_cleanup();
	CU_ASSERT_FALSE(_lwgeom_interrupt_requested);
	lwgeom_cancel_interrupt();
	lwgeom_free(trial);
	lwgeom_free(line);
}

void
topo_tolerance_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("topology_tolerance", NULL, NULL);
	PG_ADD_TEST(suite, test_linework_tolerance_certificates);
	PG_ADD_TEST(suite, test_linework_tolerance_disjoint);
	PG_ADD_TEST(suite, test_linework_tolerance_contacts);
	PG_ADD_TEST(suite, test_linework_tolerance_crossings);
	PG_ADD_TEST(suite, test_linework_tolerance_reentry);
	PG_ADD_TEST(suite, test_linework_tolerance_independent);
	PG_ADD_TEST(suite, test_linework_tolerance_exact_thresholds);
	PG_ADD_TEST(suite, test_linework_tolerance_budget);
	PG_ADD_TEST(suite, test_linework_tolerance_endpoints);
	PG_ADD_TEST(suite, test_linework_tolerance_null_points);
	PG_ADD_TEST(suite, test_linework_tolerance_empty);
	PG_ADD_TEST(suite, test_linework_tolerance_scan);
	PG_ADD_TEST(suite, test_linework_tolerance_shapes);
	PG_ADD_TEST(suite, test_linework_tolerance_partitions);
	PG_ADD_TEST(suite, test_linework_tolerance_parallels);
	PG_ADD_TEST(suite, test_linework_tolerance_subdivisions);
	PG_ADD_TEST(suite, test_linework_tolerance_reference);
	PG_ADD_TEST(suite, test_linework_tolerance_all_pairs);
	PG_ADD_TEST(suite, test_linework_tolerance_interrupt);
	PG_ADD_TEST(suite, test_linework_tolerance_box_limit);
	PG_ADD_TEST(suite, test_linework_tolerance_equality);
	PG_ADD_TEST(suite, test_linework_tolerance_dense);
	PG_ADD_TEST(suite, test_linework_tolerance_split_interrupt);
	PG_ADD_TEST(suite, test_linework_tolerance_sort);
	PG_ADD_TEST(suite, test_linework_tolerance_sort_interrupt);
	PG_ADD_TEST(suite, test_linework_tolerance_pending);
	PG_ADD_TEST(suite, test_linework_tolerance_notice);
	PG_ADD_TEST(suite, test_linework_tolerance_collect_interrupt);
	PG_ADD_TEST(suite, test_linework_tolerance_storage);
	PG_ADD_TEST(suite, test_linework_tolerance_nested_limit);
	PG_ADD_TEST(suite, test_linework_tolerance_allocation_order);
}

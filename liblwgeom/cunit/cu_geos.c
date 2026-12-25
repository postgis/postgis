/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 *
 * Copyright 2026 Darafei Praliaskouski <me@komzpa.net>
 * Copyright 2011 Sandro Santilli <strk@kbt.io>
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include "CUnit/Basic.h"

#include "lwgeom_geos.h"
#include "cu_tester.h"

#include "liblwgeom_internal.h"

static void
test_geos_noop(void)
{
	size_t i;
	char *in_ewkt;
	char *out_ewkt;
	LWGEOM *geom_in;
	LWGEOM *geom_out;

	char *ewkt[] = {
	    "POINT(0 0.2)",
	    "LINESTRING(-1 -1,-1 2.5,2 2,2 -1)",
	    "MULTIPOINT(0.9 0.9,0.9 0.9,0.9 0.9,0.9 0.9,0.9 0.9,0.9 0.9)",
	    "SRID=1;MULTILINESTRING((-1 -1,-1 2.5,2 2,2 -1),(-1 -1,-1 2.5,2 2,2 -1),(-1 -1,-1 2.5,2 2,2 -1),(-1 -1,-1 2.5,2 2,2 -1))",
	    "SRID=1;MULTILINESTRING((-1 -1,-1 2.5,2 2,2 -1),(-1 -1,-1 2.5,2 2,2 -1),(-1 -1,-1 2.5,2 2,2 -1),(-1 -1,-1 2.5,2 2,2 -1))",
	    "POLYGON((-1 -1,-1 2.5,2 2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0 0))",
	    "SRID=4326;POLYGON((-1 -1,-1 2.5,2 2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0 0))",
	    "SRID=4326;POLYGON((-1 -1,-1 2.5,2 2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0 0),(-0.5 -0.5,-0.5 -0.4,-0.4 -0.4,-0.4 -0.5,-0.5 -0.5))",
	    "SRID=100000;POLYGON((-1 -1 3,-1 2.5 3,2 2 3,2 -1 3,-1 -1 3),(0 0 3,0 1 3,1 1 3,1 0 3,0 0 3),(-0.5 -0.5 3,-0.5 -0.4 3,-0.4 -0.4 3,-0.4 -0.5 3,-0.5 -0.5 3))",
	    "SRID=4326;MULTIPOLYGON(((-1 -1,-1 2.5,2 2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0 0),(-0.5 -0.5,-0.5 -0.4,-0.4 -0.4,-0.4 -0.5,-0.5 -0.5)),((-1 -1,-1 2.5,2 2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0 0),(-0.5 -0.5,-0.5 -0.4,-0.4 -0.4,-0.4 -0.5,-0.5 -0.5)))",
	    "SRID=4326;GEOMETRYCOLLECTION(POINT(0 1),POLYGON((-1 -1,-1 2.5,2 2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0 0)),MULTIPOLYGON(((-1 -1,-1 2.5,2 2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0 0),(-0.5 -0.5,-0.5 -0.4,-0.4 -0.4,-0.4 -0.5,-0.5 -0.5))))",
	};

	for (i = 0; i < (sizeof ewkt / sizeof(char *)); i++)
	{
		in_ewkt = ewkt[i];
		geom_in = lwgeom_from_wkt(in_ewkt, LW_PARSER_CHECK_NONE);
		geom_out = lwgeom_geos_noop(geom_in);
		CU_ASSERT_PTR_NOT_NULL_FATAL(geom_out);
		out_ewkt = lwgeom_to_ewkt(geom_out);
		ASSERT_STRING_EQUAL(out_ewkt, in_ewkt);
		lwfree(out_ewkt);
		lwgeom_free(geom_out);
		lwgeom_free(geom_in);
	}

	/* TINs become collections of Polygons */
	in_ewkt = "TIN(((0 0, 1 1, 2 2, 0 0)), ((0 0, 1 1, 2 2, 0 0)))";
	geom_in = lwgeom_from_wkt(in_ewkt, LW_PARSER_CHECK_NONE);
	geom_out = lwgeom_geos_noop(geom_in);
	out_ewkt = lwgeom_to_ewkt(geom_out);
	ASSERT_STRING_EQUAL(out_ewkt, "GEOMETRYCOLLECTION(POLYGON((0 0,1 1,2 2,0 0)),POLYGON((0 0,1 1,2 2,0 0)))");
	lwfree(out_ewkt);
	lwgeom_free(geom_in);
	lwgeom_free(geom_out);

	/* Empties disappear */
	in_ewkt = "GEOMETRYCOLLECTION( LINESTRING (1 1, 2 2), POINT EMPTY, TRIANGLE ((0 0, 1 0, 1 1, 0 0)) )";
	geom_in = lwgeom_from_wkt(in_ewkt, LW_PARSER_CHECK_NONE);
	geom_out = lwgeom_geos_noop(geom_in);
	out_ewkt = lwgeom_to_ewkt(geom_out);
	ASSERT_STRING_EQUAL(out_ewkt, "GEOMETRYCOLLECTION(LINESTRING(1 1,2 2),POINT EMPTY,POLYGON((0 0,1 0,1 1,0 0)))");
	lwfree(out_ewkt);
	lwgeom_free(geom_in);
	lwgeom_free(geom_out);
}

static void
test_geos_linemerge(void)
{
	char *ewkt;
	char *out_ewkt;
	LWGEOM *geom1;
	LWGEOM *geom2;

	ewkt = "MULTILINESTRING((0 0, 0 100),(0 -5, 0 0))";
	geom1 = lwgeom_from_wkt(ewkt, LW_PARSER_CHECK_NONE);
	geom2 = lwgeom_linemerge(geom1);
	out_ewkt = lwgeom_to_ewkt((LWGEOM *)geom2);
	ASSERT_STRING_EQUAL(out_ewkt, "LINESTRING(0 -5,0 0,0 100)");
	lwfree(out_ewkt);
	lwgeom_free(geom1);
	lwgeom_free(geom2);

	ewkt = "MULTILINESTRING EMPTY";
	geom1 = lwgeom_from_wkt(ewkt, LW_PARSER_CHECK_NONE);
	geom2 = lwgeom_linemerge(geom1);
	out_ewkt = lwgeom_to_ewkt((LWGEOM *)geom2);
	ASSERT_STRING_EQUAL(out_ewkt, "MULTILINESTRING EMPTY");
	lwfree(out_ewkt);
	lwgeom_free(geom1);
	lwgeom_free(geom2);
}

static void
test_geos_offsetcurve(void)
{
	char *ewkt;
	char *out_ewkt;
	LWGEOM *geom1;
	LWGEOM *geom2;

	ewkt = "MULTILINESTRING((-10 0, -10 100), (0 -5, 0 0))";
	geom1 = lwgeom_from_wkt(ewkt, LW_PARSER_CHECK_NONE);
	geom2 = lwgeom_offsetcurve(geom1, 2, 10, 1, 1);
	out_ewkt = lwgeom_to_ewkt((LWGEOM *)geom2);
	ASSERT_STRING_EQUAL(out_ewkt, "MULTILINESTRING((-12 0,-12 100),(-2 -5,-2 0))");
	lwfree(out_ewkt);
	lwgeom_free(geom1);
	lwgeom_free(geom2);
}

static void
test_geos_offsetcurve_crash(void)
{
	// Test for Trac #4143. The specific output or lack of output is not important,
	// we're just testing that we don't crash.
	LWGEOM *in = lwgeom_from_wkt(
	    "LINESTRING(362194.505 5649993.044,362197.451 5649994.125,362194.624 5650001.876,362189.684 5650000.114,362192.542 5649992.324,362194.505 5649993.044)",
	    LW_PARSER_CHECK_NONE);
	LWGEOM *out = lwgeom_offsetcurve(in, -0.045, 8, 2, 5.0);

	lwgeom_free(in);
	if (out)
	{
		lwgeom_free(out);
	}
}

static void
test_geos_makevalid(void)
{
	uint8_t *wkb;
	char *out_ewkt;
	LWGEOM *geom1;
	LWGEOM *geom2;
	LWGEOM *geom3;

	wkb =
	    (uint8_t
		 *)"\001\003\000\000\000\001\000\000\000\011\000\000\000b\020X9 }\366@7\211A\340\235I\034A\316\326t18}\366@\306g\347\323\230I\034Ay\351&18}\366@\331\316\367\323\230I\034A\372~j\274\370}\366@\315\314\314LpI\034A\343\245\233\304R}\366@R\270\036\005?I\034A\315\314\314\314Z~\366@\343\245\233\304\007I\034A\004V\016-\242}\366@\252\361\322M\323H\034A\351&1\010\306{\366@H\341z\0247I\034Ab\020X9 }\366@7\211A\340\235I\034A";
	geom1 = lwgeom_from_wkb(wkb, 157, LW_PARSER_CHECK_NONE);
	geom2 = lwgeom_make_valid(geom1);
	geom3 = lwgeom_normalize(geom2); // so GEOS 3.9 and 3.10 agree
	out_ewkt = lwgeom_to_ewkt((LWGEOM *)geom3);

	ASSERT_STRING_EQUAL(
	    out_ewkt,
	    "POLYGON((92092.377 463437.77,92114.014 463463.469,92115.512 463462.207,92115.51207431706 463462.2069374289,92127.546 463452.075,92117.173 463439.755,92133.675 463425.942,92122.136 463412.826,92092.377 463437.77))");
	lwfree(out_ewkt);
	lwgeom_free(geom1);
	lwgeom_free(geom2);
	lwgeom_free(geom3);
}

static void
test_geos_intersection_rectangle_shortcut(void)
{
	const char *rectangle = "POLYGON((0 0,4 0,4 4,0 4,0 0))";
	const char *cases[] = {
	    "POINT(1 2)",
	    "POINT(0 2)",
	    "POINT(5 2)",
	    "POINT EMPTY",
	    "POINT M(1 2 7)",
	    "LINESTRING ZM(3 3 5 7,2 1 6 8,1 2 9 10)",
	    "LINESTRING Z(1 1 3,2 2 NaN,3 3 5)",
	    "LINESTRING(1 1,2 2,1 3,1 1)",
	    "LINESTRING(1 1,1 1)",
	    "LINESTRING(1 1,1 1,2 2)",
	    "LINESTRING(1 1,3 3,1 3,3 1)",
	    "LINESTRING(1 1,0 2,1 3)",
	    "LINESTRING(-1 2,2 2)",
	    "MULTIPOINT((1 1),(1 1))",
	    "MULTILINESTRING((1 1,3 1),(2 1,4 1))",
	    "GEOMETRYCOLLECTION(CIRCULARSTRING(1 1,2 2,3 1))",
	    "CURVEPOLYGON((1 1,1 2,2 2,2 1,1 1))",
	    "POLYGON((1 1,1 3,3 3,3 1))",
	    "POLYGON((3 3,1 3,1 1,3 1,3 3))",
	    "POLYGON((3 3,3 1,1 1,1 3,3 3))",
	    /* Overlay can rotate the start vertex of a very narrow ring. */
	    "POLYGON((2e-20 2,1e-20 3,0.5e-20 2,1e-20 1,2e-20 2))",
	    "POLYGON((1.0000000000000002 1,1 1.000001,1 0.999999,1.0000000000000002 1))",
	    "POLYGON((-1 1,3 1,3 3,-1 3,-1 1))",
	    "POLYGON((0 0,2 1,1 2,0 0))",
	    "POLYGON((1 0,3 0,3 3,1 3,1 0))",
	    "POLYGON((1 1,3 1,2 2,2 3,2 2,1 1))",
	    "POLYGON((0.5 3.5,0.5 0.5,3.5 0.5,3.5 3.5,2 0.5,0.5 3.5))",
	    "POLYGON((1 1,2 1,2 1,2 2,1 2,1 1))",
	    /* #4688: preserve the order of disjoint shells and holes. */
	    "POLYGON((3 3,1 3,1 1,3 1,3 3),(2 2,2 2.5,2.5 2,2 2),(1.2 1.2,1.5 1.2,1.2 1.5,1.2 1.2))",
	    "MULTIPOLYGON(((3 3,2 3,3 2,3 3)),((1 1,1 2,2 1,1 1),(1.1 1.1,1.2 1.1,1.1 1.2,1.1 1.1)))",
	    "MULTIPOLYGON(((1 1,1 2,2 1,1 1)))",
	    "MULTIPOLYGON(EMPTY,((1 1,1 2,2 1,1 1)))",
	    "POLYGON((5 5,6 5,6 6,5 5))",
	    /* Valid rings may touch. Overlay adds the missing node. */
	    "MULTIPOLYGON(((1 1,3 1,3 2,1 2,1 1)),((2 2,3 3,1 3,2 2)))",
	    "POLYGON((1 1,3 1,3 3,1 3,1 1),(2 1,2.5 2,1.5 2,2 1))",
	    "POLYGON Z((1 1 1,2 1 2,2 2 3,1 1 1))",
	    "POLYGON M((1 1 0,2 1 1,2 2 2,1 1 0))",
	    "POLYGON((1 1,3 3,1 3,3 1,1 1))",
	    "TRIANGLE((1 1,2 1,1 2,1 1))",
	    "TIN(((1 1,2 1,1 2,1 1)))",
	};
	LWGEOM *rect = lwgeom_from_wkt(rectangle, LW_PARSER_CHECK_NONE);

	for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		LWGEOM *geom = lwgeom_from_wkt(cases[i], LW_PARSER_CHECK_NONE);
		for (uint32_t reverse = 0; reverse < 2; reverse++)
		{
			const LWGEOM *first = reverse ? rect : geom;
			const LWGEOM *second = reverse ? geom : rect;
			/* A zero grid uses floating-precision overlay and skips the shortcut. */
			LWGEOM *expected = lwgeom_intersection_prec(first, second, 0);
			LWGEOM *out = lwgeom_intersection(first, second);
			if (geom->type == TINTYPE)
			{
				/* GEOS 3.10 precision overlay rejects TINs; ordinary overlay returns their polygonal
				 * intersection. Compare with GEOS topological equality because overlay output ordering
				 * differs across GEOS versions. */
				LWGEOM *tin_expected =
				    lwgeom_from_wkt("POLYGON((1 1,1 2,2 1,1 1))", LW_PARSER_CHECK_NONE);
				GEOSGeometry *geos_out = out ? LWGEOM2GEOS(out, 0) : NULL;
				GEOSGeometry *geos_expected = LWGEOM2GEOS(tin_expected, 0);
				CU_ASSERT_TRUE(geos_out && geos_expected);
				if (geos_out && geos_expected)
					CU_ASSERT_EQUAL(GEOSEquals_r(lwgeom_geos_context(), geos_out, geos_expected),
							1);
				if (geos_out)
					GEOSGeom_destroy_r(lwgeom_geos_context(), geos_out);
				if (geos_expected)
					GEOSGeom_destroy_r(lwgeom_geos_context(), geos_expected);
				lwgeom_free(tin_expected);
			}
			else
			{
				CU_ASSERT_TRUE((expected && out) ? lwgeom_same(out, expected) : out == expected);
			}

			lwgeom_free(expected);
			lwgeom_free(out);
		}
		lwgeom_free(geom);
	}
	lwgeom_free(rect);
}

/* #4688: GEOS can snap away short edges or normalize -0 closure on a single ring. */
static void
test_geos_intersection_tiny_ring_edges(void)
{
	const char *cases[] = {
	    "POLYGON((0 0,1e-200 -1e-200,1 -1,1 -2,-1 -2,-1 -1,-1e-200 -1e-200,0 0))",
	    "POLYGON((-0 1,3 1,3 3,0 3,0 1))",
	};
	LWGEOM *rect = lwgeom_from_wkt("POLYGON((-10 -10,10 -10,10 10,-10 10,-10 -10))", LW_PARSER_CHECK_ALL);
	for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		LWGEOM *geom = lwgeom_from_wkt(cases[i], LW_PARSER_CHECK_ALL);
		for (uint32_t reverse = 0; reverse < 2; reverse++)
		{
			const LWGEOM *a = reverse ? rect : geom;
			const LWGEOM *b = reverse ? geom : rect;
			LWGEOM *expected = lwgeom_intersection_prec(a, b, 0);
			LWGEOM *out = lwgeom_intersection(a, b);
			CU_ASSERT_TRUE(expected && out && lwgeom_same(out, expected));
			lwgeom_free(expected);
			lwgeom_free(out);
		}
		lwgeom_free(geom);
	}
	lwgeom_free(rect);
}

static void
test_geos_intersection_rectangle_guards(void)
{
	const struct {
		const char *rect;
		const char *geom;
		double grid;
		const char *expected;
	} cases[] = {
	    {"POLYGON((0 0,4 0,4 4,0 4,0 0))",
	     "GEOMETRYCOLLECTION(POINT(1 1),LINESTRING(2 2,3 3))",
	     -1,
	     "GEOMETRYCOLLECTION(POINT(1 1),LINESTRING(2 2,3 3))"},
	    {"POLYGON((0 0,1e-13 1,1 1,1 0,0 0))", "POINT(0 0.5)", -1, "POINT EMPTY"},
	    {"POLYGON((0 0,1 1,0 1,1 0,0 0))", "POINT(0.1 0.5)", -1, "POINT EMPTY"},
	    {"POLYGON Z((0 0 1,0 4 2,4 4 3,4 0 4,0 0 1))", "POINT(0 0)", -1, "POINT(0 0 1)"},
	    {"POLYGON((0 0,0 2,2 2,2 0,0 0))", "LINESTRING(0.4 0.4,1.6 1.6)", 1, "LINESTRING(0 0,2 2)"},
#if POSTGIS_GEOS_VERSION >= 31500
	    /* Match overlay winding and start vertex in either argument position and drop M. */
	    {"POLYGON((0 0,4 0,4 4,0 4,0 0))", "POLYGON((1 1,3 1,3 3,1 1))", -1, "POLYGON((1 1,3 3,3 1,1 1))"},
	    {"POLYGON M((1 1 0,2 1 1,2 2 2,1 1 0))",
	     "POLYGON((0 0,4 0,4 4,0 4,0 0))",
	     -1,
	     "POLYGON((1 1,2 2,2 1,1 1))"},
#endif
	};

	for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		LWGEOM *rect = lwgeom_from_wkt(cases[i].rect, LW_PARSER_CHECK_NONE);
		LWGEOM *geom = lwgeom_from_wkt(cases[i].geom, LW_PARSER_CHECK_NONE);
		LWGEOM *out = lwgeom_intersection_prec(geom, rect, cases[i].grid);
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		char *actual = lwgeom_to_ewkt(out);
		ASSERT_STRING_EQUAL(actual, cases[i].expected);
		lwfree(actual);
		lwgeom_free(out);
		lwgeom_free(geom);
		lwgeom_free(rect);
	}
}

static void
test_geos_overlay_rectangle_shortcut(void)
{
	const char *rects[] = {
	    "POLYGON((0 0,4 0,4 4,0 4,0 0))",
	    "POLYGON((0 0,0 4,4 4,4 0,0 0))",
	    "POLYGON((4 0,4 4,0 4,0 0,4 0))",
	    "POLYGON((4 4,0 4,0 0,4 0,4 4))",
	    "POLYGON M((0 0 1,4 0 2,4 4 3,0 4 4,0 0 1))",
	};
	const char *cases[] = {
	    "POINT(1 2)",
	    "POINT(0 2)",
	    "POINT(0 0)",
	    "POINT EMPTY",
	    "POINT Z(1 2 7)",
	    "POINT M(1 2 7)",
	    "POINT ZM(1 2 9 7)",
	    "MULTIPOINT((1 1),(2 2))",
	    "MULTIPOINT((1 1),(1 1))",
	    "MULTIPOINT((0 2),(2 2))",
	    "MULTIPOINT(EMPTY,(1 1))",
	    "LINESTRING(1 1,2 2,1 3,1 1)",
	    "LINESTRING(1 1,1 1)",
	    "LINESTRING(1 1,1 1,2 2)",
	    "LINESTRING(1 1,3 3,1 3,3 1)",
	    "LINESTRING(0 1,2 2)",
	    "LINESTRING(0 0,4 0)",
	    "LINESTRING Z(1 1 3,2 2 5)",
	    "LINESTRING Z(1 1 3,2 2 NaN,3 3 5)",
	    "LINESTRING ZM(3 3 5 7,2 1 6 8,1 2 9 10)",
	    "MULTILINESTRING((1 1,3 1),(2 1,4 1))",
	    "MULTILINESTRING((1 1,3 3),(1 3,3 1))",
	    "MULTILINESTRING(EMPTY,(1 1,2 2))",
	    "POLYGON((1 1,1 3,3 3,3 1))",
	    "POLYGON((3 3,1 3,1 1,3 1,3 3))",
	    "POLYGON((3 3,3 1,1 1,1 3,3 3))",
	    "POLYGON((-0 1,3 1,3 3,0 3,0 1))",
	    "POLYGON((0.5 0.5,1e-200 0.5,1 1,2 1,0.5 0.5))",
	    "POLYGON((2e-20 2,1e-20 3,0.5e-20 2,1e-20 1,2e-20 2))",
	    "POLYGON((1.0000000000000002 1,1 1.000001,1 0.999999,1.0000000000000002 1))",
	    "POLYGON((0 1,2 1,2 3,0 3,0 1))",
	    "POLYGON((1 1,3 1,2 2,2 3,2 2,1 1))",
	    "POLYGON((0.5 3.5,0.5 0.5,3.5 0.5,3.5 3.5,2 0.5,0.5 3.5))",
	    "POLYGON((1 1,2 1,2 1,2 2,1 2,1 1))",
	    "POLYGON((3 3,1 3,1 1,3 1,3 3),(2 2,2 2.5,2.5 2,2 2))",
	    "POLYGON Z((1 1 1,2 1 2,2 2 3,1 1 1))",
	    "POLYGON M((1 1 0,2 1 1,2 2 2,1 1 0))",
	    "POLYGON((1 1,3 3,1 3,3 1,1 1))",
	    "MULTIPOLYGON(((1 1,1 2,2 1,1 1)))",
	    "MULTIPOLYGON(EMPTY,((1 1,1 2,2 1,1 1)))",
	    "TRIANGLE((1 1,2 1,1 2,1 1))",
	    "CURVEPOLYGON((1 1,1 2,2 2,2 1,1 1))",
	};

	for (uint32_t r = 0; r < sizeof(rects) / sizeof(rects[0]); r++)
	{
		LWGEOM *rect = lwgeom_from_wkt(rects[r], LW_PARSER_CHECK_NONE);
		for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
		{
			LWGEOM *geom = lwgeom_from_wkt(cases[i], LW_PARSER_CHECK_NONE);
			for (uint32_t reverse = 0; reverse < 2; reverse++)
			{
				const LWGEOM *first = reverse ? rect : geom;
				const LWGEOM *second = reverse ? geom : rect;
				LWGEOM *eu = lwgeom_union_prec(first, second, 0);
				LWGEOM *ou = lwgeom_union(first, second);
				CU_ASSERT_TRUE((eu && ou) ? lwgeom_same(ou, eu) : ou == eu);
				lwgeom_free(eu);
				lwgeom_free(ou);

				LWGEOM *ed = lwgeom_difference_prec(first, second, 0);
				LWGEOM *od = lwgeom_difference(first, second);
#if POSTGIS_GEOS_VERSION >= 31200
				CU_ASSERT_TRUE((ed && od) ? lwgeom_same(od, ed) : od == ed);
#else
				/* GEOS < 3.12 drops Z on empty geometries (GEOSHasZ_r). */
				if (ed && od && lwgeom_is_empty(od) && lwgeom_is_empty(ed))
				{
					CU_ASSERT_TRUE(od->type == ed->type && od->srid == ed->srid &&
						       lwgeom_has_m(od) == lwgeom_has_m(ed));
				}
				else
				{
					CU_ASSERT_TRUE((ed && od) ? lwgeom_same(od, ed) : od == ed);
				}
#endif
				lwgeom_free(ed);
				lwgeom_free(od);

				LWGEOM *es = lwgeom_symdifference_prec(first, second, 0);
				LWGEOM *os = lwgeom_symdifference(first, second);
				CU_ASSERT_TRUE((es && os) ? lwgeom_same(os, es) : os == es);
				lwgeom_free(es);
				lwgeom_free(os);
			}
			lwgeom_free(geom);
		}
		lwgeom_free(rect);
	}
}

static void
test_geos_overlay_rectangle_guards(void)
{
	const struct {
		int op; /* 0: union, 1: diff, 2: symdiff */
		const char *a;
		const char *b;
		double grid;
		const char *expected;
	} cases[] = {
	    /* Difference(geom, rect) returns single-type empty matching max dimension and Z. */
	    {1, "POINT(1 2)", "POLYGON((0 0,4 0,4 4,0 4,0 0))", -1, "POINT EMPTY"},
	    {1, "MULTIPOINT((0 2),(2 2))", "POLYGON((0 0,4 0,4 4,0 4,0 0))", -1, "POINT EMPTY"},
	    {1, "LINESTRING(0 0,4 0)", "POLYGON((0 0,4 0,4 4,0 4,0 0))", -1, "LINESTRING EMPTY"},
	    {1, "MULTILINESTRING((1 1,2 2),(2 3,3 2))", "POLYGON((0 0,4 0,4 4,0 4,0 0))", -1, "LINESTRING EMPTY"},
	    {1, "SRID=4326;POINT Z(1 2 9)", "SRID=4326;POLYGON((0 0,4 0,4 4,0 4,0 0))", -1, "SRID=4326;POINT EMPTY"},
	    {1, "POLYGON((1 1,3 1,3 3,1 3,1 1))", "POLYGON((0 0,4 0,4 4,0 4,0 0))", -1, "POLYGON EMPTY"},
#if POSTGIS_GEOS_VERSION >= 31500
	    /* Precision grid skips shortcuts; ring start vertex differs on GEOS < 3.15. */
	    {0, "POLYGON((0 0,2 0,2 2,0 2,0 0))", "POINT(0.4 0.4)", 1, "POLYGON((0 0,0 2,2 2,2 0,0 0))"},
	    /* Z on inner geometry is interpolated onto the rectangle; start vertex preserved on GEOS >= 3.15. */
	    {0, "POINT Z(1 2 9)", "POLYGON((0 0,4 0,4 4,0 4,0 0))", -1, "POLYGON((0 0 9,0 4 9,4 4 9,4 0 9,0 0 9))"},
	    /* Preserve rectangle start vertex, orient CW outer / CCW hole, drop M. */
	    {0, "POINT M(1 2 7)", "POLYGON((4 0,4 4,0 4,0 0,4 0))", -1, "POLYGON((4 0,0 0,0 4,4 4,4 0))"},
	    {1,
	     "POLYGON M((0 0 1,4 0 2,4 4 3,0 4 4,0 0 1))",
	     "LINESTRING M(1 1 5,2 2 6)",
	     -1,
	     "POLYGON((0 0,0 4,4 4,4 0,0 0))"},
	    {1,
	     "POLYGON((0 0,4 0,4 4,0 4,0 0))",
	     "POLYGON((1 1,1 3,3 3,3 1,1 1))",
	     -1,
	     "POLYGON((0 0,0 4,4 4,4 0,0 0),(1 1,3 1,3 3,1 3,1 1))"},
	    {2,
	     "POLYGON((3 3,1 3,1 1,3 1,3 3))",
	     "POLYGON((4 0,4 4,0 4,0 0,4 0))",
	     -1,
	     "POLYGON((4 0,0 0,0 4,4 4,4 0),(3 3,1 3,1 1,3 1,3 3))"},
#endif
	};

	for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		LWGEOM *a = lwgeom_from_wkt(cases[i].a, LW_PARSER_CHECK_NONE);
		LWGEOM *b = lwgeom_from_wkt(cases[i].b, LW_PARSER_CHECK_NONE);
		LWGEOM *out = NULL;
		if (cases[i].op == 0)
			out = lwgeom_union_prec(a, b, cases[i].grid);
		else if (cases[i].op == 1)
			out = lwgeom_difference_prec(a, b, cases[i].grid);
		else
			out = lwgeom_symdifference_prec(a, b, cases[i].grid);
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		char *actual = lwgeom_to_ewkt(out);
		ASSERT_STRING_EQUAL(actual, cases[i].expected);
		lwfree(actual);
		lwgeom_free(out);
		lwgeom_free(a);
		lwgeom_free(b);
	}

	/* Verify Z on inner geometry is interpolated onto the rectangle across all GEOS versions. */
	LWGEOM *pz = lwgeom_from_wkt("POINT Z(1 2 9)", LW_PARSER_CHECK_NONE);
	LWGEOM *lz = lwgeom_from_wkt("LINESTRING Z(1 1 5,2 2 6)", LW_PARSER_CHECK_NONE);
	LWGEOM *rect = lwgeom_from_wkt("POLYGON((0 0,4 0,4 4,0 4,0 0))", LW_PARSER_CHECK_NONE);
	LWGEOM *exp_z = lwgeom_from_wkt("POLYGON((0 0 9,0 4 9,4 4 9,4 0 9,0 0 9))", LW_PARSER_CHECK_NONE);
	LWGEOM *uz = lwgeom_union(pz, rect);
	CU_ASSERT_PTR_NOT_NULL_FATAL(uz);
	LWGEOM *uz_norm = lwgeom_normalize(uz);
	LWGEOM *exp_z_norm = lwgeom_normalize(exp_z);
	CU_ASSERT_TRUE(uz_norm && exp_z_norm && lwgeom_same(uz_norm, exp_z_norm));
	lwgeom_free(uz_norm);
	lwgeom_free(exp_z_norm);
	lwgeom_free(uz);
	lwgeom_free(exp_z);

	/* Precision grid skips shortcuts; ring start vertex differs on GEOS < 3.15. */
	LWGEOM *pg_rect = lwgeom_from_wkt("POLYGON((0 0,2 0,2 2,0 2,0 0))", LW_PARSER_CHECK_NONE);
	LWGEOM *pg_pt = lwgeom_from_wkt("POINT(0.4 0.4)", LW_PARSER_CHECK_NONE);
	LWGEOM *pg_exp = lwgeom_from_wkt("POLYGON((0 0,0 2,2 2,2 0,0 0))", LW_PARSER_CHECK_NONE);
	LWGEOM *pg_out = lwgeom_union_prec(pg_rect, pg_pt, 1);
	CU_ASSERT_PTR_NOT_NULL_FATAL(pg_out);
	LWGEOM *pg_out_norm = lwgeom_normalize(pg_out);
	LWGEOM *pg_exp_norm = lwgeom_normalize(pg_exp);
	CU_ASSERT_TRUE(pg_out_norm && pg_exp_norm && lwgeom_same(pg_out_norm, pg_exp_norm));
	lwgeom_free(pg_out_norm);
	lwgeom_free(pg_exp_norm);
	lwgeom_free(pg_out);
	lwgeom_free(pg_exp);
	lwgeom_free(pg_pt);
	lwgeom_free(pg_rect);

	/* Verify Z flag is preserved on empty Difference(Z, rect) result. */
	LWGEOM *dp = lwgeom_difference(pz, rect);
	LWGEOM *dl = lwgeom_difference(lz, rect);
	CU_ASSERT_TRUE(dp && lwgeom_is_empty(dp) && lwgeom_has_z(dp) && !lwgeom_has_m(dp));
	CU_ASSERT_TRUE(dl && lwgeom_is_empty(dl) && lwgeom_has_z(dl) && !lwgeom_has_m(dl));
	lwgeom_free(dp);
	lwgeom_free(dl);
	lwgeom_free(pz);
	lwgeom_free(lz);
	lwgeom_free(rect);
}

static void
test_geos_subdivide(void)
{
	char *ewkt = "LINESTRING(0 0, 10 10)";
	char *out_ewkt;
	LWGEOM *geom1 = lwgeom_from_wkt(ewkt, LW_PARSER_CHECK_NONE);
	/* segmentize as geography to generate a non-simple curve */
	LWGEOM *geom2 = lwgeom_segmentize_sphere(geom1, 0.002);

	LWCOLLECTION *geom3 = lwgeom_subdivide(geom2, 80);
	out_ewkt = lwgeom_to_ewkt((LWGEOM *)geom3);
	// printf("\n--------\n%s\n--------\n", out_ewkt);
	CU_ASSERT_EQUAL(2, geom3->ngeoms);
	lwfree(out_ewkt);
	lwcollection_free(geom3);

	geom3 = lwgeom_subdivide(geom2, 20);
	out_ewkt = lwgeom_to_ewkt((LWGEOM *)geom3);
	// printf("\n--------\n%s\n--------\n", out_ewkt);
	CU_ASSERT_EQUAL(8, geom3->ngeoms);
	lwfree(out_ewkt);
	lwcollection_free(geom3);

	lwgeom_free(geom2);
	lwgeom_free(geom1);
}

/* G5: preserve empty members, type, count, and order in nested collections converted to GEOS */
static void
test_lwgeom2geos_nested_empty_collections(void)
{
	GEOSContextHandle_t ctx = lwgeom_geos_context();

	{
		LWGEOM *all_empty = lwgeom_from_wkt(
		    "GEOMETRYCOLLECTION(POINT EMPTY, GEOMETRYCOLLECTION(LINESTRING EMPTY, POLYGON EMPTY), MULTIPOINT EMPTY)",
		    LW_PARSER_CHECK_NONE);
		GEOSGeometry *geos = LWGEOM2GEOS(all_empty, 0);
		const GEOSGeometry *sub;

		CU_ASSERT_PTR_NOT_NULL_FATAL(all_empty);
		CU_ASSERT_PTR_NOT_NULL_FATAL(geos);
		CU_ASSERT_EQUAL(GEOSGeomTypeId_r(ctx, geos), GEOS_GEOMETRYCOLLECTION);
		CU_ASSERT_EQUAL(GEOSGetNumGeometries_r(ctx, geos), 3);

		sub = GEOSGetGeometryN_r(ctx, geos, 0);
		CU_ASSERT_EQUAL(GEOSGeomTypeId_r(ctx, sub), GEOS_POINT);
		CU_ASSERT_EQUAL(GEOSisEmpty_r(ctx, sub), 1);

		sub = GEOSGetGeometryN_r(ctx, geos, 1);
		CU_ASSERT_EQUAL(GEOSGeomTypeId_r(ctx, sub), GEOS_GEOMETRYCOLLECTION);
		CU_ASSERT_EQUAL(GEOSGetNumGeometries_r(ctx, sub), 2);
		CU_ASSERT_EQUAL(GEOSGeomTypeId_r(ctx, GEOSGetGeometryN_r(ctx, sub, 0)), GEOS_LINESTRING);
		CU_ASSERT_EQUAL(GEOSisEmpty_r(ctx, GEOSGetGeometryN_r(ctx, sub, 0)), 1);
		CU_ASSERT_EQUAL(GEOSGeomTypeId_r(ctx, GEOSGetGeometryN_r(ctx, sub, 1)), GEOS_POLYGON);
		CU_ASSERT_EQUAL(GEOSisEmpty_r(ctx, GEOSGetGeometryN_r(ctx, sub, 1)), 1);

		sub = GEOSGetGeometryN_r(ctx, geos, 2);
		CU_ASSERT_EQUAL(GEOSGeomTypeId_r(ctx, sub), GEOS_MULTIPOINT);
		CU_ASSERT_EQUAL(GEOSisEmpty_r(ctx, sub), 1);

		GEOSGeom_destroy_r(ctx, geos);
		lwgeom_free(all_empty);
	}

	{
		LWGEOM *mixed = lwgeom_from_wkt(
		    "GEOMETRYCOLLECTION(POINT EMPTY, TRIANGLE((0 0,2 0,0 2,0 0)), GEOMETRYCOLLECTION(POINT(1 1), LINESTRING EMPTY))",
		    LW_PARSER_CHECK_NONE);
		GEOSGeometry *geos = LWGEOM2GEOS(mixed, 0);
		const GEOSGeometry *sub;

		CU_ASSERT_PTR_NOT_NULL_FATAL(mixed);
		CU_ASSERT_PTR_NOT_NULL_FATAL(geos);
		CU_ASSERT_EQUAL(GEOSGeomTypeId_r(ctx, geos), GEOS_GEOMETRYCOLLECTION);
		CU_ASSERT_EQUAL(GEOSGetNumGeometries_r(ctx, geos), 3);

		CU_ASSERT_EQUAL(GEOSGeomTypeId_r(ctx, GEOSGetGeometryN_r(ctx, geos, 0)), GEOS_POINT);
		CU_ASSERT_EQUAL(GEOSisEmpty_r(ctx, GEOSGetGeometryN_r(ctx, geos, 0)), 1);
		CU_ASSERT_EQUAL(GEOSGeomTypeId_r(ctx, GEOSGetGeometryN_r(ctx, geos, 1)), GEOS_POLYGON);
		CU_ASSERT_EQUAL(GEOSisEmpty_r(ctx, GEOSGetGeometryN_r(ctx, geos, 1)), 0);

		sub = GEOSGetGeometryN_r(ctx, geos, 2);
		CU_ASSERT_EQUAL(GEOSGeomTypeId_r(ctx, sub), GEOS_GEOMETRYCOLLECTION);
		CU_ASSERT_EQUAL(GEOSGetNumGeometries_r(ctx, sub), 2);
		CU_ASSERT_EQUAL(GEOSGeomTypeId_r(ctx, GEOSGetGeometryN_r(ctx, sub, 0)), GEOS_POINT);
		CU_ASSERT_EQUAL(GEOSisEmpty_r(ctx, GEOSGetGeometryN_r(ctx, sub, 0)), 0);
		CU_ASSERT_EQUAL(GEOSGeomTypeId_r(ctx, GEOSGetGeometryN_r(ctx, sub, 1)), GEOS_LINESTRING);
		CU_ASSERT_EQUAL(GEOSisEmpty_r(ctx, GEOSGetGeometryN_r(ctx, sub, 1)), 1);

		GEOSGeom_destroy_r(ctx, geos);
		lwgeom_free(mixed);
	}
}

extern lwallocator lwalloc_var;
extern lwreallocator lwrealloc_var;
extern lwfreeor lwfree_var;

static long subdivide_live_allocs = 0;

static void *
subdivide_count_alloc(size_t size)
{
	void *p = malloc(size);
	if (p)
		subdivide_live_allocs++;
	return p;
}

static void *
subdivide_count_realloc(void *ptr, size_t size)
{
	if (!ptr)
		return subdivide_count_alloc(size);
	return realloc(ptr, size);
}

static void
subdivide_count_free(void *ptr)
{
	if (ptr)
		subdivide_live_allocs--;
	free(ptr);
}

/* G9: snapped empty subdivision clips must not leak */
static void
test_geos_subdivide_snapped_empty_no_leak(void)
{
	lwallocator saved_alloc = lwalloc_var;
	lwreallocator saved_realloc = lwrealloc_var;
	lwfreeor saved_free = lwfree_var;

	/* Ensure GEOS context is initialized before counting liblwgeom allocations */
	(void)lwgeom_geos_context();

	lwgeom_set_handlers(subdivide_count_alloc, subdivide_count_realloc, subdivide_count_free, NULL, NULL);

	for (int i = 0; i < 2; i++)
	{
		double grid = i ? 1.0 : -1.0;
		long start = subdivide_live_allocs;
		LWGEOM *line =
		    lwgeom_from_wkt("LINESTRING(0 0,.1 .05,.2 .02,.3 .08,.35 .03,.4 .1)", LW_PARSER_CHECK_ALL);
		LWCOLLECTION *result;

		CU_ASSERT_PTR_NOT_NULL_FATAL(line);
		result = lwgeom_subdivide_prec(line, 5, grid);
		CU_ASSERT_PTR_NOT_NULL_FATAL(result);
		CU_ASSERT_EQUAL(result->ngeoms, i ? 0U : 2U);

		lwcollection_free(result);
		lwgeom_free(line);
		CU_ASSERT_EQUAL(subdivide_live_allocs - start, 0);
	}

	lwgeom_set_handlers(saved_alloc, saved_realloc, saved_free, NULL, NULL);
}

#if POSTGIS_GEOS_VERSION >= 31500
/* Another GEOS user may invoke PostGIS from a progress callback. Only
 * request interruption after the nested operation has returned. */
struct nested_geos {
	bool finished;
	bool interrupted;
};

static void
nested_progress(double fraction, const char *message, void *userdata)
{
	struct nested_geos *state = userdata;
	(void)fraction;
	(void)message;
	if (!state->finished)
	{
		LWGEOM *line = lwgeom_from_wkt("LINESTRING(1 1, 0 0)", LW_PARSER_CHECK_NONE);
		LWGEOM *normalized = lwgeom_normalize(line);
		CU_ASSERT_PTR_NOT_NULL(normalized);
		lwgeom_free(normalized);
		lwgeom_free(line);
		state->finished = true;
	}
}

static int
interrupt_after_nested_call(void *userdata)
{
	struct nested_geos *state = userdata;
	state->interrupted = state->finished;
	return state->interrupted;
}

static void
test_geos_nested_interrupt(void)
{
	struct nested_geos state = {0};
	GEOSContextHandle_t ctx = GEOS_init_r();
	GEOSGeometry *boxes[] = {GEOSGeom_createRectangle_r(ctx, 0, 0, 2, 2),
				 GEOSGeom_createRectangle_r(ctx, 1, 1, 3, 3)};
	GEOSGeometry *input = GEOSGeom_createCollection_r(ctx, GEOS_GEOMETRYCOLLECTION, boxes, 2);

	GEOSContext_setProgressCallback_r(ctx, nested_progress, &state);
	GEOSContext_setInterruptCallback_r(ctx, interrupt_after_nested_call, &state);
	GEOSGeometry *result = GEOSUnaryUnion_r(ctx, input);
	GEOSContext_setInterruptCallback_r(ctx, NULL, NULL);
	GEOSContext_setProgressCallback_r(ctx, NULL, NULL);
	CU_ASSERT_TRUE(state.finished);
	CU_ASSERT_TRUE(state.interrupted);
	CU_ASSERT_PTR_NULL(result);
	if (result)
		GEOSGeom_destroy_r(ctx, result);
	GEOSGeom_destroy_r(ctx, input);
	GEOS_finish_r(ctx);
}
#endif

static int mp_cancel_countdown = 0;
static int mp_cancel_alloc_calls = 0;
static int mp_cancel_fail_at_alloc = 0;
static int mp_cancel_fail_with_null = 0;
static void *mp_cancel_allocs[4];
static int mp_cancel_nallocs = 0;
static int mp_cancel_unexpected_frees = 0;
static jmp_buf mp_cancel_jmp;

static void
mp_cancel_interrupt_cb(void)
{
	if (mp_cancel_countdown-- <= 0)
		lwgeom_request_interrupt();
}

static void *
mp_cancel_track_alloc(size_t size)
{
	void *ptr;
	mp_cancel_alloc_calls++;
	if (mp_cancel_fail_at_alloc > 0 && mp_cancel_alloc_calls >= mp_cancel_fail_at_alloc)
	{
		if (mp_cancel_fail_with_null)
			return NULL;
		longjmp(mp_cancel_jmp, 1);
	}
	ptr = malloc(size);
	if (mp_cancel_nallocs < 4)
		mp_cancel_allocs[mp_cancel_nallocs++] = ptr;
	return ptr;
}

static void
mp_cancel_track_free(void *ptr)
{
	int k;
	if (!ptr)
		return;
	for (k = 0; k < mp_cancel_nallocs; k++)
	{
		if (mp_cancel_allocs[k] == ptr)
		{
			mp_cancel_allocs[k] = mp_cancel_allocs[--mp_cancel_nallocs];
			free(ptr);
			return;
		}
	}
	mp_cancel_unexpected_frees++;
	free(ptr);
}

static void
mp_cancel_free_tracked(void)
{
	int k;
	for (k = 0; k < mp_cancel_nallocs; k++)
		free(mp_cancel_allocs[k]);
	mp_cancel_nallocs = 0;
}

static bool mp_cancel_aborted = false;

/* Keep the loop counter and results in the caller, outside the frame
 * restored by longjmp when the allocator aborts the conversion.
 * Prevent inlining and tail-call elimination so Windows exception unwinding
 * returns to an intact establisher frame. */
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
static GEOSGeometry *
mp_cancel_convert(const LWCOLLECTION *collection, int fail_at_alloc)
{
	GEOSGeometry *geos_g = NULL;

	mp_cancel_alloc_calls = 0;
	mp_cancel_nallocs = 0;
	mp_cancel_unexpected_frees = 0;
	mp_cancel_fail_at_alloc = fail_at_alloc;
	mp_cancel_fail_with_null = 0;
	mp_cancel_aborted = false;
	if (setjmp(mp_cancel_jmp) == 0)
	{
		geos_g = lwmpoly_to_geos_checked(collection);
		mp_cancel_fail_at_alloc = 0;
		return geos_g;
	}
	mp_cancel_fail_at_alloc = 0;
	mp_cancel_aborted = true;
	return NULL;
}

static void
test_lwmpoly_to_geos_checked_cancel(void)
{
	LWGEOM *g;
	LWGEOM *g_empty;
	LWGEOM *g_mixed_empty;
	GEOSGeometry *geos_g;
	lwallocator saved_alloc = lwalloc_var;
	lwreallocator saved_realloc = lwrealloc_var;
	lwfreeor saved_free = lwfree_var;
	lwinterrupt_callback *saved_cb;
	int delay;

	g = lwgeom_from_wkt(
	    "MULTIPOLYGON("
	    "((0 0,10 0,10 10,0 10,0 0),(1 1,3 1,3 3,1 3,1 1),(5 5,7 5,7 7,5 7,5 5)),"
	    "((20 0,30 0,30 10,20 10,20 0),(21 1,23 1,23 3,21 3,21 1),(25 5,27 5,27 7,25 7,25 5)))",
	    LW_PARSER_CHECK_ALL);
	g_empty = lwgeom_from_wkt("SRID=3857;MULTIPOLYGON EMPTY", LW_PARSER_CHECK_NONE);
	g_mixed_empty = lwgeom_from_wkt("MULTIPOLYGON(EMPTY,((0 0,10 0,10 10,0 10,0 0),(1 1,3 1,3 3,1 3,1 1)))",
					LW_PARSER_CHECK_ALL);
	CU_ASSERT_PTR_NOT_NULL_FATAL(g);
	CU_ASSERT_PTR_NOT_NULL_FATAL(g_empty);
	CU_ASSERT_PTR_NOT_NULL_FATAL(g_mixed_empty);

	/* Ensure GEOS context is initialized before tracking lwalloc(). */
	(void)lwgeom_geos_context();

	/* Empty and mixed-empty inputs convert cleanly and preserve SRID. */
	geos_g = lwmpoly_to_geos_checked(lwgeom_as_lwcollection(g_empty));
	CU_ASSERT_PTR_NOT_NULL_FATAL(geos_g);
	CU_ASSERT_EQUAL(GEOSGetNumGeometries_r(lwgeom_geos_context(), geos_g), 0);
	CU_ASSERT_EQUAL(GEOSGetSRID_r(lwgeom_geos_context(), geos_g), 3857);
	GEOSGeom_destroy_r(lwgeom_geos_context(), geos_g);

	geos_g = lwmpoly_to_geos_checked(lwgeom_as_lwcollection(g_mixed_empty));
	CU_ASSERT_PTR_NOT_NULL_FATAL(geos_g);
	CU_ASSERT_EQUAL(GEOSGetNumGeometries_r(lwgeom_geos_context(), geos_g), 2);
	GEOSGeom_destroy_r(lwgeom_geos_context(), geos_g);

	/* Exactly two up-front lwalloc() calls happen before GEOS creation. */
	lwgeom_set_handlers(mp_cancel_track_alloc, saved_realloc, mp_cancel_track_free, NULL, NULL);
	geos_g = mp_cancel_convert(lwgeom_as_lwcollection(g), 3);
	lwgeom_set_handlers(saved_alloc, saved_realloc, saved_free, NULL, NULL);
	CU_ASSERT_EQUAL(mp_cancel_aborted, false);
	CU_ASSERT_EQUAL(mp_cancel_alloc_calls, 2);
	CU_ASSERT_EQUAL(mp_cancel_nallocs, 0);
	CU_ASSERT_EQUAL(mp_cancel_unexpected_frees, 0);
	if (mp_cancel_nallocs > 0)
		mp_cancel_free_tracked();
	CU_ASSERT_PTR_NOT_NULL_FATAL(geos_g);
	CU_ASSERT_EQUAL(GEOSGetNumGeometries_r(lwgeom_geos_context(), geos_g), 2);
	GEOSGeom_destroy_r(lwgeom_geos_context(), geos_g);

	/* Longjmp on either up-front lwalloc() leaves zero native GEOS objects. */
	for (delay = 1; delay <= 2; delay++)
	{
		lwgeom_set_handlers(mp_cancel_track_alloc, saved_realloc, mp_cancel_track_free, NULL, NULL);
		geos_g = mp_cancel_convert(lwgeom_as_lwcollection(g), delay);
		lwgeom_set_handlers(saved_alloc, saved_realloc, saved_free, NULL, NULL);
		/* Simulate PostgreSQL memory-context cleanup only when longjmp bypassed lwfree(). */
		if (mp_cancel_aborted)
			mp_cancel_free_tracked();
		else
		{
			CU_ASSERT_EQUAL(mp_cancel_nallocs, 0);
			if (mp_cancel_nallocs > 0)
				mp_cancel_free_tracked();
			if (geos_g)
				GEOSGeom_destroy_r(lwgeom_geos_context(), geos_g);
		}
		CU_ASSERT_EQUAL(mp_cancel_unexpected_frees, 0);
		CU_ASSERT_EQUAL(mp_cancel_aborted, true);
	}

	/* Standalone NULL-returning allocator failure on either scratch array
	 * returns NULL cleanly and frees the first array if the second fails. */
	for (delay = 1; delay <= 2; delay++)
	{
		mp_cancel_alloc_calls = 0;
		mp_cancel_nallocs = 0;
		mp_cancel_unexpected_frees = 0;
		mp_cancel_fail_at_alloc = delay;
		mp_cancel_fail_with_null = 1;
		lwgeom_set_handlers(mp_cancel_track_alloc, saved_realloc, mp_cancel_track_free, NULL, NULL);
		geos_g = lwmpoly_to_geos_checked(lwgeom_as_lwcollection(g));
		lwgeom_set_handlers(saved_alloc, saved_realloc, saved_free, NULL, NULL);
		CU_ASSERT_PTR_NULL(geos_g);
		if (geos_g)
			GEOSGeom_destroy_r(lwgeom_geos_context(), geos_g);
		CU_ASSERT_EQUAL(mp_cancel_alloc_calls, delay);
		CU_ASSERT_EQUAL(mp_cancel_nallocs, 0);
		CU_ASSERT_EQUAL(mp_cancel_unexpected_frees, 0);
		if (mp_cancel_nallocs > 0)
			mp_cancel_free_tracked();
	}
	mp_cancel_fail_at_alloc = 0;
	mp_cancel_fail_with_null = 0;

	/* Interrupt at each Pass 1 (0..1), Pass 2 polygon (2,5), and hole (3,4,6,7) checkpoint. */
	saved_cb = lwgeom_register_interrupt_callback(mp_cancel_interrupt_cb);
	for (delay = 0; delay <= 7; delay++)
	{
		mp_cancel_alloc_calls = 0;
		mp_cancel_nallocs = 0;
		mp_cancel_unexpected_frees = 0;
		lwgeom_cancel_interrupt();
		mp_cancel_countdown = delay;
		lwgeom_set_handlers(mp_cancel_track_alloc, saved_realloc, mp_cancel_track_free, NULL, NULL);
		geos_g = lwmpoly_to_geos_checked(lwgeom_as_lwcollection(g));
		lwgeom_set_handlers(saved_alloc, saved_realloc, saved_free, NULL, NULL);
		CU_ASSERT_PTR_NULL(geos_g);
		if (geos_g)
			GEOSGeom_destroy_r(lwgeom_geos_context(), geos_g);
		CU_ASSERT_EQUAL(mp_cancel_nallocs, 0);
		CU_ASSERT_EQUAL(mp_cancel_unexpected_frees, 0);
		if (mp_cancel_nallocs > 0)
			mp_cancel_free_tracked();
		CU_ASSERT_TRUE(_lwgeom_interrupt_requested);
		lwgeom_cancel_interrupt();
	}
	lwgeom_register_interrupt_callback(saved_cb);
	lwgeom_free(g_mixed_empty);
	lwgeom_free(g_empty);
	lwgeom_free(g);
}

/*
** Used by test harness to register the tests in this file.
*/
void geos_suite_setup(void);
void
geos_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("geos", NULL, NULL);
	PG_ADD_TEST(suite, test_geos_noop);
#if POSTGIS_GEOS_VERSION >= 31500
	PG_ADD_TEST(suite, test_geos_nested_interrupt);
#endif
	PG_ADD_TEST(suite, test_geos_subdivide);
	PG_ADD_TEST(suite, test_lwgeom2geos_nested_empty_collections);
	PG_ADD_TEST(suite, test_lwmpoly_to_geos_checked_cancel);
	PG_ADD_TEST(suite, test_geos_subdivide_snapped_empty_no_leak);
	PG_ADD_TEST(suite, test_geos_linemerge);
	PG_ADD_TEST(suite, test_geos_offsetcurve);
	PG_ADD_TEST(suite, test_geos_offsetcurve_crash);
	PG_ADD_TEST(suite, test_geos_makevalid);
	PG_ADD_TEST(suite, test_geos_intersection_rectangle_shortcut);
	PG_ADD_TEST(suite, test_geos_intersection_tiny_ring_edges);
	PG_ADD_TEST(suite, test_geos_intersection_rectangle_guards);
	PG_ADD_TEST(suite, test_geos_overlay_rectangle_shortcut);
	PG_ADD_TEST(suite, test_geos_overlay_rectangle_guards);
}

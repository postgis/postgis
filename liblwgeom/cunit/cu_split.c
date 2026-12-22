/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 *
 * Copyright (C) 2011-2015 Sandro Santilli <strk@kbt.io>
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#include "CUnit/Basic.h"
#include "cu_tester.h"

#include "liblwgeom.h"
#include "liblwgeom_internal.h"
#include "../lwgeom_geos.h"

static void
test_lwline_split_by_point_to(void)
{
	LWLINE *line;
	LWPOINT *point;
	LWMLINE *coll;
	int ret;

	/* Because i don't trust that much prior tests...  ;) */
	cu_error_msg_reset();

	coll = lwmline_construct_empty(SRID_UNKNOWN, 0, 0);
	CU_ASSERT_EQUAL(coll->ngeoms, 0);

	line = lwgeom_as_lwline(lwgeom_from_wkt("LINESTRING(0 0,5 5, 10 0)", LW_PARSER_CHECK_NONE));
	CU_ASSERT(line != NULL);

	point = lwgeom_as_lwpoint(lwgeom_from_wkt("POINT(0 0)", LW_PARSER_CHECK_NONE));
	ret = lwline_split_by_point_to(line, point, coll);
	CU_ASSERT_EQUAL(ret, 1);
	CU_ASSERT_EQUAL(coll->ngeoms, 0);
	lwpoint_free(point);

	point = lwgeom_as_lwpoint(lwgeom_from_wkt("POINT(10 0)", LW_PARSER_CHECK_NONE));
	ret = lwline_split_by_point_to(line, point, coll);
	CU_ASSERT_EQUAL(ret, 1);
	CU_ASSERT_EQUAL(coll->ngeoms, 0);
	lwpoint_free(point);

	point = lwgeom_as_lwpoint(lwgeom_from_wkt("POINT(5 0)", LW_PARSER_CHECK_NONE));
	ret = lwline_split_by_point_to(line, point, coll);
	CU_ASSERT_EQUAL(ret, 0);
	CU_ASSERT_EQUAL(coll->ngeoms, 0);
	lwpoint_free(point);

	point = lwgeom_as_lwpoint(lwgeom_from_wkt("POINT(5 5)", LW_PARSER_CHECK_NONE));
	ret = lwline_split_by_point_to(line, point, coll);
	CU_ASSERT_EQUAL(ret, 2);
	CU_ASSERT_EQUAL(coll->ngeoms, 2);
	lwpoint_free(point);

	point = lwgeom_as_lwpoint(lwgeom_from_wkt("POINT(2 2)", LW_PARSER_CHECK_NONE));
	ret = lwline_split_by_point_to(line, point, coll);
	CU_ASSERT_EQUAL(ret, 2);
	CU_ASSERT_EQUAL(coll->ngeoms, 4);
	lwpoint_free(point);

	point = lwgeom_as_lwpoint(lwgeom_from_wkt("POINT(5 5)", LW_PARSER_CHECK_NONE));
	ret = lwline_split_by_point_to_segment(line, point, coll, 0, NULL);
	CU_ASSERT_EQUAL(ret, 2);
	CU_ASSERT_EQUAL(coll->ngeoms, 6);
	CU_ASSERT_EQUAL(coll->geoms[5]->points->npoints, 2);
	ret = lwline_split_by_point_to_segment(line, point, coll, 2, NULL);
	CU_ASSERT_EQUAL(ret, 0);
	CU_ASSERT_EQUAL(coll->ngeoms, 6);
	lwpoint_free(point);

	point = lwgeom_as_lwpoint(lwgeom_from_wkt("POINT EMPTY", LW_PARSER_CHECK_NONE));
	ret = lwline_split_by_point_to_segment(line, point, coll, 0, NULL);
	CU_ASSERT_EQUAL(ret, 0);
	lwpoint_free(point);

	lwline_free(line);

	/* Duplicate boundary vertices must not produce a 1-point split half. */
	line = lwgeom_as_lwline(lwgeom_from_wkt("LINESTRING(0 0,0 0,10 0)", LW_PARSER_CHECK_NONE));
	point = lwgeom_as_lwpoint(lwgeom_from_wkt("POINT(0 0)", LW_PARSER_CHECK_NONE));
	ret = lwline_split_by_point_to_segment(line, point, coll, 1, NULL);
	CU_ASSERT_EQUAL(ret, 1);
	CU_ASSERT_EQUAL(coll->ngeoms, 6);
	lwpoint_free(point);
	lwline_free(line);

	line = lwgeom_as_lwline(lwgeom_from_wkt("LINESTRING(0 0,10 0,10 0)", LW_PARSER_CHECK_NONE));
	point = lwgeom_as_lwpoint(lwgeom_from_wkt("POINT(10 0)", LW_PARSER_CHECK_NONE));
	ret = lwline_split_by_point_to_segment(line, point, coll, 0, NULL);
	CU_ASSERT_EQUAL(ret, 1);
	CU_ASSERT_EQUAL(coll->ngeoms, 6);
	lwpoint_free(point);
	lwline_free(line);

	/* Single-pass projection with projected_out yields bit-identical split endpoints and Z. */
	{
		POINT4D projected = {0}, end1 = {0}, start2 = {0};
		line = lwgeom_as_lwline(lwgeom_from_wkt("LINESTRING Z(0 0 0,3 1 100)", LW_PARSER_CHECK_NONE));
		point = lwgeom_as_lwpoint(lwgeom_from_wkt("POINT Z(1 0 100)", LW_PARSER_CHECK_NONE));
		ret = lwline_split_by_point_to_segment(line, point, coll, 0, &projected);
		CU_ASSERT_EQUAL(ret, 2);
		CU_ASSERT_EQUAL(coll->ngeoms, 8);
		getPoint4d_p(coll->geoms[6]->points, coll->geoms[6]->points->npoints - 1, &end1);
		getPoint4d_p(coll->geoms[7]->points, 0, &start2);
		CU_ASSERT_EQUAL(projected.x, end1.x);
		CU_ASSERT_EQUAL(projected.y, end1.y);
		CU_ASSERT_EQUAL(projected.z, end1.z);
		CU_ASSERT_EQUAL(projected.x, start2.x);
		CU_ASSERT_EQUAL(projected.y, start2.y);
		CU_ASSERT_EQUAL(projected.z, start2.z);
		CU_ASSERT_EQUAL(projected.z, 30.0);
		lwpoint_free(point);
		lwline_free(line);
	}

	line = lwgeom_as_lwline(lwgeom_from_wkt("LINESTRING EMPTY", LW_PARSER_CHECK_NONE));
	CU_ASSERT(line != NULL);
	point = lwgeom_as_lwpoint(lwgeom_from_wkt("POINT(0 0)", LW_PARSER_CHECK_NONE));
	CU_ASSERT(point != NULL);
	ret = lwline_split_by_point_to(line, point, coll);
	CU_ASSERT_EQUAL(ret, 0); /* the point is not on the line */
	lwpoint_free(point);
	lwline_free(line);

	lwcollection_free((LWCOLLECTION *)coll);
}

static void
test_lwgeom_split(void)
{
	LWGEOM *geom, *blade, *ret, *tmp1, *tmp2;
	char *wkt, *in_wkt;

	geom = lwgeom_from_wkt("MULTILINESTRING((-5 -2,0 0),(0 0,10 10))", LW_PARSER_CHECK_NONE);
	CU_ASSERT(geom != NULL);
	blade = lwgeom_from_wkt("POINT(0 0)", LW_PARSER_CHECK_NONE);
	CU_ASSERT(blade != NULL);
	ret = lwgeom_split(geom, blade);
	CU_ASSERT(ret != NULL);
	wkt = lwgeom_to_ewkt(ret);
	in_wkt = "GEOMETRYCOLLECTION(LINESTRING(-5 -2,0 0),LINESTRING(0 0,10 10))";
	ASSERT_STRING_EQUAL(wkt, in_wkt);
	lwfree(wkt);
	lwgeom_free(ret);
	lwgeom_free(geom);
	lwgeom_free(blade);

	/* See #1311 */
	geom = lwgeom_from_wkt("LINESTRING(0 0,10 0,20 4,0 3)", LW_PARSER_CHECK_NONE);
	CU_ASSERT(geom != NULL);
	blade = lwgeom_from_wkt("POINT(10 0)", LW_PARSER_CHECK_NONE);
	ret = lwgeom_split(geom, blade);
	CU_ASSERT(ret != NULL);
	wkt = lwgeom_to_ewkt(ret);
	in_wkt = "GEOMETRYCOLLECTION(LINESTRING(0 0,10 0),LINESTRING(10 0,20 4,0 3))";
	ASSERT_STRING_EQUAL(wkt, in_wkt);
	lwfree(wkt);
	lwgeom_free(ret);
	lwgeom_free(geom);
	lwgeom_free(blade);

	/* See #2528 (1) -- memory leak test, needs valgrind to check */
	geom = lwgeom_from_wkt("SRID=1;LINESTRING(0 1,10 1)", LW_PARSER_CHECK_NONE);
	CU_ASSERT(geom != NULL);
	blade = lwgeom_from_wkt("LINESTRING(7 0,7 3)", LW_PARSER_CHECK_NONE);
	ret = lwgeom_split(geom, blade);
	CU_ASSERT(ret != NULL);
	wkt = lwgeom_to_ewkt(ret);
	in_wkt = "SRID=1;GEOMETRYCOLLECTION(LINESTRING(0 1,7 1),LINESTRING(7 1,10 1))";
	ASSERT_STRING_EQUAL(wkt, in_wkt);
	lwfree(wkt);
	lwgeom_free(ret);
	lwgeom_free(geom);
	lwgeom_free(blade);

	/* See #2528 (2) -- memory leak test, needs valgrind to check */
	geom = lwgeom_from_wkt("SRID=1;POLYGON((0 1, 10 1, 10 10, 0 10, 0 1))", LW_PARSER_CHECK_NONE);
	CU_ASSERT(geom != NULL);
	blade = lwgeom_from_wkt("LINESTRING(7 0,7 20)", LW_PARSER_CHECK_NONE);
	tmp1 = lwgeom_split(geom, blade);
	ret = lwgeom_normalize(tmp1);
	lwgeom_free(tmp1);
	CU_ASSERT(ret != NULL);
	wkt = lwgeom_to_ewkt(ret);
	tmp1 = lwgeom_from_wkt(
	    "SRID=1;GEOMETRYCOLLECTION(POLYGON((7 1,0 1,0 10,7 10,7 1)),POLYGON((7 10,10 10,10 1,7 1,7 10)))",
	    LW_PARSER_CHECK_NONE);
	tmp2 = lwgeom_normalize(tmp1);
	in_wkt = lwgeom_to_ewkt(tmp2);
	ASSERT_STRING_EQUAL(wkt, in_wkt);
	lwfree(wkt);
	lwfree(in_wkt);
	lwgeom_free(tmp1);
	lwgeom_free(tmp2);
	lwgeom_free(ret);
	lwgeom_free(geom);
	lwgeom_free(blade);

	/* Split line by multiline */
	geom = lwgeom_from_wkt("LINESTRING(0 0, 10 0)", LW_PARSER_CHECK_NONE);
	CU_ASSERT_FATAL(geom != NULL);
	blade = lwgeom_from_wkt("MULTILINESTRING((1 1,1 -1),(2 1,2 -1,3 -1,3 1))", LW_PARSER_CHECK_NONE);
	ret = lwgeom_split(geom, blade);
	if (!ret)
		printf("%s", cu_error_msg);
	CU_ASSERT_FATAL(ret != NULL);
	wkt = lwgeom_to_ewkt(ret);
	CU_ASSERT_FATAL(wkt != NULL);
	in_wkt = "GEOMETRYCOLLECTION(LINESTRING(0 0,1 0),LINESTRING(1 0,2 0),LINESTRING(2 0,3 0),LINESTRING(3 0,10 0))";
	ASSERT_STRING_EQUAL(wkt, in_wkt);
	lwfree(wkt);
	lwgeom_free(ret);
	lwgeom_free(geom);
	lwgeom_free(blade);

	/* Split line by polygon (boundary) */
	geom = lwgeom_from_wkt("LINESTRING(0 0, 10 0)", LW_PARSER_CHECK_NONE);
	CU_ASSERT_FATAL(geom != NULL);
	blade = lwgeom_from_wkt("POLYGON((1 -2,1 1,2 1,2 -1,3 -1,3 1,11 1,11 -2,1 -2))", LW_PARSER_CHECK_NONE);
	ret = lwgeom_split(geom, blade);
	if (!ret)
		printf("%s", cu_error_msg);
	CU_ASSERT_FATAL(ret != NULL);
	wkt = lwgeom_to_ewkt(ret);
	CU_ASSERT_FATAL(wkt != NULL);
	in_wkt = "GEOMETRYCOLLECTION(LINESTRING(0 0,1 0),LINESTRING(1 0,2 0),LINESTRING(2 0,3 0),LINESTRING(3 0,10 0))";
	ASSERT_STRING_EQUAL(wkt, in_wkt);
	lwfree(wkt);
	lwgeom_free(ret);
	lwgeom_free(geom);
	lwgeom_free(blade);

	/* Split line by EMPTY polygon (boundary) */
	geom = lwgeom_from_wkt("LINESTRING(0 0, 10 0)", LW_PARSER_CHECK_NONE);
	CU_ASSERT_FATAL(geom != NULL);
	blade = lwgeom_from_wkt("POLYGON EMPTY", LW_PARSER_CHECK_NONE);
	ret = lwgeom_split(geom, blade);
	if (!ret)
		printf("%s", cu_error_msg);
	CU_ASSERT_FATAL(ret != NULL);
	wkt = lwgeom_to_ewkt(ret);
	CU_ASSERT_FATAL(wkt != NULL);
	in_wkt = "GEOMETRYCOLLECTION(LINESTRING(0 0,10 0))";
	ASSERT_STRING_EQUAL(wkt, in_wkt);
	lwfree(wkt);
	lwgeom_free(ret);
	lwgeom_free(geom);
	lwgeom_free(blade);

	/* Split line by multipolygon (boundary) */
	geom = lwgeom_from_wkt("LINESTRING(0 0, 10 0)", LW_PARSER_CHECK_NONE);
	CU_ASSERT_FATAL(geom != NULL);
	blade = lwgeom_from_wkt("MULTIPOLYGON(((1 -1,1 1,2 1,2 -1,1 -1)),((3 -1,3 1,11 1,11 -1,3 -1)))",
				LW_PARSER_CHECK_NONE);
	ret = lwgeom_split(geom, blade);
	if (!ret)
		printf("%s", cu_error_msg);
	CU_ASSERT_FATAL(ret != NULL);
	wkt = lwgeom_to_ewkt(ret);
	CU_ASSERT_FATAL(wkt != NULL);
	in_wkt = "GEOMETRYCOLLECTION(LINESTRING(0 0,1 0),LINESTRING(1 0,2 0),LINESTRING(2 0,3 0),LINESTRING(3 0,10 0))";
	ASSERT_STRING_EQUAL(wkt, in_wkt);
	lwfree(wkt);
	lwgeom_free(ret);
	lwgeom_free(geom);
	lwgeom_free(blade);

	/* Split line by multipoint */
	geom = lwgeom_from_wkt("LINESTRING(0 0, 10 0)", LW_PARSER_CHECK_NONE);
	CU_ASSERT_FATAL(geom != NULL);
	blade = lwgeom_from_wkt("MULTIPOINT(2 0,8 0,4 0)", LW_PARSER_CHECK_NONE);
	ret = lwgeom_split(geom, blade);
	if (!ret)
		printf("%s", cu_error_msg);
	CU_ASSERT_FATAL(ret != NULL);
	wkt = lwgeom_to_ewkt(ret);
	CU_ASSERT_FATAL(wkt != NULL);
	in_wkt = "GEOMETRYCOLLECTION(LINESTRING(8 0,10 0),LINESTRING(0 0,2 0),LINESTRING(4 0,8 0),LINESTRING(2 0,4 0))";
	ASSERT_STRING_EQUAL(wkt, in_wkt);
	lwfree(wkt);
	lwgeom_free(ret);
	lwgeom_free(geom);
	lwgeom_free(blade);

	/* See #3401 -- robustness issue */
	geom = lwgeom_from_wkt("LINESTRING(-180 0,0 0)", LW_PARSER_CHECK_NONE);
	CU_ASSERT_PTR_NOT_NULL_FATAL(geom);
	blade = lwgeom_from_wkt("POINT(-20 0)", LW_PARSER_CHECK_NONE);
	ret = lwgeom_split(geom, blade);
	CU_ASSERT_PTR_NOT_NULL_FATAL(ret);
	{
		LWCOLLECTION *split = lwgeom_as_lwcollection(ret);
		LWLINE *l1, *l2;
		POINT2D pt;
		CU_ASSERT_PTR_NOT_NULL_FATAL(split);
		l1 = lwgeom_as_lwline(split->geoms[0]);
		CU_ASSERT_PTR_NOT_NULL_FATAL(l1);
		getPoint2d_p(l1->points, 1, &pt);
		ASSERT_DOUBLE_EQUAL(pt.x, -20);
		ASSERT_DOUBLE_EQUAL(pt.y, 0);
		l2 = lwgeom_as_lwline(split->geoms[1]);
		CU_ASSERT_PTR_NOT_NULL_FATAL(l2);
		getPoint2d_p(l2->points, 0, &pt);
		ASSERT_DOUBLE_EQUAL(pt.x, -20);
		ASSERT_DOUBLE_EQUAL(pt.y, 0);
	}
	lwgeom_free(ret);
	lwgeom_free(geom);
	lwgeom_free(blade);

	/* See #5698 -- robustness issue */
	geom = lwgeom_from_wkt(
	    "LINESTRING(15.796760167740288 69.05714853429149,15.796760167739626 69.05714853429157,15.795906966300288 69.05725770093837)",
	    LW_PARSER_CHECK_NONE);
	CU_ASSERT_FATAL(geom != NULL);
	blade = lwpoint_as_lwgeom(lwline_get_lwpoint(lwgeom_as_lwline(geom), 1));
	CU_ASSERT(blade != NULL);
	ret = lwgeom_split(geom, blade);
	CU_ASSERT_FATAL(ret != NULL);
	ASSERT_UINT_EQUAL(lwgeom_as_lwcollection(ret)->ngeoms, 2);
	lwgeom_free(ret);
	lwgeom_free(geom);
	lwgeom_free(blade);
}

static int
clean_geos_split_suite(void)
{
	lwgeom_geos_finish();
	return 0;
}

static void
test_lwgeom_split_multiline_m_dimensions(void)
{
	LWGEOM *geom, *blade, *result;

	geom = lwgeom_from_wkt("MULTILINESTRING M ((0 0 1,1 0 2),(4 0 1,6 0 2))", LW_PARSER_CHECK_NONE);
	blade = lwgeom_from_wkt("LINESTRING(5 -1,5 1)", LW_PARSER_CHECK_NONE);
	result = lwgeom_split(geom, blade);
	CU_ASSERT_PTR_NOT_NULL_FATAL(result);
	CU_ASSERT_FALSE(FLAGS_GET_M(result->flags));

	lwgeom_free(result);
	lwgeom_free(blade);
	lwgeom_free(geom);
}

static void
test_lwgeom_split_tolerance(void)
{
	static const struct {
		const char *geom_wkt;
		const char *blade_wkt;
		double tolerance;
		const char *expected_wkt;
	} cases[] = {
	    {
		"LINESTRING(0 0,2 0)",
		"MULTIPOINT(0 0,1 0.0001)",
		0.001,
		"GEOMETRYCOLLECTION(LINESTRING(1 0,2 0),LINESTRING(0 0,1 0))",
	    },
	    {
		"LINESTRING(0 0,2 0)",
		"POINT(1 0.1)",
		0.01,
		"GEOMETRYCOLLECTION(LINESTRING(0 0,2 0))",
	    },
	    {
		"LINESTRING ZM (0 0 0 1,10 0 10 11)",
		"POINT ZM (5 0.1 99 99)",
		0.2,
		"GEOMETRYCOLLECTION(LINESTRING(0 0 0 1,5 0 5 6),LINESTRING(5 0 5 6,10 0 10 11))",
	    },
	    {
		"LINESTRING(0 0,2 0)",
		"POINT EMPTY",
		1.0,
		"GEOMETRYCOLLECTION(LINESTRING(0 0,2 0))",
	    },
	    {
		"LINESTRING(0 0,2 0)",
		"POINT(1 1e160)",
		1e155,
		"GEOMETRYCOLLECTION(LINESTRING(0 0,2 0))",
	    },
	    {
		"LINESTRING(0 1e200,0 0)",
		"POINT(0.1 0)",
		1.0,
		"GEOMETRYCOLLECTION(LINESTRING(0 1e+200,0 0))",
	    },
	    {
		"LINESTRING(16777216 0,16777217 3)",
		"MULTIPOINT(16777216 1)",
		0.5,
		"GEOMETRYCOLLECTION(LINESTRING(16777216.3 0.9,16777217 3),LINESTRING(16777216 0,16777216.3 0.9))",
	    },
	    {
		"LINESTRING(0 1e200,0 0)",
		"POINT(0.1 1)",
		1.0,
		"GEOMETRYCOLLECTION(LINESTRING(0 1e+200,0 1),LINESTRING(0 1,0 0))",
	    },
	    {
		"LINESTRING(0 0,1e160 0)",
		"POINT(1e150 0)",
		1.0,
		"GEOMETRYCOLLECTION(LINESTRING(0 0,1e+150 0),LINESTRING(1e+150 0,1e+160 0))",
	    },
	    {
		"LINESTRING(0 0,2 0)",
		"POINT(1 1e160)",
		1e161,
		"GEOMETRYCOLLECTION(LINESTRING(0 0,1 0),LINESTRING(1 0,2 0))",
	    },
	    {
		"LINESTRING(0 0,1e200 0)",
		"POINT(10 100)",
		0.0,
		"GEOMETRYCOLLECTION(LINESTRING(0 0,1e+200 0))",
	    },
	    {
		"LINESTRING(0 0,10 0,10 0)",
		"POINT(10 0.05)",
		0.1,
		"GEOMETRYCOLLECTION(LINESTRING(0 0,10 0,10 0))",
	    },
	    {
		"LINESTRING(-1.7e308 -1.7e308,1.7e308 1.7e308)",
		"POINT(0.55e308 -0.25e308)",
		0.6e308,
		"GEOMETRYCOLLECTION(LINESTRING(-1.7e+308 -1.7e+308,1.5e+307 1.5e+307),LINESTRING(1.5e+307 1.5e+307,1.7e+308 1.7e+308))",
	    },
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
	{
		LWGEOM *geom = lwgeom_from_wkt(cases[i].geom_wkt, LW_PARSER_CHECK_NONE);
		LWGEOM *blade = lwgeom_from_wkt(cases[i].blade_wkt, LW_PARSER_CHECK_NONE);
		LWGEOM *ret;
		char *wkt;

		CU_ASSERT_PTR_NOT_NULL_FATAL(geom);
		CU_ASSERT_PTR_NOT_NULL_FATAL(blade);
		ret = lwgeom_split_with_tolerance(geom, blade, cases[i].tolerance);
		CU_ASSERT_PTR_NOT_NULL_FATAL(ret);
		wkt = lwgeom_to_ewkt(ret);
		CU_ASSERT_PTR_NOT_NULL_FATAL(wkt);
		ASSERT_STRING_EQUAL(wkt, cases[i].expected_wkt);
		lwfree(wkt);
		lwgeom_free(ret);
		lwgeom_free(geom);
		lwgeom_free(blade);
	}
}

/*
** Used by test harness to register the tests in this file.
*/
void split_suite_setup(void);
void
split_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("split", NULL, clean_geos_split_suite);
	PG_ADD_TEST(suite, test_lwline_split_by_point_to);
	PG_ADD_TEST(suite, test_lwgeom_split);
	PG_ADD_TEST(suite, test_lwgeom_split_multiline_m_dimensions);
	PG_ADD_TEST(suite, test_lwgeom_split_tolerance);
}

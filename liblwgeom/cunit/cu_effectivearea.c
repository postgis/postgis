/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 *
 * Copyright 2012 Sandro Santilli <strk@kbt.io>
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "CUnit/Basic.h"

#include "liblwgeom_internal.h"
#include "effectivearea.h"
#include "cu_tester.h"


static void do_test_lwgeom_effectivearea(POINTARRAY *pa,double *the_areas,int avoid_collaps)
{

	uint32_t i;
	EFFECTIVE_AREAS *ea;

	ea=initiate_effectivearea(pa);
	CU_ASSERT_PTR_NOT_NULL_FATAL(ea);
	ptarray_calc_areas(ea,avoid_collaps,1,0);

	for (i=0;i<pa->npoints;i++)
	{
		CU_ASSERT_EQUAL(ea->res_arealist[i],the_areas[i]);
	}

	destroy_effectivearea(ea);


}

static void do_test_lwgeom_effectivearea_lines(void)
{
	LWLINE *the_geom;
	int avoid_collaps=2;
	/*Line 1*/
	the_geom = (LWLINE*)lwgeom_from_wkt("LINESTRING(1 1, 0 1, 0 2, -1 4, -1 4)", LW_PARSER_CHECK_NONE);
	double the_areas1[]={FLT_MAX,0.5,0.5,0,FLT_MAX};
	do_test_lwgeom_effectivearea(the_geom->points,the_areas1,avoid_collaps);
	lwline_free(the_geom);
	/*Line 2*/
	the_geom = (LWLINE*)lwgeom_from_wkt("LINESTRING(10 10,12 8, 15 7, 18 7, 20 20, 15 21, 18 22, 10 30, 40 100)", LW_PARSER_CHECK_NONE);
	double the_areas2[]={FLT_MAX,5,1.5,55,100,4,4,300,FLT_MAX};
	do_test_lwgeom_effectivearea(the_geom->points,the_areas2,avoid_collaps);
	lwline_free(the_geom);
}



static void do_test_lwgeom_effectivearea_polys(void)
{
	LWPOLY *the_geom;
	int avoid_collaps=4;

	/*POLYGON 1*/
	the_geom = (LWPOLY*)lwgeom_from_wkt("POLYGON((10 10,12 8, 15 7, 18 7, 20 20, 15 21, 18 22, 10 30,1 99, 0 100, 10 10))", LW_PARSER_CHECK_NONE);
	double the_areas1[]={FLT_MAX,5,1.5,55,100,4,4,FLT_MAX,30,FLT_MAX,FLT_MAX};
	do_test_lwgeom_effectivearea(the_geom->rings[0],the_areas1,avoid_collaps);
	lwpoly_free(the_geom);
}

static void
assert_ewkt_equal(LWGEOM *geom, const char *expected)
{
	CU_ASSERT_PTR_NOT_NULL_FATAL(geom);
	char *actual = lwgeom_to_ewkt(geom);
	ASSERT_STRING_EQUAL(actual, expected);
	lwfree(actual);
}

static void
do_test_lwgeom_effectivearea_ring_closing(void)
{
	/* Collinear closing vertex is dropped on a polygon ring, preserved on a closed linestring. */
	LWGEOM *poly = lwgeom_from_wkt("POLYGON((0 0,10 0,20 0,20 10,10 10,10 0,0 0))", LW_PARSER_CHECK_NONE);
	LWGEOM *simplified_poly = lwgeom_set_effective_area(poly, 0, 0.1);
	assert_ewkt_equal(simplified_poly, "POLYGON((20 0,20 10,10 10,10 0,20 0))");
	lwgeom_free(simplified_poly);

	/* Outer ring never collapses below 4 points even at huge threshold. */
	LWGEOM *tri_poly = lwgeom_set_effective_area(poly, 0, 1e6);
	CU_ASSERT_PTR_NOT_NULL_FATAL(tri_poly);
	CU_ASSERT_EQUAL(lwgeom_as_lwpoly(tri_poly)->rings[0]->npoints, 4);
	lwgeom_free(tri_poly);

	/* Measured ring starts at a max-M vertex so min-M filtering keeps closure. */
	LWGEOM *measured_poly = lwgeom_set_effective_area(poly, 1, -1);
	CU_ASSERT_PTR_NOT_NULL_FATAL(measured_poly);
	const POINTARRAY *mring = lwgeom_as_lwpoly(measured_poly)->rings[0];
	CU_ASSERT_EQUAL(mring->npoints, 7);
	CU_ASSERT_EQUAL(getPoint4d(mring, 0).m, FLT_MAX);
	CU_ASSERT_EQUAL(getPoint4d(mring, mring->npoints - 1).m, FLT_MAX);
	lwgeom_free(measured_poly);
	lwgeom_free(poly);

	LWGEOM *line = lwgeom_from_wkt("LINESTRING(0 0,10 0,20 0,20 10,10 10,10 0,0 0)", LW_PARSER_CHECK_NONE);
	LWGEOM *simplified_line = lwgeom_set_effective_area(line, 0, 0.1);
	assert_ewkt_equal(simplified_line, "LINESTRING(0 0,20 0,20 10,10 10,10 0,0 0)");
	lwgeom_free(simplified_line);
	lwgeom_free(line);

	/* Degenerate <4-point polygon ring returns NULL without leaking. */
	LWGEOM *bad_poly = lwgeom_from_wkt("POLYGON((0 0,1 0,0 0))", LW_PARSER_CHECK_NONE);
	CU_ASSERT_PTR_NULL(lwgeom_set_effective_area(bad_poly, 0, 0.1));
	lwgeom_free(bad_poly);
}

static void
do_test_lwgeom_effectivearea_holes_zero_threshold(void)
{
	/* 4-point triangular hole: survives at threshold 0, carries area 0.5, collapses above 0.5. */
	LWGEOM *tri_hole =
	    lwgeom_from_wkt("POLYGON((0 0,10 0,10 10,0 10,0 0),(1 1,2 1,1 2,1 1))", LW_PARSER_CHECK_NONE);
	LWGEOM *keep_zero = lwgeom_set_effective_area(tri_hole, 0, 0.0);
	assert_ewkt_equal(keep_zero, "POLYGON((0 0,10 0,10 10,0 10,0 0),(1 1,2 1,1 2,1 1))");
	lwgeom_free(keep_zero);

	LWGEOM *measured_zero = lwgeom_set_effective_area(tri_hole, 1, 0.0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(measured_zero);
	const POINTARRAY *hring = lwgeom_as_lwpoly(measured_zero)->rings[1];
	CU_ASSERT_EQUAL(hring->npoints, 4);
	for (uint32_t i = 0; i < hring->npoints; i++)
		CU_ASSERT_DOUBLE_EQUAL(getPoint4d(hring, i).m, 0.5, 1e-12);
	lwgeom_free(measured_zero);

	LWGEOM *collapsed = lwgeom_set_effective_area(tri_hole, 0, 0.6);
	assert_ewkt_equal(collapsed, "POLYGON((0 0,10 0,10 10,0 10,0 0))");
	lwgeom_free(collapsed);
	lwgeom_free(tri_hole);

	/* Hole with collinear closing vertex: preserved at 0, rotated to non-zero M corner when measured. */
	LWGEOM *collinear_hole =
	    lwgeom_from_wkt("POLYGON((0 0,10 0,10 10,0 10,0 0),(1.5 1,2 1,2 2,1 2,1 1,1.5 1))", LW_PARSER_CHECK_NONE);
	LWGEOM *col_zero = lwgeom_set_effective_area(collinear_hole, 0, 0.0);
	assert_ewkt_equal(col_zero, "POLYGON((0 0,10 0,10 10,0 10,0 0),(1.5 1,2 1,2 2,1 2,1 1,1.5 1))");
	lwgeom_free(col_zero);

	LWGEOM *col_meas = lwgeom_set_effective_area(collinear_hole, 1, 0.0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(col_meas);
	const POINTARRAY *chring = lwgeom_as_lwpoly(col_meas)->rings[1];
	CU_ASSERT_EQUAL(chring->npoints, 6);
	CU_ASSERT_DOUBLE_EQUAL(getPoint4d(chring, 0).m, 0.5, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(getPoint4d(chring, 5).m, 0.5, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(getPoint4d(chring, 4).m, 0.0, 1e-12);
	lwgeom_free(col_meas);
	lwgeom_free(collinear_hole);

	/* Hole with duplicate closing vertex: preserved at 0, deduplicated at >0. */
	LWGEOM *dup_hole =
	    lwgeom_from_wkt("POLYGON((0 0,10 0,10 10,0 10,0 0),(1 1,1 1,2 1,1 2,1 1))", LW_PARSER_CHECK_NONE);
	LWGEOM *dup_zero = lwgeom_set_effective_area(dup_hole, 0, 0.0);
	assert_ewkt_equal(dup_zero, "POLYGON((0 0,10 0,10 10,0 10,0 0),(1 1,1 1,2 1,1 2,1 1))");
	lwgeom_free(dup_zero);
	LWGEOM *dup_pos = lwgeom_set_effective_area(dup_hole, 0, 0.1);
	assert_ewkt_equal(dup_pos, "POLYGON((0 0,10 0,10 10,0 10,0 0),(1 1,2 1,1 2,1 1))");
	lwgeom_free(dup_pos);
	lwgeom_free(dup_hole);

	/* Degenerate zero-area hole: survives at 0 with M=0, collapses above 0. */
	LWGEOM *zero_area_hole =
	    lwgeom_from_wkt("POLYGON((0 0,10 0,10 10,0 10,0 0),(1 1,2 1,3 1,1 1))", LW_PARSER_CHECK_NONE);
	LWGEOM *za_zero = lwgeom_set_effective_area(zero_area_hole, 0, 0.0);
	assert_ewkt_equal(za_zero, "POLYGON((0 0,10 0,10 10,0 10,0 0),(1 1,2 1,3 1,1 1))");
	lwgeom_free(za_zero);
	LWGEOM *za_meas = lwgeom_set_effective_area(zero_area_hole, 1, 0.0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(za_meas);
	const POINTARRAY *zahring = lwgeom_as_lwpoly(za_meas)->rings[1];
	CU_ASSERT_EQUAL(zahring->npoints, 4);
	for (uint32_t i = 0; i < zahring->npoints; i++)
		CU_ASSERT_DOUBLE_EQUAL(getPoint4d(zahring, i).m, 0.0, 1e-12);
	lwgeom_free(za_meas);
	LWGEOM *za_pos = lwgeom_set_effective_area(zero_area_hole, 0, 0.1);
	assert_ewkt_equal(za_pos, "POLYGON((0 0,10 0,10 10,0 10,0 0))");
	lwgeom_free(za_pos);
	lwgeom_free(zero_area_hole);
}

void effectivearea_suite_setup(void);
void effectivearea_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("effectivearea",NULL,NULL);
	PG_ADD_TEST(suite, do_test_lwgeom_effectivearea_lines);
	PG_ADD_TEST(suite, do_test_lwgeom_effectivearea_polys);
	PG_ADD_TEST(suite, do_test_lwgeom_effectivearea_ring_closing);
	PG_ADD_TEST(suite, do_test_lwgeom_effectivearea_holes_zero_threshold);
}

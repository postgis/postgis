/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 *
 * This is free software; you can redistribute it and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "CUnit/Basic.h"

#include "liblwgeom_internal.h"
#include "cu_tester.h"

static char *
collada_output_text(const LWGEOM *geom, int precision)
{
	lwvarlena_t *v = lwgeom_to_collada(geom, precision);
	if (!v)
		return NULL;
	size_t len = LWSIZE_GET(v->size) - LWVARHDRSZ;
	char *out = lwalloc(len + 1);
	memcpy(out, v->data, len);
	out[len] = '\0';
	lwfree(v);
	return out;
}

static void
assert_collada_contains(const char *wkt, int precision, const char *needle)
{
	LWGEOM *g = lwgeom_from_wkt(wkt, LW_PARSER_CHECK_NONE);
	CU_ASSERT_PTR_NOT_NULL_FATAL(g);
	char *out = collada_output_text(g, precision);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	if (!strstr(out, needle))
	{
		fprintf(stderr, "\nExpected substring: %s\nObtained: %s\n", needle, out);
		CU_FAIL("Missing expected COLLADA substring");
	}
	lwfree(out);
	lwgeom_free(g);
}

static void
test_collada_out_basic(void)
{
	assert_collada_contains("POINT(1 2)", 15, "<COLLADA xmlns=\"http://www.collada.org/2005/11/COLLADASchema\" version=\"1.4.1\">");
	assert_collada_contains("POINT(1 2)", 15, "<float_array id=\"geom0-positions-array\" count=\"3\">1 2 0</float_array>");
	assert_collada_contains("POINT Z (1.23456 2.34567 3.45678)", 2, "<float_array id=\"geom0-positions-array\" count=\"3\">1.23 2.35 3.46</float_array>");
	assert_collada_contains("POINT M (1 2 99)", 15, "<float_array id=\"geom0-positions-array\" count=\"3\">1 2 0</float_array>");
	assert_collada_contains("MULTIPOINT((1 2),(3 4))", 15, "<accessor source=\"#geom0-positions-array\" count=\"2\" stride=\"3\">");

	assert_collada_contains("LINESTRING(0 0,1 1,2 0)", 15, "<lines count=\"2\"><input semantic=\"VERTEX\" source=\"#geom0-vertices\" offset=\"0\"/><p>0 1 1 2</p></lines>");
	assert_collada_contains("MULTILINESTRING((0 0,1 1),(2 2,3 3))", 15, "<lines count=\"2\"><input semantic=\"VERTEX\" source=\"#geom0-vertices\" offset=\"0\"/><p>0 1 2 3</p></lines>");

	assert_collada_contains("POLYGON((0 0,4 0,4 3,0 3,0 0))", 15, "<polylist count=\"1\"><input semantic=\"VERTEX\" source=\"#geom0-vertices\" offset=\"0\"/><vcount>4</vcount><p>0 1 2 3</p></polylist>");
	assert_collada_contains("TIN(((0 0 0,1 0 0,0 1 0,0 0 0)),((1 0 0,1 1 0,0 1 0,1 0 0)))", 15, "<triangles count=\"2\"><input semantic=\"VERTEX\" source=\"#geom0-vertices\" offset=\"0\"/><p>0 1 2 3 4 5</p></triangles>");
	assert_collada_contains("TRIANGLE((0 0 0,1 0 0,0 1 0,0 0 0))", 15, "<triangles count=\"1\"><input semantic=\"VERTEX\" source=\"#geom0-vertices\" offset=\"0\"/><p>0 1 2</p></triangles>");

	assert_collada_contains(
	    "POLYHEDRALSURFACE(((0 0 0,0 0 1,0 1 1,0 1 0,0 0 0)),"
	    "((0 0 0,0 1 0,1 1 0,1 0 0,0 0 0)),"
	    "((0 0 0,1 0 0,1 0 1,0 0 1,0 0 0)),"
	    "((1 1 0,1 1 1,1 0 1,1 0 0,1 1 0)),"
	    "((0 1 0,0 1 1,1 1 1,1 1 0,0 1 0)),"
	    "((0 0 1,1 0 1,1 1 1,0 1 1,0 0 1)))",
	    15,
	    "<polylist count=\"6\">");

	assert_collada_contains("GEOMETRYCOLLECTION(POINT(1 2),LINESTRING(0 0,1 1))", 15, "<node id=\"node1\" name=\"node1\"><instance_geometry url=\"#geom1\"/></node>");
	assert_collada_contains("CIRCULARSTRING(0 0,1 1,2 0)", 2, "<lines count=");
}

static void
test_collada_out_holes_and_empty(void)
{
	/* 2D polygon with a square hole -> 8 triangles in polylist. */
	assert_collada_contains(
	    "POLYGON((0 0,10 0,10 10,0 10,0 0),(2 2,8 2,8 8,2 8,2 2))",
	    15,
	    "<polylist count=\"8\"><input semantic=\"VERTEX\" source=\"#geom0-vertices\" offset=\"0\"/><vcount>3 3 3 3 3 3 3 3</vcount>");

	/* Vertical 3D wall with a window hole -> 8 triangles in polylist. */
	assert_collada_contains(
	    "POLYGON Z ((0 0 0,10 0 0,10 0 10,0 0 10,0 0 0),(2 0 2,8 0 2,8 0 8,2 0 8,2 0 2))",
	    15,
	    "<polylist count=\"8\">");

	/* Empty geometries produce valid header-only COLLADA without library_geometries. */
	LWGEOM *empty = lwgeom_from_wkt("POLYGON EMPTY", LW_PARSER_CHECK_NONE);
	char *out = collada_output_text(empty, 15);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	CU_ASSERT_PTR_NULL(strstr(out, "<library_geometries>"));
	CU_ASSERT_PTR_NOT_NULL(strstr(out, "<up_axis>Z_UP</up_axis>"));
	lwfree(out);
	lwgeom_free(empty);
}

static void
test_collada_out_errors(void)
{
	CU_ASSERT_PTR_NULL(lwgeom_to_collada(NULL, 15));

	POINT4D pt = {.x = NAN, .y = 1.0, .z = 2.0, .m = 0.0};
	POINTARRAY *pa = ptarray_construct(true, false, 1);
	ptarray_set_point4d(pa, 0, &pt);
	LWGEOM *bad = (LWGEOM *)lwpoint_construct(0, NULL, pa);

	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(lwgeom_to_collada(bad, 15));
	CU_ASSERT_TRUE(strstr(cu_error_msg, "non-finite") != NULL);
	cu_error_msg_reset();
	lwgeom_free(bad);
}

void out_collada_suite_setup(void);
void
out_collada_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("collada_output", NULL, NULL);
	PG_ADD_TEST(suite, test_collada_out_basic);
	PG_ADD_TEST(suite, test_collada_out_holes_and_empty);
	PG_ADD_TEST(suite, test_collada_out_errors);
}

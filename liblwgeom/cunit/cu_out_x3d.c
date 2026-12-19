/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 * Copyright 2011-2016 Regina Obe
 * Copyright 2026 Darafei Praliaskouski <me@komzpa.net>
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
#include "cu_tester.h"
extern lwvarlena_t *lwgeom_to_x3d3(const LWGEOM *geom, int precision, int opts, const char *defid);

static void
do_x3d3_test(char *in, char *out, int precision, int option)
{
	LWGEOM *g = lwgeom_from_wkt(in, LW_PARSER_CHECK_NONE);
	CU_ASSERT_PTR_NOT_NULL_FATAL(g);
	lwvarlena_t *v = lwgeom_to_x3d3(g, precision, option, "");

	ASSERT_VARLENA_EQUAL(v, out);

	lwgeom_free(g);
	lwfree(v);
}

static char *
x3d3_output_text(const LWGEOM *geom, int precision, int option)
{
	lwvarlena_t *v = lwgeom_to_x3d3(geom, precision, option, "");
	if (!v)
		return NULL;

	size_t len = LWSIZE_GET(v->size) - LWVARHDRSZ;
	if (len == SIZE_MAX)
	{
		lwfree(v);
		return NULL;
	}
	char *out = lwalloc(len + 1);
	memcpy(out, v->data, len);
	out[len] = '\0';
	lwfree(v);
	return out;
}

static void
do_x3d3_contains(char *in, char *needle, int precision, int option)
{
	LWGEOM *g = lwgeom_from_wkt(in, LW_PARSER_CHECK_NONE);
	CU_ASSERT_PTR_NOT_NULL_FATAL(g);
	char *out = x3d3_output_text(g, precision, option);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);

	if (!strstr(out, needle))
	{
		fprintf(stderr, "[%s:%d]\n Expected substring: %s\n Obtained: %s\n", __FILE__, __LINE__, needle, out);
		CU_FAIL();
	}
	else
		CU_PASS();

	lwfree(out);
	lwgeom_free(g);
}

static void
do_x3d3_not_contains(char *in, char *needle, int precision, int option)
{
	LWGEOM *g = lwgeom_from_wkt(in, LW_PARSER_CHECK_NONE);
	CU_ASSERT_PTR_NOT_NULL_FATAL(g);
	char *out = x3d3_output_text(g, precision, option);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);

	if (strstr(out, needle))
	{
		fprintf(stderr, "[%s:%d]\n Unexpected substring: %s\n Obtained: %s\n", __FILE__, __LINE__, needle, out);
		CU_FAIL();
	}
	else
		CU_PASS();

	lwfree(out);
	lwgeom_free(g);
}

static void
out_x3d3_empty_polyhedral_patch(void)
{
	const char *wkb =
	    "010f0000000200000001030000000000000001030000000100000004000000000000000000000000000000000000000000000000000000000000000000f03f000000000000f03f000000000000f03f00000000000000000000000000000000";
	LWGEOM *geom = lwgeom_from_hexwkb(wkb, LW_PARSER_CHECK_NONE);
	CU_ASSERT_PTR_NOT_NULL_FATAL(geom);
	lwvarlena_t *out = lwgeom_to_x3d3(geom, 15, 0, "");
	CU_ASSERT_PTR_NOT_NULL_FATAL(out);
	lwfree(out);
	lwgeom_free(geom);
}

static void
out_x3d3_test_precision(void)
{
	/* 0 precision, i.e a round */
	do_x3d3_test("POINT(1.1111111111111 1.1111111111111 2.11111111111111)", "1 1 2", 0, 0);

	/* 3 digits precision */
	do_x3d3_test("POINT(1.1111111111111 1.1111111111111 2.11111111111111)", "1.111 1.111 2.111", 3, 0);

	/* 9 digits precision */
	do_x3d3_test(
	    "POINT(1.2345678901234 1.2345678901234 4.123456789001)", "1.23456789 1.23456789 4.123456789", 9, 0);

	/* huge data */
	do_x3d3_test("POINT(1E300 -105E-153 4E300)", "1e+300 -1e-151 4e+300", 0, 0);
}

static void
out_x3d3_test_geoms(void)
{
	/* Linestring */
	do_x3d3_test("LINESTRING(0 1 5,2 3 6,4 5 7)",
		     "<LineSet  vertexCount='3'><Coordinate point='0 1 5 2 3 6 4 5 7' /></LineSet>",
		     0,
		     0);

	/* 2D Linestring */
	do_x3d3_test("LINESTRING(0 1,2 3,4 5)",
		     "<LineSet  vertexCount='3'><Coordinate point='0 1 0 2 3 0 4 5 0' /></LineSet>",
		     0,
		     0);

	/* Closed lines keep their closing coordinate because LineSet has no index
	 * node to point back to the first vertex. */
	do_x3d3_test("LINESTRING(0 0,1 0,0 0)",
		     "<LineSet  vertexCount='3'><Coordinate point='0 0 0 1 0 0 0 0 0' /></LineSet>",
		     0,
		     0);

	/* Polygon **/
	do_x3d3_test(
	    "POLYGON((15 10 3,13.536 6.464 3,10 5 3,6.464 6.464 3,5 10 3,6.464 13.536 3,10 15 3,13.536 13.536 3,15 10 3))",
	    "<IndexedFaceSet  convex='false' coordIndex='0 1 2 3 4 5 6 7'><Coordinate point='15 10 3 13.536 6.464 3 10 5 3 6.464 6.464 3 5 10 3 6.464 13.536 3 10 15 3 13.536 13.536 3 ' /></IndexedFaceSet>",
	    3,
	    0);

	/* 2D Polygon */
	do_x3d3_test(
	    "POLYGON((0 0,1 0,1 1,0 0))",
	    "<IndexedFaceSet  convex='false' coordIndex='0 1 2'><Coordinate point='0 0 0 1 0 0 1 1 0 ' /></IndexedFaceSet>",
	    0,
	    0);

	/* TODO: Polygon - with internal ring - the answer is clearly wrong */
	/** do_x3d3_test(
	    "POLYGON((0 1 3,2 3 3,4 5 3,0 1 3),(6 7 3,8 9 3,10 11 3,6 7 3))",
		"",
	    NULL, 0); **/

	/* 2D MultiPoint */
	do_x3d3_test("MULTIPOINT(0 1,2 3,4 5)", "<Polypoint2D  point='0 1 2 3 4 5 ' />", 0, 0);

	/* 3D MultiPoint */
	do_x3d3_test(
	    "MULTIPOINT Z(0 1 1,2 3 4,4 5 5)", "<PointSet ><Coordinate point='0 1 1 2 3 4 4 5 5 ' /></PointSet>", 0, 0);
	/* 3D Multiline */
	do_x3d3_test(
	    "MULTILINESTRING Z((0 1 1,2 3 4,4 5 5),(6 7 5,8 9 8,10 11 5))",
	    "<IndexedLineSet  coordIndex='0 1 2 -1 3 4 5'><Coordinate point='0 1 1 2 3 4 4 5 5 6 7 5 8 9 8 10 11 5 ' /></IndexedLineSet>",
	    0,
	    0);
	/* 2D Multiline */
	do_x3d3_test("MULTILINESTRING((2 3,4 5))",
		     "<IndexedLineSet  coordIndex='0 1'><Coordinate point='2 3 0 4 5 0 ' /></IndexedLineSet>",
		     0,
		     0);

	/* 2D Multiline */
	do_x3d3_test(
	    "MULTILINESTRING((0 1,2 3,4 5),(6 7,8 9,10 11))",
	    "<IndexedLineSet  coordIndex='0 1 2 -1 3 4 5'><Coordinate point='0 1 0 2 3 0 4 5 0 6 7 0 8 9 0 10 11 0 ' /></IndexedLineSet>",
	    0,
	    0);

	/* Empty interior rings must not generate coordinate indices. */
	{
		LWGEOM *geom = lwgeom_from_wkt("MULTIPOLYGON(((0 0,1 0,1 1,0 0)))", LW_PARSER_CHECK_NONE);
		LWCOLLECTION *multi = (LWCOLLECTION *)geom;
		LWPOLY *poly = (LWPOLY *)multi->geoms[0];
		poly->rings = lwrealloc(poly->rings, sizeof(POINTARRAY *) * 2);
		poly->rings[1] = ptarray_construct_empty(LW_FALSE, LW_FALSE, 0);
		poly->nrings = 2;
		poly->maxrings = 2;
		char *text = x3d3_output_text(geom, 0, 0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(text);
		/* Search only a terminated copy: the output's varlena payload is not a C string. */
		CU_ASSERT_PTR_NOT_NULL(strstr(text, "coordIndex='0 1 2 -1 '"));
		lwfree(text);
		lwgeom_free(geom);
	}

	/* MultiPolygon */
	do_x3d3_test(
	    "MULTIPOLYGON(((0 1 1,2 3 1,4 5 1,0 1 1)),((6 7 1,8 9 1,10 11 1,6 7 1)))",
	    "<IndexedFaceSet  convex='false' coordIndex='0 1 2 -1 3 4 5'><Coordinate point='0 1 1 2 3 1 4 5 1 6 7 1 8 9 1 10 11 1 ' /></IndexedFaceSet>",
	    0,
	    0);
	/* 2D MultiPolygon */
	do_x3d3_test(
	    "MULTIPOLYGON(((0 0,1 0,0 1,0 0)))",
	    "<IndexedFaceSet  convex='false' coordIndex='0 1 2'><Coordinate point='0 0 0 1 0 0 0 1 0 ' /></IndexedFaceSet>",
	    0,
	    0);

	/* 2D MultiPolygon */
	do_x3d3_test(
	    "MULTIPOLYGON(((0 1,2 3,4 5,0 1)),((6 7,8 9,10 11,6 7)))",
	    "<IndexedFaceSet  convex='false' coordIndex='0 1 2 -1 3 4 5'><Coordinate point='0 1 0 2 3 0 4 5 0 6 7 0 8 9 0 10 11 0 ' /></IndexedFaceSet>",
	    0,
	    0);

	/* PolyhedralSurface */
	do_x3d3_test(
	    "POLYHEDRALSURFACE( ((0 0 0, 0 0 1, 0 1 1, 0 1 0, 0 0 0)), ((0 0 0, 0 1 0, 1 1 0, 1 0 0, 0 0 0)), ((0 0 0, 1 0 0, 1 0 1, 0 0 1, 0 0 0)), ((1 1 0, 1 1 1, 1 0 1, 1 0 0, 1 1 0)), ((0 1 0, 0 1 1, 1 1 1, 1 1 0, 0 1 0)), ((0 0 1, 1 0 1, 1 1 1, 0 1 1, 0 0 1)) )",
	    "<IndexedFaceSet convex='false'  coordIndex='0 1 2 3 -1 4 5 6 7 -1 8 9 10 11 -1 12 13 14 15 -1 16 17 18 19 -1 20 21 22 23'><Coordinate point='0 0 0 0 0 1 0 1 1 0 1 0 0 0 0 0 1 0 1 1 0 1 0 0 0 0 0 1 0 0 1 0 1 0 0 1 1 1 0 1 1 1 1 0 1 1 0 0 0 1 0 0 1 1 1 1 1 1 1 0 0 0 1 1 0 1 1 1 1 0 1 1' /></IndexedFaceSet>",
	    0,
	    0);

	/* GeometryCollection with 2D Polygon */
	do_x3d3_test(
	    "GEOMETRYCOLLECTION(POLYGON((0 0,1 0,1 1,0 0)))",
	    "<Shape><IndexedFaceSet  convex='false' coordIndex='0 1 2'><Coordinate point='0 0 0 1 0 0 1 1 0 ' /></IndexedFaceSet></Shape>",
	    0,
	    0);

	do_x3d3_test(
	    "GEOMETRYCOLLECTION(POINT(0 1 3),LINESTRING(2 3 3,4 5 3))",
	    "<Shape><PointSet ><Coordinate point='0 1 3 ' /></PointSet></Shape><Shape><LineSet  vertexCount='2'><Coordinate point='2 3 3 4 5 3' /></LineSet></Shape>",
	    0,
	    0);

	do_x3d3_test("GEOMETRYCOLLECTION(POINT(1 2),POINT(3 4))",
		     "<Shape><Polypoint2D  point='1 2 ' /></Shape><Shape><Polypoint2D  point='3 4 ' /></Shape>",
		     0,
		     0);

	do_x3d3_contains("GEOMETRYCOLLECTION(TRIANGLE((0 0,1 1,0 1,0 0)))", "<Shape><IndexedTriangleSet", 0, 0);

	do_x3d3_not_contains(
	    "GEOMETRYCOLLECTION(GEOMETRYCOLLECTION(POINT(0 0),LINESTRING(0 0,1 1)))", "<Shape><Shape>", 0, 0);

	/* 2D PolyhedralSurface still needs 3D Coordinate tuples */
	do_x3d3_test(
	    "POLYHEDRALSURFACE(((0 0,0 1,1 1,0 0)))",
	    "<IndexedFaceSet convex='false'  coordIndex='0 1 2'><Coordinate point='0 0 0 0 1 0 1 1 0' /></IndexedFaceSet>",
	    0,
	    0);

	/* TODO:  Implement Empty GeometryCollection correctly or throw a not-implemented */
	/** do_x3d3_test(
	    "GEOMETRYCOLLECTION EMPTY",
	    "",
	    NULL, 0); **/

	/* Non-NURBS curves are linearized before output */
	do_x3d3_contains("CIRCULARSTRING(-2 0 1,0 2 1,2 0 1,0 2 1,2 4 1)",
			 "<LineSet  vertexCount='129'><Coordinate point='-2 0 1",
			 0,
			 0);

	do_x3d3_contains("CIRCULARSTRING(0 0 1,1 1 1,2 0 1,1 -1 1,0 0 1)",
			 "<LineSet  vertexCount='129'><Coordinate point='0 0 1",
			 0,
			 0);

	do_x3d3_contains("COMPOUNDCURVE(CIRCULARSTRING(0 0 1,1 1 1,1 0 1),(1 0 1,0 1 1))",
			 "<LineSet  vertexCount='98'><Coordinate point='0 0 1",
			 0,
			 0);

	do_x3d3_contains(
	    "CURVEPOLYGON(CIRCULARSTRING(0 0 1,1 1 1,2 0 1,1 -1 1,0 0 1))", "<IndexedFaceSet  convex='false'", 0, 0);

	do_x3d3_contains("GEOMETRYCOLLECTION(CIRCULARSTRING(0 0 1,1 1 1,2 0 1))", "<Shape><LineSet", 0, 0);

	do_x3d3_contains("GEOMETRYCOLLECTION(COMPOUNDCURVE(CIRCULARSTRING(0 0 1,1 1 1,1 0 1),(1 0 1,0 1 1)))",
			 "<Shape><LineSet",
			 0,
			 0);

	do_x3d3_contains("GEOMETRYCOLLECTION(CURVEPOLYGON(CIRCULARSTRING(0 0 1,1 1 1,2 0 1,1 -1 1,0 0 1)))",
			 "<Shape><IndexedFaceSet",
			 0,
			 0);

	do_x3d3_test(
	    "NURBSCURVE(2, (0 0, 1 1, 2 0))",
	    "<NurbsCurve  order='3' knot='0 0 0 1 1 1' weight='1 1 1'><Coordinate containerField='controlPoint' point='0 0 0 1 1 0 2 0 0' /></NurbsCurve>",
	    0,
	    0);

	do_x3d3_test(
	    "NURBSCURVE(2, (0 0, 1 1, 2 0), (1, 2, 1), (0, 0, 0, 1, 1, 1))",
	    "<NurbsCurve  order='3' knot='0 0 0 1 1 1' weight='1 2 1'><Coordinate containerField='controlPoint' point='0 0 0 1 1 0 2 0 0' /></NurbsCurve>",
	    0,
	    0);

	do_x3d3_not_contains("NURBSCURVE(2, (0 0, 1 1, 2 0))", "<LineSet", 0, 0);

	do_x3d3_contains("GEOMETRYCOLLECTION(NURBSCURVE(2, (0 0, 1 1, 2 0)))", "<Shape><NurbsCurve", 0, 0);

	do_x3d3_contains("SRID=4326;NURBSCURVE(2, (0 0, 1 1, 2 0))",
			 "><GeoCoordinate containerField='controlPoint' geoSystem='\"GD\" \"WE\" \"longitude_first\"'",
			 0,
			 2);

	do_x3d3_contains("GEOMETRYCOLLECTION(CIRCULARSTRING(0 0,1 1,2 0),TIN(((0 0,1 1,0 1,0 0))))",
			 "</IndexedTriangleSet></Shape>",
			 0,
			 0);
}

static void
out_x3d3_test_option(void)
{
	/* 0 precision, flip coordinates*/
	do_x3d3_test("POINT(3.1111111111111 1.1111111111111 2.11111111111111)", "1 3 2", 0, 1);

	/* geocoordinate long,lat*/
	do_x3d3_test(
	    "SRID=4326;POLYGON((15 10 3,13.536 6.464 3,10 5 3,6.464 6.464 3,5 10 3,6.464 13.536 3,10 15 3,13.536 13.536 3,15 10 3))",
	    "<IndexedFaceSet  convex='false' coordIndex='0 1 2 3 4 5 6 7'><GeoCoordinate geoSystem='\"GD\" \"WE\" \"longitude_first\"' point='15 10 3 13.536 6.464 3 10 5 3 6.464 6.464 3 5 10 3 6.464 13.536 3 10 15 3 13.536 13.536 3 ' /></IndexedFaceSet>",
	    3,
	    2);

	/* geocoordinate lat long*/
	do_x3d3_test(
	    "SRID=4326;POLYGON((15 10 3,13.536 6.464 3,10 5 3,6.464 6.464 3,5 10 3,6.464 13.536 3,10 15 3,13.536 13.536 3,15 10 3))",
	    "<IndexedFaceSet  convex='false' coordIndex='0 1 2 3 4 5 6 7'><GeoCoordinate geoSystem='\"GD\" \"WE\" \"latitude_first\"' point='10 15 3 6.464 13.536 3 5 10 3 6.464 6.464 3 10 5 3 13.536 6.464 3 15 10 3 13.536 13.536 3 ' /></IndexedFaceSet>",
	    3,
	    3);

	do_x3d3_test(
	    "GEOMETRYCOLLECTION(POINT(0 1 3),LINESTRING(2 3 3,4 5 3))",
	    "<PointSet ><Coordinate point='0 1 3 ' /></PointSet> <LineSet  vertexCount='2'><Coordinate point='2 3 3 4 5 3' /></LineSet>",
	    0,
	    LW_X3D_SKIP_COLLECTION_SHAPES);

	do_x3d3_test(
	    "GEOMETRYCOLLECTION(POINT(0 1 3),POINT(2 3 4))",
	    "<PointSet ><Coordinate point='0 1 3 ' /></PointSet> <PointSet ><Coordinate point='2 3 4 ' /></PointSet>",
	    0,
	    LW_X3D_SKIP_COLLECTION_SHAPES);

	do_x3d3_test(
	    "GEOMETRYCOLLECTION(POINT(0 1 3),POLYGON((2 3 3,4 5 3,6 7 3,2 3 3)))",
	    "<PointSet ><Coordinate point='0 1 3 ' /></PointSet> <IndexedFaceSet  convex='false' coordIndex='0 1 2'><Coordinate point='2 3 3 4 5 3 6 7 3 ' /></IndexedFaceSet>",
	    0,
	    LW_X3D_SKIP_COLLECTION_SHAPES);

	do_x3d3_test(
	    "GEOMETRYCOLLECTION(POINT(0 1),POLYGON((2 3,4 5,6 7,2 3)))",
	    "<Polypoint2D  point='0 1 ' /> <IndexedFaceSet  convex='false' coordIndex='0 1 2'><Coordinate point='2 3 0 4 5 0 6 7 0 ' /></IndexedFaceSet>",
	    0,
	    LW_X3D_SKIP_COLLECTION_SHAPES);

	do_x3d3_test(
	    "GEOMETRYCOLLECTION(POINT(0 1),LINESTRING(2 3,4 5))",
	    "<Polypoint2D  point='0 1 ' /> <LineSet  vertexCount='2'><Coordinate point='2 3 0 4 5 0' /></LineSet>",
	    0,
	    LW_X3D_SKIP_COLLECTION_SHAPES);

	do_x3d3_test(
	    "GEOMETRYCOLLECTION(POINT(0 1 3),GEOMETRYCOLLECTION(LINESTRING(2 3 3,4 5 3)))",
	    "<PointSet ><Coordinate point='0 1 3 ' /></PointSet> <LineSet  vertexCount='2'><Coordinate point='2 3 3 4 5 3' /></LineSet>",
	    0,
	    LW_X3D_SKIP_COLLECTION_SHAPES);
	/* Degenerate boxes and vertical planes retain their dimensions. */
	do_x3d3_test("POINT(1 2)", "<PointSet ><Coordinate point='1 2 0 ' /></PointSet>", 0, LW_X3D_USE_BBOX);
	do_x3d3_test("POINT Z(1 2 3)", "<PointSet ><Coordinate point='1 2 3 ' /></PointSet>", 0, LW_X3D_USE_BBOX);
	do_x3d3_test(
	    "SRID=4326;POINT Z(1 2 3)",
	    "<PointSet ><GeoCoordinate geoSystem='\"GD\" \"WE\" \"latitude_first\"' point='2 1 3 ' /></PointSet>",
	    0,
	    LW_X3D_USE_BBOX | LW_X3D_USE_GEOCOORDS | LW_X3D_FLIP_XY);
	do_x3d3_test("LINESTRING EMPTY", "", 0, LW_X3D_USE_BBOX);
	do_x3d3_test("GEOMETRYCOLLECTION(POINT EMPTY)", "", 0, LW_X3D_USE_BBOX);
	do_x3d3_test("LINESTRING Z(5 2 3,3 2 3,1 2 3)",
		     "<LineSet  vertexCount='2'><Coordinate point='1 2 3 5 2 3' /></LineSet>",
		     0,
		     LW_X3D_USE_BBOX);
	do_x3d3_test("LINESTRING Z(1 2 9,1 2 5,1 2 3)",
		     "<LineSet  vertexCount='2'><Coordinate point='1 2 3 1 2 9' /></LineSet>",
		     0,
		     LW_X3D_USE_BBOX);
	do_x3d3_test(
	    "LINESTRING Z(1 2 3,1 5 9)",
	    "<IndexedFaceSet  convex='false' solid='false' coordIndex='0 1 2 3'><Coordinate point='1 2 3 1 5 3 1 5 9 1 2 9 ' /></IndexedFaceSet>",
	    0,
	    LW_X3D_USE_BBOX);
	do_x3d3_test(
	    "LINESTRING Z(1 2 3,4 2 9)",
	    "<IndexedFaceSet  convex='false' solid='false' coordIndex='0 1 2 3'><Coordinate point='1 2 3 4 2 3 4 2 9 1 2 9 ' /></IndexedFaceSet>",
	    0,
	    LW_X3D_USE_BBOX);
	do_x3d3_test(
	    "SRID=4326;LINESTRING(1 2,3 4)",
	    "<IndexedFaceSet  convex='false' solid='false' coordIndex='0 1 2 3'><GeoCoordinate geoSystem='\"GD\" \"WE\" \"longitude_first\"' point='1 2 0 1 4 0 3 4 0 3 2 0 ' /></IndexedFaceSet>",
	    0,
	    LW_X3D_USE_BBOX | LW_X3D_USE_GEOCOORDS);
	do_x3d3_test(
	    "SRID=4326;LINESTRING(1 2,3 4)",
	    "<IndexedFaceSet  convex='false' solid='false' coordIndex='0 1 2 3'><GeoCoordinate geoSystem='\"GD\" \"WE\" \"latitude_first\"' point='2 1 0 4 1 0 4 3 0 2 3 0 ' /></IndexedFaceSet>",
	    0,
	    LW_X3D_USE_BBOX | LW_X3D_USE_GEOCOORDS | LW_X3D_FLIP_XY);
	do_x3d3_test(
	    "GEOMETRYCOLLECTION(POINT(1 2),POINT(3 4))",
	    "<IndexedFaceSet  convex='false' solid='false' coordIndex='0 1 2 3'><Coordinate point='1 2 0 1 4 0 3 4 0 3 2 0 ' /></IndexedFaceSet>",
	    0,
	    LW_X3D_USE_BBOX | LW_X3D_SKIP_COLLECTION_SHAPES);
	do_x3d3_test(
	    "CIRCULARSTRING(0 0,1 1,2 0)",
	    "<IndexedFaceSet  convex='false' solid='false' coordIndex='0 1 2 3'><Coordinate point='0 0 0 0 1 0 2 1 0 2 0 0 ' /></IndexedFaceSet>",
	    0,
	    LW_X3D_USE_BBOX);
	do_x3d3_test(
	    "NURBSCURVE(2, (0 0, 1 1, 2 0))",
	    "<IndexedFaceSet  convex='false' solid='false' coordIndex='0 1 2 3'><Coordinate point='0 0 0 0 0.5 0 2 0.5 0 2 0 0 ' /></IndexedFaceSet>",
	    1,
	    LW_X3D_USE_BBOX);

	/* A 3D box emits all six faces. */
	do_x3d3_test(
	    "LINESTRING Z(1 2 3,4 5 9)",
	    "<IndexedFaceSet convex='false'  coordIndex='0 1 2 3 -1 4 5 6 7 -1 8 9 10 11 -1 12 13 14 15 -1 16 17 18 19 -1 20 21 22 23'><Coordinate point='1 2 3 1 5 3 4 5 3 4 2 3 1 2 9 4 2 9 4 5 9 1 5 9 1 2 3 1 2 9 1 5 9 1 5 3 4 2 3 4 5 3 4 5 9 4 2 9 1 2 3 4 2 3 4 2 9 1 2 9 1 5 3 1 5 9 4 5 9 4 5 3' /></IndexedFaceSet>",
	    0,
	    LW_X3D_USE_BBOX);

	/* Reflecting a Cartesian box also reverses its outward face winding. */
	do_x3d3_contains("LINESTRING Z(1 2 3,4 5 9)", "ccw='false'", 0, LW_X3D_USE_BBOX | LW_X3D_FLIP_XY);

	/* axis-aligned bounding box */
	do_x3d3_test(
	    "LINESTRING(2 8,3 7,10 11)",
	    "<IndexedFaceSet  convex='false' solid='false' coordIndex='0 1 2 3'><Coordinate point='2 7 0 2 11 0 10 11 0 10 7 0 ' /></IndexedFaceSet>",
	    0,
	    LW_X3D_USE_BBOX);

	do_x3d3_test(
	    "LINESTRING(0 0,5e-13 1)",
	    "<IndexedFaceSet  convex='false' solid='false' coordIndex='0 1 2 3'><Coordinate point='0 0 0 0 1 0 5e-13 1 0 5e-13 0 0 ' /></IndexedFaceSet>",
	    15,
	    LW_X3D_USE_BBOX);

	/* bounding box with flipped coordinates */
	do_x3d3_test(
	    "LINESTRING(2 8,3 7,10 11)",
	    "<IndexedFaceSet  convex='false' solid='false' coordIndex='0 1 2 3'><Coordinate point='7 2 0 11 2 0 11 10 0 7 10 0 ' /></IndexedFaceSet>",
	    0,
	    LW_X3D_USE_BBOX | LW_X3D_FLIP_XY);

	/* bounding box of a planar 3D input */
	do_x3d3_test(
	    "LINESTRING Z(1 2 3,4 6 3)",
	    "<IndexedFaceSet  convex='false' solid='false' coordIndex='0 1 2 3'><Coordinate point='1 2 3 1 6 3 4 6 3 4 2 3 ' /></IndexedFaceSet>",
	    0,
	    LW_X3D_USE_BBOX);
}

/*
** Used by test harness to register the tests in this file.
*/
void out_x3d_suite_setup(void);
void
out_x3d_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("x3d_output", NULL, NULL);
	PG_ADD_TEST(suite, out_x3d3_test_precision);
	PG_ADD_TEST(suite, out_x3d3_test_geoms);
	PG_ADD_TEST(suite, out_x3d3_test_option);
	PG_ADD_TEST(suite, out_x3d3_empty_polyhedral_patch);
}

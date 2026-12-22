/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************
 *
 * Copyright 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 **********************************************************************/

#include <math.h>
#include <string.h>
#include "CUnit/Basic.h"
#include "cu_tester.h"
#include "../liblwgeom_internal.h"

static LWGEOM *
make_rotated_rect_geom(double ox, double oy, double w, double h, double angle_deg)
{
	double rad = angle_deg * M_PI / 180.0;
	double c = cos(rad);
	double s = sin(rad);
	AFFINE affine = {c, -s, 0.0, s, c, 0.0, 0.0, 0.0, 1.0, ox, oy, 0.0};
	LWGEOM *poly = lwpoly_as_lwgeom(lwpoly_construct_envelope(0, 0.0, 0.0, w, h));
	lwgeom_affine(poly, &affine);
	return poly;
}

static void
assert_is_valid_inscribed_rect(const LWGEOM *poly_geom,
			       const LWGEOM *rect_geom,
			       double expected_area_min,
			       double expected_area_max,
			       double expected_aspect)
{
	LWPOLY *rect;
	POINTARRAY *pa;
	POINT2D p[5];
	double dx0, dy0, dx1, dy1, len0, len1, dot, area;

	CU_ASSERT_PTR_NOT_NULL_FATAL(rect_geom);
	CU_ASSERT_EQUAL(rect_geom->type, POLYGONTYPE);
	CU_ASSERT_EQUAL(rect_geom->srid, poly_geom->srid);
	CU_ASSERT_FALSE(lwgeom_is_empty(rect_geom));

	rect = (LWPOLY *)rect_geom;
	CU_ASSERT_EQUAL(rect->nrings, 1);
	pa = rect->rings[0];
	CU_ASSERT_EQUAL(pa->npoints, 5);

	for (uint32_t i = 0; i < 5; i++)
		getPoint2d_p(pa, i, &p[i]);

	CU_ASSERT_DOUBLE_EQUAL(p[0].x, p[4].x, 1e-9);
	CU_ASSERT_DOUBLE_EQUAL(p[0].y, p[4].y, 1e-9);

	dx0 = p[1].x - p[0].x;
	dy0 = p[1].y - p[0].y;
	dx1 = p[2].x - p[1].x;
	dy1 = p[2].y - p[1].y;
	len0 = hypot(dx0, dy0);
	len1 = hypot(dx1, dy1);
	dot = dx0 * dx1 + dy0 * dy1;

	CU_ASSERT_TRUE(len0 > 0.0);
	CU_ASSERT_TRUE(len1 > 0.0);
	CU_ASSERT_DOUBLE_EQUAL(dot / (len0 * len1), 0.0, 1e-7);

	/* Opposite edges equal */
	CU_ASSERT_DOUBLE_EQUAL(hypot(p[3].x - p[2].x, p[3].y - p[2].y), len0, 1e-7);
	CU_ASSERT_DOUBLE_EQUAL(hypot(p[0].x - p[3].x, p[0].y - p[3].y), len1, 1e-7);

	if (expected_aspect > 0.0)
		CU_ASSERT_DOUBLE_EQUAL(len0 / len1, expected_aspect, 1e-5);

	area = fabs(lwgeom_area(rect_geom));
	CU_ASSERT_TRUE(area >= expected_area_min);
	CU_ASSERT_TRUE(area <= expected_area_max);

	/* Center inside original polygon when single polygon */
	if (poly_geom->type == POLYGONTYPE)
	{
		POINT2D c;
		c.x = 0.5 * (p[0].x + p[2].x);
		c.y = 0.5 * (p[0].y + p[2].y);
		CU_ASSERT_TRUE(lwpoly_contains_point((const LWPOLY *)poly_geom, &c));
	}
}

static void
test_inscribed_rect_basic_shapes(void)
{
	/* Axis-aligned 10x10 square */
	LWGEOM *g = lwgeom_from_wkt("SRID=4326;POLYGON((0 0,10 0,10 10,0 10,0 0))", LW_PARSER_CHECK_NONE);
	LWGEOM *r = lwgeom_maximum_inscribed_rectangle(g, 0.0, 0, 0.0);
	assert_is_valid_inscribed_rect(g, r, 99.99, 100.01, 0.0);
	lwgeom_free(r);
	lwgeom_free(g);

	/* Right triangle (0,0)-(10,0)-(0,10): max rectangle area = 25 */
	g = lwgeom_from_wkt("POLYGON((0 0,10 0,0 10,0 0))", LW_PARSER_CHECK_NONE);
	r = lwgeom_maximum_inscribed_rectangle(g, 0.0, 0, 0.0);
	assert_is_valid_inscribed_rect(g, r, 24.99, 25.01, 0.0);
	lwgeom_free(r);
	lwgeom_free(g);

	/* Axis-aligned aspect_ratio=2 inside 10x10 square -> 10x5 = 50 */
	g = lwgeom_from_wkt("POLYGON((0 0,10 0,10 10,0 10,0 0))", LW_PARSER_CHECK_NONE);
	r = lwgeom_maximum_inscribed_rectangle(g, 2.0, 1, 0.0);
	assert_is_valid_inscribed_rect(g, r, 49.99, 50.01, 2.0);
	lwgeom_free(r);
	lwgeom_free(g);
}

static void
test_inscribed_rect_rotated_and_circle(void)
{
	/* 10x10 square rotated 37 degrees */
	LWGEOM *g = make_rotated_rect_geom(100.0, 200.0, 10.0, 10.0, 37.0);
	LWGEOM *r = lwgeom_maximum_inscribed_rectangle(g, 0.0, 0, 0.0);
	LWGEOM *r_aa;
	LWPOLY *circle;

	assert_is_valid_inscribed_rect(g, r, 99.9, 100.01, 0.0);

	/* Compare with angle=0 forced axis-aligned rectangle (must be much smaller) */
	r_aa = lwgeom_maximum_inscribed_rectangle(g, 0.0, 1, 0.0);
	assert_is_valid_inscribed_rect(g, r_aa, 30.0, 60.0, 0.0);
	CU_ASSERT_TRUE(lwgeom_area(r) > lwgeom_area(r_aa) * 1.5);
	lwgeom_free(r);
	lwgeom_free(r_aa);
	lwgeom_free(g);

	/* Inscribed 128-gon circle radius 10 -> max inscribed square area = 2 * R^2 = 200 */
	circle = lwpoly_construct_circle(0, 50.0, -25.0, 10.0, 32, LW_FALSE);
	r = lwgeom_maximum_inscribed_rectangle(lwpoly_as_lwgeom(circle), 0.0, 0, 0.0);
	assert_is_valid_inscribed_rect(lwpoly_as_lwgeom(circle), r, 199.0, 200.1, 0.0);
	lwgeom_free(r);

	/* Aspect ratio r=2.0 in circle radius R=10: area = 4 * r * R^2 / (r^2 + 1) = 160 */
	r = lwgeom_maximum_inscribed_rectangle(lwpoly_as_lwgeom(circle), 2.0, 0, 0.0);
	assert_is_valid_inscribed_rect(lwpoly_as_lwgeom(circle), r, 159.0, 160.1, 2.0);
	lwgeom_free(r);
	lwpoly_free(circle);
}

static void
test_inscribed_rect_nonconvex_holes_multipoly(void)
{
	/* L-shape: arm 1 (0,0)-(100,20), arm 2 (0,0)-(20,80). Max rect is 100x20 = 2000 (0 deg). */
	LWGEOM *g = lwgeom_from_wkt("POLYGON((0 0,100 0,100 20,20 20,20 80,0 80,0 0))", LW_PARSER_CHECK_NONE);
	LWGEOM *r = lwgeom_maximum_inscribed_rectangle(g, 0.0, 0, 0.0);
	assert_is_valid_inscribed_rect(g, r, 1999.0, 2000.1, 0.0);
	lwgeom_free(r);
	lwgeom_free(g);

	/* Square 100x100 with central hole (40,40)-(60,60): max rect is 100x40 = 4000 */
	g = lwgeom_from_wkt("POLYGON((0 0,100 0,100 100,0 100,0 0),(40 40,40 60,60 60,60 40,40 40))",
			    LW_PARSER_CHECK_NONE);
	r = lwgeom_maximum_inscribed_rectangle(g, 0.0, 0, 0.0);
	assert_is_valid_inscribed_rect(g, r, 3995.0, 4000.1, 0.0);
	lwgeom_free(r);
	lwgeom_free(g);

	/* MultiPolygon at UTM coordinates: component 2 is larger (30x20 = 600 vs 10x10 = 100) */
	g = lwgeom_from_wkt(
	    "SRID=32637;MULTIPOLYGON(((0 0,10 0,10 10,0 10,0 0)),((500000 4600000,500030 4600000,500030 4600020,500000 4600020,500000 4600000)))",
	    LW_PARSER_CHECK_NONE);
	r = lwgeom_maximum_inscribed_rectangle(g, 0.0, 0, 0.0);
	assert_is_valid_inscribed_rect(g, r, 599.5, 600.1, 0.0);
	lwgeom_free(r);
	lwgeom_free(g);

	/* Quarter-turn aspect=2.0 L-shape reproducer (must stay inside 5x8 arm with area ~32) */
	g = lwgeom_from_wkt("POLYGON((0 0,9 0,9 1,5 1,5 8,0 8,0 0))", LW_PARSER_CHECK_NONE);
	r = lwgeom_maximum_inscribed_rectangle(g, 2.0, 0, 0.0);
	assert_is_valid_inscribed_rect(g, r, 31.8, 32.01, 2.0);
	lwgeom_free(r);
	lwgeom_free(g);
}

static void
test_inscribed_rect_corridors_and_edge_cases(void)
{
	/* Thin 100:1 diagonal strip rotated 30 degrees: area = 100 */
	LWGEOM *g = make_rotated_rect_geom(0.0, 0.0, 100.0, 1.0, 30.0);
	LWGEOM *r = lwgeom_maximum_inscribed_rectangle(g, 0.0, 0, 0.0);
	assert_is_valid_inscribed_rect(g, r, 99.5, 100.1, 0.0);
	lwgeom_free(r);
	lwgeom_free(g);

	/* Thin 1000:1 diagonal strip rotated 37 degrees: area = 1000 */
	g = make_rotated_rect_geom(0.0, 0.0, 1000.0, 1.0, 37.0);
	r = lwgeom_maximum_inscribed_rectangle(g, 0.0, 0, 0.0);
	assert_is_valid_inscribed_rect(g, r, 995.0, 1000.1, 0.0);
	lwgeom_free(r);
	lwgeom_free(g);

	/* CurvePolygon circle-like shape */
	g = lwgeom_from_wkt("CURVEPOLYGON(CIRCULARSTRING(0 0, 10 10, 20 0, 10 -10, 0 0))", LW_PARSER_CHECK_NONE);
	r = lwgeom_maximum_inscribed_rectangle(g, 1.0, 0, 0.0);
	assert_is_valid_inscribed_rect(g, r, 198.0, 200.5, 1.0);
	lwgeom_free(r);
	lwgeom_free(g);

	/* CurvePolygon with closed NURBSCURVE boundary */
	g = lwgeom_from_wkt("CURVEPOLYGON(NURBSCURVE(2, (0 0, 10 20, 20 0, 10 -20, 0 0)))", LW_PARSER_CHECK_NONE);
	r = lwgeom_maximum_inscribed_rectangle(g, 0.0, 0, 0.0);
	assert_is_valid_inscribed_rect(g, r, 70.0, 200.0, 0.0);
	lwgeom_free(r);
	lwgeom_free(g);

	/* CurvePolygon combining COMPOUNDCURVE + NURBSCURVE and a NURBSCURVE hole */
	g = lwgeom_from_wkt(
	    "CURVEPOLYGON((0 0, 20 0, 20 20, 0 20, 0 0), NURBSCURVE(2, (8 10, 10 12, 12 10, 10 8, 8 10)))",
	    LW_PARSER_CHECK_NONE);
	r = lwgeom_maximum_inscribed_rectangle(g, 0.0, 0, 0.0);
	assert_is_valid_inscribed_rect(g, r, 150.0, 400.0, 0.0);
	lwgeom_free(r);
	lwgeom_free(g);

	/* MultiSurface combining circular arc and NURBS curve polygons */
	g = lwgeom_from_wkt(
	    "MULTISURFACE(CURVEPOLYGON(COMPOUNDCURVE(CIRCULARSTRING(0 0, 10 10, 20 0), (20 0, 0 0))),"
	    "CURVEPOLYGON(COMPOUNDCURVE(NURBSCURVE(2, (100 0, 120 30, 140 0)), (140 0, 100 0))))",
	    LW_PARSER_CHECK_NONE);
	r = lwgeom_maximum_inscribed_rectangle(g, 0.0, 0, 0.0);
	assert_is_valid_inscribed_rect(g, r, 150.0, 600.0, 0.0);
	lwgeom_free(r);
	lwgeom_free(g);

	/* TIN and PolyhedralSurface */
	g = lwgeom_from_wkt("POLYHEDRALSURFACE(((0 0, 10 0, 10 10, 0 10, 0 0)))", LW_PARSER_CHECK_NONE);
	r = lwgeom_maximum_inscribed_rectangle(g, 0.0, 0, 0.0);
	CU_ASSERT_EQUAL(r->type, POLYGONTYPE);
	CU_ASSERT_TRUE(fabs(lwgeom_area(r) - 100.0) < 1e-3);
	lwgeom_free(r);
	lwgeom_free(g);

	/* Non-polygonal and empty inputs return POLYGON EMPTY with SRID preserved */
	static const char *const empties[] = {"SRID=3857;POLYGON EMPTY",
					      "SRID=3857;POINT(1 2)",
					      "SRID=3857;LINESTRING(0 0, 10 10)",
					      "SRID=3857;CIRCULARSTRING(0 0, 5 5, 10 0)",
					      "SRID=3857;NURBSCURVE(2, (0 0, 5 5, 10 0))",
					      "SRID=3857;GEOMETRYCOLLECTION EMPTY"};
	for (size_t i = 0; i < sizeof(empties) / sizeof(empties[0]); i++)
	{
		g = lwgeom_from_wkt(empties[i], LW_PARSER_CHECK_NONE);
		r = lwgeom_maximum_inscribed_rectangle(g, 0.0, 0, 0.0);
		CU_ASSERT_EQUAL(r->type, POLYGONTYPE);
		CU_ASSERT_EQUAL(r->srid, 3857);
		CU_ASSERT_TRUE(lwgeom_is_empty(r));
		lwgeom_free(r);
		lwgeom_free(g);
	}

	/* Invalid C parameters report lwerror and return NULL */
	g = lwgeom_from_wkt("POLYGON((0 0,10 0,10 10,0 10,0 0))", LW_PARSER_CHECK_NONE);
	cu_error_msg_reset();
	r = lwgeom_maximum_inscribed_rectangle(g, -1.0, 0, 0.0);
	CU_ASSERT_PTR_NULL(r);
	CU_ASSERT_NOT_EQUAL(strlen(cu_error_msg), 0);

	cu_error_msg_reset();
	r = lwgeom_maximum_inscribed_rectangle(g, 0.0, 1, INFINITY);
	CU_ASSERT_PTR_NULL(r);
	CU_ASSERT_NOT_EQUAL(strlen(cu_error_msg), 0);
	lwgeom_free(g);
}

void inscribed_rect_suite_setup(void);
void
inscribed_rect_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("inscribed_rect", NULL, NULL);
	PG_ADD_TEST(suite, test_inscribed_rect_basic_shapes);
	PG_ADD_TEST(suite, test_inscribed_rect_rotated_and_circle);
	PG_ADD_TEST(suite, test_inscribed_rect_nonconvex_holes_multipoly);
	PG_ADD_TEST(suite, test_inscribed_rect_corridors_and_edge_cases);
}

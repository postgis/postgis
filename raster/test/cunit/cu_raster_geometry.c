/*
 * PostGIS Raster - Raster Types for PostGIS
 *
 * Copyright (C) 2012-2013 Regents of the University of California
 *   <bkpark@ucdavis.edu>
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software Foundation,
 * Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 *
 */

#include "CUnit/Basic.h"
#include "cu_tester.h"

static void test_raster_envelope(void) {
	rt_raster raster = NULL;
	rt_envelope rtenv;

	/* width = 0, height = 0 */
	raster = rt_raster_new(0, 0);
	CU_ASSERT(raster != NULL);

	rt_raster_set_offsets(raster, 0.5, 0.5);
	rt_raster_set_scale(raster, 1, -1);

	CU_ASSERT_TRUE(rt_raster_get_envelope(raster, &rtenv));
	CU_ASSERT_DOUBLE_EQUAL(rtenv.MinX, 0.5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rtenv.MaxX, 0.5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rtenv.MinY, 0.5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rtenv.MaxY, 0.5, DBL_EPSILON);
	cu_free_raster(raster);

	/* width = 0 */
	raster = rt_raster_new(0, 5);
	CU_ASSERT(raster != NULL);

	rt_raster_set_offsets(raster, 0.5, 0.5);
	rt_raster_set_scale(raster, 1, -1);

	CU_ASSERT_TRUE(rt_raster_get_envelope(raster, &rtenv));
	CU_ASSERT_DOUBLE_EQUAL(rtenv.MinX, 0.5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rtenv.MaxX, 0.5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rtenv.MinY, -4.5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rtenv.MaxY, 0.5, DBL_EPSILON);
	cu_free_raster(raster);

	/* height = 0 */
	raster = rt_raster_new(5, 0);
	CU_ASSERT(raster != NULL);

	rt_raster_set_offsets(raster, 0.5, 0.5);
	rt_raster_set_scale(raster, 1, -1);

	CU_ASSERT_TRUE(rt_raster_get_envelope(raster, &rtenv));
	CU_ASSERT_DOUBLE_EQUAL(rtenv.MinX, 0.5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rtenv.MaxX, 5.5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rtenv.MinY, 0.5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rtenv.MaxY, 0.5, DBL_EPSILON);
	cu_free_raster(raster);

	/* normal raster */
	raster = rt_raster_new(5, 5);
	CU_ASSERT(raster != NULL);

	rt_raster_set_offsets(raster, 0.5, 0.5);
	rt_raster_set_scale(raster, 1, -1);

	CU_ASSERT_TRUE(rt_raster_get_envelope(raster, &rtenv));
	CU_ASSERT_DOUBLE_EQUAL(rtenv.MinX, 0.5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rtenv.MaxX, 5.5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rtenv.MinY, -4.5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rtenv.MaxY, 0.5, DBL_EPSILON);
	cu_free_raster(raster);
}

static void test_raster_envelope_geom(void) {
	rt_raster raster = NULL;
	LWGEOM *env = NULL;
	LWPOLY *poly = NULL;
	POINTARRAY *ring = NULL;
	POINT4D pt;

	/* NULL raster */
	CU_ASSERT_TRUE(rt_raster_get_envelope_geom(NULL, &env));
	CU_ASSERT(env == NULL);

	/* width = 0, height = 0 */
	raster = rt_raster_new(0, 0);
	CU_ASSERT(raster != NULL);

	CU_ASSERT_TRUE(rt_raster_get_envelope_geom(raster, &env));
	CU_ASSERT_EQUAL(env->type, POINTTYPE);
	lwgeom_free(env);
	cu_free_raster(raster);

	/* width = 0 */
	raster = rt_raster_new(0, 256);
	CU_ASSERT(raster != NULL);

	CU_ASSERT_TRUE(rt_raster_get_envelope_geom(raster, &env));
	CU_ASSERT_EQUAL(env->type, LINETYPE);
	lwgeom_free(env);
	cu_free_raster(raster);

	/* height = 0 */
	raster = rt_raster_new(256, 0);
	CU_ASSERT(raster != NULL);

	CU_ASSERT_TRUE(rt_raster_get_envelope_geom(raster, &env));
	CU_ASSERT_EQUAL(env->type, LINETYPE);
	lwgeom_free(env);
	cu_free_raster(raster);

	/* normal raster */
	raster = rt_raster_new(5, 5);
	CU_ASSERT_PTR_NOT_NULL_FATAL(raster);

	rt_raster_set_offsets(raster, 0.5, 0.5);
	rt_raster_set_scale(raster, 1, -1);

	CU_ASSERT_TRUE(rt_raster_get_envelope_geom(raster, &env));
	poly = lwgeom_as_lwpoly(env);
	CU_ASSERT_PTR_NOT_NULL_FATAL(poly);
	CU_ASSERT_EQUAL(poly->srid, rt_raster_get_srid(raster));
	CU_ASSERT_EQUAL(poly->nrings, 1);

	ring = poly->rings[0];
	CU_ASSERT_PTR_NOT_NULL_FATAL(ring);
	CU_ASSERT_EQUAL(ring->npoints, 5);

	getPoint4d_p(ring, 0, &pt);
	CU_ASSERT_DOUBLE_EQUAL(pt.x, 0.5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(pt.y, 0.5, DBL_EPSILON);

	getPoint4d_p(ring, 1, &pt);
	CU_ASSERT_DOUBLE_EQUAL(pt.x, 5.5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(pt.y, 0.5, DBL_EPSILON);

	getPoint4d_p(ring, 2, &pt);
	CU_ASSERT_DOUBLE_EQUAL(pt.x, 5.5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(pt.y, -4.5, DBL_EPSILON);

	getPoint4d_p(ring, 3, &pt);
	CU_ASSERT_DOUBLE_EQUAL(pt.x, 0.5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(pt.y, -4.5, DBL_EPSILON);

	getPoint4d_p(ring, 4, &pt);
	CU_ASSERT_DOUBLE_EQUAL(pt.x, 0.5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(pt.y, 0.5, DBL_EPSILON);

	lwgeom_free(env);
	cu_free_raster(raster);
}

static void test_raster_convex_hull(void) {
	rt_raster raster = NULL;
	LWGEOM *hull = NULL;
	LWPOLY *poly = NULL;
	POINTARRAY *ring = NULL;
	POINT4D pt;

	/* NULL raster */
	CU_ASSERT_TRUE(rt_raster_get_convex_hull(NULL, &hull));
	CU_ASSERT(hull == NULL);

	/* width = 0, height = 0 */
	raster = rt_raster_new(0, 0);
	CU_ASSERT(raster != NULL);

	CU_ASSERT_TRUE(rt_raster_get_convex_hull(raster, &hull));
	CU_ASSERT_EQUAL(hull->type, POINTTYPE);
	lwgeom_free(hull);
	cu_free_raster(raster);

	/* width = 0 */
	raster = rt_raster_new(0, 256);
	CU_ASSERT(raster != NULL);

	CU_ASSERT_TRUE(rt_raster_get_convex_hull(raster, &hull));
	CU_ASSERT_EQUAL(hull->type, LINETYPE);
	lwgeom_free(hull);
	cu_free_raster(raster);

	/* height = 0 */
	raster = rt_raster_new(256, 0);
	CU_ASSERT(raster != NULL);

	CU_ASSERT_TRUE(rt_raster_get_convex_hull(raster, &hull));
	CU_ASSERT_EQUAL(hull->type, LINETYPE);
	lwgeom_free(hull);
	cu_free_raster(raster);

	/* normal raster */
	raster = rt_raster_new(256, 256);
	CU_ASSERT_PTR_NOT_NULL_FATAL(raster);

	rt_raster_set_offsets(raster, 0.5, 0.5);
	rt_raster_set_scale(raster, 1, 1);
	rt_raster_set_skews(raster, 4, 5);

	CU_ASSERT_TRUE(rt_raster_get_convex_hull(raster, &hull));
	poly = lwgeom_as_lwpoly(hull);
	CU_ASSERT_PTR_NOT_NULL_FATAL(poly);
	CU_ASSERT_EQUAL(poly->srid, rt_raster_get_srid(raster));
	CU_ASSERT_EQUAL(poly->nrings, 1);

	ring = poly->rings[0];
	CU_ASSERT_PTR_NOT_NULL_FATAL(ring);
	CU_ASSERT_EQUAL(ring->npoints, 5);

	getPoint4d_p(ring, 0, &pt);
	CU_ASSERT_DOUBLE_EQUAL(pt.x, 0.5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(pt.y, 0.5, DBL_EPSILON);

	getPoint4d_p(ring, 1, &pt);
	CU_ASSERT_DOUBLE_EQUAL(pt.x, 256.5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(pt.y, 1280.5, DBL_EPSILON);

	getPoint4d_p(ring, 2, &pt);
	CU_ASSERT_DOUBLE_EQUAL(pt.x, 1280.5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(pt.y, 1536.5, DBL_EPSILON);

	getPoint4d_p(ring, 3, &pt);
	CU_ASSERT_DOUBLE_EQUAL(pt.x, 1024.5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(pt.y, 256.5, DBL_EPSILON);

	getPoint4d_p(ring, 4, &pt);
	CU_ASSERT_DOUBLE_EQUAL(pt.x, 0.5, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(pt.y, 0.5, DBL_EPSILON);

	lwgeom_free(hull);
	cu_free_raster(raster);
}

static char *
lwgeom_to_text(const LWGEOM *lwgeom) {
	char *wkt;
	size_t wkt_size;

	wkt = lwgeom_to_wkt(lwgeom, WKT_ISO, DBL_DIG, &wkt_size);

	return wkt;
}

static void test_raster_surface(void) {
	rt_raster rast;
	rt_band band;
	const int maxX = 5;
	const int maxY = 5;
	int x, y;
	LWMPOLY *mpoly = NULL;
	LWGEOM *gexpected, *gobserved;

	rast = rt_raster_new(maxX, maxY);
	CU_ASSERT(rast != NULL);

	rt_raster_set_offsets(rast, 0, 0);
	rt_raster_set_scale(rast, 1, -1);

	band = cu_add_band(rast, PT_32BUI, 1, 0);
	CU_ASSERT(band != NULL);

	for (y = 0; y < maxY; y++) {
		for (x = 0; x < maxX; x++) {
			rt_band_set_pixel(band, x, y, 1, NULL);
		}
	}

	CU_ASSERT_TRUE(rt_raster_surface(rast, 0, &mpoly));
	CU_ASSERT(mpoly != NULL);
	//wkt = lwgeom_to_text(lwmpoly_as_lwgeom(mpoly));
	gobserved = (LWGEOM *)lwmpoly_as_lwgeom(mpoly);
	gexpected = lwgeom_from_wkt("MULTIPOLYGON(((0 0,0 -5,5 -5,5 0,0 0)))", LW_PARSER_CHECK_NONE);
	CU_ASSERT_DOUBLE_EQUAL(lwgeom_area(gobserved), lwgeom_area(gexpected), FLT_EPSILON);
	lwgeom_free(gexpected);
	lwmpoly_free(mpoly);
	mpoly = NULL;

	/* 0,0 NODATA */
	rt_band_set_pixel(band, 0, 0, 0, NULL);

	CU_ASSERT_TRUE(rt_raster_surface(rast, 0, &mpoly));
	CU_ASSERT(mpoly != NULL);
	gobserved = (LWGEOM *)lwmpoly_as_lwgeom(mpoly);
	gexpected = lwgeom_from_wkt("MULTIPOLYGON(((1 0,1 -1,0 -1,0 -5,4 -5,5 -5,5 0,1 0)))", LW_PARSER_CHECK_NONE);
	CU_ASSERT_DOUBLE_EQUAL(lwgeom_area(gobserved), lwgeom_area(gexpected), FLT_EPSILON);
	lwgeom_free(gexpected);
	lwmpoly_free(mpoly);
	mpoly = NULL;

	/* plus 1,1 NODATA */
	rt_band_set_pixel(band, 1, 1, 0, NULL);

	CU_ASSERT_TRUE(rt_raster_surface(rast, 0, &mpoly));
	CU_ASSERT(mpoly != NULL);
	gobserved = (LWGEOM *)lwmpoly_as_lwgeom(mpoly);
	gexpected = lwgeom_from_wkt("MULTIPOLYGON(((1 0,1 -1,0 -1,0 -5,4 -5,5 -5,5 0,1 0),(1 -1,1 -2,2 -2,2 -1,1 -1)))",
				    LW_PARSER_CHECK_NONE);
	CU_ASSERT_DOUBLE_EQUAL(lwgeom_area(gobserved), lwgeom_area(gexpected), FLT_EPSILON);
	lwgeom_free(gexpected);
	lwmpoly_free(mpoly);
	mpoly = NULL;

	/* plus 2,2 NODATA */
	rt_band_set_pixel(band, 2, 2, 0, NULL);

	CU_ASSERT_TRUE(rt_raster_surface(rast, 0, &mpoly));
	CU_ASSERT(mpoly != NULL);
	gobserved = (LWGEOM *)lwmpoly_as_lwgeom(mpoly);
	gexpected = lwgeom_from_wkt(
	    "MULTIPOLYGON(((1 -1,1 0,5 0,5 -5,4 -5,0 -5,0 -1,1 -1),(1 -1,1 -2,2 -2,2 -1,1 -1),(2 -2,2 -3,3 -3,3 -2,2 -2)))",
	    LW_PARSER_CHECK_NONE);
	CU_ASSERT_DOUBLE_EQUAL(lwgeom_perimeter(gobserved), lwgeom_perimeter(gexpected), FLT_EPSILON);
	lwgeom_free(gexpected);
	lwmpoly_free(mpoly);
	mpoly = NULL;

	/* plus 3,3 NODATA */
	rt_band_set_pixel(band, 3, 3, 0, NULL);

	CU_ASSERT_TRUE(rt_raster_surface(rast, 0, &mpoly));
	CU_ASSERT(mpoly != NULL);
	gobserved = (LWGEOM *)lwmpoly_as_lwgeom(mpoly);
	gexpected = lwgeom_from_wkt(
	    "MULTIPOLYGON(((1 -1,1 0,5 0,5 -5,4 -5,0 -5,0 -1,1 -1),(1 -1,1 -2,2 -2,2 -1,1 -1),(2 -2,2 -3,3 -3,3 -2,2 -2),(3 -3,3 -4,4 -4,4 -3,3 -3)))",
	    LW_PARSER_CHECK_NONE);
	CU_ASSERT_DOUBLE_EQUAL(lwgeom_perimeter(gobserved), lwgeom_perimeter(gexpected), FLT_EPSILON);
	lwgeom_free(gexpected);
	lwmpoly_free(mpoly);
	mpoly = NULL;

	/* plus 4,4 NODATA */
	rt_band_set_pixel(band, 4, 4, 0, NULL);

	CU_ASSERT_TRUE(rt_raster_surface(rast, 0, &mpoly));
	CU_ASSERT(mpoly != NULL);
	gobserved = (LWGEOM *)lwmpoly_as_lwgeom(mpoly);
	gexpected = lwgeom_from_wkt(
	    "MULTIPOLYGON(((4 -4,4 -5,0 -5,0 -1,1 -1,1 -2,2 -2,2 -3,3 -3,3 -4,4 -4)),((1 -1,1 0,5 0,5 -4,4 -4,4 -3,3 -3,3 -2,2 -2,2 -1,1 -1)))",
	    LW_PARSER_CHECK_NONE);
	CU_ASSERT_DOUBLE_EQUAL(lwgeom_area(gobserved), lwgeom_area(gexpected), FLT_EPSILON);
	lwgeom_free(gexpected);
	lwmpoly_free(mpoly);
	mpoly = NULL;

	/* a whole lot more NODATA */
	rt_band_set_pixel(band, 4, 0, 0, NULL);
	rt_band_set_pixel(band, 3, 1, 0, NULL);
	rt_band_set_pixel(band, 1, 3, 0, NULL);
	rt_band_set_pixel(band, 0, 4, 0, NULL);

	CU_ASSERT_TRUE(rt_raster_surface(rast, 0, &mpoly));
	CU_ASSERT(mpoly != NULL);
	gobserved = (LWGEOM *)lwmpoly_as_lwgeom(mpoly);
	gexpected = lwgeom_from_wkt(
	    "MULTIPOLYGON(((1 -4,2 -4,2 -3,3 -3,3 -4,4 -4,4 -5,3 -5,1 -5,1 -4)),((1 -4,0 -4,0 -1,1 -1,1 -2,2 -2,2 -3,1 -3,1 -4)),((3 -2,4 -2,4 -1,5 -1,5 -4,4 -4,4 -3,3 -3,3 -2)),((3 -2,2 -2,2 -1,1 -1,1 0,4 0,4 -1,3 -1,3 -2)))",
	    LW_PARSER_CHECK_NONE);
	CU_ASSERT_DOUBLE_EQUAL(lwgeom_area(gobserved), lwgeom_area(gexpected), FLT_EPSILON);
	lwgeom_free(gexpected);
	lwmpoly_free(mpoly);
	mpoly = NULL;

	cu_free_raster(rast);
}

static void test_raster_perimeter(void) {
	rt_raster rast;
	rt_band band;
	const int maxX = 5;
	const int maxY = 5;
	int x, y;
	char *wkt = NULL;
	LWGEOM *geom = NULL;

	rast = rt_raster_new(maxX, maxY);
	CU_ASSERT(rast != NULL);

	rt_raster_set_offsets(rast, 0, 0);
	rt_raster_set_scale(rast, 1, -1);

	band = cu_add_band(rast, PT_32BUI, 1, 0);
	CU_ASSERT(band != NULL);

	for (y = 0; y < maxY; y++) {
		for (x = 0; x < maxX; x++) {
			rt_band_set_pixel(band, x, y, 1, NULL);
		}
	}

	CU_ASSERT_TRUE(rt_raster_get_perimeter(rast, -1, &geom));
	CU_ASSERT(geom != NULL);
	wkt = lwgeom_to_text(geom);
	CU_ASSERT_STRING_EQUAL(wkt, "POLYGON((0 0,5 0,5 -5,0 -5,0 0))");
	rtdealloc(wkt);
	lwgeom_free(geom);
	geom = NULL;

	/* row 0 is NODATA */
	rt_band_set_pixel(band, 0, 0, 0, NULL);
	rt_band_set_pixel(band, 1, 0, 0, NULL);
	rt_band_set_pixel(band, 2, 0, 0, NULL);
	rt_band_set_pixel(band, 3, 0, 0, NULL);
	rt_band_set_pixel(band, 4, 0, 0, NULL);

	CU_ASSERT_TRUE(rt_raster_get_perimeter(rast, 0, &geom));
	CU_ASSERT(geom != NULL);
	wkt = lwgeom_to_text(geom);
	CU_ASSERT_STRING_EQUAL(wkt, "POLYGON((0 -1,5 -1,5 -5,0 -5,0 -1))");
	rtdealloc(wkt);
	lwgeom_free(geom);
	geom = NULL;

	/* column 4 is NODATA */
	/* pixel 4, 0 already set to NODATA */
	rt_band_set_pixel(band, 4, 1, 0, NULL);
	rt_band_set_pixel(band, 4, 2, 0, NULL);
	rt_band_set_pixel(band, 4, 3, 0, NULL);
	rt_band_set_pixel(band, 4, 4, 0, NULL);

	CU_ASSERT_TRUE(rt_raster_get_perimeter(rast, 0, &geom));
	CU_ASSERT(geom != NULL);
	wkt = lwgeom_to_text(geom);
	CU_ASSERT_STRING_EQUAL(wkt, "POLYGON((0 -1,4 -1,4 -5,0 -5,0 -1))");
	rtdealloc(wkt);
	lwgeom_free(geom);
	geom = NULL;

	/* row 4 is NODATA */
	rt_band_set_pixel(band, 0, 4, 0, NULL);
	rt_band_set_pixel(band, 1, 4, 0, NULL);
	rt_band_set_pixel(band, 2, 4, 0, NULL);
	rt_band_set_pixel(band, 3, 4, 0, NULL);
	/* pixel 4, 4 already set to NODATA */

	CU_ASSERT_TRUE(rt_raster_get_perimeter(rast, 0, &geom));
	CU_ASSERT(geom != NULL);
	wkt = lwgeom_to_text(geom);
	CU_ASSERT_STRING_EQUAL(wkt, "POLYGON((0 -1,4 -1,4 -4,0 -4,0 -1))");
	rtdealloc(wkt);
	lwgeom_free(geom);
	geom = NULL;

	/* column 0 is NODATA */
	/* pixel 0, 0 already set to NODATA*/
	rt_band_set_pixel(band, 0, 1, 0, NULL);
	rt_band_set_pixel(band, 0, 2, 0, NULL);
	rt_band_set_pixel(band, 0, 3, 0, NULL);
	/* pixel 0, 4 already set to NODATA*/

	CU_ASSERT_TRUE(rt_raster_get_perimeter(rast, 0, &geom));
	CU_ASSERT(geom != NULL);
	wkt = lwgeom_to_text(geom);
	CU_ASSERT_STRING_EQUAL(wkt, "POLYGON((1 -1,4 -1,4 -4,1 -4,1 -1))");
	rtdealloc(wkt);
	lwgeom_free(geom);
	geom = NULL;

	/* columns 1 and 3 are NODATA */
	/* pixel 1, 0 already set to NODATA */
	rt_band_set_pixel(band, 1, 1, 0, NULL);
	rt_band_set_pixel(band, 1, 2, 0, NULL);
	rt_band_set_pixel(band, 1, 3, 0, NULL);
	/* pixel 1, 4 already set to NODATA */
	/* pixel 3, 0 already set to NODATA */
	rt_band_set_pixel(band, 3, 1, 0, NULL);
	rt_band_set_pixel(band, 3, 2, 0, NULL);
	rt_band_set_pixel(band, 3, 3, 0, NULL);
	/* pixel 3, 4 already set to NODATA */

	CU_ASSERT_TRUE(rt_raster_get_perimeter(rast, 0, &geom));
	CU_ASSERT(geom != NULL);
	wkt = lwgeom_to_text(geom);
	CU_ASSERT_STRING_EQUAL(wkt, "POLYGON((2 -1,3 -1,3 -4,2 -4,2 -1))");
	rtdealloc(wkt);
	lwgeom_free(geom);
	geom = NULL;

	/* more pixels are NODATA */
	rt_band_set_pixel(band, 2, 1, 0, NULL);
	rt_band_set_pixel(band, 2, 3, 0, NULL);

	CU_ASSERT_TRUE(rt_raster_get_perimeter(rast, 0, &geom));
	CU_ASSERT(geom != NULL);
	wkt = lwgeom_to_text(geom);
	CU_ASSERT_STRING_EQUAL(wkt, "POLYGON((2 -2,3 -2,3 -3,2 -3,2 -2))");
	rtdealloc(wkt);
	lwgeom_free(geom);
	geom = NULL;

	/* second band */
	band = cu_add_band(rast, PT_32BUI, 1, 0);
	CU_ASSERT(band != NULL);

	for (y = 0; y < maxY; y++) {
		for (x = 0; x < maxX; x++) {
			rt_band_set_pixel(band, x, y, 1, NULL);
		}
	}

	CU_ASSERT_TRUE(rt_raster_get_perimeter(rast, -1, &geom));
	CU_ASSERT(geom != NULL);
	wkt = lwgeom_to_text(geom);
	CU_ASSERT_STRING_EQUAL(wkt, "POLYGON((0 0,5 0,5 -5,0 -5,0 0))");
	rtdealloc(wkt);
	lwgeom_free(geom);
	geom = NULL;

	cu_free_raster(rast);
}

static void test_raster_pixel_as_polygon(void) {
	rt_raster rast;
	rt_band band;
	uint32_t x, y;
	const uint32_t maxX = 10;
	const uint32_t maxY = 10;
	LWPOLY *poly = NULL;

	rast = rt_raster_new(maxX, maxY);
	CU_ASSERT(rast != NULL);

	band = cu_add_band(rast, PT_32BUI, 1, 0);
	CU_ASSERT(band != NULL);

	for (x = 0; x < maxX; x++) {
		for (y = 0; y < maxY; y++) {
			rt_band_set_pixel(band, x, y, 1, NULL);
		}
	}

	rt_band_set_pixel(band, 0, 0, 0, NULL);
	rt_band_set_pixel(band, 3, 0, 0, NULL);
	rt_band_set_pixel(band, 6, 0, 0, NULL);
	rt_band_set_pixel(band, 9, 0, 0, NULL);
	rt_band_set_pixel(band, 1, 2, 0, NULL);
	rt_band_set_pixel(band, 4, 2, 0, NULL);
	rt_band_set_pixel(band, 7, 2, 0, NULL);
	rt_band_set_pixel(band, 2, 4, 0, NULL);
	rt_band_set_pixel(band, 5, 4, 0, NULL);
	rt_band_set_pixel(band, 8, 4, 0, NULL);
	rt_band_set_pixel(band, 0, 6, 0, NULL);
	rt_band_set_pixel(band, 3, 6, 0, NULL);
	rt_band_set_pixel(band, 6, 6, 0, NULL);
	rt_band_set_pixel(band, 9, 6, 0, NULL);
	rt_band_set_pixel(band, 1, 8, 0, NULL);
	rt_band_set_pixel(band, 4, 8, 0, NULL);
	rt_band_set_pixel(band, 7, 8, 0, NULL);

	poly = rt_raster_pixel_as_polygon(rast, 1, 1);
	CU_ASSERT(poly != NULL);
	lwpoly_free(poly);

	cu_free_raster(rast);
}




static void test_raster_get_pixel_bilinear(void) {
	uint32_t width = 2;
	uint32_t height = 2;
	double ul_x = 0.0;
	double ul_y = 0.0;
	double scale_x = 1;
	double scale_y = 1;

	double xr, yr;
	double igt[6];

	rt_raster rast = rt_raster_new(width, height);
	rt_raster_set_offsets(rast, ul_x, ul_y);
	rt_raster_set_scale(rast, scale_x, scale_y);

	double xw = 1.5, yw = 0.5;

	rt_raster_generate_new_band(
		rast,    // rt_raster raster,
		PT_64BF, // rt_pixtype pixtype,
		1.0,    // double initialvalue,
		1,       // uint32_t hasnodata,
		-99.0,   // double nodatavalue,
		0        // int index
	);

	rt_raster_geopoint_to_rasterpoint(
		rast,
		xw, yw,
		&xr, &yr, igt);

	printf("xw = %g, yw = %g, xr = %g, yr = %g\n", xw, yw, xr, yr);

	// success = rt_raster_cell_to_geopoint(
	// 	rast,
	// 	xr, yr,
	// 	&xw, &yw, igt);

	// printf("xw = %g, yw = %g, xr = %g, yr = %g\n", xw, yw, xr, yr);

	rt_band band = rt_raster_get_band(rast, 0);
	rt_band_set_pixel(band, 0, 0, 10.0, NULL);
	rt_band_set_pixel(band, 0, 1, 10.0, NULL);
	rt_band_set_pixel(band, 1, 0, 20.0, NULL);
	rt_band_set_pixel(band, 1, 1, 40.0, NULL);


	double value = 0.0;
	bool nodata = false;
	CU_ASSERT_TRUE(rt_band_get_pixel_bilinear(band,
						  xw,
						  yw, // double xw, double yw,
						  &value,
						  &nodata // double *r_value, bool *r_nodata)
						  ));
	// printf("xw = %g, yw = %g, value = %g, nodata = %d\n", xr, yr, value, nodata);
	cu_free_raster(rast);
}

static void
test_raster_extent(void)
{
	rt_raster rast1 = NULL;
	rt_raster rast2 = NULL;
	rt_raster_extent_state state1;
	rt_raster_extent_state state2;
	LWGEOM *geom = NULL;
	char *wkt = NULL;
	char reason[128];

	/* singular geotransform rejected on first raster */
	memset(&state1, 0, sizeof(state1));
	rast1 = rt_raster_new(1, 1);
	rt_raster_set_scale(rast1, 0, -1);
	rt_raster_set_skews(rast1, 1, 0);
	CU_ASSERT_FALSE(rt_raster_extent_add(&state1, rast1, reason, sizeof(reason)));
	cu_free_raster(rast1);

	/* rotated common-grid extent with gap */
	memset(&state1, 0, sizeof(state1));
	rast1 = rt_raster_new(2, 2);
	rt_raster_set_offsets(rast1, 0, 0);
	rt_raster_set_scale(rast1, 10, -10);
	rt_raster_set_skews(rast1, 1, 2);
	CU_ASSERT_TRUE(rt_raster_extent_add(&state1, rast1, reason, sizeof(reason)));

	rast2 = rt_raster_new(1, 2);
	rt_raster_set_offsets(rast2, 40, 8);
	rt_raster_set_scale(rast2, 10, -10);
	rt_raster_set_skews(rast2, 1, 2);
	CU_ASSERT_TRUE(rt_raster_extent_add(&state1, rast2, reason, sizeof(reason)));
	CU_ASSERT_TRUE(rt_raster_extent_to_geom(&state1, &geom));
	CU_ASSERT_PTR_NOT_NULL(geom);
	wkt = lwgeom_to_wkt(geom, WKT_ISO, DBL_DIG, NULL);
	CU_ASSERT_STRING_EQUAL(wkt, "POLYGON((0 0,50 10,52 -10,2 -20,0 0))");
	rtdealloc(wkt);
	lwgeom_free(geom);

	/* merge matches direct add */
	memset(&state1, 0, sizeof(state1));
	memset(&state2, 0, sizeof(state2));
	CU_ASSERT_TRUE(rt_raster_extent_add(&state1, rast1, reason, sizeof(reason)));
	CU_ASSERT_TRUE(rt_raster_extent_add(&state2, rast2, reason, sizeof(reason)));
	CU_ASSERT_TRUE(rt_raster_extent_merge(&state1, &state2, reason, sizeof(reason)));
	CU_ASSERT_EQUAL(state1.min_col, 0);
	CU_ASSERT_EQUAL(state1.max_col, 5);
	CU_ASSERT_EQUAL(state1.min_row, 0);
	CU_ASSERT_EQUAL(state1.max_row, 2);
	cu_free_raster(rast2);
	cu_free_raster(rast1);

	/* mismatch checks: SRID, skew, skewed-flip, pixel size, unaligned origin */
	memset(&state1, 0, sizeof(state1));
	rast1 = rt_raster_new(2, 2);
	rt_raster_set_srid(rast1, 4326);
	rt_raster_set_scale(rast1, 1, -1);
	CU_ASSERT_TRUE(rt_raster_extent_add(&state1, rast1, reason, sizeof(reason)));

	rast2 = rt_raster_new(1, 1);
	rt_raster_set_srid(rast2, 3857);
	rt_raster_set_scale(rast2, 1, -1);
	CU_ASSERT_FALSE(rt_raster_extent_add(&state1, rast2, reason, sizeof(reason)));

	rt_raster_set_srid(rast2, 4326);
	rt_raster_set_skews(rast2, 0.5, 0);
	CU_ASSERT_FALSE(rt_raster_extent_add(&state1, rast2, reason, sizeof(reason)));

	rt_raster_set_skews(rast2, 0, 0);
	rt_raster_set_scale(rast2, 10, -10);
	CU_ASSERT_FALSE(rt_raster_extent_add(&state1, rast2, reason, sizeof(reason)));

	rt_raster_set_scale(rast2, 1, -1);
	rt_raster_set_offsets(rast2, 2.3, 0);
	CU_ASSERT_FALSE(rt_raster_extent_add(&state1, rast2, reason, sizeof(reason)));

	/* 1 + 5e-8 scale drift at col=100 is rejected symmetrically */
	rt_raster_set_scale(rast2, 1 + 5e-8, -1);
	rt_raster_set_offsets(rast2, 100, 0);
	CU_ASSERT_FALSE(rt_raster_extent_add(&state1, rast2, reason, sizeof(reason)));

	/* north-up + south-up unskewed aligned mix succeeds */
	rt_raster_set_scale(rast2, 1, 1);
	rt_raster_set_offsets(rast2, 0, 0);
	CU_ASSERT_TRUE(rt_raster_extent_add(&state1, rast2, reason, sizeof(reason)));
	CU_ASSERT_EQUAL(state1.min_row, -1);
	CU_ASSERT_EQUAL(state1.max_row, 2);

	cu_free_raster(rast2);
	cu_free_raster(rast1);

	/* skewed + flipped scaleY is rejected */
	memset(&state1, 0, sizeof(state1));
	rast1 = rt_raster_new(1, 1);
	rt_raster_set_scale(rast1, 1, -1);
	rt_raster_set_skews(rast1, 0.5, 0.5);
	CU_ASSERT_TRUE(rt_raster_extent_add(&state1, rast1, reason, sizeof(reason)));

	rast2 = rt_raster_new(1, 1);
	rt_raster_set_scale(rast2, 1, 1);
	rt_raster_set_skews(rast2, 0.5, 0.5);
	CU_ASSERT_FALSE(rt_raster_extent_add(&state1, rast2, reason, sizeof(reason)));

	cu_free_raster(rast2);
	cu_free_raster(rast1);

	/* 90-degree rotated grids with trig cos(pi/2) vs cos(-3*pi/2) noise stay transitive */
	memset(&state1, 0, sizeof(state1));
	rast1 = rt_raster_new(1, 1);
	rt_raster_set_scale(rast1, 10.0 * cos(M_PI_2), -10.0 * cos(M_PI_2));
	rt_raster_set_skews(rast1, 10.0 * sin(M_PI_2), 10.0 * sin(M_PI_2));
	CU_ASSERT_TRUE(rt_raster_extent_add(&state1, rast1, reason, sizeof(reason)));

	rast2 = rt_raster_new(1, 1);
	rt_raster_set_offsets(rast2, 10, 10);
	rt_raster_set_scale(rast2, 10.0 * cos(-3.0 * M_PI_2), -10.0 * cos(-3.0 * M_PI_2));
	rt_raster_set_skews(rast2, 10.0 * sin(M_PI_2), 10.0 * sin(M_PI_2));
	CU_ASSERT_TRUE(rt_raster_extent_add(&state1, rast2, reason, sizeof(reason)));
	CU_ASSERT_EQUAL(state1.max_col, 2);
	CU_ASSERT_EQUAL(state1.max_row, 2);

	cu_free_raster(rast2);
	cu_free_raster(rast1);
}

/* #1662: a nonzero span must survive conversion back to world coordinates. */
static void
test_raster_extent_precision(void)
{
	rt_raster_extent_state state = {0};
	rt_raster rast = rt_raster_new(1, 1);
	LWGEOM *geom = NULL;

	/* Four distinct vertices, but all X coordinates round to the same value. */
	rt_raster_set_offsets(rast, 1e20, 0);
	rt_raster_set_scale(rast, 1, 1);
	rt_raster_set_skews(rast, 1, 2);
	CU_ASSERT_TRUE(rt_raster_extent_add(&state, rast, NULL, 0));
	CU_ASSERT_FALSE(rt_raster_extent_to_geom(&state, &geom));
	CU_ASSERT_PTR_NULL(geom);
	cu_free_raster(rast);

	state = (rt_raster_extent_state){0};
	rast = rt_raster_new(2, 0);
	rt_raster_set_offsets(rast, 1e20, 0);
	rt_raster_set_scale(rast, 1, -1);
	CU_ASSERT_TRUE(rt_raster_extent_add(&state, rast, NULL, 0));
	CU_ASSERT_FALSE(rt_raster_extent_to_geom(&state, &geom));
	CU_ASSERT_PTR_NULL(geom);
	cu_free_raster(rast);
}

/* Direct and partial aggregation must accept the same coordinate limits. */
static void
test_raster_extent_bounds_limit(void)
{
	rt_raster rast = rt_raster_new(1, 1);
	rt_raster_extent_state direct = {0};
	rt_raster_extent_state partial = {0};
	rt_raster_extent_state tile = {0};
	rt_raster_extent_state reverse;
	char reason[128];

	rt_raster_set_scale(rast, 1, -1);
	CU_ASSERT_TRUE(rt_raster_extent_add(&direct, rast, reason, sizeof(reason)));
	partial = direct;

	rt_raster_set_offsets(rast, 999999999999999.0, 0);
	CU_ASSERT_TRUE(rt_raster_extent_add(&tile, rast, reason, sizeof(reason)));
	CU_ASSERT_TRUE(rt_raster_extent_add(&direct, rast, reason, sizeof(reason)));
	CU_ASSERT_TRUE(rt_raster_extent_merge(&partial, &tile, reason, sizeof(reason)));
	CU_ASSERT_EQUAL(direct.max_col, partial.max_col);

	rt_raster_set_offsets(rast, 1000000000000000.0, 0);
	tile = (rt_raster_extent_state){0};
	CU_ASSERT_TRUE(rt_raster_extent_add(&tile, rast, reason, sizeof(reason)));
	CU_ASSERT_FALSE(rt_raster_extent_merge(&partial, &tile, reason, sizeof(reason)));
	CU_ASSERT_FALSE(rt_raster_extent_add(&direct, rast, reason, sizeof(reason)));
	CU_ASSERT_EQUAL(direct.max_col, partial.max_col);

	/* The outer edges span more than the limit whichever tile anchors the grid. */
	reverse = tile;
	rt_raster_set_offsets(rast, 0, 0);
	CU_ASSERT_FALSE(rt_raster_extent_add(&reverse, rast, reason, sizeof(reason)));
	CU_ASSERT_EQUAL(reverse.min_col, 0);

	cu_free_raster(rast);
}

static void
test_raster_new_from_geom(void)
{
	LWGEOM *geom;
	rt_raster rast;
	double px, py;

	/* Axis-aligned 10x4 rectangle at 2x1 pixel spacing */
	geom = lwgeom_from_wkt("POLYGON((10 20, 20 20, 20 24, 10 24, 10 20))", LW_PARSER_CHECK_NONE);
	CU_ASSERT_PTR_NOT_NULL_FATAL(geom);
	rast = rt_raster_new_from_geom(geom, 2.0, 1.0, 4326);
	CU_ASSERT_PTR_NOT_NULL_FATAL(rast);
	CU_ASSERT_EQUAL(rt_raster_get_width(rast), 5);
	CU_ASSERT_EQUAL(rt_raster_get_height(rast), 4);
	CU_ASSERT_EQUAL(rt_raster_get_srid(rast), 4326);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_offset(rast), 10.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_offset(rast), 24.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_scale(rast), 2.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_scale(rast), -1.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_skew(rast), 0.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_skew(rast), 0.0, 1e-12);
	cu_free_raster(rast);
	lwgeom_free(geom);

	/* 30-degree rotated 20x10 rectangle in large UTM coordinates */
	{
		double c = cos(M_PI / 6.0), s = sin(M_PI / 6.0);
		double ox = 735000.0, oy = 4605000.0;
		char wkt[256];
		snprintf(wkt,
			 sizeof(wkt),
			 "POLYGON((%.9f %.9f, %.9f %.9f, %.9f %.9f, %.9f %.9f, %.9f %.9f))",
			 ox,
			 oy,
			 ox + 20.0 * c,
			 oy + 20.0 * s,
			 ox + 20.0 * c - 10.0 * s,
			 oy + 20.0 * s + 10.0 * c,
			 ox - 10.0 * s,
			 oy + 10.0 * c,
			 ox,
			 oy);
		geom = lwgeom_from_wkt(wkt, LW_PARSER_CHECK_NONE);
		CU_ASSERT_PTR_NOT_NULL_FATAL(geom);
		rast = rt_raster_new_from_geom(geom, 1.5, 2.0, 32637);
		CU_ASSERT_PTR_NOT_NULL_FATAL(rast);
		CU_ASSERT_EQUAL(rt_raster_get_width(rast), 13);
		CU_ASSERT_EQUAL(rt_raster_get_height(rast), 5);
		px = hypot(rt_raster_get_x_scale(rast), rt_raster_get_y_skew(rast));
		py = hypot(rt_raster_get_x_skew(rast), rt_raster_get_y_scale(rast));
		CU_ASSERT_DOUBLE_EQUAL(px, 1.5, 1e-9);
		CU_ASSERT_DOUBLE_EQUAL(py, 2.0, 1e-9);
		CU_ASSERT_TRUE(rt_raster_get_x_scale(rast) > 0.0);
		CU_ASSERT_TRUE(rt_raster_get_y_scale(rast) < 0.0);
		cu_free_raster(rast);
		lwgeom_free(geom);
	}

	/* Empty, degenerate, and sub-pixel geometries return 0x0 */
	geom = lwgeom_from_wkt("POLYGON EMPTY", LW_PARSER_CHECK_NONE);
	rast = rt_raster_new_from_geom(geom, 1.0, 1.0, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(rast);
	CU_ASSERT_EQUAL(rt_raster_get_width(rast), 0);
	CU_ASSERT_EQUAL(rt_raster_get_height(rast), 0);
	cu_free_raster(rast);
	lwgeom_free(geom);

	geom = lwgeom_from_wkt("LINESTRING(0 0, 10 10)", LW_PARSER_CHECK_NONE);
	rast = rt_raster_new_from_geom(geom, 1.0, 1.0, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(rast);
	CU_ASSERT_EQUAL(rt_raster_get_width(rast), 0);
	CU_ASSERT_EQUAL(rt_raster_get_height(rast), 0);
	cu_free_raster(rast);
	lwgeom_free(geom);

	geom = lwgeom_from_wkt("POLYGON((0 0, 0.5 0, 0.5 5, 0 5, 0 0))", LW_PARSER_CHECK_NONE);
	rast = rt_raster_new_from_geom(geom, 1.0, 1.0, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(rast);
	CU_ASSERT_EQUAL(rt_raster_get_width(rast), 0);
	CU_ASSERT_EQUAL(rt_raster_get_height(rast), 0);
	cu_free_raster(rast);
	lwgeom_free(geom);
}

static void
test_raster_copy_to_geometry_immutability(void)
{
	rt_raster rast = rt_raster_new(1, 1);
	rt_band band;
	LWGEOM *pt_m, *pt_zm, *out_m = NULL, *out_zm = NULL;
	POINT4D p;

	CU_ASSERT_PTR_NOT_NULL_FATAL(rast);
	rt_raster_set_scale(rast, 1.0, 1.0);
	band = cu_add_band(rast, PT_64BF, 0, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(band);
	CU_ASSERT_TRUE(rt_band_set_pixel(band, 0, 0, 9.0, NULL));

	pt_m = lwgeom_from_wkt("POINT M(0.5 0.5 42)", LW_PARSER_CHECK_NONE);
	CU_ASSERT_PTR_NOT_NULL_FATAL(pt_m);
	CU_ASSERT_TRUE(rt_raster_copy_to_geometry(rast, 0, 'm', RT_NEAREST, pt_m, &out_m));
	CU_ASSERT_PTR_NOT_NULL_FATAL(out_m);
	CU_ASSERT_TRUE(lwpoint_getPoint4d_p(lwgeom_as_lwpoint(out_m), &p));
	CU_ASSERT_DOUBLE_EQUAL(p.m, 9.0, DBL_EPSILON);
	CU_ASSERT_TRUE(lwpoint_getPoint4d_p(lwgeom_as_lwpoint(pt_m), &p));
	CU_ASSERT_DOUBLE_EQUAL(p.m, 42.0, DBL_EPSILON);
	lwgeom_free(out_m);
	lwgeom_free(pt_m);

	pt_zm = lwgeom_from_wkt("POINT ZM(0.5 0.5 7 42)", LW_PARSER_CHECK_NONE);
	CU_ASSERT_PTR_NOT_NULL_FATAL(pt_zm);
	CU_ASSERT_TRUE(rt_raster_copy_to_geometry(rast, 0, 'm', RT_NEAREST, pt_zm, &out_zm));
	CU_ASSERT_PTR_NOT_NULL_FATAL(out_zm);
	CU_ASSERT_TRUE(lwpoint_getPoint4d_p(lwgeom_as_lwpoint(out_zm), &p));
	CU_ASSERT_DOUBLE_EQUAL(p.z, 7.0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(p.m, 9.0, DBL_EPSILON);
	CU_ASSERT_TRUE(lwpoint_getPoint4d_p(lwgeom_as_lwpoint(pt_zm), &p));
	CU_ASSERT_DOUBLE_EQUAL(p.z, 7.0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(p.m, 42.0, DBL_EPSILON);
	lwgeom_free(out_zm);
	lwgeom_free(pt_zm);

	cu_free_raster(rast);
}

static void
test_raster_geom_coords_basic_and_precision(void)
{
	rt_raster rast;
	LWGEOM *pt_in, *pt_w = NULL, *pt_r = NULL;
	LWGEOM *poly_in, *poly_w = NULL, *poly_r = NULL;
	LWGEOM *rot90_w = NULL, *rot90_r = NULL;
	POINT4D p;
	char reason[256];

	/* Bandless raster: origin (100,200), scale (2,-3), skew (0.5,1), SRID 3857 */
	rast = rt_raster_new(4, 3);
	CU_ASSERT_PTR_NOT_NULL_FATAL(rast);
	rt_raster_set_offsets(rast, 100.0, 200.0);
	rt_raster_set_scale(rast, 2.0, -3.0);
	rt_raster_set_skews(rast, 0.5, 1.0);
	rt_raster_set_srid(rast, 3857);

	pt_in = lwgeom_from_wkt("POINT(1.5 1.5)", LW_PARSER_CHECK_NONE);
	CU_ASSERT_PTR_NOT_NULL_FATAL(pt_in);
	CU_ASSERT_TRUE(rt_raster_raster_to_world(rast, pt_in, &pt_w, reason, sizeof(reason)));
	CU_ASSERT_PTR_NOT_NULL_FATAL(pt_w);
	CU_ASSERT_EQUAL(pt_w->srid, 3857);
	CU_ASSERT_TRUE(lwpoint_getPoint4d_p(lwgeom_as_lwpoint(pt_w), &p));
	CU_ASSERT_DOUBLE_EQUAL(p.x, 101.25, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(p.y, 199.0, 1e-12);

	CU_ASSERT_TRUE(rt_raster_world_to_raster(rast, pt_w, &pt_r, reason, sizeof(reason)));
	CU_ASSERT_PTR_NOT_NULL_FATAL(pt_r);
	CU_ASSERT_EQUAL(pt_r->srid, SRID_UNKNOWN);
	CU_ASSERT_TRUE(lwpoint_getPoint4d_p(lwgeom_as_lwpoint(pt_r), &p));
	CU_ASSERT_DOUBLE_EQUAL(p.x, 1.5, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(p.y, 1.5, 1e-12);

	/* Input remains unmodified */
	CU_ASSERT_TRUE(lwpoint_getPoint4d_p(lwgeom_as_lwpoint(pt_in), &p));
	CU_ASSERT_DOUBLE_EQUAL(p.x, 1.5, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(p.y, 1.5, 1e-12);

	lwgeom_free(pt_in);
	lwgeom_free(pt_w);
	lwgeom_free(pt_r);

	/* Polygon with hole + cached bbox refresh + negative & beyond-bounds coords */
	poly_in =
	    lwgeom_from_wkt("POLYGON((-1 0, 5 0, 5 4, -1 4, -1 0), (1.5 1.5, 2.5 1.5, 2.5 2.5, 1.5 2.5, 1.5 1.5))",
			    LW_PARSER_CHECK_NONE);
	CU_ASSERT_PTR_NOT_NULL_FATAL(poly_in);
	lwgeom_add_bbox(poly_in);
	CU_ASSERT_TRUE(rt_raster_raster_to_world(rast, poly_in, &poly_w, reason, sizeof(reason)));
	CU_ASSERT_PTR_NOT_NULL_FATAL(poly_w);
	CU_ASSERT_PTR_NOT_NULL_FATAL(poly_w->bbox);
	CU_ASSERT_DOUBLE_EQUAL(poly_w->bbox->xmin, 95.5, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(poly_w->bbox->xmax, 109.5, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(poly_w->bbox->ymin, 189.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(poly_w->bbox->ymax, 207.0, 1e-12);
	CU_ASSERT_TRUE(rt_raster_world_to_raster(rast, poly_w, &poly_r, reason, sizeof(reason)));
	CU_ASSERT_PTR_NOT_NULL_FATAL(poly_r);
	CU_ASSERT_PTR_NOT_NULL_FATAL(poly_r->bbox);
	CU_ASSERT_DOUBLE_EQUAL(poly_r->bbox->xmin, -1.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(poly_r->bbox->xmax, 5.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(poly_r->bbox->ymin, 0.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(poly_r->bbox->ymax, 4.0, 1e-12);
	lwgeom_free(poly_in);
	lwgeom_free(poly_w);
	lwgeom_free(poly_r);

	/* Large origin (1e12, -1e12) cancellation avoidance (including sub-ULP component sum) */
	rt_raster_set_offsets(rast, 1e12, -1e12);
	pt_in = lwgeom_from_wkt("POINT(1.5 1.5)", LW_PARSER_CHECK_NONE);
	CU_ASSERT_TRUE(rt_raster_raster_to_world(rast, pt_in, &pt_w, reason, sizeof(reason)));
	CU_ASSERT_TRUE(rt_raster_world_to_raster(rast, pt_w, &pt_r, reason, sizeof(reason)));
	CU_ASSERT_TRUE(lwpoint_getPoint4d_p(lwgeom_as_lwpoint(pt_r), &p));
	CU_ASSERT_DOUBLE_EQUAL(p.x, 1.5, 1e-9);
	CU_ASSERT_DOUBLE_EQUAL(p.y, 1.5, 1e-9);
	lwgeom_free(pt_w);
	lwgeom_free(pt_r);

	{
		double s_ulp = ldexp(1.0, -13);
		rt_raster_set_scale(rast, s_ulp, -s_ulp);
		rt_raster_set_skews(rast, s_ulp, s_ulp);
		CU_ASSERT_TRUE(rt_raster_raster_to_world(rast, pt_in, &pt_w, reason, sizeof(reason)));
		CU_ASSERT_TRUE(rt_raster_world_to_raster(rast, pt_w, &pt_r, reason, sizeof(reason)));
		CU_ASSERT_TRUE(lwpoint_getPoint4d_p(lwgeom_as_lwpoint(pt_r), &p));
		CU_ASSERT_DOUBLE_EQUAL(p.x, 1.5, 1e-12);
		CU_ASSERT_DOUBLE_EQUAL(p.y, 1.5, 1e-12);
		lwgeom_free(pt_w);
		lwgeom_free(pt_r);
	}
	lwgeom_free(pt_in);

	/* Tiny scale (1.5 * 2^-537) whose unnormalized determinant would underflow in subnormals */
	{
		double tiny = 1.5 * ldexp(1.0, -537);
		rt_raster_set_offsets(rast, 0.0, 0.0);
		rt_raster_set_scale(rast, tiny, -tiny);
		rt_raster_set_skews(rast, 0.0, 0.0);
		pt_in = lwgeom_from_wkt("POINT(2 2)", LW_PARSER_CHECK_NONE);
		CU_ASSERT_TRUE(rt_raster_raster_to_world(rast, pt_in, &pt_w, reason, sizeof(reason)));
		CU_ASSERT_TRUE(rt_raster_world_to_raster(rast, pt_w, &pt_r, reason, sizeof(reason)));
		CU_ASSERT_TRUE(lwpoint_getPoint4d_p(lwgeom_as_lwpoint(pt_r), &p));
		CU_ASSERT_DOUBLE_EQUAL(p.x, 2.0, 1e-12);
		CU_ASSERT_DOUBLE_EQUAL(p.y, 2.0, 1e-12);
		lwgeom_free(pt_in);
		lwgeom_free(pt_w);
		lwgeom_free(pt_r);
	}

	/* 90-degree rotated grid (gt[1] == 0 && gt[5] == 0) */
	rt_raster_set_offsets(rast, 10.0, 20.0);
	rt_raster_set_scale(rast, 0.0, 0.0);
	rt_raster_set_skews(rast, 2.0, -3.0);
	pt_in = lwgeom_from_wkt("POINT(2 3)", LW_PARSER_CHECK_NONE);
	CU_ASSERT_TRUE(rt_raster_raster_to_world(rast, pt_in, &rot90_w, reason, sizeof(reason)));
	CU_ASSERT_TRUE(lwpoint_getPoint4d_p(lwgeom_as_lwpoint(rot90_w), &p));
	CU_ASSERT_DOUBLE_EQUAL(p.x, 14.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(p.y, 17.0, 1e-12);
	CU_ASSERT_TRUE(rt_raster_world_to_raster(rast, rot90_w, &rot90_r, reason, sizeof(reason)));
	CU_ASSERT_TRUE(lwpoint_getPoint4d_p(lwgeom_as_lwpoint(rot90_r), &p));
	CU_ASSERT_DOUBLE_EQUAL(p.x, 2.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(p.y, 3.0, 1e-12);
	lwgeom_free(pt_in);
	lwgeom_free(rot90_w);
	lwgeom_free(rot90_r);

	cu_free_raster(rast);
}

static void
test_raster_geom_coords_dims_curves_and_errors(void)
{
	rt_raster rast;
	LWGEOM *in, *out = NULL, *back = NULL;
	POINT4D p;
	char reason[256];
	double angle = M_PI / 6.0;
	double s = 2.0;

	/* XYZM including NaN Z */
	rast = rt_raster_new(2, 2);
	rt_raster_set_offsets(rast, 10.0, 20.0);
	rt_raster_set_scale(rast, 2.0, -2.0);
	rt_raster_set_srid(rast, 4326);

	{
		POINTARRAY *pa = ptarray_construct(1, 1, 1);
		POINT4D src = {.x = 1.5, .y = 2.5, .z = NAN, .m = 99.5};
		ptarray_set_point4d(pa, 0, &src);
		in = lwpoint_as_lwgeom(lwpoint_construct(SRID_UNKNOWN, NULL, pa));
		CU_ASSERT_TRUE(rt_raster_raster_to_world(rast, in, &out, reason, sizeof(reason)));
		CU_ASSERT_TRUE(lwpoint_getPoint4d_p(lwgeom_as_lwpoint(out), &p));
		CU_ASSERT_DOUBLE_EQUAL(p.x, 11.0, 1e-12);
		CU_ASSERT_DOUBLE_EQUAL(p.y, 17.0, 1e-12);
		CU_ASSERT_TRUE(isnan(p.z));
		CU_ASSERT_DOUBLE_EQUAL(p.m, 99.5, 1e-12);
		lwgeom_free(in);
		lwgeom_free(out);
	}

	/* Similarity-rotated CIRCULARSTRING allowed (including 45-degree trigonometric matrix) */
	rt_raster_set_scale(rast, s * cos(angle), -s * cos(angle));
	rt_raster_set_skews(rast, s * sin(angle), s * sin(angle));
	in = lwgeom_from_wkt("CIRCULARSTRING(1 1, 2 2, 3 1)", LW_PARSER_CHECK_NONE);
	CU_ASSERT_TRUE(rt_raster_raster_to_world(rast, in, &out, reason, sizeof(reason)));
	CU_ASSERT_TRUE(rt_raster_world_to_raster(rast, out, &back, reason, sizeof(reason)));
	CU_ASSERT_EQUAL(back->type, CIRCSTRINGTYPE);
	lwgeom_free(out);
	lwgeom_free(back);

	rt_raster_set_scale(rast, s * cos(M_PI / 4.0), -s * cos(M_PI / 4.0));
	rt_raster_set_skews(rast, s * sin(M_PI / 4.0), s * sin(M_PI / 4.0));
	CU_ASSERT_TRUE(rt_raster_raster_to_world(rast, in, &out, reason, sizeof(reason)));
	CU_ASSERT_TRUE(rt_raster_world_to_raster(rast, out, &back, reason, sizeof(reason)));
	CU_ASSERT_EQUAL(back->type, CIRCSTRINGTYPE);
	lwgeom_free(out);
	lwgeom_free(back);

	/* Slightly anisotropic (2147483648, 2147483649) rejects CIRCULARSTRING */
	rt_raster_set_scale(rast, 2147483648.0, -2147483649.0);
	rt_raster_set_skews(rast, 0.0, 0.0);
	CU_ASSERT_FALSE(rt_raster_raster_to_world(rast, in, &out, reason, sizeof(reason)));
	CU_ASSERT_PTR_NOT_NULL(strstr(reason, "ST_CurveToLine"));
	lwgeom_free(in);

	/* Anisotropic / sheared raster rejects CIRCULARSTRING inside GEOMETRYCOLLECTION & CURVEPOLYGON */
	rt_raster_set_scale(rast, 2.0, -3.0);
	rt_raster_set_skews(rast, 0.5, 1.0);
	in = lwgeom_from_wkt("GEOMETRYCOLLECTION(POINT(1 1), CIRCULARSTRING(1 1, 2 2, 3 1))", LW_PARSER_CHECK_NONE);
	CU_ASSERT_FALSE(rt_raster_raster_to_world(rast, in, &out, reason, sizeof(reason)));
	CU_ASSERT_PTR_NOT_NULL(strstr(reason, "ST_CurveToLine"));
	lwgeom_free(in);

	in = lwgeom_from_wkt("CURVEPOLYGON(COMPOUNDCURVE(CIRCULARSTRING(1 1, 2 2, 3 1), (3 1, 1 1)))",
			     LW_PARSER_CHECK_NONE);
	CU_ASSERT_FALSE(rt_raster_raster_to_world(rast, in, &out, reason, sizeof(reason)));
	CU_ASSERT_PTR_NOT_NULL(strstr(reason, "ST_CurveToLine"));
	lwgeom_free(in);

	/* NURBSCURVE allowed on non-similarity raster */
	in = lwgeom_from_wkt("NURBSCURVE(2, (1 1, 2 3, 4 1))", LW_PARSER_CHECK_NONE);
	CU_ASSERT_TRUE(rt_raster_raster_to_world(rast, in, &out, reason, sizeof(reason)));
	CU_ASSERT_EQUAL(out->type, NURBSCURVETYPE);
	CU_ASSERT_TRUE(rt_raster_world_to_raster(rast, out, &back, reason, sizeof(reason)));
	CU_ASSERT_EQUAL(back->type, NURBSCURVETYPE);
	lwgeom_free(in);
	lwgeom_free(out);
	lwgeom_free(back);

	/* SRID errors */
	in = lwgeom_from_wkt("SRID=4326;POINT(1 1)", LW_PARSER_CHECK_NONE);
	CU_ASSERT_FALSE(rt_raster_raster_to_world(rast, in, &out, reason, sizeof(reason)));
	lwgeom_free(in);

	in = lwgeom_from_wkt("SRID=3857;POINT(1 1)", LW_PARSER_CHECK_NONE);
	CU_ASSERT_FALSE(rt_raster_world_to_raster(rast, in, &out, reason, sizeof(reason)));
	lwgeom_free(in);

	/* Singular & non-finite geotransforms rejected */
	rt_raster_set_scale(rast, 1.0, 4.0);
	rt_raster_set_skews(rast, 2.0, 2.0);
	in = lwgeom_from_wkt("POINT(1 1)", LW_PARSER_CHECK_NONE);
	CU_ASSERT_FALSE(rt_raster_raster_to_world(rast, in, &out, reason, sizeof(reason)));
	rt_raster_set_scale(rast, 0.0, 0.0);
	rt_raster_set_skews(rast, 0.0, 0.0);
	CU_ASSERT_FALSE(rt_raster_world_to_raster(rast, in, &out, reason, sizeof(reason)));
	rt_raster_set_offsets(rast, NAN, 0.0);
	rt_raster_set_scale(rast, 1.0, -1.0);
	CU_ASSERT_FALSE(rt_raster_raster_to_world(rast, in, &out, reason, sizeof(reason)));
	lwgeom_free(in);

	cu_free_raster(rast);
}

/* register tests */
void raster_geometry_suite_setup(void);
void raster_geometry_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("raster_geometry", NULL, NULL);
	PG_ADD_TEST(suite, test_raster_envelope);
	PG_ADD_TEST(suite, test_raster_envelope_geom);
	PG_ADD_TEST(suite, test_raster_convex_hull);
	PG_ADD_TEST(suite, test_raster_extent);
	PG_ADD_TEST(suite, test_raster_extent_precision);
	PG_ADD_TEST(suite, test_raster_extent_bounds_limit);
	PG_ADD_TEST(suite, test_raster_surface);
	PG_ADD_TEST(suite, test_raster_perimeter);
	PG_ADD_TEST(suite, test_raster_pixel_as_polygon);
	PG_ADD_TEST(suite, test_raster_get_pixel_bilinear);
	PG_ADD_TEST(suite, test_raster_new_from_geom);
	PG_ADD_TEST(suite, test_raster_copy_to_geometry_immutability);
	PG_ADD_TEST(suite, test_raster_geom_coords_basic_and_precision);
	PG_ADD_TEST(suite, test_raster_geom_coords_dims_curves_and_errors);
}


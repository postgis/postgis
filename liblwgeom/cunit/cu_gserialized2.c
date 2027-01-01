/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 * Copyright 2019 Paul Ramsey <pramsey@cleverelephant.ca>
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
#include "gserialized2.c" /* for gserialized_peek_gbox_p */
#include "cu_tester.h"

static void
test_g2flags_macros(void)
{
	uint8_t flags = 0;

	CU_ASSERT_EQUAL(0, G2FLAGS_GET_Z(flags));
	G2FLAGS_SET_Z(flags, 1);
	CU_ASSERT_EQUAL(1, G2FLAGS_GET_Z(flags));
	G2FLAGS_SET_Z(flags, 0);
	CU_ASSERT_EQUAL(0, G2FLAGS_GET_Z(flags));
	CU_ASSERT_EQUAL(0, G2FLAGS_GET_BBOX(flags));

	CU_ASSERT_EQUAL(0, G2FLAGS_GET_M(flags));
	G2FLAGS_SET_M(flags, 1);
	CU_ASSERT_EQUAL(1, G2FLAGS_GET_M(flags));

	CU_ASSERT_EQUAL(0, G2FLAGS_GET_BBOX(flags));
	G2FLAGS_SET_BBOX(flags, 1);
	CU_ASSERT_EQUAL(1, G2FLAGS_GET_BBOX(flags));

	CU_ASSERT_EQUAL(0, G2FLAGS_GET_GEODETIC(flags));
	G2FLAGS_SET_GEODETIC(flags, 1);
	CU_ASSERT_EQUAL(1, G2FLAGS_GET_GEODETIC(flags));

	flags = g2flags(1, 0, 1); /* z=1, m=0, geodetic=1 */

	CU_ASSERT_EQUAL(1, G2FLAGS_GET_GEODETIC(flags));
	CU_ASSERT_EQUAL(1, G2FLAGS_GET_Z(flags));
	CU_ASSERT_EQUAL(0, G2FLAGS_GET_M(flags));
	CU_ASSERT_EQUAL(2, G2FLAGS_GET_ZM(flags));

	flags = g2flags(1, 1, 1); /* z=1, m=1, geodetic=1 */

	CU_ASSERT_EQUAL(1, G2FLAGS_GET_GEODETIC(flags));
	CU_ASSERT_EQUAL(1, G2FLAGS_GET_Z(flags));
	CU_ASSERT_EQUAL(1, G2FLAGS_GET_M(flags));
	CU_ASSERT_EQUAL(3, G2FLAGS_GET_ZM(flags));

	flags = g2flags(0, 1, 0); /* z=0, m=1, geodetic=0 */

	CU_ASSERT_EQUAL(0, G2FLAGS_GET_GEODETIC(flags));
	CU_ASSERT_EQUAL(0, G2FLAGS_GET_Z(flags));
	CU_ASSERT_EQUAL(1, G2FLAGS_GET_M(flags));
	CU_ASSERT_EQUAL(1, G2FLAGS_GET_ZM(flags));

	flags = 0;
	G2FLAGS_SET_VERSION(flags, 0);
	CU_ASSERT_EQUAL(0, G2FLAGS_GET_VERSION(flags));
	G2FLAGS_SET_VERSION(flags, 1);
	CU_ASSERT_EQUAL(1, G2FLAGS_GET_VERSION(flags));
}

static void
test_gserialized2_extended_flags(void)
{
	LWGEOM *lwg1, *lwg2;
	GSERIALIZED *g;
	size_t size = 0;

	/* No extended flags, so 32 bytes for a point */
	lwg1 = lwgeom_from_wkt("POINT(100 100)", LW_PARSER_CHECK_NONE);
	size = gserialized2_from_lwgeom_size(lwg1);
	CU_ASSERT_EQUAL(size, 32);

	/* Add extended flag, we now expect 8 extra bytes */
	FLAGS_SET_SOLID(lwg1->flags, 1);
	CU_ASSERT_EQUAL(1, FLAGS_GET_SOLID(lwg1->flags));
	size = gserialized2_from_lwgeom_size(lwg1);
	CU_ASSERT_EQUAL(size, 40);

	/* We expect that the extended bit will be set on the serialization */
	g = gserialized2_from_lwgeom(lwg1, &size);
	CU_ASSERT_EQUAL(1, G2FLAGS_GET_EXTENDED(g->gflags));
	/* And that the serialization in fact hits 40 bytes */
	CU_ASSERT_EQUAL(size, 40);
	lwgeom_free(lwg1);
	lwg2 = lwgeom_from_gserialized2(g);
	lwfree(g);
	/* And that when deserialized again, the solid flag is still there */
	CU_ASSERT_EQUAL(1, FLAGS_GET_SOLID(lwg2->flags));
	lwgeom_free(lwg2);
}

static void
test_gserialized2_srid(void)
{
	GSERIALIZED s;
	int32_t srid, rv;

	srid = 4326;
	gserialized2_set_srid(&s, srid);
	rv = gserialized2_get_srid(&s);
	CU_ASSERT_EQUAL(rv, srid);

	srid = -3005;
	gserialized2_set_srid(&s, srid);
	rv = gserialized2_get_srid(&s);
	// printf("srid=%d rv=%d\n",srid,rv);
	CU_ASSERT_EQUAL(rv, SRID_UNKNOWN);

	srid = SRID_UNKNOWN;
	gserialized2_set_srid(&s, srid);
	rv = gserialized2_get_srid(&s);
	CU_ASSERT_EQUAL(rv, srid);

	srid = SRID_UNKNOWN;
	gserialized2_set_srid(&s, srid);
	rv = gserialized2_get_srid(&s);
	CU_ASSERT_EQUAL(rv, srid);

	srid = 100000;
	gserialized2_set_srid(&s, srid);
	rv = gserialized2_get_srid(&s);
	CU_ASSERT_EQUAL(rv, srid);
}

static void
test_gserialized2_from_lwgeom_size(void)
{
	LWGEOM *g;
	size_t size = 0;

	g = lwgeom_from_wkt("POINT(0 0)", LW_PARSER_CHECK_NONE);
	size = gserialized2_from_lwgeom_size(g);
	CU_ASSERT_EQUAL(size, 32);
	lwgeom_free(g);

	g = lwgeom_from_wkt("POINT(0 0 0)", LW_PARSER_CHECK_NONE);
	size = gserialized2_from_lwgeom_size(g);
	CU_ASSERT_EQUAL(size, 40);
	lwgeom_free(g);

	g = lwgeom_from_wkt("MULTIPOINT(0 0 0, 1 1 1)", LW_PARSER_CHECK_NONE);
	size = gserialized2_from_lwgeom_size(g);
	CU_ASSERT_EQUAL(size, 80);
	lwgeom_free(g);

	g = lwgeom_from_wkt("LINESTRING(0 0, 1 1)", LW_PARSER_CHECK_NONE);
	size = gserialized2_from_lwgeom_size(g);
	CU_ASSERT_EQUAL(size, 48);
	lwgeom_free(g);

	g = lwgeom_from_wkt("MULTILINESTRING((0 0, 1 1),(0 0, 1 1))", LW_PARSER_CHECK_NONE);
	size = gserialized2_from_lwgeom_size(g);
	CU_ASSERT_EQUAL(size, 96);
	lwgeom_free(g);

	g = lwgeom_from_wkt("POLYGON((0 0, 0 1, 1 1, 1 0, 0 0))", LW_PARSER_CHECK_NONE);
	size = gserialized2_from_lwgeom_size(g);
	CU_ASSERT_EQUAL(size, 104);
	lwgeom_free(g);

	g = lwgeom_from_wkt("POLYGON((-1 -1, -1 2, 2 2, 2 -1, -1 -1), (0 0, 0 1, 1 1, 1 0, 0 0))",
			    LW_PARSER_CHECK_NONE);
	size = gserialized2_from_lwgeom_size(g);
	CU_ASSERT_EQUAL(size, 184);
	lwgeom_free(g);
}

static void
test_lwgeom_from_gserialized2(void)
{
	LWGEOM *geom1, *geom2;
	GSERIALIZED *g1, *g2;
	char *in_ewkt, *out_ewkt;
	size_t i = 0;

	char *ewkt[] = {
	    "POINT EMPTY",
	    "POINT(0 0.2)",
	    "LINESTRING EMPTY",
	    "LINESTRING(-1 -1,-1 2.5,2 2,2 -1)",
	    "MULTIPOINT EMPTY",
	    "MULTIPOINT(0.9 0.9,0.9 0.9,0.9 0.9,0.9 0.9,0.9 0.9,0.9 0.9)",
	    "MULTIPOINT(0.9 0.9,0.9 0.9,EMPTY,0.9 0.9,0.9 0.9,0.9 0.9)",
	    "SRID=1;MULTILINESTRING EMPTY",
	    "SRID=1;MULTILINESTRING((-1 -1,-1 2.5,2 2,2 -1),(-1 -1,-1 2.5,2 2,2 -1),(-1 -1,-1 2.5,2 2,2 -1),(-1 -1,-1 2.5,2 2,2 -1))",
	    "POLYGON((-1 -1,-1 2.5,2 2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0 0))",
	    "POLYGON EMPTY",
	    "SRID=4326;POLYGON((-1 -1,-1 2.5,2 2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0 0))",
	    "SRID=4326;POLYGON EMPTY",
	    "SRID=4326;POLYGON((-1 -1,-1 2.5,2 2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0 0),(-0.5 -0.5,-0.5 -0.4,-0.4 -0.4,-0.4 -0.5,-0.5 -0.5))",
	    "SRID=100000;POLYGON((-1 -1 3,-1 2.5 3,2 2 3,2 -1 3,-1 -1 3),(0 0 3,0 1 3,1 1 3,1 0 3,0 0 3),(-0.5 -0.5 3,-0.5 -0.4 3,-0.4 -0.4 3,-0.4 -0.5 3,-0.5 -0.5 3))",
	    "SRID=4326;MULTIPOLYGON(((-1 -1,-1 2.5,2 2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0 0),(-0.5 -0.5,-0.5 -0.4,-0.4 -0.4,-0.4 -0.5,-0.5 -0.5)),((-1 -1,-1 2.5,2 2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0 0),(-0.5 -0.5,-0.5 -0.4,-0.4 -0.4,-0.4 -0.5,-0.5 -0.5)))",
	    "SRID=4326;MULTIPOLYGON EMPTY",
	    "SRID=4326;GEOMETRYCOLLECTION(POINT(0 1),POLYGON((-1 -1,-1 2.5,2 2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0 0)),MULTIPOLYGON(((-1 -1,-1 2.5,2 2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0 0),(-0.5 -0.5,-0.5 -0.4,-0.4 -0.4,-0.4 -0.5,-0.5 -0.5))))",
	    "SRID=4326;GEOMETRYCOLLECTION EMPTY",
	    "SRID=4326;GEOMETRYCOLLECTION(POINT EMPTY,MULTIPOLYGON EMPTY)",
	    "SRID=4326;GEOMETRYCOLLECTION(POINT(0 0.2),POINT EMPTY,POINT(0 0.2))",
	    "MULTICURVE((5 5 1 3,3 5 2 2,3 3 3 1,0 3 1 1),CIRCULARSTRING(0 0 0 0,0.26794 1 3 -2,0.5857864 1.414213 1 2))",
	    "MULTISURFACE(CURVEPOLYGON(CIRCULARSTRING(-2 0,-1 -1,0 0,1 -1,2 0,0 2,-2 0),(-1 0,0 0.5,1 0,0 1,-1 0)),((7 8,10 10,6 14,4 11,7 8)))",
	    "MULTISURFACE(CURVEPOLYGON(CIRCULARSTRING EMPTY))",
	    "POLYHEDRALSURFACE(((0 0 0,0 1 0,1 1 0,1 0 0,0 0 0)),((0 0 1,1 0 1,1 1 1,0 1 1,0 0 1)),((0 0 0,0 0 1,0 1 1,0 1 0,0 0 0)),((1 0 0,1 1 0,1 1 1,1 0 1,1 0 0)),((0 0 0,1 0 0,1 0 1,0 0 1,0 0 0)),((0 1 0,0 1 1,1 1 1,1 1 0,0 1 0)))",
	};

	for (i = 0; i < (sizeof ewkt / sizeof(char *)); i++)
	{
		size_t size1, size2;

		in_ewkt = ewkt[i];
		geom1 = lwgeom_from_wkt(in_ewkt, LW_PARSER_CHECK_NONE);
		lwgeom_add_bbox(geom1);
		if (geom1->bbox)
			gbox_float_round(geom1->bbox);
		size1 = gserialized2_from_lwgeom_size(geom1);
		g1 = gserialized2_from_lwgeom(geom1, &size2);
		CU_ASSERT_EQUAL(size1, size2);

		geom2 = lwgeom_from_gserialized2(g1);
		out_ewkt = lwgeom_to_ewkt(geom2);

		/* printf("\n in = %s\nout = %s\n", in_ewkt, out_ewkt); */
		ASSERT_STRING_EQUAL(in_ewkt, out_ewkt);
		g2 = gserialized2_from_lwgeom(geom2, &size2);
		CU_ASSERT_EQUAL(g1->gflags, g2->gflags);

		/* either both or none of the bboxes are null */
		CU_ASSERT(geom1->bbox != NULL || geom2->bbox == NULL);

		/* either both are null or they are the same */
		CU_ASSERT(geom1->bbox == NULL || gbox_same(geom1->bbox, geom2->bbox));

		lwfree(out_ewkt);
		lwfree(g1);
		lwfree(g2);
		lwgeom_free(geom1);
		lwgeom_free(geom2);

		/* SOLID / BOX INTERACTION */
		geom1 = lwgeom_from_wkt(in_ewkt, LW_PARSER_CHECK_NONE);
		lwgeom_add_bbox(geom1);
		FLAGS_SET_SOLID(geom1->flags, 1);
		size1 = gserialized2_from_lwgeom_size(geom1);
		g1 = gserialized2_from_lwgeom(geom1, &size2);
		CU_ASSERT_EQUAL(size1, size2);
		CU_ASSERT_EQUAL(LWSIZE_GET(g1->size), size2);
		geom2 = lwgeom_from_gserialized2(g1);
		CU_ASSERT_EQUAL(geom1->flags, geom2->flags);
		g2 = gserialized2_from_lwgeom(geom2, &size2);
		CU_ASSERT_EQUAL(LWSIZE_GET(g2->size), size2);
		CU_ASSERT_EQUAL(g1->gflags, g2->gflags);
		CU_ASSERT_EQUAL(FLAGS_GET_SOLID(geom2->flags), 1);
		lwfree(g1);
		lwfree(g2);
		lwgeom_free(geom1);
		lwgeom_free(geom2);
	}
}

static void
test_gserialized2_is_empty(void)
{
	int i = 0;
	struct gserialized_empty_cases {
		int ishex;
		const char *txt;
		int isempty;
	};

	struct gserialized_empty_cases cases[] = {
	    {0, "POINT EMPTY", 1},
	    {0, "POINT(1 1)", 0},
	    {0, "LINESTRING EMPTY", 1},
	    {0, "MULTILINESTRING EMPTY", 1},
	    {0, "MULTILINESTRING(EMPTY)", 1},
	    {0, "MULTILINESTRING(EMPTY,EMPTY)", 1},
	    {0, "MULTILINESTRING(EMPTY,(0 0,1 1))", 0},
	    {0, "MULTILINESTRING((0 0,1 1),EMPTY)", 0},
	    {0, "MULTILINESTRING(EMPTY,(0 0,1 1),EMPTY)", 0},
	    {0, "MULTILINESTRING(EMPTY,EMPTY,EMPTY)", 1},
	    {0, "MULTIPOLYGON (((9 9, 9 1, 1 1, 2 4, 7 7, 9 9)), EMPTY)", 0},
	    {0, "GEOMETRYCOLLECTION(POINT EMPTY,MULTILINESTRING(EMPTY,EMPTY,EMPTY))", 1},
	    {0, "GEOMETRYCOLLECTION(POINT EMPTY,MULTILINESTRING(EMPTY),POINT(1 1))", 0},
	    {0, "GEOMETRYCOLLECTION(POINT EMPTY,MULTILINESTRING(EMPTY, (0 0)),POINT EMPTY)", 0},
	    {0, "GEOMETRYCOLLECTION(POLYGON EMPTY,POINT EMPTY,MULTILINESTRING(EMPTY,EMPTY),POINT EMPTY)", 1},
	    {0,
	     "GEOMETRYCOLLECTION(POLYGON EMPTY,GEOMETRYCOLLECTION(POINT EMPTY),MULTILINESTRING(EMPTY,EMPTY),POINT EMPTY)",
	     1},
	    {1, "0101000000000000000000F87F000000000000F87F", 1}, /* POINT EMPTY */
	    {1, "010200000000000000", 1},                         /* LINESTRING EMPTY */
	    {1, "010400000000000000", 1},                         /* MULTIPOINT EMPTY */
	    {1,
	     "0105000000020000000102000000020000000000000000000000000000000000000000000000000000000000000000000000010200000000000000",
	     0}, /* MULTILINESTRING ((0 0, 0 0), EMPTY) */
	    {1,
	     "0105000000020000000102000000000000000102000000020000000000000000000000000000000000000000000000000000000000000000000000",
	     0},                                  /* MULTILINESTRING (EMPTY,(0 0, 0 0)) */
	    {1, "010300000000000000", 1},         /* POLYGON EMPTY */
	    {1, "01030000000100000000000000", 1}, /* POLYGON(EMPTY) */
	    {1, "010300000002000000000000000100000000000000000000000000000000000000", 0}, /* POLYGON(EMPTY, (0 0)) */
	    {1,
	     "0107000000030000000102000000000000000103000000020000000000000000000000010200000000000000",
	     1}, /* GEOMETRYCOLLECTION(LINESTRING EMPTY, POLYGON(EMPTY, EMPTY), LINESTRING EMPTY) */
	    {1, NULL, 0}};

	while (cases[i].txt)
	{
		LWGEOM *lw = NULL;
		if (cases[i].ishex)
			lw = lwgeom_from_hexwkb(cases[i].txt, LW_PARSER_CHECK_NONE);
		else
			lw = lwgeom_from_wkt(cases[i].txt, LW_PARSER_CHECK_NONE);

		GSERIALIZED *g = gserialized2_from_lwgeom(lw, 0);
		int ie = gserialized2_is_empty(g);
		// printf("%s: we say %d, they say %d\n", cases[i].wkt, cases[i].isempty, ie);
		CU_ASSERT_EQUAL(ie, cases[i].isempty);
		lwgeom_free(lw);
		lwfree(g);
		i++;
	}
}

static void
test_on_gser2_lwgeom_count_vertices(void)
{
	LWGEOM *lwgeom;
	GSERIALIZED *g_ser1;
	size_t ret_size;

	lwgeom = lwgeom_from_wkt("MULTIPOINT(-1 -1,-1 2.5,2 2,2 -1,1 1,2 2,4 5)", LW_PARSER_CHECK_NONE);
	CU_ASSERT_EQUAL(lwgeom_count_vertices(lwgeom), 7);
	g_ser1 = gserialized2_from_lwgeom(lwgeom, &ret_size);
	lwgeom_free(lwgeom);

	lwgeom = lwgeom_from_gserialized2(g_ser1);
	CU_ASSERT_EQUAL(lwgeom_count_vertices(lwgeom), 7);
	lwgeom_free(lwgeom);

	lwgeom = lwgeom_from_gserialized2(g_ser1);

	CU_ASSERT_EQUAL(lwgeom_count_vertices(lwgeom), 7);
	lwgeom_free(lwgeom);

	lwfree(g_ser1);
}

static void
test_gserialized2_peek_gbox_p_no_box_when_empty(void)
{
	uint32_t i;

	char *ewkt[] = {"POINT EMPTY",
			"LINESTRING EMPTY",
			"MULTIPOINT EMPTY",
			"MULTIPOINT (EMPTY)",
			"MULTILINESTRING EMPTY",
			"MULTILINESTRING (EMPTY)"};

	for (i = 0; i < (sizeof ewkt / sizeof(char *)); i++)
	{
		LWGEOM *geom = lwgeom_from_wkt(ewkt[i], LW_PARSER_CHECK_NONE);
		GBOX box;
		gbox_init(&box);

		GSERIALIZED *gser = gserialized2_from_lwgeom(geom, NULL);

		CU_ASSERT_FALSE(gserialized2_has_bbox(gser));

		CU_ASSERT_EQUAL(LW_FAILURE, gserialized2_peek_gbox_p(gser, &box));

		lwgeom_free(geom);
		lwfree(gser);
	}
}

static void
test_gserialized2_peek_gbox_p_gets_correct_box(void)
{
	uint32_t i;

	char *ewkt[] = {"POINT (2.2945672355 48.85822923236)",
			"POINTZ (2.2945672355 48.85822923236 15)",
			"POINTM (2.2945672355 48.85822923236 12)",
			"POINT ZM (2.2945672355 48.85822923236 12 2)",
			"MULTIPOINT ((-76.45402132523 44.225406213532))",
			"MULTIPOINT Z ((-76.45402132523 44.225406213532 112))",
			"MULTIPOINT ZM ((-76.45402132523 44.225406213532 112 44))",
			"LINESTRING (2.2945672355 48.85822923236, -76.45402132523 44.225406213532)",
			"LINESTRING Z (2.2945672355 48.85822923236 6, -76.45402132523 44.225406213532 8)",
			"LINESTRING ZM (2.2945672355 48.85822923236 3 2, -76.45402132523 44.225406213532 9 4)",
			"MULTILINESTRING ((2.2945672355 48.85822923236, -76.45402132523 44.225406213532))",
			"MULTILINESTRING Z ((2.2945672355 48.85822923236 4, -76.45402132523 44.225406213532 3))"};

	for (i = 0; i < (sizeof ewkt / sizeof(char *)); i++)
	{
		LWGEOM *geom = lwgeom_from_wkt(ewkt[i], LW_PARSER_CHECK_NONE);
		GBOX box_from_peek;
		GBOX box_from_lwgeom;
		gbox_init(&box_from_peek);
		gbox_init(&box_from_lwgeom);

		GSERIALIZED *gser = gserialized2_from_lwgeom(geom, NULL);

		CU_ASSERT_FALSE(gserialized2_has_bbox(gser));

		lwgeom_calculate_gbox(geom, &box_from_lwgeom);
		gserialized2_peek_gbox_p(gser, &box_from_peek);

		gbox_float_round(&box_from_lwgeom);

		CU_ASSERT_TRUE(gbox_same(&box_from_peek, &box_from_lwgeom));

		lwgeom_free(geom);
		lwfree(gser);
	}
}

static void
test_gserialized2_peek_gbox_p_fails_for_unsupported_cases(void)
{
	uint32_t i;

	char *ewkt[] = {
	    "MULTIPOINT ((-76.45402132523 44.225406213532), (-72 33))",
	    "LINESTRING (2.2945672355 48.85822923236, -76.45402132523 44.225406213532, -72 33)",
	    "MULTILINESTRING ((2.2945672355 48.85822923236, -76.45402132523 44.225406213532, -72 33))",
	    "MULTILINESTRING ((2.2945672355 48.85822923236, -76.45402132523 44.225406213532), (-72 33, -71 32))"};

	for (i = 0; i < (sizeof ewkt / sizeof(char *)); i++)
	{
		LWGEOM *geom = lwgeom_from_wkt(ewkt[i], LW_PARSER_CHECK_NONE);
		GBOX box;
		gbox_init(&box);
		lwgeom_drop_bbox(geom);

		/* Construct a GSERIALIZED* that doesn't have a box, so that we can test the
		 * actual logic of the peek function */
		size_t expected_size = gserialized2_from_lwgeom_size(geom);
		GSERIALIZED *gser = lwalloc(expected_size);
		uint8_t *ptr = (uint8_t *)gser;

		LWSIZE_SET(gser->size, expected_size);
		gserialized2_set_srid(gser, geom->srid);
		gser->gflags = lwflags_get_g2flags(geom->flags);

		ptr += 8; /* Skip header */
		gserialized2_from_lwgeom_any(geom, ptr);

		CU_ASSERT_FALSE(gserialized2_has_bbox(gser));
		CU_ASSERT_EQUAL(LW_FAILURE, gserialized2_peek_gbox_p(gser, &box));

		lwgeom_free(geom);
		lwfree(gser);
	}
}

static int
peek2_point_helper(char *geometry, POINT4D *p)
{
	cu_error_msg_reset();
	p->x = p->y = p->z = p->m = 0;
	LWGEOM *geom = lwgeom_from_wkt(geometry, LW_PARSER_CHECK_NONE);
	CU_ASSERT(geom != NULL);
	GSERIALIZED *g = gserialized2_from_lwgeom(geom, NULL);
	CU_ASSERT(g != NULL);

	int ret = gserialized2_peek_first_point(g, p);
	lwfree(g);
	lwgeom_free(geom);

	return ret;
}

static void
test_gserialized2_peek_first_point(void)
{
	POINT4D p = {0};

	CU_ASSERT(peek2_point_helper("POINT(1 2)", &p) == LW_SUCCESS);
	CU_ASSERT_EQUAL(p.x, 1);
	CU_ASSERT_EQUAL(p.y, 2);

	CU_ASSERT(peek2_point_helper("POINTZ(10 20 30)", &p) == LW_SUCCESS);
	CU_ASSERT_EQUAL(p.x, 10);
	CU_ASSERT_EQUAL(p.y, 20);
	CU_ASSERT_EQUAL(p.z, 30);

	CU_ASSERT(peek2_point_helper("POINTM(100 200 300)", &p) == LW_SUCCESS);
	CU_ASSERT_EQUAL(p.x, 100);
	CU_ASSERT_EQUAL(p.y, 200);
	CU_ASSERT_EQUAL(p.m, 300);

	CU_ASSERT(peek2_point_helper("POINTZM(1000 2000 3000 4000)", &p) == LW_SUCCESS);
	CU_ASSERT_EQUAL(p.x, 1000);
	CU_ASSERT_EQUAL(p.y, 2000);
	CU_ASSERT_EQUAL(p.z, 3000);
	CU_ASSERT_EQUAL(p.m, 4000);

	CU_ASSERT(peek2_point_helper("MULTIPOINT((0 0), (1 1))", &p) == LW_FAILURE);
	CU_ASSERT(peek2_point_helper("LINESTRING(0 0, 1 1)", &p) == LW_FAILURE);
	CU_ASSERT(peek2_point_helper("MULTILINESTRING((0 0, 1 1), (0 0, 1 1))", &p) == LW_FAILURE);
	CU_ASSERT(peek2_point_helper("POLYGON((0 0, 1 1, 1 0, 0 0))", &p) == LW_FAILURE);
}

static GSERIALIZED *
gserialized2_from_hexbytes(const char *hex)
{
	uint8_t *bytes;
	size_t size;
	GSERIALIZED *g;

	size = strlen(hex) / 2;
	bytes = bytes_from_hexbytes(hex, strlen(hex));
	g = lwalloc(size);
	memcpy(g, bytes, size);
	lwfree(bytes);
	return g;
}

static void assert_gserialized2_malformed_rejected(GSERIALIZED *g);

#if defined(__GNUC__) || defined(__clang__)
#define CUNIT_NOINLINE __attribute__((noinline))
#else
#define CUNIT_NOINLINE
#endif

static CUNIT_NOINLINE uint8_t *
gserialized2_test_payload_p(GSERIALIZED *g)
{
	return (uint8_t *)(void *)gserialized2_get_geometry_p(g);
}

#undef CUNIT_NOINLINE

static void
test_gserialized2_malformed_collection_count(void)
{
	const char *hex =
	    "8001000000000044000000000000803f0000000000000040"
	    "070000000200000001000000f03f000000000000f03f";
	GSERIALIZED *g = gserialized2_from_hexbytes(hex);
	LWGEOM *geom;

	cu_error_msg_reset();
	geom = lwgeom_from_gserialized2(g);

	CU_ASSERT_PTR_NULL(geom);
	CU_ASSERT_NOT_EQUAL(strlen(cu_error_msg), 0);

	lwfree(g);
}

static void
test_gserialized2_malformed_nurbs_degree(void)
{
	LWGEOM *lwgeom = lwgeom_from_wkt("NURBSCURVE(2, (0 0, 1 1, 2 0))", LW_PARSER_CHECK_NONE);
	GSERIALIZED *g;
	uint8_t *payload;
	uint32_t type;
	uint32_t npoints;
	uint32_t degree = 3;

	CU_ASSERT_PTR_NOT_NULL_FATAL(lwgeom);
	g = gserialized2_from_lwgeom(lwgeom, NULL);
	CU_ASSERT_PTR_NOT_NULL_FATAL(g);

	payload = gserialized2_test_payload_p(g);
	memcpy(&type, payload, sizeof(type));
	memcpy(&npoints, payload + sizeof(uint32_t), sizeof(npoints));
	CU_ASSERT_EQUAL(type, NURBSCURVETYPE);
	CU_ASSERT_EQUAL(npoints, 3);
	/* Three control points cannot support a degree-3 curve. */
	memcpy(payload + 2 * sizeof(uint32_t), &degree, sizeof(degree));

	assert_gserialized2_malformed_rejected(g);

	lwgeom_free(lwgeom);
	lwfree(g);
}

/*
 * A ring point count that claims far more points than the serialized
 * buffer actually holds implies a read past the end of the payload; that
 * is the memory-safety hazard OSSFuzz 544800490 found, and it must stay
 * rejected regardless of whether the claimed count is itself a
 * geometrically plausible ring size.
 */
static void
test_gserialized2_malformed_polygon_ring_count(void)
{
	LWGEOM *lwgeom = lwgeom_from_wkt("POLYGON((0 0, 1 0, 1 1, 0 0))", LW_PARSER_CHECK_NONE);
	LWGEOM *malformed_lwgeom;
	GSERIALIZED *g;
	uint8_t *payload;
	uint32_t type;
	uint32_t nrings;
	uint32_t npoints = 0x10000000; /* claims ~4GB of ring ordinates */

	CU_ASSERT_PTR_NOT_NULL_FATAL(lwgeom);
	g = gserialized2_from_lwgeom(lwgeom, NULL);
	CU_ASSERT_PTR_NOT_NULL_FATAL(g);

	payload = gserialized2_test_payload_p(g);
	memcpy(&type, payload, sizeof(type));
	memcpy(&nrings, payload + sizeof(uint32_t), sizeof(nrings));
	CU_ASSERT_EQUAL(type, POLYGONTYPE);
	CU_ASSERT_EQUAL(nrings, 1);
	memcpy(payload + 2 * sizeof(uint32_t), &npoints, sizeof(npoints));

	cu_error_msg_reset();
	malformed_lwgeom = lwgeom_from_gserialized2(g);
	CU_ASSERT_PTR_NULL(malformed_lwgeom);
	CU_ASSERT_NOT_EQUAL(strlen(cu_error_msg), 0);

	lwgeom_free(lwgeom);
	lwfree(g);
}

/*
 * Rings with 1-3 points are geometrically invalid (not simple closed
 * rings) but memory-safe: their declared point count still fits the
 * serialized buffer. PostGIS intentionally stores and round-trips such
 * polygons; ST_IsValid, not deserialization, is where that gets flagged.
 * See Trac #408 and #4470, and ST_GeomFromGeoJSON's degenerate-ring
 * handling.
 */
static void
test_gserialized2_short_polygon_ring_roundtrip(void)
{
	const char *short_ring_wkt[] = {
	    "POLYGON((0 0))",
	    "POLYGON((0 0, 1 0, 1 1))",
	};
	const uint32_t expected_npoints[] = {1, 3};
	size_t i;

	for (i = 0; i < sizeof(short_ring_wkt) / sizeof(short_ring_wkt[0]); i++)
	{
		LWGEOM *lwgeom = lwgeom_from_wkt(short_ring_wkt[i], LW_PARSER_CHECK_NONE);
		GSERIALIZED *g;
		LWGEOM *roundtrip;
		LWPOLY *poly;

		CU_ASSERT_PTR_NOT_NULL_FATAL(lwgeom);
		g = gserialized2_from_lwgeom(lwgeom, NULL);
		CU_ASSERT_PTR_NOT_NULL_FATAL(g);

		cu_error_msg_reset();
		roundtrip = lwgeom_from_gserialized2(g);
		CU_ASSERT_PTR_NOT_NULL_FATAL(roundtrip);
		CU_ASSERT_EQUAL(strlen(cu_error_msg), 0);

		CU_ASSERT_EQUAL(roundtrip->type, POLYGONTYPE);
		poly = (LWPOLY *)roundtrip;
		CU_ASSERT_EQUAL(poly->nrings, 1);
		CU_ASSERT_EQUAL(poly->rings[0]->npoints, expected_npoints[i]);

		lwgeom_free(lwgeom);
		lwgeom_free(roundtrip);
		lwfree(g);
	}
}

static void
test_gserialized2_malformed_nurbs_short_vectors(void)
{
#if defined(POSTGIS_ASAN_ALLOCATOR_SIZE)
	LWGEOM *lwgeom = lwgeom_from_wkt("NURBSCURVE(2, (0 0, 1 1, 2 0))", LW_PARSER_CHECK_NONE);
	GSERIALIZED *full;
	GSERIALIZED *short_g;
	size_t short_size;

	CU_ASSERT_PTR_NOT_NULL_FATAL(lwgeom);
	full = gserialized2_from_lwgeom(lwgeom, NULL);
	CU_ASSERT_PTR_NOT_NULL_FATAL(full);

	short_size = (size_t)(gserialized2_test_payload_p(full) - (uint8_t *)(void *)full) + 6 * sizeof(uint32_t);
	short_g = malloc(short_size);
	CU_ASSERT_PTR_NOT_NULL_FATAL(short_g);
	memcpy(short_g, full, short_size);

	assert_gserialized2_malformed_rejected(short_g);

	free(short_g);
	lwfree(full);
	lwgeom_free(lwgeom);
#else
	CU_PASS("short NURBS vector validation requires AddressSanitizer allocation metadata");
#endif
}

static void
assert_gserialized2_malformed_rejected(GSERIALIZED *g)
{
	LWGEOM *geom;
	GBOX box;
	POINT4D point;

	memset(&box, 0, sizeof(box));
	memset(&point, 0, sizeof(point));

	cu_error_msg_reset();
	geom = lwgeom_from_gserialized2(g);
	CU_ASSERT_PTR_NULL(geom);
	CU_ASSERT_NOT_EQUAL(strlen(cu_error_msg), 0);

	CU_ASSERT_TRUE(gserialized2_is_empty(g));
	CU_ASSERT_EQUAL(gserialized2_peek_gbox_p(g, &box), LW_FAILURE);
	CU_ASSERT_EQUAL(gserialized2_peek_first_point(g, &point), LW_FAILURE);
}

static void
test_gserialized2_malformed_empty_polygon_ring(void)
{
	LWGEOM *lwgeom = lwgeom_from_wkt("POLYGON((0 0, 1 0, 1 1, 0 0))", LW_PARSER_CHECK_NONE);
	GSERIALIZED *g;
	uint8_t *payload;
	uint32_t npoints = 0;

	CU_ASSERT_PTR_NOT_NULL_FATAL(lwgeom);
	g = gserialized2_from_lwgeom(lwgeom, NULL);
	CU_ASSERT_PTR_NOT_NULL_FATAL(g);
	payload = gserialized2_test_payload_p(g);
	memcpy(payload + 2 * sizeof(uint32_t), &npoints, sizeof(npoints));
	assert_gserialized2_malformed_rejected(g);

	lwgeom_free(lwgeom);
	lwfree(g);
}

static void
test_gserialized2_malformed_declared_size(void)
{
	const char *declared_size_0 =
	    "0000000000000044000000000000803f0000000000000040"
	    "070000000200000001000000f03f000000000000f03f";
	const char *declared_size_23 =
	    "5c00000000000044000000000000803f0000000000000040"
	    "070000000200000001000000f03f000000000000f03f";
	GSERIALIZED *g;

	g = gserialized2_from_hexbytes(declared_size_0);
	assert_gserialized2_malformed_rejected(g);
	lwfree(g);

	g = gserialized2_from_hexbytes(declared_size_23);
	assert_gserialized2_malformed_rejected(g);
	lwfree(g);
}

static void
test_gserialized2_malformed_short_allocation(void)
{
#if defined(POSTGIS_ASAN_ALLOCATOR_SIZE)
	const char *hex = "8001000000000044";
	uint8_t *bytes = bytes_from_hexbytes(hex, strlen(hex));
	GSERIALIZED *g = malloc(strlen(hex) / 2);

	CU_ASSERT_PTR_NOT_NULL_FATAL(g);
	memcpy(g, bytes, strlen(hex) / 2);
	assert_gserialized2_malformed_rejected(g);

	free(g);
	lwfree(bytes);
#else
	CU_PASS("shorter-than-declared allocation validation requires AddressSanitizer allocation metadata");
#endif
}

static void
test_gserialized2_wkb_roundtrip_float_rounded_box(void)
{
	const char *hex =
	    "0102000000030000000000000000000000000000f03f0000000000000040"
	    "0101000000000000000f03f0000000000000040000000000000f03";
	size_t wkb_size = strlen(hex) / 2;
	uint8_t *wkb = bytes_from_hexbytes(hex, strlen(hex));
	LWGEOM *input = lwgeom_from_wkb(wkb, wkb_size, LW_PARSER_CHECK_NONE);
	GSERIALIZED *serialized;
	LWGEOM *roundtrip;
	size_t serialized_size = 0;
	GBOX input_box;
	GBOX roundtrip_box;

	CU_ASSERT_PTR_NOT_NULL_FATAL(input);
	serialized = gserialized2_from_lwgeom(input, &serialized_size);
	CU_ASSERT_PTR_NOT_NULL_FATAL(serialized);
	roundtrip = lwgeom_from_gserialized2(serialized);
	CU_ASSERT_PTR_NOT_NULL_FATAL(roundtrip);

	CU_ASSERT_EQUAL(serialized_size, LWSIZE_GET(serialized->size));
	CU_ASSERT_PTR_NOT_NULL(input->bbox);
	CU_ASSERT_PTR_NOT_NULL(roundtrip->bbox);
	CU_ASSERT_FALSE(gbox_same(input->bbox, roundtrip->bbox));
	CU_ASSERT_EQUAL(lwgeom_calculate_gbox_cartesian(input, &input_box), LW_SUCCESS);
	CU_ASSERT_EQUAL(lwgeom_calculate_gbox_cartesian(roundtrip, &roundtrip_box), LW_SUCCESS);
	CU_ASSERT_TRUE(gbox_same(&input_box, &roundtrip_box));

	lwgeom_free(input);
	lwgeom_free(roundtrip);
	lwfree(serialized);
	lwfree(wkb);
}

/* G7: lwgeom_add_bbox cache hit / empty handling and gserialized2 serialization parity */
static void
test_gserialized2_bbox_empty_collections(void)
{
	const char *cases[] = {
	    "POINT EMPTY",
	    "GEOMETRYCOLLECTION(POINT EMPTY, MULTILINESTRING EMPTY)",
	    "GEOMETRYCOLLECTION(POINT EMPTY, LINESTRING(1 2, 3 4), POLYGON EMPTY)",
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		LWGEOM *uncached = lwgeom_from_wkt(cases[i], LW_PARSER_CHECK_NONE);
		LWGEOM *cached = lwgeom_from_wkt(cases[i], LW_PARSER_CHECK_NONE);
		GBOX *orig_box;
		size_t sz1 = 0, sz2 = 0;
		GSERIALIZED *g1, *g2;

		CU_ASSERT_PTR_NOT_NULL_FATAL(uncached);
		CU_ASSERT_PTR_NOT_NULL_FATAL(cached);
		lwgeom_drop_bbox(uncached);
		lwgeom_add_bbox(cached);
		orig_box = cached->bbox;
		lwgeom_add_bbox(cached);
		CU_ASSERT_PTR_EQUAL(cached->bbox, orig_box);

		g1 = gserialized2_from_lwgeom(uncached, &sz1);
		g2 = gserialized2_from_lwgeom(cached, &sz2);
		CU_ASSERT_PTR_NOT_NULL_FATAL(g1);
		CU_ASSERT_PTR_NOT_NULL_FATAL(g2);
		CU_ASSERT_EQUAL(sz1, sz2);
		CU_ASSERT_EQUAL(memcmp(g1, g2, sz1), 0);

		if (i < 2)
		{
			CU_ASSERT_PTR_NULL(uncached->bbox);
			CU_ASSERT_PTR_NULL(cached->bbox);
			CU_ASSERT_EQUAL(FLAGS_GET_BBOX(uncached->flags), 0);
			CU_ASSERT_EQUAL(FLAGS_GET_BBOX(cached->flags), 0);
		}
		else
		{
			CU_ASSERT_PTR_NOT_NULL(uncached->bbox);
			CU_ASSERT_PTR_NOT_NULL(cached->bbox);
			CU_ASSERT_EQUAL(FLAGS_GET_BBOX(uncached->flags), 1);
		}

		lwfree(g1);
		lwfree(g2);
		lwgeom_free(uncached);
		lwgeom_free(cached);
	}
}

static void
test_gserialized2_max_nesting_depth(void)
{
	GSERIALIZED *g;
	uint8_t *payload;
	size_t sz = 0;
	int isempty = LW_TRUE;

	cu_test_gserialized_depth(G2FLAG_VER_0,
				  lwgeom_from_gserialized2,
				  gserialized2_from_lwgeom,
				  gserialized2_is_empty,
				  assert_gserialized2_malformed_rejected);

	g = cu_make_nested_gserialized(G2FLAG_VER_0, LW_GSERIALIZED_MAX_DEPTH + 1);
	payload = gserialized2_test_payload_p(g);
	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(lwgeom_from_gserialized2_buffer(payload, 0, &sz, SRID_UNKNOWN, 0));
	CU_ASSERT_PTR_NOT_NULL(strstr(cu_error_msg, "nested more than 1000 levels deep"));
	cu_error_msg_reset();
	CU_ASSERT_EQUAL(gserialized2_is_empty_recurse(payload, &isempty, 0), 0);
	CU_ASSERT_PTR_NOT_NULL(strstr(cu_error_msg, "nested more than 1000 levels deep"));
	lwfree(g);
}

static void
test_gserialized2_box_extended_flags(void)
{
	LWGEOM *lwg = lwgeom_from_wkt("LINESTRING(0 0, 1 2, 3 4)", LW_PARSER_CHECK_NONE);
	GSERIALIZED *g, *stripped, *reboxed, *roundtrip, *unchanged;
	uint8_t bad[16] = {0};
	GBOX box, got;
	LWGEOM *out;

	CU_ASSERT_PTR_NOT_NULL_FATAL(lwg);
	FLAGS_SET_SOLID(lwg->flags, 1);
	g = gserialized2_from_lwgeom(lwg, NULL);
	CU_ASSERT_PTR_NOT_NULL_FATAL(g);
	CU_ASSERT_TRUE(G2FLAGS_GET_BBOX(g->gflags) && G2FLAGS_GET_EXTENDED(g->gflags));

	stripped = gserialized2_drop_gbox(g);
	CU_ASSERT_PTR_NOT_NULL_FATAL(stripped);
	CU_ASSERT_TRUE(!G2FLAGS_GET_BBOX(stripped->gflags) && G2FLAGS_GET_EXTENDED(stripped->gflags));
	unchanged = gserialized2_drop_gbox(stripped);
	CU_ASSERT_EQUAL(LWSIZE_GET(stripped->size), LWSIZE_GET(unchanged->size));
	CU_ASSERT_EQUAL(0, memcmp(stripped, unchanged, LWSIZE_GET(stripped->size)));

	lwgeom_calculate_gbox(lwg, &box);
	reboxed = gserialized2_set_gbox(stripped, &box);
	CU_ASSERT_PTR_NOT_NULL_FATAL(reboxed);
	CU_ASSERT_TRUE(G2FLAGS_GET_BBOX(reboxed->gflags) && G2FLAGS_GET_EXTENDED(reboxed->gflags));
	CU_ASSERT_EQUAL(LW_SUCCESS, gserialized2_get_gbox_p(reboxed, &got));
	CU_ASSERT_DOUBLE_EQUAL(got.ymax, 4.0, 1e-6);

	roundtrip = gserialized2_drop_gbox(reboxed);
	CU_ASSERT_EQUAL(LWSIZE_GET(stripped->size), LWSIZE_GET(roundtrip->size));
	CU_ASSERT_EQUAL(0, memcmp(stripped, roundtrip, LWSIZE_GET(stripped->size)));
	out = lwgeom_from_gserialized2(roundtrip);
	CU_ASSERT_TRUE(out && FLAGS_GET_SOLID(out->flags) && lwgeom_same(lwg, out));

	LWSIZE_SET(((GSERIALIZED *)bad)->size, sizeof(bad));
	((GSERIALIZED *)bad)->gflags = G2FLAG_BBOX | G2FLAG_EXTENDED;
	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(gserialized2_drop_gbox((GSERIALIZED *)bad));
	CU_ASSERT_PTR_NOT_NULL(strstr(cu_error_msg, "truncated GSERIALIZED input"));
	cu_error_msg_reset();

	lwgeom_free(out);
	lwfree(roundtrip);
	lwfree(reboxed);
	lwfree(unchanged);
	lwfree(stripped);
	lwfree(g);
	lwgeom_free(lwg);
}

/*
** Used by test harness to register the tests in this file.
*/
void gserialized2_suite_setup(void);
void
gserialized2_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("serialization/deserialization v2", NULL, NULL);
	PG_ADD_TEST(suite, test_g2flags_macros);
	PG_ADD_TEST(suite, test_gserialized2_srid);
	PG_ADD_TEST(suite, test_gserialized2_from_lwgeom_size);
	PG_ADD_TEST(suite, test_lwgeom_from_gserialized2);
	PG_ADD_TEST(suite, test_on_gser2_lwgeom_count_vertices);
	PG_ADD_TEST(suite, test_gserialized2_is_empty);
	PG_ADD_TEST(suite, test_gserialized2_peek_gbox_p_no_box_when_empty);
	PG_ADD_TEST(suite, test_gserialized2_peek_gbox_p_gets_correct_box);
	PG_ADD_TEST(suite, test_gserialized2_peek_gbox_p_fails_for_unsupported_cases);
	PG_ADD_TEST(suite, test_gserialized2_extended_flags);
	PG_ADD_TEST(suite, test_gserialized2_peek_first_point);
	PG_ADD_TEST(suite, test_gserialized2_malformed_collection_count);
	PG_ADD_TEST(suite, test_gserialized2_malformed_nurbs_degree);
	PG_ADD_TEST(suite, test_gserialized2_malformed_polygon_ring_count);
	PG_ADD_TEST(suite, test_gserialized2_short_polygon_ring_roundtrip);
	PG_ADD_TEST(suite, test_gserialized2_malformed_nurbs_short_vectors);
	PG_ADD_TEST(suite, test_gserialized2_malformed_declared_size);
	PG_ADD_TEST(suite, test_gserialized2_malformed_empty_polygon_ring);
	PG_ADD_TEST(suite, test_gserialized2_malformed_short_allocation);
	PG_ADD_TEST(suite, test_gserialized2_wkb_roundtrip_float_rounded_box);
	PG_ADD_TEST(suite, test_gserialized2_bbox_empty_collections);
	PG_ADD_TEST(suite, test_gserialized2_max_nesting_depth);
	PG_ADD_TEST(suite, test_gserialized2_box_extended_flags);
}

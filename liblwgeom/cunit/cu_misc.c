/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 * Copyright 2008 Paul Ramsey
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#include <ctype.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "CUnit/Basic.h"

#include "liblwgeom_internal.h"
#include "bytebuffer.h"
#include "lwascii.h"
#include "optionlist.h"
#include "stringlist.h"
#include "cu_tester.h"

static void
test_misc_error_prefix(void)
{
	const char *format = "%s (%d)";
	char long_func[1025];

	lwerror("literal message");
	ASSERT_STRING_EQUAL(cu_error_msg, "test_misc_error_prefix: literal message");

	lwerror(format, "50% complete", 50);
	ASSERT_STRING_EQUAL(cu_error_msg, "test_misc_error_prefix: 50% complete (50)");

	(lwerror)("abi fallback");
	ASSERT_STRING_EQUAL(cu_error_msg, "abi fallback");

	memset(long_func, 'a', sizeof(long_func) - 1);
	long_func[sizeof(long_func) - 1] = '\0';
	lwerror_func(long_func, "overflow fallback");
	ASSERT_STRING_EQUAL(cu_error_msg, "overflow fallback");

	cu_error_msg_reset();
}

static void test_misc_simplify(void)
{
	LWGEOM *geom;
	LWGEOM *geom2d;
	char *wkt_out;

	geom = lwgeom_from_wkt("LINESTRING(0 0,0 10,0 51,50 20,30 20,7 32)", LW_PARSER_CHECK_NONE);
	geom2d = lwgeom_simplify(geom, 2, LW_FALSE);
	wkt_out = lwgeom_to_ewkt(geom2d);
	ASSERT_STRING_EQUAL("LINESTRING(0 0,0 51,50 20,30 20,7 32)",wkt_out);
	lwgeom_free(geom);
	lwgeom_free(geom2d);
	lwfree(wkt_out);

	geom = lwgeom_from_wkt("MULTILINESTRING((0 0,0 10,0 51,50 20,30 20,7 32))", LW_PARSER_CHECK_NONE);
	geom2d = lwgeom_simplify(geom, 2, LW_FALSE);
	wkt_out = lwgeom_to_ewkt(geom2d);
	ASSERT_STRING_EQUAL("MULTILINESTRING((0 0,0 51,50 20,30 20,7 32))",wkt_out);
	lwgeom_free(geom);
	lwgeom_free(geom2d);
	lwfree(wkt_out);

	geom = lwgeom_from_wkt("POLYGON((0 0,1 1,1 3,0 4,-2 3,-1 1,0 0))", LW_PARSER_CHECK_NONE);
	geom2d = lwgeom_simplify(geom, 1, LW_FALSE);
	wkt_out = lwgeom_to_ewkt(geom2d);
	ASSERT_STRING_EQUAL("POLYGON((0 0,0 4,-2 3,0 0))", wkt_out);
	lwgeom_free(geom);
	lwgeom_free(geom2d);
	lwfree(wkt_out);
}

static void test_misc_startpoint(void)
{
	LWGEOM *geom;
	POINT4D p = {0};

	geom = lwgeom_from_wkt("POINT(1 2)", LW_PARSER_CHECK_NONE);
	CU_ASSERT(lwgeom_startpoint(geom, &p) == LW_SUCCESS);
	CU_ASSERT_EQUAL(p.x, 1);
	CU_ASSERT_EQUAL(p.y, 2);
	lwgeom_free(geom);

	geom = lwgeom_from_wkt("LINESTRING(10 20, 30 40)", LW_PARSER_CHECK_NONE);
	CU_ASSERT(lwgeom_startpoint(geom, &p) == LW_SUCCESS);
	CU_ASSERT_EQUAL(p.x, 10);
	CU_ASSERT_EQUAL(p.y, 20);
	lwgeom_free(geom);

	geom = lwgeom_from_wkt("POLYGON((1 2, 3 4, 5 6, 1 2))", LW_PARSER_CHECK_NONE);
	CU_ASSERT(lwgeom_startpoint(geom, &p) == LW_SUCCESS);
	CU_ASSERT_EQUAL(p.x, 1);
	CU_ASSERT_EQUAL(p.y, 2);
	lwgeom_free(geom);

	geom = lwgeom_from_wkt("GEOMETRYCOLLECTION(LINESTRING(100 200, 300 400), POINT(10 20))", LW_PARSER_CHECK_NONE);
	CU_ASSERT(lwgeom_startpoint(geom, &p) == LW_SUCCESS);
	CU_ASSERT_EQUAL(p.x, 100);
	CU_ASSERT_EQUAL(p.y, 200);
	lwgeom_free(geom);

	geom = lwgeom_from_wkt("MULTIPOINT(EMPTY, (50 60))", LW_PARSER_CHECK_NONE);
	CU_ASSERT(lwgeom_startpoint(geom, &p) == LW_SUCCESS);
	CU_ASSERT_EQUAL(p.x, 50);
	CU_ASSERT_EQUAL(p.y, 60);
	lwgeom_free(geom);

	geom = lwgeom_from_wkt("GEOMETRYCOLLECTION(POINT EMPTY, MULTICURVE((1 2, 3 4)))", LW_PARSER_CHECK_NONE);
	CU_ASSERT(lwgeom_startpoint(geom, &p) == LW_SUCCESS);
	CU_ASSERT_EQUAL(p.x, 1);
	CU_ASSERT_EQUAL(p.y, 2);
	lwgeom_free(geom);

	geom = lwgeom_from_wkt("GEOMETRYCOLLECTION(POINT EMPTY, MULTISURFACE(((0 0, 1 0, 0 1, 0 0))))",
			       LW_PARSER_CHECK_NONE);
	CU_ASSERT(lwgeom_startpoint(geom, &p) == LW_SUCCESS);
	CU_ASSERT_EQUAL(p.x, 0);
	CU_ASSERT_EQUAL(p.y, 0);
	lwgeom_free(geom);

	geom = lwgeom_from_wkt("MULTIPOINT(EMPTY, EMPTY)", LW_PARSER_CHECK_NONE);
	CU_ASSERT(lwgeom_startpoint(geom, &p) == LW_FAILURE);
	lwgeom_free(geom);
}

static void test_misc_count_vertices(void)
{
	LWGEOM *geom;
	int count;

	geom = lwgeom_from_wkt("GEOMETRYCOLLECTION(POINT(0 0),LINESTRING(0 0,1 1),POLYGON((0 0,0 1,1 0,0 0)),CIRCULARSTRING(0 0,0 1,1 1),CURVEPOLYGON(CIRCULARSTRING(0 0,0 1,1 1)))", LW_PARSER_CHECK_NONE);
	count = lwgeom_count_vertices(geom);
	CU_ASSERT_EQUAL(count,13);
	lwgeom_free(geom);

	geom = lwgeom_from_wkt("GEOMETRYCOLLECTION(CIRCULARSTRING(0 0,0 1,1 1),POINT(0 0),CURVEPOLYGON(CIRCULARSTRING(0 0,0 1,1 1,1 0,0 0)))", LW_PARSER_CHECK_NONE);
	count = lwgeom_count_vertices(geom);
	CU_ASSERT_EQUAL(count,9);
	lwgeom_free(geom);

	geom = lwgeom_from_wkt("CURVEPOLYGON((0 0,1 0,0 1,0 0),CIRCULARSTRING(0 0,1 0,1 1,1 0,0 0))", LW_PARSER_CHECK_NONE);
	count = lwgeom_count_vertices(geom);
	CU_ASSERT_EQUAL(count,9);
	lwgeom_free(geom);


	geom = lwgeom_from_wkt("POLYGON((0 0,1 0,0 1,0 0))", LW_PARSER_CHECK_NONE);
	count = lwgeom_count_vertices(geom);
	CU_ASSERT_EQUAL(count,4);
	lwgeom_free(geom);

	geom = lwgeom_from_wkt("CURVEPOLYGON((0 0,1 0,0 1,0 0),CIRCULARSTRING(0 0,1 0,1 1,1 0,0 0))", LW_PARSER_CHECK_NONE);
	count = lwgeom_count_vertices(geom);
	CU_ASSERT_EQUAL(count,9);
	lwgeom_free(geom);
}

static void test_misc_area(void)
{
	LWGEOM *geom;
	double area;

	geom = lwgeom_from_wkt("LINESTRING EMPTY", LW_PARSER_CHECK_ALL);
	area = lwgeom_area(geom);
	CU_ASSERT_DOUBLE_EQUAL(area, 0.0, 0.0001);
	lwgeom_free(geom);
}

static void test_misc_wkb(void)
{
	static char *wkb = "010A0000000200000001080000000700000000000000000000C00000000000000000000000000000F0BF000000000000F0BF00000000000000000000000000000000000000000000F03F000000000000F0BF000000000000004000000000000000000000000000000000000000000000004000000000000000C00000000000000000010200000005000000000000000000F0BF00000000000000000000000000000000000000000000E03F000000000000F03F00000000000000000000000000000000000000000000F03F000000000000F0BF0000000000000000";
	LWGEOM *geom = lwgeom_from_hexwkb(wkb, LW_PARSER_CHECK_ALL);
	char *str = lwgeom_to_wkt(geom, WKB_ISO, 8, 0);
	ASSERT_STRING_EQUAL(str, "CURVEPOLYGON(CIRCULARSTRING(-2 0,-1 -1,0 0,1 -1,2 0,0 2,-2 0),(-1 0,0 0.5,1 0,0 1,-1 0))");
	lwfree(str);
	lwgeom_free(geom);

}


static void test_grid(void)
{
	gridspec grid;
	static char *wkt = "MULTIPOLYGON(((0 0, 10 0, 10 10, 0 10, 0 0)))";
	LWGEOM *geom = lwgeom_from_wkt(wkt, LW_PARSER_CHECK_ALL);
	LWGEOM *geomgrid;
	char *str;

	grid.ipx = grid.ipy = 0;
	grid.xsize = grid.ysize = 20;

	geomgrid = lwgeom_grid(geom, &grid);
	str = lwgeom_to_ewkt(geomgrid);
	ASSERT_STRING_EQUAL(str, "MULTIPOLYGON EMPTY");
	lwfree(str);
	lwgeom_free(geom);
	lwgeom_free(geomgrid);
}

static void do_grid_test(const char *wkt_in, const char *wkt_out, double size)
{
	char *wkt_result, *wkt_norm;
	gridspec grid;
	LWGEOM *g = lwgeom_from_wkt(wkt_in, LW_PARSER_CHECK_ALL);
	LWGEOM *go = lwgeom_from_wkt(wkt_out, LW_PARSER_CHECK_ALL);
	wkt_norm = lwgeom_to_ewkt(go);
	memset(&grid, 0, sizeof(gridspec));
	grid.xsize = grid.ysize = grid.zsize = grid.msize = size;
	lwgeom_grid_in_place(g, &grid);
	wkt_result = lwgeom_to_ewkt(g);
    // printf("%s ==%ld==> %s == %s\n", wkt_in, lround(size), wkt_result, wkt_out);
	ASSERT_STRING_EQUAL(wkt_result, wkt_norm);
	lwfree(wkt_result);
	lwfree(wkt_norm);
	lwgeom_free(g);
	lwgeom_free(go);
}

static void test_grid_in_place(void)
{
	do_grid_test(
		"LINESTRING(0 0,1 1,1 1,1 1)",
		"LINESTRING(0 0,1 1)",
		0.001
	);
	do_grid_test(
		"POINT ZM (5.1423999999 5.1423999999 5.1423999999 5.1423999999)",
		"POINT(5.1424 5.1424 5.1424 5.1424)",
		0.0001
	);
	do_grid_test(
		"MULTIPOLYGON(((0 0,10 0,10 10,0 10,0 0)))",
		"MULTIPOLYGON EMPTY",
		20
	);
	do_grid_test(
		"MULTIPOLYGON(((0 0,10 0,10 10,0 10,0 0)))",
		"MULTIPOLYGON(((0 0,10 0,10 10, 0 10,0 0)))",
		1
	);
	do_grid_test(
		"LINESTRING(0 0,1 1, 2 2, 3 3, 4 4, 5 5)",
		"LINESTRING(0 0,2 2,4 4)",
		2
	);
	do_grid_test(
		"MULTIPOINT(0 0,1 1, 2 2, 3 3, 4 4, 5 5)",
		/* This preserves current behaviour, but is probably not right */
		"MULTIPOINT(0 0,0 0,2 2,4 4,4 4,4 4)",
		2
	);
	do_grid_test(
		"MULTIPOLYGON(((0 0,10 0,10 10,0 10,0 0),(4 4, 4 5, 5 5, 5 4, 4 4)))",
		"MULTIPOLYGON(((0 0,10 0,10 10, 0 10,0 0)))",
		2
	);
	do_grid_test(
		"MULTIPOLYGON(((0 0,10 0,10 10,0 10,0 0),(4 4, 4 5, 5 5, 5 4, 4 4)))",
		"MULTIPOLYGON EMPTY",
		20
	);
	do_grid_test(
		"POINT Z (5 5 5)",
		"POINT(0 0 0)",
		20
	);
}

static void test_clone(void)
{
	static char *wkt = "GEOMETRYCOLLECTION(MULTIPOLYGON(((0 0, 10 0, 10 10, 0 10, 0 0))),POINT(1 1),LINESTRING(2 3,4 5))";
	LWGEOM *geom1 = lwgeom_from_wkt(wkt, LW_PARSER_CHECK_ALL);
	LWGEOM *geom2;

	/* Free in "backwards" order */
	geom2 = lwgeom_clone(geom1);
	lwgeom_free(geom1);
	lwgeom_free(geom2);

	/* Free in "forwards" order */
	geom1 = lwgeom_from_wkt(wkt, LW_PARSER_CHECK_ALL);
	geom2 = lwgeom_clone(geom1);
	lwgeom_free(geom2);
	lwgeom_free(geom1);
}

static void
check_clone_append(const LWCOLLECTION *source)
{
	LWCOLLECTION *copies[] = {lwcollection_clone(source), lwcollection_clone_deep(source)};

	for (uint32_t i = 0; i < 2; i++)
	{
		LWCOLLECTION *copy = copies[i];
		LWGEOM *point = lwpoint_as_lwgeom(lwpoint_make2d(0, 3, 3));

		CU_ASSERT_EQUAL(copy->maxgeoms, source->ngeoms);
		CU_ASSERT_PTR_NOT_NULL(lwcollection_add_lwgeom(copy, point));
		CU_ASSERT_EQUAL(copy->ngeoms, source->ngeoms + 1);
		lwcollection_free(copy);
	}
}

static void
test_collection_clone_append(void)
{
	LWCOLLECTION *source = lwcollection_construct_empty(MULTIPOINTTYPE, 0, 0, 0);

	check_clone_append(source);
	for (uint32_t i = 0; i < 3; i++)
		lwcollection_add_lwgeom(source, lwpoint_as_lwgeom(lwpoint_make2d(0, i, i)));
	CU_ASSERT(source->maxgeoms > source->ngeoms);
	check_clone_append(source);
	lwcollection_free(source);
}

static LWGEOM *
lwmpoint_from_lwgeom_as_lwgeom(LWGEOM *geom)
{
	return lwmpoint_as_lwgeom(lwmpoint_from_lwgeom(geom));
}

static void test_lwmpoint_from_lwgeom(void)
{
	LWGEOM *(*to_points)(LWGEOM *) = lwmpoint_from_lwgeom_as_lwgeom;

	do_fn_test(to_points, "MULTIPOLYGON (EMPTY)", "MULTIPOINT EMPTY");
	do_fn_test(to_points, "POINT (30 10)", "MULTIPOINT ((30 10))");
	do_fn_test(to_points, "LINESTRING Z (30 10 4,10 30 5,40 40 6)", "MULTIPOINT Z (30 10 4,10 30 5, 40 40 6)");
	do_fn_test(to_points, "POLYGON((35 10,45 45,15 40,10 20,35 10),(20 30,35 35,30 20,20 30))", "MULTIPOINT(35 10,45 45,15 40,10 20,35 10,20 30,35 35,30 20,20 30)");
	do_fn_test(to_points, "MULTIPOINT M (10 40 1,40 30 2,20 20 3,30 10 4)", "MULTIPOINT M (10 40 1,40 30 2,20 20 3,30 10 4)");
	do_fn_test(to_points, "COMPOUNDCURVE(CIRCULARSTRING(0 0,2 0, 2 1, 2 3, 4 3),(4 3, 4 5, 1 4, 0 0))", "MULTIPOINT(0 0, 2 0, 2 1, 2 3, 4 3, 4 3, 4 5, 1 4, 0 0)");
	do_fn_test(to_points, "TIN(((80 130,50 160,80 70,80 130)),((50 160,10 190,10 70,50 160)))", "MULTIPOINT (80 130, 50 160, 80 70, 80 130, 50 160, 10 190, 10 70, 50 160)");
}

static void test_gbox_serialized_size(void)
{
	lwflags_t flags = lwflags(0, 0, 0);
	CU_ASSERT_EQUAL(gbox_serialized_size(flags),16);
	FLAGS_SET_BBOX(flags, 1);
	CU_ASSERT_EQUAL(gbox_serialized_size(flags),16);
	FLAGS_SET_Z(flags, 1);
	CU_ASSERT_EQUAL(gbox_serialized_size(flags),24);
	FLAGS_SET_M(flags, 1);
	CU_ASSERT_EQUAL(gbox_serialized_size(flags),32);
	FLAGS_SET_GEODETIC(flags, 1);
	CU_ASSERT_EQUAL(gbox_serialized_size(flags),24);
}

/* #6153 */
static void
test_ascii_bytes(void)
{
	CU_ASSERT_PTR_NOT_NULL_FATAL(setlocale(LC_CTYPE, "C"));
	for (uint32_t i = 0; i < 256; i++)
	{
		unsigned char byte = i;
		bool ascii = byte < 128;
		char ch;
		memcpy(&ch, &byte, sizeof(ch));
		CU_ASSERT_EQUAL(lw_ascii_isspace(ch), ascii && isspace(byte));
		CU_ASSERT_EQUAL(lw_ascii_isdigit(ch), ascii && isdigit(byte));
		CU_ASSERT_EQUAL(lw_ascii_tolower(ch), ascii ? tolower(byte) : byte);
		CU_ASSERT_EQUAL(lw_ascii_toupper(ch), ascii ? toupper(byte) : byte);
	}
}

static void test_optionlist(void)
{
	size_t sz;
	const char* value;
	// zero out all the pointers so our list ends up null-terminated
	char *olist[OPTION_LIST_SIZE];
	char input[128];
	memset(olist, 0, sizeof(olist));
	// input string needs to be writeable because we are inserting nulls
	strcpy(input, "key1=value1  key2=value2  ");
	option_list_parse(input, olist);

	value = option_list_search(olist, "key1");
	// printf("value: %s\n", value);
	ASSERT_STRING_EQUAL("value1", value);
	value = option_list_search(olist, "key2");
	ASSERT_STRING_EQUAL("value2", value);
	value = option_list_search(olist, "key3");
	CU_ASSERT_EQUAL(NULL, value);

	sz = option_list_length(olist);
	CU_ASSERT_EQUAL(4, sz);

	memset(olist, 0, sizeof(olist));
	strcpy(input, "  ");
	option_list_parse(input, olist);
	value = option_list_search(olist, "key1");
	CU_ASSERT_EQUAL(NULL, value);

	memset(olist, 0, sizeof(olist));
	strcpy(input, "  key3= ");
	option_list_parse(input, olist);
	sz = option_list_length(olist);
	CU_ASSERT_EQUAL(2, sz);

	strcpy(input, "  key1=value1  key2='value2 value3'  ");
	memset(olist, 0, sizeof(olist));
	option_list_gdal_parse(input, olist);
	sz = option_list_length(olist);
	CU_ASSERT_EQUAL(2, sz);
	ASSERT_STRING_EQUAL("key1=value1", olist[0]);
	ASSERT_STRING_EQUAL("key2='value2 value3'", olist[1]);

	memset(olist, 0, sizeof(olist));
	strcpy(input, "Ißİ列=VALUEßİ列");
	option_list_parse(input, olist);
	ASSERT_STRING_EQUAL("ißİ列", olist[0]);
	ASSERT_STRING_EQUAL("VALUEßİ列", olist[1]);
}


static void test_stringlist(void)
{
	stringlist_t s;
	stringlist_init(&s);

	CU_ASSERT_EQUAL(stringlist_length(&s), 0);
	stringlist_add_string_nosort(&s, "first string");
	stringlist_add_string_nosort(&s, "second string");
	stringlist_add_string_nosort(&s, "third string");
	CU_ASSERT_EQUAL(stringlist_length(&s), 3);
	ASSERT_STRING_EQUAL(stringlist_get(&s, 0), "first string");
	stringlist_add_string_nosort(&s, "an initial string");
	stringlist_sort(&s);
	ASSERT_STRING_EQUAL(stringlist_get(&s, 0), "an initial string");
	ASSERT_STRING_EQUAL(stringlist_find(&s, "third string"), "third string");
	CU_ASSERT_EQUAL(stringlist_find(&s, "nothing_matches"), NULL);
	stringlist_add_string_nosort(&s, "fourth string");
	stringlist_add_string_nosort(&s, "fifth string");
	stringlist_add_string_nosort(&s, "sixth string");
	stringlist_add_string_nosort(&s, "seventh string");
	stringlist_add_string_nosort(&s, "eighth string");
	stringlist_sort(&s);
	ASSERT_STRING_EQUAL(stringlist_find(&s, "fifth string"), "fifth string");
	stringlist_release(&s);
}

static void
test_bytebuffer_varlena(void)
{
	const size_t sizes[] = {BYTEBUFFER_STATICSIZE - 1, BYTEBUFFER_STATICSIZE, BYTEBUFFER_STATICSIZE + 1};

	for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++)
	{
		size_t n = sizes[i];
		bytebuffer_t bb;
		lwvarlena_t *v;

		bytebuffer_init_with_size(&bb, 16);
		CU_ASSERT_PTR_EQUAL(bb.buf_start, bb.buf_static);
		CU_ASSERT_EQUAL(bb.capacity, BYTEBUFFER_STATICSIZE);

		for (size_t j = 0; j < n; j++)
			bytebuffer_append_byte(&bb, (uint8_t)(j & 0xff));

		CU_ASSERT_TRUE(bb.success);
		CU_ASSERT_EQUAL(bytebuffer_getlength(&bb), n);
		if (n <= BYTEBUFFER_STATICSIZE)
		{
			CU_ASSERT_PTR_EQUAL(bb.buf_start, bb.buf_static);
			CU_ASSERT_EQUAL(bb.capacity, BYTEBUFFER_STATICSIZE);
		}
		else
		{
			CU_ASSERT_PTR_NOT_EQUAL(bb.buf_start, bb.buf_static);
			CU_ASSERT_TRUE(bb.capacity >= n);
		}

		v = bytebuffer_get_buffer_varlena(&bb);
		CU_ASSERT_PTR_NOT_NULL_FATAL(v);
		CU_ASSERT_EQUAL(LWSIZE_GET(v->size) - LWVARHDRSZ, n);
		for (size_t j = 0; j < n; j++)
		{
			if ((uint8_t)v->data[j] != (uint8_t)(j & 0xff))
			{
				CU_FAIL("bytebuffer varlena content mismatch");
				break;
			}
		}

		lwfree(v);
		bytebuffer_destroy_buffer(&bb);
		if (n > BYTEBUFFER_STATICSIZE)
			CU_ASSERT_PTR_NULL(bb.buf_start);
	}

	/* Verify exact ZigZag + LEB128 varint encoding (-12345 -> zigzag 24689 -> 0xf1 0xc0 0x01). */
	{
		static const uint8_t expected_varint[] = {0xf1, 0xc0, 0x01};
		bytebuffer_t bb;
		lwvarlena_t *v;

		bytebuffer_init_with_size(&bb, 16);
		bytebuffer_append_varint(&bb, (int64_t)-12345);
		CU_ASSERT_TRUE(bb.success);
		CU_ASSERT_EQUAL(bytebuffer_getlength(&bb), sizeof(expected_varint));
		v = bytebuffer_get_buffer_varlena(&bb);
		CU_ASSERT_PTR_NOT_NULL_FATAL(v);
		CU_ASSERT_EQUAL(LWSIZE_GET(v->size) - LWVARHDRSZ, sizeof(expected_varint));
		CU_ASSERT_EQUAL(memcmp(v->data, expected_varint, sizeof(expected_varint)), 0);
		lwfree(v);
		bytebuffer_destroy_buffer(&bb);
	}
}

/*
** Used by the test harness to register the tests in this file.
*/
void misc_suite_setup(void);
void misc_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("miscellaneous", NULL, NULL);
	PG_ADD_TEST(suite, test_misc_error_prefix);
	PG_ADD_TEST(suite, test_misc_simplify);
	PG_ADD_TEST(suite, test_misc_startpoint);
	PG_ADD_TEST(suite, test_misc_count_vertices);
	PG_ADD_TEST(suite, test_misc_area);
	PG_ADD_TEST(suite, test_misc_wkb);
	PG_ADD_TEST(suite, test_grid);
	PG_ADD_TEST(suite, test_grid_in_place);
	PG_ADD_TEST(suite, test_clone);
	PG_ADD_TEST(suite, test_collection_clone_append);
	PG_ADD_TEST(suite, test_lwmpoint_from_lwgeom);
	PG_ADD_TEST(suite, test_gbox_serialized_size);
	PG_ADD_TEST(suite, test_ascii_bytes);
	PG_ADD_TEST(suite, test_optionlist);
	PG_ADD_TEST(suite, test_stringlist);
	PG_ADD_TEST(suite, test_bytebuffer_varlena);
}

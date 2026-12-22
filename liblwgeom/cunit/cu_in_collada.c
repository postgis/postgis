/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 *
 * This is free software; you can redistribute it and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#include <limits.h>
#include <setjmp.h>
#include <string.h>
#include "CUnit/Basic.h"
#include "liblwgeom_internal.h"
#include "cu_tester.h"

#ifdef HAVE_LIBXML2

typedef struct {
	void (*release)(void *);
	void *arg;
	jmp_buf env;
} ColladaUnwindHost;

static ColladaUnwindHost *collada_unwind_host;
extern lwallocator lwalloc_var;
static lwallocator collada_saved_alloc;

static void
collada_set_cleanup(void *userdata, void (*release)(void *), void *arg)
{
	ColladaUnwindHost *host = (ColladaUnwindHost *)userdata;
	host->release = release;
	host->arg = arg;
}

static void *
collada_abort_alloc(size_t size)
{
	if (collada_unwind_host && collada_unwind_host->release)
		longjmp(collada_unwind_host->env, 1);
	return collada_saved_alloc(size);
}

static void
collada_clobber_stack(void)
{
	volatile unsigned char junk[512];
	for (size_t i = 0; i < sizeof(junk); i++)
		junk[i] = 0xa5;
}

static void
test_collada_unwind_cleanup(void)
{
	const char xml[] =
	    "<COLLADA xmlns=\"http://www.collada.org/2005/11/COLLADASchema\" version=\"1.4.1\">"
	    "<library_geometries><geometry id=\"g\"><mesh>"
	    "<source id=\"s\"><float_array id=\"a\" count=\"3\">1 2 3</float_array>"
	    "<technique_common><accessor source=\"#a\" count=\"1\" stride=\"3\">"
	    "<param name=\"X\" type=\"float\"/><param name=\"Y\" type=\"float\"/><param name=\"Z\" type=\"float\"/>"
	    "</accessor></technique_common></source>"
	    "<vertices id=\"v\"><input semantic=\"POSITION\" source=\"#s\"/></vertices>"
	    "</mesh></geometry></library_geometries></COLLADA>";
	ColladaUnwindHost host = {0};

	collada_saved_alloc = lwalloc_var;
	collada_unwind_host = &host;
	lwgeom_set_handlers(collada_abort_alloc, NULL, NULL, NULL, NULL);

	if (setjmp(host.env) == 0)
	{
		(void)lwgeom_from_collada_internal(xml, strlen(xml), 0, NULL, collada_set_cleanup, &host);
		lwgeom_set_handlers(collada_saved_alloc, NULL, NULL, NULL, NULL);
		collada_unwind_host = NULL;
		CU_FAIL("expected unwind during COLLADA parse");
		return;
	}

	lwgeom_set_handlers(collada_saved_alloc, NULL, NULL, NULL, NULL);
	collada_unwind_host = NULL;
	collada_clobber_stack();
	CU_ASSERT_PTR_NOT_NULL_FATAL(host.release);
	CU_ASSERT_PTR_NOT_NULL_FATAL(host.arg);
	host.release(host.arg);
	lwfree(host.arg);
}

static void
assert_collada_in(const char *xml, int32_t srid, const char *expected)
{
	LWGEOM *geom = lwgeom_from_collada(xml, strlen(xml), srid);
	if (!geom)
		fprintf(stderr, "\nassert_collada_in failed: %s\n", cu_error_msg);
	CU_ASSERT_PTR_NOT_NULL_FATAL(geom);
	char *ewkt = lwgeom_to_wkt(geom, WKT_EXTENDED, 15, NULL);
	ASSERT_STRING_EQUAL(ewkt, expected);
	lwfree(ewkt);
	lwgeom_free(geom);
}

static void
assert_collada_roundtrip(const char *wkt, int32_t srid, const char *expected)
{
	LWGEOM *orig = lwgeom_from_wkt(wkt, LW_PARSER_CHECK_NONE);
	CU_ASSERT_PTR_NOT_NULL_FATAL(orig);
	lwvarlena_t *doc = lwgeom_to_collada(orig, 15);
	CU_ASSERT_PTR_NOT_NULL_FATAL(doc);

	LWGEOM *rt = lwgeom_from_collada(doc->data, LWSIZE_GET(doc->size) - LWVARHDRSZ, srid);
	if (!rt)
		fprintf(stderr, "\nassert_collada_roundtrip failed for %s: %s\n", wkt, cu_error_msg);
	CU_ASSERT_PTR_NOT_NULL_FATAL(rt);
	char *ewkt = lwgeom_to_wkt(rt, WKT_EXTENDED, 15, NULL);
	ASSERT_STRING_EQUAL(ewkt, expected);

	lwfree(ewkt);
	lwgeom_free(rt);
	lwfree(doc);
	lwgeom_free(orig);
}

static void
test_collada_roundtrips(void)
{
	assert_collada_roundtrip("POINT Z (1 2 3)", 4326, "SRID=4326;POINT(1 2 3)");
	assert_collada_roundtrip("MULTIPOINT((1 2),(3 4))", 0, "MULTIPOINT(1 2 0,3 4 0)");
	assert_collada_roundtrip("LINESTRING Z (0 0 1,1 2 3,4 5 6)", 0, "LINESTRING(0 0 1,1 2 3,4 5 6)");
	assert_collada_roundtrip(
	    "MULTILINESTRING Z ((0 0 0,1 1 1),(2 2 2,3 3 3))",
	    0,
	    "MULTILINESTRING((0 0 0,1 1 1),(2 2 2,3 3 3))");
	assert_collada_roundtrip(
	    "POLYGON Z ((0 0 1,4 0 1,4 3 1,0 3 1,0 0 1))",
	    3857,
	    "SRID=3857;POLYGON((0 0 1,4 0 1,4 3 1,0 3 1,0 0 1))");
	assert_collada_roundtrip(
	    "TIN Z (((0 0 0,1 0 0,0 1 0,0 0 0)),((1 0 0,1 1 0,0 1 0,1 0 0)))",
	    0,
	    "TIN Z (((0 0 0,1 0 0,0 1 0,0 0 0)),((1 0 0,1 1 0,0 1 0,1 0 0)))");
	assert_collada_roundtrip(
	    "POLYHEDRALSURFACE Z (((0 0 0,0 0 1,0 1 1,0 1 0,0 0 0)),"
	    "((0 0 0,0 1 0,1 1 0,1 0 0,0 0 0)),"
	    "((0 0 0,1 0 0,1 0 1,0 0 1,0 0 0)),"
	    "((1 1 0,1 1 1,1 0 1,1 0 0,1 1 0)),"
	    "((0 1 0,0 1 1,1 1 1,1 1 0,0 1 0)),"
	    "((0 0 1,1 0 1,1 1 1,0 1 1,0 0 1)))",
	    0,
	    "POLYHEDRALSURFACE(((0 0 0,0 0 1,0 1 1,0 1 0,0 0 0)),"
	    "((0 0 0,0 1 0,1 1 0,1 0 0,0 0 0)),"
	    "((0 0 0,1 0 0,1 0 1,0 0 1,0 0 0)),"
	    "((1 1 0,1 1 1,1 0 1,1 0 0,1 1 0)),"
	    "((0 1 0,0 1 1,1 1 1,1 1 0,0 1 0)),"
	    "((0 0 1,1 0 1,1 1 1,0 1 1,0 0 1)))");
	assert_collada_roundtrip(
	    "GEOMETRYCOLLECTION Z (POINT Z (1 2 3),LINESTRING Z (0 0 0,1 1 1))",
	    0,
	    "GEOMETRYCOLLECTION(POINT(1 2 3),LINESTRING(0 0 0,1 1 1))");
	assert_collada_roundtrip("POINT EMPTY", 0, "GEOMETRYCOLLECTION EMPTY");
}

static void
test_collada_in_variants(void)
{
	/* COLLADA 1.5.0 namespace, accessor stride/offset, reordered params, multi-input triangles. */
	assert_collada_in(
	    "<COLLADA xmlns=\"http://www.collada.org/2008/03/COLLADASchema\" version=\"1.5.0\">"
	    "<library_geometries><geometry id=\"g\"><mesh>"
	    "<source id=\"pos\"><float_array id=\"arr\" count=\"13\">999 0 0 0 0 1 0 1 0 0 1 1 0</float_array>"
	    "<technique_common><accessor source=\"#arr\" count=\"3\" offset=\"1\" stride=\"4\">"
	    "<param name=\"Z\" type=\"float\"/><param name=\"Y\" type=\"float\"/><param name=\"X\" type=\"float\"/><param type=\"float\"/>"
	    "</accessor></technique_common></source>"
	    "<vertices id=\"v\"><input semantic=\"POSITION\" source=\"#pos\"/></vertices>"
	    "<triangles count=\"1\">"
	    "<input semantic=\"NORMAL\" source=\"#pos\" offset=\"0\"/>"
	    "<input semantic=\"VERTEX\" source=\"#v\" offset=\"1\"/>"
	    "<p>7 0 8 1 9 2</p>"
	    "</triangles></mesh></geometry></library_geometries></COLLADA>",
	    0,
	    "TIN Z (((0 0 0,1 0 1,1 1 0,0 0 0)))");

	/* <polygons> with <ph> outer + hole ring and 2D stride=2. */
	assert_collada_in(
	    "<COLLADA>"
	    "<library_geometries><geometry id=\"g\"><mesh>"
	    "<source id=\"pos\"><float_array id=\"arr\" count=\"16\">"
	    "0 0 10 0 10 10 0 10 2 2 8 2 8 8 2 8"
	    "</float_array><technique_common><accessor source=\"#arr\" count=\"8\" stride=\"2\">"
	    "<param name=\"X\" type=\"float\"/><param name=\"Y\" type=\"float\"/>"
	    "</accessor></technique_common></source>"
	    "<vertices id=\"v\"><input semantic=\"POSITION\" source=\"#pos\"/></vertices>"
	    "<polygons count=\"1\"><input semantic=\"VERTEX\" source=\"#v\" offset=\"0\"/>"
	    "<ph><p>0 1 2 3</p><h>4 5 6 7</h></ph></polygons>"
	    "</mesh></geometry></library_geometries></COLLADA>",
	    0,
	    "POLYGON((0 0,10 0,10 10,0 10,0 0),(2 2,8 2,8 8,2 8,2 2))");

	/* <linestrips>, <trifans>, <tristrips>, and node <translate>+<scale>. */
	assert_collada_in(
	    "<COLLADA version=\"1.4.1\">"
	    "<library_geometries><geometry id=\"g\"><mesh>"
	    "<source id=\"pos\"><float_array id=\"arr\" count=\"12\">0 0 0 1 0 0 0 1 0 1 1 0</float_array>"
	    "<technique_common><accessor source=\"#arr\" count=\"4\" stride=\"3\"/></technique_common></source>"
	    "<vertices id=\"v\"><input semantic=\"POSITION\" source=\"#pos\"/></vertices>"
	    "<tristrips count=\"1\"><input semantic=\"VERTEX\" source=\"#v\" offset=\"0\"/><p>0 1 2 3</p></tristrips>"
	    "</mesh></geometry></library_geometries>"
	    "<library_visual_scenes><visual_scene id=\"s\">"
	    "<node id=\"n\"><translate>10 20 30</translate><scale>2 2 2</scale>"
	    "<instance_geometry url=\"#g\"/></node>"
	    "</visual_scene></library_visual_scenes>"
	    "<scene><instance_visual_scene url=\"#s\"/></scene></COLLADA>",
	    0,
	    "TIN Z (((10 20 30,12 20 30,10 22 30,10 20 30)),((10 22 30,12 20 30,12 22 30,10 22 30)))");

	assert_collada_in(
	    "<COLLADA>"
	    "<library_geometries><geometry id=\"g\"><mesh>"
	    "<source id=\"pos\"><float_array id=\"arr\" count=\"9\">0 0 0 1 1 1 2 0 0</float_array>"
	    "<technique_common><accessor source=\"#arr\" count=\"3\" stride=\"3\"/></technique_common></source>"
	    "<vertices id=\"v\"><input semantic=\"POSITION\" source=\"#pos\"/></vertices>"
	    "<linestrips count=\"1\"><input semantic=\"VERTEX\" source=\"#v\" offset=\"0\"/><p>0 1 2</p></linestrips>"
	    "</mesh></geometry></library_geometries></COLLADA>",
	    0,
	    "LINESTRING(0 0 0,1 1 1,2 0 0)");
}

static void
test_collada_in_errors(void)
{
	static const char *const errs[] = {
	    "",
	    "<X3D/>",
	    "<!DOCTYPE COLLADA [<!ENTITY x \"1\">]><COLLADA/>",
	    "<COLLADA xmlns=\"urn:unrelated\"/>",
	    "<COLLADA version=\"2.0\"/>",
	    "<COLLADA><library_geometries><geometry id=\"g\"><mesh/></geometry></library_geometries></COLLADA>",
	    /* OOB vertex index p=3 when accessor count=3 */
	    "<COLLADA><library_geometries><geometry id=\"g\"><mesh>"
	    "<source id=\"s\"><float_array id=\"a\" count=\"9\">0 0 0 1 0 0 0 1 0</float_array>"
	    "<technique_common><accessor source=\"#a\" count=\"3\" stride=\"3\"/></technique_common></source>"
	    "<vertices id=\"v\"><input semantic=\"POSITION\" source=\"#s\"/></vertices>"
	    "<triangles count=\"1\"><input semantic=\"VERTEX\" source=\"#v\" offset=\"0\"/><p>0 1 3</p></triangles>"
	    "</mesh></geometry></library_geometries></COLLADA>",
	    /* Negative index */
	    "<COLLADA><library_geometries><geometry id=\"g\"><mesh>"
	    "<source id=\"s\"><float_array id=\"a\" count=\"9\">0 0 0 1 0 0 0 1 0</float_array>"
	    "<technique_common><accessor source=\"#a\" count=\"3\" stride=\"3\"/></technique_common></source>"
	    "<vertices id=\"v\"><input semantic=\"POSITION\" source=\"#s\"/></vertices>"
	    "<triangles count=\"1\"><input semantic=\"VERTEX\" source=\"#v\" offset=\"0\"/><p>0 1 -1</p></triangles>"
	    "</mesh></geometry></library_geometries></COLLADA>",
	    /* Non-finite float */
	    "<COLLADA><library_geometries><geometry id=\"g\"><mesh>"
	    "<source id=\"s\"><float_array id=\"a\" count=\"3\">NaN 0 0</float_array>"
	    "<technique_common><accessor source=\"#a\" count=\"1\" stride=\"3\"/></technique_common></source>"
	    "<vertices id=\"v\"><input semantic=\"POSITION\" source=\"#s\"/></vertices>"
	    "</mesh></geometry></library_geometries></COLLADA>",
	    /* Accessor exceeds float_array bounds */
	    "<COLLADA><library_geometries><geometry id=\"g\"><mesh>"
	    "<source id=\"s\"><float_array id=\"a\" count=\"3\">0 0 0</float_array>"
	    "<technique_common><accessor source=\"#a\" count=\"2\" stride=\"3\"/></technique_common></source>"
	    "<vertices id=\"v\"><input semantic=\"POSITION\" source=\"#s\"/></vertices>"
	    "</mesh></geometry></library_geometries></COLLADA>",
	    /* Polylist vcount < 3 */
	    "<COLLADA><library_geometries><geometry id=\"g\"><mesh>"
	    "<source id=\"s\"><float_array id=\"a\" count=\"9\">0 0 0 1 0 0 0 1 0</float_array>"
	    "<technique_common><accessor source=\"#a\" count=\"3\" stride=\"3\"/></technique_common></source>"
	    "<vertices id=\"v\"><input semantic=\"POSITION\" source=\"#s\"/></vertices>"
	    "<polylist count=\"1\"><input semantic=\"VERTEX\" source=\"#v\" offset=\"0\"/><vcount>2</vcount><p>0 1</p></polylist>"
	    "</mesh></geometry></library_geometries></COLLADA>",
	    /* External reference URI */
	    "<COLLADA><library_visual_scenes><visual_scene id=\"s\">"
	    "<node><instance_geometry url=\"other.dae#g\"/></node>"
	    "</visual_scene></library_visual_scenes>"
	    "<scene><instance_visual_scene url=\"#s\"/></scene></COLLADA>",
	    /* Cyclic instance_node */
	    "<COLLADA><library_visual_scenes><visual_scene id=\"s\">"
	    "<node id=\"n0\"><instance_node url=\"#n0\"/></node>"
	    "</visual_scene></library_visual_scenes>"
	    "<scene><instance_visual_scene url=\"#s\"/></scene></COLLADA>",
	};

	for (size_t i = 0; i < sizeof(errs) / sizeof(errs[0]) + 2; i++)
	{
		const char *s = i == 0 ? NULL : (i == 1 ? "<COLLADA/>" : errs[i - 2]);
		size_t sz = 0;
		if (i == 1)
			sz = (size_t)INT_MAX + 1;
		else if (s)
			sz = strlen(s);
		cu_error_msg_reset();
		CU_ASSERT_PTR_NULL(lwgeom_from_collada(s, sz, 0));
		CU_ASSERT_TRUE(strncmp(cu_error_msg, "lw_collada_fail: invalid COLLADA document:", 42) == 0);
	}
	cu_error_msg_reset();
}

#else

static void
test_collada_roundtrips(void)
{
	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(lwgeom_from_collada("<COLLADA/>", strlen("<COLLADA/>"), 0));
	ASSERT_STRING_EQUAL(cu_error_msg, "COLLADA input requires libxml2");
	cu_error_msg_reset();
}

#endif /* HAVE_LIBXML2 */

void in_collada_suite_setup(void);
void
in_collada_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("collada_input", NULL, NULL);
	PG_ADD_TEST(suite, test_collada_roundtrips);
#ifdef HAVE_LIBXML2
	PG_ADD_TEST(suite, test_collada_in_variants);
	PG_ADD_TEST(suite, test_collada_in_errors);
	PG_ADD_TEST(suite, test_collada_unwind_cleanup);
#endif
}

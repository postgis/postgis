/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#include "CUnit/Basic.h"
#include "liblwgeom_internal.h"
#include "cu_tester.h"

#ifdef HAVE_LIBXML2
static void
assert_kml(const char *kml, size_t size, const char *expected)
{
	LWGEOM *geom = lwgeom_from_kml(kml, size);
	CU_ASSERT_PTR_NOT_NULL_FATAL(geom);
	char *ewkt = lwgeom_to_wkt(geom, WKT_EXTENDED, 15, NULL);
	ASSERT_STRING_EQUAL(ewkt, expected);
	lwfree(ewkt);
	lwgeom_free(geom);
}

static void
test_kml_point(void)
{
	const char kml[] =
	    "<k:Point xmlns:k=\"http://www.opengis.net/kml/2.2\">"
	    "<k:coordinates>1,2,3</k:coordinates></k:Point>trailing bytes";
	assert_kml(kml, sizeof(kml) - sizeof("trailing bytes"), "SRID=4326;POINT(1 2 3)");
}

static void
test_kml_collection(void)
{
	const char kml[] =
	    "<MultiGeometry><Point><coordinates>1,2,3</coordinates></Point>"
	    "<Point><coordinates>4,5</coordinates></Point></MultiGeometry>";
	assert_kml(kml, strlen(kml), "SRID=4326;MULTIPOINT(1 2,4 5)");
}

static void
test_kml_collection_children(void)
{
	const char empty_child[] =
	    "<MultiGeometry><Point><coordinates>1,2</coordinates></Point>"
	    "<Point/><Point><coordinates>3,4</coordinates></Point></MultiGeometry>";
	const char malformed_child[] =
	    "<MultiGeometry><Point><coordinates>1,2</coordinates></Point>"
	    "<Point><coordinates>3</coordinates></Point>"
	    "<Point><coordinates>5,6</coordinates></Point></MultiGeometry>";
	const char unsupported_child[] =
	    "<MultiGeometry><Point><coordinates>1,2</coordinates></Point>"
	    "<Model/><Point><coordinates>3,4</coordinates></Point></MultiGeometry>";

	assert_kml(empty_child, strlen(empty_child), "SRID=4326;POINT(1 2)");
	assert_kml(unsupported_child, strlen(unsupported_child), "SRID=4326;MULTIPOINT(1 2,3 4)");
	cu_error_msg_reset();
	LWGEOM *geom = lwgeom_from_kml(malformed_child, strlen(malformed_child));
	CU_ASSERT_PTR_NULL(geom);
	ASSERT_STRING_EQUAL(cu_error_msg, "lwgeom_from_kml: invalid KML representation");
	lwgeom_free(geom);
	cu_error_msg_reset();
}

static void
test_kml_polygon(void)
{
	const char kml[] =
	    "<Polygon><innerBoundaryIs><LinearRing><coordinates>1,1 2,1 2,2 1,1</coordinates>"
	    "</LinearRing></innerBoundaryIs><outerBoundaryIs><LinearRing>"
	    "<coordinates>0,0 5,0 5,5 0,5</coordinates></LinearRing></outerBoundaryIs></Polygon>";
	const char kml_3d[] =
	    "<Polygon><outerBoundaryIs><LinearRing>"
	    "<coordinates>0,0,1 5,0,1 5,5,1 0,0,2</coordinates></LinearRing></outerBoundaryIs></Polygon>";
	assert_kml(kml, strlen(kml), "SRID=4326;POLYGON((0 0,5 0,5 5,0 5,0 0),(1 1,2 1,2 2,1 1))");
	assert_kml(kml_3d, strlen(kml_3d), "SRID=4326;POLYGON((0 0 1,5 0 1,5 5 1,0 0 2,0 0 1))");
}

static void
test_kml_error(void)
{
	const char mixed[] = "<LineString><coordinates>1,2 3,4,5</coordinates></LineString>";
	const char bad_hole[] =
	    "<Polygon><outerBoundaryIs><LinearRing>"
	    "<coordinates>0,0 5,0 5,5 0,0</coordinates></LinearRing></outerBoundaryIs>"
	    "<innerBoundaryIs><LinearRing><coordinates>1,1 2,1 1,1</coordinates>"
	    "</LinearRing></innerBoundaryIs></Polygon>";
	const char bad_ns[] = "<x:Point xmlns:x=\"urn:example\"><x:coordinates>1,2</x:coordinates></x:Point>";

	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(lwgeom_from_kml(mixed, strlen(mixed)));
	ASSERT_STRING_EQUAL(cu_error_msg, "lwgeom_from_kml: invalid KML representation: mixed coordinates dimension");
	cu_error_msg_reset();

	LWGEOM *geom = lwgeom_from_kml(bad_hole, strlen(bad_hole));
	CU_ASSERT_PTR_NULL(geom);
	ASSERT_STRING_EQUAL(cu_error_msg, "lwgeom_from_kml: invalid KML representation");
	lwgeom_free(geom);
	cu_error_msg_reset();

	CU_ASSERT_PTR_NULL(lwgeom_from_kml(bad_ns, strlen(bad_ns)));
	ASSERT_STRING_EQUAL(cu_error_msg, "lwgeom_from_kml: invalid KML representation");
	cu_error_msg_reset();
}
#else
static void
test_kml_without_libxml(void)
{
	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(lwgeom_from_kml("<Point/>", strlen("<Point/>")));
	ASSERT_STRING_EQUAL(cu_error_msg, "KML input requires libxml2");
	cu_error_msg_reset();
}
#endif

void in_kml_suite_setup(void);
void
in_kml_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("kml_input", NULL, NULL);
#ifdef HAVE_LIBXML2
	PG_ADD_TEST(suite, test_kml_point);
	PG_ADD_TEST(suite, test_kml_collection);
	PG_ADD_TEST(suite, test_kml_collection_children);
	PG_ADD_TEST(suite, test_kml_polygon);
	PG_ADD_TEST(suite, test_kml_error);
#else
	PG_ADD_TEST(suite, test_kml_without_libxml);
#endif
}

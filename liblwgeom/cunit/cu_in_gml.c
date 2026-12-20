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
#include <string.h>
#include "CUnit/Basic.h"
#include "liblwgeom_internal.h"
#include "cu_tester.h"

#ifdef HAVE_LIBXML2

typedef struct {
	const char *gml;
	const char *expected;
} gml_case;

static void
assert_gml(const char *gml, size_t size, const char *expected)
{
	LWGEOM *geom = lwgeom_from_gml(gml, size);
	CU_ASSERT_PTR_NOT_NULL_FATAL(geom);
	char *ewkt = lwgeom_to_wkt(geom, WKT_EXTENDED, 15, NULL);
	ASSERT_STRING_EQUAL(ewkt, expected);
	lwfree(ewkt);
	lwgeom_free(geom);
}

static void
assert_gml_fail(const char *gml, size_t size, const char *expected_err)
{
	cu_error_msg_reset();
	LWGEOM *geom = lwgeom_from_gml(gml, size);
	CU_ASSERT_PTR_NULL(geom);
	ASSERT_STRING_EQUAL(cu_error_msg, expected_err);
	lwgeom_free(geom);
	cu_error_msg_reset();
}

static void
test_gml_parsing(void)
{
	static const gml_case valid_cases[] = {
	    {"<Point xmlns=\"http://www.opengis.net/gml\"><coordinates>1,2,3</coordinates></Point>", "POINT(1 2 3)"},
	    {"<gml:Point xmlns:gml=\"http://www.opengis.net/gml\"><gml:coordinates>1,2</gml:coordinates></gml:Point>",
	     "POINT(1 2)"},
	    {"<gml:LineString><gml:coordinates cs=\".\" ts=\";\" decimal=\",\">1,1.2,2;3,3.4,4</gml:coordinates></gml:LineString>",
	     "LINESTRING(1.1 2.2,3.3 4.4)"},
	    {"<gml:LineString><gml:coord><gml:X>1</gml:X><gml:Y>2</gml:Y><gml:Z>3</gml:Z></gml:coord><gml:coord><gml:X>4</gml:X><gml:Y>5</gml:Y></gml:coord></gml:LineString>",
	     "LINESTRING(1 2,4 5)"},
	    {"<gml:LineString><gml:pos srsDimension=\"3\">1 2 3</gml:pos><gml:pointProperty><gml:Point><gml:pos>4 5</gml:pos></gml:Point></gml:pointProperty><gml:pointRep><gml:Point><gml:pos>6 7</gml:pos></gml:Point></gml:pointRep></gml:LineString>",
	     "LINESTRING(1 2,4 5,6 7)"},
	    {"<gml:LineString><gml:posList srsDimension=\"3\">1 2 3 4 5 6</gml:posList></gml:LineString>",
	     "LINESTRING(1 2 3,4 5 6)"},
	    {"<gml:Point/>", "POINT EMPTY"},
	    {"<gml:LineString/>", "LINESTRING EMPTY"},
	    {"<gml:Polygon/>", "POLYGON EMPTY"},
	    {"<gml:Triangle/>", "TRIANGLE EMPTY"},
	    {"<gml:MultiPoint/>", "MULTIPOINT EMPTY"},
	    {"<gml:MultiLineString/>", "MULTILINESTRING EMPTY"},
	    {"<gml:MultiCurve/>", "MULTILINESTRING EMPTY"},
	    {"<gml:MultiPolygon/>", "MULTIPOLYGON EMPTY"},
	    {"<gml:MultiSurface/>", "MULTIPOLYGON EMPTY"},
	    {"<gml:PolyhedralSurface/>", "POLYHEDRALSURFACE EMPTY"},
	    {"<gml:Tin/>", "TIN Z EMPTY"},
	    {"<gml:MultiGeometry/>", "GEOMETRYCOLLECTION EMPTY"},
	    {"<gml:Curve><gml:segments><gml:LineStringSegment><gml:posList>0 0 1 0</gml:posList></gml:LineStringSegment><gml:LineStringSegment><gml:posList>1 0 2 1</gml:posList></gml:LineStringSegment></gml:segments></gml:Curve>",
	     "LINESTRING(0 0,1 0,2 1)"},
	    {"<gml:Curve><gml:segments><gml:LineStringSegment><gml:posList srsDimension=\"3\">0 0 0 1 0 99</gml:posList></gml:LineStringSegment><gml:ArcString><gml:posList srsDimension=\"3\">1 0 99 2 1 99 3 0 99</gml:posList></gml:ArcString></gml:segments></gml:Curve>",
	     "COMPOUNDCURVE((0 0 0,1 0 99),CIRCULARSTRING(1 0 99,2 1 99,3 0 99))"},
	    {"<gml:LinearRing><gml:posList>0 0 1 0 1 1 0 0</gml:posList></gml:LinearRing>",
	     "POLYGON((0 0,1 0,1 1,0 0))"},
	    {"<gml:Polygon><gml:outerBoundaryIs><gml:LinearRing><gml:coordinates>0,0 10,0 10,10 0,10 0,0</gml:coordinates></gml:LinearRing></gml:outerBoundaryIs><gml:innerBoundaryIs><gml:LinearRing><gml:coordinates>2,2 4,2 4,4 2,4 2,2</gml:coordinates></gml:LinearRing></gml:innerBoundaryIs></gml:Polygon>",
	     "POLYGON((0 0,10 0,10 10,0 10,0 0),(2 2,4 2,4 4,2 4,2 2))"},
	    {"<gml:CurvePolygon xmlns:gml=\"http://www.opengis.net/gml/3.2\"><gml:exterior><gml:Ring><gml:curveMember><gml:LineString><gml:posList>0 0 4 0</gml:posList></gml:LineString></gml:curveMember><gml:curveMember><gml:Curve><gml:segments><gml:ArcString><gml:posList>4 0 2 2 0 0</gml:posList></gml:ArcString></gml:segments></gml:Curve></gml:curveMember></gml:Ring></gml:exterior></gml:CurvePolygon>",
	     "CURVEPOLYGON(COMPOUNDCURVE((0 0,4 0),CIRCULARSTRING(4 0,2 2,0 0)))"},
	    {"<gml:Triangle><gml:exterior><gml:LinearRing><gml:posList>0 0 1 0 0 1 0 0</gml:posList></gml:LinearRing></gml:exterior></gml:Triangle>",
	     "TRIANGLE((0 0,1 0,0 1,0 0))"},
	    {"<gml:Surface><gml:patches><gml:PolygonPatch><gml:exterior><gml:LinearRing><gml:posList>0 0 2 0 2 2 0 2 0 0</gml:posList></gml:LinearRing></gml:exterior></gml:PolygonPatch></gml:patches></gml:Surface>",
	     "POLYGON((0 0,2 0,2 2,0 2,0 0))"},
	    {"<gml:PolyhedralSurface><gml:polygonPatches><gml:PolygonPatch><gml:exterior><gml:LinearRing><gml:posList>0 0 1 0 1 1 0 0</gml:posList></gml:LinearRing></gml:exterior></gml:PolygonPatch></gml:polygonPatches></gml:PolyhedralSurface>",
	     "POLYHEDRALSURFACE(((0 0,1 0,1 1,0 0)))"},
	    {"<gml:TriangulatedSurface><gml:trianglePatches><gml:Triangle><gml:exterior><gml:LinearRing><gml:posList>0 0 1 0 0 1 0 0</gml:posList></gml:LinearRing></gml:exterior></gml:Triangle></gml:trianglePatches></gml:TriangulatedSurface>",
	     "TIN(((0 0,1 0,0 1,0 0)))"},
	    {"<gml:MultiPoint><gml:pointMembers><gml:Point><gml:pos>1 2</gml:pos></gml:Point><gml:Point><gml:pos>3 4</gml:pos></gml:Point></gml:pointMembers></gml:MultiPoint>",
	     "MULTIPOINT(1 2,3 4)"},
	    {"<gml:MultiCurve><gml:curveMembers><gml:Curve><gml:segments><gml:ArcString><gml:posList>0 0 1 1 2 0</gml:posList></gml:ArcString></gml:segments></gml:Curve></gml:curveMembers></gml:MultiCurve>",
	     "MULTICURVE(CIRCULARSTRING(0 0,1 1,2 0))"},
	    {"<gml:MultiSurface><gml:surfaceMembers><gml:Polygon><gml:exterior><gml:LinearRing><gml:posList>0 0 1 0 1 1 0 0</gml:posList></gml:LinearRing></gml:exterior></gml:Polygon></gml:surfaceMembers></gml:MultiSurface>",
	     "MULTIPOLYGON(((0 0,1 0,1 1,0 0)))"},
	    {"<gml:MultiGeometry><gml:geometryMember><gml:Point><gml:pos>1 2</gml:pos></gml:Point></gml:geometryMember><gml:geometryMember><gml:LineString><gml:posList>3 4 5 6</gml:posList></gml:LineString></gml:geometryMember></gml:MultiGeometry>",
	     "GEOMETRYCOLLECTION(POINT(1 2),LINESTRING(3 4,5 6))"},
	    {"<gml:MultiPoint xmlns:gml=\"http://www.opengis.net/gml\" xmlns:xlink=\"http://www.w3.org/1999/xlink\"><gml:pointMember><gml:Point gml:id=\"p1\"><gml:pos>1 2</gml:pos></gml:Point></gml:pointMember><gml:pointMember><gml:Point xlink:type=\"simple\" xlink:href=\"#p1\"/></gml:pointMember></gml:MultiPoint>",
	     "MULTIPOINT(1 2,1 2)"},
	};
	static const char *const invalid_cases[] = {
	    "",
	    "<foo>",
	    "<x:Point xmlns:x=\"urn:example\"><x:coordinates>1,2</x:coordinates></x:Point>",
	    "<gml:Point><gml:pos>1 --1</gml:pos></gml:Point>",
	    "<gml:Point><gml:pos>1 .1</gml:pos></gml:Point>",
	    "<gml:Point><gml:pos>1 1e</gml:pos></gml:Point>",
	    "<gml:Point><gml:coordinates cs=\"0\">102</gml:coordinates></gml:Point>",
	    "<gml:Curve><gml:segments><gml:LineStringSegment><gml:posList srsDimension=\"3\">0 0 0 1 0 0</gml:posList></gml:LineStringSegment><gml:ArcString><gml:posList srsDimension=\"3\">1 0 99 2 1 99 3 0 99</gml:posList></gml:ArcString></gml:segments></gml:Curve>",
	    "<gml:Curve><gml:segments><gml:LineStringSegment interpolation=\"spline\"><gml:posList>0 0 1 1</gml:posList></gml:LineStringSegment></gml:segments></gml:Curve>",
	    "<gml:Surface><gml:patches><gml:PolygonPatch><gml:exterior><gml:LinearRing><gml:posList>0 0 1 0 1 1 0 0</gml:posList></gml:LinearRing></gml:exterior></gml:PolygonPatch><gml:PolygonPatch><gml:exterior><gml:LinearRing><gml:posList>2 2 3 2 3 3 2 2</gml:posList></gml:LinearRing></gml:exterior></gml:PolygonPatch></gml:patches></gml:Surface>",
	    "<gml:MultiGeometry xmlns:gml=\"http://www.opengis.net/gml\" xmlns:xlink=\"http://www.w3.org/1999/xlink\" gml:id=\"g1\"><gml:geometryMember><gml:MultiGeometry xlink:type=\"simple\" xlink:href=\"#g1\"/></gml:geometryMember></gml:MultiGeometry>",
	    "<gml:LineString xmlns:gml=\"http://www.opengis.net/gml\" xmlns:xlink=\"http://www.w3.org/1999/xlink\"><gml:pointProperty><gml:Point gml:id=\"A\"><gml:pointProperty><gml:Point xlink:type=\"simple\" xlink:href=\"#B\"/></gml:pointProperty></gml:Point></gml:pointProperty><gml:pointProperty><gml:Point gml:id=\"B\"><gml:pointProperty><gml:Point xlink:type=\"simple\" xlink:href=\"#A\"/></gml:pointProperty></gml:Point></gml:pointProperty></gml:LineString>",
	    "<gml:CurvePolygon xmlns:gml=\"http://www.opengis.net/gml/3.2\"><gml:exterior><gml:Ring><gml:curveMember><gml:LineString><gml:posList srsDimension=\"3\">0 0 0 1 0 0</gml:posList></gml:LineString></gml:curveMember><gml:curveMember><gml:Curve><gml:segments><gml:LineStringSegment><gml:posList srsDimension=\"3\">1 0 99 2 0 99</gml:posList></gml:LineStringSegment><gml:ArcString><gml:posList srsDimension=\"3\">2 0 99 3 1 99 4 0 99</gml:posList></gml:ArcString></gml:segments></gml:Curve></gml:curveMember><gml:curveMember><gml:LineString><gml:posList srsDimension=\"3\">4 0 99 0 0 0</gml:posList></gml:LineString></gml:curveMember></gml:Ring></gml:exterior></gml:CurvePolygon>",
	};
	const char sliced[] =
	    "<g:Point xmlns:g=\"http://www.opengis.net/gml/3.2\"><g:pos>1 2</g:pos></g:Point>trailing";
	char xlink_limit[4096];
	int pos = snprintf(xlink_limit,
			   sizeof(xlink_limit),
			   "<gml:MultiGeometry xmlns:gml=\"http://www.opengis.net/gml\" "
			   "xmlns:xlink=\"http://www.w3.org/1999/xlink\">"
			   "<gml:geometryMember><gml:MultiGeometry gml:id=\"g1\">"
			   "<gml:geometryMember><gml:Point><gml:pos>1 2</gml:pos></gml:Point></gml:geometryMember>"
			   "</gml:MultiGeometry></gml:geometryMember>");

	assert_gml(sliced, sizeof(sliced) - sizeof("trailing"), "POINT(1 2)");
	for (uint32_t i = 0; i < sizeof(valid_cases) / sizeof(valid_cases[0]); i++)
		assert_gml(valid_cases[i].gml, strlen(valid_cases[i].gml), valid_cases[i].expected);

	assert_gml_fail(NULL, 0, "lwgeom_from_gml_opts: invalid GML representation");
	assert_gml_fail("<gml:Point/>", (size_t)INT_MAX + 1, "lwgeom_from_gml_opts: invalid GML representation");
	for (uint32_t i = 0; i < sizeof(invalid_cases) / sizeof(invalid_cases[0]); i++)
		assert_gml_fail(invalid_cases[i], strlen(invalid_cases[i]), "lwgeom_from_gml_opts: invalid GML representation");

	for (int k = 2; k <= 14; k++)
		pos += snprintf(xlink_limit + pos,
				sizeof(xlink_limit) - (size_t)pos,
				"<gml:geometryMember><gml:MultiGeometry gml:id=\"g%d\">"
				"<gml:geometryMember><gml:MultiGeometry xlink:type=\"simple\" xlink:href=\"#g%d\"/>"
				"</gml:geometryMember>"
				"<gml:geometryMember><gml:MultiGeometry xlink:type=\"simple\" xlink:href=\"#g%d\"/>"
				"</gml:geometryMember></gml:MultiGeometry></gml:geometryMember>",
				k,
				k - 1,
				k - 1);
	snprintf(xlink_limit + pos, sizeof(xlink_limit) - (size_t)pos, "</gml:MultiGeometry>");
	assert_gml_fail(xlink_limit, strlen(xlink_limit), "lwgeom_from_gml_opts: invalid GML representation");
	assert_gml("<gml:Point><gml:pos>5 6</gml:pos></gml:Point>",
		   strlen("<gml:Point><gml:pos>5 6</gml:pos></gml:Point>"),
		   "POINT(5 6)");
}

static void
test_gml_standalone_srs_and_reproject(void)
{
	static const gml_case srs_cases[] = {
	    {"<gml:Point srsName=\"EPSG:4326\"><gml:pos>1 2</gml:pos></gml:Point>", "SRID=4326;POINT(1 2)"},
	    {"<gml:Point srsName=\"urn:ogc:def:crs:EPSG::4326\"><gml:pos>1 2</gml:pos></gml:Point>",
	     "SRID=4326;POINT(2 1)"},
	    {"<gml:Point srsName=\"http://www.opengis.net/gml/srs/epsg.xml#4326\"><gml:pos>1 2</gml:pos></gml:Point>",
	     "SRID=4326;POINT(1 2)"},
	    {"<gml:Point srsName=\"urn:ogc:def:crs:EPSG::4978\"><gml:pos srsDimension=\"3\">1 2 3</gml:pos></gml:Point>",
	     "SRID=4978;POINT(1 2 3)"},
	    {"<gml:Point srsName=\"urn:ogc:def:crs:EPSG::4979\"><gml:pos srsDimension=\"3\">49 2 3</gml:pos></gml:Point>",
	     "SRID=4979;POINT(2 49 3)"},
	    {"<gml:Point srsName=\"urn:ogc:def:crs:EPSG::32631\"><gml:pos>500000 0</gml:pos></gml:Point>",
	     "SRID=32631;POINT(500000 0)"},
	    {"<gml:Point srsName=\"urn:ogc:def:crs:EPSG::2393\"><gml:pos>6000000 3500000</gml:pos></gml:Point>",
	     "SRID=2393;POINT(3500000 6000000)"},
	};
	static const char *const bad_srs[] = {
	    "<gml:Point srsName=\"EPSG:01\"><gml:pos>1 2</gml:pos></gml:Point>",
	    "<gml:Point srsName=\"EPSG:9999999999999999\"><gml:pos>1 2</gml:pos></gml:Point>",
	    "<gml:Point srsName=\"EPSG:-1\"><gml:pos>1 2</gml:pos></gml:Point>",
	};
	static const char *const mixed_27562[] = {
	    "<gml:MultiCurve srsName=\"EPSG:27582\"><gml:curveMember><gml:Curve srsName=\"EPSG:27562\"><gml:segments><gml:ArcString><gml:coordinates>400000,5000000 400010,5000010 400020,5000000</gml:coordinates></gml:ArcString></gml:segments></gml:Curve></gml:curveMember></gml:MultiCurve>",
	    "<gml:MultiPolygon srsName=\"EPSG:27582\"><gml:polygonMember><gml:Polygon srsName=\"EPSG:27562\"><gml:outerBoundaryIs><gml:LinearRing><gml:coordinates>400000,5000000 400010,5000010 400020,5000020 400000,5000000</gml:coordinates></gml:LinearRing></gml:outerBoundaryIs><gml:innerBoundaryIs><gml:LinearRing><gml:coordinates>400100,5000100 400110,5000110 400120,5000120 400100,5000100</gml:coordinates></gml:LinearRing></gml:innerBoundaryIs></gml:Polygon></gml:polygonMember></gml:MultiPolygon>",
	    "<gml:LineString srsName=\"EPSG:27582\"><gml:pos>400000 7000000</gml:pos><gml:pointProperty><gml:Point srsName=\"EPSG:27562\"><gml:pos>400010 5000010</gml:pos></gml:Point></gml:pointProperty></gml:LineString>",
	};
	LWPROJ *lwp = lwproj_from_str("EPSG:4326", "EPSG:4326");
	LWGEOM *geom;

	if (!lwp)
		return;
	proj_destroy(lwp->pj);
	lwfree(lwp);

	for (uint32_t i = 0; i < sizeof(srs_cases) / sizeof(srs_cases[0]); i++)
		assert_gml(srs_cases[i].gml, strlen(srs_cases[i].gml), srs_cases[i].expected);
	for (uint32_t i = 0; i < sizeof(bad_srs) / sizeof(bad_srs[0]); i++)
		assert_gml_fail(bad_srs[i], strlen(bad_srs[i]), "lwgeom_from_gml_opts: unknown spatial reference system");

	for (uint32_t i = 0; i < sizeof(mixed_27562) / sizeof(mixed_27562[0]); i++)
	{
		POINT4D pt;
		geom = lwgeom_from_gml(mixed_27562[i], strlen(mixed_27562[i]));
		CU_ASSERT_PTR_NOT_NULL_FATAL(geom);
		CU_ASSERT_EQUAL(geom->srid, 27582);
		if (geom->type == MULTICURVETYPE)
			getPoint4d_p(((LWCIRCSTRING *)((LWMCURVE *)geom)->geoms[0])->points, 0, &pt);
		else if (geom->type == MULTIPOLYGONTYPE)
			getPoint4d_p(((LWMPOLY *)geom)->geoms[0]->rings[1], 0, &pt);
		else
			getPoint4d_p(((LWLINE *)geom)->points, 1, &pt);
		ASSERT_DOUBLE_EQUAL_TOLERANCE(pt.y, 7000000.0, 200.0);
		lwgeom_free(geom);
	}

	{
		const char bad_reproj[] =
		    "<gml:MultiPoint srsName=\"EPSG:3857\"><gml:pointMember>"
		    "<gml:Point srsName=\"EPSG:4326\"><gml:pos>0 95</gml:pos></gml:Point>"
		    "</gml:pointMember></gml:MultiPoint>";
		cu_error_msg_reset();
		CU_ASSERT_PTR_NULL(lwgeom_from_gml(bad_reproj, strlen(bad_reproj)));
		CU_ASSERT_TRUE(cu_error_msg[0] != '\0');
		cu_error_msg_reset();
	}
}

typedef struct {
	int lookups;
	int cleanups;
	int stack_calls;
	bool armed;
} FakeGmlHost;

static FakeGmlHost *fake_host_active = NULL;

static bool
fake_lookup_srs(void *userdata, int32_t srid, bool authority_order, bool *reverse_axis)
{
	FakeGmlHost *host = (FakeGmlHost *)userdata;
	host->lookups++;
	if (srid == 94321)
	{
		*reverse_axis = authority_order;
		return true;
	}
	return false;
}

static void
fake_set_cleanup(void *userdata, void (*release)(void *), void *arg)
{
	FakeGmlHost *host = (FakeGmlHost *)userdata;
	(void)arg;
	if (release)
		host->cleanups++;
	host->armed = (release != NULL);
}

static void
fake_check_stack(void)
{
	if (fake_host_active)
		fake_host_active->stack_calls++;
}

static void
test_gml_custom_callbacks(void)
{
	FakeGmlHost host = {0};
	LWGML_OPTIONS opts = {&host, fake_lookup_srs, NULL, fake_check_stack, fake_set_cleanup};
	const char gml_priv[] = "<gml:Point srsName=\"urn:ogc:def:crs:EPSG::94321\"><gml:pos>1 2</gml:pos></gml:Point>";
	const char gml_4326[] = "<gml:Point srsName=\"EPSG:4326\"><gml:pos>1 2</gml:pos></gml:Point>";
	LWGEOM *geom;
	char *ewkt;

	fake_host_active = &host;
	geom = lwgeom_from_gml_opts(gml_priv, strlen(gml_priv), &opts);
	CU_ASSERT_PTR_NOT_NULL_FATAL(geom);
	CU_ASSERT_FALSE(host.armed);
	CU_ASSERT_EQUAL(host.cleanups, 1);
	CU_ASSERT_TRUE(host.lookups > 0);
	CU_ASSERT_TRUE(host.stack_calls > 0);
	ewkt = lwgeom_to_wkt(geom, WKT_EXTENDED, 15, NULL);
	ASSERT_STRING_EQUAL(ewkt, "SRID=94321;POINT(2 1)");
	lwfree(ewkt);
	lwgeom_free(geom);

	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(lwgeom_from_gml_opts(gml_4326, strlen(gml_4326), &opts));
	CU_ASSERT_FALSE(host.armed);
	ASSERT_STRING_EQUAL(cu_error_msg, "lwgeom_from_gml_opts: unknown spatial reference system");
	cu_error_msg_reset();
	fake_host_active = NULL;
}

#else

static void
test_gml_without_libxml(void)
{
	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(lwgeom_from_gml("<gml:Point/>", strlen("<gml:Point/>")));
	ASSERT_STRING_EQUAL(cu_error_msg, "GML input requires libxml2");
	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(lwgeom_from_gml_opts("<gml:Point/>", strlen("<gml:Point/>"), NULL));
	ASSERT_STRING_EQUAL(cu_error_msg, "GML input requires libxml2");
	cu_error_msg_reset();
}

#endif /* HAVE_LIBXML2 */

void in_gml_suite_setup(void);
void
in_gml_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("gml_input", NULL, NULL);
#ifdef HAVE_LIBXML2
	PG_ADD_TEST(suite, test_gml_parsing);
	PG_ADD_TEST(suite, test_gml_standalone_srs_and_reproject);
	PG_ADD_TEST(suite, test_gml_custom_callbacks);
#else
	PG_ADD_TEST(suite, test_gml_without_libxml);
#endif
}

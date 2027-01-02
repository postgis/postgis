/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 * Copyright 2010 LISAsoft Pty Ltd
 * Copyright 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#include "../postgis_config.h"
#include "cu_shp2pgsql.h"
#include "cu_tester.h"
#include "../shp2pgsql-core.h"
#include "liblwgeom.h"
#include <math.h>
#include <string.h>
#include <locale.h>
#include <ctype.h>
#include <unistd.h>

int GeneratePointGeometry(SHPLOADERSTATE *state, SHPObject *obj, char **geometry, int force_multi);

/* Test functions */
static void test_ShpLoaderSimpleLineParts(void);
static void test_ShpLoaderSkewedLineParts(void);
static void test_ShpLoaderPointGeometryPaths(void);
static void test_FindPolygonsMultipleHolesAndOrphans(void);
static void test_ShpLoaderSimplePolygonRejectsMultipart(void);
void test_ShpLoaderCreate(void);
void test_ShpLoaderDestroy(void);
void test_ShpLoaderGetSQLHeader_drop_prepare(void);
void test_ShpLoaderGetSQLHeader_if_not_exists_table_modifier(void);
void test_ShpLoaderGetSQLFooter_if_not_exists_index_modifier(void);
void test_ShpLoaderFIDColumnSQL(void);
void test_ShpLoaderAcceptsSingleByteFIDColumn(void);
void test_ShpLoaderRejectsInvalidFIDColumn(void);
void test_ShpLoaderZipInput(void);
void test_FindPolygonsOnePointInnerRing(void);
static void test_ShpLoaderDuplicateMappedFieldName(void);
void test_ShpLoaderTopoGeometryDefaults(void);
void test_ShpLoaderTopoGeometrySQLHeader(void);
void test_ShpLoaderTopoGeometryIfNotExistsSQLHeader(void);
void test_ShpLoaderTopoGeometrySQLDrop(void);
void test_ShpLoaderTopoGeometrySQLAppend(void);
void test_ShpLoaderTopoGeometrySQLAppendRow(void);
void test_ShpLoaderTopoGeometryLineFeatureType(void);
void test_ShpLoaderTopoGeometryMOnlyReject(void);
void test_ShpLoaderTopoGeometryRejectsDBFOnlyFallback(void);
void test_ShpLoaderTopoGeometrySQLFooter(void);
void test_ShpLoaderTopoGeometryQuotedColumnAndEscaping(void);
void test_ShpLoaderTopoGeometryDollarSignEscaping(void);
void test_ShpLoaderTopoGeometryPrepareReprojectSimple(void);
void test_ShpLoaderTopoGeometryEmptyColumnReject(void);
static void test_SHPReadObjectShxLongerThanShp(void);

SHPLOADERCONFIG *loader_config;
SHPLOADERSTATE *loader_state;

static void free_loader_config(SHPLOADERCONFIG *config);
static char *loader_fixture_base_path(const char *name, const char *required_suffix);
static char *loader_fixture_path(const char *name);
static SHPLOADERCONFIG *make_topogeometry_config(void);
static SHPLOADERSTATE *make_topogeometry_state(SHPLOADERCONFIG *config);

/*
** Called from test harness to register the tests in this file.
*/
CU_pSuite
register_shp2pgsql_suite(void)
{
	CU_pSuite pSuite;
	pSuite = CU_add_suite("Shapefile Loader File shp2pgsql Test", init_shp2pgsql_suite, clean_shp2pgsql_suite);
	if (NULL == pSuite)
	{
		CU_cleanup_registry();
		return NULL;
	}

	if ((NULL == CU_add_test(pSuite, "test_ShpLoaderCreate()", test_ShpLoaderCreate)) ||
	    !CU_add_test(pSuite, "test_ShpLoaderSimpleLineParts()", test_ShpLoaderSimpleLineParts) ||
	    (NULL == CU_add_test(pSuite, "test_ShpLoaderDestroy()", test_ShpLoaderDestroy)) ||
	    (NULL == CU_add_test(pSuite,
				 "test_ShpLoaderGetSQLHeader_drop_prepare()",
				 test_ShpLoaderGetSQLHeader_drop_prepare)) ||
	    (NULL == CU_add_test(pSuite,
				 "test_ShpLoaderGetSQLHeader_if_not_exists_table_modifier()",
				 test_ShpLoaderGetSQLHeader_if_not_exists_table_modifier)) ||
	    (NULL == CU_add_test(pSuite,
				 "test_ShpLoaderGetSQLFooter_if_not_exists_index_modifier()",
				 test_ShpLoaderGetSQLFooter_if_not_exists_index_modifier)) ||
	    (NULL == CU_add_test(pSuite, "test_ShpLoaderFIDColumnSQL()", test_ShpLoaderFIDColumnSQL)) ||
	    (!CU_add_test(
		pSuite, "test_ShpLoaderAcceptsSingleByteFIDColumn()", test_ShpLoaderAcceptsSingleByteFIDColumn)) ||
	    (NULL ==
	     CU_add_test(pSuite, "test_ShpLoaderRejectsInvalidFIDColumn()", test_ShpLoaderRejectsInvalidFIDColumn)) ||
	    (!CU_add_test(pSuite, "test_FindPolygonsOnePointInnerRing()", test_FindPolygonsOnePointInnerRing)) ||
	    !CU_add_test(pSuite, "test_ShpLoaderSkewedLineParts()", test_ShpLoaderSkewedLineParts) ||
	    !CU_add_test(pSuite, "test_ShpLoaderPointGeometryPaths()", test_ShpLoaderPointGeometryPaths) ||
	    !CU_add_test(
		pSuite, "test_FindPolygonsMultipleHolesAndOrphans()", test_FindPolygonsMultipleHolesAndOrphans) ||
	    !CU_add_test(
		pSuite, "test_ShpLoaderSimplePolygonRejectsMultipart()", test_ShpLoaderSimplePolygonRejectsMultipart) ||
	    !CU_add_test(pSuite, "test_ShpLoaderZipInput()", test_ShpLoaderZipInput) ||
	    !CU_add_test(pSuite, "test_ShpLoaderDuplicateMappedFieldName()", test_ShpLoaderDuplicateMappedFieldName) ||
	    !CU_add_test(pSuite, "test_ShpLoaderTopoGeometryDefaults()", test_ShpLoaderTopoGeometryDefaults) ||
	    !CU_add_test(pSuite, "test_ShpLoaderTopoGeometrySQLHeader()", test_ShpLoaderTopoGeometrySQLHeader) ||
	    !CU_add_test(pSuite,
			 "test_ShpLoaderTopoGeometryIfNotExistsSQLHeader()",
			 test_ShpLoaderTopoGeometryIfNotExistsSQLHeader) ||
	    !CU_add_test(pSuite, "test_ShpLoaderTopoGeometrySQLDrop()", test_ShpLoaderTopoGeometrySQLDrop) ||
	    !CU_add_test(pSuite, "test_ShpLoaderTopoGeometrySQLAppend()", test_ShpLoaderTopoGeometrySQLAppend) ||
	    !CU_add_test(pSuite, "test_ShpLoaderTopoGeometrySQLAppendRow()", test_ShpLoaderTopoGeometrySQLAppendRow) ||
	    !CU_add_test(
		pSuite, "test_ShpLoaderTopoGeometryLineFeatureType()", test_ShpLoaderTopoGeometryLineFeatureType) ||
	    !CU_add_test(pSuite, "test_ShpLoaderTopoGeometryMOnlyReject()", test_ShpLoaderTopoGeometryMOnlyReject) ||
	    !CU_add_test(pSuite,
			 "test_ShpLoaderTopoGeometryRejectsDBFOnlyFallback()",
			 test_ShpLoaderTopoGeometryRejectsDBFOnlyFallback) ||
	    !CU_add_test(pSuite, "test_SHPReadObjectShxLongerThanShp()", test_SHPReadObjectShxLongerThanShp) ||
	    !CU_add_test(pSuite, "test_ShpLoaderTopoGeometrySQLFooter()", test_ShpLoaderTopoGeometrySQLFooter) ||
	    !CU_add_test(pSuite,
			 "test_ShpLoaderTopoGeometryQuotedColumnAndEscaping()",
			 test_ShpLoaderTopoGeometryQuotedColumnAndEscaping) ||
	    !CU_add_test(pSuite,
			 "test_ShpLoaderTopoGeometryDollarSignEscaping()",
			 test_ShpLoaderTopoGeometryDollarSignEscaping) ||
	    !CU_add_test(pSuite,
			 "test_ShpLoaderTopoGeometryPrepareReprojectSimple()",
			 test_ShpLoaderTopoGeometryPrepareReprojectSimple) ||
	    !CU_add_test(
		pSuite, "test_ShpLoaderTopoGeometryEmptyColumnReject()", test_ShpLoaderTopoGeometryEmptyColumnReject))
	{
		CU_cleanup_registry();
		return NULL;
	}
	return pSuite;
}

void
test_FindPolygonsOnePointInnerRing(void)
{
	int starts[] = {0, 4};
	double x[] = {0, 0, 10, 10, 2};
	double y[] = {0, 10, 10, 0, 2};
	double z[] = {0, 0, 0, 0, 0};
	double m[] = {0, 0, 0, 0, 0};
	SHPObject object = {0};
	SHPLOADERCONFIG config;
	SHPLOADERSTATE *state;
	char *geometry = NULL;

	object.nParts = 2;
	object.panPartStart = starts;
	object.nVertices = 5;
	object.padfX = x;
	object.padfY = y;
	object.padfZ = z;
	object.padfM = m;

	set_loader_config_defaults(&config);
	config.use_wkt = 1;
	state = ShpLoaderCreate(&config);
	CU_ASSERT_EQUAL_FATAL(GeneratePolygonGeometry(state, &object, &geometry), SHPLOADEROK);
	CU_ASSERT_PTR_NOT_NULL_FATAL(geometry);
	CU_ASSERT_STRING_EQUAL(geometry, "MULTIPOLYGON(((0 0,0 10,10 10,10 0),(2 2)))");
	free(geometry);
	ShpLoaderDestroy(state);
	free(config.encoding);
}

static void
assert_hexwkb_matches_wkt(const char *hexwkb, const char *expected_wkt)
{
	LWGEOM *geom = lwgeom_from_hexwkb(hexwkb, LW_PARSER_CHECK_NONE);
	char *wkt;

	CU_ASSERT_PTR_NOT_NULL_FATAL(geom);
	wkt = lwgeom_to_wkt(geom, WKT_EXTENDED, WKT_PRECISION, NULL);
	lwgeom_free(geom);
	CU_ASSERT_PTR_NOT_NULL_FATAL(wkt);
	CU_ASSERT_STRING_EQUAL(wkt, expected_wkt);
	lwfree(wkt);
}

static void
test_ShpLoaderSkewedLineParts(void)
{
	int starts[] = {0, 2, 12};
	double x[] = {0, 1, 2, 2, 3, 4, 5, 6, 7, 8, 9, 10, 20, 21, 22};
	double y[] = {0, 1, 2, 2, 3, 2, 3, 2, 3, 2, 3, 2, 20, 21, 20};
	double z[] = {10, 11, 12, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23};
	const char *expected_2d =
	    "MULTILINESTRING((0 0,1 1),(2 2,3 3,4 2,5 3,6 2,7 3,8 2,9 3,10 2),(20 20,21 21,22 20))";
	const char *expected_3dz =
	    "SRID=4326;MULTILINESTRING((0 0 10,1 1 11),(2 2 12,3 3 13,4 2 14,5 3 15,6 2 16,7 3 17,8 2 18,9 3 19,10 2 20),(20 20 21,21 21 22,22 20 23))";
	SHPObject object = {
	    .nSHPType = SHPT_ARC,
	    .nParts = 3,
	    .panPartStart = starts,
	    .nVertices = 15,
	    .padfX = x,
	    .padfY = y,
	    .padfZ = z,
	};

	for (uint32_t use_wkt = 0; use_wkt <= 1; use_wkt++)
	{
		SHPLOADERCONFIG config = {.use_wkt = (int)use_wkt};
		SHPLOADERSTATE state = {.config = &config, .from_srid = SRID_UNKNOWN};
		char *geometry = NULL;

		CU_ASSERT_EQUAL_FATAL(GenerateLineStringGeometry(&state, &object, &geometry), SHPLOADEROK);
		CU_ASSERT_PTR_NOT_NULL_FATAL(geometry);
		if (use_wkt)
		{
			CU_ASSERT_STRING_EQUAL(geometry, expected_2d);
		}
		else
		{
			assert_hexwkb_matches_wkt(geometry, expected_2d);
		}
		free(geometry);

		geometry = NULL;
		state.has_z = 1;
		state.from_srid = 4326;
		CU_ASSERT_EQUAL_FATAL(GenerateLineStringGeometry(&state, &object, &geometry), SHPLOADEROK);
		CU_ASSERT_PTR_NOT_NULL_FATAL(geometry);
		if (use_wkt)
		{
			CU_ASSERT_STRING_EQUAL(geometry, expected_3dz);
		}
		else
		{
			assert_hexwkb_matches_wkt(geometry, expected_3dz);
		}
		free(geometry);
	}
}

static void
test_ShpLoaderPointGeometryPaths(void)
{
	double x[] = {3, 5};
	double y[] = {4, 6};
	double nan_coord[] = {NAN};
	const struct {
		int nVertices;
		double *padfX;
		double *padfY;
		int force_multi;
		const char *expected;
	} cases[] = {
	    {1, x, y, 0, "POINT(3 4)"},
	    {1, x, y, 1, "MULTIPOINT(3 4)"},
	    {2, x, y, 0, "MULTIPOINT(3 4,5 6)"},
	    {1, nan_coord, nan_coord, 0, "POINT EMPTY"},
	};

	for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		SHPObject object = {
		    .nSHPType = SHPT_POINT,
		    .nVertices = cases[i].nVertices,
		    .padfX = cases[i].padfX,
		    .padfY = cases[i].padfY,
		};

		for (uint32_t use_wkt = 0; use_wkt <= 1; use_wkt++)
		{
			SHPLOADERCONFIG config = {.use_wkt = (int)use_wkt};
			SHPLOADERSTATE state = {.config = &config, .from_srid = SRID_UNKNOWN};
			char *geometry = NULL;

			CU_ASSERT_EQUAL_FATAL(GeneratePointGeometry(&state, &object, &geometry, cases[i].force_multi),
					      SHPLOADEROK);
			CU_ASSERT_PTR_NOT_NULL_FATAL(geometry);
			if (use_wkt)
			{
				CU_ASSERT_STRING_EQUAL(geometry, cases[i].expected);
			}
			else
			{
				assert_hexwkb_matches_wkt(geometry, cases[i].expected);
			}
			free(geometry);
		}
	}
}

static void
test_FindPolygonsMultipleHolesAndOrphans(void)
{
	/* Case 1: One outer ring with 4 disjoint holes in a specific order. */
	int starts_holes[] = {0, 5, 10, 15, 20};
	double x_holes[] = {
	    0,  0,  20, 20, 0,  /* CW outer [0..20] */
	    2,  4,  4,  2,  2,  /* CCW hole 1 */
	    6,  8,  8,  6,  6,  /* CCW hole 2 */
	    10, 12, 12, 10, 10, /* CCW hole 3 */
	    14, 16, 16, 14, 14, /* CCW hole 4 */
	};
	double y_holes[] = {
	    0, 20, 20, 0, 0, /* CW outer [0..20] */
	    2, 2,  4,  4, 2, /* CCW hole 1 */
	    2, 2,  4,  4, 2, /* CCW hole 2 */
	    2, 2,  4,  4, 2, /* CCW hole 3 */
	    2, 2,  4,  4, 2, /* CCW hole 4 */
	};
	double zeros_25[25] = {0};

	/* Case 2: Nested shells: outer CW, hole CCW, island CW, island's hole CCW. */
	int starts_nested[] = {0, 5, 10, 15};
	double x_nested[] = {
	    0,  0,  30, 30, 0,  /* CW outer [0..30] */
	    2,  28, 28, 2,  2,  /* CCW hole [2..28] */
	    6,  6,  24, 24, 6,  /* CW island [6..24] */
	    10, 20, 20, 10, 10, /* CCW island hole [10..20] */
	};
	double y_nested[] = {
	    0, 30, 30, 0, 0, 2, 2, 28, 28, 2, 6, 24, 24, 6, 6, 10, 10, 20, 20, 10,
	};

	/* Case 3: Outer CW + CCW orphan ring outside it + CCW hole inside the orphan ring. */
	int starts_orphan[] = {0, 5, 10};
	double x_orphan[] = {
	    0,
	    0,
	    10,
	    10,
	    0, /* CW outer [0..10] */
	    20,
	    30,
	    30,
	    20,
	    20, /* CCW orphan [20..30] */
	    22,
	    28,
	    28,
	    22,
	    22, /* CCW hole inside orphan [22..28] */
	};
	double y_orphan[] = {
	    0,
	    10,
	    10,
	    0,
	    0,
	    20,
	    20,
	    30,
	    30,
	    20,
	    22,
	    22,
	    28,
	    28,
	    22,
	};

	const struct {
		int nParts;
		int *panPartStart;
		int nVertices;
		double *padfX;
		double *padfY;
		int simple_geometries;
		const char *expected;
	} cases[] = {
	    {5,
	     starts_holes,
	     25,
	     x_holes,
	     y_holes,
	     0,
	     "MULTIPOLYGON(((0 0,0 20,20 20,20 0,0 0),(2 2,4 2,4 4,2 4,2 2),(6 2,8 2,8 4,6 4,6 2),(10 2,12 2,12 4,10 4,10 2),(14 2,16 2,16 4,14 4,14 2)))"},
	    {5,
	     starts_holes,
	     25,
	     x_holes,
	     y_holes,
	     1,
	     "POLYGON((0 0,0 20,20 20,20 0,0 0),(2 2,4 2,4 4,2 4,2 2),(6 2,8 2,8 4,6 4,6 2),(10 2,12 2,12 4,10 4,10 2),(14 2,16 2,16 4,14 4,14 2))"},
	    {4,
	     starts_nested,
	     20,
	     x_nested,
	     y_nested,
	     0,
	     "MULTIPOLYGON(((0 0,0 30,30 30,30 0,0 0),(2 2,28 2,28 28,2 28,2 2)),((6 6,6 24,24 24,24 6,6 6),(10 10,20 10,20 20,10 20,10 10)))"},
	    {3,
	     starts_orphan,
	     15,
	     x_orphan,
	     y_orphan,
	     0,
	     "MULTIPOLYGON(((0 0,0 10,10 10,10 0,0 0)),((20 20,30 20,30 30,20 30,20 20),(22 22,28 22,28 28,22 28,22 22)))"},
	};

	for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		SHPObject object = {
		    .nSHPType = SHPT_POLYGON,
		    .nParts = cases[i].nParts,
		    .panPartStart = cases[i].panPartStart,
		    .nVertices = cases[i].nVertices,
		    .padfX = cases[i].padfX,
		    .padfY = cases[i].padfY,
		    .padfZ = zeros_25,
		    .padfM = zeros_25,
		};

		for (uint32_t use_wkt = 0; use_wkt <= 1; use_wkt++)
		{
			SHPLOADERCONFIG config = {.simple_geometries = cases[i].simple_geometries,
						  .use_wkt = (int)use_wkt};
			SHPLOADERSTATE state = {.config = &config, .from_srid = SRID_UNKNOWN};
			char *geometry = NULL;

			CU_ASSERT_EQUAL_FATAL(GeneratePolygonGeometry(&state, &object, &geometry), SHPLOADEROK);
			CU_ASSERT_PTR_NOT_NULL_FATAL(geometry);
			if (use_wkt)
			{
				CU_ASSERT_STRING_EQUAL(geometry, cases[i].expected);
			}
			else
			{
				assert_hexwkb_matches_wkt(geometry, cases[i].expected);
			}
			free(geometry);
		}
	}
}

static void
test_ShpLoaderSimplePolygonRejectsMultipart(void)
{
	int starts[] = {0, 5};
	double x_two_outers[] = {
	    0,
	    0,
	    10,
	    10,
	    0,
	    20,
	    20,
	    30,
	    30,
	    20,
	};
	double y_two_outers[] = {
	    0,
	    10,
	    10,
	    0,
	    0,
	    20,
	    30,
	    30,
	    20,
	    20,
	};
	double x_with_orphan[] = {
	    0,
	    0,
	    10,
	    10,
	    0,
	    20,
	    30,
	    30,
	    20,
	    20,
	};
	double y_with_orphan[] = {
	    0,
	    10,
	    10,
	    0,
	    0,
	    20,
	    20,
	    30,
	    30,
	    20,
	};
	double zeros[10] = {0};
	double *xs[] = {x_two_outers, x_with_orphan};
	double *ys[] = {y_two_outers, y_with_orphan};

	for (uint32_t i = 0; i < sizeof(xs) / sizeof(xs[0]); i++)
	{
		SHPLOADERCONFIG config = {.simple_geometries = 1, .use_wkt = 1};
		SHPLOADERSTATE state = {.config = &config, .from_srid = SRID_UNKNOWN};
		SHPObject object = {
		    .nSHPType = SHPT_POLYGON,
		    .nParts = 2,
		    .panPartStart = starts,
		    .nVertices = 10,
		    .padfX = xs[i],
		    .padfY = ys[i],
		    .padfZ = zeros,
		    .padfM = zeros,
		};
		char *geometry = NULL;

		CU_ASSERT_EQUAL(GeneratePolygonGeometry(&state, &object, &geometry), SHPLOADERERR);
		CU_ASSERT_PTR_NULL(geometry);
		CU_ASSERT_STRING_EQUAL(state.message, "We have a Multipolygon with 2 parts, can't use -S switch!");
	}
}

void
test_ShpLoaderAcceptsSingleByteFIDColumn(void)
{
	SHPLOADERCONFIG config;
	SHPLOADERSTATE *state;
	char *header = NULL;
	char *old_locale = strdup(setlocale(LC_CTYPE, NULL));

	CU_ASSERT_PTR_NOT_NULL_FATAL(old_locale);
	if (!setlocale(LC_CTYPE, "en_US.ISO-8859-1"))
	{
		CU_PASS("single-byte locale is unavailable");
		free(old_locale);
		return;
	}
	CU_ASSERT(isalpha(0xe9));

	set_loader_config_defaults(&config);
	config.table = "loadedshp";
	config.readshape = 0;
	config.fid_col = "\351name";
	state = ShpLoaderCreate(&config);
	CU_ASSERT_EQUAL_FATAL(ShpLoaderGetSQLHeader(state, &header), SHPLOADEROK);
	CU_ASSERT_PTR_NOT_NULL_FATAL(strstr(header, "\351name"));
	free(header);
	ShpLoaderDestroy(state);
	free(config.encoding);

	CU_ASSERT_PTR_NOT_NULL(setlocale(LC_CTYPE, old_locale));
	free(old_locale);
}

/*
** The suite initialization function.
** Create any reused objects.
*/
int
init_shp2pgsql_suite(void)
{
	return 0;
}

/*
** The suite cleanup function.
** Frees any global objects.
*/
int
clean_shp2pgsql_suite(void)
{
	return 0;
}

static void
free_loader_config(SHPLOADERCONFIG *config)
{
	if (!config)
		return;

	free(config->topology);
	free(config->schema);
	free(config->table);
	free(config->geo_col);
	free(config->shp_file);
	free(config->encoding);
	free(config);
}

static char *
loader_fixture_base_path(const char *name, const char *required_suffix)
{
	static const char *prefixes[] = {"regress/loader/", "../../regress/loader/"};

	for (size_t i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); i++)
	{
		char *path;
		char *required_path;
		size_t suffix_len = strlen(required_suffix);
		size_t len = strlen(prefixes[i]) + strlen(name);

		path = malloc(len + 1);
		required_path = malloc(len + suffix_len + 1);
		if (!path || !required_path)
		{
			free(path);
			free(required_path);
			return NULL;
		}

		snprintf(path, len + 1, "%s%s", prefixes[i], name);
		snprintf(required_path, len + suffix_len + 1, "%s%s", path, required_suffix);
		if (access(required_path, R_OK) == 0)
		{
			free(required_path);
			return path;
		}
		free(path);
		free(required_path);
	}

	return NULL;
}

static char *
loader_fixture_path(const char *name)
{ return loader_fixture_base_path(name, ".shp"); }

static SHPLOADERCONFIG *
make_topogeometry_config(void)
{
	SHPLOADERCONFIG *config = (SHPLOADERCONFIG *)calloc(1, sizeof(SHPLOADERCONFIG));
	if (!config)
		return NULL;

	set_loader_config_defaults(config);
	config->topology = strdup("city_topo");
	config->schema = strdup("public");
	config->table = strdup("blocks");
	config->geo_col = strdup("topogeom");
	if (!config->encoding || !config->topology || !config->schema || !config->table || !config->geo_col)
	{
		free_loader_config(config);
		return NULL;
	}

	return config;
}

static SHPLOADERSTATE *
make_topogeometry_state(SHPLOADERCONFIG *config)
{
	SHPLOADERSTATE *state;
	if (!config)
		return NULL;

	state = ShpLoaderCreate(config);
	if (!state)
		return NULL;

	state->pgtype = "POLYGON";
	state->pgdims = 2;
	state->col_names = strdup("\"topogeom\"");
	if (!state->col_names)
	{
		ShpLoaderDestroy(state);
		return NULL;
	}

	return state;
}

void
test_ShpLoaderCreate(void)
{
	loader_config = (SHPLOADERCONFIG *)calloc(1, sizeof(SHPLOADERCONFIG));
	set_loader_config_defaults(loader_config);
	loader_state = ShpLoaderCreate(loader_config);
	CU_ASSERT_PTR_NOT_NULL_FATAL(loader_state);
	CU_ASSERT_STRING_EQUAL(loader_state->config->encoding, ENCODING_DEFAULT);
}

void
test_ShpLoaderDestroy(void)
{
	ShpLoaderDestroy(loader_state);
	free(loader_config->encoding);
	free(loader_config);
	loader_state = NULL;
	loader_config = NULL;
}

void
test_ShpLoaderGetSQLHeader_drop_prepare(void)
{
	char *header = NULL;
	const char *drop;
	const char *create;

	loader_config = (SHPLOADERCONFIG *)calloc(1, sizeof(SHPLOADERCONFIG));
	set_loader_config_defaults(loader_config);
	loader_config->actions.mode = 'p';
	loader_config->actions.drop_table = 1;
	/* This header-only test does not open a shapefile, so avoid geometry metadata. */
	loader_config->readshape = 0;
	loader_config->table = "loadedshp";
	loader_config->geo_col = "the_geom";

	loader_state = ShpLoaderCreate(loader_config);
	loader_state->pgtype = "POINT";
	loader_state->pgdims = 2;
	loader_state->to_srid = 0;
	loader_state->num_fields = 0;

	CU_ASSERT_EQUAL(ShpLoaderGetSQLHeader(loader_state, &header), SHPLOADEROK);
	CU_ASSERT_PTR_NOT_NULL_FATAL(header);

	drop = strstr(header, "DROP TABLE IF EXISTS \"loadedshp\";");
	create = strstr(header, "CREATE TABLE \"loadedshp\"");
	CU_ASSERT_PTR_NOT_NULL(drop);
	CU_ASSERT_PTR_NOT_NULL(create);
	CU_ASSERT_PTR_NULL(strstr(header, "DropGeometryColumn"));
	CU_ASSERT(drop < create);

	free(header);
	ShpLoaderDestroy(loader_state);
	free(loader_config->encoding);
	free(loader_config);
}

void
test_ShpLoaderGetSQLHeader_if_not_exists_table_modifier(void)
{
	char *header = NULL;

	loader_config = (SHPLOADERCONFIG *)calloc(1, sizeof(SHPLOADERCONFIG));
	set_loader_config_defaults(loader_config);
	loader_config->actions.mode = 'p';
	loader_config->actions.create_table = LOADER_CREATE_IF_NOT_EXISTS;
	loader_config->actions.create_table_set = 1;
	loader_config->table = "loadedshp";
	loader_config->geo_col = "the_geom";

	loader_state = ShpLoaderCreate(loader_config);
	loader_state->pgtype = "POINT";
	loader_state->pgdims = 2;
	loader_state->to_srid = 0;
	loader_state->num_fields = 0;

	CU_ASSERT_EQUAL(ShpLoaderGetSQLHeader(loader_state, &header), SHPLOADEROK);
	CU_ASSERT_PTR_NOT_NULL_FATAL(header);
	CU_ASSERT_PTR_NOT_NULL(strstr(header,
				      "CREATE TABLE IF NOT EXISTS \"loadedshp\" "
				      "(\"gid\" serial PRIMARY KEY,\n"
				      "\"the_geom\" geometry(POINT,0));"));
	CU_ASSERT_PTR_NULL(strstr(header, "AddGeometryColumn"));
	CU_ASSERT_PTR_NULL(strstr(header, "ALTER TABLE"));

	free(header);
	ShpLoaderDestroy(loader_state);
	free(loader_config->encoding);
	free(loader_config);
}

void
test_ShpLoaderGetSQLFooter_if_not_exists_index_modifier(void)
{
	char *footer = NULL;

	loader_config = (SHPLOADERCONFIG *)calloc(1, sizeof(SHPLOADERCONFIG));
	set_loader_config_defaults(loader_config);
	loader_config->table = "loadedshp";
	loader_config->geo_col = "the_geom";
	loader_config->actions.create_index = LOADER_CREATE_IF_NOT_EXISTS;
	loader_config->actions.create_index_set = 1;

	loader_state = ShpLoaderCreate(loader_config);
	CU_ASSERT_EQUAL(ShpLoaderGetSQLFooter(loader_state, &footer), SHPLOADEROK);
	CU_ASSERT_PTR_NOT_NULL_FATAL(footer);
	CU_ASSERT_PTR_NOT_NULL(strstr(footer, "CREATE INDEX IF NOT EXISTS \"loadedshp_the_geom_gist\""));

	free(footer);
	ShpLoaderDestroy(loader_state);
	free(loader_config->encoding);
	free(loader_config);
}

void
test_ShpLoaderFIDColumnSQL(void)
{
	SHPLOADERCONFIG config;
	SHPLOADERSTATE *state;
	char *header = NULL;

	set_loader_config_defaults(&config);
	config.table = "loadedshp";
	config.readshape = 0;

	state = ShpLoaderCreate(&config);
	CU_ASSERT_EQUAL_FATAL(ShpLoaderGetSQLHeader(state, &header), SHPLOADEROK);
	CU_ASSERT_PTR_NOT_NULL_FATAL(header);
	CU_ASSERT_PTR_NOT_NULL(strstr(header, "CREATE TABLE \"loadedshp\" (\"gid\" serial"));
	CU_ASSERT_PTR_NOT_NULL(strstr(header, "ADD PRIMARY KEY (\"gid\")"));
	free(header);
	header = NULL;
	ShpLoaderDestroy(state);

	config.fid_col = "fid";
	state = ShpLoaderCreate(&config);
	CU_ASSERT_EQUAL_FATAL(ShpLoaderGetSQLHeader(state, &header), SHPLOADEROK);
	CU_ASSERT_PTR_NOT_NULL_FATAL(header);
	CU_ASSERT_PTR_NOT_NULL(strstr(header, "CREATE TABLE \"loadedshp\" (\"fid\" serial"));
	CU_ASSERT_PTR_NOT_NULL(strstr(header, "ADD PRIMARY KEY (\"fid\")"));
	free(header);
	ShpLoaderDestroy(state);

	free(config.encoding);
}

void
test_ShpLoaderRejectsInvalidFIDColumn(void)
{
	SHPLOADERCONFIG config;
	SHPLOADERSTATE *state;
	char *header = NULL;

	set_loader_config_defaults(&config);
	config.table = "loadedshp";
	config.readshape = 0;
	config.fid_col = "bad\"fid";

	state = ShpLoaderCreate(&config);
	CU_ASSERT_EQUAL(ShpLoaderGetSQLHeader(state, &header), SHPLOADERERR);
	CU_ASSERT_PTR_NULL(header);
	CU_ASSERT_PTR_NOT_NULL(strstr(state->message, "Invalid feature id column name"));
	ShpLoaderDestroy(state);

	config.fid_col = "ctid";
	state = ShpLoaderCreate(&config);
	CU_ASSERT_EQUAL(ShpLoaderGetSQLHeader(state, &header), SHPLOADERERR);
	CU_ASSERT_PTR_NULL(header);
	CU_ASSERT_PTR_NOT_NULL(strstr(state->message, "Invalid feature id column name"));
	ShpLoaderDestroy(state);

	free(config.encoding);
}

void
test_ShpLoaderZipInput(void)
{
	int ret;
	SHPLOADERCONFIG config1, config2;
	SHPLOADERSTATE *state;

	memset(&config1, 0, sizeof(config1));
	set_loader_config_defaults(&config1);
#ifdef HAVE_SHP2PGSQL_ZIP
	/* Point.shp, .shx and .dbf in a subdirectory, with uppercase extensions. */
	config1.shp_file = "point.ZIP";
	state = ShpLoaderCreate(&config1);
	ret = ShpLoaderOpenShape(state);
	CU_ASSERT_EQUAL_FATAL(ret, SHPLOADEROK);
	CU_ASSERT_EQUAL(ShpLoaderGetRecordCount(state), 3);
	CU_ASSERT_EQUAL(DBFGetRecordCount(state->hDBFHandle), 3);
	CU_ASSERT_STRING_EQUAL(DBFReadStringAttribute(state->hDBFHandle, 1, 0), "second");
	CU_ASSERT_EQUAL(state->shpfiletype, SHPT_POINT);
	{
		SHPObject *point = SHPReadObject(state->hSHPHandle, 1);
		CU_ASSERT_PTR_NOT_NULL_FATAL(point);
		CU_ASSERT_EQUAL(point->padfX[0], 9);
		CU_ASSERT_EQUAL(point->padfY[0], -1);
		SHPDestroyObject(point);
	}
#else
	config1.shp_file = "fixtures/parcel.ZIP";
	state = ShpLoaderCreate(&config1);
	ret = ShpLoaderOpenShape(state);
	CU_ASSERT_EQUAL(ret, SHPLOADERERR);
	CU_ASSERT_PTR_NOT_NULL(strstr(state->message, "does not read .zip archives"));
#endif
	ShpLoaderDestroy(state);
	free(config1.encoding);

	memset(&config2, 0, sizeof(config2));
	set_loader_config_defaults(&config2);
	config2.shp_file = "fixtures.zip/parcel";
	config2.readshape = 0;
	state = ShpLoaderCreate(&config2);
	ret = ShpLoaderOpenShape(state);
	CU_ASSERT_EQUAL(ret, SHPLOADERERR);
	CU_ASSERT_PTR_NOT_NULL(strstr(state->message, "dbf file (.dbf)"));
	ShpLoaderDestroy(state);
	free(config2.encoding);
}

static void
test_ShpLoaderSimpleLineParts(void)
{
	const struct {
		int parts;
		int status;
		const char *message;
	} cases[] = {
	    {0, SHPLOADERERR, "Line has 0 parts. The -S switch requires exactly one."},
	    {1, SHPLOADEROK, ""},
	    {2, SHPLOADERERR, "Line has 2 parts. The -S switch requires exactly one."},
	};
	SHPLOADERCONFIG config = {.simple_geometries = 1, .use_wkt = 1};
	int starts[] = {0, 2};
	double x[] = {0, 1, 2, 3};
	double y[] = {0, 1, 0, 1};

	for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		SHPLOADERSTATE state = {.config = &config, .from_srid = SRID_UNKNOWN};
		SHPObject object = {.nSHPType = SHPT_ARC,
				    .nParts = cases[i].parts,
				    .panPartStart = starts,
				    .nVertices = 2 * cases[i].parts,
				    .padfX = x,
				    .padfY = y};
		char *geometry = NULL;

		CU_ASSERT_EQUAL(GenerateLineStringGeometry(&state, &object, &geometry), cases[i].status);
		CU_ASSERT_STRING_EQUAL(state.message, cases[i].message);
		if (cases[i].status == SHPLOADEROK)
		{
			CU_ASSERT_PTR_NOT_NULL_FATAL(geometry);
			CU_ASSERT_STRING_EQUAL(geometry, "LINESTRING(0 0,1 1)");
		}
		else
			CU_ASSERT_PTR_NULL(geometry);
		free(geometry);
	}
}

static void
test_ShpLoaderDuplicateMappedFieldName(void)
{
	const struct {
		char *map_file;
		const char *first_name;
		const char *second_name;
	} cases[] = {
	    {"../../regress/loader/FIDColumn-duplicate.map",
	     "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
	     "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa__1"},
	    {"../../regress/loader/FIDColumn-duplicate-utf8.map",
	     "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\xc3\xa9"
	     "aa",
	     "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa__1"},
	};

	for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		SHPLOADERCONFIG config;
		SHPLOADERSTATE *state;
		set_loader_config_defaults(&config);
		config.quoteidentifiers = 1;
		config.readshape = 0;
		config.shp_file = "../../regress/loader/FIDColumn";
		config.column_map_filename = cases[i].map_file;
		state = ShpLoaderCreate(&config);
		CU_ASSERT_NOT_EQUAL_FATAL(ShpLoaderOpenShape(state), SHPLOADERERR);
		CU_ASSERT_FATAL(state->num_fields >= 2);
		CU_ASSERT_STRING_EQUAL(state->field_names[0], cases[i].first_name);
		CU_ASSERT_STRING_EQUAL(state->field_names[1], cases[i].second_name);
		ShpLoaderDestroy(state);
		free(config.encoding);
	}
}

void
test_ShpLoaderTopoGeometryDefaults(void)
{
	SHPLOADERCONFIG *config = (SHPLOADERCONFIG *)calloc(1, sizeof(SHPLOADERCONFIG));
	SHPLOADERSTATE *state;

	CU_ASSERT_PTR_NOT_NULL_FATAL(config);
	set_loader_config_defaults(config);
	CU_ASSERT_PTR_NOT_NULL_FATAL(config->encoding);
	config->topology = strdup("city_topo");
	CU_ASSERT_PTR_NOT_NULL_FATAL(config->topology);
	state = ShpLoaderCreate(config);
	CU_ASSERT_PTR_NOT_NULL_FATAL(state);

	CU_ASSERT_STRING_EQUAL(state->geo_col, TOPOGEOMETRY_DEFAULT);

	ShpLoaderDestroy(state);
	free_loader_config(config);
}

void
test_ShpLoaderTopoGeometrySQLHeader(void)
{
	char *header = NULL;
	SHPLOADERCONFIG *config = make_topogeometry_config();
	SHPLOADERSTATE *state;

	CU_ASSERT_PTR_NOT_NULL_FATAL(config);
	state = make_topogeometry_state(config);
	CU_ASSERT_PTR_NOT_NULL_FATAL(state);
	CU_ASSERT_EQUAL(ShpLoaderGetSQLHeader(state, &header), SHPLOADEROK);
	CU_ASSERT_PTR_NOT_NULL(strstr(header, "CREATE TABLE \"public\".\"blocks\" (\"gid\" serial);"));
	CU_ASSERT_PTR_NOT_NULL(strstr(
	    header,
	    "SELECT topology.AddTopoGeometryColumn('city_topo', '\"public\".\"blocks\"'::regclass, 'topogeom', NULL, 'POLYGON');"));
	CU_ASSERT_PTR_NULL(strstr(header, "AddGeometryColumn"));
	CU_ASSERT_PTR_NULL(strstr(header, "geometry(POLYGON"));

	free(header);
	ShpLoaderDestroy(state);
	free_loader_config(config);
}

void
test_ShpLoaderTopoGeometryIfNotExistsSQLHeader(void)
{
	char *header = NULL;
	SHPLOADERCONFIG *config = make_topogeometry_config();
	SHPLOADERSTATE *state;

	CU_ASSERT_PTR_NOT_NULL_FATAL(config);
	config->actions.if_not_exists = 1;
	state = make_topogeometry_state(config);
	CU_ASSERT_PTR_NOT_NULL_FATAL(state);

	CU_ASSERT_EQUAL(ShpLoaderGetSQLHeader(state, &header), SHPLOADEROK);
	CU_ASSERT_PTR_NOT_NULL(strstr(header, "CREATE TABLE IF NOT EXISTS \"public\".\"blocks\""));
	CU_ASSERT_PTR_NOT_NULL(strstr(
	    header,
	    "DO 'BEGIN\n  IF topology.FindLayer(''\"public\".\"blocks\"''::regclass, ''topogeom''::name) IS NULL THEN"));
	CU_ASSERT_PTR_NOT_NULL(strstr(
	    header,
	    "PERFORM topology.AddTopoGeometryColumn(''city_topo'', ''\"public\".\"blocks\"''::regclass, ''topogeom'', NULL, ''POLYGON'');"));
	CU_ASSERT_PTR_NOT_NULL(strstr(header, "PERFORM set_config(''shp2pgsql.topogeometry_layer_id'', '''', false);"));
	CU_ASSERT_PTR_NOT_NULL(
	    strstr(header, "PERFORM set_config(''shp2pgsql.topogeometry_layer_id'', lyr.layer_id::text, false);"));
	CU_ASSERT_PTR_NULL(strstr(header, "pg_temp.shp2pgsql_topogeometry_layer_id"));
	CU_ASSERT_PTR_NULL(strstr(header, "DO $$"));

	free(header);
	ShpLoaderDestroy(state);
	free_loader_config(config);
}

void
test_ShpLoaderTopoGeometrySQLDrop(void)
{
	char *header = NULL;
	SHPLOADERCONFIG *config = make_topogeometry_config();
	SHPLOADERSTATE *state;

	CU_ASSERT_PTR_NOT_NULL_FATAL(config);
	config->actions.mode = 'd';
	state = make_topogeometry_state(config);
	CU_ASSERT_PTR_NOT_NULL_FATAL(state);

	CU_ASSERT_EQUAL(ShpLoaderGetSQLHeader(state, &header), SHPLOADEROK);
	CU_ASSERT_PTR_NOT_NULL(strstr(header, "DO 'DECLARE"));
	CU_ASSERT_PTR_NOT_NULL(strstr(header, "target_table regclass := to_regclass(''\"public\".\"blocks\"'');"));
	CU_ASSERT_PTR_NOT_NULL(strstr(header, "schema_name = target_schema AND table_name = target_name"));
	CU_ASSERT_PTR_NOT_NULL(strstr(
	    header,
	    "PERFORM topology.DropTopoGeometryColumn(target_schema::varchar, target_name::varchar, lyr.feature_column);"));
	CU_ASSERT_PTR_NULL(strstr(header, "AND feature_column = ''topogeom''"));
	CU_ASSERT_PTR_NULL(strstr(header, "DO $$"));
	CU_ASSERT_PTR_NOT_NULL(strstr(header, "DROP TABLE IF EXISTS \"public\".\"blocks\";"));

	free(header);
	ShpLoaderDestroy(state);
	free_loader_config(config);
}

void
test_ShpLoaderTopoGeometrySQLAppend(void)
{
	char *header = NULL;
	SHPLOADERCONFIG *config = make_topogeometry_config();
	SHPLOADERSTATE *state;

	CU_ASSERT_PTR_NOT_NULL_FATAL(config);
	config->actions.mode = 'a';
	state = make_topogeometry_state(config);
	CU_ASSERT_PTR_NOT_NULL_FATAL(state);

	CU_ASSERT_EQUAL(ShpLoaderGetSQLHeader(state, &header), SHPLOADEROK);
	CU_ASSERT_PTR_NOT_NULL(strstr(header, "toponame name := ''city_topo'';"));
	CU_ASSERT_PTR_NOT_NULL(strstr(header, "tab regclass := ''\"public\".\"blocks\"''::regclass;"));
	CU_ASSERT_PTR_NOT_NULL(strstr(header, "col name := ''topogeom'';"));
	CU_ASSERT_PTR_NOT_NULL(strstr(header, "topoid := topology.GetTopologyID(toponame::varchar);"));
	CU_ASSERT_PTR_NOT_NULL(strstr(header, "lyr := topology.FindLayer(tab, col);"));
	CU_ASSERT_PTR_NOT_NULL(
	    strstr(header, "RAISE EXCEPTION ''TopoGeometry column %.% is not registered in topology.layer''"));
	CU_ASSERT_PTR_NOT_NULL(strstr(header, "IF lyr.topology_id != topoid THEN"));
	CU_ASSERT_PTR_NOT_NULL(
	    strstr(header, "PERFORM set_config(''shp2pgsql.topogeometry_layer_id'', lyr.layer_id::text, false);"));
	CU_ASSERT_PTR_NULL(strstr(header, "pg_temp.shp2pgsql_topogeometry_layer_id"));
	CU_ASSERT_PTR_NULL(strstr(header, "DO $$"));
	CU_ASSERT_PTR_NULL(strstr(header, "CREATE TABLE"));
	CU_ASSERT_PTR_NULL(strstr(header, "AddTopoGeometryColumn"));

	free(header);
	ShpLoaderDestroy(state);
	free_loader_config(config);
}

void
test_ShpLoaderTopoGeometrySQLAppendRow(void)
{
	char *record = NULL;
	SHPLOADERCONFIG *config = make_topogeometry_config();
	SHPLOADERSTATE *state;

	CU_ASSERT_PTR_NOT_NULL_FATAL(config);
	config->actions.mode = 'a';
	config->shp_file = loader_fixture_path("ReprojectPts");
	CU_ASSERT_PTR_NOT_NULL_FATAL(config->shp_file);
	state = ShpLoaderCreate(config);
	CU_ASSERT_PTR_NOT_NULL_FATAL(state);

	CU_ASSERT_EQUAL(ShpLoaderOpenShape(state), SHPLOADEROK);
	CU_ASSERT_EQUAL(ShpLoaderGenerateSQLRowStatement(state, 0, &record), SHPLOADEROK);
	CU_ASSERT_PTR_NOT_NULL(strstr(record, "topology.toTopoGeom("));
	CU_ASSERT_PTR_NOT_NULL(
	    strstr(record, "'city_topo', current_setting('shp2pgsql.topogeometry_layer_id')::integer)"));
	CU_ASSERT_PTR_NULL(strstr(record, "pg_temp.shp2pgsql_topogeometry_layer_id"));
	CU_ASSERT_PTR_NULL(strstr(record, "layer_id(topology.FindLayer"));

	free(record);
	ShpLoaderDestroy(state);
	free_loader_config(config);
}

void
test_ShpLoaderTopoGeometryLineFeatureType(void)
{
	char *header = NULL;
	SHPLOADERCONFIG *config = make_topogeometry_config();
	SHPLOADERSTATE *state;

	CU_ASSERT_PTR_NOT_NULL_FATAL(config);
	config->shp_file = loader_fixture_path("Arc");
	CU_ASSERT_PTR_NOT_NULL_FATAL(config->shp_file);
	state = ShpLoaderCreate(config);
	CU_ASSERT_PTR_NOT_NULL_FATAL(state);

	CU_ASSERT_EQUAL(ShpLoaderOpenShape(state), SHPLOADEROK);
	CU_ASSERT_STRING_EQUAL(state->pgtype, "MULTILINE");
	CU_ASSERT_EQUAL(ShpLoaderGetSQLHeader(state, &header), SHPLOADEROK);
	CU_ASSERT_PTR_NOT_NULL(strstr(
	    header,
	    "SELECT topology.AddTopoGeometryColumn('city_topo', '\"public\".\"blocks\"'::regclass, 'topogeom', NULL, 'MULTILINE');"));

	free(header);
	ShpLoaderDestroy(state);
	free_loader_config(config);
}

void
test_ShpLoaderTopoGeometryMOnlyReject(void)
{
	SHPLOADERCONFIG *config = make_topogeometry_config();
	SHPLOADERSTATE *state;

	CU_ASSERT_PTR_NOT_NULL_FATAL(config);
	config->force_output = FORCE_OUTPUT_3DM;
	config->shp_file = loader_fixture_path("PointM");
	CU_ASSERT_PTR_NOT_NULL_FATAL(config->shp_file);
	state = ShpLoaderCreate(config);
	CU_ASSERT_PTR_NOT_NULL_FATAL(state);

	CU_ASSERT_EQUAL(ShpLoaderOpenShape(state), SHPLOADERERR);
	CU_ASSERT_PTR_NOT_NULL(strstr(
	    state->message,
	    "Topology loading does not support M dimension; use -t 2D or -t 3DZ to drop the measure dimension."));

	ShpLoaderDestroy(state);
	free_loader_config(config);

	config = make_topogeometry_config();
	CU_ASSERT_PTR_NOT_NULL_FATAL(config);
	config->shp_file = loader_fixture_path("PointZ");
	CU_ASSERT_PTR_NOT_NULL_FATAL(config->shp_file);
	state = ShpLoaderCreate(config);
	CU_ASSERT_PTR_NOT_NULL_FATAL(state);

	CU_ASSERT_EQUAL(ShpLoaderOpenShape(state), SHPLOADERERR);
	CU_ASSERT_PTR_NOT_NULL(strstr(
	    state->message,
	    "Topology loading does not support M dimension; use -t 2D or -t 3DZ to drop the measure dimension."));

	ShpLoaderDestroy(state);
	free_loader_config(config);

	config = make_topogeometry_config();
	CU_ASSERT_PTR_NOT_NULL_FATAL(config);
	config->force_output = FORCE_OUTPUT_3DZ;
	config->shp_file = loader_fixture_path("PointZ");
	CU_ASSERT_PTR_NOT_NULL_FATAL(config->shp_file);
	state = ShpLoaderCreate(config);
	CU_ASSERT_PTR_NOT_NULL_FATAL(state);

	CU_ASSERT_EQUAL(ShpLoaderOpenShape(state), SHPLOADEROK);
	CU_ASSERT_EQUAL(state->has_z, 1);
	CU_ASSERT_EQUAL(state->has_m, 0);

	ShpLoaderDestroy(state);
	free_loader_config(config);
}

void
test_ShpLoaderTopoGeometryRejectsDBFOnlyFallback(void)
{
	SHPLOADERCONFIG *config = make_topogeometry_config();
	SHPLOADERSTATE *state;

	CU_ASSERT_PTR_NOT_NULL_FATAL(config);
	config->shp_file = loader_fixture_base_path("CharNoWidth", ".dbf");
	CU_ASSERT_PTR_NOT_NULL_FATAL(config->shp_file);
	state = ShpLoaderCreate(config);
	CU_ASSERT_PTR_NOT_NULL_FATAL(state);

	CU_ASSERT_EQUAL(ShpLoaderOpenShape(state), SHPLOADERERR);
	CU_ASSERT_PTR_NOT_NULL(strstr(state->message, "topology loading requires readable shape"));
	CU_ASSERT_EQUAL(config->readshape, 1);

	ShpLoaderDestroy(state);
	free_loader_config(config);
}

void
test_ShpLoaderTopoGeometrySQLFooter(void)
{
	char *footer = NULL;
	SHPLOADERCONFIG *config = make_topogeometry_config();
	SHPLOADERSTATE *state;

	CU_ASSERT_PTR_NOT_NULL_FATAL(config);
	config->actions.create_index = LOADER_CREATE_ALWAYS;
	config->actions.create_index_set = 1;
	config->createindex = LOADER_CREATE_ALWAYS;
	state = make_topogeometry_state(config);
	CU_ASSERT_PTR_NOT_NULL_FATAL(state);

	CU_ASSERT_EQUAL(ShpLoaderGetSQLFooter(state, &footer), SHPLOADEROK);
	CU_ASSERT_PTR_NULL(strstr(footer, "USING GIST"));
	CU_ASSERT_PTR_NOT_NULL(strstr(footer, "ANALYZE \"public\".\"blocks\";"));

	free(footer);
	ShpLoaderDestroy(state);
	free_loader_config(config);
}

void
test_ShpLoaderTopoGeometryDollarSignEscaping(void)
{
	char *header = NULL;
	SHPLOADERCONFIG *config = make_topogeometry_config();
	SHPLOADERSTATE *state;

	CU_ASSERT_PTR_NOT_NULL_FATAL(config);
	free(config->topology);
	free(config->schema);
	free(config->table);
	free(config->geo_col);
	config->topology = strdup("city$$topo");
	config->schema = strdup("s$$1");
	config->table = strdup("t$$1");
	config->geo_col = strdup("g$$1");
	config->actions.mode = 'd';
	config->actions.if_not_exists = 1;
	CU_ASSERT_FATAL(config->topology && config->schema && config->table && config->geo_col);

	state = make_topogeometry_state(config);
	CU_ASSERT_PTR_NOT_NULL_FATAL(state);

	CU_ASSERT_EQUAL_FATAL(ShpLoaderGetSQLHeader(state, &header), SHPLOADEROK);
	CU_ASSERT_PTR_NULL(strstr(header, "DO $$"));
	CU_ASSERT_PTR_NOT_NULL(strstr(header, "to_regclass(''\"s$$1\".\"t$$1\"'')"));
	CU_ASSERT_PTR_NOT_NULL(strstr(
	    header,
	    "PERFORM topology.AddTopoGeometryColumn(''city$$topo'', ''\"s$$1\".\"t$$1\"''::regclass, ''g$$1'', NULL, ''POLYGON'');"));
	CU_ASSERT_PTR_NOT_NULL(strstr(header, "toponame name := ''city$$topo'';"));
	CU_ASSERT_PTR_NOT_NULL(strstr(header, "tab regclass := ''\"s$$1\".\"t$$1\"''::regclass;"));
	CU_ASSERT_PTR_NOT_NULL(strstr(header, "col name := ''g$$1'';"));
	CU_ASSERT_PTR_NOT_NULL(
	    strstr(header, "PERFORM set_config(''shp2pgsql.topogeometry_layer_id'', lyr.layer_id::text, false);"));

	free(header);
	ShpLoaderDestroy(state);
	free_loader_config(config);
}

void
test_ShpLoaderTopoGeometryQuotedColumnAndEscaping(void)
{
	char *header = NULL;
	char *record = NULL;
	SHPLOADERCONFIG *config = make_topogeometry_config();
	SHPLOADERSTATE *state;

	CU_ASSERT_PTR_NOT_NULL_FATAL(config);
	free(config->topology);
	free(config->schema);
	free(config->table);
	free(config->geo_col);
	config->topology = strdup("city'topo");
	config->schema = strdup("o'reilly");
	config->table = strdup("blk's");
	config->geo_col = strdup("My\"Topo");
	config->shp_file = loader_fixture_path("ReprojectPts");
	CU_ASSERT_FATAL(config->topology && config->schema && config->table && config->geo_col && config->shp_file);

	state = ShpLoaderCreate(config);
	CU_ASSERT_PTR_NOT_NULL_FATAL(state);
	CU_ASSERT_EQUAL_FATAL(ShpLoaderOpenShape(state), SHPLOADEROK);

	CU_ASSERT_EQUAL_FATAL(ShpLoaderGetSQLHeader(state, &header), SHPLOADEROK);
	CU_ASSERT_PTR_NOT_NULL(strstr(
	    header,
	    "SELECT topology.AddTopoGeometryColumn('city''topo', '\"o''reilly\".\"blk''s\"'::regclass, 'My\"Topo', NULL, 'MULTIPOINT');"));
	CU_ASSERT_PTR_NOT_NULL(strstr(header, "toponame name := ''city''''topo'';"));
	CU_ASSERT_PTR_NOT_NULL(strstr(header, "tab regclass := ''\"o''''reilly\".\"blk''''s\"''::regclass;"));
	CU_ASSERT_PTR_NOT_NULL(strstr(header, "col name := ''My\"Topo'';"));

	CU_ASSERT_EQUAL_FATAL(ShpLoaderGenerateSQLRowStatement(state, 0, &record), SHPLOADEROK);
	CU_ASSERT_PTR_NOT_NULL(strstr(record, "INSERT INTO \"o'reilly\".\"blk's\" (\"My\"\"Topo\") VALUES ("));
	CU_ASSERT_PTR_NOT_NULL(
	    strstr(record, "'city''topo', current_setting('shp2pgsql.topogeometry_layer_id')::integer)"));

	free(header);
	free(record);
	ShpLoaderDestroy(state);
	free_loader_config(config);
}

void
test_ShpLoaderTopoGeometryPrepareReprojectSimple(void)
{
	char *header = NULL;
	char *record = NULL;
	SHPLOADERCONFIG *config = make_topogeometry_config();
	SHPLOADERSTATE *state;

	CU_ASSERT_PTR_NOT_NULL_FATAL(config);
	config->actions.mode = 'p';
	config->shp_sr_id = 3857;
	config->sr_id = 4326;
	config->use_wkt = 1;
	config->simple_geometries = 1;
	config->shp_file = loader_fixture_path("Arc");
	CU_ASSERT_PTR_NOT_NULL_FATAL(config->shp_file);

	state = ShpLoaderCreate(config);
	CU_ASSERT_PTR_NOT_NULL_FATAL(state);
	CU_ASSERT_EQUAL_FATAL(ShpLoaderOpenShape(state), SHPLOADEROK);
	CU_ASSERT_STRING_EQUAL(state->pgtype, "LINE");

	CU_ASSERT_EQUAL_FATAL(ShpLoaderGetSQLHeader(state, &header), SHPLOADEROK);
	CU_ASSERT_PTR_NOT_NULL(strstr(
	    header,
	    "SELECT topology.AddTopoGeometryColumn('city_topo', '\"public\".\"blocks\"'::regclass, 'topogeom', NULL, 'LINE');"));
	CU_ASSERT_PTR_NULL(strstr(header, "shp2pgsql.topogeometry_layer_id"));

	free(header);
	ShpLoaderDestroy(state);
	free_loader_config(config);

	config = make_topogeometry_config();
	CU_ASSERT_PTR_NOT_NULL_FATAL(config);
	config->actions.mode = 'c';
	config->shp_sr_id = 3857;
	config->sr_id = 4326;
	config->use_wkt = 1;
	config->shp_file = loader_fixture_path("ReprojectPts");
	CU_ASSERT_PTR_NOT_NULL_FATAL(config->shp_file);

	state = ShpLoaderCreate(config);
	CU_ASSERT_PTR_NOT_NULL_FATAL(state);
	CU_ASSERT_EQUAL_FATAL(ShpLoaderOpenShape(state), SHPLOADEROK);
	CU_ASSERT_EQUAL_FATAL(ShpLoaderGenerateSQLRowStatement(state, 0, &record), SHPLOADEROK);
	CU_ASSERT_PTR_NOT_NULL(strstr(record, "topology.toTopoGeom(ST_Transform('SRID=3857;MULTIPOINT("));
	CU_ASSERT_PTR_NOT_NULL(strstr(
	    record, "::geometry, 4326), 'city_topo', current_setting('shp2pgsql.topogeometry_layer_id')::integer)"));

	free(record);
	ShpLoaderDestroy(state);
	free_loader_config(config);
}

void
test_ShpLoaderTopoGeometryEmptyColumnReject(void)
{
	SHPLOADERCONFIG *config = make_topogeometry_config();
	SHPLOADERSTATE *state;

	CU_ASSERT_PTR_NOT_NULL_FATAL(config);
	free(config->geo_col);
	config->geo_col = strdup("");
	CU_ASSERT_PTR_NOT_NULL_FATAL(config->geo_col);
	config->shp_file = loader_fixture_path("Arc");
	CU_ASSERT_PTR_NOT_NULL_FATAL(config->shp_file);

	state = ShpLoaderCreate(config);
	CU_ASSERT_PTR_NOT_NULL_FATAL(state);
	CU_ASSERT_EQUAL(ShpLoaderOpenShape(state), SHPLOADERERR);
	CU_ASSERT_PTR_NOT_NULL(strstr(state->message, "non-empty TopoGeometry column"));

	ShpLoaderDestroy(state);
	free_loader_config(config);
}

/*
 * The .shx says the only record is 8 bytes longer than the .shp holds, which
 * SHPReadObject() tolerates. The record is then too short for the POINTZ it
 * claims to be, so it must be rejected and not read past the bytes on disk.
 */
static const char *
cu_test_tmpdir(void)
{
	const char *dir = getenv("TMPDIR");
	if (!dir || !dir[0])
		dir = getenv("TEMP");
	if (!dir || !dir[0])
		dir = getenv("TMP");
	return (dir && dir[0]) ? dir : "/tmp";
}

static void
test_SHPReadObjectShxLongerThanShp(void)
{
	char base[512];
	char path[sizeof(base) + 4];
	unsigned char header[100] = {0};
	/* big-endian: record 1, 10 words; little-endian: type 11 (POINTZ), x = 1, y = 2 */
	static const unsigned char record[28] = {0, 0, 0, 1, 0, 0, 0, 10, 11, 0, 0, 0, 0,    0,
						 0, 0, 0, 0, 0xf0, 0x3f, 0, 0, 0, 0, 0, 0, 0, 0x40};
	/* big-endian: offset 50 words, 14 words instead of 10 */
	static const unsigned char index[8] = {0, 0, 0, 50, 0, 0, 0, 14};
	SHPHandle shp;
	FILE *f;
	int fd;
	int n = snprintf(base, sizeof(base), "%s/cu_shxlen_XXXXXX", cu_test_tmpdir());
	if (n < 0 || (size_t)n >= sizeof(base))
	{
		CU_FAIL("temp path too long");
		return;
	}
	fd = mkstemp(base);

	CU_ASSERT_FATAL(fd >= 0);
	close(fd);

	header[2] = 0x27; /* file code 9994, big-endian */
	header[3] = 0x0a;
	header[28] = 0xe8; /* version 1000, little-endian */
	header[29] = 0x03;
	header[32] = 11; /* POINTZ */

	header[27] = (sizeof(header) + sizeof(record)) / 2;
	snprintf(path, sizeof(path), "%s.shp", base);
	f = fopen(path, "wb");
	CU_ASSERT_PTR_NOT_NULL(f);
	if (f)
	{
		CU_ASSERT_EQUAL(fwrite(header, 1, sizeof(header), f), sizeof(header));
		CU_ASSERT_EQUAL(fwrite(record, 1, sizeof(record), f), sizeof(record));
		CU_ASSERT_EQUAL(fclose(f), 0);
	}

	header[27] = (sizeof(header) + sizeof(index)) / 2;
	snprintf(path, sizeof(path), "%s.shx", base);
	f = fopen(path, "wb");
	CU_ASSERT_PTR_NOT_NULL(f);
	if (f)
	{
		CU_ASSERT_EQUAL(fwrite(header, 1, sizeof(header), f), sizeof(header));
		CU_ASSERT_EQUAL(fwrite(index, 1, sizeof(index), f), sizeof(index));
		CU_ASSERT_EQUAL(fclose(f), 0);
	}

	shp = SHPOpen(base, "rb");
	CU_ASSERT_PTR_NOT_NULL(shp);
	if (shp)
	{
		SHPObject *obj = SHPReadObject(shp, 0);
		CU_ASSERT_PTR_NULL(obj);
		if (obj)
			SHPDestroyObject(obj);
		SHPClose(shp);
	}

	unlink(path);
	snprintf(path, sizeof(path), "%s.shp", base);
	unlink(path);
	unlink(base);

	/* Non-final complete 36-byte POINTZ (no M) with oversized .shx must not read
	 * into the following record header as an M value. */
	{
		static const unsigned char rec2[36] = {
		    0,  0, 0, 1, 0, 0, 0,    14,                     /* rec 1, 14 words (28 bytes content) */
		    11, 0, 0, 0, 0, 0, 0,    0,    0, 0, 0xf0, 0x3f, /* x = 1 */
		    0,  0, 0, 0, 0, 0, 0,    0x40,                   /* y = 2 */
		    0,  0, 0, 0, 0, 0, 0x08, 0x40                    /* z = 3 */
		};
		static const unsigned char rec2_b[36] = {
		    0,  0, 0, 2, 0, 0, 0,    14,                     /* rec 2, 14 words */
		    11, 0, 0, 0, 0, 0, 0,    0,    0, 0, 0x10, 0x40, /* x = 4 */
		    0,  0, 0, 0, 0, 0, 0x14, 0x40,                   /* y = 5 */
		    0,  0, 0, 0, 0, 0, 0x18, 0x40                    /* z = 6 */
		};
		/* rec 0: offset 50, oversized length 18 words; rec 1: offset 68, length 14 words */
		static const unsigned char idx2[16] = {0, 0, 0, 50, 0, 0, 0, 18, 0, 0, 0, 68, 0, 0, 0, 14};
		char base2[512];
		char path2[sizeof(base2) + 4];
		int fd2 = -1;
		int n2 = snprintf(base2, sizeof(base2), "%s/cu_shxlen2_XXXXXX", cu_test_tmpdir());
		if (n2 >= 0 && (size_t)n2 < sizeof(base2))
			fd2 = mkstemp(base2);
		CU_ASSERT(fd2 >= 0);
		if (fd2 >= 0)
		{
			close(fd2);
			header[27] = (sizeof(header) + sizeof(rec2) + sizeof(rec2_b)) / 2;
			snprintf(path2, sizeof(path2), "%s.shp", base2);
			f = fopen(path2, "wb");
			CU_ASSERT_PTR_NOT_NULL(f);
			if (f)
			{
				CU_ASSERT_EQUAL(fwrite(header, 1, sizeof(header), f), sizeof(header));
				CU_ASSERT_EQUAL(fwrite(rec2, 1, sizeof(rec2), f), sizeof(rec2));
				CU_ASSERT_EQUAL(fwrite(rec2_b, 1, sizeof(rec2_b), f), sizeof(rec2_b));
				CU_ASSERT_EQUAL(fclose(f), 0);
			}
			header[27] = (sizeof(header) + sizeof(idx2)) / 2;
			snprintf(path2, sizeof(path2), "%s.shx", base2);
			f = fopen(path2, "wb");
			CU_ASSERT_PTR_NOT_NULL(f);
			if (f)
			{
				CU_ASSERT_EQUAL(fwrite(header, 1, sizeof(header), f), sizeof(header));
				CU_ASSERT_EQUAL(fwrite(idx2, 1, sizeof(idx2), f), sizeof(idx2));
				CU_ASSERT_EQUAL(fclose(f), 0);
			}
			shp = SHPOpen(base2, "rb");
			CU_ASSERT_PTR_NOT_NULL(shp);
			if (shp)
			{
				SHPObject *obj0 = SHPReadObject(shp, 0);
				SHPObject *obj1 = SHPReadObject(shp, 1);
				CU_ASSERT_PTR_NOT_NULL(obj0);
				CU_ASSERT_PTR_NOT_NULL(obj1);
				if (obj0)
				{
					CU_ASSERT_EQUAL(obj0->bMeasureIsUsed, 0);
					SHPDestroyObject(obj0);
				}
				if (obj1)
				{
					CU_ASSERT_EQUAL(obj1->bMeasureIsUsed, 0);
					SHPDestroyObject(obj1);
				}
				SHPClose(shp);
			}
			unlink(path2);
			snprintf(path2, sizeof(path2), "%s.shp", base2);
			unlink(path2);
			unlink(base2);
		}
	}
}

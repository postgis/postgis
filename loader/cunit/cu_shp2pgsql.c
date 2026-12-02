/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 * Copyright 2010 LISAsoft Pty Ltd
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#include "cu_shp2pgsql.h"
#include "cu_tester.h"
#include "../shp2pgsql-core.h"
#include "../shapefil.h"
#include <string.h>
#include <unistd.h>

/* Test functions */
void test_ShpLoaderCreate(void);
void test_ShpLoaderDestroy(void);
static void test_ShpLoaderSimpleLineParts(void);
static void test_FindPolygonsOnePointInnerRing(void);
static void test_ShpLoaderDuplicateMappedFieldName(void);
extern int GeneratePolygonGeometry(SHPLOADERSTATE *, SHPObject *, char **);

SHPLOADERCONFIG *loader_config;
SHPLOADERSTATE *loader_state;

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
	    !CU_add_test(pSuite, "test_FindPolygonsOnePointInnerRing()", test_FindPolygonsOnePointInnerRing) ||
	    !CU_add_test(pSuite, "test_ShpLoaderDuplicateMappedFieldName()", test_ShpLoaderDuplicateMappedFieldName) ||
	    (NULL == CU_add_test(pSuite, "test_ShpLoaderDestroy()", test_ShpLoaderDestroy)))
	{
		CU_cleanup_registry();
		return NULL;
	}
	return pSuite;
}

/*
** The suite initialization function.
** Create any re-used objects.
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

void
test_ShpLoaderCreate(void)
{
	loader_config = (SHPLOADERCONFIG *)calloc(1, sizeof(SHPLOADERCONFIG));
	set_loader_config_defaults(loader_config);
	loader_state = ShpLoaderCreate(loader_config);
	CU_ASSERT_PTR_NOT_NULL(loader_state);
	CU_ASSERT_STRING_EQUAL(loader_state->config->encoding, ENCODING_DEFAULT);
}

void
test_ShpLoaderDestroy(void)
{
	ShpLoaderDestroy(loader_state);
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
		SHPObject object = {.nSHPType = SHPT_ARC, .nParts = cases[i].parts,
				    .panPartStart = starts, .nVertices = 2 * cases[i].parts,
				    .padfX = x, .padfY = y};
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
test_ShpLoaderDuplicateMappedFieldName(void)
{
	char tmpdir[] = "/tmp/postgis-loader-map-XXXXXX";
	char shape[256], map_path[256];
	const char *long_name = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
	SHPLOADERCONFIG config;
	SHPLOADERSTATE *state;
	DBFHandle dbf;
	FILE *map;

	CU_ASSERT_PTR_NOT_NULL_FATAL(mkdtemp(tmpdir));
	snprintf(shape, sizeof(shape), "%s/input", tmpdir);
	snprintf(map_path, sizeof(map_path), "%s/map.txt", tmpdir);
	dbf = DBFCreate(shape);
	CU_ASSERT_PTR_NOT_NULL_FATAL(dbf);
	CU_ASSERT_NOT_EQUAL_FATAL(DBFAddField(dbf, "FIELDONE", FTString, 8, 0), -1);
	CU_ASSERT_NOT_EQUAL_FATAL(DBFAddField(dbf, "FIELDTWO", FTString, 8, 0), -1);
	DBFClose(dbf);
	map = fopen(map_path, "w");
	CU_ASSERT_PTR_NOT_NULL_FATAL(map);
	fprintf(map, "%s FIELDONE\n%s FIELDTWO\n", long_name, long_name);
	fclose(map);

	set_loader_config_defaults(&config);
	config.quoteidentifiers = 1;
	config.readshape = 0;
	config.shp_file = shape;
	config.column_map_filename = map_path;
	state = ShpLoaderCreate(&config);
	CU_ASSERT_NOT_EQUAL_FATAL(ShpLoaderOpenShape(state), SHPLOADERERR);
	CU_ASSERT_EQUAL(state->num_fields, 2);
	CU_ASSERT_STRING_EQUAL(state->field_names[0], long_name);
	CU_ASSERT_STRING_EQUAL(state->field_names[1], "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa__1");
	ShpLoaderDestroy(state);
	free(config.encoding);
	unlink(map_path);
	char path[260];
	snprintf(path, sizeof(path), "%s.dbf", shape);
	unlink(path);
	rmdir(tmpdir);
}

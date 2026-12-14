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
#include <string.h>
#include <locale.h>
#include <ctype.h>
#include <unistd.h>

/* Test functions */
static void test_ShpLoaderSimpleLineParts(void);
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
	CU_ASSERT_PTR_NOT_NULL(loader_state);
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
	CU_ASSERT_PTR_NOT_NULL(header);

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
	CU_ASSERT_PTR_NOT_NULL(header);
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
	CU_ASSERT_PTR_NOT_NULL(footer);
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

	loader_config = (SHPLOADERCONFIG *)calloc(1, sizeof(SHPLOADERCONFIG));
	set_loader_config_defaults(loader_config);
#ifdef HAVE_SHP2PGSQL_ZIP
	/* Point.shp, .shx and .dbf in a subdirectory, with uppercase extensions. */
	loader_config->shp_file = "point.ZIP";
	loader_state = ShpLoaderCreate(loader_config);
	ret = ShpLoaderOpenShape(loader_state);
	CU_ASSERT_EQUAL_FATAL(ret, SHPLOADEROK);
	CU_ASSERT_EQUAL(ShpLoaderGetRecordCount(loader_state), 3);
	CU_ASSERT_EQUAL(DBFGetRecordCount(loader_state->hDBFHandle), 3);
	CU_ASSERT_STRING_EQUAL(DBFReadStringAttribute(loader_state->hDBFHandle, 1, 0), "second");
	CU_ASSERT_EQUAL(loader_state->shpfiletype, SHPT_POINT);
	{
		SHPObject *point = SHPReadObject(loader_state->hSHPHandle, 1);
		CU_ASSERT_PTR_NOT_NULL_FATAL(point);
		CU_ASSERT_EQUAL(point->padfX[0], 9);
		CU_ASSERT_EQUAL(point->padfY[0], -1);
		SHPDestroyObject(point);
	}
#else
	loader_config->shp_file = "fixtures/parcel.ZIP";
	loader_state = ShpLoaderCreate(loader_config);
	ret = ShpLoaderOpenShape(loader_state);
	CU_ASSERT_EQUAL(ret, SHPLOADERERR);
	CU_ASSERT_PTR_NOT_NULL(strstr(loader_state->message, "does not read .zip archives"));
#endif
	ShpLoaderDestroy(loader_state);
	free(loader_config->encoding);
	free(loader_config);

	loader_config = (SHPLOADERCONFIG *)calloc(1, sizeof(SHPLOADERCONFIG));
	set_loader_config_defaults(loader_config);
	loader_config->shp_file = "fixtures.zip/parcel";
	loader_config->readshape = 0;
	loader_state = ShpLoaderCreate(loader_config);
	ret = ShpLoaderOpenShape(loader_state);
	CU_ASSERT_EQUAL(ret, SHPLOADERERR);
	CU_ASSERT_PTR_NOT_NULL(strstr(loader_state->message, "dbf file (.dbf)"));
	ShpLoaderDestroy(loader_state);
	free(loader_config->encoding);
	free(loader_config);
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

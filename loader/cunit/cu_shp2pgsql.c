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

/* Test functions */
void test_ShpLoaderCreate(void);
void test_ShpLoaderDestroy(void);
static void test_ShpLoaderSimpleLineParts(void);
static void test_FindPolygonsOnePointInnerRing(void);
static void test_ShpLoaderDuplicateMappedFieldName(void);
static void test_SHPReadObjectShxLongerThanShp(void);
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
	    !CU_add_test(pSuite, "test_SHPReadObjectShxLongerThanShp()", test_SHPReadObjectShxLongerThanShp) ||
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

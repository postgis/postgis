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

#include "cu_pgsql2shp.h"
#include "cu_tester.h"
#include "../pgsql2shp-core.h"

/* Test functions */
void test_ShpDumperCreate(void);
void test_ShpDumperDestroy(void);
void test_ShpDumperConnectionStringPasswordEscaping(void);

SHPDUMPERCONFIG *dumper_config;
SHPDUMPERSTATE *dumper_state;

/*
** Called from test harness to register the tests in this file.
*/
CU_pSuite
register_pgsql2shp_suite(void)
{
	CU_pSuite pSuite;
	pSuite = CU_add_suite("Shapefile Loader File pgsql2shp Test", init_pgsql2shp_suite, clean_pgsql2shp_suite);
	if (NULL == pSuite)
	{
		CU_cleanup_registry();
		return NULL;
	}

	if ((!CU_add_test(pSuite, "test_ShpDumperCreate()", test_ShpDumperCreate)) ||
	    (!CU_add_test(pSuite, "test_ShpDumperDestroy()", test_ShpDumperDestroy)) ||
	    (!CU_add_test(pSuite,
			  "test_ShpDumperConnectionStringPasswordEscaping()",
			  test_ShpDumperConnectionStringPasswordEscaping)))
	{
		CU_cleanup_registry();
		return NULL;
	}
	return pSuite;
}

/*
** The suite initialization function.
** Create any reused objects.
*/
int
init_pgsql2shp_suite(void)
{
	return 0;
}

/*
** The suite cleanup function.
** Frees any global objects.
*/
int
clean_pgsql2shp_suite(void)
{
	return 0;
}

void
test_ShpDumperCreate(void)
{
	dumper_config = (SHPDUMPERCONFIG *)calloc(1, sizeof(SHPDUMPERCONFIG));
	set_dumper_config_defaults(dumper_config);
	dumper_state = ShpDumperCreate(dumper_config);
	CU_ASSERT_PTR_NOT_NULL_FATAL(dumper_state);
	CU_ASSERT_EQUAL(dumper_state->config->fetchsize, 100);
	CU_ASSERT_EQUAL(dumper_state->config->password_prompt, SHPDUMPER_PROMPT_AUTO);
	CU_ASSERT_PTR_NULL(dumper_state->fetchres);
	CU_ASSERT_PTR_NULL(dumper_state->dbf);
	CU_ASSERT_PTR_NULL(dumper_state->shp);
}

void
test_ShpDumperDestroy(void)
{
	ShpDumperDestroy(dumper_state);
}

void
test_ShpDumperConnectionStringPasswordEscaping(void)
{
	SHPDUMPERCONFIG config;
	char *connstring;
	char long_password[2049];

	set_dumper_config_defaults(&config);
	config.conn->database = "postgis";

	connstring = ShpDumperGetConnectionStringFromConn(config.conn);
	CU_ASSERT_PTR_NOT_NULL_FATAL(connstring);
	CU_ASSERT_PTR_NULL(strstr(connstring, "password="));
	free(connstring);

	config.conn->password = "";
	connstring = ShpDumperGetConnectionStringFromConn(config.conn);
	CU_ASSERT_PTR_NOT_NULL_FATAL(connstring);
	CU_ASSERT_PTR_NOT_NULL(strstr(connstring, " password=''"));
	free(connstring);

	config.conn->password = "pa'ss\\word";
	connstring = ShpDumperGetConnectionStringFromConn(config.conn);
	CU_ASSERT_PTR_NOT_NULL_FATAL(connstring);
	CU_ASSERT_PTR_NOT_NULL(strstr(connstring, " password='pa\\'ss\\\\word'"));
	free(connstring);

	memset(long_password, 'a', sizeof(long_password) - 1);
	long_password[0] = '\'';
	long_password[1024] = '\\';
	long_password[sizeof(long_password) - 1] = '\0';
	config.conn->password = long_password;
	connstring = ShpDumperGetConnectionStringFromConn(config.conn);
	CU_ASSERT_PTR_NOT_NULL_FATAL(connstring);
	CU_ASSERT_PTR_NOT_NULL(strstr(connstring, " password='\\'"));
	CU_ASSERT_TRUE(strlen(connstring) > 2050);
	free(connstring);

	free(config.conn);
}

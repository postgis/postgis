/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 * Copyright 2008 Paul Ramsey <pramsey@cleverelephant.ca>
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#include "CUnit/Basic.h"
#include "liblwgeom_internal.h"
#include "cu_tester.h"
#include "../postgis_config.h"

char cu_error_msg[MAX_CUNIT_ERROR_LENGTH + 1] = {0};

/* Internal funcs */
static void
cu_errorreporter(const char *fmt, va_list ap);

static void
cu_noticereporter(const char *fmt, va_list ap);

static void
cu_debuglogger(int level, const char *fmt, va_list ap);


/* ADD YOUR SUITE SETUP FUNCTION HERE (1 of 2) */
extern void print_suite_setup(void);
extern void algorithms_suite_setup(void);
extern void boundary_suite_setup(void);
extern void buildarea_suite_setup(void);
extern void clean_suite_setup(void);
extern void clip_by_rect_suite_setup(void);
extern void force_dims_suite_setup(void);
extern void force_sfs_suite_setup(void);
extern void geodetic_suite_setup(void);
extern void geos_suite_setup(void);
extern void geos_cluster_suite_setup(void);
extern void unionfind_suite_setup(void);
extern void homogenize_suite_setup(void);
extern void in_encoded_polyline_suite_setup(void);
extern void in_geojson_suite_setup(void);
extern void in_gml_suite_setup(void);
extern void in_kml_suite_setup(void);
extern void in_marc21_suite_setup(void);
extern void in_x3d_suite_setup(void);
extern void in_collada_suite_setup(void);
extern void iterator_suite_setup(void);
extern void twkb_in_suite_setup(void);
extern void gserialized1_suite_setup(void);
extern void gserialized2_suite_setup(void);
extern void lwstroke_suite_setup(void);
extern void measures_suite_setup(void);
extern void effectivearea_suite_setup(void);
extern void chaikin_suite_setup(void);
extern void catmullrom_suite_setup(void);
extern void filterm_suite_setup(void);
extern void minimum_bounding_circle_suite_setup(void);
extern void inscribed_rect_suite_setup(void);
extern void misc_suite_setup(void);
extern void node_suite_setup(void);
extern void out_encoded_polyline_suite_setup(void);
extern void out_geojson_suite_setup(void);
extern void out_gml_suite_setup(void);
extern void out_kml_suite_setup(void);
extern void out_svg_suite_setup(void);
extern void twkb_out_suite_setup(void);
extern void out_x3d_suite_setup(void);
extern void out_collada_suite_setup(void);
extern void out_marc21_suite_setup(void);
extern void ptarray_suite_setup(void);
#if HAVE_SFCGAL
extern void sfcgal_suite_setup(void);
#endif
extern void split_suite_setup(void);
extern void stringbuffer_suite_setup(void);
extern void tree_suite_setup(void);
extern void topo_suite_setup(void);
extern void topo_internal_suite_setup(void);
extern void topo_repair_suite_setup(void);
extern void topo_repair_patch_suite_setup(void);
extern void topo_tolerance_suite_setup(void);
extern void triangulate_suite_setup(void);
extern void varint_suite_setup(void);
extern void wkt_out_suite_setup(void);
extern void wkb_out_suite_setup(void);
extern void surface_suite_setup(void);
extern void wkb_in_suite_setup(void);
extern void wkt_in_suite_setup(void);
extern void wrapx_suite_setup(void);
extern void astro_suite_setup(void);
extern void remove_irrelevant_points_for_view_suite_setup(void);


/* AND ADD YOUR SUITE SETUP FUNCTION HERE (2 of 2) */
PG_SuiteSetup setupfuncs[] = {algorithms_suite_setup,
			      boundary_suite_setup,
			      buildarea_suite_setup,
			      clean_suite_setup,
			      clip_by_rect_suite_setup,
			      force_dims_suite_setup,
			      force_sfs_suite_setup,
			      geodetic_suite_setup,
			      geos_suite_setup,
			      geos_cluster_suite_setup,
			      unionfind_suite_setup,
			      homogenize_suite_setup,
			      in_encoded_polyline_suite_setup,
#if HAVE_LIBJSON
			      in_geojson_suite_setup,
#endif
			      in_gml_suite_setup,
			      in_kml_suite_setup,
			      in_marc21_suite_setup,
			      in_x3d_suite_setup,
			      in_collada_suite_setup,
			      iterator_suite_setup,
			      twkb_in_suite_setup,
			      gserialized1_suite_setup,
			      gserialized2_suite_setup,
			      lwstroke_suite_setup,
			      measures_suite_setup,
			      effectivearea_suite_setup,
			      chaikin_suite_setup,
			      catmullrom_suite_setup,
			      filterm_suite_setup,
			      minimum_bounding_circle_suite_setup,
			      inscribed_rect_suite_setup,
			      misc_suite_setup,
			      node_suite_setup,
			      out_encoded_polyline_suite_setup,
			      out_geojson_suite_setup,
			      out_gml_suite_setup,
			      out_kml_suite_setup,
			      out_svg_suite_setup,
			      out_x3d_suite_setup,
			      out_collada_suite_setup,
			      out_marc21_suite_setup,
			      ptarray_suite_setup,
			      print_suite_setup,
#if HAVE_SFCGAL
			      sfcgal_suite_setup,
#endif
			      split_suite_setup,
			      stringbuffer_suite_setup,
			      surface_suite_setup,
			      tree_suite_setup,
			      topo_suite_setup,
			      topo_internal_suite_setup,
			      topo_repair_suite_setup,
			      topo_repair_patch_suite_setup,
			      topo_tolerance_suite_setup,
			      triangulate_suite_setup,
			      twkb_out_suite_setup,
			      varint_suite_setup,
			      wkb_in_suite_setup,
			      wkb_out_suite_setup,
			      wkt_in_suite_setup,
			      wkt_out_suite_setup,
			      wrapx_suite_setup,
			      astro_suite_setup,
			      remove_irrelevant_points_for_view_suite_setup,
			      NULL};


#define MAX_CUNIT_MSG_LENGTH 256

/*
** The main() function for setting up and running the tests.
** Returns a CUE_SUCCESS on successful running, another
** CUnit error code on failure.
*/
int main(int argc, char *argv[])
{
	int index;
	char *suite_name;
	CU_pSuite suite_to_run;
	char *test_name;
	CU_pTest test_to_run = NULL;
	CU_ErrorCode errCode = 0;
	CU_pTestRegistry registry;
	int num_run;
	int num_failed;
	PG_SuiteSetup *setupfunc = setupfuncs;

	/* Install the custom error handler */
	lwgeom_set_handlers(0, 0, 0, cu_errorreporter, cu_noticereporter);
	lwgeom_set_debuglogger(cu_debuglogger);

	/* Initialize the CUnit test registry */
	if (CUE_SUCCESS != CU_initialize_registry())
	{
		errCode = CU_get_error();
		printf("    Error attempting to initialize registry: %d.  See CUError.h for error code list.\n", errCode);
		return errCode;
	}

	/* Register all the test suites. */
	while ( *setupfunc )
	{
		(*setupfunc)();
		setupfunc++;
	}

	/* Run all tests using the CUnit Basic interface */
	CU_basic_set_mode(CU_BRM_VERBOSE);
	if (argc <= 1)
	{
		errCode = CU_basic_run_tests();
		if (errCode != CUE_SUCCESS)
		{
			printf("    Error attempting to run tests: %d.  See CUError.h for error code list.\n", errCode);
			CU_cleanup_registry();
			return errCode;
		}
	}
	else
	{
		/* NOTE: The cunit functions used here (CU_get_registry, CU_get_suite_by_name, and CU_get_test_by_name) are
		 *       listed with the following warning: "Internal CUnit system functions.  Should not be routinely called by users."
		 *       However, there didn't seem to be any other way to get tests by name, so we're calling them. */
		registry = CU_get_registry();
		for (index = 1; index < argc; index++)
		{
			suite_name = argv[index];
			test_name = NULL;
			suite_to_run = CU_get_suite_by_name(suite_name, registry);
			if (NULL == suite_to_run)
			{
				/* See if it's a test name instead of a suite name. */
				suite_to_run = registry->pSuite;
				while (suite_to_run != NULL)
				{
					test_to_run = CU_get_test_by_name(suite_name, suite_to_run);
					if (test_to_run != NULL)
					{
						/* It was a test name. */
						test_name = suite_name;
						suite_name = suite_to_run->pName;
						break;
					}
					suite_to_run = suite_to_run->pNext;
				}
			}
			if (suite_to_run == NULL)
			{
				printf("\n'%s' does not appear to be either a suite name or a test name.\n\n", suite_name);
			}
			else
			{
				if (test_name != NULL && test_to_run != NULL)
				{
					/* Run only this test. */
					printf("\nRunning test '%s' in suite '%s'.\n", test_name, suite_name);
					/* This should be CU_basic_run_test, but that method is broken, see:
					 *     https://sourceforge.net/tracker/?func=detail&aid=2851925&group_id=32992&atid=407088
					 * This one doesn't output anything for success, so we have to do it manually. */
					errCode = CU_run_test(suite_to_run, test_to_run);
					if (errCode != CUE_SUCCESS)
					{
						printf("    Error attempting to run tests: %d.  See CUError.h for error code list.\n", errCode);
					}
					else
					{
						num_run = CU_get_number_of_asserts();
						num_failed = CU_get_number_of_failures();
						printf("\n    %s - asserts - %3d passed, %3d failed, %3d total.\n\n",
						       (0 == num_failed ? "PASSED" : "FAILED"), (num_run - num_failed), num_failed, num_run);
					}
				}
				else
				{
					/* Run all the tests in the suite. */
					printf("\nRunning all tests in suite '%s'.\n", suite_name);
					/* This should be CU_basic_run_suite, but that method is broken, see:
					 *     https://sourceforge.net/tracker/?func=detail&aid=2851925&group_id=32992&atid=407088
					 * This one doesn't output anything for success, so we have to do it manually. */
					errCode = CU_run_suite(suite_to_run);
					if (errCode != CUE_SUCCESS)
					{
						printf("    Error attempting to run tests: %d.  See CUError.h for error code list.\n", errCode);
					}
					else
					{
						num_run = CU_get_number_of_tests_run();
						num_failed = CU_get_number_of_tests_failed();
						printf("\n    %s -   tests - %3d passed, %3d failed, %3d total.\n",
						       (0 == num_failed ? "PASSED" : "FAILED"), (num_run - num_failed), num_failed, num_run);
						num_run = CU_get_number_of_asserts();
						num_failed = CU_get_number_of_failures();
						printf("           - asserts - %3d passed, %3d failed, %3d total.\n\n",
						       (num_run - num_failed), num_failed, num_run);
					}
				}
			}
		}
		/* Presumably if the CU_basic_run_[test|suite] functions worked, we wouldn't have to do this. */
		CU_basic_show_failures(CU_get_failure_list());
		printf("\n\n"); /* basic_show_failures leaves off line breaks. */
	}
	num_failed = CU_get_number_of_failures();
	CU_cleanup_registry();
	return num_failed;
}
/**
 * CUnit error handler
 * Log message in a global var instead of printing in stderr
 *
 * CAUTION: Not stop execution on lwerror case !!!
 */
static void
cu_errorreporter(const char *fmt, va_list ap)
{
  vsnprintf (cu_error_msg, MAX_CUNIT_MSG_LENGTH, fmt, ap);
  cu_error_msg[MAX_CUNIT_MSG_LENGTH]='\0';
  /*fprintf(stderr, "ERROR: %s\n", cu_error_msg);*/
}

static void
cu_noticereporter(const char *fmt, va_list ap)
{
  char buf[MAX_CUNIT_MSG_LENGTH+1];
  vsnprintf (buf, MAX_CUNIT_MSG_LENGTH, fmt, ap);
  buf[MAX_CUNIT_MSG_LENGTH]='\0';
  fprintf(stderr, "NOTICE: %s\n", buf);
}

void
cu_test_restore_error_handlers(void)
{ lwgeom_set_handlers(0, 0, 0, cu_errorreporter, cu_noticereporter); }

static void
cu_debuglogger(int level, const char *fmt, va_list ap)
{
  char buf[MAX_CUNIT_MSG_LENGTH+1];
  vsnprintf (buf, MAX_CUNIT_MSG_LENGTH, fmt, ap);
  buf[MAX_CUNIT_MSG_LENGTH]='\0';
  fprintf(stderr, "DEBUG%d: %s\n", level, buf);
}

void
cu_error_msg_reset()
{
	memset(cu_error_msg, '\0', MAX_CUNIT_ERROR_LENGTH);
}

/* Utility functions for testing */

#ifdef HAVE_LIBXML2
typedef struct {
	lwallocator saved_alloc;
	lwreallocator saved_realloc;
	lwfreeor saved_free;
	void **allocations;
	size_t nallocs;
	size_t cap;
	void (*release)(void *);
	void *arg;
	bool unowned_cleanup_arg;
	jmp_buf env;
} CuXmlUnwindHost;

extern lwallocator lwalloc_var;
extern lwreallocator lwrealloc_var;
extern lwfreeor lwfree_var;

/* The callback changes this state between setjmp and longjmp. */
static CuXmlUnwindHost xml_unwind_host;

/* NULL finds an empty slot, growing as needed. A reader may allocate scratch
 * space between allocating the cleanup state and registering it. */
static void **
cu_xml_slot(CuXmlUnwindHost *host, void *ptr)
{
	for (size_t i = 0; i < host->nallocs; i++)
		if (host->allocations[i] == ptr)
			return &host->allocations[i];
	return NULL;
}

static void cu_xml_restore(CuXmlUnwindHost *host);
static void cu_xml_free_scratch(CuXmlUnwindHost *host);

static void
cu_xml_record(CuXmlUnwindHost *host, void *ptr)
{
	void **slot = cu_xml_slot(host, NULL);
	if (slot)
	{
		*slot = ptr;
		return;
	}
	if (host->nallocs == host->cap)
	{
		size_t new_cap = host->cap ? host->cap * 2 : 16;
		void **grown = host->saved_realloc(host->allocations, new_cap * sizeof(*grown));
		if (!grown)
		{
			cu_xml_restore(host);
			cu_xml_free_scratch(host);
			CU_FAIL_FATAL("failed to grow XML unwind allocation tracker");
			return;
		}
		host->allocations = grown;
		host->cap = new_cap;
	}
	host->allocations[host->nallocs++] = ptr;
}

static void
cu_xml_set_cleanup(void *userdata, void (*release)(void *), void *arg)
{
	CuXmlUnwindHost *host = userdata;

	if (release && (!arg || !cu_xml_slot(host, arg)))
	{
		host->unowned_cleanup_arg = true;
		return;
	}
	host->release = release;
	host->arg = arg;
}

static void *
cu_xml_abort_alloc(size_t size)
{
	CuXmlUnwindHost *host = &xml_unwind_host;
	if (host->release && !host->unowned_cleanup_arg)
		longjmp(host->env, 1);
	void *ptr = host->saved_alloc(size);
	cu_xml_record(host, ptr);
	return ptr;
}

static void *
cu_xml_realloc(void *ptr, size_t size)
{
	CuXmlUnwindHost *host = &xml_unwind_host;
	void **slot = ptr ? cu_xml_slot(host, ptr) : NULL;
	bool registered = ptr && ptr == host->arg;
	void *result = host->saved_realloc(ptr, size);
	if (result || !size)
	{
		if (slot)
			*slot = result;
		else if (result)
			cu_xml_record(host, result);
		if (registered)
			host->arg = NULL;
	}
	return result;
}

static void
cu_xml_free(void *ptr)
{
	CuXmlUnwindHost *host = &xml_unwind_host;
	void **slot = ptr ? cu_xml_slot(host, ptr) : NULL;
	if (slot)
		*slot = NULL;
	if (ptr == host->arg)
		host->arg = NULL;
	host->saved_free(ptr);
}

static void
cu_xml_restore(CuXmlUnwindHost *host)
{ lwgeom_set_handlers(host->saved_alloc, host->saved_realloc, host->saved_free, NULL, NULL); }

static void
cu_xml_free_scratch(CuXmlUnwindHost *host)
{
	for (size_t i = 0; i < host->nallocs; i++)
	{
		if (host->allocations[i])
			host->saved_free(host->allocations[i]);
	}
	host->saved_free(host->allocations);
	host->allocations = NULL;
	host->nallocs = 0;
	host->cap = 0;
}

void
cu_test_xml_unwind(const char *xml, cu_xml_parse_fn parse)
{
	CuXmlUnwindHost *host = &xml_unwind_host;
	*host = (CuXmlUnwindHost){.saved_alloc = lwalloc_var, .saved_realloc = lwrealloc_var, .saved_free = lwfree_var};
	lwgeom_set_handlers(cu_xml_abort_alloc, cu_xml_realloc, cu_xml_free, NULL, NULL);

	if (setjmp(host->env) == 0)
	{
		LWGEOM *geom = parse(xml, strlen(xml), cu_xml_set_cleanup, host);
		cu_xml_restore(host);
		if (geom)
			lwgeom_free(geom);
		host->saved_free(host->allocations);
		host->allocations = NULL;
		CU_ASSERT_FALSE_FATAL(host->unowned_cleanup_arg);
		CU_FAIL("expected unwind during XML parse");
		return;
	}

	/* Keep cu_xml_free active while releasing the cleanup object so any
	 * internal allocations it frees are removed before scratch cleanup. */
	if (!host->release || !host->arg)
	{
		cu_xml_restore(host);
		cu_xml_free_scratch(host);
		CU_FAIL_FATAL("expected cleanup callback and arg during XML unwind");
	}
	lwgeom_set_handlers(host->saved_alloc, host->saved_realloc, cu_xml_free, NULL, NULL);
	host->release(host->arg);
	if (host->arg)
		lwfree(host->arg);
	cu_xml_restore(host);
	cu_xml_free_scratch(host);
}
#endif

static uint32_t cu_stack_checks = 0;
static uint32_t cu_stack_abort_at = 0;
static jmp_buf cu_stack_jmp;

static void
cu_stack_check_cb(void)
{
	cu_stack_checks++;
	if (cu_stack_abort_at && cu_stack_checks >= cu_stack_abort_at)
		longjmp(cu_stack_jmp, 1);
}

GSERIALIZED *
cu_make_nested_gserialized(uint8_t gflags, size_t depth)
{
	uint32_t coll_hdr[2] = {COLLECTIONTYPE, 1};
	uint32_t point_hdr[2] = {POINTTYPE, 0};
	size_t sz = offsetof(GSERIALIZED, data) + (depth + 1) * sizeof(coll_hdr);
	GSERIALIZED *g = lwalloc(sz);
	uint8_t *p = g->data;

	memset(g, 0, sz);
	LWSIZE_SET(g->size, sz);
	g->gflags = gflags;
	for (size_t i = 0; i < depth; i++)
	{
		memcpy(p, coll_hdr, sizeof(coll_hdr));
		p += sizeof(coll_hdr);
	}
	memcpy(p, point_hdr, sizeof(point_hdr));
	return g;
}

static void
cu_assert_homogenize_roundtrips(LWGEOM *geom, GSERIALIZED *(*encode)(LWGEOM *, size_t *))
{
	size_t sz = 0;
	LWGEOM *flat = lwgeom_homogenize(geom);
	GSERIALIZED *g;

	CU_ASSERT_PTR_NOT_NULL(flat);
	if (!flat)
		return;
	g = encode(flat, &sz);
	CU_ASSERT_PTR_NOT_NULL(g);
	lwfree(g);
	lwgeom_free(flat);
}

void
cu_test_gserialized_depth(uint8_t gflags,
			  LWGEOM *(*decode)(const GSERIALIZED *),
			  GSERIALIZED *(*encode)(LWGEOM *, size_t *),
			  int (*is_empty)(const GSERIALIZED *),
			  void (*assert_rejected)(GSERIALIZED *))
{
	const size_t bad_depths[] = {LW_GSERIALIZED_MAX_DEPTH + 1, 50000};
	const uint32_t over_fallback = LW_GSERIALIZED_MAX_DEPTH + 50;
	lwstack_check_callback *prev;
	GSERIALIZED *g;
	LWGEOM *geom;
	LWGEOM *too_deep;
	LWGEOM **geoms;
	size_t sz = 0;

	/* Exact encoder limit round-trips; one level deeper fails to encode. */
	g = cu_make_nested_gserialized(gflags, LW_PARSER_MAX_DEPTH);
	cu_error_msg_reset();
	geom = decode(g);
	CU_ASSERT_PTR_NOT_NULL_FATAL(geom);
	CU_ASSERT_EQUAL(strlen(cu_error_msg), 0);
	CU_ASSERT_TRUE(is_empty(g));
	CU_ASSERT_EQUAL(strlen(cu_error_msg), 0);
	lwfree(g);

	g = encode(geom, &sz);
	CU_ASSERT_PTR_NOT_NULL_FATAL(g);
	lwfree(g);

	geoms = lwalloc(sizeof(LWGEOM *));
	geoms[0] = geom;
	too_deep = lwcollection_as_lwgeom(lwcollection_construct(COLLECTIONTYPE, SRID_UNKNOWN, NULL, 1, geoms));
	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(encode(too_deep, &sz));
	CU_ASSERT_PTR_NOT_NULL(strstr(cu_error_msg, "nested more than 200 levels deep"));
	lwgeom_free(too_deep);

	/* Standalone decode cap allows legacy 201..1000 rows to be flattened. */
	g = cu_make_nested_gserialized(gflags, LW_GSERIALIZED_MAX_DEPTH);
	cu_error_msg_reset();
	geom = decode(g);
	CU_ASSERT_PTR_NOT_NULL_FATAL(geom);
	CU_ASSERT_EQUAL(strlen(cu_error_msg), 0);
	CU_ASSERT_TRUE(is_empty(g));
	CU_ASSERT_EQUAL(strlen(cu_error_msg), 0);
	lwfree(g);

	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(encode(geom, &sz));
	CU_ASSERT_PTR_NOT_NULL(strstr(cu_error_msg, "nested more than 200 levels deep"));
	cu_assert_homogenize_roundtrips(geom, encode);
	lwgeom_free(geom);

	for (size_t i = 0; i < sizeof(bad_depths) / sizeof(bad_depths[0]); i++)
	{
		g = cu_make_nested_gserialized(gflags, bad_depths[i]);
		assert_rejected(g);
		CU_ASSERT_PTR_NOT_NULL(strstr(cu_error_msg, "nested more than 1000 levels deep"));
		lwfree(g);
	}

	/* Counting callback overrides the 1000-level standalone fallback. */
	g = cu_make_nested_gserialized(gflags, over_fallback);
	cu_stack_checks = 0;
	cu_stack_abort_at = 0;
	prev = lwgeom_register_stack_check_callback(cu_stack_check_cb);
	cu_error_msg_reset();
	geom = decode(g);
	CU_ASSERT_PTR_NOT_NULL(geom);
	CU_ASSERT_EQUAL(strlen(cu_error_msg), 0);
	CU_ASSERT_TRUE(cu_stack_checks >= over_fallback);
	lwfree(g);
	if (geom)
	{
		cu_assert_homogenize_roundtrips(geom, encode);
		lwgeom_free(geom);
	}

	/* Aborting callback unwinds cleanly on extreme nesting, like check_stack_depth(). */
	g = cu_make_nested_gserialized(gflags, 50000);
	cu_stack_checks = 0;
	cu_stack_abort_at = 50;
	if (!setjmp(cu_stack_jmp))
	{
		geom = decode(g);
		if (geom)
			lwgeom_free(geom);
		CU_FAIL("expected stack-check callback to abort decoding");
	}
	else
		CU_ASSERT_EQUAL(cu_stack_checks, 50);
	lwgeom_register_stack_check_callback(prev);
	lwfree(g);
}

/* do_transformation_test
 * - reads input_wkt and expected_wkt
 * - asserts output of transfn(input) = expected
 * - cleans up
 */
void
do_fn_test(LWGEOM* (*transfn)(LWGEOM*), char *input_wkt, char *expected_wkt)
{
	LWGEOM* input = lwgeom_from_wkt(input_wkt, LW_PARSER_CHECK_NONE);
	LWGEOM* expected = lwgeom_from_wkt(expected_wkt, LW_PARSER_CHECK_NONE);
	LWGEOM* observed = transfn(input);

	ASSERT_LWGEOM_EQUAL(observed, expected);

	lwgeom_free(input);
	lwgeom_free(expected);
	lwgeom_free(observed);
}

LWGEOM *
lwgeom_from_text(const char *str)
{
	LWGEOM_PARSER_RESULT r;
	if (LW_FAILURE == lwgeom_parse_wkt(&r, (char *)str, LW_PARSER_CHECK_NONE))
	{
		lwgeom_parser_result_free(&r);
		return NULL;
	}
	return r.geom;
}

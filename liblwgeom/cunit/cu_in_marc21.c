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
} Marc21UnwindHost;

static Marc21UnwindHost *marc21_unwind_host;
extern lwallocator lwalloc_var;
static lwallocator marc21_saved_alloc;

static void
marc21_set_cleanup(void *userdata, void (*release)(void *), void *arg)
{
	Marc21UnwindHost *host = (Marc21UnwindHost *)userdata;
	host->release = release;
	host->arg = arg;
}

static void *
marc21_abort_alloc(size_t size)
{
	if (marc21_unwind_host && marc21_unwind_host->release)
		longjmp(marc21_unwind_host->env, 1);
	return marc21_saved_alloc(size);
}

static void
marc21_clobber_stack(void)
{
	volatile unsigned char junk[512];
	for (size_t i = 0; i < sizeof(junk); i++)
		junk[i] = 0xa5;
}

static void
test_marc21_unwind_cleanup(void)
{
	const char xml[] =
	    "<record><datafield tag=\"034\"><subfield code=\"d\">W0043000</subfield>"
	    "<subfield code=\"e\">W0043000</subfield><subfield code=\"f\">N0541500</subfield>"
	    "<subfield code=\"g\">N0541500</subfield></datafield></record>";
	Marc21UnwindHost host = {0};

	marc21_saved_alloc = lwalloc_var;
	marc21_unwind_host = &host;
	lwgeom_set_handlers(marc21_abort_alloc, NULL, NULL, NULL, NULL);

	if (setjmp(host.env) == 0)
	{
		(void)lwgeom_from_marc21_internal(xml, strlen(xml), marc21_set_cleanup, &host);
		lwgeom_set_handlers(marc21_saved_alloc, NULL, NULL, NULL, NULL);
		marc21_unwind_host = NULL;
		CU_FAIL("expected unwind during MARC21 parse");
		return;
	}

	lwgeom_set_handlers(marc21_saved_alloc, NULL, NULL, NULL, NULL);
	marc21_unwind_host = NULL;
	marc21_clobber_stack();
	CU_ASSERT_PTR_NOT_NULL_FATAL(host.release);
	CU_ASSERT_PTR_NOT_NULL_FATAL(host.arg);
	host.release(host.arg);
	lwfree(host.arg);
}

static void
test_marc21_in(void)
{
	static const struct {
		const char *xml;
		const char *expected;
	} cases[] = {
	    {"<record xmlns=\"http://www.loc.gov/MARC21/slim\"><datafield tag=\"034\" ind1=\"1\" ind2=\" \">"
	     "<subfield code=\"d\">W0043000</subfield><subfield code=\"e\">W0043000</subfield>"
	     "<subfield code=\"f\">N0541500</subfield><subfield code=\"g\">N0541500</subfield>"
	     "</datafield></record>",
	     "POINT(-4.5 54.25)"},
	    {"<record><datafield tag=\"034\" ind1=\"1\" ind2=\" \">"
	     "<subfield code=\"d\">-005.0000</subfield><subfield code=\"e\">+005.0000</subfield>"
	     "<subfield code=\"f\">+010.0000</subfield><subfield code=\"g\">-010.0000</subfield>"
	     "</datafield></record>",
	     "POLYGON((-5 10,5 10,5 -10,-5 -10,-5 10))"},
	    {"<record>"
	     "<datafield tag=\"034\"><subfield code=\"d\">E0010000</subfield><subfield code=\"e\">E0010000</subfield><subfield code=\"f\">N0020000</subfield><subfield code=\"g\">N0020000</subfield></datafield>"
	     "<datafield tag=\"034\"><subfield code=\"d\">E003,5000</subfield><subfield code=\"e\">E004.5000</subfield><subfield code=\"f\">N00630.00</subfield><subfield code=\"g\">N0053000.00</subfield></datafield>"
	     "</record>",
	     "GEOMETRYCOLLECTION(POINT(1 2),POLYGON((3.5 6.5,4.5 6.5,4.5 5.5,3.5 5.5,3.5 6.5)))"},
	    {"<record><datafield tag=\"245\"><subfield code=\"a\">Title</subfield></datafield></record>", NULL},
	};
	static const struct {
		const char *xml;
		size_t size;
		const char *err;
	} errs[] = {
	    {NULL, 0, "lwgeom_from_marc21_internal: invalid MARC21/XML document."},
	    {"<record/>", (size_t)INT_MAX + 1, "lwgeom_from_marc21_internal: invalid MARC21/XML document."},
	    {"<record>", 0, "lwgeom_from_marc21_internal: invalid MARC21/XML document."},
	    {"<collection/>",
	     0,
	     "lwgeom_from_marc21_internal: invalid MARC21/XML document. Root element <record> expected but <collection> found."},
	    {"<record><datafield tag=\"034\"><subfield code=\"d\">W150-4600</subfield></datafield></record>",
	     0,
	     "lwgeom_from_marc21_internal: parse error - invalid literal at 034$d: \"W150-4600\""},
	    {"<record><datafield tag=\"034\"><subfield code=\"d\">W0790.</subfield><subfield code=\"e\">W079.0</subfield><subfield code=\"f\">N040.0</subfield><subfield code=\"g\">N039.0</subfield></datafield></record>",
	     0,
	     "lwgeom_from_marc21_internal: parse error - invalid literal: \"W0790.\""},
	    {"<record><datafield tag=\"034\"><subfield code=\"d\">W0043000</subfield></datafield></record>",
	     0,
	     "lwgeom_from_marc21_internal: parse error - the Coded Cartographic Mathematical Data (datafield:034) in the given MARC21/XML is incomplete. Coordinates for subfields \"$d\",\"$e\",\"$f\" and \"$g\" are expected."},
	};

	for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		cu_error_msg_reset();
		LWGEOM *geom = lwgeom_from_marc21(cases[i].xml, strlen(cases[i].xml));
		if (!cases[i].expected)
		{
			CU_ASSERT_PTR_NULL(geom);
			ASSERT_STRING_EQUAL(cu_error_msg, "");
			continue;
		}
		CU_ASSERT_PTR_NOT_NULL_FATAL(geom);
		char *ewkt = lwgeom_to_wkt(geom, WKT_EXTENDED, 8, NULL);
		ASSERT_STRING_EQUAL(ewkt, cases[i].expected);
		lwfree(ewkt);
		lwgeom_free(geom);
	}

	for (uint32_t i = 0; i < sizeof(errs) / sizeof(errs[0]); i++)
	{
		size_t sz = errs[i].size ? errs[i].size : (errs[i].xml ? strlen(errs[i].xml) : 0);
		cu_error_msg_reset();
		CU_ASSERT_PTR_NULL(lwgeom_from_marc21(errs[i].xml, sz));
		ASSERT_STRING_EQUAL(cu_error_msg, errs[i].err);
	}
	cu_error_msg_reset();
}

#else

static void
test_marc21_in(void)
{
	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(lwgeom_from_marc21("<record/>", strlen("<record/>")));
	ASSERT_STRING_EQUAL(cu_error_msg, "MARC21 input requires libxml2");
	cu_error_msg_reset();
}

#endif /* HAVE_LIBXML2 */

void in_marc21_suite_setup(void);
void
in_marc21_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("marc21_input", NULL, NULL);
	PG_ADD_TEST(suite, test_marc21_in);
#ifdef HAVE_LIBXML2
	PG_ADD_TEST(suite, test_marc21_unwind_cleanup);
#endif
}

/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 *
 * This is free software; you can redistribute it and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#include "CUnit/Basic.h"
#include "liblwgeom_internal.h"
#include "cu_tester.h"

static void
test_marc21_out(void)
{
	static const struct {
		const char *wkt;
		const char *fmt;
		const char *expected;
	} cases[] = {
	    {"POINT(-4.5 54.25)",
	     "hdddmmss",
	     "<record xmlns=\"http://www.loc.gov/MARC21/slim\"><datafield tag=\"034\" ind1=\"1\" ind2=\" \">"
	     "<subfield code=\"a\">a</subfield><subfield code=\"d\">W0043000</subfield>"
	     "<subfield code=\"e\">W0043000</subfield><subfield code=\"f\">N0541500</subfield>"
	     "<subfield code=\"g\">N0541500</subfield></datafield></record>"},
	    {"LINESTRING(-5 -10, 5 10)",
	     "hddd.dd",
	     "<record xmlns=\"http://www.loc.gov/MARC21/slim\"><datafield tag=\"034\" ind1=\"1\" ind2=\" \">"
	     "<subfield code=\"a\">a</subfield><subfield code=\"d\">W005.00</subfield>"
	     "<subfield code=\"e\">E005.00</subfield><subfield code=\"f\">N010.00</subfield>"
	     "<subfield code=\"g\">S010.00</subfield></datafield></record>"},
	    {"MULTIPOINT(1 2, 3 4)",
	     "ddd,dd",
	     "<record xmlns=\"http://www.loc.gov/MARC21/slim\"><datafield tag=\"034\" ind1=\"1\" ind2=\" \">"
	     "<subfield code=\"a\">a</subfield><subfield code=\"d\">001,00</subfield>"
	     "<subfield code=\"e\">001,00</subfield><subfield code=\"f\">002,00</subfield>"
	     "<subfield code=\"g\">002,00</subfield></datafield><datafield tag=\"034\" ind1=\"1\" ind2=\" \">"
	     "<subfield code=\"a\">a</subfield><subfield code=\"d\">003,00</subfield>"
	     "<subfield code=\"e\">003,00</subfield><subfield code=\"f\">004,00</subfield>"
	     "<subfield code=\"g\">004,00</subfield></datafield></record>"},
	};
	LWGEOM *empty = lwgeom_from_wkt("POINT EMPTY", LW_PARSER_CHECK_NONE);
	LWGEOM *pt = lwgeom_from_wkt("POINT(1 2)", LW_PARSER_CHECK_NONE);

	for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		LWGEOM *geom = lwgeom_from_wkt(cases[i].wkt, LW_PARSER_CHECK_NONE);
		lwvarlena_t *xml;
		CU_ASSERT_PTR_NOT_NULL_FATAL(geom);
		xml = lwgeom_to_marc21(geom, cases[i].fmt);
		CU_ASSERT_PTR_NOT_NULL_FATAL(xml);
		ASSERT_VARLENA_EQUAL(xml, cases[i].expected);
		lwfree(xml);
		lwgeom_free(geom);
	}

	CU_ASSERT_PTR_NULL(lwgeom_to_marc21(empty, "hdddmmss"));
	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(lwgeom_to_marc21(pt, "badfmt"));
	ASSERT_STRING_EQUAL(cu_error_msg, "lwgeom_to_marc21: invalid output format: \"badfmt\"");
	cu_error_msg_reset();

	{
		const double bad_coords[] = {1e307, -361.0, 361.0, INFINITY, -INFINITY, NAN};
		LWGEOM *boundary;
		lwvarlena_t *xml;
		for (uint32_t i = 0; i < sizeof(bad_coords) / sizeof(bad_coords[0]); i++)
		{
			LWGEOM *bad = lwpoint_as_lwgeom(lwpoint_make2d(SRID_UNKNOWN, bad_coords[i], 0.0));
			cu_error_msg_reset();
			CU_ASSERT_PTR_NULL(lwgeom_to_marc21(bad, "hdddmmss"));
			CU_ASSERT_PTR_NOT_NULL(strstr(cu_error_msg, "MARC21 coordinate out of range"));
			lwgeom_free(bad);
		}
		boundary = lwgeom_from_wkt("LINESTRING(-180 -90, 360 90)", LW_PARSER_CHECK_NONE);
		xml = lwgeom_to_marc21(boundary, "hddd.dd");
		CU_ASSERT_PTR_NOT_NULL_FATAL(xml);
		lwfree(xml);
		lwgeom_free(boundary);
		cu_error_msg_reset();
	}

	lwgeom_free(empty);
	lwgeom_free(pt);
}

void out_marc21_suite_setup(void);
void
out_marc21_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("marc21_output", NULL, NULL);
	PG_ADD_TEST(suite, test_marc21_out);
}

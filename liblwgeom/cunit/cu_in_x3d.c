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
} X3dUnwindHost;

static X3dUnwindHost *x3d_unwind_host;
extern lwallocator lwalloc_var;
static lwallocator x3d_saved_alloc;

static void
x3d_set_cleanup(void *userdata, void (*release)(void *), void *arg)
{
	X3dUnwindHost *host = (X3dUnwindHost *)userdata;
	host->release = release;
	host->arg = arg;
}

static void *
x3d_abort_alloc(size_t size)
{
	if (x3d_unwind_host && x3d_unwind_host->release)
		longjmp(x3d_unwind_host->env, 1);
	return x3d_saved_alloc(size);
}

static void
x3d_clobber_stack(void)
{
	volatile unsigned char junk[512];
	for (size_t i = 0; i < sizeof(junk); i++)
		junk[i] = 0xa5;
}

static void
test_x3d_unwind_cleanup(void)
{
	const char xml[] = "<Polypoint2D point=\"1 2, 3 4\"/>";
	X3dUnwindHost host = {0};

	x3d_saved_alloc = lwalloc_var;
	x3d_unwind_host = &host;
	lwgeom_set_handlers(x3d_abort_alloc, NULL, NULL, NULL, NULL);

	if (setjmp(host.env) == 0)
	{
		(void)lwgeom_from_x3d_internal(xml, strlen(xml), 0, NULL, x3d_set_cleanup, &host);
		lwgeom_set_handlers(x3d_saved_alloc, NULL, NULL, NULL, NULL);
		x3d_unwind_host = NULL;
		CU_FAIL("expected unwind during X3D parse");
		return;
	}

	lwgeom_set_handlers(x3d_saved_alloc, NULL, NULL, NULL, NULL);
	x3d_unwind_host = NULL;
	x3d_clobber_stack();
	CU_ASSERT_PTR_NOT_NULL_FATAL(host.release);
	CU_ASSERT_PTR_NOT_NULL_FATAL(host.arg);
	host.release(host.arg);
	lwfree(host.arg);
}

static void
assert_x3d_in(const char *x3d, size_t size, int32_t srid, const char *expected)
{
	LWGEOM *geom = lwgeom_from_x3d(x3d, size, srid);
	CU_ASSERT_PTR_NOT_NULL_FATAL(geom);
	char *ewkt = lwgeom_to_wkt(geom, WKT_EXTENDED, 15, NULL);
	ASSERT_STRING_EQUAL(ewkt, expected);
	lwfree(ewkt);
	lwgeom_free(geom);
}

static void
test_x3d_in(void)
{
	static const struct {
		const char *x3d;
		int32_t srid;
		const char *expected;
	} cases[] = {
	    {"<PointSet><Coordinate/></PointSet>", 0, "MULTIPOINT EMPTY"},
	    {"<Polyline2D lineSegments=\"0 0, 2 1, 3 4\"/>", 3857, "SRID=3857;LINESTRING(0 0,2 1,3 4)"},
	    {"<LineSet vertexCount=\"02, 0x2\"><Coordinate point=\"1e-3 -2 +3, 4 5 6, 7 8 -9, 1 2 3\"/></LineSet>",
	     0,
	     "MULTILINESTRING((0.001 -2 3,4 5 6),(7 8 -9,1 2 3))"},
	    {"<IndexedLineSet coordIndex=\"0x02 +0X1 00 -0x1\"><Coordinate point=\"0 0 0 1 2 3 4 5 6\"/></IndexedLineSet>",
	     0,
	     "MULTILINESTRING((4 5 6,1 2 3,0 0 0))"},
	    {"<IndexedFaceSet containerField=\"geometry\" coordIndex=\"0 1 2\" creaseAngle=\"1.2\" solid=\"false\"><Coordinate containerField=\"coord\" point=\"0 0 0, 4 0 0, 0 0 4\"/></IndexedFaceSet>",
	     0,
	     "POLYGON((0 0 0,4 0 0,0 0 4,0 0 0))"},
	    {"<IndexedFaceSet coordIndex=\"0 1 2 -1 0 2 3\"><Coordinate point=\"0 0 0 1 0 0 1 1 0 0 1 0\"/></IndexedFaceSet>",
	     0,
	     "POLYHEDRALSURFACE(((0 0 0,1 0 0,1 1 0,0 0 0)),((0 0 0,1 1 0,0 1 0,0 0 0)))"},
	    {"<TriangleSet2D vertices=\"0 0 1 0 0 1 7 7\"/>", 0, "TIN(((0 0,1 0,0 1,0 0)))"},
	    {"<IndexedTriangleSet index=\"0 1 2\" ccw=\"false\"><CoordinateDouble point=\"16777216 0 0,16777217 0 0,16777216 1 0\"/></IndexedTriangleSet>",
	     0,
	     "TIN Z (((16777216 0 0,16777217 0 0,16777216 1 0,16777216 0 0)))"},
	    {"<TriangleFanSet fanCount=\"4\"><Coordinate point=\"0 0 1, 2 0 1, 0 2 1, 2 2 2\"/></TriangleFanSet>",
	     0,
	     "TIN Z (((0 0 1,2 0 1,0 2 1,0 0 1)),((0 0 1,0 2 1,2 2 2,0 0 1)))"},
	    {"<IndexedTriangleStripSet index=\"0 1 2 -1 2 1 3 4\"><Coordinate point=\"0 0 1, 2 0 1, 0 2 1, 2 2 2, 3 2 3\"/></IndexedTriangleStripSet>",
	     0,
	     "TIN Z (((0 0 1,2 0 1,0 2 1,0 0 1)),((0 2 1,2 0 1,2 2 2,0 2 1)),((2 2 2,2 0 1,3 2 3,2 2 2)))"},
	    {"<IndexedTriangleSet index=\"\"><Coordinate point=\"\"/></IndexedTriangleSet>", 0, "TIN Z EMPTY"},
	    {"<Polypoint2D point=\"9 8\"/>", 0, "MULTIPOINT(9 8)"},
	};
	static const char *const errs[] = {
	    "<PointSet>",
	    "<!DOCTYPE Polypoint2D [<!ENTITY pair \"1 2\">]><Polypoint2D point=\"&pair;\"/>",
	    "<PointSet xmlns=\"urn:unrelated\"><Coordinate point=\"1 2 3\"/></PointSet>",
	    "<PointSet><Coordinate containerField=\"color\" point=\"0 0 0\"/></PointSet>",
	    "<Polypoint2D point=\"NaN 2\"/>",
	    "<Polyline2D lineSegments=\"0 0\"/>",
	    "<IndexedLineSet coordIndex=\"0 0x100000000\"><Coordinate point=\"1 2 3\"/></IndexedLineSet>",
	    "<IndexedFaceSet coordIndex=\"0 1\"><Coordinate point=\"1 2 3 4 5 6\"/></IndexedFaceSet>",
	    "<TriangleFanSet fanCount=\"2\"><Coordinate point=\"1 2 3 4 5 6\"/></TriangleFanSet>",
	};
	const char sliced[] = "<Polypoint2D point=\"1 2, 3 4\"/>trailing";

	assert_x3d_in(sliced, sizeof(sliced) - sizeof("trailing"), 4326, "SRID=4326;MULTIPOINT(1 2,3 4)");
	for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
		assert_x3d_in(cases[i].x3d, strlen(cases[i].x3d), cases[i].srid, cases[i].expected);

	for (uint32_t i = 0; i < sizeof(errs) / sizeof(errs[0]) + 2; i++)
	{
		const char *s = i == 0 ? NULL : (i == 1 ? "<PointSet/>" : errs[i - 2]);
		size_t sz = 0;
		if (i == 1)
			sz = (size_t)INT_MAX + 1;
		else if (s)
			sz = strlen(s);
		cu_error_msg_reset();
		CU_ASSERT_PTR_NULL(lwgeom_from_x3d(s, sz, 0));
		CU_ASSERT_TRUE(strncmp(cu_error_msg, "lw_x3d_fail: invalid X3D geometry fragment:", 43) == 0);
	}
	cu_error_msg_reset();
}

#else

static void
test_x3d_in(void)
{
	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(lwgeom_from_x3d("<PointSet/>", strlen("<PointSet/>"), 0));
	ASSERT_STRING_EQUAL(cu_error_msg, "X3D input requires libxml2");
	cu_error_msg_reset();
}

#endif /* HAVE_LIBXML2 */

void in_x3d_suite_setup(void);
void
in_x3d_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("x3d_input", NULL, NULL);
	PG_ADD_TEST(suite, test_x3d_in);
#ifdef HAVE_LIBXML2
	PG_ADD_TEST(suite, test_x3d_unwind_cleanup);
#endif
}

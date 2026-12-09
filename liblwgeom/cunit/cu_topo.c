/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#include "CUnit/Basic.h"
#include "CUnit/CUnit.h"

#include <math.h>
#include <string.h>

#include "liblwgeom_internal.h"
#include "topo/liblwgeom_topo.h"
#include "topo/liblwgeom_topo_internal.h"
#include "lwgeom_geos.h"
#include "cu_tester.h"

static LWGEOM *
lwgeom_from_text(const char *str)
{
	LWGEOM_PARSER_RESULT r;
	if (LW_FAILURE == lwgeom_parse_wkt(&r, (char *)str, LW_PARSER_CHECK_NONE))
		return NULL;
	return r.geom;
}

static void
test_lwt_IsTopoRingCCW_large_finite_coordinates(void)
{
	LWGEOM *geom = lwgeom_from_text("POLYGON((0 1e308,1e308 0,0 0,0 1e308))");
	LWPOLY *poly;

	CU_ASSERT_PTR_NOT_NULL(geom);
	if (!geom)
		return;

	poly = lwgeom_as_lwpoly(geom);
	CU_ASSERT_PTR_NOT_NULL(poly);
	if (!poly)
	{
		lwgeom_free(geom);
		return;
	}

	CU_ASSERT_EQUAL(lwt_IsTopoRingCCW(poly->rings[0]), LW_FALSE);

	lwgeom_free(geom);
}

/*
** Assert the non-boundary intersection status of a pair of lines
** described by WKT, as reported by the exact arithmetic predicate
** used by the topology edge crossing checks.
**
** The check must be symmetric, so both argument orders are verified.
*/
#define ASSERT_NONBOUNDARY_INTERSECTION(wkt1, wkt2, expected) \
	do \
	{ \
		LWLINE *l1 = (LWLINE *)lwgeom_from_text(wkt1); \
		LWLINE *l2 = (LWLINE *)lwgeom_from_text(wkt2); \
		int exp = (expected); \
		CU_ASSERT_EQUAL(lwt_LineHaveNonBoundary2DIntersection(l1, l2), exp); \
		CU_ASSERT_EQUAL(lwt_LineHaveNonBoundary2DIntersection(l2, l1), exp); \
		lwline_free(l1); \
		lwline_free(l2); \
	} while (0)

static void
test_lwt_LineHaveNonBoundary2DIntersection(void)
{
	/* Non intersecting lines */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 100 0)", "LINESTRING(200 0, 400 0)", 0);
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 100 0)", "LINESTRING(0 50, 100 50)", 0);
	/* The two lines would cross, but only outside of both segments */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 100 0)", "LINESTRING(200 100, 200 -100)", 0);
	/* The two lines would touch, but only outside of both segments */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 100 0)", "LINESTRING(-100 0, -50 0)", 0);
	/* Lines parallel and apart, also on a diagonal */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 100 100)", "LINESTRING(0 50, 100 150)", 0);

	/* Touching on a boundary point of both lines */
	/* End to start */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 100 0)", "LINESTRING(100 0, 200 0)", 0);
	/* Start to start */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 100 0)", "LINESTRING(0 0, 0 100)", 0);
	/* Start to end */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 100 0)", "LINESTRING(100 0, 100 100)", 0);
	/* End to end */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 100 0)", "LINESTRING(200 0, 100 0)", 0);
	/* Same point, opposite directions */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(100 0, 0 0)", "LINESTRING(0 0, -100 0)", 0);
	/* Collinear, touching end to start on a vertical line */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 0 100)", "LINESTRING(0 100, 0 200)", 0);
	/* Collinear, touching end to start on a diagonal */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 100 100)", "LINESTRING(100 100, 200 200)", 0);
	/* Collinear, touching on the interior vertex of the first line */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 50 0, 100 0)", "LINESTRING(100 0, 150 0)", 0);
	/* Diverging from the shared start point */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 100 0)", "LINESTRING(0 0, 50 50)", 0);
	/* The endpoint of the second line is the start point of the first */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 100 0)", "LINESTRING(-50 0, 0 0)", 0);
	/* Zero length second line, on the boundary of the first one */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 100 0)", "LINESTRING(100 0, 100 0)", 0);
	/* Zero length lines, on the same point */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(50 50, 50 50)", "LINESTRING(50 50, 50 50)", 0);
	/* Closed line, touching another line on its boundary point */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 100 0, 100 100, 0 100, 0 0)",
	                               "LINESTRING(0 0, -100 0)",
	                               0);

	/* Crossing lines */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 100 0)", "LINESTRING(50 10, 50 -10)", 1);
	/* Crossing on a diagonal */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 100 100)", "LINESTRING(0 100, 100 0)", 1);
	/* Crossing, but one line is zero length and on the other one interior */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 100 0)", "LINESTRING(50 0, 50 0)", 1);

	/* Identical lines */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 100 0)", "LINESTRING(0 0, 100 0)", 1);
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 50 0, 100 0)", "LINESTRING(0 0, 50 0, 100 0)", 1);
	/* Identical lines, opposite direction, on a vertical */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 0 100)", "LINESTRING(0 100, 0 0)", 1);

	/* Endpoint of one line on the interior of the other one */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 100 0)", "LINESTRING(50 0, 50 50)", 1);
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 100 0)", "LINESTRING(50 -50, 50 0)", 1);
	/* Zero length first line, on the interior of the second one */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(50 0, 50 0)", "LINESTRING(0 0, 100 0)", 1);
	/* Collinear, zero length second line on the interior of the first one */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 50 0, 100 0)", "LINESTRING(50 0, 50 0)", 1);
	/* Interior vertex of the first line, endpoint of the second one */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 50 0, 100 0)", "LINESTRING(50 0, 50 100)", 1);
	/* Interior vertex of the first line, interior of the second one */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 50 0, 100 0)", "LINESTRING(50 -50, 50 50)", 1);
	/* Collinear, overlapping for a positive length */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 100 0)", "LINESTRING(50 0, 150 0)", 1);
	/* Collinear, overlapping for a positive length, opposite direction */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(100 0, 0 0)", "LINESTRING(-50 0, 50 0)", 1);
	/* Collinear, second line contained in the first one */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 100 0)", "LINESTRING(25 0, 75 0)", 1);
	/* Collinear, overlapping on a diagonal */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 100 100)", "LINESTRING(50 50, 150 150)", 1);
	/* Collinear, overlapping on a vertical */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 0 100)", "LINESTRING(0 50, 0 200)", 1);
	/* Collinear, overlapping, the shared point is on the line boundary */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 100 0)", "LINESTRING(0 0, 50 0)", 1);
	/* Collinear, overlapping across multiple segments */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 100 0)", "LINESTRING(-50 0, 25 0, 150 0)", 1);
	/* Collinear, the second line is back and forth over the first one */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 100 0)", "LINESTRING(50 0, 100 100, 50 0)", 1);
	/* Second line touches an interior vertex of first line */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 100 0, 200 0)", "LINESTRING(100 0, 100 -50)", 1);

	/*
	** Multiple intersections on the same pair of lines, the shared
	** boundary point must not hide the non-boundary ones
	*/
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 100 0)", "LINESTRING(0 0, 50 50, 50 -50, 0 0)", 1);
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 100 0)",
	                               "LINESTRING(0 0, 50 50, 100 0, 50 -50, 0 0)",
	                               1);

	/* Z and M coordinates are ignored */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING Z (0 0 100, 100 0 200)",
	                               "LINESTRING M (50 10 1, 50 -10 2)",
	                               1);
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING Z (0 0 1, 100 0 1)", "LINESTRING Z (0 0 2, 100 0 2)", 1);
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING ZM (0 0 1 1, 100 0 1 1)",
	                               "LINESTRING Z (100 0 9, 100 0 9)",
	                               0);

	/* Empty lines have nothing to intersect */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING EMPTY", "LINESTRING(0 0, 100 0)", 0);
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(0 0, 100 0)", "LINESTRING EMPTY", 0);
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING EMPTY", "LINESTRING EMPTY", 0);

	/* Single point lines have no segment to intersect */
	{
		POINT4D pt;
		LWLINE *single, *line;

		pt.x = 0;
		pt.y = 0;
		pt.z = 0;
		pt.m = 0;

		single = lwline_construct_empty(SRID_UNKNOWN, 0, 0);
		ptarray_append_point(single->points, &pt, LW_TRUE);
		line = (LWLINE *)lwgeom_from_text("LINESTRING(0 0, 100 0)");

		CU_ASSERT_EQUAL( lwt_LineHaveNonBoundary2DIntersection(single, line), 0 );
		CU_ASSERT_EQUAL( lwt_LineHaveNonBoundary2DIntersection(line, single), 0 );
		CU_ASSERT_EQUAL( lwt_LineHaveNonBoundary2DIntersection(single, single), 0 );

		lwline_free(single);
		lwline_free(line);
	}

	/* NULL lines are handled gracefully */
	CU_ASSERT_EQUAL( lwt_LineHaveNonBoundary2DIntersection(NULL, NULL), 0 );

	/* The pair of lines below is disjoint
	 * See https://trac.osgeo.org/postgis/ticket/6143 */
	ASSERT_NONBOUNDARY_INTERSECTION("LINESTRING(-1e12 -1e12, -1 1e-5)", "LINESTRING(1e5 -1e5, -1 -1e-11)", 0);

}

typedef struct {
	int include_universe;
	int reconstructed[7];
} MockCoveredFacesCtx;

struct LWT_BE_TOPOLOGY_T {
	MockCoveredFacesCtx *ctx;
};

static const char *
mock_lastErrorMessage(const LWT_BE_DATA *be)
{
	(void)be;
	return "mock topology backend error";
}

static LWT_ISO_FACE *
mock_getFaceWithinBox2D(const LWT_BE_TOPOLOGY *topo, const GBOX *box, uint64_t *numelems, int fields, int limit)
{
	LWT_ISO_FACE *faces;
	size_t n = 6;
	(void)box;
	(void)fields;
	(void)limit;

	if (topo->ctx->include_universe)
	{
		faces = lwalloc(sizeof(LWT_ISO_FACE));
		faces[0].face_id = 0;
		faces[0].mbr = lwalloc(sizeof(GBOX));
		gbox_init(faces[0].mbr);
		faces[0].mbr->xmin = 1.0;
		faces[0].mbr->ymin = 1.0;
		faces[0].mbr->xmax = 2.0;
		faces[0].mbr->ymax = 2.0;
		*numelems = 1;
		return faces;
	}

	faces = lwalloc(sizeof(LWT_ISO_FACE) * n);
	for (size_t i = 0; i < n; ++i)
	{
		faces[i].face_id = (LWT_ELEMID)(i + 1);
		faces[i].mbr = lwalloc(sizeof(GBOX));
		gbox_init(faces[i].mbr);
	}

	/* Face 1: strictly covered MBR [1,3]x[1,3] */
	faces[0].mbr->xmin = 1.0;
	faces[0].mbr->ymin = 1.0;
	faces[0].mbr->xmax = 3.0;
	faces[0].mbr->ymax = 3.0;

	/* Face 2: MBR [5,9]x[5,9] overlaps polygon hole [6,8]x[6,8] */
	faces[1].mbr->xmin = 5.0;
	faces[1].mbr->ymin = 5.0;
	faces[1].mbr->xmax = 9.0;
	faces[1].mbr->ymax = 9.0;

	/* Face 3: MBR [6,8]x[6,8] lies inside polygon hole */
	faces[2].mbr->xmin = 6.0;
	faces[2].mbr->ymin = 6.0;
	faces[2].mbr->xmax = 8.0;
	faces[2].mbr->ymax = 8.0;

	/* Face 4: degenerate zero-width MBR */
	faces[3].mbr->xmin = 2.0;
	faces[3].mbr->ymin = 1.0;
	faces[3].mbr->xmax = 2.0;
	faces[3].mbr->ymax = 3.0;

	/* Face 5: NULL MBR */
	lwfree(faces[4].mbr);
	faces[4].mbr = NULL;

	/* Face 6: non-finite MBR */
	faces[5].mbr->xmin = NAN;
	faces[5].mbr->ymin = 1.0;
	faces[5].mbr->xmax = INFINITY;
	faces[5].mbr->ymax = 3.0;

	*numelems = n;
	return faces;
}

static LWT_ISO_EDGE *
mock_getEdgeByFace(const LWT_BE_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t *numelems, int fields, const GBOX *box)
{
	LWT_ELEMID fid = ids[0];
	const char *wkt = NULL;
	LWT_ISO_EDGE *edge;
	(void)fields;
	(void)box;

	if (fid >= 0 && fid < 7)
		topo->ctx->reconstructed[fid]++;

	if (fid == 1)
		wkt = "LINESTRING(1 1,3 1,3 3,1 3,1 1)";
	else if (fid == 2)
		wkt = "LINESTRING(5 5,9 5,9 6,6 6,6 9,5 9,5 5)";
	else if (fid == 3)
		wkt = "LINESTRING(6 6,8 6,8 8,6 8,6 6)";
	else if (fid == 5)
		wkt = "LINESTRING(2 2,4 2,4 4,2 4,2 2)";
	else
	{
		*numelems = 0;
		return NULL;
	}

	edge = lwalloc(sizeof(LWT_ISO_EDGE));
	memset(edge, 0, sizeof(LWT_ISO_EDGE));
	edge->edge_id = fid * 10;
	edge->start_node = fid * 10;
	edge->end_node = fid * 10;
	edge->next_left = edge->edge_id;
	edge->next_right = -edge->edge_id;
	edge->face_left = fid;
	edge->face_right = 0;
	edge->geom = lwgeom_as_lwline(lwgeom_from_text(wkt));
	*numelems = 1;
	return edge;
}

static LWT_ELEMID *
mock_getRingEdges(const LWT_BE_TOPOLOGY *topo, LWT_ELEMID edge, uint64_t *numedges, int limit)
{
	LWT_ELEMID *edges;
	(void)limit;

	if (!topo || !topo->ctx || topo->ctx->include_universe || edge == 0)
	{
		if (numedges)
			*numedges = UINT64_MAX;
		return NULL;
	}

	edges = lwalloc(sizeof(LWT_ELEMID));
	edges[0] = edge;
	*numedges = 1;
	return edges;
}

static LWT_ISO_FACE *
mock_getFaceById(const LWT_BE_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t *numelems, int fields)
{
	LWT_ISO_FACE *face = lwalloc(sizeof(LWT_ISO_FACE));
	(void)topo;
	(void)fields;
	face->face_id = ids[0];
	face->mbr = NULL;
	*numelems = 1;
	return face;
}

static void
test_lwt_FindFacesCoveredByPolygon(void)
{
	MockCoveredFacesCtx ctx;
	struct LWT_BE_TOPOLOGY_T be_topo;
	LWT_BE_CALLBACKS cb;
	LWT_BE_IFACE iface;
	LWT_TOPOLOGY topo;
	LWGEOM *geom;
	LWPOLY *poly;
	LWT_ELEMID *ids;
	int nfaces = -1;

	memset(&ctx, 0, sizeof(ctx));
	memset(&cb, 0, sizeof(cb));
	be_topo.ctx = &ctx;
	cb.lastErrorMessage = mock_lastErrorMessage;
	cb.getFaceWithinBox2D = mock_getFaceWithinBox2D;
	cb.getEdgeByFace = mock_getEdgeByFace;
	cb.getRingEdges = mock_getRingEdges;
	cb.getFaceById = mock_getFaceById;

	iface.data = NULL;
	iface.cb = &cb;
	topo.be_iface = &iface;
	topo.be_topo = &be_topo;
	topo.srid = SRID_UNKNOWN;
	topo.precision = 0.0;
	topo.hasZ = 0;

	geom = lwgeom_from_text("POLYGON((0 0,10 0,10 10,0 10,0 0),(6 6,8 6,8 8,6 8,6 6))");
	CU_ASSERT_PTR_NOT_NULL_FATAL(geom);
	poly = lwgeom_as_lwpoly(geom);
	CU_ASSERT_PTR_NOT_NULL_FATAL(poly);

	ids = _lwt_FindFacesCoveredByPolygon(&topo, poly, 0.0, &nfaces);
	CU_ASSERT_EQUAL(nfaces, 3);
	CU_ASSERT_PTR_NOT_NULL_FATAL(ids);
	CU_ASSERT_EQUAL(ids[0], 1);
	CU_ASSERT_EQUAL(ids[1], 2);
	CU_ASSERT_EQUAL(ids[2], 5);
	/* Covered MBR face 1 must skip full face reconstruction; others fall back */
	CU_ASSERT_EQUAL(ctx.reconstructed[1], 0);
	CU_ASSERT_EQUAL(ctx.reconstructed[2], 1);
	CU_ASSERT_EQUAL(ctx.reconstructed[3], 1);
	CU_ASSERT_EQUAL(ctx.reconstructed[4], 1);
	CU_ASSERT_EQUAL(ctx.reconstructed[5], 1);
	CU_ASSERT_EQUAL(ctx.reconstructed[6], 1);
	lwfree(ids);

	/* Universe face 0 with a bogus covered MBR must not take the shortcut */
	memset(&ctx, 0, sizeof(ctx));
	ctx.include_universe = 1;
	cu_error_msg_reset();
	nfaces = 0;
	ids = _lwt_FindFacesCoveredByPolygon(&topo, poly, 0.0, &nfaces);
	CU_ASSERT_PTR_NULL(ids);
	CU_ASSERT_EQUAL(nfaces, -1);
	CU_ASSERT_STRING_EQUAL(cu_error_msg, "Could not get geometry of face 0");
	cu_error_msg_reset();

	lwgeom_free(geom);
}

extern int
_lwt_EdgeMoveWillHitStagedEdges(LWLINE *oldedge, LWLINE *newedge, LWLINE **staged_edges, int staged_edge_count);

static void
test_lwt_EdgeMoveWillHitStagedEdges(void)
{
	LWLINE *open_old = (LWLINE *)lwgeom_from_text("LINESTRING(0 0, 5 -1, 10 0)");
	LWLINE *open_new = (LWLINE *)lwgeom_from_text("LINESTRING(0 0, 5 3, 10 0)");
	LWLINE *open_hit = (LWLINE *)lwgeom_from_text("LINESTRING(0 0, 5 1, 10 0)");
	LWLINE *open_miss = (LWLINE *)lwgeom_from_text("LINESTRING(0 0, 5 4, 10 0)");
	LWLINE *closed_old = (LWLINE *)lwgeom_from_text("LINESTRING(0 0, 10 0, 10 10, 0 10, 0 0)");
	LWLINE *closed_new = (LWLINE *)lwgeom_from_text("LINESTRING(0 0, 15 0, 15 10, 0 10, 0 0)");
	LWLINE *closed_hit = (LWLINE *)lwgeom_from_text("LINESTRING(11 2, 14 8)");
	LWLINE *closed_miss = (LWLINE *)lwgeom_from_text("LINESTRING(20 2, 22 8)");
	LWLINE *z_open_old = (LWLINE *)lwgeom_from_text("LINESTRING Z (0 0 10, 5 0 10, 10 0 10)");
	LWLINE *z_open_new = (LWLINE *)lwgeom_from_text("LINESTRING Z (0 0 10, 5 2 10, 10 0 10)");
	LWLINE *z_open_hit = (LWLINE *)lwgeom_from_text("LINESTRING Z (0 0 10, 5 1 10, 10 0 10)");
	LWLINE *z_closed_old = (LWLINE *)lwgeom_from_text("LINESTRING Z (0 0 10, 10 0 10, 10 10 10, 0 10 10, 0 0 10)");
	LWLINE *z_closed_new = (LWLINE *)lwgeom_from_text("LINESTRING Z (0 0 10, 15 0 10, 15 10 10, 0 10 10, 0 0 10)");
	POINT4D pt;

	getPoint4d_p(z_open_new->points, 1, &pt);
	pt.z = NAN;
	ptarray_set_point4d(z_open_new->points, 1, &pt);

	getPoint4d_p(z_closed_new->points, 1, &pt);
	pt.z = NAN;
	ptarray_set_point4d(z_closed_new->points, 1, &pt);
	getPoint4d_p(z_closed_new->points, 2, &pt);
	pt.z = NAN;
	ptarray_set_point4d(z_closed_new->points, 2, &pt);

	CU_ASSERT_EQUAL(_lwt_EdgeMoveWillHitStagedEdges(open_old, open_new, &open_hit, 1), 1);
	CU_ASSERT_EQUAL(_lwt_EdgeMoveWillHitStagedEdges(open_old, open_new, &open_miss, 1), 0);
	CU_ASSERT_EQUAL(_lwt_EdgeMoveWillHitStagedEdges(closed_old, closed_new, &closed_hit, 1), 1);
	CU_ASSERT_EQUAL(_lwt_EdgeMoveWillHitStagedEdges(closed_old, closed_new, &closed_miss, 1), 0);
	CU_ASSERT_EQUAL(_lwt_EdgeMoveWillHitStagedEdges(z_open_old, z_open_new, &z_open_hit, 1), 1);
	CU_ASSERT_EQUAL(_lwt_EdgeMoveWillHitStagedEdges(z_open_old, z_open_new, &open_miss, 1), 0);
	CU_ASSERT_EQUAL(_lwt_EdgeMoveWillHitStagedEdges(z_closed_old, z_closed_new, &closed_hit, 1), 1);
	CU_ASSERT_EQUAL(_lwt_EdgeMoveWillHitStagedEdges(z_closed_old, z_closed_new, &closed_miss, 1), 0);

	lwline_free(open_old);
	lwline_free(open_new);
	lwline_free(open_hit);
	lwline_free(open_miss);
	lwline_free(closed_old);
	lwline_free(closed_new);
	lwline_free(closed_hit);
	lwline_free(closed_miss);
	lwline_free(z_open_old);
	lwline_free(z_open_new);
	lwline_free(z_open_hit);
	lwline_free(z_closed_old);
	lwline_free(z_closed_new);
}

void
topo_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("topology", NULL, NULL);
	PG_ADD_TEST(suite, test_lwt_IsTopoRingCCW_large_finite_coordinates);
	PG_ADD_TEST(suite, test_lwt_LineHaveNonBoundary2DIntersection);
	PG_ADD_TEST(suite, test_lwt_FindFacesCoveredByPolygon);
	PG_ADD_TEST(suite, test_lwt_EdgeMoveWillHitStagedEdges);
}

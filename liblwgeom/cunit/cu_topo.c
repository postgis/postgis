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

static void
test_lwt_node_line_with_edges_cross_corner(void)
{
	double y_lo = 1.0 / 3.0;
	double y_hi = nextafter(y_lo, INFINITY);
	LWLINE *line = (LWLINE *)lwgeom_from_text("LINESTRING(0 0, 3 1)");
	LWLINE *e0 = (LWLINE *)lwgeom_from_text("LINESTRING(1 0, 1 1)");
	POINTARRAY *pa_near = ptarray_construct_empty(0, 0, 2);
	POINT4D q0 = {1.0, y_lo, 0.0, 0.0};
	POINT4D q1 = {2.0, 0.6, 0.0, 0.0};
	LWLINE *e1;
	LWGEOM *edges[72];
	int nedges;

	CU_ASSERT_PTR_NOT_NULL_FATAL(line);
	CU_ASSERT_PTR_NOT_NULL_FATAL(e0);
	ptarray_append_point(pa_near, &q0, LW_TRUE);
	ptarray_append_point(pa_near, &q1, LW_TRUE);
	e1 = lwline_construct(SRID_UNKNOWN, NULL, pa_near);
	CU_ASSERT_PTR_NOT_NULL_FATAL(e1);
	CU_ASSERT_TRUE(y_hi > y_lo);
	CU_ASSERT_EQUAL(lwt_LineHaveNonBoundary2DIntersection(line, e1), 0);

	edges[0] = lwline_as_lwgeom(e0);
	edges[1] = lwline_as_lwgeom(e1);

	/* Test both small input (segment_tree == NULL) and large input (segment_tree != NULL) */
	for (int mode = 0; mode < 2; mode++)
	{
		LWGEOM *res;
		LWCOLLECTION *col;
		LWLINE *p0_line, *p1_line;
		POINT2D end0, start1;

		nedges = 2;
		if (mode == 1)
		{
			for (int k = 2; k < 72; k++)
			{
				POINTARRAY *pa = ptarray_construct_empty(0, 0, 2);
				POINT4D a = {10.0 + k, 0.0, 0.0, 0.0};
				POINT4D b = {10.0 + k, 1.0, 0.0, 0.0};
				ptarray_append_point(pa, &a, LW_TRUE);
				ptarray_append_point(pa, &b, LW_TRUE);
				edges[k] = lwline_as_lwgeom(lwline_construct(SRID_UNKNOWN, NULL, pa));
			}
			nedges = 72;
		}

		res = _lwt_node_line_with_edges(lwline_as_lwgeom(line), edges, nedges);
		CU_ASSERT_PTR_NOT_NULL_FATAL(res);
		col = lwgeom_as_lwcollection(res);
		CU_ASSERT_PTR_NOT_NULL_FATAL(col);
		CU_ASSERT_EQUAL(col->ngeoms, 2);

		p0_line = lwgeom_as_lwline(col->geoms[0]);
		p1_line = lwgeom_as_lwline(col->geoms[1]);
		CU_ASSERT_PTR_NOT_NULL_FATAL(p0_line);
		CU_ASSERT_PTR_NOT_NULL_FATAL(p1_line);

		getPoint2d_p(p0_line->points, p0_line->points->npoints - 1, &end0);
		getPoint2d_p(p1_line->points, 0, &start1);
		CU_ASSERT_DOUBLE_EQUAL(end0.x, 1.0, 0.0);
		CU_ASSERT_DOUBLE_EQUAL(start1.x, 1.0, 0.0);
		/* Round-to-nearest y_lo hits e1 at (1.0, y_lo), so 1-ULP corner y_hi must be chosen */
		CU_ASSERT_EQUAL(end0.y, y_hi);
		CU_ASSERT_EQUAL(start1.y, y_hi);
		CU_ASSERT_EQUAL(lwt_LineHaveNonBoundary2DIntersection(p0_line, e1), 0);
		CU_ASSERT_EQUAL(lwt_LineHaveNonBoundary2DIntersection(p1_line, e1), 0);

		lwgeom_free(res);
		if (mode == 1)
		{
			for (int k = 2; k < 72; k++)
				lwgeom_free(edges[k]);
		}
	}

	lwline_free(line);
	lwline_free(e0);
	lwline_free(e1);
}

typedef struct {
	LWT_ISO_NODE nodes[32];
	uint64_t nnodes;
	LWT_ISO_EDGE edges[32];
	uint64_t nedges;
	LWT_ELEMID next_node_id;
	LWT_ELEMID next_edge_id;
} MockMaxEdgesCtx;

typedef struct {
	MockMaxEdgesCtx *m;
} MockMaxEdgesTopo;

static const char *
me_lastErrorMessage(const LWT_BE_DATA *be)
{
	(void)be;
	return "mock max_edges error";
}

static LWT_ISO_NODE *
me_getNodeById(const LWT_BE_TOPOLOGY *t, const LWT_ELEMID *ids, uint64_t *numelems, int fields)
{
	MockMaxEdgesCtx *m = ((const MockMaxEdgesTopo *)t)->m;
	uint64_t req = *numelems, outn = 0;
	LWT_ISO_NODE *res = lwalloc(sizeof(LWT_ISO_NODE) * (req ? req : 1));
	(void)fields;
	for (uint64_t i = 0; i < req; i++)
	{
		for (uint64_t j = 0; j < m->nnodes; j++)
		{
			if (m->nodes[j].node_id == ids[i])
			{
				res[outn] = m->nodes[j];
				res[outn].geom = lwgeom_as_lwpoint(lwgeom_clone_deep(lwpoint_as_lwgeom(m->nodes[j].geom)));
				outn++;
				break;
			}
		}
	}
	*numelems = outn;
	if (!outn)
	{
		lwfree(res);
		return NULL;
	}
	return res;
}

static LWT_ISO_NODE *
me_getNodeWithinDistance2D(const LWT_BE_TOPOLOGY *t, const LWPOINT *pt, double dist, uint64_t *numelems, int fields, int64_t limit)
{
	MockMaxEdgesCtx *m = ((const MockMaxEdgesTopo *)t)->m;
	LWT_ISO_NODE *res;
	uint64_t outn = 0;
	(void)fields;
	if (limit < 0)
	{
		for (uint64_t i = 0; i < m->nnodes; i++)
		{
			if (lwgeom_mindistance2d(lwpoint_as_lwgeom(m->nodes[i].geom), lwpoint_as_lwgeom(pt)) <= dist)
			{
				*numelems = 1;
				return NULL;
			}
		}
		*numelems = 0;
		return NULL;
	}
	res = lwalloc(sizeof(LWT_ISO_NODE) * (m->nnodes ? m->nnodes : 1));
	for (uint64_t i = 0; i < m->nnodes; i++)
	{
		if (lwgeom_mindistance2d(lwpoint_as_lwgeom(m->nodes[i].geom), lwpoint_as_lwgeom(pt)) <= dist)
		{
			res[outn] = m->nodes[i];
			res[outn].geom = lwgeom_as_lwpoint(lwgeom_clone_deep(lwpoint_as_lwgeom(m->nodes[i].geom)));
			outn++;
			if (limit > 0 && outn >= (uint64_t)limit)
				break;
		}
	}
	*numelems = outn;
	if (!outn)
	{
		lwfree(res);
		return NULL;
	}
	return res;
}

static int
me_insertNodes(const LWT_BE_TOPOLOGY *t, LWT_ISO_NODE *nodes, uint64_t numelems)
{
	MockMaxEdgesCtx *m = ((const MockMaxEdgesTopo *)t)->m;
	for (uint64_t i = 0; i < numelems; i++)
	{
		if (nodes[i].node_id == -1)
			nodes[i].node_id = m->next_node_id++;
		m->nodes[m->nnodes] = nodes[i];
		m->nodes[m->nnodes].geom = lwgeom_as_lwpoint(lwgeom_clone_deep(lwpoint_as_lwgeom(nodes[i].geom)));
		m->nnodes++;
	}
	return 1;
}

static LWT_ISO_EDGE *
me_getEdgeById(const LWT_BE_TOPOLOGY *t, const LWT_ELEMID *ids, uint64_t *numelems, int fields)
{
	MockMaxEdgesCtx *m = ((const MockMaxEdgesTopo *)t)->m;
	uint64_t req = *numelems, outn = 0;
	LWT_ISO_EDGE *res = lwalloc(sizeof(LWT_ISO_EDGE) * (req ? req : 1));
	(void)fields;
	for (uint64_t i = 0; i < req; i++)
	{
		for (uint64_t j = 0; j < m->nedges; j++)
		{
			if (m->edges[j].edge_id == ids[i])
			{
				res[outn] = m->edges[j];
				res[outn].geom = lwgeom_as_lwline(lwgeom_clone_deep(lwline_as_lwgeom(m->edges[j].geom)));
				outn++;
				break;
			}
		}
	}
	*numelems = outn;
	if (!outn)
	{
		lwfree(res);
		return NULL;
	}
	return res;
}

static LWT_ISO_EDGE *
me_getEdgeWithinDistance2D(const LWT_BE_TOPOLOGY *t, const LWPOINT *pt, double dist, uint64_t *numelems, int fields, int64_t limit)
{
	MockMaxEdgesCtx *m = ((const MockMaxEdgesTopo *)t)->m;
	LWT_ISO_EDGE *res;
	uint64_t outn = 0;
	(void)fields;
	if (limit < 0)
	{
		for (uint64_t i = 0; i < m->nedges; i++)
		{
			if (lwgeom_mindistance2d(lwline_as_lwgeom(m->edges[i].geom), lwpoint_as_lwgeom(pt)) <= dist)
			{
				*numelems = 1;
				return NULL;
			}
		}
		*numelems = 0;
		return NULL;
	}
	res = lwalloc(sizeof(LWT_ISO_EDGE) * (m->nedges ? m->nedges : 1));
	for (uint64_t i = 0; i < m->nedges; i++)
	{
		if (lwgeom_mindistance2d(lwline_as_lwgeom(m->edges[i].geom), lwpoint_as_lwgeom(pt)) <= dist)
		{
			res[outn] = m->edges[i];
			res[outn].geom = lwgeom_as_lwline(lwgeom_clone_deep(lwline_as_lwgeom(m->edges[i].geom)));
			outn++;
			if (limit > 0 && outn >= (uint64_t)limit)
				break;
		}
	}
	*numelems = outn;
	if (!outn)
	{
		lwfree(res);
		return NULL;
	}
	return res;
}

static LWT_ELEMID
me_getNextEdgeId(const LWT_BE_TOPOLOGY *t)
{
	MockMaxEdgesCtx *m = ((const MockMaxEdgesTopo *)t)->m;
	return m->next_edge_id++;
}

static int
me_insertEdges(const LWT_BE_TOPOLOGY *t, LWT_ISO_EDGE *edges, uint64_t numelems)
{
	MockMaxEdgesCtx *m = ((const MockMaxEdgesTopo *)t)->m;
	for (uint64_t i = 0; i < numelems; i++)
	{
		if (edges[i].edge_id == -1)
			edges[i].edge_id = m->next_edge_id++;
		m->edges[m->nedges] = edges[i];
		m->edges[m->nedges].geom = lwgeom_as_lwline(lwgeom_clone_deep(lwline_as_lwgeom(edges[i].geom)));
		m->nedges++;
	}
	return (int)numelems;
}

static int
me_updateEdges(const LWT_BE_TOPOLOGY *t, const LWT_ISO_EDGE *sel, int sf, const LWT_ISO_EDGE *upd, int uf, const LWT_ISO_EDGE *exc, int ef)
{
	MockMaxEdgesCtx *m = ((const MockMaxEdgesTopo *)t)->m;
	int cnt = 0;
	for (uint64_t i = 0; i < m->nedges; i++)
	{
		LWT_ISO_EDGE *e = &m->edges[i];
		if ((sf & (LWT_COL_EDGE_EDGE_ID)) && e->edge_id != sel->edge_id)
			continue;
		if ((sf & (LWT_COL_EDGE_START_NODE)) && e->start_node != sel->start_node)
			continue;
		if ((sf & (LWT_COL_EDGE_END_NODE)) && e->end_node != sel->end_node)
			continue;
		if (exc && (ef & (LWT_COL_EDGE_EDGE_ID)) && e->edge_id == exc->edge_id)
			continue;
		if (uf & (LWT_COL_EDGE_START_NODE))
			e->start_node = upd->start_node;
		if (uf & (LWT_COL_EDGE_END_NODE))
			e->end_node = upd->end_node;
		if (uf & (LWT_COL_EDGE_NEXT_LEFT))
			e->next_left = upd->next_left;
		if (uf & (LWT_COL_EDGE_NEXT_RIGHT))
			e->next_right = upd->next_right;
		if (uf & (LWT_COL_EDGE_FACE_LEFT))
			e->face_left = upd->face_left;
		if (uf & (LWT_COL_EDGE_FACE_RIGHT))
			e->face_right = upd->face_right;
		if (uf & (LWT_COL_EDGE_GEOM))
		{
			lwline_free(e->geom);
			e->geom = lwgeom_as_lwline(lwgeom_clone_deep(lwline_as_lwgeom(upd->geom)));
		}
		cnt++;
	}
	return cnt;
}

static int
me_updateEdgesById(const LWT_BE_TOPOLOGY *t, const LWT_ISO_EDGE *edges, uint64_t numedges, int uf)
{
	int total = 0;
	for (uint64_t i = 0; i < numedges; i++)
		total += me_updateEdges(t, &edges[i], LWT_COL_EDGE_EDGE_ID, &edges[i], uf, NULL, 0);
	return total;
}

static int
me_updateTopoGeomEdgeSplit(const LWT_BE_TOPOLOGY *t, LWT_ELEMID se, LWT_ELEMID e1, LWT_ELEMID e2)
{
	(void)t;
	(void)se;
	(void)e1;
	(void)e2;
	return 1;
}

static LWT_ISO_NODE *
me_getNodeWithinBox2D(const LWT_BE_TOPOLOGY *t, const GBOX *box, uint64_t *numelems, int fields, int limit)
{
	MockMaxEdgesCtx *m = ((const MockMaxEdgesTopo *)t)->m;
	LWT_ISO_NODE *res = lwalloc(sizeof(LWT_ISO_NODE) * (m->nnodes ? m->nnodes : 1));
	uint64_t outn = 0;
	(void)fields;
	(void)limit;
	for (uint64_t i = 0; i < m->nnodes; i++)
	{
		const GBOX *nb = lwgeom_get_bbox(lwpoint_as_lwgeom(m->nodes[i].geom));
		if (!box || !nb || gbox_overlaps_2d(box, nb))
		{
			res[outn] = m->nodes[i];
			res[outn].geom = lwgeom_as_lwpoint(lwgeom_clone_deep(lwpoint_as_lwgeom(m->nodes[i].geom)));
			outn++;
		}
	}
	*numelems = outn;
	if (!outn)
	{
		lwfree(res);
		return NULL;
	}
	return res;
}

static LWT_ISO_EDGE *
me_getEdgeWithinBox2D(const LWT_BE_TOPOLOGY *t, const GBOX *box, uint64_t *numelems, int fields, int limit)
{
	MockMaxEdgesCtx *m = ((const MockMaxEdgesTopo *)t)->m;
	LWT_ISO_EDGE *res = lwalloc(sizeof(LWT_ISO_EDGE) * (m->nedges ? m->nedges : 1));
	uint64_t outn = 0;
	(void)fields;
	(void)limit;
	for (uint64_t i = 0; i < m->nedges; i++)
	{
		const GBOX *eb = lwgeom_get_bbox(lwline_as_lwgeom(m->edges[i].geom));
		if (!box || !eb || gbox_overlaps_2d(box, eb))
		{
			res[outn] = m->edges[i];
			res[outn].geom = lwgeom_as_lwline(lwgeom_clone_deep(lwline_as_lwgeom(m->edges[i].geom)));
			outn++;
		}
	}
	*numelems = outn;
	if (!outn)
	{
		lwfree(res);
		return NULL;
	}
	return res;
}

static LWT_ISO_EDGE *
me_getEdgeByNode(const LWT_BE_TOPOLOGY *t, const LWT_ELEMID *ids, uint64_t *numelems, int fields)
{
	MockMaxEdgesCtx *m = ((const MockMaxEdgesTopo *)t)->m;
	LWT_ISO_EDGE *res = lwalloc(sizeof(LWT_ISO_EDGE) * (m->nedges ? m->nedges : 1));
	uint64_t req = *numelems, outn = 0;
	(void)fields;
	for (uint64_t j = 0; j < m->nedges; j++)
	{
		for (uint64_t i = 0; i < req; i++)
		{
			if (m->edges[j].start_node == ids[i] || m->edges[j].end_node == ids[i])
			{
				res[outn] = m->edges[j];
				res[outn].geom = lwgeom_as_lwline(lwgeom_clone_deep(lwline_as_lwgeom(m->edges[j].geom)));
				outn++;
				break;
			}
		}
	}
	*numelems = outn;
	if (!outn)
	{
		lwfree(res);
		return NULL;
	}
	return res;
}

static int
me_updateNodesById(const LWT_BE_TOPOLOGY *t, const LWT_ISO_NODE *nodes, uint64_t numnodes, int uf)
{
	MockMaxEdgesCtx *m = ((const MockMaxEdgesTopo *)t)->m;
	for (uint64_t i = 0; i < numnodes; i++)
	{
		for (uint64_t j = 0; j < m->nnodes; j++)
		{
			if (m->nodes[j].node_id == nodes[i].node_id && (uf & (LWT_COL_NODE_CONTAINING_FACE)))
				m->nodes[j].containing_face = nodes[i].containing_face;
		}
	}
	return (int)numnodes;
}

static int
me_updateNodes(const LWT_BE_TOPOLOGY *t,
	       const LWT_ISO_NODE *sel_node,
	       int sel_fields,
	       const LWT_ISO_NODE *upd_node,
	       int upd_fields,
	       const LWT_ISO_NODE *exc_node,
	       int exc_fields)
{
	MockMaxEdgesCtx *m = ((const MockMaxEdgesTopo *)t)->m;
	int cnt = 0;
	for (uint64_t j = 0; j < m->nnodes; j++)
	{
		LWT_ISO_NODE *n = &m->nodes[j];
		if ((sel_fields & (LWT_COL_NODE_NODE_ID)) && n->node_id != sel_node->node_id)
			continue;
		if (exc_node && (exc_fields & (LWT_COL_NODE_NODE_ID)) && n->node_id == exc_node->node_id)
			continue;
		if (upd_fields & (LWT_COL_NODE_CONTAINING_FACE))
			n->containing_face = upd_node->containing_face;
		cnt++;
	}
	return cnt;
}

static LWT_ISO_EDGE *
me_getClosestEdge(const LWT_BE_TOPOLOGY *t, const LWPOINT *pt, uint64_t *numelems, int fields)
{
	MockMaxEdgesCtx *m = ((const MockMaxEdgesTopo *)t)->m;
	double best = INFINITY;
	uint64_t best_i = 0;
	LWT_ISO_EDGE *res;
	(void)fields;
	if (!m->nedges)
	{
		*numelems = 0;
		return NULL;
	}
	for (uint64_t i = 0; i < m->nedges; i++)
	{
		double d = lwgeom_mindistance2d(lwline_as_lwgeom(m->edges[i].geom), lwpoint_as_lwgeom(pt));
		if (d < best)
		{
			best = d;
			best_i = i;
		}
	}
	res = lwalloc(sizeof(LWT_ISO_EDGE));
	res[0] = m->edges[best_i];
	res[0].geom = lwgeom_as_lwline(lwgeom_clone_deep(lwline_as_lwgeom(m->edges[best_i].geom)));
	*numelems = 1;
	return res;
}

static LWT_ISO_FACE *
me_getFaceWithinBox2D(const LWT_BE_TOPOLOGY *t, const GBOX *box, uint64_t *numelems, int fields, int limit)
{
	(void)t;
	(void)box;
	(void)fields;
	(void)limit;
	*numelems = 0;
	return NULL;
}

static LWT_ISO_FACE *
me_getFaceById(const LWT_BE_TOPOLOGY *t, const LWT_ELEMID *ids, uint64_t *numelems, int fields)
{
	(void)t;
	(void)ids;
	(void)fields;
	*numelems = 0;
	return NULL;
}

static LWT_ELEMID *
me_getRingEdges(const LWT_BE_TOPOLOGY *t, LWT_ELEMID edge, uint64_t *numedges, int limit)
{
	MockMaxEdgesCtx *m = ((const MockMaxEdgesTopo *)t)->m;
	size_t cap = m->nedges * 2 + 2;
	LWT_ELEMID *res = lwalloc(sizeof(LWT_ELEMID) * cap);
	LWT_ELEMID cur = edge;
	uint64_t count = 0;

	while (count < cap)
	{
		LWT_ELEMID eid = cur > 0 ? cur : -cur;
		const LWT_ISO_EDGE *e = NULL;
		if (limit > 0 && count >= (uint64_t)limit)
			break;
		for (uint64_t i = 0; i < m->nedges; i++)
		{
			if (m->edges[i].edge_id == eid)
			{
				e = &m->edges[i];
				break;
			}
		}
		if (!e)
		{
			lwfree(res);
			*numedges = UINT64_MAX;
			return NULL;
		}
		res[count++] = cur;
		cur = (cur > 0) ? e->next_left : e->next_right;
		if (cur == edge)
			break;
	}
	*numedges = count;
	return res;
}

static void
me_ctx_free(MockMaxEdgesCtx *m)
{
	for (uint64_t i = 0; i < m->nnodes; i++)
		lwpoint_free(m->nodes[i].geom);
	for (uint64_t i = 0; i < m->nedges; i++)
		lwline_free(m->edges[i].geom);
}

static void
test_lwt_AddLine_max_edges_resplit(void)
{
	LWT_BE_CALLBACKS cb;
	LWT_BE_IFACE iface;
	LWLINE *l1 = (LWLINE *)lwgeom_from_text("LINESTRING(10.9 60,11.1 60)");
	LWLINE *l2 = (LWLINE *)lwgeom_from_text("LINESTRING(9.9 60.5,10.000000000000002 60.5)");
	LWLINE *l3 = (LWLINE *)lwgeom_from_text("LINESTRING(9 61,11 60.00000000000002)");

	memset(&cb, 0, sizeof(cb));
	cb.lastErrorMessage = me_lastErrorMessage;
	cb.getNodeById = me_getNodeById;
	cb.getNodeWithinDistance2D = me_getNodeWithinDistance2D;
	cb.insertNodes = me_insertNodes;
	cb.getEdgeById = me_getEdgeById;
	cb.getEdgeWithinDistance2D = me_getEdgeWithinDistance2D;
	cb.getNextEdgeId = me_getNextEdgeId;
	cb.insertEdges = me_insertEdges;
	cb.updateEdges = me_updateEdges;
	cb.updateEdgesById = me_updateEdgesById;
	cb.updateTopoGeomEdgeSplit = me_updateTopoGeomEdgeSplit;
	cb.getNodeWithinBox2D = me_getNodeWithinBox2D;
	cb.getEdgeWithinBox2D = me_getEdgeWithinBox2D;
	cb.getEdgeByNode = me_getEdgeByNode;
	cb.updateNodes = me_updateNodes;
	cb.updateNodesById = me_updateNodesById;
	cb.getClosestEdge = me_getClosestEdge;
	cb.getFaceWithinBox2D = me_getFaceWithinBox2D;
	cb.getFaceById = me_getFaceById;
	cb.getRingEdges = me_getRingEdges;
	iface.data = NULL;
	iface.cb = &cb;

	for (int max_edges = 2; max_edges <= 3; max_edges++)
	{
		MockMaxEdgesCtx ctx;
		MockMaxEdgesTopo be_topo;
		LWT_TOPOLOGY topo;
		LWT_ELEMID *ids;
		int nedges = 0;

		memset(&ctx, 0, sizeof(ctx));
		ctx.next_node_id = 1;
		ctx.next_edge_id = 1;
		be_topo.m = &ctx;

		topo.be_iface = &iface;
		topo.be_topo = (LWT_BE_TOPOLOGY *)&be_topo;
		topo.srid = SRID_UNKNOWN;
		topo.precision = 0.0;
		topo.hasZ = 0;

		ids = lwt_AddLine(&topo, l1, 0.0, &nedges, -1);
		CU_ASSERT_PTR_NOT_NULL_FATAL(ids);
		CU_ASSERT_EQUAL(nedges, 1);
		lwfree(ids);

		ids = lwt_AddLine(&topo, l2, 0.0, &nedges, -1);
		CU_ASSERT_PTR_NOT_NULL_FATAL(ids);
		CU_ASSERT_EQUAL(nedges, 1);
		lwfree(ids);

		cu_error_msg_reset();
		ids = lwt_AddLine(&topo, l3, 0.0, &nedges, max_edges);
		if (max_edges == 2)
		{
			CU_ASSERT_PTR_NULL(ids);
			CU_ASSERT_STRING_EQUAL(
			    cu_error_msg, "Adding line to topology requires creating more edges than the requested limit of 2");
			cu_error_msg_reset();
		}
		else
		{
			CU_ASSERT_PTR_NOT_NULL_FATAL(ids);
			CU_ASSERT_EQUAL(nedges, 2);
			CU_ASSERT_EQUAL(ctx.nedges, 5);
			lwfree(ids);
		}
		me_ctx_free(&ctx);
	}

	lwline_free(l1);
	lwline_free(l2);
	lwline_free(l3);
}

static int
topo_suite_init(void)
{
	initGEOS(lwnotice, lwgeom_geos_error);
	return 0;
}

void
topo_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("topology", topo_suite_init, NULL);
	PG_ADD_TEST(suite, test_lwt_IsTopoRingCCW_large_finite_coordinates);
	PG_ADD_TEST(suite, test_lwt_LineHaveNonBoundary2DIntersection);
	PG_ADD_TEST(suite, test_lwt_FindFacesCoveredByPolygon);
	PG_ADD_TEST(suite, test_lwt_EdgeMoveWillHitStagedEdges);
	PG_ADD_TEST(suite, test_lwt_node_line_with_edges_cross_corner);
	PG_ADD_TEST(suite, test_lwt_AddLine_max_edges_resplit);
}

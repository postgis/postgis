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

#include <float.h>
#include <math.h>
#include <string.h>

#include "liblwgeom_internal.h"
#include "topo/liblwgeom_topo.h"
#include "topo/liblwgeom_topo_internal.h"
#include "topo/lwt_edgeend.h"
#include "topo/lwt_edgeend_star.h"
#include "topo/lwt_node_edges.h"
#include "lwgeom_geos.h"
#include "cu_tester.h"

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
static inline void
assert_nonboundary_intersection(const char *wkt1, const char *wkt2, int expected, const char *file, int line)
{
	LWLINE *l1 = (LWLINE *)lwgeom_from_text(wkt1);
	LWLINE *l2 = (LWLINE *)lwgeom_from_text(wkt2);
	CU_assertImplementation(lwt_LineHaveNonBoundary2DIntersection(l1, l2) == expected,
				(unsigned int)line,
				"lwt_LineHaveNonBoundary2DIntersection(l1, l2) == expected",
				file,
				"",
				CU_FALSE);
	CU_assertImplementation(lwt_LineHaveNonBoundary2DIntersection(l2, l1) == expected,
				(unsigned int)line,
				"lwt_LineHaveNonBoundary2DIntersection(l2, l1) == expected",
				file,
				"",
				CU_FALSE);
	lwline_free(l1);
	lwline_free(l2);
}

#define ASSERT_NONBOUNDARY_INTERSECTION(wkt1, wkt2, expected) \
	assert_nonboundary_intersection((wkt1), (wkt2), (expected), __FILE__, __LINE__)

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

	iface = (LWT_BE_IFACE){.cb = &cb};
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
	CU_ASSERT_STRING_EQUAL(cu_error_msg, "_lwt_FindFacesCoveredByPolygon: Could not get geometry of face 0");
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
	LWLINE *tall_old = (LWLINE *)lwgeom_from_text("LINESTRING(-10 1, -10 1000, 10 1000, 10 1, -10 1)");
	LWLINE *tall_new = (LWLINE *)lwgeom_from_text("LINESTRING(-10 1, -10 1000, 10 1000, 10 1, 0 0, -10 1)");
	LWLINE *tall_hit = (LWLINE *)lwgeom_from_text("LINESTRING(-2 0.5, 2 0.5)");
	LWLINE *tall_miss = (LWLINE *)lwgeom_from_text("LINESTRING(-2 500, 2 500)");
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
	CU_ASSERT_EQUAL(_lwt_EdgeMoveWillHitStagedEdges(tall_old, tall_new, &tall_hit, 1), 1);
	CU_ASSERT_EQUAL(_lwt_EdgeMoveWillHitStagedEdges(tall_old, tall_new, &tall_miss, 1), 0);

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
	lwline_free(tall_old);
	lwline_free(tall_new);
	lwline_free(tall_hit);
	lwline_free(tall_miss);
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
	LWT_ISO_NODE *nodes;
	uint64_t nnodes;
	uint64_t cap_nodes;
	LWT_ISO_EDGE *edges;
	uint64_t nedges;
	uint64_t cap_edges;
	LWT_ISO_FACE *faces;
	uint64_t nfaces;
	uint64_t cap_faces;
	LWT_ELEMID next_node_id;
	LWT_ELEMID next_edge_id;
	LWT_ELEMID next_face_id;
	int last_node_fields;
	int64_t last_node_limit;
	uint64_t last_node_returned;
	int last_edge_fields;
	int64_t last_edge_limit;
	uint64_t last_edge_returned;
	int saw_insert_node_geom;
	int saw_insert_edge_geom;
	int saw_insert_face_mbr;
	int saw_get_edge_by_face_box;
	int saw_get_node_by_face_box;
	uint64_t get_edge_by_face_candidates;
	uint64_t get_node_by_face_candidates;
	uint64_t last_closest_count;
	uint64_t last_box_count;
	int closest_force_first_only;
	uint32_t cosnap_removal_checks;
	uint64_t edge_updates;
	uint64_t edge_update_calls;
	uint64_t edge_update_batch_sizes[4];
	uint64_t edge_update_fail_call;
	int edge_update_fail_ret;
	int last_edge_update_fields;
	uint64_t node_updates;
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
	m->last_node_fields = fields;
	m->last_node_limit = limit;
	m->last_node_returned = 0;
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
			res[outn].geom = (fields & LWT_COL_NODE_GEOM)
					     ? lwgeom_as_lwpoint(lwgeom_clone_deep(lwpoint_as_lwgeom(m->nodes[i].geom)))
					     : NULL;
			outn++;
			if (limit > 0 && outn >= (uint64_t)limit)
				break;
		}
	}
	*numelems = outn;
	m->last_node_returned = outn;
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
		if (m->nnodes == m->cap_nodes)
		{
			m->cap_nodes = m->cap_nodes ? m->cap_nodes * 2 : 64;
			m->nodes = m->nodes ? lwrealloc(m->nodes, sizeof(LWT_ISO_NODE) * m->cap_nodes)
					    : lwalloc(sizeof(LWT_ISO_NODE) * m->cap_nodes);
		}
		if (nodes[i].node_id == -1)
			nodes[i].node_id = m->next_node_id++;
		if (nodes[i].geom)
			m->saw_insert_node_geom = 1;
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
	m->last_edge_fields = fields;
	m->last_edge_limit = limit;
	m->last_edge_returned = 0;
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
			res[outn].geom = (fields & LWT_COL_EDGE_GEOM)
					     ? lwgeom_as_lwline(lwgeom_clone_deep(lwline_as_lwgeom(m->edges[i].geom)))
					     : NULL;
			outn++;
			if (limit > 0 && outn >= (uint64_t)limit)
				break;
		}
	}
	*numelems = outn;
	m->last_edge_returned = outn;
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
		if (m->nedges == m->cap_edges)
		{
			m->cap_edges = m->cap_edges ? m->cap_edges * 2 : 64;
			m->edges = m->edges ? lwrealloc(m->edges, sizeof(LWT_ISO_EDGE) * m->cap_edges)
					    : lwalloc(sizeof(LWT_ISO_EDGE) * m->cap_edges);
		}
		if (edges[i].edge_id == -1)
			edges[i].edge_id = m->next_edge_id++;
		if (edges[i].geom)
			m->saw_insert_edge_geom = 1;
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
		m->edge_updates++;
		cnt++;
	}
	return cnt;
}

static int
me_updateEdgesById(const LWT_BE_TOPOLOGY *t, const LWT_ISO_EDGE *edges, uint64_t numedges, int uf)
{
	MockMaxEdgesCtx *m = ((const MockMaxEdgesTopo *)t)->m;
	int total = 0;
	if (m->edge_update_calls < 4)
		m->edge_update_batch_sizes[m->edge_update_calls] = numedges;
	m->edge_update_calls++;
	m->last_edge_update_fields = uf;
	if (m->edge_update_fail_call && m->edge_update_calls == m->edge_update_fail_call)
		return m->edge_update_fail_ret;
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

static int
me_updateTopoGeomFaceSplit(const LWT_BE_TOPOLOGY *t, LWT_ELEMID sf, LWT_ELEMID f1, LWT_ELEMID f2)
{
	(void)t;
	(void)sf;
	(void)f1;
	(void)f2;
	return 1;
}

static int
me_checkTopoGeomRemEdge(const LWT_BE_TOPOLOGY *t, LWT_ELEMID edge, LWT_ELEMID left, LWT_ELEMID right)
{
	(void)t;
	(void)edge;
	(void)left;
	(void)right;
	/* The mock stores no TopoGeometry references. */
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
	m->last_box_count = outn;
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
			{
				m->nodes[j].containing_face = nodes[i].containing_face;
				m->node_updates++;
			}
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
		m->node_updates++;
		cnt++;
	}
	return cnt;
}

static LWT_ISO_EDGE *
me_getClosestEdge(const LWT_BE_TOPOLOGY *t, const LWPOINT *pt, uint64_t *numelems, int fields)
{
	MockMaxEdgesCtx *m = ((const MockMaxEdgesTopo *)t)->m;
	double *dists;
	double best = INFINITY;
	uint64_t best_i = 0;
	double scale = 1.0;
	double d_cutoff;
	LWT_ISO_EDGE *res;
	uint64_t outn = 0;
	(void)fields;
	if (!m->nedges)
	{
		*numelems = 0;
		m->last_closest_count = 0;
		return NULL;
	}
	if (m->closest_force_first_only)
	{
		res = lwalloc(sizeof(LWT_ISO_EDGE));
		res[0] = m->edges[0];
		res[0].geom = lwgeom_as_lwline(lwgeom_clone_deep(lwline_as_lwgeom(m->edges[0].geom)));
		*numelems = 1;
		m->last_closest_count = 1;
		return res;
	}
	dists = lwalloc(sizeof(double) * m->nedges);
	if (pt->point && pt->point->npoints > 0)
	{
		const POINT2D *qp = getPoint2d_cp(pt->point, 0);
		scale = FP_MAX(scale, FP_MAX(fabs(qp->x), fabs(qp->y)));
	}
	for (uint64_t i = 0; i < m->nedges; i++)
	{
		dists[i] = lwgeom_mindistance2d(lwline_as_lwgeom(m->edges[i].geom), lwpoint_as_lwgeom(pt));
		if (dists[i] < best)
		{
			best = dists[i];
			best_i = i;
		}
	}
	{
		const GBOX *eb0 = lwgeom_get_bbox(lwline_as_lwgeom(m->edges[best_i].geom));
		if (eb0)
		{
			scale = FP_MAX(scale, FP_MAX(fabs(eb0->xmin), fabs(eb0->xmax)));
			scale = FP_MAX(scale, FP_MAX(fabs(eb0->ymin), fabs(eb0->ymax)));
		}
	}
	res = lwalloc(sizeof(LWT_ISO_EDGE) * m->nedges);
	res[outn] = m->edges[best_i];
	res[outn].geom = lwgeom_as_lwline(lwgeom_clone_deep(lwline_as_lwgeom(m->edges[best_i].geom)));
	outn++;
	for (uint64_t i = 0; i < m->nedges; i++)
	{
		double cand_scale = scale;
		const GBOX *eb;
		if (i == best_i)
			continue;
		eb = lwgeom_get_bbox(lwline_as_lwgeom(m->edges[i].geom));
		if (eb)
		{
			cand_scale = FP_MAX(cand_scale, FP_MAX(fabs(eb->xmin), fabs(eb->xmax)));
			cand_scale = FP_MAX(cand_scale, FP_MAX(fabs(eb->ymin), fabs(eb->ymax)));
		}
		d_cutoff = best + fmax(best * 1e-11, 65536.0 * DBL_EPSILON * cand_scale);
		if (dists[i] <= d_cutoff)
		{
			res[outn] = m->edges[i];
			res[outn].geom = lwgeom_as_lwline(lwgeom_clone_deep(lwline_as_lwgeom(m->edges[i].geom)));
			outn++;
		}
	}
	lwfree(dists);
	*numelems = outn;
	m->last_closest_count = outn;
	return res;
}

static LWT_ISO_FACE *
me_getFaceWithinBox2D(const LWT_BE_TOPOLOGY *t, const GBOX *box, uint64_t *numelems, int fields, int limit)
{
	MockMaxEdgesCtx *m = ((const MockMaxEdgesTopo *)t)->m;
	LWT_ISO_FACE *res;
	uint64_t outn = 0;
	(void)limit;
	if (!m->nfaces)
	{
		*numelems = 0;
		return NULL;
	}
	res = lwalloc(sizeof(LWT_ISO_FACE) * m->nfaces);
	for (uint64_t i = 0; i < m->nfaces; i++)
	{
		if (m->faces[i].face_id == 0)
			continue;
		if (!box || !m->faces[i].mbr || gbox_overlaps_2d(box, m->faces[i].mbr))
		{
			res[outn].face_id = m->faces[i].face_id;
			if ((fields & LWT_COL_FACE_MBR) && m->faces[i].mbr)
			{
				res[outn].mbr = lwalloc(sizeof(GBOX));
				*res[outn].mbr = *m->faces[i].mbr;
			}
			else
			{
				res[outn].mbr = NULL;
			}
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

static LWT_ISO_FACE *
me_getFaceById(const LWT_BE_TOPOLOGY *t, const LWT_ELEMID *ids, uint64_t *numelems, int fields)
{
	MockMaxEdgesCtx *m = ((const MockMaxEdgesTopo *)t)->m;
	uint64_t req = *numelems, outn = 0;
	LWT_ISO_FACE *res;
	(void)fields;
	if (!m->nfaces || !req)
	{
		*numelems = 0;
		return NULL;
	}
	res = lwalloc(sizeof(LWT_ISO_FACE) * req);
	for (uint64_t i = 0; i < req; i++)
	{
		for (uint64_t j = 0; j < m->nfaces; j++)
		{
			if (m->faces[j].face_id == ids[i])
			{
				res[outn].face_id = m->faces[j].face_id;
				if (m->faces[j].mbr)
				{
					res[outn].mbr = lwalloc(sizeof(GBOX));
					*res[outn].mbr = *m->faces[j].mbr;
				}
				else
				{
					res[outn].mbr = NULL;
				}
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
me_insertFaces(const LWT_BE_TOPOLOGY *t, LWT_ISO_FACE *faces, uint64_t numelems)
{
	MockMaxEdgesCtx *m = ((const MockMaxEdgesTopo *)t)->m;
	for (uint64_t i = 0; i < numelems; i++)
	{
		if (m->nfaces == m->cap_faces)
		{
			m->cap_faces = m->cap_faces ? m->cap_faces * 2 : 16;
			m->faces = m->faces ? lwrealloc(m->faces, sizeof(LWT_ISO_FACE) * m->cap_faces)
					    : lwalloc(sizeof(LWT_ISO_FACE) * m->cap_faces);
		}
		if (faces[i].face_id == -1)
			faces[i].face_id = m->next_face_id++;
		if (faces[i].mbr)
			m->saw_insert_face_mbr = 1;
		m->faces[m->nfaces].face_id = faces[i].face_id;
		if (faces[i].mbr)
		{
			m->faces[m->nfaces].mbr = lwalloc(sizeof(GBOX));
			*m->faces[m->nfaces].mbr = *faces[i].mbr;
		}
		else
		{
			m->faces[m->nfaces].mbr = NULL;
		}
		m->nfaces++;
	}
	return (int)numelems;
}

static uint64_t
me_updateFacesById(const LWT_BE_TOPOLOGY *t, const LWT_ISO_FACE *faces, uint64_t numfaces)
{
	MockMaxEdgesCtx *m = ((const MockMaxEdgesTopo *)t)->m;
	for (uint64_t i = 0; i < numfaces; i++)
	{
		for (uint64_t j = 0; j < m->nfaces; j++)
		{
			if (m->faces[j].face_id == faces[i].face_id && faces[i].mbr)
			{
				if (!m->faces[j].mbr)
					m->faces[j].mbr = lwalloc(sizeof(GBOX));
				*m->faces[j].mbr = *faces[i].mbr;
			}
		}
	}
	return numfaces;
}

static LWT_ISO_EDGE *
me_getEdgeByFace(const LWT_BE_TOPOLOGY *t, const LWT_ELEMID *ids, uint64_t *numelems, int fields, const GBOX *box)
{
	MockMaxEdgesCtx *m = ((const MockMaxEdgesTopo *)t)->m;
	LWT_ISO_EDGE *res = lwalloc(sizeof(LWT_ISO_EDGE) * (m->nedges ? m->nedges : 1));
	uint64_t req = *numelems, outn = 0;
	(void)fields;
	if (box)
		m->saw_get_edge_by_face_box = 1;
	for (uint64_t i = 0; i < m->nedges; i++)
	{
		int face_match = 0;
		const GBOX *eb;
		for (uint64_t j = 0; j < req; j++)
		{
			if (m->edges[i].face_left == ids[j] || m->edges[i].face_right == ids[j])
			{
				face_match = 1;
				break;
			}
		}
		if (!face_match)
			continue;
		eb = lwgeom_get_bbox(lwline_as_lwgeom(m->edges[i].geom));
		if (box && eb && !gbox_overlaps_2d(box, eb))
			continue;
		res[outn] = m->edges[i];
		res[outn].geom = lwgeom_as_lwline(lwgeom_clone_deep(lwline_as_lwgeom(m->edges[i].geom)));
		outn++;
	}
	m->get_edge_by_face_candidates = outn;
	*numelems = outn;
	if (!outn)
	{
		lwfree(res);
		return NULL;
	}
	return res;
}

static LWT_ISO_NODE *
me_getNodeByFace(const LWT_BE_TOPOLOGY *t, const LWT_ELEMID *ids, uint64_t *numelems, int fields, const GBOX *box)
{
	MockMaxEdgesCtx *m = ((const MockMaxEdgesTopo *)t)->m;
	LWT_ISO_NODE *res = lwalloc(sizeof(LWT_ISO_NODE) * (m->nnodes ? m->nnodes : 1));
	uint64_t req = *numelems, outn = 0;
	(void)fields;
	if (box)
		m->saw_get_node_by_face_box = 1;
	for (uint64_t i = 0; i < m->nnodes; i++)
	{
		int face_match = 0;
		const GBOX *nb;
		for (uint64_t j = 0; j < req; j++)
		{
			if (m->nodes[i].containing_face == ids[j])
			{
				face_match = 1;
				break;
			}
		}
		if (!face_match)
			continue;
		nb = lwgeom_get_bbox(lwpoint_as_lwgeom(m->nodes[i].geom));
		if (box && nb && !gbox_overlaps_2d(box, nb))
			continue;
		res[outn] = m->nodes[i];
		res[outn].geom = lwgeom_as_lwpoint(lwgeom_clone_deep(lwpoint_as_lwgeom(m->nodes[i].geom)));
		outn++;
	}
	m->get_node_by_face_candidates = outn;
	*numelems = outn;
	if (!outn)
	{
		lwfree(res);
		return NULL;
	}
	return res;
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
me_ctx_init(MockMaxEdgesCtx *m, bool with_universe)
{
	memset(m, 0, sizeof(*m));
	m->next_node_id = 1;
	m->next_edge_id = 1;
	m->next_face_id = 1;
	if (with_universe)
	{
		m->cap_faces = 16;
		m->faces = lwalloc(sizeof(LWT_ISO_FACE) * m->cap_faces);
		m->faces[0].face_id = 0;
		m->faces[0].mbr = NULL;
		m->nfaces = 1;
	}
}

static void
me_ctx_free(MockMaxEdgesCtx *m)
{
	for (uint64_t i = 0; i < m->nnodes; i++)
		lwpoint_free(m->nodes[i].geom);
	for (uint64_t i = 0; i < m->nedges; i++)
		lwline_free(m->edges[i].geom);
	for (uint64_t i = 0; i < m->nfaces; i++)
	{
		if (m->faces[i].mbr)
			lwfree(m->faces[i].mbr);
	}
	if (m->nodes)
		lwfree(m->nodes);
	if (m->edges)
		lwfree(m->edges);
	if (m->faces)
		lwfree(m->faces);
}

static void
me_setup_topo(LWT_BE_CALLBACKS *cb,
	      LWT_BE_IFACE *iface,
	      MockMaxEdgesCtx *ctx,
	      MockMaxEdgesTopo *be_topo,
	      LWT_TOPOLOGY *topo,
	      bool with_universe)
{
	memset(cb, 0, sizeof(*cb));
	cb->lastErrorMessage = me_lastErrorMessage;
	cb->getNodeById = me_getNodeById;
	cb->getNodeWithinDistance2D = me_getNodeWithinDistance2D;
	cb->insertNodes = me_insertNodes;
	cb->getEdgeById = me_getEdgeById;
	cb->getEdgeWithinDistance2D = me_getEdgeWithinDistance2D;
	cb->getNextEdgeId = me_getNextEdgeId;
	cb->insertEdges = me_insertEdges;
	cb->updateEdges = me_updateEdges;
	cb->updateEdgesById = me_updateEdgesById;
	cb->updateTopoGeomEdgeSplit = me_updateTopoGeomEdgeSplit;
	cb->updateTopoGeomFaceSplit = me_updateTopoGeomFaceSplit;
	cb->checkTopoGeomRemEdge = me_checkTopoGeomRemEdge;
	cb->getNodeWithinBox2D = me_getNodeWithinBox2D;
	cb->getEdgeWithinBox2D = me_getEdgeWithinBox2D;
	cb->getEdgeByNode = me_getEdgeByNode;
	cb->getEdgeByFace = me_getEdgeByFace;
	cb->getNodeByFace = me_getNodeByFace;
	cb->updateNodes = me_updateNodes;
	cb->updateNodesById = me_updateNodesById;
	cb->getClosestEdge = me_getClosestEdge;
	cb->getFaceWithinBox2D = me_getFaceWithinBox2D;
	cb->getFaceById = me_getFaceById;
	cb->insertFaces = me_insertFaces;
	cb->updateFacesById = me_updateFacesById;
	cb->getRingEdges = me_getRingEdges;
	*iface = (LWT_BE_IFACE){.cb = cb};

	me_ctx_init(ctx, with_universe);
	be_topo->m = ctx;
	topo->be_iface = iface;
	topo->be_topo = (LWT_BE_TOPOLOGY *)be_topo;
	topo->srid = SRID_UNKNOWN;
	topo->precision = 0.0;
	topo->hasZ = 0;
}

typedef struct {
	LWT_BE_CALLBACKS callbacks;
	LWT_BE_IFACE iface;
	MockMaxEdgesTopo backend;
} MockTopologyBackend;

static void
setup_mock_topology(MockTopologyBackend *backend, MockMaxEdgesCtx *ctx, LWT_TOPOLOGY *topo, bool with_universe)
{ me_setup_topo(&backend->callbacks, &backend->iface, ctx, &backend->backend, topo, with_universe); }

static void
me_setup_legacy_topo(MockTopologyBackend *backend, MockMaxEdgesCtx *ctx, LWT_TOPOLOGY *topo)
{
	setup_mock_topology(backend, ctx, topo, false);
	ctx->cap_nodes = 32;
	ctx->nodes = lwalloc(sizeof(LWT_ISO_NODE) * ctx->cap_nodes);
	memset(ctx->nodes, 0, sizeof(LWT_ISO_NODE) * ctx->cap_nodes);
	ctx->cap_edges = 32;
	ctx->edges = lwalloc(sizeof(LWT_ISO_EDGE) * ctx->cap_edges);
	memset(ctx->edges, 0, sizeof(LWT_ISO_EDGE) * ctx->cap_edges);
}

static LWLINE *
me_make_seg(double x1, double y1, double x2, double y2)
{
	POINTARRAY *pa = ptarray_construct_empty(0, 0, 2);
	POINT4D p1 = {x1, y1, 0.0, 0.0};
	POINT4D p2 = {x2, y2, 0.0, 0.0};
	ptarray_append_point(pa, &p1, LW_TRUE);
	ptarray_append_point(pa, &p2, LW_TRUE);
	return lwline_construct(SRID_UNKNOWN, NULL, pa);
}

static void
test_lwt_AddLine_max_edges_resplit(void)
{
	MockTopologyBackend backend;
	LWLINE *l1 = (LWLINE *)lwgeom_from_text("LINESTRING(10.9 60,11.1 60)");
	LWLINE *l2 = (LWLINE *)lwgeom_from_text("LINESTRING(9.9 60.5,10.000000000000002 60.5)");
	LWLINE *l3 = (LWLINE *)lwgeom_from_text("LINESTRING(9 61,11 60.00000000000002)");

	for (int max_edges = 2; max_edges <= 3; max_edges++)
	{
		MockMaxEdgesCtx ctx;
		LWT_TOPOLOGY topo;
		LWT_ELEMID *ids;
		int nedges = 0;

		setup_mock_topology(&backend, &ctx, &topo, false);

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
			    cu_error_msg,
			    "_lwt_AddLine: Adding line to topology requires creating more edges than the requested limit of 2");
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

static LWT_ELEMID
me_add_iso_node(LWT_TOPOLOGY *topo, LWT_ELEMID face, double x, double y)
{
	LWPOINT *point = lwpoint_make2d(SRID_UNKNOWN, x, y);
	LWT_ELEMID id = lwt_AddIsoNode(topo, face, point, 1);
	lwpoint_free(point);
	return id;
}

static void
test_lwt_AddEdge_endpoints_in_different_faces(void)
{
	LWT_BE_CALLBACKS cb;
	LWT_BE_IFACE iface;
	MockMaxEdgesCtx ctx;
	MockMaxEdgesTopo be_topo;
	LWT_TOPOLOGY topo;
	me_setup_topo(&cb, &iface, &ctx, &be_topo, &topo, true);

	LWT_ELEMID start = me_add_iso_node(&topo, 0, 0.0, 0.0);
	LWT_ELEMID end = me_add_iso_node(&topo, 1, 1.0, 0.0);
	LWLINE *line = me_make_seg(0.0, 0.0, 1.0, 0.0);
	cu_error_msg_reset();
	CU_ASSERT_EQUAL(lwt_AddEdgeModFace(&topo, start, end, line, 1), -1);
	CU_ASSERT_STRING_EQUAL(cu_error_msg,
			       "_lwt_AddEdge: SQL/MM Spatial exception - geometry crosses an edge (endnodes in faces 0 and 1)");
	CU_ASSERT_EQUAL(ctx.nedges, 0);
	cu_error_msg_reset();
	lwline_free(line);
	me_ctx_free(&ctx);
}

static void
test_lwt_AddFaceSplit_ring_index(void)
{
	MockTopologyBackend backend;
	MockMaxEdgesCtx ctx;
	LWT_TOPOLOGY topo;
	/*
	 * Case 1: Face split with single-sided boundary edges, a double-sided
	 * dangling excursion edge (+eid and -eid in the same ring), and isolated
	 * nodes inside vs outside the split ring.
	 */
	setup_mock_topology(&backend, &ctx, &topo, true);
	{
		LWT_ELEMID n0 = me_add_iso_node(&topo, 0, 0.0, 0.0);
		LWT_ELEMID n1 = me_add_iso_node(&topo, 0, 5.0, 0.0);
		LWT_ELEMID n2 = me_add_iso_node(&topo, 0, 10.0, 0.0);
		LWT_ELEMID n3 = me_add_iso_node(&topo, 0, 10.0, 10.0);
		LWT_ELEMID n4 = me_add_iso_node(&topo, 0, 5.0, 10.0);
		LWT_ELEMID n5 = me_add_iso_node(&topo, 0, 0.0, 10.0);
		LWLINE *segs[6];
		LWT_ELEMID nids[6] = {n0, n1, n2, n3, n4, n5};
		double xs[6] = {0.0, 5.0, 10.0, 10.0, 5.0, 0.0};
		double ys[6] = {0.0, 0.0, 0.0, 10.0, 10.0, 10.0};

		for (uint32_t i = 0; i < 6; ++i)
		{
			uint32_t j = (i + 1) % 6;
			segs[i] = me_make_seg(xs[i], ys[i], xs[j], ys[j]);
			CU_ASSERT_TRUE_FATAL(lwt_AddEdgeModFace(&topo, nids[i], nids[j], segs[i], 1) > 0);
			lwline_free(segs[i]);
		}
		CU_ASSERT_EQUAL(ctx.nfaces, 2); /* universe 0 + face 1 */

		/* Dangling excursion edge inside face 1 */
		LWT_ELEMID n_tip = me_add_iso_node(&topo, 1, 2.0, 5.0);
		LWLINE *dang = me_make_seg(0.0, 0.0, 2.0, 5.0);
		LWT_ELEMID dang_eid = lwt_AddEdgeModFace(&topo, n0, n_tip, dang, 1);
		lwline_free(dang);
		CU_ASSERT_TRUE_FATAL(dang_eid > 0);
		CU_ASSERT_EQUAL(ctx.edges[dang_eid - 1].face_left, 1);
		CU_ASSERT_EQUAL(ctx.edges[dang_eid - 1].face_right, 1);

		/* Isolated nodes: one on left half (moves to face 2), one on right half (stays face 1) */
		LWT_ELEMID iso_left = me_add_iso_node(&topo, 1, 3.0, 8.0);
		LWT_ELEMID iso_right = me_add_iso_node(&topo, 1, 8.0, 8.0);

		/* Split face 1 with chord (5, 0) -> (5, 10) */
		LWLINE *chord = me_make_seg(5.0, 0.0, 5.0, 10.0);
		LWT_ELEMID chord_eid = lwt_AddEdgeModFace(&topo, n1, n4, chord, 1);
		lwline_free(chord);
		CU_ASSERT_TRUE_FATAL(chord_eid > 0);
		CU_ASSERT_EQUAL(ctx.nfaces, 3);

		/* Both sides of the dangling excursion edge must now reference face 2 */
		CU_ASSERT_EQUAL(ctx.edges[dang_eid - 1].face_left, 2);
		CU_ASSERT_EQUAL(ctx.edges[dang_eid - 1].face_right, 2);

		/* Left boundary edges moved to face 2 while keeping universe face 0 intact */
		CU_ASSERT_EQUAL(ctx.edges[0].face_left, 2);
		CU_ASSERT_EQUAL(ctx.edges[0].face_right, 0);
		CU_ASSERT_EQUAL(ctx.edges[4].face_left, 2);
		CU_ASSERT_EQUAL(ctx.edges[4].face_right, 0);
		CU_ASSERT_EQUAL(ctx.edges[5].face_left, 2);
		CU_ASSERT_EQUAL(ctx.edges[5].face_right, 0);

		/* Right boundary edges stay on face 1 and universe face 0 */
		CU_ASSERT_EQUAL(ctx.edges[1].face_left, 1);
		CU_ASSERT_EQUAL(ctx.edges[1].face_right, 0);
		CU_ASSERT_EQUAL(ctx.edges[2].face_left, 1);
		CU_ASSERT_EQUAL(ctx.edges[2].face_right, 0);
		CU_ASSERT_EQUAL(ctx.edges[3].face_left, 1);
		CU_ASSERT_EQUAL(ctx.edges[3].face_right, 0);

		/* Isolated nodes updated accurately */
		CU_ASSERT_EQUAL(ctx.nodes[iso_left - 1].containing_face, 2);
		CU_ASSERT_EQUAL(ctx.nodes[iso_right - 1].containing_face, 1);

		/* Verify geometry of both faces */
		LWGEOM *f1 = lwt_GetFaceGeometry(&topo, 1);
		LWGEOM *f2 = lwt_GetFaceGeometry(&topo, 2);
		CU_ASSERT_PTR_NOT_NULL_FATAL(f1);
		CU_ASSERT_PTR_NOT_NULL_FATAL(f2);
		CU_ASSERT_DOUBLE_EQUAL(lwgeom_area(f1), 50.0, 1e-9);
		CU_ASSERT_DOUBLE_EQUAL(lwgeom_area(f2), 50.0, 1e-9);
		lwgeom_free(f1);
		lwgeom_free(f2);
	}
	me_ctx_free(&ctx);

	/*
	 * Case 2: Large subdivided ring (500 edges) split down the middle,
	 * triggering heap-allocated ring edge index (> LWT_RING_EDGE_STACK_CAP).
	 */
	setup_mock_topology(&backend, &ctx, &topo, true);
	{
		const uint32_t n_top = 250;
		const uint32_t n_bot = 248;
		LWT_ELEMID first = me_add_iso_node(&topo, 0, 0.0, 0.0);
		LWT_ELEMID prev = first;
		LWT_ELEMID mid_top = -1;
		LWT_ELEMID mid_bot = -1;
		double xprev = 0.0;
		double yprev = 0.0;

		for (uint32_t i = 1; i <= n_top; ++i)
		{
			double x = (double)i;
			LWT_ELEMID cur = me_add_iso_node(&topo, 0, x, 0.0);
			LWLINE *seg = me_make_seg(xprev, yprev, x, 0.0);
			CU_ASSERT_TRUE_FATAL(lwt_AddEdgeModFace(&topo, prev, cur, seg, 1) > 0);
			lwline_free(seg);
			if (i == n_top / 2)
				mid_top = cur;
			prev = cur;
			xprev = x;
		}
		{
			LWT_ELEMID cur = me_add_iso_node(&topo, 0, (double)n_top, 10.0);
			LWLINE *seg = me_make_seg(xprev, 0.0, (double)n_top, 10.0);
			CU_ASSERT_TRUE_FATAL(lwt_AddEdgeModFace(&topo, prev, cur, seg, 1) > 0);
			lwline_free(seg);
			prev = cur;
			xprev = (double)n_top;
			yprev = 10.0;
		}
		for (uint32_t i = 1; i <= n_bot; ++i)
		{
			double x = (double)n_top * (1.0 - (double)i / (double)n_bot);
			LWT_ELEMID cur = me_add_iso_node(&topo, 0, x, 10.0);
			LWLINE *seg = me_make_seg(xprev, yprev, x, 10.0);
			CU_ASSERT_TRUE_FATAL(lwt_AddEdgeModFace(&topo, prev, cur, seg, 1) > 0);
			lwline_free(seg);
			if (i == n_bot / 2)
				mid_bot = cur;
			prev = cur;
			xprev = x;
		}
		{
			LWLINE *seg = me_make_seg(xprev, yprev, 0.0, 0.0);
			CU_ASSERT_TRUE_FATAL(lwt_AddEdgeModFace(&topo, prev, first, seg, 1) > 0);
			lwline_free(seg);
		}
		CU_ASSERT_EQUAL(ctx.nedges, 500);
		CU_ASSERT_EQUAL(ctx.nfaces, 2);

		const POINT2D *pt_top = getPoint2d_cp(ctx.nodes[mid_top - 1].geom->point, 0);
		const POINT2D *pt_bot = getPoint2d_cp(ctx.nodes[mid_bot - 1].geom->point, 0);
		LWLINE *chord = me_make_seg(pt_top->x, pt_top->y, pt_bot->x, pt_bot->y);
		LWT_ELEMID chord_eid = lwt_AddEdgeModFace(&topo, mid_top, mid_bot, chord, 1);
		lwline_free(chord);
		CU_ASSERT_TRUE_FATAL(chord_eid > 0);
		CU_ASSERT_EQUAL(ctx.nfaces, 3);

		LWGEOM *f1 = lwt_GetFaceGeometry(&topo, 1);
		LWGEOM *f2 = lwt_GetFaceGeometry(&topo, 2);
		CU_ASSERT_PTR_NOT_NULL_FATAL(f1);
		CU_ASSERT_PTR_NOT_NULL_FATAL(f2);
		CU_ASSERT_DOUBLE_EQUAL(lwgeom_area(f1) + lwgeom_area(f2), 2500.0, 1e-6);
		lwgeom_free(f1);
		lwgeom_free(f2);
	}
	me_ctx_free(&ctx);
}

static void
me_add_closed_edge(MockMaxEdgesCtx *ctx, const char *wkt, LWT_ELEMID face_left, LWT_ELEMID face_right)
{
	LWLINE *line = (LWLINE *)lwgeom_from_text(wkt);
	LWT_ISO_NODE *node = &ctx->nodes[ctx->nnodes];
	LWT_ISO_EDGE *edge = &ctx->edges[ctx->nedges];
	POINT4D p0;
	CU_ASSERT_PTR_NOT_NULL_FATAL(line);
	getPoint4d_p(line->points, 0, &p0);

	node->node_id = ++ctx->nnodes;
	node->containing_face = -1;
	node->geom = lwpoint_make2d(SRID_UNKNOWN, p0.x, p0.y);

	edge->edge_id = ++ctx->nedges;
	edge->start_node = node->node_id;
	edge->end_node = node->node_id;
	edge->next_left = edge->edge_id;
	edge->next_right = -edge->edge_id;
	edge->face_left = face_left;
	edge->face_right = face_right;
	edge->geom = line;
}

static void
test_lwt_Polygonize_robust_winding(void)
{
	MockTopologyBackend backend;
	MockMaxEdgesCtx ctx;
	LWT_TOPOLOGY topo;

	me_setup_legacy_topo(&backend, &ctx, &topo);
	CU_ASSERT_EQUAL(lwt_Polygonize(&topo), 0);
	CU_ASSERT_EQUAL(ctx.nfaces, 0);
	me_ctx_free(&ctx);

	/* 1. Catastrophic double cancellation ring (1e8 + 1), CW (inside on right) */
	me_setup_legacy_topo(&backend, &ctx, &topo);
	me_add_closed_edge(&ctx, "LINESTRING(0 0,100000000 100000001,100000001 100000002,0 0)", 0, 0);
	CU_ASSERT_EQUAL(lwt_Polygonize(&topo), 0);
	CU_ASSERT_EQUAL(ctx.nfaces, 1);
	CU_ASSERT_EQUAL(ctx.edges[0].face_left, 0);
	CU_ASSERT_EQUAL(ctx.edges[0].face_right, 1);
	cu_error_msg_reset();
	CU_ASSERT_EQUAL(lwt_Polygonize(&topo), -1);
	CU_ASSERT_STRING_EQUAL(cu_error_msg, "_lwt_CheckFacesExist: face table is not empty.");
	cu_error_msg_reset();
	me_ctx_free(&ctx);

	/* 2. Reversed cancellation ring, CCW (inside on left) */
	me_setup_legacy_topo(&backend, &ctx, &topo);
	me_add_closed_edge(&ctx, "LINESTRING(0 0,100000001 100000002,100000000 100000001,0 0)", 0, 0);
	CU_ASSERT_EQUAL(lwt_Polygonize(&topo), 0);
	CU_ASSERT_EQUAL(ctx.nfaces, 1);
	CU_ASSERT_EQUAL(ctx.edges[0].face_left, 1);
	CU_ASSERT_EQUAL(ctx.edges[0].face_right, 0);
	me_ctx_free(&ctx);

	/* 3. Extreme cancellation beyond 64-bit mantissa (1e12 + 1) */
	me_setup_legacy_topo(&backend, &ctx, &topo);
	me_add_closed_edge(&ctx, "LINESTRING(0 0,1000000000000 1000000000001,1000000000001 1000000000002,0 0)", 0, 0);
	CU_ASSERT_EQUAL(lwt_Polygonize(&topo), 0);
	CU_ASSERT_EQUAL(ctx.nfaces, 1);
	CU_ASSERT_EQUAL(ctx.edges[0].face_left, 0);
	CU_ASSERT_EQUAL(ctx.edges[0].face_right, 1);
	me_ctx_free(&ctx);

	/* 4. Large coordinates triggering mpq fallback (1e308) */
	me_setup_legacy_topo(&backend, &ctx, &topo);
	me_add_closed_edge(&ctx, "LINESTRING(0 0,1e308 0,0 1e308,0 0)", 0, 0);
	CU_ASSERT_EQUAL(lwt_Polygonize(&topo), 0);
	CU_ASSERT_EQUAL(ctx.nfaces, 1);
	CU_ASSERT_EQUAL(ctx.edges[0].face_left, 1);
	CU_ASSERT_EQUAL(ctx.edges[0].face_right, 0);
	me_ctx_free(&ctx);

	/* 5. Degenerate cancelling dangling excursion must stay zero-area (0 faces) */
	me_setup_legacy_topo(&backend, &ctx, &topo);
	me_add_closed_edge(
	    &ctx, "LINESTRING(0 0,100000000 100000001,100000001 100000002,100000000 100000001,0 0)", 0, 0);
	CU_ASSERT_EQUAL(lwt_Polygonize(&topo), 0);
	CU_ASSERT_EQUAL(ctx.nfaces, 0);
	CU_ASSERT_EQUAL(ctx.edges[0].face_left, 0);
	CU_ASSERT_EQUAL(ctx.edges[0].face_right, 0);
	me_ctx_free(&ctx);

	/* The inner ring's exterior belongs to the containing shell. */
	me_setup_legacy_topo(&backend, &ctx, &topo);
	me_add_closed_edge(&ctx, "LINESTRING(0 0,10 0,10 10,0 10,0 0)", 0, 0);
	me_add_closed_edge(&ctx, "LINESTRING(2 2,8 2,8 8,2 8,2 2)", 0, 0);
	CU_ASSERT_EQUAL(lwt_Polygonize(&topo), 0);
	CU_ASSERT_EQUAL(ctx.nfaces, 2);
	CU_ASSERT_EQUAL(ctx.edges[0].face_left, 1);
	CU_ASSERT_EQUAL(ctx.edges[0].face_right, 0);
	CU_ASSERT_EQUAL(ctx.edges[1].face_left, 2);
	CU_ASSERT_EQUAL(ctx.edges[1].face_right, 1);
	me_ctx_free(&ctx);
}

static void
me_add_open_or_loop_edge(LWT_TOPOLOGY *topo,
			 LWT_ELEMID node_id,
			 LWT_ELEMID end_node_id,
			 LWT_ELEMID edge_id,
			 LWT_ELEMID next_left,
			 LWT_ELEMID next_right,
			 const char *wkt)
{
	LWLINE *line = (LWLINE *)lwgeom_from_text(wkt);
	LWT_ISO_NODE nodes[2];
	LWT_ISO_EDGE edge;
	POINT4D p0, p1;
	LWPOINT *start_pt;
	CU_ASSERT_PTR_NOT_NULL_FATAL(line);
	getPoint4d_p(line->points, 0, &p0);
	getPoint4d_p(line->points, line->points->npoints - 1, &p1);
	start_pt = lwpoint_make2d(SRID_UNKNOWN, p0.x, p0.y);

	memset(&nodes, 0, sizeof(nodes));
	nodes[0].node_id = node_id;
	nodes[0].containing_face = -1;
	nodes[0].geom = start_pt;
	if (end_node_id == node_id)
	{
		CU_ASSERT_EQUAL_FATAL(me_insertNodes(topo->be_topo, &nodes[0], 1), 1);
	}
	else
	{
		LWPOINT *end_pt = lwpoint_make2d(SRID_UNKNOWN, p1.x, p1.y);
		nodes[1].node_id = end_node_id;
		nodes[1].containing_face = -1;
		nodes[1].geom = end_pt;
		CU_ASSERT_EQUAL_FATAL(me_insertNodes(topo->be_topo, nodes, 2), 1);
		lwpoint_free(end_pt);
	}
	lwpoint_free(start_pt);

	memset(&edge, 0, sizeof(edge));
	edge.edge_id = edge_id;
	edge.start_node = node_id;
	edge.end_node = end_node_id;
	edge.next_left = next_left;
	edge.next_right = next_right;
	edge.face_left = 0;
	edge.face_right = 0;
	edge.geom = line;
	CU_ASSERT_EQUAL_FATAL(me_insertEdges(topo->be_topo, &edge, 1), 1);
	lwline_free(line);
}

static void
test_lwt_Polygonize_coalesced_updates(void)
{
	MockTopologyBackend backend;
	MockMaxEdgesCtx ctx;
	LWT_TOPOLOGY topo;

	/* 1. Open isolated line: both sides belong to face 0, 1 update instead of 2 */
	setup_mock_topology(&backend, &ctx, &topo, false);
	me_add_open_or_loop_edge(&topo, 1, 2, 10, -10, 10, "LINESTRING(0 0,5 0)");
	CU_ASSERT_EQUAL(lwt_Polygonize(&topo), 0);
	CU_ASSERT_EQUAL(ctx.nfaces, 0);
	CU_ASSERT_EQUAL(ctx.edge_updates, 1);
	CU_ASSERT_EQUAL(ctx.edge_update_calls, 1);
	CU_ASSERT_EQUAL(ctx.last_edge_update_fields, LWT_COL_EDGE_FACE_LEFT | LWT_COL_EDGE_FACE_RIGHT);
	CU_ASSERT_EQUAL(ctx.edges[0].face_left, 0);
	CU_ASSERT_EQUAL(ctx.edges[0].face_right, 0);
	me_ctx_free(&ctx);

	/* 2. Single closed CCW ring: face 1 on left, face 0 on right, 1 update */
	setup_mock_topology(&backend, &ctx, &topo, false);
	me_add_open_or_loop_edge(&topo, 1, 1, 10, 10, -10, "LINESTRING(0 0,10 0,10 10,0 10,0 0)");
	CU_ASSERT_EQUAL(lwt_Polygonize(&topo), 0);
	CU_ASSERT_EQUAL(ctx.nfaces, 1);
	CU_ASSERT_EQUAL(ctx.edge_updates, 1);
	CU_ASSERT_EQUAL(ctx.edge_update_calls, 1);
	CU_ASSERT_EQUAL(ctx.last_edge_update_fields, LWT_COL_EDGE_FACE_LEFT | LWT_COL_EDGE_FACE_RIGHT);
	CU_ASSERT_EQUAL(ctx.edges[0].face_left, 1);
	CU_ASSERT_EQUAL(ctx.edges[0].face_right, 0);
	me_ctx_free(&ctx);

	/* 3. Nested rings: 2 edge updates instead of 4, flushed in one batch */
	setup_mock_topology(&backend, &ctx, &topo, false);
	me_add_open_or_loop_edge(&topo, 1, 1, 1, 1, -1, "LINESTRING(0 0,10 0,10 10,0 10,0 0)");
	me_add_open_or_loop_edge(&topo, 2, 2, 2, 2, -2, "LINESTRING(2 2,8 2,8 8,2 8,2 2)");
	CU_ASSERT_EQUAL(lwt_Polygonize(&topo), 0);
	CU_ASSERT_EQUAL(ctx.nfaces, 2);
	CU_ASSERT_EQUAL(ctx.edge_updates, 2);
	CU_ASSERT_EQUAL(ctx.edge_update_calls, 1);
	CU_ASSERT_EQUAL(ctx.edges[0].face_left, 1);
	CU_ASSERT_EQUAL(ctx.edges[0].face_right, 0);
	CU_ASSERT_EQUAL(ctx.edges[1].face_left, 2);
	CU_ASSERT_EQUAL(ctx.edges[1].face_right, 1);
	me_ctx_free(&ctx);

	/* 4. Multi-batch flush across >1024 edges with >32-bit edge IDs */
	setup_mock_topology(&backend, &ctx, &topo, false);
	{
		const int n_edges = 1100;
		int i;
		for (i = 0; i < n_edges; i++)
		{
			LWT_ELEMID nid = 5000000001LL + i;
			LWT_ELEMID eid = 5000000001LL + i;
			char wkt[128];
			double x0 = (double)(i * 2);
			snprintf(wkt,
				 sizeof(wkt),
				 "LINESTRING(%.0f 0,%.0f 0,%.0f 1,%.0f 1,%.0f 0)",
				 x0,
				 x0 + 1.0,
				 x0 + 1.0,
				 x0,
				 x0);
			me_add_open_or_loop_edge(&topo, nid, nid, eid, eid, -eid, wkt);
		}
		CU_ASSERT_EQUAL(lwt_Polygonize(&topo), 0);
		CU_ASSERT_EQUAL(ctx.nfaces, (uint64_t)n_edges);
		CU_ASSERT_EQUAL(ctx.edge_updates, (uint64_t)n_edges);
		CU_ASSERT_EQUAL(ctx.edge_update_calls, 2);
		CU_ASSERT_EQUAL(ctx.edge_update_batch_sizes[0], 1024);
		CU_ASSERT_EQUAL(ctx.edge_update_batch_sizes[1], 76);
		CU_ASSERT_EQUAL(ctx.last_edge_update_fields, LWT_COL_EDGE_FACE_LEFT | LWT_COL_EDGE_FACE_RIGHT);
		for (i = 0; i < n_edges; i++)
		{
			CU_ASSERT_EQUAL(ctx.edges[i].face_left, (LWT_ELEMID)(i + 1));
			CU_ASSERT_EQUAL(ctx.edges[i].face_right, 0);
		}
	}
	me_ctx_free(&ctx);

	/* 5. Exact batch boundary (1025 edges, with hole/STRtree): second batch fails with -1 */
	setup_mock_topology(&backend, &ctx, &topo, false);
	{
		const int n_edges = 1025;
		int i;
		me_add_open_or_loop_edge(&topo,
					 5000000001LL,
					 5000000001LL,
					 5000000001LL,
					 5000000001LL,
					 -5000000001LL,
					 "LINESTRING(0 0,10 0,10 10,0 10,0 0)");
		me_add_open_or_loop_edge(&topo,
					 5000000002LL,
					 5000000002LL,
					 5000000002LL,
					 5000000002LL,
					 -5000000002LL,
					 "LINESTRING(2 2,8 2,8 8,2 8,2 2)");
		for (i = 2; i < n_edges; i++)
		{
			LWT_ELEMID nid = 5000000001LL + i;
			LWT_ELEMID eid = 5000000001LL + i;
			char wkt[128];
			double x0 = 20.0 + (double)(i * 2);
			snprintf(wkt,
				 sizeof(wkt),
				 "LINESTRING(%.0f 0,%.0f 0,%.0f 1,%.0f 1,%.0f 0)",
				 x0,
				 x0 + 1.0,
				 x0 + 1.0,
				 x0,
				 x0);
			me_add_open_or_loop_edge(&topo, nid, nid, eid, eid, -eid, wkt);
		}
		ctx.edge_update_fail_call = 2;
		ctx.edge_update_fail_ret = -1;
		cu_error_msg_reset();
		CU_ASSERT_EQUAL(lwt_Polygonize(&topo), -1);
		CU_ASSERT_EQUAL(ctx.edge_update_calls, 2);
		CU_ASSERT_EQUAL(ctx.edge_update_batch_sizes[0], 1024);
		CU_ASSERT_EQUAL(ctx.edge_update_batch_sizes[1], 1);
		CU_ASSERT_EQUAL(ctx.edge_updates, 1024);
		CU_ASSERT_STRING_EQUAL(cu_error_msg,
				       "lwt_Polygonize: Errors flushing edge face assignments: mock max_edges error");
		cu_error_msg_reset();
	}
	me_ctx_free(&ctx);

	/* 6. Exact batch boundary (1025 edges): second batch returns short count (0) */
	setup_mock_topology(&backend, &ctx, &topo, false);
	{
		const int n_edges = 1025;
		int i;
		for (i = 0; i < n_edges; i++)
		{
			LWT_ELEMID nid = 5000000001LL + i;
			LWT_ELEMID eid = 5000000001LL + i;
			char wkt[128];
			double x0 = (double)(i * 2);
			snprintf(wkt,
				 sizeof(wkt),
				 "LINESTRING(%.0f 0,%.0f 0,%.0f 1,%.0f 1,%.0f 0)",
				 x0,
				 x0 + 1.0,
				 x0 + 1.0,
				 x0,
				 x0);
			me_add_open_or_loop_edge(&topo, nid, nid, eid, eid, -eid, wkt);
		}
		ctx.edge_update_fail_call = 2;
		ctx.edge_update_fail_ret = 0;
		cu_error_msg_reset();
		CU_ASSERT_EQUAL(lwt_Polygonize(&topo), -1);
		CU_ASSERT_EQUAL(ctx.edge_update_calls, 2);
		CU_ASSERT_EQUAL(ctx.edge_update_batch_sizes[0], 1024);
		CU_ASSERT_EQUAL(ctx.edge_update_batch_sizes[1], 1);
		CU_ASSERT_EQUAL(ctx.edge_updates, 1024);
		CU_ASSERT_STRING_EQUAL(cu_error_msg,
				       "lwt_Polygonize: Errors flushing edge face assignments: mock max_edges error");
		cu_error_msg_reset();
	}
	me_ctx_free(&ctx);
}

static void
test_lwt_NodedEndpoints_hash_cache(void)
{
	_lwt_NodedEndpoints seen = {0};
	POINT2D p_pos = {0.0, 0.0};
	POINT2D p_negx = {copysign(0.0, -1.0), 0.0};
	POINT2D p_negy = {0.0, copysign(0.0, -1.0)};
	POINT2D p_negxy = {copysign(0.0, -1.0), copysign(0.0, -1.0)};
	POINT2D p_nan = {NAN, 1.0};
	POINT2D p_miss = {999.0, 999.0};

	/* -0.0 and +0.0 equivalence and first-node preservation */
	_lwt_NodedEndpointsAdd(&seen, &p_negxy, 42);
	CU_ASSERT_EQUAL(seen.count, 1);
	CU_ASSERT_EQUAL(_lwt_NodedEndpointsFind(&seen, &p_pos), 42);
	CU_ASSERT_EQUAL(_lwt_NodedEndpointsFind(&seen, &p_negx), 42);
	CU_ASSERT_EQUAL(_lwt_NodedEndpointsFind(&seen, &p_negy), 42);
	CU_ASSERT_EQUAL(_lwt_NodedEndpointsFind(&seen, &p_negxy), 42);
	CU_ASSERT_TRUE(_lwt_NodedEndpointsHasNode(&seen, 42));

	_lwt_NodedEndpointsAdd(&seen, &p_pos, 99);
	CU_ASSERT_EQUAL(seen.count, 1);
	CU_ASSERT_EQUAL(_lwt_NodedEndpointsFind(&seen, &p_pos), 42);
	CU_ASSERT_FALSE(_lwt_NodedEndpointsHasNode(&seen, 99));

	/* NaN coordinates follow p2d_same (never match) */
	_lwt_NodedEndpointsAdd(&seen, &p_nan, 77);
	CU_ASSERT_EQUAL(seen.count, 1);
	CU_ASSERT_EQUAL(_lwt_NodedEndpointsFind(&seen, &p_nan), 0);

	/* Hash resize across 400 endpoints (capacity grows past 512 to maintain <= 0.7 load) */
	for (uint32_t i = 0; i < 400; ++i)
	{
		POINT2D pt = {(double)(i + 1) * 1.25, (double)((i % 13) + 1) * 0.5};
		_lwt_NodedEndpointsAdd(&seen, &pt, (LWT_ELEMID)i + 100);
	}
	CU_ASSERT_EQUAL(seen.count, 401);
	CU_ASSERT_TRUE(seen.capacity >= 1024);

	CU_ASSERT_EQUAL(_lwt_NodedEndpointsFind(&seen, &p_negxy), 42);
	CU_ASSERT_EQUAL(_lwt_NodedEndpointsFind(&seen, &p_miss), 0);
	for (uint32_t i = 0; i < 400; ++i)
	{
		POINT2D pt = {(double)(i + 1) * 1.25, (double)((i % 13) + 1) * 0.5};
		CU_ASSERT_EQUAL(_lwt_NodedEndpointsFind(&seen, &pt), (LWT_ELEMID)(i + 100));
		CU_ASSERT_TRUE(_lwt_NodedEndpointsHasNode(&seen, (LWT_ELEMID)(i + 100)));
	}

	_lwt_NodedEndpointsFree(&seen);
	CU_ASSERT_PTR_NULL(seen.slots);
	CU_ASSERT_PTR_NULL(seen.node_slots);
	CU_ASSERT_EQUAL(seen.count, 0);
	CU_ASSERT_EQUAL(seen.capacity, 0);
}

static void
test_lwt_AddLine_many_parallel_edges(void)
{
	LWT_BE_CALLBACKS cb;
	LWT_BE_IFACE iface;
	const uint32_t n_parallel = 80;
	MockMaxEdgesCtx ctx_fwd, ctx_rev;
	MockMaxEdgesTopo be_fwd, be_rev;
	LWT_TOPOLOGY topo_fwd, topo_rev;

	me_setup_topo(&cb, &iface, &ctx_fwd, &be_fwd, &topo_fwd, true);
	me_setup_topo(&cb, &iface, &ctx_rev, &be_rev, &topo_rev, true);

	/* Parallel vertical edges at x = 0..79, including x = 0 crossed at y = +/-0.0 */
	for (uint32_t i = 0; i < n_parallel; ++i)
	{
		double x = (double)i;
		LWLINE *seg = me_make_seg(x, -5.0, x, 5.0);
		LWT_ELEMID n1 = me_add_iso_node(&topo_fwd, 0, x, -5.0);
		LWT_ELEMID n2 = me_add_iso_node(&topo_fwd, 0, x, 5.0);
		CU_ASSERT_TRUE_FATAL(lwt_AddEdgeModFace(&topo_fwd, n1, n2, seg, 1) > 0);
		n1 = me_add_iso_node(&topo_rev, 0, x, -5.0);
		n2 = me_add_iso_node(&topo_rev, 0, x, 5.0);
		CU_ASSERT_TRUE_FATAL(lwt_AddEdgeModFace(&topo_rev, n1, n2, seg, 1) > 0);
		lwline_free(seg);
	}

	LWLINE *cross_fwd = me_make_seg(-1.0, 0.0, (double)n_parallel, 0.0);
	LWLINE *cross_rev = me_make_seg((double)n_parallel, copysign(0.0, -1.0), -1.0, copysign(0.0, -1.0));
	int nedges_fwd = 0;
	int nedges_rev = 0;
	LWT_ELEMID *ids_fwd = lwt_AddLine(&topo_fwd, cross_fwd, 0.0, &nedges_fwd, -1);
	LWT_ELEMID *ids_rev = lwt_AddLine(&topo_rev, cross_rev, 0.0, &nedges_rev, -1);

	CU_ASSERT_PTR_NOT_NULL_FATAL(ids_fwd);
	CU_ASSERT_PTR_NOT_NULL_FATAL(ids_rev);
	CU_ASSERT_EQUAL(nedges_fwd, (int)(n_parallel + 1));
	CU_ASSERT_EQUAL(nedges_rev, (int)(n_parallel + 1));
	/* Order-independent node reuse: 2*80 original + 80 crossing + 2 line endpoints = 242 */
	CU_ASSERT_EQUAL(ctx_fwd.nnodes, 3 * n_parallel + 2);
	CU_ASSERT_EQUAL(ctx_rev.nnodes, 3 * n_parallel + 2);
	CU_ASSERT_EQUAL(ctx_fwd.nedges, 3 * n_parallel + 1);
	CU_ASSERT_EQUAL(ctx_rev.nedges, 3 * n_parallel + 1);

	lwfree(ids_fwd);
	lwfree(ids_rev);
	lwline_free(cross_fwd);
	lwline_free(cross_rev);
	me_ctx_free(&ctx_fwd);
	me_ctx_free(&ctx_rev);
}

static void
test_lwt_GetNodeAndEdgeByPoint_fields_and_limit(void)
{
	LWT_BE_CALLBACKS cb;
	LWT_BE_IFACE iface;
	MockMaxEdgesCtx ctx;
	MockMaxEdgesTopo be_topo;
	LWT_TOPOLOGY topo;
	LWPOINT *qpt = (LWPOINT *)lwgeom_from_text("POINT(0 0)");
	const char *node_wkts[3] = {"POINT(1 0)", "POINT(2 0)", "POINT(3 0)"};
	const char *edge_wkts[3] = {"LINESTRING(1 -1, 1 1)", "LINESTRING(2 -1, 2 1)", "LINESTRING(3 -1, 3 1)"};

	memset(&cb, 0, sizeof(cb));
	cb.lastErrorMessage = me_lastErrorMessage;
	cb.getNodeWithinDistance2D = me_getNodeWithinDistance2D;
	cb.getEdgeWithinDistance2D = me_getEdgeWithinDistance2D;
	iface = (LWT_BE_IFACE){.cb = &cb};

	me_ctx_init(&ctx, false);
	ctx.cap_nodes = 3;
	ctx.nodes = lwalloc(sizeof(LWT_ISO_NODE) * ctx.cap_nodes);
	memset(ctx.nodes, 0, sizeof(LWT_ISO_NODE) * ctx.cap_nodes);
	ctx.cap_edges = 3;
	ctx.edges = lwalloc(sizeof(LWT_ISO_EDGE) * ctx.cap_edges);
	memset(ctx.edges, 0, sizeof(LWT_ISO_EDGE) * ctx.cap_edges);
	for (int i = 0; i < 3; i++)
	{
		ctx.nodes[i].node_id = i + 1;
		ctx.nodes[i].containing_face = 0;
		ctx.nodes[i].geom = (LWPOINT *)lwgeom_from_text(node_wkts[i]);
		ctx.edges[i].edge_id = i + 1;
		ctx.edges[i].geom = (LWLINE *)lwgeom_from_text(edge_wkts[i]);
	}
	ctx.nnodes = 3;
	ctx.nedges = 3;

	be_topo.m = &ctx;
	topo.be_iface = &iface;
	topo.be_topo = (LWT_BE_TOPOLOGY *)&be_topo;
	topo.srid = SRID_UNKNOWN;
	topo.precision = 0.0;
	topo.hasZ = 0;

	/* 0 matches */
	CU_ASSERT_EQUAL(lwt_GetNodeByPoint(&topo, qpt, 0.5), 0);
	CU_ASSERT_EQUAL(ctx.last_node_fields, LWT_COL_NODE_NODE_ID);
	CU_ASSERT_EQUAL(ctx.last_node_limit, 2);
	CU_ASSERT_EQUAL(ctx.last_node_returned, 0);

	CU_ASSERT_EQUAL(lwt_GetEdgeByPoint(&topo, qpt, 0.5), 0);
	CU_ASSERT_EQUAL(ctx.last_edge_fields, LWT_COL_EDGE_EDGE_ID);
	CU_ASSERT_EQUAL(ctx.last_edge_limit, 2);
	CU_ASSERT_EQUAL(ctx.last_edge_returned, 0);

	/* 1 match */
	CU_ASSERT_EQUAL(lwt_GetNodeByPoint(&topo, qpt, 1.5), 1);
	CU_ASSERT_EQUAL(ctx.last_node_fields, LWT_COL_NODE_NODE_ID);
	CU_ASSERT_EQUAL(ctx.last_node_limit, 2);
	CU_ASSERT_EQUAL(ctx.last_node_returned, 1);

	CU_ASSERT_EQUAL(lwt_GetEdgeByPoint(&topo, qpt, 1.5), 1);
	CU_ASSERT_EQUAL(ctx.last_edge_fields, LWT_COL_EDGE_EDGE_ID);
	CU_ASSERT_EQUAL(ctx.last_edge_limit, 2);
	CU_ASSERT_EQUAL(ctx.last_edge_returned, 1);

	/* 3 matches: backend stops at limit=2 and reports ambiguity */
	cu_error_msg_reset();
	CU_ASSERT_EQUAL(lwt_GetNodeByPoint(&topo, qpt, 3.5), -1);
	CU_ASSERT_EQUAL(ctx.last_node_fields, LWT_COL_NODE_NODE_ID);
	CU_ASSERT_EQUAL(ctx.last_node_limit, 2);
	CU_ASSERT_EQUAL(ctx.last_node_returned, 2);
	CU_ASSERT_STRING_EQUAL(cu_error_msg, "lwt_GetNodeByPoint: Two or more nodes found");

	cu_error_msg_reset();
	CU_ASSERT_EQUAL(lwt_GetEdgeByPoint(&topo, qpt, 3.5), -1);
	CU_ASSERT_EQUAL(ctx.last_edge_fields, LWT_COL_EDGE_EDGE_ID);
	CU_ASSERT_EQUAL(ctx.last_edge_limit, 2);
	CU_ASSERT_EQUAL(ctx.last_edge_returned, 2);
	CU_ASSERT_STRING_EQUAL(cu_error_msg, "lwt_GetEdgeByPoint: Two or more edges found");
	cu_error_msg_reset();

	lwpoint_free(qpt);
	me_ctx_free(&ctx);
}

static void
test_lwt_AddFaceSplit_preserves_mbr_box_contract(void)
{
	MockTopologyBackend backend;
	MockMaxEdgesCtx ctx;
	LWT_TOPOLOGY topo;
	LWPOINT *origin_pt = (LWPOINT *)lwgeom_from_text("POINT(0 0)");
	LWPOINT *far_pt = (LWPOINT *)lwgeom_from_text("POINT(2000 2000)");
	LWPOINT *far_a_pt = (LWPOINT *)lwgeom_from_text("POINT(1000 1000)");
	LWPOINT *far_b_pt = (LWPOINT *)lwgeom_from_text("POINT(1000 1001)");
	LWLINE *far_edge = (LWLINE *)lwgeom_from_text("LINESTRING(1000 1000, 1000 1001)");
	LWLINE *face_edge = (LWLINE *)lwgeom_from_text("LINESTRING(0 0, 1 0, 1 1, 0 1, 0 0)");
	LWT_ELEMID origin_nid, n_far_a, n_far_b, added_eid;

	setup_mock_topology(&backend, &ctx, &topo, false);

	/* Seed one distant isolated node and one distant dangling edge in universe face 0 */
	CU_ASSERT_EQUAL(lwt_AddIsoNode(&topo, 0, far_pt, 1), 1);
	CU_ASSERT_EQUAL(ctx.saw_insert_node_geom, 1);
	n_far_a = lwt_AddIsoNode(&topo, 0, far_a_pt, 1);
	n_far_b = lwt_AddIsoNode(&topo, 0, far_b_pt, 1);
	CU_ASSERT_TRUE(n_far_a > 0 && n_far_b > 0);
	CU_ASSERT_TRUE(lwt_AddEdgeNewFaces(&topo, n_far_a, n_far_b, far_edge, 0) > 0);

	origin_nid = lwt_AddIsoNode(&topo, 0, origin_pt, 1);
	CU_ASSERT_TRUE(origin_nid > 0);
	added_eid = lwt_AddEdgeNewFaces(&topo, origin_nid, origin_nid, face_edge, 0);
	CU_ASSERT_TRUE(added_eid > 0);
	CU_ASSERT_EQUAL(ctx.saw_insert_edge_geom, 1);
	CU_ASSERT_EQUAL(ctx.saw_insert_face_mbr, 1);
	CU_ASSERT_EQUAL(ctx.saw_get_edge_by_face_box, 1);
	CU_ASSERT_EQUAL(ctx.saw_get_node_by_face_box, 1);
	CU_ASSERT_EQUAL(ctx.get_edge_by_face_candidates, 1);
	CU_ASSERT_EQUAL(ctx.get_node_by_face_candidates, 0);

	lwpoint_free(origin_pt);
	lwpoint_free(far_pt);
	lwpoint_free(far_a_pt);
	lwpoint_free(far_b_pt);
	lwline_free(far_edge);
	lwline_free(face_edge);
	me_ctx_free(&ctx);
}

static void
test_lwt_GetFaceContainingPoint_robust(void)
{
	MockTopologyBackend backend;
	MockMaxEdgesCtx ctx;
	LWT_TOPOLOGY topo;

	/* 1. Cancellation near-boundary interior, exterior, exact boundary, and 1-ULP neighbors */
	{
		LWPOINT *pt_in, *pt_out, *pt_bnd, *pt_ulp_in, *pt_ulp_out;
		double eps = ldexp(1.0, -26);

		me_setup_legacy_topo(&backend, &ctx, &topo);
		me_add_closed_edge(&ctx, "LINESTRING(0 0,200000002 200000004,200000002 200000014,0 10,0 0)", 1, 0);

		pt_in = lwpoint_make2d(SRID_UNKNOWN, 100000000.0, 100000001.0);
		pt_out = lwpoint_make2d(SRID_UNKNOWN, 100000001.0, 100000001.0);
		pt_bnd = lwpoint_make2d(SRID_UNKNOWN, 100000001.0, 100000002.0);
		pt_ulp_in = lwpoint_make2d(SRID_UNKNOWN, 100000001.0, 100000002.0 + eps);
		pt_ulp_out = lwpoint_make2d(SRID_UNKNOWN, 100000001.0, 100000002.0 - eps);

		CU_ASSERT_EQUAL(lwt_GetFaceContainingPoint(&topo, pt_in), 1);
		CU_ASSERT_EQUAL(lwt_GetFaceContainingPoint(&topo, pt_out), 0);
		CU_ASSERT_EQUAL(lwt_GetFaceContainingPoint(&topo, pt_ulp_in), 1);
		CU_ASSERT_EQUAL(lwt_GetFaceContainingPoint(&topo, pt_ulp_out), 0);

		cu_error_msg_reset();
		CU_ASSERT_EQUAL(lwt_GetFaceContainingPoint(&topo, pt_bnd), -1);
		CU_ASSERT_STRING_EQUAL(cu_error_msg, "lwt_GetFaceContainingPoint: Two or more faces found");
		cu_error_msg_reset();

		lwpoint_free(pt_in);
		lwpoint_free(pt_out);
		lwpoint_free(pt_bnd);
		lwpoint_free(pt_ulp_in);
		lwpoint_free(pt_ulp_out);
		me_ctx_free(&ctx);
	}

	/* 2. Multi-segment edge where seg 0 cancels to false dist=0 while seg 1 contains queryPoint */
	{
		LWPOINT *pt_on_seg1 = lwpoint_make2d(SRID_UNKNOWN, 100000000.0, 100000001.0);

		me_setup_legacy_topo(&backend, &ctx, &topo);
		me_add_closed_edge(
		    &ctx, "LINESTRING(0 0,200000002 200000004,100000000 100000001,200000002 200000014,0 10,0 0)", 1, 0);

		cu_error_msg_reset();
		CU_ASSERT_EQUAL(lwt_GetFaceContainingPoint(&topo, pt_on_seg1), -1);
		CU_ASSERT_STRING_EQUAL(cu_error_msg, "lwt_GetFaceContainingPoint: Two or more faces found");
		cu_error_msg_reset();

		lwpoint_free(pt_on_seg1);
		me_ctx_free(&ctx);
	}

	/* 3. Nearest-vertex turn check under cancellation */
	{
		LWPOINT *pt_v_in, *pt_v_out;
		double eps = ldexp(1.0, -26);

		me_setup_legacy_topo(&backend, &ctx, &topo);
		me_add_closed_edge(
		    &ctx, "LINESTRING(0 0,100000000 100000001,200000002 200000002,200000002 200000012,0 10,0 0)", 1, 0);

		pt_v_in = lwpoint_make2d(SRID_UNKNOWN, 100000000.0, 100000001.0 + eps);
		pt_v_out = lwpoint_make2d(SRID_UNKNOWN, 100000000.0, 100000001.0 - eps);
		CU_ASSERT_EQUAL(lwt_GetFaceContainingPoint(&topo, pt_v_in), 1);
		CU_ASSERT_EQUAL(lwt_GetFaceContainingPoint(&topo, pt_v_out), 0);

		lwpoint_free(pt_v_in);
		lwpoint_free(pt_v_out);
		me_ctx_free(&ctx);
	}

	/* 4. Unambiguous 65,536-subdivision rectangle must invoke 0 GMP fallback calls in both directions */
	{
		const uint32_t n = 65536;
		for (int rev = 0; rev <= 1; rev++)
		{
			POINTARRAY *pa = ptarray_construct_empty(0, 0, n + 4);
			POINT4D p = {0};
			LWLINE *line;
			LWPOINT *pt_near_in, *pt_far_in, *pt_far_out;

			if (!rev)
			{
				for (uint32_t i = 0; i <= n; i++)
				{
					p.x = (double)i;
					p.y = 0.0;
					ptarray_append_point(pa, &p, LW_TRUE);
				}
				p.x = (double)n;
				p.y = 10.0;
				ptarray_append_point(pa, &p, LW_TRUE);
				p.x = 0.0;
				p.y = 10.0;
				ptarray_append_point(pa, &p, LW_TRUE);
				p.x = 0.0;
				p.y = 0.0;
				ptarray_append_point(pa, &p, LW_TRUE);
			}
			else
			{
				p.x = 0.0;
				p.y = 0.0;
				ptarray_append_point(pa, &p, LW_TRUE);
				p.x = 0.0;
				p.y = 10.0;
				ptarray_append_point(pa, &p, LW_TRUE);
				p.x = (double)n;
				p.y = 10.0;
				ptarray_append_point(pa, &p, LW_TRUE);
				for (int32_t i = (int32_t)n; i >= 0; i--)
				{
					p.x = (double)i;
					p.y = 0.0;
					ptarray_append_point(pa, &p, LW_TRUE);
				}
			}

			line = lwline_construct(SRID_UNKNOWN, NULL, pa);
			me_setup_legacy_topo(&backend, &ctx, &topo);
			ctx.nodes[0].node_id = 1;
			ctx.nodes[0].containing_face = -1;
			ctx.nodes[0].geom = lwpoint_make2d(SRID_UNKNOWN, 0.0, 0.0);
			ctx.nnodes = 1;
			ctx.edges[0].edge_id = 1;
			ctx.edges[0].start_node = 1;
			ctx.edges[0].end_node = 1;
			ctx.edges[0].next_left = rev ? -1 : 1;
			ctx.edges[0].next_right = rev ? 1 : -1;
			ctx.edges[0].face_left = rev ? 0 : 1;
			ctx.edges[0].face_right = rev ? 1 : 0;
			ctx.edges[0].geom = line;
			ctx.nedges = 1;

			pt_near_in = lwpoint_make2d(SRID_UNKNOWN, 1.5, 0.5);
			pt_far_in = lwpoint_make2d(SRID_UNKNOWN, (double)n - 1.5, 0.5);
			pt_far_out = lwpoint_make2d(SRID_UNKNOWN, (double)n - 1.5, -0.5);

			_lwt_reset_segment_dist_mpq_calls();
			CU_ASSERT_EQUAL(lwt_GetFaceContainingPoint(&topo, pt_near_in), 1);
			CU_ASSERT_EQUAL(_lwt_get_segment_dist_mpq_calls(), 0);

			_lwt_reset_segment_dist_mpq_calls();
			CU_ASSERT_EQUAL(lwt_GetFaceContainingPoint(&topo, pt_far_in), 1);
			CU_ASSERT_EQUAL(_lwt_get_segment_dist_mpq_calls(), 0);

			_lwt_reset_segment_dist_mpq_calls();
			CU_ASSERT_EQUAL(lwt_GetFaceContainingPoint(&topo, pt_far_out), 0);
			CU_ASSERT_EQUAL(_lwt_get_segment_dist_mpq_calls(), 0);

			lwpoint_free(pt_near_in);
			lwpoint_free(pt_far_in);
			lwpoint_free(pt_far_out);
			me_ctx_free(&ctx);
		}
	}

	/* 5. Cross-edge tie at ST_Distance = 0 when lower-ID non-incident edge cancels (pr1313_boundary) */
	{
		LWPOINT *pt_node, *pt_seg, *pt_out, *pt_in;

		me_setup_legacy_topo(&backend, &ctx, &topo);
		ctx.nodes[0].node_id = 1;
		ctx.nodes[0].containing_face = -1;
		ctx.nodes[0].geom = lwpoint_make2d(SRID_UNKNOWN, 0.0, 0.0);
		ctx.nodes[1].node_id = 2;
		ctx.nodes[1].containing_face = -1;
		ctx.nodes[1].geom = lwpoint_make2d(SRID_UNKNOWN, 100000001.0, 100000002.0);
		ctx.nodes[2].node_id = 3;
		ctx.nodes[2].containing_face = -1;
		ctx.nodes[2].geom = lwpoint_make2d(SRID_UNKNOWN, 100000000.0, 100000001.0);
		ctx.nnodes = 3;

		ctx.edges[0].edge_id = 1;
		ctx.edges[0].start_node = 1;
		ctx.edges[0].end_node = 2;
		ctx.edges[0].next_left = 2;
		ctx.edges[0].next_right = -3;
		ctx.edges[0].face_left = 1;
		ctx.edges[0].face_right = 0;
		ctx.edges[0].geom = (LWLINE *)lwgeom_from_text("LINESTRING(0 0,100000001 100000002)");

		ctx.edges[1].edge_id = 2;
		ctx.edges[1].start_node = 2;
		ctx.edges[1].end_node = 3;
		ctx.edges[1].next_left = 3;
		ctx.edges[1].next_right = -1;
		ctx.edges[1].face_left = 1;
		ctx.edges[1].face_right = 0;
		ctx.edges[1].geom = (LWLINE *)lwgeom_from_text("LINESTRING(100000001 100000002,100000000 100000001)");

		ctx.edges[2].edge_id = 3;
		ctx.edges[2].start_node = 3;
		ctx.edges[2].end_node = 1;
		ctx.edges[2].next_left = 1;
		ctx.edges[2].next_right = -2;
		ctx.edges[2].face_left = 1;
		ctx.edges[2].face_right = 0;
		ctx.edges[2].geom = (LWLINE *)lwgeom_from_text("LINESTRING(100000000 100000001,0 10,0 0)");
		ctx.nedges = 3;

		pt_node = lwpoint_make2d(SRID_UNKNOWN, 100000000.0, 100000001.0);
		pt_seg = lwpoint_make2d(SRID_UNKNOWN, 100000000.75, 100000001.75);
		pt_out = lwpoint_make2d(SRID_UNKNOWN, 100000001.0, 100000001.0);
		pt_in = lwpoint_make2d(SRID_UNKNOWN, 50000002.5, 50000005.5);

		cu_error_msg_reset();
		CU_ASSERT_EQUAL(lwt_GetFaceContainingPoint(&topo, pt_node), -1);
		CU_ASSERT_STRING_EQUAL(cu_error_msg, "lwt_GetFaceContainingPoint: Two or more faces found");
		cu_error_msg_reset();

		cu_error_msg_reset();
		CU_ASSERT_EQUAL(lwt_GetFaceContainingPoint(&topo, pt_seg), -1);
		CU_ASSERT_STRING_EQUAL(cu_error_msg, "lwt_GetFaceContainingPoint: Two or more faces found");
		cu_error_msg_reset();

		/* Even if getClosestEdge returns only non-incident edge 0, pointBox catches incident edge 1 */
		ctx.closest_force_first_only = 1;
		CU_ASSERT_EQUAL(lwt_GetFaceContainingPoint(&topo, pt_seg), -1);
		CU_ASSERT_STRING_EQUAL(cu_error_msg, "lwt_GetFaceContainingPoint: Two or more faces found");
		CU_ASSERT_TRUE(ctx.last_box_count >= 1);
		cu_error_msg_reset();
		ctx.closest_force_first_only = 0;

		CU_ASSERT_EQUAL(lwt_GetFaceContainingPoint(&topo, pt_out), 0);
		CU_ASSERT_EQUAL(lwt_GetFaceContainingPoint(&topo, pt_in), 1);

		lwpoint_free(pt_node);
		lwpoint_free(pt_seg);
		lwpoint_free(pt_out);
		lwpoint_free(pt_in);
		me_ctx_free(&ctx);
	}

	/* 6. Far-point query on disconnected edges must inspect O(1) KNN + 0 point-box candidates */
	{
		LWPOINT *pt_far = lwpoint_make2d(SRID_UNKNOWN, -1000000.0, -1000000.0);
		LWPOINT *pt_on_edge5;

		me_setup_legacy_topo(&backend, &ctx, &topo);
		for (uint32_t k = 0; k < 20; k++)
		{
			uint32_t row = k / 5;
			double x0 = (double)(k % 5) * 2.0;
			double y0 = (double)row * 2.0;
			char wkt[128];

			snprintf(wkt, sizeof(wkt), "LINESTRING(%.1f %.1f, %.1f %.1f)", x0, y0, x0 + 0.5, y0);
			ctx.edges[k].edge_id = (LWT_ELEMID)k + 1;
			ctx.edges[k].start_node = (LWT_ELEMID)k * 2 + 1;
			ctx.edges[k].end_node = (LWT_ELEMID)k * 2 + 2;
			ctx.edges[k].next_left = -((LWT_ELEMID)k + 1);
			ctx.edges[k].next_right = (LWT_ELEMID)k + 1;
			ctx.edges[k].face_left = 0;
			ctx.edges[k].face_right = 0;
			ctx.edges[k].geom = (LWLINE *)lwgeom_from_text(wkt);
		}
		ctx.nedges = 20;

		CU_ASSERT_EQUAL(lwt_GetFaceContainingPoint(&topo, pt_far), 0);
		CU_ASSERT_EQUAL(ctx.last_closest_count, 1);
		CU_ASSERT_EQUAL(ctx.last_box_count, 0);

		/* Point on edge 5 also resolves cleanly without scanning unrelated edges */
		pt_on_edge5 = lwpoint_make2d(SRID_UNKNOWN, 0.25, 2.0);
		CU_ASSERT_EQUAL(lwt_GetFaceContainingPoint(&topo, pt_on_edge5), 0);
		CU_ASSERT_EQUAL(ctx.last_closest_count, 1);

		lwpoint_free(pt_far);
		lwpoint_free(pt_on_edge5);
		me_ctx_free(&ctx);
	}
}

static int
topo_suite_init(void)
{
	lwgeom_geos_init(lwnotice);
	return 0;
}

static void
me_set_edge(MockMaxEdgesCtx *m,
	    LWT_ELEMID id,
	    LWT_ELEMID sn,
	    LWT_ELEMID en,
	    LWT_ELEMID nl,
	    LWT_ELEMID nr,
	    LWT_ELEMID fl,
	    LWT_ELEMID fr,
	    const char *wkt)
{
	if (m->nedges == m->cap_edges)
	{
		m->cap_edges = m->cap_edges ? m->cap_edges * 2 : 64;
		m->edges = m->edges ? lwrealloc(m->edges, sizeof(LWT_ISO_EDGE) * m->cap_edges)
				    : lwalloc(sizeof(LWT_ISO_EDGE) * m->cap_edges);
	}
	LWT_ISO_EDGE *e = &m->edges[m->nedges++];
	e->edge_id = id;
	e->start_node = sn;
	e->end_node = en;
	e->next_left = nl;
	e->next_right = nr;
	e->face_left = fl;
	e->face_right = fr;
	e->geom = lwgeom_as_lwline(lwgeom_from_text(wkt));
}

static void
test_lwt_GetFaceEdges(void)
{
	LWT_BE_CALLBACKS cb;
	LWT_BE_IFACE iface;
	MockMaxEdgesCtx ctx;
	MockMaxEdgesTopo be_topo;
	LWT_TOPOLOGY topo;
	LWT_ELEMID *seid = NULL;
	int n = 0;

	memset(&cb, 0, sizeof(cb));
	cb.lastErrorMessage = me_lastErrorMessage;
	cb.getEdgeByFace = me_getEdgeByFace;
	iface = (LWT_BE_IFACE){.cb = &cb};
	be_topo.m = &ctx;
	topo.be_iface = &iface;
	topo.be_topo = (LWT_BE_TOPOLOGY *)&be_topo;
	topo.srid = SRID_UNKNOWN;
	topo.precision = 0.0;
	topo.hasZ = 0;

	/* Square with start/interior/end duplicate vertices, reversed edge, and dangling excursion */
	memset(&ctx, 0, sizeof(ctx));
	/* Insert out of edge_id order to verify deterministic sorting & scrolling */
	me_set_edge(
	    &ctx, 5000000004LL, 1, 4, -5000000003LL, 5000000001LL, 0, 1, "LINESTRING(0 0,0 0,0 5,0 5,0 10,0 10)");
	me_set_edge(&ctx, 5000000002LL, 2, 3, 5000000003LL, -5000000006LL, 1, 0, "LINESTRING(10 0,10 5,10 5,10 10)");
	me_set_edge(&ctx, 5000000005LL, 5, 6, -5000000005LL, 5000000006LL, 1, 1, "LINESTRING(5 0,5 2,5 2,5 3)");
	me_set_edge(&ctx, 5000000003LL, 3, 4, -5000000004LL, -5000000002LL, 1, 0, "LINESTRING(10 10,0 10,0 10)");
	me_set_edge(&ctx, 5000000001LL, 1, 5, 5000000005LL, 5000000004LL, 1, 0, "LINESTRING(0 0,0 0,5 0)");
	me_set_edge(&ctx, 5000000006LL, 5, 2, 5000000002LL, -5000000001LL, 1, 0, "LINESTRING(5 0,10 0)");
	/* Isolated dangling edge inside face 1 */
	me_set_edge(&ctx, 5000000007LL, 7, 8, -5000000007LL, 5000000007LL, 1, 1, "LINESTRING(2 5,3 5,3 5,4 5)");
	/* Hole inside face 1 with smaller edge IDs than shell */
	me_set_edge(&ctx, 10, 9, 10, 11, -11, 1, 2, "LINESTRING(6 6,6 8,8 8)");
	me_set_edge(&ctx, 11, 10, 9, 10, -10, 1, 2, "LINESTRING(8 8,8 6,8 6,6 6)");

	n = lwt_GetFaceEdges(&topo, 1, &seid);
	CU_ASSERT_EQUAL_FATAL(n, 11);
	CU_ASSERT_PTR_NOT_NULL_FATAL(seid);
	/* Shell (with attached dangling excursion +5000000005, -5000000005) first, then hole, then isolated excursion
	 */
	CU_ASSERT_EQUAL(seid[0], 5000000001LL);
	CU_ASSERT_EQUAL(seid[1], 5000000005LL);
	CU_ASSERT_EQUAL(seid[2], -5000000005LL);
	CU_ASSERT_EQUAL(seid[3], 5000000006LL);
	CU_ASSERT_EQUAL(seid[4], 5000000002LL);
	CU_ASSERT_EQUAL(seid[5], 5000000003LL);
	CU_ASSERT_EQUAL(seid[6], -5000000004LL);
	CU_ASSERT_EQUAL(seid[7], 10);
	CU_ASSERT_EQUAL(seid[8], 11);
	CU_ASSERT_EQUAL(seid[9], 5000000007LL);
	CU_ASSERT_EQUAL(seid[10], -5000000007LL);
	lwfree(seid);

	/* Universal face 0 */
	n = lwt_GetFaceEdges(&topo, 0, &seid);
	CU_ASSERT_EQUAL_FATAL(n, 5);
	CU_ASSERT_PTR_NOT_NULL_FATAL(seid);
	CU_ASSERT_EQUAL(seid[0], -5000000001LL);
	CU_ASSERT_EQUAL(seid[1], 5000000004LL);
	CU_ASSERT_EQUAL(seid[2], -5000000003LL);
	CU_ASSERT_EQUAL(seid[3], -5000000002LL);
	CU_ASSERT_EQUAL(seid[4], -5000000006LL);
	lwfree(seid);
	me_ctx_free(&ctx);
}
static int
me_check_cosnap_split(const LWT_BE_TOPOLOGY *t, LWT_ELEMID orig, LWT_ELEMID first, LWT_ELEMID second)
{
	const MockMaxEdgesCtx *ctx = ((const MockMaxEdgesTopo *)t)->m;
	/* Only the primary edge gets a newly allocated half. */
	CU_ASSERT_EQUAL(orig, 1);
	CU_ASSERT_EQUAL(first, ctx->next_edge_id - 1);
	CU_ASSERT_EQUAL(second, -1);
	return 1;
}

static int
me_check_cosnap_removal(const LWT_BE_TOPOLOGY *t, LWT_ELEMID edge, LWT_ELEMID left, LWT_ELEMID right)
{
	MockMaxEdgesCtx *ctx = ((const MockMaxEdgesTopo *)t)->m;
	CU_ASSERT_EQUAL(edge, 2);
	CU_ASSERT_EQUAL(left, right);
	++ctx->cosnap_removal_checks;
	return 1;
}

static void
test_lwt_Cosnap_released_split_callback(void)
{
	for (uint32_t reverse = 0; reverse < 2; ++reverse)
	{
		MockTopologyBackend backend;
		MockMaxEdgesCtx ctx;
		LWT_TOPOLOGY topo;
		setup_mock_topology(&backend, &ctx, &topo, true);
		backend.callbacks.updateTopoGeomEdgeSplit = me_check_cosnap_split;
		backend.callbacks.checkTopoGeomRemEdge = me_check_cosnap_removal;

		LWPOINT *start = lwpoint_make2d(SRID_UNKNOWN, -4, 0);
		LWPOINT *end = lwpoint_make2d(SRID_UNKNOWN, 4, 0);
		LWPOINT *tip = lwpoint_make2d(SRID_UNKNOWN, 4, 2);
		LWPOINT *target = lwpoint_make2d(SRID_UNKNOWN, 0, 0);
		LWT_ELEMID start_id = lwt_AddIsoNode(&topo, 0, start, 1);
		LWT_ELEMID end_id = lwt_AddIsoNode(&topo, 0, end, 1);
		LWT_ELEMID tip_id = lwt_AddIsoNode(&topo, 0, tip, 1);
		LWLINE *primary = me_make_seg(-4, 0, 4, 0);
		LWLINE *edge = lwgeom_as_lwline(
		    lwgeom_from_text(reverse ? "LINESTRING(4 2,0 1,-4 0)" : "LINESTRING(-4 0,0 1,4 2)"));
		CU_ASSERT_EQUAL_FATAL(lwt_AddEdgeModFace(&topo, start_id, end_id, primary, 1), 1);
		CU_ASSERT_EQUAL_FATAL(
		    lwt_AddEdgeModFace(&topo, reverse ? tip_id : start_id, reverse ? start_id : tip_id, edge, 1), 2);
		CU_ASSERT_EQUAL(lwt_AddPoint(&topo, target, 1.4), 4);
		CU_ASSERT_EQUAL(ctx.nedges, 3);
		CU_ASSERT_EQUAL(ctx.cosnap_removal_checks, 1);

		lwline_free(edge);
		lwline_free(primary);
		lwpoint_free(target);
		lwpoint_free(tip);
		lwpoint_free(end);
		lwpoint_free(start);
		me_ctx_free(&ctx);
	}
}

static int
me_refuse_cosnap_removal(const LWT_BE_TOPOLOGY *t, LWT_ELEMID edge, LWT_ELEMID left, LWT_ELEMID right)
{
	MockMaxEdgesCtx *ctx = ((const MockMaxEdgesTopo *)t)->m;
	CU_ASSERT_EQUAL(edge, 2);
	CU_ASSERT_EQUAL(left == right, ctx->nfaces == 1);
	++ctx->cosnap_removal_checks;
	return 0;
}

static void
test_lwt_Cosnap_refused_reuse(void)
{
	for (uint32_t lens = 0; lens < 2; ++lens)
	{
		for (uint32_t reverse = 0; reverse < 2; ++reverse)
		{
			MockTopologyBackend backend;
			MockMaxEdgesCtx ctx;
			LWT_TOPOLOGY topo;
			setup_mock_topology(&backend, &ctx, &topo, true);
			backend.callbacks.checkTopoGeomRemEdge = me_refuse_cosnap_removal;

			LWLINE *primary = me_make_seg(-4, 0, 4, 0);
			LWLINE *edge = lwgeom_as_lwline(
			    lwgeom_from_text(lens ? "LINESTRING(-4 0,0 1,4 0)" : "LINESTRING(-4 0,0 1,4 2)"));
			if (reverse)
				lwgeom_reverse_in_place(lwline_as_lwgeom(edge));
			LWPOINT *start = lwpoint_make2d(SRID_UNKNOWN, -4, 0);
			LWPOINT *end = lwpoint_make2d(SRID_UNKNOWN, 4, 0);
			LWPOINT *tip = lwpoint_make2d(SRID_UNKNOWN, 4, 2);
			LWPOINT *target = lwpoint_make2d(SRID_UNKNOWN, 0, 0);
			LWT_ELEMID start_id = lwt_AddIsoNode(&topo, 0, start, 1);
			LWT_ELEMID end_id = lwt_AddIsoNode(&topo, 0, end, 1);
			LWT_ELEMID tip_id = lens ? end_id : lwt_AddIsoNode(&topo, 0, tip, 1);
			CU_ASSERT_EQUAL_FATAL(lwt_AddEdgeModFace(&topo, start_id, end_id, primary, 1), 1);
			CU_ASSERT_EQUAL_FATAL(
			    lwt_AddEdgeModFace(
				&topo, reverse ? tip_id : start_id, reverse ? start_id : tip_id, edge, 1),
			    2);
			CU_ASSERT_EQUAL_FATAL(ctx.nedges, 2);
			CU_ASSERT_PTR_NOT_NULL_FATAL(ctx.edges);
			const LWT_ISO_EDGE saved[] = {ctx.edges[0], ctx.edges[1]};
			const LWT_ELEMID next_edge = ctx.next_edge_id;
			const LWT_ELEMID next_node = ctx.next_node_id;
			CU_ASSERT_EQUAL(lwt_AddPoint(&topo, target, 1.4), -1);
			CU_ASSERT_EQUAL(ctx.cosnap_removal_checks, 1);
			CU_ASSERT_EQUAL(ctx.next_edge_id, next_edge);
			CU_ASSERT_EQUAL(ctx.next_node_id, next_node);
			CU_ASSERT_EQUAL(ctx.nnodes, lens ? 2 : 3);
			CU_ASSERT_EQUAL(ctx.nedges, 2);
			CU_ASSERT_EQUAL(ctx.nfaces, lens ? 2 : 1);
			CU_ASSERT_TRUE(lwgeom_same(lwline_as_lwgeom(primary), lwline_as_lwgeom(ctx.edges[0].geom)));
			CU_ASSERT_TRUE(lwgeom_same(lwline_as_lwgeom(edge), lwline_as_lwgeom(ctx.edges[1].geom)));
			for (uint32_t i = 0; i < 2; ++i)
			{
				CU_ASSERT_EQUAL(ctx.edges[i].start_node, saved[i].start_node);
				CU_ASSERT_EQUAL(ctx.edges[i].end_node, saved[i].end_node);
				CU_ASSERT_EQUAL(ctx.edges[i].next_left, saved[i].next_left);
				CU_ASSERT_EQUAL(ctx.edges[i].next_right, saved[i].next_right);
				CU_ASSERT_EQUAL(ctx.edges[i].face_left, saved[i].face_left);
				CU_ASSERT_EQUAL(ctx.edges[i].face_right, saved[i].face_right);
			}
			cu_error_msg_reset();
			lwline_free(edge);
			lwline_free(primary);
			lwpoint_free(target);
			lwpoint_free(tip);
			lwpoint_free(end);
			lwpoint_free(start);
			me_ctx_free(&ctx);
		}
	}
}

static int
me_refuse_secondary_insert(const LWT_BE_TOPOLOGY *t, LWT_ISO_EDGE *edges, uint64_t numelems)
{
	if (numelems == 1 && edges[0].edge_id == 4)
		return -1;
	return me_insertEdges(t, edges, numelems);
}

static void
test_lwt_Cosnap_new_halves(void)
{
	for (uint32_t refuse = 0; refuse < 2; ++refuse)
	{
		MockTopologyBackend backend;
		MockMaxEdgesCtx ctx;
		LWT_TOPOLOGY topo;
		setup_mock_topology(&backend, &ctx, &topo, true);
		backend.callbacks.insertEdges = refuse ? me_refuse_secondary_insert : me_insertEdges;

		const double xy[][2] = {{-4, 0}, {4, 0}, {-4, 1}, {4, 1}};
		for (uint32_t i = 0; i < 4; ++i)
		{
			LWPOINT *end = lwpoint_make2d(SRID_UNKNOWN, xy[i][0], xy[i][1]);
			CU_ASSERT_EQUAL(lwt_AddIsoNode(&topo, 0, end, 1), i + 1);
			lwpoint_free(end);
		}
		for (uint32_t i = 0; i < 2; ++i)
		{
			LWLINE *edge = me_make_seg(-4, i, 4, i);
			CU_ASSERT_EQUAL(lwt_AddEdgeModFace(&topo, 2 * i + 1, 2 * i + 2, edge, 1), i + 1);
			lwline_free(edge);
		}
		LWPOINT *target = lwpoint_make2d(SRID_UNKNOWN, 0, 0);
		CU_ASSERT_EQUAL(lwt_AddPoint(&topo, target, 1.4), refuse ? -1 : 5);
		CU_ASSERT_EQUAL(ctx.nedges, refuse ? 3 : 4);
		if (!refuse && ctx.nedges == 4)
		{
			const double halves[][4] = {{-4, 0, 0, 0}, {-4, 1, 0, 0}, {0, 0, 4, 0}, {0, 0, 4, 1}};
			for (uint32_t i = 0; i < 4; ++i)
			{
				const double *xy = halves[i];
				LWLINE *expected = me_make_seg(xy[0], xy[1], xy[2], xy[3]);
				CU_ASSERT_TRUE(
				    lwgeom_same(lwline_as_lwgeom(expected), lwline_as_lwgeom(ctx.edges[i].geom)));
				lwline_free(expected);
			}
		}
		cu_error_msg_reset();
		lwpoint_free(target);
		me_ctx_free(&ctx);
	}
}

static int
me_refuse_insert_nodes(const LWT_BE_TOPOLOGY *topo, LWT_ISO_NODE *nodes, uint64_t count)
{
	(void)topo;
	(void)nodes;
	(void)count;
	return 0;
}

static void
test_lwt_AddPoint_cosnap(void)
{
	MockTopologyBackend backend;
	MockMaxEdgesCtx ctx;
	LWT_TOPOLOGY topo;
	setup_mock_topology(&backend, &ctx, &topo, true);

	/* Two independent dangling edges in the universal face. */
	for (uint32_t y = 0; y < 2; y++)
	{
		LWT_ISO_NODE nodes[] = {
		    {.node_id = -1, .containing_face = -1, .geom = lwpoint_make2d(SRID_UNKNOWN, 0, y)},
		    {.node_id = -1, .containing_face = -1, .geom = lwpoint_make2d(SRID_UNKNOWN, 10, y)}};
		me_insertNodes(topo.be_topo, nodes, 2);
		LWT_ELEMID id = me_getNextEdgeId(topo.be_topo);
		LWT_ISO_EDGE edge = {.edge_id = id,
				     .start_node = nodes[0].node_id,
				     .end_node = nodes[1].node_id,
				     .next_left = -id,
				     .next_right = id,
				     .geom = me_make_seg(0, y, 10, y)};
		me_insertEdges(topo.be_topo, &edge, 1);
		lwpoint_free(nodes[0].geom);
		lwpoint_free(nodes[1].geom);
		lwline_free(edge.geom);
	}

	LWPOINT *point = lwpoint_make2d(SRID_UNKNOWN, 5, 0.25);
	backend.callbacks.insertNodes = me_refuse_insert_nodes;
	cu_error_msg_reset();
	CU_ASSERT_EQUAL(lwt_AddPoint(&topo, point, 1.1), -1);
	ASSERT_STRING_EQUAL(cu_error_msg, "_lwt_ApplyCosnapPlan: lwt_ModEdgeSplit failed");
	CU_ASSERT_EQUAL(ctx.nnodes, 4);
	CU_ASSERT_EQUAL(ctx.nedges, 2);

	backend.callbacks.insertNodes = me_insertNodes;
	cu_error_msg_reset();
	LWT_ELEMID node_id = lwt_AddPoint(&topo, point, 1.1);
	lwpoint_free(point);
	ASSERT_STRING_EQUAL(cu_error_msg, "");
	cu_error_msg_reset();
	CU_ASSERT_TRUE(node_id > 0);
	CU_ASSERT_EQUAL(ctx.nnodes, 5);
	CU_ASSERT_EQUAL(ctx.nedges, 4);

	/* Each original endpoint should be connected to the projected point. */
	for (uint32_t y = 0; y < 2; y++)
	{
		LWLINE *incoming = me_make_seg(0, y, 5, 0);
		LWLINE *outgoing = me_make_seg(5, 0, 10, y);
		uint32_t matches = 0;
		for (uint64_t i = 0; i < ctx.nedges; i++)
		{
			const LWT_ISO_EDGE *edge = &ctx.edges[i];
			if (edge->end_node == node_id && lwline_same(edge->geom, incoming))
				matches++;
			if (edge->start_node == node_id && lwline_same(edge->geom, outgoing))
				matches++;
		}
		CU_ASSERT_EQUAL(matches, 2);
		lwline_free(incoming);
		lwline_free(outgoing);
	}
	me_ctx_free(&ctx);
}

static void
test_lwt_SnapCrossingEdges_zero_new_edges_changed(void)
{
	MockTopologyBackend backend;
	MockMaxEdgesCtx ctx;
	LWT_TOPOLOGY topo;
	LWT_ELEMID n1, n2, n3, n4;
	LWLINE *s1, *s2, *s3;
	LWT_ELEMID e1_id, e2_id, e3_id;
	LWT_ISO_EDGE *snap_edges[2] = {NULL, NULL};
	LWT_ELEMID nid[2];
	double repairTol[2] = {1e-13, 1e-13};
	int num_new_edges = 0;
	int ret;

	setup_mock_topology(&backend, &ctx, &topo, true);

	LWPOINT *p1 = lwpoint_make2d(SRID_UNKNOWN, 9.0, 10.0);
	LWPOINT *p2 = lwpoint_make2d(SRID_UNKNOWN, 10.0, 10.0);
	LWPOINT *p3 = lwpoint_make2d(SRID_UNKNOWN, 11.0, 10.000000000000002);
	LWPOINT *p4 = lwpoint_make2d(SRID_UNKNOWN, 11.0, 10.000000000000004);
	n1 = lwt_AddIsoNode(&topo, 0, p1, 1);
	n2 = lwt_AddIsoNode(&topo, 0, p2, 1);
	n3 = lwt_AddIsoNode(&topo, 0, p3, 1);
	n4 = lwt_AddIsoNode(&topo, 0, p4, 1);
	lwpoint_free(p1);
	lwpoint_free(p2);
	lwpoint_free(p3);
	lwpoint_free(p4);
	CU_ASSERT_TRUE_FATAL(n1 > 0 && n2 > 0 && n3 > 0 && n4 > 0);

	s1 = me_make_seg(9.0, 10.0, 10.0, 10.0);
	s2 = me_make_seg(9.0, 10.0, 11.0, 10.000000000000002);
	s3 = me_make_seg(9.0, 10.0, 11.0, 10.000000000000004);
	e1_id = lwt_AddEdgeModFace(&topo, n1, n2, s1, 1);
	e2_id = lwt_AddEdgeModFace(&topo, n1, n3, s2, 1);
	e3_id = lwt_AddEdgeModFace(&topo, n1, n4, s3, 1);
	lwline_free(s1);
	lwline_free(s2);
	lwline_free(s3);
	CU_ASSERT_TRUE_FATAL(e1_id > 0 && e2_id > 0 && e3_id > 0);

	for (uint64_t i = 0; i < ctx.nedges; i++)
	{
		if (ctx.edges[i].edge_id == e2_id)
			snap_edges[0] = &ctx.edges[i];
		else if (ctx.edges[i].edge_id == e3_id)
			snap_edges[1] = &ctx.edges[i];
	}
	CU_ASSERT_PTR_NOT_NULL_FATAL(snap_edges[0]);
	CU_ASSERT_PTR_NOT_NULL_FATAL(snap_edges[1]);

	nid[0] = n2;
	nid[1] = n2;
	ret = _lwt_SnapCrossingEdgesToEndpoints(&topo, nid, repairTol, snap_edges, 2, &num_new_edges);

	/* E2 collapsed its first half onto E1 -> 0 new edges, but topology DID change,
	 * and stale cross_edges walking must stop before mutating E3. */
	CU_ASSERT_EQUAL(ret, 1);
	CU_ASSERT_EQUAL(num_new_edges, 0);
	CU_ASSERT_EQUAL(snap_edges[0]->start_node, n2);
	CU_ASSERT_EQUAL(snap_edges[1]->start_node, n1);

	me_ctx_free(&ctx);
}

static void
test_lwt_AddLine_short_reverse(void)
{
	MockTopologyBackend backend;
	MockMaxEdgesCtx ctx;
	LWT_TOPOLOGY topo;
	LWLINE *fwd1, *rev1, *fwd2, *rev2;
	LWT_ELEMID *ids;
	int nedges = 0;

	setup_mock_topology(&backend, &ctx, &topo, true);

	fwd1 = me_make_seg(0.0, 0.0, 1e-160, 0.0);
	rev1 = me_make_seg(1e-160, 0.0, 0.0, 0.0);
	ids = lwt_AddLine(&topo, fwd1, 0.0, &nedges, -1);
	CU_ASSERT_PTR_NOT_NULL_FATAL(ids);
	CU_ASSERT_EQUAL(nedges, 1);
	CU_ASSERT_EQUAL(ids[0], 1);
	lwfree(ids);

	ids = lwt_AddLine(&topo, fwd1, 0.0, &nedges, -1);
	CU_ASSERT_PTR_NOT_NULL_FATAL(ids);
	CU_ASSERT_EQUAL(nedges, 1);
	CU_ASSERT_EQUAL(ids[0], 1);
	lwfree(ids);

	ids = lwt_AddLine(&topo, rev1, 0.0, &nedges, -1);
	CU_ASSERT_PTR_NOT_NULL_FATAL(ids);
	CU_ASSERT_EQUAL(nedges, 1);
	CU_ASSERT_EQUAL(ids[0], -1);
	lwfree(ids);

	fwd2 = me_make_seg(1.0, 0.0, 1.0, 1e-160);
	rev2 = me_make_seg(1.0, 1e-160, 1.0, 0.0);
	ids = lwt_AddLine(&topo, fwd2, 0.0, &nedges, -1);
	CU_ASSERT_PTR_NOT_NULL_FATAL(ids);
	CU_ASSERT_EQUAL(nedges, 1);
	CU_ASSERT_EQUAL(ids[0], 2);
	lwfree(ids);

	ids = lwt_AddLine(&topo, rev2, 0.0, &nedges, -1);
	CU_ASSERT_PTR_NOT_NULL_FATAL(ids);
	CU_ASSERT_EQUAL(nedges, 1);
	CU_ASSERT_EQUAL(ids[0], -2);
	lwfree(ids);

	lwline_free(fwd1);
	lwline_free(rev1);
	lwline_free(fwd2);
	lwline_free(rev2);
	me_ctx_free(&ctx);
}

static LWT_ISO_NODE *
me_getNodeWithinDistance2D_all(const LWT_BE_TOPOLOGY *t,
			       const LWPOINT *pt,
			       double dist,
			       uint64_t *numelems,
			       int fields,
			       int64_t limit)
{
	MockMaxEdgesCtx *m = ((const MockMaxEdgesTopo *)t)->m;
	LWT_ISO_NODE *res;
	if (limit < 0)
		return me_getNodeWithinDistance2D(t, pt, dist, numelems, fields, limit);
	if (!m->nnodes)
	{
		*numelems = 0;
		return NULL;
	}
	res = lwalloc(sizeof(LWT_ISO_NODE) * m->nnodes);
	for (uint64_t i = 0; i < m->nnodes; i++)
	{
		res[i] = m->nodes[i];
		res[i].geom = (fields & LWT_COL_NODE_GEOM)
				  ? lwgeom_as_lwpoint(lwgeom_clone_deep(lwpoint_as_lwgeom(m->nodes[i].geom)))
				  : NULL;
	}
	*numelems = m->nnodes;
	return res;
}

static void
test_lwt_AddPoint_nearest_tie_and_boundary(void)
{
	MockTopologyBackend backend;
	MockMaxEdgesCtx ctx;
	LWT_TOPOLOGY topo;
	LWPOINT *query;
	LWT_ELEMID id;

	/* Reversed candidate order in backend: larger node_id (20) appears before smaller (10). */
	setup_mock_topology(&backend, &ctx, &topo, true);
	backend.callbacks.getNodeWithinDistance2D = me_getNodeWithinDistance2D_all;
	LWT_ISO_NODE pair[2] = {{.node_id = 20, .containing_face = 0, .geom = lwpoint_make2d(SRID_UNKNOWN, 0.0, 0.0)},
				{.node_id = 10, .containing_face = 0, .geom = lwpoint_make2d(SRID_UNKNOWN, 2.0, 0.0)}};
	me_insertNodes(topo.be_topo, pair, 2);
	lwpoint_free(pair[0].geom);
	lwpoint_free(pair[1].geom);
	ctx.next_node_id = 100;

	/* Equal distance tie-breaker must pick smallest node_id regardless of backend order. */
	query = lwpoint_make2d(SRID_UNKNOWN, 1.0, 0.0);
	id = lwt_AddPoint(&topo, query, 1.5);
	CU_ASSERT_EQUAL(id, 10);
	CU_ASSERT_EQUAL(ctx.nnodes, 2);

	/* Exact tolerance boundary (dist == tol) must not snap to existing node. */
	id = lwt_AddPoint(&topo, query, 1.0);
	CU_ASSERT_EQUAL(id, 100);
	CU_ASSERT_EQUAL(ctx.nnodes, 3);
	lwpoint_free(query);

	/* Zero tolerance snaps only on exact zero distance. */
	query = lwpoint_make2d(SRID_UNKNOWN, 0.0, 0.0);
	id = lwt_AddPoint(&topo, query, 0.0);
	CU_ASSERT_EQUAL(id, 20);
	CU_ASSERT_EQUAL(ctx.nnodes, 3);
	lwpoint_free(query);

	query = lwpoint_make2d(SRID_UNKNOWN, 0.1, 0.0);
	id = lwt_AddPoint(&topo, query, 0.0);
	CU_ASSERT_EQUAL(id, 101);
	CU_ASSERT_EQUAL(ctx.nnodes, 4);
	lwpoint_free(query);
	me_ctx_free(&ctx);

	/* A NaN-coordinate candidate must not snap even when placed before a valid candidate. */
	setup_mock_topology(&backend, &ctx, &topo, true);
	backend.callbacks.getNodeWithinDistance2D = me_getNodeWithinDistance2D_all;
	LWT_ISO_NODE nan_and_valid[2] = {
	    {.node_id = 1, .containing_face = 0, .geom = lwpoint_make2d(SRID_UNKNOWN, NAN, 0.0)},
	    {.node_id = 10, .containing_face = 0, .geom = lwpoint_make2d(SRID_UNKNOWN, 2.0, 0.0)}};
	me_insertNodes(topo.be_topo, nan_and_valid, 2);
	lwpoint_free(nan_and_valid[0].geom);
	lwpoint_free(nan_and_valid[1].geom);
	ctx.next_node_id = 100;

	query = lwpoint_make2d(SRID_UNKNOWN, 1.9, 0.0);
	id = lwt_AddPoint(&topo, query, 0.5);
	CU_ASSERT_EQUAL(id, 10);
	CU_ASSERT_EQUAL(ctx.nnodes, 2);
	lwpoint_free(query);
	me_ctx_free(&ctx);

	/* Forward candidate order: smaller node_id (5) appears before larger (15). */
	setup_mock_topology(&backend, &ctx, &topo, true);
	backend.callbacks.getNodeWithinDistance2D = me_getNodeWithinDistance2D_all;
	LWT_ISO_NODE fwd_pair[2] = {
	    {.node_id = 5, .containing_face = 0, .geom = lwpoint_make2d(SRID_UNKNOWN, 0.0, 0.0)},
	    {.node_id = 15, .containing_face = 0, .geom = lwpoint_make2d(SRID_UNKNOWN, 2.0, 0.0)}};
	me_insertNodes(topo.be_topo, fwd_pair, 2);
	lwpoint_free(fwd_pair[0].geom);
	lwpoint_free(fwd_pair[1].geom);
	ctx.next_node_id = 100;

	query = lwpoint_make2d(SRID_UNKNOWN, 1.0, 0.0);
	id = lwt_AddPoint(&topo, query, 1.5);
	CU_ASSERT_EQUAL(id, 5);
	CU_ASSERT_EQUAL(ctx.nnodes, 2);
	lwpoint_free(query);
	me_ctx_free(&ctx);
}

static LWT_ISO_EDGE *
me_getEdgeById_unique(const LWT_BE_TOPOLOGY *t, const LWT_ELEMID *ids, uint64_t *numelems, int fields)
{
	MockMaxEdgesCtx *m = ((const MockMaxEdgesTopo *)t)->m;
	uint64_t req = *numelems, outn = 0;
	LWT_ISO_EDGE *res = lwalloc(sizeof(LWT_ISO_EDGE) * (m->nedges ? m->nedges : 1));
	(void)fields;
	/* Match SQL IN (...) semantics: return each edge at most once regardless of duplicates in ids. */
	for (uint64_t j = 0; j < m->nedges; j++)
	{
		for (uint64_t i = 0; i < req; i++)
		{
			if (m->edges[j].edge_id == ids[i])
			{
				res[outn] = m->edges[j];
				res[outn].geom =
				    lwgeom_as_lwline(lwgeom_clone_deep(lwline_as_lwgeom(m->edges[j].geom)));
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

static void
test_lwt_AddFaceSplit_dangling_ring_dedup(void)
{
	MockTopologyBackend backend;
	MockMaxEdgesCtx ctx;
	LWT_TOPOLOGY topo;
	LWLINE *base, *spur, *close_line;
	LWT_ELEMID *ids;
	int nedges = 0;

	setup_mock_topology(&backend, &ctx, &topo, true);
	backend.callbacks.getEdgeById = me_getEdgeById_unique;

	/* Build an open chain with an inward dangling edge, then close the face. */
	base = (LWLINE *)lwgeom_from_text("LINESTRING(0 0, 5 0, 10 0)");
	spur = (LWLINE *)lwgeom_from_text("LINESTRING(5 0, 5 4)");
	close_line = (LWLINE *)lwgeom_from_text("LINESTRING(10 0, 10 10, 0 10, 0 0)");

	ids = lwt_AddLine(&topo, base, 0.0, &nedges, -1);
	CU_ASSERT_PTR_NOT_NULL_FATAL(ids);
	CU_ASSERT_EQUAL(nedges, 1);
	lwfree(ids);

	ids = lwt_AddLine(&topo, spur, 0.0, &nedges, -1);
	CU_ASSERT_PTR_NOT_NULL_FATAL(ids);
	CU_ASSERT_EQUAL(nedges, 1);
	lwfree(ids);

	ids = lwt_AddLine(&topo, close_line, 0.0, &nedges, -1);
	CU_ASSERT_PTR_NOT_NULL_FATAL(ids);
	CU_ASSERT_EQUAL(nedges, 1);
	lwfree(ids);

	/* Face 1 must exist with the outer square MBR despite the repeated +e/-e spur traversal. */
	CU_ASSERT_EQUAL(ctx.nfaces, 2);
	CU_ASSERT_PTR_NOT_NULL_FATAL(ctx.faces[1].mbr);
	CU_ASSERT_DOUBLE_EQUAL(ctx.faces[1].mbr->xmin, 0.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(ctx.faces[1].mbr->ymin, 0.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(ctx.faces[1].mbr->xmax, 10.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(ctx.faces[1].mbr->ymax, 10.0, 1e-12);

	LWGEOM *face_geom = lwt_GetFaceGeometry(&topo, ctx.faces[1].face_id);
	CU_ASSERT_PTR_NOT_NULL_FATAL(face_geom);
	CU_ASSERT_EQUAL(face_geom->type, POLYGONTYPE);
	CU_ASSERT_DOUBLE_EQUAL(lwgeom_area(face_geom), 100.0, 1e-12);
	lwgeom_free(face_geom);

	lwline_free(base);
	lwline_free(spur);
	lwline_free(close_line);
	me_ctx_free(&ctx);
}

static LWT_ELEMID *
me_getShorterSplitRingEdges(const LWT_BE_TOPOLOGY *t,
			    LWT_ELEMID new_edge_id,
			    LWT_ELEMID pos_start,
			    LWT_ELEMID pos_end,
			    LWT_ELEMID neg_start,
			    LWT_ELEMID neg_end,
			    uint64_t *numelems,
			    LWT_ELEMID *out_sedge,
			    LWT_ELEMID **out_other_edges)
{
	MockMaxEdgesCtx *m = ((const MockMaxEdgesTopo *)t)->m;
	LWT_ELEMID *rings[2] = {NULL, NULL};
	uint64_t counts[2] = {0, 0};
	uint64_t caps[2] = {0, 0};
	LWT_ELEMID cur[2] = {pos_start, neg_start};
	LWT_ELEMID seeds[2] = {new_edge_id, -new_edge_id};
	LWT_ELEMID ends[2] = {pos_end, neg_end};
	LWT_ELEMID opposite[2] = {neg_end, pos_end};
	bool active[2] = {pos_start != 0, neg_start != 0};
	bool closed[2] = {false, false};

	if (out_other_edges)
		*out_other_edges = NULL;
	if (out_sedge)
		*out_sedge = pos_start ? new_edge_id : -new_edge_id;

	for (int s = 0; s < 2; ++s)
	{
		if (!active[s])
			continue;
		caps[s] = 16;
		rings[s] = lwalloc(sizeof(LWT_ELEMID) * caps[s]);
		rings[s][counts[s]++] = seeds[s];
	}

	while ((active[0] && !closed[0]) || (active[1] && !closed[1]))
	{
		for (int s = 0; s < 2; ++s)
		{
			const LWT_ISO_EDGE *e = NULL;
			LWT_ELEMID seid = cur[s];
			if (!active[s] || closed[s])
				continue;
			if (counts[s] == caps[s])
			{
				caps[s] *= 2;
				rings[s] = lwrealloc(rings[s], sizeof(LWT_ELEMID) * caps[s]);
			}
			rings[s][counts[s]++] = seid;
			if (opposite[s] && seid == opposite[s])
			{
				lwfree(rings[0]);
				lwfree(rings[1]);
				*numelems = 0;
				return NULL;
			}
			if (seid == ends[s])
			{
				closed[s] = true;
				continue;
			}
			for (uint64_t j = 0; j < m->nedges; ++j)
			{
				if (m->edges[j].edge_id == llabs(seid))
				{
					e = &m->edges[j];
					break;
				}
			}
			if (!e)
			{
				lwfree(rings[0]);
				lwfree(rings[1]);
				*numelems = UINT64_MAX;
				return NULL;
			}
			cur[s] = seid > 0 ? e->next_left : e->next_right;
		}
		if (closed[0] && (!active[1] || closed[1] || counts[1] >= counts[0]))
			break;
		if (closed[1] && (!active[0] || closed[0] || counts[0] >= counts[1]))
			break;
	}

	if (closed[0] && closed[1] && counts[0] == counts[1])
	{
		*numelems = counts[0];
		if (out_sedge)
			*out_sedge = seeds[0];
		if (out_other_edges)
			*out_other_edges = rings[1];
		else
			lwfree(rings[1]);
		return rings[0];
	}
	if (closed[0] && (!closed[1] || counts[0] < counts[1]))
	{
		lwfree(rings[1]);
		*numelems = counts[0];
		if (out_sedge)
			*out_sedge = seeds[0];
		return rings[0];
	}
	lwfree(rings[0]);
	*numelems = counts[1];
	if (out_sedge)
		*out_sedge = seeds[1];
	return rings[1];
}

static void
test_lwt_AddEdge_preinsert_split_and_cw_island(void)
{
	MockTopologyBackend backend;
	MockMaxEdgesCtx ctx;
	LWT_TOPOLOGY topo;
	LWLINE *outer_line, *island_line, *chord;
	LWT_ELEMID *ids;
	int nedges = 0;

	setup_mock_topology(&backend, &ctx, &topo, true);
	backend.callbacks.getShorterSplitRingEdges = me_getShorterSplitRingEdges;

	/* 1. Isolated CCW square in universe face 0: 0 edge updates, 1 node update */
	outer_line = (LWLINE *)lwgeom_from_text("LINESTRING(0 0, 10 0, 10 10, 0 10, 0 0)");
	ids = lwt_AddLine(&topo, outer_line, 0.0, &nedges, -1);
	CU_ASSERT_PTR_NOT_NULL_FATAL(ids);
	CU_ASSERT_EQUAL_FATAL(nedges, 1);
	CU_ASSERT_PTR_NOT_NULL_FATAL(ctx.edges);
	CU_ASSERT_EQUAL(ctx.edge_updates, 0);
	CU_ASSERT_EQUAL(ctx.node_updates, 1);
	CU_ASSERT_EQUAL(ctx.nfaces, 2);
	CU_ASSERT_EQUAL(ctx.edges[0].face_left, 1);
	CU_ASSERT_EQUAL(ctx.edges[0].face_right, 0);
	lwfree(ids);

	/* 2. Isolated CW island inside face 1: keeps face 1 on outer edge, 0 edge updates */
	ctx.edge_updates = 0;
	ctx.node_updates = 0;
	island_line = (LWLINE *)lwgeom_from_text("LINESTRING(2 2, 2 4, 4 4, 4 2, 2 2)");
	ids = lwt_AddLine(&topo, island_line, 0.0, &nedges, -1);
	CU_ASSERT_PTR_NOT_NULL_FATAL(ids);
	CU_ASSERT_EQUAL(nedges, 1);
	CU_ASSERT_EQUAL(ctx.edge_updates, 0);
	CU_ASSERT_EQUAL(ctx.node_updates, 1);
	CU_ASSERT_EQUAL(ctx.nfaces, 3);
	CU_ASSERT_EQUAL(ctx.edges[0].face_left, 1);
	CU_ASSERT_EQUAL(ctx.edges[1].face_left, 1);
	CU_ASSERT_EQUAL(ctx.edges[1].face_right, 2);
	lwfree(ids);

	/* 3. Connected split on outer face via getShorterSplitRingEdges:
	 * Split outer edge at (5,0) and (5,10), then add chord (5,0)->(5,10).
	 * New chord edge has 0 post-insert updates; prev_right & prev_left each updated once.
	 */
	LWPOINT *p1 = lwpoint_make2d(SRID_UNKNOWN, 5.0, 0.0);
	LWPOINT *p2 = lwpoint_make2d(SRID_UNKNOWN, 5.0, 10.0);
	CU_ASSERT_TRUE_FATAL(lwt_AddPoint(&topo, p1, 0.0) > 0);
	CU_ASSERT_TRUE_FATAL(lwt_AddPoint(&topo, p2, 0.0) > 0);
	lwpoint_free(p1);
	lwpoint_free(p2);

	uint64_t edges_before = ctx.nedges;
	ctx.edge_updates = 0;
	chord = (LWLINE *)lwgeom_from_text("LINESTRING(5 0, 5 10)");
	ids = lwt_AddLine(&topo, chord, 0.0, &nedges, -1);
	CU_ASSERT_PTR_NOT_NULL_FATAL(ids);
	CU_ASSERT_EQUAL(nedges, 1);
	CU_ASSERT_EQUAL(ctx.nedges, edges_before + 1);
	CU_ASSERT_EQUAL(ctx.edge_updates, 2);
	CU_ASSERT_EQUAL(ctx.nfaces, 4);
	lwfree(ids);

	lwline_free(outer_line);
	lwline_free(island_line);
	lwline_free(chord);
	me_ctx_free(&ctx);
}

static void
test_lwt_AddLine_3d_split_preserves_edge_z(void)
{
	MockTopologyBackend backend;
	MockMaxEdgesCtx ctx;
	LWT_TOPOLOGY topo;
	LWLINE *l1, *l2;
	LWPOINT *pt2d;
	LWT_ELEMID *ids;
	LWT_ELEMID nid;
	int nedges = 0;

	/* 1. Large-coordinate endpoint snap within automatic tolerance (-1) on a sloping edge */
	setup_mock_topology(&backend, &ctx, &topo, false);
	topo.hasZ = 1;
	l1 = (LWLINE *)lwgeom_from_text("LINESTRING Z (100000000 0 10, 100000010 0.0000001 20)");
	l2 = (LWLINE *)lwgeom_from_text("LINESTRING Z (100000005 0 99, 100000005 -5 99)");
	ids = lwt_AddLine(&topo, l1, -1.0, &nedges, -1);
	CU_ASSERT_PTR_NOT_NULL_FATAL(ids);
	lwfree(ids);
	ids = lwt_AddLine(&topo, l2, -1.0, &nedges, -1);
	CU_ASSERT_PTR_NOT_NULL_FATAL(ids);
	lwfree(ids);
	CU_ASSERT_EQUAL_FATAL(ctx.nnodes, 4);
	CU_ASSERT_EQUAL_FATAL(ctx.nedges, 3);
	CU_ASSERT_DOUBLE_EQUAL(lwpoint_get_z(ctx.nodes[2].geom), 15.0, 1e-12);
	for (uint64_t i = 0; i < ctx.nedges; i++)
	{
		POINT4D ep;
		LWT_ISO_NODE *sn = NULL, *en = NULL;
		for (uint64_t j = 0; j < ctx.nnodes; j++)
		{
			if (ctx.nodes[j].node_id == ctx.edges[i].start_node)
				sn = &ctx.nodes[j];
			if (ctx.nodes[j].node_id == ctx.edges[i].end_node)
				en = &ctx.nodes[j];
		}
		CU_ASSERT_PTR_NOT_NULL_FATAL(sn);
		CU_ASSERT_PTR_NOT_NULL_FATAL(en);
		getPoint4d_p(ctx.edges[i].geom->points, 0, &ep);
		CU_ASSERT_DOUBLE_EQUAL(ep.z, lwpoint_get_z(sn->geom), 1e-12);
		getPoint4d_p(ctx.edges[i].geom->points, ctx.edges[i].geom->points->npoints - 1, &ep);
		CU_ASSERT_DOUBLE_EQUAL(ep.z, lwpoint_get_z(en->geom), 1e-12);
	}
	lwline_free(l1);
	lwline_free(l2);
	me_ctx_free(&ctx);

	/* 2. 2D point splitting a 3D edge keeps interpolated Z (never NaN) */
	setup_mock_topology(&backend, &ctx, &topo, false);
	topo.hasZ = 1;
	l1 = (LWLINE *)lwgeom_from_text("LINESTRING Z (0 0 10, 10 0 20)");
	ids = lwt_AddLine(&topo, l1, 0.0, &nedges, -1);
	CU_ASSERT_PTR_NOT_NULL_FATAL(ids);
	lwfree(ids);
	pt2d = (LWPOINT *)lwgeom_from_text("POINT(5 0.002)");
	nid = lwt_AddPoint(&topo, pt2d, 0.01);
	CU_ASSERT_TRUE(nid > 0);
	CU_ASSERT_EQUAL_FATAL(ctx.nnodes, 3);
	CU_ASSERT_DOUBLE_EQUAL(lwpoint_get_z(ctx.nodes[2].geom), 15.0, 1e-12);
	lwpoint_free(pt2d);
	lwline_free(l1);
	me_ctx_free(&ctx);
}

static void
test_lwt_sqlmm_precision_endpoint_snap(void)
{
	MockTopologyBackend backend;
	MockMaxEdgesCtx ctx;
	LWT_TOPOLOGY topo;
	LWT_ELEMID n1, n2, n3, n4, e1, e2, e3, e4;
	LWLINE *line, *bad, *collapse;
	const POINT2D *sp, *ep;

	setup_mock_topology(&backend, &ctx, &topo, true);
	topo.precision = 0.5;

	n1 = me_add_iso_node(&topo, 0, 0.0, 0.0);
	n2 = me_add_iso_node(&topo, 0, 10.0, 0.0);
	n3 = me_add_iso_node(&topo, 0, 10.0, 10.0);
	n4 = me_add_iso_node(&topo, 0, 0.0, 10.0);

	/* lwt_AddIsoEdge snaps endpoints within topo->precision without mutating caller line */
	line = (LWLINE *)lwgeom_from_text("LINESTRING(0.1 -0.1, 0 0, 9.8 0.2)");
	e1 = lwt_AddIsoEdge(&topo, n1, n2, line);
	CU_ASSERT_TRUE_FATAL(e1 > 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(ctx.edges);
	CU_ASSERT_PTR_NOT_NULL_FATAL(ctx.edges[e1 - 1].geom);
	sp = getPoint2d_cp(line->points, 0);
	ep = getPoint2d_cp(line->points, line->points->npoints - 1);
	CU_ASSERT_DOUBLE_EQUAL(sp->x, 0.1, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(ep->x, 9.8, 1e-12);
	CU_ASSERT_EQUAL(ctx.edges[e1 - 1].geom->points->npoints, 2);
	CU_ASSERT_DOUBLE_EQUAL(getPoint2d_cp(ctx.edges[e1 - 1].geom->points, 0)->x, 0.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(getPoint2d_cp(ctx.edges[e1 - 1].geom->points, 0)->y, 0.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(getPoint2d_cp(ctx.edges[e1 - 1].geom->points, 1)->x, 10.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(getPoint2d_cp(ctx.edges[e1 - 1].geom->points, 1)->y, 0.0, 1e-12);
	lwline_free(line);

	/* lwt_ChangeEdgeGeom snaps endpoints within topo->precision without mutating caller line */
	line = (LWLINE *)lwgeom_from_text("LINESTRING(0.2 0.2, 5 1, 9.8 0.2)");
	CU_ASSERT_EQUAL(lwt_ChangeEdgeGeom(&topo, e1, line), 0);
	CU_ASSERT_DOUBLE_EQUAL(getPoint2d_cp(line->points, 0)->x, 0.2, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(getPoint2d_cp(ctx.edges[e1 - 1].geom->points, 0)->x, 0.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(getPoint2d_cp(ctx.edges[e1 - 1].geom->points, 2)->x, 10.0, 1e-12);
	lwline_free(line);

	bad = (LWLINE *)lwgeom_from_text("LINESTRING(0.6 0, 5 1, 10 0)");
	cu_error_msg_reset();
	CU_ASSERT_EQUAL(lwt_ChangeEdgeGeom(&topo, e1, bad), -1);
	CU_ASSERT_STRING_EQUAL(cu_error_msg,
			       "_lwt_ChangeEdgeGeom_internal: SQL/MM Spatial exception - start node not geometry start point.");
	cu_error_msg_reset();
	lwline_free(bad);

	/* Beyond topo->precision must still fail */
	bad = (LWLINE *)lwgeom_from_text("LINESTRING(10.6 0, 10 10)");
	cu_error_msg_reset();
	CU_ASSERT_EQUAL(lwt_AddEdgeModFace(&topo, n2, n3, bad, 0), -1);
	CU_ASSERT_STRING_EQUAL(cu_error_msg,
			       "_lwt_AddEdge: SQL/MM Spatial exception - start node not geometry start point.");
	cu_error_msg_reset();
	lwline_free(bad);

	/* lwt_AddEdgeModFace and lwt_AddEdgeNewFaces snap endpoints within topo->precision */
	line = (LWLINE *)lwgeom_from_text("LINESTRING(10.1 0.1, 10 9.9)");
	e2 = lwt_AddEdgeModFace(&topo, n2, n3, line, 0);
	CU_ASSERT_TRUE_FATAL(e2 > 0);
	CU_ASSERT_DOUBLE_EQUAL(getPoint2d_cp(ctx.edges[e2 - 1].geom->points, 0)->x, 10.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(getPoint2d_cp(ctx.edges[e2 - 1].geom->points, 1)->y, 10.0, 1e-12);
	lwline_free(line);

	line = (LWLINE *)lwgeom_from_text("LINESTRING(9.9 10.1, 0.1 9.9)");
	e3 = lwt_AddEdgeNewFaces(&topo, n3, n4, line, 0);
	CU_ASSERT_TRUE_FATAL(e3 > 0);
	lwline_free(line);

	line = (LWLINE *)lwgeom_from_text("LINESTRING(-0.1 9.9, 0.1 0.1)");
	e4 = lwt_AddEdgeNewFaces(&topo, n4, n1, line, 0);
	CU_ASSERT_TRUE_FATAL(e4 > 0);
	CU_ASSERT_EQUAL(ctx.nfaces, 2);
	lwline_free(line);

	/* Snapping both ends to same node of a 2-point line collapses and must error cleanly */
	collapse = (LWLINE *)lwgeom_from_text("LINESTRING(0.1 0, 0 0)");
	cu_error_msg_reset();
	CU_ASSERT_EQUAL(lwt_AddEdgeModFace(&topo, n1, n1, collapse, 0), -1);
	CU_ASSERT_STRING_EQUAL(cu_error_msg,
			       "_lwt_SnapLineEndpointsToNodes: Invalid edge (no two distinct vertices exist)");
	cu_error_msg_reset();
	lwline_free(collapse);

	me_ctx_free(&ctx);
}

static void
test_lwt_GetByPoint_topology_precision(void)
{
	LWT_BE_CALLBACKS cb;
	LWT_BE_IFACE iface;
	MockMaxEdgesCtx ctx;
	MockMaxEdgesTopo be_topo;
	LWT_TOPOLOGY topo;
	LWPOINT *qpt = (LWPOINT *)lwgeom_from_text("POINT(0 0)");
	const char *node_wkts[2] = {"POINT(1 0)", "POINT(3 0)"};
	const char *edge_wkts[2] = {"LINESTRING(1 -1, 1 1)", "LINESTRING(3 -1, 3 1)"};

	memset(&cb, 0, sizeof(cb));
	cb.lastErrorMessage = me_lastErrorMessage;
	cb.getNodeWithinDistance2D = me_getNodeWithinDistance2D;
	cb.getEdgeWithinDistance2D = me_getEdgeWithinDistance2D;
	iface = (LWT_BE_IFACE){.cb = &cb};

	me_ctx_init(&ctx, false);
	ctx.cap_nodes = 2;
	ctx.nodes = lwalloc(sizeof(LWT_ISO_NODE) * ctx.cap_nodes);
	memset(ctx.nodes, 0, sizeof(LWT_ISO_NODE) * ctx.cap_nodes);
	ctx.cap_edges = 2;
	ctx.edges = lwalloc(sizeof(LWT_ISO_EDGE) * ctx.cap_edges);
	memset(ctx.edges, 0, sizeof(LWT_ISO_EDGE) * ctx.cap_edges);
	for (int i = 0; i < 2; i++)
	{
		ctx.nodes[i].node_id = i + 1;
		ctx.nodes[i].containing_face = 0;
		ctx.nodes[i].geom = (LWPOINT *)lwgeom_from_text(node_wkts[i]);
		ctx.edges[i].edge_id = i + 1;
		ctx.edges[i].geom = (LWLINE *)lwgeom_from_text(edge_wkts[i]);
	}
	ctx.nnodes = 2;
	ctx.nedges = 2;

	be_topo.m = &ctx;
	topo.be_iface = &iface;
	topo.be_topo = (LWT_BE_TOPOLOGY *)&be_topo;
	topo.srid = SRID_UNKNOWN;
	topo.hasZ = 0;

	/* tol = -1 uses topo.precision when > 0 */
	topo.precision = 1.5;
	CU_ASSERT_EQUAL(lwt_GetNodeByPoint(&topo, qpt, -1), 1);
	CU_ASSERT_EQUAL(lwt_GetEdgeByPoint(&topo, qpt, -1), 1);

	topo.precision = 0.5;
	CU_ASSERT_EQUAL(lwt_GetNodeByPoint(&topo, qpt, -1), 0);
	CU_ASSERT_EQUAL(lwt_GetEdgeByPoint(&topo, qpt, -1), 0);

	/* tol = -1 with precision = 0 uses automatic minimum tolerance */
	topo.precision = 0.0;
	CU_ASSERT_EQUAL(lwt_GetNodeByPoint(&topo, qpt, -1), 0);
	CU_ASSERT_EQUAL(lwt_GetEdgeByPoint(&topo, qpt, -1), 0);

	/* Negative tolerances other than -1 must error cleanly */
	cu_error_msg_reset();
	CU_ASSERT_EQUAL(lwt_GetNodeByPoint(&topo, qpt, -2.0), -1);
	CU_ASSERT_STRING_EQUAL(cu_error_msg, "lwt_GetNodeByPoint: Tolerance must be -1 or >=0");
	cu_error_msg_reset();
	CU_ASSERT_EQUAL(lwt_GetEdgeByPoint(&topo, qpt, -0.5), -1);
	CU_ASSERT_STRING_EQUAL(cu_error_msg, "lwt_GetEdgeByPoint: Tolerance must be -1 or >=0");
	cu_error_msg_reset();

	lwpoint_free(qpt);
	me_ctx_free(&ctx);
}

static void
cu_topo_init_mock(MockTopologyBackend *backend,
		  MockMaxEdgesCtx *ctx,
		  LWT_TOPOLOGY *topo,
		  const char *const *edge_wkts,
		  uint64_t nedges)
{
	me_setup_legacy_topo(backend, ctx, topo);
	for (uint64_t i = 0; i < nedges; ++i)
	{
		ctx->edges[i].edge_id = (LWT_ELEMID)(i + 1);
		ctx->edges[i].geom = lwgeom_as_lwline(lwgeom_from_text(edge_wkts[i]));
	}
	ctx->nedges = nedges;
}

static void
test_lwt_TopoSnap(void)
{
	static const struct {
		double snap, removal;
		bool recursive;
		const char *edges[2], *input, *expected;
	} cases[] = {
	    /* Only the closest vertex is inserted without recursion. */
	    {3,
	     -1,
	     false,
	     {"LINESTRING(0 0,5 2,10 0)", "LINESTRING(10 0,15 2,20 0)"},
	     "LINESTRING(0 0,20 0)",
	     "LINESTRING(0 0,10 0,20 0)"},
	    {3,
	     -1,
	     true,
	     {"LINESTRING(0 0,5 2,10 0)", "LINESTRING(10 0,15 2,20 0)"},
	     "LINESTRING(0 0,20 0)",
	     "LINESTRING(0 0,5 2,10 0,15 2,20 0)"},
	    /* Expanding the search must find a previously out-of-range edge. */
	    {5,
	     -1,
	     true,
	     {"LINESTRING(0 0,5 4)", "LINESTRING(5 4,8 7)"},
	     "LINESTRING(0 0,10 0)",
	     "LINESTRING(0 0,5 4,8 7,10 0)"},
	    /* Preserve arcs and interpolate from the unsplit segment. */
	    {2,
	     -1,
	     true,
	     {"LINESTRING(0 0,5 1,10 0)"},
	     "MULTICURVE((0 0,10 0),CIRCULARSTRING(0 0,5 5,10 0))",
	     "MULTICURVE((0 0,5 1,10 0),CIRCULARSTRING(0 0,5 5,10 0))"},
	    {1,
	     -1,
	     true,
	     {"LINESTRING(1 0,3 1)"},
	     "LINESTRING M(0 0 1e16,6 0 -1e16)",
	     "LINESTRING M(0 0 1e16,1 0 6666666666666667,3 1 0,6 0 -1e16)"},
	    /* A raised V never covers its chord, even if squared lengths overflow or underflow. */
	    {1e-200,
	     -1,
	     true,
	     {"LINESTRING(0 0,1e-200 1e-200,2e-200 0)"},
	     "LINESTRING(0 0,2e-200 0)",
	     "LINESTRING(0 0,1e-200 1e-200,2e-200 0)"},
	    {1e200,
	     -1,
	     true,
	     {"LINESTRING(0 0,1e200 1e200,2e200 0)"},
	     "LINESTRING(0 0,2e200 0)",
	     "LINESTRING(0 0,1e200 1e200,2e200 0)"},
	    /* A single edge can cover the whole segment across its closing point. */
	    {0, -1, true, {"LINESTRING(1 0,0 0,0 1,2 1,2 0,1 0)"}, "LINESTRING(0 0,2 0)", "LINESTRING(0 0,2 0)"},
	    /* On a tie a projected endpoint blocks removal in either edge order. */
	    {0,
	     1,
	     true,
	     {"LINESTRING(0 0,10 0)", "LINESTRING(5 2,5 4)"},
	     "LINESTRING(1 0,5 1,9 3)",
	     "LINESTRING(1 0,5 1,9 3)"},
	    {0,
	     1,
	     true,
	     {"LINESTRING(5 2,5 4)", "LINESTRING(0 0,10 0)"},
	     "LINESTRING(1 0,5 1,9 3)",
	     "LINESTRING(1 0,5 1,9 3)"},
	    /* Opposite sides of a tolerance obscured by cancellation. */
	    {0,
	     1e-8,
	     true,
	     {"LINESTRING(0 0,200000005 200000003)"},
	     "LINESTRING(0 0,100000002 100000001,200000005 200000003)",
	     "LINESTRING(0 0,200000005 200000003)"},
	    {0,
	     1e-9,
	     true,
	     {"LINESTRING(0 0,200000005 200000003)"},
	     "LINESTRING(0 0,100000002 100000001,200000005 200000003)",
	     "LINESTRING(0 0,100000002 100000001,200000005 200000003)"},
	    {0,
	     -1,
	     true,
	     {"LINESTRING(100000000 99999999,100000000 100000005)"},
	     "LINESTRING(0 0,200000001 199999999)",
	     "LINESTRING(0 0,200000001 199999999)"},
	    /* Squaring this offset underflows. It must survive zero-tolerance removal. */
	    {1.25,
	     0,
	     true,
	     {"LINESTRING(-2 0,12 0,12 3,5 3,5 1e-200)"},
	     "LINESTRING(0 -1,10 -1)",
	     "LINESTRING(0 -1,5 1e-200,10 -1)"},
	    /* The shell must not inflate the hole's automatic tolerance. */
	    {-1,
	     -1,
	     true,
	     {"LINESTRING(5 1,5 2)"},
	     "POLYGON((-1 -1,1e16 -1,1e16 1e16,-1 1e16,-1 -1),(0 0,10 0,10 10,0 10,0 0))",
	     "POLYGON((-1 -1,5 1,1e16 -1,1e16 1e16,-1 1e16,-1 -1),(0 0,10 0,10 10,0 10,0 0))"},
	    /* Keep four ring points and choose the same survivor in both directions. */
	    {0, 0, true, {"LINESTRING(-1 2,3 2)"}, "POLYGON((0 0,2 0,2 2,0 2,0 0))", "POLYGON((0 0,2 0,2 2,0 0))"},
	    {0, 0, true, {"LINESTRING(-1 2,3 2)"}, "POLYGON((0 0,0 2,2 2,2 0,0 0))", "POLYGON((0 0,2 2,2 0,0 0))"},
	};
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
	{
		MockMaxEdgesCtx ctx;
		MockTopologyBackend backend;
		LWT_TOPOLOGY topo;
		cu_topo_init_mock(&backend, &ctx, &topo, cases[i].edges, cases[i].edges[1] ? 2 : 1);
		LWGEOM *in = lwgeom_from_text(cases[i].input);
		LWGEOM *out = lwt_TopoSnap(&topo, in, cases[i].snap, cases[i].removal, cases[i].recursive);
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		LWGEOM *expected = lwgeom_from_text(cases[i].expected);
		ASSERT_LWGEOM_EQUAL(out, expected);
		lwgeom_free(expected);
		lwgeom_free(out);
		lwgeom_free(in);
		me_ctx_free(&ctx);
	}
}

static void
test_lwt_TopoSnap_bounds(void)
{
	const char *const edges[] = {"LINESTRING(5 0,5 1)"};
	const char *const inputs[] = {"GEOMETRYCOLLECTION(POINT(100 100),LINESTRING Z(0 0 1,10 0 2))",
				      "GEOMETRYCOLLECTION(LINESTRING Z(0 0 1,10 0 2),POINT(100 100))"};
	MockMaxEdgesCtx ctx;
	MockTopologyBackend backend;
	LWT_TOPOLOGY topo;
	cu_topo_init_mock(&backend, &ctx, &topo, edges, 1);
	for (uint32_t i = 0; i < 2; ++i)
	{
		LWGEOM *in = lwgeom_from_text(inputs[i]);
		LWGEOM *out = lwt_TopoSnap(&topo, in, 0, -1, true);
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		const GBOX *bounds = lwgeom_get_bbox(out);
		CU_ASSERT_EQUAL(lwgeom_count_vertices(out), 4);
		CU_ASSERT_EQUAL(bounds->xmin, 0);
		CU_ASSERT_EQUAL(bounds->ymin, 0);
		CU_ASSERT_EQUAL(bounds->xmax, 100);
		CU_ASSERT_EQUAL(bounds->ymax, 100);
		lwgeom_free(out);
		lwgeom_free(in);
	}
	me_ctx_free(&ctx);
}

static void
test_lwt_TopoSnap_tree_and_interrupt(void)
{
	static const char *const edges[] = {"LINESTRING(0 0,5 0.5,10 0)", "LINESTRING(150 0,155 0.5,160 0)"};
	MockMaxEdgesCtx ctx;
	MockTopologyBackend backend;
	LWT_TOPOLOGY topo;
	LWGEOM *out[2];

	cu_topo_init_mock(&backend, &ctx, &topo, edges, 2);
	for (uint32_t n = 17; n <= 18; ++n)
	{
		POINTARRAY *pa = ptarray_construct(0, 0, n);
		for (uint32_t i = 0; i < n; ++i)
		{
			POINT4D p = {i * 10.0, 0, 0, 0};
			ptarray_set_point4d(pa, i, &p);
		}
		LWGEOM *in = lwline_as_lwgeom(lwline_construct(SRID_UNKNOWN, NULL, pa));
		out[n - 17] = lwt_TopoSnap(&topo, in, 1, -1, true);
		CU_ASSERT_PTR_NOT_NULL_FATAL(out[n - 17]);
		CU_ASSERT_EQUAL(lwgeom_as_lwline(out[n - 17])->points->npoints, n + 2);
		lwgeom_free(in);
	}
	for (uint32_t i = 0; i < 19; ++i)
	{
		const POINT2D *a = getPoint2d_cp(lwgeom_as_lwline(out[0])->points, i);
		const POINT2D *b = getPoint2d_cp(lwgeom_as_lwline(out[1])->points, i);
		CU_ASSERT_EQUAL(a->x, b->x);
		CU_ASSERT_EQUAL(a->y, b->y);
	}
	lwgeom_free(out[0]);
	lwgeom_free(out[1]);
	LWGEOM *in = lwgeom_from_text("LINESTRING(0 0,10 0)");
	lwgeom_request_interrupt();
	out[0] = lwt_TopoSnap(&topo, in, 1, -1, true);
	lwgeom_cancel_interrupt();
	CU_ASSERT_PTR_NULL(out[0]);
	lwgeom_free(in);
	me_ctx_free(&ctx);
}

typedef struct {
	int fail_closest_edge;
	int fail_check_rem_edge;
	int fail_get_edge_by_node;
	int fail_get_face_by_id;
	int fail_insert_edges;
	int fail_update_edges_call;
	int update_edges_calls;
	int fail_delete_edges;
	int return_one_pt_edge;
	int return_null_geom_pair;
} ErrorPathMockCtx;

static const char *
ep_lastErrorMessage(const LWT_BE_DATA *be)
{
	(void)be;
	return "mock error path";
}

static LWT_ISO_NODE *
ep_getNodeWithinDistance2D(const LWT_BE_TOPOLOGY *t,
			   const LWPOINT *pt,
			   double dist,
			   uint64_t *numelems,
			   int fields,
			   int64_t limit)
{
	(void)t;
	(void)pt;
	(void)dist;
	(void)fields;
	(void)limit;
	*numelems = 0;
	return NULL;
}

static LWT_ISO_NODE *
ep_getNodeById(const LWT_BE_TOPOLOGY *t, const LWT_ELEMID *ids, uint64_t *numelems, int fields)
{
	LWT_ISO_NODE *node;
	(void)t;
	(void)fields;
	node = lwalloc(sizeof(*node));
	node->node_id = ids[0];
	node->containing_face = 0;
	node->geom = NULL;
	*numelems = 1;
	return node;
}

static LWT_ISO_EDGE *
ep_getClosestEdge(const LWT_BE_TOPOLOGY *t, const LWPOINT *pt, uint64_t *numelems, int fields)
{
	const ErrorPathMockCtx *ctx = (const ErrorPathMockCtx *)t;
	(void)pt;
	(void)fields;
	if (ctx->fail_closest_edge)
	{
		*numelems = UINT64_MAX;
		return NULL;
	}
	*numelems = 0;
	return NULL;
}

static LWT_ISO_EDGE *
ep_getEdgeById(const LWT_BE_TOPOLOGY *t, const LWT_ELEMID *ids, uint64_t *numelems, int fields)
{
	const ErrorPathMockCtx *ctx = (const ErrorPathMockCtx *)t;
	LWT_ISO_EDGE *edge;
	(void)fields;
	edge = lwalloc(sizeof(*edge));
	memset(edge, 0, sizeof(*edge));
	edge->edge_id = ids[0];
	edge->start_node = 1;
	edge->end_node = 2;
	edge->face_left = 1;
	edge->face_right = 2;
	edge->next_left = -ids[0];
	edge->next_right = ids[0];
	if (ctx->return_one_pt_edge)
	{
		POINTARRAY *pa = ptarray_construct(0, 0, 1);
		POINT4D p = {0, 0, 0, 0};
		ptarray_set_point4d(pa, 0, &p);
		edge->geom = lwline_construct(SRID_UNKNOWN, NULL, pa);
	}
	else
	{
		edge->geom = (LWLINE *)lwgeom_from_text("LINESTRING(0 0, 4 0, 4 2, 0 2, 0 -2)");
	}
	*numelems = 1;
	return edge;
}

static int
ep_checkTopoGeomRemEdge(const LWT_BE_TOPOLOGY *t, LWT_ELEMID edge, LWT_ELEMID left, LWT_ELEMID right)
{
	const ErrorPathMockCtx *ctx = (const ErrorPathMockCtx *)t;
	(void)edge;
	(void)left;
	(void)right;
	return ctx->fail_check_rem_edge ? 0 : 1;
}

static LWT_ISO_EDGE *
ep_getEdgeByNode(const LWT_BE_TOPOLOGY *t, const LWT_ELEMID *ids, uint64_t *numelems, int fields)
{
	const ErrorPathMockCtx *ctx = (const ErrorPathMockCtx *)t;
	(void)ids;
	(void)fields;
	if (ctx->fail_get_edge_by_node)
	{
		*numelems = UINT64_MAX;
		return NULL;
	}
	*numelems = 0;
	return NULL;
}

static LWT_ISO_FACE *
ep_getFaceById(const LWT_BE_TOPOLOGY *t, const LWT_ELEMID *ids, uint64_t *numelems, int fields)
{
	const ErrorPathMockCtx *ctx = (const ErrorPathMockCtx *)t;
	(void)ids;
	(void)fields;
	if (ctx->fail_get_face_by_id)
	{
		*numelems = UINT64_MAX;
		return NULL;
	}
	*numelems = 0;
	return NULL;
}

static int
ep_insertNodes(const LWT_BE_TOPOLOGY *t, LWT_ISO_NODE *nodes, uint64_t numelems)
{
	(void)t;
	for (uint64_t i = 0; i < numelems; i++)
		nodes[i].node_id = (LWT_ELEMID)(i + 10);
	return (int)numelems;
}

static LWT_ELEMID
ep_getNextEdgeId(const LWT_BE_TOPOLOGY *t)
{
	static LWT_ELEMID next_id = 10;
	(void)t;
	return next_id++;
}

static int
ep_insertEdges(const LWT_BE_TOPOLOGY *t, LWT_ISO_EDGE *edges, uint64_t numelems)
{
	const ErrorPathMockCtx *ctx = (const ErrorPathMockCtx *)t;
	(void)edges;
	return ctx->fail_insert_edges ? -1 : (int)numelems;
}

static int
ep_updateEdges(const LWT_BE_TOPOLOGY *t,
	       const LWT_ISO_EDGE *sel,
	       int sel_fields,
	       const LWT_ISO_EDGE *upd,
	       int upd_fields,
	       const LWT_ISO_EDGE *exc,
	       int exc_fields)
{
	ErrorPathMockCtx *ctx = (ErrorPathMockCtx *)t;
	(void)sel;
	(void)sel_fields;
	(void)upd;
	(void)upd_fields;
	(void)exc;
	(void)exc_fields;
	ctx->update_edges_calls++;
	if (ctx->fail_update_edges_call && ctx->update_edges_calls == ctx->fail_update_edges_call)
		return -1;
	return 0;
}

static int
ep_deleteEdges(const LWT_BE_TOPOLOGY *t, const LWT_ISO_EDGE *sel, int fields)
{
	const ErrorPathMockCtx *ctx = (const ErrorPathMockCtx *)t;
	(void)sel;
	(void)fields;
	return ctx->fail_delete_edges ? -1 : 1;
}

static LWT_ISO_EDGE *
ep_getEdgeWithinDistance2D(const LWT_BE_TOPOLOGY *t,
			   const LWPOINT *pt,
			   double dist,
			   uint64_t *numelems,
			   int fields,
			   int64_t limit)
{
	const ErrorPathMockCtx *ctx = (const ErrorPathMockCtx *)t;
	(void)pt;
	(void)dist;
	(void)fields;
	(void)limit;
	if (ctx->return_null_geom_pair)
	{
		LWT_ISO_EDGE *res = lwalloc(sizeof(*res) * 2);
		memset(res, 0, sizeof(*res) * 2);
		res[0].edge_id = 1;
		res[0].geom = NULL;
		res[1].edge_id = 2;
		res[1].face_left = 0;
		res[1].face_right = 5;
		res[1].geom = (LWLINE *)lwgeom_from_text("LINESTRING(0 0, 1 0)");
		*numelems = 2;
		return res;
	}
	*numelems = 0;
	return NULL;
}

static void
test_lwt_error_path_cleanup(void)
{
	ErrorPathMockCtx ctx;
	LWT_BE_CALLBACKS cb;
	LWT_BE_IFACE iface;
	LWT_TOPOLOGY topo;
	LWPOINT *pt;
	LWLINE *line;
	LWT_ISO_EDGE bad_edge;
	POINTARRAY *pa;
	POINT4D p;

	memset(&cb, 0, sizeof(cb));
	cb.lastErrorMessage = ep_lastErrorMessage;
	cb.getNodeWithinDistance2D = ep_getNodeWithinDistance2D;
	cb.getNodeById = ep_getNodeById;
	cb.getClosestEdge = ep_getClosestEdge;
	cb.getEdgeById = ep_getEdgeById;
	cb.checkTopoGeomRemEdge = ep_checkTopoGeomRemEdge;
	cb.getEdgeByNode = ep_getEdgeByNode;
	cb.getFaceById = ep_getFaceById;
	cb.insertNodes = ep_insertNodes;
	cb.getNextEdgeId = ep_getNextEdgeId;
	cb.insertEdges = ep_insertEdges;
	cb.updateEdges = ep_updateEdges;
	cb.deleteEdges = ep_deleteEdges;
	cb.getEdgeWithinDistance2D = ep_getEdgeWithinDistance2D;
	iface = (LWT_BE_IFACE){.cb = &cb};
	topo = (LWT_TOPOLOGY){.be_iface = &iface, .be_topo = (LWT_BE_TOPOLOGY *)&ctx, .srid = SRID_UNKNOWN};

	/* 1. lwt_MoveIsoNode when lwt_GetFaceContainingPoint fails */
	memset(&ctx, 0, sizeof(ctx));
	ctx.fail_closest_edge = 1;
	pt = (LWPOINT *)lwgeom_from_text("POINT(0 0)");
	cu_error_msg_reset();
	CU_ASSERT_EQUAL(lwt_MoveIsoNode(&topo, 1, pt), -1);
	CU_ASSERT_PTR_NOT_NULL(strstr(cu_error_msg, "Backend error: mock error path"));
	lwpoint_free(pt);

	/* 2. lwt_RemEdgeModFace error paths */
	memset(&ctx, 0, sizeof(ctx));
	ctx.fail_check_rem_edge = 1;
	cu_error_msg_reset();
	CU_ASSERT_EQUAL(lwt_RemEdgeModFace(&topo, 1), -1);
	CU_ASSERT_PTR_NOT_NULL(strstr(cu_error_msg, "mock error path"));

	memset(&ctx, 0, sizeof(ctx));
	ctx.fail_get_edge_by_node = 1;
	cu_error_msg_reset();
	CU_ASSERT_EQUAL(lwt_RemEdgeModFace(&topo, 1), -1);
	CU_ASSERT_PTR_NOT_NULL(strstr(cu_error_msg, "mock error path"));

	memset(&ctx, 0, sizeof(ctx));
	ctx.fail_get_face_by_id = 1;
	cu_error_msg_reset();
	CU_ASSERT_EQUAL(lwt_RemEdgeModFace(&topo, 1), -1);
	CU_ASSERT_PTR_NOT_NULL(strstr(cu_error_msg, "mock error path"));

	/* 3. lwt_NewEdgesSplit error paths */
	memset(&ctx, 0, sizeof(ctx));
	ctx.fail_insert_edges = 1;
	pt = (LWPOINT *)lwgeom_from_text("POINT(2 0)");
	cu_error_msg_reset();
	CU_ASSERT_EQUAL(lwt_NewEdgesSplit(&topo, 1, pt, 1), -1);
	CU_ASSERT_PTR_NOT_NULL(strstr(cu_error_msg, "Backend error: mock error path"));

	memset(&ctx, 0, sizeof(ctx));
	ctx.fail_delete_edges = 1;
	cu_error_msg_reset();
	CU_ASSERT_EQUAL(lwt_NewEdgesSplit(&topo, 1, pt, 1), -1);
	CU_ASSERT_PTR_NOT_NULL(strstr(cu_error_msg, "Backend error: mock error path"));

	memset(&ctx, 0, sizeof(ctx));
	ctx.fail_update_edges_call = 4;
	cu_error_msg_reset();
	CU_ASSERT_EQUAL(lwt_NewEdgesSplit(&topo, 1, pt, 1), -1);
	CU_ASSERT_EQUAL(ctx.update_edges_calls, 4);
	CU_ASSERT_PTR_NOT_NULL(strstr(cu_error_msg, "Backend error: mock error path"));
	lwpoint_free(pt);

	/* 4. lwt_ModEdgeSplit hitting former endpoint node check */
	memset(&ctx, 0, sizeof(ctx));
	pt = (LWPOINT *)lwgeom_from_text("POINT(4 1)");
	cu_error_msg_reset();
	CU_ASSERT_EQUAL(lwt_ModEdgeSplit(&topo, 1, pt, 1), -1);
	CU_ASSERT_STRING_EQUAL(
	    cu_error_msg,
	    "_lwt_ModEdgeSplitApply: SQL/MM Spatial exception - split edge crosses its former endpoint node");
	lwpoint_free(pt);

	/* 5. lwt_ChangeEdgeGeom reading edge_id on a <2-vertex edge */
	memset(&ctx, 0, sizeof(ctx));
	ctx.return_one_pt_edge = 1;
	line = (LWLINE *)lwgeom_from_text("LINESTRING(0 0, 1 0)");
	cu_error_msg_reset();
	CU_ASSERT_EQUAL(lwt_ChangeEdgeGeom(&topo, 42, line), -1);
	CU_ASSERT_STRING_EQUAL(cu_error_msg,
			       "_lwt_ChangeEdgeGeom_internal: Corrupted topology: edge 42 has less than 2 vertices");
	lwline_free(line);

	/* 6. lwt_GetFaceByPoint skipping an edge with NULL geometry */
	memset(&ctx, 0, sizeof(ctx));
	ctx.return_null_geom_pair = 1;
	pt = (LWPOINT *)lwgeom_from_text("POINT(0.5 0)");
	cu_error_msg_reset();
	CU_ASSERT_EQUAL(lwt_GetFaceByPoint(&topo, pt, 0.1), 5);
	lwpoint_free(pt);

	/* 7. lwt_edgeEnd_fromEdge on degenerate and non-finite edges */
	memset(&bad_edge, 0, sizeof(bad_edge));
	bad_edge.edge_id = 7;
	bad_edge.geom = (LWLINE *)lwgeom_from_text("LINESTRING(0 0, 0 0)");
	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(lwt_edgeEnd_fromEdge(&bad_edge, 1));
	CU_ASSERT_PTR_NOT_NULL(strstr(cu_error_msg, "No distinct vertices found in edge 7"));
	lwline_free(bad_edge.geom);

	pa = ptarray_construct(0, 0, 2);
	p = (POINT4D){0, 0, 0, 0};
	ptarray_set_point4d(pa, 0, &p);
	p = (POINT4D){INFINITY, 0, 0, 0};
	ptarray_set_point4d(pa, 1, &p);
	bad_edge.geom = lwline_construct(SRID_UNKNOWN, NULL, pa);
	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(lwt_edgeEnd_fromEdge(&bad_edge, 1));
	CU_ASSERT_PTR_NOT_NULL(strstr(cu_error_msg, "error computing azimuth of endpoint"));
	lwline_free(bad_edge.geom);

	/* 8. lwt_nodeEdges_loadFromDB on backend error */
	memset(&ctx, 0, sizeof(ctx));
	ctx.fail_get_edge_by_node = 1;
	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(lwt_nodeEdges_loadFromDB(&topo, 1, LWT_COL_EDGE_EDGE_ID));
	CU_ASSERT_PTR_NOT_NULL(strstr(cu_error_msg, "Backend error: mock error path"));

	/* 9. lwt_edgeEndStar_addEdge when outgoing succeeds and incoming fails */
	{
		LWT_EDGEEND_STAR *star = lwt_edgeEndStar_init(1);
		memset(&bad_edge, 0, sizeof(bad_edge));
		bad_edge.edge_id = 7;
		bad_edge.start_node = 1;
		bad_edge.end_node = 1;
		pa = ptarray_construct(0, 0, 3);
		p = (POINT4D){0, 0, 0, 0};
		ptarray_set_point4d(pa, 0, &p);
		p = (POINT4D){1, 0, 0, 0};
		ptarray_set_point4d(pa, 1, &p);
		p = (POINT4D){INFINITY, 0, 0, 0};
		ptarray_set_point4d(pa, 2, &p);
		bad_edge.geom = lwline_construct(SRID_UNKNOWN, NULL, pa);
		cu_error_msg_reset();
		lwt_edgeEndStar_addEdge(star, &bad_edge);
		CU_ASSERT_PTR_NOT_NULL(strstr(cu_error_msg, "Could not construct outgoing incoming for edge 7"));
		lwt_edgeEndStar_release(star);
		lwline_free(bad_edge.geom);
	}

	cu_error_msg_reset();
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
	PG_ADD_TEST(suite, test_lwt_AddEdge_endpoints_in_different_faces);
	PG_ADD_TEST(suite, test_lwt_AddFaceSplit_ring_index);
	PG_ADD_TEST(suite, test_lwt_NodedEndpoints_hash_cache);
	PG_ADD_TEST(suite, test_lwt_AddLine_many_parallel_edges);
	PG_ADD_TEST(suite, test_lwt_GetNodeAndEdgeByPoint_fields_and_limit);
	PG_ADD_TEST(suite, test_lwt_AddFaceSplit_preserves_mbr_box_contract);
	PG_ADD_TEST(suite, test_lwt_Polygonize_robust_winding);
	PG_ADD_TEST(suite, test_lwt_Polygonize_coalesced_updates);
	PG_ADD_TEST(suite, test_lwt_GetFaceContainingPoint_robust);
	PG_ADD_TEST(suite, test_lwt_GetFaceEdges);
	PG_ADD_TEST(suite, test_lwt_Cosnap_released_split_callback);
	PG_ADD_TEST(suite, test_lwt_Cosnap_refused_reuse);
	PG_ADD_TEST(suite, test_lwt_Cosnap_new_halves);
	PG_ADD_TEST(suite, test_lwt_AddPoint_cosnap);
	PG_ADD_TEST(suite, test_lwt_SnapCrossingEdges_zero_new_edges_changed);
	PG_ADD_TEST(suite, test_lwt_AddLine_short_reverse);
	PG_ADD_TEST(suite, test_lwt_AddPoint_nearest_tie_and_boundary);
	PG_ADD_TEST(suite, test_lwt_AddFaceSplit_dangling_ring_dedup);
	PG_ADD_TEST(suite, test_lwt_AddEdge_preinsert_split_and_cw_island);
	PG_ADD_TEST(suite, test_lwt_AddLine_3d_split_preserves_edge_z);
	PG_ADD_TEST(suite, test_lwt_sqlmm_precision_endpoint_snap);
	PG_ADD_TEST(suite, test_lwt_GetByPoint_topology_precision);
	PG_ADD_TEST(suite, test_lwt_TopoSnap);
	PG_ADD_TEST(suite, test_lwt_TopoSnap_bounds);
	PG_ADD_TEST(suite, test_lwt_TopoSnap_tree_and_interrupt);
	PG_ADD_TEST(suite, test_lwt_error_path_cleanup);
}


-- ST_ConcaveHull --
WITH hull AS (
	SELECT ST_Buffer(ST_MakePoint(0,0),1) AS geom
)
SELECT 'concavehull01-poly' as test,
	abs(ST_Area(geom) - ST_Area(ST_ConcaveHull(geom, 1.0))) < 0.01 AS area_convex
FROM hull;

WITH hull AS (
	SELECT ST_Difference(
		ST_Buffer(ST_MakePoint(0,0),10),
		ST_Translate(ST_Buffer(ST_MakePoint(0,0),10), 5, 0)) AS geom
)
SELECT 'concavehull02-poly' as test,
	ST_Area(ST_ConcaveHull(geom, 0.5)) > 0.0 AS area_non_zero,
	ST_GeometryType(ST_ConcaveHull(geom, 0.5)) AS type,
	ST_Area(ST_ConcaveHull(geom, 0.5, true)) > 0.0 AS nohole_area_non_zero
FROM hull;

-- ST_ConcaveHull --
WITH hull AS (
	SELECT ST_Buffer(ST_MakePoint(0,0),1) AS geom
)
SELECT 'concavehull01-points' as test,
	abs(ST_Area(geom) - ST_Area(ST_ConcaveHull(ST_Points(geom), 1.0))) < 0.01 AS area_convex
FROM hull;

WITH hull AS (
	SELECT ST_Difference(
		ST_Buffer(ST_MakePoint(0,0),10),
		ST_Translate(ST_Buffer(ST_MakePoint(0,0),10), 5, 0)) AS geom
)
SELECT 'concavehull02-points' as test,
	ST_Area(ST_ConcaveHull(ST_Points(geom), 0.5)) > 0.0 AS area_non_zero,
	ST_GeometryType(ST_ConcaveHull(ST_Points(geom), 0.5)) AS type,
	ST_Area(ST_ConcaveHull(ST_Points(geom), 0.5, true)) > 0.0 AS nohole_area_non_zero
FROM hull;

-- #6098: Polygon-only collections from ST_Collect still use polygonal concave hull.
WITH p AS (
	SELECT ST_MakeEnvelope(0, 0, 10, 1) AS a,
	       ST_MakeEnvelope(4, 2, 5, 3) AS b,
	       ST_MakeEnvelope(2, 0.5, 6, 2.5) AS ovl
), h AS (
	SELECT a, b, ovl,
	       ST_ConcaveHull(ST_Collect(a, b), 0.8) AS disj_hull,
	       ST_ConcaveHull(ST_Collect(a, ovl), 0.8) AS ovl_hull,
	       ST_ConcaveHull(ST_Collect(ARRAY[a, b, 'POINT(5 1.5)'::geometry]), 0.8) AS mixed_hull
	FROM p
)
SELECT 'concavehull03-collect-poly',
	ST_Covers(disj_hull, a),
	ST_Covers(disj_hull, b),
	ST_Covers(ovl_hull, a),
	ST_Covers(ovl_hull, ovl),
	ST_Covers(mixed_hull, a)
FROM h;

-- #6098: Holes created by unioning collected polygons must be removed when allow_holes=false,
-- ratio=1 must return the convex hull, and TIN/PolyhedralSurface inputs must not be normalized via XY union.
SELECT 'concavehull04-collect-hole',
	ST_Area(ST_ConcaveHull(ST_Collect(
		'MULTIPOLYGON(((0 0,4 0,4 1,1 1,1 3,4 3,4 4,0 4,0 0)))'::geometry,
		ST_MakeEnvelope(3, 1, 4, 3)), 0.8, false)),
	ST_NumInteriorRings(ST_ConcaveHull(ST_Collect(
		'MULTIPOLYGON(((0 0,4 0,4 1,1 1,1 3,4 3,4 4,0 4,0 0)))'::geometry,
		ST_MakeEnvelope(3, 1, 4, 3)), 0.8, false)),
	ST_Area(ST_ConcaveHull(
		'TIN Z (((0 0 0,2 0 0,2 0 1,0 0 0)),((2 0 0,2 3 0,2 0 1,2 0 0)))'::geometry, 0.8));

WITH t(g) AS (VALUES (
	'GEOMETRYCOLLECTION(POLYGON((0 1,1 1,0 0,0 1)),POLYGON((2 2,5 2,2 1,2 2)))'::geometry
))
SELECT 'concavehull05-collect-convex',
	ST_Area(ST_ConcaveHull(g, 1, false)),
	ST_Area(ST_ConcaveHull(g, 1, true)),
	ST_Area(ST_ConvexHull(g))
FROM t;

-- ST_SimplifyPolygonHull
SELECT 'simplifypolygonhull-1' AS test,
	ST_AsText(ST_SimplifyPolygonHull('POLYGON((0 0, 0 1, 1 1, 1 0, 0 0))'::geometry, 0.5),1);

SELECT 'simplifypolygonhull-2' AS test,
	ST_AsText(ST_SimplifyPolygonHull(
		'POLYGON((0 0, 0 1, 0.5 0.1, 1 1, 1 0, 0 0))'::geometry,
		0.5),1);

SELECT 'simplifypolygonhull-3' AS test,
	ST_AsText(ST_SimplifyPolygonHull(
		'POLYGON((0 0, 0 1, 0.5 0.1, 0.5 0.1, 1 1, 1 0, 0 0))'::geometry,
		0.85),1);

-- ST_TriangulatePolygon --
select 'triangulatepolygon-1' AS text,
	ST_AsText(ST_Normalize(ST_TriangulatePolygon('POLYGON((0 0, 0 1, 1 1, 1 0, 0 0))')), 1);

select 'triangulatepolygon-2' AS text,
	ST_AsText(ST_Normalize(ST_TriangulatePolygon('MULTIPOLYGON(((0 0, 0 1, 1 1, 1 0, 0 0)))')), 1);

select 'triangulatepolygon-3' AS text,
	ST_AsText(ST_Normalize(ST_TriangulatePolygon('LINESTRING(0 0, 0 1, 1 1, 1 0, 0 0)')), 1);

select 'triangulatepolygon-4' AS text,
	ST_AsText(ST_Normalize(ST_TriangulatePolygon('POINT(1 0)')), 1);

select 'triangulatepolygon-5' AS text,
	ST_AsText(ST_Normalize(ST_TriangulatePolygon(
		'GEOMETRYCOLLECTION(POLYGON((0 0,0 1,1 1,0 0)),POLYGON((1 1,1 0,0 0,1 1)), POINT(1 1))'
		)), 1);

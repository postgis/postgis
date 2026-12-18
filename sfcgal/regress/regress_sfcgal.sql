---
--- Regression tests for PostGIS SFCGAL backend
---

-- We only care about testing PostGIS prototype here
-- Behaviour is already handled by SFCGAL own tests

SELECT 'postgis_sfcgal_version', count(*) FROM (SELECT postgis_sfcgal_version()) AS f;
SELECT 'postgis_sfcgal_noop', ST_NPoints(postgis_sfcgal_noop(ST_Buffer('POINT(0 0)', 5)));
SELECT 'CG_Tesselate', ST_AsText(CG_Tesselate('GEOMETRYCOLLECTION(POINT(4 4),POLYGON((0 0,1 0,1 1,0 1,0 0)))'));
SELECT 'CG_3DArea', CG_3DArea('POLYGON((0 0 0,1 0 0,1 1 0,0 1 0,0 0 0))');
SELECT 'CG_IsValid.2d_polygon', CG_IsValid('POLYGON((0 0,1 0,1 1,0 0))');
SELECT 'CG_IsValid.invalid_polygon', CG_IsValid('POLYGON((0 0,2 2,2 0,0 2,0 0))');
SELECT 'CG_IsValid.3d_vertical_line', CG_IsValid('LINESTRING Z (0 0 0,0 0 1)');
SELECT 'CG_IsValid.polyhedralsurface', CG_IsValid('POLYHEDRALSURFACE Z (((0 0 0,0 0 1,0 1 0,0 0 0)),((0 0 0,0 1 0,1 0 0,0 0 0)),((0 0 0,1 0 0,0 0 1,0 0 0)),((1 0 0,0 1 0,0 0 1,1 0 0)))');
SELECT 'CG_IsValid.solid', CG_IsValid(CG_MakeSolid('POLYHEDRALSURFACE Z (((0 0 0,0 0 1,0 1 0,0 0 0)),((0 0 0,0 1 0,1 0 0,0 0 0)),((0 0 0,1 0 0,0 0 1,0 0 0)),((1 0 0,0 1 0,0 0 1,1 0 0)))'));
-- #428. The solid flag must reach SFCGAL even for an open shell.
WITH data(geom) AS (
  VALUES ('POLYHEDRALSURFACE Z (
    ((0 0 0,0 0 1,0 1 0,0 0 0)),
    ((0 0 0,0 1 0,1 0 0,0 0 0)),
    ((0 0 0,1 0 0,0 0 1,0 0 0))
  )'::geometry)
)
SELECT 'CG_IsValid.open_shell', CG_IsValid(geom), CG_IsSolid(CG_MakeSolid(geom)),
       CG_IsValid(CG_MakeSolid(geom)), (CG_IsValidDetail(CG_MakeSolid(geom))).valid
FROM data;
SELECT 'CG_IsValidDetail.valid_polygon', valid, reason IS NULL, location IS NULL FROM CG_IsValidDetail('POLYGON((0 0,1 0,1 1,0 0))');
SELECT 'CG_IsValidDetail.invalid_polygon', valid, reason IS NOT NULL, location IS NULL FROM CG_IsValidDetail('POLYGON((0 0,2 2,2 0,0 2,0 0))');
SELECT 'CG_Extrude_point', ST_AsText(CG_Extrude('POINT(0 0)', 1, 0, 0));
SELECT 'CG_Extrude_line', ST_AsText(CG_Extrude(CG_Extrude('POINT(0 0)', 1, 0, 0), 0, 1, 0));
-- In the first SFCGAL versions, the extruded face was wrongly oriented
-- we change the extrusion result to match the original
SELECT 'CG_Extrude_surface',
CASE WHEN postgis_sfcgal_version() = '1.0'
THEN
    ST_AsText(CG_Extrude(CG_Extrude(CG_Extrude('POINT(0 0)', 1, 0, 0), 0, 1, 0), 0, 0, 1))
ELSE
    regexp_replace(
    regexp_replace(
    ST_AsText(CG_Extrude(CG_Extrude(CG_Extrude('POINT(0 0)', 1, 0, 0), 0, 1, 0), 0, 0, 1)) ,
    E'\\(\\(0 1 0,1 1 0,1 0 0,0 1 0\\)\\)', '((1 1 0,1 0 0,0 1 0,1 1 0))'),
    E'\\(\\(0 1 0,1 0 0,0 0 0,0 1 0\\)\\)', '((1 0 0,0 0 0,0 1 0,1 0 0))')
END;

-- Ticket #6031: an empty member must retain the extruded collection's Z dimension.
WITH extrusion AS (
    SELECT CG_Extrude(
        ST_GeomFromText('MULTIPOLYGON (((9 9, 9 1, 1 1, 2 4, 7 7, 9 9)), EMPTY)', 4326),
        20.1, 20.1, 20.1
    ) AS geom
)
SELECT 'CG_Extrude #6031 mixed empty', ST_NDims(geom), ST_NumGeometries(geom),
    ST_IsEmpty(ST_GeometryN(geom, 1)), ST_IsEmpty(ST_GeometryN(geom, 2)),
    ST_NDims(ST_GeometryN(geom, 2)), ST_AsEWKT(ST_GeometryN(geom, 2))
FROM extrusion;
WITH extrusion AS (
    SELECT CG_Extrude(
        ST_GeomFromText('MULTIPOLYGON (((9 9, 9 1, 1 1, 2 4, 7 7, 9 9)))', 4326),
        20.1, 20.1, 20.1
    ) AS geom
)
SELECT 'CG_Extrude #6031 nonempty', ST_NDims(geom), ST_NumGeometries(geom),
    ST_IsEmpty(geom), Box3D(geom)
FROM extrusion;
SELECT 'CG_Extrude #6031 all empty',
    ST_AsEWKT(CG_Extrude(ST_GeomFromText('MULTIPOLYGON EMPTY', 4326), 20.1, 20.1, 20.1));

WITH extrusion AS (
    SELECT CG_Extrude(
        'MULTIPOLYGON (EMPTY, ((9 9, 9 1, 1 1, 2 4, 7 7, 9 9)))'::geometry, 0, 0, 1
    ) AS geom
)
SELECT 'CG_Extrude #6031 empty first', ST_NDims(geom), ST_NumGeometries(geom),
    ST_IsEmpty(ST_GeometryN(geom, 1)), ST_IsEmpty(ST_GeometryN(geom, 2))
FROM extrusion;

SET client_min_messages TO ERROR;
WITH extrusion AS (
    SELECT ST_Extrude(
        ST_GeomFromText('MULTIPOLYGON (((9 9, 9 1, 1 1, 2 4, 7 7, 9 9)), EMPTY)', 4326),
        20.1, 20.1, 20.1
    ) AS geom
)
SELECT 'ST_Extrude #6031 mixed empty', ST_NDims(geom), ST_NumGeometries(geom),
    ST_SRID(geom), ST_IsEmpty(ST_GeometryN(geom, 2))
FROM extrusion;
RESET client_min_messages;

SELECT 'CG_ForceLHR', ST_AsText(CG_ForceLHR('POLYGON((0 0,0 1,1 1,1 0,0 0))'));
SELECT 'CG_MinkowskiSum', ST_AsText(CG_MinkowskiSum('LINESTRING(0 0,4 0)','POLYGON((0 0,1 0,1 1,0 1,0 0))'));
SELECT 'CG_ConstrainedDelaunayTriangles', ST_AsText(CG_ConstrainedDelaunayTriangles('GEOMETRYCOLLECTION(POINT(0 0), POLYGON((2 2, 2 -2, 4 0, 2 2)))'));
SELECT 'CG_3DConvexHull', CG_3DArea(CG_3DConvexHull('MULTIPOINTZ(0 0 5, 1 5 3, 5 7 6, 9 5 3 , 5 7 5, 6 3 5)'))::numeric(10,4);
-- Result of CG_3DUnion is not deterministic and cannot be checked by
-- simple string comparison
SELECT 'CG_3DUnion', ABS(CG_Volume(CG_3DUnion(g1, g2)) - 40) < 1e-12 FROM (
    SELECT CG_Extrude(ST_GeomFromText('POLYGON((-2 -2 -1, 2 -2 -1, 2 2 -1, -2 2 -1, -2 -2 -1))'), 0, 0, 2) AS g1,
    CG_Extrude(ST_GeomFromText('POLYGON((-1 -1 -2, 1 -1 -2, 1 1 -2, -1 1 -2, -1 -1 -2))'), 0, 0, 4) AS g2
) AS f;
SELECT 'CG_3DUnion (aggregate)', ABS(CG_Volume(CG_3DUnion(g))) - 40 < 1e-12 FROM (
    SELECT CG_Extrude(ST_GeomFromText('POLYGON((-2 -2 -1, 2 -2 -1, 2 2 -1, -2 2 -1, -2 -2 -1))'), 0, 0, 2) AS g
    UNION
    SELECT CG_Extrude(ST_GeomFromText('POLYGON((-1 -1 -2, 1 -1 -2, 1 1 -2, -1 1 -2, -1 -1 -2))'), 0, 0, 4) AS g
) AS f;

SELECT 'CG_Tesselate', ST_AsText(CG_Tesselate('GEOMETRYCOLLECTION(POINT(4 4),POLYGON((0 0,1 0,1 1,0 1,0 0)))'));
SELECT 'CG_3DArea', CG_3DArea('POLYGON((0 0 0,1 0 0,1 1 0,0 1 0,0 0 0))');
SELECT 'CG_Extrude_point', ST_AsText(CG_Extrude('POINT(0 0)', 1, 0, 0));
SELECT 'CG_Extrude_line', ST_AsText(CG_Extrude(CG_Extrude('POINT(0 0)', 1, 0, 0), 0, 1, 0));
-- In the first SFCGAL versions, the extruded face was wrongly oriented
-- we change the extrusion result to match the original
SELECT 'CG_Extrude_surface',
CASE WHEN postgis_sfcgal_version() = '1.0'
THEN
    ST_AsText(CG_Extrude(CG_Extrude(CG_Extrude('POINT(0 0)', 1, 0, 0), 0, 1, 0), 0, 0, 1))
ELSE
    regexp_replace(
    regexp_replace(
    ST_AsText(CG_Extrude(CG_Extrude(CG_Extrude('POINT(0 0)', 1, 0, 0), 0, 1, 0), 0, 0, 1)) ,
    E'\\(\\(0 1 0,1 1 0,1 0 0,0 1 0\\)\\)', '((1 1 0,1 0 0,0 1 0,1 1 0))'),
    E'\\(\\(0 1 0,1 0 0,0 0 0,0 1 0\\)\\)', '((1 0 0,0 0 0,0 1 0,1 0 0))')
END;

SELECT 'CG_ForceLHR', ST_AsText(CG_ForceLHR('POLYGON((0 0,0 1,1 1,1 0,0 0))'));
SELECT 'CG_MinkowskiSum', ST_AsText(CG_MinkowskiSum('LINESTRING(0 0,4 0)','POLYGON((0 0,1 0,1 1,0 1,0 0))'));
SELECT 'CG_ConstrainedDelaunayTriangles', ST_AsText(CG_ConstrainedDelaunayTriangles('GEOMETRYCOLLECTION(POINT(0 0), POLYGON((2 2, 2 -2, 4 0, 2 2)))'));
SELECT 'CG_3DConvexHull', CG_3DArea(CG_3DConvexHull('MULTIPOINTZ(0 0 5, 1 5 3, 5 7 6, 9 5 3 , 5 7 5, 6 3 5)'))::numeric(10,4);
-- Result of CG_3DUnion is not deterministic and cannot be checked by
-- simple string comparison
SELECT 'CG_3DUnion', ABS(CG_Volume(CG_3DUnion(g1, g2)) - 40) < 1e-12 FROM (
    SELECT CG_Extrude(ST_GeomFromText('POLYGON((-2 -2 -1, 2 -2 -1, 2 2 -1, -2 2 -1, -2 -2 -1))'), 0, 0, 2) AS g1,
    CG_Extrude(ST_GeomFromText('POLYGON((-1 -1 -2, 1 -1 -2, 1 1 -2, -1 1 -2, -1 -1 -2))'), 0, 0, 4) AS g2
) AS f;
SELECT 'CG_3DUnion (aggregate)', ABS(CG_Volume(CG_3DUnion(g))) - 40 < 1e-12 FROM (
    SELECT CG_Extrude(ST_GeomFromText('POLYGON((-2 -2 -1, 2 -2 -1, 2 2 -1, -2 2 -1, -2 -2 -1))'), 0, 0, 2) AS g
    UNION
    SELECT CG_Extrude(ST_GeomFromText('POLYGON((-1 -1 -2, 1 -1 -2, 1 1 -2, -1 1 -2, -1 -1 -2))'), 0, 0, 4) AS g
) AS f;
SELECT 'CG_StraightSkeleton', ST_AsText(CG_StraightSkeleton('POLYGON((1 1,2 1,2 2,1 2,1 1))'));
-- #4323: both skeleton operations ignore an input Z dimension.
SELECT 'CG_StraightSkeletonDropsZ', ST_NDims(CG_StraightSkeleton('POLYGON Z((0 0 10,0 50 10,10 50 10,10 0 10,0 0 10))'));
SELECT 'CG_ApproximateMedialAxisDropsZ', ST_NDims(CG_ApproximateMedialAxis('POLYGON Z((0 0 10,0 50 10,10 50 10,10 0 10,0 0 10))'));
SELECT 'CG_StraightSkeletonUseMDistance',
CASE WHEN string_to_array(postgis_sfcgal_version(), '.')::int[] >= string_to_array('1.3.8', '.')::int[]
THEN
	ST_AsText(CG_StraightSkeleton('POLYGON((0 0,1 0,1 1,0 1,0 0))', true))
ELSE
	-- export result directly
	'MULTILINESTRING M ((0 0 0,0.5 0.5 0.5),(1 0 0,0.5 0.5 0.5),(1 1 0,0.5 0.5 0.5),(0 1 0,0.5 0.5 0.5))'
END;
SELECT 'CG_Distance', CG_Distance('LINESTRING(0.0 0.0,-1.0 -1.0)', 'LINESTRING(3.0 4.0,4.0 5.0)');
SELECT 'CG_3DDistance', CG_3DDistance('LINESTRING(-1.0 0.0 2.0,1.0 0.0 3.0)', 'TRIANGLE((-4.0 0.0 1.0,4.0 0.0 1.0,0.0 4.0 1.0,-4.0 0.0 1.0))');
SELECT 'CG_Area', CG_Area('Polygon ((0 0, 0 5, 5 5, 5 0, 0 0), (1 1, 2 1, 2 2, 1 2, 1 1), (3 3, 4 3, 4 4, 3 4, 3 3))');
SELECT 'CG_Intersects', CG_Intersects('LINESTRING(0 0, 5 5)', 'LINESTRING(5 0, 0 5)');
SELECT 'CG_3DIntersects', CG_3DIntersects('POINT(1.2 0.1 0)','POLYHEDRALSURFACE(((0 0 0,0.5 0.5 0,1 0 0,1 1 0,0 1 0,0 0 0)),((1 0 0,2 0 0,2 1 0,1 1 0,1 0 0),(1.2 0.2 0,1.2 0.8 0,1.8 0.8 0,1.8 0.2 0,1.2 0.2 0)))');
SELECT 'CG_Intersection', ST_AsText(CG_Intersection('LINESTRING(0 0, 5 5)', 'LINESTRING(5 0, 0 5)'));
SELECT 'CG_Difference', ST_AsText(CG_Difference('LINESTRING(0 0, 1 0)', 'LINESTRING(0.5 0, 0.7 0)'));
SELECT 'CG_Union', ST_AsText(CG_Union('POINT(.5 0)', 'LINESTRING(-1 0,1 0)'));
SELECT 'CG_Triangulate', ST_AsText(CG_Triangulate('POLYGON((0.0 0.0,1.0 0.0,1.0 1.0,0.0 1.0,0.0 0.0),(0.2 0.2,0.2 0.8,0.8 0.8,0.8 0.2,0.2 0.2))'));
-- Test https://trac.osgeo.org/postgis/ticket/5818
WITH solid AS (
    SELECT CG_MakeSolid(
        'POLYHEDRALSURFACE Z (((-1 1 -1,1 1 -1,1 -1 -1,-1 -1 -1,-1 1 -1)),
                              ((-1 1 1,-1 -1 1,1 -1 1,1 1 1,-1 1 1)),
                              ((-1 1 -1,-1 1 1,1 1 1,1 1 -1,-1 1 -1)),
                              ((1 1 -1,1 1 1,1 -1 1,1 -1 -1,1 1 -1)),
                              ((1 -1 -1,1 -1 1,-1 -1 1,-1 -1 -1,1 -1 -1)),
                              ((-1 -1 -1,-1 -1 1,-1 1 1,-1 1 -1,-1 -1 -1)))'
    ) geom
)
SELECT
    'CG_IsSolid',
    CG_IsSolid(geom)
FROM solid;
WITH geom AS (
    SELECT
        'TIN Z (((0 0 0,0 0 1,0 1 0,0 0 0)),
                ((0 0 0,0 1 0,1 0 0,0 0 0)),
                ((0 0 0,1 0 0,0 0 1,0 0 0)),
                ((1 0 0,0 1 0,0 0 1,1 0 0)))'::geometry AS tin_z,
        'TIN (((0 0,0 1,1 0,0 0)))'::geometry AS tin
)
SELECT
    'CG_MakeSolid TIN ST_Dimension',
    ST_Dimension(tin_z),
    ST_Dimension(CG_MakeSolid(tin_z)),
    ST_Dimension(CG_MakeSolid(tin))
FROM geom;

SELECT 'triangulate_alias_match', label,
  ST_AsEWKT(CG_Triangulate(g)) = ST_AsEWKT(CG_ConstrainedDelaunayTriangles(g)),
  ST_SRID(CG_Triangulate(g)) = ST_SRID(g),
  ST_SRID(CG_ConstrainedDelaunayTriangles(g)) = ST_SRID(g)
FROM (VALUES
  ('empty', 'SRID=3857;POLYGON EMPTY'::geometry),
  ('2d', 'SRID=3857;POLYGON((0 0, 2 0, 2 2, 0 2, 0 0))'::geometry),
  ('3d', 'SRID=3857;POLYGON Z ((0 0 1, 2 0 2, 2 2 3, 0 2 4, 0 0 1))'::geometry)
) AS v(label, g)
ORDER BY label;

SELECT 1, ST_AsText(
    ST_RemoveHoles(
    ST_GeomFromText('POLYGON((0 0, 10 0, 10 10, 0 10, 0 0), (1 1, 2 1, 2 2, 1 2, 1 1), (4 4, 8 4, 8 8, 4 8, 4 4))'),
    2.0::float8));

SELECT 2, ST_AsText(
    ST_RemoveHoles(
    ST_GeomFromText('MULTIPOLYGON(((0 0, 10 0, 10 10, 0 10, 0 0), (1 1, 2 1, 2 2, 1 2, 1 1)), ((20 0, 30 0, 30 10, 20 10, 20 0), (21 1, 25 1, 25 5, 21 5, 21 1)))'),
    2.0::float8));

SELECT 3, ST_AsText(
    ST_RemoveHoles(
    ST_GeomFromText('CURVEPOLYGON((0 0, 10 0, 10 10, 0 10, 0 0), CIRCULARSTRING(1 1, 2 2, 3 1, 2 0, 1 1), CIRCULARSTRING(5 5, 7 7, 9 5, 7 3, 5 5))'),
    4.0::float8));

SELECT 4, ST_AsText(
    ST_RemoveHoles(
    ST_GeomFromText('GEOMETRYCOLLECTION(POINT(1 1), POLYGON((0 0, 5 0, 5 5, 0 5, 0 0), (1 1, 2 1, 2 2, 1 2, 1 1)))'),
    2.0::float8));

-- Zero, equality and negative thresholds retain a hole of area one.
WITH input(g) AS (VALUES (
    'POLYGON((0 0,5 0,5 5,0 5,0 0),(1 1,2 1,2 2,1 2,1 1))'::geometry
))
SELECT 'threshold', threshold, ST_NumInteriorRings(ST_RemoveHoles(g, threshold))
FROM input, (VALUES (-1::float8), (0), (1), (2), ('Infinity')) AS t(threshold)
ORDER BY threshold;

SELECT ST_RemoveHoles('POLYGON EMPTY'::geometry, 'NaN');
SELECT ST_RemoveHoles('POLYGON EMPTY'::geometry, '-Infinity');
SELECT 'line', ST_AsText(ST_RemoveHoles('LINESTRING(0 0,1 1)'::geometry, 2));

SELECT 12, ST_AsText(ST_RemoveHoles('POLYGON EMPTY'::geometry, 1.0));

SELECT 13, ST_RemoveHoles(NULL::geometry, 1.0) IS NULL,
    ST_RemoveHoles('POINT(0 0)'::geometry, NULL::float8) IS NULL;

SELECT 14, ST_AsText(ST_RemoveHoles(
    'POLYGON ZM((0 0 1 2, 5 0 1 2, 5 5 1 2, 0 5 1 2, 0 0 1 2),
    (1 1 3 4, 2 1 3 4, 2 2 3 4, 1 2 3 4, 1 1 3 4))'::geometry, 2.0));

SELECT 15, ST_AsText(ST_RemoveHoles(
    'GEOMETRYCOLLECTION(GEOMETRYCOLLECTION(POLYGON EMPTY,
    POLYGON((0 0, 5 0, 5 5, 0 5, 0 0), (1 1, 2 1, 2 2, 1 2, 1 1))))'::geometry,
    2.0));

SELECT 16, ST_SRID(ST_RemoveHoles(
    ST_SetSRID('POLYGON((0 0, 5 0, 5 5, 0 5, 0 0),
    (1 1, 2 1, 2 2, 1 2, 1 1))'::geometry, 3857), 2.0));

SELECT 17, ST_AsText(ST_RemoveHoles(
    'POLYGON((0 0, 5 0, 5 5, 0 5, 0 0), (2 2, 2 2, 2 2, 2 2))'::geometry,
    1.0));

SELECT 18, ST_AsText(ST_RemoveHoles(
    'CURVEPOLYGON(COMPOUNDCURVE((0 0, 20 0, 20 20, 0 20, 0 0)), (1 1, 2 1, 2 2, 1 2, 1 1), COMPOUNDCURVE(CIRCULARSTRING(5 5, 7 7, 9 5), (9 5, 5 5)))'::geometry,
    2.0));

SELECT 19,
    ST_AsText(ST_RemoveHoles('CURVEPOLYGON EMPTY'::geometry, 2.0)),
    ST_AsText(ST_RemoveHoles('MULTIPOLYGON EMPTY'::geometry, 1.0)),
    ST_AsText(ST_RemoveHoles('GEOMETRYCOLLECTION EMPTY'::geometry, 1.0));

SELECT 20, ST_AsText(ST_RemoveHoles(
    'MULTISURFACE(((0 0, 10 0, 10 10, 0 10, 0 0), (1 1, 2 1, 2 2, 1 2, 1 1)), CURVEPOLYGON((20 0, 30 0, 30 10, 20 10, 20 0), CIRCULARSTRING(21 1, 22 2, 23 1, 22 0, 21 1)))'::geometry,
    4.0));

SELECT 21, ST_AsText(ST_RemoveHoles(
    'POLYHEDRALSURFACE(((0 0 0, 10 0 0, 10 10 0, 0 10 0, 0 0 0), (1 1 0, 2 1 0, 2 2 0, 1 2 0, 1 1 0)))'::geometry,
    2.0));

SELECT 22,
    ST_AsText(ST_RemoveHoles('POINT(1 2)'::geometry, 1.0)),
    ST_AsText(ST_RemoveHoles('MULTIPOINT((1 2),(3 4))'::geometry, 1.0)),
    ST_AsText(ST_RemoveHoles('TRIANGLE((0 0, 1 0, 0 1, 0 0))'::geometry, 1.0));

SELECT 23,
    ST_AsEWKT(ST_RemoveHoles('SRID=32632;POLYGON Z((0 0 10, 5 0 10, 5 5 10, 0 5 10, 0 0 10), (1 1 99, 2 1 99, 2 2 99, 1 2 99, 1 1 99))'::geometry, 2.0)),
    ST_AsEWKT(ST_RemoveHoles('POLYGON M((0 0 5, 5 0 5, 5 5 5, 0 5 5, 0 0 5), (1 1 8, 2 1 8, 2 2 8, 1 2 8, 1 1 8))'::geometry, 2.0)),
    ST_ZMax(Box3D(ST_RemoveHoles('POLYGON Z((0 0 10, 5 0 10, 5 5 10, 0 5 10, 0 0 10), (1 1 99, 2 1 99, 2 2 99, 1 2 99, 1 1 99))'::geometry, 2.0)));

SELECT 24, ST_AsText(ST_RemoveHoles(
    geom => 'POLYGON((0 0, 10 0, 10 10, 0 10, 0 0), (1 1, 2 1, 2 2, 1 2, 1 1))'::geometry,
    area_below => 2.0));

CREATE TEMP TABLE remove_holes_toast_test(id int, g geometry);
ALTER TABLE remove_holes_toast_test ALTER COLUMN g SET STORAGE EXTERNAL;
INSERT INTO remove_holes_toast_test VALUES (
    1,
    ST_MakePolygon(
        ST_ExteriorRing(ST_Buffer('POINT(0 0)'::geometry, 100, 500)),
        ARRAY[ST_ExteriorRing(ST_Buffer('POINT(0 0)'::geometry, 0.5, 500))]
    )
);
SELECT 25,
    pg_column_size(g) > 4000,
    ST_NumInteriorRings(ST_RemoveHoles(g, 0.0)),
    ST_NumInteriorRings(ST_RemoveHoles(g, 10.0))
FROM remove_holes_toast_test;
DROP TABLE remove_holes_toast_test;

-- The optional threshold removes all interior rings, including curved rings.
SELECT 26, ST_AsText(ST_RemoveHoles(
    'GEOMETRYCOLLECTION(POLYGON((0 0,10 0,10 10,0 10,0 0),
      (1 1,2 1,2 2,1 2,1 1),(4 4,8 4,8 8,4 8,4 4)),
      CURVEPOLYGON((20 0,30 0,30 10,20 10,20 0),
        CIRCULARSTRING(21 1,22 2,23 1,22 0,21 1)))'::geometry));

-- A circular hole has area pi. Approximating the circle by 128 chords
-- gives an area below 3.141 and would remove the hole in the first case.
WITH input(g) AS (VALUES (
    'CURVEPOLYGON((-2 -2,2 -2,2 2,-2 2,-2 -2),
                  CIRCULARSTRING(-1 0,1 0,-1 0))'::geometry
))
SELECT 'circle', ST_NumInteriorRings(ST_RemoveHoles(g, 3.141)),
       ST_NumInteriorRings(ST_RemoveHoles(g, pi())),
       ST_NumInteriorRings(ST_RemoveHoles(g, 3.142))
FROM input;

-- Untyped string literals resolve cleanly to geometry without overload ambiguity.
SELECT 'untyped-1', ST_AsText(ST_RemoveHoles('POLYGON((0 0,5 0,5 5,0 5,0 0),(1 1,2 1,2 2,1 2,1 1))'));
SELECT 'untyped-2', ST_AsText(ST_RemoveHoles('POLYGON((0 0,5 0,5 5,0 5,0 0),(1 1,2 1,2 2,1 2,1 1))', 2.0));

-- Occupied-hole islands in MultiPolygon and MultiSurface keep ST_IsValid true.
WITH mp(g) AS (VALUES (
    'MULTIPOLYGON(((3 3,7 3,7 7,3 7,3 3)),((0 0,10 0,10 10,0 10,0 0),(2 2,8 2,8 8,2 8,2 2)),((20 0,30 0,30 10,20 10,20 0),(22 2,29 2,29 9,22 9,22 2)),((24 4,26 4,26 6,24 6,24 4)),((40 0,42 0,42 2,40 2,40 0)))'::geometry
))
SELECT 'mp-island-36', ST_IsValid(f), ST_NumGeometries(f), ST_AsText(f)
FROM mp, LATERAL (SELECT ST_RemoveHoles(g, 40) AS f) s;

WITH mp(g) AS (VALUES (
    'MULTIPOLYGON(((0 0,10 0,10 10,0 10,0 0),(2 2,8 2,8 8,2 8,2 2)),((5 2,8 5,5 8,2 5,5 2)))'::geometry
))
SELECT 'mp-diamond', ST_IsValid(f), ST_AsText(f)
FROM mp, LATERAL (SELECT ST_RemoveHoles(g, 40) AS f) s;

WITH nested(g) AS (VALUES (
    'MULTIPOLYGON(((0 0,20 0,20 20,0 20,0 0),(2 2,18 2,18 18,2 18,2 2)),((4 4,16 4,16 16,4 16,4 4),(6 6,14 6,14 14,6 14,6 6)),((8 8,12 8,12 12,8 12,8 8)))'::geometry
))
SELECT 'mp-nested', thresh, ST_IsValid(f), ST_NumGeometries(f), ST_AsText(f)
FROM nested, (VALUES (70.0::float8), (300.0::float8)) AS t(thresh),
     LATERAL (SELECT ST_RemoveHoles(g, thresh) AS f) s
ORDER BY thresh;

SELECT 'ms-island', ST_IsValid(f), ST_AsText(f)
FROM (SELECT ST_RemoveHoles(
    'MULTISURFACE(CURVEPOLYGON((-5 -5,5 -5,5 5,-5 5,-5 -5),CIRCULARSTRING(-2 0,2 0,-2 0)),CURVEPOLYGON(CIRCULARSTRING(-1 0,1 0,-1 0)))'::geometry,
    20.0) AS f) s;

-- Geography overload: spheroid vs sphere, MultiPolygon islands, collections, Z, errors.
WITH g(poly, hole) AS (VALUES (
    'POLYGON((0 0,10 0,10 10,0 10,0 0),(2 2,3 2,3 3,2 3,2 2))'::geography,
    'POLYGON((2 2,3 2,3 3,2 3,2 2))'::geography
)),
mid AS (
    SELECT poly, (ST_Area(hole, true) + ST_Area(hole, false)) / 2.0 AS thresh
    FROM g
)
SELECT 'geog-spheroid',
       ST_NumInteriorRings(ST_RemoveHoles(poly, thresh, true)::geometry),
       ST_NumInteriorRings(ST_RemoveHoles(poly, thresh, false)::geometry),
       ST_NumInteriorRings(ST_RemoveHoles(poly)::geometry),
       ST_NumInteriorRings(ST_RemoveHoles(poly, 0)::geometry)
FROM mid;

SELECT 'geog-mp-island',
       ST_NumGeometries(f::geometry),
       ST_AsText(f)
FROM (SELECT ST_RemoveHoles(
    'MULTIPOLYGON(((0 0,10 0,10 10,0 10,0 0),(2 2,4 2,4 4,2 4,2 2)),((2.5 2.5,3.5 2.5,3.5 3.5,2.5 3.5,2.5 2.5)),((20 0,22 0,22 2,20 2,20 0)))'::geography,
    1e11) AS f) s;

SELECT 'geog-mp-keep',
       ST_NumGeometries(f::geometry),
       ST_NumInteriorRings(ST_GeometryN(f::geometry, 1))
FROM (SELECT ST_RemoveHoles(
    'MULTIPOLYGON(((0 0,10 0,10 10,0 10,0 0),(2 2,4 2,4 4,2 4,2 2)),((2.5 2.5,3.5 2.5,3.5 3.5,2.5 3.5,2.5 2.5)))'::geography,
    1e9) AS f) s;

SELECT 'geog-misc',
       ST_AsText(ST_RemoveHoles('GEOMETRYCOLLECTION(POINT(1 1),POLYGON((0 0,10 0,10 10,0 10,0 0),(2 2,3 2,3 3,2 3,2 2)))'::geography)),
       ST_AsText(ST_RemoveHoles('POLYGON Z((0 0 1,10 0 1,10 10 1,0 10 1,0 0 1),(2 2 9,3 2 9,3 3 9,2 3 9,2 2 9))'::geography, 1e11)),
       ST_AsText(ST_RemoveHoles(geog => 'POLYGON((0 0,10 0,10 10,0 10,0 0),(2 2,3 2,3 3,2 3,2 2))'::geography, area_below => 1e11, use_spheroid => false)),
       ST_AsText(ST_RemoveHoles('POLYGON EMPTY'::geography, 1.0)),
       ST_AsText(ST_RemoveHoles('POINT(1 2)'::geography, 1.0));

SELECT ST_RemoveHoles('POLYGON EMPTY'::geography, 'NaN');
SELECT ST_RemoveHoles('POLYGON EMPTY'::geography, '-Infinity');

SELECT 'named-empty-text', ST_AsText(ST_RemoveHoles('POLYGON EMPTY', area_below => 16));
SELECT 'named-geom', ST_AsText(ST_RemoveHoles('POLYGON((0 0,10 0,10 10,0 10,0 0),(1 1,2 1,2 2,1 2,1 1))'::geometry, area_below => 100));
SELECT 'named-geog', ST_AsText(ST_RemoveHoles('POLYGON((0 0,10 0,10 10,0 10,0 0),(2 2,3 2,3 3,2 3,2 2))'::geography, 1e11, use_spheroid => false));

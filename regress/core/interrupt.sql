-- liblwgeom interruption
set client_min_messages to WARNING;

\i :regdir/utils/timecheck.sql

-----------------
-- ST_Segmentize
-----------------

CREATE TEMP TABLE _segmentize_input AS
SELECT ST_Collect(ST_MakeLine(ST_Point(i, 0), ST_Point(i + 0.5, 0))) AS geom
FROM generate_series(1, 100) AS i;

SELECT _timecheck_start();

BEGIN;
SET LOCAL statement_timeout TO 100;
-- would run for many seconds if uninterruptible...
SELECT 'segmentize', bool_and(ST_Segmentize(geom, 1e-6) IS NOT NULL)
FROM _segmentize_input CROSS JOIN generate_series(1, 30);
ROLLBACK;

SELECT _timecheck('segmentize');
-- Not affected by old timeout
SELECT '1',ST_AsText(ST_Segmentize('LINESTRING(0 0,4 0)'::geometry, 2));

-- Clipping can report a NULL result when liblwgeom sees the timeout.
-- PostgreSQL must report the cancellation before the clipping error.
CREATE TEMP TABLE _clip_input AS
SELECT ST_MakePolygon(ST_Segmentize(
  'LINESTRING Z (0 0 1, 1 0 1, 1 1 1, 0 0 1)'::geometry, 0.0001
)) AS geom;

SELECT _timecheck_start();
BEGIN;
SET LOCAL statement_timeout TO 100;
SELECT bool_and(ST_LocateBetweenElevations(geom, 0, 2) IS NOT NULL)
FROM _clip_input CROSS JOIN generate_series(1, 100000);
ROLLBACK;

SELECT _timecheck('polygon clipping');
-- The next clip in this session must still return the entire polygon.
SELECT ST_NPoints(ST_LocateBetweenElevations(geom, 0, 2)) = ST_NPoints(geom)
FROM _clip_input;
DROP TABLE _clip_input;

-- #3377. Decreasing zigzag heights force repeated scans of the remaining arc.
CREATE TEMP TABLE _simplify_route AS
SELECT ST_MakeLine(ST_Point(i * 0.00002,
    (26000 - i) * CASE WHEN i % 2 = 0 THEN 1e-9 ELSE -1e-9 END)
    ORDER BY i)::geography AS geog
FROM generate_series(1, 24000) AS i;

SELECT _timecheck_start();
BEGIN;
SET LOCAL statement_timeout TO 100;
SELECT ST_NPoints(ST_Simplify(geog, 0.01)::geometry) FROM _simplify_route;
ROLLBACK;

SELECT _timecheck('geography simplification');
SELECT ST_NPoints(ST_Simplify(geog, 10, true)::geometry) FROM _simplify_route;
DROP TABLE _simplify_route;

-- Cancel while computing 3D chainage, then reuse the same backend.
CREATE TEMP TABLE _substring_input AS
SELECT ST_MakeLine(ST_MakePoint(i, i % 17, i % 29) ORDER BY i) AS geom
FROM generate_series(0, 12000) AS i;

SELECT _timecheck_start();
BEGIN;
SET LOCAL statement_timeout TO 100;
SELECT bool_and(ST_3DLineSubstring(geom, 0.2, 0.8) IS NOT NULL)
FROM _substring_input CROSS JOIN generate_series(1, 100000);
ROLLBACK;

SELECT _timecheck('3D substring');
SELECT ST_AsText(ST_3DLineSubstring('LINESTRING Z (0 0 0,0 0 4)', 0.25, 0.75));
DROP TABLE _substring_input;

-- #6098: cancel while homogenizing a large polygon collection, then reuse the same backend.
CREATE TEMP TABLE _homogenize_input AS
SELECT ST_Collect(ST_MakeEnvelope(i * 2, 0, i * 2 + 1, 1) ORDER BY i) AS geom
FROM generate_series(1, 5000) AS i;

SELECT _timecheck_start();
BEGIN;
SET LOCAL statement_timeout TO 100;
SELECT bool_and(ST_CollectionHomogenize(geom) IS NOT NULL)
FROM _homogenize_input CROSS JOIN generate_series(1, 10000);
ROLLBACK;

SELECT _timecheck('collection homogenize');
SELECT GeometryType(ST_CollectionHomogenize(
  ST_Collect(ST_MakeEnvelope(0, 0, 2, 2), ST_MakeEnvelope(3, 0, 5, 2))));
DROP TABLE _homogenize_input;

DROP FUNCTION _timecheck(text);
DROP FUNCTION _timecheck_start();
DROP TABLE _segmentize_input;

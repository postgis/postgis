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

DROP FUNCTION _timecheck(text);
DROP FUNCTION _timecheck_start();
DROP TABLE _segmentize_input;

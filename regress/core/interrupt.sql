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

DROP FUNCTION _timecheck(text);
DROP FUNCTION _timecheck_start();
DROP TABLE _segmentize_input;

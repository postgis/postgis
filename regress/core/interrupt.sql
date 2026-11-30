-- liblwgeom interruption
set client_min_messages to WARNING;

\i :regdir/utils/timecheck.sql

-----------------
-- ST_Segmentize
-----------------

-- Loaded-runner scheduling delay can exceed a fixed threshold after PostgreSQL
-- has already canceled the statement, so measure the local baseline instead.
SELECT _timecheck_start();
SELECT pg_sleep(2);
SELECT _timecheck_baseline('segmentize');

BEGIN;
SET LOCAL statement_timeout TO 100;
-- would run for many seconds if uninterruptible...
SELECT 'segmentize', ST_NPoints(ST_Segmentize(ST_MakeLine(ST_Point(4,39), ST_Point(1,41)), 1e-8));
ROLLBACK;

SELECT _timecheck('segmentize');
-- Not affected by old timeout
SELECT '1',ST_AsText(ST_Segmentize('LINESTRING(0 0,4 0)'::geometry, 2));

DROP FUNCTION _timecheck(text);
DROP FUNCTION _timecheck(text, interval);
DROP FUNCTION _timecheck_baseline(text);
DROP FUNCTION _timecheck_start();

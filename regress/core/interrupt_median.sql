-- Two points have every point on their segment as a geometric median. With
-- zero tolerance, max_iter is the only termination condition.
SET client_min_messages TO WARNING;
\i :regdir/utils/timecheck.sql

SELECT _timecheck_start();
BEGIN;
SET LOCAL statement_timeout TO 100;
SELECT ST_GeometricMedian(
  'MULTIPOINT((0 0),(2 0))', tolerance := 0, max_iter := 2147483647
);
ROLLBACK;

SELECT _timecheck('geometric median', '350ms');

DROP FUNCTION _timecheck(text, interval);
DROP FUNCTION _timecheck(text);
DROP FUNCTION _timecheck_baseline(text);
DROP FUNCTION _timecheck_start();

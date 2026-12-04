set client_min_messages to WARNING;

CREATE TEMP TABLE _inputs AS
SELECT 1::int as id, ST_Collect(g) g FROM (
 SELECT ST_MakeLine(
   ST_Point(cos(radians(x)),sin(radians(270-x))),
   ST_Point(sin(radians(x)),cos(radians(60-x)))
   ) g
 FROM generate_series(1,360) x
 ) foo
;

\i :regdir/utils/timecheck.sql

SELECT _timecheck_start();

-----------------
-- ST_Buffer
-----------------

BEGIN;
SET LOCAL statement_timeout TO 100;

select bool_and(ST_Buffer(g,100) IS NOT NULL) from _inputs CROSS JOIN generate_series(1,2) AS rep WHERE id = 1;
ROLLBACK;
--( select (st_dumppoints(st_buffer(st_makepoint(0,0),10000,100000))).geom g) foo;
-- it may take some more to interrupt st_buffer, see
SELECT _timecheck('buffer');

-- Not affected by old timeout
SELECT '1', ST_NPoints(ST_Buffer('POINT(4 0)'::geometry, 2, 1));

DROP FUNCTION _timecheck(text);
DROP FUNCTION _timecheck_start();

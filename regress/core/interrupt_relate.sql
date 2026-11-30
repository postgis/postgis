set client_min_messages to WARNING;

CREATE TEMP TABLE _inputs AS
SELECT 1::int as id, ST_Collect(g) g FROM (
 SELECT ST_MakeLine(
   ST_Point(cos(radians(x)),sin(radians(270-x))),
   ST_Point(sin(radians(x)),cos(radians(60-x)))
   ) g
 FROM generate_series(1,3500) x
 ) foo
;

\i :regdir/utils/timecheck.sql

-----------------------------
-- IM9 based predicates
-----------------------------

SELECT _timecheck_start();
BEGIN;
SET LOCAL statement_timeout TO 100;
select ST_Contains(g,g) from _inputs CROSS JOIN generate_series(1,3) AS rep WHERE id = 1; -- 6+ seconds
ROLLBACK;
SELECT _timecheck('contains');

SELECT _timecheck_start();
BEGIN;
SET LOCAL statement_timeout TO 100;
select ST_Covers(g,g) from _inputs CROSS JOIN generate_series(1,3) AS rep WHERE id = 1; -- 6+ seconds
ROLLBACK;
SELECT _timecheck('covers');

SELECT _timecheck_start();
BEGIN;
SET LOCAL statement_timeout TO 100;
select ST_CoveredBy(g,g) from _inputs CROSS JOIN generate_series(1,3) AS rep WHERE id = 1; -- 6+ seconds
ROLLBACK;
SELECT _timecheck('coveredby');

SELECT _timecheck_start();
BEGIN;
SET LOCAL statement_timeout TO 100;
select ST_Crosses(g,g) from _inputs CROSS JOIN generate_series(1,4) AS rep WHERE id = 1; -- 6+ seconds
ROLLBACK;
SELECT _timecheck('crosses');

SELECT _timecheck_start();
BEGIN;
SET LOCAL statement_timeout TO 100;
-- NOTE: we're reversing one of the operands to avoid the
--       short-circuit described in #3226
select ST_Equals(g,st_reverse(g)) from _inputs CROSS JOIN generate_series(1,3) AS rep WHERE id = 1; -- 6+ seconds
ROLLBACK;
SELECT _timecheck('equals');

SELECT _timecheck_start();
BEGIN;
SET LOCAL statement_timeout TO 100;
-- NOTE: intersects became very fast, so we segmentize
--       input to make it slower
select bool_and(ST_Intersects(g,ST_Segmentize(g,1e-3)))
from _inputs CROSS JOIN generate_series(1,200) AS rep WHERE id = 1;
ROLLBACK;
SELECT _timecheck('intersects');

SELECT _timecheck_start();
BEGIN;
SET LOCAL statement_timeout TO 100;
select ST_Overlaps(g,g) from _inputs CROSS JOIN generate_series(1,3) AS rep WHERE id = 1; -- 6+ seconds
ROLLBACK;
SELECT _timecheck('overlaps');

SELECT _timecheck_start();
BEGIN;
SET LOCAL statement_timeout TO 100;
select ST_Relate(g,g) from _inputs CROSS JOIN generate_series(1,3) AS rep WHERE id = 1; -- 6+ seconds
ROLLBACK;
SELECT _timecheck('relate');

DROP FUNCTION _timecheck(text);
DROP FUNCTION _timecheck_start();
DROP TABLE _inputs;

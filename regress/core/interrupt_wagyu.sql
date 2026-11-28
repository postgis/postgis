-- Exercise cancellation from Wagyu's own polling callback.
SET client_min_messages TO WARNING;
\i :regdir/utils/timecheck.sql

CREATE TEMP TABLE _wagyu_input AS
SELECT ST_MakePolygon(ST_MakeLine(geom ORDER BY i)) AS geom
FROM (
  SELECT i, ST_Point(
    cos(i * 2.399963229728653) * (1 + (i % 17) / 100.0),
    sin(i * 2.399963229728653) * (1 + (i % 17) / 100.0)
  ) AS geom
  FROM generate_series(1, 30000) AS i
  UNION ALL
  SELECT 30001, ST_Point(cos(2.399963229728653) * 1.01,
                         sin(2.399963229728653) * 1.01)
) AS points;

SELECT _timecheck_start();
BEGIN;
SET LOCAL statement_timeout TO 100;
SELECT ST_AsMVTGeom(geom, ST_MakeEnvelope(-0.5, -0.5, 0.5, 0.5), 4096, 0, true)
FROM _wagyu_input;
ROLLBACK;

SELECT _timecheck('Wagyu clipping', '350ms');

DROP FUNCTION _timecheck(text, interval);
DROP FUNCTION _timecheck(text);
DROP FUNCTION _timecheck_baseline(text);
DROP FUNCTION _timecheck_start();

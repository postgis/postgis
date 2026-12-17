-- Repeated vertices on a tolerance-snap path must not reject valid linework.
BEGIN;
SET LOCAL client_min_messages = warning;
SELECT topology.CreateTopology('repeated_vertices', 0, 0) > 0;

CREATE TEMP TABLE repeated_inputs (geom geometry, tol float8) ON COMMIT DROP;
INSERT INTO repeated_inputs VALUES
  ('LINESTRING(7 7,7 7,1000000 1000000,1000000 1000000,7.000000000000003 7.000000000000001,1000000 1000000,1000000.0000000002 1000000.0000000002)'::geometry, 1),
  ('LINESTRING(999999.9999999997 999999.9999999997,0 0,0 0,0 0,0 0,0 0,0 0)'::geometry, 0);

DO $$
DECLARE
  item record;
BEGIN
  FOR item IN SELECT geom, tol FROM repeated_inputs ORDER BY tol DESC LOOP
    PERFORM topology.TopoGeo_AddLineString('repeated_vertices', item.geom, item.tol);
  END LOOP;
END
$$;

SELECT 'valid|' || (count(*) = 0)
FROM topology.ValidateTopology('repeated_vertices');

WITH expected AS (
  SELECT ST_UnaryUnion(ST_Collect(ST_RemoveRepeatedPoints(geom, tol))) AS geom,
         max(tol) AS tol
  FROM repeated_inputs
), actual AS (
  SELECT ST_UnaryUnion(ST_Collect(geom)) AS geom
  FROM repeated_vertices.edge_data
)
SELECT 'input_within_tolerance|' || (ST_HausdorffDistance(actual.geom, expected.geom) <= expected.tol)
FROM actual, expected;

ROLLBACK;

-- Snapping the crossed edge to the nearby component endpoint would move
-- the crossed edge's own endpoint instead of splitting its interior.
SET client_min_messages TO WARNING;

BEGIN;
SELECT topology.CreateTopology('close_crossing', 0, 0.5) > 0;
SELECT count(*) > 0 FROM topology.TopoGeo_AddLineString('close_crossing',
  'LINESTRING(-1.99999999999998 -3.5,4.00000000000002 -2,2.50000000000001 1.5,-3.49999999999999 -3,-2.00000000000002 -4,-3 -2,-0.99999999999999 -3,-2e-14 -1.5,-0.49999999999999 1.5,-1.49999999999999 1.5,-4.00000000000001 -3,2.5 1.5)'::geometry, 0.5);
SELECT count(*) > 0 FROM topology.TopoGeo_AddLineString('close_crossing',
  'LINESTRING(-1.5 1e-14,-2 -3.50000000000002,-3 4.00000000000001,2.5 0.49999999999999,4 0.50000000000002)'::geometry, 0.5);
SELECT count(*) > 0 FROM topology.TopoGeo_AddLineString('close_crossing',
  'LINESTRING(-3.49999999999998 -2.5,-3.99999999999999 -1,1.50000000000001 -2,-4 -3,-3.49999999999998 -2.5,2.00000000000001 0,-3.99999999999999 4,-2.99999999999998 -1.5,4.00000000000002 2.5,3.5 4,-1.99999999999998 2,-3.50000000000002 0)'::geometry, 0.5);

CREATE TEMP TABLE crossing_input ON COMMIT DROP AS
SELECT 'LINESTRING(1.5 -2,2.5 2e-14,1.5 -4.00000000000002,-1 -2.99999999999999,3 -3.49999999999998,-1.5 1.00000000000001,2.5 -2,-2 -0.50000000000001,1 1.99999999999999,0.5 3.49999999999998,-2.5 1.00000000000002)'::geometry AS geom;
CREATE TEMP TABLE crossing_ids ON COMMIT DROP AS
SELECT id FROM crossing_input i,
  topology.TopoGeo_AddLineString('close_crossing', i.geom, 0.5) AS id;

WITH returned AS (
  SELECT ST_Collect(e.geom) AS geom
  FROM close_crossing.edge_data e
  JOIN crossing_ids r ON e.edge_id = abs(r.id)
)
SELECT 'close_crossing|loaded|' || (r.geom IS NOT NULL)
  || '|valid|' || (NOT EXISTS (SELECT 1 FROM topology.ValidateTopology('close_crossing')))
  || '|covered|' || (r.geom IS NOT NULL AND NOT EXISTS (
    SELECT 1 FROM ST_DumpPoints(r.geom) AS vertex WHERE ST_Distance(vertex.geom, i.geom) > 0.5
    UNION ALL
    SELECT 1 FROM ST_DumpPoints(i.geom) AS vertex WHERE ST_Distance(vertex.geom, r.geom) > 0.5
  ))
FROM returned r CROSS JOIN crossing_input i;
ROLLBACK;

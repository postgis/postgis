SET client_min_messages TO warning;
BEGIN;

SELECT topology.CreateTopology('snap_past') > 0;

-- The second line crosses the same section of the existing line twice,
-- leaving two distinct nodes only a few floating-point steps apart.
CREATE TEMP TABLE snap_past_input (call integer, geom geometry);
INSERT INTO snap_past_input VALUES
  (1, 'LINESTRING(-1.5 -3.99999999999998,-1.5 -2.99999999999998,-1.5 -3.5,1.5 -2.5,1.5 -2.50000000000001,-2 -0.49999999999999,-4 2.49999999999999,-3 -2.49999999999999,2.5 4.00000000000002)'),
  (2, 'LINESTRING(3.99999999999998 -1.5,2.00000000000001 0.5,1.49999999999999 -2.5,-1.49999999999999 -3.5,-1.49999999999998 0,-1.5 -1.5)');

CREATE TEMP TABLE snap_past_result (call integer, edge bigint);
INSERT INTO snap_past_result
SELECT call, topology.TopoGeo_AddLineString('snap_past', geom, 1e-9)
FROM snap_past_input WHERE call = 1;
INSERT INTO snap_past_result
SELECT call, topology.TopoGeo_AddLineString('snap_past', geom, 1e-9)
FROM snap_past_input WHERE call = 2;

SELECT 'validation', count(*) FROM topology.ValidateTopology('snap_past');
WITH returned AS (
  SELECT count(*) = count(e.geom) AS all_edges_exist, ST_Collect(e.geom) AS geom
  FROM snap_past_result AS r
  LEFT JOIN snap_past.edge_data AS e ON e.edge_id = abs(r.edge)
  WHERE r.call = 2
)
SELECT 'linework', COALESCE(all_edges_exist
  AND ST_CoveredBy(i.geom, ST_Buffer(returned.geom, 1e-9))
  AND ST_CoveredBy(returned.geom, ST_Buffer(i.geom, 1e-9)), false)
FROM returned, snap_past_input AS i WHERE i.call = 2;

ROLLBACK;
RESET client_min_messages;

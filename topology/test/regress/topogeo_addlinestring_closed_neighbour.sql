SET client_min_messages TO warning;

-- A moving edge meets a closed neighbour at their shared topology node.
-- The mod-2 boundary rule treats that node as the loop's interior.
SELECT topology.CreateTopology('cosnap_closed', 0, 1e-9) IS NOT NULL;
SELECT count(*) > 0 FROM topology.TopoGeo_AddLineString('cosnap_closed',
  'LINESTRING(-1.5 -2.99999999999998,-4 2.49999999999999,-3 -2.49999999999999,2.5 4.00000000000002)'::geometry, 1e-9);
SELECT count(*) AS errors_before FROM topology.ValidateTopology('cosnap_closed');

CREATE TABLE cosnap_closed.features (id integer);
SELECT topology.AddTopoGeometryColumn('cosnap_closed', 'cosnap_closed', 'features', 'tg', 'LINE') > 0;
INSERT INTO cosnap_closed.features
SELECT 1, topology.CreateTopoGeom('cosnap_closed', 2, 1,
  array_agg(ARRAY[edge_id, 2] ORDER BY edge_id)::topology.TopoElementArray)
FROM cosnap_closed.edge_data;
CREATE TEMP TABLE closed_before AS
SELECT tg::geometry AS geom FROM cosnap_closed.features;

CREATE TEMP TABLE closed_result AS
SELECT topology.TopoGeo_AddLineString('cosnap_closed',
  'LINESTRING(-1.49999999999999 -3.5,-1.49999999999998 0,-1.5 -1.5)'::geometry, 1e-9) AS edge_id;
SELECT count(*) > 0 AND bool_and(e.edge_id IS NOT NULL) AS returned_edges_live
FROM closed_result r LEFT JOIN cosnap_closed.edge_data e ON e.edge_id = abs(r.edge_id);
SELECT count(*) AS errors_after FROM topology.ValidateTopology('cosnap_closed');
SELECT bool_and(e.edge_id IS NOT NULL) AS relations_live
FROM cosnap_closed.relation r LEFT JOIN cosnap_closed.edge_data e ON e.edge_id = abs(r.element_id)
WHERE r.element_type = 2;
SELECT ST_HausdorffDistance(b.geom, f.tg::geometry, 0.1) <= 1e-9 AS feature_preserved
FROM closed_before b, cosnap_closed.features f;
SELECT topology.DropTopology('cosnap_closed') IS NOT NULL;
DROP TABLE closed_before, closed_result;

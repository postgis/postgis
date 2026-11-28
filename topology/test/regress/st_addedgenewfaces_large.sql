SET client_min_messages TO WARNING;

\i :top_builddir/topology/test/load_topology.sql

SELECT NULL FROM topology.UpgradeTopology('city_data');

BEGIN;
SET CONSTRAINTS ALL DEFERRED;
UPDATE city_data.edge_data
SET edge_id = edge_id + 4294967296,
    next_left_edge = next_left_edge + CASE WHEN next_left_edge < 0 THEN -4294967296 ELSE 4294967296 END,
    abs_next_left_edge = abs_next_left_edge + 4294967296,
    next_right_edge = next_right_edge + CASE WHEN next_right_edge < 0 THEN -4294967296 ELSE 4294967296 END,
    abs_next_right_edge = abs_next_right_edge + 4294967296;
SELECT NULL FROM setval('city_data.edge_data_edge_id_seq',
  (SELECT max(edge_id) FROM city_data.edge_data), true);
COMMIT;

SELECT topology.ST_AddEdgeNewFaces('city_data', 14, 18,
  'LINESTRING(21 14, 35 22)');
SELECT topology.DropTopology('city_data');

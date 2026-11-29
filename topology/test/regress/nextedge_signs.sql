set client_min_messages to ERROR;

SELECT topology.CreateTopology('signed_edges', 0) > 0;

SELECT 'E1', topology.AddEdge('signed_edges', 'LINESTRING(0 0, 1 0)');
SELECT 'E2', topology.AddEdge('signed_edges', 'LINESTRING(1 0, 1 1)');

SELECT 'sign-consistency', bool_and(next_left_edge = -next_right_edge)
  FROM signed_edges.edge;

SELECT 'absolute-id',
       array_agg(edge_id::text || ':' || abs(next_left_edge)::text ORDER BY edge_id)
  FROM signed_edges.edge;

UPDATE signed_edges.edge
SET next_left_edge = -2, next_right_edge = 2
WHERE edge_id = 1
RETURNING 'update-edge', edge_id, next_left_edge, next_right_edge;

SELECT 'update-absolute-id', abs_next_left_edge, abs_next_right_edge
FROM signed_edges.edge_data WHERE edge_id = 1;

SELECT topology.DropTopology('signed_edges');

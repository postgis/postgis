\set VERBOSITY terse
SET client_min_messages TO ERROR;

-- A valid ring with alternating edge orientations exercises both signs of
-- the next edge during a forward walk.
SELECT topology.CreateTopology('edge_merge_forward', 0, 0) > 0;
SELECT topology.ST_AddIsoNode('edge_merge_forward', 0, 'POINT(0 0)');
SELECT topology.ST_AddIsoNode('edge_merge_forward', 0, 'POINT(1 0)');
SELECT topology.ST_AddIsoNode('edge_merge_forward', 0, 'POINT(1 1)');
SELECT topology.ST_AddEdgeNewFaces('edge_merge_forward', 1, 2, 'LINESTRING(0 0, 1 0)');
SELECT topology.ST_AddEdgeNewFaces('edge_merge_forward', 2, 3, 'LINESTRING(1 0, 1 1)');
SELECT topology.ST_AddEdgeNewFaces('edge_merge_forward', 1, 3, 'LINESTRING(0 0, 1 1)');
SELECT topology.ValidateTopology('edge_merge_forward');
SELECT topology.EdgeMerge('edge_merge_forward', 0);
SELECT topology.EdgeMerge('edge_merge_forward', '-9223372036854775808');
SELECT topology.EdgeMerge('edge_merge_forward', 999);
SELECT topology.EdgeMerge('edge_merge_forward', 1);
SELECT edge_id, start_node, end_node, ST_AsText(geom)
FROM edge_merge_forward.edge_data;
SELECT topology.ValidateTopology('edge_merge_forward');
SELECT topology.DropTopology('edge_merge_forward');

-- The reverse walk sees a positive next edge and then a negative one. It
-- retains the starting node and returns a negative edge identifier.
SELECT topology.CreateTopology('edge_merge_reverse', 0, 0) > 0;
SELECT topology.ST_AddIsoNode('edge_merge_reverse', 0, 'POINT(0 0)');
SELECT topology.ST_AddIsoNode('edge_merge_reverse', 0, 'POINT(1 0)');
SELECT topology.ST_AddIsoNode('edge_merge_reverse', 0, 'POINT(1 1)');
SELECT topology.ST_AddEdgeNewFaces('edge_merge_reverse', 1, 2, 'LINESTRING(0 0, 1 0)');
SELECT topology.ST_AddEdgeNewFaces('edge_merge_reverse', 2, 3, 'LINESTRING(1 0, 1 1)');
SELECT topology.ST_AddEdgeNewFaces('edge_merge_reverse', 1, 3, 'LINESTRING(0 0, 1 1)');
SELECT topology.ValidateTopology('edge_merge_reverse');
CREATE TEMP TABLE edge_merge_reverse_result AS
SELECT topology.EdgeMerge('edge_merge_reverse', -1) AS signed_id;
SELECT signed_id, ST_AsText(CASE WHEN signed_id > 0 THEN geom ELSE ST_Reverse(geom) END)
FROM edge_merge_reverse_result CROSS JOIN edge_merge_reverse.edge_data
WHERE edge_id = abs(signed_id);
DROP TABLE edge_merge_reverse_result;
SELECT edge_id, start_node, end_node, ST_AsText(geom)
FROM edge_merge_reverse.edge_data;
SELECT topology.ValidateTopology('edge_merge_reverse');
SELECT topology.DropTopology('edge_merge_reverse');

-- Reverse the other ring edges as well: the reverse walk then follows a
-- negative next edge and a positive next edge. It closes at its origin even
-- when both remaining edges point there. A second call is a no-op.
SELECT topology.CreateTopology('edge_merge_reverse_alt', 0, 0) > 0;
SELECT topology.ST_AddIsoNode('edge_merge_reverse_alt', 0, 'POINT(0 0)');
SELECT topology.ST_AddIsoNode('edge_merge_reverse_alt', 0, 'POINT(1 0)');
SELECT topology.ST_AddIsoNode('edge_merge_reverse_alt', 0, 'POINT(1 1)');
SELECT topology.ST_AddEdgeNewFaces('edge_merge_reverse_alt', 1, 2, 'LINESTRING(0 0, 1 0)');
SELECT topology.ST_AddEdgeNewFaces('edge_merge_reverse_alt', 3, 2, 'LINESTRING(1 1, 1 0)');
SELECT topology.ST_AddEdgeNewFaces('edge_merge_reverse_alt', 3, 1, 'LINESTRING(1 1, 0 0)');
SELECT topology.ValidateTopology('edge_merge_reverse_alt');
CREATE TEMP TABLE edge_merge_reverse_alt_result AS
SELECT topology.EdgeMerge('edge_merge_reverse_alt', -1) AS signed_id;
SELECT signed_id, ST_AsText(CASE WHEN signed_id > 0 THEN geom ELSE ST_Reverse(geom) END)
FROM edge_merge_reverse_alt_result CROSS JOIN edge_merge_reverse_alt.edge_data
WHERE edge_id = abs(signed_id);
DROP TABLE edge_merge_reverse_alt_result;
SELECT edge_id, start_node, end_node, ST_AsText(geom)
FROM edge_merge_reverse_alt.edge_data;
SELECT topology.ValidateTopology('edge_merge_reverse_alt');
CREATE TEMP TABLE edge_merge_reverse_alt_repeat AS
SELECT topology.EdgeMerge('edge_merge_reverse_alt', -1) AS signed_id;
SELECT signed_id, ST_AsText(CASE WHEN signed_id > 0 THEN geom ELSE ST_Reverse(geom) END)
FROM edge_merge_reverse_alt_repeat CROSS JOIN edge_merge_reverse_alt.edge_data
WHERE edge_id = abs(signed_id);
DROP TABLE edge_merge_reverse_alt_repeat;
SELECT topology.ValidateTopology('edge_merge_reverse_alt');
SELECT topology.DropTopology('edge_merge_reverse_alt');

-- Merge along the square boundary through node 2, then stop at node 3,
-- where the diagonal makes a degree-three junction.
SELECT topology.CreateTopology('edge_merge_junction', 0, 0) > 0;
SELECT topology.ST_AddIsoNode('edge_merge_junction', 0, 'POINT(0 0)');
SELECT topology.ST_AddIsoNode('edge_merge_junction', 0, 'POINT(2 0)');
SELECT topology.ST_AddIsoNode('edge_merge_junction', 0, 'POINT(2 2)');
SELECT topology.ST_AddIsoNode('edge_merge_junction', 0, 'POINT(0 2)');
SELECT topology.ST_AddEdgeNewFaces('edge_merge_junction', 1, 2, 'LINESTRING(0 0,2 0)');
SELECT topology.ST_AddEdgeNewFaces('edge_merge_junction', 2, 3, 'LINESTRING(2 0,2 2)');
SELECT topology.ST_AddEdgeNewFaces('edge_merge_junction', 3, 4, 'LINESTRING(2 2,0 2)');
SELECT topology.ST_AddEdgeNewFaces('edge_merge_junction', 4, 1, 'LINESTRING(0 2,0 0)');
SELECT topology.ST_AddEdgeModFace('edge_merge_junction', 1, 3, 'LINESTRING(0 0,2 2)');
SELECT topology.ValidateTopology('edge_merge_junction');
SELECT topology.EdgeMerge('edge_merge_junction', 1);
SELECT edge_id, start_node, end_node, ST_AsText(geom)
FROM edge_merge_junction.edge_data ORDER BY edge_id;
SELECT topology.ValidateTopology('edge_merge_junction');
SELECT topology.DropTopology('edge_merge_junction');

-- A relation blocks the second heal. The first heal must roll back as part
-- of the same function statement, leaving the valid ring intact.
SELECT topology.CreateTopology('edge_merge_relation', 0, 0) > 0;
SELECT topology.ST_AddIsoNode('edge_merge_relation', 0, 'POINT(0 0)');
SELECT topology.ST_AddIsoNode('edge_merge_relation', 0, 'POINT(1 0)');
SELECT topology.ST_AddIsoNode('edge_merge_relation', 0, 'POINT(1 1)');
SELECT topology.ST_AddEdgeNewFaces('edge_merge_relation', 1, 2, 'LINESTRING(0 0, 1 0)');
SELECT topology.ST_AddEdgeNewFaces('edge_merge_relation', 3, 2, 'LINESTRING(1 1, 1 0)');
SELECT topology.ST_AddEdgeNewFaces('edge_merge_relation', 3, 1, 'LINESTRING(1 1, 0 0)');
CREATE TABLE edge_merge_relation.f_poi(id varchar);
SELECT topology.AddTopoGeometryColumn(
  'edge_merge_relation', 'edge_merge_relation', 'f_poi', 'g', 'POINT');
INSERT INTO edge_merge_relation.f_poi VALUES (
  'node', topology.CreateTopoGeom('edge_merge_relation', 1, 1, '{{3,1}}'));
SELECT topology.ValidateTopology('edge_merge_relation');
SELECT topology.EdgeMerge('edge_merge_relation', 1);
SELECT edge_id, start_node, end_node, ST_AsText(geom)
FROM edge_merge_relation.edge_data ORDER BY edge_id;
SELECT topology.ValidateTopology('edge_merge_relation');
WITH deleted AS (DELETE FROM edge_merge_relation.f_poi RETURNING g),
     clear AS (SELECT topology.ClearTopoGeom(g) FROM deleted)
SELECT NULL FROM clear;
SELECT topology.DropTopology('edge_merge_relation');

-- A closed edge contributes two signed endpoints at its node. Together with
-- the incoming edge that makes degree three, so the walk must stop there.
SELECT topology.CreateTopology('edge_merge_loop', 0, 0) > 0;
SELECT topology.ST_AddIsoNode('edge_merge_loop', 0, 'POINT(0 0)');
SELECT topology.ST_AddIsoNode('edge_merge_loop', 0, 'POINT(-2 0)');
SELECT topology.ST_AddEdgeNewFaces(
  'edge_merge_loop', 1, 1, 'LINESTRING(0 0,1 0,1 1,0 0)');
SELECT topology.ST_AddEdgeNewFaces(
  'edge_merge_loop', 2, 1, 'LINESTRING(-2 0,0 0)');
SELECT topology.ValidateTopology('edge_merge_loop');
SELECT topology.EdgeMerge('edge_merge_loop', 2);
SELECT edge_id, start_node, end_node, ST_AsText(geom)
FROM edge_merge_loop.edge_data ORDER BY edge_id;
SELECT topology.ValidateTopology('edge_merge_loop');
SELECT topology.DropTopology('edge_merge_loop');

-- A reverse walk on an open chain retains the first edge, updates the
-- line feature and stops at the endpoint. Its vertices remain in order.
SELECT topology.CreateTopology('edge_merge_chain', 0, 0) > 0;
SELECT topology.ST_AddIsoNode('edge_merge_chain', 0, 'POINT(0 0)');
SELECT topology.ST_AddIsoNode('edge_merge_chain', 0, 'POINT(1 1)');
SELECT topology.ST_AddIsoNode('edge_merge_chain', 0, 'POINT(2 0)');
SELECT topology.ST_AddEdgeNewFaces('edge_merge_chain', 2, 1, 'LINESTRING(1 1,0 0)');
SELECT topology.ST_AddEdgeNewFaces('edge_merge_chain', 2, 3, 'LINESTRING(1 1,2 0)');
CREATE TABLE edge_merge_chain.lines(id integer);
SELECT topology.AddTopoGeometryColumn('edge_merge_chain', 'edge_merge_chain', 'lines', 'g', 'LINE');
INSERT INTO edge_merge_chain.lines VALUES (
  1, topology.CreateTopoGeom('edge_merge_chain', 2, 1, '{{1,2},{2,2}}'));
SELECT topology.EdgeMerge('edge_merge_chain', -1);
SELECT edge_id, start_node, end_node, ST_AsText(ST_Reverse(geom))
FROM edge_merge_chain.edge_data;
SELECT element_id, element_type FROM edge_merge_chain.relation;
SELECT ST_Equals(g::geometry, 'LINESTRING(0 0,1 1,2 0)') FROM edge_merge_chain.lines;
SELECT topology.ValidateTopology('edge_merge_chain');
SELECT topology.DropTopology('edge_merge_chain');

BEGIN;
SELECT NULL FROM topology.CreateTopology('topo');
SELECT 't1', topology.RenameTopology('topo', 'topo with space');
INSERT INTO "topo with space".node(node_id, geom)
VALUES
	(1, 'POINT(0 0)'::geometry),
	(2, 'POINT(1 1)'::geometry);
INSERT INTO "topo with space".edge (
	edge_id, start_node, end_node,
	next_left_edge, next_right_edge,
	left_face, right_face, geom
) VALUES (
	1, 1, 2,
	1, -1,
	0, 0, 'LINESTRING(0 0,1 1)'::geometry
);
SELECT 't-edge', count(*) FROM "topo with space".edge_data;
SELECT 't2', topology.RenameTopology('topo with space', 'topo with MixedCase');
COPY "topo with MixedCase".edge (
	edge_id, start_node, end_node,
	next_left_edge, next_right_edge,
	left_face, right_face, geom
) FROM stdin;
2	2	1	-2	2	0	0	LINESTRING(1 1,0 0)
\.
SELECT 't-edge-2', edge_id, abs_next_left_edge, abs_next_right_edge
FROM "topo with MixedCase".edge_data
WHERE edge_id = 2;
SELECT 't2', topology.RenameTopology('topo with MixedCase', 'topo');
ROLLBACK;

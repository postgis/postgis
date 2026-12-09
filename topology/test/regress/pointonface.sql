set client_min_messages to WARNING;

SELECT topology.CreateTopology('tt') > 0;

COPY tt.face(face_id, mbr) FROM STDIN;
1	POLYGON((0 0,0 10,10 10,10 0,0 0))
2	POLYGON((2 2,2 8,8 8,8 2,2 2))
3	POLYGON((12 2,12 8,18 8,18 2,12 2))
\.

COPY tt.node(node_id, geom) FROM STDIN;
1	POINT(2 2)
2	POINT(0 0)
3	POINT(12 2)
\.

COPY tt.edge_data(
	edge_id, start_node, end_node,
	abs_next_left_edge, abs_next_right_edge,
	next_left_edge, next_right_edge,
        left_face, right_face, geom) FROM STDIN;
1	1	1	1	1	1	-1	1	2	LINESTRING(2 2, 2  8,  8  8,  8 2, 2 2)
2	2	2	2	2	2	-2	0	1	LINESTRING(0 0, 0 10, 10 10, 10 0, 0 0)
3	3	3	3	3	3	-3	0	3	LINESTRING(12 2, 12 8, 18 8, 18 2, 12 2)
\.

SELECT 'f' || face_id,
	ST_Contains(
    topology.ST_GetFaceGeometry('tt', face_id),
    topology.PointOnFace('tt', face_id)
  )
FROM tt.face
WHERE face_id > 0
ORDER BY face_id;

SELECT 'f3_fast_path',
	ST_AsText(p),
	NOT ST_Equals(p, ST_PointOnSurface(topology.ST_GetFaceGeometry('tt', 3)))
FROM (SELECT topology.PointOnFace('tt', 3) AS p) AS q;

SELECT topology.PointOnFace('tt', 0);

SELECT topology.PointOnFace(null, 1);
SELECT topology.PointOnFace('tt', null);

SELECT topology.PointOnFace('NonExistent', 1);
SELECT topology.PointOnFace('', 1);

SELECT topology.PointOnFace('tt', 666);

COPY tt.face(face_id, mbr) FROM STDIN;
4	POLYGON((0 0,2 2,2 2,0 0))
\.
COPY tt.edge_data(
	edge_id, start_node, end_node,
	abs_next_left_edge, abs_next_right_edge,
	next_left_edge, next_right_edge,
        left_face, right_face, geom) FROM STDIN;
4	2	1	1	2	1	-2	4	4	LINESTRING(0 0, 2 2)
\.
SET client_min_messages TO NOTICE;
SELECT ST_AsText(topology.PointOnFace('tt', 4));
SET client_min_messages TO WARNING;

-- An existing face without edges must retain the point result type.
INSERT INTO tt.face(face_id) VALUES (5);
SELECT ST_AsText(topology.PointOnFace('tt', 5));

SELECT topology.DropTopology('tt');

-- Preserve the existing point-on-surface dimensionality for 3D topologies.
SELECT topology.CreateTopology('tt3d', -1, 0, true) > 0;
COPY tt3d.face(face_id) FROM STDIN;
1
\.
COPY tt3d.node(node_id, geom) FROM STDIN;
1	POINT(0 0 30)
2	POINT(10 10 20)
\.
COPY tt3d.edge_data(
	edge_id, start_node, end_node,
	abs_next_left_edge, abs_next_right_edge,
	next_left_edge, next_right_edge,
        left_face, right_face, geom) FROM STDIN;
1	1	2	2	2	2	2	0	1	LINESTRING(0 0 30, 0 10 25, 10 10 20)
2	2	1	1	1	1	1	0	1	LINESTRING(10 10 20, 10 0 18, 0 0 30)
\.
SELECT ST_NDims(p),
	ST_NDims(ST_PointOnSurface(topology.ST_GetFaceGeometry('tt3d', 1))),
	ST_Contains(topology.ST_GetFaceGeometry('tt3d', 1), p)
FROM (SELECT topology.PointOnFace('tt3d', 1) AS p) AS q;
SELECT topology.DropTopology('tt3d');

-- A first offset of 1.25 from a 10-unit edge lands on the opposite boundary.
SELECT topology.CreateTopology('narrow') > 0;
SELECT topology.TopoGeo_AddPolygon('narrow',
  'POLYGON((0 0,10 0,10 1.25,0 1.25,0 0))'::geometry);
SELECT 'narrow face point', ST_Contains(
  topology.ST_GetFaceGeometry('narrow', 1), topology.PointOnFace('narrow', 1));
SELECT topology.TopoGeo_AddPolygon('narrow',
  'POLYGON((0 10,10 10,10 10.00000000001,0 10.00000000001,0 10))'::geometry);
SELECT 'sliver fallback point',
  ST_ContainsProperly(topology.ST_GetFaceGeometry('narrow', 2), p),
  ST_Equals(p, ST_PointOnSurface(topology.ST_GetFaceGeometry('narrow', 2)))
FROM (SELECT topology.PointOnFace('narrow', 2) AS p) AS q;
SELECT topology.DropTopology('narrow');

-- Nested islands inside holes: candidate points landing on unrelated island edges
-- or multi-face nodes must not trigger lwerror in lwt_GetFaceContainingPoint.
SELECT topology.CreateTopology('nested') > 0;
COPY nested.face(face_id, mbr) FROM STDIN;
1	POLYGON((0 0,0 16,16 16,16 0,0 0))
2	POLYGON((1 1,1 15,15 15,15 1,1 1))
3	POLYGON((2 4,2 12,14 12,14 4,2 4))
4	POLYGON((20 0,20 16,36 16,36 0,20 0))
5	POLYGON((21 1,21 15,35 15,35 1,21 1))
6	POLYGON((22 8,22 12,34 12,34 8,22 8))
7	POLYGON((22 4,22 8,34 8,34 4,22 4))
\.
COPY nested.node(node_id, geom) FROM STDIN;
1	POINT(0 0)
2	POINT(1 1)
3	POINT(2 4)
4	POINT(20 0)
5	POINT(21 1)
6	POINT(22 8)
7	POINT(34 8)
\.
COPY nested.edge_data(
	edge_id, start_node, end_node,
	abs_next_left_edge, abs_next_right_edge,
	next_left_edge, next_right_edge,
	left_face, right_face, geom) FROM STDIN;
1	1	1	1	1	1	-1	0	1	LINESTRING(0 0, 0 16, 16 16, 16 0, 0 0)
2	2	2	2	2	2	-2	1	2	LINESTRING(1 1, 1 15, 15 15, 15 1, 1 1)
3	3	3	3	3	3	-3	2	3	LINESTRING(2 4, 2 12, 14 12, 14 4, 2 4)
4	4	4	4	4	4	-4	0	4	LINESTRING(20 0, 20 16, 36 16, 36 0, 20 0)
5	5	5	5	5	5	-5	4	5	LINESTRING(21 1, 21 15, 35 15, 35 1, 21 1)
6	6	7	7	8	-7	8	5	6	LINESTRING(22 8, 22 12, 34 12, 34 8)
7	7	6	6	8	-6	-8	5	7	LINESTRING(34 8, 34 4, 22 4, 22 8)
8	6	7	7	6	7	6	6	7	LINESTRING(22 8, 34 8)
\.
SELECT 'nested_edge',
	ST_AsText(p),
	ST_Contains(topology.ST_GetFaceGeometry('nested', 1), p)
FROM (SELECT topology.PointOnFace('nested', 1) AS p) AS q;
SELECT 'nested_node',
	ST_AsText(p),
	ST_Contains(topology.ST_GetFaceGeometry('nested', 4), p)
FROM (SELECT topology.PointOnFace('nested', 4) AS p) AS q;
SELECT topology.DropTopology('nested');

-- Large 64-bit IDs (usesLargeIDs => true)
SELECT topology.CreateTopology('tt_large', 0, 0, false, 0, true) > 0;
COPY tt_large.face(face_id, mbr) FROM STDIN;
5000000001	POLYGON((0 0,0 10,10 10,10 0,0 0))
\.
COPY tt_large.node(node_id, geom) FROM STDIN;
5000000001	POINT(0 0)
\.
COPY tt_large.edge_data(
	edge_id, start_node, end_node,
	abs_next_left_edge, abs_next_right_edge,
	next_left_edge, next_right_edge,
	left_face, right_face, geom) FROM STDIN;
5000000001	5000000001	5000000001	5000000001	5000000001	5000000001	-5000000001	0	5000000001	LINESTRING(0 0, 0 10, 10 10, 10 0, 0 0)
\.
SELECT 'large_id',
	ST_AsText(p),
	ST_Contains(topology.ST_GetFaceGeometry('tt_large', 5000000001), p)
FROM (SELECT topology.PointOnFace('tt_large', 5000000001) AS p) AS q;
SELECT topology.DropTopology('tt_large');

-- Long, thin diagonal strip at 1e6 scale where double-precision cross products cancel
SELECT topology.CreateTopology('review415') > 0;
SELECT topology.TopoGeo_AddPolygon('review415',
	'POLYGON((1 1, 0 0, -1000000 -1000000, -1000000.0000000005 -999999.7500000003, 999999.9999999997 1000000.2499999995, 1000000 1000000, 1 1))'::geometry);
SELECT 'review415',
	ST_IsValid(g),
	(SELECT count(*) FROM topology.ValidateTopology('review415')),
	ST_ContainsProperly(g, topology.PointOnFace('review415', 1))
FROM (SELECT topology.ST_GetFaceGeometry('review415', 1) AS g) AS q;
SELECT topology.DropTopology('review415');

SELECT topology.CreateTopology('review415_mirror') > 0;
SELECT topology.TopoGeo_AddPolygon('review415_mirror',
	'POLYGON((-1 1, 0 0, 1000000 -1000000, 1000000.0000000005 -999999.7500000003, -999999.9999999997 1000000.2499999995, -1000000 1000000, -1 1))'::geometry);
SELECT 'review415_mirror',
	ST_IsValid(g),
	(SELECT count(*) FROM topology.ValidateTopology('review415_mirror')),
	ST_ContainsProperly(g, topology.PointOnFace('review415_mirror', 1))
FROM (SELECT topology.ST_GetFaceGeometry('review415_mirror', 1) AS g) AS q;
SELECT topology.DropTopology('review415_mirror');

SELECT topology.CreateTopology('review415_rev') > 0;
SELECT topology.TopoGeo_AddPolygon('review415_rev',
	ST_Reverse('POLYGON((1 1, 0 0, -1000000 -1000000, -1000000.0000000005 -999999.7500000003, 999999.9999999997 1000000.2499999995, 1000000 1000000, 1 1))'::geometry));
SELECT 'review415_rev',
	ST_IsValid(g),
	(SELECT count(*) FROM topology.ValidateTopology('review415_rev')),
	ST_ContainsProperly(g, topology.PointOnFace('review415_rev', 1))
FROM (SELECT topology.ST_GetFaceGeometry('review415_rev', 1) AS g) AS q;
SELECT topology.DropTopology('review415_rev');

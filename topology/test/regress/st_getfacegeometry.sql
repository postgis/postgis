set client_min_messages to WARNING;

SELECT topology.CreateTopology('tt') > 0;

COPY tt.face(face_id, mbr) FROM STDIN;
1	POLYGON((0 0,0 10,10 10,10 0,0 0))
2	POLYGON((2 2,2 8,8 8,8 2,2 2))
3	POLYGON((12 2,12 8,18 8,18 2,12 2))
5	POLYGON((20 0,20 10,30 10,30 0,20 0))
\.

COPY tt.node(node_id, geom) FROM STDIN;
1	POINT(2 2)
2	POINT(0 0)
3	POINT(12 2)
4	POINT(20 0)
5	POINT(20 10)
6	POINT(30 10)
7	POINT(30 0)
8	POINT(10 10)
9	POINT(10 0)
\.

COPY tt.edge_data(
	edge_id, start_node, end_node,
	abs_next_left_edge, abs_next_right_edge,
	next_left_edge, next_right_edge,
        left_face, right_face, geom) FROM STDIN;
1	1	1	1	1	1	-1	1	2	LINESTRING(2 2, 2  8,  8  8,  8 2, 2 2)
2	2	2	2	2	2	-2	0	1	LINESTRING(0 0, 0 10, 10 10, 10 0, 0 0)
3	3	3	3	3	3	-3	0	3	LINESTRING(12 2, 12 8, 18 8, 18 2, 12 2)
5	4	5	8	11	8	-11	5	5	LINESTRING(20 0, 20 10)
6	7	4	5	7	5	-7	5	0	LINESTRING(30 0, 20 0)
7	6	7	6	8	6	-8	5	0	LINESTRING(30 10, 30 0)
8	5	6	7	5	7	-5	5	0	LINESTRING(20 10, 30 10)
9	5	8	10	5	10	-5	0	0	LINESTRING(20 10, 10 10)
10	8	9	11	9	11	-9	0	0	LINESTRING(10 10, 10 0)
11	9	4	9	10	9	-10	0	0	LINESTRING(10 0, 20 0)
\.

-- F1 should have an hole !
-- See http://trac.osgeo.org/postgis/ticket/726
SELECT 'f1 (with hole)', ST_asText(topology.st_getfacegeometry('tt', 1));
SELECT 'f2 (fill hole)', ST_asText(topology.st_getfacegeometry('tt', 2));
SELECT 'f5 (bad labels)', ST_asText(topology.st_getfacegeometry('tt', 5));

-- Face with multiple holes
-- See https://trac.osgeo.org/postgis/ticket/4966
COPY tt.face(face_id, mbr) FROM STDIN;
10	POLYGON((40 0,40 10,50 10,50 0,40 0))
11	POLYGON((42 2,42 4,44 4,44 2,42 2))
12	POLYGON((46 6,46 8,48 8,48 6,46 6))
\.

COPY tt.node(node_id, geom) FROM STDIN;
10	POINT(40 0)
11	POINT(42 2)
12	POINT(46 6)
\.

COPY tt.edge_data(
	edge_id, start_node, end_node,
	abs_next_left_edge, abs_next_right_edge,
	next_left_edge, next_right_edge,
	left_face, right_face, geom) FROM STDIN;
20	10	10	20	20	20	-20	0	10	LINESTRING(40 0,40 10,50 10,50 0,40 0)
21	11	11	21	21	21	-21	10	11	LINESTRING(42 2,42 4,44 4,44 2,42 2)
22	12	12	22	22	22	-22	10	12	LINESTRING(46 6,46 8,48 8,48 6,46 6)
\.

SELECT 'f10 (two holes)', ST_AsText(topology.st_getfacegeometry('tt', 10));

-- Face with a hole larger than the surrounding annulus
-- See https://trac.osgeo.org/postgis/ticket/4966
COPY tt.face(face_id, mbr) FROM STDIN;
20	POLYGON((60 0,60 10,70 10,70 0,60 0))
21	POLYGON((60.5 0.5,60.5 9.5,69.5 9.5,69.5 0.5,60.5 0.5))
\.

COPY tt.node(node_id, geom) FROM STDIN;
20	POINT(60 0)
21	POINT(60.5 0.5)
\.

COPY tt.edge_data(
	edge_id, start_node, end_node,
	abs_next_left_edge, abs_next_right_edge,
	next_left_edge, next_right_edge,
	left_face, right_face, geom) FROM STDIN;
30	20	20	30	30	30	-30	0	20	LINESTRING(60 0,60 10,70 10,70 0,60 0)
31	21	21	31	31	31	-31	20	21	LINESTRING(60.5 0.5,60.5 9.5,69.5 9.5,69.5 0.5,60.5 0.5)
\.

SELECT 'f20 (large hole)', ST_AsText(topology.st_getfacegeometry('tt', 20));

-- Same-face bridge edges are interior linework, not boundary rings.
-- See https://trac.osgeo.org/postgis/ticket/4966
COPY tt.face(face_id, mbr) FROM STDIN;
30	POLYGON((80 0,80 10,90 10,90 0,80 0))
\.

COPY tt.node(node_id, geom) FROM STDIN;
30	POINT(80 0)
31	POINT(80 10)
32	POINT(90 0)
\.

COPY tt.edge_data(
	edge_id, start_node, end_node,
	abs_next_left_edge, abs_next_right_edge,
	next_left_edge, next_right_edge,
	left_face, right_face, geom) FROM STDIN;
40	30	30	40	40	40	-40	0	30	LINESTRING(80 0,80 10,90 10,90 0,80 0)
41	31	32	41	41	41	-41	30	30	LINESTRING(80 10,90 0)
\.

SELECT 'f30 (same-face bridge)', ST_AsText(topology.st_getfacegeometry('tt', 30));

-- Geometrically inconsistent links fall back to label-only polygonization.
COPY tt.face(face_id, mbr) FROM STDIN;
40	POLYGON((100 0,100 10,110 10,110 0,100 0))
\.

COPY tt.node(node_id, geom) FROM STDIN;
40	POINT(100 0)
41	POINT(110 0)
42	POINT(110 10)
43	POINT(100 10)
\.

COPY tt.edge_data(
	edge_id, start_node, end_node,
	abs_next_left_edge, abs_next_right_edge,
	next_left_edge, next_right_edge,
	left_face, right_face, geom) FROM STDIN;
50	40	41	52	53	52	-53	40	0	LINESTRING(100 0,110 0)
51	41	42	53	50	53	-50	40	0	LINESTRING(110 0,110 10)
52	42	43	51	50	51	-50	40	0	LINESTRING(110 10,100 10)
53	43	40	50	51	50	-51	40	0	LINESTRING(100 10,100 0)
\.

SELECT 'f40 (invalid linked order fallback)',
       ST_Equals(
           topology.st_getfacegeometry('tt', 40),
           'POLYGON((100 0,100 10,110 10,110 0,100 0))'::geometry
       );

-- Universal face has no geometry
-- See http://trac.osgeo.org/postgis/ticket/973
SELECT topology.st_getfacegeometry('tt', 0);

-- Null arguments
SELECT topology.st_getfacegeometry(null, 1);
SELECT topology.st_getfacegeometry('tt', null);

-- Invalid topology names
SELECT topology.st_getfacegeometry('NonExistent', 1);
SELECT topology.st_getfacegeometry('', 1);

-- Non-existent face
SELECT topology.st_getfacegeometry('tt', 666);

-- Face with partial rings
-- See https://trac.osgeo.org/postgis/ticket/4681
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
SELECT ST_AsText(topology.st_getfacegeometry('tt', 4));
SET client_min_messages TO WARNING;

SELECT topology.DropTopology('tt');

-- A hole touching the shell is a vertex in a single maximal edge ring, not a
-- self-intersecting polygon ring.
SELECT topology.CreateTopology('fg_touch_shell', 0, 0, false) > 0;
SELECT topology.TopoGeo_AddLineString(
    'fg_touch_shell', 'LINESTRING(0 0,10 0,10 10,0 10,0 0)'::geometry, 0);
SELECT topology.TopoGeo_AddLineString(
    'fg_touch_shell', 'LINESTRING(0 5,2 4,2 6,0 5)'::geometry, 0);
SELECT count(*) = 0 FROM topology.ValidateTopology('fg_touch_shell');
SELECT ST_IsValid(g), ST_NumInteriorRings(g), ST_Area(g)
FROM (SELECT topology.ST_GetFaceGeometry(
          'fg_touch_shell', topology.GetFaceByPoint('fg_touch_shell', 'POINT(8 5)', 0)) AS g) s;
SELECT topology.DropTopology('fg_touch_shell');

-- Two holes touching at one node must remain two valid interior rings.
SELECT topology.CreateTopology('fg_touch_holes', 0, 0, false) > 0;
SELECT topology.TopoGeo_AddLineString(
    'fg_touch_holes', 'LINESTRING(0 0,10 0,10 10,0 10,0 0)'::geometry, 0);
SELECT topology.TopoGeo_AddLineString(
    'fg_touch_holes', 'LINESTRING(3 4,5 5,3 6,3 4)'::geometry, 0);
SELECT topology.TopoGeo_AddLineString(
    'fg_touch_holes', 'LINESTRING(7 4,5 5,7 6,7 4)'::geometry, 0);
SELECT count(*) = 0 FROM topology.ValidateTopology('fg_touch_holes');
SELECT ST_IsValid(g), ST_NumInteriorRings(g), ST_Area(g)
FROM (SELECT topology.ST_GetFaceGeometry(
          'fg_touch_holes', topology.GetFaceByPoint('fg_touch_holes', 'POINT(1 1)', 0)) AS g) s;
SELECT topology.DropTopology('fg_touch_holes');

-- A lost face label does not remove an edge from the linked ring.
SELECT topology.CreateTopology('fg_lost_label', 0, 0, false) > 0;
SELECT topology.TopoGeo_AddLineString(
    'fg_lost_label', 'LINESTRING(0 0,10 0)'::geometry, 0);
SELECT topology.TopoGeo_AddLineString(
    'fg_lost_label', 'LINESTRING(10 0,5 10,0 0)'::geometry, 0);
CREATE TEMP TABLE fg_lost_face AS
SELECT topology.GetFaceByPoint('fg_lost_label', 'POINT(5 3)', 0) AS face_id;
UPDATE fg_lost_label.edge_data
   SET left_face = CASE WHEN left_face = (SELECT face_id FROM fg_lost_face) THEN 0 ELSE left_face END,
       right_face = CASE WHEN right_face = (SELECT face_id FROM fg_lost_face) THEN 0 ELSE right_face END
 WHERE edge_id = (SELECT edge_id FROM fg_lost_label.edge_data, fg_lost_face
                   WHERE left_face = face_id OR right_face = face_id
                   ORDER BY edge_id LIMIT 1);
SELECT ST_IsValid(g), ST_Area(g)
FROM (SELECT topology.ST_GetFaceGeometry('fg_lost_label', face_id) AS g FROM fg_lost_face) s;
DROP TABLE fg_lost_face;
SELECT topology.DropTopology('fg_lost_label');

-- A dangling same-face edge in the linked ring (with intact or lost shell label)
-- must preserve the face and any hole attached via a bridge.
SELECT topology.CreateTopology('fg_dangling', 0, 0, false) > 0;
SELECT topology.TopoGeo_AddLineString(
    'fg_dangling', 'LINESTRING(0 0,10 0,10 10,0 10,0 0)'::geometry, 0);
SELECT topology.TopoGeo_AddLineString(
    'fg_dangling', 'LINESTRING(5 0,5 3)'::geometry, 0);
SELECT count(*) = 0 FROM topology.ValidateTopology('fg_dangling');
CREATE TEMP TABLE fg_dangling_face AS
SELECT topology.GetFaceByPoint('fg_dangling', 'POINT(1 1)', 0) AS face_id;
SELECT 'dangle_intact', ST_IsValid(g), ST_NumInteriorRings(g), ST_Area(g)
FROM (SELECT topology.ST_GetFaceGeometry('fg_dangling', face_id) AS g FROM fg_dangling_face) s;
UPDATE fg_dangling.edge_data
   SET left_face = CASE WHEN left_face = (SELECT face_id FROM fg_dangling_face) THEN 0 ELSE left_face END,
       right_face = CASE WHEN right_face = (SELECT face_id FROM fg_dangling_face) THEN 0 ELSE right_face END
 WHERE edge_id = (SELECT edge_id FROM fg_dangling.edge_data, fg_dangling_face
                   WHERE left_face <> right_face
                     AND (left_face = face_id OR right_face = face_id)
                   ORDER BY edge_id LIMIT 1);
SELECT 'dangle_lost_label', ST_IsValid(g), ST_NumInteriorRings(g), ST_Area(g)
FROM (SELECT topology.ST_GetFaceGeometry('fg_dangling', face_id) AS g FROM fg_dangling_face) s;
DROP TABLE fg_dangling_face;
SELECT topology.DropTopology('fg_dangling');

SELECT topology.CreateTopology('fg_bridge_hole', 0, 0, false) > 0;
SELECT topology.TopoGeo_AddLineString(
    'fg_bridge_hole', 'LINESTRING(0 0,10 0,10 10,0 10,0 0)'::geometry, 0);
SELECT topology.TopoGeo_AddLineString(
    'fg_bridge_hole', 'LINESTRING(5 0,5 3)'::geometry, 0);
SELECT topology.TopoGeo_AddLineString(
    'fg_bridge_hole', 'LINESTRING(5 3,4 5,6 5,5 3)'::geometry, 0);
SELECT count(*) = 0 FROM topology.ValidateTopology('fg_bridge_hole');
CREATE TEMP TABLE fg_bridge_face AS
SELECT topology.GetFaceByPoint('fg_bridge_hole', 'POINT(1 1)', 0) AS face_id;
SELECT 'bridge_intact', ST_IsValid(g), ST_NumInteriorRings(g), ST_Area(g)
FROM (SELECT topology.ST_GetFaceGeometry('fg_bridge_hole', face_id) AS g FROM fg_bridge_face) s;
UPDATE fg_bridge_hole.edge_data
   SET left_face = CASE WHEN left_face = (SELECT face_id FROM fg_bridge_face) THEN 0 ELSE left_face END,
       right_face = CASE WHEN right_face = (SELECT face_id FROM fg_bridge_face) THEN 0 ELSE right_face END
 WHERE edge_id = (SELECT edge_id FROM fg_bridge_hole.edge_data, fg_bridge_face
                   WHERE left_face <> right_face
                     AND (left_face = face_id OR right_face = face_id)
                   ORDER BY edge_id LIMIT 1);
SELECT 'bridge_lost_label', ST_IsValid(g), ST_NumInteriorRings(g), ST_Area(g)
FROM (SELECT topology.ST_GetFaceGeometry('fg_bridge_hole', face_id) AS g FROM fg_bridge_face) s;
DROP TABLE fg_bridge_face;
SELECT topology.DropTopology('fg_bridge_hole');

-- Disjoint square with a corrupted outer face label must fall back to
-- polygonization instead of returning an invalid "Hole lies outside shell" polygon.
SELECT topology.CreateTopology('fg_disjoint_corrupt', 0, 0, false) > 0;
SELECT topology.TopoGeo_AddLineString(
    'fg_disjoint_corrupt', 'LINESTRING(0 0,10 0,10 10,0 10,0 0)'::geometry, 0);
SELECT topology.TopoGeo_AddLineString(
    'fg_disjoint_corrupt', 'LINESTRING(20 0,30 0)'::geometry, 0);
SELECT topology.TopoGeo_AddLineString(
    'fg_disjoint_corrupt', 'LINESTRING(30 0,30 10,20 10,20 0)'::geometry, 0);
SELECT count(*) = 0 FROM topology.ValidateTopology('fg_disjoint_corrupt');
CREATE TEMP TABLE fg_disjoint_faces AS
SELECT topology.GetFaceByPoint('fg_disjoint_corrupt', 'POINT(5 5)', 0) AS f1,
       topology.GetFaceByPoint('fg_disjoint_corrupt', 'POINT(25 5)', 0) AS f2;
UPDATE fg_disjoint_corrupt.edge_data
   SET left_face = CASE WHEN left_face = 0 THEN (SELECT f1 FROM fg_disjoint_faces) ELSE left_face END,
       right_face = CASE WHEN right_face = 0 THEN (SELECT f1 FROM fg_disjoint_faces) ELSE right_face END
 WHERE edge_id = (SELECT edge_id FROM fg_disjoint_corrupt.edge_data, fg_disjoint_faces
                   WHERE (left_face = f2 AND right_face = 0)
                      OR (right_face = f2 AND left_face = 0)
                   ORDER BY edge_id LIMIT 1);
SELECT 'disjoint_corrupt',
       ST_IsValid(g),
       ST_GeometryType(g),
       ST_Equals(g, 'MULTIPOLYGON(((0 0,0 10,10 10,10 0,0 0)),((20 0,20 10,30 10,30 0,20 0)))'::geometry)
FROM (SELECT topology.ST_GetFaceGeometry('fg_disjoint_corrupt', f1) AS g FROM fg_disjoint_faces) s;
DROP TABLE fg_disjoint_faces;
SELECT topology.DropTopology('fg_disjoint_corrupt');

-- Concave C-shaped shell whose bounding box covers a disjoint square inside
-- the bay with a corrupted outer face label must also fall back cleanly.
SELECT topology.CreateTopology('fg_concave_corrupt', 0, 0, false) > 0;
SELECT topology.TopoGeo_AddLineString(
    'fg_concave_corrupt',
    'LINESTRING(0 0,30 0,30 5,5 5,5 25,30 25,30 30,0 30,0 0)'::geometry, 0);
SELECT topology.TopoGeo_AddLineString(
    'fg_concave_corrupt', 'LINESTRING(10 10,20 10)'::geometry, 0);
SELECT topology.TopoGeo_AddLineString(
    'fg_concave_corrupt', 'LINESTRING(20 10,20 20,10 20,10 10)'::geometry, 0);
SELECT count(*) = 0 FROM topology.ValidateTopology('fg_concave_corrupt');
CREATE TEMP TABLE fg_concave_faces AS
SELECT topology.GetFaceByPoint('fg_concave_corrupt', 'POINT(2 2)', 0) AS f1,
       topology.GetFaceByPoint('fg_concave_corrupt', 'POINT(15 15)', 0) AS f2;
UPDATE fg_concave_corrupt.edge_data
   SET left_face = CASE WHEN left_face = 0 THEN (SELECT f1 FROM fg_concave_faces) ELSE left_face END,
       right_face = CASE WHEN right_face = 0 THEN (SELECT f1 FROM fg_concave_faces) ELSE right_face END
 WHERE edge_id = (SELECT edge_id FROM fg_concave_corrupt.edge_data, fg_concave_faces
                   WHERE (left_face = f2 AND right_face = 0)
                      OR (right_face = f2 AND left_face = 0)
                   ORDER BY edge_id LIMIT 1);
SELECT 'concave_corrupt',
       ST_IsValid(g),
       ST_GeometryType(g),
       ST_Equals(g, 'MULTIPOLYGON(((0 0,30 0,30 5,5 5,5 25,30 25,30 30,0 30,0 0)),((10 10,20 10,20 20,10 20,10 10)))'::geometry)
FROM (SELECT topology.ST_GetFaceGeometry('fg_concave_corrupt', f1) AS g FROM fg_concave_faces) s;
DROP TABLE fg_concave_faces;
SELECT topology.DropTopology('fg_concave_corrupt');

-- Same concave C-shaped shell with > 64 vertices (exercises GEOSPreparedGeometry path),
-- plus a valid hole inside the shell and a corrupted disjoint square in the bay.
SELECT topology.CreateTopology('fg_concave_geos_corrupt', 0, 0, false) > 0;
SELECT topology.TopoGeo_AddLineString(
    'fg_concave_geos_corrupt',
    ST_Segmentize('LINESTRING(0 0,30 0,30 5,5 5,5 25,30 25,30 30,0 30,0 0)'::geometry, 1), 0);
SELECT topology.TopoGeo_AddLineString(
    'fg_concave_geos_corrupt', 'LINESTRING(1 1,3 1,3 3,1 3,1 1)'::geometry, 0);
SELECT 'concave_geos_valid_hole',
       ST_IsValid(g),
       ST_NumInteriorRings(g),
       ST_Area(g)
FROM (SELECT topology.ST_GetFaceGeometry(
          'fg_concave_geos_corrupt',
          topology.GetFaceByPoint('fg_concave_geos_corrupt', 'POINT(2 15)', 0)) AS g) s;
SELECT topology.TopoGeo_AddLineString(
    'fg_concave_geos_corrupt', 'LINESTRING(10 10,20 10)'::geometry, 0);
SELECT topology.TopoGeo_AddLineString(
    'fg_concave_geos_corrupt', 'LINESTRING(20 10,20 20,10 20,10 10)'::geometry, 0);
CREATE TEMP TABLE fg_concave_geos_faces AS
SELECT topology.GetFaceByPoint('fg_concave_geos_corrupt', 'POINT(2 15)', 0) AS f1,
       topology.GetFaceByPoint('fg_concave_geos_corrupt', 'POINT(15 15)', 0) AS f2;
UPDATE fg_concave_geos_corrupt.edge_data
   SET left_face = CASE WHEN left_face = 0 THEN (SELECT f1 FROM fg_concave_geos_faces) ELSE left_face END,
       right_face = CASE WHEN right_face = 0 THEN (SELECT f1 FROM fg_concave_geos_faces) ELSE right_face END
 WHERE edge_id = (SELECT edge_id FROM fg_concave_geos_corrupt.edge_data, fg_concave_geos_faces
                   WHERE (left_face = f2 AND right_face = 0)
                      OR (right_face = f2 AND left_face = 0)
                   ORDER BY edge_id LIMIT 1);
SELECT 'concave_geos_corrupt',
       ST_IsValid(g),
       ST_GeometryType(g),
       ST_NumGeometries(g),
       ST_Area(g)
FROM (SELECT topology.ST_GetFaceGeometry('fg_concave_geos_corrupt', f1) AS g FROM fg_concave_geos_faces) s;
DROP TABLE fg_concave_geos_faces;
SELECT topology.DropTopology('fg_concave_geos_corrupt');

-- Nested squares (sides 10, 6, 2) with a corrupted inner hole right_face
-- must fall back to polygonization instead of returning an invalid polygon
-- with nested holes.
SELECT topology.CreateTopology('fg_nested_holes_corrupt', 0, 0, false) > 0;
SELECT topology.TopoGeo_AddLineString(
    'fg_nested_holes_corrupt', 'LINESTRING(0 0,10 0,10 10,0 10,0 0)'::geometry, 0);
SELECT topology.TopoGeo_AddLineString(
    'fg_nested_holes_corrupt', 'LINESTRING(2 2,8 2,8 8,2 8,2 2)'::geometry, 0);
SELECT topology.TopoGeo_AddLineString(
    'fg_nested_holes_corrupt', 'LINESTRING(4 4,6 4,6 6,4 6,4 4)'::geometry, 0);
SELECT count(*) = 0 FROM topology.ValidateTopology('fg_nested_holes_corrupt');
CREATE TEMP TABLE fg_nested_faces AS
SELECT topology.GetFaceByPoint('fg_nested_holes_corrupt', 'POINT(1 1)', 0) AS f1,
       topology.GetFaceByPoint('fg_nested_holes_corrupt', 'POINT(3 3)', 0) AS f2,
       topology.GetFaceByPoint('fg_nested_holes_corrupt', 'POINT(5 5)', 0) AS f3;
UPDATE fg_nested_holes_corrupt.edge_data
   SET right_face = (SELECT f1 FROM fg_nested_faces)
 WHERE left_face = (SELECT f3 FROM fg_nested_faces)
   AND right_face = (SELECT f2 FROM fg_nested_faces);
SELECT 'nested_holes_corrupt',
       ST_IsValid(g),
       ST_GeometryType(g),
       ST_Area(g)
FROM (SELECT topology.ST_GetFaceGeometry('fg_nested_holes_corrupt', f1) AS g FROM fg_nested_faces) s;
DROP TABLE fg_nested_faces;
SELECT topology.DropTopology('fg_nested_holes_corrupt');

-- Valid sibling holes touching at one isolated vertex must stay accepted.
SELECT topology.CreateTopology('fg_touch_holes_diag', 0, 0, false) > 0;
SELECT topology.TopoGeo_AddLineString(
    'fg_touch_holes_diag', 'LINESTRING(0 0,10 0,10 10,0 10,0 0)'::geometry, 0);
SELECT topology.TopoGeo_AddLineString(
    'fg_touch_holes_diag', 'LINESTRING(2 2,4 2,4 4,2 4,2 2)'::geometry, 0);
SELECT topology.TopoGeo_AddLineString(
    'fg_touch_holes_diag', 'LINESTRING(4 4,6 4,6 6,4 6,4 4)'::geometry, 0);
SELECT count(*) = 0 FROM topology.ValidateTopology('fg_touch_holes_diag');
SELECT 'touch_holes_diag',
       ST_IsValid(g),
       ST_NumInteriorRings(g),
       ST_Area(g)
FROM (SELECT topology.ST_GetFaceGeometry(
          'fg_touch_holes_diag', topology.GetFaceByPoint('fg_touch_holes_diag', 'POINT(1 1)', 0)) AS g) s;
SELECT topology.DropTopology('fg_touch_holes_diag');

-- Two diamond holes touching at (5,5) and touching opposite shell sides at
-- (5,0) and (5,10) disconnect the face interior and must fall back cleanly.
SELECT topology.CreateTopology('fg_touch_diamonds_pinch', 0, 0, false) > 0;
SELECT topology.TopoGeo_AddLineString(
    'fg_touch_diamonds_pinch', 'LINESTRING(0 0,10 0,10 10,0 10,0 0)'::geometry, 0);
SELECT topology.TopoGeo_AddLineString(
    'fg_touch_diamonds_pinch', 'LINESTRING(5 0,7 2.5,5 5,3 2.5,5 0)'::geometry, 0);
SELECT topology.TopoGeo_AddLineString(
    'fg_touch_diamonds_pinch', 'LINESTRING(5 5,7 7.5,5 10,3 7.5,5 5)'::geometry, 0);
UPDATE fg_touch_diamonds_pinch.edge_data SET left_face = 1 WHERE left_face = 3;
UPDATE fg_touch_diamonds_pinch.edge_data SET right_face = 1 WHERE right_face = 3;
UPDATE fg_touch_diamonds_pinch.edge_data SET next_left_edge = 2, abs_next_left_edge = 2 WHERE edge_id = 1;
UPDATE fg_touch_diamonds_pinch.edge_data SET next_left_edge = 5, abs_next_left_edge = 5 WHERE edge_id = 2;
UPDATE fg_touch_diamonds_pinch.edge_data SET next_left_edge = 1, abs_next_left_edge = 1 WHERE edge_id = 5;
UPDATE fg_touch_diamonds_pinch.edge_data SET next_right_edge = -4, abs_next_right_edge = 4 WHERE edge_id = 3;
UPDATE fg_touch_diamonds_pinch.edge_data SET next_right_edge = -3, abs_next_right_edge = 3 WHERE edge_id = 4;
UPDATE fg_touch_diamonds_pinch.edge_data SET next_right_edge = -7, abs_next_right_edge = 7 WHERE edge_id = 6;
UPDATE fg_touch_diamonds_pinch.edge_data SET next_right_edge = -6, abs_next_right_edge = 6 WHERE edge_id = 7;
SELECT 'touch_diamonds_pinch', ST_IsValid(topology.ST_GetFaceGeometry('fg_touch_diamonds_pinch', 1));
SELECT topology.DropTopology('fg_touch_diamonds_pinch');

-- Single hole touching shell at two opposite vertices disconnects the face
-- interior and must fall back cleanly.
SELECT topology.CreateTopology('fg_hole_touch_shell_twice', 0, 0, false) > 0;
SELECT topology.TopoGeo_AddLineString(
    'fg_hole_touch_shell_twice', 'LINESTRING(0 0,10 0,10 10,0 10,0 0)'::geometry, 0);
SELECT topology.TopoGeo_AddLineString(
    'fg_hole_touch_shell_twice', 'LINESTRING(5 0,2 5,5 10,8 5,5 0)'::geometry, 0);
UPDATE fg_hole_touch_shell_twice.edge_data SET left_face = 2 WHERE left_face = 3;
UPDATE fg_hole_touch_shell_twice.edge_data SET next_left_edge = 2, abs_next_left_edge = 2 WHERE edge_id = 1;
UPDATE fg_hole_touch_shell_twice.edge_data SET next_left_edge = 3, abs_next_left_edge = 3 WHERE edge_id = 2;
UPDATE fg_hole_touch_shell_twice.edge_data SET next_left_edge = 1, abs_next_left_edge = 1 WHERE edge_id = 3;
UPDATE fg_hole_touch_shell_twice.edge_data SET next_left_edge = 5, abs_next_left_edge = 5 WHERE edge_id = 4;
UPDATE fg_hole_touch_shell_twice.edge_data SET next_left_edge = 4, abs_next_left_edge = 4 WHERE edge_id = 5;
SELECT 'hole_touch_shell_twice', ST_IsValid(topology.ST_GetFaceGeometry('fg_hole_touch_shell_twice', 2));
SELECT topology.DropTopology('fg_hole_touch_shell_twice');

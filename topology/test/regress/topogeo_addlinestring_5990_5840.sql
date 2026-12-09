-- Tickets #5990 and #5840: lockstep shorter-ring face splitting,
-- universe/MBR-skip fast paths, constant-face batch edge updates,
-- and TopoGeometry / ST_AddEdgeModFace preservation.
SET client_min_messages TO WARNING;

SELECT topology.CreateTopology('t5990_5840') > 0;

-- Build a 12-edge outer polygon (face 1) in universe (face 0)
SELECT NULL FROM topology.TopoGeo_AddLineString('t5990_5840',
  'LINESTRING(0 0, 10 0, 20 0, 30 0, 40 0, 50 0, 50 10, 40 10, 30 10, 20 10, 10 10, 0 10, 0 0)');
-- Split boundary at intermediate vertices to create a multi-edge outer ring
SELECT NULL FROM topology.TopoGeo_AddLineString('t5990_5840', 'LINESTRING(10 0, 10 -1, 10 0)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t5990_5840', 'LINESTRING(20 0, 20 -1, 20 0)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t5990_5840', 'LINESTRING(30 0, 30 -1, 30 0)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t5990_5840', 'LINESTRING(40 0, 40 -1, 40 0)');

-- Create a TopoGeometry covering face 1 before splitting
CREATE TABLE t5990_5840.poly_feat (id int, geom geometry);
SELECT topology.AddTopoGeometryColumn('t5990_5840', 't5990_5840', 'poly_feat', 'tg', 'POLYGON') > 0;
INSERT INTO t5990_5840.poly_feat (id, tg)
VALUES (1, topology.CreateTopoGeom('t5990_5840', 3, 1, '{{1,3}}'));
UPDATE t5990_5840.poly_feat SET geom = tg::geometry;

-- 1. Universe split (face == 0): carve a small sliver outside face 1
--    (both orientations: sliver on right vs sliver on left)
SELECT '#u1', count(*) FROM topology.TopoGeo_AddLineString('t5990_5840',
  'LINESTRING(10 10, 15 12, 20 10)');
SELECT '#u2', count(*) FROM topology.TopoGeo_AddLineString('t5990_5840',
  'LINESTRING(30 10, 25 12, 20 10)');

-- 2. Asymmetric split inside face 1 touching oldface MBR boundary (ymax=10):
--    shorter ring (sliver) must receive the new face_id, keeping face 1 on the larger ring.
SELECT '#f_inside', count(*) FROM topology.TopoGeo_AddLineString('t5990_5840',
  'LINESTRING(20 10, 25 8, 30 10)');
SELECT '#f_inside_face1_largest',
  (SELECT ST_Area(topology.ST_GetFaceGeometry('t5990_5840', 1)) > 400);

-- 3. Asymmetric split inside face 1 touching oldface MBR boundary (xmin=0):
--    create a sliver along the left boundary so face 1 MBR must update accurately.
SELECT '#f_boundary', count(*) FROM topology.TopoGeo_AddLineString('t5990_5840',
  'LINESTRING(0 10, 2 5, 0 0)');

-- Verify all face MBRs match actual face geometry envelopes
SELECT '#mbr_mismatch', count(*)
FROM t5990_5840.face
WHERE face_id > 0
  AND NOT ST_Equals(mbr, ST_Envelope(topology.ST_GetFaceGeometry('t5990_5840', face_id)));

-- Verify TopoGeometry remains identical after face splits
SELECT '#topogeom_preserved', ST_Equals(tg::geometry, geom)
FROM t5990_5840.poly_feat WHERE id = 1;

-- 4. Multi-edge constant-face update inside a face + ValidateTopology
SELECT '#multi_edge_split', count(*) FROM topology.TopoGeo_AddLineString('t5990_5840',
  'LINESTRING(10 0, 15 2, 25 2, 30 0)');

SELECT '#valid', count(*) FROM topology.ValidateTopology('t5990_5840');

-- 5. Preserve ST_AddEdgeModFace SQL/MM left-side new-face behavior on asymmetric split
SELECT topology.CreateTopology('t5990_sqlmm') > 0;
SELECT NULL FROM topology.ST_AddIsoNode('t5990_sqlmm', 0, 'POINT(0 0)');
SELECT NULL FROM topology.ST_AddIsoNode('t5990_sqlmm', 0, 'POINT(10 0)');
SELECT NULL FROM topology.ST_AddIsoNode('t5990_sqlmm', 0, 'POINT(10 10)');
SELECT NULL FROM topology.ST_AddIsoNode('t5990_sqlmm', 0, 'POINT(0 10)');
SELECT NULL FROM topology.ST_AddEdgeModFace('t5990_sqlmm', 1, 2, 'LINESTRING(0 0, 10 0)');
SELECT NULL FROM topology.ST_AddEdgeModFace('t5990_sqlmm', 2, 3, 'LINESTRING(10 0, 10 10)');
SELECT NULL FROM topology.ST_AddEdgeModFace('t5990_sqlmm', 3, 4, 'LINESTRING(10 10, 0 10)');
-- Closing edge 4 creates face 1 on left side (CCW)
SELECT NULL FROM topology.ST_AddEdgeModFace('t5990_sqlmm', 4, 1, 'LINESTRING(0 10, 0 0)');
-- Split edge 3 at (2,10) -> node 5
SELECT NULL FROM topology.ST_ModEdgeSplit('t5990_sqlmm', 3, 'POINT(2 10)');
-- Edge 6 (5->2) has 3 edges on left (face 2) and 4 edges on right (face 1).
-- Split edge 1 at (5,0) -> node 6; edge 8 (6->5) has 4 edges on left (+8,+5,+4,+1)
-- and 3 edges on right (-8,+7,-6). SQL/MM must still assign new face 3 to left_face.
SELECT NULL FROM topology.ST_AddEdgeModFace('t5990_sqlmm', 5, 2, 'LINESTRING(2 10, 10 0)');
SELECT NULL FROM topology.ST_ModEdgeSplit('t5990_sqlmm', 1, 'POINT(5 0)');
SELECT NULL FROM topology.ST_AddEdgeModFace('t5990_sqlmm', 6, 5, 'LINESTRING(5 0, 2 10)');
SELECT '#sqlmm_left_face', left_face, right_face
FROM t5990_sqlmm.edge WHERE edge_id = 8;
SELECT '#sqlmm_valid', count(*) FROM topology.ValidateTopology('t5990_sqlmm');

-- 6. Strictly-interior cut across a concave face (new edge and new face bboxes
--    lie strictly inside old face MBR, not touching xmin/xmax/ymin/ymax)
SELECT topology.CreateTopology('t5990_concave') > 0;
SELECT NULL FROM topology.TopoGeo_AddLineString('t5990_concave',
  'LINESTRING(0 0, 20 0, 20 20, 16 20, 12 12, 8 16, 4 12, 0 20, 0 0)');
SELECT NULL FROM topology.TopoGeo_AddPoint('t5990_concave', 'POINT(5 0)');
SELECT NULL FROM topology.TopoGeo_AddPoint('t5990_concave', 'POINT(10 0)');
SELECT NULL FROM topology.TopoGeo_AddPoint('t5990_concave', 'POINT(15 0)');
SELECT '#concave_strict_cut', count(*) FROM topology.TopoGeo_AddLineString('t5990_concave',
  'LINESTRING(4 12, 8 10, 12 12)');
SELECT '#concave_strict_bboxes',
  ST_XMin(e.geom) > ST_XMin(f1.mbr) AND ST_XMax(e.geom) < ST_XMax(f1.mbr)
  AND ST_YMin(e.geom) > ST_YMin(f1.mbr) AND ST_YMax(e.geom) < ST_YMax(f1.mbr),
  ST_XMin(f2.mbr) > ST_XMin(f1.mbr) AND ST_XMax(f2.mbr) < ST_XMax(f1.mbr)
  AND ST_YMin(f2.mbr) > ST_YMin(f1.mbr) AND ST_YMax(f2.mbr) < ST_YMax(f1.mbr)
FROM t5990_concave.edge e, t5990_concave.face f1, t5990_concave.face f2
WHERE ST_Equals(e.geom, 'LINESTRING(4 12, 8 10, 12 12)')
  AND f1.face_id = 1 AND f2.face_id = 2;
SELECT '#concave_edge', edge_id, left_face, right_face, ST_AsText(geom)
FROM t5990_concave.edge
WHERE left_face = 2 OR right_face = 2
ORDER BY edge_id;
SELECT '#concave_faces', face_id, ST_Area(topology.ST_GetFaceGeometry('t5990_concave', face_id)),
  ST_Equals(mbr, ST_Envelope(topology.ST_GetFaceGeometry('t5990_concave', face_id)))
FROM t5990_concave.face
WHERE face_id > 0
ORDER BY face_id;
SELECT '#concave_newface_geom',
  ST_Equals(topology.ST_GetFaceGeometry('t5990_concave', 2),
    'POLYGON((4 12, 8 10, 12 12, 8 16, 4 12))');
SELECT '#concave_valid', count(*) FROM topology.ValidateTopology('t5990_concave');

SELECT topology.DropTopology('t5990_concave');
SELECT topology.DropTopology('t5990_sqlmm');
SELECT topology.DropTopology('t5990_5840');

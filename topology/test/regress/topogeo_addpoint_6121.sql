-- Ticket #6121: Adding a point within tolerance of multiple segments of an edge
-- must snap and split all qualifying segments cleanly.
SET client_min_messages TO WARNING;

-- Case 1: Narrow V-shape (2 segments) -> Y-shaped 3-edge topology
SELECT topology.CreateTopology('t6121_v', 0, 0) > 0;
SELECT topology.TopoGeo_AddLineString('t6121_v', 'LINESTRING(0 0, 10 0.2, 0 0.4)', 0) > 0;
SELECT 'v_addpt', topology.TopoGeo_AddPoint('t6121_v', 'POINT(5 0.2)', 0.5) > 0;
SELECT 'v_counts',
  (SELECT count(*) FROM t6121_v.node),
  (SELECT count(*) FROM t6121_v.edge_data),
  (SELECT count(*) FROM t6121_v.face);
SELECT 'v_val', count(*) FROM topology.ValidateTopology('t6121_v');
SELECT topology.DropTopology('t6121_v') IS NOT NULL;

-- Case 2: U-shape (3 segments) -> closed loop + bounded face split
SELECT topology.CreateTopology('t6121_u', 0, 0) > 0;
SELECT topology.TopoGeo_AddLineString('t6121_u', 'LINESTRING(0 0, 10 0, 10 0.4, 0 0.4)', 0) > 0;
SELECT 'u_addpt', topology.TopoGeo_AddPoint('t6121_u', 'POINT(5 0.2)', 0.5) > 0;
SELECT 'u_counts',
  (SELECT count(*) FROM t6121_u.node),
  (SELECT count(*) FROM t6121_u.edge_data),
  (SELECT count(*) FROM t6121_u.face);
SELECT 'u_val', count(*) FROM topology.ValidateTopology('t6121_u');
SELECT topology.DropTopology('t6121_u') IS NOT NULL;

-- Case 3: W-shape (4 segments) -> 5-edge star at junction
SELECT topology.CreateTopology('t6121_w', 0, 0) > 0;
SELECT topology.TopoGeo_AddLineString('t6121_w', 'LINESTRING(0 0, 10 0.1, 0 0.2, 10 0.3, 0 0.4)', 0) > 0;
SELECT 'w_addpt', topology.TopoGeo_AddPoint('t6121_w', 'POINT(5 0.2)', 0.5) > 0;
SELECT 'w_counts',
  (SELECT count(*) FROM t6121_w.node),
  (SELECT count(*) FROM t6121_w.edge_data),
  (SELECT count(*) FROM t6121_w.face);
SELECT 'w_val', count(*) FROM topology.ValidateTopology('t6121_w');
SELECT topology.DropTopology('t6121_w') IS NOT NULL;

-- Case 4: Closed ring edge, point collinear on one segment and within tol of another
SELECT topology.CreateTopology('t6121_ring', 0, 0) > 0;
SELECT topology.TopoGeo_AddLineString('t6121_ring', 'LINESTRING(0 0, 10 0.1, 10 0.3, 0 0)', 0) > 0;
SELECT 'ring_addpt', topology.TopoGeo_AddPoint('t6121_ring', 'POINT(5 0.15)', 0.5) > 0;
SELECT 'ring_counts',
  (SELECT count(*) FROM t6121_ring.node),
  (SELECT count(*) FROM t6121_ring.edge_data),
  (SELECT count(*) FROM t6121_ring.face);
SELECT 'ring_val', count(*) FROM topology.ValidateTopology('t6121_ring');
SELECT topology.DropTopology('t6121_ring') IS NOT NULL;

-- Case 5: V-shape inside polygon face + TopoGeometries + signed spur traversals
SELECT topology.CreateTopology('t6121_tg', 0, 0) > 0;
CREATE TABLE t6121_feat (id int);
SELECT topology.AddTopoGeometryColumn('t6121_tg', 'public', 't6121_feat', 'tg_line', 'LINE') > 0;
SELECT topology.AddTopoGeometryColumn('t6121_tg', 'public', 't6121_feat', 'tg_area', 'POLYGON') > 0;
SELECT topology.TopoGeo_AddLineString('t6121_tg', 'LINESTRING(0 0, 10 0.2, 0 0.4)', 0) > 0;
SELECT count(*) > 0 FROM topology.TopoGeo_AddPolygon('t6121_tg', 'POLYGON((-5 -5, 15 -5, 15 5, -5 5, -5 -5))', 0);
INSERT INTO t6121_feat (id, tg_line, tg_area)
VALUES (1,
  topology.toTopoGeom('LINESTRING(0 0, 10 0.2, 0 0.4)', 't6121_tg', 1),
  topology.toTopoGeom('POLYGON((-5 -5, 15 -5, 15 5, -5 5, -5 -5))', 't6121_tg', 2)
);
SELECT 'tg_addpt', topology.TopoGeo_AddPoint('t6121_tg', 'POINT(5 0.2)', 0.5) > 0;
SELECT 'tg_preserved',
  ST_Equals(tg_area::geometry, 'POLYGON((-5 -5, 15 -5, 15 5, -5 5, -5 -5))'::geometry),
  ST_HausdorffDistance(tg_line::geometry, 'LINESTRING(0 0, 10 0.2, 0 0.4)'::geometry) <= 0.5
FROM t6121_feat;
SELECT 'tg_spur_signs', count(*) FILTER (WHERE r.element_id < 0), count(*) FILTER (WHERE r.element_id > 0)
FROM t6121_feat f JOIN t6121_tg.relation r ON r.topogeo_id = (f.tg_line).id
JOIN t6121_tg.edge_data e ON abs(r.element_id) = e.edge_id
WHERE ST_Equals(ST_StartPoint(e.geom), 'POINT(10 0.2)'::geometry)
   OR ST_Equals(ST_EndPoint(e.geom), 'POINT(10 0.2)'::geometry);
SELECT 'tg_val', count(*) FROM topology.ValidateTopology('t6121_tg');
DROP TABLE t6121_feat;
SELECT topology.DropTopology('t6121_tg') IS NOT NULL;

-- Case 6: 3D V-shape preserves explicit point Z at junction
SELECT topology.CreateTopology('t6121_3d', 0, 0, true) > 0;
SELECT topology.TopoGeo_AddLineString('t6121_3d', 'LINESTRING Z (0 0 1, 10 0.2 2, 0 0.4 3)', 0) > 0;
SELECT '3d_addpt', topology.TopoGeo_AddPoint('t6121_3d', 'POINT Z (5 0.2 9)', 0.5) > 0;
SELECT '3d_z',
  (SELECT count(*) FROM t6121_3d.edge_data),
  (SELECT count(*) FROM t6121_3d.node WHERE ST_Z(geom) = 9);
SELECT '3d_val', count(*) FROM topology.ValidateTopology('t6121_3d');
SELECT topology.DropTopology('t6121_3d') IS NOT NULL;

-- Case 7: TopoGeo_AddLineString endpoint landing within tolerance of both V-shape segments
SELECT topology.CreateTopology('t6121_line', 0, 0) > 0;
SELECT topology.TopoGeo_AddLineString('t6121_line', 'LINESTRING(0 0, 10 0.2, 0 0.4)', 0) > 0;
SELECT count(*) > 0 FROM topology.TopoGeo_AddLineString('t6121_line', 'LINESTRING(5 -1, 5 0.2)', 0.5);
SELECT 'line_counts',
  (SELECT count(*) FROM t6121_line.node),
  (SELECT count(*) FROM t6121_line.edge_data);
SELECT 'line_val', count(*) FROM topology.ValidateTopology('t6121_line');
SELECT topology.DropTopology('t6121_line') IS NOT NULL;

-- Case 8: Bend inside tolerance stays one visit without short spur edges
SELECT topology.CreateTopology('t6121_bend', 0, 0) > 0;
SELECT topology.TopoGeo_AddLineString('t6121_bend', 'LINESTRING(-10 0, 0 -0.01, 10 0)', 0) > 0;
SELECT topology.TopoGeo_AddPoint('t6121_bend', 'POINT(0 0)', 0.8) AS bend_node \gset
SELECT 'bend_edges', count(*), bool_and(ST_Length(geom) > 0.8)
FROM t6121_bend.edge_data WHERE :bend_node IN (start_node, end_node);
SELECT 'bend_val', count(*) FROM topology.ValidateTopology('t6121_bend');
SELECT topology.DropTopology('t6121_bend') IS NOT NULL;

-- Case 9: TopoGeo_AddLineStringDetails on U-shape reports only live edges after healing temp split nodes
SELECT topology.CreateTopology('t6121_details', 0, 0) > 0;
SELECT topology.TopoGeo_AddLineString('t6121_details', 'LINESTRING(0 -3, 3 0, 10 0, 10 0.4, 3 0.4, 0 3)', 0) > 0;
CREATE TEMP TABLE t6121_d AS
  SELECT * FROM topology.TopoGeo_AddLineStringDetails('t6121_details', 'LINESTRING(1 0.2, 5 0.2)', 0.5);
SELECT 'details_live',
  count(*) > 0,
  bool_and(EXISTS (SELECT 1 FROM t6121_details.edge_data e WHERE e.edge_id = d.edge)),
  (SELECT count(*) FROM t6121_details.face)
FROM t6121_d d
WHERE d.edge IS NOT NULL;
DROP TABLE t6121_d;
SELECT 'details_val', count(*) FROM topology.ValidateTopology('t6121_details');
SELECT topology.DropTopology('t6121_details') IS NOT NULL;

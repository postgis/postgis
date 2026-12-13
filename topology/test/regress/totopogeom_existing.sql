\set VERBOSITY terse
SET client_min_messages TO WARNING;

SELECT 'topology', CreateTopology('tt_existing', 0, 0.1) > 0;
CREATE TABLE tt_existing.feature();
SELECT 'layer', AddTopoGeometryColumn('tt_existing', 'tt_existing', 'feature', 'tg', 'GEOMETRY');
SELECT 'edge', TopoGeo_AddLineString('tt_existing', 'LINESTRING(0 0,10 0)'::geometry, 0);
SELECT 'edge', TopoGeo_AddLineString('tt_existing', 'LINESTRING(10 0,20 0)'::geometry, 0);
SELECT 'face', TopoGeo_AddPolygon('tt_existing', 'POLYGON((0 10,10 10,10 20,0 20,0 10))'::geometry, 0);

CREATE TEMP VIEW primitive_state AS
SELECT jsonb_build_array(
  (SELECT jsonb_agg(n ORDER BY node_id) FROM tt_existing.node AS n),
  (SELECT jsonb_agg(e ORDER BY edge_id) FROM tt_existing.edge_data AS e),
  (SELECT jsonb_agg(f ORDER BY face_id) FROM tt_existing.face AS f),
  (SELECT jsonb_build_array(last_value, is_called) FROM tt_existing.node_node_id_seq AS s),
  (SELECT jsonb_build_array(last_value, is_called) FROM tt_existing.edge_data_edge_id_seq AS s),
  (SELECT jsonb_build_array(last_value, is_called) FROM tt_existing.face_face_id_seq AS s)
) AS contents;
CREATE TEMP TABLE original_primitives AS SELECT contents FROM primitive_state;
CREATE TEMP TABLE reused(label text, tg topology.TopoGeometry);

-- Use automatic tolerance for the point and explicit tolerance for the line.
SELECT 'snapped point', ST_Equals(toTopoGeom('POINT(0.05 0)'::geometry,
  'tt_existing', 1, -1, false)::geometry, 'POINT(0 0)'::geometry);
INSERT INTO reused VALUES ('reversed edges',
  toTopoGeom('LINESTRING(20 0.05,0 0.05)'::geometry, 'tt_existing', 1, 0.1, false));
SELECT label, GetTopoGeomElementArray(tg, true)
FROM reused WHERE label = 'reversed edges';
SELECT 'face reused', ST_Equals(toTopoGeom('POLYGON((0 10,10 10,10 20,0 20,0 10))'::geometry,
  'tt_existing', 1, 0, false)::geometry, 'POLYGON((0 10,10 10,10 20,0 20,0 10))'::geometry);
INSERT INTO reused VALUES ('collection with duplicate point',
  toTopoGeom('GEOMETRYCOLLECTION(POINT(0 0), POINT(0 0), LINESTRING(0 0,20 0))'::geometry,
    'tt_existing', 1, 0, false));
SELECT label, GetTopoGeomElementArray(tg, true)
FROM reused WHERE label = 'collection with duplicate point';
SELECT 'empty', ST_IsEmpty(toTopoGeom('LINESTRING EMPTY'::geometry,
  'tt_existing', 1, 0, false)::geometry);
-- Reuse follows the ordinary snap rule and returns the same represented line.
SELECT 'snap matches ordinary conversion', ST_Equals(
  toTopoGeom('LINESTRING(0.05 0,19.95 0)'::geometry, 'tt_existing', 1, 0.1, false)::geometry,
  toTopoGeom('LINESTRING(0.05 0,19.95 0)'::geometry, 'tt_existing', 1, 0.1, true)::geometry);
SELECT 'primitives unchanged on success', p.contents = o.contents
FROM primitive_state p CROSS JOIN original_primitives o;

CREATE TEMP VIEW membership_state AS
SELECT jsonb_build_array(
  (SELECT jsonb_agg(r ORDER BY layer_id, topogeo_id, element_type, element_id) FROM tt_existing.relation AS r),
  (SELECT jsonb_build_array(last_value, is_called) FROM tt_existing.topogeo_s_1 AS s)
) AS contents;
CREATE TEMP TABLE original_membership AS SELECT contents FROM membership_state;

-- Reject an edge split, a new edge between existing nodes, an off-edge
-- repair, a collapsed line, a missing face and a late mismatch in a collection.
SELECT toTopoGeom('POINT(0.05 0)'::geometry, 'tt_existing', 1, 0, false);
SELECT toTopoGeom('POINT(5 0)'::geometry, 'tt_existing', 1, 0, false);
SELECT toTopoGeom('LINESTRING(2 0,8 0)'::geometry, 'tt_existing', 1, 0, false);
SELECT toTopoGeom('LINESTRING(0 0,0 10)'::geometry, 'tt_existing', 1, 0, false);
SELECT toTopoGeom('LINESTRING(0 0,4 0.01,10 0)'::geometry, 'tt_existing', 1, 0.1, false);
SELECT toTopoGeom('LINESTRING(0 0,0 0.01)'::geometry, 'tt_existing', 1, 0.1, false);
SELECT toTopoGeom('POLYGON((0 10,10 10,10 11,0 11,0 10))'::geometry,
  'tt_existing', 1, 0, false);
SELECT toTopoGeom('GEOMETRYCOLLECTION(POINT(0 0), POINT(98 99))'::geometry,
  'tt_existing', 1, 0, false);

SELECT 'primitives unchanged on error', p.contents = o.contents
FROM primitive_state p CROSS JOIN original_primitives o;
SELECT 'memberships and IDs unchanged on error', m.contents = o.contents
FROM membership_state m CROSS JOIN original_membership o;

WITH t AS MATERIALIZED (
  SELECT toTopoGeom('POINT(98 99)'::geometry, 'tt_existing', 1, 0, true) AS tg
)
SELECT 'explicit true adds a node', ST_Equals(tg::geometry, 'POINT(98 99)'::geometry)
FROM t;
WITH t AS MATERIALIZED (
  SELECT toTopoGeom('POINT(5 0)'::geometry, 'tt_existing', 1) AS tg
)
SELECT 'default splits the edge', ST_Equals(tg::geometry, 'POINT(5 0)'::geometry)
FROM t;
SELECT 'edges meeting at new node', count(*) FROM tt_existing.edge_data
WHERE ST_Intersects(geom, 'POINT(5 0)'::geometry);

DROP TABLE reused;
DROP VIEW membership_state;
DROP VIEW primitive_state;
DROP TABLE tt_existing.feature;
SELECT DropTopology('tt_existing');

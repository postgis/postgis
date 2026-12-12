\set VERBOSITY terse
set client_min_messages to ERROR;

\i :top_builddir/topology/test/load_topology.sql

-- Invalid calls
SELECT 'invalid', TopoGeo_addPoint('city_data', 'LINESTRING(36 26, 38 30)');
SELECT 'invalid', TopoGeo_addPoint('city_data', 'MULTIPOINT((36 26))');
SELECT 'invalid', TopoGeo_addPoint('invalid', 'POINT(36 26)');
-- See #4722
SELECT 'invalid', TopoGeo_addPoint(null::varchar, null::geometry, null::float8);
SELECT 'invalid', TopoGeo_addPoint(null::varchar, 'POINT(36 36)'::geometry, null::float8);
SELECT 'invalid', TopoGeo_addPoint('city_data', null::geometry, null::float8);
SELECT 'srid_mismatch', TopoGeo_addPoint('city_data', 'SRID=4326;POINT(36 26)');

-- Save max node id
select 'node'::text as what, max(node_id) INTO city_data.limits FROM city_data.node;

-- Isolated point in universal face
SELECT 'iso_uni', TopoGeo_addPoint('city_data', 'POINT(38 26)');

-- Isolated point in face 3
SELECT 'iso_f3', TopoGeo_addPoint('city_data', 'POINT(16 18)');

-- Existing isolated node
SELECT 'iso_ex', TopoGeo_addPoint('city_data', 'POINT(38 26)');

-- Existing isolated node within tolerance
SELECT 'iso_ex_tol', TopoGeo_addPoint('city_data', 'POINT(38 27)', 1.5);

-- Existing non-isolated node
SELECT 'noniso_ex', TopoGeo_addPoint('city_data', 'POINT(25 30)');

-- Existing non-isolated node within tolerance (closer to edge)
SELECT 'noniso_ex_tol', TopoGeo_addPoint('city_data', 'POINT(26 30.2)', 3);

-- Splitting edge
SELECT 'split', TopoGeo_addPoint('city_data', 'POINT(26 30.2)', 1);

-- Check effect on nodes
SELECT 'N', n.node_id, n.containing_face, ST_AsText(n.geom)
FROM city_data.node n WHERE n.node_id > (
  SELECT max FROM city_data.limits WHERE what = 'node'::text )
ORDER BY n.node_id;

-- Check effect on edges (there should be one split)
WITH limits AS ( SELECT max FROM city_data.limits WHERE what = 'node'::text )
SELECT 'E', n.edge_id, n.start_node, n.end_node
 FROM city_data.edge n, limits m
 WHERE n.start_node > m.max
    OR n.end_node > m.max
ORDER BY n.edge_id;

-- Test precision
SELECT 'prec1', 'N' || topogeo_addpoint('city_data', 'POINT(39 26)', 2);
SELECT 'prec2', 'N' || topogeo_addpoint('city_data', 'POINT(39 26)', 1);
SELECT 'prec3', 'N' || topogeo_addpoint('city_data', 'POINT(36 26)', 1);

SELECT DropTopology('city_data');

-- See http://trac.osgeo.org/postgis/ticket/2033
SELECT 'tt2033.start', CreateTopology('t',0,0,true) > 0;
SELECT 'tt2033', 'E' || topogeo_addlinestring('t', 'LINESTRING(0 0 0,0 1 0,0 2 1)');
SELECT 'tt2033', 'N' || topogeo_addpoint('t', 'POINT(0.2 1 1)', 0.5);
SELECT 'tt2033', 'NC', node_id, ST_AsText(geom) FROM t.node ORDER BY node_id;
SELECT 'tt2033', 'edge Z', edge_id, ST_AsText(geom) FROM t.edge_data ORDER BY edge_id;
SELECT 'tt2033.end' || DropTopology('t');

-- See https://trac.osgeo.org/postgis/ticket/5394
SELECT NULL FROM CreateTopology ('t');
SELECT 'tt5394', 'E1', TopoGeo_addLinestring('t', 'LINESTRING(5.803580945500557 59.26346622,5.8035802635 59.263465501)' );
SELECT 'tt5394', 'E2', TopoGeo_addLinestring('t', 'LINESTRING(5.8035802635 59.263465501,5.8035809455 59.26346622,5.803580945500557 59.26346622)' );
SELECT 'tt5394', 'V', * FROM ValidateTopology('t');
SELECT 'tt5394', 'N', TopoGeo_addPoint( 't', 'POINT(5.803646305 59.263416658000004)' );
SELECT NULL FROM DropTopology('t');

-- See https://trac.osgeo.org/postgis/ticket/5698
SELECT NULL FROM CreateTopology ('t');
SELECT 't5698', 'E', TopoGeo_addLinestring('t', 'LINESTRING( 15.796760167740288 69.05714853429149, 15.795906966300288 69.05725770093837)' );
SELECT 't5698', 'N', TopoGeo_addPoint( 't', 'POINT(15.796760167739626 69.05714853429157)');
SELECT 't5698', 'V', * FROM ValidateTopology('t');
SELECT NULL FROM DropTopology('t');

-- See https://trac.osgeo.org/postgis/ticket/5794
BEGIN;
SELECT NULL FROM topology.CreateTopology ('t');
SELECT NULL FROM topology.TopoGeo_addLinestring('t', 'LINESTRING(0 0, 10 0)');
SELECT 't5794', 'N', topology.TopoGeo_addPoint('t', 'POINT(9 5)', 5);
SELECT 't5794', 'V', * FROM ValidateTopology('t');
ROLLBACK;

-- See https://trac.osgeo.org/postgis/ticket/5797
BEGIN;
SELECT NULL FROM topology.CreateTopology ('t');
SELECT NULL FROM topology.TopoGeo_addLinestring('t', 'LINESTRING(0 0, 5 1, 10 0)');
SELECT 't5797', 'N', topology.TopoGeo_addPoint('t', 'POINT(9 5)', 5);
SELECT 't5797', 'V', * FROM ValidateTopology('t');
ROLLBACK;

-- See https://trac.osgeo.org/postgis/ticket/5925
BEGIN;
SELECT NULL FROM topology.CreateTopology ('t');
SELECT NULL FROM topology.TopoGeo_addLinestring('t', 'LINESTRING(0 0, 10 0)');
UPDATE t.edge_data SET geom = 'LINESTRING EMPTY';
SELECT 't5925.1', topology.TopoGeo_addPoint('t', 'POINT(5 5)', 0);
ROLLBACK;

-- #2994: SRID checks on empty, 3D, non-zero, restricted search_path, and prepared calls
SELECT NULL FROM topology.CreateTopology('t2994_pt0', 0);
SELECT 't2994.pt0.empty_mismatch', topology.TopoGeo_AddPoint('t2994_pt0', 'SRID=4326;POINT EMPTY'::geometry);
SELECT 't2994.pt0.z_mismatch', topology.TopoGeo_AddPoint('t2994_pt0', 'SRID=4326;POINT Z(0 0 1)'::geometry);
SELECT NULL FROM topology.DropTopology('t2994_pt0');

SELECT NULL FROM topology.CreateTopology('t2994_pt4326', 4326);
SELECT 't2994.pt4326.srid0', topology.TopoGeo_AddPoint('t2994_pt4326', 'POINT(1 2)'::geometry);
SELECT 't2994.pt4326.srid3857', topology.TopoGeo_AddPoint('t2994_pt4326', 'SRID=3857;POINT(1 2)'::geometry);
BEGIN;
SELECT n.nspname AS postgis_schema
FROM pg_catalog.pg_type t
JOIN pg_catalog.pg_namespace n ON n.oid = t.typnamespace
WHERE t.oid = pg_catalog.to_regtype(:'schema' || 'geometry') \gset
SELECT pg_catalog.set_config('search_path', pg_catalog.format('%I, pg_catalog', :'postgis_schema'), true) AS _sp \gset
SELECT 't2994.pt4326.restricted_path', topology.TopoGeo_AddPoint('t2994_pt4326', CAST('SRID=3857;POINT(1 2)' AS :schema geometry));
ROLLBACK;
PREPARE t2994_add_pt(varchar, geometry) AS SELECT 't2994.pt4326.prep', topology.TopoGeo_AddPoint($1, $2);
EXECUTE t2994_add_pt('t2994_pt4326', 'POINT(1 2)'::geometry);
EXECUTE t2994_add_pt('t2994_pt4326', 'SRID=4326;POINT(1 2)'::geometry);
DEALLOCATE t2994_add_pt;
SELECT 't2994.pt4326.existing_node_mismatch', topology.TopoGeo_AddPoint('t2994_pt4326', 'POINT(1 2)'::geometry);
SELECT NULL FROM topology.DropTopology('t2994_pt4326');

-- Audit2 #2a/#2b: Point snapping swept motion check & bounded-face MBR refresh
-- 1. Rejected sweep over isolated node preserves all primitive and relation rows
BEGIN;
SELECT NULL FROM topology.CreateTopology('t_snap_reject_node', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('t_snap_reject_node', 'LINESTRING(-10 1, -10 10, 10 10, 10 1)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_snap_reject_node', 'LINESTRING(-10 1, 10 1)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_snap_reject_node', 'LINESTRING(-2 0, 2 0)');
SELECT NULL FROM topology.TopoGeo_AddPoint('t_snap_reject_node', 'POINT(5 0.75)');
CREATE TEMP TABLE t_snap_features(id int) ON COMMIT DROP;
SELECT NULL FROM topology.AddTopoGeometryColumn('t_snap_reject_node', 'pg_temp', 't_snap_features', 'pt_tg', 'POINT');
SELECT NULL FROM topology.AddTopoGeometryColumn('t_snap_reject_node', 'pg_temp', 't_snap_features', 'line_tg', 'LINE');
SELECT NULL FROM topology.AddTopoGeometryColumn('t_snap_reject_node', 'pg_temp', 't_snap_features', 'poly_tg', 'POLYGON');
INSERT INTO t_snap_features(id, pt_tg, line_tg, poly_tg)
VALUES (
  1,
  topology.CreateTopoGeom('t_snap_reject_node', 1, 1, '{{5,1}}'),
  topology.CreateTopoGeom('t_snap_reject_node', 2, 2, '{{2,2},{3,2}}'),
  topology.CreateTopoGeom('t_snap_reject_node', 3, 3, '{{1,3}}')
);
CREATE TEMP TABLE t_snap_pre_state ON COMMIT DROP AS
SELECT
  (SELECT string_agg(format('%s:%s:%s', node_id, containing_face, ST_AsText(geom)), ';' ORDER BY node_id) FROM t_snap_reject_node.node) AS nodes,
  (SELECT string_agg(format('%s:%s:%s:%s:%s:%s:%s:%s', edge_id, start_node, end_node, next_left_edge, next_right_edge, left_face, right_face, ST_AsText(geom)), ';' ORDER BY edge_id) FROM t_snap_reject_node.edge_data) AS edges,
  (SELECT string_agg(format('%s:%s', face_id, COALESCE(ST_AsText(mbr), '')), ';' ORDER BY face_id) FROM t_snap_reject_node.face) AS faces,
  (SELECT count(*) FROM t_snap_reject_node.relation) AS rel_cnt,
  (SELECT string_agg(format('%s:%s:%s:%s', topogeo_id, layer_id, element_id, element_type), ';' ORDER BY layer_id, topogeo_id, element_id, element_type) FROM t_snap_reject_node.relation) AS rels,
  (SELECT string_agg(format('%s:%s:%s:%s:%s:%s:%s', id, (pt_tg)::text, ST_AsText(pt_tg::geometry), (line_tg)::text, ST_AsText(line_tg::geometry), (poly_tg)::text, ST_AsText(poly_tg::geometry)), ';' ORDER BY id) FROM t_snap_features) AS tg_vals;
SAVEPOINT sp_reject_node;
SELECT 'snap_reject_node', topology.TopoGeo_AddPoint('t_snap_reject_node', 'POINT(0 0)', 1.1);
ROLLBACK TO SAVEPOINT sp_reject_node;
SELECT 'snap_reject_node.preserved',
  rel_cnt = 4
  AND nodes = (SELECT string_agg(format('%s:%s:%s', node_id, containing_face, ST_AsText(geom)), ';' ORDER BY node_id) FROM t_snap_reject_node.node)
  AND edges = (SELECT string_agg(format('%s:%s:%s:%s:%s:%s:%s:%s', edge_id, start_node, end_node, next_left_edge, next_right_edge, left_face, right_face, ST_AsText(geom)), ';' ORDER BY edge_id) FROM t_snap_reject_node.edge_data)
  AND faces = (SELECT string_agg(format('%s:%s', face_id, COALESCE(ST_AsText(mbr), '')), ';' ORDER BY face_id) FROM t_snap_reject_node.face)
  AND rels = (SELECT string_agg(format('%s:%s:%s:%s', topogeo_id, layer_id, element_id, element_type), ';' ORDER BY layer_id, topogeo_id, element_id, element_type) FROM t_snap_reject_node.relation)
  AND tg_vals = (SELECT string_agg(format('%s:%s:%s:%s:%s:%s:%s', id, (pt_tg)::text, ST_AsText(pt_tg::geometry), (line_tg)::text, ST_AsText(line_tg::geometry), (poly_tg)::text, ST_AsText(poly_tg::geometry)), ';' ORDER BY id) FROM t_snap_features)
FROM t_snap_pre_state;
SELECT 'snap_reject_node.valid', count(*) FROM topology.ValidateTopology('t_snap_reject_node');
ROLLBACK;

-- 2. Rejected sweep over non-participant edge (endpoints outside/exempt) preserves all rows
BEGIN;
SELECT NULL FROM topology.CreateTopology('t_snap_reject_edge', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('t_snap_reject_edge', 'LINESTRING(-10 10, 10 10)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_snap_reject_edge', 'LINESTRING(-10 10, 0 1, 10 10)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_snap_reject_edge', 'LINESTRING(-2 0, 2 0)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_snap_reject_edge', 'LINESTRING(-10 10, -2 2.4, -2 0)');
CREATE TEMP TABLE t_snap_pre_edge ON COMMIT DROP AS
SELECT
  (SELECT count(*) FROM t_snap_reject_edge.node) AS n_cnt,
  (SELECT count(*) FROM t_snap_reject_edge.edge_data) AS e_cnt,
  (SELECT count(*) FROM t_snap_reject_edge.face) AS f_cnt,
  (SELECT count(*) FROM t_snap_reject_edge.relation) AS r_cnt;
SAVEPOINT sp_reject_edge;
SELECT 'snap_reject_edge', topology.TopoGeo_AddPoint('t_snap_reject_edge', 'POINT(0 0)', 1.1);
ROLLBACK TO SAVEPOINT sp_reject_edge;
SELECT 'snap_reject_edge.preserved',
  n_cnt = (SELECT count(*) FROM t_snap_reject_edge.node)
  AND e_cnt = (SELECT count(*) FROM t_snap_reject_edge.edge_data)
  AND f_cnt = (SELECT count(*) FROM t_snap_reject_edge.face)
  AND r_cnt = (SELECT count(*) FROM t_snap_reject_edge.relation)
FROM t_snap_pre_edge;
SELECT 'snap_reject_edge.valid', count(*) FROM topology.ValidateTopology('t_snap_reject_edge');
ROLLBACK;

-- 3. Multi-edge rectangle without swept collision (nodes on either non-swept side) + MBR expansion
BEGIN;
SELECT NULL FROM topology.CreateTopology('t_snap_accept_multi', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('t_snap_accept_multi', 'LINESTRING(-10 1, -10 10, 10 10, 10 1)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_snap_accept_multi', 'LINESTRING(-10 1, 10 1)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_snap_accept_multi', 'LINESTRING(-2 0, 2 0)');
SELECT NULL FROM topology.TopoGeo_AddPoint('t_snap_accept_multi', 'POINT(5 5)');
SELECT NULL FROM topology.TopoGeo_AddPoint('t_snap_accept_multi', 'POINT(0 -5)');
SELECT 'snap_accept_multi.pt', topology.TopoGeo_AddPoint('t_snap_accept_multi', 'POINT(0 0)', 1.1) > 0;
SELECT 'snap_accept_multi.valid', count(*) FROM topology.ValidateTopology('t_snap_accept_multi');
SELECT 'snap_accept_multi.mbr', ST_AsText(mbr) FROM t_snap_accept_multi.face WHERE face_id = 1;
SELECT 'snap_accept_multi.nodes', string_agg(format('%s:%s', ST_AsText(geom), containing_face), ',' ORDER BY node_id)
FROM t_snap_accept_multi.node WHERE node_id IN (5, 6);
ROLLBACK;

-- 4. Reversed edge directions on multi-edge rectangle
BEGIN;
SELECT NULL FROM topology.CreateTopology('t_snap_accept_rev', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('t_snap_accept_rev', 'LINESTRING(10 1, 10 10, -10 10, -10 1)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_snap_accept_rev', 'LINESTRING(10 1, -10 1)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_snap_accept_rev', 'LINESTRING(2 0, -2 0)');
SELECT 'snap_accept_rev.pt', topology.TopoGeo_AddPoint('t_snap_accept_rev', 'POINT(0 0)', 1.1) > 0;
SELECT 'snap_accept_rev.valid', count(*) FROM topology.ValidateTopology('t_snap_accept_rev');
SELECT 'snap_accept_rev.mbr', ST_AsText(mbr) FROM t_snap_accept_rev.face WHERE face_id = 1;
ROLLBACK;

-- 5. Bounded-face MBR shrinking when snapping pulls boundary inward
BEGIN;
SELECT NULL FROM topology.CreateTopology('t_snap_shrink_mbr', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('t_snap_shrink_mbr', 'LINESTRING(-10 1, -10 10, 10 10, 10 1)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_snap_shrink_mbr', 'LINESTRING(-10 1, 0 0, 10 1)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_snap_shrink_mbr', 'LINESTRING(-2 1.05, 2 1.05)');
SELECT 'snap_shrink_mbr.pre', ST_AsText(mbr) FROM t_snap_shrink_mbr.face WHERE face_id = 1;
SELECT 'snap_shrink_mbr.pt', topology.TopoGeo_AddPoint('t_snap_shrink_mbr', 'POINT(0 1.05)', 1.1) > 0;
SELECT 'snap_shrink_mbr.valid', count(*) FROM topology.ValidateTopology('t_snap_shrink_mbr');
SELECT 'snap_shrink_mbr.post', ST_AsText(mbr) FROM t_snap_shrink_mbr.face WHERE face_id = 1;
ROLLBACK;

-- Audit2 #16: Closed-edge co-snapping self-link remapping (CW, CCW, reversed order, and collision rejection)
BEGIN;
SELECT NULL FROM topology.CreateTopology('t_snap_closed_cw', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('t_snap_closed_cw', 'LINESTRING(-10 1, -10 10, 10 10, 10 1, -10 1)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_snap_closed_cw', 'LINESTRING(-2 0, 2 0)');
SELECT 'snap_closed_cw.pt', topology.TopoGeo_AddPoint('t_snap_closed_cw', 'POINT(0 0)', 1.1) > 0;
SELECT 'snap_closed_cw.valid', count(*) FROM topology.ValidateTopology('t_snap_closed_cw');
SELECT 'snap_closed_cw.mbr', ST_AsText(mbr) FROM t_snap_closed_cw.face WHERE face_id = 1;
ROLLBACK;

BEGIN;
SELECT NULL FROM topology.CreateTopology('t_snap_closed_ccw', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('t_snap_closed_ccw', 'LINESTRING(-10 1, 10 1, 10 10, -10 10, -10 1)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_snap_closed_ccw', 'LINESTRING(-2 0, 2 0)');
SELECT 'snap_closed_ccw.pt', topology.TopoGeo_AddPoint('t_snap_closed_ccw', 'POINT(0 0)', 1.1) > 0;
SELECT 'snap_closed_ccw.valid', count(*) FROM topology.ValidateTopology('t_snap_closed_ccw');
SELECT 'snap_closed_ccw.mbr', ST_AsText(mbr) FROM t_snap_closed_ccw.face WHERE face_id = 1;
ROLLBACK;

BEGIN;
SELECT NULL FROM topology.CreateTopology('t_snap_closed_line_first', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('t_snap_closed_line_first', 'LINESTRING(2 0, -2 0)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_snap_closed_line_first', 'LINESTRING(-10 1, -10 10, 10 10, 10 1, -10 1)');
SELECT 'snap_closed_line_first.pt', topology.TopoGeo_AddPoint('t_snap_closed_line_first', 'POINT(0 0)', 1.1) > 0;
SELECT 'snap_closed_line_first.valid', count(*) FROM topology.ValidateTopology('t_snap_closed_line_first');
SELECT 'snap_closed_line_first.mbr', ST_AsText(mbr) FROM t_snap_closed_line_first.face WHERE face_id = 1;
ROLLBACK;

BEGIN;
SELECT NULL FROM topology.CreateTopology('t_snap_closed_reject', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('t_snap_closed_reject', 'LINESTRING(-10 1, -10 10, 10 10, 10 1, -10 1)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_snap_closed_reject', 'LINESTRING(-2 0, 2 0)');
SELECT NULL FROM topology.TopoGeo_AddPoint('t_snap_closed_reject', 'POINT(5 0.75)');
SAVEPOINT sp_closed_reject;
SELECT 'snap_closed_reject', topology.TopoGeo_AddPoint('t_snap_closed_reject', 'POINT(0 0)', 1.1);
ROLLBACK TO SAVEPOINT sp_closed_reject;
SELECT 'snap_closed_reject.valid', count(*) FROM topology.ValidateTopology('t_snap_closed_reject');
ROLLBACK;

-- 6. Tightened motion-box node scan avoids fetching 20k distant isolated nodes
BEGIN;
SELECT NULL FROM topology.CreateTopology('t_snap_20k_local', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('t_snap_20k_local', 'LINESTRING(-10 1, -10 1000, 10 1000, 10 1, -10 1)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_snap_20k_local', 'LINESTRING(-2 0, 2 0)');
INSERT INTO t_snap_20k_local.node(containing_face, geom)
SELECT 1, ST_Point(-5.0 + x * 0.0005, 500)
FROM generate_series(1, 20000) AS x;
ANALYZE t_snap_20k_local.node;
SET LOCAL enable_seqscan = off;
CREATE TEMP TABLE t_20k_stats ON COMMIT DROP AS
SELECT seq_tup_read + idx_tup_fetch AS reads_before
FROM pg_stat_xact_user_tables
WHERE schemaname = 't_snap_20k_local' AND relname = 'node';
SELECT 'snap_20k_local.pt', topology.TopoGeo_AddPoint('t_snap_20k_local', 'POINT(0 0)', 1.1) > 0;
SELECT 'snap_20k_local.pt_bounded',
  (s.seq_tup_read + s.idx_tup_fetch - b.reads_before) < 100,
  s.seq_tup_read = 0
FROM pg_stat_xact_user_tables s, t_20k_stats b
WHERE s.schemaname = 't_snap_20k_local' AND s.relname = 'node';
SELECT 'snap_20k_local.valid', count(*) FROM topology.ValidateTopology('t_snap_20k_local', ST_MakeEnvelope(-12, -2, 12, 2));
ROLLBACK;

BEGIN;
SELECT NULL FROM topology.CreateTopology('t_change_20k_local', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('t_change_20k_local', 'LINESTRING(-10 1, -10 1000, 10 1000, 10 1, -10 1)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_change_20k_local', 'LINESTRING(-2 0, 2 0)');
INSERT INTO t_change_20k_local.node(containing_face, geom)
SELECT 1, ST_Point(-5.0 + x * 0.0005, 500)
FROM generate_series(1, 20000) AS x;
ANALYZE t_change_20k_local.node;
SET LOCAL enable_seqscan = off;
CREATE TEMP TABLE t_change_20k_stats ON COMMIT DROP AS
SELECT seq_tup_read + idx_tup_fetch AS reads_before
FROM pg_stat_xact_user_tables
WHERE schemaname = 't_change_20k_local' AND relname = 'node';
SELECT 'change_20k_local.edge', topology.ST_ChangeEdgeGeom('t_change_20k_local', 1, 'LINESTRING(-10 1, -10 1000, 10 1000, 10 1, 0 0.5, -10 1)');
SELECT 'change_20k_local.edge_bounded',
  (s.seq_tup_read + s.idx_tup_fetch - b.reads_before) < 100,
  s.seq_tup_read = 0
FROM pg_stat_xact_user_tables s, t_change_20k_stats b
WHERE s.schemaname = 't_change_20k_local' AND s.relname = 'node';
SELECT 'change_20k_local.valid', count(*) FROM topology.ValidateTopology('t_change_20k_local', ST_MakeEnvelope(-12, -2, 12, 2));
ROLLBACK;

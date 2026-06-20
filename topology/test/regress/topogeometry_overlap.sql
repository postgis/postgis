\set VERBOSITY terse
SET client_min_messages TO WARNING;

-- Save original search_path for restoration at the end
SELECT pg_catalog.current_setting('search_path') AS orig_search_path \gset

SELECT topology.CreateTopology('t_ovl_1', 0) > 0;
SELECT topology.CreateTopology('t_ovl_2', 4326) > 0;
SELECT topology.CreateTopology('t_ovl_3d', 0, 0, true) > 0;

CREATE SCHEMA ovl_feat;

CREATE TABLE ovl_feat.pts (id serial PRIMARY KEY, name text);
SELECT topology.AddTopoGeometryColumn('t_ovl_1', 'ovl_feat', 'pts', 'tg', 'POINT') > 0;

CREATE TABLE ovl_feat.lines (id serial PRIMARY KEY, name text);
SELECT topology.AddTopoGeometryColumn('t_ovl_1', 'ovl_feat', 'lines', 'tg', 'LINE') > 0;

CREATE TABLE ovl_feat.polys (id serial PRIMARY KEY, name text);
SELECT topology.AddTopoGeometryColumn('t_ovl_1', 'ovl_feat', 'polys', 'tg', 'POLYGON') > 0;

CREATE TABLE ovl_feat.colls (id serial PRIMARY KEY, name text);
SELECT topology.AddTopoGeometryColumn('t_ovl_1', 'ovl_feat', 'colls', 'tg', 'COLLECTION') > 0;

-- Hierarchical layers: level 1 over polys (layer 3), level 2 over level 1 (layer 5),
-- and level 1 over collection (layer 4)
CREATE TABLE ovl_feat.hier1 (id serial PRIMARY KEY, name text);
SELECT topology.AddTopoGeometryColumn('t_ovl_1', 'ovl_feat', 'hier1', 'tg', 'POLYGON', 3) > 0;

CREATE TABLE ovl_feat.hier2 (id serial PRIMARY KEY, name text);
SELECT topology.AddTopoGeometryColumn('t_ovl_1', 'ovl_feat', 'hier2', 'tg', 'POLYGON', 5) > 0;

CREATE TABLE ovl_feat.hier_coll (id serial PRIMARY KEY, name text);
SELECT topology.AddTopoGeometryColumn('t_ovl_1', 'ovl_feat', 'hier_coll', 'tg', 'COLLECTION', 4) > 0;

-- Populate t_ovl_1 primitives & features
INSERT INTO ovl_feat.pts(name, tg) VALUES
  ('pt_a', topology.toTopoGeom('POINT(1 1)', 't_ovl_1', 1)),
  ('pt_far', topology.toTopoGeom('POINT(100 100)', 't_ovl_1', 1)),
  ('pt_empty', topology.CreateTopoGeom('t_ovl_1', 1, 1));

INSERT INTO ovl_feat.lines(name, tg) VALUES
  ('line_a', topology.toTopoGeom('LINESTRING(0 0, 10 10)', 't_ovl_1', 2)),
  ('line_touch', topology.toTopoGeom('LINESTRING(10 10, 20 20)', 't_ovl_1', 2)),
  ('line_far', topology.toTopoGeom('LINESTRING(50 50, 60 60)', 't_ovl_1', 2)),
  ('line_empty', topology.CreateTopoGeom('t_ovl_1', 2, 2));

INSERT INTO ovl_feat.polys(name, tg) VALUES
  ('poly_a', topology.toTopoGeom('POLYGON((2 2, 8 2, 8 8, 2 8, 2 2))', 't_ovl_1', 3)),
  ('poly_far', topology.toTopoGeom('POLYGON((30 30, 40 30, 40 40, 30 40, 30 30))', 't_ovl_1', 3)),
  ('poly_empty', topology.CreateTopoGeom('t_ovl_1', 3, 3));

-- Collection with node + edge + face, plus an empty collection
INSERT INTO ovl_feat.colls(name, tg) VALUES
  ('coll_mix', topology.toTopoGeom('GEOMETRYCOLLECTION(POINT(1 1), LINESTRING(0 0, 10 10), POLYGON((30 30, 40 30, 40 40, 30 40, 30 30)))', 't_ovl_1', 4)),
  ('coll_far', topology.toTopoGeom('GEOMETRYCOLLECTION(POINT(100 100))', 't_ovl_1', 4)),
  ('coll_empty', topology.CreateTopoGeom('t_ovl_1', 4, 4));

-- Level 1 and Level 2 hierarchical features
INSERT INTO ovl_feat.hier1(name, tg)
SELECT 'h1_a', topology.CreateTopoGeom('t_ovl_1', 3, 5, ARRAY[ARRAY[id(tg), layer_id(tg)]])
FROM ovl_feat.polys WHERE name = 'poly_a';

INSERT INTO ovl_feat.hier1(name, tg)
SELECT 'h1_far', topology.CreateTopoGeom('t_ovl_1', 3, 5, ARRAY[ARRAY[id(tg), layer_id(tg)]])
FROM ovl_feat.polys WHERE name = 'poly_far';

INSERT INTO ovl_feat.hier1(name, tg)
VALUES ('h1_empty', topology.CreateTopoGeom('t_ovl_1', 3, 5));

INSERT INTO ovl_feat.hier2(name, tg)
SELECT 'h2_a', topology.CreateTopoGeom('t_ovl_1', 3, 6, ARRAY[ARRAY[id(tg), layer_id(tg)]])
FROM ovl_feat.hier1 WHERE name = 'h1_a';

INSERT INTO ovl_feat.hier_coll(name, tg)
SELECT 'hc_mix', topology.CreateTopoGeom('t_ovl_1', 4, 7, ARRAY[ARRAY[id(tg), layer_id(tg)]])
FROM ovl_feat.colls WHERE name = 'coll_mix';

-- Second topology (different topology_id and different SRID)
CREATE TABLE ovl_feat.pts2 (id serial PRIMARY KEY, name text);
SELECT topology.AddTopoGeometryColumn('t_ovl_2', 'ovl_feat', 'pts2', 'tg', 'POINT') > 0;
INSERT INTO ovl_feat.pts2(name, tg) VALUES
  ('pt2_near', topology.toTopoGeom('SRID=4326;POINT(5 5)'::geometry, 't_ovl_2', 1)),
  ('pt2_far', topology.toTopoGeom('SRID=4326;POINT(200 200)'::geometry, 't_ovl_2', 1));

-- 3D topology
CREATE TABLE ovl_feat.pts3d (id serial PRIMARY KEY, name text);
SELECT topology.AddTopoGeometryColumn('t_ovl_3d', 'ovl_feat', 'pts3d', 'tg', 'POINT') > 0;
INSERT INTO ovl_feat.pts3d(name, tg) VALUES
  ('pt3d_a', topology.toTopoGeom('POINT Z (5 5 99)', 't_ovl_3d', 1)),
  ('pt3d_b', topology.toTopoGeom('POINT Z (5 5 -10)', 't_ovl_3d', 1)),
  ('pt3d_far', topology.toTopoGeom('POINT Z (500 500 99)', 't_ovl_3d', 1));

-- 1. Unqualified && with topology in search_path + operator vs topology.overlaps
SELECT pg_catalog.set_config('search_path', 'topology, ' || :'orig_search_path', false) IS NOT NULL;

SELECT 'unqualified_op',
  (SELECT tg FROM ovl_feat.pts WHERE name = 'pt_a') && (SELECT tg FROM ovl_feat.lines WHERE name = 'line_a'),
  (SELECT tg FROM ovl_feat.pts WHERE name = 'pt_a') && (SELECT tg FROM ovl_feat.polys WHERE name = 'poly_a'),
  (SELECT tg FROM ovl_feat.lines WHERE name = 'line_a') && (SELECT tg FROM ovl_feat.lines WHERE name = 'line_touch'),
  (SELECT tg FROM ovl_feat.lines WHERE name = 'line_a') && (SELECT tg FROM ovl_feat.lines WHERE name = 'line_far');

-- Verify commutator
SELECT 'commutator',
  (SELECT tg FROM ovl_feat.pts WHERE name = 'pt_a') && (SELECT tg FROM ovl_feat.lines WHERE name = 'line_a'),
  (SELECT tg FROM ovl_feat.lines WHERE name = 'line_a') && (SELECT tg FROM ovl_feat.pts WHERE name = 'pt_a');

-- 2. NULL and empty semantics
SELECT 'null_semantics',
  (NULL::topology.TopoGeometry OPERATOR(topology.&&) (SELECT tg FROM ovl_feat.pts WHERE name = 'pt_a')) IS NULL,
  ((SELECT tg FROM ovl_feat.pts WHERE name = 'pt_a') OPERATOR(topology.&&) NULL::topology.TopoGeometry) IS NULL,
  (NULL::topology.TopoGeometry OPERATOR(topology.&&) NULL::topology.TopoGeometry) IS NULL,
  topology.overlaps(NULL, (SELECT tg FROM ovl_feat.pts WHERE name = 'pt_a')) IS NULL;

SELECT 'empty_semantics',
  (SELECT tg FROM ovl_feat.pts WHERE name = 'pt_empty') OPERATOR(topology.&&) (SELECT tg FROM ovl_feat.pts WHERE name = 'pt_a'),
  (SELECT tg FROM ovl_feat.lines WHERE name = 'line_empty') OPERATOR(topology.&&) (SELECT tg FROM ovl_feat.lines WHERE name = 'line_a'),
  (SELECT tg FROM ovl_feat.polys WHERE name = 'poly_empty') OPERATOR(topology.&&) (SELECT tg FROM ovl_feat.polys WHERE name = 'poly_a'),
  (SELECT tg FROM ovl_feat.colls WHERE name = 'coll_empty') OPERATOR(topology.&&) (SELECT tg FROM ovl_feat.colls WHERE name = 'coll_mix'),
  (SELECT tg FROM ovl_feat.hier1 WHERE name = 'h1_empty') OPERATOR(topology.&&) (SELECT tg FROM ovl_feat.hier1 WHERE name = 'h1_a'),
  (SELECT tg FROM ovl_feat.pts WHERE name = 'pt_empty') OPERATOR(topology.&&) (SELECT tg FROM ovl_feat.pts WHERE name = 'pt_empty');

-- 3. Collection & multi-level hierarchy & collection-child hierarchy
SELECT 'collection_and_hierarchy',
  (SELECT tg FROM ovl_feat.colls WHERE name = 'coll_mix') OPERATOR(topology.&&) (SELECT tg FROM ovl_feat.polys WHERE name = 'poly_far'),
  (SELECT tg FROM ovl_feat.colls WHERE name = 'coll_mix') OPERATOR(topology.&&) (SELECT tg FROM ovl_feat.colls WHERE name = 'coll_far'),
  (SELECT tg FROM ovl_feat.hier1 WHERE name = 'h1_a') OPERATOR(topology.&&) (SELECT tg FROM ovl_feat.lines WHERE name = 'line_a'),
  (SELECT tg FROM ovl_feat.hier1 WHERE name = 'h1_a') OPERATOR(topology.&&) (SELECT tg FROM ovl_feat.polys WHERE name = 'poly_far'),
  (SELECT tg FROM ovl_feat.hier2 WHERE name = 'h2_a') OPERATOR(topology.&&) (SELECT tg FROM ovl_feat.lines WHERE name = 'line_a'),
  (SELECT tg FROM ovl_feat.hier2 WHERE name = 'h2_a') OPERATOR(topology.&&) (SELECT tg FROM ovl_feat.polys WHERE name = 'poly_far'),
  (SELECT tg FROM ovl_feat.hier_coll WHERE name = 'hc_mix') OPERATOR(topology.&&) (SELECT tg FROM ovl_feat.polys WHERE name = 'poly_far'),
  (SELECT tg FROM ovl_feat.hier_coll WHERE name = 'hc_mix') OPERATOR(topology.&&) (SELECT tg FROM ovl_feat.colls WHERE name = 'coll_far');

-- 4. CopyTopology (sets feature_column = '' and table_name = 'LAYER<n>' which does not exist)
SELECT topology.CopyTopology('t_ovl_1', 't_ovl_copy') > 0;
SELECT 'copy_topology_hierarchy',
  (SELECT ROW(t.id, layer_id(h.tg), id(h.tg), type(h.tg))::topology.TopoGeometry
   FROM ovl_feat.hier2 h, topology.topology t WHERE h.name = 'h2_a' AND t.name = 't_ovl_copy')
  &&
  (SELECT ROW(t.id, layer_id(l.tg), id(l.tg), type(l.tg))::topology.TopoGeometry
   FROM ovl_feat.lines l, topology.topology t WHERE l.name = 'line_a' AND t.name = 't_ovl_copy'),
  (SELECT ROW(t.id, layer_id(h.tg), id(h.tg), type(h.tg))::topology.TopoGeometry
   FROM ovl_feat.hier2 h, topology.topology t WHERE h.name = 'h2_a' AND t.name = 't_ovl_copy')
  &&
  (SELECT ROW(t.id, layer_id(p.tg), id(p.tg), type(p.tg))::topology.TopoGeometry
   FROM ovl_feat.polys p, topology.topology t WHERE p.name = 'poly_far' AND t.name = 't_ovl_copy');

-- 5. Cross-topology / cross-SRID / 3D
SELECT 'cross_topology_and_3d',
  (SELECT tg FROM ovl_feat.lines WHERE name = 'line_a') OPERATOR(topology.&&) (SELECT tg FROM ovl_feat.pts2 WHERE name = 'pt2_near'),
  (SELECT tg FROM ovl_feat.lines WHERE name = 'line_a') OPERATOR(topology.&&) (SELECT tg FROM ovl_feat.pts2 WHERE name = 'pt2_far'),
  (SELECT tg FROM ovl_feat.pts3d WHERE name = 'pt3d_a') OPERATOR(topology.&&) (SELECT tg FROM ovl_feat.pts3d WHERE name = 'pt3d_b'),
  (SELECT tg FROM ovl_feat.pts3d WHERE name = 'pt3d_a') OPERATOR(topology.&&) (SELECT tg FROM ovl_feat.pts3d WHERE name = 'pt3d_far');

-- 6. search_path = '' safety and pg_temp shadowing resistance
CREATE TABLE pg_temp.shadow_log(called text);
CREATE FUNCTION pg_temp.st_extent(geometry) RETURNS geometry
LANGUAGE plpgsql AS $$
BEGIN
  INSERT INTO pg_temp.shadow_log VALUES ('st_extent');
  RETURN NULL;
END $$;
CREATE FUNCTION pg_temp.shadow_op(geometry, geometry) RETURNS boolean
LANGUAGE plpgsql AS $$
BEGIN
  INSERT INTO pg_temp.shadow_log VALUES ('&&');
  RETURN false;
END $$;
CREATE OPERATOR pg_temp.&& (
  LEFTARG = geometry,
  RIGHTARG = geometry,
  PROCEDURE = pg_temp.shadow_op
);

SELECT pg_catalog.set_config('search_path', '', false) IS NOT NULL;
SELECT 'empty_search_path',
  (SELECT tg FROM ovl_feat.hier2 WHERE name = 'h2_a') OPERATOR(topology.&&) (SELECT tg FROM ovl_feat.lines WHERE name = 'line_a'),
  topology.overlaps(
    (SELECT tg FROM ovl_feat.hier2 WHERE name = 'h2_a'),
    (SELECT tg FROM ovl_feat.polys WHERE name = 'poly_far')
  ),
  topology._bbox((SELECT tg FROM ovl_feat.pts WHERE name = 'pt_a')) IS NOT NULL;

SELECT pg_catalog.set_config('search_path', 'topology, ' || :'orig_search_path', false) IS NOT NULL;
SELECT 'shadow_not_called', count(*) = 0 FROM pg_temp.shadow_log;

-- 7. PREPAREd statements with typed and untyped parameters
SELECT tg::text AS pt_a_val FROM ovl_feat.pts WHERE name = 'pt_a' \gset
SELECT tg::text AS line_a_val FROM ovl_feat.lines WHERE name = 'line_a' \gset

PREPARE prep_tg_ovl (topology.TopoGeometry, topology.TopoGeometry) AS
  SELECT 'prep_typed', $1 OPERATOR(topology.&&) $2;
EXECUTE prep_tg_ovl(:'pt_a_val', :'line_a_val');
EXECUTE prep_tg_ovl(NULL, :'line_a_val');
DEALLOCATE prep_tg_ovl;

PREPARE prep_tg_untyped AS
  SELECT 'prep_untyped', $1 OPERATOR(topology.&&) tg
  FROM ovl_feat.lines WHERE name = 'line_a';
EXECUTE prep_tg_untyped(:'pt_a_val');
DEALLOCATE prep_tg_untyped;

-- 8. Error paths for invalid topology_id, layer_id, type
DO $$
DECLARE
  tid int;
BEGIN
  SELECT id INTO tid FROM topology.topology WHERE name = 't_ovl_1';
  BEGIN
    PERFORM topology.overlaps(
      ROW(-1, 1, 1, 1)::topology.TopoGeometry,
      ROW(tid, 1, 1, 1)::topology.TopoGeometry
    );
    RAISE EXCEPTION 'expected missing topology error';
  EXCEPTION WHEN OTHERS THEN
    RAISE WARNING 'err1:%', SQLERRM = 'No topology with id "-1" in topology.topology';
  END;
  BEGIN
    PERFORM topology.overlaps(
      ROW(tid, -1, 1, 1)::topology.TopoGeometry,
      ROW(tid, 1, 1, 1)::topology.TopoGeometry
    );
    RAISE EXCEPTION 'expected missing layer error';
  EXCEPTION WHEN OTHERS THEN
    RAISE WARNING 'err2:%', SQLERRM = pg_catalog.format('Could not find TopoGeometry layer -1 in topology %s', tid);
  END;
  BEGIN
    PERFORM topology.overlaps(
      ROW(tid, 1, 1, 99)::topology.TopoGeometry,
      ROW(tid, 1, 1, 1)::topology.TopoGeometry
    );
    RAISE EXCEPTION 'expected invalid type error';
  EXCEPTION WHEN OTHERS THEN
    RAISE WARNING 'err3:%', SQLERRM = 'Invalid TopoGeometries (unknown type 99)';
  END;
END
$$;

-- 9. face.mbr IS NULL fallback (areal, collection, hierarchy, edgeless face)
BEGIN;
UPDATE t_ovl_1.face SET mbr = NULL WHERE face_id > 0;

SELECT 'face_mbr_null_bbox',
  ST_Equals(
    topology._bbox((SELECT tg FROM ovl_feat.polys WHERE name = 'poly_a')),
    ST_Envelope((SELECT tg FROM ovl_feat.polys WHERE name = 'poly_a')::geometry)
  ),
  (SELECT tg FROM ovl_feat.polys WHERE name = 'poly_a') OPERATOR(topology.&&) (SELECT tg FROM ovl_feat.lines WHERE name = 'line_a'),
  (SELECT tg FROM ovl_feat.polys WHERE name = 'poly_a') OPERATOR(topology.&&) (SELECT tg FROM ovl_feat.polys WHERE name = 'poly_far'),
  (SELECT tg FROM ovl_feat.colls WHERE name = 'coll_mix') OPERATOR(topology.&&) (SELECT tg FROM ovl_feat.polys WHERE name = 'poly_far'),
  (SELECT tg FROM ovl_feat.hier2 WHERE name = 'h2_a') OPERATOR(topology.&&) (SELECT tg FROM ovl_feat.lines WHERE name = 'line_a'),
  (SELECT tg FROM ovl_feat.hier2 WHERE name = 'h2_a') OPERATOR(topology.&&) (SELECT tg FROM ovl_feat.polys WHERE name = 'poly_far');

INSERT INTO t_ovl_1.face(face_id, mbr) VALUES (9999, NULL);
INSERT INTO t_ovl_1.relation(topogeo_id, layer_id, element_id, element_type) VALUES (9999, 3, 9999, 3);
SELECT 'face_mbr_null_no_edges',
  topology._bbox(ROW(t.id, 3, 9999, 3)::topology.TopoGeometry) IS NULL,
  ROW(t.id, 3, 9999, 3)::topology.TopoGeometry OPERATOR(topology.&&) (SELECT tg FROM ovl_feat.polys WHERE name = 'poly_a')
FROM topology.topology t WHERE t.name = 't_ovl_1';
ROLLBACK;

-- 10. Multi-topology cache repalloc growth across >= 6 distinct topologies in one statement
SELECT topology.CreateTopology('t_ovl_m1', 0) > 0;
SELECT topology.CreateTopology('t_ovl_m2', 0) > 0;
SELECT topology.CreateTopology('t_ovl_m3', 0) > 0;
SELECT topology.CreateTopology('t_ovl_m4', 0) > 0;
SELECT topology.CreateTopology('t_ovl_m5', 0) > 0;
SELECT topology.CreateTopology('t_ovl_m6', 0) > 0;

CREATE TABLE ovl_feat.m1 (id serial PRIMARY KEY, name text);
SELECT topology.AddTopoGeometryColumn('t_ovl_m1', 'ovl_feat', 'm1', 'tg', 'POLYGON') > 0;
INSERT INTO ovl_feat.m1(name, tg) VALUES
  ('near', topology.toTopoGeom('POLYGON((0 0, 10 0, 10 10, 0 10, 0 0))', 't_ovl_m1', 1)),
  ('far',  topology.toTopoGeom('POLYGON((100 100, 110 100, 110 110, 100 110, 100 100))', 't_ovl_m1', 1));

CREATE TABLE ovl_feat.m2 (id serial PRIMARY KEY, name text);
SELECT topology.AddTopoGeometryColumn('t_ovl_m2', 'ovl_feat', 'm2', 'tg', 'POLYGON') > 0;
INSERT INTO ovl_feat.m2(name, tg) VALUES
  ('near', topology.toTopoGeom('POLYGON((5 5, 15 5, 15 15, 5 15, 5 5))', 't_ovl_m2', 1)),
  ('far',  topology.toTopoGeom('POLYGON((105 105, 115 105, 115 115, 105 115, 105 105))', 't_ovl_m2', 1));

CREATE TABLE ovl_feat.m3 (id serial PRIMARY KEY, name text);
SELECT topology.AddTopoGeometryColumn('t_ovl_m3', 'ovl_feat', 'm3', 'tg', 'LINE') > 0;
INSERT INTO ovl_feat.m3(name, tg) VALUES
  ('near', topology.toTopoGeom('LINESTRING(2 2, 12 12)', 't_ovl_m3', 1)),
  ('far',  topology.toTopoGeom('LINESTRING(102 102, 112 112)', 't_ovl_m3', 1));

CREATE TABLE ovl_feat.m4 (id serial PRIMARY KEY, name text);
SELECT topology.AddTopoGeometryColumn('t_ovl_m4', 'ovl_feat', 'm4', 'tg', 'POINT') > 0;
INSERT INTO ovl_feat.m4(name, tg) VALUES
  ('near', topology.toTopoGeom('POINT(6 6)', 't_ovl_m4', 1)),
  ('far',  topology.toTopoGeom('POINT(106 106)', 't_ovl_m4', 1));

CREATE TABLE ovl_feat.m5 (id serial PRIMARY KEY, name text);
SELECT topology.AddTopoGeometryColumn('t_ovl_m5', 'ovl_feat', 'm5', 'tg', 'POLYGON') > 0;
INSERT INTO ovl_feat.m5(name, tg) VALUES
  ('near', topology.toTopoGeom('POLYGON((8 8, 20 8, 20 20, 8 20, 8 8))', 't_ovl_m5', 1)),
  ('far',  topology.toTopoGeom('POLYGON((200 200, 210 200, 210 210, 200 210, 200 200))', 't_ovl_m5', 1));

CREATE TABLE ovl_feat.m6 (id serial PRIMARY KEY, name text);
SELECT topology.AddTopoGeometryColumn('t_ovl_m6', 'ovl_feat', 'm6', 'tg', 'LINE') > 0;
INSERT INTO ovl_feat.m6(name, tg) VALUES
  ('near', topology.toTopoGeom('LINESTRING(9 9, 18 18)', 't_ovl_m6', 1)),
  ('far',  topology.toTopoGeom('LINESTRING(108 108, 120 120)', 't_ovl_m6', 1));

WITH ordered_pairs AS MATERIALIZED (
  SELECT seq, lhs, rhs
  FROM (VALUES
    (1, (SELECT tg FROM ovl_feat.m1 WHERE name = 'near'), (SELECT tg FROM ovl_feat.m2 WHERE name = 'near')),
    (2, (SELECT tg FROM ovl_feat.m3 WHERE name = 'near'), (SELECT tg FROM ovl_feat.m4 WHERE name = 'near')),
    (3, (SELECT tg FROM ovl_feat.m1 WHERE name = 'near'), (SELECT tg FROM ovl_feat.m5 WHERE name = 'near')),
    (4, (SELECT tg FROM ovl_feat.m1 WHERE name = 'near'), (SELECT tg FROM ovl_feat.m5 WHERE name = 'far')),
    (5, (SELECT tg FROM ovl_feat.m2 WHERE name = 'near'), (SELECT tg FROM ovl_feat.m6 WHERE name = 'near')),
    (6, (SELECT tg FROM ovl_feat.m4 WHERE name = 'far'),  (SELECT tg FROM ovl_feat.m6 WHERE name = 'near')),
    (7, (SELECT tg FROM ovl_feat.m3 WHERE name = 'far'),  (SELECT tg FROM ovl_feat.m6 WHERE name = 'far'))
  ) AS v(seq, lhs, rhs)
  ORDER BY seq
)
SELECT 'multi_topo_cache_repalloc',
  string_agg((lhs OPERATOR(topology.&&) rhs)::text, ',' ORDER BY seq)
FROM ordered_pairs;

-- Restore search_path and clean up
SELECT pg_catalog.set_config('search_path', :'orig_search_path', false) IS NOT NULL;
SELECT topology.DropTopology('t_ovl_m6');
SELECT topology.DropTopology('t_ovl_m5');
SELECT topology.DropTopology('t_ovl_m4');
SELECT topology.DropTopology('t_ovl_m3');
SELECT topology.DropTopology('t_ovl_m2');
SELECT topology.DropTopology('t_ovl_m1');
SELECT topology.DropTopology('t_ovl_copy');
SELECT topology.DropTopology('t_ovl_3d');
SELECT topology.DropTopology('t_ovl_2');
SELECT topology.DropTopology('t_ovl_1');
DROP SCHEMA ovl_feat CASCADE;

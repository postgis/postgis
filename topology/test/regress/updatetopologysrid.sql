set client_min_messages to WARNING;

DROP SCHEMA IF EXISTS t5863_feat CASCADE;
DROP SCHEMA IF EXISTS t5863 CASCADE;
DROP SCHEMA IF EXISTS t5863_custom_ins CASCADE;
DROP SCHEMA IF EXISTS t5863_empty CASCADE;
DROP SCHEMA IF EXISTS t5863_null_comments CASCADE;
DROP SCHEMA IF EXISTS t5863_unknown CASCADE;
DROP SCHEMA IF EXISTS t5863z CASCADE;
DROP SCHEMA IF EXISTS "t5863 ""Quoted"".Topo" CASCADE;
DROP SCHEMA IF EXISTS t5863_broken CASCADE;
DROP ROLE IF EXISTS t5863_reader;
DROP ROLE IF EXISTS t5863_column_reader;
DELETE FROM topology.topology WHERE name IN (
  't5863', 't5863_custom_ins', 't5863_empty', 't5863_null_comments', 't5863_unknown', 't5863z', 't5863 "Quoted".Topo', 't5863_broken'
);

CREATE ROLE t5863_reader;
CREATE ROLE t5863_column_reader;

SELECT 'create', topology.CreateTopology('t5863', 4326) > 0;
SELECT 'node1', topology.ST_AddIsoNode('t5863', 0, 'SRID=4326;POINT(0 0)'::geometry);
SELECT 'node2', topology.ST_AddIsoNode('t5863', 0, 'SRID=4326;POINT(1 1)'::geometry);
SELECT 'edge1', topology.ST_AddIsoEdge('t5863', 1, 2, 'SRID=4326;LINESTRING(0 0, 1 1)'::geometry);
SELECT 'edge2-face', topology.ST_AddEdgeModFace('t5863', 2, 1, 'SRID=4326;LINESTRING(1 1, 1 0, 0 0)'::geometry);
ALTER VIEW t5863.edge SET (security_barrier = true);
ALTER VIEW t5863.edge ALTER COLUMN edge_id SET DEFAULT nextval('t5863.edge_data_edge_id_seq');
COMMENT ON VIEW t5863.edge IS 'Custom edge view comment';
ALTER DEFAULT PRIVILEGES IN SCHEMA t5863 GRANT SELECT ON TABLES TO PUBLIC;
ALTER DEFAULT PRIVILEGES IN SCHEMA t5863 GRANT SELECT ON TABLES TO t5863_column_reader;
REVOKE ALL ON t5863.edge FROM PUBLIC;
GRANT SELECT ON t5863.edge TO t5863_reader WITH GRANT OPTION;
GRANT SELECT (geom) ON t5863.edge TO t5863_column_reader;

CREATE SCHEMA t5863_feat;
CREATE TABLE t5863_feat.audit_log(op text);
CREATE FUNCTION t5863_feat.edge_audit_fn() RETURNS trigger
LANGUAGE plpgsql AS $$
BEGIN
  INSERT INTO t5863_feat.audit_log(op) VALUES (TG_OP);
  RETURN NULL;
END $$;
CREATE TRIGGER z_custom_edge_audit
  AFTER INSERT ON t5863.edge
  FOR EACH STATEMENT EXECUTE FUNCTION t5863_feat.edge_audit_fn();
COMMENT ON TRIGGER z_custom_edge_audit ON t5863.edge IS 'Custom audit trigger comment';

CREATE RULE custom_delete_rule AS
  ON DELETE TO t5863.edge DO INSTEAD NOTHING;
COMMENT ON RULE custom_delete_rule ON t5863.edge IS 'Custom delete rule comment';

CREATE TABLE t5863_feat.lines(id integer);
SELECT 'layer', topology.AddTopoGeometryColumn('t5863', 't5863_feat', 'lines', 'tg', 'LINE');
INSERT INTO t5863_feat.lines(id, tg)
VALUES
  (1, topology.CreateTopoGeom('t5863', 2, 1, '{{1,2}}'::topology.TopoElementArray)),
  (2, topology.CreateTopoGeom('t5863', 2, 1));

CREATE TABLE t5863_feat.areas(id integer);
SELECT 'hier-layer', topology.AddTopoGeometryColumn('t5863', 't5863_feat', 'areas', 'tg', 'LINE', 1);
INSERT INTO t5863_feat.areas(id, tg)
VALUES (1, topology.CreateTopoGeom('t5863', 2, 2, '{{1,1}}'::topology.TopoElementArray));

-- Row-level UPDATE trigger and RLS on primitive tables must not block or fire on DDL relabel.
CREATE FUNCTION t5863_feat.fail_on_update() RETURNS trigger
LANGUAGE plpgsql AS $$
BEGIN
  RAISE EXCEPTION 'unexpected row UPDATE trigger on %', TG_TABLE_NAME;
END $$;
CREATE TRIGGER forbid_edge_geom_update
  BEFORE UPDATE ON t5863.edge_data
  FOR EACH ROW EXECUTE FUNCTION t5863_feat.fail_on_update();
ALTER TABLE t5863.edge_data ENABLE ROW LEVEL SECURITY;
CREATE POLICY p_deny ON t5863.edge_data USING (false);

SELECT 'before-topology',
  topology.GetTopologySRID('t5863'),
  (SELECT ST_Srid(tg) FROM t5863_feat.lines WHERE id = 1),
  (SELECT ST_SRID(tg::geometry) FROM t5863_feat.lines WHERE id = 2),
  (SELECT ST_Srid(tg) FROM t5863_feat.areas WHERE id = 1),
  (SELECT ST_SRID(tg::geometry) FROM t5863_feat.areas WHERE id = 1);
SELECT 'before-primitives',
  (SELECT DISTINCT ST_SRID(geom) FROM t5863.node),
  (SELECT DISTINCT ST_SRID(geom) FROM t5863.edge_data),
  (SELECT DISTINCT ST_SRID(mbr) FROM t5863.face WHERE mbr IS NOT NULL);
SELECT 'before-geom-cols', f_table_name, f_geometry_column, srid
FROM geometry_columns
WHERE f_table_schema = 't5863'
ORDER BY f_table_name;
SELECT 'before-typmods',
  (SELECT format_type(atttypid, atttypmod) FROM pg_attribute WHERE attrelid = 't5863.node'::regclass AND attname = 'geom'),
  (SELECT format_type(atttypid, atttypmod) FROM pg_attribute WHERE attrelid = 't5863.edge_data'::regclass AND attname = 'geom'),
  (SELECT format_type(atttypid, atttypmod) FROM pg_attribute WHERE attrelid = 't5863.face'::regclass AND attname = 'mbr');
SELECT 'before-edge-triggers', tg.tgname, tg.tgenabled, tg.tgfoid::regprocedure::text, obj_description(tg.oid, 'pg_trigger')
FROM pg_trigger tg
WHERE tg.tgrelid = 't5863.edge'::regclass AND NOT tg.tgisinternal
ORDER BY tg.tgname;
SELECT 'before-edge-defaults', a.attname, pg_get_expr(d.adbin, d.adrelid)
FROM pg_attrdef d
JOIN pg_attribute a ON a.attrelid = d.adrelid AND a.attnum = d.adnum
WHERE d.adrelid = 't5863.edge'::regclass
ORDER BY a.attnum;
SELECT 'before-edge-comment', obj_description('t5863.edge'::regclass, 'pg_class');

SELECT 'null-topology', topology.UpdateTopologySRID(NULL, 3857);
SELECT 'null-srid', topology.UpdateTopologySRID('t5863', NULL);
SELECT 'after-null-srid', topology.GetTopologySRID('t5863');
SELECT 'missing-topo', topology.UpdateTopologySRID('t5863_missing', 3857);

SELECT 'update', topology.UpdateTopologySRID('t5863', 3857);

-- Remove the test trigger/RLS before regular edge DML tests below.
DROP TRIGGER forbid_edge_geom_update ON t5863.edge_data;
DROP POLICY p_deny ON t5863.edge_data;
ALTER TABLE t5863.edge_data DISABLE ROW LEVEL SECURITY;

SELECT 'after-topology',
  topology.GetTopologySRID('t5863'),
  (SELECT ST_Srid(tg) FROM t5863_feat.lines WHERE id = 1),
  (SELECT ST_SRID(tg::geometry) FROM t5863_feat.lines WHERE id = 1),
  (SELECT ST_SRID(tg::geometry) FROM t5863_feat.lines WHERE id = 2),
  (SELECT ST_Srid(tg) FROM t5863_feat.areas WHERE id = 1),
  (SELECT ST_SRID(tg::geometry) FROM t5863_feat.areas WHERE id = 1);
SELECT 'after-primitives',
  (SELECT DISTINCT ST_SRID(geom) FROM t5863.node),
  (SELECT DISTINCT ST_SRID(geom) FROM t5863.edge_data),
  (SELECT DISTINCT ST_SRID(mbr) FROM t5863.face WHERE mbr IS NOT NULL);
SELECT 'after-geom-cols', f_table_name, f_geometry_column, srid
FROM geometry_columns
WHERE f_table_schema = 't5863'
ORDER BY f_table_name;
SELECT 'after-typmods',
  (SELECT format_type(atttypid, atttypmod) FROM pg_attribute WHERE attrelid = 't5863.node'::regclass AND attname = 'geom'),
  (SELECT format_type(atttypid, atttypmod) FROM pg_attribute WHERE attrelid = 't5863.edge_data'::regclass AND attname = 'geom'),
  (SELECT format_type(atttypid, atttypmod) FROM pg_attribute WHERE attrelid = 't5863.face'::regclass AND attname = 'mbr');
SELECT 'after-edge-triggers', tg.tgname, tg.tgenabled, tg.tgfoid::regprocedure::text, obj_description(tg.oid, 'pg_trigger')
FROM pg_trigger tg
WHERE tg.tgrelid = 't5863.edge'::regclass AND NOT tg.tgisinternal
ORDER BY tg.tgname;
SELECT 'after-edge-trigger-count', count(*)
FROM pg_trigger tg
WHERE tg.tgrelid = 't5863.edge'::regclass AND NOT tg.tgisinternal;
SELECT 'after-edge-defaults', a.attname, pg_get_expr(d.adbin, d.adrelid)
FROM pg_attrdef d
JOIN pg_attribute a ON a.attrelid = d.adrelid AND a.attnum = d.adnum
WHERE d.adrelid = 't5863.edge'::regclass
ORDER BY a.attnum;
SELECT 'after-edge-comment', obj_description('t5863.edge'::regclass, 'pg_class');
SELECT 'after-edge-rules', rw.rulename, obj_description(rw.oid, 'pg_rewrite')
FROM pg_rewrite rw
WHERE rw.ev_class = 't5863.edge'::regclass AND rw.rulename <> '_RETURN'
ORDER BY rw.rulename;
SELECT 'validate-after-update', count(*) FROM topology.ValidateTopology('t5863');
SELECT 'edge-reloptions', reloptions
FROM pg_class c
JOIN pg_namespace n ON n.oid = c.relnamespace
WHERE n.nspname = 't5863' AND c.relname = 'edge';
SELECT 'edge-grant',
  has_table_privilege('t5863_reader', 't5863.edge', 'SELECT'),
  has_table_privilege('t5863_reader', 't5863.edge', 'SELECT WITH GRANT OPTION'),
  has_table_privilege('public', 't5863.edge', 'SELECT');
SELECT 'edge-column-grant',
  has_table_privilege('t5863_column_reader', 't5863.edge', 'SELECT'),
  has_column_privilege('t5863_column_reader', 't5863.edge', 'geom', 'SELECT');

-- External view dependency blocks SRID change cleanly, while same-SRID is a no-op.
CREATE VIEW t5863_feat.edge_dep AS SELECT edge_id, geom FROM t5863.edge;
SELECT 'same-srid-noop', topology.UpdateTopologySRID('t5863', 3857);
SELECT 'blocked-by-view', topology.UpdateTopologySRID('t5863', 4326);
SELECT 'after-blocked', topology.GetTopologySRID('t5863');
DROP VIEW t5863_feat.edge_dep;

-- New topology edits work with the updated SRID and reject the old SRID.
SELECT 'add-node-old-srid', topology.ST_AddIsoNode('t5863', 0, 'SRID=4326;POINT(2 2)'::geometry);
SELECT 'add-node3', topology.ST_AddIsoNode('t5863', 0, 'SRID=3857;POINT(2 0)'::geometry);
SELECT 'add-node4', topology.ST_AddIsoNode('t5863', 0, 'SRID=3857;POINT(3 0)'::geometry);
SELECT 'add-node5', topology.ST_AddIsoNode('t5863', 0, 'SRID=3857;POINT(4 0)'::geometry);
SELECT 'add-node6', topology.ST_AddIsoNode('t5863', 0, 'SRID=3857;POINT(5 0)'::geometry);

-- The restored edge view must retain SRID enforcement, column DEFAULT, INSERT RETURNING, COPY, and triggers.
INSERT INTO t5863.edge(start_node, end_node, next_left_edge, next_right_edge, left_face, right_face, geom)
VALUES (3, 4, -3, 3, 0, 0, 'SRID=4326;LINESTRING(2 0, 3 0)'::geometry)
RETURNING edge_id;

INSERT INTO t5863.edge(start_node, end_node, next_left_edge, next_right_edge, left_face, right_face, geom)
VALUES (3, 4, -3, 3, 0, 0, 'SRID=3857;LINESTRING(2 0, 3 0)'::geometry)
RETURNING edge_id, ST_SRID(geom);
SELECT 'view-insert', edge_id, ST_SRID(geom), abs_next_left_edge, abs_next_right_edge
FROM t5863.edge_data
WHERE edge_id = 3;

COPY t5863.edge (
  edge_id, start_node, end_node,
  next_left_edge, next_right_edge,
  left_face, right_face, geom
) FROM stdin;
4	5	6	-4	4	0	0	SRID=3857;LINESTRING(4 0, 5 0)
\.
UPDATE t5863.node SET containing_face = NULL WHERE node_id IN (3, 4, 5, 6);
SELECT 'view-copy', edge_id, ST_SRID(geom), abs_next_left_edge, abs_next_right_edge
FROM t5863.edge_data
WHERE edge_id = 4;

SELECT 'audit-log-count', count(*) FROM t5863_feat.audit_log;
SELECT 'validate-after-dml', count(*) FROM topology.ValidateTopology('t5863');

UPDATE t5863.edge SET next_left_edge = -1 WHERE edge_id = 4;
SELECT 'view-update-sync', edge_id, next_left_edge, abs_next_left_edge
FROM t5863.edge_data
WHERE edge_id = 4;

-- Custom INSTEAD OF INSERT trigger (#5119 workaround) is preserved without duplicating edge_insert.
SELECT 'create-custom-ins', topology.CreateTopology('t5863_custom_ins', 4326) > 0;
SELECT 'custom-ins-n1', topology.ST_AddIsoNode('t5863_custom_ins', 0, 'SRID=4326;POINT(0 0)'::geometry);
SELECT 'custom-ins-n2', topology.ST_AddIsoNode('t5863_custom_ins', 0, 'SRID=4326;POINT(1 1)'::geometry);
DROP TRIGGER edge_insert ON t5863_custom_ins.edge;
DROP FUNCTION t5863_custom_ins._edge_insert();
CREATE FUNCTION t5863_feat.custom_edge_ins_fn() RETURNS trigger
LANGUAGE plpgsql AS $$
BEGIN
  INSERT INTO t5863_custom_ins.edge_data (
    edge_id, start_node, end_node,
    next_left_edge, next_right_edge,
    left_face, right_face, geom
  ) VALUES (
    NEW.edge_id, NEW.start_node, NEW.end_node,
    NEW.next_left_edge, NEW.next_right_edge,
    NEW.left_face, NEW.right_face, NEW.geom
  )
  RETURNING
    edge_id, start_node, end_node,
    next_left_edge, next_right_edge,
    left_face, right_face, geom
  INTO NEW;
  RETURN NEW;
END $$;
CREATE TRIGGER custom_edge_ins
  INSTEAD OF INSERT ON t5863_custom_ins.edge
  FOR EACH ROW EXECUTE FUNCTION t5863_feat.custom_edge_ins_fn();
COMMENT ON TRIGGER custom_edge_ins ON t5863_custom_ins.edge IS 'Workaround trigger';
SELECT 'update-custom-ins', topology.UpdateTopologySRID('t5863_custom_ins', 3857);
SELECT 'custom-ins-triggers', tg.tgname, tg.tgfoid::regprocedure::text, obj_description(tg.oid, 'pg_trigger')
FROM pg_trigger tg
WHERE tg.tgrelid = 't5863_custom_ins.edge'::regclass AND NOT tg.tgisinternal
ORDER BY tg.tgname;
COPY t5863_custom_ins.edge (
  edge_id, start_node, end_node,
  next_left_edge, next_right_edge,
  left_face, right_face, geom
) FROM stdin;
1	1	2	-1	1	0	0	SRID=3857;LINESTRING(0 0, 1 1)
\.
UPDATE t5863_custom_ins.node SET containing_face = NULL WHERE node_id IN (1, 2);
SELECT 'custom-ins-copy', edge_id, ST_SRID(geom), abs_next_left_edge
FROM t5863_custom_ins.edge_data WHERE edge_id = 1;
SELECT 'custom-ins-validate', count(*) FROM topology.ValidateTopology('t5863_custom_ins');

SELECT 'create-z', topology.CreateTopology('t5863z', 4326, 0, true, 0, true) > 0;
SELECT 'update-z', topology.UpdateTopologySRID('t5863z', 3857);
SELECT 'z-typmods',
  (SELECT format_type(atttypid, atttypmod) FROM pg_attribute WHERE attrelid = 't5863z.node'::regclass AND attname = 'geom'),
  (SELECT format_type(atttypid, atttypmod) FROM pg_attribute WHERE attrelid = 't5863z.edge_data'::regclass AND attname = 'geom'),
  (SELECT format_type(atttypid, atttypmod) FROM pg_attribute WHERE attrelid = 't5863z.face'::regclass AND attname = 'mbr');

-- An empty topology still has primitive tables whose typmods must change and preserves standard view comment.
SELECT 'create-empty', topology.CreateTopology('t5863_empty', 4326) > 0;
GRANT SELECT ON t5863_empty.edge TO PUBLIC;
SELECT 'update-empty', topology.UpdateTopologySRID('t5863_empty', 3857);
SELECT 'named-args', topology.UpdateTopologySRID(toponame => 't5863_empty', srid => 4326);
SELECT 'empty-srid', topology.GetTopologySRID('t5863_empty'),
  has_table_privilege('public', 't5863_empty.edge', 'SELECT'),
  obj_description('t5863_empty.edge'::regclass, 'pg_class');

-- Explicitly cleared NULL comments on edge view and columns stay NULL, while untouched comments survive.
SELECT 'create-null-comments', topology.CreateTopology('t5863_null_comments', 4326) > 0;
COMMENT ON VIEW t5863_null_comments.edge IS NULL;
COMMENT ON COLUMN t5863_null_comments.edge.start_node IS NULL;
SELECT 'update-null-comments', topology.UpdateTopologySRID('t5863_null_comments', 3857);
SELECT 'after-null-comments',
  obj_description('t5863_null_comments.edge'::regclass, 'pg_class') IS NULL,
  (SELECT col_description('t5863_null_comments.edge'::regclass, a.attnum) IS NULL
   FROM pg_attribute a
   WHERE a.attrelid = 't5863_null_comments.edge'::regclass
     AND a.attname = 'start_node'
     AND NOT a.attisdropped),
  (SELECT col_description('t5863_null_comments.edge'::regclass, a.attnum)
   FROM pg_attribute a
   WHERE a.attrelid = 't5863_null_comments.edge'::regclass
     AND a.attname = 'edge_id'
     AND NOT a.attisdropped);

SELECT 'create-unknown', topology.CreateTopology('t5863_unknown', 4326) > 0;
SELECT 'invalid-srid', topology.UpdateTopologySRID('t5863_unknown', 999000);
SELECT 'unknown-srid', topology.UpdateTopologySRID('t5863_unknown', 0);
SELECT 'after-unknown-srid', topology.GetTopologySRID('t5863_unknown');
SET client_min_messages TO NOTICE;
SELECT 'negative-srid', topology.UpdateTopologySRID('t5863_unknown', -1);
SET client_min_messages TO WARNING;
SELECT 'after-negative-srid', topology.GetTopologySRID('t5863_unknown');

-- Quoted topology name, empty search_path, and PREPAREd parameters.
SELECT 'create-quoted', topology.CreateTopology('t5863 "Quoted".Topo', 4326) > 0;
SELECT 'quoted-node', topology.ST_AddIsoNode('t5863 "Quoted".Topo', 0, 'SRID=4326;POINT(0 0)'::geometry);
SELECT pg_catalog.current_setting('search_path') AS saved_sp \gset
PREPARE u_srid(name, integer) AS SELECT topology.UpdateTopologySRID($1, $2);
SET search_path = '';
SELECT 'prepared-empty-sp', * FROM (SELECT topology.UpdateTopologySRID('t5863 "Quoted".Topo', 3857)) AS t;
EXECUTE u_srid('t5863 "Quoted".Topo', 4326);
SELECT 'restored-sp', pg_catalog.set_config('search_path', :'saved_sp', false) = :'saved_sp';
DEALLOCATE u_srid;
SELECT 'after-quoted', topology.GetTopologySRID('t5863 "Quoted".Topo'),
  (SELECT ST_SRID(geom) FROM "t5863 ""Quoted"".Topo".node);

-- Missing primitive table fails cleanly without mutating topology metadata.
SELECT 'create-broken', topology.CreateTopology('t5863_broken', 4326) > 0;
DROP TABLE t5863_broken.face CASCADE;
SELECT 'broken-update', topology.UpdateTopologySRID('t5863_broken', 3857);
SELECT 'after-broken', topology.GetTopologySRID('t5863_broken');

ALTER DEFAULT PRIVILEGES IN SCHEMA t5863 REVOKE SELECT ON TABLES FROM t5863_column_reader;
ALTER DEFAULT PRIVILEGES IN SCHEMA t5863 REVOKE SELECT ON TABLES FROM PUBLIC;
SELECT topology.DropTopology('t5863_broken');
SELECT topology.DropTopology('t5863 "Quoted".Topo');
SELECT topology.DropTopology('t5863_unknown');
SELECT topology.DropTopology('t5863z');
SELECT topology.DropTopology('t5863_empty');
SELECT topology.DropTopology('t5863_null_comments');
SELECT topology.DropTopology('t5863_custom_ins');
SELECT topology.DropTopology('t5863');
DROP SCHEMA t5863_feat CASCADE;
DROP ROLE t5863_column_reader;
DROP ROLE t5863_reader;

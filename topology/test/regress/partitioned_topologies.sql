\set VERBOSITY terse
SET client_min_messages TO WARNING;

BEGIN;

-- Partitioned feature tables backed by independent disconnected topologies (#5873)
CREATE SCHEMA s5873;

SELECT topology.CreateTopology('t5873_a', 0) > 0 AS a_ok;
SELECT topology.CreateTopology('t5873_b', 0) > 0 AS b_ok;

CREATE TABLE s5873.parcels (
  shard integer NOT NULL,
  fid bigint NOT NULL,
  tg topology.TopoGeometry,
  PRIMARY KEY (shard, fid)
) PARTITION BY LIST (shard);

CREATE TABLE s5873.parcels_a (
  shard integer NOT NULL CHECK (shard = 1),
  fid bigint NOT NULL
);

CREATE TABLE s5873.parcels_b (
  shard integer NOT NULL CHECK (shard = 2),
  fid bigint NOT NULL
);

-- Register each leaf with its own topology before attaching to the parent
SELECT topology.AddTopoGeometryColumn('t5873_a', 's5873', 'parcels_a', 'tg', 'POLYGON') AS layer_a;
SELECT topology.AddTopoGeometryColumn('t5873_b', 's5873', 'parcels_b', 'tg', 'POLYGON') AS layer_b;

ALTER TABLE s5873.parcels ATTACH PARTITION s5873.parcels_a FOR VALUES IN (1);
ALTER TABLE s5873.parcels ATTACH PARTITION s5873.parcels_b FOR VALUES IN (2);

-- FindLayers discovers all leaf layer registrations across the partition tree
SELECT 'findlayers_parent', l.ordinality, t.name, l.layer_id, l.schema_name, l.table_name, l.feature_column, l.feature_type
FROM topology.FindLayers('s5873.parcels'::regclass, 'tg') WITH ORDINALITY AS l
JOIN topology.topology t ON t.id = l.topology_id
ORDER BY l.ordinality;

SELECT 'findlayers_leaf', t.name, l.layer_id, l.table_name
FROM topology.FindLayers('s5873.parcels_a'::regclass, 'tg') l
JOIN topology.topology t ON t.id = l.topology_id;

SELECT 'findlayers_missing', count(*)
FROM topology.FindLayers('s5873.parcels'::regclass, 'no_such_col');

-- Column-name matching stays case-sensitive under a nondeterministic ICU collation
DO $$
DECLARE
  cnt bigint;
BEGIN
  BEGIN
    CREATE COLLATION s5873.ci_col (provider = icu, locale = 'und-u-ks-level2', deterministic = false);
  EXCEPTION
    WHEN feature_not_supported OR undefined_object THEN
      RETURN;
  END;

  SELECT count(*) INTO cnt
  FROM topology.FindLayers('s5873.parcels'::regclass, 'TG'::name COLLATE s5873.ci_col);
  IF cnt <> 0 THEN
    RAISE EXCEPTION 'Expected 0 rows for ''TG'' under nondeterministic ICU collation, got %', cnt;
  END IF;

  SELECT count(*) INTO cnt
  FROM topology.FindLayers('s5873.parcels'::regclass, 'tg'::name COLLATE s5873.ci_col);
  IF cnt <> 2 THEN
    RAISE EXCEPTION 'Expected 2 rows for ''tg'' under nondeterministic ICU collation, got %', cnt;
  END IF;

  DROP COLLATION s5873.ci_col;
END $$;

SELECT 'findlayers_null', count(*)
FROM topology.FindLayers(NULL::regclass, 'tg');

SELECT 'findlayer_parent_singular_is_null',
       (topology.FindLayer('s5873.parcels'::regclass, 'tg')).layer_id IS NULL;

-- FindLayers also works on ordinary (non-partitioned) registered tables
CREATE TABLE s5873.regular_parcels (
  fid bigint NOT NULL
);
SELECT 'findlayers_regular_same_stmt', count(*)
FROM topology.FindLayers(
  's5873.regular_parcels'::regclass,
  CASE WHEN topology.AddTopoGeometryColumn(
    't5873_a', 's5873.regular_parcels'::regclass,
    'tg', 'POLYGON'
  ) > 0 THEN 'tg'::name END
);
SELECT 'findlayers_regular', t.name, l.layer_id, l.table_name
FROM topology.FindLayers('s5873.regular_parcels'::regclass, 'tg') l
JOIN topology.topology t ON t.id = l.topology_id;
SELECT topology.DropTopoGeometryColumn('s5873', 'regular_parcels', 'tg');
DROP TABLE s5873.regular_parcels;

-- Registered partitioned parent is returned once by FindLayers (and found by FindLayer)
CREATE TABLE s5873.reg_parent (
  shard integer NOT NULL,
  fid bigint NOT NULL
) PARTITION BY LIST (shard);
CREATE TABLE s5873.reg_child PARTITION OF s5873.reg_parent FOR VALUES IN (1);
SELECT topology.AddTopoGeometryColumn('t5873_a', 's5873.reg_parent'::regclass, 'tg', 'POLYGON') > 0 AS reg_parent_ok;
SELECT 'findlayers_registered_parent', count(*), min(l.table_name)
FROM topology.FindLayers('s5873.reg_parent'::regclass, 'tg') l;
SELECT 'findlayer_registered_parent', (topology.FindLayer('s5873.reg_parent'::regclass, 'tg')).table_name;
SELECT topology.DropTopoGeometryColumn('s5873', 'reg_parent', 'tg');
DROP TABLE s5873.reg_parent;

-- Route writes through the partitioned parent into independent topologies
INSERT INTO s5873.parcels (shard, fid, tg) VALUES
  (1, 10, topology.toTopoGeom('POLYGON((0 0,0 10,10 10,10 0,0 0))', 't5873_a', 1)),
  (2, 20, topology.toTopoGeom('POLYGON((100 0,100 10,110 10,110 0,100 0))', 't5873_b', 1));

SELECT 'parent_geom', shard, fid, t.name, ST_AsText(tg::geometry)
FROM s5873.parcels p
JOIN topology.topology t ON t.id = topology_id(p.tg)
ORDER BY shard, fid;

SELECT 'parent_envelope', shard, fid, ST_AsText(topology.Envelope(tg))
FROM s5873.parcels
ORDER BY shard, fid;

SELECT 'parent_findlayer_tg', shard, fid, (topology.FindLayer(tg)).table_name
FROM s5873.parcels
ORDER BY shard, fid;

SELECT 'parent_extent', ST_AsText(topology.ST_Extent(tg))
FROM s5873.parcels;

SELECT 'parent_union', ST_AsText(ST_Normalize(ST_Union(tg::geometry ORDER BY shard)))
FROM s5873.parcels;

SELECT 'shard_pruned', shard, fid, t.name, ST_AsText(tg::geometry)
FROM s5873.parcels p
JOIN topology.topology t ON t.id = topology_id(p.tg)
WHERE shard = 2;

-- Inserting a TopoGeometry from the wrong topology into a shard fails
DO $$
BEGIN
  INSERT INTO s5873.parcels (shard, fid, tg)
  VALUES (1, 99, topology.toTopoGeom('POLYGON((20 0,20 10,30 10,30 0,20 0))', 't5873_b', 1));
  RAISE EXCEPTION 'Expected wrong-topology insert into shard 1 to fail';
EXCEPTION
  WHEN check_violation THEN
    IF SQLERRM !~ 'check_topogeom_tg' THEN
      RAISE EXCEPTION 'Unexpected check_violation: %', SQLERRM;
    END IF;
END $$;

-- Verify partition pruning actually excludes parcels_a in the query plan
DO $$
DECLARE
  plan text := '';
  rec record;
BEGIN
  SET LOCAL constraint_exclusion = off;
  SET LOCAL enable_partition_pruning = on;
  FOR rec IN EXECUTE 'EXPLAIN (COSTS OFF) SELECT shard, fid FROM s5873.parcels WHERE shard = 2' LOOP
    plan := plan || rec."QUERY PLAN" || E'\n';
  END LOOP;
  IF plan ~ 'parcels_a' OR plan !~ 'parcels_b' THEN
    RAISE EXCEPTION 'Expected partition pruning to scan only parcels_b, got:%', E'\n' || plan;
  END IF;
END $$;

-- Cross-topology TopoGeometry ST_Union fails; aggregating tg::geometry succeeds
DO $$
BEGIN
  PERFORM topology.ST_Union(tg) FROM s5873.parcels;
  RAISE EXCEPTION 'Expected cross-topology ST_Union(TopoGeometry) to fail';
EXCEPTION
  WHEN OTHERS THEN
    IF SQLERRM !~ 'same topology' THEN
      RAISE EXCEPTION 'Unexpected cross-topology ST_Union error: %', SQLERRM;
    END IF;
END $$;

-- Cross-shard ST_Union(tg::geometry) rejects mixed 2D/3D shards even with the same SRID
SELECT topology.CreateTopology('t5873_xy', 0, 0, false) > 0 AS xy_ok;
SELECT topology.CreateTopology('t5873_z', 0, 0, true) > 0 AS z_ok;
CREATE TABLE s5873.dim_parcels (
  shard integer NOT NULL,
  fid bigint NOT NULL,
  tg topology.TopoGeometry
) PARTITION BY LIST (shard);
CREATE TABLE s5873.dim_xy (
  shard integer NOT NULL CHECK (shard = 1),
  fid bigint NOT NULL
);
CREATE TABLE s5873.dim_xyz (
  shard integer NOT NULL CHECK (shard = 2),
  fid bigint NOT NULL
);
SELECT topology.AddTopoGeometryColumn('t5873_xy', 's5873.dim_xy'::regclass, 'tg', 'POLYGON') > 0 AS dim_xy_ok;
SELECT topology.AddTopoGeometryColumn('t5873_z', 's5873.dim_xyz'::regclass, 'tg', 'POLYGON') > 0 AS dim_xyz_ok;
ALTER TABLE s5873.dim_parcels ATTACH PARTITION s5873.dim_xy FOR VALUES IN (1);
ALTER TABLE s5873.dim_parcels ATTACH PARTITION s5873.dim_xyz FOR VALUES IN (2);
INSERT INTO s5873.dim_parcels (shard, fid, tg) VALUES
  (1, 1, topology.toTopoGeom('POLYGON((0 0,0 5,5 5,5 0,0 0))', 't5873_xy',
    (SELECT layer_id FROM topology.FindLayers('s5873.dim_xy'::regclass, 'tg')))),
  (2, 2, topology.toTopoGeom('POLYGON Z((10 0 1,10 5 1,15 5 1,15 0 1,10 0 1))', 't5873_z',
    (SELECT layer_id FROM topology.FindLayers('s5873.dim_xyz'::regclass, 'tg'))));
DO $$
BEGIN
  PERFORM ST_Union(tg::geometry) FROM s5873.dim_parcels;
  RAISE EXCEPTION 'Expected mixed 2D/3D ST_Union(tg::geometry) to fail';
EXCEPTION
  WHEN OTHERS THEN
    IF SQLERRM !~ 'mixed dimension geometries' THEN
      RAISE EXCEPTION 'Unexpected mixed-dimension ST_Union error: %', SQLERRM;
    END IF;
END $$;
SELECT 'mixed_dim_force2d_union', ST_AsText(ST_Normalize(ST_Union(ST_Force2D(tg::geometry) ORDER BY shard)))
FROM s5873.dim_parcels;
ALTER TABLE s5873.dim_parcels DETACH PARTITION s5873.dim_xy;
ALTER TABLE s5873.dim_parcels DETACH PARTITION s5873.dim_xyz;
SELECT topology.DropTopoGeometryColumn('s5873', 'dim_xy', 'tg');
SELECT topology.DropTopoGeometryColumn('s5873', 'dim_xyz', 'tg');
DROP TABLE s5873.dim_parcels, s5873.dim_xy, s5873.dim_xyz;
SELECT topology.DropTopology('t5873_xy');
SELECT topology.DropTopology('t5873_z');

-- Multi-level subpartition tree discovery and (topology_id, layer_id) ordering via FindLayers
CREATE TABLE s5873.sub_root (
  a integer NOT NULL,
  b integer NOT NULL,
  tg topology.TopoGeometry
) PARTITION BY LIST (a);
CREATE TABLE s5873.sub_mid (
  a integer NOT NULL,
  b integer NOT NULL,
  tg topology.TopoGeometry
) PARTITION BY LIST (b);
CREATE TABLE s5873.sub_leaf_1 (
  a integer NOT NULL CHECK (a = 1),
  b integer NOT NULL CHECK (b = 1)
);
CREATE TABLE s5873.sub_leaf_2 (
  a integer NOT NULL CHECK (a = 1),
  b integer NOT NULL CHECK (b = 2)
);
SELECT topology.AddTopoGeometryColumn('t5873_a', 's5873.sub_leaf_2'::regclass, 'tg', 'POLYGON') AS layer_sub_2;
SELECT topology.AddTopoGeometryColumn('t5873_a', 's5873.sub_leaf_1'::regclass, 'tg', 'POLYGON') AS layer_sub_1;
ALTER TABLE s5873.sub_mid ATTACH PARTITION s5873.sub_leaf_1 FOR VALUES IN (1);
ALTER TABLE s5873.sub_mid ATTACH PARTITION s5873.sub_leaf_2 FOR VALUES IN (2);
ALTER TABLE s5873.sub_root ATTACH PARTITION s5873.sub_mid FOR VALUES IN (1);
SELECT 'findlayers_subpartition', l.ordinality, t.name, l.layer_id, l.table_name
FROM topology.FindLayers('s5873.sub_root'::regclass, 'tg') WITH ORDINALITY AS l
JOIN topology.topology t ON t.id = l.topology_id
ORDER BY l.ordinality;
ALTER TABLE s5873.sub_mid DETACH PARTITION s5873.sub_leaf_1;
ALTER TABLE s5873.sub_mid DETACH PARTITION s5873.sub_leaf_2;
ALTER TABLE s5873.sub_root DETACH PARTITION s5873.sub_mid;
SELECT topology.DropTopoGeometryColumn('s5873', 'sub_leaf_1', 'tg');
SELECT topology.DropTopoGeometryColumn('s5873', 'sub_leaf_2', 'tg');
DROP TABLE s5873.sub_root, s5873.sub_mid, s5873.sub_leaf_1, s5873.sub_leaf_2;

-- Mixed-topology SQL view helper with composite identity preservation
CREATE VIEW s5873.all_faces AS
SELECT t.id AS topology_id, t.name AS topology_name, f.face_id, f.mbr
FROM t5873_a.face f
JOIN pg_catalog.pg_class c ON c.oid = f.tableoid
JOIN pg_catalog.pg_namespace n ON n.oid = c.relnamespace
JOIN topology.topology t ON t.name = n.nspname
WHERE f.face_id > 0
UNION ALL
SELECT t.id AS topology_id, t.name AS topology_name, f.face_id, f.mbr
FROM t5873_b.face f
JOIN pg_catalog.pg_class c ON c.oid = f.tableoid
JOIN pg_catalog.pg_namespace n ON n.oid = c.relnamespace
JOIN topology.topology t ON t.name = n.nspname
WHERE f.face_id > 0;

SELECT 'all_faces', topology_name, face_id, ST_AsText(mbr)
FROM s5873.all_faces
ORDER BY topology_id, face_id;

SELECT 'all_faces_composite_unique',
       count(*) AS total_rows,
       count(DISTINCT face_id) AS distinct_local_ids,
       count(DISTINCT (topology_id, face_id)) AS distinct_composite_ids
FROM s5873.all_faces;

-- Renaming a topology and reusing its old name preserves view shard identity
SELECT topology.RenameTopology('t5873_a', 't5873_a_renamed');
SELECT topology.CreateTopology('t5873_a', 0) > 0 AS reused_name_ok;
SELECT 'all_faces_after_rename',
       topology_name,
       topology_id = topology.GetTopologyId('t5873_a_renamed') AS matches_renamed_id,
       topology_id <> topology.GetTopologyId('t5873_a') AS distinct_from_reused_id,
       face_id,
       ST_AsText(mbr)
FROM s5873.all_faces
ORDER BY topology_id, face_id;
SELECT topology.DropTopology('t5873_a');
SELECT topology.RenameTopology('t5873_a_renamed', 't5873_a');

-- Dropping a registered column while still attached fails until detached
DO $$
BEGIN
  PERFORM topology.DropTopoGeometryColumn('s5873', 'parcels_a', 'tg');
  RAISE EXCEPTION 'Expected DropTopoGeometryColumn on attached partition to fail';
EXCEPTION
  WHEN OTHERS THEN
    IF SQLERRM !~ 'inherited column' THEN
      RAISE EXCEPTION 'Unexpected DropTopoGeometryColumn error: %', SQLERRM;
    END IF;
END $$;

-- Lifecycle: detach leaves before dropping TopoGeometry columns and topologies
DROP VIEW s5873.all_faces;
ALTER TABLE s5873.parcels DETACH PARTITION s5873.parcels_a;
SELECT 'findlayers_after_detach_a', t.name, l.layer_id, l.table_name
FROM topology.FindLayers('s5873.parcels'::regclass, 'tg') l
JOIN topology.topology t ON t.id = l.topology_id
ORDER BY t.name, l.layer_id;
ALTER TABLE s5873.parcels DETACH PARTITION s5873.parcels_b;
SELECT 'findlayers_after_detach_all', count(*)
FROM topology.FindLayers('s5873.parcels'::regclass, 'tg');
SAVEPOINT before_temp_oid;
CREATE TEMP TABLE oid (i integer);
SELECT 'findlayers_temp_oid_shadow', count(*)
FROM topology.FindLayers('pg_catalog.pg_class'::regclass, 'tg');
ROLLBACK TO before_temp_oid;
SELECT topology.DropTopoGeometryColumn('s5873', 'parcels_a', 'tg');
SELECT topology.DropTopoGeometryColumn('s5873', 'parcels_b', 'tg');
DROP TABLE s5873.parcels;
DROP TABLE s5873.parcels_a;
DROP TABLE s5873.parcels_b;
DROP SCHEMA s5873;
SELECT topology.DropTopology('t5873_a');
SELECT topology.DropTopology('t5873_b');

ROLLBACK;

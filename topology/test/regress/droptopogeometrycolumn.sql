set client_min_messages to ERROR;

-- Drop corrupted topology (with missing layer tables)
-- See http://trac.osgeo.org/postgis/ticket/3016
SELECT NULL FROM topology.CreateTopology('t3016');
CREATE TABLE t3016f (id int);
SELECT NULL FROM topology.AddTopoGeometryColumn('t3016', 'public', 't3016f', 'g', 'LINE');
DROP TABLE t3016.relation;
SELECT 't3016.drop', topology.DropTopoGeometryColumn('public','t3016f','g');
SELECT 't3016', 'UNEXPECTED LAYER', * FROM topology.layer WHERE table_name = 't5118f';
DROP TABLE t3016f;
SELECT NULL FROM topology.DropTopology('t3016');

-- Drop corrupted topology (with missing layer sequence)
-- See http://trac.osgeo.org/postgis/ticket/5118
SELECT NULL FROM topology.CreateTopology('t5118');
CREATE TABLE t5118f (id int);
SELECT NULL FROM topology.AddTopoGeometryColumn('t5118', 'public', 't5118f', 'g', 'LINE');
INSERT INTO t5118f(g) SELECT toTopoGeom('LINESTRING(0 0, 10 0)', 't5118', 1);
DROP SEQUENCE t5118.topogeo_s_1;
SELECT 't5118.drop', topology.DropTopoGeometryColumn('public','t5118f','g');
SELECT 't5118', 'UNEXPECTED LAYER', * FROM topology.layer WHERE table_name = 't5118f';
DROP TABLE t5118f;
SELECT NULL FROM topology.DropTopology('t5118');

-- Refuse to drop a child layer referenced by parent layers, preserving
-- feature column, sequence, topology.layer metadata, and relation rows.
SELECT NULL FROM topology.CreateTopology('t9');
CREATE TABLE t9_base (id int);
CREATE TABLE t9_mid (id int);
CREATE TABLE t9_top (id int);
CREATE TABLE t9_sib (id int);

SELECT 't9.base', topology.AddTopoGeometryColumn('t9', 'public', 't9_base', 'g', 'POINT');
SELECT 't9.mid', topology.AddTopoGeometryColumn('t9', 'public', 't9_mid', 'g', 'POINT', 1);
SELECT 't9.top', topology.AddTopoGeometryColumn('t9', 'public', 't9_top', 'g', 'POINT', 2);
SELECT 't9.sib', topology.AddTopoGeometryColumn('t9', 'public', 't9_sib', 'g', 'POINT', 1);

CREATE FUNCTION t9_try_drop_col(s text, t text, c text)
RETURNS text AS $$
BEGIN
  RETURN topology.DropTopoGeometryColumn(s, t, c);
EXCEPTION WHEN OTHERS THEN
  RETURN SQLSTATE || ': ' || SQLERRM;
END
$$ LANGUAGE plpgsql;

CREATE FUNCTION t9_try_delete_layer(tid int, lid int)
RETURNS text AS $$
BEGIN
  DELETE FROM topology.layer WHERE topology_id = tid AND layer_id = lid;
  RETURN 'deleted';
EXCEPTION WHEN OTHERS THEN
  RETURN SQLSTATE || ': ' || SQLERRM;
END
$$ LANGUAGE plpgsql;

-- Empty parent blocks dropping child layer 1, and direct DELETE is rejected by layer_child_fkey
SELECT 't9.drop-base-empty-parent', t9_try_drop_col('public', 't9_base', 'g');
SELECT 't9.delete-child-layer-fk',
  t9_try_delete_layer(topology.GetTopologyId('t9'), 1);

-- Upgrade hook on clean metadata adds validated layer_child_fkey
BEGIN;
CREATE FUNCTION _postgis_topology_upgrade_domain_type(text, text, text, text)
RETURNS void AS $$ $$ LANGUAGE sql;
ALTER TABLE topology.layer DROP CONSTRAINT layer_child_fkey;
\i :top_builddir/topology/topology_after_upgrade.sql
SELECT 't9.upgrade-clean', convalidated
FROM pg_catalog.pg_constraint
WHERE conrelid = 'topology.layer'::regclass
  AND conname = 'layer_child_fkey';
SELECT 't9.upgrade-clean-fk-enforced',
  t9_try_delete_layer(topology.GetTopologyId('t9'), 1) LIKE '23503: %';
ROLLBACK;

-- Upgrade hook with pre-existing orphaned child_id adds layer_child_fkey NOT VALID
-- with a warning, while still enforcing FK deletion checks for valid parents.
BEGIN;
CREATE FUNCTION _postgis_topology_upgrade_domain_type(text, text, text, text)
RETURNS void AS $$ $$ LANGUAGE sql;
ALTER TABLE topology.layer DROP CONSTRAINT layer_child_fkey;
INSERT INTO topology.layer(
  topology_id, layer_id, schema_name, table_name, feature_column,
  feature_type, level, child_id
)
VALUES (topology.GetTopologyId('t9'), 999, 'public', 't9_orphan', 'g', 1, 1, 998);
SET LOCAL client_min_messages TO WARNING;
\i :top_builddir/topology/topology_after_upgrade.sql
SET LOCAL client_min_messages TO ERROR;
SELECT 't9.upgrade-orphan', convalidated
FROM pg_catalog.pg_constraint
WHERE conrelid = 'topology.layer'::regclass
  AND conname = 'layer_child_fkey';
SELECT 't9.upgrade-orphan-fk-enforced',
  t9_try_delete_layer(topology.GetTopologyId('t9'), 1) LIKE '23503: %';
SELECT 't9.upgrade-orphan-drop-col',
  t9_try_drop_col('public', 't9_base', 'g') LIKE 'P0001: %';
ROLLBACK;

-- Populate base, mid, top, and sib layers; populated parent also blocks child drop
INSERT INTO t9_base (id, g) VALUES (1, topology.toTopoGeom('POINT(0 0)', 't9', 1));
INSERT INTO t9_mid (id, g)
  SELECT 1, topology.CreateTopoGeom('t9', 1, 2, ARRAY[ARRAY[(g).id, 1]]::topology.topoelementarray)
  FROM t9_base;
INSERT INTO t9_top (id, g)
  SELECT 1, topology.CreateTopoGeom('t9', 1, 3, ARRAY[ARRAY[(g).id, 2]]::topology.topoelementarray)
  FROM t9_mid;
INSERT INTO t9_sib (id, g)
  SELECT 1, topology.CreateTopoGeom('t9', 1, 4, ARRAY[ARRAY[(g).id, 1]]::topology.topoelementarray)
  FROM t9_base;

SELECT 't9.drop-base-populated', t9_try_drop_col('public', 't9_base', 'g');
SELECT 't9.drop-mid-populated', t9_try_drop_col('public', 't9_mid', 'g');

-- Verify failed drop left column, sequence, layer metadata, and relations intact
SELECT 't9.preserved',
  EXISTS (
    SELECT 1 FROM pg_attribute
    WHERE attrelid = 'public.t9_base'::regclass AND attname = 'g' AND NOT attisdropped
  ) AS col_exists,
  to_regclass('t9.topogeo_s_1') IS NOT NULL AS seq_exists,
  (SELECT count(*) = 4 FROM topology.layer WHERE topology_id = topology.GetTopologyId('t9')) AS layers_intact,
  (SELECT count(*) > 0 FROM t9.relation WHERE layer_id = 1) AS rel_intact;

-- Dropping unreferenced layers succeeds under REPEATABLE READ and SERIALIZABLE
BEGIN ISOLATION LEVEL REPEATABLE READ;
SELECT 't9.drop-top-repeatable-read', topology.DropTopoGeometryColumn('public', 't9_top', 'g');
COMMIT;

BEGIN ISOLATION LEVEL SERIALIZABLE;
SELECT 't9.drop-mid-serializable', topology.DropTopoGeometryColumn('public', 't9_mid', 'g');
COMMIT;

-- Dropping top and mid leaves sib still referencing base
SELECT 't9.drop-base-one-parent', t9_try_drop_col('public', 't9_base', 'g');

-- Dropping sib allows base to be dropped cleanly
SELECT 't9.drop-sib', topology.DropTopoGeometryColumn('public', 't9_sib', 'g');
SELECT 't9.drop-base-ok', topology.DropTopoGeometryColumn('public', 't9_base', 'g');

DROP FUNCTION t9_try_delete_layer(int, int);
DROP FUNCTION t9_try_drop_col(text, text, text);
DROP TABLE t9_sib, t9_top, t9_mid, t9_base;
SELECT 't9.drop-topo', topology.DropTopology('t9');

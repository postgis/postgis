set client_min_messages to ERROR;

SELECT NULL FROM topology.CreateTopology('t1185');

CREATE TABLE t1185f(id int);
SELECT 'point_layer', topology.AddTopoGeometryColumn('t1185', 'public', 't1185f', 'g_point', 'POINT');
SELECT 'line_layer', topology.AddTopoGeometryColumn('t1185', 'public', 't1185f', 'g_line', 'LINE');

INSERT INTO t1185f(id, g_point, g_line)
VALUES (
  1,
  topology.toTopoGeom('POINT(0 0)'::geometry, 't1185', 1),
  topology.toTopoGeom('LINESTRING(0 0, 1 0)'::geometry, 't1185', 2)
);

CREATE TABLE t1185_parent(id int);
SELECT 'parent_layer', topology.AddTopoGeometryColumn('t1185', 'public', 't1185_parent', 'g_parent', 'POINT', 1);

CREATE OR REPLACE FUNCTION t1185_try_drop_topogeometry_table()
RETURNS text AS
$$
BEGIN
  PERFORM topology.DropTopoGeometryTable('public', 't1185f');
  RETURN 'dropped';
EXCEPTION WHEN OTHERS THEN
  RETURN SQLSTATE || ': ' || SQLERRM;
END
$$
LANGUAGE 'plpgsql';

SELECT 'parent-block',
  t1185_try_drop_topogeometry_table() =
    'P0001: Cannot drop public.t1185f because layer 1 is referenced by hierarchical layer 3 (public.t1185_parent.g_parent)';

SELECT 'parent-still-registered', count(*) = 3
FROM topology.layer
WHERE topology_id = id(topology.findTopology('t1185'));

SELECT '#1185.drop-parent-column', topology.DropTopoGeometryColumn('public', 't1185_parent', 'g_parent');

CREATE VIEW t1185_view AS SELECT g_point FROM t1185f;
SELECT 'dependent-view-blocks-drop',
  t1185_try_drop_topogeometry_table() LIKE '2BP01: %';
SELECT 'dependent-view-state-preserved',
  to_regclass('public.t1185f') IS NOT NULL
  AND to_regclass('public.t1185_view') IS NOT NULL
  AND (SELECT count(*) = 2 FROM topology.layer WHERE schema_name = 'public' AND table_name = 't1185f')
  AND (SELECT count(*) > 0 FROM t1185.relation);
DROP VIEW t1185_view;

CREATE TABLE t1185_empty(id int);
SELECT '#1185.empty', topology.DropTopoGeometryTable('t1185_empty');
SELECT '#1185.null', topology.DropTopoGeometryTable(NULL::varchar) IS NULL;

CREATE TEMP TABLE t1185_temp(id int);
SELECT 'temp-layer', topology.AddTopoGeometryColumn('t1185', 'pg_temp', 't1185_temp', 'g', 'POINT');
SELECT '#1185.temp', topology.DropTopoGeometryTable('pg_temp', 't1185_temp')
  LIKE 'pg_temp%.t1185_temp dropped.';
SELECT 'temp-name-resolved', to_regclass('pg_temp.t1185_temp') IS NULL
  AND NOT EXISTS (SELECT 1 FROM topology.layer WHERE table_name = 't1185_temp');

DO $$
DECLARE
  long_name text := repeat('x', 63);
  long_layer_id int;
  drop_msg text;
  rel_cnt int;
BEGIN
  EXECUTE format('CREATE TABLE public.%I (id integer)', long_name);
  long_layer_id := topology.AddTopoGeometryColumn('t1185', 'public', long_name, 'g', 'POINT');
  EXECUTE format(
    'INSERT INTO public.%I (id, g) VALUES (1, topology.toTopoGeom(''POINT(2 2)''::geometry, ''t1185'', $1))',
    long_name
  ) USING long_layer_id;
  drop_msg := topology.DropTopoGeometryTable('public', long_name || 'x');
  IF drop_msg <> format('%I.%I dropped.', 'public', long_name) THEN
    RAISE EXCEPTION 'Unexpected 63-byte drop message: %', drop_msg;
  END IF;
  IF to_regclass(format('%I.%I', 'public', long_name)) IS NOT NULL THEN
    RAISE EXCEPTION '63-byte table name was not resolved before drop';
  END IF;
  IF EXISTS (
    SELECT 1 FROM topology.layer
    WHERE schema_name = 'public' AND table_name = long_name
  ) THEN
    RAISE EXCEPTION '63-byte table layer was not cleaned up';
  END IF;
  EXECUTE format('SELECT count(*) FROM t1185.relation WHERE layer_id = $1')
    INTO rel_cnt USING long_layer_id;
  IF rel_cnt <> 0 THEN
    RAISE EXCEPTION '63-byte table relation rows remained: %', rel_cnt;
  END IF;
END;
$$;

CREATE TABLE t1185_search_path(id int);
SELECT 'search-path-layer', topology.AddTopoGeometryColumn('t1185', 'public', 't1185_search_path', 'g', 'POINT');
BEGIN;
SET LOCAL search_path = '';
DO $$
BEGIN
  BEGIN
    PERFORM topology.DropTopoGeometryTable('t1185_search_path');
    RAISE EXCEPTION 'unqualified DropTopoGeometryTable should fail when search_path is empty';
  EXCEPTION WHEN SQLSTATE 'P0001' THEN
    IF SQLERRM <> 'No schema has been selected' THEN
      RAISE;
    END IF;
  END;
END;
$$;
SELECT '#1185.empty-search-path-qualified',
  topology.DropTopoGeometryTable('public', 't1185_search_path');
COMMIT;
SELECT 'search-path-dropped',
  to_regclass('public.t1185_search_path') IS NULL
  AND NOT EXISTS (SELECT 1 FROM topology.layer WHERE table_name = 't1185_search_path');

CREATE TABLE t1185_empty_partitioned(id int) PARTITION BY RANGE (id);
DO $$
BEGIN
  BEGIN
    PERFORM topology.DropTopoGeometryTable('public', 't1185_empty_partitioned');
    RAISE EXCEPTION 'empty partitioned table should be rejected';
  EXCEPTION WHEN SQLSTATE 'P0001' THEN
    IF SQLERRM <> 'Cannot drop partitioned table public.t1185_empty_partitioned with TopoGeometry layers' THEN
      RAISE;
    END IF;
  END;
END;
$$;
DROP TABLE t1185_empty_partitioned;

SELECT 'before',
  count(*) = 2 AS layers,
  (SELECT count(*) > 0 FROM t1185.relation) AS relations
FROM topology.layer
WHERE schema_name = 'public'
AND table_name = 't1185f';

SELECT '#1185.drop', topology.DropTopoGeometryTable('public', 't1185f');

SELECT 'after',
  to_regclass('public.t1185f') IS NULL AS table_dropped,
  count(*) = 0 AS layers_dropped,
  (SELECT count(*) = 0 FROM t1185.relation) AS relations_dropped
FROM topology.layer
WHERE schema_name = 'public'
AND table_name = 't1185f';

CREATE TABLE t1185_partition(id int);
SELECT 'partition_layer', topology.AddTopoGeometryColumn(
  't1185', 'public', 't1185_partition', 'g', 'POINT');
CREATE TABLE t1185_partitioned(id int, g topology.TopoGeometry) PARTITION BY RANGE (id);
ALTER TABLE t1185_partitioned ATTACH PARTITION t1185_partition
  FOR VALUES FROM (0) TO (10);
SELECT 'partition-drop-rejected',
  topology.DropTopoGeometryTable('public', 't1185_partitioned') IS NULL;
SELECT 'partition-and-layer-preserved',
  to_regclass('public.t1185_partitioned') IS NOT NULL
  AND to_regclass('public.t1185_partition') IS NOT NULL
  AND EXISTS (SELECT 1 FROM topology.layer
    WHERE schema_name = 'public' AND table_name = 't1185_partition');
SELECT '#1185.drop-partition-child',
  topology.DropTopoGeometryTable('public', 't1185_partition');
SELECT 'partition-child-dropped',
  to_regclass('public.t1185_partition') IS NULL
  AND to_regclass('public.t1185_partitioned') IS NOT NULL
  AND NOT EXISTS (SELECT 1 FROM topology.layer
    WHERE schema_name = 'public' AND table_name = 't1185_partition');
DROP TABLE t1185_partitioned;

-- Same-table hierarchical columns with custom layer_id (parent layer_id < child_id)
CREATE TABLE t1185_self(id int);
SELECT 'self-child-layer', topology.AddTopoGeometryColumn(
  't1185', 'public.t1185_self'::regclass, 'g_child', 20, 'POINT');
SELECT 'self-parent-layer', topology.AddTopoGeometryColumn(
  't1185', 'public.t1185_self'::regclass, 'g_parent', 10, 'POINT', 20);
INSERT INTO t1185_self(id, g_child)
VALUES (1, topology.toTopoGeom('POINT(3 3)'::geometry, 't1185', 20));
UPDATE t1185_self
SET g_parent = topology.CreateTopoGeom('t1185', 1, 10, ARRAY[ARRAY[(g_child).id, 20]]::topology.topoelementarray);
SELECT '#1185.drop-self-hier', topology.DropTopoGeometryTable('public', 't1185_self');
SELECT 'self-hier-cleaned',
  to_regclass('public.t1185_self') IS NULL
  AND NOT EXISTS (SELECT 1 FROM topology.layer WHERE table_name = 't1185_self')
  AND (SELECT count(*) = 0 FROM t1185.relation WHERE layer_id IN (10, 20));

-- Cleanup of already manually dropped regular and pg_temp tables, plus nonexistent table
CREATE TABLE t1185_manual(id int);
SELECT 'manual-layer', topology.AddTopoGeometryColumn('t1185', 'public', 't1185_manual', 'g', 'POINT');
DROP TABLE t1185_manual;
SELECT '#1185.drop-manual', topology.DropTopoGeometryTable('public', 't1185_manual');
SELECT 'manual-cleaned',
  NOT EXISTS (SELECT 1 FROM topology.layer WHERE table_name = 't1185_manual');

CREATE TEMP TABLE t1185_temp_manual(id int);
SELECT 'temp-manual-layer', topology.AddTopoGeometryColumn('t1185', 'pg_temp', 't1185_temp_manual', 'g', 'POINT');
DROP TABLE pg_temp.t1185_temp_manual;
SELECT '#1185.drop-temp-manual',
  topology.DropTopoGeometryTable('pg_temp', 't1185_temp_manual') LIKE 'pg_temp%.t1185_temp_manual dropped.';
SELECT 'temp-manual-cleaned',
  NOT EXISTS (SELECT 1 FROM topology.layer WHERE table_name = 't1185_temp_manual');

SELECT '#1185.drop-nonexistent', topology.DropTopoGeometryTable('public', 't1185_missing');

-- Multi-byte UTF-8 63-byte identifier truncation
DO $$
DECLARE
  mb62 text := repeat('ф', 31);
  mb64 text := repeat('ф', 32);
  mb_layer_id int;
  drop_msg text;
  rel_cnt int;
BEGIN
  EXECUTE format('CREATE TABLE public.%I (id integer)', mb64);
  mb_layer_id := topology.AddTopoGeometryColumn('t1185', 'public', mb62, 'g', 'POINT');
  EXECUTE format(
    'INSERT INTO public.%I (id, g) VALUES (1, topology.toTopoGeom(''POINT(4 4)''::geometry, ''t1185'', $1))',
    mb62
  ) USING mb_layer_id;
  drop_msg := topology.DropTopoGeometryTable('public', mb64);
  IF drop_msg <> format('%I.%I dropped.', 'public', mb62) THEN
    RAISE EXCEPTION 'Unexpected UTF-8 drop message: %', drop_msg;
  END IF;
  IF to_regclass(format('%I.%I', 'public', mb62)) IS NOT NULL THEN
    RAISE EXCEPTION 'UTF-8 truncated table was not dropped';
  END IF;
  IF EXISTS (SELECT 1 FROM topology.layer WHERE schema_name = 'public' AND table_name = mb62) THEN
    RAISE EXCEPTION 'UTF-8 truncated table layer was not cleaned up';
  END IF;
  EXECUTE 'SELECT count(*) FROM t1185.relation WHERE layer_id = $1'
    INTO rel_cnt USING mb_layer_id;
  IF rel_cnt <> 0 THEN
    RAISE EXCEPTION 'UTF-8 truncated table relation rows remained: %', rel_cnt;
  END IF;
END;
$$;

-- Quoted special-character identifiers
CREATE SCHEMA "s""1.a";
CREATE TABLE "s""1.a"."a.b""c"(id int);
SELECT 'special-layer', topology.AddTopoGeometryColumn('t1185', 's"1.a', 'a.b"c', 'g"col', 'POINT');
SELECT '#1185.drop-special', topology.DropTopoGeometryTable('s"1.a', 'a.b"c');
SELECT 'special-cleaned',
  to_regclass('"s""1.a"."a.b""c"') IS NULL
  AND NOT EXISTS (SELECT 1 FROM topology.layer WHERE schema_name = 's"1.a' AND table_name = 'a.b"c');
DROP SCHEMA "s""1.a";

-- Dropping unreferenced tables succeeds under REPEATABLE READ and SERIALIZABLE
CREATE TABLE t1185_rr(id int);
SELECT 'rr-layer', topology.AddTopoGeometryColumn('t1185', 'public', 't1185_rr', 'g', 'POINT');
BEGIN ISOLATION LEVEL REPEATABLE READ;
SELECT '#1185.drop-rr', topology.DropTopoGeometryTable('public', 't1185_rr');
COMMIT;
SELECT 'rr-cleaned',
  to_regclass('public.t1185_rr') IS NULL
  AND NOT EXISTS (SELECT 1 FROM topology.layer WHERE table_name = 't1185_rr');

CREATE TABLE t1185_ser(id int);
SELECT 'ser-layer', topology.AddTopoGeometryColumn('t1185', 'public', 't1185_ser', 'g', 'POINT');
BEGIN ISOLATION LEVEL SERIALIZABLE;
SELECT '#1185.drop-ser', topology.DropTopoGeometryTable('public', 't1185_ser');
COMMIT;
SELECT 'ser-cleaned',
  to_regclass('public.t1185_ser') IS NULL
  AND NOT EXISTS (SELECT 1 FROM topology.layer WHERE table_name = 't1185_ser');

SELECT NULL FROM topology.DropTopology('t1185');
DROP TABLE t1185_parent;
DROP FUNCTION t1185_try_drop_topogeometry_table();

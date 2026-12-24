\set VERBOSITY terse
SET client_min_messages TO WARNING;

SELECT topology.CreateTopology('tg_int_t1') > 0;
SELECT topology.CreateTopology('tg_int_t2') > 0;
SELECT topology.CreateTopology('tg_int_3857', 3857) > 0;

CREATE TABLE tg_int_feat (name text PRIMARY KEY);
SELECT topology.AddTopoGeometryColumn('tg_int_t1', 'public', 'tg_int_feat', 'tg', 'POLYGON') > 0;
SELECT topology.AddTopoGeometryColumn('tg_int_t1', 'public', 'tg_int_feat', 'hier', 'POLYGON', 1) > 0;
SELECT topology.AddTopoGeometryColumn('tg_int_t1', 'public', 'tg_int_feat', 'pt', 'POINT') > 0;
SELECT topology.AddTopoGeometryColumn('tg_int_t1', 'public', 'tg_int_feat', 'coll', 'COLLECTION') > 0;

CREATE TABLE tg_int_other (name text PRIMARY KEY);
SELECT topology.AddTopoGeometryColumn('tg_int_t2', 'public', 'tg_int_other', 'tg', 'POINT') > 0;
SELECT topology.AddTopoGeometryColumn('tg_int_3857', 'public', 'tg_int_other', 'tg_3857', 'POINT') > 0;

INSERT INTO tg_int_feat (name, tg) VALUES
  ('shape', topology.toTopoGeom('POLYGON((0 0,10 0,10 3,3 3,3 10,0 10,0 0))', 'tg_int_t1', 1)),
  ('empty', topology.CreateTopoGeom('tg_int_t1', 3, 1)),
  ('null', NULL);
UPDATE tg_int_feat
SET hier = topology.CreateTopoGeom('tg_int_t1', 3, 2, ARRAY[ARRAY[(tg).id, (tg).layer_id]])
WHERE name = 'shape';

INSERT INTO tg_int_other (name, tg) VALUES
  ('inside', topology.toTopoGeom('POINT(1 1)', 'tg_int_t2', 1)),
  ('notch', topology.toTopoGeom('POINT(7 7)', 'tg_int_t2', 1));
INSERT INTO tg_int_other (name, tg_3857) VALUES
  ('outside_3857', topology.toTopoGeom('SRID=3857;POINT(30 30)', 'tg_int_3857', 1));

CREATE TABLE tg_int_geom (name text PRIMARY KEY, geom geometry);
INSERT INTO tg_int_geom VALUES
  ('inside', 'POINT(1 1)'),
  ('notch', 'POINT(7 7)'),
  ('outside', 'POINT(20 20)'),
  ('empty', 'POINT EMPTY');

-- The notch is inside the L-shaped polygon's box and outside the polygon.
SELECT 'mixed', g.name, f.tg && g.geom, g.geom && f.tg,
  topology.ST_Intersects(f.tg, g.geom), topology.ST_Intersects(g.geom, f.tg)
FROM tg_int_feat f CROSS JOIN tg_int_geom g
WHERE f.name = 'shape'
ORDER BY g.name;

SELECT 'empty_or_null', f.name, f.tg && g.geom, g.geom && f.tg,
  topology.ST_Intersects(f.tg, g.geom), topology.ST_Intersects(g.geom, f.tg),
  topology.ST_Intersects(f.tg, s.tg)
FROM tg_int_feat f CROSS JOIN tg_int_geom g CROSS JOIN tg_int_feat s
WHERE f.name IN ('empty', 'null') AND g.name = 'inside' AND s.name = 'shape'
ORDER BY f.name;

SELECT 'text',
  topology.ST_Intersects(tg, 'POINT(1 1)'),
  topology.ST_Intersects('SRID=0;POINT(7 7)', tg),
  topology.ST_Intersects(tg, NULL) IS NULL,
  topology.ST_Intersects(NULL, tg) IS NULL
FROM tg_int_feat WHERE name = 'shape';

-- Conversion of a collection and a text literal under a restricted path.
BEGIN;
UPDATE tg_int_feat SET coll = topology.toTopoGeom(
  'GEOMETRYCOLLECTION(POINT(0.1 0.2),LINESTRING(40 40,41 41))', 'tg_int_t1', 4)
WHERE name = 'shape';
SET LOCAL search_path = pg_catalog, pg_temp;
SELECT 'collection', coll OPERATOR(topology.&&) 'POINT(0.1 0.2)'::public.geometry,
  topology.ST_Intersects(coll, 'POINT(0.1 0.2)'),
  topology.ST_Intersects('POINT(40.5 40.5)', coll),
  topology.ST_Intersects(coll, 'POINT(1 1)'), topology.ST_Intersects(coll, hier)
FROM public.tg_int_feat WHERE name = 'shape';
ROLLBACK;

SELECT 'named_args',
  topology.ST_Intersects(tg => tg, geom => 'POINT(1 1)'::geometry),
  topology.ST_Intersects(geom1 => 'POINT(1 1)'::geometry, tg2 => tg)
FROM tg_int_feat WHERE name = 'shape';

SELECT 'cross_topology', o.name, f.tg && o.tg, f.hier && o.tg,
  topology.ST_Intersects(f.tg, o.tg), topology.ST_Intersects(f.hier, o.tg)
FROM tg_int_feat f CROSS JOIN tg_int_other o
WHERE f.name = 'shape' AND o.name IN ('inside', 'notch')
ORDER BY o.name;

-- A missing MBR falls back to edges. ValidateTopology detects stale MBRs.
BEGIN;
UPDATE tg_int_t1.face SET mbr = NULL WHERE face_id > 0;
SELECT 'no_mbr', hier && 'POINT(1 1)'::geometry, topology.ST_Intersects(tg, 'POINT(1 1)')
FROM tg_int_feat WHERE name = 'shape';
UPDATE tg_int_t1.face SET mbr = ST_MakeEnvelope(0, 0, 1, 1) WHERE face_id > 0;
SELECT 'stale_mbr', error FROM topology.ValidateTopology('tg_int_t1');
ROLLBACK;

-- A mixed SRID is an error when ST_Intersects evaluates the pair.
SELECT topology.ST_Intersects(tg, 'SRID=3857;POINT(1 1)'::geometry)
FROM tg_int_feat WHERE name = 'shape';
SELECT topology.ST_Intersects('SRID=3857;POINT(20 20)'::geometry, tg)
FROM tg_int_feat WHERE name = 'shape';
SELECT topology.ST_Intersects('SRID=3857;POINT EMPTY'::geometry, tg)
FROM tg_int_feat WHERE name = 'empty';
SELECT topology.ST_Intersects(f.tg, o.tg_3857)
FROM tg_int_feat f CROSS JOIN tg_int_other o
WHERE f.name = 'shape' AND o.name = 'outside_3857';

CREATE INDEX tg_int_geom_gix ON tg_int_geom USING gist (geom);
ANALYZE tg_int_geom;

CREATE FUNCTION pg_temp.tg_int_index_plan(stmt name) RETURNS boolean
LANGUAGE plpgsql AS $$
DECLARE
  plan jsonb;
BEGIN
  EXECUTE format('EXPLAIN (FORMAT JSON, COSTS OFF) EXECUTE %I', stmt) INTO plan;
  plan := plan->0->'Plan';
  RETURN COALESCE(plan->>'Index Name' = 'tg_int_geom_gix'
    AND plan->>'Index Cond' LIKE '%&&%'
    AND plan->>'Filter' ILIKE '%st_intersects%', false);
END $$;

SET enable_seqscan TO off;
SET enable_bitmapscan TO off;
CREATE TEMP TABLE tg_int_one AS SELECT geom FROM tg_int_geom WHERE name = 'inside';
CREATE INDEX ON tg_int_one USING gist (geom);
CREATE TEMP SEQUENCE tg_int_picks;

-- The scan key is fixed for the scan. A read-only transaction snapshot
-- keeps the TopoGeometry unchanged. The notch needs an exact recheck.
BEGIN ISOLATION LEVEL REPEATABLE READ READ ONLY;
PREPARE tg_int_a AS
  SELECT 'indexed_tg_geom', name FROM tg_int_geom
  WHERE topology.ST_Intersects((SELECT tg FROM tg_int_feat WHERE name = 'shape'), geom);
PREPARE tg_int_b AS
  SELECT 'indexed_geom_tg', name FROM tg_int_geom
  WHERE topology.ST_Intersects(geom, (SELECT tg FROM tg_int_feat WHERE name = 'shape'));
EXECUTE tg_int_a;
EXECUTE tg_int_b;
-- Inspect the same plans that just ran, independent of EXPLAIN formatting.
SELECT 'plans', pg_temp.tg_int_index_plan('tg_int_a'), pg_temp.tg_int_index_plan('tg_int_b');
-- The lossy recheck must not evaluate a correlated volatile argument twice.
SELECT 'pick_once', g.geom IS NOT NULL, currval('tg_int_picks')
FROM tg_int_other o LEFT JOIN tg_int_one g ON topology.ST_Intersects(g.geom,
  (SELECT CASE WHEN nextval('tg_int_picks') = 1 THEN o.tg END))
WHERE o.name = 'inside';
-- Reuse this indexed plan in a later, writable transaction.
SET LOCAL plan_cache_mode = force_generic_plan;
PREPARE tg_int_lookup(topology.TopoGeometry) AS
  SELECT 'prepared', name FROM tg_int_geom WHERE topology.ST_Intersects(geom, $1);
SELECT tg::text AS shape FROM tg_int_feat WHERE name = 'shape' \gset
EXECUTE tg_int_lookup(:'shape');
-- Prove the scan actually prunes disjoint rows before checking SRIDs.
SELECT 'indexed_disjoint_srid', count(*) FROM tg_int_geom
WHERE topology.ST_Intersects(geom, (SELECT tg_3857 FROM tg_int_other WHERE name = 'outside_3857'));
COMMIT;
-- An overlapping mixed-SRID pair must still raise an error.
INSERT INTO tg_int_geom VALUES ('mixed_srid', 'SRID=3857;POINT(1 1)');
EXECUTE tg_int_b;
DEALLOCATE tg_int_a;
DEALLOCATE tg_int_b;
DELETE FROM tg_int_geom WHERE name = 'mixed_srid';
DROP TABLE tg_int_one;
DROP SEQUENCE tg_int_picks;

-- A read-only savepoint can return a cursor to its writable parent.
BEGIN ISOLATION LEVEL REPEATABLE READ;
SAVEPOINT ro;
SET TRANSACTION READ ONLY;
PREPARE tg_int_sub AS SELECT name FROM tg_int_geom
  WHERE topology.ST_Intersects(geom, (SELECT tg FROM tg_int_feat WHERE name = 'shape'));
SELECT 'savepoint_plan', pg_temp.tg_int_index_plan('tg_int_sub');
DEALLOCATE tg_int_sub;
ROLLBACK;

-- The cached scan key must not hide a point created by the argument.
BEGIN;
SET LOCAL plan_cache_mode = force_generic_plan;
EXECUTE tg_int_lookup(topology.toTopoGeom('POINT(7 7)'::geometry, 'tg_int_t1', 3));
DEALLOCATE tg_int_lookup;
SELECT 'join_create', g.name
FROM topology.toTopoGeom('POINT(7 7)'::geometry, 'tg_int_t1', 3) made
JOIN tg_int_geom g ON topology.ST_Intersects(g.geom, made);
ROLLBACK;

RESET enable_bitmapscan;
RESET enable_seqscan;

-- Both features refer to the same isolated node.
SELECT topology.ST_AddIsoNode('tg_int_t1', 0, 'POINT(20 20)') AS move_node \gset
INSERT INTO tg_int_feat (name, pt)
SELECT name, topology.CreateTopoGeom('tg_int_t1', 1, 3, ARRAY[ARRAY[:move_node, 1]])
FROM (VALUES ('clear'), ('keep')) AS f(name);

SELECT 'before_move', ST_AsText(topology.Envelope(pt))
FROM tg_int_feat WHERE name = 'keep';

-- A previous CTE edit is visible even if the mutating CASE branch is skipped.
BEGIN;
WITH cleared AS MATERIALIZED (
  SELECT name, pt, topology.clearTopoGeom(pt) AS edit
  FROM tg_int_feat WHERE name = 'keep'
)
SELECT 'cleared_not_taken', edit IS NOT NULL, ST_IsEmpty(pt::geometry),
  topology.ST_Intersects(CASE WHEN name = 'clear' THEN topology.clearTopoGeom(pt) ELSE pt END,
    'POINT(20 20)'::geometry)
FROM cleared;
ROLLBACK;

-- A writable transaction must not prune with a stale index key.
BEGIN;
SET LOCAL enable_seqscan TO off;
SET LOCAL enable_bitmapscan TO off;
WITH moved AS MATERIALIZED (
  SELECT pt, topology.ST_MoveIsoNode('tg_int_t1', :move_node, 'POINT(7 7)') AS edit
  FROM tg_int_feat WHERE name = 'keep'
)
SELECT 'writable_move', array_agg(name ORDER BY name) FROM tg_int_geom
WHERE topology.ST_Intersects(geom, (SELECT pt FROM moved WHERE edit IS NOT NULL));
ROLLBACK;

-- Consume the edit and read the moved point in the same statement.
WITH moved AS MATERIALIZED (
  SELECT pt, topology.ST_MoveIsoNode('tg_int_t1', :move_node, 'POINT(7 7)') AS edit
  FROM tg_int_feat WHERE name = 'keep'
)
SELECT 'move_in_cte', edit IS NOT NULL, ST_AsText(topology.Envelope(pt)),
  pt && 'POINT(7 7)'::geometry, topology.ST_Intersects(pt, 'POINT(7 7)'::geometry),
  topology.ST_Intersects('POINT(20 20)'::geometry, pt)
FROM moved;

SELECT 'clear_in_case', name, topology.ST_Intersects(
  CASE WHEN name = 'clear' THEN topology.clearTopoGeom(pt) ELSE pt END,
  'POINT(7 7)'::geometry
)
FROM tg_int_feat WHERE name IN ('clear', 'keep')
ORDER BY name;

-- Feature-side B-tree scans use live candidate IDs and recheck the predicate.
SELECT topology.AddTopoGeometryColumn('tg_int_t1', 'tg_int_feat'::regclass, 'ln', 'LINE') AS line_layer \gset
SELECT topology.ST_AddIsoNode('tg_int_t1', 0, 'POINT(50 50)') AS line_start,
       topology.ST_AddIsoNode('tg_int_t1', 0, 'POINT(52 50)') AS line_end \gset
SELECT topology.ST_AddIsoEdge('tg_int_t1', :line_start, :line_end,
  'LINESTRING(50 50,52 50)') AS edge \gset
INSERT INTO tg_int_feat (name, ln) VALUES
  ('forward', topology.CreateTopoGeom('tg_int_t1', 2, :line_layer, ARRAY[ARRAY[:edge, 2]])),
  ('reverse', topology.CreateTopoGeom('tg_int_t1', 2, :line_layer, ARRAY[ARRAY[-:edge, 2]]));
INSERT INTO tg_int_feat (name, pt, coll) VALUES
  ('split', topology.toTopoGeom('MULTIPOINT((4 4),(10 10))', 'tg_int_t1', 3),
    topology.toTopoGeom('GEOMETRYCOLLECTION(POINT(4 4),LINESTRING(10 9,10 10))', 'tg_int_t1', 4));
CREATE INDEX ON tg_int_feat (pt);
CREATE INDEX ON tg_int_feat (ln);
CREATE INDEX ON tg_int_feat (tg);
CREATE INDEX ON tg_int_feat (hier);
CREATE INDEX ON tg_int_feat (coll);

-- Register the leaves separately so a parent scan must use both layers.
CREATE TABLE tg_int_part (name text, tg topology.TopoGeometry) PARTITION BY LIST (name);
CREATE TABLE tg_int_part_a (name text CHECK (name = 'a'));
CREATE TABLE tg_int_part_b (name text CHECK (name = 'b'));
SELECT topology.AddTopoGeometryColumn('tg_int_t1', 'tg_int_part_a'::regclass, 'tg', 'POINT') AS a_layer \gset
SELECT topology.AddTopoGeometryColumn('tg_int_t2', 'tg_int_part_b'::regclass, 'tg', 'POINT') AS b_layer \gset
ALTER TABLE tg_int_part ATTACH PARTITION tg_int_part_a FOR VALUES IN ('a');
ALTER TABLE tg_int_part ATTACH PARTITION tg_int_part_b FOR VALUES IN ('b');
INSERT INTO tg_int_part VALUES
  ('a', topology.toTopoGeom('POINT(7 7)', 'tg_int_t1', :a_layer)),
  ('b', topology.toTopoGeom('POINT(7 7)', 'tg_int_t2', :b_layer));
CREATE INDEX ON tg_int_part (tg);

-- A leaf can also inherit its layer registration from the parent.
CREATE TABLE tg_int_parent (name text) PARTITION BY LIST (name);
CREATE TABLE tg_int_parent_p PARTITION OF tg_int_parent FOR VALUES IN ('parent');
SELECT topology.AddTopoGeometryColumn('tg_int_t1', 'tg_int_parent'::regclass, 'tg', 'POINT') AS parent_layer \gset
INSERT INTO tg_int_parent VALUES ('parent', topology.toTopoGeom('POINT(7 7)', 'tg_int_t1', :parent_layer));
CREATE INDEX ON tg_int_parent (tg);

CREATE TABLE tg_int_unregistered AS SELECT name, pt AS tg FROM tg_int_feat;
CREATE INDEX ON tg_int_unregistered (tg);

CREATE FUNCTION pg_temp.tg_int_feature_scan(stmt text,
  OUT indexes text[], OUT rechecked boolean, OUT hits text[], OUT seq_parity boolean)
LANGUAGE plpgsql
SET enable_seqscan TO off
SET enable_indexscan TO on
SET enable_indexonlyscan TO on
SET enable_bitmapscan TO on
AS $$
DECLARE
  plan jsonb;
  -- Sort after the scan so ORDER BY cannot favor the primary key.
  query text := format('WITH f AS MATERIALIZED (%s) SELECT ARRAY(SELECT name FROM f ORDER BY name)', stmt);
  seq_hits text[];
BEGIN
  EXECUTE 'EXPLAIN (FORMAT JSON, COSTS OFF) ' || query INTO plan;
  SELECT COALESCE(array_agg(DISTINCT p->>'Index Name' ORDER BY p->>'Index Name')
      FILTER (WHERE p->>'Node Type' IN ('Index Scan', 'Bitmap Index Scan')
              AND p->>'Index Cond' LIKE '% ANY (%_index_topogeoms(%'), '{}'),
    COALESCE(bool_or(p->>'Filter' ~* 'st_intersects|&&'), false)
  INTO indexes, rechecked
  FROM jsonb_path_query(plan, 'strict $.** ? (exists (@."Node Type"))') AS p;
  EXECUTE query INTO hits;

  SET LOCAL enable_seqscan TO on;
  SET LOCAL enable_indexscan TO off;
  SET LOCAL enable_indexonlyscan TO off;
  SET LOCAL enable_bitmapscan TO off;
  EXECUTE query INTO seq_hits;
  seq_parity := hits = seq_hits;
END $$;

-- The index must also find a face when the query misses its boundary.
SELECT mbr AS saved_mbr FROM tg_int_t1.face WHERE face_id > 0 \gset
UPDATE tg_int_t1.face SET mbr = NULL WHERE face_id > 0;
-- An SRID-0 topology can hold mixed primitive SRIDs. The collection's
-- box still spans the gap between its point and its line.
UPDATE tg_int_t1.edge_data SET geom = ST_SetSRID(geom, 4326) WHERE geom && 'POINT(10 9)'::geometry;
BEGIN ISOLATION LEVEL REPEATABLE READ READ ONLY;
-- The box is between the split points, and in the polygon's notch.
SELECT label, s.*
FROM (VALUES
  ('feature_bbox', 'tg_int_feat', 'pt && %s'),
  ('feature_bbox_rev', 'tg_int_feat', '%s && pt'),
  ('feature_exact', 'tg_int_feat', 'topology.ST_Intersects(pt, %s)'),
  ('feature_exact_rev', 'tg_int_feat', 'topology.ST_Intersects(%s, pt)'),
  ('feature_bbox_tg', 'tg_int_feat', 'pt && (SELECT tg FROM tg_int_other WHERE name = ''notch'')'),
  ('feature_exact_tg', 'tg_int_feat', 'topology.ST_Intersects(pt, (SELECT tg FROM tg_int_other WHERE name = ''notch''))'),
  ('feature_line', 'tg_int_feat', 'topology.ST_Intersects(ln, ''POINT(51 50)''::geometry)'),
  ('feature_area', 'tg_int_feat', 'tg && %s'),
  ('feature_disjoint', 'tg_int_feat', 'tg && ''POINT(30 30)''::geometry'),
  ('feature_hier', 'tg_int_feat', 'topology.ST_Intersects(hier, ''POINT(1 1)''::geometry)'),
  ('feature_collection', 'tg_int_feat', 'coll && %s'),
  ('feature_empty', 'tg_int_feat', 'pt && ''POINT EMPTY''::geometry'),
  ('feature_mixed_srid', 'tg_int_feat', 'pt && ST_SetSRID(%s, 3857)'),
  ('feature_parent_layer', 'tg_int_parent', 'topology.ST_Intersects(tg, %s)'),
  ('feature_partitions', 'tg_int_part', 'topology.ST_Intersects(tg, %s)'),
  ('feature_unregistered', 'tg_int_unregistered', 'topology.ST_Intersects(tg, %s)'),
  ('feature_volatile', 'tg_int_feat', 'pt && ST_Translate(%s, 0 * random(), 0)')
) AS cases(label, tbl, pred)
CROSS JOIN LATERAL pg_temp.tg_int_feature_scan(format('SELECT name FROM %I WHERE %s',
  tbl, format(pred, 'ST_MakeEnvelope(6.75,6.75,7.25,7.25)'))) s
ORDER BY label;
COMMIT;
UPDATE tg_int_t1.edge_data SET geom = ST_SetSRID(geom, 0) WHERE geom && 'POINT(10 9)'::geometry;
UPDATE tg_int_t1.face SET mbr = :'saved_mbr' WHERE face_id > 0;

-- An unsafe snapshot cannot use a fixed set of candidate IDs, even for
-- a registered feature table. Check edits without touching feature rows.
BEGIN;
SELECT 'feature_unsafe', s.*
FROM pg_temp.tg_int_feature_scan($$SELECT name FROM tg_int_feat WHERE pt && 'POINT(7 7)'::geometry$$) s;
SELECT topology.ST_ChangeEdgeGeom('tg_int_t1', :edge, 'LINESTRING(50 50,51 55,52 50)') IS NOT NULL;
SELECT topology.ST_MoveIsoNode('tg_int_t1', :move_node, 'POINT(8 8)') IS NOT NULL;
SELECT
  'feature_edited',
  (SELECT array_agg(name ORDER BY name) FROM tg_int_feat WHERE (pt && 'POINT(7 7)'::geometry)),
  (SELECT array_agg(name ORDER BY name) FROM tg_int_feat WHERE topology.ST_Intersects(pt, 'POINT(8 8)'::geometry)),
  (SELECT array_agg(name ORDER BY name) FROM tg_int_feat WHERE topology.ST_Intersects(ln, 'POINT(51 50)'::geometry)),
  (SELECT array_agg(name ORDER BY name) FROM tg_int_feat WHERE ln && 'POINT(51 55)'::geometry);
COMMIT;

BEGIN ISOLATION LEVEL REPEATABLE READ READ ONLY;
SELECT label, s.*
FROM (VALUES
  ('index_changed_edge', $$ln && 'POINT(51 55)'::geometry$$),
  ('index_moved_point', $$topology.ST_Intersects(pt, 'POINT(8 8)'::geometry)$$)
) AS cases(label, pred)
CROSS JOIN LATERAL pg_temp.tg_int_feature_scan('SELECT name FROM tg_int_feat WHERE ' || pred) s
ORDER BY label;
COMMIT;

BEGIN;
SELECT topology.clearTopoGeom(pt) IS NOT NULL FROM tg_int_feat WHERE name = 'keep';
SELECT 'feature_cleared', array_agg(name ORDER BY name)
FROM tg_int_feat WHERE topology.ST_Intersects(pt, 'POINT(8 8)'::geometry);
COMMIT;

BEGIN ISOLATION LEVEL REPEATABLE READ READ ONLY;
SELECT 'index_cleared_point', s.*
FROM pg_temp.tg_int_feature_scan($$SELECT name FROM tg_int_feat WHERE topology.ST_Intersects(pt, 'POINT(8 8)'::geometry)$$) s;
COMMIT;

DROP TABLE tg_int_part, tg_int_parent, tg_int_unregistered;

-- ValidateTopology checks primitive consistency after the edits.
SELECT 'valid_topology', count(*) FROM topology.ValidateTopology('tg_int_t1');

DROP TABLE tg_int_geom, tg_int_feat, tg_int_other;
SELECT topology.DropTopology('tg_int_t1') IS NOT NULL;
SELECT topology.DropTopology('tg_int_t2') IS NOT NULL;
SELECT topology.DropTopology('tg_int_3857') IS NOT NULL;

SET client_min_messages TO WARNING;

-- Unexisted topology call
SELECT 'unexistent_topo', topology.TopoGeo_LoadGeometry('t', 'POINT(0 0)'::geometry);

SELECT NULL FROM topology.CreateTopology('t');

CREATE FUNCTION t.print_counts(lbl text) RETURNS TEXT
AS $$
  SELECT format('%s|%s nodes|%s edges|%s faces',
    lbl,
    ( SELECT count(*) FROM t.node ),
    ( SELECT count(*) FROM t.edge ),
    ( SELECT count(*) FROM t.face WHERE face_id != 0 )
  );
$$ LANGUAGE 'sql';

-- Null call
SELECT 'null', topology.TopoGeo_LoadGeometry('t', NULL::geometry);

-- SRID compatibility, including empty inputs
SELECT 'srid_mismatch', topology.TopoGeo_LoadGeometry('t', 'SRID=4326;POINT(0 0)'::geometry);
SELECT 'srid_mismatch_empty', topology.TopoGeo_LoadGeometry('t', 'SRID=4326;POINT EMPTY'::geometry);

-- Empty
SELECT 'empty', topology.TopoGeo_LoadGeometry('t', 'POINT EMPTY'::geometry);

--
--
--            o
--
SELECT topology.TopoGeo_LoadGeometry('t', 'POINT(0 0)');
SELECT t.print_counts('point1');

--
--                      o {5,5}
--
--            o {0,0}
--
SELECT topology.TopoGeo_LoadGeometry('t', 'MULTIPOINT((0 0),(5 5))');
SELECT t.print_counts('mpoint1');

--
--        {0,10}  {5,10}       {10,10}
--            o----------o-----------o
--                       |
--                       |
--                       |
--                       |
--                       |
--                       o {5,5}
--         {0,0}         |
--            o          |
--                       |
--                       |
--                       |
--                       o {5,-10}
--
-- mline1|6 nodes|4 edges|0 faces
--
SELECT topology.TopoGeo_LoadGeometry('t', 'MULTILINESTRING((5 -10,5 10),(0 10,10 10))');
SELECT t.print_counts('mline1');

--     {-10,20}                              {10,20}
--         .-------------------------------------.
--         |                                     |
--         |   .------.{0,16}                    |
--         |   |      |                          |
--         |   o------'                          |
--         |  {-5,15}                            |
--         |                                     |
--         |     {0,10}  {5,10}           {10,10}|
--         |          o---------o----------------o
--         |                    |                |
--         |                    |                |
--         |                    o {5,5}          |
--         |       {0,0}        |                |
--         |          o         |                |
--         |                    |                |
--         o--------------------o----------------'
--     {-10,-10}             {5,-10}          {10,-10}
--
--   mpoly1|8 nodes|8 edges|3 faces
--
SELECT topology.TopoGeo_LoadGeometry('t', 'MULTIPOLYGON(
  ((-10 -10,10 -10,10 20,-10 20,-10 -10)),
  ((-5 15,0 15,0 16,-5 16,-5 15))
)');
SELECT t.print_counts('mpoly1');


--     {-10,20}                              {10,20}
--         .-------------------------------------.
--         |                                     |
--         |   .------.{0,16}     {8,16} o-------o--------.
--         |   |      |                  |       |        |
--         |   o------'                  `-------o--------' {12,15}
--         |  {-5,15}                            |
--         |                                     |
--         |     {0,10}  {5,10}           {10,10}|
--         o----------o---------o----------------o
--         |                    |                |
--         |                    |                |
--         |                    o {5,5}          |
--         |       {0,0}        |                |
--         |          o         |        o       |
--         |                    |     {8,0}      |
--         o--------------------o----------------'
--     {-10,-10}             {5,-10}          {10,-10}
--
--   coll1|13 nodes|15 edges|6 faces
--
SELECT topology.TopoGeo_LoadGeometry('t', 'GEOMETRYCOLLECTION(
  POLYGON((8 16,12 16,12 15,8 16,8 16)),
  MULTIPOINT((8 0)),
  LINESTRING(-10 10,0 10)
)');
SELECT t.print_counts('coll1');

SELECT 'unexpected invalidity', * FROM topology.ValidateTopology('t');

SELECT NULL FROM topology.DropTopology('t');

-- #2994: SRID checks on collections, non-zero mismatch, restricted search_path, and prepared calls
SELECT NULL FROM topology.CreateTopology('t2994_load4326', 4326);
SELECT 't2994.load.coll_mismatch', topology.TopoGeo_LoadGeometry('t2994_load4326', 'GEOMETRYCOLLECTION(POINT(0 0), LINESTRING(0 0, 1 1))'::geometry);
SELECT 't2994.load.coll_empty_mismatch', topology.TopoGeo_LoadGeometry('t2994_load4326', 'GEOMETRYCOLLECTION EMPTY'::geometry);
SELECT 't2994.load.srid3857', topology.TopoGeo_LoadGeometry('t2994_load4326', 'SRID=3857;POINT(0 0)'::geometry);
BEGIN;
SELECT n.nspname AS postgis_schema
FROM pg_catalog.pg_type t
JOIN pg_catalog.pg_namespace n ON n.oid = t.typnamespace
WHERE t.oid = pg_catalog.to_regtype(:'schema' || 'geometry') \gset
SELECT pg_catalog.set_config('search_path', pg_catalog.format('%I, pg_catalog', :'postgis_schema'), true) AS _sp \gset
SELECT 't2994.load.restricted_path', topology.TopoGeo_LoadGeometry('t2994_load4326', CAST('SRID=3857;POINT(0 0)' AS :schema geometry));
ROLLBACK;
PREPARE t2994_load_geom(varchar, geometry) AS SELECT topology.TopoGeo_LoadGeometry($1, $2);
EXECUTE t2994_load_geom('t2994_load4326', 'POINT(0 0)'::geometry);
EXECUTE t2994_load_geom('t2994_load4326', 'SRID=4326;POINT(0 0)'::geometry);
DEALLOCATE t2994_load_geom;
SELECT 't2994.load.nodes', count(*) FROM t2994_load4326.node;
SELECT NULL FROM topology.DropTopology('t2994_load4326');

-- #2862: A deferred foreign-key failure rolls back a batch on a populated topology.
SELECT NULL FROM topology.CreateTopology('t2862_batch');
SELECT topology.TopoGeo_LoadGeometry('t2862_batch', 'POLYGON((0 0,10 0,10 10,0 10,0 0))');
CREATE TEMP TABLE t2862_input (geom geometry);
INSERT INTO t2862_input VALUES
  ('LINESTRING(0 5,10 5)'),
  ('POLYGON((20 0,23 0,23 3,20 3,20 0))');
BEGIN;
SET CONSTRAINTS t2862_batch.face_exists, t2862_batch.left_face_exists, t2862_batch.right_face_exists DEFERRED;
SELECT topology.TopoGeo_LoadGeometry('t2862_batch', geom) FROM t2862_input;
SELECT 'batch-before-commit', count(*) FROM t2862_batch.face WHERE face_id > 0;
UPDATE t2862_batch.edge_data SET left_face = 99999
WHERE edge_id = (SELECT max(edge_id) FROM t2862_batch.edge_data);
COMMIT;
SELECT 'batch-rolled-back', count(*) FROM t2862_batch.face WHERE face_id > 0;
SELECT 'unexpected invalidity', * FROM topology.ValidateTopology('t2862_batch');
BEGIN;
SET CONSTRAINTS t2862_batch.face_exists, t2862_batch.left_face_exists, t2862_batch.right_face_exists DEFERRED;
SELECT topology.TopoGeo_LoadGeometry('t2862_batch', geom) FROM t2862_input;
COMMIT;
SELECT 'batch-committed', count(*) FROM t2862_batch.face WHERE face_id > 0;
SELECT 'unexpected invalidity', * FROM topology.ValidateTopology('t2862_batch');
DROP TABLE t2862_input;
SELECT NULL FROM topology.DropTopology('t2862_batch');

-- #2862: Batch-loading into a populated topology splits faces, preserves TopoGeometries,
-- updates isolated nodes, encloses existing islands, and handles points/hasZ.
SELECT NULL FROM topology.CreateTopology('t2862_pop');
CREATE TABLE t2862_pop.feat(id serial);
SELECT NULL FROM topology.AddTopoGeometryColumn('t2862_pop', 't2862_pop', 'feat', 'tg', 'POLYGON');
-- Existing face 1 (large enclosing square), face 2 (separate island), and an isolated node inside face 1
INSERT INTO t2862_pop.feat(tg) VALUES
  (topology.toTopoGeom('POLYGON((0 0,20 0,20 20,0 20,0 0))', 't2862_pop', 1)),
  (topology.toTopoGeom('POLYGON((32 2,36 2,36 6,32 6,32 2))', 't2862_pop', 1));
SELECT NULL FROM topology.TopoGeo_AddPoint('t2862_pop', 'POINT(15 15)');

-- Load a collection that:
-- 1) adds nested inner polygons + splitting grid inside face 1,
-- 2) extends into universe 0 adjacent to face 1,
-- 3) wraps a moat around existing island face 2,
-- 4) adds an isolated point inside one of the new faces.
SELECT topology.TopoGeo_LoadGeometry('t2862_pop', 'GEOMETRYCOLLECTION(
  POLYGON((2 2,8 2,8 8,2 8,2 2),(3 3,7 3,7 7,3 7,3 3)),
  POLYGON((10 0,10 20,20 20,20 0,10 0)),
  POLYGON((20 0,25 0,25 10,20 10,20 0)),
  POLYGON((30 0,38 0,38 8,30 8,30 0)),
  POINT(22 5)
)'::geometry);

SELECT 'pop-counts',
       (SELECT count(*) FROM t2862_pop.face WHERE face_id > 0),
       (SELECT count(*) FROM t2862_pop.face WHERE face_id = -1),
       (SELECT count(*) FROM t2862_pop.edge_data WHERE left_face = -1 OR right_face = -1);
SELECT 'pop-tg1-eq',
       ST_Equals((SELECT tg::geometry FROM t2862_pop.feat WHERE id = 1), 'POLYGON((0 0,20 0,20 20,0 20,0 0))'),
       ST_Equals((SELECT tg::geometry FROM t2862_pop.feat WHERE id = 2), 'POLYGON((32 2,36 2,36 6,32 6,32 2))');
SELECT 'pop-iso-nodes',
       (SELECT containing_face = topology.GetFaceByPoint('t2862_pop', geom, 0)
        FROM t2862_pop.node WHERE ST_Equals(geom, 'POINT(15 15)')),
       (SELECT containing_face = topology.GetFaceByPoint('t2862_pop', geom, 0)
        FROM t2862_pop.node WHERE ST_Equals(geom, 'POINT(22 5)'));
SELECT 'unexpected invalidity', * FROM topology.ValidateTopology('t2862_pop');
SELECT NULL FROM topology.DropTopology('t2862_pop');

-- #2862: Tolerance with leading point and 3D (hasZ) batch preservation
SELECT NULL FROM topology.CreateTopology('t2862_z', 0, 0, true);
SELECT topology.TopoGeo_LoadGeometry('t2862_z', 'GEOMETRYCOLLECTION(
  LINESTRING Z (0 0 10, 10 0 10),
  LINESTRING Z (5 -5 20, 5 5 20),
  POLYGON Z ((0 0 10, 10 0 10, 10 10 10, 0 10 10, 0 0 10))
)'::geometry);
SELECT 'z-cross', ST_Z(geom) FROM t2862_z.node WHERE ST_Equals(ST_Force2D(geom), 'POINT(5 0)');
SELECT 'z-valid', count(*) FROM topology.ValidateTopology('t2862_z');
SELECT NULL FROM topology.DropTopology('t2862_z');

SELECT NULL FROM topology.CreateTopology('t2862_tol', 0, 0.5);
SELECT topology.TopoGeo_LoadGeometry('t2862_tol', 'GEOMETRYCOLLECTION(
  POINT(0.1 0.1),
  LINESTRING(0 0, 10 0),
  LINESTRING(10 0, 10 10),
  LINESTRING(10 10, 0 10),
  LINESTRING(0 10, 0 0)
)'::geometry);
SELECT 'tol-counts',
       (SELECT count(*) FROM t2862_tol.face WHERE face_id > 0),
       (SELECT count(*) FROM topology.ValidateTopology('t2862_tol'));
SELECT NULL FROM topology.DropTopology('t2862_tol');

-- #2862: Existing CCW square surrounded by a new outer ring and containing a
-- new inner ring must have both sides matched during multi-cell batch scanning.
SELECT NULL FROM topology.CreateTopology('t2862_nested');
SELECT topology.TopoGeo_LoadGeometry('t2862_nested', 'POLYGON((2 2,8 2,8 8,2 8,2 2))');
SELECT topology.TopoGeo_LoadGeometry('t2862_nested', 'GEOMETRYCOLLECTION(
  POLYGON((0 0,10 0,10 10,0 10,0 0)),
  POLYGON((4 4,6 4,6 6,4 6,4 4))
)'::geometry);
SELECT 'nested-check',
       (SELECT count(*) FROM t2862_nested.face WHERE face_id > 0),
       (SELECT bool_and(left_face > 0 AND right_face > 0)
        FROM t2862_nested.edge_data WHERE edge_id = 1),
       (SELECT count(*) FROM topology.ValidateTopology('t2862_nested'));
SELECT NULL FROM topology.DropTopology('t2862_nested');

-- #2862: Preserve input order for leading POINT Z in zero-tolerance 3D topologies.
SELECT NULL FROM topology.CreateTopology('t2862_z_order', 0, 0, true);
SELECT topology.TopoGeo_LoadGeometry('t2862_z_order', 'GEOMETRYCOLLECTION(
  POINT Z (0 0 99),
  LINESTRING Z (0 0 10, 10 0 10),
  LINESTRING Z (10 0 10, 10 10 10)
)'::geometry, 0);
SELECT 'z-lead-pt', ST_Z(geom)
FROM t2862_z_order.node WHERE ST_Equals(ST_Force2D(geom), 'POINT(0 0)');
SELECT 'z-lead-edge', ST_Z(ST_StartPoint(geom)), ST_Z(ST_EndPoint(geom))
FROM t2862_z_order.edge_data WHERE ST_Equals(ST_Force2D(geom), 'LINESTRING(0 0,10 0)');
SELECT 'z-lead-valid', count(*) FROM topology.ValidateTopology('t2862_z_order');
SELECT NULL FROM topology.DropTopology('t2862_z_order');

-- #2862: Short segment near 1e12 whose endpoints snap together must still have
-- its collapsed isolated node resolved (containing_face IS NOT NULL).
SELECT NULL FROM topology.CreateTopology('t2862_collapse');
SELECT topology.TopoGeo_LoadGeometry('t2862_collapse', 'GEOMETRYCOLLECTION(
  LINESTRING(1000000000000 0, 1000000000000.001 0),
  LINESTRING(1000000000010 0, 1000000000010 10)
)'::geometry);
SELECT 'collapse-iso',
       (SELECT count(*) FROM t2862_collapse.node n
        WHERE NOT EXISTS (SELECT 1 FROM t2862_collapse.edge_data e
                          WHERE e.start_node = n.node_id OR e.end_node = n.node_id)),
       (SELECT count(*) FROM t2862_collapse.node n
        WHERE n.containing_face IS NULL
          AND NOT EXISTS (SELECT 1 FROM t2862_collapse.edge_data e
                          WHERE e.start_node = n.node_id OR e.end_node = n.node_id)),
       (SELECT count(*) FROM topology.ValidateTopology('t2862_collapse'));
SELECT NULL FROM topology.DropTopology('t2862_collapse');

-- #2862: Deferred FK failure and in-call exception after lazy pivot creation
-- both roll back cleanly and allow a subsequent batch in the same transaction.
SELECT NULL FROM topology.CreateTopology('t2862_batch_rb');
SELECT topology.TopoGeo_LoadGeometry('t2862_batch_rb', 'POLYGON((0 0,10 0,10 10,0 10,0 0))');
CREATE FUNCTION t2862_fail_on_pivot_edge() RETURNS trigger AS $$
BEGIN
  IF NEW.left_face = -1 OR NEW.right_face = -1 THEN
    RAISE EXCEPTION 'boom-in-call';
  END IF;
  RETURN NEW;
END;
$$ LANGUAGE plpgsql;
CREATE TRIGGER trg_t2862_fail BEFORE INSERT ON t2862_batch_rb.edge_data
  FOR EACH ROW EXECUTE FUNCTION t2862_fail_on_pivot_edge();
BEGIN;
DO $$
BEGIN
  BEGIN
    PERFORM topology.TopoGeo_LoadGeometry('t2862_batch_rb', 'GEOMETRYCOLLECTION(
      LINESTRING(0 5,10 5),
      POLYGON((20 0,23 0,23 3,20 3,20 0))
    )'::geometry);
  EXCEPTION WHEN raise_exception THEN
    RAISE WARNING 'caught: %', SQLERRM;
  END;
  DROP TRIGGER trg_t2862_fail ON t2862_batch_rb.edge_data;
  PERFORM topology.TopoGeo_LoadGeometry('t2862_batch_rb', 'GEOMETRYCOLLECTION(
    LINESTRING(0 5,10 5),
    POLYGON((20 0,23 0,23 3,20 3,20 0))
  )'::geometry);
END;
$$;
SELECT 'batch-exc-after',
       (SELECT count(*) FROM t2862_batch_rb.face WHERE face_id > 0),
       (SELECT count(*) FROM t2862_batch_rb.face WHERE face_id = -1),
       (SELECT count(*) FROM topology.ValidateTopology('t2862_batch_rb'));
ROLLBACK;
DROP TRIGGER trg_t2862_fail ON t2862_batch_rb.edge_data;
DROP FUNCTION t2862_fail_on_pivot_edge();
BEGIN;
SET CONSTRAINTS t2862_batch_rb.face_exists, t2862_batch_rb.left_face_exists, t2862_batch_rb.right_face_exists DEFERRED;
SELECT topology.TopoGeo_LoadGeometry('t2862_batch_rb', 'GEOMETRYCOLLECTION(
  LINESTRING(0 5,10 5),
  POLYGON((20 0,23 0,23 3,20 3,20 0))
)'::geometry);
UPDATE t2862_batch_rb.edge_data SET left_face = 99999
WHERE edge_id = (SELECT max(edge_id) FROM t2862_batch_rb.edge_data);
COMMIT;
SELECT 'batch-rb-after',
       (SELECT count(*) FROM t2862_batch_rb.face WHERE face_id > 0),
       (SELECT count(*) FROM t2862_batch_rb.face WHERE face_id = -1),
       (SELECT count(*) FROM topology.ValidateTopology('t2862_batch_rb'));
SELECT NULL FROM topology.DropTopology('t2862_batch_rb');

-- #2862: Leading point snapping two existing edges closes a ring and registers
-- the resulting triangle face (area 6) with valid MBRs.
SELECT NULL FROM topology.CreateTopology('t2862_lead_close');
SELECT topology.TopoGeo_LoadGeometry('t2862_lead_close', 'LINESTRING(0 0,20 0)');
SELECT topology.TopoGeo_LoadGeometry('t2862_lead_close', 'LINESTRING(0 0,8 -1,20 -1)');
SELECT topology.TopoGeo_LoadGeometry('t2862_lead_close', 'GEOMETRYCOLLECTION(
  POINT(12 0),
  LINESTRING(100 0,110 0),
  LINESTRING(110 0,110 10)
)'::geometry, 1.1);
SELECT 'lead-close-area',
       (SELECT count(*) FROM t2862_lead_close.face WHERE face_id > 0),
       (SELECT round(ST_Area(topology.ST_GetFaceGeometry('t2862_lead_close', face_id))::numeric, 6)
        FROM t2862_lead_close.face WHERE face_id > 0),
       (SELECT count(*) FROM topology.ValidateTopology('t2862_lead_close'));
SELECT NULL FROM topology.DropTopology('t2862_lead_close');

-- #2862: Automatic tolerance (-1) on precision-0 topology near 1e12 must
-- preserve leading point coordinates instead of reordering behind lines.
SELECT NULL FROM topology.CreateTopology('t2862_auto_z');
SELECT topology.TopoGeo_LoadGeometry('t2862_auto_z', 'GEOMETRYCOLLECTION(
  POINT(1000000000000.001 0),
  LINESTRING(1000000000000 0,1000000000010 0),
  LINESTRING(1000000000010 0,1000000000010 10)
)'::geometry);
SELECT 'auto-lead-pt',
       (SELECT count(*) FROM t2862_auto_z.node
        WHERE ST_Equals(geom, 'POINT(1000000000000.001 0)')),
       (SELECT count(*) FROM topology.ValidateTopology('t2862_auto_z'));
SELECT NULL FROM topology.DropTopology('t2862_auto_z');

-- #2862: A batch consisting entirely of existing edges must succeed in a
-- READ ONLY transaction without inserting or deleting pivot face -1.
SELECT NULL FROM topology.CreateTopology('t2862_ro');
SELECT topology.TopoGeo_LoadGeometry('t2862_ro', 'LINESTRING(0 0,10 0)');
SELECT topology.TopoGeo_LoadGeometry('t2862_ro', 'LINESTRING(10 0,10 10)');
BEGIN READ ONLY;
SELECT topology.TopoGeo_LoadGeometry('t2862_ro', 'GEOMETRYCOLLECTION(
  LINESTRING(0 0,10 0),
  LINESTRING(10 0,10 10)
)'::geometry);
SELECT 'ro-ok', (SELECT count(*) FROM t2862_ro.edge_data);
COMMIT;
SELECT NULL FROM topology.DropTopology('t2862_ro');

-- #2862: Duplicate multi-vertex lines matching a single existing edge must
-- not be split at interior bends and must succeed in READ ONLY.
SELECT NULL FROM topology.CreateTopology('t2862_ro_dup');
SELECT topology.TopoGeo_LoadGeometry('t2862_ro_dup', 'LINESTRING(0 0,10 0,10 10)');
BEGIN READ ONLY;
SELECT topology.TopoGeo_LoadGeometry('t2862_ro_dup',
  'MULTILINESTRING((0 0,10 0,10 10),(0 0,10 0,10 10))'::geometry, 0);
SELECT 'ro-dup-ok', (SELECT count(*) FROM t2862_ro_dup.edge_data);
COMMIT;
SELECT NULL FROM topology.DropTopology('t2862_ro_dup');

-- #2862: Batch path must preserve original degree-2 input endpoints just
-- like the incremental fallback.
SELECT NULL FROM topology.CreateTopology('t2862_deg2_endpoints');
SELECT topology.TopoGeo_LoadGeometry('t2862_deg2_endpoints',
  'MULTILINESTRING((0 0,1 0),(1 0,2 0))'::geometry, 0);
SELECT 'deg2-endpoints',
       (SELECT count(*) FROM t2862_deg2_endpoints.node),
       (SELECT count(*) FROM t2862_deg2_endpoints.edge_data),
       (SELECT count(*) FROM topology.ValidateTopology('t2862_deg2_endpoints'));
SELECT NULL FROM topology.DropTopology('t2862_deg2_endpoints');

-- #2862: Tightly packed grid (>16 new shells) with an existing labelled island
-- exercises the GEOS STRtree query path end-to-end.
SELECT NULL FROM topology.CreateTopology('t2862_grid');
SELECT topology.TopoGeo_LoadGeometry('t2862_grid', 'POLYGON((0.25 0.25,0.75 0.25,0.75 0.75,0.25 0.75,0.25 0.25))');
SELECT topology.TopoGeo_LoadGeometry('t2862_grid', (
  SELECT ST_Collect(ST_MakeEnvelope(x * 2, y * 2, x * 2 + 1, y * 2 + 1))
  FROM generate_series(0, 4) AS x, generate_series(0, 4) AS y
));
SELECT 'grid-counts',
       (SELECT count(*) FROM t2862_grid.face WHERE face_id > 0),
       (SELECT count(*) FROM topology.ValidateTopology('t2862_grid'));
SELECT NULL FROM topology.DropTopology('t2862_grid');

-- #2862: Batch-loading duplicate lines that snap and close a ring with
-- existing edges registers the resulting face (matching single-line load).
SELECT NULL FROM topology.CreateTopology('t2862_reuse_close');
SELECT topology.TopoGeo_LoadGeometry('t2862_reuse_close', 'LINESTRING(0 0,20 0)'::geometry);
SELECT topology.TopoGeo_LoadGeometry('t2862_reuse_close', 'LINESTRING(0 0,8 -1,12 -1,30 -3)'::geometry);
SELECT topology.TopoGeo_LoadGeometry('t2862_reuse_close',
  'GEOMETRYCOLLECTION(LINESTRING(12 0,20 0), LINESTRING(12 0,20 0))'::geometry, 1.1);
SELECT 'reuse-close-area',
       (SELECT count(*) FROM t2862_reuse_close.face WHERE face_id > 0),
       (SELECT round(ST_Area(topology.ST_GetFaceGeometry('t2862_reuse_close', face_id))::numeric, 6)
        FROM t2862_reuse_close.face WHERE face_id > 0),
       (SELECT count(*) FROM topology.ValidateTopology('t2862_reuse_close'));
SELECT NULL FROM topology.DropTopology('t2862_reuse_close');

-- #2862: Closed-ring start anchor must be preserved when sharing a junction
-- with another line, matching incremental loading.
SELECT NULL FROM topology.CreateTopology('t2862_closed_anchor');
SELECT topology.TopoGeo_LoadGeometry('t2862_closed_anchor',
  'MULTILINESTRING((0 0,2 0,2 2,0 2,0 0),(2 0,3 0))'::geometry, 0);
SELECT 'closed-anchor-batch',
       (SELECT count(*) FROM t2862_closed_anchor.node),
       (SELECT count(*) FROM t2862_closed_anchor.edge_data),
       (SELECT count(*) FROM topology.ValidateTopology('t2862_closed_anchor'));
SELECT NULL FROM topology.DropTopology('t2862_closed_anchor');

-- #2862: Restricted callers without INSERT/DELETE on face must still be able
-- to load disconnected new lines (and match batch closed-ring anchors) via the
-- incremental fallback. CREATEROLE alone does not guarantee SET ROLE.
-- Report only mismatches so restricted regression accounts can skip these tests.
SELECT rolsuper AS can_switch_role
FROM pg_catalog.pg_roles WHERE rolname = current_user \gset
\if :can_switch_role
BEGIN;
SELECT NULL FROM topology.CreateTopology('t2862_priv');
SELECT 't2862_loader_' || pg_backend_pid() AS t2862_loader_role \gset
CREATE ROLE :"t2862_loader_role" NOLOGIN;
-- Resolve the geometry type because the harness schema variable includes a trailing dot.
SELECT n.nspname AS postgis_schema
FROM pg_catalog.pg_type t
JOIN pg_catalog.pg_namespace n ON n.oid = t.typnamespace
WHERE t.oid = pg_catalog.to_regtype(:'schema' || 'geometry') \gset
GRANT USAGE ON SCHEMA :"postgis_schema" TO :"t2862_loader_role";
GRANT USAGE ON SCHEMA topology TO :"t2862_loader_role";
GRANT USAGE ON SCHEMA t2862_priv TO :"t2862_loader_role";
GRANT SELECT ON topology.topology TO :"t2862_loader_role";
GRANT SELECT, UPDATE ON t2862_priv.face TO :"t2862_loader_role";
GRANT SELECT, INSERT, UPDATE, DELETE ON t2862_priv.node, t2862_priv.edge_data TO :"t2862_loader_role";
GRANT USAGE, SELECT ON SEQUENCE t2862_priv.node_node_id_seq, t2862_priv.edge_data_edge_id_seq TO :"t2862_loader_role";
SET ROLE :"t2862_loader_role";
SELECT topology.TopoGeo_LoadGeometry('t2862_priv',
  'MULTILINESTRING((0 0,10 0),(20 0,30 0))'::geometry);
RESET ROLE;
SELECT 'priv-ok',
       (SELECT count(*) FROM t2862_priv.edge_data),
       (SELECT count(*) FROM t2862_priv.face WHERE face_id > 0),
       (SELECT count(*) FROM topology.ValidateTopology('t2862_priv'))
EXCEPT VALUES ('priv-ok', 2, 0, 0);
SELECT NULL FROM topology.CreateTopology('t2862_closed_inc');
GRANT USAGE ON SCHEMA t2862_closed_inc TO :"t2862_loader_role";
GRANT SELECT ON topology.layer TO :"t2862_loader_role";
GRANT SELECT, UPDATE ON t2862_closed_inc.relation TO :"t2862_loader_role";
GRANT SELECT, INSERT, UPDATE ON t2862_closed_inc.face TO :"t2862_loader_role";
GRANT USAGE, SELECT ON SEQUENCE t2862_closed_inc.face_face_id_seq TO :"t2862_loader_role";
GRANT SELECT, INSERT, UPDATE, DELETE ON t2862_closed_inc.node, t2862_closed_inc.edge_data TO :"t2862_loader_role";
GRANT USAGE, SELECT ON SEQUENCE t2862_closed_inc.node_node_id_seq, t2862_closed_inc.edge_data_edge_id_seq TO :"t2862_loader_role";
SET ROLE :"t2862_loader_role";
SELECT topology.TopoGeo_LoadGeometry('t2862_closed_inc',
  'MULTILINESTRING((0 0,2 0,2 2,0 2,0 0),(2 0,3 0))'::geometry, 0);
RESET ROLE;
SELECT 'closed-anchor-inc',
       (SELECT count(*) FROM t2862_closed_inc.node),
       (SELECT count(*) FROM t2862_closed_inc.edge_data),
       (SELECT count(*) FROM topology.ValidateTopology('t2862_closed_inc'))
EXCEPT VALUES ('closed-anchor-inc', 3, 3, 0);
ROLLBACK;
\endif

-- #2862: A trigger introducing face -1 or unlabelled edges mid-batch (after
-- preflight) must be rejected instead of folding unrelated edges into resolution.
BEGIN;
SELECT NULL FROM topology.CreateTopology('t2862_trig_pre');
CREATE FUNCTION t2862_inject_before_pivot() RETURNS trigger AS $$
BEGIN
  IF NOT EXISTS (SELECT 1 FROM t2862_trig_pre.face WHERE face_id = -1) THEN
    INSERT INTO t2862_trig_pre.face(face_id) VALUES (-1);
  END IF;
  RETURN NEW;
END;
$$ LANGUAGE plpgsql;
CREATE TRIGGER trg_t2862_pre BEFORE INSERT ON t2862_trig_pre.node
  FOR EACH ROW EXECUTE FUNCTION t2862_inject_before_pivot();
DO $$
BEGIN
  PERFORM topology.TopoGeo_LoadGeometry('t2862_trig_pre',
    'MULTILINESTRING((0 0,10 0),(20 0,30 0))'::geometry);
  RAISE EXCEPTION 'expected pre-pivot rejection';
EXCEPTION WHEN OTHERS THEN
  RAISE WARNING 'pre-pivot: %',
    CASE WHEN SQLERRM LIKE '%face -1 or unlabelled edges appeared after preflight%'
         THEN 'rejected' ELSE SQLERRM END;
END;
$$;
ROLLBACK;

BEGIN;
SELECT NULL FROM topology.CreateTopology('t2862_trig_post');
CREATE FUNCTION t2862_inject_after_pivot() RETURNS trigger AS $$
DECLARE
  n1 integer;
  n2 integer;
BEGIN
  IF NEW.start_node <> NEW.end_node AND pg_trigger_depth() = 1 THEN
    INSERT INTO t2862_trig_post.node(geom) VALUES ('POINT(100 0)') RETURNING node_id INTO n1;
    INSERT INTO t2862_trig_post.node(geom) VALUES ('POINT(110 0)') RETURNING node_id INTO n2;
    INSERT INTO t2862_trig_post.edge_data(
      start_node, end_node, next_left_edge, abs_next_left_edge,
      next_right_edge, abs_next_right_edge, left_face, right_face, geom)
    VALUES (n1, n2, 99999, 99999, -99999, 99999, -1, -1, 'LINESTRING(100 0,110 0)');
  END IF;
  RETURN NEW;
END;
$$ LANGUAGE plpgsql;
CREATE TRIGGER trg_t2862_post AFTER INSERT ON t2862_trig_post.edge_data
  FOR EACH ROW EXECUTE FUNCTION t2862_inject_after_pivot();
DO $$
BEGIN
  PERFORM topology.TopoGeo_LoadGeometry('t2862_trig_post',
    'MULTILINESTRING((0 0,10 0),(20 0,30 0))'::geometry);
  RAISE EXCEPTION 'expected post-pivot rejection';
EXCEPTION WHEN OTHERS THEN
  RAISE WARNING 'post-pivot: %',
    CASE WHEN SQLERRM LIKE '%was not created by this batch%'
         THEN 'rejected' ELSE SQLERRM END;
END;
$$;
ROLLBACK;

-- #2862: A leading point trigger introducing an unlabelled edge after preflight
-- must still be rejected even when subsequent lines reuse existing edges and
-- no temporary pivot face -1 is created.
BEGIN;
SELECT NULL FROM topology.CreateTopology('t2862_trig_lead_pt');
SELECT topology.TopoGeo_LoadGeometry('t2862_trig_lead_pt', 'LINESTRING(0 0,10 0)');
SELECT topology.TopoGeo_LoadGeometry('t2862_trig_lead_pt', 'LINESTRING(10 0,10 10)');
CREATE FUNCTION t2862_inject_on_point() RETURNS trigger AS $$
DECLARE
  n1 integer;
  n2 integer;
BEGIN
  IF pg_trigger_depth() = 1 THEN
    INSERT INTO t2862_trig_lead_pt.face(face_id) VALUES (-1);
    INSERT INTO t2862_trig_lead_pt.node(geom) VALUES ('POINT(100 0)') RETURNING node_id INTO n1;
    INSERT INTO t2862_trig_lead_pt.node(geom) VALUES ('POINT(110 0)') RETURNING node_id INTO n2;
    INSERT INTO t2862_trig_lead_pt.edge_data(
      start_node, end_node, next_left_edge, abs_next_left_edge,
      next_right_edge, abs_next_right_edge, left_face, right_face, geom)
    VALUES (n1, n2, 99999, 99999, -99999, 99999, -1, -1, 'LINESTRING(100 0,110 0)');
  END IF;
  RETURN NEW;
END;
$$ LANGUAGE plpgsql;
CREATE TRIGGER trg_t2862_lead_pt AFTER INSERT ON t2862_trig_lead_pt.node
  FOR EACH ROW EXECUTE FUNCTION t2862_inject_on_point();
DO $$
BEGIN
  PERFORM topology.TopoGeo_LoadGeometry('t2862_trig_lead_pt', 'GEOMETRYCOLLECTION(
    POINT(50 0),
    LINESTRING(0 0,10 0),
    LINESTRING(10 0,10 10)
  )'::geometry, 0.001);
  RAISE EXCEPTION 'expected lead-point foreign edge rejection';
EXCEPTION WHEN OTHERS THEN
  RAISE WARNING 'lead-pt-foreign: %',
    CASE WHEN SQLERRM LIKE '%was not created by this batch%'
         THEN 'rejected' ELSE SQLERRM END;
END;
$$;
DO $$
BEGIN
  PERFORM topology.TopoGeo_LoadGeometry('t2862_trig_lead_pt', 'GEOMETRYCOLLECTION(
    LINESTRING(0 0,10 0),
    LINESTRING(10 0,10 10),
    POINT(50 0)
  )'::geometry, 0.001);
  RAISE EXCEPTION 'expected trailing-point foreign edge rejection';
EXCEPTION WHEN OTHERS THEN
  RAISE WARNING 'trail-pt-foreign: %',
    CASE WHEN SQLERRM LIKE '%was not created by this batch%'
         THEN 'rejected' ELSE SQLERRM END;
END;
$$;
ROLLBACK;

-- #2862: Splitting a caller-managed pre-existing unlabelled edge in an open
-- deferred transaction must fall back cleanly without tripping the batch guard.
BEGIN;
SELECT NULL FROM topology.CreateTopology('t2862_preexist_unlab');
SET CONSTRAINTS t2862_preexist_unlab.face_exists,
                t2862_preexist_unlab.left_face_exists,
                t2862_preexist_unlab.right_face_exists DEFERRED;
INSERT INTO t2862_preexist_unlab.node(geom) VALUES ('POINT(0 0)'), ('POINT(10 0)');
INSERT INTO t2862_preexist_unlab.edge_data(
  start_node, end_node, next_left_edge, abs_next_left_edge,
  next_right_edge, abs_next_right_edge, left_face, right_face, geom)
VALUES (1, 2, -1, 1, 1, 1, -1, -1, 'LINESTRING(0 0,10 0)');
SELECT topology.TopoGeo_LoadGeometry('t2862_preexist_unlab',
  'MULTILINESTRING((0 0,5 0),(5 0,10 0))'::geometry);
SELECT 'preexist-unlab-ok',
       (SELECT count(*) FROM t2862_preexist_unlab.edge_data WHERE left_face = -1 AND right_face = -1);
ROLLBACK;

-- #2862: Restricted callers with full face privileges but WITHOUT UPDATE on
-- edge_data must still be able to load disconnected new lines via fallback.
\if :can_switch_role
BEGIN;
SELECT NULL FROM topology.CreateTopology('t2862_priv_no_edge_upd');
SELECT 't2862_no_edge_upd_' || pg_backend_pid() AS t2862_no_edge_upd_role \gset
CREATE ROLE :"t2862_no_edge_upd_role" NOLOGIN;
SELECT n.nspname AS postgis_schema
FROM pg_catalog.pg_type t
JOIN pg_catalog.pg_namespace n ON n.oid = t.typnamespace
WHERE t.oid = pg_catalog.to_regtype(:'schema' || 'geometry') \gset
GRANT USAGE ON SCHEMA :"postgis_schema" TO :"t2862_no_edge_upd_role";
GRANT USAGE ON SCHEMA topology TO :"t2862_no_edge_upd_role";
GRANT USAGE ON SCHEMA t2862_priv_no_edge_upd TO :"t2862_no_edge_upd_role";
GRANT SELECT ON topology.topology TO :"t2862_no_edge_upd_role";
GRANT SELECT, INSERT, UPDATE, DELETE ON t2862_priv_no_edge_upd.face TO :"t2862_no_edge_upd_role";
GRANT SELECT, INSERT, UPDATE, DELETE ON t2862_priv_no_edge_upd.node TO :"t2862_no_edge_upd_role";
GRANT SELECT, INSERT, DELETE ON t2862_priv_no_edge_upd.edge_data TO :"t2862_no_edge_upd_role";
GRANT USAGE, SELECT ON SEQUENCE t2862_priv_no_edge_upd.node_node_id_seq,
  t2862_priv_no_edge_upd.edge_data_edge_id_seq TO :"t2862_no_edge_upd_role";
SET ROLE :"t2862_no_edge_upd_role";
SELECT topology.TopoGeo_LoadGeometry('t2862_priv_no_edge_upd',
  'MULTILINESTRING((0 0,10 0),(20 0,30 0))'::geometry);
RESET ROLE;
SELECT 'priv-no-edge-upd',
       (SELECT count(*) FROM t2862_priv_no_edge_upd.edge_data),
       (SELECT count(*) FROM t2862_priv_no_edge_upd.face WHERE face_id > 0),
       (SELECT count(*) FROM topology.ValidateTopology('t2862_priv_no_edge_upd'))
EXCEPT VALUES ('priv-no-edge-upd', 2, 0, 0);
ROLLBACK;
\endif

-- #2862: POINT EMPTY inside a mixed collection must be rejected consistently
-- in both incremental (1 line) and batch (2 lines) paths.
BEGIN;
SELECT NULL FROM topology.CreateTopology('t2862_pt_empty');
DO $$
DECLARE
  e_inc text;
  e_bat text;
  e_bat_lead text;
BEGIN
  BEGIN
    PERFORM topology.TopoGeo_LoadGeometry('t2862_pt_empty',
      'GEOMETRYCOLLECTION(POINT EMPTY, LINESTRING(0 0,10 0))'::geometry);
  EXCEPTION WHEN OTHERS THEN
    e_inc := SQLERRM;
  END;
  BEGIN
    PERFORM topology.TopoGeo_LoadGeometry('t2862_pt_empty',
      'GEOMETRYCOLLECTION(LINESTRING(0 0,10 0), LINESTRING(20 0,30 0), POINT EMPTY)'::geometry);
  EXCEPTION WHEN OTHERS THEN
    e_bat := SQLERRM;
  END;
  BEGIN
    PERFORM topology.TopoGeo_LoadGeometry('t2862_pt_empty',
      'GEOMETRYCOLLECTION(POINT EMPTY, LINESTRING(0 0,10 0), LINESTRING(20 0,30 0))'::geometry, 0);
  EXCEPTION WHEN OTHERS THEN
    e_bat_lead := SQLERRM;
  END;
  RAISE WARNING 'pt-empty-match: % % %',
    e_inc IS NOT NULL, e_bat = e_inc, e_bat_lead = e_inc;
END;
$$;
ROLLBACK;

-- #2862: At large coordinates, snapping an endpoint to the nearest edge
-- must preserve the thin face between the straight and bent lines. Their
-- separation exceeds the requested tolerance.
BEGIN;
SELECT NULL FROM topology.CreateTopology('t2862_collapse_a');
SELECT NULL FROM topology.TopoGeo_AddLineString('t2862_collapse_a',
  ST_Translate('LINESTRING(-4 0,4 0)'::geometry, 1e12, 0));
SELECT topology.TopoGeo_LoadGeometry('t2862_collapse_a',
  ST_Translate('GEOMETRYCOLLECTION(POINT(20 20),LINESTRING(-4 0,0 0.001,4 0),LINESTRING(0 -0.001,0 -4))'::geometry, 1e12, 0),
  0.0001);
SELECT 'nearest-batch-bent',
       (SELECT count(*) FROM t2862_collapse_a.edge_data),
       (SELECT count(*) FROM t2862_collapse_a.face WHERE face_id > 0),
       (SELECT count(*) FROM topology.ValidateTopology('t2862_collapse_a'));

SELECT NULL FROM topology.CreateTopology('t2862_collapse_b');
SELECT NULL FROM topology.TopoGeo_AddLineString('t2862_collapse_b',
  ST_Translate('LINESTRING(-4 0,0 0.001,4 0)'::geometry, 1e12, 0));
SELECT topology.TopoGeo_LoadGeometry('t2862_collapse_b',
  ST_Translate('GEOMETRYCOLLECTION(POINT(20 20),LINESTRING(-4 0,4 0),LINESTRING(0 -0.001,0 -4))'::geometry, 1e12, 0),
  0.0001);
SELECT 'nearest-batch-straight',
       (SELECT count(*) FROM t2862_collapse_b.edge_data),
       (SELECT count(*) FROM t2862_collapse_b.face WHERE face_id > 0),
       (SELECT count(*) FROM topology.ValidateTopology('t2862_collapse_b'));

SELECT NULL FROM topology.CreateTopology('t2862_collapse_poly');
CREATE TABLE t2862_collapse_poly_feat(id int primary key);
SELECT NULL FROM topology.AddTopoGeometryColumn('t2862_collapse_poly', 'public', 't2862_collapse_poly_feat', 'tg', 'POLYGON');
SELECT NULL FROM topology.TopoGeo_AddLineString('t2862_collapse_poly',
  ST_Translate('LINESTRING(-4 0,0 0.001,4 0)'::geometry, 1e12, 0));
SELECT NULL FROM topology.TopoGeo_AddLineString('t2862_collapse_poly',
  ST_Translate('LINESTRING(4 0,4 10,-4 10,-4 0)'::geometry, 1e12, 0));
INSERT INTO t2862_collapse_poly_feat VALUES (
  1, topology.CreateTopoGeom('t2862_collapse_poly', 3, 1, '{{1,3}}'::topology.topoelementarray));
SELECT topology.TopoGeo_LoadGeometry('t2862_collapse_poly',
  ST_Translate('GEOMETRYCOLLECTION(POINT(20 20),LINESTRING(-4 0,4 0),LINESTRING(0 -0.001,0 -4))'::geometry, 1e12, 0),
  0.0001);
SELECT 'nearest-batch-poly',
       (SELECT array_agg(face_id ORDER BY face_id) FROM t2862_collapse_poly.face WHERE face_id > 0),
       (SELECT count(*) FROM t2862_collapse_poly.relation WHERE element_type = 3 AND element_id = 1),
       (SELECT round(ST_Area(tg::geometry)::numeric, 3) FROM t2862_collapse_poly_feat WHERE id = 1),
       (SELECT count(*) FROM topology.ValidateTopology('t2862_collapse_poly'));
ROLLBACK;

-- #2862: Non-zero tolerance batch loading must snap incoming lines onto
-- existing edges before noding them against each other, avoiding an
-- unnecessary 4-way split at (5,0).
BEGIN;
SELECT NULL FROM topology.CreateTopology('t2862_tol_snap_reuse');
SELECT NULL FROM topology.TopoGeo_AddLineString('t2862_tol_snap_reuse', 'LINESTRING(0 0,10 0)');
SELECT topology.TopoGeo_LoadGeometry('t2862_tol_snap_reuse',
  'MULTILINESTRING((0 -0.25,10 0.25),(0 0.25,10 -0.25))'::geometry, 1);
SELECT 'tol-snap-reuse',
       (SELECT count(*) FROM t2862_tol_snap_reuse.node),
       (SELECT count(*) FROM t2862_tol_snap_reuse.edge_data),
       (SELECT count(*) FROM topology.ValidateTopology('t2862_tol_snap_reuse'));
ROLLBACK;

-- #2862: A trailing-point trigger injecting only face -1 (no unlabelled edges)
-- after all lines reuse existing edges must still be rejected.
BEGIN;
SELECT NULL FROM topology.CreateTopology('t2862_trig_trail_pivot');
SELECT topology.TopoGeo_LoadGeometry('t2862_trig_trail_pivot', 'LINESTRING(0 0,10 0)');
SELECT topology.TopoGeo_LoadGeometry('t2862_trig_trail_pivot', 'LINESTRING(10 0,10 10)');
CREATE FUNCTION t2862_inject_pivot_only() RETURNS trigger AS $$
BEGIN
  IF pg_trigger_depth() = 1 AND NOT EXISTS (SELECT 1 FROM t2862_trig_trail_pivot.face WHERE face_id = -1) THEN
    INSERT INTO t2862_trig_trail_pivot.face(face_id) VALUES (-1);
  END IF;
  RETURN NEW;
END;
$$ LANGUAGE plpgsql;
CREATE TRIGGER trg_t2862_trail_pivot AFTER INSERT ON t2862_trig_trail_pivot.node
  FOR EACH ROW EXECUTE FUNCTION t2862_inject_pivot_only();
DO $$
BEGIN
  PERFORM topology.TopoGeo_LoadGeometry('t2862_trig_trail_pivot', 'GEOMETRYCOLLECTION(
    LINESTRING(0 0,10 0),
    LINESTRING(10 0,10 10),
    POINT(50 0)
  )'::geometry, 0.001);
  RAISE EXCEPTION 'expected trailing-point pivot-only rejection';
EXCEPTION WHEN OTHERS THEN
  RAISE WARNING 'trail-pt-pivot-only: %',
    CASE WHEN SQLERRM LIKE '%face -1 or unlabelled edges appeared after preflight%'
         THEN 'rejected' ELSE SQLERRM END;
END;
$$;
SELECT 'trail-pt-pivot-leftover',
       (SELECT count(*) FROM t2862_trig_trail_pivot.face WHERE face_id = -1);
ROLLBACK;

-- #2862: A new outer ring and spur must preserve the nested face labels.
SELECT NULL FROM topology.CreateTopology('t2862_spur');
SELECT topology.TopoGeo_LoadGeometry('t2862_spur', 'LINESTRING(2 2,8 2,8 8,2 8,2 2)', 0);
SELECT topology.TopoGeo_LoadGeometry('t2862_spur', 'LINESTRING(4 4,6 4,6 6,4 6,4 4)', 0);
SELECT topology.TopoGeo_LoadGeometry('t2862_spur', 'MULTILINESTRING((0 0,10 0,10 10,0 10,0 0),(4 4,5 5))', 0);
SELECT 'nested-spur',
       (SELECT count(*) FROM t2862_spur.face WHERE face_id > 0),
       (SELECT count(*) FROM t2862_spur.edge_data),
       (SELECT count(*) FROM t2862_spur.edge_data
        WHERE ST_Equals(geom, 'LINESTRING(4 4,5 5)') AND left_face = 2 AND right_face = 2),
       (SELECT count(*) FROM topology.ValidateTopology('t2862_spur'));
SELECT NULL FROM topology.DropTopology('t2862_spur');

-- #2862: A collapsed component on an edge must split it; one away from
-- edges remains an isolated node.
SELECT NULL FROM topology.CreateTopology('t2862_collapsed_point');
SELECT topology.TopoGeo_LoadGeometry('t2862_collapsed_point', 'LINESTRING(0 0,10 0)', 0);
SELECT topology.TopoGeo_LoadGeometry('t2862_collapsed_point', 'MULTILINESTRING((5 0,5 0),(20 0,21 0))', 0);
SELECT 'collapsed-on-edge',
       (SELECT count(*) FROM t2862_collapsed_point.node),
       (SELECT count(*) FROM t2862_collapsed_point.edge_data),
       (SELECT count(*) FROM t2862_collapsed_point.node WHERE ST_Equals(geom, 'POINT(5 0)')),
       (SELECT count(*) FROM topology.ValidateTopology('t2862_collapsed_point'));
SELECT NULL FROM topology.DropTopology('t2862_collapsed_point');
SELECT NULL FROM topology.CreateTopology('t2862_collapsed_isolated');
SELECT topology.TopoGeo_LoadGeometry('t2862_collapsed_isolated', 'MULTILINESTRING((5 0,5 0),(20 0,21 0))', 0);
SELECT 'collapsed-isolated',
       (SELECT count(*) FROM t2862_collapsed_isolated.node WHERE ST_Equals(geom, 'POINT(5 0)') AND containing_face = 0),
       (SELECT count(*) FROM t2862_collapsed_isolated.edge_data),
       (SELECT count(*) FROM topology.ValidateTopology('t2862_collapsed_isolated'));
SELECT NULL FROM topology.DropTopology('t2862_collapsed_isolated');

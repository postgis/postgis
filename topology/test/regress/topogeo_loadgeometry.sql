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

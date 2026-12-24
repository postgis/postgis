SET client_min_messages TO WARNING;

\i :top_builddir/topology/test/load_topology.sql

-- Documented example and single-pass, polygon-ring, removal and collection cases.
SELECT 'city_example', ST_AsText(
  topology.TopoSnap('city_data', 'LINESTRING(0 0, 50 50)', 10)
);
SELECT label, ST_AsText(topology.TopoSnap('city_data', wkt::geometry, snap, removal, recursive))
FROM (VALUES
  (1, 'single_pass', 'LINESTRING(0 0, 50 50)', 10, -1, false),
  (2, 'polygon_hole', 'POLYGON((0 0, 50 0, 50 50, 0 50, 0 0),(10 21, 34 21, 34 29, 10 29, 10 21))', 2, -1, true),
  (3, 'remove', 'LINESTRING(9 22, 15 22.5, 21 22.5, 35 22, 40 22.5, 47 22)', 0, 1, true),
  (4, 'multi', 'MULTILINESTRING((8 22, 48 22),(8 6, 48 6))', 2, -1, true),
  (5, 'empty', 'GEOMETRYCOLLECTION EMPTY', 10, -1, true)
) AS cases(seq, label, wkt, snap, removal, recursive)
ORDER BY seq;

-- SQL argument validation.
SELECT 'nulls',
  topology.TopoSnap(NULL, 'POINT(0 0)', 1) IS NULL,
  topology.TopoSnap('no_such_topo', NULL, 1) IS NULL,
  topology.TopoSnap('no_such_topo', 'POINT(0 0)', NULL) IS NULL,
  topology.TopoSnap('no_such_topo', 'POINT(0 0)', 1, NULL) IS NULL,
  topology.TopoSnap('no_such_topo', 'POINT(0 0)', 1, -1, NULL) IS NULL;
SELECT topology.TopoSnap('city_data', 'POINT(0 0)', -2);
SELECT topology.TopoSnap('city_data', 'POINT(0 0)', 'NaN'::float8);
SELECT topology.TopoSnap('city_data', 'POINT(0 0)', 1, 'Infinity'::float8);
SELECT topology.TopoSnap('no_such_topo', 'POINT(0 0)', 1);
SELECT NULL FROM topology.DropTopology('city_data');

-- Quoted topology name and a search path without the PostGIS schema.
SELECT n.nspname AS postgis_schema
FROM pg_catalog.pg_type t
JOIN pg_catalog.pg_namespace n ON n.oid = t.typnamespace
WHERE t.oid = pg_catalog.to_regtype('geometry') \gset
BEGIN;
SELECT NULL FROM topology.CreateTopology('Snap "Precision"', 4326, 2);
SELECT NULL FROM topology.TopoGeo_AddLineString('Snap "Precision"', 'SRID=4326;LINESTRING(0 0, 5 1.5, 10 0)', 0);
-- Empty geometries still have to match the topology SRID.
SAVEPOINT check_srid;
SELECT topology.TopoSnap('Snap "Precision"', 'LINESTRING EMPTY', 1);
ROLLBACK TO check_srid;
SET LOCAL search_path = pg_catalog;
SELECT 'precision_srid', :"postgis_schema".ST_AsEWKT(topology.TopoSnap(
  topology_name => 'Snap "Precision"', geom => 'SRID=4326;LINESTRING(0 0, 10 0)'
));
ROLLBACK;

-- STABLE SPI reads share the statement snapshot, including after a topology write.
BEGIN;
SET TRANSACTION ISOLATION LEVEL READ COMMITTED;
SELECT NULL FROM topology.CreateTopology('snap_spi');
SELECT NULL FROM topology.TopoGeo_AddLineString('snap_spi', 'LINESTRING(0 0, 5 1)', 0);
SELECT 'stable_same_stmt',
  ST_AsText(topology.TopoSnap('snap_spi', 'LINESTRING(0 0, 10 0)', 2)),
  CASE WHEN (SELECT count(*) FROM topology.TopoGeo_AddLineString('snap_spi', 'LINESTRING(7 1.5, 7 3)', 0)) >= 0
       THEN ST_AsText(topology.TopoSnap('snap_spi', 'LINESTRING(0 0, 10 0)', 2))
  END;
SELECT 'stable_next_stmt', ST_AsText(topology.TopoSnap('snap_spi', 'LINESTRING(0 0, 10 0)', 2));

-- A caught TopoSnap error must preserve the enclosing write guard and error flavor.
CREATE FUNCTION snap_spi_trigger() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
  BEGIN
    PERFORM topology.TopoSnap('snap_spi', 'SRID=4326;POINT(0 0)', 1);
  EXCEPTION WHEN OTHERS THEN
    RAISE WARNING 'nested snap: %', SQLERRM;
  END;
  BEGIN
    PERFORM * FROM topology.TopoGeo_AddLineStringDetails('snap_spi', 'LINESTRING(0 5, 10 5)', 0);
  EXCEPTION WHEN OTHERS THEN
    RAISE WARNING 'nested write: %', regexp_replace(SQLERRM, '^.*(Re-entrant modification.*)$', E'\\1');
  END;
  RETURN NEW;
END $$;
CREATE TRIGGER snap_spi_trigger BEFORE INSERT ON snap_spi.edge_data
FOR EACH ROW EXECUTE FUNCTION snap_spi_trigger();
SELECT 'nested_outer', count(*)
FROM topology.TopoGeo_AddLineStringDetails('snap_spi', 'LINESTRING(0 6, 10 6)', 0);
DO $$
BEGIN
  PERFORM topology.TopoSnap('no_such_topo', 'POINT(0 0)', 1);
EXCEPTION WHEN OTHERS THEN
  NULL;
END $$;
SELECT topology.GetEdgeByPoint('no_such_topo', 'POINT(0 0)', 0);
ROLLBACK;

-- Recursion can grow the edge fetch box, and removal can create new snap segments.
SELECT NULL FROM topology.CreateTopology('snap_grow');
SELECT NULL FROM topology.TopoGeo_AddLineString('snap_grow', 'LINESTRING(0 0, 5 2.4)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('snap_grow', 'LINESTRING(5 2.4, 5 2.6)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('snap_grow', 'LINESTRING(5 2.6, 7 3.8)', 0);
SELECT 'workext_grow', ST_AsText(topology.TopoSnap('snap_grow', 'LINESTRING(0 0, 10 0)', 2.5));
SELECT NULL FROM topology.DropTopology('snap_grow');

SELECT NULL FROM topology.CreateTopology('snap_cycle');
SELECT NULL FROM topology.TopoGeo_AddLineString('snap_cycle', 'LINESTRING(-10 0, 20 0)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('snap_cycle', 'LINESTRING(7 0.5, 7 2)', 0);
SELECT 'add_remove_converge', ST_AsText(
  topology.TopoSnap('snap_cycle', 'LINESTRING(0 -0.5, 4 0.25, 10 -0.5)', 1, 0.5)
);
SELECT NULL FROM topology.DropTopology('snap_cycle');

-- Linear parts of curved geometry snap and interpolate Z/M. Circular arcs survive.
SELECT NULL FROM topology.CreateTopology('snap_shapes');
SELECT NULL FROM topology.TopoGeo_AddLineString('snap_shapes', 'LINESTRING(5 1, 5 2)', 0);
SELECT label, ST_AsText(topology.TopoSnap('snap_shapes', wkt::geometry, tol))
FROM (VALUES
  (1, 'zm_interp', 'LINESTRING ZM(0 0 10 100, 10 0 20 200)', 1),
  (2, 'curve_polygon', 'CURVEPOLYGON(COMPOUNDCURVE((0 0,10 0),CIRCULARSTRING(10 0,15 5,20 0),(20 0,0 0)))', 2),
  -- Identical XY segments with different M values break ties independently of traversal order.
  (3, 'identical_xy_m_fwd', 'LINESTRING M(0 0 0, 10 0 10, 0 0 20)', 1),
  (4, 'identical_xy_m_rev', 'LINESTRING M(0 0 20, 10 0 10, 0 0 0)', 1)
) AS cases(seq, label, wkt, tol)
ORDER BY seq;
SELECT NULL FROM topology.DropTopology('snap_shapes');

-- A covered segment wins an equal-distance tie and blocks insertion in either direction.
SELECT NULL FROM topology.CreateTopology('snap_covered');
SELECT NULL FROM topology.TopoGeo_AddLineString('snap_covered', 'LINESTRING(0 0, 4 0, 2 1)', 0);
SELECT label, ST_AsText(topology.TopoSnap('snap_covered', wkt::geometry, 1))
FROM (VALUES
  ('covered_fwd', 'LINESTRING(0 0, 4 0, 4 2, 0 2)'),
  ('covered_rev', 'LINESTRING(0 2, 4 2, 4 0, 0 0)')
) AS cases(label, wkt)
ORDER BY label;
SELECT NULL FROM topology.DropTopology('snap_covered');

-- A clamped on-disk edge bbox must still find a vertex beyond float4 range.
SELECT NULL FROM topology.CreateTopology('snap_huge');
SELECT NULL FROM topology.TopoGeo_AddLineString('snap_huge', 'LINESTRING(5 1e40, 5 2e40, 6 2e40)', 0);
SELECT 'bbox_1e40', ST_NPoints(topology.TopoSnap('snap_huge', 'LINESTRING(0 1e40, 10 1e40)', 0));
SELECT NULL FROM topology.DropTopology('snap_huge');

-- Serialized N-D bounds retain the hole's M maximum after removing the shell's maximum.
SELECT NULL FROM topology.CreateTopology('snap_bbox');
SELECT NULL FROM topology.TopoGeo_AddLineString('snap_bbox', 'LINESTRING(0 0, 10 0)', 0);
WITH snapped AS (
  SELECT topology.TopoSnap('snap_bbox',
    'POLYGON M((0 0 0,5 0 100,10 0 0,10 10 0,0 10 0,0 0 0),(2 2 0,2 4 50,4 4 0,4 2 0,2 2 0))',
    0, 0) AS g
)
SELECT 'hole_m_bbox_nd', g &&& 'POINT M(0.5 0.5 50)'::geometry, g &&& 'POINT M(0.5 0.5 100)'::geometry
FROM snapped;

-- Surface patches keep their vertices, including the hole's M maximum.
WITH snapped AS (
  SELECT topology.TopoSnap('snap_bbox',
    'GEOMETRYCOLLECTION ZM(POLYHEDRALSURFACE ZM(((-2 0 0 0,8 0 0 0,8 10 0 0,-2 10 0 0,-2 0 0 0),
      (2 2 0 5,2 4 0 5,4 4 0 5,4 2 0 5,2 2 0 5))),LINESTRING ZM(-2 0 0 0,8 0 0 0))', 0) AS g
)
SELECT 'patch_bounds', ST_NPoints(ST_GeometryN(g, 1)), ST_NPoints(ST_GeometryN(g, 2)),
  g &&& 'POINT ZM(2 2 0 5)'::geometry FROM snapped;

-- Without an explicit box, a trailing NaN can lose the finite Z in a GiST key.
BEGIN;
CREATE TEMP TABLE snap_lines AS
WITH input AS (
  SELECT ST_SetPoint('LINESTRING Z(0 0 100,5 0 200,10 0 0)', 2, ST_MakePoint(10, 0, 'NaN'::float8)) AS g
)
SELECT topology.TopoSnap('snap_bbox', CASE WHEN multi THEN ST_Multi(g) ELSE g END, 0, 0) AS geom
FROM input CROSS JOIN (VALUES (true), (false)) AS cases(multi);
SELECT 'nan_z_bbox', bool_and(ST_NPoints(geom) = 2), bool_and(geom &&& 'POINT Z(5 0 100)'::geometry),
  bool_or(geom &&& 'POINT Z(5 0 0)'::geometry) FROM snap_lines;
CREATE INDEX ON snap_lines USING gist (geom gist_geometry_ops_nd);
SET LOCAL enable_seqscan = off;
SELECT 'nan_z_index', count(*) FROM snap_lines WHERE geom &&& 'POINT Z(5 0 100)'::geometry;
ROLLBACK;

-- A circular arc's bounds survive in a ZM collection in either component order.
WITH parts AS (
  SELECT 'CIRCULARSTRING ZM(0 0 1 10,0 2 50 500,2 0 2 20)'::geometry AS arc,
         'POLYGON ZM((0 0 0 0,2 0 0 0,2 2 0 0,0 2 0 0,0 0 0 0))'::geometry AS shell
), snapped AS (
  SELECT arc_first, topology.TopoSnap('snap_bbox',
    CASE WHEN arc_first THEN ST_Collect(arc, shell) ELSE ST_Collect(shell, arc) END, 0, 0) AS g
  FROM parts CROSS JOIN (VALUES (true), (false)) AS orders(arc_first)
)
SELECT 'arc_zm_bbox', arc_first, ST_Zmflag(g), ST_XMin(g) < -0.4,
  g &&& 'POINT ZM(2.4 2.4 50 500)'::geometry
FROM snapped
ORDER BY arc_first DESC;
SELECT NULL FROM topology.DropTopology('snap_bbox');

set client_min_messages to WARNING;

SELECT CreateTopology('tt') > 0;
CREATE TABLE tt.areas(id serial, g geometry);
INSERT INTO tt.areas(g) VALUES ('POLYGON((0 0,1 1,1 3,0 4,-2 3,-1 1,0 0))'),
                               ('POLYGON((0 0,1 1,1 3,2 3,2 0,0 0))');
CREATE TEMP TABLE _test_layers AS SELECT 1 as id,
  AddTopoGeometryColumn('tt', 'tt', 'areas', 'tg', 'polygon') as layer_id;
SELECT 'L' || layer_id FROM _test_layers WHERE id = 1;
UPDATE tt.areas SET tg = toTopoGeom(g, 'tt', 1);

-- ensures this point won't be removed
SELECT 'N' || TopoGeo_addPoint('tt', 'POINT(1 3)');

SELECT 'S1',
  -- Point 1 3 is removed when simplifying the simple (unconstrained) geometry
  ST_Equals(ST_Simplify( g, 1), 'POLYGON((0 0,1 3,-2 3,0 0))'),
  ST_Equals(ST_Simplify(tg, 1), 'POLYGON((0 0,1 3,-2 3,0 0))')
FROM tt.areas WHERE id = 1;
SELECT 'S2',
  ST_Equals(ST_Simplify( g, 1), 'POLYGON((0 0,1 3,2 0,0 0))'),
  ST_Equals(ST_Simplify(tg, 1), 'POLYGON((0 0,1 3,2 0,0 0))')
FROM tt.areas WHERE id = 2;

-- Test hierarchical -- see http://trac.osgeo.org/postgis/ticket/2547

CREATE TABLE tt.bigareas(id serial, g geometry);
INSERT INTO _test_layers SELECT 2,
  AddTopoGeometryColumn('tt', 'tt', 'bigareas', 'tg', 'polygon', layer_id)
  FROM _test_layers WHERE id = 1;
SELECT 'L' || layer_id FROM _test_layers WHERE id = 2;
INSERT INTO tt.bigareas (tg) SELECT
  topology.CreateTopoGeom( 'tt', 3,
    (select layer_id from _test_layers where id = 2),
    TopoElementArray_agg(ARRAY[r.topogeo_id, r.layer_id]))
  FROM tt.relation r, _test_layers l1
  WHERE r.layer_id = l1.layer_id AND l1.id = 1
  GROUP BY r.topogeo_id ORDER BY r.topogeo_id;
UPDATE tt.bigareas a SET g = st_multi(o.g) FROM tt.areas o WHERE a.id = o.id;

SELECT 'HS1',
  -- Point 1 3 is removed when simplifying the simple (unconstrained) geometry
  ST_Equals(ST_Simplify( g, 1), 'POLYGON((0 0,1 3,-2 3,0 0))'),
  ST_Equals(ST_Simplify(tg, 1), 'POLYGON((0 0,1 3,-2 3,0 0))')
FROM tt.bigareas WHERE id = 1;
SELECT 'HS2',
  ST_Equals(ST_Simplify( g, 1), 'POLYGON((0 0,1 3,2 0,0 0))'),
  ST_Equals(ST_Simplify(tg, 1), 'POLYGON((0 0,1 3,2 0,0 0))')
FROM tt.bigareas WHERE id = 2;

SELECT DropTopology('tt') IS NULL;

-- See http://trac.osgeo.org/postgis/ticket/5093
SELECT CreateTopology('tl') > 0;
CREATE TABLE tl.lines(id serial, g geometry);
INSERT INTO tl.lines(g) VALUES ('LINESTRING(0 0,10 0,10 10,0 0)');
SELECT 'L' || AddTopoGeometryColumn('tl', 'tl', 'lines', 'tg', 'line');
UPDATE tl.lines SET tg = toTopoGeom(g, 'tl', 1);

SELECT 'S3',
  ST_AsText(ST_Simplify(tg, 100)),
  ST_Simplify(tg, 100) IS NULL
FROM tl.lines WHERE id = 1;

SELECT 'S3_tol0',
  ST_Equals(ST_Simplify(tg, 0), g),
  ST_AsText(ST_Simplify(tg, 'NaN'::float8)),
  ST_AsText(ST_Simplify(tg, 'Infinity'::float8))
FROM tl.lines WHERE id = 1;

SELECT 'S3_strict',
  ST_Simplify(NULL::topology.TopoGeometry, 1) IS NULL,
  ST_Simplify(tg, NULL::float8) IS NULL
FROM tl.lines WHERE id = 1;

SELECT DropTopology('tl') IS NULL;

-- Extended coverage: SRID preservation, multi-edge, empty, areal collapse,
-- mixed collections, hierarchical layers, quoted topology names, search_path.
SELECT CreateTopology('tl "q"', 4326) > 0;
CREATE TABLE "tl ""q""".lines(id serial, g geometry);
SELECT 'LQ_L' || AddTopoGeometryColumn('tl "q"', 'tl "q"', 'lines', 'tg', 'line');
INSERT INTO "tl ""q""".lines(g) VALUES
  ('SRID=4326;LINESTRING(0 0,10 0,10 10,0 0)'),
  ('SRID=4326;LINESTRING(100 0,110 0,110 10,100 0)'),
  ('SRID=4326;MULTILINESTRING((200 0,210 0,210 10,200 0),(250 0,260 0))');
SELECT TopoGeo_addPoint('tl "q"', 'SRID=4326;POINT(110 0)') > 0;
UPDATE "tl ""q""".lines SET tg = toTopoGeom(g, 'tl "q"', 1);

SELECT 'LQ_' || id, ST_AsEWKT(ST_Simplify(tg, 100))
FROM "tl ""q""".lines ORDER BY id;

CREATE TABLE "tl ""q""".hlines(id serial);
SELECT 'LQ_HL' || AddTopoGeometryColumn('tl "q"', 'tl "q"', 'hlines', 'tg', 'line', 1);
INSERT INTO "tl ""q""".hlines(tg)
SELECT CreateTopoGeom('tl "q"', 2, 2, TopoElementArray_agg(ARRAY[(tg).id, (tg).layer_id]))
FROM "tl ""q""".lines WHERE id IN (1, 3);
INSERT INTO "tl ""q""".hlines(tg)
SELECT CreateTopoGeom('tl "q"', 2, 2, TopoElementArray_agg(ARRAY[(tg).id, (tg).layer_id]))
FROM "tl ""q""".lines WHERE id = 1;

SELECT n.nspname AS postgis_schema
FROM pg_catalog.pg_type t
JOIN pg_catalog.pg_namespace n ON n.oid = t.typnamespace
WHERE t.oid = pg_catalog.to_regtype(:'schema' || 'geometry') \gset

BEGIN;
SELECT pg_catalog.set_config('search_path', pg_catalog.quote_ident(:'postgis_schema'), true) AS _sp \gset
SELECT 'LQ_HIER_' || id, ST_AsEWKT(topology.ST_Simplify(tg, 100))
FROM "tl ""q""".hlines ORDER BY id;
COMMIT;

CREATE TABLE "tl ""q""".areas(id serial, g geometry);
SELECT 'LQ_A' || AddTopoGeometryColumn('tl "q"', 'tl "q"', 'areas', 'tg', 'polygon');
INSERT INTO "tl ""q""".areas(g) VALUES ('SRID=4326;POLYGON((300 0,310 0,310 10,300 0))');
UPDATE "tl ""q""".areas SET tg = toTopoGeom(g, 'tl "q"', 3);
SELECT 'LQ_AREA_COLLAPSE', ST_AsEWKT(ST_Simplify(tg, 100)) FROM "tl ""q""".areas;

CREATE TABLE "tl ""q""".colls(id serial, g geometry);
SELECT 'LQ_C' || AddTopoGeometryColumn('tl "q"', 'tl "q"', 'colls', 'tg', 'collection');
INSERT INTO "tl ""q""".colls(g) VALUES
  ('SRID=4326;GEOMETRYCOLLECTION(POINT(400 0),LINESTRING(410 0,420 0,420 10,410 0),POLYGON((430 0,440 0,440 10,430 0)))'),
  ('SRID=4326;GEOMETRYCOLLECTION(LINESTRING(500 0,510 0,510 10,500 0))'),
  ('SRID=4326;GEOMETRYCOLLECTION(POINT(600 0),POINT(610 0),POLYGON((620 0,630 0,630 10,620 0)))'),
  ('SRID=4326;GEOMETRYCOLLECTION(POLYGON((700 0,710 0,710 10,700 0)),POLYGON((720 0,730 0,730 10,720 0)))'),
  ('SRID=4326;GEOMETRYCOLLECTION(POINT(800 0),POLYGON((810 0,820 0,820 10,810 0)),POLYGON((830 0,840 0,840 10,830 0)))');
UPDATE "tl ""q""".colls SET tg = toTopoGeom(g, 'tl "q"', 4);

SELECT 'LQ_COLL_KEEP_' || id, ST_AsEWKT(ST_Normalize(ST_Simplify(tg, 1)))
FROM "tl ""q""".colls ORDER BY id;
SELECT 'LQ_COLL_100_' || id, ST_AsEWKT(ST_Normalize(ST_Simplify(tg, 100)))
FROM "tl ""q""".colls ORDER BY id;

CREATE TABLE "tl ""q""".pts(id serial, g geometry);
SELECT 'LQ_P' || AddTopoGeometryColumn('tl "q"', 'tl "q"', 'pts', 'tg', 'point');
SELECT 'LQ_EMPTY_P', ST_AsEWKT(ST_Simplify(CreateTopoGeom('tl "q"', 1, 5), 100));
SELECT 'LQ_EMPTY_L', ST_AsEWKT(ST_Simplify(CreateTopoGeom('tl "q"', 2, 1), 100));
SELECT 'LQ_EMPTY_A', ST_AsEWKT(ST_Simplify(CreateTopoGeom('tl "q"', 3, 3), 100));
SELECT 'LQ_EMPTY_C', ST_AsEWKT(ST_Simplify(CreateTopoGeom('tl "q"', 4, 4), 100));

SELECT DropTopology('tl "q"') IS NULL;

-- Multi-face XOR boundary: nested squares and adjacent faces
SELECT CreateTopology('t_xor') > 0;
SELECT count(*) > 0 FROM (
  SELECT TopoGeo_AddPolygon('t_xor', 'POLYGON((0 0,10 0,10 10,0 10,0 0))')
  UNION ALL
  SELECT TopoGeo_AddPolygon('t_xor', 'POLYGON((2 2,8 2,8 8,2 8,2 2))')
) f;
CREATE TABLE t_xor.areas(id serial);
SELECT 'XOR_LA' || AddTopoGeometryColumn('t_xor', 't_xor', 'areas', 'tg', 'polygon');
CREATE TABLE t_xor.colls(id serial);
SELECT 'XOR_LC' || AddTopoGeometryColumn('t_xor', 't_xor', 'colls', 'tg', 'collection');

WITH f AS (
  SELECT GetFaceByPoint('t_xor', 'POINT(1 1)', 0) AS outer_f,
         GetFaceByPoint('t_xor', 'POINT(5 5)', 0) AS inner_f
)
INSERT INTO t_xor.areas(tg)
SELECT CreateTopoGeom('t_xor', 3, 1, ARRAY[ARRAY[outer_f, 3], ARRAY[inner_f, 3]]) FROM f
UNION ALL
SELECT CreateTopoGeom('t_xor', 3, 1, ARRAY[ARRAY[outer_f, 3]]) FROM f;

WITH f AS (
  SELECT GetFaceByPoint('t_xor', 'POINT(1 1)', 0) AS outer_f,
         GetFaceByPoint('t_xor', 'POINT(5 5)', 0) AS inner_f
)
INSERT INTO t_xor.colls(tg)
SELECT CreateTopoGeom('t_xor', 4, 2, ARRAY[ARRAY[outer_f, 3], ARRAY[inner_f, 3]]) FROM f;

SELECT 'XOR_NESTED_3_BOTH', ST_Area(topology.ST_Simplify(tg, 0)) FROM t_xor.areas WHERE id = 1;
SELECT 'XOR_NESTED_3_OUTER', ST_Area(topology.ST_Simplify(tg, 0)) FROM t_xor.areas WHERE id = 2;
SELECT 'XOR_NESTED_4_BOTH', ST_Area(topology.ST_Simplify(tg, 0)) FROM t_xor.colls WHERE id = 1;
SELECT DropTopology('t_xor') IS NULL;

SELECT CreateTopology('t_adj') > 0;
SELECT count(*) > 0 FROM (
  SELECT TopoGeo_AddPolygon('t_adj', 'POLYGON((0 0,5 0,5 5,0 5,0 0))')
  UNION ALL
  SELECT TopoGeo_AddPolygon('t_adj', 'POLYGON((5 0,10 0,10 5,5 5,5 0))')
) f;
CREATE TABLE t_adj.areas(id serial);
SELECT 'ADJ_LA' || AddTopoGeometryColumn('t_adj', 't_adj', 'areas', 'tg', 'polygon');
WITH f AS (
  SELECT GetFaceByPoint('t_adj', 'POINT(2 2)', 0) AS f1,
         GetFaceByPoint('t_adj', 'POINT(7 2)', 0) AS f2
)
INSERT INTO t_adj.areas(tg)
SELECT CreateTopoGeom('t_adj', 3, 1, ARRAY[ARRAY[f1, 3], ARRAY[f2, 3]]) FROM f;
SELECT 'ADJ_3_BOTH', ST_Area(topology.ST_Simplify(tg, 0)) FROM t_adj.areas WHERE id = 1;
SELECT DropTopology('t_adj') IS NULL;

-- 3D topology: empty and collapsed results preserve Z dimension and SRID
SELECT CreateTopology('t3d', 4326, 0, true) > 0;
CREATE TABLE t3d.pts(id serial);
SELECT 'T3D_LP' || AddTopoGeometryColumn('t3d', 't3d', 'pts', 'tg', 'point');
CREATE TABLE t3d.lines(id serial);
SELECT 'T3D_LL' || AddTopoGeometryColumn('t3d', 't3d', 'lines', 'tg', 'line');
CREATE TABLE t3d.areas(id serial, g geometry);
SELECT 'T3D_LA' || AddTopoGeometryColumn('t3d', 't3d', 'areas', 'tg', 'polygon');
CREATE TABLE t3d.colls(id serial);
SELECT 'T3D_LC' || AddTopoGeometryColumn('t3d', 't3d', 'colls', 'tg', 'collection');

SELECT 'T3D_EMPTY_' || t,
  ST_NDims(g), ST_SRID(g), ST_IsEmpty(g), ST_AsEWKT(g)
FROM (VALUES
  (1, topology.ST_Simplify(CreateTopoGeom('t3d', 1, 1), 0)),
  (2, topology.ST_Simplify(CreateTopoGeom('t3d', 2, 2), 0)),
  (3, topology.ST_Simplify(CreateTopoGeom('t3d', 3, 3), 0)),
  (4, topology.ST_Simplify(CreateTopoGeom('t3d', 4, 4), 0))
) v(t, g)
ORDER BY t;

INSERT INTO t3d.lines(tg) VALUES (CreateTopoGeom('t3d', 2, 2));
CREATE TEMP TABLE _t3d_line_check (g geometry(MultiLineStringZ, 4326));
INSERT INTO _t3d_line_check SELECT topology.ST_Simplify(tg, 0) FROM t3d.lines;
SELECT 'T3D_LINE_INSERT', ST_AsEWKT(g) FROM _t3d_line_check;
DROP TABLE _t3d_line_check;

INSERT INTO t3d.areas(g) VALUES ('SRID=4326;POLYGON((0 0 5,10 0 5,10 10 5,0 0 5))');
UPDATE t3d.areas SET tg = toTopoGeom(g, 't3d', 3);
SELECT 'T3D_AREA_COLLAPSE',
  ST_NDims(g), ST_SRID(g), ST_IsEmpty(g), ST_AsEWKT(g)
FROM (
  SELECT topology.ST_Simplify(tg, 100) AS g FROM t3d.areas
) s;

SELECT DropTopology('t3d') IS NULL;

-- #5 & #24: Hierarchical ST_Simplify without child user-table rows, 3-level hierarchy,
-- shared children, and signed edge direction in type=2 vs type=4
SELECT CreateTopology('t_hier_s', 4326) > 0;
INSERT INTO t_hier_s.node(node_id, geom) VALUES
  (1, 'SRID=4326;POINT(0 0)'),
  (2, 'SRID=4326;POINT(5 1)'),
  (3, 'SRID=4326;POINT(10 0)'),
  (4, 'SRID=4326;POINT(20 0)'),
  (5, 'SRID=4326;POINT(30 0)'),
  (6, 'SRID=4326;POINT(40 0)');
INSERT INTO t_hier_s.edge(edge_id, start_node, end_node, next_left_edge, next_right_edge, left_face, right_face, geom) VALUES
  (1, 1, 3, -2, 1, 0, 0, 'SRID=4326;LINESTRING(0 0, 5 1, 10 0)'),
  (2, 3, 4, -2, 2, 0, 0, 'SRID=4326;LINESTRING(10 0, 15 1, 20 0)'),
  (3, 5, 6, -3, 3, 0, 0, 'SRID=4326;LINESTRING(30 0, 35 1, 40 0)');

CREATE TABLE t_hier_s.lines(id serial PRIMARY KEY);
SELECT 'HS_L1_' || AddTopoGeometryColumn('t_hier_s', 't_hier_s', 'lines', 'tg', 'LINE');
CREATE TABLE t_hier_s.colls(id serial PRIMARY KEY);
SELECT 'HS_L2_' || AddTopoGeometryColumn('t_hier_s', 't_hier_s', 'colls', 'tg', 'COLLECTION');
CREATE TABLE t_hier_s.h1_lines(id serial PRIMARY KEY);
SELECT 'HS_L3_' || AddTopoGeometryColumn('t_hier_s', 't_hier_s', 'h1_lines', 'tg', 'LINE', 1);
CREATE TABLE t_hier_s.h2_lines(id serial PRIMARY KEY);
SELECT 'HS_L4_' || AddTopoGeometryColumn('t_hier_s', 't_hier_s', 'h2_lines', 'tg', 'LINE', 3);

SELECT 'HS_SIGNED_TYPE2', ST_AsText(topology.ST_Simplify(CreateTopoGeom('t_hier_s', 2, 1, '{{-1,2}}'), 0));
SELECT 'HS_SIGNED_TYPE4', ST_AsText(topology.ST_Simplify(CreateTopoGeom('t_hier_s', 4, 2, '{{-1,2}}'), 0));
SELECT 'HS_SIGNED_DISCONN_2', ST_AsText(topology.ST_Simplify(CreateTopoGeom('t_hier_s', 2, 1, '{{-1,2},{-3,2}}'), 0));
SELECT 'HS_SIGNED_DISCONN_4', ST_AsText(topology.ST_Simplify(CreateTopoGeom('t_hier_s', 4, 2, '{{-1,2},{-3,2}}'), 0));
SELECT 'HS_SIGNED_OPP_2', ST_AsText(topology.ST_Simplify(CreateTopoGeom('t_hier_s', 2, 1, '{{1,2},{-1,2}}'), 0));
SELECT 'HS_SIGNED_OPP_4', ST_AsText(topology.ST_Simplify(CreateTopoGeom('t_hier_s', 4, 2, '{{1,2},{-1,2}}'), 0));

INSERT INTO t_hier_s.lines(tg) VALUES
  (CreateTopoGeom('t_hier_s', 2, 1, '{{-1,2}}')),
  (CreateTopoGeom('t_hier_s', 2, 1, '{{2,2}}'));

-- Parent with one inserted child (to be deleted), one uninserted child, and shared child
WITH unins AS (SELECT CreateTopoGeom('t_hier_s', 2, 1, '{{1,2}}') AS tg)
INSERT INTO t_hier_s.h1_lines(tg)
SELECT CreateTopoGeom('t_hier_s', 2, 3, ARRAY[ARRAY[id(l.tg), layer_id(l.tg)]])
FROM t_hier_s.lines l WHERE l.id = 1
UNION ALL
SELECT CreateTopoGeom('t_hier_s', 2, 3, ARRAY[ARRAY[id(u.tg), layer_id(u.tg)], ARRAY[id(l.tg), layer_id(l.tg)]])
FROM unins u, t_hier_s.lines l WHERE l.id = 2;

INSERT INTO t_hier_s.h2_lines(tg)
SELECT CreateTopoGeom('t_hier_s', 2, 4, TopoElementArray_agg(ARRAY[id(tg), layer_id(tg)]))
FROM t_hier_s.h1_lines;

CREATE TEMP TABLE _hs_h1_before AS
SELECT id, topology.ST_Simplify(tg, 2) AS g
FROM t_hier_s.h1_lines;

CREATE TEMP TABLE _hs_h2_before AS
SELECT id, topology.ST_Simplify(tg, 2) AS g
FROM t_hier_s.h2_lines;

SELECT 'HS_BEFORE_DEL_' || b.id,
  ST_SRID(b.g) = 4326,
  ST_GeometryType(b.g) = 'ST_MultiLineString',
  ST_Equals(b.g, e.expected)
FROM _hs_h1_before b
JOIN (VALUES
  (1, 'SRID=4326;MULTILINESTRING((0 0,10 0))'::geometry),
  (2, 'SRID=4326;MULTILINESTRING((0 0,10 0,20 0))'::geometry)
) AS e(id, expected) USING (id)
ORDER BY b.id;

SELECT 'HS_LVL3_BEFORE',
  ST_SRID(g) = 4326,
  ST_GeometryType(g) = 'ST_MultiLineString',
  ST_Equals(g, 'SRID=4326;MULTILINESTRING((0 0,10 0,20 0))'::geometry)
FROM _hs_h2_before;

DELETE FROM t_hier_s.lines;

SELECT 'HS_AFTER_DEL_' || a.id,
  ST_SRID(a.g) = 4326,
  ST_GeometryType(a.g) = 'ST_MultiLineString',
  ST_Equals(a.g, e.expected),
  ST_Equals(b.g, a.g)
FROM (SELECT id, topology.ST_Simplify(tg, 2) AS g FROM t_hier_s.h1_lines) a
JOIN _hs_h1_before b USING (id)
JOIN (VALUES
  (1, 'SRID=4326;MULTILINESTRING((0 0,10 0))'::geometry),
  (2, 'SRID=4326;MULTILINESTRING((0 0,10 0,20 0))'::geometry)
) AS e(id, expected) USING (id)
ORDER BY a.id;

SELECT 'HS_LVL3_AFTER',
  ST_SRID(a.g) = 4326,
  ST_GeometryType(a.g) = 'ST_MultiLineString',
  ST_Equals(a.g, 'SRID=4326;MULTILINESTRING((0 0,10 0,20 0))'::geometry),
  ST_Equals(b.g, a.g)
FROM (SELECT id, topology.ST_Simplify(tg, 2) AS g FROM t_hier_s.h2_lines) a
JOIN _hs_h2_before b USING (id);

DROP TABLE _hs_h1_before, _hs_h2_before;

SELECT DropTopology('t_hier_s') IS NULL;

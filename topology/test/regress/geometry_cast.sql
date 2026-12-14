\set VERBOSITY terse
set client_min_messages to WARNING;

select NULL FROM createtopology('tt', 4326);

-- layer 1 is PUNTUAL
CREATE TABLE tt.f_point(lbl text primary key);
SELECT NULL FROM AddTopoGeometryColumn('tt', 'tt', 'f_point', 'g', 'POINT');

-- layer 2 is LINEAL
CREATE TABLE tt.f_line(lbl text primary key );
SELECT NULL FROM AddTopoGeometryColumn('tt', 'tt', 'f_line', 'g', 'LINE');

-- layer 3 is AREAL
CREATE TABLE tt.f_area(lbl text primary key);
SELECT NULL FROM AddTopoGeometryColumn('tt', 'tt', 'f_area', 'g', 'POLYGON');

-- layer 4 is MIXED
CREATE TABLE tt.f_coll(lbl text primary key);
SELECT NULL FROM AddTopoGeometryColumn('tt', 'tt', 'f_coll', 'g', 'COLLECTION');

-- layer 5 is HIERARCHICAL PUNTUAL
CREATE TABLE tt.f_hier_point(lbl text primary key);
SELECT NULL FROM AddTopoGeometryColumn('tt', 'tt', 'f_hier_point', 'g', 'POINT', 1);

-- layer 6 is HIERARCHICAL LINEAL
CREATE TABLE tt.f_hier_line(lbl text primary key);
SELECT NULL FROM AddTopoGeometryColumn('tt', 'tt', 'f_hier_line', 'g', 'LINE', 2);

-- layer 7 is HIERARCHICAL AREAL
CREATE TABLE tt.f_hier_area(lbl text primary key);
SELECT NULL FROM AddTopoGeometryColumn('tt', 'tt', 'f_hier_area', 'g', 'POLYGON', 3);

-- layer 8 is HIERARCHICAL MIXED
CREATE TABLE tt.f_hier_coll(lbl text primary key);
SELECT NULL FROM AddTopoGeometryColumn('tt', 'tt', 'f_hier_coll', 'g', 'COLLECTION', 4);


-- Cast empties
SELECT 'empty', 'puntal', ST_AsEWKT(CreateTopoGeom('tt', 1, 1)::geometry);
SELECT 'empty', 'lineal', ST_AsEWKT(CreateTopoGeom('tt', 2, 2)::geometry);
SELECT 'empty', 'areal', ST_AsEWKT(CreateTopoGeom('tt', 3, 3)::geometry);
SELECT 'empty', 'mixed', ST_AsEWKT(CreateTopoGeom('tt', 4, 4)::geometry);

SELECT 'empty', 'hier', 'puntal', ST_AsEWKT(CreateTopoGeom('tt', 1, 5)::geometry);
SELECT 'empty', 'hier', 'lineal', ST_AsEWKT(CreateTopoGeom('tt', 2, 6)::geometry);
SELECT 'empty', 'hier', 'areal', ST_AsEWKT(CreateTopoGeom('tt', 3, 7)::geometry);
SELECT 'empty', 'hier', 'mixed', ST_AsEWKT(CreateTopoGeom('tt', 4, 8)::geometry);

-- Cast directed lineal
-- See https://trac.osgeo.org/postgis/ticket/4881

-- Insert 3 horizontal edge going in mixed directions
-- Odd ids: left-to-right
-- Even ids: right-to-left
INSERT INTO tt.node(node_id, containing_face, geom) VALUES
( 1, NULL, 'SRID=4326;POINT(1 0)' ),
( 2, NULL, 'SRID=4326;POINT(2 0)' ),
( 3, NULL, 'SRID=4326;POINT(3 0)' ),
( 4, NULL, 'SRID=4326;POINT(4 0)' )
;
SELECT NULL FROM setval('tt.node_node_id_seq', 3);
INSERT INTO tt.edge(
  edge_id, start_node, end_node,
  next_left_edge, next_right_edge,
  left_face, right_face,
  geom
)
VALUES (
  1, 1, 2,
  -2, 1,
  0, 0,
  'SRID=4326;LINESTRING(0 0, 1 0)'
),(
  2, 3, 2,
  -1, 2,
  0, 0,
  'SRID=4326;LINESTRING(2 0, 1 0)'
),(
  3, 3, 4,
  -3, 2,
  0, 0,
  'SRID=4326;LINESTRING(2 0, 3 0)'
)
;
SELECT NULL FROM setval('tt.edge_data_edge_id_seq', 2);

-- Insert two lines using the horizontal edge
-- in opposite directions
INSERT INTO tt.f_line(lbl, g) VALUES (
  'dir.2r', CreateTopoGeom('tt', 2, 2, '{{1,2},{-2,2},{3,2}}')
), (
  'dir.2l', CreateTopoGeom('tt', 2, 2, '{{-1,2},{-3,2},{2,2}}')
), (
  'dir.multi.2r', CreateTopoGeom('tt', 2, 2, '{{1,2},{3,2}}')
), (
  'dir.multi.2l', CreateTopoGeom('tt', 2, 2, '{{-1,2},{-3,2}}')
), (
  'dir.multi.converge', CreateTopoGeom('tt', 2, 2, '{{1,2},{-3,2}}')
), (
  'dir.multi.diverge', CreateTopoGeom('tt', 2, 2, '{{-1,2},{3,2}}')
);

-- Check out lines are rendered with direction
-- based on their signed element_id
SELECT
  '#4881',
  'E',
  e.edge_id,
  ST_AsText(e.geom)
FROM tt.edge e
ORDER BY e.edge_id;

SELECT
  '#4881',
  l.lbl,
  ST_AsEWKT(ST_CollectionHomogenize(l.g::geometry)),
  array_agg(r.element_id ORDER BY abs(r.element_id))
FROM tt.f_line l, tt.relation r
WHERE lbl like 'dir.%'
AND r.topogeo_id = id(l.g)
GROUP BY 1,2,3
ORDER BY lbl;

-- #24: Mixed collection (type = 4) honors signed edge directions identically to type = 2
SELECT
  'signed_coll_single',
  ST_AsText(CreateTopoGeom('tt', 2, 2, '{{-1,2}}')::geometry),
  ST_AsText(CreateTopoGeom('tt', 4, 4, '{{-1,2}}')::geometry);

SELECT
  'signed_coll_disconn',
  ST_AsText(CreateTopoGeom('tt', 2, 2, '{{-1,2},{-3,2}}')::geometry),
  ST_AsText(CreateTopoGeom('tt', 4, 4, '{{-1,2},{-3,2}}')::geometry);

SELECT
  'signed_coll_mixed',
  ST_AsText(CreateTopoGeom('tt', 4, 4, '{{1,1},{-1,2}}')::geometry);

SELECT
  'signed_coll_opposite',
  ST_AsText(CreateTopoGeom('tt', 2, 2, '{{1,2},{-1,2}}')::geometry),
  ST_AsText(CreateTopoGeom('tt', 4, 4, '{{1,2},{-1,2}}')::geometry);

-- #5: Hierarchical Geometry(TopoGeometry) expands via relation + layer
-- without requiring rows in child user feature tables
CREATE TABLE tt.f_hier2_line(lbl text primary key);
SELECT NULL FROM AddTopoGeometryColumn('tt', 'tt', 'f_hier2_line', 'g', 'LINE', 6);

CREATE TABLE tt.f_hier2_coll(lbl text primary key);
SELECT NULL FROM AddTopoGeometryColumn('tt', 'tt', 'f_hier2_coll', 'g', 'COLLECTION', 8);

-- Children never inserted in user feature tables
WITH
  c_pt AS (SELECT CreateTopoGeom('tt', 1, 1, '{{1,1}}') AS tg)
INSERT INTO tt.f_hier_point(lbl, g)
SELECT 'uninserted_pt', CreateTopoGeom('tt', 1, 5, ARRAY[ARRAY[id(tg), layer_id(tg)]]) FROM c_pt;

WITH c_ln AS (SELECT CreateTopoGeom('tt', 2, 2, '{{-1,2}}') AS tg)
INSERT INTO tt.f_hier_line(lbl, g)
SELECT 'uninserted_ln', CreateTopoGeom('tt', 2, 6, ARRAY[ARRAY[id(tg), layer_id(tg)]]) FROM c_ln;

WITH c_mix AS (SELECT CreateTopoGeom('tt', 4, 4, '{{4,1},{-1,2}}') AS tg)
INSERT INTO tt.f_hier_coll(lbl, g)
SELECT 'uninserted_mix', CreateTopoGeom('tt', 4, 8, ARRAY[ARRAY[id(tg), layer_id(tg)]]) FROM c_mix;

SELECT 'hier_uninserted_pt', ST_AsEWKT(g::geometry) FROM tt.f_hier_point WHERE lbl = 'uninserted_pt';
SELECT 'hier_uninserted_ln', ST_AsEWKT(g::geometry) FROM tt.f_hier_line WHERE lbl = 'uninserted_ln';
SELECT 'hier_uninserted_mix', ST_AsEWKT(ST_Normalize(g::geometry)) FROM tt.f_hier_coll WHERE lbl = 'uninserted_mix';

-- Children deleted from user feature tables while relation remains intact
INSERT INTO tt.f_point(lbl, g) VALUES ('del_pt', CreateTopoGeom('tt', 1, 1, '{{2,1}}'));
INSERT INTO tt.f_line(lbl, g) VALUES ('del_ln', CreateTopoGeom('tt', 2, 2, '{{-3,2}}'));
INSERT INTO tt.f_coll(lbl, g) VALUES ('del_mix', CreateTopoGeom('tt', 4, 4, '{{4,1},{-3,2}}'));

INSERT INTO tt.f_hier_point(lbl, g)
SELECT 'del_child_pt', CreateTopoGeom('tt', 1, 5, ARRAY[ARRAY[id(g), layer_id(g)]]) FROM tt.f_point WHERE lbl = 'del_pt';
INSERT INTO tt.f_hier_line(lbl, g)
SELECT 'del_child_ln', CreateTopoGeom('tt', 2, 6, ARRAY[ARRAY[id(g), layer_id(g)]]) FROM tt.f_line WHERE lbl = 'del_ln';
INSERT INTO tt.f_hier_coll(lbl, g)
SELECT 'del_child_mix', CreateTopoGeom('tt', 4, 8, ARRAY[ARRAY[id(g), layer_id(g)]]) FROM tt.f_coll WHERE lbl = 'del_mix';

-- Shared children across two level-1 parents and 3-level hierarchy
INSERT INTO tt.f_hier_line(lbl, g)
SELECT 'shared_ln_a', CreateTopoGeom('tt', 2, 6, ARRAY[ARRAY[id(g), layer_id(g)]])
FROM tt.f_line WHERE lbl = 'del_ln';

INSERT INTO tt.f_hier_line(lbl, g)
SELECT 'shared_ln_b', CreateTopoGeom('tt', 2, 6, ARRAY[ARRAY[id(g), layer_id(g)]])
FROM tt.f_line WHERE lbl = 'del_ln';

INSERT INTO tt.f_hier2_line(lbl, g)
SELECT 'lvl3_shared_ln', CreateTopoGeom('tt', 2, 9, TopoElementArray_agg(ARRAY[id(g), layer_id(g)]))
FROM tt.f_hier_line WHERE lbl IN ('shared_ln_a', 'shared_ln_b');

INSERT INTO tt.f_hier2_line(lbl, g)
SELECT 'lvl3_ln', CreateTopoGeom('tt', 2, 9, TopoElementArray_agg(ARRAY[id(g), layer_id(g)]))
FROM tt.f_hier_line WHERE lbl IN ('uninserted_ln', 'del_child_ln');

INSERT INTO tt.f_hier2_coll(lbl, g)
SELECT 'lvl3_coll', CreateTopoGeom('tt', 4, 10, TopoElementArray_agg(ARRAY[id(g), layer_id(g)]))
FROM tt.f_hier_coll WHERE lbl IN ('uninserted_mix', 'del_child_mix');

DELETE FROM tt.f_point WHERE lbl = 'del_pt';
DELETE FROM tt.f_line WHERE lbl = 'del_ln';
DELETE FROM tt.f_coll WHERE lbl = 'del_mix';

SELECT 'hier_deleted_pt', ST_AsEWKT(g::geometry) FROM tt.f_hier_point WHERE lbl = 'del_child_pt';
SELECT 'hier_deleted_ln', ST_AsEWKT(g::geometry) FROM tt.f_hier_line WHERE lbl = 'del_child_ln';
SELECT 'hier_deleted_mix', ST_AsEWKT(ST_Normalize(g::geometry)) FROM tt.f_hier_coll WHERE lbl = 'del_child_mix';
SELECT 'hier_shared_ln', ST_AsEWKT(g::geometry) FROM tt.f_hier2_line WHERE lbl = 'lvl3_shared_ln';
SELECT 'hier_lvl3_ln', ST_AsEWKT(ST_Normalize(g::geometry)) FROM tt.f_hier2_line WHERE lbl = 'lvl3_ln';
SELECT 'hier_lvl3_coll', ST_AsEWKT(ST_Normalize(g::geometry)) FROM tt.f_hier2_coll WHERE lbl = 'lvl3_coll';

-- Materialized views run with a restricted search path on PostgreSQL 17+.
CREATE MATERIALIZED VIEW tt.mv_cast AS
SELECT lbl, g::geometry AS geom FROM tt.f_hier_line WHERE lbl = 'uninserted_ln';
CREATE INDEX ON tt.mv_cast USING gist (geom);
SELECT 'mv_cast', lbl, ST_AsEWKT(geom) FROM tt.mv_cast;

UPDATE tt.edge SET geom = 'SRID=4326;LINESTRING(0 0,0.5 1,1 0)'
WHERE edge_id = 1;
-- The source line now passes through the new vertex. The indexed copy
-- should still miss it until REFRESH updates the geometry and its box.
SELECT 'mv_before_refresh',
       ST_Intersects(f.g::geometry, 'SRID=4326;POINT(0.5 1)'::geometry),
       ST_Intersects(m.geom, 'SRID=4326;POINT(0.5 1)'::geometry)
FROM tt.f_hier_line f JOIN tt.mv_cast m USING (lbl);
REFRESH MATERIALIZED VIEW tt.mv_cast;
SELECT 'mv_after_refresh', count(*) FROM tt.mv_cast
WHERE ST_Intersects(geom, 'SRID=4326;POINT(0.5 1)'::geometry);
SELECT 'mv_refresh', lbl, ST_AsEWKT(geom) FROM tt.mv_cast;
DROP MATERIALIZED VIEW tt.mv_cast;

-- Two adjacent faces and one island form two shells. An edge common to
-- the first two faces must disappear before extracting the exterior rings.
SELECT NULL FROM CreateTopology('shells', 4326);
CREATE TABLE shells.areas (id integer);
SELECT NULL FROM AddTopoGeometryColumn('shells', 'shells', 'areas', 'tg', 'POLYGON');
SELECT NULL FROM TopoGeo_AddPolygon('shells', ST_MakeEnvelope(0, 0, 1, 1, 4326));
SELECT NULL FROM TopoGeo_AddPolygon('shells', ST_MakeEnvelope(1, 0, 2, 1, 4326));
SELECT NULL FROM TopoGeo_AddPolygon('shells', ST_MakeEnvelope(3, 0, 4, 1, 4326));
INSERT INTO shells.areas
SELECT 1, CreateTopoGeom('shells', 3, 1, array_agg(ARRAY[face_id,3])::TopoElementArray)
FROM shells.face WHERE face_id > 0;
SELECT 'shells', GeometryType(rings), ST_NumGeometries(rings), ST_SRID(rings),
       ST_Equals(rings, ST_GeomFromText(
         'MULTILINESTRING((0 0,2 0,2 1,0 1,0 0),(3 0,4 0,4 1,3 1,3 0))', 4326))
FROM shells.areas CROSS JOIN LATERAL (SELECT ST_ExteriorRing(tg) AS rings) AS a;
SELECT NULL FROM DropTopology('shells');

-- Cleanup
SELECT NULL FROM DropTopology('tt');

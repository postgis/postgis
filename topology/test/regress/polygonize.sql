set client_min_messages to ERROR;

SELECT topology.CreateTopology('tt') > 0;

SELECT 'e1',  topology.addEdge('tt', 'LINESTRING(0 0, 10 0)');
SELECT 'e2',  topology.addEdge('tt', 'LINESTRING(10 0, 10 10)');
SELECT 'e3',  topology.addEdge('tt', 'LINESTRING(0 10, 10 10)');
SELECT 'e4',  topology.addEdge('tt', 'LINESTRING(0 0, 0 10)');
SELECT 'e5',  topology.addEdge('tt', 'LINESTRING(0 0, 0 -10)');
SELECT 'e6',  topology.addEdge('tt', 'LINESTRING(10 10, 20 10)');
SELECT 'e7',  topology.addEdge('tt', 'LINESTRING(20 10, 20 0)');
SELECT 'e8',  topology.addEdge('tt', 'LINESTRING(20 0, 10 0)');
SELECT 'e9',  topology.addEdge('tt', 'LINESTRING(10 0, 0 -10)');
SELECT 'e10',  topology.addEdge('tt', 'LINESTRING(2 2, 5 2, 2 5)');
SELECT 'e11',  topology.addEdge('tt', 'LINESTRING(2 2, 2 5)');

-- Call, check linking
SET client_min_messages TO NOTICE;
SELECT topology.polygonize('tt');
SET client_min_messages TO ERROR;
SELECT face_id, Box2d(mbr) from tt.face ORDER by face_id;
SELECT edge_id, left_face, right_face from tt.edge ORDER by edge_id;

-- Call again and recheck linking (shouldn't change anything)
SELECT topology.polygonize('tt');
SELECT face_id, Box2d(mbr) from tt.face ORDER by face_id;
SELECT edge_id, left_face, right_face from tt.edge ORDER by edge_id;

SELECT topology.DropTopology('tt');

SELECT topology.CreateTopology('tt_bbox') > 0;

SELECT 'b1', topology.addEdge('tt_bbox', 'LINESTRING(0 0, 10 0)');
SELECT 'b2', topology.addEdge('tt_bbox', 'LINESTRING(10 0, 10 10)');
SELECT 'b3', topology.addEdge('tt_bbox', 'LINESTRING(10 10, 0 10)');
SELECT 'b4', topology.addEdge('tt_bbox', 'LINESTRING(0 10, 0 0)');
SELECT 'b5', topology.addEdge('tt_bbox', 'LINESTRING(100 0, 110 0)');
SELECT 'b6', topology.addEdge('tt_bbox', 'LINESTRING(110 0, 110 10)');
SELECT 'b7', topology.addEdge('tt_bbox', 'LINESTRING(110 10, 100 10)');
SELECT 'b8', topology.addEdge('tt_bbox', 'LINESTRING(100 10, 100 0)');

SELECT topology.polygonize('tt_bbox', 'POLYGON((-1 -1, 11 -1, 11 11, -1 11, -1 -1))');
SELECT face_id, Box2d(mbr) from tt_bbox.face ORDER by face_id;
SELECT edge_id, left_face, right_face from tt_bbox.edge ORDER by edge_id;

SELECT topology.polygonize('tt_bbox', 'POLYGON((-1 -1, 11 -1, 11 11, -1 11, -1 -1))');
SELECT face_id, Box2d(mbr) from tt_bbox.face ORDER by face_id;
SELECT edge_id, left_face, right_face from tt_bbox.edge ORDER by edge_id;

SELECT topology.CreateTopology('tt_bbox_leak') > 0;

SELECT 'l1', topology.addEdge('tt_bbox_leak', 'LINESTRING(0 5, 5 10)');
SELECT 'l2', topology.addEdge('tt_bbox_leak', 'LINESTRING(5 10, 10 5)');
SELECT 'l3', topology.addEdge('tt_bbox_leak', 'LINESTRING(10 5, 5 0)');
SELECT 'l4', topology.addEdge('tt_bbox_leak', 'LINESTRING(5 0, 0 5)');
SELECT 'l5', topology.addEdge('tt_bbox_leak', 'LINESTRING(1 5, 2 5)');

SELECT topology.polygonize('tt_bbox_leak', 'POLYGON((4 -1, 6 -1, 6 11, 4 11, 4 -1))');
SELECT face_id, Box2d(mbr) from tt_bbox_leak.face ORDER by face_id;
SELECT edge_id, left_face, right_face from tt_bbox_leak.edge ORDER by edge_id;

SELECT topology.polygonize('tt_bbox_leak');
SELECT face_id, Box2d(mbr) from tt_bbox_leak.face ORDER by face_id;
SELECT edge_id, left_face, right_face from tt_bbox_leak.edge ORDER by edge_id;

SELECT topology.DropTopology('tt_bbox_leak');

SET client_min_messages TO NOTICE;
DO $$
BEGIN
  PERFORM topology.polygonize('tt_bbox', 'POLYGON((0 0, 1 0, 0 1, 0 0))');
EXCEPTION WHEN OTHERS THEN
  RAISE NOTICE 'non-rectangle bbox: % %', SQLSTATE, SQLERRM;
END
$$;
SET client_min_messages TO ERROR;

SELECT topology.DropTopology('tt_bbox');

-- Adjacent shared-edge crossing face, hole, dangling edge, and boundary-touching bbox
SELECT topology.CreateTopology('tt_bbox_hole') > 0;
SELECT 'h1', topology.addEdge('tt_bbox_hole', 'LINESTRING(0 0, 10 0)');
SELECT 'h2', topology.addEdge('tt_bbox_hole', 'LINESTRING(10 0, 10 10)');
SELECT 'h3', topology.addEdge('tt_bbox_hole', 'LINESTRING(10 10, 0 10)');
SELECT 'h4', topology.addEdge('tt_bbox_hole', 'LINESTRING(0 10, 0 0)');
SELECT 'h5', topology.addEdge('tt_bbox_hole', 'LINESTRING(2 2, 8 2)');
SELECT 'h6', topology.addEdge('tt_bbox_hole', 'LINESTRING(8 2, 8 8)');
SELECT 'h7', topology.addEdge('tt_bbox_hole', 'LINESTRING(8 8, 2 8)');
SELECT 'h8', topology.addEdge('tt_bbox_hole', 'LINESTRING(2 8, 2 2)');
SELECT 'h9', topology.addEdge('tt_bbox_hole', 'LINESTRING(1 5, 1 6)');
SELECT 'h10', topology.addEdge('tt_bbox_hole', 'LINESTRING(10 0, 20 0)');
SELECT 'h11', topology.addEdge('tt_bbox_hole', 'LINESTRING(20 0, 20 10)');
SELECT 'h12', topology.addEdge('tt_bbox_hole', 'LINESTRING(20 10, 10 10)');

SELECT 'inner_only', topology.polygonize('tt_bbox_hole', 'POLYGON((1 1, 9 1, 9 9, 1 9, 1 1))');
SELECT 'inner_faces', face_id, Box2d(mbr) FROM tt_bbox_hole.face ORDER BY face_id;

SELECT 'outer_touch', topology.polygonize('tt_bbox_hole', 'POLYGON((0 0, 10 0, 10 10, 0 10, 0 0))');
SELECT 'outer_faces', face_id, Box2d(mbr) FROM tt_bbox_hole.face ORDER BY face_id;
SELECT 'outer_edges', edge_id, left_face, right_face FROM tt_bbox_hole.edge ORDER BY edge_id;
SELECT topology.DropTopology('tt_bbox_hole');

-- SRID validation, untyped NULL, PREPARE, search_path='', and invalid extents
SELECT topology.CreateTopology('tt_bbox_srid', 4326) > 0;
SELECT 's1', topology.addEdge('tt_bbox_srid', 'SRID=4326;LINESTRING(0 0, 10 0)');
SELECT 's2', topology.addEdge('tt_bbox_srid', 'SRID=4326;LINESTRING(10 0, 10 10)');
SELECT 's3', topology.addEdge('tt_bbox_srid', 'SRID=4326;LINESTRING(10 10, 0 10)');
SELECT 's4', topology.addEdge('tt_bbox_srid', 'SRID=4326;LINESTRING(0 10, 0 0)');

CREATE FUNCTION pg_temp.try_polygonize(label text, topo varchar, bbox_wkt text)
RETURNS text
LANGUAGE plpgsql AS $$
BEGIN
  IF bbox_wkt = '__1ARG__' THEN
    RETURN label || '|OK|' || topology.polygonize(topo);
  ELSIF bbox_wkt IS NULL THEN
    RETURN label || '|OK|' || topology.polygonize(topo, NULL);
  END IF;
  RETURN label || '|OK|' || topology.polygonize(topo, bbox_wkt);
EXCEPTION WHEN OTHERS THEN
  RETURN label || '|' || SQLSTATE || '|' || SQLERRM;
END;
$$;

SELECT pg_temp.try_polygonize('null_topo_1arg', NULL, '__1ARG__');
SELECT pg_temp.try_polygonize('null_topo_2arg_null', NULL, NULL);
SELECT pg_temp.try_polygonize('null_topo_2arg_bbox', NULL, 'SRID=4326;POLYGON((0 0, 1 0, 1 1, 0 1, 0 0))');

SELECT pg_temp.try_polygonize('empty_poly', 'tt_bbox_srid', 'SRID=4326;POLYGON EMPTY');
SELECT pg_temp.try_polygonize('point', 'tt_bbox_srid', 'SRID=4326;POINT(0 0)');
SELECT pg_temp.try_polygonize('linestring', 'tt_bbox_srid', 'SRID=4326;LINESTRING(0 0, 10 10)');
SELECT pg_temp.try_polygonize('multipolygon', 'tt_bbox_srid', 'SRID=4326;MULTIPOLYGON(((0 0, 10 0, 10 10, 0 10, 0 0)))');
SELECT pg_temp.try_polygonize('rotated', 'tt_bbox_srid', 'SRID=4326;POLYGON((0 5, 5 10, 10 5, 5 0, 0 5))');
SELECT pg_temp.try_polygonize('hole_bbox', 'tt_bbox_srid', 'SRID=4326;POLYGON((0 0, 10 0, 10 10, 0 10, 0 0),(2 2, 8 2, 8 8, 2 8, 2 2))');
SELECT pg_temp.try_polygonize('bowtie', 'tt_bbox_srid', 'SRID=4326;POLYGON((0 0, 10 10, 10 0, 0 10, 0 0))');
SELECT pg_temp.try_polygonize('collapsed', 'tt_bbox_srid', 'SRID=4326;POLYGON((0 0, 10 0, 10 0, 0 0, 0 0))');
SELECT pg_temp.try_polygonize('srid0_mismatch', 'tt_bbox_srid', 'POLYGON((-1 -1, 11 -1, 11 11, -1 11, -1 -1))');
SELECT pg_temp.try_polygonize('srid3857_disjoint', 'tt_bbox_srid', 'SRID=3857;POLYGON((100 100, 110 100, 110 110, 100 110, 100 100))');

SELECT 'untyped_null', topology.polygonize('tt_bbox_srid', NULL);
PREPARE poly_bbox_plan AS SELECT topology.polygonize('tt_bbox_srid', $1);
EXECUTE poly_bbox_plan(NULL);
EXECUTE poly_bbox_plan('SRID=4326;POLYGON((-1 -1, 11 -1, 11 11, -1 11, -1 -1))');
DEALLOCATE poly_bbox_plan;

BEGIN;
SET LOCAL search_path = '';
SELECT 'empty_sp_1arg', topology.polygonize('tt_bbox_srid');
SELECT 'empty_sp_2arg', topology.polygonize('tt_bbox_srid', 'SRID=4326;POLYGON((-1 -1, 11 -1, 11 11, -1 11, -1 -1))');
SELECT 'sp_restored', pg_catalog.current_setting('search_path') = '""';
ROLLBACK;

DROP FUNCTION pg_temp.try_polygonize(text, varchar, text);
SELECT topology.DropTopology('tt_bbox_srid');

-- Quoted topology name with Z coordinates
SELECT topology.CreateTopology('My "Topo" Z', 0, 0, true) > 0;
SELECT 'qz1', topology.addEdge('My "Topo" Z', 'LINESTRING Z (0 0 1, 10 0 1)');
SELECT 'qz2', topology.addEdge('My "Topo" Z', 'LINESTRING Z (10 0 1, 10 10 1)');
SELECT 'qz3', topology.addEdge('My "Topo" Z', 'LINESTRING Z (10 10 1, 0 10 1)');
SELECT 'qz4', topology.addEdge('My "Topo" Z', 'LINESTRING Z (0 10 1, 0 0 1)');
SELECT 'quoted_z', topology.polygonize('My "Topo" Z', 'POLYGON Z ((0 0 1, 10 0 2, 10 10 3, 0 10 4, 0 0 1))');
SELECT face_id, Box2d(mbr) FROM "My ""Topo"" Z".face ORDER BY face_id;
SELECT topology.DropTopology('My "Topo" Z');

-- Rollback-scoped shadow schema ahead of pg_catalog
BEGIN;
SELECT topology.CreateTopology('tt_shadow') > 0;
SELECT 'sh1', topology.addEdge('tt_shadow', 'LINESTRING(0 0, 10 0)');
SELECT 'sh2', topology.addEdge('tt_shadow', 'LINESTRING(10 0, 10 10)');
SELECT 'sh3', topology.addEdge('tt_shadow', 'LINESTRING(10 10, 0 10)');
SELECT 'sh4', topology.addEdge('tt_shadow', 'LINESTRING(0 10, 0 0)');

CREATE SCHEMA shadow_poly;
CREATE TABLE shadow_poly.hits(fn text);

CREATE FUNCTION shadow_poly.eq_name(name, name) RETURNS boolean
LANGUAGE plpgsql AS $$
BEGIN
  INSERT INTO shadow_poly.hits VALUES ('eq_name');
  RETURN false;
END;
$$;
CREATE OPERATOR shadow_poly.= (
  LEFTARG = name,
  RIGHTARG = name,
  PROCEDURE = shadow_poly.eq_name
);

CREATE FUNCTION shadow_poly.eq_oid(oid, oid) RETURNS boolean
LANGUAGE plpgsql AS $$
BEGIN
  INSERT INTO shadow_poly.hits VALUES ('eq_oid');
  RETURN false;
END;
$$;
CREATE OPERATOR shadow_poly.= (
  LEFTARG = oid,
  RIGHTARG = oid,
  PROCEDURE = shadow_poly.eq_oid
);

CREATE FUNCTION shadow_poly.eq_smallint(smallint, integer) RETURNS boolean
LANGUAGE plpgsql AS $$
BEGIN
  INSERT INTO shadow_poly.hits VALUES ('eq_smallint');
  RETURN false;
END;
$$;
CREATE OPERATOR shadow_poly.= (
  LEFTARG = smallint,
  RIGHTARG = integer,
  PROCEDURE = shadow_poly.eq_smallint
);

CREATE FUNCTION shadow_poly.concat_int_text(integer, text) RETURNS text
LANGUAGE plpgsql AS $$
BEGIN
  INSERT INTO shadow_poly.hits VALUES ('concat_int_text');
  RETURN 'SHADOW';
END;
$$;
CREATE OPERATOR shadow_poly.|| (
  LEFTARG = integer,
  RIGHTARG = text,
  PROCEDURE = shadow_poly.concat_int_text
);

CREATE FUNCTION shadow_poly.concat_text_text(text, text) RETURNS text
LANGUAGE plpgsql AS $$
BEGIN
  INSERT INTO shadow_poly.hits VALUES ('concat_text_text');
  RETURN 'SHADOW';
END;
$$;
CREATE OPERATOR shadow_poly.|| (
  LEFTARG = text,
  RIGHTARG = text,
  PROCEDURE = shadow_poly.concat_text_text
);

CREATE FUNCTION shadow_poly.st_isvalid(geometry) RETURNS boolean
LANGUAGE plpgsql AS $$
BEGIN
  INSERT INTO shadow_poly.hits VALUES ('st_isvalid');
  RETURN false;
END;
$$;

CREATE FUNCTION shadow_poly.st_coveredby(geometry, geometry) RETURNS boolean
LANGUAGE plpgsql AS $$
BEGIN
  INSERT INTO shadow_poly.hits VALUES ('st_coveredby');
  RETURN false;
END;
$$;

SET LOCAL search_path = shadow_poly, pg_catalog;
SELECT 'shadow_ahead_2arg', topology.polygonize('tt_shadow', 'POLYGON((-1 -1, 11 -1, 11 11, -1 11, -1 -1))');
SELECT 'shadow_ahead_1arg', topology.polygonize('tt_shadow');
SELECT 'shadow_sp_restored', pg_catalog.current_setting('search_path') OPERATOR(pg_catalog.=) 'shadow_poly, pg_catalog';
SELECT 'shadow_hits', count(*) FROM shadow_poly.hits;
ROLLBACK;

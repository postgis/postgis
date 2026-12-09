set client_min_messages to WARNING;

\i :top_builddir/topology/test/load_topology.sql
\i ../load_features.sql

SELECT 'street R1 signs', (tg).layer_id, (tg).id, (tg).type
FROM topology.GetRelatedTopoGeom('city_data', 3, 1, 2) AS tg
ORDER BY (tg).id;

SELECT 'street R2 signs', (tg).layer_id, (tg).id, (tg).type
FROM topology.GetRelatedTopoGeom('city_data', 3, 2, 2) AS tg
ORDER BY (tg).id;

SELECT 'street R4 signs count', count(*)
FROM topology.GetRelatedTopoGeom('city_data', 3, 4, 2) AS tg;

SELECT 'sign S1 streets', (tg).layer_id, (tg).id, (tg).type
FROM topology.GetRelatedTopoGeom(
  (SELECT feature FROM features.traffic_signs WHERE feature_name = 'S1'),
  3
) AS tg
ORDER BY (tg).id;

SELECT 'parcel P1 streets', (tg).layer_id, (tg).id, (tg).type
FROM topology.GetRelatedTopoGeom(
  (SELECT feature FROM features.land_parcels WHERE feature_name = 'P1'),
  3
) AS tg
ORDER BY (tg).id;

SELECT 'parcel P5 streets count', count(*)
FROM topology.GetRelatedTopoGeom(
  (SELECT feature FROM features.land_parcels WHERE feature_name = 'P5'),
  3
) AS tg;

SELECT 'street R3 parcels count', count(*)
FROM topology.GetRelatedTopoGeom('city_data', 3, 3, 1) AS tg;

-- Same-layer relation (includes source itself and node-sharing neighbors)
SELECT 'parcel P5 parcels', lp.feature_name
FROM topology.GetRelatedTopoGeom(
  (SELECT feature FROM features.land_parcels WHERE feature_name = 'P5'),
  1
) AS tg
JOIN features.land_parcels lp ON id(lp.feature) = (tg).id
ORDER BY lp.feature_name;

-- NULL, empty, missing, and error inputs
SELECT 'null 4-arg', count(*)
FROM topology.GetRelatedTopoGeom(NULL::varchar, 3, 1, 2);

SELECT 'null 2-arg', count(*)
FROM topology.GetRelatedTopoGeom(NULL::topology.TopoGeometry, 2);

SELECT 'null target 2-arg', count(*)
FROM topology.GetRelatedTopoGeom(
  (SELECT feature FROM features.traffic_signs WHERE feature_name = 'S1'),
  NULL::integer
);

SELECT 'empty tg', count(*)
FROM topology.GetRelatedTopoGeom(
  topology.CreateTopoGeom('city_data', 1, 2),
  3
);

SELECT 'missing tg_id', count(*)
FROM topology.GetRelatedTopoGeom('city_data', 3, 999999, 2);

SELECT * FROM topology.GetRelatedTopoGeom('no_such_topo', 1, 1, 2);
SELECT * FROM topology.GetRelatedTopoGeom('city_data', 999, 1, 2);
SELECT * FROM topology.GetRelatedTopoGeom('city_data', 3, 1, 999);
SELECT * FROM topology.GetRelatedTopoGeom(ROW(999999, 1, 1, 1)::topology.TopoGeometry, 2);

SELECT topology.DropTopology('city_data');
DROP SCHEMA features CASCADE;

-- Quoted topology name, negative edge_id, isolated node, collection, and multi-level hierarchy
SELECT NULL FROM topology.CreateTopology('My "Weird" ''Topo''', 0);
SELECT NULL FROM topology.ST_AddIsoNode('My "Weird" ''Topo''', 0, 'POINT(0 0)');
SELECT NULL FROM topology.ST_AddIsoNode('My "Weird" ''Topo''', 0, 'POINT(10 0)');
SELECT NULL FROM topology.ST_AddIsoNode('My "Weird" ''Topo''', 0, 'POINT(10 10)');
SELECT NULL FROM topology.ST_AddIsoNode('My "Weird" ''Topo''', 0, 'POINT(0 10)');
SELECT NULL FROM topology.AddEdge('My "Weird" ''Topo''', 'LINESTRING(0 0, 10 0)');
SELECT NULL FROM topology.AddEdge('My "Weird" ''Topo''', 'LINESTRING(10 0, 10 10)');
SELECT NULL FROM topology.AddEdge('My "Weird" ''Topo''', 'LINESTRING(10 10, 0 10)');
SELECT NULL FROM topology.AddEdge('My "Weird" ''Topo''', 'LINESTRING(0 10, 0 0)');
-- Corner-touching edge at (10, 10) and disconnected edge
SELECT NULL FROM topology.AddEdge('My "Weird" ''Topo''', 'LINESTRING(10 10, 20 20)');
SELECT NULL FROM topology.AddEdge('My "Weird" ''Topo''', 'LINESTRING(100 100, 110 100)');
SELECT NULL FROM topology.Polygonize('My "Weird" ''Topo''');
-- Isolated node inside face 1 (not on face boundary)
CREATE TEMP TABLE iso_res AS
SELECT topology.ST_AddIsoNode('My "Weird" ''Topo''', 1, 'POINT(5 5)') AS node_id;

CREATE SCHEMA weird_feat;
CREATE TABLE weird_feat.pts(id serial primary key);
SELECT NULL FROM topology.AddTopoGeometryColumn('My "Weird" ''Topo''', 'weird_feat', 'pts', 'g', 'POINT');
CREATE TABLE weird_feat.lines(id serial primary key);
SELECT NULL FROM topology.AddTopoGeometryColumn('My "Weird" ''Topo''', 'weird_feat', 'lines', 'g', 'LINE');
CREATE TABLE weird_feat.polys(id serial primary key);
SELECT NULL FROM topology.AddTopoGeometryColumn('My "Weird" ''Topo''', 'weird_feat', 'polys', 'g', 'POLYGON');
CREATE TABLE weird_feat.colls(id serial primary key);
SELECT NULL FROM topology.AddTopoGeometryColumn('My "Weird" ''Topo''', 'weird_feat', 'colls', 'g', 'COLLECTION');
CREATE TABLE weird_feat.h1(id serial primary key);
SELECT NULL FROM topology.AddTopoGeometryColumn('My "Weird" ''Topo''', 'weird_feat', 'h1', 'g', 'LINE', 2);
CREATE TABLE weird_feat.h2(id serial primary key);
SELECT NULL FROM topology.AddTopoGeometryColumn('My "Weird" ''Topo''', 'weird_feat', 'h2', 'g', 'LINE', 5);

INSERT INTO weird_feat.pts(g) VALUES
  (topology.CreateTopoGeom('My "Weird" ''Topo''', 1, 1, '{{1,1}}')),
  (topology.CreateTopoGeom('My "Weird" ''Topo''', 1, 1,
    ARRAY[ARRAY[(SELECT node_id FROM iso_res), 1]]));
DROP TABLE iso_res;

-- Negative edge_id in relation plus an unreferenced child line sharing node 3? No, edge 5 in line 1, edge 6 disconnected
INSERT INTO weird_feat.lines(g) VALUES
  (topology.CreateTopoGeom('My "Weird" ''Topo''', 2, 2, '{{-5,2}}')),
  (topology.CreateTopoGeom('My "Weird" ''Topo''', 2, 2, '{{6,2}}')),
  -- Line 3 also shares node 3 via edge 5, but is NOT included in h1/h2
  (topology.CreateTopoGeom('My "Weird" ''Topo''', 2, 2, '{{5,2}}'));

INSERT INTO weird_feat.polys(g) VALUES
  (topology.CreateTopoGeom('My "Weird" ''Topo''', 3, 3, '{{1,3}}'));

INSERT INTO weird_feat.colls(g) VALUES
  (topology.CreateTopoGeom('My "Weird" ''Topo''', 4, 4, '{{-5,2}}'));

INSERT INTO weird_feat.h1(g) VALUES
  (topology.CreateTopoGeom('My "Weird" ''Topo''', 2, 5, '{{1,2}}')),
  (topology.CreateTopoGeom('My "Weird" ''Topo''', 2, 5, '{{2,2}}'));

INSERT INTO weird_feat.h2(g) VALUES
  (topology.CreateTopoGeom('My "Weird" ''Topo''', 2, 6, '{{1,5}}'));

SELECT 'neg-edge poly->line', (tg).id
FROM topology.GetRelatedTopoGeom('My "Weird" ''Topo''', 3, 1, 2) tg
ORDER BY (tg).id;

SELECT 'neg-edge line->poly', (tg).id
FROM topology.GetRelatedTopoGeom(
  (SELECT g FROM weird_feat.lines WHERE id = 1), 3
) tg;

SELECT 'isolated node->poly', count(*)
FROM topology.GetRelatedTopoGeom(
  (SELECT g FROM weird_feat.pts WHERE id = 2), 3
);

SELECT 'hier2->poly', (tg).id
FROM topology.GetRelatedTopoGeom(
  (SELECT g FROM weird_feat.h2 WHERE id = 1), 3
) tg;

SELECT 'poly->hier2', (tg).id
FROM topology.GetRelatedTopoGeom(
  (SELECT g FROM weird_feat.polys WHERE id = 1), 6
) tg;

SELECT 'coll->poly', (tg).id
FROM topology.GetRelatedTopoGeom(
  (SELECT g FROM weird_feat.colls WHERE id = 1), 3
) tg;

SELECT 'poly->coll', (tg).id, (tg).type
FROM topology.GetRelatedTopoGeom(
  (SELECT g FROM weird_feat.polys WHERE id = 1), 4
) tg;

-- Direct same-statement calls with newly created TopoGeometries (require VOLATILE)
WITH created AS (
  SELECT topology.CreateTopoGeom('My "Weird" ''Topo''', 2, 6, '{{1,5}}') AS tg
)
SELECT 'same-stmt 4-arg', (r).id
FROM created,
  topology.GetRelatedTopoGeom('My "Weird" ''Topo''', (created.tg).layer_id, (created.tg).id, 3) AS r;

SELECT 'same-stmt 2-arg', (r).id
FROM topology.GetRelatedTopoGeom(
  topology.CreateTopoGeom('My "Weird" ''Topo''', 2, 6, '{{1,5}}'),
  3
) AS r;

-- Restricted and shadowed search_path + PREPAREd statements
SELECT pg_catalog.current_setting('search_path') AS orig_search_path \gset

CREATE SCHEMA weird_evil;
CREATE FUNCTION weird_evil.abs(bigint) RETURNS bigint LANGUAGE plpgsql AS $$
BEGIN RAISE EXCEPTION 'hijacked abs(bigint)'; END $$;
CREATE FUNCTION weird_evil.abs(integer) RETURNS integer LANGUAGE plpgsql AS $$
BEGIN RAISE EXCEPTION 'hijacked abs(integer)'; END $$;
CREATE FUNCTION weird_evil.format(text, text) RETURNS text LANGUAGE plpgsql AS $$
BEGIN RAISE EXCEPTION 'hijacked format'; END $$;
CREATE FUNCTION weird_evil.quote_literal(text) RETURNS text LANGUAGE plpgsql AS $$
BEGIN RAISE EXCEPTION 'hijacked quote_literal'; END $$;

SET search_path = weird_evil;
SELECT 'shadowed search_path', (tg).id
FROM topology.GetRelatedTopoGeom('My "Weird" ''Topo''', 3, 1, 2) tg
ORDER BY (tg).id;

SET search_path = '';
SELECT 'empty search_path', (tg).id
FROM topology.GetRelatedTopoGeom('My "Weird" ''Topo''', 3, 1, 2) tg
ORDER BY (tg).id;

PREPARE p_rel4(varchar, int, bigint, int) AS
  SELECT (tg).id FROM topology.GetRelatedTopoGeom($1, $2, $3, $4) tg ORDER BY (tg).id;
PREPARE p_rel2(topology.TopoGeometry, int) AS
  SELECT (tg).id FROM topology.GetRelatedTopoGeom($1, $2) tg ORDER BY (tg).id;
EXECUTE p_rel4('My "Weird" ''Topo''', 3, 1, 2);
EXECUTE p_rel2(
  topology.CreateTopoGeom('My "Weird" ''Topo''', 2, 6, '{{1,5}}'),
  3
);
DEALLOCATE p_rel4;
DEALLOCATE p_rel2;
SELECT pg_catalog.set_config('search_path', :'orig_search_path', false) AS _restored \gset

DROP SCHEMA weird_evil CASCADE;
SELECT topology.DropTopology('My "Weird" ''Topo''');
DROP SCHEMA weird_feat CASCADE;

-- Large IDs (> 2^31)
SELECT NULL FROM topology.CreateTopology('big_topo', 0, 0, false, 0, true);
SELECT NULL FROM setval('big_topo.node_node_id_seq', 3000000000);
SELECT NULL FROM setval('big_topo.edge_data_edge_id_seq', 3000000000);
SELECT NULL FROM setval('big_topo.face_face_id_seq', 3000000000);
SELECT NULL FROM topology.AddEdge('big_topo', 'LINESTRING(0 0, 10 0)');
SELECT NULL FROM topology.AddEdge('big_topo', 'LINESTRING(10 0, 20 0)');

CREATE SCHEMA big_feat;
CREATE TABLE big_feat.pts(id serial);
SELECT NULL FROM topology.AddTopoGeometryColumn('big_topo', 'big_feat', 'pts', 'g', 'POINT');
SELECT NULL FROM setval('big_topo.topogeo_s_1', 3000000000);
CREATE TABLE big_feat.lines(id serial);
SELECT NULL FROM topology.AddTopoGeometryColumn('big_topo', 'big_feat', 'lines', 'g', 'LINE');
SELECT NULL FROM setval('big_topo.topogeo_s_2', 3000000000);

INSERT INTO big_feat.pts(g) VALUES
  (topology.CreateTopoGeom('big_topo', 1, 1, '{{3000000002,1}}'));
INSERT INTO big_feat.lines(g) VALUES
  (topology.CreateTopoGeom('big_topo', 2, 2, '{{-3000000001,2}}')),
  (topology.CreateTopoGeom('big_topo', 2, 2, '{{3000000002,2}}'));

SELECT 'large_ids 4-arg', (tg).layer_id, (tg).id
FROM topology.GetRelatedTopoGeom('big_topo', 1, 3000000001, 2) tg
ORDER BY (tg).id;

SELECT 'large_ids 2-arg', (tg).layer_id, (tg).id
FROM topology.GetRelatedTopoGeom(
  (SELECT g FROM big_feat.lines WHERE id = 1), 1
) tg;

SELECT topology.DropTopology('big_topo');
DROP SCHEMA big_feat CASCADE;

-- Internal dangling edges (left_face = right_face) and multi-face interior edges
SELECT NULL FROM topology.CreateTopology('internal_edge_topo', 0);
SELECT NULL FROM topology.TopoGeo_AddPolygon(
  'internal_edge_topo',
  'POLYGON((0 0, 20 0, 20 20, 0 20, 0 0))'
);
-- Hole face strictly inside outer face
SELECT NULL FROM topology.TopoGeo_AddPolygon(
  'internal_edge_topo',
  'POLYGON((12 12, 16 12, 16 16, 12 16, 12 12))'
);
-- Corner-touching boundary edge at (20, 20)
SELECT NULL FROM topology.TopoGeo_AddLineString(
  'internal_edge_topo',
  'LINESTRING(20 20, 30 20)'
);
-- Internal dangling edge strictly inside the outer face (left_face = right_face)
SELECT NULL FROM topology.TopoGeo_AddLineString(
  'internal_edge_topo',
  'LINESTRING(5 5, 10 5)'
);

SELECT 'internal_edge_topo invalid count', count(*)
FROM topology.ValidateTopology('internal_edge_topo');

SELECT 'internal edge same face', count(*)
FROM internal_edge_topo.edge_data
WHERE geom = 'LINESTRING(5 5, 10 5)'::geometry
  AND left_face = right_face
  AND left_face != 0;

CREATE SCHEMA int_feat;
CREATE TABLE int_feat.pts(id serial primary key, name text);
SELECT NULL FROM topology.AddTopoGeometryColumn('internal_edge_topo', 'int_feat', 'pts', 'g', 'POINT');
CREATE TABLE int_feat.lines(id serial primary key, name text);
SELECT NULL FROM topology.AddTopoGeometryColumn('internal_edge_topo', 'int_feat', 'lines', 'g', 'LINE');
CREATE TABLE int_feat.polys(id serial primary key, name text);
SELECT NULL FROM topology.AddTopoGeometryColumn('internal_edge_topo', 'int_feat', 'polys', 'g', 'POLYGON');
CREATE TABLE int_feat.hpolys(id serial primary key, name text);
SELECT NULL FROM topology.AddTopoGeometryColumn('internal_edge_topo', 'int_feat', 'hpolys', 'g', 'POLYGON', 3);

INSERT INTO int_feat.pts(name, g) VALUES
  ('pt_boundary', topology.toTopoGeom('POINT(20 20)', 'internal_edge_topo', 1)),
  ('pt_internal', topology.toTopoGeom('POINT(5 5)', 'internal_edge_topo', 1)),
  ('pt_hole', topology.toTopoGeom('POINT(12 12)', 'internal_edge_topo', 1));

INSERT INTO int_feat.lines(name, g) VALUES
  ('line_boundary', topology.toTopoGeom('LINESTRING(20 20, 30 20)', 'internal_edge_topo', 2)),
  ('line_internal', topology.toTopoGeom('LINESTRING(5 5, 10 5)', 'internal_edge_topo', 2)),
  ('line_hole', topology.CreateTopoGeom(
    'internal_edge_topo', 2, 2,
    ARRAY[ARRAY[
      (SELECT e.edge_id
       FROM internal_edge_topo.edge_data e
       JOIN internal_edge_topo.face f1 ON e.left_face = f1.face_id OR e.right_face = f1.face_id
       WHERE topology.ST_GetFaceGeometry('internal_edge_topo', f1.face_id) && 'POINT(14 14)'::geometry
         AND f1.face_id != 0
         AND e.left_face != e.right_face
         AND topology.GetFaceContainingPoint('internal_edge_topo', 'POINT(14 14)') IN (e.left_face, e.right_face)
       ORDER BY e.edge_id
       LIMIT 1),
      2
    ]]
  ));

INSERT INTO int_feat.polys(name, g) VALUES
  ('area_f1', topology.CreateTopoGeom(
    'internal_edge_topo', 3, 3,
    ARRAY[ARRAY[topology.GetFaceContainingPoint('internal_edge_topo', 'POINT(2 2)'), 3]]
  )),
  ('area_f2', topology.CreateTopoGeom(
    'internal_edge_topo', 3, 3,
    ARRAY[ARRAY[topology.GetFaceContainingPoint('internal_edge_topo', 'POINT(14 14)'), 3]]
  )),
  ('area_multi', topology.CreateTopoGeom(
    'internal_edge_topo', 3, 3,
    ARRAY[
      ARRAY[topology.GetFaceContainingPoint('internal_edge_topo', 'POINT(2 2)'), 3],
      ARRAY[topology.GetFaceContainingPoint('internal_edge_topo', 'POINT(14 14)'), 3]
    ]
  ));

INSERT INTO int_feat.hpolys(name, g) VALUES
  ('area_hier', topology.CreateTopoGeom(
    'internal_edge_topo', 3, 4,
    ARRAY[
      ARRAY[(SELECT id(g) FROM int_feat.polys WHERE name = 'area_f1'), 3],
      ARRAY[(SELECT id(g) FROM int_feat.polys WHERE name = 'area_f2'), 3]
    ]
  ));

SELECT 'area_f1->lines', l.name
FROM topology.GetRelatedTopoGeom((SELECT g FROM int_feat.polys WHERE name = 'area_f1'), 2) tg
JOIN int_feat.lines l ON id(l.g) = (tg).id
ORDER BY l.name;

SELECT 'line_internal->polys', count(*)
FROM topology.GetRelatedTopoGeom((SELECT g FROM int_feat.lines WHERE name = 'line_internal'), 3);

SELECT 'area_f1->pts', p.name
FROM topology.GetRelatedTopoGeom((SELECT g FROM int_feat.polys WHERE name = 'area_f1'), 1) tg
JOIN int_feat.pts p ON id(p.g) = (tg).id
ORDER BY p.name;

SELECT 'pt_internal->polys', count(*)
FROM topology.GetRelatedTopoGeom((SELECT g FROM int_feat.pts WHERE name = 'pt_internal'), 3);

SELECT 'line_boundary->polys', p.name
FROM topology.GetRelatedTopoGeom((SELECT g FROM int_feat.lines WHERE name = 'line_boundary'), 3) tg
JOIN int_feat.polys p ON id(p.g) = (tg).id
ORDER BY p.name;

SELECT 'area_multi->lines', l.name
FROM topology.GetRelatedTopoGeom((SELECT g FROM int_feat.polys WHERE name = 'area_multi'), 2) tg
JOIN int_feat.lines l ON id(l.g) = (tg).id
ORDER BY l.name;

SELECT 'line_hole->polys', p.name
FROM topology.GetRelatedTopoGeom((SELECT g FROM int_feat.lines WHERE name = 'line_hole'), 3) tg
JOIN int_feat.polys p ON id(p.g) = (tg).id
ORDER BY p.name;

SELECT 'pt_hole->polys', p.name
FROM topology.GetRelatedTopoGeom((SELECT g FROM int_feat.pts WHERE name = 'pt_hole'), 3) tg
JOIN int_feat.polys p ON id(p.g) = (tg).id
ORDER BY p.name;

SELECT 'area_hier->lines', l.name
FROM topology.GetRelatedTopoGeom((SELECT g FROM int_feat.hpolys WHERE name = 'area_hier'), 2) tg
JOIN int_feat.lines l ON id(l.g) = (tg).id
ORDER BY l.name;

SELECT 'line_hole->hpolys', count(*)
FROM topology.GetRelatedTopoGeom((SELECT g FROM int_feat.lines WHERE name = 'line_hole'), 4);

SELECT 'pt_hole->hpolys', count(*)
FROM topology.GetRelatedTopoGeom((SELECT g FROM int_feat.pts WHERE name = 'pt_hole'), 4);

SELECT 'line_boundary->hpolys', hp.name
FROM topology.GetRelatedTopoGeom((SELECT g FROM int_feat.lines WHERE name = 'line_boundary'), 4) tg
JOIN int_feat.hpolys hp ON id(hp.g) = (tg).id
ORDER BY hp.name;

SELECT topology.DropTopology('internal_edge_topo');
DROP SCHEMA int_feat CASCADE;

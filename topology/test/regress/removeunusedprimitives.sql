set client_min_messages to WARNING;
set search_path to public,pg_catalog;

\i :top_builddir/topology/test/load_topology.sql
\i ../load_features.sql

ALTER TABLE features.land_parcels ADD geom geometry;
UPDATE features.land_parcels SET geom = feature::geometry;

ALTER TABLE features.city_streets ADD geom geometry;
UPDATE features.city_streets SET geom = feature::geometry;

ALTER TABLE features.traffic_signs ADD geom geometry;
UPDATE features.traffic_signs SET geom = feature::geometry;


CREATE FUNCTION features.check_changed_features()
RETURNS TABLE(typ text, nam text, exp text, obt text, symdiff text) AS
$$

  SELECT 'areal', feature_name,
    ST_AsText(geom),
    ST_AsText(feature::geometry),
    ST_AsText(ST_SymDifference(feature::geometry, geom))
    FROM features.land_parcels
    WHERE NOT ST_Equals(feature::geometry, geom)

  UNION ALL

  SELECT 'lineal', feature_name,
    ST_AsText(geom),
    ST_AsText(feature::geometry),
    ST_AsText(ST_SymDifference(feature::geometry, geom))
    FROM features.city_streets
    WHERE NOT ST_Equals(feature::geometry, geom)

  UNION ALL

  SELECT 'puntual', feature_name,
    ST_AsText(geom),
    ST_AsText(feature::geometry),
    ST_AsText(ST_SymDifference(feature::geometry, geom))
    FROM features.traffic_signs
    WHERE NOT ST_Equals(feature::geometry, geom);

$$ LANGUAGE 'sql';

-- Error calls

SELECT 'e1', topology.RemoveUnusedPrimitives('non-existent'::text);
SELECT 'e2', topology.RemoveUnusedPrimitives(NULL::text);

-- Valid calls

-- T0 -- bbox limited

--set client_min_messages to DEBUG;
SELECT 't0', 'clean', topology.RemoveUnusedPrimitives('city_data',
  ST_MakeEnvelope(8,5,10,23)
);
SELECT 't0', 'changed', * FROM features.check_changed_features();
SELECT 't0', 'invalidity', * FROM topology.ValidateTopology('city_data');

-- T1

--set client_min_messages to DEBUG;
SELECT 't1', 'clean', topology.RemoveUnusedPrimitives('city_data');
SELECT 't1', 'changed', * FROM features.check_changed_features();
SELECT 't1', 'invalidity', * FROM topology.ValidateTopology('city_data');


-- T2

WITH deleted AS (
  DELETE FROM features.city_streets WHERE feature_name IN ( 'R1' )
  RETURNING feature
), clear AS (
  SELECT topology.clearTopoGeom(feature) FROM deleted
) SELECT NULL FROM clear;

--set client_min_messages to DEBUG;
SELECT 't2', 'clean', topology.RemoveUnusedPrimitives('city_data');
SELECT 't2', 'changed', * FROM features.check_changed_features();
SELECT 't2', 'invalidity', * FROM topology.ValidateTopology('city_data');

-- T3

WITH deleted AS (
  DELETE FROM features.traffic_signs WHERE feature_name IN ( 'S3' )
  RETURNING feature
), clear AS (
  SELECT topology.clearTopoGeom(feature) FROM deleted
) SELECT NULL FROM clear;

--set client_min_messages to DEBUG;
SELECT 't3', 'clean', topology.RemoveUnusedPrimitives('city_data');
SELECT 't3', 'changed', * FROM features.check_changed_features();
SELECT 't3', 'invalidity', * FROM topology.ValidateTopology('city_data');

-- T4 -- test removal of isolated node

WITH deleted AS (
  DELETE FROM features.traffic_signs WHERE feature_name IN ( 'S4' )
  RETURNING feature
), clear AS (
  SELECT topology.clearTopoGeom(feature) FROM deleted
) SELECT NULL FROM clear;

--set client_min_messages to DEBUG;
SELECT 't4', 'clean', topology.RemoveUnusedPrimitives('city_data');
SELECT 't4', 'changed', * FROM features.check_changed_features();
SELECT 't4', 'invalidity', * FROM topology.ValidateTopology('city_data');

-- T5 -- test removal of isolated edge leaving a used and an unused endpoint

-- Drop lineal feature R3 turning isolated edge (25) unused
-- Add a puntual feature TS1 using one (21) of the two unlinked
-- nodes (21 and 22)
WITH deleted AS (
  DELETE FROM features.city_streets WHERE feature_name IN ( 'R3' )
  RETURNING feature
),
start_point AS (
  SELECT ST_StartPoint(feature::geometry) sp, feature
  FROM deleted
),
clear AS (
  SELECT sp, topology.clearTopoGeom(feature)
  FROM start_point
)
INSERT INTO features.traffic_signs ( feature_name, feature )
SELECT
  'TS1',
  topology.toTopoGeom(
    sp,
    'city_data',
    layer_id(topology.findLayer('features', 'traffic_signs', 'feature')),
    0
  )
FROM clear;
UPDATE features.traffic_signs SET geom = feature::geometry
WHERE feature_name = 'TS1';


--set client_min_messages to DEBUG;
SELECT 't5', 'clean', topology.RemoveUnusedPrimitives('city_data');
SELECT 't5', 'changed', * FROM features.check_changed_features();
SELECT 't5', 'invalidity', * FROM topology.ValidateTopology('city_data');

-- T6 -- test removal in presence of node incident to 2 closed edges
--       and 2 non-closed edges

-- Add closed edge starting and ending on the node used by S1

CREATE FUNCTION features.triangle(point geometry, offx float8, offy float8)
RETURNS geometry AS $xx$
  WITH point AS (
    SELECT ST_X($1) x, ST_Y($1) y
  )
  SELECT ST_MakeLine(p order by id) l FROM (
    SELECT
       s,
       ST_MakePoint(
        x + CASE WHEN s > 1 AND s < 4 THEN $2 ELSE 0 END,
        y + CASE WHEN s > 2 AND s < 4 THEN $3 ELSE 0 END
      )
    FROM
      point,
      generate_series(1,4) s
  ) foo(id,p)
$xx$ LANGUAGE 'sql';

WITH node AS (
  SELECT ST_GeometryN(feature::geometry, 1) g
  FROM features.traffic_signs WHERE feature_name = 'S1'
),
triangle_right AS (
  SELECT topology.TopoGeo_addLineString( 'city_data',
    features.triangle(g, 4, 4)
  ) FROM node
),
triangle_left AS (
  SELECT topology.TopoGeo_addLineString( 'city_data',
    features.triangle(g, -4, 4)
  ) FROM node
)
SELECT NULL FROM triangle_right UNION
SELECT NULL FROM triangle_left;


-- Drop puntual feature S1 turning node 14 unused
WITH deleted AS (
  DELETE FROM features.traffic_signs
  WHERE feature_name = 'S1'
  RETURNING feature
),
clear AS (
  SELECT topology.clearTopoGeom(feature)
  FROM deleted
)
SELECT NULL FROM clear;

--set client_min_messages to DEBUG;
SELECT 't6', 'clean', topology.RemoveUnusedPrimitives('city_data');
SELECT 't6', 'changed', * FROM features.check_changed_features();
SELECT 't6', 'invalidity', * FROM topology.ValidateTopology('city_data');


-- See https://trac.osgeo.org/postgis/ticket/5289
SELECT NULL FROM (
  SELECT topology.toTopoGeom(
    ST_MakeLine(
      ST_EndPoint( ST_GeometryN(feature,1) ),
      ST_StartPoint( ST_GeometryN(feature,1) )
    ),
    feature
  ) FROM features.city_streets WHERE feature_name = 'R2'
) foo;
UPDATE features.city_streets SET geom = feature::geometry
WHERE feature_name = 'R2';
SELECT '#5289', 'clean', topology.RemoveUnusedPrimitives('city_data');
SELECT '#5289', 'changed', * FROM features.check_changed_features();
SELECT '#5289', 'invalidity', * FROM topology.ValidateTopology('city_data');

--
-- See https://trac.osgeo.org/postgis/ticket/5303
--

-- Extend lineal feature R4 to include usage of edge 2
-- so that node X becomes "unused" (if it wasn't for
-- being required as endpoint of closed edge 2) while
-- edges themselves would still be both used by R4 feature.
UPDATE features.city_streets
SET feature = topology.TopoGeom_addElement(feature, ARRAY[2, 2])
WHERE feature_name = 'R4';
UPDATE features.city_streets SET geom = feature::geometry
WHERE feature_name = 'R4';
SELECT '#5303', 'clean', topology.RemoveUnusedPrimitives('city_data');
SELECT '#5303', 'changed', * FROM features.check_changed_features();
SELECT '#5303', 'invalidity', * FROM topology.ValidateTopology('city_data');

--
-- See https://trac.osgeo.org/postgis/ticket/5937
--

SELECT NULL FROM topology.CreateTopology('t5937');
CREATE TABLE features.t5937_f(id serial primary key);
SELECT NULL FROM topology.AddTopoGeometryColumn('t5937', 'features', 't5937_f', 'g', 'line');
SELECT NULL FROM topology.toTopoGeom(ST_ExteriorRing(ST_MakeEnvelope(0,0,10,10)), 't5937', 1);
SELECT NULL FROM topology.TopoGeo_AddPoint('t5937', ST_Point(10,0));
SELECT NULL FROM topology.TopoGeo_AddPoint('t5937', ST_Point(0,10));
SELECT NULL FROM topology.TopoGeo_AddPoint('t5937', ST_Point(10,10));
SELECT '#5937', 'clean', topology.RemoveUnusedPrimitives('t5937');
SELECT '#5937', 'invalidity', * FROM topology.ValidateTopology('t5937');
SELECT '#5937', 'nodes', count(*) FROM t5937.node;
SELECT '#5937', 'edges', count(*) FROM t5937.edge;
SELECT '#5937', 'closed_edges', count(*) FROM t5937.edge WHERE start_node = end_node;
SELECT NULL FROM topology.DropTopology('t5937');
DROP TABLE features.t5937_f;

--
-- Mixed collection with colliding node/edge/face IDs
--

SELECT NULL FROM topology.CreateTopology('t_mixed_coll');
CREATE TABLE features.t_mixed_coll_f(id serial primary key);
SELECT NULL FROM topology.AddTopoGeometryColumn('t_mixed_coll', 'features', 't_mixed_coll_f', 'g', 'COLLECTION');
SELECT NULL FROM setval('t_mixed_coll.face_face_id_seq', 1000, true);
SELECT NULL FROM topology.TopoGeo_AddPolygon('t_mixed_coll', 'POLYGON((0 0, 5 0, 5 10, 0 10, 0 0))');
SELECT NULL FROM topology.TopoGeo_AddPolygon('t_mixed_coll', 'POLYGON((5 0, 10 0, 10 10, 5 10, 5 0))');
SELECT NULL FROM setval('t_mixed_coll.node_node_id_seq', 1001, true);
SELECT NULL FROM topology.TopoGeo_AddPoint('t_mixed_coll', 'POINT(20 5)');
SELECT NULL FROM setval('t_mixed_coll.edge_data_edge_id_seq', 1001, true);
SELECT NULL FROM topology.TopoGeo_AddLineString('t_mixed_coll', 'LINESTRING(30 0, 30 10)');
INSERT INTO features.t_mixed_coll_f(g)
VALUES (
  topology.CreateTopoGeom(
    't_mixed_coll',
    4,
    layer_id(topology.findLayer('features', 't_mixed_coll_f', 'g')),
    '{{1001,3},{1002,3},{1002,1},{1002,2}}'::topology.topoelementarray
  )
);
SELECT 'mixed_collision', 'clean', topology.RemoveUnusedPrimitives('t_mixed_coll');
SELECT 'mixed_collision', 'invalidity', * FROM topology.ValidateTopology('t_mixed_coll');
SELECT 'mixed_collision', 'geom_eq',
  ST_Equals(
    g::geometry,
    'GEOMETRYCOLLECTION(POLYGON((0 0,10 0,10 10,0 10,0 0)),POINT(20 5),LINESTRING(30 0,30 10))'::geometry
  )
FROM features.t_mixed_coll_f;
SELECT 'mixed_collision', 'relations', element_type, element_id
FROM t_mixed_coll.relation
ORDER BY element_type, element_id;
SELECT 'mixed_collision', 'node_1002', count(*) FROM t_mixed_coll.node WHERE node_id = 1002;
SELECT 'mixed_collision', 'edge_1002', count(*) FROM t_mixed_coll.edge_data WHERE edge_id = 1002;
SELECT NULL FROM topology.DropTopology('t_mixed_coll');
DROP TABLE features.t_mixed_coll_f;

--
-- Unused edge and isolated node colliding with collection face/node IDs
--

SELECT NULL FROM topology.CreateTopology('t_edge_coll');
CREATE TABLE features.t_edge_coll_f(id serial primary key);
SELECT NULL FROM topology.AddTopoGeometryColumn('t_edge_coll', 'features', 't_edge_coll_f', 'g', 'COLLECTION');
SELECT NULL FROM setval('t_edge_coll.face_face_id_seq', 1000, true);
SELECT NULL FROM topology.TopoGeo_AddPolygon('t_edge_coll', 'POLYGON((0 0, 10 0, 10 10, 0 10, 0 0))');
SELECT NULL FROM setval('t_edge_coll.node_node_id_seq', 1001, true);
SELECT NULL FROM topology.TopoGeo_AddPoint('t_edge_coll', 'POINT(20 5)');
INSERT INTO features.t_edge_coll_f(g)
VALUES (
  topology.CreateTopoGeom(
    't_edge_coll',
    4,
    layer_id(topology.findLayer('features', 't_edge_coll_f', 'g')),
    '{{1001,3},{1002,1}}'::topology.topoelementarray
  )
);
SELECT NULL FROM setval('t_edge_coll.edge_data_edge_id_seq', 1000, true);
SELECT NULL FROM topology.TopoGeo_AddLineString('t_edge_coll', 'LINESTRING(30 0, 30 10)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_edge_coll', 'LINESTRING(40 0, 40 10)');
SELECT NULL FROM setval('t_edge_coll.node_node_id_seq', 1000, true);
SELECT NULL FROM topology.TopoGeo_AddPoint('t_edge_coll', 'POINT(50 5)');
SELECT 'unused_edge_coll', 'clean', topology.RemoveUnusedPrimitives('t_edge_coll');
SELECT 'unused_edge_coll', 'invalidity', * FROM topology.ValidateTopology('t_edge_coll');
SELECT 'unused_edge_coll', 'unused_edges_left', count(*)
FROM t_edge_coll.edge_data WHERE edge_id IN (1001, 1002);
SELECT 'unused_edge_coll', 'unused_node_1001_left', count(*)
FROM t_edge_coll.node WHERE node_id = 1001;
SELECT 'unused_edge_coll', 'kept_node_1002', count(*)
FROM t_edge_coll.node WHERE node_id = 1002;
SELECT 'unused_edge_coll', 'geom_eq',
  ST_Equals(
    g::geometry,
    'GEOMETRYCOLLECTION(POLYGON((0 0,10 0,10 10,0 10,0 0)),POINT(20 5))'::geometry
  )
FROM features.t_edge_coll_f;
SELECT NULL FROM topology.DropTopology('t_edge_coll');
DROP TABLE features.t_edge_coll_f;

--
-- Mixed-ID collision on useslargeids=true (bigint) topology
--

SELECT NULL FROM topology.CreateTopology('t_mixed_big', useslargeids => true);
CREATE TABLE features.t_mixed_big_f(id serial primary key);
SELECT NULL FROM topology.AddTopoGeometryColumn('t_mixed_big', 'features', 't_mixed_big_f', 'g', 'COLLECTION');
SELECT NULL FROM setval('t_mixed_big.face_face_id_seq', 3000001000, true);
SELECT NULL FROM topology.TopoGeo_AddPolygon('t_mixed_big', 'POLYGON((0 0, 5 0, 5 10, 0 10, 0 0))');
SELECT NULL FROM topology.TopoGeo_AddPolygon('t_mixed_big', 'POLYGON((5 0, 10 0, 10 10, 5 10, 5 0))');
SELECT NULL FROM setval('t_mixed_big.node_node_id_seq', 3000001001, true);
SELECT NULL FROM topology.TopoGeo_AddPoint('t_mixed_big', 'POINT(20 5)');
SELECT NULL FROM setval('t_mixed_big.edge_data_edge_id_seq', 3000001001, true);
SELECT NULL FROM topology.TopoGeo_AddLineString('t_mixed_big', 'LINESTRING(30 0, 30 10)');
SELECT NULL FROM setval('t_mixed_big.edge_data_edge_id_seq', 3000001000, true);
SELECT NULL FROM topology.TopoGeo_AddLineString('t_mixed_big', 'LINESTRING(40 0, 40 10)');
INSERT INTO features.t_mixed_big_f(g)
VALUES (
  topology.CreateTopoGeom(
    't_mixed_big',
    4,
    layer_id(topology.findLayer('features', 't_mixed_big_f', 'g')),
    '{{3000001001,3},{3000001002,3},{3000001002,1},{3000001002,2}}'::topology.topoelementarray
  )
);
SELECT 'mixed_big', 'clean', topology.RemoveUnusedPrimitives('t_mixed_big');
SELECT 'mixed_big', 'invalidity', * FROM topology.ValidateTopology('t_mixed_big');
SELECT 'mixed_big', 'geom_eq',
  ST_Equals(
    g::geometry,
    'GEOMETRYCOLLECTION(POLYGON((0 0,10 0,10 10,0 10,0 0)),POINT(20 5),LINESTRING(30 0,30 10))'::geometry
  )
FROM features.t_mixed_big_f;
SELECT 'mixed_big', 'relations', element_type, element_id
FROM t_mixed_big.relation
ORDER BY element_type, element_id;
SELECT 'mixed_big', 'node_kept', count(*) FROM t_mixed_big.node WHERE node_id = 3000001002;
SELECT 'mixed_big', 'edge_kept', count(*) FROM t_mixed_big.edge_data WHERE edge_id = 3000001002;
SELECT 'mixed_big', 'unused_edge_removed', count(*) FROM t_mixed_big.edge_data WHERE edge_id = 3000001001;
SELECT NULL FROM topology.DropTopology('t_mixed_big');
DROP TABLE features.t_mixed_big_f;

--
-- Cleanup
--

SELECT NULL FROM topology.DropTopology('city_data');
DROP SCHEMA features CASCADE;
RESET search_path;

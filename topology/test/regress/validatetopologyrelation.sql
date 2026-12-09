
\set VERBOSITY terse
set client_min_messages to ERROR;

\i :top_builddir/topology/test/load_topology.sql
\i ../load_features.sql
\i ../hierarchy.sql
--\i ../more_features.sql

SELECT 'valid-start', * FROM topology.ValidateTopologyRelation('city_data');

-- Delete all primitives
DELETE FROM city_data.edge_data;
DELETE FROM city_data.node;
DELETE FROM city_data.face WHERE face_id > 0;

SELECT 'invalid-primitives', * FROM topology.ValidateTopologyRelation('city_data')
ORDER BY 3,4,5;

-- Delete features from primitive tables
WITH
deleted_land_parcels AS (
  DELETE FROM features.land_parcels
  RETURNING feature
),
deleted_traffic_signs AS (
  DELETE FROM features.traffic_signs
  RETURNING feature
),
deleted_city_streets AS (
  DELETE FROM features.city_streets
  RETURNING feature
)
SELECT NULL FROM (
  SELECT ClearTopoGeom(feature) FROM deleted_land_parcels
    UNION
  SELECT ClearTopoGeom(feature) FROM deleted_traffic_signs
    UNION
  SELECT ClearTopoGeom(feature) FROM deleted_city_streets
) foo
;

SELECT 'invalid-hierarchical', * FROM topology.ValidateTopologyRelation('city_data')
ORDER BY 3,4,5;

--SELECT * FROM topology.layer WHERE child_id IS NOT NULL;

SELECT topology.DropTopology('city_data');
DROP SCHEMA features CASCADE;

-- Stored search_path text must not be executed as SQL.
DROP TABLE IF EXISTS public.sec035_search_path_marker;
DO $$
BEGIN
  PERFORM topology.CreateTopology('sec035_search_path_test');
  PERFORM pg_catalog.set_config(
    'search_path',
    'public,x;CREATE/**/TABLE/**/IF/**/NOT/**/EXISTS/**/public.sec035_search_path_marker/**/AS/**/SELECT/**/current_user/**/AS/**/who;--',
    true
  );
  PERFORM topology.ValidateTopologyRelation('sec035_search_path_test');
END
$$;
SELECT to_regclass('public.sec035_search_path_marker') IS NOT NULL;
DROP TABLE IF EXISTS public.sec035_search_path_marker;
SELECT topology.DropTopology('sec035_search_path_test');

-- Scope ValidateTopologyRelation to the target topology's layers and avoid
-- scanning other topologies when the target schema is unregistered.
SELECT NULL FROM topology.CreateTopology('vtr_topo_a');
SELECT NULL FROM topology.CreateTopology('vtr_topo_b');
CREATE SCHEMA vtr_features;
CREATE TABLE vtr_features.a_pt (id serial PRIMARY KEY);
SELECT NULL FROM topology.AddTopoGeometryColumn(
  'vtr_topo_a', 'vtr_features', 'a_pt', 'tg', 'POINT'
);
CREATE TABLE vtr_features.a_hier (id serial PRIMARY KEY);
SELECT NULL FROM topology.AddTopoGeometryColumn(
  'vtr_topo_a', 'vtr_features', 'a_hier', 'tg', 'POINT', 1
);

INSERT INTO vtr_features.a_pt (tg) VALUES
  (topology.toTopoGeom('POINT(1 1)', 'vtr_topo_a', 1)),
  (topology.toTopoGeom('POINT(2 2)', 'vtr_topo_a', 1)),
  (topology.toTopoGeom('POINT(1 1)', 'vtr_topo_a', 1));
INSERT INTO vtr_features.a_hier (tg) VALUES
  (topology.CreateTopoGeom('vtr_topo_a', 1, 2, ARRAY[ARRAY[3, 1]]));

SELECT 'scoped-before-b', * FROM topology.ValidateTopologyRelation('vtr_topo_a')
ORDER BY 2, 3, 4, 5;

-- Register overlapping layer_id=1 and layer_id=2 as simple layers in vtr_topo_b.
CREATE TABLE vtr_features.b_pt1 (id serial PRIMARY KEY);
SELECT NULL FROM topology.AddTopoGeometryColumn(
  'vtr_topo_b', 'vtr_features', 'b_pt1', 'tg', 'POINT'
);
CREATE TABLE vtr_features.b_pt2 (id serial PRIMARY KEY);
SELECT NULL FROM topology.AddTopoGeometryColumn(
  'vtr_topo_b', 'vtr_features', 'b_pt2', 'tg', 'POINT'
);

SELECT 'scoped-after-b', * FROM topology.ValidateTopologyRelation('vtr_topo_a')
ORDER BY 2, 3, 4, 5;

-- A real invalid primitive reference in vtr_topo_a layer 1 must be reported once,
-- not duplicated for vtr_topo_b's overlapping layer_id = 1.
INSERT INTO vtr_features.a_pt (tg) VALUES
  (topology.toTopoGeom('POINT(9 9)', 'vtr_topo_a', 1));
DELETE FROM vtr_topo_a.node WHERE node_id = 3;

SELECT 'scoped-invalid-once', * FROM topology.ValidateTopologyRelation('vtr_topo_a')
ORDER BY 2, 3, 4, 5;

-- Unregistered schema emits a warning and does not leak other topologies' layers.
CREATE SCHEMA vtr_unregistered;
CREATE TABLE vtr_unregistered.node (node_id bigint);
CREATE TABLE vtr_unregistered.edge_data (edge_id bigint);
CREATE TABLE vtr_unregistered.face (face_id bigint);
CREATE TABLE vtr_unregistered.relation (
  topogeo_id bigint,
  layer_id integer,
  element_id bigint,
  element_type integer
);
INSERT INTO vtr_unregistered.relation VALUES (1, 1, 999, 1);

SET client_min_messages TO WARNING;
SELECT 'unregistered-warning', * FROM topology.ValidateTopologyRelation('vtr_unregistered')
ORDER BY 2, 3, 4, 5;
SET client_min_messages TO ERROR;

DROP SCHEMA vtr_unregistered CASCADE;
SELECT topology.DropTopology('vtr_topo_b');
SELECT topology.DropTopology('vtr_topo_a');
DROP SCHEMA vtr_features CASCADE;

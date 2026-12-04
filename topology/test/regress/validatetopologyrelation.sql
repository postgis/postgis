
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


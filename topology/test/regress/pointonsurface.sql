SET client_min_messages TO WARNING;

\i :top_builddir/topology/test/load_topology-4326.sql
\i ../load_features.sql
\i ../more_features.sql
\i ../hierarchy.sql

WITH samples(label, tg) AS (
  SELECT 'point', feature FROM features.traffic_signs WHERE feature_name = 'S1'
  UNION ALL
  SELECT 'line', feature FROM features.city_streets WHERE feature_name = 'R1'
  UNION ALL
  SELECT 'area', feature FROM features.land_parcels WHERE feature_name = 'P5'
  UNION ALL
  SELECT 'hierarchical area', feature FROM features.big_parcels WHERE feature_name = 'P1P2'
)
SELECT label, ST_GeometryType(p), ST_SRID(p),
  ST_CoveredBy(p, topology.Geometry(tg)),
  CASE WHEN (tg).type = 3 THEN ST_ContainsProperly(topology.Geometry(tg), p) END
FROM samples CROSS JOIN LATERAL (SELECT topology.PointOnSurface(tg) AS p) s
ORDER BY label COLLATE "C";

-- Use the face primitive even when the cast would choose a different point.
SELECT 'face primitive', ST_Equals(p, topology.PointOnFace('city_data', 1)),
  NOT ST_Equals(p, ST_PointOnSurface(topology.Geometry(feature)))
FROM features.land_parcels
CROSS JOIN LATERAL (SELECT topology.PointOnSurface(feature) AS p) s
WHERE feature_name = 'P5';

CREATE TABLE features.mixed (label text);
SELECT topology.AddTopoGeometryColumn('city_data', 'features', 'mixed', 'tg', 'COLLECTION') AS layer_id \gset
INSERT INTO features.mixed VALUES
  ('collection', topology.CreateTopoGeom('city_data', 4, :layer_id, '{{14,1},{3,2},{1,3}}')),
  ('empty', topology.CreateTopoGeom('city_data', 4, :layer_id));

SELECT label, ST_GeometryType(p), ST_SRID(p), ST_IsEmpty(p),
  ST_Equals(p, topology.PointOnFace('city_data', 1))
FROM features.mixed
CROSS JOIN LATERAL (SELECT topology.PointOnSurface(tg) AS p) s
ORDER BY label COLLATE "C";

CREATE TEMP TABLE surface_input AS
SELECT feature AS tg, topology.PointOnFace('city_data', 1) AS expected
FROM features.land_parcels WHERE feature_name = 'P5';

SELECT n.nspname AS postgis_schema
FROM pg_catalog.pg_type t JOIN pg_catalog.pg_namespace n ON n.oid = t.typnamespace
WHERE t.oid = 'geometry'::regtype \gset
BEGIN;
SET LOCAL search_path TO pg_temp;
PREPARE surface_point AS SELECT topology.PointOnSurface($1) IS NULL;
EXECUTE surface_point(NULL);
DEALLOCATE surface_point;
SELECT 'restricted path',
  :"postgis_schema".ST_Equals(topology.PointOnSurface(tg), expected),
  current_setting('search_path')
FROM pg_temp.surface_input;
ROLLBACK;
DROP TABLE surface_input;

SELECT topology.DropTopology('city_data');
DROP SCHEMA features CASCADE;

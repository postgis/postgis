\set VERBOSITY terse
SET client_min_messages TO WARNING;

SELECT pg_catalog.current_setting('search_path') AS orig_search_path \gset

\i :top_builddir/topology/test/load_topology-4326.sql
\i :regdir/../topology/test/load_features.sql
\i :regdir/../topology/test/more_features.sql
\i :regdir/../topology/test/hierarchy.sql

-- 1. Puntal, lineal, areal, and hierarchical features on city_data (SRID 4326)
SELECT 'traffic_signs', feature_name,
  ST_AsEWKT(topology.Envelope(feature)),
  ST_Equals(topology.Envelope(feature), ST_Envelope(feature::geometry)),
  ST_SRID(topology.Envelope(feature)) = 4326
FROM features.traffic_signs
ORDER BY feature_name COLLATE "C";

SELECT 'city_streets', feature_name,
  ST_AsEWKT(topology.Envelope(feature)),
  ST_Equals(topology.Envelope(feature), ST_Envelope(feature::geometry)),
  ST_SRID(topology.Envelope(feature)) = 4326
FROM features.city_streets
ORDER BY feature_name COLLATE "C";

SELECT 'land_parcels', feature_name,
  ST_AsEWKT(topology.Envelope(feature)),
  ST_Equals(topology.Envelope(feature), ST_Envelope(feature::geometry)),
  ST_SRID(topology.Envelope(feature)) = 4326
FROM features.land_parcels
ORDER BY feature_name COLLATE "C";

SELECT 'big_signs', feature_name,
  ST_AsEWKT(topology.Envelope(feature)),
  ST_Equals(topology.Envelope(feature), ST_Envelope(feature::geometry)),
  ST_SRID(topology.Envelope(feature)) = 4326
FROM features.big_signs
ORDER BY feature_name COLLATE "C";

SELECT 'big_streets', feature_name,
  ST_AsEWKT(topology.Envelope(feature)),
  ST_Equals(topology.Envelope(feature), ST_Envelope(feature::geometry)),
  ST_SRID(topology.Envelope(feature)) = 4326
FROM features.big_streets
ORDER BY feature_name COLLATE "C";

SELECT 'big_parcels', feature_name,
  ST_AsEWKT(topology.Envelope(feature)),
  ST_Equals(topology.Envelope(feature), ST_Envelope(feature::geometry)),
  ST_SRID(topology.Envelope(feature)) = 4326
FROM features.big_parcels
ORDER BY feature_name COLLATE "C";

-- 2. Mixed collection (node + reversed edge + face) and multi-level hierarchy
CREATE TABLE features.mixed_coll (feature_name varchar primary key);
SELECT NULL FROM topology.AddTopoGeometryColumn('city_data', 'features',
  'mixed_coll', 'feature', 'COLLECTION');
INSERT INTO features.mixed_coll(feature_name, feature) VALUES
  ('C1', topology.CreateTopoGeom(
    'city_data',
    4,
    (SELECT layer_id FROM topology.layer WHERE table_name = 'mixed_coll'),
    '{{6,1},{-6,2},{1,3}}'::topology.TopoElementArray
  ));

SELECT 'mixed_coll',
  ST_AsEWKT(topology.Envelope(feature)),
  ST_Equals(topology.Envelope(feature), ST_Envelope(feature::geometry)),
  ST_SRID(topology.Envelope(feature)) = 4326
FROM features.mixed_coll;

CREATE TABLE features.huge_parcels (feature_name varchar primary key);
SELECT NULL FROM topology.AddTopoGeometryColumn('city_data', 'features',
  'huge_parcels', 'feature', 'POLYGON',
  (SELECT layer_id FROM topology.layer WHERE table_name = 'big_parcels')
);
INSERT INTO features.huge_parcels(feature_name, feature)
SELECT 'ALL_BIG',
  topology.CreateTopoGeom(
    'city_data',
    3,
    (SELECT layer_id FROM topology.layer WHERE table_name = 'huge_parcels'),
    (SELECT topology.TopoElementArray_agg(ARRAY[(feature).id, (feature).layer_id])
     FROM features.big_parcels)
  );

SELECT 'huge_parcels',
  ST_AsEWKT(topology.Envelope(feature)),
  ST_Equals(topology.Envelope(feature), ST_Envelope(feature::geometry)),
  ST_SRID(topology.Envelope(feature)) = 4326
FROM features.huge_parcels;

-- 3. NULL and empty TopoGeometries (all 4 types + hierarchical)
SELECT 'null_tg', topology.Envelope(NULL::topology.TopoGeometry) IS NULL;

SELECT 'empty_puntal',
  ST_AsEWKT(topology.Envelope(topology.CreateTopoGeom('city_data', 1,
    (SELECT layer_id FROM topology.layer WHERE table_name = 'traffic_signs')))),
  ST_IsEmpty(topology.Envelope(topology.CreateTopoGeom('city_data', 1,
    (SELECT layer_id FROM topology.layer WHERE table_name = 'traffic_signs'))));

SELECT 'empty_lineal',
  ST_AsEWKT(topology.Envelope(topology.CreateTopoGeom('city_data', 2,
    (SELECT layer_id FROM topology.layer WHERE table_name = 'city_streets'))));

SELECT 'empty_areal',
  ST_AsEWKT(topology.Envelope(topology.CreateTopoGeom('city_data', 3,
    (SELECT layer_id FROM topology.layer WHERE table_name = 'land_parcels'))));

SELECT 'empty_coll',
  ST_AsEWKT(topology.Envelope(topology.CreateTopoGeom('city_data', 4,
    (SELECT layer_id FROM topology.layer WHERE table_name = 'mixed_coll'))));

SELECT 'empty_hier',
  ST_AsEWKT(topology.Envelope(topology.CreateTopoGeom('city_data', 3,
    (SELECT layer_id FROM topology.layer WHERE table_name = 'big_parcels'))));

-- 4. face.mbr IS NULL fallback (areal, collection, hierarchy, edgeless face)
BEGIN;
UPDATE city_data.face SET mbr = NULL WHERE face_id > 0;

SELECT 'null_mbr_parcel',
  ST_Equals(topology.Envelope(feature), ST_Envelope(feature::geometry))
FROM features.land_parcels
WHERE feature_name = 'P1';

SELECT 'null_mbr_coll',
  ST_Equals(topology.Envelope(feature), ST_Envelope(feature::geometry))
FROM features.mixed_coll;

SELECT 'null_mbr_hier2',
  ST_Equals(topology.Envelope(feature), ST_Envelope(feature::geometry))
FROM features.huge_parcels;

INSERT INTO city_data.face(face_id, mbr) VALUES (9999, NULL);
INSERT INTO city_data.relation(topogeo_id, layer_id, element_id, element_type)
VALUES (9999, (SELECT layer_id FROM topology.layer WHERE table_name = 'land_parcels'), 9999, 3);
SELECT 'null_mbr_edgeless',
  ST_AsEWKT(topology.Envelope(
    ROW(t.id, (SELECT layer_id FROM topology.layer WHERE table_name = 'land_parcels'), 9999, 3)::topology.TopoGeometry
  ))
FROM topology.topology t WHERE t.name = 'city_data';
ROLLBACK;

-- 5. CopyTopology hierarchical envelope (feature_column is '' in copied layers)
SELECT topology.CopyTopology('city_data', 'city_copy') > 0 AS copy_ok;
SELECT 'copy_huge_parcels',
  ST_AsEWKT(topology.Envelope(
    (
      (SELECT id FROM topology.topology WHERE name = 'city_copy'),
      (feature).layer_id,
      (feature).id,
      (feature).type
    )::topology.TopoGeometry
  ))
FROM features.huge_parcels;
SELECT topology.DropTopology('city_copy');

-- 6. Double precision preservation for non-dyadic degenerate point and axis-aligned edge,
--    plus 3D topology returning 2D envelope and same-statement snapshot visibility
SELECT topology.CreateTopology('env_prec', 3857, 0, true) > 0 AS prec_ok;
CREATE TABLE env_prec.feat_pt (id serial PRIMARY KEY);
SELECT topology.AddTopoGeometryColumn('env_prec', 'env_prec', 'feat_pt', 'tg', 'POINT') > 0;
CREATE TABLE env_prec.feat_ln (id serial PRIMARY KEY);
SELECT topology.AddTopoGeometryColumn('env_prec', 'env_prec', 'feat_ln', 'tg', 'LINE') > 0;

SELECT 'same_stmt_pt',
  ST_AsEWKT(env),
  ST_GeometryType(env)
FROM (
  SELECT topology.Envelope(topology.toTopoGeom('SRID=3857;POINT Z (0.1 0.2 99)', 'env_prec', 1)) AS env
) s;

INSERT INTO env_prec.feat_ln(tg)
VALUES (topology.toTopoGeom('SRID=3857;LINESTRING Z (0.1 0.2 10, 0.1 5.3 20)', 'env_prec', 2))
RETURNING 'returning_line', ST_AsEWKT(topology.Envelope(tg)), ST_GeometryType(topology.Envelope(tg));

SELECT 'same_stmt_add_elem',
  ST_AsEWKT(topology.Envelope(
    topology.TopoGeom_addElement(
      tg,
      ARRAY[(SELECT node_id FROM env_prec.node ORDER BY node_id LIMIT 1), 1]::topology.TopoElement
    )
  ))
FROM (
  SELECT topology.CreateTopoGeom('env_prec', 4,
    (SELECT topology.AddTopoGeometryColumn('env_prec', 'env_prec', 'feat_pt', 'tg_coll', 'COLLECTION'))) AS tg
) s;

-- 7. search_path = '' safety and pg_temp shadowing resistance
CREATE TABLE pg_temp.shadow_log(called text);
CREATE FUNCTION pg_temp.st_envelope(geometry) RETURNS geometry
LANGUAGE plpgsql AS $$
BEGIN
  INSERT INTO pg_temp.shadow_log VALUES ('st_envelope');
  RETURN NULL;
END $$;

SELECT pg_catalog.set_config('search_path', '', false) IS NOT NULL;
SELECT 'empty_search_path',
  topology.Envelope(feature) IS NOT NULL
FROM features.huge_parcels;
SELECT pg_catalog.set_config('search_path', :'orig_search_path', false) IS NOT NULL;
SELECT 'shadow_not_called', count(*) = 0 FROM pg_temp.shadow_log;

-- 8. Error paths
DO $$
DECLARE
  tid int;
  lid int;
BEGIN
  SELECT id INTO tid FROM topology.topology WHERE name = 'city_data';
  SELECT layer_id INTO lid FROM topology.layer WHERE topology_id = tid AND table_name = 'land_parcels';

  BEGIN
    PERFORM topology.Envelope(ROW(NULL, lid, 1, 3)::topology.TopoGeometry);
    RAISE EXCEPTION 'expected NULL topology_id error';
  EXCEPTION WHEN OTHERS THEN
    RAISE WARNING 'err_null_topo:%', SQLERRM = 'Invalid TopoGeometry: topology_id is NULL';
  END;

  BEGIN
    PERFORM topology.Envelope(ROW(-1, 1, 1, 1)::topology.TopoGeometry);
    RAISE EXCEPTION 'expected missing topology error';
  EXCEPTION WHEN OTHERS THEN
    RAISE WARNING 'err_bad_topo:%', SQLERRM = 'No topology with id "-1" in topology.topology';
  END;

  BEGIN
    PERFORM topology.Envelope(ROW(tid, -1, 1, 1)::topology.TopoGeometry);
    RAISE EXCEPTION 'expected missing layer error';
  EXCEPTION WHEN OTHERS THEN
    RAISE WARNING 'err_bad_layer:%', SQLERRM = pg_catalog.format('Could not find TopoGeometry layer -1 in topology %s', tid);
  END;

  BEGIN
    PERFORM topology.Envelope(ROW(tid, lid, 1, 99)::topology.TopoGeometry);
    RAISE EXCEPTION 'expected invalid type error';
  EXCEPTION WHEN OTHERS THEN
    RAISE WARNING 'err_bad_type:%', SQLERRM = 'Invalid TopoGeometries (unknown type 99)';
  END;
END
$$;

SELECT topology.DropTopology('env_prec');
SELECT topology.DropTopology('city_data');
DROP SCHEMA features CASCADE;

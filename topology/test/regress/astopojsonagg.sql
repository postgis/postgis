SET client_min_messages TO WARNING;

\i :top_builddir/topology/test/load_large_topology.sql
\i ../load_large_features.sql

-- P1 and P2 share two edges, including the border line. Export R3 first
-- so that its reverse must reference arc zero as -1.
INSERT INTO large_features.city_streets (feature_name, feature) VALUES
  ('both', topology.CreateTopoGeom('large_city_data', 2, 1103, '{{1000000000025,2},{-1000000000025,2}}')),
  ('border', topology.CreateTopoGeom('large_city_data', 2, 1103, '{{1000000000020,2}}')),
  ('reverse', topology.CreateTopoGeom('large_city_data', 2, 1103, '{{-1000000000025,2}}'));
BEGIN READ ONLY;
WITH input(name, tg) AS (
  SELECT feature_name, feature FROM large_features.land_parcels WHERE feature_name IN ('P1', 'P2')
  UNION ALL
  SELECT feature_name, feature FROM large_features.city_streets WHERE feature_name IN ('R3', 'reverse', 'border', 'both')
  UNION ALL
  SELECT 'sign "S2"', feature FROM large_features.traffic_signs WHERE feature_name = 'S2'
), exported AS (
  SELECT topology.AsTopoJSONAgg(name, tg ORDER BY name = 'R3' DESC, name COLLATE "C") AS doc FROM input
)
SELECT key, value FROM exported, jsonb_each((doc - 'objects') || (doc -> 'objects'))
ORDER BY key COLLATE "C";
COMMIT;

SELECT 'empty group', topology.AsTopoJSONAgg(feature_name, feature)
FROM large_features.traffic_signs WHERE false;
SELECT 'null input', topology.AsTopoJSONAgg(NULL, NULL::topology.TopoGeometry);
SELECT 'empty geometries', topology.AsTopoJSONAgg(name, tg) -> 'objects'
FROM (VALUES ('point', topology.CreateTopoGeom('large_city_data', 1, 1102)),
             ('line', topology.CreateTopoGeom('large_city_data', 2, 1103)),
             ('polygon', topology.CreateTopoGeom('large_city_data', 3, 1101))) AS v(name, tg);

SELECT topology.AsTopoJSONAgg('duplicate', feature) FROM large_features.traffic_signs;
SELECT topology.AsTopoJSONAgg('', feature) FROM large_features.traffic_signs WHERE feature_name = 'S2';
SELECT topology.AsTopoJSONAgg(NULL, feature) FROM large_features.traffic_signs WHERE feature_name = 'S2';

SELECT NULL FROM topology.CreateTopology('topojsonagg_other', 0, 0, true);
CREATE TABLE large_features.other_features (id int);
SELECT NULL FROM topology.AddTopoGeometryColumn('topojsonagg_other', 'large_features.other_features', 'point', 1, 'POINT');
SELECT NULL FROM topology.AddTopoGeometryColumn('topojsonagg_other', 'large_features.other_features', 'collection', 2, 'COLLECTION');
SELECT topology.AsTopoJSONAgg(name, tg)
FROM (VALUES ('other', topology.CreateTopoGeom('topojsonagg_other', 1, 1)),
             ('sign', (SELECT feature FROM large_features.traffic_signs WHERE feature_name = 'S2'))) AS v(name, tg);
SELECT topology.AsTopoJSONAgg('collection', topology.CreateTopoGeom('topojsonagg_other', 4, 2));

-- A null input contributes no name. Keep full XY precision and omit Z.
SELECT 'point only', topology.AsTopoJSONAgg('p', tg)
FROM (VALUES (topology.toTopoGeom('POINT Z(0.1234567890123456 7 9)'::geometry, 'topojsonagg_other', 1)),
             (NULL)) AS v(tg);

-- The second input splits the first line. Both objects must use the new arcs.
SELECT NULL FROM topology.AddTopoGeometryColumn('topojsonagg_other', 'large_features.other_features', 'line', 3, 'LINE');
WITH exported AS (
  SELECT topology.AsTopoJSONAgg(name, topology.toTopoGeom(geom, 'topojsonagg_other', 3)) AS doc
  FROM (VALUES ('h', 'LINESTRING Z(-1 1 1,1 1 1)'::geometry),
               ('v', 'LINESTRING Z(0 0 2,0 2 2)'::geometry)) AS v(name, geom)
)
SELECT 'split', jsonb_array_length(doc -> 'arcs'),
       jsonb_array_length(doc #> '{objects,h,arcs}'),
       jsonb_array_length(doc #> '{objects,v,arcs}') FROM exported;

-- Edges can meet at the same XY with different Z and signed zeros.
UPDATE topojsonagg_other.edge_data SET geom = ST_SetPoint(geom, 0, 'POINT Z(-0 1 9)')
WHERE ST_XMax(geom) = 1 AND ST_YMin(geom) = 1;
SELECT 'joined', topology.AsTopoJSONAgg('h', tg)
FROM (SELECT topology.CreateTopoGeom('topojsonagg_other', 2, 3,
        topology.TopoElementArray_agg(ARRAY[edge_id, 2])) AS tg
      FROM topojsonagg_other.edge WHERE ST_YMin(geom) = 1 AND ST_YMax(geom) = 1) AS v;

-- The crossing partitions this polygon into four faces. Its hole is one
-- ring, even though the walk from the shell crosses internal edges.
SELECT NULL FROM topology.AddTopoGeometryColumn('topojsonagg_other', 'large_features.other_features', 'area', 4, 'POLYGON');
WITH exported AS (
  SELECT topology.AsTopoJSONAgg('p', topology.toTopoGeom(
    ST_Force3D('POLYGON((0 0,1 0,1 2,-1 2,-1 0,0 0),(0 0.5,-0.5 0.5,-0.5 1.5,0.5 1.5,0.5 0.5,0 0.5))'::geometry),
    'topojsonagg_other', 4)) AS doc
)
SELECT 'hole', jsonb_array_length(doc -> 'arcs'), doc #> '{objects,p}' FROM exported;

SELECT topology.DropTopology('topojsonagg_other');
SELECT topology.DropTopology('large_city_data');
DROP SCHEMA large_features CASCADE;

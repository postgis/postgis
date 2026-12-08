set client_min_messages to WARNING;

\i :top_builddir/topology/test/load_topology.sql
\i ../load_features.sql

SELECT lid, tid, GetTopoGeomElements('city_data', lid, tid)
FROM (
 SELECT DISTINCT layer_id as lid, topogeo_id as tid
 FROM city_data.relation
) as f
order by 1, 2, 3;

SELECT lid, tid, 'ARY', GetTopoGeomElementArray('city_data', lid, tid)
FROM (
 SELECT DISTINCT layer_id as lid, topogeo_id as tid
 FROM city_data.relation
) as f
order by 1, 2;

-- See http://trac.osgeo.org/postgis/ticket/4882
SELECT 't4882-set', feature_name, elem
FROM features.city_streets,
LATERAL GetTopoGeomElements(feature, true) AS signed_elements(elem)
WHERE feature_name IN ('R1', 'R2')
ORDER BY feature_name, abs((elem)[1]);

SELECT 't4882-array', feature_name, GetTopoGeomElementArray(feature, true)
FROM features.city_streets
WHERE feature_name IN ('R1', 'R2')
ORDER BY feature_name;

SELECT 't4882-raw-set', lid, tid, elem
FROM (
 SELECT DISTINCT layer_id as lid, topogeo_id as tid
 FROM city_data.relation
 WHERE layer_id = 3 AND topogeo_id IN (1, 2)
) as f,
LATERAL GetTopoGeomElements('city_data', lid, tid, true) AS signed_elements(elem)
ORDER BY 2, 3, abs((elem)[1]);

SELECT 't4882-raw-array', lid, tid, GetTopoGeomElementArray('city_data', lid, tid, true)
FROM (
 SELECT DISTINCT layer_id as lid, topogeo_id as tid
 FROM city_data.relation
 WHERE layer_id = 3 AND topogeo_id IN (1, 2)
) as f
ORDER BY 2, 3;

-- See http://trac.osgeo.org/postgis/ticket/2060
SELECT 't2060', feature_name, GetTopoGeomElementArray(feature)
FROM features.land_parcels
ORDER BY feature_name;

-- Explicit false matches default unsigned output
SELECT 't4882-false-set', feature_name, elem
FROM features.city_streets,
LATERAL GetTopoGeomElements(feature, false) AS unsigned_elements(elem)
WHERE feature_name IN ('R1', 'R2')
ORDER BY feature_name, (elem)[1];

SELECT 't4882-false-array', feature_name, GetTopoGeomElementArray(feature, false)
FROM features.city_streets
WHERE feature_name IN ('R1', 'R2')
ORDER BY feature_name;

-- Round-trip orientation preservation via CreateTopoGeom(GetTopoGeomElementArray(..., true))
CREATE TEMP TABLE t4882_rev AS
SELECT topology.CreateTopoGeom('city_data', 2, 3, '{{-9,2}}') AS orig;

SELECT 't4882-roundtrip',
  GetTopoGeomElementArray(orig, true) AS signed_elems,
  GetTopoGeomElementArray(orig, false) AS unsigned_elems,
  ST_OrderingEquals(
    orig::geometry,
    topology.CreateTopoGeom('city_data', 2, 3, GetTopoGeomElementArray(orig, true))::geometry
  ) AS signed_order_ok,
  ST_OrderingEquals(
    orig::geometry,
    topology.CreateTopoGeom('city_data', 2, 3, GetTopoGeomElementArray(orig, false))::geometry
  ) AS unsigned_order_ok
FROM t4882_rev;

-- Both +edge and -edge in the same TopoGeometry
CREATE TEMP TABLE t4882_both AS
SELECT topology.CreateTopoGeom('city_data', 2, 3, '{{9,2},{-9,2}}') AS tg;

SELECT 't4882-both-set', elem
FROM t4882_both,
LATERAL GetTopoGeomElements(tg, true) AS e(elem);

SELECT 't4882-both-arr',
  GetTopoGeomElementArray(tg, true),
  GetTopoGeomElementArray(tg, false)
FROM t4882_both;

-- Hierarchical layer over lineal layer preserves signs when include_signed = true
CREATE TABLE features.routes (feature_name varchar);
SELECT NULL FROM topology.AddTopoGeometryColumn('city_data', 'features', 'routes', 'feature', 'LINE', 3);
INSERT INTO features.routes(feature_name, feature)
SELECT 'ROUTE_R1',
  topology.CreateTopoGeom('city_data', 2, 4,
    topology.TopoElementArray_agg(ARRAY[id(feature), layer_id(feature)]))
FROM features.city_streets
WHERE feature_name = 'R1';

SELECT 't4882-hier-set-true', elem
FROM features.routes,
LATERAL GetTopoGeomElements(feature, true) AS e(elem)
ORDER BY abs((elem)[1]), (elem)[1];

SELECT 't4882-hier-set-false', elem
FROM features.routes,
LATERAL GetTopoGeomElements(feature, false) AS e(elem)
ORDER BY (elem)[1];

SELECT 't4882-hier-arr',
  GetTopoGeomElementArray(feature, true),
  GetTopoGeomElementArray(feature, false)
FROM features.routes;

-- Empty and NULL inputs
SELECT 't4882-empty-set', count(*)
FROM GetTopoGeomElements(topology.CreateTopoGeom('city_data', 2, 3), true);

SELECT 't4882-empty-arr',
  GetTopoGeomElementArray(topology.CreateTopoGeom('city_data', 2, 3), true);

SELECT 't4882-null',
  GetTopoGeomElementArray(NULL::topology.TopoGeometry, true) IS NULL,
  GetTopoGeomElementArray('city_data', 3, 1, NULL::boolean) IS NULL,
  (SELECT count(*) FROM GetTopoGeomElements(NULL::topology.TopoGeometry, true)),
  (SELECT count(*) FROM GetTopoGeomElements('city_data', 3, 1, NULL::boolean));

-- Restricted search_path = ''
SET search_path = '';
SELECT 't4882-sp-empty',
  topology.GetTopoGeomElementArray(feature, true),
  topology.GetTopoGeomElementArray('city_data', 3, 1, true)
FROM features.city_streets
WHERE feature_name = 'R1';
RESET search_path;

-- clean up
SELECT topology.DropTopology('city_data');
DROP SCHEMA features CASCADE;

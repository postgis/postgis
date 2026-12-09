set client_min_messages to WARNING;

\i :top_builddir/topology/test/load_topology.sql
\i ../load_features.sql
\i ../hierarchy.sql

-- This edges perturb the topology so that walking around the boundaries
-- of P1 and P2 may require walking on some of them
SELECT 'E' || TopoGeo_addLinestring('city_data', 'LINESTRING(9 14, 15 10)');
SELECT 'E' || TopoGeo_addLinestring('city_data', 'LINESTRING(21 14, 15 18)');
SELECT 'E' || TopoGeo_addLinestring('city_data', 'LINESTRING(21 14, 28 10)');
SELECT 'E' || TopoGeo_addLinestring('city_data', 'LINESTRING(35 14, 28 18)');

--- Lineal non-hierarchical
SELECT 'L1-vanilla', feature_name, topology.AsTopoJSON(feature, NULL)
 FROM features.city_streets
 WHERE feature_name IN ('R3', 'R4', 'R1', 'R2' )
 ORDER BY feature_name;

SELECT 'L1-record-auto', feature_name, topology.AsTopoJSON(features.city_streets.*)
 FROM features.city_streets
 WHERE feature_name IN ('R3')
 ORDER BY feature_name;

SELECT 'L1-record-explicit', feature_name, topology.AsTopoJSON(features.city_streets.*, 'feature')
 FROM features.city_streets
 WHERE feature_name IN ('R3')
 ORDER BY feature_name;

SELECT 'L1-record-subquery-auto', feature_name, topology.AsTopoJSON(q)
 FROM (
  SELECT feature_name, feature
  FROM features.city_streets
  WHERE feature_name IN ('R3')
 ) q
 ORDER BY feature_name;

--- Lineal hierarchical
SELECT 'L2-vanilla', feature_name, topology.AsTopoJSON(feature, NULL)
 FROM features.big_streets
 WHERE feature_name IN ('R4', 'R1R2' )
 ORDER BY feature_name;

--- Lineal smallest type
SELECT 'L-smallest', feature_name, topology.AsTopoJSON(feature, NULL, true)
 FROM features.big_streets
 WHERE feature_name IN ('R4', 'R1R2' )
 ORDER BY feature_name;

SELECT 'L-smallest-multi-edge', feature_name, topology.AsTopoJSON(feature, NULL, true)
 FROM features.city_streets
 WHERE feature_name IN ('R1')
 ORDER BY feature_name;

SELECT 'L-smallest-false', feature_name, topology.AsTopoJSON(feature, NULL, false)
 FROM features.big_streets
 WHERE feature_name IN ('R4')
 ORDER BY feature_name;

SELECT 'L-smallest-null', feature_name, topology.AsTopoJSON(feature, NULL, NULL)
 FROM features.big_streets
 WHERE feature_name IN ('R4')
 ORDER BY feature_name;

--- Areal non-hierarchical
SELECT 'A1-vanilla', feature_name, topology.AsTopoJSON(feature, NULL)
 FROM features.land_parcels
 WHERE feature_name IN ('P1', 'P2', 'P3', 'P4', 'P5' )
 ORDER BY feature_name;

--- Areal hierarchical
SELECT 'A2-vanilla', feature_name, topology.AsTopoJSON(feature, NULL)
 FROM features.big_parcels
 WHERE feature_name IN ('P1P2', 'P3P4')
 ORDER BY feature_name;

--- Areal smallest type
SELECT 'A-smallest', feature_name, topology.AsTopoJSON(feature, NULL, true)
 FROM features.land_parcels
 WHERE feature_name IN ('P4', 'P5')
 ORDER BY feature_name;

SELECT 'A-smallest', feature_name, topology.AsTopoJSON(feature, NULL, true)
 FROM features.big_parcels
 WHERE feature_name IN ('P1P2', 'P3P4')
 ORDER BY feature_name;

SELECT 'A-smallest-false', feature_name, topology.AsTopoJSON(feature, NULL, false)
 FROM features.land_parcels
 WHERE feature_name IN ('P4')
 ORDER BY feature_name;

SELECT 'A-smallest-null', feature_name, topology.AsTopoJSON(feature, NULL, NULL)
 FROM features.land_parcels
 WHERE feature_name IN ('P4')
 ORDER BY feature_name;

-- Now again with edge mapping {
CREATE TEMP TABLE edgemap (arc_id bigserial, edge_id bigint unique);

--- Lineal non-hierarchical
SELECT 'L1-edgemap', feature_name, topology.AsTopoJSON(feature, 'edgemap')
 FROM features.city_streets
 WHERE feature_name IN ('R3', 'R4', 'R1', 'R2' )
 ORDER BY feature_name;

TRUNCATE edgemap; SELECT NULLIF(setval('edgemap_arc_id_seq', 1, false), 1);
SELECT 'L1-record-edgemap', feature_name, topology.AsTopoJSON(q, 'feature', 'edgemap')
 FROM (
  SELECT feature_name, feature
  FROM features.city_streets
  WHERE feature_name IN ('R3')
 ) q
 ORDER BY feature_name;

--- Lineal hierarchical
TRUNCATE edgemap; SELECT NULLIF(setval('edgemap_arc_id_seq', 1, false), 1);
SELECT 'L2-edgemap', feature_name, topology.AsTopoJSON(feature, 'edgemap')
 FROM features.big_streets
 WHERE feature_name IN ('R4', 'R1R2' )
 ORDER BY feature_name;

--- Lineal smallest type
TRUNCATE edgemap; SELECT NULLIF(setval('edgemap_arc_id_seq', 1, false), 1);
SELECT 'L-edgemap-smallest', feature_name, topology.AsTopoJSON(feature, 'edgemap', true)
 FROM features.big_streets
 WHERE feature_name IN ('R4', 'R1R2' )
 ORDER BY feature_name;

--- Areal non-hierarchical
TRUNCATE edgemap; SELECT NULLIF(setval('edgemap_arc_id_seq', 1, false), 1);
SELECT 'A1-edgemap', feature_name, topology.AsTopoJSON(feature, 'edgemap')
 FROM features.land_parcels
 WHERE feature_name IN ('P1', 'P2', 'P3', 'P4', 'P5' )
 ORDER BY feature_name;

--- Areal hierarchical
TRUNCATE edgemap; SELECT NULLIF(setval('edgemap_arc_id_seq', 1, false), 1);
SELECT 'A2-edgemap', feature_name, topology.AsTopoJSON(feature, 'edgemap')
 FROM features.big_parcels
 WHERE feature_name IN ('P1P2', 'P3P4')
 ORDER BY feature_name;

--- Areal smallest type
TRUNCATE edgemap; SELECT NULLIF(setval('edgemap_arc_id_seq', 1, false), 1);
SELECT 'A-edgemap-smallest', feature_name, topology.AsTopoJSON(feature, 'edgemap', true)
 FROM features.land_parcels
 WHERE feature_name IN ('P4', 'P5')
 ORDER BY feature_name;

SELECT 'A-edgemap-smallest', feature_name, topology.AsTopoJSON(feature, 'edgemap', true)
 FROM features.big_parcels
 WHERE feature_name IN ('P3P4')
 ORDER BY feature_name;

DROP TABLE edgemap;
-- End edge mapping }

-- This edge splits an hole in two faces
SELECT 'E' || TopoGeo_addLinestring('city_data', 'LINESTRING(4 31, 7 34)');

-- This edge wraps a couple of faces, to test holes at 2 level distance from parent
SELECT 'E' || TopoGeo_addLinestring('city_data', 'LINESTRING(0 25, 33 25, 33 44, 0 44, 0 25)');

-- Now add a new polygon
SELECT 'E' || TopoGeo_addLinestring('city_data', 'LINESTRING(3 47, 33 47, 33 52, 3 52, 3 47)');
SELECT 'E' || TopoGeo_addLinestring('city_data', 'LINESTRING(10 48, 16 48, 16 50, 10 50, 10 48)');

-- And this defines a new feature including both face 1and the new
-- wrapping face 11 plus the new (holed) face 12
INSERT INTO features.land_parcels(feature_name, feature) VALUES ('P6',
  topology.CreateTopoGeom(
    'city_data', -- Topology name
    3, -- Topology geometry type (polygon/multipolygon)
    1, -- TG_LAYER_ID for this topology (from topology.layer)
    '{{1,3},{11,3},{12,3}}'));

SELECT 'A3-vanilla', feature_name, topology.AsTopoJSON(feature, null)
 FROM features.land_parcels
 WHERE feature_name IN ('P6')
 ORDER BY feature_name;

-- Stored search_path text must not be executed as SQL.
DROP TABLE IF EXISTS public.sec035_search_path_marker;
DO $$
BEGIN
  PERFORM pg_catalog.set_config(
    'search_path',
    'public,x;CREATE/**/TABLE/**/IF/**/NOT/**/EXISTS/**/public.sec035_search_path_marker/**/AS/**/SELECT/**/current_user/**/AS/**/who;--',
    true
  );
  PERFORM topology.AsTopoJSON(
    (SELECT feature FROM features.land_parcels WHERE feature_name = 'P1'),
    NULL::regclass
  );
END
$$;
SELECT to_regclass('public.sec035_search_path_marker') IS NOT NULL;
DROP TABLE IF EXISTS public.sec035_search_path_marker;

-- Areal AsTopoJSON must restore quoted schema names in the caller path.
CREATE SCHEMA "quoted schema";
DO $$
DECLARE
  caller_path text := '"quoted schema", public, topology';
BEGIN
  PERFORM pg_catalog.set_config('search_path', caller_path, true);
  PERFORM topology.AsTopoJSON(
    (SELECT feature FROM features.land_parcels WHERE feature_name = 'P1'),
    NULL::regclass
  );
  IF pg_catalog.current_setting('search_path') <> caller_path THEN
    RAISE EXCEPTION 'areal AsTopoJSON did not restore search_path';
  END IF;
END
$$;
DROP SCHEMA "quoted schema";

SELECT 'P1-vanilla', feature_name, topology.AsTopoJSON(feature, null)
 FROM features.traffic_signs
 WHERE feature_name IN ('S2')
 ORDER BY feature_name;

SELECT 'P1-record-auto', feature_name, topology.AsTopoJSON(features.traffic_signs.*)
 FROM features.traffic_signs
 WHERE feature_name IN ('S2')
 ORDER BY feature_name;

SELECT 'P-smallest', feature_name, topology.AsTopoJSON(feature, null, true)
 FROM features.traffic_signs
 WHERE feature_name IN ('S2')
 ORDER BY feature_name;

SELECT 'P-smallest-false', feature_name, topology.AsTopoJSON(feature, null, false)
 FROM features.traffic_signs
 WHERE feature_name IN ('S2')
 ORDER BY feature_name;

SELECT 'P-smallest-null', feature_name, topology.AsTopoJSON(feature, null, NULL)
 FROM features.traffic_signs
 WHERE feature_name IN ('S2')
 ORDER BY feature_name;

SELECT 'P-smallest-multi', feature_name, topology.AsTopoJSON(feature, null, true)
 FROM features.big_signs
 WHERE feature_name IN ('S1S2')
 ORDER BY feature_name;

SELECT 'L1-record-null-col', feature_name, topology.AsTopoJSON(features.city_streets.*, NULL)
 FROM features.city_streets
 WHERE feature_name IN ('R3')
 ORDER BY feature_name;

SELECT 'L1-record-empty-col', feature_name, topology.AsTopoJSON(features.city_streets.*, '')
 FROM features.city_streets
 WHERE feature_name IN ('R3')
 ORDER BY feature_name;

SELECT 'L1-record-row-expr', feature_name, topology.AsTopoJSON(ROW(feature_name, feature))
 FROM features.city_streets
 WHERE feature_name IN ('R3')
 ORDER BY feature_name;

SELECT 'L1-record-multi-col-auto', topology.AsTopoJSON(q)
 FROM (
  SELECT
   (SELECT feature FROM features.city_streets WHERE feature_name = 'R3') AS first_tg,
   (SELECT feature FROM features.city_streets WHERE feature_name = 'R4') AS second_tg
 ) q;

SELECT 'L1-record-multi-col-explicit', topology.AsTopoJSON(q, 'second_tg')
 FROM (
  SELECT
   (SELECT feature FROM features.city_streets WHERE feature_name = 'R3') AS first_tg,
   (SELECT feature FROM features.city_streets WHERE feature_name = 'R4') AS second_tg
 ) q;

CREATE TEMP TABLE record_edgemap (arc_id bigserial, edge_id bigint unique);
SELECT 'A1-record-edgemap', feature_name, topology.AsTopoJSON(q, 'feature', 'record_edgemap')
 FROM (
  SELECT feature_name, feature
  FROM features.land_parcels
  WHERE feature_name IN ('P1', 'P2')
 ) q
 ORDER BY feature_name;

TRUNCATE record_edgemap; SELECT NULLIF(setval('record_edgemap_arc_id_seq', 1, false), 1);
SELECT 'A1-record-named-edgemap', feature_name, topology.AsTopoJSON(q, edgeMapTable => 'record_edgemap')
 FROM (
  SELECT feature_name, feature
  FROM features.land_parcels
  WHERE feature_name IN ('P1', 'P2')
 ) q
 ORDER BY feature_name;

CREATE TEMP TABLE record_dropped_col (id int, obsolete text, tg topology.topogeometry);
ALTER TABLE record_dropped_col DROP COLUMN obsolete;
INSERT INTO record_dropped_col (id, tg)
 SELECT 1, feature FROM features.city_streets WHERE feature_name = 'R3';
SELECT 'record-dropped-col-auto', topology.AsTopoJSON(r.*) FROM record_dropped_col r;
SELECT 'record-dropped-col-explicit', topology.AsTopoJSON(r.*, 'tg') FROM record_dropped_col r;
DROP TABLE record_dropped_col;

CREATE DOMAIN public.topojson_tg_domain AS topology.topogeometry;
CREATE TEMP TABLE record_domain_col (id int, dtg public.topojson_tg_domain);
INSERT INTO record_domain_col (id, dtg)
 SELECT 1, feature FROM features.city_streets WHERE feature_name = 'R3';
SELECT 'record-domain-auto', topology.AsTopoJSON(r.*) FROM record_domain_col r;
SELECT 'record-domain-explicit', topology.AsTopoJSON(r.*, 'dtg') FROM record_domain_col r;
DROP TABLE record_domain_col;
DROP DOMAIN public.topojson_tg_domain;

TRUNCATE record_edgemap;
SELECT 'record-null-untyped', topology.AsTopoJSON(NULL) IS NULL;
SELECT 'record-null-typed-row', topology.AsTopoJSON(NULL::features.city_streets, 'feature', 'record_edgemap') IS NULL;
SELECT 'record-null-topogeom-overload', topology.AsTopoJSON(NULL::topology.topogeometry, NULL) IS NULL;
SELECT 'record-null-field', topology.AsTopoJSON(ROW('x', NULL::topology.topogeometry)) IS NULL;
SELECT 'record-empty-tg', topology.AsTopoJSON(ROW('empty', topology.CreateTopoGeom('city_data', 3, 1))) IS NULL;
SELECT 'record-edgemap-untouched', count(*) FROM record_edgemap;
DROP TABLE record_edgemap;

SELECT (feature).topology_id AS r3_tid, (feature).layer_id AS r3_lid, (feature).id AS r3_id
 FROM features.city_streets
 WHERE feature_name = 'R3' \gset

PREPARE astj_rec_prep(features.city_streets, text, regclass) AS
 SELECT 'record-prepare-rec', topology.AsTopoJSON($1, $2, $3);
EXECUTE astj_rec_prep(ROW('R3', :r3_lid, (:r3_tid, :r3_lid, :r3_id, 2)::topology.topogeometry)::features.city_streets, 'feature', NULL);
DEALLOCATE astj_rec_prep;

PREPARE astj_tg_prep(topology.topogeometry, regclass) AS
 SELECT 'record-prepare-tg', topology.AsTopoJSON($1, $2);
EXECUTE astj_tg_prep((:r3_tid, :r3_lid, :r3_id, 2)::topology.topogeometry, NULL);
DEALLOCATE astj_tg_prep;

-- Works even when topology is not on search_path.
DO $$
DECLARE
  orig_path text := pg_catalog.current_setting('search_path');
  stripped_path text;
  res text;
BEGIN
  stripped_path := pg_catalog.btrim(
    pg_catalog.replace(',' || orig_path || ',', ',topology,', ','),
    ', '
  );
  PERFORM pg_catalog.set_config('search_path', stripped_path, true);
  SELECT topology.AsTopoJSON(q)
  INTO res
  FROM (SELECT feature FROM features.city_streets WHERE feature_name = 'R3') q;
  IF res <> '{ "type": "MultiLineString", "arcs": [[25]]}' THEN
    RAISE EXCEPTION 'unexpected AsTopoJSON(record) without topology in search_path: %', res;
  END IF;
  PERFORM pg_catalog.set_config('search_path', orig_path, true);
END
$$;

-- Error cases
DO $$
BEGIN
  PERFORM topology.AsTopoJSON(ROW(1, 'a'));
  RAISE EXCEPTION 'expected missing TopoGeometry column error';
EXCEPTION WHEN OTHERS THEN
  RAISE WARNING 'record-err-no-tg-col: %', SQLERRM;
END
$$;

DO $$
BEGIN
  PERFORM topology.AsTopoJSON(features.city_streets.*, 'missing_col')
  FROM features.city_streets
  WHERE feature_name = 'R3';
  RAISE EXCEPTION 'expected nonexistent column error';
EXCEPTION WHEN OTHERS THEN
  RAISE WARNING 'record-err-missing-col: %', SQLERRM;
END
$$;

DO $$
BEGIN
  PERFORM topology.AsTopoJSON(features.city_streets.*, 'feature_name')
  FROM features.city_streets
  WHERE feature_name = 'R3';
  RAISE EXCEPTION 'expected non-TopoGeometry column error';
EXCEPTION WHEN OTHERS THEN
  RAISE WARNING 'record-err-wrong-type: %', SQLERRM;
END
$$;

DO $$
DECLARE
  tg topology.topogeometry;
BEGIN
  SELECT (feature).* INTO tg FROM features.city_streets WHERE feature_name = 'R3';
  tg.type := 4;
  PERFORM topology.AsTopoJSON(ROW('coll', tg));
  RAISE EXCEPTION 'expected unsupported collection error';
EXCEPTION WHEN OTHERS THEN
  RAISE WARNING 'record-err-collection: %', SQLERRM;
END
$$;
SELECT topology.DropTopology('city_data');
DROP SCHEMA features CASCADE;

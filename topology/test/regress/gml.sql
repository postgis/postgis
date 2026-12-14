set client_min_messages to WARNING;

\i :top_builddir/topology/test/load_topology-4326.sql
\i ../load_features.sql
\i ../more_features.sql
\i ../hierarchy.sql

--- Puntual single element {

-- Output simple puntual features (composed by single topo-element)
SELECT feature_name||'-vanilla', topology.AsGML(feature)
 FROM features.traffic_signs
 WHERE feature_name IN ('S1', 'S2', 'S3', 'S4' )
 ORDER BY feature_name;

-- The default EPSG URN puts latitude first. The short identifier
-- preserves the node's X/Y coordinates.
SELECT feature_name||'-short', topology.AsGML(feature, '', 15, 0)
 FROM features.traffic_signs
 WHERE feature_name = 'S1';

-- Output again but with no prefix
SELECT feature_name||'-noprefix', topology.AsGML(feature, '')
 FROM features.traffic_signs
 WHERE feature_name IN ('S1', 'S2', 'S3', 'S4' )
 ORDER BY feature_name;

-- Output again with custom prefix
SELECT feature_name||'-customprefix', topology.AsGML(feature, 'cstm')
 FROM features.traffic_signs
 WHERE feature_name IN ('S1', 'S2', 'S3', 'S4' )
 ORDER BY feature_name;

-- Again with no prefix, no srsDimension (opt+=2)
-- and swapped lat/lon (opt+=16) and short CRS
SELECT feature_name||'-latlon', topology.AsGML(feature, '', 15, 18)
 FROM features.traffic_signs
 WHERE feature_name IN ('S4');

--- } Puntual single-element

--- Puntual multi element {

SELECT feature_name||'-noprefix', topology.AsGML(feature, '')
 FROM features.traffic_signs
 WHERE feature_name IN ('N1N2N3');

--- } Puntual multi-element

--- Lineal single element {

-- Output simple lineal features (composed by single topo element)
SELECT feature_name||'-vanilla', topology.AsGML(feature)
 FROM features.city_streets
 WHERE feature_name IN ('R3', 'R4' )
 ORDER BY feature_name;

-- Output again but with no prefix
SELECT feature_name||'-noprefix', topology.AsGML(feature, '')
 FROM features.city_streets
 WHERE feature_name IN ('R3', 'R4' )
 ORDER BY feature_name;

-- Output again with custom prefix
SELECT feature_name||'-customprefix', topology.AsGML(feature, 'cstm')
 FROM features.city_streets
 WHERE feature_name IN ('R3', 'R4' )
 ORDER BY feature_name;

--- } Lineal single-element

--- Lineal multi-element  {

-- Output simple lineal features (composed by single topo element)
SELECT feature_name||'-vanilla', topology.AsGML(feature)
 FROM features.city_streets
 WHERE feature_name IN ('R1', 'R2' )
 ORDER BY feature_name;

-- Output again but with no prefix
SELECT feature_name||'-noprefix', topology.AsGML(feature, '')
 FROM features.city_streets
 WHERE feature_name IN ('R1', 'R2' )
 ORDER BY feature_name;

-- Output again with custom prefix
SELECT feature_name||'-customprefix', topology.AsGML(feature, 'cstm')
 FROM features.city_streets
 WHERE feature_name IN ('R1', 'R2' )
 ORDER BY feature_name;

--- } Lineal multi-element

--- Areal single-element {

-- Output simple lineal features (composed by single topo element)
SELECT feature_name||'-vanilla', topology.AsGML(feature)
 FROM features.land_parcels
 WHERE feature_name IN ('P4', 'P5' )
 ORDER BY feature_name;

-- Output again but with no prefix
SELECT feature_name||'-noprefix', topology.AsGML(feature, '')
 FROM features.land_parcels WHERE feature_name IN ('P4', 'P5')
 ORDER BY feature_name;

-- Output again with custom prefix
SELECT feature_name||'-customprefix', topology.AsGML(feature, 'cstm')
 FROM features.land_parcels WHERE feature_name IN ('P4', 'P5')
 ORDER BY feature_name;

--- } Areal single-element

--- Areal multi-element {

-- Output simple lineal features (composed by single topo element)
SELECT feature_name||'-vanilla', topology.AsGML(feature)
 FROM features.land_parcels
 WHERE feature_name IN ('P1', 'P2', 'P3' )
 ORDER BY feature_name;

-- Output again but with no prefix
SELECT feature_name||'-noprefix', topology.AsGML(feature, '')
 FROM features.land_parcels
 WHERE feature_name IN ('P1', 'P2', 'P3' )
 ORDER BY feature_name;

-- Output again with custom prefix
SELECT feature_name||'-customprefix', topology.AsGML(feature, 'cstm')
 FROM features.land_parcels
 WHERE feature_name IN ('P1', 'P2', 'P3' )
 ORDER BY feature_name;

--- } Areal multi-element

--- { Visited table bookkeeping

CREATE TABLE visited (element_type int, element_id int);

-- R2 visits E4,E5
--           N5,N6,N7
SELECT feature_name||'-visited', topology.AsGML(feature,
       '', 15, 2, 'visited'::regclass) FROM features.city_streets
       WHERE feature_name IN ('R2')
       ORDER BY feature_name;

-- S1 visits N14
-- S3 visits (N6)
SELECT feature_name||'-visited', topology.AsGML(feature,
       '', 15, 2, 'visited'::regclass) FROM features.traffic_signs
       WHERE feature_name IN ('S1', 'S3')
       ORDER BY feature_name;

-- R1 visits E9,E10,
--           N13,(N14),N15
SELECT feature_name||'-visited', topology.AsGML(feature,
       '', 15, 2, 'visited'::regclass) FROM features.city_streets
       WHERE feature_name IN ('R1');

-- N1N6N14 visits N1,(N6),(N14)
SELECT feature_name||'-visited', topology.AsGML(feature,
       '', 15, 2, 'visited'::regclass) FROM features.traffic_signs
       WHERE feature_name IN ('N1N6N14')
       ORDER BY feature_name;

-- P1 visits F3,F6
--           F3-> E6,E19,(E9),E21
--           F6-> (E9),E20,E12,E22
--           E6-> N16,N17
--           E19-> (N14),(N17) # N14 visited by S1-visited, N17 by E6 above
--           E21-> (N15),(N16) # N15 visited by R1-visited, N16 by E6 above
--           E20-> N9,(N14) # N14 visited by S1-visited
--           E12-> N8,(N9) # N9 visited by E20 above
--           E22-> (N8),(N15) # N8 visited above, N15 by R1-visited
--
-- P2 visits F4,F7
--           F4-> E7,E17,(E10),(E19) # E10 by R1-visited, E19 by P1-visited
--           F7-> (E10),E18,E13,(E20) # E10 by R1-visited, E20 by P1-visited
--           E7-> (N17),N18 # N17 visited by P1-visited.E6
--           E17-> (N13),(N18) # N13 by R1-visited, N18 by E7 above
--           E18-> N10,(N13) # N13 by R1-visited
--           E13-> (N9),(N10) # N9 visited by P1-visited.E20, N10 above
--
SELECT feature_name||'-visited', topology.AsGML(feature,
       '', 15, 2, 'visited'::regclass) FROM features.land_parcels
        WHERE feature_name IN ('P1', 'P2')
        ORDER BY feature_name;

-- F3F4 visits (F3),(F4)
SELECT feature_name||'-visited', topology.AsGML(feature,
       '', 15, 2, 'visited'::regclass) FROM features.land_parcels
       WHERE feature_name IN ('F3F4')
       ORDER BY feature_name DESC;

-- E7E8 visits: (E7),E8
--              (N17),(N18),N19
SELECT feature_name||'-visited', topology.AsGML(feature,
       '', 15, 2, 'visited'::regclass) FROM features.city_streets
       WHERE feature_name IN ('E7E8');

-- Test custom identifier prefix
-- P3 visits (E18),(E17),(E8),E15,E16,E14
--           (N10),(N13),(N18),N19,N12,N11
SELECT feature_name||'-visited-idprefix', topology.AsGML(feature,
       '', 15, 2, 'visited'::regclass, 'cd-') FROM features.land_parcels
       WHERE feature_name IN ('P3');

--- } Visited table bookkeeping

--- { Collection TopoGeometry

CREATE TABLE features.mixed_features (
	feature_name varchar primary key
);

SELECT NULL FROM topology.AddTopoGeometryColumn(
	'city_data',
	'features',
	'mixed_features',
	'feature',
	'COLLECTION'
);

INSERT INTO features.mixed_features(feature_name, feature)
VALUES (
	'N14E9',
	topology.CreateTopoGeom(
		'city_data',
		4,
		(SELECT layer_id FROM topology.layer WHERE table_name = 'mixed_features'),
		'{{14,1},{9,2}}'
	)
	), (
	'N14E14',
	topology.CreateTopoGeom(
		'city_data',
		4,
		(SELECT layer_id FROM topology.layer WHERE table_name = 'mixed_features'),
		'{{14,1},{14,2}}'
	)
);

CREATE TABLE features.big_mixed_features (
	feature_name varchar primary key
);

SELECT NULL FROM topology.AddTopoGeometryColumn(
	'city_data',
	'features',
	'big_mixed_features',
	'feature',
	'COLLECTION',
	(SELECT layer_id FROM topology.layer WHERE table_name = 'mixed_features')
);

INSERT INTO features.big_mixed_features(feature_name, feature)
VALUES (
	'N14E9-big',
	topology.CreateTopoGeom(
		'city_data',
		4,
		(SELECT layer_id FROM topology.layer WHERE table_name = 'big_mixed_features'),
		(SELECT topoelementarray_agg(ARRAY[id(feature), layer_id(feature)])
		 FROM features.mixed_features
		 WHERE feature_name = 'N14E9')
	)
);

SELECT feature_name||'-collection', topology.AsGML(feature, '', 15, 2, NULL, 'tc-')
 FROM features.mixed_features
 WHERE feature_name = 'N14E9';

SELECT feature_name||'-hier-collection', topology.AsGML(feature, '', 15, 2, NULL, 'tc-')
 FROM features.big_mixed_features
 WHERE feature_name = 'N14E9-big';

CREATE TABLE visited_collection (element_type int, element_id int);

SELECT feature_name||'-collection-visited', topology.AsGML(
	feature, '', 15, 2, 'visited_collection'::regclass, 'tc-')
 FROM features.mixed_features
 WHERE feature_name = 'N14E9';

SELECT feature_name||'-collection-revisited', topology.AsGML(
	feature, '', 15, 2, 'visited_collection'::regclass, 'tc-')
 FROM features.mixed_features
 WHERE feature_name = 'N14E9';

SELECT feature_name||'-same-id-rendered', topology.AsGML(
	feature, '', 15, 2, 'visited_collection'::regclass, 'tc-') IS NOT NULL
 FROM features.mixed_features
 WHERE feature_name = 'N14E14';

SELECT 'N14E14-same-id-visited-count', count(*)
 FROM visited_collection
 WHERE element_id = 14;

-- Default gml prefix, custom prefix, options=18 with NULL idprefix/gmlver, GML2
SELECT feature_name||'-vanilla', topology.AsGML(feature)
 FROM features.mixed_features
 WHERE feature_name = 'N14E9';

SELECT feature_name||'-customprefix', topology.AsGML(feature, 'cstm')
 FROM features.mixed_features
 WHERE feature_name = 'N14E9';

SELECT feature_name||'-latlon-nullopt', topology.AsGML(feature, '', 15, 18, NULL, NULL, NULL)
 FROM features.mixed_features
 WHERE feature_name = 'N14E9';

SELECT feature_name||'-gml2', topology.AsGML(feature, '', 0, 2, NULL, '', 2)
 FROM features.mixed_features
 WHERE feature_name = 'N14E9';

-- Empty collection (normal, visited, and with empty search_path)
INSERT INTO features.mixed_features(feature_name, feature)
VALUES (
	'empty',
	topology.CreateTopoGeom(
		'city_data',
		4,
		(SELECT layer_id FROM topology.layer WHERE table_name = 'mixed_features')
	)
);

SELECT feature_name||'-collection', topology.AsGML(feature)
 FROM features.mixed_features
 WHERE feature_name = 'empty';

SELECT feature_name||'-collection-visited', topology.AsGML(feature, 'visited_collection'::regclass)
 FROM features.mixed_features
 WHERE feature_name = 'empty';

BEGIN;
SET LOCAL search_path = '';
SELECT feature_name||'-empty-search-path', topology.AsGML(feature)
 FROM features.mixed_features
 WHERE feature_name = 'empty';
COMMIT;

-- Mixed puntal + reversed lineal + areal collection and deduplication across shared primitives
INSERT INTO features.mixed_features(feature_name, feature)
VALUES (
	'N14E9F3',
	topology.CreateTopoGeom(
		'city_data',
		4,
		(SELECT layer_id FROM topology.layer WHERE table_name = 'mixed_features'),
		'{{14,1},{-9,2},{3,3}}'
	)
);

CREATE FUNCTION features.is_valid_topocomplex_xml(doc text)
RETURNS boolean AS $$
BEGIN
	PERFORM xmlparse(document doc);
	RETURN true;
EXCEPTION
	WHEN feature_not_supported THEN
		-- PostgreSQL built without --with-libxml rejects xmlparse() with 0A000.
		RETURN doc ~ '^<(?:gml:)?TopoComplex(?:[[:space:]]|>)' AND doc ~ '</(?:gml:)?TopoComplex>$';
END;
$$ LANGUAGE plpgsql;

SELECT feature_name||'-xml-valid',
 features.is_valid_topocomplex_xml(regexp_replace(
   topology.AsGML(feature),
   '^<gml:TopoComplex ',
   '<gml:TopoComplex xmlns:gml="http://www.opengis.net/gml" xmlns:xlink="http://www.w3.org/1999/xlink" '
 ))
 FROM features.mixed_features
 WHERE feature_name = 'N14E9F3';

CREATE TABLE visited_mixed (element_type int, element_id int);

SELECT feature_name||'-mixed-visited',
 topology.AsGML(feature, '', 15, 2, 'visited_mixed'::regclass, 'mx-')
 FROM features.mixed_features
 WHERE feature_name = 'N14E9F3';

SELECT feature_name||'-mixed-revisited',
 topology.AsGML(feature, '', 15, 2, 'visited_mixed'::regclass, 'mx-')
 FROM features.mixed_features
 WHERE feature_name = 'N14E9F3';

-- Hierarchical collection combining overlapping child collections
INSERT INTO features.big_mixed_features(feature_name, feature)
VALUES (
	'N14E9E14-big',
	topology.CreateTopoGeom(
		'city_data',
		4,
		(SELECT layer_id FROM topology.layer WHERE table_name = 'big_mixed_features'),
		(SELECT topoelementarray_agg(ARRAY[id(feature), layer_id(feature)])
		 FROM features.mixed_features
		 WHERE feature_name IN ('N14E9', 'N14E14'))
	)
);

SELECT feature_name||'-hier-shared',
 topology.AsGML(feature, '', 15, 2, NULL, 'tc-')
 FROM features.big_mixed_features
 WHERE feature_name = 'N14E9E14-big';

-- Same numeric ID across node and edge keeps node reference and full edge definition
CREATE TABLE visited_same_id (element_type int, element_id int);
INSERT INTO visited_same_id VALUES (1, 14);
SELECT 'N14E14-node-ref-edge-def',
 gml LIKE '%<topoPrimitiveMember xlink:href="#tc-N14" />%'
   AND gml LIKE '%<topoPrimitiveMember><Edge id="tc-E14">%'
 FROM (
   SELECT topology.AsGML(feature, '', 15, 2, 'visited_same_id'::regclass, 'tc-') AS gml
    FROM features.mixed_features
    WHERE feature_name = 'N14E14'
 ) q;

-- Restricted search_path without topology schema + NULL/invalid TopoGeometry + prepared query
BEGIN;
SELECT NULL FROM (
  SELECT pg_catalog.set_config('search_path', pg_catalog.quote_ident(n.nspname) || ', public', true)
  FROM pg_catalog.pg_type t
  JOIN pg_catalog.pg_namespace n ON n.oid = t.typnamespace
  WHERE t.oid = pg_catalog.to_regtype(:'schema' || 'geometry')
) s;
SELECT feature_name||'-restricted-search-path',
 features.is_valid_topocomplex_xml(regexp_replace(
   topology.AsGML(feature, '', 15, 2, NULL, 'sp-'),
   '^<TopoComplex ',
   '<TopoComplex xmlns:xlink="http://www.w3.org/1999/xlink" '
 ))
 FROM features.mixed_features
 WHERE feature_name = 'N14E9F3';
COMMIT;

SELECT 'null-topogeom', topology.AsGML(NULL::topology.TopoGeometry) IS NULL;
SELECT topology.AsGML((999999, 1, 1, 4)::topology.topogeometry);
SELECT topology.AsGML((NULL, 1, 1, 4)::topology.topogeometry);

PREPARE asgml_null (topology.TopoGeometry) AS
 SELECT 'prepared-null', topology.AsGML($1, '', 15, 2, NULL, 'pr-') IS NULL;
EXECUTE asgml_null(NULL);
DEALLOCATE asgml_null;

PREPARE asgml_collection (text) AS
 SELECT feature_name||'-prepared', topology.AsGML(feature, '', 15, 2, NULL, 'pr-')
  FROM features.mixed_features
  WHERE feature_name = $1;
EXECUTE asgml_collection('empty');
DEALLOCATE asgml_collection;

-- Quoted topology name
SELECT NULL FROM topology.CreateTopology('Mixed "Topo" 1', 4326);
CREATE TABLE features.quoted_mixed (feature_name text primary key);
SELECT NULL FROM topology.AddTopoGeometryColumn('Mixed "Topo" 1', 'features', 'quoted_mixed', 'feature', 'COLLECTION');
SELECT NULL FROM topology.TopoGeo_AddPolygon('Mixed "Topo" 1', 'SRID=4326;POLYGON((0 0, 10 0, 10 10, 0 10, 0 0))');
SELECT NULL FROM topology.TopoGeo_AddLineString('Mixed "Topo" 1', 'SRID=4326;LINESTRING(0 0, 10 0)');
SELECT NULL FROM topology.TopoGeo_AddPoint('Mixed "Topo" 1', 'SRID=4326;POINT(0 0)');
INSERT INTO features.quoted_mixed(feature_name, feature)
VALUES (
	'qt-mixed',
	topology.CreateTopoGeom('Mixed "Topo" 1', 4, 1, '{{1,1},{-1,2},{1,3}}')
);
SELECT feature_name||'-quoted-topo',
 features.is_valid_topocomplex_xml(regexp_replace(
   topology.AsGML(feature, '', 15, 2, NULL, 'qt-'),
   '^<TopoComplex ',
   '<TopoComplex xmlns:xlink="http://www.w3.org/1999/xlink" '
 ))
 FROM features.quoted_mixed
 WHERE feature_name = 'qt-mixed';
SELECT topology.DropTopology('Mixed "Topo" 1');

DROP TABLE visited_mixed;
DROP TABLE visited_same_id;

--- } Collection TopoGeometry

--- { GML2 output

-- Output in GML2
SELECT feature_name||'-gml2' as name, topology.AsGML(feature,'',0,2,NULL,'',2)
 FROM features.city_streets
 WHERE feature_name IN ('R1', 'R2', 'R3', 'R4' )
UNION
SELECT feature_name||'-gml2', topology.AsGML(feature,'',0,2,NULL,'',2)
 FROM features.traffic_signs
 WHERE feature_name IN ('S1', 'S2', 'S3', 'S4' )
ORDER BY name;

--- } GML2 output

SELECT topology.DropTopology('city_data');
DROP SCHEMA features CASCADE;
DROP TABLE visited;
DROP TABLE visited_collection;

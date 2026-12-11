set client_min_messages to WARNING;

\i :regdir/../topology/test/legacy_predicate_setup.sql

-- Detect interior intersections between topogeometries.

SELECT 'INTERIORS INTERSECT' as operation;

SELECT a.feature_name, b.feature_name FROM
	features.traffic_signs a, features.land_parcels b
	WHERE topology.InteriorsIntersect(a.feature, b.feature)
	ORDER BY a.feature_name, b.feature_name;

SELECT a.feature_name, b.feature_name FROM
	features.city_streets a, features.land_parcels b
	WHERE topology.InteriorsIntersect(a.feature, b.feature)
	ORDER BY a.feature_name, b.feature_name;

SELECT 'POLY/POLY TOUCH ONLY' as operation;

SELECT a.feature_name, b.feature_name FROM
	features.land_parcels a, features.land_parcels b
	WHERE a.fid < b.fid
	  AND topology.intersects(a.feature, b.feature)
	  AND NOT topology.InteriorsIntersect(a.feature, b.feature)
	ORDER BY a.feature_name, b.feature_name;

-- clean up
SELECT topology.DropTopology('city_data');
DROP SCHEMA features CASCADE;

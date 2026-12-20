
-- some transform() regression
-- prime spatial_ref_sys table with two projections
--- EPSG 100001 : WGS 84 / UTM zone 33N
INSERT INTO "spatial_ref_sys" ("srid","auth_name","auth_srid","srtext","proj4text") VALUES (100001,'EPSG',100001,'PROJCS["WGS 84 / UTM zone 33N",GEOGCS["WGS 84",DATUM["WGS_1984",SPHEROID["WGS 84",6378137,298.257223563,AUTHORITY["EPSG","7030"]],AUTHORITY["EPSG","6326"]],PRIMEM["Greenwich",0,AUTHORITY["EPSG","8901"]],UNIT["degree",0.01745329251994328,AUTHORITY["EPSG","9122"]],AUTHORITY["EPSG","1000002"]],PROJECTION["Transverse_Mercator"],PARAMETER["latitude_of_origin",0],PARAMETER["central_meridian",15],PARAMETER["scale_factor",0.9996],PARAMETER["false_easting",500000],PARAMETER["false_northing",0],UNIT["metre",1,AUTHORITY["EPSG","9001"]],AUTHORITY["EPSG","100001"]]','+proj=utm +zone=33 +ellps=WGS84 +datum=WGS84 +units=m +no_defs ');
--- EPSG 100002 : WGS 84
INSERT INTO "spatial_ref_sys" ("srid","auth_name","auth_srid","srtext","proj4text") VALUES (100002,'EPSG',100002,'GEOGCS["WGS 84",DATUM["WGS_1984",SPHEROID["WGS 84",6378137,298.257223563,AUTHORITY["EPSG","7030"]],AUTHORITY["EPSG","6326"]],PRIMEM["Greenwich",0,AUTHORITY["EPSG","8901"]],UNIT["degree",0.01745329251994328,AUTHORITY["EPSG","9122"]],AUTHORITY["EPSG","100002"]]','+proj=longlat +ellps=WGS84 +datum=WGS84 +no_defs ');

--- test #1: a simple projection
SELECT 1,ST_AsEWKT(ST_SnapToGrid(ST_transform(ST_GeomFromEWKT('SRID=100002;POINT(16 48)'),100001),10));

--- test #2: same in 3D
SELECT 2,ST_AsEWKT(ST_SnapToGrid(ST_transform(ST_GeomFromEWKT('SRID=100002;POINT(16 48 171)'),100001),10));

--- test #3: same in 4D
SELECT 3,ST_AsEWKT(ST_SnapToGrid(ST_transform(ST_GeomFromEWKT('SRID=100002;POINT(16 48 171 -500)'),100001),10));

--- test #4: LINESTRING projection, 2 points
SELECT 4,ST_AsEWKT(ST_SnapToGrid(ST_transform(ST_GeomFromEWKT('SRID=100002;LINESTRING(16 48, 16 49)'),100001),10));

--- test #5: LINESTRING projection, 2 points, 4D
SELECT 5,ST_AsEWKT(ST_SnapToGrid(ST_transform(ST_GeomFromEWKT('SRID=100002;LINESTRING(16 48 0 0, 16 49 0 0)'),100001),10));

DELETE FROM spatial_ref_sys WHERE srid in (100001, 100002);

-- WKT2 definitions for custom CRS are not limited to 2048 characters.
INSERT INTO spatial_ref_sys (srid, srtext) VALUES
(998998, 'GEOGCRS["WGS 84",ENSEMBLE["World Geodetic System 1984 ensemble",MEMBER["World Geodetic System 1984 (Transit)"],MEMBER["World Geodetic System 1984 (G730)"],MEMBER["World Geodetic System 1984 (G873)"],MEMBER["World Geodetic System 1984 (G1150)"],MEMBER["World Geodetic System 1984 (G1674)"],MEMBER["World Geodetic System 1984 (G1762)"],MEMBER["World Geodetic System 1984 (G2139)"],MEMBER["World Geodetic System 1984 (G2296)"],ELLIPSOID["WGS 84",6378137,298.257223563,LENGTHUNIT["metre",1]],ENSEMBLEACCURACY[2.0]],PRIMEM["Greenwich",0,ANGLEUNIT["degree",0.0174532925199433]],CS[ellipsoidal,2],AXIS["geodetic latitude (Lat)",north,ORDER[1],ANGLEUNIT["degree",0.0174532925199433]],AXIS["geodetic longitude (Lon)",east,ORDER[2],ANGLEUNIT["degree",0.0174532925199433]],USAGE[SCOPE["Horizontal component of 3D system."],AREA["World."],BBOX[-90,-180,90,180]],ID["POSTGIS",998998]]' || repeat(' ', 2049));
SELECT 'WKT2 storage', length(srtext) > 2048, pg_typeof(srtext) FROM spatial_ref_sys WHERE srid = 998998;
SELECT 'WKT2 transform', ST_SRID(ST_Transform(ST_SetSRID(ST_Point(-3, 40), 998998), 3857));
DELETE FROM spatial_ref_sys WHERE srid = 998998;

SELECT 'M1', ST_AsText(ST_SnapToGrid(st_transform('SRID=4326;POINT(-20 -20)'::geometry, 3857),1));
SELECT 'M2', ST_AsText(ST_SnapToGrid(st_transform('SRID=4326;POINT(-20 -21.5)'::geometry, 3857),1));
SELECT 'M3', ST_AsText(ST_SnapToGrid(st_transform('SRID=4326;POINT(-30 -21.5)'::geometry, 3857),1));
SELECT 'M4', ST_AsText(ST_SnapToGrid(st_transform('SRID=4326;POINT(-72.345 41.3)'::geometry, 3857),1));
SELECT 'M5', ST_AsText(ST_SnapToGrid(st_transform('SRID=4326;POINT(71.999 -42.5)'::geometry, 3857),1));

-- Empty bounds must not dereference a missing bounding box.
DO $$
BEGIN
	PERFORM * FROM postgis_srs_search('POINT EMPTY'::geometry, 'EPSG');
	RAISE EXCEPTION 'empty bounds were accepted';
EXCEPTION WHEN OTHERS THEN
	IF SQLERRM != 'postgis_srs_search: cannot search with an empty bounds geometry' THEN
		RAISE;
	END IF;
	RAISE NOTICE 'empty bounds rejected';
END
$$;

-- Geography overload and text disambiguation wrapper.
SELECT 'srs_search_geog_eq_geom',
	(SELECT array_agg(ROW(auth_name, auth_srid)) FROM postgis_srs_search('SRID=4326;LINESTRING(-90 30,-91 31)'::geography)) =
	(SELECT array_agg(ROW(auth_name, auth_srid)) FROM postgis_srs_search('SRID=4326;LINESTRING(-90 30,-91 31)'::geometry));

SELECT 'srs_search_text_eq_geom',
	(SELECT array_agg(ROW(auth_name, auth_srid)) FROM postgis_srs_search('SRID=4326;LINESTRING(-90 30,-91 31)')) =
	(SELECT array_agg(ROW(auth_name, auth_srid)) FROM postgis_srs_search('SRID=4326;LINESTRING(-90 30,-91 31)'::geometry)),
	(SELECT array_agg(ROW(auth_name, auth_srid)) FROM postgis_srs_search('SRID=4326;LINESTRING(-90 30,-91 31)', authname => 'EPSG')) =
	(SELECT array_agg(ROW(auth_name, auth_srid)) FROM postgis_srs_search('SRID=4326;LINESTRING(-90 30,-91 31)'::geometry)),
	(SELECT array_agg(ROW(auth_name, auth_srid)) FROM postgis_srs_search('SRID=4326;LINESTRING(-90 30,-91 31)'::geography, authname => 'EPSG')) =
	(SELECT array_agg(ROW(auth_name, auth_srid)) FROM postgis_srs_search('SRID=4326;LINESTRING(-90 30,-91 31)'::geometry));

-- Returned CRSs are ordered by area of use, smallest to largest.
WITH search AS (
	SELECT row_number() OVER () AS rn,
		(ST_Y(point_ne) - ST_Y(point_sw)) *
			CASE
				WHEN ST_X(point_ne) < ST_X(point_sw) THEN 360.0 - (ST_X(point_sw) - ST_X(point_ne))
				ELSE ST_X(point_ne) - ST_X(point_sw)
			END AS area
	FROM postgis_srs_search('SRID=4326;LINESTRING(-90 30,-91 31)'::geography)
),
ordered AS (
	SELECT area, lag(area) OVER (ORDER BY rn) AS prev_area
	FROM search
)
SELECT 'srs_search_area_order',
	count(*) >= 2,
	count(DISTINCT area) >= 2,
	bool_and(prev_area IS NULL OR area >= prev_area)
FROM ordered;

DO $$
BEGIN
	PERFORM * FROM postgis_srs_search('POINT EMPTY'::geography, 'EPSG');
	RAISE EXCEPTION 'empty geography bounds were accepted';
EXCEPTION WHEN OTHERS THEN
	IF SQLERRM != 'postgis_srs_search: cannot search with an empty bounds geometry' THEN
		RAISE;
	END IF;
	RAISE NOTICE 'empty geography bounds rejected';
END
$$;

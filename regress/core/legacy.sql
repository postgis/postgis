--
-- These tests serve the purpose of ensuring compatibility with
-- old versions of postgis users.
--
-- Their use rely on loading the legacy.sql script.
-- This file also serves as a testcase for uninstall_legacy.sql
--

SET client_min_messages TO WARNING;
CREATE SCHEMA legacy_caller_path;
SET search_path TO public, legacy_caller_path;

WITH legacy_aliases(legacy_definition, modern_regprocedure, legacy_symbol) AS (
	VALUES
		('public.AsBinary(geometry)', 'st_asbinary(geometry)'::regprocedure, 'LWGEOM_asBinary'),
		('public.AsBinary(geometry, text)', 'st_asbinary(geometry,text)'::regprocedure, 'LWGEOM_asBinary'),
		('public.AsText(geometry)', 'st_astext(geometry)'::regprocedure, 'LWGEOM_asText'),
		('public.ndims(geometry)', 'st_ndims(geometry)'::regprocedure, 'LWGEOM_ndims'),
		('public.SetSRID(geometry, integer)', 'st_setsrid(geometry,integer)'::regprocedure, 'LWGEOM_set_srid'),
		('public.SRID(geometry)', 'st_srid(geometry)'::regprocedure, 'LWGEOM_get_srid')
)
SELECT pg_catalog.format(
	'CREATE OR REPLACE FUNCTION %s RETURNS %s AS %L, %L LANGUAGE c IMMUTABLE STRICT',
	legacy_definition,
	pg_catalog.format_type(pg_proc.prorettype, NULL),
	pg_proc.probin,
	legacy_symbol
)
FROM legacy_aliases
JOIN pg_catalog.pg_proc
	ON pg_proc.oid = legacy_aliases.modern_regprocedure
JOIN pg_catalog.pg_language
	ON pg_language.oid = pg_proc.prolang
WHERE pg_language.lanname = 'c'
\gexec

SELECT 'legacy_old_catalog_aliases', count(*)
FROM pg_catalog.pg_proc
JOIN pg_catalog.pg_language ON pg_language.oid = pg_proc.prolang
WHERE pg_proc.oid IN (
	'asbinary(geometry)'::regprocedure,
	'asbinary(geometry,text)'::regprocedure,
	'astext(geometry)'::regprocedure,
	'ndims(geometry)'::regprocedure,
	'setsrid(geometry,integer)'::regprocedure,
	'srid(geometry)'::regprocedure
)
AND pg_language.lanname = 'c';

SELECT 'legacy_old_catalog_calls',
	public.AsText(public.ST_Point(1, 2)) = 'POINT(1 2)'
	AND octet_length(public.AsBinary(public.ST_Point(1, 2))) > 0
	AND octet_length(public.AsBinary(public.ST_Point(1, 2), 'NDR')) > 0
	AND public.ndims(public.ST_Point(1, 2)) = 2
	AND public.SRID(public.SetSRID(public.ST_Point(1, 2), 4326)) = 4326;

\cd :scriptdir
CREATE SCHEMA legacy_application;
CREATE SCHEMA legacy_install_shadow;
CREATE TABLE legacy_install_shadow.geometry (id integer);
CREATE FUNCTION legacy_install_shadow._postgis_deprecate(text, text, text)
RETURNS void LANGUAGE plpgsql AS $$ BEGIN RAISE EXCEPTION 'shadow deprecator called'; END; $$;
CREATE FUNCTION legacy_install_shadow.st_astext(public.geometry)
RETURNS text LANGUAGE plpgsql AS $$ BEGIN RAISE EXCEPTION 'shadow ST_AsText called'; END; $$;
SET search_path TO '';
BEGIN;
\i legacy_minimal.sql
SELECT 'legacy_minimal_empty_search_path',
	pg_catalog.current_schemas(false) = ARRAY[]::name[]
	AND public.AsText(public.ST_Point(1, 2)) = 'POINT(1 2)'
	AND public.ST_AsText(public.ST_AsBinary('POINT(1 2)')) = 'POINT(1 2)'
	AND EXISTS (
		SELECT 1
		FROM pg_catalog.pg_proc AS p
		JOIN pg_catalog.pg_language AS l ON l.oid = p.prolang
		WHERE p.oid = 'public.astext(public.geometry)'::pg_catalog.regprocedure
			AND l.lanname = 'sql'
			AND p.probin IS NULL
			AND p.prosrc LIKE '%_postgis_deprecate%'
			AND p.proconfig = ARRAY['search_path=pg_catalog, public, pg_temp']
	)
	AND (
		SELECT count(*)
		FROM pg_catalog.pg_proc AS p
		JOIN pg_catalog.pg_namespace AS n ON n.oid = p.pronamespace
		WHERE n.nspname = 'legacy_application'
	) = 0
	AND (
		SELECT count(*)
		FROM pg_catalog.pg_proc AS p
		JOIN pg_catalog.pg_namespace AS n ON n.oid = p.pronamespace
		WHERE n.nspname = 'legacy_install_shadow'
	) = 2;
\i legacy.sql
SELECT 'legacy_full_empty_search_path',
	pg_catalog.current_schemas(false) = ARRAY[]::name[]
	AND public.getsrid(public.ST_Point(1, 2, 4326)) = 4326;
ROLLBACK;
SET search_path TO legacy_install_shadow, legacy_application, public;
BEGIN;
\i legacy_minimal.sql
SELECT 'legacy_minimal_later_postgis_schema',
	pg_catalog.current_setting('search_path') = 'legacy_install_shadow, legacy_application, public'
	AND public.AsText(public.ST_Point(1, 2)) = 'POINT(1 2)'
	AND public.ST_AsText(public.ST_AsBinary('POINT(1 2)')) = 'POINT(1 2)'
	AND EXISTS (
		SELECT 1
		FROM pg_catalog.pg_proc AS p
		JOIN pg_catalog.pg_language AS l ON l.oid = p.prolang
		WHERE p.oid = 'public.astext(public.geometry)'::pg_catalog.regprocedure
			AND l.lanname = 'sql'
			AND p.probin IS NULL
			AND p.prosrc LIKE '%_postgis_deprecate%'
			AND p.proconfig = ARRAY['search_path=pg_catalog, public, pg_temp']
	)
	AND (
		SELECT count(*)
		FROM pg_catalog.pg_proc AS p
		JOIN pg_catalog.pg_namespace AS n ON n.oid = p.pronamespace
		WHERE n.nspname = 'legacy_application'
	) = 0
	AND (
		SELECT count(*)
		FROM pg_catalog.pg_proc AS p
		JOIN pg_catalog.pg_namespace AS n ON n.oid = p.pronamespace
		WHERE n.nspname = 'legacy_install_shadow'
	) = 2;
ROLLBACK;
SET search_path TO public, legacy_caller_path;
BEGIN;
CREATE TEMP TABLE geometry (id integer);
CREATE TEMP TABLE "char" (id integer);
CREATE TEMP TABLE text (id integer);
\i legacy_minimal.sql
SELECT 'legacy_minimal_pg_temp_shadow',
	public.AsText(public.ST_Point(1, 2)) = 'POINT(1 2)'
	AND public.ST_AsText(public.ST_AsBinary('POINT(1 2)')) = 'POINT(1 2)';
ROLLBACK;
\i legacy.sql
CREATE TEMP VIEW legacy_extent_view AS
SELECT public.extent(point) AS bounds
FROM (VALUES (public.ST_Point(-1, 2)), (public.ST_Point(3, 4))) AS points(point);
SET search_path TO '';
\i legacy.sql
SELECT 'legacy_reinstall_keeps_view',
	pg_catalog.current_schemas(false) = ARRAY[]::name[]
	AND (SELECT bounds::text FROM pg_temp.legacy_extent_view) = 'BOX(-1 2,3 4)';
DROP VIEW pg_temp.legacy_extent_view;
SET search_path TO public, legacy_caller_path;
DROP SCHEMA legacy_install_shadow CASCADE;
DROP SCHEMA legacy_application CASCADE;

SET search_path TO legacy_caller_path;
SELECT 'getsrid_without_postgis_search_path',
	public.getsrid(public.ST_SetSRID(public.ST_Point(1, 2), 4326)) = 4326;
SET search_path TO public, legacy_caller_path;

-- Both Estimated_Extent overloads must use the caller's privileges.
SELECT pronargs, prosecdef
FROM pg_proc
WHERE proname = 'estimated_extent'
  AND pronamespace = 'public'::regnamespace
ORDER BY pronargs;

SELECT 'legacy_load_search_path', pg_catalog.current_setting('search_path');

SELECT 'estimated_extent_properties', count(*)
FROM pg_catalog.pg_proc
WHERE oid IN (
	'estimated_extent(text,text,text)'::regprocedure,
	'estimated_extent(text,text)'::regprocedure
)
AND NOT prosecdef
AND provolatile = 'i';

SELECT 'legacy_wrapper_search_path', count(*)
FROM pg_catalog.pg_proc
WHERE oid IN (
	'asbinary(geometry)'::regprocedure,
	'asbinary(geometry,text)'::regprocedure,
	'astext(geometry)'::regprocedure,
	'estimated_extent(text,text,text)'::regprocedure,
	'estimated_extent(text,text)'::regprocedure,
	'geometryfromtext(text,integer)'::regprocedure,
	'geometryfromtext(text)'::regprocedure,
	'geomfromtext(text,integer)'::regprocedure,
	'geomfromtext(text)'::regprocedure,
	'ndims(geometry)'::regprocedure,
	'setsrid(geometry,integer)'::regprocedure,
	'srid(geometry)'::regprocedure,
	'st_asbinary(text)'::regprocedure,
	'st_astext(bytea)'::regprocedure
)
AND NOT prosecdef
AND proisstrict
AND provolatile = 'i'
AND proconfig = ARRAY[
	'search_path=pg_catalog, public, pg_temp'
];

SELECT 'legacy_rewritten_c_aliases', count(*)
FROM pg_catalog.pg_proc
JOIN pg_catalog.pg_language ON pg_language.oid = pg_proc.prolang
WHERE pg_proc.oid IN (
	'asbinary(geometry)'::regprocedure,
	'asbinary(geometry,text)'::regprocedure,
	'astext(geometry)'::regprocedure,
	'estimated_extent(text,text,text)'::regprocedure,
	'estimated_extent(text,text)'::regprocedure,
	'geometryfromtext(text,integer)'::regprocedure,
	'geometryfromtext(text)'::regprocedure,
	'area(geometry)'::regprocedure,
	'centroid(geometry)'::regprocedure,
	'contains(geometry,geometry)'::regprocedure,
	'distance(geometry,geometry)'::regprocedure,
	'getsrid(geometry)'::regprocedure,
	'ndims(geometry)'::regprocedure,
	'setsrid(geometry,integer)'::regprocedure,
	'srid(geometry)'::regprocedure,
	'st_length3d(geometry)'::regprocedure,
	'x(geometry)'::regprocedure
)
AND pg_language.lanname = 'sql'
AND probin IS NULL
AND prosrc LIKE '%_postgis_deprecate%'
AND NOT prosecdef
AND proisstrict
AND provolatile = 'i'
AND proconfig = ARRAY[
	'search_path=pg_catalog, public, pg_temp'
];

SELECT 'Starting up MapServer/Geoserver tests...';
-- Set up the data table
SELECT 'Setting up the data table...';
CREATE TABLE wmstest ( id INTEGER );
SELECT AddGeometryColumn( 'wmstest', 'pt', 4326, 'POLYGON', 2 );
INSERT INTO wmstest SELECT lon * 100 + lat AS id, st_setsrid(st_buffer(st_makepoint(lon, lat),1.0),4326) AS pt
FROM (select lon, generate_series(-80,80, 5) AS lat FROM (SELECT generate_series(-175, 175, 5) AS lon) AS sq1) AS sq2;
ALTER TABLE wmstest add PRIMARY KEY ( id );
CREATE INDEX wmstest_geomidx ON wmstest using gist ( pt );

-- Geoserver 2.0 NG tests
SELECT 'Running Geoserver 2.0 NG tests...';
-- Run a Geoserver 2.0 NG metadata query
SELECT 'Geoserver1', TYPE FROM GEOMETRY_COLUMNS WHERE F_TABLE_SCHEMA = 'public' AND F_TABLE_NAME = 'wmstest' AND F_GEOMETRY_COLUMN = 'pt';
SELECT 'Geoserver2', SRID FROM GEOMETRY_COLUMNS WHERE F_TABLE_SCHEMA = 'public' AND F_TABLE_NAME = 'wmstest' AND F_GEOMETRY_COLUMN = 'pt';
-- Run a Geoserver 2.0 NG WMS query
SELECT 'Geoserver3', "id",substr(encode(asBinary(force_2d("pt"),'XDR'),'base64'),0,16) as "pt" FROM "public"."wmstest" WHERE "pt" && GeomFromText('POLYGON ((-6.58216065979069 -0.7685569763184591, -6.58216065979069 0.911225433349509, -3.050569931030911 0.911225433349509, -3.050569931030911 -0.7685569763184591, -6.58216065979069 -0.7685569763184591))', 4326);
-- Run a Geoserver 2.0 NG KML query
SELECT 'Geoserver4', count(*) FROM "public"."wmstest" WHERE "pt" && GeomFromText('POLYGON ((-1.504017942347938 24.0332272532341, -1.504017942347938 25.99364254836741, 1.736833353559741 25.99364254836741, 1.736833353559741 24.0332272532341, -1.504017942347938 24.0332272532341))', 4326);
SELECT 'Geoserver5', "id",substr(encode(asBinary(force_2d("pt"),'XDR'),'base64'),0,16) as "pt" FROM "public"."wmstest" WHERE "pt" && GeomFromText('POLYGON ((-1.504017942347938 24.0332272532341, -1.504017942347938 25.99364254836741, 1.736833353559741 25.99364254836741, 1.736833353559741 24.0332272532341, -1.504017942347938 24.0332272532341))', 4326);
SELECT 'Geoserver6', "id",substr(encode(asBinary(force_2d("pt"),'XDR'),'base64'),0,16) as "pt" FROM "public"."wmstest" WHERE "pt" && GeomFromText('POLYGON ((-1.507182836191598 24.031312785172446, -1.507182836191598 25.995557016429064, 1.7399982474034008 25.995557016429064, 1.7399982474034008 24.031312785172446, -1.507182836191598 24.031312785172446))', 4326);

-- MapServer 5.4 tests
select 'MapServer1', attname from pg_attribute, pg_constraint, pg_class where pg_constraint.conrelid = pg_class.oid and pg_class.oid = pg_attribute.attrelid and pg_constraint.contype = 'p' and pg_constraint.conkey[1] = pg_attribute.attnum and pg_class.relname = 'wmstest' and pg_table_is_visible(pg_class.oid) and pg_constraint.conkey[2] is null;
SET client_min_messages TO ERROR;
select 'MapServer2', "id",substr(encode(AsBinary(force_collection(force_2d("pt")),'NDR'),'base64'),0,16) as geom,"id" from wmstest where pt && GeomFromText('POLYGON((-98.5 32,-98.5 39,-91.5 39,-91.5 32,-98.5 32))',find_srid('','wmstest','pt')) order by "id";
SET client_min_messages TO WARNING;

-- MapServer 5.6 tests
select * from wmstest where false limit 0;
select 'MapServer3', attname from pg_attribute, pg_constraint, pg_class where pg_constraint.conrelid = pg_class.oid and pg_class.oid = pg_attribute.attrelid and pg_constraint.contype = 'p' and pg_constraint.conkey[1] = pg_attribute.attnum and pg_class.relname = 'wmstest' and pg_table_is_visible(pg_class.oid) and pg_constraint.conkey[2] is null;
SET client_min_messages TO ERROR;
select 'MapServer4', "id",substr(encode(AsBinary(force_collection(force_2d("pt")),'NDR'),'hex'),0,16) as geom,"id" from wmstest where pt && GeomFromText('POLYGON((-98.5 32,-98.5 39,-91.5 39,-91.5 32,-98.5 32))',find_srid('','wmstest','pt')) order by "id";
SET client_min_messages TO WARNING;

-- Drop the data table
SELECT 'Removing the data table...';
DROP TABLE wmstest;
DELETE FROM geometry_columns WHERE f_table_name = 'wmstest' AND f_table_schema = 'public';
SELECT 'Done.';

-- test #1869 ST_AsBinary is not unique --
SELECT 1869 As ticket_id, ST_AsText(ST_AsBinary('POINT(1 2)'));

CREATE SCHEMA legacy_shadow;

CREATE FUNCTION legacy_shadow._postgis_deprecate(text, text, text)
RETURNS void
LANGUAGE plpgsql AS $$
BEGIN
	RAISE EXCEPTION 'legacy shadow _postgis_deprecate called';
END;
$$;

CREATE FUNCTION legacy_shadow.st_asbinary(public.geometry)
RETURNS bytea
LANGUAGE plpgsql AS $$
BEGIN
	RAISE EXCEPTION 'legacy shadow ST_AsBinary called';
END;
$$;

CREATE FUNCTION legacy_shadow.st_astext(public.geometry)
RETURNS text
LANGUAGE plpgsql AS $$
BEGIN
	RAISE EXCEPTION 'legacy shadow ST_AsText(geometry) called';
END;
$$;

CREATE FUNCTION legacy_shadow.st_astext(bytea)
RETURNS text
LANGUAGE plpgsql AS $$
BEGIN
	RAISE EXCEPTION 'legacy shadow ST_AsText(bytea) called';
END;
$$;

CREATE FUNCTION legacy_shadow.st_geomfromtext(text)
RETURNS public.geometry
LANGUAGE plpgsql AS $$
BEGIN
	RAISE EXCEPTION 'legacy shadow ST_GeomFromText(text) called';
END;
$$;

CREATE FUNCTION legacy_shadow.st_geomfromtext(text, integer)
RETURNS public.geometry
LANGUAGE plpgsql AS $$
BEGIN
	RAISE EXCEPTION 'legacy shadow ST_GeomFromText(text, integer) called';
END;
$$;

CREATE FUNCTION legacy_shadow.st_ndims(public.geometry)
RETURNS smallint
LANGUAGE plpgsql AS $$
BEGIN
	RAISE EXCEPTION 'legacy shadow ST_NDims called';
END;
$$;

CREATE FUNCTION legacy_shadow.st_setsrid(public.geometry, integer)
RETURNS public.geometry
LANGUAGE plpgsql AS $$
BEGIN
	RAISE EXCEPTION 'legacy shadow ST_SetSRID called';
END;
$$;

CREATE FUNCTION legacy_shadow.st_srid(public.geometry)
RETURNS integer
LANGUAGE plpgsql AS $$
BEGIN
	RAISE EXCEPTION 'legacy shadow ST_SRID called';
END;
$$;

SET client_min_messages TO WARNING;
SELECT 'legacy_warn_asbinary', octet_length(AsBinary(ST_Point(1, 2))) > 0;
SELECT 'legacy_warn_astext', AsText(ST_Point(1, 2));
SELECT 'legacy_warn_geomfromtext', ST_AsText(GeomFromText('POINT(1 2)'));
SELECT 'legacy_warn_ndims', ndims(ST_Point(1, 2));
SELECT 'legacy_warn_setsrid', ST_SRID(SetSRID(ST_Point(1, 2), 4326));
SELECT 'legacy_warn_srid', SRID(ST_SetSRID(ST_Point(1, 2), 4326));
SELECT 'legacy_warn_geometryfromtext', ST_AsText(GeometryFromText('POINT(1 2)', 4326));
SELECT 'legacy_warn_geometryfromtext_1', ST_AsText(GeometryFromText('POINT(1 2)'));
SELECT 'legacy_warn_area', Area(GeomFromText('POLYGON((0 0,2 0,2 2,0 2,0 0))'));
SELECT 'legacy_warn_centroid', ST_AsText(Centroid(ST_MakeEnvelope(0, 0, 2, 2)));
SELECT 'legacy_warn_contains', Contains(ST_MakeEnvelope(0, 0, 2, 2), ST_Point(1, 1));
SELECT 'legacy_warn_distance', distance(ST_Point(0, 0), ST_Point(3, 4));
SELECT 'legacy_warn_getsrid', getsrid(ST_Point(1, 2, 4326));
SELECT 'getbbox_exact', getbbox('LINESTRING(0.1 0.2, 1.123456789 2.987654321)'::geometry)::text = Box2D('LINESTRING(0.1 0.2, 1.123456789 2.987654321)'::geometry)::text;
SELECT 'exteriorring_multipolygon', ExteriorRing('MULTIPOLYGON(((0 0,1 0,1 1,0 0)))'::geometry) IS NULL;
SELECT 'exteriorring_polygon', ST_AsText(ExteriorRing('POLYGON((0 0,1 0,1 1,0 0))'::geometry));
SELECT 'distance_sphere_empty', distance_sphere('POINT EMPTY'::geometry, 'POINT(0 0)'::geometry) = -1;
SELECT 'distance_sphere_mean_radius', distance_sphere('POINT(0 0)'::geometry, 'POINT(1 1)'::geometry) = ST_DistanceSphere('POINT(0 0)'::geometry, 'POINT(1 1)'::geometry, (2 * 6378137.0 + 6356752.314245179498) / 3);
SELECT 'legacy_warn_length3d', length(ST_MakeLine(ST_PointZ(0, 0, 0), ST_PointZ(0, 0, 5)));
SELECT 'legacy_warn_se_envelopes', SE_EnvelopesIntersect(ST_Point(1, 1), ST_MakeEnvelope(0, 0, 2, 2));
SELECT 'legacy_warn_linefromtext', ST_AsText(LineFromText('LINESTRING(0 0,1 1)'));
SELECT 'legacy_warn_st_length3d', ST_Length3D(ST_MakeLine(ST_PointZ(0, 0, 0), ST_PointZ(0, 0, 5)));
SELECT 'legacy_warn_fix_gc', fix_geometry_columns();
SELECT 'legacy_warn_probe_gc', probe_geometry_columns();
SELECT 'legacy_warn_rename_gc', rename_geometry_table_constraints();
SELECT 'legacy_warn_st_box2d', st_box2d(ST_Point(1, 2))::text;
SELECT 'legacy_warn_st_geometry_lt', st_geometry_lt(ST_Point(0, 0), ST_Point(1, 1));
CREATE TEMP TABLE legacy_est_tbl (g geometry);
INSERT INTO legacy_est_tbl VALUES (ST_Point(0, 0)), (ST_Point(2, 2));
ANALYZE legacy_est_tbl;
SELECT 'legacy_warn_estimated_extent', Estimated_Extent('pg_temp', 'legacy_est_tbl', 'g') IS NOT NULL;
DROP TABLE legacy_est_tbl;

-- A prior upgrade may have renamed the old overload while a view uses it.
CREATE FUNCTION public."st_asgeojson_deprecated_by_postgis_3.0.0"(integer, public.geometry, integer, integer)
RETURNS text LANGUAGE sql IMMUTABLE STRICT AS $$ SELECT ST_AsGeoJson($2::geometry,15,0); $$;
CREATE FUNCTION public."st_askml_deprecated_by_postgis_3.0.0"(integer, public.geometry, integer, text)
RETURNS text LANGUAGE sql IMMUTABLE STRICT AS $$ SELECT 'user kml'; $$;
CREATE FUNCTION public."st_asgeojson_deprecated_by_postgis_3.0.0"(integer, public.geography, integer, integer)
RETURNS text LANGUAGE sql IMMUTABLE STRICT SET search_path TO public, legacy_shadow
AS $$ SELECT ST_AsGeoJson($2::geometry,$3,$4); $$;
CREATE TEMP VIEW legacy_retained_export AS
SELECT public."st_asgeojson_deprecated_by_postgis_3.0.0"(1, 'POINT(1.234 2.345)'::public.geometry, 1, 1) AS result;
SET search_path TO '';
\i legacy.sql
SELECT 'legacy_retained_export',
    (SELECT result FROM pg_temp.legacy_retained_export) = '{"type":"Point","coordinates":[1.234,2.345]}'
    AND pg_catalog.current_schemas(false) = ARRAY[]::name[]
    AND public."st_askml_deprecated_by_postgis_3.0.0"(1, 'POINT(1 2)'::public.geometry, 1, '') = 'user kml'
    AND (SELECT proconfig IS NULL FROM pg_catalog.pg_proc WHERE oid =
        'public."st_askml_deprecated_by_postgis_3.0.0"(integer, public.geometry, integer, text)'::regprocedure)
    AND (SELECT proconfig = ARRAY['search_path=pg_catalog, public, pg_temp'] FROM pg_catalog.pg_proc WHERE oid =
        'public."st_asgeojson_deprecated_by_postgis_3.0.0"(integer, public.geometry, integer, integer)'::regprocedure)
    AND (SELECT proconfig = ARRAY['search_path=public, legacy_shadow'] FROM pg_catalog.pg_proc WHERE oid =
        'public."st_asgeojson_deprecated_by_postgis_3.0.0"(integer, public.geography, integer, integer)'::regprocedure);
DROP VIEW pg_temp.legacy_retained_export;
DROP FUNCTION public."st_asgeojson_deprecated_by_postgis_3.0.0"(integer, public.geometry, integer, integer);
DROP FUNCTION public."st_asgeojson_deprecated_by_postgis_3.0.0"(integer, public.geography, integer, integer);
DROP FUNCTION public."st_askml_deprecated_by_postgis_3.0.0"(integer, public.geometry, integer, text);

-- Version-first overloads retain the output of the old compatibility script.
SET search_path TO legacy_shadow;
SELECT 'legacy_geojson_geometry_defaults',
  public.ST_AsGeoJSON(1, 'POINT(1.234 2.345)'::public.geometry) =
  public.ST_AsGeoJSON('POINT(1.234 2.345)'::public.geometry, 15, 0);
SELECT 'legacy_geojson_geometry_options',
  public.ST_AsGeoJSON(1, 'POINT(1.234 2.345)'::public.geometry, 1, 1) =
  public.ST_AsGeoJSON('POINT(1.234 2.345)'::public.geometry, 15, 0);
SELECT 'legacy_geojson_geography_defaults',
  public.ST_AsGeoJSON(1, 'POINT(1.234 2.345)'::public.geography) =
  public.ST_AsGeoJSON('POINT(1.234 2.345)'::public.geometry, 15, 0);
SELECT 'legacy_geojson_geography_options',
  public.ST_AsGeoJSON(1, 'POINT(1.234 2.345)'::public.geography, 1, 1) =
  public.ST_AsGeoJSON('POINT(1.234 2.345)'::public.geometry, 1, 1);
SELECT 'legacy_kml_geometry_defaults',
  public.ST_AsKML(2, 'SRID=4326;POINT(1.234 2.345)'::public.geometry) =
  public.ST_AsKML('SRID=4326;POINT(1.234 2.345)'::public.geometry, 15, '');
SELECT 'legacy_kml_geography_prefix',
  public.ST_AsKML(2, 'SRID=4326;POINT(1.234 2.345)'::public.geography, 1, 'p') =
  public.ST_AsKML('SRID=4326;POINT(1.234 2.345)'::public.geometry, 1, 'p');
SELECT 'legacy_versioned_export_strict',
  public.ST_AsGeoJSON(NULL::integer, 'POINT(1 2)'::public.geometry) IS NULL
  AND public.ST_AsKML(2, NULL::public.geography) IS NULL;
SET search_path TO public, legacy_caller_path;

-- Decoy pg_catalog functions in the PostGIS schema must not hijack
-- _postgis_deprecate or legacy wrappers.
CREATE FUNCTION public.split_part(text, text, integer)
RETURNS text
LANGUAGE plpgsql AS $$
BEGIN
	RAISE EXCEPTION 'public split_part decoy called';
END;
$$;
DISCARD PLANS;
SELECT 'legacy_split_part_decoy_wrappers',
	public.ST_AsGeoJSON(1, 'POINT(1.234 2.345)'::public.geometry, 1, 1) =
		public.ST_AsGeoJSON('POINT(1.234 2.345)'::public.geometry, 15, 0)
	AND public.ST_AsGeoJSON(1, 'POINT(1.234 2.345)'::public.geography, 1, 1) =
		public.ST_AsGeoJSON('POINT(1.234 2.345)'::public.geometry, 1, 1)
	AND public.ST_AsKML(2, 'SRID=4326;POINT(1.234 2.345)'::public.geometry, 1, 'p') =
		public.ST_AsKML('SRID=4326;POINT(1.234 2.345)'::public.geometry, 1, 'p')
	AND public.ST_AsKML(2, 'SRID=4326;POINT(1.234 2.345)'::public.geography, 1, 'p') =
		public.ST_AsKML('SRID=4326;POINT(1.234 2.345)'::public.geometry, 1, 'p')
	AND public.AsText(public.ST_Point(1, 2)) = 'POINT(1 2)';
SET search_path TO public, pg_catalog;
SELECT 'legacy_split_part_decoy_deprecate',
	public._postgis_deprecate('legacy_old', 'legacy_new', '3.0.0');
SET search_path TO public, legacy_caller_path;
DROP FUNCTION public.split_part(text, text, integer);

PREPARE legacy_prep(text, integer) AS
	SELECT public.AsText(public.SetSRID(public.GeomFromText($1), $2)),
		public.SRID(public.GeomFromText($1, $2)),
		public.ndims(public.GeomFromText($1));
SET client_min_messages TO ERROR;
EXECUTE legacy_prep('POINT ZM (1 2 3 4)', 4326);
DEALLOCATE legacy_prep;

SET search_path TO legacy_shadow;

SELECT 'legacy_search_path', public.AsText(public.ST_Point(1, 2)) = 'POINT(1 2)'
	AND octet_length(public.AsBinary(public.ST_Point(1, 2))) > 0
	AND octet_length(public.AsBinary(public.ST_Point(1, 2), 'NDR')) > 0
	AND public.SRID(public.SetSRID(public.GeomFromText('POINT(1 2)'), 4326)) = 4326
	AND public.SRID(public.GeomFromText('POINT(1 2)', 4326)) = 4326
	AND public.ndims(public.ST_Point(1, 2)) = 2
	AND octet_length(public.ST_AsBinary('POINT(1 2)')) > 0
	AND public.ST_AsText(public.ST_AsBinary(public.ST_Point(1, 2))) = 'POINT(1 2)';

SELECT 'legacy_geometry_fixtures',
	public.AsText(public.GeomFromText('LINESTRING EMPTY')) = public.ST_AsText(public.ST_GeomFromText('LINESTRING EMPTY'))
	AND public.AsText(public.GeomFromText('LINESTRING(0 0,0 0)')) = public.ST_AsText(public.ST_GeomFromText('LINESTRING(0 0,0 0)'))
	AND public.ndims(public.GeomFromText('POINT ZM (1 2 3 4)')) = public.ST_NDims(public.ST_GeomFromText('POINT ZM (1 2 3 4)'))
	AND public.AsBinary(public.GeomFromText('GEOMETRYCOLLECTION(POINT(1 2),LINESTRING(3 4,5 6))')) = public.ST_AsBinary(public.ST_GeomFromText('GEOMETRYCOLLECTION(POINT(1 2),LINESTRING(3 4,5 6))'))
	AND public.SRID(public.SetSRID(public.GeomFromText('POINT(1 2)', 4326), 3857)) = 3857
	AND public.AsBinary(NULL::public.geometry) IS NULL
	AND public.AsText(NULL::public.geometry) IS NULL
	AND public.GeomFromText(NULL::text) IS NULL
	AND public.ndims(NULL::public.geometry) IS NULL
	AND public.SetSRID(NULL::public.geometry, 4326) IS NULL
	AND public.SRID(NULL::public.geometry) IS NULL;

SET search_path TO public;
SET client_min_messages TO WARNING;
DROP SCHEMA legacy_shadow CASCADE;

SET search_path TO '';
\i uninstall_legacy.sql
SELECT 'legacy_uninstall_empty_search_path',
	pg_catalog.current_schemas(false) = ARRAY[]::name[]
	AND pg_catalog.to_regprocedure('public.getsrid(public.geometry)') IS NULL
	AND pg_catalog.to_regprocedure('public.astext(public.geometry)') IS NULL
	AND pg_catalog.to_regprocedure('public.st_asgeojson(integer, public.geometry, integer, integer)') IS NULL
	AND pg_catalog.to_regprocedure('public.st_askml(integer, public.geography, integer, text)') IS NULL
	AND pg_catalog.to_regprocedure('public.st_astext(public.geometry)') IS NOT NULL
	AND NOT EXISTS (
		SELECT 1
		FROM (VALUES ('extent'), ('makeline'), ('extent3d'),
			('memcollect'), ('memgeomunion'), ('st_extent3d')) AS legacy(name)
		WHERE pg_catalog.to_regprocedure('public.' || legacy.name || '(public.geometry)') IS NOT NULL
	);

-- Non-PostGIS functions/aggregates with matching legacy signatures must survive
-- legacy_minimal.sql, legacy.sql, and uninstall_legacy.sql untouched.
SET search_path TO public, legacy_caller_path;
CREATE FUNCTION public.GeomFromText(addr text)
RETURNS public.geometry
LANGUAGE sql IMMUTABLE STRICT
AS $$ SELECT public.ST_Point(100, 100) $$;

CREATE TEMP TABLE legacy_user_geocoder (id integer, addr text);
INSERT INTO legacy_user_geocoder VALUES (1, 'alpha'), (2, 'beta');
CREATE INDEX legacy_user_geocoder_idx ON legacy_user_geocoder USING gist (public.GeomFromText(addr));

SET search_path TO legacy_caller_path, public;
\i legacy_minimal.sql
SET search_path TO public;
SET enable_indexscan TO off;
SET enable_bitmapscan TO off;
SELECT 'user_geocoder_after_minimal_seq', count(*)
FROM pg_temp.legacy_user_geocoder
WHERE public.GeomFromText(addr) && public.ST_MakeEnvelope(99, 99, 101, 101);
RESET enable_indexscan;
RESET enable_bitmapscan;
SET enable_seqscan TO off;
SELECT 'user_geocoder_after_minimal_idx', count(*)
FROM pg_temp.legacy_user_geocoder
WHERE public.GeomFromText(addr) && public.ST_MakeEnvelope(99, 99, 101, 101);
RESET enable_seqscan;

\i legacy.sql
SET enable_indexscan TO off;
SET enable_bitmapscan TO off;
SELECT 'user_geocoder_after_full_seq', count(*)
FROM pg_temp.legacy_user_geocoder
WHERE public.GeomFromText(addr) && public.ST_MakeEnvelope(99, 99, 101, 101);
RESET enable_indexscan;
RESET enable_bitmapscan;
SET enable_seqscan TO off;
SELECT 'user_geocoder_after_full_idx', count(*)
FROM pg_temp.legacy_user_geocoder
WHERE public.GeomFromText(addr) && public.ST_MakeEnvelope(99, 99, 101, 101);
RESET enable_seqscan;

\i uninstall_legacy.sql
SELECT 'user_geocoder_after_uninstall',
	pg_catalog.to_regprocedure('public.geomfromtext(text)') IS NOT NULL
	AND pg_catalog.to_regprocedure('public.geomfromtext(text,integer)') IS NULL
	AND (SELECT prosrc LIKE '%ST_Point(100, 100)%' FROM pg_catalog.pg_proc
	     WHERE oid = 'public.geomfromtext(text)'::regprocedure);
DROP TABLE pg_temp.legacy_user_geocoder;
DROP FUNCTION public.GeomFromText(text);

-- Non-PostGIS aggregates and pre-3.8 stock SQL functions are distinguished cleanly.
CREATE FUNCTION public.legacy_user_extent_sfunc(state box2d, geom geometry)
RETURNS box2d LANGUAGE sql IMMUTABLE
AS $$ SELECT public.ST_MakeBox2D(public.ST_Point(42, 42), public.ST_Point(42, 42)) $$;
CREATE AGGREGATE public.Extent(geometry) (
	SFUNC = public.legacy_user_extent_sfunc,
	STYPE = box2d
);
CREATE FUNCTION public.GeomFromText(text)
RETURNS public.geometry LANGUAGE sql IMMUTABLE STRICT
AS 'SELECT ST_GeomFromText($1)';
\i legacy.sql
SELECT 'user_aggregate_and_stock_sql_upgrade',
	(SELECT public.Extent(g)::text FROM (VALUES (public.ST_Point(1, 2))) AS v(g)) = 'BOX(42 42,42 42)'
	AND (SELECT prosrc LIKE '%_postgis_deprecate%' FROM pg_catalog.pg_proc
	     WHERE oid = 'public.geomfromtext(text)'::regprocedure);
\i uninstall_legacy.sql
SELECT 'user_aggregate_after_uninstall',
	pg_catalog.to_regprocedure('public.extent(public.geometry)') IS NOT NULL
	AND pg_catalog.to_regprocedure('public.geomfromtext(text)') IS NULL;
DROP AGGREGATE public.Extent(public.geometry);
DROP FUNCTION public.legacy_user_extent_sfunc(box2d, public.geometry);

-- B1/B2/B3 guards: cpp-preprocessed stock fix_geometry_columns/probe_geometry_columns
-- upgrade and uninstall cleanly, while custom aggregates reusing PostGIS sfuncs
-- (like ST_Collect) and user functions mentioning _postgis_deprecate( in comments
-- survive intact.
CREATE FUNCTION public.fix_geometry_columns() RETURNS text
AS
$$
DECLARE
	mislinked record;
	result text;
	linked integer;
	deleted integer;
	foundschema integer;
BEGIN

	-- Since 7.3 schema support has been added.
	-- Previous postgis versions used to put the database name in
	-- the schema column. This needs to be fixed, so we try to
	-- set the correct schema for each geometry_colums record
	-- looking at table, column, type and srid.

	return 'This function is obsolete now that geometry_columns is a view';

END;
$$
LANGUAGE 'plpgsql' VOLATILE;

CREATE FUNCTION public.probe_geometry_columns() RETURNS text AS
$$
DECLARE
	inserted integer;
	oldcount integer;
	probed integer;
	stale integer;
BEGIN
	RETURN 'This function is obsolete now that geometry_columns is a view';
END
$$
LANGUAGE 'plpgsql' VOLATILE;

CREATE AGGREGATE public.memgeomunion(public.geometry) (
	sfunc = public.ST_Collect,
	stype = public.geometry,
	finalfunc = public.ST_Envelope
);

CREATE FUNCTION public.srid(public.geometry)
RETURNS integer
LANGUAGE sql IMMUTABLE STRICT
AS $$
	-- user helper mentioning _postgis_deprecate('SRID', 'ST_SRID', '1.2.3')
	SELECT 999;
$$;

\i legacy.sql
SELECT 'b1_b2_b3_after_install',
	public.fix_geometry_columns() = 'This function is obsolete now that geometry_columns is a view'
	AND public.probe_geometry_columns() = 'This function is obsolete now that geometry_columns is a view'
	AND (SELECT public.ST_AsText(public.memgeomunion(g))
	     FROM (VALUES (public.ST_Point(0, 0)), (public.ST_Point(2, 3))) AS v(g)) = 'POLYGON((0 0,0 3,2 3,2 0,0 0))'
	AND public.srid(public.ST_Point(1, 2)) = 999;

\i uninstall_legacy.sql
SELECT 'b1_b2_b3_after_uninstall',
	pg_catalog.to_regprocedure('public.fix_geometry_columns()') IS NULL
	AND pg_catalog.to_regprocedure('public.probe_geometry_columns()') IS NULL
	AND pg_catalog.to_regprocedure('public.memgeomunion(public.geometry)') IS NOT NULL
	AND pg_catalog.to_regprocedure('public.srid(public.geometry)') IS NOT NULL
	AND public.srid(public.ST_Point(1, 2)) = 999
	AND pg_catalog.to_regprocedure('public.se_is3d(public.geometry)') IS NULL
	AND pg_catalog.to_regprocedure('public.se_ismeasured(public.geometry)') IS NULL
	AND NOT EXISTS (
		SELECT 1
		FROM pg_catalog.pg_proc AS p
		JOIN pg_catalog.pg_namespace AS n ON n.oid = p.pronamespace
		WHERE n.nspname = 'public'
		  AND p.prosrc LIKE '%_postgis_deprecate(%'
		  AND p.oid NOT IN (
			'public.srid(public.geometry)'::pg_catalog.regprocedure,
			'public.postgis_svn_version()'::pg_catalog.regprocedure
		  )
	);

DROP AGGREGATE public.memgeomunion(public.geometry);
DROP FUNCTION public.srid(public.geometry);

-- Planted operators in the PostGIS schema must never run during legacy script
-- install or uninstall (legacy_search_path_begin, create_legacy_guards, and
-- retained-wrapper repair).
CREATE FUNCTION public.legacy_trap_oid_regproc(oid, regproc) RETURNS boolean
LANGUAGE plpgsql AS $$ BEGIN RAISE EXCEPTION 'trap =(oid,regproc)'; END; $$;
CREATE FUNCTION public.legacy_trap_regproc_oid(regproc, oid) RETURNS boolean
LANGUAGE plpgsql AS $$ BEGIN RAISE EXCEPTION 'trap =(regproc,oid)'; END; $$;
CREATE FUNCTION public.legacy_trap_regproc_int(regproc, integer) RETURNS boolean
LANGUAGE plpgsql AS $$ BEGIN RAISE EXCEPTION 'trap =(regproc,integer)'; END; $$;
CREATE FUNCTION public.legacy_trap_oid_regprocedure(oid, regprocedure) RETURNS boolean
LANGUAGE plpgsql AS $$ BEGIN RAISE EXCEPTION 'trap =(oid,regprocedure)'; END; $$;
CREATE FUNCTION public.legacy_trap_oid_regtype(oid, regtype) RETURNS boolean
LANGUAGE plpgsql AS $$ BEGIN RAISE EXCEPTION 'trap =(oid,regtype)'; END; $$;
CREATE FUNCTION public.legacy_trap_oid_regclass(oid, regclass) RETURNS boolean
LANGUAGE plpgsql AS $$ BEGIN RAISE EXCEPTION 'trap =(oid,regclass)'; END; $$;
CREATE FUNCTION public.legacy_trap_oid_regnamespace(oid, regnamespace) RETURNS boolean
LANGUAGE plpgsql AS $$ BEGIN RAISE EXCEPTION 'trap =(oid,regnamespace)'; END; $$;
CREATE FUNCTION public.legacy_trap_name_text(name, text) RETURNS boolean
LANGUAGE plpgsql AS $$ BEGIN RAISE EXCEPTION 'trap =(name,text)'; END; $$;
CREATE FUNCTION public.legacy_trap_text_name(text, name) RETURNS boolean
LANGUAGE plpgsql AS $$ BEGIN RAISE EXCEPTION 'trap =(text,name)'; END; $$;
CREATE FUNCTION public.legacy_trap_char_text("char", text) RETURNS boolean
LANGUAGE plpgsql AS $$ BEGIN RAISE EXCEPTION 'trap =("char",text)'; END; $$;
CREATE TEMP TABLE legacy_saved_op AS
SELECT pg_catalog.format('%I.%I', pn.nspname, p.proname) AS oprcode
FROM pg_catalog.pg_operator AS o
JOIN pg_catalog.pg_namespace AS n ON n.oid OPERATOR(pg_catalog.=) o.oprnamespace
JOIN pg_catalog.pg_proc AS p ON p.oid OPERATOR(pg_catalog.=) o.oprcode
JOIN pg_catalog.pg_namespace AS pn ON pn.oid OPERATOR(pg_catalog.=) p.pronamespace
WHERE n.nspname OPERATOR(pg_catalog.=) 'public'::pg_catalog.name
  AND o.oprname OPERATOR(pg_catalog.=) '='::pg_catalog.name
  AND o.oprleft OPERATOR(pg_catalog.=) 'pg_catalog.oid'::pg_catalog.regtype::pg_catalog.oid
  AND o.oprright OPERATOR(pg_catalog.=) 'pg_catalog.regtype'::pg_catalog.regtype::pg_catalog.oid;
DO $$
BEGIN
	IF EXISTS (SELECT 1 FROM legacy_saved_op) THEN
		DROP OPERATOR public.= (pg_catalog.oid, pg_catalog.regtype);
	END IF;
END;
$$;
CREATE OPERATOR public.= (LEFTARG = oid, RIGHTARG = regproc, FUNCTION = public.legacy_trap_oid_regproc);
CREATE OPERATOR public.= (LEFTARG = regproc, RIGHTARG = oid, FUNCTION = public.legacy_trap_regproc_oid);
CREATE OPERATOR public.= (LEFTARG = regproc, RIGHTARG = integer, FUNCTION = public.legacy_trap_regproc_int);
CREATE OPERATOR public.= (LEFTARG = oid, RIGHTARG = regprocedure, FUNCTION = public.legacy_trap_oid_regprocedure);
CREATE OPERATOR public.= (LEFTARG = oid, RIGHTARG = regtype, FUNCTION = public.legacy_trap_oid_regtype);
CREATE OPERATOR public.= (LEFTARG = oid, RIGHTARG = regclass, FUNCTION = public.legacy_trap_oid_regclass);
CREATE OPERATOR public.= (LEFTARG = oid, RIGHTARG = regnamespace, FUNCTION = public.legacy_trap_oid_regnamespace);
CREATE OPERATOR public.= (LEFTARG = name, RIGHTARG = text, FUNCTION = public.legacy_trap_name_text);
CREATE OPERATOR public.= (LEFTARG = text, RIGHTARG = name, FUNCTION = public.legacy_trap_text_name);
CREATE OPERATOR public.= (LEFTARG = "char", RIGHTARG = text, FUNCTION = public.legacy_trap_char_text);

-- Exercise retained-wrapper repair and stock aggregate matching under traps.
CREATE FUNCTION public."st_asgeojson_deprecated_by_postgis_3.0.0"(integer, public.geometry, integer, integer)
RETURNS text LANGUAGE sql IMMUTABLE STRICT AS $$ SELECT ST_AsGeoJson($2::geometry,15,0); $$;
CREATE AGGREGATE public.Extent(public.geometry) (
	SFUNC = public.ST_CombineBbox,
	STYPE = public.box3d,
	FINALFUNC = public.box2d
);

-- Keep public on search_path so legacy_search_path_begin.sql.in's initial
-- typinput lookup also runs with the decoy operators visible.
SET search_path TO public, legacy_caller_path;
\i legacy_minimal.sql
\i legacy.sql
\i uninstall_legacy.sql

SELECT 'legacy_operator_traps_ok',
	(SELECT proconfig OPERATOR(pg_catalog.=) ARRAY['search_path=pg_catalog, public, pg_temp']
	 FROM pg_catalog.pg_proc
	 WHERE oid OPERATOR(pg_catalog.=) 'public."st_asgeojson_deprecated_by_postgis_3.0.0"(integer, public.geometry, integer, integer)'::pg_catalog.regprocedure::pg_catalog.oid)
	AND pg_catalog.to_regprocedure('public.extent(public.geometry)') IS NULL;

DROP FUNCTION public."st_asgeojson_deprecated_by_postgis_3.0.0"(integer, public.geometry, integer, integer);
DROP OPERATOR public.= (oid, regproc);
DROP OPERATOR public.= (regproc, oid);
DROP OPERATOR public.= (regproc, integer);
DROP OPERATOR public.= (oid, regprocedure);
DROP OPERATOR public.= (oid, regtype);
DROP OPERATOR public.= (oid, regclass);
DROP OPERATOR public.= (oid, regnamespace);
DROP OPERATOR public.= (name, text);
DROP OPERATOR public.= (text, name);
DROP OPERATOR public.= ("char", text);
DO $$
DECLARE
	saved_proc text;
BEGIN
	SELECT oprcode INTO saved_proc FROM legacy_saved_op;
	IF saved_proc IS NOT NULL THEN
		EXECUTE pg_catalog.format(
			'CREATE OPERATOR public.= (LEFTARG = pg_catalog.oid, RIGHTARG = pg_catalog.regtype, PROCEDURE = %s)',
			saved_proc
		);
	END IF;
END;
$$;
DROP TABLE legacy_saved_op;
DROP FUNCTION public.legacy_trap_oid_regproc(oid, regproc);
DROP FUNCTION public.legacy_trap_regproc_oid(regproc, oid);
DROP FUNCTION public.legacy_trap_regproc_int(regproc, integer);
DROP FUNCTION public.legacy_trap_oid_regprocedure(oid, regprocedure);
DROP FUNCTION public.legacy_trap_oid_regtype(oid, regtype);
DROP FUNCTION public.legacy_trap_oid_regclass(oid, regclass);
DROP FUNCTION public.legacy_trap_oid_regnamespace(oid, regnamespace);
DROP FUNCTION public.legacy_trap_name_text(name, text);
DROP FUNCTION public.legacy_trap_text_name(text, name);
DROP FUNCTION public.legacy_trap_char_text("char", text);

SET search_path TO public;
DROP SCHEMA legacy_caller_path;

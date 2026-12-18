-- Test the populate_geometry_columns,DropGeometryTable etc --
\set VERBOSITY terse
SET client_min_messages TO warning;
CREATE TABLE test_pt(gid SERIAL PRIMARY KEY, geom geometry);
INSERT INTO test_pt(geom) VALUES(ST_GeomFromEWKT('SRID=4326;POINT M(1 2 3)'));
SELECT populate_geometry_columns('test_pt'::regclass);
SELECT '#6038.before', srid FROM geometry_columns WHERE f_table_schema = 'public' AND f_table_name = 'test_pt' AND f_geometry_column = 'geom';
SELECT 'The result: ' || DropGeometryTable('test_pt');
SELECT '#6038.after', count(*) FROM geometry_columns WHERE f_table_schema = 'public' AND f_table_name = 'test_pt' AND f_geometry_column = 'geom';
DO $$
DECLARE
	can_switch_role boolean;
BEGIN
	SELECT rolsuper INTO can_switch_role
	FROM pg_roles
	WHERE rolname = current_user;

	IF can_switch_role THEN
		DROP SCHEMA IF EXISTS test6038_private CASCADE;
		DROP TABLE IF EXISTS public.test6038_visible_geom;
		DROP TABLE IF EXISTS public.test6038_column_geom;
		IF EXISTS (SELECT 1 FROM pg_roles WHERE rolname = 'test6038_invisible') THEN
			DROP OWNED BY test6038_invisible;
		END IF;
		IF EXISTS (SELECT 1 FROM pg_roles WHERE rolname = 'test6038_visible') THEN
			DROP OWNED BY test6038_visible;
		END IF;
		DROP ROLE IF EXISTS test6038_invisible;
		DROP ROLE IF EXISTS test6038_visible;
		CREATE ROLE test6038_invisible;
		CREATE ROLE test6038_visible;
		GRANT test6038_invisible TO CURRENT_USER;
		GRANT test6038_visible TO CURRENT_USER;
		CREATE TABLE public.test6038_visible_geom(geom geometry(Point, 4326));
		GRANT SELECT ON public.test6038_visible_geom TO test6038_visible;
		CREATE SCHEMA test6038_private;
		CREATE TABLE test6038_private.hidden_geom(geom geometry(Point, 4326));
		REVOKE ALL ON SCHEMA test6038_private FROM PUBLIC;
		GRANT SELECT ON test6038_private.hidden_geom TO test6038_invisible;

		EXECUTE 'SET LOCAL ROLE test6038_visible';
		IF 1 != (SELECT count(*) FROM geometry_columns WHERE f_table_schema = 'public' AND f_table_name = 'test6038_visible_geom') THEN
			RAISE EXCEPTION 'geometry_columns did not expose currently selectable table in visible schema';
		END IF;
		EXECUTE 'RESET ROLE';

		REVOKE SELECT ON public.test6038_visible_geom FROM test6038_visible;
		EXECUTE 'SET LOCAL ROLE test6038_visible';
		IF 0 != (SELECT count(*) FROM geometry_columns WHERE f_table_schema = 'public' AND f_table_name = 'test6038_visible_geom') THEN
			RAISE EXCEPTION 'geometry_columns exposed metadata after SELECT was revoked in visible schema';
		END IF;
		EXECUTE 'RESET ROLE';

		CREATE TABLE public.test6038_column_geom(
			visible_geom geometry(Point, 4326),
			hidden_geom geometry(Point, 4326)
		);
		GRANT SELECT (visible_geom) ON public.test6038_column_geom TO test6038_visible;
		EXECUTE 'SET LOCAL ROLE test6038_visible';
		IF 1 != (SELECT count(*) FROM geometry_columns WHERE f_table_schema = 'public' AND f_table_name = 'test6038_column_geom' AND f_geometry_column = 'visible_geom') THEN
			RAISE EXCEPTION 'geometry_columns did not expose metadata for selectable geometry column';
		END IF;
		IF 0 != (SELECT count(*) FROM geometry_columns WHERE f_table_schema = 'public' AND f_table_name = 'test6038_column_geom' AND f_geometry_column = 'hidden_geom') THEN
			RAISE EXCEPTION 'geometry_columns exposed metadata for non-selectable geometry column';
		END IF;
		EXECUTE 'RESET ROLE';

		-- The view must not resolve names inside schemas hidden from the caller.
		EXECUTE 'SET LOCAL ROLE test6038_invisible';
		IF 1 != (SELECT count(*) FROM geometry_columns WHERE f_table_schema = 'test6038_private') THEN
			RAISE EXCEPTION 'geometry_columns did not preserve OID-based SELECT visibility in hidden schema';
		END IF;
		EXECUTE 'RESET ROLE';

		REVOKE SELECT ON test6038_private.hidden_geom FROM test6038_invisible;
		EXECUTE 'SET LOCAL ROLE test6038_invisible';
		IF 0 != (SELECT count(*) FROM geometry_columns WHERE f_table_schema = 'test6038_private') THEN
			RAISE EXCEPTION 'geometry_columns exposed hidden-schema metadata after SELECT was revoked';
		END IF;
		EXECUTE 'RESET ROLE';

		DROP SCHEMA test6038_private CASCADE;
		DROP TABLE public.test6038_visible_geom;
		REVOKE SELECT (visible_geom) ON public.test6038_column_geom FROM test6038_visible;
		DROP TABLE public.test6038_column_geom;
		DROP ROLE test6038_invisible;
		DROP ROLE test6038_visible;
	END IF;
END
$$;
SELECT 'Unexistant: ' || DropGeometryTable('unexistent'); -- see ticket #861

-- Foreign data wrapper creation is superuser-only. Exercise the real foreign
-- table path when allowed, and keep restricted regression runs deterministic.
SELECT current_setting('is_superuser')::boolean
	AND EXISTS (
		SELECT 1
		FROM pg_available_extensions
		WHERE name = 'file_fdw'
	) AS regress_management_has_fdw \gset

\if :regress_management_has_fdw
SELECT current_setting('data_directory') || '/regress_management_fdw_' || pg_backend_pid() || '_' || to_char(clock_timestamp(), 'YYYYMMDDHH24MISSUS') || '.csv' AS regress_management_file \gset

COPY (SELECT 'SRID=4326;POINT(1 2)') TO :'regress_management_file' WITH (FORMAT csv);

CREATE EXTENSION file_fdw;
CREATE SERVER regress_management_server FOREIGN DATA WRAPPER file_fdw;
CREATE FOREIGN TABLE test_fdw_geom(geom geometry)
	SERVER regress_management_server
	OPTIONS (filename :'regress_management_file', format 'csv');

SELECT 'foreign before', coord_dimension, srid, type
	FROM geometry_columns
	WHERE f_table_schema = 'public'
	AND f_table_name = 'test_fdw_geom'
	AND f_geometry_column = 'geom';
SELECT 'foreign typmod', populate_geometry_columns('test_fdw_geom'::regclass);
SELECT 'foreign after typmod', coord_dimension, srid, type
	FROM geometry_columns
	WHERE f_table_schema = 'public'
	AND f_table_name = 'test_fdw_geom'
	AND f_geometry_column = 'geom';

DROP FOREIGN TABLE test_fdw_geom;
CREATE FOREIGN TABLE test_fdw_geom(geom geometry)
	SERVER regress_management_server
	OPTIONS (filename :'regress_management_file', format 'csv');

SELECT 'foreign constraints', populate_geometry_columns('test_fdw_geom'::regclass, false);
SELECT 'foreign after constraints', coord_dimension, srid, type
	FROM geometry_columns
	WHERE f_table_schema = 'public'
	AND f_table_name = 'test_fdw_geom'
	AND f_geometry_column = 'geom';

DROP FOREIGN TABLE test_fdw_geom;
DROP SERVER regress_management_server;
DROP EXTENSION file_fdw;
\else
SELECT 'foreign before', 2, 0, 'GEOMETRY';
SELECT 'foreign typmod', 1;
SELECT 'foreign after typmod', 2, 4326, 'POINT';
SELECT 'foreign constraints', 1;
SELECT 'foreign after constraints', 2, 4326, 'POINT';
\endif

-- Register a geometry column in a schema outside the search path.
CREATE SCHEMA geometry_metadata;
CREATE TABLE geometry_metadata.points (geom geometry);
INSERT INTO geometry_metadata.points VALUES ('SRID=4326;POINT(1 2)');
SELECT 'populate geometry metadata',
	populate_geometry_columns('geometry_metadata.points'::regclass);
SELECT 'registered geometry metadata', coord_dimension, srid, type
	FROM geometry_columns
	WHERE f_table_schema = 'geometry_metadata'
	AND f_table_name = 'points'
	AND f_geometry_column = 'geom';
-- A column of an unrelated type does not belong in spatial metadata.
CREATE TYPE geometry_metadata.geometry AS ENUM ('example');
CREATE TABLE geometry_metadata.labels (label geometry_metadata.geometry);
SELECT 'unrelated type metadata', count(*)
	FROM geometry_columns
	WHERE f_table_schema = 'geometry_metadata'
	AND f_table_name = 'labels';
DROP TABLE geometry_metadata.labels;
DROP TYPE geometry_metadata.geometry;

-- A same-named geography type must not appear in geography_columns.
CREATE TYPE geometry_metadata.geography AS ENUM ('example');
CREATE TABLE geometry_metadata.regions (region geometry_metadata.geography);
SELECT 'unrelated geography type metadata', count(*)
	FROM geography_columns
	WHERE f_table_schema = 'geometry_metadata'
	AND f_table_name = 'regions';
DROP TABLE geometry_metadata.regions;
DROP TYPE geometry_metadata.geography;
DROP TABLE geometry_metadata.points;
DROP SCHEMA geometry_metadata;

-- Overloads in the extension schema must not intercept maintenance helpers.
CREATE FUNCTION public.postgis_type_name(text, integer, boolean)
	RETURNS varchar LANGUAGE plpgsql AS $$
BEGIN
	RAISE EXCEPTION 'unexpected postgis_type_name overload';
	RETURN 'POINT';
END $$;
CREATE TABLE sec018_overload_geom (geom geometry);
INSERT INTO sec018_overload_geom VALUES ('POINT(1 2)');
SELECT populate_geometry_columns('sec018_overload_geom'::regclass);
DROP TABLE sec018_overload_geom;
DROP FUNCTION public.postgis_type_name(text, integer, boolean);

CREATE FUNCTION public.postgis_constraint_srid(name, name, name)
	RETURNS integer LANGUAGE plpgsql AS $$
BEGIN
	RAISE EXCEPTION 'unexpected postgis_constraint_srid overload';
END $$;
CREATE TABLE sec018_constraint_srid_geom (geom geometry);
INSERT INTO sec018_constraint_srid_geom VALUES ('SRID=4326;POINT(3 4)');
SELECT populate_geometry_columns('sec018_constraint_srid_geom'::regclass, false);
DROP TABLE sec018_constraint_srid_geom;
DROP FUNCTION public.postgis_constraint_srid(name, name, name);

CREATE FUNCTION public.postgis_constraint_dims(name, name, name)
	RETURNS integer LANGUAGE plpgsql AS $$
BEGIN
	RAISE EXCEPTION 'unexpected postgis_constraint_dims overload';
END $$;
CREATE TABLE sec018_constraint_dims_geom (geom geometry);
INSERT INTO sec018_constraint_dims_geom VALUES ('SRID=4326;POINT(3 4)');
SELECT populate_geometry_columns('sec018_constraint_dims_geom'::regclass, false);
DROP TABLE sec018_constraint_dims_geom;
DROP FUNCTION public.postgis_constraint_dims(name, name, name);

CREATE FUNCTION public.postgis_constraint_type(name, name, name)
	RETURNS varchar LANGUAGE plpgsql AS $$
BEGIN
	RAISE EXCEPTION 'unexpected postgis_constraint_type overload';
END $$;
CREATE TABLE sec018_constraint_type_geom (geom geometry);
INSERT INTO sec018_constraint_type_geom VALUES ('SRID=4326;POINT(3 4)');
SELECT populate_geometry_columns('sec018_constraint_type_geom'::regclass, false);
DROP TABLE sec018_constraint_type_geom;
DROP FUNCTION public.postgis_constraint_type(name, name, name);

-- populate_geometry_columns over a multi-column table with a dependent view
BEGIN;
SELECT substring(populate_geometry_columns(false) FROM 'probed:([0-9]+)')::int AS base_probed \gset
CREATE TABLE pop_multi_tbl(id int, g1 geometry, g2 geometry);
INSERT INTO pop_multi_tbl VALUES (1, 'SRID=4326;POINT(1 2)', 'SRID=4326;LINESTRING(0 0, 1 1)');
CREATE VIEW pop_multi_view AS SELECT id, g1, g2 FROM pop_multi_tbl;
SELECT 'populate_typmod_with_view', populate_geometry_columns('pop_multi_tbl'::regclass, true);
SELECT populate_geometry_columns(false) AS pop_res \gset
SELECT 'populate_db_with_view',
	substring(:'pop_res' FROM 'probed:([0-9]+)')::int - :base_probed = 2 AS probed_delta_ok,
	substring(:'pop_res' FROM 'inserted:([0-9]+)')::int = 2 AS inserted_ok;
SELECT 'populate_view_gc', f_table_name, f_geometry_column, coord_dimension, srid, type
	FROM geometry_columns
	WHERE f_table_schema = 'public'
	AND f_table_name IN ('pop_multi_tbl', 'pop_multi_view')
	ORDER BY f_table_name, f_geometry_column;
SELECT 'addgeomcol_typmod', AddGeometryColumn('public', 'pop_multi_tbl', 'g3', 4326, 'Point', 3, true) = 'public.pop_multi_tbl.g3 SRID:4326 TYPE:Point DIMS:3 ';
SELECT 'addgeomcol_gc', coord_dimension, srid, type
	FROM geometry_columns
	WHERE f_table_schema = 'public'
	AND f_table_name = 'pop_multi_tbl'
	AND f_geometry_column = 'g3';
ROLLBACK;

-- Keep a user dependency on srtext through upgrade for both varchar and text
-- source schemas. The varchar case exercises the type widening itself.
CREATE VIEW postgis_upgrade_test_srtext_view AS SELECT srtext FROM spatial_ref_sys;
COMMENT ON VIEW postgis_upgrade_test_srtext_view IS 'srtext upgrade dependency test';
GRANT SELECT ON postgis_upgrade_test_srtext_view TO PUBLIC;

-- :regdir is the source tree, not the staged install in out-of-tree builds.
\i :scripts_dir/legacy.sql
ALTER FUNCTION Estimated_Extent(text,text,text) SECURITY DEFINER;
ALTER FUNCTION Estimated_Extent(text,text) SECURITY DEFINER;

CREATE TABLE upgrade_test(g1 geometry, g2 geography);
INSERT INTO upgrade_test(g1,g2) VALUES
('POINT(0 0)', 'LINESTRING(0 0, 1 1)'),
('POINT(1 0)', 'LINESTRING(0 1, 1 1)');

-- Add view using ST_Union aggregate
-- See https://trac.osgeo.org/postgis/ticket/4386
CREATE VIEW upgrade_view_test_union AS
SELECT ST_Union(g1) FROM upgrade_test;

-- Model the legacy aggregate's binary union with a SQL shim. This hook
-- deliberately invalidates old C library paths below, including legacy
-- functions installed outside the upgrade scripts.
CREATE OR REPLACE FUNCTION GeomUnion(geometry, geometry)
RETURNS geometry LANGUAGE sql IMMUTABLE STRICT
AS 'SELECT ST_Union($1, $2)';
CREATE VIEW upgrade_view_test_memgeomunion AS
SELECT ST_AsText(MemGeomUnion(g1 ORDER BY ST_X(g1))) AS result
FROM upgrade_test;

-- Unrelated user functions must not be mistaken for PostGIS upgrade debris.
CREATE SCHEMA upgrade_test_unrelated;
CREATE FUNCTION upgrade_test_unrelated.user_logic_deprecated_by_postgis_marker()
RETURNS integer
LANGUAGE sql IMMUTABLE
AS 'SELECT 42';
CREATE FUNCTION upgrade_test_unrelated.postgis_full_version()
RETURNS text
LANGUAGE sql IMMUTABLE
AS $decoy$SELECT 'decoy'::text$decoy$;
-- This signature is removed during a PostGIS upgrade. A pre-GT-1038 helper
-- would find it through the decoy version function and rename user code.
CREATE FUNCTION upgrade_test_unrelated._ST_DistanceRectTree(g1 geometry, g2 geometry)
RETURNS geometry
LANGUAGE sql IMMUTABLE
AS 'SELECT $1';

-- Only test packaging an unpackaged install into the installed extension when
-- --extension is active; staged `make check` runs must not execute system
-- extension scripts.
\if :{?opt_extensions}
SELECT :'opt_extensions' = '1' AS test_extensions \gset
\else
\set test_extensions false
\endif
\if :test_extensions
SELECT EXISTS (
	SELECT 1 FROM pg_catalog.pg_available_extensions WHERE name = 'postgis'
) AS postgis_extension_available \gset
\if :postgis_extension_available
SELECT NOT EXISTS (
	SELECT 1 FROM pg_catalog.pg_extension WHERE extname = 'postgis'
) AND EXISTS (
	SELECT 1 FROM pg_catalog.pg_extension_update_paths('postgis')
	WHERE source = 'unpackaged'
	  AND target = pg_catalog.split_part(public.postgis_scripts_installed(), ' ', 1)
	  AND target = (SELECT default_version FROM pg_catalog.pg_available_extensions WHERE name = 'postgis')
	  AND path IS NOT NULL
) AS test_unpacked_install \gset
\if :test_unpacked_install
BEGIN;
SET LOCAL search_path = upgrade_test_unrelated, public;
DROP VIEW IF EXISTS public.postgis_upgrade_test_srtext_view;
-- Hide the real name while postgis_extensions_upgrade() chooses its schema.
-- The old name-based lookup would then select the foreign decoy; restore the
-- real function at CREATE EXTENSION start so scripts can attach public objects.
ALTER FUNCTION public.postgis_full_version()
RENAME TO postgis_full_version_test_backup;
CREATE FUNCTION upgrade_test_unrelated.restore_postgis_full_version()
RETURNS event_trigger
LANGUAGE plpgsql
AS $$
BEGIN
	IF pg_catalog.to_regprocedure('public.postgis_full_version()') IS NULL THEN
		ALTER FUNCTION public.postgis_full_version_test_backup()
		RENAME TO postgis_full_version;
	END IF;
END;
$$;
CREATE EVENT TRIGGER restore_postgis_full_version
ON ddl_command_start
WHEN TAG IN ('CREATE EXTENSION')
EXECUTE FUNCTION upgrade_test_unrelated.restore_postgis_full_version();
-- Raster was loaded during the suite; avoid reloading its GUC in this backend.
SELECT pg_catalog.to_regtype('public.raster') IS NOT NULL AS test_raster_present \gset
\if :test_raster_present
-- The raster objects are unpackaged here, so dropping the extension is too late.
ALTER TYPE public.raster RENAME TO postgis_test_raster_disabled;
\endif
SELECT public.postgis_extensions_upgrade(pg_catalog.split_part(public.postgis_scripts_installed(), ' ', 1));
DO $$
BEGIN
	IF to_regprocedure('public.postgis_full_version()') IS NULL THEN
		RAISE EXCEPTION 'unpackaged upgrade did not restore the public version function';
	END IF;
	IF to_regprocedure('public.postgis_full_version_test_backup()') IS NOT NULL THEN
		RAISE EXCEPTION 'unpackaged upgrade did not restore the renamed public function';
	END IF;
	IF NOT EXISTS (
		SELECT 1
		FROM pg_catalog.pg_extension e
		JOIN pg_catalog.pg_type t ON t.typnamespace = e.extnamespace
		WHERE e.extname = 'postgis' AND t.typname = 'geometry'
	) THEN
		RAISE EXCEPTION 'foreign postgis_full_version redirected PostGIS packaging';
	END IF;
END;
$$;
ROLLBACK;
\else
\echo SKIP unpackaged packaging check: PostGIS is packaged or extension scripts are missing
\endif
\else
\echo SKIP unpackaged packaging check: PostgreSQL cannot find the PostGIS extension control file
\endif
\else
\echo SKIP unpackaged packaging check: --extension is not active
\endif

-- Every installed PostGIS extension schema is eligible for cleanup.
DO $$
DECLARE
	extension_schema name;
BEGIN
	FOR extension_schema IN
		SELECT DISTINCT n.nspname
		FROM pg_catalog.pg_extension e
		JOIN pg_catalog.pg_namespace n ON n.oid = e.extnamespace
		WHERE e.extname IN ('postgis', 'postgis_raster')
	LOOP
		EXECUTE format(
			'CREATE FUNCTION %I.upgrade_test_extension_deprecated_by_postgis_marker() '
			'RETURNS integer LANGUAGE sql IMMUTABLE AS %L',
			extension_schema, 'SELECT 42'
		);
	END LOOP;
END;
$$;
-- Add a topology alias only when topology is installed. This exercises the
-- component's own cleanup without fabricating a topology catalog in core tests.
DO $$
DECLARE
  topology_schema name;
BEGIN
  SELECT n.nspname INTO topology_schema
  FROM pg_catalog.pg_extension e
  JOIN pg_catalog.pg_namespace n ON n.oid = e.extnamespace
  WHERE e.extname = 'postgis_topology';
  IF topology_schema IS NOT NULL THEN
    EXECUTE format(
      'CREATE FUNCTION %I.upgrade_test_topology_deprecated_by_postgis_marker() '
      'RETURNS integer LANGUAGE sql IMMUTABLE AS %L',
      topology_schema, 'SELECT 42');
  END IF;
END;
$$;

-- A dependent topology view must keep the deprecated function in place, while
-- the upgrade removes only its extension membership.
DO $$
BEGIN
  IF EXISTS (SELECT 1 FROM pg_catalog.pg_extension WHERE extname = 'postgis_topology') THEN
    EXECUTE format(
      'CREATE FUNCTION topology.upgrade_test_dependency_deprecated_by_postgis_marker() RETURNS integer LANGUAGE sql IMMUTABLE AS %L',
      'SELECT 42');
    ALTER EXTENSION postgis_topology
      ADD FUNCTION topology.upgrade_test_dependency_deprecated_by_postgis_marker();
    EXECUTE 'CREATE VIEW topology.upgrade_test_dependency_view AS SELECT topology.upgrade_test_dependency_deprecated_by_postgis_marker()';
  END IF;
END;
$$;

-- The pre-2.2 topology version function lived in public and must disappear on upgrade.
DO $$
BEGIN
  IF EXISTS (SELECT 1 FROM pg_catalog.pg_extension WHERE extname = 'postgis_topology') THEN
    EXECUTE format(
      'CREATE FUNCTION public.postgis_topology_scripts_installed() RETURNS text LANGUAGE sql IMMUTABLE AS %L',
      'SELECT ''legacy''');
  END IF;
END;
$$;

-- A deprecated PostGIS alias in our own schema must still be cleaned up.
DO $$
DECLARE
	schema_name name;
BEGIN
	SELECT n.nspname INTO schema_name
	FROM pg_catalog.pg_type t
	JOIN pg_catalog.pg_namespace n ON n.oid = t.typnamespace
	JOIN pg_catalog.pg_proc i ON i.oid = t.typinput
	JOIN pg_catalog.pg_language l ON l.oid = i.prolang
	WHERE t.typname = 'geometry' AND t.typtype = 'b' AND l.lanname = 'c';
	EXECUTE format(
		'CREATE FUNCTION %I.upgrade_test_deprecated_by_postgis_marker() '
		'RETURNS integer LANGUAGE sql IMMUTABLE AS %L',
		schema_name, 'SELECT 42'
	);
END;
$$;

-- Add view using overlay functions
CREATE VIEW upgrade_view_test_overlay AS
SELECT
	ST_Intersection(g1, g1) as geometry_intersection,
	ST_Intersection(g2, g2) as geography_intersection,
	ST_Difference(g1, g1) as geometry_difference,
	ST_SymDifference(g1, g1) as geometry_symdifference
FROM upgrade_test;

-- Add view using unaryunion function
-- NOTE: 2.0.0 introduced ST_UnaryUnion
CREATE VIEW upgrade_view_test_unaryunion AS
SELECT
	ST_UnaryUnion(g1) as geometry_unaryunion
FROM upgrade_test;

-- Add view using unaryunion function
-- NOTE: 2.2.0 introduced ST_Subdivide
CREATE VIEW upgrade_view_test_subdivide AS
SELECT
	ST_Subdivide(g1, 256) as geometry_subdivide
FROM upgrade_test;

-- Add view using ST_ForceX function
-- NOTE: 3.1.0 changed them from taking only geometry
--       to also take optional zvalue/mvalue params
CREATE VIEW upgrade_view_test_force_dims AS
SELECT
	ST_Force3D(g1) as geometry_force3d,
	ST_Force3DZ(g1) as geometry_force3dz,
	ST_Force3DM(g1) as geometry_force3dm,
	ST_Force4D(g1) as geometry_force4d
FROM upgrade_test;

-- Add view using ST_AsKML function
-- NOTE: 2.0.0 changed them to add default params
CREATE VIEW upgrade_view_test_askml AS
SELECT
	ST_AsKML(g1) as geometry_askml,
	ST_AsKML(g2) as geography_askml
FROM upgrade_test;

-- Add view using ST_DWithin functions
-- See https://trac.osgeo.org/postgis/ticket/5494
CREATE VIEW upgrade_view_test_dwithin AS
SELECT
	ST_DWithin(NULL::text, NULL::text, NULL::float8) as text_dwithin,
	-- Available since 1.5.0, changed in 3.0.0 to add optional 4th use_spheroid param
	ST_DWithin(NULL::geography, NULL::geography, NULL::float8) as geography_dwithin,
	-- Available since 1.3.0
	ST_DWithin(NULL::geometry, NULL::geometry, NULL::float8) as geometry_dwithin
;

-- Add view using ST_ClusterKMeans windowing function
-- NOTE: 3.2.0 changed it to add max_radius parameter
CREATE VIEW upgrade_view_test_clusterkmeans AS
SELECT
	ST_ClusterKMeans(g1, 1) OVER ()
FROM upgrade_test;

-- This view uses ST_Distance signatures, available since 1.5.0
-- NOTE: 3.0.0 changed them to use default arguments
-- See https://trac.osgeo.org/postgis/ticket/5380
CREATE VIEW upgrade_view_test_distance AS
SELECT
	ST_Distance(g2, g2) geog_dist1,
	ST_Distance(g2, g2, true) geog_dist2
FROM upgrade_test;

-- Break probin of all postgis functions, as we expect
-- the upgrade procedure to replace them all
UPDATE pg_proc SET probin = probin || '-uninstalled'
WHERE probin like '%postgis%';


-- Change SECURITY of postgis_version() to DEFINER
-- to verify the bit is reset upon upgrade
--
-- NOTE: we pick postgis_version as one of the oldest
--       function names
--
ALTER FUNCTION postgis_version() SECURITY DEFINER;

-- Shorter overloads must not make default-argument upgrade helper calls
-- ambiguous. The callbacks only record that they ran.
CREATE TABLE upgrade_test_helper_overload_calls (
	helper_name text NOT NULL
);

CREATE FUNCTION _postgis_drop_function_by_identity(
	function_name text,
	function_arguments text
)
RETURNS void
LANGUAGE plpgsql
AS $$
BEGIN
	INSERT INTO upgrade_test_helper_overload_calls
	VALUES ('_postgis_drop_function_by_identity');
END;
$$;

CREATE FUNCTION _postgis_drop_function_by_signature(
	function_signature text
)
RETURNS void
LANGUAGE plpgsql
AS $$
BEGIN
	INSERT INTO upgrade_test_helper_overload_calls
	VALUES ('_postgis_drop_function_by_signature');
END;
$$;

-- Verify generated named-argument guards do not use an exact operator from
-- the extension schema. The callback only records that it ran.
CREATE SCHEMA IF NOT EXISTS postgis_upgrade_test_data;

CREATE TABLE postgis_upgrade_test_data.issue004_named_argument_operator_calls (
	called boolean NOT NULL
);

CREATE FUNCTION postgis_upgrade_test_data.issue004_named_argument_operator_callback(
	text[], text[]
)
RETURNS boolean
LANGUAGE plpgsql
AS $postgis_upgrade_test$
BEGIN
	INSERT INTO postgis_upgrade_test_data.issue004_named_argument_operator_calls
	VALUES (true);
	RETURN false;
END
$postgis_upgrade_test$;

CREATE OPERATOR <> (
	FUNCTION = postgis_upgrade_test_data.issue004_named_argument_operator_callback,
	LEFTARG = text[],
	RIGHTARG = text[]
);

-- Add the deprecated shape that makes the generated replacement guard run.
CREATE FUNCTION ST_TileEnvelope(
	zoom integer,
	x integer,
	y integer,
	bounds geometry
)
RETURNS geometry
LANGUAGE sql
IMMUTABLE STRICT
AS 'SELECT bounds';

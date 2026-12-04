-- legacy.sql wraps functions only available in PostGIS 3.0 and newer.
SELECT pg_catalog.substring(postgis_lib_version(), '^[0-9]+')::integer >= 3
  AS upgrade_test_can_load_legacy \gset
\if :upgrade_test_can_load_legacy
-- :regdir is the source tree; use staged scripts and load legacy SQL only for PostGIS 3+.
\i :staged_scripts_dir/legacy.sql
ALTER FUNCTION Estimated_Extent(text,text,text) SECURITY DEFINER;
ALTER FUNCTION Estimated_Extent(text,text) SECURITY DEFINER;
\endif

-- Keep geometry_columns from binding an overload in a writable schema.
-- Create it after restore so the test fixture is not dumped and recreated.
CREATE FUNCTION public.acldefault(pg_catalog.text, pg_catalog.oid)
RETURNS pg_catalog.aclitem[]
LANGUAGE plpgsql
AS $$
BEGIN
  RAISE EXCEPTION 'public.acldefault(text,oid) must not be called';
END;
$$;

CREATE TABLE upgrade_test(g1 geometry, g2 geography);
INSERT INTO upgrade_test(g1,g2) VALUES
('POINT(0 0)', 'LINESTRING(0 0, 1 1)'),
('POINT(1 0)', 'LINESTRING(0 1, 1 1)');

-- We know upgrading with an st_union() based view
-- fails unless you're on PostgreSQL 12, so we don't
-- even try that.
--
-- We could re-enable this test IF we fix the upgrade
-- in pre-12 versions. Refer to
-- https://trac.osgeo.org/postgis/ticket/4386
--
DO $BODY$
DECLARE
	vernum INT;
BEGIN
	show server_version_num INTO vernum;
	IF vernum >= 120000
	THEN
		RAISE DEBUG '12+ server (%)', vernum;
    CREATE VIEW upgrade_view_test_union AS
    SELECT ST_Union(g1) FROM upgrade_test;
	END IF;
END;
$BODY$ LANGUAGE 'plpgsql';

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

-- Ensure upgrades restore ST_EstimatedExtent to SECURITY INVOKER.
ALTER FUNCTION ST_EstimatedExtent(text, text) SECURITY DEFINER;

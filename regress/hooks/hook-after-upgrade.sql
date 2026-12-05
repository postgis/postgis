DROP VIEW IF EXISTS upgrade_view_test_overlay;
DROP VIEW IF EXISTS upgrade_view_test_unaryunion;
DROP VIEW IF EXISTS upgrade_view_test_subdivide;
DROP VIEW IF EXISTS upgrade_view_test_union;
DROP VIEW IF EXISTS upgrade_view_test_force_dims;
DROP VIEW IF EXISTS upgrade_view_test_askml;
DROP VIEW IF EXISTS upgrade_view_test_dwithin;
DROP VIEW IF EXISTS upgrade_view_test_clusterkmeans;
DROP VIEW IF EXISTS upgrade_view_test_distance;
DROP TABLE IF EXISTS upgrade_test;

-- Drop functions deprecated on upgrade
DROP FUNCTION IF EXISTS st_force3dz_deprecated_by_postgis_301(geometry);
DROP FUNCTION IF EXISTS st_force3d_deprecated_by_postgis_301(geometry);
DROP FUNCTION IF EXISTS st_force3dm_deprecated_by_postgis_301(geometry);
DROP FUNCTION IF EXISTS st_force4d_deprecated_by_postgis_301(geometry);
DROP FUNCTION IF EXISTS st_intersection_deprecated_by_postgis_301(geometry,geometry);
DROP FUNCTION IF EXISTS st_difference_deprecated_by_postgis_301(geometry,geometry);
DROP FUNCTION IF EXISTS st_symdifference_deprecated_by_postgis_301(geometry,geometry);
DROP FUNCTION IF EXISTS st_unaryunion_deprecated_by_postgis_301(geometry);
DROP FUNCTION IF EXISTS st_subdivide_deprecated_by_postgis_301(geometry,integer);
DROP FUNCTION IF EXISTS st_askml_deprecated_by_postgis_200(geometry,integer);
DROP FUNCTION IF EXISTS st_askml_deprecated_by_postgis_200(geography,integer);
DROP FUNCTION IF EXISTS st_dwithin_deprecated_by_postgis_300(geography,geography,float8);
DROP FUNCTION IF EXISTS st_dwithin_deprecated_by_postgis_300(text,text,float8);
DROP FUNCTION IF EXISTS st_clusterkmeans_deprecated_by_postgis_302(geometry,integer);
DROP FUNCTION IF EXISTS st_distance_deprecated_by_postgis_300(geography,geography);
-- This user function was created in the PostGIS schema before the upgrade;
-- it is intentionally not an extension member and must be removed explicitly.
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
	IF schema_name IS NOT NULL THEN
		EXECUTE pg_catalog.format('DROP FUNCTION IF EXISTS %I.upgrade_test_deprecated_by_postgis_marker()', schema_name);
	END IF;
END;
$$;
-- The dependent topology view keeps its deprecated function; drop both so
-- the extension can be uninstalled.
-- stable-3.3 upgrades do not retire these test aliases; drop them here.
DROP FUNCTION IF EXISTS public.postgis_topology_scripts_installed();
DO $$
DECLARE
	s name;
BEGIN
	FOR s IN SELECT DISTINCT n.nspname FROM pg_catalog.pg_proc p
		JOIN pg_catalog.pg_namespace n ON n.oid = p.pronamespace
		WHERE p.proname = 'upgrade_test_extension_deprecated_by_postgis_marker'
	LOOP
		EXECUTE pg_catalog.format('DROP FUNCTION %I.upgrade_test_extension_deprecated_by_postgis_marker()', s);
	END LOOP;
END;
$$;
DROP VIEW IF EXISTS topology.upgrade_test_dependency_view;
DROP FUNCTION IF EXISTS topology.upgrade_test_topology_deprecated_by_postgis_marker();
DO $$
BEGIN
	IF pg_catalog.to_regprocedure('topology.upgrade_test_dependency_deprecated_by_postgis_marker()') IS NOT NULL THEN
		IF EXISTS (SELECT 1 FROM pg_catalog.pg_depend
			WHERE classid = 'pg_catalog.pg_proc'::pg_catalog.regclass
			  AND objid = 'topology.upgrade_test_dependency_deprecated_by_postgis_marker()'::pg_catalog.regprocedure
			  AND deptype = 'e') THEN
			ALTER EXTENSION postgis_topology DROP FUNCTION topology.upgrade_test_dependency_deprecated_by_postgis_marker();
		END IF;
		DROP FUNCTION topology.upgrade_test_dependency_deprecated_by_postgis_marker();
	END IF;
END;
$$;
-- Remove user-schema fixtures created by the upgrade test.
DROP EVENT TRIGGER IF EXISTS restore_postgis_full_version;
DROP FUNCTION IF EXISTS upgrade_test_unrelated.restore_postgis_full_version();
DROP FUNCTION IF EXISTS public.postgis_full_version_test_backup();
DROP FUNCTION IF EXISTS upgrade_test_unrelated._st_distancerecttree(geometry, geometry);
DROP FUNCTION IF EXISTS upgrade_test_unrelated.user_logic_deprecated_by_postgis_marker();
DROP FUNCTION IF EXISTS upgrade_test_unrelated.postgis_full_version();
DROP SCHEMA IF EXISTS upgrade_test_unrelated;
\i :staged_scripts_dir/uninstall_legacy.sql

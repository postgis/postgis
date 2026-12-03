-- TODO: move all these views and tables under postgis_upgrade_test_data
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

-- Drop any upgrade test data
DROP SCHEMA IF EXISTS postgis_upgrade_test_data CASCADE;

-- The dependency fixture view keeps a deprecated function alive across the
-- upgrade: remove it first, or the function and the topology schema cannot go.
DO $$
BEGIN
	IF pg_catalog.to_regclass('topology.upgrade_test_dependency_view') IS NOT NULL THEN
		DROP VIEW topology.upgrade_test_dependency_view;
	END IF;
END;
$$;

-- Drop functions deprecated on upgrade
DO LANGUAGE 'plpgsql' $DROPALL$
DECLARE
	rec pg_catalog.pg_proc;
BEGIN
	FOR rec IN
		SELECT * FROM pg_catalog.pg_proc
		WHERE proname ~ '_deprecated_by_postgis'
	LOOP
		RAISE NOTICE 'Dropping function %', rec.oid::regprocedure;
		EXECUTE pg_catalog.format('DROP FUNCTION %s', rec.oid::regprocedure);
	END LOOP;
END;
$DROPALL$;
-- Remove user-schema fixtures created by the upgrade test.
DROP EVENT TRIGGER IF EXISTS restore_postgis_full_version;
DROP FUNCTION IF EXISTS upgrade_test_unrelated.restore_postgis_full_version();
DROP FUNCTION IF EXISTS public.postgis_full_version_test_backup();
DROP FUNCTION IF EXISTS upgrade_test_unrelated._st_distancerecttree(geometry, geometry);
DROP FUNCTION IF EXISTS upgrade_test_unrelated.user_logic_deprecated_by_postgis_marker();
DROP FUNCTION IF EXISTS upgrade_test_unrelated.postgis_full_version();
DROP SCHEMA IF EXISTS upgrade_test_unrelated;
\i :staged_scripts_dir/uninstall_legacy.sql

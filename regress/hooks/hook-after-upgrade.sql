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
\i :scripts_dir/uninstall_legacy.sql

DO $$
DECLARE
	attacker_oid oid := pg_catalog.to_regprocedure('public.acldefault(pg_catalog.text,pg_catalog.oid)')::oid;
	geom_cols regclass := pg_catalog.to_regclass('public.geometry_columns');
BEGIN
	-- Pinned catalog objects do not have normal dependency records.
	IF attacker_oid IS NOT NULL AND geom_cols IS NOT NULL AND EXISTS (
		SELECT 1
		FROM pg_catalog.pg_depend AS d
		JOIN pg_catalog.pg_rewrite AS r ON r.oid = d.objid
		WHERE d.classid = 'pg_catalog.pg_rewrite'::regclass
		  AND d.refclassid = 'pg_catalog.pg_proc'::regclass
		  AND d.refobjid = attacker_oid
		  AND r.ev_class = geom_cols
	) THEN
		RAISE EXCEPTION 'geometry_columns depends on public.acldefault(text,oid)';
	END IF;
END;
$$;

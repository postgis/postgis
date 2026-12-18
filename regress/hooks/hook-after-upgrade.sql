-- TODO: move all these views and tables under postgis_upgrade_test_data
DROP VIEW IF EXISTS upgrade_view_test_overlay;
DROP VIEW IF EXISTS upgrade_view_test_unaryunion;
DROP VIEW IF EXISTS upgrade_view_test_subdivide;
DROP VIEW IF EXISTS upgrade_view_test_union;

DO $$
BEGIN
    IF to_regclass('upgrade_view_test_memgeomunion') IS NOT NULL THEN
        IF (SELECT result FROM upgrade_view_test_memgeomunion) IS DISTINCT FROM 'MULTIPOINT((0 0),(1 0))' THEN
            RAISE EXCEPTION 'Legacy MemGeomUnion view changed during upgrade';
        END IF;
    END IF;
END;
$$;
DROP VIEW IF EXISTS upgrade_view_test_memgeomunion;
DROP VIEW IF EXISTS upgrade_view_test_force_dims;
DROP VIEW IF EXISTS upgrade_view_test_askml;
DROP VIEW IF EXISTS upgrade_view_test_dwithin;
DROP VIEW IF EXISTS upgrade_view_test_clusterkmeans;
DROP VIEW IF EXISTS upgrade_view_test_distance;
DROP TABLE IF EXISTS upgrade_test;

-- Drop any upgrade test data
DROP SCHEMA IF EXISTS postgis_upgrade_test_data CASCADE;

-- Drop deprecated functions
\i :regdir/hooks/drop-deprecated-functions.sql
-- :regdir is the source tree in out-of-tree builds, not the staged install.
\i :scripts_dir/uninstall_legacy.sql
-- Drop the SQL GeomUnion shim installed by hook-before-upgrade.sql, which
-- uninstall_legacy.sql intentionally preserves as a non-PostGIS function.
DROP FUNCTION IF EXISTS GeomUnion(geometry, geometry);
DROP VIEW IF EXISTS postgis_upgrade_test_srtext_view;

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

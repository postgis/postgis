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

DO $$
DECLARE
    postgis_schema_oid oid;
BEGIN
    SELECT extnamespace INTO postgis_schema_oid
    FROM pg_catalog.pg_extension WHERE extname = 'postgis';
    IF (SELECT count(*) FROM pg_catalog.pg_proc
        WHERE pronamespace = postgis_schema_oid AND proname = 'estimated_extent') <> 2
        OR EXISTS (
            SELECT 1 FROM pg_catalog.pg_proc
            WHERE pronamespace = postgis_schema_oid
                AND proname = 'estimated_extent' AND prosecdef
        ) THEN
        RAISE EXCEPTION 'legacy Estimated_Extent overloads must run as invoker after upgrade';
    END IF;
    IF pg_catalog.to_regclass('postgis_upgrade_test_srtext_view') IS NOT NULL THEN
        PERFORM srtext FROM postgis_upgrade_test_srtext_view LIMIT 1;
        DROP VIEW postgis_upgrade_test_srtext_view;
    END IF;
END;
$$;

\i :top_builddir/regress/00-regress-install/share/contrib/postgis/uninstall_legacy.sql

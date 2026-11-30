-- The regular PostGIS upgrade hook creates upgrade_test.  The regression
-- runner also invokes this shared hook after upgrading postgis_topology, where
-- that setup has not run (or has already been cleaned up).
DO $$
DECLARE
    postgis_schema_oid oid;
BEGIN
    IF pg_catalog.to_regclass('upgrade_test') IS NOT NULL THEN
        SELECT extnamespace INTO postgis_schema_oid
        FROM pg_catalog.pg_extension WHERE extname = 'postgis';
        IF postgis_schema_oid IS NOT NULL THEN
            IF NOT EXISTS (
                    SELECT 1 FROM pg_catalog.pg_proc
                    WHERE pronamespace = postgis_schema_oid AND proname = 'estimated_extent'
                ) OR EXISTS (
                    SELECT 1 FROM pg_catalog.pg_proc
                    WHERE pronamespace = postgis_schema_oid
                        AND proname = 'estimated_extent' AND prosecdef
                ) THEN
                RAISE EXCEPTION 'legacy Estimated_Extent overloads must remain and run as invoker after upgrade';
            END IF;
        END IF;
    END IF;
END;
$$;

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
BEGIN
    IF pg_catalog.to_regclass('postgis_upgrade_test_srtext_view') IS NOT NULL THEN
        PERFORM srtext FROM postgis_upgrade_test_srtext_view LIMIT 1;
        DROP VIEW postgis_upgrade_test_srtext_view;
    END IF;
END;
$$;

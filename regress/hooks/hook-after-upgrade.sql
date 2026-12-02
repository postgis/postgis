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

-- Drop deprecated functions
\i :regdir/hooks/drop-deprecated-functions.sql
-- The 3.6 unpackaged update path does not run the newer object-resolution
-- assertion hook; remove its user-schema fixtures after the upgrade check.
DROP EVENT TRIGGER IF EXISTS restore_postgis_full_version;
DROP FUNCTION IF EXISTS upgrade_test_unrelated.restore_postgis_full_version();
DROP FUNCTION IF EXISTS public.postgis_full_version_test_backup();
DROP FUNCTION IF EXISTS upgrade_test_unrelated._st_distancerecttree(geometry, geometry);
DROP FUNCTION IF EXISTS upgrade_test_unrelated.user_logic_deprecated_by_postgis_marker();
DROP FUNCTION IF EXISTS upgrade_test_unrelated.postgis_full_version();
DROP SCHEMA IF EXISTS upgrade_test_unrelated;
-- :regdir is the source tree in out-of-tree builds, not the staged install.
\i :staged_scripts_dir/uninstall_legacy.sql

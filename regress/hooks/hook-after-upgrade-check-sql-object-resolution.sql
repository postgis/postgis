-- These assertions require the fixtures created by hook-before-upgrade.sql.
-- Use the script version: hook-before-upgrade.sql deliberately breaks C probin
-- paths, so postgis_lib_version() could load a system library instead.

DO $$
BEGIN
	IF (SELECT count(*) FROM pg_proc WHERE proname = 'estimated_extent') <> 2
		OR EXISTS (
			SELECT 1 FROM pg_proc
			WHERE proname = 'estimated_extent' AND prosecdef
		) THEN
		RAISE EXCEPTION 'legacy Estimated_Extent overloads must run as invoker after upgrade';
	END IF;
END;
$$;

-- A server-version guard was tried first, but no PostgreSQL version supported
-- by master would satisfy it. Check for the actual unpackaged update path.
-- pg_extension_update_paths raises if PostgreSQL cannot see the extension
-- control file; probe availability first instead of treating that as a test error.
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
	  AND path IS NOT NULL
) AS test_unpacked_install \gset
\else
\set test_unpacked_install false
\echo SKIP unpackaged packaging check: PostgreSQL cannot find the PostGIS extension control file
\endif
\if :test_unpacked_install
BEGIN;
SET LOCAL search_path = upgrade_test_unrelated, public;

DO $$
BEGIN
  IF pg_catalog.to_regclass('public.postgis_upgrade_test_srtext_view') IS NOT NULL THEN
    IF (SELECT atttypid FROM pg_catalog.pg_attribute
        WHERE attrelid = 'public.spatial_ref_sys'::pg_catalog.regclass
          AND attname = 'srtext' AND NOT attisdropped)
       <> 'pg_catalog.text'::pg_catalog.regtype THEN
      RAISE EXCEPTION 'spatial_ref_sys.srtext was not widened to text';
    END IF;
    IF pg_catalog.obj_description(
         'public.postgis_upgrade_test_srtext_view'::pg_catalog.regclass,
         'pg_class') <> 'srtext upgrade dependency test'
       OR NOT EXISTS (
         SELECT 1 FROM pg_catalog.pg_class relation,
           LATERAL pg_catalog.aclexplode(relation.relacl) privilege
         WHERE relation.oid = 'public.postgis_upgrade_test_srtext_view'::pg_catalog.regclass
           AND privilege.grantee = 0 AND privilege.privilege_type = 'SELECT'
       ) THEN
      RAISE EXCEPTION 'srtext view comment or PUBLIC grant was not preserved';
    END IF;
    PERFORM srtext FROM public.postgis_upgrade_test_srtext_view LIMIT 1;
    DROP VIEW public.postgis_upgrade_test_srtext_view;
  END IF;
END;
$$;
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

-- The assertion block rolls back; remove its fixture outside that transaction.
DROP VIEW IF EXISTS public.postgis_upgrade_test_srtext_view;

DO $$
BEGIN
	IF to_regprocedure(
		'upgrade_test_unrelated.user_logic_deprecated_by_postgis_marker()'
	) IS NULL THEN
		RAISE EXCEPTION 'upgrade removed a function outside the PostGIS schemas';
	END IF;
	IF to_regprocedure('upgrade_test_unrelated.postgis_full_version()') IS NULL THEN
		RAISE EXCEPTION 'upgrade removed the foreign postgis_full_version decoy';
	END IF;
	IF to_regprocedure(
		'upgrade_test_unrelated._st_distancerecttree(geometry,geometry)'
	) IS NULL THEN
		RAISE EXCEPTION 'upgrade renamed a function in the foreign postgis_full_version schema';
	END IF;
	IF EXISTS (
		SELECT 1
		FROM (
			SELECT DISTINCT e.extnamespace
			FROM pg_catalog.pg_extension e
			WHERE e.extname IN ('postgis', 'postgis_raster')
		) installed
		JOIN pg_catalog.pg_proc p ON p.pronamespace = installed.extnamespace
		WHERE p.proname = 'upgrade_test_extension_deprecated_by_postgis_marker'
	) THEN
		RAISE EXCEPTION 'upgrade did not clean a deprecated alias in an installed PostGIS namespace';
	END IF;
	IF EXISTS (SELECT 1 FROM pg_catalog.pg_proc WHERE oid = to_regprocedure('public.postgis_topology_scripts_installed()')) THEN
		RAISE EXCEPTION 'topology upgrade left its historical public version function';
	END IF;

	IF EXISTS (
		SELECT 1
		FROM pg_catalog.pg_extension e
		JOIN pg_catalog.pg_namespace n ON n.oid = e.extnamespace
		JOIN pg_catalog.pg_proc p ON p.pronamespace = n.oid
		WHERE e.extname = 'postgis_topology'
		  AND p.proname = 'upgrade_test_topology_deprecated_by_postgis_marker'
	) THEN
		RAISE EXCEPTION 'topology upgrade did not clean its deprecated alias';
	END IF;
	IF pg_catalog.to_regprocedure(
		'topology.upgrade_test_dependency_deprecated_by_postgis_marker()'
	) IS NOT NULL THEN
		IF pg_catalog.to_regclass('topology.upgrade_test_dependency_view') IS NULL THEN
			RAISE EXCEPTION 'topology upgrade removed a deprecated function required by a view';
		END IF;
		IF EXISTS (
			SELECT 1 FROM pg_catalog.pg_depend d
			JOIN pg_catalog.pg_extension e ON e.oid = d.refobjid
			WHERE d.refclassid = 'pg_catalog.pg_extension'::pg_catalog.regclass
			  AND d.classid = 'pg_catalog.pg_proc'::pg_catalog.regclass
			  AND d.objid = pg_catalog.to_regprocedure(
				'topology.upgrade_test_dependency_deprecated_by_postgis_marker()')
			  AND d.deptype = 'e' AND e.extname = 'postgis_topology'
		) THEN
			RAISE EXCEPTION 'topology upgrade retained membership for a deprecated dependent function';
		END IF;
		DROP VIEW topology.upgrade_test_dependency_view;
		DROP FUNCTION topology.upgrade_test_dependency_deprecated_by_postgis_marker();
	END IF;

	IF EXISTS (
		SELECT 1
		FROM pg_catalog.pg_proc p
		JOIN pg_catalog.pg_type t ON t.typnamespace = p.pronamespace
		WHERE p.proname = 'upgrade_test_deprecated_by_postgis_marker'
		  AND t.typname = 'geometry'
	) THEN
		RAISE EXCEPTION 'upgrade did not clean a deprecated PostGIS alias';
	END IF;
	IF EXISTS (SELECT 1 FROM upgrade_test_helper_overload_calls) THEN
		RAISE EXCEPTION 'upgrade helper overload was called';
	END IF;
	IF pg_catalog.to_regnamespace('upgrade_test_unrelated') IS NOT NULL THEN
		DROP EVENT TRIGGER IF EXISTS restore_postgis_full_version;
		DROP FUNCTION IF EXISTS upgrade_test_unrelated.restore_postgis_full_version();
		DROP FUNCTION IF EXISTS public.postgis_full_version_test_backup();
		DROP FUNCTION upgrade_test_unrelated._st_distancerecttree(geometry, geometry);
		DROP FUNCTION upgrade_test_unrelated.user_logic_deprecated_by_postgis_marker();
		DROP FUNCTION upgrade_test_unrelated.postgis_full_version();
		DROP SCHEMA upgrade_test_unrelated;
	END IF;
END;
$$;

DROP FUNCTION _postgis_drop_function_by_identity(text, text);
DROP FUNCTION _postgis_drop_function_by_signature(text);
DROP TABLE upgrade_test_helper_overload_calls;

DO LANGUAGE plpgsql $postgis_upgrade_test$
BEGIN
	IF EXISTS (
		SELECT 1
		FROM postgis_upgrade_test_data.issue004_named_argument_operator_calls
	)
	THEN
		RAISE EXCEPTION
			'generated named-argument guard used the test text-array operator';
	END IF;

	-- The replacement must leave the supported function available.
	PERFORM ST_TileEnvelope(0, 0, 0);
END
$postgis_upgrade_test$;

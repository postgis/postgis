-- TODO: move all these views and tables under postgis_upgrade_test_data

-- The topology view must keep its deprecated function through upgrade, but
-- both fixtures must be removed before uninstall tests drop the topology schema.
DO $$
BEGIN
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
END;
$$;

DO $upgrade_test_operator$
BEGIN
	IF pg_catalog.to_regclass('public.upgrade_test_operator_calls') IS NOT NULL THEN
		IF EXISTS (SELECT 1 FROM public.upgrade_test_operator_calls) THEN
			RAISE EXCEPTION 'generated upgrade selected a non-catalog integer-array operator';
		END IF;
	END IF;
END
$upgrade_test_operator$;

DROP OPERATOR IF EXISTS public.< (integer[], integer[]);
DROP FUNCTION IF EXISTS public.upgrade_test_integer_array_lt(integer[], integer[]);
DROP TABLE IF EXISTS public.upgrade_test_operator_calls;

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

DO $$
BEGIN
	IF pg_catalog.to_regclass('upgrade_test_identity_helper_call') IS NOT NULL THEN
		IF NOT EXISTS (
			SELECT 1
			FROM pg_catalog.pg_proc AS p
			WHERE p.oid = pg_catalog.to_regprocedure(
				'_postgis_drop_function_by_identity(text,text)'
			)
		) THEN
			RAISE EXCEPTION 'identity-helper collision function is absent';
		END IF;

		IF EXISTS (SELECT 1 FROM upgrade_test_identity_helper_call) THEN
			RAISE EXCEPTION 'identity-helper collision function ran';
		END IF;
	END IF;
END;
$$;

DROP FUNCTION IF EXISTS _postgis_drop_function_by_identity(text, text);
DROP TABLE IF EXISTS upgrade_test_identity_helper_call;

\i :regdir/hooks/issue-009-signature-helper-after.sql

DO LANGUAGE plpgsql $postgis_upgrade_test$
BEGIN
	IF pg_catalog.to_regclass(
		'postgis_upgrade_test_data.issue004_named_argument_operator_calls'
	) IS NOT NULL THEN
		IF EXISTS (
			SELECT 1
			FROM postgis_upgrade_test_data.issue004_named_argument_operator_calls
		) THEN
			RAISE EXCEPTION
				'generated named-argument guard used the test text-array operator';
		END IF;
	END IF;

	-- The replacement must leave the supported function available.
	PERFORM ST_TileEnvelope(0, 0, 0);
END
$postgis_upgrade_test$;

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

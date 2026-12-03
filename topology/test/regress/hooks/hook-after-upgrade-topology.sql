SELECT * FROM topology.layer;
\d upgrade_test.feature

DO $test$
BEGIN
  IF EXISTS (SELECT 1 FROM upgrade_test.domain_trigger_audit) THEN
    RAISE EXCEPTION 'domain storage rewrite fired an application UPDATE trigger';
  END IF;
END
$test$;

DO $test$
BEGIN
  -- Absent where the fixture cannot be created: see hook-before-upgrade-topology.sql
  IF pg_catalog.to_regclass('upgrade_test.domain_generated_carrier') IS NOT NULL THEN
    IF NOT EXISTS (
      SELECT 1 FROM upgrade_test.domain_generated_carrier
      WHERE source::text = '{{2,3}}' AND val::text = '{{2,3}}'
    ) THEN
      RAISE EXCEPTION 'topology upgrade did not refresh a stored generated domain column';
    END IF;
  END IF;
END
$test$;

DO $$
DECLARE
	call_count integer;
BEGIN
	SELECT calls.call_count
	INTO call_count
	FROM public.upgrade_test_pg_get_function_result_calls AS calls;

	IF call_count <> 0 THEN
		RAISE EXCEPTION
			'public.pg_get_function_result(regprocedure) was called % time(s) during extension upgrade',
			call_count;
	END IF;
END;
$$ LANGUAGE plpgsql;

DROP FUNCTION public.pg_get_function_result(regprocedure);
DROP TABLE public.upgrade_test_pg_get_function_result_calls;

DO $test$
BEGIN
	IF EXISTS (
		SELECT 1 FROM public.upgrade_add_column_overload_marker
	) THEN
		RAISE EXCEPTION
			'postgis_topology update called the public text overload';
	END IF;
END
$test$;

DROP FUNCTION public._postgis_add_column_to_table(
	text, text, text, boolean, text, text
);
DROP TABLE public.upgrade_add_column_overload_marker;

DO $postgis_upgrade_test$
BEGIN
	IF EXISTS (
		SELECT 1
		FROM upgrade_test.domain_constraint_callback
	) THEN
		RAISE EXCEPTION 'Topology upgrade invoked a non-catalog domain constraint callback';
	END IF;
END
$postgis_upgrade_test$;

DROP FUNCTION public.array_upper(bigint[], integer);
DROP FUNCTION public.array_lower(bigint[], integer);

-- See https://trac.osgeo.org/postgis/ticket/5102
SELECT topology.CopyTopology('upgrade_test', 'upgrade_test_copy');
DO $test$
BEGIN
  IF NOT EXISTS (
    SELECT 1 FROM upgrade_test.domain_test
    WHERE a = '{1,2}'::topology.topoelement
      AND b = '{{2,3}}'::topology.topoelementarray
  ) THEN
    RAISE EXCEPTION 'topoelement domain storage was not rewritten';
  END IF;
END
$test$;

INSERT INTO upgrade_test.domain_test values (
  '{1,2}'::topology.topoelement,
  '{{2,3}}'::topology.topoelementarray
);

SELECT * FROM topology.layer;

INSERT INTO upgrade_test.domain_test values (
  '{1,2}'::topology.topoelement,
  '{{2,3}}'::topology.topoelementarray
);

SELECT * FROM upgrade_test.domain_test;
SELECT topology.DropTopology('upgrade_test');
SELECT topology.DropTopology('upgrade_test_copy');

-- Verify topology upgrade cleanup removed only extension membership for a
-- deprecated function that remains required by a user view, then remove the
-- fixture before the later DROP EXTENSION regression.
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

SET search_path = topology, public;
\i :regdir/hooks/issue-009-signature-helper-after.sql


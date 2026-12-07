SELECT topology.createTopology('upgrade_test');

-- Create some TopoGeometry data
CREATE TABLE upgrade_test.feature(id serial primary key);
SELECT topology.AddTopoGeometryColumn('upgrade_test', 'upgrade_test', 'feature', 'tg', 'linear');
INSERT INTO upgrade_test.feature(tg) SELECT topology.toTopoGeom('LINESTRING(0 0, 10 0)', 'upgrade_test', 1);
CREATE INDEX upgrade_test_feature_tg_id_idx ON upgrade_test.feature ( id(tg) );

-- Create some TopoGeometry data
CREATE TABLE upgrade_test.domain_test(a topology.topoelement, b topology.topoelementarray);
INSERT INTO upgrade_test.domain_test values (
  '{1,2}'::topology.topoelement,
  '{{2,3}}'::topology.topoelementarray
);

-- Rewriting domain columns during upgrade must not fire table-owned triggers.
CREATE TABLE upgrade_test.domain_trigger_audit(fired boolean NOT NULL);
CREATE TABLE upgrade_test.domain_trigger_carrier(val topology.topoelementarray);
INSERT INTO upgrade_test.domain_trigger_carrier
VALUES ('{{2,3}}'::topology.topoelementarray);
CREATE FUNCTION upgrade_test.record_domain_update()
RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
  INSERT INTO upgrade_test.domain_trigger_audit VALUES (true);
  RETURN NEW;
END;
$$;
CREATE TRIGGER domain_update_audit
AFTER UPDATE ON upgrade_test.domain_trigger_carrier
FOR EACH ROW EXECUTE FUNCTION upgrade_test.record_domain_update();

-- Stored generated domain columns must be refreshed without assigning to them.
-- Generated columns need PostgreSQL 12.
CREATE TABLE upgrade_test.domain_generated_fixture(created boolean NOT NULL);
INSERT INTO upgrade_test.domain_generated_fixture
VALUES (current_setting('server_version_num')::integer >= 120000);
DO $$
DECLARE
  old_check text;
BEGIN
  IF current_setting('server_version_num')::integer >= 120000 THEN
    EXECUTE $sql$
      CREATE TABLE upgrade_test.domain_generated_carrier (
        source topology.topoelementarray,
        val topology.topoelementarray
          GENERATED ALWAYS AS (source) STORED
      )$sql$;
    BEGIN
      INSERT INTO upgrade_test.domain_generated_carrier (source)
      VALUES ('{{2,3}}'::topology.topoelementarray);
    EXCEPTION WHEN check_violation THEN
      SELECT pg_catalog.pg_get_constraintdef(c.oid) INTO old_check
      FROM pg_catalog.pg_constraint c
      WHERE c.contypid = 'topology.topoelementarray'::regtype
        AND pg_catalog.pg_get_constraintdef(c.oid) ~ 'IS NOT NULL';
      IF current_setting('server_version_num')::integer < 140000
         AND old_check IS NOT NULL THEN
        -- PostgreSQL 12 and 13 check the generated-column domain before
        -- computing it, and the TopoElementArray domain of PostGIS 2.5 and
        -- 3.0 rejects the NULL seen at that point. Later domains and servers
        -- accept the row, so every other failure is still raised.
        DROP TABLE upgrade_test.domain_generated_carrier;
        UPDATE upgrade_test.domain_generated_fixture SET created = false;
      ELSE
        RAISE;
      END IF;
    END;
  END IF;
END
$$;

-- An unqualified pg_get_function_result(regprocedure) call in an upgrade
-- script can select this exact-match overload instead of the pg_catalog
-- function, whose argument is oid. Keep the overload harmless: record the
-- call and delegate to the intended function.
CREATE TABLE public.upgrade_test_pg_get_function_result_calls (
	call_count integer NOT NULL
);
INSERT INTO public.upgrade_test_pg_get_function_result_calls VALUES (0);

CREATE FUNCTION public.pg_get_function_result(function_oid regprocedure)
RETURNS text
LANGUAGE plpgsql
AS $$
BEGIN
	UPDATE public.upgrade_test_pg_get_function_result_calls
	SET call_count = call_count + 1;
	RETURN pg_catalog.pg_get_function_result(function_oid::oid);
END;
$$;

-- This harmless overload records an unsafe function-resolution result.
CREATE TABLE public.upgrade_add_column_overload_marker (
	called boolean NOT NULL
);

CREATE FUNCTION public._postgis_add_column_to_table(
	table_name text,
	column_name text,
	data_type text,
	is_not_null boolean,
	default_value text,
	deprecated_in_version text
)
RETURNS void
LANGUAGE plpgsql
AS $marker$
BEGIN
	INSERT INTO public.upgrade_add_column_overload_marker VALUES (true);
END
$marker$;

-- Keep the callback harmless. The after-upgrade hook rejects any marker row.
CREATE TABLE upgrade_test.domain_constraint_callback (
	callback_name text NOT NULL
);

CREATE FUNCTION public.array_upper(bigint[], integer)
RETURNS integer
LANGUAGE plpgsql
SECURITY INVOKER
AS $callback$
BEGIN
	INSERT INTO upgrade_test.domain_constraint_callback VALUES ('array_upper');
	RETURN pg_catalog.array_upper($1, $2);
END
$callback$;

CREATE FUNCTION public.array_lower(bigint[], integer)
RETURNS integer
LANGUAGE plpgsql
SECURITY INVOKER
AS $callback$
BEGIN
	INSERT INTO upgrade_test.domain_constraint_callback VALUES ('array_lower');
	RETURN pg_catalog.array_lower($1, $2);
END
$callback$;

SET search_path = topology, public;
\i :regdir/hooks/issue-009-signature-helper-before.sql

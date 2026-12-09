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

	IF NOT EXISTS (
		SELECT 1
		FROM information_schema.columns
		WHERE table_schema = 'topology'
		  AND table_name = 'topology'
		  AND column_name = 'useslargeids'
		  AND data_type = 'boolean'
		  AND is_nullable = 'NO'
		  AND column_default = 'false'
	) THEN
		RAISE EXCEPTION
			'postgis_topology update did not add useslargeids safely';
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

-- https://trac.osgeo.org/postgis/ticket/5983
DROP INDEX upgrade_test.upgrade_test_feature_tg_id_idx;
SELECT topology.FixCorruptTopoGeometryColumn(schema_name, table_name, feature_column)
    FROM topology.layer;

\d upgrade_test.feature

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

DO $$
BEGIN
    UPDATE upgrade_test.edge SET next_left_edge = -2, next_right_edge = 2
    WHERE edge_id = 1;

    IF NOT EXISTS (
        SELECT 1 FROM upgrade_test.edge_data
        WHERE edge_id = 1 AND abs_next_left_edge = 2 AND abs_next_right_edge = 2
    ) THEN
        RAISE EXCEPTION 'Topology extension upgrade did not install edge link synchronization';
    END IF;
END;
$$;

DO $edge_trigger_upgrade$
DECLARE
	inserted_edge_id bigint;
	returned_ids bigint[];
	stmt_counts bigint[];
	rule_count integer;
	base_trigger_count integer;
	view_trigger_count integer;
BEGIN
	SELECT pg_catalog.count(*)
	INTO rule_count
	FROM pg_catalog.pg_rewrite
	WHERE ev_class = 'upgrade_edge_triggers.edge'::regclass
	  AND rulename = 'edge_insert_rule';

	SELECT pg_catalog.count(*)
	INTO base_trigger_count
	FROM pg_catalog.pg_trigger
	WHERE tgrelid = 'upgrade_edge_triggers.edge_data'::regclass
	  AND tgname = 'edge_data_sync_links'
	  AND NOT tgisinternal;

	SELECT pg_catalog.count(*)
	INTO view_trigger_count
	FROM pg_catalog.pg_trigger
	WHERE tgrelid = 'upgrade_edge_triggers.edge'::regclass
	  AND tgname = 'edge_insert'
	  AND NOT tgisinternal;

	IF rule_count <> 1 OR base_trigger_count <> 1 OR view_trigger_count <> 1 THEN
		RAISE EXCEPTION
			'Topology upgrade installed rule/base/view counts %/%/%',
			rule_count, base_trigger_count, view_trigger_count;
	END IF;

	IF EXISTS (
		SELECT 1
		FROM pg_catalog.pg_depend dep
		JOIN pg_catalog.pg_extension ext ON ext.oid = dep.refobjid
		WHERE dep.deptype = 'e'
		  AND ext.extname = 'postgis_topology'
		  AND (
			(dep.classid = 'pg_catalog.pg_trigger'::regclass AND dep.objid IN (
				SELECT oid
				FROM pg_catalog.pg_trigger
				WHERE tgrelid IN (
					'upgrade_edge_triggers.edge'::regclass,
					'upgrade_edge_triggers.edge_data'::regclass
				)
				  AND NOT tgisinternal
			))
			OR
			(dep.classid = 'pg_catalog.pg_rewrite'::regclass AND dep.objid IN (
				SELECT oid
				FROM pg_catalog.pg_rewrite
				WHERE ev_class = 'upgrade_edge_triggers.edge'::regclass
				  AND rulename = 'edge_insert_rule'
			))
			OR
			(dep.classid = 'pg_catalog.pg_proc'::regclass AND dep.objid =
				'upgrade_edge_triggers._edge_insert()'::regprocedure)
		  )
	) THEN
		RAISE EXCEPTION 'Per-topology edge rule/trigger objects remain extension members';
	END IF;

	IF pg_catalog.obj_description('upgrade_edge_triggers._edge_insert()'::regprocedure, 'pg_proc')
	   IS DISTINCT FROM 'PostGIS topology edge view COPY insert helper' THEN
		RAISE EXCEPTION 'Topology upgrade did not tag _edge_insert() helper comment';
	END IF;

	-- Re-installing the managed helper after upgrade must succeed.
	PERFORM topology._install_edge_insert_trigger('upgrade_edge_triggers');

	INSERT INTO upgrade_edge_triggers.edge(
		edge_id, start_node, end_node,
		next_left_edge, next_right_edge,
		left_face, right_face, geom
	)
	VALUES (
		100, 100, 101, -100, 100, 0, 0,
		'LINESTRING(0 0, 1 0)'::geometry
	)
	RETURNING edge_id INTO inserted_edge_id;

	IF inserted_edge_id <> 100 OR NOT EXISTS (
		SELECT 1
		FROM upgrade_edge_triggers.edge_data
		WHERE edge_id = 100
		  AND abs_next_left_edge = 100
		  AND abs_next_right_edge = 100
	) THEN
		RAISE EXCEPTION 'Upgraded edge view insert did not maintain absolute links';
	END IF;

	CREATE TABLE upgrade_edge_triggers.stmt_audit(seq serial PRIMARY KEY, row_count bigint);
	CREATE FUNCTION upgrade_edge_triggers.audit_edge_stmt()
	RETURNS trigger
	LANGUAGE plpgsql AS $stmt$
	BEGIN
		INSERT INTO upgrade_edge_triggers.stmt_audit(row_count)
		SELECT pg_catalog.count(*) FROM new_rows;
		RETURN NULL;
	END
	$stmt$;
	CREATE TRIGGER audit_edge_stmt
		AFTER INSERT ON upgrade_edge_triggers.edge_data
		REFERENCING NEW TABLE AS new_rows
		FOR EACH STATEMENT
		EXECUTE FUNCTION upgrade_edge_triggers.audit_edge_stmt();

	INSERT INTO upgrade_edge_triggers.edge(
		edge_id, start_node, end_node,
		next_left_edge, next_right_edge,
		left_face, right_face, geom
	)
	SELECT
		v.edge_id, 100, 101, -v.edge_id, v.edge_id, 0, 0,
		'LINESTRING(0 0, 1 0)'::geometry
	FROM (VALUES (103), (104)) AS v(edge_id);

	SELECT pg_catalog.array_agg(row_count ORDER BY seq)
	INTO stmt_counts
	FROM upgrade_edge_triggers.stmt_audit;

	IF stmt_counts IS DISTINCT FROM ARRAY[2]::bigint[] THEN
		RAISE EXCEPTION 'Upgraded edge view INSERT SELECT statement trigger logged %, expected {2}', stmt_counts;
	END IF;

	TRUNCATE upgrade_edge_triggers.stmt_audit;
	WITH inserted AS (
		INSERT INTO upgrade_edge_triggers.edge(
			edge_id, start_node, end_node,
			next_left_edge, next_right_edge,
			left_face, right_face, geom
		)
		SELECT
			v.edge_id, 100, 101, -v.edge_id, v.edge_id, 0, 0,
			'LINESTRING(0 0, 1 0)'::geometry
		FROM (VALUES (105), (106)) AS v(edge_id)
		ORDER BY v.edge_id
		RETURNING edge_id
	)
	SELECT pg_catalog.array_agg(edge_id ORDER BY edge_id)
	INTO returned_ids
	FROM inserted;

	SELECT pg_catalog.array_agg(row_count ORDER BY seq)
	INTO stmt_counts
	FROM upgrade_edge_triggers.stmt_audit;

	IF returned_ids IS DISTINCT FROM ARRAY[105, 106]::bigint[]
	   OR stmt_counts IS DISTINCT FROM ARRAY[2]::bigint[] THEN
		RAISE EXCEPTION 'Upgraded edge view INSERT SELECT RETURNING got ids=% stmt_counts=%',
			returned_ids, stmt_counts;
	END IF;

	TRUNCATE upgrade_edge_triggers.stmt_audit;

	INSERT INTO upgrade_edge_triggers.edge_data(
		edge_id, start_node, end_node,
		next_left_edge, abs_next_left_edge,
		next_right_edge, abs_next_right_edge,
		left_face, right_face, geom
	)
	VALUES (
		101, 101, 100,
		101, 0, -101, 0,
		0, 0, 'LINESTRING(1 0, 0 0)'::geometry
	);

	UPDATE upgrade_edge_triggers.edge_data
	SET abs_next_left_edge = 0,
		abs_next_right_edge = 0
	WHERE edge_id = 101;

	IF NOT EXISTS (
		SELECT 1
		FROM upgrade_edge_triggers.edge_data
		WHERE edge_id = 101
		  AND abs_next_left_edge = 101
		  AND abs_next_right_edge = 101
	) THEN
		RAISE EXCEPTION 'Upgraded edge_data trigger did not maintain absolute links';
	END IF;

	TRUNCATE upgrade_edge_triggers.stmt_audit;
END
$edge_trigger_upgrade$ LANGUAGE plpgsql;

COPY upgrade_edge_triggers.edge (
	edge_id, start_node, end_node,
	next_left_edge, next_right_edge,
	left_face, right_face, geom
) FROM stdin;
102	100	101	-102	102	0	0	LINESTRING(0 0, 1 0)
107	100	101	-107	107	0	0	LINESTRING(0 0, 1 0)
\.

DO $edge_trigger_copy_check$
DECLARE
	stmt_counts bigint[];
	seq_last bigint;
	returned_ids bigint[];
	raised boolean;
	user_val integer;
	trig_foid oid;
BEGIN
	SELECT pg_catalog.array_agg(row_count ORDER BY seq)
	INTO stmt_counts
	FROM upgrade_edge_triggers.stmt_audit;

	IF stmt_counts IS DISTINCT FROM ARRAY[1, 1]::bigint[] THEN
		RAISE EXCEPTION 'Upgraded edge view 2-row COPY logged %, expected {1,1}', stmt_counts;
	END IF;

	IF NOT EXISTS (
		SELECT 1
		FROM upgrade_edge_triggers.edge_data
		WHERE edge_id = 102
		  AND abs_next_left_edge = 102
		  AND abs_next_right_edge = 102
	) THEN
		RAISE EXCEPTION 'Upgraded edge view COPY did not maintain absolute links';
	END IF;

	DROP TRIGGER audit_edge_stmt ON upgrade_edge_triggers.edge_data;
	DROP FUNCTION upgrade_edge_triggers.audit_edge_stmt();
	DROP TABLE upgrade_edge_triggers.stmt_audit;

	CREATE SEQUENCE upgrade_edge_triggers.next_left_seq START 108;
	INSERT INTO upgrade_edge_triggers.edge (
		edge_id, start_node, end_node,
		next_left_edge, next_right_edge,
		left_face, right_face, geom
	)
	VALUES (
		108, 100, 101,
		-pg_catalog.nextval('upgrade_edge_triggers.next_left_seq'), 108,
		0, 0, 'LINESTRING(0 0, 1 0)'::geometry
	);
	SELECT last_value INTO seq_last FROM upgrade_edge_triggers.next_left_seq;
	IF seq_last IS DISTINCT FROM 108 OR NOT EXISTS (
		SELECT 1 FROM upgrade_edge_triggers.edge_data
		WHERE edge_id = 108
		  AND next_left_edge = -108
		  AND abs_next_left_edge = 108
	) THEN
		RAISE EXCEPTION 'Upgraded edge view INSERT evaluated next_left_edge sequence to %', seq_last;
	END IF;
	DROP SEQUENCE upgrade_edge_triggers.next_left_seq;

	CREATE FUNCTION upgrade_edge_triggers.a_user_before_edge_insert()
	RETURNS trigger
	LANGUAGE plpgsql AS $bi$
	BEGIN
		IF NEW.edge_id IN (110, 112) THEN
			RETURN NULL;
		END IF;
		IF NEW.edge_id IN (109, 111) THEN
			NEW.next_left_edge := -NEW.edge_id;
		END IF;
		RETURN NEW;
	END
	$bi$;
	CREATE TRIGGER a_user_before_edge_insert
		BEFORE INSERT ON upgrade_edge_triggers.edge_data
		FOR EACH ROW
		EXECUTE FUNCTION upgrade_edge_triggers.a_user_before_edge_insert();

	WITH inserted AS (
		INSERT INTO upgrade_edge_triggers.edge (
			edge_id, start_node, end_node,
			next_left_edge, next_right_edge,
			left_face, right_face, geom
		)
		VALUES
			(109, 100, 101, 109, 109, 0, 0, 'LINESTRING(0 0, 1 0)'::geometry),
			(110, 100, 101, 110, 110, 0, 0, 'LINESTRING(0 0, 1 0)'::geometry)
		RETURNING edge_id
	)
	SELECT pg_catalog.array_agg(edge_id ORDER BY edge_id)
	INTO returned_ids
	FROM inserted;

	IF returned_ids IS DISTINCT FROM ARRAY[109]::bigint[]
	   OR NOT EXISTS (
		SELECT 1 FROM upgrade_edge_triggers.edge_data
		WHERE edge_id = 109
		  AND next_left_edge = -109
		  AND abs_next_left_edge = 109
	   )
	   OR EXISTS (
		SELECT 1 FROM upgrade_edge_triggers.edge_data WHERE edge_id = 110
	   ) THEN
		RAISE EXCEPTION 'Upgraded edge view INSERT BEFORE trigger failed: returned_ids=%', returned_ids;
	END IF;
END
$edge_trigger_copy_check$ LANGUAGE plpgsql;

COPY upgrade_edge_triggers.edge (
	edge_id, start_node, end_node,
	next_left_edge, next_right_edge,
	left_face, right_face, geom
) FROM stdin;
111	100	101	111	111	0	0	LINESTRING(0 0, 1 0)
112	100	101	112	112	0	0	LINESTRING(0 0, 1 0)
\.

DO $edge_trigger_guard_check$
DECLARE
	raised boolean;
	user_val integer;
	trig_foid oid;
BEGIN
	IF NOT EXISTS (
		SELECT 1 FROM upgrade_edge_triggers.edge_data
		WHERE edge_id = 111
		  AND next_left_edge = -111
		  AND abs_next_left_edge = 111
	)
	OR EXISTS (
		SELECT 1 FROM upgrade_edge_triggers.edge_data WHERE edge_id = 112
	) THEN
		RAISE EXCEPTION 'Upgraded edge view COPY BEFORE trigger failed';
	END IF;

	DROP TRIGGER a_user_before_edge_insert ON upgrade_edge_triggers.edge_data;
	DROP FUNCTION upgrade_edge_triggers.a_user_before_edge_insert();

	-- Verify user _edge_insert() and custom edge_insert trigger preservation on upgraded topology.
	DROP TRIGGER edge_insert ON upgrade_edge_triggers.edge;
	DROP FUNCTION upgrade_edge_triggers._edge_insert();
	CREATE FUNCTION upgrade_edge_triggers._edge_insert()
	RETURNS integer
	LANGUAGE sql AS $u$ SELECT 42 $u$;

	raised := false;
	BEGIN
		PERFORM topology._install_edge_insert_trigger('upgrade_edge_triggers');
	EXCEPTION
		WHEN raise_exception THEN
			raised := true;
	END;
	IF NOT raised THEN
		RAISE EXCEPTION 'Upgraded _install_edge_insert_trigger overwrote user _edge_insert()';
	END IF;

	SELECT upgrade_edge_triggers._edge_insert() INTO user_val;
	IF user_val IS DISTINCT FROM 42
	   OR pg_catalog.pg_get_function_result('upgrade_edge_triggers._edge_insert()'::regprocedure)
	      IS DISTINCT FROM 'integer' THEN
		RAISE EXCEPTION 'Upgraded user _edge_insert() was corrupted: val=%', user_val;
	END IF;

	raised := false;
	BEGIN
		PERFORM topology.RenameTopology('upgrade_edge_triggers', 'upgrade_edge_triggers_bad');
	EXCEPTION
		WHEN raise_exception THEN
			raised := true;
	END;
	IF NOT raised THEN
		RAISE EXCEPTION 'RenameTopology overwrote upgraded user _edge_insert()';
	END IF;

	DROP FUNCTION upgrade_edge_triggers._edge_insert();
	CREATE FUNCTION upgrade_edge_triggers.custom_edge_insert()
	RETURNS trigger
	LANGUAGE plpgsql AS $ct$
	BEGIN
		RETURN NEW;
	END
	$ct$;
	CREATE TRIGGER edge_insert
		INSTEAD OF INSERT ON upgrade_edge_triggers.edge
		FOR EACH ROW
		EXECUTE FUNCTION upgrade_edge_triggers.custom_edge_insert();

	raised := false;
	BEGIN
		PERFORM topology._install_edge_insert_trigger('upgrade_edge_triggers');
	EXCEPTION
		WHEN raise_exception THEN
			raised := true;
	END;
	IF NOT raised THEN
		RAISE EXCEPTION 'Upgraded _install_edge_insert_trigger replaced user edge_insert trigger';
	END IF;

	SELECT tgfoid INTO trig_foid
	FROM pg_catalog.pg_trigger
	WHERE tgrelid = 'upgrade_edge_triggers.edge'::regclass
	  AND tgname = 'edge_insert'
	  AND NOT tgisinternal;
	IF trig_foid IS DISTINCT FROM 'upgrade_edge_triggers.custom_edge_insert()'::regprocedure THEN
		RAISE EXCEPTION 'Upgraded user edge_insert trigger was altered: %', trig_foid;
	END IF;
END
$edge_trigger_guard_check$ LANGUAGE plpgsql;

SELECT topology.DropTopology('upgrade_edge_triggers');
SELECT topology.DropTopology('upgrade_test');
SELECT topology.DropTopology('upgrade_test_copy');

-- The stale catalog row should survive the skipped trigger installation.
DO $test$
BEGIN
	IF NOT EXISTS (
		SELECT 1 FROM topology.topology WHERE name = 'dropped_schema_test'
	) THEN
		RAISE EXCEPTION 'Topology upgrade removed the stale topology catalog row';
	END IF;
END
$test$;
DELETE FROM topology.topology WHERE name = 'dropped_schema_test';

set client_min_messages to WARNING;

\i :top_builddir/topology/test/load_topology-4326.sql
\i ../load_features.sql
\i ../more_features.sql
\i ../hierarchy.sql

SELECT topology.CopyTopology('city_data', 'CITY_data_UP_down') > 0;

SELECT srid,precision FROM topology.topology WHERE name = 'CITY_data_UP_down';

SELECT 'nodes', count(node_id) FROM "CITY_data_UP_down".node;
SELECT * FROM "CITY_data_UP_down".node EXCEPT
SELECT * FROM "city_data".node;

SELECT 'edges', count(edge_id) FROM "CITY_data_UP_down".edge_data;
SELECT * FROM "CITY_data_UP_down".edge EXCEPT
SELECT * FROM "city_data".edge;

SELECT 'faces', count(face_id) FROM "CITY_data_UP_down".face;
SELECT * FROM "CITY_data_UP_down".face EXCEPT
SELECT * FROM "city_data".face;

SELECT 'relations', count(*) FROM "CITY_data_UP_down".relation;
SELECT * FROM "CITY_data_UP_down".relation EXCEPT
SELECT * FROM "city_data".relation;

SELECT 'layers', count(l.*) FROM topology.layer l, topology.topology t
WHERE l.topology_id = t.id and t.name = 'CITY_data_UP_down';
SELECT l.layer_id, l.feature_type, l.level FROM topology.layer l,
topology.topology t where l.topology_id = t.id and t.name = 'CITY_data_UP_down'
EXCEPT
SELECT l.layer_id, l.feature_type, l.level FROM topology.layer l,
topology.topology t where l.topology_id = t.id and t.name = 'city_data';

SELECT l.layer_id, l.schema_name, l.table_name, l.feature_column
FROM topology.layer l, topology.topology t
WHERE l.topology_id = t.id and t.name = 'CITY_data_UP_down'
ORDER BY l.layer_id;

SELECT '#1195', topology.CopyTopology('city_data', 'city_data_primitives', false) > 0;
SELECT '#1195.nodes', count(node_id) FROM "city_data_primitives".node;
SELECT '#1195.edges', count(edge_id) FROM "city_data_primitives".edge_data;
SELECT '#1195.faces', count(face_id) FROM "city_data_primitives".face;
SELECT '#1195.relations', count(*) FROM "city_data_primitives".relation;
SELECT '#1195.layers', count(l.*) FROM topology.layer l, topology.topology t
WHERE l.topology_id = t.id and t.name = 'city_data_primitives';

-- Check sequences
SELECT tableoid::regclass AS sequence_name, last_value,  is_called from "CITY_data_UP_down".node_node_id_seq;
SELECT tableoid::regclass AS sequence_name, last_value,  is_called from "CITY_data_UP_down".edge_data_edge_id_seq;
SELECT tableoid::regclass AS sequence_name, last_value,  is_called from "CITY_data_UP_down".face_face_id_seq;
SELECT tableoid::regclass AS sequence_name, last_value,  is_called from "CITY_data_UP_down".layer_id_seq;
SELECT tableoid::regclass AS sequence_name, last_value,  is_called  from "CITY_data_UP_down".topogeo_s_1;
SELECT tableoid::regclass AS sequence_name, last_value,  is_called  from "CITY_data_UP_down".topogeo_s_2;
SELECT tableoid::regclass AS sequence_name, last_value,  is_called  from "CITY_data_UP_down".topogeo_s_3;

-- See https://trac.osgeo.org/postgis/ticket/5119
COPY "CITY_data_UP_down".edge (edge_id, start_node, end_node, next_left_edge, next_right_edge, left_face, right_face, geom) FROM stdin;
1001	1	2	1001	-1001	0	0	SRID=4326;LINESTRING(1 1,2 2)
\.
SELECT '#5119', edge_id, abs_next_left_edge, abs_next_right_edge, ST_AsText(geom)
FROM "CITY_data_UP_down".edge_data
WHERE edge_id = 1001;
INSERT INTO "CITY_data_UP_down".edge (
  edge_id, start_node, end_node,
  next_left_edge, next_right_edge,
  left_face, right_face, geom
) VALUES (
  1002, 1, 2,
  1002, -1002,
  0, 0, 'SRID=4326;LINESTRING(2 2,3 3)'::geometry
)
RETURNING '#5119-returning', edge_id, ST_AsText(geom);

CREATE TABLE "CITY_data_UP_down".edge_stmt_audit (
  seq serial PRIMARY KEY,
  row_count bigint NOT NULL
);
CREATE FUNCTION "CITY_data_UP_down".record_edge_stmt_insert()
RETURNS trigger
AS $$
BEGIN
  INSERT INTO "CITY_data_UP_down".edge_stmt_audit (row_count)
  SELECT count(*) FROM new_rows;
  RETURN NULL;
END
$$
LANGUAGE 'plpgsql' VOLATILE;
CREATE TRIGGER audit_edge_stmt_insert
  AFTER INSERT ON "CITY_data_UP_down".edge_data
  REFERENCING NEW TABLE AS new_rows
  FOR EACH STATEMENT
  EXECUTE FUNCTION "CITY_data_UP_down".record_edge_stmt_insert();

INSERT INTO "CITY_data_UP_down".edge (
  edge_id, start_node, end_node,
  next_left_edge, next_right_edge,
  left_face, right_face, geom
)
SELECT
  v.edge_id, 1, 2,
  v.edge_id, -v.edge_id,
  0, 0, v.geom
FROM (
  VALUES
    (1005, 'SRID=4326;LINESTRING(5 5,6 6)'::geometry),
    (1006, 'SRID=4326;LINESTRING(6 6,7 7)'::geometry)
) AS v(edge_id, geom);
SELECT '#5119-stmt-batch', array_agg(row_count ORDER BY seq)
FROM "CITY_data_UP_down".edge_stmt_audit;

TRUNCATE "CITY_data_UP_down".edge_stmt_audit;
INSERT INTO "CITY_data_UP_down".edge (
  edge_id, start_node, end_node,
  next_left_edge, next_right_edge,
  left_face, right_face, geom
)
SELECT
  v.edge_id, 1, 2,
  v.edge_id, -v.edge_id,
  0, 0, v.geom
FROM (
  VALUES
    (1007, 'SRID=4326;LINESTRING(7 7,8 8)'::geometry),
    (1008, 'SRID=4326;LINESTRING(8 8,9 9)'::geometry)
) AS v(edge_id, geom)
ORDER BY v.edge_id
RETURNING '#5119-select-returning', edge_id, ST_AsText(geom);
SELECT '#5119-stmt-batch-returning', array_agg(row_count ORDER BY seq)
FROM "CITY_data_UP_down".edge_stmt_audit;

TRUNCATE "CITY_data_UP_down".edge_stmt_audit;
COPY "CITY_data_UP_down".edge (edge_id, start_node, end_node, next_left_edge, next_right_edge, left_face, right_face, geom) FROM stdin;
1009	1	2	1009	-1009	0	0	SRID=4326;LINESTRING(9 9,10 10)
1010	1	2	1010	-1010	0	0	SRID=4326;LINESTRING(10 10,11 11)
\.
SELECT '#5119-copy-stmt-batch', array_agg(row_count ORDER BY seq)
FROM "CITY_data_UP_down".edge_stmt_audit;

DROP TRIGGER audit_edge_stmt_insert ON "CITY_data_UP_down".edge_data;
DROP FUNCTION "CITY_data_UP_down".record_edge_stmt_insert();
DROP TABLE "CITY_data_UP_down".edge_stmt_audit;

CREATE SEQUENCE "CITY_data_UP_down".next_left_seq;
INSERT INTO "CITY_data_UP_down".edge (
  edge_id, start_node, end_node,
  next_left_edge, next_right_edge,
  left_face, right_face, geom
) VALUES (
  1011, 1, 2,
  -nextval('"CITY_data_UP_down".next_left_seq'), 1011,
  0, 0, 'SRID=4326;LINESTRING(11 11,12 12)'::geometry
)
RETURNING '#5119-nextval-returning', edge_id, next_left_edge;
SELECT '#5119-nextval-check',
       e.edge_id, e.next_left_edge, e.abs_next_left_edge,
       s.last_value, s.is_called
FROM "CITY_data_UP_down".edge_data AS e
CROSS JOIN "CITY_data_UP_down".next_left_seq AS s
WHERE e.edge_id = 1011;
DROP SEQUENCE "CITY_data_UP_down".next_left_seq;

CREATE FUNCTION "CITY_data_UP_down".a_user_before_edge_insert()
RETURNS trigger
AS $bi$
BEGIN
  IF NEW.edge_id IN (1013, 1015) THEN
    RETURN NULL;
  END IF;
  IF NEW.edge_id IN (1012, 1014) THEN
    NEW.next_left_edge := -NEW.edge_id;
  END IF;
  RETURN NEW;
END
$bi$
LANGUAGE 'plpgsql' VOLATILE;
CREATE TRIGGER a_user_before_edge_insert
  BEFORE INSERT ON "CITY_data_UP_down".edge_data
  FOR EACH ROW
  EXECUTE FUNCTION "CITY_data_UP_down".a_user_before_edge_insert();

INSERT INTO "CITY_data_UP_down".edge (
  edge_id, start_node, end_node,
  next_left_edge, next_right_edge,
  left_face, right_face, geom
) VALUES
  (1012, 1, 2, 1012, 1012, 0, 0, 'SRID=4326;LINESTRING(12 12,13 13)'::geometry),
  (1013, 1, 2, 1013, 1013, 0, 0, 'SRID=4326;LINESTRING(13 13,14 14)'::geometry)
RETURNING '#5119-bi-insert-returning', edge_id, next_left_edge;

COPY "CITY_data_UP_down".edge (edge_id, start_node, end_node, next_left_edge, next_right_edge, left_face, right_face, geom) FROM stdin;
1014	1	2	1014	1014	0	0	SRID=4326;LINESTRING(14 14,15 15)
1015	1	2	1015	1015	0	0	SRID=4326;LINESTRING(15 15,16 16)
\.

SELECT '#5119-bi-stored', edge_id, next_left_edge, abs_next_left_edge
FROM "CITY_data_UP_down".edge_data
WHERE edge_id BETWEEN 1012 AND 1015
ORDER BY edge_id;

DROP TRIGGER a_user_before_edge_insert ON "CITY_data_UP_down".edge_data;
DROP FUNCTION "CITY_data_UP_down".a_user_before_edge_insert();

-- See https://trac.osgeo.org/postgis/ticket/5334
INSERT INTO "CITY_data_UP_down".edge_data (
  edge_id, start_node, end_node,
  next_left_edge, abs_next_left_edge,
  next_right_edge, abs_next_right_edge,
  left_face, right_face, geom
) VALUES (
  1003, 1, 2,
  -1003, 0,
  1003, 0,
  0, 0, 'SRID=4326;LINESTRING(3 3,4 4)'::geometry
);
SELECT '#5334-insert', edge_id,
       next_left_edge, abs_next_left_edge,
       next_right_edge, abs_next_right_edge
FROM "CITY_data_UP_down".edge_data
WHERE edge_id = 1003;
UPDATE "CITY_data_UP_down".edge_data
SET next_left_edge = 1003,
    next_right_edge = -1003
WHERE edge_id = 1003;
SELECT '#5334-next-update', edge_id,
       next_left_edge, abs_next_left_edge,
       next_right_edge, abs_next_right_edge
FROM "CITY_data_UP_down".edge_data
WHERE edge_id = 1003;
UPDATE "CITY_data_UP_down".edge_data
SET abs_next_left_edge = 0,
    abs_next_right_edge = 0
WHERE edge_id = 1003;
SELECT '#5334-abs-update', edge_id,
       next_left_edge, abs_next_left_edge,
       next_right_edge, abs_next_right_edge
FROM "CITY_data_UP_down".edge_data
WHERE edge_id = 1003;
COPY "CITY_data_UP_down".edge_data (
  edge_id, start_node, end_node,
  next_left_edge, abs_next_left_edge,
  next_right_edge, abs_next_right_edge,
  left_face, right_face, geom
) FROM stdin;
1004	1	2	-1004	0	1004	0	0	0	SRID=4326;LINESTRING(4 4,5 5)
\.
SELECT '#5334-copy', edge_id,
       next_left_edge, abs_next_left_edge,
       next_right_edge, abs_next_right_edge
FROM "CITY_data_UP_down".edge_data
WHERE edge_id = 1004;

DO $$
DECLARE
	can_switch_role boolean;
	audit_rows bigint;
	stmt_counts bigint[];
	saved_search_path text;
	returned_left_face bigint;
	returned_ids bigint[];
	geom_schema name;
BEGIN
	SELECT rolsuper INTO can_switch_role
	FROM pg_roles
	WHERE rolname = current_user;

	IF NOT can_switch_role THEN
		RETURN;
	END IF;

	DROP SCHEMA IF EXISTS t5119_priv CASCADE;
	DROP ROLE IF EXISTS t5119_viewer;
	DROP ROLE IF EXISTS t5119_owner;
	CREATE ROLE t5119_owner;
	CREATE ROLE t5119_viewer;
	GRANT t5119_owner TO CURRENT_USER;
	GRANT t5119_viewer TO CURRENT_USER;
	EXECUTE format('GRANT CREATE ON DATABASE %I TO t5119_owner', current_database());
	SELECT n.nspname INTO geom_schema
	FROM pg_catalog.pg_type t
	JOIN pg_catalog.pg_namespace n ON n.oid = t.typnamespace
	WHERE t.oid = 'geometry'::regtype;
	IF geom_schema IS NOT NULL AND geom_schema <> 'public' THEN
		EXECUTE format('GRANT USAGE ON SCHEMA %I TO t5119_owner', geom_schema);
	END IF;
	GRANT USAGE, SELECT ON SEQUENCE topology.topology_id_seq TO t5119_owner;
	GRANT INSERT, SELECT ON topology.topology TO t5119_owner;

	EXECUTE 'SET LOCAL ROLE t5119_owner';
	PERFORM topology.CreateTopology('t5119_priv', 4326);
	INSERT INTO t5119_priv.node(node_id, geom)
	VALUES
		(1, 'SRID=4326;POINT(0 0)'::geometry),
		(2, 'SRID=4326;POINT(1 1)'::geometry);
	CREATE TABLE t5119_priv.trigger_audit(username name);
	CREATE TABLE t5119_priv.stmt_audit(seq serial PRIMARY KEY, row_count bigint);
	CREATE FUNCTION t5119_priv.audit_edge_insert()
	RETURNS trigger
	AS $audit$
	BEGIN
		INSERT INTO t5119_priv.trigger_audit(username) VALUES (current_user);
		RETURN NEW;
	END
	$audit$
	LANGUAGE 'plpgsql' VOLATILE SECURITY DEFINER;
	CREATE FUNCTION t5119_priv.audit_edge_stmt()
	RETURNS trigger
	AS $audit_stmt$
	BEGIN
		INSERT INTO t5119_priv.stmt_audit(row_count)
		SELECT count(*) FROM new_rows;
		RETURN NULL;
	END
	$audit_stmt$
	LANGUAGE 'plpgsql' VOLATILE SECURITY DEFINER;
	CREATE TRIGGER audit_edge_insert
		AFTER INSERT ON t5119_priv.edge_data
		FOR EACH ROW
		EXECUTE FUNCTION t5119_priv.audit_edge_insert();
	CREATE TRIGGER audit_edge_stmt
		AFTER INSERT ON t5119_priv.edge_data
		REFERENCING NEW TABLE AS new_rows
		FOR EACH STATEMENT
		EXECUTE FUNCTION t5119_priv.audit_edge_stmt();
	GRANT USAGE ON SCHEMA t5119_priv TO t5119_viewer;
	GRANT INSERT ON t5119_priv.edge TO t5119_viewer;
	EXECUTE 'RESET ROLE';

	IF has_function_privilege('t5119_viewer', 't5119_priv._edge_insert()', 'EXECUTE') THEN
		RAISE EXCEPTION 't5119_viewer unexpectedly has EXECUTE on _edge_insert()';
	END IF;
	IF has_table_privilege('t5119_viewer', 't5119_priv.edge_data', 'INSERT, SELECT') THEN
		RAISE EXCEPTION 't5119_viewer unexpectedly has direct privilege on edge_data';
	END IF;

	saved_search_path := current_setting('search_path');
	PERFORM set_config('search_path', '', true);

	EXECUTE 'SET LOCAL ROLE t5119_viewer';
	INSERT INTO t5119_priv.edge (
		edge_id, start_node, end_node,
		next_left_edge, next_right_edge,
		left_face, right_face, geom
	) VALUES (
		1, 1, 2,
		1, -1,
		0, 0, 'SRID=4326;LINESTRING(0 0,1 1)'
	);
	EXECUTE 'RESET ROLE';

	GRANT SELECT ON t5119_priv.edge TO t5119_viewer;
	EXECUTE 'SET LOCAL ROLE t5119_viewer';
	INSERT INTO t5119_priv.edge (
		edge_id, start_node, end_node,
		next_left_edge, next_right_edge,
		left_face, right_face, geom
	) VALUES (
		2, 2, 1,
		2, -2,
		0, 0, 'SRID=4326;LINESTRING(1 1,0 0)'
	)
	RETURNING left_face INTO returned_left_face;

	WITH inserted AS (
		INSERT INTO t5119_priv.edge (
			edge_id, start_node, end_node,
			next_left_edge, next_right_edge,
			left_face, right_face, geom
		)
		SELECT
			v.edge_id, 1, 2,
			v.edge_id, -v.edge_id,
			0, 0, 'SRID=4326;LINESTRING(0 0,1 1)'
		FROM (VALUES (3), (4)) AS v(edge_id)
		ORDER BY v.edge_id
		RETURNING edge_id
	)
	SELECT array_agg(edge_id ORDER BY edge_id)
	INTO returned_ids
	FROM inserted;
	EXECUTE 'RESET ROLE';
	PERFORM set_config('search_path', saved_search_path, true);

	IF returned_left_face IS DISTINCT FROM 0 THEN
		RAISE EXCEPTION 'INSERT RETURNING returned %, expected 0', returned_left_face;
	END IF;
	IF returned_ids IS DISTINCT FROM ARRAY[3, 4]::bigint[] THEN
		RAISE EXCEPTION 'INSERT SELECT RETURNING returned %, expected {3,4}', returned_ids;
	END IF;

	SELECT count(*) INTO audit_rows
	FROM t5119_priv.trigger_audit;
	SELECT array_agg(row_count ORDER BY seq) INTO stmt_counts
	FROM t5119_priv.stmt_audit;
	IF audit_rows != 4 OR stmt_counts IS DISTINCT FROM ARRAY[1, 1, 2]::bigint[] THEN
		RAISE EXCEPTION 'unexpected view-only edge_data audit (rows=%, stmt_counts=%)', audit_rows, stmt_counts;
	END IF;

	PERFORM topology.DropTopology('t5119_priv');
	REVOKE INSERT, SELECT ON topology.topology FROM t5119_owner;
	REVOKE USAGE, SELECT ON SEQUENCE topology.topology_id_seq FROM t5119_owner;
	IF geom_schema IS NOT NULL AND geom_schema <> 'public' THEN
		EXECUTE format('REVOKE USAGE ON SCHEMA %I FROM t5119_owner', geom_schema);
	END IF;
	EXECUTE format('REVOKE CREATE ON DATABASE %I FROM t5119_owner', current_database());
	REVOKE t5119_owner FROM CURRENT_USER;
	REVOKE t5119_viewer FROM CURRENT_USER;
	DROP ROLE t5119_viewer;
	DROP ROLE t5119_owner;
END
$$;
SELECT '#5119-security', 'ok';

DO $$
DECLARE
	raised boolean;
	user_val integer;
	trig_foid oid;
BEGIN
	PERFORM topology.CreateTopology('t5119_guard', 4326);

	IF pg_catalog.obj_description('t5119_guard._edge_insert()'::regprocedure, 'pg_proc')
	   IS DISTINCT FROM 'PostGIS topology edge view COPY insert helper' THEN
		RAISE EXCEPTION 'missing helper comment on t5119_guard._edge_insert()';
	END IF;

	-- Re-installing the PostGIS-managed helper must succeed.
	PERFORM topology._install_edge_insert_trigger('t5119_guard');

	-- An uncommented canonical _edge_insert() (e.g. after pg_dump --no-comments) must succeed and be re-tagged.
	COMMENT ON FUNCTION t5119_guard._edge_insert() IS NULL;
	PERFORM topology._install_edge_insert_trigger('t5119_guard');
	IF pg_catalog.obj_description('t5119_guard._edge_insert()'::regprocedure, 'pg_proc')
	   IS DISTINCT FROM 'PostGIS topology edge view COPY insert helper' THEN
		RAISE EXCEPTION 'missing restored helper comment on t5119_guard._edge_insert()';
	END IF;

	-- An uncommented non-canonical trigger _edge_insert() outside extension membership must be rejected.
	DROP TRIGGER edge_insert ON t5119_guard.edge;
	DROP FUNCTION t5119_guard._edge_insert();
	CREATE FUNCTION t5119_guard._edge_insert()
	RETURNS trigger
	LANGUAGE plpgsql
	SECURITY DEFINER
	SET search_path = pg_catalog, pg_temp
	AS $nc$
	BEGIN
		RETURN NEW;
	END;
	$nc$;
	CREATE TRIGGER edge_insert
		INSTEAD OF INSERT ON t5119_guard.edge
		FOR EACH ROW
		EXECUTE FUNCTION t5119_guard._edge_insert();

	raised := false;
	BEGIN
		PERFORM topology._install_edge_insert_trigger('t5119_guard');
	EXCEPTION
		WHEN raise_exception THEN
			IF SQLERRM NOT LIKE '%existing function t5119_guard._edge_insert() is not managed by PostGIS%' THEN
				RAISE EXCEPTION 'unexpected error for non-canonical trigger helper: %', SQLERRM;
			END IF;
			raised := true;
	END;
	IF NOT raised THEN
		RAISE EXCEPTION '_install_edge_insert_trigger accepted non-canonical _edge_insert()';
	END IF;

	-- A canonical body without SECURITY DEFINER must also be rejected.
	DROP TRIGGER edge_insert ON t5119_guard.edge;
	DROP FUNCTION t5119_guard._edge_insert();
	CREATE FUNCTION t5119_guard._edge_insert()
	RETURNS trigger
	LANGUAGE plpgsql
	SET search_path = pg_catalog, pg_temp
	AS $nsd$
	BEGIN
		INSERT INTO t5119_guard.edge_data (
			edge_id, start_node, end_node,
			next_left_edge, next_right_edge,
			left_face, right_face, geom
		) VALUES (
			NEW.edge_id, NEW.start_node, NEW.end_node,
			NEW.next_left_edge, NEW.next_right_edge,
			NEW.left_face, NEW.right_face, NEW.geom
		)
		RETURNING
			edge_id, start_node, end_node,
			next_left_edge, next_right_edge,
			left_face, right_face, geom
		INTO NEW;
		IF NOT FOUND THEN
			RETURN NULL;
		END IF;
		RETURN NEW;
	END;
	$nsd$;
	CREATE TRIGGER edge_insert
		INSTEAD OF INSERT ON t5119_guard.edge
		FOR EACH ROW
		EXECUTE FUNCTION t5119_guard._edge_insert();

	raised := false;
	BEGIN
		PERFORM topology._install_edge_insert_trigger('t5119_guard');
	EXCEPTION
		WHEN raise_exception THEN
			IF SQLERRM NOT LIKE '%existing function t5119_guard._edge_insert() is not managed by PostGIS%' THEN
				RAISE EXCEPTION 'unexpected error for non-SECURITY DEFINER helper: %', SQLERRM;
			END IF;
			raised := true;
	END;
	IF NOT raised THEN
		RAISE EXCEPTION '_install_edge_insert_trigger accepted non-SECURITY DEFINER _edge_insert()';
	END IF;

	-- User-owned _edge_insert() returning integer must block installation and stay intact.
	DROP TRIGGER edge_insert ON t5119_guard.edge;
	DROP FUNCTION t5119_guard._edge_insert();
	DROP RULE edge_insert_rule ON t5119_guard.edge;
	CREATE FUNCTION t5119_guard._edge_insert()
	RETURNS integer
	LANGUAGE sql
	AS $u$ SELECT 42 $u$;

	raised := false;
	BEGIN
		PERFORM topology._install_edge_insert_trigger('t5119_guard');
	EXCEPTION
		WHEN raise_exception THEN
			raised := true;
	END;
	IF NOT raised THEN
		RAISE EXCEPTION '_install_edge_insert_trigger overwrote user _edge_insert()';
	END IF;

	IF EXISTS (
		SELECT 1 FROM pg_catalog.pg_rewrite
		WHERE ev_class = 't5119_guard.edge'::regclass
		  AND rulename = 'edge_insert_rule'
	) THEN
		RAISE EXCEPTION '_install_edge_insert_trigger modified rule before raising';
	END IF;

	IF pg_catalog.pg_get_function_result('t5119_guard._edge_insert()'::regprocedure)
	   IS DISTINCT FROM 'integer' THEN
		RAISE EXCEPTION 'user _edge_insert() result type changed';
	END IF;

	SELECT t5119_guard._edge_insert() INTO user_val;
	IF user_val IS DISTINCT FROM 42 THEN
		RAISE EXCEPTION 'user _edge_insert() returned %, expected 42', user_val;
	END IF;

	raised := false;
	BEGIN
		PERFORM topology.RenameTopology('t5119_guard', 't5119_guard_bad');
	EXCEPTION
		WHEN raise_exception THEN
			raised := true;
	END;
	IF NOT raised THEN
		RAISE EXCEPTION 'RenameTopology overwrote user _edge_insert()';
	END IF;

	SELECT t5119_guard._edge_insert() INTO user_val;
	IF user_val IS DISTINCT FROM 42 THEN
		RAISE EXCEPTION 'user _edge_insert() changed after RenameTopology failure: %', user_val;
	END IF;

	-- User-owned edge_insert trigger pointing to a custom function must block and stay intact.
	DROP FUNCTION t5119_guard._edge_insert();
	CREATE FUNCTION t5119_guard.custom_edge_insert()
	RETURNS trigger
	LANGUAGE plpgsql
	AS $ct$
	BEGIN
		RETURN NEW;
	END
	$ct$;
	CREATE TRIGGER edge_insert
		INSTEAD OF INSERT ON t5119_guard.edge
		FOR EACH ROW
		EXECUTE FUNCTION t5119_guard.custom_edge_insert();

	raised := false;
	BEGIN
		PERFORM topology._install_edge_insert_trigger('t5119_guard');
	EXCEPTION
		WHEN raise_exception THEN
			raised := true;
	END;
	IF NOT raised THEN
		RAISE EXCEPTION '_install_edge_insert_trigger replaced user edge_insert trigger';
	END IF;

	SELECT tgfoid INTO trig_foid
	FROM pg_catalog.pg_trigger
	WHERE tgrelid = 't5119_guard.edge'::regclass
	  AND tgname = 'edge_insert'
	  AND NOT tgisinternal;
	IF trig_foid IS DISTINCT FROM 't5119_guard.custom_edge_insert()'::regprocedure THEN
		RAISE EXCEPTION 'user edge_insert trigger tgfoid changed to %', trig_foid;
	END IF;

	-- Re-install cleanly after dropping the custom trigger, then test trigger mismatch
	-- even when a managed _edge_insert() helper exists.
	DROP TRIGGER edge_insert ON t5119_guard.edge;
	PERFORM topology._install_edge_insert_trigger('t5119_guard');
	DROP TRIGGER edge_insert ON t5119_guard.edge;
	CREATE TRIGGER edge_insert
		INSTEAD OF INSERT ON t5119_guard.edge
		FOR EACH ROW
		EXECUTE FUNCTION t5119_guard.custom_edge_insert();

	raised := false;
	BEGIN
		PERFORM topology._install_edge_insert_trigger('t5119_guard');
	EXCEPTION
		WHEN raise_exception THEN
			raised := true;
	END;
	IF NOT raised THEN
		RAISE EXCEPTION '_install_edge_insert_trigger replaced custom trigger when managed helper existed';
	END IF;

	SELECT tgfoid INTO trig_foid
	FROM pg_catalog.pg_trigger
	WHERE tgrelid = 't5119_guard.edge'::regclass
	  AND tgname = 'edge_insert'
	  AND NOT tgisinternal;
	IF trig_foid IS DISTINCT FROM 't5119_guard.custom_edge_insert()'::regprocedure THEN
		RAISE EXCEPTION 'custom edge_insert trigger was altered: %', trig_foid;
	END IF;

	PERFORM topology.DropTopology('t5119_guard');
END
$$;
SELECT '#5119-guard', 'ok';

-- User workaround for #5119 using _edge_insert() without PostGIS comment must be rejected and preserved.
DO $$
BEGIN
	PERFORM topology.CreateTopology('t5119_workaround', 4326);
END
$$;
INSERT INTO t5119_workaround.node(node_id, geom)
VALUES
	(1, 'SRID=4326;POINT(0 0)'::geometry),
	(2, 'SRID=4326;POINT(1 1)'::geometry);
CREATE OR REPLACE RULE edge_insert_rule AS
ON INSERT TO t5119_workaround.edge
DO INSTEAD INSERT INTO t5119_workaround.edge_data (
	edge_id, start_node, end_node,
	next_left_edge, next_right_edge,
	left_face, right_face, geom
) VALUES (
	NEW.edge_id, NEW.start_node, NEW.end_node,
	NEW.next_left_edge, NEW.next_right_edge,
	NEW.left_face, NEW.right_face, NEW.geom
);
DROP TRIGGER edge_insert ON t5119_workaround.edge;
DROP FUNCTION t5119_workaround._edge_insert();
CREATE TABLE t5119_workaround.copy_log (edge_id integer NOT NULL);
CREATE FUNCTION t5119_workaround._edge_insert()
RETURNS trigger
LANGUAGE plpgsql
SECURITY DEFINER
SET search_path = pg_catalog, pg_temp
AS $uw$
BEGIN
	INSERT INTO t5119_workaround.edge_data (
		edge_id, start_node, end_node,
		next_left_edge, next_right_edge,
		left_face, right_face, geom
	) VALUES (
		NEW.edge_id, NEW.start_node, NEW.end_node,
		NEW.next_left_edge, NEW.next_right_edge,
		NEW.left_face, NEW.right_face, NEW.geom
	)
	RETURNING
		edge_id, start_node, end_node,
		next_left_edge, next_right_edge,
		left_face, right_face, geom
	INTO NEW;
	INSERT INTO t5119_workaround.copy_log (edge_id) VALUES (NEW.edge_id);
	RETURN NEW;
END
$uw$;
CREATE TRIGGER edge_insert
	INSTEAD OF INSERT ON t5119_workaround.edge
	FOR EACH ROW
	EXECUTE FUNCTION t5119_workaround._edge_insert();
CREATE TABLE t5119_workaround.saved_state (
	func_oid oid NOT NULL,
	rule_def text NOT NULL
);
INSERT INTO t5119_workaround.saved_state
VALUES (
	't5119_workaround._edge_insert()'::regprocedure::oid,
	pg_catalog.pg_get_ruledef(
		(SELECT oid FROM pg_catalog.pg_rewrite
		 WHERE ev_class = 't5119_workaround.edge'::regclass
		   AND rulename = 'edge_insert_rule')
	)
);

COPY t5119_workaround.edge (edge_id, start_node, end_node, next_left_edge, next_right_edge, left_face, right_face, geom) FROM stdin;
10	1	2	10	-10	0	0	SRID=4326;LINESTRING(0 0,1 1)
\.
SELECT '#5119-workaround-copy1',
       (SELECT array_agg(edge_id ORDER BY edge_id) FROM t5119_workaround.edge_data),
       (SELECT array_agg(edge_id ORDER BY edge_id) FROM t5119_workaround.copy_log);

DO $$
DECLARE
	raised boolean;
BEGIN
	raised := false;
	BEGIN
		PERFORM topology._install_edge_insert_trigger('t5119_workaround');
	EXCEPTION
		WHEN raise_exception THEN
			IF SQLERRM NOT LIKE '%existing function t5119_workaround._edge_insert() is not managed by PostGIS%' THEN
				RAISE EXCEPTION 'unexpected _install_edge_insert_trigger error: %', SQLERRM;
			END IF;
			raised := true;
	END;
	IF NOT raised THEN
		RAISE EXCEPTION '_install_edge_insert_trigger overwrote user workaround _edge_insert()';
	END IF;

	raised := false;
	BEGIN
		PERFORM topology.RenameTopology('t5119_workaround', 't5119_workaround_renamed');
	EXCEPTION
		WHEN raise_exception THEN
			IF SQLERRM NOT LIKE '%existing function t5119_workaround_renamed._edge_insert() is not managed by PostGIS%' THEN
				RAISE EXCEPTION 'unexpected RenameTopology error: %', SQLERRM;
			END IF;
			raised := true;
	END;
	IF NOT raised THEN
		RAISE EXCEPTION 'RenameTopology overwrote user workaround _edge_insert()';
	END IF;

	raised := false;
	BEGIN
		PERFORM topology.UpgradeTopology('t5119_workaround');
	EXCEPTION
		WHEN raise_exception THEN
			IF SQLERRM NOT LIKE '%existing function t5119_workaround._edge_insert() is not managed by PostGIS%' THEN
				RAISE EXCEPTION 'unexpected UpgradeTopology error: %', SQLERRM;
			END IF;
			raised := true;
	END;
	IF NOT raised THEN
		RAISE EXCEPTION 'UpgradeTopology overwrote user workaround _edge_insert()';
	END IF;
END
$$;

SELECT '#5119-workaround-preserved',
       ('t5119_workaround._edge_insert()'::regprocedure::oid = s.func_oid),
       (pg_catalog.pg_get_ruledef(
           (SELECT oid FROM pg_catalog.pg_rewrite
            WHERE ev_class = 't5119_workaround.edge'::regclass
              AND rulename = 'edge_insert_rule')
       ) = s.rule_def)
FROM t5119_workaround.saved_state AS s;

COPY t5119_workaround.edge (edge_id, start_node, end_node, next_left_edge, next_right_edge, left_face, right_face, geom) FROM stdin;
11	2	1	11	-11	0	0	SRID=4326;LINESTRING(1 1,0 0)
\.
SELECT '#5119-workaround-copy2',
       (SELECT array_agg(edge_id ORDER BY edge_id) FROM t5119_workaround.edge_data),
       (SELECT array_agg(edge_id ORDER BY edge_id) FROM t5119_workaround.copy_log);

DO $$
BEGIN
	PERFORM topology.DropTopology('t5119_workaround');
END
$$;

-- Uncommented canonical _edge_insert() (script-install pg_dump --no-comments simulation) must succeed
-- across _install_edge_insert_trigger, RenameTopology (pre-renamed schema in body), UpgradeTopology, COPY, DropTopology.
DO $$
BEGIN
	PERFORM topology.CreateTopology('t5119_nc', 4326);
	INSERT INTO t5119_nc.node(node_id, geom)
	VALUES
		(1, 'SRID=4326;POINT(0 0)'::geometry),
		(2, 'SRID=4326;POINT(1 1)'::geometry);

	-- Clear comment and re-install directly.
	COMMENT ON FUNCTION t5119_nc._edge_insert() IS NULL;
	PERFORM topology._install_edge_insert_trigger('t5119_nc');
	IF pg_catalog.obj_description('t5119_nc._edge_insert()'::regprocedure, 'pg_proc')
	   IS DISTINCT FROM 'PostGIS topology edge view COPY insert helper' THEN
		RAISE EXCEPTION 'comment not restored on t5119_nc._edge_insert()';
	END IF;

	-- Recreate canonical 8-col helper without comment or extension dependency (script-install dump/restore).
	DROP TRIGGER edge_insert ON t5119_nc.edge;
	DROP FUNCTION t5119_nc._edge_insert();
	CREATE FUNCTION t5119_nc._edge_insert()
	RETURNS trigger
	LANGUAGE plpgsql
	SECURITY DEFINER
	SET search_path = pg_catalog, pg_temp
	AS $nc8$
	BEGIN
		INSERT INTO t5119_nc.edge_data (
			edge_id, start_node, end_node,
			next_left_edge, next_right_edge,
			left_face, right_face, geom
		) VALUES (
			NEW.edge_id, NEW.start_node, NEW.end_node,
			NEW.next_left_edge, NEW.next_right_edge,
			NEW.left_face, NEW.right_face, NEW.geom
		)
		RETURNING
			edge_id, start_node, end_node,
			next_left_edge, next_right_edge,
			left_face, right_face, geom
		INTO NEW;
		IF NOT FOUND THEN
			RETURN NULL;
		END IF;
		RETURN NEW;
	END;
	$nc8$;
	CREATE TRIGGER edge_insert
		INSTEAD OF INSERT ON t5119_nc.edge
		FOR EACH ROW
		EXECUTE FUNCTION t5119_nc._edge_insert();

	-- RenameTopology renames the schema BEFORE calling _install_edge_insert_trigger.
	PERFORM topology.RenameTopology('t5119_nc', 't5119_nc_ren');

	-- Clear comment again and test UpgradeTopology + 10-column legacy body + quoted rename.
	COMMENT ON FUNCTION t5119_nc_ren._edge_insert() IS NULL;
	PERFORM topology.UpgradeTopology('t5119_nc_ren');

	DROP TRIGGER edge_insert ON t5119_nc_ren.edge;
	DROP FUNCTION t5119_nc_ren._edge_insert();
	CREATE FUNCTION t5119_nc_ren._edge_insert()
	RETURNS trigger
	LANGUAGE plpgsql
	SECURITY DEFINER
	SET search_path = pg_catalog, pg_temp
	AS $nc10$
	BEGIN
		INSERT INTO t5119_nc_ren.edge_data (
			edge_id, start_node, end_node,
			next_left_edge, abs_next_left_edge,
			next_right_edge, abs_next_right_edge,
			left_face, right_face, geom
		) VALUES (
			NEW.edge_id, NEW.start_node, NEW.end_node,
			NEW.next_left_edge, pg_catalog.abs(NEW.next_left_edge),
			NEW.next_right_edge, pg_catalog.abs(NEW.next_right_edge),
			NEW.left_face, NEW.right_face, NEW.geom
		)
		RETURNING
			edge_id, start_node, end_node,
			next_left_edge, next_right_edge,
			left_face, right_face, geom
		INTO NEW;
		IF NOT FOUND THEN
			RETURN NULL;
		END IF;
		RETURN NEW;
	END
	$nc10$;
	CREATE TRIGGER edge_insert
		INSTEAD OF INSERT ON t5119_nc_ren.edge
		FOR EACH ROW
		EXECUTE FUNCTION t5119_nc_ren._edge_insert();

	PERFORM topology.RenameTopology('t5119_nc_ren', 't5119_nc_Quoted');
	COMMENT ON FUNCTION "t5119_nc_Quoted"._edge_insert() IS NULL;
	PERFORM topology.RenameTopology('t5119_nc_Quoted', 't5119_nc_ren');
END
$$;

COPY t5119_nc_ren.edge (edge_id, start_node, end_node, next_left_edge, next_right_edge, left_face, right_face, geom) FROM stdin;
101	1	2	101	-101	0	0	SRID=4326;LINESTRING(0 0,1 1)
\.
SELECT '#5119-nocomment', edge_id, abs_next_left_edge, abs_next_right_edge, ST_AsText(geom)
FROM t5119_nc_ren.edge_data
WHERE edge_id = 101;
SELECT '#5119-nocomment-drop', topology.DropTopology('t5119_nc_ren');

-- Forwarder _edge_insert() targeting another topology must not be matched or overwritten by UpgradeTopology().
SELECT topology.CreateTopology('src406', 4326) > 0;
SELECT topology.CreateTopology('dst406', 4326) > 0;
INSERT INTO dst406.node(node_id, geom)
VALUES
	(1, 'SRID=4326;POINT(0 0)'::geometry),
	(2, 'SRID=4326;POINT(1 1)'::geometry);
DROP TRIGGER edge_insert ON src406.edge;
DROP FUNCTION src406._edge_insert();
CREATE FUNCTION src406._edge_insert()
RETURNS trigger
LANGUAGE plpgsql
SECURITY DEFINER
SET search_path = pg_catalog, pg_temp
AS $fwd$
BEGIN
	INSERT INTO dst406.edge_data (
		edge_id, start_node, end_node,
		next_left_edge, next_right_edge,
		left_face, right_face, geom
	) VALUES (
		NEW.edge_id, NEW.start_node, NEW.end_node,
		NEW.next_left_edge, NEW.next_right_edge,
		NEW.left_face, NEW.right_face, NEW.geom
	)
	RETURNING
		edge_id, start_node, end_node,
		next_left_edge, next_right_edge,
		left_face, right_face, geom
	INTO NEW;
	IF NOT FOUND THEN
		RETURN NULL;
	END IF;
	RETURN NEW;
END;
$fwd$;
CREATE TRIGGER edge_insert
	INSTEAD OF INSERT ON src406.edge
	FOR EACH ROW
	EXECUTE FUNCTION src406._edge_insert();

COPY src406.edge (edge_id, start_node, end_node, next_left_edge, next_right_edge, left_face, right_face, geom) FROM stdin;
10	1	2	10	-10	0	0	SRID=4326;LINESTRING(0 0,1 1)
\.
SELECT '#406-forwarder-copy1',
       (SELECT count(*) FROM src406.edge_data),
       (SELECT array_agg(edge_id ORDER BY edge_id) FROM dst406.edge_data);

DO $$
DECLARE
	raised boolean := false;
BEGIN
	BEGIN
		PERFORM topology.UpgradeTopology('src406');
	EXCEPTION
		WHEN raise_exception THEN
			IF SQLERRM NOT LIKE '%is not managed by PostGIS%' THEN
				RAISE EXCEPTION 'unexpected UpgradeTopology error: %', SQLERRM;
			END IF;
			raised := true;
	END;
	IF NOT raised THEN
		RAISE EXCEPTION 'UpgradeTopology overwrote src406 forwarder _edge_insert()';
	END IF;
END
$$;

COPY src406.edge (edge_id, start_node, end_node, next_left_edge, next_right_edge, left_face, right_face, geom) FROM stdin;
11	2	1	11	-11	0	0	SRID=4326;LINESTRING(1 1,0 0)
\.
SELECT '#406-forwarder-copy2',
       (SELECT count(*) FROM src406.edge_data),
       (SELECT array_agg(edge_id ORDER BY edge_id) FROM dst406.edge_data);
SELECT '#406-forwarder-drop', topology.DropTopology('src406'), topology.DropTopology('dst406');

-- Schema names containing '--' must not be corrupted by comment stripping during UpgradeTopology or RenameTopology.
SELECT topology.CreateTopology('rail--2026', 4326) > 0;
INSERT INTO "rail--2026".node(node_id, geom)
VALUES
	(1, 'SRID=4326;POINT(0 0)'::geometry),
	(2, 'SRID=4326;POINT(1 1)'::geometry);
COMMENT ON FUNCTION "rail--2026"._edge_insert() IS NULL;
SELECT topology.UpgradeTopology('rail--2026');
COMMENT ON FUNCTION "rail--2026"._edge_insert() IS NULL;
SELECT '#406-dash-rename', topology.RenameTopology('rail--2026', 'rail--2027');
COPY "rail--2027".edge (edge_id, start_node, end_node, next_left_edge, next_right_edge, left_face, right_face, geom) FROM stdin;
20	1	2	20	-20	0	0	SRID=4326;LINESTRING(0 0,1 1)
\.
SELECT '#406-dash-copy', edge_id, abs_next_left_edge, abs_next_right_edge, ST_AsText(geom)
FROM "rail--2027".edge_data
WHERE edge_id = 20;
SELECT '#406-dash-drop', topology.DropTopology('rail--2027');

-- Custom-named active unconditional INSTEAD OF INSERT trigger (e.g. pre-3.8 #5119 workaround)
-- must be preserved without installing a duplicate edge_insert trigger.
SELECT topology.CreateTopology('edge5', 4326) > 0;
INSERT INTO edge5.node(node_id, geom)
VALUES
	(1, 'SRID=4326;POINT(0 0)'::geometry),
	(2, 'SRID=4326;POINT(1 1)'::geometry);

DROP TRIGGER edge_insert ON edge5.edge;
DROP FUNCTION edge5._edge_insert();
CREATE OR REPLACE RULE edge_insert_rule AS
ON INSERT TO edge5.edge
DO INSTEAD INSERT INTO edge5.edge_data (
	edge_id, start_node, end_node,
	next_left_edge, next_right_edge,
	left_face, right_face, geom
) VALUES (
	NEW.edge_id, NEW.start_node, NEW.end_node,
	NEW.next_left_edge, NEW.next_right_edge,
	NEW.left_face, NEW.right_face, NEW.geom
);

CREATE FUNCTION edge5.copy_edge_row()
RETURNS trigger
LANGUAGE plpgsql
AS $cer$
BEGIN
	INSERT INTO edge5.edge_data (
		edge_id, start_node, end_node,
		next_left_edge, next_right_edge,
		left_face, right_face, geom
	) VALUES (
		NEW.edge_id, NEW.start_node, NEW.end_node,
		NEW.next_left_edge, NEW.next_right_edge,
		NEW.left_face, NEW.right_face, NEW.geom
	)
	RETURNING
		edge_id, start_node, end_node,
		next_left_edge, next_right_edge,
		left_face, right_face, geom
	INTO NEW;
	IF NOT FOUND THEN
		RETURN NULL;
	END IF;
	RETURN NEW;
END
$cer$;
CREATE TRIGGER copy_edge_row
	INSTEAD OF INSERT ON edge5.edge
	FOR EACH ROW
	EXECUTE FUNCTION edge5.copy_edge_row();
COMMENT ON TRIGGER copy_edge_row ON edge5.edge IS 'custom copy_edge_row trigger comment';

CREATE TABLE edge5.edge_stmt_audit (
	seq serial PRIMARY KEY,
	row_count bigint NOT NULL
);
CREATE FUNCTION edge5.record_edge_stmt_insert()
RETURNS trigger
LANGUAGE plpgsql
AS $stmt$
BEGIN
	INSERT INTO edge5.edge_stmt_audit (row_count)
	SELECT count(*) FROM new_rows;
	RETURN NULL;
END
$stmt$;
CREATE TRIGGER audit_edge_stmt_insert
	AFTER INSERT ON edge5.edge_data
	REFERENCING NEW TABLE AS new_rows
	FOR EACH STATEMENT
	EXECUTE FUNCTION edge5.record_edge_stmt_insert();

COPY edge5.edge (edge_id, start_node, end_node, next_left_edge, next_right_edge, left_face, right_face, geom) FROM stdin;
10	1	2	10	-10	0	0	SRID=4326;LINESTRING(0 0,1 1)
\.
SELECT topology.UpgradeTopology('edge5');
SELECT '#406-custom-trig',
       array_agg(tgname::text ORDER BY tgname),
       count(*),
       to_regprocedure('edge5._edge_insert()') IS NULL,
       max(pg_catalog.obj_description(oid, 'pg_trigger'))
FROM pg_catalog.pg_trigger
WHERE tgrelid = 'edge5.edge'::regclass
  AND NOT tgisinternal;

COPY edge5.edge (edge_id, start_node, end_node, next_left_edge, next_right_edge, left_face, right_face, geom) FROM stdin;
11	2	1	11	-11	0	0	SRID=4326;LINESTRING(1 1,0 0)
\.
SELECT '#406-custom-trig-copy', array_agg(edge_id ORDER BY edge_id)
FROM edge5.edge_data;

TRUNCATE edge5.edge_stmt_audit;
INSERT INTO edge5.edge (
	edge_id, start_node, end_node,
	next_left_edge, next_right_edge,
	left_face, right_face, geom
)
SELECT
	v.edge_id, 1, 2,
	v.edge_id, -v.edge_id,
	0, 0, v.geom
FROM (
	VALUES
		(12, 'SRID=4326;LINESTRING(2 2,3 3)'::geometry),
		(13, 'SRID=4326;LINESTRING(3 3,4 4)'::geometry)
) AS v(edge_id, geom)
ORDER BY v.edge_id
RETURNING '#406-custom-trig-returning', edge_id;
SELECT '#406-custom-trig-stmt', array_agg(row_count ORDER BY seq)
FROM edge5.edge_stmt_audit;

-- Conflicting _edge_insert() or edge_insert alongside custom INSTEAD OF INSERT trigger
-- must fail cleanly before modifying edge_insert_rule.
DO $$
DECLARE
	raised boolean;
	saved_rule text;
	cur_rule text;
BEGIN
	CREATE OR REPLACE RULE edge_insert_rule AS
	ON INSERT TO edge5.edge
	DO INSTEAD NOTHING;
	SELECT pg_catalog.pg_get_ruledef(oid) INTO saved_rule
	FROM pg_catalog.pg_rewrite
	WHERE ev_class = 'edge5.edge'::regclass
	  AND rulename = 'edge_insert_rule';

	CREATE FUNCTION edge5._edge_insert()
	RETURNS trigger
	LANGUAGE plpgsql
	AS $ce$
	BEGIN
		RETURN NEW;
	END
	$ce$;

	raised := false;
	BEGIN
		PERFORM topology._install_edge_insert_trigger('edge5');
	EXCEPTION
		WHEN raise_exception THEN
			IF SQLERRM NOT LIKE '%existing INSTEAD OF INSERT trigger(s) or _edge_insert() helper conflict%' THEN
				RAISE EXCEPTION 'unexpected custom-trigger + _edge_insert error: %', SQLERRM;
			END IF;
			raised := true;
	END;
	IF NOT raised THEN
		RAISE EXCEPTION '_install_edge_insert_trigger accepted custom trigger with _edge_insert()';
	END IF;

	SELECT pg_catalog.pg_get_ruledef(oid) INTO cur_rule
	FROM pg_catalog.pg_rewrite
	WHERE ev_class = 'edge5.edge'::regclass
	  AND rulename = 'edge_insert_rule';
	IF cur_rule IS DISTINCT FROM saved_rule THEN
		RAISE EXCEPTION 'edge_insert_rule was modified on custom-trigger + _edge_insert failure';
	END IF;

	DROP FUNCTION edge5._edge_insert();
	CREATE TRIGGER edge_insert
		INSTEAD OF INSERT ON edge5.edge
		FOR EACH ROW
		EXECUTE FUNCTION edge5.copy_edge_row();

	raised := false;
	BEGIN
		PERFORM topology._install_edge_insert_trigger('edge5');
	EXCEPTION
		WHEN raise_exception THEN
			IF SQLERRM NOT LIKE '%existing INSTEAD OF INSERT trigger(s) or _edge_insert() helper conflict%' THEN
				RAISE EXCEPTION 'unexpected custom-trigger + edge_insert error: %', SQLERRM;
			END IF;
			raised := true;
	END;
	IF NOT raised THEN
		RAISE EXCEPTION '_install_edge_insert_trigger accepted custom trigger with edge_insert';
	END IF;

	SELECT pg_catalog.pg_get_ruledef(oid) INTO cur_rule
	FROM pg_catalog.pg_rewrite
	WHERE ev_class = 'edge5.edge'::regclass
	  AND rulename = 'edge_insert_rule';
	IF cur_rule IS DISTINCT FROM saved_rule THEN
		RAISE EXCEPTION 'edge_insert_rule was modified on custom-trigger + edge_insert failure';
	END IF;
END
$$;
SELECT '#406-custom-trig-reject', 'ok';
SELECT '#406-custom-trig-drop', topology.DropTopology('edge5');

-- Schema names with multiple consecutive spaces must not be corrupted by canonical body normalization.
SELECT topology.CreateTopology('City  Survey', 4326) > 0;
INSERT INTO "City  Survey".node(node_id, geom)
VALUES
	(1, 'SRID=4326;POINT(0 0)'::geometry),
	(2, 'SRID=4326;POINT(1 1)'::geometry);
COPY "City  Survey".edge (edge_id, start_node, end_node, next_left_edge, next_right_edge, left_face, right_face, geom) FROM stdin;
30	1	2	30	-30	0	0	SRID=4326;LINESTRING(0 0,1 1)
\.
COMMENT ON FUNCTION "City  Survey"._edge_insert() IS NULL;
SELECT topology.UpgradeTopology('City  Survey');
COMMENT ON FUNCTION "City  Survey"._edge_insert() IS NULL;
SELECT '#406-multispace-rename', topology.RenameTopology('City  Survey', 'City  Survey  2');
COPY "City  Survey  2".edge (edge_id, start_node, end_node, next_left_edge, next_right_edge, left_face, right_face, geom) FROM stdin;
31	2	1	31	-31	0	0	SRID=4326;LINESTRING(1 1,0 0)
\.
SELECT '#406-multispace-copy',
       array_agg(edge_id ORDER BY edge_id),
       bool_and(abs_next_left_edge = edge_id AND abs_next_right_edge = edge_id)
FROM "City  Survey  2".edge_data;
SELECT '#406-multispace-drop', topology.DropTopology('City  Survey  2');

-- See https://trac.osgeo.org/postgis/ticket/5298
BEGIN;
UPDATE city_data.relation SEt layer_id = 1 WHERE layer_id = 1;
SELECT '#5298', topology.CopyTopology('city_data', 'city_data_t5298') > 0;
ROLLBACK;

-- See http://trac.osgeo.org/postgis/ticket/2184
select '#2184.1', topology.createTopology('t3d', 0, 0, true) > 0;
select '#2184.2', st_addisonode('t3d', NULL, 'POINT(1 2 3)');
select '#2184.3', topology.copyTopology('t3d', 't3d-bis') > 0;
select '#2184.4', length(topology.dropTopology('t3d')) > 0, length(topology.dropTopology('t3d-bis')) > 0;

-- Hierarchical materialization and simplification on copied topology without feature tables
WITH
  copy_topo AS (
    SELECT id FROM topology.topology WHERE name = 'CITY_data_UP_down'
  ),
  copy_hier AS (
    SELECT DISTINCT l.layer_id, l.feature_type, l.table_name, r.topogeo_id
    FROM topology.layer l
    JOIN "CITY_data_UP_down".relation r ON r.layer_id = l.layer_id
    WHERE l.topology_id = (SELECT id FROM copy_topo)
      AND l.level > 0
  ),
  orig_hier AS (
    SELECT layer_id(feature) AS layer_id, id(feature) AS topogeo_id, feature AS orig_tg
    FROM features.big_parcels
    UNION ALL
    SELECT layer_id(feature), id(feature), feature
    FROM features.big_streets
    UNION ALL
    SELECT layer_id(feature), id(feature), feature
    FROM features.big_signs
  )
SELECT
  'copy_hier_match',
  count(*),
  bool_and(
    ST_Equals(
      ROW((SELECT id FROM copy_topo), ch.layer_id, ch.topogeo_id, ch.feature_type)::topology.TopoGeometry::geometry,
      oh.orig_tg::geometry
    )
    AND ST_Equals(
      topology.ST_Simplify(ROW((SELECT id FROM copy_topo), ch.layer_id, ch.topogeo_id, ch.feature_type)::topology.TopoGeometry, 0),
      topology.ST_Simplify(oh.orig_tg, 0)
    )
  )
FROM copy_hier ch
JOIN orig_hier oh
  ON oh.layer_id = ch.layer_id AND oh.topogeo_id = ch.topogeo_id;

SELECT
  'copy_hier_empty',
  ST_AsEWKT(
    ROW(
      (SELECT id FROM topology.topology WHERE name = 'CITY_data_UP_down'),
      (SELECT l.layer_id FROM topology.layer l JOIN topology.topology t ON t.id = l.topology_id
       WHERE t.name = 'CITY_data_UP_down' AND l.level > 0 AND l.feature_type = 3 LIMIT 1),
      99999,
      3
    )::topology.TopoGeometry::geometry
  );

-- Copy followed immediately by auto-numbered AddTopoGeometryColumn
CREATE TABLE features.copied_extra (id serial);
SELECT 'copy_add_layer',
  topology.AddTopoGeometryColumn('CITY_data_UP_down', 'features', 'copied_extra', 'feature', 'POINT');

-- Empty topology copy preserves layer_id_seq with is_called = false
SELECT 'empty_create', topology.CreateTopology('empty_src', 4326) > 0;
SELECT 'empty_copy', topology.CopyTopology('empty_src', 'empty_dst') > 0;
SELECT 'empty_seq', last_value, is_called FROM empty_dst.layer_id_seq;
CREATE TABLE features.empty_extra (id serial);
SELECT 'empty_add_layer',
  topology.AddTopoGeometryColumn('empty_dst', 'features', 'empty_extra', 'feature', 'POINT');
SELECT topology.DropTopology('empty_dst');
SELECT topology.DropTopology('empty_src');

-- 3-level hierarchy with nonmonotonic IDs (base=100, mid=10, parent=20),
-- sibling layers, and empty child layers
SELECT 'hier_create', topology.CreateTopology('hier_src', 4326) > 0;
SELECT 'hier_node', topology.ST_AddIsoNode('hier_src', NULL, 'SRID=4326;POINT(0 0)');

CREATE TABLE features.hier_base (id serial);
CREATE TABLE features.hier_mid (id serial);
CREATE TABLE features.hier_parent (id serial);
CREATE TABLE features.hier_mid_sib (id serial);
CREATE TABLE features.hier_base_sib (id serial);
CREATE TABLE features.hier_empty_child (id serial);
CREATE TABLE features.hier_parent_empty (id serial);

SELECT 'hier_l_base', topology.AddTopoGeometryColumn('hier_src', 'features.hier_base', 'feature', 100, 'POINT');
SELECT 'hier_l_mid', topology.AddTopoGeometryColumn('hier_src', 'features.hier_mid', 'feature', 10, 'POINT', 100);
SELECT 'hier_l_parent', topology.AddTopoGeometryColumn('hier_src', 'features.hier_parent', 'feature', 20, 'POINT', 10);
SELECT 'hier_l_mid_sib', topology.AddTopoGeometryColumn('hier_src', 'features.hier_mid_sib', 'feature', 30, 'POINT', 100);
SELECT 'hier_l_base_sib', topology.AddTopoGeometryColumn('hier_src', 'features.hier_base_sib', 'feature', 105, 'POINT');
SELECT 'hier_l_empty_child', topology.AddTopoGeometryColumn('hier_src', 'features.hier_empty_child', 'feature', 40, 'POINT');
SELECT 'hier_l_parent_empty', topology.AddTopoGeometryColumn('hier_src', 'features.hier_parent_empty', 'feature', 50, 'POINT', 40);

INSERT INTO features.hier_base (feature)
VALUES (topology.CreateTopoGeom('hier_src', 1, 100, '{{1,1}}'));
INSERT INTO features.hier_mid (feature)
VALUES (topology.CreateTopoGeom('hier_src', 1, 10, '{{1,100}}'));
INSERT INTO features.hier_parent (feature)
VALUES (topology.CreateTopoGeom('hier_src', 1, 20, '{{1,10}}'));
INSERT INTO features.hier_mid_sib (feature)
VALUES (topology.CreateTopoGeom('hier_src', 1, 30, '{{1,100}}'));
INSERT INTO features.hier_base_sib (feature)
VALUES (topology.CreateTopoGeom('hier_src', 1, 105, '{{1,1}}'));

SELECT 'hier_copy', topology.CopyTopology('hier_src', 'hier_dst') > 0;
SELECT 'hier_layers', l.layer_id, l.level, l.child_id
FROM topology.layer l
JOIN topology.topology t ON t.id = l.topology_id
WHERE t.name = 'hier_dst'
ORDER BY l.level, l.layer_id;
SELECT 'hier_rel_diff', count(*) FROM (
  (SELECT * FROM hier_dst.relation EXCEPT SELECT * FROM hier_src.relation)
  UNION ALL
  (SELECT * FROM hier_src.relation EXCEPT SELECT * FROM hier_dst.relation)
) d;
SELECT 'hier_parent_geom', ST_AsEWKT(
  ROW((SELECT id FROM topology.topology WHERE name = 'hier_dst'), 20, 1, 1)::topology.TopoGeometry::geometry
);
SELECT 'hier_seq', last_value, is_called FROM hier_dst.layer_id_seq;
CREATE TABLE features.hier_extra (id serial);
SELECT 'hier_add_layer',
  topology.AddTopoGeometryColumn('hier_dst', 'features', 'hier_extra', 'feature', 'POINT');
SELECT topology.DropTopology('hier_dst');
SELECT topology.DropTopology('hier_src');

-- Cleanup

SELECT topology.DropTopology('city_data_primitives');
SELECT topology.DropTopology('CITY_data_UP_down');
SELECT topology.DropTopology('city_data');
DROP SCHEMA features CASCADE;

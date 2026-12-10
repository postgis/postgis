\set VERBOSITY terse

set client_min_messages to ERROR;

\i :top_builddir/topology/test/load_topology.sql

SELECT useslargeids FROM topology.topology;

SELECT
    sequencename,
    data_type,
    last_value,
    max_value
FROM pg_sequences
WHERE
    schemaname = 'city_data'
    AND sequencename IN (
        'face_face_id_seq',
        'edge_data_edge_id_seq',
        'node_node_id_seq'
    )
ORDER BY sequencename;

SELECT attrelid::regclass::text, attname column_name, atttypid::regtype data_type
FROM pg_attribute
WHERE attrelid IN ('city_data.face'::regclass,'city_data.edge_data'::regclass,'city_data.node'::regclass,'city_data.relation'::regclass)
AND attnum > 0
AND not attisdropped
ORDER BY attrelid::regclass::text, attnum;

DO $$
DECLARE
    is_super boolean;
BEGIN
    SELECT rolsuper INTO is_super
    FROM pg_catalog.pg_roles
    WHERE rolname = current_user;

    IF is_super THEN
        CREATE TABLE public.upgrade_rewrite_log (
            relname text
        );

        CREATE FUNCTION public.log_upgrade_table_rewrite()
        RETURNS event_trigger
        LANGUAGE plpgsql AS $fn$
        BEGIN
            INSERT INTO public.upgrade_rewrite_log (relname)
            SELECT n.nspname || '.' || c.relname
            FROM pg_catalog.pg_class c
            JOIN pg_catalog.pg_namespace n ON n.oid = c.relnamespace
            WHERE c.oid = pg_catalog.pg_event_trigger_table_rewrite_oid();
        END;
        $fn$;

        CREATE FUNCTION public.assert_upgrade_rewrite_counts(expected_summary text)
        RETURNS void
        LANGUAGE plpgsql AS $fn$
        DECLARE
            summary text;
        BEGIN
            DROP EVENT TRIGGER track_upgrade_rewrites;

            SELECT string_agg(relname || '=' || cnt, ',' ORDER BY relname)
            INTO summary
            FROM (
                SELECT relname, count(*) AS cnt
                FROM public.upgrade_rewrite_log
                GROUP BY relname
            ) s;

            IF summary IS DISTINCT FROM expected_summary THEN
                RAISE EXCEPTION 'unexpected UpgradeTopology rewrite counts: got %, expected %', summary, expected_summary;
            END IF;
        END;
        $fn$;

        CREATE EVENT TRIGGER track_upgrade_rewrites
        ON table_rewrite
        EXECUTE FUNCTION public.log_upgrade_table_rewrite();
    ELSE
        RAISE DEBUG 'Skipping table_rewrite trigger checks: requires superuser';
    END IF;
END;
$$;

-- Perform upgrade, including a catalog row whose schema was dropped.
SET client_min_messages TO WARNING;
SELECT topology.upgradetopology ('city_data');
SET client_min_messages TO ERROR;

DO $$
DECLARE
    is_super boolean;
BEGIN
    SELECT rolsuper INTO is_super
    FROM pg_catalog.pg_roles
    WHERE rolname = current_user;

    IF is_super THEN
        PERFORM public.assert_upgrade_rewrite_counts(
            'city_data.edge_data=1,city_data.face=1,city_data.node=1,city_data.relation=1'
        );
    ELSE
        RAISE DEBUG 'Skipping table_rewrite trigger checks: requires superuser';
    END IF;
END;
$$;

SELECT useslargeids FROM topology.topology;

SELECT
    sequencename,
    data_type,
    last_value,
    max_value
FROM pg_sequences
WHERE
    schemaname = 'city_data'
    AND sequencename IN (
        'face_face_id_seq',
        'edge_data_edge_id_seq',
        'node_node_id_seq'
    )
ORDER BY sequencename;

SELECT attrelid::regclass::text, attname column_name, atttypid::regtype data_type
FROM pg_attribute
WHERE attrelid IN ('city_data.face'::regclass,'city_data.edge_data'::regclass,'city_data.node'::regclass,'city_data.relation'::regclass)
AND attnum > 0
AND not attisdropped
ORDER BY attrelid::regclass::text, attnum;

SELECT 'seq-owned-by', c.relname, d.deptype, a.attname
FROM pg_depend d
JOIN pg_class c ON c.oid = d.objid
JOIN pg_class tc ON tc.oid = d.refobjid
JOIN pg_attribute a ON a.attrelid = tc.oid AND a.attnum = d.refobjsubid
WHERE c.relnamespace = 'city_data'::regnamespace
  AND c.relkind = 'S'
  AND d.deptype = 'a'
ORDER BY c.relname;

SELECT 'seq-nextval',
       nextval('city_data.face_face_id_seq'),
       nextval('city_data.edge_data_edge_id_seq'),
       nextval('city_data.node_node_id_seq');

SELECT 'fk-constraints', tc.relname, con.conname, con.convalidated
FROM pg_constraint con
JOIN pg_class tc ON tc.oid = con.conrelid
WHERE con.connamespace = 'city_data'::regnamespace
  AND con.contype = 'f'
ORDER BY tc.relname, con.conname;

DO $$
BEGIN
    BEGIN
        INSERT INTO city_data.node (node_id, containing_face, geom)
        VALUES (9999999999, 9999999999, 'POINT(0 0)');
        RAISE EXCEPTION 'expected FK violation on node.containing_face';
    EXCEPTION WHEN foreign_key_violation THEN
        NULL;
    END;

    BEGIN
        INSERT INTO city_data.edge_data (
            edge_id, start_node, end_node,
            next_left_edge, abs_next_left_edge,
            next_right_edge, abs_next_right_edge,
            left_face, right_face, geom
        ) VALUES (
            9999999999, 1, 2,
            9999999999, 9999999999,
            9999999999, 9999999999,
            9999999999, 0, 'LINESTRING(0 0, 1 0)'
        );
        RAISE EXCEPTION 'expected FK violation on edge_data.left_face';
    EXCEPTION WHEN foreign_key_violation THEN
        NULL;
    END;
END;
$$;

SELECT 'edge-triggers-and-rule',
       EXISTS (
           SELECT 1 FROM pg_rewrite
           WHERE ev_class = 'city_data.edge'::regclass
             AND rulename = 'edge_insert_rule'
       ),
       EXISTS (
           SELECT 1 FROM pg_trigger
           WHERE tgrelid = 'city_data.edge'::regclass
             AND tgname = 'edge_insert'
             AND NOT tgisinternal
       ),
       EXISTS (
           SELECT 1 FROM pg_trigger
           WHERE tgrelid = 'city_data.edge_data'::regclass
             AND tgname = 'edge_data_sync_links'
             AND NOT tgisinternal
       ),
       obj_description('city_data._edge_insert()'::regprocedure, 'pg_proc');

-- Advance sequences beyond 2^31 - 1 and verify editing + validation
SELECT 'large-setval',
       setval('city_data.node_node_id_seq', 2999999999, true),
       setval('city_data.edge_data_edge_id_seq', 2999999999, true),
       setval('city_data.face_face_id_seq', 2999999999, true);

SELECT 'large-addlinestring',
       topology.TopoGeo_AddLineString(
           'city_data',
           'LINESTRING(100 100, 110 100, 110 110, 100 110, 100 100)'
       ) >= 3000000000;

SELECT 'large-ids-created',
       (SELECT count(*) FROM city_data.node WHERE node_id >= 3000000000),
       (SELECT count(*) FROM city_data.edge_data WHERE edge_id >= 3000000000),
       (SELECT count(*) FROM city_data.face WHERE face_id >= 3000000000);

SELECT 'large-validate', count(*) FROM topology.ValidateTopology('city_data');

-- Test INSERT and COPY on edge view with > 2^31-1 IDs
INSERT INTO city_data.edge (
    edge_id, start_node, end_node,
    next_left_edge, next_right_edge,
    left_face, right_face, geom
) VALUES (
    nextval('city_data.edge_data_edge_id_seq'),
    3000000000, 3000000000,
    -3000000000, 3000000000,
    0, 0, 'LINESTRING(100 100, 105 105)'
)
RETURNING 'upgraded-edge-insert-seq', edge_id >= 3000000001;

SELECT 'upgraded-edge-insert-links',
       edge_id >= 3000000001,
       abs_next_left_edge,
       abs_next_right_edge
FROM city_data.edge_data
WHERE edge_id = (SELECT max(edge_id) FROM city_data.edge_data);

UPDATE city_data.edge SET next_left_edge = -2, next_right_edge = 2
WHERE edge_id = 1;
SELECT 'upgraded-edge-links', abs_next_left_edge, abs_next_right_edge
FROM city_data.edge_data WHERE edge_id = 1;

COPY city_data.edge (
	edge_id, start_node, end_node,
	next_left_edge, next_right_edge,
	left_face, right_face, geom
) FROM stdin;
1000	1	2	-1000	1000	0	0	LINESTRING(0 0, 1 0)
3000000020	1	2	-3000000020	3000000020	0	0	LINESTRING(0 0, 2 0)
\.
SELECT 'upgraded-edge-copy', edge_id, abs_next_left_edge, abs_next_right_edge
FROM city_data.edge_data WHERE edge_id IN (1000, 3000000020)
ORDER BY edge_id;

-- Fresh empty topology: single rewrite per table, is_called=false preserved (nextval = 1),
-- and custom INSTEAD OF INSERT trigger + comment preserved across UpgradeTopology.
SELECT NULL FROM topology.CreateTopology('fresh_upgrade', 0);

DROP TRIGGER edge_insert ON fresh_upgrade.edge;
DROP FUNCTION fresh_upgrade._edge_insert();

CREATE FUNCTION public.fresh_edge_custom_insert()
RETURNS trigger
LANGUAGE plpgsql AS $$
BEGIN
    INSERT INTO fresh_upgrade.edge_data (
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
    RETURN NEW;
END;
$$;

CREATE TRIGGER custom_edge_insert
INSTEAD OF INSERT ON fresh_upgrade.edge
FOR EACH ROW EXECUTE FUNCTION public.fresh_edge_custom_insert();

COMMENT ON TRIGGER custom_edge_insert ON fresh_upgrade.edge IS 'custom edge insert trigger';

DO $$
DECLARE
    is_super boolean;
BEGIN
    SELECT rolsuper INTO is_super
    FROM pg_catalog.pg_roles
    WHERE rolname = current_user;

    IF is_super THEN
        TRUNCATE public.upgrade_rewrite_log;

        CREATE EVENT TRIGGER track_upgrade_rewrites
        ON table_rewrite
        EXECUTE FUNCTION public.log_upgrade_table_rewrite();
    ELSE
        RAISE DEBUG 'Skipping table_rewrite trigger checks: requires superuser';
    END IF;
END;
$$;

SET client_min_messages TO WARNING;
SELECT topology.upgradetopology ('fresh_upgrade');
SET client_min_messages TO ERROR;

DO $$
DECLARE
    is_super boolean;
BEGIN
    SELECT rolsuper INTO is_super
    FROM pg_catalog.pg_roles
    WHERE rolname = current_user;

    IF is_super THEN
        PERFORM public.assert_upgrade_rewrite_counts(
            'fresh_upgrade.edge_data=1,fresh_upgrade.face=1,fresh_upgrade.node=1,fresh_upgrade.relation=1'
        );
    ELSE
        RAISE DEBUG 'Skipping table_rewrite trigger checks: requires superuser';
    END IF;
END;
$$;

SELECT 'fresh-nextval',
       nextval('fresh_upgrade.face_face_id_seq'),
       nextval('fresh_upgrade.edge_data_edge_id_seq'),
       nextval('fresh_upgrade.node_node_id_seq');

SELECT 'fresh-custom-trigger',
       tg.tgname,
       pg_catalog.obj_description(tg.oid, 'pg_trigger')
FROM pg_catalog.pg_trigger tg
WHERE tg.tgrelid = 'fresh_upgrade.edge'::regclass
  AND NOT tg.tgisinternal
ORDER BY tg.tgname;

DO $$
DECLARE
    is_super boolean;
BEGIN
    SELECT rolsuper INTO is_super
    FROM pg_catalog.pg_roles
    WHERE rolname = current_user;

    IF is_super THEN
        DROP FUNCTION public.assert_upgrade_rewrite_counts(text);
        DROP FUNCTION public.log_upgrade_table_rewrite();
        DROP TABLE public.upgrade_rewrite_log;
    ELSE
        RAISE DEBUG 'Skipping table_rewrite trigger checks: requires superuser';
    END IF;
END;
$$;

SELECT topology.droptopology ('fresh_upgrade');
DROP FUNCTION public.fresh_edge_custom_insert();
SELECT topology.droptopology ('city_data');

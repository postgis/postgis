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

-- Perform upgrade, including a catalog row whose schema was dropped.
SET client_min_messages TO WARNING;
SELECT topology.upgradetopology ('city_data');
SET client_min_messages TO ERROR;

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
\.
SELECT 'upgraded-edge-copy', edge_id, abs_next_left_edge, abs_next_right_edge
FROM city_data.edge_data WHERE edge_id = 1000;

SELECT topology.droptopology ('city_data');

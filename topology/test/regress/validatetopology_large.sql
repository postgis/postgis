\set VERBOSITY terse

set client_min_messages to ERROR;

\i :top_builddir/topology/test/load_large_topology.sql

SELECT 'unexpected_large_city_data_invalidities', *
FROM ValidateTopology ('large_city_data');

-- Test correctness of edge linking
-- See https://trac.osgeo.org/postgis/ticket/3042
--set client_min_messages to NOTICE;
BEGIN;
-- Break edge linking for all edges around node 14
UPDATE large_city_data.edge_data
SET
    next_left_edge = - next_left_edge
where
    edge_id in (
        1000000000009,
        1000000000010,
        1000000000020
    );

UPDATE large_city_data.edge_data
SET
    next_right_edge = - next_right_edge
where
    edge_id = 1000000000019;
-- Break edge linking of dangling edges, including one around last node (3)
UPDATE large_city_data.edge_data
SET
    next_left_edge = - next_left_edge,
    next_right_edge = - next_right_edge
where
    edge_id in (1000000000003, 1000000000025);

set client_min_messages to WARNING;

SELECT '#3042', *
FROM ValidateTopology ('large_city_data')
UNION
SELECT '#3042', '---', null, null
ORDER BY 1, 2, 3, 4;

ROLLBACK;

-- Test correctness of side-labeling
-- See https://trac.osgeo.org/postgis/ticket/4944
BEGIN;
-- Swap side-label of face-binding edge
UPDATE large_city_data.edge_data
SET
    left_face = right_face,
    right_face = left_face
WHERE
    edge_id = 1000000000019;
--set client_min_messages to DEBUG;
SELECT '#4944', *
FROM ValidateTopology ('large_city_data')
UNION
SELECT '#4944', '---', null, null
ORDER BY 1, 2, 3, 4;

ROLLBACK;

-- Test face with multiple shells is caught
-- See https://trac.osgeo.org/postgis/ticket/4945
BEGIN;

UPDATE large_city_data.edge_data
SET
    right_face = 1000000000003
WHERE
    edge_id IN (1000000000008, 1000000000017);

UPDATE large_city_data.edge_data
SET
    left_face = 1000000000003
WHERE
    edge_id IN (1000000000011, 1000000000015);
-- To reduce the noise,
-- set face 3 mbr to include the mbr of face 5
-- and delete face 5
UPDATE large_city_data.face
SET
    mbr = (
        SELECT ST_Envelope(ST_Collect(mbr))
        FROM large_city_data.face
        WHERE
            face_id IN (1000000000003, 1000000000005)
    )
WHERE
    face_id = 1000000000003;

DELETE FROM large_city_data.face WHERE face_id = 1000000000005;

SELECT '#4945', *
FROM ValidateTopology ('large_city_data')
UNION
SELECT '#4945', '---', null, null
ORDER BY 1, 2, 3, 4;

ROLLBACK;

-- Test outer face labeling
-- See https://trac.osgeo.org/postgis/ticket/4684

-- 1. Set wrong outer face for isolated inside edges
BEGIN;

UPDATE large_city_data.edge_data
SET
    left_face = 1000000000002,
    right_face = 1000000000002
WHERE
    edge_id = 1000000000025;

SELECT '#4830.1', (
        ValidateTopology ('large_city_data')
    ).*
UNION
SELECT '#4830.1', '---', null, null
ORDER BY 1, 2, 3, 4;

ROLLBACK;
-- 2. Set wrong outer face for isolated outside edge
BEGIN;

UPDATE large_city_data.edge_data
SET
    left_face = 1000000000002,
    right_face = 1000000000002
WHERE
    edge_id IN (1000000000004, 1000000000005);

SELECT '#4830.2', (
        ValidateTopology ('large_city_data')
    ).*
UNION
SELECT '#4830.2', '---', null, null
ORDER BY 1, 2, 3, 4;

ROLLBACK;
-- 3. Set wrong outer face for face hole
BEGIN;

UPDATE large_city_data.edge_data
SET
    right_face = 1000000000009
WHERE
    edge_id = 1000000000026;

SELECT '#4830.3', (
        ValidateTopology ('large_city_data')
    ).*
UNION
SELECT '#4830.3', '---', null, null
ORDER BY 1, 2, 3, 4;

ROLLBACK;
-- 4. Set universal outer face for isolated edge inside a face
BEGIN;

UPDATE large_city_data.edge_data
SET
    left_face = 0,
    right_face = 0
WHERE
    edge_id = 1000000000025;

SELECT '#4830.4', (
        ValidateTopology ('large_city_data')
    ).*
UNION
SELECT '#4830.4', '---', null, null
ORDER BY 1, 2, 3, 4;

ROLLBACK;
-- 5. Set universal outer face for face hole
BEGIN;

UPDATE large_city_data.edge_data
SET
    right_face = 0
WHERE
    edge_id = 1000000000026;

SELECT '#4830.5', (
        ValidateTopology ('large_city_data')
    ).*
UNION
SELECT '#4830.5', '---', null, null
ORDER BY 1, 2, 3, 4;

ROLLBACK;

-- Test ability to call twice in a transaction
-- in presence of mixed face labeling
-- See https://trac.osgeo.org/postgis/ticket/5017
BEGIN;

SELECT '#5017.0', ( ValidateTopology ('large_city_data') );

SELECT '#5017.1', ( ValidateTopology ('large_city_data') );

update large_city_data.edge_data
SET
    left_face = 1000000000008
WHERE
    edge_id = 1000000000010;

SELECT '#5017.2', ( ValidateTopology ('large_city_data') ).error;

SELECT '#5017.3', ( ValidateTopology ('large_city_data') ).error;

ROLLBACK;

-- Test dangling edgerings are never considered shells
-- See https://trac.osgeo.org/postgis/ticket/5105
BEGIN;

SELECT NULL FROM CreateTopology ('t5105');

SELECT '#5105.0', TopoGeo_addLineString (
        't5105', '
LINESTRING(
  29.262792863298348 71.22115103790775,
  29.26598031986849  71.22202978558047,
  29.275379947735576 71.22044935739267,
  29.29461024331857  71.22741507590429,
  29.275379947735576 71.22044935739267,
  29.26598031986849  71.22202978558047,
  29.262792863298348 71.22115103790775
)'
    );

SELECT '#5105.1', TopoGeo_addLineString (
        't5105', ST_Translate (geom, 0, -2)
    )
FROM t5105.edge
WHERE
    edge_id = 1000000000001;

SELECT '#5105.edges_count', count(*) FROM t5105.edge;

SELECT '#5105.faces_count', count(*)
FROM t5105.face
WHERE
    face_id > 0;

SELECT '#5105.unexpected_invalidities', *
FROM ValidateTopology ('t5105');
-- TODO: add some areas to the endpoints of the dangling edges above
--       to form O-O figures
ROLLBACK;

-- See https://trac.osgeo.org/postgis/ticket/5403
BEGIN;

SET search_path TO public;

SELECT NULL FROM topology.CreateTopology ('t5403');

SELECT '#5403.0', topology.TopoGeo_addPolygon (
        't5403', 'POLYGON((0 0, 5 10,10 0,0 0),(2 2,8 2,5 8,2 2))'
    );

SELECT '#5403.1', *
FROM topology.ValidateTopology (
        't5403', ST_MakeEnvelope(2, 2, 4, 4)
    );

ROLLBACK;

-- See https://trac.osgeo.org/postgis/ticket/5548
BEGIN;

SELECT NULL FROM topology.CreateTopology ('t5548');

SELECT '#5548.0', topology.TopoGeo_addPolygon (
        't5548', 'POLYGON((0 0, 5 10, 10 0,0 0))'
    );

DELETE FROM t5548.edge;

DELETE FROM t5548.node;

SELECT '#5548.1', *
FROM topology.ValidateTopology (
        't5548', ST_MakeEnvelope(2, 2, 4, 4)
    );

ROLLBACK;

-- See https://trac.osgeo.org/postgis/ticket/5766
BEGIN;

SELECT NULL FROM topology.CreateTopology ('t5766');

SELECT NULL
FROM topology.TopoGeo_addPolygon (
        't5766', 'POLYGON((0 0, 1 2, 2 0,0 0))'
    );

UPDATE t5766.face
SET
    mbr = ST_MakeEnvelope(0, 0, 2, 2)
WHERE
    face_id = 0;
-- bbox matching leftmost ring
SELECT '#5766.1', 'no bbox', (array_agg(v))[1] FROM topology.ValidateTopology('t5766') v;

SELECT '#5766.1', 'overlapping bbox', (array_agg(v))[1] FROM topology.ValidateTopology('t5766', 'POINT(1 1)') v;

SELECT '#5766.1', 'disjoint bbox', (array_agg(v))[1] FROM topology.ValidateTopology('t5766', 'POINT(3 0)') v;

UPDATE t5766.face
SET
    mbr = ST_MakeEnvelope(0, 0, 1, 2)
WHERE
    face_id = 0;
-- bbox not matching leftmost ring
SELECT '#5766.2', 'no bbox', (array_agg(v))[1] FROM topology.ValidateTopology('t5766') v;

SELECT '#5766.2', 'overlapping bbox', (array_agg(v))[1] FROM topology.ValidateTopology('t5766', 'POINT(1 1)') v;

SELECT '#5766.2', 'disjoint bbox', (array_agg(v))[1] FROM topology.ValidateTopology('t5766', 'POINT(3 0)') v;

ROLLBACK;

-- Linear ring discovery in _ValidateTopologyRings
BEGIN;

DO $$
DECLARE
  orig_src text;
BEGIN
  SELECT prosrc INTO orig_src
  FROM pg_catalog.pg_proc
  WHERE oid = 'topology._validatetopologygetringedges(character varying, bigint)'::regprocedure;

  EXECUTE format(
    'CREATE FUNCTION pg_temp._orig_getringedges(atopology varchar, starting_edge bigint) RETURNS bigint[] LANGUAGE plpgsql AS %L',
    orig_src
  );
END $$;

CREATE TEMP TABLE ring_walk_counter (calls bigint NOT NULL);
INSERT INTO pg_temp.ring_walk_counter VALUES (0);

CREATE OR REPLACE FUNCTION topology._ValidateTopologyGetRingEdges(atopology varchar, starting_edge bigint)
RETURNS bigint[]
AS $BODY$
BEGIN
  UPDATE pg_temp.ring_walk_counter SET calls = calls + 1;
  RETURN pg_temp._orig_getringedges(atopology, starting_edge);
END;
$BODY$ LANGUAGE plpgsql;

-- Helper to build a valid N-edge circular ring topology with bigint IDs
CREATE FUNCTION pg_temp.make_ring_topo(tname text, n int) RETURNS void
LANGUAGE plpgsql AS $$
DECLARE
  i int;
  first_node bigint;
  prev_node bigint;
  cur_node bigint;
  p1 geometry;
  p2 geometry;
BEGIN
  PERFORM topology.CreateTopology(tname, 0, 0, false, 0, true);
  PERFORM pg_catalog.setval(format('%I.edge_data_edge_id_seq', tname)::regclass, 2147483650);
  FOR i IN 0 .. n - 1 LOOP
    p1 := ST_MakePoint(cos(2 * pi() * i / n), sin(2 * pi() * i / n));
    cur_node := topology.AddNode(tname, p1, false, true);
    IF i = 0 THEN
      first_node := cur_node;
    ELSE
      p2 := ST_MakePoint(cos(2 * pi() * (i - 1) / n), sin(2 * pi() * (i - 1) / n));
      PERFORM topology.ST_AddEdgeModFace(tname, prev_node, cur_node, ST_MakeLine(p2, p1));
    END IF;
    prev_node := cur_node;
  END LOOP;
  p1 := ST_MakePoint(cos(2 * pi() * (n - 1) / n), sin(2 * pi() * (n - 1) / n));
  p2 := ST_MakePoint(1.0, 0.0);
  PERFORM topology.ST_AddEdgeModFace(tname, prev_node, first_node, ST_MakeLine(p1, p2));
END $$;

-- 1. Increasing subdivisions: call count stays equal to ring count (2), not O(N)
SELECT pg_temp.make_ring_topo('t_ring_8', 8);
UPDATE pg_temp.ring_walk_counter SET calls = 0;
SELECT 'linear_subdiv_8_errors', count(*) FROM topology.ValidateTopology('t_ring_8');
SELECT 'linear_subdiv_8_calls', calls FROM pg_temp.ring_walk_counter;

SELECT pg_temp.make_ring_topo('t_ring_32', 32);
UPDATE pg_temp.ring_walk_counter SET calls = 0;
SELECT 'linear_subdiv_32_errors', count(*) FROM topology.ValidateTopology('t_ring_32');
SELECT 'linear_subdiv_32_calls', calls FROM pg_temp.ring_walk_counter;

SELECT pg_temp.make_ring_topo('t_ring_64', 64);
UPDATE pg_temp.ring_walk_counter SET calls = 0;
SELECT 'linear_subdiv_64_errors', count(*) FROM topology.ValidateTopology('t_ring_64');
SELECT 'linear_subdiv_64_calls', calls FROM pg_temp.ring_walk_counter;

-- 2. Bbox-limited validation on 64-edge ring + distant polygon
SELECT NULL FROM topology.TopoGeo_addPolygon('t_ring_64', 'POLYGON((100 100, 110 100, 110 110, 100 110, 100 100))');

UPDATE pg_temp.ring_walk_counter SET calls = 0;
SELECT 'linear_bbox_disjoint_errors', count(*) FROM topology.ValidateTopology('t_ring_64', 'POINT(50 50)');
SELECT 'linear_bbox_disjoint_calls', calls FROM pg_temp.ring_walk_counter;

UPDATE pg_temp.ring_walk_counter SET calls = 0;
SELECT 'linear_bbox_touch_one_errors', count(*) FROM topology.ValidateTopology('t_ring_64', 'POINT(1 0)');
SELECT 'linear_bbox_touch_one_calls', calls FROM pg_temp.ring_walk_counter;

UPDATE pg_temp.ring_walk_counter SET calls = 0;
SELECT 'linear_bbox_full_errors', count(*) FROM topology.ValidateTopology('t_ring_64');
SELECT 'linear_bbox_full_calls', calls FROM pg_temp.ring_walk_counter;

-- 3. Dangling excursion + hole + both directed sides
SELECT NULL FROM topology.CreateTopology('t_ring_complex', 0, 0, false, 0, true);
SELECT NULL FROM pg_catalog.setval('t_ring_complex.edge_data_edge_id_seq'::regclass, 2147483650);
-- Outer square (4 edges)
SELECT NULL FROM topology.TopoGeo_addLineString('t_ring_complex', 'LINESTRING(0 0, 10 0)');
SELECT NULL FROM topology.TopoGeo_addLineString('t_ring_complex', 'LINESTRING(10 0, 10 10)');
SELECT NULL FROM topology.TopoGeo_addLineString('t_ring_complex', 'LINESTRING(10 10, 0 10)');
SELECT NULL FROM topology.TopoGeo_addLineString('t_ring_complex', 'LINESTRING(0 10, 0 0)');
-- Dangling excursion inside the outer face from (0,0) to (2,2)
SELECT NULL FROM topology.TopoGeo_addLineString('t_ring_complex', 'LINESTRING(0 0, 2 2)');
-- Inner hole square (4 edges) inside the outer face
SELECT NULL FROM topology.TopoGeo_addLineString('t_ring_complex', 'LINESTRING(4 4, 8 4)');
SELECT NULL FROM topology.TopoGeo_addLineString('t_ring_complex', 'LINESTRING(8 4, 8 8)');
SELECT NULL FROM topology.TopoGeo_addLineString('t_ring_complex', 'LINESTRING(8 8, 4 8)');
SELECT NULL FROM topology.TopoGeo_addLineString('t_ring_complex', 'LINESTRING(4 8, 4 4)');

-- 4 rings total: universe CW around outer square, outer face CCW with excursion,
-- outer face CW around hole, inner face CCW around hole
UPDATE pg_temp.ring_walk_counter SET calls = 0;
SELECT 'linear_complex_errors', count(*) FROM topology.ValidateTopology('t_ring_complex');
SELECT 'linear_complex_calls', calls FROM pg_temp.ring_walk_counter;

-- 4. Empty search_path + repeated calls in one transaction via ST_ValidateTopoGeo
DO $$
DECLARE
  old_sp text := pg_catalog.current_setting('search_path');
  c1 bigint;
  c2 bigint;
BEGIN
  PERFORM pg_catalog.set_config('search_path', '', true);
  SELECT pg_catalog.count(*) INTO c1 FROM topology.ST_ValidateTopoGeo('t_ring_complex');
  SELECT pg_catalog.count(*) INTO c2 FROM topology.ST_ValidateTopoGeo('t_ring_complex');
  IF c1 <> 0 OR c2 <> 0 THEN
    RAISE EXCEPTION 'Unexpected errors under empty search_path: %, %', c1, c2;
  END IF;
  IF pg_catalog.current_setting('search_path') <> '' THEN
    RAISE EXCEPTION 'ST_ValidateTopoGeo did not restore empty search_path';
  END IF;
  IF pg_catalog.to_regclass('pg_temp.ring_visited_edges') IS NOT NULL
     OR pg_catalog.to_regclass('pg_temp.discovered_rings') IS NOT NULL THEN
    RAISE EXCEPTION 'Temporary ring discovery tables leaked after ValidateTopology';
  END IF;
  PERFORM pg_catalog.set_config('search_path', old_sp, true);
END $$;
SELECT 'linear_empty_sp_repeated', 'ok';

-- 5. Verify both directed sides detect mixed face labeling
UPDATE t_ring_complex.edge_data
SET left_face = 2
WHERE edge_id = 2147483651;
UPDATE t_ring_complex.edge_data
SET right_face = 0
WHERE edge_id = 2147483656;

SELECT 'linear_both_sides', error, id1, id2
FROM topology.ValidateTopology('t_ring_complex')
ORDER BY error, id1, id2;

-- 6. Preserve pre-existing caller pg_temp tables on collision
CREATE TEMP TABLE ring_visited_edges (sentinel text NOT NULL);
INSERT INTO pg_temp.ring_visited_edges VALUES ('caller_visited_1'), ('caller_visited_2');
CREATE TEMP TABLE discovered_rings (sentinel text NOT NULL);
INSERT INTO pg_temp.discovered_rings VALUES ('caller_discovered_1'), ('caller_discovered_2');

DO $$
DECLARE
  caught boolean := false;
BEGIN
  BEGIN
    PERFORM * FROM topology.ValidateTopology('t_ring_64');
  EXCEPTION WHEN duplicate_table THEN
    caught := true;
  END;
  IF NOT caught THEN
    RAISE EXCEPTION 'Expected duplicate_table when caller pg_temp tables exist';
  END IF;
END $$;

SELECT 'linear_caller_visited_intact', sentinel
FROM pg_temp.ring_visited_edges
ORDER BY sentinel;

SELECT 'linear_caller_discovered_intact', sentinel
FROM pg_temp.discovered_rings
ORDER BY sentinel;

-- Dropping only ring_visited_edges still fails on discovered_rings without leaking
DROP TABLE pg_temp.ring_visited_edges;

DO $$
DECLARE
  caught boolean := false;
BEGIN
  BEGIN
    PERFORM * FROM topology.ValidateTopology('t_ring_64');
  EXCEPTION WHEN duplicate_table THEN
    caught := true;
  END;
  IF NOT caught THEN
    RAISE EXCEPTION 'Expected duplicate_table when caller pg_temp.discovered_rings exists';
  END IF;
  IF pg_catalog.to_regclass('pg_temp.ring_visited_edges') IS NOT NULL THEN
    RAISE EXCEPTION 'Subtransaction leaked pg_temp.ring_visited_edges';
  END IF;
END $$;

SELECT 'linear_caller_discovered_still_intact', sentinel
FROM pg_temp.discovered_rings
ORDER BY sentinel;

-- After caller drops remaining sentinel table, ValidateTopology works normally
DROP TABLE pg_temp.discovered_rings;
SELECT 'linear_caller_temp_after_drop', count(*) FROM topology.ValidateTopology('t_ring_64');

ROLLBACK;

SELECT NULL FROM topology.DropTopology ('large_city_data');

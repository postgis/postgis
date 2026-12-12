\set VERBOSITY terse
set client_min_messages to ERROR;

-- #4862: validation returns the same columns without a named composite.
SELECT pg_get_function_result('topology.ValidateTopology(varchar, geometry)'::regprocedure);
SELECT pg_get_function_result('topology.ST_ValidateTopoGeo(varchar, geometry)'::regprocedure);
SELECT * FROM topology._CheckEdgeLinking(4294967298, -4294967297, 0, 0);

-- TODO: merge legacy_validate.sql here

-- See ticket #1789
select null from ( select topology.CreateTopology('t') > 0 ) as ct;

COPY t.node (node_id, containing_face, geom) FROM stdin;
1	\N	01010000000000000000E065C002000000008056C0
2	\N	01010000000000000000E065C000000000008056C0
3	\N	010100000000000000009865C04FE5D4AD958655C0
\.
COPY t.edge_data (edge_id, start_node, end_node, next_left_edge, abs_next_left_edge, next_right_edge, abs_next_right_edge, left_face, right_face, geom) FROM stdin;
1	1	3	2	2	1	1	0	0	0102000000020000000000000000E065C002000000008056C000000000009865C04FE5D4AD958655C0
2	3	2	-2	2	-1	1	0	0	01020000000200000000000000009865C04FE5D4AD958655C00000000000E065C000000000008056C0
\.
SELECT '#1789', * FROM ValidateTopology('t') UNION
SELECT '#1789', '---', null, null ORDER BY 1,2,3,4;

SELECT '#1797', (ValidateTopology('t')).* UNION
SELECT '#1797', '---', null, null ORDER BY 1,2,3,4;

select null from ( select topology.DropTopology('t') ) as dt;

-- Test correctness of node.containing_face
-- See https://trac.osgeo.org/postgis/ticket/3233

SELECT null from ( select topology.CreateTopology('t') ) as ct;
SELECT null from ( select TopoGeo_addPolygon('t', 'POLYGON((0 0,10 0,10 10,0 10,0 0))') ) af;
SELECT null from ( select TopoGeo_addPoint('t', 'POINT(5 5)') ) ap;
SELECT '#3233.0', (ValidateTopology('t')).* UNION
SELECT '#3233.0', '---', null, null ORDER BY 1,2,3,4;
-- 1. Set wrong containing_face for isolated node
UPDATE t.node SET containing_face = 0 WHERE ST_Equals(geom, 'POINT(5 5)');
SELECT '#3233.1', (ValidateTopology('t')).* UNION
SELECT '#3233.1', '---', null, null ORDER BY 1,2,3,4;
-- 2. Set null containing_face for isolated node
UPDATE t.node SET containing_face = NULL WHERE ST_Equals(geom, 'POINT(5 5)');
SELECT '#3233.2', (ValidateTopology('t')).* UNION
SELECT '#3233.2', '---', null, null ORDER BY 1,2,3,4;
-- 3. Set containing_face for non-isolated node
UPDATE t.node SET containing_face = 1 WHERE ST_Equals(geom, 'POINT(5 5)');
UPDATE t.node SET containing_face = 0 WHERE NOT ST_Equals(geom, 'POINT(5 5)');
SELECT '#3233.3', (ValidateTopology('t')).* UNION
SELECT '#3233.3', '---', null, null ORDER BY 1,2,3,4;
SELECT null from ( select topology.DropTopology('t') ) as dt;

-------------------------------------------------------------
-- Following tests will use the city_data topology as a base
-------------------------------------------------------------

\i :top_builddir/topology/test/load_topology.sql

SELECT 'unexpected_city_data_invalidities', * FROM ValidateTopology('city_data');

-- Validators must restore a caller search_path with quoted schema names.
CREATE SCHEMA "quoted schema";
DO $$
DECLARE
  caller_path text := '"quoted schema", public, topology';
BEGIN
  PERFORM pg_catalog.set_config('search_path', caller_path, true);
  PERFORM topology.ValidateTopology('city_data');
  IF pg_catalog.current_setting('search_path') <> caller_path THEN
    RAISE EXCEPTION 'ValidateTopology did not restore search_path';
  END IF;
  PERFORM topology.ValidateTopologyRelation('city_data');
  IF pg_catalog.current_setting('search_path') <> caller_path THEN
    RAISE EXCEPTION 'ValidateTopologyRelation did not restore search_path';
  END IF;
END
$$;
DROP SCHEMA "quoted schema";

-- Test correctness of edge linking
-- See https://trac.osgeo.org/postgis/ticket/3042
--set client_min_messages to NOTICE;
BEGIN;
-- Break edge linking for all edges around node 14
UPDATE city_data.edge_data SET next_left_edge = -next_left_edge where edge_id in (9,10,20);
UPDATE city_data.edge_data SET next_right_edge = -next_right_edge where edge_id = 19;
-- Break edge linking of dangling edges, including one around last node (3)
UPDATE city_data.edge_data
SET
  next_left_edge = -next_left_edge,
  next_right_edge = -next_right_edge
where edge_id in (3,25);
set client_min_messages to WARNING;
SELECT '#3042', * FROM ValidateTopology('city_data')
UNION
SELECT '#3042', '---', null, null
ORDER BY 1,2,3,4;
ROLLBACK;

-- Test correctness of side-labeling
-- See https://trac.osgeo.org/postgis/ticket/4944
BEGIN;
-- Swap side-label of face-binding edge
UPDATE city_data.edge_data
  SET left_face = right_face, right_face = left_face
  WHERE edge_id = 19;
--set client_min_messages to DEBUG;
SELECT '#4944', * FROM ValidateTopology('city_data')
UNION
SELECT '#4944', '---', null, null
ORDER BY 1,2,3,4;
ROLLBACK;

-- Test face with multiple shells is caught
-- See https://trac.osgeo.org/postgis/ticket/4945
BEGIN;
UPDATE city_data.edge_data SET right_face = 3 WHERE edge_id IN (8, 17);
UPDATE city_data.edge_data SET left_face = 3 WHERE edge_id IN (11, 15);
-- To reduce the noise,
-- set face 3 mbr to include the mbr of face 5
-- and delete face 5
UPDATE city_data.face SET mbr = (
  SELECT ST_Envelope(ST_Collect(mbr))
  FROM city_data.face
  WHERE face_id IN ( 3, 5 )
) WHERE face_id = 3;
DELETE FROM city_data.face WHERE face_id = 5;
SELECT '#4945', * FROM ValidateTopology('city_data')
UNION
SELECT '#4945', '---', null, null
ORDER BY 1,2,3,4;
ROLLBACK;

-- Test outer face labeling
-- See https://trac.osgeo.org/postgis/ticket/4684

-- 1. Set wrong outer face for isolated inside edges
BEGIN;
UPDATE city_data.edge_data SET left_face = 2, right_face = 2
  WHERE edge_id = 25;
SELECT '#4830.1', (ValidateTopology('city_data')).* UNION
SELECT '#4830.1', '---', null, null ORDER BY 1,2,3,4;
ROLLBACK;
-- 2. Set wrong outer face for isolated outside edge
BEGIN;
UPDATE city_data.edge_data SET left_face = 2, right_face = 2
  WHERE edge_id IN (4, 5);
SELECT '#4830.2', (ValidateTopology('city_data')).* UNION
SELECT '#4830.2', '---', null, null ORDER BY 1,2,3,4;
ROLLBACK;
-- 3. Set wrong outer face for face hole
BEGIN;
UPDATE city_data.edge_data SET right_face = 9
  WHERE edge_id = 26;
SELECT '#4830.3', (ValidateTopology('city_data')).* UNION
SELECT '#4830.3', '---', null, null ORDER BY 1,2,3,4;
ROLLBACK;
-- 4. Set universal outer face for isolated edge inside a face
BEGIN;
UPDATE city_data.edge_data SET left_face = 0, right_face = 0
  WHERE edge_id = 25;
SELECT '#4830.4', (ValidateTopology('city_data')).* UNION
SELECT '#4830.4', '---', null, null ORDER BY 1,2,3,4;
ROLLBACK;
-- 5. Set universal outer face for face hole
BEGIN;
UPDATE city_data.edge_data SET right_face = 0
  WHERE edge_id = 26;
SELECT '#4830.5', (ValidateTopology('city_data')).* UNION
SELECT '#4830.5', '---', null, null ORDER BY 1,2,3,4;
ROLLBACK;

-- Test ability to call twice in a transaction
-- in presence of mixed face labeling
-- See https://trac.osgeo.org/postgis/ticket/5017
BEGIN;
SELECT '#5017.0', (ValidateTopology('city_data'));
SELECT '#5017.1', (ValidateTopology('city_data'));
update city_data.edge_data SET left_face = 8 WHERE edge_id = 10;
SELECT '#5017.2', (ValidateTopology('city_data')).error;
SELECT '#5017.3', (ValidateTopology('city_data')).error;
ROLLBACK;

-- Test dangling edgerings are never considered shells
-- See https://trac.osgeo.org/postgis/ticket/5105
BEGIN;
SELECT NULL FROM CreateTopology('t5105');
SELECT '#5105.0', TopoGeo_addLineString('t5105', '
LINESTRING(
  29.262792863298348 71.22115103790775,
  29.26598031986849  71.22202978558047,
  29.275379947735576 71.22044935739267,
  29.29461024331857  71.22741507590429,
  29.275379947735576 71.22044935739267,
  29.26598031986849  71.22202978558047,
  29.262792863298348 71.22115103790775
)');
SELECT '#5105.1', TopoGeo_addLineString(
  't5105',
  ST_Translate(geom, 0, -2)
)
FROM t5105.edge WHERE edge_id = 1;
SELECT '#5105.edges_count', count(*) FROM t5105.edge;
SELECT '#5105.faces_count', count(*) FROM t5105.face WHERE face_id > 0;
SELECT '#5105.unexpected_invalidities', * FROM ValidateTopology('t5105');
-- TODO: add some areas to the endpoints of the dangling edges above
--       to form O-O figures
ROLLBACK;

-- See https://trac.osgeo.org/postgis/ticket/5403
BEGIN;
SET search_path TO public;
SELECT NULL FROM topology.CreateTopology('t5403');
SELECT '#5403.0', topology.TopoGeo_addPolygon('t5403',
  'POLYGON((0 0, 5 10,10 0,0 0),(2 2,8 2,5 8,2 2))');
SELECT '#5403.1', * FROM topology.ValidateTopology(
  't5403',
  ST_MakeEnvelope(2,2,4,4)
);
ROLLBACK;

-- See https://trac.osgeo.org/postgis/ticket/5548
BEGIN;
SELECT NULL FROM topology.CreateTopology('t5548');
SELECT '#5548.0', topology.TopoGeo_addPolygon('t5548',
  'POLYGON((0 0, 5 10, 10 0,0 0))');
DELETE FROM t5548.edge;
DELETE FROM t5548.node;
SELECT '#5548.1', * FROM topology.ValidateTopology('t5548',
  ST_MakeEnvelope(2,2,4,4));
SELECT '#1224.1arg', * FROM topology.ST_ValidateTopoGeo('t5548');
SELECT '#1224', * FROM topology.ST_ValidateTopoGeo('t5548',
  ST_MakeEnvelope(2,2,4,4));
SELECT '#1224.null_bbox', * FROM topology.ST_ValidateTopoGeo('t5548',
  NULL::geometry);
SELECT '#1224.disjoint', (array_agg(v))[1] FROM topology.ST_ValidateTopoGeo('t5548',
  ST_MakeEnvelope(20,20,40,40)) v;
ROLLBACK;

-- See https://trac.osgeo.org/postgis/ticket/1224
BEGIN;
-- Resolve the geometry type because the harness schema variable includes a trailing dot.
SELECT n.nspname AS postgis_schema
FROM pg_catalog.pg_type t
JOIN pg_catalog.pg_namespace n ON n.oid = t.typnamespace
WHERE t.oid = pg_catalog.to_regtype(:'schema' || 'geometry') \gset
SET LOCAL search_path TO :"postgis_schema";
SELECT NULL FROM topology.CreateTopology('t1224_empty');
SELECT '#1224.empty_topo', pg_catalog.count(*)
FROM topology.ST_ValidateTopoGeo('t1224_empty');
SELECT NULL FROM topology.CreateTopology('t1224_valid');
SELECT NULL FROM topology.TopoGeo_addPolygon('t1224_valid',
  'POLYGON((0 0, 5 10, 10 0, 0 0))');
SELECT NULL FROM topology.TopoGeo_addPoint('t1224_valid', 'POINT(5 3)');
SELECT NULL FROM topology.CreateTopology('t1224');
SELECT NULL FROM topology.TopoGeo_addPolygon('t1224',
  'POLYGON((0 0, 5 10, 10 0, 0 0))');
DELETE FROM t1224.edge;
DELETE FROM t1224.node;
SELECT '#1224.postgis_sp', * FROM topology.ST_ValidateTopoGeo('t1224');
PREPARE p1224_1 (varchar) AS
  SELECT '#1224.prep1', * FROM topology.ST_ValidateTopoGeo($1);
EXECUTE p1224_1('t1224');
PREPARE p1224_2 (varchar, geometry) AS
  SELECT '#1224.prep2', * FROM topology.ST_ValidateTopoGeo($1, $2);
EXECUTE p1224_2('t1224', ST_MakeEnvelope(2,2,4,4));
EXECUTE p1224_2('t1224', NULL);
DEALLOCATE p1224_1;
DEALLOCATE p1224_2;

SELECT pg_catalog.set_config('search_path', '', true) AS empty_sp \gset
SELECT '#1224.sp_empty.valid', pg_catalog.count(*)
FROM topology.ST_ValidateTopoGeo('t1224_valid');
SELECT '#1224.sp_empty.1arg', * FROM topology.ST_ValidateTopoGeo('t1224');
SELECT '#1224.sp_empty.bbox', * FROM topology.ST_ValidateTopoGeo(
  't1224', :schema ST_MakeEnvelope(2,2,4,4));
SELECT '#1224.sp_empty.disjoint', (pg_catalog.array_agg(v))[1]
FROM topology.ST_ValidateTopoGeo(
  't1224', :schema ST_MakeEnvelope(20,20,40,40)) v;
SELECT '#1224.sp_empty.after_ok', pg_catalog.current_setting('search_path') = '';

DO $$
DECLARE
  msg text;
BEGIN
  BEGIN
    PERFORM topology.ST_ValidateTopoGeo(NULL);
    RAISE EXCEPTION 'NULL toponame unexpectedly accepted';
  EXCEPTION WHEN raise_exception THEN
    GET STACKED DIAGNOSTICS msg = MESSAGE_TEXT;
    IF msg <> 'Topology schema <NULL> does not exist' THEN
      RAISE;
    END IF;
  END;

  BEGIN
    PERFORM topology.ST_ValidateTopoGeo('missing_topo_1224');
    RAISE EXCEPTION 'missing topology unexpectedly accepted under empty search_path';
  EXCEPTION WHEN raise_exception THEN
    GET STACKED DIAGNOSTICS msg = MESSAGE_TEXT;
    IF msg <> 'Topology schema missing_topo_1224 does not exist' THEN
      RAISE;
    END IF;
  END;
END
$$;
SELECT '#1224.sp_empty.after_err', pg_catalog.current_setting('search_path') = '';
ROLLBACK;

-- See https://trac.osgeo.org/postgis/ticket/5766
BEGIN;
SELECT NULL FROM topology.CreateTopology('t5766');
SELECT NULL FROM topology.TopoGeo_addPolygon('t5766', 'POLYGON((0 0, 1 2, 2 0,0 0))');
UPDATE t5766.face SET mbr = ST_MakeEnvelope(0,0,2,2) WHERE face_id = 0; -- bbox matching leftmost ring
SELECT '#5766.1', 'no bbox', (array_agg(v))[1] FROM topology.ValidateTopology('t5766') v;
SELECT '#5766.1', 'overlapping bbox', (array_agg(v))[1] FROM topology.ValidateTopology('t5766', 'POINT(1 1)') v;
SELECT '#5766.1', 'disjoint bbox', (array_agg(v))[1] FROM topology.ValidateTopology('t5766', 'POINT(3 0)') v;
UPDATE t5766.face SET mbr = ST_MakeEnvelope(0,0,1,2) WHERE face_id = 0; -- bbox not matching leftmost ring
SELECT '#5766.2', 'no bbox', (array_agg(v))[1] FROM topology.ValidateTopology('t5766') v;
SELECT '#5766.2', 'overlapping bbox', (array_agg(v))[1] FROM topology.ValidateTopology('t5766', 'POINT(1 1)') v;
SELECT '#5766.2', 'disjoint bbox', (array_agg(v))[1] FROM topology.ValidateTopology('t5766', 'POINT(3 0)') v;
ROLLBACK;

SELECT NULL FROM topology.DropTopology('city_data');

-- See https://trac.osgeo.org/postgis/ticket/6065
BEGIN;
SELECT NULL FROM topology.CreateTopology ('t6065');
INSERT INTO t6065.node (node_id, geom) VALUES
( 1, 'POINT(17.42207545158684 69.11091383590066)' ),
( 2, 'POINT(17.622976580401446 69.12848944101118)' ),
( 3, 'POINT(17.42207545158653 69.11091383590062)' ),
( 4, 'POINT(17.422075702665087 69.11091383235977)' );
INSERT INTO t6065.face (face_id, mbr)
VALUES
( 1, 'POLYGON((17.42207545158684 69.11091383235974,17.42207545158684 69.11091383590066,17.422075702665087 69.11091383590066,17.422075702665087 69.11091383235974,17.42207545158684 69.11091383235974))' ),
( 2, 'POLYGON((17.42207545158653 69.11091383235974,17.42207545158653 69.12848944101118,17.622976580401446 69.12848944101118,17.622976580401446 69.11091383235974,17.42207545158653 69.11091383235974))' );
INSERT INTO t6065.edge (edge_id,start_node,end_node,next_left_edge,next_right_edge,left_face,right_face,geom)
VALUES
( 1,1,4,3,4,2,1,'LINESTRING(17.42207545158684 69.11091383590066,17.422075702665087 69.11091383235977)' ),
( 2,3,1,1,2,2,2,'LINESTRING(17.42207545158653 69.11091383590062,17.42207545158684 69.11091383590066)' ),
( 3,4,2,-3,-4,2,2,'LINESTRING(17.422075702665087 69.11091383235977,17.579930758184094 69.12294910230447,17.622976580401446 69.12848944101118)' ),
( 4,1,4,-1,-2,1,2,'LINESTRING(17.42207545158684 69.11091383590066,17.42207570266477 69.11091383235974,17.422075702665087 69.11091383235977)' );
SELECT '#6065', 'invalidities', * FROM topology.ValidateTopology('t6065');
ROLLBACK;



-- See https://trac.osgeo.org/postgis/ticket/6138
BEGIN;
SELECT NULL FROM CreateTopology('t6138');

COPY t6138.node(node_id,geom) FROM stdin;
1	0101000000831D215B88333540107B41F4E66A5140
2	01010000005163B45884333540352259FDE66A5140
3	0101000000685E205B88333540B7363CF4E66A5140
\.

COPY t6138.edge_data(
  edge_id,
  start_node,
  end_node,
  next_left_edge,
  abs_next_left_edge,
  next_right_edge,
  abs_next_right_edge,
  left_face,
  right_face,
  geom
)
FROM stdin;
1	2	1	-2	2	1	1	0	0	0102000000030000005163B45884333540352259FDE66A51406043FEC3BA333540C0BFF081E66A5140831D215B88333540107B41F4E66A5140
2	3	1	-1	1	2	2	0	0	010200000002000000685E205B88333540B7363CF4E66A5140831D215B88333540107B41F4E66A5140
\.

SELECT NULL FROM setval('t6138.edge_data_edge_id_seq', 2);
SELECT NULL FROM setval('t6138.node_node_id_seq', 3);

SELECT 't6139', 'invalidity', * FROM ValidateTopology('t6138');
SELECT 't6138', 'end of validation';

-- A stored search_path is data, not executable SQL. Exercise the dynamic
-- search_path handling with a harmless marker statement.
DROP TABLE IF EXISTS public.sec035_search_path_marker;
DO $$
BEGIN
  PERFORM topology.CreateTopology('sec035_search_path_test');
  PERFORM pg_catalog.set_config(
    'search_path',
    'public,x;CREATE/**/TABLE/**/IF/**/NOT/**/EXISTS/**/public.sec035_search_path_marker/**/AS/**/SELECT/**/current_user/**/AS/**/who;--',
    true
  );
  PERFORM topology.ValidateTopology('sec035_search_path_test');
END
$$;
SELECT to_regclass('public.sec035_search_path_marker') IS NOT NULL;
DROP TABLE IF EXISTS public.sec035_search_path_marker;
SELECT topology.DropTopology('sec035_search_path_test');

-- Topology edits must use the catalog sequence, not execute the column default.
DO $$
DECLARE
  marker_called boolean;
  message text;
BEGIN
  PERFORM topology.CreateTopology('sec035_populate_test');
  CREATE SEQUENCE public.sec035_default_marker_seq;
  CREATE FUNCTION public.sec035_default_function() RETURNS bigint
  LANGUAGE plpgsql AS $func$
  BEGIN
    RETURN pg_catalog.nextval('public.sec035_default_marker_seq'::regclass);
  END;
  $func$;
  ALTER TABLE sec035_populate_test.node
    ALTER COLUMN node_id SET DEFAULT public.sec035_default_function();
  BEGIN
    PERFORM topology.AddNode('sec035_populate_test', 'POINT(1 1)');
    RAISE EXCEPTION 'default without a sequence dependency unexpectedly accepted';
  EXCEPTION WHEN raise_exception THEN
    GET STACKED DIAGNOSTICS message = MESSAGE_TEXT;
    IF message NOT LIKE 'Could not find a sequence dependency for %.%' THEN
      RAISE;
    END IF;
  END;
  -- Sequence state survives the expected exception subtransaction rollback.
  SELECT is_called INTO marker_called FROM public.sec035_default_marker_seq;
  IF marker_called THEN
    RAISE EXCEPTION 'AddNode executed the node_id default';
  END IF;
  ALTER TABLE sec035_populate_test.node
    ALTER COLUMN node_id SET DEFAULT pg_catalog.nextval('sec035_populate_test.node_node_id_seq'::regclass);
  DROP FUNCTION public.sec035_default_function();
  DROP SEQUENCE public.sec035_default_marker_seq;
  PERFORM topology.DropTopology('sec035_populate_test');
END
$$;

-- Sequence lookup rejects ambiguous or absent DEFAULT dependencies, while
-- retaining the identity-column fallback.
DO $$
DECLARE
  message text;
BEGIN
  CREATE SCHEMA sec035_sequence_test;
  CREATE SEQUENCE sec035_sequence_test.first_seq;
  CREATE SEQUENCE sec035_sequence_test.second_seq;
  CREATE TABLE sec035_sequence_test.ambiguous_id (
    id bigint DEFAULT nextval('sec035_sequence_test.first_seq'::regclass)
            + nextval('sec035_sequence_test.second_seq'::regclass)
  );
  CREATE TABLE sec035_sequence_test.dropped_default_id (id serial);
  ALTER TABLE sec035_sequence_test.dropped_default_id ALTER COLUMN id DROP DEFAULT;
  CREATE TABLE sec035_sequence_test.identity_id (
    id bigint GENERATED BY DEFAULT AS IDENTITY
  );

  BEGIN
    PERFORM topology._NextPrimaryKeyValue('sec035_sequence_test', 'ambiguous_id', 'id');
    RAISE EXCEPTION 'ambiguous default unexpectedly accepted';
  EXCEPTION WHEN raise_exception THEN
    GET STACKED DIAGNOSTICS message = MESSAGE_TEXT;
    IF message NOT LIKE 'Column %.% default depends on multiple sequences' THEN
      RAISE;
    END IF;
    RAISE NOTICE 'ambiguous default rejected';
  END;

  BEGIN
    PERFORM topology._NextPrimaryKeyValue('sec035_sequence_test', 'dropped_default_id', 'id');
    RAISE EXCEPTION 'column without sequence default unexpectedly accepted';
  EXCEPTION WHEN raise_exception THEN
    GET STACKED DIAGNOSTICS message = MESSAGE_TEXT;
    IF message NOT LIKE 'Could not find a sequence dependency for %.%' THEN
      RAISE;
    END IF;
    RAISE NOTICE 'dropped serial default rejected';
  END;

  IF topology._NextPrimaryKeyValue('sec035_sequence_test', 'identity_id', 'id') <> 1 THEN
    RAISE EXCEPTION 'identity sequence fallback returned an unexpected value';
  END IF;
  RAISE NOTICE 'identity sequence fallback accepted';
  DROP SCHEMA sec035_sequence_test CASCADE;
END
$$;

-- Coincident nodes check compares 2D XY coordinates (ignoring Z) with GiST bbox filter.
SELECT NULL FROM topology.CreateTopology('t_coincident_z', 0, 0, true);
INSERT INTO t_coincident_z.node (node_id, containing_face, geom) VALUES
  (1, 0, 'POINT Z (0 0 1)'),
  (2, 0, 'POINT Z (0 0 2)'),
  (3, 0, 'POINT Z (1 0 1)'),
  (4, 0, 'POINT Z (2 0 1)'),
  (5, 0, 'POINT Z (3 3 5)'),
  (6, 0, 'POINT Z (3 3 5)'),
  (7, 0, 'POINT Z (-0.0 5 1)'),
  (8, 0, 'POINT Z (0.0 5 2)');
SELECT 'coincident_z.all', * FROM topology.ValidateTopology('t_coincident_z')
ORDER BY 2, 3, 4;
SELECT 'coincident_z.bbox_match', * FROM topology.ValidateTopology(
  't_coincident_z',
  ST_MakeEnvelope(-1, -1, 1, 1)
) ORDER BY 2, 3, 4;
SELECT 'coincident_z.bbox_disjoint', * FROM topology.ValidateTopology(
  't_coincident_z',
  ST_MakeEnvelope(10, 10, 20, 20)
) ORDER BY 2, 3, 4;
SELECT NULL FROM topology.DropTopology('t_coincident_z');

-- Edge ring closing on -0 against its 0 start node validates
SELECT NULL FROM topology.CreateTopology('t_negzero');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_negzero', 'LINESTRING(0 0, 10 0, 10 10, 0 10, 0 0)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_negzero', 'LINESTRING(10 5, 7 5)');
SELECT NULL FROM t_negzero.edge e,
  topology.ST_ChangeEdgeGeom('t_negzero', e.edge_id, ST_SetPoint(e.geom, ST_NPoints(e.geom) - 1, ST_MakePoint('-0'::float8, 0)))
  WHERE ST_Equals(ST_EndPoint(e.geom), 'POINT(0 0)');
SELECT 'negzero.sign', ST_X(ST_EndPoint(geom))::text FROM t_negzero.edge WHERE ST_Equals(ST_EndPoint(geom), 'POINT(0 0)');
SELECT 'negzero', * FROM topology.ValidateTopology('t_negzero');
SELECT 'negzero.face', ST_AsText(topology.ST_GetFaceGeometry('t_negzero', 1));
SELECT NULL FROM topology.DropTopology('t_negzero');

\set VERBOSITY terse
set client_min_messages to ERROR;

-- #4862: validation returns the same columns without a named composite.
SELECT pg_get_function_result('topology.ValidateTopology(varchar, geometry)'::regprocedure);
SELECT pg_get_function_result('topology.ST_ValidateTopoGeo(varchar, geometry)'::regprocedure);
SELECT * FROM topology._CheckEdgeLinking(4294967298, -4294967297, 0, 0);

-- Compare the geometry diagnostics on the fixture used by legacy_invalid.
\i :regdir/../topology/test/invalid_topology.sql
SELECT '#5865.geometry', error, id1, id2,
  count(*) FILTER (WHERE geometry_only), count(*) FILTER (WHERE NOT geometry_only)
FROM (
  SELECT true AS geometry_only, * FROM topology._ValidateTopologyGeometry('invalid_topology')
  UNION ALL
  SELECT false, * FROM topology.ValidateTopology('invalid_topology')
  WHERE error NOT IN ('face without edges', 'invalid next_left_edge', 'invalid next_right_edge')
) AS errors
GROUP BY error, id1, id2
ORDER BY error, id1, id2;
SELECT NULL FROM topology.DropTopology('invalid_topology');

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

-- The shell of a face is found from its edge nearest to a point outside.
-- An edge that is not on the shell can be at the same computed distance:
-- a hole starting one double above the shell corner on each axis, with
-- the smaller or the larger edge id.
BEGIN;
DO $$
DECLARE
  shell geometry := 'LINESTRING(-0.5 -0.5,10 -0.5,10 10,-0.5 10,-0.5 -0.5)';
  corner geometry := ST_Point(-0.49999999999999994, -0.49999999999999994);
  hole geometry := ST_MakeLine(ARRAY[corner, ST_Point(1, 2), ST_Point(2, 1), corner]);
  t text;
  ring geometry;
  n bigint;
BEGIN
  FOREACH t IN ARRAY ARRAY['hole_first', 'shell_first'] LOOP
    PERFORM topology.CreateTopology(t);
    FOREACH ring IN ARRAY
      CASE WHEN t = 'hole_first' THEN ARRAY[hole, shell] ELSE ARRAY[shell, hole] END
    LOOP
      n := topology.ST_AddIsoNode(t, NULL, ST_StartPoint(ring));
      PERFORM topology.ST_AddEdgeModFace(t, n, n, ring);
    END LOOP;
  END LOOP;
END;
$$;
SELECT t, ST_Equals(topology._ValidateTopologyGetFaceShellMaximalEdgeRing(t, 2),
                    ST_MakeEnvelope(-0.5, -0.5, 10, 10)),
       (SELECT count(*) FROM topology.ValidateTopology(t, ST_MakeEnvelope(4, 4, 6, 6)))
FROM (VALUES ('hole_first'), ('shell_first')) AS cases(t)
ORDER BY t;
ROLLBACK;

-- Or it can come out nearer: the distance to a diagonal shell segment
-- can round one unit above the distance to a vertex strictly inside the
-- face. Edge 1 is the shell; edges 2 and 3 form a hole at that vertex, or
-- edge 2 is an isolated edge there, in the last case one whose ring gets
-- a counterclockwise orientation from rounding. Then the hole is broken
-- in ways that must not make it pass for the shell or stop the validation;
-- in the last two only edge 2 passes through that vertex, so that its ring
-- is the one walked: it has a gap in the middle, or it does not close.
BEGIN;
CREATE TEMP TABLE nearer(t text, inside_not_farther boolean, shell_found boolean, errors bigint) ON COMMIT DROP;
DO $$
DECLARE
  shell geometry := 'LINESTRING(0 1.00518,1.00406 0,10 0,10 10,0 10,0 1.00518)';
  inside geometry := 'POINT(0.5031468014707563 0.5014719527693816)';
  far geometry := 'POINT(2 3)';
  corner geometry;
  t text;
  n bigint;
  face bigint;
BEGIN
  FOREACH t IN ARRAY ARRAY['isolated', 'hole', 'unwalkable', 'mislabeled', 'gap', 'open', 'hole_z', 'retraced'] LOOP
    PERFORM topology.CreateTopology(t, 0, 0, t = 'hole_z');
    IF t = 'hole_z' THEN
      -- The ends of the shell differ in Z: rings close in XY.
      shell := ST_SetPoint(ST_Force3D(shell), 0, ST_Translate(ST_Force3D(ST_StartPoint(shell)), 0, 0, 1));
      inside := ST_Force3D(inside);
      far := ST_Force3D(far);
    END IF;
    IF t = 'retraced' THEN
      shell := 'LINESTRING(0 1.00518,1.00406 0,5e10 0,5e10 5e10,0 5e10,0 1.00518)';
      inside := ST_Force2D(inside);
      far := 'POINT(1e10 2e10)';
    END IF;
    n := topology.ST_AddIsoNode(t, NULL, ST_StartPoint(shell));
    PERFORM topology.ST_AddEdgeModFace(t, n, n, shell);
    corner := CASE WHEN t IN ('gap', 'open') THEN ST_Point(1.5, 2.5) ELSE inside END;
    n := topology.ST_AddIsoNode(t, NULL, corner);
    PERFORM topology.ST_AddEdgeModFace(t, n, topology.ST_AddIsoNode(t, NULL, far),
      CASE WHEN t = 'retraced'
      THEN ST_MakeLine(ARRAY[inside, ST_Point(2.55, 1.77), ST_Point(0.1, 3), ST_Point(0.01, 4.35), ST_Point(4e10, 1e10), far])
      ELSE ST_MakeLine(ARRAY[corner, inside, far]) END);
    IF t NOT IN ('isolated', 'retraced') THEN
      PERFORM topology.ST_AddEdgeModFace(t, n + 1, n, ST_MakeLine(ARRAY[far,
        CASE WHEN t IN ('gap', 'open') THEN ST_Point(1, 3.5) ELSE ST_Translate(far, 1, -1) END, corner]));
    END IF;
    IF t = 'unwalkable' THEN
      -- From edge 2 the walk enters the shell and never comes back.
      EXECUTE format('UPDATE %I.edge_data SET next_left_edge = 1, abs_next_left_edge = 1,
                        next_right_edge = 1, abs_next_right_edge = 1 WHERE edge_id = 2', t);
    ELSIF t IN ('mislabeled', 'gap', 'open') THEN
      -- The counterclockwise side of the hole claims the outer face:
      -- along edge 2 only, or all the way but with edge 3 detached from
      -- the end of edge 2 or from its start.
      EXECUTE format('UPDATE %I.edge_data SET left_face = right_face, right_face = left_face
                      WHERE edge_id = 2 OR (edge_id = 3 AND %L)', t, t <> 'mislabeled');
      IF t <> 'mislabeled' THEN
        EXECUTE format('UPDATE %I.edge_data SET geom = ST_SetPoint(geom, %s, ST_Translate(ST_PointN(geom, %s), 0.3, 0.3))
                        WHERE edge_id = 3', t, CASE t WHEN 'gap' THEN 0 ELSE 2 END, CASE t WHEN 'gap' THEN 1 ELSE 3 END);
      END IF;
    END IF;
    EXECUTE format('SELECT face_id FROM %I.face ORDER BY ST_Area(mbr) DESC NULLS LAST LIMIT 1', t) INTO face;
    EXECUTE format(
      'INSERT INTO nearer
       SELECT %1$L,
              (SELECT min(geom <-> ST_Point(-1, -1)) FILTER (WHERE edge_id > 1)
                      <= min(geom <-> ST_Point(-1, -1)) FILTER (WHERE edge_id = 1) FROM %1$I.edge),
              ST_Equals(topology._ValidateTopologyGetFaceShellMaximalEdgeRing(%1$L, %2$L),
                        ST_MakePolygon(ST_Force2D(%3$L::geometry))),
              (SELECT count(*) FROM topology.ValidateTopology(%1$L, ST_MakeEnvelope(5, 5, 7, 7))
               WHERE error = ''face has wrong mbr'')',
      t, face, shell);
  END LOOP;
END;
$$;
SELECT * FROM nearer ORDER BY t;
ROLLBACK;

-- An edge out of the shell that names the face on its side makes the
-- mbr of the face wrong; this is still reported when that edge, or
-- another one its ring leads to, computes nearer than the shell.
-- One exactly as near as the shell is passed over.
BEGIN;
CREATE TEMP TABLE outside(t text, error text, id1 bigint) ON COMMIT DROP;
DO $$
DECLARE
  t text;
  topo text;
BEGIN
  FOREACH t IN ARRAY ARRAY['hole', 'edge', 'tied', 'chain'] LOOP
    topo := 'outside_' || t;
    PERFORM topology.CreateTopology(topo);
    PERFORM topology.TopoGeo_AddLineString(topo,
      CASE t WHEN 'chain' THEN 'LINESTRING(0 1,1 0,10 0,10 10,0 10,0 1)'
             WHEN 'tied' THEN 'LINESTRING(0 0,10 1,10 10,0 10,0 0)'
             ELSE 'LINESTRING(0 0,10 0,10 10,0 10,0 0)' END::geometry);
    PERFORM topology.TopoGeo_AddLineString(topo,
      CASE t WHEN 'hole' THEN 'LINESTRING(-1e-13 0,-1e-13 8,-4 8,-1e-13 0)'
             WHEN 'edge' THEN 'LINESTRING(-1e-13 0,-1e-13 8,-4 8)'
             WHEN 'tied' THEN 'LINESTRING(0 0,12 0)'
             ELSE 'LINESTRING(0.4999999999999 0.5,0.1 0.8999999999999)' END::geometry);
    IF t = 'chain' THEN
      PERFORM topology.TopoGeo_AddLineString(topo, 'LINESTRING(0.1 0.8999999999999,-4 4.9999999999999)');
    END IF;
    EXECUTE format('UPDATE %I.edge_data SET right_face = 1, left_face = CASE WHEN %L = ''hole'' THEN left_face ELSE 1 END WHERE edge_id > 1',
      topo, t);
    EXECUTE format('INSERT INTO outside SELECT %L, error, id1 FROM topology.ValidateTopology(%L, ST_MakeEnvelope(4, 4, 6, 6))',
      t, topo);
  END LOOP;
END;
$$;
SELECT 'outside', * FROM outside ORDER BY t, error;
ROLLBACK;

-- The distance to an isolated edge inside the face rounds below both
-- the distance to the shell and the distance to its own bounding box.
BEGIN;
SELECT NULL FROM topology.CreateTopology('below');
SELECT NULL FROM topology.ST_AddIsoNode('below', NULL, 'POINT(0 0)') AS n,
  LATERAL topology.ST_AddEdgeModFace('below', n, n, 'LINESTRING(0 0,10 0,10 10,0 10,0 0)');
SELECT NULL FROM topology.ST_AddIsoNode('below', NULL, 'POINT(1e-18 6e-18)') AS a,
  topology.ST_AddIsoNode('below', NULL, 'POINT(1 1)') AS b,
  LATERAL topology.ST_AddEdgeModFace('below', a, b, 'LINESTRING(1e-18 6e-18,6e-18 1e-18,1 1)');
ANALYZE below.edge_data;
-- Exercise the plan that used to fail on the very first KNN lookup.
SET LOCAL enable_seqscan = off;
SELECT 'below', count(*) FROM topology.ValidateTopology('below', ST_MakeEnvelope(4, 4, 6, 6));
ROLLBACK;

-- Topologies with integer and bigint ids are validated one after another,
-- and edges beyond the float range have no distance to order by.
BEGIN;
SELECT NULL FROM topology.CreateTopology('large_ids', 0, 0, false, 0, true);
SELECT NULL FROM topology.TopoGeo_AddLineString('large_ids', 'LINESTRING(0 0,10 0,10 10,0 10,0 0)');
SELECT NULL FROM topology.CreateTopology('huge');
SELECT NULL FROM topology.TopoGeo_AddLineString('huge', 'LINESTRING(2e38 2.5e38,2.5e38 2.5e38)');
SELECT NULL FROM topology.TopoGeo_AddLineString('huge', 'LINESTRING(2e38 2.8e38,2.5e38 2.8e38)');
SELECT NULL FROM topology.TopoGeo_AddLineString('huge', 'LINESTRING(-3e38 3e38,3e38 -3e38,3e38 3e38)');
SELECT NULL FROM topology.TopoGeo_AddLineString('huge', 'LINESTRING(3e38 3e38,-3e38 3e38)');
SELECT 'mixed-ids', t, count(e)
FROM (VALUES (1, 'city_data', ST_MakeEnvelope(14, 17, 16, 19)),
             (2, 'large_ids', ST_MakeEnvelope(4, 4, 6, 6)),
             (3, 'huge', ST_MakeEnvelope(1, 1, 2, 2))) AS v(i, t, box)
     LEFT JOIN LATERAL topology.ValidateTopology(v.t, v.box) AS e ON true
GROUP BY i, t
ORDER BY i;
ROLLBACK;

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

SAVEPOINT empty_topology;
DELETE FROM t1224_empty.face WHERE face_id = 0;
SELECT '#1224.missing_universal', c.label, v.*
FROM (VALUES ('all', NULL::geometry),
             ('disjoint', ST_MakeEnvelope(20, 20, 40, 40))) AS c(label, bbox)
CROSS JOIN LATERAL topology.ST_ValidateTopoGeo('t1224_empty', c.bbox) v
ORDER BY c.label, v.error, v.id1, v.id2;
ROLLBACK TO empty_topology;

INSERT INTO t1224_empty.node (node_id, containing_face, geom) VALUES
  (1, 0, 'POINT EMPTY'), (2, 0, 'POINT(0 NaN)'), (3, 0, NULL);
SELECT '#1224.invalid_nodes', * FROM topology.ST_ValidateTopoGeo('t1224_empty')
ORDER BY 2, 3, 4;
ROLLBACK TO empty_topology;

INSERT INTO t1224_empty.face (face_id, mbr) VALUES (-1, ST_MakeEnvelope(0, 0, 1, 1));
SELECT '#1224.invalid_face', * FROM topology.ST_ValidateTopoGeo('t1224_empty')
ORDER BY 2, 3, 4;
ROLLBACK TO empty_topology;

SELECT NULL FROM topology.CreateTopology('t1224_valid');
SELECT NULL FROM topology.TopoGeo_AddLineString('t1224_valid',
  'LINESTRING(0 0,10 0,10 10,0 10,0 0)');

-- Give a counterclockwise shell to face 0.
SAVEPOINT shell;
UPDATE t1224_valid.edge_data SET left_face = 0 WHERE edge_id = 1;
DELETE FROM t1224_valid.face WHERE face_id = 1;
SELECT '#1224.universal_shell', * FROM topology.ST_ValidateTopoGeo('t1224_valid')
ORDER BY 2, 3, 4;
ROLLBACK TO shell;

-- Face 2 fills the hole in face 1, with face 0 outside face 1.
SELECT NULL FROM topology.TopoGeo_AddLineString('t1224_valid',
  'LINESTRING(2 2,4 2,4 4,2 4,2 2)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t1224_valid', 'LINESTRING(6 6,7 7)');
SELECT '#1224.valid_island', count(*) FROM topology.ST_ValidateTopoGeo('t1224_valid');

-- The clockwise side of the island and both sides of the dangling edge
-- are inside face 1.
SAVEPOINT island;
UPDATE t1224_valid.edge_data SET right_face = 0 WHERE edge_id = 2;
SELECT '#1224.universal_island_hole', * FROM topology.ST_ValidateTopoGeo('t1224_valid')
ORDER BY 2, 3, 4;

-- Slide face 2 across the boundary of face 1.
UPDATE t1224_valid.edge_data SET geom = ST_Translate(geom, 7, 0) WHERE edge_id = 2;
UPDATE t1224_valid.node SET geom = ST_Translate(geom, 7, 0) WHERE node_id = 2;
UPDATE t1224_valid.face SET mbr = ST_Translate(mbr, 7, 0) WHERE face_id = 2;
SELECT '#1224.overlapping_faces', * FROM topology.ST_ValidateTopoGeo('t1224_valid')
ORDER BY 2, 3, 4;
ROLLBACK TO island;

UPDATE t1224_valid.edge_data SET left_face = 0, right_face = 0 WHERE edge_id = 3;
SELECT '#1224.universal_dangling', * FROM topology.ST_ValidateTopoGeo('t1224_valid')
ORDER BY 2, 3, 4;

-- A dangling edge alone cannot bound a face.
INSERT INTO t1224_valid.face (face_id, mbr) VALUES (3, ST_MakeEnvelope(6, 6, 7, 7));
UPDATE t1224_valid.edge_data SET left_face = 3, right_face = 3 WHERE edge_id = 3;
SELECT '#1224.dangling_face', * FROM topology.ST_ValidateTopoGeo('t1224_valid')
ORDER BY 2, 3, 4;
ROLLBACK TO island;

UPDATE t1224_valid.face SET mbr = NULL WHERE face_id = 2;
SELECT '#1224.null_face_mbr', * FROM topology.ST_ValidateTopoGeo('t1224_valid')
ORDER BY 2, 3, 4;
ROLLBACK TO island;

-- Change only the absolute links while still satisfying both foreign keys.
SET CONSTRAINTS ALL IMMEDIATE;
ALTER TABLE t1224_valid.edge_data DISABLE TRIGGER edge_data_sync_links;
UPDATE t1224_valid.edge_data SET abs_next_left_edge = 2, abs_next_right_edge = 3
WHERE edge_id = 1;
-- A stale cache must not hide unrelated ring errors.
UPDATE t1224_valid.edge_data SET right_face = 0 WHERE edge_id = 2;
SELECT '#1224.abs_links', * FROM topology.ST_ValidateTopoGeo('t1224_valid')
ORDER BY 2, 3, 4;
UPDATE t1224_valid.edge_data SET right_face = 1 WHERE edge_id = 2;
SELECT '#1224.abs_repaired', topology.RecomputeEdgeLinking('t1224_valid');
SELECT '#1224.abs_after', count(*) FROM topology.ST_ValidateTopoGeo('t1224_valid');
ROLLBACK TO island;

UPDATE t1224_valid.edge_data SET geom = 'LINESTRING EMPTY' WHERE edge_id = 3;
SELECT '#1224.empty_edge', * FROM topology.ST_ValidateTopoGeo('t1224_valid')
ORDER BY 2, 3, 4;
ROLLBACK TO island;

-- A topology with unknown SRID can store a geometry with a different SRID.
UPDATE t1224_valid.edge_data SET geom = ST_SetSRID(geom, 4326) WHERE edge_id = 1;
SELECT '#1224.mixed_srids', * FROM topology.ST_ValidateTopoGeo('t1224_valid')
ORDER BY 2, 3, 4;
ROLLBACK TO island;

-- Face reconstruction uses the registered SRID, even if all primitives agree.
UPDATE topology.topology SET srid = 4326 WHERE name = 't1224_valid';
SELECT '#1224.registered_srid', * FROM topology.ST_ValidateTopoGeo('t1224_valid');
ROLLBACK TO island;

DELETE FROM topology.topology WHERE name = 't1224_valid';
SELECT '#1224.unregistered', count(*) FROM topology.ST_ValidateTopoGeo('t1224_valid');
ROLLBACK TO island;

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
SELECT '#6065', 'invalidities', * FROM topology.ValidateTopology('t6065') ORDER BY 3, 4, 5;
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

-- A cell boundary crosses the edge, but neither endpoint is in the box.
BEGIN;
SELECT NULL FROM topology.CreateTopology('t_box_link');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_box_link', 'LINESTRING(0 0,10 0)');
UPDATE t_box_link.edge_data SET next_left_edge = edge_id;
SELECT 'box.link', * FROM topology.ValidateTopology('t_box_link', ST_MakeEnvelope(4,-1,6,1));
SELECT 'box.away', count(*) FROM topology.ValidateTopology('t_box_link', ST_MakeEnvelope(4,2,6,3));
ROLLBACK;

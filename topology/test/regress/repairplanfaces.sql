\set VERBOSITY terse
set client_min_messages to WARNING;

SELECT NULL FROM topology.CreateTopology('rp', 4326);

-- Rectangle cut by a vertical chord (edge 7) into faces 1 and 2, and
-- a separate closed edge (edge 8) around face 3
SELECT 'nodes', count(ST_AddIsoNode('rp', 0, ST_SetSRID(ST_MakePoint(x, y), 4326)))
FROM (VALUES (0,0),(5,0),(10,0),(10,10),(5,10),(0,10),(20,0)) v(x, y);
SELECT 'edge', ST_AddEdgeModFace('rp', a, b, ST_GeomFromText(g, 4326))
FROM (VALUES
	(1, 2, 'LINESTRING(0 0,5 0)'),
	(2, 3, 'LINESTRING(5 0,10 0)'),
	(3, 4, 'LINESTRING(10 0,10 10)'),
	(4, 5, 'LINESTRING(10 10,5 10)'),
	(5, 6, 'LINESTRING(5 10,0 10)'),
	(6, 1, 'LINESTRING(0 10,0 0)'),
	(2, 5, 'LINESTRING(5 0,5 10)'),
	(7, 7, 'LINESTRING(20 0,22 0,22 2,20 2,20 0)')
) v(a, b, g);

CREATE FUNCTION pg_temp.plan(seeds bigint[], unref bigint[] DEFAULT NULL, max_edges bigint DEFAULT 0)
RETURNS TABLE(kind text, edge_id bigint, old_face bigint, new_face bigint,
	left_face bigint, right_face bigint, role text, reason text, mbr text, srid int)
AS $$
	SELECT kind, edge_id, old_face, new_face, left_face, right_face, role, reason,
		ST_AsText(mbr), ST_SRID(mbr)
	FROM topology._RepairPlanFaces('rp', seeds, unref, max_edges)
$$ LANGUAGE sql;

SELECT pg_get_function_result('topology._RepairPlanFaces(varchar, bigint[], bigint[], bigint)'::regprocedure);

-- Valid topology: faces are kept
SELECT 'valid', * FROM pg_temp.plan(ARRAY[7]);

-- The unprefixed topology record can name the current session's temp schema.
BEGIN;
CREATE TEMP TABLE edge_data AS TABLE rp.edge_data;
CREATE TEMP TABLE face AS TABLE rp.face;
SELECT 'pg_temp', p.kind, p.old_face, p.new_face, p.role
FROM topology.topology t
CROSS JOIN LATERAL topology._RepairPlanFaces(
	ROW(t.id, 'pg_temp', t.srid, t.precision, t.hasz, t.useslargeids)::topology.topology,
	ARRAY[7]::bigint[]
) p
WHERE t.name = 'rp'
ORDER BY p.old_face, p.new_face, p.kind;
ROLLBACK;

-- Both sides of the chord name the same face, faces 1 and 2 merged by labels
BEGIN;
UPDATE rp.edge_data SET left_face = 1 WHERE left_face = 2;
UPDATE rp.edge_data SET right_face = 1 WHERE right_face = 2;
DELETE FROM rp.face WHERE face_id = 2;
UPDATE rp.face SET mbr = ST_GeomFromText('POLYGON((0 0,0 10,10 10,10 0,0 0))', 4326) WHERE face_id = 1;

SELECT (SELECT last_value::text || is_called FROM rp.face_face_id_seq) AS seq0,
	md5((SELECT array_agg(f ORDER BY face_id) FROM rp.face f)::text ||
	    (SELECT array_agg(e ORDER BY edge_id) FROM rp.edge_data e)::text) AS tbl0 \gset
SELECT 'unsplit', * FROM pg_temp.plan(ARRAY[7]);
SELECT 'limited', * FROM pg_temp.plan(ARRAY[7], NULL, 3);
SELECT (SELECT last_value::text || is_called FROM rp.face_face_id_seq) AS seq1,
	md5((SELECT array_agg(f ORDER BY face_id) FROM rp.face f)::text ||
	    (SELECT array_agg(e ORDER BY edge_id) FROM rp.edge_data e)::text) AS tbl1 \gset
SELECT 'sequence untouched', :'seq0' = :'seq1', 'tables untouched', :'tbl0' = :'tbl1';
ROLLBACK;

-- Universal face labelled shell
BEGIN;
UPDATE rp.edge_data SET left_face = 0 WHERE edge_id = 8;
DELETE FROM rp.face WHERE face_id = 3;
SELECT 'shell', * FROM pg_temp.plan(ARRAY[8]);
ROLLBACK;

-- A wall of the left half labelled as the right half
BEGIN;
UPDATE rp.edge_data SET left_face = (SELECT left_face FROM rp.edge_data WHERE edge_id = 3)
WHERE edge_id = 1;
SELECT 'ambiguous', * FROM pg_temp.plan(ARRAY[1]);
SELECT 'evidence', * FROM pg_temp.plan(ARRAY[1], ARRAY[1, 2]);
ROLLBACK;

-- A kept face whose row is missing gets one
BEGIN;
ALTER TABLE rp.edge_data DROP CONSTRAINT left_face_exists, DROP CONSTRAINT right_face_exists;
DELETE FROM rp.face WHERE face_id = 2;
SELECT 'missing', * FROM pg_temp.plan(ARRAY[7]);
ROLLBACK;

-- Edge 8 names face 3 on both sides, and separates it from nothing.
-- The refusal leaves nothing of the plan for the valid faces 1 and 2.
BEGIN;
UPDATE rp.edge_data SET right_face = 3 WHERE edge_id = 8;
SELECT 'orphan', * FROM pg_temp.plan(ARRAY[7, 8]);
SELECT 'retired', * FROM pg_temp.plan(ARRAY[7, 8], ARRAY[3]);
ROLLBACK;

-- An unlabelled loop (edge 9) around face 3: its new face takes the
-- outside of edge 8, which no label leads to
BEGIN;
SELECT 'node', ST_AddIsoNode('rp', 0, ST_SetSRID(ST_MakePoint(18, -2), 4326));
SELECT 'edge', ST_AddEdgeModFace('rp', 8, 8, ST_GeomFromText('LINESTRING(18 -2,24 -2,24 4,18 4,18 -2)', 4326));
UPDATE rp.edge_data SET left_face = 0, right_face = 0 WHERE edge_id = 9;
UPDATE rp.edge_data SET right_face = 0 WHERE edge_id = 8;
DELETE FROM rp.face WHERE face_id > 3;
SELECT 'island', * FROM pg_temp.plan(ARRAY[9]);
SELECT 'island limited', * FROM pg_temp.plan(ARRAY[9], NULL, 1);
ROLLBACK;

-- Argument errors
SELECT 'bad name' FROM topology._RepairPlanFaces('nonexistent', ARRAY[1]::bigint[]);
SELECT 'null name' FROM topology._RepairPlanFaces(NULL, ARRAY[1]::bigint[]);
SELECT 'null seeds' FROM topology._RepairPlanFaces('rp', NULL);
SELECT 'null seed' FROM topology._RepairPlanFaces('rp', ARRAY[1, NULL]::bigint[]);
SELECT 'null unreferenced' FROM topology._RepairPlanFaces('rp', ARRAY[1], ARRAY[NULL]::bigint[]);
SELECT 'no twin' FROM topology._RepairPlanFaces('rp', ARRAY[-9223372036854775808]);
SELECT 'negative max' FROM topology._RepairPlanFaces('rp', ARRAY[1], NULL, -1);
SELECT 'no edge' FROM topology._RepairPlanFaces('rp', ARRAY[99999]::bigint[]);
SELECT 'empty' , count(*) FROM topology._RepairPlanFaces('rp', ARRAY[]::bigint[]);

-- Subtransaction unwind inside PL/pgSQL must restore be_data state immediately
DO $$
DECLARE
  x int;
BEGIN
  BEGIN
    PERFORM * FROM topology._RepairPlanFaces('nonexistent', ARRAY[1]::bigint[]);
  EXCEPTION WHEN OTHERS THEN
    RAISE WARNING 'caught repairplanfaces: %', SQLERRM;
  END;
  BEGIN
    PERFORM topology.GetFaceContainingPoint('nonexistent_gfcp', 'POINT(0 0)');
  EXCEPTION WHEN OTHERS THEN
    RAISE WARNING 'caught getfacecontainingpoint: %', SQLERRM;
  END;
  BEGIN
    x := topology.GetTopologyId('nonexistent_topo');
  EXCEPTION WHEN OTHERS THEN
    RAISE WARNING 'caught gettopologyid: %', SQLERRM;
  END;
  x := topology.GetTopologyId('nonexistent_topo2');
END $$;

SELECT NULL FROM topology.DropTopology('rp');

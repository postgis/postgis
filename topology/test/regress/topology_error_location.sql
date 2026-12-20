-- Ensure prior runs do not leak topologies or noisy notices
SET client_min_messages TO NOTICE;
DO $$
BEGIN
  PERFORM topology.DropTopology('err_loc');
EXCEPTION WHEN OTHERS THEN
  -- Topology may not exist yet; ignore.
END;
$$ LANGUAGE plpgsql;

SELECT 'created', topology.CreateTopology('err_loc', 0, 0) > 0;

SELECT 'n1', topology.ST_AddIsoNode('err_loc', NULL::integer, ST_GeomFromText('POINT(0 0)', 0));
SELECT 'n2', topology.ST_AddIsoNode('err_loc', NULL::integer, ST_GeomFromText('POINT(10 0)', 0));
SELECT 'n3', topology.ST_AddIsoNode('err_loc', NULL::integer, ST_GeomFromText('POINT(5 -5)', 0));
SELECT 'n4', topology.ST_AddIsoNode('err_loc', NULL::integer, ST_GeomFromText('POINT(5 5)', 0));

DO $$
BEGIN
  PERFORM topology.ST_AddIsoNode('err_loc', NULL::integer, ST_GeomFromText('POINT(0 0)', 0));
EXCEPTION WHEN OTHERS THEN
  RAISE NOTICE 'duplicate node: %', regexp_replace(SQLERRM, E'^.*: ', '');
END;
$$ LANGUAGE plpgsql;

SELECT 'base_edge', topology.ST_AddEdgeModFace('err_loc', 1, 2, ST_GeomFromText('LINESTRING(0 0, 10 0)', 0));

DO $$
BEGIN
  PERFORM topology.ST_AddEdgeModFace('err_loc', 3, 4, ST_GeomFromText('LINESTRING(5 -5, 5 5)', 0));
EXCEPTION WHEN OTHERS THEN
  RAISE NOTICE 'crossing edge: %', regexp_replace(SQLERRM, E'^.*: ', '');
END;
$$ LANGUAGE plpgsql;

-- A rounded point can coincide with a legal node. Check the actual pair
-- of segments, including the physical numbers when the error gives them.
CREATE FUNCTION pg_temp.check_contact(msg text, stored geometry, attempted geometry, kind text)
RETURNS void LANGUAGE plpgsql AS $$
DECLARE
  detail text[] := regexp_match(msg,
    '^SQL/MM Spatial exception - non-boundary intersection with edge 1 at or near (POINT[(][^)]*[)])( [(](crossing|touch|overlap) of edge segment ([0-9]+) and input segment ([0-9]+)(, rounded to shared endpoint)?[)])?$');
  p geometry := detail[1]::geometry;
BEGIN
  IF detail IS NULL OR coalesce(detail[3], kind) <> kind OR NOT EXISTS (
    SELECT FROM ST_DumpSegments(stored) a, ST_DumpSegments(attempted) b
    WHERE (detail[4] IS NULL OR (a.path[1] = detail[4]::int AND b.path[1] = detail[5]::int))
      AND ST_Distance(p, a.geom) <= 1e-12
      -- Project from the nearby end even for the 1e18 westbound line.
      AND least(ST_Distance(p, b.geom), ST_Distance(p, ST_Reverse(b.geom))) <= 1e-12
      AND ST_Intersects(a.geom, b.geom)
      -- Near the digon's endpoint the crossing rounds onto a vertex
      -- in world coordinates. Translate both segments before relating.
      AND left(ST_Relate(ST_Translate(a.geom, -ST_X(p), -ST_Y(p)),
                         ST_Translate(b.geom, -ST_X(p), -ST_Y(p))), 1) =
          CASE kind WHEN 'crossing' THEN '0' WHEN 'overlap' THEN '1' ELSE 'F' END
      AND (kind <> 'touch' OR NOT (
        ST_Intersects(ST_Intersection(a.geom, b.geom), ST_Collect(ST_StartPoint(stored), ST_EndPoint(stored)))
        AND ST_Intersects(ST_Intersection(a.geom, b.geom), ST_Collect(ST_StartPoint(attempted), ST_EndPoint(attempted)))))
  ) THEN
    RAISE EXCEPTION 'expected a forbidden % on the reported segments, got %', kind, msg;
  END IF;
END;
$$;

SELECT topology.CreateTopology('err_loc_digon', 0, 0) > 0;
SELECT topology.ST_AddIsoNode('err_loc_digon', NULL, 'POINT(100 0)'::geometry);
SELECT topology.ST_AddIsoNode('err_loc_digon', NULL,
  ST_GeomFromEWKB(decode('0101000000831D215B88333540107B41F4E66A5140','hex')));
DO $$
DECLARE
  msg text;
  edge_a geometry := ST_MakeLine(ARRAY[
    'POINT(100 0)'::geometry, 'POINT(20 75)'::geometry,
    ST_GeomFromEWKB(decode('01010000005163B45884333540352259FDE66A5140','hex')),
    ST_GeomFromEWKB(decode('01010000006043FEC3BA333540C0BFF081E66A5140','hex')),
    ST_GeomFromEWKB(decode('0101000000831D215B88333540107B41F4E66A5140','hex'))]);
  edge_b geometry := ST_MakeLine(ARRAY[
    'POINT(100 0)'::geometry, 'POINT(21.2012 69.669)'::geometry,
    ST_GeomFromEWKB(decode('0101000000685E205B88333540B7363CF4E66A5140','hex')),
    ST_GeomFromEWKB(decode('0101000000831D215B88333540107B41F4E66A5140','hex'))]);
BEGIN
  PERFORM topology.ST_AddEdgeModFace('err_loc_digon', 1, 2, edge_a);
  BEGIN
    PERFORM topology.ST_AddEdgeModFace('err_loc_digon', 1, 2, edge_b);
  EXCEPTION WHEN OTHERS THEN msg := regexp_replace(SQLERRM, '^_lwt_ReportEdgeCrossing: ', '');
  END;
  PERFORM pg_temp.check_contact(msg, edge_a, edge_b, 'crossing');
  -- The WKT point rounds to the shared endpoint. The segment numbers
  -- identify the actual crossing.
  IF msg IS DISTINCT FROM
    'SQL/MM Spatial exception - non-boundary intersection with edge 1 at or near '
    || 'POINT(21.2012993770454 69.6703463210545) '
    || '(crossing of edge segment 3 and input segment 3, rounded to shared endpoint)'
  THEN
    RAISE EXCEPTION 'digon diagnostic lacks its exact contact: %', msg;
  END IF;
END;
$$ LANGUAGE plpgsql;
SET client_min_messages TO WARNING;
SELECT count(*) = 0 AS digon_topology_valid FROM topology.ValidateTopology('err_loc_digon');
SELECT topology.DropTopology('err_loc_digon') IS NOT NULL;
RESET client_min_messages;

CREATE FUNCTION pg_temp.intersection_message(stored geometry, attempted geometry)
RETURNS text LANGUAGE plpgsql AS $$
DECLARE
  start_id bigint;
  end_id bigint;
  msg text;
BEGIN
  PERFORM topology.CreateTopology('err_loc_witness', 0, 0, ST_NDims(stored) = 3);
  start_id := topology.ST_AddIsoNode('err_loc_witness', NULL, ST_StartPoint(stored));
  end_id := CASE WHEN ST_IsClosed(stored) THEN start_id
            ELSE topology.ST_AddIsoNode('err_loc_witness', NULL, ST_EndPoint(stored)) END;
  PERFORM topology.ST_AddEdgeModFace('err_loc_witness', start_id, end_id, stored);
  start_id := topology.GetNodeByPoint('err_loc_witness', ST_StartPoint(attempted), 0);
  end_id := topology.GetNodeByPoint('err_loc_witness', ST_EndPoint(attempted), 0);
  IF start_id = 0 THEN
    start_id := topology.ST_AddIsoNode('err_loc_witness', NULL, ST_StartPoint(attempted));
  END IF;
  IF end_id = 0 THEN
    end_id := topology.ST_AddIsoNode('err_loc_witness', NULL, ST_EndPoint(attempted));
  END IF;
  BEGIN
    PERFORM topology.ST_AddEdgeModFace('err_loc_witness', start_id, end_id, attempted);
  EXCEPTION WHEN OTHERS THEN
    msg := regexp_replace(SQLERRM, '^_lwt_ReportEdgeCrossing: ', '');
  END;
  IF EXISTS (SELECT FROM topology.ValidateTopology('err_loc_witness'))
     OR (SELECT ST_Equals(ST_UnaryUnion(ST_Collect(geom)), stored)
                AND ST_NDims(ST_UnaryUnion(ST_Collect(geom))) = ST_NDims(stored)
         FROM err_loc_witness.edge_data) IS NOT TRUE THEN
    RAISE EXCEPTION 'rejected edit changed the topology or its linework';
  END IF;
  PERFORM topology.DropTopology('err_loc_witness');
  RETURN coalesce(msg, 'edit accepted');
END;
$$;

-- Check point formatting and the segment detail for contacts whose
-- rounded coordinates alone cannot distinguish them from a shared node.
SET client_min_messages TO WARNING;
WITH cases(label, stored, attempted, witness) AS (VALUES
  -- NULL accepts any proper crossing, excluding the shared end node.
  ('ring', 'LINESTRING(0 0,10 0,10 10,-10 10,-10 0,0 0)', 'LINESTRING(0 0,-20 5,20 5)', NULL),
  ('ring Z', 'LINESTRING Z(0 0 0,10 0 0,10 10 0,-10 10 0,-10 0 0,0 0 0)',
   'LINESTRING Z(0 0 0,-20 5 10,20 5 10)', NULL),
  ('two crossings guard', 'LINESTRING(2 -1,2 1,8 1,8 -1)', 'LINESTRING(0 0,10 0)', NULL),
  ('shared overlap', 'LINESTRING(0 0,10 0)', 'LINESTRING(0 0,5 0,5 5)',
   'POINT(2.5 0) (overlap of edge segment 1 and input segment 1)'),
  ('leading duplicates', 'LINESTRING(0 0,0 0,4 0)', 'LINESTRING(0 0,0 0,2 0,2 1)',
   'POINT(1 0) (overlap of edge segment 2 and input segment 2)'),
  ('one ULP', 'LINESTRING(1 0,2 0)', 'LINESTRING(1 0,1.0000000000000002 0,2 1)',
   'POINT(1 0) (overlap of edge segment 1 and input segment 1)'),
  ('identical', 'LINESTRING(0 0,4 4)', 'LINESTRING(0 0,4 4)',
   'POINT(2 2) (overlap of edge segment 1 and input segment 1)'),
  -- Repeated vertices must not hide the incident segment on either traversal.
  ('repeated vertex equal x',
   'LINESTRING(1 0,2 -1,1.0000000000000004 0,1.0000000000000004 0,1.0000000000000004 0,2 1)',
   'LINESTRING(1 0,2 0)',
   'POINT(1 0) (touch of edge segment %s and input segment 1, rounded to shared endpoint)'),
  ('repeated vertex unequal x',
   'LINESTRING(1 0,1.5 -1,1.0000000000000004 0,1.0000000000000004 0,1.0000000000000004 0,2 1)',
   'LINESTRING(1 0,2 0)',
   'POINT(1 0) (touch of edge segment %s and input segment 1, rounded to shared endpoint)'),
  ('reversed', 'LINESTRING(0 0,4 4)', 'LINESTRING(4 4,0 0)',
   'POINT(2 2) (overlap of edge segment 1 and input segment 1)'),
  ('closed', 'LINESTRING(0 0,0 4,4 4,4 0,0 0)', 'LINESTRING(0 0,0 2,-1 2)',
   'POINT(0 1) (overlap of edge segment 1 and input segment 1)'),
  ('rounded crossing',
   'LINESTRING(1 0,1 -1,1.0000000000000002 2,1.0000000000000002 0)',
   'LINESTRING(1 0,1 1,1.0000000000000002 -2,1.0000000000000002 0)',
   'POINT(1 0) (crossing of edge segment 2 and input segment 2, rounded to shared endpoint)'),
  -- The crossing is exactly two ULPs from the shared endpoint at (1 0).
  ('rounded crossing two ULPs', 'LINESTRING(2 0,1 0)',
   'LINESTRING(1 0,1.0000000000000004 1,1.0000000000000004 -1)',
   'POINT(1 0) (crossing of edge segment 1 and input segment 2, rounded to shared endpoint)'),
  -- Guards: either crossing qualifies in either direction.
  ('eastbound guard',
   'LINESTRING(0 0,2 -1,2 1,8 1,8 -1,10 0)',
   'LINESTRING(0 0,10 0)', NULL),
  ('westbound guard',
   'LINESTRING(10 0,8 -1,8 1,2 1,2 -1,0 0)',
   'LINESTRING(10 0,0 0)', NULL),
  ('rounded crossing single shared node',
   'LINESTRING(1 0,1 -1,1.0000000000000002 2,2 2)',
   'LINESTRING(1 0,1 1,1.0000000000000002 -2,2 -2)',
   'POINT(1 0) (crossing of edge segment 2 and input segment 2, rounded to shared endpoint)'),
  ('rounded touch', 'LINESTRING(1 0,2 0)',
   'LINESTRING(1 0,1 1,1.0000000000000004 0,1.5 1,1.5 -1,1.8 -1,1.8 1)',
   'POINT(1 0) (touch of edge segment 1 and input segment 2, rounded to shared endpoint)'),
  -- Two adjacent stored segments touch at the same vertex.
  ('rounded touch at stored vertex', 'LINESTRING(1 0,1 -1,1.0000000000000004 0,2 -1)',
   'LINESTRING(1 0,2 0)',
   'POINT(1 0) (touch of edge segment %s and input segment 1, rounded to shared endpoint)'),
  -- Both incident segments touch. The incoming one is encountered first.
  ('rounded touch from above', 'LINESTRING(1 0,1 1,1.0000000000000004 0,1 -1)',
   'LINESTRING(1 0,2 0)',
   'POINT(1 0) (touch of edge segment %s and input segment 1, rounded to shared endpoint)'),
  ('touch and overlap', 'LINESTRING(0 0,2 1,2 0,4 0)', 'LINESTRING(0 0,4 0)',
   'POINT(3 0) (overlap of edge segment 3 and input segment 1)'),
  -- A repeated vertex must not hide the outgoing overlap on either line.
  ('overlap after edge duplicate', 'LINESTRING(0 0,2 1,2 0,2 0,4 0)', 'LINESTRING(0 0,4 0)',
   'POINT(3 0) (overlap of edge segment 4 and input segment 1)'),
  ('overlap after input duplicate', 'LINESTRING(0 0,4 0)', 'LINESTRING(0 0,2 1,2 0,2 0,4 0)',
   'POINT(3 0) (overlap of edge segment 1 and input segment 4)'),
  -- The end of one input segment is the start of the next.
  ('overlap at input vertex', 'LINESTRING(0 0,2 1,2 0,4 0)', 'LINESTRING(0 0,2 0,4 0)',
   'POINT(3 0) (overlap of edge segment 3 and input segment 2)'),
  ('signed zero', 'LINESTRING(2 0,1 -0)',
   'LINESTRING(1 0,1.0000000000000004 1,1.0000000000000004 -1)',
   'POINT(1 0) (crossing of edge segment 1 and input segment 2, rounded to shared endpoint)'),
  ('signed zero midpoint', 'LINESTRING(-0 0,-0 4)', 'LINESTRING(0 0,0 4)',
   'POINT(0 2) (overlap of edge segment 1 and input segment 1)'),
  ('touch', 'LINESTRING(0 0,4 0)', 'LINESTRING(4 0,2 1,2 0,0 1)', 'POINT(2 0)')
), messages AS (
  -- At a touched vertex the incoming segment is 2 in these fixtures
  -- and 1 on reversal, even beside a run of repeated vertices.
  SELECT label, format(witness, CASE WHEN rev THEN 1 ELSE 2 END) AS witness,
         g AS edge, attempted::geometry AS input, rev,
         pg_temp.intersection_message(g, attempted::geometry) AS msg
  FROM cases, (VALUES (false), (true)) dirs(rev),
       LATERAL (SELECT CASE WHEN rev THEN ST_Reverse(stored::geometry) ELSE stored::geometry END) stored_line(g)
), checked AS (
  SELECT *, pg_temp.check_contact(msg, edge, input, CASE
      WHEN witness LIKE '%(overlap%' THEN 'overlap'
      WHEN witness LIKE '%(touch%' OR label = 'touch' THEN 'touch' ELSE 'crossing' END),
    substring(msg FROM 'edge segment ([0-9]+)')::int AS seg
  FROM messages
)
SELECT label, CASE WHEN bool_and(witness IS NULL OR
    CASE
      -- For crossings and overlaps, map the physical segment back.
      WHEN rev AND seg IS NOT NULL AND witness NOT LIKE '%(touch%'
      THEN replace(msg, 'edge segment ' || seg || ' ', 'edge segment ' || (ST_NPoints(edge) - seg) || ' ')
      ELSE msg END =
    'SQL/MM Spatial exception - non-boundary intersection with edge 1 at or near ' || witness)
  THEN 'ok' ELSE string_agg(msg, ' vs ' ORDER BY rev) END
FROM checked GROUP BY label ORDER BY label COLLATE "C";

-- Guards: force a heap scan. Master rejects edge 1 even when edge 2 is
-- nearer. Both crossings with edge 1 are valid diagnostic locations.
DO $$
DECLARE
  attempt record;
  msg text;
BEGIN
  SET LOCAL enable_indexscan = off;
  SET LOCAL enable_bitmapscan = off;
  PERFORM topology.CreateTopology('err_loc_multiple');
  PERFORM topology.ST_AddIsoNode('err_loc_multiple', NULL, point::geometry)
  FROM unnest(ARRAY['POINT(6 -2)', 'POINT(8 -2)', 'POINT(2 -20)', 'POINT(2 20)',
                    'POINT(0 0)', 'POINT(10 0)', 'POINT(1e18 1)', 'POINT(0 1)']) AS points(point);
  -- One of the crossings at y=1 is a vertex touch.
  PERFORM topology.ST_AddEdgeModFace('err_loc_multiple', 1, 2,
    ST_MakeLine(ST_Segmentize('LINESTRING(6 -2,6 2)'::geometry, 0.0422),
                'LINESTRING(6.5 2,7 2,7.5 2,8 2,8 1,8 -2)'::geometry));
  PERFORM topology.ST_AddEdgeModFace('err_loc_multiple', 3, 4, 'LINESTRING(2 -20,2 20)'::geometry);
  FOR attempt IN
    SELECT * FROM (VALUES
      (5, 6, 'LINESTRING(0 0,10 0)'),
      (6, 5, 'LINESTRING(10 0,0 0)'),
      (7, 8, 'LINESTRING(1e18 1,0 1)')
    ) AS v(start_id, end_id, line)
  LOOP
    msg := NULL;
    BEGIN
      PERFORM topology.ST_AddEdgeModFace('err_loc_multiple', attempt.start_id, attempt.end_id,
                                         attempt.line::geometry);
    EXCEPTION WHEN OTHERS THEN msg := regexp_replace(SQLERRM, '^_lwt_ReportEdgeCrossing: ', '');
    END;
    PERFORM pg_temp.check_contact(msg, (SELECT geom FROM err_loc_multiple.edge_data WHERE edge_id = 1),
      attempt.line::geometry, CASE WHEN msg LIKE '%POINT(8 1)' THEN 'touch' ELSE 'crossing' END);
  END LOOP;
  PERFORM topology.DropTopology('err_loc_multiple');
END;
$$;
SELECT 'reported edge guard', 'ok';
RESET client_min_messages;

SET client_min_messages TO WARNING;
SELECT 'dropped', topology.DropTopology('err_loc') IS NOT NULL;
RESET client_min_messages;

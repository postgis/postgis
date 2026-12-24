-- A candidate must preserve the embedding and the returned linework.
BEGIN;
SET LOCAL client_min_messages TO warning;
CREATE FUNCTION pg_temp.check_crossing(label text, graph geometry, input geometry,
                                      tol float8, max_gap float8, set_face boolean DEFAULT true)
RETURNS TABLE(test text, rev boolean, valid boolean, covered boolean,
              parts int, nodes int, four_way int, faces int)
LANGUAGE plpgsql AS $$
DECLARE
  g geometry;
  ids bigint[];
  seed_id bigint;
  seed geometry;
BEGIN
  test := label;
  FOREACH rev IN ARRAY ARRAY[false,true] LOOP
    PERFORM topology.CreateTopology('crossing_plan', 0, 1e-6);
    FOR g IN SELECT geom FROM ST_Dump(graph) ORDER BY path LOOP
      IF GeometryType(g) = 'POINT' THEN
        seed := g;
        seed_id := topology.AddNode('crossing_plan', g, false, set_face);
      ELSE
        PERFORM topology.ST_AddEdgeModFace('crossing_plan',
          topology.TopoGeo_AddPoint('crossing_plan', ST_StartPoint(g), 0),
          topology.TopoGeo_AddPoint('crossing_plan', ST_EndPoint(g), 0), g);
      END IF;
    END LOOP;
    SELECT array_agg(DISTINCT abs(e)) INTO ids FROM topology.TopoGeo_AddLineString(
      'crossing_plan', CASE WHEN rev THEN ST_Reverse(input) ELSE input END, tol) e;
    SELECT count(*), count(*) = cardinality(ids) AND
      CASE WHEN max_gap = 0 THEN ST_Equals(input, ST_Collect(geom))
           ELSE ST_HausdorffDistance(input, ST_Collect(geom), 0.1) <= max_gap END
      INTO parts, covered FROM crossing_plan.edge_data WHERE edge_id = ANY(ids);
    IF GeometryType(graph) = 'LINESTRING' THEN
      covered := covered AND EXISTS (
        SELECT FROM crossing_plan.edge_data WHERE ST_OrderingEquals(geom, graph));
    END IF;
    SELECT count(*) INTO nodes FROM crossing_plan.node;
    SELECT count(*) INTO four_way FROM crossing_plan.node n WHERE
      4 = (SELECT count(*) FROM crossing_plan.edge_data e
           WHERE n.node_id IN (e.start_node, e.end_node));
    SELECT count(*) INTO faces FROM crossing_plan.face WHERE face_id > 0;
    valid := NOT EXISTS (SELECT FROM topology.ValidateTopology('crossing_plan'));
    IF seed_id IS NOT NULL THEN
      valid := valid AND EXISTS (
        SELECT FROM crossing_plan.node WHERE node_id = seed_id AND ST_Equals(geom, seed));
    END IF;
    PERFORM topology.DropTopology('crossing_plan');
    RETURN NEXT;
  END LOOP;
END $$;

-- The rounded projection of the crossing on the short edge crosses its neighbour.
SELECT test, rev, valid, covered FROM pg_temp.check_crossing('short edge',
  'MULTILINESTRING(
    (5.761162669061676 58.822110785263014,5.761199295853833 58.82206515740458),
    (5.7613417969108704 58.82194608991387,5.7613417969133245 58.821946089912814),
    (5.7613417969133245 58.821946089912814,5.761341796914786 58.82194608991219),
    (5.7613417969108704 58.82194608991387,5.761341796914786 58.82194608991219))',
  'LINESTRING(
    5.760948821890793 58.82256064704625,5.761162774500265 58.822110612168586,
    5.761199440449252 58.822064977274714,5.7613335935108205 58.82194962005671,
    5.761342079130994 58.82194596846699,5.7613452190964844 58.82194389029227,
    5.761341764937749 58.82194601560346,5.761333279627658 58.82194966636103,
    5.761207099873964 58.8220572259337,5.7611991272331675 58.82206502322417,
    5.761162461740183 58.822110658975376)', -1, 1e-6);

-- Moving three nearby edges to the first projection sweeps past a node.
SELECT test, rev, valid, covered FROM pg_temp.check_crossing('node motion',
  'GEOMETRYCOLLECTION(
    MULTILINESTRING(
    (5.761361726113223 58.8219062873788,5.761361724404333 58.8219062778214),
    (5.761367894346846 58.82190518399424,5.761367890414656 58.82190516535672),
    (5.761367580736604 58.821905230693346,5.761367582365963 58.821905239801936),
    (5.761361724405735 58.82190627782114,5.761367580736604 58.821905230693346),
    (5.761361724404964 58.821906277821284,5.761367580736604 58.821905230693346)),
    POINT(5.76136172440455 58.821906277821356))',
  'LINESTRING(
    5.7613565672134746 58.82190957312015,5.761361726113223 58.8219062873788,
    5.761367894346846 58.82190518399424,5.7613614133956075 58.8219063334306)', -1, 1e-6);

-- The road must cross the two near-parallels separately, clear of the stub.
SELECT * FROM pg_temp.check_crossing('tilted',
  'MULTILINESTRING((499998 7200000,500002 7200000.000000001),
                   (500005 7200000.000000015,500005 7199995),
                   (499990 7200000.00000002,500010 7200000.00000002))',
  'LINESTRING(499999 7199998,500002 7200003)', 0, 2e-9);

-- #5786. Both sides of a thin face round to (0.25 1).
SELECT * FROM pg_temp.check_crossing('thin face',
  'MULTILINESTRING((0 1,2 1),(0 1,1 1.0000000000000002,2 1))',
  'LINESTRING(0.25 0,0.25 2)', 0, 0);

-- An isolated node at one of the cuts can have NULL containing_face.
SELECT * FROM pg_temp.check_crossing('occupied cut',
  'GEOMETRYCOLLECTION(MULTILINESTRING((0 1,2 1),(0 1,1 1.0000000000000002,2 1)),
    POINT(0.25 1.0000000000000002))', 'LINESTRING(0.25 0,0.25 2)', 0, 0, false);

-- A fixed touch can also have incident edges.
SELECT * FROM pg_temp.check_crossing('incident cut',
  'MULTILINESTRING((0 1,2 1),(0 1,1 1.0000000000000002,2 1),(0.25 1.0000000000000002,1 2))',
  'LINESTRING(0.25 0,0.25 2)', 0, 0);

-- Three exact parameters round to (1 0). Keep all four intervals.
SELECT * FROM pg_temp.check_crossing('spokes',
  'MULTILINESTRING((0.9999999999999999 -1,1 0.5),(1 -1,1 0.5),(1.0000000000000002 -1,1 0.5))',
  'LINESTRING(0 0,2 0)', 0, 0);

-- At explicit zero an input endpoint a few ulps from an existing node
-- must remain distinct, even when the other endpoint is shared.
WITH pairs(label, a, b, expected) AS (VALUES
  ('disjoint', 'LINESTRING(10 60,10.001 60)'::geometry,
     'LINESTRING(10 60.0000000000001,10 60.001)'::geometry, 4),
  ('oblique', 'LINESTRING(10 60,10.001 60.00042)'::geometry,
     'LINESTRING(10.000000000000176 60.000000000000185,9.999 60.001)'::geometry, 4),
  ('shared start', 'LINESTRING(10 60,10.00004 60.00001)'::geometry,
     'LINESTRING(10 60,10.00001 60.0000025,10.0000199 60.000005,10.00003999999999 60.00001)'::geometry, 3)
)
SELECT test, count(*), bool_and(valid AND covered AND parts = 1 AND nodes = expected)
FROM pairs, LATERAL (VALUES (a,b), (b,a), (ST_Reverse(a),b), (ST_Reverse(b),a)) AS p(stored, incoming),
     LATERAL pg_temp.check_crossing(label, stored, incoming, 0, 0)
GROUP BY test ORDER BY test;

-- The rounded contact of the rotated polygon is exact on the stored edge.
-- It must not drag the adjacent polygon or leave a non-simple ring.
SELECT NULL FROM topology.CreateTopology('grid', 0, 0);
SELECT NULL FROM topology.TopoGeo_AddPolygon('grid',
  'POLYGON((500000 7199980,500000 7200000,500020 7200000,500020 7199980,500000 7199980))', 0);
SELECT NULL FROM topology.TopoGeo_AddPolygon('grid',
  'POLYGON((499993.12506663497 7199999.969456836,499993.0857968514 7200008.969371162,
    500008.0856540622 7200009.034820802,500008.12492384575 7200000.034906475,
    499993.12506663497 7199999.969456836))', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('grid',
  'LINESTRING(499983.1251618278 7199999.925823739,500017.1248381722 7200000.074176259)', 0);
CREATE TEMP TABLE input_grid AS SELECT
  'POLYGON((500000.15117985633 7199994.000057114,500000.125 7199999.999999999,
    500011.1248952879 7200000.047996402,500011.15107514424 7199994.048053518,
    500000.15117985633 7199994.000057114))'::geometry AS geom;
CREATE TEMP TABLE grid_faces AS
  SELECT id FROM input_grid, topology.TopoGeo_AddPolygon('grid', geom, 0) id;
WITH result AS (
  SELECT count(*) AS parts, ST_Union(topology.ST_GetFaceGeometry('grid', id)) AS shape
  FROM grid_faces
)
SELECT 'grid', parts, ST_IsValid(shape), ST_Area(ST_SymDifference(shape, geom)) < 1e-8,
       (SELECT count(*) FROM topology.ValidateTopology('grid'))
FROM result, input_grid;

-- Caller-supplied points must still fail a motion sweep.
SELECT NULL FROM topology.CreateTopology('guard', 0, 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('guard', 'LINESTRING(-2 0,2 0)', 0);
SELECT NULL FROM topology.TopoGeo_AddPoint('guard', 'POINT(5 0.75)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('guard', 'LINESTRING(-10 1,10 1)', 0);
SAVEPOINT clean;
SELECT topology.TopoGeo_AddPoint('guard', 'POINT(0 0)', 1.1);
ROLLBACK TO clean;
SELECT 'guard', (SELECT count(*) FROM guard.node), (SELECT count(*) FROM guard.edge_data),
       (SELECT count(*) FROM topology.ValidateTopology('guard'));
ROLLBACK;

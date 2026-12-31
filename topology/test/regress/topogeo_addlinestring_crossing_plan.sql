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

-- Reduced SRID 4258 crossing fixtures (precision 1e-6).
CREATE FUNCTION pg_temp.check_fixture(label text, nodes_in geometry[], edges_in geometry[],
                                      input geometry, tol float8, max_gap float8,
                                      min_parts int DEFAULT 1, min_nodes int DEFAULT 0)
RETURNS TABLE(test text, rev boolean, valid boolean, covered boolean, distinct_order boolean)
LANGUAGE plpgsql AS $$
DECLARE
  g geometry;
  ids bigint[];
  parts int;
  nnodes int;
  ndistinct int;
BEGIN
  test := label;
  FOREACH rev IN ARRAY ARRAY[false,true] LOOP
    PERFORM topology.CreateTopology('crossing_plan', 4258, 1e-6);
    FOREACH g IN ARRAY nodes_in LOOP
      PERFORM topology.ST_AddIsoNode('crossing_plan', 0, g);
    END LOOP;
    FOREACH g IN ARRAY edges_in LOOP
      PERFORM topology.ST_AddEdgeModFace('crossing_plan',
        topology.GetNodeByPoint('crossing_plan', ST_StartPoint(g), 0),
        topology.GetNodeByPoint('crossing_plan', ST_EndPoint(g), 0), g);
    END LOOP;
    SELECT array_agg(DISTINCT abs(e)) INTO ids FROM topology.TopoGeo_AddLineString(
      'crossing_plan', CASE WHEN rev THEN ST_Reverse(input) ELSE input END, tol) e;
    SELECT count(*), count(*) = cardinality(ids) AND
      CASE WHEN max_gap = 0 THEN ST_Equals(input, ST_Collect(geom))
           ELSE ST_HausdorffDistance(input, ST_Collect(geom), 0.1) <= max_gap END
      AND bool_and(ST_Length(geom) > 0)
      INTO parts, covered FROM crossing_plan.edge_data WHERE edge_id = ANY(ids);
    SELECT count(*), count(DISTINCT geom) INTO nnodes, ndistinct FROM crossing_plan.node;
    distinct_order := parts >= min_parts AND (min_nodes = 0 OR (nnodes >= min_nodes AND ndistinct = nnodes));
    valid := NOT EXISTS (SELECT FROM topology.ValidateTopology('crossing_plan'));
    PERFORM topology.DropTopology('crossing_plan');
    RETURN NEXT;
  END LOOP;
END $$;

-- sep_cross: three distinct crossings around node 5322 must stay clear of edge 10882.
SELECT * FROM pg_temp.check_fixture('sep_cross',
  ARRAY[
    'SRID=4258;POINT(5.758211124580709 58.82602505799899)',
    'SRID=4258;POINT(5.758211461057041 58.82602504351429)',
    'SRID=4258;POINT(5.758225352347282 58.825941795883125)',
    'SRID=4258;POINT(5.758203412955634 58.826007427358974)',
    'SRID=4258;POINT(5.758209407273251 58.82603786631321)'
  ]::geometry[],
  ARRAY[
    'SRID=4258;LINESTRING(5.758211124580709 58.82602505799899,5.758211461057041 58.82602504351429)',
    'SRID=4258;LINESTRING(5.758225352347282 58.825941795883125,5.758211069677965 58.825966691914665,5.758208439651631 58.82597813054773,5.75821043795211 58.82600127701652,5.758211461057041 58.82602504351429)',
    'SRID=4258;LINESTRING(5.758211461057041 58.82602504351429,5.758203412955634 58.826007427358974)',
    'SRID=4258;LINESTRING(5.758209407273251 58.82603786631321,5.758211461057041 58.82602504351429)'
  ]::geometry[],
  'SRID=4258;LINESTRING(5.758211967961064 58.826036818780935,5.75821043795211 58.82600127701652)'::geometry,
  0, 1e-12, 4, 8);

-- past_edge: crossing on edge 15905 must not sweep past edge 15908.
SELECT * FROM pg_temp.check_fixture('past_edge',
  ARRAY[
    'SRID=4258;POINT(5.763299926657671 58.827082217509364)',
    'SRID=4258;POINT(5.763300931162386 58.82708228001474)',
    'SRID=4258;POINT(5.763302095079312 58.82708235243957)',
    'SRID=4258;POINT(5.763300370368792 58.82708224511932)',
    'SRID=4258;POINT(5.763301214488756 58.82708229764475)'
  ]::geometry[],
  ARRAY[
    'SRID=4258;LINESTRING(5.763299926657671 58.827082217509364,5.763302095079312 58.82708235243957)',
    'SRID=4258;LINESTRING(5.763300370368792 58.82708224511932,5.763300931162386 58.82708228001474)',
    'SRID=4258;LINESTRING(5.763300370368792 58.82708224511932,5.763301214488756 58.82708229764475)'
  ]::geometry[],
  'SRID=4258;LINESTRING(5.763286136203493 58.82708135939731,5.76333938055111 58.82708467253086)'::geometry,
  0, 1e-12, 2, 6);

-- past_node_neg1: crossing on edge 4491 must not sweep past node 2686 or merge with 4484.
SELECT * FROM pg_temp.check_fixture('past_node_neg1',
  ARRAY[
    'SRID=4258;POINT(5.757266192391226 58.823982561727725)',
    'SRID=4258;POINT(5.757266208824694 58.823982670915264)',
    'SRID=4258;POINT(5.75726622068137 58.8239827496936)',
    'SRID=4258;POINT(5.757266222236776 58.82398276002806)',
    'SRID=4258;POINT(5.75726622278174 58.82398276364892)'
  ]::geometry[],
  ARRAY[
    'SRID=4258;LINESTRING(5.757266192391226 58.823982561727725,5.757266208824694 58.823982670915264)',
    'SRID=4258;LINESTRING(5.757266222236776 58.82398276002806,5.75726622278174 58.82398276364892)',
    'SRID=4258;LINESTRING(5.75726622068137 58.8239827496936,5.75726622278174 58.82398276364892)'
  ]::geometry[],
  'SRID=4258;LINESTRING(5.757266191097906 58.82398267074911,5.757310223994013 58.82398377638176,5.757309982002576 58.823983081203544,5.757265327536305 58.82398255146796,5.757266941007925 58.82398753570015)'::geometry,
  -1, 1e-6, 2, 6);

-- past_node_zero: exact interior midpoint avoids sweeping edge 15493 past node 10158.
SELECT * FROM pg_temp.check_fixture('past_node_zero',
  ARRAY[
    'SRID=4258;POINT(5.758127535969209 58.8260871844159)',
    'SRID=4258;POINT(5.758101007324132 58.82609283434348)',
    'SRID=4258;POINT(5.758127535969208 58.8260871844159)'
  ]::geometry[],
  ARRAY[
    'SRID=4258;LINESTRING(5.758101007324132 58.82609283434348,5.758127535969209 58.8260871844159)',
    'SRID=4258;LINESTRING(5.758127535969209 58.8260871844159,5.758127535969208 58.8260871844159)'
  ]::geometry[],
  'SRID=4258;LINESTRING(5.758127535969156 58.82608718441591,5.758127535969208 58.8260871844159)'::geometry,
  0, 0, 2, 4);

-- report_cross: two crossings competing for one slot west of node 10148 step inward to -2/-1 ULP
-- (along the dy/dx ~ 165 edge, 1 X-ULP shifts Y by ~1.42e-13).
SELECT * FROM pg_temp.check_fixture('report_cross',
  ARRAY[
    'SRID=4258;POINT(5.757914080267482 58.82611205156156)',
    'SRID=4258;POINT(5.757914085175216 58.82611282691147)',
    'SRID=4258;POINT(5.757914080483824 58.826112051617784)',
    'SRID=4258;POINT(5.757914085175142 58.82611282691146)',
    'SRID=4258;POINT(5.757914085175216 58.82611282691146)'
  ]::geometry[],
  ARRAY[
    'SRID=4258;LINESTRING(5.757914080267482 58.82611205156156,5.757914085175216 58.82611282691147)',
    'SRID=4258;LINESTRING(5.757914085175216 58.82611282691147,5.757914080483824 58.826112051617784)'
  ]::geometry[],
  'SRID=4258;LINESTRING(5.757914085175142 58.82611282691146,5.757914085175216 58.82611282691146)'::geometry,
  0, 2e-13, 3, 7);

SELECT NULL FROM topology.CreateTopology('report_cross_order', 4258, 1e-6);
SELECT NULL FROM unnest(ARRAY[
  'SRID=4258;POINT(5.757914080267482 58.82611205156156)',
  'SRID=4258;POINT(5.757914085175216 58.82611282691147)',
  'SRID=4258;POINT(5.757914080483824 58.826112051617784)',
  'SRID=4258;POINT(5.757914085175142 58.82611282691146)',
  'SRID=4258;POINT(5.757914085175216 58.82611282691146)'
]::geometry[]) g WHERE topology.ST_AddIsoNode('report_cross_order', 0, g) IS NULL;
SELECT NULL FROM unnest(ARRAY[
  'SRID=4258;LINESTRING(5.757914080267482 58.82611205156156,5.757914085175216 58.82611282691147)',
  'SRID=4258;LINESTRING(5.757914085175216 58.82611282691147,5.757914080483824 58.826112051617784)'
]::geometry[]) g WHERE topology.ST_AddEdgeModFace('report_cross_order',
  topology.GetNodeByPoint('report_cross_order', ST_StartPoint(g), 0),
  topology.GetNodeByPoint('report_cross_order', ST_EndPoint(g), 0), g) IS NULL;
SELECT NULL FROM topology.TopoGeo_AddLineString('report_cross_order',
  'SRID=4258;LINESTRING(5.757914085175142 58.82611282691146,5.757914085175216 58.82611282691146)'::geometry, 0);
SELECT 'report_cross_order',
       (SELECT ST_X(geom) FROM report_cross_order.node WHERE node_id = 6) <
         (SELECT ST_X(geom) FROM report_cross_order.node WHERE node_id = 7),
       EXISTS (SELECT FROM report_cross_order.edge_data
               WHERE (start_node = 6 AND end_node = 7) OR (start_node = 7 AND end_node = 6)),
       (SELECT count(*) FROM topology.ValidateTopology('report_cross_order'));
SELECT NULL FROM topology.DropTopology('report_cross_order');

-- Bent candidate whose nearest segment to a contact does not intersect the input must only split segment 1.
SELECT NULL FROM topology.CreateTopology('bent_edge', 0, 0);
SELECT NULL FROM topology.ST_AddIsoNode('bent_edge', 0, 'POINT(0.5 -1)');
SELECT NULL FROM topology.ST_AddIsoNode('bent_edge', 0, 'POINT(-0.5 1)');
SELECT NULL FROM topology.ST_AddIsoNode('bent_edge', 0, 'POINT(0 7.105427357601002e-15)');
SELECT NULL FROM topology.ST_AddIsoNode('bent_edge', 0, 'POINT(0.5 -7.105427357601002e-15)');
SELECT NULL FROM topology.ST_AddEdgeModFace('bent_edge', 1, 2, 'LINESTRING(0.5 -1, -0.5 1)');
SELECT NULL FROM topology.ST_AddEdgeModFace('bent_edge', 3, 4,
  'LINESTRING(0 7.105427357601002e-15, 0.5 7.105427357601002e-15, 0.5 -7.105427357601002e-15)');
CREATE TEMP TABLE bent_ids AS
  SELECT array_agg(DISTINCT abs(e)) AS ids
  FROM topology.TopoGeo_AddLineString('bent_edge', 'LINESTRING(-10 0, 10 0)', 0) e;
SELECT 'bent_edge',
       (SELECT count(*) FROM topology.ValidateTopology('bent_edge')),
       (SELECT ST_Equals(ST_Collect(geom), 'LINESTRING(-10 0, 10 0)'::geometry)
        FROM bent_edge.edge_data, bent_ids WHERE edge_id = ANY(bent_ids.ids)),
       (SELECT count(*) FROM bent_edge.node WHERE ST_Equals(geom, 'POINT(0.5 0)'::geometry)),
       (SELECT count(*) FROM bent_edge.node);
DROP TABLE bent_ids;
SELECT NULL FROM topology.DropTopology('bent_edge');

-- nearest_only_sliver: two edges 5.45e-17 apart; projecting the start endpoint onto
-- edge 2 rounds 1 ULP down across edge 3. Alternate float64 target search must recover.
SELECT NULL FROM topology.CreateTopology('nearest_only_sliver', 4258, 1e-6);
SELECT NULL FROM topology.ST_AddIsoNode('nearest_only_sliver', 0,
  'SRID=4258;POINT(5.757037081187722 58.82221253068979)');
SELECT NULL FROM topology.ST_AddIsoNode('nearest_only_sliver', 0,
  'SRID=4258;POINT(5.757051557784506 58.82221298676916)');
SELECT NULL FROM topology.ST_AddIsoNode('nearest_only_sliver', 0,
  'SRID=4258;POINT(5.757037081185021 58.822212530689704)');
SELECT NULL FROM topology.ST_AddEdgeModFace('nearest_only_sliver', 3, 1,
  'SRID=4258;LINESTRING(5.757037081185021 58.822212530689704,5.757037081187722 58.82221253068979)');
SELECT NULL FROM topology.ST_AddEdgeModFace('nearest_only_sliver', 1, 2,
  'SRID=4258;LINESTRING(5.757037081187722 58.82221253068979,5.757051557784506 58.82221298676916)');
SELECT NULL FROM topology.ST_AddEdgeModFace('nearest_only_sliver', 3, 2,
  'SRID=4258;LINESTRING(5.757037081185021 58.822212530689704,5.757051557784506 58.82221298676916)');
SAVEPOINT sliver_before;
CREATE TEMP TABLE sliver_ids AS
  SELECT array_agg(DISTINCT abs(e)) AS ids
  FROM topology.TopoGeo_AddLineString('nearest_only_sliver',
    'SRID=4258;LINESTRING(5.7570469883790567 58.822212842811879,5.757047 58.822212842815)', 2e-13) e;
SELECT 'nearest_only_sliver.fwd',
       coalesce(cardinality(sliver_ids.ids) > 0, false),
       (SELECT count(e.edge_id) = cardinality(sliver_ids.ids)
               AND ST_HausdorffDistance(ST_Collect(e.geom),
                     'SRID=4258;LINESTRING(5.7570469883790567 58.822212842811879,5.757047 58.822212842815)'::geometry,
                     0.05) <= 2e-13
        FROM nearest_only_sliver.edge_data e WHERE e.edge_id = ANY(sliver_ids.ids)),
       (SELECT ST_HausdorffDistance(ST_Collect(e.geom),
          'SRID=4258;MULTILINESTRING((5.757037081185021 58.822212530689704,5.757037081187722 58.82221253068979),(5.757037081187722 58.82221253068979,5.757051557784506 58.82221298676916),(5.757037081185021 58.822212530689704,5.757051557784506 58.82221298676916))'::geometry,
          0.05) <= 2e-13
        FROM nearest_only_sliver.edge_data e WHERE NOT (e.edge_id = ANY(sliver_ids.ids)))
  FROM sliver_ids;
SELECT 'nearest_only_sliver.fwd_valid', count(*) FROM topology.ValidateTopology('nearest_only_sliver');
ROLLBACK TO sliver_before;
CREATE TEMP TABLE sliver_ids AS
  SELECT array_agg(DISTINCT abs(e)) AS ids
  FROM topology.TopoGeo_AddLineString('nearest_only_sliver',
    'SRID=4258;LINESTRING(5.757047 58.822212842815,5.7570469883790567 58.822212842811879)', 2e-13) e;
SELECT 'nearest_only_sliver.rev',
       coalesce(cardinality(sliver_ids.ids) > 0, false),
       (SELECT count(e.edge_id) = cardinality(sliver_ids.ids)
               AND ST_HausdorffDistance(ST_Collect(e.geom),
                     'SRID=4258;LINESTRING(5.757047 58.822212842815,5.7570469883790567 58.822212842811879)'::geometry,
                     0.05) <= 2e-13
        FROM nearest_only_sliver.edge_data e WHERE e.edge_id = ANY(sliver_ids.ids)),
       (SELECT ST_HausdorffDistance(ST_Collect(e.geom),
          'SRID=4258;MULTILINESTRING((5.757037081185021 58.822212530689704,5.757037081187722 58.82221253068979),(5.757037081187722 58.82221253068979,5.757051557784506 58.82221298676916),(5.757037081185021 58.822212530689704,5.757051557784506 58.82221298676916))'::geometry,
          0.05) <= 2e-13
        FROM nearest_only_sliver.edge_data e WHERE NOT (e.edge_id = ANY(sliver_ids.ids)))
  FROM sliver_ids;
SELECT 'nearest_only_sliver.rev_valid', count(*) FROM topology.ValidateTopology('nearest_only_sliver');
ROLLBACK TO sliver_before;
CREATE TEMP TABLE sliver_ids AS
  SELECT array_agg(DISTINCT abs(e)) AS ids
  FROM topology.TopoGeo_AddLineString('nearest_only_sliver',
    'SRID=4258;LINESTRING(5.757039257985612 58.822212808720316,5.757039557985612 58.822212608720314,5.757046988379057 58.82221284281188)', 2e-13) e;
SELECT 'nearest_only_sliver.bent',
       coalesce(cardinality(sliver_ids.ids) > 0, false),
       (SELECT count(e.edge_id) = cardinality(sliver_ids.ids)
               AND ST_HausdorffDistance(ST_Collect(e.geom),
                     'SRID=4258;LINESTRING(5.757039257985612 58.822212808720316,5.757039557985612 58.822212608720314,5.757046988379057 58.82221284281188)'::geometry,
                     0.05) <= 2e-13
        FROM nearest_only_sliver.edge_data e WHERE e.edge_id = ANY(sliver_ids.ids))
  FROM sliver_ids;
SELECT 'nearest_only_sliver.bent_valid', count(*) FROM topology.ValidateTopology('nearest_only_sliver');
DROP TABLE sliver_ids;
SELECT NULL FROM topology.DropTopology('nearest_only_sliver');

-- Stale crossing contact excluded from found (or failing motion check)
-- must fall back to endpoint targets at explicit zero tolerance.
CREATE FUNCTION pg_temp.check_stale(label text, edges_in geometry[], input geometry)
RETURNS TABLE(test text, rev boolean, valid boolean, covered boolean)
LANGUAGE plpgsql AS $$
DECLARE
  g geometry;
  ids bigint[];
BEGIN
  test := label;
  FOREACH rev IN ARRAY ARRAY[false,true] LOOP
    PERFORM topology.CreateTopology('stale_cross', 4258, 1e-6);
    FOREACH g IN ARRAY edges_in LOOP
      PERFORM topology.TopoGeo_AddLineString('stale_cross', g, 0);
    END LOOP;
    SELECT array_agg(DISTINCT abs(e)) INTO ids FROM topology.TopoGeo_AddLineString(
      'stale_cross', CASE WHEN rev THEN ST_Reverse(input) ELSE input END, 0) e;
    SELECT coalesce(count(e.edge_id) = cardinality(ids), false)
      AND ST_HausdorffDistance(ST_Collect(e.geom), input, 0.05) <= 2e-13
      INTO covered FROM stale_cross.edge_data e WHERE e.edge_id = ANY(ids);
    valid := NOT EXISTS (SELECT FROM topology.ValidateTopology('stale_cross'));
    PERFORM topology.DropTopology('stale_cross');
    RETURN NEXT;
  END LOOP;
END $$;

SELECT * FROM pg_temp.check_stale('stale_crossing_fallback', ARRAY[
  'SRID=4258;LINESTRING(5.761377599881481 58.82190313665749,5.761377594549675 58.82190313778221,5.76137755980263 58.82190314511193)',
  'SRID=4258;LINESTRING(5.76137754212217 58.82190314884154,5.761377542047968 58.821903148857196)',
  'SRID=4258;LINESTRING(5.761377541953657 58.82190314887709,5.761377541958346 58.8219031488761)',
  'SRID=4258;LINESTRING(5.761377542047968 58.821903148857196,5.761377599881481 58.82190313665749)',
  'SRID=4258;LINESTRING(5.761377542047968 58.821903148857196,5.761377541958346 58.8219031488761)',
  'SRID=4258;LINESTRING(5.761367894346846 58.82190518399424,5.761377542047968 58.821903148857196)'
]::geometry[],
  'SRID=4258;LINESTRING(5.7613617261132228 58.821906287378802,5.7613678943468463 58.82190518399424,5.7613775998814809 58.82190313665749,5.7613775943651611 58.821903136907508,5.7613774797014496 58.821903142185604)'::geometry);

SELECT * FROM pg_temp.check_stale('stale_crossing_motion', ARRAY[
  'SRID=4258;LINESTRING(5.76137754212217 58.82190314884154,5.761377542047968 58.821903148857196)',
  'SRID=4258;LINESTRING(5.761377541953657 58.82190314887709,5.761377541958346 58.8219031488761)',
  'SRID=4258;LINESTRING(5.761377542047968 58.821903148857196,5.761377599881481 58.82190313665749)',
  'SRID=4258;LINESTRING(5.761377542047968 58.821903148857196,5.761377541958346 58.8219031488761)',
  'SRID=4258;LINESTRING(5.761367894346846 58.82190518399424,5.761377542047968 58.821903148857196)'
]::geometry[],
  'SRID=4258;LINESTRING(5.7613617261132228 58.821906287378802,5.7613678943468463 58.82190518399424,5.7613775998814809 58.82190313665749,5.7613775943651611 58.821903136907508,5.7613774797014496 58.821903142185604)'::geometry);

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
SET client_min_messages TO WARNING;

-- Explicit-zero speculative snap, isolated-node snap, motion-invalid contact
-- split, sub-ULP pinch ordering, and post-Priority-3 resplit.
CREATE FUNCTION pg_temp.check_sliver_case(
  label text,
  tol float8,
  edges_in geometry[],
  input geometry,
  check_details boolean DEFAULT true
)
RETURNS TABLE(test text, mode text, rev boolean, valid boolean, covered boolean)
LANGUAGE plpgsql AS $$
DECLARE
  g geometry;
  ids bigint[];
  m text;
  modes text[];
BEGIN
  test := label;
  modes := CASE WHEN check_details THEN ARRAY['line', 'details'] ELSE ARRAY['line'] END;
  FOREACH m IN ARRAY modes LOOP
    mode := m;
    FOREACH rev IN ARRAY ARRAY[false, true] LOOP
      BEGIN
        PERFORM topology.CreateTopology('sliver_fix', 4258, 1e-6);
        FOREACH g IN ARRAY edges_in LOOP
          PERFORM topology.TopoGeo_AddLineString('sliver_fix', g, 0);
        END LOOP;
        IF m = 'line' THEN
          SELECT array_agg(DISTINCT abs(e)) INTO ids
          FROM topology.TopoGeo_AddLineString(
            'sliver_fix', CASE WHEN rev THEN ST_Reverse(input) ELSE input END, tol) e;
        ELSE
          SELECT array_agg(DISTINCT abs(d.edge)) INTO ids
          FROM topology.TopoGeo_AddLineStringDetails(
            'sliver_fix', CASE WHEN rev THEN ST_Reverse(input) ELSE input END, tol) d
          WHERE d.event = 'input';
        END IF;
        SELECT coalesce(count(e.edge_id) > 0, false)
          AND ST_HausdorffDistance(ST_Collect(e.geom), input, 0.05) <=
              CASE WHEN tol < 0 THEN 1e-6 ELSE 2e-13 END
          INTO covered FROM sliver_fix.edge_data e WHERE e.edge_id = ANY(ids);
        valid := NOT EXISTS (SELECT FROM topology.ValidateTopology('sliver_fix'));
        RAISE EXCEPTION 'rollback' USING ERRCODE = 'P0001';
      EXCEPTION WHEN SQLSTATE 'P0001' THEN
        NULL;
      END;
      RETURN NEXT;
    END LOOP;
  END LOOP;
END $$;

-- Bug A: explicit-zero speculative snap across a sub-ULP sliver.
SELECT * FROM pg_temp.check_sliver_case('bug_a_spec_zero', 0, ARRAY[
  'SRID=4258;LINESTRING(5.763127291892781 58.82705796850212,5.763127291893777 58.82705796850236)',
  'SRID=4258;LINESTRING(5.763127291892781 58.82705796850212,5.76312729189572 58.827057968502835)',
  'SRID=4258;LINESTRING(5.7631272918933245 58.827057968502245,5.763127291893777 58.82705796850236)'
]::geometry[],
  'SRID=4258;LINESTRING(5.763127291894455 58.827057968502515,5.763127291893537 58.827057968502295)'::geometry);

-- Bug B: snapping an edge to an isolated node (universe face and interior face).
SELECT * FROM pg_temp.check_sliver_case('bug_b_isolated_snap', 0, ARRAY[
  'SRID=4258;LINESTRING(5.763127291892781 58.82705796850212,5.763127291893777 58.82705796850236)',
  'SRID=4258;LINESTRING(5.763127291892781 58.82705796850212,5.76312729189572 58.827057968502835)',
  'SRID=4258;LINESTRING(5.763127291894812 58.8270579685026,5.763127291893537 58.827057968502295)'
]::geometry[],
  'SRID=4258;LINESTRING(5.763127291894208 58.82705796850246,5.763127291893777 58.82705796850236)'::geometry);

SELECT * FROM pg_temp.check_sliver_case('bug_b_isolated_face', 0, ARRAY[
  'SRID=4258;LINESTRING(5.763127 58.827057,5.763128 58.827057,5.763128 58.827058,5.763127 58.827058,5.763127 58.827057)',
  'SRID=4258;LINESTRING(5.763127291892781 58.82705796850212,5.763127291893777 58.82705796850236)',
  'SRID=4258;LINESTRING(5.763127291892781 58.82705796850212,5.76312729189572 58.827057968502835)',
  'SRID=4258;LINESTRING(5.763127291894812 58.8270579685026,5.763127291893537 58.827057968502295)'
]::geometry[],
  'SRID=4258;LINESTRING(5.763127291894208 58.82705796850246,5.763127291893777 58.82705796850236)'::geometry);

-- Bug C: motion-invalid contact split must fall back to resplit.
SELECT * FROM pg_temp.check_sliver_case('bug_c_contact_motion', -1, ARRAY[
  'SRID=4258;LINESTRING(5.76312729188588 58.82705796850044,5.763127291892781 58.82705796850212)',
  'SRID=4258;LINESTRING(5.7631272918887735 58.82705796850114,5.763127291888245 58.82705796850101)',
  'SRID=4258;LINESTRING(5.7631272918871055 58.82705796850073,5.763127291888474 58.827057968501066)',
  'SRID=4258;LINESTRING(5.763127291888245 58.82705796850101,5.763127291888474 58.827057968501066)',
  'SRID=4258;LINESTRING(5.76312729188588 58.82705796850044,5.763127291888474 58.827057968501066)',
  'SRID=4258;LINESTRING(5.763128492239259 58.827058260384185,5.763128491445452 58.82705826019128)'
]::geometry[],
  'SRID=4258;LINESTRING(5.763128491523256 58.827058259871116,5.763125836912913 58.827057614702014)'::geometry);

-- Bug D: sub-ULP pinch at shared node must resolve before splitting peer.
SELECT * FROM pg_temp.check_sliver_case('bug_d_subulp_pinch', 0, ARRAY[
  'SRID=4258;LINESTRING(5.7613614133956075 58.8219063334306,5.7613617244066395 58.82190627782099,5.761367580736604 58.821905230693346)',
  'SRID=4258;LINESTRING(5.761361325389975 58.82190584123652,5.7613674927309715 58.82190473849927)',
  'SRID=4258;LINESTRING(5.761361724580344 58.821906278805784,5.761361724228322 58.82190627683701)',
  'SRID=4258;LINESTRING(5.7613614133956075 58.8219063334306,5.761361724404297 58.8219062778212,5.761367580736604 58.821905230693346)',
  'SRID=4258;LINESTRING(5.7613565672134746 58.82190957312015,5.761361726113223 58.8219062873788,5.761361724404333 58.8219062778214,5.761367894346846 58.82190518399424)',
  'SRID=4258;LINESTRING(5.7613614133780064 58.82190633333216,5.761367580719003 58.82190523059491)',
  'SRID=4258;LINESTRING(5.761367580736604 58.82190523069835,5.7613614133956075 58.821906333425595)',
  'SRID=4258;LINESTRING(5.761361726113223 58.8219062873788,5.761361724404509 58.821906277822386)',
  'SRID=4258;LINESTRING(5.761361395794481 58.82190623499178,5.761367563135477 58.82190513225453)'
]::geometry[],
  'SRID=4258;LINESTRING(5.7613614133956075 58.8219063334306,5.761367580736604 58.821905230693346)'::geometry, false);

-- Bug E: Priority-3 resolution of proper-crossing contact must resplit.
SELECT * FROM pg_temp.check_sliver_case('bug_e_resplit_131', 0, ARRAY[
  'SRID=4258;LINESTRING(5.7613614133956075 58.8219063334306,5.7613617244043684 58.8219062778216,5.761367580736604 58.821905230693346)',
  'SRID=4258;LINESTRING(5.761367580736604 58.821905230693346,5.761361724404333 58.8219062778214)',
  'SRID=4258;LINESTRING(5.7613614133956075 58.821906333425595,5.761367580736604 58.82190523069835)'
]::geometry[],
  'SRID=4258;LINESTRING(5.76136172440664 58.821906277821,5.761367580736604 58.821905230693346)'::geometry, false);

SELECT * FROM pg_temp.check_sliver_case('bug_e_resplit_137', 0, ARRAY[
  'SRID=4258;LINESTRING(5.761367580736621 58.821905230693446,5.761361413395625 58.8219063334307)',
  'SRID=4258;LINESTRING(5.761367578976491 58.821905220849466,5.7613614116354945 58.82190632358672)',
  'SRID=4258;LINESTRING(5.7613614133956075 58.8219063334306,5.761367580736604 58.821905230693346,5.76137747970145 58.821903142185604,5.761377594365161 58.82190313690751,5.761377599881481 58.82190313665749,5.761367894346846 58.82190518399424,5.761361726113223 58.8219062873788)',
  'SRID=4258;LINESTRING(5.7613614133956075 58.8219063334306,5.761367580736604 58.821905230693346)',
  'SRID=4258;LINESTRING(5.7613614133956075 58.8219063334306,5.761361724404333 58.8219062778214)',
  'SRID=4258;LINESTRING(5.761367580736604 58.821905230693346,5.76136172440664 58.821906277821)'
]::geometry[],
  'SRID=4258;LINESTRING(5.761361724228322 58.82190627683701,5.761361724580344 58.821906278805784)'::geometry, false);

-- Bug F: snapped sliver self-noding must preserve vertices via GEOSNode +
-- GEOSLineMerge instead of OverlayNG UnaryUnion snap-rounding.
SELECT * FROM pg_temp.check_sliver_case('bug_f_snap_selfnode', -1, ARRAY[
  'SRID=4258;LINESTRING(5.761367894346846 58.82190518399424,5.761367890414656 58.82190516535672)',
  'SRID=4258;LINESTRING(5.761361726113223 58.8219062873788,5.761361724404333 58.8219062778214)',
  'SRID=4258;LINESTRING(5.761367580736604 58.821905230693346,5.761367582365963 58.821905239801936)',
  'SRID=4258;LINESTRING(5.761361724405908 58.82190627782112,5.761361724405433 58.8219062778212)',
  'SRID=4258;LINESTRING(5.76136172440455 58.82190627782136,5.761361724405433 58.8219062778212)',
  'SRID=4258;LINESTRING(5.76136172440455 58.821906277821356,5.761361724405467 58.82190627782119)',
  'SRID=4258;LINESTRING(5.761361724408999 58.82190627782056,5.761361724409328 58.8219062778205)',
  'SRID=4258;LINESTRING(5.7613617244052735 58.82190627782123,5.761361724405433 58.8219062778212)',
  'SRID=4258;LINESTRING(5.761361724405433 58.8219062778212,5.761361724404964 58.821906277821284)',
  'SRID=4258;LINESTRING(5.76136172440455 58.82190627782136,5.761361724405908 58.82190627782112)',
  'SRID=4258;LINESTRING(5.761367890414656 58.82190516535672,5.7613617244156625 58.821906277819366)',
  'SRID=4258;LINESTRING(5.761361724411874 58.82190627782004,5.761361724408999 58.82190627782056)'
]::geometry[],
  'SRID=4258;LINESTRING(5.7613565672134746 58.82190957312015,5.761361726113223 58.8219062873788,5.761367894346846 58.82190518399424,5.7613614133956075 58.8219063334306)'::geometry);

-- Stationary blocking edge near a co-snap subset and sub-ULP needle endpoint fallback.
BEGIN;
SET LOCAL client_min_messages = warning;
SELECT NULL FROM topology.CreateTopology('cp_subset_block', 0, 1e-6);
SELECT NULL FROM topology.TopoGeo_AddLineString('cp_subset_block', 'LINESTRING(-10 0, 10 0)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('cp_subset_block', 'LINESTRING(-10 1e-13, 10 1e-13)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('cp_subset_block', 'LINESTRING(-2e-6 8e-7, 0 8e-7, 2e-6 8e-7)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('cp_subset_block', 'LINESTRING(1.1e-6 4e-7, 5e-6 4e-7)', 0);
SAVEPOINT cpsb_before;
SELECT 'subset_block.fwd', count(*) > 0 FROM topology.TopoGeo_AddLineString('cp_subset_block', 'LINESTRING(0 -1e-5, 0 1e-5)', -1);
SELECT 'subset_block.fwd_valid', count(*) FROM topology.ValidateTopology('cp_subset_block');
ROLLBACK TO cpsb_before;
SELECT 'subset_block.rev', count(*) > 0 FROM topology.TopoGeo_AddLineString('cp_subset_block', 'LINESTRING(0 1e-5, 0 -1e-5)', -1);
SELECT 'subset_block.rev_valid', count(*) FROM topology.ValidateTopology('cp_subset_block');
ROLLBACK TO cpsb_before;
SELECT 'subset_block.details', count(*) > 0 FROM topology.TopoGeo_AddLineStringDetails('cp_subset_block', 'LINESTRING(0 -1e-5, 0 1e-5)', -1) WHERE event = 'input';
SELECT 'subset_block.details_valid', count(*) FROM topology.ValidateTopology('cp_subset_block');
ROLLBACK TO cpsb_before;
SELECT 'subset_block.point', topology.TopoGeo_AddPoint('cp_subset_block', 'POINT(0 0)', 1e-6) > 0;
SELECT 'subset_block.point_valid', count(*) FROM topology.ValidateTopology('cp_subset_block');
ROLLBACK;

BEGIN;
SET LOCAL client_min_messages = warning;
SELECT NULL FROM topology.CreateTopology('cp_subulp_needle', 0, 1e-6);
SELECT NULL FROM topology.TopoGeo_AddLineString('cp_subulp_needle', 'LINESTRING(12.75763 61.35999, 12.75764 61.36)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('cp_subulp_needle', 'LINESTRING(12.75763 61.359990000000007, 12.75764 61.360000000000007)', 0);
SAVEPOINT cpsn_before;
SELECT 'subulp_needle.fwd', count(*) > 0 FROM topology.TopoGeo_AddLineString('cp_subulp_needle', 'LINESTRING(12.757635 61.359995000000002, 12.757635 61.3601)', -1);
SELECT 'subulp_needle.fwd_valid', count(*) FROM topology.ValidateTopology('cp_subulp_needle');
ROLLBACK TO cpsn_before;
SELECT 'subulp_needle.rev', count(*) > 0 FROM topology.TopoGeo_AddLineString('cp_subulp_needle', 'LINESTRING(12.757635 61.3601, 12.757635 61.359995000000002)', -1);
SELECT 'subulp_needle.rev_valid', count(*) FROM topology.ValidateTopology('cp_subulp_needle');
ROLLBACK TO cpsn_before;
SELECT 'subulp_needle.details', count(*) > 0 FROM topology.TopoGeo_AddLineStringDetails('cp_subulp_needle', 'LINESTRING(12.757635 61.359995000000002, 12.757635 61.3601)', -1) WHERE event = 'input';
SELECT 'subulp_needle.details_valid', count(*) FROM topology.ValidateTopology('cp_subulp_needle');
ROLLBACK;

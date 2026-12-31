-- Regression for a snapped line that shares a node with a co-snapped edge.
SELECT topology.CreateTopology('cosnap_sweep', 4258, 0) IS NOT NULL;
   SELECT * FROM topology.TopoGeo_addLinestring('cosnap_sweep','0102000020A210000007000000333D0E581C7125403FE2457042D54D40DD85E3F01C7125400C95E74341D54D404BC868F81C7125409A3C62D740D54D40FE9830521C712540E658C64840D54D40BD8CDBE91A7125409C3A7CE33FD54D40D184313D18712540E51C568E3FD54D400F25641B13712540840548443FD54D40',0); ; -- log_add_to cosnap_sweep2025-06-27 14:23:24.574011+02 edge_id:139299
   SELECT * FROM topology.TopoGeo_addLinestring('cosnap_sweep','0102000020A2100000020000003A81E4F01C712540C4A8E54341D54D40333D0E581C7125403FE2457042D54D40',0); ; -- log_add_to cosnap_sweep2025-06-27 14:23:24.574011+02 edge_id:134023
SELECT count(*) AS errors_before FROM topology.ValidateTopology('cosnap_sweep');
   SELECT * FROM topology.TopoGeo_addLinestring('cosnap_sweep','0102000020A21000001C000000FA6732A80871254036FF1E253FD54D40703B276B067125400248771F3FD54D40F7E3819C04712540685F45293FD54D408826492203712540EEBF12383FD54D40CE135B5C027125403974924E3FD54D406F31BAA8017125408D3E49A13FD54D40C6C9752A047125401930FFF540D54D40562D08B9067125401B679D1A43D54D4044FE694D08712540C500DF7344D54D4068068E7408712540C77ABB1545D54D400F20CFB60A712540A46004A945D54D40DFA821010D7125401EAC6CEF45D54D4044C0730E107125407AFA061146D54D40F8C8DF1B1271254046A8D61646D54D40DD9710C01471254062DA900846D54D40CD14CAF5167125403BF372CD45D54D40AAE70DB118712540297C288245D54D4092F515B019712540FD1C63EB44D54D407F6C61441B7125407E18F9C443D54D409A5A0A581C7125407F7A447042D54D403F9CE9F01C712540C9A0E54341D54D4037C572F81C712540E37C60D740D54D4072F931521C712540DEC0C44840D54D40B83DDFE91A7125403A847BE33FD54D404DEC363D18712540B433548E3FD54D40E0E7601B137125404CB247443FD54D4096113AD30A71254053F3142A3FD54D40FA6732A80871254036FF1E253FD54D40',0); ; -- log_add_to cosnap_sweep2025-06-27 14:23:24.574011+02
SELECT count(*) AS errors_after FROM topology.ValidateTopology('cosnap_sweep');
WITH expected AS (
  SELECT ST_UnaryUnion(ST_Collect(g)) AS geom
  FROM (VALUES
    (ST_GeomFromEWKB(decode('0102000020A210000007000000333D0E581C7125403FE2457042D54D40DD85E3F01C7125400C95E74341D54D404BC868F81C7125409A3C62D740D54D40FE9830521C712540E658C64840D54D40BD8CDBE91A7125409C3A7CE33FD54D40D184313D18712540E51C568E3FD54D400F25641B13712540840548443FD54D40', 'hex'))),
    (ST_GeomFromEWKB(decode('0102000020A2100000020000003A81E4F01C712540C4A8E54341D54D40333D0E581C7125403FE2457042D54D40', 'hex'))),
    (ST_GeomFromEWKB(decode('0102000020A21000001C000000FA6732A80871254036FF1E253FD54D40703B276B067125400248771F3FD54D40F7E3819C04712540685F45293FD54D408826492203712540EEBF12383FD54D40CE135B5C027125403974924E3FD54D406F31BAA8017125408D3E49A13FD54D40C6C9752A047125401930FFF540D54D40562D08B9067125401B679D1A43D54D4044FE694D08712540C500DF7344D54D4068068E7408712540C77ABB1545D54D400F20CFB60A712540A46004A945D54D40DFA821010D7125401EAC6CEF45D54D4044C0730E107125407AFA061146D54D40F8C8DF1B1271254046A8D61646D54D40DD9710C01471254062DA900846D54D40CD14CAF5167125403BF372CD45D54D40AAE70DB118712540297C288245D54D4092F515B019712540FD1C63EB44D54D407F6C61441B7125407E18F9C443D54D409A5A0A581C7125407F7A447042D54D403F9CE9F01C712540C9A0E54341D54D4037C572F81C712540E37C60D740D54D4072F931521C712540DEC0C44840D54D40B83DDFE91A7125403A847BE33FD54D404DEC363D18712540B433548E3FD54D40E0E7601B137125404CB247443FD54D4096113AD30A71254053F3142A3FD54D40FA6732A80871254036FF1E253FD54D40', 'hex')))
  ) AS input(g)
), actual AS (
  SELECT ST_UnaryUnion(ST_Collect(geom)) AS geom
  FROM cosnap_sweep.edge_data
)
SELECT ST_HausdorffDistance(expected.geom, actual.geom) <=
       3.6 * power(10.0, -(15.0 - log10(GREATEST(
         abs(ST_XMin(Box2D(expected.geom))), abs(ST_XMax(Box2D(expected.geom))),
         abs(ST_YMin(Box2D(expected.geom))), abs(ST_YMax(Box2D(expected.geom)))
       )))) AS linework_preserved
FROM expected, actual;

SET client_min_messages TO warning;
SELECT topology.DropTopology('cosnap_sweep') IS NOT NULL;

-- A real crossing with a co-snapped edge is noded, not exempted as a sweep hit.
SELECT topology.CreateTopology('cosnap_cross', 0, 0) IS NOT NULL;
SELECT topology.TopoGeo_AddLineString('cosnap_cross',
       ST_GeomFromText('LINESTRING(0 0, 10 0)', 0), 0) IS NOT NULL;
SELECT topology.TopoGeo_AddLineString('cosnap_cross',
       ST_GeomFromText('LINESTRING(5 -5, 5 5)', 0)) IS NOT NULL;
SELECT count(*) AS crossing_errors
FROM topology.ValidateTopology('cosnap_cross');
WITH expected AS (
  SELECT ST_UnaryUnion(ST_Collect(g)) AS geom
  FROM (VALUES
    (ST_GeomFromText('LINESTRING(0 0, 10 0)', 0)),
    (ST_GeomFromText('LINESTRING(5 -5, 5 5)', 0))
  ) AS input(g)
), actual AS (
  SELECT ST_UnaryUnion(ST_Collect(geom)) AS geom
  FROM cosnap_cross.edge_data
)
SELECT ST_HausdorffDistance(expected.geom, actual.geom) = 0 AS crossing_linework_preserved
FROM expected, actual;
SET client_min_messages TO warning;
SELECT topology.DropTopology('cosnap_cross') IS NOT NULL;

-- Exercise a single AddPoint co-snap independently of line overlay.
CREATE FUNCTION pg_temp.cosnap_state()
RETURNS jsonb LANGUAGE plpgsql AS $$
BEGIN
  RETURN jsonb_build_array(
    (SELECT jsonb_agg(n ORDER BY node_id) FROM cosnap_case.node AS n),
    (SELECT jsonb_agg(e ORDER BY edge_id) FROM cosnap_case.edge_data AS e),
    (SELECT jsonb_agg(f ORDER BY face_id) FROM cosnap_case.face AS f),
    (SELECT jsonb_agg(r ORDER BY layer_id, topogeo_id, element_type, element_id)
     FROM cosnap_case.relation AS r));
END;
$$;

CREATE FUNCTION pg_temp.cosnap_case(
  name text, edges geometry[], tolerance float8, expected geometry,
  expected_degree integer DEFAULT 0, check_reuse boolean DEFAULT false,
  expected_feature geometry DEFAULT NULL)
RETURNS TABLE(test text, result text, valid boolean, linework boolean)
LANGUAGE plpgsql AS $$
DECLARE
  edge geometry;
  start_id bigint;
  end_id bigint;
  target_id bigint;
  last_edge_id bigint;
  primary_edge_id bigint;
  features_layer integer;
  before_snap jsonb;
  target constant geometry := 'POINT(0 0)';
BEGIN
  PERFORM topology.CreateTopology('cosnap_case');
  FOREACH edge IN ARRAY edges LOOP
    -- Use the editor so setup preserves the given edge direction.
    start_id := topology.TopoGeo_AddPoint('cosnap_case', ST_StartPoint(edge), 0);
    end_id := topology.TopoGeo_AddPoint('cosnap_case', ST_EndPoint(edge), 0);
    last_edge_id := topology.ST_AddEdgeModFace('cosnap_case', start_id, end_id, edge);
    primary_edge_id := COALESCE(primary_edge_id, last_edge_id);
  END LOOP;
  IF EXISTS (SELECT FROM topology.ValidateTopology('cosnap_case')) THEN
    RAISE EXCEPTION 'Invalid starting topology for %', name;
  END IF;
  CREATE TABLE cosnap_case.features ();
  features_layer := topology.AddTopoGeometryColumn(
    'cosnap_case', 'cosnap_case', 'features', 'tg', 'LINE');
  INSERT INTO cosnap_case.features VALUES (topology.CreateTopoGeom(
    'cosnap_case', 2, features_layer, ARRAY[[last_edge_id, 2]]::topology.TopoElementArray));
  IF check_reuse AND expected_feature IS NULL THEN
    -- The other feature already references the primary edge in the same path direction.
    IF NOT ST_Equals(ST_StartPoint(edge), ST_StartPoint(edges[1])) THEN
      primary_edge_id := -primary_edge_id;
    END IF;
    INSERT INTO cosnap_case.features VALUES (topology.CreateTopoGeom(
      'cosnap_case', 2, features_layer,
      ARRAY[[last_edge_id, 2], [primary_edge_id, 2]]::topology.TopoElementArray));
  END IF;
  before_snap := pg_temp.cosnap_state();
  test := name;

  BEGIN
    target_id := topology.TopoGeo_AddPoint('cosnap_case', target, tolerance);
    SELECT CASE WHEN ST_Equals(n.geom, target) AND
                (SELECT count(*) FROM cosnap_case.edge_data AS e
                 WHERE n.node_id IN (e.start_node, e.end_node)) = expected_degree
                THEN 'accepted' ELSE 'wrong node or degree' END
      INTO result FROM cosnap_case.node AS n WHERE n.node_id = target_id;
    result := COALESCE(result, 'missing node');
  EXCEPTION WHEN OTHERS THEN
    IF (name = 'stationary neighbour' AND SQLERRM ~ '^[[:alnum:]_]+: snapping edge [0-9]+ to new node moves it past edge ')
       OR (name IN ('participant crossing', 'participant partial overlap') AND
           (SQLERRM ~ '^[[:alnum:]_]+: snapping edge [0-9]+ to new node moves it past edge ' OR
            SQLERRM ~ '^[[:alnum:]_]+: snapping edges [0-9]+ and [0-9]+ to new node would create a non-boundary intersection$')) THEN
      result := CASE WHEN pg_temp.cosnap_state() = before_snap
                     THEN 'refused' ELSE 'changed on refusal' END;
    ELSE
      RAISE NOTICE '%: %', name, SQLERRM;
      result := 'error ' || SQLSTATE;
    END IF;
  END;

  valid := NOT EXISTS (SELECT FROM topology.ValidateTopology('cosnap_case'));
  SELECT ST_Equals(ST_UnaryUnion(ST_Collect(geom)), expected)
    INTO linework FROM cosnap_case.edge_data;
  IF check_reuse THEN
    -- Both stored features must retain exactly the two correctly oriented halves.
    linework := linework AND NOT EXISTS (
      SELECT FROM cosnap_case.features AS f
      WHERE ST_Equals(f.tg::geometry, COALESCE(expected_feature, expected)) IS NOT TRUE OR NOT (
        SELECT count(*) = 2 AND bool_and(g IS NOT NULL AND (
                 (ST_Equals(ST_StartPoint(g), ST_StartPoint(edge)) AND
                  ST_Equals(ST_EndPoint(g), target)) OR
                 (ST_Equals(ST_StartPoint(g), target) AND
                  ST_Equals(ST_EndPoint(g), ST_EndPoint(edge)))))
        FROM (SELECT CASE WHEN r.element_id > 0 THEN e.geom ELSE ST_Reverse(e.geom) END AS g
              FROM cosnap_case.relation AS r
              LEFT JOIN cosnap_case.edge_data AS e ON e.edge_id = abs(r.element_id)
              WHERE r.layer_id = (f.tg).layer_id AND r.topogeo_id = (f.tg).id) AS halves));
  END IF;
  PERFORM topology.DropTopology('cosnap_case');
  RETURN NEXT;
END;
$$;

-- The two bent edges would cross at (-2, 1.5) after snapping.
WITH inputs(edges) AS (VALUES (ARRAY[
  'LINESTRING(-4 0,4 0)', 'LINESTRING(-3 2,-1 1,-0.5 0.25,3 2)',
  'LINESTRING(-3 2.25,-0.75 1.125,3 3)']::geometry[]))
SELECT c.* FROM inputs, LATERAL pg_temp.cosnap_case(
  'participant crossing', edges, 1.4, ST_Collect(edges)) AS c;

-- The final first halves would share a segment without being equal.
WITH inputs(edges) AS (VALUES (ARRAY[
  'LINESTRING(-5 0,5 0)', 'LINESTRING(-4 1,-1 1,0 0.5,4 1)',
  'LINESTRING(-4 3,-2 2,0 1,4 3)']::geometry[]))
SELECT c.* FROM inputs, LATERAL pg_temp.cosnap_case(
  'participant partial overlap', edges, 1.1, ST_Collect(edges)) AS c;

-- The bent edge should be replaced by the primary edge's two split halves.
SELECT * FROM pg_temp.cosnap_case('equal halves forward',
  ARRAY['LINESTRING(-4 0,4 0)', 'LINESTRING(-4 0,0 1,4 0)']::geometry[],
  1.4, 'LINESTRING(-4 0,4 0)', 2, true);
SELECT * FROM pg_temp.cosnap_case('equal halves reverse',
  ARRAY['LINESTRING(-4 0,4 0)', 'LINESTRING(4 0,0 1,-4 0)']::geometry[],
  1.4, 'LINESTRING(-4 0,4 0)', 2, true);

SELECT * FROM pg_temp.cosnap_case('three participants',
  ARRAY['LINESTRING(-4 0,4 0)', 'LINESTRING(-4 1,4 1)',
        'LINESTRING(-4 -1,4 -1)']::geometry[],
  2.1, 'MULTILINESTRING((-4 0,4 0),(-4 1,0 0,4 1),(-4 -1,0 0,4 -1))', 6);
SELECT * FROM pg_temp.cosnap_case('four participants',
  ARRAY['LINESTRING(-4 0,4 0)', 'LINESTRING(-4 1,4 1)',
        'LINESTRING(-4 -1,4 -1)', 'LINESTRING(-4 2,4 2)']::geometry[],
  2.1, 'MULTILINESTRING((-4 0,4 0),(-4 1,0 0,4 1),(-4 -1,0 0,4 -1),(-4 2,0 0,4 2))', 8);

-- Both endpoints of the stationary edge lie outside the swept triangle.
WITH inputs(edges) AS (VALUES (ARRAY[
  'LINESTRING(-4 0,4 0)', 'LINESTRING(-4 1,4 1)',
  'LINESTRING(2 0.125,2.5 0.875,3 0.125)']::geometry[]))
SELECT c.* FROM inputs, LATERAL pg_temp.cosnap_case(
  'stationary neighbour', edges, 1.4, ST_Collect(edges)) AS c;

-- Only the half ending at (-4, 0) is reused. Check it in both directions.
SELECT * FROM pg_temp.cosnap_case('one reused half forward',
  ARRAY['LINESTRING(-4 0,4 0)', 'LINESTRING(-4 0,0 1,4 2)']::geometry[],
  1.4, 'MULTILINESTRING((-4 0,4 0),(0 0,4 2))', 3, true,
  'LINESTRING(-4 0,0 0,4 2)');
SELECT * FROM pg_temp.cosnap_case('one reused half reverse',
  ARRAY['LINESTRING(-4 0,4 0)', 'LINESTRING(4 2,0 1,-4 0)']::geometry[],
  1.4, 'MULTILINESTRING((-4 0,4 0),(0 0,4 2))', 3, true,
  'LINESTRING(4 2,0 0,-4 0)');

-- A line ending on a short edge must not bend the longer parallel edge.
-- At y=59 the gap is 14 ULPs, smaller than the endpoint repair radius.
-- The neighbour can acquire a false junction even if validation succeeds.
BEGIN;
SET LOCAL client_min_messages = warning;
SELECT NULL FROM topology.CreateTopology('close_pair');
SELECT NULL FROM topology.TopoGeo_AddLineString('close_pair', 'LINESTRING(10.68 59,10.72 59)', 0);
SAVEPOINT primary_edge;
SELECT NULL FROM topology.TopoGeo_AddLineString('close_pair',
  'LINESTRING(10.6 59.0000000000001,10.8 59.0000000000001)', 0);
SELECT 'close_pair.end', count(*) FROM topology.TopoGeo_AddLineString('close_pair',
  'LINESTRING(10.7 59,10.7 58.98)', 0, 2);
SELECT 'close_pair.degree', count(*) FROM close_pair.edge_data e
  JOIN close_pair.node n ON n.node_id IN (e.start_node,e.end_node)
  WHERE ST_Equals(n.geom,'POINT(10.7 59)');
ROLLBACK TO primary_edge;

-- Now the false movement would pass the endpoint of a third edge.
SELECT NULL FROM topology.TopoGeo_AddLineString('close_pair',
  'LINESTRING(10.75 59.00000000000008,10.75 58.95)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('close_pair',
  'LINESTRING(10.6 59.0000000000001,10.8 59.0000000000001)', 0);
SAVEPOINT pair;
SELECT 'close_pair.corner', count(*) FROM topology.TopoGeo_AddLineString('close_pair',
  'LINESTRING(10.69 58.98,10.7 59,10.71 58.98)', 0);
SELECT 'close_pair.unchanged', count(*) FROM close_pair.edge_data
  WHERE ST_OrderingEquals(geom,'LINESTRING(10.6 59.0000000000001,10.8 59.0000000000001)');
SELECT 'close_pair.valid', count(*) FROM topology.ValidateTopology('close_pair');
ROLLBACK TO pair;

-- A crossing of both edges must produce two distinct degree-four nodes
-- and preserve the short part between them in both input directions.
SELECT 'close_pair.cross', count(*) FROM topology.TopoGeo_AddLineString('close_pair',
  'LINESTRING(10.7 58.98,10.7 59.01)', 0);
SELECT 'close_pair.junctions', count(*) FROM close_pair.node n
  WHERE ST_X(n.geom) = 10.7 AND ST_Y(n.geom) IN (59,59.0000000000001::float8)
    AND 4 = (SELECT count(*) FROM close_pair.edge_data e WHERE n.node_id IN (e.start_node,e.end_node));
SELECT 'close_pair.middle', count(*) FROM close_pair.edge_data
  WHERE ST_Equals(geom,'LINESTRING(10.7 59,10.7 59.0000000000001)');
SELECT 'close_pair.valid', count(*) FROM topology.ValidateTopology('close_pair');
ROLLBACK TO pair;
SELECT 'close_pair.reverse', count(*) FROM topology.TopoGeo_AddLineString('close_pair',
  'LINESTRING(10.7 59.01,10.7 58.98)', 0);
SELECT 'close_pair.middle', count(*) FROM close_pair.edge_data
  WHERE ST_Equals(geom,'LINESTRING(10.7 59,10.7 59.0000000000001)');
SELECT 'close_pair.valid', count(*) FROM topology.ValidateTopology('close_pair');
ROLLBACK;

-- Rounding a crossing on a sloped segment must not recruit a disjoint
-- parallel edge through the wider repair search.
BEGIN;
SET LOCAL client_min_messages = warning;
SELECT NULL FROM topology.CreateTopology('close_drift');
SELECT NULL FROM topology.TopoGeo_AddLineString('close_drift',
  'LINESTRING(10.68 59,10.72 59.000000000000007)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('close_drift',
  'LINESTRING(10.75 59.00000000000008,10.75 58.95)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('close_drift',
  'LINESTRING(10.6 59.0000000000001,10.8 59.0000000000001)', 0);
SELECT 'close_drift.cross', count(*) FROM topology.TopoGeo_AddLineString('close_drift',
  'LINESTRING(10.7 -80,10.7 59.00000000000002)', 0);
SELECT 'close_drift.unchanged', count(*) FROM close_drift.edge_data
  WHERE ST_OrderingEquals(geom,'LINESTRING(10.6 59.0000000000001,10.8 59.0000000000001)');
SELECT 'close_drift.valid', count(*) FROM topology.ValidateTopology('close_drift');
ROLLBACK;

-- Reduced fk23503 fixture (edges 9065..9220, vertices 107-129): ordered co-snap
-- and surviving-face guard keep face 3867 and its area TopoGeometry intact.
BEGIN;
SET LOCAL client_min_messages = warning;
SELECT NULL FROM topology.CreateTopology('cosnap_fk23503', 4258, 1e-6);
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_fk23503', 0, ST_GeomFromText('POINT(5.763125836911541 58.82705761511292)', 4258));
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_fk23503', 0, ST_GeomFromText('POINT(5.763125837005913 58.827057614724616)', 4258));
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_fk23503', 0, ST_GeomFromText('POINT(5.763128491523256 58.827058259871116)', 4258));
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_fk23503', 0, ST_GeomFromText('POINT(5.763128491445452 58.82705826019128)', 4258));
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_fk23503', 0, ST_GeomFromText('POINT(5.763128492239259 58.827058260384185)', 4258));
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_fk23503', 0, ST_GeomFromText('POINT(5.763128492307748 58.827058260017736)', 4258));
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_fk23503', 0, ST_GeomFromText('POINT(5.763127291882642 58.827057968499645)', 4258));
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_fk23503', 0, ST_GeomFromText('POINT(5.763127291887106 58.82705796850073)', 4258));
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_fk23503', 0, ST_GeomFromText('POINT(5.763127291894455 58.827057968502515)', 4258));
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_fk23503', 0, ST_GeomFromText('POINT(5.763127291890782 58.82705796850163)', 4258));
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_fk23503', 0, ST_GeomFromText('POINT(5.763127291887671 58.82705796850087)', 4258));
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_fk23503', 0, ST_GeomFromText('POINT(5.763127291891659 58.82705796850184)', 4258));
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_fk23503', 1, 2, ST_GeomFromText('LINESTRING(5.763125836911541 58.82705761511292,5.763125837005913 58.827057614724616)', 4258));
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_fk23503', 3, 4, ST_GeomFromText('LINESTRING(5.763128491523256 58.827058259871116,5.763128491445452 58.82705826019128)', 4258));
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_fk23503', 5, 4, ST_GeomFromText('LINESTRING(5.763128492239259 58.827058260384185,5.763128491445452 58.82705826019128)', 4258));
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_fk23503', 1, 7, ST_GeomFromText('LINESTRING(5.763125836911541 58.82705761511292,5.763127291882642 58.827057968499645)', 4258));
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_fk23503', 6, 3, ST_GeomFromText('LINESTRING(5.763128492307748 58.827058260017736,5.763128491523256 58.827058259871116)', 4258));
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_fk23503', 3, 9, ST_GeomFromText('LINESTRING(5.763128491523256 58.827058259871116,5.763127291894455 58.827057968502515)', 4258));
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_fk23503', 11, 10, ST_GeomFromText('LINESTRING(5.763127291887671 58.82705796850087,5.763127291890782 58.82705796850163)', 4258));
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_fk23503', 1, 8, ST_GeomFromText('LINESTRING(5.763125836911541 58.82705761511292,5.763127291887106 58.82705796850073)', 4258));
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_fk23503', 9, 12, ST_GeomFromText('LINESTRING(5.763127291894455 58.827057968502515,5.763127291891659 58.82705796850184)', 4258));
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_fk23503', 10, 12, ST_GeomFromText('LINESTRING(5.763127291890782 58.82705796850163,5.763127291891659 58.82705796850184)', 4258));
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_fk23503', 12, 4, ST_GeomFromText('LINESTRING(5.763127291891659 58.82705796850184,5.763128491445452 58.82705826019128)', 4258));
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_fk23503', 10, 4, ST_GeomFromText('LINESTRING(5.763127291890782 58.82705796850163,5.763128491445452 58.82705826019128)', 4258));
SELECT 'fk23503.valid_before', count(*) FROM topology.ValidateTopology('cosnap_fk23503');
CREATE TABLE cosnap_fk23503.areas ();
SELECT NULL FROM topology.AddTopoGeometryColumn('cosnap_fk23503', 'cosnap_fk23503', 'areas', 'tg', 'POLYGON');
INSERT INTO cosnap_fk23503.areas
  SELECT topology.CreateTopoGeom('cosnap_fk23503', 3,
    (SELECT layer_id FROM topology.layer WHERE schema_name = 'cosnap_fk23503' AND table_name = 'areas'),
    ARRAY[[left_face, 3]]::topology.TopoElementArray)
  FROM cosnap_fk23503.edge_data WHERE edge_id = 11;
SAVEPOINT fk_before;
SELECT 'fk23503.fwd_edges', count(*) > 0 FROM topology.TopoGeo_AddLineString('cosnap_fk23503', ST_GeomFromText('LINESTRING(5.763125836911541 58.82705761511292,5.763128492239259 58.827058260384185,5.763182321247063 58.82706832898238,5.763246106749801 58.82707756887358,5.763286136203493 58.82708135939731,5.763339382385123 58.82708467264498,5.763415252331542 58.82708513823438,5.763437533067496 58.82708596688177,5.763437533583994 58.827085966880325,5.763491067087823 58.8270858173177,5.763471956363412 58.827085870315145,5.763437533577641 58.82708596460626,5.763415252464846 58.827085137680264,5.76333938058627 58.8270846719658,5.763298879398569 58.8270821508704,5.763298738749479 58.82708214252927,5.76329853656084 58.82708212974786,5.763286136237922 58.82708135881434,5.763246106493421 58.827077567822734,5.763182320945769 58.827068328154226,5.763130877611665 58.827058705829906,5.763128491523256 58.827058259871116,5.763125836912913 58.827057614702014)', 4258), -1);
SELECT 'fk23503.fwd_valid', count(*) FROM topology.ValidateTopology('cosnap_fk23503');
SELECT 'fk23503.fwd_area_kept',
       EXISTS (SELECT 1 FROM cosnap_fk23503.areas a
               JOIN cosnap_fk23503.relation r ON r.layer_id = (a.tg).layer_id AND r.topogeo_id = (a.tg).id
               JOIN cosnap_fk23503.face f ON f.face_id = r.element_id
               WHERE r.element_type = 3)
       AND ST_Area((SELECT tg::geometry FROM cosnap_fk23503.areas)) > 0;
ROLLBACK TO fk_before;
SELECT 'fk23503.rev_edges', count(*) > 0 FROM topology.TopoGeo_AddLineString('cosnap_fk23503', ST_Reverse(ST_GeomFromText('LINESTRING(5.763125836911541 58.82705761511292,5.763128492239259 58.827058260384185,5.763182321247063 58.82706832898238,5.763246106749801 58.82707756887358,5.763286136203493 58.82708135939731,5.763339382385123 58.82708467264498,5.763415252331542 58.82708513823438,5.763437533067496 58.82708596688177,5.763437533583994 58.827085966880325,5.763491067087823 58.8270858173177,5.763471956363412 58.827085870315145,5.763437533577641 58.82708596460626,5.763415252464846 58.827085137680264,5.76333938058627 58.8270846719658,5.763298879398569 58.8270821508704,5.763298738749479 58.82708214252927,5.76329853656084 58.82708212974786,5.763286136237922 58.82708135881434,5.763246106493421 58.827077567822734,5.763182320945769 58.827068328154226,5.763130877611665 58.827058705829906,5.763128491523256 58.827058259871116,5.763125836912913 58.827057614702014)', 4258)), -1);
SELECT 'fk23503.rev_valid', count(*) FROM topology.ValidateTopology('cosnap_fk23503');
SELECT 'fk23503.rev_area_kept',
       EXISTS (SELECT 1 FROM cosnap_fk23503.areas a
               JOIN cosnap_fk23503.relation r ON r.layer_id = (a.tg).layer_id AND r.topogeo_id = (a.tg).id
               JOIN cosnap_fk23503.face f ON f.face_id = r.element_id
               WHERE r.element_type = 3)
       AND ST_Area((SELECT tg::geometry FROM cosnap_fk23503.areas)) > 0;
ROLLBACK;

-- Reduced adj_face fixture (edges 9194..9302 plus closing edges 9285, 9301,
-- vertices 108-126): preserving snapped nodes splits face 1 into two valid
-- faces; track all three intervening faces via TopoGeometry.
BEGIN;
SET LOCAL client_min_messages = warning;
SELECT NULL FROM topology.CreateTopology('cosnap_adj_face', 4258, 1e-6);
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_adj_face', 0, ST_GeomFromText('POINT(5.763130877611665 58.827058705829906)', 4258));
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_adj_face', 0, ST_GeomFromText('POINT(5.763130877479199 58.8270587065381)', 4258));
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_adj_face', 0, ST_GeomFromText('POINT(5.763182320945769 58.827068328154226)', 4258));
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_adj_face', 0, ST_GeomFromText('POINT(5.763155935678089 58.82706339324346)', 4258));
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_adj_face', 0, ST_GeomFromText('POINT(5.763155935534505 58.827063393216605)', 4258));
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_adj_face', 0, ST_GeomFromText('POINT(5.76312930562857 58.82705841227694)', 4258));
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_adj_face', 0, ST_GeomFromText('POINT(5.763155935636628 58.827063393235704)', 4258));
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_adj_face', 0, ST_GeomFromText('POINT(5.763155935624006 58.827063393233345)', 4258));
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_adj_face', 0, ST_GeomFromText('POINT(5.763155935618316 58.82706339323228)', 4258));
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_adj_face', 0, ST_GeomFromText('POINT(5.763155935615675 58.82706339323179)', 4258));
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_adj_face', 0, ST_GeomFromText('POINT(5.763155935603695 58.827063393229544)', 4258));
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_adj_face', 0, ST_GeomFromText('POINT(5.763155935605779 58.827063393229935)', 4258));
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_adj_face', 0, ST_GeomFromText('POINT(5.763155935629204 58.82706339323432)', 4258));
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_adj_face', 0, ST_GeomFromText('POINT(5.763155935631461 58.82706339323474)', 4258));
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_adj_face', 3, 7, ST_GeomFromText('LINESTRING(5.763182320945769 58.827068328154226,5.763155935636628 58.827063393235704)', 4258));
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_adj_face', 8, 14, ST_GeomFromText('LINESTRING(5.763155935624006 58.827063393233345,5.763155935631461 58.82706339323474)', 4258));
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_adj_face', 2, 5, ST_GeomFromText('LINESTRING(5.763130877479199 58.8270587065381,5.763155935534505 58.827063393216605)', 4258));
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_adj_face', 1, 6, ST_GeomFromText('LINESTRING(5.763130877611665 58.827058705829906,5.76312930562857 58.82705841227694)', 4258));
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_adj_face', 7, 4, ST_GeomFromText('LINESTRING(5.763155935636628 58.827063393235704,5.763155935678089 58.82706339324346)', 4258));
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_adj_face', 14, 9, ST_GeomFromText('LINESTRING(5.763155935631461 58.82706339323474,5.763155935618316 58.82706339323228)', 4258));
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_adj_face', 12, 11, ST_GeomFromText('LINESTRING(5.763155935605779 58.827063393229935,5.763155935603695 58.827063393229544)', 4258));
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_adj_face', 9, 10, ST_GeomFromText('LINESTRING(5.763155935618316 58.82706339323228,5.763155935615675 58.82706339323179)', 4258));
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_adj_face', 9, 8, ST_GeomFromText('LINESTRING(5.763155935618316 58.82706339323228,5.763155935624006 58.827063393233345)', 4258));
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_adj_face', 10, 8, ST_GeomFromText('LINESTRING(5.763155935615675 58.82706339323179,5.763155935624006 58.827063393233345)', 4258));
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_adj_face', 10, 13, ST_GeomFromText('LINESTRING(5.763155935615675 58.82706339323179,5.763155935629204 58.82706339323432)', 4258));
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_adj_face', 13, 14, ST_GeomFromText('LINESTRING(5.763155935629204 58.82706339323432,5.763155935631461 58.82706339323474)', 4258));
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_adj_face', 13, 8, ST_GeomFromText('LINESTRING(5.763155935629204 58.82706339323432,5.763155935624006 58.827063393233345)', 4258));
SELECT 'adj_face.valid_before', count(*) FROM topology.ValidateTopology('cosnap_adj_face');
CREATE TABLE cosnap_adj_face.areas (id int primary key);
SELECT NULL FROM topology.AddTopoGeometryColumn('cosnap_adj_face', 'cosnap_adj_face', 'areas', 'tg', 'POLYGON');
INSERT INTO cosnap_adj_face.areas (id, tg)
  SELECT fid, topology.CreateTopoGeom('cosnap_adj_face', 3, 1, topology.TopoElementArray_Agg(ARRAY[fid, 3]))
  FROM (
    SELECT DISTINCT fid FROM (
      SELECT right_face AS fid FROM cosnap_adj_face.edge_data WHERE edge_id = 2
      UNION ALL SELECT left_face FROM cosnap_adj_face.edge_data WHERE edge_id = 2
      UNION ALL SELECT right_face FROM cosnap_adj_face.edge_data WHERE edge_id = 13
    ) s WHERE fid > 0
  ) f GROUP BY fid;
SELECT 'adj_face.faces_before', count(*) FROM cosnap_adj_face.areas;
SAVEPOINT adj_before;
SELECT 'adj_face.fwd_edges', count(*) > 0 FROM topology.TopoGeo_AddLineString('cosnap_adj_face', ST_GeomFromText('LINESTRING(5.763128492239259 58.827058260384185,5.763182321247063 58.82706832898238,5.763246106749801 58.82707756887358,5.763286136203493 58.82708135939731,5.763339382385123 58.82708467264498,5.763415252331542 58.82708513823438,5.763437533067496 58.82708596688177,5.763491067087823 58.8270858173177,5.763471956363412 58.827085870315145,5.763437533577641 58.82708596460626,5.763415252464846 58.827085137680264,5.76333938058627 58.8270846719658,5.763298879398569 58.8270821508704,5.763298738749479 58.82708214252927,5.76329853656084 58.82708212974786,5.763286136237922 58.82708135881434,5.763246106493421 58.827077567822734,5.763182320945769 58.827068328154226,5.763130877611665 58.827058705829906)', 4258), -1);
SELECT 'adj_face.fwd_valid', count(*) FROM topology.ValidateTopology('cosnap_adj_face');
SELECT 'adj_face.fwd_faces', count(DISTINCT a.id)
FROM cosnap_adj_face.areas a
JOIN cosnap_adj_face.relation r ON r.layer_id = (a.tg).layer_id AND r.topogeo_id = (a.tg).id AND r.element_type = 3
JOIN cosnap_adj_face.face f ON f.face_id = r.element_id
WHERE ST_Area(a.tg::geometry) > 0;
ROLLBACK TO adj_before;
SELECT 'adj_face.rev_edges', count(*) > 0 FROM topology.TopoGeo_AddLineString('cosnap_adj_face', ST_Reverse(ST_GeomFromText('LINESTRING(5.763128492239259 58.827058260384185,5.763182321247063 58.82706832898238,5.763246106749801 58.82707756887358,5.763286136203493 58.82708135939731,5.763339382385123 58.82708467264498,5.763415252331542 58.82708513823438,5.763437533067496 58.82708596688177,5.763491067087823 58.8270858173177,5.763471956363412 58.827085870315145,5.763437533577641 58.82708596460626,5.763415252464846 58.827085137680264,5.76333938058627 58.8270846719658,5.763298879398569 58.8270821508704,5.763298738749479 58.82708214252927,5.76329853656084 58.82708212974786,5.763286136237922 58.82708135881434,5.763246106493421 58.827077567822734,5.763182320945769 58.827068328154226,5.763130877611665 58.827058705829906)', 4258)), -1);
SELECT 'adj_face.rev_valid', count(*) FROM topology.ValidateTopology('cosnap_adj_face');
SELECT 'adj_face.rev_faces', count(DISTINCT a.id)
FROM cosnap_adj_face.areas a
JOIN cosnap_adj_face.relation r ON r.layer_id = (a.tg).layer_id AND r.topogeo_id = (a.tg).id AND r.element_type = 3
JOIN cosnap_adj_face.face f ON f.face_id = r.element_id
WHERE ST_Area(a.tg::geometry) > 0;
ROLLBACK;

-- Reduced nextccw fixture (edges 15899, 16018, 16479, 16481, vertices 111-112):
-- splicing out the disappearing signed end preserves intervening edges and links.
BEGIN;
SET LOCAL client_min_messages = warning;
SELECT NULL FROM topology.CreateTopology('cosnap_nextccw', 4258, 1e-6);
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_nextccw', 0, ST_GeomFromText('POINT(5.763299631005246 58.82708219911237)', 4258));
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_nextccw', 0, ST_GeomFromText('POINT(5.76329963365033 58.82708219927696)', 4258));
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_nextccw', 0, ST_GeomFromText('POINT(5.763299652174464 58.82708220042962)', 4258));
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_nextccw', 0, ST_GeomFromText('POINT(5.763299610090007 58.82708219781092)', 4258));
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_nextccw', 0, ST_GeomFromText('POINT(5.76329989714575 58.82708221567298)', 4258));
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_nextccw', 4, 2, ST_GeomFromText('LINESTRING(5.763299610090007 58.82708219781092,5.76329963365033 58.82708219927696)', 4258));
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_nextccw', 3, 4, ST_GeomFromText('LINESTRING(5.763299652174464 58.82708220042962,5.763299610090007 58.82708219781092)', 4258));
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_nextccw', 4, 1, ST_GeomFromText('LINESTRING(5.763299610090007 58.82708219781092,5.763299631005246 58.82708219911237)', 4258));
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_nextccw', 4, 5, ST_GeomFromText('LINESTRING(5.763299610090007 58.82708219781092,5.76329989714575 58.82708221567298)', 4258));
SELECT 'nextccw.valid_before', count(*) FROM topology.ValidateTopology('cosnap_nextccw');
SAVEPOINT nccw_before;
SELECT 'nextccw.fwd_edges', count(*) > 0 FROM topology.TopoGeo_AddLineString('cosnap_nextccw', ST_GeomFromText('LINESTRING(5.763286136203493 58.82708135939731,5.763339382385123 58.82708467264498)', 4258), 0);
SELECT 'nextccw.fwd_valid', count(*) FROM topology.ValidateTopology('cosnap_nextccw');
SELECT 'nextccw.fwd_spokes_valid',
       (SELECT count(*) FROM cosnap_nextccw.edge_data e
        WHERE 4 IN (e.start_node, e.end_node)) = 1
       AND NOT EXISTS (SELECT 1 FROM cosnap_nextccw.edge_data e
                       WHERE abs(e.next_left_edge) NOT IN (SELECT edge_id FROM cosnap_nextccw.edge_data)
                          OR abs(e.next_right_edge) NOT IN (SELECT edge_id FROM cosnap_nextccw.edge_data));
ROLLBACK TO nccw_before;
SELECT 'nextccw.rev_edges', count(*) > 0 FROM topology.TopoGeo_AddLineString('cosnap_nextccw', ST_Reverse(ST_GeomFromText('LINESTRING(5.763286136203493 58.82708135939731,5.763339382385123 58.82708467264498)', 4258)), 0);
SELECT 'nextccw.rev_valid', count(*) FROM topology.ValidateTopology('cosnap_nextccw');
ROLLBACK;

-- zero_motion_collapse: co-snapping a 2-point edge onto the middle vertex of a 3-point
-- sliver edge leaves the 3-point edge unmoved (zero net swept area). Identify the
-- collapsed face from the shared face label between the edge and its replacements.
BEGIN;
SET LOCAL client_min_messages = warning;
SELECT NULL FROM topology.CreateTopology('cosnap_zero_collapse', 4258, 1e-6);
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_zero_collapse', 0,
  'SRID=4258;POINT(5.756424588324707 58.824433441971436)');
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_zero_collapse', 0,
  'SRID=4258;POINT(5.756428079889149 58.82439425341792)');
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_zero_collapse', 1, 2,
  'SRID=4258;LINESTRING(5.756424588324707 58.824433441971436,5.756428079889149 58.82439425341792)');
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_zero_collapse', 1, 2,
  'SRID=4258;LINESTRING(5.756424588324707 58.824433441971436,5.756425623963335 58.824421818190615,5.756428079889149 58.82439425341792)');
SAVEPOINT zc_before;
CREATE TEMP TABLE zc_ids AS
  SELECT array_agg(DISTINCT abs(e)) AS ids
  FROM topology.TopoGeo_AddLineString('cosnap_zero_collapse',
    'SRID=4258;LINESTRING(5.756425169318129 58.8244217776833,5.756426 58.82442185)', 1e-6) e;
SELECT 'zero_collapse.fwd',
       coalesce(cardinality(zc_ids.ids) > 0, false),
       (SELECT count(e.edge_id) = cardinality(zc_ids.ids)
               AND ST_NumGeometries(ST_LineMerge(ST_Collect(e.geom))) = 1
               AND ST_HausdorffDistance(ST_Collect(e.geom),
                     'SRID=4258;LINESTRING(5.756425169318129 58.8244217776833,5.756426 58.82442185)'::geometry,
                     0.05) <= 1e-6
        FROM cosnap_zero_collapse.edge_data e WHERE e.edge_id = ANY(zc_ids.ids))
  FROM zc_ids;
SELECT 'zero_collapse.fwd_valid', count(*) FROM topology.ValidateTopology('cosnap_zero_collapse');
SELECT 'zero_collapse.fwd_faces', count(*) FROM cosnap_zero_collapse.face WHERE face_id > 0;
SELECT 'zero_collapse.fwd_boundary',
       ST_Equals(ST_UnaryUnion(ST_Collect(e.geom)),
         'SRID=4258;LINESTRING(5.756424588324707 58.824433441971436,5.756425623963335 58.824421818190615,5.756428079889149 58.82439425341792)'::geometry)
  FROM cosnap_zero_collapse.edge_data e, zc_ids WHERE NOT (e.edge_id = ANY(zc_ids.ids));
ROLLBACK TO zc_before;
CREATE TEMP TABLE zc_ids AS
  SELECT array_agg(DISTINCT abs(e)) AS ids
  FROM topology.TopoGeo_AddLineString('cosnap_zero_collapse',
    'SRID=4258;LINESTRING(5.756426 58.82442185,5.756425169318129 58.8244217776833)', 1e-6) e;
SELECT 'zero_collapse.rev',
       coalesce(cardinality(zc_ids.ids) > 0, false),
       (SELECT count(e.edge_id) = cardinality(zc_ids.ids)
               AND ST_NumGeometries(ST_LineMerge(ST_Collect(e.geom))) = 1
               AND ST_HausdorffDistance(ST_Collect(e.geom),
                     'SRID=4258;LINESTRING(5.756426 58.82442185,5.756425169318129 58.8244217776833)'::geometry,
                     0.05) <= 1e-6
        FROM cosnap_zero_collapse.edge_data e WHERE e.edge_id = ANY(zc_ids.ids))
  FROM zc_ids;
SELECT 'zero_collapse.rev_valid', count(*) FROM topology.ValidateTopology('cosnap_zero_collapse');
SELECT 'zero_collapse.rev_faces', count(*) FROM cosnap_zero_collapse.face WHERE face_id > 0;
SELECT 'zero_collapse.rev_boundary',
       ST_Equals(ST_UnaryUnion(ST_Collect(e.geom)),
         'SRID=4258;LINESTRING(5.756424588324707 58.824433441971436,5.756425623963335 58.824421818190615,5.756428079889149 58.82439425341792)'::geometry)
  FROM cosnap_zero_collapse.edge_data e, zc_ids WHERE NOT (e.edge_id = ANY(zc_ids.ids));
ROLLBACK;

-- cosnap_star_order: co-snapping a stack of 3 triangles sharing an equal half
-- must follow cyclic star and sector-face order around the target node instead
-- of matching any shared enclosing face id (both universe 0 and non-zero F > 0).
BEGIN;
SET LOCAL client_min_messages = warning;
SELECT NULL FROM topology.CreateTopology('cosnap_star_order', 0, 1e-6);
SELECT NULL FROM topology.TopoGeo_AddLineString('cosnap_star_order', 'LINESTRING(-120 10.000000000000018, 11 10.000000000000007)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('cosnap_star_order', 'LINESTRING(-120 10.000000000000018, -15 10.000000000000007, 0 10.000000000000007, 10 10.000000000000007, 11 10.000000000000007)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('cosnap_star_order', 'LINESTRING(0 10.000000000000007, 4 10.000000000000005, 10 10.000000000000007)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('cosnap_star_order', 'LINESTRING(0 10.000000000000007, 5 10.000000000000004, 4 10.000000000000005)', 0);
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_star_order', 1, 'POINT(-15 10.000000000000009)');
SELECT 'star_order.valid_before', count(*) FROM topology.ValidateTopology('cosnap_star_order');
SAVEPOINT so_before;
SELECT 'star_order.fwd', count(*) > 0 FROM topology.TopoGeo_AddLineString('cosnap_star_order', 'LINESTRING(1 11, 1 9)', -1);
SELECT 'star_order.fwd_valid', count(*) FROM topology.ValidateTopology('cosnap_star_order');
SELECT 'star_order.fwd_faces', count(*) FROM cosnap_star_order.face WHERE face_id > 0;
ROLLBACK TO so_before;
SELECT 'star_order.rev', count(*) > 0 FROM topology.TopoGeo_AddLineString('cosnap_star_order', 'LINESTRING(1 9, 1 11)', -1);
SELECT 'star_order.rev_valid', count(*) FROM topology.ValidateTopology('cosnap_star_order');
SELECT 'star_order.rev_faces', count(*) FROM cosnap_star_order.face WHERE face_id > 0;
ROLLBACK TO so_before;
SELECT 'star_order.det', count(*) > 0 FROM topology.TopoGeo_AddLineStringDetails('cosnap_star_order', 'LINESTRING(1 11, 1 9)', -1);
SELECT 'star_order.det_valid', count(*) FROM topology.ValidateTopology('cosnap_star_order');
ROLLBACK;

-- Same 3-triangle stack enclosed in a box so the shared outer face is non-zero.
BEGIN;
SET LOCAL client_min_messages = warning;
SELECT NULL FROM topology.CreateTopology('cosnap_star_order_enc', 0, 1e-6);
SELECT NULL FROM topology.TopoGeo_AddLineString('cosnap_star_order_enc', 'LINESTRING(-200 0, 200 0, 200 20, -200 20, -200 0)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('cosnap_star_order_enc', 'LINESTRING(-120 10.000000000000018, 11 10.000000000000007)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('cosnap_star_order_enc', 'LINESTRING(-120 10.000000000000018, -15 10.000000000000007, 0 10.000000000000007, 10 10.000000000000007, 11 10.000000000000007)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('cosnap_star_order_enc', 'LINESTRING(0 10.000000000000007, 4 10.000000000000005, 10 10.000000000000007)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('cosnap_star_order_enc', 'LINESTRING(0 10.000000000000007, 5 10.000000000000004, 4 10.000000000000005)', 0);
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_star_order_enc', NULL, 'POINT(-15 10.000000000000009)');
SELECT 'star_order_enc.valid_before', count(*) FROM topology.ValidateTopology('cosnap_star_order_enc');
SAVEPOINT soe_before;
SELECT 'star_order_enc.fwd', count(*) > 0 FROM topology.TopoGeo_AddLineString('cosnap_star_order_enc', 'LINESTRING(1 11, 1 9)', -1);
SELECT 'star_order_enc.fwd_valid', count(*) FROM topology.ValidateTopology('cosnap_star_order_enc');
SELECT 'star_order_enc.fwd_faces', count(*) FROM cosnap_star_order_enc.face WHERE face_id > 0;
ROLLBACK TO soe_before;
SELECT 'star_order_enc.rev', count(*) > 0 FROM topology.TopoGeo_AddLineString('cosnap_star_order_enc', 'LINESTRING(1 9, 1 11)', -1);
SELECT 'star_order_enc.rev_valid', count(*) FROM topology.ValidateTopology('cosnap_star_order_enc');
SELECT 'star_order_enc.rev_faces', count(*) FROM cosnap_star_order_enc.face WHERE face_id > 0;
ROLLBACK;

-- Stacked parallel lens: TopoGeo_AddPoint must refuse leapfrog rather than
-- corrupting face labels; TopoGeo_AddLineString (fwd/rev) and Details split cleanly.
CREATE FUNCTION pg_temp.check_stacked_lens(label text, enclosed boolean)
RETURNS TABLE(test text, op text, status text, valid bigint, faces bigint)
LANGUAGE plpgsql AS $$
DECLARE
  v_err text;
  v_cnt bigint;
BEGIN
  test := label;
  PERFORM topology.CreateTopology('cosnap_stacked_lens', 0, 1e-6);
  IF enclosed THEN
    PERFORM topology.TopoGeo_AddLineString('cosnap_stacked_lens',
      'LINESTRING(-20 -5, 20 -5, 20 5, -20 5, -20 -5)', 0);
  END IF;
  PERFORM topology.TopoGeo_AddLineString('cosnap_stacked_lens', 'LINESTRING(-10 0, 10 0)', 0);
  PERFORM topology.TopoGeo_AddLineString('cosnap_stacked_lens', 'LINESTRING(-10 0, -2 1e-7, 2 1e-7, 10 0)', 0);
  PERFORM topology.TopoGeo_AddLineString('cosnap_stacked_lens', 'LINESTRING(-10 0, -2 2e-7, 2 2e-7, 10 0)', 0);
  PERFORM topology.TopoGeo_AddLineString('cosnap_stacked_lens', 'LINESTRING(-10 0, 0 3e-7, 10 0)', 0);

  FOREACH op IN ARRAY ARRAY['point', 'line_fwd', 'line_rev', 'details_fwd', 'details_rev'] LOOP
    BEGIN
      BEGIN
        IF op = 'point' THEN
          PERFORM topology.TopoGeo_AddPoint('cosnap_stacked_lens', 'POINT(0 0)', 1e-6);
          status := 'accepted';
        ELSIF op = 'line_fwd' THEN
          SELECT count(*) INTO v_cnt FROM topology.TopoGeo_AddLineString('cosnap_stacked_lens', 'LINESTRING(0 -1, 0 1)', -1);
          status := 'split ' || v_cnt;
        ELSIF op = 'line_rev' THEN
          SELECT count(*) INTO v_cnt FROM topology.TopoGeo_AddLineString('cosnap_stacked_lens', 'LINESTRING(0 1, 0 -1)', -1);
          status := 'split ' || v_cnt;
        ELSIF op = 'details_fwd' THEN
          SELECT count(*) INTO v_cnt FROM topology.TopoGeo_AddLineStringDetails('cosnap_stacked_lens', 'LINESTRING(0 -1, 0 1)', -1) WHERE event = 'input';
          status := 'split ' || v_cnt;
        ELSE
          SELECT count(*) INTO v_cnt FROM topology.TopoGeo_AddLineStringDetails('cosnap_stacked_lens', 'LINESTRING(0 1, 0 -1)', -1) WHERE event = 'input';
          status := 'split ' || v_cnt;
        END IF;
      EXCEPTION WHEN OTHERS THEN
        GET STACKED DIAGNOSTICS v_err = RETURNED_SQLSTATE;
        status := 'error ' || v_err;
      END;
      SELECT count(*) INTO valid FROM topology.ValidateTopology('cosnap_stacked_lens');
      SELECT count(*) INTO faces FROM cosnap_stacked_lens.face WHERE face_id > 0;
      RAISE EXCEPTION 'rollback' USING ERRCODE = 'P0001';
    EXCEPTION WHEN SQLSTATE 'P0001' THEN
      NULL;
    END;
    RETURN NEXT;
  END LOOP;
  PERFORM topology.DropTopology('cosnap_stacked_lens');
END $$;

BEGIN;
SET LOCAL client_min_messages = warning;
SELECT * FROM pg_temp.check_stacked_lens('stacked_lens_enc', true);
SELECT * FROM pg_temp.check_stacked_lens('stacked_lens_u0', false);

-- Zero-area collapse with 4-edge bounding faces on both sides.
SELECT NULL FROM topology.CreateTopology('cosnap_zero_4edge', 0, 1e-6);
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_zero_4edge', 0, 'POINT(0 0)');
SELECT NULL FROM topology.ST_AddIsoNode('cosnap_zero_4edge', 0, 'POINT(10 0)');
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_zero_4edge', 1, 2, 'LINESTRING(0 0, 0 5, 10 5, 10 0)');
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_zero_4edge', 1, 2, 'LINESTRING(0 0, 0 -5, 10 -5, 10 0)');
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_zero_4edge', 1, 2, 'LINESTRING(0 0, 10 0)');
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_zero_4edge', 1, 2, 'LINESTRING(0 0, 5 1e-7, 10 0)');
SELECT NULL FROM topology.ST_AddEdgeModFace('cosnap_zero_4edge', 1, 2, 'LINESTRING(0 0, 5 -1e-7, 10 0)');
SELECT 'zero_4edge.point', topology.TopoGeo_AddPoint('cosnap_zero_4edge', 'POINT(5 0)', 1e-6) > 0;
SELECT 'zero_4edge.valid', count(*) FROM topology.ValidateTopology('cosnap_zero_4edge');
SELECT NULL FROM topology.DropTopology('cosnap_zero_4edge');

-- Closer outer arc in shared corridor face 0 (laminar outermost-first order).
SELECT NULL FROM topology.CreateTopology('cosnap_closer_outer', 0, 1e-6);
SELECT NULL FROM topology.TopoGeo_AddLineString('cosnap_closer_outer', 'LINESTRING(-10 5e-7, 10 5e-7)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('cosnap_closer_outer', 'LINESTRING(-10 0, 0 4e-7, 10 0)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('cosnap_closer_outer', 'LINESTRING(-10 0, -5 2e-7, 0 2e-7, 5 2e-7, 10 0)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('cosnap_closer_outer', 'LINESTRING(-5 2e-7, 0 2.5e-7, 5 2e-7)', 0);
SAVEPOINT co_before;
SELECT 'closer_outer.fwd', count(*) > 0 FROM topology.TopoGeo_AddLineString('cosnap_closer_outer', 'LINESTRING(0 1, 0 -1)', -1);
SELECT 'closer_outer.fwd_valid', count(*) FROM topology.ValidateTopology('cosnap_closer_outer');
ROLLBACK TO co_before;
SELECT 'closer_outer.rev', count(*) > 0 FROM topology.TopoGeo_AddLineString('cosnap_closer_outer', 'LINESTRING(0 -1, 0 1)', -1);
SELECT 'closer_outer.rev_valid', count(*) FROM topology.ValidateTopology('cosnap_closer_outer');
ROLLBACK TO co_before;
SELECT 'closer_outer.details', count(*) > 0 FROM topology.TopoGeo_AddLineStringDetails('cosnap_closer_outer', 'LINESTRING(0 1, 0 -1)', -1) WHERE event = 'input';
SELECT 'closer_outer.details_valid', count(*) FROM topology.ValidateTopology('cosnap_closer_outer');
ROLLBACK;

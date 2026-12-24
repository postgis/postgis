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

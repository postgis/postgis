SET client_min_messages TO warning;

CREATE FUNCTION pg_temp.check_line_load(name text, lines geometry[])
RETURNS TABLE (loaded boolean, valid boolean, covered boolean)
LANGUAGE plpgsql AS $$
DECLARE
  line geometry;
  ids bigint[];
  actual geometry;
  ids_exist boolean;
  expected geometry;
BEGIN
  PERFORM topology.CreateTopology(name, 0, 0);
  covered := true;
  FOREACH line IN ARRAY lines LOOP
    SELECT array_agg(DISTINCT abs(id)) INTO ids
    FROM topology.TopoGeo_AddLineString(name, line, 0) AS id;
    EXECUTE format(
      'SELECT ST_UnaryUnion(ST_Collect(geom)), count(*) = cardinality($1)
       FROM %I.edge_data WHERE edge_id = ANY ($1)',
      name)
    INTO actual, ids_exist USING ids;

    expected := ST_Node(line);
    -- Rounded intersections can shift the linework by a few ULPs.
    covered := covered AND COALESCE(ids_exist AND (
      ST_Equals(actual, expected) OR
      ST_HausdorffDistance(actual, expected, 0.05) <=
        3.6e-15 * greatest(abs(ST_XMin(line)), abs(ST_XMax(line)),
                          abs(ST_YMin(line)), abs(ST_YMax(line)))),
      false);
  END LOOP;
  loaded := true;
  valid := NOT EXISTS (SELECT FROM topology.ValidateTopology(name));
  PERFORM topology.DropTopology(name);
  RETURN NEXT;
EXCEPTION WHEN OTHERS THEN
  RAISE WARNING '%: %', name, SQLERRM;
  RETURN QUERY SELECT false, false, false;
END
$$;

SELECT 'case_419_0', * FROM pg_temp.check_line_load('case_419_0', ARRAY[
  ST_GeomFromText('LINESTRING(-0.99999999999999001 3,
                1.50000000000002 2,
                0.99999999999999001 1.5,
                0 -4)'),
  ST_GeomFromText('LINESTRING(1.5 2.00000000000002,
                -1 -1.00000000000001,
                -0.5 2.50000000000002,
                1.5 -1,
                1 0.5,
                -3 4,
                -1.5 1.00000000000002,
                2.5 -1.00000000000001,
                0 -0.99999999999999001)'),
  ST_GeomFromText('LINESTRING(-0.99999999999999001 2.5,
                -1.50000000000002 -3.5,
                0.5 -1.5,
                -2.4999999999999898 -0.5,
                4.0000000000000204 -2,
                -3.5 3)')
]);

SELECT 'case_471_0', * FROM pg_temp.check_line_load('case_471_0', ARRAY[
  ST_GeomFromText('LINESTRING(-0.49999999999999001 3.5,
                -1.5 -2,
                3 0,
                -2.99999999999998 1.5,
                3.5000000000000102 2.5,
                2.4999999999999898 4,
                -2.99999999999998 -0.5)'),
  ST_GeomFromText('LINESTRING(-2 -1e-14,
                -3.5 -1.5,
                0 -1.50000000000002,
                -3.5 -1.99999999999999,
                -1 2.0000000000000102)'),
  ST_GeomFromText('LINESTRING(-2.00000000000002 -3,
                4.0000000000000204 1.5)')
]);

RESET client_min_messages;

-- Cached crossing must retain its original segment rounding budget when
-- a child component is re-queued. Seed 117 at topology/call tolerance 0.5
-- formerly cycled at one contact without changing the topology revision.
SET client_min_messages TO warning;
SELECT topology.CreateTopology('cached_crossing_budget', 0, 0.5) > 0;
CREATE TEMP TABLE r_cached_1 AS
SELECT abs(id) AS id FROM topology.TopoGeo_AddLineString(
 'cached_crossing_budget', 'LINESTRING(-2.5 1,0.5 3,-1 0,4.00000000000002 -1.5,-1.50000000000002 2,-1e-14 4,-3.50000000000002 -2.5,-2.00000000000001 0.5,-2 -2.5,2.99999999999998 -3.5,3.49999999999998 3.5,-3.99999999999998 -1)'::geometry, 0.5) AS id;
SELECT 'cached_crossing|before_1',
 NOT EXISTS (SELECT FROM topology.ValidateTopology('cached_crossing_budget')),
 (SELECT count(*) > 0 AND bool_and(e.edge_id IS NOT NULL)
 FROM r_cached_1 r LEFT JOIN cached_crossing_budget.edge_data e ON e.edge_id = r.id);
CREATE TEMP TABLE r_cached_2 AS
SELECT abs(id) AS id FROM topology.TopoGeo_AddLineString(
 'cached_crossing_budget', 'LINESTRING(1.5 4,-2 -2.00000000000001,-0.5 1.49999999999999,3 -4.00000000000002,2 0.49999999999998,2.5 -1.49999999999999,-3.5 -0.99999999999998,2.5 -1.49999999999998,3 -1.00000000000002,2.5 4,4 -1.50000000000001)'::geometry, 0.5) AS id;
SELECT 'cached_crossing|before_2',
 NOT EXISTS (SELECT FROM topology.ValidateTopology('cached_crossing_budget')),
 (SELECT count(*) > 0 AND bool_and(e.edge_id IS NOT NULL)
 FROM r_cached_2 r LEFT JOIN cached_crossing_budget.edge_data e ON e.edge_id = r.id);
CREATE TEMP TABLE r_cached_3 AS
SELECT abs(id) AS id FROM topology.TopoGeo_AddLineString(
 'cached_crossing_budget', 'LINESTRING(2.00000000000001 -2.5,3.99999999999998 -3,-2.49999999999998 3,-3.50000000000001 -1.5,-3.50000000000001 -2.5,-2 -0.5,1.49999999999999 -0.5,2.50000000000001 -3,3.49999999999999 0,-1.00000000000002 1,4.00000000000002 -3.5,-0.99999999999999 4)'::geometry, 0.5) AS id;
SELECT 'cached_crossing|before_3',
 NOT EXISTS (SELECT FROM topology.ValidateTopology('cached_crossing_budget')),
 (SELECT count(*) > 0 AND bool_and(e.edge_id IS NOT NULL)
 FROM r_cached_3 r LEFT JOIN cached_crossing_budget.edge_data e ON e.edge_id = r.id);
-- Track all pre-existing linework so late edge splits must preserve its
-- TopoGeometry membership while the fourth line is loaded.
CREATE TABLE cached_crossing_budget.features (id int);
SELECT topology.AddTopoGeometryColumn('cached_crossing_budget',
 'cached_crossing_budget', 'features', 'tg', 'LINE') > 0;
INSERT INTO cached_crossing_budget.features
SELECT 1, topology.CreateTopoGeom('cached_crossing_budget', 2, 1,
 array_agg(ARRAY[edge_id, 2])::topology.TopoElementArray)
FROM cached_crossing_budget.edge_data;
CREATE TEMP TABLE before_cached AS
SELECT tg::geometry AS geom FROM cached_crossing_budget.features;
CREATE TEMP TABLE r_cached_last AS
SELECT abs(id) AS id FROM topology.TopoGeo_AddLineString(
 'cached_crossing_budget', 'LINESTRING(-3.5 -2.99999999999999,-2.5 2.99999999999998,3.5 3.5,0 1e-14,2.5 -0.50000000000002,-0.5 -3.49999999999998,0 -0.50000000000002)'::geometry, 0.5) AS id;
SELECT 'cached_crossing|after',
 NOT EXISTS (SELECT FROM topology.ValidateTopology('cached_crossing_budget')) AS valid,
 (SELECT count(*) > 0 AND bool_and(e.edge_id IS NOT NULL)
 FROM r_cached_last r LEFT JOIN cached_crossing_budget.edge_data e ON e.edge_id = r.id) AS returned_live,
 (SELECT count(*) > 0 AND bool_and(r.element_type = 2 AND e.edge_id IS NOT NULL)
 FROM cached_crossing_budget.relation r
 LEFT JOIN cached_crossing_budget.edge_data e ON e.edge_id = abs(r.element_id)) AS relation_live,
 NOT EXISTS (SELECT FROM cached_crossing_budget.edge_data e
 WHERE NOT EXISTS (SELECT FROM cached_crossing_budget.relation r
                   WHERE r.element_type = 2 AND abs(r.element_id) = e.edge_id)
 AND NOT EXISTS (SELECT FROM r_cached_last r WHERE r.id = e.edge_id)) AS all_linework_owned,
 (SELECT ST_HausdorffDistance(f.tg::geometry, b.geom, 0.1) <= 0.5
 FROM cached_crossing_budget.features f, before_cached b) AS old_linework_preserved,
 (SELECT ST_HausdorffDistance(ST_UnaryUnion(ST_Collect(e.geom)),
 'LINESTRING(-3.5 -2.99999999999999,-2.5 2.99999999999998,3.5 3.5,0 1e-14,2.5 -0.50000000000002,-0.5 -3.49999999999998,0 -0.50000000000002)'::geometry, 0.1) <= 0.5
 FROM cached_crossing_budget.edge_data e
 WHERE e.edge_id IN (SELECT id FROM r_cached_last)) AS last_input_bounded;
SELECT topology.DropTopology('cached_crossing_budget') IS NOT NULL;
DROP TABLE r_cached_1, r_cached_2, r_cached_3, r_cached_last, before_cached;
RESET client_min_messages;

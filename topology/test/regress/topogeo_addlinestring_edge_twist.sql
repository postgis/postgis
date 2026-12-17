-- Check the returned edges from each insertion as well as the final topology.
SET client_min_messages TO WARNING;
CREATE TEMP TABLE load_result (loaded boolean, valid boolean, covered boolean);
DO $$
DECLARE
  input geometry;
  ids bigint[];
  actual geometry;
  covered boolean := true;
BEGIN
  PERFORM topology.CreateTopology('test_load', 0, 1);
  FOREACH input IN ARRAY ARRAY[
    'LINESTRING(-3 -4, -2 4, -1.5 3, -3 -1)',
    'LINESTRING(0.5 -1.5, -3 2.5, 1 -2.5)'
  ]::geometry[] LOOP
    SELECT array_agg(id) INTO ids
    FROM topology.TopoGeo_AddLineString('test_load', input, 1) AS id;
    SELECT ST_UnaryUnion(ST_Collect(geom)) INTO actual
    FROM test_load.edge_data WHERE edge_id = ANY (SELECT abs(id) FROM unnest(ids) AS id);
    covered := covered AND coalesce(ST_HausdorffDistance(actual, ST_Node(input), 0.05) <= 1, false);
  END LOOP;
  INSERT INTO load_result
  SELECT true, NOT EXISTS (SELECT FROM topology.ValidateTopology('test_load')), covered;
  PERFORM topology.DropTopology('test_load');
END
$$;
SELECT 'topogeo_addlinestring_edge_twist', loaded, valid, covered FROM load_result;
DROP TABLE load_result;

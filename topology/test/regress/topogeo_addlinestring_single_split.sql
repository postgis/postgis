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
  PERFORM topology.CreateTopology('test_load', 0, 0.5);
  FOREACH input IN ARRAY ARRAY[
    'LINESTRING(-2.00000000000002 -1, -2e-14 -4)',
    'LINESTRING(-3.99999999999998 3, -1.00000000000001 -2.5, 2.99999999999998 3.5, -2.50000000000002 -4, 0.99999999999998002 -0.5)'
  ]::geometry[] LOOP
    SELECT array_agg(id) INTO ids
    FROM topology.TopoGeo_AddLineString('test_load', input, 0.5) AS id;
    SELECT ST_UnaryUnion(ST_Collect(geom)) INTO actual
    FROM test_load.edge_data WHERE edge_id = ANY (SELECT abs(id) FROM unnest(ids) AS id);
    covered := covered AND coalesce(ST_HausdorffDistance(actual, ST_Node(input), 0.05) <= 0.5, false);
  END LOOP;
  INSERT INTO load_result
  SELECT true, NOT EXISTS (SELECT FROM topology.ValidateTopology('test_load')), covered;
  PERFORM topology.DropTopology('test_load');
END
$$;
SELECT 'topogeo_addlinestring_single_split', loaded, valid, covered FROM load_result;
DROP TABLE load_result;

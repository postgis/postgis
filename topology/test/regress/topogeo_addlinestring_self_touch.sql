SET client_min_messages TO warning;

CREATE FUNCTION pg_temp.check_line_load(name text, tol float8, lines geometry[])
RETURNS TABLE (loaded boolean, valid boolean, covered boolean)
LANGUAGE plpgsql AS $$
DECLARE
  line geometry;
  ids bigint[];
  actual geometry;
BEGIN
  PERFORM topology.CreateTopology('self_touch', 0, tol);
  covered := true;
  FOREACH line IN ARRAY lines LOOP
    SELECT array_agg(abs(id)) INTO ids
    FROM topology.TopoGeo_AddLineString('self_touch', line, tol) AS id;
    SELECT ST_UnaryUnion(ST_Collect(geom)) INTO actual
    FROM self_touch.edge_data WHERE edge_id = ANY (ids);
    covered := covered AND COALESCE(
      ST_HausdorffDistance(actual, ST_Node(line), 0.05) <= tol, false);
  END LOOP;
  loaded := true;
  valid := NOT EXISTS (SELECT FROM topology.ValidateTopology('self_touch'));
  PERFORM topology.DropTopology('self_touch');
  RETURN NEXT;
EXCEPTION WHEN OTHERS THEN
  RAISE WARNING '%: %', name, SQLERRM;
  RETURN QUERY SELECT false, false, false;
END;
$$;

SELECT name, result.*
FROM (VALUES
  ('372_1', 1.0, ARRAY[
    'LINESTRING(-2.5 -2, 1 -3, 3.5 4, -2.5 -4, 2.5 0)'::geometry,
    'LINESTRING(2.5 -1, -1 -3.5, -1.5 -2.5)'::geometry]),
  ('380_05', 0.5, ARRAY[
    'LINESTRING(0.5 2, 2.5 -4, 0 -4, 3.5 1.5)'::geometry,
    'LINESTRING(-1.5 -4, 1 -1.5, 2.5 1)'::geometry]),
  ('452_1', 1.0, ARRAY[
    'LINESTRING(-0.5 0.5, -0.5 2.5, -2.5 -2)'::geometry,
    'LINESTRING(0.5 -2, -1.5 1, -2 2)'::geometry]),
  ('536_1', 1.0, ARRAY[
    'LINESTRING(-2.5 -1, -3 3, -2.5 -4)'::geometry,
    'LINESTRING(2.5 2.5, -3.5 -0.5, -2 4)'::geometry])
) AS cases(name, tol, lines)
CROSS JOIN LATERAL pg_temp.check_line_load(name, tol, lines) AS result
ORDER BY name;

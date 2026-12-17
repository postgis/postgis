-- Interior-vertex projection must preserve the linework returned by the loader.
SET client_min_messages TO WARNING;

CREATE FUNCTION pg_temp.check_projection(name text, lines geometry[], densify float8 DEFAULT NULL)
RETURNS text AS $$
DECLARE
  line geometry;
  ids bigint[];
  returned geometry;
  valid boolean;
  covered boolean := true;
  tol constant float8 := 1;
BEGIN
  PERFORM topology.CreateTopology(name, 0, tol);
  FOREACH line IN ARRAY lines LOOP
    SELECT array_agg(abs(id)) INTO ids
    FROM topology.TopoGeo_AddLineString(name, line, tol) AS r(id);
    EXECUTE format(
      'SELECT ST_UnaryUnion(ST_Collect(geom)) FROM %I.edge_data WHERE edge_id = ANY ($1)', name)
      INTO returned USING ids;
    covered := covered AND COALESCE(CASE WHEN densify IS NULL
      THEN ST_HausdorffDistance(line, returned) <= tol
      ELSE ST_HausdorffDistance(ST_Node(line), returned, densify) <= tol
    END, false);
  END LOOP;
  valid := NOT EXISTS (SELECT FROM topology.ValidateTopology(name));
  PERFORM topology.DropTopology(name);
  RETURN format('%s|t|%s|%s', name, valid, covered);
END;
$$ LANGUAGE plpgsql;

-- name|loaded|valid|covered
SELECT pg_temp.check_projection('seed_61_min', ARRAY[
  'LINESTRING(-0.49999999999999 2.5,3 0,-2.50000000000002 -1,1 1.5,0.5 -3.5,4 0.5,-4.00000000000001 4,4.00000000000001 -2,-0.49999999999998 -3,-1.00000000000002 1,1.99999999999998 2,-0.49999999999998 2)'::geometry,
  'LINESTRING(4 3,3.5 1.50000000000002,-1.5 -2.49999999999999)']);

SELECT pg_temp.check_projection('seed_295_min', ARRAY[
  'LINESTRING(1 -4,2.00000000000001 -4,-3.50000000000001 -1,4.00000000000002 1.5,-0.49999999999998 -2.5,2.00000000000001 1)'::geometry,
  'LINESTRING(-3.5 -2.50000000000002,-3 2e-14,-3.5 3.49999999999998)']);

-- An explicit tolerance must keep the original GEOS Snap target order.
SELECT pg_temp.check_projection('seed_157_min', ARRAY[
  'LINESTRING(-2.00000000000002 -4, 1.99999999999998 2, -2.5 -2, -1.00000000000002 -3, 0.5 0.5, -2.9999999999999898 2, -1.49999999999999 -2.5, 4 0, 4.0000000000000098 -3, -0.49999999999998002 1.5)'::geometry,
  'LINESTRING(-3 -3.50000000000002, -0.5 -1.50000000000001, 2 -3.5000000000000102, -3.5 -0.49999999999999001, 1.5 1.00000000000002)'::geometry,
  'LINESTRING(-3.00000000000002 -1, 2.99999999999998 -2.5, -3.0000000000000102 -1.5, 4 -3.5)'::geometry], 0.05);

-- Force heap scans and change row order without changing the snap targets.
CREATE FUNCTION pg_temp.check_snap_order(use_edges boolean, reorder boolean)
RETURNS TABLE(valid boolean, covered boolean, selected boolean) AS $$
DECLARE
  input geometry := 'LINESTRING(0 0.375,2 0.375)';
  expected geometry;
  ids bigint[];
  snapped geometry;
BEGIN
  PERFORM topology.CreateTopology('snap_order');
  IF use_edges THEN
    PERFORM topology.TopoGeo_AddLineString('snap_order', 'LINESTRING(0 0,2 0)', 0);
    PERFORM topology.TopoGeo_AddLineString('snap_order', 'LINESTRING(0 0.75,2 0.75)', 0);
    IF reorder THEN
      UPDATE snap_order.edge_data SET geom = geom WHERE edge_id = 1;
    END IF;
    expected := 'LINESTRING(0 0,2 0)';
  ELSE
    PERFORM topology.ST_AddIsoNode('snap_order', 0, 'POINT(0 0)');
    PERFORM topology.ST_AddIsoNode('snap_order', 0, 'POINT(0 0.75)');
    IF reorder THEN
      UPDATE snap_order.node SET geom = geom WHERE node_id = 1;
    END IF;
    expected := 'LINESTRING(0 0,2 0.375)';
  END IF;
  SELECT array_agg(abs(id)) INTO ids
    FROM topology.TopoGeo_AddLineString('snap_order', input, 0.5) AS r(id);
  SELECT ST_UnaryUnion(ST_Collect(geom)) INTO snapped
    FROM snap_order.edge_data WHERE edge_id = ANY (ids);
  valid := NOT EXISTS (SELECT FROM topology.ValidateTopology('snap_order'));
  covered := ST_HausdorffDistance(input, snapped) <= 0.5;
  selected := ST_Equals(snapped, expected);
  PERFORM topology.DropTopology('snap_order');
  RETURN NEXT;
END;
$$ LANGUAGE plpgsql;

SET enable_indexscan TO off;
SET enable_bitmapscan TO off;
SELECT 'edge heap order', * FROM pg_temp.check_snap_order(true, false);
SELECT 'reversed edge heap order', * FROM pg_temp.check_snap_order(true, true);
SELECT 'node heap order', * FROM pg_temp.check_snap_order(false, false);
SELECT 'reversed node heap order', * FROM pg_temp.check_snap_order(false, true);
RESET enable_indexscan;
RESET enable_bitmapscan;

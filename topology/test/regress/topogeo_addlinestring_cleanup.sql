SET client_min_messages TO WARNING;

-- Test coverage of the returned edge IDs immediately after each call. A valid
-- topology alone does not detect simplification exceeding the input tolerance.
CREATE FUNCTION pg_temp.check_cleanup(input_lines geometry[], tolerance float8)
RETURNS boolean LANGUAGE plpgsql AS $$
DECLARE
  input geometry;
  actual geometry;
  ids bigint[];
  allowed float8 := CASE WHEN tolerance = -1 THEN 1 ELSE tolerance END;
BEGIN
  PERFORM topology.CreateTopology('cleanup_tol', 0, 1);
  FOREACH input IN ARRAY input_lines LOOP
    SELECT array_agg(id) INTO ids
      FROM topology.TopoGeo_AddLineString('cleanup_tol', input, tolerance) AS id;
    IF EXISTS (SELECT FROM topology.ValidateTopology('cleanup_tol')) THEN
      RAISE EXCEPTION 'invalid topology after cleanup';
    END IF;
    IF ids IS NULL OR EXISTS (
      SELECT FROM unnest(ids) AS r(id)
      LEFT JOIN cleanup_tol.edge_data AS e ON e.edge_id = abs(r.id)
      WHERE e.edge_id IS NULL
    ) THEN
      RAISE EXCEPTION 'missing returned edge after cleanup';
    END IF;
    SELECT ST_UnaryUnion(ST_Collect(geom)) INTO actual
      FROM cleanup_tol.edge_data WHERE edge_id IN (SELECT abs(id) FROM unnest(ids) AS id);
    IF actual IS NULL OR ST_IsEmpty(actual) OR
      (allowed = 0 AND NOT ST_Equals(actual, input)) OR
      (allowed > 0 AND ST_HausdorffDistance(actual, input, 0.05) > allowed) THEN
      RAISE EXCEPTION 'cleanup exceeded tolerance';
    END IF;
  END LOOP;
  PERFORM topology.DropTopology('cleanup_tol');
  RETURN true;
END;
$$;

-- The former endpoint replacement dropped both intermediate vertices. The
-- distance from (-3,1) to the resulting line was sqrt(2), with tolerance 1.
SELECT 'upfront', pg_temp.check_cleanup(ARRAY[
  'LINESTRING(0.5 2.5,-2.5 1.5,-3 1,-2 2)'::geometry
], 1);
SELECT 'effective tolerance', pg_temp.check_cleanup(ARRAY[
  'LINESTRING(0.5 2.5,-2.5 1.5,-3 1,-2 2)'::geometry
], -1);
SELECT 'zero tolerance', pg_temp.check_cleanup(ARRAY[
  'LINESTRING(0.5 2.5,-2.5 1.5,-3 1,-2 2)'::geometry
], 0);

-- Cleanup before noding is within tolerance. Removing more vertices from the
-- snapped pieces afterward spent that tolerance again (over 1.00 and 1.18).
SELECT 'late cleanup 109', pg_temp.check_cleanup(ARRAY[
  'LINESTRING(-0.5 3,2.5 -1.5)'::geometry,
  'LINESTRING(1 -1,-1.5 2,-2 2.5,-1 3,-2.5 -3.5)'::geometry
], 1);
SELECT 'late cleanup 139', pg_temp.check_cleanup(ARRAY[
  'LINESTRING(0.5 -4,1 0)'::geometry,
  'LINESTRING(-2 0,0.5 3.5,1 4,1.5 -3,0 4,2 -4)'::geometry
], 1);

-- Nearby copies of a noded junction can project two ULPs apart on the input.
-- Their tolerance capsules still overlap. Declining this cleanup left a
-- fragile near-duplicate vertex and later raised "coincident node".
SELECT 'projected interval gap', pg_temp.check_cleanup(ARRAY[
  'LINESTRING(2 -1.49999999999999,-4 2.50000000000002,-3 -3.49999999999998,-1.5 2.99999999999998,-2 -1.5,-1.5 3,-1 -2.49999999999999)'::geometry
], 1e-9);

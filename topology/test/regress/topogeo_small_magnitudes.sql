-- Coordinates that can underflow in squared-distance and noding operations.
-- Keep each file's calls together and check the topology after every call.
BEGIN;
SET LOCAL client_min_messages = warning;

CREATE TEMP TABLE small_magnitude_results (
  file text, call integer, status text, validation_rows bigint,
  overlap_pairs bigint, nonsimple bigint, linework_ok boolean
);

CREATE FUNCTION pg_temp.check_small_magnitude(geom geometry, tol float8)
RETURNS TABLE (status text, validation_rows bigint, overlap_pairs bigint, nonsimple bigint, linework_ok boolean)
LANGUAGE plpgsql AS $$
DECLARE
  expected geometry;
  stored geometry;
  before_edges geometry;
BEGIN
  SELECT ST_Collect(e.geom ORDER BY e.edge_id) INTO before_edges FROM small_magnitude.edge_data e;
  BEGIN
    IF GeometryType(geom) = 'POLYGON' THEN
      PERFORM topology.TopoGeo_AddPolygon('small_magnitude', geom, tol);
      expected := ST_Boundary(geom);
    ELSE
      PERFORM topology.TopoGeo_AddLineString('small_magnitude', geom, tol);
      expected := ST_RemoveRepeatedPoints(geom, tol);
    END IF;
    status := 'loaded-valid';
  EXCEPTION WHEN internal_error THEN
    IF regexp_replace(SQLERRM, '^[[:alnum:]_]+: ', '') NOT IN (
      'SQL/MM Spatial exception - segment too small for topology noding',
      'SQL/MM Spatial exception - curve not simple'
    ) THEN
      RAISE;
    END IF;
    status := 'refused';
  END;

  SELECT count(*) INTO validation_rows
  FROM topology.ValidateTopology('small_magnitude');
  SELECT count(*) INTO overlap_pairs
  FROM small_magnitude.edge_data a
  JOIN small_magnitude.edge_data b ON a.edge_id < b.edge_id
  WHERE ST_Relate(a.geom, b.geom, '1********');
  SELECT count(*) INTO nonsimple FROM small_magnitude.edge_data e
  WHERE NOT ST_IsSimple(e.geom);

  SELECT ST_Collect(e.geom ORDER BY e.edge_id) INTO stored FROM small_magnitude.edge_data e;
  IF status = 'refused' THEN
    linework_ok := stored IS NOT DISTINCT FROM before_edges;
  ELSE
    expected := ST_Collect(before_edges, expected);
    -- A line wholly collapsed by caller tolerance may leave no edges.
    linework_ok := COALESCE(
      ST_Equals(stored, expected) OR ST_HausdorffDistance(stored, expected) <= tol,
      stored IS NULL AND tol > 0 AND ST_Length(expected) <= tol);
  END IF;
  IF validation_rows <> 0 OR overlap_pairs <> 0 OR nonsimple <> 0 OR linework_ok IS DISTINCT FROM true THEN
    status := 'invalid';
  END IF;
  RETURN NEXT;
END
$$;

DO $$
DECLARE
  c record;
  active_file text;
BEGIN
  FOR c IN SELECT * FROM (VALUES
  ('05', 1,
   'LINESTRING(-1000000 6.57e-322,-1000000 6.57e-322,1.3684555315672236e-48 3.16e-322,5 -8,3.4881366811887e-310 1.8030920779192146e-307,3.48601468539775e-310 2.0173423537481306e-307,3.48601468539775e-310 1.7948349678974105e-307,3.4881366811887e-310 1.7948349678974105e-307)'::geometry, 0
  ::float8),
  ('06', 1,
   'LINESTRING(21 1,6 6,7 7,0 1.4916681462400413e-154,0 5.315350785e-315,2.0793444e-317 3.4767310833286e-310,1.36271917201e-312 3.48516588708136e-310,1.363465186156e-312 0)'::geometry, 0::float8),
  ('07', 1,
   'LINESTRING(21 21,-21 10,2.081115e-317 5.31017013e-315,2.081115e-317 5.304989477e-315,2.0809887e-317 1.7800590868057611e-307,3.4877122820305e-310 0,0 0,0 0)'::geometry, 0::float8),
  ('08', 1,
   'POLYGON((0 0,5.31664595e-315 5.31664595e-315,10 10,0 10,0 0,5 5,1.4916681462401142e-154 6.406665904586014e-145,4.000125885009766 2,0 0))'::geometry, 0::float8),
  ('09', 1,
   'POLYGON((10 2.376364750006316e-212,2.7516420536594796e-135 2.7516420536595187e-135,0 2.7516420536594796e-135,0 0,1.79570413737339e-307 0,1.79570413737339e-307 1.788750781565555e-307,1.6653287159764835e-307 1.0000001601874828,0 0,10 2.376364750006316e-212))'::geometry, 0::float8),
  ('10', 1,
   'LINESTRING(0 0,2 2,0 1000000,6 -8,3.53968409489383e-310 0)'::geometry, 0::float8),
  ('11', 1,
   'LINESTRING(7.083e-320 0,0 0,7.083e-320 0)'::geometry, 9.9999999999999995e-07::float8),
  ('11', 2,
   'LINESTRING(0 0,0 0,3.484317088765e-310 0,3.48092189549943e-310 1.301380231e-314,0 0)'::geometry, 0::float8),
  ('12', 1,
   'POLYGON((4 8.08634922390439e-174,2.1059615815401194e-230 2.7516420536594796e-135,4.383618698016806e-193 3.16e-322,0 1.788750781565555e-307,3.484317088765e-310 0,0 0,4 8.08634922390439e-174))'::geometry, 0::float8),
  ('13', 1,
   'LINESTRING(3.48092189549943e-310 1.79570413737339e-307,3.4809218954993e-310 1.7957041373733887e-307,0 5.000000000000042,0 0,0 0)'::geometry, 0::float8),
  ('14', 1,
   'LINESTRING(8.362042021788841e-298 6.136366854481557e-92,5.3218266e-315 5.43230922487e-312,9.035060204e-315 5.304989477e-315,2.7056898119447857e-305 1.361725134065e-312,3.4787476787183e-310 0,0 0,0 0,0 0)'::geometry, 0::float8),
  ('15', 1,
   'LINESTRING(3 1.2882297539194267e-231,2.37636445786895e-212 2.3763644578689835e-212,3.785766995733679e-270 4.383618698016868e-193,0 2.3763644578689835e-212)'::geometry, 0::float8),
  ('16', 1,
   'LINESTRING(1.358077306376e-312 1.090714125602e-311,1.358077306376e-312 1.0907141256007e-311,1.788750781565555e-307 0,0 0,0 0,0 0,0 0)'::geometry, 0::float8),
  ('17', 1,
   'LINESTRING(832709.937 816560.25,832705.813 816470.25,8.544228908642226e-284 1000000,-1000000 1.909309929172762e-307,9.110979524684884e-44 1.9093098744783206e-307,-1000000 1.9093092925740246e-307,-1000000 819265.7062968749)'::geometry, 0::float8),
  ('17', 2,
   'LINESTRING(1000000 -1000000,832661.938 -1000000,0 0,0 0)'::geometry, 0::float8),
  ('18', 1,
   'LINESTRING(9.734698130969006e-309 3.165152362990245e-294,8.095e-320 1.7800590868057611e-307,3.4766779039175e-310 0,0 0,0 0)'::geometry, 0::float8),
  ('19', 1,
   'LINESTRING(3.4766779039175e-310 1.35807730622e-312,3.4766779039175e-310 1.35807730622e-312,3.4766779039174e-310 1.358077306203e-312,3.4766779039175e-310 1.35807730622e-312,2.0099544132023e-310 4.0797654e-317,0 1.0609978955e-313)'::geometry, 0::float8),
  ('20', 1,
   'POLYGON((10 5,10 10,0 2.751642053659486e-135,0 8.095e-320,1.79570413737339e-307 0,5.562956261729247e-308 1.788750781565555e-307,1.303754213969063e-309 1.7765826177858043e-307,1.7800590868057611e-307 1.7765824089018436e-307,10 5))'::geometry, 0::float8),
  ('21', 1,
   'POLYGON((620 0,-1000000 5.3075798e-315,0 5.347628687e-315,1.7800590872497593e-307 620,620 0))'::geometry, 0::float8),
  ('21', 2,
   'LINESTRING(0 0,0 0)'::geometry, 0::float8)
  ) AS cases(file, call, geom, tol) ORDER BY file, call
  LOOP
    IF active_file IS DISTINCT FROM c.file THEN
      IF active_file IS NOT NULL THEN
        PERFORM topology.DropTopology('small_magnitude');
      END IF;
      PERFORM topology.CreateTopology('small_magnitude', 0, 0);
      active_file := c.file;
    END IF;
    INSERT INTO small_magnitude_results
    SELECT c.file, c.call, r.* FROM pg_temp.check_small_magnitude(c.geom, c.tol) r;
  END LOOP;
END
$$;
SELECT * FROM small_magnitude_results ORDER BY file, call;
ROLLBACK;

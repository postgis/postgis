-- Loader inputs that TopoGeo_AddLineString must accept.
--
-- Every case loads valid lines one by one and prints
--   name|loaded|valid|linework
-- loaded:   every call returned without an exception
-- valid:    ValidateTopology reports no error
-- linework: the union of the resulting edges stays within the stated
--           distance of the noded union of the inputs
-- A refused load prints the exception text instead, so the message is
-- visible in the regression diff.

SET client_min_messages TO WARNING;

CREATE FUNCTION pg_temp.load_check(
  toponame text, lines geometry[], tol float8, maxdist float8)
RETURNS text AS $$
DECLARE
  line geometry;
  nerrors bigint;
  dist float8;
  res text;
BEGIN
  PERFORM topology.CreateTopology(toponame, ST_SRID(lines[1]));
  BEGIN
    FOREACH line IN ARRAY lines LOOP
      PERFORM topology.TopoGeo_AddLineString(toponame, line, tol);
    END LOOP;
    SELECT count(*) INTO nerrors FROM topology.ValidateTopology(toponame);
    EXECUTE format(
      'SELECT ST_HausdorffDistance(ST_UnaryUnion(ST_Collect(geom)), $1) FROM %I.edge_data',
      toponame)
      INTO dist USING ST_Node(ST_UnaryUnion(ST_Collect(lines)));
    res := format('%s|t|%s|%s', toponame, nerrors = 0, COALESCE(dist <= maxdist, false));
  EXCEPTION WHEN OTHERS THEN
    res := format('%s|%s', toponame, SQLERRM);
  END;
  PERFORM topology.DropTopology(toponame);
  RETURN res;
END;
$$ LANGUAGE plpgsql;

-- 1. A single self-crossing line into an empty topology.  After noding, the
-- late removal of vertices closer than the tolerance replaces (0 0),(1 0),
-- (1 10) by (0 0),(1 10), which crosses a component inserted before.
SELECT pg_temp.load_check('late_cleanup', ARRAY[
  'LINESTRING(0.7 5,-10 0,1 0,1 10,-1 10,1 -10)'::geometry], 1, 1);
SELECT pg_temp.load_check('late_cleanup_reversed', ARRAY[
  'LINESTRING(1 -10,-1 10,1 10,1 0,-10 0,0.7 5)'::geometry], 1, 1);

-- 2. Tolerance 0.  Projecting the end of the last line onto the first edge
-- makes it cross the second edge; that crossing is repaired once, the repair
-- moves an endpoint again, and the new crossing with the tiny third edge is
-- not repaired.  Endpoint repair moves vertices by about 1e-13.
SELECT pg_temp.load_check('second_resplit', ARRAY[
  'LINESTRING(10.9 60,11.1 60)'::geometry,
  'LINESTRING(9.9 60.5,10.00000000000002 60.5)',
  'LINESTRING(9.500000000000005 60.75,9.500000000000016 60.75)',
  'LINESTRING(9 61,11 60.0000000000001)'], 0, 1e-12);

-- 3. Tolerance 0.  The second line is simple; projecting its end onto the
-- first edge makes it self-crossing, and only the first of the re-noded
-- components is kept.
SELECT pg_temp.load_check('components_dropped', ARRAY[
  'LINESTRING(90 100,110 100)'::geometry,
  'LINESTRING(99 101,99 100.00000000000001,101 100.00000000000001,101 102,98 102.5,100 100.00000000000003)'],
  0, 1e-12);

-- 4. #5931, error_log_03.sql reduced to three calls.  Two edges are snapped
-- to the same new node; the swept-motion check treats the other snapped edge
-- as stationary and refuses the move.
SELECT pg_temp.load_check('cosnap_sweep', ARRAY[
  '0102000020A210000007000000333D0E581C7125403FE2457042D54D40DD85E3F01C7125400C95E74341D54D404BC868F81C7125409A3C62D740D54D40FE9830521C712540E658C64840D54D40BD8CDBE91A7125409C3A7CE33FD54D40D184313D18712540E51C568E3FD54D400F25641B13712540840548443FD54D40'::geometry,
  '0102000020A2100000020000003A81E4F01C712540C4A8E54341D54D40333D0E581C7125403FE2457042D54D40',
  '0102000020A21000001C000000FA6732A80871254036FF1E253FD54D40703B276B067125400248771F3FD54D40F7E3819C04712540685F45293FD54D408826492203712540EEBF12383FD54D40CE135B5C027125403974924E3FD54D406F31BAA8017125408D3E49A13FD54D40C6C9752A047125401930FFF540D54D40562D08B9067125401B679D1A43D54D4044FE694D08712540C500DF7344D54D4068068E7408712540C77ABB1545D54D400F20CFB60A712540A46004A945D54D40DFA821010D7125401EAC6CEF45D54D4044C0730E107125407AFA061146D54D40F8C8DF1B1271254046A8D61646D54D40DD9710C01471254062DA900846D54D40CD14CAF5167125403BF372CD45D54D40AAE70DB118712540297C288245D54D4092F515B019712540FD1C63EB44D54D407F6C61441B7125407E18F9C443D54D409A5A0A581C7125407F7A447042D54D403F9CE9F01C712540C9A0E54341D54D4037C572F81C712540E37C60D740D54D4072F931521C712540DEC0C44840D54D40B83DDFE91A7125403A847BE33FD54D404DEC363D18712540B433548E3FD54D40E0E7601B137125404CB247443FD54D4096113AD30A71254053F3142A3FD54D40FA6732A80871254036FF1E253FD54D40'],
  0, 1e-12);

-- 5. A refused edge must be reported at a forbidden intersection.  The new
-- edge legally shares node (0 0) with the ring and crosses it at (-10 2.5),
-- (-10 5) and (10 5).
SELECT topology.CreateTopology('error_location') > 0;
SELECT topology.ST_AddIsoNode('error_location', NULL, 'POINT(0 0)') > 0;
SELECT topology.ST_AddIsoNode('error_location', NULL, 'POINT(20 5)') > 0;
SELECT topology.ST_AddEdgeModFace('error_location', 1, 1,
  'LINESTRING(0 0,10 0,10 10,-10 10,-10 0,0 0)') > 0;
DO $$
DECLARE
  reported geometry;
BEGIN
  PERFORM topology.ST_AddEdgeModFace('error_location', 1, 2,
    'LINESTRING(0 0,-20 5,20 5)');
  RAISE WARNING 'error_location|edge was accepted';
EXCEPTION WHEN OTHERS THEN
  reported := substring(SQLERRM FROM E'POINT\\([^)]*\\)')::geometry;
  RAISE WARNING 'error_location|at shared node: %|at a forbidden crossing: %',
    ST_Equals(reported, 'POINT(0 0)'),
    COALESCE(ST_DWithin(reported,
      'MULTIPOINT((-10 2.5),(-10 5),(10 5))'::geometry, 1e-9), false);
END;
$$ LANGUAGE plpgsql;
SELECT topology.DropTopology('error_location') IS NOT NULL;

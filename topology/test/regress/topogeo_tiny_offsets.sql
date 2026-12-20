-- Tiny offsets can be distinct doubles while geometry predicates cannot
-- consistently resolve their crossings. Every accepted call must leave
-- a valid topology and preserve the input within its tolerance.
SET client_min_messages TO WARNING;

CREATE FUNCTION pg_temp.check_tiny_offsets(case_id integer, inputs geometry[], tolerances double precision[],
                                          optional_refusal integer DEFAULT NULL)
RETURNS text LANGUAGE plpgsql AS $$
DECLARE
  call_no integer;
  input geometry;
  tol double precision;
  ids bigint[];
  actual geometry;
  expected geometry;
  validation_error text;
  refusals integer[] := '{}';
  coverage_error integer;
BEGIN
  PERFORM topology.CreateTopology('tiny_offsets', 0, 0);
  FOR call_no IN 1 .. cardinality(inputs) LOOP
    input := inputs[call_no];
    tol := tolerances[call_no];
    ids := NULL;
    BEGIN
      CASE GeometryType(input)
      WHEN 'LINESTRING' THEN
        SELECT array_agg(abs(id)) INTO ids
        FROM topology.TopoGeo_AddLineString('tiny_offsets', input, tol) id;
      WHEN 'POLYGON' THEN
        SELECT array_agg(id) INTO ids
        FROM topology.TopoGeo_AddPolygon('tiny_offsets', input, tol) id;
      WHEN 'POINT' THEN
        ids := ARRAY[topology.TopoGeo_AddPoint('tiny_offsets', input, tol)];
      END CASE;
    EXCEPTION WHEN OTHERS THEN
      IF SQLERRM !~ '^[[:alnum:]_]+: SQL/MM Spatial exception - ' THEN
        RAISE;
      END IF;
      refusals := array_append(refusals, call_no);
    END;

    SELECT error INTO validation_error FROM topology.ValidateTopology('tiny_offsets') LIMIT 1;
    IF FOUND THEN
      RAISE EXCEPTION 'case %, call %: %', case_id, call_no, validation_error;
    END IF;

    IF call_no = ANY (refusals) THEN
      CONTINUE;
    END IF;

    -- Allow rounding at the input coordinate scale even at zero tolerance.
    tol := greatest(tol, 3.6e-15 * greatest(abs(ST_XMin(input)), abs(ST_XMax(input)),
                                           abs(ST_YMin(input)), abs(ST_YMax(input))));
    CASE GeometryType(input)
    WHEN 'LINESTRING' THEN
      SELECT ST_Collect(geom) INTO actual FROM tiny_offsets.edge_data WHERE edge_id = ANY (ids);
      expected := input;
      IF actual IS NULL THEN
        -- A whole component may collapse to a point within the snap tolerance.
        SELECT geom INTO actual FROM tiny_offsets.node ORDER BY geom <-> ST_StartPoint(input) LIMIT 1;
      END IF;
    WHEN 'POLYGON' THEN
      -- Compare the stored face boundaries without overlaying these slivers.
      SELECT ST_Collect(ST_Boundary(topology.ST_GetFaceGeometry('tiny_offsets', id)))
      INTO actual FROM unnest(ids) id WHERE id > 0;
      expected := ST_Boundary(input);
    WHEN 'POINT' THEN
      SELECT geom INTO actual FROM tiny_offsets.node WHERE node_id = ids[1];
      expected := input;
    END CASE;

    IF (ST_Equals(actual, expected) OR
        ST_HausdorffDistance(actual, expected, 0.05) <= tol) IS NOT TRUE THEN
      coverage_error := coalesce(coverage_error, call_no);
    END IF;
  END LOOP;

  IF coverage_error IS NOT NULL THEN
    RAISE EXCEPTION 'case %, call %: returned primitives do not cover the input', case_id, coverage_error;
  END IF;
  PERFORM topology.DropTopology('tiny_offsets');
  RETURN format('%s|%s|0', case_id,
                CASE WHEN optional_refusal IS NOT NULL AND
                          (cardinality(refusals) = 0 OR refusals = ARRAY[optional_refusal])
                     THEN 'checked-allowed-outcome'
                     WHEN cardinality(refusals) = 0 THEN 'loaded-valid'
                     ELSE 'refused ' || array_to_string(refusals, ',') END);
END
$$;

SELECT pg_temp.check_tiny_offsets(22, ARRAY[
  'LINESTRING(8 30,0 0,16 38,3 38,0 0,15.999999999999995 37.99999999999998,1000000 1.5050666357670298e-76,7 -2)'::geometry,
  'LINESTRING(15.99999999999999 37.99999999999996,0 0,0 0,0 0,0 0)'::geometry
], ARRAY[0.5, 0]::double precision[]);

SELECT pg_temp.check_tiny_offsets(23, ARRAY[
  'POLYGON((-6 -6,2.2141336379662744e-52 -1.5150185813859174e-100,-6 -6.000000000000003,0 0,0 0,0 0,-6 -6))'::geometry
], ARRAY[0]::double precision[]);

SELECT pg_temp.check_tiny_offsets(24, ARRAY[
  'POLYGON((1 1,1 1,1 -8,0 -1.182372902793617e-59,1 1,1 1,1 1))'::geometry,
  'POLYGON((1 1,1 -8,0 0,0 0,0 0,0 0,1 1))'::geometry
], ARRAY[0.5, 0]::double precision[]);

-- Depending on GEOS, call 2 can load or raise a SQL/MM refusal for these
-- near-coincident segments. Both paths must pass validation; a successful
-- load must also pass coverage. Only this call's existing refusal class
-- is optional; refusals from other calls still change the expected result.
SELECT pg_temp.check_tiny_offsets(25, ARRAY[
  'LINESTRING(1000000 1000000,0 0,1000000 1000000,4.953914556990823e-50 4.953914556990821e-50,999999.9999999997 1000000.0000000002)'::geometry,
  'LINESTRING(4.953914556990823e-50 4.953914556990821e-50,4.953914556990823e-50 4.953914556990821e-50,1000000 1000000,4.953914556990823e-50 4.953914556990821e-50,4.95391455699082e-50 4.953914556990818e-50)'::geometry
], ARRAY[1, 0]::double precision[], 2);

SELECT pg_temp.check_tiny_offsets(27, ARRAY[
  'LINESTRING(-8 -8,-8 -8,-8.000000000000005 -8.000000000000005,0 0,-8 -8)'::geometry,
  'LINESTRING(0 0,1000000 1.0609314694568413e-70,-7.999999999999997 -8.000000000000002,7 7,-7 -1)'::geometry
], ARRAY[9.9999999999999995e-07, 9.9999999999999995e-07]::double precision[]);

SELECT pg_temp.check_tiny_offsets(30, ARRAY[
  'LINESTRING(-5.999999999999999 -5.999999999999999,-6 -6,-6 -6,-6 -6,1.398043286095289e-76 1.3980432860952904e-76)'::geometry,
  'POINT(-6 -6)'::geometry
], ARRAY[3.3804784849680281e-57, 0]::double precision[]);

SELECT pg_temp.check_tiny_offsets(31, ARRAY[
  'LINESTRING(-8 -8,0 4.95391455699059e-56,0 4.95391455699059e-56,0 4.953914556990591e-56,-8.000000000000005 -8.000000000000005)'::geometry,
  'LINESTRING(0 0,0 4.953914556990591e-56)'::geometry
], ARRAY[0, 9.9999999999999995e-07]::double precision[]);

-- Depending on GEOS (e.g. GEOS 3.12), call 2 can load or raise a SQL/MM
-- refusal for these near-coincident segments. Both paths must pass
-- validation; a successful load must also pass coverage.
SELECT pg_temp.check_tiny_offsets(35, ARRAY[
  'LINESTRING(-3.9880952509864464e-16 -3.9880952570848757e-16,-3.988095250986445e-16 -3.988095257084874e-16)'::geometry,
  'POLYGON((-3.988095250986445e-16 -3.988095257084874e-16,-6.999999999999997 -6.999999999999995,-3.988095250986445e-16 -3.988095257084874e-16,-6.999999999999992 -6.999999999999992,-7.000000000000003 -7.000000000000003,0 0,0 0,0 0,-3.988095250986445e-16 -3.988095257084874e-16))'::geometry
], ARRAY[3.9880952570848757e-16, 0]::double precision[], 2);

SELECT pg_temp.check_tiny_offsets(38, ARRAY[
  'LINESTRING(-8 -8,-8 -8,-8.000000000000002 -8.000000000000002,-7.999999999999997 -7.999999999999997)'::geometry,
  'LINESTRING(1.398043286095289e-76 5.644686760452877e-38,5.393661234576249e-62 4.66784232007914e-62,-8.000000000000007 -8.000000000000007,0 0,0 0,0 0,0 0,0 0)'::geometry
], ARRAY[1.3980432860952889e-76, 0]::double precision[]);

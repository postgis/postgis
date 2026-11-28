-- Speculative edge projection must defer a crossing to the normal overlay.
-- Keep the strict point loader's refusal, valid topology, live result IDs,
-- complete TopoGeometry membership, and deterministic projection choices.
SET client_min_messages TO WARNING;

CREATE FUNCTION pg_temp.preoverlay_state() RETURNS jsonb AS $$
BEGIN
  RETURN (SELECT jsonb_build_array(
    (SELECT jsonb_agg(n ORDER BY node_id) FROM preoverlay_case.node AS n),
    (SELECT jsonb_agg(e ORDER BY edge_id) FROM preoverlay_case.edge_data AS e),
    (SELECT jsonb_agg(f ORDER BY face_id) FROM preoverlay_case.face AS f),
    (SELECT jsonb_agg(r ORDER BY layer_id, topogeo_id, element_id, element_type)
       FROM preoverlay_case.relation AS r)));
END;
$$ LANGUAGE plpgsql;

CREATE FUNCTION pg_temp.preoverlay_case(name text, lines geometry[], check_point boolean DEFAULT true)
RETURNS TABLE(test text, result text, valid boolean, live boolean,
              complete boolean, point_rejected boolean) AS $$
DECLARE
  line geometry;
  ids bigint[];
  layer integer;
  before_point jsonb;
  stored geometry;
  feature geometry;
BEGIN
  test := name;
  result := 'accepted';
  live := true;
  point_rejected := false;
  PERFORM topology.CreateTopology('preoverlay_case', 0, 1);
  CREATE TABLE preoverlay_case.features (original geometry);
  layer := topology.AddTopoGeometryColumn(
    'preoverlay_case', 'preoverlay_case', 'features', 'tg', 'LINE');
  BEGIN
    FOREACH line IN ARRAY lines LOOP
      SELECT array_agg(id) INTO ids
      FROM topology.TopoGeo_AddLineString('preoverlay_case', line, 1) AS id;
      live := live AND cardinality(ids) > 0 AND NOT EXISTS (
        SELECT FROM unnest(ids) AS id
        LEFT JOIN preoverlay_case.edge_data AS e ON e.edge_id = abs(id)
        WHERE e.edge_id IS NULL);
      INSERT INTO preoverlay_case.features VALUES (
        line, topology.CreateTopoGeom('preoverlay_case', 2, layer,
          (SELECT array_agg(DISTINCT ARRAY[abs(id), 2])::topology.TopoElementArray FROM unnest(ids) AS id)));
      IF check_point AND line = lines[1] THEN
        before_point := pg_temp.preoverlay_state();
        BEGIN
          PERFORM topology.TopoGeo_AddPoint('preoverlay_case', ST_PointN(lines[2], 2), 1);
        EXCEPTION WHEN OTHERS THEN
          point_rejected := SQLERRM ~ '^[[:alnum:]_]+: SQL/MM Spatial exception - non-boundary intersection with edge '
                    AND pg_temp.preoverlay_state() = before_point;
        END;
      END IF;
      IF EXISTS (SELECT FROM topology.ValidateTopology('preoverlay_case')) THEN
        RAISE EXCEPTION 'invalid topology after loading %', ST_AsText(line);
      END IF;
    END LOOP;
  EXCEPTION WHEN OTHERS THEN
    result := SQLERRM;
  END;
  valid := NOT EXISTS (SELECT FROM topology.ValidateTopology('preoverlay_case'));
  SELECT ST_UnaryUnion(ST_Collect(geom)) INTO stored FROM preoverlay_case.edge_data;
  SELECT ST_UnaryUnion(ST_Collect(tg::geometry)) INTO feature FROM preoverlay_case.features;
  complete := ST_Equals(stored, feature);
  live := live AND NOT EXISTS (
    SELECT FROM preoverlay_case.relation AS r
    LEFT JOIN preoverlay_case.edge_data AS e ON e.edge_id = abs(r.element_id)
    WHERE r.element_type = 2 AND e.edge_id IS NULL);
  PERFORM topology.DropTopology('preoverlay_case');
  RETURN NEXT;
END;
$$ LANGUAGE plpgsql;

-- On seed 61, accurate nearer-endpoint fma() projection clears edge 28 with a
-- valid topology; seed 295 still exercises the strict TopoGeo_AddPoint refusal.
CREATE TEMP VIEW preoverlay_seeds AS
SELECT * FROM (VALUES
  (61, ARRAY[
  'LINESTRING(-0.49999999999999 2.5,3 0,-2.50000000000002 -1,1 1.5,0.5 -3.5,4 0.5,-4.00000000000001 4,4.00000000000001 -2,-0.49999999999998 -3,-1.00000000000002 1,1.99999999999998 2,-0.49999999999998 2)'::geometry,
  'LINESTRING(4 3,3.5 1.50000000000002,-1.5 -2.49999999999999)'::geometry]),
  (295, ARRAY[
  'LINESTRING(1 -4,2.00000000000001 -4,-3.50000000000001 -1,4.00000000000002 1.5,-0.49999999999998 -2.5,2.00000000000001 1)'::geometry,
  'LINESTRING(-3.5 -2.50000000000002,-3 2e-14,-3.5 3.49999999999998)'::geometry])
) AS seeds(seed, lines);

SELECT c.* FROM preoverlay_seeds AS s
CROSS JOIN LATERAL pg_temp.preoverlay_case(format('seed %s', s.seed), s.lines) AS c
ORDER BY s.seed;

-- Exercise both load orders and both directions of each line. The strict
-- point refusal above is specific to the original order and direction.
SELECT c.test, c.result, c.valid, c.live, c.complete
FROM preoverlay_seeds AS s
CROSS JOIN generate_series(0, 7) AS v(mask)
CROSS JOIN LATERAL (
  SELECT CASE WHEN (mask & 1) = 0 THEN lines[1] ELSE ST_Reverse(lines[1]) END AS a,
         CASE WHEN (mask & 2) = 0 THEN lines[2] ELSE ST_Reverse(lines[2]) END AS b
) AS directed
CROSS JOIN LATERAL pg_temp.preoverlay_case(
  format('seed %s variant %s', s.seed, mask),
  CASE WHEN (mask & 4) = 0 THEN ARRAY[a, b] ELSE ARRAY[b, a] END, false) AS c
ORDER BY s.seed, mask;

-- With automatic tolerance, equidistant edge interiors use edge ID to break
-- ties. Updating an edge changes its physical scan order but not the result.
CREATE FUNCTION pg_temp.projection_order(reorder boolean, reverse_input boolean)
RETURNS TABLE(test text, selected boolean, valid boolean) AS $$
DECLARE
  line geometry := 'LINESTRING(-2 0,2 0)';
  ids bigint[];
  projected geometry;
BEGIN
  test := format('projection order %s %s', reorder, reverse_input);
  PERFORM topology.CreateTopology('projection_order', 0, 1);
  PERFORM topology.TopoGeo_AddLineString('projection_order', 'LINESTRING(-10 0.75,10 0.75)', 0);
  PERFORM topology.TopoGeo_AddLineString('projection_order', 'LINESTRING(-10 -0.75,10 -0.75)', 0);
  IF reorder THEN
    UPDATE projection_order.edge_data SET geom = geom WHERE edge_id = 1;
  END IF;
  IF reverse_input THEN
    line := ST_Reverse(line);
  END IF;
  SELECT array_agg(id) INTO ids FROM topology.TopoGeo_AddLineString('projection_order', line) AS id;
  SELECT ST_UnaryUnion(ST_Collect(e.geom)) INTO projected
  FROM projection_order.edge_data AS e WHERE e.edge_id IN (SELECT abs(id) FROM unnest(ids) AS id);
  selected := ST_Equals(projected, 'LINESTRING(-2 0.75,2 0.75)'::geometry);
  valid := NOT EXISTS (SELECT FROM topology.ValidateTopology('projection_order'));
  PERFORM topology.DropTopology('projection_order');
  RETURN NEXT;
END;
$$ LANGUAGE plpgsql;

SET enable_indexscan TO OFF;
SET enable_bitmapscan TO OFF;
SELECT p.* FROM (VALUES (false, false), (true, false), (false, true), (true, true))
  AS variants(reorder, reverse_input),
  LATERAL pg_temp.projection_order(reorder, reverse_input) AS p;
RESET enable_indexscan;
RESET enable_bitmapscan;

-- A second target can be close to a segment already bent by a first
-- target, but outside the caller's tolerance corridor. Decline the whole
-- trial snap and retain the input for exact overlay.
CREATE FUNCTION pg_temp.snap_chain(automatic boolean, reverse_input boolean)
RETURNS TABLE(test text, valid boolean, live boolean, bounded boolean, old_intact boolean) AS $$
DECLARE
  line geometry := 'LINESTRING(0 0,2 0)';
  nearby geometry := 'LINESTRING(1 0.4,1.1 0.6)';
  ids bigint[];
  actual geometry;
BEGIN
  test := format('snap chain %s %s', automatic, reverse_input);
  PERFORM topology.CreateTopology('snap_chain', 0, 0.5);
  PERFORM topology.TopoGeo_AddLineString('snap_chain', nearby, 1e-9);
  IF reverse_input THEN
    line := ST_Reverse(line);
  END IF;
  IF automatic THEN
    SELECT array_agg(id) INTO ids FROM topology.TopoGeo_AddLineString('snap_chain', line) AS id;
  ELSE
    SELECT array_agg(id) INTO ids FROM topology.TopoGeo_AddLineString('snap_chain', line, 0.5) AS id;
  END IF;
  SELECT ST_UnaryUnion(ST_Collect(e.geom)), count(*) = cardinality(ids) AND count(*) > 0
    INTO actual, live
  FROM snap_chain.edge_data e WHERE e.edge_id IN (SELECT abs(id) FROM unnest(ids) AS id);
  valid := NOT EXISTS (SELECT FROM topology.ValidateTopology('snap_chain'));
  bounded := ST_HausdorffDistance(actual, line, 0.1) <= 0.5;
  old_intact := (SELECT ST_Equals(geom, nearby) FROM snap_chain.edge_data WHERE edge_id = 1);
  PERFORM topology.DropTopology('snap_chain');
  RETURN NEXT;
END;
$$ LANGUAGE plpgsql;

SELECT c.* FROM (VALUES (false, false), (false, true), (true, false), (true, true))
  AS variants(automatic, reverse_input),
  LATERAL pg_temp.snap_chain(automatic, reverse_input) AS c;

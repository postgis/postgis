BEGIN;
SET LOCAL client_min_messages = warning;


CREATE FUNCTION pg_temp.add_caller_ring(
  label text, ring geometry, tol double precision,
  seeds geometry[] DEFAULT '{}', points geometry[] DEFAULT '{}'
) RETURNS TABLE (name text, result text, valid boolean, faces bigint, covered boolean)
LANGUAGE plpgsql AS $$
DECLARE
  seed geometry;
  ids bigint[];
  returned geometry;
  stored geometry;
  target geometry;
  -- A tolerance of zero still permits floating-point intersection roundoff.
  delta double precision := greatest(tol, 1e-12);
BEGIN
  name := label;
  IF NOT ST_IsClosed(ring) THEN
    ring := ST_AddPoint(ring, ST_StartPoint(ring));
  END IF;
  PERFORM topology.CreateTopology('caller_ring');
  FOREACH seed IN ARRAY seeds LOOP
    PERFORM topology.TopoGeo_AddLineString('caller_ring', seed, 0);
  END LOOP;
  FOREACH seed IN ARRAY points LOOP
    PERFORM topology.ST_AddIsoNode('caller_ring', 0, seed);
  END LOOP;
  SELECT array_agg(f) INTO ids
  FROM topology.TopoGeo_AddPolygon('caller_ring', ST_MakePolygon(ring), tol) AS f;
  result := 'returned ' || coalesce(cardinality(ids), 0);
  SELECT ST_UnaryUnion(ST_Collect(topology.ST_GetFaceGeometry('caller_ring', f)))
  INTO returned FROM unnest(ids) AS f;
  SELECT ST_UnaryUnion(ST_Collect(geom)) INTO stored FROM caller_ring.edge_data;
  target := ST_UnaryUnion(ST_Collect(ring || seeds));
  covered := coalesce(
    ST_HausdorffDistance(stored, target) <= delta
    AND ST_HausdorffDistance(ST_Boundary(returned), ring) <= delta,
    false
  );
  SELECT NOT EXISTS (SELECT FROM topology.ValidateTopology('caller_ring')) INTO valid;
  SELECT count(*) INTO faces FROM caller_ring.face WHERE face_id > 0;
  PERFORM topology.DropTopology('caller_ring');
  RETURN NEXT;
END;
$$;


-- A newly noded crossing must stay distinct from the nearby endpoint.
SELECT * FROM pg_temp.add_caller_ring('cycle_2',
  'LINESTRING(1.66666666666667 -3.333333333333336,3.5 -3.00000000000001,3.3999999999999946 -2.649999999999991)', 0,
  ARRAY['LINESTRING(1.66666666666667 -3.333333333333336,3 -4,1.3333333333333197 -3.16666666666666)'::geometry]);

-- Close the original two-point line by routing through a third vertex.
SELECT * FROM pg_temp.add_caller_ring('late_resplit',
  'LINESTRING(9 61,11 60.0000000000001,12 63)', 0,
  ARRAY['LINESTRING(10.9 60,11.1 60)'::geometry,
        'LINESTRING(9.9 60.5,10.00000000000002 60.5)'::geometry,
        'LINESTRING(9.500000000000005 60.75,9.500000000000016 60.75)'::geometry]);

-- Endpoint repair can introduce an intersection inside a simple ring.
SELECT * FROM pg_temp.add_caller_ring('late_components',
  'LINESTRING(99 101,99 100.00000000000001,101 100.00000000000001,101 102,98 102.5,100 100.00000000000003)', 0,
  ARRAY['LINESTRING(90 100,110 100)'::geometry]);

-- The returned faces cover the same area under either ring winding.
SELECT * FROM pg_temp.add_caller_ring('orient_open', 'LINESTRING(0 0,5 2,10 0)', 0.5);
SELECT * FROM pg_temp.add_caller_ring('orient_rev', 'LINESTRING(10 0,5 2,0 0)', 0.5);
SELECT * FROM pg_temp.add_caller_ring('orient_ccw', 'LINESTRING(20 0,30 0,30 10,20 10,20 0)', 0.5);
SELECT * FROM pg_temp.add_caller_ring('orient_cw', 'LINESTRING(20 0,20 10,30 10,30 0,20 0)', 0.5);
SELECT * FROM pg_temp.add_caller_ring('orient_tol0_ccw', 'LINESTRING(40 0,50 0,50 10,40 10,40 0)', 0);
SELECT * FROM pg_temp.add_caller_ring('orient_tol0_cw', 'LINESTRING(40 0,40 10,50 10,50 0,40 0)', 0);

-- Preserve the nearby crossing when adding the polygon ring.
SELECT * FROM pg_temp.add_caller_ring('ulp_cross',
  'LINESTRING(10 10.01,10 11,9 11)', 0.05,
  ARRAY['LINESTRING(9 10,11 10.000000000000002)'::geometry, 'LINESTRING(10 9,10 10)'::geometry]);
SELECT * FROM pg_temp.add_caller_ring('zero_new_edges',
  'LINESTRING(10 10.01,10 11,9 11)', 0.05,
  ARRAY['LINESTRING(9 10,10 10)'::geometry,
        'LINESTRING(9 10,11 10.000000000000002)'::geometry, 'LINESTRING(10 9,10 10)'::geometry]);

-- The ring follows part of an existing edge, including a noded contact.
SELECT * FROM pg_temp.add_caller_ring('noface_middle',
  'LINESTRING(-4 0,1 1e-15,6 0,6 5,-4 5)', 0,
  ARRAY['LINESTRING(-4 0,-4 -5,1 -5,6 -5,6 0,6 5,-4 5,-4 0)'::geometry,
        'LINESTRING(1 -5,1 0)'::geometry]);

-- The hole's corners fall in the interiors of two existing edges.
DO $$
BEGIN
  PERFORM topology.CreateTopology('caller_hole');
  PERFORM topology.TopoGeo_AddLineString('caller_hole', 'LINESTRING(0 3,10 3)', 0);
  PERFORM topology.TopoGeo_AddLineString('caller_hole', 'LINESTRING(0 7,10 7)', 0);
END;
$$;
CREATE TEMP TABLE hole_faces AS
SELECT f FROM topology.TopoGeo_AddPolygon('caller_hole',
  'POLYGON((0 0,10 0,10 10,0 10,0 0),(3 3,3 7,7 7,7 3,3 3))', 0) AS f;
SELECT 'hole_on_edges', 'returned ' || (SELECT count(*) FROM hole_faces),
       NOT EXISTS (SELECT FROM topology.ValidateTopology('caller_hole')),
       (SELECT count(*) FROM caller_hole.face WHERE face_id > 0),
       ST_Equals(
         (SELECT ST_UnaryUnion(ST_Collect(topology.ST_GetFaceGeometry('caller_hole', f)))
          FROM hole_faces),
         'POLYGON((0 0,10 0,10 10,0 10,0 0),(3 3,3 7,7 7,7 3,3 3))')
       AND ST_Equals(
         (SELECT ST_UnaryUnion(ST_Collect(geom)) FROM caller_hole.edge_data),
         'MULTILINESTRING((0 0,10 0,10 10,0 10,0 0),(0 3,10 3),(0 7,10 7),(3 3,3 7),(7 3,7 7))');

-- Force a failure specifically while adding the hole. The trigger first
-- checks that the shell was added, so a failure on the first ring can't pass.
DO $$
BEGIN
  PERFORM topology.CreateTopology('caller_atomic');
END;
$$;
CREATE FUNCTION pg_temp.reject_hole() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
  IF EXISTS (SELECT FROM caller_atomic.edge_data
             WHERE ST_Equals(geom, 'LINESTRING(0 0,10 0,10 10,0 10,0 0)'))
     AND ST_CoveredBy(NEW.geom, ST_MakeEnvelope(3, 3, 7, 7))
  THEN
    RAISE EXCEPTION USING ERRCODE = '23514', MESSAGE = 'cannot add hole';
  END IF;
  RETURN NEW;
END;
$$;
CREATE TRIGGER reject_hole BEFORE INSERT ON caller_atomic.edge_data
FOR EACH ROW EXECUTE FUNCTION pg_temp.reject_hole();
CREATE TEMP TABLE atomic_result (result text);
DO $$
DECLARE
  returned bigint;
BEGIN
  SELECT count(*) INTO returned FROM topology.TopoGeo_AddPolygon('caller_atomic',
    'POLYGON((0 0,10 0,10 10,0 10,0 0),(3 3,3 7,7 7,7 3,3 3))', 0);
  INSERT INTO atomic_result VALUES ('returned ' || returned);
EXCEPTION WHEN check_violation THEN
  INSERT INTO atomic_result VALUES (SQLSTATE || ': ' || SQLERRM);
END;
$$;
SELECT 'second_ring_error', (SELECT result FROM atomic_result),
       NOT EXISTS (SELECT FROM topology.ValidateTopology('caller_atomic')),
       (SELECT count(*) FROM caller_atomic.face WHERE face_id > 0),
       NOT EXISTS (SELECT FROM caller_atomic.edge_data)
         AND NOT EXISTS (SELECT FROM caller_atomic.node);

DO $$
BEGIN
  PERFORM topology.CreateTopology('caller_load');
  PERFORM topology.TopoGeo_AddLineString('caller_load', 'LINESTRING(0 0,5 0)', 0);
  PERFORM topology.TopoGeo_AddLineString('caller_load', 'LINESTRING(10 10,5 10)', 0);
  PERFORM topology.TopoGeo_AddLineString('caller_load', 'LINESTRING(0 0,0 10)', 0);
  PERFORM topology.TopoGeo_AddLineString('caller_load', 'LINESTRING(10 0,10 10)', 0);
  PERFORM topology.TopoGeo_LoadGeometry('caller_load', 'MULTILINESTRING((0 0,10 0),(10 10,0 10))', 0);
END;
$$;
CREATE TEMP TABLE polygonized AS
SELECT topology.Polygonize('caller_load') AS result;
SELECT 'load_then_polygonize', 'polygonize ' || (SELECT result FROM polygonized),
       NOT EXISTS (SELECT FROM topology.ValidateTopology('caller_load')),
       (SELECT count(*) FROM caller_load.face WHERE face_id > 0),
       (SELECT ST_Equals(ST_UnaryUnion(ST_Collect(geom)), ST_Boundary(ST_MakeEnvelope(0, 0, 10, 10)))
          FROM caller_load.edge_data)
       AND (SELECT ST_Equals(ST_UnaryUnion(ST_Collect(topology.ST_GetFaceGeometry('caller_load', face_id))),
                             ST_MakeEnvelope(0, 0, 10, 10))
            FROM caller_load.face WHERE face_id > 0);

DO $$
BEGIN
  PERFORM topology.CreateTopology('caller_shared');
  PERFORM topology.TopoGeo_AddLineString('caller_shared', 'LINESTRING(0 0,10 0)', 0);
  PERFORM topology.TopoGeo_AddLineString('caller_shared', 'LINESTRING(0 0,0 10)', 0);
  PERFORM topology.CreateTopology('caller_parallel');
  PERFORM topology.TopoGeo_AddLineString('caller_parallel', 'LINESTRING(0 0,10 0)', 0);
  PERFORM topology.TopoGeo_AddLineString('caller_parallel', 'LINESTRING(0 1,10 1)', 0);
END;
$$;
CREATE TEMP TABLE shared_node AS
SELECT topology.TopoGeo_AddPoint('caller_shared', 'POINT(0.2 0.1)', 0.5) AS id;
SELECT 'point_shared_node', (SELECT 'degree ' || count(*) FROM caller_shared.edge_data
                              WHERE (SELECT id FROM shared_node) IN (start_node, end_node)),
       NOT EXISTS (SELECT FROM topology.ValidateTopology('caller_shared')),
       (SELECT count(*) FROM caller_shared.face WHERE face_id > 0),
       (SELECT ST_Equals(geom, 'POINT(0 0)') FROM caller_shared.node JOIN shared_node ON node_id = id)
         AND (SELECT ST_Equals(ST_UnaryUnion(ST_Collect(geom)), 'LINESTRING(10 0,0 0,0 10)')
              FROM caller_shared.edge_data);

CREATE TEMP TABLE parallel_node AS
SELECT topology.TopoGeo_AddPoint('caller_parallel', 'POINT(5 0.4)', 1.1) AS id;
SELECT 'point_parallel_edges', (SELECT 'degree ' || count(*) FROM caller_parallel.edge_data
                                 WHERE (SELECT id FROM parallel_node) IN (start_node, end_node)),
       NOT EXISTS (SELECT FROM topology.ValidateTopology('caller_parallel')),
       (SELECT count(*) FROM caller_parallel.face WHERE face_id > 0),
       (SELECT ST_Equals(geom, 'POINT(5 0)') FROM caller_parallel.node JOIN parallel_node ON node_id = id)
         AND (SELECT ST_Equals(ST_UnaryUnion(ST_Collect(geom)),
                       'MULTILINESTRING((0 0,10 0),(0 1,5 0,10 1))')
              FROM caller_parallel.edge_data);
ROLLBACK;

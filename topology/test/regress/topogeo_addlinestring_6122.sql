-- Ticket #6122: an incoming vertex within tolerance of an existing edge
-- must become a node on that edge.
SET client_min_messages TO WARNING;
DO $$
BEGIN
  PERFORM topology.CreateTopology('t6122', 0, 1e-6);
  PERFORM topology.TopoGeo_AddLineString('t6122',
    'LINESTRING(15.030538394371618 67.34781748364921,15.026524176871614 67.34727999614921,15.030014036871616 67.3471448261492,15.031642706871615 67.34714451614921)');
  PERFORM topology.TopoGeo_AddLineString('t6122',
    'LINESTRING(15.031642706871615 67.34714451614921,15.030538394371618 67.34714472634334,15.030538394371618 67.34781748364921)');
END
$$;

-- Existing edge vertices also take priority over a nearby edge interior.
-- The edge must stay whole: the pre-pass must not split it first.
-- Setup uses a tiny explicit tolerance: on this branch 0 means the
-- topology precision, which would already snap the setup geometries.
DO $$
DECLARE
  reverse_input boolean;
  explicit_tol boolean;
  collinear boolean;
  topo_name text;
  base_line geometry;
  input_line geometry;
  returned_id integer;
  edge_geom geometry;
BEGIN
  FOR reverse_input IN SELECT unnest(ARRAY[false, true]) LOOP
    FOR explicit_tol IN SELECT unnest(ARRAY[false, true]) LOOP
      FOR collinear IN SELECT unnest(ARRAY[false, true]) LOOP
        topo_name := 't6122_edge_vertex_' || reverse_input::text || '_' || explicit_tol::text || '_' || collinear::text;
        PERFORM topology.CreateTopology(topo_name, 0, 0.2);
        base_line := CASE WHEN collinear
          THEN 'LINESTRING(0 0,5 0,10 0)'::geometry
          ELSE 'LINESTRING(0 0,5 0.1,10 0)'::geometry END;
        PERFORM topology.TopoGeo_AddLineString(topo_name, base_line, 1e-9);
        input_line := CASE WHEN reverse_input
          THEN 'LINESTRING(10 0,4.95 0.15,0 0)'::geometry
          ELSE 'LINESTRING(0 0,4.95 0.15,10 0)'::geometry END;
        IF explicit_tol THEN
          SELECT topology.TopoGeo_AddLineString(topo_name, input_line, 0.2)
          INTO returned_id;
        ELSE
          SELECT topology.TopoGeo_AddLineString(topo_name, input_line)
          INTO returned_id;
        END IF;
        IF abs(returned_id) <> 1 THEN
          RAISE EXCEPTION 'existing edge id missing: %, %, %, id %', reverse_input, explicit_tol, collinear, returned_id;
        END IF;
        EXECUTE format('SELECT geom FROM %I.edge_data WHERE edge_id = 1', topo_name) INTO edge_geom;
        EXECUTE format('SELECT count(*) FROM %I.edge_data', topo_name) INTO returned_id;
        IF returned_id <> 1 THEN
          RAISE EXCEPTION 'existing edge was split: %, %, %, % edges', reverse_input, explicit_tol, collinear, returned_id;
        END IF;
        IF NOT ST_Equals(edge_geom, base_line) THEN
          RAISE EXCEPTION 'existing edge geometry changed: %, %, %, got %', reverse_input, explicit_tol, collinear, ST_AsText(edge_geom);
        END IF;
        PERFORM topology.DropTopology(topo_name);
      END LOOP;
    END LOOP;
  END LOOP;
END
$$;

SELECT '#6122|near-vertex-nodes|' || count(*)
FROM t6122.node
WHERE ST_Equals(geom, ST_SetSRID(ST_MakePoint(15.030538394371618,67.34714472634334), 0));

SELECT '#6122|invalidities|' || count(*) FROM topology.ValidateTopology('t6122');

DO $$ BEGIN PERFORM topology.DropTopology('t6122'); END $$;

-- A nearby existing node takes precedence over projecting onto a nearby edge.
-- Exercise both input directions with default and explicit tolerance.
-- Setup uses a tiny explicit tolerance (see above).
DO $$
DECLARE
  reverse_input boolean;
  explicit_tol boolean;
  topo_name text;
  input_line geometry;
  edge_matches integer;
  expected_edges integer;
BEGIN
  FOR reverse_input IN SELECT unnest(ARRAY[false, true]) LOOP
    FOR explicit_tol IN SELECT unnest(ARRAY[false, true]) LOOP
      topo_name := 't6122_node_' || reverse_input::text || '_' || explicit_tol::text;
      PERFORM topology.CreateTopology(topo_name, 0, 0.2);
      PERFORM topology.TopoGeo_AddLineString(topo_name, 'LINESTRING(0 0,10 0)'::geometry, 1e-9);
      PERFORM topology.TopoGeo_AddPoint(topo_name, 'POINT(5 0.1)'::geometry, 1e-9);
      input_line := CASE WHEN reverse_input
        THEN 'LINESTRING(7 3,5 0.15,3 3)'::geometry
        ELSE 'LINESTRING(3 3,5 0.15,7 3)'::geometry
      END;
      IF explicit_tol THEN
        PERFORM topology.TopoGeo_AddLineString(topo_name, input_line, 0.2);
      ELSE
        PERFORM topology.TopoGeo_AddLineString(topo_name, input_line);
      END IF;

      EXECUTE format('SELECT count(*) FROM %I.edge_data', topo_name) INTO edge_matches;
      IF edge_matches <> 3 THEN
        RAISE EXCEPTION 'node priority case %, %, got % edges', reverse_input, explicit_tol, edge_matches;
      END IF;
      EXECUTE format(
        'SELECT count(*) FROM %I.edge_data WHERE
           ST_Equals(geom, ''LINESTRING(0 0,10 0)''::geometry) OR
           ST_Equals(geom, ''LINESTRING(3 3,5 0.1)''::geometry) OR
           ST_Equals(geom, ''LINESTRING(5 0.1,7 3)''::geometry)',
        topo_name) INTO expected_edges;
      IF expected_edges <> 3 THEN
        RAISE EXCEPTION 'node priority case %, %, got % expected edges', reverse_input, explicit_tol, expected_edges;
      END IF;
      EXECUTE format('SELECT count(*) FROM topology.ValidateTopology(%L)', topo_name) INTO edge_matches;
      IF edge_matches <> 0 THEN
        RAISE EXCEPTION 'node priority case %, %, got % topology errors', reverse_input, explicit_tol, edge_matches;
      END IF;
      PERFORM topology.DropTopology(topo_name);
    END LOOP;
  END LOOP;
END
$$;

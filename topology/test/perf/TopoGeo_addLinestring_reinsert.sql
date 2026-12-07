-- Measure duplicate insertion of existing many-vertex lines.
-- Run once per source revision in a disposable PostgreSQL database.
DO $$
DECLARE
  n integer;
  sample integer;
  topology_name text;
  line_geom geometry;
  translated_geom geometry;
  started timestamptz;
  elapsed interval;
  timings interval[];
BEGIN
  FOREACH n IN ARRAY ARRAY[200, 1000, 5000] LOOP
    topology_name := 'reinsert_' || n;
    PERFORM topology.CreateTopology(topology_name);
    SELECT ST_MakeLine(ST_MakePoint(i, sin(i / 100.0)) ORDER BY i)
      INTO line_geom
      FROM generate_series(0, n - 1) AS points(i);
    translated_geom := ST_Translate(line_geom, 0, 0.1);
    PERFORM topology.TopoGeo_AddLineString(topology_name, line_geom);

    timings := ARRAY[]::interval[];
    FOR sample IN 1..6 LOOP
      started := clock_timestamp();
      PERFORM topology.TopoGeo_AddLineString(topology_name, line_geom);
      elapsed := clock_timestamp() - started;
      IF sample > 1 THEN
        timings := array_append(timings, elapsed);
      END IF;
    END LOOP;
    RAISE NOTICE 'vertices=%, repeated insert samples=%', n, timings;

    PERFORM topology.CreateTopology(topology_name || '_nearby');
    PERFORM topology.TopoGeo_AddLineString(topology_name || '_nearby', line_geom);
    timings := ARRAY[]::interval[];
    FOR sample IN 1..6 LOOP
      started := clock_timestamp();
      PERFORM topology.TopoGeo_AddLineString(topology_name || '_nearby', translated_geom);
      elapsed := clock_timestamp() - started;
      IF sample > 1 THEN
        timings := array_append(timings, elapsed);
      END IF;
    END LOOP;
    RAISE NOTICE 'vertices=%, non-touching insert samples=%', n, timings;
    PERFORM topology.DropTopology(topology_name || '_nearby');
    PERFORM topology.DropTopology(topology_name);
  END LOOP;
END
$$;

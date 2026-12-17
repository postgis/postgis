\set VERBOSITY terse
SET client_min_messages TO WARNING;

-- Exact EWKB inputs for the tolerance-close node split that used to fail.
CREATE FUNCTION pg_temp.check_seed93_split() RETURNS SETOF text AS $$
DECLARE
  inputs geometry[] := ARRAY[
    '0102000000040000002d0000000000f03f000000000000f0bf5a0000000000f0bf000000000000f0bfa6ffffffffffef3f000000000000f03f5a0000000000e03f0000000000001040'::geometry,
    '01020000000500000000000000000000404cffffffffffdf3f000000000000f83f5a0000000000f8bf0000000000000cc0a6fffffffffff7bf00000000000008409b2ba1869b8406bd0000000000001040a6fffffffffff73f'::geometry,
    '01020000000600000000000000000010c0000000000000f0bf0000000000001040000000000000e03f9b2ba1869b84063d00000000000004401700000000000c400000000000001040000000000000000000000000000010c098feffffffffdf3f00000000000000c0'::geometry,
    '0102000000050000000000000000000000e9ffffffffff0f40000000000000f0bf000000000000e03f000000000000f03f4cffffffffffdf3f000000000000f0bf1700000000000cc00000000000000cc02d0000000000f03f'::geometry
  ];
  ids bigint[];
  returned geometry;
  violations bigint;
BEGIN
  PERFORM topology.CreateTopology('seed93_split', 0, 0.5);
  FOR ordinal IN 1..cardinality(inputs) LOOP
    SELECT array_agg(abs(id)) INTO ids
      FROM topology.TopoGeo_AddLineString('seed93_split', inputs[ordinal], 0.5) id;
    SELECT ST_UnaryUnion(ST_Collect(geom)) INTO returned
      FROM seed93_split.edge_data WHERE edge_id = ANY(ids);
    SELECT count(*) INTO violations FROM topology.ValidateTopology('seed93_split');
    RETURN NEXT format('seed 93 call %s|%s|%s', ordinal, violations,
      COALESCE(ST_HausdorffDistance(returned, inputs[ordinal], 0.05) <= 0.5, false)
      AND NOT EXISTS (
        SELECT FROM unnest(ids) id
        LEFT JOIN seed93_split.edge_data ON edge_id = id
        WHERE edge_id IS NULL));
  END LOOP;
  PERFORM topology.DropTopology('seed93_split');
END
$$ LANGUAGE plpgsql;
SELECT * FROM pg_temp.check_seed93_split();

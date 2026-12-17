\set VERBOSITY terse
SET client_min_messages TO WARNING;

-- Binary coordinates exercise co-snapping near the local tolerance boundary.
CREATE FUNCTION pg_temp.check_common_split() RETURNS SETOF text AS $$
DECLARE
  inputs geometry[] := ARRAY[
    '01020000000600000000000000000008c000000000000010405a0000000000f83f000000000000f83fd3ffffffffff0f40000000000000f0bfe9ffffffffff0bc000000000000004c000000000000010400000000000000840b40000000000e03f000000000000f83f'::geometry,
    '01020000000300000000000000000010c05a0000000000e0bf00000000000010c02d000000000008c0000000000000f83fe9ffffffffff0fc0'::geometry,
    '010200000008000000e9ffffffffff0740000000000000e03f000000000000f8bf000000000000f03fd3ffffffffffffbf000000000000e03f17000000000000400000000000000000000000000000044000000000000004402d0000000000f8bf000000000000e03f00000000000000c000000000000000004cffffffffffdf3f000000000000f83f'::geometry,
    '01020000000b0000000000000000000040d3ffffffffff0f400000000000000cc0a6fffffffffff73f000000000000e0bf4cffffffffffef3f000000000000f0bf2d000000000004c000000000000000009b2ba1869b8416bd000000000000f83fd3ffffffffff0f40000000000000f03f9b2ba1869b8406bd00000000000000409b2ba1869b84163d00000000000000c0e9ffffffffff0f40000000000000f83fe9ffffffffff0b4000000000000010c00000000000000840'::geometry
  ];
  ids bigint[];
  returned geometry;
  violations bigint;
BEGIN
  PERFORM topology.CreateTopology('common_split', 0, 0.5);
  FOR ordinal IN 1..cardinality(inputs) LOOP
    SELECT array_agg(abs(id)) INTO ids
      FROM topology.TopoGeo_AddLineString('common_split', inputs[ordinal], 0.5) id;
    SELECT ST_UnaryUnion(ST_Collect(geom)) INTO returned
      FROM common_split.edge_data WHERE edge_id = ANY(ids);
    SELECT count(*) INTO violations FROM topology.ValidateTopology('common_split');
    RETURN NEXT format('common split %s|%s|%s', ordinal, violations,
      COALESCE(ST_HausdorffDistance(returned, inputs[ordinal], 0.05) <= 0.5, false)
      AND NOT EXISTS (
        SELECT FROM unnest(ids) id
        LEFT JOIN common_split.edge_data ON edge_id = id
        WHERE edge_id IS NULL));
  END LOOP;
  PERFORM topology.DropTopology('common_split');
END
$$ LANGUAGE plpgsql;
SELECT * FROM pg_temp.check_common_split();

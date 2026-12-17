\set VERBOSITY terse
SET client_min_messages TO WARNING;

-- Preserve the original binary coordinates: decimal rounding hides the failure.
-- The fourth call used a rounded projection farther from its selected edge
-- than the operation's local tolerance. GEOS Snap left that target unsplit.
CREATE FUNCTION pg_temp.check_projected_split() RETURNS SETOF text AS $$
DECLARE
  inputs geometry[] := ARRAY[
    ST_GeomFromEWKB(decode('01020000000400000017000000000000400000000000000c409b2ba1869b8406bd00000000000000401700000000000440000000000000e03f2d0000000000f03f0000000000000840', 'hex')),
    ST_GeomFromEWKB(decode('01020000000b00000000000000000008c0b40000000000e03f000000000000f83f1700000000001040000000000000e0bfd3ffffffffff0740000000000000f03fa6ffffffffffef3f000000000000004017000000000000c000000000000010401700000000000cc0000000000000f8bfd3ffffffffff0bc0000000000000f03fb40000000000e0bf0000000000000cc05a0000000000f03f00000000000004c02d0000000000f83f00000000000004c0d3ffffffffff0740', 'hex')),
    ST_GeomFromEWKB(decode('01020000000a0000002d0000000000f8bf00000000000008402d0000000000f03f00000000000010404cffffffffffefbf000000000000f83f17000000000004c00000000000001040a6ffffffffffff3f00000000000010c0a6ffffffffffff3f00000000000008c09b2ba1869b84063d000000000000000000000000000000c0000000000000e03f2d0000000000f8bf0000000000000cc0d3ffffffffff0fc00000000000000840', 'hex')),
    ST_GeomFromEWKB(decode('0102000000090000000000000000001040e9ffffffffff0bc00000000000000c400000000000000040000000000000f8bfd3fffffffffff7bf000000000000e0bf5a0000000000f8bf000000000000e03f0000000000000c4000000000000000c01700000000000c40000000000000e0bf1700000000000c40000000000000f8bf000000000000f83f0000000000000840d3ffffffffff07c0', 'hex'))
  ];
  previous geometry;
  expected geometry;
  stored geometry;
  returned geometry;
  ids bigint[];
  valid boolean;
  disjoint boolean;
  covered boolean;
BEGIN
  PERFORM topology.CreateTopology('projected_split', 0, 0);
  FOR ordinal IN 1..cardinality(inputs) LOOP
    SELECT ST_Collect(geom) INTO previous FROM projected_split.edge_data;
    SELECT array_agg(abs(id)) INTO ids
      FROM topology.TopoGeo_AddLineString('projected_split', inputs[ordinal], 0) id;
    SELECT ST_Collect(geom) INTO returned
      FROM projected_split.edge_data WHERE edge_id = ANY(ids);
    SELECT ST_Collect(geom) INTO stored FROM projected_split.edge_data;
    expected := CASE WHEN previous IS NULL THEN inputs[ordinal]
                     ELSE ST_Collect(previous, inputs[ordinal]) END;
    SELECT NOT EXISTS (SELECT 1 FROM topology.ValidateTopology('projected_split')) INTO valid;
    SELECT NOT EXISTS (
      SELECT 1 FROM projected_split.edge_data a JOIN projected_split.edge_data b
      ON a.edge_id < b.edge_id AND a.geom && b.geom
      WHERE ST_Relate(a.geom, b.geom, '1********')
    ) INTO disjoint;
    -- Zero requests the automatic floating-coordinate tolerance. At this
    -- coordinate scale, 32 epsilon units cover the final floating overlay.
    covered := ST_HausdorffDistance(returned, inputs[ordinal], 0.001) <= 32 * 2.220446049250313e-16 * 4.1
           AND ST_HausdorffDistance(stored, expected, 0.001) <= 32 * 2.220446049250313e-16 * 4.1;
    RETURN NEXT format('projected split %s|%s|%s|%s', ordinal, valid, disjoint, covered);
  END LOOP;
  PERFORM topology.DropTopology('projected_split');
END
$$ LANGUAGE plpgsql;
SELECT * FROM pg_temp.check_projected_split();

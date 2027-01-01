\set VERBOSITY terse
set client_min_messages to ERROR;

\i :top_builddir/topology/test/load_topology-4326.sql

-- Save max node id
select 'node'::text as what, max(node_id) INTO city_data.limits FROM city_data.node;
INSERT INTO city_data.limits select 'edge'::text as what, max(edge_id) FROM city_data.edge;
SELECT 'max',* from city_data.limits;

-- Check changes since last saving, save more
-- {
CREATE OR REPLACE FUNCTION check_changes(lbl text)
RETURNS TABLE (o text)
AS $$
DECLARE
  rec RECORD;
  sql text;
BEGIN
  -- Check effect on nodes
  sql :=  'SELECT $1 || ''|N|'' ||
        COALESCE(n.containing_face::text,'''') || ''|'' ||
        ST_AsText(n.geom, 2)::text as xx
  	FROM city_data.node n WHERE n.node_id > (
    		SELECT max FROM city_data.limits WHERE what = ''node''::text )
  		ORDER BY n.geom';

  FOR rec IN EXECUTE sql USING ( lbl )
  LOOP
    o := rec.xx;
    RETURN NEXT;
  END LOOP;

  -- Check effect on edges
  sql := 'WITH node_limits AS ( SELECT max FROM city_data.limits WHERE what = ''node''::text ),
       edge_limits AS ( SELECT max FROM city_data.limits WHERE what = ''edge''::text )
  SELECT $1 || ''|E|'' || ST_AsText(e.geom, 2)::text AS xx ' ||
   ' FROM city_data.edge e, node_limits nl, edge_limits el
   WHERE e.start_node > nl.max
      OR e.end_node > nl.max
      OR e.edge_id > el.max
  ORDER BY e.geom;';

  FOR rec IN EXECUTE sql USING ( lbl )
  LOOP
    o := rec.xx;
    RETURN NEXT;
  END LOOP;

  UPDATE city_data.limits SET max = (SELECT max(n.node_id) FROM city_data.node n) WHERE what = 'node';
  UPDATE city_data.limits SET max = (SELECT max(e.edge_id) FROM city_data.edge e) WHERE what = 'edge';

END;
$$ LANGUAGE 'plpgsql';
-- }

-- Invalid calls
SELECT 'invalid', TopoGeo_addLineString('city_data', 'SRID=4326;MULTILINESTRING((36 26, 38 30))');
SELECT 'invalid', TopoGeo_addLineString('city_data', 'SRID=4326;POINT(36 26)');
SELECT 'invalid', TopoGeo_addLineString('invalid', 'SRID=4326;LINESTRING(36 26, 0 0)');
SELECT 'empty', TopoGeo_addLineString('city_data', 'SRID=4326;LINESTRING EMPTY');
SELECT 'empty_rows', i, TopoGeo_addLineString('city_data', 'SRID=4326;LINESTRING EMPTY') FROM generate_series(1, 2) i;
SELECT 'empty_multi_srf', generate_series(1, 2), TopoGeo_addLineString('city_data', 'SRID=4326;LINESTRING EMPTY');
SELECT 'empty_srid_mismatch', TopoGeo_addLineString('city_data', 'LINESTRING EMPTY');
SELECT 'srid_mismatch', TopoGeo_addLineString('city_data', 'LINESTRING(36 26, 38 30)');

-- Isolated edge in universal face
SELECT 'iso_uni', TopoGeo_addLineString('city_data', 'SRID=4326;LINESTRING(36 26, 38 30)');
SELECT check_changes('iso_uni');

-- Isolated edge in face 5
SELECT 'iso_f5', TopoGeo_addLineString('city_data', 'SRID=4326;LINESTRING(37 20, 43 19, 41 16)');
SELECT check_changes('iso_f5');

-- Existing isolated edge
SELECT 'iso_ex', TopoGeo_addLineString('city_data', 'SRID=4326;LINESTRING(36 26, 38 30)');
SELECT check_changes('iso_ex');

-- Existing isolated edge within tolerance
SELECT 'iso_ex_tol', TopoGeo_addLineString('city_data', 'SRID=4326;LINESTRING(36 27, 38 31)', 2);
SELECT check_changes('iso_ex_tol');

-- Existing non-isolated edge
SELECT 'noniso_ex', TopoGeo_addLineString('city_data', 'SRID=4326;LINESTRING(35 6, 35 14)');
SELECT check_changes('noniso_ex');

-- Existing non-isolated edge within tolerance
SELECT 'noniso_ex_tol', TopoGeo_addLineString('city_data', 'SRID=4326;LINESTRING(35 7, 35 13)', 2);
SELECT check_changes('noniso_ex_tol');

-- Fully contained
SELECT 'contained', TopoGeo_addLineString('city_data', 'SRID=4326;LINESTRING(35 8, 35 12)');
SELECT check_changes('contained');

-- Overlapping
SELECT 'overlap', TopoGeo_addLineString('city_data', 'SRID=4326;LINESTRING(45 22, 49 22)') ORDER BY 2;
SELECT check_changes('overlap');

-- Crossing
-- TODO: Geos 3.8+ gives different results, so just returning the count of edge instead
--       strk fix as you please leter
SELECT 'cross', TopoGeo_addLineString('city_data', 'SRID=4326;LINESTRING(49 18, 44 17)') ORDER BY 2;
SELECT check_changes('cross');

-- Snapping (and splitting a face)
SELECT 'snap', COUNT(*) FROM TopoGeo_addLineString('city_data', 'SRID=4326;LINESTRING(18 22.2, 22.5 22.2, 21.2 20.5)', 1);
SELECT check_changes('snap');
SELECT 'snap_again', COUNT(*) FROM TopoGeo_addLineString('city_data', 'SRID=4326;LINESTRING(18 22.2, 22.5 22.2, 21.2 20.5)', 1);
SELECT check_changes('snap_again');

-- A mix of crossing and overlapping, splitting another face
-- TODO: Geos 3.8+ gives different results, so just returning the count of edges instead
--       strk fix as you please leter
--SELECT 'crossover', TopoGeo_addLineString('city_data', 'SRID=4326;LINESTRING(9 18, 9 20, 21 10, 21 7)') ORDER BY 2;
SELECT 'crossover', COUNT(*) FROM TopoGeo_addLineString('city_data', 'SRID=4326;LINESTRING(9 18, 9 20, 21 10, 21 7)') AS t;
SELECT check_changes('crossover');

-- TODO: Geos 3.8+ gives different results, so just returning the count of edges instead
--       strk fix as you please leter
--SELECT 'crossover_again', TopoGeo_addLineString('city_data', 'SRID=4326;LINESTRING(9 18, 9 20, 21 10, 21 7)') ORDER BY 2;
SELECT 'crossover_again', COUNT(*) FROM TopoGeo_addLineString('city_data', 'SRID=4326;LINESTRING(9 18, 9 20, 21 10, 21 7)') AS t;
SELECT check_changes('crossover_again');

-- Fully containing
SELECT 'contains', TopoGeo_addLineString('city_data', 'SRID=4326;LINESTRING(14 34, 13 35, 10 35, 9 35, 7 36)') ORDER BY 2;
-- answers different between 3.8 and older geos so disabling output of ids and geometry
SELECT check_changes('contains');

-- Crossing a node
SELECT 'nodecross', TopoGeo_addLineString('city_data', 'SRID=4326;LINESTRING(18 37, 22 37)') ORDER BY 2;
SELECT check_changes('nodecross');

-- Existing isolated edge with 2 segments
SELECT 'iso_ex_2segs', TopoGeo_addLineString('city_data', 'SRID=4326;LINESTRING(37 20, 43 19, 41 16)');
SELECT check_changes('iso_ex_2segs');

-- See http://trac.osgeo.org/postgis/attachment/ticket/1613

SELECT '#1613.1', TopoGeo_addLineString('city_data', 'SRID=4326;LINESTRING(556267.562954 144887.066638, 556267 144887.4)') ORDER BY 2;
SELECT check_changes('#1613.1');
SELECT '#1613.2', TopoGeo_addLineString('city_data', 'SRID=4326;LINESTRING(556250 144887, 556267 144887.07, 556310.04 144887)') ORDER BY 2;
SELECT check_changes('#1613.2');

-- Consistency check
SELECT * FROM ValidateTopology('city_data');

-- See http://trac.osgeo.org/postgis/ticket/1631

-- clean all up first
DELETE FROM city_data.edge_data;
DELETE FROM city_data.node;
DELETE FROM city_data.face where face_id > 0;

SELECT '#1631.1', TopoGeo_addLineString('city_data',
  'SRID=4326;LINESTRING(556267.56295432 144887.06663814,556267.566 144888)'
) ORDER BY 2;
SELECT check_changes('#1631.1');
SELECT '#1631.2', TopoGeo_addLineString('city_data',
  'SRID=4326;LINESTRING(556254.67 144886.62, 556267.66 144887.07)'
) ORDER BY 2;
SELECT check_changes('#1631.2');

-- Consistency check
SELECT * FROM ValidateTopology('city_data');

-- See http://trac.osgeo.org/postgis/ticket/1641

-- clean all up first
DELETE FROM city_data.edge_data; DELETE FROM city_data.node;
DELETE FROM city_data.face where face_id > 0;

SELECT '#1641.1', TopoGeo_addLineString('city_data',
  'SRID=4326;LINESTRING(-0.223586 0.474301, 0.142550 0.406124)'
) ORDER BY 2;
SELECT check_changes('#1641.1');
-- Use a tolerance
SELECT '#1641.2', TopoGeo_addLineString('city_data',
  'SRID=4326;LINESTRING(0.095989 0.113619, -0.064646 0.470149)'
  , 1e-16
) ORDER BY 2;
SELECT check_changes('#1641.2');

-- Consistency check
SELECT * FROM ValidateTopology('city_data');

-- Now w/out explicit tolerance (will use local min)
-- clean all up first
DELETE FROM city_data.edge_data; DELETE FROM city_data.node;
DELETE FROM city_data.face where face_id > 0;

SELECT '#1641.3', TopoGeo_addLineString('city_data',
  'SRID=4326;LINESTRING(-0.223586 0.474301, 0.142550 0.406124)'
) ORDER BY 2;
SELECT check_changes('#1641.3');
SELECT '#1641.4', TopoGeo_addLineString('city_data',
  'SRID=4326;LINESTRING(0.095989 0.113619, -0.064646 0.470149)'
) ORDER BY 2;
SELECT check_changes('#1641.4');

-- Consistency check
SELECT * FROM ValidateTopology('city_data');

-- See http://trac.osgeo.org/postgis/ticket/1650

DELETE FROM city_data.edge_data; DELETE FROM city_data.node;
DELETE FROM city_data.face where face_id > 0;

SELECT '#1650.1' UNION ALL
SELECT '#1650.2' || TopoGeo_addLineString('city_data',
  'SRID=4326;LINESTRING(0 0, 0 1)'
, 2)::text;
SELECT check_changes('#1650.2');

SELECT '#1650.3', TopoGeo_addLineString('city_data',
  'SRID=4326;LINESTRING(-1 0, 10 0)'
, 2) ORDER BY 2;
SELECT check_changes('#1650.3');

-- Consistency check
SELECT * FROM ValidateTopology('city_data');

-- Test snapping of line over a node
-- See http://trac.osgeo.org/postgis/ticket/1654

DELETE FROM city_data.edge_data; DELETE FROM city_data.node;
DELETE FROM city_data.face where face_id > 0;

SELECT '#1654.1', 'N', ST_AddIsoNode('city_data', 0, 'SRID=4326;POINT(0 0)');
SELECT check_changes('#1654.1');
SELECT '#1654.2', TopoGeo_addLineString('city_data',
  'SRID=4326;LINESTRING(-10 1, 10 1)'
, 2) ORDER BY 2;
SELECT check_changes('#1654.2');

-- Consistency check
SELECT * FROM ValidateTopology('city_data');

-- Test snapping of new edge endpoints
-- See http://trac.osgeo.org/postgis/ticket/1706

DELETE FROM city_data.edge_data; DELETE FROM city_data.node;
DELETE FROM city_data.face where face_id > 0;

SELECT '#1706.1', 'E', TopoGeo_AddLineString('city_data',
 'SRID=4326;LINESTRING(20 10, 10 10, 9 12, 10 20)');
SELECT check_changes('#1706.1');

SELECT '#1706.2', count(*) FROM TopoGeo_addLineString('city_data',
 'SRID=4326;LINESTRING(10 0, 10 10, 15 10, 20 10)' , 4);
SELECT check_changes('#1706.2');

-- Consistency check
SELECT * FROM ValidateTopology('city_data');

-- Test noding after snap
-- See http://trac.osgeo.org/postgis/ticket/1714

DELETE FROM city_data.edge_data; DELETE FROM city_data.node;
DELETE FROM city_data.face where face_id > 0;

SELECT '#1714.1', 'N', AddNode('city_data', 'SRID=4326;POINT(10 0)', false, true);
SELECT check_changes('#1714.1');

SELECT '#1714.2', 'E*', TopoGeo_addLineString('city_data',
 'SRID=4326;LINESTRING(10 0, 0 20, 0 0, 10 0)'
, 12) ORDER BY 3;
SELECT check_changes('#1714.2');

-- Consistency check
SELECT * FROM ValidateTopology('city_data');

-- Cleanups
DROP FUNCTION check_changes(text);
SELECT DropTopology('city_data');

-- See http://trac.osgeo.org/postgis/ticket/3280
SELECT 't3280.start', topology.CreateTopology('bug3280') > 0;
SELECT 't3280', 'L1' || topology.TopoGeo_AddLinestring('bug3280',
 '010200000002000000EC51B89E320F3841333333B3A9C8524114AE47611D0F384114AE47B17DC85241'
 ::geometry);
SELECT 't3280', 'L2' || topology.TopoGeo_AddLinestring('bug3280',
 '010200000003000000EC51B89E320F3841333333B3A9C852415649EE1F280F384164E065F493C85241A4703D8A230F38410AD7A37094C85241'
 ::geometry) ORDER BY 2;
SELECT 't3280', 'L1b' || l
 FROM (SELECT * FROM bug3280.edge where edge_id = 1) AS e
    CROSS JOIN LATERAL topology.TopoGeo_AddLinestring('bug3280', geom) AS l
 ORDER BY 2;
SELECT 't3280', 'invalidity', * FROM validatetopology('bug3280');
SELECT 't3280.end', topology.DropTopology('bug3280');

-- See http://trac.osgeo.org/postgis/ticket/3380
SELECT 't3380.start', CreateTopology( 'bug3380', 0, 0.01) > 0;
SELECT 't3380.L1', TopoGeo_AddLinestring('bug3380', '
LINESTRING(
1612829.90652844007126987 4841274.48807844985276461,
1612830.1566380700096488 4841287.23833953030407429,
1612883.15799825009889901 4841277.73794914968311787)
');
SELECT 't3380.L2', TopoGeo_AddLinestring('bug3380', '
LINESTRING(
1612790.88055733009241521 4841286.88526585046201944,
1612830.15823523001745343 4841287.12674008030444384,
1612829.98813172010704875 4841274.56198261026293039)
');
SELECT 't3380.L3', TopoGeo_AddLinestring('bug3380', '
 LINESTRING(
1612830.15823523 4841287.12674008,
1612881.64990281 4841274.56198261)
');
SELECT 't3380.end', DropTopology( 'bug3380' );

-- See http://trac.osgeo.org/postgis/ticket/3402

SELECT 't3402.start', CreateTopology('bug3402') > 1;
SELECT 't3402.L1', TopoGeo_addLinestring('bug3402',
'010200000003000000C1AABC2B192739418E7DE0E6AB9652411F85EB5119283941F6285CEF2D9652411F85EB5128283941F6285CCF2C965241'
);
SELECT 't3402.L2', TopoGeo_addLinestring('bug3402',
'010200000003000000BCAABC2B192739418F7DE0E6AB96524185EB51382828394115AE47D12C96524187EB51382828394115AE47D12C965241'
);
SELECT 't3402.end', DropTopology('bug3402');

-- See http://trac.osgeo.org/postgis/ticket/3412
SELECT 't3412.start', CreateTopology('bug3412', 0, 0.001) > 0;
SELECT 't3412.L1', TopoGeo_AddLinestring('bug3412',
'LINESTRING(
599671.37 4889664.32,
599665.52 4889680.18,
599671.37 4889683.4,
599671.37 4889781.87
)'
::geometry);
SELECT 't3412.L2', COUNT(*) > 0
FROM TopoGeo_AddLinestring('bug3412',
'0102000000020000003AB42BBFEE4C22410010C5A997A6524167BB5DBDEE4C224117FE3DA85FA75241'
::geometry);
SELECT 't3412.end.error', * FROM topology.ValidateTopology('bug3412');
SELECT NULL FROM DropTopology('bug3412');

-- See http://trac.osgeo.org/postgis/ticket/3711
SELECT 't3711.start', topology.CreateTopology('bug3711', 0, 0, true) > 1;
SELECT 't3711.L1', topology.TopoGeo_AddLineString('bug3711',
'LINESTRING (618369 4833784 0.88, 618370 4833784 1.93, 618370 4833780 1.90)'
::geometry, 0);
SELECT 't3711.L2', count(*) FROM topology.TopoGeo_AddLineString( 'bug3711',
'LINESTRING (618370 4833780 1.92, 618370 4833784 1.90, 618371 4833780 1.93)'
::geometry, 0);
SELECT 't3711.end', topology.DropTopology('bug3711');

-- See http://trac.osgeo.org/postgis/ticket/3838
SELECT 't3838.start', topology.CreateTopology('bug3838') > 1;
SELECT 't3838.L1', topology.TopoGeo_addLinestring('bug3838',
'LINESTRING(
622617.12 6554996.14,
622612.06 6554996.7,
622609.17 6554995.51,
622606.83 6554996.14,
622598.73 6554996.23,
622591.53 6554995.96)'
::geometry , 1);
SELECT 't3838.L2', COUNT(*) > 0
  FROM topology.TopoGeo_addLinestring('bug3838',
'LINESTRING(622608 6554988, 622596 6554984)'
::geometry , 10);
SELECT 't3838.end.error', * FROM topology.ValidateTopology('bug3838');
SELECT NULL FROM topology.DropTopology('bug3838');

-- See https://trac.osgeo.org/postgis/ticket/1855
-- Simplified case 1
SELECT 't1855_1.start', topology.CreateTopology('bug1855') > 0;
SELECT 't1855_1.0', topology.TopoGeo_addLinestring('bug1855',
  'LINESTRING(0 0, 10 0, 0 1)', 2);
SELECT 't1855_1.end', topology.DropTopology('bug1855');
-- Simplified case 2
SELECT 't1855_2.start', topology.CreateTopology('bug1855') > 0;
SELECT 't1855_2.0', topology.topogeo_AddLinestring('bug1855',
  'LINESTRING(0 0, 0 100)');
SELECT 't1855_2.1', count(*) FROM topology.topogeo_AddLinestring('bug1855',
  'LINESTRING(10 51, -100 50, 10 49)', 2);
SELECT 't1855_2.end', topology.DropTopology('bug1855');

-- See https://trac.osgeo.org/postgis/ticket/4757
SELECT 't4757.start', topology.CreateTopology('bug4757') > 0;
SELECT 't4757.0', topology.TopoGeo_addPoint('bug4757', 'POINT(0 0)');
SELECT 't4757.1', topology.TopoGeo_addLinestring('bug4757',
  'LINESTRING(0 -0.1,1 0,1 1,0 1,0 -0.1)', 1);
-- Collapsing everything to (0,0) loses (1,1) at distance sqrt(2) > 1.
SELECT 't4757.coverage',
  ST_HausdorffDistance(ST_UnaryUnion(ST_Collect(geom)),
    'LINESTRING(0 -0.1,1 0,1 1,0 1,0 -0.1)'::geometry, 0.05) <= 1
    IS TRUE
  FROM bug4757.edge_data;
SELECT 't4757.valid', count(*) = 0 FROM topology.ValidateTopology('bug4757');
SELECT 't4757.end', topology.DropTopology('bug4757');

-- See https://trac.osgeo.org/postgis/ticket/4758
select 't4758.start', topology.CreateTopology ('t4758', 0, 1e-06) > 0;
select 't4758.0', topology.TopoGeo_addLinestring('t4758',
  'LINESTRING(11.38327215  60.4081942, 11.3826176   60.4089484)');
select 't4758.1', topology.TopoGeo_addLinestring('t4758',
  'LINESTRING( 11.3832721  60.408194249999994, 11.38327215 60.4081942)');
SELECT 't4758.2', t
FROM topology.TopoGeo_addLinestring('t4758',
  'LINESTRING( 11.38330505 60.408239599999995, 11.3832721  60.408194249999994)') AS t
ORDER BY t;
SELECT 't4758.end', topology.DropTopology('t4758');

-- See https://trac.osgeo.org/postgis/ticket/2175
BEGIN;
SELECT NULL FROM topology.CreateTopology('bug2175');
SELECT 't2175.1', count(*) from topology.TopoGeo_addLinestring('bug2175',
  'LINESTRING(10 10,10 0,0 0,0 10,10 10)', 0);
SELECT 't2175.2', count(*) from topology.TopoGeo_addLinestring('bug2175',
  'LINESTRING(10 10,10 0,0 0,0 10,10 10)', 0);
SELECT 't2175.3', count(*) from topology.TopoGeo_addLinestring('bug2175',
  'LINESTRING(9.99 10,10 0,0 0,0 10,9.99 10)', 0.1);
ROLLBACK;

-- See https://trac.osgeo.org/postgis/ticket/4941
SELECT NULL FROM createtopology('b4941');
SELECT 'b4941', 'outer_ring', count(*) FROM (
  SELECT TopoGeo_addLineString('b4941',
  'LINESTRING(
    12.123711265448206 65.12785021295713,
    12.123711265448206 65.21007378815003,
    12.208829785296102 65.12785021295713,
    12.123711265448206 65.12785021295713)
  ')
) foo;
SELECT 'b4941', 'mbr-invalid-before', face_id
FROM b4941.face
WHERE face_id > 0
AND NOT ST_Equals(
    mbr,
    ST_Envelope(
      ST_GetFaceGeometry('b4941', face_id)
    )
  );
SELECT 'b4941', 'inner_ring', count(*) FROM (
  SELECT TopoGeo_addLineString('b4941',
    'LINESTRING(
      12.164016376530826 65.16373151830707,
      12.164026259700226 65.16368501062713,
      12.164003720888175 65.16368611107725,
      12.164016376530826 65.16373151830707
    )')
) foo;
SELECT 'b4941', 'mbr-invalid-after-hole', face_id
FROM b4941.face
WHERE face_id > 0
AND NOT ST_Equals(
    mbr,
    ST_Envelope(
      ST_GetFaceGeometry('b4941', face_id)
    )
  );
SELECT 'b4941', 'crossing_line', count(*) FROM (
  SELECT TopoGeo_addLineString('b4941',
    'LINESTRING(
      12.123387 65.128411,
      12.164015866 65.163701383,
      12.168618 65.167537
    )')
) foo;
SELECT 'b4941', 'mbr-invalid-after-cross', face_id
FROM b4941.face
WHERE face_id > 0
AND NOT ST_Equals(
    mbr,
    ST_Envelope(
      ST_GetFaceGeometry('b4941', face_id)
    )
  );
SELECT NULL FROM topology.DropTopology('b4941');

-- See https://trac.osgeo.org/postgis/ticket/5081
SELECT NULL FROM CreateTopology('b5081');
SELECT 'b5081.0', 'E' || TopoGeo_addLinestring('b5081', $$
  LINESTRING(0 0, 10 10,10 -10,0 0)
$$);

SELECT 'b5081.1', count(*) > 1 FROM (
  SELECT TopoGeo_addLinestring('b5081', $$
    LINESTRING(
      -10 0,
      0 0, 10 10,10 -10,0 0,
      -10 0
    )
  $$)
) foo;
SELECT 'b5081', 'dangling_edges', count(*)
  FROM b5081.edge
  WHERE left_face = right_face;
SELECT 'b5081', 'faces', count(*)
  FROM b5081.face
  WHERE face_id > 0;
SELECT NULL FROM topology.DropTopology('b5081');

-- See https://trac.osgeo.org/postgis/ticket/5234
BEGIN;
SELECT NULL FROM topology.createtopology('b5234', 0, 0, TRUE);
SELECT 'b5234.0', count(*) FROM
TopoGeo_addLinestring('b5234',
  'LINESTRING(0 0 0, 10 0 1, 10 10 3)', 0);
SELECT 'b5234.1', count(*) FROM
TopoGeo_addLinestring('b5234',
  'LINESTRING(10 10 3, 5 0 0.8)', 0);
ROLLBACK;

-- Original endpoints must remain exact with explicit zero tolerance,
-- even where coordinate scale would allow a nearby machine-tolerance snap.
BEGIN;
SELECT NULL FROM topology.createtopology('gh1151_endpoint_zero', 0, 0, FALSE);
SELECT 'gh1151.endpoint-zero.near-node', topology.ST_AddIsoNode('gh1151_endpoint_zero', 0, 'POINT(0 0.000001)');
SELECT 'gh1151.endpoint-zero.near-end', topology.ST_AddIsoNode('gh1151_endpoint_zero', 0, 'POINT(1000000000 0.000001)');
SELECT 'gh1151.endpoint-zero.addline', count(*) FROM
TopoGeo_addLinestring('gh1151_endpoint_zero',
  'LINESTRING(0 0, 1000000000 0)', 0);
SELECT 'gh1151.endpoint-zero.start-exact', count(*) FROM gh1151_endpoint_zero.node
  WHERE ST_Equals(geom, 'POINT(0 0)'::geometry);
SELECT 'gh1151.endpoint-zero.start-near', count(*) FROM gh1151_endpoint_zero.node
  WHERE ST_Equals(geom, 'POINT(0 0.000001)'::geometry);
SELECT 'gh1151.endpoint-zero.end-exact', count(*) FROM gh1151_endpoint_zero.node
  WHERE ST_Equals(geom, 'POINT(1000000000 0)'::geometry);
SELECT 'gh1151.endpoint-zero.end-near', count(*) FROM gh1151_endpoint_zero.node
  WHERE ST_Equals(geom, 'POINT(1000000000 0.000001)'::geometry);
ROLLBACK;

-- Original endpoints must also remain exact near existing edges with
-- explicit zero tolerance.
BEGIN;
SELECT NULL FROM topology.createtopology('gh1151_endpoint_zero_edge', 0, 0, FALSE);
SELECT 'gh1151.endpoint-zero-edge.seed', count(*) FROM
TopoGeo_addLinestring('gh1151_endpoint_zero_edge',
  'LINESTRING(999999999 0.000001, 1000000001 0.000001)', 0);
SELECT 'gh1151.endpoint-zero-edge.addline', count(*) FROM
TopoGeo_addLinestring('gh1151_endpoint_zero_edge',
  'LINESTRING(0 0, 1000000000 0)', 0);
SELECT 'gh1151.endpoint-zero-edge.end-exact', count(*) FROM gh1151_endpoint_zero_edge.node
  WHERE ST_Equals(geom, 'POINT(1000000000 0)'::geometry);
SELECT 'gh1151.endpoint-zero-edge.end-projected', count(*) FROM gh1151_endpoint_zero_edge.node
  WHERE ST_Equals(geom, 'POINT(1000000000 0.000001)'::geometry);
ROLLBACK;

-- See https://trac.osgeo.org/postgis/ticket/5568
BEGIN;
SELECT NULL FROM topology.CreateTopology ('t5568');
SELECT NULL FROM topology.TopoGeo_addLinestring('t5568','0102000000030000007A6873CA73782440DE38B01D9CEE4D40438AD46B73782440FEAF5D499CEE4D40588FC2F528782440106D5B2FB5EE4D40');
SELECT NULL FROM topology.TopoGeo_addLinestring('t5568','010200000002000000588FC2F528782440106D5B2FB5EE4D4089058AA63E7824401D9FCAB6B0EE4D40');
SELECT NULL FROM topology.TopoGeo_addLinestring('t5568','01020000000300000089058AA63E7824401D9FCAB6B0EE4D4040A8CCBF35782440B80E7F8CB2EE4D40588FC2F528782440106D5B2FB5EE4D40');
SELECT NULL FROM topology.TopoGeo_addLinestring('t5568','01020000000200000089058AA63E7824401D9FCAB6B0EE4D4084CBFA5C7A7824405CC705259CEE4D40');
SELECT 't5568', 'invalidities at start', array_agg((v)) FROM validatetopology('t5568') v;
SELECT NULL FROM topology.TopoGeo_addLinestring('t5568','01020000000200000084CBFA5C7A7824405CC705259CEE4D407A6873CA73782440DE38B01D9CEE4D40');
SELECT 't5568', 'invalidities at end', array_agg(error) FROM validatetopology('t5568') v;
ROLLBACK;



-- See https://trac.osgeo.org/postgis/ticket/5782
BEGIN;
SELECT NULL FROM topology.CreateTopology ('t5782');
SELECT NULL FROM topology.TopoGeo_addLinestring('t5782',
'LINESTRING(
18.006852310996862 69.0403992633497,
18.00677727099686 69.0404005833497,
18.006780950996863 69.04042744334969,
18.00678831099686 69.0404811833497,
18.00686335099686 69.04047986334969,
18.006864423681307 69.04048768506776)'
);
SELECT NULL FROM topology.TopoGeo_addLinestring('t5782',
'LINESTRING(18.006864423681307 69.04048768506776,
18.00686335099686 69.04047986334969,
18.00678831099686 69.0404811833497,
18.00678463099686 69.0404543133497,
18.00677727099686 69.0404005833497,
18.006852310996862 69.0403992633497,
18.00684863099686 69.04037239334968,
18.00737395099686 69.04036317334969,
18.00737333099686 69.0403586833497)'
);
SELECT '#5782', 'valid_before', * FROM topology.ValidateTopology('t5782');
SELECT NULL FROM topology.TopoGeo_addLinestring('t5782',
'LINESTRING(18.00737333099686 69.0403586833497,
18.00721192099686 69.0403628733497,
18.00705714099686 69.0403605633497,
18.00689347099686 69.0403665833497,
18.00667774099686 69.0403714433497,
18.00653346099686 69.04039085334969,
18.00647305099686 69.0403818633497,
18.00657415099686 69.0404371833497,
18.00668981099686 69.04048704334969,
18.006691126034692 69.04048768506776)'
);
SELECT '#5782', 'valid_after', * FROM topology.ValidateTopology('t5782');
ROLLBACK;

-- See https://trac.osgeo.org/postgis/ticket/5848
SELECT '#5848.invalid', topology.TopoGeo_AddLineStringDetails('invalid',
  'LINESTRING(0 0,10 0)');
SELECT NULL FROM topology.CreateTopology('t5848');
SELECT '#5848.null', event, old_edge, edge, signed_edge
FROM topology.TopoGeo_AddLineStringDetails('t5848', NULL);
SELECT '#5848.empty', count(*)
FROM topology.TopoGeo_AddLineStringDetails('t5848', 'LINESTRING EMPTY');
SELECT '#5848.1', event, old_edge, edge, signed_edge
FROM topology.TopoGeo_AddLineStringDetails('t5848',
  'LINESTRING(0 0,10 0)');
SELECT '#5848.reverse', event, old_edge, edge, signed_edge
FROM topology.TopoGeo_AddLineStringDetails('t5848',
  'LINESTRING(10 0,0 0)');
SELECT '#5848.2', event, old_edge, edge, signed_edge
FROM topology.TopoGeo_AddLineStringDetails('t5848',
  'LINESTRING(5 -5,5 5)')
ORDER BY event, old_edge NULLS FIRST, edge, signed_edge;
SELECT '#5848.3', 'valid', count(*) FROM topology.ValidateTopology('t5848');
SELECT '#5848.max_edges', event, old_edge, edge, signed_edge
FROM topology.TopoGeo_AddLineStringDetails('t5848',
  'LINESTRING(2 -5,2 5)', 0, 1);
SELECT '#5848.after_max_edges', event, old_edge, edge, signed_edge
FROM topology.TopoGeo_AddLineStringDetails('t5848',
  'LINESTRING(2 -5,2 5)', 0, 3)
ORDER BY event, old_edge NULLS FIRST, edge, signed_edge;
SELECT NULL FROM topology.DropTopology('t5848');
SELECT NULL FROM topology.CreateTopology('t5848_endpoint');
SELECT NULL FROM topology.TopoGeo_AddLineString('t5848_endpoint',
  'LINESTRING(0 1e-15,10 1e-15)', 0);
SELECT '#5848.endpoint', event, old_edge, edge, signed_edge
FROM topology.TopoGeo_AddLineStringDetails('t5848_endpoint',
  'LINESTRING(5 -5,5 5)', 0)
ORDER BY event, old_edge NULLS FIRST, edge, signed_edge;
SELECT NULL FROM topology.DropTopology('t5848_endpoint');
SELECT NULL FROM topology.CreateTopology('t5848_overlap');
SELECT NULL FROM topology.TopoGeo_AddLineString('t5848_overlap',
  'LINESTRING(0 1e-15,10 1e-15)');
SELECT '#5848.overlap', event, old_edge, edge, signed_edge
FROM topology.TopoGeo_AddLineStringDetails('t5848_overlap',
  'LINESTRING(5 0,15 0)')
ORDER BY event, old_edge NULLS FIRST, edge, signed_edge;
SELECT NULL FROM topology.DropTopology('t5848_overlap');
SELECT NULL FROM topology.CreateTopology('t5848_neighbor');
SELECT NULL FROM topology.TopoGeo_AddLineString('t5848_neighbor',
  'LINESTRING(0 0,10 0)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('t5848_neighbor',
  'LINESTRING(8 0.2,9 0.2)', 0);
SELECT '#5848.neighbor', event, old_edge, edge, signed_edge
FROM topology.TopoGeo_AddLineStringDetails('t5848_neighbor',
  'LINESTRING(1 -1,1 1)', 0.5)
ORDER BY event, old_edge NULLS FIRST, edge, signed_edge;
SELECT NULL FROM topology.DropTopology('t5848_neighbor');
SELECT NULL FROM topology.CreateTopology('t5848_buf');
SELECT NULL FROM topology.TopoGeo_AddLineString('t5848_buf',
  'LINESTRING(0 0,10 0)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('t5848_buf',
  'LINESTRING(1.2 0.2,1.4 0.2)', 0);
SELECT '#5848.buf', event, old_edge, edge, signed_edge
FROM topology.TopoGeo_AddLineStringDetails('t5848_buf',
  'LINESTRING(1 -1,1 0.3)', 0.5)
ORDER BY event, old_edge NULLS FIRST, edge, signed_edge;
SELECT NULL FROM topology.DropTopology('t5848_buf');
SELECT NULL FROM topology.CreateTopology('t5848_multi');
SELECT NULL FROM topology.TopoGeo_AddLineString('t5848_multi',
  'LINESTRING(0 0,10 0)');
SELECT '#5848.multi', event, old_edge, edge, signed_edge
FROM topology.TopoGeo_AddLineStringDetails('t5848_multi',
  'LINESTRING(2 -1,2 1,8 1,8 -1)')
ORDER BY event, old_edge NULLS FIRST, edge, signed_edge;
SELECT '#5848.multi_valid', count(*) FROM topology.ValidateTopology('t5848_multi');
SELECT NULL FROM topology.DropTopology('t5848_multi');
SELECT NULL FROM topology.CreateTopology('t5848_prep');
SET search_path = public;
PREPARE t5848_add_details(varchar, geometry) AS
  SELECT '#5848.prepare', event, old_edge, edge, signed_edge
  FROM topology.TopoGeo_AddLineStringDetails($1, $2)
  ORDER BY event, old_edge NULLS FIRST, edge, signed_edge;
EXECUTE t5848_add_details('t5848_prep', 'LINESTRING(0 0,10 0)');
EXECUTE t5848_add_details('t5848_prep', 'LINESTRING(5 -5,5 5)');
DEALLOCATE t5848_add_details;
RESET search_path;
SELECT NULL FROM topology.DropTopology('t5848_prep');
SELECT NULL FROM topology.CreateTopology('t5848_tlist');
SELECT '#5848.tlist.1', (topology.TopoGeo_AddLineStringDetails('t5848_tlist',
  'LINESTRING(0 0,10 0)')).*;
SELECT '#5848.tlist.2', event, old_edge, edge, signed_edge
FROM (
  SELECT (topology.TopoGeo_AddLineStringDetails('t5848_tlist',
    'LINESTRING(5 -5,5 5)')).*
) s
ORDER BY event, old_edge NULLS FIRST, edge, signed_edge;
SELECT NULL FROM topology.DropTopology('t5848_tlist');
SELECT NULL FROM topology.CreateTopology('t5848_retrace1_ref');
SELECT NULL FROM topology.CreateTopology('t5848_retrace1_det');
WITH ref AS (
  SELECT array_agg(e ORDER BY ord) AS edges,
         array_agg(e ORDER BY e) AS sorted_edges
  FROM topology.TopoGeo_AddLineString('t5848_retrace1_ref',
    'LINESTRING(0 0,1 0,0 0)') WITH ORDINALITY AS t(e, ord)
), det AS (
  SELECT array_agg(signed_edge ORDER BY ord) FILTER (WHERE event = 'input') AS edges,
         array_agg(signed_edge ORDER BY signed_edge) FILTER (WHERE event = 'input') AS sorted_edges,
         count(*) FILTER (WHERE event = 'split') AS nsplits
  FROM topology.TopoGeo_AddLineStringDetails('t5848_retrace1_det',
    'LINESTRING(0 0,1 0,0 0)') WITH ORDINALITY AS t(event, old_edge, edge, signed_edge, ord)
)
SELECT '#5848.retrace.1', ref.edges = det.edges, ref.sorted_edges = det.sorted_edges, det.nsplits
FROM ref, det;
SELECT '#5848.retrace.1.valid', count(*) FROM topology.ValidateTopology('t5848_retrace1_det');
SELECT NULL FROM topology.DropTopology('t5848_retrace1_ref');
SELECT NULL FROM topology.DropTopology('t5848_retrace1_det');
SELECT NULL FROM topology.CreateTopology('t5848_retrace2_ref');
SELECT NULL FROM topology.CreateTopology('t5848_retrace2_det');
WITH ref AS (
  SELECT array_agg(e ORDER BY ord) AS edges,
         array_agg(e ORDER BY e) AS sorted_edges
  FROM topology.TopoGeo_AddLineString('t5848_retrace2_ref',
    'LINESTRING(0 0,1 0,0 0,0 1)') WITH ORDINALITY AS t(e, ord)
), det AS (
  SELECT array_agg(signed_edge ORDER BY ord) FILTER (WHERE event = 'input') AS edges,
         array_agg(signed_edge ORDER BY signed_edge) FILTER (WHERE event = 'input') AS sorted_edges,
         count(*) FILTER (WHERE event = 'split') AS nsplits
  FROM topology.TopoGeo_AddLineStringDetails('t5848_retrace2_det',
    'LINESTRING(0 0,1 0,0 0,0 1)') WITH ORDINALITY AS t(event, old_edge, edge, signed_edge, ord)
)
SELECT '#5848.retrace.2', ref.edges = det.edges, ref.sorted_edges = det.sorted_edges, det.nsplits
FROM ref, det;
SELECT '#5848.retrace.2.valid', count(*) FROM topology.ValidateTopology('t5848_retrace2_det');
SELECT NULL FROM topology.DropTopology('t5848_retrace2_ref');
SELECT NULL FROM topology.DropTopology('t5848_retrace2_det');
SELECT NULL FROM topology.CreateTopology('t5848_chain');
SELECT NULL FROM topology.TopoGeo_AddLineString('t5848_chain',
  'LINESTRING(0 0,20 0)');
SELECT '#5848.chain', event, old_edge, edge, signed_edge
FROM topology.TopoGeo_AddLineStringDetails('t5848_chain',
  'LINESTRING(2 -1,2 1,4 1,4 -1,6 -1,6 1,8 1,8 -1,10 -1,10 1)')
ORDER BY event, old_edge NULLS FIRST, edge, signed_edge;
SELECT '#5848.chain_valid', count(*) FROM topology.ValidateTopology('t5848_chain');
SELECT NULL FROM topology.DropTopology('t5848_chain');
SELECT NULL FROM topology.CreateTopology('t5848_multi_edge');
SELECT NULL FROM topology.TopoGeo_AddLineString('t5848_multi_edge', 'LINESTRING(0 0,10 0)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t5848_multi_edge', 'LINESTRING(0 2,10 2)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t5848_multi_edge', 'LINESTRING(0 4,10 4)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t5848_multi_edge', 'LINESTRING(0 6,10 6)');
SELECT '#5848.multi_edge', event, old_edge, edge, signed_edge
FROM topology.TopoGeo_AddLineStringDetails('t5848_multi_edge',
  'LINESTRING(3 -1,3 7,7 7,7 -1)')
ORDER BY event, old_edge NULLS FIRST, edge, signed_edge;
SELECT '#5848.multi_edge_valid', count(*) FROM topology.ValidateTopology('t5848_multi_edge');
SELECT NULL FROM topology.DropTopology('t5848_multi_edge');
SELECT NULL FROM topology.CreateTopology('t5848_limit1');
SELECT NULL FROM topology.TopoGeo_AddLineString('t5848_limit1', 'LINESTRING(0 0,10 0)');
SELECT '#5848.limit1', count(*) FROM (
  SELECT * FROM topology.TopoGeo_AddLineStringDetails('t5848_limit1',
    'LINESTRING(5 -5,5 5)') LIMIT 1
) q;
SELECT '#5848.limit1_after', event, old_edge, edge, signed_edge
FROM topology.TopoGeo_AddLineStringDetails('t5848_limit1',
  'LINESTRING(2 -5,2 5)')
ORDER BY event, old_edge NULLS FIRST, edge, signed_edge;
SELECT NULL FROM topology.DropTopology('t5848_limit1');
SELECT NULL FROM topology.CreateTopology('t5848_err');
SELECT NULL FROM topology.TopoGeo_AddLineString('t5848_err', 'LINESTRING(0 0,10 0)');
DO $$
BEGIN
  PERFORM * FROM topology.TopoGeo_AddLineStringDetails('t5848_err',
    'LINESTRING(2 -1,2 1,8 1,8 -1)', 0, 1);
EXCEPTION WHEN OTHERS THEN
  NULL;
END $$;
SELECT '#5848.after_subxact_err', event, old_edge, edge, signed_edge
FROM topology.TopoGeo_AddLineStringDetails('t5848_err',
  'LINESTRING(5 -5,5 5)')
ORDER BY event, old_edge NULLS FIRST, edge, signed_edge;
SELECT NULL FROM topology.DropTopology('t5848_err');
SELECT NULL FROM topology.CreateTopology('outer373');
SELECT NULL FROM topology.CreateTopology('inner373');
SELECT NULL FROM topology.TopoGeo_AddLineString('inner373', 'LINESTRING(0 0, 10 0)');
CREATE FUNCTION public.trig_split_inner373() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
  PERFORM topology.ST_ModEdgeSplit('inner373', 1, 'POINT(5 0)');
  RETURN NULL;
END;
$$;
CREATE TRIGGER trig_split_inner373
  AFTER INSERT ON outer373.edge_data
  FOR EACH ROW
  EXECUTE FUNCTION public.trig_split_inner373();
SELECT '#5848.trigger_modedgesplit', event, old_edge, edge, signed_edge
FROM topology.TopoGeo_AddLineStringDetails('outer373', 'LINESTRING(0 0, 5 0)')
ORDER BY event, old_edge NULLS FIRST, edge, signed_edge;
SELECT '#5848.trigger_modedgesplit_inner_edges', count(*) FROM inner373.edge_data;
DROP TRIGGER trig_split_inner373 ON outer373.edge_data;
DROP FUNCTION public.trig_split_inner373();
SELECT NULL FROM topology.DropTopology('outer373');
SELECT NULL FROM topology.DropTopology('inner373');
SELECT NULL FROM topology.CreateTopology('outer373');
SELECT NULL FROM topology.CreateTopology('inner373');
SELECT NULL FROM topology.TopoGeo_AddLineString('outer373', 'LINESTRING(0 0, 10 0)');
SELECT NULL FROM topology.TopoGeo_AddLineString('inner373', 'LINESTRING(0 0, 10 0)');
SELECT NULL FROM topology.TopoGeo_AddLineString('inner373', 'LINESTRING(0 2, 10 2)');
CREATE TEMP TABLE inner373_details (
  event text,
  old_edge bigint,
  edge bigint,
  signed_edge bigint
);
CREATE FUNCTION public.trig_nested_details373() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
  IF NEW.edge_id = 2 THEN
    INSERT INTO inner373_details
    SELECT * FROM topology.TopoGeo_AddLineStringDetails('inner373', 'LINESTRING(5 -1, 5 3)');
    BEGIN
      PERFORM * FROM topology.TopoGeo_AddLineStringDetails('inner373', 'LINESTRING(2 -1, 2 3)', 0, 0);
    EXCEPTION WHEN OTHERS THEN
      NULL;
    END;
  END IF;
  RETURN NULL;
END;
$$;
CREATE TRIGGER trig_nested_details373
  AFTER INSERT ON outer373.edge_data
  FOR EACH ROW
  EXECUTE FUNCTION public.trig_nested_details373();
SELECT '#5848.trigger_nested_outer', event, old_edge, edge, signed_edge
FROM topology.TopoGeo_AddLineStringDetails('outer373', 'LINESTRING(5 -5, 5 5)')
ORDER BY event, old_edge NULLS FIRST, edge, signed_edge;
SELECT '#5848.trigger_nested_inner', event, old_edge, edge, signed_edge
FROM inner373_details
ORDER BY event, old_edge NULLS FIRST, edge, signed_edge;
CREATE OR REPLACE FUNCTION public.trig_nested_details373() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
  PERFORM * FROM topology.TopoGeo_AddLineStringDetails('inner373', 'LINESTRING(2 -1, 2 3)', 0, 0);
  RETURN NULL;
END;
$$;
SELECT '#5848.trigger_nested_uncaught', event, old_edge, edge, signed_edge
FROM topology.TopoGeo_AddLineStringDetails('outer373', 'LINESTRING(2 -5, 2 5)');
SELECT '#5848.trigger_nested_uncaught_after', event, old_edge, edge, signed_edge
FROM topology.TopoGeo_AddLineStringDetails('inner373', 'LINESTRING(7 -1, 7 3)')
ORDER BY event, old_edge NULLS FIRST, edge, signed_edge;
DROP TRIGGER trig_nested_details373 ON outer373.edge_data;
DROP FUNCTION public.trig_nested_details373();
DROP TABLE inner373_details;
SELECT NULL FROM topology.DropTopology('outer373');
SELECT NULL FROM topology.DropTopology('inner373');
SELECT NULL FROM topology.CreateTopology('same373');
SELECT NULL FROM topology.TopoGeo_AddLineString('same373', 'LINESTRING(0 0, 10 0)');
CREATE FUNCTION public.trig_reentrant_same373() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
  PERFORM topology.ST_NewEdgesSplit('same373', 1, 'POINT(2 0)');
  RETURN NULL;
END;
$$;
CREATE TRIGGER trig_reentrant_same373
  AFTER INSERT ON same373.edge_data
  FOR EACH ROW
  EXECUTE FUNCTION public.trig_reentrant_same373();
DO $$
BEGIN
  PERFORM * FROM topology.TopoGeo_AddLineStringDetails('same373', 'LINESTRING(5 -5, 5 5)');
EXCEPTION WHEN OTHERS THEN
  RAISE EXCEPTION '%', regexp_replace(SQLERRM, E'^([[:alnum:]_]+: )\\[[^]]+\\] ', E'\\1');
END $$;
SELECT '#5848.trigger_reentrant_after_err_edges', count(*) FROM same373.edge_data;
CREATE OR REPLACE FUNCTION public.trig_reentrant_same373() RETURNS trigger LANGUAGE plpgsql AS $$
DECLARE
  n integer;
BEGIN
  SELECT count(*) INTO n FROM same373.edge_data;
  BEGIN
    PERFORM topology.ST_NewEdgesSplit('same373', 1, 'POINT(2 0)');
  EXCEPTION WHEN OTHERS THEN
    NULL;
  END;
  RETURN NULL;
END;
$$;
CREATE TEMP TABLE same373_details AS
SELECT * FROM topology.TopoGeo_AddLineStringDetails('same373', 'LINESTRING(5 -5, 5 5)');
SELECT '#5848.trigger_reentrant_caught', event, old_edge, edge, signed_edge
FROM same373_details
ORDER BY event, old_edge NULLS FIRST, edge, signed_edge;
SELECT '#5848.trigger_reentrant_caught_exists',
  count(*) > 0 AND bool_and(e.edge_id IS NOT NULL)
FROM same373_details d
LEFT JOIN same373.edge_data e ON e.edge_id = d.edge;
SELECT '#5848.trigger_reentrant_caught_valid', count(*) FROM topology.ValidateTopology('same373');
DROP TABLE same373_details;
DROP TRIGGER trig_reentrant_same373 ON same373.edge_data;
DROP FUNCTION public.trig_reentrant_same373();
SELECT NULL FROM topology.DropTopology('same373');
SELECT NULL FROM topology.CreateTopology('rup373');
SELECT NULL FROM topology.TopoGeo_AddLineString('rup373', 'LINESTRING(0 0, 10 0)');
CREATE FUNCTION public.trig_rup373() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
  IF ST_YMax(NEW.geom) > 0.5 THEN
    PERFORM topology.RemoveUnusedPrimitives('rup373', ST_Expand('POINT(8 0)'::geometry, 0.5));
  END IF;
  RETURN NULL;
END;
$$;
CREATE TRIGGER trig_rup373
  AFTER INSERT ON rup373.edge_data
  FOR EACH ROW
  EXECUTE FUNCTION public.trig_rup373();
SELECT * FROM topology.TopoGeo_AddLineStringDetails('rup373', 'LINESTRING(5 -1, 5 1)');
SELECT '#5848.rup373_edges', array_agg(edge_id ORDER BY edge_id) FROM rup373.edge_data;
SELECT '#5848.rup373_valid', count(*) FROM topology.ValidateTopology('rup373');
DROP TRIGGER trig_rup373 ON rup373.edge_data;
DROP FUNCTION public.trig_rup373();
SELECT NULL FROM topology.DropTopology('rup373');
SELECT NULL FROM topology.CreateTopology('rup373_other');
SELECT NULL FROM topology.TopoGeo_AddLineString('rup373_other', 'LINESTRING(100 0, 110 0)');
CREATE FUNCTION public.trig_rup373_other() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
  PERFORM topology.RemoveUnusedPrimitives('rup373_other', ST_Expand('POINT(105 0)'::geometry, 1));
  RETURN NULL;
END;
$$;
CREATE TRIGGER trig_rup373_other
  AFTER INSERT ON rup373_other.edge_data
  FOR EACH ROW
  EXECUTE FUNCTION public.trig_rup373_other();
CREATE TEMP TABLE rup373_other_details AS
SELECT * FROM topology.TopoGeo_AddLineStringDetails('rup373_other', 'LINESTRING(0 0, 10 0)');
SELECT '#5848.rup373_other_details', event, old_edge, edge, signed_edge
FROM rup373_other_details
ORDER BY event, old_edge NULLS FIRST, edge, signed_edge;
SELECT '#5848.rup373_other_exists',
  count(*) > 0 AND bool_and(e.edge_id IS NOT NULL)
FROM rup373_other_details d
LEFT JOIN rup373_other.edge_data e ON e.edge_id = d.edge;
SELECT '#5848.rup373_other_edges', array_agg(edge_id ORDER BY edge_id) FROM rup373_other.edge_data;
SELECT '#5848.rup373_other_valid', count(*) FROM topology.ValidateTopology('rup373_other');
DROP TABLE rup373_other_details;
DROP TRIGGER trig_rup373_other ON rup373_other.edge_data;
DROP FUNCTION public.trig_rup373_other();
SELECT NULL FROM topology.DropTopology('rup373_other');
SELECT NULL FROM topology.CreateTopology('rup "373"');
SELECT NULL FROM topology.TopoGeo_AddLineString('rup "373"', 'LINESTRING(0 0, 10 0)');
CREATE FUNCTION public.trig_rup373_quoted() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
  IF ST_YMax(NEW.geom) > 0.5 THEN
    PERFORM topology.RemoveUnusedPrimitives('rup "373"', ST_Expand('POINT(8 0)'::geometry, 0.5));
  END IF;
  RETURN NULL;
END;
$$;
CREATE TRIGGER trig_rup373_quoted
  AFTER INSERT ON "rup ""373""".edge_data
  FOR EACH ROW
  EXECUTE FUNCTION public.trig_rup373_quoted();
SELECT '#5848.rup373_quoted_ok', event, old_edge, edge, signed_edge
FROM topology.TopoGeo_AddLineStringDetails('rup "373"', 'LINESTRING(20 0, 30 0)')
ORDER BY event, old_edge NULLS FIRST, edge, signed_edge;
SELECT * FROM topology.TopoGeo_AddLineStringDetails('rup "373"', 'LINESTRING(5 -1, 5 1)');
SELECT '#5848.rup373_quoted_edges', array_agg(edge_id ORDER BY edge_id) FROM "rup ""373""".edge_data;
SELECT '#5848.rup373_quoted_valid', count(*) FROM topology.ValidateTopology('rup "373"');
DROP TRIGGER trig_rup373_quoted ON "rup ""373""".edge_data;
DROP FUNCTION public.trig_rup373_quoted();
SELECT NULL FROM topology.DropTopology('rup "373"');

-- See https://trac.osgeo.org/postgis/ticket/5993
SELECT NULL FROM topology.CreateTopology ('t5993');
SELECT NULL FROM topology.TopoGeo_addLinestring('t5993',
'LINESTRING(0 2, 100 2)'
);
-- We expect this to succeed, as we added no new edges
SELECT '#5993.0', 'existing-data', count(*) FROM topology.TopoGeo_addLinestring('t5993',
  'LINESTRING(0 2,100 2)', max_edges => 0
);
-- This should fail because the existing edge is split
-- creating a new edge while we limit to 0
SELECT '#5993.1', 'single-split', count(*) FROM topology.TopoGeo_addLinestring('t5993',
  'LINESTRING(0 2,80 2)', max_edges => 0
);
-- This should fail because the existing edge is split
-- creating two new edge while we limit to 1
SELECT '#5993.2', 'double-split-off-limit', count(*) FROM topology.TopoGeo_addLinestring('t5993',
  'LINESTRING(10 2,80 2)', max_edges => 1
);
-- This should succeed because the existing edge is split
-- creating two new edge while we limit to 1
SELECT '#5993.3', 'double-split-in-limit', count(*) FROM topology.TopoGeo_addLinestring('t5993',
  'LINESTRING(10 2,80 2)', max_edges => 2
);
-- This should fail because the existing edge is snap-split
-- creating two new edge while we limit to 1
SELECT '#5993.4', 'snap-split-off-limit', * FROM topology.TopoGeo_addLinestring('t5993',
  ST_MakeLine(ST_MakePoint(5, 0), ST_MakePoint(5, 2 - 1e-20)),
  max_edges => 1,
  tolerance => 2
);
SELECT NULL FROM topology.DropTopology ('t5993');

-- Reduced from Trac #5864 attachment SQL LINE 33, 318 and 642.
SELECT NULL FROM topology.CreateTopology ('t5864', 4258);
SELECT '#5864.1', ARRAY(SELECT abs(topogeo_addlinestring) FROM topology.TopoGeo_AddLinestring('t5864', '0102000020A2100000B1000000E409F26AAE2D27404E1F623BBBBE4D40026577EE212E274024327DFCBBBE4D40784D221E232E27406D49730CB9BE4D407E2C70383A2E2740BA2F1F33B9BE4D40F6141B683B2E274092C02A43B6BE4D40EE35CD4D242E274045DA7E1CB6BE4D408EF1220C292E2740A41DAD5CAABE4D4094D07026402E2740628A4383AABE4D409461C6A2492E27402111A00393BE4D409A4014BD602E2740E07D362A93BE4D40FE15147B652E27403FC1646A87BE4D4004F561957C2E2740FD2DFB9087BE4D403EF7B6C47D2E2740D5BE06A184BE4D4008F0AEDE942E2740942B9DC784BE4D4080D8590E962E27406BBCA8D781BE4D404AD15128AD2E27402A293FFE81BE4D40ACA651E6B12E2740FAF2573E76BE4D40769F4900C92E2740B95FEE6476BE4D40288A495FCB2E27406881058570BE4D405E915145B42E2740AA146F5E70BE4D40366BFB61BB2E2740B979B4BE5EBE4D400264F37BD22E274077E64AE55EBE4D403C6648ABD32E27404F7756F55BBE4D40065F40C5EA2E27400EE4EC1B5CBE4D40426195F4EB2E2740E574F82B59BE4D40B24EF3DAD42E27402708620559BE4D409E3B4869D82E274020416F3550BE4D402E4EEA82EF2E2740DEAD055C50BE4D40B8494024ED2E2740BD05043C56BE4D40465CE23D042F2740EDF8846256BE4D409671E2DE012F2740CC5083425CBE4D40606ADAF8182F27408ABD19695CBE4D40EA65309A162F2740DB9B024962BE4D407A78D2B32D2F27409908996F62BE4D40528928F6282F27403AC56A2F6EBE4D40C27686DC112F27407C58D4086EBE4D40D689314E0E2F2740F4A5B1D876BE4D40A2822968252F2740B21248FF76BE4D406680D438242F2740DB813CEF79BE4D403079CC523B2F274099EED2157ABE4D40448C77C4372F2740123CB0E582BE4D400E856FDE4E2F2740D0A8460C83BE4D409880C57F4C2F274020872FEC88BE4D40CE87CD65352F2740F193AEC588BE4D40589F2236342F27401903A3B58BBE4D405E7E70504B2F274049F623DC8BBE4D40247C1B214A2F274000DF2DCC8EBE4D401E9DCD06332F2740417297A58EBE4D40A89823A8302F27409250808594BE4D4072911BC2472F274050BD16AC94BE4D40368FC692462F2740782C0B9C97BE4D4008670CC7742F2740668C22E997BE4D40F46E0E4C6B2F2740367FDB68AFBE4D40FA4D5C66822F2740F5EB718FAFBE4D40C04B0737812F27401D5B667FB2BE4D40C62A5551982F2740DBC7FCA5B2BE4D405026ABF2952F27402CA6E585B8BE4D4062C39441DB2F2740D87293F9B8BE4D4024168FD7EB2F274017E51FDA8FBE4D402AF5DCF102302740D551B60090BE4D40141A30DE083027407EACDA5081BE4D40E01228F81F3027403C19717781BE4D401A157D272130274014AA7C877EBE4D40E40D754138302740439DFDAD7EBE4D40AA0B2012373027406C0CF29D81BE4D403EFD0F4665302740E8E51EEB81BE4D4040E1101764302740115513DB84BE4D400ADA08317B3027404048940185BE4D4044DC5D607C30274018D99F1182BE4D4010D5557A93302740D645363882BE4D408411FE3698302740A70F4F7876BE4D404E0AF650AF302740657CE59E76BE4D4088284AAFB13027408624E7BE70BE4D40BE2F52959A3027405631669870BE4D40BE4B51C49B3027402EC271A86DBE4D40F45259AA843027407055DB816DBE4D406873023888302740F707FEB164BE4D40F885A4519F302740B67494D864BE4D4032A4F8AFA1302740D71C96F85EBE4D40FC9CF0C9B830274095892C1F5FBE4D4036BB4428BB30274045AB433F59BE4D406CC24C0EA4302740863EAD1859BE4D40A8C4A13DA53027405ECFB82856BE4D40DCCBA9238E3027402EDC370256BE4D4018CEFE528F30274077F32D1253BE4D404CD50639783027404800ADEB52BE4D4088F35A977A302740F821C40B4DBE4D40F8E0B87D6330274039B52DE54CBE4D40321B0C0B67302740C167501544BE4D40A4086AF14F30274002FBB9EE43BE4D40DE0ABF2051302740DA8BC5FE40BE4D4084FF24ED22302740EC2BAEB140BE4D40C0017A1C24302740C4BCB9C13DBE4D4030EFD7020D3027400550239B3DBE4D406CF12C320E302740DDE02EAB3ABE4D40A0F83418F72F27401F7498843ABE4D4066DAE0B9F42F2740FECB966440BE4D40D8C73EA0DD2F2740405F003E40BE4D409CC5E970DC2F274068CEF42D43BE4D400EB34757C52F2740A9615E0743BE4D40D2B0F227C42F2740D2D052F745BE4D40449E500EAD2F2740A2DDD1D045BE4D40089CFBDEAB2F2740CA4CC6C048BE4D407A8959C5942F27400CE02F9A48BE4D400485AF66922F27405CBE187A4EBE4D403A8CB74C7B2F27409E5182534EBE4D40B09061AB7D2F27404D73997348BE4D40207EBF91662F27401E80184D48BE4D40D284BE1F6A2F274016B9257D3FBE4D4060976039812F2740D525BCA33FBE4D40109E5FC7842F27405CD8DED336BE4D40A0B001E19B2F27401B4575FA36BE4D403CDC535BA52F27404A52BC7A1FBE4D40E8AF07428E2F27408CE525541FBE4D4024B25C718F2F2740647631641CBE4D40949FBA57782F2740A5099B3D1CBE4D40D0A10F87792F27407D9AA64D19BE4D407C75C36D622F2740BF2D102719BE4D40B677189D632F274097BE1B3716BE4D40286576834C2F2740D851851016BE4D406267CBB24D2F2740B0E2902013BE4D40DACF444DF12E274045A94C8612BE4D4014D2997CF22E27401D3A58960FBE4D4086BFF762DB2E27405ECDC16F0FBE4D40FCA7A292DC2E2740365ECD7F0CBE4D406C950079C52E274078F136590CBE4D405A825507C92E2740702A448903BE4D40065609EEB12E27404137C36203BE4D40DE2FB30AB92E2740C122F3C2F1BD4D40325CFF23D02E2740808F89E9F1BD4D400A52A86FD82E2740D70BC559DDBD4D40F20BB256C12E2740199F2E33DDBD4D4068105CB5C32E2740C9C04553D7BD4D4050CA659CAC2E27400A54AF2CD7BD4D408ACCBACBAD2E2740E2E4BA3CD4BD4D407286C4B2962E274024782416D4BD4D402471C411992E2740D3993B36CEBD4D4036464994252E27401B7A4B75CDBD4D40845B4935232E27406B583455D3BD4D409CA13F4E3A2E27402AC5CA7BD3BD4D404EDFEA01322E2740D2488F0BE8BD4D406625E11A492E274090B52532E8BD4D4078388C8C452E274009030302F1BD4D40CC64D8A55C2E2740C76F9928F1BD4D40567C2D765B2E2740F0DE8D18F4BD4D40AAA8798F722E2740AE4B243FF4BD4D40F8BD7930702E2740FE290D1FFABD4D40A4912D17592E274040BD76F8F9BD4D40DEE62D9B4F2E274010B02F7811BE4D408CBAE181382E27405243995111BE4D4064E736F3342E2740CA9076211ABE4D40B613830C4C2E274089FD0C481ABE4D40062983AD492E2740D9DBF52720BE4D40943B25C7602E274097488C4E20BE4D4030D5CF8C522E274008F8168E43BE4D40A2C22D733B2E27404A8B806743BE4D40F0D72D14392E27409A69694749BE4D4026DF35FA212E2740DCFCD22049BE4D40EADCE0CA202E2740046CC7104CBE4D405CCA3EB1092E274046FF30EA4BBE4D40E6E19381082E27406E6E25DA4EBE4D4074F4359B1F2E27402CDBBB004FBE4D40387D8A1E162E27406E545F8066BE4D40027682382D2E2740BB3A0BA766BE4D40284381FD1E2E27409D7080E689BE4D405C4A89E3072E2740DE03EABF89BE4D4070793384052E27402FE2D29F8FBE4D40A6803B6AEE2D274070753C798FBE4D402E98903AED2D274099E4306992BE4D40649F9820D62D2740DA779A4292BE4D402844ECD2CD2D2740F38149D2A6BE4D4022659EB8B62D27403515B3ABA6BE4D4034944859B42D274085F39B8BACBE4D402EB5FA3E9D2D2740C7860565ACBE4D4054134F80982D27406743D724B8BE4D405AF29C9AAF2D274026B06D4BB8BE4D40E409F26AAE2D27404E1F623BBBBE4D40'::geometry, 0));
SELECT '#5864.2', ARRAY(SELECT abs(topogeo_addlinestring) FROM topology.TopoGeo_AddLinestring('t5864', '0102000020A21000003300000016D1C30B402F27404167AB31E1BE4D40A03A595B852F2740ED3359A5E1BE4D40DA3CAE8A862F2740C5C464B5DEBE4D40D45D60706F2F27400658CE8EDEBE4D404A620ACF712F2740B679E5AED8BE4D404483BCB45A2F2740F80C4F88D8BE4D40BA8766135D2F2740A72E66A8D2BE4D40C066B42D742F2740669BFCCED2BE4D40364F5F5D752F27403E2C08DFCFBE4D40420DFB91A32F27402C8C1F2CD0BE4D40B811A5F0A52F2740DBAD364CCABE4D40FAD6480BBD2F27409A1ACD72CABE4D4070DBF269BF2F2740493CE492C4BE4D406AFCA44FA82F27408BCF4D6CC4BE4D40A4FEF97EA92F27406360597CC1BE4D4064395664922F2740A4F3C255C1BE4D4028370135912F2740CC62B745C4BE4D402258B31A7A2F27409D6F361FC4BE4D40985C5D797C2F2740BE17383FBEBE4D40DA210194932F27407C84CE65BEBE4D408A280022972F27400437F195B5BE4D408449B207802F274045CA5A6FB5BE4D400E4508A97D2F274095A8434FBBBE4D40CE7F648E662F2740D73BAD28BBBE4D40587BBA2F642F2740B693AB08C1BE4D40529C6C154D2F2740F82615E2C0BE4D40169A17E64B2F2740209609D2C3BE4D40C816D896062F2740E54F465EC3BE4D408E148367052F27400DBF3A4EC6BE4D404C4FDF4CEE2E27404E52A427C6BE4D40124D8A1DED2E274077C19817C9BE4D400C6E3C03D62E2740B85402F1C8BE4D4046709132D72E274090E50D01C6BE4D4040914318C02E2740D27877DAC5BE4D40B679EE47C12E2740A90983EAC2BE4D4068F6AEF87B2E27406EC3BF76C2BE4D40F20D04C97A2E27409632B466C5BE4D40EC2EB6AE632E2740D8C51D40C5BE4D403A44B64F612E274028A40620CBBE4D404023046A782E2740E7109D46CBBE4D40CA3A593A772E27400F809136CEBE4D400C00FD548E2E2740CDEC275DCEBE4D40961752258D2E274084D5314DD1BE4D402460358FE92E27407E888BE7D1BE4D40AE778A5FE82E2740A6F77FD7D4BE4D40F61B7C94162F274023D1AC24D5BE4D40BC192765152F27404B40A114D8BE4D40C2F8747F2C2F27400AAD373BD8BE4D4086F61F502B2F2740321C2C2BDBBE4D40C8BBC36A422F2740610FAD51DBBE4D4016D1C30B402F27404167AB31E1BE4D40'::geometry, 0));
-- GEOS can node the third line into different valid edge sets. Check that
-- it returns existing edges, and validate the resulting topology below.
CREATE TEMP TABLE t5864_added AS
SELECT abs(edge_id) AS edge_id
FROM topology.TopoGeo_AddLinestring('t5864', '0102000020A21000000B0000002258B31A7A2F27409D6F361FC4BE4D4028370135912F2740CC62B745C4BE4D4064395664922F2740A4F3C255C1BE4D40A4FEF97EA92F27406360597CC1BE4D401A03A4DDAB2F27401282709CBBBE4D4020E2F1F7C22F2740D1EE06C3BBBE4D405CE44627C42F27401A06FDD2B8BE4D405026ABF2952F27402CA6E585B8BE4D40DA210194932F27407C84CE65BEBE4D40985C5D797C2F2740BE17383FBEBE4D402258B31A7A2F27409D6F361FC4BE4D40'::geometry, 0) AS added(edge_id);
SELECT '#5864.3', count(*) > 0 AND bool_and(edge.edge_id IS NOT NULL)
FROM t5864_added AS added
LEFT JOIN t5864.edge_data AS edge USING (edge_id);
DROP TABLE t5864_added;
SELECT '#5864.valid', count(*) FROM topology.ValidateTopology('t5864');
SELECT NULL FROM topology.DropTopology ('t5864');


-- See https://trac.osgeo.org/postgis/ticket/5990
SELECT NULL FROM topology.CreateTopology ('t5990');
WITH added AS (
  SELECT NULL
  FROM generate_series(1, 20) AS x
  CROSS JOIN LATERAL topology.TopoGeo_AddLineString('t5990',
    ST_MakeLine(ST_MakePoint(x, 0), ST_MakePoint(x, 1))) AS e
)
SELECT '#5990.0', 'nodes', count(*) FROM added;
WITH inserted AS (
  SELECT e, ord
  FROM topology.TopoGeo_AddLineString('t5990',
    ST_MakeLine(ST_MakePoint(0, 0), ST_MakePoint(21, 0))) WITH ORDINALITY AS inserted(e, ord)
)
SELECT '#5990.1', 'line-pieces', count(*), array_agg(e ORDER BY ord) FROM inserted;
SELECT '#5990.2', 'valid', count(*) FROM topology.ValidateTopology('t5990');
SELECT '#5990.3', 'edges', count(*) FROM t5990.edge_data;
SELECT NULL FROM topology.DropTopology ('t5990');

SELECT NULL FROM topology.CreateTopology ('t5990_closed');
SELECT '#5990.4', 'node', topology.TopoGeo_AddPoint('t5990_closed', ST_MakePoint(1, 0));
SELECT '#5990.5', 'node', topology.TopoGeo_AddPoint('t5990_closed', ST_MakePoint(1, 1));
WITH inserted AS (
  SELECT e, ord
  FROM topology.TopoGeo_AddLineString('t5990_closed',
    ST_GeomFromText('LINESTRING(0 0,2 0,2 1,0 1,0 0)')) WITH ORDINALITY AS inserted(e, ord)
)
SELECT '#5990.6', 'closed-line-pieces', count(*), array_agg(e ORDER BY ord) FROM inserted;
SELECT '#5990.7', 'closed-line-geoms', array_agg(ST_AsText(geom) ORDER BY edge_id) FROM t5990_closed.edge_data;
SELECT '#5990.8', 'valid', count(*) FROM topology.ValidateTopology('t5990_closed');
SELECT NULL FROM topology.DropTopology ('t5990_closed');

SELECT NULL FROM topology.CreateTopology ('t5990_snap_closed');
SELECT '#5990.9', 'snapped-start', topology.TopoGeo_AddPoint('t5990_snap_closed', ST_MakePoint(0.1, 0));
SELECT '#5990.10', 'split-node', topology.TopoGeo_AddPoint('t5990_snap_closed', ST_MakePoint(1, 0));
WITH inserted AS (
  SELECT e, ord
  FROM topology.TopoGeo_AddLineString('t5990_snap_closed',
    ST_GeomFromText('LINESTRING(0 0,2 0,2 1,0 1,0 0)'), tolerance => 0.2) WITH ORDINALITY AS inserted(e, ord)
)
SELECT '#5990.11', 'snap-closed-pieces', count(*), array_agg(e ORDER BY ord) FROM inserted;
SELECT '#5990.12', 'snap-closed-geoms', array_agg(ST_AsText(geom) ORDER BY edge_id) FROM t5990_snap_closed.edge_data;
SELECT '#5990.13', 'valid', count(*) FROM topology.ValidateTopology('t5990_snap_closed');
SELECT NULL FROM topology.DropTopology ('t5990_snap_closed');

SELECT NULL FROM topology.CreateTopology ('t5990_snap_split_closed');
SELECT '#5990.14', 'snapped-start', topology.TopoGeo_AddPoint('t5990_snap_split_closed', ST_MakePoint(0.1, 0));
SELECT '#5990.15', 'split-node', topology.TopoGeo_AddPoint('t5990_snap_split_closed', ST_MakePoint(1, 1));
WITH inserted AS (
  SELECT e, ord
  FROM topology.TopoGeo_AddLineString('t5990_snap_split_closed',
    ST_GeomFromText('LINESTRING(0 0,2 2,0 2,2 0,0 0)'), tolerance => 0.2) WITH ORDINALITY AS inserted(e, ord)
)
SELECT '#5990.16', 'snap-split-closed-pieces', count(*), array_agg(e ORDER BY ord) FROM inserted;
SELECT '#5990.17', 'snap-split-closed-geoms', array_agg(ST_AsText(geom) ORDER BY edge_id) FROM t5990_snap_split_closed.edge_data;
SELECT '#5990.18', 'valid', count(*) FROM topology.ValidateTopology('t5990_snap_split_closed');
SELECT NULL FROM topology.DropTopology ('t5990_snap_split_closed');

SELECT NULL FROM topology.CreateTopology ('t5990_z', 0, 0, true);
SELECT NULL FROM topology.TopoGeo_AddPoint('t5990_z', 'POINT Z (2 0 10)');
SELECT NULL FROM topology.TopoGeo_AddPoint('t5990_z', 'POINT Z (6 0 30)');
SELECT NULL FROM topology.TopoGeo_AddPoint('t5990_z', 'POINT Z (4 0 20)');
WITH inserted AS (
  SELECT e, ord
  FROM topology.TopoGeo_AddLineString('t5990_z',
    'LINESTRING Z (0 0 0, 10 0 50)') WITH ORDINALITY AS inserted(e, ord)
)
SELECT '#5990.19', 'z-pieces', count(*), array_agg(e ORDER BY ord) FROM inserted;
SELECT '#5990.20', 'z-geoms', array_agg(ST_AsText(geom) ORDER BY edge_id) FROM t5990_z.edge_data;
SELECT '#5990.21', 'valid', count(*) FROM topology.ValidateTopology('t5990_z');
SELECT NULL FROM topology.DropTopology ('t5990_z');

SELECT NULL FROM topology.CreateTopology ('t5990_multi_nodes');
SELECT NULL FROM topology.TopoGeo_AddLineString('t5990_multi_nodes', 'LINESTRING(2 0, 4 0)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t5990_multi_nodes', 'LINESTRING(6 0, 8 0)');
SELECT NULL FROM (
  SELECT topology.TopoGeo_AddPoint('t5990_multi_nodes', ST_MakePoint(x, 0))
  FROM (VALUES (1), (3), (5), (7), (9)) AS v(x)
) s;
WITH inserted AS (
  SELECT e, ord
  FROM topology.TopoGeo_AddLineString('t5990_multi_nodes',
    'LINESTRING(0 0, 10 0)') WITH ORDINALITY AS inserted(e, ord)
)
SELECT '#5990.22', 'multi-pieces', count(*), array_agg(e ORDER BY ord) FROM inserted;
SELECT '#5990.23', 'multi-geoms', array_agg(ST_AsText(geom) ORDER BY edge_id) FROM t5990_multi_nodes.edge_data;
SELECT '#5990.24', 'valid', count(*) FROM topology.ValidateTopology('t5990_multi_nodes');
SELECT NULL FROM topology.DropTopology ('t5990_multi_nodes');



-- See https://trac.osgeo.org/postgis/ticket/6023
SELECT NULL FROM topology.CreateTopology ('t6023');
SELECT NULL FROM topology.TopoGeo_addLinestring('t6023',
  'LINESTRING(
    11.230021066287687 62.84898276648437,
    11.230170431987244 62.84904481447776,
    11.230117909393426 62.8489943480894,
    11.230121356631185 62.848967479934664,
    11.230021066287687 62.84898276648437
  )',-1);
SELECT 't6023.1', 'errors', (array_agg(v.error))[1] FROM topology.ValidateTopology('t6023') v;
SELECT NULL FROM topology.TopoGeo_addLinestring('t6023',
    'LINESTRING(
       11.230170431987244 62.84904481447776,
       11.23020501303477 62.84900750109812,
       11.230120879533905 62.8489711984873,
       11.230120879533454 62.84897119848748
    )', 0);
SELECT 't6023.2', 'errors', (array_agg(v.error))[1] FROM topology.ValidateTopology('t6023') v;
SELECT NULL FROM topology.DropTopology ('t6023');


-- See https://trac.osgeo.org/postgis/ticket/6062
SELECT NULL FROM topology.CreateTopology ('t6062');
SELECT NULL FROM topology.TopoGeo_addLinestring('t6062',
  'LINESTRING(
    5.973578257284919 58.622743904549445,
    5.973578005845366 58.62274394695048,
    5.973576069859005 58.62274529095248,
    5.973578257284919 58.622743904549445
  )');
SELECT NULL FROM topology.TopoGeo_addLinestring('t6062',
  'LINESTRING(
    5.973580960523165 58.62274253029128,
    5.973580707924141 58.622742572683244,
    5.973578257284919 58.622743904549445
  )');
SELECT 't6062.1', 'error', * FROM topology.ValidateTopology('t6062') v;
SELECT 't6062.edges', count(*) > 0 FROM topology.TopoGeo_addLinestring('t6062',
  'LINESTRING(
    5.973601239818134 58.62273178092448,
    5.973509954104754 58.62277915982141
  )', 1e-7)
ORDER BY 2;
SELECT 't6062.2', 'error', * FROM topology.ValidateTopology('t6062') v;
SELECT NULL FROM topology.DropTopology ('t6062');

-- See https://trac.osgeo.org/postgis/ticket/6064
set client_min_messages to WARNING;
SELECT NULL FROM topology.CreateTopology ('t6064');
SELECT 't6064.1', count(*) > 0 FROM topology.TopoGeo_addLinestring('t6064',
'LINESTRING(
  17.42207545158684 69.11091383590066,
  17.422075702665087 69.11091383235977,
  17.579930758184094 69.12294910230447
  , 17.622976580401446 69.12848944101118
)');

SELECT 't6064.check.intermediate', * FROM topology.ValidateTopology('t6064');
SELECT 't6064.2', count(*) > 0 FROM topology.TopoGeo_addLinestring('t6064',
'LINESTRING(
  17.42207545158653 69.11091383590062,
  17.42207570266477 69.11091383235974,
  17.622976580401076 69.12848944101118
)');
SELECT 't6064.check.final', * FROM topology.ValidateTopology('t6064');
SELECT NULL FROM topology.DropTopology ('t6064');



-- See https://trac.osgeo.org/postgis/ticket/6120
BEGIN;
SELECT NULL FROM topology.CreateTopology( 't6120' );
-- Start condition: single closed edge forming very tiny area
-- TODO: create the starting condition with COPY instead?
SELECT 't6120.start', topology.TopoGeo_addLinestring('t6120',
  '01020000000500000010526CDB36DE34406BEE28A10F5451404313671D53DE34404E64FC3B1054514010526CDB36DE34406CEE28A10F545140169A989329DE3440E00C65580F54514010526CDB36DE34406BEE28A10F545140'
,-1);

-- Incoming: line very similar to the existing one, with just one vertex off by 5.038095382105394e-15
SELECT 't6120.works', count(*) > 0 FROM topology.TopoGeo_addLinestring('t6120',
  '0102000000050000004313671D53DE34404E64FC3B10545140169A989329DE3440E00C65580F54514010526CDB36DE34406BEE28A10F545140EBE8402451DE344060A52C31105451404313671D53DE34404E64FC3B10545140'
,-1);
ROLLBACK;

-- #2038: inserting the start can move an edge that was disjoint from the input.
SELECT '#2038.closed.setup', CreateTopology('t2038_closed') > 0;
SELECT '#2038.closed.seed', count(*) FROM TopoGeo_AddLineString('t2038_closed',
  'LINESTRING(72.91981 20.95009,72.91082 20.95759)');
SELECT '#2038.closed.insert', count(*) FROM TopoGeo_AddLineString('t2038_closed',
  'LINESTRING(72.9123215921439 20.9563372813038,72.9122229474764 20.9564195766326,
              72.9130010661966 20.9562352183313,72.9123215921439 20.9563372813038)');
SELECT '#2038.closed.invalid', count(*) FROM ValidateTopology('t2038_closed');
SELECT DropTopology('t2038_closed');

SELECT '#2038.open.setup', CreateTopology('t2038_open') > 0;
SELECT '#2038.open.seed', count(*) FROM TopoGeo_AddLineString('t2038_open',
  'LINESTRING(72.91981 20.95009,72.91082 20.95759)');
SELECT '#2038.open.insert', count(*) FROM TopoGeo_AddLineString('t2038_open',
  'LINESTRING(72.9123215921439 20.9563372813038,72.9122229474764 20.9564195766326,
              72.9130010661966 20.9562352183313)');
SELECT '#2038.open.invalid', count(*) FROM ValidateTopology('t2038_open');
SELECT DropTopology('t2038_open');

-- PR 1107 review: vertices discarded by cleaning must not split existing edges.
SELECT 'r2.a.setup', CreateTopology('r2_a') > 0;
SELECT 'r2.a.seed', count(*) FROM TopoGeo_AddLineString('r2_a', 'LINESTRING(0 0,10 0)');
SELECT 'r2.a.insert', count(*) FROM TopoGeo_AddLineString('r2_a',
  'LINESTRING(5 0.1,5 0.2,5 0.1)', tolerance => 1);
SELECT 'r2.a.edges', count(*), string_agg(ST_AsText(geom), '|' ORDER BY edge_id) FROM r2_a.edge;
SELECT DropTopology('r2_a');

SELECT 'r2.b.setup', CreateTopology('r2_b') > 0;
SELECT 'r2.b.seed', count(*) FROM TopoGeo_AddLineString('r2_b', 'LINESTRING(0 0,10 0)');
SELECT 'r2.b.insert', count(*) FROM TopoGeo_AddLineString('r2_b',
  'LINESTRING(5 1.2,5 0.5,10 1.2)', tolerance => 1);
SELECT 'r2.b.edges', count(*), string_agg(ST_AsText(geom), '|' ORDER BY edge_id) FROM r2_b.edge;
SELECT DropTopology('r2_b');

-- Splits made for an interior vertex count toward max_edges.
SELECT 'r2.limit.setup', CreateTopology('r2_limit') > 0;
SELECT 'r2.limit.seed', count(*) FROM TopoGeo_AddLineString('r2_limit', 'LINESTRING(0 0,10 0)');
SELECT 'r2.limit.insert', count(*) FROM TopoGeo_AddLineString('r2_limit',
  'LINESTRING(0 0,5 0.1,10 0)', tolerance => 0.2, max_edges => 0);
SELECT 'r2.limit.edges', count(*), string_agg(ST_AsText(geom), '|' ORDER BY edge_id) FROM r2_limit.edge;
SELECT DropTopology('r2_limit');

-- #2994: SRID checks on non-zero mismatch, internal overloads, restricted search_path, and prepared calls
SELECT NULL FROM topology.CreateTopology('t2994_line4326', 4326);
SELECT 't2994.line.srid3857', topology.TopoGeo_AddLineString('t2994_line4326', 'SRID=3857;LINESTRING(0 0, 1 1)'::geometry);
SELECT 't2994.line.internal', topology._TopoGeo_AddLineString('t2994_line4326', 'LINESTRING(0 0, 1 1)'::geometry, -1, -1, true);
SELECT 't2994.line.noface', topology._TopoGeo_AddLinestringNoFace('t2994_line4326', 'LINESTRING(0 0, 1 1)'::geometry);
BEGIN;
SELECT n.nspname AS postgis_schema
FROM pg_catalog.pg_type t
JOIN pg_catalog.pg_namespace n ON n.oid = t.typnamespace
WHERE t.oid = pg_catalog.to_regtype(:'schema' || 'geometry') \gset
SELECT pg_catalog.set_config('search_path', pg_catalog.format('%I, pg_catalog', :'postgis_schema'), true) AS _sp \gset
SELECT 't2994.line.restricted_path', topology.TopoGeo_AddLineString('t2994_line4326', CAST('LINESTRING(0 0, 1 1)' AS :schema geometry));
ROLLBACK;
PREPARE t2994_add_line(varchar, geometry) AS SELECT 't2994.line.prep', topology.TopoGeo_AddLineString($1, $2);
EXECUTE t2994_add_line('t2994_line4326', 'SRID=3857;LINESTRING(0 0, 1 1)'::geometry);
EXECUTE t2994_add_line('t2994_line4326', 'SRID=4326;LINESTRING(0 0, 1 1)'::geometry);
DEALLOCATE t2994_add_line;
SELECT 't2994.details.srid0', topology.TopoGeo_AddLineStringDetails('t2994_line4326', 'LINESTRING(0 0, 1 1)'::geometry);
SELECT 't2994.details.empty_srid0', topology.TopoGeo_AddLineStringDetails('t2994_line4326', 'LINESTRING EMPTY'::geometry);
SELECT NULL FROM topology.DropTopology('t2994_line4326');

-- See https://trac.osgeo.org/postgis/ticket/6034 and opt-in snap_edges
SELECT NULL FROM topology.CreateTopology('t6034_default', 4258, 1e-6);
WITH data AS (
  SELECT
    ST_GeomFromEWKB(decode('0102000020A21000001200000068327ABAA20F2E40065043A442D65040921E91F9370F2E40D919AF2C41D6504060224497020F2E4070FDC4B43FD65040D23D9393020F2E40CBFA843C3ED650402E8D07F1FA0E2E4062BC63223DD650407810A1AFEB0E2E40344261663CD650400A826F30CD0E2E4084E48E663CD65040D491F494880E2E40B8821B813DD65040149ACC0E6A0E2E40542DD1903AD650402F99B9F3C90D2E40B0A9B2913AD650400E6FB093940D2E400481E0D539D65040BC705590940D2E40C3DCA55D38D65040D87C88CCA30D2E40F4BE55E536D6504062934948C20D2E409527F06C35D65040EA83FD022D0E2E405BD339B034D65040B2B377793F0F2E40B939AFAE34D65040AE91F5FF5D0F2E4055D2EE9E37D650404C570E7933102E402FF6A19D37D65040', 'hex')) AS long_line
)
SELECT NULL FROM data, topology.TopoGeo_AddLinestring('t6034_default', long_line, 1e-6);
WITH data AS (
  SELECT ST_GeomFromEWKB(decode('0102000020A2100000030000004C570E7933102E402FF6A19D37D6504068327ABAA20F2E40E8A7839E37D6504068327ABAA20F2E40065043A442D65040', 'hex')) AS short_line
)
SELECT NULL FROM data, topology.TopoGeo_AddLinestring('t6034_default', short_line, 1e-6);
SELECT 't6034.default.nearby', count(*) FROM topology.FindVertexSegmentPairsBelowDistance('t6034_default', 1e-6);
SELECT 't6034.default.invalid', * FROM topology.ValidateTopology('t6034_default');
SELECT NULL FROM topology.DropTopology('t6034_default');

SELECT NULL FROM topology.CreateTopology('t6034_snap', 4258, 1e-6);
WITH data AS (
  SELECT
    ST_GeomFromEWKB(decode('0102000020A21000001200000068327ABAA20F2E40065043A442D65040921E91F9370F2E40D919AF2C41D6504060224497020F2E4070FDC4B43FD65040D23D9393020F2E40CBFA843C3ED650402E8D07F1FA0E2E4062BC63223DD650407810A1AFEB0E2E40344261663CD650400A826F30CD0E2E4084E48E663CD65040D491F494880E2E40B8821B813DD65040149ACC0E6A0E2E40542DD1903AD650402F99B9F3C90D2E40B0A9B2913AD650400E6FB093940D2E400481E0D539D65040BC705590940D2E40C3DCA55D38D65040D87C88CCA30D2E40F4BE55E536D6504062934948C20D2E409527F06C35D65040EA83FD022D0E2E405BD339B034D65040B2B377793F0F2E40B939AFAE34D65040AE91F5FF5D0F2E4055D2EE9E37D650404C570E7933102E402FF6A19D37D65040', 'hex')) AS long_line
)
SELECT NULL FROM data, topology.TopoGeo_AddLinestring('t6034_snap', long_line, 1e-6);
WITH data AS (
  SELECT ST_GeomFromEWKB(decode('0102000020A2100000030000004C570E7933102E402FF6A19D37D6504068327ABAA20F2E40E8A7839E37D6504068327ABAA20F2E40065043A442D65040', 'hex')) AS short_line
)
SELECT 't6034.snap.edges', count(*) > 0
FROM data, topology.TopoGeo_AddLinestring('t6034_snap', short_line, 1e-6, snap_edges => true);
SELECT 't6034.snap.invalid', * FROM topology.ValidateTopology('t6034_snap');
SELECT 't6034.snap.nearby', count(*) FROM topology.FindVertexSegmentPairsBelowDistance('t6034_snap', 1e-6);
SELECT NULL FROM topology.DropTopology('t6034_snap');

-- snap_edges => false keeps existing vertex; snap_edges => true moves it
SELECT NULL FROM topology.CreateTopology('t6034_vertex_false', 0, 0);
SELECT NULL FROM topology.TopoGeo_AddLinestring('t6034_vertex_false', 'LINESTRING(0 0,5 0.4,10 0)'::geometry);
SELECT NULL FROM topology.TopoGeo_AddLinestring('t6034_vertex_false', 'LINESTRING(5 1,5 2)'::geometry, 1, snap_edges => false);
SELECT 't6034.vertex.false', string_agg(ST_AsText(geom), '|' ORDER BY edge_id) FROM t6034_vertex_false.edge_data;
SELECT NULL FROM topology.DropTopology('t6034_vertex_false');

SELECT NULL FROM topology.CreateTopology('t6034_vertex_true', 0, 0);
SELECT NULL FROM topology.TopoGeo_AddLinestring('t6034_vertex_true', 'LINESTRING(0 0,5 0.4,10 0)'::geometry);
SELECT NULL FROM topology.TopoGeo_AddLinestring('t6034_vertex_true', 'LINESTRING(5 1,5 2)'::geometry, 1, snap_edges => true);
SELECT 't6034.vertex.true', string_agg(ST_AsText(geom), '|' ORDER BY edge_id) FROM t6034_vertex_true.edge_data;
SELECT 't6034.vertex.true.invalid', * FROM topology.ValidateTopology('t6034_vertex_true');
SELECT NULL FROM topology.DropTopology('t6034_vertex_true');

-- snap_edges => NULL, 3D line on 2D topology, restricted search_path, PREPARE, empty line
SELECT NULL FROM topology.CreateTopology('t6034_hostile', 0, 0);
SELECT NULL FROM topology.TopoGeo_AddLinestring('t6034_hostile', 'LINESTRING(0 0,5 0.4,10 0)'::geometry);
SELECT NULL FROM topology.TopoGeo_AddLinestring('t6034_hostile', 'LINESTRING EMPTY'::geometry, 1, snap_edges => true);
SELECT NULL FROM topology.TopoGeo_AddLinestring('t6034_hostile', 'LINESTRING(5 1,5 2)'::geometry, 1, snap_edges => NULL);
SELECT 't6034.hostile.null', string_agg(ST_AsText(geom), '|' ORDER BY edge_id) FROM t6034_hostile.edge_data;
SELECT NULL FROM topology.DropTopology('t6034_hostile');

SELECT NULL FROM topology.CreateTopology('t6034_3d_2d', 0, 0);
SELECT NULL FROM topology.TopoGeo_AddLinestring('t6034_3d_2d', 'LINESTRING(0 0,5 0.4,10 0)'::geometry);
BEGIN;
SET LOCAL search_path TO pg_catalog, public;
PREPARE t6034_prep(varchar, geometry, float8, int, boolean) AS
  SELECT topology.TopoGeo_AddLinestring($1, $2, $3, $4, $5);
CREATE TEMP TABLE t6034_prep_out AS
  EXECUTE t6034_prep('t6034_3d_2d', 'LINESTRING Z (5 1 99,5 2 99)'::geometry, 1, -1, true);
SELECT 't6034.hostile.prep', count(*) > 0 FROM t6034_prep_out;
DROP TABLE t6034_prep_out;
DEALLOCATE t6034_prep;
COMMIT;
SELECT 't6034.hostile.3d_2d', string_agg(ST_AsEWKT(geom), '|' ORDER BY edge_id) FROM t6034_3d_2d.edge_data;
SELECT 't6034.hostile.3d_2d.invalid', * FROM topology.ValidateTopology('t6034_3d_2d');
SELECT NULL FROM topology.DropTopology('t6034_3d_2d');

SELECT NULL FROM topology.CreateTopology('t6034_node_collision', 0, 0);
SELECT NULL FROM topology.TopoGeo_AddLinestring('t6034_node_collision', 'LINESTRING(0 0,10 0)'::geometry);
SELECT NULL FROM topology.TopoGeo_AddPoint('t6034_node_collision', 'POINT(5 0.5)'::geometry);
SELECT 't6034.snap.node_collision', count(*) > 0
FROM topology.TopoGeo_AddLinestring(
  't6034_node_collision',
  'LINESTRING(5 0.5,5 1)'::geometry,
  1,
  snap_edges => true
);
SELECT 't6034.snap.node_collision.invalid', * FROM topology.ValidateTopology('t6034_node_collision');
SELECT NULL FROM topology.DropTopology('t6034_node_collision');

SELECT NULL FROM topology.CreateTopology('t6034_motion_collision', 0, 0);
SELECT NULL FROM topology.TopoGeo_AddLinestring('t6034_motion_collision', 'LINESTRING(0 0,1 0,100 0)'::geometry);
SELECT NULL FROM topology.TopoGeo_AddPoint('t6034_motion_collision', 'POINT(50 0.505050505050505)'::geometry);
SELECT 't6034.snap.motion_collision', count(*) > 0
FROM topology.TopoGeo_AddLinestring(
  't6034_motion_collision',
  'LINESTRING(1 1,1 2)'::geometry,
  2,
  snap_edges => true
);
SELECT 't6034.snap.motion_collision.invalid', * FROM topology.ValidateTopology('t6034_motion_collision');
SELECT NULL FROM topology.DropTopology('t6034_motion_collision');

SELECT NULL FROM topology.CreateTopology('t6034_edge_collision', 0, 0);
SELECT NULL FROM topology.TopoGeo_AddLinestring('t6034_edge_collision', 'LINESTRING(0 0,5 0.4,10 0)'::geometry);
SELECT NULL FROM topology.TopoGeo_AddLinestring('t6034_edge_collision', 'LINESTRING(5 0.6,5 2)'::geometry);
SELECT 't6034.snap.edge_collision', count(*) > 0
FROM topology.TopoGeo_AddLinestring(
  't6034_edge_collision',
  'LINESTRING(5 1,5 3)'::geometry,
  1,
  snap_edges => true
);
SELECT 't6034.snap.edge_collision.invalid', * FROM topology.ValidateTopology('t6034_edge_collision');
SELECT NULL FROM topology.DropTopology('t6034_edge_collision');

SELECT NULL FROM topology.CreateTopology('t6034_swept_edge_collision', 0, 0);
SELECT NULL FROM topology.TopoGeo_AddLinestring('t6034_swept_edge_collision', 'LINESTRING(0 0,10 0,10 10,0 10,0 0)'::geometry);
SELECT NULL FROM topology.TopoGeo_AddLinestring('t6034_swept_edge_collision', 'LINESTRING(4 0.4,6 0.4)'::geometry);
SELECT 't6034.snap.swept_edge_collision', count(*) > 0
FROM topology.TopoGeo_AddLinestring(
  't6034_swept_edge_collision',
  'LINESTRING(5 1,5 2)'::geometry,
  2,
  snap_edges => true
);
SELECT 't6034.snap.swept_edge_collision.invalid', * FROM topology.ValidateTopology('t6034_swept_edge_collision');
SELECT NULL FROM topology.DropTopology('t6034_swept_edge_collision');

SELECT NULL FROM topology.CreateTopology('t6034_staged_collision', 0, 0);
SELECT NULL FROM topology.TopoGeo_AddLinestring('t6034_staged_collision', 'LINESTRING(0 0,5 0.4,10 0)'::geometry);
SELECT NULL FROM topology.TopoGeo_AddLinestring('t6034_staged_collision', 'LINESTRING(0 2,5 1.6,10 2)'::geometry);
SELECT 't6034.snap.staged_collision', count(*) > 0
FROM topology.TopoGeo_AddLinestring(
  't6034_staged_collision',
  'LINESTRING(5 1,6 3)'::geometry,
  1,
  snap_edges => true
);
SELECT 't6034.snap.staged_collision.invalid', * FROM topology.ValidateTopology('t6034_staged_collision');
SELECT NULL FROM topology.DropTopology('t6034_staged_collision');

SELECT NULL FROM topology.CreateTopology('t6034_staged_swept_collision', 0, 0);
SELECT NULL FROM topology.TopoGeo_AddLinestring('t6034_staged_swept_collision', 'LINESTRING(0 0,5 2,10 0)'::geometry);
SELECT NULL FROM topology.TopoGeo_AddLinestring('t6034_staged_swept_collision', 'LINESTRING(0 0,5 -1,10 0)'::geometry);
SELECT NULL FROM topology.TopoGeo_AddLinestring(
  't6034_staged_swept_collision',
  'LINESTRING(5 3,5 8)'::geometry,
  4.2,
  snap_edges => true
);
SELECT 't6034.snap.staged_swept_collision.edges', edge_id, ST_AsText(geom)
FROM t6034_staged_swept_collision.edge_data
ORDER BY edge_id;
SELECT 't6034.snap.staged_swept_collision.invalid', * FROM topology.ValidateTopology('t6034_staged_swept_collision');
SELECT NULL FROM topology.DropTopology('t6034_staged_swept_collision');

SELECT NULL FROM topology.CreateTopology('t6034_staged_closed_swept_collision', 0, 0);
SELECT NULL FROM topology.TopoGeo_AddLinestring('t6034_staged_closed_swept_collision', 'LINESTRING(-2 0,-2 5,-2 10)'::geometry);
SELECT NULL FROM topology.TopoGeo_AddLinestring('t6034_staged_closed_swept_collision', 'LINESTRING(10 0,10 10,0 10,-1.6 5,0 0,10 0)'::geometry);
SELECT NULL FROM topology.TopoGeo_AddLinestring(
  't6034_staged_closed_swept_collision',
  'LINESTRING(-4 5,-7 5)'::geometry,
  2.5,
  snap_edges => true
);
SELECT 't6034.snap.staged_closed_swept_collision.edges', edge_id, ST_AsText(geom)
FROM t6034_staged_closed_swept_collision.edge_data
ORDER BY edge_id;
SELECT 't6034.snap.staged_closed_swept_collision.invalid', * FROM topology.ValidateTopology('t6034_staged_closed_swept_collision');
SELECT NULL FROM topology.DropTopology('t6034_staged_closed_swept_collision');

SELECT NULL FROM topology.CreateTopology('t6034_max_edges_rollback', 0, 0);
SELECT NULL FROM topology.TopoGeo_AddLinestring(
  't6034_max_edges_rollback',
  'LINESTRING(0 0,5 0.4,10 0)'::geometry
);
SELECT topology.TopoGeo_AddLinestring(
  't6034_max_edges_rollback',
  'LINESTRING(5 1,5 2)'::geometry,
  1,
  0,
  true
);
SELECT 't6034.snap.max_edges.rollback', ST_AsText(geom) = 'LINESTRING(0 0,5 0.4,10 0)'
FROM t6034_max_edges_rollback.edge_data;
SELECT 't6034.snap.max_edges.invalid', * FROM topology.ValidateTopology('t6034_max_edges_rollback');
SELECT NULL FROM topology.DropTopology('t6034_max_edges_rollback');

SELECT NULL FROM topology.CreateTopology('t6034_adjacency_collision', 0, 0);
SELECT NULL FROM topology.TopoGeo_AddLinestring('t6034_adjacency_collision', 'LINESTRING(0 0,4 0.5,4 4,0 4,0 0)'::geometry);
SELECT NULL FROM topology.TopoGeo_AddLinestring('t6034_adjacency_collision', 'LINESTRING(0 0,1 0.05,2 0.05,2 0.2,0 0)'::geometry);
SELECT NULL FROM topology.TopoGeo_AddLinestring(
  't6034_adjacency_collision',
  'LINESTRING(4 -0.5,4 -3)'::geometry,
  1.2,
  snap_edges => true
);
SELECT 't6034.snap.adjacency_collision.edges', edge_id, ST_AsText(geom)
FROM t6034_adjacency_collision.edge_data
ORDER BY edge_id;
SELECT 't6034.snap.adjacency_collision.invalid', * FROM topology.ValidateTopology('t6034_adjacency_collision');
SELECT NULL FROM topology.DropTopology('t6034_adjacency_collision');

SELECT NULL FROM topology.CreateTopology('t6034_3d', 0, 0, true);
SELECT NULL FROM topology.TopoGeo_AddLinestring('t6034_3d', 'LINESTRING Z (0 0 10,10 0 20)'::geometry);
SELECT NULL FROM topology.TopoGeo_AddLinestring(
  't6034_3d',
  'LINESTRING(5 0.4,5 2)'::geometry,
  1.0,
  snap_edges => true
);
SELECT NULL FROM topology.TopoGeo_AddLinestring('t6034_3d', 'LINESTRING Z (20 0 10,25 0.5 15,25 4.5 19,20 5 25,20 0 10)'::geometry);
SELECT NULL FROM topology.TopoGeo_AddLinestring(
  't6034_3d',
  'LINESTRING(25 1.25,25 2.5)'::geometry,
  1.0,
  snap_edges => true
);
SELECT NULL FROM topology.TopoGeo_AddLinestring('t6034_3d', 'LINESTRING Z (40 0 10,45 0.3 15,50 0 20)'::geometry);
SELECT NULL FROM topology.TopoGeo_AddLinestring(
  't6034_3d',
  'LINESTRING Z (45 1 99,45 2 99)'::geometry,
  1.0,
  snap_edges => true
);
SELECT NULL FROM topology.TopoGeo_AddLinestring('t6034_3d', 'LINESTRING Z (60 0 10,65 0.3 15,70 0 20)'::geometry);
SELECT NULL FROM topology.TopoGeo_AddLinestring(
  't6034_3d',
  'LINESTRING Z (60 0 99,65 1 50,65 2 50)'::geometry,
  1.0,
  snap_edges => true
);
SELECT 't6034.snap.3d.edges', edge_id, ST_AsText(geom)
FROM t6034_3d.edge_data
ORDER BY edge_id;
SELECT 't6034.snap.3d.nodes', node_id, ST_AsText(geom)
FROM t6034_3d.node
ORDER BY node_id;
SELECT 't6034.snap.3d.invalid', * FROM topology.ValidateTopology('t6034_3d');
SELECT NULL FROM topology.DropTopology('t6034_3d');

-- Verify deterministic snapping across physical heap scan orders
SELECT NULL FROM topology.CreateTopology('t6034_order_asc', 0, 0);
SELECT NULL FROM topology.TopoGeo_AddLinestring('t6034_order_asc', 'LINESTRING(0 0,5 0.4,10 0)'::geometry);
SELECT NULL FROM topology.TopoGeo_AddLinestring('t6034_order_asc', 'LINESTRING(0 2,5 1.6,10 2)'::geometry);
CREATE INDEX t6034_order_asc_idx ON t6034_order_asc.edge_data (edge_id ASC);
CLUSTER t6034_order_asc.edge_data USING t6034_order_asc_idx;
BEGIN;
SET LOCAL enable_indexscan = off;
SET LOCAL enable_bitmapscan = off;
SELECT 't6034.snap.order_asc', count(*) > 0
FROM topology.TopoGeo_AddLinestring(
  't6034_order_asc',
  'LINESTRING(5 1,6 3)'::geometry,
  1,
  snap_edges => true
);
COMMIT;

SELECT NULL FROM topology.CreateTopology('t6034_order_desc', 0, 0);
SELECT NULL FROM topology.TopoGeo_AddLinestring('t6034_order_desc', 'LINESTRING(0 0,5 0.4,10 0)'::geometry);
SELECT NULL FROM topology.TopoGeo_AddLinestring('t6034_order_desc', 'LINESTRING(0 2,5 1.6,10 2)'::geometry);
CREATE INDEX t6034_order_desc_idx ON t6034_order_desc.edge_data (edge_id DESC);
CLUSTER t6034_order_desc.edge_data USING t6034_order_desc_idx;
BEGIN;
SET LOCAL enable_indexscan = off;
SET LOCAL enable_bitmapscan = off;
SELECT 't6034.snap.order_desc', count(*) > 0
FROM topology.TopoGeo_AddLinestring(
  't6034_order_desc',
  'LINESTRING(5 1,6 3)'::geometry,
  1,
  snap_edges => true
);
COMMIT;

SELECT 't6034.snap.order.edges', edge_id, ST_AsText(geom)
FROM t6034_order_asc.edge_data
ORDER BY edge_id;
SELECT 't6034.snap.order.same',
  count(*) > 0 AND bool_and(a.edge_id IS NOT NULL AND b.edge_id IS NOT NULL AND ST_OrderingEquals(a.geom, b.geom))
FROM t6034_order_asc.edge_data a
FULL OUTER JOIN t6034_order_desc.edge_data b USING (edge_id);
SELECT 't6034.snap.order_asc.invalid', * FROM topology.ValidateTopology('t6034_order_asc');
SELECT 't6034.snap.order_desc.invalid', * FROM topology.ValidateTopology('t6034_order_desc');
SELECT NULL FROM topology.DropTopology('t6034_order_asc');
SELECT NULL FROM topology.DropTopology('t6034_order_desc');

-- Noded endpoints hash cache: many parallel crossings and -0.0 / +0.0 equivalence
SELECT NULL FROM topology.CreateTopology('t_noded_cache_fwd', 0, 0);
SELECT NULL FROM topology.CreateTopology('t_noded_cache_rev', 0, 0);
DO $$
DECLARE
  i int;
BEGIN
  FOR i IN 0..39 LOOP
    PERFORM topology.TopoGeo_AddLinestring('t_noded_cache_fwd', ST_MakeLine(ST_MakePoint(i, -5), ST_MakePoint(i, 5)));
    PERFORM topology.TopoGeo_AddLinestring('t_noded_cache_rev', ST_MakeLine(ST_MakePoint(i, -5), ST_MakePoint(i, 5)));
  END LOOP;
END $$;
SELECT 'noded_cache.fwd', count(*) FROM topology.TopoGeo_AddLinestring('t_noded_cache_fwd', 'LINESTRING(-1 0, 40 0)'::geometry);
SELECT 'noded_cache.rev', count(*) FROM topology.TopoGeo_AddLinestring('t_noded_cache_rev', ST_MakeLine(ST_MakePoint(40, '-0.0'::float8), ST_MakePoint(-1, '-0.0'::float8)));
SELECT 'noded_cache.counts',
  (SELECT count(*) FROM t_noded_cache_fwd.node) = 122,
  (SELECT count(*) FROM t_noded_cache_rev.node) = 122,
  (SELECT count(*) FROM t_noded_cache_fwd.edge_data) = 121,
  (SELECT count(*) FROM t_noded_cache_rev.edge_data) = 121;
SELECT 'noded_cache.fwd.invalid', * FROM topology.ValidateTopology('t_noded_cache_fwd');
SELECT 'noded_cache.rev.invalid', * FROM topology.ValidateTopology('t_noded_cache_rev');
SELECT NULL FROM topology.DropTopology('t_noded_cache_fwd');
SELECT NULL FROM topology.DropTopology('t_noded_cache_rev');

-- AddNode's default leaves an isolated node with unknown containing face.
-- It must still be considered for snapping, unlike an incident node.
SELECT NULL FROM topology.CreateTopology('t6095', 0, 0.1);
SELECT NULL FROM topology.AddNode('t6095', 'POINT(1 0.01)');
SELECT 't6095.snap', count(*) FROM topology.TopoGeo_AddLineString('t6095', 'LINESTRING(0 0,2 0)', -1);
SELECT 't6095.incident', count(*) FROM t6095.edge_data WHERE start_node = 1 OR end_node = 1;
SELECT 't6095.invalid', * FROM topology.ValidateTopology('t6095');
SELECT NULL FROM topology.DropTopology('t6095');

-- A connected node also has a NULL containing face and is handled through its edge.
SELECT NULL FROM topology.CreateTopology('t6095_connected', 0, 0.1);
SELECT NULL FROM topology.TopoGeo_AddLineString('t6095_connected', 'LINESTRING(1 0.01,1 1)', 0.1);
SELECT 't6095.connected', count(*) FROM topology.TopoGeo_AddLineString('t6095_connected', 'LINESTRING(0 0,2 0)', 0.1);
SELECT 't6095.connected.edges', count(*) FROM t6095_connected.edge_data;
SELECT 't6095.connected.invalid', * FROM topology.ValidateTopology('t6095_connected');
SELECT NULL FROM topology.DropTopology('t6095_connected');

-- Inside the envelope but beyond the tolerance, the isolated node stays put.
SELECT NULL FROM topology.CreateTopology('t6095_far', 0, 0.1);
SELECT NULL FROM topology.AddNode('t6095_far', 'POINT(0.9 1.1)');
-- AddNode has not assigned a face. The distant line must neither
-- attach the node nor change that pre-existing validation result.
SELECT 't6095.far.before', * FROM topology.ValidateTopology('t6095_far');
SELECT 't6095.far', count(*) FROM topology.TopoGeo_AddLineString('t6095_far', 'LINESTRING(0 0,2 2)', 0.1);
SELECT 't6095.far.incident', count(*) FROM t6095_far.edge_data WHERE start_node = 1 OR end_node = 1;
SELECT 't6095.far.after', * FROM topology.ValidateTopology('t6095_far');
SELECT NULL FROM topology.DropTopology('t6095_far');

-- An invalid edge may reference a node outside the edge geometry's bbox.
-- Do not treat that connected node as isolated just because the edge was not fetched.
SELECT NULL FROM topology.CreateTopology('t6095_bad', 0, 0.1);
SELECT NULL FROM topology.TopoGeo_AddLineString('t6095_bad', 'LINESTRING(1 0.01,1 1)', 0.1);
UPDATE t6095_bad.edge_data SET geom = 'LINESTRING(100 100,100 101)' WHERE edge_id = 1;
SELECT 't6095.bad', count(*) FROM topology.TopoGeo_AddLineString('t6095_bad', 'LINESTRING(0 0,2 0)', 0.1);
SELECT 't6095.bad.incident', count(*) FROM t6095_bad.edge_data WHERE edge_id <> 1 AND (start_node = 1 OR end_node = 1);
SELECT 't6095.bad.invalid', count(*) FROM topology.ValidateTopology('t6095_bad');
SELECT NULL FROM topology.DropTopology('t6095_bad');

SELECT NULL FROM topology.CreateTopology('empty_seq_topo');
SELECT 'empty_then_nonempty', ST_IsEmpty(g), TopoGeo_AddLinestring('empty_seq_topo', g)
FROM (VALUES ('LINESTRING EMPTY'::geometry), ('LINESTRING(0 0, 1 1)'::geometry)) v(g);
SELECT NULL FROM topology.DropTopology('empty_seq_topo');

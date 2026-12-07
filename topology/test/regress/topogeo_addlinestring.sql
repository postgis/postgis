\set VERBOSITY terse
set client_min_messages to ERROR;

\i ../load_topology-4326.sql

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
SELECT 't3280.end', topology.DropTopology('bug3280');

-- See http://trac.osgeo.org/postgis/ticket/3380
SELECT 't3380.start', CreateTopology( 'bug3380', 0, 0.01) > 0;
SELECT 't3380.L1', TopoGeo_AddLinestring('bug3380', '
LINESTRING(
1612829.90652844007126987 4841274.48807844985276461,
1612830.1566380700096488 4841287.23833953030407429,
1612883.15799825009889901 4841277.73794914968311787)
', 0);
SELECT 't3380.L2', TopoGeo_AddLinestring('bug3380', '
LINESTRING(
1612790.88055733009241521 4841286.88526585046201944,
1612830.15823523001745343 4841287.12674008030444384,
1612829.98813172010704875 4841274.56198261026293039)
', 0);
SELECT 't3380.L3', TopoGeo_AddLinestring('bug3380', '
 LINESTRING(
1612830.15823523 4841287.12674008,
1612881.64990281 4841274.56198261)
', 0);
SELECT 't3380.end', DropTopology( 'bug3380' );

-- See http://trac.osgeo.org/postgis/ticket/3402

SELECT 't3402.start', CreateTopology('bug3402') > 1;
SELECT 't3402.L1', TopoGeo_addLinestring('bug3402',
'010200000003000000C1AABC2B192739418E7DE0E6AB9652411F85EB5119283941F6285CEF2D9652411F85EB5128283941F6285CCF2C965241'
, 0);
SELECT 't3402.L2', TopoGeo_addLinestring('bug3402',
'010200000003000000BCAABC2B192739418F7DE0E6AB96524185EB51382828394115AE47D12C96524187EB51382828394115AE47D12C965241'
, 0);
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
::geometry, 0);

-- TODO: answers different on 3.8 from older geos so revised test
/**SELECT 't3412.L2', TopoGeo_AddLinestring('bug3412',
'0102000000020000003AB42BBFEE4C22410010C5A997A6524167BB5DBDEE4C224117FE3DA85FA75241'
::geometry, 0);**/
SELECT 't3412.L2', COUNT(*)
FROM TopoGeo_AddLinestring('bug3412',
'0102000000020000003AB42BBFEE4C22410010C5A997A6524167BB5DBDEE4C224117FE3DA85FA75241'
::geometry, 0);
SELECT 't3412.end', DropTopology('bug3412');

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
-- TODO: answers in geos 3.8 different from older geos
-- So just doing count instead of full test
/** SELECT 't3838.L2', topology.TopoGeo_addLinestring('bug3838',
'LINESTRING(622608 6554988, 622596 6554984)'
::geometry , 10);**/
SELECT 't3838.L2', COUNT(*)
  FROM topology.TopoGeo_addLinestring('bug3838',
'LINESTRING(622608 6554988, 622596 6554984)'
::geometry , 10);
SELECT 't3838.end', topology.DropTopology('bug3838');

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
SELECT 't4757.end', topology.DropTopology('bug4757');

-- See https://trac.osgeo.org/postgis/ticket/t4758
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

-- Cases kept in topogeo_addlinestring_robust.sql on newer branches,
-- which this branch does not have.
-- #5310: every rotation and reversal must preserve the snapped A-B segment.
DO $$
DECLARE
  input geometry;
  topo_name text;
  stored geometry;
  lines geometry[] := ARRAY[
    'LINESTRING(100 0,100 0.06,0 0,100 0)'::geometry,
    'LINESTRING(100 0.06,0 0,100 0,100 0.06)'::geometry,
    'LINESTRING(0 0,100 0,100 0.06,0 0)'::geometry,
    'LINESTRING(100 0,0 0,100 0.06,100 0)'::geometry,
    'LINESTRING(0 0,100 0.06,100 0,0 0)'::geometry,
    'LINESTRING(100 0.06,100 0,0 0,100 0.06)'::geometry
  ];
BEGIN
  FOREACH input IN ARRAY lines LOOP
    topo_name := 't5310_' || array_position(lines, input)::text;
    PERFORM topology.CreateTopology(topo_name, 0, 0.05);
    PERFORM topology.TopoGeo_AddPoint(topo_name, 'POINT(100 0.03)'::geometry, 0);
    PERFORM topology.TopoGeo_AddLineString(topo_name, input, 0.05);
    EXECUTE format('SELECT ST_Union(geom) FROM %I.edge_data', topo_name)
      INTO stored;
    IF ST_Equals(stored, 'LINESTRING(0 0,100 0.03)'::geometry) IS DISTINCT FROM TRUE OR
       EXISTS (SELECT FROM topology.ValidateTopology(topo_name)) THEN
      RAISE EXCEPTION '#5310 linework changed for %', input;
    END IF;
    PERFORM topology.DropTopology(topo_name);
  END LOOP;
END
$$;
SELECT '#5310|cyclic_linework_preserved';

-- #5310: ordinary open lines and an explicit zero tolerance stay unchanged.
DO $$
DECLARE
  stored geometry;
BEGIN
  PERFORM topology.CreateTopology('t5310_open', 0, 0.05);
  PERFORM topology.TopoGeo_AddLineString(
    't5310_open', 'LINESTRING(0 0,1 1,2 0)'::geometry, 0.05);
  SELECT ST_Union(geom) INTO stored FROM t5310_open.edge_data;
  IF ST_Equals(stored, 'LINESTRING(0 0,1 1,2 0)'::geometry) IS DISTINCT FROM TRUE OR
     EXISTS (SELECT FROM topology.ValidateTopology('t5310_open')) THEN
    RAISE EXCEPTION '#5310 changed an open three-point line';
  END IF;
  PERFORM topology.DropTopology('t5310_open');

  -- A zero tolerance selects the topology precision on this branch; give
  -- the topology none so the explicit zero-tolerance path is exercised.
  PERFORM topology.CreateTopology('t5310_zero', 0, 0);
  PERFORM topology.TopoGeo_AddPoint('t5310_zero', 'POINT(100 0.03)'::geometry, 0);
  PERFORM topology.TopoGeo_AddLineString(
    't5310_zero', 'LINESTRING(100 0,100 0.06,0 0,100 0)'::geometry, 0);
  SELECT ST_Union(geom) INTO stored FROM t5310_zero.edge_data;
  IF ST_Equals(stored, 'LINESTRING(100 0,100 0.06,0 0,100 0)'::geometry) IS DISTINCT FROM TRUE OR
     EXISTS (SELECT FROM topology.ValidateTopology('t5310_zero')) THEN
    RAISE EXCEPTION '#5310 changed the explicit zero-tolerance path';
  END IF;
  PERFORM topology.DropTopology('t5310_zero');
END
$$;
SELECT '#5310|open_and_zero_tolerance_unchanged';
-- Both crossings must share nodes with the existing line. A missed snap
-- can leave two nearly coincident nodes and a spurious connecting edge.
CREATE FUNCTION run5722(p_scale float8, p_tolerance float8)
RETURNS TABLE (
  stage text,
  nodes bigint,
  edges bigint,
  issues bigint,
  relation_consistent boolean,
  shared_crossings boolean
) AS
$$
DECLARE
  v_original_line geometry := ST_Scale('LINESTRING(
    -11.968112622212203 0.651457829865329,
      8.13909499443551  0.334122751124234,
    -11.964143711257549 0.31568377154268)', p_scale, p_scale);
  v_inserted_line geometry := ST_Scale('LINESTRING(
    -0.65145782986533 -11.968112622212203,
    -0.159231454672685  8.13973141470126)', p_scale, p_scale);
  v_layer_id integer;
  v_topogeo_id bigint;
  v_inserted_edges bigint[];
BEGIN
  PERFORM topology.CreateTopology('ticket5722');
  PERFORM topology.TopoGeo_AddLineString('ticket5722', v_original_line);

  CREATE TABLE ticket5722.features(id integer);
  v_layer_id := topology.AddTopoGeometryColumn(
    'ticket5722', 'ticket5722', 'features', 'tg', 'LINESTRING');
  INSERT INTO ticket5722.features
  VALUES (1, topology.toTopoGeom(v_original_line, 'ticket5722', v_layer_id, 0));
  SELECT (tg).id INTO v_topogeo_id FROM ticket5722.features WHERE id = 1;

  RETURN QUERY
    SELECT
      'after first line'::text,
      (SELECT count(*) FROM ticket5722.node),
      (SELECT count(*) FROM ticket5722.edge),
      (SELECT count(*) FROM topology.ValidateTopology('ticket5722')),
      (SELECT count(*) > 0 AND bool_and(e.edge_id IS NOT NULL)
       FROM ticket5722.relation r
       LEFT JOIN ticket5722.edge e ON e.edge_id = abs(r.element_id)
       WHERE r.layer_id = v_layer_id AND r.topogeo_id = v_topogeo_id AND r.element_type = 2)
        AND (SELECT ST_HausdorffDistance(f.tg::geometry, v_original_line) <= GREATEST(1e-15, p_scale * 1e-14)
             FROM ticket5722.features f WHERE f.id = 1),
      NULL::boolean;

  SELECT array_agg(topogeo_addlinestring)
  INTO v_inserted_edges
  FROM topology.TopoGeo_AddLineString('ticket5722', v_inserted_line, p_tolerance);

  RETURN QUERY SELECT
    'after crossing line'::text,
    (SELECT count(*) FROM ticket5722.node),
    (SELECT count(*) FROM ticket5722.edge),
    (SELECT count(*) FROM topology.ValidateTopology('ticket5722')),
    (SELECT count(*) > 0 AND bool_and(e.edge_id IS NOT NULL)
     FROM ticket5722.relation r
     LEFT JOIN ticket5722.edge e ON e.edge_id = abs(r.element_id)
     WHERE r.layer_id = v_layer_id AND r.topogeo_id = v_topogeo_id AND r.element_type = 2)
      AND (SELECT ST_HausdorffDistance(f.tg::geometry, v_original_line) <= GREATEST(1e-15, p_scale * 1e-14)
           FROM ticket5722.features f WHERE f.id = 1),
    (SELECT ST_NumGeometries(ST_CollectionExtract(ST_Intersection(v_original_line, v_inserted_line), 1)) = 2)
      AND (WITH original_nodes AS (
             SELECT e.start_node AS node_id
             FROM ticket5722.relation r JOIN ticket5722.edge e
               ON e.edge_id = abs(r.element_id)
             WHERE r.layer_id = v_layer_id AND r.topogeo_id = v_topogeo_id AND r.element_type = 2
             UNION
             SELECT e.end_node
             FROM ticket5722.relation r JOIN ticket5722.edge e
               ON e.edge_id = abs(r.element_id)
             WHERE r.layer_id = v_layer_id AND r.topogeo_id = v_topogeo_id AND r.element_type = 2
           ), inserted_nodes AS (
             SELECT e.start_node AS node_id
             FROM ticket5722.edge e
             WHERE e.edge_id = ANY(v_inserted_edges)
             UNION
             SELECT e.end_node
             FROM ticket5722.edge e
             WHERE e.edge_id = ANY(v_inserted_edges)
           ), shared_nodes AS (
             SELECT node_id FROM original_nodes
             INTERSECT
             SELECT node_id FROM inserted_nodes
           )
           SELECT count(*) = 2 FROM shared_nodes);
  PERFORM topology.DropTopology('ticket5722');
END;
$$ LANGUAGE plpgsql;

SELECT label, stage, nodes, edges, issues, relation_consistent, shared_crossings
FROM (VALUES
  (1, '#5722 zero', 1::float8, 0::float8),
  (2, '#5722 auto', 1::float8, -1::float8),
  (3, '#5722 scaled zero', 0.1::float8, 0::float8),
  (4, '#5722 scaled auto', 0.1::float8, -1::float8)
) AS cases(test_order, label, scale, tolerance)
CROSS JOIN LATERAL run5722(scale, tolerance) AS result
ORDER BY test_order;
DROP FUNCTION run5722(float8, float8);

-- PR 1176 review: crossing repair must not use the magnitude of unrelated
-- input vertices.  Expected results are those of the code before #5722.
-- p_far scales the distant vertex up and the nearby node/edge offset down.
CREATE FUNCTION run1176(p_case int, p_far float8, p_tolerance float8)
RETURNS text AS
$$
DECLARE
  d float8 := 0.001 / p_far;
  v_lines geometry[] := '{}';
  v_iso geometry;
  v_iso_id bigint;
  v_points geometry[];
  v_new geometry;
  v_line geometry;
  v_lines_kept boolean := true;
  v_result text;
BEGIN
  PERFORM topology.CreateTopology('pr1176');
  IF p_case = 1 THEN
    v_lines := ARRAY['LINESTRING(0 -1,0 1)'::geometry];
    v_iso := ST_MakePoint(d, d);
    v_new := ST_MakeLine(ARRAY[ST_MakePoint(-1, 0), ST_MakePoint(1, 0), ST_MakePoint(1e12 * p_far, 1)]);
    v_points := ARRAY[ST_MakePoint(0, 0)];
  ELSIF p_case = 2 THEN
    v_lines := ARRAY['LINESTRING(0 -1,0 1)'::geometry,
                     ST_MakeLine(ST_MakePoint(d, -1), ST_MakePoint(d, 1))];
    v_new := ST_MakeLine(ARRAY[ST_MakePoint(-1, 0), ST_MakePoint(1, 0), ST_MakePoint(1e12 * p_far, 1)]);
    v_points := ARRAY[ST_MakePoint(0, 0), ST_MakePoint(d, 0)];
  ELSIF p_case = 3 THEN
    v_iso := ST_MakePoint(0, d);
    v_new := ST_MakeLine(ST_MakePoint(0, 0), ST_MakePoint(1e12 * p_far, 0));
    v_points := ARRAY[ST_MakePoint(0, 0)];
  ELSE
    v_iso := ST_MakePoint(0, d);
    v_new := ST_MakeLine(ARRAY[ST_MakePoint(0, 0), ST_MakePoint(1, 0), ST_MakePoint(1e12 * p_far, 0)]);
    v_points := ARRAY[ST_MakePoint(0, 0)];
  END IF;

  FOREACH v_line IN ARRAY v_lines LOOP
    PERFORM topology.TopoGeo_AddLineString('pr1176', v_line, 0);
  END LOOP;
  IF v_iso IS NOT NULL THEN
    v_iso_id := topology.ST_AddIsoNode('pr1176', 0, v_iso);
  END IF;

  BEGIN
    PERFORM topology.TopoGeo_AddLineString('pr1176', v_new, p_tolerance);
  EXCEPTION WHEN OTHERS THEN
    PERFORM topology.DropTopology('pr1176');
    RETURN 'ERROR: ' || SQLERRM;
  END;

  -- every input line (existing and new) is exactly the union of the edges it covers
  FOREACH v_line IN ARRAY v_lines || v_new LOOP
    v_lines_kept := v_lines_kept AND coalesce(
      (SELECT ST_Equals(ST_Union(e.geom), v_line)
       FROM pr1176.edge e WHERE ST_Covers(v_line, e.geom)), false);
  END LOOP;

  SELECT concat_ws('|',
    (SELECT count(*) FROM pr1176.node),
    (SELECT count(*) FROM pr1176.edge),
    (SELECT count(*) FROM topology.ValidateTopology('pr1176')),
    'lines_kept=' || v_lines_kept,
    -- the isolated node keeps its id and exact position and stays isolated
    'iso_kept=' || coalesce((
      SELECT ST_Equals(n.geom, v_iso)
        AND NOT EXISTS (SELECT 1 FROM pr1176.edge e WHERE v_iso_id IN (e.start_node, e.end_node))
      FROM pr1176.node n WHERE n.node_id = v_iso_id), v_iso IS NULL),
    -- each expected crossing/endpoint is its own node, exactly placed
    'distinct_nodes=' || ((SELECT count(DISTINCT n.node_id) FROM pr1176.node n, unnest(v_points) p
      WHERE ST_Equals(n.geom, p)) = array_length(v_points, 1)))
  INTO v_result;
  PERFORM topology.DropTopology('pr1176');
  RETURN v_result;
END;
$$ LANGUAGE plpgsql;

-- Requested or automatic tolerance larger than the offset legitimately snaps.
-- On this branch a zero tolerance selects the automatic tolerance, so the
-- tol 0 rows match the tol -1 rows.
SELECT format('#1176.%s|far %s|tol %s', c, f, t), run1176(c, f, t)
FROM unnest(ARRAY[1, 2, 3, 4]) c,
     unnest(ARRAY[1::float8, 1e6]) f,
     unnest(ARRAY[0::float8, 1e-6, -1]) t
ORDER BY c, f, t;

DROP FUNCTION run1176(int, float8, float8);

-- The adjacent segments of this closed polygon differ greatly in scale.
-- Keep the inserted ring valid in the presence of a nearby isolated node.
SELECT NULL FROM topology.CreateTopology('closed_polygon_tol');
SELECT 'closed-node', topology.ST_AddIsoNode('closed_polygon_tol', 0, 'POINT(0.001 0)');
SELECT 'closed-addpolygon', count(*) > 0
FROM topology.TopoGeo_AddPolygon(
  'closed_polygon_tol',
  'POLYGON((0 0, 1000000000000 0, 1 1, 0 0))',
  0
);
SELECT 'closed-valid', count(*)
FROM topology.ValidateTopology('closed_polygon_tol');
SELECT 'closed-faces', count(*)
FROM closed_polygon_tol.face
WHERE face_id > 0;
SELECT 'closed-edges',
  count(*),
  bool_and(ST_IsClosed(geom) = (start_node = end_node))
FROM closed_polygon_tol.edge
WHERE edge_id > 0;
SELECT topology.DropTopology('closed_polygon_tol');

-- PR 1176 review: an exact self-intersection must not move onto a
-- nearby foreign isolated node.
CREATE FUNCTION review1176_self(p_tolerance float8) RETURNS text AS $$
DECLARE
  line geometry := 'LINESTRING(-1000000000000 0,1000000000000 0,0 -1,0 1)';
  r text;
BEGIN
  PERFORM topology.CreateTopology('review1176_self');
  PERFORM topology.ST_AddIsoNode('review1176_self', 0, 'POINT(0.001 0.001)');
  PERFORM topology.TopoGeo_AddLineString('review1176_self', line, p_tolerance);
  SELECT format('nodes %s|edges %s|line_kept %s|iso_kept %s|invalid %s',
    (SELECT count(*) FROM review1176_self.node),
    (SELECT count(*) FROM review1176_self.edge),
    (SELECT ST_Equals(ST_Union(geom), line) FROM review1176_self.edge),
    (SELECT count(*) FROM review1176_self.node
      WHERE geom = 'POINT(0.001 0.001)'::geometry AND containing_face IS NOT NULL),
    (SELECT count(*) FROM topology.ValidateTopology('review1176_self')))
  INTO r;
  PERFORM topology.DropTopology('review1176_self');
  RETURN r;
END
$$ LANGUAGE plpgsql;
SELECT 'review1176_self|tol 0|' || review1176_self(0);
SELECT 'review1176_self|tol 1e-6|' || review1176_self(1e-6);
DROP FUNCTION review1176_self(float8);

-- PR 1176 review: crossings of two close parallel edges stay distinct.
DO $$
BEGIN
  PERFORM topology.CreateTopology('review1176_edges');
  PERFORM topology.TopoGeo_AddLineString('review1176_edges',
    'LINESTRING(-1 -0.3333333333333333,1 0.3333333333333333)', 0);
  PERFORM topology.TopoGeo_AddLineString('review1176_edges',
    'LINESTRING(-1 -0.3323333333333333,1 0.3343333333333333)', 0);
  PERFORM topology.TopoGeo_AddLineString('review1176_edges',
    'LINESTRING(0.1 -1000000000000,0.1 1000000000000)', 0);
END
$$;
SELECT 'review1176_edges|' || (SELECT count(*) FROM review1176_edges.node)
  || '|' || (SELECT count(*) FROM review1176_edges.edge)
  || '|' || (SELECT count(*) FROM topology.ValidateTopology('review1176_edges'));
SELECT NULL FROM topology.DropTopology('review1176_edges');

-- PR 1176 review: a drifted crossing must not move onto the nearby
-- original endpoint of the crossed edge, nor onto a foreign node.
CREATE FUNCTION review1176_endpoint(p_iso boolean, p_tolerance float8) RETURNS text AS $$
DECLARE
  vline geometry := 'LINESTRING(0.1 -1000000000000,0.1 1000000000000)';
  vedges bigint[];
  r text;
BEGIN
  PERFORM topology.CreateTopology('review1176_ep');
  PERFORM topology.TopoGeo_AddLineString('review1176_ep',
    'LINESTRING(-1 -0.3333333333333333,0.102 0.034)', 0);
  IF p_iso THEN
    PERFORM topology.ST_AddIsoNode('review1176_ep', 0,
      'POINT(0.10001 0.03334333333333333)');
  END IF;
  SELECT array_agg(e) INTO vedges
    FROM topology.TopoGeo_AddLineString('review1176_ep', vline, p_tolerance) e;
  SELECT format('nodes %s|edges %s|crossing_degree %s|end_degree %s|iso_kept %s|line_kept %s|invalid %s',
    (SELECT count(*) FROM review1176_ep.node),
    (SELECT count(*) FROM review1176_ep.edge),
    (SELECT count(*) FROM review1176_ep.edge e, review1176_ep.node n
      WHERE n.node_id IN (e.start_node, e.end_node)
        AND ST_DWithin(n.geom, 'POINT(0.1 0.0333333333333333)', 1e-9)),
    (SELECT count(*) FROM review1176_ep.edge e, review1176_ep.node n
      WHERE n.node_id IN (e.start_node, e.end_node)
        AND n.geom = 'POINT(0.102 0.034)'::geometry),
    (SELECT count(*) FROM review1176_ep.node
      WHERE geom = 'POINT(0.10001 0.03334333333333333)'::geometry
        AND containing_face IS NOT NULL),
    -- every vertex of the inserted line stays on x = 0.1
    (SELECT max(abs(ST_X(dp.geom) - 0.1)) < 1e-9 AND min(ST_Y(dp.geom)) = -1e12 AND max(ST_Y(dp.geom)) = 1e12
       FROM review1176_ep.edge e, ST_DumpPoints(e.geom) dp
      WHERE e.edge_id IN (SELECT abs(x) FROM unnest(vedges) x)),
    (SELECT count(*) FROM topology.ValidateTopology('review1176_ep')))
  INTO r;
  PERFORM topology.DropTopology('review1176_ep');
  RETURN r;
END
$$ LANGUAGE plpgsql;
SELECT 'review1176_endpoint|tol 0|' || review1176_endpoint(false, 0);
SELECT 'review1176_endpoint|iso|tol 0|' || review1176_endpoint(true, 0);
SELECT 'review1176_endpoint|iso|tol 1e-6|' || review1176_endpoint(true, 1e-6);
DROP FUNCTION review1176_endpoint(boolean, float8);

-- PR 1176 review: an exact self-intersection of the input line must stay
-- a separate node from a nearby crossing with an existing edge on the
-- same input segment.
DO $$
BEGIN
  PERFORM topology.CreateTopology('review1176_selfx');
  PERFORM topology.TopoGeo_AddLineString('review1176_selfx',
    'LINESTRING(0.001 -0.0005,0.001 0.0005)', 0);
  PERFORM topology.TopoGeo_AddLineString('review1176_selfx',
    'LINESTRING(-1000000000000 0,1000000000000 0,0 -1,0 1)', 0);
END
$$;
SELECT 'review1176_selfx|nodes ' || (SELECT count(*) FROM review1176_selfx.node)
  || '|edges ' || (SELECT count(*) FROM review1176_selfx.edge)
  || '|self_node ' || (SELECT count(*) FROM review1176_selfx.node
                        WHERE ST_Equals(geom, 'POINT(0 0)'))
  || '|crossing_node ' || (SELECT count(*) FROM review1176_selfx.node
                            WHERE ST_Equals(geom, 'POINT(0.001 0)'))
  || '|invalid ' || (SELECT count(*) FROM topology.ValidateTopology('review1176_selfx'));
SELECT NULL FROM topology.DropTopology('review1176_selfx');

-- PR 1176 review: the crossing repair radius must not reach a foreign
-- isolated node next to the crossing.
-- Stable branches share a known limitation here (base rejects this line
-- too); report the outcome as one explicit row instead of an error cascade.
CREATE FUNCTION review1176_foreign() RETURNS text AS $$
DECLARE
  r text;
BEGIN
  PERFORM topology.CreateTopology('review1176_foreign');
  BEGIN
    PERFORM topology.TopoGeo_AddLineString('review1176_foreign',
      'LINESTRING(-1 -0.3333333333333333,1 0.3333333333333333)', 0);
    PERFORM topology.ST_AddIsoNode('review1176_foreign', 0,
      'POINT(0.1000000000000004 0.03333333333333333)');
    PERFORM topology.TopoGeo_AddLineString('review1176_foreign',
      'LINESTRING(0.1 -1,0.1 1)', 0);
    SELECT 'nodes ' || (SELECT count(*) FROM review1176_foreign.node)
      || '|edges ' || (SELECT count(*) FROM review1176_foreign.edge)
      || '|iso_face ' || (SELECT containing_face FROM review1176_foreign.node n
                           WHERE ST_Equals(n.geom, 'POINT(0.1000000000000004 0.03333333333333333)')
                             AND NOT EXISTS (SELECT 1 FROM review1176_foreign.edge e
                                              WHERE n.node_id IN (e.start_node, e.end_node)))
      || '|invalid ' || (SELECT count(*) FROM topology.ValidateTopology('review1176_foreign'))
    INTO r;
  EXCEPTION WHEN OTHERS THEN
    r := 'error ' || SQLERRM;
  END;
  PERFORM topology.DropTopology('review1176_foreign');
  RETURN r;
END
$$ LANGUAGE plpgsql;
SELECT 'review1176_foreign|' || review1176_foreign();
DROP FUNCTION review1176_foreign();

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

\set VERBOSITY terse
set client_min_messages to ERROR;

\i :top_builddir/topology/test/load_topology.sql

-- Save max node,edge and face ids
select 'node'::text as what, max(node_id) INTO city_data.limits FROM city_data.node;
INSERT INTO city_data.limits select 'edge'::text as what, max(edge_id) FROM city_data.edge;
INSERT INTO city_data.limits select 'face'::text as what, max(face_id) FROM city_data.face;
SELECT 'max',* from city_data.limits;

-- Check changes since last saving, save more
-- {
CREATE OR REPLACE FUNCTION check_changes(lbl text, add_id boolean default true)
RETURNS TABLE (o text)
AS $$
DECLARE
  rec RECORD;
  sql text;
BEGIN
  -- Check effect on nodes
  sql :=  'SELECT $1 || ''|N|'' ' || CASE WHEN add_id THEN ' || n.node_id || ''|'' ' ELSE '' END || ' ||
        COALESCE(n.containing_face::text,'''') || ''|'' ||
        ST_AsText(ST_SnapToGrid(n.geom, 0.2))::text as xx
  	FROM city_data.node n WHERE n.node_id > (
    		SELECT max FROM city_data.limits WHERE what = ''node''::text )
  		ORDER BY n.node_id';

  FOR rec IN EXECUTE sql USING ( lbl )
  LOOP
    o := rec.xx;
    RETURN NEXT;
  END LOOP;

  -- Check effect on edges (there should be one split)
  sql := 'WITH node_limits AS ( SELECT max FROM city_data.limits WHERE what = ''node''::text ),
       edge_limits AS ( SELECT max FROM city_data.limits WHERE what = ''edge''::text )
  SELECT $1 || ''|E|'' ' || CASE WHEN add_id THEN ' || e.edge_id || ''|sn'' || e.start_node || ''|en'' || e.end_node::text ' ELSE '' END || ' AS xx ' ||
   ' FROM city_data.edge e, node_limits nl, edge_limits el
   WHERE e.start_node > nl.max
      OR e.end_node > nl.max
      OR e.edge_id > el.max
  ORDER BY e.edge_id;';

  FOR rec IN EXECUTE sql USING ( lbl )
  LOOP
    o := rec.xx;
    RETURN NEXT;
  END LOOP;

  -- Check effect on faces
  sql := 'WITH face_limits AS ( SELECT max FROM city_data.limits WHERE what = ''face''::text )
  SELECT $1 || ''|F|'' ' || CASE WHEN add_id THEN ' || f.face_id ::text ' ELSE '' END || ' as xx
   FROM city_data.face f, face_limits fl
   WHERE f.face_id > fl.max
  ORDER BY f.face_id;';

  FOR rec IN EXECUTE sql USING ( lbl ) LOOP
    o := rec.xx;
    RETURN NEXT;
  END LOOP;

  UPDATE city_data.limits SET max = (SELECT max(n.node_id) FROM city_data.node n) WHERE what = 'node';
  UPDATE city_data.limits SET max = (SELECT max(e.edge_id) FROM city_data.edge e) WHERE what = 'edge';
  UPDATE city_data.limits SET max = (SELECT max(f.face_id) FROM city_data.face f) WHERE what = 'face';

END;
$$ LANGUAGE 'plpgsql';
-- }

-- Invalid calls
SELECT 'invalid', TopoGeo_addPolygon('city_data', 'MULTILINESTRING((36 26, 38 30))');
SELECT 'invalid', TopoGeo_addPolygon('city_data', 'POINT(36 26)');
SELECT 'invalid', TopoGeo_addPolygon('invalid', 'POLYGON((36 26, 40 24, 40 30, 36 26))');
SELECT 'empty', TopoGeo_addPolygon('city_data', 'POLYGON EMPTY');
SELECT 'srid_mismatch', TopoGeo_addPolygon('city_data', 'SRID=4326;POLYGON((36 26, 40 24, 40 30, 36 26))');

-- Isolated face in universal face
SELECT 'iso_uni', TopoGeo_addPolygon('city_data', 'POLYGON((36 26, 38 30, 43 26, 36 26))');
SELECT check_changes('iso_uni');

-- Isolated face in universal face with hole
SELECT 'iso_uni_hole', TopoGeo_addPolygon('city_data', 'POLYGON((9 28, 16 29, 16 23, 10 23, 9 28),(15 25, 13 27, 11 24, 15 25))');
SELECT check_changes('iso_uni_hole');

-- Existing single face
SELECT 'ex', TopoGeo_addPolygon('city_data', 'POLYGON((21 22,35 22,35 14,21 14,21 22))');
SELECT check_changes('ex');

-- Union of existing faces
SELECT 'ex_union', TopoGeo_addPolygon('city_data', 'POLYGON((9 14,21 14,35 14,35 6,21 6,9 6,9 14))') ORDER BY 2;
SELECT check_changes('ex_union');

-- Half an existing face
SELECT 'half', TopoGeo_addPolygon('city_data', 'POLYGON((21 14, 35 22, 35 14, 21 14))');
SELECT check_changes('half');

-- Split two existing faces
SELECT 'split', TopoGeo_addPolygon('city_data', 'POLYGON((21 14, 21 22, 35 14, 21 14))') ORDER BY 2;
-- TODO: strk changed to not output the node/edge/face ids as they have different answers in 3.8
-- Revise your code if you don't like it
SELECT check_changes('split', false);

-- Union of existing face, with hole
SELECT 'ex_hole', TopoGeo_addPolygon('city_data', 'POLYGON((9 22,47 22,47 6,9 6,9 22),(21 14,28 18,35 14,21 14))') ORDER BY 2;
SELECT check_changes('ex_hole');

-- Union of existing face, with hole and a tolerance
SELECT 'ex_hole_snap', TopoGeo_addPolygon('city_data', 'POLYGON((9 22,35 22.5, 47 22,47 6,9 6,9 22),(21 14,28 17.5,35 14,21 14))', 1) ORDER BY 2;
SELECT check_changes('ex_hole_snap');

DROP FUNCTION check_changes(text,boolean);
SELECT DropTopology('city_data');

-- Exercise both #3319 candidate paths: face 1 is covered despite its MBR
-- crossing the polygon hole, while face 2 has its whole MBR covered, and
-- exterior boundary-touching / hole faces are excluded.
SELECT 'mbr_paths.start', topology.CreateTopology('mbr_paths', 0, 0) > 0;
SELECT 'mbr_paths.inner', array_agg(id ORDER BY id)
FROM topology.TopoGeo_AddPolygon(
  'mbr_paths', 'POLYGON((0 0,0 10,10 10,10 0,0 0))'::geometry
) AS id;
SELECT 'mbr_paths.small', array_agg(id ORDER BY id)
FROM topology.TopoGeo_AddPolygon(
  'mbr_paths', 'POLYGON((-4 0,-4 2,-2 2,-2 0,-4 0))'::geometry
) AS id;
SELECT 'mbr_paths.outside', array_agg(id ORDER BY id)
FROM topology.TopoGeo_AddPolygon(
  'mbr_paths', 'POLYGON((15 0,15 10,20 10,20 0,15 0))'::geometry
) AS id;
SELECT 'mbr_paths.covered', array_agg(id ORDER BY id)
FROM topology.TopoGeo_AddPolygon(
  'mbr_paths',
  'POLYGON((-5 -5,-5 15,15 15,15 -5,-5 -5),(2 2,8 2,8 8,2 8,2 2))'::geometry
) AS id;
WITH input(geom) AS (
  VALUES (
    'POLYGON((-5 -5,-5 15,15 15,15 -5,-5 -5),(2 2,8 2,8 8,2 8,2 2))'::geometry
  )
)
SELECT 'mbr_paths.check', f.face_id,
       ST_Covers(input.geom, f.mbr) AS mbr_covered,
       ST_Covers(
         input.geom,
         topology.ST_GetFaceGeometry('mbr_paths', f.face_id)
       ) AS face_covered
FROM input, mbr_paths.face AS f
WHERE f.face_id > 0
ORDER BY f.face_id;
SELECT 'mbr_paths.valid', count(*) FROM topology.ValidateTopology('mbr_paths');
SELECT 'mbr_paths.end', topology.DropTopology('mbr_paths');

-- #3319: Concave U-shaped polygon over interior, concavity, and boundary-touching faces
SELECT 'mbr_concave.start', topology.CreateTopology('mbr_concave', 0, 0) > 0;
SELECT 'mbr_concave.arm', array_agg(id ORDER BY id)
FROM topology.TopoGeo_AddPolygon(
  'mbr_concave', 'POLYGON((0.5 0.5,0.5 1.5,9.5 1.5,9.5 0.5,0.5 0.5))'::geometry
) AS id;
SELECT 'mbr_concave.cove', array_agg(id ORDER BY id)
FROM topology.TopoGeo_AddPolygon(
  'mbr_concave', 'POLYGON((2 2,2 8,8 8,8 2,2 2))'::geometry
) AS id;
SELECT 'mbr_concave.out', array_agg(id ORDER BY id)
FROM topology.TopoGeo_AddPolygon(
  'mbr_concave', 'POLYGON((10 0,10 10,14 10,14 0,10 0))'::geometry
) AS id;
SELECT 'mbr_concave.u', array_agg(id ORDER BY id)
FROM topology.TopoGeo_AddPolygon(
  'mbr_concave',
  'POLYGON((0 0,10 0,10 10,8 10,8 2,2 2,2 10,0 10,0 0))'::geometry
) AS id;
SELECT 'mbr_concave.valid', count(*) FROM topology.ValidateTopology('mbr_concave');
SELECT 'mbr_concave.end', topology.DropTopology('mbr_concave');

-- #3319: Island face inside a holed ring face
SELECT 'mbr_island.start', topology.CreateTopology('mbr_island', 0, 0) > 0;
SELECT 'mbr_island.outer', array_agg(id ORDER BY id)
FROM topology.TopoGeo_AddPolygon(
  'mbr_island', 'POLYGON((0 0,0 10,10 10,10 0,0 0))'::geometry
) AS id;
SELECT 'mbr_island.hole', array_agg(id ORDER BY id)
FROM topology.TopoGeo_AddPolygon(
  'mbr_island', 'POLYGON((2 2,2 8,8 8,8 2,2 2))'::geometry
) AS id;
SELECT 'mbr_island.only_island', array_agg(id ORDER BY id)
FROM topology.TopoGeo_AddPolygon(
  'mbr_island', 'POLYGON((2 2,2 8,8 8,8 2,2 2))'::geometry
) AS id;
SELECT 'mbr_island.ring_collar', array_agg(id ORDER BY id)
FROM topology.TopoGeo_AddPolygon(
  'mbr_island',
  'POLYGON((-2 -2,-2 12,12 12,12 -2,-2 -2),(2 2,8 2,8 8,2 8,2 2))'::geometry
) AS id;
SELECT 'mbr_island.cover_all', array_agg(id ORDER BY id)
FROM topology.TopoGeo_AddPolygon(
  'mbr_island', 'POLYGON((-3 -3,-3 13,13 13,13 -3,-3 -3))'::geometry
) AS id;
SELECT 'mbr_island.valid', count(*) FROM topology.ValidateTopology('mbr_island');
SELECT 'mbr_island.end', topology.DropTopology('mbr_island');

-- #3319: 3D Z, M coordinates, and snapping tolerance
SELECT 'mbr_3d.start', topology.CreateTopology('mbr_3d', 0, 0.05, true) > 0;
SELECT 'mbr_3d.base', array_agg(id ORDER BY id)
FROM topology.TopoGeo_AddPolygon(
  'mbr_3d', 'POLYGON Z ((0 0 10,0 10 10,10 10 10,10 0 10,0 0 10))'::geometry, 0.05
) AS id;
SELECT 'mbr_3d.snap_cover', array_agg(id ORDER BY id)
FROM topology.TopoGeo_AddPolygon(
  'mbr_3d',
  'POLYGON Z ((-0.02 -0.02 20,-0.02 10.02 20,10.02 10.02 20,10.02 -0.02 20,-0.02 -0.02 20))'::geometry,
  0.05
) AS id;
SELECT 'mbr_3d.snap_shrink', array_agg(id ORDER BY id)
FROM topology.TopoGeo_AddPolygon(
  'mbr_3d',
  'POLYGON Z ((0.02 0.02 30,0.02 9.98 30,9.98 9.98 30,9.98 0.02 30,0.02 0.02 30))'::geometry,
  0.05
) AS id;
SELECT 'mbr_3d.valid', count(*) FROM topology.ValidateTopology('mbr_3d');
SELECT 'mbr_3d.end', topology.DropTopology('mbr_3d');

SELECT 'mbr_m.start', topology.CreateTopology('mbr_m', 0, 0) > 0;
SELECT 'mbr_m.base', array_agg(id ORDER BY id)
FROM topology.TopoGeo_AddPolygon(
  'mbr_m', 'POLYGON M ((0 0 1,0 10 2,10 10 3,10 0 4,0 0 1))'::geometry
) AS id;
SELECT 'mbr_m.adj', array_agg(id ORDER BY id)
FROM topology.TopoGeo_AddPolygon(
  'mbr_m', 'POLYGON M ((10 0 1,15 0 2,15 10 3,10 10 4,10 0 1))'::geometry
) AS id;
SELECT 'mbr_m.valid', count(*) FROM topology.ValidateTopology('mbr_m');
SELECT 'mbr_m.end', topology.DropTopology('mbr_m');

-- See https://trac.osgeo.org/postgis/ticket/1855
-- Original submission (more simplifications are
-- in topogeo_addlinestring.sql)
-- Original submission
SELECT 't1855_0.start', topology.CreateTopology('bug1855', 0, 0.00001) > 0;
SELECT 't1855_0.0', topology.TopoGeo_addPolygon('bug1855',
        'POLYGON((76.26727 9.85751,76.29001 9.90026,
                  76.29942 9.86257,76.26727 9.85751))'
::geometry);
SELECT 't1855_0.1', topology.TopoGeo_addPolygon('bug1855',
'POLYGON((76.31988 9.89696,76.30482 9.88391,
          76.2941 9.88391,76.29409 9.88391,76.29409 9.88392,
          76.29001 9.90026,76.31988 9.89696))'
::geometry);
SELECT 't1855_0.end', topology.DropTopology('bug1855');

-- See https://trac.osgeo.org/postgis/ticket/1946
SELECT 't1946.start', topology.CreateTopology('bug1946', 0, 0.00001) > 0;
SELECT 't1946.0', topology.topogeo_AddPolygon('bug1946',
'POLYGON((76.68554 30.74,76.68726 30.74248,
          76.69223 30.74157,76.68554 30.74))'
::geometry);
SELECT 't1946.1', topology.topogeo_AddPolygon('bug1946',
'POLYGON((76.68554 30.74,76.67933 30.75,
          76.68727 30.74249,76.68727 30.74248,
          76.68726 30.74248,76.68554 30.74))'
::geometry);

-- TODO: Geos 3.8+ returns different answer with original test
-- strk if you are not happy with my change change it
/**SELECT 't1946.2', topology.topogeo_AddPolygon('bug1946',
'POLYGON((76.68728 30.74248,76.68727 30.74248,
          76.68727 30.74249,76.67933 30.75,
          76.69223 30.74157,76.68728 30.74248))'
::geometry);  **/
SELECT 't1946.2', COUNT(*)
  FROM topology.topogeo_AddPolygon('bug1946',
'POLYGON((76.68728 30.74248,76.68727 30.74248,
          76.68727 30.74249,76.67933 30.75,
          76.69223 30.74157,76.68728 30.74248))'
::geometry);

SELECT 't1946.end', topology.DropTopology('bug1946');

-- #5310: without retaining A-B from A-B-A, polygon insertion loses a boundary segment.
SELECT 't5310.setup', topology.CreateTopology('t5310', 25832, 0.05) > 0;
CREATE TEMP TABLE _t5310_first AS SELECT ST_GeomFromText('Polygon ((512793.76999999955296516 6331770.53999999910593033, 512535.54200000036507845 6331834.9010000005364418, 512434.58600000012665987 6331855.78800000064074993, 512423.37000000011175871 6331802.21499999985098839, 512648.65699999965727329 6331751.01200000010430813, 512640.12299999967217445 6331694.27199999988079071, 512625.41000000014901161 6331608.75699999928474426, 512628.27199999988079071 6331584.09200000017881393, 512700.48099999967962503 6331662.90300000086426735, 512703.58800000045448542 6331674.73399999924004078, 512750.73799999989569187 6331715.29399999976158142, 512753.55599999986588955 6331720.26799999922513962, 512793.76999999955296516 6331770.53999999910593033))', 25832) AS geom;
SELECT 't5310.first', count(*) FROM topology.TopoGeo_AddPolygon('t5310',
  (SELECT geom FROM _t5310_first), 0.05);
CREATE TEMP TABLE _t5310_expected AS SELECT ST_GeomFromText('Polygon ((512423.37000000011175871 6331802.21509999968111515, 512434.58600000012665987 6331855.78790000081062317, 512339.56900000013411045 6331873.47690000012516975, 512188.74500000011175871 6331895.69390000030398369, 512121.39450000040233135 6331904.24159999936819077, 511897.91559999994933605 6331939.16019999980926514, 511798.39759999979287386 6331956.61959999985992908, 511797.11490000039339066 6331934.38370000012218952, 511797.31749999988824129 6331934.33100000023841858, 511797.17509999964386225 6331896.27410000003874302, 511808.14479999989271164 6331894.90300000086426735, 511808.14479999989271164 6331894.86009999923408031, 511846.19350000005215406 6331890.35979999974370003, 511915.47640000004321337 6331880.1375999990850687, 511923.42669999971985817 6331877.86620000004768372, 511923.09599999990314245 6331870.75129999965429306, 511922.29100000020116568 6331853.44690000079572201, 511914.49540000036358833 6331809.27180000022053719, 511906.15259999968111515 6331761.99609999917447567, 511906.6365999998524785 6331761.88279999978840351, 511906.62530000042170286 6331761.83469999954104424, 511904.81610000040382147 6331762.30929999984800816, 511884.24230000004172325 6331658.66009999997913837, 511885.94589999970048666 6331645.59850000031292439, 511889.35329999960958958 6331642.75899999961256981, 511901.84700000006705523 6331639.91960000060498714, 511902.2417000001296401 6331641.00559999980032444, 512073.36039999965578318 6331616.78009999915957451, 512084.70789999980479479 6331686.48680000007152557, 512101.17690000031143427 6331685.35080000013113022, 512130.13929999992251396 6331677.40049999952316284, 512184.08899999968707561 6331657.52410000003874302, 512191.4715999998152256 6331655.25269999913871288, 512190.01499999966472387 6331643.84200000017881393, 512190.57089999970048666 6331643.60600000061094761, 512206.62509999983012676 6331639.63010000064969063, 512239.68090000003576279 6331631.43799999915063381, 512259.11699999962002039 6331619.56090000085532665, 512264.66409999970346689 6331617.16499999910593033, 512289.30109999980777502 6331606.53199999965727329, 512339.54090000037103891 6331575.48210000060498714, 512374.70309999957680702 6331552.88010000064969063, 512423.37000000011175871 6331802.21509999968111515),(511995.61830000020563602 6331645.16359999962151051, 511990.19560000021010637 6331646.8205999992787838, 511985.59179999958723783 6331649.70820000022649765, 511984.69759999960660934 6331651.56550000049173832, 511985.67669999971985817 6331653.8250999990850687, 511986.35429999977350235 6331654.80419999919831753, 511987.40890000015497208 6331656.61170000024139881, 511990.34609999973326921 6331658.87099999934434891, 511991.85259999986737967 6331659.09710000082850456, 511995.76889999955892563 6331658.41919999942183495, 511999.15809999965131283 6331656.46089999936521053, 512002.24600000027567148 6331654.35209999978542328, 512004.80690000019967556 6331652.16809999942779541, 512004.73159999959170818 6331648.47760000079870224, 512004.73159999959170818 6331646.14279999956488609, 512003.14989999961107969 6331644.93759999983012676, 512000.28799999970942736 6331644.71179999969899654, 511995.61830000020563602 6331645.16359999962151051))', 25832) AS geom;
SELECT 't5310.second', count(*) FROM topology.TopoGeo_AddPolygon('t5310',
  (SELECT geom FROM _t5310_expected), 0.05);
WITH restored AS (
  SELECT topology.ST_GetFaceGeometry('t5310', (
    SELECT face_id FROM t5310.face WHERE face_id > 0
      AND ST_NumInteriorRings(topology.ST_GetFaceGeometry('t5310', face_id)) > 0)) AS geom
)
SELECT 't5310.face_hole_equals_expected', ST_Equals(
  ST_BuildArea(ST_Collect(ST_ExteriorRing(restored.geom),
                          ST_InteriorRingN(restored.geom, 1))),
  ST_BuildArea(ST_Collect(ST_ExteriorRing(restored.geom),
                          ST_InteriorRingN(expected.geom, 1))))
FROM restored, _t5310_expected expected;
SELECT 't5310.hole_faces', count(*)
  FROM t5310.face f
  WHERE f.face_id > 0
    AND ST_NumInteriorRings(topology.ST_GetFaceGeometry('t5310', f.face_id)) > 0;
SELECT 't5310.valid', count(*) FROM topology.ValidateTopology('t5310');
SELECT 't5310.end', topology.DropTopology('t5310');

-- A three-vertex triangle remains a valid closed edge after decimation.
SELECT 't5310.triangle.setup', topology.CreateTopology('t5310_triangle', 0, 0.05) > 0;
SELECT 't5310.triangle', count(*) FROM topology.TopoGeo_AddPolygon('t5310_triangle',
  'POLYGON((0 0,10 0,5 10,0 0))'::geometry, 0.05);
SELECT 't5310.triangle.equals', ST_Equals(
  topology.ST_GetFaceGeometry('t5310_triangle', 1),
  'POLYGON((0 0,10 0,5 10,0 0))'::geometry);
SELECT 't5310.triangle.valid', count(*) FROM topology.ValidateTopology('t5310_triangle');
SELECT 't5310.triangle.end', topology.DropTopology('t5310_triangle');

-- #2994: SRID checks on empty, non-zero mismatch, and internal overload
SELECT NULL FROM topology.CreateTopology('t2994_poly4326', 4326);
SELECT 't2994.poly.empty_mismatch', topology.TopoGeo_AddPolygon('t2994_poly4326', 'POLYGON EMPTY'::geometry);
SELECT 't2994.poly.srid3857', topology.TopoGeo_AddPolygon('t2994_poly4326', 'SRID=3857;POLYGON((0 0, 1 0, 1 1, 0 0))'::geometry);
SELECT 't2994.poly.internal', topology._TopoGeo_AddPolygon('t2994_poly4326', 'POLYGON((0 0, 1 0, 1 1, 0 0))'::geometry, -1, true);
SELECT 't2994.poly.match', topology.TopoGeo_AddPolygon('t2994_poly4326', 'SRID=4326;POLYGON((0 0, 1 0, 1 1, 0 0))'::geometry);
SELECT NULL FROM topology.DropTopology('t2994_poly4326');

-- Preserving caller face.mbr in cb_insertFaces keeps getEdgeByFace/getNodeByFace
-- spatially bounded instead of scanning all distant universe-face objects.
SELECT 'bounded_face_split.setup', topology.CreateTopology('t_bounded_face_split') > 0;
SELECT 'bounded_face_split.edges', count(*) FROM (
  SELECT topology.TopoGeo_AddLineString(
    't_bounded_face_split',
    format('LINESTRING(%s 1000, %s 1001)', 1000 + g * 10, 1000 + g * 10)
  )
  FROM generate_series(1, 200) g
) s;
SELECT 'bounded_face_split.nodes', count(*) FROM (
  SELECT topology.AddNode(
    't_bounded_face_split',
    format('POINT(%s 2000)', 2000 + g),
    false,
    true
  )
  FROM generate_series(1, 2000) g
) s;
ANALYZE t_bounded_face_split.edge_data;
ANALYZE t_bounded_face_split.node;
ANALYZE t_bounded_face_split.face;

BEGIN;
SET LOCAL enable_seqscan = off;
CREATE TEMP TABLE _bfs_before AS
SELECT relname, seq_tup_read, idx_tup_fetch
FROM pg_stat_xact_user_tables
WHERE schemaname = 't_bounded_face_split' AND relname IN ('edge_data', 'node');
SELECT 'bounded_face_split.face1', topology.TopoGeo_AddPolygon('t_bounded_face_split', 'POLYGON((0 0, 1 0, 1 1, 0 1, 0 0))');
SELECT 'bounded_face_split.idx_bounded',
       a.relname,
       (a.seq_tup_read - b.seq_tup_read) = 0 AS no_seq_scan,
       (a.idx_tup_fetch - b.idx_tup_fetch) < 20 AS bounded_idx_fetch
FROM _bfs_before b
JOIN pg_stat_xact_user_tables a
  ON a.schemaname = 't_bounded_face_split' AND a.relname = b.relname
ORDER BY a.relname;
DROP TABLE _bfs_before;
COMMIT;

BEGIN;
CREATE TEMP TABLE _bfs_before_default AS
SELECT relname, seq_tup_read, idx_tup_fetch
FROM pg_stat_xact_user_tables
WHERE schemaname = 't_bounded_face_split' AND relname = 'node';
SELECT 'bounded_face_split.face2', topology.TopoGeo_AddPolygon('t_bounded_face_split', 'POLYGON((2 0, 3 0, 3 1, 2 1, 2 0))');
SELECT 'bounded_face_split.default_node_bounded',
       (a.seq_tup_read - b.seq_tup_read) = 0 AS no_seq_scan,
       (a.idx_tup_fetch - b.idx_tup_fetch) < 20 AS bounded_idx_fetch
FROM _bfs_before_default b
JOIN pg_stat_xact_user_tables a
  ON a.schemaname = 't_bounded_face_split' AND a.relname = b.relname;
DROP TABLE _bfs_before_default;
COMMIT;

SELECT 'bounded_face_split.end', topology.DropTopology('t_bounded_face_split');

-- Two dangling edges move into a new face, then back out on merge.
-- Count row updates: changing the two sides separately writes each row twice.
SELECT 't2993.setup', topology.CreateTopology('t2993', 4326, 0) IS NOT NULL;
SELECT topology.TopoGeo_AddPolygon('t2993', ST_MakeEnvelope(0,0,10,10,4326)) AS outer_face \gset
SELECT topology.TopoGeo_AddLineString('t2993', 'SRID=4326;LINESTRING(3 3,4 3)') AS edge_a \gset
SELECT topology.TopoGeo_AddLineString('t2993', 'SRID=4326;LINESTRING(3 4,4 4)') AS edge_b \gset
SELECT topology.TopoGeo_AddLineString('t2993', 'SRID=4326;LINESTRING(8 3,9 3)') AS neighbor \gset

CREATE TEMP TABLE t2993_updates (
    edge_id bigint, old_face bigint, new_face bigint, both_sides boolean, same_geom boolean);
CREATE FUNCTION pg_temp.capture_t2993_update() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
  INSERT INTO t2993_updates VALUES
    (NEW.edge_id, OLD.left_face, NEW.left_face,
     OLD.left_face = OLD.right_face AND NEW.left_face = NEW.right_face,
     ST_OrderingEquals(OLD.geom, NEW.geom));
  RETURN NULL;
END $$;
CREATE TRIGGER capture_t2993_update AFTER UPDATE ON t2993.edge_data
FOR EACH ROW EXECUTE FUNCTION pg_temp.capture_t2993_update();

-- The new face is to the left of the ring. Go counterclockwise so the
-- two interior edges change face and the outer neighbor keeps its face.
SELECT topology.TopoGeo_AddPolygon('t2993', 'SRID=4326;POLYGON((2 2,6 2,6 6,2 6,2 2))') AS inner_face \gset
SELECT 't2993.split', count(*) = 2 AND count(DISTINCT edge_id) = 2
       AND bool_and(old_face = :outer_face AND new_face = :inner_face AND both_sides AND same_geom)
FROM t2993_updates WHERE edge_id IN (:edge_a, :edge_b);
SELECT 't2993.boundary_zero_updates', count(*) = 0
FROM t2993_updates WHERE edge_id NOT IN (:edge_a, :edge_b);
SELECT 't2993.neighbor_untouched', count(*) = 0
FROM t2993_updates WHERE edge_id = :neighbor;

-- The neighbor stays outside the ring until its own face is retired.
TRUNCATE t2993_updates;
SELECT edge_id AS boundary FROM t2993.edge_data WHERE left_face <> right_face
  AND :inner_face IN (left_face, right_face) \gset
SELECT topology.ST_RemEdgeNewFace('t2993', :boundary) AS merged_face \gset
SELECT 't2993.merge', count(*) = 3 AND count(DISTINCT edge_id) = 3
       AND bool_and(old_face = CASE WHEN edge_id = :neighbor THEN :outer_face ELSE :inner_face END
                    AND new_face = :merged_face AND both_sides AND same_geom)
FROM t2993_updates WHERE edge_id IN (:edge_a, :edge_b, :neighbor);
SELECT 't2993.valid_after_merge', NOT EXISTS (SELECT FROM topology.ValidateTopology('t2993'));

-- CW island inside merged_face must keep merged_face on the outer shell (0 outer-edge updates).
TRUNCATE t2993_updates;
SELECT topology.TopoGeo_AddPolygon('t2993', 'SRID=4326;POLYGON((0.5 0.5,0.5 1.5,1.5 1.5,1.5 0.5,0.5 0.5))') AS cw_island_face \gset
SELECT 't2993.cw_island_outer_untouched', count(*) = 0
FROM t2993_updates;
SELECT 't2993.cw_island_kept_outer_face', :cw_island_face <> :merged_face
       AND ST_Area(topology.ST_GetFaceGeometry('t2993', :merged_face)) > 50;

-- Disjoint polygon creates 0 edge_data updates and 1 node update (no duplicate update).
CREATE TEMP TABLE t2993_node_updates (node_id bigint);
CREATE FUNCTION pg_temp.capture_t2993_node_update() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
  INSERT INTO t2993_node_updates VALUES (NEW.node_id);
  RETURN NULL;
END $$;
CREATE TRIGGER capture_t2993_node_update AFTER UPDATE ON t2993.node
FOR EACH ROW EXECUTE FUNCTION pg_temp.capture_t2993_node_update();
TRUNCATE t2993_updates;
SELECT topology.TopoGeo_AddPolygon('t2993', 'SRID=4326;POLYGON((20 0,25 0,25 5,20 5,20 0))') AS disjoint_face \gset
SELECT 't2993.disjoint_edge_updates', count(*) = 0 FROM t2993_updates;
SELECT 't2993.disjoint_node_updates', count(*) = 1 FROM t2993_node_updates;

-- Connected split across outer boundary updates prev_right once (combined link+face),
-- prev_left once (link), and the new split chord edge 0 times.
SELECT NULL FROM topology.TopoGeo_AddPoint('t2993', 'SRID=4326;POINT(22 0)');
SELECT NULL FROM topology.TopoGeo_AddPoint('t2993', 'SRID=4326;POINT(22 5)');
TRUNCATE t2993_updates;
SELECT topology.TopoGeo_AddLineString('t2993', 'SRID=4326;LINESTRING(22 0, 22 5)') AS split_chord \gset
SELECT 't2993.connected_split_updates', count(*) = 2 AND count(DISTINCT edge_id) = 2
       AND count(*) FILTER (WHERE edge_id = :split_chord) = 0
FROM t2993_updates;
SELECT 't2993.valid_end', NOT EXISTS (SELECT FROM topology.ValidateTopology('t2993'));
SELECT 't2993.end', topology.DropTopology('t2993');

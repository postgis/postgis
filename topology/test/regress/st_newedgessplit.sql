
\set VERBOSITY terse
set client_min_messages to ERROR;

-- Import city_data
\i :top_builddir/topology/test/load_topology-4326.sql

-- Save max node id
select 'node'::text as what, max(node_id) INTO city_data.limits FROM city_data.node;
INSERT INTO city_data.limits select 'edge'::text as what, max(edge_id) FROM city_data.edge;
SELECT 'max',* from city_data.limits;

-- Check changes since last saving, save more
-- {
CREATE OR REPLACE FUNCTION check_changes()
RETURNS TABLE (o text)
AS $$
DECLARE
  rec RECORD;
  sql text;
BEGIN
  -- Check effect on nodes
  sql := 'SELECT n.node_id, ''N|'' || n.node_id || ''|'' ||
        COALESCE(n.containing_face::text,'''') || ''|'' ||
        ST_AsText(ST_SnapToGrid(n.geom, 0.2))::text as xx
  	FROM city_data.node n WHERE n.node_id > (
    		SELECT max FROM city_data.limits WHERE what = ''node''::text )
  		ORDER BY n.node_id';

  FOR rec IN EXECUTE sql LOOP
    o := rec.xx;
    RETURN NEXT;
  END LOOP;

  -- Check effect on edges (there should be one split)
  sql := '
  WITH node_limits AS ( SELECT max FROM city_data.limits WHERE what = ''node''::text ),
       edge_limits AS ( SELECT max FROM city_data.limits WHERE what = ''edge''::text )
  SELECT ''E|'' || e.edge_id || ''|sn'' || e.start_node || ''|en'' || e.end_node
         || ''|nl'' || e.next_left_edge
         || ''|nr'' || e.next_right_edge
         || ''|lf'' || e.left_face
         || ''|rf'' || e.right_face
         :: text as xx
   FROM city_data.edge e, node_limits nl, edge_limits el
   WHERE e.start_node > nl.max
      OR e.end_node > nl.max
      OR e.edge_id > el.max
  ORDER BY e.edge_id;
  ';

  FOR rec IN EXECUTE sql LOOP
    o := rec.xx;
    RETURN NEXT;
  END LOOP;

  UPDATE city_data.limits SET max = (SELECT max(n.node_id) FROM city_data.node n) WHERE what = 'node';
  UPDATE city_data.limits SET max = (SELECT max(e.edge_id) FROM city_data.edge e) WHERE what = 'edge';

END;
$$ LANGUAGE 'plpgsql';
-- }

-- Invalid calls
SELECT 'invalid', ST_NewEdgesSplit('city_data', 999, 'SRID=4326;POINT(36 26, 38 30)');
SELECT 'invalid', ST_NewEdgesSplit('city_data', 10, 'SRID=4326;POINT(28 15)');
SELECT 'invalid', ST_NewEdgesSplit('', 10, 'SRID=4326;POINT(28 14)');
SELECT 'invalid', ST_NewEdgesSplit(NULL, 10, 'SRID=4326;POINT(28 14)');
SELECT 'invalid', ST_NewEdgesSplit('city_data', NULL, 'SRID=4326;POINT(28 14)');
SELECT 'invalid', ST_NewEdgesSplit('city_data', 10, NULL);
SELECT 'invalid', ST_NewEdgesSplit('fake', 10, 'SRID=4326;POINT(28 14)');

-- Non-isolated edge
SELECT 'noniso', ST_NewEdgesSplit('city_data', 10, 'SRID=4326;POINT(28 14)');
SELECT check_changes();

-- Isolated edge
SELECT 'iso', ST_NewEdgesSplit('city_data', 25, 'SRID=4326;POINT(11 35)');
SELECT check_changes();

-- Dangling on end point
SELECT 'dangling_end', ST_NewEdgesSplit('city_data', 3, 'SRID=4326;POINT(25 32)');
SELECT check_changes();

-- Dangling on start point
SELECT 'dangling_start', ST_NewEdgesSplit('city_data', 4, 'SRID=4326;POINT(45 32)');
SELECT check_changes();

-- Splitting closed edge
SELECT 'closed', ST_NewEdgesSplit('city_data', 1, 'SRID=4326;POINT(3 38)');
SELECT check_changes();

--
-- Split an edge referenced by multiple TopoGeometries
--
-- See https://trac.osgeo.org/postgis/ticket/3407
--
CREATE TABLE city_data.fl(id varchar);
SELECT 'L' || topology.AddTopoGeometryColumn('city_data',
  'city_data', 'fl', 'g', 'LINESTRING');
INSERT INTO city_data.fl VALUES
 ('E7.1', topology.CreateTopoGeom('city_data', 2, 1, '{{7,2}}')),
 ('E7.2', topology.CreateTopoGeom('city_data', 2, 1, '{{7,2}}'));
SELECT '#3407', ST_ModEdgeSplit('city_data', 7, 'SRID=4326;POINT(28 22)');
SELECT check_changes();

-- Robustness of edge splitting (#1711)

-- clean all up first
DELETE FROM city_data.edge_data;
DELETE FROM city_data.node;
DELETE FROM city_data.face where face_id > 0;
SELECT 'seq_reset',
       setval('city_data.edge_data_edge_id_seq', 1, false),
       setval('city_data.face_face_id_seq', 1, false),
       setval('city_data.node_node_id_seq', 1, false);

CREATE TEMP TABLE t AS
SELECT
ST_SetSRID(
'01020000000400000000000000000034400000000000002440000000000000244000000000000024400000000000002240000000000000284000000000000024400000000000003440'
::geometry, 4326) as line,
ST_SetSRID(
'010100000000000000000022400000000000002840'
::geometry, 4326) as point,
null::int as edge_id,
null::int as node_id
;

UPDATE t SET edge_id = AddEdge('city_data', line);
UPDATE t SET node_id = ST_NewEdgesSplit('city_data', t.edge_id, t.point);
SELECT 'robust.1', 'E'||edge_id, 'N'||node_id FROM t;
SELECT check_changes();
SELECT 'robust.2',
 ST_Equals(t.point, ST_EndPoint(e1.geom)),
 ST_Equals(t.point, ST_StartPoint(e2.geom))
FROM t, city_data.edge e1, city_data.edge e2, city_data.node n
WHERE n.node_id = t.node_id
 AND e1.end_node = n.node_id
 AND e2.start_node = n.node_id;

DROP TABLE t;

-- ST_NewEdgesSplit honors non-zero topology precision (#785)
SELECT '#785.start' FROM (SELECT topology.CreateTopology('t785', 26986, 0.5)) q;
SELECT '#785.N' || topology.ST_AddIsoNode('t785', 0,
  'SRID=26986;POINT(227575.8 893917.2)'::geometry);
SELECT '#785.N' || topology.ST_AddIsoNode('t785', 0,
  'SRID=26986;POINT(227591.9 893900.4)'::geometry);
SELECT '#785.E' || topology.ST_AddIsoEdge('t785', 1, 2,
  'SRID=26986;LINESTRING(227575.8 893917.2,227591.9 893900.4)'::geometry);
SELECT '#785.N' || nid, ST_AsText(pt)
FROM (
  WITH inp AS MATERIALIZED (
    SELECT 'SRID=26986;POINT(227578.909683258 893913.955113122)'::geometry AS pt
  )
  SELECT topology.ST_NewEdgesSplit('t785', 1, pt) AS nid, pt
  FROM inp
) q;
SELECT '#785.node',
       ST_AsText(ST_SnapToGrid(geom, 0.001))
FROM t785.node
WHERE node_id = 3;
SELECT '#785.edge',
       edge_id,
       start_node,
       end_node,
       ST_AsText(ST_SnapToGrid(geom, 0.001))
FROM t785.edge
ORDER BY edge_id;
-- A point within tolerance of an endpoint must not create a zero-length edge.
SELECT '#785.endpoint', topology.ST_NewEdgesSplit('t785', 2,
  'SRID=26986;POINT(227575.7 893917.3)'::geometry);
SELECT '#785.endpoint.edges', count(*), bool_and(ST_Length(geom) > 0)
FROM t785.edge;
-- A point beyond tolerance and ST_ModEdgeSplit with a nearby point must fail.
SELECT '#785.beyond', topology.ST_NewEdgesSplit('t785', 3,
  'SRID=26986;POINT(227586.0 893908.0)'::geometry);
SELECT '#785.modedgesplit', topology.ST_ModEdgeSplit('t785', 3,
  ST_Translate(ST_LineInterpolatePoint(
    (SELECT geom FROM t785.edge WHERE edge_id = 3), 0.5), 0.1, 0));
-- Reject a point in a different SRID and a collection argument.
SELECT '#785.collection', topology.ST_NewEdgesSplit('t785', 3,
  'SRID=26986;GEOMETRYCOLLECTION(POINT(227578.9 893914))'::geometry);
SELECT '#785.empty', topology.ST_NewEdgesSplit('t785', 3,
  'SRID=26986;POINT EMPTY'::geometry);
SELECT '#785.srid', topology.ST_NewEdgesSplit('t785', 3,
  ST_SetSRID(ST_LineInterpolatePoint(
    (SELECT geom FROM t785.edge WHERE edge_id = 3), 0.5), 4326));
SELECT '#785.valid', count(*) FROM topology.ValidateTopology('t785');
SELECT '#785.drop' FROM (SELECT topology.DropTopology('t785')) q;

-- Multi-segment vertex snap and closed-loop edge snap.
SELECT '#785.multi.start' FROM (SELECT topology.CreateTopology('t785m', 0, 0.5)) q;
SELECT topology.ST_AddIsoNode('t785m', 0, 'POINT(0 0)'::geometry);
SELECT topology.ST_AddIsoNode('t785m', 0, 'POINT(10 0)'::geometry);
SELECT topology.ST_AddIsoEdge('t785m', 1, 2, 'LINESTRING(0 0,5 0,10 0)'::geometry);
SELECT topology.ST_NewEdgesSplit('t785m', 1, 'POINT(5 0.2)'::geometry);
SELECT '#785.multi.edge', edge_id, ST_AsText(geom) FROM t785m.edge ORDER BY edge_id;
SELECT topology.ST_AddIsoNode('t785m', 0, 'POINT(20 0)'::geometry);
SELECT topology.ST_AddEdgeNewFaces('t785m', 4, 4, 'LINESTRING(20 0,30 0,30 10,20 10,20 0)'::geometry);
SELECT '#785.loop.endpoint', topology.ST_NewEdgesSplit('t785m', 4, 'POINT(19.9 -0.1)'::geometry);
SELECT '#785.loop.split', topology.ST_NewEdgesSplit('t785m', 4, 'POINT(25 0.2)'::geometry);
SELECT '#785.multi.valid', count(*) FROM topology.ValidateTopology('t785m');
-- An interior snap onto an existing node must raise coincident node rather
-- than inserting a duplicate node.
INSERT INTO t785m.node(containing_face, geom) VALUES (0, 'POINT(1 0)'::geometry);
SELECT '#785.coincident', topology.ST_NewEdgesSplit('t785m', 2, 'POINT(1 0.2)'::geometry);
SELECT '#785.multi.drop' FROM (SELECT topology.DropTopology('t785m')) q;

-- Interpolate Z while snapping a point to a 3D edge; topology tables do not
-- support M, so an M point must be rejected rather than silently dropping M.
SELECT '#785.z.start' FROM (SELECT topology.CreateTopology('t785z', 26986, 0.5, true)) q;
SELECT topology.ST_AddIsoNode('t785z', 0, 'SRID=26986;POINT Z(0 0 10)'::geometry);
SELECT topology.ST_AddIsoNode('t785z', 0, 'SRID=26986;POINT Z(10 0 20)'::geometry);
SELECT topology.ST_AddIsoEdge('t785z', 1, 2,
  'SRID=26986;LINESTRING Z(0 0 10,10 0 20)'::geometry);
SELECT '#785.z.immutable', nid, ST_AsEWKT(pt)
FROM (
  WITH inp AS MATERIALIZED (
    SELECT 'SRID=26986;POINT Z(5 0.2 999)'::geometry AS pt
  )
  SELECT topology.ST_NewEdgesSplit('t785z', 1, pt) AS nid, pt
  FROM inp
) q;
SELECT '#785.z.node', node_id, ST_AsEWKT(geom)
FROM t785z.node WHERE node_id = 3;
SELECT '#785.z.edge', edge_id, ST_AsEWKT(geom)
FROM t785z.edge ORDER BY edge_id;
SELECT '#785.z.2d', topology.ST_NewEdgesSplit('t785z', 3,
  'SRID=26986;POINT(7 0.2)'::geometry);
SELECT '#785.m', topology.ST_NewEdgesSplit('t785z', 3,
  'SRID=26986;POINT ZM(7 0.2 17 100)'::geometry);
SELECT '#785.z.valid', count(*) FROM topology.ValidateTopology('t785z');
SELECT '#785.z.drop' FROM (SELECT topology.DropTopology('t785z')) q;

-- Exact Z/X/Y parity between split node and split edge endpoints (no double-projection drift).
SELECT '#785.zd.start' FROM (SELECT topology.CreateTopology('t785zd', 0, 0.5, true)) q;
SELECT topology.ST_AddIsoNode('t785zd', 0, 'POINT Z(0 0 0)'::geometry);
SELECT topology.ST_AddIsoNode('t785zd', 0, 'POINT Z(3 1 100)'::geometry);
SELECT topology.ST_AddIsoEdge('t785zd', 1, 2, 'LINESTRING Z(0 0 0,3 1 100)'::geometry);
SELECT '#785.zd.split', topology.ST_NewEdgesSplit('t785zd', 1, 'POINT Z(1 0 100)'::geometry);
SELECT '#785.zd.parity',
       ST_Z(n.geom) = ST_Z(ST_EndPoint(e1.geom)) AS z_eq_e1,
       ST_Z(n.geom) = ST_Z(ST_StartPoint(e2.geom)) AS z_eq_e2,
       ST_Z(n.geom) = 30 AS z_eq_30,
       ST_OrderingEquals(n.geom, ST_EndPoint(e1.geom)) AS eq3d_e1,
       ST_OrderingEquals(n.geom, ST_StartPoint(e2.geom)) AS eq3d_e2,
       ST_AsText(n.geom),
       ST_AsText(e1.geom),
       ST_AsText(e2.geom)
FROM t785zd.node n, t785zd.edge e1, t785zd.edge e2
WHERE n.node_id = 3 AND e1.edge_id = 2 AND e2.edge_id = 3;
SELECT '#785.zd.valid', count(*) FROM topology.ValidateTopology('t785zd');
SELECT '#785.zd.drop' FROM (SELECT topology.DropTopology('t785zd')) q;

DROP FUNCTION check_changes();
SELECT DropTopology('city_data');

-- Splitting an edge referenced by a lineal TopoGeometry must retain both
-- replacement edges in the relation table.
SELECT 'sec112|T' || (topology.CreateTopology('sec112', 0, 0) > 0);
SELECT 'sec112|N' || topology.ST_AddIsoNode('sec112', 0, 'POINT(0 0)');
SELECT 'sec112|N' || topology.ST_AddIsoNode('sec112', 0, 'POINT(10 0)');
SELECT 'sec112|E' || topology.ST_AddIsoEdge('sec112', 1, 2, 'LINESTRING(0 0, 10 0)');
CREATE TABLE sec112.feature (id integer);
SELECT 'sec112|L' || topology.AddTopoGeometryColumn('sec112', 'sec112', 'feature', 'geom', 'LINESTRING');
INSERT INTO sec112.feature (id, geom) VALUES
  (1, topology.CreateTopoGeom('sec112', 2, 1, '{{1,2}}'));
SELECT 'sec112|N' || topology.ST_NewEdgesSplit('sec112', 1, 'POINT(5 0)');
-- Check this feature's exact replacement ids; a row count could accept the old edge and an unrelated edge.
SELECT 'sec112|both_split_edges_referenced=' ||
       (array_agg(element_id ORDER BY element_id) = ARRAY[2,3])::text
FROM sec112.relation
WHERE layer_id = 1
  AND topogeo_id = (SELECT (geom).id FROM sec112.feature WHERE id = 1);
DROP TABLE sec112.feature;
SELECT 'sec112|' || topology.DropTopology('sec112');

select '---';

-- Regression test for ST_NewEdgesSplit can cause invalid topology
-- See https://trac.osgeo.org/postgis/ticket/5795
select '#5795|Regression test starting';
select '#5795|Create t5795' from (select null from topology.createtopology('t5795', 0, 0)) q;
select '#5795|N' || topology.st_addisonode('t5795', 0, st_geomfromtext('POINT(0 0)'));
select '#5795|N' || topology.st_addisonode('t5795', 0, st_geomfromtext('POINT(10 10)'));
select '#5795|E' || topology.st_addisoedge('t5795', 1, 2, st_geomfromtext('LINESTRING(0 0, 10 0, 10 10)'));
select '#5795|E' || topology.st_addedgenewfaces('t5795', 2, 1, st_geomfromtext('LINESTRING(10 10, 0 10, 0 0)'));
select '#5795|N' || topology.st_newedgessplit('t5795', 1, st_geomfromtext('POINT(5 0)'));
select '#5795|E' || edge_id, next_left_edge, next_right_edge, left_face, right_face from t5795.edge_data order by edge_id;
select '#5795|V1' ||topology.validatetopology('t5795');
select '#5795|N' || topology.st_newedgessplit('t5795', 4, st_geomfromtext('POINT(10 5)'));
select '#5795|E' || edge_id, next_left_edge, next_right_edge, left_face, right_face from t5795.edge_data order by edge_id;
select '#5795|V2' ||topology.validatetopology('t5795');
select '#5795|E' || topology.st_addedgenewfaces('t5795', 3, 4, st_geomfromtext('LINESTRING(5 0, 10 5)'));
select '#5795|E' || edge_id, next_left_edge, next_right_edge, left_face, right_face from t5795.edge_data order by edge_id;
select '#5795|V3' ||topology.validatetopology('t5795');
select '#5795|N' || topology.st_newedgessplit('t5795', 7, st_geomfromtext('POINT(7.5 2.5)'));
select '#5795|E' || edge_id, next_left_edge, next_right_edge, left_face, right_face from t5795.edge_data order by edge_id;
select '#5795|V4' ||topology.validatetopology('t5795');
select '#5795|N' || topology.st_newedgessplit('t5795', 5, st_geomfromtext('POINT(10 2.5)'));
select '#5795|E' || edge_id, next_left_edge, next_right_edge, left_face, right_face from t5795.edge_data order by edge_id;
select '#5795|V5' || topology.validatetopology('t5795');
select '#5795|E' || topology.st_addedgenewfaces('t5795', 5, 6, st_geomfromtext('LINESTRING(7.5 2.5, 10 2.5)'));
select topology.validatetopology('t5795');
select '#5795|Drop t5795' from (select null from topology.droptopology('t5795')) q;
select '#5795|Regression test finished';

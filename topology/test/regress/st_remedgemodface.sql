\set VERBOSITY terse
set client_min_messages to ERROR;

-- Import city_data
\i :top_builddir/topology/test/load_topology-4326.sql

-- Utility functions for the test {

CREATE TEMP TABLE orig_node_summary(node_id int8, containing_face int8);
CREATE OR REPLACE FUNCTION save_nodes()
RETURNS VOID
AS $$
  TRUNCATE TABLE orig_node_summary;
  INSERT INTO orig_node_summary
  SELECT node_id,
    containing_face
    FROM city_data.node;
$$ LANGUAGE 'sql';

CREATE OR REPLACE FUNCTION check_nodes(lbl text)
RETURNS TABLE (l text, o text, node_id int8,
    containing_face int8)
AS $$
DECLARE
  sql1 text;
  sql2 text;
  q text;
BEGIN
  sql1 := 'node_id,
      containing_face
  		FROM city_data.node';
  sql2 := 'node_id, containing_face
  		FROM orig_node_summary';

  q := format(
    $SQL$
      (
          SELECT %1$L, '+' as op, %2$s
            EXCEPT
          SELECT %1$L, '+', %3$s
      ) UNION ALL (
          SELECT %1$L, '-', %3$s
            EXCEPT
          SELECT %1$L, '-', %2$s
      )
      ORDER BY node_id, op
    $SQL$,
    lbl,
    sql1,
    sql2
  );

  RAISE DEBUG '%', q;

  RETURN QUERY EXECUTE q;

END
$$ LANGUAGE 'plpgsql';

CREATE TEMP TABLE orig_edge_summary (edge_id int8, next_left_edge int8, next_right_edge int8, left_face int8, right_face int8);
CREATE OR REPLACE FUNCTION save_edges()
RETURNS VOID
AS $$
  TRUNCATE orig_edge_summary;
  INSERT INTO orig_edge_summary
  SELECT edge_id,
    next_left_edge, next_right_edge, left_face, right_face
    FROM city_data.edge_data;
$$ LANGUAGE 'sql';

CREATE OR REPLACE FUNCTION check_edges(lbl text)
RETURNS TABLE (l text, o text, edge_id int8,
    next_left_edge int8, next_right_edge int8,
    left_face int8, right_face int8)
AS $$
DECLARE
  rec RECORD;
  sql1 text;
  sql2 text;
  q text;
BEGIN
  sql1 := 'edge_id,
      next_left_edge, next_right_edge, left_face, right_face
  		FROM city_data.edge_data';
  sql2 := 'edge_id,
  		next_left_edge, next_right_edge, left_face, right_face
  		FROM orig_edge_summary';

  q := format(
    $SQL$
      (
          SELECT %1$L, '+' as op, %2$s
            EXCEPT
          SELECT %1$L, '+', %3$s
      ) UNION ALL (
          SELECT %1$L, '-', %3$s
            EXCEPT
          SELECT %1$L, '-', %2$s
      )
      ORDER BY edge_id, op
    $SQL$,
    lbl,
    sql1,
    sql2
  );

  RAISE DEBUG '%', q;

  RETURN QUERY EXECUTE q;

END
$$ LANGUAGE 'plpgsql';

CREATE TEMP TABLE orig_face_summary(face_id int8, mbr geometry);
CREATE OR REPLACE FUNCTION save_faces()
RETURNS VOID
AS $$
  TRUNCATE orig_face_summary;
  INSERT INTO orig_face_summary
  SELECT face_id, mbr
    FROM city_data.face;
$$ LANGUAGE 'sql';

CREATE OR REPLACE FUNCTION check_faces(lbl text)
RETURNS TABLE (l text, o text, face_id int8, mbr text)
AS $$
DECLARE
  sql1 text;
  sql2 text;
  q text;
BEGIN
  sql1 := 'face_id, ST_AsEWKT(mbr) FROM city_data.face';
  sql2 := 'face_id, ST_AsEWKT(mbr) FROM orig_face_summary';

  q := format(
    $SQL$
      (
          SELECT %1$L, '+' as op, %2$s
            EXCEPT
          SELECT %1$L, '+', %3$s
      ) UNION ALL (
          SELECT %1$L, '-', %3$s
            EXCEPT
          SELECT %1$L, '-', %2$s
      )
      ORDER BY face_id, op
    $SQL$,
    lbl,
    sql1,
    sql2
  );

  RAISE DEBUG '%', q;

  RETURN QUERY EXECUTE q;

END
$$ language 'plpgsql';

-- Runs a query and returns whether an error was thrown
-- Useful when the error message depends on the execution plan taken (parallelism)
CREATE OR REPLACE FUNCTION catch_error(query text)
RETURNS bool
AS $$
BEGIN
    EXECUTE query;
    RETURN FALSE;
EXCEPTION
    WHEN OTHERS THEN
        RETURN TRUE;
END
$$ LANGUAGE 'plpgsql';

-- }

-- Save current state
SELECT save_edges(); SELECT save_faces(); SELECT save_nodes();

-- Bogus calls -- {
SELECT topology.ST_RemEdgeModFace('city_data', null);
SELECT topology.ST_RemEdgeModFace(null, 1);
SELECT topology.ST_RemEdgeModFace('', 1);
SELECT topology.ST_RemEdgeModFace('city_data', 0); -- non-existent
SELECT topology.ST_RemEdgeModFace('city_data', 143); -- non-existent
SELECT * FROM check_nodes('bogus');
SELECT * FROM check_edges('bogus');
SELECT * FROM check_faces('bogus');
-- }

-- Remove isolated edge
SELECT 'RM(25)', topology.ST_RemEdgeModFace('city_data', 25);
SELECT * FROM check_nodes('RM(25)/nodes');
SELECT * FROM check_edges('RM(25)/edges');
SELECT * FROM check_faces('RM(25)/faces');
SELECT save_edges(); SELECT save_faces(); SELECT save_nodes();

-- Remove edge not forming a ring
SELECT 'RM(4)', topology.ST_RemEdgeModFace('city_data', 4);
SELECT * FROM check_nodes('RM(4)/nodes');
SELECT * FROM check_edges('RM(4)/edges');
SELECT * FROM check_faces('RM(4)/faces');
SELECT save_edges(); SELECT save_faces(); SELECT save_nodes();

-- Face 1's MBR already covers face 9's MBR.
SELECT 'RM(26)', topology.ST_RemEdgeModFace('city_data', 26);
SELECT 'RM(26)/mbr preserved', ST_Equals(f.mbr, orig.mbr)
  FROM city_data.face f JOIN orig_face_summary orig USING (face_id)
  WHERE face_id = 1;
SELECT * FROM check_nodes('RM(26)/nodes');
SELECT * FROM check_edges('RM(26)/edges');
SELECT * FROM check_faces('RM(26)/faces');
SELECT save_edges(); SELECT save_faces(); SELECT save_nodes();

-- Face 6 needs a larger MBR to cover face 3.
SELECT 'RM(9)', topology.ST_RemEdgeModFace('city_data', 9);
SELECT 'RM(9)/mbr expanded', ST_Equals(mbr, (
  SELECT ST_Envelope(ST_Collect(mbr)) FROM orig_face_summary WHERE face_id IN (3, 6)
))
  FROM city_data.face WHERE face_id = 6;
SELECT * FROM check_nodes('RM(9)/nodes');
SELECT * FROM check_edges('RM(9)/edges');
SELECT * FROM check_faces('RM(9)/faces');
SELECT save_edges(); SELECT save_faces(); SELECT save_nodes();

-- Heal faces 4 and 11 -- should drop them and create a new face
-- New face has a mbr being the union of the dropped faces
SELECT 'RM(19)', topology.ST_RemEdgeModFace('city_data', 19);
SELECT * FROM check_nodes('RM(19)/nodes');
SELECT * FROM check_edges('RM(19)/edges');
SELECT * FROM check_faces('RM(19)/faces');
SELECT save_edges(); SELECT save_faces(); SELECT save_nodes();

-- Heal faces 7 and 12 -- should drop them and create a new face
-- New face has a mbr equal to previous face 12.
-- This healing leaves edge 20 dangling
SELECT 'RM(10)', topology.ST_RemEdgeModFace('city_data', 10);
SELECT * FROM check_nodes('RM(10)/nodes');
SELECT * FROM check_edges('RM(10)/edges');
SELECT * FROM check_faces('RM(10)/faces');
SELECT save_edges(); SELECT save_faces(); SELECT save_nodes();

-- Drop dangling edge, no faces change
SELECT 'RM(20)', topology.ST_RemEdgeModFace('city_data', 20);
SELECT * FROM check_nodes('RM(20)/nodes');
SELECT * FROM check_edges('RM(20)/edges');
SELECT * FROM check_faces('RM(20)/faces');
SELECT save_edges(); SELECT save_faces(); SELECT save_nodes();

-- Universe flooding existing face
SELECT 'RM(15)', topology.ST_RemEdgeModFace('city_data', 15);
SELECT * FROM check_nodes('RM(15)/nodes');
SELECT * FROM check_edges('RM(15)/edges');
SELECT * FROM check_faces('RM(15)/faces');
SELECT save_edges(); SELECT save_faces(); SELECT save_nodes();

-- Universe flooding existing single-edge (closed) face
-- with dangling edge starting from the closing node and
-- going inside.
-- Closed edge is in CW order.
SELECT 'RM(2)', topology.ST_RemEdgeModFace('city_data', 2);
SELECT * FROM check_nodes('RM(2)/nodes');
SELECT * FROM check_edges('RM(2)/edges');
SELECT * FROM check_faces('RM(2)/faces');
SELECT save_edges(); SELECT save_faces(); SELECT save_nodes();

-- Universe flooding existing single-edge (closed) face
-- with dangling edge coming from inside and ending to the closing node
-- Closed edge is in CW order.
-- Requires reconstructing the outer ring
SELECT 'NE(27)', topology.ST_AddEdgeNewFaces('city_data', 3, 3, 'SRID=4326;LINESTRING(25 35, 30 27, 20 27, 25 35)');
SELECT * FROM check_nodes('NE(27)/nodes');
SELECT * FROM check_edges('NE(27)/edges');
SELECT * FROM check_faces('NE(27)/faces');
SELECT save_edges(); SELECT save_faces(); SELECT save_nodes();
-- Here's the removal
SELECT 'RM(27)', topology.ST_RemEdgeModFace('city_data', 27);
SELECT * FROM check_nodes('RM(27)/nodes');
SELECT * FROM check_edges('RM(27)/edges');
SELECT * FROM check_faces('RM(27)/faces');
SELECT save_edges(); SELECT save_faces(); SELECT save_nodes();

-- Universe flooding existing single-edge (closed) face
-- with dangling edge coming from inside and ending to the closing node
-- Closed edge is in CCW order.
-- Requires reconstructing the outer ring
SELECT 'NE(28)', topology.ST_AddEdgeNewFaces('city_data', 3, 3, 'SRID=4326;LINESTRING(25 35, 20 27, 30 27, 25 35)');
SELECT * FROM check_nodes('NE(28)/nodes');
SELECT * FROM check_edges('NE(28)/edges');
SELECT * FROM check_faces('NE(28)/faces');
SELECT save_edges(); SELECT save_faces(); SELECT save_nodes();
-- Here's the removal
SELECT 'RM(28)', topology.ST_RemEdgeModFace('city_data', 28);
SELECT * FROM check_nodes('RM(28)/nodes');
SELECT * FROM check_edges('RM(28)/edges');
SELECT * FROM check_faces('RM(28)/faces');
SELECT save_edges(); SELECT save_faces(); SELECT save_nodes();

-- Universe flooding existing single-edge (closed) face
-- with dangling edge starting from closing node and going inside.
-- Closed edge is in CCW order.
-- Requires reconstructing the outer ring
SELECT 'NE(29)', topology.ST_AddEdgeNewFaces('city_data', 2, 2, 'SRID=4326;LINESTRING(25 30, 28 37, 22 37, 25 30)');
SELECT * FROM check_nodes('NE(29)/nodes');
SELECT * FROM check_edges('NE(29)/edges');
SELECT * FROM check_faces('NE(29)/faces');
SELECT save_edges(); SELECT save_faces(); SELECT save_nodes();
-- Here's the removal
SELECT 'RM(29)', topology.ST_RemEdgeModFace('city_data', 29);
SELECT * FROM check_nodes('RM(29)/nodes');
SELECT * FROM check_edges('RM(29)/edges');
SELECT * FROM check_faces('RM(29)/faces');
SELECT save_edges(); SELECT save_faces(); SELECT save_nodes();

-- Universe flooding existing single-edge (closed) face
-- with dangling edges both inside and outside
-- Closed edge in CW order.
-- Requires adding an edge and reconstructing the outer ring
SELECT 'NE(30)', topology.ST_AddEdgeNewFaces('city_data', 4, 3, 'SRID=4326;LINESTRING(20 37, 25 35)');
SELECT 'NE(31)', topology.ST_AddEdgeNewFaces('city_data', 3, 3, 'SRID=4326;LINESTRING(25 35, 18 35, 18 40, 25 35)');
SELECT * FROM check_nodes('NE(30,31)/nodes');
SELECT * FROM check_edges('NE(30,31)/edges');
SELECT * FROM check_faces('NE(30,31)/faces');
SELECT save_edges(); SELECT save_faces(); SELECT save_nodes();
-- Here's the removal
SELECT 'RM(31)', topology.ST_RemEdgeModFace('city_data', 31);
SELECT * FROM check_nodes('RM(31)/nodes');
SELECT * FROM check_edges('RM(31)/edges');
SELECT * FROM check_faces('RM(31)/faces');
SELECT save_edges(); SELECT save_faces(); SELECT save_nodes();

-- Universe flooding existing single-edge (closed) face
-- with dangling edges both inside
-- Closed edge in CW order.
-- Requires reconstructing the outer ring
SELECT 'NE(32)', topology.ST_AddEdgeNewFaces('city_data', 3, 3, 'SRID=4326;LINESTRING(25 35, 18 35, 18 40, 28 40, 28 27, 18 27, 25 35)');
SELECT * FROM check_nodes('NE(32)/nodes');
SELECT * FROM check_edges('NE(32)/edges');
SELECT * FROM check_faces('NE(32)/faces');
SELECT save_edges(); SELECT save_faces(); SELECT save_nodes();
-- Here's the removal
SELECT 'RM(32)', topology.ST_RemEdgeModFace('city_data', 32);
SELECT * FROM check_nodes('RM(32)/nodes');
SELECT * FROM check_edges('RM(32)/edges');
SELECT * FROM check_faces('RM(32)/faces');
SELECT save_edges(); SELECT save_faces(); SELECT save_nodes();

-- Universe flooding existing single-edge (closed) face
-- with dangling edges both inside
-- Closed edge in CCW order.
-- Requires reconstructing the outer ring
SELECT 'NE(33)', topology.ST_AddEdgeNewFaces('city_data', 3, 3,
  'SRID=4326;LINESTRING(25 35,18 27,28 27,28 40,18 40,18 35,25 35)');
SELECT * FROM check_nodes('NE(33)/nodes');
SELECT * FROM check_edges('NE(33)/edges');
SELECT * FROM check_faces('NE(33)/faces');
SELECT save_edges(); SELECT save_faces(); SELECT save_nodes();
-- Here's the removal
SELECT 'RM(33)', topology.ST_RemEdgeModFace('city_data', 33);
SELECT * FROM check_nodes('RM(33)/nodes');
SELECT * FROM check_edges('RM(33)/edges');
SELECT * FROM check_faces('RM(33)/faces');
SELECT save_edges(); SELECT save_faces(); SELECT save_nodes();

-- Universe flooding existing single-edge (closed) face
-- with dangling edge starting from closing node and going outside.
-- Closed edge is in CW order.
-- Requires reconstructing the outer ring
SELECT 'NE(34)', topology.ST_AddEdgeNewFaces('city_data', 2, 2,
 'SRID=4326;LINESTRING(25 30, 28 27, 22 27, 25 30)');
SELECT * FROM check_nodes('NE(34)/nodes');
SELECT * FROM check_edges('NE(34)/edges');
SELECT * FROM check_faces('NE(34)/faces');
SELECT save_edges(); SELECT save_faces(); SELECT save_nodes();
-- Here's the removal
SELECT 'RM(34)', topology.ST_RemEdgeModFace('city_data', 34);
SELECT * FROM check_nodes('RM(34)/nodes');
SELECT * FROM check_edges('RM(34)/edges');
SELECT * FROM check_faces('RM(34)/faces');
SELECT save_edges(); SELECT save_faces(); SELECT save_nodes();

-- Universe flooding existing single-edge (closed) face
-- with dangling edge starting from closing node and going outside.
-- Closed edge is in CCW order.
-- Requires reconstructing the outer ring
SELECT 'NE(35)', topology.ST_AddEdgeNewFaces('city_data', 2, 2,
 'SRID=4326;LINESTRING(25 30,22 27,28 27,25 30)'
);
SELECT * FROM check_nodes('NE(35)/nodes');
SELECT * FROM check_edges('NE(35)/edges');
SELECT * FROM check_faces('NE(35)/faces');
SELECT save_edges(); SELECT save_faces(); SELECT save_nodes();
-- Here's the removal
SELECT 'RM(35)', topology.ST_RemEdgeModFace('city_data', 35);
SELECT * FROM check_nodes('RM(35)/nodes');
SELECT * FROM check_edges('RM(35)/edges');
SELECT * FROM check_faces('RM(35)/faces');
SELECT save_edges(); SELECT save_faces(); SELECT save_nodes();

SELECT topology.DropTopology('city_data');

-------------------------------------------------------------------------
-- Now test in presence of features
-------------------------------------------------------------------------
-- {

-- Import city_data
\i :top_builddir/topology/test/load_topology.sql
\i ../load_features.sql
\i ../cache_geometries.sql

-- A city_street is defined by edge 3, can't drop
SELECT '*RM(3)', topology.ST_RemEdgeModFace('city_data', 3);
-- A city_street is defined by edge 4 and 5, can't drop any of the two
SELECT '*RM(4)', topology.ST_RemEdgeModFace('city_data', 4);
SELECT '*RM(5)', topology.ST_RemEdgeModFace('city_data', 5);

-- Two land_parcels (P2 and P3) are defined by either face
-- 5 but not face 4 or by face 4 but not face 5, so we can't heal
-- the faces by dropping edge 17
SELECT '*RM(17)', catch_error($$SELECT topology.ST_RemEdgeModFace('city_data', 17)$$);

-- Dropping edge 11 is fine as it heals faces 5 and 8, which
-- only serve definition of land_parcel P3 which contains both
SELECT 'RM(11)', 'relations_before:', count(*) FROM city_data.relation;
SELECT 'RM(11)', topology.ST_RemEdgeModFace('city_data', 11);
SELECT 'RM(11)', 'relations_after:', count(*) FROM city_data.relation;

-- Land parcel P3 is now defined by face 8, so we can't drop
-- any edge which would destroy that face.
SELECT '*RM(8)', topology.ST_RemEdgeModFace('city_data', 8); -- face_right=8
SELECT '*RM(15)', topology.ST_RemEdgeModFace('city_data', 15); -- face_left=8

-- Check that no land_parcel objects had topology changed
SELECT 'RM(11)', feature_name,
 ST_Equals( ST_Multi(feature::geometry), ST_Multi(the_geom) ) as unchanged
 FROM features.land_parcels;

SELECT topology.DropTopology('city_data');
DROP SCHEMA features CASCADE;

-- }
-------------------------------------------------------------------------
-------------------------------------------------------------------------
-------------------------------------------------------------------------


-------------------------------------------------------------------------
-- Test for https://trac.osgeo.org/postgis/ticket/5106
-------------------------------------------------------------------------

BEGIN;
SELECT NULL FROM topology.CreateTopology('t5106');
INSERT INTO t5106.node VALUES ( 1, NULL, 'POINT(0 0)' );
-- Cannot reference non-existing faces w/out dropping
-- these constraints
ALTER TABLE t5106.edge_data DROP constraint left_face_exists;
ALTER TABLE t5106.edge_data DROP constraint right_face_exists;
INSERT INTO t5106.edge VALUES
(
	1, -- edge_id
	1, 1, -- start/end node
	1, -1, -- next left/right edge
	1, 2, -- left/right faces (different, both non-0 and non existent)
  'LINESTRING(0 0,10 0,10 10,0 0)'
);
DO $BODY$
BEGIN
	PERFORM ST_RemEdgeModFace('t5106', 1);
	RAISE EXCEPTION '#5106 failed throwing an exception';
EXCEPTION WHEN OTHERS THEN
	RAISE EXCEPTION '#5106 threw: %', SQLERRM;
END;
$BODY$ LANGUAGE 'plpgsql';
ROLLBACK;

-------------------------------------------------------------------------
-- Update sets must accommodate malformed topologies with many incident edges
-------------------------------------------------------------------------
BEGIN;
SELECT topology.CreateTopology('t050', 0, 0, false) > 0;
INSERT INTO t050.node VALUES (1, NULL, 'POINT(0 0)');
INSERT INTO t050.edge_data
  (edge_id, start_node, end_node, next_left_edge, abs_next_left_edge,
   next_right_edge, abs_next_right_edge, left_face, right_face, geom)
VALUES
  (1, 1, 1, 1, 1, -1, 1, 0, 0, 'LINESTRING(0 0,1 0,0 1,0 0)');
INSERT INTO t050.edge_data
  (edge_id, start_node, end_node, next_left_edge, abs_next_left_edge,
   next_right_edge, abs_next_right_edge, left_face, right_face, geom)
SELECT edge_id, 1, 1, 1, 1, -1, 1, 0, 0,
       ST_GeomFromText(format('LINESTRING(0 0,%s 0,0 %s,0 0)', edge_id, edge_id), 0)
FROM generate_series(2, 41) AS edge_id;
SELECT topology.ST_RemEdgeModFace('t050', 1);
ROLLBACK;

-- Removing one edge of a two-edge ring rewires both links of the survivor.
BEGIN;
SELECT topology.CreateTopology('remedge_cache') AS old_topology_id \gset
SELECT topology.ST_AddIsoNode('remedge_cache', NULL, 'POINT(0 0)') AS node_a \gset
SELECT topology.ST_AddIsoNode('remedge_cache', NULL, 'POINT(10 0)') AS node_b \gset
SELECT topology.ST_AddEdgeModFace('remedge_cache', :node_a, :node_b,
  'LINESTRING(0 0,10 0)') AS remove_edge \gset
SELECT topology.ST_AddEdgeModFace('remedge_cache', :node_b, :node_a,
  'LINESTRING(10 0,5 5,0 0)') AS keep_edge \gset

-- RenameTopology stores the full name even when PostgreSQL truncates the schema.
SAVEPOINT before_long_name;
SELECT topology.RenameTopology('remedge_cache',
  repeat('x', current_setting('max_identifier_length')::int + 1)) AS long_name \gset
SELECT 'long name removal', topology.ST_RemEdgeModFace(:'long_name', :remove_edge);
SELECT 'long name edge absent', NOT EXISTS
  (SELECT FROM :"long_name".edge_data WHERE edge_id = :remove_edge);
ROLLBACK TO SAVEPOINT before_long_name;

SAVEPOINT before_remove;
-- A bigint lookup must not wrap to an existing int4 edge.
SELECT topology.ST_RemEdgeModFace('remedge_cache', :remove_edge + 4294967296);
ROLLBACK TO SAVEPOINT before_remove;

-- Allow either both old links or neither, even between row updates.
SET CONSTRAINTS remedge_cache.next_left_edge_exists, remedge_cache.next_right_edge_exists IMMEDIATE;
ALTER TABLE remedge_cache.edge_data ADD CONSTRAINT both_links_rewired
  CHECK (edge_id <> :keep_edge OR ((next_left_edge = :remove_edge) = (next_right_edge = -:remove_edge)));
SET CONSTRAINTS remedge_cache.next_left_edge_exists, remedge_cache.next_right_edge_exists DEFERRED;
SELECT 'ring edge removal', topology.ST_RemEdgeModFace('remedge_cache', :remove_edge);
SELECT 'two links rewired', next_left_edge = -:keep_edge AND next_right_edge = :keep_edge
  AND abs_next_left_edge = :keep_edge AND abs_next_right_edge = :keep_edge
  FROM remedge_cache.edge_data WHERE edge_id = :keep_edge;
SELECT 'ring removed valid', NOT EXISTS (SELECT FROM topology.ValidateTopology('remedge_cache'));
ROLLBACK TO SAVEPOINT before_remove;

SELECT 'savepoint restored',
  (SELECT count(*) = 2 FROM remedge_cache.edge_data)
  AND (SELECT count(*) = 2 FROM remedge_cache.face)
  AND EXISTS (SELECT FROM remedge_cache.edge_data WHERE edge_id = :keep_edge
    AND next_left_edge = :remove_edge AND next_right_edge = -:remove_edge)
  AND NOT EXISTS (SELECT FROM topology.ValidateTopology('remedge_cache'));
SELECT 'savepoint retry', topology.ST_RemEdgeModFace('remedge_cache', :remove_edge);
SET CONSTRAINTS ALL IMMEDIATE;
SELECT topology.DropTopology('remedge_cache') AS dropped_topology \gset

-- Reuse the topology name and ID with wider primitive IDs.
SELECT topology.CreateTopology('remedge_cache', topoid => :old_topology_id,
  usesLargeIDs => true) AS recreated_topology \gset
SELECT setval('remedge_cache.edge_data_edge_id_seq', 3000000000) AS seed \gset
SELECT topology.TopoGeo_AddLineString('remedge_cache', 'LINESTRING(0 0,5 0)') AS wide_edge \gset

SAVEPOINT before_layer;
SELECT 'recreated topology removal', :recreated_topology = :old_topology_id AND :wide_edge > 2147483647,
  topology.ST_RemEdgeModFace('remedge_cache', :wide_edge);
ROLLBACK TO SAVEPOINT before_layer;

-- Adding the layer and rolling back its drop both protect the edge.
CREATE TABLE public.remedge_feature ();
SELECT topology.AddTopoGeometryColumn('remedge_cache', 'public', 'remedge_feature',
  'tg', 'LINE') AS layer_id \gset
INSERT INTO public.remedge_feature VALUES
  (topology.CreateTopoGeom('remedge_cache', 2, :layer_id,
     ARRAY[ARRAY[-:wide_edge, 2]]::topology.topoelementarray));
SAVEPOINT protected_edge;
SELECT topology.ST_RemEdgeModFace('remedge_cache', :wide_edge);
ROLLBACK TO SAVEPOINT protected_edge;
SELECT 'layer feature preserved', ST_Equals(tg::geometry, 'LINESTRING(0 0,5 0)')
  FROM public.remedge_feature;
SAVEPOINT before_layer_drop;
SELECT topology.DropTopoGeometryColumn('public', 'remedge_feature', 'tg') AS dropped_layer \gset
SELECT 'layer dropped removal', topology.ST_RemEdgeModFace('remedge_cache', :wide_edge);
SELECT 'layer dropped edge absent', NOT EXISTS (SELECT FROM remedge_cache.edge_data);
ROLLBACK TO SAVEPOINT before_layer_drop;
SELECT topology.ST_RemEdgeModFace('remedge_cache', :wide_edge);
ROLLBACK;

----------------------------
-- Clean up
----------------------------

DROP FUNCTION save_edges();
DROP FUNCTION check_edges(text);
DROP FUNCTION save_faces();
DROP FUNCTION check_faces(text);
DROP FUNCTION save_nodes();
DROP FUNCTION check_nodes(text);
DROP FUNCTION catch_error(text);

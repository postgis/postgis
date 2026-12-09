\set VERBOSITY terse
set client_min_messages to WARNING;

\i :top_builddir/topology/test/load_topology.sql

-- Add holes touching shell defined in CW order
SELECT NULL FROM topology.TopoGeo_addLineString('city_data', 'LINESTRING(24 14, 23 17,25 17, 24 14)');

-- Add holes touching shell defined in CCW order
SELECT NULL FROM topology.TopoGeo_addLineString('city_data', 'LINESTRING(32 14, 33 17,31 17, 32 14)');

-- Add cluster of edges forming 2 adjacent faces
-- and exposing a node of degree 3 on the upper-right
-- corner where all edge-ends are on the lower-left
-- quadrant and the central edge have the bounding box
-- with smallest x/y
--
SELECT NULL FROM topology.TopoGeo_addLineString('city_data', 'LINESTRING(11 8, 19 12)');
SELECT NULL FROM topology.TopoGeo_addLineString('city_data', 'LINESTRING(12 9, 19 12)');
SELECT NULL FROM topology.TopoGeo_addLineString('city_data', 'LINESTRING(12.42 8.2, 19 12)');
SELECT NULL FROM topology.TopoGeo_addLineString('city_data', 'LINESTRING(11 8, 12 9)');
SELECT NULL FROM topology.TopoGeo_addLineString('city_data', 'LINESTRING(11 8, 12.42 8.2)');

-- Add cluster of edges forming 2 adjacent faces
-- and exposing a node of degree 3 on the bottom-right
-- corner where all edge-ends are on the upper-left
-- quadrant and the central edge have the bounding box
-- with smallest x and biggest y
SELECT NULL FROM topology.TopoGeo_addLineString('city_data', 'LINESTRING(11 20, 19 16)');
SELECT NULL FROM topology.TopoGeo_addLineString('city_data', 'LINESTRING(12 19, 19 16)');
SELECT NULL FROM topology.TopoGeo_addLineString('city_data', 'LINESTRING(12.42 19.8, 19 16)');
SELECT NULL FROM topology.TopoGeo_addLineString('city_data', 'LINESTRING(11 20, 12 19)');
SELECT NULL FROM topology.TopoGeo_addLineString('city_data', 'LINESTRING(11 20, 12.42 19.8)');

-- Add cluster of edges forming 2 adjacent faces
-- and exposing a node of degree 3 on the bottom-left
-- corner where all edge-ends are on the upper-right
-- quadrant and the central edge have the bounding box
-- with biggest x/y
SELECT NULL FROM topology.TopoGeo_addLineString('city_data', 'LINESTRING(45 20, 37 16)');
SELECT NULL FROM topology.TopoGeo_addLineString('city_data', 'LINESTRING(44 19, 37 16)');
SELECT NULL FROM topology.TopoGeo_addLineString('city_data', 'LINESTRING(43.58 19.8, 37 16)');
SELECT NULL FROM topology.TopoGeo_addLineString('city_data', 'LINESTRING(45 20, 44 19)');
SELECT NULL FROM topology.TopoGeo_addLineString('city_data', 'LINESTRING(45 20, 43.58 19.8)');

-- Add cluster of edges forming 2 adjacent faces
-- and exposing a node of degree 3 on the upper-left
-- corner where all edge-ends are on the bottomr-right
-- quadrant and the central edge have the bounding box
-- with biggest x and smallest y
SELECT NULL FROM topology.TopoGeo_addLineString('city_data', 'LINESTRING(45 8, 37 12)');
SELECT NULL FROM topology.TopoGeo_addLineString('city_data', 'LINESTRING(44 9, 37 12)');
SELECT NULL FROM topology.TopoGeo_addLineString('city_data', 'LINESTRING(43.58 8.2, 37 12)');
SELECT NULL FROM topology.TopoGeo_addLineString('city_data', 'LINESTRING(45 8, 44 9)');
SELECT NULL FROM topology.TopoGeo_addLineString('city_data', 'LINESTRING(45 8, 43.58 8.2)');

-- Corner case calls
SELECT 'null1' FROM topology.GetFaceContainingPoint(null, 'POINT(0 0)');
SELECT 'null2' FROM topology.GetFaceContainingPoint('city_data', null);
SELECT 'null3' FROM topology.GetFaceContainingPoint(null, null);
SELECT 'empty' FROM topology.GetFaceContainingPoint('city_data', 'POINT EMPTY');


-- Get face containing the "point on surface" of each face's geometry
SELECT 'pos', face_id, topology.GetFaceContainingPoint(
  'city_data',
  ST_PointOnSurface(
    ST_GetFaceGeometry(
      'city_data',
      face_id
    )
  )
)
FROM city_data.face
WHERE face_id > 0
ORDER BY face_id;

-- Query point on a node incident to multiple faces
SELECT 'e1', topology.GetFaceContainingPoint('city_data', 'POINT(21 14)');

-- Query point on a node incident to universe face and proper face
SELECT 'e2', topology.GetFaceContainingPoint('city_data', 'POINT(9 22)');

-- Query point on a non-dangling edge binding 2 faces
SELECT 'e3', topology.GetFaceContainingPoint('city_data', 'POINT(28 14)');

-- Query point on a non-dangling edge binding universe and proper face
SELECT 'e4', topology.GetFaceContainingPoint('city_data', 'POINT(28 22)');

CREATE TABLE city_data.query_points(id int primary key, g geometry);
INSERT INTO city_data.query_points VALUES
-- Query point near isolated edge in a face
( 1, 'POINT(11 34)' ),
-- Query point near node of closed edge, outside of it
( 2, 'POINT(3.8 30.8)' ),
-- Query point near node of closed edge, inside of it
( 3, 'POINT(4.2 31.2)' ),
-- Query point on a node of degree 1 incident to single face
( 4, 'POINT(25 35)' ),
-- Query point on an dangling edge
( 5, 'POINT(25 33)' ),
-- Query point on a node of degree 2 incident to single face
( 6, 'POINT(57 33)' ),
-- Query point in hole touching shell, near edge having hole on the left
( 7, 'POINT(32 16.9)' ),
-- Query point in hole touching shell, near edge having hole on the right
( 8, 'POINT(24 16.9)' ),
-- Query point collinear with closest incoming segment (right of next one)
( 9, 'POINT(7.1 31)' ),
-- Query point on the right of the closest segment but left of ring
( 10, 'POINT(26 16.8)' ),
-- Query point on the left of the closest segment and left of ring
( 11, 'POINT(26 17.2)' ),
-- Query point on the left of the closest segment but right of ring
( 12, 'POINT(33.05 17.21)' ),
-- Query point on the right of the closest segment and right of ring
( 13, 'POINT(33.1 17.2)' ),
-- Query point near the start of a dangling edge
( 14, 'POINT(8 36)' ),
-- Query point near node of degree 3 with leftmost-bottommost edge
-- not in query point face
( 15, 'POINT(19.5 12.2)' ),
-- Query point near node of degree 3 with leftmost-uppermost edge
-- not in query point face
( 16, 'POINT(19.5 15.8)' ),
-- Query point near node of degree 3 with rightmost-uppermost edge
-- not in query point face
( 17, 'POINT(36.5 15.8)' ),
-- Query point near node of degree 3 with rightmost-bottommost edge
-- not in query point face
( 18, 'POINT(36.5 12.2)' )
;

SELECT 't'||id, topology.GetFaceContainingPoint('city_data', g)
FROM city_data.query_points
ORDER BY id;



SELECT NULL FROM topology.DropTopology('city_data');

-- Robust boundary incidence & side/angle checks under cancellation (#17)
SELECT NULL FROM topology.CreateTopology('gfcp_cancel', 0);
SELECT NULL FROM topology.TopoGeo_addPolygon('gfcp_cancel',
  'POLYGON((0 0, 200000002 200000004, 200000002 200000014, 0 10, 0 0))');
SELECT 'c_in', topology.GetFaceContainingPoint('gfcp_cancel', 'POINT(100000000 100000001)');
SELECT 'c_out', topology.GetFaceContainingPoint('gfcp_cancel', 'POINT(100000001 100000001)');
SELECT 'c_bnd', topology.GetFaceContainingPoint('gfcp_cancel', 'POINT(100000001 100000002)');
SELECT 'c_ulp_in', topology.GetFaceContainingPoint('gfcp_cancel',
  ST_MakePoint(100000001, 100000002 + power(2.0, -26)));
SELECT 'c_ulp_out', topology.GetFaceContainingPoint('gfcp_cancel',
  ST_MakePoint(100000001, 100000002 - power(2.0, -26)));
SELECT NULL FROM topology.DropTopology('gfcp_cancel');

-- Nearest-vertex convex & concave turn cases under cancellation
SELECT NULL FROM topology.CreateTopology('gfcp_vertex', 0);
SELECT NULL FROM topology.TopoGeo_addPolygon('gfcp_vertex',
  'POLYGON((0 0, 100000000 100000001, 200000002 200000002, 200000002 200000012, 0 10, 0 0))');
SELECT 'v_out', topology.GetFaceContainingPoint('gfcp_vertex', 'POINT(100000000 100000000)');
SELECT 'v_ulp_in', topology.GetFaceContainingPoint('gfcp_vertex',
  ST_MakePoint(100000000, 100000001 + power(2.0, -26)));
SELECT 'v_ulp_out', topology.GetFaceContainingPoint('gfcp_vertex',
  ST_MakePoint(100000000, 100000001 - power(2.0, -26)));
SELECT 'v_bnd', topology.GetFaceContainingPoint('gfcp_vertex', 'POINT(100000000 100000001)');
SELECT NULL FROM topology.DropTopology('gfcp_vertex');

SELECT NULL FROM topology.CreateTopology('gfcp_concave', 0);
SELECT NULL FROM topology.TopoGeo_addPolygon('gfcp_concave',
  'POLYGON((0 0, 100000000 100000000, 200000000 200000002, 200000000 200000012, 0 10, 0 0))');
SELECT 'vc_in', topology.GetFaceContainingPoint('gfcp_concave', 'POINT(100000000 100000001)');
SELECT 'vc_ulp_out', topology.GetFaceContainingPoint('gfcp_concave',
  ST_MakePoint(100000000, 100000000 - power(2.0, -26)));
SELECT NULL FROM topology.DropTopology('gfcp_concave');

-- Edge reversal, translation, and scaling
SELECT NULL FROM topology.CreateTopology('gfcp_rev', 0);
SELECT NULL FROM topology.TopoGeo_addLineString('gfcp_rev',
  ST_Reverse('LINESTRING(0 0, 200000002 200000004, 200000002 200000014, 0 10, 0 0)'));
SELECT NULL FROM topology.Polygonize('gfcp_rev');
SELECT 'rev_in', topology.GetFaceContainingPoint('gfcp_rev', 'POINT(100000000 100000001)');
SELECT 'rev_out', topology.GetFaceContainingPoint('gfcp_rev', 'POINT(100000001 100000001)');
SELECT 'rev_bnd', topology.GetFaceContainingPoint('gfcp_rev', 'POINT(100000001 100000002)');
SELECT NULL FROM topology.DropTopology('gfcp_rev');

SELECT NULL FROM topology.CreateTopology('gfcp_trans', 0);
SELECT NULL FROM topology.TopoGeo_addPolygon('gfcp_trans',
  ST_Translate('POLYGON((0 0, 200000002 200000004, 200000002 200000014, 0 10, 0 0))', 1048576, 2097152));
SELECT 'tr_in', topology.GetFaceContainingPoint('gfcp_trans',
  ST_Translate('POINT(100000000 100000001)', 1048576, 2097152));
SELECT 'tr_out', topology.GetFaceContainingPoint('gfcp_trans',
  ST_Translate('POINT(100000001 100000001)', 1048576, 2097152));
SELECT NULL FROM topology.DropTopology('gfcp_trans');

SELECT NULL FROM topology.CreateTopology('gfcp_scale', 0);
SELECT NULL FROM topology.TopoGeo_addPolygon('gfcp_scale',
  ST_Scale('POLYGON((0 0, 200000002 200000004, 200000002 200000014, 0 10, 0 0))', 1024, 1024));
SELECT 'sc_in', topology.GetFaceContainingPoint('gfcp_scale',
  ST_Scale('POINT(100000000 100000001)', 1024, 1024));
SELECT 'sc_out', topology.GetFaceContainingPoint('gfcp_scale',
  ST_Scale('POINT(100000001 100000001)', 1024, 1024));
SELECT NULL FROM topology.DropTopology('gfcp_scale');

-- Cross-edge candidate resolution when lower-ID non-incident edge cancels to ST_Distance = 0
SELECT NULL FROM topology.CreateTopology('pr1313_boundary', 0);
SELECT NULL FROM topology.TopoGeo_addPolygon('pr1313_boundary',
  'POLYGON((0 0, 100000001 100000002, 100000000 100000001, 0 10, 0 0))');
SELECT 'pre_node', topology.GetFaceContainingPoint('pr1313_boundary', 'POINT(100000000 100000001)');
SELECT 'pre_seg', topology.GetFaceContainingPoint('pr1313_boundary', 'POINT(100000000.75 100000001.75)');
SELECT 'pre_in', topology.GetFaceContainingPoint('pr1313_boundary', 'POINT(50000002.5 50000005.5)');
SELECT 'pre_out', topology.GetFaceContainingPoint('pr1313_boundary', 'POINT(100000001 100000001)');
SELECT NULL FROM topology.ST_ModEdgeSplit('pr1313_boundary', 1, 'POINT(100000001 100000002)');
SELECT NULL FROM topology.ST_ModEdgeSplit('pr1313_boundary', 2, 'POINT(100000000 100000001)');
SELECT 'post_node', topology.GetFaceContainingPoint('pr1313_boundary', 'POINT(100000000 100000001)');
SELECT 'post_seg', topology.GetFaceContainingPoint('pr1313_boundary', 'POINT(100000000.75 100000001.75)');
SELECT 'post_in', topology.GetFaceContainingPoint('pr1313_boundary', 'POINT(50000002.5 50000005.5)');
SELECT 'post_out', topology.GetFaceContainingPoint('pr1313_boundary', 'POINT(100000001 100000001)');
SELECT 'post_above', topology.GetFaceContainingPoint('pr1313_boundary', 'POINT(100000000 100000002)');
SELECT 'post_mid_in', topology.GetFaceContainingPoint('pr1313_boundary', 'POINT(50000000 50000001)');
SELECT 'post_mid_out', topology.GetFaceContainingPoint('pr1313_boundary', 'POINT(50000000 50000000)');
-- Dangling edge inside face 1 tying at ST_Distance = 0 with lower-ID boundary edge 1
SELECT NULL FROM topology.ST_AddIsoNode('pr1313_boundary', 1, 'POINT(50000000 50000000.5)');
SELECT NULL FROM topology.ST_AddIsoNode('pr1313_boundary', 1, 'POINT(50000000 50000002)');
SELECT NULL FROM topology.ST_AddEdgeModFace('pr1313_boundary', 4, 5, 'LINESTRING(50000000 50000000.5, 50000000 50000002)');
SELECT 'dng_tie_node', topology.GetFaceContainingPoint('pr1313_boundary', 'POINT(50000000 50000000.5)');
SELECT 'dng_tie_mid', topology.GetFaceContainingPoint('pr1313_boundary', 'POINT(50000000 50000001.25)');
SELECT NULL FROM topology.DropTopology('pr1313_boundary');

-- Reversed edge directions + swapped edge-ID ordering (lower-ID non-incident edge tying at 0)
SELECT NULL FROM topology.CreateTopology('pr1313_rev', 0);
SELECT NULL FROM topology.ST_AddIsoNode('pr1313_rev', 0, 'POINT(0 0)');
SELECT NULL FROM topology.ST_AddIsoNode('pr1313_rev', 0, 'POINT(100000001 100000002)');
SELECT NULL FROM topology.ST_AddIsoNode('pr1313_rev', 0, 'POINT(100000000 100000001)');
SELECT NULL FROM topology.ST_AddEdgeModFace('pr1313_rev', 2, 1, 'LINESTRING(100000001 100000002, 0 0)');
SELECT NULL FROM topology.ST_AddEdgeModFace('pr1313_rev', 3, 2, 'LINESTRING(100000000 100000001, 100000001 100000002)');
SELECT NULL FROM topology.ST_AddEdgeModFace('pr1313_rev', 1, 3, 'LINESTRING(0 0, 0 10, 100000000 100000001)');
SELECT 'rev2_node', topology.GetFaceContainingPoint('pr1313_rev', 'POINT(100000000 100000001)');
SELECT 'rev2_seg', topology.GetFaceContainingPoint('pr1313_rev', 'POINT(100000000.75 100000001.75)');
SELECT 'rev2_out', topology.GetFaceContainingPoint('pr1313_rev', 'POINT(100000001 100000001)');
SELECT 'rev2_in', topology.GetFaceContainingPoint('pr1313_rev', 'POINT(50000002.5 50000005.5)');
SELECT NULL FROM topology.DropTopology('pr1313_rev');

-- Outside-extent query on 2,000+ disconnected edges must use bounded GiST KNN cursor
SELECT NULL FROM topology.CreateTopology('gfcp_far_bounded', 0);
SELECT 'far_bounded_edges', count(*) FROM (
  SELECT topology.TopoGeo_addLineString(
    'gfcp_far_bounded',
    format('LINESTRING(%s %s, %s %s)',
           (g % 50) * 1.0, (g / 50) * 1.0,
           (g % 50) * 1.0 + 0.25, (g / 50) * 1.0)
  )
  FROM generate_series(0, 2099) g
) s;
ANALYZE gfcp_far_bounded.edge_data;

BEGIN;
CREATE TEMP TABLE _gfcp_far_before AS
SELECT seq_tup_read, idx_tup_fetch
FROM pg_stat_xact_user_tables
WHERE schemaname = 'gfcp_far_bounded' AND relname = 'edge_data';
SELECT 'far_bounded_face',
       topology.GetFaceContainingPoint('gfcp_far_bounded', ST_Point(-1000000, -1000000));
SELECT 'far_bounded_stats',
       (a.seq_tup_read - b.seq_tup_read) = 0 AS no_seq_scan,
       (a.idx_tup_fetch - b.idx_tup_fetch) < 20 AS bounded_idx_fetch
FROM _gfcp_far_before b, pg_stat_xact_user_tables a
WHERE a.schemaname = 'gfcp_far_bounded' AND a.relname = 'edge_data';
DROP TABLE _gfcp_far_before;
COMMIT;
SELECT NULL FROM topology.DropTopology('gfcp_far_bounded');

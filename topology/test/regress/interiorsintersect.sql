set client_min_messages to WARNING;

-- Volatility and strictness metadata: topology lookups must be STABLE, never IMMUTABLE
SELECT 'metadata', p.provolatile, p.proisstrict
FROM pg_catalog.pg_proc p
WHERE p.oid = 'topology.interiorsintersect(topology.topogeometry, topology.topogeometry)'::pg_catalog.regprocedure;

CREATE SCHEMA ii_test;

SELECT topology.CreateTopology('ii_topo', 0) > 0 AS topo_created;
SELECT topology.CreateTopology('ii_other', 0) > 0 AS other_created;
SELECT topology.CreateTopology('ii_4326', 4326) > 0 AS srid_created;
SELECT topology.CreateTopology('ii_z', 0, 0, true) > 0 AS z_created;

CREATE TABLE ii_test.pts (name text PRIMARY KEY);
SELECT topology.AddTopoGeometryColumn('ii_topo', 'ii_test', 'pts', 'tg', 'POINT') > 0 AS pts_layer;

CREATE TABLE ii_test.lines (name text PRIMARY KEY);
SELECT topology.AddTopoGeometryColumn('ii_topo', 'ii_test', 'lines', 'tg', 'LINE') > 0 AS lines_layer;

CREATE TABLE ii_test.polys (name text PRIMARY KEY);
SELECT topology.AddTopoGeometryColumn('ii_topo', 'ii_test', 'polys', 'tg', 'POLYGON') > 0 AS polys_layer;

CREATE TABLE ii_test.colls (name text PRIMARY KEY);
SELECT topology.AddTopoGeometryColumn('ii_topo', 'ii_test', 'colls', 'tg', 'COLLECTION') > 0 AS colls_layer;

CREATE TABLE ii_test.hier_polys (name text PRIMARY KEY);
SELECT topology.AddTopoGeometryColumn('ii_topo', 'ii_test', 'hier_polys', 'tg', 'POLYGON', 3) > 0 AS hier_layer;

CREATE TABLE ii_test.other_polys (name text PRIMARY KEY);
SELECT topology.AddTopoGeometryColumn('ii_other', 'ii_test', 'other_polys', 'tg', 'POLYGON') > 0 AS other_layer;

CREATE TABLE ii_test.srid_polys (name text PRIMARY KEY);
SELECT topology.AddTopoGeometryColumn('ii_4326', 'ii_test', 'srid_polys', 'tg', 'POLYGON') > 0 AS srid_layer;

CREATE TABLE ii_test.z_polys (name text PRIMARY KEY);
SELECT topology.AddTopoGeometryColumn('ii_z', 'ii_test', 'z_polys', 'tg', 'POLYGON') > 0 AS z_layer;

-- Polygons:
-- p1: [0,10]x[0,10]
-- p2: [10,20]x[0,10] (shares vertical edge x=10 with p1)
-- p12: union of p1 and p2 (shared interior edge x=10)
-- p3: [20,30]x[10,20] (touches p2 only at vertex (20,10))
-- p_outer: [100,110]x[0,10] with hole [102,108]x[2,8]
-- p_hole: [102,108]x[2,8] inside p_outer's hole
INSERT INTO ii_test.polys (name, tg) VALUES
  ('p1', topology.toTopoGeom('POLYGON((0 0, 10 0, 10 10, 0 10, 0 0))', 'ii_topo', 3)),
  ('p2', topology.toTopoGeom('POLYGON((10 0, 20 0, 20 10, 10 10, 10 0))', 'ii_topo', 3)),
  ('p12', topology.toTopoGeom('POLYGON((0 0, 20 0, 20 10, 0 10, 0 0))', 'ii_topo', 3)),
  ('p3', topology.toTopoGeom('POLYGON((20 10, 30 10, 30 20, 20 20, 20 10))', 'ii_topo', 3)),
  ('p_outer', topology.toTopoGeom('POLYGON((100 0, 110 0, 110 10, 100 10, 100 0),(102 2, 108 2, 108 8, 102 8, 102 2))', 'ii_topo', 3)),
  ('p_hole', topology.toTopoGeom('POLYGON((102 2, 108 2, 108 8, 102 8, 102 2))', 'ii_topo', 3)),
  ('p_empty', topology.CreateTopoGeom('ii_topo', 3, 3));

-- Lines:
-- l_boundary: exterior edge of p1 (0 0 -> 10 0)
-- l_shared_edge: interior edge between p1 and p2 (10 0 -> 10 10)
-- l_cross_h: horizontal line (-5 25 -> 0 25 -> 5 25) through degree-2 node (0 25)
-- l_cross_v: vertical line (0 20 -> 0 25 -> 0 30) through degree-2 node (0 25)
-- l_t_stem: vertical line (0 25 -> 0 35) starting at (0 25)
-- l_in_p1: diagonal inside p1 (2 2 -> 8 8)
INSERT INTO ii_test.lines (name, tg) VALUES
  ('l_boundary', topology.toTopoGeom('LINESTRING(0 0, 10 0)', 'ii_topo', 2)),
  ('l_shared_edge', topology.toTopoGeom('LINESTRING(10 0, 10 10)', 'ii_topo', 2)),
  ('l_cross_h', topology.toTopoGeom('LINESTRING(-5 25, 5 25)', 'ii_topo', 2)),
  ('l_cross_v', topology.toTopoGeom('LINESTRING(0 20, 0 30)', 'ii_topo', 2)),
  ('l_t_stem', topology.toTopoGeom('LINESTRING(0 25, 0 35)', 'ii_topo', 2)),
  ('l_in_p1', topology.toTopoGeom('LINESTRING(2 2, 8 8)', 'ii_topo', 2)),
  ('l_empty', topology.CreateTopoGeom('ii_topo', 2, 2));

-- Points:
-- pt_corner: (0 0) vertex of p1 and endpoint of l_boundary
-- pt_on_edge: (5 0) on boundary edge of p1, interior of l_boundary
-- pt_in_p1: (5 5) inside p1 and on l_in_p1 interior
-- pt_cross: (0 25) at crossing node of l_cross_h / l_cross_v and endpoint of l_t_stem
INSERT INTO ii_test.pts (name, tg) VALUES
  ('pt_corner', topology.toTopoGeom('POINT(0 0)', 'ii_topo', 1)),
  ('pt_on_edge', topology.toTopoGeom('POINT(5 0)', 'ii_topo', 1)),
  ('pt_in_p1', topology.toTopoGeom('POINT(5 5)', 'ii_topo', 1)),
  ('pt_cross', topology.toTopoGeom('POINT(0 25)', 'ii_topo', 1)),
  ('pt_empty', topology.CreateTopoGeom('ii_topo', 1, 1));

-- Hierarchical polygons
INSERT INTO ii_test.hier_polys (name, tg) VALUES
  ('h_p1', topology.CreateTopoGeom('ii_topo', 3, 5,
    (SELECT topology.TopoElementArray_Agg(topology.TopoElement(tg)) FROM ii_test.polys WHERE name = 'p1'))),
  ('h_p2', topology.CreateTopoGeom('ii_topo', 3, 5,
    (SELECT topology.TopoElementArray_Agg(topology.TopoElement(tg)) FROM ii_test.polys WHERE name = 'p2')));

-- Mixed GeometryCollections
INSERT INTO ii_test.colls (name, tg) VALUES
  ('c_mix_p1', topology.toTopoGeom('GEOMETRYCOLLECTION(POINT(5 5), LINESTRING(20 0, 25 0), POLYGON((0 0, 10 0, 10 10, 0 10, 0 0)))', 'ii_topo', 4)),
  ('c_touch_p1', topology.toTopoGeom('GEOMETRYCOLLECTION(POINT(0 0), LINESTRING(10 0, 10 10))', 'ii_topo', 4)),
  ('c_empty', topology.CreateTopoGeom('ii_topo', 4, 4));

-- Other topology, SRID 4326, 3D Z
INSERT INTO ii_test.other_polys (name, tg) VALUES
  ('op1', topology.toTopoGeom('POLYGON((0 0, 10 0, 10 10, 0 10, 0 0))', 'ii_other', 1));

INSERT INTO ii_test.srid_polys (name, tg) VALUES
  ('sp1', topology.toTopoGeom('SRID=4326;POLYGON((0 0, 2 0, 2 2, 0 2, 0 0))', 'ii_4326', 1)),
  ('sp2', topology.toTopoGeom('SRID=4326;POLYGON((2 0, 4 0, 4 2, 2 2, 2 0))', 'ii_4326', 1)),
  ('sp12', topology.toTopoGeom('SRID=4326;POLYGON((1 0, 3 0, 3 2, 1 2, 1 0))', 'ii_4326', 1));

INSERT INTO ii_test.z_polys (name, tg) VALUES
  ('zp1', topology.toTopoGeom('POLYGON Z((0 0 1, 2 0 1, 2 2 1, 0 2 1, 0 0 1))', 'ii_z', 1)),
  ('zp2', topology.toTopoGeom('POLYGON Z((2 0 5, 4 0 5, 4 2 5, 2 2 5, 2 0 5))', 'ii_z', 1)),
  ('zp12', topology.toTopoGeom('POLYGON Z((1 0 9, 3 0 9, 3 2 9, 1 2 9, 1 0 9))', 'ii_z', 1));

-- NULL handling (STRICT)
SELECT 'null_left', topology.InteriorsIntersect(NULL::topology.TopoGeometry, tg) IS NULL FROM ii_test.polys WHERE name = 'p1';
SELECT 'null_right', topology.InteriorsIntersect(tg, NULL::topology.TopoGeometry) IS NULL FROM ii_test.polys WHERE name = 'p1';
SELECT 'null_both', topology.InteriorsIntersect(NULL::topology.TopoGeometry, NULL::topology.TopoGeometry) IS NULL;

-- Different topologies error
SELECT topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.polys a, ii_test.other_polys b
WHERE a.name = 'p1' AND b.name = 'op1';

SELECT topology.InteriorsIntersect(a.tg, ROW(NULL, 1, 1, 3)::topology.TopoGeometry)
FROM ii_test.polys a
WHERE a.name = 'p1';

-- Empty TopoGeometries
SELECT 'empty_poly_poly', topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.polys a, ii_test.polys b
WHERE a.name = 'p1' AND b.name = 'p_empty';

SELECT 'empty_poly_empty', topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.polys a, ii_test.polys b
WHERE a.name = 'p_empty' AND b.name = 'p_empty';

SELECT 'empty_line', topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.lines a, ii_test.lines b
WHERE a.name = 'l_in_p1' AND b.name = 'l_empty';

SELECT 'empty_pt', topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.pts a, ii_test.pts b
WHERE a.name = 'pt_in_p1' AND b.name = 'pt_empty';

SELECT 'empty_coll', topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.colls a, ii_test.colls b
WHERE a.name = 'c_mix_p1' AND b.name = 'c_empty';

-- Point/Point
SELECT 'pt_pt_same', topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.pts a, ii_test.pts b
WHERE a.name = 'pt_corner' AND b.name = 'pt_corner';

SELECT 'pt_pt_diff', topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.pts a, ii_test.pts b
WHERE a.name = 'pt_corner' AND b.name = 'pt_on_edge';

-- Point/Line
SELECT 'pt_line_endpoint', topology.Intersects(a.tg, b.tg), topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.pts a, ii_test.lines b
WHERE a.name = 'pt_corner' AND b.name = 'l_boundary';

SELECT 'pt_line_interior', topology.Intersects(a.tg, b.tg), topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.pts a, ii_test.lines b
WHERE a.name = 'pt_on_edge' AND b.name = 'l_boundary';

SELECT 'pt_line_deg2_node', topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.pts a, ii_test.lines b
WHERE a.name = 'pt_cross' AND b.name = 'l_cross_h';

-- Point/Polygon
SELECT 'pt_poly_corner', topology.Intersects(a.tg, b.tg), topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.pts a, ii_test.polys b
WHERE a.name = 'pt_corner' AND b.name = 'p1';

SELECT 'pt_poly_edge', topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.pts a, ii_test.polys b
WHERE a.name = 'pt_on_edge' AND b.name = 'p1';

SELECT 'pt_poly_inside', topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.pts a, ii_test.polys b
WHERE a.name = 'pt_in_p1' AND b.name = 'p1';

-- Line/Line
SELECT 'line_line_crossing_node', topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.lines a, ii_test.lines b
WHERE a.name = 'l_cross_h' AND b.name = 'l_cross_v';

SELECT 'line_line_t_junction', topology.Intersects(a.tg, b.tg), topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.lines a, ii_test.lines b
WHERE a.name = 'l_cross_h' AND b.name = 'l_t_stem';

SELECT 'line_line_same_edge', topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.lines a, ii_test.lines b
WHERE a.name = 'l_shared_edge' AND b.name = 'l_shared_edge';

-- Line/Polygon
SELECT 'line_poly_boundary', topology.Intersects(a.tg, b.tg), topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.lines a, ii_test.polys b
WHERE a.name = 'l_boundary' AND b.name = 'p1';

SELECT 'line_poly_shared_edge_single', topology.Intersects(a.tg, b.tg), topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.lines a, ii_test.polys b
WHERE a.name = 'l_shared_edge' AND b.name = 'p1';

SELECT 'line_poly_shared_edge_merged', topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.lines a, ii_test.polys b
WHERE a.name = 'l_shared_edge' AND b.name = 'p12';

SELECT 'line_poly_interior', topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.lines a, ii_test.polys b
WHERE a.name = 'l_in_p1' AND b.name = 'p1';

-- Polygon/Polygon
SELECT 'poly_poly_edge_touch', topology.Intersects(a.tg, b.tg), topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.polys a, ii_test.polys b
WHERE a.name = 'p1' AND b.name = 'p2';

SELECT 'poly_poly_vertex_touch', topology.Intersects(a.tg, b.tg), topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.polys a, ii_test.polys b
WHERE a.name = 'p2' AND b.name = 'p3';

SELECT 'poly_poly_hole_touch', topology.Intersects(a.tg, b.tg), topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.polys a, ii_test.polys b
WHERE a.name = 'p_outer' AND b.name = 'p_hole';

SELECT 'poly_poly_overlap', topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.polys a, ii_test.polys b
WHERE a.name = 'p1' AND b.name = 'p12';

-- Hierarchical
SELECT 'hier_same', topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.hier_polys a, ii_test.polys b
WHERE a.name = 'h_p1' AND b.name = 'p1';

SELECT 'hier_touch', topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.hier_polys a, ii_test.hier_polys b
WHERE a.name = 'h_p1' AND b.name = 'h_p2';

-- GeometryCollection
SELECT 'coll_overlap', topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.colls a, ii_test.polys b
WHERE a.name = 'c_mix_p1' AND b.name = 'p1';

SELECT 'coll_touch', topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.colls a, ii_test.polys b
WHERE a.name = 'c_touch_p1' AND b.name = 'p1';

-- SRID 4326 and 3D Z
SELECT 'srid_4326_touch', topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.srid_polys a, ii_test.srid_polys b
WHERE a.name = 'sp1' AND b.name = 'sp2';

SELECT 'srid_4326_overlap', topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.srid_polys a, ii_test.srid_polys b
WHERE a.name = 'sp1' AND b.name = 'sp12';

SELECT 'z_touch', topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.z_polys a, ii_test.z_polys b
WHERE a.name = 'zp1' AND b.name = 'zp2';

SELECT 'z_overlap', topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.z_polys a, ii_test.z_polys b
WHERE a.name = 'zp1' AND b.name = 'zp12';

-- Multi-point, multi-edge, closed-loop, and 2-edge loop cases
INSERT INTO ii_test.pts (name, tg) VALUES
  ('mpt_shared', topology.toTopoGeom('MULTIPOINT((0 0), (50 50))', 'ii_topo', 1)),
  ('mpt_disjoint', topology.toTopoGeom('MULTIPOINT((51 51), (52 52))', 'ii_topo', 1));

INSERT INTO ii_test.lines (name, tg) VALUES
  ('l_loop1', topology.toTopoGeom('LINESTRING(200 0, 205 0, 205 5, 200 5, 200 0)', 'ii_topo', 2)),
  ('l_loop2', topology.toTopoGeom('LINESTRING(200 0, 195 0, 195 -5, 200 -5, 200 0)', 'ii_topo', 2)),
  ('l_loop_stem', topology.toTopoGeom('LINESTRING(200 0, 200 -10)', 'ii_topo', 2)),
  ('l_two_arc_a', topology.toTopoGeom('LINESTRING(220 0, 225 5, 230 0)', 'ii_topo', 2)),
  ('l_two_arc_b', topology.toTopoGeom('LINESTRING(220 0, 225 -5, 230 0)', 'ii_topo', 2)),
  ('l_endpoint_touch', topology.toTopoGeom('LINESTRING(10 10, 15 15)', 'ii_topo', 2)),
  ('l_disjoint', topology.toTopoGeom('LINESTRING(300 0, 310 0)', 'ii_topo', 2)),
  ('l_multi_shared', topology.toTopoGeom('MULTILINESTRING((10 0, 10 10), (300 0, 310 0))', 'ii_topo', 2));

INSERT INTO ii_test.polys (name, tg) VALUES
  ('p_disjoint', topology.toTopoGeom('POLYGON((400 0, 410 0, 410 10, 400 10, 400 0))', 'ii_topo', 3));

-- Explicit closed-loop / endpoint / multipoint checks against ST_Relate(..., 'T********')
SELECT 'mpt_shared_vs_relate',
  topology.InteriorsIntersect(a.tg, b.tg) = ST_Relate(a.tg::geometry, b.tg::geometry, 'T********'),
  topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.pts a, ii_test.pts b
WHERE a.name = 'mpt_shared' AND b.name = 'pt_corner';

SELECT 'mpt_disjoint_vs_relate',
  topology.InteriorsIntersect(a.tg, b.tg) = ST_Relate(a.tg::geometry, b.tg::geometry, 'T********'),
  topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.pts a, ii_test.pts b
WHERE a.name = 'mpt_shared' AND b.name = 'mpt_disjoint';

SELECT 'loop_loop_touch',
  topology.InteriorsIntersect(a.tg, b.tg) = ST_Relate(a.tg::geometry, b.tg::geometry, 'T********'),
  topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.lines a, ii_test.lines b
WHERE a.name = 'l_loop1' AND b.name = 'l_loop2';

SELECT 'loop_stem_touch',
  topology.InteriorsIntersect(a.tg, b.tg) = ST_Relate(a.tg::geometry, b.tg::geometry, 'T********'),
  topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.lines a, ii_test.lines b
WHERE a.name = 'l_loop1' AND b.name = 'l_loop_stem';

SELECT 'two_arc_shared_nodes',
  topology.InteriorsIntersect(a.tg, b.tg) = ST_Relate(a.tg::geometry, b.tg::geometry, 'T********'),
  topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.lines a, ii_test.lines b
WHERE a.name = 'l_two_arc_a' AND b.name = 'l_two_arc_b';

SELECT 'endpoint_only_touch',
  topology.InteriorsIntersect(a.tg, b.tg) = ST_Relate(a.tg::geometry, b.tg::geometry, 'T********'),
  topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.lines a, ii_test.lines b
WHERE a.name = 'l_shared_edge' AND b.name = 'l_endpoint_touch';

SELECT 'multi_edge_shared_vs_disjoint',
  topology.InteriorsIntersect(a.tg, b.tg) = ST_Relate(a.tg::geometry, b.tg::geometry, 'T********'),
  topology.InteriorsIntersect(a.tg, b.tg),
  topology.InteriorsIntersect(a.tg, c.tg) = ST_Relate(a.tg::geometry, c.tg::geometry, 'T********'),
  topology.InteriorsIntersect(a.tg, c.tg)
FROM ii_test.lines a, ii_test.lines b, ii_test.lines c
WHERE a.name = 'l_multi_shared' AND b.name = 'l_shared_edge' AND c.name = 'l_cross_h';

-- Exhaustive pairwise equivalence against ST_Relate(..., 'T********') within ii_topo
CREATE FUNCTION ii_test.relate_interiors_intersect(g1 geometry, g2 geometry)
RETURNS boolean AS $$
BEGIN
	RETURN ST_Relate(g1, g2, 'T********');
EXCEPTION
	WHEN OTHERS THEN
		-- GEOS < 3.15 RelateOp does not support heterogeneous GeometryCollection inputs.
		IF SQLERRM NOT LIKE '%Operation not supported by GeometryCollection%' THEN
			RAISE;
		END IF;
		RETURN COALESCE((
			SELECT bool_or(ST_Relate(d1.geom, d2.geom, 'T********'))
			FROM ST_Dump(g1) AS d1, ST_Dump(g2) AS d2
		), false);
END;
$$ LANGUAGE plpgsql;

WITH all_tg AS (
  SELECT 'pt:' || name AS label, tg FROM ii_test.pts
  UNION ALL
  SELECT 'line:' || name, tg FROM ii_test.lines
  UNION ALL
  SELECT 'poly:' || name, tg FROM ii_test.polys
  UNION ALL
  SELECT 'hier:' || name, tg FROM ii_test.hier_polys
  UNION ALL
  SELECT 'coll:' || name, tg FROM ii_test.colls
)
SELECT 'all_pairs_match_relate',
  count(*),
  bool_and(
    topology.InteriorsIntersect(a.tg, b.tg) =
    ii_test.relate_interiors_intersect(a.tg::geometry, b.tg::geometry)
  )
FROM all_tg a
CROSS JOIN all_tg b;

-- Large 64-bit IDs (usesLargeIDs => true)
SELECT topology.CreateTopology('ii_large', 0, 0, false, 0, true) > 0 AS large_created;
INSERT INTO ii_large.face(face_id, mbr) VALUES
  (5000000001, 'POLYGON((0 0,10 0,10 10,0 10,0 0))'),
  (5000000002, 'POLYGON((10 0,20 0,20 10,10 10,10 0))');
INSERT INTO ii_large.node(node_id, geom) VALUES
  (5000000001, 'POINT(0 0)'),
  (5000000002, 'POINT(10 0)'),
  (5000000003, 'POINT(20 0)');
INSERT INTO ii_large.edge_data(
  edge_id, start_node, end_node, abs_next_left_edge, abs_next_right_edge,
  next_left_edge, next_right_edge, left_face, right_face, geom)
VALUES
  (5000000001, 5000000001, 5000000002, 5000000002, 5000000002, 5000000002, -5000000002, 0, 5000000001, 'LINESTRING(0 0,0 10,10 10,10 0)'),
  (5000000002, 5000000002, 5000000001, 5000000001, 5000000001, 5000000001, -5000000001, 0, 5000000001, 'LINESTRING(10 0,0 0)');

CREATE TABLE ii_test.large_polys (name text PRIMARY KEY);
SELECT topology.AddTopoGeometryColumn('ii_large', 'ii_test', 'large_polys', 'tg', 'POLYGON') > 0 AS large_layer;
INSERT INTO ii_test.large_polys(name, tg) VALUES
  ('lp1', topology.CreateTopoGeom('ii_large', 3, 1, '{{5000000001,3}}')),
  ('lp2', topology.CreateTopoGeom('ii_large', 3, 1, '{{5000000002,3}}'));
SELECT 'large_ids',
  topology.InteriorsIntersect(a.tg, a.tg),
  topology.InteriorsIntersect(a.tg, b.tg)
FROM ii_test.large_polys a, ii_test.large_polys b
WHERE a.name = 'lp1' AND b.name = 'lp2';

-- search_path = '' and pg_temp shadow safety (both fast path and fallback)
CREATE FUNCTION pg_temp.st_relate(geometry, geometry, text) RETURNS boolean
AS $$ BEGIN RAISE EXCEPTION 'shadowed pg_temp.st_relate called'; END $$ LANGUAGE plpgsql;

BEGIN;
SET LOCAL search_path = '';
SELECT 'empty_search_path',
  topology.InteriorsIntersect(a.tg, b.tg) AS same_ok,
  topology.InteriorsIntersect(a.tg, c.tg) AS touch_ok,
  topology.InteriorsIntersect(lh.tg, lv.tg) AS fallback_cross_ok,
  topology.InteriorsIntersect(lh.tg, ls.tg) AS fallback_t_ok,
  pg_catalog.current_schemas(false) = '{}'::name[] AS sp_restored
FROM ii_test.polys a, ii_test.polys b, ii_test.polys c,
     ii_test.lines lh, ii_test.lines lv, ii_test.lines ls
WHERE a.name = 'p1' AND b.name = 'p12' AND c.name = 'p2'
  AND lh.name = 'l_cross_h' AND lv.name = 'l_cross_v' AND ls.name = 'l_t_stem';

SELECT pg_catalog.set_config('search_path', '', true) = '' AS sp_cleared;
SELECT 'empty_string_search_path',
  topology.InteriorsIntersect(a.tg, b.tg) AS same_ok,
  pg_catalog.current_setting('search_path') = '' AS sp_restored
FROM ii_test.polys a, ii_test.polys b
WHERE a.name = 'p1' AND b.name = 'p12';

DO $$
DECLARE
  sp_before text := pg_catalog.current_setting('search_path');
BEGIN
  BEGIN
    PERFORM topology.InteriorsIntersect(
      ROW(999999, 1, 1, 3)::topology.TopoGeometry,
      ROW(999999, 1, 2, 3)::topology.TopoGeometry
    );
  EXCEPTION WHEN OTHERS THEN
    IF pg_catalog.current_setting('search_path') IS DISTINCT FROM sp_before THEN
      RAISE EXCEPTION 'search_path leaked after error';
    END IF;
  END;
END
$$;
SELECT 'sp_after_error', pg_catalog.current_setting('search_path') = '' AS sp_ok;
ROLLBACK;

DROP FUNCTION pg_temp.st_relate(geometry, geometry, text);

-- PREPARE (typed and untyped)
SELECT tg::text AS tg_p1 FROM ii_test.polys WHERE name = 'p1' \gset
SELECT tg::text AS tg_p2 FROM ii_test.polys WHERE name = 'p2' \gset
SELECT tg::text AS tg_p12 FROM ii_test.polys WHERE name = 'p12' \gset

PREPARE ii_typed(topology.TopoGeometry, topology.TopoGeometry) AS
  SELECT topology.InteriorsIntersect($1, $2);
EXECUTE ii_typed(:'tg_p1'::topology.TopoGeometry, :'tg_p12'::topology.TopoGeometry);
EXECUTE ii_typed(:'tg_p1'::topology.TopoGeometry, :'tg_p2'::topology.TopoGeometry);
DEALLOCATE ii_typed;

PREPARE ii_untyped AS
  SELECT topology.InteriorsIntersect($1, $2);
EXECUTE ii_untyped(:'tg_p1'::topology.TopoGeometry, :'tg_p12'::topology.TopoGeometry);
DEALLOCATE ii_untyped;

-- #5: Hierarchical InteriorsIntersect must stay consistent when child user-table rows are deleted or absent
SELECT 'hier_before_del',
  topology.InteriorsIntersect(h1.tg, p1.tg),
  topology.InteriorsIntersect(h1.tg, p2.tg),
  topology.InteriorsIntersect(h1.tg, p12.tg)
FROM ii_test.hier_polys h1, ii_test.polys p1, ii_test.polys p2, ii_test.polys p12
WHERE h1.name = 'h_p1' AND p1.name = 'p1' AND p2.name = 'p2' AND p12.name = 'p12';

WITH uninserted_poly AS (
  SELECT topology.CreateTopoGeom('ii_topo', 3, 3,
    (SELECT topology.GetTopoGeomElementArray(tg) FROM ii_test.polys WHERE name = 'p1')) AS tg
)
INSERT INTO ii_test.hier_polys(name, tg)
SELECT 'h_uninserted',
  topology.CreateTopoGeom('ii_topo', 3, 5, ARRAY[ARRAY[id(tg), layer_id(tg)]])
FROM uninserted_poly;

DELETE FROM ii_test.polys WHERE name IN ('p1', 'p2');

SELECT 'hier_after_del',
  topology.InteriorsIntersect(h1.tg, h1.tg),
  topology.InteriorsIntersect(h1.tg, h2.tg),
  topology.InteriorsIntersect(h1.tg, p12.tg),
  topology.InteriorsIntersect(hu.tg, p12.tg),
  topology.InteriorsIntersect(hu.tg, h2.tg)
FROM ii_test.hier_polys h1, ii_test.hier_polys h2, ii_test.hier_polys hu, ii_test.polys p12
WHERE h1.name = 'h_p1' AND h2.name = 'h_p2' AND hu.name = 'h_uninserted' AND p12.name = 'p12';

SELECT topology.DropTopology('ii_large');
SELECT topology.DropTopology('ii_topo');
SELECT topology.DropTopology('ii_other');
SELECT topology.DropTopology('ii_4326');
SELECT topology.DropTopology('ii_z');
DROP SCHEMA ii_test CASCADE;

-- Empty and NULL handling
SELECT 'empty1', CG_3DContains('POINT Z EMPTY', 'POINT Z EMPTY'), CG_3DWithin('POINT Z EMPTY', 'POINT Z EMPTY');
SELECT 'empty2', CG_3DContains('POLYGON Z ((0 0 0,1 0 0,1 1 0,0 1 0,0 0 0))', 'POINT Z EMPTY'),
                 CG_3DWithin('POINT Z EMPTY', 'POLYGON Z ((0 0 0,1 0 0,1 1 0,0 1 0,0 0 0))');
SELECT 'null1', CG_3DContains(NULL::geometry, 'POINT Z (0 0 0)') IS NULL,
                CG_3DWithin('POINT Z (0 0 0)', NULL::geometry) IS NULL;

-- SRID mismatch error
SELECT CG_3DContains('SRID=4326;POINT Z (0 0 0)', 'SRID=3857;POINT Z (0 0 0)');
SELECT CG_3DWithin('SRID=4326;POINT Z (0 0 0)', 'SRID=3857;POINT Z (0 0 0)');

-- NaN and Inf coordinate errors
SELECT CG_3DContains('LINESTRING Z (0 0 0, 1 1 NaN)', 'POINT Z (0 0 0)');
SELECT CG_3DContains('LINESTRING Z (0 0 0, 1 1 1)', ST_MakePoint(0, 0, 'Infinity'::float8));

-- Point & MultiPoint
SELECT 'pt_pt', CG_3DContains('POINT Z (1 2 3)', 'POINT Z (1 2 3)'),
                CG_3DContains('POINT Z (1 2 3)', 'POINT Z (1 2 4)'),
                CG_3DWithin('POINT Z (1 2 3)', 'POINT Z (1 2 3)');
SELECT 'mpt_pt', CG_3DContains('MULTIPOINT Z ((0 0 0),(1 1 1))', 'POINT Z (1 1 1)'),
                 CG_3DContains('POINT Z (1 1 1)', 'MULTIPOINT Z ((0 0 0),(1 1 1))');

-- LineString & MultiLineString 3D containment and boundary rules (including degree-3 vertex)
SELECT 'line_pt',
       CG_3DContains('LINESTRING Z (0 0 0, 2 2 2)', 'POINT Z (1 1 1)'),
       CG_3DContains('LINESTRING Z (0 0 0, 2 2 2)', 'POINT Z (0 0 0)'),
       CG_3DContains('LINESTRING Z (0 0 0, 2 2 2)', 'MULTIPOINT Z ((0 0 0),(1 1 1))'),
       CG_3DContains('LINESTRING Z (0 0 0, 2 2 2)', 'MULTIPOINT Z ((0 0 0),(2 2 2))'),
       CG_3DContains('LINESTRING Z (0 0 0, 2 0 0, 2 2 2, 0 0 0)', 'POINT Z (0 0 0)');
SELECT 'line_line',
       CG_3DContains('LINESTRING Z (0 0 0, 3 3 3)', 'LINESTRING Z (1 1 1, 2 2 2)'),
       CG_3DContains('LINESTRING Z (0 0 0, 3 3 3)', 'LINESTRING Z (1 1 1, 4 4 4)'),
       CG_3DContains('MULTILINESTRING Z ((0 0 0,1 1 1),(1 1 1,2 2 2))', 'LINESTRING Z (0.5 0.5 0.5, 1.5 1.5 1.5)'),
       CG_3DWithin('LINESTRING Z (0.5 0.5 0.5, 1.5 1.5 1.5)', 'MULTILINESTRING Z ((0 0 0,1 1 1),(1 1 1,2 2 2))'),
       CG_3DContains('MULTILINESTRING Z ((0 0 0,1 0 0),(1 0 0,2 0 0),(1 0 0,1 1 0))', 'POINT Z (1 0 0)');

-- Polygon & Triangle in 3D tilted plane, with holes and boundary edges
WITH p AS (
  SELECT 'POLYGON Z ((0 0 0, 10 0 0, 10 10 10, 0 10 10, 0 0 0), (2 2 2, 4 2 2, 4 4 4, 2 4 4, 2 2 2))'::geometry AS g
)
SELECT 'tilted_poly',
       CG_3DContains(g, 'POINT Z (5 5 5)') AS int_pt,
       CG_3DContains(g, 'POINT Z (3 3 3)') AS hole_pt,
       CG_3DContains(g, 'POINT Z (5 5 5.1)') AS off_plane_pt,
       CG_3DContains(g, 'POINT Z (5 0 0)') AS bnd_pt,
       CG_3DContains(g, 'LINESTRING Z (1 10 10, 9 10 10, 9 8 8)') AS bnd_and_int_line,
       CG_3DContains(g, 'LINESTRING Z (1 10 10, 10 10 10, 10 8 8)') AS pure_bnd_line,
       CG_3DContains(g, 'LINESTRING Z (1 3 3, 5 3 3)') AS crosses_hole,
       CG_3DContains(g, 'POLYGON Z ((1 1 1, 5 1 1, 5 5 5, 1 5 5, 1 1 1))') AS wraps_hole,
       CG_3DContains(g, 'POLYGON Z ((1 1 1, 5 1 1, 5 5 5, 1 5 5, 1 1 1),(2 2 2, 4 2 2, 4 4 4, 2 4 4, 2 2 2))') AS matching_hole,
       CG_3DContains(g, g) AS self
FROM p;

-- 2D geometries & z=0 consistency
SELECT '2d_z0',
       CG_3DContains('POLYGON((0 0,10 0,10 10,0 10,0 0))', 'POINT(5 5)'),
       CG_3DContains('POLYGON Z ((0 0 0,10 0 0,10 10 0,0 10 0,0 0 0))', 'POINT(5 5)'),
       CG_3DContains('POLYGON Z ((0 0 5,10 0 5,10 10 5,0 10 5,0 0 5))', 'POINT(5 5)'),
       CG_3DContains('BOX3D(0 0 -1, 10 10 1)'::box3d::geometry, 'POINT(5 5)'),
       CG_3DContains('BOX3D(0 0 1, 10 10 2)'::box3d::geometry, 'POINT(5 5)');

-- TIN & PolyhedralSurface (hollow surface vs solid volume)
WITH shapes AS (
  SELECT
    'BOX3D(0 0 0, 2 2 2)'::box3d::geometry AS outer_solid,
    'BOX3D(0.5 0.5 0.5, 1.5 1.5 1.5)'::box3d::geometry AS inner_solid,
    'BOX3D(0 0 0, 2 2 2)'::box3d::geometry::text::geometry AS outer_hollow,
    'BOX3D(0.5 0.5 0.5, 1.5 1.5 1.5)'::box3d::geometry::text::geometry AS inner_hollow,
    'TIN Z (((0 0 0,2 0 0,0 2 0,0 0 0)),((2 0 0,2 2 0,0 2 0,2 0 0)))'::geometry AS tin_sq
)
SELECT 'solid_vs_hollow',
       CG_3DContains(outer_solid, 'POINT Z (1 1 1)') AS solid_pt_in,
       CG_3DContains(outer_solid, 'POINT Z (0 1 1)') AS solid_pt_face,
       CG_3DContains(outer_solid, inner_solid) AS solid_contains_inner,
       CG_3DWithin(inner_solid, outer_solid) AS inner_within_solid,
       CG_3DContains(outer_solid, outer_solid) AS solid_self,
       CG_3DContains(outer_hollow, 'POINT Z (1 1 1)') AS hollow_pt_in,
       CG_3DContains(outer_hollow, 'POINT Z (0 0 0)') AS hollow_corner,
       CG_3DContains(outer_hollow, inner_solid) AS hollow_contains_solid,
       CG_3DContains(outer_solid, outer_hollow) AS solid_contains_outer_hollow,
       CG_3DContains(outer_solid, inner_hollow) AS solid_contains_inner_hollow,
       CG_3DContains(tin_sq, 'POINT Z (1 1 0)') AS tin_shared_edge_pt,
       CG_3DContains(tin_sq, 'LINESTRING Z (0.5 0.5 0, 1.5 1.5 0)') AS tin_cross_edge_line
FROM shapes;

-- ST_Collect of boxes produces hollow surfaces (SOLID flag is top-level in GSERIALIZED)
SELECT 'collected_boxes',
       CG_3DContains(
         ST_Collect('BOX3D(0 0 0, 1 1 1)'::box3d::geometry, 'BOX3D(1 0 0, 2 1 1)'::box3d::geometry),
         'POINT Z (1 0.5 0.5)'
       ),
       CG_3DContains(
         ST_Collect('BOX3D(0 0 0, 1 1 1)'::box3d::geometry, 'BOX3D(1 0 0, 2 1 1)'::box3d::geometry),
         'LINESTRING Z (0.5 0.5 0.5, 1.5 0.5 0.5)'
       );

-- Mixed GeometryCollection boundary precedence & mod-2 cancellation
SELECT 'gc_prec',
       CG_3DContains('GEOMETRYCOLLECTION Z (POLYGON((0 0 0,4 0 0,4 4 0,0 4 0,0 0 0)), POINT(0 0 0))', 'POINT Z (0 0 0)'),
       CG_3DContains('GEOMETRYCOLLECTION Z (POLYGON((0 0 0,4 0 0,4 4 0,0 4 0,0 0 0)), POINT(6 6 6))', 'POINT Z (6 6 6)'),
       CG_3DContains('GEOMETRYCOLLECTION Z (LINESTRING(0 0 0,1 0 0), LINESTRING(1 0 0,2 0 0))', 'POINT Z (1 0 0)'),
       CG_3DContains('GEOMETRYCOLLECTION Z (POLYGON((0 0 0,2 0 0,2 2 0,0 2 0,0 0 0)), POLYGON((2 0 0,4 0 0,4 2 0,2 2 0,2 0 0)))', 'POINT Z (2 1 0)');

-- MultiPolygon with EMPTY child (empty-last, empty-first, and valid corner-touching)
SELECT 'mpoly_empty',
       CG_3DContains('MULTIPOLYGON(((9 9, 9 1, 1 1, 2 4, 7 7, 9 9)), EMPTY)', 'POINT(5 5)'),
       CG_3DContains('MULTIPOLYGON(((9 9, 9 1, 1 1, 2 4, 7 7, 9 9)), EMPTY)', 'POINT(9 5)'),
       CG_3DContains('MULTIPOLYGON(((9 9, 9 1, 1 1, 2 4, 7 7, 9 9)), EMPTY)', 'POINT(2 7)'),
       CG_3DContains('MULTIPOLYGON(EMPTY, ((9 9, 9 1, 1 1, 2 4, 7 7, 9 9)))', 'POINT(5 5)'),
       CG_3DContains('MULTIPOLYGON(EMPTY, ((0 0,2 0,2 2,0 2,0 0)), ((2 2,4 2,4 4,2 4,2 2)))', 'POINT(1 1)'),
       CG_3DContains('MULTIPOLYGON(EMPTY, ((0 0,2 0,2 2,0 2,0 0)), ((2 2,4 2,4 4,2 4,2 2)))', 'POINT(2 2)');

-- Large translation invariance (2^52)
SELECT 'large_offset',
       CG_3DContains(
         ST_Translate('POLYGON Z ((0 0 0,4 0 0,4 4 4,0 4 4,0 0 0))', 4503599627370496, -4503599627370496, 4503599627370496),
         ST_Translate('POINT Z (2 2 2)', 4503599627370496, -4503599627370496, 4503599627370496)
       ),
       CG_3DContains(
         ST_Translate('POLYGON Z ((0 0 0,4 0 0,4 4 4,0 4 4,0 0 0))', 4503599627370496, -4503599627370496, 4503599627370496),
         ST_Translate('POINT Z (2 2 3)', 4503599627370496, -4503599627370496, 4503599627370496)
       );

-- Curved geometries (linearized)
SELECT 'curved',
       CG_3DContains('CURVEPOLYGON Z (CIRCULARSTRING(0 0 5,1 1 5,2 0 5,1 -1 5,0 0 5))', 'POINT Z (1 0 5)'),
       CG_3DContains('CURVEPOLYGON Z (CIRCULARSTRING(0 0 5,1 1 5,2 0 5,1 -1 5,0 0 5))', 'POINT Z (1 0 0)'),
       CG_3DContains('COMPOUNDCURVE Z ((0 0 0, 2 0 0), CIRCULARSTRING(2 0 0, 3 1 0, 2 2 0))', 'POINT Z (1 0 0)');

-- Concave 3D polygon and Triangle
SELECT 'concave_tri',
       CG_3DContains('POLYGON Z ((0 0 0, 4 0 0, 4 2 2, 2 2 2, 2 4 4, 0 4 4, 0 0 0))', 'LINESTRING Z (1 3.5 3.5, 3.5 1 1)'),
       CG_3DContains('POLYGON Z ((0 0 0, 4 0 0, 4 2 2, 2 2 2, 2 4 4, 0 4 4, 0 0 0))', 'LINESTRING Z (1 3 3, 1 1 1, 3 1 1)'),
       CG_3DWithin('POINT Z (1 1 1)', 'TRIANGLE Z ((0 0 0, 4 0 0, 0 4 4, 0 0 0))'),
       CG_3DWithin('POINT Z (2 2 2)', 'TRIANGLE Z ((0 0 0, 4 0 0, 0 4 4, 0 0 0))');

-- Spatial index support across GiST ND, GiST 2D, SP-GiST 3D, SP-GiST ND, BRIN 3D
CREATE TEMP TABLE idx3d_test (id int, geom geometry);
INSERT INTO idx3d_test
SELECT i, ST_Translate('BOX3D(0 0 0, 2 2 2)'::box3d::geometry, i * 10, 0, i * 10)
FROM generate_series(0, 99) AS i;

CREATE INDEX idx3d_gist_nd ON idx3d_test USING gist (geom gist_geometry_ops_nd);
SET enable_seqscan = off;

DO $$
DECLARE
  plan text;
BEGIN
  EXPLAIN (COSTS OFF) SELECT id FROM idx3d_test WHERE CG_3DContains(geom, 'POINT Z (31 1 31)') INTO plan;
  IF plan NOT LIKE '%Index%' THEN
    RAISE EXCEPTION 'GiST ND CG_3DContains did not use index: %', plan;
  END IF;
  EXPLAIN (COSTS OFF) SELECT id FROM idx3d_test WHERE CG_3DWithin('POINT Z (31 1 31)', geom) INTO plan;
  IF plan NOT LIKE '%Index%' THEN
    RAISE EXCEPTION 'GiST ND CG_3DWithin (swapped) did not use index: %', plan;
  END IF;
END $$;

SELECT 'gist_nd', id FROM idx3d_test WHERE CG_3DContains(geom, 'POINT Z (31 1 31)');
SELECT 'gist_nd_within', id FROM idx3d_test WHERE CG_3DWithin('POINT Z (31 1 31)', geom);
SELECT 'gist_nd_swapped', id FROM idx3d_test WHERE CG_3DContains('BOX3D(29 -1 29, 33 3 33)'::box3d::geometry, geom);
SELECT 'gist_nd_within_swapped', id FROM idx3d_test WHERE CG_3DWithin(geom, 'BOX3D(29 -1 29, 33 3 33)'::box3d::geometry);

DROP INDEX idx3d_gist_nd;
CREATE INDEX idx3d_gist_2d ON idx3d_test USING gist (geom gist_geometry_ops_2d);
SELECT 'gist_2d', id FROM idx3d_test WHERE CG_3DContains(geom, 'POINT Z (41 1 41)');
SELECT 'gist_2d_within', id FROM idx3d_test WHERE CG_3DWithin('POINT Z (41 1 41)', geom);

DROP INDEX idx3d_gist_2d;
CREATE INDEX idx3d_spgist_3d ON idx3d_test USING spgist (geom spgist_geometry_ops_3d);
SELECT 'spgist_3d', id FROM idx3d_test WHERE CG_3DContains(geom, 'POINT Z (51 1 51)');
SELECT 'spgist_3d_within', id FROM idx3d_test WHERE CG_3DWithin('POINT Z (51 1 51)', geom);

DROP INDEX idx3d_spgist_3d;
CREATE INDEX idx3d_spgist_nd ON idx3d_test USING spgist (geom spgist_geometry_ops_nd);
SELECT 'spgist_nd', id FROM idx3d_test WHERE CG_3DContains(geom, 'POINT Z (61 1 61)');
SELECT 'spgist_nd_within', id FROM idx3d_test WHERE CG_3DWithin('POINT Z (61 1 61)', geom);

DROP INDEX idx3d_spgist_nd;
CREATE INDEX idx3d_brin_3d ON idx3d_test USING brin (geom brin_geometry_inclusion_ops_3d);
SELECT 'brin_3d', id FROM idx3d_test WHERE CG_3DContains(geom, 'POINT Z (71 1 71)');
SELECT 'brin_3d_within', id FROM idx3d_test WHERE CG_3DWithin('POINT Z (71 1 71)', geom);

RESET enable_seqscan;
DROP TABLE idx3d_test;

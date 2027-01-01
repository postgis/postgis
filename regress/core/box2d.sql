-- box2d output / expand must not read past a materialised box2d value.
-- see #6109
SELECT 'out',        ('LINESTRING(0 0,1 1)'::geometry::box2d)::text;
SELECT 'out_3d',     ('LINESTRING Z (0 0 9,2 3 9)'::geometry::box2d)::text;
SELECT 'roundtrip',  'BOX(1.5 2.5,3.5 4.5)'::box2d::text;
SELECT 'extent',     ST_Extent(g)::text FROM (VALUES ('POINT(0 0)'::geometry),('POINT(5 7)'::geometry)) v(g);
SELECT 'expand_d',   ST_Expand('LINESTRING(0 0,10 10)'::geometry::box2d, 1)::text;
SELECT 'expand_dxdy',ST_Expand('LINESTRING(0 0,10 10)'::geometry::box2d, 2, 3)::text;

-- ST_CombineBBox(box2d, geometry) must not read past a materialised box2d
-- (65 bytes, 7 short of sizeof(GBOX)) nor hand out uninitialised flags or
-- Z values through box3d(box2d).
SELECT 'combine_null',     ST_CombineBBox('LINESTRING(0 0,1 1)'::geometry::box2d, NULL::geometry)::text;
SELECT 'combine_empty',    ST_CombineBBox('LINESTRING(0 0,1 1)'::geometry::box2d, 'POINT EMPTY'::geometry)::text;
SELECT 'combine_geom',     ST_CombineBBox('BOX(0 0,1 1)'::box2d, 'POINT(5 7)'::geometry)::text;
SELECT 'combine_nullbox',  ST_CombineBBox(NULL::box2d, 'LINESTRING Z (0 0 9,2 3 9)'::geometry)::text;
SELECT 'combine_box3d',    box3d(ST_CombineBBox('BOX(0 0,1 1)'::box2d, 'POINT(5 7)'::geometry))::text;
SELECT 'combine_box3d_null', box3d(ST_CombineBBox('LINESTRING(0 0,1 1)'::geometry::box2d, NULL::geometry))::text;
SELECT 'combine_box3d_z',  box3d(ST_CombineBBox(NULL::box2d, 'POINT Z (1 2 3)'::geometry))::text,
                           box3d('POINT Z (1 2 3)'::geometry::box2d)::text;
SELECT 'combine_uninit_z', count(*) FROM generate_series(1, 100) i,
  LATERAL box3d(ST_CombineBBox(ST_MakeBox2D(ST_Point(i, i), ST_Point(i + 1, i + 1)), ST_Point(-i, -i))) b
  WHERE ST_ZMin(b) <> 0 OR ST_ZMax(b) <> 0;

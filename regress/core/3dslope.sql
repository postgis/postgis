--- ST_3DSlope
SELECT 'ST_3DSlope_horizontal', round(ST_3DSlope('TRIANGLE Z((0 0 0,1 0 0,0 1 0,0 0 0))'::geometry)::numeric, 6);
SELECT 'ST_3DSlope_vertical', round(ST_3DSlope('TRIANGLE Z((0 0 0,0 0 1,0 1 0,0 0 0))'::geometry)::numeric, 6);
SELECT 'ST_3DSlope_45deg', round(ST_3DSlope('TRIANGLE Z((0 0 0,1 0 1,0 1 0,0 0 0))'::geometry)::numeric, 6);
SELECT 'ST_3DSlope_reverse', round(ST_3DSlope('TRIANGLE Z((0 0 0,0 1 0,1 0 1,0 0 0))'::geometry)::numeric, 6);
SELECT 'ST_3DSlope_2d', round(ST_3DSlope('TRIANGLE((0 0,1 0,0 1,0 0))'::geometry)::numeric, 6);
SELECT 'ST_3DSlope_line_45deg', round(ST_3DSlope('LINESTRING Z(0 0 0,1 0 1)'::geometry)::numeric, 6);
SELECT 'ST_3DSlope_line_vertical', round(ST_3DSlope('LINESTRING Z(0 0 0,0 0 1)'::geometry)::numeric, 6);
SELECT 'ST_3DSlope_line_2d', round(ST_3DSlope('LINESTRING(0 0,1 0)'::geometry)::numeric, 6);
SELECT 'ST_3DSlope_closed_line', round(ST_3DSlope('LINESTRING Z(0 0 0,1 0 1,1 1 1,0 1 0,0 0 0)'::geometry)::numeric, 6);
SELECT 'ST_3DSlope_multiline', round(ST_3DSlope('MULTILINESTRING Z((0 0 0,1 0 1),(2 0 2,3 0 3))'::geometry)::numeric, 6);
SELECT 'ST_3DSlope_multiline_plane', round(ST_3DSlope('MULTILINESTRING Z((0 0 0,0 1 0),(0 0 0,1 0 1))'::geometry)::numeric, 6);
SELECT 'ST_3DSlope_polygon_45deg', round(ST_3DSlope('POLYGON Z((0 0 0,1 0 1,1 1 1,0 1 0,0 0 0))'::geometry)::numeric, 6);
SELECT 'ST_3DSlope_polygon_hole', round(ST_3DSlope('POLYGON Z((0 0 0,1 0 1,1 1 1,0 1 0,0 0 0),(0.25 0.25 0.25,0.75 0.25 0.75,0.75 0.75 0.75,0.25 0.75 0.25,0.25 0.25 0.25))'::geometry)::numeric, 6);
SELECT 'ST_3DSlope_multipolygon', round(ST_3DSlope('MULTIPOLYGON Z(((0 0 0,1 0 1,1 1 1,0 1 0,0 0 0)),((2 0 2,3 0 3,3 1 3,2 1 2,2 0 2)))'::geometry)::numeric, 6);
SELECT 'ST_3DSlope_tin', round(ST_3DSlope('TIN Z(((0 0 0,1 0 1,0 1 0,0 0 0)),((1 0 1,1 1 1,0 1 0,1 0 1)))'::geometry)::numeric, 6);
-- Adjacent facets can each have a slope even when the entire TIN has none.
WITH terrain(g) AS (VALUES ('TIN Z (
    ((0 0 0,4 0 0,0 4 0,0 0 0)),
    ((0 0 0,0 4 0,-4 0 4,0 0 0)),
    ((4 0 0,0 0 0,4 0 -3,4 0 0)))'::geometry))
SELECT 'ST_3DSlope_facets', ST_3DSlope(g) IS NULL,
       ARRAY(SELECT round(degrees(ST_3DSlope(geom))) FROM ST_Dump(g) ORDER BY path)
FROM terrain;
SELECT 'ST_3DSlope_polyhedralsurface', round(ST_3DSlope('POLYHEDRALSURFACE Z(((0 0 0,1 0 1,1 1 1,0 1 0,0 0 0)),((2 0 2,3 0 3,3 1 3,2 1 2,2 0 2)))'::geometry)::numeric, 6);
SELECT 'ST_3DSlope_multisurface', round(ST_3DSlope('MULTISURFACE Z(((0 0 0,1 0 1,1 1 1,0 1 0,0 0 0)),((2 0 2,3 0 3,3 1 3,2 1 2,2 0 2)))'::geometry)::numeric, 6);
SELECT 'ST_3DSlope_collection_surface', round(ST_3DSlope('GEOMETRYCOLLECTION Z(LINESTRING(0 0 0,1 0 1),POLYGON((2 0 2,3 0 3,3 1 3,2 1 2,2 0 2)))'::geometry)::numeric, 6);
SELECT 'ST_3DSlope_decimal_collinear_line', round(ST_3DSlope('LINESTRING Z(0 0 0,0.1 0.2 0.3,0.3 0.6 0.9)'::geometry)::numeric, 6);
SELECT 'ST_3DSlope_utm_collinear_line', round(ST_3DSlope('LINESTRING Z(500000 4000000 100,500000.3 4000000.3 100.3,500001 4000001 101)'::geometry)::numeric, 6);
SELECT 'ST_3DSlope_utm_planar_poly', round(ST_3DSlope('POLYGON Z((500000 4000000 100,500000.3 4000000 100.3,500001.1 4000001 101.1,500000 4000001 100,500000 4000000 100))'::geometry)::numeric, 6);
SELECT 'ST_3DSlope_extreme_coord_ratio', round(ST_3DSlope(ST_MakePolygon(ST_MakeLine(ARRAY[ST_MakePoint(0, 1e200), ST_MakePoint(1e-200, 1e200), ST_MakePoint(1e190, 1e200::float8 + 1e190::float8), ST_MakePoint(0, 1e200::float8 + 1e190::float8), ST_MakePoint(0, 1e200)])))::numeric, 6);
SELECT 'ST_3DSlope_degenerate', ST_3DSlope('TRIANGLE Z((0 0 0,1 1 1,2 2 2,0 0 0))'::geometry);
SELECT 'ST_3DSlope_decimal_collinear_tri', ST_3DSlope('TRIANGLE Z((0 0 0,0.1 0.2 0.3,0.3 0.6 0.9,0 0 0))'::geometry);
SELECT 'ST_3DSlope_degenerate_line', ST_3DSlope('LINESTRING Z(0 0 0,0 0 0)'::geometry);
SELECT 'ST_3DSlope_nan_z', ST_3DSlope(ST_MakeLine(ST_MakePoint(0, 0, 0), ST_MakePoint(1, 0, 'NaN'::float8)));
SELECT 'ST_3DSlope_inf_z', ST_3DSlope(ST_MakeLine(ST_MakePoint(0, 0, 0), ST_MakePoint(1, 0, 'Infinity'::float8)));
SELECT 'ST_3DSlope_not_coplanar_multiline', ST_3DSlope('MULTILINESTRING Z((0 0 0,1 0 1,0 1 0),(2 0 0,3 0 0))'::geometry);
SELECT 'ST_3DSlope_not_coplanar', ST_3DSlope('POLYGON Z((0 0 0,1 0 0,1 1 1,0 1 0,0 0 0))'::geometry);
SELECT 'ST_3DSlope_not_coplanar_large_xy', ST_3DSlope('POLYGON Z((0 1e14 0,100 1e14 0,100 100000000000100 0,0 100000000000100 0.03,0 1e14 0))'::geometry);
SELECT 'ST_3DSlope_not_coplanar_polyhedralsurface', ST_3DSlope('POLYHEDRALSURFACE Z(((0 0 0,1 0 1,1 1 1,0 1 0,0 0 0)),((2 0 0,3 0 0,3 1 1,2 1 1,2 0 0)))'::geometry);
SELECT 'ST_3DSlope_not_coplanar_multisurface', ST_3DSlope('MULTISURFACE Z(((0 0 0,1 0 1,1 1 1,0 1 0,0 0 0)),((2 0 0,3 0 0,3 1 1,2 1 1,2 0 0)))'::geometry);
SELECT 'ST_3DSlope_not_coplanar_collection', ST_3DSlope('GEOMETRYCOLLECTION Z(POLYGON((0 0 0,1 0 1,1 1 1,0 1 0,0 0 0)),POLYGON((2 0 0,3 0 0,3 1 1,2 1 1,2 0 0)))'::geometry);
SELECT 'ST_3DSlope_mixed_degenerate_surface', ST_3DSlope('GEOMETRYCOLLECTION Z(LINESTRING(0 0 0,1 0 1),TRIANGLE((0 0 0,1 0 1,2 0 2,0 0 0)))'::geometry);
SELECT 'ST_3DSlope_empty', ST_3DSlope('TRIANGLE EMPTY'::geometry);
SELECT 'ST_3DSlope_empty_collection', ST_3DSlope('GEOMETRYCOLLECTION EMPTY'::geometry);
SELECT 'ST_3DSlope_not_linear_or_surface', ST_3DSlope('POINT(0 0)'::geometry);
SELECT 'ST_3DSlope_multisurface_curvepoly', ST_3DSlope('MULTISURFACE(CURVEPOLYGON(CIRCULARSTRING(0 0,1 0,1 1,0 1,0 0)))'::geometry);
SELECT 'ST_3DSlope_collection_with_point', ST_3DSlope('GEOMETRYCOLLECTION(LINESTRING(0 0,1 0),POINT(0 0))'::geometry);

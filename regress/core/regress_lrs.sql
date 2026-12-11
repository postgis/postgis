-- Repeat all tests with the new function names.
-- No M value
select '2d',ST_AsText(ST_LocateAlong('POINT(1 2)', 1));
select '3dz',ST_AsText(ST_LocateAlong('POINT(1 2 3)', 1));

-- Points
select 'PNTM_1',ST_AsText(ST_LocateAlong('POINTM(1 2 3)', 1));
select 'PNTM_2',ST_AsText(ST_LocateAlong('POINTM(1 2 3)', 3));
select 'PNTM_3',ST_AsText(ST_LocateBetween('POINTM(1 2 3)', 2, 3));
select 'PNTM_4',ST_AsText(ST_LocateBetween('POINTM(1 2 3)', 3, 4));
select 'PNTM_5',ST_AsText(ST_LocateBetween('POINTM(1 2 4.00001)', 3, 4));

-- Multipoints
select 'MPNT_1',ST_AsText(ST_LocateBetween('MULTIPOINTM(1 2 2)', 2, 5));
select 'MPNT_2', ST_AsText(ST_LocateBetween('MULTIPOINTM(1 2 8, 2 2 5, 2 1 0)', 2, 5));
select 'MPNT_3', ST_AsText(ST_LocateBetween('MULTIPOINTM(1 2 8, 2 2 5.1, 2 1 0)', 2, 5));
select 'MPNT_4', ST_AsText(ST_LocateBetween('MULTIPOINTM(1 2 8, 2 2 5, 2 1 0)', 4, 8));

-- Linestrings
select 'LINEZM_1', ST_AsText(ST_LocateBetween('LINESTRING(0 10 100 0, 0 0 0 10)', 2, 18));
select 'LINEZM_2', ST_AsText(ST_LocateBetween('LINESTRING(0 10 0 0, 0 0 100 10)', 2, 18));
select 'LINEZM_3', ST_AsText(ST_LocateBetween('LINESTRING(0 10 100 0, 0 0 0 10, 10 0 0 0)', 2, 18));
select 'LINEZM_4', ST_AsText(ST_LocateBetween('LINESTRING(0 10 100 0, 0 0 0 20, 10 0 0 0)', 2, 18));
select 'LINEZM_5', ST_AsText(ST_LocateBetween('LINESTRING(0 10 100 0, 0 0 0 20, 0 10 10 40, 10 0 0 0)', 2, 18));
select 'LINEZM_6', ST_AsText(ST_LocateBetween('LINESTRING(0 10 10 40, 10 0 0 0)', 2, 2));
-- #3119 --
select '#3119a', ST_AsText(ST_LocateBetweenElevations('LINESTRING Z(0 0 0, 10 10 10)'::geometry, 11, 11));

-- Multilinestrings
-- #3119 --
select '#3119b', ST_AsText(ST_LocateBetweenElevations('MULTILINESTRING Z((0 0 0, 10 10 10))'::geometry, 11, 11));
select '#4155.1', ST_AsText(ST_LocateBetweenElevations('GEOMETRYCOLLECTION(LINESTRING(0 0 0, 10 10 10))', 2, 5));
select '#4155.2', ST_AsText(ST_LocateBetweenElevations('TIN Z EMPTY', 2, 5));
select '#4155.3', ST_AsText(ST_LocateBetweenElevations('MULTIPOLYGON Z EMPTY', 2, 5));

--- line_locate_point

SELECT 'line_locate_point_1', ST_LineLocatePoint('LINESTRING(709243.393033887 163969.752725768,708943.240904444 163974.593889146,708675.634380651 163981.832927298)', 'POINT(705780 15883)')::numeric(12,6);

--- postgis-users/2006-January/010613.html
select 'line_locate_point_2', ST_LineLocatePoint(ST_geomfromtext('LINESTRING(-1953743.873 471070.784,-1953735.105 471075.419,-1953720.034 471081.649)', 6269), ST_geomfromtext('POINT(-1953720.034 471081.649)', 6269));
select 'line_locate_point_3', ST_LineLocatePoint(ST_geomfromtext('LINESTRING(-1953743.873 471070.784,-1953735.105 471075.419,-1953720.034 471081.649)', 6269), ST_geomfromtext('POINT(-1953743.873 471070.784)', 6269));
--- http://trac.osgeo.org/postgis/ticket/1772#comment:2
select 'line_locate_point_4', ST_LineLocatePoint('LINESTRING(0 1, 0 1, 0 1)', 'POINT(0 1)');
SELECT 'line_locate_point_5', ST_LineLocatePoint(ST_MakeLine('POINT(1 2)'::geometry, 'POINT EMPTY'::geometry), ST_Point(-11,40));

--- line_substring / line_interpolate_point

--- postgis-devel/2006-January/001951.html
with substr as (
  select ST_LineSubstring(ST_geomfromewkt('SRID=4326;LINESTRING(0 0 0 0, 1 1 1 1, 2 2 2 2, 3 3 3 3, 4 4 4 4)'), 0.5, 0.8) as ln
)
select 'line_substring_1', ST_SRID(ln), ST_AsText(ln) from substr;

select 'line_substring_2', ST_AsText(ST_LineSubstring('LINESTRING(0 0 0 0, 1 1 1 1, 2 2 2 2, 3 3 3 3, 4 4 4 4)', 0.5, 0.75));
select 'line_substring_3', ST_AsText(ST_LineSubstring('LINESTRING(0 0, 1 1, 2 2)', 0, 0.5));
select 'line_substring_4', ST_AsText(ST_LineSubstring('LINESTRING(0 0, 1 1, 2 2)', 0.5, 1));
select 'line_substring_5', ST_AsText(ST_LineSubstring('LINESTRING(0 0, 2 2)', 0.5, 1));
select 'line_substring_6', ST_AsText(ST_LineSubstring('LINESTRING(0 0, 2 2)', 0, 0.5));
select 'line_substring_7', ST_AsText(ST_LineSubstring('LINESTRING(0 0, 4 4)', .25, 0.5));
select 'line_substring_8', ST_AsText(ST_LineSubstring('LINESTRINGM(0 0 0, 4 4 4)', .25, 0.5));
select 'line_substring_9', ST_AsText(ST_LineSubstring('LINESTRINGM(0 0 4, 4 4 0)', .25, 0.5));
select 'line_substring_10', ST_AsText(ST_LineSubstring('LINESTRING(0 0 4, 4 4 0)', .25, 0.5));

select 'line_substring_11', ST_AsText(ST_LineSubstring('LINESTRING(0 0, 1 1)', 0, 0));
select 'line_substring_12', ST_AsText(ST_LineSubstring('LINESTRING(0 0 10, 1 1 5)', 0.5, .5));

--
--- ST_LineInterpolatePoint
--

select 'line_interpolate_point', ST_AsText(ST_LineInterpolatePoint('LINESTRING(0 0, 1 1)', 0));
select 'line_interpolate_point', ST_AsText(ST_LineInterpolatePoint('LINESTRING(0 0 10, 1 1 5)', 0.5));

--
--- ST_3DLineInterpolatePoint
--

select 'line_interpolate_point_3d', ST_AsText(ST_3DLineInterpolatePoint('LINESTRING(0 0 0, 0 0 1)', 0));
select 'line_interpolate_point_3d', ST_AsText(ST_3DLineInterpolatePoint('LINESTRING(0 0 0, 0 0 1)', 0.5));

--
--- ST_LineInterpolatePoints
--

select 'line_interpolate_points', ST_AsText(ST_LineInterpolatePoints('LINESTRING(0 0, 1 1)', 0.7));
select 'line_interpolate_points', ST_AsText(ST_LineInterpolatePoints('LINESTRING(0 0, 1 1)', 0.3));

--
-- ST_AddMeasure
--

select 'addMeasure1', ST_AsText(ST_AddMeasure('LINESTRING(0 0, 2 0, 4 0)', 10, 20));
select 'addMeasure2', ST_AsText(ST_AddMeasure('LINESTRING(0 0, 9 0, 10 0)', 10, 20));

-- #1747: calibrate a route from measured points in any order.
SELECT 'calibrate.ticket', ST_AsEWKT(ST_CalibrateLine('LINESTRING(1 0,2 0,4 0)',
  'MULTIPOINT M((4 0 4),(1 0 1),(2 0 1.7),(2 0 1.7))'));
SELECT 'calibrate.inserted', ST_AsEWKT(ST_CalibrateLine('LINESTRING(0 0,2 0,6 0,10 0)',
  'POINT M(4 1 6)', tolerance => 1, measure_start => 0, measure_end => 12));
SELECT 'calibrate.corner', ST_AsEWKT(ST_CalibrateLine('LINESTRING(0 0,4 0,4 1,4 4)',
  'GEOMETRYCOLLECTION M(POINT M(4 4 0),POINT M(4 0 8))', measure_start => 4));
SELECT 'calibrate.xyzm', ST_AsEWKT(ST_CalibrateLine('SRID=3857;LINESTRING ZM(0 0 1 100,0 0 2 150,4 0 10 200)',
  'SRID=3857;POINT ZM(2 1 999 6)', 1, 0, 2));
SELECT 'calibrate.endpoints', ST_AsEWKT(ST_CalibrateLine('LINESTRING(0 0,5 0,10 0)',
  'MULTIPOINT M EMPTY', measure_start => -1e308, measure_end => 1e308));
SELECT 'calibrate.clamped', ST_AsEWKT(ST_CalibrateLine('LINESTRING(0 0,4 0)',
  'MULTIPOINT M((-1 0 7),(5 0 7))', 1, 7, 7));
SELECT 'calibrate.exact', ST_AsEWKT(ST_CalibrateLine('LINESTRING(1 1,7 8)',
  'POINT M(4 4.5 10)', measure_start => 0, measure_end => 20));
SELECT 'calibrate.null', ST_CalibrateLine(NULL, 'POINT M(1 0 4)') IS NULL,
  ST_CalibrateLine('LINESTRING(0 0,2 0)', 'POINT M(1 0 4)', NULL) IS NULL;

SELECT ST_CalibrateLine('LINESTRING(0 0,10 0)', 'POINT M(4 1 6)', 0.99, 0, 12);
SELECT ST_CalibrateLine('LINESTRING(0 0,10 0)', 'POINT M(4 0 6)', measure_end => 12);
SELECT ST_CalibrateLine('LINESTRING(0 0,10 0)', 'MULTIPOINT M((2 0 6),(2 0 7))', 0, 0, 12);
SELECT ST_CalibrateLine('LINESTRING(0 0,10 0)', 'POINT M(0 0 6)', 0, 0, 12);
SELECT ST_CalibrateLine('LINESTRING(0 0,10 0,10 10,0 10)', 'POINT M(5 5 6)', 5, 0, 12);
SELECT ST_CalibrateLine('LINESTRING(0 0,8 8,0 8,8 0)', 'POINT M(4 4 6)', 0, 0, 12);
SELECT ST_CalibrateLine('LINESTRING(0 0,10 0)', 'POINT(4 0)', 0, 0, 12);
SELECT ST_CalibrateLine('LINESTRING(0 0,10 0)', 'POINT M EMPTY', 0, 0, 12);
SELECT ST_CalibrateLine('LINESTRING(0 0,10 0)', 'GEOMETRYCOLLECTION M(LINESTRING M(1 0 1,2 0 2))', 0, 0, 12);
SELECT ST_CalibrateLine('LINESTRING(0 0,10 0)', ST_MakePointM(4, 0, 'NaN'), 0, 0, 12);
SELECT ST_CalibrateLine('LINESTRING(0 0,10 0)', 'POINT M(4 0 6)', 'Infinity', 0, 12);
SELECT ST_CalibrateLine('LINESTRING(0 0,10 0)', 'POINT M(4 0 6)', 0, 'NaN', 12);
SELECT ST_CalibrateLine('LINESTRING(0 0,0 0)', 'POINT M(0 0 6)', 0, 0, 12);
SELECT ST_CalibrateLine('LINESTRING EMPTY', 'POINT M(0 0 6)', 0, 0, 12);
SELECT ST_CalibrateLine('MULTILINESTRING((0 0,10 0))', 'POINT M(4 0 6)', 0, 0, 12);
SELECT ST_CalibrateLine('SRID=3857;LINESTRING(0 0,10 0)', 'SRID=4326;POINT M(4 0 6)', 0, 0, 12);

--
-- ST_InterpolatePoint
--

select 'interpolatePoint1', ST_InterpolatePoint('LINESTRINGM(0 0 0, 10 0 4)', 'POINT(5 0)');
select 'interpolatePoint2', ST_InterpolatePoint('LINESTRINGM(0 0 0, 10 0 4)', 'POINT(7.5 0)');

--
-- ST_3DInterpolatePoint
--

select '3DinterpolatePoint1', ST_3DInterpolatePoint('LINESTRING ZM (0 0 0 0, 10 0 10 20)', 'POINT Z (5 0 5)');
select '3DinterpolatePoint2', ST_3DInterpolatePoint('LINESTRING ZM (0 0 0 0, 10 0 10 20)', 'POINT Z (5 5 5)');
select '3DinterpolatePoint3', ST_3DInterpolatePoint('LINESTRING ZM (0 0 0 0, 0 0 10 100)', 'POINT Z (5 5 5)');
select 'locate_between_empty', ST_AsText(ST_LocateBetween('MULTILINESTRING M EMPTY'::geometry, 1, 1));
select 'locate_along_empty_mline', ST_AsText(ST_LocateAlong('MULTILINESTRING M EMPTY'::geometry, 1));
select 'locate_along_empty_line', ST_AsText(ST_LocateAlong('LINESTRING M EMPTY'::geometry, 1));
select 'locate_between_empty_line', ST_AsText(ST_LocateBetween('LINESTRING M EMPTY'::geometry, 1, 1));
select 'locate_between_empty_range', ST_AsText(ST_LocateBetween('MULTILINESTRING M EMPTY'::geometry, 1, 2));

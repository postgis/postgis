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
-- Preserve the 2D function's existing results at zero-length segments and member boundaries.
select 'line_substring_13', ST_AsText(ST_LineSubstring('MULTILINESTRING((0 0,0 0))', 0, 0));
select 'line_substring_14', ST_AsText(ST_LineSubstring('LINESTRING M (0 0 0,1 0 1,1 0 5)', 1, 1));
select 'line_substring_15', ST_AsText(ST_LineSubstring('LINESTRING Z (0 0 0,0 0 1)', 1, 1));
select 'line_substring_16', ST_AsText(ST_LineSubstring('MULTILINESTRING Z ((0 0 0,0 0 1))', 1, 1));
select 'line_substring_17', ST_AsText(ST_LineSubstring('MULTILINESTRING Z ((0 0 0,0 0 1),(0 0 2,0 0 3))', 1, 1));
select 'line_substring_18', ST_AsText(ST_LineSubstring('LINESTRING ZM (0 0 0 0,0 0 1 5,1 0 2 6)', 0, 1));
select 'line_substring_19', ST_AsText(ST_LineSubstring('LINESTRING Z (0 0 0,1 0 0,1 0 1)', 0, 1));
select 'line_substring_20', ST_AsText(ST_LineSubstring('LINESTRING Z (0 0 0,1 0 0,1 0 1)', 0.5, 1));
select 'line_substring_21', ST_AsText(ST_LineSubstring(
  'MULTILINESTRING((0 0,1 0),(10 0,11 0))', 0, 0.5));
select 'line_substring_22', ST_AsText(ST_LineSubstring(
  'MULTILINESTRING((0 0,1 0),(10 0,11 0))', 0.5, 1));
select 'line_substring_23', ST_AsText(ST_LineSubstring(
  'MULTILINESTRING((0 0,1 0),(10 0,11 0))', 0.5, 0.5));
select 'line_substring_24', ST_AsText(ST_LineSubstring(
  'MULTILINESTRING((0 0,1 0),(10 0,11 0))', 0.25, 0.25));
select 'line_substring_25', ST_AsText(ST_LineSubstring(
  'MULTILINESTRING((0 0,1 0),(10 0,11 0))', 1, 1));
select 'line_substring_26', ST_AsText(ST_LineSubstring(
  'MULTILINESTRING((0 0,1 0),(10 0,11 0))', 'NaN'::float8, 0.75));
select 'line_substring_27', ST_AsText(ST_LineSubstring(
  'MULTILINESTRING((0 0,1 0),(10 0,11 0))', 0.25, 'NaN'::float8));
select 'line_substring_3d_1', ST_AsText(ST_3DLineSubstring('LINESTRING Z (0 0 0, 0 2 5, 0 10 10)', 0, 0.5), 8);
select 'line_substring_3d_2', ST_3DLength(ST_3DLineSubstring(geom, 0, 0.5))::numeric(12,9), (ST_3DLength(geom) * 0.5)::numeric(12,9)
from (select 'LINESTRING Z (0 0 0, 0 2 5, 0 10 10)'::geometry as geom) as data;
select 'line_substring_3d_3', ST_AsText(ST_3DLineSubstring('LINESTRING(0 0 0 0, 0 0 4 8)', 0.25, 0.75), 8);
select 'line_substring_3d_4', ST_AsText(ST_3DLineSubstring('MULTILINESTRING Z (EMPTY, (0 0 0, 0 0 2), (0 0 2, 0 2 2))', 0, 0.75), 8);
select 'line_substring_3d_5', ST_AsText(ST_3DLineSubstring('MULTILINESTRING Z ((0 0 0, 0 0 0), (0 0 0, 0 0 10))', 0, 0.5), 8);
select 'line_substring_3d_6', ST_AsText(ST_3DLineSubstring('MULTILINESTRING Z ((0 0 0, 0 0 1), (0 0 1, 0 0 2))', 0, 0.5), 8);
select 'line_substring_3d_7', ST_AsText(ST_3DLineSubstring('MULTILINESTRING Z ((0 0 0, 0 0 1), (0 0 1, 0 0 2))', 0.5, 0.5), 8);
select 'line_substring_3d_8', ST_AsText(ST_3DLineSubstring('LINESTRING Z (0 0 0, 0 0 1, 0 0 2)', 0.5, 0.5), 8);
select 'line_substring_3d_9', ST_AsText(ST_3DLineSubstring('MULTILINESTRING Z ((0 0 0, 0 0 0))', 0, 0), 8);
select 'line_substring_3d_10', ST_AsText(ST_3DLineSubstring('LINESTRING ZM (0 0 0 0,1 0 0 1,1 0 0 5)', 1, 1), 8);
select 'line_substring_3d_11', ST_AsText(ST_3DLineSubstring('LINESTRING Z (0 0 0,0 0 1)', 1, 1), 8);
select 'line_substring_3d_12', ST_AsText(ST_3DLineSubstring('MULTILINESTRING Z ((0 0 0,0 0 1))', 1, 1), 8);
select 'line_substring_3d_13', ST_AsText(ST_3DLineSubstring('MULTILINESTRING Z ((0 0 0,0 0 1),(0 0 2,0 0 3))', 1, 1), 8);
select 'line_substring_3d_14', ST_AsText(ST_3DLineSubstring('LINESTRING ZM (0 0 0 0,0 0 0 5,0 0 1 6)', 0, 1), 8);
select 'line_substring_3d_15', ST_3DLineSubstring(NULL::geometry, 0, 0) IS NULL;
select 'line_substring_3d_16', ST_3DLineSubstring('LINESTRING EMPTY', 0, 1) IS NULL;
select 'line_substring_3d_17', ST_SRID(ST_3DLineSubstring(ST_SetSRID('LINESTRING Z (0 0 0,0 0 10)'::geometry, 4326), 0, 1));
select 'line_substring_3d_18', ST_AsText(ST_3DLineSubstring('LINESTRING(0 0, 0 4)', 0.25, 0.75), 8);
select 'line_substring_3d_19', ST_AsText(ST_3DLineSubstring('LINESTRING ZM (0 0 0 0, 0 0 0 5, 0 0 1 6)', 0, 0), 8);
select 'line_substring_3d_20', ST_AsText(ST_3DLineSubstring('LINESTRING ZM (0 0 0 0, 0 0 1 1, 0 0 1 5, 0 0 2 6)', 0.5, 0.5), 8);
select 'line_substring_3d_21', ST_AsText(ST_3DLineSubstring('MULTILINESTRING Z ((0 0 0, 0 0 0.1), (0 0 0.1, 0 0 0.8), (0 0 0.8, 0 0 1.0))', 0.8, 0.8), 8);
select 'line_substring_3d_22', ST_AsText(ST_3DLineSubstring('MULTILINESTRING Z ((0 0 0, 0 0 0))', 0, 1), 8);
select 'line_substring_3d_23', ST_AsText(ST_3DLineSubstring(ST_MakeLine('POINT Z (1 2 3)'::geometry), 0, 1), 8);
select 'line_substring_3d_24', ST_3DLineSubstring('MULTILINESTRING Z EMPTY', 0, 1) IS NULL;
select 'line_substring_3d_25', ST_SRID(g), ST_AsText(g, 8)
from (select ST_3DLineSubstring('SRID=3857;MULTILINESTRING Z ((0 0 0, 0 0 1), (0 0 1, 0 0 2))', 0.5, 0.5) as g) as data;
select 'line_substring_3d_26', Box3D(ST_3DLineSubstring('LINESTRING Z (0 0 0, 10 20 30)', 0.25, 0.75))::text;
select 'line_substring_3d_27', ST_AsText(ST_3DLineSubstring('LINESTRING ZM (0 0 0 0, 0 0 1 1, 0 0 1 5)', 0, 1), 8);
select 'line_substring_3d_28', ST_AsText(ST_3DLineSubstring('LINESTRING ZM (0 0 0 0, 0 0 1 1, 0 0 1 5)', 0.5, 1), 8);
-- These positive overlaps are shorter than one coordinate step. Keep the points.
select 'line_substring_3d_29', ST_AsText(ST_3DLineSubstring('MULTILINESTRING Z ((0 0 100, 0 0 100.3), (0 0 100, 0 0 100.7))', 0, 0.3), 8);
select 'line_substring_3d_30', ST_AsText(ST_3DLineSubstring('MULTILINESTRING Z ((0 0 0, 0 0 0.1), (0 0 100, 0 0 100.2), (0 0 0, 0 0 0.7))', 0.3, 1), 8);
select 'line_substring_3d_31', ST_AsText(ST_3DLineSubstring(
  'MULTILINESTRING ZM ((0 0 0 0,0 0 1 1),(10 0 0 2,10 0 0 3))', 0, 1));
select 'line_substring_3d_32', ST_AsText(ST_3DLineSubstring(
  'MULTILINESTRING ZM ((0 0 0 0,0 0 2 2),(10 0 0 3,10 0 0 4),(0 0 3 5,0 0 5 7))', 0.25, 0.75));
-- A cut at a source vertex must emit it once even when NaN measures compare unequal.
WITH lines(id,g) AS (VALUES
  ('m', 'LINESTRING M (0 0 2,1 0 NaN,2 0 6)'::geometry),
  ('zm', 'LINESTRING ZM (0 0 0 2,1 0 1 NaN,2 0 2 6)'::geometry),
  ('finite', 'LINESTRING ZM (0 0 0 2,1 0 1 3,2 0 2 6)'::geometry)
)
SELECT 'line_substring_3d_measured_cut', id, ST_AsText(ST_3DLineSubstring(g,.5,1)),
       ST_AsEWKB(ST_3DLineSubstring(g,.5,1)) =
       ST_AsEWKB(ST_Reverse(ST_3DLineSubstring(ST_Reverse(g),0,.5)))
FROM lines ORDER BY id;
WITH lines(id,g) AS (VALUES
  ('m', 'LINESTRING M (0 0 2,1 0 NaN,2 0 6)'::geometry),
  ('zm', 'LINESTRING ZM (0 0 0 2,1 0 1 NaN,2 0 2 6)'::geometry),
  ('finite_m', 'LINESTRING M (0 0 2,1 0 3,2 0 6)'::geometry),
  ('finite_zm', 'LINESTRING ZM (0 0 0 2,1 0 1 3,2 0 2 6)'::geometry)
)
SELECT 'line_substring_3d_measured_prefix', id, ST_AsText(ST_3DLineSubstring(g,0,.5)),
       ST_AsText(ST_3DLineSubstring(g,.5,1)),
       ST_AsEWKB(ST_3DLineSubstring(g,.5,1)) =
       ST_AsEWKB(ST_Reverse(ST_3DLineSubstring(ST_Reverse(g),0,.5)))
FROM lines ORDER BY id;
-- Coincident generated cuts with missing M must collapse, while source repeats survive.
WITH t(id,g,lo,hi) AS (VALUES
  ('decimal_finite','MULTILINESTRING M ((100 0 0,100.3 0 0),(100 1 5,100.7 1 5))'::geometry,0::float8,.3::float8),
  ('decimal_nan','MULTILINESTRING M ((100 0 0,100.3 0 0),(100 1 NaN,100.7 1 5))',0,.3),
  ('decimal_zm','MULTILINESTRING ZM ((100 0 0 0,100.3 0 0 0),(100 1 0 NaN,100.7 1 0 5))',0,.3),
  ('decimal_xy','MULTILINESTRING ((100 0,100.3 0),(100 1,100.7 1))',0,.3),
  ('inside','LINESTRING M (10 0 NaN,11 0 NaN)',.5,.5000000000000001),
  ('vertex','LINESTRING M (9 0 0,10 0 NaN,11 0 2)',.5,.5000000000000001),
  ('across_vertex','LINESTRING M (9 0 0,10 0 NaN,11 0 2)',.49999999999999994,.5000000000000001),
  ('from_end','LINESTRING M (10 0 2,11 0 NaN)',.9999999999999999,1),
  ('matching_finite','LINESTRING M (9 0 3,10 0 3,11 0 3)',.5,.5000000000000001),
  ('genuine_source_repeats','LINESTRING M (0 0 2,1 0 NaN,1 0 NaN,2 0 6)',.5,1),
  ('genuine_source_measures','LINESTRING M (0 0 2,1 0 NaN,1 0 4,2 0 6)',.5,1)
), slices AS (
  SELECT id,ST_3DLineSubstring(g,lo,hi) r,ST_3DLineSubstring(g,hi,hi) p FROM t
), parts AS (
  SELECT id,r,p,ST_GeometryN(r,ST_NumGeometries(r)) part FROM slices
)
SELECT 'line_substring_3d_rounded_nan', id, ST_AsText(r), ST_IsValidReason(r), ST_NPoints(part),
       ST_AsEWKB(ST_StartPoint(part))=ST_AsEWKB(ST_EndPoint(part)), ST_AsText(p)
FROM parts ORDER BY id;
-- Keep genuine zero-length segments with distinct measures.
SELECT 'line_substring_3d_leading_measures',
       ST_AsText(ST_3DLineSubstring('LINESTRING ZM (0 0 0 1,0 0 0 7,1 0 1 8)',0,.5)),
       ST_AsText(ST_3DLineSubstring('LINESTRING ZM (0 0 0 2,1 0 1 NaN,1 0 1 5,2 0 2 6)',.5,1));
-- Absolute endpoints still skip empty members and preserve measured vertices.
WITH route(g) AS (VALUES (
  'SRID=3857;MULTILINESTRING ZM (EMPTY,(0 0 0 6,0 0 0 7,0 0 1 8),(3 0 0 9,4 0 0 10,4 0 0 11),EMPTY)'::geometry
))
SELECT 'line_substring_3d_absolute_endpoints',
       ST_AsEWKB(ST_3DLineSubstring(g,0,0)) = ST_AsEWKB('SRID=3857;POINT ZM (0 0 0 6)'::geometry),
       ST_AsEWKB(ST_3DLineSubstring(g,1,1)) = ST_AsEWKB('SRID=3857;POINT ZM (4 0 0 11)'::geometry)
FROM route;
SELECT ST_3DLineSubstring(ST_MakeLine(ST_MakePoint(0,0,1),ST_MakePoint(0,0,'NaN')),0,0);
SELECT ST_3DLineSubstring(ST_MakeLine(ARRAY[ST_MakePoint(0,0,'NaN')]),0,1);
-- Accumulate distances before selecting a member or a measured vertex.
WITH routes(label,g) AS (
  VALUES ('line_substring_3d_reordered',
          'MULTILINESTRING Z ((0 10 0,1 10 1,2 10 3,3 10 6),(3 40 6,2 40 3,1 40 1,0 40 0))'::geometry),
         ('line_substring_3d_subdivided',
          'MULTILINESTRING Z ((0 10 0,3 10 3),(0 40 0,1 40 1,2 40 2,3 40 3))'::geometry)
)
SELECT label, ST_AsText(ST_3DLineSubstring(g,.5,.5)),
       ST_NumGeometries(ST_3DLineSubstring(g,0,.5)),
       ST_NumGeometries(ST_3DLineSubstring(g,.5,1))
FROM routes ORDER BY label;
SELECT 'line_substring_3d_measure_transition', ST_AsText(ST_3DLineSubstring(
  'LINESTRING ZM (0 10 0 1,1 10 4 1,2 10 8 1,3 10 12 1,3 10 12 100,4 10 16 100,5 10 20 100,6 10 24 100)',
  .5,.5));
SELECT 'line_substring_3d_member_end_m', ST_AsText(ST_3DLineSubstring(
  'MULTILINESTRING ZM ((0 10 0 0,1 10 0 1,1 10 0 5),(0 40 0 8,1 40 0 9))', .5, .5));
WITH route(g) AS (VALUES (
  'MULTILINESTRING Z ((10000000 10 0,10000000.001 10 0),(10000000 40 0,10000000.001 40 0))'::geometry
)), r(g) AS (SELECT ST_3DLineSubstring(g,.4999999,.5000001) FROM route)
SELECT 'line_substring_3d_rounded_members', ST_GeometryType(g), ST_NumGeometries(g),
  ST_YMin(g), ST_YMax(g) FROM r;
SELECT 'line_substring_3d_short_end', ST_NumGeometries(ST_3DLineSubstring(
  'MULTILINESTRING Z ((0 10 0,1e16 10 0),(0 40 0,0.5 40 0))', .5, 1));
WITH e(v) AS (VALUES (power(2::float8,-50))), route(g) AS (
  SELECT ST_Collect(ST_MakeLine(ST_MakePoint(-v,10,-24*v), ST_MakePoint(1,10,24)),
                    ST_MakeLine(ST_MakePoint(v,40,24*v), ST_MakePoint(1,40,24))) FROM e
)
-- The first member starts at -2^-50. Half falls before its endpoint.
SELECT 'line_substring_3d_half_tie',
  ST_DWithin(ST_3DLineSubstring(g,.5,.5),
    'POINT Z (0.9999999999999991 10 23.99999999999998)'::geometry, 1e-13),
  ST_Y(ST_3DLineSubstring(g,.500000000000001,.500000000000001)) FROM route;
SELECT 'line_substring_3d_below_half_tie', ST_Y(ST_3DLineSubstring(
  'MULTILINESTRING Z ((0.4999999999999999 10 0.49999999999999734,1.5 10 24.5),
                      (0.5000000000000001 1 0.5000000000000027,1.5 0.9999999999999999 24.5))',
  .5000000000000001,.5000000000000001)) < 2;
SELECT 'line_substring_3d_short_third_member', ST_Y(ST_3DLineSubstring(
  'MULTILINESTRING Z ((0.4999999999999999 10 0.49999999999999734,1.5 10 24.5),
                      (0.5000000000000001 1 0.5000000000000027,1.5 0.9999999999999999 24.5),
                      (0 80 0,3.8725919148493183e-121 80 0))',
  .5000000000000001,.5000000000000001)) < 2;
WITH p AS (SELECT 2::float8^(-53) AS e, 2::float8^(-400) AS t),
parts AS (
 SELECT e, ST_MakeLine(ST_MakePoint(-e,10,-24*e),ST_MakePoint(1,10,24)) AS a,
  ST_MakeLine(ST_MakePoint(e,40,24*e),ST_MakePoint(1,40,24)) AS b,
  ST_MakeLine(ST_MakePoint(0,80,0),ST_MakePoint(t,80,t)) AS c,
  ST_MakeLine(ST_MakePoint(0,90,0),ST_MakePoint(t/2,90,t*(.5+e))) AS d,
  ST_MakeLine(ST_MakePoint(0,100,0),ST_MakePoint(t/2,100,t/2)) AS f
 FROM p
)
SELECT 'line_substring_3d_oblique_tail', ST_Y(ST_3DLineSubstring(ST_Collect(ARRAY[c,a,b,d,f]),.5+e,.5+e)) FROM parts;
WITH test(n,f,g) AS (VALUES
  (1,.25::float8,'LINESTRING ZM (0 0 0 -2251799813685248,4 0 0 6755399441055745)'::geometry),
  (2,.50::float8,'LINESTRING ZM (0 0 0 -4503599627370496,4 0 0 4503599627370497)'::geometry),
  (3,.75::float8,'LINESTRING ZM (0 0 0 -6755399441055744,4 0 0 2251799813685249)'::geometry),
  (4,.50::float8,'LINESTRING ZM (0 0 0 -32,4 0 0 33)'::geometry))
SELECT 'line_substring_3d_weighted', n,
 ST_M(ST_3DLineSubstring(g,f,f)) AS measured, ST_M(ST_3DLineSubstring(ST_Reverse(g),1-f,1-f)) AS rev,
 ST_M(ST_EndPoint(ST_3DLineSubstring(g,0,f))) AS before, ST_M(ST_StartPoint(ST_3DLineSubstring(g,f,1))) AS after
FROM test ORDER BY n;
-- Irrational member lengths can round the two sides of a gap differently.
-- The midpoint belongs to the preceding member, but the next float does not.
WITH routes AS (
  SELECT n, dz, ST_Collect(CASE WHEN dz IS NULL
    THEN ST_MakeLine(ST_MakePoint(0,10*i),ST_MakePoint(1,10*i+4))
    ELSE ST_MakeLine(ST_MakePoint(0,10*i,0),ST_MakePoint(1,10*i,dz))
    END ORDER BY i) AS g
  FROM (VALUES (6,4), (8,3), (6,NULL)) AS lengths(n,dz)
  CROSS JOIN LATERAL generate_series(1,n) AS i
  GROUP BY n,dz
)
SELECT 'line_substring_3d_boundary', ST_AsText(ST_3DLineSubstring(g,.5,.5)),
  ST_NumGeometries(ST_3DLineSubstring(g,0,.5)),
  ST_NumGeometries(ST_3DLineSubstring(g,.5,1)),
  ST_Y(ST_3DLineSubstring(g,.5000000000000001,.5000000000000001)),
  ST_NumGeometries(ST_3DLineSubstring(g,.5-1e-10,.5+1e-10)),
  ST_Intersects(ST_3DLineSubstring(g,0,.5), ST_MakeEnvelope(-1,5*n+9,2,5*n+11))
FROM routes ORDER BY n,dz;
-- Two distinct positive prefixes close to 0.5. Keep the short span.
WITH route(g) AS (VALUES (
  'MULTILINESTRING Z ((0 10 0,1e5 10 0),(0 40 0,2e-8 40 0),(-2e-8 80 0,1e5 80 0))'::geometry
))
SELECT 'line_substring_3d_colliding_boundary',
  ST_3DLineSubstring(g,.5,.5) = ST_EndPoint(ST_GeometryN(g,2)),
  ST_Intersects(ST_3DLineSubstring(g,0,.5),ST_Point(1e-8,40)),
  ST_Intersects(ST_3DLineSubstring(g,.5,1),ST_Point(1e-8,40)) FROM route;
WITH route(g) AS (VALUES (
  'MULTILINESTRING Z ((0 10 0,1e5 10 0),(0 40 0,2e-8 40 0),(0 80 0,1e5 80 0))'::geometry
))
SELECT 'line_substring_3d_colliding_interior', abs(ST_X(ST_3DLineSubstring(g,.5,.5)) - 1e-8) < 1e-12,
  ST_Intersects(ST_3DLineSubstring(g,.49,.5),ST_Point(5e-9,40)),
  ST_Intersects(ST_3DLineSubstring(g,.5,.51),ST_Point(1.5e-8,40)) FROM route;
WITH route(g) AS (VALUES (
  'LINESTRING ZM (-1e5 0 0 0,0 0 0 1,2e-8 0 0 9,-1e5 0 0 10)'::geometry
))
SELECT 'line_substring_3d_colliding_vertex', ST_M(ST_3DLineSubstring(g,.5,.5)),
  ST_M(ST_3DLineSubstring(ST_Reverse(g),.5,.5)),
  ST_M(ST_EndPoint(ST_3DLineSubstring(g,0,.5))), ST_M(ST_StartPoint(ST_3DLineSubstring(g,.5,1))) FROM route;
DO $$
DECLARE
  q text;
  queries text[] := ARRAY[
    'SELECT ST_3DLineSubstring(''LINESTRING Z (0 0 0, 0 0 1)'', ''NaN''::float8, 0.5)',
    'SELECT ST_3DLineSubstring(''LINESTRING Z (0 0 0, 0 0 1)'', 0.5, ''NaN''::float8)',
    'SELECT ST_3DLineSubstring(''LINESTRING Z (0 0 0, 0 0 1)'', ''Infinity''::float8, 1)',
    'SELECT ST_3DLineSubstring(''LINESTRING Z (0 0 0, 0 0 1)'', ''-Infinity''::float8, 1)',
    'SELECT ST_3DLineSubstring(''LINESTRING Z (0 0 0, 0 0 1)'', -0.1, 0.5)',
    'SELECT ST_3DLineSubstring(''LINESTRING Z (0 0 0, 0 0 1)'', 0.5, 1.1)',
    'SELECT ST_3DLineSubstring(''LINESTRING Z (0 0 0, 0 0 1)'', 0.6, 0.4)',
    'SELECT ST_3DLineSubstring(''POINT Z (0 0 0)'', 0, 1)'
  ];
BEGIN
  FOREACH q IN ARRAY queries LOOP
    BEGIN
      EXECUTE q;
      RAISE NOTICE 'unexpected success: %', q;
    EXCEPTION WHEN OTHERS THEN
      RAISE NOTICE 'expected error: %', SQLERRM;
    END;
  END LOOP;
END;
$$;

-- Each member has length sqrt(13), including after exact collinear subdivision.
WITH routes(label, g) AS (VALUES
  ('original', 'MULTILINESTRING Z ((0 10 0,2 10 3),(0 40 0,2 40 3))'::geometry),
  ('quarter', 'MULTILINESTRING Z ((0 10 0,2 10 3),(0 40 0,0.5 40 0.75,2 40 3))'::geometry),
  ('half', 'MULTILINESTRING Z ((0 10 0,2 10 3),(0 40 0,1 40 1.5,2 40 3))'::geometry)
), cuts AS (
  SELECT label, ST_3DLineSubstring(g,0.5,0.5) AS midpoint,
         ST_3DLineSubstring(g,0,0.5) AS first_half,
         ST_3DLineSubstring(g,0.5,1) AS second_half
  FROM routes
)
SELECT 'line_substring_3d_subdivided_boundary', label, ST_AsText(midpoint),
       ST_NumGeometries(first_half), ST_NumGeometries(second_half),
       ST_Intersects(first_half, ST_MakeEnvelope(-1,39,1,41)),
       ST_Y(ST_StartPoint(ST_GeometryN(second_half,1)))
FROM cuts ORDER BY label;

-- Adding a vertex in the same rounded bin must not change member ownership.
WITH routes(ver, g) AS (VALUES
  (1, 'MULTILINESTRING Z ((0 10 0,1 10 0),(0.1 40 0,1.100000000000001 40 0))'::geometry),
  (2, 'MULTILINESTRING Z ((0 10 0,1 10 0),(0.1 40 0,0.10000000000000009 40 0,1.100000000000001 40 0))'::geometry)
), cuts AS (
  SELECT ver, ST_3DLineSubstring(g,0.5,0.5) AS midpoint,
         ST_3DLineSubstring(g,0,0.5) AS first_half,
         ST_3DLineSubstring(g,0.5,1) AS second_half
  FROM routes
)
SELECT 'line_substring_3d_subdivided_interior', ver,
       ST_DWithin(midpoint, 'POINT Z (0.1 40 0)'::geometry, 1e-12),
       ST_NumGeometries(first_half), ST_NumGeometries(second_half),
       ST_Intersects(first_half, ST_MakeEnvelope(-1,39,1,41))
FROM cuts ORDER BY ver;

-- A redundant vertex gives the midpoint a non-binary local offset (1/3).
WITH route(g) AS (
  VALUES ('LINESTRING ZM (-2 0 -2 -9007199254740992,-1 0 -1 -4503599627370496,2 0 2 9007199254740992)'::geometry)
), cuts AS (
  SELECT ST_3DLineSubstring(g,0.5,0.5) AS mid,
         ST_3DLineSubstring(ST_Reverse(g),0.5,0.5) AS reversed,
         ST_EndPoint(ST_3DLineSubstring(g,0,0.5)) AS from_start,
         ST_StartPoint(ST_3DLineSubstring(g,0.5,1)) AS to_end
  FROM route
)
SELECT 'line_substring_3d_affine_midpoint',
       ST_DWithin(mid, ST_Point(0,0), 1e-14),
       abs(ST_Z(mid)) <= 1e-14,
       abs(ST_M(mid)) <= 2,
       ST_DWithin(mid, reversed, 1e-14),
       ST_AsEWKB(mid) = ST_AsEWKB(from_start),
       ST_AsEWKB(mid) = ST_AsEWKB(to_end)
FROM cuts;

-- Keep a subnormal route fraction through interpolation on a large segment.
WITH route(g) AS (
  VALUES ('LINESTRING Z (0 0 0,1.1102230246251565e-16 0 0,8.98846567431158e307 0 0)'::geometry)
)
SELECT 'line_substring_3d_subnormal_cut',
       abs(ST_X(ST_3DLineSubstring(g,'5e-324'::float8,'5e-324'::float8)) - 4.440892098500626e-16::float8) <= 2e-16
FROM route;

-- Half-subnormal measure stays near zero.
SELECT 'line_substring_3d_signed_underflow',
       ST_M(ST_3DLineSubstring('LINESTRING ZM (0 0 0 -5e-324,8 0 0 0)'::geometry, 0.5, 0.5)) = 0;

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

-- ST_3DAddMeasure counts vertical segments but not the gaps between parts.
SELECT 'addMeasure3d1', ST_AsText(ST_3DAddMeasure('LINESTRING Z (0 0 0,0 0 1,0 0 4)', 10, 20));
SELECT 'addMeasure3d2', ST_AsText(ST_3DAddMeasure(
    'MULTILINESTRING Z ((0 0 0,0 0 1),(5 0 1,8 0 1))', 10, 20));
SELECT 'addMeasure3d2d', ST_AsText(ST_3DAddMeasure('LINESTRING (0 0,9 0,10 0)', 10, 20));
SELECT 'addMeasure3d_diagonal', ST_AsText(ST_3DAddMeasure('LINESTRING Z (0 0 0,0 3 4,0 6 4)', 10, 20));
SELECT 'addMeasure3d_overwrite_m', ST_AsText(ST_3DAddMeasure(
    'LINESTRING ZM (0 0 0 99,0 3 4 99,0 6 4 99)', 10, 20));

-- Exact gap measures select both endpoints in XY and in XYZ.
SELECT 'addMeasure3d_gap',
       ST_AsEWKT(ST_LocateAlong(ST_3DAddMeasure(
           'MULTILINESTRING Z ((0 0 0,0 0 1),(10 0 1,58 0 1))', 0, 49), 1)),
       ST_AsEWKT(ST_LocateAlong(ST_AddMeasure(
           'MULTILINESTRING ((0 0,1 0),(10 0,58 0))', 0, 49), 1));

-- Dividing the lengths first would underflow even though the measure is representable.
SELECT 'addMeasure3d_dynamic_range', ST_M(ST_PointN(ST_3DAddMeasure(
    'LINESTRING Z(0 0 0,0 0 1e-200,0 0 1e200)', 0, 1e200), 2)) = 1e-200;

-- Rescaling an overflowing total must preserve a short prefix.
SELECT 'addMeasure3d_overflow_total_tiny_prefix',
       ST_M(ST_PointN(ST_3DAddMeasure(
           'LINESTRING Z(0 0 0,0 0 1e-200,0 0 1e308,0 0 0)', 0, 1e308), 2)) = 5e-201;

-- Irrational but equal segment lengths give an exact half measure.
SELECT 'addMeasure3d_symmetric_gap', lo, hi,
       ST_AsEWKT(ST_LocateAlong(ST_3DAddMeasure(
           'MULTILINESTRING Z ((0 0 0,1 0 1),(10 0 0,11 0 1))', lo, hi), (lo + hi) / 2.0))
FROM (VALUES (0,14), (14,0), (-7,7)) AS limits(lo,hi);

-- An irrational 1:2 length ratio and a two-dimensional gap use the same rule.
SELECT 'addMeasure3d_unequal_gap', ST_AsEWKT(ST_LocateAlong(ST_3DAddMeasure(
    'MULTILINESTRING Z ((0 0 0,1 0 4),(10 0 0,12 0 8))', 0, 21), 7));
SELECT 'addMeasure3d_unequal_signed_gap', ST_AsEWKT(ST_LocateAlong(ST_3DAddMeasure(
    'MULTILINESTRING Z ((0 0 0,3 0 3),(10 0 0,16 0 6))', -5, 10), 0));
SELECT 'addMeasure3d_xy_gap', ST_AsEWKT(ST_LocateAlong(ST_3DAddMeasure(
    'MULTILINESTRING ((0 0,1 1),(10 0,11 1))', 0, 14), 7));

-- The 3D norm is symmetric and recovers exact integer lengths.
SELECT 'addMeasure3d_permuted_gap', ST_AsEWKT(ST_LocateAlong(ST_3DAddMeasure(
    'MULTILINESTRING Z ((0 0 0,1 1 3),(10 0 0,11 3 1))', -7, 7), 0));
SELECT 'addMeasure3d_integer_norm_gap', ST_AsEWKT(ST_LocateAlong(ST_3DAddMeasure(
    'MULTILINESTRING Z ((0 0 0,61 62 2),(100 0 0,187 0 0))', 0, 14), 7));
SELECT 'addMeasure3d_triple_gap', ST_AsEWKT(ST_LocateAlong(ST_3DAddMeasure(
    'MULTILINESTRING Z ((0 0 0,1 0 1),(10 0 0,13 0 3))', -1, 3), 0));
SELECT 'addMeasure3d_balanced_gap', ST_AsEWKT(ST_LocateAlong(ST_3DAddMeasure(
    'MULTILINESTRING Z ((0 0 0,0.14285714285714285 0.8571428571428571 0.14285714285714285),
      (0 0 0,8 0 0),(0 0 0,0 8 0),
      (0 0 0,0.14285714285714285 0.14285714285714285 0.8571428571428571))', -7, 7), 0));
SELECT 'addMeasure3d_xy_endpoint', ST_AsEWKT(ST_LocateAlong(ST_3DAddMeasure(
    'LINESTRING M(0 0 -10,1 1 -10)', 0, 7), 7));
SELECT 'addMeasure3d_xy_descending', ST_M(ST_EndPoint(ST_3DAddMeasure(
    'LINESTRING(0 0,1 0)', 1e16, 1)));

-- Both cuts round to the same M. A reversal invents a point at X = 204.5.
WITH measured AS (
    SELECT ST_3DAddMeasure('LINESTRING Z (0 0 0,205 0 0,205 0 0.0001,4101 0 0.0001)',
                           1e12, 1e12 + 1) AS g, 1000000000000.05::float8 AS m
)
SELECT 'addMeasure3d_rounding', ST_M(ST_PointN(g, 2)) = m, ST_M(ST_PointN(g, 3)) = m,
       ST_AsText(ST_Force3DZ(ST_LocateAlong(g, m)))
FROM measured;

-- Lengths sqrt(5) and 3*sqrt(5) put the cut at an exact halfway value.
WITH step AS (SELECT power(2::float8, -52) AS u)
SELECT 'addMeasure3d_ties', ST_M(ST_PointN(ST_3DAddMeasure(
           'LINESTRING Z (0 0 0,1 0 2,4 0 8)', 1 + n*u, 1 + (n+2)*u), 2)) = 1 + 2*n*u
FROM step CROSS JOIN (VALUES (0), (1)) AS delta(n)
ORDER BY n;

-- The prefix is longer by strict concavity of sqrt, even when the
-- difference first appears in the fourth power of the vertical offsets.
WITH sizes AS (
    SELECT k, power(2::float8, -k) AS u, span, 1.0000000000000002::float8 AS hi
    FROM (VALUES (850,1::float8), (1074,power(2::float8,600))) AS scales(k,span)
), routes AS (
    SELECT k, hi, ST_MakeLine(ARRAY[
        ST_MakePoint(0,0,0), ST_MakePoint(span,u,2*u), ST_MakePoint(2*span,2*u,4*u),
        ST_MakePoint(3*span,3*u,4*u), ST_MakePoint(4*span,6*u,4*u)]) AS g
    FROM sizes
)
SELECT 'addMeasure3d_near_tie', k,
       ST_M(ST_PointN(ST_3DAddMeasure(g,1,hi),3)) = hi,
       ST_M(ST_PointN(ST_3DAddMeasure(ST_Reverse(g),hi,1),3)) = hi,
       ST_M(ST_PointN(ST_3DAddMeasure(g,-1,-hi),3)) = -hi,
       float8send(ST_M(ST_PointN(ST_3DAddMeasure(g,1,-1),3))) = float8send('-0'::float8)
FROM routes ORDER BY k;

-- A short suffix can have a representable measure even if it rounds away in the total.
SELECT 'addMeasure3d_short_suffix', ST_M(ST_PointN(g, 2)) = z,
       ST_NumGeometries(ST_LocateAlong(g, 0)) = 1
FROM (VALUES (1::float8, 1e16::float8), (1e-200::float8,1e200::float8)) AS sizes(z, span)
CROSS JOIN LATERAL ST_3DAddMeasure(ST_MakeLine(ARRAY[
    ST_MakePoint(0,0,span), ST_MakePoint(0,0,z), ST_MakePoint(0,0,0)]), span, 0) AS g;

-- Preserve the short suffix even when the descending range crosses zero.
SELECT 'addMeasure3d_short_signed_suffix', ST_M(ST_PointN(g, 2)) = -9999999999999998::float8,
       ST_NumGeometries(ST_LocateAlong(g, -1e16)) = 1
FROM ST_3DAddMeasure('LINESTRING Z (0 0 1e16,0 0 1,0 0 0)', 1e16, -1e16) AS g;

-- A vertical segment has zero length in ST_AddMeasure and positive length in 3D.
SELECT 'addMeasure3d_bend', ST_M(ST_PointN(ST_AddMeasure(g, 0, 7), 2)),
       ST_M(ST_PointN(ST_3DAddMeasure(g, 0, 7), 2))
FROM (VALUES ('LINESTRING Z (0 0 0,0 0 3,4 0 3)'::geometry)) AS t(g);

-- Only non-empty members share the measure range when all lengths are zero.
SELECT 'addMeasure3dempty', ST_AsText(ST_3DAddMeasure('LINESTRING EMPTY', 10, 20));
SELECT 'addMeasure3d_empty_mline', ST_AsText(ST_3DAddMeasure('MULTILINESTRING Z EMPTY', 10, 20));
SELECT 'addMeasure3dzeromline', ST_AsText(ST_3DAddMeasure(
    'MULTILINESTRING Z ((0 0 0,0 0 0),(1 1 1,1 1 1))', 10, 20));
SELECT 'addMeasure3dzeromlineempty1', ST_AsText(ST_3DAddMeasure(
    'MULTILINESTRING Z (EMPTY,(0 0 0,0 0 0))', 10, 20));
SELECT 'addMeasure3dzeromlineempty2', ST_AsText(ST_3DAddMeasure(
    'MULTILINESTRING Z ((0 0 0,0 0 0),EMPTY)', 10, 20));
SELECT 'addMeasure3dzeromlineemptyxy', ST_AsText(ST_3DAddMeasure(
    'MULTILINESTRING (EMPTY,(0 0,0 0))', 10, 20));

-- ST_MakeLine accepts a single point even though WKT does not.
SELECT 'addMeasure3d_1pt', ST_AsText(ST_3DAddMeasure(
    ST_MakeLine(ARRAY[ST_MakePoint(1, 2, 3)]), 10, 20));
SELECT 'addMeasure3d_1pt_mline', ST_AsText(ST_3DAddMeasure(ST_Collect(
    ST_MakeLine(ARRAY[ST_MakePoint(0, 0, 0)]),
    ST_MakeLine(ARRAY[ST_MakePoint(1, 1, 1)])), 10, 20));
SELECT 'addMeasure3d_1pt_line_mline', ST_AsText(ST_3DAddMeasure(ST_Collect(
    'LINESTRING Z (0 0 0,0 0 4)'::geometry,
    ST_MakeLine(ARRAY[ST_MakePoint(1, 1, 1)])), 10, 20));

-- NaN lengths propagate, but a one-point line needs no length calculation.
SELECT 'addMeasure3d_nan_line', ST_M(ST_PointN(ST_3DAddMeasure(
    ST_MakeLine(ST_MakePoint(0, 0, 0), ST_MakePoint('nan', 0, 0)), 10, 20), 1)) = 'nan'::float8;
WITH parts AS (
    SELECT ST_Collect('LINESTRING Z (0 0 0,1 0 0)'::geometry,
                      ST_MakeLine(ST_MakePoint(0, 0, 0), ST_MakePoint('nan', 0, 0))) AS g
)
SELECT 'addMeasure3d_nan_mline',
       ST_M(ST_PointN(ST_GeometryN(ST_3DAddMeasure(g, 10, 20), 1), 1)) = 'nan'::float8
FROM parts;
SELECT 'addMeasure3d_inf_1pt', ST_M(ST_PointN(ST_3DAddMeasure(
    ST_MakeLine(ARRAY[ST_MakePoint('inf', 0, 0)]), 10, 20), 1));

-- The two segments have lengths in ratio 1:2 even when squaring
-- a coordinate difference would overflow or underflow.
SELECT 'addMeasure3d_scale', ST_M(ST_PointN(ST_3DAddMeasure(g, 0, 12), 2))
FROM (VALUES ('LINESTRING Z(0 0 0,0 0 1e200,0 0 3e200)'::geometry),
             ('LINESTRING Z(0 0 0,0 0 1e-200,0 0 3e-200)'::geometry)) AS t(g);
-- The first segment alone is longer than the largest finite double.
SELECT 'addMeasure3d_span', array_agg(ST_M(geom) ORDER BY path)
FROM ST_DumpPoints(ST_3DAddMeasure(
    'LINESTRING Z (0 0 -1e308,0 0 1e308,0 0 0)', 0, 12));
-- The total length overflows but the fractions and measures are finite.
SELECT 'addMeasure3d_long', array_agg(ST_M(geom) ORDER BY path)
FROM ST_DumpPoints(ST_3DAddMeasure(
    'MULTILINESTRING Z ((-1e308 0 0,0 0 0),(0 0 0,1e308 0 0))', 0, 12));

-- The low-order part of the accumulated length can carry it past DBL_MAX.
SELECT 'addMeasure3d_compensated_overflow', bool_and(ST_M(geom) BETWEEN 0 AND 1)
FROM ST_DumpPoints(ST_3DAddMeasure(ST_MakeLine(ARRAY[
    ST_MakePoint(0,0,-1.7976931348623157e308), ST_MakePoint(0,0,0),
    ST_MakePoint(0,0,3e291), ST_MakePoint(0,0,0),
    ST_MakePoint(0,0,3e291), ST_MakePoint(0,0,0)]), 0, 1));

-- Interpolating a very wide range must not overflow or change an endpoint.
SELECT 'addMeasure3d_inf_bound', ST_M(ST_StartPoint(g)), ST_M(ST_EndPoint(g)) = 'inf'::float8
FROM ST_3DAddMeasure('LINESTRING Z (0 0 0,0 0 4)', 10, 'inf') AS g;
SELECT 'addMeasure3d_inf_bound_mline', ST_M(ST_StartPoint(ST_GeometryN(g, 1))),
       ST_M(ST_EndPoint(ST_GeometryN(g, 2))) = 'inf'::float8
FROM ST_3DAddMeasure('MULTILINESTRING Z ((0 0 0,0 0 0),(0 0 0,0 0 4))', 10, 'inf') AS g;
SELECT 'addMeasure3d_wide_bounds', array_agg(ST_M(geom) ORDER BY path)
FROM ST_DumpPoints(ST_3DAddMeasure('LINESTRING Z (0 0 0,0 0 2,0 0 4)', 1e308, -1e308));
SELECT 'addMeasure3d_wide_bounds_mline', array_agg(ST_M(geom) ORDER BY path)
FROM ST_DumpPoints(ST_3DAddMeasure('MULTILINESTRING Z ((0 0 0,0 0 2),(0 0 2,0 0 4))', 1e308, -1e308));
SELECT 'addMeasure3d_inf_bounds_mline', bool_and(ST_M(geom) = 'inf'::float8)
FROM ST_DumpPoints(ST_3DAddMeasure('MULTILINESTRING Z ((0 0 0,0 0 1,0 0 2),(0 0 2,0 0 4))', 'inf', 'inf'));

-- Irrational but commensurate segment lengths give an exact signed gap.
WITH route AS (
    SELECT 'MULTILINESTRING Z ((0 0 0,1 1 0),(10 0 0,14 1 1))'::geometry AS g
), measured AS (
    SELECT ST_3DAddMeasure(g,-1,3) AS forward,
           ST_3DAddMeasure(ST_Collect(ST_Reverse(ST_GeometryN(g,2)),
                                      ST_Reverse(ST_GeometryN(g,1))),3,-1) AS backward
    FROM route
)
SELECT 'addMeasure3d_signed_gap',
       ST_AsEWKT(ST_LocateAlong(forward,0)), ST_AsEWKT(ST_LocateAlong(backward,0)),
       float8send(ST_M(ST_EndPoint(ST_GeometryN(forward,1)))) = float8send(0::float8),
       float8send(ST_M(ST_EndPoint(ST_GeometryN(backward,1)))) = float8send(0::float8)
FROM measured;

-- Cancellation also matters when the gap is just above zero.
SELECT 'addMeasure3d_offset_gap', ST_NumGeometries(ST_LocateAlong(ST_3DAddMeasure(
    'MULTILINESTRING Z ((0 0 0,1 1 0),(10 0 0,14 1 1))',-999999,3000001),1));

-- Reordering different lengths leaves the same exact balance.
WITH route AS (
    SELECT 'MULTILINESTRING Z ((103 3 7,102 2 6,101 1 0,100 0 0),
                               (3 3 7,2 2 1,1 1 1,0 0 0))'::geometry AS g
)
SELECT 'addMeasure3d_reordered_gap',
       ST_NumGeometries(ST_LocateAlong(ST_3DAddMeasure(g,1,-1),0)),
       ST_NumGeometries(ST_LocateAlong(ST_3DAddMeasure(
           ST_Collect(ST_Reverse(ST_GeometryN(g,2)),ST_Reverse(ST_GeometryN(g,1))),-1,1),0))
FROM route;

-- An adjacent real signed measure must not collapse into the zero bucket.
WITH route AS (
    SELECT ST_Collect(ST_MakeLine(ST_MakePoint(0,0,0),ST_MakePoint(1,1,0)),
                      ST_MakeLine(ST_MakePoint(10,0,0),ST_MakePoint(11,1,power(2::float8,-52)))) AS g
), measured AS (
    SELECT ST_3DAddMeasure(g,-1,1) AS forward,
           ST_3DAddMeasure(ST_Collect(ST_Reverse(ST_GeometryN(g,2)),
                                      ST_Reverse(ST_GeometryN(g,1))),1,-1) AS backward
    FROM route
)
SELECT 'addMeasure3d_nonzero_gap',
       ST_M(ST_EndPoint(ST_GeometryN(forward,1))) = -power(2::float8,-107),
       ST_M(ST_EndPoint(ST_GeometryN(backward,1))) = -power(2::float8,-107),
       ST_NumGeometries(ST_LocateAlong(forward,0))
FROM measured;

WITH scale AS (SELECT '5e-324'::float8 AS s), route AS (
    SELECT ST_Collect(ST_MakeLine(ST_MakePoint(0,0,0),ST_MakePoint(s,s,0)),
                      ST_MakeLine(ST_MakePoint(10*s,0,0),ST_MakePoint(14*s,s,s))) AS g
    FROM scale
)
SELECT 'addMeasure3d_subnormal_gap',
       ST_NumGeometries(ST_LocateAlong(ST_3DAddMeasure(g,-1,3),0))
FROM route;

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
select 'locate_between_empty_point', ST_AsText(ST_LocateBetween('POINT M EMPTY'::geometry, -1e300, 1e300));
select 'locate_between_empty_mpoint', ST_AsText(ST_LocateBetween('MULTIPOINT M (EMPTY)'::geometry, -1e300, 1e300));
select 'locate_between_elev_empty_point', ST_AsText(ST_LocateBetweenElevations('POINT Z EMPTY'::geometry, -1e300, 1e300));
select 'locate_between_elev_empty_mpoint', ST_AsText(ST_LocateBetweenElevations('MULTIPOINT Z (EMPTY)'::geometry, -1e300, 1e300));
select 'line_locate_point_empty_point', ST_LineLocatePoint('LINESTRING(0 0, 10 0)'::geometry, 'POINT EMPTY'::geometry) IS NULL;
select 'line_locate_point_empty_line', ST_LineLocatePoint('LINESTRING EMPTY'::geometry, 'POINT(5 0)'::geometry) IS NULL;

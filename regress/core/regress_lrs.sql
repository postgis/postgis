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

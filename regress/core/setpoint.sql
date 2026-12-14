-- Repeat all tests with new function names.
--  Out of range indexes
SELECT ST_SetPoint('LINESTRING(0 0, 1 1, 2 2)', 3, 'POINT(9 9)');
SELECT ST_asewkt(ST_SetPoint('LINESTRING(0 0, 1 1, 2 2)', -1, 'POINT(9 9)'));
SELECT ST_SetPoint('LINESTRING(0 0, 1 1, 2 2)', -10, 'POINT(9 9)');

--  Invalid inputs
SELECT ST_SetPoint('MULTIPOINT(0 0, 1 1, 2 2)', 3, 'POINT(9 9)');
SELECT ST_SetPoint('LINESTRING(0 0, 1 1, 2 2)', -1, 'MULTIPOINT(9 9, 0 0)');

-- Replacing 3dz line with 3dm point
SELECT ST_asewkt(ST_SetPoint('LINESTRING(-1 -1 -1, 1 1 1, 2 2 2)', 0, 'POINT(90 91 92)'));

-- Replacing 3dm line with 3dz point
SELECT ST_asewkt(ST_SetPoint('LINESTRINGM(0 0 0, 1 1 1, 2 2 2)', 1, 'POINTM(90 91 92)'));

-- Replacing 3dm line with 4d point
SELECT ST_asewkt(ST_SetPoint('LINESTRINGM(0 0 0, 1 1 1, 2 2 2)', 2, 'POINT(90 91 92 93)'));

-- Replacing 3dz line with 4d point
SELECT ST_asewkt(ST_SetPoint('LINESTRING(0 0 0, 1 1 1, 2 2 2)', 1, 'POINT(90 91 92 93)'));

-- Replacing 4d line with 2d/3dm/3dz/4d point
SELECT ST_asewkt(ST_SetPoint('LINESTRING(0 0 0 0, 1 1 1 1, 2 2 2 2, 4 4 4 4)', 3, 'POINT(90 91)'));
SELECT ST_asewkt(ST_SetPoint('LINESTRING(0 0 0 0, 1 1 1 1, 2 2 2 2, 4 4 4 4)', 2, 'POINT(90 91 92)'));
SELECT ST_asewkt(ST_SetPoint('LINESTRING(0 0 0 0, 1 1 1 1, 2 2 2 2, 4 4 4 4)', 1, 'POINTM(90 91 92)'));
SELECT ST_asewkt(ST_SetPoint('LINESTRING(0 0 0 0, 1 1 1 1, 2 2 2 2, 4 4 4 4)', 0, 'POINT(90 91 92 93)'));

-- https://trac.osgeo.org/postgis/ticket/5319
SELECT '#5319', ST_AsHEXEWKB(ST_SetPoint('0102000020E610000005000000000000000000F07F000000000000F07F000000000000F07F000000000000F07F000000000000F07F000000000000F07F000000000000F07F000000000000F07F000000000000F07F000000000000F07F'::geometry, 1,ST_GeomFromText('POINT(0 0)',4326)  ), 'NDR') AS result;

-- https://trac.osgeo.org/postgis/ticket/5610 (NaN check)
SELECT '#5610', lower(ST_AsText(ST_SetPoint(
ST_Makeline(ARRAY[ST_MakePoint(1,2,'Nan'), ST_MakePoint(3,4,10), ST_MakePoint(5,6, 20)]),
2, ST_MakePoint(5,6, 'Nan')))) AS result;

-- #6154: edit control points without linearizing curved geometries.
SELECT '#6154.arc', ST_AsEWKT(geom), ST_YMax(geom)
FROM (SELECT ST_SetPoint('SRID=4326;CIRCULARSTRING(0 0,2 2,4 0)',
                         1, 'SRID=4326;POINT(2 4)') AS geom) AS edited;
SELECT '#6154.arc-zm', ST_AsText(ST_SetPoint(
  'CIRCULARSTRING ZM (0 0 1 2,2 2 3 4,4 0 5 6)', -1, 'POINT ZM (5 0 7 8)'));
WITH curve(geom) AS (VALUES
  ('COMPOUNDCURVE M ((0 0 1,1 0 2),CIRCULARSTRING M (1 0 2,2 1 3,3 0 4),(3 0 4,4 0 5))'::geometry))
SELECT '#6154.join', ST_AsText(ST_SetPoint(geom, 1, 'POINT M (1 -1 9)')),
  ST_SetPoint(geom, 1, 'POINT M (1 -1 9)') = ST_SetPoint(geom, 2, 'POINT M (1 -1 9)'),
  ST_AsText(ST_SetPoint(geom, -3, 'POINT M (3 -1 10)')),
  ST_AsText(ST_SetPoint(geom, -1, 'POINT M (5 0 11)'))
FROM curve;
SELECT '#6154.line', ST_AsText(ST_SetPoint('LINESTRING(0 0,1 1,2 2)', -2, 'POINT(4 5)'));
SELECT '#6154.empty-arc', ST_SetPoint('CIRCULARSTRING EMPTY', 0, 'POINT(1 1)');
SELECT '#6154.empty-compound', ST_SetPoint('COMPOUNDCURVE EMPTY', -1, 'POINT(1 1)');
SELECT '#6154.range-positive', ST_SetPoint('CIRCULARSTRING(0 0,1 1,2 0)', 3, 'POINT(1 1)');
SELECT '#6154.range-negative', ST_SetPoint('COMPOUNDCURVE((0 0,1 0),CIRCULARSTRING(1 0,2 1,3 0))',
                                          -6, 'POINT(1 1)');
-- An implicit clamped knot vector shares the evaluated start with the line.
SELECT '#6154.nurbs-neighbor', ST_AsEWKB(ST_SetPoint(
  'COMPOUNDCURVE((0 0,1 0),NURBSCURVE(2,(1 0,2 1,3 0)))', 1, 'POINT(1 -1)')) = ST_AsEWKB(
  'COMPOUNDCURVE((0 0,1 -1),NURBSCURVE(2,(1 -1,2 1,3 0)))'::geometry);

WITH edits(name, geom, control) AS (VALUES
    ('#6154.arc-box-zm', 'CIRCULARSTRING ZM (0 0 0 0,2 2 0 0,4 0 0 0)'::geometry,
     'POINT ZM (2 2 100 200)'::geometry),
    ('#6154.compound-box-zm',
     'COMPOUNDCURVE ZM (CIRCULARSTRING ZM (0 0 0 0,2 2 0 0,4 0 0 0),(4 0 0 0,5 0 0 0))'::geometry,
     'POINT ZM (2 2 100 200)'::geometry),
    ('#6154.arc-box-collinear', 'CIRCULARSTRING ZM (0 0 0 0,2 2 0 0,4 0 0 0)'::geometry,
     'POINT ZM (2 0 -100 -200)'::geometry))
SELECT name, ST_XMax(edited), ST_ZMin(edited), ST_ZMax(edited), edited &&& control
FROM edits CROSS JOIN LATERAL ST_SetPoint(geom, 1, control) AS edited
ORDER BY name;

-- Editing a nearly closed arc must preserve the small gap at its endpoints.
-- The result must use the same index keys as the curve constructed directly.
WITH curves(edited, expected) AS (VALUES
  (ST_SetPoint('CIRCULARSTRING(0 0,1 1,1e-9 1e-10)', 1, 'POINT(2 0)'),
   'CIRCULARSTRING(0 0,2 0,1e-9 1e-10)'::geometry),
  (ST_SetPoint('CIRCULARSTRING(-1000000 0,0 1,1000000 0)', 1, 'POINT(0 0.001)'),
   'CIRCULARSTRING(-1000000 0,0 0.001,1000000 0)'::geometry),
  (ST_SetPoint('CIRCULARSTRING(0 0,2 1,4 0)', 1, 'POINT(8 0)'),
   'CIRCULARSTRING(0 0,8 0,4 0)'::geometry))
SELECT '#6154.keys', bool_and(ST_AsEWKB(edited) = ST_AsEWKB(expected)),
       bool_and(edited ~= expected),
       bool_and((edited < probe) = (expected < probe))
FROM curves CROSS JOIN (VALUES (ST_Point(0, 0)), (ST_Point(1, -2))) AS t(probe);

-- The unclamped NURBS endpoints are (1, 0) and (3, 0), between control points.
WITH joins(name, geom, position, endpoint) AS (VALUES
    ('#6154.nurbs-next', 'COMPOUNDCURVE((-1 0,1 0),NURBSCURVE(2,(0 0,2 0,4 0),(1,1,1),(0,1,2,3,4,5)))'::geometry,
     1, 'POINT(1 0)'::geometry),
    ('#6154.nurbs-prev', 'COMPOUNDCURVE(NURBSCURVE(2,(0 0,2 0,4 0),(1,1,1),(0,1,2,3,4,5)),(3 0,5 0))'::geometry,
     3, 'POINT(3 0)'::geometry))
SELECT name, ST_SetPoint(geom, position, endpoint) = geom
FROM joins ORDER BY name;

SELECT '#6154.nan-join', ST_SetPoint(
    'COMPOUNDCURVE((0 0,1 0),CIRCULARSTRING(1 0,2 1,3 0))', 1, 'POINT(NaN 0)');
SELECT '#6154.infinite-z-join', ST_SetPoint(
    'COMPOUNDCURVE Z ((0 0 1,1 0 2),CIRCULARSTRING Z (1 0 2,2 1 3,3 0 4))', 2,
    ST_MakePoint(1, 0, 'Infinity'::float8));

-- Verify both copies of each clamped join and the stored knots and weights.
WITH fixture(g, start_edit, end_edit) AS (VALUES (
  'SRID=3857;COMPOUNDCURVE Z ((0 0 0,1 0 1),NURBSCURVE Z (2,(1 0 1,2 1 2,3 0 3),(2,4,1),(0,0,0,1,1,1)),(3 0 3,4 0 4))'::geometry,
  'SRID=3857;COMPOUNDCURVE Z ((0 0 0,1 -1 5),NURBSCURVE Z (2,(1 -1 5,2 1 2,3 0 3),(2,4,1),(0,0,0,1,1,1)),(3 0 3,4 0 4))'::geometry,
  'SRID=3857;COMPOUNDCURVE Z ((0 0 0,1 0 1),NURBSCURVE Z (2,(1 0 1,2 1 2,3 -1 6),(2,4,1),(0,0,0,1,1,1)),(3 -1 6,4 0 4))'::geometry))
SELECT '#6154.nurbs-clamped',
  ST_AsEWKB(ST_SetPoint(g, 1, 'POINT Z (1 -1 5)')) = ST_AsEWKB(start_edit),
  ST_AsEWKB(ST_SetPoint(g, 2, 'POINT Z (1 -1 5)')) = ST_AsEWKB(start_edit),
  ST_AsEWKB(ST_SetPoint(g, -3, 'POINT Z (3 -1 6)')) = ST_AsEWKB(end_edit),
  ST_AsEWKB(ST_SetPoint(g, -2, 'POINT Z (3 -1 6)')) = ST_AsEWKB(end_edit)
FROM fixture;

-- Weighting must not round a clamped endpoint away from the shared vertex.
WITH fixture(g, start_edit, end_edit) AS (VALUES (
  'COMPOUNDCURVE((99999 0,100000 0),NURBSCURVE(2,(100000 0,100001 1,100002 0),(3,1,3),(0,0,0,1,1,1)),(100002 0,100003 0))'::geometry,
  'COMPOUNDCURVE((99999 0,100000.1 0),NURBSCURVE(2,(100000.1 0,100001 1,100002 0),(3,1,3),(0,0,0,1,1,1)),(100002 0,100003 0))'::geometry,
  'COMPOUNDCURVE((99999 0,100000 0),NURBSCURVE(2,(100000 0,100001 1,100002.1 0),(3,1,3),(0,0,0,1,1,1)),(100002.1 0,100003 0))'::geometry))
SELECT '#6154.nurbs-weighted-join',
  ST_AsEWKB(ST_SetPoint(g, 1, 'POINT(100000.1 0)')) = ST_AsEWKB(start_edit),
  ST_AsEWKB(ST_SetPoint(g, 2, 'POINT(100000.1 0)')) = ST_AsEWKB(start_edit),
  ST_AsEWKB(ST_SetPoint(g, -3, 'POINT(100002.1 0)')) = ST_AsEWKB(end_edit),
  ST_AsEWKB(ST_SetPoint(g, -2, 'POINT(100002.1 0)')) = ST_AsEWKB(end_edit)
FROM fixture;

WITH fixture(g, expected) AS (VALUES (
  'COMPOUNDCURVE((0 0,1 0),NURBSCURVE(2,(1 0,2 1,3 0),(2,4,1),(0,0,0,1,1,1)),(3 0,4 0))'::geometry,
  'COMPOUNDCURVE((0 0,1 0),NURBSCURVE(2,(1 0,2 9,3 0),(2,4,1),(0,0,0,1,1,1)),(3 0,4 0))'::geometry))
SELECT '#6154.nurbs-control', ST_AsText(ST_PointN(edited, 4)), ST_AsEWKB(edited) = ST_AsEWKB(expected)
FROM fixture CROSS JOIN LATERAL ST_SetPoint(g, 3, 'POINT(2 9)') AS edited;

-- One extra start knot makes the leading control point unrelated to the join.
WITH fixture(g, expected) AS (VALUES (
  'COMPOUNDCURVE((-1 0,2 0),NURBSCURVE(2,(0 0,2 0,4 0,6 0),(1,1,1,1),(0,0,0,0,1,1,1)),(6 0,7 0))'::geometry,
  'COMPOUNDCURVE((-1 0,2 0),NURBSCURVE(2,(0 9,2 0,4 0,6 0),(1,1,1,1),(0,0,0,0,1,1,1)),(6 0,7 0))'::geometry))
SELECT '#6154.nurbs-zero-span', ST_AsText(ST_PointN(edited, 3)), ST_AsEWKB(edited) = ST_AsEWKB(expected)
FROM fixture CROSS JOIN LATERAL ST_SetPoint(g, 2, 'POINT(0 9)') AS edited;

-- An unclamped control point can change the evaluated endpoint of its component.
SELECT ST_SetPoint(
  'COMPOUNDCURVE((-1 0,1 0),NURBSCURVE(2,(0 0,2 0,4 0),(1,1,1),(0,1,2,3,4,5)),(3 0,5 0))',
  3, 'POINT(2 9)');
SELECT ST_SetPoint(
  'COMPOUNDCURVE((-1 0,1 0),NURBSCURVE(2,(0 0,2 0,4 0),(1,1,1),(0,1,2,3,4,5)),(3 0,5 0))',
  1, 'POINT(1 9)');

SELECT ST_SetPoint('CIRCULARSTRING(0 0,1 1,2 0)', 1, 'POINT EMPTY');
SELECT ST_SetPoint('COMPOUNDCURVE((0 0,1 0),NURBSCURVE(2,(1 0,2 1,3 0)))', 3, 'POINT(NaN 1)');

-- Repeat all tests with the new function names.
-- postgis-users/2006-July/012764.html
SELECT ST_SRID(ST_Collect('SRID=32749;POINT(0 0)', 'SRID=32749;POINT(1 1)'));

SELECT ST_Collect('SRID=32749;POINT(0 0)', 'SRID=32740;POINT(1 1)');

SELECT '#534-1', ST_AsText(ST_AddGeometry('MULTIPOINT((0 0),(1 1))', 'POINT(2 2)'));
SELECT '#534-2', ST_AsText(ST_AddGeometry('MULTIPOLYGON(((0 0,0 1,1 1,0 0)))', 'POLYGON((2 2,2 3,3 3,2 2))'));
SELECT '#534-3', ST_AsText(ST_AddGeometry('MULTIPOINT((0 0),(1 1))', 'LINESTRING(2 2,3 3)'));
SELECT '#534-4', ST_AsEWKT(ST_AddGeometry('SRID=4326;MULTIPOINTZ((0 0 1),(1 1 2))', 'SRID=4326;POINTZ(2 2 3)'));
SELECT '#534-5', ST_AsText(ST_AddGeometry('GEOMETRYCOLLECTION(MULTIPOINT((0 0),(1 1)))', 'POINT(2 2)'));
SELECT '#534-6', ST_AddGeometry('POINT(0 0)', 'POINT(1 1)');
SELECT '#534-7', ST_AddGeometry('SRID=32749;MULTIPOINT((0 0))', 'SRID=32740;POINT(1 1)');
SELECT '#534-8', ST_AddGeometry('MULTIPOINTZ((0 0 1))', 'POINT(1 1)');
SELECT '#534-9', ST_AsText(ST_AddGeometry('COMPOUNDCURVE((0 0,1 1))', 'LINESTRING(1 1,2 2)'));
SELECT '#534-10', ST_AsText(ST_AddGeometry('COMPOUNDCURVE((0 0,1 1))', 'LINESTRING(5 5,6 6)'));
SELECT '#534-11', ST_AsText(ST_AddGeometry('CURVEPOLYGON((0 0,1 0,1 1,0 0))', 'LINESTRING(0.2 0.2,0.3 0.2,0.2 0.3,0.2 0.2)'));
SELECT '#534-12', ST_AsText(ST_AddGeometry('CURVEPOLYGON((0 0,1 0,1 1,0 0))', 'LINESTRING(2 2,3 3)'));
SELECT '#534-13', ST_AsText(ST_AddGeometry('CURVEPOLYGON((0 0,1 0,1 1,0 0))', 'LINESTRING(2 2,3 3,2 2)'));
SELECT '#534-14', ST_AsText(ST_AddGeometry('CURVEPOLYGON((0 0,1 0,1 1,0 0))', 'LINESTRING(2 2,2 2)'));
SELECT '#534-15', ST_AsText(ST_AddGeometry('COMPOUNDCURVE EMPTY', 'LINESTRING EMPTY'));
SELECT '#534-16', ST_AddGeometry(NULL, 'POINT(1 1)') IS NULL, ST_AddGeometry('MULTIPOINT((0 0))', NULL) IS NULL;
SELECT '#534-17', ST_AsText(ST_AddGeometry('MULTILINESTRING((0 0,1 1))', 'LINESTRING(2 2,3 3)'));
SELECT '#534-18', ST_AsEWKT(ST_AddGeometry('MULTIPOINTM((0 0 1))', 'POINTM(1 1 2)'));
SELECT '#534-19', ST_AddGeometry('MULTIPOINTM((0 0 1))', 'POINT(1 1)');
SELECT '#534-20', ST_AsText(ST_AddGeometry('MULTIPOINT EMPTY', 'POINT(1 1)'));
SELECT '#534-21', ST_XMax(postgis_getbbox(ST_AddGeometry('MULTIPOINT((0 0),(1 1))', 'POINT(5 7)'))) >= 5, postgis_getbbox(ST_AddGeometry('MULTIPOINT((0 0),(1 1))', 'POINT(5 7)'));
SELECT '#534-22', ST_AsEWKT(ST_AddGeometry('TIN Z (((0 0 0,0 1 0,1 0 0,0 0 0)))', 'TRIANGLE Z EMPTY'));
SELECT '#534-23', ST_AsText(ST_AddGeometry('POLYHEDRALSURFACE(((0 0 0,0 1 0,1 0 0,0 0 0)))', 'POLYGON Z EMPTY'));
SELECT '#534-24', ST_AsText(ST_AddGeometry('TIN(((0 0,0 1,1 0,0 0)))', 'TRIANGLE((1 0,1 1,0 1,1 0))'));
SELECT '#534-25', ST_AsText(ST_AddGeometry('POLYHEDRALSURFACE(((0 0 0,0 1 0,1 0 0,0 0 0)))', 'POLYGONZ((0 0 1,0 1 1,1 0 1,0 0 1))'));

select ST_asewkt(ST_makeline('SRID=3;POINT(0 0)', 'SRID=3;POINT(1 1)'));
select ST_makeline('POINT(0 0)', 'SRID=3;POINT(1 1)');

select 'ST_MakeLine1', ST_AsText(ST_MakeLine(
 'POINT(0 0)'::geometry,
 'LINESTRING(1 1, 10 0)'::geometry
));

-- postgis-devel/2016-February/025634.html for repeated point background
select 'ST_MakeLine_agg1', ST_AsText(ST_MakeLine(g)) from (
 values ('POINT(0 0)'),
        ('LINESTRING(1 1, 10 0)'),
        ('LINESTRING(10 0, 20 20)'),
        ('POINT(40 4)'),
        ('POINT(40 4)'),
        ('POINT(40 5)'),
        ('MULTIPOINT(40 5, 40 6, 40 6, 40 7)'),
        ('LINESTRING(40 7, 40 8)')
) as foo(g);

select 'ST_MakeLine_agg2', ST_AsText(ST_MakeLine(g)) from (
 values ('POINT(0 0)'),
        ('LINESTRING(0 0, 1 0)'),
        ('POINT(1 0)')
) as foo(g);

SELECT 'ST_MakeCurveLine1', ST_AsText(ST_MakeCurveLine(
  ST_MakePoint(1, 2), ST_MakePoint(3, 4), ST_MakePoint(5, 6)));

SELECT 'ST_MakeCurveLine2', ST_AsText(ST_MakeCurveLine(ARRAY[
  ST_MakePoint(1, 2), ST_MakePoint(3, 4), ST_MakePoint(5, 6),
  ST_MakePoint(7, 8), ST_MakePoint(9, 10)]));

SELECT 'ST_MakeCurveLineZM', ST_AsEWKT(ST_MakeCurveLine(ARRAY[
  'POINT ZM (0 0 1 5)'::geometry,
  'POINT ZM (1 1 2 6)'::geometry,
  'POINT ZM (2 0 3 7)'::geometry]));

SELECT 'ST_MakeCurveLineMixedZM', ST_AsEWKT(ST_MakeCurveLine(ARRAY[
  'POINT Z (0 0 1)'::geometry,
  'POINT M (1 1 7)'::geometry,
  'POINT (2 0)'::geometry]));

SELECT 'ST_MakeCurveLineNullArray', ST_MakeCurveLine(ARRAY[NULL]::geometry[]) IS NULL;
SELECT 'ST_MakeCurveLineNullArg', ST_MakeCurveLine('POINT(0 0)'::geometry, NULL::geometry, 'POINT(2 0)'::geometry) IS NULL;
SELECT 'ST_MakeCurveLineSkipNullSRID', ST_AsEWKT(ST_MakeCurveLine(ARRAY[
  NULL, 'SRID=4326;POINT(0 0)'::geometry, 'SRID=4326;POINT(1 1)'::geometry,
  NULL, 'SRID=4326;POINT(2 0)'::geometry]));
SELECT ST_MakeCurveLine(ARRAY['POINT(0 0)'::geometry, 'POINT(1 1)'::geometry]);
SELECT ST_MakeCurveLine(ARRAY[
  'POINT(0 0)'::geometry, 'POINT(1 1)'::geometry,
  'POINT(2 0)'::geometry, 'POINT(3 1)'::geometry]);
SELECT ST_MakeCurveLine(ARRAY['POINT(0 0)'::geometry, 'LINESTRING(1 1, 2 2)'::geometry, 'POINT(3 3)'::geometry]);
SELECT ST_MakeCurveLine(ARRAY['POINT EMPTY'::geometry, 'POINT(1 1)'::geometry, 'POINT(2 0)'::geometry]);
SELECT ST_MakeCurveLine(ARRAY['POINT(0 0)'::geometry, 'SRID=3;POINT(1 1)'::geometry, 'POINT(2 0)'::geometry]);

SELECT 'ST_MakeCompoundCurve1', ST_AsText(ST_MakeCompoundCurve(ARRAY[
  'CIRCULARSTRING(0 0,2 0,2 1,2 3,4 3)'::geometry,
  'LINESTRING(4 3,4 5,1 4,0 0)'::geometry]));

SELECT 'ST_MakeCompoundCurveNurbs', ST_AsText(ST_MakeCompoundCurve(ARRAY[
  'LINESTRING(0 0,1 1)'::geometry,
  'NURBSCURVE(2, (1 1, 2 3, 4 1))'::geometry]));

SELECT 'ST_MakeCompoundCurveEmptyArray', ST_MakeCompoundCurve(ARRAY[]::geometry[]) IS NULL;
SELECT 'ST_MakeCompoundCurveSingleNulls', ST_AsEWKT(ST_MakeCompoundCurve(ARRAY[
  NULL, 'SRID=4326;LINESTRING(0 0,1 1)'::geometry, NULL]));
SELECT 'ST_MakeCompoundCurveZ', ST_AsEWKT(ST_MakeCompoundCurve(ARRAY[
  'LINESTRING Z (0 0 0,1 1 2)'::geometry,
  'CIRCULARSTRING Z (1 1 2,2 2 3,3 1 2)'::geometry]));
SELECT ST_MakeCompoundCurve(ARRAY[
  'LINESTRING(0 0,1 1)'::geometry,
  'LINESTRING(2 2,3 3)'::geometry]);
SELECT ST_MakeCompoundCurve(ARRAY[
  'LINESTRING Z (0 0 0,1 1 0)'::geometry,
  'LINESTRING M (1 1 0,2 2 0)'::geometry]);
SELECT ST_MakeCompoundCurve(ARRAY[
  'LINESTRING Z (0 0 0,1 1 0)'::geometry,
  'LINESTRING Z (1 1 1,2 2 0)'::geometry]);
SELECT ST_MakeCompoundCurve(ARRAY[
  'LINESTRING(0 0,1 1)'::geometry,
  'SRID=3;LINESTRING(1 1,2 2)'::geometry]);
SELECT ST_MakeCompoundCurve(ARRAY['POINT(0 0)'::geometry]);
SELECT ST_MakeCompoundCurve(ARRAY['LINESTRING EMPTY'::geometry, 'LINESTRING(0 0,1 1)'::geometry]);
SELECT ST_MakeCompoundCurve(ARRAY[
  'COMPOUNDCURVE((0 0,1 1),(1 1,2 2))'::geometry]);

SELECT 'ST_MakePolygonConstructedCurves', ST_GeometryType(ST_MakePolygon(
  ST_MakeCompoundCurve(ARRAY[
    ST_MakeCurveLine(ST_MakePoint(0, 0), ST_MakePoint(2, -2), ST_MakePoint(4, 0)),
    'LINESTRING(4 0,4 4,0 4,0 0)'::geometry]),
  ARRAY[ST_MakeCurveLine(ARRAY[
    ST_MakePoint(1, 1), ST_MakePoint(2, 0), ST_MakePoint(3, 1),
    ST_MakePoint(2, 2), ST_MakePoint(1, 1)])]));

-- postgis-users/2006-July/012788.html
select ST_makebox2d('SRID=3;POINT(0 0)', 'SRID=3;POINT(1 1)');
select ST_makebox2d('POINT(0 0)', 'SRID=3;POINT(1 1)');

select ST_3DMakeBox('SRID=3;POINT(0 0)', 'SRID=3;POINT(1 1)');
select ST_3DMakeBox('POINT(0 0)', 'SRID=3;POINT(1 1)');

SELECT 'ST_MakeLine2', ST_AsText(ST_MakeLine(geom))
FROM (
  VALUES
  ('LINESTRING(0 0, 1 1)'),
  ('MULTILINESTRING((1 1, 2 2), (2 2, 3 3))'),
  ('MULTILINESTRING(EMPTY, (4 4, 5 5))')
  ) AS geoms(geom);

SELECT 'ST_MakePolygonLine', ST_AsText(ST_MakePolygon(
  'LINESTRING(0 0, 4 0, 4 4, 0 4, 0 0)'::geometry));

SELECT 'ST_MakePolygonCurveShell', ST_AsText(ST_MakePolygon(
  'CIRCULARSTRING(0 0, 1 1, 2 0, 1 -1, 0 0)'::geometry));

SELECT 'ST_MakePolygonCurveHole', ST_AsText(ST_MakePolygon(
  'LINESTRING(0 0, 4 0, 4 4, 0 4, 0 0)'::geometry,
  ARRAY['CIRCULARSTRING(1 1, 2 2, 3 1, 2 0, 1 1)'::geometry]));

SELECT 'ST_MakePolygonNurbsShell', ST_AsText(ST_MakePolygon(
  'NURBSCURVE(2, (0 0, 5 10, 10 0, 5 -10, 0 0))'::geometry));

SELECT 'ST_MakePolygonNurbsHole', ST_AsText(ST_MakePolygon(
  'LINESTRING(0 0, 4 0, 4 4, 0 4, 0 0)'::geometry,
  ARRAY['NURBSCURVE(2, (1 1, 2 2, 3 1, 2 0, 1 1))'::geometry]));

SELECT ST_MakePolygon('CIRCULARSTRING(0 0, 1 1, 2 0)'::geometry);

SELECT ST_MakePolygon(
  'CIRCULARSTRING Z (0 0 0, 1 1 0, 2 0 0, 1 -1 0, 0 0 0)'::geometry,
  ARRAY['CIRCULARSTRING M (1 1 7, 2 2 7, 3 1 7, 2 0 7, 1 1 7)'::geometry]);

SELECT ST_MakePolygon(
  'CIRCULARSTRING M (0 0 0, 1 1 0, 2 0 0, 1 -1 0, 0 0 0)'::geometry,
  ARRAY['CIRCULARSTRING Z (1 1 7, 2 2 7, 3 1 7, 2 0 7, 1 1 7)'::geometry]);

-- Ordered, empty, all-NULL, zero-row, and toasted aggregate inputs for ST_Collect / ST_MakeLine
SELECT 'agg_zero',
  ST_Collect(g) IS NULL,
  ST_MakeLine(g) IS NULL
FROM (SELECT NULL::geometry AS g WHERE false) q;

SELECT 'agg_all_null',
  ST_Collect(g) IS NULL,
  ST_MakeLine(g) IS NULL
FROM (VALUES (NULL::geometry), (NULL::geometry)) q(g);

SELECT 'agg_mixed_ordered',
  ST_AsEWKT(ST_Collect(g ORDER BY id)),
  ST_AsEWKT(ST_MakeLine(g ORDER BY id))
FROM (VALUES
  (3, 'SRID=4326;POINT(2 3)'::geometry),
  (1, 'SRID=4326;POINT(0 1)'::geometry),
  (2, NULL::geometry),
  (4, 'SRID=4326;POINT EMPTY'::geometry)
) AS q(id, g);

CREATE TEMP TABLE ctors_toasted (id int, g geometry);
ALTER TABLE ctors_toasted ALTER COLUMN g SET STORAGE EXTERNAL;
INSERT INTO ctors_toasted
SELECT i, ST_MakeLine(ST_MakePoint(i, j) ORDER BY j)
FROM generate_series(1, 3) i, generate_series(1, 300) j
GROUP BY i;

SELECT 'agg_toasted',
  ST_NumGeometries(ST_Collect(g ORDER BY id)),
  ST_NPoints(ST_Collect(g ORDER BY id)),
  ST_NPoints(ST_MakeLine(g ORDER BY id))
FROM ctors_toasted;

DROP TABLE ctors_toasted;

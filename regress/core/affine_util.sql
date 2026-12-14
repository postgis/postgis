-- Affine values use the same coefficient order as ST_Affine. Composition
-- applies the inner transform first; the builders append after the input map.
SELECT 'six coefficient constructor', ST_AsText(ST_Affine('POINT(1 2)'::geometry,
  ST_MakeAffine(2, 0, 0, 3, 5, 7)));
SELECT 'twelve coefficient constructor', ST_AsText(ST_Affine(
  'POINT(1 2 3)'::geometry,
  ST_MakeAffine(1, 2, 0, 3, 4, 0, 5, 6, 1, 7, 8, 9)));
SELECT 'compose outer after inner', ST_AsText(ST_Affine('POINT(1 2)'::geometry,
  ST_AffineCompose(ST_MakeAffine(1, 0, 0, 1, 10, 0),
                   ST_MakeAffine(2, 0, 0, 2, 0, 0))));
SELECT 'noncommuting round trip', ST_AsText(ST_Affine(
  ST_Affine('POINT(2 3)'::geometry,
    ST_AffineCompose(ST_MakeAffine(2, 0, 0, 3, 0, 0),
                     ST_MakeAffine(1, 0, 0, 1, 5, 7))),
  ST_AffineInvert(ST_AffineCompose(ST_MakeAffine(2, 0, 0, 3, 0, 0),
                                   ST_MakeAffine(1, 0, 0, 1, 5, 7)))));
SELECT 'translate appends', ST_AsText(ST_Affine('POINT(1 2)'::geometry,
  ST_AffineTranslate(ST_MakeAffine(2, 0, 0, 3, 5, 7), 'POINT(11 13)'::geometry)));
SELECT 'scale appends', ST_AsText(ST_Affine('POINT(1 2)'::geometry,
  ST_AffineScale(ST_MakeAffine(1, 0, 0, 1, 10, 20), 'POINT(2 3)'::geometry)));
SELECT 'shear', ST_AsText(ST_Affine('POINT(1 2)'::geometry,
  ST_MakeAffine(1, 1, 0, 0, 1, 0, 0, 0, 1, 10, 20, 0)));
SELECT 'rotation', ST_AsText(ST_SnapToGrid(ST_Affine('POINT(1 0)'::geometry,
  ST_AffineRotate(ST_MakeAffine(1, 0, 0, 1, 0, 0), pi()/2)), 0.001));
SELECT 'fit point pair translation', ST_AsText(ST_Affine('POINT(3 4)'::geometry,
  ST_AffineCalculate('POINT(1 2)'::geometry, 'POINT(10 20)'::geometry)));
SELECT 'fit two line controls', ST_AsText(ST_Affine('POINT(3 4)'::geometry,
  ST_AffineCalculate('LINESTRING(0 0, 1 0)'::geometry,
                     'LINESTRING(10 20, 10 22)'::geometry)));
SELECT 'fit three line controls', ST_AsText(ST_Affine('POINT(2 3)'::geometry,
  ST_AffineCalculate('LINESTRING(0 0, 1 0, 0 1)'::geometry,
                     'LINESTRING(5 7, 7 7, 5 10)'::geometry)));

SELECT '3D affine inverse preserves M and SRID', ST_AsEWKT(ST_Affine(
  ST_Affine('SRID=4326;POINT ZM(1 2 3 99)'::geometry,
    ST_AffineCompose(
      ST_MakeAffine(1, 1, 0, 0, 1, 0, 0, 0, 1, 10, 20, 30),
      ST_MakeAffine(1, 0, 0, 0, 1, 0, 0, 0, 1, 4, 5, 6))),
  ST_AffineInvert(ST_AffineCompose(
    ST_MakeAffine(1, 1, 0, 0, 1, 0, 0, 0, 1, 10, 20, 30),
    ST_MakeAffine(1, 0, 0, 0, 1, 0, 0, 0, 1, 4, 5, 6)))));

-- ERROR: Cannot invert a singular affine transform
SELECT ST_AffineInvert(ST_MakeAffine(1,0,0,0,0,0));
-- ERROR: Source controls must be non-collinear
SELECT ST_AffineCalculate('LINESTRING(0 0,1 0,2 0)'::geometry,
                          'LINESTRING(0 0,1 1,2 2)'::geometry);
-- ERROR: Source controls must be distinct
SELECT ST_AffineCalculate('LINESTRING(0 0,0 0)'::geometry,
                          'LINESTRING(1 1,2 2)'::geometry);
-- ERROR: Control geometries must have the same SRID
SELECT ST_AffineCalculate('POINT(0 0)'::geometry,
                          'SRID=4326;POINT(1 1)'::geometry);
SELECT ST_AffineCalculate('POINT EMPTY', 'POINT(1 2)');
SELECT ST_AffineCalculate('POINT Z(1 2 3)', 'POINT Z(4 5 6)');
SELECT ST_AffineCalculate('LINESTRING(0 0,1 1)', 'LINESTRING(0 0,1 1,2 3)');
SELECT 'fitted shear', ST_AsText(ST_Affine('POINT(1 1)',
  ST_AffineCalculate('LINESTRING(0 0,1 0,0 1)', 'LINESTRING(2 3,4 3,3 5)')));

-- The squared scale is outside the float8 range, but the inverse is not.
WITH scales(s) AS (VALUES (1e-200::float8), (1e200::float8)),
frames AS (
  SELECT s, ST_AffineInvert(ST_MakeAffine(s,0,0,s,0,0)) AS inv,
    ST_AffineCalculate(ST_MakeLine(ST_Point(0,0), ST_Point(s,0)),
                       ST_MakeLine(ST_Point(0,0), ST_Point(0,2*s))) AS fit
  FROM scales
)
SELECT 'extreme scales', count(*), bool_and(abs((inv).afac*s - 1) < 1e-14
  AND abs((inv).efac*s - 1) < 1e-14 AND (inv).ifac = 1
  AND ST_AsText(ST_Affine('POINT(1 0)', fit)) = 'POINT(0 2)')
FROM frames;
SELECT ST_AffineCalculate('POINT(0 0)', 'POINT(NaN 1)');
SELECT ST_AffineCalculate('LINESTRING(0 0,1 0)', 'LINESTRING(0 0,NaN 2)');
SELECT ST_AffineInvert(ST_MakeAffine(1,0,0,'Infinity',0,0));
SELECT ST_AffineInvert(ST_MakeAffine(1,2,2,4,0,0));

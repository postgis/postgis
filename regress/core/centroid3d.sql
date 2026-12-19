-- #1783. Existing centroid stays planar. M is interpolated along each segment.
SELECT 'legacy', ST_AsEWKT(ST_Centroid('LINESTRING ZM(0 0 0 0,2 4 6 8)'::geometry));
SELECT 'line', ST_AsEWKT(ST_3DCentroid('SRID=3857;LINESTRING ZM(0 0 0 0,2 4 6 8)'));
SELECT 'vertical', ST_AsText(ST_3DCentroid('LINESTRING ZM(0 0 0 0,0 0 6 6,8 0 6 20)'), 6);
SELECT 'm', ST_AsText(ST_3DCentroid('MULTIPOINT M((0 0 1),(4 6 9))'));
SELECT 'closed', ST_AsText(ST_3DCentroid('LINESTRING Z(0 0 0,0 3 0,4 0 0,0 0 0)'), 6);
SELECT 'degenerate', ST_AsText(ST_3DCentroid('LINESTRING Z(1 2 3,1 2 3)'));
SELECT 'collapsed polygon', ST_AsText(ST_3DCentroid('POLYGON Z((0 0 0,2 0 0,4 0 0,0 0 0))'));
SELECT 'collapsed vertical polygon', ST_AsText(ST_3DCentroid('POLYGON Z((0 0 0,0 0 2,0 0 4,0 0 0))'));
SELECT 'collapsed diagonal', ST_AsText(ST_3DCentroid('POLYGON Z((0 0 0,1 1 1,2 2 2,0 0 0))'));
SELECT 'collapsed point', ST_AsText(ST_3DCentroid('POLYGON Z((4 5 6,4 5 6,4 5 6,4 5 6))'));
SELECT 'collapsed XY', ST_AsText(ST_3DCentroid('POLYGON((0 0,2 0,4 0,0 0))'));
-- The first polygon contributes length only. Area takes precedence.
SELECT 'collapsed with surface', ST_AsText(ST_3DCentroid(
    'MULTIPOLYGON Z(((0 0 0,2 0 0,4 0 0,0 0 0)),((0 0 3,3 0 3,0 3 3,0 0 3)))'));
SELECT 'mixed', ST_AsText(ST_3DCentroid('GEOMETRYCOLLECTION Z(POINT(100 100 100),GEOMETRYCOLLECTION(LINESTRING(0 0 1,0 0 9)))'));
-- The vertical ring contributes length, alongside the line and above the point.
SELECT 'collapsed with line', ST_AsText(ST_3DCentroid(
    'GEOMETRYCOLLECTION Z(POLYGON((0 0 0,0 0 2,0 0 4,0 0 0)),LINESTRING(2 0 2,10 0 2),POINT(99 99 99))'));
-- Both triangles have area 45 in XYZ. In XY the vertical face would disappear.
SELECT 'vertical with tilted', ST_AsEWKT(ST_3DCentroid(
    'SRID=3857;TIN Z(((0 0 0,0 0 6,0 15 0,0 0 0)),((0 0 0,9 0 12,0 6 0,0 0 0)))'));
SELECT 'surface', ST_AsText(ST_3DCentroid('POLYGON Z((0 0 0,0 0 6,8 0 6,0 0 0))'), 6);
SELECT 'concave', ST_AsText(ST_3DCentroid('POLYGON Z((0 0 2,4 0 2,4 1 2,1 1 2,1 4 2,0 4 2,0 0 2))'), 6);
WITH p AS (SELECT 'POLYGON Z((0 0 0,6 0 0,6 6 6,0 6 6,0 0 0),(1 1 1,3 1 1,3 3 3,1 3 3,1 1 1))'::geometry AS g)
SELECT 'hole', ST_AsText(ST_3DCentroid(g), 6),
       ST_3DDWithin(ST_3DCentroid(g), ST_3DCentroid(ST_ForcePolygonCCW(g)), 1e-12) FROM p;
WITH p AS (
 SELECT 'POLYGON Z ((0 0 0,64 0 0,64 64 0,0 64 0,0 0 0),(16 16 0,16 48 0,32 48 0,32 16 0,16 16 0))'::geometry AS g
), offsets AS (
 SELECT 4503599627370496::float8 AS dx, -4503599627370496::float8 AS dy, 4503599627370496::float8 AS dz
), shifted AS (
 SELECT ST_Translate(g, dx, dy, dz) AS g,
        ST_Translate('POINT Z (33.142857142857146 32 0)'::geometry, dx, dy, dz) AS expected
 FROM p, offsets
)
SELECT 'large-offset hole', ST_3DDWithin(ST_3DCentroid(g), expected, 0) FROM shifted;
SELECT 'tin', ST_AsText(ST_3DCentroid('TIN Z(((0 0 0,3 0 0,0 3 0,0 0 0)),((0 0 0,0 3 0,0 0 6,0 0 0)))'),6);
SELECT 'polyhedral', ST_AsText(ST_3DCentroid('POLYHEDRALSURFACE Z(((0 0 0,0 2 0,2 2 0,2 0 0,0 0 0)),((0 0 0,2 0 0,2 0 2,0 0 2,0 0 0)))'),6);
SELECT 'empty', ST_IsEmpty(c), ST_Zmflag(c), ST_SRID(c) FROM
 (SELECT ST_3DCentroid('SRID=4326;POINT ZM EMPTY') c) AS q;
SELECT 'null', ST_3DCentroid(NULL) IS NULL;
-- Use the same approximation as ST_Centroid, keeping the Z coordinates.
WITH shapes(label, g) AS (VALUES
  ('arc', 'CIRCULARSTRING Z(0 0 5,1 1 7,2 0 5)'::geometry),
  ('chain', 'COMPOUNDCURVE Z(CIRCULARSTRING(0 0 0,1 1 2,2 0 0),(2 0 0,3 0 0))'),
  ('surface', 'CURVEPOLYGON Z(CIRCULARSTRING(0 0 5,1 1 5,2 0 5,1 -1 5,0 0 5))'),
  ('spline', 'NURBSCURVE Z(2, (0 0 1,5 10 2,10 0 3))')
)
SELECT label, ST_3DDWithin(ST_3DCentroid(g), ST_3DCentroid(ST_CurveToLine(g)), 1e-10)
FROM shapes ORDER BY label;
SELECT 'curved face', ST_3DDWithin(ST_3DCentroid(
    'CURVEPOLYGON Z(CIRCULARSTRING(0 0 5,1 1 5,2 0 5,1 -1 5,0 0 5))'), 'POINT Z(1 0 5)', 1e-10);
SELECT ST_3DCentroid('POLYGON M((0 0 0,1 0 1,0 1 2,0 0 0))');
SELECT ST_3DCentroid('POLYGON Z((0 0 0,6 0 0,6 6 6,0 6 0,0 0 0))');
SELECT ST_3DCentroid('POLYGON Z((0 0 0,6 0 0,6 6 0,0 6 0,0 0 0),(1 1 1,3 1 1,3 3 1,1 3 1,1 1 1))');
SELECT ST_3DCentroid('POLYGON Z((0 0 0,2 2 0,0 2 0,2 0 0,0 0 0))');
SELECT ST_3DCentroid(ST_MakePolygon('LINESTRING Z(0 0 0,1 0 0,1 0 5,0 0 3)'::geometry));
SELECT ST_3DCentroid(ST_Translate('POLYGON Z((0 0 0,64 0 0,64 64 0,0 64 1,0 0 0))',4503599627370496,-4503599627370496,4503599627370496));
SELECT ST_3DCentroid('LINESTRING Z(0 0 0,1 1 NaN)');

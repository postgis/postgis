-- A medoid minimizes the sum of distances to the other members.
SELECT 'null input', ST_GeometricMedoid(NULL) IS NULL;
SELECT 'empty collection', ST_GeometricMedoid('GEOMETRYCOLLECTION EMPTY') IS NULL;
SELECT 'empty members ignored', ST_AsText(ST_GeometricMedoid('GEOMETRYCOLLECTION(POINT EMPTY,POINT(4 5))'));

SELECT 'minimum sum', ST_AsText(ST_GeometricMedoid('MULTIPOINT(0 0,2 0,10 0)'));
SELECT 'all empty', ST_GeometricMedoid('GEOMETRYCOLLECTION(POINT EMPTY, LINESTRING EMPTY)') IS NULL;
SELECT 'atomic', ST_AsEWKT(ST_GeometricMedoid('SRID=4326;POINT M(1 2 3)'));
SELECT 'nested', ST_AsText(ST_GeometricMedoid('GEOMETRYCOLLECTION(MULTIPOINT(2 0,8 0),POINT(0 0),POINT(10 0))'));

-- Equal totals select the first member in collection order.
SELECT 'tie order', ST_AsText(ST_GeometricMedoid('GEOMETRYCOLLECTION(POINT(2 0),POINT(0 0))'));

-- The result keeps the selected member's type and coordinates.
SELECT 'mixed geometries', ST_AsText(ST_GeometricMedoid('GEOMETRYCOLLECTION(POINT(0 0),POINT(10 0),LINESTRING(4 0,6 0))'));

-- Both poles project to the origin. With Z, the equatorial site wins.
WITH globe(g) AS (VALUES ('SRID=4978;MULTIPOINT ZM(0 0 1 5,0 0 -1 3,1 0 0 7)'::geometry))
SELECT 'chord distance', ST_AsEWKT(ST_GeometricMedoid(g)),
       ST_AsText(ST_GeometricMedoid(ST_Force2D(g))) FROM globe;
SELECT 'measure ignored', ST_AsEWKT(ST_GeometricMedoid('MULTIPOINT M(0 0 99,2 0 0,10 0 100)'));
SELECT '3d line', ST_AsText(ST_GeometricMedoid(
  'GEOMETRYCOLLECTION Z(POINT(0 0 5),LINESTRING(0 0 0,1 0 0),POINT(0 0 -5))'));

-- A non-collinear example separates the continuous median from the medoid.
SELECT 'geometric median control', ST_AsText(ST_GeometricMedoid(g)),
       ST_Distance(ST_GeometricMedian(g), ST_GeometricMedoid(g)) > 1
FROM (SELECT 'MULTIPOINT(0 0,4 0,2 3)'::geometry AS g) AS input;

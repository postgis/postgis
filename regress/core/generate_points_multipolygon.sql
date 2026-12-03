WITH g AS (
  SELECT 'MULTIPOLYGON(((0 0,1 0,1 1,0 1,0 0)),
                       ((2 0,3 0,3 1,2 1,2 0)),
                       ((4 0,5 0,5 1,4 1,4 0)))'::geometry AS geom
)
SELECT n, ST_NumGeometries(ST_GeneratePoints(geom, n)),
       ST_NumGeometries(ST_GeneratePoints(geom, n, 42))
FROM g, generate_series(1, 6) AS n;

WITH g AS (
  SELECT 'MULTIPOLYGON(((0 0,3 0,3 1,0 1,0 0)),
                       ((5 0,9 0,9 1,5 1,5 0)),
                       ((11 0,16 0,16 1,11 1,11 0)))'::geometry AS geom
), p AS (
  SELECT geom, ST_GeneratePoints(geom, 2, 42) AS points FROM g
), parts AS (
  SELECT ST_GeometryN(geom, 1) AS a, ST_GeometryN(geom, 2) AS b,
         ST_GeometryN(geom, 3) AS c, points
  FROM p
)
SELECT ST_NumGeometries(points),
       count(*) FILTER (WHERE ST_Contains(a, d.geom)),
       count(*) FILTER (WHERE ST_Contains(b, d.geom)),
       count(*) FILTER (WHERE ST_Contains(c, d.geom))
FROM parts, LATERAL ST_Dump(points) AS d
GROUP BY points;

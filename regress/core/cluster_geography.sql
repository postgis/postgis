-- Each edge is shorter than 1,200 m; the ends of the chain are farther apart.
WITH points(g) AS (
  VALUES ('POINT(179.99 0)'::geography), ('POINT(180 0)'),
         ('POINT(-179.99 0)'), ('POINT(0 0)')
)
SELECT 'antimeridian', count(*), max(ST_NumGeometries(c::geometry))
FROM unnest((SELECT ST_ClusterWithin(g, 1200) FROM points)) AS c;

-- The three polar points are close despite their longitudes.
WITH points(g) AS (
  VALUES ('POINT(0 89.999)'::geography), ('POINT(120 89.999)'),
         ('POINT(-120 89.999)'), ('POINT(0 80)')
)
SELECT 'pole', count(*), max(ST_NumGeometries(c::geometry))
FROM unnest((SELECT ST_ClusterWithin(array_agg(g), 200) FROM points)) AS c;

-- These arcs intersect across the antimeridian. The same pair is disjoint in XY.
WITH arcs(g) AS (
  VALUES ('LINESTRING(179 0,-179 0)'::geography),
         ('LINESTRING(180 -1,180 1)'), ('LINESTRING(20 1,21 1)')
)
SELECT 'arcs',
       cardinality(ST_ClusterIntersecting(g)),
       cardinality(ST_ClusterIntersecting(array_agg(g))),
       cardinality(ST_ClusterWithin(g, 0)),
       cardinality(ST_ClusterIntersecting(g::geometry))
FROM arcs;

-- Altitude and measures do not affect a match, but remain on the members.
WITH points(g) AS (
  VALUES ('POINT ZM (9 9 12 20)'::geography),
         ('POINT ZM (9 9 13 30)'), ('POINT ZM EMPTY'), (NULL)
)
SELECT 'dimensions', ST_AsText(c::geometry)
FROM unnest((SELECT ST_ClusterIntersecting(g ORDER BY ST_AsText(g::geometry)) FROM points)) AS c
ORDER BY ST_NumGeometries(c::geometry) DESC;

SELECT 'nulls',
       ST_ClusterWithin(ARRAY[]::geography[], 0) IS NULL,
       ST_ClusterIntersecting(ARRAY[NULL]::geography[]) IS NULL,
       ST_ClusterWithin(NULL::geography, 0) IS NULL,
       ST_ClusterIntersecting(g) IS NULL
FROM (SELECT NULL::geography AS g WHERE false) AS empty_input;

SELECT 'srid', ST_SRID(c)
FROM unnest(ST_ClusterWithin(ARRAY['SRID=4269;POINT(9 9)'::geography], 0)) AS c;

SELECT ST_ClusterIntersecting(ARRAY['POINT(0 0)'::geography, 'SRID=4269;POINT(0 0)']);
SELECT ST_ClusterIntersecting(ARRAY['POINT(0 0)'::geography, 'POINT M(0 0 1)']);
SELECT ST_ClusterWithin(ARRAY['POINT(0 0)'::geography], -1);
SELECT ST_ClusterWithin(ARRAY['POINT(0 0)'::geography], 'Infinity');
SELECT ST_ClusterWithin(g, d)
FROM (VALUES ('POINT(0 0)'::geography, 1), ('POINT(0 0)', 2)) AS input(g,d);

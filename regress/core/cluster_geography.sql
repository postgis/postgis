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

-- Compare both member orders to the native spheroidal predicate around its
-- measured threshold, including a dateline pair and near-antipodal points.
WITH pairs(label, a, b) AS (VALUES
 ('dateline', 'POINT(179.999 1)'::geography, 'POINT(-179.999 1)'::geography),
 ('antipodal', 'POINT(0 0)'::geography, 'POINT(179.999 0)'::geography),
 ('neighbor', 'POINT(10 20)'::geography, 'POINT(10.01 20)'::geography)
), cases AS (
 SELECT label, a, b, ST_Distance(a,b) + delta AS tolerance
 FROM pairs CROSS JOIN (VALUES (-0.01), (0.01)) AS offsets(delta)
)
SELECT 'threshold-order', bool_and(
 (cardinality(ST_ClusterWithin(ARRAY[a,b], tolerance)) = 1) = ST_DWithin(a,b,tolerance)
 AND (cardinality(ST_ClusterWithin(ARRAY[b,a], tolerance)) = 1) = ST_DWithin(a,b,tolerance))
FROM cases;

-- Compare actual component membership, not just component counts, in reverse order.
WITH p(i, g) AS (VALUES
  (1, 'POINT(179.99 0)'::geography), (2, 'POINT(180 0)'::geography),
  (3, 'POINT(-179.99 0)'::geography), (4, 'POINT(0 0)'::geography)
), clusters AS (
  SELECT unnest(ST_ClusterWithin(array_agg(g ORDER BY i), 1200)) AS g, 1 AS ordering FROM p
  UNION ALL
  SELECT unnest(ST_ClusterWithin(array_agg(g ORDER BY i DESC), 1200)), 2 FROM p
), members AS (
  SELECT ordering, string_agg(ST_AsText((d).geom), ',' ORDER BY ST_AsText((d).geom)) AS member_list
  FROM clusters CROSS JOIN LATERAL ST_Dump(g::geometry) AS d
  GROUP BY ordering, g
), normalized AS (
  SELECT ordering, string_agg(member_list, ';' ORDER BY member_list) AS component_list
  FROM members GROUP BY ordering
)
SELECT 'member-order', count(DISTINCT component_list) = 1 FROM normalized;

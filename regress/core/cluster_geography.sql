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

-- Only partition 1 contains a path between the two ends of the chain.
-- Group by cluster ID but compare member lists, not arbitrary numbers.
WITH input(part, id, g) AS (VALUES
  (1, 1, NULL::geography), (1, 2, 'POINT(179.99 0)'),
  (1, 3, 'POINT(180 0)'), (1, 4, 'POINT(-179.99 0)'),
  (1, 5, 'POINT EMPTY'), (1, 6, 'POINT EMPTY'),
  (2, 2, 'POINT(179.99 0)'), (2, 4, 'POINT(-179.99 0)'),
  (3, 1, NULL), (3, 2, NULL)
), clustered AS (
  SELECT part, id, ST_ClusterWithinWin(g, 1200) OVER (PARTITION BY part ORDER BY id) AS cid
  FROM input
)
SELECT 'within-win', part, cid IS NULL, array_agg(id ORDER BY id)
FROM clustered GROUP BY part, cid ORDER BY part, min(id);

-- Arc 2 crosses arc 1 at the antimeridian and meets arc 3 at its endpoint.
-- Without the bridge the other two arcs do not meet.
WITH input(part, id, g) AS (VALUES
  (1, 1, 'LINESTRING(179 0,-179 0)'::geography),
  (1, 2, 'LINESTRING(180 -1,180 1)'),
  (1, 3, 'LINESTRING(180 0.5,179.5 0.5)'),
  (1, 4, 'LINESTRING EMPTY'), (1, 5, NULL),
  (2, 1, 'LINESTRING(179 0,-179 0)'),
  (2, 3, 'LINESTRING(180 0.5,179.5 0.5)')
), clustered AS (
  SELECT part, id, ST_ClusterIntersectingWin(g) OVER w AS cid,
         ST_ClusterIntersectingWin(g::geometry) OVER w AS planar
  FROM input WINDOW w AS (PARTITION BY part ORDER BY id)
)
SELECT 'intersecting-win', part, cid IS NULL, array_agg(id ORDER BY id), count(DISTINCT planar)
FROM clustered GROUP BY part, cid ORDER BY part, min(id);

SELECT ST_ClusterWithinWin('POINT(0 0)'::geography, NULL) OVER ();
SELECT ST_ClusterWithinWin('POINT(0 0)'::geography, 'NaN') OVER ();
SELECT ST_ClusterWithinWin('POINT(0 0)'::geography, d) OVER ()
FROM (VALUES (1), (2)) AS input(d);
SELECT ST_ClusterIntersectingWin(g) OVER (ORDER BY id)
FROM (VALUES (1, NULL::geography), (2, 'SRID=4269;POINT(0 0)'), (3, 'POINT(0 0)')) AS input(id,g);

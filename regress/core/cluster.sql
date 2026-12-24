-- tests for ST_ClusterIntersecting and ST_ClusterWithin

CREATE TEMPORARY TABLE cluster_inputs (id int, geom geometry);
INSERT INTO cluster_inputs VALUES
(1, 'LINESTRING (0 0, 1 1)'),
(2, 'LINESTRING (5 5, 4 4)'),
(3, NULL),
(4, 'LINESTRING (0 0, -1 -1)'),
(5, 'LINESTRING (6 6, 7 7)'),
(6, 'POLYGON EMPTY'),
(7, 'POLYGON ((0 0, 4 0, 4 4, 0 4, 0 0))');

SELECT 't1', ST_AsText(unnest(ST_ClusterIntersecting(geom ORDER BY id))) FROM cluster_inputs;
SELECT 't2', ST_AsText(unnest(ST_ClusterIntersecting(array_agg(geom ORDER BY id)))) FROM cluster_inputs;
-- A zero tolerance joins touching lines. A NULL tolerance is still an error.
WITH lines(g) AS (
  VALUES ('LINESTRING(0 0,1 1)'::geometry), ('LINESTRING(1 1,2 2)'), ('LINESTRING(3 3,4 4)')
)
SELECT 'cluster-zero', cardinality(ST_ClusterWithin(g, 0)),
       cardinality(ST_ClusterWithin(array_agg(g), 0)),
       cardinality(ST_ClusterWithin(g, 1.5)) FROM lines;
SELECT 'cluster-null', ST_ClusterWithin(ST_Point(1,1), NULL::float8);

SELECT 't3', ST_AsText(unnest(ST_ClusterWithin(geom, 1.4 ORDER BY id))) FROM cluster_inputs;
SELECT 't4', ST_AsText(unnest(ST_ClusterWithin(array_agg(geom ORDER BY id), 1.5))) FROM cluster_inputs;

SELECT 't5', id, ST_AsText(geom), 
  ST_ClusterWithinWin(geom, 1.4) OVER () AS cluster
  FROM cluster_inputs;

SELECT 't6', id, ST_AsText(geom), 
  ST_ClusterIntersectingWin(geom) OVER () AS cluster
  FROM cluster_inputs;

-- tests for ST_DBSCAN

CREATE TEMPORARY TABLE dbscan_inputs (id int, geom geometry);
INSERT INTO dbscan_inputs VALUES
(1, 'POINT (0 0)'),
(2, 'POINT (0 1)'),
(3, 'POINT (-0.5 0.5)'),
(4, 'POINT (1 0)'),
(5, 'POINT (1 1)'),
(6, 'POINT (1.0 0.5)');

/* minpoints = 1, equivalent to ST_ClusterWithin */
SELECT 't101', id, ST_ClusterDBSCAN(geom, eps := 0.8, minpoints := 1) OVER () from dbscan_inputs;

/* minpoints = 4, no clusters */
SELECT 't102', id, ST_ClusterDBSCAN(geom, eps := 0.8, minpoints := 4) OVER () from dbscan_inputs;

/* minpoints = 3, but eps too small to form cluster on left */
SELECT 't103', id, ST_ClusterDBSCAN(geom, eps := 0.6, minpoints := 3) OVER () from dbscan_inputs;

-- Long lines with overlapping boxes. The second line starts 20 segments
-- along the first. Their minimum distance is exactly three units.
WITH lines AS (
  SELECT id, ST_MakeLine(ST_Point(3 * (j + 20 * id), 4 * (j + 20 * id) + 5 * id) ORDER BY j) AS geom
  FROM generate_series(0,2) id, generate_series(0,64) j GROUP BY id
  UNION ALL
  SELECT 3, ST_MakeLine(ST_Point(120,160)) FROM generate_series(0,64)
)
SELECT '#4057', id, ST_ClusterDBSCAN(geom, 3, 3) OVER w, ST_ClusterWithinWin(geom, 2.99) OVER w
FROM lines WINDOW w AS (ORDER BY id) ORDER BY id;

-- #3612
SELECT '#3612a', ST_ClusterDBSCAN(foo1.the_geom, 20.1, 5)OVER()  As result
							FROM ((SELECT geom  As the_geom
									FROM (VALUES ( ST_GeomFromEWKT('SRID=4326;POLYGONM((-71.1319 42.2503 1,-71.132 42.2502 3,-71.1323 42.2504 -2,-71.1322 42.2505 1,-71.1319 42.2503 0))') ),
											( ST_GeomFromEWKT('SRID=4326;POLYGONM((-71.1319 42.2512 0,-71.1318 42.2511 20,-71.1317 42.2511 -20,-71.1317 42.251 5,-71.1317 42.2509 4,-71.132 42.2511 6,-71.1319 42.2512 30))') ) ) As g(geom))) As foo1 LIMIT 3;
SELECT '#3612b', ST_ClusterDBSCAN(ST_Point(1,1), 20.1, 5) OVER();


-- ST_ClusterKMeans
select '#4100a', count(distinct result) from (SELECT ST_ClusterKMeans(foo1.the_geom, 3) OVER()  As result
  FROM ((SELECT ST_Collect(geom)  As the_geom
		FROM (VALUES ( ST_GeomFromEWKT('SRID=4326;MULTIPOLYGON(((-71.0821 42.3036 2,-71.0822 42.3036 2,-71.082 42.3038 2,-71.0819 42.3037 2,-71.0821 42.3036 2)))') ),
	( ST_GeomFromEWKT('SRID=4326;POLYGON((-71.1261 42.2703 1,-71.1257 42.2703 1,-71.1257 42.2701 1,-71.126 42.2701 1,-71.1261 42.2702 1,-71.1261 42.2703 1))') ) ) As g(geom) CROSS JOIN generate_series(1,3) As i GROUP BY i )) As foo1 LIMIT 10) kmeans;

select '#4100b', count(distinct cid) from (select ST_ClusterKMeans(geom,2) over () as cid from (values ('POINT(0 0)'::geometry), ('POINT(0 0)')) g(geom)) kmeans;


select '#4101a', count(distinct result) from (SELECT ST_ClusterKMeans(foo1.the_geom, 3) OVER()  As result
							FROM ((SELECT ST_GeomFromText('POINT EMPTY',4326) As the_geom
			UNION ALL SELECT ST_GeomFromText('MULTIPOINT EMPTY',4326) As the_geom
			UNION ALL SELECT ST_GeomFromText('MULTIPOLYGON EMPTY',4326) As the_geom
			UNION ALL SELECT ST_GeomFromText('LINESTRING EMPTY',4326) As the_geom
			UNION ALL SELECT ST_GeomFromText('MULTILINESTRING EMPTY',4326) As the_geom ) ) As foo1 LIMIT 10) kmeans;

select '#4101b', count(distinct cid) from (select ST_ClusterKMeans(geom,2) over () as cid from (values ('POINT EMPTY'::geometry), ('POINT EMPTY')) g(geom)) kmeans;

select '3d_support-1', count(distinct cid) from (select ST_ClusterKMeans(geom,2) over () as cid from (values ('POINT(0 0 1)'::geometry), ('POINT(0 0 5)'), ('POINT(0 0 7)')) g(geom)) kmeans;
select '3d_support-2', count(distinct cid) from (select ST_ClusterKMeans(geom,2) over () as cid from (values ('LINESTRING(0 0 1, 0 0 -1)'::geometry), ('POINT(0 0 5)'), ('POINT(0 0 7)')) g(geom)) kmeans;
select '3d_support-3', count(distinct cid) from (select ST_ClusterKMeans(geom,2) over () as cid from (values ('LINESTRING(0 0, 0 0)'::geometry), ('POINT(0 0)'), ('POINT(0 0)')) g(geom)) kmeans;

-- check that null and empty is handled in the clustering
select '#4071', count(distinct a), count(distinct b), count(distinct c)  from
(select
	ST_ClusterKMeans(geom, 1) over () a,
	ST_ClusterKMeans(geom, 2) over () b,
	ST_ClusterKMeans(geom, 3) over () c
from (values (null::geometry), ('POINT(1 1)'), ('POINT EMPTY'), ('POINT(0 0)'), ('POINT(4 4)')) as g (geom)) z;


select 'weight-and-limit-support-1', count(distinct cid) from (select ST_ClusterKMeans(ST_Force2D(geom), 1, 1) over () as cid from (values ('POINT(0 0 0 1)'::geometry), ('POINT(1 0 0 1)'), ('POINT(2 0 0 10000)')) g(geom)) kmeans;
select 'weight-and-limit-support-2', count(distinct cid) from (select ST_ClusterKMeans(geom, 1, 1) over () as cid from (values ('POINT(0 0 0 1)'::geometry), ('POINT(1 0 0 1)'), ('POINT(2 0 0 10000)')) g(geom)) kmeans;

-- Large finite coordinates overflow squared distances; radius splitting must remain bounded.
select 'clusterkmeans-large-coordinates', count(distinct cid) from (select ST_ClusterKMeans(geom, 1, 1.0) over () as cid from (values ('POINT(0 0)'::geometry), ('POINT(1e155 0)')) g(geom)) kmeans;

SELECT 'cluster_intersecting_zero_null',
  (SELECT ST_ClusterIntersecting(g) IS NULL FROM (SELECT NULL::geometry AS g WHERE false) q),
  (SELECT ST_ClusterIntersecting(g) IS NULL FROM (VALUES (NULL::geometry), (NULL::geometry)) q(g));

CREATE TEMP TABLE cluster_toasted (id int, geom geometry);
ALTER TABLE cluster_toasted ALTER COLUMN geom SET STORAGE EXTERNAL;
INSERT INTO cluster_toasted
SELECT 1, ST_MakeLine(ST_MakePoint(j, 0) ORDER BY j) FROM generate_series(0, 300) j
UNION ALL
SELECT 2, ST_MakeLine(ST_MakePoint(10, j - 150) ORDER BY j) FROM generate_series(0, 300) j
UNION ALL
SELECT 3, 'LINESTRING EMPTY'::geometry
UNION ALL
SELECT 4, NULL::geometry
UNION ALL
SELECT 5, ST_MakeLine(ST_MakePoint(j, 500) ORDER BY j) FROM generate_series(0, 300) j;

SELECT 'cluster_toasted_win', id,
  ST_ClusterIntersectingWin(geom) OVER (ORDER BY id),
  ST_ClusterWithinWin(geom, 1.0) OVER (ORDER BY id)
FROM cluster_toasted
ORDER BY id;

DROP TABLE cluster_toasted;

-- Explicit weights apply to points (overriding M), 2D lines/polygons, and 3D geometries.
WITH items AS (
  SELECT n, geom, is_heavy FROM (VALUES
    (1, ST_MakePointM(2, 0, -1), false),
    (2, ST_MakePointM(3, 0, 'NaN'::float8), false),
    (3, ST_MakePoint(6, 0), false),
    (4, ST_MakePoint(7, 0), false),
    (5, 'LINESTRING(9 0,11 0)'::geometry, false),
    (6, 'POLYGON((10 -1,12 -1,12 1,10 1,10 -1))'::geometry, true)
  ) v(n, geom, is_heavy)
), clustered AS (
  SELECT n, w,
         ST_ClusterKMeans(geom, 2,
             max_radius => NULL, weight => CASE WHEN is_heavy THEN w ELSE 1 END)
           OVER (PARTITION BY w ORDER BY n) AS cid
  FROM items
  CROSS JOIN (VALUES (1), (100)) weights(w)
)
SELECT 'weight-geom', w, array_agg(n ORDER BY n)
FROM clustered GROUP BY w, cid ORDER BY w, min(n);

-- All-NULL weights keep M-coordinate weighting; non-NULL weights override M.
SELECT 'weight-source', use_m, count(DISTINCT cid) FROM (
  SELECT use_m,
         ST_ClusterKMeans(ST_MakePointM(x, 0, CASE WHEN x = 2 THEN 100 ELSE 1 END), 1, 1,
             CASE WHEN use_m THEN NULL ELSE 1 END) OVER (PARTITION BY use_m ORDER BY x) AS cid
  FROM (VALUES (0), (1), (2)) p(x)
  CROSS JOIN (VALUES (true), (false)) mode(use_m)
) q GROUP BY use_m ORDER BY use_m;

SELECT 'weight-3d', count(DISTINCT cid) FROM (
  SELECT ST_ClusterKMeans(g, 1, max_radius => 1, weight => 2) OVER () AS cid
  FROM (VALUES ('LINESTRING Z (0 0 0,0 0 2)'::geometry), ('POLYGON Z ((0 0 10,2 0 10,2 2 10,0 2 10,0 0 10))')) v(g)
) q;

SELECT 'weight-skip', n, ST_ClusterKMeans(g, 1, NULL, w) OVER (ORDER BY n)
FROM (VALUES (1, NULL::geometry, 1), (2, 'POLYGON EMPTY', 1), (3, 'POINT(3 0)', 1)) p(n, g, w)
ORDER BY n;

SELECT ST_ClusterKMeans(ST_Point(x, 0), 1, weight => w) OVER (ORDER BY x)
FROM (VALUES (0, NULL), (1, 1)) p(x, w);
SELECT ST_ClusterKMeans('POINT EMPTY'::geometry, 1, weight => 0) OVER ();
SELECT ST_ClusterKMeans(ST_Point(0, 0), 1, weight => -1) OVER ();
SELECT ST_ClusterKMeans(ST_Point(0, 0), 1, weight => 'NaN') OVER ();
SELECT ST_ClusterKMeans(ST_Point(0, 0), 1, weight => 'Infinity') OVER ();

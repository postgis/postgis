CREATE TEMPORARY TABLE cluster_geos313_inputs (id int, geom geometry);
INSERT INTO cluster_geos313_inputs VALUES
(1, 'LINESTRING (0 0, 1 1)'),
(2, 'LINESTRING (5 5, 4 4)');

SELECT 'cluster_relate_null_matrix', ST_ClusterRelateWin(geom, NULL) OVER ()
FROM cluster_geos313_inputs
LIMIT 1;

CREATE TEMP TABLE cluster_relate_toasted (id int, geom geometry);
ALTER TABLE cluster_relate_toasted ALTER COLUMN geom SET STORAGE EXTERNAL;
INSERT INTO cluster_relate_toasted
SELECT 1, ST_MakeLine(ST_MakePoint(j, 0) ORDER BY j) FROM generate_series(0, 300) j
UNION ALL
SELECT 2, ST_MakeLine(ST_MakePoint(10, j - 150) ORDER BY j) FROM generate_series(0, 300) j
UNION ALL
SELECT 3, 'LINESTRING EMPTY'::geometry
UNION ALL
SELECT 4, NULL::geometry
UNION ALL
SELECT 5, ST_MakeLine(ST_MakePoint(j, 500) ORDER BY j) FROM generate_series(0, 300) j;

SELECT 'cluster_relate_toasted', id,
  ST_ClusterRelateWin(geom, 'T********') OVER (ORDER BY id)
FROM cluster_relate_toasted
ORDER BY id;

DROP TABLE cluster_relate_toasted;

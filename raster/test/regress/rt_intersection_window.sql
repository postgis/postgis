CREATE TEMP TABLE intersection_window_cases AS
WITH grids AS (
	SELECT ST_MakeEmptyRaster(16, 16, 0, 16, 1, -1, 0, 0, 0) AS grid
), fixtures AS (
	SELECT
		ST_MapAlgebra(ST_AddBand(grid, 1, '8BUI', 1, 0),
			1, '8BUI', '1 + (([rast.x] + [rast.y]) % 2)') AS checker,
		ST_MapAlgebra(ST_AddBand(grid, 1, '8BUI', 1, NULL),
			1, '8BUI', '1 + (([rast.x] + [rast.y]) % 2)') AS no_nodata,
		ST_MapAlgebra(ST_AddBand(grid, 1, '8BUI', 1, 0), 1, '8BUI',
			'CASE WHEN ([rast.y] = 3 AND [rast.x] BETWEEN 7 AND 10)
				OR ([rast.x] IN (7, 10) AND [rast.y] BETWEEN 3 AND 12)
				THEN 1 ELSE 0 END') AS connected,
		ST_MapAlgebra(ST_AddBand(grid, 1, '32BF', 1, 0),
			1, '32BF', '1.5 + (([rast.x] + [rast.y]) % 2)') AS floats,
		ST_MapAlgebra(ST_AddBand(grid, 1, '8BUI', 1, 0),
			1, '8BUI', 'CASE WHEN [rast.x] <= 3 THEN 1 ELSE 0 END') AS nodata_hole,
		ST_MapAlgebra(ST_AddBand(grid, 1, '32BUI', 1, 0),
			1, '32BUI', '16777216 + (([rast.x] + [rast.y]) % 2)') AS large_values,
		ST_MapAlgebra(ST_AddBand(grid, 1, '32BUI', 1, 0), 1, '32BUI',
			'CASE WHEN ([rast.y] = 3 AND [rast.x] BETWEEN 7 AND 10)
				OR ([rast.x] IN (7, 10) AND [rast.y] BETWEEN 3 AND 12)
				THEN 2147483648.0 + (([rast.x] + [rast.y]) % 2) ELSE 0 END') AS unsigned_bridge,
		ST_MakeEnvelope(6, 6, 10, 10) AS box
	FROM grids
)
SELECT c.* FROM fixtures
CROSS JOIN LATERAL (VALUES
	('boundary', checker, box, 1, true),
	('connected outside', connected, box, 1, false),
	('large window', checker, ST_MakeEnvelope(1, 1, 15, 15), 1, false),
	('nodata-only window', nodata_hole, box, 1, false),
	('large pixel values', large_values, box, 1, true),
	-- GDAL before 3.5 merges both values when using a signed Int32 buffer.
	('unsigned bridge', unsigned_bridge, box, 1,
		string_to_array(substring(postgis_gdal_version() FROM '^GDAL ([0-9]+[.][0-9]+)'), '.')::int[] >= ARRAY[3, 5]),
	('reversed axes', ST_SetScale(checker, -1, 1), ST_MakeEnvelope(-10, 22, -6, 26), 1, true),
	('second band without nodata', ST_AddBand(checker, no_nodata), box, 2, true),
	('rotated', ST_SetSkew(checker, 0.25, 0.5), box, 1, false),
	('floating band', floats, box, 1, false),
	('fractional scale', ST_SetScale(checker, 0.75, -0.75), box, 1, false),
	('partial overlap', checker, ST_MakeEnvelope(-3, 6, 2, 10), 1, true),
	('outside', checker, ST_MakeEnvelope(-8, -8, -4, -4), 1, false),
	('empty', checker, 'POLYGON EMPTY'::geometry, 1, false),
	('point Z', checker, 'POINT Z (6 6 4)'::geometry, 1, true),
	('line M', checker, 'LINESTRING M (6 6 1, 8 8 2)'::geometry, 1, true),
	('collection', checker, 'GEOMETRYCOLLECTION(POINT(6 6),LINESTRING(7 7,8 8))'::geometry, 1, true)
) AS c(label, rast, geom, band, expect_window);

-- Compare the complete result multiset with the original full-raster path.
WITH hits AS MATERIALIZED (
	SELECT *, ST_Intersects(geom, rast, band) AS hit FROM intersection_window_cases
), full_path AS (
	SELECT h.label, ST_AsEWKB(ST_Normalize(x.cut)) AS wkb, gv.val
	FROM hits AS h
	CROSS JOIN LATERAL ST_DumpAsPolygons(h.rast, h.band) AS gv
	CROSS JOIN LATERAL (SELECT ST_Intersection(gv.geom, h.geom)) AS x(cut)
	WHERE h.hit AND ST_Intersects(gv.geom, h.geom) AND NOT ST_IsEmpty(x.cut)
	UNION ALL
	SELECT label, ST_AsEWKB(ST_Normalize('GEOMETRYCOLLECTION EMPTY'::geometry)), NULL::float8
	FROM hits
	WHERE NOT hit
), window_path AS (
	SELECT h.label, ST_AsEWKB(ST_Normalize(gv.geom)) AS wkb, gv.val
	FROM hits AS h
	CROSS JOIN LATERAL ST_Intersection(h.geom, h.rast, h.band) AS gv
), differences AS (
	(SELECT * FROM full_path EXCEPT ALL SELECT * FROM window_path)
	UNION ALL
	(SELECT * FROM window_path EXCEPT ALL SELECT * FROM full_path)
)
SELECT 'mismatched geomval rows', count(*) FROM differences;

-- This also checks that eligible cases really use a smaller raster.
SELECT c.label, c.expect_window =
	(_ST_IntersectionWindow(c.rast, c.band, c.geom) IS NOT NULL) AS expected_path
FROM intersection_window_cases AS c
ORDER BY c.label COLLATE "C";

-- A naive crop cuts the bridge between the two arms outside the window.
SELECT 'expanded clip splits connected region',
	(SELECT count(*) FROM ST_Intersection(c.rast, c.geom)) = 1
	AND (SELECT count(*) FROM ST_Intersection(
		ST_Clip(c.rast, 1, ST_Expand(c.geom, 0.5), touched => true), c.geom)) = 2
FROM intersection_window_cases AS c
WHERE c.label = 'connected outside';

DROP TABLE intersection_window_cases;

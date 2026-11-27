-- A grid starting at (1, -1) covers this raster with four 2 by 2 tiles.
WITH src AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1), '8BUI'::text, 7, 0) AS rast
)
SELECT 'padding', ST_UpperLeftX(tile), ST_UpperLeftY(tile), ST_Width(tile), ST_Height(tile),
       ST_Value(tile, 1, 1, 1, false), ST_Count(tile)
FROM src CROSS JOIN LATERAL ST_Tile(rast, 2, 2, true, NULL, 1, -1) AS tile
ORDER BY ST_UpperLeftY(tile) DESC, ST_UpperLeftX(tile);

-- Both inputs have the same skewed pixel grid but start one pixel apart.
WITH src AS (
	SELECT x, ST_AddBand(ST_MakeEmptyRaster(3, 3, 100 + x, 200 - x * 0.25,
	                                      1, -1, 0.5, -0.25, 3857),
	                     '8BUI'::text, x + 7, 0) AS rast
	FROM generate_series(0, 1) AS x
), tiled AS (
	SELECT x, ST_Tile(rast, 2, 2, true, NULL, 101.5, 198.75) AS rast
	FROM src
)
SELECT 'shared-grid', count(*), count(DISTINCT ST_AsText(ST_ConvexHull(rast))),
       round(sum((ST_SummaryStats(rast)).sum)::numeric), min(ST_SRID(rast))
FROM tiled;

-- Left and top padding are required to keep the phase even with padwithnodata false.
SELECT 'trim', ST_UpperLeftX(tile), ST_UpperLeftY(tile), ST_Width(tile), ST_Height(tile)
FROM ST_Tile(ST_MakeEmptyRaster(4, 4, 0, 0, 1), 2, 2, false, NULL, 1, -1) AS tile
WHERE ST_Width(tile) = 1 AND ST_Height(tile) = 1;

SELECT 'large-origin', round(min(ST_UpperLeftX(tile))::numeric, 2)
FROM ST_Tile(ST_MakeEmptyRaster(3, 3, 20000000, 1000, 0.29), 2, 2, true, NULL,
             20000000.29, 999.71) AS tile;

SELECT count(*) FROM ST_Tile(ST_MakeEmptyRaster(3, 3, 0, 0, 1), 2, 2, true, NULL, 0.25, 0);
SELECT count(*) FROM ST_Tile(ST_MakeEmptyRaster(3, 3, 0, 0, 1), 2, 2, true, NULL, NULL, 0);

-- Padding without a band NODATA value requires an explicit sentinel.
WITH src AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1), '8BUI'::text, 0, NULL) AS rast
)
SELECT count(*) FROM src CROSS JOIN LATERAL ST_Tile(rast, 2, 2, true, NULL, 1, -1);

WITH src AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1), '8BUI'::text, 0, NULL) AS rast
)
SELECT 'explicit-nodata', sum(ST_Count(tile)), min(ST_BandNoDataValue(tile))
FROM src CROSS JOIN LATERAL ST_Tile(rast, 2, 2, false, 255, 1, -1) AS tile;

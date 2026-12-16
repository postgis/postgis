SET client_min_messages TO error;

CREATE TEMP TABLE values_tile AS
SELECT ST_AddBand(
	ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 4326), 1, '8BUI', 0, 0),
		1, 1, 1, ARRAY[[11, 22], [33, 0]]::float8[]
	), 2, '8BUI', 77, NULL
) AS rast;

SELECT 'pixels', ST_Values(rast, ARRAY[[2,1], [1,2], [2,1], [2,2], [NULL,1], [1,NULL], [-2147483648,1], [1,3]])
FROM values_tile;
SELECT 'pixels_nodata', ST_Values(rast, ARRAY[[2,2], [1,1]], 1, false) FROM values_tile;
SELECT 'band', ST_Values(rast, ARRAY[[1,1], [2,2]], 2) FROM values_tile;
SELECT 'empty', ST_Values(rast, '{}'::integer[]), ST_Values(rast, '{}'::geometry[]) FROM values_tile;
-- An all-NULL array requires no inversion of the zero-scale transform.
SELECT 'no_points', ST_Values(ST_SetScale(rast,0,0), ARRAY[NULL,NULL]::geometry[]) FROM values_tile;
SELECT 'invalid_band', ST_Values(rast, ARRAY[[2,1]], 3) IS NULL FROM values_tile;
SELECT 'null_input', ST_Values(rast, NULL::integer[]) IS NULL FROM values_tile;
SELECT 'pixel_bounds', ST_Values(rast, '[0:1][5:6]={{2,1},{1,2}}'::integer[]) FROM values_tile;

WITH samples AS (
	SELECT ARRAY[
		ST_Point(1.5, -0.5, 4326), NULL, ST_Point(0.5, -1.5, 4326),
		ST_Point(1.5, -1.5, 4326), ST_Point(1.5, -0.5, 4326), ST_Point(9, -9, 4326),
		ST_Point(1e20, -1e20, 4326)
	] AS points
)
SELECT 'points', ST_Values(rast, points)
FROM values_tile, samples;
SELECT 'points_nodata', ST_Values(rast, ARRAY[ST_Point(1.5, -1.5, 4326), ST_Point(0.5, -0.5, 4326)], 1, false)
FROM values_tile;

WITH tile AS (
	SELECT ST_SetSkew(rast, 0.25, 0.5) AS rast FROM values_tile
), samples AS (
	SELECT rast, ARRAY[ST_PixelAsCentroid(rast, 2, 1), ST_PixelAsCentroid(rast, 1, 2)] AS points
	FROM tile
)
SELECT 'skewed', ST_Values(rast, points),
	ARRAY[ST_Value(rast, points[1]), ST_Value(rast, points[2])]
FROM samples;

SELECT 'boundary', ST_Values(rast, ARRAY[ST_Point(1, -1, 4326)], 1, true, 'nearest-UL')
FROM values_tile;
SELECT 'bilinear', ST_Values(rast, ARRAY[ST_Point(1, -1, 4326)], 2, true, 'bilinear')
FROM values_tile;

SELECT ST_Values(rast, ARRAY[1,2]) FROM values_tile;
SELECT ST_Values(rast, ARRAY[[1,2,3]]) FROM values_tile;
SELECT ST_Values(rast, ARRAY[[ST_Point(1, -1, 4326)]]) FROM values_tile;
SELECT ST_Values(rast, ARRAY[ST_Point(1, -1, 3857)]) FROM values_tile;
SELECT ST_Values(rast, ARRAY['LINESTRING(0 0, 1 1)'::geometry]) FROM values_tile;
SELECT ST_Values(rast, ARRAY['POINT EMPTY'::geometry]) FROM values_tile;

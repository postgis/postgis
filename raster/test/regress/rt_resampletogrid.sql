CREATE TEMP TABLE resample_grid AS
SELECT ST_AddBand(
	ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(3, 2, 0, 2, 1, -1, 0, 0, 4326), 1, '8BUI', 0, 0),
		1, 1, 1, ARRAY[[11, 12, 13], [21, 22, 23]]::float8[]
	), 2, '8BUI', 77, NULL
) AS rast;

SELECT 'crop', ST_Metadata(result), (ST_DumpValues(result, 1)), (ST_DumpValues(result, 2))
FROM (
	SELECT ST_ResampleToGrid(rast, ST_MakeEmptyRaster(2, 1, 1, 2, 1, -1, 0, 0, 4326)) AS result
	FROM resample_grid
) AS output;

SELECT 'pad', ST_Metadata(result), ST_DumpValues(result, 1), ST_DumpValues(result, 2),
	ST_BandNoDataValue(result, 2) IS NULL
FROM (
	SELECT ST_ResampleToGrid(rast, ST_MakeEmptyRaster(5, 2, -1, 2, 1, -1, 0, 0, 4326)) AS result
	FROM resample_grid
) AS output;

SELECT 'skew', ST_Metadata(result), ST_DumpValues(result, 1)
FROM (
	SELECT ST_ResampleToGrid(rast, ST_MakeEmptyRaster(2, 2, 0, 2, 1, -1, 0.25, -0.25, 4326)) AS result
	FROM resample_grid
) AS output;

SELECT 'rotate', ST_Metadata(result), ST_DumpValues(result, 1)
FROM (
	SELECT ST_ResampleToGrid(rast, ST_MakeEmptyRaster(2, 3, 0, 2, 0, 0, 1, -1, 4326)) AS result
	FROM resample_grid
) AS output;

SELECT 'bilinear', ST_Value(ST_ResampleToGrid(rast,
	ST_MakeEmptyRaster(1, 1, 0.5, 1.5, 1, -1, 0, 0, 4326), 'Bilinear', 0), 1, 1)
FROM resample_grid;

SELECT 'unknown_same', ST_DumpValues(ST_ResampleToGrid(ST_SetSRID(rast, 0),
	ST_MakeEmptyRaster(2, 1, 1, 2, 1, -1, 0, 0, 0)), 1)
FROM resample_grid;

SELECT 'disjoint', ST_DumpValues(ST_ResampleToGrid(rast,
	ST_MakeEmptyRaster(1, 1, 100, 100, 1, -1, 0, 0, 4326)), 1, false)
FROM resample_grid;

SELECT 'template_bands_ignored', ST_DumpValues(ST_ResampleToGrid(rast,
	ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 2, 1, -1, 0, 0, 4326), '8BUI'::text, 99, NULL)), 1)
FROM resample_grid;

WITH projected AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(5, 5, 499950, 50, 25, -25, 0, 0, 32631), 1, '8BUI', 0, 0),
		1, 1, 1, ARRAY[[11,12,13,14,15], [21,22,23,24,25], [31,32,33,34,35],
			[41,42,43,44,45], [51,52,53,54,55]]::float8[]
	) AS rast
), reference AS (
	SELECT ST_MakeEmptyRaster(2, 2, 3, 0.0005, 1.0/3600, -1.0/3600, 0, 0, 4326) AS grid
), output AS (
	SELECT rast, grid, ST_ResampleToGrid(rast, grid, maxerr => 0.0) AS result
	FROM projected, reference
)
SELECT 'utm', ST_AsBinary(ST_MakeEmptyRaster(result)) = ST_AsBinary(grid),
	ST_DumpValues(result, 1),
	ARRAY(SELECT ST_Value(rast, ST_Transform(ST_PixelAsCentroid(grid, x, y), 32631))
		FROM generate_series(1, 2) AS y CROSS JOIN generate_series(1, 2) AS x ORDER BY y, x)
FROM output;

SELECT 'legacy', ST_Metadata(ST_Resample(rast, ref_grid)),
	ST_Metadata(ST_Resample(rast, ref_grid, false)), ST_Metadata(ST_Resample(rast, 2, 2))
FROM resample_grid, LATERAL ST_MakeEmptyRaster(1, 1, 1, 2, 2, -2, 0, 0, 4326) AS ref_grid;

SELECT ST_ResampleToGrid(rast, ST_MakeEmptyRaster(0, 1, 0, 2, 1, -1, 0, 0, 4326)) FROM resample_grid;
SELECT ST_ResampleToGrid(rast, ST_MakeEmptyRaster(1, 1, 0, 2, 1, 1, 1, 1, 4326)) FROM resample_grid;
SELECT ST_ResampleToGrid(rast, ST_MakeEmptyRaster(1, 1, 0, 2, 1, -1, 0, 0, 0)) FROM resample_grid;
SELECT ST_ResampleToGrid(rast, rast, maxerr => '-Infinity'::float8) FROM resample_grid;

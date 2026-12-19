CREATE TEMP TABLE block_raster AS
SELECT ST_AddBand(
	ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(5, 3, 100, 200, 2, -3, 0.5, -0.25, 4326), 1, '8BUI', 0, 0),
		1, 1, 1, ARRAY[[1,3,10,20,0],[5,11,30,0,0],[9,0,0,0,2]]::float8[]
	),
	2, '8BUI', 8, NULL
) AS rast;

SELECT operation, ST_DumpValues(out, 1), ST_DumpValues(out, 2), ST_BandPixelType(out, 1)
FROM block_raster
CROSS JOIN (VALUES ('sum'), ('count'), ('mean'), ('max'), ('min'), ('median')) AS f(operation)
CROSS JOIN LATERAL (SELECT ST_BlockReduce(rast, 2, 2, operation) AS out) AS r
ORDER BY operation;

SELECT 'affine', ST_Metadata(ST_BlockReduce(rast, 2, 3, 'SUM')) FROM block_raster;
SELECT 'large_block', ST_DumpValues(ST_BlockReduce(rast, 2147483647, 2147483647, 'count'), 1) FROM block_raster;

WITH nodata AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '8BUI', 255, 255) AS rast
)
SELECT 'all_nodata', ST_DumpValues(ST_BlockReduce(rast, 2, 2, 'count'), 1),
	ST_DumpValues(ST_BlockReduce(rast, 2, 2, 'sum'), 1)
FROM nodata;

WITH zeros AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '8BUI', 0, NULL) AS rast
)
SELECT 'valid_zeros', ST_DumpValues(ST_BlockReduce(rast, 2, 2, 'count'), 1),
	ST_DumpValues(ST_BlockReduce(rast, 2, 2, 'mean'), 1)
FROM zeros;

WITH values AS (
	SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1), 1, '64BF', 0, NULL),
		1, 1, 1, ARRAY[[1.7e308,1.7e308]]::float8[]) AS rast
)
SELECT 'large_values', ST_DumpValues(ST_BlockReduce(rast, 2, 1, 'mean'), 1),
	ST_DumpValues(ST_BlockReduce(rast, 2, 1, 'median'), 1)
FROM values;

WITH large_cancellation AS (
	SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(3, 1, 0, 0, 1), 1, '64BF', 0, NULL),
		1, 1, 1, ARRAY[[1.7e308,1.7e308,-1.7e308]]::float8[]) AS rast
)
SELECT 'large_cancellation', ST_DumpValues(ST_BlockReduce(rast, 3, 1, 'sum'), 1)
FROM large_cancellation;

-- An uncorrected running sum loses the middle value to rounding.
WITH small_remainder AS (
	SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(3, 1, 0, 0, 1), '64BF'::text, 0),
		1, 1, 1, ARRAY[[1e30,3,-1e30]]::float8[]) AS rast
)
SELECT 'small_remainder', ST_DumpValues(ST_BlockReduce(rast, 3, 1, 'sum'), 1),
	ST_DumpValues(ST_BlockReduce(rast, 3, 1, 'mean'), 1)
FROM small_remainder;

-- Rescale down after cancellation so small trailing residuals do not underflow scale.
WITH cancelled_residuals(name, vals) AS (
	VALUES
		('residual_1e_100', ARRAY[[1e308,-1e308,1e-100]]::float8[]),
		('residual_1e_300', ARRAY[[1e308,-1e308,1e-300]]::float8[]),
		('partial_cancel', ARRAY[[(2::float8 ^ 1020), -(2::float8 ^ 1020) + (2::float8 ^ 970), -(2::float8 ^ 970), 1e-100]]::float8[])
)
SELECT name, ST_DumpValues(ST_BlockReduce(
	ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(array_length(vals, 2), 1, 0, 0, 1), '64BF'::text, 0),
		1, 1, 1, vals),
	array_length(vals, 2), 1, 'sum'), 1)
FROM cancelled_residuals
ORDER BY name;

SELECT 'bandless', ST_Width(rast), ST_Height(rast), ST_NumBands(rast)
FROM (SELECT ST_BlockReduce(ST_MakeEmptyRaster(3, 2, 0, 0, 1), 2, 1, 'sum') AS rast) AS bandless;
SELECT 'null', ST_BlockReduce(NULL::raster, 2, 2, 'sum') IS NULL;

SELECT ST_BlockReduce(rast, 0, 2, 'sum') FROM block_raster;
SELECT ST_BlockReduce(rast, 2, -1, 'sum') FROM block_raster;
SELECT ST_BlockReduce(rast, 2, 2, 'mode') FROM block_raster;

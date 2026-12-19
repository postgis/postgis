SET client_min_messages TO warning;

-- UMM and LoG impulse response + amount option
WITH src AS (
	SELECT ST_SetValue(
		ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 1, -9999),
		3, 3, 5
	) AS rast
)
SELECT 'umm_default', round(ST_Value(ST_Sharpen(rast), 3, 3)::numeric, 6),
       'umm_edge', round(ST_Value(ST_Sharpen(rast, method => 'UMM'), 1, 1)::numeric, 6),
       'umm_half', round(ST_Value(ST_Sharpen(rast, 'UMM', ARRAY[E'\tamount = 0.5 ']), 3, 3)::numeric, 6),
       'umm_zero', ST_Value(ST_Sharpen(rast, 'umm', ARRAY['AMOUNT=0']), 3, 3),
       'log_default', ST_Value(ST_Sharpen(rast, 'lOg'), 3, 3),
       'log_diag', ST_Value(ST_Sharpen(rast, 'LoG'), 2, 2),
       'log_half', ST_Value(ST_Sharpen(rast, 'LoG', ARRAY['amount=0.5']), 3, 3)
FROM src;

-- Band selection, output pixeltype inference & clamping, NULL/empty rasters
WITH src AS (
	SELECT ST_SetValues(
		ST_AddBand(
			ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 0, 0),
			2, '16BSI', 1, -9999
		),
		2, 1, 1, ARRAY[[1,1,1],[1,5,1],[1,1,1]]::double precision[][]
	) AS rast,
	ST_SetValue(
		ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 10, NULL),
		2, 2, 250
	) AS hi
)
SELECT 'band2_8bui', ST_BandPixelType(ST_Sharpen(rast, 2, '8BUI', 'UMM'), 1),
       ST_Value(ST_Sharpen(rast, 2, '8BUI', 'UMM'), 2, 2),
       'band2_nullpix', ST_BandPixelType(ST_Sharpen(rast, 2, NULL::text, 'UMM'), 1),
       'null_band', ST_BandPixelType(ST_Sharpen(rast, NULL, NULL, 'UMM'), 1),
       'clamp_hi', ST_Value(ST_Sharpen(hi, 1, '8BUI', 'UMM', ARRAY['amount=1']), 2, 2),
       'null_rast', ST_Sharpen(NULL::raster) IS NULL,
       'empty_rast', ST_IsEmpty(ST_Sharpen(ST_MakeEmptyRaster(0, 0, 0, 0, 1)))
FROM src;

-- NODATA preservation & IDW interpolation reusing st_invdistweight4ma
WITH src AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 300, -9999),
		1, 2, 2, ARRAY[[200, 220, 200], [210, NULL, 230], [200, 240, 200]]::double precision[][]
	) AS rast,
	ST_SetValue(
		ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 4, 0),
		2, 2, NULL
	) AS b8
)
SELECT 'nodata_false', ST_Value(ST_Sharpen(rast, 1, '32BF', 'UMM', NULL, FALSE), 3, 3) IS NULL,
       'nodata_true', round(ST_Value(ST_Sharpen(rast, 1, '32BF', 'UMM', NULL, TRUE), 3, 3)::numeric, 6),
       'idw_type_preserve', ST_BandPixelType(ST_Sharpen(b8, 1, NULL, 'UMM', NULL, TRUE), 1),
       ST_Value(ST_Sharpen(b8, 1, NULL, 'UMM', NULL, TRUE), 2, 2),
       'valid_zero_preserved', ST_Count(ST_Sharpen(ST_SetValue(b8, 2, 2, 2), 1, '8BUI', 'UMM')) = 9
FROM src;

-- Large contrast and extreme flat stability + metadata preservation
WITH src AS (
	SELECT ST_SetValue(
		ST_AddBand(ST_MakeEmptyRaster(5, 5, 18000000, 10000000, 0.01, -0.01, 0.001, -0.003, 3857),
			1, '64BF', 1e308, -1),
		3, 3, -1e308
	) AS rast,
	ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), 1, '64BF', 1e308, -1) AS flat
)
SELECT 'flat_1e308', ST_Value(ST_Sharpen(flat, 1, '64BF', 'UMM'), 2, 2) = 1e308,
       'log_large_contrast', round((ST_Value(ST_Sharpen(rast, 1, '64BF', 'LoG', ARRAY['amount=0.125']), 3, 3) / 1e308)::numeric, 6),
       'meta_preserved', ST_MetaData(ST_Sharpen(rast, 1, '64BF', 'LoG', ARRAY['amount=0.125'])) = ST_MetaData(rast)
FROM src;

-- Error cases
WITH src AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 1, -9999) AS rast
)
SELECT ST_Sharpen(rast, method => 'unknown') FROM src;

WITH src AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 1, -9999) AS rast
)
SELECT ST_Sharpen(rast, 1, '32BF', 'UMM', ARRAY['radius=2']) FROM src;

WITH src AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 1, -9999) AS rast
)
SELECT ST_Sharpen(rast, 1, '32BF', 'UMM', ARRAY['amount=Infinity']) FROM src;

WITH src AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 1, -9999) AS rast
)
SELECT ST_Sharpen(rast, 1, '32BF', 'UMM', ARRAY['amount=-0.1']) FROM src;

WITH src AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 1, -9999) AS rast
)
SELECT ST_Sharpen(rast, 1, '32BF', 'UMM', ARRAY['amount=NaN']) FROM src;

SELECT ST_Sharpen(
	ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 0, 1, -1, 0, 0, 0), 1, '64BF', 1e305, -1), 2, 3, -9e305),
	1, '64BF', 'LoG', ARRAY['amount=1438.5']
);

SELECT ST_Sharpen(
	ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(5, 1, 0, 0, 1, -1, 0, 0, 0), 1, '4BUI', 0, 15),
		1, 1, 1, ARRAY[[0, 1, 2, 3, NULL]]::double precision[][]),
	1, '2BUI', 'UMM', ARRAY['amount=0']
);

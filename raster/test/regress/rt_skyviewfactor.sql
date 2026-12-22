SET client_min_messages TO warning;

-- 1. Flat plane has SVF == 1.0 everywhere including border pixels
WITH flat AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 10, -9999) AS rast
)
SELECT 'flat_count', ST_Count(ST_SkyViewFactor(rast)) = 25,
       'flat_min', (ST_SummaryStats(ST_SkyViewFactor(rast))).min,
       'flat_max', (ST_SummaryStats(ST_SkyViewFactor(rast))).max
FROM flat;

-- 2. Pit vs flat vs peak: SVF_pit < SVF_flat == 1.0, SVF_peak == 1.0
WITH dems AS (
	SELECT
		ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 0, -9999) AS flat,
		ST_SetValue(
			ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 1, -9999),
			2, 2, 0.0
		) AS pit,
		ST_SetValue(
			ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 0, -9999),
			2, 2, 5.0
		) AS peak
)
SELECT 'svf_flat', ST_Value(ST_SkyViewFactor(flat, 1, '32BF', 8), 2, 2),
       'svf_peak', ST_Value(ST_SkyViewFactor(peak, 1, '32BF', 8), 2, 2),
       'svf_pit_8', round(ST_Value(ST_SkyViewFactor(pit, 1, '32BF', 8), 2, 2)::numeric, 4),
       'svf_pit_4', round(ST_Value(ST_SkyViewFactor(pit, 1, '32BF', 4), 2, 2)::numeric, 4),
       'svf_pit_lt_flat', ST_Value(ST_SkyViewFactor(pit, 1, '32BF', 16), 2, 2) < ST_Value(ST_SkyViewFactor(flat, 1, '32BF', 16), 2, 2),
       'svf_scale_2', round(ST_Value(ST_SkyViewFactor(pit, 1, '32BF', 8, NULL, 2.0), 2, 2)::numeric, 4)
FROM dems;

-- 3. max_distance bounds search radius
WITH bowl AS (
	SELECT ST_SetValue(
		ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 4, -9999),
		3, 3, 0.0
	) AS rast
)
-- Make inner 3x3 ring height 1, outer ring height 4, center (3,3) height 0
, terraced AS (
	SELECT ST_SetValues(
		ST_SetValue(rast, 3, 3, 0.0),
		1, 2, 2, ARRAY[[1,1,1],[1,0,1],[1,1,1]]::double precision[][]
	) AS rast
	FROM bowl
)
SELECT 'md_1_5', round(ST_Value(ST_SkyViewFactor(terraced.rast, 1, '32BF', 8, 1.5), 3, 3)::numeric, 4),
       'md_full', round(ST_Value(ST_SkyViewFactor(terraced.rast, 1, '32BF', 8, NULL), 3, 3)::numeric, 4),
       'md_reduces', ST_Value(ST_SkyViewFactor(terraced.rast, 1, '32BF', 8, NULL), 3, 3) < ST_Value(ST_SkyViewFactor(terraced.rast, 1, '32BF', 8, 1.5), 3, 3)
FROM terraced;

-- 4. NODATA preservation, multi-band, metadata preservation, NULL/empty
WITH src AS (
	SELECT ST_SetValues(
		ST_AddBand(
			ST_AddBand(ST_MakeEmptyRaster(3, 3, 10, 20, 2, -2, 0, 0, 3857), 1, '8BUI', 0, 255),
			2, '32BF', 1, -9999
		),
		2, 1, 1, ARRAY[[NULL, 1, 1], [1, 0, 1], [1, 1, 1]]::double precision[][]
	) AS rast,
	ST_SetValue(
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', -9999, -9999),
		1, 1, -9999
	) AS all_nd
)
SELECT 'nd_preserved', ST_Value(ST_SkyViewFactor(rast, 2, '32BF', 4), 1, 1) IS NULL,
       'nd_center_4', round(ST_Value(ST_SkyViewFactor(rast, 2, '32BF', 4), 2, 2)::numeric, 4),
       'align_preserved', ST_SameAlignment(ST_SkyViewFactor(rast, 2, '32BF', 8), rast)
           AND ST_Width(ST_SkyViewFactor(rast, 2, '32BF', 8)) = ST_Width(rast)
           AND ST_Height(ST_SkyViewFactor(rast, 2, '32BF', 8)) = ST_Height(rast),
       'all_nd', ST_BandIsNoData(ST_SkyViewFactor(all_nd), 1),
       'null_rast', ST_SkyViewFactor(NULL::raster) IS NULL,
       'empty_rast', ST_IsEmpty(ST_SkyViewFactor(ST_MakeEmptyRaster(0, 0, 0, 0, 1))),
       'missing_band', ST_IsEmpty(ST_SkyViewFactor(rast, 5))
FROM src;

-- 5. Error cases
WITH src AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(3, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 0, -9999),
		1, 1, 1, ARRAY[[NULL, 1.0, 0.0]]::double precision[][]
	) AS nd_rast
)
SELECT ST_SkyViewFactor(nd_rast, 1, '1BB', 4) FROM src;

SELECT ST_SkyViewFactor(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '32BF', 0, -9999), 0);
SELECT ST_SkyViewFactor(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '32BF', 0, -9999), 1, 'BADTYPE');
SELECT ST_SkyViewFactor(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '32BF', 0, -9999), 1, '32BF', 0);
SELECT ST_SkyViewFactor(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '32BF', 0, -9999), 1, '32BF', -4);
SELECT ST_SkyViewFactor(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '32BF', 0, -9999), 1, '32BF', 16, 0.0);
SELECT ST_SkyViewFactor(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '32BF', 0, -9999), 1, '32BF', 16, NULL, 0.0);
SELECT ST_SkyViewFactor(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 0, 0, 0, 0, 0), 1, '32BF', 0, -9999));

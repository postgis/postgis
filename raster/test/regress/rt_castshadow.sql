SET client_min_messages TO warning;

-- 1. Flat plane is fully lit everywhere including border pixels
WITH flat AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 10, -9999) AS rast
)
SELECT 'flat_count', ST_Count(ST_CastShadow(rast)) = 25,
       'flat_min', (ST_SummaryStats(ST_CastShadow(rast))).min,
       'flat_max', (ST_SummaryStats(ST_CastShadow(rast))).max
FROM flat;

-- 2. Simple ridge casting known shadow at 45 deg and low altitude (West 270 deg)
WITH ridge AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(6, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 0, -9999),
		1, 2, 1, ARRAY[[2.0]]::double precision[][]
	) AS rast
)
SELECT 'west_45', ST_DumpValues(ST_CastShadow(rast, 1, '32BF', 270.0, 45.0, 255.0, 1.0, 0.0)),
       'west_20', ST_DumpValues(ST_CastShadow(rast, 1, '32BF', 270.0, 20.0, 255.0, 1.0, 0.0)),
       'east_45', ST_DumpValues(ST_CastShadow(rast, 1, '32BF', 90.0, 45.0, 255.0, 1.0, 0.0)),
       'scale_2', ST_DumpValues(ST_CastShadow(rast, 1, '32BF', 270.0, 45.0, 255.0, 2.0, 0.0)),
       'max_dist_1_5', ST_DumpValues(ST_CastShadow(rast, 1, '32BF', 270.0, 45.0, 255.0, 1.0, 0.0, 1.5))
FROM ridge;

-- 3. North (0 deg), South (180 deg), and NW (315 deg) azimuth conventions
WITH peak AS (
	SELECT ST_SetValue(
		ST_AddBand(ST_MakeEmptyRaster(4, 4, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 0, -9999),
		2, 2, 3.0
	) AS rast
)
SELECT 'north_shadow', ST_Value(ST_CastShadow(rast, 1, '32BF', 0.0, 45.0), 2, 3),
       'north_lit', ST_Value(ST_CastShadow(rast, 1, '32BF', 0.0, 45.0), 2, 1),
       'south_shadow', ST_Value(ST_CastShadow(rast, 1, '32BF', 180.0, 45.0), 2, 1),
       'nw_shadow', ST_Value(ST_CastShadow(rast, 1, '32BF', 315.0, 45.0), 3, 3),
       'nw_lit', ST_Value(ST_CastShadow(rast, 1, '32BF', 315.0, 45.0), 1, 1)
FROM peak;

-- 4. Penumbra smoothstep transition [hor_deg - penumbra, hor_deg + penumbra]
WITH ridge AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(6, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 0, -9999),
		1, 2, 1, ARRAY[[2.0]]::double precision[][]
	) AS rast
)
SELECT 'penumbra_5',
       round(ST_Value(ST_CastShadow(rast, 1, '32BF', 270.0, 45.0, 100.0, 1.0, 5.0), 3, 1)::numeric, 4) AS px3,
       round(ST_Value(ST_CastShadow(rast, 1, '32BF', 270.0, 45.0, 100.0, 1.0, 5.0), 4, 1)::numeric, 4) AS px4,
       round(ST_Value(ST_CastShadow(rast, 1, '32BF', 270.0, 45.0, 100.0, 1.0, 5.0), 5, 1)::numeric, 4) AS px5,
       round(ST_Value(ST_CastShadow(rast, 1, '32BF', 270.0, 45.0, 100.0, 1.0, 15.0), 5, 1)::numeric, 4) AS px5_wide
FROM ridge;

-- 5. NODATA preservation, multi-band, pixeltype clamping, metadata preservation
WITH src AS (
	SELECT ST_SetValues(
		ST_AddBand(
			ST_AddBand(ST_MakeEmptyRaster(4, 1, 10, 20, 2, -2, 0, 0, 3857), 1, '8BUI', 0, 255),
			2, '32BF', 0, -9999
		),
		2, 1, 1, ARRAY[[NULL, 4.0, 0.0, 0.0]]::double precision[][]
	) AS rast,
	ST_SetValue(
		ST_AddBand(ST_MakeEmptyRaster(3, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', -9999, -9999),
		1, 1, -9999
	) AS all_nd
)
SELECT 'nd_8bui', ST_DumpValues(ST_CastShadow(rast, 2, '8BUI', 270.0, 45.0)),
       'nd_nullpix', ST_BandPixelType(ST_CastShadow(rast, 2, NULL::text, 270.0, 45.0), 1),
       'nd_align', ST_SameAlignment(ST_CastShadow(rast, 2, '8BUI'), rast)
           AND ST_Width(ST_CastShadow(rast, 2, '8BUI')) = ST_Width(rast)
           AND ST_Height(ST_CastShadow(rast, 2, '8BUI')) = ST_Height(rast),
       'all_nd', ST_BandIsNoData(ST_CastShadow(all_nd), 1),
       'null_rast', ST_CastShadow(NULL::raster) IS NULL,
       'empty_rast', ST_IsEmpty(ST_CastShadow(ST_MakeEmptyRaster(0, 0, 0, 0, 1))),
       'missing_band', ST_IsEmpty(ST_CastShadow(rast, 5))
FROM src;

-- 6. Error cases
WITH src AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(4, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 0, -9999),
		1, 1, 1, ARRAY[[NULL, 2.0, 0.0, 0.0]]::double precision[][]
	) AS nd_rast
)
SELECT ST_CastShadow(nd_rast, 1, '1BB', 270.0, 45.0, 1.0) FROM src;

SELECT ST_CastShadow(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '32BF', 0, -9999), 0);
SELECT ST_CastShadow(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '32BF', 0, -9999), 1, 'BADTYPE');
SELECT ST_CastShadow(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '32BF', 0, -9999), 1, '32BF', 315.0, 45.0, 255.0, 0.0);
SELECT ST_CastShadow(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '32BF', 0, -9999), 1, '32BF', 315.0, 45.0, 255.0, 1.0, -0.5);
SELECT ST_CastShadow(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '32BF', 0, -9999), 1, '32BF', 315.0, 45.0, 255.0, 1.0, 0.0, 0.0);
SELECT ST_CastShadow(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '32BF', 0, -9999), 1, '32BF', 315.0, 45.0, -1.0);
SELECT ST_CastShadow(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 0, 0, 0, 0, 0), 1, '32BF', 0, -9999));

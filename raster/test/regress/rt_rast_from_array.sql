CREATE TEMP TABLE array_raster_ref AS
SELECT ST_AddBand(ST_MakeEmptyRaster(3, 2, 10, 20, 2, -3, 0.25, -0.5, 4326),
                  '8BUI'::text, 42, 0) AS ref;

WITH built AS (
  SELECT ST_RastFromArray(ARRAY[[1.5, 2, 3], [4, 5, 6]]::float8[], ref) AS rast
  FROM array_raster_ref
)
SELECT 'defaults', ST_DumpValues(rast, 1), ST_BandPixelType(rast, 1),
       ST_BandNoDataValue(rast, 1) IS NULL, metadata.*
FROM built CROSS JOIN LATERAL ST_Metadata(rast) AS metadata;

WITH built AS (
  SELECT ST_RastFromArray(ARRAY[[0, NULL, 3], [4, 5, 254]]::float8[],
                          ref, '8BUI', 255) AS rast
  FROM array_raster_ref
)
SELECT 'nodata', ST_DumpValues(rast, 1), ST_DumpValues(rast, 1, false),
       ST_BandPixelType(rast, 1), ST_BandNoDataValue(rast, 1)
FROM built;

SELECT ST_RastFromArray(ARRAY[]::float8[], ref) FROM array_raster_ref;
SELECT ST_RastFromArray(ARRAY[1, 2, 3, 4, 5, 6]::float8[], ref) FROM array_raster_ref;
SELECT ST_RastFromArray(ARRAY[[1, 2, 3]]::float8[], ref) FROM array_raster_ref;
SELECT ST_RastFromArray(ARRAY[[1, 2], [3, 4]]::float8[], ref) FROM array_raster_ref;
SELECT ST_RastFromArray(ARRAY[[1, NULL, 3], [4, 5, 6]]::float8[], ref) FROM array_raster_ref;
SELECT ST_RastFromArray(ARRAY[[1e-8, NULL, 2]]::float8[], ST_MakeEmptyRaster(3, 1, 0, 0, 1), nodataval => 0);
SELECT ST_RastFromArray(ARRAY[[0, NULL, 2]]::float8[], ST_MakeEmptyRaster(3, 1, 0, 0, 1), '8BUI', -1);

-- Band 1 excludes both NULL and the explicit marker 255. Band 2 is all data.
WITH tiles AS (
  SELECT ST_AddBand(ST_RastFromArray(vals, ref, '8BUI', 255), '8BUI'::text, 99) AS rast
  FROM array_raster_ref
  CROSS JOIN (VALUES (ARRAY[[1, NULL, 3], [4, 5, 6]]::float8[]),
                     (ARRAY[[255, 8, 9], [10, 11, 12]]::float8[])) AS pixels(vals)
), stats AS (
  SELECT ST_SummaryStatsAgg(rast) AS short_stats,
         ST_SummaryStatsAgg(rast, 1, true) AS full_stats,
         ST_CountAgg(rast) AS short_count, ST_CountAgg(rast, 1, true) AS full_count,
         ST_CountAgg(rast, NULL) AS null_flag_count
  FROM tiles
)
SELECT 'short aggregates', short_stats = full_stats, (short_stats).count, (short_stats).sum,
       short_count = full_count, short_count, null_flag_count
FROM stats;

SELECT 'empty stats', ST_SummaryStatsAgg(ref) IS NULL FROM array_raster_ref WHERE false;
SELECT ST_CountAgg(ref) FROM array_raster_ref WHERE false;

DROP TABLE array_raster_ref;

-- Direct
\echo clamp
SELECT srid, scale_x::numeric(16, 10), scale_y::numeric(16, 10), blocksize_x, blocksize_y, same_alignment, regular_blocking, num_bands, pixel_types, nodata_values::numeric(16,10)[], out_db, ST_AsEWKT(extent) FROM raster_columns WHERE r_table_name = 'pixel_type_clamp' AND r_raster_column = 'rast';
SELECT ST_BandPixelType(rast, 1), ST_Value(rast, 1, 1, 1) FROM pixel_type_clamp WHERE rid = 1;
SELECT ST_BandPixelType(rast, 2), ST_Value(rast, 2, 90, 50) FROM pixel_type_clamp WHERE rid = 1;
SELECT ST_BandPixelType(rast, 3), ST_Value(rast, 3, 45, 25) FROM pixel_type_clamp WHERE rid = 1;

\echo band_subset
SELECT num_bands, pixel_types FROM raster_columns WHERE r_table_name = 'pixel_type_band_subset' AND r_raster_column = 'rast';
SELECT ST_Value(rast, 1, 1, 1), ST_Value(rast, 2, 90, 50) FROM pixel_type_band_subset WHERE rid = 1;

\echo narrow_nodata
SELECT srid, num_bands, pixel_types, nodata_values::numeric(16,10)[], out_db FROM raster_columns WHERE r_table_name = 'pixel_type_narrow_nodata' AND r_raster_column = 'rast';
SELECT ST_BandPixelType(rast, 1), ST_BandNoDataValue(rast, 1), ST_Value(rast, 1, 1, 1), ST_Value(rast, 1, 1, 1, FALSE) FROM pixel_type_narrow_nodata WHERE rid = 1;
SELECT ST_BandPixelType(rast, 2), ST_BandNoDataValue(rast, 2), ST_Value(rast, 2, 11, 1), ST_Value(rast, 2, 11, 1, FALSE) FROM pixel_type_narrow_nodata WHERE rid = 1;

\echo signed_clamp
SELECT srid, num_bands, pixel_types, nodata_values::numeric(16,10)[], out_db FROM raster_columns WHERE r_table_name = 'pixel_type_signed_clamp' AND r_raster_column = 'rast';
SELECT ST_BandPixelType(rast, 1),
       ST_BandNoDataValue(rast, 1),
       ST_Value(rast, 1, 1, 1), ST_Value(rast, 1, 1, 1, FALSE),
       ST_Value(rast, 1, 2, 1), ST_Value(rast, 1, 2, 1, FALSE),
       ST_Value(rast, 1, 3, 1), ST_Value(rast, 1, 3, 1, FALSE),
       ST_Value(rast, 1, 4, 1), ST_Value(rast, 1, 4, 1, FALSE)
FROM pixel_type_signed_clamp WHERE rid = 1;

\echo u16_to_u8_plus_append
SELECT ST_BandPixelType(rast, 1), ST_BandNoDataValue(rast, 1), ST_DumpValues(rast, 1),
       ST_BandPixelType(rast, 2), ST_BandNoDataValue(rast, 2), ST_DumpValues(rast, 2)
FROM pixel_type_u16_to_u8;

\echo float_narrow
SELECT ST_BandPixelType(rast, 1), ST_BandNoDataValue(rast, 1) > 1e19 FROM pixel_type_float_narrow;
SELECT count(*), count(ST_Value(rast, 1, 1, 1)), count(ST_Value(rast, 1, 2, 1)) FROM pixel_type_float_narrow;

\echo float_upcast
SELECT ST_BandPixelType(rast, 1), round(ST_BandNoDataValue(rast, 1)::numeric, 1), ST_Value(rast, 1, 1, 1) IS NULL, ST_Value(rast, 1, 2, 1) FROM pixel_type_float_upcast;

\echo infinite_nodata
SELECT ST_BandPixelType(rast, 1), ST_BandNoDataValue(rast, 1) = 'Infinity'::float8,
       ST_Value(rast, 1, 1, 1) IS NULL,
       ST_Value(rast, 1, 2, 1) BETWEEN 3e38 AND 4e38
FROM pixel_type_infinite_nodata;

\echo padded_tiles
SELECT num_bands, pixel_types, nodata_values::numeric(16,10)[], out_db FROM raster_columns WHERE r_table_name = 'pixel_type_padded_tiles' AND r_raster_column = 'rast';
SELECT ST_BandPixelType(rast, 1), ST_BandNoDataValue(rast, 1), ST_Value(rast, 1, 1, 1), ST_Value(rast, 1, 1, 1, FALSE) FROM pixel_type_padded_tiles WHERE rid = 1;
SELECT ST_BandPixelType(rast, 1), ST_BandNoDataValue(rast, 1), ST_Value(rast, 1, 50, 1), ST_Value(rast, 1, 50, 1, FALSE) FROM pixel_type_padded_tiles WHERE rid = 2;

\echo aligned_overview
SELECT ST_BandPixelType(rast, 1), ST_BandNoDataValue(rast, 1), ST_Value(rast, 1, 1, 1), ST_Value(rast, 1, 1, 1, FALSE), ST_Value(rast, 1, 2, 1) FROM o_3_pixel_type_aligned_overview ORDER BY rid DESC LIMIT 1;

\echo avg_overview
SELECT ST_BandPixelType(rast, 1), ST_BandNoDataValue(rast, 1), ST_DumpValues(rast, 1) FROM o_2_pixel_type_avg_overview;

\echo tile_origin
WITH first_tiles AS (
    SELECT 'base' AS level, rast FROM pixel_type_tile_origin WHERE rid = 1
    UNION ALL
    SELECT 'overview', rast FROM o_2_pixel_type_tile_origin WHERE rid = 1
)
SELECT level, ST_BandPixelType(rast, 1), ST_BandNoDataValue(rast, 1),
       ST_Value(rast, 1, 1, 1) IS NULL,
       ST_Value(rast, 1, 1, 1, FALSE),
       ST_Value(rast, 1, 10, 10)
FROM first_tiles
ORDER BY level;

\echo half_carry
SELECT ST_BandPixelType(rast, 1), ST_BandNoDataValue(rast, 1), ST_DumpValues(rast, 1)
FROM pixel_type_half_carry;

\echo fractional_nodata
SELECT ST_BandNoDataValue(rast, 1), ST_DumpValues(rast, 1)
FROM pixel_type_fractional_nodata;

-- SQL reprojection
\echo projected_subbyte
SELECT ST_SRID(rast), ST_BandPixelType(rast, 1), ST_BandNoDataValue(rast, 1),
       ST_Value(rast, 1, 1, 1) IS NULL, ST_Value(rast, 1, 2, 1),
       file_id, filename LIKE '%inf_nd.vrt'
FROM pixel_type_projected_subbyte;

\echo projected_u8
SELECT ST_SRID(rast), ST_BandPixelType(rast, 1), ST_BandNoDataValue(rast, 1), ST_DumpValues(rast, 1)
FROM pixel_type_projected_u8;

-- Client warp and COPY
\echo warp_nodata
SELECT ST_SRID(rast), ST_BandPixelType(rast, 1), ST_BandNoDataValue(rast, 1), ST_DumpValues(rast, 1)
FROM pixel_type_warp_nodata;

\echo warp_byte_nodata
SELECT ST_SRID(rast), ST_BandNoDataValue(rast, 1), ST_DumpValues(rast, 1),
       ST_Value(rast, 1, 4, 1, false) = ST_BandNoDataValue(rast, 1)
FROM pixel_type_warp_byte_nodata;

\echo warp_float_fallback
SELECT ST_SRID(rast), ST_BandPixelType(rast, 1), ST_BandNoDataValue(rast, 1),
       ST_DumpValues(rast, 1)
FROM pixel_type_warp_float_fallback;

-- Remove the overviews before their base tables.
DROP TABLE o_3_pixel_type_aligned_overview,
           o_2_pixel_type_avg_overview,
           o_2_pixel_type_tile_origin,
           pixel_type_clamp,
           pixel_type_band_subset,
           pixel_type_narrow_nodata,
           pixel_type_signed_clamp,
           pixel_type_u16_to_u8,
           pixel_type_float_narrow,
           pixel_type_float_upcast,
           pixel_type_infinite_nodata,
           pixel_type_padded_tiles,
           pixel_type_aligned_overview,
           pixel_type_avg_overview,
           pixel_type_tile_origin,
           pixel_type_half_carry,
           pixel_type_fractional_nodata,
           pixel_type_projected_subbyte,
           pixel_type_projected_u8,
           pixel_type_warp_nodata,
           pixel_type_warp_byte_nodata,
           pixel_type_warp_float_fallback;

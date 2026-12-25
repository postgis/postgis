-- NULL handling (not STRICT so bands DEFAULT NULL works)
SELECT 'null_rast', ST_RadiometricNormalize(NULL, ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0)) IS NULL;
SELECT 'null_ref', ST_RadiometricNormalize(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), NULL) IS NULL;
SELECT 'null_method', ST_RadiometricNormalize(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), NULL) IS NULL;

-- Basic linear, mean_std, histogram, case-insensitivity, extra band 4 preservation, and NODATA
WITH src AS (
    SELECT ST_SetValues(
        ST_SetValues(
            ST_SetValues(
                ST_SetValues(
                    ST_AddBand(
                        ST_AddBand(
                            ST_AddBand(
                                ST_AddBand(
                                    ST_MakeEmptyRaster(4, 2, 0, 0, 1, -1, 0, 0, 32637),
                                    '8BUI'::text, 0, 0),
                                '8BUI'::text, 0, 0),
                            '8BUI'::text, 0, 0),
                        '8BUI'::text, 0, 0),
                    1, 1, 1, ARRAY[[0, 20, 40, 60], [80, 100, 120, 140]]::double precision[][]),
                2, 1, 1, ARRAY[[0, 30, 50, 70], [90, 110, 130, 150]]::double precision[][]),
            3, 1, 1, ARRAY[[0, 40, 60, 80], [100, 120, 140, 160]]::double precision[][]),
        4, 1, 1, ARRAY[[0, 5, 6, 7], [8, 9, 5, 6]]::double precision[][]) AS r
), ref AS (
    SELECT ST_SetValues(
        ST_SetValues(
            ST_SetValues(
                ST_AddBand(
                    ST_AddBand(
                        ST_AddBand(
                            ST_MakeEmptyRaster(4, 2, 0, 0, 1, -1, 0, 0, 32637),
                            '8BUI'::text, 0, 0),
                        '8BUI'::text, 0, 0),
                    '8BUI'::text, 0, 0),
                1, 1, 1, ARRAY[[0, 40, 70, 100], [130, 160, 190, 220]]::double precision[][]),
            2, 1, 1, ARRAY[[0, 45, 75, 105], [135, 165, 195, 225]]::double precision[][]),
        3, 1, 1, ARRAY[[0, 50, 80, 110], [140, 170, 200, 230]]::double precision[][]) AS r
)
SELECT 'linear_default_b1', ST_DumpValues(ST_RadiometricNormalize(src.r, ref.r), 1, true) FROM src, ref
UNION ALL
SELECT 'linear_default_b4', ST_DumpValues(ST_RadiometricNormalize(src.r, ref.r), 4, true) FROM src, ref
UNION ALL
SELECT 'linear_ci_b2', ST_DumpValues(ST_RadiometricNormalize(src.r, ref.r, 'LINEAR', ARRAY[2]), 2, true) FROM src, ref
UNION ALL
SELECT 'linear_subset_b1_untouched', ST_DumpValues(ST_RadiometricNormalize(src.r, ref.r, 'linear', ARRAY[2]), 1, true) FROM src, ref
UNION ALL
SELECT 'mean_std_b1', ST_DumpValues(ST_RadiometricNormalize(src.r, ref.r, 'mean_std'), 1, true) FROM src, ref
UNION ALL
SELECT 'histogram_b1', ST_DumpValues(ST_RadiometricNormalize(src.r, ref.r, 'histogram'), 1, true) FROM src, ref;

-- Different resolution overlap + geotransform/SRID/metadata preservation
WITH hi AS (
    SELECT ST_SetValues(
        ST_AddBand(ST_MakeEmptyRaster(4, 2, 0, 3, 1, -1, 0, 0, 32637), '32BF'::text, -9999, -9999),
        1, 1, 1, ARRAY[[10, 20, 30, 40], [10, 20, 30, 40]]::double precision[][]) AS r
), coarse AS (
    SELECT ST_SetValues(
        ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 4, 2, -2, 0, 0, 32637), '32BF'::text, -9999, -9999),
        1, 1, 1, ARRAY[[30, 70], [30, 70]]::double precision[][]) AS r
), norm AS (
    SELECT ST_RadiometricNormalize(hi.r, coarse.r, 'linear') AS r FROM hi, coarse
)
SELECT 'multires_srid', ST_SRID(r)::text FROM norm
UNION ALL
SELECT 'multires_scale', (ST_ScaleX(r)::text || ',' || ST_ScaleY(r)::text) FROM norm
UNION ALL
SELECT 'multires_vals', ST_DumpValues(r, 1, true)::text FROM norm;

-- Zero overlap returns exact copy
WITH a AS (
    SELECT ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 32637), '8BUI'::text, 77, 0) AS r
), b AS (
    SELECT ST_AddBand(ST_MakeEmptyRaster(2, 2, 100, 100, 1, -1, 0, 0, 32637), '8BUI'::text, 200, 0) AS r
)
SELECT 'zero_overlap', ST_DumpValues(ST_RadiometricNormalize(a.r, b.r), 1, false) FROM a, b;

-- Error cases
SELECT ST_RadiometricNormalize(
    ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 32637), '8BUI'::text, 10, 0),
    ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 4326), '8BUI'::text, 10, 0));

SELECT ST_RadiometricNormalize(
    ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 32637), '8BUI'::text, 10, 0),
    ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 32637), '8BUI'::text, 10, 0),
    'bogus');

SELECT ST_RadiometricNormalize(
    ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 32637), '8BUI'::text, 10, 0),
    ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 32637), '8BUI'::text, 10, 0),
    'linear', ARRAY[1, 1]);

SELECT ST_RadiometricNormalize(
    ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 32637), '8BUI'::text, 10, 0),
    ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 32637), '8BUI'::text, 10, 0),
    'linear', ARRAY[NULL::integer]);

SELECT ST_RadiometricNormalize(
    ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 32637), '8BUI'::text, 10, 0),
    ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 32637), '8BUI'::text, 10, 0),
    'linear', ARRAY[2]);

SELECT ST_RadiometricNormalize(
    ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 32637), '8BUI'::text, 10, 0),
    ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 0, 0, 0, 0, 32637), '8BUI'::text, 10, 0));

SELECT ST_RadiometricNormalize(
    ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 32637), '4BUI'::text, 1, 0),
    ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 32637), '4BUI'::text, 1, 0));

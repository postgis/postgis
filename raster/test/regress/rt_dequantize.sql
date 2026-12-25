SET client_min_messages TO warning;

-- 1. NULL handling and case-insensitive pixeltype parsing
SELECT 'null_rast', ST_Dequantize(NULL::raster) IS NULL,
       'null_pt', ST_Dequantize(ST_AddBand(ST_MakeEmptyRaster(3, 1, 0, 0, 1), 1, '8BUI', 10, NULL), NULL) IS NULL;

-- 2. Single-band 16BSI -> 32BF round-trip, interior smoothing, hard edge preservation
WITH src AS (
    SELECT ST_SetValues(
        ST_AddBand(ST_MakeEmptyRaster(12, 1, 10, 20, 2, -2, 0, 0, 3857), 1, '16BSI', 0, -32768),
        1, 1, 1,
        ARRAY[[10, 10, 11, 11, 12, 12, 14, 14, 15, 15, 16, 16]]::double precision[][]
    ) AS r
), res AS (
    SELECT r, ST_Dequantize(r, '32bf') AS d FROM src
)
SELECT 'dem_pt', ST_BandPixelType(d, 1),
       'dem_grid', ST_Width(d) = 12 AND ST_Height(d) = 1 AND ST_SRID(d) = 3857 AND ST_SameAlignment(d, r),
       'dem_nd', ST_BandNoDataValue(d, 1),
       'dem_roundtrip', (
           SELECT bool_and(round(ST_Value(d, 1, x, 1)) = ST_Value(r, 1, x, 1))
           FROM generate_series(1, 12) AS x
       ),
       'dem_edge_exact', ST_Value(d, 1, 6, 1) = 12 AND ST_Value(d, 1, 7, 1) = 14,
       'dem_smoothed', ST_Value(d, 1, 3, 1) < 11 AND ST_Value(d, 1, 4, 1) > 11
FROM res;

-- 3. Constant and isolated 2-level surfaces stay untouched
WITH src AS (
    SELECT ST_SetValues(
        ST_AddBand(ST_MakeEmptyRaster(6, 1, 0, 0, 1), 1, '8BUI', 0, NULL),
        1, 1, 1, ARRAY[[100, 100, 100, 101, 101, 101]]::double precision[][]
    ) AS r
)
SELECT 'two_level_unchanged', (
    SELECT bool_and(ST_Value(ST_Dequantize(r), 1, x, 1) = ST_Value(r, 1, x, 1))
    FROM generate_series(1, 6) AS x
)
FROM src;

-- 4. 8BUI RGBA -> 16BUI uses exact x257 scaling and leaves alpha untouched
WITH src AS (
    SELECT ST_SetValues(
        ST_SetValues(
            ST_SetValues(
                ST_SetValues(
                    ST_AddBand(
                        ST_AddBand(
                            ST_AddBand(
                                ST_AddBand(ST_MakeEmptyRaster(4, 1, 0, 0, 1), 1, '8BUI', 0, NULL),
                                2, '8BUI', 0, NULL),
                            3, '8BUI', 0, NULL),
                        4, '8BUI', 0, NULL),
                    1, 1, 1, ARRAY[[0, 1, 128, 255]]::double precision[][]),
                2, 1, 1, ARRAY[[0, 1, 128, 255]]::double precision[][]),
            3, 1, 1, ARRAY[[0, 1, 128, 255]]::double precision[][]),
        4, 1, 1, ARRAY[[0, 64, 128, 255]]::double precision[][]
    ) AS r
), res AS (
    SELECT ST_Dequantize(r, '16bui') AS d FROM src
)
SELECT 'rgba_pt', ST_BandPixelType(d, 1),
       'rgba_r', ST_Value(d, 1, 1, 1), ST_Value(d, 1, 2, 1), ST_Value(d, 1, 3, 1), ST_Value(d, 1, 4, 1),
       'rgba_a', ST_Value(d, 4, 1, 1), ST_Value(d, 4, 2, 1), ST_Value(d, 4, 3, 1), ST_Value(d, 4, 4, 1)
FROM res;

-- 5. Optional protect mask preserves z = 0 shoreline cells
WITH src AS (
    SELECT ST_SetValues(
        ST_AddBand(ST_MakeEmptyRaster(9, 1, 0, 0, 1, -1, 0, 0, 0), 1, '16BSI', 0, NULL),
        1, 1, 1, ARRAY[[-1, -1, 0, 0, 0, 0, 0, 1, 1]]::double precision[][]
    ) AS r,
    ST_SetValues(
        ST_AddBand(ST_MakeEmptyRaster(9, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 0, NULL),
        1, 1, 1, ARRAY[[0, 0, 1, 1, 1, 1, 1, 0, 0]]::double precision[][]
    ) AS m
)
SELECT 'prot_unprot_moves', ST_Value(ST_Dequantize(r), 1, 3, 1) < 0,
       'prot_keeps_zero', (
           SELECT bool_and(ST_Value(ST_Dequantize(r, '32BF', m), 1, x, 1) = 0)
           FROM generate_series(3, 7) AS x
       )
FROM src;

-- 6. NODATA barrier and sentinel mapping (8BUI -> 16BUI maps 255 -> 65535 and 7 -> 1799 alongside valid 255)
WITH src AS (
    SELECT ST_SetValues(
        ST_AddBand(ST_MakeEmptyRaster(5, 1, 0, 0, 1), 1, '8BUI', 0, 255),
        1, 1, 1, ARRAY[[10, 10, 255, 11, 12]]::double precision[][]
    ) AS r,
    ST_SetValues(
        ST_AddBand(ST_MakeEmptyRaster(4, 1, 0, 0, 1), 1, '8BUI', 0, 7),
        1, 1, 1, ARRAY[[7, 10, 255, 12]]::double precision[][]
    ) AS r7
)
SELECT 'nd_16bui_val', ST_BandNoDataValue(ST_Dequantize(r, '16BUI'), 1),
       'nd_16bui_is_null', ST_Value(ST_Dequantize(r, '16BUI'), 1, 3, 1) IS NULL,
       'nd7_16bui_val', ST_BandNoDataValue(ST_Dequantize(r7, '16BUI'), 1),
       'nd7_valid_255', ST_Value(ST_Dequantize(r7, '16BUI'), 1, 3, 1),
       'nd7_is_null', ST_Value(ST_Dequantize(r7, '16BUI'), 1, 1, 1) IS NULL
FROM src;

-- 6b. Exact J2 residual vectors, blue-only endpoint pinning, alpha NODATA barrier, and float protect masks
WITH j2 AS (
    SELECT
        ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(4, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 0, NULL),
                     1, 1, 1, ARRAY[[10, 11, 11, 12]]::double precision[][]) AS v1,
        ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(4, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 0, NULL),
                     1, 1, 1, ARRAY[[10, 10, 11, 12]]::double precision[][]) AS v2,
        ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(5, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 0, NULL),
                     1, 1, 1, ARRAY[[10, 11, 11, 11, 12]]::double precision[][]) AS v3,
        ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(5, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 0, NULL),
                     1, 1, 1, ARRAY[[1, 0, 0, 0, 1]]::double precision[][]) AS m3
)
SELECT 'j2_vec1',
       ARRAY(SELECT round((ST_Value(ST_Dequantize(v1), 1, x, 1) - ST_Value(v1, 1, x, 1))::numeric * 65536)::int
             FROM generate_series(1, 4) x) = ARRAY[32640, -13653, 13653, -32640]
FROM j2
UNION ALL
SELECT 'j2_vec2',
       ARRAY(SELECT round((ST_Value(ST_Dequantize(v2), 1, x, 1) - ST_Value(v2, 1, x, 1))::numeric * 65536)::int
             FROM generate_series(1, 4) x) = ARRAY[10923, 29127, -3598, -32640]
FROM j2
UNION ALL
SELECT 'j2_vec3',
       ARRAY(SELECT round((ST_Value(ST_Dequantize(v3, '32BF', m3), 1, x, 1) - ST_Value(v3, 1, x, 1))::numeric * 65536)::int
             FROM generate_series(1, 5) x) = ARRAY[0, -31554, 0, 31554, 0]
FROM j2;

WITH rgb AS (
    SELECT ST_SetValues(
        ST_SetValues(
            ST_SetValues(
                ST_AddBand(
                    ST_AddBand(
                        ST_AddBand(ST_MakeEmptyRaster(6, 1, 0, 0, 1), 1, '8BUI', 0, NULL),
                        2, '8BUI', 0, NULL),
                    3, '8BUI', 0, NULL),
                1, 1, 1, ARRAY[[10, 11, 12, 12, 13, 14]]::double precision[][]),
            2, 1, 1, ARRAY[[10, 11, 12, 12, 13, 14]]::double precision[][]),
        3, 1, 1, ARRAY[[10, 11, 12, 14, 15, 16]]::double precision[][]
    ) AS r
), rgba AS (
    SELECT ST_SetValues(
        ST_SetValues(
            ST_SetValues(
                ST_SetValues(
                    ST_AddBand(
                        ST_AddBand(
                            ST_AddBand(
                                ST_AddBand(ST_MakeEmptyRaster(5, 1, 0, 0, 1), 1, '8BUI', 0, NULL),
                                2, '8BUI', 0, NULL),
                            3, '8BUI', 0, NULL),
                        4, '8BUI', 0, 0),
                    1, 1, 1, ARRAY[[10, 10, 11, 11, 12]]::double precision[][]),
                2, 1, 1, ARRAY[[10, 10, 11, 11, 12]]::double precision[][]),
            3, 1, 1, ARRAY[[10, 10, 11, 11, 12]]::double precision[][]),
        4, 1, 1, ARRAY[[255, 255, 0, 255, 255]]::double precision[][]
    ) AS r
), infmask AS (
    SELECT ST_SetValues(
        ST_AddBand(ST_MakeEmptyRaster(4, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 0, NULL),
        1, 1, 1, ARRAY[[10, 11, 11, 12]]::double precision[][]
    ) AS r,
    -- 4x1 32BF raster with true IEEE +Infinity NODATA and pixel 3 = +Infinity
    '0100000100000000000000F03F000000000000F0BF000000000000000000000000000000000000000000000000000000000000000000000000040001004A0000807F00000000000000000000807F00000000'::raster AS m,
    -- 16BF mask initialized to NODATA=0 then set to 2^-24 (leaves cached isnodata=true under FLT_EQ)
    ST_SetValue(
        ST_AddBand(ST_MakeEmptyRaster(4, 1, 0, 0, 1, -1, 0, 0, 0), 1, '16BF', 0, 0),
        1, 3, 1, power(2.0, -24)
    ) AS h16
)
SELECT 'blue_gate_pinned',
       ST_Value(ST_Dequantize(r, '16BUI'), 1, 3, 1) = 3084
       AND ST_Value(ST_Dequantize(r, '16BUI'), 1, 4, 1) = 3084
       AND ST_Value(ST_Dequantize(r, '16BUI'), 2, 3, 1) = 3084
       AND ST_Value(ST_Dequantize(r, '16BUI'), 2, 4, 1) = 3084
       AND ST_Value(ST_Dequantize(r, '16BUI'), 3, 3, 1) = 3084
       AND ST_Value(ST_Dequantize(r, '16BUI'), 3, 4, 1) = 3598
FROM rgb
UNION ALL
SELECT 'alpha_nd_barrier',
       ST_Value(ST_Dequantize(r, '16BUI'), 1, 1, 1) = 2570
       AND ST_Value(ST_Dequantize(r, '16BUI'), 1, 2, 1) = 2570
FROM rgba
UNION ALL
SELECT 'inf_nd_unpinned',
       round((ST_Value(ST_Dequantize(r, '32BF', m), 1, 3, 1) - 11.0)::numeric * 65536) = 13653
FROM infmask
UNION ALL
SELECT 'f16_subnormal_pinned',
       ST_Value(ST_Dequantize(r, '32BF', h16), 1, 3, 1) = 11.0
FROM infmask;

-- 6c. Multi-band RGB/RGBA 8BUI and 16BUI -> 32BF (default pixeltype)
WITH rgba8 AS (
    SELECT ST_SetValues(
        ST_SetValues(
            ST_SetValues(
                ST_SetValues(
                    ST_AddBand(
                        ST_AddBand(
                            ST_AddBand(
                                ST_AddBand(ST_MakeEmptyRaster(12, 1, 0, 0, 1), 1, '8BUI', 0, NULL),
                                2, '8BUI', 0, NULL),
                            3, '8BUI', 0, NULL),
                        4, '8BUI', 0, 0),
                    1, 1, 1, ARRAY[[100, 100, 100, 101, 101, 101, 102, 102, 102, 103, 103, 103]]::double precision[][]),
                2, 1, 1, ARRAY[[100, 100, 100, 101, 101, 101, 102, 102, 102, 103, 103, 103]]::double precision[][]),
            3, 1, 1, ARRAY[[100, 100, 100, 101, 101, 101, 102, 102, 102, 103, 103, 103]]::double precision[][]),
        4, 1, 1, ARRAY[[128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128]]::double precision[][]
    ) AS r
), res8 AS (
    SELECT r, ST_Dequantize(r) AS d FROM rgba8
)
SELECT 'rgba8_32bf',
       ST_BandPixelType(d, 1) = '32BF' AND ST_BandPixelType(d, 4) = '32BF',
       (SELECT bool_and(ST_Value(d, 1, x, 1) BETWEEN 0 AND 255 AND round(ST_Value(d, 1, x, 1)) = ST_Value(r, 1, x, 1))
        FROM generate_series(1, 12) x),
       ST_Value(d, 1, 4, 1) <> 101,
       (SELECT bool_and(ST_Value(d, 4, x, 1) = 128) FROM generate_series(1, 12) x)
FROM res8;

WITH rgba16 AS (
    SELECT ST_SetValues(
        ST_SetValues(
            ST_SetValues(
                ST_SetValues(
                    ST_AddBand(
                        ST_AddBand(
                            ST_AddBand(
                                ST_AddBand(ST_MakeEmptyRaster(12, 1, 0, 0, 1), 1, '16BUI', 0, NULL),
                                2, '16BUI', 0, NULL),
                            3, '16BUI', 0, NULL),
                        4, '16BUI', 0, 0),
                    1, 1, 1, ARRAY[[65531, 65531, 65531, 65532, 65532, 65532, 65533, 65533, 65533, 65534, 65534, 65534]]::double precision[][]),
                2, 1, 1, ARRAY[[65531, 65531, 65531, 65532, 65532, 65532, 65533, 65533, 65533, 65534, 65534, 65534]]::double precision[][]),
            3, 1, 1, ARRAY[[65531, 65531, 65531, 65532, 65532, 65532, 65533, 65533, 65533, 65534, 65534, 65534]]::double precision[][]),
        4, 1, 1, ARRAY[[32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768, 32768, 0, 32768]]::double precision[][]
    ) AS r
), res16 AS (
    SELECT r, ST_Dequantize(r, '32BF') AS d FROM rgba16
)
SELECT 'rgba16_32bf',
       ST_BandPixelType(d, 1) = '32BF' AND ST_BandPixelType(d, 4) = '32BF',
       (SELECT bool_and(ST_Value(d, 1, x, 1) BETWEEN 0 AND 65535 AND round(ST_Value(d, 1, x, 1)) = ST_Value(r, 1, x, 1))
        FROM generate_series(1, 12) x),
       ST_Value(d, 1, 4, 1) <> 65532,
       ST_Value(d, 4, 11, 1) IS NULL AND ST_BandNoDataValue(d, 4) = 0,
       (SELECT bool_and(ST_Value(d, 4, x, 1) = 32768) FROM generate_series(1, 12) x WHERE x <> 11)
FROM res16;

WITH empty_rgba16 AS (
    SELECT ST_Dequantize(
        ST_AddBand(
            ST_AddBand(
                ST_AddBand(
                    ST_AddBand(ST_MakeEmptyRaster(0, 0, 0, 0, 1), 1, '16BUI', 0, 65535),
                    2, '16BUI', 0, 65535),
                3, '16BUI', 0, 65535),
            4, '16BUI', 0, 0),
        '32BF'
    ) AS d
)
SELECT 'empty_rgba16_32bf',
       ST_NumBands(d),
       ST_BandPixelType(d, 1) = '32BF' AND ST_BandPixelType(d, 4) = '32BF',
       ST_BandNoDataValue(d, 1), ST_BandNoDataValue(d, 4)
FROM empty_rgba16;

-- 7. Error cases
SELECT ST_Dequantize(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '8BUI', 0, NULL), '8BUI');
SELECT ST_Dequantize(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '32BF', 0, NULL), '32BF');
SELECT ST_Dequantize(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '16BSI', 0, NULL), '16BUI');
SELECT ST_Dequantize(
    ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '8BUI', 0, NULL), 2, '8BUI', 0, NULL),
    '16BUI'
);
SELECT ST_Dequantize(
    ST_AddBand(ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '16BUI', 0, NULL), 2, '16BUI', 0, NULL), 3, '16BUI', 0, NULL),
    '16BUI'
);
SELECT ST_Dequantize(
    ST_AddBand(ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '16BSI', 0, NULL), 2, '16BSI', 0, NULL), 3, '16BSI', 0, NULL),
    '32BF'
);
SELECT ST_Dequantize(
    ST_AddBand(ST_AddBand(ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '8BUI', 0, NULL), 2, '8BUI', 0, NULL), 3, '8BUI', 0, NULL), 4, '16BUI', 0, NULL),
    '32BF'
);
SELECT ST_Dequantize(
    ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '16BSI', 0, NULL),
    '32BF',
    ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, 1, 0, 0, 0), 1, '8BUI', 0, NULL)
);
SELECT ST_Dequantize(
    ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '16BSI', 0, NULL),
    '32BF',
    ST_AddBand(ST_MakeEmptyRaster(2, 2, 1, 0, 1, -1, 0, 0, 0), 1, '8BUI', 0, NULL)
);

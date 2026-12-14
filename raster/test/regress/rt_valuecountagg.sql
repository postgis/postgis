CREATE TEMP TABLE valuecountagg_tiles (id integer, rast raster);

INSERT INTO valuecountagg_tiles
SELECT id, ST_SetValues(
	ST_AddBand(ST_MakeEmptyRaster(3, 1, 0, 0, 1, -1, 0, 0, 0), 1, '64BF', 0, 0),
	1, 1, 1, values
)
FROM (VALUES
	(1, ARRAY[[1, 1, 2]]::float8[]),
	(2, ARRAY[[1, 0, 3]]::float8[]),
	(3, ARRAY[[4, 4, 4]]::float8[])
) AS tiles(id, values);
INSERT INTO valuecountagg_tiles VALUES (4, NULL);

WITH coverage AS (
	SELECT ST_ValueCountAgg(rast) AS counts FROM valuecountagg_tiles WHERE id <= 2 OR id = 4
)
SELECT value, count, round(percent::numeric, 2)
FROM coverage, LATERAL unnest(counts) ORDER BY value;

WITH coverage AS (
	SELECT ST_ValueCountAgg(rast, 1, ARRAY[1, 3, 12, 1, NULL]::float8[]) AS counts
	FROM valuecountagg_tiles WHERE id IN (1, 2)
)
SELECT value, count, round(percent::numeric, 2)
FROM coverage, LATERAL unnest(counts) ORDER BY value;

WITH coverage AS (
	SELECT ST_ValueCountAgg(rast, 1, false) AS counts
	FROM valuecountagg_tiles WHERE id IN (1, 2)
)
SELECT 'include_nodata', value, count, round(percent::numeric, 3)
FROM coverage, LATERAL unnest(counts) ORDER BY value;

WITH coverage AS (
	SELECT ST_ValueCountAgg(rast, 1, false, ARRAY[0]::float8[]) AS counts
	FROM valuecountagg_tiles WHERE id IN (1, 2)
)
SELECT value, count, round(percent::numeric, 3)
FROM coverage, LATERAL unnest(counts);

WITH coverage AS (
	SELECT ST_ValueCountAgg(rast, 1, true, ARRAY[1.01]::float8[], 0.1) AS counts
	FROM valuecountagg_tiles WHERE id IN (1, 2)
)
SELECT value, count, round(percent::numeric, 2)
FROM coverage, LATERAL unnest(counts);

SELECT 'empty', ST_ValueCountAgg(rast) IS NULL FROM valuecountagg_tiles WHERE false;
SELECT 'null', ST_ValueCountAgg(rast) IS NULL FROM valuecountagg_tiles WHERE id = 4;
SELECT 'all_nodata', ST_ValueCountAgg(
	ST_AddBand(ST_MakeEmptyRaster(3, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 0, 0)
);
WITH tiles AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(2,1,0,0,1),1,'8BUI',val,val) AS rast
	FROM (VALUES (2), (3)) AS nd(val)
)
SELECT 'search_all_nodata',
	ST_ValueCountAgg(rast,1,true,ARRAY[1,2]::float8[]),
	ST_ValueCountAgg(rast,1,false,ARRAY[1,2]::float8[])
FROM tiles;
SELECT 'second_band', ST_ValueCountAgg(ST_AddBand(rast, 2, '8BUI', 11, NULL), 2)
FROM valuecountagg_tiles WHERE id = 1;

SELECT ST_ValueCountAgg(rast, 2) FROM valuecountagg_tiles WHERE id = 1;

WITH pixels AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(4, 1, 0, 0, 1, -1, 0, 0, 0), 1, '64BF', 0, NULL),
		1, 1, 1, ARRAY[[0, '-0', 'NaN', 'NaN']]::float8[]
	) AS rast
)
SELECT 'special_values', ST_ValueCountAgg(rast) FROM pixels;

WITH tile AS (
	SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(3,1,0,0,1),1,'32BF',1,NULL),
		1,1,1,ARRAY[[0.1,0.10000002,0.5]]::float8[]) AS rast,
		ARRAY[0.10000002,0.5,0.1,0.100001]::float8[] AS search
), agg AS (
	SELECT ST_ValueCountAgg(rast,1,true,search) AS filtered
	FROM tile
), comparison AS (
	SELECT a.value, a.count, p.percent = a.percent AS scalar_percent_matches
	FROM tile CROSS JOIN agg CROSS JOIN LATERAL unnest(filtered) AS a
	JOIN LATERAL ST_ValuePercent(rast,1,true,search,0) AS p USING (value)
)
SELECT 'float_search', value, count, scalar_percent_matches
FROM comparison ORDER BY value;

WITH tile AS (
	SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(3,1,0,0,1),1,'32BF',1,NULL),
		1,1,1,ARRAY[[0.1,0.10000002,0.5]]::float8[]) AS rast
), agg AS (
	SELECT ST_ValueCountAgg(rast) AS observed FROM tile
)
SELECT 'float_observed', a.count, a.percent = p.percent AS scalar_percent_matches
FROM tile CROSS JOIN agg CROSS JOIN LATERAL unnest(observed) AS a
JOIN LATERAL ST_ValuePercent(rast,1,true,NULL::float8[],0) AS p USING (value)
ORDER BY a.value;

WITH pixels(id, val) AS (
	VALUES (1, 0.25::float8), (2, 0.25 + 3.0 / 33554432), (3, 0.25 + 6.0 / 33554432)
), tiles AS (
	SELECT id, ST_AddBand(ST_MakeEmptyRaster(1,1,id,0,1),1,'64BF',val,NULL) AS rast
	FROM pixels
), agg AS (
	SELECT ST_ValueCountAgg(rast ORDER BY id) AS ascending,
		ST_ValueCountAgg(rast ORDER BY id DESC) AS descending
	FROM tiles
)
SELECT 'float_groups', ascending = descending,
	ARRAY(SELECT count FROM unnest(ascending)),
	(ascending[1]).value = 0.25,
	(ascending[2]).value > 0.25 + 1.0 / 8388608
FROM agg;

WITH tile AS MATERIALIZED (
	SELECT ST_AddBand(ST_MakeEmptyRaster(2048, 2048, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 0, 0) AS rast
)
SELECT 'bigint_count', ST_ValueCountAgg(rast, 1, false, NULL) FROM tile, generate_series(1, 513);

WITH running AS (
	SELECT id, ST_ValueCountAgg(rast) OVER (ORDER BY id) AS counts
	FROM valuecountagg_tiles WHERE id IN (1, 2)
)
SELECT 'window', id, value, count, round(percent::numeric, 2)
FROM running, LATERAL unnest(counts) ORDER BY id, value;

SELECT 'quartiles', ST_QuantileAgg(rast) FROM valuecountagg_tiles WHERE id <= 2;
SELECT 'with_nodata', ST_QuantileAgg(rast, 1, false) FROM valuecountagg_tiles WHERE id <= 2;
SELECT 'histogram', q.min, q.max, q.count, round(q.percent::numeric, 3)
FROM (SELECT ST_HistogramAgg(rast, 1) AS bins FROM valuecountagg_tiles) a,
LATERAL unnest(a.bins) AS q ORDER BY q.min;
SELECT 'constant', ST_HistogramAgg(rast) FROM valuecountagg_tiles WHERE id = 3;
SELECT 'empty', ST_HistogramAgg(rast) IS NULL, ST_QuantileAgg(rast) IS NULL
FROM valuecountagg_tiles WHERE id = 4;
SELECT 'nodata', ST_HistogramAgg(r), ST_QuantileAgg(r) FROM
(SELECT ST_AddBand(ST_MakeEmptyRaster(2,1,0,0,1),1,'8BUI',0,0) AS r) a;
SELECT 'running', id, ST_QuantileAgg(rast, 1) OVER (ORDER BY id),
       cardinality(ST_HistogramAgg(rast, 1, false) OVER (ORDER BY id))
FROM valuecountagg_tiles WHERE id < 4 ORDER BY id;
SELECT 'second_band', ST_QuantileAgg(ST_AddBand(rast, 2, '8BUI', 11, NULL), 2),
       ST_HistogramAgg(ST_AddBand(rast, 2, '8BUI', 11, NULL), 2)
FROM valuecountagg_tiles WHERE id = 1;
SELECT ST_HistogramAgg(ST_AddBand(ST_MakeEmptyRaster(1,1,0,0,1),1,'64BF','NaN'::float8,NULL));

WITH tiled AS (
	SELECT ST_QuantileAgg(rast,1,true,ARRAY[0.9,0,1,0.1,0.9]::float8[]) AS stats
	FROM valuecountagg_tiles WHERE id <= 2 OR id = 4
), single AS (
	SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(6,1,0,0,1),1,'64BF',0,0),
		1,1,1,ARRAY[[1,1,2,1,0,3]]::float8[]) AS rast
)
SELECT 'probabilities', ARRAY(SELECT q.quantile FROM unnest(stats) q),
	ARRAY(SELECT round(q.value::numeric,2) FROM unnest(stats) q),
	stats = ST_QuantileAgg(rast,1,true,ARRAY[0.9,0,1,0.1,0.9]::float8[])
FROM tiled CROSS JOIN single GROUP BY stats;

SELECT 'probability-default', ST_QuantileAgg(rast,1,true,NULL) = ST_QuantileAgg(rast),
	ST_QuantileAgg(rast,1,true,ARRAY[]::float8[]),
	ST_QuantileAgg(rast,1,false,ARRAY[0]::float8[])
FROM valuecountagg_tiles WHERE id <= 2;
SELECT 'probability-null-raster', ST_QuantileAgg(rast,1,true,ARRAY['NaN']::float8[]) IS NULL
FROM valuecountagg_tiles WHERE id = 4;
SELECT 'probability-nodata', ST_QuantileAgg(
	ST_AddBand(ST_MakeEmptyRaster(2,1,0,0,1),1,'8BUI',0,0),1,true,ARRAY[0.5]::float8[]);

SELECT ST_QuantileAgg(rast,1,true,ARRAY[id / 10.0]::float8[])
FROM valuecountagg_tiles WHERE id <= 2;
SELECT ST_QuantileAgg(rast,1,true,ARRAY[-0.01]::float8[]) FROM valuecountagg_tiles;
SELECT ST_QuantileAgg(rast,1,true,ARRAY[1.01]::float8[]) FROM valuecountagg_tiles;
SELECT ST_QuantileAgg(rast,1,true,ARRAY['NaN']::float8[]) FROM valuecountagg_tiles;
SELECT ST_QuantileAgg(rast,1,true,ARRAY['Infinity']::float8[]) FROM valuecountagg_tiles;
SELECT ST_QuantileAgg(rast,1,true,ARRAY[NULL]::float8[]) FROM valuecountagg_tiles;
SELECT ST_QuantileAgg(rast,1,true,ARRAY[[0.25,0.75]]::float8[]) FROM valuecountagg_tiles;

WITH tiled AS (
	SELECT ST_HistogramAgg(rast,1,true,ARRAY[1.5,2,2.5,3,5]::float8[]) AS bins
	FROM valuecountagg_tiles WHERE id <= 2 OR id = 4
), single AS (
	SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(6,1,0,0,1),1,'64BF',0,0),
		1,1,1,ARRAY[[1,1,2,1,0,3]]::float8[]) AS rast
)
SELECT 'custom-bins', bins,
	bins = ST_HistogramAgg(rast,1,true,ARRAY[1.5,2,2.5,3,5]::float8[])
FROM tiled CROSS JOIN single GROUP BY bins;

SELECT 'closed-final-edge', ST_HistogramAgg(rast,1,true,ARRAY[1,2,3]::float8[])
FROM valuecountagg_tiles WHERE id <= 2;
SELECT 'outside-and-nodata', bin.min, bin.max, bin.count, round(bin.percent::numeric,6)
FROM (SELECT ST_HistogramAgg(rast,1,false,ARRAY[0,1,2]::float8[]) AS bins
	FROM valuecountagg_tiles WHERE id <= 2) s, LATERAL unnest(s.bins) bin
ORDER BY bin.min;
SELECT 'automatic-bins', ST_HistogramAgg(rast,1,true,NULL) = ST_HistogramAgg(rast)
FROM valuecountagg_tiles;
SELECT 'bins-null-raster', ST_HistogramAgg(rast,1,true,ARRAY[]::float8[]) IS NULL
FROM valuecountagg_tiles WHERE id = 4;
SELECT 'bins-nodata', ST_HistogramAgg(
	ST_AddBand(ST_MakeEmptyRaster(2,1,0,0,1),1,'8BUI',0,0),1,true,ARRAY[0,1]::float8[]);

SELECT ST_HistogramAgg(rast,1,true,ARRAY[0,id]::float8[])
FROM valuecountagg_tiles WHERE id <= 2;
SELECT ST_HistogramAgg(rast,1,true,ARRAY[1]::float8[]) FROM valuecountagg_tiles;
SELECT ST_HistogramAgg(rast,1,true,ARRAY[1,1]::float8[]) FROM valuecountagg_tiles;
SELECT ST_HistogramAgg(rast,1,true,ARRAY[1,0]::float8[]) FROM valuecountagg_tiles;
SELECT ST_HistogramAgg(rast,1,true,ARRAY[0,'Infinity']::float8[]) FROM valuecountagg_tiles;
SELECT ST_HistogramAgg(rast,1,true,ARRAY[0,NULL]::float8[]) FROM valuecountagg_tiles;
SELECT ST_HistogramAgg(rast,1,true,ARRAY[[0,1]]::float8[]) FROM valuecountagg_tiles;

-- One set of search keys applies to integer, floating-point and mixed bands.
WITH tiles AS (
    SELECT band, ST_AddBand(ST_MakeEmptyRaster(1,1,0,0,1),1,band,1,NULL) AS rast
    FROM unnest(ARRAY['8BUI','16BSI','32BUI','16BF','32BF','64BF']) AS types(band)
), counts AS (
    SELECT coalesce(band,'mixed') AS band,
        ST_ValueCountAgg(rast,1,true,ARRAY[1.04,2.04]::float8[],0.1) AS rounded,
        ST_ValueCountAgg(rast,1,true,ARRAY[1.04,2.04]::float8[],0) AS unrounded
    FROM tiles GROUP BY ROLLUP(band)
)
SELECT band, rounded, unrounded FROM counts ORDER BY band COLLATE "C";

-- Round the stored binary values on both sides of each decimal midpoint.
-- Preserve distinct large integer pixels at a finer-than-ULP step.
WITH samples(label, pixels, roundto, key, want_key, expected) AS (
    VALUES ('units', ARRAY[[4503599627370495,4503599627370496,4503599627370497,4503599627370498]]::float8[],
            1::float8, 4503599627370497::float8, 4503599627370497::float8,
            ARRAY[4503599627370495,4503599627370496,4503599627370497,4503599627370498]::float8[]),
           ('half units', ARRAY[[-0.5,-0.49999999999999994,0.49999999999999994,0.5]]::float8[],
            1, 0, 0, ARRAY[-1,0,1]::float8[]),
           ('tenths', ARRAY[[-0.45,-0.44999999999999996,0.44999999999999996,0.45]]::float8[],
            0.1, 0.44999999999999996, 0.4, ARRAY[-0.5,-0.4,0.4,0.5]::float8[]),
           ('tens', ARRAY[[-15,-14.999999999999998,14.999999999999998,15]]::float8[],
            10, 14.999999999999998, 10, ARRAY[-20,-10,10,20]::float8[]),
           ('coarse values', ARRAY[[9007199254740972,9007199254740973,9007199254740974,9007199254740975]]::float8[],
            0.1, 9007199254740972, 9007199254740972,
            ARRAY[9007199254740972,9007199254740973,9007199254740974,9007199254740975]::float8[]),
           ('large tenths', ARRAY[[-1e308,0,1e308]]::float8[],
            0.1, 1e308, 1e308, ARRAY[-1e308,0,1e308]::float8[]),
           ('quarter steps', ARRAY[[-0.125,-0.12499999999999999,0.12499999999999999,0.125]]::float8[],
            0.25, 0.25, 0.25, ARRAY[-0.25,0,0.25]::float8[]),
           ('two-unit steps', ARRAY[[-3,-1,1,3]]::float8[],
            2, 3, 4, ARRAY[-4,-2,2,4]::float8[]),
           ('small step', ARRAY[[1.000000049]]::float8[],
            1e-7, 1.000000151, 1.0000002, ARRAY[1]::float8[]),
           ('large step', ARRAY[[1e21]]::float8[],
            1e22, 0, 0, ARRAY[0]::float8[]),
           ('larger step', ARRAY[[1e22]]::float8[],
            1e23, 0, 0, ARRAY[0]::float8[]),
           ('overflow', ARRAY[[1.7e308]]::float8[],
            1e308, 1.7e308, 1.7e308, ARRAY[1.7e308]::float8[])
), tiles AS (
    SELECT label, roundto, key, want_key, expected, ST_SetValues(
        ST_AddBand(ST_MakeEmptyRaster(array_length(pixels,2),1,0,0,1),1,'64BF',0,NULL),
        1,1,1,pixels) AS rast
    FROM samples
), counts AS (
    SELECT label, ST_ValueCountAgg(rast,1,true,NULL,roundto) AS all_counts,
           ST_ValueCountAgg(rast,1,true,ARRAY[key],roundto) AS searched
    FROM tiles GROUP BY label
)
SELECT label, (searched[1]).count, (searched[1]).value = want_key,
    ARRAY(SELECT c.value FROM unnest(all_counts) AS c ORDER BY c.value) = expected,
    ARRAY(SELECT c.count FROM unnest(all_counts) AS c ORDER BY c.value)
FROM counts JOIN tiles USING (label) ORDER BY label;

-- Equal pixels still match when only one row specifies a rounding step.
-- Rescaling in extended precision must not round the result twice.
WITH samples(label, pixel, step) AS (
    VALUES ('arbitrary step', 126658936664291.7::float8, 0.3::float8),
           ('decimal reciprocal', 140781918.843107::float8, 1e-7::float8)
), tiles AS (
    SELECT label, pixel, step,
        ST_AddBand(ST_MakeEmptyRaster(1,1,0,0,1),1,'64BF',pixel,NULL) AS rast
    FROM samples
), result AS (
    SELECT label, pixel,
        ST_ValueCountAgg(rast,1,true,NULL,step) FILTER (WHERE rownum = 2) AS rounded,
        ST_ValueCountAgg(rast,1,true,NULL,CASE WHEN rownum = 1 THEN 0 ELSE step END) AS mixed
    FROM tiles CROSS JOIN generate_series(1,2) AS rownum
    GROUP BY label, pixel
)
SELECT label, (rounded[1]).value = pixel, cardinality(mixed),
    (mixed[1]).count, (mixed[1]).percent
FROM result ORDER BY label COLLATE "C";

-- Double-rounded quotients above 2^52 must still group with the unrounded value.
WITH vals(i, inc, v, s, want) AS (
    VALUES (0, -1, 7945820998123088.0::float8, 1.304::float8, 7945820998123088.0::float8),
           (0,  0, 7945820998123089.0::float8, 1.304::float8, 7945820998123088.0::float8),
           (0,  1, 7945820998123090.0::float8, 1.304::float8, 7945820998123090.0::float8),
           (0,  2, -7945820998123089.0::float8, 1.304::float8, -7945820998123088.0::float8),
           (1, -1, 5107359587899441.0::float8, 1.0683::float8, 5107359587899441.0::float8),
           (1,  0, 5107359587899442.0::float8, 1.0683::float8, 5107359587899441.0::float8),
           (1,  1, 5107359587899443.0::float8, 1.0683::float8, 5107359587899443.0::float8),
           (2, -1, 8714176554094184.0::float8, 1.0551::float8, 8714176554094184.0::float8),
           (2,  0, 8714176554094185.0::float8, 1.0551::float8, 8714176554094184.0::float8),
           (2,  1, 8714176554094186.0::float8, 1.0551::float8, 8714176554094186.0::float8),
           (3, -1, 8615904547320001.0::float8, 1.7639::float8, 8615904547320001.0::float8),
           (3,  0, 8615904547320002.0::float8, 1.7639::float8, 8615904547320001.0::float8),
           (3,  1, 8615904547320003.0::float8, 1.7639::float8, 8615904547320003.0::float8)
), tiles AS (
    SELECT i, inc, want,
        ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '64BF', x, NULL) AS r,
        step
    FROM vals CROSS JOIN LATERAL (VALUES (v, s), (want, 0::float8)) t(x, step)
), counts AS (
    SELECT i, inc, want, ST_ValueCountAgg(r, 1, true, NULL::float8[], step) AS observations
    FROM tiles GROUP BY i, inc, want
)
SELECT i, inc, cardinality(observations),
    (observations[1]).value = want,
    (observations[1]).count,
    (observations[1]).percent
FROM counts ORDER BY i, inc;

-- An exact interior edge belongs to the bin starting at that edge.
-- A sample immediately below it belongs to the preceding bin.
WITH fixtures(label, n, lo, hi, edge, below, edges, target) AS (
    VALUES ('signed edges', 25, -4::float8, 1::float8, 0::float8, 0::float8,
            ARRAY[-4,-3,-2,-1,0,1]::float8[], 5),
           ('shifted edges', 25, -3, 2, 1, 1, ARRAY[-3,-2,-1,0,1,2]::float8[], 5),
           ('positive edges', 1024, 0, 77, 63, 62.99999999999999,
            ARRAY[0,7,14,21,28,35,42,49,56,63,70,77]::float8[], 10),
           ('large positive integers', 25, 841446339651997, 8229019372925247,
            5273990159615947, 5273990159615947,
            ARRAY[841446339651997,2318960946306647,3796475552961297,
                  5273990159615947,6751504766270597,8229019372925247]::float8[], 4),
           ('large signed integers', 25, -3271415403507168, 5722709900888997,
            2125059779130531, 2125059779130531,
            ARRAY[-3271415403507168,-1472590342627935,326234718251298,
                  2125059779130531,3923884840009764,5722709900888997]::float8[], 4),
           ('three-quarter edge', 16, 1e-40, 1.0000000000000007,
            0.7500000000000006, 0.7500000000000004,
            ARRAY[1e-40,0.25000000000000017,0.5000000000000003,
                  0.7500000000000006,1.0000000000000007]::float8[], 4),
           ('wide signed edges', 16, -1.5e308, 1.5e308, 0, 0,
            ARRAY[-1.5e308,-7.5e307,0,7.5e307,1.5e308]::float8[], 3),
           ('wide positive edges', 16, 0, 1.6e308, 8e307, 8e307,
            ARRAY[0,4e307,8e307,1.2e308,1.6e308]::float8[], 3)
), tiles AS (
    SELECT *, ST_SetValue(ST_SetValue(ST_SetValue(
        ST_AddBand(ST_MakeEmptyRaster(n,1,0,0,1),1,'64BF',edge,NULL),
        1,1,lo),2,1,hi),3,1,below) AS rast
    FROM fixtures
), h AS (
    SELECT label, ST_HistogramAgg(rast) AS automatic,
           ST_HistogramAgg(rast,1,true,edges) AS given
    FROM tiles GROUP BY label
)
SELECT label, automatic = given, (automatic[target]).min = edge,
       (automatic[target]).count, (automatic[target - 1]).count
FROM h JOIN fixtures USING (label) ORDER BY label;

-- Quantiles stay within the sample range and do not decrease as rank increases.
WITH fixtures(lo, hi) AS (
    VALUES (0.9999999999999999::float8,1::float8),
           (-1,-0.9999999999999999),
           (1.7976931348623155e308,1.7976931348623157e308),
           (-1e308,1e308)
), tiles AS (
    SELECT lo, hi, ST_SetValue(
        ST_AddBand(ST_MakeEmptyRaster(2,1,0,0,1),1,'64BF',lo,NULL),
        2,1,hi) AS rast
    FROM fixtures
), q AS (
    SELECT lo, hi, ST_QuantileAgg(rast,1,true,
        ARRAY[0,0.06,0.1,0.25,0.3,0.5,0.75,0.9,1]::float8[]) AS ranks
    FROM tiles GROUP BY lo, hi
), samples AS (
    SELECT lo, hi, val.value, lag(val.value) OVER (PARTITION BY lo, hi ORDER BY val.quantile) AS prior
    FROM q, unnest(ranks) AS val
)
SELECT 'quantile precision', count(DISTINCT lo),
       bool_and(value BETWEEN lo AND hi), bool_and(value >= prior)
FROM samples;

-- Low bits in opposite-signed endpoints survive interpolation.
WITH samples(lo, hi, expected_q1, expected_q3) AS (
    VALUES (-6004799503160663::float8,18014398509481988::float8,-0.25::float8,12009599006321326::float8),
           (-18014398509481988,6004799503160663,-12009599006321326,0.25),
           (-6004799503160661,18014398509481984,0.25,12009599006321322)
), tiles AS (
    SELECT *, ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(2,1,0,0,1),1,'64BF',lo,NULL),2,1,hi) AS rast
    FROM samples
), quantiles AS (
    SELECT lo, ST_QuantileAgg(rast) AS result FROM tiles GROUP BY lo
)
SELECT 'quartile cancellation', count(*),
       bool_and((result[2]).value = expected_q1), bool_and((result[4]).value = expected_q3)
FROM quantiles JOIN samples USING (lo);

-- Multiplying the middle probability by 10 in double precision gives 1.
-- Its exact rank is 1 + 2^-54, just inside the jump from 0 to 2^54.
WITH tiles AS (
    SELECT ST_AddBand(ST_MakeEmptyRaster(n,1,0,0,1),1,'64BF',v,NULL) AS rast
    FROM (VALUES (2,0::float8), (9,18014398509481984)) AS t(n,v)
), q AS (
    SELECT ST_QuantileAgg(rast,1,true,
        ARRAY[0.09999999999999999,0.1,0.10000000000000002]::float8[]) AS stats
    FROM tiles
)
SELECT 'fractional rank', ARRAY(SELECT value FROM unnest(stats)) FROM q;

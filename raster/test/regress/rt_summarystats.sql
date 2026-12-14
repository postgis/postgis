SELECT
	count,
	round(sum::numeric, 3),
	round(mean::numeric, 3),
	round(stddev::numeric, 3),
	round(min::numeric, 3),
	round(max::numeric, 3)
FROM ST_SummaryStats(
	ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_AddBand(
					ST_MakeEmptyRaster(10, 10, 10, 10, 2, 2, 0, 0,0)
					, 1, '64BF', 0, 0
				)
				, 1, 1, 1, -10
			)
			, 1, 5, 4, 0
		)
		, 1, 5, 5, 3.14159
	)
	, TRUE
);
SELECT
	count,
	round(sum::numeric, 3),
	round(mean::numeric, 3),
	round(stddev::numeric, 3),
	round(min::numeric, 3),
	round(max::numeric, 3)
FROM ST_SummaryStats(
	ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_AddBand(
					ST_MakeEmptyRaster(10, 10, 10, 10, 2, 2, 0, 0,0)
					, 1, '64BF', 0, NULL
				)
				, 1, 1, 1, -10
			)
			, 1, 5, 4, 0
		)
		, 1, 5, 5, 3.14159
	)
	, TRUE
);
SELECT count FROM ST_SummaryStats(
	ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_AddBand(
					ST_MakeEmptyRaster(10, 10, 10, 10, 2, 2, 0, 0,0)
					, 1, '64BF', 0, 0
				)
				, 1, 1, 1, -10
			)
			, 1, 5, 4, 0
		)
		, 1, 5, 5, 3.14159
	)
	, TRUE
);
SELECT count FROM ST_SummaryStats(
	ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_AddBand(
					ST_MakeEmptyRaster(10, 10, 10, 10, 2, 2, 0, 0,0)
					, 1, '64BF', 0, 0
				)
				, 1, 1, 1, -10
			)
			, 1, 5, 4, 0
		)
		, 1, 5, 5, 3.14159
	)
	, FALSE
);
SELECT round(mean::numeric, 3), round(stddev::numeric, 3) FROM ST_SummaryStats(
	ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_AddBand(
					ST_MakeEmptyRaster(10, 10, 10, 10, 2, 2, 0, 0,0)
					, 1, '64BF', 0, 0
				)
				, 1, 1, 1, -10
			)
			, 1, 5, 4, 0
		)
		, 1, 5, 5, 3.14159
	)
	, TRUE
);
SELECT round(mean::numeric, 3), round(stddev::numeric, 3) FROM ST_SummaryStats(
	ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_AddBand(
					ST_MakeEmptyRaster(10, 10, 10, 10, 2, 2, 0, 0,0)
					, 1, '64BF', 0, 0
				)
				, 1, 1, 1, -10
			)
			, 1, 5, 4, 0
		)
		, 1, 5, 5, 3.14159
	)
	, FALSE
);
SELECT round(mean::numeric, 3), round(stddev::numeric, 3) FROM ST_SummaryStats(
	ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_AddBand(
					ST_MakeEmptyRaster(10, 10, 10, 10, 2, 2, 0, 0,0)
					, 1, '64BF', 0, 0
				)
				, 1, 1, 1, -10
			)
			, 1, 5, 4, 0
		)
		, 1, 5, 5, 3.14159
	)
	, 2
);
SELECT ST_ApproxSummaryStats(
	ST_Clip(
		ST_AddBand(
			ST_MakeEmptyRaster(10, 10, 0, 0, 1, 1, 0, 0, 0)
			, '16BSI'::text, 0, 0
		)
		, ST_MakeEnvelope(0, 0, 10, 5, 0)
	)
	, 1, true, 0.1
);
SELECT ST_SummaryStats(
	ST_AddBand(
		ST_MakeEmptyRaster(10, 0, 0, 0, 1, -1, 0, 0, 0)
		, '8BUI'::text, 1, 0
	)
);
BEGIN;
CREATE TEMP TABLE test_summarystats
	ON COMMIT DROP AS
	SELECT
		rast.rast
	FROM (
		SELECT ST_SetValue(
			ST_SetValue(
				ST_SetValue(
					ST_AddBand(
						ST_MakeEmptyRaster(10, 10, 10, 10, 2, 2, 0, 0,0)
						, 1, '64BF', 0, 0
					)
					, 1, 1, 1, -10
				)
				, 1, 5, 4, 0
			)
			, 1, 5, 5, 3.14159
		) AS rast
	) AS rast
	FULL JOIN (
		SELECT generate_series(1, 10) AS id
	) AS id
		ON 1 = 1;

SELECT
	(stats).count,
	round((stats).sum::numeric, 3),
	round((stats).mean::numeric, 3),
	round((stats).stddev::numeric, 3),
	round((stats).min::numeric, 3),
	round((stats).max::numeric, 3)
FROM (
	SELECT
		ST_SummaryStatsAgg(rast, 1, TRUE, 1) AS stats
	FROM test_summarystats
) foo;

SAVEPOINT test;
SELECT
	(stats).count,
	round((stats).sum::numeric, 3),
	round((stats).mean::numeric, 3),
	round((stats).stddev::numeric, 3),
	round((stats).min::numeric, 3),
	round((stats).max::numeric, 3)
FROM (
	SELECT
		ST_SummaryStatsAgg(rast, TRUE, 1) AS stats
	FROM test_summarystats
) foo;

ROLLBACK TO SAVEPOINT test;
RELEASE SAVEPOINT test;
SAVEPOINT test;

SELECT
	(stats).count,
	round((stats).sum::numeric, 3),
	round((stats).mean::numeric, 3),
	round((stats).stddev::numeric, 3),
	round((stats).min::numeric, 3),
	round((stats).max::numeric, 3)
FROM (
	SELECT
		ST_SummaryStatsAgg(rast, 1, TRUE) AS stats
	FROM test_summarystats
) foo;

ROLLBACK TO SAVEPOINT test;
RELEASE SAVEPOINT test;
SAVEPOINT test;

SELECT
	(stats).count,
	round((stats).sum::numeric, 3),
	round((stats).mean::numeric, 3),
	round((stats).stddev::numeric, 3),
	round((stats).min::numeric, 3),
	round((stats).max::numeric, 3)
FROM (
	SELECT
		ST_SummaryStatsAgg(rast, 1, FALSE, 1) AS stats
	FROM test_summarystats
) foo;

ROLLBACK TO SAVEPOINT test;
RELEASE SAVEPOINT test;
SAVEPOINT test;

SELECT
	(stats).count,
	round((stats).sum::numeric, 3),
	round((stats).mean::numeric, 3),
	round((stats).stddev::numeric, 3),
	round((stats).min::numeric, 3),
	round((stats).max::numeric, 3)
FROM (
	SELECT
		ST_SummaryStatsAgg(rast, FALSE, 1) AS stats
	FROM test_summarystats
) foo;

ROLLBACK TO SAVEPOINT test;
RELEASE SAVEPOINT test;
SAVEPOINT test;

SELECT
	(stats).count,
	round((stats).sum::numeric, 3),
	round((stats).mean::numeric, 3),
	round((stats).stddev::numeric, 3),
	round((stats).min::numeric, 3),
	round((stats).max::numeric, 3)
FROM (
	SELECT
		ST_SummaryStatsAgg(rast, 1, FALSE) AS stats
	FROM test_summarystats
) foo;

ROLLBACK TO SAVEPOINT test;
RELEASE SAVEPOINT test;
SAVEPOINT test;

SELECT
	(stats).count,
	round((stats).sum::numeric, 3),
	round((stats).mean::numeric, 3),
	round((stats).stddev::numeric, 3),
	round((stats).min::numeric, 3),
	round((stats).max::numeric, 3)
FROM (
	SELECT
		ST_SummaryStatsAgg(rast, 1, TRUE, 2) AS stats
	FROM test_summarystats
) foo;

ROLLBACK TO SAVEPOINT test;
RELEASE SAVEPOINT test;
SAVEPOINT test;

SELECT
	(stats).count,
	round((stats).sum::numeric, 3),
	round((stats).mean::numeric, 3),
	round((stats).stddev::numeric, 3),
	round((stats).min::numeric, 3),
	round((stats).max::numeric, 3)
FROM (
	SELECT
		ST_SummaryStatsAgg(rast, 2, TRUE, 1) AS stats
	FROM test_summarystats
) foo;

ROLLBACK TO SAVEPOINT test;
RELEASE SAVEPOINT test;
ROLLBACK;

-- NULL uses each argument's default on this row, even after an override.
WITH src AS (
	SELECT ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1),
			1, '8BUI', 1, NULL), 2, '8BUI', 100, NULL) AS bands,
		ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1),
			1, '8BUI', 1, 0), 1, 1, 1, ARRAY[[1,0],[1,0]]::float8[]) AS masked
)
SELECT 'summary_defaults',
	(ST_SummaryStatsAgg(bands, band, TRUE ORDER BY id)).sum,
	(ST_SummaryStatsAgg(bands, band, TRUE ORDER BY id DESC)).sum,
	(ST_SummaryStatsAgg(masked, exclude_nd, 1 ORDER BY id)).count,
	(ST_SummaryStatsAgg(masked, exclude_nd, 1 ORDER BY id DESC)).count
FROM src CROSS JOIN (VALUES (1, 2, FALSE), (2, NULL, NULL)) v(id, band, exclude_nd);

-- Constant columns make every half sample [1,3]. Zero and NULL mean a full
-- scan. A sampled row without a contributing pixel cannot change the divisor.
WITH src AS (
	SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1),
		1, '8BUI', 1, NULL), 1, 1, 1, ARRAY[[1,3],[1,3]]::float8[]) AS rast
), stats AS (
	SELECT ST_SummaryStatsAgg(rast, 1, TRUE, fraction ORDER BY id) AS a,
		ST_SummaryStatsAgg(rast, 1, TRUE, fraction ORDER BY id DESC) AS b,
		ST_SummaryStatsAgg(rast, TRUE, COALESCE(fraction, 0)) AS c,
		ST_SummaryStatsAgg(rast, TRUE, 0) AS full_scan,
		ST_SummaryStatsAgg(CASE WHEN id = 2 THEN rast END, TRUE, fraction) AS skipped,
		ST_SummaryStatsAgg(CASE WHEN id = 2 THEN rast ELSE
			ST_AddBand(ST_MakeEmptyRaster(rast), 1, '8BUI', 0, 0) END, TRUE, fraction) AS nodata
	FROM src CROSS JOIN (VALUES (1, 0.5::float8), (2, NULL)) v(id, fraction)
)
SELECT 'summary_samples', (a).count, (a).sum, (a).mean,
	abs((a).stddev - sqrt(6.0 / 5)) < 1e-12,
	(b).count, abs((b).stddev - sqrt(6.0 / 5)) < 1e-12,
	(c).count, abs((c).stddev - sqrt(6.0 / 5)) < 1e-12,
	(full_scan).count, (full_scan).stddev, (skipped).count, (skipped).stddev,
	(nodata).count, (nodata).stddev
FROM stats;

-- The third zero makes (n - 1) * delta^2 overflow before division by n.
WITH src AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '64BF', v, NULL) AS rast, i
	FROM (VALUES (1, 0::float8), (2, 0), (3, 0), (4, 1e154)) x(i, v)
)
SELECT 'summary_large',
	abs((ST_SummaryStatsAgg(rast, 1, TRUE ORDER BY i)).stddev / 1e154 - sqrt(3.0) / 4) < 1e-12,
	abs((ST_SummaryStatsAgg(rast, 1, TRUE ORDER BY i DESC)).stddev / 1e154 - sqrt(3.0) / 4) < 1e-12
FROM src;

-- Adding a common offset to [0,d,d] must preserve its variance.
-- Here d is the spacing of adjacent doubles at x.
WITH vals AS (
	SELECT e, power(2::float8, e) x, power(2::float8, e - 52) d
	FROM (VALUES (52), (564)) exponents(e)
), tiles AS (
	SELECT e, x, d, i, ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '64BF',
		CASE i WHEN 1 THEN x ELSE x+d END, NULL) AS rast
	FROM vals CROSS JOIN generate_series(1, 3) i
), stats AS (
	SELECT e, x, d, ST_SummaryStatsAgg(rast, 1, TRUE ORDER BY i) a,
		ST_SummaryStatsAgg(rast, 1, TRUE ORDER BY i DESC) b
	FROM tiles GROUP BY e, x, d
)
SELECT 'summary_shifted', e,
	(a).mean = x+d AND (b).mean = x+d,
	(a).sum = 3*x+2*d AND (b).sum = 3*x+2*d,
	abs((a).stddev / d - sqrt(2.0) / 3) < 1e-12,
	abs((b).stddev / d - sqrt(2.0) / 3) < 1e-12
FROM stats ORDER BY e;

-- The scalar result is used in existing immutable expressions, including
-- index keys. Its left-to-right sum must remain unchanged on upgrade.
WITH tile AS (
	SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(3, 1, 0, 0, 1),
		1, '64BF', 0, NULL), 1, 1, 1, ARRAY[[1e16,1,-1e16]]::float8[]) rast
)
SELECT 'summary_scalar_compat', (ST_SummaryStats(rast)).sum,
	(ST_SummaryStatsAgg(rast, 1, TRUE) OVER ()).sum
FROM tile;

-- Keep the selected pixel as the extremum, including the sign of zero.
WITH tile AS (
	SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1),
		1, '64BF', 1, NULL), 1, 1, 1, ARRAY[['-0'::float8,-4]]) rast
)
SELECT 'summary_extrema', float8send((ST_SummaryStatsAgg(rast, 1, TRUE) OVER ()).max)
	= float8send(ST_Value(rast, 1, 1))
FROM tile;

-- A split before NaN must not hide later extrema. Cover an all-NaN
-- state on either side of a merge, and NaN as the excluded value.
WITH pixels(id, vals) AS (VALUES
	(0, ARRAY[1,'NaN'::float8,-50,100]),
	(1, ARRAY[1::float8]),
	(2, ARRAY['NaN'::float8,-50,100]),
	(3, ARRAY['NaN'::float8,'NaN'::float8])
), tiles AS (
	SELECT id, ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(cardinality(vals), 1, 0, 0, 1),
		1, '64BF', 0, -9999), 1, 1, 1, ARRAY[vals]) rast
	FROM pixels
)
SELECT 'summary_nan',
	ST_SummaryStatsAgg(rast, 1, TRUE) FILTER (WHERE id = 0),
	ST_SummaryStatsAgg(rast, 1, TRUE ORDER BY id) FILTER (WHERE id IN (1, 2)),
	ST_SummaryStatsAgg(rast, 1, TRUE ORDER BY id DESC) FILTER (WHERE id >= 2),
	ST_SummaryStatsAgg(rast, 1, TRUE ORDER BY id) FILTER (WHERE id >= 2),
	ST_SummaryStatsAgg(rast, 1, TRUE) FILTER (WHERE id = 3),
	(ST_SummaryStatsAgg(ST_SetBandNoDataValue(rast, 1, 'NaN'::float8), 1, TRUE)
		FILTER (WHERE id = 0)).count
FROM tiles;

-- One finite value and one infinity must have the same deviation
-- whether the pixels are in one band or split between bands.
WITH pixels(id, vals) AS (VALUES
	(0, ARRAY[1,'Infinity'::float8]),
	(1, ARRAY[1::float8]),
	(2, ARRAY['Infinity'::float8])
), tiles AS (
	SELECT id, ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(cardinality(vals), 1, 0, 0, 1),
		1, '64BF', 0, NULL), 1, 1, 1, ARRAY[vals]) rast
	FROM pixels
)
SELECT 'summary_infinite',
	ST_SummaryStatsAgg(rast, 1, TRUE) FILTER (WHERE id = 0),
	ST_SummaryStatsAgg(rast, 1, TRUE ORDER BY id) FILTER (WHERE id > 0),
	ST_SummaryStatsAgg(rast, TRUE, 0.5 ORDER BY id DESC) FILTER (WHERE id > 0),
	(ST_SummaryStatsAgg(rast, 1, TRUE) FILTER (WHERE id = 2)).stddev,
	(ST_SummaryStatsAgg(rast, TRUE, 0.5) FILTER (WHERE id = 2)).stddev
FROM tiles;

-- Verify the first tied zero in both orders, including a single -0.
WITH tiles AS (
	SELECT id, ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1),
		1, '64BF', 1, NULL), 1, 1, 1, ARRAY[[v]]) rast
	FROM (VALUES (1, '-0'::float8), (2, '0'::float8)) zeros(id, v)
), stats AS (
	SELECT ST_SummaryStatsAgg(rast, 1, TRUE) FILTER (WHERE id = 1) AS single,
		ST_SummaryStatsAgg(rast, 1, TRUE ORDER BY id) AS neg,
		ST_SummaryStatsAgg(rast, 1, TRUE ORDER BY id DESC) AS pos
	FROM tiles
)
SELECT 'summary_zeros',
	float8send((single).min) = float8send('-0'::float8) AND float8send((single).max) = float8send('-0'::float8),
	float8send((neg).min) = float8send('-0'::float8) AND float8send((neg).max) = float8send('-0'::float8),
	float8send((pos).min) = float8send('0'::float8) AND float8send((pos).max) = float8send('0'::float8)
FROM stats;

-- A distant first pixel must not keep the mean from approaching 1.
-- Two outliers, n/2 - 2 ones and n/2 minus ones have sum -2.
WITH src AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(512, 1024, 0, 0, 1), 1, '16BSI', 1, NULL) pos,
		ST_AddBand(ST_MakeEmptyRaster(512, 1024, 0, 0, 1), 1, '16BSI', -1, NULL) neg,
		ST_AddBand(ST_MakeEmptyRaster(1024, 1024, 0, 0, 1), 1, '16BSI', 1, NULL) fullband,
		ARRAY[[-4096],[4096]]::float8[] pair, 1048576::float8 n
), stats AS (
	SELECT sqrt((n - 2 + 2 * 4096 * 4096) / n - 4 / (n * n)) ref,
		ST_SummaryStatsAgg(ST_SetValues(ST_SetValues(fullband, 1, 513, 1, 512, 1024, -1::float8),
			1, 1, 1, pair), 1, TRUE) OVER () single_band, head, tail
	FROM src CROSS JOIN LATERAL (
		SELECT ST_SummaryStatsAgg(a, 1, TRUE) head, ST_SummaryStatsAgg(b, 1, TRUE) tail
		FROM (VALUES (ST_SetValues(pos, 1, 1, 1, pair), ST_SetValues(pos, 1, 512, 1023, pair)),
			(neg, neg)) tiles(a,b)
	) agg
)
SELECT 'summary_skew', abs((single_band).stddev / ref - 1) < 1e-13,
	abs((head).stddev / ref - 1) < 1e-13, abs((tail).stddev / ref - 1) < 1e-13
FROM stats;

-- Each small pair adds about 0.64 ulp to the large second moment.
-- Repeatedly rounding it up would overflow only in the forward order.
WITH pairs AS (
	SELECT i, ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1), 1, '64BF', 0, NULL),
		1, 1, 1, ARRAY[[-v,v]]::float8[]) AS rast
	FROM (VALUES (0, 9.480751908108778e153::float8), (1, 8e145::float8)) t(i,v)
), stats AS (
	SELECT ST_SummaryStatsAgg(rast, 1, TRUE ORDER BY i) a,
		ST_SummaryStatsAgg(rast, 1, TRUE ORDER BY i DESC) b
	FROM pairs CROSS JOIN LATERAL generate_series(0, i * 1023)
)
SELECT 'summary_boundary', (a).count = 2050 AND (b).count = 2050,
	abs((a).stddev / 2.961289382043964e152 - 1) < 1e-14,
	abs((b).stddev / 2.961289382043964e152 - 1) < 1e-14
FROM stats;

-- Squaring either magnitude directly gives zero or infinity.
WITH pairs AS (
	SELECT v, ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1), 1, '64BF', 0, NULL),
		1, 1, 1, ARRAY[[-v,v]]::float8[]) AS rast
	FROM (VALUES (1e-200::float8), (1e300::float8)) vals(v)
)
SELECT 'summary_scale', (ST_SummaryStatsAgg(rast, 1, TRUE)).stddev = v
FROM pairs GROUP BY v ORDER BY v;

-- The sample variance of k^2 values at either extreme, with k more
-- positive than negative, is exactly DBL_MAX squared.
WITH pixels AS (
	SELECT k, i, ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '64BF',
		CASE WHEN i <= (k*k+k)/2 THEN v ELSE -v END, NULL) rast
	FROM (VALUES (24), (25)) t(k)
	CROSS JOIN LATERAL generate_series(1, k*k) i
	CROSS JOIN (SELECT 1.7976931348623157e308::float8 v) x
), stats AS (
	SELECT k,
		ST_SummaryStatsAgg(rast, TRUE, CASE WHEN i = 1 THEN 0.5 ELSE 1 END ORDER BY i) a,
		ST_SummaryStatsAgg(rast, TRUE, CASE WHEN i = 1 THEN 0.5 ELSE 1 END ORDER BY i DESC) b
	FROM pixels GROUP BY k
)
SELECT 'summary_sample_limit', k, (a).stddev = (a).max, (b).stddev = (b).max
FROM stats ORDER BY k;

-- Scaling the whole sum would discard the small pixel.
WITH tiles AS (
	SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(3, 1, 0, 0, 1), 1, '64BF', 1, NULL),
		1, 1, 1, ARRAY[[1e300, -1e300, 1e-305]]::float8[]) rast
), stats AS (
	SELECT ST_SummaryStatsAgg(rast, 1, TRUE) a FROM tiles
)
SELECT 'summary_remainder', (a).sum = 1e-305::float8, (a).mean = 1e-305::float8 / 3
FROM stats;

-- The first five pixels cancel exactly. Preserve the last pixel even
-- when the running corrections are larger than it by many orders.
WITH vals AS (
	SELECT power(2::float8, 448) x, power(2::float8, 396) d
), data AS (
	SELECT ARRAY[3*x+2*d,-x,-x-d,-x,-d,1] a FROM vals
), stats AS (
	SELECT ST_SummaryStatsAgg(ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(6, 1, 0, 0, 1),
		1, '64BF', 0, NULL), 1, 1, 1, ARRAY[a]), 1, TRUE) FILTER (WHERE i = 1) t,
		ST_SummaryStatsAgg(r, 1, TRUE ORDER BY i) f,
		ST_SummaryStatsAgg(r, 1, TRUE ORDER BY i DESC) b
	FROM data CROSS JOIN LATERAL unnest(a) WITH ORDINALITY u(v,i)
	CROSS JOIN LATERAL (SELECT ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1),
		1, '64BF', v, NULL) r) tile GROUP BY a
)
SELECT 'summary_cancel', (t).sum, (f).sum, (b).sum, (t).mean = 1::float8 / 6,
	(f).mean = (t).mean AND (b).mean = (t).mean
FROM stats;

-- Keep the sign of the final unit below an exact halfway point.
WITH data AS (
	SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(3, 1, 0, 0, 1), 1, '64BF', 0, NULL),
		1, 1, 1, ARRAY[[1.7976931348623157e308, power(2::float8,970), -1]]::float8[]) rast
)
SELECT 'summary_guard', (ST_SummaryStatsAgg(rast, 1, TRUE)).sum = 1.7976931348623157e308::float8 FROM data;

-- Opposite sides of the round-to-nearest overflow midpoint. Translating
-- every pixel by an exactly representable offset cannot change the result.
WITH input AS (
	SELECT n, i, CASE i WHEN 1 THEN x ELSE y END v, d
	FROM (VALUES
		(2, 7.867514477416704e307::float8, -1.755570564565622e308::float8, 5*power(2::float8,1016)),
		(3, 1.4797774552035973e308, -1.6339183907957034e308, power(2::float8,1016))
	) t(n,x,y,d) CROSS JOIN LATERAL generate_series(1,n) i
), stats AS (
	SELECT n, ST_SummaryStatsAgg(ST_AddBand(r, 1, '64BF', v, NULL), TRUE, 0.5 ORDER BY i) a,
		ST_SummaryStatsAgg(ST_AddBand(r, 1, '64BF', v+d, NULL), TRUE, 0.5 ORDER BY i DESC) b
	FROM input CROSS JOIN (SELECT ST_MakeEmptyRaster(1, 1, 0, 0, 1) r) tile GROUP BY n
)
SELECT 'summary_rounding', n, (a).stddev = (b).stddev,
	(a).stddev = CASE n WHEN 2 THEN 'Infinity'::float8 ELSE 1.7976931348623157e308 END
FROM stats ORDER BY n;

-- For opposite pairs and one remaining pixel t, the sample variance is
-- a^2 + t^2/n. These two roots straddle the overflow midpoint by less
-- than 1e-16 of a spacing. Reversing the input cannot change the result.
WITH pixels AS (
	SELECT n, i, ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '64BF',
		CASE WHEN i = n THEN t WHEN i % 2 = 1 THEN a ELSE -a END, NULL) rast
	FROM (VALUES
		(5, 1.7976931348623157e308::float8, 4.2355096639790853e300::float8),
		(13, 1.7976931348623151e308, 1.8069301770367776e301)
	) vals(n,a,t) CROSS JOIN LATERAL generate_series(1,n) i
), stats AS (
	SELECT n, ST_SummaryStatsAgg(rast, TRUE, 0.5 ORDER BY i) a,
		ST_SummaryStatsAgg(rast, TRUE, 0.5 ORDER BY i DESC) b
	FROM pixels GROUP BY n
)
SELECT 'summary_midpoint', n, (a).stddev = (b).stddev,
	(a).stddev = CASE n WHEN 13 THEN 'Infinity'::float8 ELSE 1.7976931348623157e308 END
FROM stats ORDER BY n;

SELECT 'summary_singleton', ST_SummaryStatsAgg(
	ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '8BUI', 7, NULL), TRUE, 0.5);
SELECT ST_SummaryStatsAgg(NULL::raster, TRUE, 'NaN'::float8);

-- #1002: all possible 1BB values are data, so there is no spare NoData value.
WITH src AS (
  SELECT ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(2,2,0,2,1,-1,0,0,4326),
                      '1BB'::text, 0, NULL), 1, 2, 1, 1) AS rast,
         ST_GeomFromText('POLYGON((0 0,1 0,1 1,2 1,2 2,0 2,0 0))',4326) AS geom
)
SELECT 'mask-binary', ST_Count(rast,geom), s.count, s.sum, round(s.mean::numeric,4),
       round(s.stddev::numeric,4), s.min, s.max, ST_Count(rast,false)
FROM src CROSS JOIN LATERAL ST_SummaryStats(rast,geom) AS s;

-- A shifted mask only includes source NoData on request.
WITH src AS (
  SELECT ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(4,3,0,3,1,-1,0,0,0),
                 '8BUI'::text,8,NULL), '8BUI'::text,5,0) AS rast,
         ST_MakeEnvelope(2,0,4,1) AS geom
), vals AS (SELECT ST_SetValue(rast,2,3,3,0) AS rast,geom FROM src)
SELECT 'mask-offset', ST_Count(rast,geom,2), ST_Count(rast,geom,2,false),
       (ST_SummaryStats(rast,geom,2)).sum, (ST_SummaryStats(rast,geom,2,false)).mean,
       (ST_SummaryStats(rast,geom)).sum FROM vals;

WITH src AS (
  SELECT ST_AddBand(ST_MakeEmptyRaster(3,2,0,2,1,-1,0,0,0),
                    '8BUI'::text, 8, 0) AS rast, ST_MakeEnvelope(0.1,0.1,0.2,0.2) AS geom
)
SELECT 'mask-touch', ST_Count(rast,geom), ST_Count(rast,geom,touched => true),
       ST_Count(rast,ST_Force3D(geom),touched => true),
       ST_SummaryStats(rast,ST_MakeEnvelope(5,5,6,6)),
       ST_Count(rast,'POLYGON EMPTY'::geometry),
       ST_Count(rast,NULL::geometry) IS NULL FROM src;

WITH src AS (
  SELECT ST_AddBand(ST_MakeEmptyRaster(5,4,0,4,2,-3,0.5,-0.25,4326),
                    '16BSI'::text, -3, 0) AS rast
)
SELECT 'mask-skew', ST_Count(rast,ST_PixelAsPolygon(rast,3,2)),
       ST_SummaryStats(rast,ST_ConvexHull(rast)) = ST_SummaryStats(rast)
FROM src;

-- A polygon touching the tile from outside must not turn into a point mask.
WITH src AS (
  SELECT ST_AddBand(ST_MakeEmptyRaster(3,3,0,3,1,-1,0,0,0),
                    '8BUI'::text, 7, 0) AS rast
)
SELECT 'mask-tangent', ST_Count(rast,ST_GeomFromText('POLYGON((-1 0,0 1,-1 2,-1 0))')),
       ST_Count(rast,ST_Point(0.1,1.1)),
       ST_Count(rast,ST_GeomFromText('MULTIPOLYGON(((-1 0,0 1,-1 2,-1 0)),((2 2,3 2,3 3,2 3,2 2)))'))
FROM src;

-- #1002: Both possible 1BB values are data; there is no spare NoData value.
WITH src AS (
  SELECT ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(2,2,0,2,1,-1,0,0,0),
                      '1BB'::text,0,NULL),1,2,1,1) AS rast,
         ST_GeomFromText('POLYGON((0 0,1 0,1 1,2 1,2 2,0 2,0 0))') AS geom
)
SELECT 'hist-mask-binary', h.min, h.max, h.count, round(h.percent::numeric,6)
FROM src CROSS JOIN LATERAL ST_Histogram(rast,geom,1,true,false,2) AS h
ORDER BY h.min;

-- Compare exact bin boundaries and counts with a clip using a spare NoData value.
WITH src AS (
  SELECT ST_SetValues(ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(4,3,0,3,1,-1,0,0,0),
           '8BUI'::text,50,NULL), '8BUI'::text,200,255),2,2,2,
           ARRAY[[10,20,30],[40,255,60]]::double precision[][]) AS rast,
         ST_MakeEnvelope(1,0,4,2) AS geom
), hist AS (
  SELECT h.* FROM src, LATERAL ST_Histogram(rast,geom,2,true,false,3) h
), clipped AS (
  SELECT h.* FROM src, LATERAL ST_Histogram(ST_Clip(rast,2,geom,255),1,true,3) h
)
SELECT 'hist-mask-offset',
       (SELECT array_agg(hist ORDER BY min) FROM hist) =
       (SELECT array_agg(hist ORDER BY min) FROM clipped hist),
       (SELECT sum(count) FROM hist),
       (SELECT sum(count) FROM src, LATERAL ST_Histogram(rast,geom,2,false,false) h),
       (SELECT sum(count) FROM src, LATERAL ST_Histogram(rast,geom) h);

WITH src AS (
  SELECT ST_AddBand(ST_MakeEmptyRaster(3,2,0,2,1,-1,0,0,0),
                    '8BUI'::text,8,0) AS rast, ST_MakeEnvelope(0.1,0.1,0.2,0.2) AS geom
)
SELECT 'hist-mask-touch',
       (SELECT count(*) FROM ST_Histogram(rast,geom,1,true,false)),
       (SELECT h.count FROM ST_Histogram(rast,geom,1,true,true) h),
       (SELECT count(*) FROM ST_Histogram(rast,'POLYGON EMPTY'::geometry,1,true,true)),
       (SELECT count(*) FROM ST_Histogram(rast,NULL::geometry,1,true,true))
FROM src;

-- A single bin contains the whole sample, even for one selected pixel.
WITH src AS (
  SELECT ST_AddBand(ST_MakeEmptyRaster(3,2,0,2,1,-1,0,0,0),
                    '8BUI'::text,9,NULL) AS rast
)
SELECT 'hist-mask-constant', w, h.min, h.max, h.count, h.percent
FROM src CROSS JOIN (VALUES (1), (3)) AS widths(w)
CROSS JOIN LATERAL ST_Histogram(rast,ST_MakeEnvelope(0,0,w,1),1,true,false,5) h
ORDER BY w;

-- Aggregate the same geometry mask across uneven tiles; zero is a valid value.
WITH tiles AS (
  SELECT ST_SetValue(
      ST_AddBand(ST_MakeEmptyRaster(2,1,0,1,1),'8BUI'::text,0,NULL),
      1,2,1,2
  ) AS rast
  UNION ALL
  SELECT ST_AddBand(ST_MakeEmptyRaster(1,1,2,1,1),'8BUI'::text,4,NULL)
)
SELECT 'aggregate-mask', (stats).count, (stats).sum,
       round((stats).mean::numeric,3), round((stats).stddev::numeric,3),
       (stats).min, (stats).max, cnt
FROM (SELECT ST_SummaryStatsAgg(rast,ST_MakeEnvelope(0,0,3,1),1,true,false) AS stats,
             ST_CountAgg(rast,ST_MakeEnvelope(0,0,3,1),NULL,NULL,NULL) AS cnt
      FROM tiles) AS selected;

WITH src AS (
  SELECT ST_AddBand(ST_MakeEmptyRaster(2,1,0,1,1),'8BUI'::text,4,NULL) AS rast
)
SELECT 'aggregate-empty', (outside).count, (outside).sum IS NULL, (outside).mean IS NULL,
       (no_mask).count, (wrong_srid).count
FROM (
  SELECT ST_SummaryStatsAgg(rast,ST_MakeEnvelope(10,10,11,11),1,true,false) AS outside,
         ST_SummaryStatsAgg(rast,NULL::geometry,1,true,false) AS no_mask,
         ST_SummaryStatsAgg(rast,ST_MakeEnvelope(0,0,2,1,4326),1,true,false) AS wrong_srid
  FROM src
) AS selected;

-- On a binary raster both values are data. The top row selects one of each.
WITH src AS (
  SELECT ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(2,2,0,2,1),
                     '1BB'::text,0,NULL),1,2,1,1) AS rast,
         ST_MakeEnvelope(0,1,2,2) AS geom
)
SELECT 'mask-frequencies',
       (SELECT array_agg(count ORDER BY value) FROM ST_ValueCount(rast,geom)),
       (SELECT percent FROM ST_ValuePercent(rast,geom,searchvalues => ARRAY[0.]::float8[])),
       (SELECT array_agg(value ORDER BY quantile) FROM ST_Quantile(rast,geom)),
       (SELECT count(*) FROM ST_ValueCount(rast,'POLYGON EMPTY'::geometry)),
       (SELECT count(*) FROM ST_Quantile(rast,NULL::geometry))
FROM src;

-- A band filled with NoData must still honor the mask when NoData is included.
WITH src AS (
  SELECT ST_AddBand(ST_MakeEmptyRaster(2,2,0,2,1),'8BUI'::text,0,0) AS rast,
         ST_MakeEnvelope(0,1,2,2) AS geom
)
SELECT 'mask-all-nodata',
       (SELECT count FROM ST_ValueCount(rast,geom,1,false)),
       (SELECT percent FROM ST_ValuePercent(rast,geom,1,false)),
       (SELECT count(*) FROM ST_ValuePercent(rast,geom,searchvalues => ARRAY[0.]::float8[])),
       (SELECT value FROM ST_Quantile(rast,geom,1,false,false,ARRAY[0.5]::float8[]))
FROM src;

-- The thin rectangle touches two cells on band two but contains neither center.
WITH src AS (
  SELECT ST_SetValues(ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(3,2,0,2,1),
           '8BUI'::text,50,NULL),'64BF'::text,0,NULL),2,2,2,
           ARRAY[[1.24,1.22]]::float8[][]) AS rast, ST_MakeEnvelope(1.1,0.1,2.9,0.2) AS geom
)
SELECT 'mask-fractional',
       (SELECT count(*) FROM ST_Quantile(rast,geom,2)),
       (SELECT round(value::numeric,2) FROM ST_Quantile(rast,geom,2,true,true,ARRAY[0.5]::float8[])),
       (SELECT count FROM ST_ValueCount(rast,geom,2,true,true,ARRAY[1.2]::float8[],0.1)),
       (SELECT percent FROM ST_ValuePercent(rast,geom,2,true,true,ARRAY[1.2]::float8[],0.1))
FROM src;

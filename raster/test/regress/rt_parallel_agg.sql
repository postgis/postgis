CREATE OR REPLACE PROCEDURE p_force_parallel_mode(param_state text) LANGUAGE plpgsql AS
$$
BEGIN
	IF (_postgis_pgsql_version())::integer < 160 THEN
		IF param_state = 'on' THEN
			SET force_parallel_mode = on;
		ELSE
			SET force_parallel_mode = off;
		END IF;
	ELSE
		IF param_state = 'on' THEN
			SET debug_parallel_query = on;
		ELSE
			SET debug_parallel_query = off;
		END IF;
	END IF;
END;
$$;

CREATE OR REPLACE FUNCTION qnodes(q text) RETURNS text
LANGUAGE plpgsql AS
$$
DECLARE
	exp text;
	mat text[];
	ret text[];
BEGIN
	FOR exp IN EXECUTE 'EXPLAIN (COSTS OFF) ' || q LOOP
		mat := regexp_matches(exp, ' *(?:-> *)?(Finalize Aggregate|Gather|Partial Aggregate|Parallel Seq Scan)');
		IF mat IS NOT NULL THEN
			ret := array_append(ret, mat[1]);
		END IF;
	END LOOP;
	RETURN array_to_string(ret, ',');
END;
$$;

CREATE TABLE raster_parallel_agg_test AS
SELECT
	id,
	ST_SetValue(
		ST_SetValue(
			ST_AddBand(
				ST_MakeEmptyRaster(10, 10, 0, 10, 1, -1, 0, 0, 0),
				1, '64BF', id::double precision, 0
			),
			1, 1, 1, -10
		),
		1, 5, 5, id::double precision + 0.5
	) AS rast
FROM generate_series(1, 20000) AS id;

ALTER TABLE raster_parallel_agg_test SET (parallel_workers = 4);
ANALYZE raster_parallel_agg_test (id);

SELECT 'countagg_catalog',
	count(*) FILTER (WHERE a.aggcombinefn <> 0::oid),
	count(*)
FROM pg_proc p
JOIN pg_aggregate a ON a.aggfnoid = p.oid
WHERE pg_function_is_visible(p.oid) AND p.proname = 'st_countagg';

SELECT 'summarystatsagg_catalog',
	count(*) FILTER (
		WHERE a.aggcombinefn <> 0::oid
			AND a.aggserialfn <> 0::oid
			AND a.aggdeserialfn <> 0::oid
	),
	count(*)
FROM pg_proc p
JOIN pg_aggregate a ON a.aggfnoid = p.oid
WHERE pg_function_is_visible(p.oid) AND p.proname = 'st_summarystatsagg';

SELECT 'countagg_null_parameter_mismatch',
	(_st_countagg_combinefn(
		ROW(1, NULL, TRUE, 1)::agg_count,
		ROW(2, 1, TRUE, 1)::agg_count
	)).count = 3;

CALL p_force_parallel_mode('off');
SET max_parallel_workers_per_gather = 0;

-- The mask selects -10 and id from the top row. Sample whole tiles across
-- the table so several workers see them without rasterizing 20,000 masks.
CREATE TEMP TABLE raster_parallel_agg_serial AS
SELECT
	ST_RasterExtent(ST_SetUpperLeft(rast, (id - 1) * 2, (id - 1) * 4)) AS grid_extent,
	ST_CountAgg(rast, 1, TRUE, 1) AS count_full,
	ST_CountAgg(rast, 1, TRUE) AS count_default_sample,
	ST_CountAgg(rast, TRUE) AS count_default_band,
	ST_SummaryStatsAgg(rast, 1, TRUE, 1) AS stats_full,
	ST_SummaryStatsAgg(rast, TRUE, 1) AS stats_default_band,
	ST_SummaryStatsAgg(rast, 1, TRUE) AS stats_default_sample,
	ST_CountAgg(rast, ST_MakeEnvelope(0, 9, 2, 10), 1, TRUE, FALSE)
		FILTER (WHERE id % 100 = 0) AS masked_count,
	ST_SummaryStatsAgg(rast, ST_MakeEnvelope(0, 9, 2, 10), 1, TRUE, FALSE)
		FILTER (WHERE id % 100 = 0) AS masked
FROM raster_parallel_agg_test;

CALL p_force_parallel_mode('on');
SET parallel_setup_cost = 0;
SET parallel_tuple_cost = 0;
SET min_parallel_table_scan_size = 0;
SET max_parallel_workers_per_gather = 4;
SET parallel_leader_participation = off;

SELECT 'countagg_plan',
	qnodes('SELECT ST_CountAgg(rast, 1, TRUE, 1) FROM raster_parallel_agg_test');

SELECT 'summarystatsagg_plan',
	qnodes('SELECT ST_SummaryStatsAgg(rast, 1, TRUE, 1) FROM raster_parallel_agg_test');

SELECT 'masked_stats_plan',
	qnodes('SELECT ST_CountAgg(rast, ST_MakeEnvelope(0, 9, 2, 10), 1, TRUE, FALSE),
		ST_SummaryStatsAgg(rast, ST_MakeEnvelope(0, 9, 2, 10), 1, TRUE, FALSE)
		FILTER (WHERE id % 100 = 0) FROM raster_parallel_agg_test');

-- Different origins force each worker to track its own grid offsets.
SELECT 'rasterextent_plan',
	qnodes('SELECT ST_RasterExtent(ST_SetUpperLeft(rast, (id - 1) * 2, (id - 1) * 4))
		FROM raster_parallel_agg_test');

WITH parallel_result AS (
	SELECT
		ST_RasterExtent(ST_SetUpperLeft(rast, (id - 1) * 2, (id - 1) * 4)) AS grid_extent,
		ST_CountAgg(rast, 1, TRUE, 1) AS count_full,
		ST_CountAgg(rast, 1, TRUE) AS count_default_sample,
		ST_CountAgg(rast, TRUE) AS count_default_band,
		ST_SummaryStatsAgg(rast, 1, TRUE, 1) AS stats_full,
		ST_SummaryStatsAgg(rast, TRUE, 1) AS stats_default_band,
		ST_SummaryStatsAgg(rast, 1, TRUE) AS stats_default_sample,
		ST_CountAgg(rast, ST_MakeEnvelope(0, 9, 2, 10), 1, TRUE, FALSE)
			FILTER (WHERE id % 100 = 0) AS masked_count,
		ST_SummaryStatsAgg(rast, ST_MakeEnvelope(0, 9, 2, 10), 1, TRUE, FALSE)
			FILTER (WHERE id % 100 = 0) AS masked
	FROM raster_parallel_agg_test
)
SELECT 'parallel_results',
	ST_AsText(p.grid_extent), p.grid_extent = s.grid_extent,
	p.count_full = s.count_full,
	p.count_default_sample = s.count_default_sample,
	p.count_default_band = s.count_default_band,
	(p.stats_full).count = (s.stats_full).count,
	round((p.stats_full).sum::numeric, 3) = round((s.stats_full).sum::numeric, 3),
	round((p.stats_full).mean::numeric, 3) = round((s.stats_full).mean::numeric, 3),
	round((p.stats_full).stddev::numeric, 3) = round((s.stats_full).stddev::numeric, 3),
	(p.stats_full).min = (s.stats_full).min,
	(p.stats_full).max = (s.stats_full).max,
	p.stats_default_band = p.stats_full,
	p.stats_default_sample = p.stats_full,
	p.masked_count = 400 AND p.masked_count = s.masked_count,
	(p.masked).count = 400 AND (p.masked).count = (s.masked).count,
	(p.masked).sum = 2008000 AND (p.masked).sum = (s.masked).sum,
	(p.masked).mean = (s.masked).mean,
	abs((p.masked).stddev - (s.masked).stddev) < 1e-8,
	(p.masked).min = -10 AND (p.masked).max = 20000
FROM parallel_result p, raster_parallel_agg_serial s;

-- Exercise partial states containing only NULL or NODATA rasters.
SET client_min_messages = warning;
SELECT 'parallel_empty_states',
	ST_CountAgg(NULL::raster, TRUE) = 0,
	(ST_SummaryStatsAgg(NULL::raster, TRUE, 1)).count = 0,
	(ST_SummaryStatsAgg(ST_AddBand(ST_MakeEmptyRaster(rast),
		'64BF'::text, 0, 0), TRUE, 1)).count = 0
FROM raster_parallel_agg_test;

-- Each column is constant, so sampling either row selects exactly [1,3].
-- Included NODATA contributes [0,0], giving count=4, mean=1 and sample Q=6.
CREATE TABLE raster_parallel_sample_test AS
SELECT id, CASE WHEN id % 2 = 1 THEN
	ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 2, 1, -1, 0, 0, 0), '64BF'::text, 0, 0)
ELSE ST_SetValue(ST_SetValue(
	ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 2, 1, -1, 0, 0, 0), '64BF'::text, 1, 0),
	1, 2, 1, 3), 1, 2, 2, 3) END AS rast
FROM generate_series(1, 20000) id;
ALTER TABLE raster_parallel_sample_test SET (parallel_workers = 4);
ANALYZE raster_parallel_sample_test (id);

SELECT 'sampled_nodata_orders',
	(a).count = 4 AND (a).sum = 4 AND (a).mean = 1
		AND abs((a).stddev - sqrt(2.0)) < 1e-10 AND (a).min = 0 AND (a).max = 3,
	(b).count = 4 AND (b).sum = 4 AND (b).mean = 1
		AND abs((b).stddev - sqrt(2.0)) < 1e-10 AND (b).min = 0 AND (b).max = 3
FROM (SELECT ST_SummaryStatsAgg(rast, 1, FALSE, 0.5 ORDER BY id) a,
	ST_SummaryStatsAgg(rast, 1, FALSE, 0.5 ORDER BY id DESC) b
	FROM raster_parallel_sample_test WHERE id <= 2) s;

SELECT 'sampled_nodata_plan',
	qnodes('SELECT ST_SummaryStatsAgg(rast, 1, FALSE, 0.5) FROM raster_parallel_sample_test');
SELECT 'sampled_nodata_parallel', (s).count = 40000, (s).sum = 40000,
	(s).mean = 1, abs((s).stddev - sqrt(60000.0 / 39999)) < 1e-10,
	(s).min = 0, (s).max = 3
FROM (SELECT ST_SummaryStatsAgg(rast, 1, FALSE, 0.5) s
	FROM raster_parallel_sample_test) r;
SELECT 'full_nodata_parallel', (s).count = 80000, (s).sum = 80000,
	(s).mean = 1, abs((s).stddev - sqrt(1.5)) < 1e-10,
	(s).min = 0, (s).max = 3
FROM (SELECT ST_SummaryStatsAgg(rast, 1, FALSE, 1) s
	FROM raster_parallel_sample_test) r;

-- Half the tiles are entirely NoData. Compare an explicit search list,
-- nonuniform bin edges and out-of-order quantiles after partial aggregation.
CREATE TEMP VIEW raster_distributions AS
SELECT ST_ValueCountAgg(rast, 1, false, ARRAY[0, 3, 4]::float8[]) AS freq,
	ST_HistogramAgg(rast, 1, false, ARRAY[0, 1, 3]::float8[]) AS bins,
	ST_QuantileAgg(rast, 1, false, ARRAY[1, 0.5, 0]::float8[]) AS ranks,
	ST_ValueCountAgg(rast, 1, false,
		CASE WHEN id % 2 = 1 THEN ARRAY[0, 1, 4]::float8[] END) AS mixed
FROM raster_parallel_sample_test;

SELECT 'distribution_plan', qnodes('SELECT * FROM raster_distributions');
CREATE TEMP TABLE distribution_parallel AS SELECT * FROM raster_distributions;
SET max_parallel_workers_per_gather = 0;
SELECT 'distribution_results', p.freq = s.freq, p.bins = s.bins, p.ranks = s.ranks,
	(p.freq[1]).count, (p.freq[2]).percent, (p.freq[3]).count,
	(p.bins[1]).count, (p.bins[2]).count,
	(p.ranks[1]).value, (p.ranks[2]).value, (p.ranks[3]).value
FROM distribution_parallel p, raster_distributions s;
SELECT 'distribution_mixed', p.mixed = s.mixed,
	ARRAY(SELECT value FROM unnest(p.mixed)), ARRAY(SELECT count FROM unnest(p.mixed))
FROM distribution_parallel p, raster_distributions s;
DROP TABLE distribution_parallel;
DROP VIEW raster_distributions;

DROP TABLE raster_parallel_sample_test;

RESET client_min_messages;
RESET parallel_leader_participation;
RESET max_parallel_workers_per_gather;
RESET min_parallel_table_scan_size;
RESET parallel_tuple_cost;
RESET parallel_setup_cost;
CALL p_force_parallel_mode('off');

DROP TABLE raster_parallel_agg_serial;
DROP TABLE raster_parallel_agg_test;
DROP FUNCTION qnodes(text);
DROP PROCEDURE p_force_parallel_mode(text);

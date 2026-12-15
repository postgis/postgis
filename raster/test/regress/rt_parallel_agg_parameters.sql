CREATE TABLE raster_parallel_agg_parameters AS
SELECT i,
	ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 2, 1, -1, 0, 0, 0),
		'8BUI'::text, 1, 1), '8BUI'::text, 100, 0) AS rast,
	CASE WHEN i <= 100 THEN 1 ELSE 2 END::integer AS band_index
FROM generate_series(1, 200000) AS g(i);
ALTER TABLE raster_parallel_agg_parameters SET (parallel_workers = 1);
ANALYZE raster_parallel_agg_parameters (i, band_index);

CREATE FUNCTION raster_parallel_agg_parameter_plan(q text) RETURNS text
LANGUAGE plpgsql AS
$$
DECLARE
	exp text;
	mat text[];
	ret text[];
BEGIN
	FOR exp IN EXECUTE 'EXPLAIN (COSTS OFF) ' || q LOOP
		mat := regexp_matches(exp, ' *(?:-> *)?(Gather|Partial Aggregate|Parallel Seq Scan)');
		IF mat IS NOT NULL THEN
			ret := array_append(ret, mat[1]);
		END IF;
	END LOOP;
	RETURN array_to_string(ret, ',');
END;
$$;

SET max_parallel_workers = 2;
SET max_parallel_workers_per_gather = 1;
SET min_parallel_table_scan_size = 0;
SET parallel_setup_cost = 0;
SET parallel_tuple_cost = 0;

SELECT 'varying_parameter_parallel_plan',
	raster_parallel_agg_parameter_plan(
		'SELECT ST_SummaryStatsAgg(rast, band_index, true, 1.0) FROM raster_parallel_agg_parameters'
	) = 'Gather,Partial Aggregate,Parallel Seq Scan';

SET client_min_messages = warning;
SET max_parallel_workers_per_gather = 0;
SELECT 'summary_serial', (stats).count, (stats).sum
FROM (SELECT ST_SummaryStatsAgg(rast, band_index, true, 1.0) AS stats
	FROM raster_parallel_agg_parameters) AS summary;

SET max_parallel_workers_per_gather = 1;
SELECT 'summary_parallel', (stats).count, (stats).sum
FROM (SELECT ST_SummaryStatsAgg(rast, band_index, true, 1.0) AS stats
	FROM raster_parallel_agg_parameters) AS summary;

SELECT 'countagg_varying_parameter_parallel_plan',
	raster_parallel_agg_parameter_plan(
		'SELECT ST_CountAgg(rast, band_index, true, 1.0) FROM raster_parallel_agg_parameters'
	) = 'Gather,Partial Aggregate,Parallel Seq Scan';

SET max_parallel_workers_per_gather = 0;
SELECT 'countagg_serial', ST_CountAgg(rast, band_index, true, 1.0)
FROM raster_parallel_agg_parameters;

SET max_parallel_workers_per_gather = 1;
SELECT 'countagg_parallel', ST_CountAgg(rast, band_index, true, 1.0)
FROM raster_parallel_agg_parameters;

-- Each partition contributes a separate partial state. The two bands have
-- 200000 and 100000 pixels. Squaring the mean difference and multiplying
-- both counts before dividing by their sum would overflow.
CREATE TABLE raster_moments (part integer, id integer, rast raster, samples raster, shifted raster) PARTITION BY LIST (part);
CREATE TABLE raster_moments_a PARTITION OF raster_moments FOR VALUES IN (1) WITH (parallel_workers = 0);
CREATE TABLE raster_moments_b PARTITION OF raster_moments FOR VALUES IN (2) WITH (parallel_workers = 0);
INSERT INTO raster_moments (part, id, rast, samples)
SELECT part, id,
	ST_AddBand(ST_MakeEmptyRaster(CASE part WHEN 1 THEN 10 ELSE 5 END, 10, 0, 0, 1),
		1, '64BF', CASE part WHEN 1 THEN 0 ELSE 1e150 END, NULL),
	ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '8BUI', 1, NULL),
		1, 1, 1, ARRAY[[1,3],[1,3]]::float8[])
FROM generate_series(1, 2) part CROSS JOIN generate_series(1, 2000) id;
-- The first partial mean is halfway between adjacent doubles.
-- Preserve the half step when merging [x, x+d] with [x+d].
UPDATE raster_moments SET shifted = CASE part WHEN 1 THEN
	ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1), 1, '64BF', x, NULL),
		1, 1, 1, ARRAY[[x,x+d]]::float8[])
	ELSE ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '64BF', x+d, NULL) END
FROM (SELECT power(2::float8, 564) x, power(2::float8, 512) d) v
WHERE id = 1;
ANALYZE raster_moments (part);

-- Partitionwise aggregation forces two nonempty states even if a single
-- worker scans both partitions. Swap the sampling fractions to exercise
-- both merge orders on the same pixels. The two singletons have a finite
-- moment even though the square of their difference overflows.
SET parallel_leader_participation = off;
SET max_parallel_workers_per_gather = 2;
SET enable_partitionwise_aggregate = on;
CREATE VIEW raster_moments_stats AS
SELECT ST_SummaryStatsAgg(rast, 1, TRUE) AS m,
	ST_SummaryStatsAgg(samples, TRUE, CASE part WHEN 1 THEN 0.5 ELSE NULL END) AS a,
	ST_SummaryStatsAgg(samples, TRUE, CASE part WHEN 1 THEN 1 ELSE 0.5 END) AS b,
	ST_SummaryStatsAgg(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '64BF',
		CASE part WHEN 1 THEN 0 ELSE 1.5e154 END, NULL), 1, TRUE) FILTER (WHERE id = 1) AS pair,
	ST_SummaryStatsAgg(shifted, 1, TRUE) FILTER (WHERE id = 1) AS high,
	-- One partial has no ordered pixels. Keep the other's extrema.
	ST_SummaryStatsAgg(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '64BF',
		CASE WHEN part = 1 THEN 'NaN'::float8 WHEN id = 1 THEN -50 ELSE 100 END, -9999),
		1, TRUE) FILTER (WHERE id <= 2) AS mixed,
	ST_SummaryStatsAgg(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '64BF',
		CASE part WHEN 1 THEN 1 ELSE '-Infinity'::float8 END, NULL),
		1, TRUE) FILTER (WHERE id = 1) AS unbounded_values,
	-- The exact second moment of the two constant tiles is less than
	-- half an ulp below DBL_MAX. Even the final addition can overflow.
	ST_SummaryStatsAgg(ST_AddBand(ST_MakeEmptyRaster(CASE part WHEN 1 THEN 2 ELSE 8 END, 1, 0, 0, 1),
		1, '64BF', CASE part WHEN 1 THEN 0 ELSE 1.0599802872171479e154 END, NULL),
		1, TRUE) FILTER (WHERE id = 1) AS edge,
	-- Equal numbers of opposite pixels split 153 to 147. The first sample
	-- deviation fits just below DBL_MAX. The two-pixel sample exceeds it.
	ST_SummaryStatsAgg(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '64BF',
		CASE WHEN part = 1 AND id < 152 THEN v ELSE -v END, NULL), TRUE, 0.5)
		FILTER (WHERE id BETWEEN 2 AND CASE part WHEN 1 THEN 154 ELSE 148 END) AS finite,
	ST_SummaryStatsAgg(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '64BF',
		CASE part WHEN 1 THEN v ELSE -v END, NULL), TRUE, 0.5) FILTER (WHERE id = 2) AS overflow,
	-- The first partial sums to zero. Only the second contributes to the sum.
	ST_SummaryStatsAgg(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '64BF',
		CASE part WHEN 1 THEN (ARRAY[3*x+2*d,-x,-x-d,-x,-d])[id-1] ELSE 1 END, NULL), TRUE, 1)
		FILTER (WHERE id BETWEEN 2 AND CASE part WHEN 1 THEN 6 ELSE 2 END) AS tail,
	-- The second worker contributes one extra pixel to two opposite pairs.
	ST_SummaryStatsAgg(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '64BF',
		CASE id WHEN 2 THEN 1.7976931348623157e308::float8
			WHEN 3 THEN -1.7976931348623157e308 ELSE 4.2355096639790853e300 END, NULL), TRUE, 0.5)
		FILTER (WHERE id BETWEEN 2 AND CASE part WHEN 1 THEN 3 ELSE 4 END) AS midpoint
FROM raster_moments CROSS JOIN (SELECT 1.7946944786715081e308::float8 v,
	power(2::float8, 448) x, power(2::float8, 396) d) vals;
SELECT 'partial_moments_plan',
	raster_parallel_agg_parameter_plan('SELECT * FROM raster_moments_stats')
		LIKE '%Partial Aggregate%Partial Aggregate%';
SELECT 'partial_moments', (m).count = 300000, abs((m).stddev / 1e150 - sqrt(2.0) / 3) < 1e-12,
	(a).count = 12000, (b).count = 12000,
	abs((a).stddev - sqrt(12000.0 / 11999)) < 1e-12,
	abs((b).stddev - sqrt(12000.0 / 11999)) < 1e-12,
	(pair).count = 2 AND abs((pair).stddev / 1e154 - 0.75) < 1e-12,
	(mixed).count = 4 AND (mixed).min = -50 AND (mixed).max = 100,
	(unbounded_values).min = '-Infinity'::float8 AND (unbounded_values).stddev = 'NaN'::float8,
	(high).mean = (high).max AND (high).count = 3,
	abs((high).stddev / power(2::float8, 512) - sqrt(2.0) / 3) < 1e-12,
	(edge).count = 10 AND abs((edge).stddev / 1.0599802872171479e154 - 0.4) < 1e-12,
	(finite).count = 300 AND abs((finite).stddev / 1.7976931348623157e308 - 1) < 1e-14,
	(overflow).count = 2 AND (overflow).stddev = 'Infinity'::float8,
	(tail).count = 6 AND (tail).sum = 1 AND (tail).mean = 1::float8 / 6,
	(midpoint).count = 5 AND (midpoint).stddev = 1.7976931348623157e308::float8
FROM raster_moments_stats;
DROP VIEW raster_moments_stats;
DROP TABLE raster_moments;
RESET enable_partitionwise_aggregate;
RESET parallel_leader_participation;

RESET client_min_messages;
DROP FUNCTION raster_parallel_agg_parameter_plan(text);
DROP TABLE raster_parallel_agg_parameters;
RESET max_parallel_workers;
RESET max_parallel_workers_per_gather;
RESET min_parallel_table_scan_size;
RESET parallel_setup_cost;
RESET parallel_tuple_cost;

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

RESET client_min_messages;
DROP FUNCTION raster_parallel_agg_parameter_plan(text);
DROP TABLE raster_parallel_agg_parameters;
RESET max_parallel_workers;
RESET max_parallel_workers_per_gather;
RESET min_parallel_table_scan_size;
RESET parallel_setup_cost;
RESET parallel_tuple_cost;

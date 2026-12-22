SET client_min_messages TO warning;

-- 1. All 4 overloads + case-insensitive blend mode
WITH layers(z, rast) AS (
	VALUES
		(1, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 100, 0)),
		(2, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 200, 0))
)
SELECT 'overloads',
	ST_DumpValues(ST_Composite(rast ORDER BY z), 1, false),
	ST_DumpValues(ST_Composite(rast, 'ADD' ORDER BY z), 1, false),
	ST_DumpValues(ST_Composite(rast, 'Over', 0.5 ORDER BY z), 1, false),
	ST_DumpValues(ST_Composite(rast, 'over', 0.5, 0.0 ORDER BY z), 1, false)
FROM layers;

-- 2. All 6 blend modes on 8BUI (base 100, top 200, opacity 0.5) and soft_light on 64BF
WITH base AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 100, 0) AS rast
), top AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 200, 0) AS rast
), fbase AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '64BF', 0.2, -1) AS rast
), ftop AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '64BF', 0.8, -1) AS rast
)
SELECT 'blend_modes',
	ST_Value((SELECT ST_Composite(r.rast, 'over', 0.5 ORDER BY r.z) FROM (VALUES (1, base.rast), (2, top.rast)) r(z, rast)), 1, 1, 1),
	ST_Value((SELECT ST_Composite(r.rast, 'multiply', 0.5 ORDER BY r.z) FROM (VALUES (1, base.rast), (2, top.rast)) r(z, rast)), 1, 1, 1),
	ST_Value((SELECT ST_Composite(r.rast, 'screen', 0.5 ORDER BY r.z) FROM (VALUES (1, base.rast), (2, top.rast)) r(z, rast)), 1, 1, 1),
	ST_Value((SELECT ST_Composite(r.rast, 'overlay', 0.5 ORDER BY r.z) FROM (VALUES (1, base.rast), (2, top.rast)) r(z, rast)), 1, 1, 1),
	ST_Value((SELECT ST_Composite(r.rast, 'soft_light', 0.5 ORDER BY r.z) FROM (VALUES (1, base.rast), (2, top.rast)) r(z, rast)), 1, 1, 1),
	ST_Value((SELECT ST_Composite(r.rast, 'add', 0.5 ORDER BY r.z) FROM (VALUES (1, base.rast), (2, top.rast)) r(z, rast)), 1, 1, 1),
	round(ST_Value((SELECT ST_Composite(r.rast, 'soft_light', 1.0 ORDER BY r.z) FROM (VALUES (1, fbase.rast), (2, ftop.rast)) r(z, rast)), 1, 1, 1)::numeric, 8)
FROM base, top, fbase, ftop;

-- 3. 1-band broadcast onto 3-band RGB
WITH layers(z, rast) AS (
	VALUES
		(1, ST_AddBand(
			ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0),
			ARRAY[
				ROW(1, '8BUI', 20, 0),
				ROW(2, '8BUI', 40, 0),
				ROW(3, '8BUI', 60, 0)
			]::addbandarg[]
		)),
		(2, ST_AddBand(ST_MakeEmptyRaster(1, 1, 1, -1, 1, -1, 0, 0, 0), 1, '8BUI', 200, 0))
), comp AS (
	SELECT ST_Composite(rast, 'over', 0.5 ORDER BY z) AS rast FROM layers
)
SELECT 'broadcast_1_to_3',
	ST_DumpValues(rast, 1, false),
	ST_DumpValues(rast, 2, false),
	ST_DumpValues(rast, 3, false)
FROM comp;

-- 4. N+1-band RGBA (4 onto 3) and GA (2 onto 1) with NODATA handling
WITH rgb AS (
	SELECT ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_AddBand(
					ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0),
					ARRAY[
						ROW(1, '8BUI', 100, 0),
						ROW(2, '8BUI', 100, 0),
						ROW(3, '8BUI', 100, 0)
					]::addbandarg[]
				),
				1, 3, 3, NULL
			),
			2, 3, 3, NULL
		),
		3, 3, 3, NULL
	) AS rast
), rgba AS (
	SELECT ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_AddBand(
					ST_MakeEmptyRaster(2, 2, 1, -1, 1, -1, 0, 0, 0),
					ARRAY[
						ROW(1, '8BUI', 200, 0),
						ROW(2, '8BUI', 40, 0),
						ROW(3, '8BUI', 20, 0),
						ROW(4, '8BUI', 255, 254)
					]::addbandarg[]
				),
				4, 2, 1, 0
			),
			4, 1, 2, NULL
		),
		4, 2, 2, 128
	) AS rast
), comp AS (
	SELECT ST_Composite(r.rast ORDER BY r.z) AS rast
	FROM (VALUES (1, (SELECT rast FROM rgb)), (2, (SELECT rast FROM rgba))) r(z, rast)
), ga_comp AS (
	SELECT ST_Composite(r.rast ORDER BY r.z) AS rast
	FROM (
		VALUES
			(1, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '16BUI', 1000, 0)),
			(2, ST_AddBand(
				ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0),
				ARRAY[
					ROW(1, '16BUI', 3000, 0),
					ROW(2, '16BUI', 32768, 0)
				]::addbandarg[]
			))
	) r(z, rast)
)
SELECT 'rgba_and_ga',
	ST_DumpValues(comp.rast, 1),
	ST_DumpValues(comp.rast, 2),
	ST_DumpValues(ga_comp.rast, 1)
FROM comp, ga_comp;

-- 5. Sub-extent & expanded-extent (inset-first vs base-first, disjoint mosaic, no-nodata expand)
WITH base AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(4, 4, 0, 0, 1, -1, 0, 0, 4326), 1, '8BUI', 10, NULL) AS rast
), inset AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(2, 2, 1, -1, 1, -1, 0, 0, 4326), 1, '8BUI', 90, 0) AS rast
), tile_r AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(2, 2, 4, 0, 1, -1, 0, 0, 4326), 1, '8BUI', 50, 0) AS rast
), inset_first AS (
	SELECT ST_Composite(r.rast, 'over', 0.5 ORDER BY r.z) AS rast
	FROM (VALUES (1, (SELECT rast FROM inset)), (2, (SELECT rast FROM base))) r(z, rast)
), base_first AS (
	SELECT ST_Composite(r.rast, 'over', 0.5 ORDER BY r.z) AS rast
	FROM (VALUES (1, (SELECT rast FROM base)), (2, (SELECT rast FROM inset))) r(z, rast)
), mosaic AS (
	SELECT ST_Composite(r.rast ORDER BY r.z) AS rast
	FROM (VALUES (1, (SELECT rast FROM base)), (2, (SELECT rast FROM tile_r))) r(z, rast)
)
SELECT 'extent_expansion',
	ST_Width(inset_first.rast), ST_Height(inset_first.rast),
	ST_UpperLeftX(inset_first.rast), ST_UpperLeftY(inset_first.rast),
	ST_DumpValues(inset_first.rast, 1),
	ST_DumpValues(base_first.rast, 1),
	ST_Width(mosaic.rast), ST_Height(mosaic.rast),
	ST_DumpValues(mosaic.rast, 1)
FROM inset_first, base_first, mosaic;

-- 6. Feathering seam smoothing + interior NODATA hole fade
WITH bg AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(9, 9, 0, 0, 1, -1, 0, 0, 0), 1, '64BF', 0.0, -1) AS rast
), fg AS (
	SELECT ST_SetValue(
		ST_AddBand(ST_MakeEmptyRaster(9, 9, 0, 0, 1, -1, 0, 0, 0), 1, '64BF', 100.0, -1),
		1, 5, 5, NULL
	) AS rast
), comp AS (
	SELECT ST_Composite(r.rast, 'over', 1.0, 2.0 ORDER BY r.z) AS rast
	FROM (VALUES (1, (SELECT rast FROM bg)), (2, (SELECT rast FROM fg))) r(z, rast)
)
SELECT 'feathering',
	round(ST_Value(rast, 1, 1, 5)::numeric, 4) AS edge_val,
	round(ST_Value(rast, 1, 2, 5)::numeric, 4) AS near_edge_val,
	round(ST_Value(rast, 1, 3, 3)::numeric, 4) AS interior_val,
	round(ST_Value(rast, 1, 4, 5)::numeric, 4) AS hole_adj_val,
	round(ST_Value(rast, 1, 5, 5)::numeric, 4) AS hole_center_val
FROM comp;

-- 7. ORDER BY, GROUP BY, Window OVER, NULL / empty / 0-band handling
WITH layers(grp, z, rast) AS (
	VALUES
		('g1', 1, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 10, 0)),
		('g1', 2, ST_MakeEmptyRaster(0, 0, 0, 0, 1, -1, 0, 0, 0)),
		('g1', 3, ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0)),
		('g1', 4, NULL::raster),
		('g1', 5, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 20, 0)),
		('g2', 1, ST_MakeEmptyRaster(0, 0, 0, 0, 1, -1, 0, 0, 0)),
		('g2', 2, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 55, 0))
)
SELECT 'group_by', grp, ST_DumpValues(ST_Composite(rast ORDER BY z), 1, false)
FROM layers
GROUP BY grp
ORDER BY grp;

WITH steps(z, rast) AS (
	VALUES
		(1, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 10, 0)),
		(2, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 30, 0))
)
SELECT 'window_over', z,
	ST_DumpValues(ST_Composite(rast, 'over', 0.5) OVER (ORDER BY z ROWS BETWEEN UNBOUNDED PRECEDING AND CURRENT ROW), 1, false)
FROM steps
ORDER BY z;

SELECT 'null_and_empty_only',
	ST_Composite(NULL::raster) IS NULL,
	ST_Composite(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0)) FILTER (WHERE false) IS NULL,
	ST_IsEmpty(ST_Composite(ST_MakeEmptyRaster(0, 0, 0, 0, 1, -1, 0, 0, 0)));

-- 8. Parallel catalog & plan safety (PARALLEL = SAFE, no COMBINEFUNC, ORDER BY disables partial agg)
SELECT 'parallel_catalog',
	count(*) AS total_overloads,
	count(*) FILTER (WHERE p.proparallel = 's') AS parallel_safe_count,
	count(*) FILTER (WHERE a.aggcombinefn = 0::oid) AS no_combinefn_count
FROM pg_proc p
JOIN pg_aggregate a ON a.aggfnoid = p.oid
WHERE pg_function_is_visible(p.oid)
	AND p.proname = 'st_composite'
	AND p.prokind = 'a';

CREATE TEMP TABLE rt_composite_par_test AS
SELECT id,
	ST_AddBand(ST_MakeEmptyRaster(4, 4, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', (id % 200 + 1)::float8, 0) AS rast
FROM generate_series(1, 2000) AS id;

ALTER TABLE rt_composite_par_test SET (parallel_workers = 2);
ANALYZE rt_composite_par_test (id);

CREATE OR REPLACE FUNCTION _rt_comp_qnodes(q text) RETURNS text
LANGUAGE plpgsql AS $$
DECLARE
	exp text;
	mat text[];
	ret text[];
BEGIN
	FOR exp IN EXECUTE 'EXPLAIN (COSTS OFF) ' || q LOOP
		mat := regexp_matches(exp, ' *(?:-> *)?(Finalize Aggregate|Gather|Partial Aggregate|Parallel Seq Scan|Aggregate)');
		IF mat IS NOT NULL THEN
			ret := array_append(ret, mat[1]);
		END IF;
	END LOOP;
	RETURN coalesce(array_to_string(ret, ','), '');
END;
$$;

DO $$
BEGIN
	IF EXISTS (SELECT 1 FROM pg_settings WHERE name = 'debug_parallel_query') THEN
		PERFORM set_config('debug_parallel_query', 'on', false);
	ELSE
		PERFORM set_config('force_parallel_mode', 'on', false);
	END IF;
END;
$$;
SET parallel_setup_cost = 0;
SET parallel_tuple_cost = 0;
SET min_parallel_table_scan_size = 0;
SET max_parallel_workers_per_gather = 2;

SELECT 'parallel_plan_checks',
	_rt_comp_qnodes('SELECT ST_Composite(rast ORDER BY id) FROM rt_composite_par_test') NOT LIKE '%Partial Aggregate%',
	_rt_comp_qnodes('SELECT ST_Composite(rast) FROM rt_composite_par_test') NOT LIKE '%Partial Aggregate%',
	ST_Value(ST_Composite(rast, 'over', 0.5 ORDER BY id), 1, 1, 1) > 0,
	ST_Value((SELECT ST_Composite(rast) FROM rt_composite_par_test), 1, 1, 1) > 0
FROM rt_composite_par_test;

RESET max_parallel_workers_per_gather;
RESET min_parallel_table_scan_size;
RESET parallel_tuple_cost;
RESET parallel_setup_cost;
DO $$
BEGIN
	IF EXISTS (SELECT 1 FROM pg_settings WHERE name = 'debug_parallel_query') THEN
		EXECUTE 'RESET debug_parallel_query';
	ELSE
		EXECUTE 'RESET force_parallel_mode';
	END IF;
END;
$$;
DROP FUNCTION _rt_comp_qnodes(text);
DROP TABLE rt_composite_par_test;

-- 9. Error cases
CREATE FUNCTION _rt_comp_err(sql_cmd text) RETURNS text AS $$
BEGIN
	EXECUTE sql_cmd;
	RETURN 'no error';
EXCEPTION WHEN OTHERS THEN
	RETURN SQLERRM;
END;
$$ LANGUAGE plpgsql;

SELECT 'err_blend_mode',
	_rt_comp_err($$ SELECT ST_Composite(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0), 'bogus') $$);

SELECT 'err_opacity_high',
	_rt_comp_err($$ SELECT ST_Composite(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0), 'over', 1.5) $$);

SELECT 'err_opacity_nan',
	_rt_comp_err($$ SELECT ST_Composite(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0), 'over', 'NaN'::float8) $$);

SELECT 'err_feather_neg',
	_rt_comp_err($$ SELECT ST_Composite(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0), 'over', 1.0, -0.5) $$);

SELECT 'err_srid_mismatch',
	_rt_comp_err($$
		SELECT ST_Composite(r.rast ORDER BY r.z) FROM (VALUES
			(1, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 4326), 1, '8BUI', 1, 0)),
			(2, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 3857), 1, '8BUI', 2, 0))
		) r(z, rast)
	$$);

SELECT 'err_alignment_mismatch',
	_rt_comp_err($$
		SELECT ST_Composite(r.rast ORDER BY r.z) FROM (VALUES
			(1, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0)),
			(2, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0.5, 0, 1, -1, 0, 0, 0), 1, '8BUI', 2, 0))
		) r(z, rast)
	$$);

SELECT 'err_band_mismatch',
	_rt_comp_err($$
		SELECT ST_Composite(r.rast ORDER BY r.z) FROM (VALUES
			(1, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1,'8BUI',1,0), ROW(2,'8BUI',1,0), ROW(3,'8BUI',1,0)]::addbandarg[])),
			(2, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1,'8BUI',2,0), ROW(2,'8BUI',2,0)]::addbandarg[]))
		) r(z, rast)
	$$);

DROP FUNCTION _rt_comp_err(text);

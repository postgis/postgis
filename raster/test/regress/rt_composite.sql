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

-- 10. Quality-guided seam compositing ('min_band' / 'max_band')
WITH a AS (
	SELECT ST_SetValue(
		ST_SetValue(
			ST_AddBand(
				ST_MakeEmptyRaster(4, 1, 0, 0, 1, -1, 0, 0, 0),
				ARRAY[ROW(1, '64BF', 100, -9999), ROW(2, '64BF', 2.0, -9999)]::addbandarg[]
			),
			2, 2, 1, 0.5
		),
		2, 3, 1, NULL
	) AS rast
), b AS (
	SELECT ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_AddBand(
					ST_MakeEmptyRaster(4, 1, 0, 0, 1, -1, 0, 0, 0),
					ARRAY[ROW(1, '64BF', 200, -9999), ROW(2, '64BF', 0.5, -9999)]::addbandarg[]
				),
				2, 2, 1, 2.0
			),
			2, 3, 1, 1.5
		),
		2, 4, 1, 'NaN'::float8
	) AS rast
), ab AS (
	SELECT ST_Composite(r.rast, 'min_band' ORDER BY r.z) AS rast
	FROM (VALUES (1, (SELECT rast FROM a)), (2, (SELECT rast FROM b))) r(z, rast)
), ba AS (
	SELECT ST_Composite(r.rast, 'MIN_BAND' ORDER BY r.z) AS rast
	FROM (VALUES (1, (SELECT rast FROM b)), (2, (SELECT rast FROM a))) r(z, rast)
)
SELECT 'min_band_order_invariant',
	ST_DumpValues(ab.rast, 1, false),
	ST_DumpValues(ab.rast, 2, false),
	ST_DumpValues(ab.rast, 1, false) = ST_DumpValues(ba.rast, 1, false),
	ST_DumpValues(ab.rast, 2, false) = ST_DumpValues(ba.rast, 2, false)
FROM ab, ba;

WITH a AS (
	SELECT ST_SetValue(
		ST_AddBand(
			ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0),
			ARRAY[ROW(1, '64BF', 10, -1), ROW(2, '64BF', 100, -1), ROW(3, '64BF', 0.4, -1)]::addbandarg[]
		),
		3, 2, 1, 0.9
	) AS rast
), b AS (
	SELECT ST_SetValue(
		ST_AddBand(
			ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0),
			ARRAY[ROW(1, '64BF', 20, -1), ROW(2, '64BF', 200, -1), ROW(3, '64BF', 0.8, -1)]::addbandarg[]
		),
		3, 2, 1, 0.2
	) AS rast
), ab AS (
	SELECT ST_Composite(r.rast, 'max_band' ORDER BY r.z) AS rast
	FROM (VALUES (1, (SELECT rast FROM a)), (2, (SELECT rast FROM b))) r(z, rast)
), ba AS (
	SELECT ST_Composite(r.rast, 'Max_Band' ORDER BY r.z) AS rast
	FROM (VALUES (1, (SELECT rast FROM b)), (2, (SELECT rast FROM a))) r(z, rast)
)
SELECT 'max_band_clarity',
	ST_DumpValues(ab.rast, 1, false),
	ST_DumpValues(ab.rast, 2, false),
	ST_DumpValues(ab.rast, 3, false),
	ST_DumpValues(ab.rast, 1, false) = ST_DumpValues(ba.rast, 1, false)
FROM ab, ba;

WITH bg AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(9, 5, 0, 0, 1, -1, 0, 0, 0),
		ARRAY[ROW(1, '64BF', 0.0, -1), ROW(2, '64BF', 2.0, -1)]::addbandarg[]
	) AS rast
), fg AS (
	SELECT ST_MapAlgebra(
		ST_AddBand(
			ST_MakeEmptyRaster(9, 5, 0, 0, 1, -1, 0, 0, 0),
			ARRAY[ROW(1, '64BF', 100.0, -1), ROW(2, '64BF', 3.0, -1)]::addbandarg[]
		),
		2, '64BF', 'CASE WHEN [rast.x] >= 6 THEN 1.0 ELSE 3.0 END'
	) AS rast2,
	ST_AddBand(ST_MakeEmptyRaster(9, 5, 0, 0, 1, -1, 0, 0, 0), 1, '64BF', 100.0, -1) AS data1
), fg_full AS (
	SELECT ST_AddBand(data1, rast2, 1, 2) AS rast FROM fg
), comp AS (
	SELECT ST_Composite(r.rast, 'min_band', 1.0, 2.0 ORDER BY r.z) AS rast
	FROM (VALUES (1, (SELECT rast FROM bg)), (2, (SELECT rast FROM fg_full))) r(z, rast)
)
SELECT 'score_feather_seam',
	round(ST_Value(rast, 1, 5, 3)::numeric, 4),
	round(ST_Value(rast, 1, 6, 3)::numeric, 4),
	round(ST_Value(rast, 1, 7, 3)::numeric, 4),
	round(ST_Value(rast, 1, 8, 3)::numeric, 4),
	round(ST_Value(rast, 1, 9, 3)::numeric, 4),
	ST_Value(rast, 2, 5, 3),
	ST_Value(rast, 2, 6, 3)
FROM comp;

SELECT 'err_min_band_1band',
	_rt_comp_err($$ SELECT ST_Composite(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0), 'min_band') $$);

SELECT 'err_max_band_1band',
	_rt_comp_err($$
		SELECT ST_Composite(r.rast, 'max_band' ORDER BY r.z) FROM (VALUES
			(1, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1,'64BF',1,-1), ROW(2,'64BF',0.5,-1)]::addbandarg[])),
			(2, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '64BF', 2, -1))
		) r(z, rast)
	$$);

-- 11. Undeclared-NODATA 8BUI expansion preserves valid 0 imagery and valid score 0
WITH layers(z, rast) AS (
	VALUES
		(1, ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '8BUI', 50, NULL), ROW(2, '8BUI', 10, NULL)]::addbandarg[])),
		(2, ST_AddBand(ST_MakeEmptyRaster(1, 1, 1, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '8BUI', 0, NULL), ROW(2, '8BUI', 1, NULL)]::addbandarg[])),
		(3, ST_AddBand(ST_MakeEmptyRaster(1, 1, 1, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '8BUI', 99, NULL), ROW(2, '8BUI', 3, NULL)]::addbandarg[]))
), comp AS (
	SELECT ST_Composite(rast, 'min_band' ORDER BY z) AS rast FROM layers
)
SELECT 'min_band_zero_imagery_no_nodata',
	ST_Value(rast, 1, 1, 1),
	ST_Value(rast, 2, 1, 1),
	ST_Value(rast, 1, 2, 1),
	ST_Value(rast, 2, 2, 1)
FROM comp;

WITH layers(z, rast) AS (
	VALUES
		(1, ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '8BUI', 50, NULL), ROW(2, '8BUI', 10, NULL)]::addbandarg[])),
		(2, ST_AddBand(ST_MakeEmptyRaster(1, 1, 1, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '8BUI', 42, NULL), ROW(2, '8BUI', 0, NULL)]::addbandarg[])),
		(3, ST_AddBand(ST_MakeEmptyRaster(1, 1, 1, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '8BUI', 99, NULL), ROW(2, '8BUI', 3, NULL)]::addbandarg[]))
), comp AS (
	SELECT ST_Composite(rast, 'min_band' ORDER BY z) AS rast FROM layers
)
SELECT 'min_band_zero_score_no_nodata',
	ST_Value(rast, 1, 1, 1),
	ST_Value(rast, 2, 1, 1),
	ST_Value(rast, 1, 2, 1),
	ST_Value(rast, 2, 2, 1)
FROM comp;

WITH layers(z, rast) AS (
	VALUES
		(1, ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '8BUI', 50, NULL), ROW(2, '8BUI', 10, NULL)]::addbandarg[])),
		(2, ST_AddBand(ST_MakeEmptyRaster(1, 1, 1, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '8BUI', 25, NULL), ROW(2, '8BUI', 5, NULL)]::addbandarg[])),
		(3, ST_AddBand(ST_MakeEmptyRaster(1, 1, 1, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '8BUI', 0, NULL), ROW(2, '8BUI', 0, NULL)]::addbandarg[])),
		(4, ST_AddBand(ST_MakeEmptyRaster(1, 1, 1, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '8BUI', 99, NULL), ROW(2, '8BUI', 3, NULL)]::addbandarg[]))
), comp AS (
	SELECT ST_Composite(rast, 'min_band' ORDER BY z) AS rast FROM layers
)
SELECT 'min_band_late_zero_no_nodata',
	ST_Value(rast, 1, 1, 1),
	ST_Value(rast, 2, 1, 1),
	ST_Value(rast, 1, 2, 1),
	ST_Value(rast, 2, 2, 1)
FROM comp;

-- 12. Preserved intensity scale on promoted 8BUI->16BSI blend + 64BF -DBL_MAX
WITH layers(z, rast) AS (
	VALUES
		(1, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 100, NULL)),
		(2, ST_AddBand(ST_MakeEmptyRaster(3, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 200, NULL))
), comp AS (
	SELECT ST_Composite(rast, 'multiply', 0.5 ORDER BY z) AS rast FROM layers
)
SELECT 'multiply_expanded_no_nodata',
	ST_Value(rast, 1, 1, 1),
	ST_Value(rast, 1, 3, 1)
FROM comp;

WITH layers(z, rast) AS (
	VALUES
		(1, ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '64BF', 50, NULL), ROW(2, '64BF', 10, NULL)]::addbandarg[])),
		(2, ST_AddBand(ST_MakeEmptyRaster(1, 1, 1, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '64BF', ST_MinPossibleValue('64BF'), NULL), ROW(2, '64BF', 1, NULL)]::addbandarg[])),
		(3, ST_AddBand(ST_MakeEmptyRaster(1, 1, 1, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '64BF', 99, NULL), ROW(2, '64BF', 3, NULL)]::addbandarg[]))
), comp AS (
	SELECT ST_Composite(rast, 'min_band' ORDER BY z) AS rast FROM layers
)
SELECT 'min_band_64bf_minval_no_nodata',
	ST_Value(rast, 1, 2, 1) = ST_MinPossibleValue('64BF'),
	ST_Value(rast, 2, 2, 1)
FROM comp;

-- 13. Round-3 regressions: mixed-type multiply scale and later-layer NODATA collisions
WITH layers(z, rast) AS (
	VALUES
		(1, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 100, NULL)),
		(2, ST_AddBand(ST_MakeEmptyRaster(3, 2, 0, 0, 1, -1, 0, 0, 0), 1, '4BUI', 15, NULL))
), comp AS (
	SELECT ST_Composite(rast, 'multiply', 0.5 ORDER BY z) AS rast FROM layers
)
SELECT 'multiply_expanded_mixed_4bui',
	ST_Value(rast, 1, 1, 1),
	ST_Value(rast, 1, 3, 1)
FROM comp;

WITH layers(z, rast) AS (
	VALUES
		(1, ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '8BUI', 50, NULL), ROW(2, '8BUI', 10, NULL)]::addbandarg[])),
		(2, ST_AddBand(ST_MakeEmptyRaster(1, 1, 1, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '8BUI', 25, NULL), ROW(2, '8BUI', 5, NULL)]::addbandarg[])),
		(3, ST_AddBand(ST_MakeEmptyRaster(1, 1, 1, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '16BSI', -32768, NULL), ROW(2, '8BUI', 0, NULL)]::addbandarg[])),
		(4, ST_AddBand(ST_MakeEmptyRaster(1, 1, 1, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '8BUI', 99, NULL), ROW(2, '8BUI', 3, NULL)]::addbandarg[]))
), comp AS (
	SELECT ST_Composite(rast, 'min_band' ORDER BY z) AS rast FROM layers
)
SELECT 'min_band_late_16bsi_min_no_nodata',
	ST_Value(rast, 1, 2, 1),
	ST_Value(rast, 2, 2, 1)
FROM comp;

WITH layers(z, rast) AS (
	VALUES
		(1, ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '64BF', 50, NULL), ROW(2, '64BF', 'NaN'::float8, NULL)]::addbandarg[])),
		(2, ST_AddBand(ST_MakeEmptyRaster(1, 1, 1, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '64BF', 25, NULL), ROW(2, '64BF', 5, NULL)]::addbandarg[])),
		(3, ST_AddBand(ST_MakeEmptyRaster(1, 1, 1, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '64BF', 42, NULL), ROW(2, '64BF', ST_MinPossibleValue('64BF'), NULL)]::addbandarg[])),
		(4, ST_AddBand(ST_MakeEmptyRaster(1, 1, 1, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '64BF', 99, NULL), ROW(2, '64BF', 3, NULL)]::addbandarg[]))
), comp AS (
	SELECT ST_Composite(rast, 'min_band' ORDER BY z) AS rast FROM layers
)
SELECT 'min_band_64bf_nan_then_minval',
	ST_Value(rast, 1, 2, 1),
	ST_Value(rast, 2, 2, 1) = ST_MinPossibleValue('64BF')
FROM comp;

-- 14. Round-4 regressions: add saturation + ST_AsPNG, declared-0 base, 32BSI clamp, 64BF gap
SET postgis.gdal_enabled_drivers = 'PNG';
WITH layers(z, rast) AS (
	VALUES
		(1, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 100, NULL)),
		(2, ST_AddBand(ST_MakeEmptyRaster(3, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 200, NULL))
), comp AS (
	SELECT ST_Composite(rast, 'add', 1.0 ORDER BY z) AS rast FROM layers
)
SELECT 'add_expanded_no_nodata_saturates_png',
	ST_BandPixelType(rast, 1),
	ST_Value(rast, 1, 1, 1),
	ST_Value(rast, 1, 3, 1),
	octet_length(ST_AsPNG(rast)) > 0
FROM comp;
RESET postgis.gdal_enabled_drivers;

WITH layers(z, rast) AS (
	VALUES
		(1, ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '8BUI', 50, 0), ROW(2, '8BUI', 10, 0)]::addbandarg[])),
		(2, ST_AddBand(ST_MakeEmptyRaster(1, 1, 1, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '8BUI', 0, NULL), ROW(2, '8BUI', 1, NULL)]::addbandarg[])),
		(3, ST_AddBand(ST_MakeEmptyRaster(1, 1, 1, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '8BUI', 99, NULL), ROW(2, '8BUI', 3, NULL)]::addbandarg[]))
), comp AS (
	SELECT ST_Composite(rast, 'min_band' ORDER BY z) AS rast FROM layers
)
SELECT 'min_band_declared_zero_base_valid_zero',
	ST_Value(rast, 1, 1, 1),
	ST_Value(rast, 2, 1, 1),
	ST_Value(rast, 1, 2, 1),
	ST_Value(rast, 2, 2, 1)
FROM comp;

WITH layers(z, rast) AS (
	VALUES
		(1, ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '16BSI', 50, NULL), ROW(2, '16BSI', 10, NULL)]::addbandarg[])),
		(2, ST_AddBand(ST_MakeEmptyRaster(1, 1, 1, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '32BSI', -40000, NULL), ROW(2, '16BSI', 0, NULL)]::addbandarg[])),
		(3, ST_AddBand(ST_MakeEmptyRaster(1, 1, 1, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '16BSI', 99, NULL), ROW(2, '16BSI', 3, NULL)]::addbandarg[]))
), comp AS (
	SELECT ST_Composite(rast, 'min_band' ORDER BY z) AS rast FROM layers
)
SELECT 'min_band_32bsi_clamp_16bsi_valid',
	ST_Value(rast, 1, 2, 1),
	ST_Value(rast, 2, 2, 1)
FROM comp;

WITH layers(z, rast) AS (
	VALUES
		(1, ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '64BF', 50, NULL), ROW(2, '64BF', 'NaN'::float8, NULL)]::addbandarg[])),
		(2, ST_AddBand(ST_MakeEmptyRaster(1, 1, 2, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '64BF', 25, NULL), ROW(2, '64BF', 5, NULL)]::addbandarg[])),
		(3, ST_AddBand(ST_MakeEmptyRaster(1, 1, 2, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '64BF', 42, NULL), ROW(2, '64BF', ST_MinPossibleValue('64BF'), NULL)]::addbandarg[])),
		(4, ST_AddBand(ST_MakeEmptyRaster(1, 1, 2, 0, 1, -1, 0, 0, 0), ARRAY[ROW(1, '64BF', 99, NULL), ROW(2, '64BF', 3, NULL)]::addbandarg[]))
), comp AS (
	SELECT ST_Composite(rast, 'min_band' ORDER BY z) AS rast FROM layers
)
SELECT 'min_band_64bf_nan_gap_then_minval',
	ST_Value(rast, 2, 2, 1) IS NULL,
	ST_Value(rast, 1, 3, 1),
	ST_Value(rast, 2, 3, 1) = ST_MinPossibleValue('64BF')
FROM comp;

-- 15. Round-5 regression: 16BF NODATA=65504 with raw +Infinity pixel stays NULL
WITH wkb AS (
	SELECT ST_RastFromWKB(decode(
		'0100000100000000000000f03f000000000000f0bf000000000000000000'
		|| '0000000000f03f000000000000000000000000000000000000000001000100'
		|| '49ff7b007c', 'hex')) AS rast
), comp AS (
	SELECT ST_Composite(rast, 'over') AS rast FROM wkb
)
SELECT '16bf_inf_nodata_65504',
	ST_Value(rast, 1, 1, 1) IS NULL
FROM comp;

DROP FUNCTION _rt_comp_err(text);

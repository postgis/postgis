WITH inp(g,v) AS (
	VALUES
		( ST_Buffer(ST_MakePoint(10,0), 10), 1 ),
		( ST_Buffer(ST_MakePoint(20,0), 10), 2 )
),
agg AS (
	SELECT ST_AsRasterAgg(
		g, -- geometry
		v, -- value to render
		ST_MakeEmptyRaster(0,0,0,0,1.0), -- reference raster, for alignment
		'8BUI', -- pixel type
		99, -- nodata value
		'SUM', -- union operation
		true -- touch
	) r
	FROM inp
)
SELECT
	't1',
	ST_Width(r) w,
	ST_Height(r) h,
	ST_Value(r,'POINT(0 10)', exclude_nodata_value=>false) v0_10,
	ST_Value(r,'POINT(5 0)') v5_0,
	ST_Value(r,'POINT(15 0)') v15_0,
	ST_Value(r,'POINT(25 0)') v25_0
FROM agg;

-- Repro #1: 2, 6, 13 in ASC and DESC order across all 8 modes vs ST_Union
WITH inputs AS (
	SELECT v, ST_MakeEnvelope(0,0,1,1,0) AS g,
	       ST_MakeEmptyRaster(0,0,0,1,1::float8) AS ref
	FROM (VALUES (2::float8), (6), (13)) s(v)
), by_mode AS (
	SELECT op,
	       ST_AsRasterAgg(g, v, ref, '64BF', -999, op, true ORDER BY v) AS a,
	       ST_AsRasterAgg(g, v, ref, '64BF', -999, op, true ORDER BY v DESC) AS ar,
	       ST_Union(ST_AsRaster(g, ref, '64BF', v, -999, true), op ORDER BY v) AS u,
	       ST_Union(ST_AsRaster(g, ref, '64BF', v, -999, true), op ORDER BY v DESC) AS ur
	FROM inputs CROSS JOIN unnest(ARRAY['FIRST','LAST','MIN','MAX','SUM','COUNT','MEAN','RANGE']::text[]) op
	GROUP BY op
)
SELECT 'repro1', op,
       ST_Value(a,1,1) AS burn_asc,
       ST_Value(u,1,1) AS union_asc,
       ST_Value(ar,1,1) AS burn_desc,
       ST_Value(ur,1,1) AS union_desc,
       ST_Value(a,1,1) = ST_Value(u,1,1) AND ST_Value(ar,1,1) = ST_Value(ur,1,1) AS match
FROM by_mode
ORDER BY op;

-- Partial overlaps across 1-4 rows, ASC & DESC, all 8 modes vs ST_Union
WITH rows_src(ord, g, v) AS (
	VALUES
		(1, ST_MakeEnvelope(0,0,2,2,0), 2::float8),
		(2, ST_MakeEnvelope(1,0,3,2,0), 6::float8),
		(3, ST_MakeEnvelope(1,1,3,3,0), 13::float8),
		(4, ST_MakeEnvelope(0,1,2,3,0), 19::float8)
), ref_r AS (
	SELECT ST_MakeEmptyRaster(0,0,0,3,1,-1,0,0,0) AS ref
), sizes(n) AS (
	VALUES (1), (2), (3), (4)
), ops(op) AS (
	SELECT unnest(ARRAY['FIRST','LAST','MIN','MAX','SUM','COUNT','MEAN','RANGE']::text[])
), cmp AS (
	SELECT n, op,
	       ST_DumpValues(ST_AsRasterAgg(g, v, ref, '64BF', -999, op, true ORDER BY ord), 1) AS a_asc,
	       ST_DumpValues(ST_Union(ST_AsRaster(g, ref, '64BF', v, -999, true), op ORDER BY ord), 1) AS u_asc,
	       ST_DumpValues(ST_AsRasterAgg(g, v, ref, '64BF', -999, op, true ORDER BY ord DESC), 1) AS a_desc,
	       ST_DumpValues(ST_Union(ST_AsRaster(g, ref, '64BF', v, -999, true), op ORDER BY ord DESC), 1) AS u_desc
	FROM sizes
	JOIN rows_src ON ord <= n
	CROSS JOIN ref_r
	CROSS JOIN ops
	GROUP BY n, op
)
SELECT 'overlap', count(*) AS total,
       count(*) FILTER (WHERE a_asc IS DISTINCT FROM u_asc) AS asc_mismatch,
       count(*) FILTER (WHERE a_desc IS DISTINCT FROM u_desc) AS desc_mismatch
FROM cmp;

-- Single-row groups: COUNT must be 1 (32BUI) and RANGE must be 0
WITH ref_r AS (
	SELECT ST_MakeEmptyRaster(0,0,0,1,1::float8) AS ref
), ops(op) AS (
	SELECT unnest(ARRAY['FIRST','LAST','MIN','MAX','SUM','COUNT','MEAN','RANGE']::text[])
)
SELECT 'single', op,
       ST_BandPixelType(ST_AsRasterAgg(ST_MakeEnvelope(0,0,1,1,0), 7::float8, ref, '64BF', -999, op, true), 1) AS ptype,
       ST_Value(ST_AsRasterAgg(ST_MakeEnvelope(0,0,1,1,0), 7::float8, ref, '64BF', -999, op, true), 1, 1) AS val
FROM ref_r CROSS JOIN ops
GROUP BY op
ORDER BY op;

-- NULL and empty geometries
WITH ref_r AS (
	SELECT ST_MakeEmptyRaster(0,0,0,1,1::float8) AS ref
), inp(ord, g, v) AS (
	VALUES
		(1, NULL::geometry, 100::float8),
		(2, 'POLYGON EMPTY'::geometry, 200::float8),
		(3, ST_MakeEnvelope(0,0,1,1,0), 2::float8),
		(4, 'POINT EMPTY'::geometry, 300::float8),
		(5, NULL::geometry, 400::float8),
		(6, ST_MakeEnvelope(0,0,1,1,0), 6::float8),
		(7, ST_MakeEnvelope(0,0,1,1,0), 13::float8)
)
SELECT 'null_empty',
       ST_AsRasterAgg(NULL::geometry, 1, ref, '64BF', -999, 'MEAN', true) IS NULL AS all_null,
       ST_AsRasterAgg('POLYGON EMPTY'::geometry, 1, ref, '64BF', -999, 'MEAN', true) IS NULL AS all_empty,
       ST_Value(ST_AsRasterAgg(g, v, ref, '64BF', -999, 'MEAN', true ORDER BY ord), 1, 1) AS mean_val,
       ST_Value(ST_AsRasterAgg(g, v, ref, '64BF', -999, 'COUNT', true ORDER BY ord), 1, 1) AS count_val,
       ST_Value(ST_AsRasterAgg(g, v, ref, '64BF', -999, 'RANGE', true ORDER BY ord), 1, 1) AS range_val
FROM inp CROSS JOIN ref_r;

-- NULL val, NULL nodataval, NULL pixeltype, NULL ref, NULL uniontype
WITH ref_r AS (
	SELECT ST_MakeEmptyRaster(0,0,0,1,1::float8) AS ref
), inp(ord, g, v) AS (
	VALUES
		(1, ST_MakeEnvelope(0,0,1,1,0), NULL::float8),
		(2, ST_MakeEnvelope(0,0,1,1,0), 3::float8)
)
SELECT 'null_args',
       ST_Value(ST_AsRasterAgg(g, v, ref, '64BF', -999, 'MEAN', true ORDER BY ord), 1, 1) AS burn_null_val,
       ST_Value(ST_Union(ST_AsRaster(g, ref, '64BF', v, -999, true), 'MEAN' ORDER BY ord), 1, 1) AS union_null_val,
       ST_Value(ST_AsRasterAgg(g, 5, ref, NULL, -999, 'COUNT', true ORDER BY ord), 1, 1) AS null_pt_count,
       ST_BandNoDataValue(ST_AsRasterAgg(g, 5, ref, '64BF', NULL, 'LAST', true ORDER BY ord), 1) IS NOT NULL AS null_nd_hasnd,
       ST_AsRasterAgg(g, 5, NULL::raster, '64BF', -999, 'MEAN', true ORDER BY ord) IS NULL AS null_ref,
       ST_AsRasterAgg(g, 5, ref, '64BF', -999, NULL, true ORDER BY ord) IS NULL AS null_op
FROM inp CROSS JOIN ref_r;

-- NULL reference raster still validates pixeltype for non-empty geometry
DO $$
BEGIN
	PERFORM ST_AsRasterAgg('POINT(0 0)'::geometry, 1, NULL::raster, 'bogus', -999, 'MEAN', true);
	RAISE EXCEPTION 'expected error for invalid pixeltype with NULL ref';
EXCEPTION WHEN OTHERS THEN
	RAISE NOTICE 'null_ref_bad_pt: %', SQLERRM;
END;
$$;

-- Empty and whitespace-padded uniontype and pixeltype (no crash or UAF)
WITH ref_r AS (
	SELECT ST_MakeEmptyRaster(0,0,0,1,1::float8) AS ref
)
SELECT 'empty_str',
       ST_Value(ST_AsRasterAgg(ST_MakeEnvelope(0,0,1,1,0), 9, ref, '64BF', -999, '', true), 1, 1) AS empty_op,
       ST_Value(ST_AsRasterAgg(ST_MakeEnvelope(0,0,1,1,0), 9, ref, '', -999, 'MEAN', true), 1, 1) AS empty_pt,
       ST_Value(ST_AsRasterAgg(ST_MakeEnvelope(0,0,1,1,0), 9, ref, '   ', -999, 'MEAN', true), 1, 1) AS ws_pt,
       ST_Value(ST_AsRasterAgg(ST_MakeEnvelope(0,0,1,1,0), 9, ref, '  64BF  ', -999, 'MEAN', true), 1, 1) AS pad_pt
FROM ref_r;

-- Leading NULL uniontype followed by MEAN
WITH ref_r AS (
	SELECT ST_MakeEmptyRaster(0,0,0,1,1::float8) AS ref
), inp(ord, v, op) AS (
	VALUES (1, 2::float8, NULL::text), (2, 6::float8, 'MEAN'), (3, 14::float8, 'MEAN')
)
SELECT 'leading_null_op',
       ST_Value(ST_AsRasterAgg(ST_MakeEnvelope(0,0,1,1,0), v, ref, '64BF', -999, op, true ORDER BY ord), 1, 1) AS burn,
       ST_Value(ST_Union(ST_AsRaster(ST_MakeEnvelope(0,0,1,1,0), ref, '64BF', v, -999, true), op ORDER BY ord), 1, 1) AS un
FROM inp CROSS JOIN ref_r;

-- Different SRID between geometry and reference raster
WITH ref_r AS (
	SELECT ST_MakeEmptyRaster(0,0,0,1000,1000,-1000,0,0,3857) AS ref
), inp(ord, v) AS (
	VALUES (1, 2::float8), (2, 6::float8), (3, 13::float8)
)
SELECT 'srid_diff',
       ST_SRID(ST_AsRasterAgg(ST_MakeEnvelope(0,0,0.01,0.01,4326), v, ref, '64BF', -999, 'MEAN', true ORDER BY ord)) AS srid,
       ST_Value(ST_AsRasterAgg(ST_MakeEnvelope(0,0,0.01,0.01,4326), v, ref, '64BF', -999, 'MEAN', true ORDER BY ord), 1, 1) AS burn,
       ST_Value(ST_Union(ST_AsRaster(ST_MakeEnvelope(0,0,0.01,0.01,4326), ref, '64BF', v, -999, true), 'MEAN' ORDER BY ord), 1, 1) AS un
FROM inp CROSS JOIN ref_r;

-- Changing uniontype within a group errors consistently in serial and parallel plans
DO $$
BEGIN
	PERFORM ST_AsRasterAgg(ST_MakeEnvelope(0,0,1,1,0), v, ST_MakeEmptyRaster(0,0,0,1,1::float8), '64BF', -999, op, true ORDER BY ord)
	FROM (VALUES (1, 2::float8, 'MEAN'), (2, 6::float8, 'MAX')) AS inp(ord, v, op);
	RAISE EXCEPTION 'expected error for changing uniontype';
EXCEPTION WHEN OTHERS THEN
	RAISE NOTICE 'changing_op: %', SQLERRM;
END;
$$;

-- Leading NULL geometry with MEAN followed by values with MAX also errors
DO $$
BEGIN
	PERFORM ST_AsRasterAgg(g, v, ST_MakeEmptyRaster(0,0,0,1,1::float8), '64BF', -999, op, true ORDER BY ord)
	FROM (VALUES
		(1, NULL::geometry, 1::float8, 'MEAN'),
		(2, ST_MakeEnvelope(0,0,1,1,0), 2::float8, 'MAX'),
		(3, ST_MakeEnvelope(0,0,1,1,0), 6::float8, 'MAX')
	) AS inp(ord, g, v, op);
	RAISE EXCEPTION 'expected error for leading NULL geom with changing uniontype';
EXCEPTION WHEN OTHERS THEN
	RAISE NOTICE 'leading_null_geom_changing_op: %', SQLERRM;
END;
$$;

-- Leading NULL geometry with MEAN followed by values with NULL op uses MEAN
WITH ref_r AS (
	SELECT ST_MakeEmptyRaster(0,0,0,1,1::float8) AS ref
), inp(ord, g, v, op) AS (
	VALUES
		(1, NULL::geometry, 1::float8, 'MEAN'),
		(2, ST_MakeEnvelope(0,0,1,1,0), 2::float8, NULL::text),
		(3, ST_MakeEnvelope(0,0,1,1,0), 6::float8, NULL::text)
)
SELECT 'leading_null_geom_op',
       ST_Value(ST_AsRasterAgg(g, v, ref, '64BF', -999, op, true ORDER BY ord), 1, 1) AS burn,
       ST_Value(ST_Union(ST_AsRaster(g, ref, '64BF', v, -999, true), op ORDER BY ord), 1, 1) AS un
FROM inp CROSS JOIN ref_r;

-- Window function reuse (finalfn must not destroy working state)
WITH ref_r AS (
	SELECT ST_MakeEmptyRaster(0,0,0,1,1::float8) AS ref
), inp(ord, v) AS (
	VALUES (1, 2::float8), (2, 6::float8), (3, 13::float8)
)
SELECT 'window', ord,
       ST_Value(ST_AsRasterAgg(ST_MakeEnvelope(0,0,1,1,0), v, ref, '64BF', -999, 'MEAN', true) OVER (ORDER BY ord), 1, 1) AS mean_val,
       ST_Value(ST_AsRasterAgg(ST_MakeEnvelope(0,0,1,1,0), v, ref, '64BF', -999, 'COUNT', true) OVER (ORDER BY ord), 1, 1) AS count_val,
       ST_Value(ST_AsRasterAgg(ST_MakeEnvelope(0,0,1,1,0), v, ref, '64BF', -999, 'RANGE', true) OVER (ORDER BY ord), 1, 1) AS range_val
FROM inp CROSS JOIN ref_r
ORDER BY ord;

-- Verify ST_AsRasterAgg shares ST_Union state/finalfn without partial combine hooks
SELECT 'agg_meta',
       a.aggtranstype::regtype::text AS stype,
       p.proparallel AS parallel_safety,
       (SELECT proname FROM pg_proc WHERE oid = a.aggfinalfn) AS finalfn,
       a.aggcombinefn = 0 AS no_combine,
       a.aggserialfn = 0 AS no_serial,
       a.aggdeserialfn = 0 AS no_deserial
FROM pg_proc p
JOIN pg_aggregate a ON a.aggfnoid = p.oid
WHERE p.oid = 'st_asrasteragg(geometry, double precision, raster, text, double precision, text, boolean)'::regprocedure;

-- Nearby NoData markers (approx. FLT_EQ) must not collapse RANGE
WITH ref_r AS (
	SELECT ST_MakeEmptyRaster(0,0,0,1,1::float8) AS ref
), eps AS (
	SELECT power(2.0::float8, -23) AS e
), inp(ord, v, nd) AS (
	SELECT 1, 1 + 2 * e, 1::float8 FROM eps
	UNION ALL
	SELECT 2, 1 - e, 1 + e FROM eps
)
SELECT 'near_nodata_range',
       ST_Value(ST_AsRasterAgg(ST_MakeEnvelope(0,0,1,1,0), v, ref, '64BF', nd, 'RANGE', true ORDER BY ord), 1, 1) = 3 * power(2.0::float8, -23) AS asc_ok,
       ST_Value(ST_AsRasterAgg(ST_MakeEnvelope(0,0,1,1,0), v, ref, '64BF', nd, 'RANGE', true ORDER BY ord DESC), 1, 1) = 3 * power(2.0::float8, -23) AS desc_ok
FROM inp CROSS JOIN ref_r;

-- Partitioned input with NULL op on second partition still yields 4
BEGIN;
SET LOCAL max_parallel_workers_per_gather = 0;
SET LOCAL enable_partitionwise_aggregate = on;
CREATE TEMP TABLE asrast_part(k int, g geometry, v float8, op text) PARTITION BY LIST(k);
CREATE TEMP TABLE asrast_part_a PARTITION OF asrast_part FOR VALUES IN (1);
CREATE TEMP TABLE asrast_part_b PARTITION OF asrast_part FOR VALUES IN (2);
INSERT INTO asrast_part VALUES
	(1, NULL::geometry, 1, 'MEAN'),
	(2, ST_MakeEnvelope(0,0,1,1,0), 2, NULL),
	(2, ST_MakeEnvelope(0,0,1,1,0), 6, NULL);
SELECT 'part_null_op',
       ST_Value(ST_AsRasterAgg(g, v, ST_MakeEmptyRaster(0,0,0,1,1::float8), '64BF', -999, op, true ORDER BY k, v), 1, 1) AS mean_val
FROM asrast_part;
ROLLBACK;

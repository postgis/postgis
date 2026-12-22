SET client_min_messages TO warning;

-- 1. Scalar double precision overload with integer literal (no ambiguous overload) + NULL scalar -> NODATA
WITH r AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 5, 0) AS rast
)
SELECT 'scalar_value_literal',
	ST_DumpValues(ST_Draw(rast, ST_MakeEnvelope(1, -2, 2, -1, 0), 255), 1, false),
	ST_DumpValues(ST_Draw(rast, ST_MakeEnvelope(1, -2, 2, -1, 0), 99.5), 1, false),
	ST_DumpValues(ST_Draw(rast, ST_MakeEnvelope(1, -2, 2, -1, 0), NULL::double precision), 1)
FROM r;

-- 2. Array overload with int[] literal (auto-cast to float8[]) + partial multi-band RGBA burn
WITH rgba AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(4, 4, 0, 0, 1, -1, 0, 0, 0),
		ARRAY[
			ROW(1, '8BUI', 10, 0),
			ROW(2, '8BUI', 20, 0),
			ROW(3, '8BUI', 30, 0),
			ROW(4, '8BUI', 255, 0)
		]::addbandarg[]
	) AS rast
), burned AS (
	SELECT ST_Draw(
		rast,
		ST_MakeEnvelope(1, -3, 3, -1, 0),
		ARRAY[20, 225, 240, 255]
	) AS rast
	FROM rgba
), partial AS (
	SELECT ST_Draw(
		rast,
		ST_MakeEnvelope(1, -3, 3, -1, 0),
		ARRAY[200, 120, 40]::double precision[]
	) AS rast
	FROM rgba
)
SELECT 'array_rgba_and_partial',
	ST_DumpValues(burned.rast, 1, false),
	ST_DumpValues(burned.rast, 4, false),
	ST_DumpValues(partial.rast, 1, false),
	ST_DumpValues(partial.rast, 4, false)
FROM burned, partial;

-- 3. NULL elements in band_values (band with NODATA -> NODATA; band without NODATA -> skipped)
WITH r AS (
	SELECT ST_AddBand(
		ST_AddBand(
			ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0),
			1, '8BUI', 5, 0
		),
		2, '8BUI', 7, NULL
	) AS rast
), burned AS (
	SELECT ST_Draw(
		rast,
		ST_MakeEnvelope(1, -2, 2, -1, 0),
		ARRAY[NULL, NULL]::double precision[]
	) AS rast
	FROM r
)
SELECT 'array_null_elements',
	ST_DumpValues(rast, 1),
	ST_DumpValues(rast, 2, false)
FROM burned;

-- 4. keep_nodata (4-arg and 5-arg, scalar and array)
WITH r AS (
	SELECT ST_SetValue(
		ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 5, 0),
		1, 2, 2, 0
	) AS rast
)
SELECT 'keep_nodata',
	ST_DumpValues(ST_Draw(rast, ST_MakeEnvelope(0, -3, 3, 0, 0), 99, true), 1),
	ST_DumpValues(ST_Draw(rast, ST_MakeEnvelope(0, -3, 3, 0, 0), 99, false), 1),
	ST_DumpValues(ST_Draw(rast, ST_MakeEnvelope(0, -3, 3, 0, 0), ARRAY[77]::double precision[], true, false), 1)
FROM r;

-- 5. touched=false vs touched=true (5-arg scalar and array)
WITH r AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0) AS rast
)
SELECT 'touched',
	ST_DumpValues(ST_Draw(rast, ST_MakeEnvelope(0.05, -0.25, 0.25, -0.05, 0), 42, false, false), 1, false),
	ST_DumpValues(ST_Draw(rast, ST_MakeEnvelope(0.05, -0.25, 0.25, -0.05, 0), 42, false, true), 1, false),
	ST_DumpValues(ST_Draw(rast, ST_MakeEnvelope(0.05, -0.25, 0.25, -0.05, 0), ARRAY[55]::double precision[], false, true), 1, false)
FROM r;

-- 6. Rotated/skewed grid + out-of-extent clipping
WITH r AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(4, 4, 10, 20, 0.8, -0.8, 0.6, 0.6, 0),
		1, '8BUI', 1, 0
	) AS rast
), pt AS (
	SELECT ST_Draw(
		rast,
		ST_Centroid(ST_PixelAsPolygon(rast, 3, 2)),
		88
	) AS rast
	FROM r
), clipped AS (
	SELECT ST_Draw(
		rast,
		ST_MakeEnvelope(-100, -100, 100, 100, 0),
		77
	) AS rast
	FROM r
)
SELECT 'skewed_and_clipped',
	ST_DumpValues(pt.rast, 1, false),
	ST_DumpValues(clipped.rast, 1, false)
FROM pt, clipped;

-- 7. Edge cases: 3D/4D geom, NULL/empty geom, NULL/empty array, disjoint geom, named args
WITH r AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 4326), 1, '8BUI', 5, 0) AS rast
)
SELECT 'edge_cases',
	ST_DumpValues(ST_Draw(rast, NULL::geometry, 9), 1, false),
	ST_DumpValues(ST_Draw(rast, ST_GeomFromText('POLYGON EMPTY', 4326), ARRAY[9]::double precision[]), 1, false),
	ST_DumpValues(ST_Draw(rast, ST_SetSRID(ST_MakePoint(0.5, -0.5), 4326), NULL::double precision[]), 1, false),
	ST_DumpValues(ST_Draw(rast, ST_SetSRID(ST_MakePoint(0.5, -0.5), 4326), ARRAY[]::double precision[]), 1, false),
	ST_DumpValues(ST_Draw(rast, ST_SetSRID(ST_MakePoint(50, 50), 4326), 9), 1, false),
	ST_DumpValues(ST_Draw(rast, ST_GeomFromText('POINT ZM (0.5 -0.5 10 20)', 4326), 44), 1, false),
	ST_DumpValues(ST_Draw(rast, ST_SetSRID(ST_MakePoint(1.5, -1.5), 4326), 33, false, false), 1, false),
	ST_DumpValues(ST_Draw(rast, ST_SetSRID(ST_MakePoint(1.5, -0.5), 4326), ARRAY[22]), 1, false)
FROM r;

-- 8. ORDER BY painter's algorithm (both asc and desc)
WITH canvas AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(4, 4, 0, 0, 1, -1, 0, 0, 0),
		ARRAY[
			ROW(1, '8BUI', 1, 0),
			ROW(2, '8BUI', 2, 0),
			ROW(3, '8BUI', 3, 0)
		]::addbandarg[]
	) AS rast
), layers(z, geom, vals) AS (
	VALUES
		(1, ST_MakeEnvelope(0, -4, 4, 0, 0), ARRAY[10, 20, 30]::double precision[]),
		(2, ST_MakeEnvelope(1, -3, 3, -1, 0), ARRAY[100, 110, 120]::double precision[])
)
SELECT 'order_by',
	ST_DumpValues(ST_Draw(c.rast, l.geom, l.vals ORDER BY l.z ASC), 1, false),
	ST_DumpValues(ST_Draw(c.rast, l.geom, l.vals ORDER BY l.z DESC), 1, false),
	ST_DumpValues(ST_Draw(c.rast, l.geom, l.vals ORDER BY l.z ASC), 3, false)
FROM canvas c, layers l;

-- 9. GROUP BY + leading NULL rast & skipped rows
WITH canvas AS (
	SELECT ST_SetValue(
		ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0),
		1, 1, 1, 0
	) AS rast
), rows_in(grp, z, has_rast, geom, vals) AS (
	VALUES
		(1, 0, false, ST_MakeEnvelope(0, -3, 3, 0, 0), ARRAY[99]::double precision[]),
		(1, 1, true, NULL::geometry, ARRAY[88]::double precision[]),
		(1, 2, true, ST_GeomFromText('POLYGON EMPTY', 0), ARRAY[88]::double precision[]),
		(1, 3, true, ST_MakeEnvelope(0, -3, 3, 0, 0), ARRAY[]::double precision[]),
		(1, 4, true, ST_MakeEnvelope(0.05, -0.25, 0.25, -0.05, 0), ARRAY[55]::double precision[]),
		(1, 5, true, ST_MakeEnvelope(1, -3, 3, -1, 0), ARRAY[77]::double precision[]),
		(2, 1, true, ST_MakeEnvelope(0, -2, 2, 0, 0), ARRAY[33]::double precision[])
)
SELECT 'group_by',
	grp,
	ST_DumpValues(
		ST_Draw(
			CASE WHEN has_rast THEN c.rast END,
			r.geom,
			r.vals,
			true,
			true
			ORDER BY r.z
		),
		1, false
	)
FROM canvas c, rows_in r
GROUP BY grp
ORDER BY grp;

-- 10. Window OVER (ORDER BY ...) + 0-row / all-NULL rast
WITH canvas AS (
	SELECT ST_SetValue(
		ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0),
		1, 1, 1, 0
	) AS rast
), steps(z, geom, val) AS (
	VALUES
		(1, ST_MakeEnvelope(0, -3, 3, 0, 0), 10),
		(2, ST_MakeEnvelope(1, -3, 3, -1, 0), 20)
)
SELECT 'window_over',
	s.z,
	ST_DumpValues(
		ST_Draw(c.rast, s.geom, s.val, true)
			OVER (ORDER BY s.z ROWS BETWEEN UNBOUNDED PRECEDING AND CURRENT ROW),
		1, false
	)
FROM canvas c, steps s
ORDER BY s.z;

WITH canvas AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0) AS rast
)
SELECT 'empty_and_null_rast',
	ST_Draw(rast, ST_MakePoint(0.5, -0.5), 5) FILTER (WHERE false) IS NULL,
	ST_Draw(NULL::raster, ST_MakePoint(0.5, -0.5), ARRAY[5]::double precision[]) IS NULL,
	ST_Draw(NULL::raster, ST_MakePoint(0.5, -0.5), 5) IS NULL
FROM canvas;

-- 11. Error checks (SRID mismatch, too many bands, 0-band scalar, 2D array)
CREATE FUNCTION _rt_draw_err(sql_cmd text) RETURNS text AS $$
BEGIN
	EXECUTE sql_cmd;
	RETURN 'no error';
EXCEPTION WHEN OTHERS THEN
	RETURN SQLERRM;
END;
$$ LANGUAGE plpgsql;

SELECT 'err_srid',
	_rt_draw_err($$
		SELECT ST_Draw(
			ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 4326), 1, '8BUI', 1, 0),
			ST_SetSRID(ST_MakePoint(0.5, -0.5), 3857),
			5
		)
	$$);

SELECT 'err_too_many_bands',
	_rt_draw_err($$
		SELECT ST_Draw(
			ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0),
			ST_MakePoint(0.5, -0.5),
			ARRAY[5, 6]
		)
	$$);

SELECT 'err_zero_bands_scalar',
	_rt_draw_err($$
		SELECT ST_Draw(
			ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0),
			ST_MakePoint(0.5, -0.5),
			5
		)
	$$);

SELECT 'err_2d_array',
	_rt_draw_err($$
		SELECT ST_Draw(
			ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0),
			ST_MakePoint(0.5, -0.5),
			ARRAY[[5, 6]]::double precision[]
		)
	$$);

-- 12. Translucent blending (opacity in [0, 1]) + zero opacity + keep_nodata
WITH r AS (
	SELECT ST_SetValue(
		ST_AddBand(
			ST_AddBand(
				ST_MakeEmptyRaster(3, 2, 0, 0, 1, -1, 0, 0, 0),
				1, '8BUI', 20, 0
			),
			2, '8BUI', 100, 0
		),
		1, 1, 1, 0
	) AS rast
)
SELECT 'opacity_blend',
	ST_DumpValues(ST_Draw(rast, ST_MakeEnvelope(0, -2, 3, 0, 0), ARRAY[220, 200]::double precision[], false, false, 0.25), 1),
	ST_DumpValues(ST_Draw(rast, ST_MakeEnvelope(0, -2, 3, 0, 0), ARRAY[220, 200]::double precision[], false, false, 0.25), 2, false),
	ST_DumpValues(ST_Draw(rast, ST_MakeEnvelope(0, -2, 3, 0, 0), 220, true, false, 0.5), 1),
	ST_DumpValues(ST_Draw(rast, ST_MakeEnvelope(0, -2, 3, 0, 0), 220, false, false, 0.0), 1)
FROM r;

-- 13. 4x4 antialiased edges (half-pixel & quarter-pixel coverage, NULL erase threshold, disjoint)
WITH r AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(4, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 20, 0) AS rast
)
SELECT 'antialias_edges',
	ST_DumpValues(ST_Draw(rast, ST_MakeEnvelope(0, -2, 2.5, 0, 0), 220, false, false, 0.5, true), 1, false),
	ST_DumpValues(ST_Draw(rast, ST_MakeEnvelope(0, -0.5, 1.5, 0, 0), 180, false, false, 1.0, true), 1, false),
	ST_DumpValues(ST_Draw(rast, ST_MakeEnvelope(0, -2, 2.5, 0, 0), NULL::double precision, false, false, 1.0, true), 1),
	ST_DumpValues(ST_Draw(rast, ST_MakeEnvelope(0, -2, 2.5, 0, 0), NULL::double precision, false, false, 0.8, true), 1),
	ST_DumpValues(ST_Draw(rast, ST_MakePoint(100, 100), 200, false, false, 0.5, true), 1, false)
FROM r;

-- 14. Antialiased ST_Letters(..., monospace => true) HUD overlay produces smooth anti-aliased grays and uniform width
WITH canvas AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(120, 32, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 20, 0) AS rast
),
hud_11 AS (
	SELECT ST_Draw(
		c.rast,
		ST_Translate(ST_Scale(ST_Letters('11:11', monospace => true), 0.22, 0.22), 4, -26),
		220, false, false, 0.85, true
	) AS rast
	FROM canvas c
),
hud_88 AS (
	SELECT ST_Draw(
		c.rast,
		ST_Translate(ST_Scale(ST_Letters('88:88', monospace => true), 0.22, 0.22), 4, -26),
		220, false, false, 0.85, true
	) AS rast
	FROM canvas c
),
hud_hard AS (
	SELECT ST_Draw(
		c.rast,
		ST_Translate(ST_Scale(ST_Letters('11:11', monospace => true), 0.22, 0.22), 4, -26),
		220, false, false, 0.85, false
	) AS rast
	FROM canvas c
),
aa_vals AS (
	SELECT ST_DumpValues(rast, 1, false) AS arr FROM hud_11
),
hard_vals AS (
	SELECT ST_DumpValues(rast, 1, false) AS arr FROM hud_hard
)
SELECT 'hud_letters_aa',
	(SELECT count(DISTINCT v) FROM unnest(aa_vals.arr) AS v WHERE v > 20 AND v < 190) > 2 AS has_smooth_aa_levels,
	(SELECT count(DISTINCT v) FROM unnest(hard_vals.arr) AS v WHERE v > 20 AND v < 190) = 0 AS hard_edges_have_no_aa,
	(SELECT max(v) FROM unnest(aa_vals.arr) AS v) = 190 AS blended_peak_value,
	(SELECT count(*) FROM unnest((SELECT ST_DumpValues(rast, 1, false) FROM hud_88)) AS v WHERE v > 20) >
	(SELECT count(*) FROM unnest(aa_vals.arr) AS v WHERE v > 20) AS digits_rendered
FROM aa_vals, hard_vals;

-- 15. Invalid opacity error checks
SELECT 'err_opacity_neg',
	_rt_draw_err($$
		SELECT ST_Draw(
			ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0),
			ST_MakePoint(0.5, -0.5),
			5, false, false, -0.1
		)
	$$);

SELECT 'err_opacity_gt1',
	_rt_draw_err($$
		SELECT ST_Draw(
			ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0),
			ST_MakePoint(0.5, -0.5),
			ARRAY[5]::double precision[], false, false, 1.5, true
		)
	$$);

SELECT 'err_opacity_nan',
	_rt_draw_err($$
		SELECT ST_Draw(
			ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0),
			ST_MakePoint(0.5, -0.5),
			5, false, false, 'NaN'::double precision, false
		)
	$$);

-- 16. Materialized short-varlena and 3D geometries across detoast
WITH canvas AS MATERIALIZED (
	SELECT ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0) AS rast
), shapes AS MATERIALIZED (
	SELECT 1 AS z, ST_MakeEnvelope(0, -3, 1, 0, 0) AS geom, 10.0 AS val
	UNION ALL
	SELECT 2 AS z, ST_Force3DZ(ST_MakeEnvelope(2, -3, 3, 0, 0), 5.0) AS geom, 20.0 AS val
)
SELECT 'materialized_short_varlena',
	ST_DumpValues(ST_Draw(c.rast, s.geom, s.val ORDER BY s.z), 1, false)
FROM canvas c, shapes s;

DROP FUNCTION _rt_draw_err(text);

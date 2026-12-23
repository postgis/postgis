SET client_min_messages TO warning;

/*
1 1 1 1 1 1 1 1 1
1 2 2 2 1 2 2 2 1
1 2 3 2 2 2 3 2 1
1 2 2 2 1 2 2 2 1
1 1 2 1 3 1 2 1 1
1 2 2 2 1 2 2 2 1
1 2 3 2 2 2 3 2 1
1 2 2 2 1 2 2 2 1
1 1 1 1 1 1 1 1 1
*/

DROP TABLE IF EXISTS raster_elevation;
CREATE TABLE raster_elevation (rid integer, rast raster);
DROP TABLE IF EXISTS raster_elevation_out;
CREATE TABLE raster_elevation_out (rid integer, functype text, rast raster);

INSERT INTO raster_elevation
	SELECT
		0 AS rid,
		ST_SetValues(
			ST_AddBand(ST_MakeEmptyRaster(9, 9, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 0, -9999),
			1, 1, 1, ARRAY[
				[1, 1, 1, 1, 1, 1, 1, 1, 1],
				[1, 2, 2, 2, 1, 2, 2, 2, 1],
				[1, 2, 3, 2, 2, 2, 3, 2, 1],
				[1, 2, 2, 2, 1, 2, 2, 2, 1],
				[1, 1, 2, 1, 3, 1, 2, 1, 1],
				[1, 2, 2, 2, 1, 2, 2, 2, 1],
				[1, 2, 3, 2, 2, 2, 3, 2, 1],
				[1, 2, 2, 2, 1, 2, 2, 2, 1],
				[1, 1, 1, 1, 1, 1, 1, 1, 1]
			]::double precision[]
		) AS rast
;

INSERT INTO raster_elevation
	SELECT
		1 AS rid,
		ST_SetValues(
			ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 0, -9999),
			1, 1, 1, ARRAY[
				[1, 1, 1],
				[1, 2, 2],
				[1, 2, 3]
			]::double precision[]
		) AS rast
	UNION ALL
	SELECT
		2 AS rid,
		ST_SetValues(
			ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, -3, 1, -1, 0, 0, 0), 1, '32BF', 0, -9999),
			1, 1, 1, ARRAY[
				[1, 2, 2],
				[1, 1, 2],
				[1, 2, 2]
			]::double precision[]
		) AS rast
	UNION ALL
	SELECT
		3 AS rid,
		ST_SetValues(
			ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, -6, 1, -1, 0, 0, 0), 1, '32BF', 0, -9999),
			1, 1, 1, ARRAY[
				[1, 2, 3],
				[1, 2, 2],
				[1, 1, 1]
			]::double precision[]
		) AS rast
	UNION ALL
	SELECT
		4 AS rid,
		ST_SetValues(
			ST_AddBand(ST_MakeEmptyRaster(3, 3, 3, 0, 1, -1, 0, 0, 0), 1, '32BF', 0, -9999),
			1, 1, 1, ARRAY[
				[1, 1, 1],
				[2, 1, 2],
				[2, 2, 2]
			]::double precision[]
		) AS rast
	UNION ALL
	SELECT
		5 AS rid,
		ST_SetValues(
			ST_AddBand(ST_MakeEmptyRaster(3, 3, 3, -3, 1, -1, 0, 0, 0), 1, '32BF', 0, -9999),
			1, 1, 1, ARRAY[
				[2, 1, 2],
				[1, 3, 1],
				[2, 1, 2]
			]::double precision[]
		) AS rast
	UNION ALL
	SELECT
		6 AS rid,
		ST_SetValues(
			ST_AddBand(ST_MakeEmptyRaster(3, 3, 3, -6, 1, -1, 0, 0, 0), 1, '32BF', 0, -9999),
			1, 1, 1, ARRAY[
				[2, 2, 2],
				[2, 1, 2],
				[1, 1, 1]
			]::double precision[]
		) AS rast
	UNION ALL
	SELECT
		7 AS rid,
		ST_SetValues(
			ST_AddBand(ST_MakeEmptyRaster(3, 3, 6, 0, 1, -1, 0, 0, 0), 1, '32BF', 0, -9999),
			1, 1, 1, ARRAY[
				[1, 1, 1],
				[2, 2, 1],
				[3, 2, 1]
			]::double precision[]
		) AS rast
	UNION ALL
	SELECT
		8 AS rid,
		ST_SetValues(
			ST_AddBand(ST_MakeEmptyRaster(3, 3, 6, -3, 1, -1, 0, 0, 0), 1, '32BF', 0, -9999),
			1, 1, 1, ARRAY[
				[2, 2, 1],
				[2, 1, 1],
				[2, 2, 1]
			]::double precision[]
		) AS rast
	UNION ALL
	SELECT
		9 AS rid,
		ST_SetValues(
			ST_AddBand(ST_MakeEmptyRaster(3, 3, 6, -6, 1, -1, 0, 0, 0), 1, '32BF', 0, -9999),
			1, 1, 1, ARRAY[
				[3, 2, 1],
				[2, 2, 1],
				[1, 1, 1]
			]::double precision[]
		) AS rast
;

/* ST_Slope */
INSERT INTO raster_elevation_out
SELECT
	rid,
	'slope',
	ST_Slope(rast)
FROM raster_elevation
WHERE rid = 0
UNION ALL
SELECT
	rid,
	'aspect',
	ST_Aspect(rast)
FROM raster_elevation
WHERE rid = 0
UNION ALL
SELECT
	rid,
	'hillshade',
	ST_Hillshade(rast)
FROM raster_elevation
WHERE rid = 0
;

/* with coverage */
DO $$
BEGIN
-- this ONLY works for PostgreSQL version 9.1 or higher
IF array_to_string(regexp_matches(split_part(version(), ' ', 2), E'([0-9]+)\.([0-9]+)'), '')::int > 90 THEN

	INSERT INTO raster_elevation_out (
		SELECT
			t1.rid,
			'slope',
			ST_Slope(ST_Union(t2.rast), 1, t1.rast) AS rast
		FROM raster_elevation t1
		CROSS JOIN raster_elevation t2
		WHERE t1.rid != 0
			AND t2.rid != 0
			AND ST_Intersects(t1.rast, t2.rast)
		GROUP BY t1.rid, t1.rast
		ORDER BY t1.rid
	) UNION ALL (
		SELECT
			t1.rid,
			'aspect',
			ST_Aspect(ST_Union(t2.rast), 1, t1.rast) AS rast
		FROM raster_elevation t1
		CROSS JOIN raster_elevation t2
		WHERE t1.rid != 0
			AND t2.rid != 0
			AND ST_Intersects(t1.rast, t2.rast)
		GROUP BY t1.rid, t1.rast
		ORDER BY t1.rid
	) UNION ALL (
		SELECT
			t1.rid,
			'hillshade',
			ST_Hillshade(ST_Union(t2.rast), 1, t1.rast) AS rast
		FROM raster_elevation t1
		CROSS JOIN raster_elevation t2
		WHERE t1.rid != 0
			AND t2.rid != 0
			AND ST_Intersects(t1.rast, t2.rast)
		GROUP BY t1.rid, t1.rast
		ORDER BY t1.rid
	);

ELSE

	INSERT INTO raster_elevation_out (
		WITH foo AS (
			SELECT
				t1.rid,
				ST_Union(t2.rast) AS rast
			FROM raster_elevation t1
			JOIN raster_elevation t2
				ON ST_Intersects(t1.rast, t2.rast)
					AND t1.rid != 0
					AND t2.rid != 0
			GROUP BY t1.rid
		)
		SELECT
			t1.rid,
			'slope',
			ST_Slope(t2.rast, 1, t1.rast) AS rast
		FROM raster_elevation t1
		JOIN foo t2
			ON t1.rid = t2.rid
		ORDER BY t1.rid
	) UNION ALL (
		WITH foo AS (
			SELECT
				t1.rid,
				ST_Union(t2.rast) AS rast
			FROM raster_elevation t1
			JOIN raster_elevation t2
				ON ST_Intersects(t1.rast, t2.rast)
					AND t1.rid != 0
					AND t2.rid != 0
			GROUP BY t1.rid
		)
		SELECT
			t1.rid,
			'aspect',
			ST_Aspect(t2.rast, 1, t1.rast) AS rast
		FROM raster_elevation t1
		JOIN foo t2
			ON t1.rid = t2.rid
		ORDER BY t1.rid
	) UNION ALL (
		WITH foo AS (
			SELECT
				t1.rid,
				ST_Union(t2.rast) AS rast
			FROM raster_elevation t1
			JOIN raster_elevation t2
				ON ST_Intersects(t1.rast, t2.rast)
					AND t1.rid != 0
					AND t2.rid != 0
				GROUP BY t1.rid
		)
		SELECT
			t1.rid,
			'hillshade',
			ST_Hillshade(t2.rast, 1, t1.rast) AS rast
		FROM raster_elevation t1
		JOIN foo t2
			ON t1.rid = t2.rid
		ORDER BY t1.rid
	);

END IF;
END $$;

WITH foo AS (
	SELECT
		rid,
		functype,
		ST_PixelAsPoints(rast) AS papt
	FROM raster_elevation_out
)
SELECT
	rid,
	functype,
	(papt).x,
	(papt).y,
	round((papt).val::numeric, 6) AS val
FROM foo
ORDER BY 2, 1, 4, 3;

DROP TABLE IF EXISTS raster_elevation_out;
DROP TABLE IF EXISTS raster_elevation;

-- ST_TPI

DROP TABLE IF EXISTS raster_value_arrays;
CREATE TABLE raster_value_arrays (
	id integer,
	val double precision[][]
);
CREATE OR REPLACE FUNCTION make_value_array(
	rows integer DEFAULT 3,
	columns integer DEFAULT 3,
	start_val double precision DEFAULT 1,
	step double precision DEFAULT 1,
	skip_expr text DEFAULT NULL
)
	RETURNS double precision[][][]
	AS $$
	DECLARE
		x int;
		y int;
		value double precision;
		values double precision[][][];
		result boolean;
		expr text;
	BEGIN
		value := start_val;

		values := array_fill(NULL::double precision, ARRAY[1, columns, rows]);

		FOR y IN 1..columns LOOP
			FOR x IN 1..rows LOOP
				IF skip_expr IS NULL OR length(skip_expr) < 1 THEN
					result := TRUE;
				ELSE
					expr := replace(skip_expr, '[v]'::text, value::text);
					EXECUTE 'SELECT (' || expr || ')::boolean' INTO result;
				END IF;

				IF result IS TRUE THEN
					values[1][y][x] := value;
				END IF;

				value := value + step;
			END LOOP;
		END LOOP;

		RETURN values;
	END;
	$$ LANGUAGE 'plpgsql';

INSERT INTO raster_value_arrays VALUES
	(1, make_value_array()),
	(2, make_value_array(3, 3, 15, -1)),
	(3, make_value_array(3, 3, 1, 2)),

	(4, make_value_array(3, 3, 1, 1, '0')),
	(5, make_value_array(3, 3, 1, 1, '[v] % 2')),
	(6, make_value_array(3, 3, 1, 1, '([v] % 2) = 0')),
	(7, make_value_array(3, 3, 1, 2.1, '([v] NOT IN (7.3, 9.4, 15.7, 17.8))')),
	(8, make_value_array(3, 3, 0, 3.14, '([v] IN (3.14, 12.56, 25.12))')),
	(9, make_value_array(3, 3, 1, 1, '[v] > 8')),
	(10,make_value_array(3,3,3.14,12)),
	(11,make_value_array(3,3,2.11,11));

SELECT
	id,
	val,
	round(_st_tpi4ma(val,NULL,NULL)::numeric, 6) as tpi
FROM raster_value_arrays
ORDER BY id;

SELECT
	id,
	val,
	round(_st_roughness4ma(val,NULL,NULL)::numeric, 6) as roughness
FROM raster_value_arrays
ORDER BY id;

SELECT
	id,
	val,
	round(_st_tri4ma(val,NULL,NULL)::numeric, 6) as tri
FROM raster_value_arrays
ORDER BY id;

DROP TABLE IF EXISTS raster_value_arrays;
DROP FUNCTION IF EXISTS make_value_array(integer,integer,double precision, double precision, text);

-- strict_multi_assignment and terrain wrapper checks across customextent and interpolate_nodata
BEGIN;
SET LOCAL plpgsql.extra_errors = 'strict_multi_assignment';
WITH base AS (
	SELECT ST_SetValue(
		ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 0, 1), '8BUI'::text, 6, 0), 1, 3, 3, 12),
		1, 4, 4, 0
	) AS r
),
cases AS (
	SELECT
		custom,
		interp,
		ST_HillShade(r, 1, CASE WHEN custom THEN ST_MakeEmptyRaster(3, 3, 1, -1, 1) ELSE NULL::raster END, '32BF', interpolate_nodata => interp) AS hs,
		ST_TPI(r, 1, CASE WHEN custom THEN ST_MakeEmptyRaster(3, 3, 1, -1, 1) ELSE NULL::raster END, '32BF', interpolate_nodata => interp) AS tpi,
		ST_TRI(r, 1, CASE WHEN custom THEN ST_MakeEmptyRaster(3, 3, 1, -1, 1) ELSE NULL::raster END, '32BF', interpolate_nodata => interp) AS tri,
		ST_Roughness(r, 1, CASE WHEN custom THEN ST_MakeEmptyRaster(3, 3, 1, -1, 1) ELSE NULL::raster END, '32BF', interpolate_nodata => interp) AS rough,
		ST_Slope(r, 1, CASE WHEN custom THEN ST_MakeEmptyRaster(3, 3, 1, -1, 1) ELSE NULL::raster END, '32BF', interpolate_nodata => interp) AS slope,
		ST_Aspect(r, 1, CASE WHEN custom THEN ST_MakeEmptyRaster(3, 3, 1, -1, 1) ELSE NULL::raster END, '32BF', interpolate_nodata => interp) AS aspect
	FROM base, unnest(ARRAY[false, true]) AS custom, unnest(ARRAY[false, true]) AS interp
)
SELECT
	'terrain',
	custom,
	interp,
	ST_Width(hs),
	ST_Height(hs),
	round((ST_SummaryStats(hs)).mean::numeric, 4),
	round((ST_SummaryStats(tpi)).mean::numeric, 4),
	round((ST_SummaryStats(tri)).mean::numeric, 4),
	round((ST_SummaryStats(rough)).mean::numeric, 4),
	round((ST_SummaryStats(slope)).mean::numeric, 4),
	round((ST_SummaryStats(aspect)).mean::numeric, 4)
FROM cases
ORDER BY custom, interp;
COMMIT;

-- ST_Slope and ST_Aspect units ('RADIANS', 'rad', 'PERCENT', 'DEGREES')
WITH r AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1), '32BF'::text, 0, -9999),
		1, 1, 1,
		ARRAY[
			[1, 2, 4],
			[2, 5, 8],
			[3, 6, 9]
		]::double precision[][]
	) AS rast
), flat AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1), '32BF'::text, 5, -9999) AS rast
)
SELECT
	'units_slope',
	round(ST_Value(ST_Slope(rast, 1, '32BF', 'DEGREES'), 1, 2, 2)::numeric, 4) AS deg,
	round(ST_Value(ST_Slope(rast, 1, '32BF', 'RADIANS'), 1, 2, 2)::numeric, 4) AS rad,
	round(ST_Value(ST_Slope(rast, 1, '32BF', 'rad'), 1, 2, 2)::numeric, 4) AS rad_lower,
	round(radians(ST_Value(ST_Slope(rast, 1, '32BF', 'DEGREES'), 1, 2, 2))::numeric, 4) AS expected_rad,
	round(ST_Value(ST_Slope(rast, 1, '32BF', 'PERCENT'), 1, 2, 2)::numeric, 4) AS pct
FROM r
UNION ALL
SELECT
	'units_aspect',
	round(ST_Value(ST_Aspect(rast, 1, '32BF', 'DEGREES'), 1, 2, 2)::numeric, 4),
	round(ST_Value(ST_Aspect(rast, 1, '32BF', 'RADIANS'), 1, 2, 2)::numeric, 4),
	round(ST_Value(ST_Aspect(rast, 1, '32BF', 'rad'), 1, 2, 2)::numeric, 4),
	round(radians(ST_Value(ST_Aspect(rast, 1, '32BF', 'DEGREES'), 1, 2, 2))::numeric, 4),
	round(ST_Value(ST_Aspect((SELECT rast FROM flat), 1, '32BF', 'RADIANS'), 1, 2, 2)::numeric, 4)
FROM r;

-- ST_HillShade multidirectional
WITH pyr AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 0, -9999),
		1, 1, 1,
		ARRAY[
			[1, 1, 1, 1, 1],
			[1, 2, 2, 2, 1],
			[1, 2, 3, 2, 1],
			[1, 2, 2, 2, 1],
			[1, 1, 1, 1, 1]
		]::double precision[][]
	) AS rast
),
flat AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 10, -9999) AS rast
),
nd0 AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 0, 0),
		1, 1, 1,
		ARRAY[
			[10, 10, 10, 10, 10],
			[10, 20, 20, 20, 10],
			[10, 20, 30, 20, 10],
			[10, 20, 20, 20, 10],
			[10, 10, 10, 10, 10]
		]::double precision[][]
	) AS rast
),
hole AS (
	SELECT ST_SetValue(rast, 1, 3, 3, 0) AS rast FROM nd0
),
ce AS (
	SELECT ST_MakeEmptyRaster(3, 3, 1, -1, 1, -1, 0, 0, 0) AS rast
),
pyr_c AS (
	SELECT ST_PixelAsPoints(ST_HillShade(rast, 1, '32BF', multidirectional => true)) AS p
	FROM pyr
),
pyr_ce AS (
	SELECT ST_PixelAsPoints(ST_HillShade(pyr.rast, 1, ce.rast, '32BF', multidirectional => true)) AS p
	FROM pyr, ce
)
SELECT
	'multidir_flat',
	round(ST_Value(ST_HillShade(rast, multidirectional => false), 2, 2)::numeric, 6),
	round(ST_Value(ST_HillShade(rast, multidirectional => true), 2, 2)::numeric, 6),
	NULL::text
FROM flat
UNION ALL
SELECT
	'multidir_az_ignored',
	round(ST_Value(ST_HillShade(rast, 1, '32BF', NULL, 45, 255, 1, false, true), 2, 2)::numeric, 6),
	round(ST_Value(ST_HillShade(rast, 1, '32BF', 'NaN'::float8, 45, 255, 1, false, true), 2, 2)::numeric, 6),
	round(ST_Value(ST_HillShade(rast, 1, '32BF', -50, 45, 255, 1, false, true), 2, 2)::numeric, 6)::text
FROM pyr
UNION ALL
SELECT
	'multidir_bright0_nd',
	round(ST_Value(ST_HillShade(pyr.rast, 1, '32BF', 315, 45, 0, 1, false, true), 2, 2)::numeric, 6),
	ST_Value(ST_HillShade(nd0.rast, 1, NULL, multidirectional => true), 2, 2)::numeric,
	ST_BandPixelType(ST_HillShade(nd0.rast, 1, NULL, multidirectional => true))
FROM pyr, nd0
UNION ALL
SELECT
	'multidir_nodata_0',
	ST_Value(ST_HillShade(nd0.rast, 1, '8BUI', max_bright => 0, multidirectional => true), 2, 2)::numeric,
	ST_Value(ST_HillShade(hole.rast, 1, '32BF', multidirectional => true), 3, 3)::numeric,
	ST_Value(ST_HillShade(hole.rast, 1, ce.rast, '32BF', multidirectional => true), 2, 2)::text
FROM nd0, hole, ce
UNION ALL
SELECT
	'multidir_grid',
	(pyr_c.p).x::numeric,
	(pyr_c.p).y::numeric,
	round((pyr_c.p).val::numeric, 6)::text || '|' || round((pyr_ce.p).val::numeric, 6)::text
FROM pyr_c
JOIN pyr_ce ON (pyr_c.p).x - 1 = (pyr_ce.p).x AND (pyr_c.p).y - 1 = (pyr_ce.p).y
WHERE (pyr_c.p).x BETWEEN 2 AND 4 AND (pyr_c.p).y BETWEEN 2 AND 4
ORDER BY 1, 2, 3;

-- Custom-extent parity on high-elevation interpolate_nodata + 8BUI, no-NODATA edge, and validation order
WITH hi AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 500, -9999),
		1, 1, 1,
		ARRAY[
			[500, 500, 500, 500, 500],
			[500, 501, 501, 501, 500],
			[500, 501, 502, 501, 500],
			[500, 501, 501, 501, 500],
			[500, 500, 500, 500, 500]
		]::double precision[][]
	) AS rast
),
hi_ce AS (
	SELECT ST_MakeEmptyRaster(5, 5, 0, 0, 1, -1, 0, 0, 0) AS rast
),
no_nd AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(4, 4, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 10, NULL),
		1, 1, 1,
		ARRAY[
			[10, 10, 10, 10],
			[10, 11, 12, 10],
			[10, 12, 14, 10],
			[10, 10, 10, 10]
		]::double precision[][]
	) AS rast
),
all_nd AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(4, 4, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', -9999, -9999) AS rast
)
SELECT
	'multidir_hi_8bui_interp',
	ST_Value(ST_HillShade(ST_SetValue(hi.rast, 1, 1, 1, -9999), 1, NULL::raster, '8BUI', 315, 45, 255, 1.0, true, true), 2, 2)::text,
	ST_Value(ST_HillShade(ST_SetValue(hi.rast, 1, 1, 1, -9999), 1, hi_ce.rast, '8BUI', 315, 45, 255, 1.0, true, true), 2, 2)::text
FROM hi, hi_ce
UNION ALL
SELECT
	'multidir_no_nd_edge',
	ST_SummaryStats(ST_HillShade(no_nd.rast, 1, NULL::raster, '32BF', 315, 45, 255, 1.0, false, true))::text,
	ST_SummaryStats(ST_HillShade(no_nd.rast, 1, ST_MakeEmptyRaster(4, 4, 0, 0, 1, -1, 0, 0, 0), '32BF', 315, 45, 255, 1.0, false, true))::text
FROM no_nd
UNION ALL
SELECT
	'multidir_null_alt_scale0',
	ST_BandIsNoData(ST_HillShade(all_nd.rast, 1, NULL::raster, '32BF', 315, NULL, 255, 0.0, false, true), 1)::text,
	ST_BandIsNoData(ST_HillShade(all_nd.rast, 1, ST_MakeEmptyRaster(4, 4, 0, 0, 1, -1, 0, 0, 0), '32BF', 315, NULL, 255, 0.0, false, true), 1)::text
FROM all_nd
UNION ALL
SELECT
	'multidir_untyped_null_sig',
	round(ST_Value(ST_HillShade(hi.rast, 1, NULL, '32BF', 315, 45, 255, 1.0, false), 2, 2)::numeric, 6)::text,
	round(ST_Value(ST_HillShade(hi.rast, 1, NULL::raster, '32BF', 315, 45, 255, 1.0, false, true), 2, 2)::numeric, 6)::text
FROM hi
ORDER BY 1;

-- scale=0 on all-NODATA band must error deterministically on both C and custom-extent paths
DO $$
DECLARE
	r raster := ST_AddBand(ST_MakeEmptyRaster(4, 4, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', -9999, -9999);
	ce raster := ST_MakeEmptyRaster(4, 4, 0, 0, 1, -1, 0, 0, 0);
	err_c text;
	err_ce text;
BEGIN
	BEGIN
		PERFORM ST_HillShade(r, 1, NULL::raster, '32BF', 315, 45, 255, 0.0, false, true);
	EXCEPTION WHEN division_by_zero THEN
		err_c := SQLSTATE;
	END;
	BEGIN
		PERFORM ST_HillShade(r, 1, ce, '32BF', 315, 45, 255, 0.0, false, true);
	EXCEPTION WHEN division_by_zero THEN
		err_ce := SQLSTATE;
	END;
	IF err_c IS DISTINCT FROM '22012' OR err_ce IS DISTINCT FROM '22012' THEN
		RAISE EXCEPTION 'Expected 22012 on both paths, got c=% ce=%', err_c, err_ce;
	END IF;
END $$;

-- Skewed source with opposite-sign scale custom extent must be rejected as misaligned
DO $$
DECLARE
	r raster := ST_AddBand(ST_MakeEmptyRaster(9, 9, 0, 0, 1, -3, 0, 1, 0), 1, '32BF', 10, -9999);
	ce raster := ST_MakeEmptyRaster(9, 9, 9, 9, -1, -3, 0, 1, 0);
BEGIN
	BEGIN
		PERFORM ST_HillShade(r, 1, ce, '32BF', 315, 45, 255, 1.0, false, true);
		RAISE EXCEPTION 'Expected alignment error for skewed opposite-sign custom extent';
	EXCEPTION WHEN internal_error THEN
		NULL;
	END;
END $$;

-- Cumulative pixel-scale drift across wide custom extent must be rejected as unaligned
DO $$
DECLARE
	r raster := ST_AddBand(ST_MakeEmptyRaster(20003, 1, 0, 0, 0.001, -1, 0, 0, 0), 1, '32BF', 10, -9999);
	ce raster := ST_MakeEmptyRaster(20003, 1, 0, 0, 0.00100005, -1, 0, 0, 0);
BEGIN
	BEGIN
		PERFORM ST_HillShade(r, 1, ce, '32BF', 315, 45, 255, 1.0, false, true);
		RAISE EXCEPTION 'Expected alignment error for cumulative wide-raster scale drift';
	EXCEPTION WHEN internal_error THEN
		NULL;
	END;
END $$;

-- Near-NODATA values treated as NODATA by ST_Value must match in ST_Slope.
WITH src AS (
	SELECT pt, ST_SetBandNoDataValue(
		ST_SetValue(
			ST_SetValue(
				ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), 1, pt, 5, NULL),
				1, 2, 2, 5.9604644775390625e-8),
			1, 3, 2, 9),
		1, 0, false) AS r
	FROM (VALUES ('16BF'::text), ('32BF'), ('64BF')) AS types(pt)
)
SELECT 'slope-near-nd', pt,
	ST_Value(r, 1, 2, 2, true) IS NULL AS src_missing,
	ST_Value(ST_Slope(r, 1, '32BF', 'DEGREES', 1.0, false), 1, 2, 2, true) IS NULL AS slope_missing,
	ST_Value(ST_Slope(r, 1, '32BF', 'DEGREES', 1.0, true), 1, 2, 2, true) IS NULL AS slope_interp_missing
FROM src
ORDER BY pt;

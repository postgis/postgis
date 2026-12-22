SET client_min_messages TO warning;

WITH r AS (
	SELECT
		ST_SetValue(
			ST_SetValue(
				ST_AddBand(ST_MakeEmptyRaster(3, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 1, -9999),
				1, 2, 2, 10
			),
			1, 3, 1, -9999
		) AS r1,
		ST_AddBand(ST_MakeEmptyRaster(3, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 2, -9999) AS r2,
		ST_SetValue(
			ST_AddBand(ST_MakeEmptyRaster(3, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 3, -9999),
			1, 1, 2, -9999
		) AS r3,
		ST_AddBand(ST_MakeEmptyRaster(3, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 4, -9999) AS r4
)
SELECT '4rast-basic',
	ST_BandPixelType(out, 1),
	ST_DumpValues(out, 1)
FROM r,
LATERAL (
	SELECT ST_MapAlgebra(
		ARRAY[ROW(r1, 1), ROW(r2, 1), ROW(r3, 1), ROW(r4, 1)]::rastbandarg[],
		'32BF',
		'[rast1] + 2 * [rast2] + 3 * [rast3] + 4 * [rast4]'
	) AS out
) s;

-- Reuse same raster across multiple bands and use nodataexpr
WITH r AS (
	SELECT
		ST_SetValue(
			ST_AddBand(
				ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 10, -9999),
				2, '32BF', 20, -9999
			),
			1, 2, 1, -9999
		) AS multi,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 5, -9999) AS c
)
SELECT '3band-nodataexpr',
	ST_DumpValues(
		ST_MapAlgebra(
			ARRAY[ROW(multi, 1), ROW(multi, 2), ROW(c, 1)]::rastbandarg[],
			'32BF',
			'[rast1] + [rast2] + [rast3]',
			'FIRST',
			'COALESCE([rast1], 0) + COALESCE([rast2], 0) + COALESCE([rast3], 0)'
		),
		1
	)
FROM r;

-- Constant expression and constant nodataexpr
WITH r AS (
	SELECT
		ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0), 1, 1, 1, 0) AS a,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 2, 0) AS b,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 3, 0) AS c
)
SELECT 'const-expr',
	ST_DumpValues(
		ST_MapAlgebra(
			ARRAY[ROW(a, 1), ROW(b, 1), ROW(c, 1)]::rastbandarg[],
			'8BUI',
			'42',
			'FIRST',
			'99'
		),
		1
	)
FROM r;

-- Coordinate placeholders: [rast.x], [rast.y], [rast1.x], [rast2.y], [rast3.x]
WITH r AS (
	SELECT
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 1, -9999) AS a,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 1, 0, 1, -1, 0, 0, 0), 1, '32BF', 10, -9999) AS b,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 1, -1, 1, -1, 0, 0, 0), 1, '32BF', 100, -9999) AS c
)
SELECT 'coords-intersection',
	ST_Width(out), ST_Height(out),
	ST_DumpValues(out, 1)
FROM r,
LATERAL (
	SELECT ST_MapAlgebra(
		ARRAY[ROW(a, 1), ROW(b, 1), ROW(c, 1)]::rastbandarg[],
		'32BF',
		'[rast.x]*1000 + [rast.y]*100 + [rast1.x]*10 + [rast3.y] + ([rast1]+[rast2]+[rast3])*0',
		'INTERSECTION'
	) AS out
) s;

-- Extent modes: FIRST, SECOND, LAST, UNION, INTERSECTION on offset 3-raster set
WITH r AS (
	SELECT
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 1, -9999) AS a,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 1, 0, 1, -1, 0, 0, 0), 1, '32BF', 2, -9999) AS b,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 1, -1, 1, -1, 0, 0, 0), 1, '16BSI', 3, -9999) AS c
),
modes AS (
	SELECT m FROM unnest(ARRAY['INTERSECTION', 'FIRST', 'SECOND', 'LAST', 'UNION']) AS m
)
SELECT m,
	ST_Width(out), ST_Height(out),
	ST_UpperLeftX(out), ST_UpperLeftY(out),
	ST_BandPixelType(out, 1),
	ST_DumpValues(out, 1)
FROM r, modes,
LATERAL (
	SELECT ST_MapAlgebra(
		ARRAY[ROW(a, 1), ROW(b, 1), ROW(c, 1)]::rastbandarg[],
		NULL,
		'[rast1] + [rast2] + [rast3]',
		m,
		'COALESCE([rast1], 0) + COALESCE([rast2], 0) + COALESCE([rast3], 0)'
	) AS out
) s
ORDER BY m;

-- 10-raster call verifying [rast10] does not collide with [rast1]
WITH g AS (
	SELECT ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0) AS base
),
rasters AS (
	SELECT
		ST_AddBand(base, 1, '32BF', 1) AS r1,
		ST_AddBand(base, 1, '32BF', 2) AS r2,
		ST_AddBand(base, 1, '32BF', 3) AS r3,
		ST_AddBand(base, 1, '32BF', 4) AS r4,
		ST_AddBand(base, 1, '32BF', 5) AS r5,
		ST_AddBand(base, 1, '32BF', 6) AS r6,
		ST_AddBand(base, 1, '32BF', 7) AS r7,
		ST_AddBand(base, 1, '32BF', 8) AS r8,
		ST_AddBand(base, 1, '32BF', 9) AS r9,
		ST_AddBand(base, 1, '32BF', 100) AS r10
	FROM g
)
SELECT '10rast-prefix',
	ST_DumpValues(
		ST_MapAlgebra(
			ARRAY[
				ROW(r1,1), ROW(r2,1), ROW(r3,1), ROW(r4,1), ROW(r5,1),
				ROW(r6,1), ROW(r7,1), ROW(r8,1), ROW(r9,1), ROW(r10,1)
			]::rastbandarg[],
			'32BF',
			'[rast10] + [rast1] + [rast.val] + [rast2] + [rast9]'
		),
		1
	)
FROM rasters;

-- Bandless output UNION gap preserves valid 0 via dynamic NODATA selection
WITH r AS (
	SELECT
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 0) AS a,
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 1, 0, 1, -1, 0, 0, 0), 1, '8BUI', 5) AS b,
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 2, 0, 1, -1, 0, 0, 0), 1, '8BUI', 7) AS c
)
SELECT 'union-dynamic-nodata',
	ST_BandNoDataValue(out, 1) IS NOT NULL,
	ST_DumpValues(out, 1)
FROM r,
LATERAL (
	SELECT ST_MapAlgebra(
		ARRAY[ROW(a, 1), ROW(b, 1), ROW(c, 1)]::rastbandarg[],
		'8BUI',
		'[rast1] + [rast2] + [rast3]',
		'UNION',
		'COALESCE([rast1], [rast2])'
	) AS out
) s;

-- NULL / empty edge cases
SELECT 'all-null',
	ST_MapAlgebra(
		ARRAY[ROW(NULL::raster, 1), ROW(NULL::raster, 1), ROW(NULL::raster, 1)]::rastbandarg[],
		'32BF',
		'[rast1]'
	) IS NULL;

SELECT 'all-empty',
	ST_IsEmpty(
		ST_MapAlgebra(
			ARRAY[
				ROW(ST_MakeEmptyRaster(0, 0, 0, 0, 1), 1),
				ROW(ST_MakeEmptyRaster(0, 0, 0, 0, 1), 1),
				ROW(ST_MakeEmptyRaster(0, 0, 0, 0, 1), 1)
			]::rastbandarg[],
			'32BF',
			'[rast1]'
		)
	);

-- Callback overload with explicit ::regprocedure remains unambiguous
CREATE OR REPLACE FUNCTION pg_temp.cb_multi_test(val float8[][][], pos int[][], VARIADIC args text[])
RETURNS float8 AS $$ SELECT val[1][1][1] + val[2][1][1] + val[3][1][1]; $$ LANGUAGE sql IMMUTABLE;

WITH r AS (
	SELECT
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 1) AS a,
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 2) AS b,
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 3) AS c
)
SELECT 'callback-compat',
	ST_Value(
		ST_MapAlgebra(
			ARRAY[ROW(a, 1), ROW(b, 1), ROW(c, 1)]::rastbandarg[],
			'pg_temp.cb_multi_test(double precision[], integer[], text[])'::regprocedure,
			'32BF'
		),
		1, 1, 1
	)
FROM r;

-- Error cases: out-of-range placeholder, unaligned grids, SRID mismatch, SQL NULL without NODATA
WITH r AS (
	SELECT
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 1) AS a,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 2) AS b,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 3) AS c
)
SELECT ST_MapAlgebra(ARRAY[ROW(a,1), ROW(b,1), ROW(c,1)]::rastbandarg[], '32BF', '[rast4] + 1') FROM r;

WITH r AS (
	SELECT
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 1) AS a,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 2) AS b,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 3) AS c
)
SELECT ST_MapAlgebra(ARRAY[ROW(a,1), ROW(b,1), ROW(c,1)]::rastbandarg[], '32BF', '[rast0] + 1') FROM r;

WITH r AS (
	SELECT
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 1) AS a,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0.5, 0, 1, -1, 0, 0, 0), 1, '32BF', 2) AS b,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 3) AS c
)
SELECT ST_MapAlgebra(ARRAY[ROW(a,1), ROW(b,1), ROW(c,1)]::rastbandarg[], '32BF', '[rast1]+[rast2]+[rast3]') FROM r;

WITH r AS (
	SELECT
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 4326), 1, '32BF', 1) AS a,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 3857), 1, '32BF', 2) AS b,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 4326), 1, '32BF', 3) AS c
)
SELECT ST_MapAlgebra(ARRAY[ROW(a,1), ROW(b,1), ROW(c,1)]::rastbandarg[], '32BF', '[rast1]+[rast2]+[rast3]') FROM r;

WITH r AS (
	SELECT
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1) AS a,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 2) AS b,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 3) AS c
)
SELECT ST_MapAlgebra(ARRAY[ROW(a,1), ROW(b,1), ROW(c,1)]::rastbandarg[], '8BUI', 'NULL::double precision') FROM r;

-- Expression edge cases: NaN semantics, Inf, -0.0, GREATEST/LEAST, nested CASE/COALESCE, Kleene logic, error codes
CREATE OR REPLACE FUNCTION pg_temp.vm_err_code(sql_expr text)
RETURNS text AS $$
DECLARE
	res float8;
BEGIN
	res := ST_Value(
		ST_MapAlgebra(
			ARRAY[ROW(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '64BF', 0.0, -9999), 1)]::rastbandarg[],
			'64BF',
			sql_expr
		),
		1, 1, 1
	);
	RETURN 'OK:' || coalesce(res::text, 'NULL');
EXCEPTION WHEN OTHERS THEN
	RETURN SQLSTATE;
END;
$$ LANGUAGE plpgsql;

SELECT 'vm-errors',
	pg_temp.vm_err_code('[rast1] * 0 + 1.0 / 0.0'),
	pg_temp.vm_err_code('''NaN''::float8 / ([rast1] * 0.0)'),
	pg_temp.vm_err_code('exp(-1000.0 + [rast1])'),
	pg_temp.vm_err_code('ln([rast1])'),
	pg_temp.vm_err_code('sqrt([rast1] - 1.0)');

WITH r AS (
	SELECT
		ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0), 1, '64BF', 'NaN'::float8, -9999), 1, 2, 1, 'Infinity'::float8) AS a,
		ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0), 1, '64BF', -9999, -9999), 1, 1, 1, 2.0) AS b
)
SELECT 'vm-nan-logic',
	(ST_DumpValues(ST_MapAlgebra(ARRAY[ROW(a,1), ROW(b,1)]::rastbandarg[], '64BF',
		'CASE WHEN [rast1] = ''NaN''::float8 AND [rast1] > ''Infinity''::float8 AND ([rast1] IS NULL) = false THEN 1 ELSE 0 END'))).valarray,
	(ST_DumpValues(ST_MapAlgebra(ARRAY[ROW(a,1), ROW(b,1)]::rastbandarg[], '64BF',
		'GREATEST([rast2], 1.0, [rast1])', 'FIRST', 'GREATEST(NULL::float8, 7.0)'))).valarray,
	(ST_DumpValues(ST_MapAlgebra(ARRAY[ROW(a,1), ROW(b,1)]::rastbandarg[], '64BF',
		'LEAST([rast2], 1.0, [rast1])', 'FIRST', 'LEAST(NULL::float8, NULL::float8)'))).valarray
FROM r;

WITH r AS (
	SELECT
		ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0), 1, '64BF', -0.1, -9999) AS a,
		ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0), 1, '64BF', 2.0, -9999), 1, 2, 1, -9999) AS b
)
SELECT 'vm-negzero-case-kleene',
	ST_Value(ST_MapAlgebra(ARRAY[ROW(a,1)]::rastbandarg[], '64BF', 'round([rast1])'), 1, 1, 1)::text,
	ST_Value(ST_MapAlgebra(ARRAY[ROW(a,1)]::rastbandarg[], '64BF', 'trunc([rast1])'), 1, 1, 1)::text,
	ST_Value(ST_MapAlgebra(ARRAY[ROW(a,1)]::rastbandarg[], '64BF', 'GREATEST(-0.0::float8, [rast1] * 0.0)'), 1, 1, 1)::text,
	(ST_DumpValues(ST_MapAlgebra(ARRAY[ROW(a,1), ROW(b,1)]::rastbandarg[], '64BF',
		'CASE [rast1.x] WHEN 1 THEN (CASE [rast2] WHEN 2 THEN 10 ELSE 1.0/([rast1]*0.0) END) ELSE COALESCE([rast2], CASE WHEN ([rast1]>0) AND (1.0/([rast1]*0.0)=1) THEN 0 ELSE 42 END) END',
		'FIRST',
		'CASE WHEN ([rast2] IS NULL AND false) OR ([rast2] IS NULL OR true) THEN COALESCE([rast2], 99) ELSE 1.0/([rast1]*0.0) END'))).valarray,
	ST_Value(ST_MapAlgebra(a, 1, '64BF', 'CASE WHEN [rast] < 0 THEN sin(0.0) ELSE 1.0/([rast]*0.0) END'), 1, 1, 1),
	ST_Value(ST_MapAlgebra(a, b, 'CASE WHEN [rast1] < 0 THEN [rast2] * 3 ELSE 1.0/([rast1]*0.0) END', '64BF', 'FIRST'), 1, 1, 1)
FROM r;

-- Primary !hasnodata raster + smaller partial overlay + non-NULL nodataexpr (HUD pattern)
WITH r AS (
	SELECT
		ST_AddBand(ST_MakeEmptyRaster(4, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 10) AS base_r,
		ST_AddBand(ST_MakeEmptyRaster(2, 1, 1, -1, 1, -1, 0, 0, 0), 1, '8BUI', 50) AS hud_r
), out_r AS (
	SELECT ST_MapAlgebra(
		ARRAY[ROW(base_r, 1), ROW(hud_r, 1)]::rastbandarg[],
		'8BUI',
		'[rast1] + [rast2]',
		'FIRST',
		'[rast1] * 2 + COALESCE([rast2], 5)'
	) AS rast
	FROM r
)
SELECT 'hud-partial-nonodata',
	ST_BandNoDataValue(rast) IS NULL,
	(ST_DumpValues(rast)).valarray
FROM out_r;

-- NULL reference raster with FIRST/SECOND returns NULL (not 0x0 empty raster)
WITH r AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 5) AS a
)
SELECT 'null-ref-extent',
	ST_MapAlgebra(ARRAY[ROW(NULL::raster, 1), ROW(a, 1)]::rastbandarg[], '32BF', '[rast2]', 'FIRST') IS NULL,
	ST_MapAlgebra(ARRAY[ROW(a, 1), ROW(NULL::raster, 1)]::rastbandarg[], '32BF', '[rast1]', 'SECOND') IS NULL,
	ST_MapAlgebra(NULL::raster, a, '[rast2]', '32BF', 'FIRST') IS NULL,
	ST_MapAlgebra(a, NULL::raster, '[rast1]', '32BF', 'SECOND') IS NULL
FROM r;

-- Wide raster (width = 65535) must not overflow uint16 strip counter
WITH r AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(65535, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 2, 0) AS a
), out_r AS (
	SELECT ST_MapAlgebra(ARRAY[ROW(a, 1)]::rastbandarg[], '8BUI', '[rast1] + 3') AS rast
	FROM r
)
SELECT 'wide-65535',
	ST_Width(rast),
	ST_Height(rast),
	ST_Value(rast, 1, 1, 1),
	ST_Value(rast, 1, 65535, 1)
FROM out_r;

-- Bound expression parameters on rastbandarg[] overload
WITH r AS (
	SELECT
		ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 10, -999), 1, 2, 1, -999) AS a,
		ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 20, -999) AS b
)
SELECT 'multi-params-nodataexpr',
	ST_DumpValues(
		ST_MapAlgebra(
			ARRAY[ROW(a, 1), ROW(b, 1)]::rastbandarg[],
			'32BF',
			'[rast1] * [p.w1] + [rast2] * [P.W2]',
			'FIRST',
			'COALESCE([rast1], [p.nd]) + [rast2]',
			w
		),
		1
	)
FROM r
CROSS JOIN LATERAL (SELECT 0.5::float8 AS w1, 2.0::float8 AS w2, -5.0::float8 AS nd, b AS extra_rast) w
UNION ALL
SELECT 'multi-params-named-null-row',
	ST_DumpValues(
		ST_MapAlgebra(
			ARRAY[ROW(a, 1), ROW(b, 1)]::rastbandarg[],
			'32BF',
			'CASE WHEN [p.f1] IS NULL THEN [rast2] * [p.f2] ELSE [p.f1] END /* [p.missing] */',
			params => ROW(NULL::float8, 3.0::float8)
		),
		1
	)
FROM r
UNION ALL
SELECT 'multi-params-spi-fallback',
	ST_DumpValues(
		ST_MapAlgebra(
			ARRAY[ROW(b, 1)]::rastbandarg[],
			'32BF',
			'(SELECT [rast1] + [p.f2] + length(''[p.missing]''))',
			params => ROW(1.0::float8, 4.0::float8)
		),
		1
	)
FROM r
ORDER BY 1;

-- Bound parameter error cases on rastbandarg[] overload
SELECT ST_MapAlgebra(
	ARRAY[ROW(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '32BF', 1), 1)]::rastbandarg[],
	'32BF', '[rast1] + [p.]', 'FIRST', NULL, ROW(1.0::float8)
);
SELECT ST_MapAlgebra(
	ARRAY[ROW(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '32BF', 1), 1)]::rastbandarg[],
	'32BF', '[rast1] + [p.missing]', 'FIRST', NULL, ROW(1.0::float8)
);
SELECT ST_MapAlgebra(
	ARRAY[ROW(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '32BF', 1), 1)]::rastbandarg[],
	'32BF', '[rast1]', 'FIRST', '[p.missing]', ROW(1.0::float8)
);
SELECT ST_MapAlgebra(
	ARRAY[ROW(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '32BF', 1), 1)]::rastbandarg[],
	'32BF', '[rast1] + [p.a]', 'FIRST', NULL, dup
)
FROM (SELECT 1.0::float8 AS a, 2.0::float8 AS a) dup;
SELECT ST_MapAlgebra(
	ARRAY[ROW(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '32BF', 1), 1)]::rastbandarg[],
	'32BF', '[rast1] + [p.f1]', 'FIRST', NULL, ROW(NULL)
);

SET client_min_messages TO warning;

-- Basic multi-band [rastN.B], [rastN], [rast], [rast.val], scalar pixeltype, nodataval NULL
WITH r AS (
	SELECT
		ST_AddBand(
			ST_AddBand(
				ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 100, 0),
				2, '8BUI', 150, 0
			),
			3, '8BUI', 200, 0
		) AS rgb,
		ST_SetValue(
			ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 0.5, -9999),
			1, 2, 1, -9999
		) AS shade
), out_r AS (
	SELECT ST_MapAlgebra(
		ARRAY[rgb, shade],
		'8BUI',
		ARRAY[
			'[rast1.1] * COALESCE([rast2.1], 1.0)',
			'[rast1.2] * COALESCE([rast2], 1.0)',
			'[rast1.3] * COALESCE([rast2.1], 1.0)'
		]
	) AS rast
	FROM r
)
SELECT 'multiband-rgb-shade',
	ST_NumBands(rast),
	ST_BandPixelType(rast, 1),
	ST_BandPixelType(rast, 2),
	ST_BandPixelType(rast, 3),
	ST_BandNoDataValue(rast, 1) IS NULL,
	ST_DumpValues(rast, 1),
	ST_DumpValues(rast, 2),
	ST_DumpValues(rast, 3)
FROM out_r;

-- [rast], [rast.val], [rast.x], [rast.y], [rastN.x], [rastN.y], and >9 rasters/bands
WITH r AS (
	SELECT
		ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 10, -9999) AS r1,
		ST_AddBand(ST_MakeEmptyRaster(2, 1, 1, 0, 1, -1, 0, 0, 0), 1, '32BF', 20, -9999) AS r2
), out_r AS (
	SELECT ST_MapAlgebra(
		ARRAY[r1, r2],
		'32BF',
		ARRAY[
			'[rast] + [rast.val] + [rast.x] * 100 + [rast.y] * 1000',
			'[rast2] + [rast1.x] * 10 + [rast2.x] * 100 + [rast2.y] * 1000'
		],
		ARRAY[-9999],
		'INTERSECTION'
	) AS rast
	FROM r
)
SELECT 'placeholders-coords',
	ST_Width(rast), ST_Height(rast),
	ST_DumpValues(rast, 1),
	ST_DumpValues(rast, 2)
FROM out_r;

-- 10+ bands and 10+ rasters: [rast10.10] must not collide with [rast1.1]
WITH g AS (
	SELECT ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0) AS base
), b10 AS (
	SELECT
		ST_AddBand(
			ST_AddBand(
				ST_AddBand(
					ST_AddBand(
						ST_AddBand(
							ST_AddBand(
								ST_AddBand(
									ST_AddBand(
										ST_AddBand(
											ST_AddBand(base, 1, '8BUI', 1),
											2, '8BUI', 2
										),
										3, '8BUI', 3
									),
									4, '8BUI', 4
								),
								5, '8BUI', 5
							),
							6, '8BUI', 6
						),
						7, '8BUI', 7
					),
					8, '8BUI', 8
				),
				9, '8BUI', 9
			),
			10, '8BUI', 100
		) AS r
	FROM g
), out_r AS (
	SELECT ST_MapAlgebra(
		ARRAY[r, r, r, r, r, r, r, r, r, r],
		'16BUI',
		ARRAY['[rast10.10] + [rast1.1] + [rast1.10] + [rast2.2]']
	) AS res
	FROM b10
)
SELECT '10rast-10band', ST_Value(res, 1, 1, 1) FROM out_r;

-- Array pixeltype (explicit per band and 1-element broadcast), NULL pixeltype defaulting
WITH r AS (
	SELECT
		ST_AddBand(
			ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 10, 0),
			2, '16BUI', 1000, 0
		) AS a
)
SELECT 'pixtype-array',
	ST_BandPixelType(out1, 1), ST_BandPixelType(out1, 2), ST_BandPixelType(out1, 3),
	ST_DumpValues(out1, 1), ST_DumpValues(out1, 2), ST_DumpValues(out1, 3),
	ST_BandPixelType(out2, 1), ST_BandPixelType(out2, 2),
	ST_BandPixelType(out3, 1), ST_BandPixelType(out3, 2)
FROM r,
LATERAL (
	SELECT
		ST_MapAlgebra(ARRAY[a], ARRAY['8BUI', '16BSI', '32BF'], ARRAY['[rast1.1] + 1', '[rast1.2] - 2000', '([rast1.1] + [rast1.2]) / 2.0']) AS out1,
		ST_MapAlgebra(ARRAY[a], ARRAY['16BUI'], ARRAY['[rast1.1]', '[rast1.2]']) AS out2,
		ST_MapAlgebra(ARRAY[a], NULL, ARRAY['[rast1.1]', '[rast1.2]']) AS out3
) s;

-- nodataval: integer[] implicit cast ARRAY[0], mixed ARRAY[0, NULL, 255], and isnodata flags
WITH r AS (
	SELECT
		ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 50, 0), 1, 2, 1, 0) AS a
), out_r AS (
	SELECT
		ST_MapAlgebra(ARRAY[a], '8BUI', ARRAY['[rast1.1]', 'COALESCE([rast1.1], 7)', '[rast1.1]'], ARRAY[0, NULL, 255]) AS r_mixed,
		ST_MapAlgebra(ARRAY[a], '8BUI', ARRAY['[rast1.1]', '[rast1.1]'], ARRAY[0]) AS r_bcast,
		ST_MapAlgebra(ARRAY[a], '8BUI', ARRAY['NULL::float8', 'COALESCE([rast1.1], 9)'], ARRAY[0, 0]) AS r_isnd
	FROM r
)
SELECT 'nodataval-variants',
	ST_BandNoDataValue(r_mixed, 1), ST_BandNoDataValue(r_mixed, 2) IS NULL, ST_BandNoDataValue(r_mixed, 3),
	ST_DumpValues(r_mixed, 1), ST_DumpValues(r_mixed, 2), ST_DumpValues(r_mixed, 3),
	ST_BandNoDataValue(r_bcast, 1), ST_BandNoDataValue(r_bcast, 2),
	ST_BandIsNoData(r_isnd, 1), ST_BandIsNoData(r_isnd, 2),
	ST_DumpValues(r_isnd, 2)
FROM out_r;

-- Extent types FIRST / SECOND / LAST / UNION / INTERSECTION + named argument extenttype => 'UNION'
WITH r AS (
	SELECT
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 1, -9999) AS a,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 1, -1, 1, -1, 0, 0, 0), 1, '32BF', 2, -9999) AS b
), modes AS (
	SELECT m FROM unnest(ARRAY['FIRST', 'SECOND', 'LAST', 'INTERSECTION', 'UNION']) AS m
)
SELECT 'extent-' || m,
	ST_Width(out), ST_Height(out),
	ST_UpperLeftX(out), ST_UpperLeftY(out),
	ST_DumpValues(out, 1),
	ST_DumpValues(out, 2)
FROM r, modes,
LATERAL (
	SELECT ST_MapAlgebra(
		ARRAY[a, b],
		'32BF',
		ARRAY['COALESCE([rast1.1], 0) + COALESCE([rast2.1], 0)', '[rast1.1] + [rast2.1]'],
		ARRAY[-9999],
		m
	) AS out
) s
ORDER BY m;

WITH r AS (
	SELECT
		ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 10, 0) AS a,
		ST_AddBand(ST_MakeEmptyRaster(2, 1, 1, 0, 1, -1, 0, 0, 0), 1, '8BUI', 20, 0) AS b
)
SELECT 'named-extenttype-union',
	ST_Width(out), ST_Height(out),
	ST_DumpValues(out, 1)
FROM r,
LATERAL (
	SELECT ST_MapAlgebra(
		ARRAY[a, b],
		'8BUI',
		ARRAY['COALESCE([rast1.1], 0) + COALESCE([rast2.1], 0)'],
		extenttype => 'UNION'
	) AS out
) s;

-- 1-band expression text overload
WITH r AS (
	SELECT
		ST_AddBand(
			ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 10, 0),
			2, '8BUI', 20, 0
		) AS a,
		ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 3, -9999), 1, 1, 1, -9999) AS b
)
SELECT 'scalar-expr-overload',
	ST_NumBands(out1), ST_BandPixelType(out1, 1), ST_BandNoDataValue(out1, 1),
	ST_DumpValues(out1, 1),
	ST_BandNoDataValue(out2, 1) IS NULL,
	ST_DumpValues(out2, 1)
FROM r,
LATERAL (
	SELECT
		ST_MapAlgebra(ARRAY[a, b], '32BF', '[rast1.1] + [rast1.2] + [rast2.1]', -9999, 'INTERSECTION') AS out1,
		ST_MapAlgebra(ARRAY[a, b], '32BF', '[rast1.2] + COALESCE([rast2.1], 0)') AS out2
) s;

-- Constant expressions ARRAY['20','25','32'] on bandless raster and UNION across two offset rasters
WITH r AS (
	SELECT
		ST_MakeEmptyRaster(3, 2, 0, 0, 1, -1, 0, 0, 0) AS bandless,
		ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1) AS r1,
		ST_AddBand(ST_MakeEmptyRaster(2, 1, 1, 0, 1, -1, 0, 0, 0), 1, '8BUI', 2) AS r2
)
SELECT 'const-exprs',
	ST_Width(c1), ST_Height(c1), ST_NumBands(c1),
	ST_DumpValues(c1, 1), ST_DumpValues(c1, 2), ST_DumpValues(c1, 3),
	ST_Width(c2), ST_Height(c2), ST_NumBands(c2),
	ST_DumpValues(c2, 1), ST_DumpValues(c2, 2), ST_DumpValues(c2, 3)
FROM r,
LATERAL (
	SELECT
		ST_MapAlgebra(ARRAY[bandless], '8BUI', ARRAY['20', '25', '32']) AS c1,
		ST_MapAlgebra(ARRAY[r1, r2], '8BUI', ARRAY['20', '25', '32'], NULL, 'UNION') AS c2
) s;

-- SPI fallback (scalar subquery inside one band's expression forces SPI fallback while another uses fast plan)
WITH r AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 10, -9999) AS a
)
SELECT 'spi-fallback',
	ST_DumpValues(out, 1),
	ST_DumpValues(out, 2)
FROM r,
LATERAL (
	SELECT ST_MapAlgebra(
		ARRAY[a],
		'32BF',
		ARRAY[
			'[rast1.1] + (SELECT count(*) FROM (VALUES (1), (2), (3)) v)',
			'[rast1.1] * 2'
		],
		ARRAY[-9999]
	) AS out
) s;

-- ALL-NULL, ALL-EMPTY, NULL-target extent
SELECT 'all-null', ST_MapAlgebra(ARRAY[NULL::raster, NULL::raster], '8BUI', ARRAY['1']) IS NULL;
SELECT 'all-empty', ST_IsEmpty(ST_MapAlgebra(ARRAY[ST_MakeEmptyRaster(0, 0, 0, 0, 1)], '8BUI', ARRAY['1']));
SELECT 'null-first', ST_MapAlgebra(ARRAY[NULL::raster, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1)], '8BUI', ARRAY['[rast2.1]'], NULL, 'FIRST') IS NULL;

-- B4: [rastN.x]/[rastN.y] independent of band 1 all-NODATA or expression order
WITH r AS (
	SELECT
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0) AS r1,
		ST_AddBand(
			ST_AddBand(ST_MakeEmptyRaster(2, 2, 1, -1, 1, -1, 0, 0, 0), 1, '8BUI', 0, 0),
			2, '8BUI', 7, 0
		) AS r2
), out_r AS (
	SELECT
		ST_MapAlgebra(ARRAY[r1, r2], '32BF', ARRAY['[rast2.x] * 10 + [rast2.y]', 'COALESCE([rast2.2], 0) * 0 + [rast2.x] * 10 + [rast2.y]'], NULL, 'FIRST') AS o1,
		ST_MapAlgebra(ARRAY[r1, r2], '32BF', ARRAY['COALESCE([rast2.2], 0) * 0 + [rast2.x] * 10 + [rast2.y]', '[rast2.x] * 10 + [rast2.y]'], NULL, 'FIRST') AS o2
	FROM r
)
SELECT 'b4-src-coords-order',
	ST_DumpValues(o1, 1) = ST_DumpValues(o1, 2),
	ST_DumpValues(o1, 1) = ST_DumpValues(o2, 1),
	ST_DumpValues(o1, 1)
FROM out_r;

-- B5: Disjoint INTERSECTION consistently returns empty raster (not NULL) and preserves SRID for constant and raster expressions
WITH r AS (
	SELECT
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 4326), 1, '8BUI', 1) AS a,
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 5, 0, 1, -1, 0, 0, 4326), 1, '8BUI', 2) AS b
), out_r AS (
	SELECT
		ST_MapAlgebra(ARRAY[a, b], '8BUI', ARRAY['1'], NULL, 'INTERSECTION') AS c_r,
		ST_MapAlgebra(ARRAY[a, b], '8BUI', ARRAY['[rast1] + [rast2]'], NULL, 'INTERSECTION') AS e_r
	FROM r
)
SELECT 'b5-disjoint-intersection',
	c_r IS NOT NULL AND ST_IsEmpty(c_r), ST_SRID(c_r),
	e_r IS NOT NULL AND ST_IsEmpty(e_r), ST_SRID(e_r)
FROM out_r;

-- B6: 64BF pixel 1e-8 with nodataval = 0 treated as NODATA consistently via FLT_EQ
WITH r AS (
	SELECT ST_SetValue(
		ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0), 1, '64BF', 5.0, 0.0),
		1, 1, 1, 1e-8
	) AS a
)
SELECT 'b6-flt-eq-nodata',
	ST_Value(a, ARRAY[1], 1, 1),
	ST_DumpValues(ST_MapAlgebra(ARRAY[a], '64BF', ARRAY['COALESCE([rast1.1], 99.0)'], ARRAY[0.0]), 1),
	(SELECT array_agg(vals ORDER BY x) FROM ST_PixelTable(ARRAY[a], 'FIRST', false))
FROM r;

-- Positive > INT32_MAX grid offset: (0, 0) and (2147483648, 0) yields valid [rast2.x] = -2147483647
SELECT 'src-coord-neg-int32',
	ST_Value(
		ST_MapAlgebra(
			ARRAY[
				ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BUI', 1),
				ST_AddBand(ST_MakeEmptyRaster(1, 1, 2147483648, 0, 1, -1, 0, 0, 0), 1, '32BUI', 2)
			],
			'64BF',
			ARRAY['[rast2.x]']
		),
		1, 1, 1
	);

-- Error cases
SELECT ST_MapAlgebra(ARRAY[ST_MakeEmptyRaster(20000, 20000, 0, 0, 1, -1, 0, 0, 0)], '8BUI', ARRAY['1', '2', '3']);
SELECT ST_MapAlgebra(
	ARRAY[
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1),
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, -1, -1, 0, 0, 0), 1, '8BUI', 2)
	],
	'8BUI',
	ARRAY['[rast1.1] + [rast2.1]']
);
SELECT ST_MapAlgebra(ARRAY[ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1)], '8BUI', ARRAY['[rast2.1]']);
SELECT ST_MapAlgebra(ARRAY[ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1)], '8BUI', ARRAY['[rast0.1]']);
SELECT ST_MapAlgebra(ARRAY[ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1)], '8BUI', ARRAY['[rast1.2]']);
SELECT ST_MapAlgebra(ARRAY[ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1)], '8BUI', ARRAY['[rast1.0]']);
SELECT ST_MapAlgebra(ARRAY[ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1)], ARRAY['8BUI', '16BUI'], ARRAY['[rast1.1]']);
SELECT ST_MapAlgebra(ARRAY[ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1)], '8BUI', ARRAY['[rast1.1]', '[rast1.1]'], ARRAY[0, 1, 2]);
SELECT ST_MapAlgebra(ARRAY[ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1)], '8BUI', ARRAY[]::text[]);
SELECT ST_MapAlgebra(ARRAY[ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1)], '8BUI', ARRAY[NULL::text]);
SELECT ST_MapAlgebra(ARRAY[ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0), 1, 1, 1, 0)], '8BUI', ARRAY['[rast1.1]']);
SELECT ST_MapAlgebra(
	ARRAY[
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1),
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0.5, 0, 1, -1, 0, 0, 0), 1, '8BUI', 2)
	],
	'8BUI',
	ARRAY['[rast1.1] + [rast2.1]']
);
SELECT ST_MapAlgebra(
	ARRAY[
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BUI', 1),
		ST_AddBand(ST_MakeEmptyRaster(1, 1, -2147483647, 0, 1, -1, 0, 0, 0), 1, '32BUI', 2)
	],
	'32BF',
	ARRAY['[rast2.x]']
);

-- Bound expression parameters on all 3 raster[] overloads
WITH r AS (
	SELECT
		ST_SetValue(
			ST_AddBand(
				ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 10, -999),
				2, '32BF', 20, -999
			),
			1, 2, 1, -999
		) AS a,
		ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 30, -999) AS b
)
SELECT 'rasters-params-text-pixtype',
	ST_DumpValues(r_out, 1),
	ST_DumpValues(r_out, 2)
FROM r,
LATERAL (
	SELECT ST_MapAlgebra(
		ARRAY[r.a, r.b],
		'32BF',
		ARRAY['COALESCE([rast1.1], 0) * [p.a] + [p.b]', '[rast1.2] * [P.B] + [rast2.1] * [p.a]'],
		ARRAY[-999.0, -999.0],
		'FIRST',
		w
	) AS r_out
	FROM (SELECT 0.5::float8 AS a, 2.0::float8 AS b, 999.0::float8 AS unused, r.a AS unused_rast) w
) s
UNION ALL
SELECT 'rasters-params-pixtype-arr-named',
	ST_DumpValues(r_out, 1),
	ST_DumpValues(r_out, 2)
FROM r,
LATERAL (
	SELECT ST_MapAlgebra(
		ARRAY[a, b],
		ARRAY['32BF', '64BF'],
		ARRAY['[rast1.2] + COALESCE([p.f1], 7)', 'CASE WHEN [p.f1] IS NULL THEN [p.f2] ELSE [p.f1] END'],
		ARRAY[-999.0, -999.0],
		params => ROW(NULL::float8, 42.5::float8)
	) AS r_out
) s
UNION ALL
SELECT 'rasters-params-scalar-overload',
	ST_DumpValues(r_out, 1),
	NULL::float8[][]
FROM r,
LATERAL (
	SELECT ST_MapAlgebra(
		ARRAY[a, b],
		'32BF',
		'[rast1.2] * [p.mul] + [p."OffSet"] + [p.arr][2]',
		-999.0,
		'FIRST',
		params => w
	) AS r_out
	FROM (SELECT 3.0::float8 AS mul, 1.5::float8 AS "OffSet", ARRAY[10.0, 4.0]::float8[] AS arr) w
) s
UNION ALL
SELECT 'rasters-params-const-only-and-null',
	ST_DumpValues(
		ST_MapAlgebra(ARRAY[a], '32BF', ARRAY['[p.f1] * 2', '[p.f2]'], ARRAY[-999.0, -999.0], 'FIRST', ROW(4.5::float8, NULL::float8)),
		1
	),
	ST_DumpValues(
		ST_MapAlgebra(ARRAY[a], '32BF', ARRAY['[p.f1] * 2', '[p.f2]'], ARRAY[-999.0, -999.0], 'FIRST', ROW(4.5::float8, NULL::float8)),
		2
	)
FROM r
UNION ALL
SELECT 'rasters-params-spi-and-scanner',
	ST_DumpValues(
		ST_MapAlgebra(
			ARRAY[a],
			'32BF',
			ARRAY['(SELECT COALESCE([rast1.1], 0) + [p.f1] + length($$[p.missing]$$) + length(''it''''s [p.missing]'')) -- [p.missing]'],
			ARRAY[-999.0],
			'FIRST',
			ROW(3.0::float8)
		),
		1
	),
	NULL::float8[][]
FROM r
ORDER BY 1;

-- Early returns preserved for NULL / empty raster[] even with [p.f1]
SELECT 'rasters-params-early',
	ST_MapAlgebra(ARRAY[NULL::raster], '32BF', ARRAY['[p.f1]'], NULL, 'FIRST', NULL) IS NULL,
	ST_IsEmpty(ST_MapAlgebra(ARRAY[ST_MakeEmptyRaster(0, 0, 0, 0, 1)], '32BF', ARRAY['[p.f1]'], NULL, 'FIRST', NULL));

-- Error cases for bound params on raster[] overloads
SELECT ST_MapAlgebra(ARRAY[ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '32BF', 1)], '32BF', ARRAY['[p.x]'], NULL, 'FIRST', NULL);
SELECT ST_MapAlgebra(ARRAY[ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '32BF', 1)], '32BF', ARRAY['[p.missing]'], NULL, 'FIRST', ROW(1.0::float8));
SELECT ST_MapAlgebra(ARRAY[ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '32BF', 1)], '32BF', ARRAY['[p.1]'], NULL, 'FIRST', ROW(1.0::float8));
SELECT ST_MapAlgebra(ARRAY[ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '32BF', 1)], '32BF', ARRAY['[p.a]'], NULL, 'FIRST', dup)
FROM (SELECT 1.0::float8 AS a, 2.0::float8 AS a) dup;
SELECT ST_MapAlgebra(ARRAY[ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '32BF', 1)], '32BF', ARRAY['[p.f1]'], NULL, 'FIRST', ROW(NULL));
SELECT ST_MapAlgebra(ARRAY[ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '32BF', 1)], '32BF', ARRAY['[p.f1]'], NULL, 'FIRST', ROW(NULL::float8));

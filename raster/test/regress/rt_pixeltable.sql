SET client_min_messages TO warning;

-- Basic multi-raster / multi-band pixel table
WITH r AS (
	SELECT
		ST_SetValue(
			ST_AddBand(ST_MakeEmptyRaster(3, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 10, -9999),
			1, 2, 1, -9999
		) AS dem,
		ST_AddBand(
			ST_AddBand(
				ST_AddBand(ST_MakeEmptyRaster(3, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 100, 0),
				2, '8BUI', 150, 0
			),
			3, '8BUI', 200, 0
		) AS ortho
)
SELECT 'basic-excl-true', p.x, p.y, p.vals
FROM r,
LATERAL ST_PixelTable(ARRAY[ROW(dem, 1), ROW(ortho, 1), ROW(ortho, 2), ROW(ortho, 3)]::rastbandarg[], 'INTERSECTION', true) p
ORDER BY p.y, p.x;

WITH r AS (
	SELECT
		ST_SetValue(
			ST_AddBand(ST_MakeEmptyRaster(3, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 10, -9999),
			1, 2, 1, -9999
		) AS dem,
		ST_AddBand(
			ST_AddBand(
				ST_AddBand(ST_MakeEmptyRaster(3, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 100, 0),
				2, '8BUI', 150, 0
			),
			3, '8BUI', 200, 0
		) AS ortho
)
SELECT 'basic-excl-false', p.x, p.y, p.vals
FROM r,
LATERAL ST_PixelTable(ARRAY[ROW(dem, 1), ROW(ortho, 1), ROW(ortho, 2), ROW(ortho, 3)]::rastbandarg[], 'INTERSECTION', false) p
ORDER BY p.y, p.x;

-- Extent comparisons: INTERSECTION vs FIRST vs UNION on offset grids
WITH r AS (
	SELECT
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 1, -9999) AS a,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 1, 0, 1, -1, 0, 0, 0), 1, '32BF', 2, -9999) AS b
)
SELECT 'ext-intersection', p.x, p.y, p.vals
FROM r, LATERAL ST_PixelTable(ARRAY[ROW(a, 1), ROW(b, 1)]::rastbandarg[], 'INTERSECTION', false) p
ORDER BY p.y, p.x;

WITH r AS (
	SELECT
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 1, -9999) AS a,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 1, 0, 1, -1, 0, 0, 0), 1, '32BF', 2, -9999) AS b
)
SELECT 'ext-first', p.x, p.y, p.vals
FROM r, LATERAL ST_PixelTable(ARRAY[ROW(a, 1), ROW(b, 1)]::rastbandarg[], 'FIRST', false) p
ORDER BY p.y, p.x;

WITH r AS (
	SELECT
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 1, -9999) AS a,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 1, 0, 1, -1, 0, 0, 0), 1, '32BF', 2, -9999) AS b
)
SELECT 'ext-union-excl-false', p.x, p.y, p.vals
FROM r, LATERAL ST_PixelTable(ARRAY[ROW(a, 1), ROW(b, 1)]::rastbandarg[], 'UNION', false) p
ORDER BY p.y, p.x;

WITH r AS (
	SELECT
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 1, -9999) AS a,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 1, 0, 1, -1, 0, 0, 0), 1, '32BF', 2, -9999) AS b
)
SELECT 'ext-union-excl-true', p.x, p.y, p.vals
FROM r, LATERAL ST_PixelTable(ARRAY[ROW(a, 1), ROW(b, 1)]::rastbandarg[], 'UNION', true) p
ORDER BY p.y, p.x;

-- Empty array, NULL array, all-NULL elements, disjoint intersection, missing band
SELECT 'empty-array', count(*) FROM ST_PixelTable(ARRAY[]::rastbandarg[]);
SELECT 'null-array', count(*) FROM ST_PixelTable(NULL::rastbandarg[]);
SELECT 'all-null-elem', count(*) FROM ST_PixelTable(ARRAY[NULL::rastbandarg]);
SELECT 'all-null-rast', count(*) FROM ST_PixelTable(ARRAY[ROW(NULL::raster, 1)]::rastbandarg[]);
SELECT 'empty-rast', count(*) FROM ST_PixelTable(ARRAY[ROW(ST_MakeEmptyRaster(0, 0, 0, 0, 1), 1)]::rastbandarg[]);

SELECT 'disjoint-intersection', count(*)
FROM ST_PixelTable(ARRAY[
	ROW(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1), 1),
	ROW(ST_AddBand(ST_MakeEmptyRaster(1, 1, 5, 0, 1, -1, 0, 0, 0), 1, '8BUI', 2), 1)
]::rastbandarg[]);

SELECT 'missing-band-excl-false', p.x, p.y, p.vals
FROM ST_PixelTable(ARRAY[
	ROW(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 7), 1),
	ROW(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1)
]::rastbandarg[], 'INTERSECTION', false) p;

SELECT 'missing-band-excl-true', count(*)
FROM ST_PixelTable(ARRAY[
	ROW(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 7), 1),
	ROW(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1)
]::rastbandarg[], 'INTERSECTION', true);

-- LIMIT early stop
SELECT 'limit-early', p.x, p.y, p.vals
FROM ST_PixelTable(ARRAY[
	ROW(ST_MapAlgebra(ST_AddBand(ST_MakeEmptyRaster(4, 4, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 0), 1, '8BUI', '[rast.x] + ([rast.y] - 1) * 4'), 1)
]::rastbandarg[]) p
LIMIT 3;

-- SQL linear regression (regr_slope) + percentile_cont + ST_ColorMap pipeline
WITH scene AS (
	SELECT
		ST_MapAlgebra(ST_AddBand(ST_MakeEmptyRaster(4, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 0, -9999), 1, '32BF', '([rast.y] - 1) * 4 + [rast.x]') AS dem,
		ST_MapAlgebra(ST_AddBand(ST_MakeEmptyRaster(4, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 0, -9999), 1, '32BF', '10.0 + 2.5 * (([rast.y] - 1) * 4 + [rast.x])') AS band1
),
stats AS (
	SELECT
		round(regr_slope(p.vals[2], p.vals[1])::numeric, 4) AS slope,
		round(regr_intercept(p.vals[2], p.vals[1])::numeric, 4) AS intercept,
		round(percentile_cont(0.5) WITHIN GROUP (ORDER BY p.vals[1])::numeric, 4) AS p50,
		round(percentile_cont(0.5) WITHIN GROUP (ORDER BY p.vals[2])::numeric, 4) AS b1_med
	FROM scene,
	LATERAL ST_PixelTable(ARRAY[ROW(dem, 1), ROW(band1, 1)]::rastbandarg[]) p
)
SELECT 'regr-and-colormap',
	slope,
	intercept,
	p50,
	b1_med,
	ST_NumBands(
		ST_ColorMap(
			dem, 1,
			format(E'0%% 0 0 0 255\n%s %s %s %s 255\n100%% 255 255 255 255',
				p50,
				least(255, round(b1_med))::int,
				least(255, round(b1_med))::int,
				least(255, round(b1_med))::int)
		)
	) AS cmap_bands
FROM scene, stats;

-- Error cases: unaligned grids and SRID mismatch
SELECT * FROM ST_PixelTable(ARRAY[
	ROW(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1), 1),
	ROW(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0.25, 0, 1, -1, 0, 0, 0), 1, '8BUI', 2), 1)
]::rastbandarg[]);

SELECT * FROM ST_PixelTable(ARRAY[
	ROW(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 4326), 1, '8BUI', 1), 1),
	ROW(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 3857), 1, '8BUI', 2), 1)
]::rastbandarg[]);

-- ST_PixelTable(raster[], ...) multi-band expansion (4 + 3 + 1 bands)
WITH r AS (
	SELECT
		ST_AddBand(
			ST_AddBand(
				ST_AddBand(
					ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0),
					2, '8BUI', 2, 0
				),
				3, '8BUI', 3, 0
			),
			4, '8BUI', 4, 0
		) AS r4,
		ST_SetValue(
			ST_AddBand(
				ST_AddBand(
					ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 10, 0),
					2, '8BUI', 20, 0
				),
				3, '8BUI', 30, 0
			),
			1, 1, 1, 0
		) AS r3,
		ST_AddBand(ST_MakeEmptyRaster(2, 1, 1, 0, 1, -1, 0, 0, 0), 1, '32BF', 100, -9999) AS r1
)
SELECT 'rasters-8band-inter-excl-true', p.x, p.y, p.vals
FROM r, LATERAL ST_PixelTable(ARRAY[r4, r3, r1]) p
ORDER BY p.y, p.x;

WITH r AS (
	SELECT
		ST_AddBand(
			ST_AddBand(
				ST_AddBand(
					ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0),
					2, '8BUI', 2, 0
				),
				3, '8BUI', 3, 0
			),
			4, '8BUI', 4, 0
		) AS r4,
		ST_SetValue(
			ST_AddBand(
				ST_AddBand(
					ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 10, 0),
					2, '8BUI', 20, 0
				),
				3, '8BUI', 30, 0
			),
			1, 1, 1, 0
		) AS r3,
		ST_AddBand(ST_MakeEmptyRaster(2, 1, 1, 0, 1, -1, 0, 0, 0), 1, '32BF', 100, -9999) AS r1
)
SELECT 'rasters-8band-union-excl-false', p.x, p.y, p.vals
FROM r, LATERAL ST_PixelTable(ARRAY[r4, r3, r1], 'UNION', false) p
ORDER BY p.y, p.x;

WITH r AS (
	SELECT
		ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0) AS a,
		ST_AddBand(ST_MakeEmptyRaster(2, 1, 1, 0, 1, -1, 0, 0, 0), 1, '8BUI', 2, 0) AS b
)
SELECT 'rasters-first', p.x, p.y, p.vals
FROM r, LATERAL ST_PixelTable(ARRAY[a, b], 'FIRST', false) p
ORDER BY p.y, p.x;

-- B2: SECOND selects 2nd raster even when 1st raster has 2+ bands, plus bandless intersection
WITH r AS (
	SELECT
		ST_AddBand(
			ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0),
			2, '8BUI', 2, 0
		) AS a2,
		ST_AddBand(ST_MakeEmptyRaster(2, 1, 1, 0, 1, -1, 0, 0, 0), 1, '8BUI', 9, 0) AS b1,
		ST_MakeEmptyRaster(1, 1, 1, 0, 1, -1, 0, 0, 0) AS bandless
)
SELECT 'rasters-second-2band-first', p.x, p.y, p.vals
FROM r, LATERAL ST_PixelTable(ARRAY[a2, b1], 'SECOND', false) p
ORDER BY p.y, p.x;

WITH r AS (
	SELECT
		ST_AddBand(
			ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0),
			2, '8BUI', 2, 0
		) AS a2,
		ST_MakeEmptyRaster(1, 1, 1, 0, 1, -1, 0, 0, 0) AS bandless
)
SELECT 'rasters-bandless-intersection', p.x, p.y, p.vals
FROM r, LATERAL ST_PixelTable(ARRAY[a2, bandless], 'INTERSECTION', false) p
ORDER BY p.y, p.x;

-- B6: 64BF 1e-8 with nodata=0 treated as NODATA via FLT_EQ
SELECT 'rasters-flt-eq-nodata', count(*)
FROM ST_PixelTable(
	ARRAY[ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0), 1, '64BF', 5.0, 0.0), 1, 1, 1, 1e-8)],
	'FIRST',
	true
);

-- B3: Out-of-db band survives across multiple SRF rows
SET postgis.enable_outdb_rasters = true;
SET postgis.gdal_enabled_drivers = 'GTiff';
WITH r AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(3, 2, 0, 0, 1, -1, 0, 0, 0),
		1, (:'regdir' || '/../raster/test/regress/loader/testraster.tif')::text, ARRAY[1]
	) AS outdb
)
SELECT 'rasters-outdb-srf', count(*), min(vals[1]) IS NOT NULL, max(vals[1]) IS NOT NULL
FROM r, LATERAL ST_PixelTable(ARRAY[outdb], 'FIRST', false) p;
RESET postgis.gdal_enabled_drivers;
RESET postgis.enable_outdb_rasters;

SELECT 'rasters-empty-array', count(*) FROM ST_PixelTable(ARRAY[]::raster[]);
SELECT 'rasters-null-array', count(*) FROM ST_PixelTable(NULL::raster[]);
SELECT 'rasters-all-null', count(*) FROM ST_PixelTable(ARRAY[NULL::raster, NULL::raster]);
SELECT 'rasters-empty-rast', count(*) FROM ST_PixelTable(ARRAY[ST_MakeEmptyRaster(0, 0, 0, 0, 1)]);
SELECT 'rasters-bandless', count(*) FROM ST_PixelTable(ARRAY[ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0)]);

SELECT 'rasters-large-offset', p.x, p.y, p.vals
FROM ST_PixelTable(
	ARRAY[
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BUI', 1),
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 2147483648, 0, 1, -1, 0, 0, 0), 1, '32BUI', 2)
	],
	'FIRST',
	false
) p;

SELECT * FROM ST_PixelTable(ARRAY[
	ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1),
	ST_AddBand(ST_MakeEmptyRaster(2, 2, 0.25, 0, 1, -1, 0, 0, 0), 1, '8BUI', 2)
]);
SELECT * FROM ST_PixelTable(ARRAY[
	ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1),
	ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, -1, -1, 0, 0, 0), 1, '8BUI', 2)
]);

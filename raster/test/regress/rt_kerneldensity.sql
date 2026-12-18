-- #2894. Compare the center, half the bandwidth and the cut-off.
WITH density AS (
	SELECT ST_KernelDensity(ST_MakeEmptyRaster(4, 1, 0, 1, 1.0),
		ARRAY[ROW(ST_Point(0.5, 0.5), 1.5), ROW(ST_Point(0.5, 0.5), 0.5)]::geomval[], 2) AS r
)
SELECT 'kernel', ST_NumBands(r), ST_BandPixelType(r), ST_BandNoDataValue(r) IS NULL,
	round((ST_Value(r, 1, 1) * pi())::numeric, 6),
	round((ST_Value(r, 2, 1) * pi())::numeric, 6),
	ST_Value(r, 3, 1), ST_Value(r, 4, 1)
FROM density;

-- An outside point contributes across the edge of a skewed, non-square grid.
WITH input AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(4, 3, 100, 200, 2, -1, 0.5, 0.25, 3857),
		'8BUI'::text, 9, 0) AS ref, ST_Point(99.5, 199.5, 3857) AS p
), density AS (
	SELECT ref, p, ST_KernelDensity(ref, ARRAY[ROW(p, 2)]::geomval[], 4) AS r
	FROM input
)
SELECT 'skew', bool_and(ST_SameAlignment(ref, r)), min(ST_SRID(r)), count(*),
	bool_and(abs(px.val - 6 / (pi() * 16) *
		power(greatest(0, 1 - power(ST_Distance(px.geom, p) / 4, 2)), 2)) < 1e-12),
	bool_or(px.val > 0), bool_or(px.val = 0)
FROM density CROSS JOIN LATERAL ST_PixelAsCentroids(r) AS px;

WITH grid AS (SELECT ST_MakeEmptyRaster(2, 1, 0, 1, 1.0, -1.0, 0, 0, 3857) AS ref)
SELECT 'empty', ST_DumpValues(ST_KernelDensity(ref, ARRAY[]::geomval[], 1), 1),
	ST_DumpValues(ST_KernelDensity(ref, ARRAY[NULL, ROW('POINT EMPTY'::geometry, 1),
		ROW(NULL, 2), ROW(ST_Point(0, 0), NULL)]::geomval[], 1), 1)
FROM grid;

-- A large weight can overflow at the peak while its tail is representable.
WITH density AS (
	SELECT ST_KernelDensity(ST_MakeEmptyRaster(1, 1, 0, 1, 1.0),
		ARRAY[ROW(ST_Point(0.1, 0.5), 1e308::float8)]::geomval[], 0.5) AS r
)
SELECT 'finite-tail', abs(ST_Value(r, 1, 1) / 1e308 - 3 / (pi() * 0.25) * 0.36^2) < 1e-14
FROM density;

-- The bandwidth's normalization may overflow or underflow on its own.
WITH inputs(label, weight, bandwidth, expected) AS (
	VALUES ('large-bandwidth', 1e308::float8, 1e162::float8, 3e-16 / pi()),
	       ('small-bandwidth', 1e-300::float8, 1e-160::float8, 3e20 / pi())
), density AS (
	SELECT label, expected, ST_KernelDensity(ST_MakeEmptyRaster(1, 1, 0, 1, 1.0),
		ARRAY[ROW(ST_Point(0.5, 0.5), weight)]::geomval[], bandwidth) AS r
	FROM inputs
)
SELECT label, abs(ST_Value(r, 1, 1) / expected - 1) < 1e-14
FROM density ORDER BY label;

-- Support excludes every cell at the exact cutoff, including oblique points.
WITH density AS (
	SELECT ST_KernelDensity(ST_MakeEmptyRaster(35, 35, -17.5, 17.5, 1.0),
		ARRAY[ROW(ST_Point(0, 0), 1)]::geomval[], 17) AS r
)
SELECT 'disc', count(*) FILTER (WHERE val > 0),
	bool_and((val > 0) = ((x-18)^2 + (y-18)^2 < 17^2))
FROM density CROSS JOIN LATERAL ST_PixelAsCentroids(r);

-- The rounded squared distance can equal the squared radius on either side
-- of the true cutoff, even when both coordinate differences are exact.
WITH observations(label, x, y, radius, expected) AS (
	VALUES ('inside-corner', 15::float8, 7.999999999999999::float8, 17::float8, 7.989475193877648e272::float8),
	       ('inside-axis', 0.9999999999999999, 0, 1, 4.708166717920169e276),
	       ('outside-axis', 1.0000000000000002, 0, 1, 0),
	       ('rounded-boundary-inside', 1.4901161193847655e-8, 0.9999999999999999, 1, 1.3057342941902147e245),
	       ('rounded-boundary-outside', 1.4901161193847656e-8, 0.9999999999999999, 1, 0),
	       ('huge-finite', 0.999e308, 0, 1e308, 3.8158998706e-314)
), samples AS (
	SELECT label, expected, ST_Value(ST_KernelDensity(ST_MakeEmptyRaster(1, 1, -0.125, 0.125, 0.25),
		ARRAY[ROW(ST_Point(x, y), 1e308::float8)]::geomval[], radius), 1, 1) AS actual
	FROM observations
)
SELECT label, CASE WHEN expected = 0 THEN actual = 0 ELSE abs(actual / expected - 1) < 1e-8 END
FROM samples ORDER BY label;

WITH observations(label, x, expected) AS (
	VALUES ('tiny-inside', 5e-18::float8, 5.371479329351467e33::float8),
	       ('tiny-outside', 2e-17, 0)
), samples AS (
	SELECT label, expected, ST_Value(ST_KernelDensity(ST_MakeEmptyRaster(1, 1, -1, 1, 2.0),
		ARRAY[ROW(ST_Point(x, 0), 1)]::geomval[], 1e-17), 1, 1) AS actual
	FROM observations
)
SELECT label, CASE WHEN expected = 0 THEN actual = 0 ELSE abs(actual / expected - 1) < 1e-14 END
FROM samples ORDER BY label;

-- A finite tail survives even when squaring the taper alone underflows.
WITH sample AS (
	SELECT ST_Value(ST_KernelDensity(
		ST_MakeEmptyRaster(1, 1, -1, 1, 2, -2, 6.406665904585923e-145, 0, 0),
		ARRAY[ROW(ST_Point(2.2250738585072014e-308, 0), 1.2676506002282294e30)]::geomval[],
		3.2033329522929615e-145), 1, 1) AS actual
)
SELECT 'weighted-tiny-tail', abs(actual / 2.2767297233375836e-7 - 1) < 1e-14 FROM sample;

-- The unit-by-unit determinant can underflow or overflow on a rotated grid.
WITH inputs(label, h, weight) AS (
	VALUES ('small-rotation', 1e-170::float8, 1e-300::float8),
	       ('large-rotation', 1e170::float8, 1e308::float8)
), grids AS (
	SELECT label, h, weight, ST_MakeEmptyRaster(1, 1, -h, 0, h, -h, h, h, 0) AS r
	FROM inputs
)
SELECT label,
	abs(ST_Value(ST_KernelDensity(r, ARRAY[ROW(ST_Point(0, 0), weight)]::geomval[], h), 1, 1)
		/ (3 / pi() * (weight / h / h)) - 1) < 1e-14,
	ST_Value(ST_KernelDensity(r, ARRAY[]::geomval[], h), 1, 1) = 0
FROM grids ORDER BY label;

-- Round subnormal densities after accumulating the observations.
WITH grid AS (SELECT ST_MakeEmptyRaster(1, 1, -0.5, 0.5, 1.0) AS r),
	result AS (
		SELECT n,
			ST_Value(ST_KernelDensity(r, array_fill(ROW(ST_Point(0, 0), 1)::geomval, ARRAY[n]), 1e162), 1, 1) AS many,
			ST_Value(ST_KernelDensity(r, ARRAY[ROW(ST_Point(0, 0), n)]::geomval[], 1e162), 1, 1) AS combined
		FROM grid, (VALUES (1), (3), (1000)) AS count(n)
	)
SELECT 'summed-small-weights', bool_and(many = combined AND ((many > 0) = (n > 1)))
FROM result;

-- Keep the smallest input term when much larger affine terms cancel.
WITH grid AS (
	SELECT ST_MakeEmptyRaster(1, 1, -4.49423283715579e307, 1, 8.98846567431158e307,
		-2, 1.8665272370064378e-301, 0, 0) AS r
), values_at_cutoff AS (
	SELECT x, ST_Value(ST_KernelDensity(r, ARRAY[ROW(ST_Point(x, 0), 1.1830521861667747e-271)]::geomval[],
		9.332636185032189e-302), 1, 1) AS d
	FROM grid, (VALUES (-5e-324::float8), (0), (5e-324)) AS points(x)
)
SELECT 'mixed-exponent-tail', bool_and(CASE WHEN x > 0
	THEN abs(d / 1.4540764658409535e287 - 1) < 1e-14 ELSE d = 0 END)
FROM values_at_cutoff;

-- The exact center is (0,0), even when one affine product rounds before cancellation.
WITH grids(label, r, x, y) AS (
	VALUES ('rotation', ST_MakeEmptyRaster(1, 4097, -4097.000000000001, 4096,
		0.9999999999999998, -1, 1.0000000000000002, 1, 0), 1, 4097),
	       ('transpose', ST_MakeEmptyRaster(4097, 1, -4097.000000000001, 4096,
		1.0000000000000002, 1, 0.9999999999999998, -1, 0), 4097, 1)
), inputs AS (
	SELECT label, r, x, y, k, power(2::float8, k) AS h, offset_h
	FROM grids CROSS JOIN unnest(ARRAY[-100, -130, -190, -540]) k
	CROSS JOIN unnest(ARRAY[0, -0.5, -1, -2]::float8[]) offset_h
), density AS (
	SELECT label, offset_h, ST_Value(ST_KernelDensity(r,
		ARRAY[ROW(ST_Point(offset_h * h, 0), h)]::geomval[], h), x, y) * h AS value
	FROM inputs
)
SELECT label, count(*),
	bool_and(CASE WHEN abs(offset_h) < 1
		THEN abs(value - 3 / pi() * (1 - offset_h ^ 2) ^ 2) < 1e-15
		ELSE value = 0 END)
FROM density GROUP BY label ORDER BY label;

-- Insignificant individual values can sum to a representable density.
WITH input(label, x, weight) AS (
	VALUES ('small-center', 0::float8, 8e-323::float8),
	       ('small-edge', 7.999999999999999, power(2::float8, -966))
), sample AS (
	SELECT label, ST_MakeEmptyRaster(1, 1, -0.5, 0.5, 1.0) AS r, x, weight,
		array_fill(ROW(ST_Point(x, 0), weight)::geomval, ARRAY[1024]) AS points,
		array_fill(NULL::geomval, ARRAY[8]) AS padding
	FROM input
)
SELECT label,
	ST_Value(ST_KernelDensity(r, points, 8), 1, 1) = 1.206e-321::float8,
	ST_Value(ST_KernelDensity(r, points || padding, 8), 1, 1) = 1.206e-321::float8,
	ST_Value(ST_KernelDensity(r, ARRAY[ROW(ST_Point(x, 0), weight * 1024)]::geomval[], 8), 1, 1)
		= 1.206e-321::float8
FROM sample ORDER BY label;

-- The first subnormal depends on the exact total, including noncentral tapers.
WITH cases(label, n, h, offset_h, expected) AS (
	VALUES ('midpoint-center-above', 3, 1.0768841571147151e162::float8, 0::float8, 5e-324::float8),
	       ('midpoint-center-below', 3, 1.0768841571147153e162, 0, 0),
	       ('midpoint-split-below', 9, 1.8652180739886723e162, 0, 0),
	       ('midpoint-split-above', 20, 2.780502937533269e162, 0, 5e-324),
	       ('midpoint-taper-above', 64, 3.730436147977344e162, 0.5, 5e-324),
	       ('midpoint-taper-below', 64, 3.730436147977345e162, 0.5, 0)
), inputs AS (
	SELECT *, ST_MakeEmptyRaster(1, 1, -0.5, 0.5, 1.0) AS r, ST_Point(offset_h * h, 0) AS p
	FROM cases
)
SELECT label,
	ST_Value(ST_KernelDensity(r, array_fill(ROW(p, 1)::geomval, ARRAY[n]), h), 1, 1) = expected,
	ST_Value(ST_KernelDensity(r, ARRAY[ROW(p, n)::geomval], h), 1, 1) = expected
FROM inputs ORDER BY label;

WITH grid AS (SELECT ST_MakeEmptyRaster(1, 1, -0.5, 0.5, 1.0) AS r),
	input(label, x, weight, expected) AS (
		VALUES ('maximum-center', 0::float8, 1.6942858637676767e307::float8, 1.7976931348623155e308::float8),
		       ('maximum-tail', 0.15, 3.012063757809203e307, 1.7976931348623155e308)
	)
SELECT label,
	ST_Value(ST_KernelDensity(r, ARRAY[ROW(ST_Point(x, 0), weight)]::geomval[], 0.3), 1, 1) = expected,
	ST_Value(ST_KernelDensity(r, array_fill(ROW(ST_Point(x, 0), weight / 2)::geomval, ARRAY[2]), 0.3), 1, 1)
		= expected
FROM input, grid ORDER BY label;

SELECT ST_Value(ST_KernelDensity(ST_MakeEmptyRaster(1, 1, -0.5, 0.5, 1.0),
	ARRAY[ROW(ST_Point(0, 0), 1.5282477316582935e308::float8)]::geomval[], 0.901), 1, 1);

-- These sums straddle the overflow midpoint within the initial bounds for pi.
SELECT 'finite-midpoint', ST_Value(ST_KernelDensity(ST_MakeEmptyRaster(1, 1, -0.5, 0.5, 1.0),
	ARRAY(SELECT ROW(ST_Point(0, 0), weight)::geomval FROM unnest(ARRAY[
		4.70634962157688e+307, 2.5484676128678486e+291,
		2.2259902451317112e+275, 1.4407256700012534e+259,
		2.7696467919112506e+242, 2.713044508077401e+226,
		8.164073952999042e+209, 6.638251294420019e+193
	]::float8[]) AS weight), 0.5), 1, 1) = 1.7976931348623157e308::float8;

SELECT 'overflow-midpoint', ST_Value(ST_KernelDensity(ST_MakeEmptyRaster(1, 1, -0.5, 0.5, 1.0),
	ARRAY(SELECT ROW(ST_Point(0, 0), weight)::geomval FROM unnest(ARRAY[
		4.70634962157688e+307, 2.5484676128678486e+291,
		2.2259902451317112e+275, 1.4407256700012534e+259,
		2.7696467919112506e+242, 2.713044508077401e+226,
		8.164273952999042e+209, 7.006020282060707e+193
	]::float8[]) AS weight), 0.5), 1, 1);

-- Many near-overflow cells on a long row or column must not fall back to O(P*F).
WITH inputs AS (
	SELECT ST_MakeEmptyRaster(10000, 1, 0, 1, 1.0) AS row_rast,
	       ARRAY(SELECT ROW(ST_Point(i - 0.5, 0.5), 1.6942858637676767e307::float8)::geomval
		     FROM generate_series(1, 10000) i) AS row_pts,
	       ST_MakeEmptyRaster(1, 5000, 0, 5000, 1.0) AS col_rast,
	       ARRAY(SELECT ROW(ST_Point(0.5, i - 0.5), 1.6942858637676767e307::float8)::geomval
		     FROM generate_series(1, 5000) i) AS col_pts
), stats AS (
	SELECT (ST_SummaryStats(ST_KernelDensity(row_rast, row_pts, 0.3))).* FROM inputs
	UNION ALL
	SELECT (ST_SummaryStats(ST_KernelDensity(col_rast, col_pts, 0.3))).* FROM inputs
)
SELECT 'many-recheck', array_agg(count ORDER BY count),
	bool_and(min = 1.7976931348623155e308::float8 AND max = 1.7976931348623155e308::float8)
FROM stats;

SELECT ST_KernelDensity(ST_MakeEmptyRaster(1, 1, 0, 1, 1.0), ARRAY[]::geomval[], 0);
SELECT ST_KernelDensity(ST_MakeEmptyRaster(1, 1, 0, 1, 1.0),
	ARRAY[ROW(ST_Point(0, 0), -1)]::geomval[], 1);
SELECT ST_KernelDensity(ST_MakeEmptyRaster(1, 1, 0, 1, 1.0),
	ARRAY[ROW('LINESTRING(0 0,1 1)'::geometry, 1)]::geomval[], 1);
SELECT ST_KernelDensity(ST_MakeEmptyRaster(1, 1, 0, 1, 1.0),
	ARRAY[ROW(ST_Point(0, 0, 4326), 1)]::geomval[], 1);
SELECT ST_KernelDensity(ST_MakeEmptyRaster(1, 1, 0, 1, 1.0),
	ARRAY[ROW(ST_Point(0.5, 0.5), 1e308::float8)]::geomval[], 0.5);

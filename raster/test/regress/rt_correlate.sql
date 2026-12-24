SET client_min_messages TO warning;

-- Helper: build a 64BF raster with a Gaussian bump at (cx, cy)
CREATE OR REPLACE FUNCTION _tmp_corr_gauss(
	w integer, h integer, cx double precision, cy double precision,
	sigma2 double precision DEFAULT 8.0,
	base double precision DEFAULT 0.0,
	amp double precision DEFAULT 1.0
) RETURNS raster AS $$
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(w, h, 0, 0, 1, -1, 0, 0, 0), 1, '64BF', 0, -9999),
		1, 1, 1,
		(SELECT array_agg(row_vals ORDER BY y)
		 FROM (
			SELECT y, array_agg(
				base + amp * exp(-(((x - cx) * (x - cx)) + ((y - cy) * (y - cy))) / sigma2)
				ORDER BY x
			) AS row_vals
			FROM generate_series(0, h - 1) AS y
			CROSS JOIN generate_series(0, w - 1) AS x
			GROUP BY y
		 ) rows)
	);
$$ LANGUAGE sql IMMUTABLE;

-- 1. Exact integer shift (positive X, negative Y) and reversed order
SELECT 'int_shift',
       round(dx::numeric, 6), round(dy::numeric, 6),
       round(score::numeric, 6), overlap_pixels
FROM ST_Correlate(
	_tmp_corr_gauss(20, 20, 10, 10, 6.0, 0.0, 10.0),
	_tmp_corr_gauss(20, 20, 13, 8, 6.0, 5.0, 2.5),
	6
);

SELECT 'int_shift_rev',
       round(dx::numeric, 6), round(dy::numeric, 6),
       round(score::numeric, 6), overlap_pixels
FROM ST_Correlate(
	_tmp_corr_gauss(20, 20, 13, 8, 6.0, 5.0, 2.5),
	_tmp_corr_gauss(20, 20, 10, 10, 6.0, 0.0, 10.0),
	6
);

-- 2. Subpixel shift (~0.5 px in X, 0 in Y)
SELECT 'subpixel',
       abs(dx - 0.5) < 0.08,
       abs(dy) < 1e-6,
       score > 0.99 AND score <= 1.0,
       overlap_pixels
FROM ST_Correlate(
	_tmp_corr_gauss(24, 24, 12.0, 12.0, 8.0),
	_tmp_corr_gauss(24, 24, 12.5, 12.0, 8.0),
	4
);

-- 3. Zero-shift mode (max_shift = 0)
SELECT 'zero_shift',
       dx, dy, round(score::numeric, 6), overlap_pixels
FROM ST_Correlate(
	_tmp_corr_gauss(12, 12, 5.0, 5.0, 4.0),
	_tmp_corr_gauss(12, 12, 5.0, 5.0, 4.0, 10.0, -3.0),
	0
);

-- 4. NODATA and NaN/Inf masking
WITH pair AS (
	SELECT
		ST_SetValue(
			ST_SetValue(
				ST_SetValue(_tmp_corr_gauss(16, 16, 8.0, 8.0, 6.0), 1, 1, 1, -9999),
				1, 2, 1, 'NaN'::double precision
			),
			1, 3, 1, 'Infinity'::double precision
		) AS r1,
		ST_SetValue(
			ST_SetValue(_tmp_corr_gauss(16, 16, 10.0, 9.0, 6.0), 1, 4, 2, -9999),
			1, 5, 2, '-Infinity'::double precision
		) AS r2
)
SELECT 'masked',
       round(dx::numeric, 6), round(dy::numeric, 6),
       round(score::numeric, 6), overlap_pixels
FROM pair, ST_Correlate(r1, r2, 4);

-- 5. Edge-based correlation with ST_EdgeDetect(r, 'Sobel')
WITH edges AS (
	SELECT
		ST_EdgeDetect(_tmp_corr_gauss(24, 24, 11.0, 11.0, 6.0, 0.0, 100.0), 'Sobel') AS e1,
		ST_EdgeDetect(_tmp_corr_gauss(24, 24, 13.0, 10.0, 6.0, 50.0, 100.0), 'Sobel') AS e2
)
SELECT 'sobel_edge',
       round(dx::numeric, 6), round(dy::numeric, 6),
       score > 0.999, overlap_pixels > 0
FROM edges, ST_Correlate(e1, e2, 6);

-- 6. Multi-band selection (band1, band2)
WITH mb AS (
	SELECT
		_tmp_corr_gauss(16, 16, 7.0, 7.0, 5.0) AS r1,
		ST_AddBand(
			ST_AddBand(ST_MakeEmptyRaster(16, 16, 0, 0, 1, -1, 0, 0, 0), 1, '64BF', 0, -9999),
			_tmp_corr_gauss(16, 16, 9.0, 6.0, 5.0), 1
		) AS r2
)
SELECT 'multiband',
       round(dx::numeric, 6), round(dy::numeric, 6),
       round(score::numeric, 6), overlap_pixels
FROM mb, ST_Correlate(r1, r2, 4, 1, 2);

-- 7. Constant, insufficient overlap, empty, and NULL inputs
SELECT 'const', dx IS NULL, dy IS NULL, score IS NULL, overlap_pixels
FROM ST_Correlate(
	ST_AddBand(ST_MakeEmptyRaster(6, 6, 0, 0, 1, -1, 0, 0, 0), 1, '64BF', 0.1, -9999),
	ST_AddBand(ST_MakeEmptyRaster(6, 6, 0, 0, 1, -1, 0, 0, 0), 1, '64BF', 0.1, -9999),
	2
);

SELECT 'tiny', dx IS NULL, dy IS NULL, score IS NULL, overlap_pixels
FROM ST_Correlate(
	_tmp_corr_gauss(2, 1, 0.0, 0.0, 1.0),
	_tmp_corr_gauss(2, 1, 0.0, 0.0, 1.0),
	2
);

SELECT 'empty', dx IS NULL, dy IS NULL, score IS NULL, overlap_pixels
FROM ST_Correlate(
	ST_MakeEmptyRaster(0, 0, 0, 0, 1),
	_tmp_corr_gauss(6, 6, 3.0, 3.0, 2.0),
	2
);

SELECT 'null_rast', dx IS NULL, dy IS NULL, score IS NULL, overlap_pixels
FROM ST_Correlate(
	NULL::raster,
	_tmp_corr_gauss(6, 6, 3.0, 3.0, 2.0),
	2
);

-- 8. Opposite-sign finite 64BF overflow guard (unmasked and masked)
WITH r AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(5, 1, 0, 0, 1, -1, 0, 0, 0), 1, '64BF', 0, NULL),
		1, 1, 1, ARRAY[ARRAY[-1e308::double precision, 0, 0, 0, 1e308::double precision]]
	) AS rast
)
SELECT 'huge_diff_unmasked_0', dx, dy, round(score::numeric, 6), overlap_pixels
FROM r, ST_Correlate(rast, rast, 0)
UNION ALL
SELECT 'huge_diff_unmasked_1', dx, dy, round(score::numeric, 6), overlap_pixels
FROM r, ST_Correlate(rast, rast, 1);

WITH r AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(6, 1, 0, 0, 1, -1, 0, 0, 0), 1, '64BF', -9999, -9999),
		1, 1, 1, ARRAY[ARRAY[-9999::double precision, -1e308::double precision, 0, 0, 0, 1e308::double precision]]
	) AS rast
)
SELECT 'huge_diff_masked_0', dx, dy, round(score::numeric, 6), overlap_pixels
FROM r, ST_Correlate(rast, rast, 0)
UNION ALL
SELECT 'huge_diff_masked_1', dx, dy, round(score::numeric, 6), overlap_pixels
FROM r, ST_Correlate(rast, rast, 1);

-- 9. Error guards
SELECT * FROM ST_Correlate(
	_tmp_corr_gauss(6, 6, 3.0, 3.0, 2.0),
	_tmp_corr_gauss(6, 6, 3.0, 3.0, 2.0),
	-1
);
SELECT * FROM ST_Correlate(
	_tmp_corr_gauss(6, 6, 3.0, 3.0, 2.0),
	_tmp_corr_gauss(6, 6, 3.0, 3.0, 2.0),
	2, 0, 1
);
SELECT * FROM ST_Correlate(
	_tmp_corr_gauss(6, 6, 3.0, 3.0, 2.0),
	_tmp_corr_gauss(6, 6, 3.0, 3.0, 2.0),
	2, 1, 2
);

DROP FUNCTION _tmp_corr_gauss(integer, integer, double precision, double precision, double precision, double precision, double precision);

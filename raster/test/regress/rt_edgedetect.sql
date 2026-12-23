SET client_min_messages TO warning;

-- Sobel basic patterns (flat, vertical, horizontal, dump, band selection, NODATA)
WITH r AS (
	SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 0, -9999),
		1, 1, 1, ARRAY[[1,1,3],[1,1,3],[1,1,3]]::double precision[][]) AS v,
	ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 0, -9999),
		1, 1, 1, ARRAY[[1,1,1],[1,1,1],[3,3,3]]::double precision[][]) AS h,
	ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 7, -9999) AS flat
)
SELECT 'sobel_flat', round(ST_Value(ST_EdgeDetect(flat), 2, 2)::numeric, 6),
       'sobel_vert', round(ST_Value(ST_EdgeDetect(v), 2, 2)::numeric, 6),
       'sobel_horiz', round(ST_Value(ST_EdgeDetect(h, 'Sobel'), 2, 2)::numeric, 6),
       'sobel_dump', ST_DumpValues(ST_EdgeDetect(v)),
       'pixeltype', ST_BandPixelType(ST_EdgeDetect(flat, 'Sobel', ARRAY['pixeltype=8BUI']), 1)
FROM r;

-- Band=2, NULL, empty, missing band
SELECT 'band2', round(ST_Value(ST_EdgeDetect(
	ST_SetValue(ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1), 1, '32BF', 7), '32BF'::text, 0::float8, -9999::float8), 2, 3, 2, 5),
	'Sobel', ARRAY['band=2']), 2, 2)::numeric, 6),
       'null_sobel', ST_EdgeDetect(NULL::raster) IS NULL,
       'null_canny', ST_EdgeDetect(NULL::raster, 'Canny') IS NULL,
       'empty', ST_Width(ST_EdgeDetect(ST_MakeEmptyRaster(0, 0, 0, 0, 1), 'Sobel')),
       'missing_band', ST_Width(ST_EdgeDetect(ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1), 1, '32BF', 1), 'Canny', ARRAY['band=5']));

-- Canny vertical step, diagonal bin, hysteresis chaining vs isolated weak edge
WITH r AS (
	SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 0, -9999),
		1, 1, 1, ARRAY[[1,1,3,3,3],[1,1,3,3,3],[1,1,3,3,3],[1,1,3,3,3],[1,1,3,3,3]]::double precision[][]) AS step,
	ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(6, 6, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 0, -9999),
		1, 1, 1, ARRAY[
			[0,0,0,70,70,70],[0,0,0,60,60,60],[0,0,0,50,50,50],
			[0,0,0,40,40,40],[0,0,0,30,30,30],[0,0,0,30,30,30]
		]::double precision[][]) AS hyst,
	ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(6, 6, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 0, -9999),
		1, 1, 1, ARRAY[
			[0,0,0,0,0,0],[0,0,0,0,0,100],[0,0,0,0,100,100],
			[0,0,0,100,100,100],[0,0,100,100,100,100],[0,100,100,100,100,100]
		]::double precision[][]) AS diag
)
SELECT 'canny_step', ST_DumpValues(ST_EdgeDetect(step, 'Canny', ARRAY['low_threshold=1', 'high_threshold=3'])),
       'canny_hyst', ST_DumpValues(ST_EdgeDetect(hyst, 'Canny', ARRAY['low_threshold=50', 'high_threshold=150'])),
       'canny_diag', (ST_SummaryStats(ST_EdgeDetect(diag, 'Canny', ARRAY['low_threshold=50', 'high_threshold=100']))).sum
FROM r;

-- NODATA preservation, valid 0 vs nodata 0, unsigned caps with NODATA, 1BB error
WITH r AS (
	SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1), 1, '8BUI', 0, 0),
		1, 1, 1, ARRAY[[0,10,100],[10,10,100],[10,10,100]]::double precision[][]) AS b8_nd,
	ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1), 1, '64BF', 0, -9999),
		1, 1, 1, ARRAY[[0,0,2e9],[0,0,2e9],[NULL,0,2e9]]::double precision[][]) AS cap_src,
	ST_SetValue(ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1), 1, '64BF', 24, -9999),
		1, 1, 1, NULL), 1, 2, 2, 'NaN'::float8) AS nf
)
SELECT 'mixed_nodata', ST_Count(ST_EdgeDetect(b8_nd, 'Canny')), ST_Value(ST_EdgeDetect(b8_nd, 'Canny'), 1, 1) IS NULL,
       ST_BandNoDataValue(ST_EdgeDetect(b8_nd, 'Canny', ARRAY['pixeltype=8BUI'])),
       'caps', ST_Value(ST_EdgeDetect(cap_src, 'Sobel', ARRAY['pixeltype=8BUI']), 2, 2),
       ST_BandNoDataValue(ST_EdgeDetect(cap_src, 'Sobel', ARRAY['pixeltype=8BUI'])),
       'nonfinite', ST_DumpValues(ST_EdgeDetect(nf, 'Sobel'))
FROM r;

-- Extreme finite range & scale without false overflow
WITH r AS (
	SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1), 1, '64BF', 0),
		1, 1, 1, ARRAY[[0,0,1e180],[0,0,1e180],[0,0,1e180]]::float8[][]) AS hi,
	ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1), 1, '64BF', 1e308) AS flat_max
)
SELECT 'sobel_1e180', ST_Value(ST_EdgeDetect(hi, 'Sobel', ARRAY['pixeltype=64BF']), 2, 2) = 4e180,
       'flat_1e308', (ST_SummaryStats(ST_EdgeDetect(flat_max, 'Sobel', ARRAY['pixeltype=64BF']))).sum = 0,
       (ST_SummaryStats(ST_EdgeDetect(flat_max, 'Canny'))).sum = 0
FROM r;

-- Error cases
SELECT ST_EdgeDetect(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '32BF', 1), 'Prewitt');
SELECT ST_EdgeDetect(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '32BF', 1), 'Canny', ARRAY['low_threshold=20', 'high_threshold=10']);
SELECT ST_EdgeDetect(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '32BF', 1), 'Sobel', ARRAY['band=0']);
SELECT ST_EdgeDetect(ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1), 1, '8BUI', 10, 0), 1, 1, NULL), 'Canny', ARRAY['pixeltype=1BB']);
SELECT ST_EdgeDetect(ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1), 1, '64BF', 0),
	1, 1, 1, ARRAY[[0,0,1e308],[0,0,1e308],[0,0,1e308]]::float8[][]), 'Sobel', ARRAY['pixeltype=64BF']);

-- Near-NODATA values treated as NODATA by ST_Value must match in ST_EdgeDetect.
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
SELECT 'edge-near-nd', pt,
	ST_Value(r, 1, 2, 2, true) IS NULL AS src_missing,
	ST_Value(ST_EdgeDetect(r), 1, 2, 2, true) IS NULL AS edge_missing
FROM src
ORDER BY pt;

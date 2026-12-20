CREATE TEMP VIEW frames AS
SELECT step, delay, ST_ColorMap(
	ST_AddBand(ST_MakeEmptyRaster(3, 1, 10, 10, 1), 1, '8BUI', value, 0), 1,
	'1 255 0 0 255
	 2 0 0 255 64
	 3 0 255 0 128
	 nv 0 0 0 0', 'EXACT') AS rast
FROM (VALUES (4, 999, 0), (3, 123, 3), (2, 257, 2), (1, 75, 1)) AS t(step, delay, value);

-- Disabled driver check before enabling WEBP
SELECT ST_AsWebP(rast, delay) FROM frames LIMIT 1;

SET postgis.gdal_enabled_drivers = 'WEBP';

-- Compare each ordered ANMF payload with the corresponding still image.
-- Skip the 12-byte RIFF header of each still. Each frame adds an 8-byte
-- chunk header and 16 bytes of offsets, dimensions, duration and flags.
WITH movie AS (
	SELECT ST_AsWebP(rast, delay ORDER BY step) AS animation
	FROM (SELECT * FROM frames UNION ALL SELECT NULL, NULL, NULL) f
), stills AS (
	SELECT step, delay, substring(ST_AsWebP(rast, delay) FROM 13) AS payload
	FROM frames GROUP BY step, delay
), offsets AS (
	SELECT *, (45 + coalesce(sum(length(payload) + 24)
		OVER (ORDER BY step ROWS BETWEEN UNBOUNDED PRECEDING AND 1 PRECEDING), 0))::int AS pos
	FROM stills
)
SELECT step, substring(animation FROM pos FOR 4) = 'ANMF'::bytea,
       encode(substring(animation FROM pos + 20 FOR 4), 'hex') AS delay_and_flags,
       substring(animation FROM pos + 24 FOR length(payload)) = payload
FROM offsets CROSS JOIN movie ORDER BY step;

SELECT 'window', step, encode(substring(
	ST_AsWebP(rast, delay) OVER (ORDER BY step) FROM 9 FOR 8), 'escape')
FROM frames ORDER BY step;
SELECT 'rgb', substring(ST_AsWebP(ST_Band(rast, ARRAY[1,2,3]), 16777215 ORDER BY step)
	FROM 31 FOR 14) = decode('414e494d06000000000000000000', 'hex') FROM frames;
SELECT 'empty', ST_AsWebP(NULL::raster, NULL) IS NULL;
SELECT 'empty_opts', ST_AsWebP(NULL::raster, NULL, ARRAY['LOSSLESS=NO']) IS NULL;

-- Duplicate-frame coalescing (step 2 + step 3 -> 380 ms = 0x7c0100) and overflow guard
WITH dup_frames AS (
	SELECT 1 AS s, 100 AS d, rast FROM frames WHERE step = 1
	UNION ALL SELECT 2, 257, rast FROM frames WHERE step = 2
	UNION ALL SELECT 3, 123, rast FROM frames WHERE step = 2
	UNION ALL SELECT 4, 999, rast FROM frames WHERE step = 4
), anim AS (
	SELECT ST_AsWebP(rast, d ORDER BY s) AS b FROM dup_frames
)
SELECT 'dup_coalesce',
       length(b) < length((SELECT ST_AsWebP(rast, delay ORDER BY step) FROM frames)),
       position(decode('7c0100', 'hex') IN b) > 0
FROM anim;

WITH big_dup AS (
	SELECT 1 AS s, 16777215 AS d, rast FROM frames WHERE step = 1
	UNION ALL SELECT 2, 1, rast FROM frames WHERE step = 1
)
SELECT 'dup_overflow', length(ST_AsWebP(rast, d ORDER BY s)) > 100 FROM big_dup;

-- Temporal delta optimization + lossy options on noisy static background
WITH e AS (SELECT ST_MakeEmptyRaster(48, 48, 0, 48, 1) AS g),
bg AS (
	SELECT ST_AddBand(
		ST_MapAlgebra(ST_AddBand(g, 1, '8BUI', 0), 1, '8BUI', 'round(127.0 + 100.0 * sin([rast.x]*0.27 + [rast.y]*0.19))'),
		ARRAY[
			ST_MapAlgebra(ST_AddBand(g, 1, '8BUI', 0), 1, '8BUI', 'round(127.0 + 100.0 * cos([rast.x]*0.21 - [rast.y]*0.31))'),
			ST_MapAlgebra(ST_AddBand(g, 1, '8BUI', 0), 1, '8BUI', 'round(127.0 + 100.0 * sin([rast.x]*0.37 + [rast.y]*0.13))')
		]
	) AS r FROM e
), anim AS (
	SELECT s, 100 AS d,
	       ST_SetValues(ST_SetValues(ST_SetValues(r,
		   1, 6 + s*5, 10, ARRAY[[255,255,255,255],[255,255,255,255],[255,255,255,255],[255,255,255,255]]::float8[][]),
		   2, 6 + s*5, 10, ARRAY[[30,30,30,30],[30,30,30,30],[30,30,30,30],[30,30,30,30]]::float8[][]),
		   3, 6 + s*5, 10, ARRAY[[30,30,30,30],[30,30,30,30],[30,30,30,30],[30,30,30,30]]::float8[][]) AS rast
	FROM bg, generate_series(0, 4) AS s
), cmp AS (
	SELECT sum(length(ST_AsGDALRaster(rast, 'WEBP', ARRAY['LOSSLESS=YES']))) AS naive_bytes,
	       length(ST_AsWebP(rast, d ORDER BY s)) AS opt_bytes,
	       length(ST_AsWebP(rast, d, ARRAY['LOSSLESS=NO', 'QUALITY=75'] ORDER BY s)) AS lossy_bytes
	FROM anim
)
SELECT 'delta_opt', opt_bytes * 2 < naive_bytes, lossy_bytes < opt_bytes FROM cmp;

SELECT ST_AsWebP(rast, NULL) FROM frames;
SELECT ST_AsWebP(rast, 0) FROM frames;
SELECT ST_AsWebP(rast, 16777216) FROM frames;
SELECT ST_AsWebP(rast, 16777215) FROM frames CROSS JOIN generate_series(1,33);
SELECT ST_AsWebP(ST_Band(rast, 1), delay) FROM frames;
SELECT ST_AsWebP(ST_AddBand(rast, 1, '16BUI', 0, NULL), delay) FROM
	(SELECT ST_Band(rast, ARRAY[1,2]) AS rast, delay FROM frames) f;
SELECT ST_AsWebP(CASE WHEN step = 1 THEN ST_Band(rast, ARRAY[1, 2, 3]) ELSE rast END, delay ORDER BY step) FROM frames;
SELECT ST_AsWebP(ST_SetUpperLeft(rast, step, 0), delay) FROM frames;
SELECT ST_AsWebP(ST_SetSRID(rast, step), delay) FROM frames;
SELECT ST_AsWebP(ST_Resize(rast, step, 1), delay) FROM frames;
SELECT ST_AsWebP(ST_MakeEmptyRaster(0, 0, 0, 0, 1), 100);
SELECT ST_AsWebP(ST_MakeEmptyRaster(16384, 1, 0, 0, 1), 100);
SELECT ST_AsWebP(rast, delay, CASE WHEN step = 1 THEN ARRAY['LOSSLESS=YES'] ELSE ARRAY['LOSSLESS=NO'] END ORDER BY step) FROM frames;
DROP VIEW frames;

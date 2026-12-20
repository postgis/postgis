CREATE TEMP VIEW frames AS
SELECT step, delay, ST_ColorMap(
	ST_AddBand(ST_MakeEmptyRaster(3, 1, 10, 10, 1), 1, '8BUI', value, 0), 1,
	'1 255 0 0 255
	 2 0 0 255 64
	 nv 0 0 0 0', 'EXACT') AS rast
FROM (VALUES (4, 999, 0), (3, 123, 2), (2, 257, 2), (1, 75, 1)) AS t(step, delay, value);

-- Disabled driver check before enabling PNG
SELECT ST_AsAPNG(rast, delay) FROM frames LIMIT 1;

SET postgis.gdal_enabled_drivers = 'PNG';

-- Multi-frame APNG: check PNG signature, IHDR, acTL, fcTL delays, fdAT payloads, IEND
WITH movie AS (
	SELECT ST_AsAPNG(rast, delay ORDER BY step) AS animation
	FROM (SELECT * FROM frames UNION ALL SELECT NULL, NULL, NULL) f
), chunks AS (
	SELECT
		substring(animation FROM 1 FOR 8) = decode('89504e470d0a1a0a', 'hex') AS has_sig,
		encode(substring(animation FROM 13 FOR 4), 'escape') AS first_chunk,
		position('acTL'::bytea IN animation) AS actl_pos,
		position('fcTL'::bytea IN animation) AS fctl_pos,
		position('IDAT'::bytea IN animation) AS idat_pos,
		position('fdAT'::bytea IN animation) AS fdat_pos,
		substring(animation FROM length(animation) - 11 FOR 12) = decode('0000000049454e44ae426082', 'hex') AS has_iend,
		encode(substring(animation FROM position('acTL'::bytea IN animation) + 4 FOR 8), 'hex') AS actl_data
	FROM movie
)
SELECT 'header', has_sig, first_chunk, actl_pos > 8, fctl_pos > actl_pos,
       idat_pos > fctl_pos, fdat_pos > idat_pos, has_iend, actl_data
FROM chunks;

-- Check frame 0 fcTL and IDAT match still PNG, and subsequent fcTL delays + fdAT payloads
WITH RECURSIVE parse(pos, idx, animation) AS (
	SELECT 9, 0, ST_AsAPNG(rast, delay ORDER BY step)
	FROM frames
	UNION ALL
	SELECT pos + 12 + (
		(get_byte(animation, pos - 1) << 24) |
		(get_byte(animation, pos) << 16) |
		(get_byte(animation, pos + 1) << 8) |
		get_byte(animation, pos + 2)
	), idx + 1, animation
	FROM parse
	WHERE pos + 11 <= length(animation)
	  AND encode(substring(animation FROM pos + 4 FOR 4), 'escape') <> 'IEND'
), chunks AS (
	SELECT idx,
	       encode(substring(animation FROM pos + 4 FOR 4), 'escape') AS tag,
	       substring(animation FROM pos + 8 FOR (
		(get_byte(animation, pos - 1) << 24) |
		(get_byte(animation, pos) << 16) |
		(get_byte(animation, pos + 1) << 8) |
		get_byte(animation, pos + 2)
	       )) AS payload
	FROM parse
	WHERE pos + 11 <= length(animation)
)
SELECT 'chunk', idx, tag,
       CASE
           WHEN tag = 'fcTL' THEN encode(substring(payload FROM 1 FOR 4) || substring(payload FROM 21 FOR 6), 'hex')
           WHEN tag = 'acTL' THEN encode(payload, 'hex')
           WHEN tag = 'IHDR' THEN length(payload)::text
           ELSE (length(payload) > 0)::text
       END
FROM chunks
WHERE tag IN ('IHDR', 'acTL', 'fcTL', 'IDAT', 'fdAT', 'IEND')
ORDER BY idx;

-- Compare frame 0 IDAT and frames 1..3 fdAT payloads against still ST_AsPNG IDAT payloads
WITH RECURSIVE parse_apng(pos, idx, animation) AS (
	SELECT 9, 0, ST_AsAPNG(rast, delay ORDER BY step)
	FROM frames
	UNION ALL
	SELECT pos + 12 + (
		(get_byte(animation, pos - 1) << 24) |
		(get_byte(animation, pos) << 16) |
		(get_byte(animation, pos + 1) << 8) |
		get_byte(animation, pos + 2)
	), idx + 1, animation
	FROM parse_apng
	WHERE pos + 11 <= length(animation)
	  AND encode(substring(animation FROM pos + 4 FOR 4), 'escape') <> 'IEND'
), apng_frames AS (
	SELECT row_number() OVER (ORDER BY idx) AS step,
	       encode(substring(animation FROM pos + 4 FOR 4), 'escape') AS tag,
	       CASE
	           WHEN encode(substring(animation FROM pos + 4 FOR 4), 'escape') = 'fdAT'
	           THEN substring(animation FROM pos + 12 FOR (
			(get_byte(animation, pos - 1) << 24) |
			(get_byte(animation, pos) << 16) |
			(get_byte(animation, pos + 1) << 8) |
			get_byte(animation, pos + 2)
	           ) - 4)
	           ELSE substring(animation FROM pos + 8 FOR (
			(get_byte(animation, pos - 1) << 24) |
			(get_byte(animation, pos) << 16) |
			(get_byte(animation, pos + 1) << 8) |
			get_byte(animation, pos + 2)
	           ))
	       END AS idat_data
	FROM parse_apng
	WHERE pos + 11 <= length(animation)
	  AND encode(substring(animation FROM pos + 4 FOR 4), 'escape') IN ('IDAT', 'fdAT')
), still_pngs AS (
	SELECT step, ST_AsPNG(rast) AS png FROM frames
), still_idat AS (
	SELECT step,
	       substring(png FROM position('IDAT'::bytea IN png) + 4 FOR (
			(get_byte(png, position('IDAT'::bytea IN png) - 5) << 24) |
			(get_byte(png, position('IDAT'::bytea IN png) - 4) << 16) |
			(get_byte(png, position('IDAT'::bytea IN png) - 3) << 8) |
			get_byte(png, position('IDAT'::bytea IN png) - 2)
	       )) AS idat_data
	FROM still_pngs
)
SELECT 'payload', a.step, a.tag, a.idat_data = s.idat_data
FROM apng_frames a JOIN still_idat s USING (step)
ORDER BY a.step;

-- Window single-frame PNG vs multi-frame APNG
SELECT 'window', step,
       position('acTL'::bytea IN ST_AsAPNG(rast, delay) OVER (ORDER BY step)) > 0 AS is_apng,
       CASE WHEN step = 1
            THEN (ST_AsAPNG(rast, delay) OVER (ORDER BY step)) = ST_AsPNG(rast)
            ELSE true
       END AS matches_still
FROM frames ORDER BY step;

-- Band variants: 1 band 8BUI, 2 bands 8BUI, 3 bands 8BUI, 1 band 16BUI, 4 bands 16BUI
SELECT '1b_8bui', position('acTL'::bytea IN ST_AsAPNG(ST_Band(rast, 1), delay ORDER BY step)) > 0 FROM frames;
SELECT '2b_8bui', position('acTL'::bytea IN ST_AsAPNG(ST_Band(rast, ARRAY[1, 4]), delay ORDER BY step)) > 0 FROM frames;
SELECT '3b_8bui', position('acTL'::bytea IN ST_AsAPNG(ST_Band(rast, ARRAY[1, 2, 3]), delay ORDER BY step)) > 0 FROM frames;
SELECT '1b_16bui', position('acTL'::bytea IN ST_AsAPNG(
	ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '16BUI', step * 1000, NULL), delay ORDER BY step)) > 0
FROM frames;
SELECT '4b_16bui', position('acTL'::bytea IN ST_AsAPNG(
	ST_AddBand(ST_AddBand(ST_AddBand(ST_AddBand(
		ST_MakeEmptyRaster(2, 2, 0, 0, 1),
		1, '16BUI', step * 100, NULL),
		2, '16BUI', step * 200, NULL),
		3, '16BUI', step * 300, NULL),
		4, '16BUI', 65535, NULL), delay ORDER BY step)) > 0
FROM frames;

-- Delay gcd reduction for 65536 ms -> 8192/125 (0x2000 / 0x007d)
SELECT 'delay_65536', encode(substring(
	ST_AsAPNG(rast, 65536 ORDER BY step)
	FROM position('fcTL'::bytea IN ST_AsAPNG(rast, 65536 ORDER BY step)) + 24 FOR 4), 'hex')
FROM frames;

-- Empty input
SELECT 'empty', ST_AsAPNG(NULL::raster, NULL) IS NULL;

-- Error cases
SELECT ST_AsAPNG(rast, NULL) FROM frames;
SELECT ST_AsAPNG(rast, 0) FROM frames;
SELECT ST_AsAPNG(rast, 65537) FROM frames;
SELECT ST_AsAPNG(ST_MakeEmptyRaster(0, 0, 0, 0, 1), 100);
SELECT ST_AsAPNG(ST_AddBand(rast, 1, '8BUI', 0, NULL), delay) FROM frames;
SELECT ST_AsAPNG(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '8BSI', 1, NULL), 100);
SELECT ST_AsAPNG(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '32BF', 1.5, NULL), 100);
SELECT ST_AsAPNG(CASE WHEN step = 1 THEN ST_Band(rast, ARRAY[1, 2, 3]) ELSE rast END, delay ORDER BY step) FROM frames;
SELECT ST_AsAPNG(
	ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), CASE WHEN step = 1 THEN '8BUI' ELSE '16BUI' END, 1, NULL),
	delay ORDER BY step) FROM frames;
SELECT ST_AsAPNG(ST_SetUpperLeft(rast, step, 0), delay) FROM frames;
SELECT ST_AsAPNG(ST_SetSRID(rast, step), delay) FROM frames;
SELECT ST_AsAPNG(ST_Resize(rast, step, 1), delay) FROM frames;

DROP VIEW frames;

SET client_min_messages = NOTICE;
DROP TABLE IF EXISTS raster_grayscale_out;
CREATE TABLE raster_grayscale_out (
	testid integer,
	rid integer,
	rast raster
);
DROP TABLE IF EXISTS raster_grayscale_in;
CREATE TABLE raster_grayscale_in (
	rid integer,
	rast raster
);

INSERT INTO raster_grayscale_in
SELECT
	1 AS rid,
	ST_SetValues(
		ST_AddBand(
			ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0),
			1, '8BUI', 0, NULL
		),
		1, 1, 1, ARRAY[
			[ 0, 128],
			[ 254, 255]
		]::double precision[]
	) AS rast
UNION ALL
SELECT
	2 AS rid,
	ST_SetValues(
		ST_AddBand(
			ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0),
			1, '8BSI', 0, NULL
		),
		1, 1, 1, ARRAY[
			[ -128, 0],
			[ 126, 127]
		]::double precision[]
	) AS rast
UNION ALL
SELECT
	3 AS rid,
	ST_SetValues(
		ST_AddBand(
			ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0),
			1, '16BUI', 0, 0
		),
		1, 1, 1, ARRAY[
			[ 0, 32768],
			[ 65534, 65535]
		]::double precision[]
	) AS rast
UNION ALL
SELECT
	4 AS rid,
	ST_SetValues(
		ST_AddBand(
			ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0),
			1, '16BSI', 0, -32768
		),
		1, 1, 1, ARRAY[
			[ -32768, -32767],
			[ 32766, 32767]
		]::double precision[]
	) AS rast
UNION ALL
SELECT
	5 AS rid,
	ST_SetValues(
		ST_AddBand(
			ST_MakeEmptyRaster(2, 3, 0, 0, 1, -1, 0, 0, 0),
			1, '16BSI', 0, NULL
		),
		1, 1, 1, ARRAY[
			[ -32768, -32767],
			[ 0, 0],
			[ 32766, 32767]
		]::double precision[]
	) AS rast
;

INSERT INTO raster_grayscale_out
SELECT
	1,
	rid,
	ST_Grayscale(
		rast,
		1,
		1,
		1
	)
FROM raster_grayscale_in
UNION ALL
SELECT
	2,
	rid,
	ST_Grayscale(
		ARRAY[
			ROW(rast, 1)::rastbandarg,
			ROW(rast, 1)::rastbandarg,
			ROW(rast, 1)::rastbandarg
		]::rastbandarg[]
	)
FROM raster_grayscale_in
UNION ALL
SELECT
	3,
	rid,
	ST_Grayscale(
		ARRAY[
			ROW(rast, 1)::rastbandarg,
			ROW(rast, 1)::rastbandarg,
			ROW(rast, 1)::rastbandarg,
			ROW(rast, 1)::rastbandarg
		]::rastbandarg[]
	)
FROM raster_grayscale_in
ORDER BY rid
;

SELECT
	testid,
	rid,
	(ST_DumpValues(rast)).*
FROM raster_grayscale_out
ORDER BY 1, 2, nband;

-- #2807: ST_Grayscale is implemented through ST_MapAlgebra. Source rasters 1,
-- 2, and 5 have no NODATA value, so zero-valued pixels in the dump above are
-- real pixel values. Source rasters 3 and 4 have explicit NODATA values, so
-- their matching output pixels remain NULL.
SELECT
	'#2807.grayscale',
	testid,
	rid,
	(ST_BandMetadata(rast, 1)).nodatavalue
FROM raster_grayscale_out
WHERE rid IN (1, 3, 5)
ORDER BY testid, rid;

-- The first RGB band controls generic n-raster MapAlgebra output metadata.
-- ST_Grayscale still needs to preserve NODATA from later RGB bands when the
-- first band has no NODATA value.
WITH mixed AS (
	SELECT ST_Grayscale(ARRAY[
		ROW(red.rast, 1)::rastbandarg,
		ROW(green.rast, 1)::rastbandarg,
		ROW(blue.rast, 1)::rastbandarg
	]::rastbandarg[]) AS rast
	FROM raster_grayscale_in red
	CROSS JOIN raster_grayscale_in green
	CROSS JOIN raster_grayscale_in blue
	WHERE red.rid = 1
	AND green.rid = 3
	AND blue.rid = 3
)
SELECT
	'#2807.grayscale.mixed',
	(ST_BandMetadata(rast, 1)).nodatavalue,
	(ST_DumpValues(rast)).valarray
FROM mixed;

-- One-row colour channels let us vary just the alignment, pixel type or
-- NODATA value. NODATA is not part of a channel's range of valid colours.
CREATE FUNCTION pg_temp.channel(vals float8[], nd float8 DEFAULT NULL,
                                x integer DEFAULT 0, pixeltype text DEFAULT '8BUI')
RETURNS raster LANGUAGE sql AS $$
    SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(array_length(vals, 1), 1, x, 0, 1),
                                    1, pixeltype, 0, nd), 1, 1, 1, ARRAY[vals])
$$;

SET client_min_messages TO warning;
WITH src AS (
    SELECT pg_temp.channel(ARRAY[255]) AS white,
           pg_temp.channel(ARRAY[0], x => 1) AS black_right,
           pg_temp.channel(ARRAY[0,255], 0) AS masked,
           pg_temp.channel(ARRAY[255,0]) AS wide,
           pg_temp.channel(ARRAY[0,100,200], 0) AS subrange,
           pg_temp.channel(ARRAY[10,255], 255) AS white_missing
), gray AS (
    SELECT ord, test, ST_Grayscale(ARRAY[ROW(red, band), ROW(green, band), ROW(blue, band)]::rastbandarg[],
                                   extent) AS r
    FROM src CROSS JOIN LATERAL (VALUES
        (1, '8bui-nodata', masked, masked, masked, 1, 'INTERSECTION'),
        (2, 'union-gap', white, black_right, black_right, 1, 'UNION'),
        (3, 'union-coextensive-white', white, white, white, 1, 'UNION'),
        (4, 'first-covered-white', white, wide, wide, 1, 'FIRST'),
        (5, 'first-gap-white', pg_temp.channel(ARRAY[255,255]), white, white, 1, 'FIRST'),
        (6, '8bui-subrange-nodata', subrange, subrange, subrange, 1, 'INTERSECTION'),
        (7, '8bui-nodata-255', white_missing, white_missing, white_missing, 1, 'INTERSECTION'),
        (8, 'null-extenttype', pg_temp.channel(ARRAY[255,42]), white, white, 1, NULL),
        (9, 'null-nband', masked, masked, masked, NULL, 'INTERSECTION'),
        (10, 'null-rast-intersection', white, NULL, white, 1, 'INTERSECTION'),
        -- Reserve 255 only after computing luminance from the full channel range.
        (11, 'preserve-luminance', pg_temp.channel(ARRAY[255], 1), white,
             pg_temp.channel(ARRAY[0]), 1, 'INTERSECTION'),
        (12, 'preserve-reclassified-luminance',
             pg_temp.channel(ARRAY[0,10,1000], 0, pixeltype => '16BUI'),
             pg_temp.channel(ARRAY[0,0,1000], pixeltype => '16BUI'),
             pg_temp.channel(ARRAY[0,0,0]), 1, 'INTERSECTION')
    ) AS cases(ord, test, red, green, blue, band, extent)
)
SELECT '#2807.grayscale.' || test, ST_BandNoDataValue(r), ST_DumpValues(r, 1)
FROM gray ORDER BY ord;

-- Decimal cell edges need not coincide in floating-point world coordinates.
WITH src AS (
    SELECT ST_AddBand(ST_MakeEmptyRaster(6,1,0.3,0,0.1),1,'8BUI',255,NULL) AS small,
           ST_AddBand(ST_MakeEmptyRaster(9,1,0,0,0.1),1,'8BUI',255,NULL) AS large
), gray AS (
    SELECT ord, ST_Grayscale(ARRAY[ROW(red,1),ROW(green,1),ROW(blue,1)]::rastbandarg[], extent) AS r
    FROM src CROSS JOIN LATERAL (VALUES
        (1, small, large, large, 'FIRST'),
        (2, large, small, large, 'SECOND'),
        (3, large, large, small, 'LAST'),
        (4, large, small, small, E' \tfirst '),
        (5, small, large, large, ' union ')
    ) AS cases(ord, red, green, blue, extent)
)
SELECT 'grid', ord, ST_BandNoDataValue(r), ST_DumpValues(r,1) FROM gray ORDER BY ord;

WITH gray AS (
    SELECT lb, ST_Grayscale(array_fill(ROW(pg_temp.channel(ARRAY[255]),1)::rastbandarg,
                                        ARRAY[3], ARRAY[lb])) AS r
    FROM generate_series(-1,2) lb
)
SELECT 'array bound', lb, ST_BandNoDataValue(r), ST_DumpValues(r,1) FROM gray ORDER BY lb;
-- Distinct finite endpoints must use the full range at any magnitude.
SET extra_float_digits = -3;
WITH channels AS (
    SELECT ord, ST_Grayscale(array_fill(ROW(pg_temp.channel(vals, nd, pixeltype => pixeltype),1)::rastbandarg,
                                        ARRAY[3])) AS r
    FROM (VALUES
        (1, ARRAY[0,1e-6,2e-6,4e-6]::float8[], 0::float8, '64BF'),
        (2, ARRAY[1e-8,2e-8,4e-8]::float8[], NULL::float8, '64BF'),
        (3, ARRAY[-4e-8,-3e-8,-1e-8]::float8[], NULL::float8, '64BF'),
        (4, ARRAY[-9999,1e-8,2e-8,4e-8]::float8[], -9999::float8, '32BF'),
        (5, ARRAY[1.00000001,1.00000002,1.00000004]::float8[], NULL::float8, '64BF'),
        (6, ARRAY[1e306,2e306,4e306]::float8[], NULL::float8, '64BF'),
        (7, ARRAY[-1.6e308,0,1.6e308]::float8[], NULL::float8, '64BF'),
        (8, ARRAY[1e-8,1e-8,1e-8]::float8[], NULL::float8, '64BF'),
        -- DBL_MAX + minimum can round to the maximum even though the span overflows.
        (9, ARRAY[-2.9937604643020797e292,1e308,1.7976931348623155e308]::float8[], NULL::float8, '64BF'),
        (10, ARRAY[-2.9937604643020797e292,1e308,1.7976931348623153e308]::float8[], NULL::float8, '64BF'),
        (11, ARRAY[-2.9937604643020797e292,1e308,1.7976931348623157e308]::float8[], NULL::float8, '64BF'),
        (12, ARRAY[-9999,-2.9937604643020797e292,1e308,1.7976931348623155e308]::float8[], -9999::float8, '64BF')
    ) AS cases(ord, vals, nd, pixeltype)
)
SELECT 'float range', ord, ST_BandNoDataValue(r), ST_DumpValues(r, 1)
FROM channels ORDER BY ord;
RESET extra_float_digits;

-- A non-finite channel cannot erase the finite range or become valid black.
WITH channels AS (
    SELECT ord, pg_temp.channel(vals, nd, pixeltype => typ) AS r,
           pg_temp.channel(neighbor, nd, pixeltype => typ) AS g
    FROM (VALUES
        (1, ARRAY['NaN'::float8,1,2,4,-9999], ARRAY[-9999,1,2,4,-9999]::float8[], -9999::float8, '32BF'),
        (2, ARRAY['NaN'::float8,1,2,4,-9999], ARRAY[-9999,1,2,4,-9999]::float8[], -9999::float8, '64BF'),
        (3, ARRAY['Infinity'::float8,1,2,4,-9999], ARRAY[-9999,1,2,4,-9999]::float8[], -9999::float8, '64BF'),
        (4, ARRAY['-Infinity'::float8,1,2,4,-9999], ARRAY[-9999,1,2,4,-9999]::float8[], -9999::float8, '64BF'),
        (5, ARRAY[1,2,4,'NaN'::float8], ARRAY[1,2,4,4]::float8[], NULL::float8, '32BF'),
        (6, ARRAY['Infinity'::float8,'NaN'::float8,'-Infinity'::float8], ARRAY[1,2,4]::float8[], NULL::float8, '64BF')
    ) AS cases(ord, vals, neighbor, nd, typ)
), gray AS (
    SELECT ord, ST_Grayscale(ARRAY[ROW(r,1),ROW(g,1),ROW(g,1)]::rastbandarg[]) AS a,
           ST_Grayscale(ST_AddBand(ST_AddBand(r,g),g)) AS b
    FROM channels
)
SELECT 'non-finite channel', ord, ST_BandNoDataValue(a), ST_DumpValues(a,1), ST_AsWKB(a) = ST_AsWKB(b)
FROM gray ORDER BY ord;

-- Cropping can remove the only non-finite sample without changing the range.
WITH channels AS (
    SELECT typ, pg_temp.channel(ARRAY[1,2,4,'NaN'::float8], pixeltype => typ) AS wide,
           pg_temp.channel(ARRAY[0,85,255]) AS narrow
    FROM (VALUES ('32BF'), ('64BF')) AS types(typ)
), gray AS (
    SELECT typ, ord, extent,
           ST_Grayscale(ARRAY[ROW(r,1),ROW(g,1),ROW(narrow,1)]::rastbandarg[], extent) AS a,
           ST_Grayscale(ST_AddBand(ST_AddBand(wide,wide),wide), extenttype => extent) AS b,
           ST_Grayscale(array_fill(ROW(wide,1)::rastbandarg, ARRAY[3]), extent) AS c
    FROM channels CROSS JOIN LATERAL (VALUES
        (1, 'INTERSECTION', wide, narrow),
        (2, 'FIRST', narrow, wide),
        (3, 'SECOND', wide, narrow),
        (4, 'LAST', wide, narrow),
        (5, 'UNION', wide, narrow)
    ) AS cases(ord, extent, r, g)
)
SELECT 'non-finite extent', typ, extent, ST_BandNoDataValue(a), ST_DumpValues(a,1),
       ST_BandNoDataValue(b), ST_DumpValues(b,1), ST_AsWKB(b) = ST_AsWKB(c)
FROM gray ORDER BY typ, ord;

SET client_min_messages TO notice;

-- error because of insufficient bands
BEGIN;
SELECT
	ST_Grayscale(
		ARRAY[
			ROW(rast, 1)::rastbandarg
		]::rastbandarg[]
	)
FROM raster_grayscale_in
ORDER BY rid
LIMIT 1;
ROLLBACK;

-- error because of no band at index
BEGIN;
SELECT
	ST_Grayscale(rast)
FROM raster_grayscale_in
ORDER BY rid
LIMIT 1;
ROLLBACK;

-- error because of no band at index
BEGIN;
SELECT
	ST_Grayscale(
		ARRAY[
			ROW(rast, 1)::rastbandarg,
			ROW(rast, 2)::rastbandarg,
			ROW(rast, 1)::rastbandarg
		]::rastbandarg[]
	)
FROM raster_grayscale_in
ORDER BY rid
LIMIT 1;
ROLLBACK;

DROP TABLE IF EXISTS raster_grayscale_in;
DROP TABLE IF EXISTS raster_grayscale_out;

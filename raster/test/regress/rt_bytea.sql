-----------------------------------------------------------------------
--
-- Copyright (c) 2009 Mateusz Loskot <mateusz@loskot.net>
--
-- This program is free software; you can redistribute it and/or
-- modify it under the terms of the GNU General Public License
-- as published by the Free Software Foundation; either version 2
-- of the License, or (at your option) any later version.
--
-- This program is distributed in the hope that it will be useful,
-- but WITHOUT ANY WARRANTY; without even the implied warranty of
-- MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
-- GNU General Public License for more details.
--
-- You should have received a copy of the GNU General Public License
-- along with this program; if not, write to the Free Software Foundation,
-- Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
-----------------------------------------------------------------------

CREATE TABLE rt_bytea_test (
        id numeric,
        name text,
        rast raster
    );

INSERT INTO rt_bytea_test
VALUES ( 0, '10x20, ip:0.5,0.5 scale:2,3 skew:0,0 srid:10 width:10 height:20',
(
'01' -- little endian (uint8 ndr)
||
'0000' -- version (uint16 0)
||
'0000' -- nBands (uint16 0)
||
'0000000000000040' -- scaleX (float64 2)
||
'0000000000000840' -- scaleY (float64 3)
||
'000000000000E03F' -- ipX (float64 0.5)
||
'000000000000E03F' -- ipY (float64 0.5)
||
'0000000000000000' -- skewX (float64 0)
||
'0000000000000000' -- skewY (float64 0)
||
'0A000000' -- SRID (int32 10)
||
'0A00' -- width (uint16 10)
||
'1400' -- height (uint16 20)
)::raster
);

INSERT INTO rt_bytea_test
VALUES ( 1, '1x1, ip:2.5,2.5 scale:5,5 skew:0,0, srid:1, width:1, height:1',
(
'01' -- little endian (uint8 ndr)
||
'0000' -- version (uint16 0)
||
'0000' -- nBands (uint16 0)
||
'0000000000001440' -- scaleX (float64 5)
||
'0000000000001440' -- scaleY (float64 5)
||
'0000000000000440' -- ipX (float64 2.5)
||
'0000000000000440' -- ipY (float64 2.5)
||
'0000000000000000' -- skewX (float64 0)
||
'0000000000000000' -- skewY (float64 0)
||
'0C000000' -- SRID (int32 12)
||
'0100' -- width (uint16 1)
||
'0100' -- height (uint16 1)
)::raster
);

INSERT INTO rt_bytea_test
VALUES ( 2, '1x1, ip:7.5,2.5 scale:5,5 skew:0,0, srid:0, width:1, height:1',
(
'01' -- little endian (uint8 ndr)
||
'0000' -- version (uint16 0)
||
'0000' -- nBands (uint16 0)
||
'0000000000001440' -- scaleX (float64 5)
||
'0000000000001440' -- scaleY (float64 5)
||
'0000000000001E40' -- ipX (float64 2.5)
||
'0000000000000440' -- ipY (float64 2.5)
||
'0000000000000000' -- skewX (float64 0)
||
'0000000000000000' -- skewY (float64 0)
||
'00000000' -- SRID (int32 0)
||
'0100' -- width (uint16 1)
||
'0100' -- height (uint16 1)
)::raster
);

INSERT INTO rt_bytea_test
VALUES ( 3, '1x1, ip:7.5,2.5 scale:5,5 skew:0,0, srid:-1, width:1, height:1',
(
'01' -- little endian (uint8 ndr)
||
'0000' -- version (uint16 0)
||
'0000' -- nBands (uint16 0)
||
'0000000000001440' -- scaleX (float64 5)
||
'0000000000001440' -- scaleY (float64 5)
||
'0000000000001E40' -- ipX (float64 2.5)
||
'0000000000000440' -- ipY (float64 2.5)
||
'0000000000000000' -- skewX (float64 0)
||
'0000000000000000' -- skewY (float64 0)
||
'FFFFFFFF' -- SRID (int32 -1)
||
'0100' -- width (uint16 1)
||
'0100' -- height (uint16 1)
)::raster
);

INSERT INTO rt_bytea_test
VALUES ( 4, 'NULL raster', NULL );

INSERT INTO rt_bytea_test
VALUES ( 5, '0x0 empty raster, srid:4326',
	ST_MakeEmptyRaster(0, 0, 0, 0, 1, -1, 0, 0, 4326)
);

INSERT INTO rt_bytea_test
VALUES ( 6, '2x2 multi-band raster with nodata, srid:4326',
	ST_SetValue(
		ST_AddBand(
			ST_AddBand(
				ST_MakeEmptyRaster(2, 2, 10, 20, 1, -1, 0, 0, 4326),
				'8BUI'::text, 7, 0
			),
			'16BSI'::text, -3, -999
		),
		1, 1, 2, 42
	)
);

INSERT INTO rt_bytea_test
VALUES ( 7, '2x2 out-db raster, band 256, srid:4326',
	ST_RastFromWKB(decode(
		'01' || '0000' || '0100' ||
		'000000000000F03F' || '000000000000F0BF' ||
		'0000000000000000' || '0000000000000000' ||
		'0000000000000000' || '0000000000000000' ||
		'E6100000' || '0200' || '0200' ||
		-- Out-db band numbers are zero-based in WKB; 255 represents GDAL band 256.
		'C4' || '00' || 'FF' || encode('/tmp/rt_bytea_outdb.tif'::bytea, 'hex') || '00',
		'hex'
	))
);

-- A zero-width or zero-height in-db band ends after its NoData value.
INSERT INTO rt_bytea_test VALUES
	(8, '0x0 with one band',
	 ST_AddBand(ST_MakeEmptyRaster(0, 0, 0, 0, 1, -1, 0, 0, 4326), '8BUI'::text, 1, 0)),
	(9, '0x5 without NoData',
	 ST_AddBand(ST_MakeEmptyRaster(0, 5, 0, 0, 1), '1BB'::text, 1, NULL)),
	(10, '9x0 with two bands',
	 ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(9, 0, 0, 0, 1), '16BSI'::text, 1, -999),
	            '64BF'::text, 2, -3.5));

-----------------------------------------------------------------------
--- Test HEX
-----------------------------------------------------------------------

SELECT
	id,
    name
FROM rt_bytea_test
WHERE
    encode(bytea(rast), 'hex') != encode(rast::bytea, 'hex')
    ;

-----------------------------------------------------------------------
--- Test Base64
-----------------------------------------------------------------------

SELECT
	id,
    name
FROM rt_bytea_test
WHERE
    encode(bytea(rast), 'base64') != encode(rast::bytea, 'base64')
    ;

-----------------------------------------------------------------------
--- Test Binary
-----------------------------------------------------------------------

SELECT
	id,
    name
FROM rt_bytea_test
WHERE
    encode(st_asbinary(rast), 'base64') != encode(rast::bytea, 'base64')
    ;

-----------------------------------------------------------------------
--- Test PostgreSQL binary send/receive hooks
-----------------------------------------------------------------------

SELECT
	typreceive::regproc,
	typsend::regproc
FROM pg_type
WHERE oid = 'raster'::regtype;

SELECT raster_send(NULL::raster) IS NULL;

SELECT
	id,
    name
FROM rt_bytea_test
WHERE
    encode(raster_send(rast), 'base64') != encode(rast::bytea, 'base64')
    ;

COPY (SELECT id, rast FROM rt_bytea_test ORDER BY id) TO :tmpfile WITH (FORMAT binary);

CREATE TEMP TABLE rt_bytea_binary_copy (
        id numeric,
        rast raster
    );

COPY rt_bytea_binary_copy FROM :tmpfile WITH (FORMAT binary);

SELECT
	count(*) AS total_rasters,
	count(*) FILTER (WHERE copy_rasters.rast::bytea IS DISTINCT FROM source_rasters.rast::bytea) AS mismatched_rasters
FROM rt_bytea_binary_copy copy_rasters
JOIN rt_bytea_test source_rasters USING (id);

SELECT
	metadata.path, metadata.isoutdb, metadata.outdbbandnum, metadata.nodatavalue
FROM rt_bytea_binary_copy
CROSS JOIN LATERAL ST_BandMetaData(rast, 1) AS metadata
WHERE id = 7;

SELECT id, ST_Width(rast), ST_Height(rast), ST_NumBands(rast),
       ST_BandPixelType(rast, ST_NumBands(rast)), ST_BandNoDataValue(rast, ST_NumBands(rast)),
       ST_RastFromWKB(ST_AsWKB(rast))::bytea = rast::bytea,
       rast::text::raster::bytea = rast::bytea
FROM rt_bytea_binary_copy
WHERE id IN (8, 9, 10)
ORDER BY id;

-- Test big-endian WKB binary receive
COPY (SELECT decode('00' || '0000' || '0000' || '4000000000000000' || '4008000000000000' || '3FE0000000000000' || '3FE0000000000000' || '0000000000000000' || '0000000000000000' || '000010E6' || '000A' || '0014', 'hex')) TO :tmpfile WITH (FORMAT binary);
CREATE TEMP TABLE rt_bytea_be_copy (rast raster);
COPY rt_bytea_be_copy FROM :tmpfile WITH (FORMAT binary);
SELECT ST_Width(rast), ST_Height(rast), ST_SRID(rast) FROM rt_bytea_be_copy;

-- Test corrupt/invalid WKB rejection via binary receive
CREATE TEMP TABLE rt_bytea_bad_copy (rast raster);

COPY (SELECT decode('010000', 'hex')) TO :tmpfile WITH (FORMAT binary);
COPY rt_bytea_bad_copy FROM :tmpfile WITH (FORMAT binary);

COPY (SELECT decode('02', 'hex') || substr(ST_MakeEmptyRaster(0, 0, 0, 0, 1, -1, 0, 0, 4326)::bytea, 2)) TO :tmpfile WITH (FORMAT binary);
COPY rt_bytea_bad_copy FROM :tmpfile WITH (FORMAT binary);

COPY (SELECT decode('010100', 'hex') || substr(ST_MakeEmptyRaster(0, 0, 0, 0, 1, -1, 0, 0, 4326)::bytea, 4)) TO :tmpfile WITH (FORMAT binary);
COPY rt_bytea_bad_copy FROM :tmpfile WITH (FORMAT binary);

COPY (SELECT ST_MakeEmptyRaster(0, 0, 0, 0, 1, -1, 0, 0, 4326)::bytea || decode('deadbeef', 'hex')) TO :tmpfile WITH (FORMAT binary);
COPY rt_bytea_bad_copy FROM :tmpfile WITH (FORMAT binary);

-- Even a zero-height band requires the entire NoData value.
COPY (SELECT substr(rast::bytea, 1, length(rast::bytea) - 1)
      FROM rt_bytea_test WHERE id = 10) TO :tmpfile WITH (FORMAT binary);
COPY rt_bytea_bad_copy FROM :tmpfile WITH (FORMAT binary);

SELECT count(*) FROM rt_bytea_bad_copy;

-- The uninstall check in the next session needs all raster columns gone.
DROP TABLE rt_bytea_bad_copy, rt_bytea_be_copy, rt_bytea_binary_copy, rt_bytea_test;

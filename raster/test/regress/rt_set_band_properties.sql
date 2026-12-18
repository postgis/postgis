-----------------------------------------------------------------------
--
-- Copyright (c) 2010 David Zwarg <dzwarg@azavea.com>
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

-----------------------------------------------------------------------
--- Test of "Set" functions for properties of a raster band.
-----------------------------------------------------------------------

CREATE TABLE rt_band_properties_test (
    id numeric,
    description text,
    nbband integer,
    b1pixeltype text,
    b1hasnodatavalue boolean,
    b1nodatavalue float4,
    b1val float4,
    b2pixeltype text,
    b2hasnodatavalue boolean,
    b2nodatavalue float4,
    b2val float4,
    geomtxt text,
    rast raster
);

INSERT INTO rt_band_properties_test
VALUES ( 1, '1x1, nbband:2 b1pixeltype:4BUI b1hasnodatavalue:true b1nodatavalue:3 b2pixeltype:16BSI b2hasnodatavalue:false b2nodatavalue:13',
        2, --- nbband
        '4BUI', true, 3, 2,   --- b1pixeltype, b1hasnodatavalue, b1nodatavalue, b1val
        '16BSI', false, 13, 4, --- b2pixeltype, b2hasnodatavalue, b2nodatavalue, b2val
        'POLYGON((782325.5 26744042.5,782330.5 26744045.5,782333.5 26744040.5,782328.5 26744037.5,782325.5 26744042.5))',
(
'01' -- big endian (uint8 xdr)
||
'0000' -- version (uint16 0)
||
'0200' -- nBands (uint16 2)
||
'0000000000001440' -- scaleX (float64 5)
||
'00000000000014C0' -- scaleY (float64 -5)
||
'00000000EBDF2741' -- ipX (float64 782325.5)
||
'000000A84E817941' -- ipY (float64 26744042.5)
||
'0000000000000840' -- skewX (float64 3)
||
'0000000000000840' -- skewY (float64 3)
||
'27690000' -- SRID (int32 26919 - UTM 19N)
||
'0100' -- width (uint16 1)
||
'0100' -- height (uint16 1)
||
'4' -- hasnodatavalue set to true
||
'2' -- first band type (4BUI)
||
'03' -- novalue==3
||
'02' -- pixel(0,0)==2
||
'0' -- hasnodatavalue set to false
||
'5' -- second band type (16BSI)
||
'0D00' -- novalue==13
||
'0400' -- pixel(0,0)==4
)::raster
);

INSERT INTO rt_band_properties_test
VALUES ( 2, '1x1, nbband:2 b1pixeltype:4BUI b1hasnodatavalue:true b1nodatavalue:3 b2pixeltype:16BSI b2hasnodatavalue:false b2nodatavalue:13',
        2, --- nbband
        '4BUI', true, 3, 2,   --- b1pixeltype, b1hasnodatavalue, b1nodatavalue, b1val
        '16BSI', false, 13, 4, --- b2pixeltype, b2hasnodatavalue, b2nodatavalue, b2val
        'POLYGON((-75.5533328537098 49.2824585505576,-75.5525268884758 49.2826703629415,-75.5523150760919 49.2818643977075,-75.553121041326 49.2816525853236,-75.5533328537098 49.2824585505576))',
(
'01' -- little endian (uint8 ndr)
||
'0000' -- version (uint16 0)
||
'0200' -- nBands (uint16 0)
||
'17263529ED684A3F' -- scaleX (float64 0.000805965234044584)
||
'F9253529ED684ABF' -- scaleY (float64 -0.00080596523404458)
||
'1C9F33CE69E352C0' -- ipX (float64 -75.5533328537098)
||
'718F0E9A27A44840' -- ipY (float64 49.2824585505576)
||
'ED50EB853EC32B3F' -- skewX (float64 0.000211812383858707)
||
'7550EB853EC32B3F' -- skewY (float64 0.000211812383858704)
||
'E6100000' -- SRID (int32 4326)
||
'0100' -- width (uint16 1)
||
'0100' -- height (uint16 1)
||
'4' -- hasnodatavalue set to true
||
'2' -- first band type (4BUI)
||
'03' -- novalue==3
||
'02' -- pixel(0,0)==2
||
'0' -- hasnodatavalue set to false
||
'5' -- second band type (16BSI)
||
'0D00' -- novalue==13
||
'0400' -- pixel(0,0)==4
)::raster
);

INSERT INTO rt_band_properties_test
VALUES ( 3, '1x1, nbband:2 b1pixeltype:4BUI b1hasnodatavalue:true b1nodatavalue:3 b2pixeltype:16BSI b2hasnodatavalue:false b2nodatavalue:13',
        2, --- nbband
        '4BUI', true, 3, 3,   --- b1pixeltype, b1hasnodatavalue, b1nodatavalue, b1val
        '16BSI', false, 13, 4, --- b2pixeltype, b2hasnodatavalue, b2nodatavalue, b2val
        'POLYGON((-75.5533328537098 49.2824585505576,-75.5525268884758 49.2826703629415,-75.5523150760919 49.2818643977075,-75.553121041326 49.2816525853236,-75.5533328537098 49.2824585505576))',
(
'01' -- little endian (uint8 ndr)
||
'0000' -- version (uint16 0)
||
'0200' -- nBands (uint16 0)
||
'17263529ED684A3F' -- scaleX (float64 0.000805965234044584)
||
'F9253529ED684ABF' -- scaleY (float64 -0.00080596523404458)
||
'1C9F33CE69E352C0' -- ipX (float64 -75.5533328537098)
||
'718F0E9A27A44840' -- ipY (float64 49.2824585505576)
||
'ED50EB853EC32B3F' -- skewX (float64 0.000211812383858707)
||
'7550EB853EC32B3F' -- skewY (float64 0.000211812383858704)
||
'E6100000' -- SRID (int32 4326)
||
'0100' -- width (uint16 1)
||
'0100' -- height (uint16 1)
||
'6' -- hasnodatavalue and isnodata set to true
||
'2' -- first band type (4BUI)
||
'03' -- novalue==3
||
'03' -- pixel(0,0)==3 (same that nodata)
||
'0' -- hasnodatavalue set to false
||
'5' -- second band type (16BSI)
||
'0D00' -- novalue==13
||
'0400' -- pixel(0,0)==4
)::raster
);

INSERT INTO rt_band_properties_test
VALUES ( 4, '1x1, nbband:2 b1pixeltype:4BUI b1hasnodatavalue:true b1nodatavalue:3 b2pixeltype:16BSI b2hasnodatavalue:false b2nodatavalue:13',
        2, --- nbband
        '4BUI', true, 3, 3,   --- b1pixeltype, b1hasnodatavalue, b1nodatavalue, b1val
        '16BSI', false, 13, 4, --- b2pixeltype, b2hasnodatavalue, b2nodatavalue, b2val
        'POLYGON((-75.5533328537098 49.2824585505576,-75.5525268884758 49.2826703629415,-75.5523150760919 49.2818643977075,-75.553121041326 49.2816525853236,-75.5533328537098 49.2824585505576))',
(
'01' -- little endian (uint8 ndr)
||
'0000' -- version (uint16 0)
||
'0200' -- nBands (uint16 0)
||
'17263529ED684A3F' -- scaleX (float64 0.000805965234044584)
||
'F9253529ED684ABF' -- scaleY (float64 -0.00080596523404458)
||
'1C9F33CE69E352C0' -- ipX (float64 -75.5533328537098)
||
'718F0E9A27A44840' -- ipY (float64 49.2824585505576)
||
'ED50EB853EC32B3F' -- skewX (float64 0.000211812383858707)
||
'7550EB853EC32B3F' -- skewY (float64 0.000211812383858704)
||
'E6100000' -- SRID (int32 4326)
||
'0100' -- width (uint16 1)
||
'0100' -- height (uint16 1)
||
'4' -- hasnodatavalue set to true and isnodata set to false (should be updated)
||
'2' -- first band type (4BUI)
||
'03' -- novalue==3
||
'03' -- pixel(0,0)==3 (same that nodata)
||
'0' -- hasnodatavalue set to false
||
'5' -- second band type (16BSI)
||
'0D00' -- novalue==13
||
'0400' -- pixel(0,0)==4
)::raster
);

-----------------------------------------------------------------------
--- ST_SetBandNoDataValue
-----------------------------------------------------------------------

SELECT
    (b1nodatavalue+1) AS expected,
    st_bandnodatavalue(st_setbandnodatavalue(rast, 1, b1nodatavalue+1),1) AS obtained
 FROM rt_band_properties_test
WHERE (b1nodatavalue+1) != st_bandnodatavalue(st_setbandnodatavalue(rast, 1, b1nodatavalue+1),1);

SELECT
    id,
    st_bandnodatavalue(rast, 1) AS band1,
    st_bandnodatavalue(rast, 2) AS band2
FROM (
    SELECT
        id,
        st_setbandnodatavalue(rast, ARRAY[1, 2], ARRAY[11, 12]::double precision[]) AS rast
    FROM rt_band_properties_test
    WHERE id = 1
) AS foo;

SELECT
    id,
    st_bandnodatavalue(rast, 1) IS NULL AS band1_is_null,
    st_bandnodatavalue(rast, 2) AS band2
FROM (
    SELECT
        id,
        st_setbandnodatavalue(rast, ARRAY[1, 2], ARRAY[NULL, 14]::double precision[]) AS rast
    FROM rt_band_properties_test
    WHERE id = 1
) AS foo;

SELECT
    id,
    st_bandnodatavalue(st_setbandnodatavalue(rast, 14), 1) AS band1,
    st_bandnodatavalue(st_setbandnodatavalue(rast, 14), 2) AS band2
FROM rt_band_properties_test
WHERE id = 1;

SELECT
    id,
    st_bandnodatavalue(rast, 1) AS band1_before,
    st_bandnodatavalue(
        st_setbandnodatavalue(rast, ARRAY[1, 999], ARRAY[15, 16]::double precision[]),
        1
    ) AS band1_after_invalid
FROM rt_band_properties_test
WHERE id = 1;

SELECT st_setbandnodatavalue(rast, ARRAY[1, 2], ARRAY[10]::double precision[]) IS NULL
FROM rt_band_properties_test
WHERE id = 1;

SELECT
    id,
    st_bandnodatavalue(rast, 1) AS band1,
    st_bandnodatavalue(rast, 2) IS NULL AS band2_is_null
FROM (
    SELECT
        id,
        st_setbandnodatavalue(rast, ARRAY[]::integer[], ARRAY[]::double precision[]) AS rast
    FROM rt_band_properties_test
    WHERE id = 1
) AS foo;

SELECT
    id,
    st_bandnodatavalue(
        st_setbandnodatavalue(rast, ARRAY[1, NULL::integer], ARRAY[15, 16]::double precision[]),
        1
    ) AS band1_after_null_band
FROM rt_band_properties_test
WHERE id = 1;

SELECT
    id,
    st_bandnodatavalue(
        st_setbandnodatavalue(rast, ARRAY[1, 0], ARRAY[15, 16]::double precision[]),
        1
    ) AS band1_after_zero_band
FROM rt_band_properties_test
WHERE id = 1;

SELECT st_setbandnodatavalue(NULL::raster, ARRAY[1], ARRAY[10]::double precision[]) IS NULL;

SELECT st_setbandnodatavalue(rast, NULL::integer[], ARRAY[10]::double precision[]) IS NULL
FROM rt_band_properties_test
WHERE id = 1;

SELECT st_setbandnodatavalue(rast, ARRAY[1], NULL::double precision[]) IS NULL
FROM rt_band_properties_test
WHERE id = 1;

SELECT st_setbandnodatavalue(rast, ARRAY[[1, 2]], ARRAY[10, 20]::double precision[]) IS NULL
FROM rt_band_properties_test
WHERE id = 1;

SELECT st_setbandnodatavalue(rast, ARRAY[1, 2], ARRAY[[10, 20]]::double precision[]) IS NULL
FROM rt_band_properties_test
WHERE id = 1;

SELECT
    id,
    st_bandisnodata(rast, 1) AS band1_isnodata,
    st_bandisnodata(rast, 2) AS band2_isnodata
FROM (
    SELECT
        id,
        st_setbandnodatavalue(rast, ARRAY[1, 2], ARRAY[2, 4]::double precision[], true) AS rast
    FROM rt_band_properties_test
    WHERE id = 1
) AS foo;

SELECT
    id,
    st_bandnodatavalue(rast, 1) IS NULL AS band1_nodata_cleared,
    st_bandnodatavalue(rast, 2) AS band2_nodata
FROM (
    SELECT
        id,
        st_setbandnodatavalue(
            rast,
            ARRAY[1, 2, 1],
            ARRAY[15, 16, NULL]::double precision[]
        ) AS rast
    FROM rt_band_properties_test
    WHERE id = 1
) AS foo;

PREPARE set_nd_ambiguous AS SELECT ST_SetBandNoDataValue($1, $2, $3);

PREPARE set_nd AS
    SELECT ST_BandNoDataValue(ST_SetBandNoDataValue(rast, $1::integer, $2), 1)
    FROM rt_band_properties_test WHERE id = 1;
EXECUTE set_nd(1, 5);
DEALLOCATE set_nd;

PREPARE set_nd_arr AS
    SELECT ST_BandNoDataValue(rast, 1), ST_BandNoDataValue(rast, 2)
    FROM (
        SELECT ST_SetBandNoDataValue(rast, $1::integer[], $2) AS rast
        FROM rt_band_properties_test WHERE id = 1
    ) AS updated;
EXECUTE set_nd_arr(ARRAY[1, 2], ARRAY[5, 6]);
DEALLOCATE set_nd_arr;

-- Repeated band indexes defer forcechecking until the final nodata value.
WITH r AS (
    SELECT ST_AddBand(
        ST_AddBand(ST_MakeEmptyRaster(100, 100, 0, 0, 1, -1, 0, 0, 0), '8BUI'::text, 5, NULL),
        '8BUI'::text, 9, NULL
    ) AS rast
)
SELECT
    ST_BandNoDataValue(u1, 1) AS u1_b1_nd,
    ST_BandIsNoData(u1, 1) AS u1_b1_isnd,
    ST_BandNoDataValue(u1, 2) AS u1_b2_nd,
    ST_BandIsNoData(u1, 2) AS u1_b2_isnd,
    ST_BandNoDataValue(u2, 1) IS NULL AS u2_b1_cleared,
    ST_BandIsNoData(u2, 1) AS u2_b1_isnd
FROM (
    SELECT
        ST_SetBandNoDataValue(
            rast,
            array_fill(1, ARRAY[200]) || ARRAY[2, 2],
            array_fill(4::double precision, ARRAY[199]) || ARRAY[5::double precision, 8, 9],
            true
        ) AS u1,
        ST_SetBandNoDataValue(
            rast,
            ARRAY[1, 1],
            ARRAY[5, NULL]::double precision[],
            true
        ) AS u2
    FROM r
) AS updated;

DROP TABLE rt_band_properties_test;

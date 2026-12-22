SET TIMEZONE = 'UTC';

-- Reference geometry positions (NOAA Solar Calculator)
SELECT 'equinox_0_0',
       round(azimuth::numeric, 6) AS azimuth,
       round(altitude::numeric, 6) AS altitude
FROM ST_SunPosition(ST_SetSRID(ST_MakePoint(0, 0), 4326), '2024-03-20 12:00:00+00');

SELECT 'solstice_jun_0_0',
       round(azimuth::numeric, 6) AS azimuth,
       round(altitude::numeric, 6) AS altitude
FROM ST_SunPosition(ST_SetSRID(ST_MakePoint(0, 0), 4326), '2024-06-21 12:00:00+00');

SELECT 'solstice_dec_0_0',
       round(azimuth::numeric, 6) AS azimuth,
       round(altitude::numeric, 6) AS altitude
FROM ST_SunPosition(ST_SetSRID(ST_MakePoint(0, 0), 4326), '2024-12-21 12:00:00+00');

SELECT 'minsk_jun21',
       round(azimuth::numeric, 6) AS azimuth,
       round(altitude::numeric, 6) AS altitude
FROM ST_SunPosition(ST_SetSRID(ST_MakePoint(27.56, 53.92), 4326), '2024-06-21 10:00:00+00');

SELECT 'keda_20250130',
       round(azimuth::numeric, 6) AS azimuth,
       round(altitude::numeric, 6) AS altitude
FROM ST_SunPosition(ST_SetSRID(ST_MakePoint(41.85, 41.575), 4326), '2025-01-30 15:48:00+04');

SELECT 'sydney_dec21',
       round(azimuth::numeric, 6) AS azimuth,
       round(altitude::numeric, 6) AS altitude
FROM ST_SunPosition(ST_SetSRID(ST_MakePoint(151.21, -33.87), 4326), '2024-12-21 02:00:00+00');

SELECT 'minsk_midnight',
       round(azimuth::numeric, 6) AS azimuth,
       round(altitude::numeric, 6) AS altitude
FROM ST_SunPosition(ST_SetSRID(ST_MakePoint(27.56, 53.92), 4326), '2024-01-15 22:00:00+00');

-- Polygon centroid matches point at centroid
SELECT 'geom_poly_matches_point',
       abs(p.azimuth - g.azimuth) < 1e-9 AND abs(p.altitude - g.altitude) < 1e-9
FROM ST_SunPosition(ST_SetSRID(ST_MakePoint(27.56, 53.92), 4326), '2024-06-21 10:00:00+00') AS p,
     ST_SunPosition(
         ST_SetSRID(ST_MakeEnvelope(27.06, 53.42, 28.06, 54.42, 4326), 4326),
         '2024-06-21 10:00:00+00'
     ) AS g;

-- Projected geometry (SRID 3857) transforms centroid to 4326
SELECT 'geom_3857_matches_4326',
       abs(p.azimuth - g.azimuth) < 1e-4 AND abs(p.altitude - g.altitude) < 1e-4
FROM ST_SunPosition(ST_SetSRID(ST_MakePoint(27.56, 53.92), 4326), '2024-06-21 10:00:00+00') AS p,
     ST_SunPosition(
         ST_Transform(ST_SetSRID(ST_MakePoint(27.56, 53.92), 4326), 3857),
         '2024-06-21 10:00:00+00'
     ) AS g;

-- Non-4326 geography (SRID 4269) and 4326 geography
SELECT 'geog_point_matches_geom',
       abs(gm.azimuth - gg.azimuth) < 1e-9 AND abs(gm.altitude - gg.altitude) < 1e-9
FROM ST_SunPosition(ST_SetSRID(ST_MakePoint(41.85, 41.575), 4326), '2025-01-30 15:48:00+04') AS gm,
     ST_SunPosition(ST_GeogFromText('SRID=4326;POINT(41.85 41.575)'), '2025-01-30 15:48:00+04') AS gg;

SELECT 'geog_idl_multipoint',
       abs(gg.azimuth - pt.azimuth) < 1e-6 AND abs(gg.altitude - pt.altitude) < 1e-6
FROM ST_SunPosition(ST_GeogFromText('MULTIPOINT(179 0, -179 0)'), '2024-03-20 12:00:00+00') AS gg,
     ST_SunPosition(ST_GeogFromText('POINT(180 0)'), '2024-03-20 12:00:00+00') AS pt;

SELECT 'geog_polygon',
       round(azimuth::numeric, 6) AS azimuth,
       round(altitude::numeric, 6) AS altitude
FROM ST_SunPosition(
    ST_GeogFromText('POLYGON((27 53, 28 53, 28 54, 27 54, 27 53))'),
    '2024-06-21 10:00:00+00'
);

SELECT 'geog_4269',
       abs(gm.azimuth - gg.azimuth) < 1e-3 AND abs(gm.altitude - gg.altitude) < 1e-3
FROM ST_SunPosition(ST_SetSRID(ST_MakePoint(-105.0, 40.0), 4326), '2024-06-21 18:00:00+00') AS gm,
     ST_SunPosition(ST_GeogFromText('SRID=4269;POINT(-105.0 40.0)'), '2024-06-21 18:00:00+00') AS gg;

-- Empty and NULL inputs return (NULL, NULL)
SELECT 'geom_empty', azimuth, altitude
FROM ST_SunPosition('SRID=4326;POINT EMPTY'::geometry, '2024-06-21 12:00:00+00');

SELECT 'geom_coll_empty', azimuth, altitude
FROM ST_SunPosition('SRID=4326;GEOMETRYCOLLECTION(POINT EMPTY)'::geometry, '2024-06-21 12:00:00+00');

SELECT 'geom_null', azimuth, altitude
FROM ST_SunPosition(NULL::geometry, '2024-06-21 12:00:00+00');

SELECT 'geom_null_ts', azimuth, altitude
FROM ST_SunPosition('SRID=4326;POINT(0 0)'::geometry, NULL::timestamptz);

SELECT 'geog_empty', azimuth, altitude
FROM ST_SunPosition('POINT EMPTY'::geography, '2024-06-21 12:00:00+00');

SELECT 'geog_empty_poly', azimuth, altitude
FROM ST_SunPosition('POLYGON EMPTY'::geography, '2024-06-21 12:00:00+00');

SELECT 'geog_empty_mpoly', azimuth, altitude
FROM ST_SunPosition('MULTIPOLYGON(EMPTY)'::geography, '2024-06-21 12:00:00+00');

SELECT 'geog_degen_poly', azimuth, altitude
FROM ST_SunPosition('POLYGON((1 2, 1 2, 1 2, 1 2))'::geography, '2024-06-21 12:00:00+00');

SELECT 'geog_degen_member_and_valid_poly',
       round(azimuth::numeric, 6) AS azimuth,
       round(altitude::numeric, 6) AS altitude
FROM ST_SunPosition(
    ST_GeogFromText('MULTIPOLYGON(((27 53, 28 53, 28 54, 27 54, 27 53)), ((1 2, 1 2, 1 2, 1 2)))'),
    '2024-06-21 10:00:00+00'
);

SELECT 'geog_degen_zero_point_ring_poly', azimuth, altitude
FROM ST_SunPosition('0103000020E61000000100000000000000'::geography, '2024-06-21 12:00:00+00');

SET client_min_messages TO WARNING;
SELECT 'geog_degen_infinite_mpoly', azimuth, altitude
FROM ST_SunPosition('0106000020E61000000100000001030000000100000005000000000000000000F07F000000000000F07F000000000000F07F000000000000F07F000000000000F07F000000000000F07F000000000000F07F000000000000F07F000000000000F07F000000000000F07F'::geography, '2024-06-21 12:00:00+00');
SELECT 'geog_degen_infinite_3d_mpoly', azimuth, altitude
FROM ST_SunPosition('01060000A0E61000000100000001030000800100000005000000000000000000F07F000000000000F07F000000000000F03F000000000000F07F000000000000F07F000000000000F03F000000000000F07F000000000000F07F000000000000F03F000000000000F07F000000000000F07F000000000000F03F000000000000F07F000000000000F07F000000000000F03F'::geography, '2024-06-21 12:00:00+00');
RESET client_min_messages;

SELECT 'geog_null', azimuth, altitude
FROM ST_SunPosition(NULL::geography, '2024-06-21 12:00:00+00');

-- Error handling: unknown SRID 0, infinite timestamps, out-of-range latitude
SELECT * FROM ST_SunPosition('POINT(0 0)'::geometry, '2024-06-21 12:00:00+00');
SELECT * FROM ST_SunPosition('SRID=4326;POINT(0 0)'::geometry, 'infinity'::timestamptz);
SELECT * FROM ST_SunPosition('SRID=4326;POINT(0 0)'::geometry, '-infinity'::timestamptz);
SELECT * FROM ST_SunPosition('POINT(0 0)'::geography, 'infinity'::timestamptz);
SELECT * FROM ST_SunPosition('SRID=4326;POINT(0 91)'::geometry, '2024-06-21 12:00:00+00');

-- ST_MoonPosition: geometry, geography, projected UTM, phases, empty/NULL, errors
SELECT 'moon_keda_full_1930',
       round(azimuth::numeric, 4) AS azimuth,
       round(altitude::numeric, 4) AS altitude,
       round(illumination::numeric, 4) AS illumination
FROM ST_MoonPosition(ST_SetSRID(ST_MakePoint(41.85, 41.575), 4326), '2025-01-13 19:30:00+04');

SELECT 'moon_keda_full_0100',
       round(azimuth::numeric, 4) AS azimuth,
       round(altitude::numeric, 4) AS altitude,
       round(illumination::numeric, 4) AS illumination
FROM ST_MoonPosition(ST_SetSRID(ST_MakePoint(41.85, 41.575), 4326), '2025-01-14 01:00:00+04');

SELECT 'moon_new_20250129',
       round(azimuth::numeric, 4) AS azimuth,
       round(altitude::numeric, 4) AS altitude,
       round(illumination::numeric, 4) AS illumination
FROM ST_MoonPosition(ST_SetSRID(ST_MakePoint(0, 0), 4326), '2025-01-29 12:36:00+00');

SELECT 'moon_first_quarter_20250106',
       round(azimuth::numeric, 4) AS azimuth,
       round(altitude::numeric, 4) AS altitude,
       round(illumination::numeric, 4) AS illumination
FROM ST_MoonPosition(ST_SetSRID(ST_MakePoint(0, 0), 4326), '2025-01-06 23:56:00+00');

SELECT 'moon_geom_utm_matches_4326',
       abs(p.azimuth - g.azimuth) < 1e-4 AND abs(p.altitude - g.altitude) < 1e-4 AND abs(p.illumination - g.illumination) < 1e-6
FROM ST_MoonPosition(ST_SetSRID(ST_MakePoint(41.85, 41.575), 4326), '2025-01-13 19:30:00+04') AS p,
     ST_MoonPosition(
         ST_Transform(ST_SetSRID(ST_MakePoint(41.85, 41.575), 4326), 32638),
         '2025-01-13 19:30:00+04'
     ) AS g;

SELECT 'moon_geog_matches_geom',
       abs(gm.azimuth - gg.azimuth) < 1e-9 AND abs(gm.altitude - gg.altitude) < 1e-9 AND abs(gm.illumination - gg.illumination) < 1e-12
FROM ST_MoonPosition(ST_SetSRID(ST_MakePoint(41.85, 41.575), 4326), '2025-01-13 19:30:00+04') AS gm,
     ST_MoonPosition(ST_GeogFromText('SRID=4326;POINT(41.85 41.575)'), '2025-01-13 19:30:00+04') AS gg;

SELECT 'moon_geog_idl_multipoint',
       abs(gg.azimuth - pt.azimuth) < 1e-6 AND abs(gg.altitude - pt.altitude) < 1e-6
FROM ST_MoonPosition(ST_GeogFromText('MULTIPOINT(179 0, -179 0)'), '2025-01-13 19:30:00+04') AS gg,
     ST_MoonPosition(ST_GeogFromText('POINT(180 0)'), '2025-01-13 19:30:00+04') AS pt;

SELECT 'moon_geom_empty', azimuth, altitude, illumination
FROM ST_MoonPosition('SRID=4326;POINT EMPTY'::geometry, '2025-01-13 19:30:00+04');

SELECT 'moon_geog_empty', azimuth, altitude, illumination
FROM ST_MoonPosition('POINT EMPTY'::geography, '2025-01-13 19:30:00+04');

SELECT 'moon_geom_null', azimuth, altitude, illumination
FROM ST_MoonPosition(NULL::geometry, '2025-01-13 19:30:00+04');

SELECT 'moon_geog_null', azimuth, altitude, illumination
FROM ST_MoonPosition(NULL::geography, '2025-01-13 19:30:00+04');

SELECT * FROM ST_MoonPosition('POINT(0 0)'::geometry, '2025-01-13 19:30:00+04');
SELECT * FROM ST_MoonPosition('SRID=4326;POINT(0 0)'::geometry, 'infinity'::timestamptz);
SELECT * FROM ST_MoonPosition('POINT(0 0)'::geography, '-infinity'::timestamptz);

-- Solar position on Mars (SRID 104905) and Moon (SRID 104903)
SELECT 'mars_20000106',
       round(azimuth::numeric, 6) AS azimuth,
       round(altitude::numeric, 6) AS altitude
FROM ST_SunPosition('SRID=104905;POINT(0 0)'::geometry, '2000-01-06 00:00:00+00');

SELECT 'mars_20040103',
       round(azimuth::numeric, 6) AS azimuth,
       round(altitude::numeric, 6) AS altitude
FROM ST_SunPosition('SRID=104905;POINT(175.298 -14.640)'::geometry, '2004-01-03 13:46:31+00');

SELECT 'mars_geog_matches_geom',
       abs(gm.azimuth - gg.azimuth) < 1e-9 AND abs(gm.altitude - gg.altitude) < 1e-9
FROM ST_SunPosition('SRID=104905;POINT(0 0)'::geometry, '2000-01-06 00:00:00+00') AS gm,
     ST_SunPosition(ST_GeogFromText('SRID=104905;POINT(0 0)'), '2000-01-06 00:00:00+00') AS gg;

SELECT 'moon_apollo11',
       round(azimuth::numeric, 6) AS azimuth,
       round(altitude::numeric, 6) AS altitude
FROM ST_SunPosition('SRID=104903;POINT(23.4731 0.6741)'::geometry, '1969-07-20 20:17:00+00');

SELECT 'moon_tycho',
       round(azimuth::numeric, 6) AS azimuth,
       round(altitude::numeric, 6) AS altitude
FROM ST_SunPosition('SRID=104903;POINT(-11.22 -43.31)'::geometry, '2025-01-14 00:00:00+00');

SELECT 'moon_geog_matches_geom',
       abs(gm.azimuth - gg.azimuth) < 1e-9 AND abs(gm.altitude - gg.altitude) < 1e-9
FROM ST_SunPosition('SRID=104903;POINT(-11.22 -43.31)'::geometry, '2025-01-14 00:00:00+00') AS gm,
     ST_SunPosition(ST_GeogFromText('SRID=104903;POINT(-11.22 -43.31)'), '2025-01-14 00:00:00+00') AS gg;

-- Projected planetary CRSs (IAU_2015:49930 Mars North Polar & IAU_2015:30135 Moon South Polar)
INSERT INTO spatial_ref_sys (srid, auth_name, auth_srid, proj4text)
VALUES
    (990499, 'IAU_2015', 49930, '+proj=stere +lat_0=90 +lon_0=0 +k=1 +x_0=0 +y_0=0 +R=3396190 +units=m +no_defs'),
    (990301, 'IAU_2015', 30135, '+proj=stere +lat_0=-90 +lon_0=0 +k=1 +x_0=0 +y_0=0 +R=1737400 +units=m +no_defs');

SELECT 'mars_projected_north_polar',
       abs(p.azimuth - g.azimuth) < 1e-4 AND abs(p.altitude - g.altitude) < 1e-4
FROM ST_SunPosition('SRID=990499;POINT(100000 -200000)'::geometry, '2000-01-06 10:00:00+00') AS p,
     ST_SunPosition('SRID=104905;POINT(26.565051 86.228980)'::geometry, '2000-01-06 10:00:00+00') AS g;

SELECT 'moon_projected_south_polar',
       abs(p.azimuth - g.azimuth) < 1e-4 AND abs(p.altitude - g.altitude) < 1e-4
FROM ST_SunPosition('SRID=990301;POINT(0 15161.67)'::geometry, '2025-01-14 00:00:00+00') AS p,
     ST_SunPosition('SRID=104903;POINT(0 -89.5)'::geometry, '2025-01-14 00:00:00+00') AS g;

DELETE FROM spatial_ref_sys WHERE srid IN (990499, 990301);

-- Unsupported celestial body (Jupiter SRID 104908) raises an error in ST_SunPosition
SELECT * FROM ST_SunPosition('SRID=104908;POINT(0 0)'::geometry, '2024-06-21 12:00:00+00');
SELECT * FROM ST_SunPosition(ST_GeogFromText('SRID=104908;POINT(0 0)'), '2024-06-21 12:00:00+00');

-- Non-Earth/planetary SRIDs raise an error in ST_MoonPosition
SELECT * FROM ST_MoonPosition('SRID=104905;POINT(0 0)'::geometry, '2025-01-13 19:30:00+04');
SELECT * FROM ST_MoonPosition(ST_GeogFromText('SRID=104905;POINT(0 0)'), '2025-01-13 19:30:00+04');
SELECT * FROM ST_MoonPosition('SRID=104903;POINT(0 0)'::geometry, '2025-01-13 19:30:00+04');
SELECT * FROM ST_MoonPosition(ST_GeogFromText('SRID=104903;POINT(0 0)'), '2025-01-13 19:30:00+04');

SET TIMEZONE = 'UTC';

-- Reference 5x5 DEM around Keda (41.85E, 41.575N) in SRID 4326
WITH dem AS (
    SELECT ST_SetValues(
        ST_AddBand(
            ST_MakeEmptyRaster(5, 5, 41.80, 41.625, 0.02, -0.02, 0, 0, 4326),
            1, '32BF', 0, -9999
        ),
        1, 1, 1,
        ARRAY[
            [100, 110, 120, 110, 100],
            [110, 150, 180, 150, 110],
            [120, 180, 250, 180, 120],
            [110, 150, 180, 150, 110],
            [100, 110, 120, 110, 100]
        ]::double precision[][]
    ) AS rast
)
SELECT 'rast_sunpos_matches_geom',
       round(r.azimuth::numeric, 6) AS azimuth,
       round(r.altitude::numeric, 6) AS altitude,
       abs(r.azimuth - g.azimuth) < 1e-9 AND abs(r.altitude - g.altitude) < 1e-9 AS exact_match
FROM dem,
     ST_SunPosition(dem.rast, '2025-01-30 15:48:00+04') AS r,
     ST_SunPosition(ST_SetSRID(ST_MakePoint(41.85, 41.575), 4326), '2025-01-30 15:48:00+04') AS g;

-- Projected raster (SRID 3857)
WITH dem3857 AS (
    SELECT ST_Transform(
        ST_AddBand(
            ST_MakeEmptyRaster(5, 5, 41.80, 41.625, 0.02, -0.02, 0, 0, 4326),
            1, '32BF', 100, -9999
        ),
        3857
    ) AS rast
)
SELECT 'rast_sunpos_3857',
       abs(r.azimuth - g.azimuth) < 1e-6 AND abs(r.altitude - g.altitude) < 1e-6 AS matches_geom
FROM dem3857,
     ST_SunPosition(dem3857.rast, '2025-01-30 15:48:00+04') AS r,
     ST_SunPosition(ST_Centroid(ST_Envelope(dem3857.rast)), '2025-01-30 15:48:00+04') AS g;

-- Composing ST_SunPosition with ST_HillShade via CROSS JOIN LATERAL
WITH dem AS (
    SELECT ST_SetValues(
        ST_AddBand(
            ST_MakeEmptyRaster(5, 5, 41.80, 41.625, 0.02, -0.02, 0, 0, 4326),
            1, '32BF', 0, -9999
        ),
        1, 1, 1,
        ARRAY[
            [100, 110, 120, 110, 100],
            [110, 150, 180, 150, 110],
            [120, 180, 250, 180, 120],
            [110, 150, 180, 150, 110],
            [100, 110, 120, 110, 100]
        ]::double precision[][]
    ) AS rast
)
SELECT 'rast_hillshade_lateral',
       round((ST_SummaryStats(
           ST_HillShade(dem.rast, 1, '32BF', sun.azimuth, sun.altitude, 255.0, 111120.0)
       )).mean::numeric, 4) AS mean_shade
FROM dem
CROSS JOIN LATERAL ST_SunPosition(dem.rast, '2025-01-30 15:48:00+04') AS sun;

-- Empty and NULL raster/timestamptz for ST_SunPosition
SELECT 'rast_sunpos_empty', azimuth, altitude
FROM ST_SunPosition(ST_MakeEmptyRaster(0, 0, 41.80, 41.625, 0.02, -0.02, 0, 0, 4326), '2025-01-30 15:48:00+04');

SELECT 'rast_sunpos_null', azimuth, altitude
FROM ST_SunPosition(NULL::raster, '2025-01-30 15:48:00+04');

SELECT 'rast_sunpos_null_ts', azimuth, altitude
FROM ST_SunPosition(ST_MakeEmptyRaster(3, 3, 41.80, 41.625, 0.02, -0.02, 0, 0, 4326), NULL::timestamptz);

-- Error cases
SELECT * FROM ST_SunPosition(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), '2025-01-30 15:48:00+04');
SELECT * FROM ST_SunPosition(ST_MakeEmptyRaster(3, 3, 41.80, 41.625, 0.02, -0.02, 0, 0, 4326), 'infinity'::timestamptz);

-- ST_MoonPosition(raster, timestamptz)
WITH dem AS (
    SELECT ST_AddBand(
        ST_MakeEmptyRaster(5, 5, 41.80, 41.625, 0.02, -0.02, 0, 0, 4326),
        1, '32BF', 100, -9999
    ) AS rast
)
SELECT 'rast_moonpos_matches_geom',
       round(r.azimuth::numeric, 4) AS azimuth,
       round(r.altitude::numeric, 4) AS altitude,
       round(r.illumination::numeric, 4) AS illumination,
       abs(r.azimuth - g.azimuth) < 1e-9 AND abs(r.altitude - g.altitude) < 1e-9 AND abs(r.illumination - g.illumination) < 1e-12 AS exact_match
FROM dem,
     ST_MoonPosition(dem.rast, '2025-01-13 19:30:00+04') AS r,
     ST_MoonPosition(ST_SetSRID(ST_MakePoint(41.85, 41.575), 4326), '2025-01-13 19:30:00+04') AS g;

WITH dem_utm AS (
    SELECT ST_Transform(
        ST_AddBand(
            ST_MakeEmptyRaster(5, 5, 41.80, 41.625, 0.02, -0.02, 0, 0, 4326),
            1, '32BF', 100, -9999
        ),
        32638
    ) AS rast
)
SELECT 'rast_moonpos_32638',
       abs(r.azimuth - g.azimuth) < 1e-6 AND abs(r.altitude - g.altitude) < 1e-6 AND abs(r.illumination - g.illumination) < 1e-9 AS matches_geom
FROM dem_utm,
     ST_MoonPosition(dem_utm.rast, '2025-01-13 19:30:00+04') AS r,
     ST_MoonPosition(ST_Centroid(ST_Envelope(dem_utm.rast)), '2025-01-13 19:30:00+04') AS g;

SELECT 'rast_moonpos_empty', azimuth, altitude, illumination
FROM ST_MoonPosition(ST_MakeEmptyRaster(0, 0, 41.80, 41.625, 0.02, -0.02, 0, 0, 4326), '2025-01-13 19:30:00+04');

SELECT 'rast_moonpos_null', azimuth, altitude, illumination
FROM ST_MoonPosition(NULL::raster, '2025-01-13 19:30:00+04');

SELECT * FROM ST_MoonPosition(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), '2025-01-13 19:30:00+04');
SELECT * FROM ST_MoonPosition(ST_MakeEmptyRaster(3, 3, 41.80, 41.625, 0.02, -0.02, 0, 0, 4326), 'infinity'::timestamptz);

-- Solar position on Mars (SRID 104905) and Moon (SRID 104903) rasters
SELECT 'rast_mars_sunpos',
       round(r.azimuth::numeric, 6) AS azimuth,
       round(r.altitude::numeric, 6) AS altitude,
       abs(r.azimuth - g.azimuth) < 1e-9 AND abs(r.altitude - g.altitude) < 1e-9 AS matches_geom
FROM ST_SunPosition(ST_MakeEmptyRaster(5, 5, -0.05, 0.05, 0.02, -0.02, 0, 0, 104905), '2000-01-06 00:00:00+00') AS r,
     ST_SunPosition('SRID=104905;POINT(0 0)'::geometry, '2000-01-06 00:00:00+00') AS g;

SELECT 'rast_moon_sunpos',
       round(r.azimuth::numeric, 6) AS azimuth,
       round(r.altitude::numeric, 6) AS altitude,
       abs(r.azimuth - g.azimuth) < 1e-9 AND abs(r.altitude - g.altitude) < 1e-9 AS matches_geom
FROM ST_SunPosition(ST_MakeEmptyRaster(5, 5, 23.4231, 0.7241, 0.02, -0.02, 0, 0, 104903), '1969-07-20 20:17:00+00') AS r,
     ST_SunPosition('SRID=104903;POINT(23.4731 0.6741)'::geometry, '1969-07-20 20:17:00+00') AS g;

-- Projected Moon South Polar raster (IAU_2015:30135)
INSERT INTO spatial_ref_sys (srid, auth_name, auth_srid, proj4text)
VALUES (990301, 'IAU_2015', 30135, '+proj=stere +lat_0=-90 +lon_0=0 +k=1 +x_0=0 +y_0=0 +R=1737400 +units=m +no_defs');

SELECT 'rast_moon_projected',
       abs(r.azimuth - g.azimuth) < 1e-4 AND abs(r.altitude - g.altitude) < 1e-4 AS matches_geom
FROM ST_SunPosition(ST_MakeEmptyRaster(4, 4, -200.0, 15361.67, 100.0, -100.0, 0, 0, 990301), '2025-01-14 00:00:00+00') AS r,
     ST_SunPosition('SRID=104903;POINT(0 -89.5)'::geometry, '2025-01-14 00:00:00+00') AS g;

DELETE FROM spatial_ref_sys WHERE srid = 990301;

-- Unsupported celestial body (Jupiter) and Earth-only ST_MoonPosition rejections
SELECT * FROM ST_SunPosition(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 104908), '2024-06-21 12:00:00+00');
SELECT * FROM ST_MoonPosition(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 104905), '2025-01-13 19:30:00+04');
SELECT * FROM ST_MoonPosition(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 104903), '2025-01-13 19:30:00+04');

-- Composing ST_SunPosition with ST_MapAlgebra bound expression parameters
WITH src AS (
    SELECT ST_SetValue(
        ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 4326), 1, '32BF', 10, -999),
        1, 2, 1, -999
    ) AS r1
)
SELECT 'rast_mapalgebra_sunposition',
       ST_DumpValues(
           ST_MapAlgebra(
               r1, 1, '32BF',
               'CASE WHEN abs([p.altitude] - [p.ref_alt]) < 1e-6 AND abs([p.azimuth] - [p.ref_az]) < 1e-6 THEN [rast] + 1 ELSE -1 END',
               -999,
               w
           ),
           1
       ),
       ST_DumpValues(
           ST_MapAlgebra(
               r1, 1, '32BF',
               'CASE WHEN [p.altitude] IS NOT NULL AND [p.azimuth] IS NOT NULL THEN [rast] + 1 ELSE -1 END',
               -999,
               params => s
           ),
           1
       )
FROM src
CROSS JOIN LATERAL ST_SunPosition(r1, '2026-06-21T12:00:00Z'::timestamptz) s
CROSS JOIN LATERAL (SELECT s.altitude, s.azimuth, s.altitude AS ref_alt, s.azimuth AS ref_az) w;

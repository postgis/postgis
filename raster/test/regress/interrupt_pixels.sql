-- Exercise interrupt checks and integer-boundary handling in both raster pixel SRFs.
SET client_min_messages TO WARNING;

CREATE TEMP TABLE _raster_input AS
SELECT ST_AddBand(
  ST_MakeEmptyRaster(1, 1, 0::float8, 0::float8, 1::float8,
                     -1::float8, 0::float8, 0::float8, 0),
  1, '8BUI', 1, 0
) AS rast;

-- Without a band, pixel access does not reject this coordinate before the loop
-- counter reaches its upper bound.
SET statement_timeout TO 1000;
SELECT count(*) FROM _raster_input, LATERAL _ST_PixelAsPolygons(rast, NULL, 2147483647, 1);

SET statement_timeout TO 1000;
SELECT count(*) FROM _raster_input, LATERAL _ST_PixelAsCentroids(rast, NULL, 2147483647, 1);

-- A full-width raster keeps the pixel loop active long enough to exercise
-- PostgreSQL cancellation from inside both SRFs.
CREATE TEMP TABLE _raster_wide AS
SELECT ST_MakeEmptyRaster(65535, 65535, 0::float8, 0::float8, 1::float8,
                          -1::float8, 0::float8, 0::float8, 0) AS rast;

SET statement_timeout TO 100;
SELECT count(*) FROM _raster_wide, LATERAL _ST_PixelAsPolygons(rast, NULL, NULL, NULL);

SET statement_timeout TO 100;
SELECT count(*) FROM _raster_wide, LATERAL _ST_PixelAsCentroids(rast, NULL, NULL, NULL);

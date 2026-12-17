-- A previous batch populated the base and the 16x overview without constraints.
CREATE TABLE loadedrast AS
SELECT ST_AddBand(ST_MakeEmptyRaster(16, 16, 0, 0, 1, -1, 0, 0, 3765),
                  '8BUI'::text, 100, 255) AS rast;
CREATE TABLE o_16_loadedrast AS
SELECT ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 16, -16, 0, 0, 3765),
                  '8BUI'::text, 100, 255) AS rast;
CREATE TABLE o_20_loadedrast (rast raster);

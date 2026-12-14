CREATE TABLE loadedrast (rid integer PRIMARY KEY, rast raster NOT NULL);
INSERT INTO loadedrast VALUES
  (1, ST_AddBand(ST_MakeEmptyRaster(90, 50, -130.05, 47.05, 0.1, -0.1, 0, 0, 4326),
                 '8BUI'::text, 17, 255)),
  (2, ST_AddBand(ST_MakeEmptyRaster(90, 50, -121.05, 47.05, 0.1, -0.1, 0, 0, 4326),
                 '8BUI'::text, 42, 255));

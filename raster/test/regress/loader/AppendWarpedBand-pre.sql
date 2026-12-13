-- Projected.tif warped to the 117 km grid in EPSG:3857 spans 9 by 7 pixels.
CREATE TABLE loadedrast (rast raster NOT NULL);
INSERT INTO loadedrast
SELECT ST_AddBand(ST_MakeEmptyRaster(9, 7, -14508000, 5967000, 117000, -117000, 0, 0, 3857),
                  '8BUI'::text, 17, 255);

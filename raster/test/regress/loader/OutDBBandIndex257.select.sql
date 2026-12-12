SET postgis.enable_outdb_rasters = true;
SET postgis.gdal_enabled_drivers = 'GTiff';
SELECT ST_Value(rast, 1, 1, 1) FROM loadedrast;

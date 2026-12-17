-- Base tiles consisting entirely of NODATA are skipped by default.
SELECT count(*) FROM loadedrast;
SELECT count(*) FROM pg_constraint WHERE conrelid = 'loadedrast'::regclass AND contype = 'c';
SELECT ST_Value(rast, 1, 1, 1), ST_BandNoDataValue(rast, 1)
FROM o_2_loadedrast;
SELECT overview_factor FROM raster_overviews WHERE r_table_name = 'loadedrast';

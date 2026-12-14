SELECT 'base', count(*) > 1, ST_SameAlignment(rast),
       bool_and(ST_SRID(rast) = 3857), bool_and(ST_BandNoDataValue(rast) = 17)
FROM loadedrast;

SELECT 'overview', count(*) > 1, ST_SameAlignment(rast),
       bool_and(ST_SRID(rast) = 3857), bool_and(ST_BandNoDataValue(rast) = 17),
       min(ST_ScaleX(rast)) = (SELECT 2 * min(ST_ScaleX(rast)) FROM loadedrast)
FROM o_2_loadedrast;

SELECT 'registered', same_alignment, srid
FROM raster_columns WHERE r_table_name = 'loadedrast';

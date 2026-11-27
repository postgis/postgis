SELECT r_table_name, srid, blocksize_x, blocksize_y, same_alignment
FROM raster_columns
WHERE r_table_name IN ('loadedrast', 'o_2_loadedrast')
ORDER BY r_table_name;
SELECT count(*), min(ST_UpperLeftX(rast)), max(ST_UpperLeftX(rast))
FROM loadedrast;
SELECT count(*), min(ST_UpperLeftX(rast)), max(ST_UpperLeftX(rast))
FROM o_2_loadedrast;
SELECT DISTINCT (ST_UpperLeftX(rast)::int % 20)
FROM o_2_loadedrast
ORDER BY 1;

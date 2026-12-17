-- Exclude the trailing cells of the first input and the leading cells
-- of the shifted input. Every retained pixel remains 100 without NODATA.
SELECT ST_UpperLeftX(rast), ST_UpperLeftY(rast), ST_BandNoDataValue(rast, 1), ST_DumpValues(rast, 1)
FROM o_3_loadedrast
ORDER BY ST_UpperLeftX(rast);

-- Only the first input contributes at 12x, only the second at 22x.
-- Neither contributes at 16x. Leave that table empty for later appends.
SELECT (SELECT count(*) FROM o_12_loadedrast), (SELECT count(*) FROM o_16_loadedrast),
       (SELECT count(*) FROM o_22_loadedrast);
SELECT count(*) FROM pg_constraint WHERE conrelid = 'o_16_loadedrast'::regclass AND contype = 'c';
SELECT o.overview_factor, c.srid, c.scale_x, c.scale_y
FROM raster_overviews o JOIN raster_columns c
  ON (o.o_table_schema, o.o_table_name) = (c.r_table_schema, c.r_table_name)
WHERE o.r_table_name = 'loadedrast'
ORDER BY o.overview_factor;

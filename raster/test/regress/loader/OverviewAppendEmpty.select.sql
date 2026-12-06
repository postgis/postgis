-- The last file contributes no tiles. Apply -C to the earlier batch and
-- register only the overview that actually has rows.
SELECT r_table_name, srid, scale_x, scale_y
FROM raster_columns
WHERE r_table_name IN ('loadedrast', 'o_16_loadedrast', 'o_20_loadedrast')
ORDER BY r_table_name;
SELECT overview_factor FROM raster_overviews WHERE r_table_name = 'loadedrast';
SELECT count(*) FROM pg_constraint WHERE conrelid = 'o_20_loadedrast'::regclass AND contype = 'c';

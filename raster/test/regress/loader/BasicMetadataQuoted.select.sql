SELECT count(*), pg_typeof("rast""col")::text, pg_typeof("file""col")::text, pg_typeof("bad""col")::text FROM loadedrast GROUP BY pg_typeof("rast""col")::text, pg_typeof("file""col")::text, pg_typeof("bad""col")::text;
SELECT
	"file""col" = 'Metadata.tif',
	"bad""col"->>'POSTGIS_TEST' = 'metadata',
	"bad""col"->'IMAGE_STRUCTURE'->>'INTERLEAVE' = 'PIXEL',
	"bad""col"->>'EXIF_DateTimeOriginal' = '2026:06:01 12:34:56'
FROM loadedrast;
SELECT
	o."bad""col" ? 'EXIF_DateTimeOriginal',
	o."bad""col" = l."bad""col"
FROM o_2_loadedrast o, loadedrast l;
SELECT string_agg(r_table_name || '.' || r_raster_column, ', ' ORDER BY r_table_name)
FROM raster_columns
WHERE r_table_name IN ('loadedrast', 'o_2_loadedrast')
  AND r_raster_column = 'rast"col';
SELECT string_agg(indexname, ', ' ORDER BY indexname)
FROM pg_indexes
WHERE schemaname = 'public'
  AND tablename IN ('loadedrast', 'o_2_loadedrast')
  AND indexname LIKE '%_gist';

SELECT count(*), pg_typeof(gdal_metadata)::text FROM loadedrast GROUP BY pg_typeof(gdal_metadata)::text;
SELECT
	gdal_metadata->>'POSTGIS_TEST' = 'metadata',
	gdal_metadata->>'PATH_TEST' = $$c:\temp\new$$,
	gdal_metadata->'IMAGE_STRUCTURE'->>'INTERLEAVE' = 'PIXEL',
	gdal_metadata->>'EXIF_DateTimeOriginal' = '2026:06:01 12:34:56',
	length(gdal_metadata->>'EXIF_GPSLatitude') > 0,
	length(gdal_metadata->>'EXIF_GPSLongitude') > 0,
	(ST_BandMetadata(rast, 1)).isoutdb,
	gdal_metadata->>'xml:XMP' = '<x:xmpmeta xmlns:x="adobe:ns:meta/"><rdf:RDF/></x:xmpmeta>'
FROM loadedrast;
SELECT file_id FROM loadedrast;

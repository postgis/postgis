SELECT 'base', file_id, count(*), md->>'SOURCE',
       md->'CUSTOM_DOMAIN'->>'DOMAIN_TAG', count(DISTINCT md)
FROM loadedrast
GROUP BY file_id, 4, 5
ORDER BY file_id;

SELECT 'ov2', file_id, count(*), md->>'SOURCE',
       md->'CUSTOM_DOMAIN'->>'DOMAIN_TAG', count(DISTINCT md)
FROM o_2_loadedrast
GROUP BY file_id, 4, 5
ORDER BY file_id;

SELECT 'ov_matches_base',
       bool_and(EXISTS (
           SELECT 1
           FROM loadedrast b
           WHERE b.file_id = o.file_id
             AND b.md = o.md
       ))
FROM o_2_loadedrast o;

SELECT 'raw_domains',
       bool_and(trim(both E' \r\n' FROM md->>'XML:TEST') = '<doc a="b">value</doc>'
            AND md->'JSON:TEST' = '{"k":"a=b"}'::jsonb)
FROM loadedrast;

SELECT 'empty_default', NOT md ? '', md->'IMAGE_STRUCTURE'->>'INTERLEAVE'
FROM metadata_mixed WHERE rid = 1;

SELECT 'mixed_sources', ST_NumBands(rast), md ? '', md ? 'message', md ? 'json:data'
FROM metadata_mixed ORDER BY rid;

SELECT 'encodings', count(gdal_metadata), count(DISTINCT gdal_metadata)
FROM metadata_domains;

SELECT 'default_exif', gdal_metadata->>'EXIF_DateTimeOriginal',
       gdal_metadata->'message' = $$"S\u00e3o Paulo \ud83c\udf0d \"a=b\" O'Brien\\path\ttab\nline\rend"$$::jsonb,
       gdal_metadata @> '{"EXIF_DateTimeOriginal":"2026:06:02 01:23:45","EXIF_Make":"Test camera"}',
       NOT (gdal_metadata ?| ARRAY['', 'EXIF'])
FROM metadata_domains WHERE rid = 1;

-- A listed domain reserves its name only if the loader writes it.
SELECT 'unreserved_tags', gdal_metadata @>
       '{"SUBDATASETS":"EXIF tag","DERIVED_SUBDATASETS":"default tag","EMPTY_DOMAIN":"ordinary tag"}'
FROM metadata_domains WHERE rid = 1;

SELECT 'json_domains',
       gdal_metadata->'json:data' = $${"k":"a=b","n":12345678901234567890.125,"a":[true,null,"\u6771\u4eac","\ud83c\udf0d"]}$$::jsonb,
       gdal_metadata->'json:literal' = '{"_x005F_x00E9_":["_x005F_x00E9_","_x005F_x00E9_"]}'::jsonb,
       gdal_metadata->>'json:invalid' = '{"k":"a=b",}',
       gdal_metadata->>'json:nul' = $${"k":"\u0000"}$$,
       gdal_metadata->>'json:surrogate' = $$"\ud800"$$
FROM metadata_domains WHERE rid = 1;

SELECT 'arrays',
       gdal_metadata->'xml:multi' = '["a=one","b=two"]'::jsonb,
       gdal_metadata->'json:multi' = '["a=one","b=two"]'::jsonb,
       gdal_metadata->'RAW' = '["[1,2]"]'::jsonb,
       gdal_metadata->'EMPTY_KEY' = '["=value"]'::jsonb,
       gdal_metadata->'DUP' = '["a=1=one","a=2=two"]'::jsonb
FROM metadata_domains WHERE rid = 1;
DROP TABLE metadata_mixed, metadata_domains;

-- JPEG exposes EXIF in the default domain, while GeoTIFF names it EXIF.
SELECT 'exif_root', count(*),
       bool_and(gdal_metadata->>'EXIF_DateTimeOriginal' IS NOT DISTINCT FROM '2026:06:01 12:34:56'),
       bool_and(gdal_metadata @> '{"EXIF_DateTimeOriginal":"2026:06:01 12:34:56"}'
                AND NOT (gdal_metadata ?| ARRAY['', 'EXIF']))
FROM metadata_layouts WHERE filename IN ('Metadata.tif', 'MetadataJPEG.jpg');

SELECT label, gdal_metadata = expected.md::jsonb
FROM metadata_layouts JOIN (VALUES
    ('MetadataCollisionDefault.vrt', 'default_collision',
     '{"":{"IMAGE_STRUCTURE":"default tag","COMMENT":"keep under default"},"IMAGE_STRUCTURE":{"INTERLEAVE":"PIXEL"},"EXIF_Make":"Test camera"}'),
    ('MetadataCollisionExif.vrt', 'exif_collision',
     '{"":{"EXIF":"default tag","COMMENT":"keep under default"},"IMAGE_STRUCTURE":{"INTERLEAVE":"PIXEL"},"EXIF":{"IMAGE_STRUCTURE":"EXIF tag","EXIF_Make":"Test camera"}}'),
    ('MetadataRawFlattenable.vrt', 'raw_flattenable_domains',
     '{"":["[1,2]"],"EXIF":["a=1=one","a=2=two"]}')
) AS expected(filename, label, md) USING (filename)
ORDER BY label;
DROP TABLE metadata_layouts;

SELECT 'long_tbl_gist', count(*)
FROM pg_index i
JOIN pg_class idx ON idx.oid = i.indexrelid
JOIN pg_am am ON am.oid = idx.relam
WHERE i.indrelid = to_regclass(quote_ident(repeat('t', 63)))
  AND am.amname = 'gist';

SELECT 'gist_tbl_gist', count(*)
FROM pg_index i
JOIN pg_class idx ON idx.oid = i.indexrelid
JOIN pg_am am ON am.oid = idx.relam
WHERE i.indrelid = to_regclass(quote_ident(repeat('u', 53) || '_rast_gist'))
  AND am.amname = 'gist';

SELECT 'ov_prefix_base_gist', count(*)
FROM pg_index i
JOIN pg_class idx ON idx.oid = i.indexrelid
JOIN pg_am am ON am.oid = idx.relam
WHERE i.indrelid = to_regclass(quote_ident(repeat('o_2_', 14)))
  AND am.amname = 'gist';

SELECT 'ov_prefix_child_gist', count(*)
FROM pg_index i
JOIN pg_class idx ON idx.oid = i.indexrelid
JOIN pg_am am ON am.oid = idx.relam
WHERE i.indrelid = to_regclass(quote_ident(repeat('o_2_', 15)))
  AND am.amname = 'gist';

SELECT 'legacy_54_gist', count(*), min(idx.relname) = repeat('t', 54) || '_rast_gis'
FROM pg_index i
JOIN pg_class idx ON idx.oid = i.indexrelid
JOIN pg_am am ON am.oid = idx.relam
WHERE i.indrelid = to_regclass(quote_ident(repeat('t', 54)))
  AND am.amname = 'gist';

SELECT 'pkey_58_gist', count(*)
FROM pg_index i
JOIN pg_class idx ON idx.oid = i.indexrelid
JOIN pg_am am ON am.oid = idx.relam
WHERE i.indrelid = to_regclass(quote_ident(repeat('p', 58)))
  AND am.amname = 'gist';

SELECT 'ov_collide_base_gist', count(*)
FROM pg_index i
JOIN pg_class idx ON idx.oid = i.indexrelid
JOIN pg_am am ON am.oid = idx.relam
WHERE i.indrelid = to_regclass(quote_ident(repeat('o_2_', 14) || 'o_2'))
  AND am.amname = 'gist';

SELECT 'ov_collide_child_gist', count(*)
FROM pg_index i
JOIN pg_class idx ON idx.oid = i.indexrelid
JOIN pg_am am ON am.oid = idx.relam
WHERE i.indrelid = to_regclass(quote_ident(repeat('o_2_', 15) || 'o_2'))
  AND am.amname = 'gist';

DO $$
BEGIN
	EXECUTE 'DROP TABLE ' || quote_ident(repeat('o_2_', 15) || 'o_2');
	EXECUTE 'DROP TABLE ' || quote_ident(repeat('o_2_', 14) || 'o_2');
	EXECUTE 'DROP TABLE ' || quote_ident(repeat('o_2_', 15));
	EXECUTE 'DROP TABLE ' || quote_ident(repeat('o_2_', 14));
	EXECUTE 'DROP TABLE ' || quote_ident(repeat('p', 58));
	EXECUTE 'DROP TABLE ' || quote_ident(repeat('t', 54));
	EXECUTE 'DROP TABLE ' || quote_ident(repeat('t', 63));
	EXECUTE 'DROP TABLE ' || quote_ident(repeat('u', 53) || '_rast_gist');
END $$;
DROP TABLE o_2_loadedrast, loadedrast;

SELECT 'default_c_col', data_type
FROM information_schema.columns
WHERE table_schema = current_schema()
  AND table_name = 'metadata_default_c'
  AND column_name = 'metadata';

SELECT 'default_c_rows', rid, metadata->>'SOURCE'
FROM metadata_default_c
ORDER BY rid;

SELECT 'legacy_no_md_rows', count(*),
       NOT EXISTS (
           SELECT 1 FROM information_schema.columns
           WHERE table_schema = current_schema()
             AND table_name = 'metadata_legacy_no_md'
             AND column_name = 'metadata'
       )
FROM metadata_legacy_no_md;

SELECT 'opt_out_no_md', count(*)
FROM information_schema.columns
WHERE table_schema = current_schema()
  AND table_name = 'metadata_no_md'
  AND column_name IN ('metadata', 'custom_md');

SELECT 'opt_out_fast', count(*)
FROM information_schema.columns
WHERE table_schema = current_schema()
  AND table_name = 'metadata_fast'
  AND column_name = 'metadata';

DROP TABLE metadata_default_c, metadata_no_md, metadata_fast, metadata_legacy_no_md;

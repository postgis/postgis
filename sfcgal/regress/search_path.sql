-- current_schema() is public for the harness search_path=public,gis, even when
-- PostGIS is installed in gis; use the visible geometry type to find its schema.
-- The wrapper can then call its helpers with that schema off the path.
SELECT n.nspname AS sfcgal_schema
FROM pg_type t
JOIN pg_namespace n ON n.oid = t.typnamespace
WHERE t.typname = 'geometry'
  AND pg_type_is_visible(t.oid) \gset
BEGIN;
SET LOCAL search_path = pg_catalog;
SELECT :"sfcgal_schema".ST_AsText(:"sfcgal_schema".ST_3DIntersection(
    'POINT Z (1 2 3)':::"sfcgal_schema".geometry,
    'POINT Z (1 2 3)':::"sfcgal_schema".geometry)) = 'POINT Z (1 2 3)';
ROLLBACK;

SET search_path = sec120_shadow, public;
-- Qualify these calls with the harness-selected schema; non-public installs
-- must not accidentally pass by resolving PostGIS from public.
-- Six decimals: the last digits depend on the PROJ version of this branch's CI image.
SELECT :schema ST_AsText(:schema ST_Transform('SRID=4326;POINT(1 2)':: :schema geometry, 3857), 6);

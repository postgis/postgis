SET search_path = sec120_shadow, public;
SELECT ST_AsText(ST_Transform('SRID=4326;POINT(1 2)'::public.geometry, 3857), 6);

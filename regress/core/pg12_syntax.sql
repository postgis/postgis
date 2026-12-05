-- Cases that need PostgreSQL 12 syntax or settings.
BEGIN;
CREATE TABLE extent_include (key_geom geometry, included_geom geometry);
INSERT INTO extent_include VALUES (ST_MakePoint(1, 2), ST_MakePoint(3, 4));
CREATE INDEX ON extent_include USING GiST (key_geom) INCLUDE (included_geom);
SELECT 'GT-968.' || col, _postgis_index_extent('extent_include', col)
FROM (VALUES ('key_geom'), ('included_geom')) AS cases(col)
ORDER BY col;
ROLLBACK;

-- The legacy C declaration can only be installed by a superuser.
DO $$
DECLARE
  bounds geometry := 'SRID=3857;LINESTRING(0 0,100 100)';
BEGIN
  IF (SELECT rolsuper FROM pg_roles WHERE rolname = current_user) THEN
    EXECUTE format(
      'CREATE FUNCTION pg_temp.tile_envelope_legacy(int, int, int, geometry)
       RETURNS geometry AS %L, %L LANGUAGE C IMMUTABLE STRICT',
      (SELECT probin FROM pg_proc WHERE oid = 'st_tileenvelope(int,int,int,geometry,float8)'::regprocedure),
      'ST_TileEnvelope');
    PERFORM set_config('plan_cache_mode', 'force_generic_plan', true);
    IF (SELECT bool_and(ST_AsEWKT(pg_temp.tile_envelope_legacy(1, 0, 0, bounds))
            IS NOT DISTINCT FROM ST_AsEWKT(ST_TileEnvelope(1, 0, 0, bounds, 0)))
        FROM generate_series(1, 2)) IS DISTINCT FROM true THEN
      RAISE EXCEPTION 'The legacy tile envelope must use zero margin';
    END IF;
    DROP FUNCTION pg_temp.tile_envelope_legacy(int, int, int, geometry);
  END IF;
END
$$;

-- Preserve each SRID conversion notice even with a cacheable call site.
SET plan_cache_mode = force_generic_plan;
PREPARE envelope_notice(int) AS
  SELECT '262', ST_SRID(ST_MakeEnvelope(0, 0, 1, 1, $1))
  FROM generate_series(1, 2);
EXECUTE envelope_notice(-1);
DEALLOCATE envelope_notice;
RESET plan_cache_mode;

-- The input geometry datum must remain unchanged when its point array is scrolled.
WITH input AS MATERIALIZED (
  SELECT 'LINESTRING(0 0, 10 0, 5 5, 0 0)'::geometry AS geom
), before AS (
  SELECT geom, ST_AsEWKT(geom) AS wkt FROM input
), call AS (
  SELECT geom, wkt, ST_Scroll(geom, 'POINT(5 5)'::geometry) AS result FROM before
)
SELECT ST_AsEWKT(result), ST_AsEWKT(geom) = wkt FROM call;

-- The input BOX2D datum must remain unchanged after clipping.
WITH input AS MATERIALIZED (
  SELECT 'BOX3D(0 0,10 10)'::box3d::box2d AS box
), before AS (
  SELECT box, box::text AS box_text FROM input
), call AS (
  SELECT box, box_text,
         ST_ClipByBox2D(ST_MakeEnvelope(0,0,10,10), box) AS result
  FROM before
)
SELECT result::box2d, box::text = box_text FROM call;

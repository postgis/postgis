-- #1329: box3d SRID accessors and ST_Extent / ST_3DExtent keep_srid overloads
SELECT 'srid_default', ST_SRID('BOX3D(1 2 3,4 5 6)'::box3d);
SELECT 'srid_parsed', ST_SRID('SRID=4326;BOX3D(1 2 3,4 5 6)'::box3d);
SELECT 'set_srid', ST_SRID(b), b::text
FROM (SELECT ST_SetSRID('BOX3D(1 2 3,4 5 6)'::box3d, 3857) AS b) t;
SELECT 'set_srid_clamped', ST_SRID(ST_SetSRID('BOX3D(1 2 3,4 5 6)'::box3d, -5));

-- 1-arg forms keep their existing return types
SELECT 'type_1arg', pg_typeof(ST_Extent('POINT(1 2)'::geometry)), pg_typeof(ST_3DExtent('POINT Z(1 2 3)'::geometry));

-- 2-arg ST_Extent(geometry, keep_srid) -> box3d (XY only, Z zeroed)
SELECT 'extent_keep',
       pg_typeof(b),
       ST_SRID(b),
       b::text
FROM (
  SELECT ST_Extent(g, true) AS b
  FROM (VALUES ('SRID=4326;POINT Z(1 5 9)'::geometry),
               (NULL::geometry),
               ('SRID=4326;POINT EMPTY'::geometry),
               ('SRID=4326;POINT Z(4 2 -3)'::geometry)) AS v(g)
) t;

SELECT 'extent_strip',
       ST_SRID(b),
       b::text
FROM (
  SELECT ST_Extent(g, false) AS b
  FROM (VALUES ('SRID=4326;POINT Z(1 5 9)'::geometry),
               ('SRID=3857;POINT Z(4 2 -3)'::geometry)) AS v(g)
) t;

SELECT 'extent_all_empty',
       ST_Extent(g, true) IS NULL
FROM (VALUES (NULL::geometry), ('SRID=4326;POINT EMPTY'::geometry)) AS v(g);

SELECT 'extent_mixed_err',
       ST_Extent(g, true)
FROM (VALUES ('SRID=4326;POINT(1 2)'::geometry),
             ('SRID=3857;POINT(3 4)'::geometry)) AS v(g);

SELECT 'extent_null_flag',
       ST_Extent(g, NULL::boolean)
FROM (VALUES ('SRID=4326;POINT(1 2)'::geometry)) AS v(g);

-- 2-arg ST_3DExtent(geometry, keep_srid) -> box3d (XYZ preserved)
SELECT '3dextent_keep',
       pg_typeof(b),
       ST_SRID(b),
       b::text
FROM (
  SELECT ST_3DExtent(g, true) AS b
  FROM (VALUES ('SRID=3857;POINT Z(1 5 9)'::geometry),
               (NULL::geometry),
               ('SRID=3857;POINT Z(4 2 -3)'::geometry)) AS v(g)
) t;

SELECT '3dextent_strip',
       ST_SRID(b),
       b::text
FROM (
  SELECT ST_3DExtent(g, false) AS b
  FROM (VALUES ('SRID=4326;POINT Z(1 5 9)'::geometry),
               ('SRID=3857;POINT Z(4 2 -3)'::geometry)) AS v(g)
) t;

SELECT '3dextent_mixed_err',
       ST_3DExtent(g, true)
FROM (VALUES ('SRID=4326;POINT Z(1 2 3)'::geometry),
             ('SRID=3857;POINT Z(4 5 6)'::geometry)) AS v(g);

-- ST_CombineBBox / 1-arg aggregates error on mixed SRIDs
SELECT 'combine_same',
       ST_SRID(ST_CombineBBox('SRID=4326;BOX3D(0 0 0,1 1 1)'::box3d, 'SRID=4326;POINT(2 2 2)'::geometry)),
       ST_SRID(ST_CombineBBox('SRID=4326;BOX3D(0 0 0,1 1 1)'::box3d, 'SRID=4326;BOX3D(2 2 2,3 3 3)'::box3d));

SELECT 'combine_mixed_geom_err',
       ST_CombineBBox('SRID=4326;BOX3D(0 0 0,1 1 1)'::box3d, 'SRID=3857;POINT(2 2 2)'::geometry);

SELECT 'combine_mixed_box_err',
       ST_CombineBBox('SRID=4326;BOX3D(0 0 0,1 1 1)'::box3d, 'SRID=3857;BOX3D(2 2 2,3 3 3)'::box3d);

SELECT 'extent_1arg_mixed_err',
       ST_Extent(g)
FROM (VALUES ('SRID=4326;POINT(1 2)'::geometry),
             ('SRID=3857;POINT(3 4)'::geometry)) AS v(g);

SELECT '3dextent_1arg_mixed_err',
       ST_3DExtent(g)
FROM (VALUES ('SRID=4326;POINT Z(1 2 3)'::geometry),
             ('SRID=3857;POINT Z(4 5 6)'::geometry)) AS v(g);

-- Disambiguate box2d calls when both geometry and box3d overloads exist
SELECT 'box2d_setsrid',
       pg_typeof(ST_SetSRID(ST_Extent('POINT(1 2)'::geometry), 4326)),
       ST_AsEWKT(ST_SetSRID(ST_Extent('POINT(1 2)'::geometry), 4326)),
       ST_SRID('BOX(1 2,3 4)'::box2d),
       ST_AsEWKT(ST_SetSRID('BOX(1 2,3 4)'::box2d, 4326)),
       ST_SetSRID(NULL::box2d, 4326) IS NULL,
       ST_SRID(NULL::box2d) IS NULL;

-- Parallel aggregate combine check
BEGIN;
CREATE TEMP TABLE t1329_par AS
SELECT i, ST_SetSRID(ST_MakePoint(i, i + 1, i + 2), 4326) AS g
FROM generate_series(1, 200) AS i;

CREATE TEMP TABLE t1329_par_mixed AS
SELECT i, ST_SetSRID(ST_MakePoint(i, i + 1, i + 2), CASE WHEN i % 2 = 0 THEN 4326 ELSE 3857 END) AS g
FROM generate_series(1, 200) AS i;

SET LOCAL parallel_setup_cost = 0;
SET LOCAL parallel_tuple_cost = 0;
SET LOCAL min_parallel_table_scan_size = 0;
SET LOCAL max_parallel_workers_per_gather = 2;

SELECT 'par_extent', ST_Extent(g, true)::text FROM t1329_par;
SELECT 'par_3dextent', ST_3DExtent(g, true)::text FROM t1329_par;
SELECT 'par_extent_strip', ST_Extent(g, false)::text FROM t1329_par_mixed;
SELECT 'par_3dextent_strip', ST_3DExtent(g, false)::text FROM t1329_par_mixed;
COMMIT;
DROP TABLE t1329_par;
DROP TABLE t1329_par_mixed;

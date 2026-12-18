-- #4400: slice a triangle at an interior elevation and at its flat edge.
SELECT 'contour.single', id, value, ST_AsEWKT(geom)
FROM ST_Contour('SRID=3857;TIN Z (((0 0 0,2 0 2,0 2 2,0 0 0)))'::geometry, 1)
ORDER BY id;

-- Default parameters (level_interval => 100, level_base => 0).
SELECT 'contour.defaults', id, value, ST_AsText(geom)
FROM ST_Contour('TIN Z (((0 0 0,2 0 200,0 2 200,0 0 0)))'::geometry)
ORDER BY id;

-- Two triangles give one connected contour at each elevation.
WITH result AS (
  SELECT * FROM ST_Contour(
    'TIN Z (((0 0 -2,4 0 2,4 4 2,0 0 -2)),((0 0 -2,4 4 2,0 4 -2,0 0 -2)))'::geometry, 1)
)
SELECT 'contour.joined', id, value, ST_NumGeometries(geom), ST_NPoints(geom),
       ST_Equals(geom, ST_MakeLine(ST_MakePoint(value+2,0),ST_MakePoint(value+2,4)))
FROM result ORDER BY id;

-- The horizontal edge is emitted once even with reversed and duplicate faces.
SELECT 'contour.shared', id, value, ST_NumGeometries(geom), ST_NPoints(geom),
       ST_Equals(geom, 'LINESTRING(0 0,4 0)')
FROM ST_Contour(
  'TIN Z (((0 0 0,4 0 0,2 2 1,0 0 0)),((4 0 0,0 0 0,2 -2 -1,4 0 0)),((4 0 0,0 0 0,2 2 1,4 0 0)))'::geometry, 1);

-- A contour hits a triangle vertex once and continues along the opposite edge.
SELECT 'contour.vertex', id, value, ST_NPoints(geom), ST_Equals(geom,'LINESTRING(4 0,0 2)')
FROM ST_Contour('TIN Z (((0 0 -1,4 0 0,0 4 1,0 0 -1)))'::geometry, 1);

SELECT 'contour.flat', count(*)
FROM ST_Contour('TIN Z (((0 0 5,4 0 5,0 4 5,0 0 5)))'::geometry, 1);
SELECT 'contour.flat_poly_interval', count(*)
FROM ST_Contour('TIN Z (((0 0 5,4 0 5,0 4 5,0 0 5)))'::geometry, 1, polygonize => true);
SELECT 'contour.flat_poly_fixed', id, value, ST_AsText(geom)
FROM ST_Contour('TIN Z (((0 0 5,4 0 5,0 4 5,0 0 5)))'::geometry, fixed_levels => ARRAY[0.0, 10.0], polygonize => true);

SELECT 'contour.empty', count(*) FROM ST_Contour('TIN EMPTY'::geometry, 1);
SELECT 'contour.null', count(*) FROM ST_Contour(NULL::geometry, 1);
SELECT 'contour.zm', id, value, ST_Zmflag(geom), ST_SRID(geom)
FROM ST_Contour('SRID=4326;TIN ZM (((0 0 0 6,4 0 2 8,0 4 2 9,0 0 0 6)))'::geometry, 2);

-- One row per elevation for separated components and across large gaps in Z.
SELECT 'contour.separated', id, value, ST_NumGeometries(geom)
FROM ST_Contour(
  'TIN Z (((0 0 0,2 0 1,0 2 1,0 0 0)),((4 0 0,6 0 1,4 2 1,4 0 0)),((8 0 100000000000,10 0 100000000001,8 2 100000000001,8 0 100000000000)))'::geometry, 1)
ORDER BY id;

SELECT 'contour.decimal', id, value, ST_Equals(geom,'LINESTRING(4 0,0 4)')
FROM ST_Contour('TIN Z (((0 0 0.4,4 0 0.5,0 4 0.5,0 0 0.4)))'::geometry, 0.1);

-- The rounded level 3 * 0.1 is strictly above the float8 value of 0.3.
SELECT 'contour.decimal_boundary', count(*)
FROM ST_Contour('TIN Z (((0 0 0.1,4 0 0.3,0 4 0.3,0 0 0.1)))'::geometry, 0.1);

-- level_base offsets contour elevations (level_base + k * level_interval).
SELECT 'contour.base_line', id, value, ST_Equals(geom, ST_MakeLine(ST_MakePoint((value+15)/4.0,0), ST_MakePoint(0,(value+15)/4.0)))
FROM ST_Contour('TIN Z (((0 0 -15,10 0 25,0 10 25,0 0 -15)))'::geometry, level_interval => 10, level_base => 3)
ORDER BY id;

-- fixed_levels sorts, deduplicates, skips NULLs, and ignores interval/base.
SELECT 'contour.fixed_line', id, value, ST_AsText(geom)
FROM ST_Contour('TIN Z (((0 0 0,4 0 4,0 4 4,0 0 0)))'::geometry,
  level_interval => -5, level_base => 'NaN'::float8,
  fixed_levels => ARRAY[3.0, NULL::float8, 1.0, 3.0])
ORDER BY id;

-- All-NULL fixed_levels falls back to level_interval and level_base.
SELECT 'contour.fixed_allnull', id, value
FROM ST_Contour('TIN Z (((0 0 0,2 0 2,0 2 2,0 0 0)))'::geometry,
  level_interval => 1, level_base => 0.5, fixed_levels => ARRAY[NULL::float8])
ORDER BY id;

-- Single fixed level emits line contours, but zero polygon bands.
SELECT 'contour.fixed_single_line', id, value, ST_AsText(geom)
FROM ST_Contour('TIN Z (((0 0 0,2 0 2,0 2 2,0 0 0)))'::geometry, fixed_levels => ARRAY[1.0]);
SELECT 'contour.fixed_single_poly', count(*)
FROM ST_Contour('TIN Z (((0 0 0,2 0 2,0 2 2,0 0 0)))'::geometry, fixed_levels => ARRAY[1.0], polygonize => true);

-- Polygonize interval mode matches GDAL below-min / interior / above-max bands and ELEV_FIELD_MIN.
SELECT 'contour.poly_base', id, value, round(ST_Area(geom)::numeric, 6), ST_Dimension(geom), ST_Zmflag(geom), ST_SRID(geom)
FROM ST_Contour('SRID=3857;TIN Z (((0 0 -15,10 0 25,0 10 25,0 0 -15)))'::geometry,
  level_interval => 10, level_base => 3, polygonize => true)
ORDER BY id;

-- Polygonize hill with hole and area conservation across all bands.
WITH hill AS (
  SELECT 'TIN Z (
    ((0 0 0,12 0 0,6 6 3,0 0 0)),
    ((12 0 0,12 12 0,6 6 3,12 0 0)),
    ((12 12 0,0 12 0,6 6 3,12 12 0)),
    ((0 12 0,0 0 0,6 6 3,0 12 0)))'::geometry AS terrain
),
bands AS (
  SELECT id, value, geom
  FROM hill CROSS JOIN LATERAL ST_Contour(terrain, level_interval => 1, polygonize => true)
)
SELECT 'contour.poly_hill', count(*), bool_and(ST_IsValid(geom)),
       round(sum(ST_Area(geom))::numeric, 6)
FROM bands;

-- Polygonize fixed_levels forms bands between consecutive sorted fixed levels.
WITH hill AS (
  SELECT 'TIN Z (
    ((0 0 0,12 0 0,6 6 3,0 0 0)),
    ((12 0 0,12 12 0,6 6 3,12 0 0)),
    ((12 12 0,0 12 0,6 6 3,12 12 0)),
    ((0 12 0,0 0 0,6 6 3,0 12 0)))'::geometry AS terrain
)
SELECT 'contour.poly_fixed', id, value, ST_AsText(ST_Normalize(geom)), ST_IsValid(geom)
FROM hill CROSS JOIN LATERAL ST_Contour(
  terrain, fixed_levels => ARRAY[2.0, NULL::float8, 1.0], polygonize => true)
ORDER BY id;

-- Flat terrace at an exact contour boundary partitions without overlapping adjacent bands.
WITH terrace AS (
  SELECT 'TIN Z (
    ((0 0 0,1 0 10,0 1 0,0 0 0)),((1 0 10,1 1 10,0 1 0,1 0 10)),
    ((1 0 10,2 0 10,2 1 10,1 0 10)),((1 0 10,2 1 10,1 1 10,1 0 10)),
    ((2 0 10,3 0 20,2 1 10,2 0 10)),((3 0 20,3 1 20,2 1 10,3 0 20)))'::geometry AS tin
),
bands AS (
  SELECT id, value, geom FROM terrace CROSS JOIN LATERAL ST_Contour(tin, 10, polygonize => true)
)
SELECT 'contour.terrace', count(*),
       round(sum(ST_Area(geom))::numeric, 6),
       round(ST_Area(ST_Intersection((SELECT geom FROM bands WHERE id = 0),
                                     (SELECT geom FROM bands WHERE id = 1)))::numeric, 6)
FROM bands;

-- Out-of-range fixed_levels bands produce zero rows.
SELECT 'contour.poly_fixed_out', count(*)
FROM ST_Contour('TIN Z (((0 0 0,2 0 2,0 2 2,0 0 0)))'::geometry, fixed_levels => ARRAY[10.0, 20.0], polygonize => true);

-- Error cases.
SELECT * FROM ST_Contour('POINT Z(0 0 0)'::geometry, 1);
SELECT * FROM ST_Contour('TIN (((0 0,4 0,0 4,0 0)))'::geometry, 1);
SELECT * FROM ST_Contour(ST_GeomFromEWKB(decode(replace(encode(
  ST_AsEWKB('TIN Z (((0 0 0,4 0 1,0 4 1,0 0 0)))'::geometry, 'NDR'),'hex'),
  '000000000000f03f','000000000000f07f'),'hex')), 1);
SELECT * FROM ST_Contour('TIN EMPTY'::geometry, 0);
SELECT * FROM ST_Contour('TIN EMPTY'::geometry, -1);
SELECT * FROM ST_Contour('TIN EMPTY'::geometry, 'Infinity');
SELECT * FROM ST_Contour('TIN EMPTY'::geometry, 'NaN');
SELECT * FROM ST_Contour('TIN EMPTY'::geometry, 1, 'Infinity');
SELECT * FROM ST_Contour('TIN EMPTY'::geometry, 1, 'NaN');
SELECT * FROM ST_Contour('TIN EMPTY'::geometry, fixed_levels => ARRAY['NaN'::float8]);
SELECT * FROM ST_Contour('TIN EMPTY'::geometry, fixed_levels => ARRAY['Infinity'::float8]);
SELECT * FROM ST_Contour('TIN Z (((0 0 0,4 0 10,0 4 10,0 0 0)))'::geometry, 1e-9);
SELECT * FROM ST_Contour('TIN Z (((0 0 1e30,4 0 1.1e30,0 4 1.1e30,0 0 1e30)))'::geometry, 1);
SELECT * FROM ST_Contour('TIN Z (((0 0 1e30,1 0 1.0000000000000002e30,0 1 1.0000000000000002e30,0 0 1e30)))'::geometry, 1, 1e30);
SELECT * FROM ST_Contour('TIN Z (((0 0 -1.0000000000000002e30,1 0 -1e30,0 1 -1e30,0 0 -1.0000000000000002e30)))'::geometry, 1, -1e30);
SELECT 'contour.large_base_ok', id, value = 1.0000000000000002e30::float8, ST_Equals(geom, 'LINESTRING(1 0,0 1)')
FROM ST_Contour('TIN Z (((0 0 1e30,1 0 1.0000000000000002e30,0 1 1.0000000000000002e30,0 0 1e30)))'::geometry, 2e14, 1e30);
SELECT 'contour.dbl_max_ok', count(*)
FROM ST_Contour('TIN Z (((0 0 1.6e308,1 0 1.7e308,0 1 1.7e308,0 0 1.6e308)))'::geometry, 1e308);

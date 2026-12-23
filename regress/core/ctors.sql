-- Repeat all tests with the new function names.
-- postgis-users/2006-July/012764.html
SELECT ST_SRID(ST_Collect('SRID=32749;POINT(0 0)', 'SRID=32749;POINT(1 1)'));

SELECT ST_Collect('SRID=32749;POINT(0 0)', 'SRID=32740;POINT(1 1)');

SELECT '#534-1', ST_AsText(ST_AddGeometry('MULTIPOINT((0 0),(1 1))', 'POINT(2 2)'));
SELECT '#534-2', ST_AsText(ST_AddGeometry('MULTIPOLYGON(((0 0,0 1,1 1,0 0)))', 'POLYGON((2 2,2 3,3 3,2 2))'));
SELECT '#534-3', ST_AsText(ST_AddGeometry('MULTIPOINT((0 0),(1 1))', 'LINESTRING(2 2,3 3)'));
SELECT '#534-4', ST_AsEWKT(ST_AddGeometry('SRID=4326;MULTIPOINTZ((0 0 1),(1 1 2))', 'SRID=4326;POINTZ(2 2 3)'));
SELECT '#534-5', ST_AsText(ST_AddGeometry('GEOMETRYCOLLECTION(MULTIPOINT((0 0),(1 1)))', 'POINT(2 2)'));
SELECT '#534-6', ST_AddGeometry('POINT(0 0)', 'POINT(1 1)');
SELECT '#534-7', ST_AddGeometry('SRID=32749;MULTIPOINT((0 0))', 'SRID=32740;POINT(1 1)');
SELECT '#534-8', ST_AddGeometry('MULTIPOINTZ((0 0 1))', 'POINT(1 1)');
SELECT '#534-9', ST_AsText(ST_AddGeometry('COMPOUNDCURVE((0 0,1 1))', 'LINESTRING(1 1,2 2)'));
SELECT '#534-10', ST_AsText(ST_AddGeometry('COMPOUNDCURVE((0 0,1 1))', 'LINESTRING(5 5,6 6)'));
SELECT '#534-11', ST_AsText(ST_AddGeometry('CURVEPOLYGON((0 0,1 0,1 1,0 0))', 'LINESTRING(0.2 0.2,0.3 0.2,0.2 0.3,0.2 0.2)'));
SELECT '#534-12', ST_AsText(ST_AddGeometry('CURVEPOLYGON((0 0,1 0,1 1,0 0))', 'LINESTRING(2 2,3 3)'));
SELECT '#534-13', ST_AsText(ST_AddGeometry('CURVEPOLYGON((0 0,1 0,1 1,0 0))', 'LINESTRING(2 2,3 3,2 2)'));
SELECT '#534-14', ST_AsText(ST_AddGeometry('CURVEPOLYGON((0 0,1 0,1 1,0 0))', 'LINESTRING(2 2,2 2)'));
SELECT '#534-15', ST_AsText(ST_AddGeometry('COMPOUNDCURVE EMPTY', 'LINESTRING EMPTY'));
SELECT '#534-16', ST_AddGeometry(NULL, 'POINT(1 1)') IS NULL, ST_AddGeometry('MULTIPOINT((0 0))', NULL) IS NULL;
SELECT '#534-17', ST_AsText(ST_AddGeometry('MULTILINESTRING((0 0,1 1))', 'LINESTRING(2 2,3 3)'));
SELECT '#534-18', ST_AsEWKT(ST_AddGeometry('MULTIPOINTM((0 0 1))', 'POINTM(1 1 2)'));
SELECT '#534-19', ST_AddGeometry('MULTIPOINTM((0 0 1))', 'POINT(1 1)');
SELECT '#534-20', ST_AsText(ST_AddGeometry('MULTIPOINT EMPTY', 'POINT(1 1)'));
SELECT '#534-21', ST_XMax(postgis_getbbox(ST_AddGeometry('MULTIPOINT((0 0),(1 1))', 'POINT(5 7)'))) >= 5, postgis_getbbox(ST_AddGeometry('MULTIPOINT((0 0),(1 1))', 'POINT(5 7)'));
SELECT '#534-22', ST_AsEWKT(ST_AddGeometry('TIN Z (((0 0 0,0 1 0,1 0 0,0 0 0)))', 'TRIANGLE Z EMPTY'));
SELECT '#534-23', ST_AsText(ST_AddGeometry('POLYHEDRALSURFACE(((0 0 0,0 1 0,1 0 0,0 0 0)))', 'POLYGON Z EMPTY'));
SELECT '#534-24', ST_AsText(ST_AddGeometry('TIN(((0 0,0 1,1 0,0 0)))', 'TRIANGLE((1 0,1 1,0 1,1 0))'));
SELECT '#534-25', ST_AsText(ST_AddGeometry('POLYHEDRALSURFACE(((0 0 0,0 1 0,1 0 0,0 0 0)))', 'POLYGONZ((0 0 1,0 1 1,1 0 1,0 0 1))'));

select ST_asewkt(ST_makeline('SRID=3;POINT(0 0)', 'SRID=3;POINT(1 1)'));
select ST_makeline('POINT(0 0)', 'SRID=3;POINT(1 1)');

select 'ST_MakeLine1', ST_AsText(ST_MakeLine(
 'POINT(0 0)'::geometry,
 'LINESTRING(1 1, 10 0)'::geometry
));

-- postgis-devel/2016-February/025634.html for repeated point background
select 'ST_MakeLine_agg1', ST_AsText(ST_MakeLine(g)) from (
 values ('POINT(0 0)'),
        ('LINESTRING(1 1, 10 0)'),
        ('LINESTRING(10 0, 20 20)'),
        ('POINT(40 4)'),
        ('POINT(40 4)'),
        ('POINT(40 5)'),
        ('MULTIPOINT(40 5, 40 6, 40 6, 40 7)'),
        ('LINESTRING(40 7, 40 8)')
) as foo(g);

select 'ST_MakeLine_agg2', ST_AsText(ST_MakeLine(g)) from (
 values ('POINT(0 0)'),
        ('LINESTRING(0 0, 1 0)'),
        ('POINT(1 0)')
) as foo(g);

SELECT 'ST_MakeCurveLine1', ST_AsText(ST_MakeCurveLine(
  ST_MakePoint(1, 2), ST_MakePoint(3, 4), ST_MakePoint(5, 6)));

SELECT 'ST_MakeCurveLine2', ST_AsText(ST_MakeCurveLine(ARRAY[
  ST_MakePoint(1, 2), ST_MakePoint(3, 4), ST_MakePoint(5, 6),
  ST_MakePoint(7, 8), ST_MakePoint(9, 10)]));

SELECT 'ST_MakeCurveLineZM', ST_AsEWKT(ST_MakeCurveLine(ARRAY[
  'POINT ZM (0 0 1 5)'::geometry,
  'POINT ZM (1 1 2 6)'::geometry,
  'POINT ZM (2 0 3 7)'::geometry]));

SELECT 'ST_MakeCurveLineMixedZM', ST_AsEWKT(ST_MakeCurveLine(ARRAY[
  'POINT Z (0 0 1)'::geometry,
  'POINT M (1 1 7)'::geometry,
  'POINT (2 0)'::geometry]));

SELECT 'ST_MakeCurveLineNullArray', ST_MakeCurveLine(ARRAY[NULL]::geometry[]) IS NULL;
SELECT 'ST_MakeCurveLineNullArg', ST_MakeCurveLine('POINT(0 0)'::geometry, NULL::geometry, 'POINT(2 0)'::geometry) IS NULL;
SELECT 'ST_MakeCurveLineSkipNullSRID', ST_AsEWKT(ST_MakeCurveLine(ARRAY[
  NULL, 'SRID=4326;POINT(0 0)'::geometry, 'SRID=4326;POINT(1 1)'::geometry,
  NULL, 'SRID=4326;POINT(2 0)'::geometry]));
SELECT ST_MakeCurveLine(ARRAY['POINT(0 0)'::geometry, 'POINT(1 1)'::geometry]);
SELECT ST_MakeCurveLine(ARRAY[
  'POINT(0 0)'::geometry, 'POINT(1 1)'::geometry,
  'POINT(2 0)'::geometry, 'POINT(3 1)'::geometry]);
SELECT ST_MakeCurveLine(ARRAY['POINT(0 0)'::geometry, 'LINESTRING(1 1, 2 2)'::geometry, 'POINT(3 3)'::geometry]);
SELECT ST_MakeCurveLine(ARRAY['POINT EMPTY'::geometry, 'POINT(1 1)'::geometry, 'POINT(2 0)'::geometry]);
SELECT ST_MakeCurveLine(ARRAY['POINT(0 0)'::geometry, 'SRID=3;POINT(1 1)'::geometry, 'POINT(2 0)'::geometry]);

SELECT 'ST_MakeCompoundCurve1', ST_AsText(ST_MakeCompoundCurve(ARRAY[
  'CIRCULARSTRING(0 0,2 0,2 1,2 3,4 3)'::geometry,
  'LINESTRING(4 3,4 5,1 4,0 0)'::geometry]));

SELECT 'ST_MakeCompoundCurveNurbs', ST_AsText(ST_MakeCompoundCurve(ARRAY[
  'LINESTRING(0 0,1 1)'::geometry,
  'NURBSCURVE(2, (1 1, 2 3, 4 1))'::geometry]));

SELECT 'ST_MakeCompoundCurveEmptyArray', ST_MakeCompoundCurve(ARRAY[]::geometry[]) IS NULL;
SELECT 'ST_MakeCompoundCurveSingleNulls', ST_AsEWKT(ST_MakeCompoundCurve(ARRAY[
  NULL, 'SRID=4326;LINESTRING(0 0,1 1)'::geometry, NULL]));
SELECT 'ST_MakeCompoundCurveZ', ST_AsEWKT(ST_MakeCompoundCurve(ARRAY[
  'LINESTRING Z (0 0 0,1 1 2)'::geometry,
  'CIRCULARSTRING Z (1 1 2,2 2 3,3 1 2)'::geometry]));
SELECT ST_MakeCompoundCurve(ARRAY[
  'LINESTRING(0 0,1 1)'::geometry,
  'LINESTRING(2 2,3 3)'::geometry]);
SELECT ST_MakeCompoundCurve(ARRAY[
  'LINESTRING Z (0 0 0,1 1 0)'::geometry,
  'LINESTRING M (1 1 0,2 2 0)'::geometry]);
SELECT ST_MakeCompoundCurve(ARRAY[
  'LINESTRING Z (0 0 0,1 1 0)'::geometry,
  'LINESTRING Z (1 1 1,2 2 0)'::geometry]);
SELECT ST_MakeCompoundCurve(ARRAY[
  'LINESTRING(0 0,1 1)'::geometry,
  'SRID=3;LINESTRING(1 1,2 2)'::geometry]);
SELECT ST_MakeCompoundCurve(ARRAY['POINT(0 0)'::geometry]);
SELECT ST_MakeCompoundCurve(ARRAY['LINESTRING EMPTY'::geometry, 'LINESTRING(0 0,1 1)'::geometry]);
SELECT ST_MakeCompoundCurve(ARRAY[
  'COMPOUNDCURVE((0 0,1 1),(1 1,2 2))'::geometry]);

SELECT 'ST_MakePolygonConstructedCurves', ST_GeometryType(ST_MakePolygon(
  ST_MakeCompoundCurve(ARRAY[
    ST_MakeCurveLine(ST_MakePoint(0, 0), ST_MakePoint(2, -2), ST_MakePoint(4, 0)),
    'LINESTRING(4 0,4 4,0 4,0 0)'::geometry]),
  ARRAY[ST_MakeCurveLine(ARRAY[
    ST_MakePoint(1, 1), ST_MakePoint(2, 0), ST_MakePoint(3, 1),
    ST_MakePoint(2, 2), ST_MakePoint(1, 1)])]));

-- postgis-users/2006-July/012788.html
select ST_makebox2d('SRID=3;POINT(0 0)', 'SRID=3;POINT(1 1)');
select ST_makebox2d('POINT(0 0)', 'SRID=3;POINT(1 1)');

select ST_3DMakeBox('SRID=3;POINT(0 0)', 'SRID=3;POINT(1 1)');
select ST_3DMakeBox('POINT(0 0)', 'SRID=3;POINT(1 1)');

SELECT 'ST_MakeLine2', ST_AsText(ST_MakeLine(geom))
FROM (
  VALUES
  ('LINESTRING(0 0, 1 1)'),
  ('MULTILINESTRING((1 1, 2 2), (2 2, 3 3))'),
  ('MULTILINESTRING(EMPTY, (4 4, 5 5))')
  ) AS geoms(geom);

SELECT 'ST_MakePolygonLine', ST_AsText(ST_MakePolygon(
  'LINESTRING(0 0, 4 0, 4 4, 0 4, 0 0)'::geometry));

SELECT 'ST_MakePolygonCurveShell', ST_AsText(ST_MakePolygon(
  'CIRCULARSTRING(0 0, 1 1, 2 0, 1 -1, 0 0)'::geometry));

SELECT 'ST_MakePolygonCurveHole', ST_AsText(ST_MakePolygon(
  'LINESTRING(0 0, 4 0, 4 4, 0 4, 0 0)'::geometry,
  ARRAY['CIRCULARSTRING(1 1, 2 2, 3 1, 2 0, 1 1)'::geometry]));

SELECT 'ST_MakePolygonNurbsShell', ST_AsText(ST_MakePolygon(
  'NURBSCURVE(2, (0 0, 5 10, 10 0, 5 -10, 0 0))'::geometry));

SELECT 'ST_MakePolygonNurbsHole', ST_AsText(ST_MakePolygon(
  'LINESTRING(0 0, 4 0, 4 4, 0 4, 0 0)'::geometry,
  ARRAY['NURBSCURVE(2, (1 1, 2 2, 3 1, 2 0, 1 1))'::geometry]));

SELECT ST_MakePolygon('CIRCULARSTRING(0 0, 1 1, 2 0)'::geometry);

SELECT ST_MakePolygon(
  'CIRCULARSTRING Z (0 0 0, 1 1 0, 2 0 0, 1 -1 0, 0 0 0)'::geometry,
  ARRAY['CIRCULARSTRING M (1 1 7, 2 2 7, 3 1 7, 2 0 7, 1 1 7)'::geometry]);

SELECT ST_MakePolygon(
  'CIRCULARSTRING M (0 0 0, 1 1 0, 2 0 0, 1 -1 0, 0 0 0)'::geometry,
  ARRAY['CIRCULARSTRING Z (1 1 7, 2 2 7, 3 1 7, 2 0 7, 1 1 7)'::geometry]);

-- Ordered, empty, all-NULL, zero-row, and toasted aggregate inputs for ST_Collect / ST_MakeLine
SELECT 'agg_zero',
  ST_Collect(g) IS NULL,
  ST_MakeLine(g) IS NULL
FROM (SELECT NULL::geometry AS g WHERE false) q;

SELECT 'agg_all_null',
  ST_Collect(g) IS NULL,
  ST_MakeLine(g) IS NULL
FROM (VALUES (NULL::geometry), (NULL::geometry)) q(g);

SELECT 'agg_mixed_ordered',
  ST_AsEWKT(ST_Collect(g ORDER BY id)),
  ST_AsEWKT(ST_MakeLine(g ORDER BY id))
FROM (VALUES
  (3, 'SRID=4326;POINT(2 3)'::geometry),
  (1, 'SRID=4326;POINT(0 1)'::geometry),
  (2, NULL::geometry),
  (4, 'SRID=4326;POINT EMPTY'::geometry)
) AS q(id, g);

CREATE TEMP TABLE ctors_toasted (id int, g geometry);
ALTER TABLE ctors_toasted ALTER COLUMN g SET STORAGE EXTERNAL;
INSERT INTO ctors_toasted
SELECT i, ST_MakeLine(ST_MakePoint(i, j) ORDER BY j)
FROM generate_series(1, 3) i, generate_series(1, 300) j
GROUP BY i;

SELECT 'agg_toasted',
  ST_NumGeometries(ST_Collect(g ORDER BY id)),
  ST_NPoints(ST_Collect(g ORDER BY id)),
  ST_NPoints(ST_MakeLine(g ORDER BY id))
FROM ctors_toasted;

DROP TABLE ctors_toasted;

-- #6098. Overlap, shared edge, point contact, disjoint and duplicate.
-- The choice must be the same for a MultiPolygon and for nested inputs.
WITH pairs AS (
  SELECT i, ST_MakeEnvelope(0,0,2,2,3857) a, ST_MakeEnvelope(x,y,x+2,y+2,3857) b
  FROM (VALUES (1,1,0),(2,2,0),(3,2,2),(4,3,0),(5,0,0)) q(i,x,y)
), groups AS (
  SELECT i, a, b, ST_CollectionHomogenize(ST_Collect(a,b)) AS g,
    ST_CollectionHomogenize(ST_Collect(ST_Multi(a),b)) AS nested
  FROM pairs
)
SELECT '#6098', i, GeometryType(g), ST_IsValid(g,0),
       ST_AsEWKB(g) = ST_AsEWKB(nested),
       ST_AsEWKB(g) = ST_AsEWKB(ST_CollectionHomogenize(g)),
       ST_AsEWKB(a) = ST_AsEWKB(ST_GeometryN(g,1)),
       ST_AsEWKB(b) = ST_AsEWKB(ST_GeometryN(g,2))
FROM groups ORDER BY i;

-- A polygon inside a hole is compatible despite overlapping boxes.
WITH p AS (
  SELECT ST_MakePolygon(ST_ExteriorRing(ST_MakeEnvelope(0,0,8,8)),
    ARRAY[ST_ExteriorRing(ST_MakeEnvelope(2,2,6,6))]) AS shell,
    ST_MakeEnvelope(3,3,5,5) AS island
)
SELECT '#6098.hole', GeometryType(ST_CollectionHomogenize(ST_Collect(shell,island))),
       GeometryType(ST_CollectionHomogenize(ST_Collect(shell,ST_Translate(island,1,0))))
FROM p;

-- Overlap in XY. The two polygons must be direct children and keep Z and M.
WITH p AS (
  SELECT 'SRID=3857;POLYGON ZM((0 0 0 1,2 0 1 2,2 2 2 3,0 0 0 1))'::geometry AS a
), q AS (
  SELECT a, ST_Translate(a,0,0,10) AS b FROM p
), mixed AS (
  SELECT a,b, ST_CollectionHomogenize(ST_Collect(
    'SRID=3857;POINT ZM(9 9 9 9)'::geometry, ST_Collect(a,b))) AS g FROM q
)
SELECT '#6098.mixed', ST_NumGeometries(g), GeometryType(ST_GeometryN(g,1)),
       ST_AsEWKB(ST_GeometryN(g,2)) = ST_AsEWKB(a),
       ST_AsEWKB(ST_GeometryN(g,3)) = ST_AsEWKB(b),
       ST_AsEWKB(ST_CollectionHomogenize(g)) = ST_AsEWKB(g)
FROM mixed;

-- The editor changes only the container, never an invalid member.
WITH p AS (SELECT 'POLYGON((0 0,2 2,0 2,2 0,0 0))'::geometry AS g),
q AS (SELECT g, ST_CollectionHomogenize(ST_Collect(g,ST_MakeEnvelope(3,3,4,4))) AS h FROM p)
SELECT '#6098.member', ST_IsValid(ST_CollectionHomogenize(g),0),
       GeometryType(h),
       ST_AsEWKB(g) = ST_AsEWKB(ST_GeometryN(h,1))
FROM q;

-- PostGIS accepts the matching NaNs, but GEOS cannot build this ring.
WITH p AS (SELECT 'POLYGON((NaN 0,0 1,1 1,NaN 0))'::geometry AS g),
q AS (SELECT g, ST_CollectionHomogenize(ST_Collect(g,ST_MakeEnvelope(2,2,3,3))) AS h FROM p)
SELECT '#6098.nan', GeometryType(h), ST_AsEWKB(g) = ST_AsEWKB(ST_GeometryN(h,1))
FROM q;

-- Three polygons where only the third conflicts with the first.
-- All three must remain direct members, including the compatible second polygon.
WITH p AS (
  SELECT ST_MakeEnvelope(0,0,2,2,3857) AS a,
         ST_MakeEnvelope(10,0,12,2,3857) AS b,
         ST_MakeEnvelope(1,0,3,2,3857) AS c
), q AS (
  SELECT a, b, c, ST_CollectionHomogenize(ST_Collect(ARRAY[a,b,c])) AS g FROM p
)
SELECT '#6098.three', GeometryType(g), ST_NumGeometries(g),
       ST_IsValid(g,0),
       ST_AsEWKB(ST_GeometryN(g,1)) = ST_AsEWKB(a),
       ST_AsEWKB(ST_GeometryN(g,2)) = ST_AsEWKB(b),
       ST_AsEWKB(ST_GeometryN(g,3)) = ST_AsEWKB(c),
       ST_AsEWKB(ST_CollectionHomogenize(g)) = ST_AsEWKB(g)
FROM q;

-- #6098: ST_Collect returns GeometryCollection for Polygon inputs (2-arg, array, aggregate).
WITH p AS (
  SELECT ST_MakeEnvelope(0,0,2,2,3857) AS disj_a,
         ST_MakeEnvelope(4,0,6,2,3857) AS disj_b,
         ST_MakeEnvelope(2,0,4,2,3857) AS adj_b,
         ST_MakeEnvelope(1,0,3,2,3857) AS ovl_b,
         ST_GeomFromEWKT('SRID=3857;POLYGON EMPTY') AS emp
)
SELECT '#6098.collect_poly', tag, GeometryType(g), ST_NumGeometries(g),
       GeometryType(ST_CollectionHomogenize(g)),
       GeometryType(ST_Multi(ST_CollectionHomogenize(g)))
FROM p, LATERAL (VALUES
  ('2arg_disjoint', ST_Collect(disj_a, disj_b)),
  ('2arg_adjacent', ST_Collect(disj_a, adj_b)),
  ('2arg_overlap', ST_Collect(disj_a, ovl_b)),
  ('2arg_empty', ST_Collect(emp, emp)),
  ('array_disjoint', ST_Collect(ARRAY[disj_a, disj_b])),
  ('array_adjacent', ST_Collect(ARRAY[disj_a, adj_b])),
  ('array_overlap', ST_Collect(ARRAY[disj_a, ovl_b])),
  ('array_empty', ST_Collect(ARRAY[emp])),
  ('agg_disjoint', (SELECT ST_Collect(x) FROM unnest(ARRAY[disj_a, disj_b]) AS x)),
  ('agg_adjacent', (SELECT ST_Collect(x) FROM unnest(ARRAY[disj_a, adj_b]) AS x)),
  ('agg_overlap', (SELECT ST_Collect(x) FROM unnest(ARRAY[disj_a, ovl_b]) AS x)),
  ('agg_empty', (SELECT ST_Collect(x) FROM unnest(ARRAY[emp, emp]) AS x)),
  ('agg_single_poly', (SELECT ST_Collect(x) FROM unnest(ARRAY[disj_a]) AS x))
) AS t(tag, g);

-- Non-polygon atomic types keep returning Multi*.
SELECT '#6098.collect_other',
       GeometryType(ST_Collect('POINT(0 0)'::geometry, 'POINT(1 1)'::geometry)),
       GeometryType(ST_Collect('LINESTRING(0 0,1 1)'::geometry, 'LINESTRING(1 1,2 2)'::geometry)),
       GeometryType(ST_Collect(NULL::geometry, 'POLYGON((0 0,1 0,1 1,0 0))'::geometry));

-- #6098: Parallel ST_Collect(geometry) produces flat collections matching serial results.
CREATE TABLE _collect_par (grp int, g geometry);
INSERT INTO _collect_par
SELECT
  i % 4,
  CASE
    WHEN i % 4 = 0 THEN NULL
    WHEN i % 7 = 0 THEN NULL
    WHEN i % 4 = 1 THEN ST_MakeEnvelope(i * 2, 0, i * 2 + 1, 1, 3857)
    WHEN i % 4 = 2 THEN ST_SetSRID(ST_MakePoint(i, i), 3857)
    ELSE CASE WHEN (i / 4) % 2 = 0
              THEN ST_MakeEnvelope(i, 0, i + 2, 2, 3857)
              ELSE ST_SetSRID(ST_MakePoint(i, 0), 3857)
         END
  END
FROM generate_series(1, 4000) AS i;
ANALYZE _collect_par;

CREATE TEMP TABLE _collect_serial AS
SELECT grp, ST_Collect(g) AS g
FROM _collect_par
GROUP BY grp;

CREATE TEMP TABLE _collect_serial_all AS
SELECT ST_Collect(g) AS g
FROM _collect_par;

CREATE OR REPLACE FUNCTION pg_temp._explain_text(q text)
RETURNS text LANGUAGE plpgsql AS $$
DECLARE
  line text;
  out text := '';
BEGIN
  FOR line IN EXECUTE 'EXPLAIN (COSTS OFF) ' || q LOOP
    out := out || line || E'\n';
  END LOOP;
  RETURN out;
END;
$$;

BEGIN;
SET LOCAL max_parallel_workers_per_gather = 2;
SET LOCAL parallel_setup_cost = 0;
SET LOCAL parallel_tuple_cost = 0;
SET LOCAL min_parallel_table_scan_size = 0;

SELECT '#6098.par_plan',
       plan LIKE '%Finalize Aggregate%',
       plan LIKE '%Gather%',
       plan LIKE '%Partial Aggregate%'
FROM (SELECT pg_temp._explain_text('SELECT ST_Collect(g) FROM _collect_par') AS plan) AS p;

SELECT '#6098.par_plan_grp',
       plan LIKE '%Finalize GroupAggregate%' OR plan LIKE '%Finalize HashAggregate%',
       plan LIKE '%Gather%',
       plan LIKE '%Partial GroupAggregate%' OR plan LIKE '%Partial HashAggregate%'
FROM (SELECT pg_temp._explain_text('SELECT grp, ST_Collect(g) FROM _collect_par GROUP BY grp') AS plan) AS p;

WITH par AS (
  SELECT grp, ST_Collect(g) AS g
  FROM _collect_par
  GROUP BY grp
)
SELECT '#6098.par_res',
       s.grp,
       (s.g IS NULL) = (p.g IS NULL),
       GeometryType(p.g),
       ST_NumGeometries(p.g) IS NOT DISTINCT FROM ST_NumGeometries(s.g),
       COALESCE((SELECT bool_and(GeometryType(ST_GeometryN(p.g, k)) <> 'GEOMETRYCOLLECTION')
                 FROM generate_series(1, ST_NumGeometries(p.g)) AS k), true),
       ST_NPoints(p.g) IS NOT DISTINCT FROM ST_NPoints(s.g),
       (SELECT array_agg(encode(ST_AsEWKB(ST_GeometryN(p.g, k)), 'hex') ORDER BY encode(ST_AsEWKB(ST_GeometryN(p.g, k)), 'hex'))
        FROM generate_series(1, COALESCE(ST_NumGeometries(p.g), 0)) AS k)
       IS NOT DISTINCT FROM
       (SELECT array_agg(encode(ST_AsEWKB(ST_GeometryN(s.g, k)), 'hex') ORDER BY encode(ST_AsEWKB(ST_GeometryN(s.g, k)), 'hex'))
        FROM generate_series(1, COALESCE(ST_NumGeometries(s.g), 0)) AS k)
FROM _collect_serial s
JOIN par p USING (grp)
ORDER BY s.grp;

SELECT '#6098.par_all',
       GeometryType(p.g),
       ST_NumGeometries(p.g) = ST_NumGeometries(s.g),
       COALESCE((SELECT bool_and(GeometryType(ST_GeometryN(p.g, k)) <> 'GEOMETRYCOLLECTION')
                 FROM generate_series(1, ST_NumGeometries(p.g)) AS k), true),
       ST_NPoints(p.g) = ST_NPoints(s.g)
FROM (SELECT ST_Collect(g) AS g FROM _collect_par) AS p
CROSS JOIN _collect_serial_all AS s;

COMMIT;
DROP TABLE _collect_serial_all;
DROP TABLE _collect_serial;
DROP TABLE _collect_par;

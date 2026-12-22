-- NULL handling
SELECT 't01_null', ST_MaximumInscribedRectangle(NULL::geometry) IS NULL;

-- Empty & non-polygonal inputs return POLYGON EMPTY with SRID preserved
SELECT 't02_empty', ST_AsEWKT(ST_MaximumInscribedRectangle('SRID=3857;POLYGON EMPTY'));
SELECT 't03_point', ST_AsEWKT(ST_MaximumInscribedRectangle('SRID=3857;POINT(1 2)'));
SELECT 't04_line', ST_AsEWKT(ST_MaximumInscribedRectangle('SRID=3857;LINESTRING(0 0, 10 10)'));

-- Axis-aligned unit & scaled rectangles
SELECT 't05_square',
       ST_IsValid(r), ST_CoveredBy(r, g), ST_SRID(r), round(ST_Area(r)::numeric, 2)
FROM (
    SELECT g, ST_MaximumInscribedRectangle(g) AS r
    FROM (VALUES ('SRID=32637;POLYGON((500000 4600000,500010 4600000,500010 4600020,500000 4600020,500000 4600000))'::geometry)) v(g)
) q;

-- Rotated square (37 deg in UTM coords): oriented search must recover full ~100 area & stay covered
WITH poly AS (
    SELECT ST_Translate(ST_Rotate(ST_MakeEnvelope(-5, -5, 5, 5, 32637), radians(37)), 500000, 4600000) AS g
), res AS (
    SELECT g,
           ST_MaximumInscribedRectangle(g) AS r_rot,
           ST_MaximumInscribedRectangle(g, NULL, 0.0) AS r_aa
    FROM poly
)
SELECT 't06_rot37',
       ST_IsValid(r_rot) AND ST_CoveredBy(r_rot, g) AS rot_ok,
       ST_IsValid(r_aa) AND ST_CoveredBy(r_aa, g) AS aa_ok,
       round(ST_Area(r_rot)::numeric, 1) BETWEEN 99.8 AND 100.01 AS rot_full_area,
       ST_Area(r_rot) > ST_Area(r_aa) * 1.5 AS rot_beats_aa
FROM res;

-- L-shape: oriented must pick the 100x20 arm (~2000), beating slanted ST_OrientedEnvelope heuristic
WITH poly AS (
    SELECT 'POLYGON((0 0,100 0,100 20,20 20,20 80,0 80,0 0))'::geometry AS g
), res AS (
    SELECT g, ST_MaximumInscribedRectangle(g) AS r FROM poly
)
SELECT 't07_lshape',
       ST_IsValid(r) AND ST_CoveredBy(r, g) AS ok,
       round(ST_Area(r)::numeric, 1) BETWEEN 1995.0 AND 2000.01 AS area_ok
FROM res;

-- Concave polygon with hole (never touches hole)
WITH poly AS (
    SELECT 'POLYGON((0 0,100 0,100 100,0 100,0 0),(40 40,40 60,60 60,60 40,40 40))'::geometry AS g
), res AS (
    SELECT g, ST_MaximumInscribedRectangle(g) AS r FROM poly
)
SELECT 't08_hole',
       ST_IsValid(r) AND ST_CoveredBy(r, g) AS ok,
       round(ST_Area(r)::numeric, 1) BETWEEN 3995.0 AND 4000.01 AS area_ok
FROM res;

-- Fixed aspect ratio (1.0 square & 2.0 rectangle) + fixed angle
WITH poly AS (
    SELECT ST_Buffer(ST_Point(0, 0), 10, 32) AS g
), res AS (
    SELECT g,
           ST_MaximumInscribedRectangle(g, 1.0) AS r_sq,
           ST_MaximumInscribedRectangle(g, 2.0, radians(30)) AS r_2x
    FROM poly
)
SELECT 't09_aspect_circle',
       ST_IsValid(r_sq) AND ST_CoveredBy(r_sq, g) AS sq_ok,
       round(ST_Area(r_sq)::numeric, 0) = 200 AS sq_area_ok,
       ST_IsValid(r_2x) AND ST_CoveredBy(r_2x, g) AS r2x_ok,
       round((ST_Distance(ST_PointN(ST_ExteriorRing(r_2x), 1), ST_PointN(ST_ExteriorRing(r_2x), 2))
            / ST_Distance(ST_PointN(ST_ExteriorRing(r_2x), 2), ST_PointN(ST_ExteriorRing(r_2x), 3)))::numeric, 4) = 2.0000 AS ratio_ok
FROM res;

-- Diagonal narrow corridor (20:1) rotated 25 deg
WITH poly AS (
    SELECT ST_Rotate(ST_MakeEnvelope(0, 0, 100, 5, 0), radians(25)) AS g
), res AS (
    SELECT g, ST_MaximumInscribedRectangle(g) AS r FROM poly
)
SELECT 't10_corridor',
       ST_IsValid(r) AND ST_CoveredBy(r, g) AS ok,
       round(ST_Area(r)::numeric, 1) BETWEEN 495.0 AND 500.01 AS area_ok
FROM res;

-- MultiPolygon picks larger component
WITH poly AS (
    SELECT 'MULTIPOLYGON(((0 0,5 0,5 5,0 5,0 0)),((20 0,50 0,50 20,20 20,20 0)))'::geometry AS g
), res AS (
    SELECT g, ST_MaximumInscribedRectangle(g) AS r FROM poly
)
SELECT 't11_multi',
       ST_IsValid(r) AND ST_CoveredBy(r, g) AS ok,
       round(ST_Area(r)::numeric, 1) = 600.0 AS area_ok
FROM res;

-- Quarter-turn aspect=2.0 L-shape at origin and UTM scale (verifies rotated center & containment)
WITH poly AS (
    SELECT 'POLYGON((0 0,9 0,9 1,5 1,5 8,0 8,0 0))'::geometry AS g0,
           ST_Translate('POLYGON((0 0,9 0,9 1,5 1,5 8,0 8,0 0))', 500000, 4600000) AS gu
), res AS (
    SELECT g0, ST_MaximumInscribedRectangle(g0, 2.0) AS r0,
           gu, ST_MaximumInscribedRectangle(gu, 2.0) AS ru
    FROM poly
)
SELECT 't12_quarter_turn_lshape',
       ST_IsValid(r0) AND ST_CoveredBy(r0, g0) AS ok0,
       round(ST_Area(r0)::numeric, 1) = 32.0 AS area0_ok,
       ST_IsValid(ru) AND ST_CoveredBy(ru, gu) AS oku,
       round(ST_Area(ru)::numeric, 1) = 32.0 AS areau_ok
FROM res;

-- 1000:1 diagonal corridor rotated 37 deg (verifies AM-GM directional pruning)
WITH poly AS (
    SELECT ST_Rotate(ST_MakeEnvelope(0, 0, 1000, 1, 0), radians(37)) AS g
), res AS (
    SELECT g, ST_MaximumInscribedRectangle(g) AS r FROM poly
)
SELECT 't13_1000x1_corridor',
       ST_IsValid(r) AND ST_CoveredBy(r, g) AS ok,
       round(ST_Area(r)::numeric, 1) BETWEEN 995.0 AND 1000.01 AS area_ok
FROM res;

-- CurvePolygon, NURBS curves, MultiSurface, TIN, and PolyhedralSurface
WITH cases(name, g) AS (
    VALUES
        ('circle_curve', 'CURVEPOLYGON(CIRCULARSTRING(0 0, 10 10, 20 0, 10 -10, 0 0))'::geometry),
        ('semicircle_compound', 'CURVEPOLYGON(COMPOUNDCURVE(CIRCULARSTRING(0 0, 10 10, 20 0), (20 0, 0 0)))'::geometry),
        ('curve_annulus', 'CURVEPOLYGON(CIRCULARSTRING(0 0, 20 20, 40 0, 20 -20, 0 0), CIRCULARSTRING(15 0, 20 5, 25 0, 20 -5, 15 0))'::geometry),
        ('nurbs_poly', 'CURVEPOLYGON(NURBSCURVE(2, (0 0, 10 20, 20 0, 10 -20, 0 0)))'::geometry),
        ('nurbs_compound', 'CURVEPOLYGON(COMPOUNDCURVE(NURBSCURVE(2, (0 0, 10 20, 20 0)), (20 0, 0 0)))'::geometry),
        ('nurbs_hole', 'CURVEPOLYGON((0 0, 20 0, 20 20, 0 20, 0 0), NURBSCURVE(2, (8 10, 10 12, 12 10, 10 8, 8 10)))'::geometry),
        ('multisurface_mix', 'MULTISURFACE(CURVEPOLYGON(CIRCULARSTRING(0 0, 5 5, 10 0, 5 -5, 0 0)), CURVEPOLYGON(COMPOUNDCURVE(NURBSCURVE(2, (50 0, 70 30, 90 0)), (90 0, 50 0))))'::geometry),
        ('tin_face', 'TIN(((0 0, 10 0, 5 10, 0 0)))'::geometry),
        ('polyhedral_face', 'POLYHEDRALSURFACE(((0 0, 10 0, 10 10, 0 10, 0 0)))'::geometry)
), res AS (
    SELECT name, g, ST_MaximumInscribedRectangle(g) AS r
    FROM cases
)
SELECT 't14_' || name,
       ST_IsValid(r) AND ST_Area(r) > 0 AS non_empty,
       CASE
           WHEN GeometryType(g) = 'POLYHEDRALSURFACE'
           THEN ST_CoveredBy(r, ST_UnaryUnion(ST_CollectionExtract(g, 3)))
           ELSE ST_CoveredBy(r, g)
       END AS covered
FROM res
ORDER BY name;

-- 1D curve / NURBS inputs return POLYGON EMPTY with SRID preserved
SELECT 't15_circ_1d', ST_AsEWKT(ST_MaximumInscribedRectangle('SRID=3857;CIRCULARSTRING(0 0, 5 5, 10 0)'));
SELECT 't16_nurbs_1d', ST_AsEWKT(ST_MaximumInscribedRectangle('SRID=3857;NURBSCURVE(2, (0 0, 5 5, 10 0))'));

-- Invalid parameter errors
SELECT ST_MaximumInscribedRectangle('POLYGON((0 0,1 0,1 1,0 1,0 0))', 0.0);
SELECT ST_MaximumInscribedRectangle('POLYGON((0 0,1 0,1 1,0 1,0 0))', -1.5);
SELECT ST_MaximumInscribedRectangle('POLYGON((0 0,1 0,1 1,0 1,0 0))', NULL, 'NaN'::float8);

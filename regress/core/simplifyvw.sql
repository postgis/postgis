-- Repeat all tests with the new function names.
SELECT '1', ST_astext(ST_Simplifyvw('LINESTRING(0 0, 0 10, 0 51, 50 20, 30 20, 7 32)', 2));
SELECT '2', ST_astext(ST_Simplifyvw('LINESTRING(0 0 3, 0 10 6, 0 51 1, 50 20 6, 30 20 9, 7 32 10)', 100));
SELECT '3', ST_astext(ST_Simplifyvw('LINESTRINGM(0 0 3, 0 10 6, 0 51 1, 50 20 6, 30 20 9, 7 32 10)', 2));
SELECT '4', ST_astext(ST_Simplifyvw('LINESTRING(0 0 3 2, 0 10 6 1, 0 51 1 6, 50 20 6 7, 30 20 9 9, 7 32 10 5)', 100));
SELECT '5', ST_astext(ST_Simplifyvw('MULTIPOINT(0 0 3 2, 0 10 6 1, 0 51 1 6, 50 20 6 7, 30 20 9 9, 7 32 10 5)', 20));
SELECT '6', ST_astext(ST_Simplifyvw('MULTILINESTRING((0 0 3 2, 0 10 6 1, 0 51 1 6, 50 20 6 7, 30 20 9 9, 7 32 10 5), (0 0 4 3, 1 1 2 3, 20 20 5 30))', 400));
SELECT '7', ST_astext(ST_Simplifyvw('POLYGON((0 0 3 2, 0 10 6 1, 0 51 1 6, 50 20 6 7, 30 20 9 9, 7 32 10 5, 0 0 3 2), (1 1 4 3, 1 3 2 3, 18 18 5 30, 1 1 4 3))', 200));
SELECT '8', ST_astext(ST_Simplifyvw('POLYGON((0 0 3 2, 0 10 6 1, 0 51 1 6, 50 20 6 7, 30 20 9 9, 7 32 10 5, 0 0 3 2), (1 1 4 3, 1 3 2 3, 18 18 5 30, 1 1 4 3))', 100));

SELECT '9', ST_astext(ST_Simplifyvw('POLYGON((0 0, 10 0, 10 10, 0 10, 0 0),(5 5, 5 6, 6 6, 8 5, 5 5))', 20));
SELECT '10', ST_astext(ST_Simplifyvw('LINESTRING(0 0, 0 10)', 20));
SELECT '11', ST_astext(ST_Simplifyvw('MULTIPOLYGON(((100 100, 100 130, 130 130, 130 100, 100 100)), ((0 0, 10 0, 10 10, 0 10, 0 0),(5 5, 5 6, 6 6, 8 5, 5 5)) )', 20));
SELECT '12', ST_astext(ST_Simplifyvw('MULTIPOLYGON(((0 0, 10 0, 10 10, 0 10, 0 0),(5 5, 5 6, 6 6, 8 5, 5 5)),((100 100, 100 130, 130 130, 130 100, 100 100)))', 200));

-- The geometry bbox is updated
WITH geom AS
(
    SELECT ST_Simplifyvw('MULTIPOLYGON(((0 0, 10 0, 10 10, 0 10, 0 0),(5 5, 5 6, 6 6, 8 5, 5 5)),((100 100, 100 130, 130 130, 130 131, 130 130, 130 100, 100 100)))', 200) AS g
)
SELECT '13', ST_AsText(g) as geometry, postgis_getbbox(g) AS box from geom;

-- #3905: the closing vertex can be removed, even when it is the first point.
SELECT '14', ST_AsText(ST_SimplifyVW('POLYGON((0 0,10 0,20 0,20 10,10 10,10 0,0 0))', 0.1));

WITH input(g) AS (
    VALUES ('POLYGON((5 14,4 10,0 10,0 0,10 0,10 10,6 10,5 14))'::geometry),
           ('POLYGON((0 0,10 0,10 10,6 10,5 14,4 10,0 10,0 0))'::geometry)
), simplified AS (
    SELECT ST_SimplifyVW(g, 5) AS vw, ST_SetEffectiveArea(g, 5, 0) AS unmeasured,
           ST_Force2D(ST_SetEffectiveArea(g, 5)) AS measured,
           ST_FilterByM(ST_SetEffectiveArea(g), 5) AS filtered
    FROM input
)
SELECT '15', bool_and(ST_Equals(vw, 'POLYGON((0 0,10 0,10 10,0 10,0 0))')),
       bool_and(vw = unmeasured AND ST_Normalize(vw) = ST_Normalize(measured)
           AND ST_Normalize(vw) = ST_Normalize(filtered))
FROM simplified;

-- Z participates in the area. The replacement closing point copies its M.
WITH input(g) AS (
    VALUES ('POLYGON ZM((5 0 5 1,10 0 10 2,10 10 10 3,0 10 0 4,0 0 0 5,5 0 5 6))'::geometry)
)
SELECT '16', ST_AsText(ST_SimplifyVW(g, 1)), ST_SimplifyVW(g, 0) = g,
       (SELECT ST_M(geom) FROM ST_DumpPoints(ST_SetEffectiveArea(g))
        WHERE ST_X(geom) = 5 AND ST_Y(geom) = 0)
FROM input;

-- The last triangle of a hole survives only at or below its collapse area.
WITH input(g) AS (
    VALUES ('POLYGON((0 0,10 0,10 10,0 10,0 0),(1 1,2 1,1 2,1 1))'::geometry)
)
SELECT '17', ST_NumInteriorRings(ST_SimplifyVW(g, 0.5)),
       ST_NumInteriorRings(ST_SimplifyVW(g, 0.5000000000000001))
FROM input;

-- The seam's area is 5 in XYZ and zero in XY.
WITH input(g) AS (
    VALUES ('POLYGON Z((5 0 4,10 0 10,10 10 10,0 10 0,0 0 0,5 0 4))'::geometry)
)
SELECT '18', ST_NPoints(ST_SimplifyVW(g, 5)), ST_NPoints(ST_SimplifyVW(ST_Force2D(g), 5))
FROM input;

-- #3905: Holes at zero threshold (including collinear, duplicate, and zero-area holes).
WITH holes(name, g) AS (VALUES
    ('tri', 'POLYGON((0 0,10 0,10 10,0 10,0 0),(1 1,2 1,1 2,1 1))'::geometry),
    ('collinear', 'POLYGON((0 0,10 0,10 10,0 10,0 0),(1.5 1,2 1,2 2,1 2,1 1,1.5 1))'::geometry),
    ('dup', 'POLYGON((0 0,10 0,10 10,0 10,0 0),(1 1,1 1,2 1,1 2,1 1))'::geometry),
    ('zeroarea', 'POLYGON((0 0,10 0,10 10,0 10,0 0),(1 1,2 1,3 1,1 1))'::geometry)
)
SELECT '19', name,
       ST_SimplifyVW(g, 0) = g AS vw0_exact,
       ST_NPoints(ST_Force2D(ST_SetEffectiveArea(g, 0))) = ST_NPoints(g) AS sea0_pts,
       ST_NumInteriorRings(ST_FilterByM(ST_SetEffectiveArea(g, 0), 0)) AS fbm0_holes,
       ST_NumInteriorRings(ST_FilterByM(ST_SetEffectiveArea(g, 0), 0.1)) AS fbm01_holes,
       ST_NPoints(ST_FilterByM(ST_SetEffectiveArea(g, 0), 0.1)) AS fbm01_pts
FROM holes ORDER BY name;

-- Rotated hole closing vertices match; closed linestring still preserves endpoints.
WITH rot(g) AS (VALUES
    ('POLYGON((0 0,10 0,10 10,0 10,0 0),(1.5 1,2 1,2 2,1 2,1 1,1.5 1))'::geometry),
    ('POLYGON((0 0,10 0,10 10,0 10,0 0),(2 1,2 2,1 2,1 1,1.5 1,2 1))'::geometry)
)
SELECT '20',
       bool_and(ST_Equals(ST_SimplifyVW(g, 0.1), 'POLYGON((0 0,10 0,10 10,0 10,0 0),(1 1,2 1,2 2,1 2,1 1))')),
       bool_and(ST_Equals(ST_FilterByM(ST_SetEffectiveArea(g), 0.1), 'POLYGON((0 0,10 0,10 10,0 10,0 0),(1 1,2 1,2 2,1 2,1 1))')),
       ST_AsText(ST_SimplifyVW('LINESTRING(0 0,10 0,20 0,20 10,10 10,10 0,0 0)'::geometry, 0.1))
FROM rot;

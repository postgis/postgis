-- Node two crossing lines
select 't1', st_asewkt(st_node(
'SRID=10;MULTILINESTRING((0 0, 10 0),(5 -5, 5 5))'
));

-- Node two overlapping lines
select 't2', st_asewkt(st_node(
'SRID=10;MULTILINESTRING((0 0, 10 0, 20 0),(25 0, 15 0, 8 0))'
));

-- Node a self-intersecting line
-- See http://trac.osgeo.org/geos/ticket/482
select 't3', st_asewkt(st_node(
'SRID=10;LINESTRING(0 0, 10 10, 0 10, 10 0)'
));

-- Node two overlapping 3d lines, from documentation
select 't4', st_asewkt(st_node(
'SRID=10;LINESTRINGZ(0 0 0, 10 10 10, 0 10 5, 10 0 3)'
));

-- Noded loops still meet other components at interior points of a closed line.
WITH cases(label, g) AS (VALUES
 ('loop', 'LINESTRING(0 0,2 2,0 2,2 0)'::geometry),
 ('bow', 'LINESTRING(0 0,2 2,0 2,2 0,0 0)'),
 ('junction', 'MULTILINESTRING((0 0,0 1,1 1,0 0),(0 0,-1 -1))'),
 ('overlap', 'MULTILINESTRING((0 0,3 0),(1 0,4 0))'),
 ('spike', 'LINESTRING(0 0,3 0,1 0)'),
 ('ring', 'LINESTRING(0 0,0 1,1 1,0 0)'),
 ('duplicate', 'MULTILINESTRING((0 0,1 1),(1 1,0 0))')
), results AS (
 SELECT label, g, ST_MakeSimple(g) AS result FROM cases
)
SELECT label, ST_IsSimple(result), ST_Equals(result,g),
 NOT EXISTS (SELECT 1 FROM ST_DumpPoints(g) p
             WHERE NOT EXISTS (SELECT 1 FROM ST_DumpPoints(result) q WHERE p.geom = q.geom))
FROM results ORDER BY label;

SELECT 'crossing', ST_Intersects(ST_Points(g), 'SRID=3857;POINT(1 1)'),
 ST_IsSimple(g), ST_NDims(g), ST_SRID(g)
FROM (SELECT ST_MakeSimple('SRID=3857;LINESTRING Z(0 0 0,2 2 4,0 2 4,2 0 0)') AS g) s;
SELECT 'collapse', ST_AsText(ST_MakeSimple('LINESTRING(1 1,1 1)'));
SELECT 'collapsed-z', ST_AsText(g), ST_NDims(g), ST_SRID(g)
FROM (SELECT ST_MakeSimple('SRID=3857;MULTILINESTRING Z((1 1 2,1 1 3),(2 2 4,2 2 5))') AS g) s;

-- An isolated collapse must not keep the other lines from being split.
SELECT 'mixed', GeometryType(g), ST_IsSimple(g),
 ST_Equals(g, 'LINESTRING(0 0,2 2,0 2,2 0)')
FROM (SELECT ST_MakeSimple('MULTILINESTRING((0 0,2 2,0 2,2 0),(9 9,9 9))') AS g) s;
SELECT 'empty', ST_AsText(ST_MakeSimple('MULTILINESTRING EMPTY'));
SELECT ST_MakeSimple('POINT(1 1)');
SELECT ST_MakeSimple('LINESTRING M(0 0 1,1 1 2)');
SELECT ST_MakeSimple('LINESTRING(0 0,1 NaN)');

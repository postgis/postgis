SELECT 'boundary01', ST_AsText(ST_Boundary(ST_GeomFromText('POINT(0 1)')));
SELECT 'boundary02', ST_AsText(ST_Boundary(ST_GeomFromText('MULTIPOINT(0 0, 1 1)')));
SELECT 'boundary03', ST_AsText(ST_Boundary(ST_GeomFromText('LINESTRING(1 1,0 0, -1 1)')));
SELECT 'boundary04', ST_AsText(ST_Boundary(ST_GeomFromText('LINESTRING(1 1,0 0, 1 1)')));
SELECT 'boundary05', ST_AsText(ST_Boundary(ST_GeomFromText('POLYGON((1 1,0 0, -1 1, 1 1))')));
SELECT 'boundary06', ST_AsEWKT(ST_Boundary(ST_GeomFromEWKT('POLYGON((1 1 1,0 0 1, -1 1 1, 1 1 1))')));
SELECT 'boundary07', ST_AsEWKT(ST_Boundary(ST_GeomFromEWKT('POLYGON((1 1 1,0 0 1, -1 1 1, 1 1 1),(1 1 1,0 0 1, -1 1 1, 1 1 1))')));
SELECT 'boundary08', ST_AsEWKT(ST_Boundary(ST_GeomFromEWKT('MULTILINESTRING((1 1 1,0 0 0.5, -1 1 1),(1 1 0.5, 0 0 0.5, -1 1 0.5, 1 1 0.5) )')));
SELECT 'boundary09', ST_AsEWKT(ST_Boundary(ST_GeomFromEWKT('MULTILINESTRING((1 1 1,0 0 0.5, -1 1 1),(-1 1 1, 0 0 0.5, -1 1 0.5, 1 1 0.5) )')));
SELECT 'boundary10', ST_AsEWKT(ST_Boundary(ST_GeomFromEWKT('MULTILINESTRING((1 1 1,0 0 0.5, 1 1 1),(1 1 0.5, 0 0 0.5, -1 1 0.5, 1 1 0.5) )')));
SELECT 'boundary11', ST_AsText(ST_Boundary(ST_GeomFromText('TRIANGLE((1 1,0 0, -1 1, 1 1))')));
SELECT 'boundary12', ST_AsText(ST_Boundary(ST_GeomFromText('MULTIPOLYGON(((30 20, 45 40, 10 40, 30 20)), ((15 5, 40 10, 10 20, 5 10, 15 5)), ((30 20, 45 40, 10 40, 30 20)), ((15 5, 40 10, 10 20, 5 10, 15 5)))')));
SELECT 'boundary13', ST_AsText(ST_Boundary(ST_GeomFromEWKT('TIN(((0 0,0 -1,-1 1,0 0)),((0 0,1 0,0 -1,0 0)))')));
SELECT 'boundary14', ST_AsText(ST_Boundary(ST_GeomFromEWKT('TIN(((0 0,0 -1,-1 1,0 0)))')));
SELECT 'boundary15', ST_AsText(ST_Boundary(ST_GeomFromEWKT('CURVEPOLYGON(CIRCULARSTRING(0 0, 4 0, 4 4, 0 4, 0 0),(1 1, 3 3, 3 1, 1 1))')));
SELECT 'boundary16', ST_AsEWKT(ST_Boundary(ST_GeomFromEWKT('MULTICURVE((1 1 1,0 0 0.5, -1 1 1),(1 1 0.5,0 0 0.5, -1 1 0.5, 1 1 0.5) )')));
SELECT 'boundary17', ST_AsEWKT(ST_Boundary(ST_GeomFromEWKT('GEOMETRYCOLLECTION(POLYGON((0 0,0 10,10 10,10 0,0 0),(2 2,4 2,4 4,2 4,2 2)),POLYGON((2 2,2 4,4 4,4 2,2 2)))')));
SELECT 'boundary18', ST_AsEWKT(ST_Boundary(ST_GeomFromEWKT('GEOMETRYCOLLECTION(TIN(((0 0,0 -1,-1 1,0 0)),((0 0,1 0,0 -1,0 0))),TIN(((10 10,10 20,20 20,10 10))))')));
SELECT 'boundary19', ST_AsEWKT(ST_Boundary(ST_GeomFromEWKT('MULTIPOLYGON(((0 0, 5 5, 10 0, 0 0),(3 1,7 1,5 2,3 1)),((20 0,20 5,25 5,20 0)))')));
SELECT 'boundary20', ST_AsEWKT(ST_Boundary(ST_GeomFromEWKT('LINESTRING EMPTY')));

-- #4896: the start and end of a closed line count twice at one XY location.
WITH linework(geom) AS (VALUES
  ('MULTILINESTRING((0 0,20 0,10 5,0 0),(100 0,120 0))'::geometry))
SELECT '#4896.ticket', ST_AsText(ST_Boundary(geom)), ST_AsText(ST_Boundary(geom, 'ALL'))
FROM linework;

-- One, two and three ends at a point distinguish all four rules.
WITH linework(geom) AS (VALUES
  ('MULTILINESTRING((0 0,1 1,0 0),(0 0,2 0),(2 0,3 0))'::geometry))
SELECT '#4896.rules', rule, ST_AsText(ST_Boundary(geom, rule))
FROM linework CROSS JOIN
  (VALUES ('odd'), ('all'), ('shared'), ('single')) AS rules(rule)
ORDER BY rule COLLATE "C";

SELECT '#4896.closed-zm', ST_AsEWKT(ST_Boundary('SRID=4326;LINESTRING ZM (0 0 1 2,2 0 3 4,0 0 5 6)', 'all'));
SELECT '#4896.empty', ST_AsText(ST_Boundary('MULTILINESTRING EMPTY', 'all'));
SELECT '#4896.empty-members', ST_AsEWKT(geom), ST_Zmflag(geom)
FROM ST_Boundary('SRID=4326;MULTILINESTRING ZM (EMPTY,EMPTY)', 'all') AS geom;
SELECT '#4896.mixed-empty-members', ST_AsEWKT(ST_Boundary(
  'SRID=4326;MULTILINESTRING ZM (EMPTY,(0 0 1 2,1 1 3 4),EMPTY)', 'all'));
SELECT '#4896.no-selected-nodes', ST_AsEWKT(geom), ST_Zmflag(geom)
FROM ST_Boundary('SRID=4326;LINESTRING ZM (0 0 1 2,2 0 3 4,0 0 5 6)', 'odd') AS geom;
SELECT '#4896.polygon', ST_Boundary(geom) = ST_Boundary(geom, 'all')
FROM (VALUES ('POLYGON((0 0,1 0,0 1,0 0))'::geometry)) AS polygon(geom);
-- The one-argument form keeps distinct elevations. The rules count by XY,
-- using the first occurrence for the Z and M of a shared endpoint.
WITH lines(g) AS (VALUES
  ('MULTILINESTRING ZM ((0 0 1 1,1 0 7 8),(1 0 9 10,2 0 3 4))'::geometry))
SELECT '#4896.shared-zm', ST_NumGeometries(ST_Boundary(g)),
       ST_AsEWKT(ST_Boundary(g, 'shared')), ST_AsEWKT(ST_Boundary(g, 'odd'))
FROM lines;
SELECT '#4896.collection', ST_AsText(ST_Boundary(g, 'all'))
FROM (VALUES ('GEOMETRYCOLLECTION(LINESTRING(0 0,1 0,0 0),LINESTRING(2 0,3 0))'::geometry)) AS collection(g);
SELECT '#4896.invalid', ST_Boundary('LINESTRING(0 0,1 1)', 'unrecognized');

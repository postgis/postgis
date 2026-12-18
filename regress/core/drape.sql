-- Two triangles share an edge but have different slopes.
WITH terrain AS (
 SELECT 'TIN Z (((0 0 0,2 0 2,0 2 4,0 0 0)),((2 0 2,2 2 8,0 2 4,2 0 2)))'::geometry AS tin
)
SELECT label, ST_AsText(ST_Drape(line::geometry, tin))
FROM terrain, (VALUES
 ('cross','LINESTRING(-1 1,3 1)'),
 ('below edge','LINESTRING Z(-1 -0.01 7,3 -0.01 9)'),
 ('boundary edge','LINESTRING Z(-1 0 7,3 0 9)'),
 ('inside','LINESTRING(0.25 0.25,0.5 0.25)'),
 ('outside','LINESTRING Z(-2 1 7,-1 1 8)'),
 ('edge','LINESTRING(-1 3,3 -1)'),
 ('vertex','LINESTRING(-1 -1,3 3)'),
 ('touch','LINESTRING(-1 1,1 -1)'),
 ('input vertex','LINESTRING(-1 1,1 1,3 1)'),
 ('measures','LINESTRING ZM(3 1 10 0,-1 1 20 40)'),
 ('vertical','LINESTRING Z(1 1 10,1 1 11)'),
 ('empty','LINESTRING EMPTY')
) AS lines(label,line) ORDER BY label;

-- Point, MultiPoint, MultiLineString, Polygon, MultiPolygon, GeometryCollection, and Empty variants.
WITH terrain AS (
 SELECT 'TIN Z (((0 0 0,2 0 2,0 2 4,0 0 0)),((2 0 2,2 2 8,0 2 4,2 0 2)))'::geometry AS tin
)
SELECT label, ST_AsText(ST_Drape(g::geometry, tin)),
       ST_IsValid(ST_Force2D(ST_Drape(g::geometry, tin)))
FROM terrain, (VALUES
 ('pt inside', 'POINT(1 1)'),
 ('pt outside', 'POINT Z(-1 1 9)'),
 ('pt m', 'POINT M(0.5 0.5 42)'),
 ('pt empty', 'POINT EMPTY'),
 ('mpt', 'MULTIPOINT ZM((0 0 5 1),(1 1 6 2),(-1 1 7 3))'),
 ('mline', 'MULTILINESTRING((-1 1,1 1),(1 1,3 1))'),
 ('poly', 'POLYGON((-1 0.5,3 0.5,3 1.5,-1 1.5,-1 0.5))'),
 ('mpoly', 'MULTIPOLYGON(((0 0,1 0,1 1,0 1,0 0)),((3 3,4 3,4 4,3 4,3 3)))'),
 ('coll', 'GEOMETRYCOLLECTION(POINT(1 1),LINESTRING(-1 0.5,3 0.5))'),
 ('coll empty', 'GEOMETRYCOLLECTION EMPTY')
) AS cases(label, g) ORDER BY label;

-- Boundary X matches edge X on crossing.
SELECT 'boundary', ST_X(ST_PointN(ST_Drape('LINESTRING(-1 0.25,41 0.25)'::geometry,
  'TIN Z (((0 0 1,1 0 3,0 1 4,0 0 1)))'::geometry), 2)) = 0;
SELECT 'empty tin', ST_AsEWKT(ST_Drape('SRID=4326;LINESTRING M(0 0 1,1 1 2)'::geometry, 'SRID=4326;TIN EMPTY'::geometry));
SELECT ST_Drape('CIRCULARSTRING(0 0,1 1,2 0)'::geometry, 'TIN EMPTY'::geometry);
SELECT ST_Drape('LINESTRING(0 0,1 1)'::geometry, 'POINT(0 0)'::geometry);
SELECT ST_Drape('LINESTRING(0 0,1 1)'::geometry, 'TIN (((0 0,1 0,1 1,0 0)))'::geometry);
SELECT ST_Drape('LINESTRING(0 0,1 1)'::geometry, 'TIN Z (((0 0 1,1 0 2,2 0 3,0 0 1)))'::geometry);
SELECT ST_Drape('SRID=1234;LINESTRING(0 0,3 1)'::geometry,'TIN Z (((0 0 7,0 1 8,1 0 8,0 0 7)))'::geometry);

-- More than eight crossings on a single segment, with shared vertices.
WITH pts AS (
 SELECT ST_Collect(ST_MakePoint(x,y,2*x+3*y+1)) AS g
 FROM generate_series(0,12) x, generate_series(0,2) y
)
SELECT 'profile', count(*), bool_and(ST_Z(geom) = 2*ST_X(geom)+4)
FROM pts, LATERAL ST_DumpPoints(ST_Drape('LINESTRING(0 1,12 1)', ST_DelaunayTriangles(g,0,2)));

-- Across disconnected pieces, preserve outside Z, drape covered crossings and interpolate M.
WITH inputs AS (
 SELECT 'TIN Z (((0 0 0,2 0 2,0 2 4,0 0 0)),((4 0 4,6 0 6,4 2 8,4 0 4)))'::geometry AS tin,
        'LINESTRING ZM (-1 1 10 0,7 1 18 80)'::geometry AS line
), output AS (
 SELECT *, ST_Drape(line, tin) AS d FROM inputs
)
SELECT 'disconnected surface', ST_AsText(d),
       ST_IsSimple(ST_Force2D(d)),
       ST_AsEWKB(d) = ST_AsEWKB(ST_Reverse(ST_Drape(ST_Reverse(line), tin)))
FROM output;

-- Boundary vertex and endpoint cases with direction invariance and vertical XY input.
WITH inputs AS (
 SELECT 'TIN Z (((0 0 2,2 0 4,0 2 6,0 0 2)))'::geometry AS tin
)
SELECT label, ST_AsText(ST_Drape(line::geometry, tin)),
       ST_AsEWKB(ST_Drape(line::geometry, tin)) =
       ST_AsEWKB(ST_Reverse(ST_Drape(ST_Reverse(line::geometry), tin)))
FROM inputs, (VALUES
 ('boundary vertex', 'LINESTRING ZM (-1 0 7 0,0 0 8 10,1 0 9 20,2 0 10 30,3 0 11 40)'),
 ('tangent vertex', 'LINESTRING Z (-1 1 7,0 0 8,1 -1 9)'),
 ('minimum endpoint', 'LINESTRING Z (0 0 8,-1 0 7)'),
 ('maximum endpoint', 'LINESTRING Z (-1 0 7,0 0 8)'),
 ('vertical measured', 'LINESTRING ZM (0 0 5 7,0 0 6 8)')
) AS lines(label,line) ORDER BY label;

-- Exact endpoint hits and tiny inputs on a unit-sized edge.
WITH terrain(tin) AS (
 VALUES ('TIN Z (((-1 0 10,2 0 10,0 10 10,-1 0 10)))'::geometry)
), lines(label,l) AS (VALUES
 ('exact endpoint','LINESTRING(0 0,1 -1)'::geometry),
 ('short diagonal','LINESTRING(-1e-20 -1e-20,1e-20 1e-20)')
)
SELECT label, ST_AsText(d),
       ST_AsEWKB(d) = ST_AsEWKB(ST_Reverse(ST_Drape(ST_Reverse(l),tin)))
FROM terrain, lines, LATERAL (SELECT ST_Drape(l,tin) d) a ORDER BY label;

-- Outside unit diagonal.
SELECT 'outside unit diagonal',
       ST_AsText(ST_Drape('LINESTRING(3e-20 1e-20,4e-20 2e-20)'::geometry,
                          'TIN Z (((-1 -1 9,1 1 9,-1 1 9,-1 -1 9)))'::geometry));

-- Projected coordinates crossing TIN boundary preserve direction invariance.
WITH inputs AS (
 SELECT 'SRID=3857;LINESTRING ZM(17999999.999 3000000 10 0,17999998.999 2999999 30 40)'::geometry AS l,
        'SRID=3857;TIN Z (((17990000 2999999.99 7,18000000 3000000 7,18000000 2990000 7,17990000 2999999.99 7)))'::geometry AS t
), result AS (
 SELECT *, ST_Drape(l,t) AS d FROM inputs
)
SELECT 'near projected endpoint', ST_NPoints(d), ST_Z(ST_StartPoint(d)),
       ST_Z(ST_EndPoint(d)),
       ST_AsEWKB(d) = ST_AsEWKB(ST_Reverse(ST_Drape(ST_Reverse(l),t)))
FROM result;

-- At the crossing Y=0 the exact fraction is one third, interpolating M cleanly.
WITH inputs AS (
 SELECT 'LINESTRING ZM (10000000000000000 -1 10 -1,10000000000000004 2 40 2)'::geometry AS l,
        'TIN Z (((9999999999999998 0 7,10000000000000008 0 7,10000000000000004 4 7,9999999999999998 0 7)))'::geometry AS t
), result AS (
 SELECT *, ST_Drape(l,t) AS d FROM inputs
)
SELECT 'translated measure', ST_NPoints(d), ST_Z(ST_PointN(d,2)),
       round(ST_M(ST_PointN(d,2))::numeric, 12),
       ST_AsEWKB(d) = ST_AsEWKB(ST_Reverse(ST_Drape(ST_Reverse(l),t)))
FROM result;

-- TIN M and TIN ZM drape M or both Z and M in one pass, preserving un-draped Z.
SELECT 'tin m 2d', ST_AsText(ST_Drape('LINESTRING(-1 1,3 1)'::geometry,
  'TIN M (((0 0 10,2 0 12,0 2 14,0 0 10)))'::geometry));
SELECT 'tin m keep z', ST_AsText(ST_Drape('LINESTRING Z(-1 1 7,3 1 15)'::geometry,
  'TIN M (((0 0 10,2 0 12,0 2 14,0 0 10)))'::geometry));
WITH inputs AS (
 SELECT 'TIN ZM (((0 0 0 100,2 0 2 120,0 2 4 140,0 0 0 100)))'::geometry AS t,
        'LINESTRING(-1 1,3 1)'::geometry AS l
)
SELECT 'tin zm', ST_AsText(ST_Drape(l,t)),
       ST_AsEWKB(ST_Drape(l,t)) = ST_AsEWKB(ST_Reverse(ST_Drape(ST_Reverse(l),t)))
FROM inputs;
SELECT 'tin m empty', ST_AsEWKT(ST_Drape('POINT(1 2)'::geometry, 'TIN M EMPTY'::geometry));
SELECT 'tin zm empty', ST_AsEWKT(ST_Drape('POINT(1 2)'::geometry, 'TIN ZM EMPTY'::geometry));

-- Clean errors on non-finite input XY and non-finite TIN Z coordinates.
SELECT ST_Drape(ST_MakePoint('NaN'::float8, 0), 'TIN Z EMPTY'::geometry);
SELECT ST_Drape(ST_SetPoint('LINESTRING(0 0,1 1)'::geometry, 0, ST_MakePoint('NaN'::float8, 0)),
  'TIN Z (((0 0 0,1 0 0,0 1 1,0 0 0)))'::geometry);
SELECT ST_Drape('POINT(0 0)'::geometry,
  ST_GeomFromEWKB(decode('01100000800100000001110000800100000004000000000000000000000000000000000000000000000000000000000000000000f03f000000000000000000000000000000000000000000000000000000000000f03f000000000000f87f000000000000000000000000000000000000000000000000', 'hex')));

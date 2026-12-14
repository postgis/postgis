-- box2d output / expand must not read past a materialised box2d value.
-- see #6109
SELECT 'out',        ('LINESTRING(0 0,1 1)'::geometry::box2d)::text;
SELECT 'out_3d',     ('LINESTRING Z (0 0 9,2 3 9)'::geometry::box2d)::text;
SELECT 'roundtrip',  'BOX(1.5 2.5,3.5 4.5)'::box2d::text;
SELECT 'extent',     ST_Extent(g)::text FROM (VALUES ('POINT(0 0)'::geometry),('POINT(5 7)'::geometry)) v(g);
SELECT 'expand_d',   ST_Expand('LINESTRING(0 0,10 10)'::geometry::box2d, 1)::text;
SELECT 'expand_dxdy',ST_Expand('LINESTRING(0 0,10 10)'::geometry::box2d, 2, 3)::text;

-- Index keys must describe the edited coordinates.
CREATE TEMP TABLE quantized (id integer, g geometry);
INSERT INTO quantized VALUES
 (1, ST_QuantizeCoordinates('LINESTRING(1.2345 0,1.2345 1,1.2345 2)', 0)),
 (2, 'POINT(1.1 1)');
SELECT 'quantized', g <#> postgis_dropbbox(g), ST_Distance(g, postgis_dropbbox(g))
FROM quantized WHERE id = 1;
CREATE INDEX ON quantized USING gist (g);
SET enable_seqscan = off;
SELECT 'quantized-knn', id FROM quantized ORDER BY g <-> 'POINT(1 1)'::geometry;
RESET enable_seqscan;
DROP TABLE quantized;

SELECT 'wrap-point', ST_WrapX(postgis_addbbox('POINT(-10 1)'), 0, 30) <#> 'POINT(20 1)'::geometry;
SELECT 'swap-zm', ST_SwapOrdinates(g, 'zm') &&& 'POINT ZM(1 1 100 10)'::geometry
FROM (VALUES ('LINESTRING ZM(0 0 10 100,1 1 10 100,2 2 10 100)'::geometry)) AS v(g);
SELECT 'endpoint-m', ST_SetStartM(g, 999) &&& 'POINT ZM(0 0 10 999)'::geometry,
       ST_SetEndM(g, 999) &&& 'POINT ZM(2 2 10 999)'::geometry
FROM (VALUES ('LINESTRING ZM(0 0 10 100,1 1 10 100,2 2 10 100)'::geometry)) AS v(g);

SELECT label, ST_QuantizeCoordinates(g, 0) &&& p
FROM (VALUES
 ('quantized-poly', 'POLYGON((1.2345 0,2 0,2 1,1.2345 0))'::geometry, 'POINT(1 0)'::geometry),
 ('quantized-multi', 'MULTILINESTRING((1.2345 0,2 1),(3 1,4 0))', 'POINT(1 0)'),
 ('quantized-zm', 'LINESTRING ZM(0 0 1.2345 1.2345,1 1 2 2,2 0 3 3)', 'POINT ZM(0 0 1 1)')
) v(label,g,p);

SELECT 'quantized-m', ST_QuantizeCoordinates(g, 0, 0, 8, 0) &&& 'POINT M(0 0 1)'::geometry
FROM (VALUES ('LINESTRING M(0 0 1.2345,1 1 2,2 0 3)'::geometry)) AS v(g);
SELECT 'quantized-triangle', ST_QuantizeCoordinates('TRIANGLE((1.2345 0,2 0,2 1,1.2345 0))', 0)
       && 'POINT(1 0)'::geometry;
SELECT 'quantized-tin', ST_QuantizeCoordinates('TIN(((1.2345 0,2 0,2 1,1.2345 0)))', 0)
       && 'POINT(1 0)'::geometry;
SELECT 'swap-multi-zm', ST_SwapOrdinates(g, 'zm') &&& 'POINT ZM(1 1 100 10)'::geometry
FROM (VALUES ('MULTILINESTRING ZM((0 0 10 100,1 1 11 101),(2 2 12 102,3 3 13 103))'::geometry)) AS v(g);

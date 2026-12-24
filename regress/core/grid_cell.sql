WITH points(id, size, x, y) AS (
  VALUES
    ('square-positive', 2, 2.5, 4.5),
    ('square-negative', 1, -0.1, -1.1),
    ('square-edge', 1, 1, 0.25),
    ('square-corner', 1, 1, 1),
    ('square-below-corner', 1, 0.9999999999999999, 1),
    -- The quotient rounds up for X and down for Y. Use the actual square edges.
    ('square-rounded', 0.1, 1.7, -0.30000000000000004),
    ('square-int32-limits', 1, 2147483647.5, -2147483647.5)
), input AS (
  SELECT id, size, ST_Point(x, y, 3857) AS geom FROM points
)
SELECT id, i, j, ST_Covers(ST_Square(size, i, j, 'SRID=3857;POINT(0 0)'), geom)
FROM input CROSS JOIN LATERAL ST_SquareCell(size, geom)
ORDER BY id, i, j;

-- The three horizontal-edge cases use adjacent float8 values around the shared edge.
WITH points(id, size, x, y) AS (
  VALUES
    ('hex-positive', 2, 3, 2),
    ('hex-negative', 1, -1.5, -2.5),
    ('hex-edge', 1, 0, 0.8660254037844387),
    ('hex-below-edge', 1, 0, 0.8660254037844386),
    ('hex-above-edge', 1, 0, 0.8660254037844388),
    ('hex-slanted-edge', 1, -0.75, 0.43301270189221935),
    ('hex-near-slant', 0.1, 0.21665, -0.028838645946021816),
    ('hex-vertex', 1, 1, 0),
    ('hex-negative-vertex', 1, -1, 0),
    ('hex-past-vertex', 1, -0.49999999999999994, 0.8660254037844387),
    ('hex-above-zero', 1e25, 1.5e25, 1e-300),
    ('hex-large-size', 1.1e308, 0, 0),
    ('hex-subnormal', '5e-324'::float8, 0, '4e-323'::float8),
    ('hex-int32-max', 1, 3221225470.5, 0),
    ('hex-int32-min', 1, -3221225472, 0)
), input AS (
  SELECT id, size, ST_Point(x, y, 3857) AS geom FROM points
)
SELECT id, i, j, ST_Covers(ST_Hexagon(size, i, j, 'SRID=3857;POINT(0 0)'), geom)
FROM input CROSS JOIN LATERAL ST_HexagonCell(size, geom)
ORDER BY id, i, j;

SELECT 'square-empty', count(*) FROM ST_SquareCell(1, 'POINT EMPTY');
SELECT 'hex-empty', count(*) FROM ST_HexagonCell(1, 'POINT EMPTY');

-- Rounding a center or a row quotient can exclude the only covering cell.
WITH points(size, pt) AS (
  VALUES (3.464101615137755, ST_Point(0, 3)),
         (0.15789473684210528, ST_Point(3, 0)),
         (0.15789473684210528, ST_Point(-3, 0))
)
SELECT 'hex-grid-rounding', count(*)
FROM points CROSS JOIN LATERAL ST_HexagonCell(size, pt) c
JOIN LATERAL ST_HexagonGrid(size, pt) g USING (i, j)
WHERE ST_Covers(g.geom, pt);

-- One cell at INT32_MAX. A second row would expose a wrapped grid counter.
SELECT 'square-grid-end', (ST_SquareGrid(2147483648.0 / 2147483647.5,
  ST_Point(2147483648, 0))).i LIMIT 2;
SELECT 'hex-grid-end', (ST_HexagonGrid(2147483648.0 / 2147483647 / 1.7320508075688774,
  ST_Point(0, 2147483648))).j LIMIT 2;

SELECT * FROM ST_SquareCell(1, 'LINESTRING(0 0, 1 1)');
SELECT * FROM ST_SquareCell(1, 'MULTIPOINT EMPTY');
SELECT * FROM ST_SquareCell(0, 'POINT(0 0)');
SELECT * FROM ST_SquareCell('Infinity', 'POINT(0 0)');
SELECT * FROM ST_SquareCell(1, ST_Point('NaN', 0));
SELECT * FROM ST_SquareCell(1, 'POINT(2147483648 0)');
SELECT * FROM ST_SquareCell(1, 'POINT(0 -2147483648.5)');

SELECT * FROM ST_HexagonCell(1, 'MULTIPOINT(0 0)');
SELECT * FROM ST_HexagonCell(1, 'LINESTRING EMPTY');
SELECT * FROM ST_HexagonCell(-1, 'POINT(0 0)');
SELECT * FROM ST_HexagonCell('NaN', 'POINT(0 0)');
SELECT * FROM ST_HexagonCell(1, ST_Point(0, 'Infinity'));
SELECT * FROM ST_HexagonCell(1, 'POINT(0 -4000000000)');
-- The left column wins the vertex tie even when only the right column fits.
SELECT * FROM ST_HexagonCell(1, 'POINT(-3221225473 0)');

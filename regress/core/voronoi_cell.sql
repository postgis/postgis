-- #4392: ST_VoronoiCell window function (GEOS >= 3.12)

-- Multi-partition, custom window frame, Z ignored, NULL/EMPTY, < 2 non-empty sites, duplicate XY.
WITH sites(p, id, pt) AS (VALUES
  (1, 1, 'SRID=3857;POINT(0 0)'::geometry),
  (1, 2, 'SRID=3857;POINT Z(0 0 99)'),
  (1, 3, 'SRID=3857;POINT(2 0)'),
  (1, 4, 'SRID=3857;POINT(0 2)'),
  (1, 5, NULL),
  (1, 6, 'POINT EMPTY'),
  (2, 1, 'POINT(10 0)'),
  (2, 2, 'POINT(12 0)'),
  (3, 1, 'POINT(20 0)'),
  (4, 1, NULL)
), expected AS (
  SELECT p, ST_VoronoiPolygons(ST_Collect(ST_Force2D(pt) ORDER BY id)
    FILTER (WHERE pt IS NOT NULL AND NOT ST_IsEmpty(pt))) AS diagram
  FROM sites GROUP BY p
), cells AS (
  SELECT *, ST_VoronoiCell(pt) OVER (
    PARTITION BY p ORDER BY id ROWS BETWEEN CURRENT ROW AND CURRENT ROW) AS cell
  FROM sites
)
SELECT 'window.scalar', c.p, c.id,
  CASE WHEN pt IS NULL OR ST_IsEmpty(pt) OR c.p = 3 THEN cell IS NULL ELSE
    GeometryType(cell) = 'POLYGON' AND ST_SRID(cell) = ST_SRID(pt) AND ST_NDims(cell) = 2 AND
    ST_Covers(cell, pt) AND EXISTS (SELECT FROM ST_Dump(diagram) d WHERE ST_Equals(d.geom, cell))
  END
FROM cells c JOIN expected e USING (p) ORDER BY c.p, c.id;

-- Shuffled and reversed window order matches scalar diagram.
WITH sites(id, pt) AS (VALUES
  (1, 'SRID=3857;POINT(4 1)'::geometry),
  (2, NULL),
  (3, 'SRID=3857;POINT(-3 2)'),
  (4, 'SRID=3857;POINT EMPTY'),
  (5, 'SRID=3857;POINT(0 -4)'),
  (6, 'SRID=3857;POINT(2 3)')
), cells AS (
  SELECT *,
         ST_VoronoiCell(pt, ST_MakeEnvelope(-20, -20, 20, 20, 3857)) OVER (ORDER BY id) AS fwd,
         ST_VoronoiCell(pt, ST_MakeEnvelope(-20, -20, 20, 20, 3857)) OVER (ORDER BY id DESC) AS rev
  FROM sites
), diagram AS (
  SELECT ST_VoronoiPolygons(ST_Collect(pt), 0, ST_MakeEnvelope(-20, -20, 20, 20, 3857)) AS geom FROM sites
)
SELECT 'window.ordered', id,
  CASE WHEN pt IS NULL OR ST_IsEmpty(pt) THEN fwd IS NULL AND rev IS NULL ELSE
    COALESCE(ST_SRID(fwd) = 3857 AND ST_Equals(fwd, rev) AND ST_Covers(fwd, pt) AND EXISTS
      (SELECT FROM ST_Dump(diagram.geom) d WHERE ST_Equals(fwd, d.geom)), false)
  END
FROM cells CROSS JOIN diagram ORDER BY id;

-- Signed zero normalization: -0.0 and +0.0 share one cell.
WITH sites(id, pt) AS (VALUES
  (1, ST_MakePoint(0.0::float8, 0.0::float8)),
  (2, ST_MakePoint(-0.0::float8, 0.0::float8)),
  (3, ST_MakePoint(0.0::float8, -0.0::float8)),
  (4, ST_MakePoint(2.0::float8, 0.0::float8))
), cells AS (
  SELECT id, ST_VoronoiCell(pt) OVER (ORDER BY id DESC) AS cell FROM sites
)
SELECT 'window.signed_zero', count(DISTINCT cell) FILTER (WHERE id IN (1, 2, 3)), count(DISTINCT cell) FROM cells;

-- Different geometry types with the same XY bounds for extend_to.
WITH sites(id, pt, extent) AS (VALUES
  (1, 'POINT(0 0)'::geometry, 'LINESTRING(-20 -10,10 10)'::geometry),
  (2, 'POINT(2 0)', 'MULTIPOINT((-20 -10),(10 10))')
), cells AS (
  SELECT ST_VoronoiCell(pt, extend_to => extent) OVER () AS geom FROM sites
)
SELECT 'window.extent', ST_Equals(ST_Envelope(ST_Collect(geom)), ST_MakeEnvelope(-20, -10, 10, 10))
FROM cells;

-- nunique == 1 (>= 2 identical points) with and without extend_to.
WITH sites(pt) AS (VALUES ('POINT(0 0)'::geometry), ('POINT(0 0)')), cells AS (
  SELECT ST_VoronoiCell(pt) OVER () AS a,
         ST_VoronoiCell(pt, ST_MakeEnvelope(-2, -2, 2, 2)) OVER () AS b
  FROM sites
)
SELECT 'window.coincident', count(a), count(b), bool_and(ST_Equals(b, ST_MakeEnvelope(-2, -2, 2, 2)))
FROM cells;

-- With coincident sites, a degenerate clipping extent returns NULL.
WITH extents(id, geom) AS (VALUES
  ('horizontal', 'LINESTRING(-2 0,2 0)'::geometry),
  ('vertical', 'LINESTRING(0 -2,0 2)'),
  ('point', 'POINT(2 0)'),
  ('zero', 'POINT(0 0)')
), cells AS (
  SELECT id, ST_VoronoiCell('POINT(0 0)', geom) OVER (PARTITION BY id) AS cell
  FROM extents CROSS JOIN generate_series(1, 2)
)
SELECT 'window.degenerate', id, count(cell) FROM cells GROUP BY id ORDER BY id;

-- Collinear distinct sites with a linear extent still produce polygons.
WITH axes(id, dx, dy) AS (VALUES ('horizontal', 1, 0), ('vertical', 0, 1)),
cells AS (
  SELECT id, pt, ST_VoronoiCell(pt, extent) OVER (PARTITION BY id) AS cell
  FROM axes CROSS JOIN generate_series(-1, 1) AS i
  CROSS JOIN LATERAL (
    SELECT ST_MakePoint(i * dx, i * dy) AS pt,
           ST_MakeLine(ST_MakePoint(-2 * dx, -2 * dy), ST_MakePoint(2 * dx, 2 * dy)) AS extent
  ) AS inputs
)
SELECT 'window.collinear', id, count(DISTINCT cell),
       bool_and(COALESCE(ST_GeometryType(cell) = 'ST_Polygon' AND ST_Covers(cell, pt), false))
FROM cells GROUP BY id ORDER BY id;

-- Large partition.
WITH pts AS (
  SELECT i, ST_MakePoint((i % 37) * 1.5, (i / 37) * 1.5) AS pt
  FROM generate_series(0, 999) AS i
), cells AS (
  SELECT pt, ST_VoronoiCell(pt) OVER () AS cell FROM pts
)
SELECT 'window.large', count(*), count(cell), bool_and(ST_Covers(cell, pt)) FROM cells;

-- Toasted/compressed large (>4KB) Polygon extent exercises PG_DETOAST_DATUM copy + pfree.
CREATE TEMP TABLE voronoi_toast_extent (id int, pt geometry, ext geometry);
INSERT INTO voronoi_toast_extent
WITH buf AS (SELECT ST_Buffer('POINT(0 0)'::geometry, 20.0, 200) AS ext)
SELECT i, ST_MakePoint((i - 1.5) * 4.0, 0.0), ext
FROM buf, generate_series(1, 2) AS i;
SELECT 'window.toasted_extent', count(*), count(cell),
       bool_and(ST_MemSize(ext) > 4096 AND ST_Covers(cell, pt) AND round(ST_Area(cell)::numeric, 2) = 800.00)
FROM (SELECT pt, ext, ST_VoronoiCell(pt, ext) OVER (ORDER BY id) AS cell FROM voronoi_toast_extent) s;
DROP TABLE voronoi_toast_extent;

-- Scalar ST_VoronoiPolygons remains unambiguous.
SELECT 'scalar.unambiguous', ST_NumGeometries(ST_VoronoiPolygons('MULTIPOINT(0 0, 2 0)'::geometry));

-- Error cases.
SELECT ST_VoronoiCell('POINT(0 0)');
SELECT ST_VoronoiCell('MULTIPOINT((0 0),(1 1))') OVER ();
SELECT ST_VoronoiCell('POINT(0 0)', 'POINT EMPTY') OVER ();
SELECT ST_VoronoiCell('POINT(0 0)', ST_MakePoint('Infinity', 0)) OVER ();
SELECT ST_VoronoiCell('POINT(0 0)', ST_MakePoint('NaN', 0)) OVER ();
SELECT ST_VoronoiCell(pt) OVER () FROM (VALUES ('POINT(0 0)'::geometry), ('SRID=4326;POINT(1 1)')) s(pt);
SELECT ST_VoronoiCell(ST_MakePoint(i, i), CASE WHEN i = 1 THEN NULL ELSE ST_MakePoint(0, 0) END) OVER () FROM generate_series(1, 2) i;
SELECT ST_VoronoiCell(ST_MakePoint(i, i), ST_MakePoint(i, i)) OVER () FROM generate_series(1, 2) i;
SELECT ST_VoronoiCell(ST_MakePoint('Infinity', 0)) OVER ();
SELECT ST_VoronoiCell(ST_MakePoint('NaN', 0)) OVER ();

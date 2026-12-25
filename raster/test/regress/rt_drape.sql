WITH r AS (
  SELECT ST_SetValues(
    ST_AddBand(
      ST_AddBand(
        ST_MakeEmptyRaster(3, 2, 0, 2, 1.0, -1.0, 0, 0, 4326),
        1, '32BF', 0, -999
      ),
      2, '32BF', 100, -999
    ),
    1, 1, 1,
    ARRAY[
      ARRAY[10.0::float8, 50.0::float8, 90.0::float8],
      ARRAY[40.0::float8, -999.0::float8, 20.0::float8]
    ]
  ) AS rast
)
-- Point & MultiPoint cases
SELECT label, ST_AsText(ST_Drape(g::geometry, rast)),
       ST_AsText(ST_Drape(g::geometry, rast, 1, 'nearest'))
FROM r, (VALUES
  ('pt center', 'SRID=4326;POINT(0.5 1.5)'),
  ('pt outside', 'SRID=4326;POINT Z(-1 1 7)'),
  ('pt nodata', 'SRID=4326;POINT Z(1.5 0.5 12)'),
  ('pt m', 'SRID=4326;POINT M(0.5 1.5 9)'),
  ('pt empty', 'SRID=4326;POINT EMPTY'),
  ('mpt', 'SRID=4326;MULTIPOINT ZM((0.5 1.5 1 2),(1.5 0.5 3 4),(-1 1 5 6))')
) AS pts(label, g) ORDER BY label;

-- LineString bilinear (default) vs nearest across valid, NODATA, outside, vertical, and measures
WITH r AS (
  SELECT ST_SetValues(
    ST_AddBand(
      ST_MakeEmptyRaster(2, 2, 0, 2, 1.0, -1.0, 0, 0, 4326),
      1, '16BSI', 0, -999
    ),
    1, 1, 1,
    ARRAY[ARRAY[10.0::float8, 50.0::float8], ARRAY[40.0::float8, 20.0::float8]]
  ) AS rast
)
-- Snap non-degenerate lines to 1e-12 so ±1 ULP FMA drift at grid crossings prints as 0.
SELECT label,
       CASE WHEN label = 'vertical'
            THEN ST_AsText(ST_Drape(g::geometry, rast))
            ELSE ST_AsText(ST_SnapToGrid(ST_Drape(g::geometry, rast), 1e-12)) END AS bil,
       CASE WHEN label = 'vertical'
            THEN ST_AsText(ST_Drape(g::geometry, rast, 1, 'nearest'))
            ELSE ST_AsText(ST_SnapToGrid(ST_Drape(g::geometry, rast, 1, 'nearest'), 1e-12)) END AS nr,
       ST_AsEWKB(ST_Drape(g::geometry, rast)) =
       ST_AsEWKB(ST_Reverse(ST_Drape(ST_Reverse(g::geometry), rast))) AS rev_bil,
       ST_AsEWKB(ST_Drape(g::geometry, rast, 1, 'nearest')) =
       ST_AsEWKB(ST_Reverse(ST_Drape(ST_Reverse(g::geometry), rast, 1, 'nearest'))) AS rev_nr
FROM r, (VALUES
  ('cross mid', 'SRID=4326;LINESTRING(-1 1,3 1)'),
  ('centers', 'SRID=4326;LINESTRING(0.5 1.5,1.5 1.5)'),
  ('diag zm', 'SRID=4326;LINESTRING ZM(-0.5 -0.5 10 0,2.5 2.5 40 30)'),
  ('outside', 'SRID=4326;LINESTRING Z(-2 1 5,-1 1 9)'),
  ('vertical', 'SRID=4326;LINESTRING Z(0.5 1.5 99,0.5 1.5 88)'),
  ('empty', 'SRID=4326;LINESTRING EMPTY')
) AS lines(label, g) ORDER BY label;

-- NODATA gap, bandnumber=2, MultiLineString, Polygon, MultiPolygon, GeometryCollection
WITH r AS (
  SELECT ST_SetValues(
    ST_AddBand(
      ST_AddBand(
        ST_MakeEmptyRaster(3, 1, 0, 1, 1.0, -1.0, 0, 0, 4326),
        1, '32BF', 0, -999
      ),
      2, '32BF', 77, -999
    ),
    1, 1, 1,
    ARRAY[ARRAY[10.0::float8, -999.0::float8, 30.0::float8]]
  ) AS rast
)
SELECT 'nodata gap bil', ST_AsText(ST_SnapToGrid(ST_Drape('SRID=4326;LINESTRING Z(-1 0.5 7,4 0.5 17)'::geometry, rast), 1e-12)) FROM r;
WITH r AS (
  SELECT ST_SetValues(
    ST_AddBand(
      ST_MakeEmptyRaster(3, 1, 0, 1, 1.0, -1.0, 0, 0, 4326),
      1, '32BF', 0, -999
    ),
    1, 1, 1,
    ARRAY[ARRAY[10.0::float8, -999.0::float8, 30.0::float8]]
  ) AS rast
)
SELECT 'nodata gap nr', ST_AsText(ST_SnapToGrid(ST_Drape('SRID=4326;LINESTRING Z(-1 0.5 5,4 0.5 15)'::geometry, rast, 1, 'nearest'), 1e-12)) FROM r;
WITH r AS (
  SELECT ST_SetValues(
    ST_AddBand(
      ST_AddBand(
        ST_MakeEmptyRaster(3, 1, 0, 1, 1.0, -1.0, 0, 0, 4326),
        1, '32BF', 0, -999
      ),
      2, '32BF', 77, -999
    ),
    1, 1, 1,
    ARRAY[ARRAY[10.0::float8, -999.0::float8, 30.0::float8]]
  ) AS rast
)
SELECT 'band2', ST_AsText(ST_Drape('SRID=4326;POINT(1.5 0.5)'::geometry, rast, 2)) FROM r;

-- Polygon, MultiPolygon, MultiLineString, GeometryCollection, and skewed/rotated raster
WITH r AS (
  SELECT ST_SetValues(
    ST_AddBand(
      ST_MakeEmptyRaster(2, 2, 0, 0, 1.0, 1.0, 0.5, -0.5, 0),
      1, '32BF', 0, -999
    ),
    1, 1, 1,
    ARRAY[ARRAY[1.0::float8, 2.0::float8], ARRAY[3.0::float8, 4.0::float8]]
  ) AS rast
)
SELECT label, ST_IsValid(ST_Force2D(d)), ST_NPoints(d) > 0, ST_ZMin(d) <= ST_ZMax(d)
FROM r, (VALUES
  ('mline', 'MULTILINESTRING((0 0,2 0),(2 0,2 2))'),
  ('poly', 'POLYGON((-1 -1,3 -1,3 3,-1 3,-1 -1))'),
  ('mpoly', 'MULTIPOLYGON(((0 0,1 0,1 1,0 1,0 0)),((5 5,6 5,6 6,5 6,5 5)))'),
  ('coll', 'GEOMETRYCOLLECTION(POINT(0.5 0.5),LINESTRING(0 0,2 0),POLYGON EMPTY)')
) AS geoms(label, g),
LATERAL (SELECT ST_Drape(g::geometry, rast) AS d) s ORDER BY label;

-- Nearest directional variants
WITH r AS (
  SELECT ST_SetValues(
    ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 2, 1.0, -1.0, 0, 0, 0), 1, '16BSI', 0, -999),
    1, 1, 1,
    ARRAY[ARRAY[10.0::float8, 50.0::float8], ARRAY[40.0::float8, 20.0::float8]]
  ) AS rast
)
SELECT mode, ST_Z(ST_Drape('POINT(1.0 1.0)'::geometry, rast, 1, mode))
FROM r, (VALUES ('nearest'), ('nearest-ul'), ('nearest-ur'), ('nearest-ll'), ('nearest-lr')) AS m(mode)
ORDER BY mode;

-- Clean errors: out-of-range bandnumber, empty raster, unknown resample, SRID mismatch, unsupported geom
SELECT ST_Drape('POINT(0 0)'::geometry, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 2, 1, -1, 0, 0, 0), 1, '8BUI', 1), 0);
SELECT ST_Drape('POINT(0 0)'::geometry, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 2, 1, -1, 0, 0, 0), 1, '8BUI', 1), 2);
SELECT ST_Drape('POINT(0 0)'::geometry, ST_MakeEmptyRaster(2, 2, 0, 2, 1, -1, 0, 0, 0), 1);
SELECT ST_Drape('POINT(0 0)'::geometry, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 2, 1, -1, 0, 0, 0), 1, '8BUI', 1), 1, 'bicubic');
SELECT ST_Drape('SRID=4326;POINT(0 0)'::geometry, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 2, 1, -1, 0, 0, 0), 1, '8BUI', 1));
SELECT ST_Drape('CIRCULARSTRING(0 0,1 1,2 0)'::geometry, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 2, 1, -1, 0, 0, 0), 1, '8BUI', 1));
SELECT ST_Drape('POINT(0 0)'::geometry, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 2, 1, -1, 0, 0, 0), 1, '8BUI', 1), 1, 'bilinear', 'x');

-- Drape M dimension and chain Z + M from two bands.
WITH r AS (
  SELECT ST_SetValues(
    ST_SetValues(
      ST_AddBand(
        ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 2, 1.0, -1.0, 0, 0, 0), 1, '16BSI', 0, -999),
        2, '16BSI', 0, -999
      ),
      1, 1, 1, ARRAY[ARRAY[10.0::float8, 50.0::float8], ARRAY[40.0::float8, 20.0::float8]]
    ),
    2, 1, 1, ARRAY[ARRAY[100.0::float8, 500.0::float8], ARRAY[400.0::float8, 200.0::float8]]
  ) AS rast
)
SELECT 'dim m', ST_AsText(ST_SnapToGrid(ST_Drape('LINESTRING(-1 1,3 1)'::geometry, rast, 1, 'bilinear', 'm'), 1e-12)) FROM r
UNION ALL
SELECT 'dim M keep z', ST_AsText(ST_SnapToGrid(ST_Drape('LINESTRING Z(-1 1 7,3 1 15)'::geometry, rast, 1, 'bilinear', 'M'), 1e-12)) FROM r
UNION ALL
SELECT 'chain zm', ST_AsText(ST_SnapToGrid(ST_Drape(ST_Drape('LINESTRING(-1 1,3 1)'::geometry, rast, 1, 'bilinear', 'z'), rast, 2, 'bilinear', 'm'), 1e-12)) FROM r;

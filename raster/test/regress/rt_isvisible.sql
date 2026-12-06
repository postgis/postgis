SET postgis.gdal_enabled_drivers = 'GTiff';

-- A long world distance can span only a few very narrow raster cells.
WITH dem AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(10, 10, 0, 0, 1e-9, -1, 0, 0, 3857), '32BF'::text, 0, NULL) AS rast
)
SELECT 'isvisible-anisotropic',
	ST_IsVisible(rast, a, b),
	ST_IsVisible(ST_SetValue(rast, 1, 1, 5, 100), a, b)
FROM dem, (VALUES (
	ST_PointZ(5e-10, -0.5, 1, 3857),
	ST_PointZ(5e-10, -8.5, 1, 3857)
)) AS pts(a, b);

-- A strongly rotated transform needs both axes of the inverse grid.
WITH dem AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(10, 10, 0, 0, 0.1, -0.1, 1, 1, 3857), '32BF'::text, 0, NULL) AS rast
)
SELECT 'isvisible-rotated',
	ST_IsVisible(rast, a, b),
	ST_IsVisible(ST_SetValue(rast, 1, 5, 1, 100), a, b)
FROM dem, (VALUES (
	ST_PointZ(0.55, 0.45, 1, 3857),
	ST_PointZ(1.35, 8.45, 1, 3857)
)) AS pts(a, b);

WITH dem AS (
	SELECT ST_SetSRID(
		ST_AddBand(
			ST_MakeEmptyRaster(5, 5, 0, 5, 1, -1, 0, 0, 0),
			'32BF'::text, 0, NULL
		),
		3857
	) AS rast
)
SELECT 'isvisible-flat',
	ST_IsVisible(
		rast,
		ST_SetSRID(ST_PointZ(0.5, 2.5, 1), 3857),
		ST_SetSRID(ST_PointZ(4.5, 2.5, 1), 3857)
	)
FROM dem;

WITH dem AS (
	SELECT ST_SetSRID(
		ST_AddBand(
			ST_MakeEmptyRaster(5, 5, 0, 5, 1, -1, 0, 0, 0),
			'32BF'::text, 0, NULL
		),
		3857
	) AS rast
)
SELECT 'isvisible-curvature-bool',
	ST_IsVisible(
		rast,
		ST_SetSRID(ST_PointZ(0.5, 2.5, 1), 3857),
		ST_SetSRID(ST_PointZ(4.5, 2.5, 1), 3857),
		true
	)
FROM dem;

WITH dem AS (
	SELECT ST_SetSRID(
		ST_AddBand(
			ST_MakeEmptyRaster(5, 5, 0, 5, 1, -1, 0, 0, 0),
			'32BF'::text, 0, NULL
		),
		3857
	) AS rast
)
SELECT 'isvisible-target-off-center',
	ST_IsVisible(
		rast,
		ST_SetSRID(ST_PointZ(0.5, 2.5, 1), 3857),
		ST_SetSRID(ST_PointZ(4.01, 2.99, 1), 3857)
	)
FROM dem;

WITH dem AS (
	SELECT ST_SetValue(
		ST_SetSRID(
			ST_AddBand(
				ST_MakeEmptyRaster(5, 5, 0, 5, 1, -1, 0, 0, 0),
				'32BF'::text, 0, NULL
			),
			3857
		),
		1, 3, 3, 10
	) AS rast
)
SELECT 'isvisible-blocked',
	ST_IsVisible(
		rast,
		ST_SetSRID(ST_PointZ(0.5, 2.5, 1), 3857),
		ST_SetSRID(ST_PointZ(4.5, 2.5, 1), 3857)
	)
FROM dem;

WITH dem AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(5, 1, 0, 1, 1, -1, 0, 0, 0),
		'32BF'::text, 0, NULL
	) AS rast
)
SELECT 'isvisible-srid',
	ST_IsVisible(
		rast,
		ST_SetSRID(ST_PointZ(0.5, 0.5, 1), 4326),
		ST_PointZ(4.5, 0.5, 1)
	)
FROM dem;

WITH dem AS (
	SELECT ST_SetSRID(
		ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 5, 1, -1, 0, 0, 0), '32BF'::text, 0, NULL),
		3857
	) AS rast
)
SELECT 'isvisible-null',
	ST_IsVisible(NULL::raster,
		ST_SetSRID(ST_Point(0.5, 2.5), 3857),
		ST_SetSRID(ST_Point(4.5, 2.5), 3857)) IS NULL
FROM dem;

WITH dem AS (
	SELECT ST_SetSRID(
		ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 5, 1, -1, 0, 0, 0), '32BF'::text, 0, NULL),
		3857
	) AS rast
)
SELECT 'isvisible-degenerate',
	ST_IsVisible(rast,
		ST_SetSRID(ST_PointZ(2.5, 2.5, 1), 3857),
		ST_SetSRID(ST_PointZ(2.5, 2.5, 2), 3857))
FROM dem;

WITH dem AS (
	SELECT ST_SetSRID(
		ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 5, 1, -1, 0, 0, 0), '32BF'::text, 0, NULL),
		3857
	) AS rast
)
SELECT 'isvisible-m-dimension',
	ST_IsVisible(rast,
		ST_SetSRID(ST_PointM(0.5, 2.5, 10), 3857),
		ST_SetSRID(ST_PointM(4.5, 2.5, 20), 3857))
FROM dem;

WITH dem AS (
	SELECT ST_SetSRID(
		ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 5, 1, -1, 0, 0, 0), '32BF'::text, 0, NULL),
		3857
	) AS rast
)
SELECT 'isvisible-empty-point',
	ST_IsVisible(rast, ST_SetSRID('POINT EMPTY'::geometry, 3857),
		ST_SetSRID(ST_Point(4.5, 2.5), 3857))
FROM dem;

WITH dem AS (
	SELECT ST_SetSRID(
		ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 5, 1, -1, 0, 0, 0), '32BF'::text, 0, NULL),
		3857
	) AS rast
)
SELECT 'isvisible-collection',
	ST_IsVisible(rast, ST_SetSRID('MULTIPOINT((0.5 2.5),(1.5 2.5))'::geometry, 3857),
		ST_SetSRID(ST_Point(4.5, 2.5), 3857))
FROM dem;

WITH dem AS (
	SELECT ST_SetSRID(
		ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 5, 1, -1, 0, 0, 0), '32BF'::text, 0, NULL),
		3857
	) AS rast
)
SELECT 'isvisible-both-off-center-diag',
	ST_IsVisible(rast,
		ST_SetSRID(ST_PointZ(0.99, 4.01, 1), 3857),
		ST_SetSRID(ST_PointZ(4.01, 0.99, 1), 3857))
FROM dem;

WITH dem AS (
	SELECT ST_SetSRID(
		ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 5, 1, -1, 0, 0, 0), '32BF'::text, 0, NULL),
		3857
	) AS rast
)
SELECT 'isvisible-out-of-bounds',
	ST_IsVisible(rast,
		ST_SetSRID(ST_PointZ(-5.0, 2.5, 1), 3857),
		ST_SetSRID(ST_PointZ(4.5, 2.5, 1), 3857)),
	ST_IsVisible(rast,
		ST_SetSRID(ST_PointZ(0.5, 2.5, 1), 3857),
		ST_SetSRID(ST_PointZ(10.0, 2.5, 1), 3857))
FROM dem;

SELECT 'isvisible-empty-raster',
	ST_IsVisible(
		ST_SetSRID(
			ST_AddBand(ST_MakeEmptyRaster(0, 0, 0, 5, 1, -1, 0, 0, 0), '32BF'::text, 0, NULL),
			3857
		),
		ST_SetSRID(ST_PointZ(0.5, 2.5, 1), 3857),
		ST_SetSRID(ST_PointZ(4.5, 2.5, 1), 3857));

WITH dem AS (
	SELECT ST_SetValue(
		ST_AddBand(
			ST_SetSRID(
				ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 5, 1, -1, 0, 0, 0), '32BF'::text, 0, NULL),
				3857
			),
			'32BF'::text, 0, NULL
		),
		1, 3, 3, 10
	) AS rast
)
SELECT 'isvisible-multiband',
	ST_IsVisible(rast,
		ST_SetSRID(ST_PointZ(0.5, 2.5, 1), 3857),
		ST_SetSRID(ST_PointZ(4.5, 2.5, 1), 3857))
FROM dem;

WITH dem AS (
	SELECT ST_SetValue(
		ST_SetSRID(
			ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 5, 1, -1, 0.5, 0.2, 0), '32BF'::text, 0, NULL),
			3857
		),
		1, 3, 3, 100
	) AS rast
)
SELECT 'isvisible-skewed',
	ST_IsVisible(rast,
		ST_SetSRID(ST_PointZ(1.75, 2.6, 1), 3857),
		ST_SetSRID(ST_PointZ(5.75, 3.4, 1), 3857)),
	ST_IsVisible(rast,
		ST_SetSRID(ST_PointZ(1.75, 2.6, 1), 3857),
		ST_SetSRID(ST_PointZ(3.2, 2.8, 1), 3857))
FROM dem;

WITH dem AS (
	SELECT ST_SetSRID(
		ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 5, 1, -1, 0, 0, 0), '32BF'::text, 0, NULL),
		3857
	) AS rast
)
SELECT 'isvisible-coord-nan',
	ST_IsVisible(rast,
		ST_SetSRID(ST_PointZ('NaN'::float8, 2.5, 1), 3857),
		ST_SetSRID(ST_PointZ(4.5, 2.5, 1), 3857))
FROM dem;

WITH dem AS (
	SELECT ST_SetValue(
		ST_SetSRID(
			ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 5, 1, -1, 0, 0, 0), '32BF'::text, 0, NULL),
			3857
		),
		1, 3, 3, 5
	) AS rast
)
SELECT 'isvisible-ridge-zm',
	ST_IsVisible(rast,
		ST_SetSRID(ST_PointZ(0.5, 2.5, 6), 3857),
		ST_SetSRID(ST_PointZ(4.5, 2.5, 6), 3857)),
	ST_IsVisible(rast,
		ST_SetSRID(ST_PointZ(0.5, 2.5, 1), 3857),
		ST_SetSRID(ST_PointZ(4.5, 2.5, 1), 3857)),
	ST_IsVisible(rast,
		ST_SetSRID(ST_PointM(0.5, 2.5, 6), 3857),
		ST_SetSRID(ST_PointM(4.5, 2.5, 6), 3857))
FROM dem;

WITH dem AS (
	SELECT ST_SetSRID(
		ST_AddBand(ST_MakeEmptyRaster(3, 1, 0, 100000, 100000, -100000, 0, 0, 0), '32BF'::text, 0, NULL),
		3857
	) AS rast
)
SELECT 'isvisible-curvature-flip',
	ST_IsVisible(rast,
		ST_SetSRID(ST_PointZ(50000, 50000, 500), 3857),
		ST_SetSRID(ST_PointZ(250000, 50000, 500), 3857),
		curvature => false),
	ST_IsVisible(rast,
		ST_SetSRID(ST_PointZ(50000, 50000, 500), 3857),
		ST_SetSRID(ST_PointZ(250000, 50000, 500), 3857),
		curvature => true)
FROM dem;

-- A point below the DEM cannot see or be seen, even in the same cell.
WITH dem AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(5, 1, 0, 1, 1, -1, 0, 0, 3857),
		'32BF'::text, 0, NULL) AS rast
)
SELECT 'isvisible-endpoint-depth', x, z,
	ST_IsVisible(rast, a, b), ST_IsVisible(rast, b, a),
	ST_IsVisible(rast, a, b, true), ST_IsVisible(rast, b, a, true)
FROM dem CROSS JOIN (VALUES (0.5), (1.5), (4.5)) AS targets(x)
CROSS JOIN (VALUES (-1), (0), (1)) AS heights(z)
CROSS JOIN LATERAL (
	SELECT ST_PointZ(0.5, 0.5, 1, 3857) AS a, ST_PointZ(x, 0.5, z, 3857) AS b
) AS points
ORDER BY x, z;

-- A negative offset remains invisible when its DEM cell is NODATA.
WITH dem AS (
	SELECT ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 1, 1, -1, 0, 0, 3857),
		'32BF'::text, 0, -9999), 1, 2, 1, NULL) AS rast
)
SELECT 'isvisible-endpoint-depth-nodata', ST_Value(rast, 1, 2, 1) IS NULL,
	ST_IsVisible(rast, a, b), ST_IsVisible(rast, b, a),
	ST_IsVisible(rast, a, b, true), ST_IsVisible(rast, b, a, true)
FROM dem CROSS JOIN (
	SELECT ST_PointZ(0.5, 0.5, 1, 3857) AS a, ST_PointZ(1.5, 0.5, -1, 3857) AS b
) AS points;

SELECT 'isvisible-empty-0bands',
	ST_IsVisible(
		ST_SetSRID(ST_MakeEmptyRaster(0, 0, 0, 5, 1, -1, 0, 0, 0), 3857),
		ST_SetSRID(ST_PointZ(0.5, 2.5, 1), 3857),
		ST_SetSRID(ST_PointZ(4.5, 2.5, 1), 3857));

SELECT 'isvisible-nonempty-0bands',
	ST_IsVisible(
		ST_SetSRID(ST_MakeEmptyRaster(5, 5, 0, 5, 1, -1, 0, 0, 0), 3857),
		ST_SetSRID(ST_PointZ(0.5, 2.5, 1), 3857),
		ST_SetSRID(ST_PointZ(4.5, 2.5, 1), 3857));

SELECT 'isvisible-pointb-srid',
	ST_IsVisible(
		ST_SetSRID(ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 5, 1, -1, 0, 0, 0), '32BF'::text, 0, NULL), 3857),
		ST_SetSRID(ST_PointZ(0.5, 2.5, 1), 3857),
		ST_SetSRID(ST_PointZ(4.5, 2.5, 1), 4326));

SELECT 'isvisible-pointb-invalid',
	ST_IsVisible(
		ST_SetSRID(ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 5, 1, -1, 0, 0, 0), '32BF'::text, 0, NULL), 3857),
		ST_SetSRID(ST_PointZ(0.5, 2.5, 1), 3857),
		ST_SetSRID('LINESTRING(0 0, 1 1)'::geometry, 3857));

SELECT 'isvisible-srid0',
	ST_IsVisible(
		ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 5, 1, -1, 0, 0, 0), '32BF'::text, 0, NULL),
		ST_PointZ(0.5, 2.5, 1),
		ST_PointZ(4.5, 2.5, 1));

WITH dem AS (
	SELECT ST_SetSRID(
		ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 5, 1, -1, 0, 0, 0), '32BF'::text, 0, NULL),
		3857
	) AS rast
)
SELECT 'isvisible-null-curvature',
	ST_IsVisible(rast, ST_SetSRID(ST_PointZ(0.5, 2.5, 1), 3857), ST_SetSRID(ST_PointZ(4.5, 2.5, 1), 3857), NULL) IS NULL
FROM dem;

-- Equivalent projected DEMs expressed in metres and US survey feet.
WITH variants(srid, unit_scale) AS (VALUES (26943, 1.0::float8), (2227, 3937.0::float8/1200)),
dem AS (
	SELECT srid, unit_scale,
		ST_AddBand(ST_MakeEmptyRaster(3, 1, 0, 100000 * unit_scale,
			100000 * unit_scale, -100000 * unit_scale, 0, 0, srid), '32BF'::text, 0, NULL) AS rast
	FROM variants
)
SELECT 'isvisible-curvature-units', srid, ST_IsVisible(rast,
	ST_PointZ(50000 * unit_scale, 50000 * unit_scale, 1000 * unit_scale, srid),
	ST_PointZ(250000 * unit_scale, 50000 * unit_scale, 1000 * unit_scale, srid), true)
FROM dem ORDER BY srid;

-- The stored 10000.24 and its next larger double straddle the pixel boundary.
WITH dem AS (
	SELECT ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(40, 1, 10000, 1, 0.02, -0.02, 0, 0, 3857),
		'32BF'::text, 0, NULL), 1, 12, 1, 100) AS rast
)
SELECT 'isvisible-target-boundary',
	ST_IsVisible(rast, ST_PointZ(10000.21, 0.99, 1, 3857), ST_PointZ(10000.240000000002, 0.99, 1, 3857)),
	ST_IsVisible(rast, ST_PointZ(10000.21, 0.99, 1, 3857), ST_PointZ(10000.24, 0.99, 1, 3857)),
	ST_IsVisible(rast, ST_PointZ(10000.21, 0.99, 1, 3857), ST_PointZ(10000.23, 0.99, 1, 3857))
FROM dem;

-- The raster header suffices when a point is outside, even with an unavailable CRS.
WITH dem AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(10, 10, 0, 0, 1, -1, 0, 0, 998888),
		'32BF'::text, 0, NULL) AS rast
)
SELECT 'isvisible-outside-before-conversion',
	ST_IsVisible(rast, ST_PointZ(-20, -20, 1, 998888), ST_PointZ(8.5, -0.5, 1, 998888))
FROM dem;

-- The existing out-db fixture provides a real band for the bounds and error paths.
SET postgis.enable_outdb_rasters = true;
CREATE TEMP TABLE isvisible_outdb AS
SELECT ST_AddBand(ST_MakeEmptyRaster(90, 50, 0, 0, 1, -1, 0, 0, 0),
	1, (:'regdir' || '/../raster/test/regress/loader/testraster.tif')::text, ARRAY[1]) AS rast;
SET postgis.enable_outdb_rasters = false;
SELECT 'isvisible-outdb-outside', ST_IsVisible(rast, ST_Point(-1, -1), ST_Point(1, -1))
FROM isvisible_outdb;
SELECT ST_IsVisible(rast, ST_Point(1.5, -1.5), ST_Point(3.5, -1.5)) FROM isvisible_outdb;
SET postgis.enable_outdb_rasters = true;
SELECT 'isvisible-outdb-recovered', ST_IsVisible(rast, ST_Point(1.5, -1.5), ST_Point(1.5, -1.5))
FROM isvisible_outdb;
DROP TABLE isvisible_outdb;
RESET postgis.enable_outdb_rasters;

SET postgis.gdal_cpl_debug = on;
SET postgis.gdal_enabled_drivers = 'DISABLE_ALL';
SELECT 'isvisible-disabled-gtiff',
	ST_IsVisible(
		ST_SetSRID(ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 5, 1, -1, 0, 0, 0), '32BF'::text, 0, NULL), 3857),
		ST_SetSRID(ST_PointZ(0.5, 2.5, 1), 3857),
		ST_SetSRID(ST_PointZ(4.5, 2.5, 1), 3857));
SET postgis.gdal_enabled_drivers = 'GTiff';
SET postgis.gdal_cpl_debug = off;
SELECT 'isvisible-recovered-gtiff',
	ST_IsVisible(
		ST_SetSRID(ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 5, 1, -1, 0, 0, 0), '32BF'::text, 0, NULL), 3857),
		ST_SetSRID(ST_PointZ(0.5, 2.5, 1), 3857),
		ST_SetSRID(ST_PointZ(4.5, 2.5, 1), 3857));

-- Peaks outside the bilinear support of the segment cannot block either direction.
WITH terrain AS (
  SELECT ST_AddBand(ST_MakeEmptyRaster(11,5,400000,5300000,10,-10,0,0,32632),'32BF'::text,0,NULL) AS rast,
         ST_PointZ(400005,5299995,1.5,32632) AS a, ST_PointZ(400105,5299955,1.5,32632) AS b
), peaks AS (
  SELECT ST_SetValue(rast,1,x,y,h) AS dem, x, y, h, a, b
  FROM terrain CROSS JOIN (VALUES (4,4,30),(8,2,30),(5,1,30),(6,3,30),(6,3,1)) AS peak(x,y,h)
)
SELECT 'isvisible-off-path', x, y, h, ST_IsVisible(dem,a,b), ST_IsVisible(dem,b,a),
       ST_IsVisible(dem,a,b,true), ST_IsVisible(dem,b,a,true)
FROM peaks ORDER BY x,y,h;

-- At height 0.4 the obstruction is inside the patch and away from the midpoint.
WITH terrain AS (
  SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(2,2,0,2,1,-1,0,0,3857),'32BF'::text,0,NULL),
                      1,1,1,ARRAY[[0,2],[2,0]]::float8[]) AS rast
), sightlines AS (
  SELECT rast, h1, h2, ST_PointZ(0.5,1.5,h1,3857) AS a, ST_PointZ(1.5,0.5,h2,3857) AS b
  FROM terrain CROSS JOIN (VALUES (0.4,1.7),(0.5,1.7),(1.0,1.0)) AS heights(h1,h2)
)
SELECT 'isvisible-patch', h1, h2, ST_IsVisible(rast,a,b), ST_IsVisible(rast,b,a)
FROM sightlines ORDER BY h1,h2;

-- At height 49 the clearance is -169 * (t - 7/13)^2.
WITH terrain AS (
  SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(2,2,0,2,1,-1,0,0,3857),'8BUI'::text,0,NULL),
                      1,1,1,ARRAY[[0,84],[85,0]]::float8[]) AS rast
), sightlines AS (
  SELECT rast, label, h, ST_PointZ(0.5,1.5,h,3857) AS a, ST_PointZ(1.5,0.5,36,3857) AS b
  FROM terrain CROSS JOIN (VALUES
    ('below',48.99999999999999::float8),('touch',49::float8),('above',49.00000000000001::float8)
  ) AS heights(label,h)
)
SELECT 'isvisible-tangent', label, ST_IsVisible(rast,a,b), ST_IsVisible(rast,b,a)
FROM sightlines ORDER BY h;

-- This high gradient plane is exactly representable. Zero height is contact.
WITH terrain AS (
  SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(200,212,0,0,2,-3,1,1,0),'64BF'::text,0,NULL),1,1,1,
      ARRAY(SELECT ARRAY(SELECT 8796093022191*x+8796093022145*y FROM generate_series(0,199) x)
            FROM generate_series(0,211) y)::float8[]) AS rast
), sightline AS (
  SELECT ST_PointZ(1.5,-1,0,0) AS a, ST_PointZ(610.5,-435,0,0) AS b
)
SELECT 'isvisible-plane-contact', ST_IsVisible(rast,a,b), ST_IsVisible(rast,b,a)
FROM terrain, sightline;

-- A lower sample cannot block a horizontal view over otherwise level terrain.
-- Place the depression near the end of the first ray and halfway along the second.
WITH dem AS (
  SELECT width, height, ST_AddBand(ST_MakeEmptyRaster(width,height,0,0,1,-1,0,0,3857),
                                  '64BF'::text,10.1,NULL) AS rast,
         ST_Point(0.5,-0.5,3857) AS a, ST_Point(width-0.5,0.5-height,3857) AS b
  FROM (VALUES (4,34),(7,67)) AS sizes(width,height)
), profiles AS (
  SELECT width, z, ST_SetValue(rast,1,3,34,z) AS rast, a, b
  FROM dem CROSS JOIN (VALUES (0::float8),(10.1),(11)) AS samples(z)
)
SELECT 'isvisible-depression', width, z, ST_IsVisible(rast,a,b), ST_IsVisible(rast,b,a)
FROM profiles ORDER BY width,z;

-- Both grid edges and interior cell boundaries are half-open in raster coordinates.
WITH dem AS (
  SELECT ST_AddBand(ST_MakeEmptyRaster(4,1,0,1,1,-1,0,0,3857),'8BUI'::text,0,NULL) AS rast,
         ST_PointZ(0.5,0.5,1,3857) AS a
), cases AS (
  SELECT label, rast, a, ST_PointZ(x,0.5,1,3857) AS b
  FROM dem CROSS JOIN (VALUES ('before',-0.0000001),('first',0),('last',3.9999999),('after',4)) AS poses(label,x)
)
SELECT 'isvisible-outer-edge', label, ST_IsVisible(rast,a,b), ST_IsVisible(rast,b,a)
FROM cases ORDER BY label;

WITH dem AS (
  SELECT ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(4,1,0,1,1,-1,0,0,3857),
                               '8BUI'::text,0,NULL),1,2,1,5) AS rast,
         ST_PointZ(0.5,0.5,1,3857) AS a
), cases AS (
  SELECT x, rast, a, ST_PointZ(x,0.5,1,3857) AS b
  FROM dem CROSS JOIN (VALUES (2-1/16777216.0),(2)) AS poses(x)
)
SELECT 'isvisible-inner-edge', x < 2, ST_IsVisible(rast,a,b), ST_IsVisible(rast,b,a)
FROM cases ORDER BY x;

-- The edge weights must cancel exactly even on a long, steep plane.
WITH dem AS (
  SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(29672,4,0,0,1,-1,0,0,3857),'64BF'::text,0,NULL),
                      1,1,1,ARRAY(SELECT ARRAY(SELECT 90824719853*x - 31194765823*y
                                               FROM generate_series(0,29671) x)
                                  FROM generate_series(0,3) y)::float8[]) AS rast,
         ST_Point(0.5,-0.5,3857) AS a, ST_Point(29671.5,-3.5,3857) AS b
), profiles AS (
  SELECT dz, ST_SetValue(rast,1,2611,2,ST_Value(rast,1,2611,2)+dz) AS rast, a, b
  FROM dem CROSS JOIN (VALUES (-1),(0),(1)) AS samples(dz)
)
SELECT 'isvisible-steep-plane', dz, ST_IsVisible(rast,a,b), ST_IsVisible(rast,b,a)
FROM profiles ORDER BY dz;

-- The double immediately below the right edge still belongs to the last cell.
WITH dem AS (
  SELECT ST_AddBand(ST_MakeEmptyRaster(3,1,0,1,5,-1,0,0,3857),'8BUI'::text,0,NULL) AS rast,
         ST_Point(2.5,0.5,3857) AS a
)
SELECT 'isvisible-adjacent-edge', x = 15, ST_IsVisible(rast,a,b), ST_IsVisible(rast,b,a)
FROM dem CROSS JOIN (VALUES (14.999999999999998::float8),(15::float8)) AS poses(x)
CROSS JOIN LATERAL (SELECT ST_Point(x,0.5,3857) AS b) AS point
ORDER BY x;

-- A dip may return to level ground tangentially at a patch corner.
WITH dem AS (
  SELECT ST_AddBand(ST_MakeEmptyRaster(441,486,0,0,1,-1,0,0,3857),'64BF'::text,10.1,NULL) AS rast,
         ST_Point(0.5,-0.5,3857) AS a, ST_Point(440.5,-485.5,3857) AS b
), profiles AS (
  SELECT 'isvisible-corner-contact', label, ST_SetValue(rast,1,264,291,z) AS rast, a, b
  FROM dem CROSS JOIN (VALUES ('below',0::float8),('touch',10.1),('above',11)) AS samples(label,z)
)
SELECT 'isvisible-corner-contact', label, ST_IsVisible(rast,a,b),ST_IsVisible(rast,b,a)
FROM profiles ORDER BY label;

-- Subtracting the cell origin in floating point can round an interior point onto the final edge.
WITH dem AS (
  SELECT ST_AddBand(ST_MakeEmptyRaster(1,1,-8191,1,8192,-1,0,0,3857),'8BUI'::text,0,NULL) AS rast,
         ST_Point(0,0.5,3857) AS a
)
SELECT 'isvisible-translated-edge', x < 1, ST_IsVisible(rast,a,b), ST_IsVisible(rast,b,a)
FROM dem CROSS JOIN (VALUES (0.9999999999999999::float8),(1::float8)) AS poses(x)
CROSS JOIN LATERAL (SELECT ST_Point(x,0.5,3857) AS b) AS point
ORDER BY x;

-- The midpoint elevation is (4095 + z) / 4. One step above z = 1 breaks tangency.
WITH dem AS (
  SELECT z, ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(2,2,0,2,1,-1,0,0,3857),'64BF'::text,0,NULL),
                         1,1,1,ARRAY[[0,4095],[z,0]]::float8[]) AS rast,
         ST_PointZ(0.5,1.5,1024,3857) AS a, ST_PointZ(1.5,0.5,1024,3857) AS b
  FROM (VALUES (1::float8),(1.0000000000000002::float8)) AS samples(z)
)
SELECT 'isvisible-peak-contact', z = 1, ST_IsVisible(rast,a,b), ST_IsVisible(rast,b,a)
FROM dem ORDER BY z;

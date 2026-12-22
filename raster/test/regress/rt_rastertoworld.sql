-- ST_RasterToWorld and ST_WorldToRaster tests

WITH r AS (
	SELECT ST_MakeEmptyRaster(4, 3, 100, 200, 2, -3, 0.5, 1, 3857) AS rast
)
SELECT 'basic_corners',
	ST_AsEWKT(ST_RasterToWorld(rast, 'POINT(1 1)'::geometry)),
	ST_AsEWKT(ST_RasterToWorld(rast, 'POINT(1.5 1.5)'::geometry)),
	ST_AsEWKT(ST_RasterToWorld(rast, 'POINT(2 1)'::geometry)),
	ST_AsEWKT(ST_RasterToWorld(rast, 'POINT(5 4)'::geometry)),
	ST_AsEWKT(ST_WorldToRaster(rast, ST_RasterToWorld(rast, 'POINT(1.5 1.5)'::geometry)))
FROM r;

-- Large origin (1e12, -1e12) precision round-trip
WITH r AS (
	SELECT ST_MakeEmptyRaster(4, 3, 1e12, -1e12, 2, -3, 0.5, 1, 3857) AS rast
),
w AS (
	SELECT rast, ST_RasterToWorld(rast, 'POINT(1.5 1.5)'::geometry) AS pt_w FROM r
),
rt AS (
	SELECT ST_WorldToRaster(rast, pt_w) AS pt_r FROM w
)
SELECT 'large_origin',
	abs(ST_X(pt_r) - 1.5) < 1e-12,
	abs(ST_Y(pt_r) - 1.5) < 1e-12,
	ST_SRID(pt_r)
FROM rt;

-- Large origin (1e12, -1e12) with sub-ULP component terms summed before adding origin
WITH r AS (
	SELECT ST_MakeEmptyRaster(4, 3, 1e12, -1e12, power(2::float8, -13), -power(2::float8, -13), power(2::float8, -13), power(2::float8, -13), 3857) AS rast
),
w AS (
	SELECT rast, ST_RasterToWorld(rast, 'POINT(1.5 1.5)'::geometry) AS pt_w FROM r
),
rt AS (
	SELECT ST_WorldToRaster(rast, pt_w) AS pt_r FROM w
)
SELECT 'large_origin_subulp',
	abs(ST_X(pt_r) - 1.5) < 1e-12,
	abs(ST_Y(pt_r) - 1.5) < 1e-12
FROM rt;

-- Tiny scale whose unnormalized determinant would underflow in subnormals
WITH r AS (
	SELECT ST_MakeEmptyRaster(4, 3, 0, 0, 1.5 * power(2::float8, -537), -1.5 * power(2::float8, -537), 0, 0, 0) AS rast
),
w AS (
	SELECT rast, ST_RasterToWorld(rast, 'POINT(2 2)'::geometry) AS pt_w FROM r
),
rt AS (
	SELECT ST_WorldToRaster(rast, pt_w) AS pt_r FROM w
)
SELECT 'tiny_scale_subnormal_det',
	abs(ST_X(pt_r) - 2.0) < 1e-12,
	abs(ST_Y(pt_r) - 2.0) < 1e-12
FROM rt;

-- Bandless raster, polygon with hole, negative & out-of-bounds raster coords, bbox refresh
WITH r AS (
	SELECT ST_MakeEmptyRaster(4, 3, 100, 200, 2, -3, 0.5, 1, 4326) AS rast
),
p AS (
	SELECT rast,
		'POLYGON((-1 0, 5 0, 5 4, -1 4, -1 0),(1.5 1.5, 2.5 1.5, 2.5 2.5, 1.5 2.5, 1.5 1.5))'::geometry AS g
	FROM r
),
w AS (
	SELECT rast, g, ST_RasterToWorld(rast, g) AS gw FROM p
),
rt AS (
	SELECT g, gw, ST_WorldToRaster(rast, gw) AS gr FROM w
)
SELECT 'poly_hole_bbox',
	ST_SRID(gw),
	ST_SRID(gr),
	ST_NumInteriorRings(gw),
	ST_NumInteriorRings(gr),
	ST_IsClosed(ST_ExteriorRing(gw)),
	ST_IsClosed(ST_InteriorRingN(gw, 1)),
	abs(ST_XMin(gr) - (-1)) < 1e-12,
	abs(ST_XMax(gr) - 5) < 1e-12,
	abs(ST_YMin(gr) - 0) < 1e-12,
	abs(ST_YMax(gr) - 4) < 1e-12,
	ST_Intersects(gr, 'POINT(0.5 0.5)'::geometry),
	NOT ST_Intersects(gr, 'POINT(2 2)'::geometry),
	ST_HausdorffDistance(g, gr) < 1e-12
FROM rt;

-- XYZM preservation including NaN Z
WITH r AS (
	SELECT ST_MakeEmptyRaster(4, 3, 10, 20, 2, -2, 0, 0, 0) AS rast
),
g AS (
	SELECT rast,
		ST_GeomFromEWKT('LINESTRING(1 1 10 100, 2 2 NaN 200)') AS geom
	FROM r
),
w AS (
	SELECT rast, ST_RasterToWorld(rast, geom) AS gw FROM g
)
SELECT 'xyzm_nan_z',
	ST_Zmflag(gw),
	ST_Zmflag(ST_WorldToRaster(rast, gw)),
	ST_AsEWKT(gw),
	ST_AsEWKT(ST_WorldToRaster(rast, gw))
FROM w;

-- 90-degree rotated grid (scaleX = 0, scaleY = 0, skewX != 0, skewY != 0)
WITH r AS (
	SELECT ST_MakeEmptyRaster(4, 3, 10, 20, 0, 0, 2, -3, 3857) AS rast
)
SELECT 'rot90',
	ST_AsEWKT(ST_RasterToWorld(rast, 'POINT(2 3)'::geometry)),
	ST_AsEWKT(ST_WorldToRaster(rast, ST_RasterToWorld(rast, 'POINT(2 3)'::geometry)))
FROM r;

-- Typed empties and nested collections with empty members
WITH r AS (
	SELECT ST_MakeEmptyRaster(4, 3, 100, 200, 2, -3, 0.5, 1, 3857) AS rast
),
cases(label, g) AS (
	VALUES
		('pt_empty', 'POINT EMPTY'::geometry),
		('ls_empty', 'LINESTRING EMPTY'::geometry),
		('poly_empty', 'POLYGON EMPTY'::geometry),
		('mpoly_empty', 'MULTIPOLYGON EMPTY'::geometry),
		('circ_empty', 'CIRCULARSTRING EMPTY'::geometry),
		('nurbs_empty', 'NURBSCURVE EMPTY'::geometry),
		('cpoly_empty', 'CURVEPOLYGON EMPTY'::geometry),
		('mcurve_empty', 'MULTICURVE EMPTY'::geometry),
		('msurf_empty', 'MULTISURFACE EMPTY'::geometry),
		('tri_empty', 'TRIANGLE EMPTY'::geometry),
		('tin_empty', 'TIN EMPTY'::geometry),
		('psurf_empty', 'POLYHEDRALSURFACE EMPTY'::geometry),
		('nested_col', 'GEOMETRYCOLLECTION(POINT EMPTY, MULTIPOINT((1 1),(2 2)), GEOMETRYCOLLECTION(LINESTRING(1 1, 3 2), POLYGON EMPTY))'::geometry)
)
SELECT label,
	ST_AsEWKT(ST_RasterToWorld(rast, g)),
	ST_AsEWKT(ST_WorldToRaster(rast, ST_RasterToWorld(rast, g)))
FROM r, cases
ORDER BY label;

-- Similarity-rotated CIRCULARSTRING allowed (30 degrees with reflection, scale = 2)
WITH r AS (
	SELECT ST_MakeEmptyRaster(
		10, 10, 100, 200,
		2.0 * cos(pi()/6), -2.0 * cos(pi()/6),
		2.0 * sin(pi()/6),  2.0 * sin(pi()/6),
		3857
	) AS rast
),
c AS (
	SELECT rast, 'CIRCULARSTRING(1 1, 2 2, 3 1)'::geometry AS g FROM r
),
w AS (
	SELECT rast, g, ST_RasterToWorld(rast, g) AS gw FROM c
),
rt AS (
	SELECT g, gw, ST_WorldToRaster(rast, gw) AS gr FROM w
)
SELECT 'circ_similarity',
	GeometryType(gw),
	ST_SRID(gw),
	ST_SRID(gr),
	ST_HausdorffDistance(g, gr) < 1e-12
FROM rt;

-- Sheared / anisotropic CIRCULARSTRING inside GEOMETRYCOLLECTION and CURVEPOLYGON errors cleanly
SELECT ST_RasterToWorld(
	ST_MakeEmptyRaster(4, 3, 100, 200, 2, -3, 0.5, 1, 3857),
	'GEOMETRYCOLLECTION(POINT(1 1), CIRCULARSTRING(1 1, 2 2, 3 1))'::geometry
);

SELECT ST_WorldToRaster(
	ST_MakeEmptyRaster(4, 3, 100, 200, 2, -3, 0.5, 1, 3857),
	'SRID=3857;CURVEPOLYGON(COMPOUNDCURVE(CIRCULARSTRING(100 200, 102 199, 104 200), (104 200, 100 200)))'::geometry
);

SELECT ST_RasterToWorld(
	ST_MakeEmptyRaster(4, 3, 100, 200, 2147483648, -2147483649, 0, 0, 3857),
	'CIRCULARSTRING(1 1, 2 2, 3 1)'::geometry
);

-- NURBSCURVE transformed affinely normally on sheared/anisotropic raster
WITH r AS (
	SELECT ST_MakeEmptyRaster(4, 3, 100, 200, 2, -3, 0.5, 1, 3857) AS rast
),
n AS (
	SELECT rast, 'NURBSCURVE(2, (1 1, 2 3, 4 1))'::geometry AS g FROM r
),
w AS (
	SELECT rast, g, ST_RasterToWorld(rast, g) AS gw FROM n
)
SELECT 'nurbs_sheared',
	ST_AsEWKT(gw),
	ST_AsEWKT(ST_WorldToRaster(rast, gw))
FROM w;

-- Unknown SRIDs match in ST_WorldToRaster
SELECT 'unknown_srid_match',
	ST_AsEWKT(ST_WorldToRaster(
		ST_MakeEmptyRaster(4, 3, 100, 200, 2, -3, 0, 0, 0),
		'POINT(101 198.5)'::geometry
	));

-- SRID errors
SELECT ST_WorldToRaster(
	ST_MakeEmptyRaster(4, 3, 100, 200, 2, -3, 0, 0, 3857),
	'SRID=4326;POINT(101 198.5)'::geometry
);

SELECT ST_WorldToRaster(
	ST_MakeEmptyRaster(4, 3, 100, 200, 2, -3, 0, 0, 3857),
	'POINT(101 198.5)'::geometry
);

SELECT ST_RasterToWorld(
	ST_MakeEmptyRaster(4, 3, 100, 200, 2, -3, 0, 0, 3857),
	'SRID=3857;POINT(1 1)'::geometry
);

-- Singular geotransform error
SELECT ST_RasterToWorld(
	ST_MakeEmptyRaster(4, 3, 100, 200, 0, 0, 0, 0, 0),
	'POINT(1 1)'::geometry
);

-- STRICT NULL handling
SELECT 'null_strict',
	ST_RasterToWorld(NULL::raster, 'POINT(1 1)'::geometry) IS NULL,
	ST_RasterToWorld(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), NULL::geometry) IS NULL,
	ST_WorldToRaster(NULL::raster, 'POINT(1 1)'::geometry) IS NULL,
	ST_WorldToRaster(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), NULL::geometry) IS NULL;

-- Axis-aligned rectangle with explicit scalex and default scaley
SELECT 'axis_square', width, height,
	round(upperleftx::numeric, 6), round(upperlefty::numeric, 6),
	round(scalex::numeric, 6), round(scaley::numeric, 6),
	round(skewx::numeric, 6), round(skewy::numeric, 6), srid, numbands
FROM ST_MetaData(ST_MakeEmptyRaster(ST_MakeEnvelope(10, 20, 15, 23, 4326), 1));

-- Anisotropic pixel size and sign normalization
SELECT 'axis_aniso', width, height,
	round(upperleftx::numeric, 6), round(upperlefty::numeric, 6),
	round(scalex::numeric, 6), round(scaley::numeric, 6),
	round(skewx::numeric, 6), round(skewy::numeric, 6), srid
FROM ST_MetaData(ST_MakeEmptyRaster(ST_MakeEnvelope(10, 20, 20, 26, 4326), -2, -3));

-- Explicit NULL scaley defaults to abs(scalex)
SELECT 'scaley_null', width, height,
	round(scalex::numeric, 6), round(scaley::numeric, 6)
FROM ST_MetaData(ST_MakeEmptyRaster(ST_MakeEnvelope(0, 0, 4, 4, 0), 2, NULL));

-- NULL geometry or NULL scalex returns NULL
SELECT 'null_args',
	ST_MakeEmptyRaster(NULL::geometry, 1.0) IS NULL,
	ST_MakeEmptyRaster(ST_MakeEnvelope(0, 0, 4, 4, 0), NULL::double precision) IS NULL,
	ST_MakeEmptyRaster(NULL::raster, ST_MakeEnvelope(0, 0, 4, 4, 0)) IS NULL,
	ST_MakeEmptyRaster(ST_MakeEmptyRaster(2, 2, 0, 0, 1), NULL::geometry) IS NULL;

-- Template raster overload preserves SRID and pixel spacing (including rotated templates)
WITH tpl AS (
	SELECT ST_MakeEmptyRaster(10, 10, 0, 0, 1.5, -2.0, 0.5, 0.5, 32637) AS rast
), g AS (
	SELECT ST_SetSRID(ST_Rotate(ST_MakeEnvelope(0, 0, 20, 10, 0), pi() / 6.0, 0, 0), 32637) AS geom
), r AS (
	SELECT tpl.rast, g.geom, ST_MakeEmptyRaster(tpl.rast, g.geom) AS grid
	FROM tpl, g
)
SELECT 'template_rotated',
	ST_Width(grid), ST_Height(grid), ST_NumBands(grid), ST_SRID(grid),
	round(ST_PixelWidth(grid)::numeric, 6) = round(ST_PixelWidth(rast)::numeric, 6),
	round(ST_PixelHeight(grid)::numeric, 6) = round(ST_PixelHeight(rast)::numeric, 6),
	ST_ScaleX(grid) > 0, ST_ScaleY(grid) < 0,
	round((ST_ScaleX(grid) * ST_ScaleY(grid) - ST_SkewX(grid) * ST_SkewY(grid))::numeric, 6) < 0,
	ST_Covers(ST_Buffer(geom, 1e-9), ST_ConvexHull(grid))
FROM r;

-- General non-rectangular polygon falls back to oriented envelope
WITH p AS (
	SELECT ST_Rotate(
		ST_GeomFromText('POLYGON((0 0, 20.5 0, 20.5 8.5, 12 8.5, 12 4, 0 4, 0 0))', 0),
		pi() / 5.0
	) AS geom
), r AS (
	SELECT p.geom, ST_MakeEmptyRaster(p.geom, 1.0) AS grid FROM p
)
SELECT 'general_poly',
	ST_Width(grid), ST_Height(grid),
	ST_ScaleX(grid) > 0, ST_ScaleY(grid) < 0,
	ST_Covers(ST_Buffer(ST_OrientedEnvelope(geom), 1e-9), ST_ConvexHull(grid))
FROM r;

-- Inscribed rectangle stays upright and resampling touches zero outside pixels
WITH src AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(40, 30, 735000, 4605300, 10, -10, 0, 0, 32637), 1, '8BUI', 200, 0),
		1, 1, 1,
		ARRAY(SELECT ARRAY(SELECT CASE WHEN (x - 20.5)^2 / 18.0^2 + (y - 15.5)^2 / 12.0^2 <= 1.0 THEN 200 ELSE 0 END
		                   FROM generate_series(1, 40) AS x)
		      FROM generate_series(1, 30) AS y)
	) AS rast
), rect AS (
	SELECT ST_MaximumInscribedRectangle(ST_Polygon(rast, 1)) AS geom FROM src
), warped AS (
	SELECT ST_ResampleToGrid(src.rast, ST_MakeEmptyRaster(src.rast, rect.geom), 'Bilinear') AS rast
	FROM src, rect
)
SELECT 'resample_inscribed',
	ST_SRID(rast),
	ST_Width(rast) > 0 AND ST_Height(rast) > 0,
	ST_Count(rast, 1, true) = ST_Width(rast) * ST_Height(rast)
FROM warped;

-- Empty, degenerate, and sub-pixel inputs return 0x0 rasters
SELECT 'empty', ST_Width(r), ST_Height(r), ST_IsEmpty(r), ST_SRID(r)
FROM (SELECT ST_MakeEmptyRaster(ST_GeomFromText('POLYGON EMPTY', 4326), 1.0) AS r) t;

SELECT 'line', ST_Width(r), ST_Height(r), ST_IsEmpty(r)
FROM (SELECT ST_MakeEmptyRaster(ST_GeomFromText('LINESTRING(0 0, 10 10)'), 1.0) AS r) t;

SELECT 'subpixel', ST_Width(r), ST_Height(r), ST_IsEmpty(r)
FROM (SELECT ST_MakeEmptyRaster(ST_MakeEnvelope(0, 0, 0.5, 5, 0), 1.0) AS r) t;

-- Materialized/short-varlena geometries must stay valid across detoast
WITH src AS MATERIALIZED (
	SELECT ST_MakeEmptyRaster(10, 10, 0, 0, 1, -1, 0, 0, 4326) AS rast
), geoms AS MATERIALIZED (
	SELECT 1 AS id, ST_MakeEnvelope(0, 0, 6, 4, 4326) AS geom
	UNION ALL
	SELECT 2 AS id, ST_Rotate(ST_MakeEnvelope(0, 0, 8, 4, 4326), pi() / 4.0) AS geom
)
SELECT 'materialized_short_varlena',
	id,
	ST_Width(ST_MakeEmptyRaster(geom, 1.0)),
	ST_Height(ST_MakeEmptyRaster(geom, 1.0)),
	ST_Width(ST_MakeEmptyRaster(src.rast, geom)),
	ST_Height(ST_MakeEmptyRaster(src.rast, geom))
FROM src, geoms
ORDER BY id;

-- Error cases
SELECT ST_MakeEmptyRaster(ST_MakeEnvelope(0, 0, 4, 4, 0), 0.0);
SELECT ST_MakeEmptyRaster(ST_MakeEnvelope(0, 0, 4, 4, 0), 'NaN'::float8);
SELECT ST_MakeEmptyRaster(ST_MakeEnvelope(0, 0, 4, 4, 0), 1.0, 'Infinity'::float8);
SELECT ST_MakeEmptyRaster(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 4326), ST_MakeEnvelope(0, 0, 4, 4, 3857));
SELECT ST_MakeEmptyRaster(ST_MakeEmptyRaster(2, 2, 0, 0, 0, 0, 0, 0, 0), ST_MakeEnvelope(0, 0, 4, 4, 0));
SELECT ST_MakeEmptyRaster(ST_MakeEnvelope(0, 0, 70000, 10, 0), 1.0);

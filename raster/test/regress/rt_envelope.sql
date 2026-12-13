-- NULL raster
SELECT ST_AsText(ST_Envelope(NULL::raster));

-- width and height of zero
SELECT ST_AsText(ST_Envelope(ST_MakeEmptyRaster(0, 0, 0, 0, 1, -1, 0, 0, 0)));

-- width of zero
SELECT ST_AsText(ST_Envelope(ST_MakeEmptyRaster(0, 9, 0, 0, 1, -1, 0, 0, 0)));

-- height of zero
SELECT ST_AsText(ST_Envelope(ST_MakeEmptyRaster(9, 0, 0, 0, 1, -1, 0, 0, 0)));

-- normal raster
SELECT ST_AsText(ST_Envelope(ST_MakeEmptyRaster(9, 9, 0, 0, 1, -1, 0, 0, 0)));

-- ST_RasterExtent preserves point and line footprints for degenerate rasters
SELECT ST_AsText(ST_RasterExtent(rast)), ST_GeometryType(ST_RasterExtent(rast))
FROM (SELECT ST_MakeEmptyRaster(0, 0, 3, 4, 1, -1, 0, 0, 4326) AS rast) AS v;
SELECT ST_AsText(ST_RasterExtent(rast)), ST_GeometryType(ST_RasterExtent(rast))
FROM (SELECT ST_MakeEmptyRaster(0, 2, 3, 4, 1, -1, 0, 0, 4326) AS rast) AS v;
SELECT ST_AsText(ST_RasterExtent(rast)), ST_GeometryType(ST_RasterExtent(rast))
FROM (SELECT ST_MakeEmptyRaster(2, 0, 3, 4, 1, -1, 0, 0, 4326) AS rast) AS v;

-- rotated common-grid extent includes missing tiles inside its rectangle
WITH rast AS (
    SELECT ST_MakeEmptyRaster(2, 2, 0, 0, 10, -10, 1, 2, 32637) AS rast
    UNION ALL
    SELECT ST_MakeEmptyRaster(1, 2, 40, 8, 10, -10, 1, 2, 32637)
)
SELECT ST_AsText(ST_RasterExtent(rast)), ST_SRID(ST_RasterExtent(rast)) FROM rast;

-- unrotated result has the same envelope as ST_Extent over raster geometries
WITH rast AS (
    SELECT ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 4326) AS rast
    UNION ALL
    SELECT ST_MakeEmptyRaster(1, 2, 4, 0, 1, -1, 0, 0, 4326)
)
SELECT ST_Envelope(ST_RasterExtent(rast))::box2d = ST_Extent(rast::geometry)
FROM rast;

-- mixed skew is rejected
SELECT ST_RasterExtent(rast) FROM (VALUES
    (ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0)),
    (ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0.5, 0, 0))
) AS v(rast);

-- mixed rotation is rejected
SELECT ST_RasterExtent(rast) FROM (VALUES
    (ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0)),
    (ST_SetRotation(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 0.5))
) AS v(rast);

-- skewed rasters with flipped scale direction are rejected
SELECT ST_RasterExtent(rast) FROM (VALUES
    (ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0.5, 0.5, 0)),
    (ST_MakeEmptyRaster(1, 1, 0, 0, 1, 1, 0.5, 0.5, 0))
) AS v(rast);

-- different pixel sizes are rejected
SELECT ST_RasterExtent(rast) FROM (VALUES
    (ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0)),
    (ST_MakeEmptyRaster(1, 1, 5, 0, 10, -10, 0, 0, 0))
) AS v(rast);

-- unaligned pixel origin is rejected
SELECT ST_RasterExtent(rast) FROM (VALUES
    (ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0)),
    (ST_MakeEmptyRaster(1, 1, 2.3, 0, 1, -1, 0, 0, 0))
) AS v(rast);

-- singular geotransforms are rejected even when the aggregate has one row
SELECT ST_RasterExtent(rast) FROM (VALUES
    (ST_MakeEmptyRaster(1, 1, 0, 0, 0, -1, 1, 0, 0))
) AS v(rast);

-- singular geotransforms are rejected on subsequent rows
SELECT ST_RasterExtent(rast) FROM (VALUES
    (ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0)),
    (ST_MakeEmptyRaster(1, 1, 0, 0, 0, -1, 1, 0, 0))
) AS v(rast);

-- mixed SRIDs are rejected
SELECT ST_RasterExtent(rast) FROM (VALUES
    (ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 4326)),
    (ST_MakeEmptyRaster(1, 1, 1, 0, 1, -1, 0, 0, 3857))
) AS v(rast);

-- north-up and south-up unskewed aligned rasters combine cleanly
SELECT ST_AsText(ST_RasterExtent(rast)) FROM (VALUES
    (ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0)),
    (ST_MakeEmptyRaster(1, 1, 0, 0, 1, 1, 0, 0, 0))
) AS v(rast);

-- rotated ST_Tile coverage reproduces ST_ConvexHull corners without round-off drift
WITH src AS (
    SELECT ST_AddBand(
        ST_MakeEmptyRaster(100, 100, 1000.1, 2000.3, 0.37, -0.37, 0.013, 0.029, 0),
        '8BUI'::text, 0
    ) AS rast
),
tiles AS (
    SELECT ST_Tile(rast, 17, 19) AS rast FROM src
)
SELECT ST_AsText(ST_RasterExtent(t.rast)) = ST_AsText(ST_ConvexHull(s.rast))
FROM tiles t, src s
GROUP BY s.rast;

-- 90-degree rotated grids with trig rounding noise (pi/2 vs -3*pi/2) combine cleanly
SELECT round(ST_Area(ST_RasterExtent(rast))::numeric, 4) FROM (VALUES
    (ST_SetRotation(ST_MakeEmptyRaster(1, 1, 0, 0, 10, -10, 0, 0, 0), pi() / 2)),
    (ST_SetRotation(ST_MakeEmptyRaster(1, 1, 10, 10, 10, -10, 0, 0, 0), -3 * pi() / 2))
) AS v(rast);

-- NULL raster rows do not affect the extent
SELECT ST_AsText(ST_RasterExtent(rast)) FROM (VALUES
    (NULL::raster),
    (ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0))
) AS v(rast);

-- no rows return NULL
SELECT ST_RasterExtent(rast) IS NULL
FROM (SELECT NULL::raster AS rast WHERE false) AS v;

-- Same origin does not make a different pixel size safe for integer bounds.
SELECT ST_RasterExtent(rast) FROM (VALUES
    (ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 4326)),
    (ST_MakeEmptyRaster(65535, 1, 0, 0, 1.00000005, -1, 0, 0, 4326))
) AS v(rast);

-- Absolute coordinate differences can be small even on misaligned grids.
SELECT ST_RasterExtent(rast) FROM (VALUES
    (ST_MakeEmptyRaster(1, 1, 0, 0, 0.00001, -0.00001, 0, 0, 4326)),
    (ST_MakeEmptyRaster(1, 1, 0.000000005, 0, 0.00001, -0.00001, 0, 0, 4326))
) AS v(rast);

-- A valid grid can still overflow or collapse when mapped to world coordinates.
SELECT ST_RasterExtent(ST_MakeEmptyRaster(2, 2, 0, 0, 1e308, -1, 0, 0, 0));
SELECT ST_RasterExtent(ST_MakeEmptyRaster(2, 2, 1e20, 0, 1, -1, 0, 0, 0));

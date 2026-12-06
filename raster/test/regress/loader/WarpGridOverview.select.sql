-- The overview must be built on the warped grid. Use both sides of the
-- file boundary and an anisotropic resolution to catch swapped scales.
-- Pre-3.9 GDAL --warp -tap can emit a 1-pixel all-NODATA edge tile, so
-- check that both input files contribute non-empty aligned overview tiles.
SELECT 'warped overview', count(DISTINCT filename), ST_SameAlignment(rast),
       bool_and(ST_SRID(rast) = 3857 AND ST_ScaleX(rast) = 30000 AND ST_ScaleY(rast) = -24000),
       bool_and(ST_BandNoDataValue(rast) = 255),
       count(DISTINCT filename) FILTER (WHERE ST_Count(rast) > 0) = 2
FROM o_2_loadedrast;

SELECT 'grid', count(DISTINCT filename) = 2, count(*) > 2,
       ST_SameAlignment(rast),
       bool_and(ST_SRID(rast) = 3857 AND ST_ScaleX(rast) = 15000 AND ST_ScaleY(rast) = -12000),
       bool_and(mod(ST_UpperLeftX(rast)::numeric, 15000) = 0
            AND mod(ST_UpperLeftY(rast)::numeric, 12000) = 0),
       bool_and(ST_BandNoDataValue(rast) = 255)
FROM loadedrast;

WITH mosaic AS (SELECT ST_Union(rast, 'LAST') AS rast FROM loadedrast)
SELECT 'coverage', ST_Count(rast) > 0,
       ST_Count(rast) < ST_Width(rast) * ST_Height(rast)
FROM mosaic;

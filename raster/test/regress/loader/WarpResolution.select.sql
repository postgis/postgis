-- A pixel size alone must not move the origin to a multiple of that size.
SELECT 'resolution', ST_ScaleX(rast) = 15000, ST_ScaleY(rast) = -12000,
       mod(ST_UpperLeftX(rast)::numeric, 15000) <> 0,
       mod(ST_UpperLeftY(rast)::numeric, 12000) <> 0
FROM loadedrast;

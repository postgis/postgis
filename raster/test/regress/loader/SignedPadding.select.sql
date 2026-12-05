SELECT ST_Value(rast, 1, 1, 1),
       ST_Value(rast, 1, 6, 4, false),
       ST_BandNoDataValue(rast, 1)
FROM loadedrast
ORDER BY rid DESC
LIMIT 1;

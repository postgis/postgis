SELECT ST_SRID(rast), ST_NumBands(rast),
       ST_Value(rast, 1, 9, 1), ST_Value(rast, 2, 9, 1)
FROM loadedrast;

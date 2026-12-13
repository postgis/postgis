SELECT rid, ST_NumBands(rast), ST_SRID(rast),
       ST_Value(rast, 1, 81, 1),
       CASE WHEN ST_NumBands(rast) > 1 THEN ST_Value(rast, 2, 81, 1) END,
       CASE WHEN ST_NumBands(rast) > 2 THEN ST_Value(rast, 3, 81, 1) END
FROM loadedrast ORDER BY rid;

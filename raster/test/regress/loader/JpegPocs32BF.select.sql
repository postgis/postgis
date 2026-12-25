SELECT filename,
       ST_Width(rast),
       ST_Height(rast),
       ST_NumBands(rast),
       ST_BandPixelType(rast, 1),
       ST_BandPixelType(rast, 2),
       ST_BandPixelType(rast, 3),
       (SELECT bool_and(v >= 0.0 AND v <= 1.0)
        FROM (SELECT ST_Value(rast, 1, x, y) AS v
              FROM generate_series(1, ST_Width(rast)) AS x,
                   generate_series(1, ST_Height(rast)) AS y) AS s)
FROM loadedrast
ORDER BY rid;

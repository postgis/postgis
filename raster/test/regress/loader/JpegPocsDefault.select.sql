SELECT filename,
       ST_Width(rast),
       ST_Height(rast),
       ST_NumBands(rast),
       ST_BandPixelType(rast, 1),
       ST_BandPixelType(rast, 2),
       ST_BandPixelType(rast, 3),
       (SELECT bool_or((ST_Value(rast, 1, x, y)::bigint % 257) <> 0)
        FROM generate_series(1, ST_Width(rast)) AS x,
             generate_series(1, ST_Height(rast)) AS y)
FROM loadedrast
ORDER BY rid;

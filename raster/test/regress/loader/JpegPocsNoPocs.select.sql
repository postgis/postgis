SELECT filename,
       ST_Width(rast),
       ST_Height(rast),
       ST_NumBands(rast),
       ST_BandPixelType(rast, 1),
       ST_BandPixelType(rast, 2),
       ST_BandPixelType(rast, 3)
FROM loadedrast
ORDER BY rid;

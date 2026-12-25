SELECT filename, ST_Width(rast), ST_Height(rast), ST_NumBands(rast) FROM loadedrast ORDER BY rid;

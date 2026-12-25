SELECT ST_NumBands(rast), ST_BandPixelType(rast, 1), ST_BandPixelType(rast, 2), ST_BandPixelType(rast, 3) FROM loadedrast;
SELECT (ST_SummaryStats(rast, 1)).min < 5000, (ST_SummaryStats(rast, 1)).max >= 65000 FROM loadedrast;
SELECT ST_Value(rast, 1, 3, 8) < 5000, ST_Value(rast, 1, 14, 8) >= 65000 FROM loadedrast;

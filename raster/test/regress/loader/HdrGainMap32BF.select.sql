SELECT ST_NumBands(rast), ST_BandPixelType(rast, 1), ST_BandPixelType(rast, 2), ST_BandPixelType(rast, 3) FROM loadedrast;
SELECT (ST_SummaryStats(rast, 1)).max > 3.5, (ST_SummaryStats(rast, 1)).min < 0.05 FROM loadedrast;
SELECT ST_Value(rast, 1, 3, 8) < 0.05, ST_Value(rast, 1, 14, 8) > 3.5 FROM loadedrast;

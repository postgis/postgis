-- Partial cells on both axes, a shifted 6x6 source whose dimensions are
-- divisible by three, and a source smaller than one overview cell.
SELECT ST_UpperLeftX(rast), ST_UpperLeftY(rast), ST_ScaleX(rast), ST_ScaleY(rast),
       ST_Width(rast), ST_Height(rast), ST_BandNoDataValue(rast, 1), ST_DumpValues(rast, 1)
FROM o_3_loadedrast
ORDER BY ST_UpperLeftX(rast);

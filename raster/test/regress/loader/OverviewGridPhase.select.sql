-- A decimal grid origin must not add a column to a coincident overview.
-- When an axis is reversed, snap towards the start of that source and
-- preserve the edge value 99 on that axis.
SELECT filename, ST_Width(rast), ST_Height(rast),
       round(ST_UpperLeftX(rast)::numeric, 2), ST_UpperLeftY(rast),
       round(ST_ScaleX(rast)::numeric, 2), ST_ScaleY(rast),
       ST_Value(rast, 1, 1, 1), ST_Value(rast, 1, ST_Width(rast), ST_Height(rast))
FROM o_3_loadedrast
ORDER BY filename;

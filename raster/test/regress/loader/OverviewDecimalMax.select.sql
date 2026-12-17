-- Each maximum must come from its own 3x3 source window on a decimal grid.
SELECT round(ST_UpperLeftX(rast)::numeric, 1), round(ST_ScaleX(rast)::numeric, 1), ST_DumpValues(rast, 1)
FROM o_3_loadedrast;

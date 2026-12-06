SELECT
	ST_BandNoDataValue(b.rast) IS NULL,
	ST_BandNoDataValue(o.rast) IS NULL,
	ST_Value(b.rast, 1, 1, 1),
	ST_Value(o.rast, 1, 1, 1),
	ST_Value(o.rast, 1, 2, 1),
	ST_Value(o.rast, 1, 1, 2),
	ST_Value(o.rast, 1, 4, 4)
FROM loadedrast b
CROSS JOIN o_2_loadedrast o;

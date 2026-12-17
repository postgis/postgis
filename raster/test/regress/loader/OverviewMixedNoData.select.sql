SELECT
	ST_Value(rast, 1, 1, 1),
	ST_Value(rast, 1, 2, 1),
	ST_Value(rast, 1, 1, 2),
	ST_Value(rast, 1, 2, 2),
	ST_Value(rast, 2, 1, 1),
	ST_Value(rast, 2, 2, 1),
	ST_Value(rast, 2, 1, 2),
	ST_Value(rast, 2, 2, 2),
	ST_BandNoDataValue(rast, 1),
	ST_BandNoDataValue(rast, 2)
FROM o_2_loadedrast
WHERE ST_UpperLeftX(rast) = 0 AND ST_UpperLeftY(rast) = 0;

SELECT
	ST_Value(rast, 1, 1, 1),
	ST_Value(rast, 2, 1, 1),
	ST_BandNoDataValue(rast, 1),
	ST_BandNoDataValue(rast, 2)
FROM o_2_loadedrast
WHERE ST_UpperLeftX(rast) = 4 AND ST_UpperLeftY(rast) = 0;

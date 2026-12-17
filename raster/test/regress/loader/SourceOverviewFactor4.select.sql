SELECT
	ST_Width(rast),
	ST_Height(rast),
	ST_Value(rast, 1, 1, 1)
FROM o_4_loadedrast;

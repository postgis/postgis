SELECT
	ST_BandPixelType(b.rast),
	ST_BandNoDataValue(b.rast) = -9999.9::float8,
	ST_BandNoDataValue(b.rast) = ST_BandNoDataValue(o.rast),
	ST_Count(b.rast),
	(ST_SummaryStats(b.rast, 1, true)).mean,
	ST_Value(o.rast, 1, 1, 1),
	(SELECT count(*) FROM pg_constraint WHERE conrelid = 'loadedrast'::regclass AND contype = 'c'),
	(SELECT count(*) FROM pg_constraint WHERE conrelid = 'o_2_loadedrast'::regclass AND contype = 'c')
FROM loadedrast b
CROSS JOIN o_2_loadedrast o;

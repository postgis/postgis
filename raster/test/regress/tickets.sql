/******************************************************************************
 #1485
******************************************************************************/

SELECT '#1485', count(*) FROM geometry_columns
WHERE f_table_name = 'raster_columns';

/******************************************************************************
 #2532
******************************************************************************/

SELECT '#2532.1', NULL::raster @ null::geometry;
SELECT '#2532.2', NULL::geometry @ null::raster;

/******************************************************************************
 #2911
******************************************************************************/
-- added OFFSET 0 to force PostgreSQL 12+ to materialize the cte
WITH data AS ( SELECT '#2911' l, ST_Metadata(ST_Rescale(
 ST_AddBand(
	ST_MakeEmptyRaster(10, 10, 0, 0, 1, -1, 0, 0, 0),
	1, '8BUI', 0, 0
 ),
 2.0,
 -2.0
 )) m OFFSET 0
) SELECT l, (m).* FROM data;

/******************************************************************************
 #2800
******************************************************************************/
WITH src AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(256, 256, -180, 90, 0.0072, -0.0072, 0, 0, 4326),
		1, '8BUI', 1, 0
	) AS rast
)
SELECT
	'#2800' AS l,
	box2d(ST_Envelope(rast)) AS orig,
	box2d(ST_Envelope(ST_Rescale(rast, 0.6, 0.6))) AS rescaled,
	box2d(ST_Envelope(ST_Resize(rast, 0.0119999999999988, 0.0119999999999988))) AS resized,
	(ST_Metadata(ST_Rescale(rast, 0.6, 0.6))).width AS rescale_w,
	(ST_Metadata(ST_Rescale(rast, 0.6, 0.6))).height AS rescale_h
FROM src;

/******************************************************************************
 #3006
******************************************************************************/

SET client_min_messages TO ERROR;

DROP TABLE IF EXISTS test_raster_scale_regular;
DROP TABLE IF EXISTS test_raster_scale_big;
DROP TABLE IF EXISTS test_raster_scale_small;

CREATE TABLE test_raster_scale_regular (
	rid integer,
	rast raster
);

CREATE TABLE test_raster_scale_big (
	rid integer,
	rast raster
);

CREATE TABLE test_raster_scale_small (
	rid integer,
	rast raster
);

CREATE OR REPLACE FUNCTION make_test_raster(
	table_suffix text,
	rid integer,
	scale_x double precision,
	scale_y double precision DEFAULT 1.0
)
RETURNS void
AS $$
DECLARE
	rast raster;
	width integer := 2;
	height integer := 2;
	ul_x double precision := 0;
	ul_y double precision := 0;
	skew_x double precision := 0;
	skew_y double precision := 0;
	initvalue double precision := 1;
	nodataval double precision := 0;
BEGIN
	rast := ST_MakeEmptyRaster(width, height, ul_x, ul_y, scale_x, scale_y, skew_x, skew_y, 0);
	rast := ST_AddBand(rast, 1, '8BUI', initvalue, nodataval);

	EXECUTE format('INSERT INTO test_raster_scale_%s VALUES (%L, %L)', table_suffix, rid, rast);
	RETURN;
END;
$$ LANGUAGE 'plpgsql';

SELECT make_test_raster('regular', 0, 1);
SELECT make_test_raster('regular', 1, 1.0000001);
SELECT make_test_raster('regular', 2, 0.9999999);
SELECT AddRasterConstraints('test_raster_scale_regular'::name, 'rast'::name, 'scale_x', 'scale_y');
SELECT r_table_name, r_raster_column, scale_x, scale_y FROM raster_columns
	WHERE  r_raster_column = 'rast' AND r_table_name = 'test_raster_scale_regular';

-- Issues enforce_scaley_rast constraint violation
SELECT make_test_raster('regular', 3, 1.001, 0.9999999);

SELECT make_test_raster('big', 0, -1234567890123456789.0);
SELECT AddRasterConstraints('test_raster_scale_big'::name, 'rast'::name, 'scale_x', 'scale_y');
SELECT r_table_name, r_raster_column, scale_x, scale_y FROM raster_columns
	WHERE  r_raster_column = 'rast' AND r_table_name = 'test_raster_scale_big';

-- Issues enforce_scalex_rast constraint violation
SELECT make_test_raster('big', 1, -12345678901234567890.0);

SELECT make_test_raster('small', 0, 0.00001);
SELECT make_test_raster('small', 1, 0.000011);
SELECT make_test_raster('small', 2, 0.00000999);
SELECT AddRasterConstraints('test_raster_scale_small'::name, 'rast'::name, 'scale_x', 'scale_y');
SELECT r_table_name, r_raster_column, scale_x, scale_y FROM raster_columns
	WHERE  r_raster_column = 'rast' AND r_table_name = 'test_raster_scale_small';

-- Issues enforce_scaley_rast constraint violation
SELECT make_test_raster('small', 3, 0.00001, 1.00001);

DROP FUNCTION make_test_raster(text, integer, double precision, double precision);
DROP TABLE IF EXISTS test_raster_scale_regular;
DROP TABLE IF EXISTS test_raster_scale_big;
DROP TABLE IF EXISTS test_raster_scale_small;

SET client_min_messages TO DEFAULT;

/******************************************************************************
 #3055 ST_Clip() on a raster without band crashes the server
******************************************************************************/
SELECT ST_SummaryStats(ST_Clip(ST_MakeEmptyRaster(42, 42, 0, 0, 1.0, 1.0, 0, 0, 4269), ST_MakeEnvelope(0, 0, 20, 20, 4269)));

-- #4102 negative nodata values don't apply on Raspberry Pi
SELECT '#4102.1', ST_BandNoDataValue(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '16BSI', 0, -10), 1) AS rast;
SELECT '#4102.2', ST_BandNoDataValue(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BSI', 0, -10), 1) AS rast;

select '#3457', ST_Area((ST_DumpAsPolygons(ST_Clip(ST_ASRaster(ST_GeomFromText('POLYGON((0 0,100 0,100 100,0 100,0 0))',4326),ST_Addband(ST_MakeEmptyRaster(1,1,0,0,1,-1,0,0,4326),'32BF'::text,0,-1),'32BF'::text,1,-1), ST_GeomFromText('POLYGON((0 0,100 100,100 0,0 0))',4326)))).geom);

SELECT '#4412', exists(select ST_PixelAsPolygons(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '64BF', 0, 'NaN'), 1)) AS rast;

/**
#4308,
*/
CREATE TABLE table_4308 (r raster);
INSERT INTO table_4308(r) values (NULL);
INSERT INTO table_4308(r) SELECT ST_AddBand(ST_MakeEmptyRaster(10, 10, 1, 1, 2, 2, 0, 0,4326), 1, '8BSI'::text, -129, NULL);;
SELECT AddRasterConstraints('table_4308', 'r');
DROP TABLE table_4308;

-- #4547
CREATE TABLE ticket_4547(r raster);
SELECT '#4547.1', AddRasterConstraints('ticket_4547', 'r');
INSERT INTO ticket_4547 VALUES (null);
INSERT INTO ticket_4547 SELECT ST_AddBand(ST_MakeEmptyRaster(10, 10, 1, 1, 2, 2, 0, 0,4326), 1, '8BSI'::text, -129, NULL);
SELECT '#4547.2', AddRasterConstraints('ticket_4547', 'r');
DROP TABLE ticket_4547;

-- #4769
SELECT '#4769', st_addband(NULL, NULL::_raster, 1, 1);

SELECT '#4770.a',
 ST_Union(NULL::raster) OVER (ORDER BY b)
FROM (VALUES ('A0006', 300), ('A0006', 302)) t(a,b);

SELECT '#4770.b',
 ST_Union(NULL::raster) OVER (PARTITION BY a ORDER BY b)
FROM (VALUES ('A0006', 300),
					 ('A0006', 302)) t(a, b);

SELECT '#4724.a', ST_SummaryStatsAgg(NULL::raster, NULL::int4, NULL::bool)
 OVER (ORDER BY q) FROM generate_series(1,2) AS e(q);

SELECT '#4724.b', ST_SummaryStatsAgg(NULL::raster, NULL::int4, NULL::bool)
 FROM generate_series(1,2) AS e(q);

SELECT '#5854',Round(ST_Rotation(ST_Reskew(ST_AddBand(ST_MakeEmptyRaster(100, 430, 0, 0, 0.001, -0.001, 0, 0, 4269), '8BUI'::text, 1, 0), 0.0015))::numeric,3);

-- #5914, ST_Resample should not loop indefinitely on skewed rasters
BEGIN;
SET LOCAL statement_timeout = '5s';
SELECT '#5914',
	md.upperleftx,
	md.upperlefty,
	md.width,
	md.height,
	round(md.scalex::numeric, 6),
	round(md.scaley::numeric, 6),
	md.skewx,
	md.skewy,
	md.srid,
	md.numbands
FROM (
	SELECT (ST_Metadata(ST_Resample(
		ST_RastFromHexWKB('01000003009A9999999999A93F9A9999999999A9BF000000E02B274A4100000000771956410000000000000000000000000000000000000000050005000400FDFEFDFEFEFDFEFEFDF9FAFEFEFCF9FBFDFEFEFDFCFAFEFEFE04004E627AADD16076B4F9FE6370A9F5FE59637AB0E54F58617087040046566487A1506CA2E3FA5A6CAFFBFE4D566DA4CB3E454C5665'),
		1, 1, 1, 1, 1, 1, 'NearestNeighbour', 1
	))).*
) AS md;
COMMIT;
-- #2310, #2311, #2312 focal statistics over wedge/annulus/circle masks
WITH test AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 0, 1, -1, 0, 0, 0), '8BUI'::text, 1, 0) AS rast
)
SELECT '#2312', ST_Value(ST_Circle(rast, 1, 1, 'SUM', '32BF'), 3, 3)
FROM test;

WITH test AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 0, 1, -1, 0, 0, 0), '8BUI'::text, 1, 0) AS rast
)
SELECT '#2311', ST_Value(ST_Annulus(rast, 1, 1, 2, 'SUM', '32BF'), 3, 3)
FROM test;

WITH test AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 0, 1, -1, 0, 0, 0), '8BUI'::text, 1, 0) AS rast
)
SELECT '#2310', ST_Value(ST_Wedge(rast, 1, 0, 1, 0, pi(), 'SUM', '32BF'), 3, 3)
FROM test;

WITH test AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 0, 1, -1, 0, 0, 0), '8BUI'::text, 1, 0) AS rast
)
SELECT '#2310.zero-radius-rotated', ST_Value(ST_Wedge(rast, 1, 0, 0, pi() / 2, 3 * pi() / 2, 'SUM', '32BF'), 3, 3)
FROM test;

WITH test AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 0, 1, -1, 0, 0, 0), '8BUI'::text, 1, 0) AS rast
)
SELECT '#2312.NULL-radius', ST_Circle(rast, 1, NULL, 'SUM', '32BF') IS NULL
FROM test;

WITH test AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 0, 1, -1, 0, 0, 0), '8BUI'::text, 1, 0) AS rast
)
SELECT '#2311.NULL-radius', ST_Annulus(rast, 1, NULL, 2, 'SUM', '32BF') IS NULL
FROM test;

WITH test AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 0, 1, -1, 0, 0, 0), '8BUI'::text, 1, 0) AS rast
)
SELECT '#2310.NULL-angle', ST_Wedge(rast, 1, 0, 1, NULL, pi(), 'SUM', '32BF') IS NULL
FROM test;

WITH test AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 0, 1, -1, 0, 0, 0), '8BUI'::text, 1, 0) AS rast
)
SELECT '#2312.NULL-operation', ST_Circle(rast, 1, 1, NULL, '32BF') IS NULL
FROM test;

WITH test AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 0, 1, -1, 0, 0, 0), '32BF'::text, 0, -9999),
		1, 1, 1,
		ARRAY[
			[1, 2, 3, 4, 5],
			[6, 7, 8, 9, 10],
			[11, 12, -9999, 14, 15],
			[16, 17, 18, 19, 20],
			[21, 22, 23, 24, 25]
		]::double precision[][]
	) AS rast
)
SELECT '#2312.ops-nodata-boundary',
	ST_Value(ST_Circle(rast, 1, 1, 'max', '32BF'), 3, 3),
	ST_Value(ST_Circle(rast, 1, 1, 'min', '32BF'), 3, 3),
	ST_Value(ST_Circle(rast, 1, 1, 'mean', '32BF'), 3, 3),
	ST_Value(ST_Circle(rast, 1, 1, 'range', '32BF'), 3, 3),
	ST_Value(ST_Circle(rast, 1, 1, 'sum', '32BF'), 3, 3),
	ST_Value(ST_Circle(rast, 1, 1, 'distinct', '32BF'), 3, 3),
	round(ST_Value(ST_Circle(rast, 1, 1, 'stddev', '32BF'), 3, 3)::numeric, 6),
	ST_Value(ST_Circle(rast, 1, 1, 'SUM', '32BF'), 1, 1)
FROM test;

WITH test AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), '32BF'::text, 0, -9999),
		1, 1, 1,
		ARRAY[
			[1, 2, 4],
			[8, 16, 32],
			[64, 128, 256]
		]::double precision[][]
	) AS rast
)
SELECT '#2310.wedge-wrapped',
	ST_Value(ST_Wedge(rast, 1, 0, 1, -pi() / 2, pi() / 2, 'SUM', '32BF'), 2, 2),
	ST_Value(ST_Wedge(rast, 1, 1, 1, 2 * pi(), 3 * pi(), 'SUM', '32BF'), 2, 2),
	ST_Value(ST_Wedge(rast, 1, 0, 1, -0.7, 0.0, 'SUM', '32BF'), 2, 2)
FROM test;

WITH test AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), '32BF'::text, 0, -9999),
		1, 1, 1, ARRAY[[1, 2, 4], [8, 16, 32], [64, 128, 256]]::double precision[][]
	) AS rast
)
SELECT '#2310.wedge-rotated-and-full',
	ST_Value(ST_Wedge(rast, 1, 0, 1, pi() / 2, 3 * pi() / 2, 'SUM'), 2, 2),
	ST_Value(ST_Wedge(rast, 1, 0, 1, '-1e308', '1e308', 'SUM'), 2, 2)
FROM test;

WITH test AS (
	SELECT ST_SetValue(
		ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 0, 1, -1, 0, 0, 0), '32BF'::text, 0, -9999),
		1, 4, 2, 1
	) AS rast
)
SELECT '#2310.wedge-periodic-boundary',
	ST_Value(ST_Wedge(rast, 1, 0, 2, pi() / 2, 9 * pi() / 4, 'SUM'), 3, 3),
	ST_Value(ST_Wedge(rast, 1, 0, 2, pi() / 2 + 8 * pi(), 9 * pi() / 4 + 8 * pi(), 'SUM'), 3, 3)
FROM test;

WITH test AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), '32BF'::text, 0, -9999),
		1, 1, 1, ARRAY[[0, 0, 1], [0, 0, 0], [0, 0, 2]]::double precision[][]
	) AS rast
)
SELECT '#2310.wedge-radian-boundaries',
	ST_Value(ST_Wedge(rast, 1, 1, 2, radians(135), radians(145), 'SUM'), 2, 2),
	ST_Value(ST_Wedge(rast, 1, 1, 2, radians(495), radians(505), 'SUM'), 2, 2),
	ST_Value(ST_Wedge(rast, 1, 1, 2, radians(495.000001), radians(505), 'SUM'), 2, 2),
	ST_Value(ST_Wedge(rast, 1, 1, 2, radians(-685), radians(-675), 'SUM'), 2, 2)
FROM test;

WITH test AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), '32BF'::text, 1, -9999) AS rast
)
SELECT '#2310.empty-window',
	ST_Value(ST_Wedge(rast, 1, 1, 1, 0.1, 0.2, 'SUM'), 2, 2),
	ST_Value(ST_Wedge(rast, 1, 1, 1, 0.1, 0.2, 'DISTINCT'), 2, 2),
	ST_Value(ST_Wedge(rast, 1, 1, 1, 0.1, 0.2, 'MIN'), 2, 2) IS NULL
FROM test;

WITH test AS (
	SELECT
		ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 0, 1, -1, 0, 0, 0), '8BUI'::text, 2, 0) AS rast,
		ST_MakeEmptyRaster(2, 2, 1, -1, 1, -1, 0, 0, 0) AS custom
)
SELECT '#2312.defaults-custom',
	ST_Value(ST_Circle(rast, 1, 1, 'SUM'), 3, 3),
	ST_Width(ST_Circle(rast, 1, 1, 'SUM', '32BF', 'CUSTOM', custom)),
	ST_Height(ST_Circle(rast, 1, 1, 'SUM', '32BF', 'CUSTOM', custom)),
	ST_Value(ST_Circle(rast, 1, 1, 'SUM', '32BF', 'CUSTOM', custom), 1, 1)
FROM test;

SELECT '#2312.empty', ST_IsEmpty(ST_Circle(ST_MakeEmptyRaster(0, 0, 0, 0, 1, -1, 0, 0, 0), 1, 1, 'SUM'));
SELECT '#2312.null-rast', ST_Circle(NULL::raster, 1, 1, 'SUM') IS NULL;

SELECT '#2312.neg-radius', ST_Circle(ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), '8BUI'::text, 1, 0), 1, -1, 'SUM');
SELECT '#2311.neg-inner-radius', ST_Annulus(ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), '8BUI'::text, 1, 0), 1, -1, 1, 'SUM');
SELECT '#2311.inv-radius', ST_Annulus(ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), '8BUI'::text, 1, 0), 1, 2, 1, 'SUM');
SELECT '#2312.huge-radius', ST_Circle(ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), '8BUI'::text, 1, 0), 1, 5793, 'SUM');
SELECT '#2312.intmax-radius', ST_Circle(ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), '8BUI'::text, 1, 0), 1, 2147483647, 'SUM');
SELECT '#2310.eq-angle', ST_Wedge(ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), '8BUI'::text, 1, 0), 1, 0, 1, 1.0, 1.0, 'SUM');
SELECT '#2310.nan-angle', ST_Wedge(ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), '8BUI'::text, 1, 0), 1, 0, 1, 0, 'NaN'::double precision, 'SUM');
SELECT '#2310.inf-angle', ST_Wedge(ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), '8BUI'::text, 1, 0), 1, 0, 1, '-Infinity'::double precision, 0, 'SUM');
SELECT '#2312.bad-op', ST_Circle(ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), '8BUI'::text, 1, 0), 1, 1, 'MEDIAN');

WITH src AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(4, 4, 0, 0, 1, -1, 0, 0, 0), '32BF'::text, 0, -9999),
		1, 1, 1, ARRAY[[1,-9999,3,4],[5,6,7,8],[-9999,10,11,12],[13,14,15,16]]::double precision[][]
	) AS rast,
	'{{NULL,1,NULL},{1,1,1},{NULL,1,NULL}}'::double precision[][] AS c1
)
SELECT '#2312.convolve-parity',
	ST_AsBinary(ST_Circle(rast, 1, 1, 'SUM', '64BF')) =
		ST_AsBinary(ST_MapAlgebra(rast, 1, 'st_sum4ma(double precision[][][], integer[][], text[])'::regprocedure, c1, false, '64BF')),
	ST_AsBinary(ST_Circle(rast, 1, 1, 'MEAN', '64BF')) =
		ST_AsBinary(ST_MapAlgebra(rast, 1, 'st_mean4ma(double precision[][][], integer[][], text[])'::regprocedure, c1, false, '64BF')),
	ST_Value(ST_Wedge(rast, 1, 1, 1, 0.1, 0.2, 'MEAN', '32BF'), 2, 2) IS NULL
FROM src;

SELECT ST_Annulus(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), '8BUI'::text, 1, NULL), 1, 1, 1, 'MEAN');

WITH src AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(3, 1, 0, 0, 1, -1, 0, 0, 0), '64BF'::text, 0, -9999),
		1, 1, 1, ARRAY[['Infinity'::float8, '-Infinity'::float8, 'NaN'::float8]]::double precision[][]
	) AS rast
)
SELECT '#2312.mean-nan-inf-parity',
	ST_DumpValues(ST_Circle(rast, 1, 1, 'MEAN', '64BF'), 1) =
		ST_DumpValues(ST_MapAlgebra(rast, 1, 'st_mean4ma(double precision[][][], integer[][], text[])'::regprocedure, '{{NULL,1,NULL},{1,1,1},{NULL,1,NULL}}'::double precision[][], false, '64BF'), 1),
	ST_Value(ST_Circle(rast, 1, 1, 'MEAN', '64BF'), 2, 1)::text
FROM src;

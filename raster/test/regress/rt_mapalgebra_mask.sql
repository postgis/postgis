SET client_min_messages TO warning;

DROP TABLE IF EXISTS raster_nmapalgebra_in;
CREATE TABLE raster_nmapalgebra_mask_in (
	rid integer,
	rast raster
);

INSERT INTO raster_nmapalgebra_mask_in
	SELECT 0, NULL::raster AS rast UNION ALL
	SELECT 1, ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0) AS rast UNION ALL
	SELECT 2, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0) AS rast UNION ALL
	SELECT 3, ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2, 2, 1, -1, 1, -1, 0, 0, 0), 1, '8BUI', 2, 0), 2, '32BF', 20, 0) AS rast UNION ALL
	SELECT 4, ST_AddBand(ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2, 2, 1, -1, 1, -1, 0, 0, 0), 1, '8BUI', 2, 0), 2, '32BF', 20, 0), 3, '16BUI', 200, 0) AS rast
;

CREATE OR REPLACE FUNCTION raster_nmapalgebra_test(
	value double precision[][][],
	pos int[][],
	VARIADIC userargs text[]
)
	RETURNS double precision
	AS $$
	BEGIN
		RAISE NOTICE 'value = %', value;
		RAISE NOTICE 'pos = %', pos;
		RAISE NOTICE 'userargs = %', userargs;

		IF userargs IS NULL OR array_length(userargs, 1) < 1 THEN
			RETURN 255;
		ELSE
			RETURN userargs[array_lower(userargs, 1)];
		END IF;
	END;
	$$ LANGUAGE 'plpgsql' IMMUTABLE;

CREATE OR REPLACE FUNCTION raster_nmapalgebra_dims(
	value double precision[][][],
	pos int[][],
	VARIADIC userargs text[]
)
	RETURNS double precision
	AS $$
	DECLARE
		cell double precision;
		cellcount int := 0;
	BEGIN
		FOREACH cell IN ARRAY value LOOP
			IF cell IS NOT NULL THEN
				cellcount := cellcount + 1;
			END IF;
		END LOOP;

		RETURN array_length(value, 2) * 30 + array_length(value, 3) * 5 + cellcount;
	END;
	$$ LANGUAGE 'plpgsql' IMMUTABLE;

SET client_min_messages TO notice;

select st_mapalgebra(rast,1,'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,ARRAY[[1,1],[1,1],[1,1]]::double precision[],false) from raster_nmapalgebra_mask_in;

select st_mapalgebra(rast,1,'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,ARRAY[[1,1,1],[1,1,1]]::double precision[],false) from raster_nmapalgebra_mask_in;

select st_mapalgebra(rast,1,'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,ARRAY[[1,1,1,1],[1,1,1,1],[1,1,1,1],[1,1,1,1]]::double precision[],false) from raster_nmapalgebra_mask_in;

SELECT *
FROM (SELECT rid, st_dumpvalues(st_mapalgebra(rast,1,'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,NULL::double precision[],false)) AS dv
from raster_nmapalgebra_mask_in) As f
ORDER BY rid, (dv).nband;

select st_mapalgebra(rast,1,'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,ARRAY[NULL]::double precision[],false) from raster_nmapalgebra_mask_in;

select st_mapalgebra(rast,1,'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,ARRAY[1]::double precision[],false) from raster_nmapalgebra_mask_in;

SELECT *
FROM (SELECT rid, st_dumpvalues(st_mapalgebra(rast,1,'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,ARRAY[[1]]::double precision[],false)) AS dv from raster_nmapalgebra_mask_in ) As f
ORDER BY rid, (dv).nband;

SELECT *
FROM (SELECT rid, st_dumpvalues(st_mapalgebra(rast,1,'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,ARRAY[[NULL]]::double precision[],false)) AS dv
from raster_nmapalgebra_mask_in) AS f
ORDER BY rid, (dv).nband;

SELECT *
FROM (SELECT rid, st_dumpvalues(st_mapalgebra(rast,1,'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,ARRAY[[1,1,1],[1,1,1],[1,1,1]]::double precision[],false)) AS dv
    from raster_nmapalgebra_mask_in) AS f
ORDER BY rid, (dv).nband;

SELECT *
FROM (SELECT rid, st_dumpvalues(st_mapalgebra(rast,1,'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,ARRAY[[1,0,0],[0,0,0],[0,0,0]]::double precision[],false)) AS dv
    from raster_nmapalgebra_mask_in) AS f
ORDER BY rid, (dv).nband;

select st_mapalgebra(rast,1,'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,ARRAY[[1,1],[1,1],[1,1]]::double precision[],true) from raster_nmapalgebra_mask_in;

select st_mapalgebra(rast,1,'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,ARRAY[[1,1,1],[1,1,1]]::double precision[],true) from raster_nmapalgebra_mask_in;

SELECT *
FROM (SELECT rid, st_dumpvalues(st_mapalgebra(rast,1,'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,NULL::double precision[],true)) As dv from raster_nmapalgebra_mask_in) AS f
ORDER BY rid, (dv).nband;

select st_mapalgebra(rast,1,'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,ARRAY[NULL]::double precision[],true) from raster_nmapalgebra_mask_in;

select st_mapalgebra(rast,1,'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,ARRAY[1]::double precision[],true) from raster_nmapalgebra_mask_in;

SELECT *
FROM (SELECT rid, st_dumpvalues(st_mapalgebra(rast,1,'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,ARRAY[[1]]::double precision[],true)) As dv from raster_nmapalgebra_mask_in) AS f
ORDER BY rid, (dv).nband;

SELECT *
FROM (SELECT  rid, st_dumpvalues(st_mapalgebra(rast,1,'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,ARRAY[[NULL]]::double precision[],true)) As dv from raster_nmapalgebra_mask_in) As f
ORDER BY rid, (dv).nband;

SELECT *
FROM (SELECT rid, st_dumpvalues(st_mapalgebra(rast,1,'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,ARRAY[[1,1,1],[1,1,1],[1,1,1]]::double precision[],true)) As dv
from raster_nmapalgebra_mask_in) As f
ORDER BY rid, (dv).nband;

SELECT *
FROM (SELECT rid, st_dumpvalues(st_mapalgebra(rast,1,'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,ARRAY[[1,0,0],[0,0,0],[0,0,0]]::double precision[],true)) AS dv
    from raster_nmapalgebra_mask_in) As f
ORDER BY rid, (dv).nband;

select st_mapalgebra(rast,1,'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,ARRAY[[.5,.5],[.5,.5],[.5,.5]]::double precision[],true) from raster_nmapalgebra_mask_in;

select st_mapalgebra(rast,1,'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,ARRAY[[.5,.5,.5],[.5,.5,.5]]::double precision[],true) from raster_nmapalgebra_mask_in;

select st_mapalgebra(rast,1,'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,ARRAY[.5]::double precision[],true) from raster_nmapalgebra_mask_in;

SELECT *
FROM (SELECT rid, st_dumpvalues(st_mapalgebra(rast,1,'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,ARRAY[[.5]]::double precision[],true)) As dv from raster_nmapalgebra_mask_in) As f
ORDER BY rid, (dv).nband;

SELECT *
FROM (SELECT rid, st_dumpvalues(st_mapalgebra(rast,1,'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,ARRAY[[.5,.5,.5],[.5,.5,.5],[.5,.5,.5]]::double precision[],true)) AS dv
from raster_nmapalgebra_mask_in) AS f
ORDER BY rid, (dv).nband;

SELECT *
FROM (SELECT rid, st_dumpvalues(st_mapalgebra(rast,1,'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,ARRAY[[.5,0,0],[0,0,0],[0,0,0]]::double precision[],true)) AS dv
    from raster_nmapalgebra_mask_in) AS f
ORDER BY rid, (dv).nband;

SELECT '#3318', ST_Value(ST_MapAlgebra(
	ST_AddBand(ST_MakeEmptyRaster(7, 7, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0),
	1,
	'raster_nmapalgebra_dims(double precision[], int[], text[])'::regprocedure,
	ARRAY[
		[1,1,1,1,1],
		[1,1,1,1,1],
		[1,1,1,1,1],
		[1,1,1,1,1],
		[1,1,1,1,1]
	]::double precision[],
	false
), 4, 4);

SELECT '#3318-1x3', ST_Value(ST_MapAlgebra(
	ST_AddBand(ST_MakeEmptyRaster(7, 7, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0),
	1,
	'raster_nmapalgebra_dims(double precision[], int[], text[])'::regprocedure,
	ARRAY[[1,1,1]]::double precision[],
	false
), 4, 4);

SELECT '#3318-3x1', ST_Value(ST_MapAlgebra(
	ST_AddBand(ST_MakeEmptyRaster(7, 7, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0),
	1,
	'raster_nmapalgebra_dims(double precision[], int[], text[])'::regprocedure,
	ARRAY[[1],[1],[1]]::double precision[],
	false
), 4, 4);

SET client_min_messages TO warning;

CREATE TEMP TABLE convolution_input AS
SELECT
	ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 0, NULL),
		1, 1, 1, ARRAY[[1, 2, 3], [4, 5, 6], [7, 8, 9]]::double precision[]
	) AS grid,
	ST_AddBand(
		ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 250, NULL),
		2, '8BUI', 10, NULL
	) AS two_bands,
	ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 1, NULL) AS ones,
	ARRAY[[0, 1, 0], [1, 1, 1], [0, 1, 0]]::double precision[] AS cross_kernel;

SELECT 'st_convolution_equiv',
	ST_AsBinary(ST_Convolution(grid, cross_kernel)) =
	ST_AsBinary(ST_MapAlgebra(
		grid, 1, 'st_sum4ma(double precision[], integer[], text[])'::regprocedure,
		cross_kernel, true, '32BF'
	))
FROM convolution_input;

SELECT 'st_convolution_center', ST_Value(ST_Convolution(grid, cross_kernel), 2, 2)
FROM convolution_input;

WITH conv AS (
	SELECT ST_Convolution(two_bands, ARRAY[[1, 1, 1], [1, 1, 1], [1, 1, 1]]) AS rast
	FROM convolution_input
)
SELECT 'st_convolution_default_pixeltype', ST_BandPixelType(rast), ST_Value(rast, 2, 2)
FROM conv;

SELECT 'st_convolution_explicit_pixeltype', ST_BandPixelType(ST_Convolution(grid, '{{1}}', '64BF'))
FROM convolution_input;

SELECT 'st_convolution_null_pixeltype', ST_BandPixelType(ST_Convolution(two_bands, '{{1}}', NULL))
FROM convolution_input;

SELECT 'st_convolution_5x5', ST_Value(ST_Convolution(ones, array_fill(1.0::float8, ARRAY[5, 5])), 3, 3)
FROM convolution_input;

SELECT 'st_convolution_1x3_3x1',
	ST_Value(ST_Convolution(grid, '{{1,2,3}}'), 2, 2),
	ST_Value(ST_Convolution(grid, '{{1},{2},{3}}'), 2, 2)
FROM convolution_input;

SELECT 'st_convolution_nband', ST_Value(ST_Convolution(two_bands, 2, '{{1,1,1}}', '64BF'), 2, 2)
FROM convolution_input;

-- These statements must raise the matrix validation errors.
SELECT ST_Convolution(grid, '{{1,1},{1,1}}') FROM convolution_input;
SELECT ST_Convolution(grid, '{}') FROM convolution_input;
SELECT ST_Convolution(grid, '{{NaN}}') FROM convolution_input;
SELECT ST_Convolution(grid, '{{Infinity}}') FROM convolution_input;

-- The mask width must fit before the iterator narrows its dimensions.
WITH src AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 4, NULL) AS rast
)
SELECT ST_Value(ST_Convolution(
	rast, ARRAY[ARRAY[9::float8] || array_fill(1::float8, ARRAY[131072])]
), 1, 1)
FROM src;

SELECT 'st_convolution_max_width',
	ST_Value(ST_Convolution(
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 4, NULL),
		ARRAY[array_fill(1::float8, ARRAY[32767]) || 9::float8 || array_fill(1::float8, ARRAY[32767])]
	), 1, 1);

SELECT 'st_convolution_null_elem',
	ST_Value(ST_Convolution(ones, '{{NULL,2,NULL},{2,2,2},{NULL,2,NULL}}'), 3, 3)
FROM convolution_input;

SELECT 'st_convolution_null_inputs',
	ST_Convolution(NULL::raster, '{{1}}') IS NULL,
	ST_Convolution(grid, NULL) IS NULL
FROM convolution_input;

SELECT 'st_convolution_null_nband',
	ST_Value(ST_Convolution(two_bands, NULL, '{{1,1,1}}', '64BF'), 2, 2)
FROM convolution_input;

SELECT 'st_convolution_missing_band',
	ST_IsEmpty(ST_Convolution(grid, 9, '{{1}}', '32BF')),
	ST_IsEmpty(ST_Convolution(ST_MakeEmptyRaster(0, 0, 0, 0, 1), 1, '{{1}}', '32BF'))
FROM convolution_input;

SELECT 'st_convolution_all_nodata',
	ST_Value(ST_Convolution(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '8BUI', 255, 255), '{{1,1,1},{1,1,1},{1,1,1}}'), 1, 1);

WITH neg AS (
	SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(3, 1, 0, 0, 1), 1, '64BF', 0, NULL),
		1, 1, 1, ARRAY[[-5.0, 0.0, 0.0]]::double precision[][]) AS rast,
	       ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1), 1, '64BF', -3.0, NULL) AS neg3
)
SELECT 'st_convolution_positive_zero',
	encode(float8send(ST_Value(ST_Convolution(neg3, '{{0,0,0}}', '64BF'), 1, 1)), 'hex') = '0000000000000000',
	encode(float8send(ST_Value(ST_Convolution(rast, '{{-1}}', '64BF'), 2, 1)), 'hex') = '0000000000000000',
	ST_Value(ST_Convolution(rast, '{{-1}}', '64BF'), 1, 1)
FROM neg;

-- A bare string or NULL at position six is a pixel type. In particular,
-- customextent and the first variadic argument can both be untyped.
WITH src AS (
	SELECT two_bands AS rast, 'raster_nmapalgebra_test(float8[],int[],text[])'::regprocedure AS cb, '{{1}}'::float8[] AS m
	FROM convolution_input
)
SELECT 'legacy-mask-extent',
	ST_BandPixelType(ST_MapAlgebra(rast, 1, cb, m, true, '32BF', 'FIRST', NULL)),
	ST_Value(ST_MapAlgebra(rast, 1, cb, '{{1}}', true, NULL, 'FIRST', NULL, '5'), 2, 2),
	ST_Value(ST_MapAlgebra(rast, 1, cb, m, NULL, NULL, NULL, NULL), 2, 2),
	ST_Value(ST_MapAlgebra(rast, 1, cb, m, true, '64BF'::text, 'CUSTOM', rast, VARIADIC ARRAY['9']), 2, 2),
	ST_BandPixelType(ST_MapAlgebra(rast, 1, cb, m, true, ARRAY[1,1], 'CUSTOM', rast, '64BF'))
FROM src;

DROP TABLE convolution_input;

DROP FUNCTION IF EXISTS raster_nmapalgebra_test(double precision[], int[], text[]);
DROP FUNCTION IF EXISTS raster_nmapalgebra_dims(double precision[], int[], text[]);
DROP TABLE IF EXISTS raster_nmapalgebra_mask_in;

CREATE FUNCTION pg_temp.anchored_sample(value float8[], pos int[], VARIADIC args text[])
RETURNS float8 LANGUAGE plpgsql IMMUTABLE AS $$
BEGIN
	IF array_dims(pos) != '[0:2][1:2]' OR
	   array_length(value, 2) != args[1]::int OR array_length(value, 3) != args[2]::int OR
	   pos[2][1] != args[3]::int OR pos[2][2] != args[4]::int THEN
		RAISE EXCEPTION 'Unexpected values shape or origin: % %', array_dims(value), pos;
	END IF;
	RETURN coalesce(value[1][args[5]::int][args[6]::int], -99);
END;
$$;

CREATE TEMP TABLE anchored_source AS
SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(3, 2, 0, 0, 2, -3, 0.5, -0.25, 4326),
	1, '32BSI', 0, -999), 1, 1, 1, ARRAY[[1,2,3],[4,-999,6]]::float8[]) AS rast;

SELECT 'right', ST_DumpValues(ST_MapAlgebra(rast, 1, 'pg_temp.anchored_sample(float8[],int[],text[])',
	ARRAY[[1,1]]::float8[], false, ARRAY[1,1], 'FIRST', NULL, NULL,
	'1','2','1','1','1','2'), 1)
FROM anchored_source;

SELECT 'up', ST_DumpValues(ST_MapAlgebra(rast, 1, 'pg_temp.anchored_sample(float8[],int[],text[])',
	ARRAY[[2],[1]]::float8[], true, ARRAY[1,2], 'FIRST', NULL, NULL,
	'2','1','1','2','1','1'), 1)
FROM anchored_source;

SELECT 'weighted-zero', ST_DumpValues(ST_MapAlgebra(rast, 1, 'pg_temp.anchored_sample(float8[],int[],text[])',
	ARRAY[[0,1],[1,NULL]]::float8[], true, ARRAY[1,1], 'FIRST', NULL, NULL,
	'2','2','1','1','1','1'), 1)
FROM anchored_source;

SELECT 'excluded', ST_DumpValues(ST_MapAlgebra(rast, 1, 'pg_temp.anchored_sample(float8[],int[],text[])',
	ARRAY[[1,0],[1,NULL]]::float8[], false, ARRAY[1,1], 'FIRST', NULL, NULL,
	'2','2','1','1','2','2'), 1)
FROM anchored_source;

SELECT 'odd-corner', ST_DumpValues(ST_MapAlgebra(rast, 1, 'pg_temp.anchored_sample(float8[],int[],text[])',
	ARRAY[[1,1,1]]::float8[], false, ARRAY[3,1], 'FIRST', NULL, NULL,
	'1','3','3','1','1','1'), 1)
FROM anchored_source;

SELECT 'array-bounds', ST_DumpValues(ST_MapAlgebra(rast, 1, 'pg_temp.anchored_sample(float8[],int[],text[])',
	'[8:8][4:5]={{1,1}}'::float8[], false, '[0:1]={1,1}'::int[], 'FIRST', NULL, NULL,
	'1','2','1','1','1','2'), 1)
FROM anchored_source;

CREATE FUNCTION pg_temp.anchored_extent(value float8[], pos int[])
RETURNS float8 LANGUAGE sql IMMUTABLE AS $$
	SELECT CASE WHEN pos::text = '[0:2][1:2]={{1,1},{0,1},{1,1}}' THEN value[1][1][2] END
$$;

SELECT 'custom', ST_DumpValues(ST_MapAlgebra(rast, 1, 'pg_temp.anchored_extent(float8[],int[])',
	ARRAY[[1,1]]::float8[], false, ARRAY[1,1], 'CUSTOM',
	ST_MakeEmptyRaster(1,1,-2,0.25,2,-3,0.5,-0.25,4326)), 1)
FROM anchored_source;

SELECT 'all-nodata', ST_DumpValues(ST_MapAlgebra(ST_SetBandIsNoData(rast,1), 1,
	'pg_temp.anchored_extent(float8[],int[])', ARRAY[[1,1]]::float8[], false, ARRAY[1,1],
	'CUSTOM', ST_MakeEmptyRaster(1,1,-2,0.25,2,-3,0.5,-0.25,4326)), 1)
FROM anchored_source;

SELECT ST_MapAlgebra(rast, 1, 'pg_temp.anchored_extent(float8[],int[])',
	ARRAY[[1,1]]::float8[], false, ARRAY[0,1]) FROM anchored_source;
SELECT ST_MapAlgebra(rast, 1, 'pg_temp.anchored_extent(float8[],int[])',
	ARRAY[[1,1]]::float8[], false, ARRAY[1,2]) FROM anchored_source;
SELECT ST_MapAlgebra(rast, 1, 'pg_temp.anchored_extent(float8[],int[])',
	ARRAY[[1,1]]::float8[], false, ARRAY[1,NULL]::int[]) FROM anchored_source;
SELECT ST_MapAlgebra(rast, 1, 'pg_temp.anchored_extent(float8[],int[])',
	ARRAY[[1,1]]::float8[], false, ARRAY[[1,1]]) FROM anchored_source;
SELECT ST_MapAlgebra(rast, 1, 'pg_temp.anchored_extent(float8[],int[])',
	ARRAY[[1,1]]::float8[], false, NULL::int[]) FROM anchored_source;
SELECT ST_MapAlgebra(rast, 1, 'pg_temp.anchored_extent(float8[],int[])',
	NULL::float8[], false, ARRAY[1,1]) FROM anchored_source;
SELECT ST_MapAlgebra(rast, 1, 'pg_temp.anchored_extent(float8[],int[])',
	array_fill(1::float8,ARRAY[1,65536]), false, ARRAY[1,1]) FROM anchored_source;

-- #2629. Count live cells as well as summing them to distinguish a weighted
-- zero from a masked-out cell. Moving right must clear the previous sample.
CREATE FUNCTION pg_temp.mask_samples(v float8[], p int[])
RETURNS float8 LANGUAGE sql IMMUTABLE AS $$
	SELECT count(x) * 100 + coalesce(sum(x), 0) FROM unnest(v) AS x
$$;

SELECT 'sparse-centered', ST_DumpValues(ST_MapAlgebra(rast, 1,
	'pg_temp.mask_samples(float8[],int[])', ARRAY[[0,0,0],[0,0,1],[0,0,0]]::float8[], false), 1)
FROM anchored_source;

SELECT 'sparse-origin', ST_DumpValues(ST_MapAlgebra(rast, 1,
	'pg_temp.mask_samples(float8[],int[])', ARRAY[[0,2,NULL,NULL]]::float8[], true, ARRAY[1,1]), 1)
FROM anchored_source;

SELECT 'sparse-empty', ST_DumpValues(ST_MapAlgebra(rast, 1,
	'pg_temp.mask_samples(float8[],int[])', ARRAY[[NULL,0,NULL]]::float8[], false), 1)
FROM anchored_source;

-- Replacing the last NULL can leave an all-present null bitmap.
CREATE FUNCTION pg_temp.complete_origin() RETURNS int[] LANGUAGE plpgsql AS $$
DECLARE origin int[] := ARRAY[NULL,1];
BEGIN
	origin[1] := 1;
	RETURN origin;
END
$$;

SELECT 'filled-origin', ST_DumpValues(ST_MapAlgebra(rast, 1,
	'pg_temp.mask_samples(float8[],int[])', ARRAY[[1]]::float8[], true, pg_temp.complete_origin()), 1)
FROM anchored_source;

-- Weighted zeros are known values on an unsigned band without NoData. Keep
-- them as zero in the full callback rectangle without reading every pixel.
CREATE TEMP TABLE weighted_zero_source AS
SELECT ST_AddBand(ST_MakeEmptyRaster(5,5,0,0,1,-1,0,0,0), '8BUI'::text, 1::float8, NULL::float8) AS rast;

WITH result AS (
	SELECT ST_MapAlgebra(rast, 1, 'pg_temp.mask_samples(float8[],int[])',
		ARRAY[[0,0,0],[0,1,0],[0,0,0]]::float8[], true, '64BF') AS rast
	FROM weighted_zero_source
)
SELECT 'weighted-zero-prefill',
	ST_Value(rast, 1, 1), ST_Value(rast, 3, 3), ST_Value(rast, 5, 5)
FROM result;

-- Ticket's sparse weighted corner kernel: interior and boundary windows keep
-- the same rectangular NULL-versus-zero semantics.
WITH result AS (
	SELECT ST_MapAlgebra(rast, 1, 'pg_temp.mask_samples(float8[],int[])',
		ARRAY[[3.14,0,0,0,3.14],[0,0,0,0,0],[3.14,0,0,0,3.14]]::float8[], true, '64BF') AS rast
	FROM weighted_zero_source
)
SELECT 'weighted-corners-prefill',
	ST_Value(rast, 1, 1), ST_Value(rast, 3, 3), ST_Value(rast, 5, 5)
FROM result;

-- The callback counts nine live cells. Only an exact zero can skip a
-- multiplication, even when the coefficient is smaller than FLT_EPSILON.
SELECT 'weighted-small', ST_Value(ST_MapAlgebra(rast, 1,
	'pg_temp.mask_samples(float8[],int[])', ARRAY[[0,0,0],[0,1e-8,0],[0,0,0]]::float8[], true, '64BF'),
	3, 3) = 900::float8 + 1e-8::float8
FROM weighted_zero_source;

-- An unweighted mask still uses the binary mask tolerance. Only the
-- neighboring 1e-6 entry passes the source value through unchanged.
SELECT 'binary-small', ST_Value(ST_MapAlgebra(rast, 1,
	'pg_temp.mask_samples(float8[],int[])', ARRAY[[0,0,0],[0,1e-8,1e-6],[0,0,0]]::float8[], false, '64BF'),
	3, 3)
FROM weighted_zero_source;

-- Dense weighted masks stay on the existing rectangular scan.
SELECT 'weighted-dense-fallback', ST_Value(ST_MapAlgebra(rast, 1,
	'pg_temp.mask_samples(float8[],int[])', ARRAY[[1,1,1],[1,1,1],[1,1,1]]::float8[], true, '64BF'), 3, 3)
FROM weighted_zero_source;

-- Prefilled zero weights must preserve the sign of ordinary multiplication.
CREATE FUNCTION pg_temp.zero_sign(v float8[], p int[])
RETURNS float8 LANGUAGE sql IMMUTABLE AS $$
	SELECT get_byte(float8send(v[1][1][2]), 0)
$$;

SELECT 'weighted-zero-sign', sign_test, ST_Value(ST_MapAlgebra(rast, 1,
	'pg_temp.zero_sign(float8[],int[])', mask, true, '64BF'), 3, 3)
FROM weighted_zero_source
CROSS JOIN (VALUES
	(1, 'sparse-negative', '{{0,-0,0}}'::float8[]),
	(2, 'dense-negative', '{{1,-0,1}}'::float8[]),
	(3, 'sparse-positive', '{{0,0,0}}'::float8[])
) AS masks(seq, sign_test, mask)
ORDER BY seq;

-- Untyped NULLs for weighted and pixeltype still select the legacy overload.
SELECT 'legacy-null-mask-options', ST_Value(ST_MapAlgebra(rast, 1,
	'pg_temp.mask_samples(float8[],int[])', '{{1}}'::float8[], NULL, NULL), 3, 3)
FROM weighted_zero_source;

-- Trac #2598. With sigma = 1.0, auto radius ceil(3 * sigma) is bounded by the raster span
-- and each pixel is normalized by the sum of its available weights.
WITH input AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 0, NULL),
		1, 1, 1, ARRAY[[0,0,0],[0,100,0],[0,0,0]]::double precision[][]
	) AS rast
), blurred AS (
	SELECT ST_Blur(rast, 1.0) AS rast FROM input
)
SELECT 'st_blur_impulse',
	round(ST_Value(rast, 2, 2)::numeric, 6),
	round(ST_Value(rast, 1, 1)::numeric, 6)
FROM blurred;

-- Default argument: sigma=1.0, and unbounded sigma clamps to raster span.
WITH input AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 0, NULL),
		1, 1, 1, ARRAY[[0,0,0],[0,100,0],[0,0,0]]::double precision[][]
	) AS rast
)
SELECT 'st_blur_defaults',
	ST_AsBinary(ST_Blur(rast)) = ST_AsBinary(ST_Blur(rast, 1.0)),
	round(ST_Value(ST_Blur(rast), 2, 2)::numeric, 6),
	ST_Value(ST_Blur(ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1), 1, '8BUI', 0, NULL),
		1, 1, 1, ARRAY[[0, 20]]::double precision[][]), 1e200), 1, 1)
FROM input;

-- The full raster keeps its grid and band order. Both bands are filtered.
WITH input AS (
	SELECT ST_AddBand(
		ST_SetValues(
			ST_AddBand(ST_MakeEmptyRaster(2, 1, 7, 9, 2, -3, 0.25, 0.5, 3857), 1, '8BUI', 0, NULL),
			1, 1, 1, ARRAY[[0,20]]::double precision[][]
		),
		2, '32BF', 50, NULL
	) AS rast
), blurred AS (
	SELECT rast AS original, ST_Blur(rast, 1e200) AS rast FROM input
)
SELECT 'st_blur_bands_and_grid',
	ST_MetaData(rast) = ST_MetaData(original),
	ST_BandPixelType(rast, 1), ST_BandPixelType(rast, 2),
	ST_Value(rast, 1, 1, 1), ST_Value(rast, 2, 1, 1)
FROM blurred;

-- A valid blurred value can equal the input NODATA marker.
WITH input AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 0, 10),
		1, 1, 1, ARRAY[[0,20]]::double precision[][]
	) AS rast
), blurred AS (
	SELECT ST_Blur(rast, 1e200) AS rast FROM input
)
SELECT 'st_blur_input_nodata_collision', ST_Value(rast, 1, 1), ST_Value(rast, 2, 1)
FROM blurred;

-- Fill a hole from available neighbors when the kernel weight is positive;
-- when exp(-d^2 / (2*sigma^2)) underflows to 0.0, an isolated hole stays NULL
-- while valid cells remain unchanged.
WITH input AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(4, 1, 0, 0, 1, -1, 0, 0, 0), 1, '16BUI', 10, 10),
		1, 1, 1, ARRAY[[2,10,6,10]]::double precision[][]
	) AS rast
)
SELECT 'st_blur_hole',
	ST_Value(ST_Blur(rast, 1.0), 2, 1),
	ST_Value(ST_Blur(rast, 0.1), 2, 1),
	ST_Value(ST_Blur(rast, 1e-200), 2, 1) IS NULL,
	ST_Value(ST_Blur(rast, 1e-200), 3, 1)
FROM input;

SELECT 'st_blur_all_nodata',
	ST_Value(ST_Blur(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0),
		1, '32BF', 10, 10), 1.0), 1, 1) IS NULL;

-- A Gaussian average can be finite even if the unnormalized sum overflows.
SELECT 'st_blur_large_finite',
	ST_Value(ST_Blur(ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0),
		1, '64BF', 1.7e308, NULL), 1e200), 1, 1) = 1.7e308::double precision;

-- Equal distances cancel in an antisymmetric signed neighborhood.
WITH stripes AS (
	SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(25, 17, 0, 0, 1),
		1, '16BSI', 0, NULL), 1, 1, 1, ARRAY(
			SELECT ARRAY(SELECT (ARRAY[0,1,0,-1])[x % 4 + 1]::double precision
				FROM generate_series(0, 24) x) FROM generate_series(1, 17) y)) AS rast
)
SELECT 'st_blur_zero_rings', bool_and((ST_Value(ST_Blur(rast, sigma), 13, 9) = 0) IS TRUE)
FROM stripes CROSS JOIN (VALUES (11), (12)) s(sigma);

-- All 12 raster pixel types produce 64BF output with matching Gaussian averages.
WITH types(pt) AS (
	VALUES ('1BB'), ('2BUI'), ('4BUI'), ('8BSI'), ('8BUI'),
	       ('16BSI'), ('16BUI'), ('32BSI'), ('32BUI'), ('16BF'), ('32BF'), ('64BF')
), blurred AS (
	SELECT pt,
		ST_Blur(ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(3, 1, 0, 0, 1), 1, pt, 0, NULL),
			1, 1, 1, ARRAY[[0, 1, 0]]::double precision[][]), 1.0) AS rast
	FROM types
), expected AS (
	SELECT exp(-0.5::double precision) / (1.0 + exp(-0.5::double precision) + exp(-2.0::double precision)) AS edge,
	       1.0 / (1.0 + 2.0 * exp(-0.5::double precision)) AS center
)
SELECT 'st_blur_pixel_types',
	bool_and(ST_BandPixelType(rast, 1) = '64BF'
		AND abs(ST_Value(rast, 1, 1) - edge) < 1e-12
		AND abs(ST_Value(rast, 2, 1) - center) < 1e-12
		AND abs(ST_Value(rast, 3, 1) - edge) < 1e-12)
FROM blurred, expected;

-- The manual's RGB conversion must include the maximum input value.
WITH source AS (
	SELECT ST_AddBand(ST_AddBand(ST_AddBand(
		ST_MakeEmptyRaster(17, 17, 0, 0, 1, -1, 0, 0, 0),
		1, pixel_type, 255, NULL), 2, pixel_type, 255, NULL), 3, pixel_type, 255, NULL) AS rast
	FROM (VALUES ('8BUI'), ('64BF')) v(pixel_type)
), converted AS (
	SELECT ST_Reclass(ST_Blur(rast, 4),
		ROW(1, '[0-255]:[0-255]', '8BUI', NULL)::reclassarg,
		ROW(2, '[0-255]:[0-255]', '8BUI', NULL)::reclassarg,
		ROW(3, '[0-255]:[0-255]', '8BUI', NULL)::reclassarg) AS rast
	FROM source
)
SELECT 'st_blur_white_rgb',
	bool_and((ST_ValueCount(rast, band, 255::double precision) = 289) IS TRUE)
FROM converted CROSS JOIN generate_series(1, 3) band;

WITH input AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0), 1, '64BF', 0, NULL),
		1, 1, 1, ARRAY[[1e308,0]]::double precision[][]
	) AS rast
)
SELECT 'st_blur_small_weight',
	abs(ST_Value(ST_Blur(rast, 0.1), 2, 1) / (1e308 * exp(-50::double precision)) - 1) < 1e-12
FROM input;

SELECT 'st_blur_infinite_sample',
	ST_Value(ST_Blur(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0),
		1, '64BF', '-Infinity'::double precision, NULL), 1.0), 1, 1);

SELECT 'st_blur_nulls',
	ST_Blur(NULL::raster, 1.0) IS NULL,
	ST_Blur(NULL::raster) IS NULL,
	ST_Blur(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), NULL) IS NULL;

SELECT 'st_blur_no_bands',
	ST_MetaData(rast) = ST_MetaData(ST_Blur(rast, 1.0))
FROM (SELECT ST_MakeEmptyRaster(0, 1, 7, 9, 2, -3, 0.25, 0.5, 3857) AS rast) AS input;

-- Zero-sized bands have a pixel type even though they have no pixels.
WITH input AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(0, 1, 7, 9, 2, -3, 0.25, 0.5, 3857), 1, '8BUI', 10, NULL) AS rast
), blurred AS (
	SELECT rast AS original, ST_Blur(rast, 1.0) AS rast FROM input
)
SELECT 'st_blur_empty_band', ST_MetaData(rast) = ST_MetaData(original), ST_BandPixelType(rast, 1)
FROM blurred;

-- Blur is in pixel coordinates even when its world transform is singular.
WITH input AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(1, 1, 4, 7, 1, 1, 1, 1, 0), 1, '8BUI', 27, NULL) AS rast
), blurred AS (
	SELECT rast AS original, ST_Blur(rast, 1.0) AS rast FROM input
)
SELECT 'st_blur_singular_grid', ST_Value(rast, 1, 1), ST_MetaData(rast) = ST_MetaData(original)
FROM blurred;

-- Tiny sigma must preserve subnormal center samples and emit positive zero.
WITH input AS (
	SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(3, 1, 0, 0, 1), 1, '64BF', -9999, -9999), 1, 1, 1,
		ARRAY[[(2::double precision ^ -1074), 0.0, 1e308]]) AS rast
), blurred AS (
	SELECT ST_Blur(rast, 0.015) AS rast FROM input
)
SELECT 'st_blur_sigma_0_015_subnormal',
	ST_Value(rast, 1, 1) = (2::double precision ^ -1074),
	encode(float8send(ST_Value(rast, 2, 1)), 'hex') = '0000000000000000',
	ST_Value(rast, 3, 1) = 1e308::double precision
FROM blurred;

-- Both orientations reach the last legal pixel across stripe boundaries.
WITH input AS (
	SELECT w, h, ST_AddBand(ST_MakeEmptyRaster(w, h, 0, 0, 1), 1, '8BUI', 0, NULL) AS rast
	FROM (VALUES (65535, 1), (1, 65535)) dims(w, h)
), blurred AS MATERIALIZED (
	SELECT w, h, ST_Blur(ST_SetValue(ST_SetValue(rast, w, h, 6),
		least(w, 32768), least(h, 32768), 6), 1.0) AS rast
	FROM input
)
SELECT 'st_blur_max_dimension',
	bool_and((abs(ST_Value(rast, w, h) - (6.0 / (1.0 + exp(-0.5) + exp(-2.0) + exp(-4.5)))) < 1e-12
		AND abs(ST_Value(rast, least(w, 32769), least(h, 32769)) - (6.0 * exp(-0.5) / (1.0 + 2.0 * (exp(-0.5) + exp(-2.0) + exp(-4.5))))) < 1e-12) IS TRUE)
FROM blurred;

-- Canonicalize -0.0 to +0.0 even under -fno-signed-zeros so zero sign
-- never depends on scan order or transpose orientation.
WITH input AS (
	SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '64BF', -9999, -9999), 1, 1, 1,
		ARRAY[[-9999.0, 0.0], ['-0.0'::double precision, -9999.0]]) AS rast,
	       ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '64BF', -9999, -9999), 1, 1, 1,
		ARRAY[[-9999.0, '-0.0'::double precision], [0.0, -9999.0]]) AS transposed
), blurred AS (
	SELECT ST_Blur(rast, 1.0) AS a, ST_Blur(transposed, 1.0) AS b FROM input
)
SELECT 'st_blur_zero_sign_transpose',
	bool_and(encode(float8send(ST_Value(a, x, y)), 'hex') = '0000000000000000'
		AND encode(float8send(ST_Value(b, y, x)), 'hex') = '0000000000000000')
FROM blurred, generate_series(1, 2) x, generate_series(1, 2) y;

-- Large uniform blur across a 32768-wide band runs in linear time.
WITH input AS (
	SELECT ST_SetValue(ST_SetValue(
		ST_AddBand(ST_MakeEmptyRaster(32768, 1, 0, 0, 1), 1, '1BB', 1, NULL),
		1, 1, 0), 32768, 1, 0) AS rast
), blurred AS (
	SELECT ST_Blur(rast, 1e200) AS rast FROM input
)
SELECT 'st_blur_wide_uniform',
	abs(ST_Value(rast, 1, 1) - 32766.0 / 32768.0) < 1e-14,
	ST_Value(rast, 1, 1) = ST_Value(rast, 32768, 1)
FROM blurred;

SELECT ST_Blur(ST_MakeEmptyRaster(65535, 1, 0, 0, 1, -1, 0, 0, 0), 1e200);
SELECT ST_Blur(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 0.0);
SELECT ST_Blur(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), -1.0);
SELECT ST_Blur(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 'Infinity');
SELECT ST_Blur(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 'NaN');

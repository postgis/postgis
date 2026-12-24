DROP TABLE IF EXISTS raster_value_arrays;
CREATE TABLE raster_value_arrays (
	id integer,
	val double precision[][]
);
CREATE OR REPLACE FUNCTION make_value_array(
	rows integer DEFAULT 3,
	columns integer DEFAULT 3,
	start_val double precision DEFAULT 1,
	step double precision DEFAULT 1,
	skip_expr text DEFAULT NULL
)
	RETURNS double precision[][][]
	AS $$
	DECLARE
		x int;
		y int;
		value double precision;
		values double precision[][][];
		result boolean;
		expr text;
	BEGIN
		value := start_val;

		values := array_fill(NULL::double precision, ARRAY[1, columns, rows]);

		FOR y IN 1..columns LOOP
			FOR x IN 1..rows LOOP
				IF skip_expr IS NULL OR length(skip_expr) < 1 THEN
					result := TRUE;
				ELSE
					expr := replace(skip_expr, '[v]'::text, value::text);
					EXECUTE 'SELECT (' || expr || ')::boolean' INTO result;
				END IF;

				IF result IS TRUE THEN
					values[1][y][x] := value;
				END IF;

				value := value + step;
			END LOOP;
		END LOOP;

		RETURN values;
	END;
	$$ LANGUAGE 'plpgsql';

INSERT INTO raster_value_arrays VALUES
	(1, make_value_array()),
	(2, make_value_array(5, 5)),
	(3, make_value_array(5, 5, 100)),
	(4, make_value_array(3, 3, 15, -1)),
	(5, make_value_array(5, 5, 15, -1)),
	(6, make_value_array(3, 3, 1, 2)),
	(7, make_value_array(5, 5, 1, 3)),

	(10, make_value_array(3, 3, 1, 1, '0')),
	(11, make_value_array(5, 5, 1, 1, '0')),
	(12, make_value_array(3, 3, 1, 1, '[v] % 2')),
	(13, make_value_array(5, 5, 1, 1, '[v] % 2')),
	(14, make_value_array(3, 3, 1, 1, '([v] % 2) = 0')),
	(15, make_value_array(5, 5, 1, 1, '([v] % 2) = 0')),
	(16, make_value_array(3, 3, 1, 2.1, '([v] NOT IN (7.3, 9.4, 15.7, 17.8))')),
	(17, make_value_array(3, 3, 0, 3.14, '([v] IN (3.14, 12.56, 25.12))')),
	(18, make_value_array(3, 3, 1, 1, '[v] > 8'))
;

SELECT
	id,
	val,
	round(st_distinct4ma(val, NULL)::numeric, 6) AS distinct4ma,
	round(st_max4ma(val, NULL)::numeric, 6) AS max4ma,
	round(st_mean4ma(val, NULL)::numeric, 6) AS mean4ma,
	round(st_min4ma(val, NULL)::numeric, 6) AS min4ma,
	round(st_range4ma(val, NULL)::numeric, 6) AS range4ma,
	round(st_stddev4ma(val, NULL)::numeric, 6) AS stddev4ma,
	round(st_sum4ma(val, NULL)::numeric, 6) AS sum4ma
FROM raster_value_arrays
ORDER BY id;

SELECT
	'sum4ma.nodata',
	st_sum4ma(ARRAY[[1::double precision, NULL, 3]], NULL, VARIADIC NULL::text[]) IS NULL,
	st_sum4ma(ARRAY[[1::double precision, NULL, 3]], 'ignore', VARIADIC NULL::text[]),
	st_sum4ma(ARRAY[[1::double precision, NULL, 3]], '-8', VARIADIC NULL::text[]);

SELECT
	'sum4ma.mode.no-null',
	st_sum4ma(ARRAY[[1::double precision, 2, 3]], 'NULL', VARIADIC NULL::text[]),
	st_sum4ma(ARRAY[[1::double precision, 2, 3]], 'value', VARIADIC NULL::text[]);

SELECT
	'sum4ma.runtime-3d',
	st_sum4ma('{{{1,2,3},{4,5,6}}}'::double precision[][], NULL, VARIADIC NULL::text[]);

DROP TABLE IF EXISTS raster_value_arrays;
DROP FUNCTION IF EXISTS make_value_array(integer, integer, double precision, double precision, text);

-- Trac #1058: the callback overloads, including NODATA replacement and special values.
WITH cases(label, val, args) AS (
	VALUES
		('2d-bounds', '[-1:-1][0:3]={{1,NULL,5,9}}'::float8[], '[0:1]={13,invalid}'::text[]),
		('3d-bounds', '[-1:0][3:3][0:1]={{{1,NULL}},{{5,9}}}', '{}'),
		('null-replacement', '{{{1,NULL,5,9}}}', '[0:1]={NULL,13}'),
		('all-null-empty-args', '{{{NULL,NULL}}}', '{}'),
		('all-null-replaced', '{{{NULL,NULL}}}', '{13}'),
		('unused-invalid-arg', '{{{1,5,9}}}', '{invalid}'),
		('negative-infinity', '{{{-Infinity,-Infinity}}}', NULL),
		('positive-infinity', '{{{Infinity,Infinity}}}', NULL),
		('both-infinities', '{{{-Infinity,Infinity}}}', NULL),
		('nan-only', '{{{NaN,NaN}}}', NULL),
		('nan-and-zero', '{{{NaN,-0,0,NaN}}}', NULL)
)
SELECT label,
	st_max4ma(val, NULL::integer[], VARIADIC args),
	st_min4ma(val, NULL::integer[], VARIADIC args),
	st_sum4ma(val, NULL::integer[], VARIADIC args),
	st_mean4ma(val, NULL::integer[], VARIADIC args),
	st_range4ma(val, NULL::integer[], VARIADIC args),
	st_distinct4ma(val, NULL::integer[], VARIADIC args),
	round(st_stddev4ma(val, NULL::integer[], VARIADIC args)::numeric, 6)
FROM cases
ORDER BY label;

-- DISTINCT and sample STDDEV accept any array dimensions and ignore userargs.
WITH cases(label, val) AS (
	VALUES ('1d', '{1,5,9,NULL}'::float8[]), ('4d', '{{{{1,5,9,NULL}}}}'),
		('empty', '{}'), ('null', NULL)
)
SELECT label,
	st_distinct4ma(val, NULL::integer[], 'invalid'),
	st_stddev4ma(val, NULL::integer[], 'invalid')
FROM cases
ORDER BY label;

SELECT st_max4ma(NULL, NULL::integer[]);
SELECT st_min4ma(NULL, NULL::integer[]);
SELECT st_sum4ma(NULL, NULL::integer[]);
SELECT st_mean4ma(NULL, NULL::integer[]);
SELECT st_range4ma(NULL, NULL::integer[]);
SELECT st_min4ma('{}'::float8[], NULL::integer[]);
SELECT st_sum4ma('{1}'::float8[], NULL::integer[]);
SELECT st_mean4ma('{{{{1}}}}'::float8[], NULL::integer[]);
SELECT st_sum4ma('{{{NULL}}}'::float8[], NULL::integer[], 'invalid');

-- Compare the public two-raster, raster-set, focal, and weighted mask paths.
WITH input AS (
	SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(4, 1, 0, 0, 1), 1, '64BF', 0, -99),
		1, 1, 1, '{{1,-99,5,-99}}'::float8[]) AS a,
		ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(2, 1, 1, 0, 1), 1, '64BF', 3, -99),
			1, 2, 1, -99) AS b,
		ST_AddBand(ST_MakeEmptyRaster(4, 1, 0, 0, 1), 1, '64BF', 7, -99) AS c
), callbacks AS (
	SELECT op, ('st_' || op || '4ma(float8[],integer[],text[])')::regprocedure AS cb
	FROM unnest(ARRAY['max','min','sum','mean','range','distinct','stddev']) AS op
)
SELECT op,
	ST_DumpValues(ST_MapAlgebra(a, 1, b, 1, cb, '64BF', 'FIRST', NULL, 0, 0,
		VARIADIC '[0:1]={9,invalid}'::text[]), 1),
	ST_DumpValues(ST_MapAlgebra(ARRAY[ROW(a,1), ROW(b,1), ROW(c,1)]::rastbandarg[], cb, '64BF'), 1),
	ST_DumpValues(ST_MapAlgebra(a, 1, cb, '64BF', 'FIRST', NULL, 1, 0), 1),
	ST_DumpValues(ST_MapAlgebra(a, 1, cb, '{{0.5,0,-2}}'::float8[], true, '64BF'), 1)
FROM input, callbacks
ORDER BY op;

-- The sum is halfway between two 32BF values. Test NODATA before rounding it.
WITH result AS (
	SELECT ST_MapAlgebra(
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '64BF', 1, 2 + 2^(-22)), 1,
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '64BF', 1 + 3 * 2^(-23), -1), 1,
		'st_sum4ma(float8[],integer[],text[])'::regprocedure, '32BF') AS rast
)
SELECT '32bf-tie', ST_BandIsNoData(rast, 1), ST_DumpValues(rast, 1) FROM result;

-- A missing row keeps its initialized marker when conversion rounds it down to FLT_EPSILON.
WITH source AS (
	SELECT ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(1, 2, 0, 0, 1), 1, '64BF',
		2^(-23) + 1e-16, 2^(-23) + 1e-16), 1, 1, 2, 5) AS rast
)
SELECT 'missing-row', ST_Value(ST_MapAlgebra(rast, 1,
	'st_max4ma(float8[],integer[],text[])'::regprocedure, '32BF'), 1, 1, 1, false) = 2^(-23) FROM source;

-- A sample of one gives NULL at a valid pixel, even with neighborhood padding.
SELECT ST_MapAlgebra(
	ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '64BF', 10, NULL), 1,
	'st_stddev4ma(float8[],integer[],text[])'::regprocedure, '64BF', 'FIRST', NULL, 1, 0);

-- A function-local setting forces fmgr dispatch. NULL must not leak to the next pixel.
BEGIN;
DO $$
BEGIN
	IF (SELECT pg_has_role(proowner, 'USAGE') FROM pg_proc
		WHERE oid = 'st_max4ma(float8[],integer[],text[])'::regprocedure) THEN
		ALTER FUNCTION st_max4ma(float8[], integer[], text[]) SET search_path FROM CURRENT;
	END IF;
END $$;
SELECT 'fmgr', ST_DumpValues(ST_MapAlgebra(
	ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(4, 1, 0, 0, 1), 1, '64BF', 0, -1),
		1, 1, 1, '{{-1,3,-1,5}}'::float8[]), 1,
	'st_max4ma(float8[],integer[],text[])'::regprocedure, '64BF'), 1);
ROLLBACK;

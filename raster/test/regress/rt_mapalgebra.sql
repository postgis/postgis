SET client_min_messages TO warning;

DROP TABLE IF EXISTS raster_nmapalgebra_in;
CREATE TABLE raster_nmapalgebra_in (
	rid integer,
	rast raster
);

INSERT INTO raster_nmapalgebra_in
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

CREATE OR REPLACE FUNCTION raster_nmapalgebra_test_no_userargs(
	value double precision[][][],
	pos int[][]
)
	RETURNS double precision
	AS $$
		SELECT $1[1][1][1] + $2[0][1] + $2[0][2];
	$$ LANGUAGE 'sql' IMMUTABLE STRICT;

SET client_min_messages TO notice;

SELECT
	rid,
	ST_Value(
		ST_MapAlgebra(
			ARRAY[ROW(rast, 1)]::rastbandarg[],
			'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure
		),
		1, 1, 1
	) = 255
FROM raster_nmapalgebra_in
WHERE rid IN (0, 1);

SELECT
	rid,
	ST_Value(
		ST_MapAlgebra(
			ARRAY[ROW(rast, 1)]::rastbandarg[],
			'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure
		),
		1, 1, 1
	) = 255
FROM raster_nmapalgebra_in
WHERE rid IN (2,3,4);

SELECT
	rid,
	ST_Value(
		ST_MapAlgebra(
			ARRAY[ROW(rast, 1)]::rastbandarg[],
			'raster_nmapalgebra_test_no_userargs(double precision[], int[])'::regprocedure
		),
		1, 1, 1
	) = 3
FROM raster_nmapalgebra_in
WHERE rid = 2;

SELECT
	rid,
	round(ST_Value(
		ST_MapAlgebra(
			ARRAY[ROW(rast, 2)]::rastbandarg[],
			'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,
			NULL,
			'INTERSECTION', NULL,
			0, 0,
			'3.14'
		),
		1, 1, 1
	)::numeric, 2) = 3.14
FROM raster_nmapalgebra_in
WHERE rid IN (3,4);

-- NOTE OFFSET 0 is in place to force PostgreSQL 12+ to materialized CTE as it did in older versions
-- otherwise get extra notices
WITH foo AS (
	SELECT
		rid,
		ST_MapAlgebra(
			ARRAY[ROW(rast, 3)]::rastbandarg[],
			'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,
			'8BUI',
			'INTERSECTION', NULL,
			1, 1
		) AS rast
	FROM raster_nmapalgebra_in
	WHERE rid IN (3,4) OFFSET 0
)
SELECT
	rid,
	(ST_Metadata(rast)),
	(ST_BandMetadata(rast, 1)),
	ST_Value(rast, 1, 1, 1)
FROM foo;

INSERT INTO raster_nmapalgebra_in
	SELECT 10, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '16BUI', 1, 0) AS rast UNION ALL
	SELECT 11, ST_AddBand(ST_MakeEmptyRaster(2, 2, 2, 0, 1, -1, 0, 0, 0), 1, '16BUI', 2, 0) AS rast UNION ALL
	SELECT 12, ST_AddBand(ST_MakeEmptyRaster(2, 2, 4, 0, 1, -1, 0, 0, 0), 1, '16BUI', 3, 0) AS rast UNION ALL

	SELECT 13, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, -2, 1, -1, 0, 0, 0), 1, '16BUI', 10, 0) AS rast UNION ALL
	SELECT 14, ST_AddBand(ST_MakeEmptyRaster(2, 2, 2, -2, 1, -1, 0, 0, 0), 1, '16BUI', 20, 0) AS rast UNION ALL
	SELECT 15, ST_AddBand(ST_MakeEmptyRaster(2, 2, 4, -2, 1, -1, 0, 0, 0), 1, '16BUI', 30, 0) AS rast UNION ALL

	SELECT 16, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, -4, 1, -1, 0, 0, 0), 1, '16BUI', 100, 0) AS rast UNION ALL
	SELECT 17, ST_AddBand(ST_MakeEmptyRaster(2, 2, 2, -4, 1, -1, 0, 0, 0), 1, '16BUI', 200, 0) AS rast UNION ALL
	SELECT 18, ST_AddBand(ST_MakeEmptyRaster(2, 2, 4, -4, 1, -1, 0, 0, 0), 1, '16BUI', 300, 0) AS rast
;

DO $$ DECLARE r record;
BEGIN
-- NOTE: added OFFSET 0 to CTE clauses to force PostgreSQL 12+ to materialize like old versions did
	WITH foo AS (
		SELECT
			t1.rid,
			ST_MapAlgebra(
				ARRAY[ROW(ST_Union(t2.rast), 1)]::rastbandarg[],
				'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,
				'32BUI',
				'CUSTOM', t1.rast,
				1, 1
			) AS rast
		FROM raster_nmapalgebra_in t1
		CROSS JOIN raster_nmapalgebra_in t2
		WHERE t1.rid = 10
			AND t2.rid BETWEEN 10 AND 18
			AND ST_Intersects(t1.rast, t2.rast)
		GROUP BY t1.rid, t1.rast OFFSET 0
	)
	SELECT
		rid,
		(ST_Metadata(rast)),
		(ST_BandMetadata(rast, 1)),
		ST_Value(rast, 1, 1, 1)
	INTO r
	FROM foo;
	RAISE NOTICE 'record = %', r;

	WITH foo AS (
		SELECT
			t1.rid,
			ST_MapAlgebra(
				ARRAY[ROW(ST_Union(t2.rast), 1)]::rastbandarg[],
				'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,
				'32BUI',
				'CUSTOM', t1.rast,
				1, 1
			) AS rast
		FROM raster_nmapalgebra_in t1
		CROSS JOIN raster_nmapalgebra_in t2
		WHERE t1.rid = 14
			AND t2.rid BETWEEN 10 AND 18
			AND ST_Intersects(t1.rast, t2.rast)
		GROUP BY t1.rid, t1.rast OFFSET 0
	)
	SELECT
		rid,
		(ST_Metadata(rast)),
		(ST_BandMetadata(rast, 1)),
		ST_Value(rast, 1, 1, 1)
	INTO r
	FROM foo;
	RAISE NOTICE 'record = %', r;

	WITH foo AS (
		SELECT
			t1.rid,
			ST_MapAlgebra(
				ARRAY[ROW(ST_Union(t2.rast), 1)]::rastbandarg[],
				'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,
				'32BUI',
				'CUSTOM', t1.rast,
				1, 1,
				'1000'
			) AS rast
		FROM raster_nmapalgebra_in t1
		CROSS JOIN raster_nmapalgebra_in t2
		WHERE t1.rid = 17
			AND t2.rid BETWEEN 10 AND 18
			AND ST_Intersects(t1.rast, t2.rast)
		GROUP BY t1.rid, t1.rast OFFSET 0
	)
	SELECT
		rid,
		(ST_Metadata(rast)),
		(ST_BandMetadata(rast, 1)),
		ST_Value(rast, 1, 1, 1)
	INTO r
	FROM foo;
	RAISE NOTICE 'record = %', r;
END $$;

INSERT INTO raster_nmapalgebra_in
	SELECT 20, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '16BUI', 1, 0) AS rast UNION ALL
	SELECT 21, ST_AddBand(ST_MakeEmptyRaster(2, 2, 1, -1, 1, -1, 0, 0, 0), 1, '16BUI', 2, 0) AS rast UNION ALL
	SELECT 22, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, -2, 1, -1, 0, 0, 0), 1, '16BUI', 3, 0) AS rast
;

WITH foo AS (
	SELECT
		t1.rid AS rid1,
		t2.rid AS rid2,
		ST_MapAlgebra(
			ARRAY[ROW(t1.rast, 1), ROW(t2.rast, 1)]::rastbandarg[],
			'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure
		) AS rast
	FROM raster_nmapalgebra_in t1
	CROSS JOIN raster_nmapalgebra_in t2
	WHERE t1.rid = 20
		AND t2.rid = 21 OFFSET 0
)
SELECT
	rid1,
	rid2,
	(ST_Metadata(rast)),
	(ST_BandMetadata(rast, 1))
FROM foo;

WITH foo AS (
	SELECT
		t1.rid AS rid1,
		t2.rid AS rid2,
		ST_MapAlgebra(
			ARRAY[ROW(t1.rast, 1), ROW(t2.rast, 1)]::rastbandarg[],
			'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure
		) AS rast
	FROM raster_nmapalgebra_in t1
	CROSS JOIN raster_nmapalgebra_in t2
	WHERE t1.rid = 20
		AND t2.rid = 22 OFFSET 0
)
SELECT
	rid1,
	rid2,
	(ST_Metadata(rast)),
	(ST_BandMetadata(rast, 1))
FROM foo;

WITH foo AS (
	SELECT
		t1.rid AS rid1,
		t2.rid AS rid2,
		ST_MapAlgebra(
			ARRAY[ROW(t1.rast, 1), ROW(t2.rast, 1)]::rastbandarg[],
			'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure
		) AS rast
	FROM raster_nmapalgebra_in t1
	CROSS JOIN raster_nmapalgebra_in t2
	WHERE t1.rid = 21
		AND t2.rid = 22 OFFSET 0
)
SELECT
	rid1,
	rid2,
	(ST_Metadata(rast)),
	(ST_BandMetadata(rast, 1))
FROM foo;

WITH foo AS (
	SELECT
		t1.rid AS rid1,
		t2.rid AS rid2,
		ST_MapAlgebra(
			ARRAY[ROW(t1.rast, 1), ROW(t2.rast, 1)]::rastbandarg[],
			'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,
			NULL,
			'UNION', NULL,
			0, 0
		) AS rast
	FROM raster_nmapalgebra_in t1
	CROSS JOIN raster_nmapalgebra_in t2
	WHERE t1.rid = 20
		AND t2.rid = 21 OFFSET 0
)
SELECT
	rid1,
	rid2,
	(ST_Metadata(rast)),
	(ST_BandMetadata(rast, 1))
FROM foo;

WITH foo AS (
	SELECT
		t1.rid AS rid1,
		t2.rid AS rid2,
		ST_MapAlgebra(
			ARRAY[ROW(t1.rast, 1), ROW(t2.rast, 1)]::rastbandarg[],
			'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,
			NULL,
			'UNION', NULL,
			0, 0
		) AS rast
	FROM raster_nmapalgebra_in t1
	CROSS JOIN raster_nmapalgebra_in t2
	WHERE t1.rid = 20
		AND t2.rid = 22 OFFSET 0
)
SELECT
	rid1,
	rid2,
	(ST_Metadata(rast)),
	(ST_BandMetadata(rast, 1))
FROM foo;

WITH foo AS (
	SELECT
		t1.rid AS rid1,
		t2.rid AS rid2,
		t3.rid AS rid3,
		ST_MapAlgebra(
			ARRAY[ROW(t1.rast, 1), ROW(t2.rast, 1), ROW(t3.rast, 1)]::rastbandarg[],
			'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,
			NULL,
			'UNION', NULL,
			0, 0
		) AS rast
	FROM raster_nmapalgebra_in t1
	CROSS JOIN raster_nmapalgebra_in t2
	CROSS JOIN raster_nmapalgebra_in t3
	WHERE t1.rid = 20
		AND t2.rid = 21
		AND t3.rid = 22 OFFSET 0
)
SELECT
	rid1,
	rid2,
	rid3,
	(ST_Metadata(rast)),
	(ST_BandMetadata(rast, 1))
FROM foo;

WITH foo AS (
	SELECT
		t1.rid AS rid1,
		t2.rid AS rid2,
		t3.rid AS rid3,
		ST_MapAlgebra(
			ARRAY[ROW(t1.rast, 1), ROW(t2.rast, 1), ROW(t3.rast, 1)]::rastbandarg[],
			'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,
			NULL,
			'FIRST', NULL,
			0, 0
		) AS rast
	FROM raster_nmapalgebra_in t1
	CROSS JOIN raster_nmapalgebra_in t2
	CROSS JOIN raster_nmapalgebra_in t3
	WHERE t1.rid = 20
		AND t2.rid = 21
		AND t3.rid = 22 OFFSET 0
)
SELECT
	rid1,
	rid2,
	rid3,
	(ST_Metadata(rast)),
	(ST_BandMetadata(rast, 1))
FROM foo;

WITH foo AS (
	SELECT
		t1.rid AS rid1,
		t2.rid AS rid2,
		t3.rid AS rid3,
		ST_MapAlgebra(
			ARRAY[ROW(t1.rast, 1), ROW(t2.rast, 1), ROW(t3.rast, 1)]::rastbandarg[],
			'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,
			NULL,
			'SECOND', NULL,
			0, 0
		) AS rast
	FROM raster_nmapalgebra_in t1
	CROSS JOIN raster_nmapalgebra_in t2
	CROSS JOIN raster_nmapalgebra_in t3
	WHERE t1.rid = 20
		AND t2.rid = 21
		AND t3.rid = 22 OFFSET 0
)
SELECT
	rid1,
	rid2,
	rid3,
	(ST_Metadata(rast)),
	(ST_BandMetadata(rast, 1))
FROM foo;

WITH foo AS (
	SELECT
		t1.rid AS rid1,
		t2.rid AS rid2,
		t3.rid AS rid3,
		ST_MapAlgebra(
			ARRAY[ROW(t1.rast, 1), ROW(t2.rast, 1), ROW(t3.rast, 1)]::rastbandarg[],
			'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,
			NULL,
			'LAST', NULL,
			0, 0
		) AS rast
	FROM raster_nmapalgebra_in t1
	CROSS JOIN raster_nmapalgebra_in t2
	CROSS JOIN raster_nmapalgebra_in t3
	WHERE t1.rid = 20
		AND t2.rid = 21
		AND t3.rid = 22 OFFSET 0
)
SELECT
	rid1,
	rid2,
	rid3,
	(ST_Metadata(rast)),
	(ST_BandMetadata(rast, 1))
FROM foo;

WITH foo AS (
	SELECT
		t1.rid AS rid1,
		t2.rid AS rid2,
		t3.rid AS rid3,
		ST_MapAlgebra(
			ARRAY[ROW(t1.rast, 1), ROW(t2.rast, 1), ROW(t3.rast, 1)]::rastbandarg[],
			'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure
		) AS rast
	FROM raster_nmapalgebra_in t1
	CROSS JOIN raster_nmapalgebra_in t2
	CROSS JOIN raster_nmapalgebra_in t3
	WHERE t1.rid = 20
		AND t2.rid = 21
		AND t3.rid = 22 OFFSET 0
)
SELECT
	rid1,
	rid2,
	rid3,
	(ST_Metadata(rast)),
	(ST_BandMetadata(rast, 1))
FROM foo;

INSERT INTO raster_nmapalgebra_in
	SELECT 30, ST_AddBand(ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '16BUI', 1, 0), 2, '8BUI', 10, 0), 3, '32BUI', 100, 0) AS rast UNION ALL
	SELECT 31, ST_AddBand(ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 1, 1, -1, 0, 0, 0), 1, '16BUI', 2, 0), 2, '8BUI', 20, 0), 3, '32BUI', 300, 0) AS rast
;

WITH foo AS (
	SELECT
		t1.rid AS rid,
		ST_MapAlgebra(
			ARRAY[ROW(t1.rast, 1), ROW(t1.rast, 2), ROW(t1.rast, 3)]::rastbandarg[],
			'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure
		) AS rast
	FROM raster_nmapalgebra_in t1
	WHERE t1.rid = 30 OFFSET 0
)
SELECT
	rid,
	(ST_Metadata(rast)),
	(ST_BandMetadata(rast, 1))
FROM foo;

WITH foo AS (
	SELECT
		t1.rid AS rid,
		ST_MapAlgebra(
			ARRAY[ROW(t1.rast, 3), ROW(t1.rast, 1), ROW(t1.rast, 3)]::rastbandarg[],
			'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure
		) AS rast
	FROM raster_nmapalgebra_in t1
	WHERE t1.rid = 30 OFFSET 0
)
SELECT
	rid,
	(ST_Metadata(rast)),
	(ST_BandMetadata(rast, 1))
FROM foo;

WITH foo AS (
	SELECT
		t1.rid AS rid,
		ST_MapAlgebra(
			ARRAY[ROW(t1.rast, 2), ROW(t1.rast, 2)]::rastbandarg[],
			'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,
			'16BUI'::text
		) AS rast
	FROM raster_nmapalgebra_in t1
	WHERE t1.rid = 31 OFFSET 0
)
SELECT
	rid,
	(ST_Metadata(rast)),
	(ST_BandMetadata(rast, 1))
FROM foo;

WITH foo AS (
	SELECT
		t1.rid AS rid1,
		t2.rid AS rid2,
		ST_MapAlgebra(
			ARRAY[ROW(t1.rast, 2), ROW(t2.rast, 1), ROW(t2.rast, 2)]::rastbandarg[],
			'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,
			'16BUI'
		) AS rast
	FROM raster_nmapalgebra_in t1
	CROSS JOIN raster_nmapalgebra_in t2
	WHERE t1.rid = 30
		AND t2.rid = 31 OFFSET 0
)
SELECT
	rid1,
	rid2,
	(ST_Metadata(rast)),
	(ST_BandMetadata(rast, 1))
FROM foo;

WITH foo AS (
	SELECT
		t1.rid AS rid,
		ST_MapAlgebra(
			t1.rast, ARRAY[3, 1, 3]::int[],
			'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure
		) AS rast
	FROM raster_nmapalgebra_in t1
	WHERE t1.rid = 30 OFFSET 0
)
SELECT
	rid,
	(ST_Metadata(rast)),
	(ST_BandMetadata(rast, 1))
FROM foo;

WITH foo AS (
	SELECT
		t1.rid AS rid,
		ST_MapAlgebra(
			t1.rast, 2,
			'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure
		) AS rast
	FROM raster_nmapalgebra_in t1
	WHERE t1.rid = 30 OFFSET 0
)
SELECT
	rid,
	(ST_Metadata(rast)),
	(ST_BandMetadata(rast, 1))
FROM foo;

-- Ticket #2803
-- http://trac.osgeo.org/postgis/ticket/2803
ALTER FUNCTION raster_nmapalgebra_test(
	value double precision[][][],
	pos int[][],
	VARIADIC userargs text[]
)
	IMMUTABLE STRICT;

SELECT
	rid,
	ST_Value(
		ST_MapAlgebra(
			ARRAY[ROW(rast, 1)]::rastbandarg[],
			'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure
		),
		1, 1, 1
	) = 255
FROM raster_nmapalgebra_in
WHERE rid IN (2);

-- Ticket #2807
-- https://trac.osgeo.org/postgis/ticket/2807
CREATE OR REPLACE FUNCTION raster_nmapalgebra_one(
	value double precision[][][],
	pos int[][],
	VARIADIC userargs text[]
)
	RETURNS double precision
	AS $$ SELECT 1::double precision $$
	LANGUAGE 'sql' IMMUTABLE;

CREATE OR REPLACE FUNCTION raster_nmapalgebra_null(
	value double precision[][][],
	pos int[][],
	VARIADIC userargs text[]
)
	RETURNS double precision
	AS $$ SELECT NULL::double precision $$
	LANGUAGE 'sql' IMMUTABLE;

CREATE OR REPLACE FUNCTION raster_nmapalgebra_zero(
	value double precision[][][],
	pos int[][],
	VARIADIC userargs text[]
)
	RETURNS double precision
	AS $$ SELECT 0::double precision $$
	LANGUAGE 'sql' IMMUTABLE;

CREATE OR REPLACE FUNCTION raster_nmapalgebra_sum(
	value double precision[][][],
	pos int[][],
	VARIADIC userargs text[]
)
	RETURNS double precision
	AS $$ SELECT value[1][1][1] + value[2][1][1] $$
	LANGUAGE 'sql' IMMUTABLE;

SET client_min_messages TO warning;

WITH src AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(2, 2, 0, 0, 1),
		'8BUI', 255.0
	) AS rast
)
SELECT
	'#2807.expr',
	(ST_BandMetadata(ST_MapAlgebra(rast, 1, '8BUI', '0'), 1)),
	ST_Value(ST_MapAlgebra(rast, 1, '8BUI', '0'), 1, 1)
FROM src;

WITH src AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(2, 2, 0, 0, 1),
		'8BUI', 255.0
	) AS rast
)
SELECT
	'#2807.callback',
	(ST_BandMetadata(ST_MapAlgebra(
		rast, 1,
		'raster_nmapalgebra_one(double precision[], int[], text[])'::regprocedure
	), 1)),
	ST_Value(ST_MapAlgebra(
		rast, 1,
		'raster_nmapalgebra_one(double precision[], int[], text[])'::regprocedure
	), 1, 1)
FROM src;

-- Build one strip of real values. Changing the X offset or length creates a
-- gap without giving either band an implicit NODATA value.
CREATE FUNCTION pg_temp.strip(vals float8[], x integer DEFAULT 0, nd float8 DEFAULT NULL,
                              pixeltype text DEFAULT '16BUI') RETURNS raster
LANGUAGE sql AS $$
    SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(array_length(vals, 1), 1, x, 0, 1),
                                    1, pixeltype, 0, nd), 1, 1, 1, ARRAY[vals])
$$;

WITH src AS (
    SELECT pg_temp.strip(ARRAY[1]) AS a, pg_temp.strip(ARRAY[2]) AS b,
           pg_temp.strip(ARRAY[0]) AS zero, pg_temp.strip(ARRAY[0,1]) AS pair,
           '[rast1.val] + [rast2.val]'::text AS expr,
           'raster_nmapalgebra_sum(float8[],int[],text[])'::regprocedure AS add_bands
)
SELECT '#2807.nmap.' || test, ST_BandNoDataValue(r), ST_BandIsNoData(r), ST_DumpValues(r, 1)
FROM src CROSS JOIN LATERAL (VALUES
    (1, 'union-coextensive', ST_MapAlgebra(a, b, expr, '16BUI', 'UNION')),
    (2, 'union-gap', ST_MapAlgebra(a, pg_temp.strip(ARRAY[2], 1), expr, '16BUI', 'UNION')),
    (3, 'first-covered', ST_MapAlgebra(a, pg_temp.strip(ARRAY[2,2]), expr, '16BUI', 'FIRST')),
    -- The expression or callback supplies a value for the missing pixel.
    (4, 'expr-handled-extent-gap',
        ST_MapAlgebra(pg_temp.strip(ARRAY[0,0]), a, expr, '16BUI', 'FIRST', NULL, '[rast1.val]')),
    (5, 'expr-handled-source-nodata',
        ST_MapAlgebra(zero, pg_temp.strip(ARRAY[5], nd => 5), expr,
                      '16BUI', 'INTERSECTION', NULL, '[rast1.val]')),
    (6, 'callback-handled-source-nodata',
        ST_MapAlgebra(zero, 1, pg_temp.strip(ARRAY[0], nd => 0), 1,
                      'raster_nmapalgebra_zero(float8[],int[],text[])'::regprocedure, '16BUI')),
    -- The second input can require NODATA even when the first has none.
    (7, 'callback-later-band-nodata',
        ST_MapAlgebra(pair, 1, pg_temp.strip(ARRAY[0,5], nd => 5), 1, add_bands, '16BUI')),
    (8, 'expr-missing-band-nodata', ST_MapAlgebra(a, 1, b, 2, expr, '16BUI', 'INTERSECTION')),
    (9, 'callback-missing-band-nodata', ST_MapAlgebra(a, 1, b, 2, add_bands, '16BUI')),
    -- Zero is a valid result here. Reserving it would hide the first pixel.
    (10, 'expr-gap-preserves-minval', ST_MapAlgebra(pair, zero, expr, '16BUI', 'UNION')),
    (11, 'callback-gap-preserves-minval', ST_MapAlgebra(pair, 1, zero, 1, add_bands, '16BUI', 'UNION'))
) AS cases(ord, test, r) ORDER BY ord;

-- A missing-pixel bitmap spans multiple bytes and crosses scanlines.
WITH src AS (
    SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(5, 3, 0, 0, 1), 1, '16BUI', 0, NULL),
                        1, 1, 1, ARRAY[[0,1,2,3,4],[5,6,7,8,9],[10,11,12,13,14]]::float8[]) AS a,
           ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '16BUI', 0, NULL) AS b
), alg AS (
    SELECT ST_MapAlgebra(a, 1, b, 1, 'raster_nmapalgebra_sum(float8[],int[],text[])'::regprocedure,
                         '16BUI', 'UNION') AS r FROM src
)
SELECT '#2807.nmap.multibyte-mask-gap', ST_BandNoDataValue(r), ST_DumpValues(r, 1) FROM alg;

-- Both values of the 1-bit pixel type are in use.
SELECT ST_MapAlgebra(pg_temp.strip(ARRAY[0,1,0], pixeltype => '1BB'), 1,
                     pg_temp.strip(ARRAY[0,0], pixeltype => '1BB'), 1,
                     'raster_nmapalgebra_sum(float8[],int[],text[])'::regprocedure, '1BB', 'UNION');

-- Padding the neighbourhood must not turn a NULL result over a valid
-- centre pixel into NODATA. A missing centre on a later band still can.
SELECT ST_MapAlgebra(pg_temp.strip(ARRAY[7]), 1,
                     'raster_nmapalgebra_null(float8[],int[],text[])'::regprocedure,
                     '16BUI', 'FIRST', NULL, 1, 1);
-- Hiding a valid centre with a mask does not make the source pixel missing.
SELECT ST_MapAlgebra(pg_temp.strip(ARRAY[7]), 1,
                     'raster_nmapalgebra_null(float8[],int[],text[])'::regprocedure,
                     ARRAY[[0]]::float8[], false, '16BUI');

CREATE FUNCTION pg_temp.mask_origin_value(value float8[], pos int[], userargs text[])
RETURNS float8 LANGUAGE sql IMMUTABLE
AS $$ SELECT value[1][1][COALESCE(pos[2][1], 1)] $$;

-- A masked callback can still return NODATA for a genuine extent gap.
WITH src AS (
    SELECT pg_temp.strip(ARRAY[0,1]) AS rast, ST_MakeEmptyRaster(3, 1, 0, 0, 1) AS ext,
           'pg_temp.mask_origin_value(float8[],int[],text[])'::regprocedure AS cb
)
SELECT '#2807.nmap.masked-extent-gap.' || test, ST_BandNoDataValue(r), ST_DumpValues(r, 1)
FROM src CROSS JOIN LATERAL (VALUES
    (1, 'centered', ST_MapAlgebra(rast, 1, cb, '{{1}}'::float8[], false, '16BUI', 'CUSTOM', ext)),
    (2, 'anchored', ST_MapAlgebra(rast, 1, cb, '{{NULL,1}}'::float8[], true, ARRAY[2,1], 'CUSTOM', ext, '16BUI'))
) AS cases(ord, test, r) ORDER BY ord;

-- Excluding the explicit origin still leaves a present source pixel.
SELECT ST_MapAlgebra(pg_temp.strip(ARRAY[7]), 1,
                     'pg_temp.mask_origin_value(float8[],int[],text[])'::regprocedure,
                     '{{1,NULL}}'::float8[], true, ARRAY[2,1], 'INTERSECTION', NULL, '16BUI');

WITH alg AS (
    SELECT ST_MapAlgebra(ARRAY[ROW(pg_temp.strip(ARRAY[7]), 1),
                               ROW(pg_temp.strip(ARRAY[5], nd => 5), 1)]::rastbandarg[],
                         'raster_nmapalgebra_null(float8[],int[],text[])'::regprocedure,
                         '16BUI', 'FIRST', NULL, 1, 1) AS r
)
SELECT '#2807.nmap.missing-center', ST_BandNoDataValue(r), ST_DumpValues(r, 1) FROM alg;

WITH src AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(2, 2, 0, 0, 1),
		'8BUI', 255.0
	) AS rast
)
SELECT
	'#2807.expr.null',
	(ST_BandMetadata(ST_MapAlgebra(rast, 1, '8BUI', 'NULL'), 1))
FROM src;

WITH src AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(2, 2, 0, 0, 1),
		'8BUI', 255.0
	) AS rast
)
SELECT
	'#2807.callback.null',
	(ST_BandMetadata(ST_MapAlgebra(
		rast, 1,
		'raster_nmapalgebra_null(double precision[], int[], text[])'::regprocedure
	), 1))
FROM src;

SET client_min_messages TO notice;

-- Ticket #2802
-- http://trac.osgeo.org/postgis/ticket/2802
CREATE OR REPLACE FUNCTION raster_nmapalgebra_test_bad_return(
	value double precision[][][],
	pos int[][],
	VARIADIC userargs text[]
)
	RETURNS text
	AS $$
	BEGIN
		RETURN 255;
	END;
	$$ LANGUAGE 'plpgsql' IMMUTABLE;

SELECT
	rid,
	ST_Value(
		ST_MapAlgebra(
			ARRAY[ROW(rast, 1)]::rastbandarg[],
			'raster_nmapalgebra_test_bad_return(double precision[], int[], text[])'::regprocedure
		),
		1, 1, 1
	) = 255
FROM raster_nmapalgebra_in
WHERE rid IN (2);

-- A NULL array element before a valid raster must not shift its processing slot.
SELECT ST_Value(ST_MapAlgebra(
	ARRAY[NULL, ROW(rast, 1)]::rastbandarg[],
	'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure
), 1, 1, 1)
FROM raster_nmapalgebra_in WHERE rid = 2;

SELECT ST_MapAlgebra(
	ARRAY[ROW(rast, 1)]::rastbandarg[],
	'raster_nmapalgebra_test(double precision[], int[], text[])'::regprocedure,
	'8BUI', 'INTERSECTION', NULL, 65536, 1
)
FROM raster_nmapalgebra_in WHERE rid = 2;

DROP FUNCTION IF EXISTS raster_nmapalgebra_one(double precision[], int[], text[]);
DROP FUNCTION IF EXISTS raster_nmapalgebra_null(double precision[], int[], text[]);
DROP FUNCTION IF EXISTS raster_nmapalgebra_zero(double precision[][][], int[][], text[]);
DROP FUNCTION IF EXISTS raster_nmapalgebra_sum(double precision[][][], int[][], text[]);
DROP FUNCTION IF EXISTS raster_nmapalgebra_test(double precision[], int[], text[]);
DROP FUNCTION IF EXISTS raster_nmapalgebra_test_no_userargs(double precision[], int[]);
DROP FUNCTION IF EXISTS raster_nmapalgebra_test_bad_return(double precision[], int[], text[]);
DROP TABLE IF EXISTS raster_nmapalgebra_in;

-- Missing first-raster band with a NULL pixel type must use a valid input type.
SELECT ST_BandPixelType(
	ST_MapAlgebraExpr(
		ST_MakeEmptyRaster(1, 1, 0, 0, 1),
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), '8BUI'::text, 1, 0),
		'[rast1]+[rast2]'
	), 1
);

-- Two inputs without the requested band return an empty raster safely.
SELECT ST_NumBands(
	ST_MapAlgebraExpr(
		ST_MakeEmptyRaster(1, 1, 0, 0, 1),
		ST_MakeEmptyRaster(1, 1, 0, 0, 1),
		'[rast1]+[rast2]'
	)
);

-- A truly empty raster is missing its band too; the Fct variant shares the
-- two-raster implementation with Expr.
CREATE FUNCTION raster_mapalgebra_empty_input(
	value1 double precision,
	value2 double precision,
	pos int[],
	VARIADIC userargs text[]
)
	RETURNS double precision
	AS $$ SELECT COALESCE(value1, value2, 0) $$
	LANGUAGE 'sql' IMMUTABLE;

SELECT ST_BandPixelType(
	ST_MapAlgebraFct(
		ST_MakeEmptyRaster(0, 0, 0, 0, 1), 1,
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), '8BUI'::text, 1, 0), 1,
		'raster_mapalgebra_empty_input(double precision,double precision,integer[],text[])'::regprocedure,
		NULL, 'SECOND'
	), 1
);

DROP FUNCTION raster_mapalgebra_empty_input(double precision, double precision, integer[], text[]);

-- PR !1534: Test the documented PL/pgSQL scaling callback directly across
-- genuine NODATA, valid zero, NaN, fractional sentinels, rounding ties,
-- overflow, underflow, and saturated values.
CREATE FUNCTION pg_temp.plpgsql_scale_pixel(
	value double precision[][][],
	positions integer[][],
	VARIADIC userargs text[]
)
RETURNS double precision
AS $$
DECLARE
	pixel double precision := value[1][1][1];
	factor double precision := COALESCE(userargs[1]::double precision, 1);
	raw_nodata double precision := userargs[2]::double precision;
	nodata double precision;
	scaled double precision;
BEGIN
	IF pixel IS NULL THEN
		RETURN NULL;
	END IF;

	IF raw_nodata IS NOT NULL THEN
		nodata := CASE
			WHEN raw_nodata = 'NaN'::double precision THEN 0
			ELSE trunc(greatest(0::double precision, least(255::double precision, raw_nodata)))
		END;
	END IF;

	IF pixel = 'NaN'::double precision OR factor = 'NaN'::double precision OR pixel = 0 OR factor = 0 THEN
		scaled := 0;
	ELSIF abs(pixel) = 'Infinity'::double precision OR abs(factor) = 'Infinity'::double precision
	   OR (abs(factor) > 1.0 AND abs(pixel) > 1000.0 / abs(factor)) THEN
		scaled := CASE WHEN (pixel > 0) = (factor > 0) THEN 255 ELSE 0 END;
	ELSIF (abs(pixel) < 1e-100 AND abs(factor) < 1e90)
	   OR (abs(factor) < 1e-100 AND abs(pixel) < 1e90) THEN
		scaled := 0;
	ELSE
		scaled := greatest(0::double precision, least(255::double precision, round(pixel * factor)));
	END IF;

	IF nodata IS NOT NULL AND scaled = nodata THEN
		scaled := CASE WHEN nodata < 255 THEN nodata + 1 ELSE 254 END;
	END IF;

	RETURN scaled;
END;
$$ LANGUAGE plpgsql IMMUTABLE;

CREATE TEMP TABLE pr1534_scale_cases AS
SELECT 'a_nodata_-32768'::text AS label, '1.5'::text AS factor,
	pg_temp.strip(ARRAY[-32768, 0, 3, 200]::float8[], 0, -32768, '16BSI') AS rast,
	ARRAY[[NULL, 1, 5, 255]]::double precision[][] AS expected_js
UNION ALL
SELECT 'b_nodata_300'::text, '1.5'::text,
	pg_temp.strip(ARRAY[300, 0, 3, 200]::float8[], 0, 300, '16BSI'),
	ARRAY[[NULL, 0, 5, 254]]::double precision[][]
UNION ALL
SELECT 'c_nodata_frac'::text, '1.5'::text,
	pg_temp.strip(ARRAY[9.999999999999998::float8, 0, 3, 6, 200]::float8[], 0, 9.999999999999998::float8, '64BF'),
	ARRAY[[NULL, 0, 5, 10, 255]]::double precision[][]
UNION ALL
SELECT 'd_nodata_neg_nan_sample'::text, '1.5'::text,
	pg_temp.strip(ARRAY[-32768, 'NaN'::float8, 0, 3, 200]::float8[], 0, -32768, '64BF'),
	ARRAY[[NULL, 1, 1, 5, 255]]::double precision[][]
UNION ALL
SELECT 'e_nodata_nan_sentinel'::text, '1.5'::text,
	pg_temp.strip(ARRAY['NaN'::float8, 0, 3, 200]::float8[], 0, 'NaN'::float8, '64BF'),
	ARRAY[[NULL, 1, 5, 255]]::double precision[][]
UNION ALL
SELECT 'f_nodata_absent'::text, '1.5'::text,
	pg_temp.strip(ARRAY['NaN'::float8, 0, 3, 200]::float8[], 0, NULL, '64BF'),
	ARRAY[[0, 0, 5, 255]]::double precision[][]
UNION ALL
SELECT 'g_overflow_and_subhalf'::text, '1.5'::text,
	pg_temp.strip(ARRAY[-32768, 1.5e308::float8, -1.5e308::float8]::float8[], 0, -32768, '64BF'),
	ARRAY[[NULL, 255, 1]]::double precision[][]
UNION ALL
SELECT 'h_subhalf_unit_factor'::text, '1'::text,
	pg_temp.strip(ARRAY[10, 0.49999999999999994::float8, 0.5::float8, 1.5::float8, 1.5e308::float8]::float8[], 0, 10, '64BF'),
	ARRAY[[NULL, 0, 1, 2, 255]]::double precision[][]
UNION ALL
SELECT 'i_underflow'::text, '1e-200'::text,
	pg_temp.strip(ARRAY[-32768, 1e-200::float8, 0, 1e200::float8]::float8[], 0, -32768, '64BF'),
	ARRAY[[NULL, 1, 1, 1]]::double precision[][];

WITH scaled AS (
	SELECT label,
		ST_MapAlgebra(
			rast, 1,
			'pg_temp.plpgsql_scale_pixel(double precision[], integer[], text[])'::regprocedure,
			'8BUI', 'FIRST', NULL, 0, 0,
			factor,
			(
				SELECT CASE
					WHEN nd IS NULL THEN NULL
					WHEN nd = 'NaN'::double precision THEN '0'
					ELSE trunc(greatest(0::double precision, least(255::double precision, nd)))::int::text
				END
				FROM ST_BandNoDataValue(rast, 1) AS nd
			)
		) AS rast
	FROM pg_temp.pr1534_scale_cases
)
SELECT label,
	ST_BandPixelType(rast, 1),
	ST_BandNoDataValue(rast, 1),
	ST_Count(rast, 1),
	ST_DumpValues(rast, 1)
FROM scaled
ORDER BY label;

-- Optional PL/V8 check: run only if plv8 is already installed and usable by this role.
DO $$
DECLARE
	can_plv8 boolean;
	mismatch text;
BEGIN
	SELECT EXISTS (
		SELECT 1
		FROM pg_catalog.pg_language
		WHERE lanname = 'plv8'
		  AND pg_catalog.has_language_privilege(oid, 'USAGE')
	) INTO can_plv8;

	IF NOT can_plv8 THEN
		RETURN;
	END IF;

	EXECUTE $fn$
		CREATE FUNCTION pg_temp.plv8_scale_pixel_test(
			value double precision[][][],
			positions integer[][],
			VARIADIC userargs text[]
		)
		RETURNS double precision
		AS $js$
			var pixel = value[0];
			if (pixel === null) {
				return null;
			}
			var factor = userargs && userargs.length > 0 && userargs[0] !== null ? Number(userargs[0]) : 1;
			var rawNodata = userargs && userargs.length > 1 && userargs[1] !== null ? Number(userargs[1]) : null;
			var nodata = rawNodata === null ? null
				: (Number.isNaN(rawNodata) ? 0 : Math.floor(Math.max(0, Math.min(255, rawNodata))));
			var product = pixel * factor;
			var scaled = Number.isNaN(product) ? 0 : Math.max(0, Math.min(255, Math.round(product)));
			if (nodata !== null && scaled === nodata) {
				scaled = nodata < 255 ? nodata + 1 : 254;
			}
			return scaled;
		$js$ LANGUAGE plv8 IMMUTABLE
	$fn$;

	WITH pairs AS (
		SELECT label,
			(
				SELECT CASE
					WHEN nd IS NULL THEN NULL
					WHEN nd = 'NaN'::double precision THEN '0'
					ELSE trunc(greatest(0::double precision, least(255::double precision, nd)))::int::text
				END
				FROM ST_BandNoDataValue(rast, 1) AS nd
			) AS clamped_nd,
			factor,
			rast,
			expected_js
		FROM pg_temp.pr1534_scale_cases
	), cmp AS (
		SELECT label,
			expected_js,
			ST_DumpValues(ST_MapAlgebra(rast, 1, 'pg_temp.plv8_scale_pixel_test(double precision[], integer[], text[])'::regprocedure, '8BUI', 'FIRST', NULL, 0, 0, factor, clamped_nd), 1) AS v8_vals
		FROM pairs
	)
	SELECT format('%s: %s vs %s', label, expected_js, v8_vals)
	INTO mismatch
	FROM cmp
	WHERE expected_js IS DISTINCT FROM v8_vals
	LIMIT 1;

	IF FOUND THEN
		RAISE EXCEPTION 'PL/V8 mismatch: %', mismatch;
	END IF;

	EXECUTE 'DROP FUNCTION pg_temp.plv8_scale_pixel_test(double precision[], integer[], text[])';
END $$;

DROP TABLE pg_temp.pr1534_scale_cases;
DROP FUNCTION pg_temp.plpgsql_scale_pixel(double precision[], integer[], text[]);

-- PR !1534: Negative control verifying missing NODATA holes stay transparent and
-- hillshade NODATA fallback + RGB values match expectations alongside valid zero.
WITH src AS (
	SELECT pg_temp.strip(ARRAY[-32768, 0, 0, 20]::float8[], 0, -32768, '16BSI') AS rast
), hs AS (
	SELECT pg_temp.strip(ARRAY[-1, -1, 220, 220]::float8[], 0, -1, '32BF') AS rast
), colored AS (
	SELECT ST_ColorMap(rast, 1,
		E'20 120 130 140 255\n 0  80  90 100 255'
	) AS rast
	FROM src
), shaded AS (
	SELECT ST_AddBand(NULL::raster, (
		SELECT array_agg(
			ST_SetBandNoDataValue(ST_MapAlgebra(
				ST_Band(c.rast, ch.b), 1, h.rast, 1,
				format('GREATEST(1, LEAST(255, round([rast1] * (%s + %s * ([rast2] / 255.0)))))', ch.a, ch.s),
				'8BUI', 'FIRST', NULL,
				format('GREATEST(1, LEAST(255, round([rast1] * %s)))', ch.fb)
			), NULL)
			ORDER BY ch.b
		)
		FROM (VALUES (1, 0.24, 0.92, 0.88), (2, 0.34, 0.82, 0.90), (3, 0.46, 0.68, 0.92)) AS ch(b, a, s, fb)
	) || ST_Band(c.rast, 4), 1) AS rast
	FROM colored c
	CROSS JOIN hs h
), lit AS (
	SELECT ST_MapAlgebra(
		d.rast, 1, h.rast, 1,
		'GREATEST(1, LEAST(254, round(24.0 + [rast1] * 1.45 + ([rast2] - 135.0) * 0.65)))',
		'8BUI', 'FIRST', NULL, 'GREATEST(1, LEAST(254, round(24.0 + [rast1] * 1.45 + 29.25)))'
	) AS rast
	FROM src d CROSS JOIN hs h
), lit_rgba AS (
	SELECT ST_ColorMap(rast, 1,
		E'255 252 248 240 255\n  1  36  46  64 255'
	) AS rast
	FROM lit
)
SELECT 'hole_and_fallback_rgba',
	ST_NumBands(s.rast),
	ST_DumpValues(s.rast, 1),
	ST_DumpValues(s.rast, 2),
	ST_DumpValues(s.rast, 3),
	ST_DumpValues(s.rast, 4),
	ST_BandNoDataValue(l.rast, 1),
	ST_Count(l.rast, 1),
	ST_DumpValues(l.rast, 1),
	ST_DumpValues(lr.rast, 1),
	ST_DumpValues(lr.rast, 2),
	ST_DumpValues(lr.rast, 3),
	ST_DumpValues(lr.rast, 4)
FROM shaded s
CROSS JOIN lit l
CROSS JOIN lit_rgba lr;

-- PR !1534: Verify exact ST_Reclass classification interval boundaries used by
-- the Batumi elevation zones and Minsk elevated-feature mask manual examples.
SELECT 'reclass_boundaries',
	ST_DumpValues(
		ST_Reclass(
			pg_temp.strip(ARRAY[-32768, -4000, -201, -200, -1, 0, 399, 400, 1499, 1500, 4000]::float8[], 0, -32768, '16BSI'),
			1,
			'[-4000--200):1, [-200-0):2, [0-400):3, [400-1500):4, [1500-4000]:5',
			'8BUI', 0
		),
		1
	) AS batumi_zones,
	ST_DumpValues(
		ST_Reclass(
			pg_temp.strip(ARRAY[-32768, 0, 9, 10, 200]::float8[], 0, -32768, '16BSI'),
			1,
			'[0-10):0, [10-200]:255',
			'8BUI', 1
		),
		1
	) AS minsk_mask;

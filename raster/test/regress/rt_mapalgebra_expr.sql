SET client_min_messages TO warning;

CREATE OR REPLACE FUNCTION ST_TestRaster(ulx float8, uly float8, val float8)
    RETURNS raster AS
    $$
    DECLARE
    BEGIN
        RETURN ST_AddBand(ST_MakeEmptyRaster(10, 10, ulx, uly, 1, 1, 0, 0, 0), '32BF', val, -1);
    END;
    $$
    LANGUAGE 'plpgsql';

CREATE OR REPLACE FUNCTION raster_plus_twenty(pixel FLOAT, VARIADIC args TEXT[])
    RETURNS FLOAT AS
    $$
    BEGIN
        IF pixel IS NULL THEN
            RAISE NOTICE 'Pixel value is null.';
        END IF;
        RETURN pixel + 20;
    END;
    $$
    LANGUAGE 'plpgsql' IMMUTABLE;

CREATE OR REPLACE FUNCTION raster_plus_arg1(pixel FLOAT, VARIADIC args TEXT[])
    RETURNS FLOAT AS
    $$
    DECLARE
        x float := 0;
    BEGIN
        IF NOT args[1] IS NULL THEN
            x := args[1]::float;
        END IF;
        RETURN pixel + x;
    END;
    $$
    LANGUAGE 'plpgsql' IMMUTABLE;

CREATE OR REPLACE FUNCTION raster_polynomial(pixel FLOAT, VARIADIC args TEXT[])
    RETURNS FLOAT AS
    $$
    DECLARE
        m float := 1;
        b float := 0;
    BEGIN
        IF NOT args[1] is NULL THEN
            m := args[1]::float;
        END IF;
        IF NOT args[2] is NULL THEN
            b := args[2]::float;
        END IF;
        RETURN m * pixel + b;
    END;
    $$
    LANGUAGE 'plpgsql' IMMUTABLE;

 CREATE OR REPLACE FUNCTION raster_nullage(pixel FLOAT, VARIADIC args TEXT[])
    RETURNS FLOAT AS
    $$
    BEGIN
        RETURN NULL;
    END;
    $$
    LANGUAGE 'plpgsql' IMMUTABLE;

 CREATE OR REPLACE FUNCTION raster_x_plus_arg(pixel FLOAT, pos INT[], VARIADIC args TEXT[])
    RETURNS FLOAT AS
    $$
    DECLARE
        x float := 0;
    BEGIN
        IF NOT args[1] IS NULL THEN
            x := args[1]::float;
        END IF;
        RETURN pixel + pos[1] + x;
    END;
    $$
    LANGUAGE 'plpgsql' IMMUTABLE;

 CREATE OR REPLACE FUNCTION raster_y_plus_arg(pixel FLOAT, pos INT[], VARIADIC args TEXT[])
    RETURNS FLOAT AS
    $$
    DECLARE
        x float := 0;
    BEGIN
        IF NOT args[1] IS NULL THEN
            x := args[1]::float;
        END IF;
        RETURN pixel + pos[2] + x;
    END;
    $$
    LANGUAGE 'plpgsql' IMMUTABLE;

-- Test NULL raster
SELECT ST_MapAlgebra(NULL, 1, NULL, '[rast] + 20', 2) IS NULL FROM ST_TestRaster(0, 0, -1) rast;

-- Test empty raster
SELECT 'T1', ST_IsEmpty(ST_MapAlgebra(ST_MakeEmptyRaster(0, 10, 0, 0, 1, 1, 1, 1, 0), 1, NULL, '[rast] + 20', 2));

-- Test hasnoband raster
SELECT 'T2', ST_HasNoBand(ST_MapAlgebra(ST_MakeEmptyRaster(10, 10, 0, 0, 1, 1, 1, 1, 0), 1, NULL, '[rast] + 20', 2));

-- Test hasnodata value
SELECT 'T3', ST_Value(rast, 1, 1), ST_Value(ST_MapAlgebra(ST_SetBandNoDataValue(rast, NULL), 1, NULL, '[rast] + 20', 2), 1, 1) FROM ST_TestRaster(0, 0, -1) rast;

-- Test nodata value
SELECT 'T4', ST_Value(rast, 1, 1), ST_Value(ST_MapAlgebra(rast, 1, NULL, '[rast] + 20', 2), 1, 1) FROM ST_TestRaster(0, 0, -1) rast;

-- Test 'rast' expression
SELECT 'T5', ST_Value(rast, 1, 1), ST_Value(ST_MapAlgebra(rast, 1, NULL, '[rast]', 2), 1, 1) FROM ST_TestRaster(0, 0, -1) rast;
SELECT 'T6', ST_Value(rast, 1, 1), ST_Value(ST_MapAlgebra(ST_SetBandNoDataValue(rast, NULL), 1, NULL, '[rast]'), 1, 1) FROM ST_TestRaster(0, 0, -1) rast;

-- Test pixeltype
SELECT 'T7', ST_Value(rast, 1, 1), ST_Value(ST_MapAlgebra(rast, 1, '4BUI', '[rast] + 20', 2), 1, 1) FROM ST_TestRaster(0, 0, 100) rast;
SELECT 'T8', ST_Value(rast, 1, 1), ST_Value(ST_MapAlgebra(rast, 1, '4BUId', '[rast] + 20', 2), 1, 1) FROM ST_TestRaster(0, 0, 100) rast;
SELECT 'T9', ST_Value(rast, 1, 1), ST_Value(ST_MapAlgebra(rast, 1, '2BUI', '[rast] + 20', 2), 1, 1) FROM ST_TestRaster(0, 0, 101) rast;

-- Test '[rast.x]', '[rast.y]' and '[rast.val]' substitutions expression
SELECT 'T10.'||x||'.'||y, ST_Value(rast, x, y),
  ST_Value(ST_MapAlgebra(rast, 1, NULL, 'ceil([rast]*[rast.x]/[rast.y]+[rast.val])'), x, y)
FROM ST_TestRaster(0, 0, 10) rast,
     generate_series(6, 8) as x,
     generate_series(2, 4) as y
ORDER BY x, y;

-- Test divide by zero; blows up the whole query, not just the SPI
SELECT ST_Value(rast, 1, 1),
    ST_Value(ST_MapAlgebra(rast, 1, NULL, '[rast]/0'), 1, 1)
FROM ST_TestRaster(0, 0, 10) rast;

-- Test being cheeky with rast2 in a single-rast invocation
SELECT ST_Value(rast, 1, 1),
    ST_Value(ST_MapAlgebra(rast, 1, NULL, '[rast2.val]+1'), 1, 1)
FROM ST_TestRaster(0, 0, 10) rast;

-- Test evaluations to null (see #1523)
WITH op AS ( select rast AS rin,
  ST_MapAlgebra(rast, 1, NULL, 'SELECT g from (SELECT NULL::double precision as g) as foo', 2)
  AS rout FROM ST_TestRaster(0, 0, 10) rast )
SELECT 'T11.1', ST_Value(rin, 1, 1), ST_Value(rout, 1, 1) FROM op;
WITH op AS ( select rast AS rin,
  ST_MapAlgebra(rast, 1, NULL, 'SELECT g from (select [rast],NULL::double precision as g) as foo', 2)
  AS rout FROM ST_TestRaster(0, 0, 10) rast )
SELECT 'T11.2', ST_Value(rin, 1, 1), ST_Value(rout, 1, 1) FROM op;

-- Test pracine's new bug #1638
SELECT 'T12',
  ST_Value(rast, 1, 2) = 1,
  ST_Value(rast, 2, 1) = 2,
  ST_Value(rast, 4, 3) = 4,
  ST_Value(rast, 3, 4) = 3
  FROM ST_MapAlgebra(
    ST_AddBand(
      ST_MakeEmptyRaster(10, 10, 0, 0, 0.001, 0.001, 0, 0, 4269),
      '8BUI'::text,
      1,
      0
    ),
    '32BUI',
    '[rast.x]'
  ) AS rast;

-- Test read-only expression (prepared plan path via [rast.val])
CREATE TABLE _rast_dml_guard (id int);
SELECT 'T13', ST_MapAlgebraExpr(
    ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, 1, 0, 0, 0), '8BUI'::text, 1, 0),
    1, '8BUI'::text,
    '[rast.val])::double precision; INSERT INTO _rast_dml_guard VALUES(1); SELECT (1'::text,
    NULL::double precision
) IS NULL;
DROP TABLE _rast_dml_guard;

-- Test read-only expression blocks COPY TO PROGRAM (constant expression path)
SELECT 'T14', ST_MapAlgebraExpr(
    ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, 1, 0, 0, 0), '8BUI'::text, 1, 0),
    1, '8BUI'::text,
    '1)::double precision; COPY (SELECT 1) TO PROGRAM ''touch /tmp/pwned''--'::text,
    NULL::double precision
) IS NULL;

-- Parameterized queries do not prevent injection; expression is concatenated inside SPI_execute.
CREATE TABLE _rast_drop_guard (id int);
PREPARE _rast_safe_query(raster, int, text, text, float8) AS
    SELECT ST_MapAlgebraExpr($1, $2, $3, $4, $5);
EXECUTE _rast_safe_query(
    ST_AddBand(ST_MakeEmptyRaster(1,1,0,0,1,1,0,0,0), '8BUI'::text, 1, 0),
    1, '8BUI',
    '1)::double precision FROM generate_series(1,1); DROP TABLE _rast_drop_guard; SELECT (1',
    NULL
);
DEALLOCATE _rast_safe_query;
-- Table must still exist after the blocked DROP
SELECT 'T15', COUNT(*) = 0 FROM _rast_drop_guard;
DROP TABLE _rast_drop_guard;

DROP FUNCTION ST_TestRaster(ulx float8, uly float8, val float8);
DROP FUNCTION raster_plus_twenty(pixel FLOAT, VARIADIC args TEXT[]);
DROP FUNCTION raster_plus_arg1(pixel FLOAT, VARIADIC args TEXT[]);
DROP FUNCTION raster_polynomial(pixel FLOAT, VARIADIC args TEXT[]);
DROP FUNCTION raster_nullage(pixel FLOAT, VARIADIC args TEXT[]);
DROP FUNCTION raster_x_plus_arg(pixel FLOAT, pos INT[], VARIADIC args TEXT[]);
DROP FUNCTION raster_y_plus_arg(pixel FLOAT, pos INT[], VARIADIC args TEXT[]);

DROP TABLE IF EXISTS raster_mapalgebra;
CREATE TABLE raster_mapalgebra (
	rid integer,
	rast raster
);
DROP TABLE IF EXISTS raster_mapalgebra_out;
CREATE TABLE raster_mapalgebra_out (
	rid1 integer,
	rid2 integer,
	extent varchar,
	rast raster
);
CREATE OR REPLACE FUNCTION make_test_raster(
	rid integer,
	width integer DEFAULT 2,
	height integer DEFAULT 2,
	ul_x double precision DEFAULT 0,
	ul_y double precision DEFAULT 0,
	skew_x double precision DEFAULT 0,
	skew_y double precision DEFAULT 0,
	initvalue double precision DEFAULT 1,
	nodataval double precision DEFAULT 0
)
	RETURNS void
	AS $$
	DECLARE
		x int;
		y int;
		rast raster;
	BEGIN
		rast := ST_MakeEmptyRaster(width, height, ul_x, ul_y, 1, 1, skew_x, skew_y, 0);
		rast := ST_AddBand(rast, 1, '8BUI', initvalue, nodataval);

		INSERT INTO raster_mapalgebra VALUES (rid, rast);

		RETURN;
	END;
	$$ LANGUAGE 'plpgsql';
-- no skew
SELECT make_test_raster(0, 4, 4, -2, -2);
SELECT make_test_raster(1, 2, 2, 0, 0, 0, 0, 2);
SELECT make_test_raster(2, 2, 2, 1, -1, 0, 0, 3);
SELECT make_test_raster(3, 2, 2, 1, 1, 0, 0, 4);
SELECT make_test_raster(4, 2, 2, 2, 2, 0, 0, 5);

-- skew
SELECT make_test_raster(10, 4, 4, -2, -2, 1, -1);
SELECT make_test_raster(11, 2, 2, 0, 0, 1, -1, 2);
SELECT make_test_raster(12, 2, 2, 1, -1, 1, -1, 3);
SELECT make_test_raster(13, 2, 2, 1, 1, 1, -1, 4);
SELECT make_test_raster(14, 2, 2, 2, 2, 1, -1, 5);

DROP FUNCTION make_test_raster(integer, integer, integer, double precision, double precision, double precision, double precision, double precision, double precision);

-- INTERSECTION
INSERT INTO raster_mapalgebra_out
	(SELECT r1.rid, r2.rid, 'INTERSECTION', st_mapalgebra(
		r1.rast, r2.rast, '[rast1.val]', '32BF', 'INTERSECTION'
	)
	FROM raster_mapalgebra r1
	JOIN raster_mapalgebra r2
		ON r1.rid != r2.rid
	WHERE r1.rid = 0
		AND r2.rid BETWEEN 1 AND 9
	) UNION ALL (
	SELECT r1.rid, r2.rid, 'INTERSECTION', st_mapalgebra(
		r1.rast, r2.rast, '[rast1.val]', '32BF', 'INTERSECTION'
	)
	FROM raster_mapalgebra r1
	JOIN raster_mapalgebra r2
		ON r1.rid != r2.rid
	WHERE r1.rid = 10
		AND r2.rid BETWEEN 11 AND 19)
;

INSERT INTO raster_mapalgebra_out
	SELECT NULL AS rid, rid, 'INTERSECTION', st_mapalgebra(
		NULL::raster, rast, '[rast1.val]', '32BF', 'INTERSECTION'
	)
	FROM raster_mapalgebra
;

INSERT INTO raster_mapalgebra_out
	SELECT rid, NULL AS rid, 'INTERSECTION', st_mapalgebra(
		rast, NULL::raster, '[rast1.val]', '32BF', 'INTERSECTION'
	)
	FROM raster_mapalgebra
;

INSERT INTO raster_mapalgebra_out
	SELECT NULL AS rid, NULL AS rid, 'INTERSECTION', st_mapalgebra(
		NULL::raster, NULL::raster, '[rast1.val]', '32BF', 'INTERSECTION'
	)
;

-- UNION
INSERT INTO raster_mapalgebra_out
	(SELECT r1.rid, r2.rid, 'UNION', st_mapalgebra(
		r1.rast, r2.rast, '(([rast1.val] + [rast2.val])/2.)::numeric', '32BF', 'UNION', '[rast2.val]', '[rast1.val]', NULL
	)
	FROM raster_mapalgebra r1
	JOIN raster_mapalgebra r2
		ON r1.rid != r2.rid
	WHERE r1.rid = 0
		AND r2.rid BETWEEN 1 AND 9
	) UNION ALL (
	SELECT r1.rid, r2.rid, 'UNION', st_mapalgebra(
		r1.rast, r2.rast, '(([rast1.val] + [rast2.val])/2.)::numeric', '32BF', 'UNION', '[rast2.val]', '[rast1.val]', NULL
	)
	FROM raster_mapalgebra r1
	JOIN raster_mapalgebra r2
		ON r1.rid != r2.rid
	WHERE r1.rid = 10
		AND r2.rid BETWEEN 11 AND 19)
;

INSERT INTO raster_mapalgebra_out
	(SELECT r1.rid, r2.rid, 'UNION', st_mapalgebra(
		r1.rast, r2.rast, '(([rast1.val] + [rast2.val])/2.)::numeric', '32BF', 'UNION', '100', '200', NULL
	)
	FROM raster_mapalgebra r1
	JOIN raster_mapalgebra r2
		ON r1.rid != r2.rid
	WHERE r1.rid = 0
		AND r2.rid BETWEEN 1 AND 9
	) UNION ALL (
	SELECT r1.rid, r2.rid, 'UNION', st_mapalgebra(
		r1.rast, r2.rast, '(([rast1.val] + [rast2.val])/2.)::numeric', '32BF', 'UNION', '100', '200', NULL
	)
	FROM raster_mapalgebra r1
	JOIN raster_mapalgebra r2
		ON r1.rid != r2.rid
	WHERE r1.rid = 10
		AND r2.rid BETWEEN 11 AND 19)
;

INSERT INTO raster_mapalgebra_out
	SELECT NULL AS rid, rid, 'UNION', st_mapalgebra(
		NULL::raster, rast, '(([rast1.val] + [rast2.val])/2.)::numeric', '32BF', 'UNION', '[rast2.val]', '[rast1.val]', NULL
	)
	FROM raster_mapalgebra
;

INSERT INTO raster_mapalgebra_out
	SELECT rid, NULL AS rid, 'UNION', st_mapalgebra(
		rast, NULL::raster, '(([rast1.val] + [rast2.val])/2.)::numeric', '32BF', 'UNION', '[rast2.val]', '[rast1.val]', NULL
	)
	FROM raster_mapalgebra
;

INSERT INTO raster_mapalgebra_out
	SELECT NULL AS rid, NULL AS rid, 'UNION', st_mapalgebra(
		NULL::raster, NULL::raster, '(([rast1.val] + [rast2.val])/2.)::numeric', '32BF', 'UNION', '[rast2.val]', '[rast1.val]', NULL
	)
;

-- FIRST
INSERT INTO raster_mapalgebra_out
	(SELECT r1.rid, r2.rid, 'FIRST', st_mapalgebra(
		r1.rast, r2.rast, 'CASE WHEN [rast2.val] IS NOT NULL THEN NULL ELSE [rast1.val] END', '32BF', 'FIRST', NULL, '[rast1.val]', NULL
	)
	FROM raster_mapalgebra r1
	JOIN raster_mapalgebra r2
		ON r1.rid != r2.rid
	WHERE r1.rid = 0
		AND r2.rid BETWEEN 1 AND 9
	) UNION ALL (
	SELECT r1.rid, r2.rid, 'FIRST', st_mapalgebra(
		r1.rast, r2.rast, 'CASE WHEN [rast2.val] IS NOT NULL THEN NULL ELSE [rast1.val] END', '32BF', 'FIRST', NULL, '[rast1.val]', NULL
	)
	FROM raster_mapalgebra r1
	JOIN raster_mapalgebra r2
		ON r1.rid != r2.rid
	WHERE r1.rid = 10
		AND r2.rid BETWEEN 11 AND 19)
;

INSERT INTO raster_mapalgebra_out
	SELECT NULL AS rid, rid, 'FIRST', st_mapalgebra(
		NULL::raster, rast, 'CASE WHEN [rast1.val] IS NOT NULL THEN NULL ELSE [rast2.val] END', '32BF', 'FIRST', '[rast2.val]', NULL, NULL
	)
	FROM raster_mapalgebra
;

INSERT INTO raster_mapalgebra_out
	SELECT rid, NULL AS rid, 'FIRST', st_mapalgebra(
		rast, NULL::raster, 'CASE WHEN [rast2.val] IS NOT NULL THEN NULL ELSE [rast1.val] END', '32BF', 'FIRST', NULL, '[rast1.val]', NULL
	)
	FROM raster_mapalgebra
;

INSERT INTO raster_mapalgebra_out
	SELECT NULL AS rid, NULL AS rid, 'FIRST', st_mapalgebra(
		NULL::raster, NULL::raster, 'CASE WHEN [rast2.val] IS NOT NULL THEN NULL ELSE [rast1.val] END', '32BF', 'FIRST', NULL, '[rast1.val]', NULL
	)
;

-- SECOND
INSERT INTO raster_mapalgebra_out
	(SELECT r1.rid, r2.rid, 'SECOND', st_mapalgebra(
		r1.rast, r2.rast, 'CASE WHEN [rast1.val] IS NOT NULL THEN NULL ELSE [rast2.val] END', '32BF', 'SECOND', '[rast2.val]', NULL, NULL
	)
	FROM raster_mapalgebra r1
	JOIN raster_mapalgebra r2
		ON r1.rid != r2.rid
	WHERE r1.rid = 0
		AND r2.rid BETWEEN 1 AND 9
	) UNION ALL (
	SELECT r1.rid, r2.rid, 'SECOND', st_mapalgebra(
		r1.rast, r2.rast, 'CASE WHEN [rast1.val] IS NOT NULL THEN NULL ELSE [rast2.val] END', '32BF', 'SECOND', '[rast2.val]', NULL, NULL
	)
	FROM raster_mapalgebra r1
	JOIN raster_mapalgebra r2
		ON r1.rid != r2.rid
	WHERE r1.rid = 10
		AND r2.rid BETWEEN 11 AND 19)
;

INSERT INTO raster_mapalgebra_out
	SELECT NULL AS rid, rid, 'SECOND', st_mapalgebra(
		NULL::raster, rast, 'CASE WHEN [rast1.val] IS NOT NULL THEN NULL ELSE [rast2.val] END', '32BF', 'SECOND', '[rast2.val]', NULL, NULL
	)
	FROM raster_mapalgebra
;

INSERT INTO raster_mapalgebra_out
	SELECT rid, NULL AS rid, 'SECOND', st_mapalgebra(
		rast, NULL::raster, 'CASE WHEN [rast1.val] IS NOT NULL THEN NULL ELSE [rast2.val] END', '32BF', 'SECOND', '[rast2.val]', NULL, NULL
	)
	FROM raster_mapalgebra
;

INSERT INTO raster_mapalgebra_out
	SELECT NULL AS rid, NULL AS rid, 'SECOND', st_mapalgebra(
		NULL::raster, NULL::raster, 'CASE WHEN [rast1.val] IS NOT NULL THEN NULL ELSE [rast2.val] END', '32BF', 'SECOND', '[rast2.val]', NULL, NULL
	)
;

-- output
SELECT
	rid1,
	rid2,
	extent,
	round(upperleftx::numeric, 3) AS upperleftx,
	round(upperlefty::numeric, 3) AS upperlefty,
	width,
	height,
	round(scalex::numeric, 3) AS scalex,
	round(scaley::numeric, 3) AS scaley,
	round(skewx::numeric, 3) AS skewx,
	round(skewy::numeric, 3) AS skewy,
	srid,
	numbands,
	pixeltype,
	round(nodatavalue::numeric, 3) AS nodatavalue,
	round(firstvalue::numeric, 3) AS firstvalue,
	round(lastvalue::numeric, 3) AS lastvalue
FROM (
	SELECT
		rid1,
		rid2,
		extent,
		md.*,
		bmd.*,
		ST_Value(rast, 1, 1, 1) AS firstvalue,
		ST_Value(rast, 1, ST_Width(rast), ST_Height(rast)) AS lastvalue
	FROM raster_mapalgebra_out
		LEFT JOIN LATERAL ST_Metadata(rast) AS md ON true
		LEFT JOIN LATERAL ST_BandMetadata(rast, 1) AS bmd ON true
) AS r;

DROP TABLE IF EXISTS raster_mapalgebra;
DROP TABLE IF EXISTS raster_mapalgebra_out;

WITH inputs AS (
    SELECT ST_AddBand(ST_MakeEmptyRaster(2, 2, 10, 20, 1, -1, 0, 0, 4326),
                      1, '8BUI', 0, NULL) AS no_nodata,
           ST_AddBand(ST_MakeEmptyRaster(2, 2, 10, 20, 1, -1, 0, 0, 4326),
                      1, '8BUI', 10, 255) AS normal,
           ST_MakeEmptyRaster(0, 2, 10, 20, 1, -1, 0, 0, 4326) AS empty
), cases AS (
    SELECT 'minimum-valid-pixel' AS label, no_nodata AS rast, 1 AS band,
           '[rast.val]+1' AS expr FROM inputs
    UNION ALL SELECT 'rast1-alias', normal, 1, '[rast1.val]+1' FROM inputs
    UNION ALL SELECT 'missing-band', normal, 2, '[rast.val]+1' FROM inputs
    UNION ALL SELECT 'empty-raster', empty, 1, '[rast.val]+1' FROM inputs
)
SELECT label, ST_Width(result), ST_Height(result), ST_SRID(result),
       CASE WHEN ST_NumBands(result) > 0 THEN ST_BandNoDataValue(result, 1) END AS nodata,
       CASE WHEN ST_NumBands(result) > 0 THEN ST_Value(result, 1, 1, 1) END AS pixel
FROM cases
CROSS JOIN LATERAL (SELECT ST_MapAlgebra(rast, band, '8BUI', expr, 99) AS result OFFSET 0) AS mapped
ORDER BY label;

SELECT ST_MapAlgebra(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI'), 0, '8BUI', '[rast.val]+1');
SELECT ST_MapAlgebra(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI'), 1, '32bf', '[rast.val]+1');

-- Preserve the ordinary expression-overload equivalence check.
WITH rast AS (
    SELECT ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0),
                      1, '32BF', 10, -999) AS rast
)
SELECT ST_AsBinary(ST_MapAlgebra(rast, 1, '32BF', '[rast.val] / 10.0', -999)) =
       ST_AsBinary(ST_MapAlgebraExpr(rast, 1, '32BF', '[rast.val] / 10.0', -999))
FROM rast;

-- Trac #2133: chunked (>256px) 1-raster and 2-raster parity, NaN/NODATA/clamping, and subxact error recovery
WITH inputs AS (
    SELECT
        ST_SetValues(
            ST_AddBand(ST_MakeEmptyRaster(300, 3, 0, 0, 1, -1, 0, 0, 0), 1, '16BSI', 0, -32768),
            1, 1, 1,
            ARRAY(SELECT ARRAY(SELECT CASE WHEN (x + y) % 17 = 0 THEN -32768 ELSE x - 50 END FROM generate_series(1, 300) x) FROM generate_series(1, 3) y)
        ) AS r1,
        ST_SetValues(
            ST_AddBand(ST_MakeEmptyRaster(270, 3, 10, 0, 1, -1, 0, 0, 0), 1, '16BSI', 0, -32768),
            1, 1, 1,
            ARRAY(SELECT ARRAY(SELECT CASE WHEN (x + y) % 13 = 0 THEN -32768 ELSE y * 10 END FROM generate_series(1, 270) x) FROM generate_series(1, 3) y)
        ) AS r2,
        ST_SetValues(
            ST_AddBand(ST_MakeEmptyRaster(4, 2, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 1.0, -999),
            1, 1, 1,
            ARRAY[[0.0, -0.0, -999.0, 1e10],
                  ['NaN'::float8, 'Infinity'::float8, '-Infinity'::float8, -3.25]]::double precision[][]
        ) AS rnan
)
SELECT 'trac2133-chunk1-div10',
       ST_AsBinary(ST_MapAlgebra(r1, 1, '32BF', '[rast.val]/10.0', -999)) =
       ST_AsBinary(ST_MapAlgebraExpr(r1, 1, '32BF', '[rast.val]/10.0', -999)),
       round(ST_Value(ST_MapAlgebra(r1, 1, '32BF', '[rast.val]/10.0', -999), 1, 257, 2)::numeric, 2)
FROM inputs
UNION ALL
SELECT 'trac2133-chunk1-coords',
       ST_AsBinary(ST_MapAlgebra(r1, 1, '32BF', '-([rast.val] + [rast.x] - [rast.y]) * 0.5 + abs([rast.val])', -999)) =
       ST_AsBinary(ST_MapAlgebraExpr(r1, 1, '32BF', '-([rast.val] + [rast.x] - [rast.y]) * 0.5 + abs([rast.val])', -999)),
       round(ST_Value(ST_MapAlgebra(r1, 1, '32BF', '-([rast.val] + [rast.x] - [rast.y]) * 0.5 + abs([rast.val])', -999), 1, 260, 2)::numeric, 2)
FROM inputs
UNION ALL
SELECT 'trac2133-chunk2-union',
       ST_AsBinary(ST_MapAlgebra(r1, 1, r2, 1, '([rast1.val] + [rast2.val]) / 2.0', '32BF', 'UNION', '[rast2.val]', '[rast1.val]', -999.0)) =
       ST_AsBinary(ST_MapAlgebraExpr(r1, 1, r2, 1, '([rast1.val] + [rast2.val]) / 2.0', '32BF', 'UNION', '[rast2.val]', '[rast1.val]', -999.0)),
       round(ST_Value(ST_MapAlgebra(r1, 1, r2, 1, '([rast1.val] + [rast2.val]) / 2.0', '32BF', 'UNION', '[rast2.val]', '[rast1.val]', -999.0), 1, 260, 2)::numeric, 2)
FROM inputs
UNION ALL
SELECT 'trac2133-nan-8bui',
       ST_AsBinary(ST_MapAlgebra(rnan, 1, '8BUI', '[rast.val] * 2 + 1', 0)) =
       ST_AsBinary(ST_MapAlgebraExpr(rnan, 1, '8BUI', '[rast.val] * 2 + 1', 0)),
       ST_Value(ST_MapAlgebra(rnan, 1, '8BUI', '[rast.val] * 2 + 1', 0), 1, 1, 2)
FROM inputs
UNION ALL
SELECT 'trac2133-nan-64bf',
       ST_AsBinary(ST_MapAlgebra(rnan, 1, '64BF', '[rast.val] / 2.0', -999)) =
       ST_AsBinary(ST_MapAlgebraExpr(rnan, 1, '64BF', '[rast.val] / 2.0', -999)),
       ST_Value(ST_MapAlgebra(rnan, 1, '64BF', '[rast.val] / 2.0', -999), 1, 4, 2)
FROM inputs
ORDER BY 1;

-- Caught arithmetic errors in subtransactions leave no leaked state.
CREATE TEMP TABLE _trac2133_err (id serial, msg text);
DO $$
DECLARE
    r64 raster := ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '64BF', 10, -999), 1, 2, 2, 1e-300);
    r_big raster := ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '64BF', 1e300, -999);
    out raster;
BEGIN
    BEGIN
        out := ST_MapAlgebra(r64, 1, '64BF', '[rast] / 0', -999);
        RAISE EXCEPTION 'expected division_by_zero';
    EXCEPTION WHEN division_by_zero THEN
        INSERT INTO _trac2133_err(msg) VALUES ('trac2133-div0-caught');
    END;
    BEGIN
        out := ST_MapAlgebra(r_big, 1, '64BF', '[rast] * 1e20', -999);
        RAISE EXCEPTION 'expected overflow';
    EXCEPTION WHEN numeric_value_out_of_range THEN
        INSERT INTO _trac2133_err(msg) VALUES ('trac2133-overflow-caught');
    END;
    BEGIN
        out := ST_MapAlgebra(r64, 1, '64BF', '[rast] * 1e-30', -999);
        RAISE EXCEPTION 'expected underflow';
    EXCEPTION WHEN numeric_value_out_of_range THEN
        INSERT INTO _trac2133_err(msg) VALUES ('trac2133-underflow-caught');
    END;
    out := ST_MapAlgebra(r64, 1, '64BF', '[rast] / 2.0', -999);
    IF ST_Value(out, 1, 1) <> 5.0 THEN
        RAISE EXCEPTION 'unexpected value after recovery: %', ST_Value(out, 1, 1);
    END IF;
    INSERT INTO _trac2133_err(msg) VALUES ('trac2133-recovered-ok');
END $$;
SELECT msg FROM _trac2133_err ORDER BY id;
DROP TABLE _trac2133_err;

-- Bound expression parameters ([p.<field>]) on 1- and 2-raster overloads
WITH src AS (
	SELECT
		ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 10, -999), 1, 2, 1, -999) AS r1,
		ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 100, -999), 1, 1, 1, -999) AS r2
)
SELECT 'params-1r-explicit',
	ST_DumpValues(ST_MapAlgebra(r1, 1, '32BF', '[rast] * [p.scale] + [P.Offset]', -999, w), 1)
FROM src
CROSS JOIN LATERAL (SELECT 2.5::float8 AS scale, 4.0::float8 AS offset, r1 AS unused_rast) w
UNION ALL
SELECT 'params-1r-default-named',
	ST_DumpValues(ST_MapAlgebra(r1, '32BF', '[rast] + [p.f2] + [p.f1] + [p.f2]', params => ROW(1.0::float8, 2.0::float8, 99.0::float8)), 1)
FROM src
UNION ALL
SELECT 'params-1r-spi-fallback',
	ST_DumpValues(ST_MapAlgebra(r1, 1, '32BF', '(SELECT [rast] + [p.f2])', -999, ROW(10.0::float8, 5.0::float8)), 1)
FROM src
UNION ALL
SELECT 'params-2r-explicit-nodataexpr',
	ST_DumpValues(
		ST_MapAlgebra(
			r1, 1, r2, 1,
			'[rast1] * [p.a] + [rast2] * [p.b]',
			'32BF', 'INTERSECTION',
			'[rast2] + [p.nd1]', '[rast1] + [p.nd2]',
			-999.0,
			w
		),
		1
	)
FROM src
CROSS JOIN LATERAL (SELECT 2.0::float8 AS a, 3.0::float8 AS b, 7.0::float8 AS nd1, 8.0::float8 AS nd2) w
UNION ALL
SELECT 'params-2r-default-named',
	ST_DumpValues(
		ST_MapAlgebra(
			r1, r2,
			'COALESCE([p.x], 5) + [rast1] + [rast2]',
			'32BF', 'UNION',
			'[rast2] + COALESCE([p.y], 1)', '[rast1] + COALESCE([p.x], 2)',
			-999.0,
			params => w
		),
		1
	)
FROM src
CROSS JOIN LATERAL (SELECT NULL::float8 AS x, 10.0::float8 AS y) w
UNION ALL
SELECT 'params-mixed-types-and-array',
	ST_DumpValues(
		ST_MapAlgebra(
			r1, 1, '32BF',
			'CASE WHEN [p.flag] AND [p.z] IS NULL THEN [rast] * [p.num] + [p.i] + [p.arr][2] + length([p.txt]) ELSE 0 END',
			-999,
			w
		),
		1
	)
FROM src
CROSS JOIN LATERAL (
	SELECT
		3::int4 AS i,
		2.5::numeric AS num,
		true AS flag,
		'abc'::text AS txt,
		ARRAY[10.0, 7.0]::float8[] AS arr,
		NULL::float8 AS z,
		r1 AS unused_rast
) w
UNION ALL
SELECT 'params-mixedcase-quoted',
	ST_DumpValues(
		ST_MapAlgebra(
			r1, 1, '32BF',
			'[rast] * [p."MixedCase"] + [p."a""b"]',
			-999,
			q
		),
		1
	)
FROM src
CROSS JOIN LATERAL (SELECT 3.0::float8 AS "MixedCase", 5.0::float8 AS "a""b") q
UNION ALL
SELECT 'params-sunposition',
	ST_DumpValues(
		ST_MapAlgebra(
			r1, 1, '32BF',
			'CASE WHEN abs([p.altitude] - [p.ref_alt]) < 1e-6 AND abs([p.azimuth] - [p.ref_az]) < 1e-6 THEN [rast] + 1 ELSE -1 END',
			-999,
			w
		),
		1
	)
FROM src
CROSS JOIN LATERAL ST_SunPosition(ST_SetSRID(r1, 4326), '2026-06-21T12:00:00Z'::timestamptz) s
CROSS JOIN LATERAL (SELECT s.altitude, s.azimuth, s.altitude AS ref_alt, s.azimuth AS ref_az) w
UNION ALL
SELECT 'params-token-scanner',
	ST_DumpValues(
		ST_MapAlgebra(
			ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 1, -999),
			1, '32BF',
			$expr$length('[p.missing]') + length('it''s [p.missing]') + length(E'it\'s [p.missing]') + length($$[p.missing]$$) + length($tag$[p.missing]$tag$) + (SELECT [p.x] AS "col [p.missing]") /* [p.missing] /* nested [p.missing] */ */ + [rast] -- [p.missing]$expr$,
			-999,
			w
		),
		1
	)
FROM src
CROSS JOIN LATERAL (SELECT 10.0::float8 AS x) w
UNION ALL
SELECT 'params-token-newline-continue',
	ST_DumpValues(
		ST_MapAlgebra(
			ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 1, -999),
			1, '32BF',
			$expr$[p.x] + length(E'a'
'b\'[p.missing]') + length(E'c' -- [p.missing]
'd\'[p.missing]')$expr$,
			-999,
			w
		),
		1
	)
FROM src
CROSS JOIN LATERAL (SELECT 10.0::float8 AS x) w
UNION ALL
SELECT 'params-token-cr-comment',
	ST_DumpValues(
		ST_MapAlgebra(
			ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 1, -999),
			1, '32BF',
			format($expr$[rast] -- [p.missing]%s + [p.x]$expr$, chr(13)),
			-999,
			w
		),
		1
	)
FROM src
CROSS JOIN LATERAL (SELECT 10.0::float8 AS x) w
UNION ALL
SELECT 'params-token-ident-dollar',
	ST_DumpValues(
		ST_MapAlgebra(
			ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 1, -999),
			1, '32BF',
			$expr$(SELECT foo$tag$ + [p.x] FROM (VALUES (5.0)) AS t(foo$tag$))$expr$,
			-999,
			w
		),
		1
	)
FROM src
CROSS JOIN LATERAL (SELECT 10.0::float8 AS x) w
UNION ALL
SELECT 'params-array-subscript-p',
	ST_DumpValues(
		ST_MapAlgebra(
			r1, 1, '32BF',
			'(SELECT a[p.i] + a [p.i] + a/*comment*/[p.i] + (a) [p.i] + [p.x] + [rast] FROM (VALUES (ARRAY[7,9], 2)) AS p(a, i)) + (SELECT (ARRAY[p.i, 8])[1] FROM (VALUES (7)) AS p(i)) + (SELECT p.time[p.i] FROM (VALUES (ARRAY[7,9], 2)) AS p("time", i))',
			-999,
			w
		),
		1
	)
FROM src
CROSS JOIN LATERAL (SELECT 1.0::float8 AS x) w
UNION ALL
SELECT 'params-keywords-and-comments',
	ST_DumpValues(
		ST_MapAlgebra(
			r1, 1, r1, 1,
			$expr$/* [p.x] */ [p.a] + (CASE WHEN [rast1] > 0 THEN [p.a] ELSE [p.b] END) + (CASE WHEN [rast1] BETWEEN [p.lo] AND [p.hi] THEN 1 ELSE 0 END) + ([rast1] > 0 AND [p.a] > 0)::int + (ARRAY[[p.a], [p.b]])[2]$expr$,
			'32BF', 'INTERSECTION',
			NULL, NULL, -999,
			w
		),
		1
	)
FROM src
CROSS JOIN LATERAL (SELECT 3.0::float8 AS a, 5.0::float8 AS b, 1.0::float8 AS lo, 20.0::float8 AS hi) w
UNION ALL
SELECT 'params-toasted-record',
	ST_DumpValues(
		ST_MapAlgebra(
			r1, 1, '32BF',
			'length([p.big]) + [rast]',
			-999,
			w
		),
		1
	)
FROM src
CROSS JOIN LATERAL (SELECT repeat('a', 10000) AS big) w
ORDER BY 1;

-- Early returns for NULL / empty rasters preserved even with [p.x]
SELECT 'params-early-null',
	ST_MapAlgebra(NULL::raster, 1, '32BF', '[rast] + [p.x]', NULL, ROW(1.0::float8)) IS NULL,
	ST_IsEmpty(ST_MapAlgebra(ST_MakeEmptyRaster(0, 0, 0, 0, 1), 1, '32BF', '[rast] + [p.x]', NULL, ROW(1.0::float8)));

-- Callback 6-arg call with ::regprocedure and NULL customextent
CREATE FUNCTION pg_temp.cb_6arg_test(value float8[][][], pos int[][], VARIADIC userargs text[])
RETURNS float8 LANGUAGE sql IMMUTABLE AS $$ SELECT value[1][1][1] + 1 $$;
SELECT 'callback-6arg-null-customextent',
	ST_Value(
		ST_MapAlgebra(
			ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', 41, -999),
			1,
			'pg_temp.cb_6arg_test(float8[],int[],text[])'::regprocedure,
			'32BF'::text,
			'FIRST',
			NULL
		),
		1, 1, 1
	);

-- Error cases for bound parameters
SELECT ST_MapAlgebra(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '32BF', 5), 1, '32BF', '[rast] + [p.x]');
SELECT ST_MapAlgebra(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '32BF', 5), 1, '32BF', '[rast] + [p.missing]', NULL, w)
FROM (SELECT 1.0::float8 AS x) w;
SELECT ST_MapAlgebra(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '32BF', 5), 1, '32BF', '[rast] + [p.a]', NULL, dup)
FROM (SELECT 1.0::float8 AS a, 2.0::float8 AS a) dup;
SELECT ST_MapAlgebra(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '32BF', 5), 1, '32BF', '[rast] + [p.f1]', NULL, ROW(NULL));
SELECT ST_MapAlgebra(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '32BF', 5), 1, '32BF', '[rast] + [p.]', NULL, ROW(1.0::float8));
SELECT ST_MapAlgebra(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '32BF', 5), 1, '32BF', '[rast] + [p.1]', NULL, ROW(1.0::float8));
SELECT ST_MapAlgebra(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '32BF', 5), 1, '32BF', '[rast] + [p.""]', NULL, ROW(1.0::float8));
SELECT ST_MapAlgebra(
	ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '32BF', 5), 1,
	ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '32BF', 6), 1,
	'[rast1] + [p.f1]', '32BF', 'INTERSECTION', '[p.missing]', NULL, NULL, ROW(1.0::float8)
);
SELECT ST_MapAlgebra(
	ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '32BF', 5), 1,
	ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '32BF', 6), 1,
	'[rast1] + [p.f1]', '32BF', 'INTERSECTION', NULL, '[p.missing]', NULL, ROW(1.0::float8)
);
SELECT ST_MapAlgebra(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '32BF', 5), 1, '32BF', '[rast] + [p.f1]', NULL, ROW(NULL::float8));
SELECT ST_MapAlgebra(
	ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '32BF', 5), 0,
	ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), 1, '32BF', 6), 1,
	'[rast1]'
);

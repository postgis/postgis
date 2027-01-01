SELECT round(value::numeric, 3), count FROM ST_ValueCount(
	ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_AddBand(
					ST_MakeEmptyRaster(10, 10, 10, 10, 2, 2, 0, 0,0)
					, 1, '64BF', 0, 0
				)
				, 1, 1, 1, -10
			)
			, 1, 5, 4, 0
		)
		, 1, 5, 5, 3.14159
	)
, 1, TRUE, ARRAY[]::double precision[], 0);
SELECT round(value::numeric, 3), count FROM ST_ValueCount(
	ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_AddBand(
					ST_MakeEmptyRaster(10, 10, 10, 10, 2, 2, 0, 0,0)
					, 1, '64BF', 0, NULL
				)
				, 1, 1, 1, -10
			)
			, 1, 5, 4, 0
		)
		, 1, 5, 5, 3.14159
	)
, 1, TRUE, ARRAY[]::double precision[], 0);
SELECT round(value::numeric, 3), count FROM ST_ValueCount(
	ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_AddBand(
					ST_MakeEmptyRaster(10, 10, 10, 10, 2, 2, 0, 0,0)
					, 1, '64BF', 0, 0
				)
				, 1, 1, 1, -10
			)
			, 1, 5, 4, 0
		)
		, 1, 5, 5, 3.14159
	)
, 1, TRUE, NULL::double precision[], 0);
SELECT round(value::numeric, 3), count FROM ST_ValueCount(
	ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_AddBand(
					ST_MakeEmptyRaster(10, 10, 10, 10, 2, 2, 0, 0,0)
					, 1, '64BF', 0, 0
				)
				, 1, 1, 1, -10
			)
			, 1, 5, 4, 0
		)
		, 1, 5, 5, 3.14159
	)
, 1, FALSE, NULL::double precision[], 0);
SELECT round(value::numeric, 3), count FROM ST_ValueCount(
	ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_AddBand(
					ST_MakeEmptyRaster(10, 10, 10, 10, 2, 2, 0, 0,0)
					, 1, '64BF', 0, 0
				)
				, 1, 1, 1, -10
			)
			, 1, 5, 4, 0
		)
		, 1, 5, 5, 3.14159
	)
, 1, TRUE, NULL::double precision[], 0.1);
SELECT round(value::numeric, 3), count FROM ST_ValueCount(
	ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_AddBand(
					ST_MakeEmptyRaster(10, 10, 10, 10, 2, 2, 0, 0,0)
					, 1, '64BF', 0, 0
				)
				, 1, 1, 1, -10
			)
			, 1, 5, 4, 0
		)
		, 1, 5, 5, 3.14159
	)
, 1, ARRAY[3.1], 0.1);
SELECT round(value::numeric, 3), count FROM ST_ValueCount(
	ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_AddBand(
					ST_MakeEmptyRaster(10, 10, 10, 10, 2, 2, 0, 0,0)
					, 1, '64BF', 0, 0
				)
				, 1, 1, 1, -10
			)
			, 1, 5, 4, 0
		)
		, 1, 5, 5, 3.14159
	)
, 1, ARRAY[-10]);
SELECT round(value::numeric, 3), count FROM ST_ValueCount(
	ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_AddBand(
					ST_MakeEmptyRaster(10, 10, 10, 10, 2, 2, 0, 0,0)
					, 1, '64BF', 0, 0
				)
				, 1, 1, 1, -10
			)
			, 1, 5, 4, 0
		)
		, 1, 5, 5, 3.14159
	)
, ARRAY[-10], 0);
SELECT round(value::numeric, 3), count FROM ST_ValueCount(
	ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_AddBand(
					ST_MakeEmptyRaster(10, 10, 10, 10, 2, 2, 0, 0,0)
					, 1, '64BF', 0, 0
				)
				, 1, 1, 1, -10
			)
			, 1, 5, 4, 0
		)
		, 1, 5, 5, 3.14159
	)
, ARRAY[-10, 3]);
SELECT ST_ValueCount(
	ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_AddBand(
					ST_MakeEmptyRaster(10, 10, 10, 10, 2, 2, 0, 0,0)
					, 1, '64BF', 0, 0
				)
				, 1, 1, 1, -10
			)
			, 1, 5, 4, 0
		)
		, 1, 5, 5, 3.14159
	)
, 1, TRUE, 3.14, 0.19);
SELECT ST_ValueCount(
	ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_AddBand(
					ST_MakeEmptyRaster(10, 10, 10, 10, 2, 2, 0, 0,0)
					, 1, '64BF', 0, 0
				)
				, 1, 1, 1, -10
			)
			, 1, 5, 4, 0
		)
		, 1, 5, 5, 3.14159
	)
, 1, FALSE, 3.14, 0.01);
SELECT ST_ValueCount(
	ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_AddBand(
					ST_MakeEmptyRaster(10, 10, 10, 10, 2, 2, 0, 0,0)
					, 1, '64BF', 0, 0
				)
				, 1, 1, 1, -10
			)
			, 1, 5, 4, 0
		)
		, 1, 5, 5, 3.14159
	)
, 1, -10, 0.1);
SELECT ST_ValueCount(
	ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_AddBand(
					ST_MakeEmptyRaster(10, 10, 10, 10, 2, 2, 0, 0,0)
					, 1, '64BF', 0, 0
				)
				, 1, 1, 1, -10
			)
			, 1, 5, 4, 0
		)
		, 1, 5, 5, 3.14159
	)
, 1, -10);
SELECT ST_ValueCount(
	ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_AddBand(
					ST_MakeEmptyRaster(10, 10, 10, 10, 2, 2, 0, 0,0)
					, 1, '64BF', 0, 0
				)
				, 1, 1, 1, -10
			)
			, 1, 5, 4, 0
		)
		, 1, 5, 5, 3.14159
	)
, -10., 10);
SELECT ST_ValueCount(
	ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_AddBand(
					ST_MakeEmptyRaster(10, 10, 10, 10, 2, 2, 0, 0,0)
					, 1, '64BF', 0, 0
				)
				, 1, 1, 1, -10
			)
			, 1, 5, 4, 0
		)
		, 1, 5, 5, 3.14159
	)
, 3.14159);
SELECT ST_ValueCount(
	ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_AddBand(
					ST_MakeEmptyRaster(10, 10, 10, 10, 2, 2, 0, 0,0)
					, 1, '64BF', 0, 0
				)
				, 1, 1, 1, -10
			)
			, 1, 5, 4, 0
		)
		, 1, 5, 5, 3.14159
	)
, 2);
BEGIN;
CREATE TEMP TABLE test
	ON COMMIT DROP AS
	SELECT
		rast.rast
	FROM (
		SELECT ST_SetValue(
			ST_SetValue(
				ST_SetValue(
					ST_AddBand(
						ST_MakeEmptyRaster(10, 10, 10, 10, 2, 2, 0, 0,0)
						, 1, '64BF', 0, 0
					)
					, 1, 1, 1, -10
				)
				, 1, 5, 4, 0
			)
			, 1, 5, 5, 3.14159
		) AS rast
	) AS rast
	FULL JOIN (
		SELECT generate_series(1, 10) AS id
	) AS id
		ON 1 = 1;
SELECT round(value::numeric, 3), count FROM ST_ValueCount('test', 'rast', 1, FALSE, NULL::double precision[], 0);
SELECT round(value::numeric, 3), count FROM ST_ValueCount('test', 'rast', 1, ARRAY[-10]::double precision[], 0);
SELECT round(value::numeric, 3), count FROM ST_ValueCount('test', 'rast', 1, ARRAY[1]::double precision[]);
SELECT round(value::numeric, 3), count FROM ST_ValueCount('test', 'rast', NULL::double precision[], 0.1);
SELECT round(value::numeric, 3), count FROM ST_ValueCount('test', 'rast', ARRAY[-1, 3.1]::double precision[], 0.1);

SELECT ST_ValueCount('test', 'rast', 1, TRUE, NULL::double precision, 0);
SELECT ST_ValueCount('test', 'rast', 1, 3.14, 1);
SELECT ST_ValueCount('test', 'rast', 1, -1);
SELECT ST_ValueCount('test', 'rast', 3.1, 0.1);
SELECT ST_ValueCount('test', 'rast', -9.);

CREATE TEMP TABLE test_valuecount_coverage (rast raster);
INSERT INTO test_valuecount_coverage VALUES
	(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), '8BUI'::text, 1, 0)),
	(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), '8BUI'::text, 2, 2));
SELECT count(*) FROM ST_ValueCount('test_valuecount_coverage', 'rast', 1, TRUE, ARRAY[1]::double precision[], 0);

CREATE DOMAIN valuecount_raster_domain AS raster;
CREATE TEMP TABLE test_valuecount_domain_coverage (rast valuecount_raster_domain);
INSERT INTO test_valuecount_domain_coverage VALUES (
	ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), '8BUI'::text, 1, 0)
);
SELECT count(*) FROM ST_ValueCount(
	'test_valuecount_domain_coverage', 'rast', 1, TRUE, ARRAY[1]::double precision[], 0
);
DROP TABLE test_valuecount_domain_coverage;
DROP DOMAIN valuecount_raster_domain;

SAVEPOINT test;
SELECT ST_ValueCount('test', 'rast', 2);
ROLLBACK TO SAVEPOINT test;
RELEASE SAVEPOINT test;
SAVEPOINT test;
SELECT ST_ValueCount('test1', 'rast', 2);
ROLLBACK TO SAVEPOINT test;
RELEASE SAVEPOINT test;
SAVEPOINT test;
SELECT ST_ValueCount('test', 'rast1', 2);
ROLLBACK TO SAVEPOINT test;
RELEASE SAVEPOINT test;

ROLLBACK;

-- A non-raster column must be rejected before raster deserialization.
CREATE TEMP TABLE valuecount_nonraster (i integer);
INSERT INTO valuecount_nonraster VALUES (1);
SELECT * FROM ST_ValueCount('valuecount_nonraster', 'i');
CREATE DOMAIN pg_temp.valuecount_uuid AS pg_catalog.uuid;
CREATE TEMP TABLE valuecount_domain_uuid (d pg_temp.valuecount_uuid);
INSERT INTO valuecount_domain_uuid VALUES ('21000000-0000-0000-0000-000000000000'::pg_temp.valuecount_uuid);
SELECT * FROM ST_ValueCount('valuecount_domain_uuid', 'd');
DROP TABLE valuecount_domain_uuid;
DROP DOMAIN pg_temp.valuecount_uuid;

-- All-NODATA bands must follow regular duplicate-key, rounding, and mask rules.
WITH r AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), '8BUI'::text, 7, 7) AS rast
)
SELECT 'all-nd-dup', sum(count)
FROM r, LATERAL ST_ValueCount(rast, 1, FALSE, ARRAY[7, 7]::float8[], 0);
WITH r AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), '64BF'::text, 7.25, 7.25) AS rast
)
SELECT 'all-nd-round', value, count
FROM r, LATERAL ST_ValueCount(rast, 1, FALSE, NULL::float8[], 1);
WITH r AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), '8BUI'::text, 7, 7) AS rast
)
SELECT src, value, count, percent
FROM (
	SELECT 'all-nd-unmasked' AS src, v.* FROM r, LATERAL _ST_ValueCount(rast, 1, FALSE, ARRAY[5, 7, 7]::float8[], 0) v
	UNION ALL
	SELECT 'all-nd-masked' AS src, v.* FROM r, LATERAL _ST_ValueCount(rast, ST_Envelope(rast), 1, FALSE, FALSE, ARRAY[5, 7, 7]::float8[], 0) v
) s
ORDER BY src, value, count DESC, percent DESC;

-- Zero-area tiles (including bandless empties) must not discard valid tiles.
BEGIN;
CREATE TEMP TABLE vc_zero_area (rast raster) ON COMMIT DROP;
INSERT INTO vc_zero_area VALUES
	(ST_MakeEmptyRaster(0, 0, 0, 0, 1)),
	(ST_AddBand(ST_MakeEmptyRaster(0, 1, 0, 0, 1), '8BUI'::text, 7, 7)),
	(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), '8BUI'::text, 5, 7));
SELECT 'cov-zero-area', value, count, percent
FROM _ST_ValueCount('vc_zero_area', 'rast', 1, FALSE, ARRAY[5]::float8[], 0);
ROLLBACK;

-- Unflagged all-NODATA band with excluded NODATA and search keys must return no rows (not NaN),
-- and must not discard valid tiles when part of a coverage.
WITH r AS (
	SELECT ST_SetBandNoDataValue(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), '8BUI'::text, 7, 7), 1, 7, FALSE) AS rast
)
SELECT 'unflagged-all-nd-excl', count(*)
FROM r, LATERAL ST_ValueCount(rast, 1, TRUE, ARRAY[5]::float8[], 0);
BEGIN;
CREATE TEMP TABLE vc_unflagged_all_nd (rast raster) ON COMMIT DROP;
INSERT INTO vc_unflagged_all_nd VALUES
	(ST_SetBandNoDataValue(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), '8BUI'::text, 7, 7), 1, 7, FALSE)),
	(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), '8BUI'::text, 5, 7));
SELECT 'cov-unflagged-all-nd', value, count, percent
FROM _ST_ValueCount('vc_unflagged_all_nd', 'rast', 1, TRUE, ARRAY[5]::float8[], 0);
ROLLBACK;

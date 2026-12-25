DROP TABLE IF EXISTS raster_union_in;
CREATE TABLE raster_union_in (
	rid integer,
	rast raster
);
DROP TABLE IF EXISTS raster_union_out;
CREATE TABLE raster_union_out (
	uniontype text,
	rast raster
);

INSERT INTO raster_union_in
	SELECT 0, NULL::raster AS rast UNION ALL
	SELECT 1, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0) AS rast UNION ALL
	SELECT 2, ST_AddBand(ST_MakeEmptyRaster(2, 2, 1, -1, 1, -1, 0, 0, 0), 1, '8BUI', 2, 0) AS rast
;

INSERT INTO raster_union_out
	SELECT
		'LAST',
		ST_Union(rast, 1) AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'FIRST',
		ST_Union(rast, 1, 'FIRST') AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'MIN',
		ST_Union(rast, 1, 'MIN') AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'MAX',
		ST_Union(rast, 1, 'MAX') AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'COUNT',
		ST_Union(rast, 1, 'COUNT') AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'SUM',
		ST_Union(rast, 1, 'SUM') AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'MEAN',
		ST_Union(rast, 'mean') AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'RANGE',
		ST_Union(rast, 'range') AS rast
	FROM raster_union_in;

SELECT
	uniontype,
	x,
	y,
	val
FROM (
	SELECT
		uniontype,
		(ST_PixelAsPoints(rast)).*
	FROM raster_union_out
) foo
ORDER BY uniontype, y, x;

WITH v(rast) AS (
	VALUES (
		ST_AddBand(
			ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 10, 0),
			2, '16BUI', 300, 0
		)
	), (
		ST_AddBand(
			ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 20, 0),
			2, '16BUI', 400, 0
		)
	)
), u AS (
	SELECT ST_Union(rast, ARRAY[ROW(1, 'SUM'), ROW(2, 'MAX')]::unionarg[]) AS rast
	FROM v
)
SELECT
	'ticket-5317-array',
	ST_BandPixelType(rast, 1),
	ST_Value(rast, 1, 1, 1),
	ST_BandPixelType(rast, 2),
	ST_Value(rast, 2, 1, 1)
FROM u;

-- A NULL band argument leaves no band data to process.
WITH v(rast) AS (
	VALUES (
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 5, 0)
	)
)
SELECT 'null-band', ST_Union(rast, NULL::int, 'LAST') IS NOT NULL
FROM v;

WITH v(rast) AS (
	VALUES (
		ST_AddBand(
			ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 10, 0),
			2, '16BUI', 300, 0
		)
	), (
		ST_AddBand(
			ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 20, 0),
			2, '16BUI', 400, 0
		)
	)
), u AS (
	SELECT ST_Union(rast, 2, 'MAX') AS rast
	FROM v
)
SELECT
	'ticket-5317-band',
	ST_BandPixelType(rast, 1),
	ST_Value(rast, 1, 1, 1)
FROM u;

TRUNCATE raster_union_out;
TRUNCATE raster_union_in;

INSERT INTO raster_union_in
	SELECT 10, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0) AS rast UNION ALL
	SELECT 11, ST_AddBand(ST_MakeEmptyRaster(2, 2, 2, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0) AS rast UNION ALL
	SELECT 12, ST_AddBand(ST_MakeEmptyRaster(2, 2, 4, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0) AS rast UNION ALL

	SELECT 13, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, -2, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0) AS rast UNION ALL
	SELECT 14, ST_AddBand(ST_MakeEmptyRaster(2, 2, 2, -2, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0) AS rast UNION ALL
	SELECT 15, ST_AddBand(ST_MakeEmptyRaster(2, 2, 4, -2, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0) AS rast UNION ALL

	SELECT 16, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, -4, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0) AS rast UNION ALL
	SELECT 17, ST_AddBand(ST_MakeEmptyRaster(2, 2, 2, -4, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0) AS rast UNION ALL
	SELECT 18, ST_AddBand(ST_MakeEmptyRaster(2, 2, 4, -4, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0) AS rast
;

INSERT INTO raster_union_out
	SELECT
		'LAST',
		ST_Union(rast, 1) AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'FIRST',
		ST_Union(rast, 1, 'FIRST') AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'MIN',
		ST_Union(rast, 1, 'MIN') AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'MAX',
		ST_Union(rast, 1, 'MAX') AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'COUNT',
		ST_Union(rast, 1, 'COUNT') AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'SUM',
		ST_Union(rast, 1, 'SUM') AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'MEAN',
		ST_Union(rast, 1, 'mean') AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'RANGE',
		ST_Union(rast, 1, 'RANGE') AS rast
	FROM raster_union_in;

SELECT
	uniontype,
	(pp).x,
	(pp).y,
	(pp).val
FROM (
	SELECT
		uniontype,
		(ST_PixelAsPoints(rast)) AS pp
	FROM raster_union_out
) foo
ORDER BY uniontype, y, x;

TRUNCATE raster_union_out;
TRUNCATE raster_union_in;

INSERT INTO raster_union_in
	SELECT 20, ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0), 2, '32BF', 1, -9999) AS rast UNION ALL
	SELECT 21, ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2, 2, 1, -1, 1, -1, 0, 0, 0), 1, '8BUI', 2, 0), 2, '32BF', 2, -9999) AS rast
;

INSERT INTO raster_union_out
	SELECT
		'LAST',
		ST_Union(rast, 2) AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'FIRST',
		ST_Union(rast, 2, 'FIRST') AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'MIN',
		ST_Union(rast, 2, 'MIN') AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'MAX',
		ST_Union(rast, 2, 'MAX') AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'COUNT',
		ST_Union(rast, 2, 'COUNT') AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'SUM',
		ST_Union(rast, 2, 'SUM') AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'MEAN',
		ST_Union(rast, 2, 'mean') AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'RANGE',
		ST_Union(rast, 2, 'RANGE') AS rast
	FROM raster_union_in;

SELECT
	uniontype,
	x,
	y,
	val
FROM (
	SELECT
		uniontype,
		(ST_PixelAsPoints(rast)).*
	FROM raster_union_out
) foo
ORDER BY uniontype, y, x;

TRUNCATE raster_union_out;
TRUNCATE raster_union_in;

INSERT INTO raster_union_in
	SELECT 30, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, NULL) AS rast UNION ALL
	SELECT 31, ST_AddBand(ST_MakeEmptyRaster(2, 2, 1, -1, 1, -1, 0, 0, 0), 1, '8BUI', 2, NULL) AS rast
;

INSERT INTO raster_union_out
	SELECT
		'LAST',
		ST_Union(rast, 1) AS rast
	FROM raster_union_in;

SELECT
	uniontype,
	x,
	y,
	val
FROM (
	SELECT
		uniontype,
		(ST_PixelAsPoints(rast)).*
	FROM raster_union_out
) foo
ORDER BY uniontype, y, x;

TRUNCATE raster_union_out;
TRUNCATE raster_union_in;

INSERT INTO raster_union_in
	SELECT 40, NULL::raster AS rast UNION ALL
	SELECT 41, NULL::raster AS rast UNION ALL
	SELECT 42, ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0), 2, '32BF', 100, -9999) AS rast UNION ALL
	SELECT 43, ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2, 2, 1, -1, 1, -1, 0, 0, 0), 1, '8BUI', 2, 0), 2, '32BF', 200, -9999) AS rast
;

INSERT INTO raster_union_out
	SELECT
		'LAST',
		ST_Union(rast, ARRAY[ROW(1, 'LAST'), ROW(2, 'LAST')]::unionarg[]) AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'FIRST',
		ST_Union(rast, ARRAY[ROW(1, 'FIRST'), ROW(2, 'FIRST')]::unionarg[]) AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'MIN',
		ST_Union(rast, ARRAY[ROW(1, 'MIN'), ROW(2, 'MIN')]::unionarg[]) AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'MAX',
		ST_Union(rast, ARRAY[ROW(1, 'MAX'), ROW(2, 'MAX')]::unionarg[]) AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'COUNT',
		ST_Union(rast, ARRAY[ROW(1, 'COUNT'), ROW(2, 'COUNT')]::unionarg[]) AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'SUM',
		ST_Union(rast, ARRAY[ROW(1, 'SUM'), ROW(2, 'SUM')]::unionarg[]) AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'MEAN',
		ST_Union(rast, ARRAY[ROW(1, 'MEAN'), ROW(2, 'MEAN')]::unionarg[]) AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'RANGE',
		ST_Union(rast, ARRAY[ROW(1, 'RANGE'), ROW(2, 'RANGE')]::unionarg[]) AS rast
	FROM raster_union_in;

SELECT
	uniontype,
	x,
	y,
	val
FROM (
	SELECT
		uniontype,
		(ST_PixelAsPoints(rast)).*
	FROM raster_union_out
) foo
ORDER BY uniontype, y, x;

SELECT
	uniontype,
	x,
	y,
	val
FROM (
	SELECT
		uniontype,
		(ST_PixelAsPoints(rast, 2)).*
	FROM raster_union_out
) foo
ORDER BY uniontype, y, x;

TRUNCATE raster_union_out;
TRUNCATE raster_union_in;

INSERT INTO raster_union_in
	SELECT 50, NULL::raster AS rast UNION ALL
	SELECT 51, NULL::raster AS rast UNION ALL
	SELECT 52, ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0), 2, '32BF', 100, -9999) AS rast UNION ALL
	SELECT 53, ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2, 2, 1, -1, 1, -1, 0, 0, 0), 1, '8BUI', 2, 0), 2, '32BF', 200, -9999) AS rast UNION ALL
	SELECT 54, NULL::raster AS rast UNION ALL
	SELECT 55, ST_AddBand(ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2, 2, -1, 1, 1, -1, 0, 0, 0), 1, '8BUI', 3, 0), 2, '32BF', 300, -9999), 3, '8BSI', -1, -10) AS rast UNION ALL
	SELECT 56, ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2, 2, 1, 1, 1, -1, 0, 0, 0), 1, '8BUI', 4, 0), 2, '32BF', 400, -9999) AS rast
;

INSERT INTO raster_union_out
	SELECT
		'LAST-1',
		ST_Union(rast) AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'LAST-2',
		ST_Union(rast, 'last') AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'FIRST-2',
		ST_Union(rast, 'first') AS rast
	FROM raster_union_in;

INSERT INTO raster_union_out
	SELECT
		'MEAN-2',
		ST_Union(rast, 'mean') AS rast
	FROM raster_union_in;

SELECT
	uniontype,
	(ST_Metadata(rast)).*
FROM raster_union_out
ORDER BY uniontype;

SELECT
	uniontype,
	x,
	y,
	val
FROM (
	SELECT
		uniontype,
		(ST_PixelAsPoints(rast)).*
	FROM raster_union_out
) foo
ORDER BY uniontype, y, x;

SELECT
	uniontype,
	x,
	y,
	val
FROM (
	SELECT
		uniontype,
		(ST_PixelAsPoints(rast, 2)).*
	FROM raster_union_out
) foo
ORDER BY uniontype, y, x;

SELECT
	uniontype,
	x,
	y,
	val
FROM (
	SELECT
		uniontype,
		(ST_PixelAsPoints(rast, 3)).*
	FROM raster_union_out
) foo
ORDER BY uniontype, y, x;

TRUNCATE raster_union_out;
TRUNCATE raster_union_in;

INSERT INTO raster_union_in
	SELECT 60, ST_AddBand(ST_MakeEmptyRaster(2, 2, 2, -2, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0) AS rast UNION ALL
	SELECT 61, ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 2, 0) AS rast UNION ALL
	SELECT 62, ST_AddBand(ST_MakeEmptyRaster(2, 2, 2, 0, 1, -1, 0, 0, 0), 1, '8BUI', 3, 0) AS rast UNION ALL
	SELECT 63, ST_AddBand(ST_MakeEmptyRaster(2, 2, -1, -3, 1, -1, 0, 0, 0), 1, '8BUI', 4, 0) AS rast UNION ALL
	SELECT  0, NULL::raster UNION ALL -- toxic element embedded
	SELECT 64, ST_AddBand(ST_MakeEmptyRaster(2, 2, -2, 4, 1, -1, 0, 0, 0), 1, '8BUI', 5, 0) AS rast
;

INSERT INTO raster_union_out
	SELECT
		'LAST',
		ST_Union(rast) AS rast
	FROM raster_union_in;

SELECT
	(ST_Metadata(rast)).*
FROM raster_union_out;

SELECT
	uniontype,
	x,
	y,
	val
FROM (
	SELECT
		uniontype,
		(ST_PixelAsPoints(rast)).*
	FROM raster_union_out
) foo
ORDER BY uniontype, y, x;

-- Each result must leave the accumulated bands available for the next row.
WITH samples AS (
	SELECT n, ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 1, 1.0),
		'64BF'::text, n, -9999) AS rast
	FROM generate_series(1, 4) n
)
SELECT 'running', n, ST_Value(ST_Union(rast, 'SUM') OVER w, 1, 1),
	ST_Value(ST_Union(rast, 'COUNT') OVER w, 1, 1),
	ST_Value(ST_Union(rast, 'MEAN') OVER w, 1, 1),
	ST_Value(ST_Union(rast, 'RANGE') OVER w, 1, 1)
FROM samples
WINDOW w AS (ORDER BY n ROWS BETWEEN UNBOUNDED PRECEDING AND CURRENT ROW)
ORDER BY n;

-- Some toxic input
SELECT 'none', ST_Union(r) from ( select null::raster r where false ) f;
SELECT 'null', ST_Union(null::raster);
--#4699 crash
SELECT 'null-1', ST_Union(null::raster,1);
-- Empty input must not dereference uninitialized MEAN/RANGE working rasters.
SELECT 'null-mean', ST_Union(NULL::raster, 1, 'MEAN');
SELECT 'null-range', ST_Union(NULL::raster, 1, 'RANGE');

-- A NULL unionarg before a valid band must not leave the valid argument at a stale index.
SELECT ST_Metadata(ST_Union(rast, ARRAY[NULL, ROW(1, 'SUM')]::unionarg[]))
FROM raster_union_in WHERE rid = 1;

DROP TABLE IF EXISTS raster_union_in;
DROP TABLE IF EXISTS raster_union_out;

WITH r AS (
	SELECT
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 2, 0) AS rast1,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 1, -1, 1, -1, 0, 0, 0), 1, '8BUI', 6, 0) AS rast2
),
u AS (
	SELECT 'two-raster-last' AS label, ST_Union(rast1, rast2) AS rast FROM r UNION ALL
	SELECT 'two-raster-first', ST_Union(ARRAY[rast1, rast2], 'FIRST') FROM r UNION ALL
	SELECT 'two-raster-sum', ST_Union(ARRAY[rast1, rast2], 'SUM') FROM r UNION ALL
	SELECT 'two-raster-mean', ST_Union(ARRAY[rast1, rast2], 'MEAN') FROM r
)
SELECT label, (ST_Metadata(rast)).width, (ST_Metadata(rast)).height, (ST_DumpValues(rast)).valarray
FROM u
ORDER BY label;

WITH r AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 7, 0) AS rast
)
SELECT 'two-raster-null-left', (ST_Metadata(ST_Union(NULL::raster, rast))).width, (ST_DumpValues(ST_Union(NULL::raster, rast))).valarray FROM r
UNION ALL
SELECT 'two-raster-null-right', (ST_Metadata(ST_Union(rast, NULL::raster))).width, (ST_DumpValues(ST_Union(rast, NULL::raster))).valarray FROM r
UNION ALL
SELECT 'two-raster-null-both', NULL::integer, NULL::double precision[][] WHERE ST_Union(NULL::raster, NULL::raster) IS NULL
ORDER BY 1;

WITH r AS (
	SELECT
		ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0), 2, '8BUI', 10, 0) AS rast2b,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 1, -1, 1, -1, 0, 0, 0), 1, '8BUI', 2, 0) AS rast1b,
		ST_MakeEmptyRaster(0, 0, 0, 0, 1, -1, 0, 0, 0) AS rempty
)
SELECT 'two-raster-multiband-b1', 1, ST_DumpValues(ST_Union(ARRAY[rast2b, rast1b], 'SUM'), 1) FROM r
UNION ALL
SELECT 'two-raster-multiband-b2', 2, ST_DumpValues(ST_Union(ARRAY[rast2b, rast1b], 'SUM'), 2) FROM r
UNION ALL
SELECT 'two-raster-multiband-last', 2, ST_DumpValues(ST_Union(rast1b, rast2b), 2) FROM r
UNION ALL
SELECT 'two-raster-empty-left', 1, ST_DumpValues(ST_Union(rempty, rast1b), 1) FROM r
UNION ALL
SELECT 'two-raster-empty-right', 1, ST_DumpValues(ST_Union(rast1b, rempty), 1) FROM r
ORDER BY 1, 2;

WITH tiles AS (
	SELECT n, ST_AddBand(
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', n, 0),
		2, '8BUI', n * 10, 0) AS rast
	FROM unnest(ARRAY[2, 6, 8]) AS n
), arrays AS (
	SELECT array_agg(rast ORDER BY n DESC) AS reversed,
		array_agg(rast ORDER BY n) || NULL::raster AS padded
	FROM tiles
), unions AS (
	SELECT ST_Union(reversed) AS last,
		ST_Union(reversed, 'FIRST') AS first,
		ST_Union(padded, 'SUM') AS sum
	FROM arrays
)
SELECT 'union-array-order', ST_Value(last, 1, 1, 1), ST_Value(first, 1, 1, 1),
	ST_Value(sum, 1, 1, 1), ST_Value(sum, 2, 1, 1)
FROM unions;

WITH observations(region, tiles) AS (
	SELECT 1, ARRAY[
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 2, 0),
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', n, 0)
	]
	FROM unnest(ARRAY[6, 12]) AS n
)
SELECT 'union-array-then-aggregate', ST_Value(ST_Union(ST_Union(tiles, 'SUM'), 'MEAN'), 1, 1, 1)
FROM observations
GROUP BY region;

SELECT 'union-array-empty',
	ST_Union(ARRAY[]::raster[]) IS NULL,
	ST_Union(NULL::raster[]) IS NULL,
	ST_Union(ARRAY[NULL::raster]) IS NULL;

-- Zero-sized rasters contribute no pixels, even when all inputs are empty.
WITH empty_tiles AS (
	SELECT ST_MakeEmptyRaster(0, 0, 0, 0, 1, -1, 0, 0, 0) AS e,
		ST_MakeEmptyRaster(0, 2, 0, 0, 1, -1, 0, 0, 0) AS ew,
		ST_MakeEmptyRaster(2, 0, 0, 0, 1, -1, 0, 0, 0) AS eh
)
SELECT 'union-empty-tiles', ST_Union(e, e) IS NULL, ST_Union(ew, eh) IS NULL,
	ST_Union(NULL::raster, e) IS NULL, ST_Union(ARRAY[e]) IS NULL,
	ST_Union(ARRAY[ew, NULL, eh], 'FIRST') IS NULL
FROM empty_tiles;

-- Even a zero-sized raster can have bands. Only nonempty tiles define
-- the output bands. In particular, COUNT must not create a band of zeros.
WITH tiles AS (
	SELECT ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(w, h, 0, 0, 1, -1, 0, 0, 0),
			'8BUI'::text, 2, 0), '8BUI'::text, 3, 0) AS e,
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0),
			'8BUI'::text, 0, NULL) AS r
	FROM (VALUES (0, 2), (2, 0)) AS dims(w, h)
)
SELECT 'union-empty-bands', ST_Width(e),
	ST_NumBands(ST_Union(e, r)), ST_NumBands(ST_Union(r, e)),
	ST_NumBands(ST_Union(ARRAY[e, r, e], 'SUM')),
	ST_NumBands(ST_Union(ARRAY[e, r], 'COUNT')),
	ST_NumBands(ST_Union(ARRAY[r, e], 'COUNT')),
	ST_Value(ST_Union(ARRAY[e, r], 'COUNT'), 1, 1),
	ST_Value(ST_Union(ARRAY[r, e, r], 'MEAN'), 1, 1),
	ST_Union(e, e) IS NULL,
	ST_Union(ARRAY[e, e], 'COUNT') IS NULL
FROM tiles ORDER BY ST_Width(e);

WITH tiles AS (
	SELECT w, ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(w, h, 0, 0, 1, -1, 0, 0, 0),
			'8BUI'::text, 2, 0), '8BUI'::text, 3, 0) AS e,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0),
			'8BUI'::text, 42, 0) AS r
	FROM (VALUES (0, 2), (2, 0)) AS dims(w, h)
)
SELECT 'union-empty-bands-modes', w, mode,
	ST_NumBands(ST_Union(ARRAY[e, r], mode)),
	ST_NumBands(ST_Union(ARRAY[r, e], mode))
FROM tiles
CROSS JOIN unnest(ARRAY['LAST', 'FIRST', 'SUM', 'MEAN', 'COUNT', 'RANGE', 'MIN', 'MAX']) AS mode
ORDER BY w, mode;

-- Nonzero-extent bandless tiles still contribute their extent and produce a band.
WITH tiles AS (
	SELECT ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0) AS g,
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 1, 0, 1, -1, 0, 0, 0), '8BUI'::text, 4, 0) AS r1,
		ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(1, 1, 1, 0, 1, -1, 0, 0, 0),
			'8BUI'::text, 4, 0), '8BUI'::text, 8, 0) AS r2
)
SELECT 'union-bandless-control',
	ST_NumBands(ST_Union(g, g)), ST_NumBands(ST_Union(ARRAY[g, g], 'COUNT')),
	ST_NumBands(ST_Union(g, r1)), ST_NumBands(ST_Union(r1, g)),
	ST_NumBands(ST_Union(ARRAY[g, r2], 'COUNT')),
	ST_NumBands(ST_Union(ARRAY[r2, g], 'MEAN')),
	ST_Width(ST_Union(g, r1)),
	ST_DumpValues(ST_Union(ARRAY[g, r2], 'COUNT'), 2)
FROM tiles;

-- Typed NULLs and typed calls resolve cleanly across raster, raster[], and band overloads.
SELECT 'union-overload-null',
	ST_Union(NULL::raster, 'LAST') IS NULL,
	ST_Union(NULL::raster, 'SUM') IS NULL,
	ST_Union(NULL::raster[], 'LAST') IS NULL,
	ST_Union(NULL::raster[], 'SUM') IS NULL;

WITH tiles AS (
	SELECT n, ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', n, 0) AS rast
	FROM (VALUES (2), (6)) AS v(n)
), pair AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 2, 0) AS r1,
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 6, 0) AS r2
)
SELECT 'union-overload-calls',
	ST_Value(ST_Union(rast, '1', 'SUM'), 1, 1),
	ST_Value(ST_Union(rast, 1, 'SUM'), 1, 1),
	ST_Value(ST_Union(rast, 'SUM'), 1, 1),
	ST_Union(rast, NULL::int, 'LAST') IS NULL,
	ST_Union(rast, NULL, 'LAST') IS NULL,
	ST_Value(ST_Union(rast), 1, 1),
	(SELECT ST_Value(ST_Union(r1, r2), 1, 1) FROM pair),
	(SELECT ST_Value(ST_Union(ARRAY[r1, r2]), 1, 1) FROM pair),
	(SELECT ST_Value(ST_Union(ARRAY[r1, r2], 'SUM'), 1, 1) FROM pair)
FROM tiles;

-- The band argument remains inferable for existing aggregate calls.
PREPARE union_band AS
SELECT 'union-band', ST_Value(ST_Union(rast, $1, 'SUM'), 1, 1),
	ST_Value(ST_Union(rast, '1', 'SUM'), 1, 1), ST_Union(rast, NULL, 'SUM') IS NULL
FROM (
	SELECT ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', n, 0) AS rast
	FROM (VALUES (2), (6)) AS v(n)
) AS tiles;
EXECUTE union_band(1);
DEALLOCATE union_band;

-- A valid zero and an uncovered pixel must remain distinguishable.
WITH tiles AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 0, NULL) AS z
)
SELECT 'union-zero', ST_Value(ST_Union(z, z), 1, 1),
	ST_Value(ST_Union(z, NULL::raster), 1, 1), ST_Value(ST_Union(ARRAY[z]), 1, 1),
	ST_BandPixelType(ST_Union(z, ST_SetUpperLeft(z, 1, 0))),
	ST_DumpValues(ST_Union(z, ST_SetUpperLeft(z, 2, 0)), 1),
	ST_DumpValues(ST_Union(ST_SetBandNoDataValue(z, 0), z), 1)
FROM tiles;

-- The intermediate sum exceeds 8BUI, but the mean fits.
WITH tiles AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', n, 0) AS rast
	FROM (VALUES (200), (100)) AS v(n)
)
SELECT 'union-mean', ST_BandPixelType(ST_Union(rast, 'MEAN')),
	ST_Value(ST_Union(rast, 'MEAN'), 1, 1),
	ST_Value(ST_Union(array_agg(rast), 'MEAN'), 1, 1)
FROM tiles;

-- Valid pixels can equal the other band's NoData value. Keep actual gaps distinct.
WITH grid AS (
	SELECT ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0) AS g
), tiles AS (
	SELECT ST_AddBand(g, 1, '8BUI', 9, 0) AS a, ST_AddBand(g, 1, '8BUI', 0, 255) AS b FROM grid
)
SELECT 'union-markers', ST_Value(ST_Union(a, b), 1, 1), ST_BandPixelType(ST_Union(a, b)),
	ST_Value(ST_Union(ARRAY[a, b], 'MIN'), 1, 1),
	ST_DumpValues(ST_Union(a, ST_SetUpperLeft(b, 2, 0)), 1),
	ST_DumpValues(ST_Union(ARRAY[a, ST_SetUpperLeft(b, 2, 0), b]), 1),
	ST_DumpValues(ST_Union(ARRAY[a, ST_SetUpperLeft(a, 2, 0)], 'RANGE'), 1)
FROM tiles;

-- Both inputs have the same marker, but it can also be a valid result.
WITH grid AS (
	SELECT ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0) AS g
)
SELECT 'union-computed', mode, ST_Value(ST_Union(ARRAY[
	ST_AddBand(g, 1, '8BUI', a, marker), ST_AddBand(g, 1, '8BUI', b, marker)
], mode), 1, 1)
FROM grid CROSS JOIN (VALUES ('MEAN', 100, 200, 150), ('RANGE', 9, 9, 0), ('SUM', 1, 2, 3))
	AS v(mode, a, b, marker)
ORDER BY mode;

-- #2474: a zero sum must still contribute to the mean across rows.
WITH grid AS (
	SELECT ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0) AS g
), totals AS (
	SELECT marker, ST_Union(ARRAY[ST_AddBand(g, 1, '32BF', a, marker),
		ST_AddBand(g, 1, '32BF', b, marker), ST_AddBand(g, 1, '32BF', c, marker)], 'SUM') AS total
	FROM grid CROSS JOIN (VALUES (-3, 2, 1), (1, 3, 4)) AS v(a, b, c)
		CROSS JOIN (VALUES (0), (-9999)) AS m(marker)
)
SELECT 'union-mean-of-sums', marker, array_agg(ST_Value(total, 1, 1) ORDER BY ST_Value(total, 1, 1)),
	ST_Value(ST_Union(total, 'MEAN'), 1, 1)
FROM totals GROUP BY marker ORDER BY marker;

-- Reserving a marker across a gap must not change the sum of 8BUI values.
WITH grid AS (
	SELECT ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0) AS g
), tiles AS (
	SELECT ST_AddBand(g, 1, '8BUI', 200, 255) AS a, ST_AddBand(g, 1, '8BUI', 100, 255) AS b FROM grid
)
SELECT 'union-sum-gap', ST_DumpValues(ST_Union(ARRAY[a, b, ST_SetUpperLeft(a, 2, 0)], 'SUM'), 1),
	ST_DumpValues(ST_Union(ARRAY[a, ST_SetUpperLeft(a, 2, 0), b], 'SUM'), 1)
FROM tiles;

-- Mixed types must not narrow a value from the other raster.
WITH grid AS (
	SELECT ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0) AS g
), tiles AS (
	SELECT g, ST_AddBand(g, 1, '8BUI', 9, 0) AS a, ST_AddBand(g, 1, '16BUI', 300, 0) AS b,
		ST_AddBand(g, 1, '32BF', 2.25, 0) AS c, ST_AddBand(g, 1, '8BSI', -8, 0) AS d FROM grid
)
SELECT 'union-mixed', ST_Value(ST_Union(a, b), 1, 1), ST_Value(ST_Union(a, c), 1, 1),
	ST_Value(ST_Union(ARRAY[a, ST_AddBand(g, 1, '64BF', 300, 0)], 'RANGE'), 1, 1),
	ST_Value(ST_Union(a, d), 1, 1), ST_Value(ST_Union(ARRAY[a, b, c, d], 'RANGE'), 1, 1),
	ST_DumpValues(ST_Union(g, ST_SetUpperLeft(b, 1, 0)), 1)
FROM tiles;

-- Intermediate sums may exceed even double precision before cancellation.
WITH grid AS (
	SELECT ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0) AS g
), tiles AS (
	SELECT ST_AddBand(g, 1, '8BSI', 100, -128) AS a, ST_AddBand(g, 1, '8BSI', -100, -128) AS b,
		ST_AddBand(g, 1, '64BF', 1e308, 0) AS c, ST_AddBand(g, 1, '64BF', -1e308, 0) AS d FROM grid
)
SELECT 'union-wide', ST_Value(ST_Union(ARRAY[a, a, b], 'SUM'), 1, 1),
	ST_Value(ST_Union(ARRAY[a, b], 'RANGE'), 1, 1),
	ST_Value(ST_Union(ARRAY[c, c, d], 'SUM'), 1, 1) = 1e308,
	ST_Value(ST_Union(ARRAY[c, c], 'MEAN'), 1, 1) = 1e308
FROM tiles;

-- An overflowing sum cannot change a single sample in a neighboring cell.
WITH grid AS (
	SELECT ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0) AS g
), tiles AS (
	SELECT ST_SetValue(ST_AddBand(g, 1, '64BF', 1, -99), 1, 1, 1, '5e-324'::float8) AS tiny,
		ST_SetValue(ST_AddBand(g, 1, '64BF', 1, -99), 1, 1, 1, '-0'::float8) AS z,
		ST_AddBand(ST_SetUpperLeft(g, 1, 0), 1, '64BF', 1e308, -99) AS pos,
		ST_AddBand(ST_SetUpperLeft(g, 1, 0), 1, '64BF', -1e308, -99) AS neg
	FROM grid
)
SELECT 'union-independent', mode, ST_Value(tiny, 1, 1) > 0,
	ST_Value(ST_Union(ARRAY[tiny, pos, pos, neg], mode), 1, 1) = ST_Value(tiny, 1, 1),
	ST_Value(ST_Union(ARRAY[pos, pos, neg, tiny], mode), 1, 1) = ST_Value(tiny, 1, 1),
	ST_Value(ST_Union(ARRAY[tiny, pos, neg, pos], mode), 1, 1) = ST_Value(tiny, 1, 1),
	float8send(ST_Value(ST_Union(ARRAY[z, pos, pos], mode), 1, 1)) = float8send(ST_Value(z, 1, 1))
FROM tiles CROSS JOIN (VALUES ('MEAN'), ('SUM')) AS modes(mode)
ORDER BY mode;

-- A bandless extent is not an input type, even if it arrives first.
WITH grid AS (
	SELECT ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0) AS g
), tiles AS (
	SELECT g, ST_AddBand(g, 1, '8BUI', 2, 0) AS a, ST_AddBand(g, 1, '8BUI', 3, 0) AS b FROM grid
)
SELECT 'union-bandless', ST_BandPixelType(ST_Union(g, a)),
	ST_Value(ST_Union(ARRAY[g, a, b], 'MEAN'), 1, 1),
	ST_Value(ST_Union(ARRAY[a, b, g], 'MEAN'), 1, 1),
	ST_Value(ST_Union(ARRAY[ST_Union(ARRAY[g, a, a], 'SUM'),
		ST_Union(ARRAY[a, b], 'SUM')], 'MEAN'), 1, 1)
FROM tiles;

-- Use the same ordering of valid NaNs as PostgreSQL's float aggregates.
WITH grid AS (
	SELECT ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0) AS g
), tiles AS (
	SELECT ST_AddBand(g, 1, '64BF', 'NaN'::float8, -1) AS a, ST_AddBand(g, 1, '64BF', 3, -1) AS b FROM grid
)
SELECT 'union-nan', mode, ST_Value(ST_Union(ARRAY[a, b], mode), 1, 1),
	ST_Value(ST_Union(ARRAY[b, a], mode), 1, 1)
FROM tiles CROSS JOIN (VALUES ('MIN'), ('MAX'), ('RANGE')) AS v(mode) ORDER BY mode;

-- Finalizing a running union must preserve accumulated pixels for the next row.
WITH tiles AS (
	SELECT v, ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', v, 255) AS r
	FROM (VALUES (10), (30), (50)) AS vals(v)
)
SELECT 'union-window', v, ST_Value(ST_Union(r, 'SUM') OVER w, 1, 1),
	ST_Value(ST_Union(r, 'MEAN') OVER w, 1, 1), ST_Value(ST_Union(r, 'FIRST') OVER w, 1, 1),
	ST_Value(ST_Union(r, 'RANGE') OVER w, 1, 1)
FROM tiles WINDOW w AS (ORDER BY v) ORDER BY v;

-- Imported 16BF and 32BF samples can be infinite despite the narrow band writers' clamping.
WITH header AS (
	SELECT '0100000100000000000000f03f000000000000f0bf000000000000000000'
		|| '0000000000f03f000000000000000000000000000000000000000001000100' AS h
), samples AS (
	SELECT pt, sample_kind, expected, ST_RastFromWKB(decode(h || sample, 'hex')) AS a
	FROM header CROSS JOIN (VALUES
		('16BF', 'negative infinity', '-Infinity'::float8, '49000000fc'),
		('16BF', 'positive infinity', 'Infinity'::float8, '490000007c'),
		('16BF', 'finite maximum', 65504::float8, '490000ff7b'),
		('32BF', 'negative infinity', '-Infinity'::float8, '4a00000000000080ff'),
		('32BF', 'positive infinity', 'Infinity'::float8, '4a000000000000807f'),
		('32BF', 'finite maximum', 3.4028234663852886e38::float8, '4a00000000ffff7f7f')
	) AS bits(pt, sample_kind, expected, sample)
), tiles AS (
	SELECT *, ST_AddBand(ST_MakeEmptyRaster(1, 1, 1, 1, 1, -1, 0, 0, 0), 1, '64BF', 5, -99) AS b
	FROM samples
)
SELECT 'union-infinity', pt, sample_kind, ST_Value(a, 1, 1) = expected,
	ST_DumpValues(ST_Union(a, b), 1) = ARRAY[[expected, 5]],
	ST_DumpValues(ST_Union(b, a), 1) = ARRAY[[expected, 5]],
	ST_DumpValues(ST_Union(ARRAY[a, b]), 1) = ARRAY[[expected, 5]],
	ST_DumpValues(ST_Union(ARRAY[b, a]), 1) = ARRAY[[expected, 5]],
	ST_Value(ST_Union(a, NULL::raster), 1, 1) = expected,
	ST_Value(ST_Union(ARRAY[a], 'MEAN'), 1, 1) = expected
FROM tiles ORDER BY pt, expected;

-- An infinite NoData marker must not mask another tile's finite maximum.
WITH header AS (
	SELECT '0100000100000000000000f03f000000000000f0bf000000000000000000'
		|| '0000000000f03f000000000000000000000000000000000000000001000100' AS h
), tiles AS (
	SELECT pt, expected, ST_RastFromWKB(decode(h || missing, 'hex')) AS a,
		ST_SetUpperLeft(ST_RastFromWKB(decode(h || maximum, 'hex')), 2, 1) AS b
	FROM header CROSS JOIN (VALUES
		('16BF', 65504::float8, '49007c007c', '490000ff7b'),
		('32BF', 3.4028234663852886e38::float8, '4a0000807f0000807f', '4a00000000ffff7f7f')
	) AS bits(pt, expected, missing, maximum)
)
SELECT 'union-infinite-marker', pt,
	ST_DumpValues(ST_Union(ARRAY[a, b], 'SUM'), 1)
		IS NOT DISTINCT FROM ARRAY[[NULL::float8, NULL, expected]],
	ST_DumpValues(ST_Union(ARRAY[a, b], 'MEAN'), 1)
		IS NOT DISTINCT FROM ARRAY[[NULL::float8, NULL, expected]]
FROM tiles ORDER BY pt;

-- Integer widening on gap-plus-collision must reset the NoData marker to the widened type minimum.
WITH grid AS (
	SELECT ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0) AS g
), u AS (
	SELECT ST_Union(
		ST_AddBand(g, 1, '8BUI', 9, 0),
		ST_AddBand(ST_SetUpperLeft(g, 2, 0), 1, '8BUI', 0, 255)
	) AS rast
	FROM grid
)
SELECT 'union-widen-nodata', ST_BandPixelType(rast, 1), ST_BandNoDataValue(rast, 1)
FROM u;

-- PT_64BF collisions select an unused marker while skipping -DBL_MAX ULPs and occupied integers.
WITH pixels AS (
	SELECT string_agg(
		CASE WHEN x <= 520 THEN int8send(-4503599627370497::int8 - x)
		     WHEN x <= 525 THEN float8send((x - 520)::float8)
		     ELSE float8send('NaN'::float8)
		END, ''::bytea ORDER BY x
	) AS data
	FROM generate_series(0, 526) AS x
), tiles AS (
	SELECT
		ST_RastFromWKB(
			decode('0000000001', 'hex')
			|| float8send(1) || float8send(-1) || float8send(0) || float8send(0)
			|| float8send(0) || float8send(0) || int4send(0) || int2send(527::int2) || int2send(1::int2)
			|| decode('0b', 'hex') || float8send(0) || data
		) AS a,
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 528, 0, 1, -1, 0, 0, 0), 1, '64BF', 777, -9999) AS b
	FROM pixels
), unions AS (
	SELECT 'pair-ab' AS kind, ST_Union(a, b) AS u FROM tiles UNION ALL
	SELECT 'arr-ba', ST_Union(ARRAY[b, a]) FROM tiles UNION ALL
	SELECT 'arr-b-nodata-collides',
		ST_Union(ARRAY[ST_SetBandNoDataValue(b, 1, 1), a]) FROM tiles
)
SELECT 'union-64bf-collision', kind,
	ST_Width(u),
	ST_Count(u),
	ST_BandNoDataValue(u, 1),
	ST_Value(u, 1, 1, 1) = -'1.7976931348623157e+308'::float8,
	ST_Value(u, 1, 526, 1),
	ST_Value(u, 1, 527, 1),
	ST_Value(u, 1, 528, 1) IS NULL,
	ST_Value(u, 1, 529, 1)
FROM unions ORDER BY kind;

-- #2281. Burn multiple bands with mixed pixel types and aggregate per band.
WITH ref AS (
	SELECT ST_MakeEmptyRaster(0, 0, 0, 4, 1, -1, 0, 0, 0) AS rast
), records(geom, val) AS (
	VALUES
		(ST_MakeEnvelope(0, 1, 2, 4), 10.5),
		(ST_MakeEnvelope(1, 0, 4, 3), 20.25),
		(ST_MakeEnvelope(2, 2, 4, 4), -4.0),
		(NULL::geometry, 99.0),
		('POLYGON EMPTY'::geometry, 50.0)
), burned AS (
	SELECT ST_AsRaster(geom, ref.rast,
		ARRAY['8BUI', '32BF'],
		ARRAY[1, val],
		ARRAY[0, -9999]) AS rast
	FROM records CROSS JOIN ref
), datacube AS (
	SELECT ST_Union(rast, ARRAY[
		ROW(1, 'COUNT'),
		ROW(2, 'SUM'),
		ROW(2, 'MEAN'),
		ROW(2, 'MIN'),
		ROW(2, 'MAX'),
		ROW(2, 'RANGE')
	]::unionarg[]) AS rast
	FROM burned
)
SELECT '#2281-datacube',
	ST_Width(rast),
	ST_Height(rast),
	ST_BandPixelType(rast, 1),
	ST_BandPixelType(rast, 2),
	ST_DumpValues(rast, 1),
	ST_DumpValues(rast, 2),
	ST_DumpValues(rast, 3) = ST_DumpValues(
		ST_MapAlgebra(rast, 2, rast, 1, '[rast1] / NULLIF([rast2], 0)', '32BF'), 1),
	ST_DumpValues(rast, 4),
	ST_DumpValues(rast, 5),
	ST_DumpValues(rast, 6)
FROM datacube;

WITH ref AS (
	SELECT ST_MakeEmptyRaster(0, 0, 0, 2, 1, -1, 0, 0, 0) AS rast
), records(geom, val) AS (
	VALUES
		('LINESTRING(0.2 1.8, 1.8 1.8)'::geometry, 2.5),
		('LINESTRING(1.2 1.8, 2.8 0.2)'::geometry, 5.5)
), burned AS (
	SELECT ST_AsRaster(geom, ref.rast,
		ARRAY['8BUI', '64BF'],
		ARRAY[1, val],
		ARRAY[0, 'NaN'::float8],
		true) AS rast
	FROM records CROSS JOIN ref
), datacube AS (
	SELECT ST_Union(rast, ARRAY[
		ROW(1, 'COUNT'),
		ROW(2, 'SUM'),
		ROW(2, 'MEAN')
	]::unionarg[]) AS rast
	FROM burned
)
SELECT '#2281-touched-nan',
	ST_BandPixelType(rast, 1),
	ST_BandPixelType(rast, 2),
	ST_DumpValues(rast, 1),
	ST_DumpValues(rast, 2),
	ST_DumpValues(rast, 3)
FROM datacube;

-- Close but distinct NODATA markers must not share the aligned merge fast path.
BEGIN;
SET LOCAL max_parallel_workers_per_gather = 0;
CREATE TEMP TABLE union_marker_probe (k int, rast raster) PARTITION BY LIST (k);
CREATE TEMP TABLE union_marker_probe_a PARTITION OF union_marker_probe FOR VALUES IN (1);
CREATE TEMP TABLE union_marker_probe_b PARTITION OF union_marker_probe FOR VALUES IN (2);
INSERT INTO union_marker_probe VALUES
	(1, ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), '64BF'::text, 2, 1)),
	(2, ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), '64BF'::text, 1 - 2.0^(-23), 1 + 2.0^(-23)));
SET LOCAL enable_partitionwise_aggregate = off;
SELECT 'union-close-markers', 'off', ST_Value(ST_Union(rast, 'MIN'), 1, 1) = 1 - 2.0^(-23) FROM union_marker_probe;
SET LOCAL enable_partitionwise_aggregate = on;
DO $$
DECLARE
	line text;
	plan_text text := '';
BEGIN
	FOR line IN EXPLAIN (COSTS OFF) SELECT ST_Value(ST_Union(rast, 'MIN'), 1, 1) FROM union_marker_probe LOOP
		plan_text := plan_text || line || E'\n';
	END LOOP;
	IF plan_text NOT LIKE '%Partial Aggregate%' THEN
		RAISE EXCEPTION 'Expected partitionwise partial aggregate plan, got: %', plan_text;
	END IF;
END $$;
SELECT 'union-close-markers', 'on', ST_Value(ST_Union(rast, 'MIN'), 1, 1) = 1 - 2.0^(-23) FROM union_marker_probe;
CREATE TEMP TABLE union_marker_probe_rev (k int, rast raster) PARTITION BY LIST (k);
CREATE TEMP TABLE union_marker_probe_rev_a PARTITION OF union_marker_probe_rev FOR VALUES IN (1);
CREATE TEMP TABLE union_marker_probe_rev_b PARTITION OF union_marker_probe_rev FOR VALUES IN (2);
INSERT INTO union_marker_probe_rev VALUES
	(1, ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), '64BF'::text, 1 - 2.0^(-23), 1 + 2.0^(-23))),
	(2, ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), '64BF'::text, 2, 1));
SELECT 'union-close-markers-rev', 'on', ST_Value(ST_Union(rast, 'MIN'), 1, 1) = 1 - 2.0^(-23) FROM union_marker_probe_rev;
ROLLBACK;

-- Aligned 32BF close-marker fallback must not shift a valid pixel on float32 collision.
WITH inputs (ord, rast) AS (
	VALUES
		(1, ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), '32BF'::text, 2, -(2.0^(-24)) + 2.0^(-48))),
		(2, ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), '32BF'::text, -3 * (2.0^(-24)), 0)),
		(3, ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1), '32BF'::text, -4 * (2.0^(-24)), 0))
)
SELECT 'union-32bf-collision',
	ST_Value(ST_Union(rast, 'MIN' ORDER BY ord), 1, 1) = (-4 * (2.0^(-24)))::float4,
	ST_Value(ST_Union(rast, 'MIN' ORDER BY ord DESC), 1, 1) = (-4 * (2.0^(-24)))::float4
FROM inputs;

-- MEDIAN and STDDEV union types: odd/even counts, classic exact values.
WITH vals(ord, v) AS (
	VALUES (1, 2.0), (2, 4.0), (3, 4.0), (4, 4.0), (5, 5.0), (6, 5.0), (7, 7.0), (8, 9.0)
), tiles AS (
	SELECT ord, ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 1, 1, -1, 0, 0, 0), 1, '64BF', v, -9999) AS rast
	FROM vals
)
SELECT 'union-stats-even-classic',
	ST_BandPixelType(ST_Union(rast, 'median'), 1),
	ST_Value(ST_Union(rast, 'median'), 1, 1),
	ST_BandPixelType(ST_Union(rast, 'StdDev'), 1),
	ST_Value(ST_Union(rast, 'StdDev'), 1, 1),
	ST_Value(ST_Union(rast, 1, 'MEDIAN'), 1, 1),
	ST_Value(ST_Union(rast, 1, 'STDDEV'), 1, 1)
FROM tiles;

WITH vals(ord, v) AS (
	VALUES (1, 100.0), (2, 102.0), (3, 255.0), (4, 101.0), (5, 99.0)
), tiles AS (
	SELECT ord, ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 1, 1, -1, 0, 0, 0), 1, '8BUI', v, 0) AS rast
	FROM vals
)
SELECT 'union-stats-odd-outlier',
	ST_Value(ST_Union(rast, 'MEDIAN'), 1, 1),
	round(ST_Value(ST_Union(rast, 'MEAN'), 1, 1)::numeric, 1),
	ST_Value(ST_Union(ARRAY(SELECT rast FROM tiles ORDER BY ord), 'MEDIAN'), 1, 1),
	abs(ST_Value(ST_Union(ARRAY(SELECT rast FROM tiles ORDER BY ord), 'STDDEV'), 1, 1) - 61.80809008536) < 1e-6
FROM tiles;

-- Static foreground low-stddev vs moving pixel + Welford large-offset stability.
WITH frames(ord, s, n, m, big) AS (
	VALUES
		(1, 10.0, 10.0,   0.0, 1e9 + 1.0),
		(2, 10.0, 10.0, 100.0, 1e9 + 2.0),
		(3, 10.0, 11.0,   0.0, 1e9 + 3.0),
		(4, 10.0,  9.0, 100.0, NULL::float8)
), tiles AS (
	SELECT ord,
		ST_SetValues(
			ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 2, 1, -1, 0, 0, 0), 1, '64BF', -9999, -9999),
			1, 1, 1,
			ARRAY[ARRAY[s, n], ARRAY[m, big]]::double precision[][]
		) AS rast
	FROM frames
), u AS (
	SELECT
		ST_Union(rast, ARRAY[
			ROW(1, 'MEDIAN'),
			ROW(1, 'STDDEV'),
			ROW(1, 'COUNT')
		]::unionarg[]) AS rast
	FROM tiles
)
SELECT 'union-stats-foreground-welford',
	ST_NumBands(rast),
	ST_BandPixelType(rast, 1),
	ST_BandPixelType(rast, 2),
	ST_BandPixelType(rast, 3),
	ST_Value(rast, 1, 1, 1),
	ST_Value(rast, 2, 1, 1),
	ST_Value(rast, 1, 2, 1),
	abs(ST_Value(rast, 2, 2, 1) - sqrt(0.5)) < 1e-12,
	ST_Value(rast, 1, 1, 2),
	ST_Value(rast, 2, 1, 2),
	ST_Value(rast, 1, 2, 2),
	abs(ST_Value(rast, 2, 2, 2) - sqrt(2.0 / 3.0)) < 1e-6,
	ST_DumpValues(rast, 3)
FROM u;

-- NODATA, single valid input, all-NODATA, empty/NULL, gaps, mixed pixel types.
WITH tiles(ord, rast) AS (
	VALUES
		(1, NULL::raster),
		(2, ST_MakeEmptyRaster(0, 0, 0, 0, 1, -1, 0, 0, 0)),
		(3, ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 1, 1, -1, 0, 0, 0), 1, '8BUI', 0, 0)),
		(4, ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 1, 1, -1, 0, 0, 0), 1, '8BUI', 0, 0), 1, 1, 1, 42))
)
SELECT 'union-stats-single-nodata',
	ST_Value(ST_Union(rast, 'MEDIAN'), 1, 1),
	ST_Value(ST_Union(rast, 'MEDIAN'), 2, 1) IS NULL,
	ST_Value(ST_Union(rast, 'STDDEV'), 1, 1),
	ST_Value(ST_Union(rast, 'STDDEV'), 2, 1) IS NULL,
	ST_Value(ST_Union(ARRAY(SELECT rast FROM tiles ORDER BY ord), 'MEDIAN'), 1, 1),
	ST_Value(ST_Union(ARRAY(SELECT rast FROM tiles ORDER BY ord), 'STDDEV'), 1, 1)
FROM tiles;

WITH nodata_only(rast) AS (
	VALUES
		(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 2, 1, -1, 0, 0, 0), 1, '8BUI', 255, 255)),
		(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 2, 1, -1, 0, 0, 0), 1, '32BF', -9999, -9999))
)
SELECT 'union-stats-all-nodata',
	ST_BandIsNoData(ST_Union(rast, 'MEDIAN'), 1),
	ST_Count(ST_Union(rast, 'MEDIAN'), 1),
	ST_BandIsNoData(ST_Union(rast, 'STDDEV'), 1),
	ST_Count(ST_Union(rast, 'STDDEV'), 1),
	ST_Union(NULL::raster, 'MEDIAN') IS NULL,
	ST_Union(NULL::raster, 'STDDEV') IS NULL,
	ST_Union(ARRAY[]::raster[], 'MEDIAN') IS NULL,
	ST_Union(ARRAY[]::raster[], 'STDDEV') IS NULL
FROM nodata_only;

-- Mixed band counts, mixed pixel types, non-overlapping gap, and even midpoint overflow guard.
WITH tiles(ord, rast) AS (
	VALUES
		(1, ST_AddBand(
			ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 1, 1, -1, 0, 0, 0), 1, '8BUI', 10, 0),
			2, '32BF', 1.5, -9999
		)),
		(2, ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 1, 1, -1, 0, 0, 0), 1, '64BF', 20, -9999)),
		(3, ST_AddBand(ST_MakeEmptyRaster(1, 1, 2, 1, 1, -1, 0, 0, 0), 1, '8BUI', 7, 0))
), u AS (
	SELECT ST_Union(rast, 'MEDIAN') AS med, ST_Union(rast, 'STDDEV') AS sd FROM tiles
)
SELECT 'union-stats-mixed-bands',
	ST_Width(med), ST_NumBands(med),
	ST_DumpValues(med, 1), ST_DumpValues(med, 2),
	ST_DumpValues(sd, 1), ST_DumpValues(sd, 2)
FROM u;

WITH huge(rast) AS (
	VALUES
		(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 1, 1, -1, 0, 0, 0), 1, '64BF', 1.5e308, -9999)),
		(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 1, 1, -1, 0, 0, 0), 1, '64BF', 1.7e308, -9999))
)
SELECT 'union-stats-midpoint-no-overflow',
	ST_Value(ST_Union(rast, 'MEDIAN'), 1, 1) = 1.6e308
FROM huge;

-- Valid literal NaN pixel alongside missing gap must select an unused finite NoData marker.
WITH tiles(rast) AS (
	VALUES
		(ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 1, 1, -1, 0, 0, 0), 1, '64BF', 'NaN'::float8, NULL)),
		(ST_AddBand(ST_MakeEmptyRaster(1, 1, 2, 1, 1, -1, 0, 0, 0), 1, '64BF', 5.0, NULL))
)
SELECT 'union-stats-valid-nan-gap',
	ST_Value(ST_Union(rast, 'MEDIAN'), 1, 1) = 'NaN'::float8,
	ST_Value(ST_Union(rast, 'MEDIAN'), 2, 1) IS NULL,
	ST_Value(ST_Union(rast, 'MEDIAN'), 3, 1),
	abs(ST_BandNoDataValue(ST_Union(rast, 'MEDIAN'), 1)) < 'Infinity'::float8,
	ST_Value(ST_Union(rast, 'STDDEV'), 1, 1) = 'NaN'::float8,
	ST_Value(ST_Union(rast, 'STDDEV'), 2, 1) IS NULL,
	ST_Value(ST_Union(rast, 'STDDEV'), 3, 1)
FROM tiles;

-- Window frame reuse must not mutate aggregate state.
WITH tiles(ord, rast) AS (
	VALUES
		(1, ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 1, 1, -1, 0, 0, 0), 1, '64BF', 10, -9999)),
		(2, ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 1, 1, -1, 0, 0, 0), 1, '64BF', 20, -9999)),
		(3, ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 1, 1, -1, 0, 0, 0), 1, '64BF', 30, -9999))
)
SELECT 'union-stats-window',
	ord,
	ST_Value(ST_Union(rast, 'MEDIAN') OVER (ORDER BY ord), 1, 1),
	ST_Value(ST_Union(rast, 'STDDEV') OVER (ORDER BY ord), 1, 1)
FROM tiles
ORDER BY ord;

-- Extreme finite doubles must not cancel to 0 in Welford STDDEV; non-empty 0-band inputs return NULL.
WITH extreme(ord, v) AS (
	VALUES (1, 1e308::float8), (2, -1e308::float8)
), tiles AS (
	SELECT ord, ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 1, 1, -1, 0, 0, 0), 1, '64BF', v, -9999) AS rast
	FROM extreme
)
SELECT 'union-stats-stddev-extreme',
	ST_Value(ST_Union(rast, 'STDDEV' ORDER BY ord), 1, 1) = 'Infinity'::float8,
	ST_Union(ST_MakeEmptyRaster(2, 2, 0, 2, 1, -1, 0, 0, 0), 'MEDIAN') IS NULL,
	ST_Union(ST_MakeEmptyRaster(2, 2, 0, 2, 1, -1, 0, 0, 0), 'STDDEV') IS NULL
FROM tiles;

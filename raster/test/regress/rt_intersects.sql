SET client_min_messages TO warning;

DROP TABLE IF EXISTS raster_intersects_rast;
DROP TABLE IF EXISTS raster_intersects_geom;
CREATE TABLE raster_intersects_rast (
	rid integer,
	rast raster
);
CREATE TABLE raster_intersects_geom (
	gid integer,
	geom geometry
);
CREATE OR REPLACE FUNCTION make_test_raster(rid integer, width integer DEFAULT 2, height integer DEFAULT 2, ul_x double precision DEFAULT 0, ul_y double precision DEFAULT 0, skew_x double precision DEFAULT 0, skew_y double precision DEFAULT 0)
	RETURNS void
	AS $$
	DECLARE
		x int;
		y int;
		rast raster;
	BEGIN
		rast := ST_MakeEmptyRaster(width, height, ul_x, ul_y, 1, 1, skew_x, skew_y, 0);
		rast := ST_AddBand(rast, 1, '8BUI', 1, 0);

		INSERT INTO raster_intersects_rast VALUES (rid, rast);

		RETURN;
	END;
	$$ LANGUAGE 'plpgsql';
SELECT make_test_raster(0, 2, 2, -1, -1);
SELECT make_test_raster(1, 2, 2);
SELECT make_test_raster(2, 3, 3);
DROP FUNCTION make_test_raster(integer, integer, integer, double precision, double precision, double precision, double precision);

INSERT INTO raster_intersects_rast VALUES (10, (
	SELECT
		ST_SetValue(rast, 1, 1, 1, 0)
	FROM raster_intersects_rast
	WHERE rid = 1
));
INSERT INTO raster_intersects_rast VALUES (11, (
	SELECT
		ST_SetValue(rast, 1, 2, 1, 0)
	FROM raster_intersects_rast
	WHERE rid = 1
));
INSERT INTO raster_intersects_rast VALUES (12, (
	SELECT
		ST_SetValue(
			ST_SetValue(
				ST_SetValue(rast, 1, 1, 1, 0),
				1, 2, 1, 0
			),
			1, 1, 2, 0
		)
	FROM raster_intersects_rast
	WHERE rid = 1
));
INSERT INTO raster_intersects_rast VALUES (13, (
	SELECT
		ST_SetValue(
			ST_SetValue(
				ST_SetValue(
					ST_SetValue(rast, 1, 1, 1, 0),
					1, 2, 1, 0
				),
				1, 1, 2, 0
			),
			1, 2, 2, 0
		)
	FROM raster_intersects_rast
	WHERE rid = 1
));
INSERT INTO raster_intersects_rast VALUES (14, (
	SELECT
		ST_SetUpperLeft(rast, 2, 0)
	FROM raster_intersects_rast
	WHERE rid = 1
));
INSERT INTO raster_intersects_rast VALUES (15, (
	SELECT
		ST_SetScale(
			ST_SetUpperLeft(rast, 0.1, 0.1),
			0.4, 0.4
		)
	FROM raster_intersects_rast
	WHERE rid = 1
));
INSERT INTO raster_intersects_rast VALUES (16, (
	SELECT
		ST_SetScale(
			ST_SetUpperLeft(rast, -0.1, 0.1),
			0.4, 0.4
		)
	FROM raster_intersects_rast
	WHERE rid = 1
));

INSERT INTO raster_intersects_rast VALUES (20, (
	SELECT
		ST_SetUpperLeft(rast, -2, -2)
	FROM raster_intersects_rast
	WHERE rid = 2
));
INSERT INTO raster_intersects_rast VALUES (21, (
	SELECT
		ST_SetValue(
			ST_SetValue(
				ST_SetValue(rast, 1, 1, 1, 0),
				1, 2, 2, 0
			),
			1, 3, 3, 0
		)
	FROM raster_intersects_rast
	WHERE rid = 20
));
INSERT INTO raster_intersects_rast VALUES (22, (
	SELECT
		ST_SetValue(
			ST_SetValue(
				rast, 1, 3, 2, 0
			),
			1, 2, 3, 0
		)
	FROM raster_intersects_rast
	WHERE rid = 21
));
INSERT INTO raster_intersects_rast VALUES (23, (
	SELECT
		ST_SetValue(
			ST_SetValue(
				rast, 1, 3, 1, 0
			),
			1, 1, 3, 0
		)
	FROM raster_intersects_rast
	WHERE rid = 22
));

INSERT INTO raster_intersects_rast VALUES (30, (
	SELECT
		ST_SetSkew(rast, -0.5, 0.5)
	FROM raster_intersects_rast
	WHERE rid = 2
));
INSERT INTO raster_intersects_rast VALUES (31, (
	SELECT
		ST_SetSkew(rast, -1, 1)
	FROM raster_intersects_rast
	WHERE rid = 2
));
INSERT INTO raster_intersects_rast VALUES (32, (
	SELECT
		ST_SetSkew(rast, 1, -1)
	FROM raster_intersects_rast
	WHERE rid = 2
));

SELECT
	'1.1',
	r1.rid,
	r2.rid,
	ST_Intersects(r1.rast, NULL, r2.rast, NULL)
FROM raster_intersects_rast r1
JOIN raster_intersects_rast r2
	ON r1.rid != r2.rid
WHERE r1.rid = 0;

SELECT
	'1.2',
	r1.rid,
	r2.rid,
	ST_Intersects(r1.rast, 1, r2.rast, 1)
FROM raster_intersects_rast r1
JOIN raster_intersects_rast r2
	ON r1.rid != r2.rid
WHERE r1.rid = 0;

-- The small raster fits entirely inside one pixel of the large raster.
WITH src AS (
	SELECT
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 1, 9, 1), 1, '8BUI', 8, NULL) AS small,
		ST_SetValue(
			ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 10, 10), 1, '8BUI', 8, 0),
			1, 1, 1, 0
		) AS large
)
SELECT
	label,
	ST_Intersects(a, 1, b, 1),
	ST_Intersects(b, 1, a, 1),
	ST_Intersects(a, NULL, b, NULL)
FROM src
CROSS JOIN LATERAL (VALUES
	('1.3.hole', small, large),
	('1.3.unused-nodata', ST_SetBandNoDataValue(small, 1, 0), large),
	('1.3.valid-pixel', ST_SetUpperLeft(small, 11, 9), large),
	('1.3.filled-hole', small, ST_SetValue(large, 1, 1, 1, 8)),
	('1.3.outside', ST_SetUpperLeft(small, 26, 9), large)
) AS cases(label, a, b)
ORDER BY label;

-- North-up small raster touching a valid cell along y=10, y=9.5 gap, y=10.5 overlap, and corner contact.
WITH src AS (
	SELECT
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 1, 10, 1), 1, '8BUI', 8, NULL) AS small,
		ST_SetValue(
			ST_AddBand(ST_MakeEmptyRaster(1, 2, 0, 20, 10), 1, '8BUI', 8, 0),
			1, 1, 2, 0
		) AS large
)
SELECT
	label,
	ST_Intersects(a, 1, b, 1),
	ST_Intersects(b, 1, a, 1),
	ST_Intersects(ST_Polygon(a), ST_Polygon(b))
FROM src
CROSS JOIN LATERAL (VALUES
	('1.4.gap-y9.5', ST_SetUpperLeft(small, 1, 9.5), large),
	('1.4.touch-y10', small, large),
	('1.4.touch-y10-unused-nodata', ST_SetBandNoDataValue(small, 1, 0), large),
	('1.4.overlap-y10.5', ST_SetUpperLeft(small, 1, 10.5), large),
	('1.4.corner-touch', ST_SetUpperLeft(small, -1, 0), ST_SetValue(large, 1, 1, 2, 8))
) AS cases(label, a, b)
ORDER BY label;

-- Sub-pixel gap and rotated/skewed sliver, edge, corner, and sparse live-cell intersections.
WITH cases(label, a, b) AS (
	VALUES
	(
		'1.5.gap-1/16',
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 9.9375, 1), 1, '8BUI', 8, 0),
		ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(1, 2, 0, 20, 10), 1, '8BUI', 8, 0), 1, 1, 2, 0)
	),
	(
		'1.5.rotated-area',
		ST_AddBand(ST_MakeEmptyRaster(1, 1, -0.25, 1.0625, 1, -1, 0, 0, 3857), 1, '8BUI', 7, NULL),
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 0.75, -0.75, 1, 1, 3857), 1, '8BUI', 8, NULL)
	),
	(
		'1.5.skew-edge',
		ST_AddBand(ST_MakeEmptyRaster(1, 1, -1, 1, 1, -1, 2, -1, 3857), 1, '8BUI', 7, NULL),
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 2, -1, 3857), 1, '8BUI', 8, NULL)
	),
	(
		'1.5.rotated-point',
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 0, 0, 1, 1, 3857), 1, '8BUI', 7, NULL),
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 2, -1, 3857), 1, '8BUI', 8, NULL)
	),
	(
		'1.5.sparse-inside',
		ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(12, 12, -1, 11, 1), 1, '8BUI', 0, 0), 1, 6, 6, 1),
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 10, 10), 1, '8BUI', 8, 0)
	)
)
SELECT
	label,
	ST_Intersects(a, 1, b, 1),
	ST_Intersects(b, 1, a, 1),
	ST_Intersects(ST_Polygon(a), ST_Polygon(b))
FROM cases
ORDER BY label;

-- Large-origin SAT cancellation and skewed-sliver scanline clipping cases.
WITH cancel_cases AS (
	SELECT
		format('1.6.cancel-%s-dy%s', tag, dy) AS label,
		ST_SetValue(
			ST_AddBand(ST_MakeEmptyRaster(1, 2, n, -n - 1, n + 1, n + 1, -n, n, 0), 1, '8BUI', 0, 0),
			1, 1, 2, 1
		) AS a,
		ST_AddBand(ST_MakeEmptyRaster(1, 1, n, n + dy, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0) AS b
	FROM (VALUES ('1e8', 1e8::float8), ('1e12', 1e12::float8)) AS scales(tag, n)
	CROSS JOIN generate_series(-2, 0) AS dy
),
sliver_cases AS (
	SELECT
		label,
		ST_AddBand(ST_MakeEmptyRaster(32, 1, 0, 32, 1, -32, 32, 0, 0), 1, '8BUI', 1, 0) AS a,
		ST_SetValue(
			ST_AddBand(ST_MakeEmptyRaster(32, 32, 0, 32, 1, -1, 0, 0, 0), 1, '8BUI', 0, 0),
			1, px, py, 1
		) AS b
	FROM (VALUES ('1.6.sliver-miss', 1, 32), ('1.6.sliver-hit', 32, 1)) AS pts(label, px, py)
),
all_cases AS (
	SELECT label, a, b FROM cancel_cases
	UNION ALL
	SELECT label, a, b FROM sliver_cases
)
SELECT
	label,
	ST_Intersects(a, 1, b, 1),
	ST_Intersects(b, 1, a, 1),
	ST_Intersects(ST_Polygon(a), ST_Polygon(b))
FROM all_cases
ORDER BY label;

-- point
INSERT INTO raster_intersects_geom VALUES (
	1, (
		SELECT ST_SetSRID(ST_MakePoint(0, 0), 0)
	)
), (
	2, (
		SELECT ST_SetSRID(ST_MakePoint(0.1, 0.1), 0)
	)
), (
	3, (
		SELECT ST_SetSRID(ST_MakePoint(-0.1, -0.1), 0)
	)
), (
	4, (
		SELECT ST_SetSRID(ST_MakePoint(-1, -1), 0)
	)
), (
	5, (
		SELECT ST_SetSRID(ST_MakePoint(-1.1, -1), 0)
	)
), (
	6, (
		SELECT ST_SetSRID(ST_MakePoint(-1, -1.1), 0)
	)
), (
	7, (
		SELECT ST_SetSRID(ST_MakePoint(-1.5, -1.5), 0)
	)
), (
	8, (
		SELECT ST_SetSRID(ST_MakePoint(3, 3), 0)
	)
);

-- multipoint
INSERT INTO raster_intersects_geom VALUES (
	11, (
		SELECT ST_Collect(geom) FROM raster_intersects_geom WHERE gid BETWEEN 1 AND 10
	)
), (
	12, (
		SELECT ST_Collect(geom) FROM raster_intersects_geom WHERE gid BETWEEN 3 AND 10
	)
), (
	13, (
		SELECT ST_Collect(geom) FROM raster_intersects_geom WHERE gid BETWEEN 4 AND 10
	)
), (
	14, (
		SELECT ST_Collect(geom) FROM raster_intersects_geom WHERE gid BETWEEN 5 AND 10
	)
), (
	15, (
		SELECT ST_Collect(geom) FROM raster_intersects_geom WHERE gid BETWEEN 6 AND 10
	)
);

-- linestring
INSERT INTO raster_intersects_geom VALUES (
	21, (
		SELECT ST_SetSRID(ST_MakeLine(ARRAY[
			ST_MakePoint(1, 1),
			ST_MakePoint(1, 0)
		]), 0)
	)
), (
	22, (
		SELECT ST_SetSRID(ST_MakeLine(ARRAY[
			ST_MakePoint(-1, -1),
			ST_MakePoint(1, 1),
			ST_MakePoint(1, 0)
		]), 0)
	)
), (
	23, (
		SELECT ST_SetSRID(ST_MakeLine(ARRAY[
			ST_MakePoint(-1, -1),
			ST_MakePoint(-1, 1),
			ST_MakePoint(1, 1),
			ST_MakePoint(1, -1)
		]), 0)
	)
), (
	24, (
		SELECT ST_SetSRID(ST_MakeLine(ARRAY[
			ST_MakePoint(-1.1, 1.1),
			ST_MakePoint(1.1, 1.1),
			ST_MakePoint(1.1, -1.1),
			ST_MakePoint(-1.1, -1.1),
			ST_MakePoint(-1.1, 1.1)
		]), 0)
	)
), (
	25, (
		SELECT ST_SetSRID(ST_MakeLine(ARRAY[
			ST_MakePoint(-2, 1),
			ST_MakePoint(1, 2),
			ST_MakePoint(2, -1),
			ST_MakePoint(-1, -2),
			ST_MakePoint(-2, 1)
		]), 0)
	)
), (
	26, (
		SELECT ST_SetSRID(ST_MakeLine(ARRAY[
			ST_MakePoint(-0.5, 0.5),
			ST_MakePoint(0, 0.5),
			ST_MakePoint(0, 0),
			ST_MakePoint(0, -0.5),
			ST_MakePoint(-0.5, 0.5)
		]), 0)
	)
), (
	27, (
		SELECT ST_SetSRID(ST_MakeLine(ARRAY[
			ST_MakePoint(0.5, 0.5),
			ST_MakePoint(1, 1),
			ST_MakePoint(1, 0),
			ST_MakePoint(0.5, 0.5)
		]), 0)
	)
), (
	28, (
		SELECT ST_SetSRID(ST_MakeLine(ARRAY[
			ST_MakePoint(1, 1),
			ST_MakePoint(0, 2),
			ST_MakePoint(1, 2),
			ST_MakePoint(1, 1)
		]), 0)
	)
), (
	29, (
		SELECT ST_SetSRID(ST_MakeLine(ARRAY[
			ST_MakePoint(0, 2),
			ST_MakePoint(1, 2),
			ST_MakePoint(1, 4),
			ST_MakePoint(0, 2)
		]), 0)
	)
);

-- polygon
INSERT INTO raster_intersects_geom VALUES (
	31, (
		SELECT ST_MakePolygon(geom) FROM raster_intersects_geom WHERE gid = 24
	)
), (
	32, (
		SELECT ST_MakePolygon(geom) FROM raster_intersects_geom WHERE gid = 25
	)
), (
	33, (
		SELECT ST_MakePolygon(geom) FROM raster_intersects_geom WHERE gid = 26
	)
), (
	34, (
		SELECT ST_MakePolygon(geom) FROM raster_intersects_geom WHERE gid = 27
	)
), (
	35, (
		SELECT ST_MakePolygon(geom) FROM raster_intersects_geom WHERE gid = 28
	)
), (
	36, (
		SELECT ST_MakePolygon(geom) FROM raster_intersects_geom WHERE gid = 29
	)
);

-- multipolygon
INSERT INTO raster_intersects_geom VALUES (
	41, (
		SELECT ST_Multi(ST_Union(geom)) FROM raster_intersects_geom WHERE gid BETWEEN 31 and 40
	)
), (
	42, (
		SELECT ST_Multi(ST_Union(geom)) FROM raster_intersects_geom WHERE gid BETWEEN 32 and 40
	)
), (
	43, (
		SELECT ST_Multi(ST_Union(geom)) FROM raster_intersects_geom WHERE gid BETWEEN 33 and 40
	)
), (
	44, (
		SELECT ST_Multi(ST_Union(geom)) FROM raster_intersects_geom WHERE gid BETWEEN 34 and 40
	)
), (
	45, (
		SELECT ST_Multi(ST_Union(geom)) FROM raster_intersects_geom WHERE gid BETWEEN 35 and 40
	)
), (
	46, (
		SELECT ST_Multi(ST_Union(geom)) FROM raster_intersects_geom WHERE gid BETWEEN 36 and 40
	)
);

SELECT
	'2.1',
	r1.rid,
	g1.gid,
	ST_GeometryType(g1.geom),
	ST_Intersects(r1.rast, g1.geom)
FROM raster_intersects_rast r1
CROSS JOIN raster_intersects_geom g1
WHERE r1.rid = 0;

SELECT
	'2.2',
	r1.rid,
	g1.gid,
	ST_GeometryType(g1.geom),
	ST_Intersects(g1.geom, r1.rast)
FROM raster_intersects_rast r1
CROSS JOIN raster_intersects_geom g1
WHERE r1.rid = 0;

SELECT
	'2.3',
	r1.rid,
	g1.gid,
	ST_GeometryType(g1.geom),
	ST_Intersects(r1.rast, g1.geom)
FROM raster_intersects_rast r1
CROSS JOIN raster_intersects_geom g1
WHERE r1.rid = 2;

SELECT
	'2.4',
	r1.rid,
	g1.gid,
	ST_GeometryType(g1.geom),
	ST_Intersects(g1.geom, r1.rast)
FROM raster_intersects_rast r1
CROSS JOIN raster_intersects_geom g1
WHERE r1.rid = 2;

SELECT
	'2.5',
	r1.rid,
	g1.gid,
	ST_GeometryType(g1.geom),
	ST_Intersects(r1.rast, g1.geom, 1)
FROM raster_intersects_rast r1
CROSS JOIN raster_intersects_geom g1
WHERE r1.rid = 0;

SELECT
	'2.6',
	r1.rid,
	g1.gid,
	ST_GeometryType(g1.geom),
	ST_Intersects(r1.rast, g1.geom, 1)
FROM raster_intersects_rast r1
CROSS JOIN raster_intersects_geom g1
WHERE r1.rid = 2;

CREATE INDEX raster_intersects_geom_idx ON raster_intersects_geom USING gist (geom);
ANALYZE raster_intersects_rast (rid);
ANALYZE raster_intersects_geom (geom);
SET enable_seqscan = off;

CREATE OR REPLACE FUNCTION raster_intersects_plan_has(query text, pattern text)
	RETURNS boolean AS $$
	DECLARE
		exp text;
	BEGIN
		IF current_setting('server_version_num')::integer >= 140000 THEN
			PERFORM set_config('enable_memoize', 'off', true);
		END IF;

		FOR exp IN EXECUTE 'EXPLAIN (COSTS OFF) ' || query LOOP
			IF exp ~ pattern THEN
				RETURN TRUE;
			END IF;
		END LOOP;
		RETURN FALSE;
	END;
	$$ LANGUAGE 'plpgsql';

SELECT
	'#4463.1',
	raster_intersects_plan_has(
		'SELECT g1.gid FROM raster_intersects_geom g1 JOIN raster_intersects_rast r1 ON ST_Intersects(g1.geom, r1.rast) WHERE r1.rid = 0',
		'Index Cond: .*geom && .*r1[.]rast.*geometry'
	);

SELECT
	'#4463.2',
	raster_intersects_plan_has(
		'SELECT g1.gid FROM raster_intersects_geom g1 JOIN raster_intersects_rast r1 ON ST_Intersects(r1.rast, g1.geom) WHERE r1.rid = 0',
		'Index Cond: .*geom && .*r1[.]rast.*geometry'
	);

RESET enable_seqscan;
DROP FUNCTION raster_intersects_plan_has(text, text);

-- Edge cases for raster-raster ST_Intersects: both NULL positions, no-band, invalid band index, one-sided bands, mixed SRIDs
SET client_min_messages TO notice;
WITH r AS (
	SELECT
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '8BUI', 1, 0) AS r1,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1), 1, '8BUI', 1, 0) AS r2,
		ST_MakeEmptyRaster(2, 2, 0, 0, 1) AS noband
)
SELECT
	'3.1',
	ST_Intersects(NULL::raster, 1, r2, 1),
	ST_Intersects(r1, 1, NULL::raster, 1),
	ST_Intersects(noband, 1, r2, 1),
	ST_Intersects(r1, 1, noband, 1),
	ST_Intersects(r1, 0, r2, 1),
	ST_Intersects(r1, 2, r2, 1),
	ST_Intersects(r1, 1, r2, 0),
	ST_Intersects(r1, 1, r2, 2),
	ST_Intersects(r1, 1, r2, NULL),
	ST_Intersects(r1, NULL, r2, 1)
FROM r;

DO $$
DECLARE
	r1 raster := ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 4326), 1, '8BUI', 1, 0);
	r2 raster := ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 3857), 1, '8BUI', 1, 0);
BEGIN
	PERFORM ST_Intersects(r1, 1, r2, 1);
EXCEPTION WHEN OTHERS THEN
	RAISE NOTICE '3.2.intersects: %', SQLERRM;
END $$;
SET client_min_messages TO warning;

DROP TABLE IF EXISTS raster_intersects_rast;
DROP TABLE IF EXISTS raster_intersects_geom;

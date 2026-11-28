--set client_min_messages to DEBUG3;
SELECT 'geography_by_name', ST_AsGeobuf(q, 'g') IS NOT NULL
FROM (SELECT 'POINT(1 2)'::geography AS g, 1 AS id) AS q;
SELECT 'T1', encode(ST_AsGeobuf(q, 'geom'), 'base64')
    FROM (SELECT ST_MakePoint(1.1, 2.1) AS geom) AS q;
SELECT 'T2', encode(ST_AsGeobuf(q, 'geom'), 'base64')
    FROM (SELECT 'test' as test_str, 1 as test_pos_int, -1 as test_neg_int, 1.1 as test_numeric, 1.1::float as test_float, ST_MakeLine(ST_MakePoint(1,1), ST_MakePoint(2,2)) as geom) AS q;
SELECT 'T3', encode(ST_AsGeobuf(q, 'geom'), 'base64')
    FROM (SELECT ST_GeomFromText('POLYGON((0 0,0 1,1 1,1 0,0 0))') as geom) AS q;
SELECT 'T4', encode(ST_AsGeobuf(q, 'geom'), 'base64')
    FROM (SELECT ST_GeomFromText('POLYGON((0 0,0 5,5 5,5 0,0 0), (1 1,1 2,2 2,2 1,1 1))') as geom) AS q;
SELECT 'T5', encode(ST_AsGeobuf(q, 'geom'), 'base64')
    FROM (SELECT ST_GeomFromText('MULTIPOINT (10 40, 40 30, 20 20, 30 10)') as geom) AS q;
SELECT 'T6', encode(ST_AsGeobuf(q, 'geom'), 'base64')
    FROM (SELECT ST_GeomFromText('MULTILINESTRING ((10 10, 20 20, 10 40), (40 40, 30 30, 40 20, 30 10))') as geom) AS q;
SELECT 'T7', encode(ST_AsGeobuf(q, 'geom'), 'base64')
    FROM (SELECT ST_GeomFromText('MULTIPOLYGON (((40 40, 20 45, 45 30, 40 40)), ((20 35, 10 30, 10 10, 30 5, 45 20, 20 35), (30 20, 20 15, 20 25, 30 20)))') as geom) AS q;
SELECT 'T8', encode(ST_AsGeobuf(q, 'geom'), 'base64')
    FROM (SELECT ST_GeomFromText('GEOMETRYCOLLECTION(POINT(4 6),LINESTRING(4 6,7 10))') as geom) AS q;
SELECT 'T9', encode(ST_AsGeobuf(q, 'geom'), 'base64')
    FROM (SELECT ST_MakePoint(1, 2, 3) as geom) AS q;
SELECT 'T10', encode(ST_AsGeobuf(q), 'base64')
    FROM (SELECT ST_MakePoint(1, 2, 3) as geom) AS q;

WITH geom AS (
	SELECT 'TRIANGLE((0 0, 1 1, 0 1, 0 0))'::geometry geom
	union all
	SELECT 'TIN(((0 0, 1 1, 0 1, 0 0)))'::geometry geom
	union all
	SELECT 'TRIANGLE EMPTY'::geometry geom
)
select '#4399', 'ST_AsGeobuf', ST_AsGeobuf(geom.*)::text from geom;

SELECT '#4916.a', ST_AsGeobuf(NULL::pg_class, 'g') over (order by b)
FROM (VALUES ('POINT(0 0)'::geometry, 'A0006', 300),
	         ('POINT(1 1)'::geometry, 'A0006', 302)) t(g, a, b);

SELECT '#4916.b', ST_AsGeobuf(NULL::pg_class) over (order by b)
FROM (VALUES ('POINT(0 0)'::geometry, 'A0006', 300),
	         ('POINT(1 1)'::geometry, 'A0006', 302)) t(g, a, b);

-- NULL rows are skipped by ST_AsGeobuf
CREATE TEMP TABLE geobuf_null_row (id int, geom geometry);
INSERT INTO geobuf_null_row VALUES (1, 'POINT(1 1)'), (2, 'POINT(2 2)'), (3, 'POINT(3 3)');
SELECT 'null_row.a', ST_AsGeobuf(NULL::geobuf_null_row) IS NULL;
SELECT 'null_row.b', ST_AsGeobuf(CASE WHEN id = 2 THEN NULL::geobuf_null_row ELSE t END) =
	(SELECT ST_AsGeobuf(t) FROM geobuf_null_row t WHERE id <> 2)
FROM geobuf_null_row t;
SELECT 'null_row.c', ST_AsGeobuf(CASE WHEN id = 3 THEN NULL::geobuf_null_row ELSE t END) =
	(SELECT ST_AsGeobuf(t) FROM geobuf_null_row t WHERE id <> 3)
FROM geobuf_null_row t;
DROP TABLE geobuf_null_row;

SELECT 'T11', encode(ST_AsGeobuf(q, 'geom'), 'base64')
    FROM (SELECT 1::bigint AS geom) AS q;

-- Reject rows with a different record layout instead of deforming them
-- through the first row's cached descriptor.
DO $$
DECLARE
    error_message text;
BEGIN
    BEGIN
        PERFORM ST_AsGeobuf(v.r)
        FROM (
            SELECT ROW('POINT(0 0)'::geometry, 1::integer) AS r
            UNION ALL
            SELECT ROW(1::integer, 'POINT(1 1)'::geometry)
        ) AS v;
    EXCEPTION WHEN SQLSTATE 'XX000' THEN
        GET STACKED DIAGNOSTICS error_message = MESSAGE_TEXT;
        IF error_message <> 'geobuf_agg_transfn: all rows must share the same column layout' THEN
            RAISE;
        END IF;
        RETURN;
    END;
    RAISE EXCEPTION 'Geobuf accepted rows with different record layouts';
END;
$$;

-- Reject named composite types altered mid-aggregate.
CREATE TYPE pg_temp.gb_mut AS (geom geometry, n int4);
CREATE FUNCTION pg_temp.gb_flip() RETURNS int LANGUAGE sql VOLATILE
    AS 'ALTER TYPE pg_temp.gb_mut ALTER ATTRIBUTE geom TYPE bigint; SELECT 1';
DO $$
DECLARE
    error_message text;
BEGIN
    BEGIN
        PERFORM ST_AsGeobuf(q.r) FROM (
            SELECT CASE WHEN i = 2 THEN pg_temp.gb_flip() END AS a,
                   ('(' || CASE WHEN i < 2 THEN '010100000000000000000000000000000000000000' ELSE '1' END || ',1)')::pg_temp.gb_mut AS r
            FROM generate_series(1, 3) i OFFSET 0
        ) q;
    EXCEPTION WHEN SQLSTATE 'XX000' THEN
        GET STACKED DIAGNOSTICS error_message = MESSAGE_TEXT;
        IF error_message <> 'geobuf_agg_transfn: all rows must share the same column layout' THEN
            RAISE;
        END IF;
        RETURN;
    END;
    RAISE EXCEPTION 'Geobuf accepted mid-aggregate ALTER TYPE';
END;
$$;
DROP FUNCTION pg_temp.gb_flip();
DROP TYPE pg_temp.gb_mut;

-- Empty polygon rings from hex WKB must not underflow the encoded point count.
WITH geom AS (
    SELECT '01030000000100000000000000'::geometry AS geom
)
SELECT 'empty_polygon_ring', encode(ST_AsGeobuf(q, 'geom'), 'hex')
FROM (SELECT geom FROM geom) AS q;

WITH geom AS (
    SELECT '0103000000020000000500000000000000000000000000000000000000000000000000f03f0000000000000000000000000000f03f000000000000f03f00000000000000000000000000000000000000000000000000000000000000000000000000000000'::geometry AS geom
)
SELECT 'empty_hole_ring', encode(ST_AsGeobuf(q, 'geom'), 'hex')
FROM (SELECT geom FROM geom) AS q;

WITH geom AS (
    SELECT '01060000000100000001030000000100000000000000'::geometry AS geom
)
SELECT 'empty_multipolygon_ring', encode(ST_AsGeobuf(q, 'geom'), 'hex')
FROM (SELECT geom FROM geom) AS q;

-- 4D (ZM) geometries announce len * 4 coordinates: x, y, z and m of every vertex must be written.
SELECT 'zm_point', encode(ST_AsGeobuf(q, 'geom'), 'hex')
FROM (SELECT 'POINT ZM (1 2 3 4)'::geometry AS geom) AS q;
SELECT 'zm_line', encode(ST_AsGeobuf(q, 'geom'), 'hex')
FROM (SELECT 'LINESTRING ZM (1 2 3 4, 5 6 7 8, 9 10 11 12)'::geometry AS geom) AS q;
SELECT 'zm_polygon', encode(ST_AsGeobuf(q, 'geom'), 'hex')
FROM (SELECT 'POLYGON ZM ((0 0 1 2, 0 5 1 2, 5 5 1 2, 0 0 1 2), (1 1 1 2, 1 2 1 2, 2 2 1 2, 1 1 1 2))'::geometry AS geom) AS q;
SELECT 'zm_multipoint', encode(ST_AsGeobuf(q, 'geom'), 'hex')
FROM (SELECT 'MULTIPOINT ZM ((1 2 3 4), (5 6 7 8))'::geometry AS geom) AS q;
SELECT 'z_multipoint', encode(ST_AsGeobuf(q, 'geom'), 'hex')
FROM (SELECT 'MULTIPOINT Z ((1 2 3), (4 5 6))'::geometry AS geom) AS q;

-- MULTIPOINT members that are EMPTY are skipped; duplicate members are kept.
SELECT 'mpoint_empty_member', encode(ST_AsGeobuf(q, 'geom'), 'hex')
FROM (SELECT 'MULTIPOINT (EMPTY, (1 2))'::geometry AS geom) AS q;
SELECT 'mpoint_all_empty', encode(ST_AsGeobuf(q, 'geom'), 'hex')
FROM (SELECT 'MULTIPOINT (EMPTY, EMPTY)'::geometry AS geom) AS q;
SELECT 'mpoint_duplicate', encode(ST_AsGeobuf(q, 'geom'), 'hex')
FROM (SELECT 'MULTIPOINT ((1 2), (1 2))'::geometry AS geom) AS q;

-- The most negative int8 property value must not overflow while taking its magnitude.
SELECT 'int8_min_property', encode(ST_AsGeobuf(q, 'geom'), 'hex')
FROM (SELECT 'POINT (1 2)'::geometry AS geom, (-9223372036854775807 - 1)::int8 AS v) AS q;

-- Cumulative window aggregation must retain the first-row layout across frames.
SELECT 'window_ok', count(*)
FROM (
	SELECT ST_AsGeobuf(q, 'geom') OVER (ORDER BY q.id) AS buf
	FROM (VALUES (1, 'POINT(0 0)'::geometry, 'a'), (2, 'POINT(1 1)'::geometry, 'b')) AS q(id, geom, label)
) w
WHERE buf IS NOT NULL;

SELECT 'window_flip', count(buf)
FROM (
	SELECT ST_AsGeobuf(CASE WHEN i = 1 THEN ROW('POINT(0 0)'::geometry, 1) ELSE ROW('POINT(1 1)'::geometry, 'x'::text) END) OVER (ORDER BY i) AS buf
	FROM generate_series(1, 2) i
) w;

-- Precision must reset to default 6 across cumulative window frames.
SELECT 'geobuf_precision_window_eq',
       (SELECT buf FROM (
           SELECT q.id, ST_AsGeobuf(q, 'geom') OVER (ORDER BY q.id) AS buf
           FROM (VALUES
               (1, 'POINT ZM (1.1 2.22 3.333 4)'::geometry),
               (2, 'POINT ZM (1.111111 2.222222 3.333333 4)'::geometry)
           ) AS q(id, geom)
       ) w WHERE id = 2)
       = (SELECT ST_AsGeobuf(q, 'geom')
          FROM (VALUES
              (1, 'POINT ZM (1.1 2.22 3.333 4)'::geometry),
              (2, 'POINT ZM (1.111111 2.222222 3.333333 4)'::geometry)
          ) AS q(id, geom));
-- Domains whose names resemble built-in types must use their base type's
-- Datum representation when encoding properties.
CREATE SCHEMA geobuf_test;
CREATE DOMAIN geobuf_test.int2 AS text;
CREATE DOMAIN geobuf_test.int4 AS text;
CREATE DOMAIN geobuf_test.int8 AS text;
CREATE DOMAIN geobuf_test.float4 AS text;
CREATE DOMAIN geobuf_test.float8 AS text;
WITH q AS (
    SELECT 'POINT(1 1)'::geometry AS geom,
           'small'::geobuf_test.int2 AS val_int2,
           'medium'::geobuf_test.int4 AS val_int4,
           'large'::geobuf_test.int8 AS val_int8,
           'single'::geobuf_test.float4 AS val_float4,
           'double'::geobuf_test.float8 AS val_float8
),
q_text AS (
    SELECT geom, val_int2::text AS val_int2, val_int4::text AS val_int4,
           val_int8::text AS val_int8, val_float4::text AS val_float4,
           val_float8::text AS val_float8
    FROM q
)
SELECT 'domain_type_dispatch', ST_AsGeobuf(q, 'geom') = ST_AsGeobuf(q_text, 'geom')
FROM q, q_text;
DROP DOMAIN geobuf_test.int2;
DROP DOMAIN geobuf_test.int4;
DROP DOMAIN geobuf_test.int8;
DROP DOMAIN geobuf_test.float4;
DROP DOMAIN geobuf_test.float8;
DROP SCHEMA geobuf_test;

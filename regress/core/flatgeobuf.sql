--set client_min_messages to DEBUG3;
set timezone to UTC;
select ST_FromFlatGeobufToTable('public', 'flatgeobuf_t1', (select ST_AsFlatGeobuf(q) fgb from (select null::geometry) q));

select '--- Null geometry ---';

-- single row null geometry
select 'T1', id, ST_AsText(geom) from ST_FromFlatGeobuf(null::flatgeobuf_t1, (
    select ST_AsFlatGeobuf(q) fgb from (select null::geometry) q)
);

-- no data (should result in header only FlatGeobuf)
--select 'T2', id, ST_AsText(geom) from ST_FromFlatGeobuf(null::flatgeobuf_t1, (
--    select ST_AsFlatGeobuf(q) fgb from (select null::geometry limit 0) q)
--);

select '--- Geometry roundtrips ---';

-- 2D Point
select 'P1', id, ST_AsText(geom) from ST_FromFlatGeobuf(null::flatgeobuf_t1, (
    select ST_AsFlatGeobuf(q) fgb from (select ST_MakePoint(1.1, 2.1)) q)
);
-- 3D Point
select 'P2', id, ST_AsText(geom) from ST_FromFlatGeobuf(null::flatgeobuf_t1, (
    select ST_AsFlatGeobuf(q) fgb from (select ST_MakePoint(1.1, 2.11, 3.2)) q)
);
-- 4D Point
select 'P3', id, ST_AsText(geom) from ST_FromFlatGeobuf(null::flatgeobuf_t1, (
    select ST_AsFlatGeobuf(q) fgb from (select ST_MakePoint(1.1, 2.12, 3.2, 4.3)) q)
);
-- 2D Point with SRID
select 'P4', id, ST_AsEWKT(geom) from ST_FromFlatGeobuf(null::flatgeobuf_t1, (
    select ST_AsFlatGeobuf(q) fgb from (select ST_SetSRID(ST_MakePoint(-71.1043443253471, 42.3150676015829),4326)) q)
);
-- 2D Point with SRID and index
select 'P5', id, ST_AsEWKT(geom) from ST_FromFlatGeobuf(null::flatgeobuf_t1, (
    select ST_AsFlatGeobuf(q, true) fgb from (select ST_SetSRID(ST_MakePoint(-71.1043443253471, 42.3150676015829),4326)) q)
);
-- Empty Point
select 'P6', id, ST_AsEWKT(geom) from ST_FromFlatGeobuf(null::flatgeobuf_t1, (
    select ST_AsFlatGeobuf(q, true) fgb from (select ST_GeomFromText('POINT EMPTY')) q)
);

-- 2D LineString
select 'L1', id, ST_AsText(geom) from ST_FromFlatGeobuf(null::flatgeobuf_t1, (
    select ST_AsFlatGeobuf(q) fgb from (select ST_MakeLine(ST_MakePoint(1, 2), ST_MakePoint(3, 4))) q)
);
-- 3D LineString
select 'L2', id, ST_AsText(geom) from ST_FromFlatGeobuf(null::flatgeobuf_t1, (
    select ST_AsFlatGeobuf(q) fgb from (select ST_MakeLine(ST_MakePoint(1, 2, 3), ST_MakePoint(3, 4, 5))) q)
);
-- 4D LineString
select 'L3', id, ST_AsText(geom) from ST_FromFlatGeobuf(null::flatgeobuf_t1, (
    select ST_AsFlatGeobuf(q) fgb from (select ST_MakeLine(ST_MakePoint(1, 2, 3, 5), ST_MakePoint(3, 4, 5, 6))) q)
);

-- 2D Polygon
select 'P1', id, ST_AsText(geom) from ST_FromFlatGeobuf(null::flatgeobuf_t1, (
    select ST_AsFlatGeobuf(q) fgb from (select ST_Polygon('LINESTRING(75 29, 77 29, 77 29, 75 29)'::geometry, 4326)) q)
);

-- 2D Polygon with hole
select 'P2', id, ST_AsText(geom) from ST_FromFlatGeobuf(null::flatgeobuf_t1, (
    select ST_AsFlatGeobuf(q) from (select
        'POLYGON ((35 10, 45 45, 15 40, 10 20, 35 10), (20 30, 35 35, 30 20, 20 30))'::geometry
    ) q)
);

-- 2D MultiPoint
select 'MP1', id, ST_AsText(geom) from ST_FromFlatGeobuf(null::flatgeobuf_t1, (
    select ST_AsFlatGeobuf(q) from (select
        'MULTIPOINT (10 40, 40 30, 20 20, 30 10)'::geometry
    ) q)
);

-- 2D MultiLineString
select 'ML1', id, ST_AsText(geom) from ST_FromFlatGeobuf(null::flatgeobuf_t1, (
    select ST_AsFlatGeobuf(q) from (select
        'MULTILINESTRING ((10 10, 20 20, 10 40), (40 40, 30 30, 40 20, 30 10))'::geometry
    ) q)
);

-- 2D MultiPolygon
select 'MP1', id, ST_AsText(geom) from ST_FromFlatGeobuf(null::flatgeobuf_t1, (
    select ST_AsFlatGeobuf(q) from (select
        'MULTIPOLYGON (((40 40, 20 45, 45 30, 40 40)), ((20 35, 10 30, 10 10, 30 5, 45 20, 20 35), (30 20, 20 15, 20 25, 30 20)))'::geometry
    ) q)
);

-- 2D GeometryCollection
select 'GC1', id, ST_AsText(geom) from ST_FromFlatGeobuf(null::flatgeobuf_t1, (
    select ST_AsFlatGeobuf(q) from (select
        'GEOMETRYCOLLECTION (POINT (40 10), LINESTRING (10 10, 20 20, 10 40), POLYGON ((40 40, 20 45, 45 30, 40 40)))'::geometry
    ) q)
);

select '--- Multiple rows ---';

-- Multiple 2D points
select 'P1', id, ST_AsText(geom) from ST_FromFlatGeobuf(null::flatgeobuf_t1, (
    select ST_AsFlatGeobuf(q) from (values
        ('POINT (1 2)'::geometry),
        ('POINT (3 4)'::geometry)
    ) q)
);

-- Multiple 2D points and a polygon
select 'PL1', id, ST_AsText(geom) from ST_FromFlatGeobuf(null::flatgeobuf_t1, (
    select ST_AsFlatGeobuf(q) from (values
        ('POINT (1 2)'::geometry),
        ('POINT (3 4)'::geometry),
        ('POLYGON ((35 10, 45 45, 15 40, 10 20, 35 10), (20 30, 35 35, 30 20, 20 30))'::geometry)
    ) q)
);

select '--- Attribute roundtrips ---';

select ST_FromFlatGeobufToTable('public', 'flatgeobuf_a1', (select ST_AsFlatGeobuf(q) fgb from (select
        null::geometry,
        null::boolean as bool_1,
        null::integer as int_1,
        null::integer as int_2,
        null::smallint as smallint_1,
        null::bigint as bigint_1,
        null::real as float_1,
        null::double precision as double_1,
        null::timestamptz as timestamptz_1,
        'hello'::text as string_1
    ) q));
select 'A1', id, ST_AsText(geom), bool_1, int_1, int_2, smallint_1, bigint_1, float_1, double_1, timestamptz_1, string_1 from ST_FromFlatGeobuf(null::flatgeobuf_a1, (
    select ST_AsFlatGeobuf(q) fgb from (select
        null::geometry,
        true::boolean as bool_1,
        1::integer as int_1,
        2::integer as int_2,
        3::smallint as smallint_1,
        4::bigint as bigint_1,
        1.2::real as float_1,
        1.3::double precision as double_1,
        '2016-06-22 20:44:52.134125-07'::timestamptz as timestamptz_1,
        'hello'::text as string_1
    ) q)
);

select '--- Invalid datetime detection ---';
select 'DT1' from ST_FromFlatGeobuf(null::flatgeobuf_a1, (
    select decode(replace(encode(ST_AsFlatGeobuf(q), 'hex'),
        '323031362d30362d32332030333a34343a35322e3133343132352b3030',
        '3939393939393939393939393939393939393939393939393939393939'), 'hex')
    from (select null::geometry, true::boolean as bool_1, 1::integer as int_1,
        2::integer as int_2, 3::smallint as smallint_1, 4::bigint as bigint_1,
        1.2::real as float_1, 1.3::double precision as double_1,
        '2016-06-22 20:44:52.134125-07'::timestamptz as timestamptz_1,
        'hello'::text as string_1) q));

-- Special timestamps have no broken-down date fields.
SELECT 'DT-infinity', timestamptz_1 FROM ST_FromFlatGeobuf(NULL::flatgeobuf_a1, (
    SELECT decode(replace(encode(ST_AsFlatGeobuf(q), 'hex'),
        '323031362d30362d32332030333a34343a35322e3133343132352b3030',
        encode(convert_to(rpad('infinity', 29, ' '), 'UTF8'), 'hex')), 'hex')
    FROM (SELECT NULL::geometry, true::boolean AS bool_1, 1::integer AS int_1,
        2::integer AS int_2, 3::smallint AS smallint_1, 4::bigint AS bigint_1,
        1.2::real AS float_1, 1.3::double precision AS double_1,
        '2016-06-22 20:44:52.134125-07'::timestamptz AS timestamptz_1,
        'hello'::text AS string_1) q));

DO $$ BEGIN
    PERFORM ST_AsFlatGeobuf(q) FROM (
        SELECT ST_MakePoint(0, 0) AS geom, 'infinity'::timestamptz AS ts
    ) q;
    RAISE EXCEPTION 'ST_AsFlatGeobuf accepted an infinite timestamp';
EXCEPTION WHEN SQLSTATE '22008' THEN NULL;
END $$;

select '--- Exotic roundtrips ---';

-- 2D Point geometry at column index 2
select ST_FromFlatGeobufToTable('public', 'flatgeobuf_e1', (select ST_AsFlatGeobuf(q) fgb from (select
        true::boolean as bool_1,
        ST_MakePoint(1.1, 2.1),
        false::boolean as bool_2
    ) q));
select 'E1', id, bool_1, ST_AsText(geom), bool_2 from ST_FromFlatGeobuf(null::flatgeobuf_e1, (
    select ST_AsFlatGeobuf(q) fgb from (select
        true::boolean as bool_1,
        ST_MakePoint(1.1, 2.1),
        false::boolean as bool_2
    ) q)
);

select '--- Type mismatch detection ---';

-- The first two output fields are decoded as int4 fid and geometry.
create type flatgeobuf_bad_fid as (fid text, geom geometry);
create type flatgeobuf_bad_geom as (fid integer, geom text);
create domain flatgeobuf_fid_domain as integer;
create domain flatgeobuf_geom_domain as geometry;
create type flatgeobuf_domain_fields as (fid flatgeobuf_fid_domain, geom flatgeobuf_geom_domain);
select 'FM1' from ST_FromFlatGeobuf(null::flatgeobuf_bad_fid, (
    select ST_AsFlatGeobuf(q) from (select ST_MakePoint(1, 2)) q));
select 'FM2' from ST_FromFlatGeobuf(null::flatgeobuf_bad_geom, (
    select ST_AsFlatGeobuf(q) from (select ST_MakePoint(1, 2)) q));
select 'FM3', fid, ST_AsText(geom) from ST_FromFlatGeobuf(null::flatgeobuf_domain_fields, (
    select ST_AsFlatGeobuf(q) from (select ST_MakePoint(1, 2)) q));
drop type flatgeobuf_bad_fid;
drop type flatgeobuf_bad_geom;
drop type flatgeobuf_domain_fields;
drop domain flatgeobuf_fid_domain;
drop domain flatgeobuf_geom_domain;

-- Setup: a long (bigint) column and a text column in separate tables
select ST_FromFlatGeobufToTable('public', 'flatgeobuf_mm_long', (select ST_AsFlatGeobuf(q) fgb from (select
    null::geometry, null::bigint as val) q));
select ST_FromFlatGeobufToTable('public', 'flatgeobuf_mm_text', (select ST_AsFlatGeobuf(q) fgb from (select
    null::geometry, null::text as val) q));
select ST_FromFlatGeobufToTable('public', 'flatgeobuf_mm_twocols', (select ST_AsFlatGeobuf(q) fgb from (select
    null::geometry, null::bigint as val1, null::bigint as val2) q));

-- Type mismatch: file has bigint (long), target expects text
select 'MM1' from ST_FromFlatGeobuf(null::flatgeobuf_mm_text, (
    select ST_AsFlatGeobuf(q) fgb from (select null::geometry, 42::bigint as val) q));

-- Count mismatch: file has 2 property columns, target type has 1
select 'MM2' from ST_FromFlatGeobuf(null::flatgeobuf_mm_long, (
    select ST_AsFlatGeobuf(q) fgb from (select null::geometry, 42::bigint as val1, 43::bigint as val2) q));

select '--- Malformed input detection ---';

-- Magic bytes plus a truncated size prefix.
select 'MI1' from ST_FromFlatGeobuf(null::flatgeobuf_t1, decode('6667620366676201010203', 'hex'));

-- Valid magic bytes plus a header size prefix that exceeds the remaining input.
select 'MI2' from ST_FromFlatGeobuf(null::flatgeobuf_t1, decode('6667620366676201ffffffff', 'hex'));

-- NULL bytea input should be handled by STRICT rather than reaching the C decoder.
select 'MI3', count(*) from ST_FromFlatGeobuf(null::flatgeobuf_t1, null::bytea);

select '--- Quoted identifiers ---';

-- Verify that special characters in column names are properly quoted
select ST_FromFlatGeobufToTable('public', 'flatgeobuf_qi', (
    select ST_AsFlatGeobuf(q) from (
        select null::geometry, null::text as "col name; with special--chars"
    ) q
));
select 'QI1' where exists (
    select 1 from information_schema.columns
    where table_schema = 'public'
      and table_name = 'flatgeobuf_qi'
      and column_name = 'col name; with special--chars'
);
select 'QI2' where exists (
    select 1 from information_schema.tables
    where table_schema = 'public' and table_name = 'flatgeobuf_t1'
);

drop table if exists public.flatgeobuf_t1;
drop table if exists public.flatgeobuf_a1;
drop table if exists public.flatgeobuf_e1;
drop table if exists public.flatgeobuf_qi;
drop table if exists public.flatgeobuf_mm_long;
drop table if exists public.flatgeobuf_mm_text;
drop table if exists public.flatgeobuf_mm_twocols;

-- https://trac.osgeo.org/postgis/ticket/6147
-- NULL rows are skipped by ST_AsFlatGeobuf
CREATE TEMP TABLE fgb_null_row (id int, geom geometry);
INSERT INTO fgb_null_row VALUES (1, 'POINT(1 1)'), (2, 'POINT(2 2)'), (3, 'POINT(3 3)');
SELECT '#6147.a', ST_AsFlatGeobuf(NULL::fgb_null_row) IS NULL;
SELECT '#6147.b', ST_AsFlatGeobuf(CASE WHEN id = 2 THEN NULL::fgb_null_row ELSE t END) =
	(SELECT ST_AsFlatGeobuf(t) FROM fgb_null_row t WHERE id <> 2)
FROM fgb_null_row t;
SELECT '#6147.c', ST_AsFlatGeobuf(CASE WHEN id = 1 THEN NULL::fgb_null_row ELSE t END) =
	(SELECT ST_AsFlatGeobuf(t) FROM fgb_null_row t WHERE id <> 1)
FROM fgb_null_row t;
DROP TABLE fgb_null_row;

-- NULL values of a non-row type are still rejected
SELECT '#6147.d', ST_AsFlatGeobuf(NULL::int);
select 'TG1', ST_AsFlatGeobuf(q, false, 'geom') from (select 1::bigint as geom) q;

-- Reject rows with a different record layout instead of deforming them
-- through the first row's cached descriptor.
DO $$
DECLARE
    error_message text;
BEGIN
    BEGIN
        PERFORM ST_AsFlatGeobuf(v.r)
        FROM (
            SELECT ROW('POINT(0 0)'::geometry, 1::integer) AS r
            UNION ALL
            SELECT ROW(1::integer, 'POINT(1 1)'::geometry)
        ) AS v;
    EXCEPTION WHEN SQLSTATE 'XX000' THEN
        GET STACKED DIAGNOSTICS error_message = MESSAGE_TEXT;
        IF error_message <> 'flatgeobuf_agg_transfn: all rows must share the same column layout' THEN
            RAISE;
        END IF;
        RETURN;
    END;
    RAISE EXCEPTION 'FlatGeobuf accepted rows with different record layouts';
END;
$$;

-- Reject named composite types altered mid-aggregate, including flip-and-back.
CREATE TYPE pg_temp.fgb_mut AS (geom geometry, n int4);
CREATE FUNCTION pg_temp.fgb_flip() RETURNS int LANGUAGE sql VOLATILE
    AS 'ALTER TYPE pg_temp.fgb_mut ALTER ATTRIBUTE geom TYPE bigint; SELECT 1';
CREATE FUNCTION pg_temp.fgb_flip_back() RETURNS int LANGUAGE sql VOLATILE
    AS 'ALTER TYPE pg_temp.fgb_mut ALTER ATTRIBUTE geom TYPE bigint; ALTER TYPE pg_temp.fgb_mut ALTER ATTRIBUTE geom TYPE geometry; SELECT 1';
DO $$
DECLARE
    error_message text;
BEGIN
    BEGIN
        PERFORM ST_AsFlatGeobuf(q.r) FROM (
            SELECT CASE WHEN i = 2 THEN pg_temp.fgb_flip() END AS a,
                   ('(' || CASE WHEN i < 2 THEN '010100000000000000000000000000000000000000' ELSE '1' END || ',1)')::pg_temp.fgb_mut AS r
            FROM generate_series(1, 3) i OFFSET 0
        ) q;
    EXCEPTION WHEN SQLSTATE 'XX000' THEN
        GET STACKED DIAGNOSTICS error_message = MESSAGE_TEXT;
        IF error_message <> 'flatgeobuf_agg_transfn: all rows must share the same column layout' THEN
            RAISE;
        END IF;
        RETURN;
    END;
    RAISE EXCEPTION 'FlatGeobuf accepted mid-aggregate ALTER TYPE';
END;
$$;
ALTER TYPE pg_temp.fgb_mut ALTER ATTRIBUTE geom TYPE geometry;
DO $$
DECLARE
    error_message text;
BEGIN
    BEGIN
        PERFORM ST_AsFlatGeobuf(q.r) FROM (
            SELECT CASE WHEN i = 2 THEN pg_temp.fgb_flip_back() END AS a,
                   '(010100000000000000000000000000000000000000,1)'::pg_temp.fgb_mut AS r
            FROM generate_series(1, 3) i OFFSET 0
        ) q;
    EXCEPTION WHEN SQLSTATE 'XX000' THEN
        GET STACKED DIAGNOSTICS error_message = MESSAGE_TEXT;
        IF error_message <> 'flatgeobuf_agg_transfn: all rows must share the same column layout' THEN
            RAISE;
        END IF;
        RETURN;
    END;
    RAISE EXCEPTION 'FlatGeobuf accepted mid-aggregate flip-and-back ALTER TYPE';
END;
$$;
DROP FUNCTION pg_temp.fgb_flip();
DROP FUNCTION pg_temp.fgb_flip_back();
DROP TYPE pg_temp.fgb_mut;

-- Property indexes advance across NULL values, and varchar values are encoded.
CREATE TEMP TABLE fgb_property_roundtrip (
    id integer, geom geometry, before_null integer, null_value text,
    after_null integer, varchar_value varchar
);
INSERT INTO fgb_property_roundtrip
SELECT * FROM ST_FromFlatGeobuf(NULL::fgb_property_roundtrip, (
    SELECT ST_AsFlatGeobuf(q) FROM (
        SELECT ST_MakePoint(1, 2) AS geom, 11::integer AS before_null,
            NULL::text AS null_value, 33::integer AS after_null,
            'value'::varchar AS varchar_value
    ) AS q
));
SELECT 'FG1', before_null, null_value IS NULL, after_null, varchar_value
FROM fgb_property_roundtrip;
DROP TABLE fgb_property_roundtrip;

-- A row with no properties must not inherit the preceding feature's values.
CREATE TEMP TABLE fgb_all_null_properties (
    id integer, geom geometry, leading_null text, value integer
);
INSERT INTO fgb_all_null_properties
SELECT * FROM ST_FromFlatGeobuf(NULL::fgb_all_null_properties,
    (SELECT ST_AsFlatGeobuf(q) FROM (VALUES
        ('POINT(1 1)'::geometry, NULL::text, 10),
        ('POINT(2 2)'::geometry, NULL::text, NULL::integer)
    ) AS q(geom, leading_null, value)));
SELECT 'FG2', id, leading_null IS NULL, value
FROM fgb_all_null_properties;
DROP TABLE fgb_all_null_properties;

-- Temporal values use ISO strings so they can round-trip through a string column.
CREATE TEMP TABLE fgb_a3_roundtrip (
    id integer, geom geometry, date_value date, time_value time,
    timestamp_value timestamp
);
INSERT INTO fgb_a3_roundtrip
SELECT * FROM ST_FromFlatGeobuf(NULL::fgb_a3_roundtrip, (
    SELECT ST_AsFlatGeobuf(q) FROM (VALUES
        ('POINT(1 1)'::geometry, '2020-01-02'::date, '03:04:05'::time,
            '2020-01-02 03:04:05'::timestamp),
        ('POINT(2 2)'::geometry, NULL::date, NULL::time, NULL::timestamp)
    ) AS q(geom, date_value, time_value, timestamp_value)
));
SELECT 'FG_A3', date_value, time_value, timestamp_value
FROM fgb_a3_roundtrip ORDER BY id;
DROP TABLE fgb_a3_roundtrip;

-- Non-NULL jsonb and bytea values remain unsupported.
DO $$
DECLARE
    type_sql text;
BEGIN
    FOREACH type_sql IN ARRAY ARRAY['jsonb', 'bytea'] LOOP
        BEGIN
            IF type_sql = 'jsonb' THEN
                EXECUTE 'SELECT ST_AsFlatGeobuf(q) FROM '
                    '(SELECT ST_MakePoint(0, 0) AS geom, ''{}''::jsonb AS value) q';
            ELSE
                EXECUTE 'SELECT ST_AsFlatGeobuf(q) FROM '
                    '(SELECT ST_MakePoint(0, 0) AS geom, decode(''00'', ''hex'') AS value) q';
            END IF;
            RAISE EXCEPTION 'ST_AsFlatGeobuf accepted property type %', type_sql;
        EXCEPTION WHEN OTHERS THEN
            IF SQLERRM LIKE 'ST_AsFlatGeobuf accepted property type %' THEN
                RAISE;
            END IF;
            IF SQLERRM NOT LIKE '%column type not supported%' THEN
                RAISE;
            END IF;
        END;
    END LOOP;
END $$;

SELECT 'FG_GEOGRAPHY', ST_AsFlatGeobuf(q, false, 'g') IS NOT NULL
FROM (SELECT 'POINT(1 2)'::geography AS g, 1 AS id) q;

CREATE TEMP TABLE fgb_id_int2 (id smallint, geom geometry);
INSERT INTO fgb_id_int2
SELECT * FROM ST_FromFlatGeobuf(NULL::fgb_id_int2,
    (SELECT ST_AsFlatGeobuf(q) FROM (SELECT 'POINT(1 1)'::geometry AS geom) q));
SELECT 'FG_ID_INT2', id FROM fgb_id_int2;

CREATE TEMP TABLE fgb_id_int8 (id bigint, geom geometry);
INSERT INTO fgb_id_int8
SELECT * FROM ST_FromFlatGeobuf(NULL::fgb_id_int8,
    (SELECT ST_AsFlatGeobuf(q) FROM (SELECT 'POINT(1 1)'::geometry AS geom) q));
SELECT 'FG_ID_INT8', id FROM fgb_id_int8;

SELECT 'FG3', ST_AsFlatGeobuf(q) IS NOT NULL FROM (
    SELECT NULL::geometry, '2026-01-01 00:00:00+00'::timestamptz AS supported_value
) q;

-- DateTime properties are converted to the target PostgreSQL type.
SET TIME ZONE 'UTC';
CREATE TEMP TABLE fgb_datetime_date (id integer, geom geometry, value date);
SELECT 'FG4', value FROM ST_FromFlatGeobuf(NULL::fgb_datetime_date, (
    SELECT ST_AsFlatGeobuf(q) FROM (
        SELECT 'POINT(1 1)'::geometry AS geom,
            '2020-01-02 03:04:05+00'::timestamptz AS value
    ) q
));
CREATE TEMP TABLE fgb_datetime_time (id integer, geom geometry, value time);
SELECT 'FG5', value FROM ST_FromFlatGeobuf(NULL::fgb_datetime_time, (
    SELECT ST_AsFlatGeobuf(q) FROM (
        SELECT 'POINT(1 1)'::geometry AS geom,
            '2020-01-02 03:04:05+00'::timestamptz AS value
    ) q
));
CREATE TEMP TABLE fgb_datetime_timestamp (id integer, geom geometry, value timestamp);
SELECT 'FG6', value FROM ST_FromFlatGeobuf(NULL::fgb_datetime_timestamp, (
    SELECT ST_AsFlatGeobuf(q) FROM (
        SELECT 'POINT(1 1)'::geometry AS geom,
            '2020-01-02 03:04:05+00'::timestamptz AS value
    ) q
));
DROP TABLE fgb_datetime_date, fgb_datetime_time, fgb_datetime_timestamp;
RESET TIME ZONE;

-- Cumulative window aggregation must retain the first-row layout across frames.
SELECT 'fgb_window_ok', count(*)
FROM (
	SELECT ST_AsFlatGeobuf(q, false, 'geom') OVER (ORDER BY q.id) AS buf
	FROM (VALUES (1, 'POINT(0 0)'::geometry, 'a'), (2, 'POINT(1 1)'::geometry, 'b')) AS q(id, geom, label)
) w
WHERE buf IS NOT NULL;

SELECT 'fgb_window_flip', count(buf)
FROM (
	SELECT ST_AsFlatGeobuf(CASE WHEN i = 1 THEN ROW('POINT(0 0)'::geometry, 1) ELSE ROW('POINT(1 1)'::geometry, 'x'::text) END, false, 'f1') OVER (ORDER BY i) AS buf
	FROM generate_series(1, 2) i
) w;

-- Indexed cumulative window aggregation must preserve prior frame buffers.
SELECT 'fgb_indexed_window_eq',
       (SELECT buf FROM (
           SELECT q.id, ST_AsFlatGeobuf(q, true, 'geom') OVER (ORDER BY q.id) AS buf
           FROM (VALUES (1, 'POINT(0 0)'::geometry, 'a'), (2, 'POINT(1 1)'::geometry, 'b')) AS q(id, geom, label)
       ) w WHERE id = 2)
       = (SELECT ST_AsFlatGeobuf(q, true, 'geom')
          FROM (VALUES (1, 'POINT(0 0)'::geometry, 'a'), (2, 'POINT(1 1)'::geometry, 'b')) AS q(id, geom, label));

-- Analyzing a table while its rows are aggregated does not change their layout.
CREATE TABLE row_inval_fgb AS
SELECT i AS id, ST_MakePoint(i, i) AS geom FROM generate_series(1, 3) i;
CREATE FUNCTION row_inval_fgb_analyze(int) RETURNS bool LANGUAGE plpgsql VOLATILE
AS $$ BEGIN IF $1 = 2 THEN ANALYZE row_inval_fgb; END IF; RETURN true; END $$;
SELECT 'row_inval_fgb', ST_AsFlatGeobuf(t) IS NOT NULL
FROM row_inval_fgb t WHERE row_inval_fgb_analyze(id);
DROP FUNCTION row_inval_fgb_analyze(int);

-- Neither does a GRANT on one of its columns, which rewrites the pg_attribute tuple.
CREATE FUNCTION row_inval_fgb_grant(int) RETURNS bool LANGUAGE plpgsql VOLATILE
AS $$ BEGIN IF $1 = 2 THEN GRANT SELECT (id) ON row_inval_fgb TO PUBLIC; END IF; RETURN true; END $$;
SELECT 'row_grant_fgb', ST_AsFlatGeobuf(t) IS NOT NULL
FROM row_inval_fgb t WHERE row_inval_fgb_grant(id);
DROP FUNCTION row_inval_fgb_grant(int);
DROP TABLE row_inval_fgb;

-- Flip-and-flip-back on a temp table rowtype must still be rejected.
CREATE TEMP TABLE row_flip_fgb (geom geometry, n int4);
CREATE FUNCTION pg_temp.row_flip_fgb_make(i int) RETURNS pg_temp.row_flip_fgb
LANGUAGE plpgsql VOLATILE AS $$
DECLARE r record;
BEGIN
	IF i = 2 THEN
		ALTER TABLE pg_temp.row_flip_fgb ALTER COLUMN geom TYPE int8 USING 1;
		EXECUTE 'SELECT (280267669825::int8, 1::int4)::pg_temp.row_flip_fgb AS v' INTO r;
		ALTER TABLE pg_temp.row_flip_fgb ALTER COLUMN geom TYPE geometry USING NULL;
		RETURN r.v;
	END IF;
	RETURN ('POINT(0 0)'::geometry, i)::pg_temp.row_flip_fgb;
END $$;
SELECT length(ST_AsFlatGeobuf(pg_temp.row_flip_fgb_make(i)))
FROM generate_series(1, 2) i;
DROP FUNCTION pg_temp.row_flip_fgb_make(int);
DROP TABLE pg_temp.row_flip_fgb;

-- Flip-and-flip-back on a virtual generated column (PG 18+) must also be rejected.
CREATE TABLE row_virtual_flip_res (ok bool);
DO $$
DECLARE
	old_ctm text;
	rejected bool := false;
BEGIN
	IF current_setting('server_version_num')::int < 180000 THEN
		INSERT INTO row_virtual_flip_res VALUES (true);
		RETURN;
	END IF;
	IF EXISTS (SELECT 1 FROM pg_settings WHERE name = 'composite_type_mismatch') THEN
		old_ctm := current_setting('composite_type_mismatch');
		PERFORM set_config('composite_type_mismatch', 'disabled', true);
	END IF;
	EXECUTE 'CREATE TEMP TABLE row_vflip_fgb (geom geometry, n int GENERATED ALWAYS AS (1) VIRTUAL)';
	EXECUTE $ddl$
		CREATE FUNCTION pg_temp.row_vflip_fgb_make(i int) RETURNS pg_temp.row_vflip_fgb
		LANGUAGE plpgsql VOLATILE AS $fn$
		DECLARE r record;
		BEGIN
			IF i = 2 THEN
				ALTER TABLE pg_temp.row_vflip_fgb ALTER COLUMN n TYPE bigint;
				EXECUTE 'SELECT (ST_Point(0,0), 2::bigint)::pg_temp.row_vflip_fgb AS v' INTO r;
				ALTER TABLE pg_temp.row_vflip_fgb ALTER COLUMN n TYPE int;
				RETURN r.v;
			END IF;
			RETURN (ST_Point(0,0), i)::pg_temp.row_vflip_fgb;
		END $fn$
	$ddl$;
	BEGIN
		EXECUTE 'SELECT length(ST_AsFlatGeobuf(pg_temp.row_vflip_fgb_make(i))) FROM generate_series(1, 2) i';
	EXCEPTION WHEN others THEN
		rejected := SQLERRM LIKE '%all rows must share the same column layout%';
	END;
	IF old_ctm IS NOT NULL THEN
		PERFORM set_config('composite_type_mismatch', old_ctm, true);
	END IF;
	EXECUTE 'DROP FUNCTION pg_temp.row_vflip_fgb_make(int)';
	EXECUTE 'DROP TABLE pg_temp.row_vflip_fgb';
	INSERT INTO row_virtual_flip_res VALUES (rejected);
END $$;
SELECT 'row_virtual_flip_fgb', ok FROM row_virtual_flip_res;
DROP TABLE row_virtual_flip_res;

-- Savepoint + ANALYZE in a window aggregate cursor must keep matching unchanged attributes.
BEGIN;
CREATE TEMP TABLE row_sp_fgb (id int, geom geometry);
INSERT INTO row_sp_fgb VALUES (1, ST_MakePoint(1, 1)), (2, ST_MakePoint(2, 2));
DECLARE c_sp_fgb NO SCROLL CURSOR FOR
	SELECT 'row_sp_fgb', ST_AsFlatGeobuf(t, false, 'geom') OVER (ORDER BY id ROWS UNBOUNDED PRECEDING) IS NOT NULL
	FROM row_sp_fgb t;
FETCH 1 FROM c_sp_fgb;
CREATE TEMP TABLE row_sp_fgb_other (n int);
SAVEPOINT s_sp_fgb;
ROLLBACK TO SAVEPOINT s_sp_fgb;
ANALYZE row_sp_fgb;
FETCH 1 FROM c_sp_fgb;
ROLLBACK;

-- Rolled-back DDL subtransaction restoring pg_attribute identities must still be rejected.
CREATE TEMP TABLE row_rb_fgb (geom geometry, val int4);
CREATE FUNCTION pg_temp.row_rb_fgb_make(i int) RETURNS pg_temp.row_rb_fgb
LANGUAGE plpgsql VOLATILE AS $$
DECLARE
	r record;
BEGIN
	IF i = 2 THEN
		BEGIN
			ALTER TABLE pg_temp.row_rb_fgb ALTER COLUMN val TYPE float4 USING 1.5;
			EXECUTE 'SELECT (''POINT(0 0)''::geometry, 1.5::float4)::pg_temp.row_rb_fgb AS v' INTO r;
			RAISE EXCEPTION 'rollback ddl';
		EXCEPTION WHEN OTHERS THEN
			NULL;
		END;
		RETURN r.v;
	END IF;
	RETURN ('POINT(0 0)'::geometry, i)::pg_temp.row_rb_fgb;
END $$;
SELECT length(ST_AsFlatGeobuf(pg_temp.row_rb_fgb_make(i)))
FROM generate_series(1, 2) i;
DROP FUNCTION pg_temp.row_rb_fgb_make(int);
DROP TABLE pg_temp.row_rb_fgb;

-- Mixed named rowtypes with matching (geom, val) and a rolled-back DDL subtransaction must still be rejected.
CREATE TEMP TABLE row_rb_mix_a_fgb (geom geometry, val int4);
CREATE TEMP TABLE row_rb_mix_fgb (geom geometry, val int4);
CREATE FUNCTION pg_temp.row_rb_mix_fgb_make(i int) RETURNS record
LANGUAGE plpgsql VOLATILE AS $$
DECLARE
	r record;
BEGIN
	IF i = 2 THEN
		BEGIN
			ALTER TABLE pg_temp.row_rb_mix_fgb ALTER COLUMN val TYPE float4 USING 1.5;
			EXECUTE 'SELECT (''POINT(0 0)''::geometry, 1.5::float4)::pg_temp.row_rb_mix_fgb AS v' INTO r;
			RAISE EXCEPTION 'rollback ddl';
		EXCEPTION WHEN OTHERS THEN
			NULL;
		END;
		RETURN r.v;
	END IF;
	RETURN ('POINT(0 0)'::geometry, i::int4)::pg_temp.row_rb_mix_a_fgb;
END $$;
SELECT length(ST_AsFlatGeobuf(pg_temp.row_rb_mix_fgb_make(i)))
FROM generate_series(1, 2) i;
DROP FUNCTION pg_temp.row_rb_mix_fgb_make(int);
DROP TABLE row_rb_mix_fgb;
DROP TABLE row_rb_mix_a_fgb;

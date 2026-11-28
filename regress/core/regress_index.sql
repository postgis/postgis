--- build a larger database
\i :regdir/core/regress_lots_of_points.sql

--- test some of the searching capabilities

CREATE OR REPLACE FUNCTION qnodes(q text) RETURNS text
LANGUAGE 'plpgsql' AS
$$
DECLARE
  exp TEXT;
  mat TEXT[];
  ret TEXT[];
BEGIN
  FOR exp IN EXECUTE 'EXPLAIN ' || q
  LOOP
    --RAISE NOTICE 'EXP: %', exp;
    mat := regexp_matches(exp, ' *(?:-> *)?(.*Scan)');
    --RAISE NOTICE 'MAT: %', mat;
    IF mat IS NOT NULL THEN
      ret := array_append(ret, mat[1]);
    END IF;
    --RAISE NOTICE 'RET: %', ret;
  END LOOP;
  RETURN array_to_string(ret,',');
END;
$$;

-- GiST index

CREATE INDEX quick_gist on test using gist (the_geom);

set enable_indexscan = off;
set enable_bitmapscan = off;
set enable_seqscan = on;

SELECT 'scan_idx', qnodes('select * from test where the_geom && ST_MakePoint(0,0)');
 select num,ST_astext(the_geom) from test where the_geom && 'BOX3D(125 125,135 135)'::box3d order by num;

set enable_indexscan = on;
set enable_bitmapscan = off;
set enable_seqscan = off;

SELECT 'scan_seq', qnodes('select * from test where the_geom && ST_MakePoint(0,0)');
 select num,ST_astext(the_geom) from test where the_geom && 'BOX3D(125 125,135 135)'::box3d order by num;

-- An EMPTY or NaN box is contained by every box. On a multi-page GiST
-- index, @ must return these rows as a sequential scan does, also when
-- the query envelope does not touch the other keys on their pages.
-- One EMPTY and one NaN row among 2000 points:
CREATE TABLE test_gist_idx_2d_empty AS
SELECT i AS id, ST_SetSRID(ST_MakePoint(100 + (i % 50) / 50.0, 100 + (i / 50) / 50.0), 4326) AS geom
FROM generate_series(0, 1999) i;
INSERT INTO test_gist_idx_2d_empty VALUES
  (2000, ST_SetSRID('POINT EMPTY'::geometry, 4326)),
  (2001, ST_SetSRID(ST_MakePoint('NaN', 'NaN'), 4326));
CREATE INDEX test_gist_idx_2d_empty_gist ON test_gist_idx_2d_empty USING gist (geom);
SELECT 'gist 2d @ empty far', qnodes('select * from test_gist_idx_2d_empty where geom @ ST_MakeEnvelope(0,0,1,1,4326)'), count(*) FROM test_gist_idx_2d_empty WHERE geom @ ST_MakeEnvelope(0,0,1,1,4326);
SELECT 'gist 2d @ empty near', qnodes('select * from test_gist_idx_2d_empty where geom @ ST_MakeEnvelope(100,100,101,101,4326)'), count(*) FROM test_gist_idx_2d_empty WHERE geom @ ST_MakeEnvelope(100,100,101,101,4326);
-- 1000 EMPTY and NaN rows, so that some index pages hold only empty keys:
INSERT INTO test_gist_idx_2d_empty
SELECT 2001 + i, CASE WHEN i % 2 = 0 THEN ST_SetSRID('POINT EMPTY'::geometry, 4326) ELSE ST_SetSRID(ST_MakePoint('NaN', 'NaN'), 4326) END
FROM generate_series(1, 998) i;
REINDEX INDEX test_gist_idx_2d_empty_gist;
SELECT 'gist 2d @ empty pages far', qnodes('select * from test_gist_idx_2d_empty where geom @ ST_MakeEnvelope(0,0,1,1,4326)'), count(*) FROM test_gist_idx_2d_empty WHERE geom @ ST_MakeEnvelope(0,0,1,1,4326);
SELECT 'gist 2d @ empty pages near', qnodes('select * from test_gist_idx_2d_empty where geom @ ST_MakeEnvelope(100,100,101,101,4326)'), count(*) FROM test_gist_idx_2d_empty WHERE geom @ ST_MakeEnvelope(100,100,101,101,4326);
-- Compression gives the NaN axis float-limit bounds. Recheck must
-- keep the point when its X coordinate is in range and reject it otherwise.
INSERT INTO test_gist_idx_2d_empty VALUES (3000, ST_SetSRID(ST_MakePoint(10, 'NaN'), 4326));
SELECT 'gist 2d @ partial NaN',
       qnodes('select * from test_gist_idx_2d_empty where geom @ ST_MakeEnvelope(9,0,11,1,4326)'),
       count(*) FILTER (WHERE id = 3000)
FROM test_gist_idx_2d_empty WHERE geom @ ST_MakeEnvelope(9,0,11,1,4326);
SELECT 'gist 2d @ partial NaN outside', count(*) FILTER (WHERE id = 3000)
FROM test_gist_idx_2d_empty WHERE geom @ ST_MakeEnvelope(0,0,1,1,4326);
DROP TABLE test_gist_idx_2d_empty;

-- Finite geometries outside the float range have clamped GiST leaf bounds.
-- Their internal keys must remain searchable for overlap queries. Exercise
-- both sorted index builds and incremental insertion into an existing index.
CREATE TABLE test_gist_idx_2d_limit_sorted AS
SELECT i AS id, ST_MakePoint('1e39'::float8, '1e39'::float8) AS geom
FROM generate_series(1, 5000) i;
CREATE INDEX test_gist_idx_2d_limit_sorted_gist ON test_gist_idx_2d_limit_sorted USING gist (geom);
SELECT 'gist 2d && float limit sorted', qnodes('select * from test_gist_idx_2d_limit_sorted where geom && ST_MakePoint(''1e39''::float8, ''1e39''::float8)'), count(*) FROM test_gist_idx_2d_limit_sorted WHERE geom && ST_MakePoint('1e39'::float8, '1e39'::float8);
DROP TABLE test_gist_idx_2d_limit_sorted;

CREATE TABLE test_gist_idx_2d_limit_random (id int, geom geometry);
CREATE INDEX test_gist_idx_2d_limit_random_gist ON test_gist_idx_2d_limit_random USING gist (geom);
INSERT INTO test_gist_idx_2d_limit_random
SELECT i, ST_MakePoint('1e39'::float8, '1e39'::float8)
FROM generate_series(1, 5000) i
ORDER BY (i * 7919) % 5000;
SELECT 'gist 2d && float limit random', qnodes('select * from test_gist_idx_2d_limit_random where geom && ST_MakePoint(''1e39''::float8, ''1e39''::float8)'), count(*) FROM test_gist_idx_2d_limit_random WHERE geom && ST_MakePoint('1e39'::float8, '1e39'::float8);
DROP TABLE test_gist_idx_2d_limit_random;

CREATE FUNCTION estimate_error(qry text, tol int)
RETURNS text
LANGUAGE 'plpgsql' VOLATILE AS $$
DECLARE
  anl TEXT; -- analisys
  err INT; -- absolute difference between planned and actual rows
  est INT; -- estimated count
  act INT; -- actual count
  mat TEXT[];
BEGIN

  -- TODO: rewrite using json output ?
  EXECUTE 'EXPLAIN ANALYZE ' || qry INTO anl;

  SELECT regexp_matches(anl, E' rows=([0-9]*) .* rows=([0-9\.]*) ')
  INTO mat;

  est := mat[1];
  act := mat[2]::numeric::integer;

  err = abs(est-act);

  RETURN act || '+-' || tol || ':' || coalesce(
    nullif((err < tol)::text,'false'),
    'false:'||err::text
    );

END;
$$;

-- There are 50000 points in the table with full extent being
-- BOX(0.001693 0.000185,999.968899 999.997026)
CREATE TABLE sample_queries AS
SELECT 1 as id, 5 as tol, 'ST_MakeEnvelope(125,125,135,135)' as box
 UNION ALL
SELECT 2, 60, 'ST_MakeEnvelope(0,0,135,135)'
 UNION ALL
SELECT 3, 500, 'ST_MakeEnvelope(0,0,500,500)'
 UNION ALL
SELECT 4, 600, 'ST_MakeEnvelope(0,0,1000,1000)'
;

-- We raise the statistics target to the limit
ALTER TABLE test ALTER COLUMN the_geom SET STATISTICS 10000;

ANALYZE test;

SELECT '&&', id, estimate_error(
  'select num from test where the_geom && ' || box, tol )
  FROM sample_queries ORDER BY id;

-- Test selectivity estimation of functional indexes

CREATE INDEX expressional_gist on test using gist ( st_centroid(the_geom) );
ANALYZE test;

SELECT 'expr &&', id, estimate_error(
  'select num from test where st_centroid(the_geom) && ' || box, tol )
  FROM sample_queries ORDER BY id;

DROP TABLE test;
DROP TABLE sample_queries;

DROP FUNCTION estimate_error(text, int);

DROP FUNCTION qnodes(text);

set enable_indexscan = on;
set enable_bitmapscan = on;
set enable_seqscan = on;

-- _ST_SortableHash is a work around Postgres parallel sort requiring recalculation of abbreviated keys.
select '_st_sortablehash', _ST_SortableHash('POINT(0 0)'), _ST_SortableHash('SRID=4326;POINT(0 0)'), _ST_SortableHash('SRID=3857;POINT(0 0)');

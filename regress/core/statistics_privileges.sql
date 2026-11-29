-- Direct summaries and non-leakproof estimates must respect RLS.
CREATE ROLE statspriv_reader;
CREATE FUNCTION statspriv_estimate() RETURNS bigint LANGUAGE plpgsql AS $$
DECLARE plan json;
BEGIN
  EXECUTE 'EXPLAIN (FORMAT JSON) SELECT * FROM statspriv_secret WHERE ST_Intersects(geom, ST_MakeEnvelope(1, 1, 100000, 100000, 4326))' INTO plan;
  RETURN (plan->0->'Plan'->>'Plan Rows')::bigint;
END
$$;
CREATE FUNCTION statspriv_join_estimate() RETURNS bigint LANGUAGE plpgsql AS $$
DECLARE plan json;
BEGIN
  EXECUTE 'EXPLAIN (FORMAT JSON) SELECT * FROM statspriv_secret a JOIN statspriv_secret b ON ST_Intersects(a.geom, b.geom)' INTO plan;
  RETURN (plan->0->'Plan'->>'Plan Rows')::bigint;
END
$$;
CREATE TABLE statspriv_secret (geom geometry);
INSERT INTO statspriv_secret
SELECT ST_SetSRID(ST_MakePoint(i, i), 4326)
FROM generate_series(1, 100000) AS i;
CREATE INDEX statspriv_secret_gix ON statspriv_secret USING gist (geom);
ANALYZE statspriv_secret;
ALTER TABLE statspriv_secret ENABLE ROW LEVEL SECURITY;
CREATE POLICY statspriv_hide_rows ON statspriv_secret
  FOR SELECT TO statspriv_reader USING (ST_X(geom) < 50000);
GRANT SELECT ON statspriv_secret TO statspriv_reader;

-- Column SELECT is enough for direct summaries when RLS is absent.
CREATE TABLE statspriv_column (geom geometry, secret text);
INSERT INTO statspriv_column VALUES (ST_MakePoint(1, 2), 'hidden');
ANALYZE statspriv_column;
GRANT SELECT (geom) ON statspriv_column TO statspriv_reader;

-- No SELECT privilege must deny direct access.
CREATE TABLE statspriv_private (geom geometry);
INSERT INTO statspriv_private VALUES (ST_MakePoint(3, 4));
ANALYZE statspriv_private;

SET jit = off;
SET ROLE statspriv_reader;
SELECT count(*) FROM statspriv_secret;
SELECT 'RLS stats';
SELECT _postgis_stats('statspriv_secret'::regclass, 'geom');
SELECT 'RLS index extent';
SELECT _postgis_index_extent('statspriv_secret'::regclass, 'geom');
SELECT 'RLS estimated extent';
SELECT ST_EstimatedExtent('public', 'statspriv_secret', 'geom');
SELECT 'RLS direct selectivity';
SELECT _postgis_selectivity('statspriv_secret'::regclass, 'geom', ST_MakeEnvelope(1, 1, 2, 2, 4326));
SELECT 'Column stats';
SELECT _postgis_stats('statspriv_column'::regclass, 'geom');
SELECT 'Unprivileged stats';
SELECT _postgis_stats('statspriv_private'::regclass, 'geom');
SELECT statspriv_estimate() < 100;
-- The non-leakproof join predicate uses the default selectivity under RLS.
SELECT statspriv_join_estimate() < 2000000;
RESET ROLE;
-- The owner can use the histogram. The default would estimate 10 million rows.
SELECT statspriv_join_estimate() > 10000000;
DROP FUNCTION statspriv_estimate();
DROP FUNCTION statspriv_join_estimate();
DROP TABLE statspriv_secret, statspriv_column, statspriv_private;
DROP ROLE statspriv_reader;

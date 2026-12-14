SET client_min_messages TO WARNING;
SELECT topology.CreateTopology('ee_stats', 0) IS NOT NULL;

-- A parent population and a disjoint inherited population.
CREATE TABLE ee_stats_features(id integer);
SELECT topology.AddTopoGeometryColumn('ee_stats', 'ee_stats_features', 'tg', 'POINT');
CREATE TABLE ee_stats_child() INHERITS (ee_stats_features);
INSERT INTO ee_stats_features VALUES
  (1, topology.toTopoGeom('POINT(1 2)'::geometry, 'ee_stats', 1));
INSERT INTO ee_stats_child VALUES
  (2, topology.toTopoGeom('POINT(30 40)'::geometry, 'ee_stats', 1));

-- Upgrading a layer imported by 3.7 can leave a topology ID in a former NULL.
INSERT INTO ee_stats_features SELECT 3, ROW((tg).topology_id, NULL, NULL, NULL)::topology.TopoGeometry
  FROM ONLY ee_stats_features WHERE id = 1;
-- Other incomplete values must still fail validation.
SELECT topology._stats_bbox(ROW(1, NULL, 1, 1)::topology.TopoGeometry);

-- Two registered layer columns on the same table must select their own object.
SELECT topology.AddTopoGeometryColumn('ee_stats', 'ee_stats_features', 'other_tg', 'POINT');
UPDATE ONLY ee_stats_features SET other_tg = topology.toTopoGeom('POINT(-40 -50)'::geometry, 'ee_stats', 2);
SELECT '#2074.before_analyze', ST_EstimatedExtent('ee_stats_features', 'tg') IS NULL;
ANALYZE ee_stats_features;
SELECT '#2074.only_parent', ST_EstimatedExtent('public', 'ee_stats_features', 'tg', true);
SELECT '#2074.inherited',
  ST_AsText(ST_BoundingDiagonal(ST_EstimatedExtent('public', 'ee_stats_features', 'tg', false)), 0) =
    CASE WHEN current_setting('server_version_num')::int >= 150000
      THEN 'LINESTRING(1 2,30 40)' ELSE 'LINESTRING(1 2,1 2)' END;
SELECT '#2074.other_column', ST_EstimatedExtent('ee_stats_features', 'other_tg');

-- The lookup reuses collected statistics until ANALYZE refreshes them.
UPDATE ONLY ee_stats_features SET tg = topology.toTopoGeom('POINT(6 7)'::geometry, 'ee_stats', 1) WHERE id = 1;
SELECT '#2074.cached', ST_EstimatedExtent('public', 'ee_stats_features', 'tg', true);
ANALYZE ee_stats_features;
SELECT '#2074.refreshed', ST_EstimatedExtent('public', 'ee_stats_features', 'tg', true);

CREATE TABLE ee_stats_partitioned(id integer) PARTITION BY LIST (id);
CREATE TABLE ee_stats_partition PARTITION OF ee_stats_partitioned FOR VALUES IN (1);
SELECT topology.AddTopoGeometryColumn('ee_stats', 'ee_stats_partitioned', 'tg', 'POINT');
INSERT INTO ee_stats_partitioned VALUES
  (1, topology.toTopoGeom('POINT(11 12)'::geometry, 'ee_stats', 3));
ANALYZE ee_stats_partitioned;
SELECT '#2074.partitioned', ST_EstimatedExtent('ee_stats_partitioned', 'tg');
SELECT '#2074.partitioned_only_parent',
  ST_EstimatedExtent('public', 'ee_stats_partitioned', 'tg', true) IS NULL;

-- Existing layers can use a manually created object with an arbitrary name.
-- An object with the expected name and attribute number on another table must be ignored.
DROP STATISTICS ee_stats.topogeo_bbox_1;
ALTER STATISTICS ee_stats.topogeo_bbox_3 RENAME TO topogeo_bbox_1;
CREATE STATISTICS ee_manual ON (topology._stats_bbox(tg)) FROM ee_stats_features;
ANALYZE ee_stats_features;
SELECT '#2074.manual', ST_EstimatedExtent('public', 'ee_stats_features', 'tg', true),
  (ST_XMax(ST_EstimatedExtent('ee_stats_features', 'tg')) > 25) =
    (current_setting('server_version_num')::int >= 150000);

-- A NULL histogram for one expression must not hide the next one.
DROP STATISTICS ee_manual, ee_stats.topogeo_bbox_2;
UPDATE ONLY ee_stats_features SET tg = NULL;
CREATE STATISTICS ee_pair ON (topology._stats_bbox(tg)), (topology._stats_bbox(other_tg))
  FROM ee_stats_features;
ANALYZE ee_stats_features;
SELECT '#2074.pair', ST_EstimatedExtent('public', 'ee_stats_features', 'tg', true) IS NULL,
  ST_EstimatedExtent('public', 'ee_stats_features', 'other_tg', true);

-- An ordinary temp table can be looked up both implicitly and via pg_temp.
SELECT repeat('e', 63) AS long_name \gset
CREATE TEMP TABLE :"long_name" (id integer);
SELECT topology.AddTopoGeometryColumn('ee_stats', :'long_name'::regclass, :'long_name', 'POINT');
INSERT INTO :"long_name" VALUES
  (1, topology.toTopoGeom('POINT(-8 -9)'::geometry, 'ee_stats', 4));
ANALYZE :"long_name";
SELECT '#2074.pg_temp', ST_EstimatedExtent('pg_temp', :'long_name', :'long_name'),
  ST_EstimatedExtent(:'long_name', :'long_name');
SELECT '#2074.strict', ST_EstimatedExtent('pg_temp', :'long_name', NULL) IS NULL;

-- A disabled object retains the old parent histogram. Neither population
-- should use it in preference to a newly analyzed object.
CREATE TABLE ee_stats_priority (id integer);
SELECT topology.AddTopoGeometryColumn('ee_stats', 'ee_stats_priority', 'tg', 'POINT') IS NOT NULL;
INSERT INTO ee_stats_priority VALUES
  (1, topology.toTopoGeom('POINT(1 2)'::geometry, 'ee_stats', 5));
ANALYZE ee_stats_priority;
ALTER STATISTICS ee_stats.topogeo_bbox_5 SET STATISTICS 0;
UPDATE ee_stats_priority SET tg = topology.toTopoGeom('POINT(3 4)'::geometry, 'ee_stats', 5);
CREATE TABLE ee_stats_priority_child () INHERITS (ee_stats_priority);
INSERT INTO ee_stats_priority_child VALUES
  (2, topology.toTopoGeom('POINT(30 40)'::geometry, 'ee_stats', 5));
CREATE STATISTICS ee_priority_second ON (topology._stats_bbox(tg)) FROM ee_stats_priority;
ANALYZE ee_stats_priority;
SELECT '#2074.inherited_across_objects',
  ST_AsText(ST_BoundingDiagonal(ST_EstimatedExtent('ee_stats_priority', 'tg')), 0) =
    CASE WHEN current_setting('server_version_num')::int >= 150000
      THEN 'LINESTRING(3 4,30 40)' ELSE 'LINESTRING(3 4,3 4)' END,
  ST_EstimatedExtent('public', 'ee_stats_priority', 'tg', true);

-- An older disabled object can also precede the fresh one in the fallback list.
ALTER STATISTICS ee_stats.topogeo_bbox_5 RENAME TO ee_disabled;
SELECT '#2074.disabled_fallback', ST_EstimatedExtent('public', 'ee_stats_priority', 'tg', true);

-- ANALYZE skips the mixed object when its ordinary key is disabled.
-- Its stale histogram must not hide the refreshed expression statistics.
DROP STATISTICS ee_priority_second;
CREATE STATISTICS ee_stats.topogeo_bbox_5 ON id, (topology._stats_bbox(tg)) FROM ee_stats_priority;
CREATE STATISTICS ee_direct ON (topology._stats_bbox(tg)) FROM ee_stats_priority;
ANALYZE ee_stats_priority;
ALTER TABLE ee_stats_priority ALTER COLUMN id SET STATISTICS 0;
UPDATE ONLY ee_stats_priority SET tg = topology.toTopoGeom('POINT(7 8)'::geometry, 'ee_stats', 5);
SET client_min_messages TO ERROR;
ANALYZE ee_stats_priority;
SET client_min_messages TO WARNING;
SELECT '#2074.mixed_named', ST_EstimatedExtent('public', 'ee_stats_priority', 'tg', true);
ALTER STATISTICS ee_stats.topogeo_bbox_5 RENAME TO ee_mixed;
SELECT '#2074.mixed_fallback', ST_EstimatedExtent('public', 'ee_stats_priority', 'tg', true);

DROP TABLE ee_stats_child;
DROP TABLE ee_stats_priority_child;
SELECT topology.DropTopology('ee_stats') IS NOT NULL;
DROP TABLE ee_stats_features, ee_stats_partitioned, ee_stats_priority, :"long_name";
RESET client_min_messages;

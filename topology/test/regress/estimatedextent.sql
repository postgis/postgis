SELECT NULL FROM topology.CreateTopology('ee_topo', 0);

CREATE TABLE ee_line_features(id integer);
SELECT '#2074.line_layer',
	topology.AddTopoGeometryColumn('ee_topo', 'public', 'ee_line_features', 'tg', 'LINESTRING');
SELECT NULL FROM topology.TopoGeo_AddLineString('ee_topo', 'LINESTRING(0 0, 10 10)');
INSERT INTO ee_line_features(id, tg)
	VALUES (1, topology.toTopoGeom('LINESTRING(0 0, 10 10)'::geometry, 'ee_topo', 1));
-- This primitive is not referenced by the layer and must not affect its extent.
SELECT NULL FROM topology.TopoGeo_AddLineString('ee_topo', 'LINESTRING(100 100, 110 110)');
ANALYZE ee_line_features;

SELECT '#2074.line_extent',
	ST_AsText(
		ST_BoundingDiagonal(
			ST_EstimatedExtent('public', 'ee_line_features', 'tg')
		),
		0
	);

-- 2-arg, 4-arg, and name/varchar/text overload resolution
SELECT '#2074.line_extent_2arg',
	ST_AsText(
		ST_BoundingDiagonal(
			ST_EstimatedExtent('ee_line_features', 'tg')
		),
		0
	);
SELECT '#2074.line_extent_4arg_typed',
	ST_AsText(
		ST_BoundingDiagonal(
			ST_EstimatedExtent('public'::name, 'ee_line_features'::varchar, 'tg'::text, true)
		),
		0
	);

-- PREPAREd statement
PREPARE ee_prep AS
	SELECT '#2074.prepared', ST_AsText(ST_BoundingDiagonal(ST_EstimatedExtent($1, $2, $3)), 0);
EXECUTE ee_prep('public', 'ee_line_features', 'tg');
DEALLOCATE ee_prep;

CREATE TABLE ee_point_features(id integer);
SELECT '#2074.point_layer',
	topology.AddTopoGeometryColumn('ee_topo', 'public', 'ee_point_features', 'tg', 'POINT');
SELECT NULL FROM topology.TopoGeo_AddPoint('ee_topo', 'POINT(20 30)');
INSERT INTO ee_point_features(id, tg)
	VALUES (1, topology.toTopoGeom('POINT(20 30)'::geometry, 'ee_topo', 2));
CREATE STATISTICS ee_dummy_stats ON (topology._stats_bbox(NULL::topology.TopoGeometry)) FROM ee_point_features;
ANALYZE ee_point_features;

SELECT '#2074.point_extent',
	ST_AsText(
		ST_BoundingDiagonal(
			ST_EstimatedExtent('public', 'ee_point_features', 'tg')
		),
		0
	);

CREATE TABLE ee_mixed_features(id integer);
SELECT '#2074.mixed_layer',
	topology.AddTopoGeometryColumn('ee_topo', 'public', 'ee_mixed_features', 'tg', 'GEOMETRY');
WITH point AS (
	SELECT topology.TopoGeo_AddPoint('ee_topo', 'POINT(30 40)') AS id
),
line AS (
	SELECT id
	FROM topology.TopoGeo_AddLineString('ee_topo', 'LINESTRING(5 5, 15 25)') AS id
)
INSERT INTO ee_mixed_features(id, tg)
	SELECT 1, topology.CreateTopoGeom(
		'ee_topo',
		4,
		3,
		ARRAY[
			ARRAY[point.id, 1],
			ARRAY[line.id, 2]
		]::topology.TopoElementArray
	)
	FROM point, (SELECT min(id) AS id FROM line) AS line;
ANALYZE ee_mixed_features;

SELECT '#2074.mixed_extent',
	ST_AsText(
		ST_BoundingDiagonal(
			ST_EstimatedExtent('public', 'ee_mixed_features', 'tg')
		),
		0
	);

CREATE TABLE ee_area_features(id integer);
SELECT '#2074.area_layer',
	topology.AddTopoGeometryColumn('ee_topo', 'public', 'ee_area_features', 'tg', 'POLYGON');
INSERT INTO ee_area_features(id, tg)
	VALUES (
		1,
		topology.toTopoGeom(
			'POLYGON((40 40, 50 40, 50 50, 40 50, 40 40))'::geometry,
			'ee_topo',
			4
		)
	);

ANALYZE ee_area_features;
SELECT '#2074.area_extent',
	ST_AsText(
		ST_BoundingDiagonal(
			ST_EstimatedExtent('public', 'ee_area_features', 'tg')
		),
		0
	);

CREATE TABLE ee_parent_features(id integer);
SELECT '#2074.parent_layer',
	topology.AddTopoGeometryColumn(
		'ee_topo',
		'public',
		'ee_parent_features',
		'tg',
		'LINESTRING',
		1
	);
INSERT INTO ee_parent_features(id, tg)
	SELECT 1, topology.CreateTopoGeom(
		'ee_topo',
		2,
		5,
		ARRAY[
			ARRAY[(tg).id, (tg).layer_id]
		]::topology.TopoElementArray
	)
	FROM ee_line_features
	WHERE id = 1;

-- Add an unreferenced feature to the child layer; parent extent must not include it.
INSERT INTO ee_line_features(id, tg)
	VALUES (2, topology.toTopoGeom('LINESTRING(200 200, 210 210)'::geometry, 'ee_topo', 1));

ANALYZE ee_parent_features;
SELECT '#2074.parent_extent',
	ST_AsText(
		ST_BoundingDiagonal(
			ST_EstimatedExtent('public', 'ee_parent_features', 'tg')
		),
		0
	);

-- Multi-level (level 2) hierarchical layer
CREATE TABLE ee_grandparent_features(id integer);
SELECT '#2074.grandparent_layer',
	topology.AddTopoGeometryColumn(
		'ee_topo',
		'public',
		'ee_grandparent_features',
		'tg',
		'LINESTRING',
		5
	);
INSERT INTO ee_grandparent_features(id, tg)
	SELECT 1, topology.CreateTopoGeom(
		'ee_topo',
		2,
		6,
		ARRAY[
			ARRAY[(tg).id, (tg).layer_id]
		]::topology.TopoElementArray
	)
	FROM ee_parent_features
	WHERE id = 1;

ANALYZE ee_grandparent_features;
SELECT '#2074.grandparent_extent',
	ST_AsText(
		ST_BoundingDiagonal(
			ST_EstimatedExtent('public', 'ee_grandparent_features', 'tg')
		),
		0
	);

-- Empty registered layer, NULL/empty TopoGeometry, and unregistered column
CREATE TABLE ee_empty_features(id integer);
SELECT '#2074.empty_layer',
	topology.AddTopoGeometryColumn('ee_topo', 'public', 'ee_empty_features', 'tg', 'POINT');
ANALYZE ee_empty_features;
SELECT '#2074.empty_extent',
	ST_EstimatedExtent('public', 'ee_empty_features', 'tg') IS NULL;

CREATE TABLE ee_null_features(id integer);
SELECT '#2074.null_layer',
	topology.AddTopoGeometryColumn('ee_topo', 'public', 'ee_null_features', 'tg', 'POINT');
INSERT INTO ee_null_features(id, tg) VALUES
	(1, NULL),
	(2, topology.CreateTopoGeom('ee_topo', 1, 8));
ANALYZE ee_null_features;
SELECT '#2074.null_extent',
	ST_EstimatedExtent('public', 'ee_null_features', 'tg') IS NULL;

CREATE TABLE ee_unregistered_features(id integer, tg topology.topogeometry);
SELECT '#2074.unregistered_extent',
	ST_EstimatedExtent('public', 'ee_unregistered_features', 'tg') IS NULL;

-- Partitioned feature table
CREATE TABLE ee_part_features(id integer) PARTITION BY RANGE (id);
CREATE TABLE ee_part_features_1 PARTITION OF ee_part_features FOR VALUES FROM (0) TO (10);
CREATE TABLE ee_part_features_2 PARTITION OF ee_part_features FOR VALUES FROM (10) TO (20);
SELECT '#2074.part_layer',
	topology.AddTopoGeometryColumn('ee_topo', 'public', 'ee_part_features', 'tg', 'POINT');
INSERT INTO ee_part_features(id, tg) VALUES
	(1, topology.toTopoGeom('POINT(1 2)'::geometry, 'ee_topo', 9)),
	(15, topology.toTopoGeom('POINT(5 6)'::geometry, 'ee_topo', 9));
ANALYZE ee_part_features;
SELECT '#2074.part_extent',
	ST_AsText(
		ST_BoundingDiagonal(
			ST_EstimatedExtent('public', 'ee_part_features', 'tg')
		),
		0
	);

-- Mixed-case and quoted topology, schema, table, and column identifiers
SELECT NULL FROM topology.CreateTopology('ee "Topo"', 0);
CREATE SCHEMA "EE ""Schema";
CREATE TABLE "EE ""Schema"."EE ""Table"(id integer);
SELECT '#2074.quoted_layer',
	topology.AddTopoGeometryColumn('ee "Topo"', 'EE "Schema', 'EE "Table', 'tg "Col', 'POINT');
INSERT INTO "EE ""Schema"."EE ""Table"(id, "tg ""Col")
	VALUES (1, topology.toTopoGeom('POINT(-3 -4)'::geometry, 'ee "Topo"', 1));
ANALYZE "EE ""Schema"."EE ""Table";
SELECT '#2074.quoted_extent',
	ST_AsText(
		ST_BoundingDiagonal(
			ST_EstimatedExtent('EE "Schema', 'EE "Table', 'tg "Col')
		),
		0
	);

SELECT '#2074.escaped_extent', ST_EstimatedExtent('EE ""Schema', 'EE ""Table', 'tg "Col');

-- 3D topology returns 2D box2d extent
SELECT NULL FROM topology.CreateTopology('ee_topo3d', 0, 0, true);
CREATE TABLE ee_3d_features(id integer);
SELECT '#2074.3d_layer',
	topology.AddTopoGeometryColumn('ee_topo3d', 'public', 'ee_3d_features', 'tg', 'LINESTRING');
INSERT INTO ee_3d_features(id, tg)
	VALUES (1, topology.toTopoGeom('LINESTRING Z (1 2 100, 3 4 200)'::geometry, 'ee_topo3d', 1));
ANALYZE ee_3d_features;
SELECT '#2074.3d_extent',
	ST_AsText(
		ST_BoundingDiagonal(
			ST_EstimatedExtent('public', 'ee_3d_features', 'tg')
		),
		0
	);

-- Restricted search_path = ''
SELECT n.nspname AS postgis_schema,
       pg_catalog.set_config('ee.postgis_schema', n.nspname, false) AS _cfg,
       pg_catalog.current_setting('search_path') AS orig_search_path
FROM pg_catalog.pg_proc p
JOIN pg_catalog.pg_namespace n ON n.oid = p.pronamespace
WHERE p.proname = 'st_estimatedextent'
ORDER BY p.oid
LIMIT 1 \gset

SET search_path = '';
SELECT '#2074.empty_search_path',
	:"postgis_schema".ST_AsText(
		:"postgis_schema".ST_BoundingDiagonal(
			:"postgis_schema".ST_EstimatedExtent('public', 'ee_point_features', 'tg')
		),
		0
	);
SELECT pg_catalog.set_config('search_path', :'orig_search_path', false) AS _restored \gset

-- Privilege and RLS checks
CREATE ROLE ee_priv_reader;
CREATE ROLE ee_priv_unpriv;
GRANT USAGE ON SCHEMA :"postgis_schema" TO ee_priv_reader, ee_priv_unpriv;

-- Unprivileged role cannot read feature table even if topology schema is readable
GRANT USAGE ON SCHEMA ee_topo TO ee_priv_unpriv;
GRANT SELECT ON ee_topo.relation, ee_topo.node, ee_topo.edge_data TO ee_priv_unpriv;
SET ROLE ee_priv_unpriv;
SELECT '#2074.unpriv_denied',
	:"postgis_schema".ST_EstimatedExtent('public', 'ee_point_features', 'tg');
RESET ROLE;

-- RLS-protected feature table must reject ST_EstimatedExtent
CREATE TABLE ee_rls_features(id integer);
SELECT '#2074.rls_layer',
	topology.AddTopoGeometryColumn('ee_topo', 'public', 'ee_rls_features', 'tg', 'POINT');
INSERT INTO ee_rls_features(id, tg)
	VALUES (1, topology.toTopoGeom('POINT(7 8)':::"postgis_schema".geometry, 'ee_topo', 10));
ALTER TABLE ee_rls_features ENABLE ROW LEVEL SECURITY;
CREATE POLICY ee_rls_hide ON ee_rls_features
	FOR SELECT TO ee_priv_reader USING (id > 10);
GRANT SELECT ON ee_rls_features TO ee_priv_reader;
GRANT USAGE ON SCHEMA ee_topo TO ee_priv_reader;
GRANT SELECT ON ee_topo.relation, ee_topo.node, ee_topo.edge_data TO ee_priv_reader;
SET ROLE ee_priv_reader;
SELECT '#2074.rls_denied',
	:"postgis_schema".ST_EstimatedExtent('public', 'ee_rls_features', 'tg');
RESET ROLE;

-- Feature table readable, but topology schema not readable -> invoker-rights rejects
CREATE TABLE ee_colpriv_features(id integer, secret text);
SELECT '#2074.colpriv_layer',
	topology.AddTopoGeometryColumn('ee_topo', 'public', 'ee_colpriv_features', 'tg', 'POINT');
INSERT INTO ee_colpriv_features(id, secret, tg)
	VALUES (1, 'hidden', topology.toTopoGeom('POINT(11 12)':::"postgis_schema".geometry, 'ee_topo', 11));
ANALYZE ee_colpriv_features;
GRANT SELECT (tg) ON ee_colpriv_features TO ee_priv_reader;
REVOKE SELECT ON ee_topo.relation, ee_topo.node, ee_topo.edge_data FROM ee_priv_reader;
REVOKE USAGE ON SCHEMA ee_topo FROM ee_priv_reader;
SET ROLE ee_priv_reader;
DO $$
DECLARE
	schema_name text := current_setting('ee.postgis_schema');
BEGIN
	EXECUTE format(
		'SELECT %I.ST_EstimatedExtent(''public'', ''ee_colpriv_features'', ''tg'')',
		schema_name
	);
	RAISE EXCEPTION 'expected insufficient_privilege';
EXCEPTION
	WHEN insufficient_privilege THEN
		RAISE NOTICE '#2074.topo_priv_denied';
END $$;
RESET ROLE;

-- A point layer needs relation and node access, with no edge or face access.
GRANT USAGE ON SCHEMA ee_topo TO ee_priv_reader;
GRANT SELECT ON ee_topo.relation, ee_topo.node TO ee_priv_reader;
SET ROLE ee_priv_reader;
SELECT '#2074.colpriv_ok',
	:"postgis_schema".ST_AsText(
		:"postgis_schema".ST_BoundingDiagonal(
			:"postgis_schema".ST_EstimatedExtent('public', 'ee_colpriv_features', 'tg')
		),
		0
	);
RESET ROLE;

-- ANALYZE runs with the feature owner's privileges, even for an administrator.
ALTER TABLE ee_colpriv_features OWNER TO ee_priv_reader;
ANALYZE ee_colpriv_features;
SELECT '#2074.owner', ST_EstimatedExtent('public', 'ee_colpriv_features', 'tg');
REVOKE SELECT ON ee_topo.node FROM ee_priv_reader;
VACUUM ANALYZE ee_colpriv_features;
SELECT '#2074.revoked', ST_EstimatedExtent('public', 'ee_colpriv_features', 'tg') IS NULL;
GRANT SELECT ON ee_topo.node TO ee_priv_reader;
SELECT '#2074.no_stale', ST_EstimatedExtent('public', 'ee_colpriv_features', 'tg') IS NULL;
ANALYZE ee_colpriv_features;
SELECT '#2074.restored', ST_EstimatedExtent('public', 'ee_colpriv_features', 'tg');
REVOKE SELECT ON ee_topo.node FROM ee_priv_reader;
SET ROLE ee_priv_reader;
SELECT '#2074.node_priv_denied',
	:"postgis_schema".ST_EstimatedExtent('public', 'ee_colpriv_features', 'tg');
RESET ROLE;

DROP TABLE ee_colpriv_features;
DROP TABLE ee_rls_features;
REVOKE ALL ON ee_topo.relation, ee_topo.node, ee_topo.edge_data FROM ee_priv_reader, ee_priv_unpriv;
REVOKE USAGE ON SCHEMA ee_topo FROM ee_priv_reader, ee_priv_unpriv;
REVOKE USAGE ON SCHEMA :"postgis_schema" FROM ee_priv_reader, ee_priv_unpriv;
DROP ROLE ee_priv_reader;
DROP ROLE ee_priv_unpriv;

SET client_min_messages TO WARNING;
SELECT NULL FROM topology.DropTopology('ee_topo');
SELECT NULL FROM topology.DropTopology('ee "Topo"');
SELECT NULL FROM topology.DropTopology('ee_topo3d');
RESET client_min_messages;
DROP TABLE ee_line_features;
DROP TABLE ee_point_features;
DROP TABLE ee_mixed_features;
DROP TABLE ee_area_features;
DROP TABLE ee_parent_features;
DROP TABLE ee_grandparent_features;
DROP TABLE ee_empty_features;
DROP TABLE ee_null_features;
DROP TABLE ee_unregistered_features;
DROP TABLE ee_part_features;
DROP TABLE "EE ""Schema"."EE ""Table";
DROP SCHEMA "EE ""Schema";
DROP TABLE ee_3d_features;

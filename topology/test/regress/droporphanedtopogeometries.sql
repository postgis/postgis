set client_min_messages to WARNING;

\i :top_builddir/topology/test/load_topology.sql
\i :regdir/../topology/test/load_features.sql
\i :regdir/../topology/test/more_features.sql

SELECT 'null-input', topology.DropOrphanedTopoGeometries(NULL::text) IS NULL;

DO $$
BEGIN
	PERFORM topology.DropOrphanedTopoGeometries('no_such_topology');
	RAISE EXCEPTION 'expected missing topology error';
EXCEPTION WHEN OTHERS THEN
	RAISE WARNING 'missing-topo: %', SQLERRM;
END
$$;

SELECT 'initial-topogeoms', count(DISTINCT (layer_id, topogeo_id))
FROM city_data.relation;

DELETE FROM features.traffic_signs
WHERE id(feature) = (
	SELECT min(id(feature))
	FROM features.traffic_signs
);

SELECT 'after-delete-summary',
	strpos(topology.TopologySummary('city_data'), 'missing topogeoms') > 0;

SELECT 'drop-orphans', topology.DropOrphanedTopoGeometries('city_data');
SELECT 'drop-orphans-idempotent', topology.DropOrphanedTopoGeometries('city_data');

SELECT 'after-drop-summary',
	strpos(topology.TopologySummary('city_data'), 'missing topogeoms') > 0;

SELECT 'after-drop-topogeoms', count(DISTINCT (layer_id, topogeo_id))
FROM city_data.relation;

-- Multi-element TopoGeometry (P1 has 2 faces) counts as 1 dropped object.
DELETE FROM features.land_parcels
WHERE feature_name = 'P1';
SELECT 'drop-multi-element', topology.DropOrphanedTopoGeometries('city_data');

-- Setting column to NULL without clearTopoGeom leaves an orphan.
UPDATE features.land_parcels
SET feature = NULL
WHERE feature_name = 'P2';
SELECT 'drop-update-null', topology.DropOrphanedTopoGeometries('city_data');

CREATE TABLE features.traffic_sign_groups (
	feature_name VARCHAR PRIMARY KEY,
	fid serial
);
SELECT NULL FROM topology.AddTopoGeometryColumn(
	'city_data',
	'features',
	'traffic_sign_groups',
	'feature',
	'POINT',
	2
);
CREATE TEMP TABLE protected_child AS
SELECT id(feature) AS topogeo_id
FROM features.traffic_signs
WHERE feature_name = 'S2';
INSERT INTO features.traffic_sign_groups(feature_name, feature)
SELECT
	'S2-group',
	topology.CreateTopoGeom(
		'city_data',
		1,
		(
			SELECT layer_id
			FROM topology.layer
			WHERE topology_id = id(topology.findTopology('city_data'))
			AND schema_name = 'features'
			AND table_name = 'traffic_sign_groups'
			AND feature_column = 'feature'
		),
		ARRAY[ARRAY[topogeo_id, 2]]
	)
FROM protected_child;
DELETE FROM features.traffic_signs
WHERE id(feature) = (
	SELECT topogeo_id
	FROM protected_child
);

SELECT 'hier-child-protected', topology.DropOrphanedTopoGeometries('city_data');

SELECT 'hier-child-remains', count(*)
FROM city_data.relation
WHERE layer_id = 2
AND topogeo_id = (
	SELECT topogeo_id
	FROM protected_child
);

-- Missing parent table keeps protecting the child referenced in relation.
ALTER TABLE features.traffic_sign_groups RENAME TO missing_groups;
SELECT 'hier-missing-parent-protects', topology.DropOrphanedTopoGeometries('city_data');
ALTER TABLE features.missing_groups RENAME TO traffic_sign_groups;

-- Deleting parent makes both parent and child orphaned in one call.
DELETE FROM features.traffic_sign_groups
WHERE feature_name = 'S2-group';
SELECT 'hier-both-dropped', topology.DropOrphanedTopoGeometries('city_data');

ALTER TABLE features.city_streets RENAME TO missing_table;

SELECT 'skip-missing-table', topology.DropOrphanedTopoGeometries('city_data');

ALTER TABLE features.missing_table RENAME TO city_streets;

ALTER TABLE features.city_streets RENAME COLUMN feature TO missing_feature;

SELECT 'skip-missing-column', topology.DropOrphanedTopoGeometries('city_data');

ALTER TABLE features.city_streets RENAME COLUMN missing_feature TO feature;

-- View registered in topology.layer must be skipped cleanly without LOCK error.
CREATE VIEW features.streets_view AS
SELECT feature_name, feature FROM features.city_streets;
INSERT INTO topology.layer(
	topology_id, layer_id, schema_name, table_name, feature_column, feature_type
)
VALUES (
	id(topology.findTopology('city_data')),
	998, 'features', 'streets_view', 'feature', 2
);
SELECT 'skip-view-layer', topology.DropOrphanedTopoGeometries('city_data');
DELETE FROM topology.layer
WHERE topology_id = id(topology.findTopology('city_data'))
AND layer_id = 998;
DROP VIEW features.streets_view;

ALTER TABLE city_data.relation DISABLE TRIGGER relation_integrity_checks;
INSERT INTO city_data.relation(layer_id, topogeo_id, element_id, element_type)
VALUES (999, 999, 1, 1);
ALTER TABLE city_data.relation ENABLE TRIGGER relation_integrity_checks;

SELECT 'skip-unregistered-layer', topology.DropOrphanedTopoGeometries('city_data');

SELECT 'unregistered-remains', count(*)
FROM city_data.relation
WHERE layer_id = 999
AND topogeo_id = 999;

-- Verify search_path = '' and shadowing resistance.
CREATE FUNCTION public.id(topology.TopoGeometry) RETURNS bigint
LANGUAGE plpgsql AS $$ BEGIN RAISE EXCEPTION 'shadow id called'; END $$;
CREATE FUNCTION public.layer_id(topology.TopoGeometry) RETURNS integer
LANGUAGE plpgsql AS $$ BEGIN RAISE EXCEPTION 'shadow layer_id called'; END $$;
CREATE FUNCTION public.topology_id(topology.TopoGeometry) RETURNS integer
LANGUAGE plpgsql AS $$ BEGIN RAISE EXCEPTION 'shadow topology_id called'; END $$;

DELETE FROM features.traffic_signs WHERE feature_name = 'S3';
SELECT 'shadow-protected', topology.DropOrphanedTopoGeometries('city_data');

BEGIN;
SET TRANSACTION ISOLATION LEVEL REPEATABLE READ;
DO $$
BEGIN
	PERFORM topology.DropOrphanedTopoGeometries('city_data');
	RAISE EXCEPTION 'expected repeatable read rejection';
EXCEPTION WHEN OTHERS THEN
	RAISE WARNING 'repeatable-read: %', SQLERRM;
END
$$;
COMMIT;

DO $$
DECLARE
	rls_role name := 'rls_orphan_test_' || pg_catalog.pg_backend_pid();
BEGIN
	EXECUTE format('CREATE ROLE %I', rls_role);
	EXECUTE format('GRANT USAGE ON SCHEMA topology, features, city_data TO %I', rls_role);
	EXECUTE format('GRANT SELECT ON topology.topology, topology.layer TO %I', rls_role);
	EXECUTE format('GRANT SELECT, UPDATE ON ALL TABLES IN SCHEMA features TO %I', rls_role);
	EXECUTE format('GRANT SELECT, DELETE ON city_data.relation TO %I', rls_role);
	ALTER TABLE features.traffic_signs ENABLE ROW LEVEL SECURITY;
	EXECUTE format('SET LOCAL ROLE %I', rls_role);
	BEGIN
		PERFORM topology.DropOrphanedTopoGeometries('city_data');
		RAISE EXCEPTION 'expected row-level security rejection on layer';
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'rls-rejected: %', SQLERRM;
	END;
	RESET ROLE;
	ALTER TABLE features.traffic_signs DISABLE ROW LEVEL SECURITY;

	ALTER TABLE city_data.relation ENABLE ROW LEVEL SECURITY;
	EXECUTE format('SET LOCAL ROLE %I', rls_role);
	BEGIN
		PERFORM topology.DropOrphanedTopoGeometries('city_data');
		RAISE EXCEPTION 'expected row-level security rejection on relation';
	EXCEPTION WHEN OTHERS THEN
		RAISE WARNING 'rls-relation-rejected: %', SQLERRM;
	END;
	RESET ROLE;
	ALTER TABLE city_data.relation DISABLE ROW LEVEL SECURITY;

	-- Non-superuser with SELECT on topology.layer (no UPDATE on topology.layer) succeeds.
	EXECUTE format('SET LOCAL ROLE %I', rls_role);
	RAISE WARNING 'nonowner-select-layer: %', topology.DropOrphanedTopoGeometries('city_data');
	RESET ROLE;

	EXECUTE format('DROP OWNED BY %I', rls_role);
	EXECUTE format('DROP ROLE %I', rls_role);
END
$$;

DELETE FROM features.traffic_signs WHERE feature_name = 'S4';

CREATE FUNCTION public.shadow_eq(bigint, bigint) RETURNS boolean
LANGUAGE plpgsql AS $$ BEGIN RAISE EXCEPTION 'shadow = operator called'; END $$;
CREATE OPERATOR public.= (LEFTARG = bigint, RIGHTARG = bigint, PROCEDURE = public.shadow_eq);
CREATE FUNCTION public.shadow_eq_int(integer, integer) RETURNS boolean
LANGUAGE plpgsql AS $$ BEGIN RAISE EXCEPTION 'shadow = operator called'; END $$;
CREATE OPERATOR public.= (LEFTARG = integer, RIGHTARG = integer, PROCEDURE = public.shadow_eq_int);

BEGIN;
SET LOCAL search_path = public, pg_catalog;
SELECT 'shadow-op-protected', topology.DropOrphanedTopoGeometries('city_data');
COMMIT;

DROP OPERATOR public.= (integer, integer);
DROP FUNCTION public.shadow_eq_int(integer, integer);
DROP OPERATOR public.= (bigint, bigint);
DROP FUNCTION public.shadow_eq(bigint, bigint);

BEGIN;
SET LOCAL search_path = '';
SELECT 'empty-search-path', topology.DropOrphanedTopoGeometries('city_data');
COMMIT;

DROP FUNCTION public.id(topology.TopoGeometry);
DROP FUNCTION public.layer_id(topology.TopoGeometry);
DROP FUNCTION public.topology_id(topology.TopoGeometry);

-- Quoted identifiers and empty relation table.
SELECT NULL FROM topology.CreateTopology('My "Topo"');
CREATE SCHEMA "My ""Schema""";
CREATE TABLE "My ""Schema"""."My ""Table"""(id serial PRIMARY KEY);
SELECT NULL FROM topology.AddTopoGeometryColumn(
	'My "Topo"', 'My "Schema"', 'My "Table"', 'my "col"', 'POINT'
);
SELECT 'quoted-empty-relation', topology.DropOrphanedTopoGeometries('My "Topo"');
INSERT INTO "My ""Schema"""."My ""Table"""("my ""col""")
VALUES (
	topology.toTopoGeom(ST_GeomFromText('POINT(1 2)'), 'My "Topo"', 1)
);
DELETE FROM "My ""Schema"""."My ""Table""";
SELECT 'quoted-drop', topology.DropOrphanedTopoGeometries('My "Topo"');
SELECT topology.DropTopology('My "Topo"');
DROP SCHEMA "My ""Schema""" CASCADE;

SELECT topology.DropTopology('city_data');
DROP SCHEMA features CASCADE;

-- Empty topology (0 layers) still acquires locks and returns 0.
SELECT NULL FROM topology.CreateTopology('empty_topo');
SELECT 'empty-topo', topology.DropOrphanedTopoGeometries('empty_topo');
SELECT topology.DropTopology('empty_topo');

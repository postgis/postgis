SELECT topology.createTopology('upgrade_test');

-- Create some TopoGeometry data
CREATE TABLE upgrade_test.feature(id serial primary key);
SELECT topology.AddTopoGeometryColumn('upgrade_test', 'upgrade_test', 'feature', 'tg', 'linear');
INSERT INTO upgrade_test.feature(tg) SELECT topology.toTopoGeom('LINESTRING(0 0, 10 0)', 'upgrade_test', 1);
INSERT INTO upgrade_test.feature(tg) VALUES (NULL);
CREATE INDEX upgrade_test_feature_tg_id_idx ON upgrade_test.feature ( id(tg) );

SELECT topology.AddEdge('upgrade_test', 'LINESTRING(0 1, 10 1)');

-- Exercise installation on an existing topology on same-version upgrades too.
DROP TRIGGER IF EXISTS edge_data_sync_links ON upgrade_test.edge_data;

-- Simulate a topology created before #5119 and #5334. The extension upgrade
-- must replace the edge view rule with one supporting RETURNING and install
-- both trigger layers.
SELECT topology.createTopology('upgrade_edge_triggers');
DROP TRIGGER IF EXISTS edge_insert ON upgrade_edge_triggers.edge;
DROP FUNCTION IF EXISTS upgrade_edge_triggers._edge_insert();
DROP TRIGGER IF EXISTS edge_data_sync_links ON upgrade_edge_triggers.edge_data;
CREATE OR REPLACE RULE edge_insert_rule AS
ON INSERT TO upgrade_edge_triggers.edge
DO INSTEAD INSERT INTO upgrade_edge_triggers.edge_data
VALUES (
	NEW.edge_id, NEW.start_node, NEW.end_node,
	NEW.next_left_edge, pg_catalog.abs(NEW.next_left_edge),
	NEW.next_right_edge, pg_catalog.abs(NEW.next_right_edge),
	NEW.left_face, NEW.right_face, NEW.geom
);
INSERT INTO upgrade_edge_triggers.node(node_id, containing_face, geom)
VALUES
	(100, NULL, 'POINT(0 0)'::geometry),
	(101, NULL, 'POINT(1 0)'::geometry);

-- Recreate a standard face FK from before it could be deferred.
ALTER TABLE upgrade_edge_triggers.node
  ALTER CONSTRAINT face_exists NOT DEFERRABLE;
ALTER TABLE upgrade_edge_triggers.edge_data
  ALTER CONSTRAINT left_face_exists NOT DEFERRABLE,
  ALTER CONSTRAINT right_face_exists NOT DEFERRABLE;

-- A customized constraint with the standard name must stay untouched.
ALTER TABLE upgrade_test.node DROP CONSTRAINT face_exists;
ALTER TABLE upgrade_test.node ADD CONSTRAINT face_exists CHECK (containing_face >= 0);

-- Preserve the current values, then recreate the pre-3.6 integer composite
-- layout and a row written with that layout for the upgrade test.
ALTER TABLE upgrade_test.feature
  ADD COLUMN old_topology_id integer,
  ADD COLUMN old_layer_id integer,
  ADD COLUMN old_id bigint,
  ADD COLUMN old_type integer,
  ADD COLUMN old_tg_is_null boolean;
UPDATE upgrade_test.feature SET
  old_topology_id = (tg).topology_id,
  old_layer_id = (tg).layer_id,
  old_id = (tg).id,
  old_type = (tg).type,
  old_tg_is_null = pg_catalog.pg_column_size(tg) IS NULL;
CREATE TABLE upgrade_test.saved_feature_check AS
SELECT conname, pg_catalog.pg_get_constraintdef(oid) AS definition
FROM pg_catalog.pg_constraint
WHERE conrelid = 'upgrade_test.feature'::regclass AND contype = 'c';
ALTER TABLE upgrade_test.feature DROP CONSTRAINT check_topogeom_tg;
ALTER TABLE upgrade_test.feature DROP COLUMN tg;
UPDATE pg_catalog.pg_attribute a
SET atttypid = 'integer'::regtype, attlen = 4, attbyval = true, attalign = 'i'
FROM pg_catalog.pg_type t
WHERE t.typname = 'topogeometry' AND t.typnamespace = 'topology'::regnamespace
  AND a.attrelid = t.typrelid AND a.attname = 'id';
ALTER TYPE topology.topogeometry RENAME ATTRIBUTE id TO upgrade_cache_flush;
ALTER TYPE topology.topogeometry RENAME ATTRIBUTE upgrade_cache_flush TO id;
ALTER TABLE upgrade_test.feature ADD COLUMN tg topology.topogeometry;
UPDATE upgrade_test.feature SET tg = CASE WHEN old_tg_is_null THEN NULL
  ELSE ROW(old_topology_id, old_layer_id, old_id::integer, old_type)::topology.topogeometry
END;
DO $restore_old_check$
DECLARE saved record;
BEGIN
	FOR saved IN SELECT * FROM upgrade_test.saved_feature_check LOOP
		EXECUTE pg_catalog.format('ALTER TABLE upgrade_test.feature ADD CONSTRAINT %I %s',
			saved.conname, saved.definition);
	END LOOP;
END
$restore_old_check$;
DROP TABLE upgrade_test.saved_feature_check;
CREATE INDEX upgrade_test_feature_tg_id_idx ON upgrade_test.feature (id(tg));
CREATE VIEW upgrade_test.feature_view AS SELECT tg, (tg).id AS tg_id FROM upgrade_test.feature;
CREATE VIEW upgrade_test.feature_view_chain AS SELECT tg_id FROM upgrade_test.feature_view;

-- Load amcheck when available so post-upgrade checks verify rebuilt B-trees.
SELECT EXISTS (
	SELECT 1 FROM pg_catalog.pg_available_extensions WHERE name = 'amcheck'
) AND pg_catalog.current_setting('is_superuser') = 'on' AS has_amcheck \gset
\if :has_amcheck
CREATE EXTENSION IF NOT EXISTS amcheck;
\endif

CREATE TABLE upgrade_test.expression_index AS
SELECT tg FROM upgrade_test.feature WHERE tg IS NOT NULL;
CREATE INDEX expression_index_tg_id_idx
ON upgrade_test.expression_index (((tg).id));
CREATE INDEX expression_index_tg_id_partial_idx
ON upgrade_test.expression_index (((tg).id)) WHERE (tg).id IS NOT NULL;

CREATE TABLE upgrade_test.constructor_expression_carrier(k integer);
INSERT INTO upgrade_test.constructor_expression_carrier
SELECT pg_catalog.generate_series(1, 100);
CREATE INDEX constructor_expression_carrier_tg_id_idx
	ON upgrade_test.constructor_expression_carrier (((ROW(1, 1, k, 1)::topology.topogeometry).id));

CREATE TABLE upgrade_test.whole_index_carrier(
	k integer PRIMARY KEY, tg topology.topogeometry);
INSERT INTO upgrade_test.whole_index_carrier
SELECT series.i, ROW(1, 1, series.i, 1)::topology.topogeometry
FROM pg_catalog.generate_series(1, 5000) AS series(i);
CREATE INDEX whole_index_carrier_tg_idx
ON upgrade_test.whole_index_carrier(tg);

-- UNIQUE (tg) with mixed type in {1,2,3} warmed up in the same session.
CREATE TABLE upgrade_test.unique_tg_target(tg topology.topogeometry UNIQUE);
INSERT INTO upgrade_test.unique_tg_target
SELECT tg FROM upgrade_test.feature WHERE tg IS NOT NULL LIMIT 1;
INSERT INTO upgrade_test.unique_tg_target
VALUES (ROW(1, 1, 1, 1)::topology.topogeometry),
       (ROW(1, 1, 1, 3)::topology.topogeometry);
SELECT pg_catalog.count(*) FROM upgrade_test.unique_tg_target
WHERE tg OPERATOR(pg_catalog.=) ROW(1, 1, 1, 1)::topology.topogeometry;
SELECT pg_catalog.count(*) FROM (SELECT tg FROM upgrade_test.unique_tg_target ORDER BY tg) AS s;
CREATE TABLE upgrade_test.foreign_tg_carrier(tg topology.topogeometry
	REFERENCES upgrade_test.unique_tg_target(tg));
INSERT INTO upgrade_test.foreign_tg_carrier SELECT tg FROM upgrade_test.unique_tg_target;

-- Range and multirange over TopoGeometry must survive Pure DDL natively.
CREATE TYPE upgrade_test.topogeometry_range AS RANGE (
	subtype = topology.topogeometry,
	multirange_type_name = upgrade_test.topogeometry_multirange
);
CREATE TABLE upgrade_test.range_carrier(
	k integer PRIMARY KEY,
	span upgrade_test.topogeometry_range,
	spans upgrade_test.topogeometry_multirange
);
INSERT INTO upgrade_test.range_carrier(k, span, spans)
VALUES (
	1,
	upgrade_test.topogeometry_range(
		ROW(1, 1, 1, 1)::topology.topogeometry,
		ROW(1, 1, 9, 1)::topology.topogeometry),
	upgrade_test.topogeometry_multirange(
		upgrade_test.topogeometry_range(
			ROW(1, 1, 1, 1)::topology.topogeometry,
			ROW(1, 1, 5, 1)::topology.topogeometry),
		upgrade_test.topogeometry_range(
			ROW(1, 1, 7, 1)::topology.topogeometry,
			ROW(1, 1, 9, 1)::topology.topogeometry))
);

CREATE FUNCTION upgrade_test.reject_topogeometry_upgrade_trigger()
RETURNS trigger
LANGUAGE plpgsql
AS $$
BEGIN
	RAISE EXCEPTION 'application trigger fired during TopoGeometry migration';
END;
$$;
CREATE TRIGGER topogeometry_upgrade_lock_check
BEFORE UPDATE OF tg ON upgrade_test.feature
FOR EACH ROW EXECUTE FUNCTION upgrade_test.reject_topogeometry_upgrade_trigger();

CREATE TABLE upgrade_test.topogeometry_upgrade_audit(k integer NOT NULL);
CREATE TABLE upgrade_test.expected_topogeom_elements AS
SELECT id, topology.GetTopoGeomElementArray(tg)::text AS elements
FROM upgrade_test.feature
WHERE tg IS NOT NULL;
CREATE FUNCTION upgrade_test.audit_topogeometry_upgrade()
RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
	INSERT INTO upgrade_test.topogeometry_upgrade_audit VALUES (NEW.k);
	RETURN NEW;
END;
$$;

-- Exercise recursive carrier discovery for arrays, domains, unlogged, and 3-level partitions.
CREATE TABLE upgrade_test.array_carrier(
	k integer PRIMARY KEY,
	tgs topology.topogeometry[]
);
INSERT INTO upgrade_test.array_carrier(k, tgs)
SELECT id, ARRAY[tg, tg] FROM upgrade_test.feature WHERE tg IS NOT NULL;
CREATE TABLE upgrade_test.expected_array_carrier AS
SELECT k, tgs::text AS values_text, pg_catalog.array_dims(tgs) AS dimensions
FROM upgrade_test.array_carrier;

CREATE TABLE upgrade_test.array_bounds_carrier(k integer PRIMARY KEY, tgs topology.topogeometry[]);
INSERT INTO upgrade_test.array_bounds_carrier
SELECT id, pg_catalog.array_fill(tg, ARRAY[2, 2], ARRAY[0, 2])
FROM upgrade_test.feature WHERE tg IS NOT NULL;
CREATE TABLE upgrade_test.expected_array_bounds_carrier AS
SELECT k, tgs::text AS values_text, pg_catalog.array_dims(tgs) AS dimensions
FROM upgrade_test.array_bounds_carrier;

CREATE DOMAIN upgrade_test.required_text AS text NOT NULL;
CREATE TABLE upgrade_test.domain_not_null_carrier(
	k integer PRIMARY KEY, tg topology.topogeometry, label upgrade_test.required_text);
INSERT INTO upgrade_test.domain_not_null_carrier
SELECT id, tg, 'kept' FROM upgrade_test.feature WHERE tg IS NOT NULL;
CREATE TABLE upgrade_test.expected_domain_not_null_carrier AS
SELECT k, tg::text AS tg_text, label::text AS label_text
FROM upgrade_test.domain_not_null_carrier;

CREATE UNLOGGED TABLE upgrade_test.unlogged_carrier(
	k integer PRIMARY KEY,
	tg topology.topogeometry
);
INSERT INTO upgrade_test.unlogged_carrier(k, tg)
SELECT id, tg FROM upgrade_test.feature WHERE tg IS NOT NULL;

CREATE TABLE upgrade_test.partitioned_carrier(
	k integer,
	tg topology.topogeometry
) PARTITION BY RANGE (k);
CREATE TABLE upgrade_test.partitioned_carrier_mid
	PARTITION OF upgrade_test.partitioned_carrier
	FOR VALUES FROM (0) TO (100)
	PARTITION BY RANGE (k);
CREATE TABLE upgrade_test.partitioned_carrier_leaf_a
	PARTITION OF upgrade_test.partitioned_carrier_mid
	FOR VALUES FROM (0) TO (50);
CREATE TABLE upgrade_test.partitioned_carrier_leaf_b
	PARTITION OF upgrade_test.partitioned_carrier_mid
	FOR VALUES FROM (50) TO (100);
INSERT INTO upgrade_test.partitioned_carrier(k, tg)
SELECT sample.i, feature.tg
FROM pg_catalog.generate_series(1, 4) AS sample(i)
CROSS JOIN (SELECT tg FROM upgrade_test.feature WHERE tg IS NOT NULL LIMIT 1) AS feature;

-- Both triggers depend on tg. Give the same leaf opposite overrides
-- so the INSERT after upgrade distinguishes them by the TopoGeometry id.
CREATE TRIGGER partition_tg
AFTER INSERT ON upgrade_test.partitioned_carrier
FOR EACH ROW WHEN ((NEW.tg).id = 42)
EXECUTE FUNCTION upgrade_test.audit_topogeometry_upgrade();
ALTER TABLE ONLY upgrade_test.partitioned_carrier_leaf_a DISABLE TRIGGER partition_tg;
COMMENT ON TRIGGER partition_tg ON upgrade_test.partitioned_carrier_leaf_a
	IS 'disabled on this leaf';
CREATE TRIGGER partition_tg_disabled
AFTER INSERT ON upgrade_test.partitioned_carrier
FOR EACH ROW WHEN ((NEW.tg).id = 43)
EXECUTE FUNCTION upgrade_test.audit_topogeometry_upgrade();
ALTER TABLE upgrade_test.partitioned_carrier DISABLE TRIGGER partition_tg_disabled;
ALTER TABLE ONLY upgrade_test.partitioned_carrier_leaf_a ENABLE TRIGGER partition_tg_disabled;
DO $test$
BEGIN
	-- Only PostgreSQL 14 allows renaming a clone independently.
	IF pg_catalog.current_setting('server_version_num')::integer < 150000 THEN
		ALTER TRIGGER partition_tg_disabled ON upgrade_test.partitioned_carrier_leaf_a
			RENAME TO leaf_trigger;
	END IF;
END
$test$;

CREATE TABLE upgrade_test.generated_carrier_parent(k integer PRIMARY KEY);
INSERT INTO upgrade_test.generated_carrier_parent
SELECT id FROM upgrade_test.feature;
CREATE TABLE upgrade_test.generated_carrier(
	k integer PRIMARY KEY,
	parent_k integer REFERENCES upgrade_test.generated_carrier_parent(k),
	tg topology.topogeometry,
	expected_tg_id bigint
);
INSERT INTO upgrade_test.generated_carrier(k, parent_k, tg, expected_tg_id)
SELECT id, id, tg, (tg).id FROM upgrade_test.feature;
INSERT INTO upgrade_test.generated_carrier(k, tg, expected_tg_id)
SELECT 1000 + sample.i, ROW(
	(source.tg).topology_id, (source.tg).layer_id,
	2100000000 + sample.i % 5, (source.tg).type)::topology.topogeometry,
	2100000000 + sample.i % 5
FROM pg_catalog.generate_series(1, 1000) AS sample(i)
CROSS JOIN (SELECT tg FROM upgrade_test.feature ORDER BY id LIMIT 1) AS source;
UPDATE upgrade_test.generated_carrier AS carrier
SET tg = ROW((carrier.tg).topology_id, (carrier.tg).layer_id,
	carrier.expected_tg_id + 50000, (carrier.tg).type)::topology.topogeometry,
	expected_tg_id = carrier.expected_tg_id + 50000
WHERE carrier.k BETWEEN 1001 AND 2000 AND (carrier.k - 1000) % 3 = 0;
DELETE FROM upgrade_test.generated_carrier
WHERE k BETWEEN 1001 AND 2000 AND (k - 1000) % 3 = 1;
CREATE TRIGGER topogeometry_upgrade_audit
AFTER UPDATE OF tg ON upgrade_test.generated_carrier
FOR EACH ROW EXECUTE FUNCTION upgrade_test.audit_topogeometry_upgrade();

-- ENABLE ALWAYS triggers and rules NOT referencing tg must remain untouched and
-- must not fire during Pure DDL ALTER TABLE.
CREATE TABLE upgrade_test.always_trigger_fires(fired integer NOT NULL DEFAULT 0);
INSERT INTO upgrade_test.always_trigger_fires VALUES (0);
CREATE FUNCTION upgrade_test.always_trigger_probe()
RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
	UPDATE upgrade_test.always_trigger_fires SET fired = fired + 1;
	RETURN NEW;
END;
$$;
CREATE TRIGGER topogeometry_upgrade_always_probe
BEFORE UPDATE ON upgrade_test.generated_carrier
FOR EACH ROW EXECUTE FUNCTION upgrade_test.always_trigger_probe();
ALTER TABLE upgrade_test.generated_carrier
	ENABLE ALWAYS TRIGGER topogeometry_upgrade_always_probe;

CREATE TABLE upgrade_test.rule_always_carrier(k integer, tg topology.topogeometry);
INSERT INTO upgrade_test.rule_always_carrier
SELECT id, tg FROM upgrade_test.feature WHERE tg IS NOT NULL LIMIT 1;
CREATE RULE rule_always_upd_nothing AS ON UPDATE TO upgrade_test.rule_always_carrier
	DO INSTEAD NOTHING;
ALTER TABLE upgrade_test.rule_always_carrier ENABLE ALWAYS RULE rule_always_upd_nothing;

-- Column-dependent BEFORE UPDATE OF tg / WHEN triggers with comments must be
-- dropped and restored cleanly.
CREATE TABLE upgrade_test.trigger_when_carrier(
	k integer PRIMARY KEY,
	tg topology.topogeometry,
	fires integer NOT NULL DEFAULT 0
);
INSERT INTO upgrade_test.trigger_when_carrier
SELECT id, tg, 0 FROM upgrade_test.feature WHERE tg IS NOT NULL LIMIT 1;
CREATE FUNCTION upgrade_test.trigger_when_fn()
RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
	NEW.fires := NEW.fires + 1;
	RETURN NEW;
END;
$$;
CREATE TRIGGER trigger_when_tg
BEFORE UPDATE OF tg ON upgrade_test.trigger_when_carrier
FOR EACH ROW WHEN ((NEW.tg).id > 0)
EXECUTE FUNCTION upgrade_test.trigger_when_fn();
COMMENT ON TRIGGER trigger_when_tg ON upgrade_test.trigger_when_carrier
	IS 'column WHEN trigger survives upgrade';

-- Nested composites (including JSON null, float8, Moscow DST timestamptz, XML).
CREATE TYPE upgrade_test.nested_topogeometry AS (tg topology.topogeometry);
CREATE TABLE upgrade_test.nested_generated_carrier(
	k integer PRIMARY KEY,
	payload upgrade_test.nested_topogeometry
);
INSERT INTO upgrade_test.nested_generated_carrier(k, payload)
SELECT id, ROW(tg)::upgrade_test.nested_topogeometry
FROM upgrade_test.feature;
CREATE TABLE upgrade_test.expected_nested_carrier AS
SELECT k, payload::text AS payload_text FROM upgrade_test.nested_generated_carrier;

CREATE TYPE upgrade_test.json_topogeometry AS (tg topology.topogeometry, doc json);
CREATE TABLE upgrade_test.json_composite_carrier(k integer PRIMARY KEY, payload upgrade_test.json_topogeometry);
INSERT INTO upgrade_test.json_composite_carrier
SELECT id, ROW(tg, 'null'::json)::upgrade_test.json_topogeometry FROM upgrade_test.feature;
CREATE TABLE upgrade_test.expected_json_composite_carrier AS
SELECT k, payload::text AS payload_text, (payload).doc::text AS doc_text
FROM upgrade_test.json_composite_carrier;

CREATE TYPE upgrade_test.float8_topogeometry AS (tg topology.topogeometry, x float8);
CREATE TABLE upgrade_test.float8_composite_carrier(
	k integer PRIMARY KEY,
	payload upgrade_test.float8_topogeometry
);
INSERT INTO upgrade_test.float8_composite_carrier
SELECT id, ROW(tg, 1.2345678901234567::float8)::upgrade_test.float8_topogeometry
FROM upgrade_test.feature
WHERE tg IS NOT NULL;

CREATE TYPE upgrade_test.ts_topogeometry AS (tg topology.topogeometry, ts timestamptz);
CREATE TABLE upgrade_test.ts_composite_carrier(
	k integer PRIMARY KEY,
	payload upgrade_test.ts_topogeometry
);
INSERT INTO upgrade_test.ts_composite_carrier
SELECT id, ROW(tg, '2014-10-25 21:30:00Z'::timestamptz)::upgrade_test.ts_topogeometry
FROM upgrade_test.feature
WHERE tg IS NOT NULL;

CREATE TYPE upgrade_test.labeled_topogeometry AS (tg topology.topogeometry, label text);
CREATE TABLE upgrade_test.labeled_composite_carrier(
	k integer PRIMARY KEY,
	payload upgrade_test.labeled_topogeometry
);
INSERT INTO upgrade_test.labeled_composite_carrier
SELECT id, ROW(tg, 'Street 1')::upgrade_test.labeled_topogeometry
FROM upgrade_test.feature
WHERE tg IS NOT NULL;

DO $xml_carrier_setup$
BEGIN
	BEGIN
		PERFORM '<a/>'::xml;
	EXCEPTION
		WHEN feature_not_supported THEN
			RETURN;
	END;
	CREATE TYPE upgrade_test.xml_topogeometry AS (g topology.topogeometry, description xml);
	CREATE TABLE upgrade_test.xml_composite_carrier(
		k integer PRIMARY KEY,
		payload upgrade_test.xml_topogeometry
	);
	INSERT INTO upgrade_test.xml_composite_carrier
	SELECT id, ROW(tg, '<a/><b/>'::xml)::upgrade_test.xml_topogeometry
	FROM upgrade_test.feature
	WHERE tg IS NOT NULL;
END
$xml_carrier_setup$;

-- Wide carrier (>50 columns) grouped into a single ALTER TABLE per phase.
DO $wide_carrier_setup$
DECLARE
	col_defs text;
BEGIN
	SELECT pg_catalog.string_agg(
		pg_catalog.format('tg%s topology.topogeometry', i),
		', ' ORDER BY i)
	INTO col_defs
	FROM pg_catalog.generate_series(1, 51) AS i;
	EXECUTE pg_catalog.format(
		'CREATE TABLE upgrade_test.wide_carrier (k integer PRIMARY KEY, %s)',
		col_defs);
END
$wide_carrier_setup$;
INSERT INTO upgrade_test.wide_carrier (k, tg1, tg26, tg51)
SELECT 1,
	ROW((tg).topology_id, (tg).layer_id, 73, (tg).type)::topology.topogeometry,
	NULL::topology.topogeometry,
	ROW((tg).topology_id, (tg).layer_id, 99, (tg).type)::topology.topogeometry
FROM upgrade_test.feature
WHERE tg IS NOT NULL
LIMIT 1;

ANALYZE upgrade_test.generated_carrier;
DO $stats_before_upgrade$
BEGIN
	IF NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_stats
		WHERE schemaname = 'upgrade_test'
		  AND tablename = 'generated_carrier'
		  AND attname = 'tg'
		  AND most_common_vals IS NOT NULL
	) THEN
		RAISE EXCEPTION 'TopoGeometry carrier statistics have no MCV before upgrade';
	END IF;
END
$stats_before_upgrade$;

-- Domain with CHECK (valid + NOT VALID) and DEFAULT, including array of checked domain.
CREATE DOMAIN upgrade_test.tg_checked AS topology.topogeometry
	DEFAULT ROW(1, 1, 8, 1)::topology.topogeometry
	CHECK ((VALUE).id > 0);
ALTER DOMAIN upgrade_test.tg_checked
	ADD CONSTRAINT tg_checked_unvalidated CHECK ((VALUE).id > 0) NOT VALID;
COMMENT ON CONSTRAINT tg_checked_unvalidated ON DOMAIN upgrade_test.tg_checked
	IS 'unvalidated domain check survives upgrade';
CREATE TABLE upgrade_test.checked_domain_carrier(k integer, tg upgrade_test.tg_checked);
INSERT INTO upgrade_test.checked_domain_carrier(k, tg)
SELECT id, tg FROM upgrade_test.feature WHERE tg IS NOT NULL LIMIT 1;

CREATE DOMAIN upgrade_test.tg_checked_valid AS topology.topogeometry
	CHECK ((VALUE).id > 0);
CREATE TABLE upgrade_test.checked_domain_array_carrier(arr upgrade_test.tg_checked_valid[]);
INSERT INTO upgrade_test.checked_domain_array_carrier
SELECT ARRAY[tg]::upgrade_test.tg_checked_valid[] FROM upgrade_test.feature WHERE tg IS NOT NULL LIMIT 1;

CREATE TABLE upgrade_test.partitioned_index_carrier(k integer, tg topology.topogeometry)
	PARTITION BY RANGE(k);
CREATE TABLE upgrade_test.partitioned_index_carrier_leaf
	PARTITION OF upgrade_test.partitioned_index_carrier FOR VALUES FROM (0) TO (10);
CREATE TABLE upgrade_test.partitioned_index_carrier_leaf2
	PARTITION OF upgrade_test.partitioned_index_carrier FOR VALUES FROM (10) TO (20);
INSERT INTO upgrade_test.partitioned_index_carrier
SELECT id, tg FROM upgrade_test.feature WHERE tg IS NOT NULL LIMIT 1;
INSERT INTO upgrade_test.partitioned_index_carrier
SELECT id + 10, tg FROM upgrade_test.feature WHERE tg IS NOT NULL LIMIT 1;
CREATE INDEX partitioned_index_carrier_tg_idx ON upgrade_test.partitioned_index_carrier(id(tg));
DO $partitioned_index_metadata$
DECLARE child_index oid;
BEGIN
	SELECT ix.indexrelid INTO child_index
	FROM pg_catalog.pg_index AS ix
	WHERE ix.indrelid = 'upgrade_test.partitioned_index_carrier_leaf'::regclass;
	EXECUTE pg_catalog.format('ALTER INDEX %s RENAME TO %I',
		child_index::regclass, 'partitioned_index_carrier_custom_child_idx');
	COMMENT ON INDEX upgrade_test.partitioned_index_carrier_custom_child_idx
		IS 'child index metadata survives upgrade';
END
$partitioned_index_metadata$;

CREATE TABLE upgrade_test.index_metadata_carrier(k integer, tg topology.topogeometry);
INSERT INTO upgrade_test.index_metadata_carrier
SELECT id, tg FROM upgrade_test.feature WHERE tg IS NOT NULL;
CREATE INDEX index_metadata_carrier_tg_id_idx
	ON upgrade_test.index_metadata_carrier (((tg).id));
COMMENT ON INDEX upgrade_test.index_metadata_carrier_tg_id_idx IS 'must survive upgrade';

CREATE TABLE upgrade_test.constraint_index_metadata_carrier(
	tg topology.topogeometry CONSTRAINT constraint_index_metadata_tg_key UNIQUE);
INSERT INTO upgrade_test.constraint_index_metadata_carrier
	SELECT tg FROM upgrade_test.feature WHERE tg IS NOT NULL LIMIT 1;
COMMENT ON INDEX upgrade_test.constraint_index_metadata_tg_key IS 'manual metadata';
ALTER TABLE upgrade_test.constraint_index_metadata_carrier
	CLUSTER ON constraint_index_metadata_tg_key;

CREATE TABLE upgrade_test.clustered_expr_carrier(
	k integer PRIMARY KEY,
	g topology.topogeometry
);
INSERT INTO upgrade_test.clustered_expr_carrier
SELECT id, tg FROM upgrade_test.feature WHERE tg IS NOT NULL;
CREATE INDEX clustered_expr_carrier_g_id_idx
	ON upgrade_test.clustered_expr_carrier (((g).id));
COMMENT ON INDEX upgrade_test.clustered_expr_carrier_g_id_idx
	IS 'clustered expression index metadata';
ALTER TABLE upgrade_test.clustered_expr_carrier
	CLUSTER ON clustered_expr_carrier_g_id_idx;

CREATE TABLE upgrade_test.replident_idx_carrier(
	k integer,
	g topology.topogeometry NOT NULL
);
INSERT INTO upgrade_test.replident_idx_carrier
SELECT id, tg FROM upgrade_test.feature WHERE tg IS NOT NULL LIMIT 1;
CREATE UNIQUE INDEX replident_idx_carrier_g_idx
	ON upgrade_test.replident_idx_carrier (g);
ALTER TABLE upgrade_test.replident_idx_carrier
	REPLICA IDENTITY USING INDEX replident_idx_carrier_g_idx;

CREATE TABLE upgrade_test.replident_con_carrier(
	k integer,
	g topology.topogeometry NOT NULL,
	CONSTRAINT replident_con_carrier_g_key UNIQUE (g)
);
INSERT INTO upgrade_test.replident_con_carrier
SELECT id, tg FROM upgrade_test.feature WHERE tg IS NOT NULL LIMIT 1;
ALTER TABLE upgrade_test.replident_con_carrier
	REPLICA IDENTITY USING INDEX replident_con_carrier_g_key;

CREATE TABLE upgrade_test.replident_part_carrier(
	k integer NOT NULL,
	g topology.topogeometry NOT NULL
) PARTITION BY RANGE (k);
CREATE TABLE upgrade_test.replident_part_carrier_leaf
	PARTITION OF upgrade_test.replident_part_carrier FOR VALUES FROM (0) TO (10);
INSERT INTO upgrade_test.replident_part_carrier
SELECT id, tg FROM upgrade_test.feature WHERE tg IS NOT NULL LIMIT 1;
CREATE UNIQUE INDEX replident_part_carrier_kg_idx
	ON upgrade_test.replident_part_carrier (k, g);
ALTER TABLE upgrade_test.replident_part_carrier
	REPLICA IDENTITY USING INDEX replident_part_carrier_kg_idx;
DO $replident_part_leaf$
DECLARE leaf_idx oid;
BEGIN
	SELECT ix.indexrelid INTO leaf_idx
	FROM pg_catalog.pg_index AS ix
	WHERE ix.indrelid = 'upgrade_test.replident_part_carrier_leaf'::regclass;
	EXECUTE pg_catalog.format('ALTER INDEX %s RENAME TO %I',
		leaf_idx::regclass, 'replident_part_carrier_leaf_kg_idx');
	ALTER TABLE upgrade_test.replident_part_carrier_leaf
		REPLICA IDENTITY USING INDEX replident_part_carrier_leaf_kg_idx;
END
$replident_part_leaf$;

CREATE TABLE upgrade_test.replident_part_con_carrier(
	k integer NOT NULL,
	g topology.topogeometry NOT NULL,
	CONSTRAINT replident_part_con_carrier_kg_key UNIQUE (k, g)
) PARTITION BY RANGE (k);
CREATE TABLE upgrade_test.replident_part_con_carrier_leaf
	PARTITION OF upgrade_test.replident_part_con_carrier FOR VALUES FROM (0) TO (10);
INSERT INTO upgrade_test.replident_part_con_carrier
SELECT id, tg FROM upgrade_test.feature WHERE tg IS NOT NULL LIMIT 1;
ALTER TABLE upgrade_test.replident_part_con_carrier
	REPLICA IDENTITY USING INDEX replident_part_con_carrier_kg_key;
DO $replident_part_con_leaf$
DECLARE leaf_idx oid;
BEGIN
	SELECT conindid INTO leaf_idx
	FROM pg_catalog.pg_constraint
	WHERE conrelid = 'upgrade_test.replident_part_con_carrier_leaf'::regclass
	  AND contype = 'u';
	EXECUTE pg_catalog.format('ALTER INDEX %s RENAME TO %I',
		leaf_idx::regclass, 'replident_part_con_carrier_leaf_kg_key');
	ALTER TABLE upgrade_test.replident_part_con_carrier_leaf
		REPLICA IDENTITY USING INDEX replident_part_con_carrier_leaf_kg_key;
END
$replident_part_con_leaf$;

CREATE TABLE upgrade_test.expr_stats_carrier(
	k integer,
	g topology.topogeometry
);
INSERT INTO upgrade_test.expr_stats_carrier
SELECT id, tg FROM upgrade_test.feature WHERE tg IS NOT NULL;
CREATE INDEX expr_stats_carrier_g_id_idx
	ON upgrade_test.expr_stats_carrier (((g).id));
ALTER INDEX upgrade_test.expr_stats_carrier_g_id_idx
	ALTER COLUMN 1 SET STATISTICS 731;

CREATE TABLE upgrade_test.check_carrier(tg topology.topogeometry CHECK ((tg).id > 0));
INSERT INTO upgrade_test.check_carrier SELECT tg FROM upgrade_test.feature WHERE id = 1;

CREATE TABLE upgrade_test.inherited_feature (
	tg topology.topogeometry CONSTRAINT check_inherited_tg CHECK ((tg).id > 0));
CREATE TABLE upgrade_test.inherited_feature_child () INHERITS (upgrade_test.inherited_feature);
CREATE TABLE upgrade_test.inherited_feature_local (
	CONSTRAINT check_inherited_tg CHECK ((tg).id > 0)
) INHERITS (upgrade_test.inherited_feature);
INSERT INTO upgrade_test.inherited_feature_local VALUES ('(1,1,42,2)');
INSERT INTO upgrade_test.inherited_feature SELECT tg FROM upgrade_test.feature WHERE id = 1;
INSERT INTO upgrade_test.inherited_feature_child SELECT tg FROM upgrade_test.feature WHERE id = 1;
COMMENT ON CONSTRAINT check_inherited_tg ON upgrade_test.inherited_feature
	IS 'preserve parent check comment';
COMMENT ON CONSTRAINT check_inherited_tg ON upgrade_test.inherited_feature_child
	IS 'preserve inherited check comment';
ALTER TABLE upgrade_test.inherited_feature ADD CONSTRAINT child_valid
	CHECK ((tg).id <> 0) NOT VALID;
ALTER TABLE upgrade_test.inherited_feature_child VALIDATE CONSTRAINT child_valid;
SELECT pg_catalog.current_setting('server_version_num')::integer >= 190000
	AS can_enforce_child_check \gset
\if :can_enforce_child_check
ALTER TABLE upgrade_test.inherited_feature ADD CONSTRAINT child_enforced
	CHECK ((tg).id >= 0) NOT ENFORCED;
ALTER TABLE upgrade_test.inherited_feature_child ALTER CONSTRAINT child_enforced ENFORCED;
\endif

CREATE VIEW upgrade_test.carrier_view (renamed_tg, renamed_id) WITH (security_barrier=true)
	AS SELECT tg, (tg).id FROM upgrade_test.feature;
COMMENT ON VIEW upgrade_test.carrier_view IS 'preserve this view comment';
COMMENT ON COLUMN upgrade_test.carrier_view.renamed_tg IS 'preserve column comment';
GRANT SELECT ON upgrade_test.carrier_view TO PUBLIC;
GRANT SELECT (renamed_id) ON upgrade_test.carrier_view TO PUBLIC;
CREATE VIEW upgrade_test.carrier_view_chain AS SELECT renamed_id FROM upgrade_test.carrier_view;
CREATE VIEW upgrade_test.direct_cast_view AS
	SELECT '(1,1,1,1)'::topology.topogeometry AS tg;
CREATE VIEW upgrade_test.constructor_view AS
	SELECT (ROW(1, 1, 1, 1)::topology.topogeometry).id AS tg_id;
CREATE VIEW upgrade_test.wholerow_view AS
	SELECT (f).tg AS tg FROM upgrade_test.feature AS f;
CREATE VIEW upgrade_test.self_revoked_view AS
	SELECT tg FROM upgrade_test.feature;
REVOKE ALL ON upgrade_test.self_revoked_view FROM CURRENT_USER;
ALTER VIEW upgrade_test.feature_view
	ALTER COLUMN tg SET DEFAULT ROW(1, 1, 55, 2)::topology.topogeometry;

DROP ROLE IF EXISTS upgrade_test_acl_delegate;
CREATE ROLE upgrade_test_acl_delegate;
GRANT USAGE ON SCHEMA upgrade_test TO upgrade_test_acl_delegate;
CREATE VIEW upgrade_test.delegated_acl_view (renamed_tg, renamed_id)
	AS SELECT tg, (tg).id FROM upgrade_test.feature;
GRANT SELECT ON upgrade_test.delegated_acl_view TO upgrade_test_acl_delegate WITH GRANT OPTION;
GRANT SELECT (renamed_id) ON upgrade_test.delegated_acl_view TO upgrade_test_acl_delegate WITH GRANT OPTION;
SET ROLE upgrade_test_acl_delegate;
GRANT SELECT ON upgrade_test.delegated_acl_view TO PUBLIC;
GRANT SELECT (renamed_id) ON upgrade_test.delegated_acl_view TO PUBLIC;
RESET ROLE;
DO $delegate_return_grant$
DECLARE
	owner_name name := CURRENT_USER;
BEGIN
	EXECUTE 'SET ROLE upgrade_test_acl_delegate';
	EXECUTE pg_catalog.format('GRANT SELECT ON upgrade_test.delegated_acl_view TO %I', owner_name);
	EXECUTE pg_catalog.format('GRANT SELECT (renamed_id) ON upgrade_test.delegated_acl_view TO %I', owner_name);
	EXECUTE 'RESET ROLE';
END
$delegate_return_grant$;

-- Dependent materialized view (WITH NO DATA, index, attstattarget=541, CLUSTER ON, optional tablespace).
SELECT pg_catalog.current_setting('is_superuser') = 'on'
	AND pg_catalog.current_setting('server_version_num')::integer >= 150000
	AS use_in_place_tablespace \gset
\if :use_in_place_tablespace
SET allow_in_place_tablespaces = on;
DROP TABLESPACE IF EXISTS upgrade_test_mv_ts;
CREATE TABLESPACE upgrade_test_mv_ts LOCATION '';
CREATE MATERIALIZED VIEW upgrade_test.view_dependent_mv
	WITH (fillfactor = 70) TABLESPACE upgrade_test_mv_ts AS
	SELECT renamed_tg, renamed_id FROM upgrade_test.carrier_view WITH NO DATA;
\else
CREATE MATERIALIZED VIEW upgrade_test.view_dependent_mv
	WITH (fillfactor = 70) AS
	SELECT renamed_tg, renamed_id FROM upgrade_test.carrier_view WITH NO DATA;
\endif
CREATE INDEX view_dependent_mv_id_idx ON upgrade_test.view_dependent_mv (((renamed_tg).id));
ALTER INDEX upgrade_test.view_dependent_mv_id_idx ALTER COLUMN 1 SET STATISTICS 541;
ALTER MATERIALIZED VIEW upgrade_test.view_dependent_mv CLUSTER ON view_dependent_mv_id_idx;
COMMENT ON MATERIALIZED VIEW upgrade_test.view_dependent_mv IS 'dependent matview survives';
COMMENT ON INDEX upgrade_test.view_dependent_mv_id_idx IS 'matview index comment survives';

CREATE TABLE upgrade_test.include_exclude_carrier(
	k integer,
	tg topology.topogeometry,
	CONSTRAINT include_exclude_uq UNIQUE (k) INCLUDE (tg),
	CONSTRAINT include_exclude_excl EXCLUDE USING btree (((tg).id) WITH =),
	CONSTRAINT non_carrier_expr_ck CHECK ((ROW(1, 1, k, 1)::topology.topogeometry).id > 0)
);
INSERT INTO upgrade_test.include_exclude_carrier(k, tg)
SELECT id, tg FROM upgrade_test.feature WHERE tg IS NOT NULL;

CREATE TABLE upgrade_test.subpart_index_carrier(k integer, tg topology.topogeometry)
	PARTITION BY RANGE (k);
CREATE TABLE upgrade_test.subpart_index_mid
	PARTITION OF upgrade_test.subpart_index_carrier FOR VALUES FROM (0) TO (20)
	PARTITION BY RANGE (k);
CREATE TABLE upgrade_test.subpart_index_leaf
	PARTITION OF upgrade_test.subpart_index_mid FOR VALUES FROM (0) TO (10);
INSERT INTO upgrade_test.subpart_index_carrier
SELECT id, tg FROM upgrade_test.feature WHERE tg IS NOT NULL LIMIT 1;
CREATE INDEX subpart_index_carrier_tg_idx ON upgrade_test.subpart_index_carrier (id(tg));
DO $subpart_index_rename$
DECLARE
	mid_idx oid;
	leaf_idx oid;
BEGIN
	SELECT ix.indexrelid INTO mid_idx
	FROM pg_catalog.pg_index AS ix
	WHERE ix.indrelid = 'upgrade_test.subpart_index_mid'::regclass;
	SELECT ix.indexrelid INTO leaf_idx
	FROM pg_catalog.pg_index AS ix
	WHERE ix.indrelid = 'upgrade_test.subpart_index_leaf'::regclass;
	EXECUTE pg_catalog.format('ALTER INDEX %s RENAME TO %I', mid_idx::regclass, 'aaa_custom_mid_idx');
	EXECUTE pg_catalog.format('ALTER INDEX %s RENAME TO %I', leaf_idx::regclass, 'aaa_custom_leaf_idx');
	COMMENT ON INDEX upgrade_test.aaa_custom_leaf_idx IS 'subpartition leaf index comment';
END
$subpart_index_rename$;

CREATE TABLE upgrade_test.part_uq_carrier(
	k integer,
	tg topology.topogeometry,
	CONSTRAINT part_uq_carrier_key UNIQUE (k, tg)
) PARTITION BY RANGE (k);
CREATE TABLE upgrade_test.part_uq_leaf
	PARTITION OF upgrade_test.part_uq_carrier FOR VALUES FROM (0) TO (10);
INSERT INTO upgrade_test.part_uq_carrier
SELECT id, tg FROM upgrade_test.feature WHERE tg IS NOT NULL LIMIT 1;
DO $part_uq_rename$
DECLARE leaf_idx oid;
BEGIN
	SELECT conindid INTO leaf_idx
	FROM pg_catalog.pg_constraint
	WHERE conrelid = 'upgrade_test.part_uq_leaf'::regclass AND contype = 'u';
	EXECUTE pg_catalog.format('ALTER INDEX %s RENAME TO %I', leaf_idx::regclass, 'part_uq_custom_leaf_idx');
	COMMENT ON INDEX upgrade_test.part_uq_custom_leaf_idx IS 'partition unique backing index comment';
END
$part_uq_rename$;

CREATE TABLE upgrade_test.part_attach_carrier(
	k integer,
	tg topology.topogeometry,
	CONSTRAINT part_attach_carrier_key UNIQUE (k, tg)
) PARTITION BY RANGE (k);
CREATE TABLE upgrade_test.part_attach_leaf(
	k integer,
	tg topology.topogeometry,
	CONSTRAINT part_attach_custom_uq UNIQUE (k, tg)
);
ALTER TABLE upgrade_test.part_attach_carrier
	ATTACH PARTITION upgrade_test.part_attach_leaf FOR VALUES FROM (0) TO (10);
INSERT INTO upgrade_test.part_attach_carrier
SELECT id, tg FROM upgrade_test.feature WHERE tg IS NOT NULL LIMIT 1;

CREATE TABLE upgrade_test.partitioned_opts_carrier(k integer, tg topology.topogeometry)
	PARTITION BY RANGE (k);
CREATE TABLE upgrade_test.partitioned_opts_leaf
	PARTITION OF upgrade_test.partitioned_opts_carrier FOR VALUES FROM (0) TO (10);
INSERT INTO upgrade_test.partitioned_opts_carrier
SELECT id, tg FROM upgrade_test.feature WHERE tg IS NOT NULL LIMIT 1;
CREATE INDEX partitioned_index_with_opts_idx
	ON upgrade_test.partitioned_opts_carrier (id(tg)) WITH (fillfactor = 80);

CREATE TABLE upgrade_test.prt_expr(
	k integer NOT NULL,
	g topology.topogeometry NOT NULL
) PARTITION BY RANGE (k);
CREATE TABLE upgrade_test.prt_expr_leaf
	PARTITION OF upgrade_test.prt_expr FOR VALUES FROM (0) TO (10);
CREATE UNIQUE INDEX prt_expr_k_gid_idx
	ON upgrade_test.prt_expr (k, ((g).id));
INSERT INTO upgrade_test.prt_expr
SELECT 1, ROW((tg).topology_id, (tg).layer_id, 3, (tg).type)::topology.topogeometry
FROM upgrade_test.feature WHERE tg IS NOT NULL LIMIT 1;

CREATE TABLE upgrade_test.prt_staged(
	k integer NOT NULL,
	g topology.topogeometry NOT NULL
) PARTITION BY RANGE (k);
CREATE TABLE upgrade_test.prt_staged_leaf_a
	PARTITION OF upgrade_test.prt_staged FOR VALUES FROM (0) TO (2);
CREATE TABLE upgrade_test.prt_staged_leaf_b
	PARTITION OF upgrade_test.prt_staged FOR VALUES FROM (2) TO (10);
INSERT INTO upgrade_test.prt_staged
SELECT 1, ROW((tg).topology_id, (tg).layer_id, 3, (tg).type)::topology.topogeometry
FROM upgrade_test.feature WHERE tg IS NOT NULL LIMIT 1;
INSERT INTO upgrade_test.prt_staged
SELECT 2, ROW((tg).topology_id, (tg).layer_id, 3, (tg).type)::topology.topogeometry
FROM upgrade_test.feature WHERE tg IS NOT NULL LIMIT 1;
INSERT INTO upgrade_test.prt_staged
SELECT 2, ROW((tg).topology_id, (tg).layer_id, 3, (tg).type)::topology.topogeometry
FROM upgrade_test.feature WHERE tg IS NOT NULL LIMIT 1;
CREATE UNIQUE INDEX prt_staged_k_gid_idx
	ON ONLY upgrade_test.prt_staged (k, ((g).id));
CREATE UNIQUE INDEX prt_staged_leaf_a_k_gid_idx
	ON upgrade_test.prt_staged_leaf_a (k, ((g).id));
ALTER INDEX upgrade_test.prt_staged_k_gid_idx
	ATTACH PARTITION upgrade_test.prt_staged_leaf_a_k_gid_idx;

CREATE TABLE upgrade_test.partial_on_only_carrier(
	k integer NOT NULL,
	label text NOT NULL,
	g topology.topogeometry NOT NULL
) PARTITION BY RANGE (k);
CREATE TABLE upgrade_test.partial_on_only_carrier_leaf
	PARTITION OF upgrade_test.partial_on_only_carrier FOR VALUES FROM (0) TO (10);
INSERT INTO upgrade_test.partial_on_only_carrier
SELECT 1, 'edition ON ONLY paper',
	ROW((tg).topology_id, (tg).layer_id, 3, (tg).type)::topology.topogeometry
FROM upgrade_test.feature WHERE tg IS NOT NULL LIMIT 1;
CREATE UNIQUE INDEX partial_on_only_carrier_idx
	ON upgrade_test.partial_on_only_carrier (k, ((g).id))
	WHERE label = 'edition ON ONLY paper';

CREATE FUNCTION upgrade_test.safe_fn_with_non_tg_default(
	tg topology.topogeometry, offset_val integer DEFAULT 1)
RETURNS bigint LANGUAGE sql AS $$ SELECT (tg).id + offset_val; $$;

-- Preflight refusal checks before changing any schema state.
CREATE TABLE upgrade_test.upgrade_refusal_runs(case_name text PRIMARY KEY);
\i :regdir/../postgis/common_before_upgrade.sql

CREATE FUNCTION upgrade_test.assert_upgrade_refusal(
	expected_detail text, expected_hint text DEFAULT NULL)
RETURNS void
LANGUAGE plpgsql
AS $assert_upgrade_refusal$
DECLARE
	message text;
	hint text;
	state text;
	version_before text;
BEGIN
	SELECT extversion INTO version_before FROM pg_catalog.pg_extension
	WHERE extname = 'postgis_topology';
	BEGIN
		PERFORM _postgis_topology_upgrade_user_type_attribute(
			'topogeometry', 'id', 'integer', 'bigint', '3.6.0');
	EXCEPTION WHEN SQLSTATE '55000' THEN
		GET STACKED DIAGNOSTICS state = RETURNED_SQLSTATE,
			message = MESSAGE_TEXT, hint = PG_EXCEPTION_HINT;
	END;
	IF state IS DISTINCT FROM '55000'
		OR pg_catalog.strpos(COALESCE(message, ''), expected_detail) = 0
		OR (SELECT extversion FROM pg_catalog.pg_extension WHERE extname = 'postgis_topology')
			IS DISTINCT FROM version_before
		OR (SELECT atttypid FROM pg_catalog.pg_attribute
			WHERE attrelid = (SELECT typrelid FROM pg_catalog.pg_type
				WHERE oid = 'topology.topogeometry'::regtype)
			  AND attname = 'id') <> 'integer'::regtype
		OR (expected_hint IS NOT NULL
			AND pg_catalog.strpos(COALESCE(hint, ''), expected_hint) = 0) THEN
		RAISE EXCEPTION 'upgrade refusal did not preserve state (%, expected %, message %)',
			state, expected_detail, message;
	END IF;
	INSERT INTO upgrade_test.upgrade_refusal_runs VALUES (expected_detail);
END
$assert_upgrade_refusal$;

-- Stored generated columns (carrier and constructor-based).
ALTER TABLE upgrade_test.generated_carrier ADD COLUMN gid integer
	GENERATED ALWAYS AS ((tg).id) STORED;
SELECT upgrade_test.assert_upgrade_refusal('upgrade_test.generated_carrier.gid');
ALTER TABLE upgrade_test.generated_carrier DROP COLUMN gid;

CREATE TABLE upgrade_test.generated_without_carrier(
	k integer,
	gid bigint GENERATED ALWAYS AS (((ROW(1, 1, k, 1)::topology.topogeometry).id)) STORED);
SELECT upgrade_test.assert_upgrade_refusal('upgrade_test.generated_without_carrier.gid');
DROP TABLE upgrade_test.generated_without_carrier;

-- Dependent view with INSTEAD OF trigger and view with non-_RETURN rule.
CREATE FUNCTION upgrade_test.view_instead_fn()
RETURNS trigger LANGUAGE plpgsql AS $$ BEGIN RETURN NEW; END; $$;
CREATE TRIGGER carrier_view_instead_trg
INSTEAD OF INSERT ON upgrade_test.carrier_view
FOR EACH ROW EXECUTE FUNCTION upgrade_test.view_instead_fn();
SELECT upgrade_test.assert_upgrade_refusal('upgrade_test.carrier_view');
DROP TRIGGER carrier_view_instead_trg ON upgrade_test.carrier_view;
DROP FUNCTION upgrade_test.view_instead_fn();

-- Populated materialized views must be refused before any DDL mutation so
-- stale snapshot data is never silently refreshed.
CREATE TABLE upgrade_test.populated_mv_base(
	k integer PRIMARY KEY,
	tg topology.topogeometry
);
INSERT INTO upgrade_test.populated_mv_base
VALUES (1, ROW(1, 1, 101, 3)::topology.topogeometry);
CREATE MATERIALIZED VIEW upgrade_test.populated_mv AS
	SELECT k, tg FROM upgrade_test.populated_mv_base;
CREATE INDEX populated_mv_tg_idx ON upgrade_test.populated_mv (id(tg));
UPDATE upgrade_test.populated_mv_base
	SET tg = ROW(1, 1, 202, 3)::topology.topogeometry;
SELECT upgrade_test.assert_upgrade_refusal(
	'upgrade_test.populated_mv', 'WITH NO DATA');
DO $populated_mv_snapshot_check$
BEGIN
	IF NOT EXISTS (
		SELECT 1 FROM upgrade_test.populated_mv
		WHERE k = 1
		  AND (tg).topology_id = 1 AND (tg).layer_id = 1
		  AND (tg).id = 101 AND (tg).type = 3
	) OR (SELECT count(*) FROM upgrade_test.populated_mv) <> 1 THEN
		RAISE EXCEPTION 'Populated materialized view snapshot (1,1,101,3) changed after refused upgrade';
	END IF;
END
$populated_mv_snapshot_check$;
DROP MATERIALIZED VIEW upgrade_test.populated_mv;
DROP TABLE upgrade_test.populated_mv_base;

-- Unsafe function arg default & BEGIN ATOMIC SQL function.
CREATE FUNCTION upgrade_test.fn_unsafe_tg_default(
	tg topology.topogeometry DEFAULT '(1,1,7,1)'::topology.topogeometry)
RETURNS bigint LANGUAGE sql AS $$ SELECT (tg).id; $$;
SELECT upgrade_test.assert_upgrade_refusal('upgrade_test.fn_unsafe_tg_default');
DROP FUNCTION upgrade_test.fn_unsafe_tg_default(topology.topogeometry);

CREATE FUNCTION upgrade_test.atomic_topogeom_id(tg topology.topogeometry)
RETURNS bigint
BEGIN ATOMIC
	RETURN (tg).id;
END;
SELECT upgrade_test.assert_upgrade_refusal('upgrade_test.atomic_topogeom_id');
DROP FUNCTION upgrade_test.atomic_topogeom_id(topology.topogeometry);

-- External domain check.
CREATE DOMAIN upgrade_test.int_with_tg_check AS integer
	CHECK ((ROW(1, 1, VALUE, 1)::topology.topogeometry).id > 0);
SELECT upgrade_test.assert_upgrade_refusal('int_with_tg_check');
DROP DOMAIN upgrade_test.int_with_tg_check;

-- RLS policy depending on tg, extended statistics depending on tg, partition key, and rule depending on tg.
CREATE TABLE upgrade_test.expr_refusal_carrier(k integer, tg topology.topogeometry);
CREATE POLICY expr_refusal_rls_policy ON upgrade_test.expr_refusal_carrier
USING ((tg).id > 0);
SELECT upgrade_test.assert_upgrade_refusal('expr_refusal_rls_policy');
DROP POLICY expr_refusal_rls_policy ON upgrade_test.expr_refusal_carrier;

CREATE STATISTICS upgrade_test.expr_refusal_stats ON ((tg).id)
FROM upgrade_test.expr_refusal_carrier;
SELECT upgrade_test.assert_upgrade_refusal('expr_refusal_stats');
DROP STATISTICS upgrade_test.expr_refusal_stats;

CREATE TABLE upgrade_test.rule_refusal_log(k integer);
CREATE RULE rule_refusal_tg_upd AS ON UPDATE TO upgrade_test.expr_refusal_carrier
	WHERE (OLD.tg).id > 0
	DO ALSO INSERT INTO upgrade_test.rule_refusal_log VALUES (NEW.k);
SELECT upgrade_test.assert_upgrade_refusal('rule_refusal_tg_upd');
DROP TABLE upgrade_test.expr_refusal_carrier;
DROP TABLE upgrade_test.rule_refusal_log;

CREATE TABLE upgrade_test.expr_refusal_partitioned(k integer, tg topology.topogeometry)
	PARTITION BY RANGE (((tg).id));
SELECT upgrade_test.assert_upgrade_refusal('expr_refusal_partitioned');
DROP TABLE upgrade_test.expr_refusal_partitioned;

-- Custom casts between contained_types and text.
CREATE FUNCTION upgrade_test.labeled_to_text(val upgrade_test.labeled_topogeometry)
RETURNS text LANGUAGE plpgsql AS $$
BEGIN
	RETURN pg_catalog.upper((val).label);
END;
$$;
CREATE CAST (upgrade_test.labeled_topogeometry AS text)
	WITH FUNCTION upgrade_test.labeled_to_text(upgrade_test.labeled_topogeometry);
SELECT upgrade_test.assert_upgrade_refusal('upgrade_test.labeled_topogeometry AS text');
DROP CAST (upgrade_test.labeled_topogeometry AS text);
DROP FUNCTION upgrade_test.labeled_to_text(upgrade_test.labeled_topogeometry);

CREATE FUNCTION upgrade_test.text_to_labeled(val text)
RETURNS upgrade_test.labeled_topogeometry LANGUAGE plpgsql AS $$
BEGIN
	RETURN ROW(NULL::topology.topogeometry, val)::upgrade_test.labeled_topogeometry;
END;
$$;
CREATE CAST (text AS upgrade_test.labeled_topogeometry)
	WITH FUNCTION upgrade_test.text_to_labeled(text);
SELECT upgrade_test.assert_upgrade_refusal('text AS upgrade_test.labeled_topogeometry');
DROP CAST (text AS upgrade_test.labeled_topogeometry);
DROP FUNCTION upgrade_test.text_to_labeled(text);

-- Logical publication refusal when wal_level = logical.
SELECT pg_catalog.current_setting('wal_level') = 'logical'
	AND pg_catalog.has_database_privilege(current_user, pg_catalog.current_database(), 'CREATE')
	AS test_logical_publication_refusal \gset
\if :test_logical_publication_refusal
CREATE PUBLICATION upgrade_test_topogeometry_pub FOR TABLE upgrade_test.generated_carrier;
SELECT upgrade_test.assert_upgrade_refusal('upgrade_test_topogeometry_pub');
DROP PUBLICATION upgrade_test_topogeometry_pub;
\endif

-- Unprivileged owner checks: refuse mixed-owner inheritance trees, refuse
-- missing owner schema USAGE/CREATE privileges, and verify user CHECK
-- functions run as the table owner (non-superuser) on upgrade.
DROP ROLE IF EXISTS upgrade_test_unpriv_owner;
CREATE ROLE upgrade_test_unpriv_owner LOGIN;
CREATE SCHEMA upgrade_test_unpriv AUTHORIZATION upgrade_test_unpriv_owner;

CREATE SCHEMA upgrade_test_no_usage;
CREATE TABLE upgrade_test_no_usage.carrier(k integer, tg topology.topogeometry);
ALTER TABLE upgrade_test_no_usage.carrier OWNER TO upgrade_test_unpriv_owner;
SELECT upgrade_test.assert_upgrade_refusal(
	'GRANT USAGE ON SCHEMA upgrade_test_no_usage TO upgrade_test_unpriv_owner');
DROP SCHEMA upgrade_test_no_usage CASCADE;

CREATE SCHEMA upgrade_test_no_create;
GRANT USAGE ON SCHEMA upgrade_test_no_create TO upgrade_test_unpriv_owner;
CREATE TABLE upgrade_test_no_create.carrier(k integer, tg topology.topogeometry);
CREATE INDEX carrier_tg_id_idx ON upgrade_test_no_create.carrier (id(tg));
ALTER TABLE upgrade_test_no_create.carrier OWNER TO upgrade_test_unpriv_owner;
SELECT upgrade_test.assert_upgrade_refusal(
	'GRANT CREATE ON SCHEMA upgrade_test_no_create TO upgrade_test_unpriv_owner');
DROP SCHEMA upgrade_test_no_create CASCADE;

CREATE TABLE upgrade_test.mixed_owner_parent(k integer, tg topology.topogeometry);
GRANT USAGE ON SCHEMA upgrade_test TO upgrade_test_unpriv_owner;
CREATE TABLE upgrade_test_unpriv.mixed_owner_child(extra integer)
	INHERITS (upgrade_test.mixed_owner_parent);
ALTER TABLE upgrade_test_unpriv.mixed_owner_child OWNER TO upgrade_test_unpriv_owner;
SELECT upgrade_test.assert_upgrade_refusal('upgrade_test_unpriv.mixed_owner_child');
DROP TABLE upgrade_test_unpriv.mixed_owner_child;
DROP TABLE upgrade_test.mixed_owner_parent;
REVOKE USAGE ON SCHEMA upgrade_test FROM upgrade_test_unpriv_owner;

SET ROLE upgrade_test_unpriv_owner;
CREATE TABLE upgrade_test_unpriv.exec_log(
	source text NOT NULL,
	ran_as name NOT NULL,
	is_super boolean NOT NULL
);
CREATE FUNCTION upgrade_test_unpriv.log_check(source text)
RETURNS boolean LANGUAGE plpgsql SET search_path = pg_catalog AS $$
BEGIN
	PERFORM pg_catalog.set_config('postgis.unpriv_leak_test', 'leaked', false);
	INSERT INTO upgrade_test_unpriv.exec_log
	SELECT source, rolname, rolsuper FROM pg_catalog.pg_roles WHERE rolname = current_user;
	RETURN true;
END;
$$;
CREATE FUNCTION upgrade_test_unpriv.imm_domain_check(topology.topogeometry)
RETURNS boolean LANGUAGE plpgsql IMMUTABLE SET search_path = pg_catalog AS $$
BEGIN
	RAISE DEBUG 'imm_domain_check ran as %', current_user;
	RETURN true;
END;
$$;
CREATE DOMAIN upgrade_test_unpriv.checked_tg AS topology.topogeometry
	CHECK (upgrade_test_unpriv.imm_domain_check(VALUE));
CREATE TABLE upgrade_test_unpriv.carrier(
	k integer CHECK (upgrade_test_unpriv.log_check('sibling_check') AND k > 0),
	tg topology.topogeometry CHECK (upgrade_test_unpriv.log_check('topogeometry_check') AND tg IS NOT NULL),
	dtg upgrade_test_unpriv.checked_tg
);
INSERT INTO upgrade_test_unpriv.carrier VALUES (
	1,
	(1, 1, 1, 1)::topology.topogeometry,
	(1, 1, 2, 1)::topology.topogeometry
);
DELETE FROM upgrade_test_unpriv.exec_log;
RESET ROLE;

DROP FUNCTION upgrade_test.assert_upgrade_refusal(text, text);

CREATE TABLE upgrade_test.force_rls_carrier(
	k integer PRIMARY KEY,
	expected_id bigint,
	tg topology.topogeometry
);
INSERT INTO upgrade_test.force_rls_carrier(k, expected_id, tg)
SELECT id, old_id, tg FROM upgrade_test.feature;
ALTER TABLE upgrade_test.force_rls_carrier ENABLE ROW LEVEL SECURITY;
ALTER TABLE upgrade_test.force_rls_carrier FORCE ROW LEVEL SECURITY;
CREATE POLICY hide_even_carrier_rows ON upgrade_test.force_rls_carrier
USING (k % 2 = 1) WITH CHECK (k % 2 = 1);

CREATE TABLE upgrade_test.default_carrier(
	k integer,
	tg topology.topogeometry DEFAULT ROW(1, 1, 1, 1)::topology.topogeometry
);

CREATE SEQUENCE upgrade_test.volatile_default_sequence START WITH 100;
CREATE TABLE upgrade_test.volatile_default_carrier(
	k integer,
	tg topology.topogeometry DEFAULT ROW(
		1, 1,
		nextval('upgrade_test.volatile_default_sequence'::regclass)::integer,
		1
	)::topology.topogeometry
);
CREATE TABLE upgrade_test.volatile_default_expression_before(expression text NOT NULL);
INSERT INTO upgrade_test.volatile_default_expression_before
SELECT pg_catalog.pg_get_expr(ad.adbin, ad.adrelid)
FROM pg_catalog.pg_attrdef AS ad
WHERE ad.adrelid = 'upgrade_test.volatile_default_carrier'::regclass;
INSERT INTO upgrade_test.volatile_default_carrier(k) VALUES (1);

-- Revert topology.topoelement / topoelementarray to their pre-3.6 base types
-- when upgrading from 3.6+, so domain_test and all constraint/index fixtures
-- exercise the live integer[] -> bigint[] migration.
DO $revert_domains$
BEGIN
	IF EXISTS (
		SELECT 1 FROM pg_catalog.pg_type
		WHERE typnamespace = 'topology'::regnamespace
		  AND typname = 'topoelement'
		  AND typbasetype = 'bigint[]'::regtype
	) THEN
		UPDATE pg_catalog.pg_type
		SET typbasetype = 'integer[]'::regtype, typndims = 1
		WHERE typnamespace = 'topology'::regnamespace AND typname = 'topoelement';
		ALTER DOMAIN topology.topoelement DROP CONSTRAINT IF EXISTS DIMENSIONS;
		ALTER DOMAIN topology.topoelement DROP CONSTRAINT IF EXISTS type_range;
		ALTER DOMAIN topology.topoelement DROP CONSTRAINT IF EXISTS lower_dimension;
		ALTER DOMAIN topology.topoelement ADD CONSTRAINT DIMENSIONS CHECK ( pg_catalog.array_upper(VALUE, 2) IS NULL AND pg_catalog.array_upper(VALUE, 1) = 2 );
		ALTER DOMAIN topology.topoelement ADD CONSTRAINT type_range CHECK ( VALUE[2] > 0 );
		ALTER DOMAIN topology.topoelement ADD CONSTRAINT lower_dimension CHECK ( pg_catalog.array_lower(VALUE, 1) = 1 );
	END IF;

	IF EXISTS (
		SELECT 1 FROM pg_catalog.pg_type
		WHERE typnamespace = 'topology'::regnamespace
		  AND typname = 'topoelementarray'
		  AND typbasetype = 'bigint[][]'::regtype
	) THEN
		UPDATE pg_catalog.pg_type
		SET typbasetype = 'integer[][]'::regtype, typndims = 2
		WHERE typnamespace = 'topology'::regnamespace AND typname = 'topoelementarray';
		ALTER DOMAIN topology.topoelementarray DROP CONSTRAINT IF EXISTS type_range;
		ALTER DOMAIN topology.topoelementarray ADD CONSTRAINT type_range CHECK ( pg_catalog.array_upper(VALUE, 2) = 2 AND pg_catalog.array_upper(VALUE, 3) IS NULL );
	END IF;
END
$revert_domains$;

-- Create some TopoGeometry domain data
CREATE TABLE upgrade_test.domain_test(a topology.topoelement, b topology.topoelementarray);
INSERT INTO upgrade_test.domain_test values (
  '{1,2}'::topology.topoelement,
  '{{2,3}}'::topology.topoelementarray
);

-- Domain indexes, UNIQUE/PRIMARY KEY/FK constraints, expression index, and
-- unprivileged-owner UNIQUE table must survive integer[] -> bigint[] rewrite.
CREATE TABLE upgrade_test.domain_uq_parent(
  el topology.topoelement NOT NULL UNIQUE,
  arr topology.topoelementarray NOT NULL UNIQUE,
  CONSTRAINT domain_uq_composite UNIQUE (el, arr)
);
INSERT INTO upgrade_test.domain_uq_parent VALUES
  ('{1,2}'::topology.topoelement, '{{2,3}}'::topology.topoelementarray),
  ('{4,5}'::topology.topoelement, '{{6,7}}'::topology.topoelementarray);

CREATE TABLE upgrade_test.domain_fk_child(
  id integer PRIMARY KEY,
  parent_el topology.topoelement NOT NULL
    REFERENCES upgrade_test.domain_uq_parent(el)
);
INSERT INTO upgrade_test.domain_fk_child VALUES (1, '{1,2}'::topology.topoelement);

CREATE TABLE upgrade_test.domain_pk_carrier(
  el topology.topoelement PRIMARY KEY,
  note text
);
INSERT INTO upgrade_test.domain_pk_carrier VALUES
  ('{10,1}'::topology.topoelement, 'a'),
  ('{20,2}'::topology.topoelement, 'b');
CLUSTER upgrade_test.domain_pk_carrier USING domain_pk_carrier_pkey;
COMMENT ON INDEX upgrade_test.domain_pk_carrier_pkey IS 'domain pk comment';

CREATE TABLE upgrade_test.domain_idx_carrier(
  el topology.topoelement NOT NULL
);
CREATE INDEX domain_idx_el ON upgrade_test.domain_idx_carrier (el);
CREATE INDEX domain_idx_el_expr ON upgrade_test.domain_idx_carrier ((el[1]));
INSERT INTO upgrade_test.domain_idx_carrier VALUES
  ('{1,2}'::topology.topoelement),
  ('{3,4}'::topology.topoelement);

SET ROLE upgrade_test_unpriv_owner;
CREATE TABLE upgrade_test_unpriv.domain_uq(
  el topology.topoelement NOT NULL UNIQUE
);
INSERT INTO upgrade_test_unpriv.domain_uq VALUES
  ('{7,1}'::topology.topoelement),
  ('{8,2}'::topology.topoelement);
RESET ROLE;

CREATE TABLE upgrade_test.domain_standalone_uq_parent(
  el topology.topoelement NOT NULL
);
CREATE UNIQUE INDEX domain_standalone_uq_idx
  ON upgrade_test.domain_standalone_uq_parent (el);
INSERT INTO upgrade_test.domain_standalone_uq_parent VALUES
  ('{11,1}'::topology.topoelement),
  ('{12,2}'::topology.topoelement);
CREATE TABLE upgrade_test.domain_standalone_fk_child(
  id integer PRIMARY KEY,
  parent_el topology.topoelement NOT NULL
    REFERENCES upgrade_test.domain_standalone_uq_parent(el)
);
INSERT INTO upgrade_test.domain_standalone_fk_child VALUES
  (1, '{11,1}'::topology.topoelement);

CREATE TABLE upgrade_test.domain_part_def(
  k integer NOT NULL,
  el topology.topoelement NOT NULL,
  CONSTRAINT domain_part_def_uq UNIQUE (k, el) WITH (fillfactor=80) DEFERRABLE
) PARTITION BY RANGE (k);
CREATE TABLE upgrade_test.domain_part_def_p1
  PARTITION OF upgrade_test.domain_part_def FOR VALUES FROM (0) TO (10);
INSERT INTO upgrade_test.domain_part_def VALUES
  (1, '{21,1}'::topology.topoelement),
  (2, '{22,2}'::topology.topoelement);

-- Rewriting domain columns during upgrade must not fire table-owned triggers.
CREATE TABLE upgrade_test.domain_trigger_audit(fired boolean NOT NULL);
CREATE TABLE upgrade_test.domain_trigger_carrier(val topology.topoelementarray);
INSERT INTO upgrade_test.domain_trigger_carrier
VALUES ('{{2,3}}'::topology.topoelementarray);
CREATE FUNCTION upgrade_test.record_domain_update()
RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
  INSERT INTO upgrade_test.domain_trigger_audit VALUES (true);
  RETURN NEW;
END;
$$;
CREATE TRIGGER domain_update_audit
AFTER UPDATE ON upgrade_test.domain_trigger_carrier
FOR EACH ROW EXECUTE FUNCTION upgrade_test.record_domain_update();

-- Stored generated domain columns must be refreshed without assigning to them.
CREATE TABLE upgrade_test.domain_generated_carrier (
  id integer GENERATED ALWAYS AS IDENTITY,
  source topology.topoelementarray,
  val topology.topoelementarray
    GENERATED ALWAYS AS (source) STORED
);
INSERT INTO upgrade_test.domain_generated_carrier (source)
VALUES ('{{2,3}}'::topology.topoelementarray);

-- PostgreSQL 14 aborts assert-enabled servers in ALTER DOMAIN ... ADD CONSTRAINT
-- when a stored generated column has the domain type; check early refusal there.
SELECT pg_catalog.current_setting('server_version_num')::integer BETWEEN 140000 AND 149999
	AS pg14_domain_generated_refusal \gset
\if :pg14_domain_generated_refusal
DO $domain_generated_refusal$
DECLARE
	message text;
	state text;
BEGIN
	BEGIN
		PERFORM _postgis_topology_upgrade_user_type_attribute(
			'topogeometry', 'id', 'integer', 'bigint', '3.6.0');
	EXCEPTION WHEN SQLSTATE '55000' THEN
		GET STACKED DIAGNOSTICS state = RETURNED_SQLSTATE, message = MESSAGE_TEXT;
	END;
	IF state IS DISTINCT FROM '55000'
		OR message IS DISTINCT FROM 'Cannot upgrade topology domain types with stored generated columns on PostgreSQL 14: upgrade_test.domain_generated_carrier.val' THEN
		RAISE EXCEPTION 'generated-domain refusal changed migration state (%, %)', state, message;
	END IF;
	INSERT INTO upgrade_test.upgrade_refusal_runs VALUES ('PG14 generated domain');
END
$domain_generated_refusal$;
DROP TABLE upgrade_test.domain_generated_carrier;
\endif

-- Empty partitioned parents with stored generated domain columns must pass
-- preflight only when safe (direct copy); unsafe ones are refused on PG < 17.
SELECT pg_catalog.current_setting('server_version_num')::integer >= 150000
	AS pg15plus_domain_generated_part \gset
\if :pg15plus_domain_generated_part
CREATE TABLE upgrade_test.domain_generated_part (
  id integer GENERATED ALWAYS AS IDENTITY,
  source topology.topoelementarray,
  val topology.topoelementarray
    GENERATED ALWAYS AS (source) STORED
) PARTITION BY RANGE (id);
\endif

DROP FUNCTION _postgis_drop_function_by_identity(text, text, text);
DROP FUNCTION _postgis_drop_function_by_signature(text, text);
DROP FUNCTION _postgis_drop_cast_by_types(text, text, text);
DROP FUNCTION _postgis_topology_upgrade_user_type_attribute(text, text, text, text, text);
DROP FUNCTION _postgis_add_column_to_table(regclass, name, text, boolean, text, text);

-- An unqualified pg_get_function_result(regprocedure) call in an upgrade
-- script can select this exact-match overload instead of the pg_catalog
-- function, whose argument is oid.
CREATE TABLE public.upgrade_test_pg_get_function_result_calls (
	call_count integer NOT NULL
);
INSERT INTO public.upgrade_test_pg_get_function_result_calls VALUES (0);

CREATE FUNCTION public.pg_get_function_result(function_oid regprocedure)
RETURNS text
LANGUAGE plpgsql
AS $$
BEGIN
	UPDATE public.upgrade_test_pg_get_function_result_calls
	SET call_count = call_count + 1;
	RETURN pg_catalog.pg_get_function_result(function_oid::oid);
END;
$$;

-- Simulate the pre-3.6.0 catalog state that needs the upgrade helper.
ALTER TABLE topology.topology DROP COLUMN IF EXISTS useslargeids;

CREATE TABLE public.upgrade_add_column_overload_marker (
	called boolean NOT NULL
);

CREATE FUNCTION public._postgis_add_column_to_table(
	table_name text,
	column_name text,
	data_type text,
	is_not_null boolean,
	default_value text,
	deprecated_in_version text
)
RETURNS void
LANGUAGE plpgsql
AS $marker$
BEGIN
	INSERT INTO public.upgrade_add_column_overload_marker VALUES (true);
END
$marker$;

CREATE TABLE upgrade_test.domain_constraint_callback (
	callback_name text NOT NULL
);

CREATE FUNCTION public.array_upper(bigint[], integer)
RETURNS integer
LANGUAGE plpgsql
SECURITY INVOKER
AS $callback$
BEGIN
	INSERT INTO upgrade_test.domain_constraint_callback VALUES ('array_upper');
	RETURN pg_catalog.array_upper($1, $2);
END
$callback$;

CREATE FUNCTION public.array_lower(bigint[], integer)
RETURNS integer
LANGUAGE plpgsql
SECURITY INVOKER
AS $callback$
BEGIN
	INSERT INTO upgrade_test.domain_constraint_callback VALUES ('array_lower');
	RETURN pg_catalog.array_lower($1, $2);
END
$callback$;

-- Simulate a stale topology catalog row after its schema was removed.
CREATE SCHEMA dropped_schema_test;
INSERT INTO topology.topology (name, srid, precision, hasz)
VALUES ('dropped_schema_test', 0, 0, false);
DROP SCHEMA dropped_schema_test CASCADE;

-- Inherited carriers must be refreshed through their parent without a
-- duplicate ALTER TABLE on each inherited child.
CREATE TABLE upgrade_test.inherited_parent(
	id integer, label text DEFAULT 'kept', tg topology.topogeometry);
CREATE TABLE upgrade_test.inherited_child_a(extra text)
	INHERITS (upgrade_test.inherited_parent);
CREATE TABLE upgrade_test.inherited_child_b(extra integer)
	INHERITS (upgrade_test.inherited_parent);
CREATE TABLE upgrade_test.inherited_noncarrier_parent(k integer PRIMARY KEY);
CREATE TABLE upgrade_test.inherited_noncarrier_child(tg topology.topogeometry)
	INHERITS (upgrade_test.inherited_noncarrier_parent);
INSERT INTO upgrade_test.inherited_parent(id,tg)
	SELECT 101,tg FROM upgrade_test.feature WHERE id=1;
INSERT INTO upgrade_test.inherited_child_a(id,extra,tg)
	SELECT 102,'child a',tg FROM upgrade_test.feature WHERE id=1;
INSERT INTO upgrade_test.inherited_child_b(id,extra,tg)
	SELECT 103,103,tg FROM upgrade_test.feature WHERE id=1;
INSERT INTO upgrade_test.inherited_noncarrier_child(k,tg)
	SELECT 104,tg FROM upgrade_test.feature WHERE id=1;

-- Standalone table-rowtype dependency ordering (no pg_inherits):
-- rowtype_carrier_a (lower OID) <- rowtype_carrier_b (nested rowtype) & rowtype_carrier_c (rowtype[]).
CREATE TABLE upgrade_test.rowtype_carrier_a(
	k integer PRIMARY KEY,
	g topology.topogeometry
);
INSERT INTO upgrade_test.rowtype_carrier_a(k, g)
SELECT id, tg FROM upgrade_test.feature WHERE tg IS NOT NULL;
CREATE TABLE upgrade_test.rowtype_carrier_b(
	k integer PRIMARY KEY,
	nested upgrade_test.rowtype_carrier_a
);
INSERT INTO upgrade_test.rowtype_carrier_b(k, nested)
SELECT a.k, a FROM upgrade_test.rowtype_carrier_a AS a;
CREATE TABLE upgrade_test.rowtype_carrier_c(
	k integer PRIMARY KEY,
	nested_arr upgrade_test.rowtype_carrier_a[]
);
INSERT INTO upgrade_test.rowtype_carrier_c(k, nested_arr)
SELECT 1, ARRAY(SELECT a FROM upgrade_test.rowtype_carrier_a AS a ORDER BY a.k);

-- Bounded 12-table rowtype chain + 4x4 wide layered DAG (regression guard against
-- exponential path enumeration in table-rowtype dependency ordering).
DO $chain_dag_setup$
DECLARE
	i integer;
	lvl integer;
	col integer;
BEGIN
	EXECUTE 'CREATE TABLE upgrade_test.rowtype_chain_01 (k integer PRIMARY KEY, g topology.topogeometry)';
	EXECUTE 'INSERT INTO upgrade_test.rowtype_chain_01 (k, g) SELECT id, tg FROM upgrade_test.feature WHERE id = 1';
	FOR i IN 2..12 LOOP
		EXECUTE pg_catalog.format(
			'CREATE TABLE upgrade_test.rowtype_chain_%s (k integer PRIMARY KEY, parent upgrade_test.rowtype_chain_%s)',
			pg_catalog.lpad(i::text, 2, '0'),
			pg_catalog.lpad((i - 1)::text, 2, '0')
		);
		EXECUTE pg_catalog.format(
			'INSERT INTO upgrade_test.rowtype_chain_%s (k, parent) SELECT k, p FROM upgrade_test.rowtype_chain_%s AS p',
			pg_catalog.lpad(i::text, 2, '0'),
			pg_catalog.lpad((i - 1)::text, 2, '0')
		);
	END LOOP;

	FOR col IN 0..3 LOOP
		EXECUTE pg_catalog.format(
			'CREATE TABLE upgrade_test.rowtype_dag_0_%s (k integer PRIMARY KEY, g topology.topogeometry)',
			col
		);
		EXECUTE pg_catalog.format(
			'INSERT INTO upgrade_test.rowtype_dag_0_%s (k, g) SELECT id, tg FROM upgrade_test.feature WHERE id = 1',
			col
		);
	END LOOP;

	FOR lvl IN 1..3 LOOP
		FOR col IN 0..3 LOOP
			EXECUTE pg_catalog.format(
				'CREATE TABLE upgrade_test.rowtype_dag_%s_%s (k integer PRIMARY KEY, ' ||
				'p0 upgrade_test.rowtype_dag_%s_0, ' ||
				'p1 upgrade_test.rowtype_dag_%s_1, ' ||
				'p2 upgrade_test.rowtype_dag_%s_2, ' ||
				'p3 upgrade_test.rowtype_dag_%s_3)',
				lvl, col, lvl - 1, lvl - 1, lvl - 1, lvl - 1
			);
			EXECUTE pg_catalog.format(
				'INSERT INTO upgrade_test.rowtype_dag_%s_%s (k, p0, p1, p2, p3) ' ||
				'SELECT d0.k, d0, d1, d2, d3 ' ||
				'FROM upgrade_test.rowtype_dag_%s_0 AS d0 ' ||
				'JOIN upgrade_test.rowtype_dag_%s_1 AS d1 ON d1.k = d0.k ' ||
				'JOIN upgrade_test.rowtype_dag_%s_2 AS d2 ON d2.k = d0.k ' ||
				'JOIN upgrade_test.rowtype_dag_%s_3 AS d3 ON d3.k = d0.k',
				lvl, col, lvl - 1, lvl - 1, lvl - 1, lvl - 1
			);
		END LOOP;
	END LOOP;
END
$chain_dag_setup$;

ALTER TABLE topology.layer DROP CONSTRAINT IF EXISTS layer_child_fkey;

-- #4862: the view keeps the pre-upgrade function OID.
CREATE VIEW upgrade_test.validation_issues AS
SELECT error FROM topology.ValidateTopology('upgrade_test');

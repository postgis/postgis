SELECT * FROM topology.layer;
\d upgrade_test.feature

DO $preflight_coverage_after_upgrade$
DECLARE
	expected_cases integer := 16;
BEGIN
	IF pg_catalog.current_setting('wal_level') = 'logical'
		AND pg_catalog.has_database_privilege(current_user, pg_catalog.current_database(), 'CREATE') THEN
		expected_cases := expected_cases + 1;
	END IF;
	IF pg_catalog.current_setting('server_version_num')::integer BETWEEN 140000 AND 149999 THEN
		expected_cases := expected_cases + 1;
	END IF;
	IF (SELECT count(*) FROM upgrade_test.upgrade_refusal_runs) <> expected_cases THEN
		RAISE EXCEPTION 'preflight fixtures did not all execute: expected %, saw %',
			expected_cases, (SELECT count(*) FROM upgrade_test.upgrade_refusal_runs);
	END IF;
	IF (SELECT atttypid FROM pg_catalog.pg_attribute
		WHERE attrelid = (SELECT typrelid FROM pg_catalog.pg_type
			WHERE oid = 'topology.topogeometry'::regtype)
		  AND attname = 'id') <> 'bigint'::regtype THEN
		RAISE EXCEPTION 'topology.topogeometry.id was not upgraded to bigint';
	END IF;
	IF NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_constraint AS con
		JOIN pg_catalog.pg_type AS typ ON typ.oid = con.contypid
		JOIN pg_catalog.pg_namespace AS ns ON ns.oid = typ.typnamespace
		WHERE ns.nspname = 'upgrade_test' AND typ.typname = 'tg_checked'
		  AND con.conname = 'tg_checked_check' AND con.convalidated)
		OR NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_constraint AS con
		JOIN pg_catalog.pg_type AS typ ON typ.oid = con.contypid
		JOIN pg_catalog.pg_namespace AS ns ON ns.oid = typ.typnamespace
		WHERE ns.nspname = 'upgrade_test' AND typ.typname = 'tg_checked'
		  AND con.conname = 'tg_checked_unvalidated' AND NOT con.convalidated
		  AND pg_catalog.obj_description(con.oid, 'pg_constraint') =
			'unvalidated domain check survives upgrade')
		OR (SELECT pg_catalog.pg_get_expr(typdefaultbin, 0)
			FROM pg_catalog.pg_type
			WHERE oid = 'upgrade_test.tg_checked'::regtype) IS NULL
		OR (SELECT count(*) FROM upgrade_test.checked_domain_carrier
			WHERE (tg).id > 0) <> 1
		OR (SELECT count(*) FROM upgrade_test.checked_domain_array_carrier
			WHERE (arr[1]).id > 0) <> 1 THEN
		RAISE EXCEPTION 'TopoGeometry domain CHECK, DEFAULT, or array values were not restored';
	END IF;
	INSERT INTO upgrade_test.checked_domain_carrier(k) VALUES (999);
	IF (SELECT (tg).id FROM upgrade_test.checked_domain_carrier WHERE k = 999) <> 8 THEN
		RAISE EXCEPTION 'TopoGeometry domain DEFAULT did not evaluate after upgrade';
	END IF;
END
$preflight_coverage_after_upgrade$;
DROP TABLE upgrade_test.upgrade_refusal_runs;

DO $test$
BEGIN
  IF EXISTS (SELECT 1 FROM upgrade_test.domain_trigger_audit) THEN
    RAISE EXCEPTION 'domain storage rewrite fired an application UPDATE trigger';
  END IF;
	IF EXISTS (
		SELECT 1 FROM upgrade_test.feature
		WHERE (tg).topology_id IS DISTINCT FROM old_topology_id
		   OR (tg).layer_id IS DISTINCT FROM old_layer_id
		   OR (tg).id IS DISTINCT FROM old_id
		   OR (tg).type IS DISTINCT FROM old_type
		   OR (pg_catalog.pg_column_size(tg) IS NULL) IS DISTINCT FROM old_tg_is_null
	) THEN
		RAISE EXCEPTION 'TopoGeometry values were corrupted during integer-to-bigint upgrade';
	END IF;
END
$test$;

DO $test$
BEGIN
  IF pg_catalog.to_regclass('upgrade_test.domain_generated_carrier') IS NOT NULL THEN
    IF NOT EXISTS (
      SELECT 1 FROM upgrade_test.domain_generated_carrier
      WHERE source = '{{2,3}}'::bigint[][]
        AND val = '{{2,3}}'::bigint[][]
        AND pg_catalog.substring(pg_catalog.array_send(val), 9, 4) = E'\\x00000014'::bytea
    ) THEN
      RAISE EXCEPTION 'topology upgrade did not refresh a stored generated domain column';
    END IF;
  END IF;
  IF pg_catalog.to_regclass('upgrade_test.domain_generated_part') IS NOT NULL THEN
    CREATE TABLE upgrade_test.domain_generated_part_p1
      PARTITION OF upgrade_test.domain_generated_part FOR VALUES FROM (1) TO (100);
    INSERT INTO upgrade_test.domain_generated_part (source)
    VALUES ('{{2,3}}'::topology.topoelementarray);
    IF NOT EXISTS (
      SELECT 1 FROM upgrade_test.domain_generated_part
      WHERE source = '{{2,3}}'::bigint[][]
        AND val = '{{2,3}}'::bigint[][]
        AND pg_catalog.substring(pg_catalog.array_send(val), 9, 4) = E'\\x00000014'::bytea
    ) THEN
      RAISE EXCEPTION 'topology upgrade corrupted partitioned stored generated domain column';
    END IF;
    DROP TABLE upgrade_test.domain_generated_part_p1;
  END IF;
	IF (SELECT pg_catalog.count(*) FROM upgrade_test.topogeometry_upgrade_audit) <> 0 THEN
		RAISE EXCEPTION 'application audit trigger fired during TopoGeometry migration';
	END IF;
	IF NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_trigger
		WHERE tgrelid = 'upgrade_test.partitioned_carrier_leaf_a'::regclass
		  AND tgname = 'partition_tg' AND tgenabled = 'D'
		  AND pg_catalog.obj_description(oid, 'pg_trigger') = 'disabled on this leaf') THEN
		RAISE EXCEPTION 'partition trigger state or comment changed during upgrade';
	END IF;
	IF pg_catalog.current_setting('server_version_num')::integer < 150000 AND NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_trigger
		WHERE tgrelid = 'upgrade_test.partitioned_carrier_leaf_a'::regclass
		  AND tgname = 'leaf_trigger' AND tgparentid <> 0) THEN
		RAISE EXCEPTION 'partition trigger lost its local name during upgrade';
	END IF;
	INSERT INTO upgrade_test.partitioned_carrier VALUES
		(21, '(1,1,42,2)'), (22, '(1,1,43,2)'),
		(71, '(1,1,42,2)'), (72, '(1,1,43,2)');
	IF (SELECT pg_catalog.array_agg(k ORDER BY k) FROM upgrade_test.topogeometry_upgrade_audit)
		IS DISTINCT FROM ARRAY[22,71] THEN
		RAISE EXCEPTION 'partition triggers fired on the wrong rows after upgrade';
	END IF;
	DELETE FROM upgrade_test.partitioned_carrier WHERE k IN (21, 22, 71, 72);
	IF (SELECT fired FROM upgrade_test.always_trigger_fires) <> 0 THEN
		RAISE EXCEPTION 'ENABLE ALWAYS trigger fired during Pure DDL TopoGeometry migration';
	END IF;
	IF pg_catalog.obj_description(
		(SELECT oid FROM pg_catalog.pg_trigger
		 WHERE tgrelid = 'upgrade_test.trigger_when_carrier'::regclass
		   AND tgname = 'trigger_when_tg'), 'pg_trigger')
		IS DISTINCT FROM 'column WHEN trigger survives upgrade' THEN
		RAISE EXCEPTION 'column-dependent WHEN trigger comment was lost';
	END IF;
	UPDATE upgrade_test.trigger_when_carrier
	SET tg = ROW((tg).topology_id, (tg).layer_id, 42, (tg).type)::topology.topogeometry;
	IF (SELECT fires FROM upgrade_test.trigger_when_carrier) <> 1 THEN
		RAISE EXCEPTION 'column-dependent WHEN trigger did not fire post-upgrade';
	END IF;
	IF NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_rewrite
		WHERE ev_class = 'upgrade_test.rule_always_carrier'::regclass
		  AND rulename = 'rule_always_upd_nothing'
		  AND ev_enabled = 'A') THEN
		RAISE EXCEPTION 'ENABLE ALWAYS rule was lost during upgrade';
	END IF;
	UPDATE upgrade_test.rule_always_carrier SET k = k + 1;
	IF (SELECT k FROM upgrade_test.rule_always_carrier) <> 1 THEN
		RAISE EXCEPTION 'ENABLE ALWAYS DO INSTEAD NOTHING rule did not remain active';
	END IF;
	IF EXISTS (
		SELECT 1 FROM upgrade_test.force_rls_carrier
		WHERE (tg).id IS DISTINCT FROM expected_id
	) THEN
		RAISE EXCEPTION 'FORCE ROW LEVEL SECURITY hid TopoGeometry carrier rows';
	END IF;
	IF (SELECT count(*) FROM upgrade_test.range_carrier
		WHERE span @> ROW(1, 1, 5, 1)::topology.topogeometry
		  AND spans @> ROW(1, 1, 8, 1)::topology.topogeometry
		  AND NOT (spans @> ROW(1, 1, 6, 1)::topology.topogeometry)) <> 1 THEN
		RAISE EXCEPTION 'TopoGeometry RANGE or MULTIRANGE values were corrupted';
	END IF;
END
$test$;

SELECT EXISTS (
	SELECT 1 FROM pg_catalog.pg_extension WHERE extname = 'amcheck'
) AS has_amcheck \gset

DO $preserved_dependencies_after_upgrade$
DECLARE
	indexed_count integer;
	seqscan_count integer;
	partition_child_index regclass;
	partition_plan json;
	prior_enable_seqscan text;
	-- The pgextwlist CI recipe upgrades extensions as the database owner.
	expected_acl_grantor oid := CASE WHEN EXISTS (
		SELECT 1
		FROM pg_catalog.pg_database AS db
		JOIN pg_catalog.pg_roles AS owner ON owner.oid = db.datdba
		WHERE db.datname = current_database() AND NOT owner.rolsuper
		  AND EXISTS (SELECT 1 FROM pg_catalog.pg_extension WHERE extname = 'postgis_topology')
		  AND 'postgis_topology' = ANY (pg_catalog.string_to_array(
			pg_catalog.current_setting('extwlist.extensions', true), ','))
	) THEN (
		SELECT relowner FROM pg_catalog.pg_class
		WHERE oid = 'upgrade_test.delegated_acl_view'::regclass
	) ELSE 'upgrade_test_acl_delegate'::regrole::oid END;
	has_amcheck boolean := EXISTS (
		SELECT 1 FROM pg_catalog.pg_extension WHERE extname = 'amcheck');
BEGIN
	IF NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_constraint
		WHERE conrelid = 'upgrade_test.feature'::regclass
		  AND conname = 'check_topogeom_tg' AND contype = 'c')
		OR NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_constraint
		WHERE conrelid = 'upgrade_test.check_carrier'::regclass
		  AND contype = 'c' AND pg_catalog.pg_get_constraintdef(oid) LIKE '%tg%id%')
		OR NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_constraint
		WHERE conrelid = 'upgrade_test.unique_tg_target'::regclass AND contype = 'u')
		OR NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_constraint
		WHERE conrelid = 'upgrade_test.foreign_tg_carrier'::regclass AND contype = 'f') THEN
		RAISE EXCEPTION 'TopoGeometry carrier constraints were not restored';
	END IF;
	IF NOT EXISTS (
		SELECT 1
		FROM pg_catalog.pg_constraint AS con
		JOIN pg_catalog.pg_index AS ix ON ix.indexrelid = con.conindid
		WHERE con.conrelid = 'upgrade_test.constraint_index_metadata_carrier'::regclass
		  AND con.conname = 'constraint_index_metadata_tg_key'
		  AND ix.indisclustered
		  AND pg_catalog.obj_description(con.conindid, 'pg_class') = 'manual metadata')
		OR NOT EXISTS (
		SELECT 1 FROM upgrade_test.constraint_index_metadata_carrier AS carrier
		WHERE carrier.tg::text = (
			SELECT feature.tg::text FROM upgrade_test.feature AS feature
			WHERE feature.tg IS NOT NULL LIMIT 1)) THEN
		RAISE EXCEPTION 'constraint-backed TopoGeometry index, CLUSTER ON, or comment was not restored';
	END IF;
	IF pg_catalog.obj_description((SELECT oid FROM pg_catalog.pg_constraint
		WHERE conrelid = 'upgrade_test.inherited_feature'::regclass
		  AND conname = 'check_inherited_tg'), 'pg_constraint')
			IS DISTINCT FROM 'preserve parent check comment'
		OR pg_catalog.obj_description((SELECT oid FROM pg_catalog.pg_constraint
			WHERE conrelid = 'upgrade_test.inherited_feature_child'::regclass
			  AND conname = 'check_inherited_tg'), 'pg_constraint')
			IS DISTINCT FROM 'preserve inherited check comment'
		OR NOT EXISTS (
			SELECT 1 FROM pg_catalog.pg_constraint AS child
			JOIN pg_catalog.pg_constraint AS sibling ON sibling.conname = child.conname
			WHERE child.conrelid = 'upgrade_test.inherited_feature_local'::regclass
			  AND sibling.conrelid = 'upgrade_test.inherited_feature_child'::regclass
			  AND child.conname = 'check_inherited_tg'
			  AND child.conislocal AND NOT sibling.conislocal
			  AND child.coninhcount = 1 AND sibling.coninhcount = 1
			  AND pg_catalog.pg_get_constraintdef(child.oid) = pg_catalog.pg_get_constraintdef(sibling.oid))
		OR (SELECT (tg).id FROM upgrade_test.inherited_feature_local) IS DISTINCT FROM 42
		OR (SELECT count(*) FROM upgrade_test.inherited_feature) <> 3
		OR (SELECT count(*) FROM upgrade_test.inherited_feature_child) <> 1 THEN
		RAISE EXCEPTION 'inherited TopoGeometry constraints or rows were not restored';
	END IF;
	IF (SELECT count(*) FROM pg_catalog.pg_constraint
		WHERE conrelid IN ('upgrade_test.inherited_feature'::regclass,
			'upgrade_test.inherited_feature_child'::regclass, 'upgrade_test.inherited_feature_local'::regclass)
		  AND conname = 'child_valid'
		  AND convalidated = (conrelid = 'upgrade_test.inherited_feature_child'::regclass)) <> 3 THEN
		RAISE EXCEPTION 'inherited CHECK validation changed during upgrade';
	END IF;
	IF pg_catalog.current_setting('server_version_num')::integer >= 190000 THEN
		IF (SELECT count(*) FROM pg_catalog.pg_constraint
			WHERE conrelid IN ('upgrade_test.inherited_feature'::regclass,
				'upgrade_test.inherited_feature_child'::regclass, 'upgrade_test.inherited_feature_local'::regclass)
			  AND conname = 'child_enforced' AND convalidated = conenforced
			  AND conenforced = (conrelid = 'upgrade_test.inherited_feature_child'::regclass)) <> 3 THEN
			RAISE EXCEPTION 'inherited CHECK enforcement changed during upgrade';
		END IF;
	END IF;
	IF NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_indexes
		WHERE schemaname = 'upgrade_test' AND indexname = 'upgrade_test_feature_tg_id_idx')
		OR NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_indexes
		WHERE schemaname = 'upgrade_test' AND indexname = 'whole_index_carrier_tg_idx')
		OR NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_indexes
		WHERE schemaname = 'upgrade_test' AND indexname = 'partitioned_index_carrier_tg_idx')
		OR pg_catalog.obj_description(
			'upgrade_test.index_metadata_carrier_tg_id_idx'::regclass, 'pg_class')
			IS DISTINCT FROM 'must survive upgrade'
		OR NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_index AS ix
		WHERE ix.indexrelid = 'upgrade_test.clustered_expr_carrier_g_id_idx'::regclass
		  AND ix.indisclustered
		  AND ix.indisvalid AND ix.indisready)
		OR pg_catalog.obj_description(
			'upgrade_test.clustered_expr_carrier_g_id_idx'::regclass, 'pg_class')
			IS DISTINCT FROM 'clustered expression index metadata' THEN
		RAISE EXCEPTION 'TopoGeometry carrier indexes, CLUSTER ON, or index comments were not restored';
	END IF;
	IF NOT EXISTS (
		SELECT 1
		FROM pg_catalog.pg_class AS c
		JOIN pg_catalog.pg_index AS ix ON ix.indrelid = c.oid
		WHERE c.oid = 'upgrade_test.replident_idx_carrier'::regclass
		  AND c.relreplident = 'i'
		  AND ix.indexrelid = 'upgrade_test.replident_idx_carrier_g_idx'::regclass
		  AND ix.indisreplident
		  AND ix.indisvalid AND ix.indisready
	) OR NOT EXISTS (
		SELECT 1
		FROM pg_catalog.pg_class AS c
		JOIN pg_catalog.pg_constraint AS con ON con.conrelid = c.oid
		JOIN pg_catalog.pg_index AS ix ON ix.indexrelid = con.conindid
		WHERE c.oid = 'upgrade_test.replident_con_carrier'::regclass
		  AND c.relreplident = 'i'
		  AND con.conname = 'replident_con_carrier_g_key'
		  AND ix.indisreplident
		  AND ix.indisvalid AND ix.indisready
	) OR NOT EXISTS (
		SELECT 1
		FROM pg_catalog.pg_class AS c
		JOIN pg_catalog.pg_index AS ix ON ix.indrelid = c.oid
		JOIN pg_catalog.pg_class AS idx ON idx.oid = ix.indexrelid
		WHERE c.oid = 'upgrade_test.replident_part_carrier'::regclass
		  AND c.relreplident = 'i'
		  AND idx.oid = 'upgrade_test.replident_part_carrier_kg_idx'::regclass
		  AND idx.relkind = 'I'
		  AND ix.indisreplident
		  AND ix.indisvalid AND ix.indisready
	) OR NOT EXISTS (
		SELECT 1
		FROM pg_catalog.pg_class AS c
		JOIN pg_catalog.pg_index AS ix ON ix.indrelid = c.oid
		JOIN pg_catalog.pg_class AS idx ON idx.oid = ix.indexrelid
		WHERE c.oid = 'upgrade_test.replident_part_carrier_leaf'::regclass
		  AND c.relreplident = 'i'
		  AND idx.oid = 'upgrade_test.replident_part_carrier_leaf_kg_idx'::regclass
		  AND idx.relkind = 'i'
		  AND ix.indisreplident
		  AND ix.indisvalid AND ix.indisready
	) OR NOT EXISTS (
		SELECT 1
		FROM pg_catalog.pg_class AS c
		JOIN pg_catalog.pg_constraint AS con ON con.conrelid = c.oid
		JOIN pg_catalog.pg_index AS ix ON ix.indexrelid = con.conindid
		JOIN pg_catalog.pg_class AS idx ON idx.oid = ix.indexrelid
		WHERE c.oid = 'upgrade_test.replident_part_con_carrier'::regclass
		  AND c.relreplident = 'i'
		  AND con.conname = 'replident_part_con_carrier_kg_key'
		  AND idx.relkind = 'I'
		  AND ix.indisreplident
		  AND ix.indisvalid AND ix.indisready
	) OR NOT EXISTS (
		SELECT 1
		FROM pg_catalog.pg_class AS c
		JOIN pg_catalog.pg_constraint AS con ON con.conrelid = c.oid
		JOIN pg_catalog.pg_index AS ix ON ix.indexrelid = con.conindid
		JOIN pg_catalog.pg_class AS idx ON idx.oid = ix.indexrelid
		WHERE c.oid = 'upgrade_test.replident_part_con_carrier_leaf'::regclass
		  AND c.relreplident = 'i'
		  AND idx.oid = 'upgrade_test.replident_part_con_carrier_leaf_kg_key'::regclass
		  AND idx.relkind = 'i'
		  AND ix.indisreplident
		  AND ix.indisvalid AND ix.indisready
	) THEN
		RAISE EXCEPTION 'TopoGeometry carrier REPLICA IDENTITY USING INDEX was not restored';
	END IF;
	IF NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_attribute
		WHERE attrelid = 'upgrade_test.expr_stats_carrier_g_id_idx'::regclass
		  AND attnum = 1 AND attstattarget = 731
	) THEN
		RAISE EXCEPTION 'expression index column statistics target was not restored';
	END IF;
	IF (SELECT count(*) FROM pg_catalog.pg_index AS ix
		WHERE ix.indrelid IN ('upgrade_test.partitioned_index_carrier'::regclass,
			'upgrade_test.partitioned_index_carrier_leaf'::regclass,
			'upgrade_test.partitioned_index_carrier_leaf2'::regclass)
		  AND ix.indisvalid AND ix.indisready) <> 3
		OR (SELECT count(*) FROM upgrade_test.partitioned_index_carrier
			WHERE tg IS NOT NULL) <> 2
		OR pg_catalog.obj_description(
			'upgrade_test.partitioned_index_carrier_custom_child_idx'::regclass, 'pg_class')
			IS DISTINCT FROM 'child index metadata survives upgrade' THEN
		RAISE EXCEPTION 'partitioned TopoGeometry index was not rebuilt and attached to its child';
	END IF;
	SELECT ix.indexrelid::regclass INTO partition_child_index
	FROM pg_catalog.pg_index AS ix
	WHERE ix.indrelid = 'upgrade_test.partitioned_index_carrier_leaf'::regclass
	  AND ix.indisvalid AND ix.indisready;
	IF partition_child_index IS NULL OR NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_inherits AS inheritance
		WHERE inheritance.inhparent = 'upgrade_test.partitioned_index_carrier_tg_idx'::regclass
		  AND inheritance.inhrelid = partition_child_index::oid) THEN
		RAISE EXCEPTION 'partition child index is not attached to its parent';
	END IF;
	IF has_amcheck THEN
		FOR partition_child_index IN
			SELECT ix.indexrelid::regclass
			FROM pg_catalog.pg_index AS ix
			WHERE ix.indrelid IN ('upgrade_test.partitioned_index_carrier_leaf'::regclass,
				'upgrade_test.partitioned_index_carrier_leaf2'::regclass)
			  AND ix.indisvalid AND ix.indisready
		LOOP
			PERFORM public.bt_index_check(partition_child_index, true);
		END LOOP;
		PERFORM public.bt_index_check('upgrade_test.whole_index_carrier_tg_idx'::regclass, true);
		PERFORM public.bt_index_check('upgrade_test.unique_tg_target_tg_key'::regclass, true);
		PERFORM public.bt_index_parent_check('upgrade_test.unique_tg_target_tg_key'::regclass, true, true);
		PERFORM public.bt_index_check('upgrade_test.replident_idx_carrier_g_idx'::regclass, true);
		PERFORM public.bt_index_check('upgrade_test.replident_con_carrier_g_key'::regclass, true);
		PERFORM public.bt_index_check('upgrade_test.replident_part_carrier_leaf_kg_idx'::regclass, true);
		PERFORM public.bt_index_check('upgrade_test.replident_part_con_carrier_leaf_kg_key'::regclass, true);
	END IF;
	-- Verify UNIQUE (tg) order and duplicate rejection explicitly too.
	BEGIN
		INSERT INTO upgrade_test.unique_tg_target
		VALUES (ROW(1, 1, 1, 1)::topology.topogeometry);
		RAISE EXCEPTION 'duplicate insert into unique_tg_target was not rejected';
	EXCEPTION WHEN unique_violation THEN
		NULL;
	END;
	IF (SELECT pg_catalog.array_agg((tg).type ORDER BY tg)
		FROM upgrade_test.unique_tg_target) IS DISTINCT FROM ARRAY[1, 2, 3]::integer[] THEN
		RAISE EXCEPTION 'unique_tg_target ordering changed after upgrade';
	END IF;

	prior_enable_seqscan := pg_catalog.current_setting('enable_seqscan');
	PERFORM pg_catalog.set_config('enable_seqscan', 'off', true);
	EXECUTE 'EXPLAIN (FORMAT JSON) SELECT k FROM upgrade_test.partitioned_index_carrier '
		|| 'WHERE id(tg) = 1' INTO partition_plan;
	PERFORM pg_catalog.set_config('enable_seqscan', prior_enable_seqscan, true);
	IF partition_plan::text NOT LIKE '%' || (
		SELECT relname FROM pg_catalog.pg_class WHERE oid = partition_child_index::oid) || '%' THEN
		RAISE EXCEPTION 'partition child TopoGeometry index was not selected by the planner: %', partition_plan;
	END IF;
	IF (SELECT count(*) FROM upgrade_test.unique_tg_target) <> 3
		OR (SELECT count(*) FROM upgrade_test.foreign_tg_carrier) <> 3 THEN
		RAISE EXCEPTION 'three-row UNIQUE/FK TopoGeometry values sharing (topology_id, layer_id, id) were lost';
	END IF;
	IF NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_constraint
		WHERE conrelid = 'upgrade_test.include_exclude_carrier'::regclass
		  AND conname = 'include_exclude_uq' AND contype = 'u')
		OR NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_constraint
		WHERE conrelid = 'upgrade_test.include_exclude_carrier'::regclass
		  AND conname = 'include_exclude_excl' AND contype = 'x')
		OR NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_constraint
		WHERE conrelid = 'upgrade_test.include_exclude_carrier'::regclass
		  AND conname = 'non_carrier_expr_ck' AND contype = 'c')
		OR (SELECT count(*) FROM upgrade_test.include_exclude_carrier) <> 1 THEN
		RAISE EXCEPTION 'INCLUDE/EXCLUDE or non-carrier CHECK constraints were not restored';
	END IF;
	IF pg_catalog.obj_description('upgrade_test.aaa_custom_leaf_idx'::regclass, 'pg_class')
			IS DISTINCT FROM 'subpartition leaf index comment'
		OR pg_catalog.obj_description('upgrade_test.part_uq_custom_leaf_idx'::regclass, 'pg_class')
			IS DISTINCT FROM 'partition unique backing index comment'
		OR NOT EXISTS (
			SELECT 1 FROM pg_catalog.pg_constraint
			WHERE conrelid = 'upgrade_test.part_attach_leaf'::regclass
			  AND conname = 'part_attach_custom_uq' AND conparentid <> 0)
		OR (SELECT count(*) FROM upgrade_test.part_attach_carrier) <> 1
		OR NOT EXISTS (
			SELECT 1 FROM pg_catalog.pg_class
			WHERE oid = 'upgrade_test.partitioned_index_with_opts_idx'::regclass
			  AND reloptions @> ARRAY['fillfactor=80'])
		OR NOT EXISTS (
			SELECT 1 FROM pg_catalog.pg_index AS ix
			JOIN pg_catalog.pg_class AS ic ON ic.oid = ix.indexrelid
			WHERE ix.indrelid = 'upgrade_test.partitioned_opts_leaf'::regclass
			  AND ic.reloptions @> ARRAY['fillfactor=80']) THEN
		RAISE EXCEPTION '3-level subpartition, ATTACH PARTITION constraint, or partitioned index fillfactor metadata was lost';
	END IF;
	IF NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_index AS ix
		WHERE ix.indexrelid = 'upgrade_test.prt_expr_k_gid_idx'::regclass
		  AND ix.indisvalid AND ix.indisready)
		OR NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_inherits AS ih
		JOIN pg_catalog.pg_index AS ix ON ix.indexrelid = ih.inhrelid
		WHERE ih.inhparent = 'upgrade_test.prt_expr_k_gid_idx'::regclass
		  AND ix.indrelid = 'upgrade_test.prt_expr_leaf'::regclass
		  AND ix.indisvalid AND ix.indisready) THEN
		RAISE EXCEPTION 'partitioned unique expression index prt_expr was not restored validly';
	END IF;
	BEGIN
		INSERT INTO upgrade_test.prt_expr
		SELECT 1, ROW((tg).topology_id, (tg).layer_id, 3, (tg).type)::topology.topogeometry
		FROM upgrade_test.feature WHERE tg IS NOT NULL LIMIT 1;
		RAISE EXCEPTION 'duplicate insert into prt_expr was not rejected';
	EXCEPTION WHEN unique_violation THEN
		NULL;
	END;
	IF NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_index AS ix
		WHERE ix.indexrelid = 'upgrade_test.prt_staged_k_gid_idx'::regclass
		  AND NOT ix.indisvalid)
		OR (SELECT count(*) FROM pg_catalog.pg_inherits AS ih
			WHERE ih.inhparent = 'upgrade_test.prt_staged_k_gid_idx'::regclass) <> 1
		OR NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_inherits AS ih
		JOIN pg_catalog.pg_index AS ix ON ix.indexrelid = ih.inhrelid
		WHERE ih.inhparent = 'upgrade_test.prt_staged_k_gid_idx'::regclass
		  AND ih.inhrelid = 'upgrade_test.prt_staged_leaf_a_k_gid_idx'::regclass
		  AND ix.indrelid = 'upgrade_test.prt_staged_leaf_a'::regclass
		  AND ix.indisvalid AND ix.indisready)
		OR (SELECT count(*) FROM pg_catalog.pg_index AS ix
			WHERE ix.indrelid = 'upgrade_test.prt_staged_leaf_b'::regclass) <> 0
		OR (SELECT count(*) FROM upgrade_test.prt_staged_leaf_b) <> 2 THEN
		RAISE EXCEPTION 'staged partitioned unique index prt_staged state changed across upgrade';
	END IF;
	BEGIN
		INSERT INTO upgrade_test.prt_staged_leaf_a
		SELECT 1, ROW((tg).topology_id, (tg).layer_id, 3, (tg).type)::topology.topogeometry
		FROM upgrade_test.feature WHERE tg IS NOT NULL LIMIT 1;
		RAISE EXCEPTION 'duplicate insert into indexed prt_staged_leaf_a was not rejected';
	EXCEPTION WHEN unique_violation THEN
		NULL;
	END;
	INSERT INTO upgrade_test.prt_staged_leaf_b
	SELECT 2, ROW((tg).topology_id, (tg).layer_id, 3, (tg).type)::topology.topogeometry
	FROM upgrade_test.feature WHERE tg IS NOT NULL LIMIT 1;
	IF (SELECT count(*) FROM upgrade_test.prt_staged_leaf_b) <> 3 THEN
		RAISE EXCEPTION 'duplicate insert into unindexed prt_staged_leaf_b did not persist';
	END IF;
	IF NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_index AS ix
		WHERE ix.indexrelid = 'upgrade_test.partial_on_only_carrier_idx'::regclass
		  AND ix.indisvalid AND ix.indisready
		  AND pg_catalog.strpos(
			pg_catalog.pg_get_expr(ix.indpred, ix.indrelid),
			'edition ON ONLY paper') > 0)
		OR NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_inherits AS ih
		JOIN pg_catalog.pg_index AS ix ON ix.indexrelid = ih.inhrelid
		WHERE ih.inhparent = 'upgrade_test.partial_on_only_carrier_idx'::regclass
		  AND ix.indrelid = 'upgrade_test.partial_on_only_carrier_leaf'::regclass
		  AND ix.indisvalid AND ix.indisready
		  AND pg_catalog.strpos(
			pg_catalog.pg_get_expr(ix.indpred, ix.indrelid),
			'edition ON ONLY paper') > 0) THEN
		RAISE EXCEPTION 'partial unique index predicate containing ON ONLY was corrupted';
	END IF;
	BEGIN
		INSERT INTO upgrade_test.partial_on_only_carrier
		SELECT 1, 'edition ON ONLY paper',
			ROW((tg).topology_id, (tg).layer_id, 3, (tg).type)::topology.topogeometry
		FROM upgrade_test.feature WHERE tg IS NOT NULL LIMIT 1;
		RAISE EXCEPTION 'duplicate insert matching ON ONLY predicate was not rejected';
	EXCEPTION WHEN unique_violation THEN
		NULL;
	END;
	INSERT INTO upgrade_test.partial_on_only_carrier
	SELECT 1, 'edition ON paper',
		ROW((tg).topology_id, (tg).layer_id, 3, (tg).type)::topology.topogeometry
	FROM upgrade_test.feature WHERE tg IS NOT NULL LIMIT 1;
	IF (SELECT upgrade_test.safe_fn_with_non_tg_default(tg)
		FROM upgrade_test.feature WHERE tg IS NOT NULL LIMIT 1) <> 2 THEN
		RAISE EXCEPTION 'safe_fn_with_non_tg_default failed after upgrade';
	END IF;
	IF NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_class AS c
		WHERE c.oid = 'upgrade_test.carrier_view'::regclass
		  AND c.reloptions @> ARRAY['security_barrier=true']
		  AND pg_catalog.obj_description(c.oid, 'pg_class') = 'preserve this view comment'
		  AND pg_catalog.col_description(c.oid, 1) = 'preserve column comment'
		  AND EXISTS (SELECT 1 FROM pg_catalog.aclexplode(c.relacl) AS acl
			WHERE acl.grantee = 0 AND acl.privilege_type = 'SELECT'))
		OR (SELECT relacl FROM pg_catalog.pg_class WHERE oid = 'upgrade_test.feature_view'::regclass) IS NOT NULL
		OR (SELECT relacl::text FROM pg_catalog.pg_class WHERE oid = 'upgrade_test.self_revoked_view'::regclass) IS DISTINCT FROM '{}'
		OR (SELECT pg_catalog.array_agg(attname ORDER BY attnum)
			FROM pg_catalog.pg_attribute
			WHERE attrelid = 'upgrade_test.carrier_view'::regclass
			  AND attnum > 0 AND NOT attisdropped)
			IS DISTINCT FROM ARRAY['renamed_tg', 'renamed_id']::name[]
		OR NOT EXISTS (
			SELECT 1 FROM pg_catalog.pg_attribute AS a
			CROSS JOIN LATERAL pg_catalog.aclexplode(a.attacl) AS acl
			WHERE a.attrelid = 'upgrade_test.carrier_view'::regclass
			  AND a.attname = 'renamed_id' AND acl.grantee = 0
			  AND acl.privilege_type = 'SELECT')
		OR NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_class
		WHERE oid = 'upgrade_test.carrier_view_chain'::regclass)
		OR NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_class
		WHERE oid = 'upgrade_test.feature_view_chain'::regclass)
		OR (SELECT (tg).id FROM upgrade_test.direct_cast_view) <> 1
		OR (SELECT tg_id FROM upgrade_test.constructor_view) <> 1
		OR (SELECT count(*) FROM upgrade_test.wholerow_view WHERE (tg).id = 1) <> 1
		OR NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_attrdef
		WHERE adrelid = 'upgrade_test.feature_view'::regclass
		  AND pg_catalog.pg_get_expr(adbin, adrelid) LIKE '%55%')
		OR NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_class AS c
		CROSS JOIN LATERAL pg_catalog.aclexplode(c.relacl) AS acl
		WHERE c.oid = 'upgrade_test.delegated_acl_view'::regclass
		  AND acl.grantor = expected_acl_grantor
		  AND acl.grantee = 0 AND acl.privilege_type = 'SELECT')
		OR NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_attribute AS a
		CROSS JOIN LATERAL pg_catalog.aclexplode(a.attacl) AS acl
		WHERE a.attrelid = 'upgrade_test.delegated_acl_view'::regclass
		  AND a.attname = 'renamed_id'
		  AND acl.grantor = expected_acl_grantor
		  AND acl.grantee = 0 AND acl.privilege_type = 'SELECT')
		OR NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_class AS c
		CROSS JOIN LATERAL pg_catalog.aclexplode(c.relacl) AS acl
		WHERE c.oid = 'upgrade_test.delegated_acl_view'::regclass
		  AND acl.grantor = expected_acl_grantor
		  AND acl.grantee = c.relowner AND NOT acl.is_grantable AND acl.privilege_type = 'SELECT')
		OR NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_class AS c
		JOIN pg_catalog.pg_attribute AS a ON a.attrelid = c.oid
		CROSS JOIN LATERAL pg_catalog.aclexplode(a.attacl) AS acl
		WHERE c.oid = 'upgrade_test.delegated_acl_view'::regclass
		  AND a.attname = 'renamed_id'
		  AND acl.grantor = expected_acl_grantor
		  AND acl.grantee = c.relowner AND NOT acl.is_grantable AND acl.privilege_type = 'SELECT')
		OR EXISTS (
		SELECT 1 FROM pg_catalog.pg_depend AS d
		WHERE d.classid = 'pg_catalog.pg_class'::regclass
		  AND d.objid IN (
			'upgrade_test.carrier_view'::regclass,
			'upgrade_test.carrier_view_chain'::regclass,
			'upgrade_test.feature_view'::regclass,
			'upgrade_test.feature_view_chain'::regclass,
			'upgrade_test.direct_cast_view'::regclass,
			'upgrade_test.constructor_view'::regclass,
			'upgrade_test.wholerow_view'::regclass,
			'upgrade_test.self_revoked_view'::regclass,
			'upgrade_test.delegated_acl_view'::regclass,
			'upgrade_test.view_dependent_mv'::regclass)
		  AND d.refclassid = 'pg_catalog.pg_extension'::regclass
		  AND d.deptype = 'e')
		OR (SELECT count(*) FROM upgrade_test.carrier_view_chain WHERE renamed_id = 1) <> 1 THEN
		RAISE EXCEPTION 'TopoGeometry dependent views or their metadata were not restored';
	END IF;
	-- Verify dependent materialized view metadata (WITH NO DATA, fillfactor, index stats, CLUSTER ON).
	IF NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_class AS c
		WHERE c.oid = 'upgrade_test.view_dependent_mv'::regclass
		  AND c.relkind = 'm'
		  AND NOT c.relispopulated
		  AND c.reloptions @> ARRAY['fillfactor=70']
		  AND pg_catalog.obj_description(c.oid, 'pg_class') = 'dependent matview survives')
		OR NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_index AS ix
		WHERE ix.indexrelid = 'upgrade_test.view_dependent_mv_id_idx'::regclass
		  AND ix.indisclustered
		  AND pg_catalog.obj_description(ix.indexrelid, 'pg_class') = 'matview index comment survives')
		OR NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_attribute
		WHERE attrelid = 'upgrade_test.view_dependent_mv_id_idx'::regclass
		  AND attnum = 1 AND attstattarget = 541) THEN
		RAISE EXCEPTION 'materialized view or matview index metadata was lost';
	END IF;
	IF EXISTS (
		SELECT 1 FROM pg_catalog.pg_tablespace WHERE spcname = 'upgrade_test_mv_ts'
	) AND NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_class AS c
		JOIN pg_catalog.pg_tablespace AS ts ON ts.oid = c.reltablespace
		WHERE c.oid = 'upgrade_test.view_dependent_mv'::regclass
		  AND ts.spcname = 'upgrade_test_mv_ts'
	) THEN
		RAISE EXCEPTION 'materialized view tablespace was not restored';
	END IF;

	PERFORM pg_catalog.set_config('enable_seqscan', 'off', true);
	SELECT count(*) INTO indexed_count
	FROM upgrade_test.feature WHERE id(tg) = 1;
	PERFORM pg_catalog.set_config('enable_indexscan', 'off', true);
	PERFORM pg_catalog.set_config('enable_bitmapscan', 'off', true);
	SELECT count(*) INTO seqscan_count
	FROM upgrade_test.feature WHERE id(tg) = 1;
	IF indexed_count <> seqscan_count OR indexed_count <> 1 THEN
		RAISE EXCEPTION 'index and sequential TopoGeometry lookups disagree (%, %)',
			indexed_count, seqscan_count;
	END IF;
END
$preserved_dependencies_after_upgrade$;

REFRESH MATERIALIZED VIEW upgrade_test.view_dependent_mv;
DO $mv_refresh_check$
BEGIN
	IF (SELECT count(*) FROM upgrade_test.view_dependent_mv WHERE renamed_id = 1) <> 1 THEN
		RAISE EXCEPTION 'refreshed dependent materialized view lost rows';
	END IF;
END
$mv_refresh_check$;

CLUSTER upgrade_test.clustered_expr_carrier;
CLUSTER upgrade_test.constraint_index_metadata_carrier;
SELECT pg_catalog.has_database_privilege(current_user, pg_catalog.current_database(), 'CREATE')
	AS test_replident_publication \gset
\if :test_replident_publication
CREATE PUBLICATION upgrade_test_replident_pub
	FOR TABLE upgrade_test.replident_idx_carrier, upgrade_test.replident_con_carrier;
UPDATE upgrade_test.replident_idx_carrier SET k = k + 10;
UPDATE upgrade_test.replident_con_carrier SET k = k + 10;
DROP PUBLICATION upgrade_test_replident_pub;
CREATE PUBLICATION upgrade_test_replident_part_pub
	FOR TABLE upgrade_test.replident_part_carrier, upgrade_test.replident_part_con_carrier
	WITH (publish_via_partition_root = true);
UPDATE upgrade_test.replident_part_carrier SET k = k + 1;
UPDATE upgrade_test.replident_part_con_carrier SET k = k + 1;
DROP PUBLICATION upgrade_test_replident_part_pub;
DO $replident_update_check$
BEGIN
	IF (SELECT count(*) FROM upgrade_test.replident_idx_carrier WHERE k = 11) <> 1
		OR (SELECT count(*) FROM upgrade_test.replident_con_carrier WHERE k = 11) <> 1
		OR (SELECT count(*) FROM upgrade_test.replident_part_carrier WHERE k = 2) <> 1
		OR (SELECT count(*) FROM upgrade_test.replident_part_con_carrier WHERE k = 2) <> 1 THEN
		RAISE EXCEPTION 'REPLICA IDENTITY USING INDEX publication UPDATE did not update expected rows';
	END IF;
END
$replident_update_check$;
\endif
DO $domain_index_constraint_check$
DECLARE
	has_amcheck boolean := EXISTS (
		SELECT 1 FROM pg_catalog.pg_extension WHERE extname = 'amcheck');
BEGIN
	IF EXISTS (
		SELECT 1 FROM upgrade_test.domain_uq_parent
		WHERE pg_catalog.substring(pg_catalog.array_send(el), 9, 4) <> E'\\x00000014'::bytea
		   OR pg_catalog.substring(pg_catalog.array_send(arr), 9, 4) <> E'\\x00000014'::bytea
	) OR (SELECT count(*) FROM upgrade_test.domain_uq_parent) <> 2 THEN
		RAISE EXCEPTION 'domain_uq_parent rows were not rewritten to bigint arrays';
	END IF;
	IF EXISTS (
		SELECT 1 FROM upgrade_test.domain_fk_child
		WHERE pg_catalog.substring(pg_catalog.array_send(parent_el), 9, 4) <> E'\\x00000014'::bytea
	) THEN
		RAISE EXCEPTION 'domain_fk_child rows were not rewritten to bigint arrays';
	END IF;
	IF EXISTS (
		SELECT 1 FROM upgrade_test.domain_pk_carrier
		WHERE pg_catalog.substring(pg_catalog.array_send(el), 9, 4) <> E'\\x00000014'::bytea
	) OR NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_index
		WHERE indexrelid = 'upgrade_test.domain_pk_carrier_pkey'::regclass
		  AND indisclustered AND indisvalid AND indisready
	) OR pg_catalog.obj_description('upgrade_test.domain_pk_carrier_pkey'::regclass, 'pg_class')
		IS DISTINCT FROM 'domain pk comment' THEN
		RAISE EXCEPTION 'domain_pk_carrier index metadata or bigint array data was lost';
	END IF;
	IF (SELECT count(*) FROM upgrade_test.domain_idx_carrier) <> 2
	   OR NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_index
		WHERE indexrelid = 'upgrade_test.domain_idx_el'::regclass
		  AND indisvalid AND indisready
	   ) OR NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_index
		WHERE indexrelid = 'upgrade_test.domain_idx_el_expr'::regclass
		  AND indisvalid AND indisready
	   ) THEN
		RAISE EXCEPTION 'standalone domain indexes were not restored cleanly';
	END IF;
	IF EXISTS (
		SELECT 1 FROM upgrade_test_unpriv.domain_uq
		WHERE pg_catalog.substring(pg_catalog.array_send(el), 9, 4) <> E'\\x00000014'::bytea
	) OR (SELECT count(*) FROM upgrade_test_unpriv.domain_uq) <> 2 THEN
		RAISE EXCEPTION 'unprivileged domain_uq rows were not rewritten to bigint arrays';
	END IF;

	BEGIN
		INSERT INTO upgrade_test.domain_uq_parent VALUES
			('{1,2}'::topology.topoelement, '{{9,9}}'::topology.topoelementarray);
		RAISE EXCEPTION 'duplicate topoelement UNIQUE insert was not rejected';
	EXCEPTION WHEN unique_violation THEN NULL;
	END;
	BEGIN
		INSERT INTO upgrade_test.domain_uq_parent VALUES
			('{9,9}'::topology.topoelement, '{{2,3}}'::topology.topoelementarray);
		RAISE EXCEPTION 'duplicate topoelementarray UNIQUE insert was not rejected';
	EXCEPTION WHEN unique_violation THEN NULL;
	END;
	BEGIN
		INSERT INTO upgrade_test.domain_pk_carrier VALUES ('{10,1}'::topology.topoelement, 'dup');
		RAISE EXCEPTION 'duplicate topoelement PRIMARY KEY insert was not rejected';
	EXCEPTION WHEN unique_violation THEN NULL;
	END;
	BEGIN
		INSERT INTO upgrade_test_unpriv.domain_uq VALUES ('{7,1}'::topology.topoelement);
		RAISE EXCEPTION 'duplicate unprivileged topoelement UNIQUE insert was not rejected';
	EXCEPTION WHEN unique_violation THEN NULL;
	END;
	BEGIN
		INSERT INTO upgrade_test.domain_fk_child VALUES (2, '{99,99}'::topology.topoelement);
		RAISE EXCEPTION 'invalid topoelement FK insert was not rejected';
	EXCEPTION WHEN foreign_key_violation THEN NULL;
	END;

	IF has_amcheck THEN
		PERFORM public.bt_index_check('upgrade_test.domain_uq_parent_el_key'::regclass, true);
		PERFORM public.bt_index_check('upgrade_test.domain_uq_parent_arr_key'::regclass, true);
		PERFORM public.bt_index_check('upgrade_test.domain_uq_composite'::regclass, true);
		PERFORM public.bt_index_check('upgrade_test.domain_pk_carrier_pkey'::regclass, true);
		PERFORM public.bt_index_check('upgrade_test.domain_idx_el'::regclass, true);
		PERFORM public.bt_index_check('upgrade_test.domain_standalone_uq_idx'::regclass, true);
		PERFORM public.bt_index_check('upgrade_test_unpriv.domain_uq_el_key'::regclass, true);
	END IF;
	IF EXISTS (
		SELECT 1 FROM upgrade_test.domain_standalone_uq_parent
		WHERE pg_catalog.substring(pg_catalog.array_send(el), 9, 4) <> E'\\x00000014'::bytea
	) OR (SELECT count(*) FROM upgrade_test.domain_standalone_uq_parent) <> 2
	  OR EXISTS (
		SELECT 1 FROM upgrade_test.domain_standalone_fk_child
		WHERE pg_catalog.substring(pg_catalog.array_send(parent_el), 9, 4) <> E'\\x00000014'::bytea
	) THEN
		RAISE EXCEPTION 'standalone UNIQUE index + FK domain fixtures were not rewritten cleanly';
	END IF;
	IF NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_constraint
		WHERE conrelid = 'upgrade_test.domain_part_def'::regclass
		  AND conname = 'domain_part_def_uq'
		  AND condeferrable
	) OR NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_class
		WHERE oid = 'upgrade_test.domain_part_def_uq'::regclass
		  AND reloptions @> ARRAY['fillfactor=80']
	) OR EXISTS (
		SELECT 1 FROM upgrade_test.domain_part_def
		WHERE pg_catalog.substring(pg_catalog.array_send(el), 9, 4) <> E'\\x00000014'::bytea
	) THEN
		RAISE EXCEPTION 'partitioned DEFERRABLE WITH (fillfactor=80) domain UNIQUE was not restored';
	END IF;
END
$domain_index_constraint_check$;

\if :has_amcheck
DROP EXTENSION amcheck;
\endif
DROP TRIGGER topogeometry_upgrade_lock_check ON upgrade_test.feature;
DROP FUNCTION upgrade_test.reject_topogeometry_upgrade_trigger();
DROP TRIGGER topogeometry_upgrade_always_probe ON upgrade_test.generated_carrier;
DROP FUNCTION upgrade_test.always_trigger_probe();
DROP TABLE upgrade_test.always_trigger_fires;
DROP TRIGGER topogeometry_upgrade_audit ON upgrade_test.generated_carrier;
DROP TRIGGER partition_tg ON upgrade_test.partitioned_carrier;
DROP TRIGGER partition_tg_disabled ON upgrade_test.partitioned_carrier;
DROP FUNCTION upgrade_test.audit_topogeometry_upgrade();
DROP TABLE upgrade_test.topogeometry_upgrade_audit;

INSERT INTO upgrade_test.default_carrier(k) VALUES (1);
DO $test$
BEGIN
	IF NOT EXISTS (
		SELECT 1 FROM upgrade_test.default_carrier
		WHERE k = 1
		  AND (tg).topology_id = 1 AND (tg).layer_id = 1
		  AND (tg).id = 1 AND (tg).type = 1
	) THEN
		RAISE EXCEPTION 'TopoGeometry default changed during integer-to-bigint upgrade';
	END IF;
END
$test$;

SELECT original.expression AS default_before,
	pg_catalog.pg_get_expr(ad.adbin, ad.adrelid) AS default_after,
	original.expression IS NOT DISTINCT FROM
		pg_catalog.pg_get_expr(ad.adbin, ad.adrelid) AS expression_text_unchanged
FROM upgrade_test.volatile_default_expression_before AS original
JOIN pg_catalog.pg_attrdef AS ad
	ON ad.adrelid = 'upgrade_test.volatile_default_carrier'::regclass;

DO $test$
DECLARE
	default_before text;
	default_after text;
	value_before topology.topogeometry;
	value_after topology.topogeometry;
BEGIN
	SELECT original.expression, pg_catalog.pg_get_expr(ad.adbin, ad.adrelid)
	INTO default_before, default_after
	FROM upgrade_test.volatile_default_expression_before AS original
	JOIN pg_catalog.pg_attrdef AS ad
		ON ad.adrelid = 'upgrade_test.volatile_default_carrier'::regclass;
	PERFORM pg_catalog.setval('upgrade_test.volatile_default_sequence', 99, true);
	EXECUTE 'SELECT (' || default_before || ').*' INTO value_before;
	PERFORM pg_catalog.setval('upgrade_test.volatile_default_sequence', 99, true);
	EXECUTE 'SELECT (' || default_after || ').*' INTO value_after;
	IF value_before::text IS DISTINCT FROM value_after::text THEN
		RAISE EXCEPTION 'volatile TopoGeometry defaults evaluate differently: before %, after %',
			value_before, value_after;
	END IF;
	PERFORM pg_catalog.setval('upgrade_test.volatile_default_sequence', 100, true);
	RAISE NOTICE 'default expressions evaluate equally: %, text identical: %',
		value_before, default_before = default_after;
END
$test$;

INSERT INTO upgrade_test.volatile_default_carrier(k) VALUES (2);
DO $test$
BEGIN
	IF (SELECT (tg).id FROM upgrade_test.volatile_default_carrier WHERE k = 1) <> 100
		OR (SELECT (tg).id FROM upgrade_test.volatile_default_carrier WHERE k = 2) <> 101
		OR (SELECT last_value FROM upgrade_test.volatile_default_sequence) <> 101 THEN
		RAISE EXCEPTION 'volatile TopoGeometry default was evaluated or frozen during upgrade';
	END IF;
END
$test$;

DO $test$
BEGIN
	IF (SELECT count(*) FROM upgrade_test.generated_carrier) <> 668
		OR EXISTS (
			SELECT 1
			FROM upgrade_test.generated_carrier AS generated
			WHERE (generated.tg).id IS DISTINCT FROM generated.expected_tg_id
		) THEN
		RAISE EXCEPTION 'TopoGeometry carrier values or rows changed during upgrade';
	END IF;
END
$test$;

SET xmloption = DOCUMENT;
DO $recursive_carriers_after_upgrade$
BEGIN
	IF EXISTS (
		SELECT 1
		FROM upgrade_test.array_carrier AS carrier
		FULL JOIN upgrade_test.expected_array_carrier AS expected USING (k)
		WHERE carrier.k IS NULL OR expected.k IS NULL
		   OR carrier.tgs::text IS DISTINCT FROM expected.values_text
		   OR pg_catalog.array_dims(carrier.tgs) IS DISTINCT FROM expected.dimensions
	) THEN
		RAISE EXCEPTION 'TopoGeometry array rows, values or dimensions changed during upgrade';
	END IF;
	IF EXISTS (
		SELECT 1
		FROM upgrade_test.array_carrier AS carrier
		JOIN upgrade_test.feature AS feature ON feature.id = carrier.k
		WHERE carrier.tgs[1]::text IS DISTINCT FROM feature.tg::text
		   OR carrier.tgs[2]::text IS DISTINCT FROM feature.tg::text
	) OR (SELECT count(*) FROM upgrade_test.array_carrier)
		<> (SELECT count(*) FROM upgrade_test.feature WHERE tg IS NOT NULL) THEN
		RAISE EXCEPTION 'TopoGeometry array carrier values changed during upgrade';
	END IF;
	IF EXISTS (
		SELECT 1 FROM upgrade_test.array_bounds_carrier AS carrier
		FULL JOIN upgrade_test.expected_array_bounds_carrier AS expected USING (k)
		WHERE carrier.k IS NULL OR expected.k IS NULL
		   OR array_lower(carrier.tgs, 1) IS DISTINCT FROM 0
		   OR array_lower(carrier.tgs, 2) IS DISTINCT FROM 2
		   OR carrier.tgs::text IS DISTINCT FROM expected.values_text
		   OR pg_catalog.array_dims(carrier.tgs) IS DISTINCT FROM expected.dimensions
	) THEN
		RAISE EXCEPTION 'TopoGeometry multidimensional array bounds or values changed during upgrade';
	END IF;
	IF EXISTS (
		SELECT 1 FROM upgrade_test.json_composite_carrier AS carrier
		FULL JOIN upgrade_test.expected_json_composite_carrier AS expected USING (k)
		WHERE carrier.k IS NULL OR expected.k IS NULL
		   OR (carrier.payload).doc IS NULL
		   OR (carrier.payload).doc::text IS DISTINCT FROM 'null'
		   OR (carrier.payload).doc::text IS DISTINCT FROM expected.doc_text
		   OR carrier.payload::text IS DISTINCT FROM expected.payload_text
	) THEN
		RAISE EXCEPTION 'JSON null or nested TopoGeometry changed during upgrade';
	END IF;
	IF (SELECT count(*) FROM upgrade_test.float8_composite_carrier) <> 1
		OR EXISTS (
			SELECT 1 FROM upgrade_test.float8_composite_carrier AS carrier
			JOIN upgrade_test.feature AS feature ON feature.id = carrier.k
			WHERE (carrier.payload).tg::text IS DISTINCT FROM feature.tg::text
			   OR pg_catalog.float8send((carrier.payload).x) IS DISTINCT FROM pg_catalog.decode('3ff3c0ca428c59fb', 'hex')
		) THEN
		RAISE EXCEPTION 'float8 field inside composite TopoGeometry carrier lost precision during upgrade';
	END IF;
	IF (SELECT count(*) FROM upgrade_test.ts_composite_carrier) <> 1
		OR EXISTS (
			SELECT 1 FROM upgrade_test.ts_composite_carrier AS carrier
			JOIN upgrade_test.feature AS feature ON feature.id = carrier.k
			WHERE (carrier.payload).tg::text IS DISTINCT FROM feature.tg::text
			   OR pg_catalog.timestamptz_send((carrier.payload).ts)
			      IS DISTINCT FROM pg_catalog.timestamptz_send('2014-10-25 21:30:00Z'::timestamptz)
		) THEN
		RAISE EXCEPTION 'timestamptz field inside composite TopoGeometry carrier shifted during upgrade';
	END IF;
	IF (SELECT count(*) FROM upgrade_test.labeled_composite_carrier) <> 1
		OR EXISTS (
			SELECT 1 FROM upgrade_test.labeled_composite_carrier AS carrier
			JOIN upgrade_test.feature AS feature ON feature.id = carrier.k
			WHERE (carrier.payload).tg::text IS DISTINCT FROM feature.tg::text
			   OR (carrier.payload).label IS DISTINCT FROM 'Street 1'
		) THEN
		RAISE EXCEPTION 'text field inside composite TopoGeometry carrier changed during upgrade';
	END IF;
	IF pg_catalog.to_regclass('upgrade_test.xml_composite_carrier') IS NOT NULL THEN
		IF (SELECT count(*) FROM upgrade_test.xml_composite_carrier) <> 1
			OR EXISTS (
				SELECT 1 FROM upgrade_test.xml_composite_carrier AS carrier
				JOIN upgrade_test.feature AS feature ON feature.id = carrier.k
				WHERE (carrier.payload).g::text IS DISTINCT FROM feature.tg::text
				   OR (carrier.payload).description::text IS DISTINCT FROM '<a/><b/>'
			) THEN
			RAISE EXCEPTION 'xml field inside composite TopoGeometry carrier changed during upgrade';
		END IF;
	END IF;
	IF (SELECT count(*) FROM upgrade_test.wide_carrier) <> 1
		OR NOT EXISTS (
			SELECT 1 FROM upgrade_test.wide_carrier AS carrier
			CROSS JOIN (
				SELECT tg FROM upgrade_test.feature WHERE tg IS NOT NULL LIMIT 1
			) AS feature
			WHERE carrier.k = 1
			  AND (carrier.tg1).topology_id = (feature.tg).topology_id
			  AND (carrier.tg1).layer_id = (feature.tg).layer_id
			  AND (carrier.tg1).id = 73
			  AND (carrier.tg1).type = (feature.tg).type
			  AND carrier.tg26 IS NULL
			  AND pg_catalog.pg_column_size(carrier.tg26) IS NULL
			  AND (carrier.tg51).topology_id = (feature.tg).topology_id
			  AND (carrier.tg51).layer_id = (feature.tg).layer_id
			  AND (carrier.tg51).id = 99
			  AND (carrier.tg51).type = (feature.tg).type
		) THEN
		RAISE EXCEPTION '51-column TopoGeometry carrier values changed during upgrade';
	END IF;
	IF EXISTS (
		SELECT 1 FROM upgrade_test.nested_generated_carrier AS carrier
		FULL JOIN upgrade_test.expected_nested_carrier AS expected USING (k)
		WHERE carrier.k IS NULL OR expected.k IS NULL
		   OR carrier.payload::text IS DISTINCT FROM expected.payload_text
	) THEN
		RAISE EXCEPTION 'nested composite TopoGeometry values changed during upgrade';
	END IF;
	IF EXISTS (
		SELECT 1 FROM upgrade_test.domain_not_null_carrier AS carrier
		FULL JOIN upgrade_test.expected_domain_not_null_carrier AS expected USING (k)
		WHERE carrier.k IS NULL OR expected.k IS NULL
		   OR carrier.label IS DISTINCT FROM 'kept'
		   OR carrier.tg::text IS DISTINCT FROM expected.tg_text
		   OR carrier.label::text IS DISTINCT FROM expected.label_text
	) THEN
		RAISE EXCEPTION 'unrelated NOT NULL domain or TopoGeometry value changed during upgrade';
	END IF;
	IF EXISTS (
		SELECT 1
		FROM upgrade_test.unlogged_carrier AS carrier
		JOIN upgrade_test.feature AS feature ON feature.id = carrier.k
		WHERE carrier.tg::text IS DISTINCT FROM feature.tg::text
	) OR (SELECT count(*) FROM upgrade_test.unlogged_carrier)
		<> (SELECT count(*) FROM upgrade_test.feature WHERE tg IS NOT NULL) THEN
		RAISE EXCEPTION 'unlogged TopoGeometry carrier values changed during upgrade';
	END IF;
	IF (SELECT count(*) FROM upgrade_test.partitioned_carrier) <> 4
		OR EXISTS (
			SELECT 1 FROM upgrade_test.partitioned_carrier AS carrier
			WHERE carrier.tg::text IS DISTINCT FROM (
				SELECT tg::text FROM upgrade_test.feature WHERE tg IS NOT NULL LIMIT 1)) THEN
		RAISE EXCEPTION 'deeply partitioned TopoGeometry carrier values changed during upgrade';
	END IF;
END
$recursive_carriers_after_upgrade$;
RESET xmloption;

DO $topology_function_after_upgrade$
BEGIN
	IF EXISTS (
		SELECT 1
		FROM upgrade_test.expected_topogeom_elements AS expected
		JOIN upgrade_test.feature AS feature ON feature.id = expected.id
		WHERE topology.GetTopoGeomElementArray(feature.tg)::text IS DISTINCT FROM expected.elements
	) THEN
		RAISE EXCEPTION 'Topology function results changed for migrated TopoGeometry values';
	END IF;
END
$topology_function_after_upgrade$;

DO $statistics_after_upgrade$
DECLARE
	mcv text;
	equality_count bigint;
	range_count bigint;
	join_count bigint;
BEGIN
	IF pg_catalog.current_setting('server_version_num')::integer < 170000 THEN
		RETURN;
	END IF;
	SELECT most_common_vals INTO mcv
	FROM pg_catalog.pg_stats
	WHERE schemaname = 'upgrade_test'
	  AND tablename = 'generated_carrier'
	  AND attname = 'tg';
	SELECT count(*) INTO equality_count
	FROM upgrade_test.generated_carrier
	WHERE tg OPERATOR(pg_catalog.=) ROW(1, 1, 2100000000, 2)::topology.topogeometry;
	SELECT count(*) INTO range_count
	FROM upgrade_test.generated_carrier
	WHERE tg OPERATOR(pg_catalog.>) ROW(1, 1, 2100000000, 2)::topology.topogeometry;
	SELECT count(*) INTO join_count
	FROM upgrade_test.generated_carrier AS left_carrier
	JOIN upgrade_test.generated_carrier AS right_carrier
		ON left_carrier.tg OPERATOR(pg_catalog.=) right_carrier.tg;
	IF mcv IS NULL
		OR position('2100000000,2' IN mcv) = 0
		OR position('10689934592' IN mcv) <> 0
		OR equality_count <> (
			SELECT count(*) FROM upgrade_test.generated_carrier
			WHERE expected_tg_id = 2100000000)
		OR range_count <> (
			SELECT count(*) FROM upgrade_test.generated_carrier
			WHERE expected_tg_id > 2100000000)
		OR join_count <> (
			SELECT COALESCE(pg_catalog.sum(group_size * group_size), 0)
			FROM (
				SELECT pg_catalog.count(*) AS group_size
				FROM upgrade_test.generated_carrier
				WHERE tg IS NOT NULL
				GROUP BY tg::text
			) AS groups_by_value)
	THEN
		RAISE EXCEPTION 'TopoGeometry statistics changed during upgrade: MCV %, equality %, range %, join %',
			mcv, equality_count, range_count, join_count;
	END IF;
	RAISE NOTICE 'post-upgrade TopoGeometry stats MCV=%, equality rows=%, range rows=%, join rows=%',
		mcv, equality_count, range_count, join_count;
END
$statistics_after_upgrade$;

DO $$
DECLARE
	call_count integer;
BEGIN
	SELECT calls.call_count
	INTO call_count
	FROM public.upgrade_test_pg_get_function_result_calls AS calls;

	IF call_count <> 0 THEN
		RAISE EXCEPTION
			'public.pg_get_function_result(regprocedure) was called % time(s) during extension upgrade',
			call_count;
	END IF;
END;
$$ LANGUAGE plpgsql;

DROP FUNCTION public.pg_get_function_result(regprocedure);
DROP TABLE public.upgrade_test_pg_get_function_result_calls;

DO $test$
BEGIN
	IF EXISTS (
		SELECT 1 FROM public.upgrade_add_column_overload_marker
	) THEN
		RAISE EXCEPTION
			'postgis_topology update called the public text overload';
	END IF;

	IF NOT EXISTS (
		SELECT 1
		FROM information_schema.columns
		WHERE table_schema = 'topology'
		  AND table_name = 'topology'
		  AND column_name = 'useslargeids'
		  AND data_type = 'boolean'
		  AND is_nullable = 'NO'
		  AND column_default = 'false'
	) THEN
		RAISE EXCEPTION
			'postgis_topology update did not add useslargeids safely';
	END IF;
END
$test$;

DROP FUNCTION public._postgis_add_column_to_table(
	text, text, text, boolean, text, text
);
DROP TABLE public.upgrade_add_column_overload_marker;

DO $postgis_upgrade_test$
BEGIN
	IF EXISTS (
		SELECT 1
		FROM upgrade_test.domain_constraint_callback
	) THEN
		RAISE EXCEPTION 'Topology upgrade invoked a non-catalog domain constraint callback';
	END IF;
END
$postgis_upgrade_test$;

DROP FUNCTION public.array_upper(bigint[], integer);
DROP FUNCTION public.array_lower(bigint[], integer);

-- https://trac.osgeo.org/postgis/ticket/5983
SELECT topology.FixCorruptTopoGeometryColumn(schema_name, table_name, feature_column)
    FROM topology.layer
    WHERE schema_name <> 'upgrade_test' OR table_name <> 'feature';

\d upgrade_test.feature

-- See https://trac.osgeo.org/postgis/ticket/5102
SELECT topology.CopyTopology('upgrade_test', 'upgrade_test_copy');
DO $test$
BEGIN
  IF NOT EXISTS (
    SELECT 1 FROM upgrade_test.domain_test
    WHERE a = '{1,2}'::topology.topoelement
      AND b = '{{2,3}}'::topology.topoelementarray
  ) THEN
    RAISE EXCEPTION 'topoelement domain storage was not rewritten';
  END IF;
END
$test$;

INSERT INTO upgrade_test.domain_test values (
  '{1,2}'::topology.topoelement,
  '{{2,3}}'::topology.topoelementarray
);

DO $test$
BEGIN
	IF NOT EXISTS (
		SELECT 1 FROM ONLY upgrade_test.inherited_parent
		WHERE id=101 AND label='kept' AND (tg).topology_id=1 AND (tg).layer_id=1
		  AND (tg).id=1 AND (tg).type=2
		  AND tg::text=(SELECT tg::text FROM upgrade_test.feature WHERE id=1)
	) OR NOT EXISTS (
		SELECT 1 FROM ONLY upgrade_test.inherited_child_a
		WHERE id=102 AND label='kept' AND extra='child a'
		  AND (tg).topology_id=1 AND (tg).layer_id=1
		  AND (tg).id=1 AND (tg).type=2
		  AND tg::text=(SELECT tg::text FROM upgrade_test.feature WHERE id=1)
	) OR NOT EXISTS (
		SELECT 1 FROM ONLY upgrade_test.inherited_child_b
		WHERE id=103 AND label='kept' AND extra=103
		  AND (tg).topology_id=1 AND (tg).layer_id=1
		  AND (tg).id=1 AND (tg).type=2
		  AND tg::text=(SELECT tg::text FROM upgrade_test.feature WHERE id=1)
	) OR EXISTS (
		SELECT 1 FROM pg_catalog.pg_class AS c
		JOIN pg_catalog.pg_attribute AS a ON a.attrelid=c.oid
		WHERE c.oid IN (
			'upgrade_test.inherited_parent'::regclass,
			'upgrade_test.inherited_child_a'::regclass,
			'upgrade_test.inherited_child_b'::regclass)
		  AND a.attname='tg' AND a.attnum<>3
	) OR NOT EXISTS (
		SELECT 1 FROM ONLY upgrade_test.inherited_noncarrier_child
		WHERE k=104 AND (tg).topology_id=1 AND (tg).layer_id=1
		  AND (tg).id=1 AND (tg).type=2
		  AND tg::text=(SELECT tg::text FROM upgrade_test.feature WHERE id=1)
	) OR NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_attribute
		WHERE attrelid='upgrade_test.inherited_noncarrier_child'::regclass
		  AND attname='tg' AND attnum=2
	) THEN
		RAISE EXCEPTION 'inherited carrier values or column position changed';
	END IF;
	IF (SELECT count(*) FROM upgrade_test.rowtype_carrier_a)
		<> (SELECT count(*) FROM upgrade_test.feature WHERE tg IS NOT NULL)
		OR EXISTS (
			SELECT 1
			FROM upgrade_test.rowtype_carrier_a AS a
			JOIN upgrade_test.feature AS f ON f.id = a.k
			WHERE a.g::text IS DISTINCT FROM f.tg::text
		)
		OR (SELECT count(*) FROM upgrade_test.rowtype_carrier_b)
			<> (SELECT count(*) FROM upgrade_test.rowtype_carrier_a)
		OR EXISTS (
			SELECT 1
			FROM upgrade_test.rowtype_carrier_b AS b
			JOIN upgrade_test.rowtype_carrier_a AS a ON a.k = b.k
			WHERE (b.nested).k IS DISTINCT FROM a.k
			   OR (b.nested).g::text IS DISTINCT FROM a.g::text
		)
		OR (SELECT count(*) FROM upgrade_test.rowtype_carrier_c) <> 1
		OR EXISTS (
			SELECT 1
			FROM upgrade_test.rowtype_carrier_c AS c
			WHERE c.k <> 1
			   OR pg_catalog.array_length(c.nested_arr, 1)
				IS DISTINCT FROM (SELECT count(*)::integer FROM upgrade_test.rowtype_carrier_a)
			   OR EXISTS (
				SELECT 1
				FROM pg_catalog.unnest(c.nested_arr) AS elem
				JOIN upgrade_test.rowtype_carrier_a AS a ON a.k = elem.k
				WHERE elem.g::text IS DISTINCT FROM a.g::text
			   )
		) THEN
		RAISE EXCEPTION 'standalone table-rowtype carrier values changed during upgrade';
	END IF;
END
$test$;

DO $chain_dag_verify_and_drop$
DECLARE
	i integer;
	lvl integer;
	col integer;
	bad_count integer;
BEGIN
	SELECT pg_catalog.count(*)
	INTO bad_count
	FROM upgrade_test.rowtype_chain_01 AS c
	JOIN upgrade_test.feature AS f ON f.id = c.k
	WHERE c.k = 1 AND c.g::text IS NOT DISTINCT FROM f.tg::text;
	IF bad_count <> 1 THEN
		RAISE EXCEPTION 'rowtype_chain_01 value changed during upgrade';
	END IF;

	FOR i IN 2..12 LOOP
		EXECUTE pg_catalog.format(
			'SELECT pg_catalog.count(*) FROM upgrade_test.rowtype_chain_%s AS cur ' ||
			'JOIN upgrade_test.rowtype_chain_%s AS prev ON prev.k = cur.k ' ||
			'WHERE cur.parent::text IS NOT DISTINCT FROM prev::text',
			pg_catalog.lpad(i::text, 2, '0'),
			pg_catalog.lpad((i - 1)::text, 2, '0')
		) INTO bad_count;
		IF bad_count <> 1 THEN
			RAISE EXCEPTION 'rowtype_chain_% value changed during upgrade',
				pg_catalog.lpad(i::text, 2, '0');
		END IF;
	END LOOP;

	FOR col IN 0..3 LOOP
		EXECUTE pg_catalog.format(
			'SELECT pg_catalog.count(*) FROM upgrade_test.rowtype_dag_0_%s AS d ' ||
			'JOIN upgrade_test.feature AS f ON f.id = d.k ' ||
			'WHERE d.k = 1 AND d.g::text IS NOT DISTINCT FROM f.tg::text',
			col
		) INTO bad_count;
		IF bad_count <> 1 THEN
			RAISE EXCEPTION 'rowtype_dag_0_% value changed during upgrade', col;
		END IF;
	END LOOP;

	FOR lvl IN 1..3 LOOP
		FOR col IN 0..3 LOOP
			EXECUTE pg_catalog.format(
				'SELECT pg_catalog.count(*) FROM upgrade_test.rowtype_dag_%s_%s AS cur ' ||
				'JOIN upgrade_test.rowtype_dag_%s_0 AS d0 ON d0.k = cur.k ' ||
				'JOIN upgrade_test.rowtype_dag_%s_1 AS d1 ON d1.k = cur.k ' ||
				'JOIN upgrade_test.rowtype_dag_%s_2 AS d2 ON d2.k = cur.k ' ||
				'JOIN upgrade_test.rowtype_dag_%s_3 AS d3 ON d3.k = cur.k ' ||
				'WHERE cur.p0::text IS NOT DISTINCT FROM d0::text ' ||
				'  AND cur.p1::text IS NOT DISTINCT FROM d1::text ' ||
				'  AND cur.p2::text IS NOT DISTINCT FROM d2::text ' ||
				'  AND cur.p3::text IS NOT DISTINCT FROM d3::text',
				lvl, col, lvl - 1, lvl - 1, lvl - 1, lvl - 1
			) INTO bad_count;
			IF bad_count <> 1 THEN
				RAISE EXCEPTION 'rowtype_dag_%_% value changed during upgrade', lvl, col;
			END IF;
		END LOOP;
	END LOOP;

	FOR lvl IN REVERSE 3..0 LOOP
		FOR col IN 0..3 LOOP
			EXECUTE pg_catalog.format(
				'DROP TABLE upgrade_test.rowtype_dag_%s_%s',
				lvl, col
			);
		END LOOP;
	END LOOP;

	FOR i IN REVERSE 12..1 LOOP
		EXECUTE pg_catalog.format(
			'DROP TABLE upgrade_test.rowtype_chain_%s',
			pg_catalog.lpad(i::text, 2, '0')
		);
	END LOOP;
END
$chain_dag_verify_and_drop$;

SELECT * FROM topology.layer;

-- The upgrade script has committed before this hook. Reconnect to prove that
-- a fresh backend parses the rewritten default and composite descriptor.
CREATE TABLE upgrade_test.backend_before_reconnect AS
SELECT pg_catalog.pg_backend_pid() AS pid;
SELECT pg_catalog.current_database() AS current_db \gset
\connect :current_db
DO $new_backend_check$
BEGIN
	IF pg_catalog.pg_backend_pid() = (SELECT pid FROM upgrade_test.backend_before_reconnect) THEN
		RAISE EXCEPTION 'after-upgrade INSERT did not use a new backend';
	END IF;
END
$new_backend_check$;
INSERT INTO upgrade_test.default_carrier(k) VALUES (2);
DO $new_backend_insert$
BEGIN
	IF NOT EXISTS (
		SELECT 1 FROM upgrade_test.default_carrier
		WHERE k = 2 AND (tg).topology_id = 1 AND (tg).layer_id = 1
		  AND (tg).id = 1 AND (tg).type = 1
	) THEN
		RAISE EXCEPTION 'new backend could not INSERT a TopoGeometry default after upgrade';
	END IF;
END
$new_backend_insert$;
DROP TABLE upgrade_test.backend_before_reconnect;

INSERT INTO upgrade_test.domain_test values (
  '{1,2}'::topology.topoelement,
  '{{2,3}}'::topology.topoelementarray
);

DO $$
BEGIN
    UPDATE upgrade_test.edge SET next_left_edge = -2, next_right_edge = 2
    WHERE edge_id = 1;

    IF NOT EXISTS (
        SELECT 1 FROM upgrade_test.edge_data
        WHERE edge_id = 1 AND abs_next_left_edge = 2 AND abs_next_right_edge = 2
    ) THEN
        RAISE EXCEPTION 'Topology extension upgrade did not install edge link synchronization';
    END IF;
END;
$$;

DO $face_constraint_checks$
BEGIN
  IF (SELECT count(*)
      FROM pg_catalog.pg_constraint
      WHERE conrelid IN ('upgrade_edge_triggers.node'::regclass,
                        'upgrade_edge_triggers.edge_data'::regclass)
        AND conname IN ('face_exists', 'left_face_exists', 'right_face_exists')
        AND contype = 'f' AND condeferrable AND NOT condeferred AND convalidated) <> 3 THEN
    RAISE EXCEPTION 'standard face foreign keys did not become initially immediate and deferrable';
  END IF;

  IF NOT EXISTS (SELECT 1 FROM pg_catalog.pg_constraint
                 WHERE conrelid = 'upgrade_test.node'::regclass
                   AND conname = 'face_exists' AND contype = 'c') THEN
    RAISE EXCEPTION 'custom face_exists constraint changed during topology upgrade';
  END IF;
END
$face_constraint_checks$;

-- Load the referencing rows first, just as on a newly created topology.
-- COMMIT checks all three references against the faces inserted last.
BEGIN;
SET CONSTRAINTS upgrade_edge_triggers.face_exists,
                upgrade_edge_triggers.left_face_exists,
                upgrade_edge_triggers.right_face_exists DEFERRED;
INSERT INTO upgrade_edge_triggers.node(node_id, containing_face, geom)
VALUES (200, 200, 'POINT(2 2)');
INSERT INTO upgrade_edge_triggers.edge(edge_id, start_node, end_node,
                                       next_left_edge, next_right_edge,
                                       left_face, right_face, geom)
VALUES (200, 100, 101, -200, 200, 200, 201, 'LINESTRING(0 0,1 0)');
INSERT INTO upgrade_edge_triggers.face(face_id) VALUES (200), (201);
COMMIT;

-- Leave the existing nodes for the edge trigger tests.
DELETE FROM upgrade_edge_triggers.edge_data WHERE edge_id = 200;
DELETE FROM upgrade_edge_triggers.node WHERE node_id = 200;
DELETE FROM upgrade_edge_triggers.face WHERE face_id IN (200, 201);

DO $edge_trigger_upgrade$
DECLARE
	inserted_edge_id bigint;
	returned_ids bigint[];
	stmt_counts bigint[];
	rule_count integer;
	base_trigger_count integer;
	view_trigger_count integer;
BEGIN
	SELECT pg_catalog.count(*)
	INTO rule_count
	FROM pg_catalog.pg_rewrite
	WHERE ev_class = 'upgrade_edge_triggers.edge'::regclass
	  AND rulename = 'edge_insert_rule';

	SELECT pg_catalog.count(*)
	INTO base_trigger_count
	FROM pg_catalog.pg_trigger
	WHERE tgrelid = 'upgrade_edge_triggers.edge_data'::regclass
	  AND tgname = 'edge_data_sync_links'
	  AND NOT tgisinternal;

	SELECT pg_catalog.count(*)
	INTO view_trigger_count
	FROM pg_catalog.pg_trigger
	WHERE tgrelid = 'upgrade_edge_triggers.edge'::regclass
	  AND tgname = 'edge_insert'
	  AND NOT tgisinternal;

	IF rule_count <> 1 OR base_trigger_count <> 1 OR view_trigger_count <> 1 THEN
		RAISE EXCEPTION
			'Topology upgrade installed rule/base/view counts %/%/%',
			rule_count, base_trigger_count, view_trigger_count;
	END IF;

	IF EXISTS (
		SELECT 1
		FROM pg_catalog.pg_depend dep
		JOIN pg_catalog.pg_extension ext ON ext.oid = dep.refobjid
		WHERE dep.deptype = 'e'
		  AND ext.extname = 'postgis_topology'
		  AND (
			(dep.classid = 'pg_catalog.pg_trigger'::regclass AND dep.objid IN (
				SELECT oid
				FROM pg_catalog.pg_trigger
				WHERE tgrelid IN (
					'upgrade_edge_triggers.edge'::regclass,
					'upgrade_edge_triggers.edge_data'::regclass
				)
				  AND NOT tgisinternal
			))
			OR
			(dep.classid = 'pg_catalog.pg_rewrite'::regclass AND dep.objid IN (
				SELECT oid
				FROM pg_catalog.pg_rewrite
				WHERE ev_class = 'upgrade_edge_triggers.edge'::regclass
				  AND rulename = 'edge_insert_rule'
			))
			OR
			(dep.classid = 'pg_catalog.pg_proc'::regclass AND dep.objid =
				'upgrade_edge_triggers._edge_insert()'::regprocedure)
		  )
	) THEN
		RAISE EXCEPTION 'Per-topology edge rule/trigger objects remain extension members';
	END IF;

	IF pg_catalog.obj_description('upgrade_edge_triggers._edge_insert()'::regprocedure, 'pg_proc')
	   IS DISTINCT FROM 'PostGIS topology edge view COPY insert helper' THEN
		RAISE EXCEPTION 'Topology upgrade did not tag _edge_insert() helper comment';
	END IF;

	PERFORM topology._install_edge_insert_trigger('upgrade_edge_triggers');

	INSERT INTO upgrade_edge_triggers.edge(
		edge_id, start_node, end_node,
		next_left_edge, next_right_edge,
		left_face, right_face, geom
	)
	VALUES (
		100, 100, 101, -100, 100, 0, 0,
		'LINESTRING(0 0, 1 0)'::geometry
	)
	RETURNING edge_id INTO inserted_edge_id;

	IF inserted_edge_id <> 100 OR NOT EXISTS (
		SELECT 1
		FROM upgrade_edge_triggers.edge_data
		WHERE edge_id = 100
		  AND abs_next_left_edge = 100
		  AND abs_next_right_edge = 100
	) THEN
		RAISE EXCEPTION 'Upgraded edge view insert did not maintain absolute links';
	END IF;

	CREATE TABLE upgrade_edge_triggers.stmt_audit(seq serial PRIMARY KEY, row_count bigint);
	CREATE FUNCTION upgrade_edge_triggers.audit_edge_stmt()
	RETURNS trigger
	LANGUAGE plpgsql AS $stmt$
	BEGIN
		INSERT INTO upgrade_edge_triggers.stmt_audit(row_count)
		SELECT pg_catalog.count(*) FROM new_rows;
		RETURN NULL;
	END
	$stmt$;
	CREATE TRIGGER audit_edge_stmt
		AFTER INSERT ON upgrade_edge_triggers.edge_data
		REFERENCING NEW TABLE AS new_rows
		FOR EACH STATEMENT
		EXECUTE FUNCTION upgrade_edge_triggers.audit_edge_stmt();

	INSERT INTO upgrade_edge_triggers.edge(
		edge_id, start_node, end_node,
		next_left_edge, next_right_edge,
		left_face, right_face, geom
	)
	SELECT
		v.edge_id, 100, 101, -v.edge_id, v.edge_id, 0, 0,
		'LINESTRING(0 0, 1 0)'::geometry
	FROM (VALUES (103), (104)) AS v(edge_id);

	SELECT pg_catalog.array_agg(row_count ORDER BY seq)
	INTO stmt_counts
	FROM upgrade_edge_triggers.stmt_audit;

	IF stmt_counts IS DISTINCT FROM ARRAY[2]::bigint[] THEN
		RAISE EXCEPTION 'Upgraded edge view INSERT SELECT statement trigger logged %, expected {2}', stmt_counts;
	END IF;

	TRUNCATE upgrade_edge_triggers.stmt_audit;
	WITH inserted AS (
		INSERT INTO upgrade_edge_triggers.edge(
			edge_id, start_node, end_node,
			next_left_edge, next_right_edge,
			left_face, right_face, geom
		)
		SELECT
			v.edge_id, 100, 101, -v.edge_id, v.edge_id, 0, 0,
			'LINESTRING(0 0, 1 0)'::geometry
		FROM (VALUES (105), (106)) AS v(edge_id)
		ORDER BY v.edge_id
		RETURNING edge_id
	)
	SELECT pg_catalog.array_agg(edge_id ORDER BY edge_id)
	INTO returned_ids
	FROM inserted;

	SELECT pg_catalog.array_agg(row_count ORDER BY seq)
	INTO stmt_counts
	FROM upgrade_edge_triggers.stmt_audit;

	IF returned_ids IS DISTINCT FROM ARRAY[105, 106]::bigint[]
	   OR stmt_counts IS DISTINCT FROM ARRAY[2]::bigint[] THEN
		RAISE EXCEPTION 'Upgraded edge view INSERT SELECT RETURNING got ids=% stmt_counts=%',
			returned_ids, stmt_counts;
	END IF;

	TRUNCATE upgrade_edge_triggers.stmt_audit;

	INSERT INTO upgrade_edge_triggers.edge_data(
		edge_id, start_node, end_node,
		next_left_edge, abs_next_left_edge,
		next_right_edge, abs_next_right_edge,
		left_face, right_face, geom
	)
	VALUES (
		101, 101, 100,
		101, 0, -101, 0,
		0, 0, 'LINESTRING(1 0, 0 0)'::geometry
	);

	UPDATE upgrade_edge_triggers.edge_data
	SET abs_next_left_edge = 0,
		abs_next_right_edge = 0
	WHERE edge_id = 101;

	IF NOT EXISTS (
		SELECT 1
		FROM upgrade_edge_triggers.edge_data
		WHERE edge_id = 101
		  AND abs_next_left_edge = 101
		  AND abs_next_right_edge = 101
	) THEN
		RAISE EXCEPTION 'Upgraded edge_data trigger did not maintain absolute links';
	END IF;

	TRUNCATE upgrade_edge_triggers.stmt_audit;
END
$edge_trigger_upgrade$ LANGUAGE plpgsql;

COPY upgrade_edge_triggers.edge (
	edge_id, start_node, end_node,
	next_left_edge, next_right_edge,
	left_face, right_face, geom
) FROM stdin;
102	100	101	-102	102	0	0	LINESTRING(0 0, 1 0)
107	100	101	-107	107	0	0	LINESTRING(0 0, 1 0)
\.

DO $edge_trigger_copy_check$
DECLARE
	stmt_counts bigint[];
	seq_last bigint;
BEGIN
	SELECT pg_catalog.array_agg(row_count ORDER BY seq)
	INTO stmt_counts
	FROM upgrade_edge_triggers.stmt_audit;

	IF stmt_counts IS DISTINCT FROM ARRAY[1, 1]::bigint[] THEN
		RAISE EXCEPTION 'Upgraded edge view 2-row COPY logged %, expected {1,1}', stmt_counts;
	END IF;

	IF NOT EXISTS (
		SELECT 1
		FROM upgrade_edge_triggers.edge_data
		WHERE edge_id = 102
		  AND abs_next_left_edge = 102
		  AND abs_next_right_edge = 102
	) THEN
		RAISE EXCEPTION 'Upgraded edge view COPY did not maintain absolute links';
	END IF;

	DROP TRIGGER audit_edge_stmt ON upgrade_edge_triggers.edge_data;
	DROP FUNCTION upgrade_edge_triggers.audit_edge_stmt();
	DROP TABLE upgrade_edge_triggers.stmt_audit;

	CREATE SEQUENCE upgrade_edge_triggers.next_left_seq START 108;
	INSERT INTO upgrade_edge_triggers.edge (
		edge_id, start_node, end_node,
		next_left_edge, next_right_edge,
		left_face, right_face, geom
	)
	VALUES (
		108, 100, 101,
		-pg_catalog.nextval('upgrade_edge_triggers.next_left_seq'), 108,
		0, 0, 'LINESTRING(0 0, 1 0)'::geometry
	);
	SELECT last_value INTO seq_last FROM upgrade_edge_triggers.next_left_seq;
	IF seq_last IS DISTINCT FROM 108 OR NOT EXISTS (
		SELECT 1 FROM upgrade_edge_triggers.edge_data
		WHERE edge_id = 108
		  AND next_left_edge = -108
		  AND abs_next_left_edge = 108
	) THEN
		RAISE EXCEPTION 'Upgraded edge view INSERT evaluated next_left_edge sequence to %', seq_last;
	END IF;
	DROP SEQUENCE upgrade_edge_triggers.next_left_seq;

	CREATE FUNCTION upgrade_edge_triggers.a_user_before_edge_insert()
	RETURNS trigger
	LANGUAGE plpgsql AS $bi$
	BEGIN
		IF NEW.edge_id IN (110, 112) THEN
			RETURN NULL;
		END IF;
		IF NEW.edge_id IN (109, 111) THEN
			NEW.next_left_edge := -NEW.edge_id;
		END IF;
		RETURN NEW;
	END
	$bi$;
	CREATE TRIGGER a_user_before_edge_insert
		BEFORE INSERT ON upgrade_edge_triggers.edge_data
		FOR EACH ROW
		EXECUTE FUNCTION upgrade_edge_triggers.a_user_before_edge_insert();
END
$edge_trigger_copy_check$ LANGUAGE plpgsql;

DO $edge_trigger_insert_check$
DECLARE
	returned_ids bigint[];
BEGIN
	WITH inserted AS (
		INSERT INTO upgrade_edge_triggers.edge (
			edge_id, start_node, end_node,
			next_left_edge, next_right_edge,
			left_face, right_face, geom
		)
		VALUES
			(109, 100, 101, 109, 109, 0, 0, 'LINESTRING(0 0, 1 0)'::geometry),
			(110, 100, 101, 110, 110, 0, 0, 'LINESTRING(0 0, 1 0)'::geometry)
		RETURNING edge_id
	)
	SELECT pg_catalog.array_agg(edge_id ORDER BY edge_id)
	INTO returned_ids
	FROM inserted;

	IF returned_ids IS DISTINCT FROM ARRAY[109]::bigint[]
	   OR NOT EXISTS (
		SELECT 1 FROM upgrade_edge_triggers.edge_data
		WHERE edge_id = 109
		  AND next_left_edge = -109
		  AND abs_next_left_edge = 109
	   )
	   OR EXISTS (
		SELECT 1 FROM upgrade_edge_triggers.edge_data WHERE edge_id = 110
	   ) THEN
		RAISE EXCEPTION 'Upgraded edge view INSERT BEFORE trigger failed: returned_ids=%', returned_ids;
	END IF;
END
$edge_trigger_insert_check$ LANGUAGE plpgsql;

COPY upgrade_edge_triggers.edge (
	edge_id, start_node, end_node,
	next_left_edge, next_right_edge,
	left_face, right_face, geom
) FROM stdin;
111	100	101	111	111	0	0	LINESTRING(0 0, 1 0)
112	100	101	112	112	0	0	LINESTRING(0 0, 1 0)
\.

DO $edge_trigger_guard_check$
DECLARE
	raised boolean;
	user_val integer;
	trig_foid oid;
BEGIN
	IF NOT EXISTS (
		SELECT 1 FROM upgrade_edge_triggers.edge_data
		WHERE edge_id = 111
		  AND next_left_edge = -111
		  AND abs_next_left_edge = 111
	)
	OR EXISTS (
		SELECT 1 FROM upgrade_edge_triggers.edge_data WHERE edge_id = 112
	) THEN
		RAISE EXCEPTION 'Upgraded edge view COPY BEFORE trigger failed';
	END IF;

	DROP TRIGGER a_user_before_edge_insert ON upgrade_edge_triggers.edge_data;
	DROP FUNCTION upgrade_edge_triggers.a_user_before_edge_insert();

	DROP TRIGGER edge_insert ON upgrade_edge_triggers.edge;
	DROP FUNCTION upgrade_edge_triggers._edge_insert();
	CREATE FUNCTION upgrade_edge_triggers._edge_insert()
	RETURNS integer
	LANGUAGE sql AS $u$ SELECT 42 $u$;

	raised := false;
	BEGIN
		PERFORM topology._install_edge_insert_trigger('upgrade_edge_triggers');
	EXCEPTION
		WHEN raise_exception THEN
			raised := true;
	END;
	IF NOT raised THEN
		RAISE EXCEPTION 'Upgraded _install_edge_insert_trigger overwrote user _edge_insert()';
	END IF;

	SELECT upgrade_edge_triggers._edge_insert() INTO user_val;
	IF user_val IS DISTINCT FROM 42
	   OR pg_catalog.pg_get_function_result('upgrade_edge_triggers._edge_insert()'::regprocedure)
	      IS DISTINCT FROM 'integer' THEN
		RAISE EXCEPTION 'Upgraded user _edge_insert() was corrupted: val=%', user_val;
	END IF;

	raised := false;
	BEGIN
		PERFORM topology.RenameTopology('upgrade_edge_triggers', 'upgrade_edge_triggers_bad');
	EXCEPTION
		WHEN raise_exception THEN
			raised := true;
	END;
	IF NOT raised THEN
		RAISE EXCEPTION 'RenameTopology overwrote upgraded user _edge_insert()';
	END IF;

	DROP FUNCTION upgrade_edge_triggers._edge_insert();
	CREATE FUNCTION upgrade_edge_triggers.custom_edge_insert()
	RETURNS trigger
	LANGUAGE plpgsql AS $ct$
	BEGIN
		RETURN NEW;
	END
	$ct$;
	CREATE TRIGGER edge_insert
		INSTEAD OF INSERT ON upgrade_edge_triggers.edge
		FOR EACH ROW
		EXECUTE FUNCTION upgrade_edge_triggers.custom_edge_insert();

	raised := false;
	BEGIN
		PERFORM topology._install_edge_insert_trigger('upgrade_edge_triggers');
	EXCEPTION
		WHEN raise_exception THEN
			raised := true;
	END;
	IF NOT raised THEN
		RAISE EXCEPTION 'Upgraded _install_edge_insert_trigger replaced user edge_insert trigger';
	END IF;

	SELECT tgfoid INTO trig_foid
	FROM pg_catalog.pg_trigger
	WHERE tgrelid = 'upgrade_edge_triggers.edge'::regclass
	  AND tgname = 'edge_insert'
	  AND NOT tgisinternal;
	IF trig_foid IS DISTINCT FROM 'upgrade_edge_triggers.custom_edge_insert()'::regprocedure THEN
		RAISE EXCEPTION 'Upgraded user edge_insert trigger was altered: %', trig_foid;
	END IF;
END
$edge_trigger_guard_check$ LANGUAGE plpgsql;

-- #4862: the old body would call helpers removed in 3.8.
SELECT count(*) FROM upgrade_test.validation_issues;
DROP VIEW upgrade_test.validation_issues;

-- The core cleanup ran while the view still needed the old ValidateTopology.
-- Retry now so its return type can be dropped with postgis_topology.
\i :regdir/hooks/drop-deprecated-functions.sql

SELECT topology.DropTopology('upgrade_edge_triggers');
SELECT topology.DropTopology('upgrade_test');
SELECT topology.DropTopology('upgrade_test_copy');
DROP ROLE upgrade_test_acl_delegate;
SELECT EXISTS (
	SELECT 1 FROM pg_catalog.pg_tablespace WHERE spcname = 'upgrade_test_mv_ts'
) AS has_mv_ts \gset
\if :has_mv_ts
DROP TABLESPACE upgrade_test_mv_ts;
\endif

-- The stale catalog row should survive the skipped trigger installation.
DO $test$
BEGIN
	IF NOT EXISTS (
		SELECT 1 FROM topology.topology WHERE name = 'dropped_schema_test'
	) THEN
		RAISE EXCEPTION 'Topology upgrade removed the stale topology catalog row';
	END IF;
END
$test$;
DELETE FROM topology.topology WHERE name = 'dropped_schema_test';

DO $layer_child_fkey_check$
BEGIN
	IF NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_constraint
		WHERE conrelid = 'topology.layer'::regclass
		  AND conname = 'layer_child_fkey'
		  AND contype = 'f'
		  AND confrelid = 'topology.layer'::regclass
		  AND convalidated
	) THEN
		RAISE EXCEPTION 'topology.layer is missing validated layer_child_fkey after upgrade';
	END IF;
END
$layer_child_fkey_check$;
DO $unpriv_exec_check$
BEGIN
	IF pg_catalog.to_regprocedure('topology._postgis_topology_upgrade_exec_as(oid, text)') IS NOT NULL THEN
		RAISE EXCEPTION 'topology._postgis_topology_upgrade_exec_as was not dropped after upgrade';
	END IF;
	IF COALESCE(pg_catalog.current_setting('postgis.unpriv_leak_test', true), '') <> '' THEN
		RAISE EXCEPTION 'Session GUC mutated inside restricted upgrade execution leaked';
	END IF;
	IF (SELECT pg_catalog.count(*) FROM upgrade_test_unpriv.exec_log) = 0 THEN
		RAISE EXCEPTION 'Expected unprivileged CHECK callbacks to execute during TopoGeometry upgrade';
	END IF;
	IF EXISTS (
		SELECT 1 FROM upgrade_test_unpriv.exec_log
		WHERE ran_as <> 'upgrade_test_unpriv_owner' OR is_super
	) THEN
		RAISE EXCEPTION 'User CHECK callback ran with unexpected privileges during topology upgrade';
	END IF;
END
$unpriv_exec_check$;
DROP SCHEMA upgrade_test_unpriv CASCADE;
DROP ROLE upgrade_test_unpriv_owner;

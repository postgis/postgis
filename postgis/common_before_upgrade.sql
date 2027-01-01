-- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
--
--
-- PostGIS - Spatial Types for PostgreSQL
-- http://postgis.net
--
-- Copyright (C) 2011-2012 Sandro Santilli <strk@kbt.io>
-- Copyright (C) 2010-2013 Regina Obe <lr@pcorp.us>
-- Copyright (C) 2009      Paul Ramsey <pramsey@cleverelephant.ca>
--
-- This is free software; you can redistribute and/or modify it under
-- the terms of the GNU General Public Licence. See the COPYING file.
--
-- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
--
-- This file contains utility functions for use by upgrade scripts
-- Changes to this file affect *upgrade*.sql script.
--
-- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

--
-- Helper function to drop functions when they match the full signature
--
-- Requires name and __exact arguments__ as extracted from pg_catalog.pg_get_function_arguments
-- You can extract the old function arguments using a query like:
--
--  SELECT pg_get_function_arguments('st_intersection(geometry,geometry,float8)'::regprocedure);
--
-- Or:
--
--  SELECT pg_get_function_arguments(oid) as args
--  FROM pg_catalog.pg_proc
--  WHERE proname = 'st_asgeojson'
--
CREATE OR REPLACE FUNCTION _postgis_drop_function_by_identity(
	function_name text,
	function_arguments text,
	deprecated_in_version text
) RETURNS void AS $$
DECLARE
	sql text;
	postgis_namespace OID;
	postgis_nspname text;
	matching_function pg_catalog.pg_proc;
	detail TEXT;
	deprecated_suffix TEXT := pg_catalog.concat('_deprecated_by_postgis_', deprecated_in_version);
  deprecated_suffix_len INT := pg_catalog.length(deprecated_suffix);
BEGIN

	-- Fetch install namespace for PostGIS.
	--
	-- Anchor on the geometry type, not on a bare function name: the base form
	-- of CREATE TYPE is superuser only, so an ordinary user cannot plant a
	-- decoy, while anyone holding CREATE on a schema could define
	-- postgis_full_version() there and have this pick their schema instead.
	SELECT COALESCE(
		(SELECT e.extnamespace FROM pg_catalog.pg_extension e
		 WHERE e.extname = 'postgis'),
		(SELECT t.typnamespace
		 FROM pg_catalog.pg_type t
		 JOIN pg_catalog.pg_proc i ON i.oid = t.typinput
		 JOIN pg_catalog.pg_language l ON l.oid = i.prolang
		 WHERE t.typname = 'geometry'
		   AND t.typtype = 'b'
		   AND l.lanname = 'c'
		 ORDER BY t.oid
		 LIMIT 1)
	)
	INTO postgis_namespace;

	SELECT n.nspname
	FROM pg_catalog.pg_namespace n
	WHERE n.oid = postgis_namespace
	INTO postgis_nspname;

	-- Find a function matching the given signature. Under search_path = pg_catalog,
	-- pg_get_function_identity_arguments() qualifies PostGIS types with the install
	-- schema; normalize that prefix away so legacy unqualified callers still match.
	SELECT *
	FROM pg_catalog.pg_proc p
	WHERE pronamespace = postgis_namespace
	AND p.proname ILIKE function_name
	AND (
		pg_catalog.pg_get_function_identity_arguments(p.oid) ILIKE function_arguments
		OR pg_catalog.replace(
			pg_catalog.pg_get_function_identity_arguments(p.oid),
			pg_catalog.quote_ident(postgis_nspname) || '.',
			''
		) ILIKE function_arguments
	)
	INTO matching_function;

	IF matching_function.oid IS NOT NULL THEN
		sql := pg_catalog.format('ALTER FUNCTION %s RENAME TO %I',
			matching_function.oid::regprocedure,
			--limit to 63 characters
			pg_catalog.concat(pg_catalog.left(matching_function.proname,63-deprecated_suffix_len), deprecated_suffix)
		);
		RAISE DEBUG 'SQL query: %', sql;
		BEGIN
			EXECUTE sql;
		EXCEPTION
			WHEN OTHERS THEN
				GET STACKED DIAGNOSTICS detail := PG_EXCEPTION_DETAIL;
				RAISE EXCEPTION 'Could not rename deprecated function %, got % (%)',
					matching_function, SQLERRM, SQLSTATE
				USING DETAIL = detail;
		END;
	END IF;

END;
$$ LANGUAGE plpgsql SET search_path = pg_catalog;

CREATE OR REPLACE FUNCTION _postgis_drop_cast_by_types(
  sourcetype text,
	targettype text,
	deprecated_in_version text
) RETURNS void AS $$
DECLARE
	sql text;
	src_oid oid;
	tgt_oid oid;
	cast_source TEXT;
	cast_target TEXT;
BEGIN
	src_oid := pg_catalog.to_regtype(pg_catalog.concat('topology.', sourcetype));
	tgt_oid := pg_catalog.to_regtype(targettype);
	IF src_oid IS NULL OR tgt_oid IS NULL THEN
		RAISE DEBUG 'Deprecated cast (topology.% as %) does not exist', sourcetype, targettype;
		RETURN;
	END IF;

	-- Check if the cast exists
	BEGIN
		SELECT castsource::pg_catalog.regtype::text, casttarget::pg_catalog.regtype::text
		INTO STRICT cast_source, cast_target
		FROM pg_catalog.pg_cast
		WHERE castsource = src_oid
		  AND casttarget = tgt_oid;
	EXCEPTION
	WHEN NO_DATA_FOUND THEN
		RAISE DEBUG 'Deprecated cast (topology.% as %) does not exist', sourcetype, targettype;
		RETURN;
	END;

	sql := pg_catalog.format(
		'DROP CAST IF EXISTS (%s AS %s)',
		cast_source,
		cast_target
	);
	RAISE DEBUG 'SQL: %', sql;
	EXECUTE sql;

END;
$$ LANGUAGE plpgsql SET search_path = pg_catalog;

CREATE OR REPLACE FUNCTION _postgis_drop_function_by_signature(
  function_signature text,
  deprecated_in_version text
) RETURNS void AS $$
DECLARE
	sql text;
	detail TEXT;
	newname TEXT;
	proc RECORD;
	deprecated_suffix TEXT := '_deprecated_by_postgis_' || deprecated_in_version;
	deprecated_suffix_len INT := pg_catalog.length(deprecated_suffix);
BEGIN

	-- Check if the deprecated function exists
	BEGIN

		SELECT *
		FROM pg_catalog.pg_proc
		WHERE oid = function_signature::pg_catalog.regprocedure::pg_catalog.oid
		INTO STRICT proc;

	EXCEPTION
	WHEN NO_DATA_FOUND OR UNDEFINED_FUNCTION OR UNDEFINED_OBJECT THEN
		RAISE DEBUG 'Deprecated function % does not exist', function_signature;
		RETURN;
	WHEN others THEN
		GET STACKED DIAGNOSTICS detail := PG_EXCEPTION_DETAIL;
		RAISE WARNING 'Could not check deprecated function % existence, got % (%), assuming it does not exist',
			function_signature, SQLERRM, SQLSTATE
		USING DETAIL = detail;
		RETURN;
	END;

	sql := pg_catalog.format(
		'ALTER FUNCTION %s RENAME TO %I',
		proc.oid::pg_catalog.regprocedure,
		-- limit to 63 characters
		pg_catalog.concat(pg_catalog.left(proc.proname,63-deprecated_suffix_len), deprecated_suffix)
	);
	EXECUTE sql;

END;
$$ LANGUAGE plpgsql;

-- Widen topology.topogeometry.id from integer to bigint (#3110, #5983, #6142)
-- using pure PostgreSQL DDL without any direct pg_catalog DML.
--
-- Why every stored carrier column must be rewritten:
--   Changing TopoGeometry.id from int4 (4 bytes) to int8 (8 bytes) changes the
--   on-disk composite tuple layout of topology.topogeometry and every composite,
--   domain, array, or range/multirange that embeds it.
--
-- Why rejected alternatives are not used:
--   1. Direct UPDATE/DELETE on pg_catalog.pg_attribute / pg_class: fails for
--      non-superuser managed roles (e.g. rds_admin: permission denied for table
--      pg_attribute), leaves old int4 tuples silently misread as int8 (#5983)
--      unless every carrier is rewritten anyway, and risks B-tree record_cmp
--      corruption or multi-pass heap bloat.
--   2. Bare ALTER TYPE topology.topogeometry ALTER ATTRIBUTE id TYPE bigint:
--      rejected by PostgreSQL whenever any column, composite, domain, range,
--      view, or materialized view depends on the type.
--   3. Adding a second id4 attribute (#6142 Option 1: RENAME id -> id4, ADD id
--      bigint, UPDATE, DROP id4): permanently reorders attributes from
--      (topology_id, layer_id, id, type) to (topology_id, layer_id, type, id)
--      with a dropped attnum=3 slot (silently swapping id and type across
--      pg_dump/restore into fresh installs and positional casts such as
--      FixCorruptTopoGeometryColumn); DROP ATTRIBUTE ... CASCADE drops user
--      views; UPDATE t SET g.id = (g).id4 misses nested carriers, fires UPDATE
--      triggers, and bloats the heap.
--   4. Keeping both id4 and id (#6142 Option 2): breaks 4-field positional
--      constructors/literals (ROW(1,2,3,4)::topology.topogeometry and
--      '(1,2,3,4)'::topology.topogeometry), turns tg::text into 5 fields
--      '(1,2,3,4,)' breaking dumps, and RENAME ATTRIBUTE rewrites existing
--      views from (g).id to (g).id4.
--
-- Why pure-DDL text round-trip works:
--   Under ACCESS EXCLUSIVE locks and strict preflight checks (SQLSTATE 55000 on
--   unsupported dependencies, including any dependent populated materialized
--   views), we capture/drop dependent views, unpopulated (WITH NO DATA)
--   matviews, column-dependent triggers, constraints, standalone indexes, and
--   defaults, convert affected carrier columns to text in one grouped ALTER
--   TABLE per inheritance root, alter topology.topogeometry.id to bigint via
--   ALTER TYPE, and convert carriers back using pinned lossless GUCs while
--   keeping attnum order (1..4) identical to fresh installs. Works for
--   non-superusers. See doc/development/internals/topology.md for full notes.
CREATE OR REPLACE FUNCTION _postgis_topology_upgrade_user_type_attribute(
  type_name text,
	attr_name text,
	old_attr_type text,
	new_attr_type text,
	deprecated_in_version text
) RETURNS void AS $$
DECLARE
	sql text;
	detail text;
	populated_mv_detail text;
	opts_sql text;
	view_columns text;
	owning_extension text;
	recreated_con_name text;
	recreated_con_oid oid;
	temp_con_name text;
	fk_rename_rows jsonb := '[]'::jsonb;
	fk_oid_map jsonb := '{}'::jsonb;
	fk_rename_row record;
	recreated_index_name text;
	relkind_word text;
	server_ver integer := pg_catalog.current_setting('server_version_num')::integer;
	multirange_branch text := '';
	nv_multirange_branch text := '';
	sql_body_clause text := '';
	proc RECORD;
	carrier RECORD;
	domain_constraint_row RECORD;
	domain_default_row RECORD;
	default_row RECORD;
	trigger_row RECORD;
	constraint_row RECORD;
	index_row RECORD;
	stat_row RECORD;
	view_row RECORD;
	view_acl_row RECORD;
	view_acl_entry RECORD;
	view_comment_row RECORD;
	mv_index_row RECORD;
	type_oids oid[];
	composite_relids oid[];
	carrier_relids oid[];
	index_oids oid[];
	domain_constraint_rows jsonb;
	domain_default_rows jsonb;
	default_rows jsonb;
	trigger_rows jsonb;
	trigger_defs text[] := '{}';
	constraint_rows jsonb;
	index_rows jsonb;
	view_rows jsonb;
	carrier_root_rows jsonb;
	analyze_rows jsonb;
	lock_pass integer;
	prior_current_user text := current_user;
	prior_session_user text := session_user;
	can_switch_role boolean := true;
	replaced_grantors text[];
	prior_extra_float_digits text;
	prior_datestyle text;
	prior_timezone text;
	prior_intervalstyle text;
	prior_xmloption text;
	prior_search_path text;
BEGIN
	IF pg_catalog.to_regnamespace('topology') IS NULL THEN
		RETURN;
	END IF;

	prior_search_path := pg_catalog.current_setting('search_path');
	PERFORM pg_catalog.set_config('search_path', 'pg_catalog', true);

	BEGIN
		SELECT pg_type.oid AS type_oid, pg_type.typrelid AS attrelid,
		       pg_class.relnatts, pg_attribute.attnum
		FROM pg_catalog.pg_type
		JOIN pg_catalog.pg_class ON pg_class.oid = pg_type.typrelid
		JOIN pg_catalog.pg_attribute ON pg_attribute.attrelid = pg_class.oid
		JOIN pg_catalog.pg_type AS pg_attr_type ON pg_attr_type.oid = pg_attribute.atttypid
		WHERE pg_type.typnamespace = 'topology'::regnamespace
		  AND pg_type.typname::text ILIKE type_name
		  AND pg_attribute.attname::text ILIKE attr_name
		  AND pg_attribute.attnum > 0
		  AND NOT pg_attribute.attisdropped
		  AND (pg_catalog.format_type(pg_attr_type.oid, -1) ILIKE old_attr_type
		       OR pg_attr_type.typname::text ILIKE old_attr_type)
		INTO STRICT proc;
	EXCEPTION
		WHEN NO_DATA_FOUND THEN
			PERFORM pg_catalog.set_config('search_path', prior_search_path, true);
			RAISE DEBUG 'Deprecated type (topology.% with attribute %(%)) does not exist',
				type_name, attr_name, old_attr_type;
			RETURN;
	END;

	IF NOT (pg_catalog.lower(type_name) = 'topogeometry'
	        AND pg_catalog.lower(attr_name) = 'id'
	        AND pg_catalog.lower(old_attr_type) IN ('integer', 'int4')
	        AND pg_catalog.lower(new_attr_type) IN ('bigint', 'int8')) THEN
		EXECUTE pg_catalog.format(
			'ALTER TYPE topology.%I ALTER ATTRIBUTE %I TYPE %s',
			type_name, attr_name, new_attr_type);
		PERFORM pg_catalog.set_config('search_path', prior_search_path, true);
		RAISE INFO 'Upgraded %.% from % to %', type_name, attr_name, old_attr_type, new_attr_type;
		RETURN;
	END IF;

	-- pgextwlist switches to a superuser for the extension script, in a
	-- context where PostgreSQL forbids changing role. Probe by reassigning
	-- the existing role setting locally. If refused, replay grants as the
	-- script role, which PostgreSQL records as grants by the view owner.
	BEGIN
		PERFORM pg_catalog.set_config('role', pg_catalog.current_setting('role'), true);
	EXCEPTION
		WHEN insufficient_privilege THEN
			can_switch_role := false;
	END;

	-- Pin lossless session formatting GUCs across the text round-trip so sibling
	-- float8, timestamptz, date, interval, and XML fragment fields inside user
	-- composite carriers survive bit-for-bit regardless of caller session settings.
	-- Apply dynamically instead of function-level SET clauses so PostgreSQL <= 16
	-- does not enter a local security context that rejects SET ROLE / RESET ROLE.
	prior_extra_float_digits := pg_catalog.current_setting('extra_float_digits');
	prior_datestyle := pg_catalog.current_setting('DateStyle');
	prior_timezone := pg_catalog.current_setting('TimeZone');
	prior_intervalstyle := pg_catalog.current_setting('IntervalStyle');
	prior_xmloption := pg_catalog.current_setting('xmloption');
	PERFORM pg_catalog.set_config('extra_float_digits', '3', true);
	PERFORM pg_catalog.set_config('DateStyle', 'ISO, YMD', true);
	PERFORM pg_catalog.set_config('TimeZone', 'UTC', true);
	PERFORM pg_catalog.set_config('IntervalStyle', 'iso_8601', true);
	PERFORM pg_catalog.set_config('xmloption', 'content', true);

	-- PostgreSQL 14 crashes while validating a domain constraint when a table
	-- has a stored generated column of that domain.
	IF server_ver BETWEEN 140000 AND 149999 THEN
		SELECT pg_catalog.string_agg(
			pg_catalog.format('%I.%I.%I', n.nspname, c.relname, a.attname),
			', ' ORDER BY n.nspname, c.relname, a.attnum)
		INTO detail
		FROM pg_catalog.pg_attribute AS a
		JOIN pg_catalog.pg_class AS c ON c.oid = a.attrelid
		JOIN pg_catalog.pg_namespace AS n ON n.oid = c.relnamespace
		WHERE a.attgenerated = 's' AND a.attnum > 0 AND NOT a.attisdropped
		  AND a.atttypid IN ('topology.topoelement'::regtype,
			'topology.topoelementarray'::regtype);
		IF detail IS NOT NULL THEN
			RAISE EXCEPTION 'Cannot upgrade topology domain types with stored generated columns on PostgreSQL 14: %', detail
				USING ERRCODE = '55000';
		END IF;
	END IF;

	IF server_ver >= 140000 THEN
		multirange_branch := $mr$
			UNION ALL
			SELECT r.rngmultitypid AS type_oid
			FROM pg_catalog.pg_range AS r
			WHERE r.rngsubtype = current_type.type_oid
			  AND r.rngmultitypid <> 0
		$mr$;
		nv_multirange_branch := $nvmr$
			UNION ALL
			SELECT r.rngmultitypid, true
			FROM pg_catalog.pg_range AS r
			WHERE r.rngsubtype = dc.container_oid
			  AND r.rngmultitypid <> 0
		$nvmr$;
		sql_body_clause := 'p.prosqlbody IS NOT NULL OR ';
	END IF;

	-- Lock-and-rescan loop: acquire ACCESS EXCLUSIVE on all carrier tables and
	-- topology.topogeometry, then re-verify the complete type closure and
	-- preflight checks under those locks.
	FOR lock_pass IN 1..2 LOOP
		EXECUTE pg_catalog.replace($ct$
			WITH RECURSIVE contained_types(type_oid) AS (
				SELECT $1::oid
				UNION
				SELECT next_type.type_oid
				FROM contained_types AS current_type
				CROSS JOIN LATERAL (
					SELECT contained.oid AS type_oid
					FROM pg_catalog.pg_type AS contained
					WHERE contained.typbasetype = current_type.type_oid
					   OR contained.typelem = current_type.type_oid
					   OR (contained.typrelid <> 0 AND EXISTS (
						SELECT 1
						FROM pg_catalog.pg_attribute AS member
						WHERE member.attrelid = contained.typrelid
						  AND member.atttypid = current_type.type_oid
						  AND member.attnum > 0 AND NOT member.attisdropped))
					UNION ALL
					SELECT r.rngtypid AS type_oid
					FROM pg_catalog.pg_range AS r
					WHERE r.rngsubtype = current_type.type_oid
					/*MULTIRANGE_BRANCH*/
				) AS next_type
			)
			SELECT COALESCE(pg_catalog.array_agg(type_oid), ARRAY[]::oid[])
			FROM contained_types
		$ct$, '/*MULTIRANGE_BRANCH*/', multirange_branch)
		INTO type_oids
		USING proc.type_oid;

		SELECT COALESCE(pg_catalog.array_agg(c.oid), ARRAY[]::oid[])
		INTO composite_relids
		FROM pg_catalog.pg_type AS t
		JOIN pg_catalog.pg_class AS c ON c.oid = t.typrelid
		WHERE t.oid = ANY(type_oids) AND c.relkind = 'c';

		SELECT COALESCE(pg_catalog.array_agg(DISTINCT c.oid), ARRAY[]::oid[])
		INTO carrier_relids
		FROM pg_catalog.pg_class AS c
		JOIN pg_catalog.pg_attribute AS a ON a.attrelid = c.oid
		WHERE c.relkind IN ('r', 'p')
		  AND (c.relpersistence <> 't'
		       OR c.relnamespace = pg_catalog.pg_my_temp_schema())
		  AND a.atttypid = ANY(type_oids)
		  AND a.attnum > 0 AND NOT a.attisdropped;

		-- Preflight 1: other-session temporary tables holding contained_types.
		SELECT pg_catalog.string_agg(DISTINCT
			pg_catalog.format('%I.%I', n.nspname, c.relname),
			', ' ORDER BY pg_catalog.format('%I.%I', n.nspname, c.relname))
		INTO detail
		FROM pg_catalog.pg_class AS c
		JOIN pg_catalog.pg_namespace AS n ON n.oid = c.relnamespace
		JOIN pg_catalog.pg_attribute AS a ON a.attrelid = c.oid
		WHERE c.relpersistence = 't'
		  AND c.relnamespace <> pg_catalog.pg_my_temp_schema()
		  AND a.atttypid = ANY(type_oids)
		  AND a.attnum > 0 AND NOT a.attisdropped;
		IF detail IS NOT NULL THEN
			RAISE EXCEPTION 'Cannot upgrade TopoGeometry while other-session temporary tables store affected types: %', detail
				USING ERRCODE = '55000';
		END IF;

		-- Preflight 2: foreign tables holding contained_types or defaults referencing it.
		SELECT pg_catalog.string_agg(DISTINCT
			pg_catalog.format('%I.%I', n.nspname, c.relname),
			', ' ORDER BY pg_catalog.format('%I.%I', n.nspname, c.relname))
		INTO detail
		FROM pg_catalog.pg_class AS c
		JOIN pg_catalog.pg_namespace AS n ON n.oid = c.relnamespace
		JOIN pg_catalog.pg_attribute AS a ON a.attrelid = c.oid
		WHERE c.relkind = 'f'
		  AND a.attnum > 0 AND NOT a.attisdropped
		  AND (a.atttypid = ANY(type_oids)
		       OR EXISTS (
			SELECT 1
			FROM pg_catalog.pg_attrdef AS ad
			JOIN pg_catalog.pg_depend AS d
			  ON d.classid = 'pg_catalog.pg_attrdef'::regclass AND d.objid = ad.oid
			WHERE ad.adrelid = c.oid AND ad.adnum = a.attnum
			  AND ((d.refclassid = 'pg_catalog.pg_type'::regclass AND d.refobjid = ANY(type_oids))
				OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = ANY(composite_relids))
				OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = proc.attrelid
					AND (d.refobjsubid = 0 OR d.refobjsubid = proc.attnum)))));
		IF detail IS NOT NULL THEN
			RAISE EXCEPTION 'Cannot upgrade TopoGeometry while foreign tables store affected types: %', detail
				USING ERRCODE = '55000';
		END IF;

		-- Preflight 3: stored or virtual generated columns whose type is in
		-- contained_types or whose pg_attrdef depends on an affected carrier
		-- column or topology.topogeometry.
		SELECT pg_catalog.string_agg(DISTINCT
			pg_catalog.format('%I.%I.%I', n.nspname, c.relname, a.attname),
			', ' ORDER BY pg_catalog.format('%I.%I.%I', n.nspname, c.relname, a.attname))
		INTO detail
		FROM pg_catalog.pg_attribute AS a
		JOIN pg_catalog.pg_class AS c ON c.oid = a.attrelid
		JOIN pg_catalog.pg_namespace AS n ON n.oid = c.relnamespace
		LEFT JOIN pg_catalog.pg_attrdef AS ad
		  ON ad.adrelid = a.attrelid AND ad.adnum = a.attnum
		WHERE a.attgenerated <> ''
		  AND a.attnum > 0 AND NOT a.attisdropped
		  AND c.relkind IN ('r', 'p', 'f')
		  AND (c.relpersistence <> 't'
		       OR c.relnamespace = pg_catalog.pg_my_temp_schema())
		  AND (a.atttypid = ANY(type_oids)
		       OR EXISTS (
			SELECT 1
			FROM pg_catalog.pg_depend AS d
			WHERE ((d.classid = 'pg_catalog.pg_attrdef'::regclass
			        AND d.objid = ad.oid)
			       OR (d.classid = 'pg_catalog.pg_class'::regclass
			           AND d.objid = a.attrelid
			           AND d.objsubid = a.attnum))
			  AND ((d.refclassid = 'pg_catalog.pg_type'::regclass AND d.refobjid = ANY(type_oids))
				OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = ANY(composite_relids))
				OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = proc.attrelid
					AND (d.refobjsubid = 0 OR d.refobjsubid = proc.attnum))
				OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjsubid > 0
					AND EXISTS (
						SELECT 1 FROM pg_catalog.pg_attribute AS ca
						WHERE ca.attrelid = d.refobjid AND ca.attnum = d.refobjsubid
						  AND ca.atttypid = ANY(type_oids)
						  AND ca.attnum > 0 AND NOT ca.attisdropped)))));
		IF detail IS NOT NULL THEN
			RAISE EXCEPTION 'Cannot upgrade TopoGeometry while generated columns depend on it: %', detail
				USING ERRCODE = '55000',
					HINT = 'Drop the listed generated columns, run the upgrade, then add them again; their values will be recomputed.';
		END IF;

		-- Preflight 4: partition key columns/expressions and multiple inheritance.
		SELECT pg_catalog.string_agg(DISTINCT
			pg_catalog.format('%I.%I', n.nspname, c.relname),
			', ' ORDER BY pg_catalog.format('%I.%I', n.nspname, c.relname))
		INTO detail
		FROM pg_catalog.pg_partitioned_table AS pt
		JOIN pg_catalog.pg_class AS c ON c.oid = pt.partrelid
		JOIN pg_catalog.pg_namespace AS n ON n.oid = c.relnamespace
		WHERE EXISTS (
			SELECT 1 FROM pg_catalog.unnest(pt.partattrs) AS pk(attnum)
			JOIN pg_catalog.pg_attribute AS a
			  ON a.attrelid = c.oid AND a.attnum = pk.attnum
			WHERE a.atttypid = ANY(type_oids) AND a.attnum > 0 AND NOT a.attisdropped)
		   OR EXISTS (
			SELECT 1 FROM pg_catalog.pg_depend AS d
			WHERE d.classid = 'pg_catalog.pg_class'::regclass
			  AND d.objid = c.oid AND d.objsubid = 0
			  AND ((d.refclassid = 'pg_catalog.pg_type'::regclass AND d.refobjid = ANY(type_oids))
				OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = ANY(composite_relids))
				OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = proc.attrelid
					AND (d.refobjsubid = 0 OR d.refobjsubid = proc.attnum))));
		IF detail IS NOT NULL THEN
			RAISE EXCEPTION 'Cannot upgrade TopoGeometry while partitioned tables use affected types in partition keys: %', detail
				USING ERRCODE = '55000';
		END IF;

		SELECT pg_catalog.string_agg(DISTINCT
			pg_catalog.format('%I.%I.%I', n.nspname, c.relname, a.attname),
			', ' ORDER BY pg_catalog.format('%I.%I.%I', n.nspname, c.relname, a.attname))
		INTO detail
		FROM pg_catalog.pg_attribute AS a
		JOIN pg_catalog.pg_class AS c ON c.oid = a.attrelid
		JOIN pg_catalog.pg_namespace AS n ON n.oid = c.relnamespace
		WHERE c.relkind IN ('r', 'p')
		  AND (c.relpersistence <> 't'
		       OR c.relnamespace = pg_catalog.pg_my_temp_schema())
		  AND a.atttypid = ANY(type_oids)
		  AND a.attnum > 0 AND NOT a.attisdropped
		  AND a.attinhcount > 1;
		IF detail IS NOT NULL THEN
			RAISE EXCEPTION 'Cannot upgrade TopoGeometry on multiply-inherited columns: %', detail
				USING ERRCODE = '55000';
		END IF;

		-- Preflight 5: custom casts between contained_types and text/varchar/bpchar.
		SELECT pg_catalog.string_agg(
			pg_catalog.format('%s AS %s',
				pg_catalog.format_type(c.castsource, -1),
				pg_catalog.format_type(c.casttarget, -1)),
			', ' ORDER BY pg_catalog.format_type(c.castsource, -1),
				pg_catalog.format_type(c.casttarget, -1))
		INTO detail
		FROM pg_catalog.pg_cast AS c
		WHERE (c.castsource = ANY(type_oids)
				AND c.casttarget IN (
					'pg_catalog.text'::regtype,
					'pg_catalog.varchar'::regtype,
					'pg_catalog.bpchar'::regtype))
		   OR (c.casttarget = ANY(type_oids)
				AND c.castsource IN (
					'pg_catalog.text'::regtype,
					'pg_catalog.varchar'::regtype,
					'pg_catalog.bpchar'::regtype));
		IF detail IS NOT NULL THEN
			RAISE EXCEPTION 'Cannot upgrade TopoGeometry while custom casts between affected types and text types exist: %', detail
				USING ERRCODE = '55000',
					HINT = 'Drop the listed casts, run the upgrade, then recreate them afterward.';
		END IF;

		-- Preflight 6: BEGIN ATOMIC SQL functions and unsafe function arg defaults.
		EXECUTE pg_catalog.replace($pf6$
			SELECT pg_catalog.string_agg(DISTINCT
				pg_catalog.pg_describe_object('pg_catalog.pg_proc'::regclass, p.oid, 0),
				', ' ORDER BY pg_catalog.pg_describe_object('pg_catalog.pg_proc'::regclass, p.oid, 0))
			FROM pg_catalog.pg_proc AS p
			JOIN pg_catalog.pg_depend AS d
			  ON d.classid = 'pg_catalog.pg_proc'::regclass AND d.objid = p.oid
			WHERE ((d.refclassid = 'pg_catalog.pg_type'::regclass AND d.refobjid = ANY($1))
				OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = ANY($2))
				OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = $3
					AND (d.refobjsubid = 0 OR d.refobjsubid = $4)))
			  AND (/*SQL_BODY_CLAUSE*/
				(p.proargdefaults IS NOT NULL AND (
					d.refclassid = 'pg_catalog.pg_class'::regclass
					OR EXISTS (
						SELECT 1 FROM pg_catalog.unnest($1) AS ct(type_oid)
						WHERE pg_catalog.strpos(
							pg_catalog.regexp_replace(
								pg_catalog.pg_get_expr(p.proargdefaults, 0),
								E'\\mNULL::[[:alnum:]_."$]+(\\.[[:alnum:]_."$]+)?', '', 'g'),
							pg_catalog.format_type(ct.type_oid, -1)) > 0))))
			  AND NOT EXISTS (
				SELECT 1 FROM pg_catalog.pg_depend AS member
				WHERE member.classid = 'pg_catalog.pg_proc'::regclass
				  AND member.objid = p.oid
				  AND member.refclassid = 'pg_catalog.pg_extension'::regclass
				  AND member.deptype = 'e')
		$pf6$, '/*SQL_BODY_CLAUSE*/', sql_body_clause)
		INTO detail
		USING type_oids, composite_relids, proc.attrelid, proc.attnum;
		IF detail IS NOT NULL THEN
			RAISE EXCEPTION 'Cannot upgrade TopoGeometry while SQL functions depend on its internal representation: %', detail
				USING ERRCODE = '55000';
		END IF;

		-- Preflight 7: extended statistics depending on an affected column or type.
		SELECT pg_catalog.string_agg(DISTINCT
			pg_catalog.format('%I.%I', ns.nspname, st.stxname),
			', ' ORDER BY pg_catalog.format('%I.%I', ns.nspname, st.stxname))
		INTO detail
		FROM pg_catalog.pg_statistic_ext AS st
		JOIN pg_catalog.pg_namespace AS ns ON ns.oid = st.stxnamespace
		WHERE EXISTS (
			SELECT 1 FROM pg_catalog.unnest(st.stxkeys) AS k(attnum)
			JOIN pg_catalog.pg_attribute AS a
			  ON a.attrelid = st.stxrelid AND a.attnum = k.attnum
			WHERE a.atttypid = ANY(type_oids) AND a.attnum > 0 AND NOT a.attisdropped)
		   OR EXISTS (
			SELECT 1 FROM pg_catalog.pg_depend AS d
			WHERE d.classid = 'pg_catalog.pg_statistic_ext'::regclass AND d.objid = st.oid
			  AND ((d.refclassid = 'pg_catalog.pg_type'::regclass AND d.refobjid = ANY(type_oids))
				OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = ANY(composite_relids))
				OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = proc.attrelid
					AND (d.refobjsubid = 0 OR d.refobjsubid = proc.attnum))
				OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjsubid > 0
					AND EXISTS (
						SELECT 1 FROM pg_catalog.pg_attribute AS a
						WHERE a.attrelid = d.refobjid AND a.attnum = d.refobjsubid
						  AND a.atttypid = ANY(type_oids)
						  AND a.attnum > 0 AND NOT a.attisdropped))));
		IF detail IS NOT NULL THEN
			RAISE EXCEPTION 'Cannot upgrade TopoGeometry while extended statistics depend on affected columns: %', detail
				USING ERRCODE = '55000';
		END IF;

		-- Preflight 8: RLS policies whose expression depends on an affected column or type.
		SELECT pg_catalog.string_agg(DISTINCT
			pg_catalog.format('%I.%I.%I', ns.nspname, c.relname, pol.polname),
			', ' ORDER BY pg_catalog.format('%I.%I.%I', ns.nspname, c.relname, pol.polname))
		INTO detail
		FROM pg_catalog.pg_policy AS pol
		JOIN pg_catalog.pg_class AS c ON c.oid = pol.polrelid
		JOIN pg_catalog.pg_namespace AS ns ON ns.oid = c.relnamespace
		JOIN pg_catalog.pg_depend AS d
		  ON d.classid = 'pg_catalog.pg_policy'::regclass AND d.objid = pol.oid
		WHERE (d.refclassid = 'pg_catalog.pg_type'::regclass AND d.refobjid = ANY(type_oids))
		   OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = ANY(composite_relids))
		   OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = proc.attrelid
			AND (d.refobjsubid = 0 OR d.refobjsubid = proc.attnum))
		   OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjsubid > 0
			AND EXISTS (
				SELECT 1 FROM pg_catalog.pg_attribute AS a
				WHERE a.attrelid = d.refobjid AND a.attnum = d.refobjsubid
				  AND a.atttypid = ANY(type_oids)
				  AND a.attnum > 0 AND NOT a.attisdropped));
		IF detail IS NOT NULL THEN
			RAISE EXCEPTION 'Cannot upgrade TopoGeometry while row-level security policies depend on affected columns: %', detail
				USING ERRCODE = '55000';
		END IF;

		-- Preflight 9: non-view rules depending on an affected column or topogeometry.
		SELECT pg_catalog.string_agg(DISTINCT
			pg_catalog.format('%I.%I.%I', ns.nspname, c.relname, rw.rulename),
			', ' ORDER BY pg_catalog.format('%I.%I.%I', ns.nspname, c.relname, rw.rulename))
		INTO detail
		FROM pg_catalog.pg_rewrite AS rw
		JOIN pg_catalog.pg_class AS c ON c.oid = rw.ev_class
		JOIN pg_catalog.pg_namespace AS ns ON ns.oid = c.relnamespace
		JOIN pg_catalog.pg_depend AS d
		  ON d.classid = 'pg_catalog.pg_rewrite'::regclass AND d.objid = rw.oid
		WHERE c.relkind NOT IN ('v', 'm')
		  AND ((d.refclassid = 'pg_catalog.pg_type'::regclass AND d.refobjid = ANY(type_oids))
			OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = ANY(composite_relids))
			OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = proc.attrelid
				AND (d.refobjsubid = 0 OR d.refobjsubid = proc.attnum))
			OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjsubid > 0
				AND EXISTS (
					SELECT 1 FROM pg_catalog.pg_attribute AS a
					WHERE a.attrelid = d.refobjid AND a.attnum = d.refobjsubid
					  AND a.atttypid = ANY(type_oids)
					  AND a.attnum > 0 AND NOT a.attisdropped)));
		IF detail IS NOT NULL THEN
			RAISE EXCEPTION 'Cannot upgrade TopoGeometry while table rules depend on affected columns: %', detail
				USING ERRCODE = '55000';
		END IF;

		-- Preflight 10: carrier tables in active logical publications.
		SELECT pg_catalog.string_agg(DISTINCT pub_entry, ', ' ORDER BY pub_entry)
		INTO detail
		FROM (
			SELECT pg_catalog.format('%I.%I (publication %I)', n.nspname, c.relname, p.pubname) AS pub_entry
			FROM pg_catalog.pg_publication_tables AS p
			JOIN pg_catalog.pg_namespace AS n ON n.nspname = p.schemaname
			JOIN pg_catalog.pg_class AS c ON c.relnamespace = n.oid AND c.relname = p.tablename
			WHERE c.oid = ANY(carrier_relids)
			UNION ALL
			SELECT pg_catalog.format('%I.%I (publication %I)', n.nspname, c.relname, p.pubname) AS pub_entry
			FROM pg_catalog.pg_publication_rel AS pr
			JOIN pg_catalog.pg_publication AS p ON p.oid = pr.prpubid
			JOIN pg_catalog.pg_class AS c ON c.oid = pr.prrelid
			JOIN pg_catalog.pg_namespace AS n ON n.oid = c.relnamespace
			WHERE c.oid = ANY(carrier_relids)
		) AS pubs;
		IF detail IS NOT NULL THEN
			RAISE EXCEPTION 'Cannot upgrade TopoGeometry while carrier tables are in logical publications: %', detail
				USING ERRCODE = '55000',
					HINT = 'Remove the listed carrier tables from publications before upgrading and follow the replication maintenance plan.';
		END IF;

		-- Preflight 11: non-contained_types domain checks referencing topogeometry,
		-- and NOT VALID domain checks used inside container columns.
		SELECT pg_catalog.string_agg(DISTINCT
			pg_catalog.format('%I.%I constraint %I', ns.nspname, typ.typname, con.conname),
			', ' ORDER BY pg_catalog.format('%I.%I constraint %I', ns.nspname, typ.typname, con.conname))
		INTO detail
		FROM pg_catalog.pg_constraint AS con
		JOIN pg_catalog.pg_type AS typ ON typ.oid = con.contypid
		JOIN pg_catalog.pg_namespace AS ns ON ns.oid = typ.typnamespace
		JOIN pg_catalog.pg_depend AS d
		  ON d.classid = 'pg_catalog.pg_constraint'::regclass AND d.objid = con.oid
		WHERE con.contypid <> 0
		  AND NOT (con.contypid = ANY(type_oids))
		  AND ((d.refclassid = 'pg_catalog.pg_type'::regclass AND d.refobjid = ANY(type_oids))
			OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = ANY(composite_relids))
			OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = proc.attrelid
				AND (d.refobjsubid = 0 OR d.refobjsubid = proc.attnum)));
		IF detail IS NOT NULL THEN
			RAISE EXCEPTION 'Cannot upgrade TopoGeometry while external domain constraints depend on its types: %', detail
				USING ERRCODE = '55000';
		END IF;

		EXECUTE pg_catalog.replace($pf11$
			WITH RECURSIVE nv_domain_containers(domain_oid, container_oid, is_container) AS (
				SELECT DISTINCT con.contypid, con.contypid, false
				FROM pg_catalog.pg_constraint AS con
				WHERE con.contype = 'c' AND NOT con.convalidated AND con.contypid = ANY($1)
				UNION
				SELECT dc.domain_oid, next_c.oid,
					dc.is_container OR next_c.is_container
				FROM nv_domain_containers AS dc
				CROSS JOIN LATERAL (
					SELECT container.oid,
						(container.typelem = dc.container_oid OR container.typrelid <> 0) AS is_container
					FROM pg_catalog.pg_type AS container
					WHERE container.typbasetype = dc.container_oid
					   OR container.typelem = dc.container_oid
					   OR (container.typrelid <> 0 AND EXISTS (
						SELECT 1 FROM pg_catalog.pg_attribute AS member
						WHERE member.attrelid = container.typrelid
						  AND member.atttypid = dc.container_oid
						  AND member.attnum > 0 AND NOT member.attisdropped))
					UNION ALL
					SELECT r.rngtypid, true FROM pg_catalog.pg_range AS r WHERE r.rngsubtype = dc.container_oid
					/*NV_MULTIRANGE_BRANCH*/
				) AS next_c
			)
			SELECT pg_catalog.string_agg(DISTINCT
				pg_catalog.format('%I.%I constraint %I used by %I.%I.%I',
					domain_ns.nspname, domain.typname, con.conname,
					rel_ns.nspname, container_rel.relname, member.attname),
				', ' ORDER BY pg_catalog.format('%I.%I constraint %I used by %I.%I.%I',
					domain_ns.nspname, domain.typname, con.conname,
					rel_ns.nspname, container_rel.relname, member.attname))
			FROM nv_domain_containers AS dc
			JOIN pg_catalog.pg_constraint AS con
			  ON con.contype = 'c' AND NOT con.convalidated AND con.contypid = dc.domain_oid
			JOIN pg_catalog.pg_type AS domain ON domain.oid = dc.domain_oid
			JOIN pg_catalog.pg_namespace AS domain_ns ON domain_ns.oid = domain.typnamespace
			JOIN pg_catalog.pg_attribute AS member ON member.atttypid = dc.container_oid
			JOIN pg_catalog.pg_class AS container_rel ON container_rel.oid = member.attrelid
			JOIN pg_catalog.pg_namespace AS rel_ns ON rel_ns.oid = container_rel.relnamespace
			WHERE container_rel.relkind IN ('r', 'p', 'm', 'f', 'c')
			  AND (dc.is_container OR container_rel.relkind = 'c')
			  AND member.attnum > 0 AND NOT member.attisdropped
		$pf11$, '/*NV_MULTIRANGE_BRANCH*/', nv_multirange_branch)
		INTO detail
		USING type_oids;
		IF detail IS NOT NULL THEN
			RAISE EXCEPTION 'Cannot upgrade TopoGeometry while unvalidated domain checks are used by container types: %', detail
				USING ERRCODE = '55000';
		END IF;

		-- Preflight 12: refuse any dependent populated materialized views (dropping
		-- and recreating them would silently refresh stale snapshot data; unpopulated
		-- WITH NO DATA materialized views remain supported) and refuse views/matviews
		-- with triggers, non-_RETURN rules, security labels, extension membership, or
		-- non-view/matview dependents.
		WITH RECURSIVE dependent_views(view_oid, depth, path) AS (
			SELECT DISTINCT view_class.oid, 0, ARRAY[view_class.oid]
			FROM pg_catalog.pg_class AS view_class
			WHERE view_class.relkind IN ('v', 'm')
			  AND (view_class.relpersistence <> 't'
			       OR view_class.relnamespace = pg_catalog.pg_my_temp_schema())
			  AND (
				EXISTS (
					SELECT 1 FROM pg_catalog.pg_attribute AS a
					WHERE a.attrelid = view_class.oid
					  AND a.atttypid = ANY(type_oids)
					  AND a.attnum > 0 AND NOT a.attisdropped)
				OR EXISTS (
					SELECT 1 FROM pg_catalog.pg_rewrite AS rw
					JOIN pg_catalog.pg_depend AS d
					  ON d.classid = 'pg_catalog.pg_rewrite'::regclass AND d.objid = rw.oid
					WHERE rw.ev_class = view_class.oid
					  AND ((d.refclassid = 'pg_catalog.pg_type'::regclass AND d.refobjid = ANY(type_oids))
						OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = ANY(composite_relids))
						OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = proc.attrelid
							AND (d.refobjsubid = 0 OR d.refobjsubid = proc.attnum))
						OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND EXISTS (
							SELECT 1 FROM pg_catalog.pg_attribute AS a
							WHERE a.attrelid = d.refobjid
							  AND a.atttypid = ANY(type_oids)
							  AND a.attnum > 0 AND NOT a.attisdropped
							  AND (d.refobjsubid = 0 OR d.refobjsubid = a.attnum)))
						OR (d.refclassid = 'pg_catalog.pg_proc'::regclass AND EXISTS (
							SELECT 1 FROM pg_catalog.pg_proc AS p
							WHERE p.oid = d.refobjid AND (
								p.prorettype = ANY(type_oids)
								OR EXISTS (
									SELECT 1 FROM pg_catalog.unnest(p.proargtypes) AS arg(type_oid)
									WHERE arg.type_oid = ANY(type_oids))))))))
			UNION ALL
			SELECT dependent.oid, parent.depth + 1, parent.path || dependent.oid
			FROM dependent_views AS parent
			JOIN pg_catalog.pg_class AS parent_vc ON parent_vc.oid = parent.view_oid
			JOIN pg_catalog.pg_depend AS d
			  ON (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = parent.view_oid)
			  OR (d.refclassid = 'pg_catalog.pg_type'::regclass
			      AND d.refobjid IN (parent_vc.reltype, (SELECT t.typarray FROM pg_catalog.pg_type AS t WHERE t.oid = parent_vc.reltype)))
			JOIN pg_catalog.pg_rewrite AS rw
			  ON d.classid = 'pg_catalog.pg_rewrite'::regclass AND d.objid = rw.oid
			JOIN pg_catalog.pg_class AS dependent ON dependent.oid = rw.ev_class
			WHERE dependent.relkind IN ('v', 'm') AND rw.ev_type = '1'
			  AND (dependent.relpersistence <> 't'
			       OR dependent.relnamespace = pg_catalog.pg_my_temp_schema())
			  AND NOT dependent.oid = ANY(parent.path)
		)
		SELECT pop.detail_text, meta.detail_text
		INTO populated_mv_detail, detail
		FROM (
			SELECT pg_catalog.string_agg(DISTINCT pg_catalog.format('%I.%I', ns.nspname, vc.relname),
				', ' ORDER BY pg_catalog.format('%I.%I', ns.nspname, vc.relname)) AS detail_text
			FROM dependent_views AS dv
			JOIN pg_catalog.pg_class AS vc ON vc.oid = dv.view_oid
			JOIN pg_catalog.pg_namespace AS ns ON ns.oid = vc.relnamespace
			WHERE vc.relkind = 'm' AND vc.relispopulated
		) AS pop
		CROSS JOIN (
			SELECT pg_catalog.string_agg(DISTINCT unsafe.desc_text, ', ' ORDER BY unsafe.desc_text) AS detail_text
			FROM (
				SELECT pg_catalog.format('%I.%I', ns.nspname, vc.relname) AS desc_text
				FROM dependent_views AS dv
				JOIN pg_catalog.pg_class AS vc ON vc.oid = dv.view_oid
				JOIN pg_catalog.pg_namespace AS ns ON ns.oid = vc.relnamespace
				WHERE EXISTS (SELECT 1 FROM pg_catalog.pg_trigger AS tr
						WHERE tr.tgrelid = vc.oid AND NOT tr.tgisinternal)
				   OR EXISTS (SELECT 1 FROM pg_catalog.pg_rewrite AS rw
						WHERE rw.ev_class = vc.oid AND (rw.ev_type <> '1' OR rw.rulename <> '_RETURN'))
				   OR EXISTS (SELECT 1 FROM pg_catalog.pg_seclabel AS sl
						WHERE sl.classoid = 'pg_catalog.pg_class'::regclass AND sl.objoid = vc.oid)
				   OR EXISTS (SELECT 1 FROM pg_catalog.pg_depend AS ed
						WHERE ed.classid = 'pg_catalog.pg_class'::regclass AND ed.objid = vc.oid
						  AND ed.refclassid = 'pg_catalog.pg_extension'::regclass AND ed.deptype = 'e')
				UNION ALL
				SELECT pg_catalog.pg_describe_object(d.classid, d.objid, d.objsubid) AS desc_text
				FROM dependent_views AS dv
				JOIN pg_catalog.pg_class AS vc ON vc.oid = dv.view_oid
				JOIN pg_catalog.pg_type AS vt ON vt.oid = vc.reltype
				JOIN pg_catalog.pg_depend AS d
				  ON d.refclassid IN ('pg_catalog.pg_class'::regclass, 'pg_catalog.pg_type'::regclass)
				 AND d.refobjid IN (vc.oid, vt.oid, vt.typarray)
				WHERE NOT (d.classid = 'pg_catalog.pg_class'::regclass AND d.objid = vc.oid)
				  AND NOT (d.classid = 'pg_catalog.pg_type'::regclass AND d.objid IN (vt.oid, vt.typarray))
				  AND NOT (d.classid = 'pg_catalog.pg_attrdef'::regclass AND EXISTS (
						SELECT 1 FROM pg_catalog.pg_attrdef AS ad
						WHERE ad.oid = d.objid AND ad.adrelid = vc.oid))
				  AND NOT (d.classid = 'pg_catalog.pg_rewrite'::regclass AND EXISTS (
						SELECT 1 FROM pg_catalog.pg_rewrite AS rw
						JOIN dependent_views AS dv2 ON dv2.view_oid = rw.ev_class
						WHERE rw.oid = d.objid AND rw.ev_type = '1'))
				  AND NOT (vc.relkind = 'm' AND d.classid = 'pg_catalog.pg_class'::regclass AND EXISTS (
						SELECT 1 FROM pg_catalog.pg_index AS ix
						WHERE ix.indexrelid = d.objid AND ix.indrelid = vc.oid))
				  AND NOT (vc.relkind = 'm' AND d.classid = 'pg_catalog.pg_class'::regclass AND d.objid = vc.reltoastrelid)
			) AS unsafe
		) AS meta;
		IF populated_mv_detail IS NOT NULL THEN
			RAISE EXCEPTION 'Cannot upgrade TopoGeometry while populated materialized views depend on it: %', populated_mv_detail
				USING ERRCODE = '55000',
					HINT = 'Drop the listed materialized views (or switch them to WITH NO DATA), run the upgrade, then recreate and refresh them afterward.';
		END IF;
		IF detail IS NOT NULL THEN
			RAISE EXCEPTION 'Cannot upgrade TopoGeometry while dependent views have unsupported metadata or dependents: %', detail
				USING ERRCODE = '55000';
		END IF;

		-- Preflight 13: refuse carrier inheritance/partition trees with mixed
		-- owners so each root alteration runs safely as one owner.
		SELECT pg_catalog.string_agg(DISTINCT
			pg_catalog.format('%I.%I', n.nspname, c.relname),
			', ' ORDER BY pg_catalog.format('%I.%I', n.nspname, c.relname))
		INTO detail
		FROM pg_catalog.pg_inherits AS i
		JOIN pg_catalog.pg_class AS p ON p.oid = i.inhparent
		JOIN pg_catalog.pg_class AS c ON c.oid = i.inhrelid
		JOIN pg_catalog.pg_namespace AS n ON n.oid = c.relnamespace
		WHERE p.oid = ANY(carrier_relids)
		  AND c.relowner <> p.relowner;
		IF detail IS NOT NULL THEN
			RAISE EXCEPTION 'Cannot upgrade TopoGeometry across mixed-owner inheritance or partition trees: %', detail
				USING ERRCODE = '55000';
		END IF;

		-- Preflight 14: verify object owners hold required schema privileges before
		-- executing any DDL/DML under _postgis_topology_upgrade_exec_as.
		WITH dep_constraints AS (
			SELECT con.oid AS con_oid,
				con.conrelid,
				con.confrelid,
				con.confkey,
				con.conparentid,
				con.coninhcount,
				con.contype,
				c.relowner AS owner_oid,
				c.relnamespace AS schema_oid,
				pg_catalog.format('%I.%I', ns.nspname, c.relname) AS obj_label
			FROM pg_catalog.pg_constraint AS con
			JOIN pg_catalog.pg_class AS c ON c.oid = con.conrelid
			JOIN pg_catalog.pg_namespace AS ns ON ns.oid = c.relnamespace
			WHERE c.relkind IN ('r', 'p')
			  AND c.relpersistence <> 't'
			  AND con.contype IN ('c', 'p', 'u', 'f', 'x')
			  AND (
				EXISTS (
					SELECT 1 FROM pg_catalog.unnest(con.conkey) AS key(attnum)
					JOIN pg_catalog.pg_attribute AS a
					  ON a.attrelid = con.conrelid AND a.attnum = key.attnum
					WHERE a.atttypid = ANY(type_oids) AND a.attnum > 0 AND NOT a.attisdropped)
				OR (con.contype = 'f' AND EXISTS (
					SELECT 1 FROM pg_catalog.unnest(con.confkey) AS key(attnum)
					JOIN pg_catalog.pg_attribute AS a
					  ON a.attrelid = con.confrelid AND a.attnum = key.attnum
					WHERE a.atttypid = ANY(type_oids) AND a.attnum > 0 AND NOT a.attisdropped))
				OR (con.conindid <> 0 AND EXISTS (
					SELECT 1 FROM pg_catalog.pg_index AS ix
					JOIN pg_catalog.unnest(ix.indkey) AS key(attnum) ON true
					JOIN pg_catalog.pg_attribute AS a
					  ON a.attrelid = ix.indrelid AND a.attnum = key.attnum
					WHERE ix.indexrelid = con.conindid
					  AND a.atttypid = ANY(type_oids) AND a.attnum > 0 AND NOT a.attisdropped))
				OR EXISTS (
					SELECT 1 FROM pg_catalog.pg_depend AS cd
					WHERE ((cd.classid = 'pg_catalog.pg_constraint'::regclass AND cd.objid = con.oid)
						OR (con.conindid <> 0 AND cd.classid = 'pg_catalog.pg_class'::regclass AND cd.objid = con.conindid))
					  AND ((cd.refclassid = 'pg_catalog.pg_type'::regclass AND cd.refobjid = ANY(type_oids))
						OR (cd.refclassid = 'pg_catalog.pg_class'::regclass AND cd.refobjid = ANY(composite_relids))
						OR (cd.refclassid = 'pg_catalog.pg_class'::regclass AND cd.refobjid = proc.attrelid
							AND (cd.refobjsubid = 0 OR cd.refobjsubid = proc.attnum)))))
		), required_privs(obj_label, owner_oid, schema_oid, need_create) AS (
			-- Carrier tables: ALTER TABLE ... ALTER COLUMN ... TYPE needs USAGE on
			-- the table schema, topology, and any non-pg_catalog carrier type schema.
			SELECT pg_catalog.format('%I.%I', n.nspname, c.relname),
				c.relowner, c.relnamespace, false
			FROM pg_catalog.pg_class AS c
			JOIN pg_catalog.pg_namespace AS n ON n.oid = c.relnamespace
			WHERE c.oid = ANY(carrier_relids)
			  AND c.relpersistence <> 't'
			UNION ALL
			SELECT pg_catalog.format('%I.%I', n.nspname, c.relname),
				c.relowner, 'topology'::regnamespace, false
			FROM pg_catalog.pg_class AS c
			JOIN pg_catalog.pg_namespace AS n ON n.oid = c.relnamespace
			WHERE c.oid = ANY(carrier_relids)
			  AND c.relpersistence <> 't'
			UNION ALL
			SELECT pg_catalog.format('%I.%I', n.nspname, c.relname),
				c.relowner, t.typnamespace, false
			FROM pg_catalog.pg_class AS c
			JOIN pg_catalog.pg_namespace AS n ON n.oid = c.relnamespace
			JOIN pg_catalog.pg_attribute AS a ON a.attrelid = c.oid
			JOIN pg_catalog.pg_type AS t ON t.oid = a.atttypid
			WHERE c.oid = ANY(carrier_relids)
			  AND c.relpersistence <> 't'
			  AND a.attislocal AND a.attinhcount = 0 AND a.attgenerated = ''
			  AND a.attnum > 0 AND NOT a.attisdropped
			  AND a.atttypid = ANY(type_oids)
			  AND t.typnamespace <> 'pg_catalog'::regnamespace
			UNION ALL
			-- Tables owning dependent standalone indexes need USAGE and CREATE.
			-- Exclude only owning p/u/x constraints; standalone UNIQUE indexes
			-- referenced by FKs must also be rebuilt.
			SELECT pg_catalog.format('%I.%I', tbl_ns.nspname, tbl.relname),
				tbl.relowner, tbl.relnamespace, true
			FROM pg_catalog.pg_class AS idx
			JOIN pg_catalog.pg_index AS ix ON ix.indexrelid = idx.oid
			JOIN pg_catalog.pg_class AS tbl ON tbl.oid = ix.indrelid
			JOIN pg_catalog.pg_namespace AS tbl_ns ON tbl_ns.oid = tbl.relnamespace
			WHERE idx.relkind IN ('i', 'I')
			  AND tbl.relkind IN ('r', 'p')
			  AND tbl.relpersistence <> 't'
			  AND NOT EXISTS (
				SELECT 1 FROM pg_catalog.pg_constraint AS con
				WHERE con.conindid = idx.oid AND con.contype IN ('p', 'u', 'x'))
			  AND (
				EXISTS (
					SELECT 1 FROM pg_catalog.pg_depend AS d
					WHERE d.classid = 'pg_catalog.pg_class'::regclass
					  AND d.objid = idx.oid AND d.objsubid = 0
					  AND ((d.refclassid = 'pg_catalog.pg_type'::regclass AND d.refobjid = ANY(type_oids))
						OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = ANY(composite_relids))
						OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = proc.attrelid
							AND (d.refobjsubid = 0 OR d.refobjsubid = proc.attnum))
						OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjsubid > 0
							AND EXISTS (
								SELECT 1 FROM pg_catalog.pg_attribute AS ca
								WHERE ca.attrelid = d.refobjid AND ca.attnum = d.refobjsubid
								  AND ca.atttypid = ANY(type_oids)
								  AND ca.attnum > 0 AND NOT ca.attisdropped))))
				OR EXISTS (
					SELECT 1 FROM pg_catalog.unnest(ix.indkey) AS key(attnum)
					JOIN pg_catalog.pg_attribute AS ca
					  ON ca.attrelid = ix.indrelid AND ca.attnum = key.attnum
					WHERE ca.atttypid = ANY(type_oids)
					  AND key.attnum > 0 AND NOT ca.attisdropped))
			UNION ALL
			-- Tables owning dependent constraints need USAGE (and CREATE for p/u/x).
			SELECT dc.obj_label, dc.owner_oid, dc.schema_oid, (dc.contype IN ('p', 'u', 'x'))
			FROM dep_constraints AS dc
			UNION ALL
			-- Dependent FK constraints also need USAGE on the referenced table schema.
			-- Restrict to root constraints actually recreated; child partition FKs are
			-- regenerated internally by PostgreSQL.
			SELECT dc.obj_label, dc.owner_oid, ref_tbl.relnamespace, false
			FROM dep_constraints AS dc
			JOIN pg_catalog.pg_class AS ref_tbl ON ref_tbl.oid = dc.confrelid
			WHERE dc.contype = 'f'
			  AND dc.conparentid = 0 AND dc.coninhcount = 0
			UNION ALL
			-- Dependent unpopulated materialized views with indexes need USAGE and CREATE
			-- (recursing across view chains just like Preflight 12).
			SELECT pg_catalog.format('%I.%I', ns.nspname, vc.relname),
				vc.relowner, vc.relnamespace, true
			FROM (
				WITH RECURSIVE dv(view_oid, path) AS (
					SELECT DISTINCT view_class.oid, ARRAY[view_class.oid]
					FROM pg_catalog.pg_class AS view_class
					WHERE view_class.relkind IN ('v', 'm')
					  AND view_class.relpersistence <> 't'
					  AND (
						EXISTS (
							SELECT 1 FROM pg_catalog.pg_attribute AS a
							WHERE a.attrelid = view_class.oid
							  AND a.atttypid = ANY(type_oids)
							  AND a.attnum > 0 AND NOT a.attisdropped)
						OR EXISTS (
							SELECT 1 FROM pg_catalog.pg_rewrite AS rw
							JOIN pg_catalog.pg_depend AS d
							  ON d.classid = 'pg_catalog.pg_rewrite'::regclass AND d.objid = rw.oid
							WHERE rw.ev_class = view_class.oid
							  AND ((d.refclassid = 'pg_catalog.pg_type'::regclass AND d.refobjid = ANY(type_oids))
								OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = ANY(composite_relids))
								OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = proc.attrelid
									AND (d.refobjsubid = 0 OR d.refobjsubid = proc.attnum))
								OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND EXISTS (
									SELECT 1 FROM pg_catalog.pg_attribute AS a
									WHERE a.attrelid = d.refobjid
									  AND a.atttypid = ANY(type_oids)
									  AND a.attnum > 0 AND NOT a.attisdropped
									  AND (d.refobjsubid = 0 OR d.refobjsubid = a.attnum)))
								OR (d.refclassid = 'pg_catalog.pg_proc'::regclass AND EXISTS (
									SELECT 1 FROM pg_catalog.pg_proc AS p
									WHERE p.oid = d.refobjid AND (
										p.prorettype = ANY(type_oids)
										OR EXISTS (
											SELECT 1 FROM pg_catalog.unnest(p.proargtypes) AS arg(type_oid)
											WHERE arg.type_oid = ANY(type_oids))))))))
					UNION ALL
					SELECT dependent.oid, parent.path || dependent.oid
					FROM dv AS parent
					JOIN pg_catalog.pg_class AS parent_vc ON parent_vc.oid = parent.view_oid
					JOIN pg_catalog.pg_depend AS d
					  ON (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = parent.view_oid)
					  OR (d.refclassid = 'pg_catalog.pg_type'::regclass
					      AND d.refobjid IN (parent_vc.reltype, (SELECT t.typarray FROM pg_catalog.pg_type AS t WHERE t.oid = parent_vc.reltype)))
					JOIN pg_catalog.pg_rewrite AS rw
					  ON d.classid = 'pg_catalog.pg_rewrite'::regclass AND d.objid = rw.oid
					JOIN pg_catalog.pg_class AS dependent ON dependent.oid = rw.ev_class
					WHERE dependent.relkind IN ('v', 'm') AND rw.ev_type = '1'
					  AND dependent.relpersistence <> 't'
					  AND NOT dependent.oid = ANY(parent.path)
				)
				SELECT DISTINCT view_oid FROM dv
			) AS all_dv
			JOIN pg_catalog.pg_class AS vc ON vc.oid = all_dv.view_oid
			JOIN pg_catalog.pg_namespace AS ns ON ns.oid = vc.relnamespace
			WHERE vc.relkind = 'm'
			  AND NOT vc.relispopulated
			  AND vc.relpersistence <> 't'
			  AND EXISTS (
				SELECT 1 FROM pg_catalog.pg_index AS ix WHERE ix.indrelid = vc.oid)
			UNION ALL
			-- Domains in type_oids with CHECK constraints need USAGE on their schema.
			SELECT pg_catalog.format('%I.%I', ns.nspname, typ.typname),
				typ.typowner, typ.typnamespace, false
			FROM pg_catalog.pg_constraint AS con
			JOIN pg_catalog.pg_type AS typ ON typ.oid = con.contypid
			JOIN pg_catalog.pg_namespace AS ns ON ns.oid = typ.typnamespace
			WHERE con.contype = 'c' AND con.contypid = ANY(type_oids)
		), agg_privs AS (
			SELECT rp.obj_label, rp.owner_oid, rp.schema_oid,
				pg_catalog.bool_or(rp.need_create) AS need_create
			FROM required_privs AS rp
			GROUP BY rp.obj_label, rp.owner_oid, rp.schema_oid
		), missing_privs AS (
			SELECT ap.obj_label,
				pg_catalog.pg_get_userbyid(ap.owner_oid) AS owner_name,
				sn.nspname AS schema_name,
				pg_catalog.concat_ws(', ',
					CASE WHEN NOT pg_catalog.has_schema_privilege(ap.owner_oid, ap.schema_oid, 'USAGE')
						THEN 'USAGE' END,
					CASE WHEN ap.need_create
						AND NOT pg_catalog.has_schema_privilege(ap.owner_oid, ap.schema_oid, 'CREATE')
						THEN 'CREATE' END) AS priv_list
			FROM agg_privs AS ap
			JOIN pg_catalog.pg_namespace AS sn ON sn.oid = ap.schema_oid
		)
		SELECT pg_catalog.string_agg(
			pg_catalog.format('%s (owner %I, needs GRANT %s ON SCHEMA %I TO %I)',
				mp.obj_label, mp.owner_name, mp.priv_list, mp.schema_name, mp.owner_name),
			', ' ORDER BY mp.obj_label, mp.schema_name, mp.owner_name)
		INTO detail
		FROM missing_privs AS mp
		WHERE mp.priv_list <> '';
		IF detail IS NOT NULL THEN
			RAISE EXCEPTION 'Cannot upgrade TopoGeometry because object owners lack required schema privileges: %', detail
				USING ERRCODE = '55000',
					HINT = 'Grant the listed schema privileges before upgrading; you can revoke them afterward.';
		END IF;

		-- Preflight 14b: verify referencing table owners hold REFERENCES on
		-- referenced columns of every dependent foreign key recreated on upgrade.
		SELECT pg_catalog.string_agg(
			pg_catalog.format('%I.%I (owner %I, needs GRANT REFERENCES (%s) ON TABLE %I.%I TO %I)',
				c_ns.nspname, c.relname,
				pg_catalog.pg_get_userbyid(c.relowner),
				missing.cols,
				r_ns.nspname, r.relname,
				pg_catalog.pg_get_userbyid(c.relowner)),
			', ' ORDER BY c_ns.nspname, c.relname, r_ns.nspname, r.relname)
		INTO detail
		FROM (
			SELECT con.conrelid, con.confrelid,
				pg_catalog.string_agg(DISTINCT pg_catalog.quote_ident(a.attname), ', ' ORDER BY pg_catalog.quote_ident(a.attname)) AS cols
			FROM pg_catalog.pg_constraint AS con
			JOIN pg_catalog.pg_class AS tbl ON tbl.oid = con.conrelid
			JOIN pg_catalog.unnest(con.confkey) AS ref_key(attnum) ON true
			JOIN pg_catalog.pg_attribute AS a
			  ON a.attrelid = con.confrelid AND a.attnum = ref_key.attnum
			WHERE tbl.relkind IN ('r', 'p')
			  AND tbl.relpersistence <> 't'
			  AND con.contype = 'f'
			  AND con.conparentid = 0 AND con.coninhcount = 0
			  AND NOT pg_catalog.has_column_privilege(tbl.relowner, con.confrelid, ref_key.attnum, 'REFERENCES')
			  AND (
				EXISTS (
					SELECT 1 FROM pg_catalog.unnest(con.conkey) AS key(attnum)
					JOIN pg_catalog.pg_attribute AS ca
					  ON ca.attrelid = con.conrelid AND ca.attnum = key.attnum
					WHERE ca.atttypid = ANY(type_oids) AND ca.attnum > 0 AND NOT ca.attisdropped)
				OR EXISTS (
					SELECT 1 FROM pg_catalog.unnest(con.confkey) AS key(attnum)
					JOIN pg_catalog.pg_attribute AS ca
					  ON ca.attrelid = con.confrelid AND ca.attnum = key.attnum
					WHERE ca.atttypid = ANY(type_oids) AND ca.attnum > 0 AND NOT ca.attisdropped)
				OR (con.conindid <> 0 AND EXISTS (
					SELECT 1 FROM pg_catalog.pg_index AS ix
					JOIN pg_catalog.unnest(ix.indkey) AS key(attnum) ON true
					JOIN pg_catalog.pg_attribute AS ca
					  ON ca.attrelid = ix.indrelid AND ca.attnum = key.attnum
					WHERE ix.indexrelid = con.conindid
					  AND ca.atttypid = ANY(type_oids) AND ca.attnum > 0 AND NOT ca.attisdropped))
				OR EXISTS (
					SELECT 1 FROM pg_catalog.pg_depend AS cd
					WHERE ((cd.classid = 'pg_catalog.pg_constraint'::regclass AND cd.objid = con.oid)
						OR (con.conindid <> 0 AND cd.classid = 'pg_catalog.pg_class'::regclass AND cd.objid = con.conindid))
					  AND ((cd.refclassid = 'pg_catalog.pg_type'::regclass AND cd.refobjid = ANY(type_oids))
						OR (cd.refclassid = 'pg_catalog.pg_class'::regclass AND cd.refobjid = ANY(composite_relids))
						OR (cd.refclassid = 'pg_catalog.pg_class'::regclass AND cd.refobjid = proc.attrelid
							AND (cd.refobjsubid = 0 OR cd.refobjsubid = proc.attnum)))))
			GROUP BY con.conrelid, con.confrelid
		) AS missing
		JOIN pg_catalog.pg_class AS c ON c.oid = missing.conrelid
		JOIN pg_catalog.pg_namespace AS c_ns ON c_ns.oid = c.relnamespace
		JOIN pg_catalog.pg_class AS r ON r.oid = missing.confrelid
		JOIN pg_catalog.pg_namespace AS r_ns ON r_ns.oid = r.relnamespace;
		IF detail IS NOT NULL THEN
			RAISE EXCEPTION 'Cannot upgrade TopoGeometry because referencing table owners lack REFERENCES privileges: %', detail
				USING ERRCODE = '55000',
					HINT = 'Grant the listed REFERENCES privileges before upgrading; you can revoke them afterward.';
		END IF;

		-- Preflight 14c: refuse dependent constraints whose internal triggers were
		-- customized (e.g. disabled or set to ALWAYS/REPLICA), since recreating
		-- the constraint resets internal trigger modes.
		SELECT pg_catalog.string_agg(DISTINCT
			pg_catalog.format('%I on %I.%I', con.conname, ns.nspname, c.relname),
			', ' ORDER BY pg_catalog.format('%I on %I.%I', con.conname, ns.nspname, c.relname))
		INTO detail
		FROM pg_catalog.pg_constraint AS con
		JOIN pg_catalog.pg_class AS c ON c.oid = con.conrelid
		JOIN pg_catalog.pg_namespace AS ns ON ns.oid = c.relnamespace
		WHERE c.relkind IN ('r', 'p')
		  AND (c.relpersistence <> 't'
		       OR c.relnamespace = pg_catalog.pg_my_temp_schema())
		  AND con.contype IN ('f', 'p', 'u', 'x')
		  AND EXISTS (
			SELECT 1 FROM pg_catalog.pg_trigger AS tg
			WHERE tg.tgconstraint = con.oid AND tg.tgenabled <> 'O')
		  AND (
			EXISTS (
				SELECT 1 FROM pg_catalog.unnest(con.conkey) AS key(attnum)
				JOIN pg_catalog.pg_attribute AS a
				  ON a.attrelid = con.conrelid AND a.attnum = key.attnum
				WHERE a.atttypid = ANY(type_oids) AND a.attnum > 0 AND NOT a.attisdropped)
			OR (con.contype = 'f' AND EXISTS (
				SELECT 1 FROM pg_catalog.unnest(con.confkey) AS key(attnum)
				JOIN pg_catalog.pg_attribute AS a
				  ON a.attrelid = con.confrelid AND a.attnum = key.attnum
				WHERE a.atttypid = ANY(type_oids) AND a.attnum > 0 AND NOT a.attisdropped))
			OR (con.conindid <> 0 AND EXISTS (
				SELECT 1 FROM pg_catalog.pg_index AS ix
				JOIN pg_catalog.unnest(ix.indkey) AS key(attnum) ON true
				JOIN pg_catalog.pg_attribute AS a
				  ON a.attrelid = ix.indrelid AND a.attnum = key.attnum
				WHERE ix.indexrelid = con.conindid
				  AND a.atttypid = ANY(type_oids) AND a.attnum > 0 AND NOT a.attisdropped))
			OR EXISTS (
				SELECT 1 FROM pg_catalog.pg_depend AS cd
				WHERE ((cd.classid = 'pg_catalog.pg_constraint'::regclass AND cd.objid = con.oid)
					OR (con.conindid <> 0 AND cd.classid = 'pg_catalog.pg_class'::regclass AND cd.objid = con.conindid))
				  AND ((cd.refclassid = 'pg_catalog.pg_type'::regclass AND cd.refobjid = ANY(type_oids))
					OR (cd.refclassid = 'pg_catalog.pg_class'::regclass AND cd.refobjid = ANY(composite_relids))
					OR (cd.refclassid = 'pg_catalog.pg_class'::regclass AND cd.refobjid = proc.attrelid
						AND (cd.refobjsubid = 0 OR cd.refobjsubid = proc.attnum)))));
		IF detail IS NOT NULL THEN
			RAISE EXCEPTION 'Cannot upgrade TopoGeometry while dependent constraints have non-default internal trigger modes: %', detail
				USING ERRCODE = '55000';
		END IF;

		-- Preflight 14d: refuse dependent partitioned FKs whose validation or
		-- enforcement state differs from their parent constraint, since only
		-- the root definition is replayed.
		SELECT pg_catalog.string_agg(DISTINCT
			pg_catalog.format('%I on %I.%I', con.conname, ns.nspname, c.relname),
			', ' ORDER BY pg_catalog.format('%I on %I.%I', con.conname, ns.nspname, c.relname))
		INTO detail
		FROM pg_catalog.pg_constraint AS con
		JOIN pg_catalog.pg_constraint AS parent_con ON parent_con.oid = con.conparentid
		JOIN pg_catalog.pg_class AS c ON c.oid = con.conrelid
		JOIN pg_catalog.pg_namespace AS ns ON ns.oid = c.relnamespace
		WHERE c.relkind IN ('r', 'p')
		  AND (c.relpersistence <> 't'
		       OR c.relnamespace = pg_catalog.pg_my_temp_schema())
		  AND con.contype = 'f'
		  AND (con.convalidated IS DISTINCT FROM parent_con.convalidated
			OR (pg_catalog.to_jsonb(con) -> 'conenforced')
				IS DISTINCT FROM (pg_catalog.to_jsonb(parent_con) -> 'conenforced'))
		  AND (
			EXISTS (
				SELECT 1 FROM pg_catalog.unnest(con.conkey) AS key(attnum)
				JOIN pg_catalog.pg_attribute AS a
				  ON a.attrelid = con.conrelid AND a.attnum = key.attnum
				WHERE a.atttypid = ANY(type_oids) AND a.attnum > 0 AND NOT a.attisdropped)
			OR EXISTS (
				SELECT 1 FROM pg_catalog.unnest(con.confkey) AS key(attnum)
				JOIN pg_catalog.pg_attribute AS a
				  ON a.attrelid = con.confrelid AND a.attnum = key.attnum
				WHERE a.atttypid = ANY(type_oids) AND a.attnum > 0 AND NOT a.attisdropped)
			OR (con.conindid <> 0 AND EXISTS (
				SELECT 1 FROM pg_catalog.pg_index AS ix
				JOIN pg_catalog.unnest(ix.indkey) AS key(attnum) ON true
				JOIN pg_catalog.pg_attribute AS a
				  ON a.attrelid = ix.indrelid AND a.attnum = key.attnum
				WHERE ix.indexrelid = con.conindid
				  AND a.atttypid = ANY(type_oids) AND a.attnum > 0 AND NOT a.attisdropped))
			OR EXISTS (
				SELECT 1 FROM pg_catalog.pg_depend AS cd
				WHERE ((cd.classid = 'pg_catalog.pg_constraint'::regclass AND cd.objid = con.oid)
					OR (con.conindid <> 0 AND cd.classid = 'pg_catalog.pg_class'::regclass AND cd.objid = con.conindid))
				  AND ((cd.refclassid = 'pg_catalog.pg_type'::regclass AND cd.refobjid = ANY(type_oids))
					OR (cd.refclassid = 'pg_catalog.pg_class'::regclass AND cd.refobjid = ANY(composite_relids))
					OR (cd.refclassid = 'pg_catalog.pg_class'::regclass AND cd.refobjid = proc.attrelid
						AND (cd.refobjsubid = 0 OR cd.refobjsubid = proc.attnum)))));
		IF detail IS NOT NULL THEN
			RAISE EXCEPTION 'Cannot upgrade TopoGeometry while partitioned foreign keys have mixed validation or enforcement states across partitions: %', detail
				USING ERRCODE = '55000',
					HINT = 'Validate or unify the listed foreign key constraints across partitions before upgrading.';
		END IF;

		-- Lock all affected carrier tables (and non-carrier tables holding
		-- dependent constraints/indexes/triggers/defaults) in inheritance depth order.
		FOR carrier IN
			WITH RECURSIVE rel_depth(rel_oid, depth) AS (
				SELECT c.oid, 0
				FROM pg_catalog.pg_class AS c
				WHERE c.relkind IN ('r', 'p')
				  AND (c.relpersistence <> 't'
				       OR c.relnamespace = pg_catalog.pg_my_temp_schema())
				  AND NOT EXISTS (SELECT 1 FROM pg_catalog.pg_inherits AS i WHERE i.inhrelid = c.oid)
				UNION ALL
				SELECT i.inhrelid, rd.depth + 1
				FROM rel_depth AS rd
				JOIN pg_catalog.pg_inherits AS i ON i.inhparent = rd.rel_oid
			), rel_depth_max AS (
				SELECT rel_oid, pg_catalog.max(depth) AS depth
				FROM rel_depth GROUP BY rel_oid
			), target_rels(rel_oid) AS (
				SELECT pg_catalog.unnest(carrier_relids)
				UNION
				SELECT con.conrelid
				FROM pg_catalog.pg_constraint AS con
				JOIN pg_catalog.pg_depend AS d
				  ON d.classid = 'pg_catalog.pg_constraint'::regclass AND d.objid = con.oid
				WHERE con.conrelid <> 0
				  AND ((d.refclassid = 'pg_catalog.pg_type'::regclass AND d.refobjid = ANY(type_oids))
					OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = ANY(composite_relids))
					OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = proc.attrelid
						AND (d.refobjsubid = 0 OR d.refobjsubid = proc.attnum)))
				UNION
				SELECT ix.indrelid
				FROM pg_catalog.pg_index AS ix
				JOIN pg_catalog.pg_depend AS d
				  ON d.classid = 'pg_catalog.pg_class'::regclass AND d.objid = ix.indexrelid AND d.objsubid = 0
				WHERE (d.refclassid = 'pg_catalog.pg_type'::regclass AND d.refobjid = ANY(type_oids))
				   OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = ANY(composite_relids))
				   OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = proc.attrelid
					AND (d.refobjsubid = 0 OR d.refobjsubid = proc.attnum))
				UNION
				SELECT tg.tgrelid
				FROM pg_catalog.pg_trigger AS tg
				JOIN pg_catalog.pg_depend AS d
				  ON d.classid = 'pg_catalog.pg_trigger'::regclass AND d.objid = tg.oid
				WHERE NOT tg.tgisinternal
				  AND ((d.refclassid = 'pg_catalog.pg_type'::regclass AND d.refobjid = ANY(type_oids))
					OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = ANY(composite_relids))
					OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = proc.attrelid
						AND (d.refobjsubid = 0 OR d.refobjsubid = proc.attnum)))
				UNION
				SELECT ad.adrelid
				FROM pg_catalog.pg_attrdef AS ad
				JOIN pg_catalog.pg_depend AS d
				  ON d.classid = 'pg_catalog.pg_attrdef'::regclass AND d.objid = ad.oid
				WHERE (d.refclassid = 'pg_catalog.pg_type'::regclass AND d.refobjid = ANY(type_oids))
				   OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = ANY(composite_relids))
				   OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = proc.attrelid
					AND (d.refobjsubid = 0 OR d.refobjsubid = proc.attnum))
			)
			SELECT c.oid, n.nspname, c.relname, COALESCE(rdm.depth, 0) AS depth
			FROM target_rels AS tr
			JOIN pg_catalog.pg_class AS c ON c.oid = tr.rel_oid
			JOIN pg_catalog.pg_namespace AS n ON n.oid = c.relnamespace
			LEFT JOIN rel_depth_max AS rdm ON rdm.rel_oid = c.oid
			WHERE c.relkind IN ('r', 'p')
			  AND (c.relpersistence <> 't'
			       OR c.relnamespace = pg_catalog.pg_my_temp_schema())
			ORDER BY COALESCE(rdm.depth, 0), c.oid
		LOOP
			EXECUTE pg_catalog.format(
				'LOCK TABLE ONLY %I.%I IN ACCESS EXCLUSIVE MODE',
				carrier.nspname, carrier.relname);
		END LOOP;

		IF lock_pass = 1 THEN
			EXECUTE pg_catalog.format(
				'ALTER TYPE topology.%I RENAME ATTRIBUTE %I TO pgis_upgrade_cache_flush',
				type_name, attr_name);
			EXECUTE pg_catalog.format(
				'ALTER TYPE topology.%I RENAME ATTRIBUTE pgis_upgrade_cache_flush TO %I',
				type_name, attr_name);
		END IF;
	END LOOP;

	-- Dropping a root trigger also drops every partition clone.
	-- CREATE TRIGGER recreates all of them enabled, without comments.
	WITH RECURSIVE dependent_triggers(trigger_oid, root_oid) AS (
		SELECT tg.oid, tg.oid
		FROM pg_catalog.pg_trigger AS tg
		JOIN pg_catalog.pg_class AS c ON c.oid = tg.tgrelid
		WHERE c.relkind IN ('r', 'p')
		  AND (c.relpersistence <> 't'
		       OR c.relnamespace = pg_catalog.pg_my_temp_schema())
		  AND NOT tg.tgisinternal
		  AND tg.tgparentid = 0
		  AND tg.tgconstraint = 0
		  AND EXISTS (
			SELECT 1 FROM pg_catalog.pg_depend AS d
			WHERE d.classid = 'pg_catalog.pg_trigger'::regclass AND d.objid = tg.oid
			  AND ((d.refclassid = 'pg_catalog.pg_type'::regclass AND d.refobjid = ANY(type_oids))
				OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = ANY(composite_relids))
				OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = proc.attrelid
					AND (d.refobjsubid = 0 OR d.refobjsubid = proc.attnum))
				OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjsubid > 0
					AND EXISTS (
						SELECT 1 FROM pg_catalog.pg_attribute AS a
						WHERE a.attrelid = d.refobjid AND a.attnum = d.refobjsubid
						  AND a.atttypid = ANY(type_oids)
						  AND a.attnum > 0 AND NOT a.attisdropped))))
		UNION ALL
		SELECT tg.oid, parent.root_oid
		FROM dependent_triggers AS parent
		JOIN pg_catalog.pg_trigger AS tg ON tg.tgparentid = parent.trigger_oid
	), renamed AS (
		-- PostgreSQL 14 allows each clone to have its own name. Recreate
		-- the whole family under a temporary name to allow name swaps
		-- and unrelated triggers using the root name on a partition.
		SELECT DISTINCT dt.root_oid
		FROM dependent_triggers AS dt
		JOIN pg_catalog.pg_trigger AS tg ON tg.oid = dt.trigger_oid
		JOIN pg_catalog.pg_trigger AS root ON root.oid = dt.root_oid
		WHERE tg.tgname <> root.tgname
	)
	SELECT pg_catalog.jsonb_agg(pg_catalog.jsonb_build_object(
		'schema_name', ns.nspname,
		'table_name', c.relname,
		'trigger_name', tg.tgname,
		'trigger_oid', tg.oid,
		'is_root', dt.trigger_oid = dt.root_oid,
		'temp_name', CASE WHEN renamed.root_oid IS NOT NULL THEN
			pg_catalog.format('pgis_upgrade_%s', dt.root_oid) END,
		'tgenabled', tg.tgenabled,
		'comment', pg_catalog.obj_description(tg.oid, 'pg_trigger'))
		ORDER BY ns.nspname, c.relname, tg.tgname)
	INTO trigger_rows
	FROM dependent_triggers AS dt
	JOIN pg_catalog.pg_trigger AS tg ON tg.oid = dt.trigger_oid
	JOIN pg_catalog.pg_class AS c ON c.oid = tg.tgrelid
	JOIN pg_catalog.pg_namespace AS ns ON ns.oid = c.relnamespace
	LEFT JOIN renamed ON renamed.root_oid = dt.root_oid
	WHERE dt.trigger_oid = dt.root_oid OR renamed.root_oid IS NOT NULL OR tg.tgenabled <> 'O'
	   OR pg_catalog.obj_description(tg.oid, 'pg_trigger') IS NOT NULL;

	-- An older cluster may have been upgraded with divergent clone
	-- names. Since PostgreSQL 15 they cannot be renamed independently.
	IF server_ver >= 150000 THEN
		SELECT pg_catalog.string_agg(pg_catalog.format('%I on %I.%I',
			trigger_name, schema_name, table_name), ', ')
		INTO detail
		FROM pg_catalog.jsonb_to_recordset(trigger_rows)
		AS t(schema_name text, table_name text, trigger_name text, is_root boolean, temp_name text)
		WHERE is_root AND temp_name IS NOT NULL;
		IF detail IS NOT NULL THEN
			RAISE EXCEPTION 'Cannot upgrade TopoGeometry with independently renamed partition triggers: %', detail
				USING ERRCODE = '55000';
		END IF;
	END IF;

	-- Capture and drop domain CHECK constraints on contained_types.
	SELECT pg_catalog.jsonb_agg(pg_catalog.jsonb_build_object(
		'schema_name', ns.nspname,
		'domain_name', typ.typname,
		'owner_oid', typ.typowner,
		'constraint_name', con.conname,
		'constraint_definition', pg_catalog.pg_get_constraintdef(con.oid),
		'convalidated', con.convalidated,
		'comment', pg_catalog.obj_description(con.oid, 'pg_constraint'))
		ORDER BY ns.nspname, typ.typname, con.conname)
	INTO domain_constraint_rows
	FROM pg_catalog.pg_constraint AS con
	JOIN pg_catalog.pg_type AS typ ON typ.oid = con.contypid
	JOIN pg_catalog.pg_namespace AS ns ON ns.oid = typ.typnamespace
	WHERE con.contype = 'c' AND con.contypid = ANY(type_oids);

	FOR domain_constraint_row IN
		SELECT * FROM pg_catalog.jsonb_to_recordset(
			COALESCE(domain_constraint_rows, '[]'::jsonb))
		AS d(schema_name text, domain_name text, constraint_name text)
	LOOP
		EXECUTE pg_catalog.format('ALTER DOMAIN %I.%I DROP CONSTRAINT %I',
			domain_constraint_row.schema_name, domain_constraint_row.domain_name,
			domain_constraint_row.constraint_name);
	END LOOP;

	-- Capture and drop domain DEFAULTs on contained_types.
	SELECT pg_catalog.jsonb_agg(pg_catalog.jsonb_build_object(
		'schema_name', ns.nspname,
		'domain_name', typ.typname,
		'default_expression', pg_catalog.pg_get_expr(typ.typdefaultbin, 0))
		ORDER BY ns.nspname, typ.typname)
	INTO domain_default_rows
	FROM pg_catalog.pg_type AS typ
	JOIN pg_catalog.pg_namespace AS ns ON ns.oid = typ.typnamespace
	WHERE typ.oid = ANY(type_oids)
	  AND typ.typtype = 'd'
	  AND typ.typdefaultbin IS NOT NULL;

	FOR domain_default_row IN
		SELECT * FROM pg_catalog.jsonb_to_recordset(
			COALESCE(domain_default_rows, '[]'::jsonb))
		AS d(schema_name text, domain_name text)
	LOOP
		EXECUTE pg_catalog.format('ALTER DOMAIN %I.%I DROP DEFAULT',
			domain_default_row.schema_name, domain_default_row.domain_name);
	END LOOP;

	-- 5(a) Capture dependent views and materialized views in dependency closure.
	WITH RECURSIVE dependent_views(view_oid, depth, path) AS (
		SELECT DISTINCT view_class.oid, 0, ARRAY[view_class.oid]
		FROM pg_catalog.pg_class AS view_class
		WHERE view_class.relkind IN ('v', 'm')
		  AND (view_class.relpersistence <> 't'
		       OR view_class.relnamespace = pg_catalog.pg_my_temp_schema())
		  AND NOT EXISTS (
			SELECT 1 FROM pg_catalog.pg_depend AS ed
			WHERE ed.classid = 'pg_catalog.pg_class'::regclass
			  AND ed.objid = view_class.oid
			  AND ed.refclassid = 'pg_catalog.pg_extension'::regclass
			  AND ed.deptype = 'e')
		  AND (
			EXISTS (
				SELECT 1 FROM pg_catalog.pg_attribute AS a
				WHERE a.attrelid = view_class.oid
				  AND a.atttypid = ANY(type_oids)
				  AND a.attnum > 0 AND NOT a.attisdropped)
			OR EXISTS (
				SELECT 1 FROM pg_catalog.pg_rewrite AS rw
				JOIN pg_catalog.pg_depend AS d
				  ON d.classid = 'pg_catalog.pg_rewrite'::regclass AND d.objid = rw.oid
				WHERE rw.ev_class = view_class.oid
				  AND ((d.refclassid = 'pg_catalog.pg_type'::regclass AND d.refobjid = ANY(type_oids))
					OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = ANY(composite_relids))
					OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = proc.attrelid
						AND (d.refobjsubid = 0 OR d.refobjsubid = proc.attnum))
					OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND EXISTS (
						SELECT 1 FROM pg_catalog.pg_attribute AS a
						WHERE a.attrelid = d.refobjid
						  AND a.atttypid = ANY(type_oids)
						  AND a.attnum > 0 AND NOT a.attisdropped
						  AND (d.refobjsubid = 0 OR d.refobjsubid = a.attnum)))
					OR (d.refclassid = 'pg_catalog.pg_proc'::regclass AND EXISTS (
						SELECT 1 FROM pg_catalog.pg_proc AS p
						WHERE p.oid = d.refobjid AND (
							p.prorettype = ANY(type_oids)
							OR EXISTS (
								SELECT 1 FROM pg_catalog.unnest(p.proargtypes) AS arg(type_oid)
								WHERE arg.type_oid = ANY(type_oids))))))))
		UNION ALL
		SELECT dependent.oid, parent.depth + 1, parent.path || dependent.oid
		FROM dependent_views AS parent
		JOIN pg_catalog.pg_class AS parent_vc ON parent_vc.oid = parent.view_oid
		JOIN pg_catalog.pg_depend AS d
		  ON (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = parent.view_oid)
		  OR (d.refclassid = 'pg_catalog.pg_type'::regclass
		      AND d.refobjid IN (parent_vc.reltype, (SELECT t.typarray FROM pg_catalog.pg_type AS t WHERE t.oid = parent_vc.reltype)))
		JOIN pg_catalog.pg_rewrite AS rw
		  ON d.classid = 'pg_catalog.pg_rewrite'::regclass AND d.objid = rw.oid
		JOIN pg_catalog.pg_class AS dependent ON dependent.oid = rw.ev_class
		WHERE dependent.relkind IN ('v', 'm') AND rw.ev_type = '1'
		  AND (dependent.relpersistence <> 't'
		       OR dependent.relnamespace = pg_catalog.pg_my_temp_schema())
		  AND NOT EXISTS (
			SELECT 1 FROM pg_catalog.pg_depend AS ed
			WHERE ed.classid = 'pg_catalog.pg_class'::regclass
			  AND ed.objid = dependent.oid
			  AND ed.refclassid = 'pg_catalog.pg_extension'::regclass
			  AND ed.deptype = 'e')
		  AND NOT dependent.oid = ANY(parent.path)
	), view_depth AS (
		SELECT view_oid, pg_catalog.max(depth) AS depth
		FROM dependent_views GROUP BY view_oid
	)
	SELECT pg_catalog.jsonb_agg(pg_catalog.jsonb_build_object(
		'oid', c.oid,
		'relkind', c.relkind,
		'schema_name', ns.nspname,
		'view_name', c.relname,
		'view_definition', pg_catalog.rtrim(pg_catalog.pg_get_viewdef(c.oid, true), E'; \t\r\n'),
		'column_names', ARRAY(SELECT a.attname FROM pg_catalog.pg_attribute AS a
			WHERE a.attrelid = c.oid AND a.attnum > 0 AND NOT a.attisdropped
			ORDER BY a.attnum),
		'owner_name', pg_catalog.pg_get_userbyid(c.relowner),
		'owner_oid', c.relowner,
		'acl', c.relacl::text,
		'comment', pg_catalog.obj_description(c.oid, 'pg_class'),
		'column_acls', (SELECT pg_catalog.jsonb_agg(pg_catalog.jsonb_build_object(
			'column_name', a.attname, 'acl', a.attacl::text) ORDER BY a.attnum)
			FROM pg_catalog.pg_attribute AS a
			WHERE a.attrelid = c.oid AND a.attnum > 0 AND NOT a.attisdropped
			  AND a.attacl IS NOT NULL),
		'column_comments', (SELECT pg_catalog.jsonb_agg(pg_catalog.jsonb_build_object(
			'column_name', a.attname, 'comment', pg_catalog.col_description(c.oid, a.attnum))
			ORDER BY a.attnum)
			FROM pg_catalog.pg_attribute AS a
			WHERE a.attrelid = c.oid AND a.attnum > 0 AND NOT a.attisdropped
			  AND pg_catalog.col_description(c.oid, a.attnum) IS NOT NULL),
		'options', c.reloptions,
		'tablespace_name', ts.spcname,
		'relispopulated', c.relispopulated,
		'matview_indexes', CASE WHEN c.relkind = 'm' THEN COALESCE((
			SELECT pg_catalog.jsonb_agg(pg_catalog.jsonb_build_object(
				'index_definition', pg_catalog.pg_get_indexdef(idx.oid),
				'index_schema', idx_ns.nspname,
				'index_name', idx.relname,
				'index_tablespace', idx_ts.spcname,
				'index_options', idx.reloptions,
				'is_clustered', ix.indisclustered,
				'comment', pg_catalog.obj_description(idx.oid, 'pg_class'),
				'column_stats', (SELECT pg_catalog.jsonb_agg(pg_catalog.jsonb_build_object(
					'attnum', ia.attnum, 'stattarget', ia.attstattarget) ORDER BY ia.attnum)
					FROM pg_catalog.pg_attribute AS ia
					WHERE ia.attrelid = idx.oid AND ia.attnum > 0
					  AND ia.attstattarget IS NOT NULL AND ia.attstattarget >= 0)
			) ORDER BY idx.oid)
			FROM pg_catalog.pg_index AS ix
			JOIN pg_catalog.pg_class AS idx ON idx.oid = ix.indexrelid
			JOIN pg_catalog.pg_namespace AS idx_ns ON idx_ns.oid = idx.relnamespace
			LEFT JOIN pg_catalog.pg_tablespace AS idx_ts ON idx_ts.oid = idx.reltablespace
			WHERE ix.indrelid = c.oid
		), '[]'::jsonb) ELSE '[]'::jsonb END,
		'depth', view_depth.depth)
		ORDER BY view_depth.depth DESC, c.oid)
	INTO view_rows
	FROM view_depth
	JOIN pg_catalog.pg_class AS c ON c.oid = view_depth.view_oid
	JOIN pg_catalog.pg_namespace AS ns ON ns.oid = c.relnamespace
	LEFT JOIN pg_catalog.pg_tablespace AS ts ON ts.oid = c.reltablespace;

	-- 5(e) Capture column defaults (both carrier/dependent table columns and
	-- dependent views before DROP VIEW removes them).
	WITH RECURSIVE rel_depth(rel_oid, depth) AS (
		SELECT c.oid, 0
		FROM pg_catalog.pg_class AS c
		WHERE c.relkind IN ('r', 'p')
		  AND (c.relpersistence <> 't'
		       OR c.relnamespace = pg_catalog.pg_my_temp_schema())
		  AND NOT EXISTS (SELECT 1 FROM pg_catalog.pg_inherits AS i WHERE i.inhrelid = c.oid)
		UNION ALL
		SELECT i.inhrelid, rd.depth + 1
		FROM rel_depth AS rd
		JOIN pg_catalog.pg_inherits AS i ON i.inhparent = rd.rel_oid
	), rel_depth_max AS (
		SELECT rel_oid, pg_catalog.max(depth) AS depth
		FROM rel_depth GROUP BY rel_oid
	), captured_views AS (
		SELECT v.oid AS view_oid
		FROM pg_catalog.jsonb_to_recordset(COALESCE(view_rows, '[]'::jsonb))
		AS v(oid oid, relkind text)
		WHERE v.relkind = 'v'
	)
	SELECT pg_catalog.jsonb_agg(pg_catalog.jsonb_build_object(
		'schema_name', n.nspname,
		'relation_name', c.relname,
		'relation_kind', c.relkind,
		'column_name', a.attname,
		'default_expression', pg_catalog.pg_get_expr(ad.adbin, ad.adrelid),
		'depth', COALESCE(rdm.depth, 0))
		ORDER BY COALESCE(rdm.depth, 0), n.nspname, c.relname, a.attnum)
	INTO default_rows
	FROM pg_catalog.pg_attrdef AS ad
	JOIN pg_catalog.pg_attribute AS a
	  ON a.attrelid = ad.adrelid AND a.attnum = ad.adnum
	JOIN pg_catalog.pg_class AS c ON c.oid = a.attrelid
	JOIN pg_catalog.pg_namespace AS n ON n.oid = c.relnamespace
	LEFT JOIN rel_depth_max AS rdm ON rdm.rel_oid = c.oid
	WHERE a.attgenerated = '' AND a.attnum > 0 AND NOT a.attisdropped
	  AND (
		(c.relkind = 'v' AND EXISTS (
			SELECT 1 FROM captured_views AS cv WHERE cv.view_oid = c.oid))
		OR (c.relkind IN ('r', 'p')
			AND (c.relpersistence <> 't'
			     OR c.relnamespace = pg_catalog.pg_my_temp_schema())
			AND (a.atttypid = ANY(type_oids)
				OR EXISTS (
					SELECT 1 FROM pg_catalog.pg_depend AS d
					WHERE d.classid = 'pg_catalog.pg_attrdef'::regclass AND d.objid = ad.oid
					  AND ((d.refclassid = 'pg_catalog.pg_type'::regclass AND d.refobjid = ANY(type_oids))
						OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = ANY(composite_relids))
						OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = proc.attrelid
							AND (d.refobjsubid = 0 OR d.refobjsubid = proc.attnum)))))));

	-- Drop dependent views and materialized views in reverse dependency order.
	FOR view_row IN
		SELECT * FROM pg_catalog.jsonb_to_recordset(COALESCE(view_rows, '[]'::jsonb))
		AS v(relkind text, schema_name text, view_name text, depth integer)
	LOOP
		EXECUTE pg_catalog.format('DROP %s %I.%I',
			CASE WHEN view_row.relkind = 'm' THEN 'MATERIALIZED VIEW' ELSE 'VIEW' END,
			view_row.schema_name, view_row.view_name);
	END LOOP;

	-- Drop table column defaults (ONLY on each relation so parent and local child
	-- overrides are cleared cleanly).
	FOR default_row IN
		SELECT * FROM pg_catalog.jsonb_to_recordset(COALESCE(default_rows, '[]'::jsonb))
		AS d(schema_name text, relation_name text, relation_kind text, column_name text, depth integer)
		WHERE relation_kind IN ('r', 'p')
		ORDER BY depth DESC, schema_name, relation_name, column_name
	LOOP
		EXECUTE pg_catalog.format('ALTER TABLE ONLY %I.%I ALTER COLUMN %I DROP DEFAULT',
			default_row.schema_name, default_row.relation_name, default_row.column_name);
	END LOOP;

	-- 5(b) Deparse after renaming so PostgreSQL quotes the temporary
	-- trigger name and the rest of the definition remains unchanged.
	FOR trigger_row IN
		SELECT * FROM pg_catalog.jsonb_to_recordset(trigger_rows)
		AS t(schema_name text, table_name text, trigger_name text,
			trigger_oid oid, is_root boolean, temp_name text)
		WHERE is_root
	LOOP
		IF trigger_row.temp_name IS NOT NULL THEN
			EXECUTE pg_catalog.format('ALTER TRIGGER %I ON %I.%I RENAME TO %I',
				trigger_row.trigger_name, trigger_row.schema_name,
				trigger_row.table_name, trigger_row.temp_name);
		END IF;
		trigger_defs := pg_catalog.array_append(trigger_defs,
			pg_catalog.pg_get_triggerdef(trigger_row.trigger_oid));
		EXECUTE pg_catalog.format('DROP TRIGGER %I ON %I.%I',
			COALESCE(trigger_row.temp_name, trigger_row.trigger_name),
			trigger_row.schema_name, trigger_row.table_name);
	END LOOP;

	-- 5(c) Capture and drop dependent constraints (c, p, u, f, x).
	WITH RECURSIVE relation_depth(rel_oid, depth) AS (
		SELECT c.oid, 0
		FROM pg_catalog.pg_class AS c
		WHERE c.relkind IN ('r', 'p')
		  AND (c.relpersistence <> 't'
		       OR c.relnamespace = pg_catalog.pg_my_temp_schema())
		  AND NOT EXISTS (SELECT 1 FROM pg_catalog.pg_inherits AS i WHERE i.inhrelid = c.oid)
		UNION ALL
		SELECT i.inhrelid, rd.depth + 1
		FROM relation_depth AS rd
		JOIN pg_catalog.pg_inherits AS i ON i.inhparent = rd.rel_oid
	), rel_depth_max AS (
		SELECT rel_oid, pg_catalog.max(depth) AS depth
		FROM relation_depth GROUP BY rel_oid
	)
	SELECT pg_catalog.jsonb_agg(pg_catalog.jsonb_build_object(
		'schema_name', ns.nspname,
		'relation_name', c.relname,
		'table_oid', c.oid,
		'owner_oid', c.relowner,
		'table_schema', ns.nspname,
		'table_name', c.relname,
		'constraint_name', con.conname,
		'constraint_definition', pg_catalog.pg_get_constraintdef(con.oid),
		'index_name', idx.relname,
		'index_kind', idx.relkind,
		'is_clustered', COALESCE(idx_ix.indisclustered, false),
		'is_replica_identity', COALESCE(idx_ix.indisreplident, false),
		'index_tablespace', ts.spcname,
		'index_comment', pg_catalog.obj_description(idx.oid, 'pg_class'),
		'index_options', idx.reloptions,
		'column_stats', (SELECT pg_catalog.jsonb_agg(pg_catalog.jsonb_build_object(
				'attnum', ia.attnum, 'stattarget', ia.attstattarget)
			ORDER BY ia.attnum)
			FROM pg_catalog.pg_attribute AS ia
			WHERE ia.attrelid = idx.oid
			  AND ia.attnum > 0
			  AND ia.attstattarget IS NOT NULL
			  AND ia.attstattarget >= 0),
		'comment', pg_catalog.obj_description(con.oid, 'pg_constraint'),
		'constraint_oid', con.oid,
		'constraint_type', con.contype,
		'confrelid', con.confrelid,
		'parent_id', con.conparentid,
		'inherit_count', con.coninhcount,
		'is_local', con.conislocal,
		'validated', con.convalidated,
		-- conenforced was added in PostgreSQL 18.
		'enforced', pg_catalog.to_jsonb(con) -> 'conenforced',
		'parent_schema_name', parent_ns.nspname,
		'parent_relation_name', parent_rel.relname,
		'parent_constraint_name', parent_con.conname,
		'depth', COALESCE(rdm.depth, 0))
		ORDER BY COALESCE(rdm.depth, 0), con.oid)
	INTO constraint_rows
	FROM pg_catalog.pg_constraint AS con
	JOIN pg_catalog.pg_class AS c ON c.oid = con.conrelid
	JOIN pg_catalog.pg_namespace AS ns ON ns.oid = c.relnamespace
	LEFT JOIN rel_depth_max AS rdm ON rdm.rel_oid = c.oid
	LEFT JOIN pg_catalog.pg_class AS idx ON idx.oid = con.conindid
	LEFT JOIN pg_catalog.pg_index AS idx_ix ON idx_ix.indexrelid = con.conindid
	LEFT JOIN pg_catalog.pg_tablespace AS ts ON ts.oid = idx.reltablespace
	LEFT JOIN pg_catalog.pg_constraint AS parent_con ON parent_con.oid = con.conparentid
	LEFT JOIN pg_catalog.pg_class AS parent_rel ON parent_rel.oid = parent_con.conrelid
	LEFT JOIN pg_catalog.pg_namespace AS parent_ns ON parent_ns.oid = parent_rel.relnamespace
	WHERE c.relkind IN ('r', 'p')
	  AND (c.relpersistence <> 't'
	       OR c.relnamespace = pg_catalog.pg_my_temp_schema())
	  AND con.contype IN ('c', 'p', 'u', 'f', 'x')
	  AND (
		EXISTS (
			SELECT 1 FROM pg_catalog.unnest(con.conkey) AS key(attnum)
			JOIN pg_catalog.pg_attribute AS a
			  ON a.attrelid = con.conrelid AND a.attnum = key.attnum
			WHERE a.atttypid = ANY(type_oids) AND a.attnum > 0 AND NOT a.attisdropped)
		OR (con.contype = 'f' AND EXISTS (
			SELECT 1 FROM pg_catalog.unnest(con.confkey) AS key(attnum)
			JOIN pg_catalog.pg_attribute AS a
			  ON a.attrelid = con.confrelid AND a.attnum = key.attnum
			WHERE a.atttypid = ANY(type_oids) AND a.attnum > 0 AND NOT a.attisdropped))
		OR (con.conindid <> 0 AND EXISTS (
			SELECT 1 FROM pg_catalog.pg_index AS ix
			JOIN pg_catalog.unnest(ix.indkey) AS key(attnum) ON true
			JOIN pg_catalog.pg_attribute AS a
			  ON a.attrelid = ix.indrelid AND a.attnum = key.attnum
			WHERE ix.indexrelid = con.conindid
			  AND a.atttypid = ANY(type_oids) AND a.attnum > 0 AND NOT a.attisdropped))
		OR EXISTS (
			SELECT 1 FROM pg_catalog.pg_depend AS cd
			WHERE ((cd.classid = 'pg_catalog.pg_constraint'::regclass AND cd.objid = con.oid)
				OR (con.conindid <> 0 AND cd.classid = 'pg_catalog.pg_class'::regclass AND cd.objid = con.conindid))
			  AND ((cd.refclassid = 'pg_catalog.pg_type'::regclass AND cd.refobjid = ANY(type_oids))
				OR (cd.refclassid = 'pg_catalog.pg_class'::regclass AND cd.refobjid = ANY(composite_relids))
				OR (cd.refclassid = 'pg_catalog.pg_class'::regclass AND cd.refobjid = proc.attrelid
					AND (cd.refobjsubid = 0 OR cd.refobjsubid = proc.attnum)))));

	-- Drop root FKs before the constraints they reference.
	FOR constraint_row IN
		SELECT * FROM pg_catalog.jsonb_to_recordset(COALESCE(constraint_rows, '[]'::jsonb))
		AS c(schema_name text, relation_name text, constraint_name text,
			constraint_type text, parent_id oid, inherit_count integer)
		WHERE constraint_type = 'f' AND parent_id = 0 AND inherit_count = 0
	LOOP
		EXECUTE pg_catalog.format('ALTER TABLE %I.%I DROP CONSTRAINT %I',
			constraint_row.schema_name, constraint_row.relation_name,
			constraint_row.constraint_name);
	END LOOP;

	-- Dropping a parent CHECK leaves local declarations on its children.
	-- Drop those in turn once they no longer inherit the constraint.
	FOR constraint_row IN
		SELECT * FROM pg_catalog.jsonb_to_recordset(COALESCE(constraint_rows, '[]'::jsonb))
		AS c(schema_name text, relation_name text, constraint_name text,
			constraint_type text, parent_id oid, is_local boolean, depth integer)
		WHERE constraint_type <> 'f' AND parent_id = 0 AND is_local
		ORDER BY depth
	LOOP
		EXECUTE pg_catalog.format('ALTER TABLE %I.%I DROP CONSTRAINT %I',
			constraint_row.schema_name, constraint_row.relation_name,
			constraint_row.constraint_name);
	END LOOP;

	-- 5(d) Capture and drop standalone indexes (preserving verbatim pg_get_indexdef
	-- including ON ONLY and partial predicates).
	SELECT pg_catalog.array_agg(DISTINCT idx.oid ORDER BY idx.oid)
	INTO index_oids
	FROM pg_catalog.pg_class AS idx
	JOIN pg_catalog.pg_index AS ix ON ix.indexrelid = idx.oid
	JOIN pg_catalog.pg_class AS tbl ON tbl.oid = ix.indrelid
	WHERE idx.relkind IN ('i', 'I')
	  AND tbl.relkind IN ('r', 'p')
	  AND (tbl.relpersistence <> 't'
	       OR tbl.relnamespace = pg_catalog.pg_my_temp_schema())
	  AND NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_constraint AS con
		WHERE con.conindid = idx.oid AND con.contype IN ('p', 'u', 'x'))
	  AND (
		EXISTS (
			SELECT 1 FROM pg_catalog.pg_depend AS d
			WHERE d.classid = 'pg_catalog.pg_class'::regclass
			  AND d.objid = idx.oid AND d.objsubid = 0
			  AND ((d.refclassid = 'pg_catalog.pg_type'::regclass AND d.refobjid = ANY(type_oids))
				OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = ANY(composite_relids))
				OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjid = proc.attrelid
					AND (d.refobjsubid = 0 OR d.refobjsubid = proc.attnum))
				OR (d.refclassid = 'pg_catalog.pg_class'::regclass AND d.refobjsubid > 0
					AND EXISTS (
						SELECT 1 FROM pg_catalog.pg_attribute AS ca
						WHERE ca.attrelid = d.refobjid AND ca.attnum = d.refobjsubid
						  AND ca.atttypid = ANY(type_oids)
						  AND ca.attnum > 0 AND NOT ca.attisdropped))))
		OR EXISTS (
			SELECT 1 FROM pg_catalog.unnest(ix.indkey) AS key(attnum)
			JOIN pg_catalog.pg_attribute AS ca
			  ON ca.attrelid = ix.indrelid AND ca.attnum = key.attnum
			WHERE ca.atttypid = ANY(type_oids)
			  AND key.attnum > 0 AND NOT ca.attisdropped));

	WITH RECURSIVE index_tree(index_oid, depth) AS (
		SELECT selected.index_oid, 0
		FROM pg_catalog.unnest(COALESCE(index_oids, ARRAY[]::oid[])) AS selected(index_oid)
		WHERE NOT EXISTS (
			SELECT 1 FROM pg_catalog.pg_inherits AS ih WHERE ih.inhrelid = selected.index_oid)
		UNION ALL
		SELECT ih.inhrelid, it.depth + 1
		FROM index_tree AS it
		JOIN pg_catalog.pg_inherits AS ih ON ih.inhparent = it.index_oid
	)
	SELECT pg_catalog.jsonb_agg(pg_catalog.jsonb_build_object(
		'index_definition', pg_catalog.pg_get_indexdef(idx.oid),
		'index_kind', idx.relkind,
		'schema_name', ns.nspname,
		'index_name', idx.relname,
		'table_oid', ix.indrelid,
		'table_owner_oid', tbl.relowner,
		'table_schema', tbl_ns.nspname,
		'table_name', tbl.relname,
		'is_clustered', ix.indisclustered,
		'is_replica_identity', ix.indisreplident,
		'index_tablespace', ts.spcname,
		'index_options', idx.reloptions,
		'column_stats', (SELECT pg_catalog.jsonb_agg(pg_catalog.jsonb_build_object(
				'attnum', ia.attnum, 'stattarget', ia.attstattarget)
			ORDER BY ia.attnum)
			FROM pg_catalog.pg_attribute AS ia
			WHERE ia.attrelid = idx.oid
			  AND ia.attnum > 0
			  AND ia.attstattarget IS NOT NULL
			  AND ia.attstattarget >= 0),
		'parent_schema_name', parent_ns.nspname,
		'parent_index_name', parent_idx.relname,
		'depth', it.depth,
		'comment', pg_catalog.obj_description(idx.oid, 'pg_class'))
		ORDER BY it.depth, idx.oid)
	INTO index_rows
	FROM index_tree AS it
	JOIN pg_catalog.pg_class AS idx ON idx.oid = it.index_oid
	JOIN pg_catalog.pg_index AS ix ON ix.indexrelid = idx.oid
	JOIN pg_catalog.pg_namespace AS ns ON ns.oid = idx.relnamespace
	JOIN pg_catalog.pg_class AS tbl ON tbl.oid = ix.indrelid
	JOIN pg_catalog.pg_namespace AS tbl_ns ON tbl_ns.oid = tbl.relnamespace
	LEFT JOIN pg_catalog.pg_tablespace AS ts ON ts.oid = idx.reltablespace
	LEFT JOIN pg_catalog.pg_inherits AS inheritance ON inheritance.inhrelid = idx.oid
	LEFT JOIN pg_catalog.pg_class AS parent_idx ON parent_idx.oid = inheritance.inhparent
	LEFT JOIN pg_catalog.pg_namespace AS parent_ns ON parent_ns.oid = parent_idx.relnamespace
	WHERE NOT EXISTS (
		SELECT 1 FROM pg_catalog.pg_constraint AS con
		WHERE con.conindid = idx.oid AND con.contype IN ('p', 'u', 'x'));

	FOR index_row IN
		SELECT * FROM pg_catalog.jsonb_to_recordset(COALESCE(index_rows, '[]'::jsonb))
		AS i(schema_name text, index_name text, parent_index_name text)
		WHERE parent_index_name IS NULL
	LOOP
		EXECUTE pg_catalog.format('DROP INDEX %I.%I',
			index_row.schema_name, index_row.index_name);
	END LOOP;

	-- 6. Collect grouped root carrier column alterations (one ALTER TABLE per root
	-- carrier table per phase). Order by transitive rowtype ancestor count so any
	-- table storing another carrier table's rowtype (directly or via domain/array/
	-- composite/range/multirange) converts to text first and back last.
	EXECUTE pg_catalog.replace($rtd$
		WITH RECURSIVE root_cols AS (
			SELECT c.oid AS table_oid,
			       n.nspname AS schema_name,
			       c.relname AS table_name,
			       c.relowner AS owner_oid,
			       a.attnum,
			       a.attname,
			       a.atttypid,
			       pg_catalog.format_type(a.atttypid, a.atttypmod) AS orig_type
			FROM pg_catalog.pg_class AS c
			JOIN pg_catalog.pg_namespace AS n ON n.oid = c.relnamespace
			JOIN pg_catalog.pg_attribute AS a ON a.attrelid = c.oid
			WHERE c.relkind IN ('r', 'p')
			  AND (c.relpersistence <> 't'
			       OR c.relnamespace = pg_catalog.pg_my_temp_schema())
			  AND a.attislocal
			  AND a.attinhcount = 0
			  AND a.attgenerated = ''
			  AND a.attnum > 0
			  AND NOT a.attisdropped
			  AND a.atttypid = ANY($1)
		), carrier_rel_root(rel_oid, root_oid) AS (
			SELECT DISTINCT rc.table_oid, rc.table_oid
			FROM root_cols AS rc
			UNION
			SELECT i.inhrelid, crr.root_oid
			FROM carrier_rel_root AS crr
			JOIN pg_catalog.pg_inherits AS i ON i.inhparent = crr.rel_oid
		), type_depends_on_root(type_oid, root_oid) AS (
			SELECT c.reltype, crr.root_oid
			FROM carrier_rel_root AS crr
			JOIN pg_catalog.pg_class AS c ON c.oid = crr.rel_oid
			WHERE c.reltype <> 0
			UNION
			SELECT next_dep.type_oid, tdr.root_oid
			FROM type_depends_on_root AS tdr
			CROSS JOIN LATERAL (
				SELECT t.oid AS type_oid
				FROM pg_catalog.pg_type AS t
				WHERE t.typbasetype = tdr.type_oid
				   OR t.typelem = tdr.type_oid
				   OR (t.typrelid <> 0 AND EXISTS (
					SELECT 1
					FROM pg_catalog.pg_attribute AS member
					WHERE member.attrelid = t.typrelid
					  AND member.atttypid = tdr.type_oid
					  AND member.attnum > 0 AND NOT member.attisdropped))
				UNION ALL
				SELECT r.rngtypid AS type_oid
				FROM pg_catalog.pg_range AS r
				WHERE r.rngsubtype = tdr.type_oid
				/*MULTIRANGE_BRANCH*/
			) AS next_dep
		), root_dep_edges(child_root, parent_root) AS (
			SELECT DISTINCT rc.table_oid, tdr.root_oid
			FROM root_cols AS rc
			JOIN type_depends_on_root AS tdr ON tdr.type_oid = rc.atttypid
			WHERE rc.table_oid <> tdr.root_oid
		), trans_edges(child_root, parent_root) AS (
			SELECT child_root, parent_root FROM root_dep_edges
			UNION
			SELECT te.child_root, e.parent_root
			FROM trans_edges AS te
			JOIN root_dep_edges AS e ON e.child_root = te.parent_root
		), grouped_cols AS (
			SELECT rc.table_oid,
			       rc.schema_name,
			       rc.table_name,
			       rc.owner_oid,
			       pg_catalog.string_agg(
				pg_catalog.format('ALTER COLUMN %I TYPE text USING (%I)::text', rc.attname, rc.attname),
				', ' ORDER BY rc.attnum) AS to_text_clauses,
			       pg_catalog.string_agg(
				pg_catalog.format('ALTER COLUMN %I TYPE %s USING (%I)::%s',
					rc.attname, rc.orig_type, rc.attname, rc.orig_type),
				', ' ORDER BY rc.attnum) AS to_orig_clauses
			FROM root_cols AS rc
			GROUP BY rc.table_oid, rc.schema_name, rc.table_name, rc.owner_oid
		), grouped_roots AS (
			SELECT gc.table_oid,
			       gc.schema_name,
			       gc.table_name,
			       gc.owner_oid,
			       COALESCE(pg_catalog.count(DISTINCT te.parent_root), 0) AS rowtype_depth,
			       gc.to_text_clauses,
			       gc.to_orig_clauses
			FROM grouped_cols AS gc
			LEFT JOIN trans_edges AS te ON te.child_root = gc.table_oid
			GROUP BY gc.table_oid, gc.schema_name, gc.table_name, gc.owner_oid,
				 gc.to_text_clauses, gc.to_orig_clauses
		)
		SELECT pg_catalog.jsonb_agg(pg_catalog.jsonb_build_object(
			'table_oid', gr.table_oid,
			'schema_name', gr.schema_name,
			'table_name', gr.table_name,
			'owner_oid', gr.owner_oid,
			'rowtype_depth', gr.rowtype_depth,
			'to_text_clauses', gr.to_text_clauses,
			'to_orig_clauses', gr.to_orig_clauses)
			ORDER BY gr.rowtype_depth DESC, gr.table_oid)
		FROM grouped_roots AS gr
	$rtd$, '/*MULTIRANGE_BRANCH*/',
		CASE WHEN server_ver >= 140000 THEN $rtd_mr$
			UNION ALL
			SELECT r.rngmultitypid AS type_oid
			FROM pg_catalog.pg_range AS r
			WHERE r.rngsubtype = tdr.type_oid
			  AND r.rngmultitypid <> 0
		$rtd_mr$ ELSE '' END)
	INTO carrier_root_rows
	USING type_oids;

	-- Capture relations to ANALYZE after restore (root tables).
	SELECT pg_catalog.jsonb_agg(pg_catalog.jsonb_build_object(
		'schema_name', n.nspname,
		'relation_name', c.relname)
		ORDER BY c.oid)
	INTO analyze_rows
	FROM pg_catalog.pg_class AS c
	JOIN pg_catalog.pg_namespace AS n ON n.oid = c.relnamespace
	WHERE c.oid = ANY(carrier_relids)
	  AND c.relkind IN ('r', 'p')
	  AND NOT c.relispartition;

	-- Phase 1: convert all carrier columns to text.
	FOR carrier IN
		SELECT * FROM pg_catalog.jsonb_to_recordset(COALESCE(carrier_root_rows, '[]'::jsonb))
		AS r(table_oid oid, schema_name text, table_name text, owner_oid oid, rowtype_depth integer, to_text_clauses text)
		ORDER BY rowtype_depth DESC, table_oid
	LOOP
		PERFORM topology._postgis_topology_upgrade_exec_as(
			carrier.owner_oid,
			pg_catalog.format('ALTER TABLE %I.%I %s',
				carrier.schema_name, carrier.table_name, carrier.to_text_clauses));
	END LOOP;

	-- Phase 2: alter topology.topogeometry.id to bigint natively.
	EXECUTE pg_catalog.format(
		'ALTER TYPE topology.%I ALTER ATTRIBUTE %I TYPE %s',
		type_name, attr_name, new_attr_type);

	-- Restore validated domain CHECK constraints before Phase 3 so domains used inside
	-- array/composite/range columns are accepted by ALTER DOMAIN and checked during Phase 3.
	FOR domain_constraint_row IN
		SELECT * FROM pg_catalog.jsonb_to_recordset(
			COALESCE(domain_constraint_rows, '[]'::jsonb))
		AS d(schema_name text, domain_name text, owner_oid oid, constraint_name text,
			constraint_definition text, convalidated boolean, comment text)
		WHERE convalidated
	LOOP
		PERFORM topology._postgis_topology_upgrade_exec_as(
			domain_constraint_row.owner_oid,
			pg_catalog.format('ALTER DOMAIN %I.%I ADD CONSTRAINT %I %s',
				domain_constraint_row.schema_name, domain_constraint_row.domain_name,
				domain_constraint_row.constraint_name,
				domain_constraint_row.constraint_definition));
		IF domain_constraint_row.comment IS NOT NULL THEN
			EXECUTE pg_catalog.format('COMMENT ON CONSTRAINT %I ON DOMAIN %I.%I IS %L',
				domain_constraint_row.constraint_name,
				domain_constraint_row.schema_name, domain_constraint_row.domain_name,
				domain_constraint_row.comment);
		END IF;
	END LOOP;

	-- Phase 3: convert all carrier columns back to their exact original types.
	FOR carrier IN
		SELECT * FROM pg_catalog.jsonb_to_recordset(COALESCE(carrier_root_rows, '[]'::jsonb))
		AS r(table_oid oid, schema_name text, table_name text, owner_oid oid, rowtype_depth integer, to_orig_clauses text)
		ORDER BY rowtype_depth ASC, table_oid
	LOOP
		PERFORM topology._postgis_topology_upgrade_exec_as(
			carrier.owner_oid,
			pg_catalog.format('ALTER TABLE %I.%I %s',
				carrier.schema_name, carrier.table_name, carrier.to_orig_clauses));
	END LOOP;

	-- Restore NOT VALID domain CHECK constraints after Phase 3 so unvalidated rows
	-- are preserved without triggering validation errors during Phase 3 casts.
	FOR domain_constraint_row IN
		SELECT * FROM pg_catalog.jsonb_to_recordset(
			COALESCE(domain_constraint_rows, '[]'::jsonb))
		AS d(schema_name text, domain_name text, owner_oid oid, constraint_name text,
			constraint_definition text, convalidated boolean, comment text)
		WHERE NOT convalidated
	LOOP
		PERFORM topology._postgis_topology_upgrade_exec_as(
			domain_constraint_row.owner_oid,
			pg_catalog.format('ALTER DOMAIN %I.%I ADD CONSTRAINT %I %s',
				domain_constraint_row.schema_name, domain_constraint_row.domain_name,
				domain_constraint_row.constraint_name,
				domain_constraint_row.constraint_definition));
		IF domain_constraint_row.comment IS NOT NULL THEN
			EXECUTE pg_catalog.format('COMMENT ON CONSTRAINT %I ON DOMAIN %I.%I IS %L',
				domain_constraint_row.constraint_name,
				domain_constraint_row.schema_name, domain_constraint_row.domain_name,
				domain_constraint_row.comment);
		END IF;
	END LOOP;

	-- 7. Restore domain DEFAULTs and carrier column DEFAULTs.
	FOR domain_default_row IN
		SELECT * FROM pg_catalog.jsonb_to_recordset(
			COALESCE(domain_default_rows, '[]'::jsonb))
		AS d(schema_name text, domain_name text, default_expression text)
	LOOP
		EXECUTE pg_catalog.format('ALTER DOMAIN %I.%I SET DEFAULT %s',
			domain_default_row.schema_name, domain_default_row.domain_name,
			domain_default_row.default_expression);
	END LOOP;

	FOR default_row IN
		SELECT * FROM pg_catalog.jsonb_to_recordset(
			COALESCE(default_rows, '[]'::jsonb))
		AS d(schema_name text, relation_name text, relation_kind text,
			column_name text, default_expression text, depth integer)
		WHERE relation_kind IN ('r', 'p')
		ORDER BY depth, schema_name, relation_name, column_name
	LOOP
		EXECUTE pg_catalog.format(
			'ALTER TABLE ONLY %I.%I ALTER COLUMN %I SET DEFAULT %s',
			default_row.schema_name, default_row.relation_name,
			default_row.column_name, default_row.default_expression);
	END LOOP;

	-- Restore standalone indexes in 3 passes: definitions/metadata, ATTACH PARTITION,
	-- and REPLICA IDENTITY USING INDEX.
	FOR index_row IN
		SELECT * FROM pg_catalog.jsonb_to_recordset(
			COALESCE(index_rows, '[]'::jsonb))
		AS i(index_definition text, index_kind text, schema_name text, index_name text,
			table_oid oid, table_owner_oid oid, table_schema text, table_name text, is_clustered boolean,
			is_replica_identity boolean, index_tablespace text, index_options text[],
			column_stats jsonb, parent_schema_name text, parent_index_name text,
			depth integer, comment text)
		ORDER BY depth, schema_name, index_name
	LOOP
		PERFORM topology._postgis_topology_upgrade_exec_as(
			index_row.table_owner_oid, index_row.index_definition);
		IF index_row.index_tablespace IS NOT NULL THEN
			EXECUTE pg_catalog.format('ALTER INDEX %I.%I SET TABLESPACE %I',
				index_row.schema_name, index_row.index_name, index_row.index_tablespace);
		END IF;
		IF index_row.index_options IS NOT NULL AND index_row.index_kind IS DISTINCT FROM 'I' THEN
			EXECUTE pg_catalog.format('ALTER INDEX %I.%I SET (%s)',
				index_row.schema_name, index_row.index_name,
				pg_catalog.array_to_string(index_row.index_options, ', '));
		END IF;
		IF index_row.comment IS NOT NULL THEN
			EXECUTE pg_catalog.format('COMMENT ON INDEX %I.%I IS %L',
				index_row.schema_name, index_row.index_name, index_row.comment);
		END IF;
		FOR stat_row IN
			SELECT * FROM pg_catalog.jsonb_to_recordset(
				COALESCE(index_row.column_stats, '[]'::jsonb))
			AS s(attnum smallint, stattarget integer)
		LOOP
			EXECUTE pg_catalog.format(
				'ALTER INDEX %I.%I ALTER COLUMN %s SET STATISTICS %s',
				index_row.schema_name, index_row.index_name,
				stat_row.attnum, stat_row.stattarget);
		END LOOP;
		IF COALESCE(index_row.is_clustered, false) AND index_row.index_kind = 'i' THEN
			EXECUTE pg_catalog.format('ALTER TABLE %I.%I CLUSTER ON %I',
				index_row.table_schema, index_row.table_name, index_row.index_name);
		END IF;
	END LOOP;

	FOR index_row IN
		SELECT * FROM pg_catalog.jsonb_to_recordset(
			COALESCE(index_rows, '[]'::jsonb))
		AS i(schema_name text, index_name text,
			parent_schema_name text, parent_index_name text, depth integer)
		WHERE parent_index_name IS NOT NULL
		ORDER BY depth DESC, schema_name, index_name
	LOOP
		EXECUTE pg_catalog.format('ALTER INDEX %I.%I ATTACH PARTITION %I.%I',
			index_row.parent_schema_name, index_row.parent_index_name,
			index_row.schema_name, index_row.index_name);
	END LOOP;

	FOR index_row IN
		SELECT * FROM pg_catalog.jsonb_to_recordset(
			COALESCE(index_rows, '[]'::jsonb))
		AS i(index_kind text, schema_name text, index_name text,
			table_schema text, table_name text, is_replica_identity boolean, depth integer)
		WHERE COALESCE(is_replica_identity, false) AND index_kind IN ('i', 'I')
		ORDER BY depth, schema_name, index_name
	LOOP
		EXECUTE pg_catalog.format('ALTER TABLE %I.%I REPLICA IDENTITY USING INDEX %I',
			index_row.table_schema, index_row.table_name, index_row.index_name);
	END LOOP;

	-- Create local CHECKs from the leaves up. PostgreSQL merges the
	-- inherited definition into an existing local CHECK when adding its parent.
	FOR constraint_row IN
		SELECT * FROM pg_catalog.jsonb_to_recordset(
			COALESCE(constraint_rows, '[]'::jsonb))
		AS c(schema_name text, relation_name text, owner_oid oid, constraint_name text,
			constraint_definition text, constraint_type text, index_kind text,
			index_options text[], parent_id oid, is_local boolean, depth integer)
		WHERE constraint_type <> 'f' AND parent_id = 0 AND is_local
		ORDER BY constraint_type = 'c',
			CASE WHEN constraint_type = 'c' THEN -depth ELSE depth END,
			schema_name, relation_name, constraint_name
	LOOP
		sql := constraint_row.constraint_definition;
		IF constraint_row.constraint_type IN ('p', 'u')
		   AND constraint_row.index_kind = 'I'
		   AND constraint_row.index_options IS NOT NULL THEN
			opts_sql := pg_catalog.array_to_string(constraint_row.index_options, ', ');
			IF sql ~* E'\\s+(?:NOT\\s+)?DEFERRABLE(?:\\s+INITIALLY\\s+(?:DEFERRED|IMMEDIATE))?$' THEN
				sql := pg_catalog.regexp_replace(
					sql, E'(\\s+(?:NOT\\s+)?DEFERRABLE(?:\\s+INITIALLY\\s+(?:DEFERRED|IMMEDIATE))?)$',
					' WITH (' || opts_sql || E')\\1', 'i');
			ELSE
				sql := sql || ' WITH (' || opts_sql || ')';
			END IF;
		END IF;
		PERFORM topology._postgis_topology_upgrade_exec_as(
			constraint_row.owner_oid,
			pg_catalog.format('ALTER TABLE %I.%I ADD CONSTRAINT %I %s',
				constraint_row.schema_name, constraint_row.relation_name,
				constraint_row.constraint_name, sql));
	END LOOP;

	-- An inherited CHECK can be validated (or enforced) in just
	-- one subtree. Never validate the parent or its other children.
	FOR constraint_row IN
		SELECT c.schema_name, c.relation_name, c.owner_oid, c.constraint_name,
			pg_catalog.to_jsonb(con) ->> 'conenforced' = 'false' AS needs_enforcement
		FROM pg_catalog.jsonb_to_recordset(constraint_rows) AS c(
			schema_name text, relation_name text, table_oid oid, owner_oid oid, constraint_name text,
			constraint_type text, validated boolean, depth integer)
		JOIN pg_catalog.pg_constraint AS con
		  ON con.conrelid = c.table_oid AND con.conname = c.constraint_name
		WHERE c.constraint_type = 'c' AND c.validated AND NOT con.convalidated
		ORDER BY c.depth
	LOOP
		IF constraint_row.needs_enforcement THEN
			-- Switching to ENFORCED also validates the constraint.
			PERFORM topology._postgis_topology_upgrade_exec_as(
				constraint_row.owner_oid,
				pg_catalog.format('ALTER TABLE %I.%I ALTER CONSTRAINT %I ENFORCED',
					constraint_row.schema_name, constraint_row.relation_name, constraint_row.constraint_name));
		ELSE
			PERFORM topology._postgis_topology_upgrade_exec_as(
				constraint_row.owner_oid,
				pg_catalog.format('ALTER TABLE %I.%I VALIDATE CONSTRAINT %I',
					constraint_row.schema_name, constraint_row.relation_name, constraint_row.constraint_name));
		END IF;
	END LOOP;

	-- Fail transactionally if the server could not reproduce a CHECK's state.
	SELECT pg_catalog.string_agg(pg_catalog.format('%I on %I.%I',
		c.constraint_name, c.schema_name, c.relation_name), ', ')
	INTO detail
	FROM pg_catalog.jsonb_to_recordset(constraint_rows) AS c(
		schema_name text, relation_name text, table_oid oid, constraint_name text,
		constraint_type text, validated boolean, enforced boolean, is_local boolean, inherit_count integer)
	LEFT JOIN pg_catalog.pg_constraint AS con
	  ON con.conrelid = c.table_oid AND con.conname = c.constraint_name
	WHERE c.constraint_type = 'c'
	  AND (con.convalidated IS DISTINCT FROM c.validated
		OR (pg_catalog.to_jsonb(con) ->> 'conenforced')::boolean IS DISTINCT FROM c.enforced
		OR con.conislocal IS DISTINCT FROM c.is_local
		OR con.coninhcount IS DISTINCT FROM c.inherit_count);
	IF detail IS NOT NULL THEN
		RAISE EXCEPTION 'Cannot restore TopoGeometry CHECK constraint state: %', detail
			USING ERRCODE = '55000';
	END IF;

	-- Restore child partition constraint names and backing-index metadata.
	FOR constraint_row IN
		SELECT * FROM pg_catalog.jsonb_to_recordset(
			COALESCE(constraint_rows, '[]'::jsonb))
		AS c(schema_name text, relation_name text, table_oid oid,
			table_schema text, table_name text, constraint_name text,
			index_name text, index_kind text, is_clustered boolean,
			is_replica_identity boolean, index_tablespace text, index_comment text,
			index_options text[], column_stats jsonb, constraint_type text,
			parent_schema_name text, parent_relation_name text,
			parent_constraint_name text, depth integer)
		WHERE constraint_type IN ('p', 'u', 'x', 'c')
		ORDER BY depth, schema_name, relation_name, constraint_name
	LOOP
		IF constraint_row.parent_constraint_name IS NOT NULL THEN
			SELECT child_con.conname, child_idx.relname
			INTO recreated_con_name, recreated_index_name
			FROM pg_catalog.pg_constraint AS parent_con
			JOIN pg_catalog.pg_class AS parent_rel ON parent_rel.oid = parent_con.conrelid
			JOIN pg_catalog.pg_namespace AS parent_ns ON parent_ns.oid = parent_rel.relnamespace
			JOIN pg_catalog.pg_constraint AS child_con ON child_con.conparentid = parent_con.oid
			LEFT JOIN pg_catalog.pg_class AS child_idx ON child_idx.oid = child_con.conindid
			WHERE parent_ns.nspname = constraint_row.parent_schema_name
			  AND parent_rel.relname = constraint_row.parent_relation_name
			  AND parent_con.conname = constraint_row.parent_constraint_name
			  AND child_con.conrelid = constraint_row.table_oid;
			IF recreated_con_name IS NULL THEN
				RAISE EXCEPTION 'Could not recreate partition constraint %.%.% on relation OID %',
					constraint_row.schema_name, constraint_row.relation_name,
					constraint_row.constraint_name, constraint_row.table_oid;
			END IF;
			IF recreated_con_name IS DISTINCT FROM constraint_row.constraint_name THEN
				EXECUTE pg_catalog.format('ALTER TABLE %I.%I RENAME CONSTRAINT %I TO %I',
					constraint_row.schema_name, constraint_row.relation_name,
					recreated_con_name, constraint_row.constraint_name);
				IF recreated_index_name = recreated_con_name THEN
					recreated_index_name := constraint_row.constraint_name;
				END IF;
			END IF;
		ELSIF constraint_row.constraint_type IN ('p', 'u', 'x') THEN
			SELECT idx.relname INTO recreated_index_name
			FROM pg_catalog.pg_constraint AS con
			LEFT JOIN pg_catalog.pg_class AS idx ON idx.oid = con.conindid
			JOIN pg_catalog.pg_class AS rel ON rel.oid = con.conrelid
			JOIN pg_catalog.pg_namespace AS ns ON ns.oid = rel.relnamespace
			WHERE ns.nspname = constraint_row.schema_name
			  AND rel.relname = constraint_row.relation_name
			  AND con.conname = constraint_row.constraint_name;
		ELSE
			recreated_index_name := NULL;
		END IF;

		IF constraint_row.constraint_type IN ('p', 'u', 'x') AND recreated_index_name IS NOT NULL THEN
			IF constraint_row.index_name IS NOT NULL
			   AND recreated_index_name <> constraint_row.index_name THEN
				EXECUTE pg_catalog.format('ALTER INDEX %I.%I RENAME TO %I',
					constraint_row.schema_name, recreated_index_name, constraint_row.index_name);
				recreated_index_name := constraint_row.index_name;
			END IF;
			IF constraint_row.index_tablespace IS NOT NULL THEN
				EXECUTE pg_catalog.format('ALTER INDEX %I.%I SET TABLESPACE %I',
					constraint_row.schema_name, recreated_index_name,
					constraint_row.index_tablespace);
			END IF;
			IF constraint_row.index_options IS NOT NULL
			   AND constraint_row.index_kind IS DISTINCT FROM 'I' THEN
				EXECUTE pg_catalog.format('ALTER INDEX %I.%I SET (%s)',
					constraint_row.schema_name, recreated_index_name,
					pg_catalog.array_to_string(constraint_row.index_options, ', '));
			END IF;
			IF constraint_row.index_comment IS NOT NULL THEN
				EXECUTE pg_catalog.format('COMMENT ON INDEX %I.%I IS %L',
					constraint_row.schema_name, recreated_index_name,
					constraint_row.index_comment);
			END IF;
			FOR stat_row IN
				SELECT * FROM pg_catalog.jsonb_to_recordset(
					COALESCE(constraint_row.column_stats, '[]'::jsonb))
				AS s(attnum smallint, stattarget integer)
			LOOP
				EXECUTE pg_catalog.format(
					'ALTER INDEX %I.%I ALTER COLUMN %s SET STATISTICS %s',
					constraint_row.schema_name, recreated_index_name,
					stat_row.attnum, stat_row.stattarget);
			END LOOP;
			IF COALESCE(constraint_row.is_clustered, false)
			   AND constraint_row.index_kind = 'i' THEN
				EXECUTE pg_catalog.format('ALTER TABLE %I.%I CLUSTER ON %I',
					COALESCE(constraint_row.table_schema, constraint_row.schema_name),
					COALESCE(constraint_row.table_name, constraint_row.relation_name),
					recreated_index_name);
			END IF;
			IF COALESCE(constraint_row.is_replica_identity, false)
			   AND constraint_row.index_kind IN ('i', 'I') THEN
				EXECUTE pg_catalog.format('ALTER TABLE %I.%I REPLICA IDENTITY USING INDEX %I',
					constraint_row.table_schema, constraint_row.table_name,
					recreated_index_name);
			END IF;
		END IF;
	END LOOP;

	-- Recreate root FOREIGN KEY constraints under unique temporary names so
	-- inherited names never collide with independent local leaf FKs, then
	-- resolve the full FK hierarchy by OID before restoring final names.
	fk_oid_map := '{}'::jsonb;
	fk_rename_rows := '[]'::jsonb;
	FOR constraint_row IN
		SELECT * FROM pg_catalog.jsonb_to_recordset(
			COALESCE(constraint_rows, '[]'::jsonb))
		AS c(schema_name text, relation_name text, table_oid oid, owner_oid oid,
			constraint_oid oid, constraint_name text, constraint_definition text,
			constraint_type text, parent_id oid, inherit_count integer)
		WHERE constraint_type = 'f' AND parent_id = 0 AND inherit_count = 0
	LOOP
		temp_con_name := pg_catalog.format('__postgis_upg_fkr_%s_%s',
			constraint_row.constraint_oid, pg_catalog.pg_backend_pid());
		PERFORM topology._postgis_topology_upgrade_exec_as(
			constraint_row.owner_oid,
			pg_catalog.format('ALTER TABLE %I.%I ADD CONSTRAINT %I %s',
				constraint_row.schema_name, constraint_row.relation_name,
				temp_con_name, constraint_row.constraint_definition));
		SELECT con.oid INTO recreated_con_oid
		FROM pg_catalog.pg_constraint AS con
		WHERE con.conrelid = constraint_row.table_oid
		  AND con.conname = temp_con_name
		  AND con.contype = 'f';
		IF recreated_con_oid IS NULL THEN
			RAISE EXCEPTION 'Could not resolve recreated root foreign key %.%.% (OID %)',
				constraint_row.schema_name, constraint_row.relation_name,
				constraint_row.constraint_name, constraint_row.constraint_oid
				USING ERRCODE = '55000';
		END IF;
		fk_oid_map := fk_oid_map || pg_catalog.jsonb_build_object(
			constraint_row.constraint_oid::text, recreated_con_oid);
		fk_rename_rows := fk_rename_rows || pg_catalog.jsonb_build_object(
			'schema_name', constraint_row.schema_name,
			'relation_name', constraint_row.relation_name,
			'current_name', temp_con_name,
			'temp_name', temp_con_name,
			'target_name', constraint_row.constraint_name,
			'is_root', true);
	END LOOP;
	FOR constraint_row IN
		WITH RECURSIVE fc AS (
			SELECT c.schema_name, c.relation_name, c.table_oid, c.confrelid,
				c.constraint_oid, c.constraint_name, c.parent_id
			FROM pg_catalog.jsonb_to_recordset(
				COALESCE(constraint_rows, '[]'::jsonb))
			AS c(schema_name text, relation_name text, table_oid oid, confrelid oid,
				constraint_oid oid, constraint_name text, constraint_type text,
				parent_id oid)
			WHERE c.constraint_type = 'f' AND c.parent_id <> 0
		), con_tree AS (
			SELECT fc.*, 1 AS anc_depth
			FROM fc
			WHERE (fk_oid_map ->> fc.parent_id::text) IS NOT NULL
			UNION ALL
			SELECT fc.*, ct.anc_depth + 1
			FROM con_tree AS ct
			JOIN fc ON fc.parent_id = ct.constraint_oid
		)
		SELECT * FROM con_tree
		ORDER BY anc_depth, schema_name, relation_name, constraint_name
	LOOP
		SELECT child_con.oid, child_con.conname INTO recreated_con_oid, recreated_con_name
		FROM pg_catalog.pg_constraint AS child_con
		WHERE child_con.conparentid = (fk_oid_map ->> constraint_row.parent_id::text)::oid
		  AND child_con.conrelid = constraint_row.table_oid
		  AND child_con.confrelid = constraint_row.confrelid;
		IF recreated_con_oid IS NULL THEN
			RAISE EXCEPTION 'Could not resolve recreated foreign key %.%.% (OID %)',
				constraint_row.schema_name, constraint_row.relation_name,
				constraint_row.constraint_name, constraint_row.constraint_oid
				USING ERRCODE = '55000';
		END IF;
		fk_oid_map := fk_oid_map || pg_catalog.jsonb_build_object(
			constraint_row.constraint_oid::text, recreated_con_oid);
		temp_con_name := pg_catalog.format('__postgis_upg_fkc_%s_%s',
			recreated_con_oid, pg_catalog.pg_backend_pid());
		fk_rename_rows := fk_rename_rows || pg_catalog.jsonb_build_object(
			'schema_name', constraint_row.schema_name,
			'relation_name', constraint_row.relation_name,
			'current_name', recreated_con_name,
			'temp_name', temp_con_name,
			'target_name', constraint_row.constraint_name,
			'is_root', false);
	END LOOP;
	IF EXISTS (
		SELECT 1
		FROM pg_catalog.jsonb_to_recordset(
			COALESCE(constraint_rows, '[]'::jsonb))
		AS c(constraint_oid oid, constraint_type text, parent_id oid)
		WHERE c.constraint_type = 'f' AND c.parent_id <> 0
		  AND (fk_oid_map ->> c.constraint_oid::text) IS NULL
	) THEN
		RAISE EXCEPTION 'Could not resolve complete recreated foreign key hierarchy during upgrade'
			USING ERRCODE = '55000';
	END IF;
	FOR fk_rename_row IN
		SELECT * FROM pg_catalog.jsonb_to_recordset(fk_rename_rows)
		AS r(schema_name text, relation_name text, current_name text, temp_name text, target_name text, is_root boolean)
		WHERE NOT is_root
	LOOP
		EXECUTE pg_catalog.format('ALTER TABLE %I.%I RENAME CONSTRAINT %I TO %I',
			fk_rename_row.schema_name, fk_rename_row.relation_name,
			fk_rename_row.current_name, fk_rename_row.temp_name);
	END LOOP;
	FOR fk_rename_row IN
		SELECT * FROM pg_catalog.jsonb_to_recordset(fk_rename_rows)
		AS r(schema_name text, relation_name text, current_name text, temp_name text, target_name text, is_root boolean)
	LOOP
		EXECUTE pg_catalog.format('ALTER TABLE %I.%I RENAME CONSTRAINT %I TO %I',
			fk_rename_row.schema_name, fk_rename_row.relation_name,
			fk_rename_row.temp_name, fk_rename_row.target_name);
	END LOOP;

	FOR constraint_row IN
		SELECT * FROM pg_catalog.jsonb_to_recordset(
			COALESCE(constraint_rows, '[]'::jsonb))
		AS c(schema_name text, relation_name text, constraint_name text, comment text)
		WHERE comment IS NOT NULL
	LOOP
		IF NOT EXISTS (
			SELECT 1 FROM pg_catalog.pg_constraint AS con
			JOIN pg_catalog.pg_class AS rel ON rel.oid = con.conrelid
			JOIN pg_catalog.pg_namespace AS ns ON ns.oid = rel.relnamespace
			WHERE ns.nspname = constraint_row.schema_name
			  AND rel.relname = constraint_row.relation_name
			  AND con.conname = constraint_row.constraint_name) THEN
			RAISE EXCEPTION 'Could not restore constraint %.%.%',
				constraint_row.schema_name, constraint_row.relation_name,
				constraint_row.constraint_name;
		END IF;
		EXECUTE pg_catalog.format('COMMENT ON CONSTRAINT %I ON %I.%I IS %L',
			constraint_row.constraint_name, constraint_row.schema_name,
			constraint_row.relation_name, constraint_row.comment);
	END LOOP;

	-- CREATE TRIGGER also creates its partition clones. Restore their
	-- original names (which determine firing order) and states independently.
	FOREACH sql IN ARRAY trigger_defs LOOP
		EXECUTE sql;
	END LOOP;
	FOR trigger_row IN
		SELECT * FROM pg_catalog.jsonb_to_recordset(trigger_rows)
		AS t(schema_name text, table_name text, trigger_name text, temp_name text,
			tgenabled text, comment text)
	LOOP
		IF trigger_row.temp_name IS NOT NULL THEN
			EXECUTE pg_catalog.format('ALTER TRIGGER %I ON %I.%I RENAME TO %I',
				trigger_row.temp_name, trigger_row.schema_name,
				trigger_row.table_name, trigger_row.trigger_name);
		END IF;
		IF trigger_row.tgenabled <> 'O' THEN
			EXECUTE pg_catalog.format('ALTER TABLE ONLY %I.%I %s TRIGGER %I',
				trigger_row.schema_name, trigger_row.table_name,
				CASE trigger_row.tgenabled
					WHEN 'D' THEN 'DISABLE'
					WHEN 'A' THEN 'ENABLE ALWAYS'
					WHEN 'R' THEN 'ENABLE REPLICA'
				END, trigger_row.trigger_name);
		END IF;
		IF trigger_row.comment IS NOT NULL THEN
			EXECUTE pg_catalog.format('COMMENT ON TRIGGER %I ON %I.%I IS %L',
				trigger_row.trigger_name, trigger_row.schema_name,
				trigger_row.table_name, trigger_row.comment);
		END IF;
	END LOOP;

	-- Restore dependent views and materialized views in dependency order.
	FOR view_row IN
		SELECT * FROM pg_catalog.jsonb_to_recordset(
			COALESCE(view_rows, '[]'::jsonb))
		AS v(relkind text, schema_name text, view_name text, view_definition text,
			column_names text[], owner_name text, owner_oid oid, acl text, comment text,
			column_acls jsonb, column_comments jsonb, options text[],
			tablespace_name text, relispopulated boolean, matview_indexes jsonb,
			depth integer)
		ORDER BY depth, schema_name, view_name
	LOOP
		relkind_word := CASE WHEN view_row.relkind = 'm' THEN 'MATERIALIZED VIEW' ELSE 'VIEW' END;
		SELECT pg_catalog.string_agg(
			pg_catalog.quote_ident(column_name), ', ' ORDER BY ordinal)
		INTO view_columns
		FROM pg_catalog.unnest(view_row.column_names) WITH ORDINALITY AS selected(column_name, ordinal);
		SELECT pg_catalog.string_agg(
			CASE WHEN pg_catalog.strpos(option, '=') > 0 THEN
				pg_catalog.quote_ident(pg_catalog.split_part(option, '=', 1)) || '=' ||
				pg_catalog.quote_literal(pg_catalog.substr(option, pg_catalog.strpos(option, '=') + 1))
			ELSE pg_catalog.quote_ident(option) END,
			', ' ORDER BY option)
		INTO opts_sql
		FROM pg_catalog.unnest(view_row.options) AS selected(option);

		IF view_row.relkind = 'm' THEN
			EXECUTE pg_catalog.format('CREATE MATERIALIZED VIEW %I.%I%s%s%s AS %s%s',
				view_row.schema_name, view_row.view_name,
				CASE WHEN view_columns IS NULL THEN '' ELSE pg_catalog.format(' (%s)', view_columns) END,
				CASE WHEN opts_sql IS NULL THEN '' ELSE pg_catalog.format(' WITH (%s)', opts_sql) END,
				CASE WHEN view_row.tablespace_name IS NULL THEN '' ELSE pg_catalog.format(' TABLESPACE %I', view_row.tablespace_name) END,
				view_row.view_definition,
				CASE WHEN COALESCE(view_row.relispopulated, true) THEN '' ELSE ' WITH NO DATA' END);
		ELSE
			EXECUTE pg_catalog.format('CREATE VIEW %I.%I%s%s AS %s',
				view_row.schema_name, view_row.view_name,
				CASE WHEN view_columns IS NULL THEN '' ELSE pg_catalog.format(' (%s)', view_columns) END,
				CASE WHEN opts_sql IS NULL THEN '' ELSE pg_catalog.format(' WITH (%s)', opts_sql) END,
				view_row.view_definition);
		END IF;

		SELECT e.extname INTO owning_extension
		FROM pg_catalog.pg_depend AS d
		JOIN pg_catalog.pg_extension AS e ON e.oid = d.refobjid
		WHERE d.classid = 'pg_catalog.pg_class'::regclass
		  AND d.objid = pg_catalog.format('%I.%I', view_row.schema_name, view_row.view_name)::regclass
		  AND d.refclassid = 'pg_catalog.pg_extension'::regclass
		  AND d.deptype = 'e';
		IF owning_extension IS NOT NULL THEN
			EXECUTE pg_catalog.format('ALTER EXTENSION %I DROP %s %I.%I',
				owning_extension, relkind_word, view_row.schema_name, view_row.view_name);
		END IF;

		IF view_row.owner_name IS DISTINCT FROM current_user THEN
			EXECUTE pg_catalog.format('ALTER %s %I.%I OWNER TO %I',
				relkind_word, view_row.schema_name, view_row.view_name, view_row.owner_name);
		END IF;

		IF view_row.relkind = 'm' THEN
			FOR mv_index_row IN
				SELECT * FROM pg_catalog.jsonb_to_recordset(
					COALESCE(view_row.matview_indexes, '[]'::jsonb))
				AS mi(index_definition text, index_schema text, index_name text,
					index_tablespace text, index_options text[], is_clustered boolean,
					comment text, column_stats jsonb)
			LOOP
				PERFORM topology._postgis_topology_upgrade_exec_as(
					view_row.owner_oid, mv_index_row.index_definition);
				IF mv_index_row.index_tablespace IS NOT NULL THEN
					EXECUTE pg_catalog.format('ALTER INDEX %I.%I SET TABLESPACE %I',
						mv_index_row.index_schema, mv_index_row.index_name,
						mv_index_row.index_tablespace);
				END IF;
				IF mv_index_row.index_options IS NOT NULL THEN
					EXECUTE pg_catalog.format('ALTER INDEX %I.%I SET (%s)',
						mv_index_row.index_schema, mv_index_row.index_name,
						pg_catalog.array_to_string(mv_index_row.index_options, ', '));
				END IF;
				IF mv_index_row.comment IS NOT NULL THEN
					EXECUTE pg_catalog.format('COMMENT ON INDEX %I.%I IS %L',
						mv_index_row.index_schema, mv_index_row.index_name,
						mv_index_row.comment);
				END IF;
				FOR stat_row IN
					SELECT * FROM pg_catalog.jsonb_to_recordset(
						COALESCE(mv_index_row.column_stats, '[]'::jsonb))
					AS s(attnum smallint, stattarget integer)
				LOOP
					EXECUTE pg_catalog.format(
						'ALTER INDEX %I.%I ALTER COLUMN %s SET STATISTICS %s',
						mv_index_row.index_schema, mv_index_row.index_name,
						stat_row.attnum, stat_row.stattarget);
				END LOOP;
				IF COALESCE(mv_index_row.is_clustered, false) THEN
					EXECUTE pg_catalog.format('ALTER TABLE %I.%I CLUSTER ON %I',
						view_row.schema_name, view_row.view_name, mv_index_row.index_name);
				END IF;
			END LOOP;
		END IF;

		IF view_row.relkind = 'v' THEN
			FOR default_row IN
				SELECT * FROM pg_catalog.jsonb_to_recordset(
					COALESCE(default_rows, '[]'::jsonb))
				AS d(schema_name text, relation_name text, relation_kind text,
					column_name text, default_expression text)
				WHERE relation_kind = 'v'
				  AND schema_name = view_row.schema_name
				  AND relation_name = view_row.view_name
			LOOP
				EXECUTE pg_catalog.format(
					'ALTER VIEW %I.%I ALTER COLUMN %I SET DEFAULT %s',
					default_row.schema_name, default_row.relation_name,
					default_row.column_name, default_row.default_expression);
			END LOOP;
		END IF;

		IF can_switch_role AND view_row.owner_name IS DISTINCT FROM current_user THEN
			EXECUTE pg_catalog.format('SET ROLE %I', view_row.owner_name);
		END IF;
		IF view_row.acl IS NULL THEN
			FOR view_acl_row IN
				SELECT DISTINCT acl.grantee,
					CASE WHEN acl.grantee = 0 THEN 'PUBLIC'
						ELSE pg_catalog.quote_ident(role.rolname) END AS grantee_sql
				FROM pg_catalog.pg_class AS created
				JOIN pg_catalog.pg_namespace AS ns ON ns.oid = created.relnamespace
				CROSS JOIN LATERAL pg_catalog.aclexplode(created.relacl) AS acl
				LEFT JOIN pg_catalog.pg_roles AS role ON role.oid = acl.grantee
				WHERE ns.nspname = view_row.schema_name
				  AND created.relname = view_row.view_name
				  AND created.relacl IS NOT NULL
				  AND created.relacl::text <> '{}'
				  AND acl.grantee <> created.relowner
			LOOP
				EXECUTE pg_catalog.format('REVOKE ALL ON %I.%I FROM %s',
					view_row.schema_name, view_row.view_name, view_acl_row.grantee_sql);
			END LOOP;
		ELSE
			IF EXISTS (
				SELECT 1 FROM pg_catalog.pg_class AS created
				JOIN pg_catalog.pg_namespace AS ns ON ns.oid = created.relnamespace
				WHERE ns.nspname = view_row.schema_name
				  AND created.relname = view_row.view_name
				  AND created.relacl IS NULL) THEN
				EXECUTE pg_catalog.format('REVOKE ALL ON %I.%I FROM %I, PUBLIC',
					view_row.schema_name, view_row.view_name, view_row.owner_name);
			ELSE
				FOR view_acl_row IN
					SELECT DISTINCT acl.grantee,
						CASE WHEN acl.grantee = 0 THEN 'PUBLIC'
							ELSE pg_catalog.quote_ident(role.rolname) END AS grantee_sql
					FROM pg_catalog.pg_class AS created
					JOIN pg_catalog.pg_namespace AS ns ON ns.oid = created.relnamespace
					CROSS JOIN LATERAL pg_catalog.aclexplode(created.relacl) AS acl
					LEFT JOIN pg_catalog.pg_roles AS role ON role.oid = acl.grantee
					WHERE ns.nspname = view_row.schema_name
					  AND created.relname = view_row.view_name
					  AND created.relacl IS NOT NULL
					  AND created.relacl::text <> '{}'
				LOOP
					EXECUTE pg_catalog.format('REVOKE ALL ON %I.%I FROM %s',
						view_row.schema_name, view_row.view_name, view_acl_row.grantee_sql);
				END LOOP;
			END IF;
		END IF;
		FOR view_acl_row IN
			SELECT DISTINCT a.attname AS column_name, acl.grantee,
				CASE WHEN acl.grantee = 0 THEN 'PUBLIC'
					ELSE pg_catalog.quote_ident(role.rolname) END AS grantee_sql
			FROM pg_catalog.pg_class AS created
			JOIN pg_catalog.pg_namespace AS ns ON ns.oid = created.relnamespace
			JOIN pg_catalog.pg_attribute AS a ON a.attrelid = created.oid
			CROSS JOIN LATERAL pg_catalog.aclexplode(a.attacl) AS acl
			LEFT JOIN pg_catalog.pg_roles AS role ON role.oid = acl.grantee
			WHERE ns.nspname = view_row.schema_name AND created.relname = view_row.view_name
			  AND a.attnum > 0 AND NOT a.attisdropped
			  AND a.attacl IS NOT NULL AND a.attacl::text <> '{}'
			  AND (view_row.column_acls IS NOT NULL OR acl.grantee <> created.relowner)
		LOOP
			EXECUTE pg_catalog.format('REVOKE ALL (%I) ON %I.%I FROM %s',
				view_acl_row.column_name, view_row.schema_name, view_row.view_name,
				view_acl_row.grantee_sql);
		END LOOP;
		IF current_user IS DISTINCT FROM prior_current_user THEN
			IF prior_current_user = prior_session_user THEN
				EXECUTE 'RESET ROLE';
			ELSE
				EXECUTE pg_catalog.format('SET ROLE %I', prior_current_user);
			END IF;
		END IF;

		replaced_grantors := ARRAY[]::text[];
		IF view_row.acl IS NOT NULL AND view_row.acl <> '{}' THEN
			FOR view_acl_row IN
				WITH RECURSIVE parsed_acl AS (
					SELECT acl.grantor,
						grantor.rolname AS grantor_name,
						acl.grantee,
						acl.privilege_type,
						acl.is_grantable,
						CASE WHEN acl.grantee = 0 THEN 'PUBLIC'
							ELSE pg_catalog.quote_ident(role.rolname) END AS grantee_sql
					FROM pg_catalog.aclexplode(view_row.acl::pg_catalog.aclitem[]) AS acl
					JOIN pg_catalog.pg_roles AS grantor ON grantor.oid = acl.grantor
					LEFT JOIN pg_catalog.pg_roles AS role ON role.oid = acl.grantee
				),
				grant_chain AS (
					SELECT p.grantor, p.grantor_name, p.grantee, p.privilege_type,
						p.is_grantable, p.grantee_sql, 0 AS depth,
						ARRAY[p.grantor] AS path
					FROM parsed_acl AS p
					WHERE p.grantor_name = view_row.owner_name
					   OR NOT EXISTS (
						SELECT 1 FROM parsed_acl AS parent
						WHERE parent.privilege_type = p.privilege_type
						  AND parent.is_grantable
						  AND parent.grantee <> 0
						  AND (parent.grantee = p.grantor
							OR pg_catalog.pg_has_role(p.grantor, parent.grantee, 'USAGE'))
						  AND parent.grantor <> p.grantor)
					UNION ALL
					SELECT child.grantor, child.grantor_name, child.grantee, child.privilege_type,
						child.is_grantable, child.grantee_sql, gc.depth + 1,
						gc.path || child.grantor
					FROM grant_chain AS gc
					JOIN parsed_acl AS child
					  ON child.privilege_type = gc.privilege_type
					 AND gc.is_grantable
					 AND gc.grantee <> 0
					 AND (gc.grantee = child.grantor
						OR pg_catalog.pg_has_role(child.grantor, gc.grantee, 'USAGE'))
					 AND NOT child.grantor = ANY(gc.path)
				),
				ordered_acl AS (
					SELECT grantor_name, privilege_type, is_grantable, grantee_sql,
						pg_catalog.min(depth) AS depth
					FROM grant_chain
					GROUP BY grantor_name, privilege_type, is_grantable, grantee_sql
				)
				SELECT grantor_name, privilege_type, is_grantable, grantee_sql
				FROM ordered_acl
				ORDER BY depth, is_grantable DESC, grantor_name, grantee_sql, privilege_type
			LOOP
				IF can_switch_role AND view_acl_row.grantor_name IS DISTINCT FROM current_user THEN
					EXECUTE pg_catalog.format('SET ROLE %I', view_acl_row.grantor_name);
				ELSIF NOT can_switch_role AND view_acl_row.grantor_name <> view_row.owner_name THEN
					replaced_grantors := pg_catalog.array_append(replaced_grantors, view_acl_row.grantor_name);
				END IF;
				EXECUTE pg_catalog.format('GRANT %s ON %I.%I TO %s%s',
					view_acl_row.privilege_type, view_row.schema_name, view_row.view_name,
					view_acl_row.grantee_sql,
					CASE WHEN view_acl_row.is_grantable THEN ' WITH GRANT OPTION' ELSE '' END);
				IF current_user IS DISTINCT FROM prior_current_user THEN
					IF prior_current_user = prior_session_user THEN
						EXECUTE 'RESET ROLE';
					ELSE
						EXECUTE pg_catalog.format('SET ROLE %I', prior_current_user);
					END IF;
				END IF;
			END LOOP;
		END IF;

		FOR view_acl_row IN
			SELECT * FROM pg_catalog.jsonb_to_recordset(COALESCE(view_row.column_acls, '[]'::jsonb))
			AS c(column_name text, acl text)
			WHERE acl IS NOT NULL AND acl <> '{}'
		LOOP
			FOR view_acl_entry IN
				WITH RECURSIVE parsed_acl AS (
					SELECT acl.grantor,
						grantor.rolname AS grantor_name,
						acl.grantee,
						acl.privilege_type,
						acl.is_grantable,
						CASE WHEN acl.grantee = 0 THEN 'PUBLIC'
							ELSE pg_catalog.quote_ident(role.rolname) END AS grantee_sql
					FROM pg_catalog.aclexplode(view_acl_row.acl::pg_catalog.aclitem[]) AS acl
					JOIN pg_catalog.pg_roles AS grantor ON grantor.oid = acl.grantor
					LEFT JOIN pg_catalog.pg_roles AS role ON role.oid = acl.grantee
				),
				grant_chain AS (
					SELECT p.grantor, p.grantor_name, p.grantee, p.privilege_type,
						p.is_grantable, p.grantee_sql, 0 AS depth,
						ARRAY[p.grantor] AS path
					FROM parsed_acl AS p
					WHERE p.grantor_name = view_row.owner_name
					   OR NOT EXISTS (
						SELECT 1 FROM parsed_acl AS parent
						WHERE parent.privilege_type = p.privilege_type
						  AND parent.is_grantable
						  AND parent.grantee <> 0
						  AND (parent.grantee = p.grantor
							OR pg_catalog.pg_has_role(p.grantor, parent.grantee, 'USAGE'))
						  AND parent.grantor <> p.grantor)
					UNION ALL
					SELECT child.grantor, child.grantor_name, child.grantee, child.privilege_type,
						child.is_grantable, child.grantee_sql, gc.depth + 1,
						gc.path || child.grantor
					FROM grant_chain AS gc
					JOIN parsed_acl AS child
					  ON child.privilege_type = gc.privilege_type
					 AND gc.is_grantable
					 AND gc.grantee <> 0
					 AND (gc.grantee = child.grantor
						OR pg_catalog.pg_has_role(child.grantor, gc.grantee, 'USAGE'))
					 AND NOT child.grantor = ANY(gc.path)
				),
				ordered_acl AS (
					SELECT grantor_name, privilege_type, is_grantable, grantee_sql,
						pg_catalog.min(depth) AS depth
					FROM grant_chain
					GROUP BY grantor_name, privilege_type, is_grantable, grantee_sql
				)
				SELECT grantor_name, privilege_type, is_grantable, grantee_sql
				FROM ordered_acl
				ORDER BY depth, is_grantable DESC, grantor_name, grantee_sql, privilege_type
			LOOP
				IF can_switch_role AND view_acl_entry.grantor_name IS DISTINCT FROM current_user THEN
					EXECUTE pg_catalog.format('SET ROLE %I', view_acl_entry.grantor_name);
				ELSIF NOT can_switch_role AND view_acl_entry.grantor_name <> view_row.owner_name THEN
					replaced_grantors := pg_catalog.array_append(replaced_grantors, view_acl_entry.grantor_name);
				END IF;
				EXECUTE pg_catalog.format('GRANT %s (%I) ON %I.%I TO %s%s',
					view_acl_entry.privilege_type, view_acl_row.column_name,
					view_row.schema_name, view_row.view_name, view_acl_entry.grantee_sql,
					CASE WHEN view_acl_entry.is_grantable THEN ' WITH GRANT OPTION' ELSE '' END);
				IF current_user IS DISTINCT FROM prior_current_user THEN
					IF prior_current_user = prior_session_user THEN
						EXECUTE 'RESET ROLE';
					ELSE
						EXECUTE pg_catalog.format('SET ROLE %I', prior_current_user);
					END IF;
				END IF;
			END LOOP;
		END LOOP;

		IF pg_catalog.cardinality(replaced_grantors) > 0 THEN
			RAISE WARNING 'Privileges on % were re-granted by the owner because role switching is unavailable (for example, under pgextwlist). Original grantors: %.',
				pg_catalog.format('%I.%I', view_row.schema_name, view_row.view_name),
				(SELECT pg_catalog.string_agg(DISTINCT pg_catalog.quote_ident(grantor), ', '
					ORDER BY pg_catalog.quote_ident(grantor))
				FROM pg_catalog.unnest(replaced_grantors) AS g(grantor))
				USING HINT = 'After the upgrade, replace the affected owner grants with grants made by their original grantors to restore delegation.';
		END IF;

		IF view_row.comment IS NOT NULL THEN
			EXECUTE pg_catalog.format('COMMENT ON %s %I.%I IS %L',
				relkind_word, view_row.schema_name, view_row.view_name, view_row.comment);
		END IF;
		FOR view_comment_row IN
			SELECT * FROM pg_catalog.jsonb_to_recordset(COALESCE(view_row.column_comments, '[]'::jsonb))
			AS cc(column_name text, comment text)
		LOOP
			EXECUTE pg_catalog.format('COMMENT ON COLUMN %I.%I.%I IS %L',
				view_row.schema_name, view_row.view_name,
				view_comment_row.column_name, view_comment_row.comment);
		END LOOP;
	END LOOP;

	-- Recompute planner statistics on affected root tables and populated matviews.
	FOR carrier IN
		SELECT * FROM pg_catalog.jsonb_to_recordset(COALESCE(analyze_rows, '[]'::jsonb))
		AS c(schema_name text, relation_name text)
	LOOP
		EXECUTE pg_catalog.format('ANALYZE %I.%I', carrier.schema_name, carrier.relation_name);
	END LOOP;
	FOR view_row IN
		SELECT * FROM pg_catalog.jsonb_to_recordset(COALESCE(view_rows, '[]'::jsonb))
		AS v(relkind text, schema_name text, view_name text, relispopulated boolean)
		WHERE relkind = 'm' AND COALESCE(relispopulated, false)
	LOOP
		EXECUTE pg_catalog.format('ANALYZE %I.%I', view_row.schema_name, view_row.view_name);
	END LOOP;

	PERFORM pg_catalog.set_config('extra_float_digits', prior_extra_float_digits, true);
	PERFORM pg_catalog.set_config('DateStyle', prior_datestyle, true);
	PERFORM pg_catalog.set_config('TimeZone', prior_timezone, true);
	PERFORM pg_catalog.set_config('IntervalStyle', prior_intervalstyle, true);
	PERFORM pg_catalog.set_config('xmloption', prior_xmloption, true);
	PERFORM pg_catalog.set_config('search_path', prior_search_path, true);

	RAISE INFO 'Upgraded %.% from % to %', type_name, attr_name, old_attr_type, new_attr_type;
END;
$$ LANGUAGE 'plpgsql';

-- Add useslargeids to topology
CREATE OR REPLACE FUNCTION _postgis_add_column_to_table(
  tab regclass,
	columnname name,
	data_type text,
	is_not_null BOOLEAN,
	default_value text,
	deprecated_in_version text
	) RETURNS void
AS $BODY$
DECLARE
	schemaname TEXT;
	tablename TEXT;
	default_clause TEXT := '';
	null_clause TEXT := '';
	sql text;
BEGIN
	-- Check if the table exists and get its schema and name
	SELECT n.nspname::text, c.relname::text INTO schemaname, tablename
  FROM pg_catalog.pg_class c
  JOIN pg_catalog.pg_namespace n ON c.relnamespace = n.oid
  WHERE c.oid = tab;

  IF NOT EXISTS(SELECT 1 FROM information_schema.columns
    WHERE table_schema=schemaname AND table_name=tablename AND column_name=columnname)
  THEN
		IF is_not_null THEN
			null_clause := 'NOT NULL';
		END IF;

		IF pg_catalog.LENGTH(default_value) > 0 THEN
			default_clause := 'DEFAULT ' || default_value;
		END IF;

		-- Add the column
		-- Postgres manages adding the column with default and not null correctly
		-- See https://www.postgresql.org/docs/current/sql-altertable.html
		sql := pg_catalog.format(
			'ALTER TABLE %s ADD COLUMN %s %s %s %s',
			tab::text,
			columnname,
			data_type,
			null_clause,
			default_clause
		);

		-- RAISE INFO 'SQL: %', sql;
		EXECUTE sql;


		RAISE INFO 'Modified % added %(%)', tab::text, columnname, data_type;
  END IF;
END;
$BODY$ LANGUAGE 'plpgsql' SET search_path = pg_catalog;

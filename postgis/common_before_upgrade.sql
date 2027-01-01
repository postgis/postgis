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
	deprecated_in_version text DEFAULT 'xxx'
) RETURNS void AS $$
DECLARE
	sql text;
	postgis_namespace OID;
	postgis_nspname text;
	matching_function pg_catalog.pg_proc;
	detail TEXT;
	deprecated_suffix TEXT := pg_catalog.concat('_deprecated_by_postgis_', deprecated_in_version);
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
			pg_catalog.concat(matching_function.proname, deprecated_suffix)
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

CREATE OR REPLACE FUNCTION _postgis_drop_function_by_signature(
  function_signature text,
  deprecated_in_version text DEFAULT 'xxx'
) RETURNS void AS $$
DECLARE
	sql text;
	detail TEXT;
	newname TEXT;
	proc RECORD;
	deprecated_suffix TEXT := pg_catalog.concat('_deprecated_by_postgis_', deprecated_in_version);
BEGIN

	-- Check if the deprecated function exists
	BEGIN

		SELECT *
		FROM pg_catalog.pg_proc
		WHERE oid = function_signature::pg_catalog.regprocedure::pg_catalog.oid
		INTO STRICT proc;

	EXCEPTION
	WHEN undefined_function OR undefined_object THEN
		RAISE DEBUG 'Deprecated function % does not exist', function_signature;
		RETURN;
	WHEN others THEN
		GET STACKED DIAGNOSTICS detail := PG_EXCEPTION_DETAIL;
		RAISE WARNING 'Could not check deprecated function % existance, got % (%), assuming it does not exist',
			function_signature, SQLERRM, SQLSTATE
		USING DETAIL = detail;
		RETURN;
	END;

	sql := pg_catalog.format(
		'ALTER FUNCTION %s RENAME TO %I',
		proc.oid::pg_catalog.regprocedure,
		pg_catalog.concat(proc.proname, deprecated_suffix)
	);
	EXECUTE sql;

END;
$$ LANGUAGE plpgsql;

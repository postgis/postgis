-- Verify version and install/upgrade helpers ignore shadowed operators and
-- functions placed on the caller's search_path.
BEGIN;
CREATE SCHEMA pgis_sp_trap;
CREATE TABLE pgis_sp_trap.hits(name text);

CREATE FUNCTION pgis_sp_trap.hit(label text) RETURNS boolean
LANGUAGE plpgsql AS $$
BEGIN
	INSERT INTO pgis_sp_trap.hits VALUES (label);
	RETURN false;
END;
$$;

CREATE FUNCTION pgis_sp_trap.lt_int_arr(int[], int[]) RETURNS boolean
LANGUAGE sql AS $$ SELECT pgis_sp_trap.hit('<(int[],int[])') AND ($1 OPERATOR(pg_catalog.<) $2) $$;
CREATE OPERATOR pgis_sp_trap.< (FUNCTION = pgis_sp_trap.lt_int_arr, LEFTARG = int[], RIGHTARG = int[]);

CREATE FUNCTION pgis_sp_trap.gt_int_arr(int[], int[]) RETURNS boolean
LANGUAGE sql AS $$ SELECT pgis_sp_trap.hit('>(int[],int[])') AND ($1 OPERATOR(pg_catalog.>) $2) $$;
CREATE OPERATOR pgis_sp_trap.> (FUNCTION = pgis_sp_trap.gt_int_arr, LEFTARG = int[], RIGHTARG = int[]);

CREATE FUNCTION pgis_sp_trap.ne_text_arr(text[], text[]) RETURNS boolean
LANGUAGE sql AS $$ SELECT pgis_sp_trap.hit('<>(text[],text[])') AND ($1 OPERATOR(pg_catalog.<>) $2) $$;
CREATE OPERATOR pgis_sp_trap.<> (FUNCTION = pgis_sp_trap.ne_text_arr, LEFTARG = text[], RIGHTARG = text[]);

CREATE FUNCTION pgis_sp_trap.eq_oid_regclass(oid, regclass) RETURNS boolean
LANGUAGE sql AS $$ SELECT pgis_sp_trap.hit('=(oid,regclass)') AND ($1 OPERATOR(pg_catalog.=) $2::pg_catalog.oid) $$;
CREATE OPERATOR pgis_sp_trap.= (FUNCTION = pgis_sp_trap.eq_oid_regclass, LEFTARG = oid, RIGHTARG = regclass);

CREATE FUNCTION pgis_sp_trap.eq_oid_regproc(oid, regproc) RETURNS boolean
LANGUAGE sql AS $$ SELECT pgis_sp_trap.hit('=(oid,regproc)') AND ($1 OPERATOR(pg_catalog.=) $2::pg_catalog.oid) $$;
CREATE OPERATOR pgis_sp_trap.= (FUNCTION = pgis_sp_trap.eq_oid_regproc, LEFTARG = oid, RIGHTARG = regproc);

CREATE FUNCTION pgis_sp_trap.eq_oid_regprocedure(oid, regprocedure) RETURNS boolean
LANGUAGE sql AS $$ SELECT pgis_sp_trap.hit('=(oid,regprocedure)') AND ($1 OPERATOR(pg_catalog.=) $2::pg_catalog.oid) $$;
CREATE OPERATOR pgis_sp_trap.= (FUNCTION = pgis_sp_trap.eq_oid_regprocedure, LEFTARG = oid, RIGHTARG = regprocedure);

CREATE FUNCTION pgis_sp_trap.re_name_text(name, text) RETURNS boolean
LANGUAGE sql AS $$ SELECT pgis_sp_trap.hit('~(name,text)') AND ($1 OPERATOR(pg_catalog.~) $2) $$;
CREATE OPERATOR pgis_sp_trap.~ (FUNCTION = pgis_sp_trap.re_name_text, LEFTARG = name, RIGHTARG = text);

CREATE FUNCTION pgis_sp_trap.format(text, name) RETURNS text
LANGUAGE plpgsql AS $$
BEGIN
	PERFORM pgis_sp_trap.hit('format(text,name)');
	RETURN pg_catalog.format($1, $2);
END;
$$;

SELECT set_config('search_path', current_setting('search_path') || ', pgis_sp_trap', true) IS NOT NULL;

SELECT 'cmp_key', _postgis_scripts_version_cmp_key('3.8.0dev') IS NOT NULL;
SELECT 'lib_ver', _postgis_check_library_version(postgis_lib_version(), postgis_lib_version());
SELECT 'has_dep', _postgis_has_deprecated_functions() IS NOT NULL;
SELECT 'full_ver', postgis_full_version() IS NOT NULL;
SELECT 'full_ver_json', postgis_full_version_json() IS NOT NULL;

SELECT 'attacker_hits', count(*) FROM pgis_sp_trap.hits;
ROLLBACK;

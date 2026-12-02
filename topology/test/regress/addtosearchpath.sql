SET client_min_messages = error;

-- The pre-install overload records a call instead of changing privileges.
SELECT 'addtosearchpath-install-safe',
       pg_catalog.to_regclass('public.addtosearchpath_overload_marker') IS NOT NULL
       AND NOT EXISTS (
           SELECT 1 FROM public.addtosearchpath_overload_marker
       )
       AND EXISTS (
           SELECT 1
           FROM pg_catalog.pg_db_role_setting AS settings,
                pg_catalog.unnest(settings.setconfig) AS config(setting)
           WHERE settings.setdatabase = (
                     SELECT oid
                     FROM pg_catalog.pg_database
                     WHERE datname = pg_catalog.current_database()
                 )
             AND settings.setrole = 0
             AND pg_catalog.regexp_replace(config.setting, '^search_path=', '')
                 ~ '(^|,[[:space:]]*)topology([[:space:]]*,|$)'
       );

DROP FUNCTION topology.AddToSearchPath(text);
DROP TABLE IF EXISTS public.addtosearchpath_overload_marker;

-- DEFAULT is also a valid schema identifier in search_path. Re-parsing it as
-- an ALTER DATABASE value treats it as the DEFAULT keyword instead.
SELECT pg_catalog.set_config('search_path', 'default, public', false);
SELECT pg_catalog.format(
    'ALTER DATABASE %I SET search_path FROM CURRENT',
    pg_catalog.current_database()
) \gexec
SELECT pg_catalog.rtrim(topology.AddToSearchPath('topology'::varchar));
SELECT 'addtosearchpath-default-schema',
       pg_catalog.current_setting('search_path') = 'default, public, topology';
SELECT pg_catalog.format(
    'ALTER DATABASE %I SET search_path = "$user", public, topology',
    pg_catalog.current_database()
) \gexec
SELECT pg_catalog.set_config('search_path', '"$user", public, topology', false) IS NOT NULL;

-- The configured path can put a writable schema ahead of pg_catalog.  The
-- helper must still resolve catalog functions after applying that path.
CREATE SCHEMA sec037_search_path_shadow;
CREATE TABLE public.addtosearchpath_shadow_marker (called text NOT NULL);
CREATE FUNCTION sec037_search_path_shadow.current_database() RETURNS name
LANGUAGE plpgsql AS $$
BEGIN
    INSERT INTO public.addtosearchpath_shadow_marker VALUES ('current_database');
    RETURN pg_catalog.current_database();
END
$$;
CREATE FUNCTION sec037_search_path_shadow.quote_ident(text) RETURNS text
LANGUAGE plpgsql AS $$
BEGIN
    INSERT INTO public.addtosearchpath_shadow_marker VALUES ('quote_ident');
    RETURN pg_catalog.quote_ident($1);
END
$$;
SELECT pg_catalog.format(
    'ALTER DATABASE %I SET search_path = sec037_search_path_shadow, pg_catalog',
    pg_catalog.current_database()
) \gexec
SELECT pg_catalog.rtrim(topology.AddToSearchPath('topology'::varchar));
SELECT 'shadow_calls', called, count(*)
FROM public.addtosearchpath_shadow_marker
GROUP BY called ORDER BY called;
SELECT 'addtosearchpath-catalog-functions-not-shadowed',
       pg_catalog.to_regclass('public.addtosearchpath_shadow_marker') IS NOT NULL
       AND NOT EXISTS (SELECT FROM public.addtosearchpath_shadow_marker);
SELECT pg_catalog.format(
    'ALTER DATABASE %I SET search_path = "$user", public, topology',
    pg_catalog.current_database()
) \gexec
DROP FUNCTION sec037_search_path_shadow.current_database();
DROP FUNCTION sec037_search_path_shadow.quote_ident(text);
DROP TABLE public.addtosearchpath_shadow_marker;
DROP SCHEMA sec037_search_path_shadow;

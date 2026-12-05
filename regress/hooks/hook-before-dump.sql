-- The after-create-db hook reinstalls this sentinel in the recreated database.
-- Scripts older than the loaded library may still have a geometry_columns
-- view that bound to the sentinel; the restore rebuilds it from new scripts.
DO $$
BEGIN
	IF public.postgis_scripts_installed() <> public.postgis_scripts_released() THEN
		DROP FUNCTION IF EXISTS public.acldefault(pg_catalog.text, pg_catalog.oid) CASCADE;
	ELSE
		DROP FUNCTION IF EXISTS public.acldefault(pg_catalog.text, pg_catalog.oid);
	END IF;
END;
$$;

-- #6063: Application tables can share the names of topology catalogs.
CREATE SCHEMA restore_app;
CREATE TABLE restore_app.layer (id integer PRIMARY KEY);
INSERT INTO restore_app.layer VALUES (1), (2);
CREATE TABLE public.layer (id integer PRIMARY KEY);
INSERT INTO public.layer VALUES (3), (4);
CREATE TABLE public.topology (id serial PRIMARY KEY, name text UNIQUE);
INSERT INTO public.topology (name) VALUES ('first'), ('second');
GRANT SELECT ON public.topology TO PUBLIC;

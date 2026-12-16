-- The after-create hook rejects geometry_columns binding to this sentinel.
-- On an unpackaged upgrade, restore rebuilds old-script views from new scripts.
DROP FUNCTION IF EXISTS public.acldefault(pg_catalog.text, pg_catalog.oid) CASCADE;

-- #6063: Application tables can share the names of topology catalogs.
CREATE SCHEMA restore_app;
CREATE TABLE restore_app.timing_calibration AS
SELECT NULLIF(current_setting('test.executor_slow_factor', true), '') IS NOT NULL AS configured;
CREATE TABLE restore_app.layer (id integer PRIMARY KEY);
INSERT INTO restore_app.layer VALUES (1), (2);
CREATE TABLE public.layer (id integer PRIMARY KEY);
INSERT INTO public.layer VALUES (3), (4);
CREATE TABLE public.topology (id serial PRIMARY KEY, name text UNIQUE);
INSERT INTO public.topology (name) VALUES ('first'), ('second');
GRANT SELECT ON public.topology TO PUBLIC;

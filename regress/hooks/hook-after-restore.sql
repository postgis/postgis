INSERT INTO public.topology (name) VALUES ('third');
DO $$
BEGIN
  -- ALTER DATABASE SET requires database ownership.
  IF EXISTS (
    SELECT FROM pg_catalog.pg_database AS db
    WHERE db.datname = pg_catalog.current_database()
      AND pg_catalog.pg_has_role(db.datdba, 'USAGE')
      AND NOT EXISTS (
        SELECT FROM pg_catalog.pg_db_role_setting AS settings,
                    pg_catalog.unnest(settings.setconfig) AS config(setting)
        WHERE settings.setdatabase = db.oid AND settings.setrole = 0
          AND config.setting LIKE 'test.executor_slow_factor=%'
      )
  ) THEN
    RAISE EXCEPTION 'Executor timing was not calibrated after restore';
  END IF;
  IF (SELECT array_agg(id ORDER BY id) FROM restore_app.layer)
     IS DISTINCT FROM ARRAY[1, 2] THEN
    RAISE EXCEPTION 'Hard upgrade did not restore the rows in restore_app.layer';
  END IF;
  IF (SELECT array_agg(id ORDER BY id) FROM public.layer)
     IS DISTINCT FROM ARRAY[3, 4] THEN
    RAISE EXCEPTION 'Hard upgrade did not restore the rows in public.layer';
  END IF;
  IF NOT EXISTS (
    SELECT 1 FROM pg_catalog.pg_constraint
    WHERE conrelid = 'public.layer'::regclass AND contype = 'p'
  ) THEN
    RAISE EXCEPTION 'Hard upgrade did not restore the primary key in public.layer';
  END IF;
  IF (SELECT array_agg(name ORDER BY id) FROM public.topology)
     IS DISTINCT FROM ARRAY['first', 'second', 'third']
     OR (SELECT id FROM public.topology WHERE name = 'third') IS DISTINCT FROM 3 THEN
    RAISE EXCEPTION 'Hard upgrade did not restore rows and sequence state in public.topology';
  END IF;
  IF (SELECT array_agg(contype ORDER BY contype) FROM pg_catalog.pg_constraint
      WHERE conrelid = 'public.topology'::regclass AND contype IN ('p', 'u'))
     IS DISTINCT FROM ARRAY['p'::"char", 'u'::"char"] THEN
    RAISE EXCEPTION 'Hard upgrade did not restore the keys in public.topology';
  END IF;
END;
$$;
DROP TABLE public.topology;
DROP TABLE public.layer;
DROP TABLE restore_app.layer;
DROP SCHEMA restore_app;

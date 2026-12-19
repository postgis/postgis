SET search_path = pg_catalog;
SELECT pg_catalog.set_config('postgis_test.converted', :'converted', false);

DO $check$
DECLARE
    converted boolean := current_setting('postgis_test.converted')::boolean;
    point_col text := repeat('G', 63);
    survey regclass := '"Map data"."Survey ""points"""';
    test record;
    actual text;
BEGIN
    FOR test IN SELECT * FROM (VALUES
        (survey, point_col, 'geometry(Point,4326)'),
        (survey, 'area', 'geometry(Polygon,3857)'),
        (survey, 'path', 'geometry(LineString,4326)'),
        ('public.survey_child'::regclass, point_col, 'geometry(Point,4326)'),
        ('public.survey_grandchild'::regclass, point_col, 'geometry(Point,4326)'),
        ('"Map data".survey_view'::regclass, 'area', 'geometry(Polygon,3857)'),
        ('public.legacy'::regclass, 'g', 'geometry(Point,4326)'),
        ('public.table_options'::regclass, 'g', 'geometry(Point,4326)')
    ) AS columns(rel, col, typ)
    LOOP
        SELECT replace(format_type(atttypid, atttypmod), 'public.', '') INTO actual
          FROM pg_attribute WHERE attrelid = test.rel AND attname = test.col;
        IF actual IS DISTINCT FROM (CASE WHEN converted THEN test.typ ELSE 'geometry' END) THEN
            RAISE EXCEPTION 'column %.% has unexpected type % (converted=%)',
                test.rel, test.col, actual, converted;
        END IF;
    END LOOP;

    FOR test IN SELECT * FROM (VALUES
        (survey, 'point_z', 3), (survey, 'point_m', 3), (survey, 'point_zm', 3),
        (survey, 'multi', 3), (survey, 'collection', 3), (survey, 'unknown', 3),
        ('"Map data"."Annotated points"'::regclass, 'g', 3),
        ('public.multi_a'::regclass, 'g', 3), ('public.multi_b'::regclass, 'g', 0),
        ('public.multi_child'::regclass, 'g', 3), ('public.partitioned'::regclass, 'g', 3),
        ('"Map data"."Part ""one"""'::regclass, 'g', 3), ('public.guarded'::regclass, 'g', 3),
        ('public.duplicate'::regclass, 'checked', 4), ('public.legacy_late'::regclass, 'g', 1)
    ) AS columns(rel, col, checks)
    LOOP
        IF NOT EXISTS (
            SELECT FROM pg_attribute WHERE attrelid = test.rel AND attname = test.col AND atttypmod = -1
        ) OR (test.rel <> survey AND test.checks <> (
            SELECT count(*) FROM pg_constraint WHERE conrelid = test.rel AND contype = 'c'
        )) THEN
            RAISE EXCEPTION 'ineligible column %.% changed during restore', test.rel, test.col;
        END IF;
    END LOOP;

    IF (SELECT obj_description(oid, 'pg_constraint') FROM pg_constraint
        WHERE conrelid = '"Map data"."Annotated points"'::regclass AND conname = 'enforce_srid_g')
        IS DISTINCT FROM 'Municipal points use EPSG 4326' THEN
        RAISE EXCEPTION 'lost geometry constraint comment';
    END IF;

    IF (SELECT count(*) FROM pg_constraint WHERE conrelid = survey AND contype = 'c')
        <> (CASE WHEN converted THEN 18 ELSE 27 END) THEN
        RAISE EXCEPTION 'unexpected number of survey CHECK constraints';
    END IF;
    IF NOT EXISTS (SELECT FROM "Map data"."Survey ""points""" WHERE id = 1
        AND note = 'CREATE TABLE example (g geometry);'
        AND public.ST_IsEmpty(area) AND public.ST_IsEmpty(path)
        AND public.ST_NDims(point_z) = 3 AND public.ST_NDims(point_m) = 3
        AND public.ST_NDims(point_zm) = 4
        AND public.ST_SRID(unknown) = 0)
       OR NOT EXISTS (SELECT FROM "Map data"."Survey ""points""" WHERE id = 5
           AND public.ST_NPoints(path) = 2 AND public.ST_Length(path) = 0)
       OR (SELECT note FROM "Map data"."Survey ""points""" WHERE id = 2)
           IS DISTINCT FROM 'SET search_path = public;' THEN
        RAISE EXCEPTION 'archive data changed during restore';
    END IF;
    IF NOT EXISTS (SELECT FROM public.multi_child WHERE id = 1 AND public.ST_SRID(g) = 4326)
       OR NOT EXISTS (SELECT FROM ONLY "Map data"."Part ""one""" WHERE id = 1)
       OR NOT EXISTS (SELECT FROM "Map data".spatial_ref_sys WHERE id = 9999999)
       OR NOT EXISTS (SELECT FROM "Map data".survey_view WHERE id = 1 AND public.ST_IsEmpty(area))
       OR NOT EXISTS (SELECT FROM pg_class WHERE oid = 'public.table_options'::regclass
           AND reloptions = ARRAY['fillfactor=70'])
       OR NOT EXISTS (SELECT FROM pg_attribute WHERE attrelid = survey AND attname = 'geog'
           AND format_type(atttypid, atttypmod) = 'public.geography(Point,4326)')
       OR NOT EXISTS (SELECT FROM pg_attribute WHERE attrelid = survey AND attname = 'geoms'
           AND format_type(atttypid, atttypmod) = 'public.geometry[]')
       OR NOT EXISTS (SELECT FROM pg_attribute WHERE attrelid = survey AND attname = 'existing'
           AND format_type(atttypid, atttypmod) = 'public.geometry(Point,4326)') THEN
        RAISE EXCEPTION 'non-converted archive objects changed';
    END IF;

    EXECUTE format('PREPARE insert_srid_zero AS INSERT INTO %s (id, %I) VALUES ($1, $2)',
                   survey, point_col);
    BEGIN
        EXECUTE 'EXECUTE insert_srid_zero(3, public.ST_Point(1, 2))';
        IF NOT converted THEN
            RAISE EXCEPTION 'the original SRID CHECK accepted SRID 0';
        END IF;
        EXECUTE format('SELECT public.ST_SRID(%I) FROM %s WHERE id = 3', point_col, survey)
            INTO actual;
        IF actual IS DISTINCT FROM '4326' THEN
            RAISE EXCEPTION 'the restored typmod did not assign SRID 4326';
        END IF;
    EXCEPTION WHEN check_violation THEN
        IF converted THEN RAISE; END IF;
    END;
    BEGIN
        EXECUTE 'EXECUTE insert_srid_zero(3, public.ST_Point(1, 2, 3857))';
        RAISE EXCEPTION 'the restored column accepted the wrong SRID';
    EXCEPTION WHEN check_violation OR invalid_parameter_value THEN
        NULL;
    END;

    BEGIN
        EXECUTE 'EXECUTE insert_srid_zero(4, ''SRID=4326;MULTIPOINT EMPTY'')';
        IF NOT converted THEN
            RAISE EXCEPTION 'the original geometry type CHECK accepted MULTIPOINT EMPTY';
        END IF;
        EXECUTE format('SELECT public.GeometryType(%I) FROM %s WHERE id = 4', point_col, survey)
            INTO actual;
        IF actual IS DISTINCT FROM 'POINT' THEN
            RAISE EXCEPTION 'the restored typmod did not normalize MULTIPOINT EMPTY';
        END IF;
    EXCEPTION WHEN check_violation THEN
        IF converted THEN RAISE; END IF;
    END;

    CREATE TEMP TABLE tmp_geom AS SELECT area FROM "Map data"."Survey ""points""" WHERE id=1;
    IF NOT (SELECT public.ST_IsEmpty(area) FROM pg_temp.tmp_geom) THEN
        RAISE EXCEPTION 'schema-qualified access through pg_temp lost geometry values';
    END IF;
END;
$check$;

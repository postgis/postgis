-- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
--
--
-- PostGIS - Spatial Types for PostgreSQL
-- http://postgis.net
--
-- Copyright (C) 2011-2020 Sandro Santilli <strk@kbt.io>
-- Copyright (C) 2010-2012 Regina Obe <lr@pcorp.us>
-- Copyright (C) 2009      Paul Ramsey <pramsey@cleverelephant.ca>
--
-- This is free software; you can redistribute and/or modify it under
-- the terms of the GNU General Public Licence. See the COPYING file.
--
-- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -
--
-- This file contains drop commands for obsoleted items that need
-- to be dropped _after_ upgrade of old functions.
-- Changes to this file affect postgis_upgrade*.sql script.
--
-- - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - - -

-- WKT2 definitions can exceed the former 2048-character limit. PostgreSQL
-- refuses ALTER COLUMN TYPE while views depend on the column, so preserve and
-- recreate those views around the widening. Replacing the column or using
-- CASCADE would lose data or user objects; already-text installs need no work.
DO $$
DECLARE
  srs_oid oid := pg_catalog.to_regclass('spatial_ref_sys');
  old_search_path text := pg_catalog.current_setting('search_path');
  view_rec record;
  grant_rec record;
  saved_views jsonb;
BEGIN
  IF srs_oid IS NULL THEN
    RETURN;
  END IF;
  PERFORM pg_catalog.set_config('search_path', 'pg_catalog', true);
  IF EXISTS (
    SELECT 1
    FROM pg_catalog.pg_attribute
    WHERE attrelid = srs_oid
      AND attname = 'srtext'
      AND atttypid <> 'pg_catalog.text'::pg_catalog.regtype
      AND NOT attisdropped
  ) THEN
    -- Extension updates run with temp-table creation restricted. Keep this
    -- bounded catalog snapshot in the PL/pgSQL invocation instead.
    WITH RECURSIVE dependent_views(view_oid, depth) AS (
      SELECT DISTINCT rewrite.ev_class, 0
      FROM pg_catalog.pg_depend dependency
      JOIN pg_catalog.pg_rewrite rewrite ON rewrite.oid = dependency.objid
      WHERE dependency.refclassid = 'pg_catalog.pg_class'::pg_catalog.regclass
        AND dependency.refobjid = srs_oid
        AND dependency.refobjsubid = (
          SELECT attnum FROM pg_catalog.pg_attribute
          WHERE attrelid = srs_oid
            AND attname = 'srtext' AND NOT attisdropped
        )
      UNION ALL
      SELECT DISTINCT rewrite.ev_class, dependent_views.depth + 1
      FROM dependent_views
      JOIN pg_catalog.pg_depend dependency
        ON dependency.refclassid = 'pg_catalog.pg_class'::pg_catalog.regclass
       AND dependency.refobjid = dependent_views.view_oid
      JOIN pg_catalog.pg_rewrite rewrite ON rewrite.oid = dependency.objid
      WHERE rewrite.ev_class <> dependent_views.view_oid
    )
    SELECT COALESCE(jsonb_agg(to_jsonb(saved_view)), '[]'::jsonb) INTO saved_views
    FROM (
    SELECT DISTINCT ON (relation.oid)
      relation.oid AS view_oid,
      namespace.nspname AS schema_name,
      relation.relname AS view_name,
      pg_catalog.pg_get_viewdef(relation.oid, true) AS view_definition,
      pg_catalog.pg_get_userbyid(relation.relowner) AS owner_name,
      relation.relowner AS owner_oid,
      EXISTS (
        SELECT 1 FROM pg_catalog.pg_depend membership
        WHERE membership.classid = 'pg_catalog.pg_class'::pg_catalog.regclass
          AND membership.objid = relation.oid
          AND membership.refclassid = 'pg_catalog.pg_extension'::pg_catalog.regclass
          AND membership.deptype = 'e'
      ) AS extension_member,
      relation.relacl AS view_acl,
      pg_catalog.obj_description(relation.oid, 'pg_class') AS view_comment,
      COALESCE((SELECT check_option FROM information_schema.views
                WHERE table_schema = namespace.nspname
                  AND table_name = relation.relname), 'NONE') AS check_option,
      dependent_views.depth
    FROM dependent_views
    JOIN pg_catalog.pg_class relation ON relation.oid = dependent_views.view_oid
    JOIN pg_catalog.pg_namespace namespace ON namespace.oid = relation.relnamespace
    WHERE relation.relkind = 'v'
    ORDER BY relation.oid, dependent_views.depth DESC
    ) saved_view;

    -- Drop downstream views first so no CASCADE can remove unrecorded objects.
    FOR view_rec IN
      SELECT * FROM jsonb_to_recordset(saved_views) AS saved(
        view_oid oid, schema_name name, view_name name, view_definition text,
        owner_name name, owner_oid oid, extension_member boolean,
        view_acl aclitem[], view_comment text,
        check_option text, depth integer) ORDER BY depth DESC
    LOOP
      EXECUTE format('DROP VIEW %I.%I', view_rec.schema_name, view_rec.view_name);
    END LOOP;

    EXECUTE format('ALTER TABLE %s ALTER COLUMN srtext TYPE text', srs_oid::regclass);

    -- Restore in dependency order, then reinstate ownership, grants and comments.
    FOR view_rec IN
      SELECT * FROM jsonb_to_recordset(saved_views) AS saved(
        view_oid oid, schema_name name, view_name name, view_definition text,
        owner_name name, owner_oid oid, extension_member boolean,
        view_acl aclitem[], view_comment text,
        check_option text, depth integer) ORDER BY depth
    LOOP
      EXECUTE format('CREATE VIEW %I.%I AS %s%s',
        view_rec.schema_name, view_rec.view_name, view_rec.view_definition,
        CASE view_rec.check_option
          WHEN 'LOCAL' THEN ' WITH LOCAL CHECK OPTION'
          WHEN 'CASCADED' THEN ' WITH CASCADED CHECK OPTION'
          ELSE ''
        END);
      EXECUTE format('ALTER VIEW %I.%I OWNER TO %I',
        view_rec.schema_name, view_rec.view_name, view_rec.owner_name);
      IF NOT view_rec.extension_member
         AND EXISTS (SELECT 1 FROM pg_catalog.pg_extension WHERE extname = 'postgis') THEN
        EXECUTE format('ALTER EXTENSION postgis DROP VIEW %I.%I',
          view_rec.schema_name, view_rec.view_name);
      END IF;
      IF view_rec.view_acl IS NOT NULL THEN
        FOR grant_rec IN
          SELECT grantee.rolname AS grantee_name,
                 privilege.privilege_type,
                 privilege.is_grantable
          FROM pg_catalog.aclexplode(view_rec.view_acl) privilege
          JOIN pg_catalog.pg_roles grantee ON grantee.oid = privilege.grantee
          WHERE privilege.grantee <> view_rec.owner_oid
        LOOP
          EXECUTE format('GRANT %s ON %I.%I TO %I%s',
            grant_rec.privilege_type, view_rec.schema_name, view_rec.view_name,
            grant_rec.grantee_name,
            CASE WHEN grant_rec.is_grantable THEN ' WITH GRANT OPTION' ELSE '' END);
        END LOOP;
        FOR grant_rec IN
          SELECT privilege.privilege_type, privilege.is_grantable
          FROM pg_catalog.aclexplode(view_rec.view_acl) privilege
          WHERE privilege.grantee = 0
        LOOP
          EXECUTE format('GRANT %s ON %I.%I TO PUBLIC%s',
            grant_rec.privilege_type, view_rec.schema_name, view_rec.view_name,
            CASE WHEN grant_rec.is_grantable THEN ' WITH GRANT OPTION' ELSE '' END);
        END LOOP;
      END IF;
      IF view_rec.view_comment IS NOT NULL THEN
        EXECUTE format('COMMENT ON VIEW %I.%I IS %L',
          view_rec.schema_name, view_rec.view_name, view_rec.view_comment);
      END IF;
    END LOOP;
  END IF;
  PERFORM pg_catalog.set_config('search_path', old_search_path, true);
END;
$$;

-- Existing legacy installations may still have these SECURITY DEFINER from
-- before the statistics privilege check was added to the C function.
DO $$
DECLARE
    postgis_schema name;
    cur_schema name := pg_catalog.current_schema();
    old_search_path text := pg_catalog.current_setting('search_path');
BEGIN
    PERFORM pg_catalog.set_config('search_path', 'pg_catalog', true);
    SELECT n.nspname INTO postgis_schema
    FROM pg_extension e
    JOIN pg_namespace n ON n.oid = e.extnamespace
    WHERE e.extname = 'postgis';
    postgis_schema := COALESCE(postgis_schema, cur_schema);
    IF to_regprocedure(format('%I.estimated_extent(text,text,text)', postgis_schema)) IS NOT NULL THEN
        EXECUTE format('ALTER FUNCTION %I.estimated_extent(text,text,text) SECURITY INVOKER', postgis_schema);
    END IF;
    IF to_regprocedure(format('%I.estimated_extent(text,text)', postgis_schema)) IS NOT NULL THEN
        EXECUTE format('ALTER FUNCTION %I.estimated_extent(text,text) SECURITY INVOKER', postgis_schema);
    END IF;
    PERFORM pg_catalog.set_config('search_path', old_search_path, true);
END;
$$;

-- First drop old aggregates
-- Installations of legacy.sql can have user objects that depend on this
-- aggregate. Keep those dependencies intact without keeping an extension member.
DO $$
DECLARE
    aggregate_signature text;
    aggregate_oid oid;
BEGIN
    SELECT pg_catalog.format('%I.memgeomunion(%I.geometry)', n.nspname, n.nspname)
    INTO STRICT aggregate_signature
    FROM pg_catalog.pg_type t
    JOIN pg_catalog.pg_namespace n ON n.oid = t.typnamespace
    WHERE t.oid = 'geometry'::pg_catalog.regtype::pg_catalog.oid;

    SELECT p.oid INTO aggregate_oid
    FROM pg_catalog.pg_proc p
    WHERE p.oid = pg_catalog.to_regprocedure(aggregate_signature)::pg_catalog.oid
      AND p.prokind = 'a';

    IF aggregate_oid IS NULL THEN
        RETURN;
    END IF;

    IF EXISTS (
        SELECT 1
        FROM pg_catalog.pg_depend d
        JOIN pg_catalog.pg_extension e ON e.oid = d.refobjid
        WHERE d.classid = 'pg_catalog.pg_proc'::pg_catalog.regclass::pg_catalog.oid
          AND d.objid = aggregate_oid AND d.deptype = 'e'
          AND d.refclassid = 'pg_catalog.pg_extension'::pg_catalog.regclass::pg_catalog.oid
          AND e.extname = 'postgis'
    ) THEN
        EXECUTE pg_catalog.format('ALTER EXTENSION postgis DROP AGGREGATE %s', aggregate_signature);
    END IF;

    BEGIN
        EXECUTE pg_catalog.format('DROP AGGREGATE %s', aggregate_signature);
    EXCEPTION WHEN dependent_objects_still_exist THEN
        RAISE WARNING 'Deprecated aggregate % left behind because other objects depend on it', aggregate_signature
            USING HINT = 'Update dependent objects to use ST_MemUnion(geometry) before removing the legacy aggregate.';
    END;
END;
$$;
DROP AGGREGATE IF EXISTS geomunion(geometry);
DROP AGGREGATE IF EXISTS polygonize(geometry); -- Deprecated in 1.2.3, Dropped in 2.0.0
DROP AGGREGATE IF EXISTS collect(geometry); -- Deprecated in 1.2.3, Dropped in 2.0.0
DROP AGGREGATE IF EXISTS st_geomunion(geometry);
DROP AGGREGATE IF EXISTS accum_old(geometry);
DROP AGGREGATE IF EXISTS st_accum_old(geometry);
DROP AGGREGATE IF EXISTS st_accum(geometry); -- Dropped in 3.0.0
DROP AGGREGATE IF EXISTS ST_MemCollect(geometry); -- Dropped in 3.7.0
SELECT _postgis_drop_function_by_signature('pgis_geometry_accum_finalfn(internal)', 'xxx');

DROP AGGREGATE IF EXISTS st_astwkb_agg(geometry, integer); -- temporarily introduced before 2.2.0 final
DROP AGGREGATE IF EXISTS st_astwkb_agg(geometry, integer, bigint); -- temporarily introduced before 2.2.0 final
DROP AGGREGATE IF EXISTS st_astwkbagg(geometry, integer); -- temporarily introduced before 2.2.0 final
DROP AGGREGATE IF EXISTS st_astwkbagg(geometry, integer, bigint); -- temporarily introduced before 2.2.0 final
DROP AGGREGATE IF EXISTS st_astwkbagg(geometry, integer, bigint, boolean); -- temporarily introduced before 2.2.0 final
DROP AGGREGATE IF EXISTS st_astwkbagg(geometry, integer, bigint, boolean, boolean); -- temporarily introduced before 2.2.0 final

-- BEGIN Management functions that now have default param for typmod --
SELECT _postgis_drop_function_by_signature('AddGeometryColumn(varchar, varchar, varchar, varchar, integer, varchar, integer)', 'xxx');
SELECT _postgis_drop_function_by_signature('AddGeometryColumn(varchar, varchar, varchar, integer, varchar, integer)', 'xxx');
SELECT _postgis_drop_function_by_signature('AddGeometryColumn(varchar, varchar, integer, varchar, integer)', 'xxx');
SELECT _postgis_drop_function_by_signature('populate_geometry_columns()', 'xxx');
SELECT _postgis_drop_function_by_signature('populate_geometry_columns(oid)', 'xxx');

-- END Management functions now have default parameter for typmod --
-- Then drop old functions
SELECT _postgis_drop_function_by_signature('box2d_overleft(box2d, box2d)', 'xxx');
SELECT _postgis_drop_function_by_signature('box2d_overright(box2d, box2d)', 'xxx');
SELECT _postgis_drop_function_by_signature('box2d_left(box2d, box2d)', 'xxx');
SELECT _postgis_drop_function_by_signature('box2d_right(box2d, box2d)', 'xxx');
SELECT _postgis_drop_function_by_signature('box2d_contain(box2d, box2d)', 'xxx');
SELECT _postgis_drop_function_by_signature('box2d_contained(box2d, box2d)', 'xxx');
SELECT _postgis_drop_function_by_signature('box2d_overlap(box2d, box2d)', 'xxx');
SELECT _postgis_drop_function_by_signature('box2d_same(box2d, box2d)', 'xxx');
SELECT _postgis_drop_function_by_signature('box2d_intersects(box2d, box2d)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_area(geography)', 'xxx'); -- this one changed to use default parameters
SELECT _postgis_drop_function_by_signature('ST_AsGeoJson(geometry)', 'xxx'); -- this one changed to use default args
SELECT _postgis_drop_function_by_signature('ST_AsGeoJson(geography)', 'xxx'); -- this one changed to use default args
SELECT _postgis_drop_function_by_signature('ST_AsGeoJson(geometry, int4)', 'xxx'); -- this one changed to use default args
SELECT _postgis_drop_function_by_signature('ST_AsGeoJson(geography, int4)', 'xxx'); -- this one changed to use default args
SELECT _postgis_drop_function_by_signature('ST_AsGeoJson(int4, geometry)', 'xxx'); -- this one changed to use default args
SELECT _postgis_drop_function_by_signature('ST_AsGeoJson(int4, geography)', 'xxx'); -- this one changed to use default args
SELECT _postgis_drop_function_by_signature('ST_AsGeoJson(int4, geometry, int4)', 'xxx'); -- this one changed to use default args
SELECT _postgis_drop_function_by_signature('ST_AsGeoJson(int4, geography, int4)', 'xxx'); -- this one changed to use default args
SELECT _postgis_drop_function_by_signature('_ST_AsGeoJson(int4, geometry, int4, int4)', 'xxx'); -- dropped in PostGIS-3.0 (r17300)
SELECT _postgis_drop_function_by_signature('_ST_AsGeoJson(int4, geography, int4, int4)', 'xxx'); -- dropped in PostGIS-3.0 (r17300)
SELECT _postgis_drop_function_by_signature('st_asgml(geometry)', 'xxx'); -- changed to use default args
SELECT _postgis_drop_function_by_signature('st_asgml(geometry, int4)', 'xxx');  -- changed to use default args
SELECT _postgis_drop_function_by_signature('st_asgml(int4, geometry)', 'xxx');  -- changed to use default args
SELECT _postgis_drop_function_by_signature('st_asgml(int4, geometry, int4)', 'xxx');  -- changed to use default args
SELECT _postgis_drop_function_by_signature('st_asgml(int4, geometry, int4, int4)', 'xxx');  -- changed to use default args
SELECT _postgis_drop_function_by_signature('st_asgml(int4, geometry, int4, int4, text)', 'xxx'); -- changed to use default args
SELECT _postgis_drop_function_by_signature('st_asgml(geography)', 'xxx'); -- changed to use default args
SELECT _postgis_drop_function_by_signature('st_asgml(geography, int4)', 'xxx');  -- changed to use default args
SELECT _postgis_drop_function_by_signature('st_asgml(int4, geography)', 'xxx');  -- changed to use default args
SELECT _postgis_drop_function_by_signature('st_asgml(int4, geography, int4)', 'xxx');  -- changed to use default args
SELECT _postgis_drop_function_by_signature('st_asgml(int4, geography, int4, int4)', 'xxx');  -- changed to use default args
SELECT _postgis_drop_function_by_signature('st_asgml(int4, geography, int4, int4, text)', 'xxx'); -- changed to use default args
SELECT _postgis_drop_function_by_signature('_st_asgml(int4, geometry, int4, int4, text)', 'xxx'); -- changed to use default args
SELECT _postgis_drop_function_by_signature('_st_asgml(int4, geography, int4, int4, text)', 'xxx'); -- changed to use default args
SELECT _postgis_drop_function_by_signature('_st_asgml(int4, geography, int4, int4, text, text)', 'xxx'); -- changed to use default args
SELECT _postgis_drop_function_by_signature('st_asgml(geography, int4, int4)', 'xxx');
SELECT _postgis_drop_function_by_signature('_st_askml(int4, geography, int4, text)', 'xxx'); -- dropped in PostGIS-3.0 (r17300)
SELECT _postgis_drop_function_by_signature('_st_askml(int4, geometry, int4, text)', 'xxx'); -- dropped in PostGIS-3.0 (r17300)
SELECT _postgis_drop_function_by_signature('st_askml(geometry)', 'xxx'); -- changed to use default args
SELECT _postgis_drop_function_by_signature('st_askml(geography)', 'xxx'); -- changed to use default args
SELECT _postgis_drop_function_by_signature('st_askml(int4, geometry, int4)', 'xxx'); -- changed to use default args
SELECT _postgis_drop_function_by_signature('st_askml(int4, geography, int4)', 'xxx'); -- changed to use default args

SELECT _postgis_drop_function_by_signature('st_asx3d(geometry)', 'xxx'); -- this one changed to use default parameters so full function deals with it
SELECT _postgis_drop_function_by_signature('st_asx3d(geometry, int4)', 'xxx'); -- introduce variant with opts so get rid of other without ops
SELECT _postgis_drop_function_by_signature('st_assvg(geometry)', 'xxx'); -- changed to use default args
SELECT _postgis_drop_function_by_signature('st_assvg(geometry, int4)', 'xxx'); -- changed to use default args
SELECT _postgis_drop_function_by_signature('st_assvg(geography)', 'xxx'); -- changed to use default args
SELECT _postgis_drop_function_by_signature('st_assvg(geography, int4)', 'xxx'); -- changed to use default args
SELECT _postgis_drop_function_by_signature('st_box2d_overleft(box2d, box2d)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_box2d_overright(box2d, box2d)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_box2d_left(box2d, box2d)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_box2d_right(box2d, box2d)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_box2d_contain(box2d, box2d)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_box2d_contained(box2d, box2d)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_box2d_overlap(box2d, box2d)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_box2d_same(box2d, box2d)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_box2d_intersects(box2d, box2d)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_box2d_in(cstring)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_box2d_out(box2d)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_box2d(geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_box2d(box3d)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_box3d(box2d)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_box(box3d)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_box3d(geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_box(geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('_st_buffer(geometry, float8, cstring)', 'xxx'); -- dropped in PostGIS-3.0 (r17300)
SELECT _postgis_drop_function_by_signature('ST_ConcaveHull(geometry,float)', 'xxx'); -- this one changed to use default parameters
SELECT _postgis_drop_function_by_signature('st_text(geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_geometry(box2d)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_geometry(box3d)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_geometry(text)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_geometry(bytea)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_bytea(geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_addbbox(geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('_st_distance(geography, geography, float8, boolean)', 'xxx'); -- dropped in PostGIS-3.0 (r17300)
SELECT _postgis_drop_function_by_signature('st_dropbbox(geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_hasbbox(geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('cache_bbox()', 'xxx');
SELECT _postgis_drop_function_by_signature('st_cache_bbox()', 'xxx');
SELECT _postgis_drop_function_by_signature('ST_GeoHash(geometry)', 'xxx'); -- changed to use default args
SELECT _postgis_drop_function_by_signature('st_length(geography)', 'xxx'); -- this one changed to use default parameters
SELECT _postgis_drop_function_by_signature('st_perimeter(geography)', 'xxx'); -- this one changed to use default parameters
SELECT _postgis_drop_function_by_signature('transform_geometry(geometry, text, text, int)', 'xxx');
SELECT _postgis_drop_function_by_signature('collector(geometry, geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_collector(geometry, geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('geom_accum (geometry[],geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_geom_accum (geometry[],geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('collect_garray (geometry[])', 'xxx');
SELECT _postgis_drop_function_by_signature('st_collect_garray (geometry[])', 'xxx');
SELECT _postgis_drop_function_by_signature('geosnoop(geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('jtsnoop(geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_noop(geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_max_distance(geometry, geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('ST_MinimumBoundingCircle(geometry)', 'xxx'); --changed to use default parameters
-- Drop internals that should never have existed --
SELECT _postgis_drop_function_by_signature('st_geometry_analyze(internal)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_geometry_in(cstring)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_geometry_out(geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_geometry_recv(internal)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_geometry_send(geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_spheroid_in(cstring)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_spheroid_out(spheroid)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_geometry_lt(geometry, geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_geometry_gt(geometry, geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_geometry_ge(geometry, geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_geometry_eq(geometry, geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_geometry_cmp(geometry, geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('SnapToGrid(geometry, float8, float8)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_removerepeatedpoints(geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_voronoi(geometry, geometry, double precision, boolean)', 'xxx'); --temporarely introduced before 2.3.0 final

SELECT _postgis_drop_function_by_signature('geometry_gist_sel_2d (internal, oid, internal, int4)', 'xxx');
SELECT _postgis_drop_function_by_signature('geometry_gist_joinsel_2d(internal, oid, internal, smallint)', 'xxx');
SELECT _postgis_drop_function_by_signature('geography_gist_selectivity (internal, oid, internal, int4)', 'xxx');
SELECT _postgis_drop_function_by_signature('geography_gist_join_selectivity(internal, oid, internal, smallint)', 'xxx');

SELECT _postgis_drop_function_by_signature('ST_AsBinary(text)', 'xxx'); -- deprecated in 2.0
SELECT _postgis_drop_function_by_signature('postgis_uses_stats()', 'xxx'); -- deprecated in 2.0
SELECT _postgis_drop_function_by_signature('ST_GeneratePoints(geometry, numeric)', 'xxx'); -- numeric -> integer

-- Old accum aggregate support type, removed in 2.5.0 See #4035
SELECT _postgis_drop_function_by_signature('pgis_abs_in(cstring)', '2.5.0');
SELECT _postgis_drop_function_by_signature('pgis_abs_out(pgis_abs)', '2.5.0');
SELECT _postgis_drop_function_by_signature('pgis_geometry_accum_finalfn(pgis_abs)', '2.5.0');
SELECT _postgis_drop_function_by_signature('pgis_geometry_accum_transfn(pgis_abs, geometry)', '2.5.0');
SELECT _postgis_drop_function_by_signature('pgis_geometry_collect_finalfn(pgis_abs)', '2.5.0');
SELECT _postgis_drop_function_by_signature('pgis_geometry_makeline_finalfn(pgis_abs)', '2.5.0');
SELECT _postgis_drop_function_by_signature('pgis_geometry_polygonize_finalfn(pgis_abs)', '2.5.0');
SELECT _postgis_drop_function_by_signature('pgis_geometry_union_finalfn(pgis_abs)', '2.5.0');
DROP TYPE IF EXISTS pgis_abs CASCADE; -- TODO: use a _postgis_drop_type ?


SELECT _postgis_drop_function_by_signature('st_astwkb(geometry, integer, bigint, bool, bool)', 'xxx'); -- temporarily introduced before 2.2.0 final
SELECT _postgis_drop_function_by_signature('pgis_twkb_accum_transfn(internal, geometry, integer)', 'xxx'); -- temporarily introduced before 2.2.0 final
SELECT _postgis_drop_function_by_signature('pgis_twkb_accum_transfn(internal, geometry, integer, bigint)', 'xxx'); -- temporarily introduced before 2.2.0 final
SELECT _postgis_drop_function_by_signature('pgis_twkb_accum_transfn(internal, geometry, integer, bigint, bool)', 'xxx'); -- temporarily introduced before 2.2.0 final
SELECT _postgis_drop_function_by_signature('pgis_twkb_accum_transfn(internal, geometry, integer, bigint, bool, bool)', 'xxx'); -- temporarily introduced before 2.2.0 final
SELECT _postgis_drop_function_by_signature('pgis_twkb_accum_finalfn(internal)', 'xxx'); -- temporarily introduced before 2.2.0 final

SELECT _postgis_drop_function_by_signature('st_seteffectivearea(geometry, double precision)', 'xxx'); -- temporarily introduced before 2.2.0 final

SELECT _postgis_drop_function_by_signature('geometry_distance_box_nd(geometry, geometry)', 'xxx'); -- temporarily introduced before 2.2.0 final

SELECT _postgis_drop_function_by_signature('_ST_DumpPoints(geometry, integer[])', 'xxx'); -- removed 2.4.0, but really should have been removed 2.1.0 when ST_DumpPoints got reimpmented in C

-- Temporary clean-up while we wait to return these to action in dev
SELECT _postgis_drop_function_by_identity('_ST_DistanceRectTree','g1 geometry, g2 geometry', 'xxx');
SELECT _postgis_drop_function_by_identity('_ST_DistanceRectTreeCached','g1 geometry, g2 geometry', 'xxx');

-- Deplicative signatures removed
SELECT _postgis_drop_function_by_signature('ST_Distance(geography, geography)', 'xxx'); -- dropped in PostGIS-3.0 (r17300 aka ce70e4906)
SELECT _postgis_drop_function_by_signature('ST_Distance(geography, geography, float8, boolean)', 'xxx');
SELECT _postgis_drop_function_by_signature('ST_Buffer(geometry, float8, cstring)', 'xxx');
SELECT _postgis_drop_function_by_signature('ST_IsValidDetail(geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('ST_RemoveIrrelevantPointsForView(geometry, box2d)', 'xxx'); -- temporarily introduced in 3.5.0dev, replaced by ST_RemoveIrrelevantPointsForView(geometry, box2d, boolean) in 3.5.0dev
SELECT _postgis_drop_function_by_identity('ST_AsKML','int4, geometry, int4, text', 'xxx');
SELECT _postgis_drop_function_by_identity('ST_AsGeoJson','int4, geometry, int4, int4', 'xxx');
SELECT _postgis_drop_function_by_identity('_ST_AsGeoJson','int4, geometry, int4, int4', 'xxx');

-- Underscore_signatures removed for CamelCase
SELECT _postgis_drop_function_by_signature('st_shift_longitude(geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_estimated_extent(text,text,text)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_estimated_extent(text,text)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_find_extent(text,text,text)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_find_extent(text,text)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_mem_size(geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_3dlength_spheroid(geometry, spheroid)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_length_spheroid(geometry, spheroid)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_length2d_spheroid(geometry, spheroid)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_distance_spheroid(geometry, geometry, spheroid)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_point_inside_circle(geometry, float8, float8, float8)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_force_2d(geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_force_3dz(geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_force_3dm(geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_force_collection(geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_force_4d(geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_force_3d(geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_line_interpolate_point(geometry, float8)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_line_substring(geometry, float8, float8)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_line_locate_point(geometry, geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_locate_between_measures(geometry, float8, float8)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_locate_along_measure(geometry, float8)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_combine_bbox(box3d, geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_combine_bbox(box2d, geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('st_distance_sphere(geometry, geometry)', 'xxx');

-- dev function 3.0 cycle
SELECT _postgis_drop_function_by_signature('pgis_geometry_union_transfn(internal, geometry)', 'xxx');
SELECT _postgis_drop_function_by_signature('pgis_geometry_union_finalfn(internal)', 'xxx');

-- Long Xact support dropped in 3.5.0
-- See https://trac.osgeo.org/postgis/ticket/5723
SELECT _postgis_drop_function_by_signature('UnlockRows(text)', '3.5.0');
SELECT _postgis_drop_function_by_signature('LockRow(text, text, text, text, timestamp)', '3.5.0');
SELECT _postgis_drop_function_by_signature('LockRow(text, text, text, text)', '3.5.0');
SELECT _postgis_drop_function_by_signature('LockRow(text, text, text)', '3.5.0');
SELECT _postgis_drop_function_by_signature('LockRow(text, text, text, timestamp)', '3.5.0');
SELECT _postgis_drop_function_by_signature('AddAuth(text)', '3.5.0');
SELECT _postgis_drop_function_by_signature('CheckAuth(text, text, text)', '3.5.0');
SELECT _postgis_drop_function_by_signature('CheckAuth(text, text)', '3.5.0');
SELECT _postgis_drop_function_by_signature('CheckAuthTrigger()', '3.5.0');
SELECT _postgis_drop_function_by_signature('GetTransactionID()', '3.5.0');
SELECT _postgis_drop_function_by_signature('EnableLongTransactions()', '3.5.0');
SELECT _postgis_drop_function_by_signature('LongTransactionsEnabled()', '3.5.0');
SELECT _postgis_drop_function_by_signature('DisableLongTransactions()', '3.5.0');


-- #4394
DO language plpgsql
$$
DECLARE
    n_schema oid;
    old_search_path text := pg_catalog.current_setting('search_path');
BEGIN
    PERFORM pg_catalog.set_config('search_path', 'pg_catalog', true);
    n_schema := COALESCE(
        (SELECT e.extnamespace FROM pg_catalog.pg_extension e
         WHERE e.extname = 'postgis'),
        (SELECT t.typnamespace
         FROM pg_catalog.pg_type t
         JOIN pg_catalog.pg_proc i ON i.oid = t.typinput
         JOIN pg_catalog.pg_language l ON l.oid = i.prolang
         WHERE t.typname = 'geometry' AND t.typtype = 'b' AND l.lanname = 'c'
         ORDER BY t.oid
         LIMIT 1)
    );

    IF EXISTS (
        SELECT 1
        FROM pg_catalog.pg_operator o
        JOIN pg_catalog.pg_proc p ON p.oid = o.oprcode
        WHERE o.oprname = '='
          AND o.oprnamespace = n_schema
          AND p.proname = 'geometry_eq'
          AND p.pronamespace = n_schema
          AND (NOT o.oprcanhash OR NOT o.oprcanmerge)
    ) THEN
        BEGIN
            UPDATE pg_catalog.pg_operator AS o
            SET oprcanhash = true, oprcanmerge = true
            FROM pg_catalog.pg_proc AS p
            WHERE o.oprcode = p.oid
              AND o.oprname = '='
              AND o.oprnamespace = n_schema
              AND p.proname = 'geometry_eq'
              AND p.pronamespace = n_schema
              AND (NOT o.oprcanhash OR NOT o.oprcanmerge);
        EXCEPTION WHEN insufficient_privilege THEN
            RAISE WARNING 'Could not update oprcanhash/oprcanmerge on geometry = operator: %. Re-run SELECT postgis_extensions_upgrade(); (or the PostGIS upgrade script) as a superuser to apply this fix.', SQLERRM;
        END;
    END IF;
    PERFORM pg_catalog.set_config('search_path', old_search_path, true);
END;
$$;


DO language 'plpgsql'
$$
BEGIN
IF _postgis_scripts_pgsql_version()::integer >= 96 THEN
-- mark ST_Union agg as parallel safe if it is not already
        BEGIN
            UPDATE pg_catalog.pg_proc SET proparallel = 's'
            WHERE oid = 'st_union(geometry)'::pg_catalog.regprocedure::pg_catalog.oid AND proparallel = 'u';
        EXCEPTION WHEN OTHERS THEN
            RAISE DEBUG 'Could not update st_union(geometry): %', SQLERRM;
        END;
END IF;
END;
$$;

-- #5564 fix up the brin op classes for upgrades
DO language plpgsql
$$
DECLARE
    n_schema_oid oid;
    v_schema_name name;
    rec record;
    n_opfamily_oid oid;
    n_opclass_oid oid;
    n_proc_oid oid;
    v_temp_opclass text;
    n_brin_indexes bigint;
    old_search_path text := pg_catalog.current_setting('search_path');
BEGIN
    PERFORM pg_catalog.set_config('search_path', 'pg_catalog', true);
    SELECT n.oid, n.nspname
    INTO n_schema_oid, v_schema_name
    FROM pg_catalog.pg_namespace n
    WHERE n.oid = COALESCE(
        (SELECT e.extnamespace FROM pg_catalog.pg_extension e
         WHERE e.extname = 'postgis'),
        (SELECT t.typnamespace
         FROM pg_catalog.pg_type t
         JOIN pg_catalog.pg_proc i ON i.oid = t.typinput
         JOIN pg_catalog.pg_language l ON l.oid = i.prolang
         WHERE t.typname = 'geometry' AND t.typtype = 'b' AND l.lanname = 'c'
         ORDER BY t.oid
         LIMIT 1)
    );

    IF n_schema_oid IS NULL THEN
        RAISE EXCEPTION 'Could not determine PostGIS schema for BRIN operator class fixup';
    END IF;

    FOR rec IN
        SELECT *
        FROM (VALUES
            ('brin_geometry_inclusion_ops_2d', 'geometry', 11, 'geom2d_brin_inclusion_merge'),
            ('brin_geometry_inclusion_ops_3d', 'geometry', 12, 'geom3d_brin_inclusion_mergeable'),
            ('brin_geometry_inclusion_ops_3d', 'geometry', 11, 'geom3d_brin_inclusion_merge'),
            ('brin_geometry_inclusion_ops_4d', 'geometry', 12, 'geom4d_brin_inclusion_mergeable'),
            ('brin_geometry_inclusion_ops_4d', 'geometry', 11, 'geom4d_brin_inclusion_merge'),
            ('brin_geography_inclusion_ops', 'geography', 11, 'geog_brin_inclusion_merge'),
            ('brin_geography_inclusion_ops', 'geography', 12, 'geog_brin_inclusion_mergeable')
        ) AS t(opclass, type_name, procnum, procname)
    LOOP
        SELECT opf.oid, opc.oid
        INTO n_opfamily_oid, n_opclass_oid
        FROM pg_catalog.pg_opfamily opf
        JOIN pg_catalog.pg_opclass opc
          ON opc.opcfamily = opf.oid
         AND opc.opcnamespace = opf.opfnamespace
        JOIN pg_catalog.pg_am am
          ON am.oid = opf.opfmethod
        WHERE am.amname = 'brin'
          AND opf.opfnamespace = n_schema_oid
          AND opf.opfname = rec.opclass
          AND opc.opcname = rec.opclass;

        SELECT p.oid
        INTO n_proc_oid
        FROM pg_catalog.pg_proc p
        WHERE p.pronamespace = n_schema_oid
          AND p.proname = rec.procname
          AND p.pronargs = 2;

        IF n_opfamily_oid IS NULL OR n_opclass_oid IS NULL OR n_proc_oid IS NULL THEN
            RAISE EXCEPTION 'Could not add % to % class: missing catalog entry', rec.procname, rec.opclass;
        END IF;

        IF NOT EXISTS (
               SELECT 1
               FROM pg_catalog.pg_amproc amp
               JOIN pg_catalog.pg_opfamily opf ON opf.oid = amp.amprocfamily
               JOIN pg_catalog.pg_proc p ON p.oid = amp.amproc
               WHERE opf.opfname = rec.opclass
                 AND p.proname = rec.procname
                 AND opf.opfnamespace = p.pronamespace
                 AND opf.opfnamespace = n_schema_oid
                 AND amp.amprocnum = rec.procnum
           )
        THEN
            BEGIN
                -- Create a temporary operator class rather than ALTER OPERATOR FAMILY ... ADD
                -- so pg_amproc gets an internal pg_opclass dependency matching a fresh install.
                v_temp_opclass := rec.opclass || '_temp';

                EXECUTE pg_catalog.format(
                    'CREATE OPERATOR CLASS %I.%I FOR TYPE %I.%I USING brin AS FUNCTION %s %I.%I(internal, internal)',
                    v_schema_name, v_temp_opclass,
                    v_schema_name, rec.type_name,
                    rec.procnum,
                    v_schema_name, rec.procname
                );

                WITH temp_ids AS (
                    SELECT opf.oid AS temp_opfamily_oid,
                           opc.oid AS temp_opclass_oid
                    FROM pg_catalog.pg_opfamily opf
                    JOIN pg_catalog.pg_opclass opc
                      ON opc.opcfamily = opf.oid
                     AND opc.opcnamespace = opf.opfnamespace
                    JOIN pg_catalog.pg_am am
                      ON am.oid = opf.opfmethod
                    WHERE am.amname = 'brin'
                      AND opf.opfnamespace = n_schema_oid
                      AND opf.opfname = v_temp_opclass
                      AND opc.opcname = v_temp_opclass
                ),
                amupdate AS (
                    UPDATE pg_catalog.pg_amproc AS amp
                    SET amprocfamily = n_opfamily_oid
                    FROM temp_ids AS t
                    WHERE amp.amprocfamily = t.temp_opfamily_oid
                      AND amp.amprocnum = rec.procnum
                      AND amp.amproc = n_proc_oid
                    RETURNING amp.oid, t.temp_opclass_oid
                )
                UPDATE pg_catalog.pg_depend AS d
                SET refobjid = n_opclass_oid
                FROM amupdate AS u
                WHERE d.classid = 'pg_catalog.pg_amproc'::pg_catalog.regclass
                  AND d.objid = u.oid
                  AND d.refclassid = 'pg_catalog.pg_opclass'::pg_catalog.regclass
                  AND d.refobjid = u.temp_opclass_oid;

                EXECUTE pg_catalog.format(
                    'DROP OPERATOR FAMILY %I.%I USING brin',
                    v_schema_name, v_temp_opclass
                );
            EXCEPTION
                WHEN insufficient_privilege THEN
                    SELECT pg_catalog.count(*)
                    INTO n_brin_indexes
                    FROM pg_catalog.pg_index idx
                    WHERE EXISTS (
                        SELECT 1
                        FROM pg_catalog.pg_opclass opc
                        WHERE opc.opcfamily = n_opfamily_oid
                          AND opc.oid = ANY(idx.indclass)
                    );

                    RAISE WARNING
                        'Could not add % to % operator class due to insufficient privileges (%). '
                        'This database currently has % using % '
                        '(see PostGIS #5564: without this fixup, affected BRIN indexes can crash the PostgreSQL server during autovacuum, range summarization, or parallel builds). '
                        'Have a superuser re-run SELECT postgis_extensions_upgrade(); (or the PostGIS upgrade script) to complete this fix.',
                        rec.procname, rec.opclass, SQLERRM,
                        CASE WHEN n_brin_indexes = 1 THEN '1 existing BRIN index'
                             ELSE pg_catalog.format('%s existing BRIN indexes', n_brin_indexes) END,
                        rec.opclass;
                WHEN OTHERS THEN
                    RAISE EXCEPTION 'Could not add % to % class: %', rec.procname, rec.opclass, SQLERRM;
            END;
        END IF;
    END LOOP;
    PERFORM pg_catalog.set_config('search_path', old_search_path, true);
END;
$$;

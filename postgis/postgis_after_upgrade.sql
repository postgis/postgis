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
DROP AGGREGATE IF EXISTS memgeomunion(geometry);
DROP AGGREGATE IF EXISTS geomunion(geometry);
DROP AGGREGATE IF EXISTS polygonize(geometry); -- Deprecated in 1.2.3, Dropped in 2.0.0
DROP AGGREGATE IF EXISTS collect(geometry); -- Deprecated in 1.2.3, Dropped in 2.0.0
DROP AGGREGATE IF EXISTS st_geomunion(geometry);
DROP AGGREGATE IF EXISTS accum_old(geometry);
DROP AGGREGATE IF EXISTS st_accum_old(geometry);
DROP AGGREGATE IF EXISTS st_accum(geometry); -- Dropped in 3.0.0
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('pgis_geometry_accum_finalfn(internal)'));

DROP AGGREGATE IF EXISTS st_astwkb_agg(geometry, integer); -- temporarely introduced before 2.2.0 final
DROP AGGREGATE IF EXISTS st_astwkb_agg(geometry, integer, bigint); -- temporarely introduced before 2.2.0 final
DROP AGGREGATE IF EXISTS st_astwkbagg(geometry, integer); -- temporarely introduced before 2.2.0 final
DROP AGGREGATE IF EXISTS st_astwkbagg(geometry, integer, bigint); -- temporarely introduced before 2.2.0 final
DROP AGGREGATE IF EXISTS st_astwkbagg(geometry, integer, bigint, boolean); -- temporarely introduced before 2.2.0 final
DROP AGGREGATE IF EXISTS st_astwkbagg(geometry, integer, bigint, boolean, boolean); -- temporarely introduced before 2.2.0 final

-- BEGIN Management functions that now have default param for typmod --
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('AddGeometryColumn(varchar, varchar, varchar, varchar, integer, varchar, integer)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('AddGeometryColumn(varchar, varchar, varchar, integer, varchar, integer)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('AddGeometryColumn(varchar, varchar, integer, varchar, integer)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('populate_geometry_columns()'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('populate_geometry_columns(oid)'));

-- END Management functions now have default parameter for typmod --
-- Then drop old functions
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('box2d_overleft(box2d, box2d)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('box2d_overright(box2d, box2d)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('box2d_left(box2d, box2d)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('box2d_right(box2d, box2d)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('box2d_contain(box2d, box2d)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('box2d_contained(box2d, box2d)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('box2d_overlap(box2d, box2d)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('box2d_same(box2d, box2d)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('box2d_intersects(box2d, box2d)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_area(geography)')); -- this one changed to use default parameters
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('ST_AsGeoJson(geometry)')); -- this one changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('ST_AsGeoJson(geography)')); -- this one changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('ST_AsGeoJson(geometry, int4)')); -- this one changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('ST_AsGeoJson(geography, int4)')); -- this one changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('ST_AsGeoJson(int4, geometry)')); -- this one changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('ST_AsGeoJson(int4, geography)')); -- this one changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('ST_AsGeoJson(int4, geometry, int4)')); -- this one changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('ST_AsGeoJson(int4, geography, int4)')); -- this one changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('ST_AsGeoJson(int4, geography, int4, int4)')); -- dropped because the version-first signature is dumb
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('_ST_AsGeoJson(int4, geometry, int4, int4)')); -- dropped in PostGIS-3.0 (r17300)
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('_ST_AsGeoJson(int4, geography, int4, int4)')); -- dropped in PostGIS-3.0 (r17300)
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_asgml(geometry)')); -- changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_asgml(geometry, int4)'));  -- changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_asgml(int4, geometry)'));  -- changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_asgml(int4, geometry, int4)'));  -- changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_asgml(int4, geometry, int4, int4)'));  -- changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_asgml(int4, geometry, int4, int4, text)')); -- changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_asgml(geography)')); -- changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_asgml(geography, int4)'));  -- changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_asgml(int4, geography)'));  -- changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_asgml(int4, geography, int4)'));  -- changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_asgml(int4, geography, int4, int4)'));  -- changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_asgml(int4, geography, int4, int4, text)')); -- changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('_st_asgml(int4, geometry, int4, int4, text)')); -- changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('_st_asgml(int4, geography, int4, int4, text)')); -- changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('_st_asgml(int4, geography, int4, int4, text, text)')); -- changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_asgml(geography, int4, int4)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('_st_askml(int4, geography, int4, text)')); -- dropped in PostGIS-3.0 (r17300)
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('_st_askml(int4, geometry, int4, text)')); -- dropped in PostGIS-3.0 (r17300)
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_askml(geometry)')); -- changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_askml(geography)')); -- changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_askml(int4, geometry, int4)')); -- changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_askml(int4, geography, int4)')); -- changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_askml(int4, geography, int4, text)')); -- dropped because the version-first signature is dumb

SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_asx3d(geometry)')); -- this one changed to use default parameters so full function deals with it
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_asx3d(geometry, int4)')); -- introduce variant with opts so get rid of other without ops
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_assvg(geometry)')); -- changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_assvg(geometry, int4)')); -- changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_assvg(geography)')); -- changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_assvg(geography, int4)')); -- changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_box2d_overleft(box2d, box2d)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_box2d_overright(box2d, box2d)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_box2d_left(box2d, box2d)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_box2d_right(box2d, box2d)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_box2d_contain(box2d, box2d)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_box2d_contained(box2d, box2d)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_box2d_overlap(box2d, box2d)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_box2d_same(box2d, box2d)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_box2d_intersects(box2d, box2d)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_box2d_in(cstring)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_box2d_out(box2d)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_box2d(geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_box2d(box3d)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_box3d(box2d)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_box(box3d)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_box3d(geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_box(geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('_st_buffer(geometry, float8, cstring)')); -- dropped in PostGIS-3.0 (r17300)
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('ST_ConcaveHull(geometry, float)')); -- this one changed to use default parameters
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_text(geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_geometry(box2d)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_geometry(box3d)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_geometry(text)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_geometry(bytea)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_bytea(geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_addbbox(geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('_st_distance(geography, geography, float8, boolean)')); -- dropped in PostGIS-3.0 (r17300)
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_dropbbox(geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_hasbbox(geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('cache_bbox()'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_cache_bbox()'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('ST_GeoHash(geometry)')); -- changed to use default args
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_length(geography)')); -- this one changed to use default parameters
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_perimeter(geography)')); -- this one changed to use default parameters
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('transform_geometry(geometry, text, text, int)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('collector(geometry, geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_collector(geometry, geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('geom_accum (geometry[], geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_geom_accum (geometry[], geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('collect_garray (geometry[])'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_collect_garray (geometry[])'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('geosnoop(geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('jtsnoop(geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_noop(geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_max_distance(geometry, geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('ST_MinimumBoundingCircle(geometry)')); --changed to use default parameters
-- Drop internals that should never have existed --
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_geometry_analyze(internal)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_geometry_in(cstring)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_geometry_out(geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_geometry_recv(internal)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_geometry_send(geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_spheroid_in(cstring)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_spheroid_out(spheroid)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_geometry_lt(geometry, geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_geometry_gt(geometry, geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_geometry_ge(geometry, geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_geometry_eq(geometry, geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_geometry_cmp(geometry, geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('SnapToGrid(geometry, float8, float8)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_removerepeatedpoints(geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_voronoi(geometry, geometry, double precision, boolean)')); --temporarely introduced before 2.3.0 final

SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('geometry_gist_sel_2d (internal, oid, internal, int4)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('geometry_gist_joinsel_2d(internal, oid, internal, smallint)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('geography_gist_selectivity (internal, oid, internal, int4)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('geography_gist_join_selectivity(internal, oid, internal, smallint)'));

SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('ST_AsBinary(text)')); -- deprecated in 2.0
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('postgis_uses_stats()')); -- deprecated in 2.0
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('ST_GeneratePoints(geometry, numeric)')); -- numeric -> integer

-- Old accum aggregate support type, removed in 2.5.0
-- See #4035
DROP TYPE IF EXISTS pgis_abs CASCADE;

SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_astwkb(geometry, integer, bigint, bool, bool)')); -- temporarely introduced before 2.2.0 final
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('pgis_twkb_accum_transfn(internal, geometry, integer)')); -- temporarely introduced before 2.2.0 final
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('pgis_twkb_accum_transfn(internal, geometry, integer, bigint)')); -- temporarely introduced before 2.2.0 final
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('pgis_twkb_accum_transfn(internal, geometry, integer, bigint, bool)')); -- temporarely introduced before 2.2.0 final
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('pgis_twkb_accum_transfn(internal, geometry, integer, bigint, bool, bool)')); -- temporarely introduced before 2.2.0 final
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('pgis_twkb_accum_finalfn(internal)')); -- temporarely introduced before 2.2.0 final

SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_seteffectivearea(geometry, double precision)')); -- temporarely introduced before 2.2.0 final

SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('geometry_distance_box_nd(geometry, geometry)')); -- temporarely introduced before 2.2.0 final

SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('_ST_DumpPoints(geometry, integer[])')); -- removed 2.4.0, but really should have been removed 2.1.0 when ST_DumpPoints got reimpmented in C

-- Temporary clean-up while we wait to return these to action in dev
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('_ST_DistanceRectTree(geometry, geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('_ST_DistanceRectTreeCached(geometry, geometry)'));

-- Deplicative signatures removed
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('ST_Distance(geography, geography)')); -- dropped in PostGIS-3.0 (r17300 aka ce70e4906)
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('ST_Distance(geography, geography, float8, boolean)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('ST_Buffer(geometry, float8, cstring)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('ST_IsValidDetail(geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('ST_AsKML(int4, geometry, int4, text)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('ST_AsGeoJson(int4, geometry, int4, int4)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('_ST_AsGeoJson(int4, geometry, int4, int4)'));

-- Underscore_signatures removed for CamelCase
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_shift_longitude(geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_estimated_extent(text, text, text)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_estimated_extent(text, text)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_find_extent(text, text, text)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_find_extent(text, text)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_mem_size(geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_3dlength_spheroid(geometry, spheroid)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_length_spheroid(geometry, spheroid)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_length2d_spheroid(geometry, spheroid)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_distance_spheroid(geometry, geometry, spheroid)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_point_inside_circle(geometry, float8, float8, float8)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_force_2d(geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_force_3dz(geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_force_3dm(geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_force_collection(geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_force_4d(geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_force_3d(geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_line_interpolate_point(geometry, float8)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_line_substring(geometry, float8, float8)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_line_locate_point(geometry, geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_locate_between_measures(geometry, float8, float8)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_locate_along_measure(geometry, float8)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_combine_bbox(box3d, geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_combine_bbox(box2d, geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('st_distance_sphere(geometry, geometry)'));

-- dev function 3.0 cycle
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('pgis_geometry_union_transfn(internal, geometry)'));
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('pgis_geometry_union_finalfn(internal)'));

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

-- Older GEOS builds keep the SQL implementation.
SELECT _postgis_retire_upgrade_function(pg_catalog.to_regprocedure('_st_concavehull(geometry)'))
WHERE pg_catalog.split_part(postgis_geos_version(), '.', 1)::int = 3
  AND pg_catalog.split_part(postgis_geos_version(), '.', 2)::int >= 11;

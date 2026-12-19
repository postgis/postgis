-- Run with psql in a test database with postgis_raster installed.
\set ON_ERROR_STOP on
BEGIN;
CREATE SCHEMA index_raster_test;
SELECT set_config('search_path', 'index_raster_test, ' || current_setting('search_path'), true);
\ir ../st_createindexraster.sql

DO $$
DECLARE
    grid raster := ST_MakeEmptyRaster(3, 2, 10, 20, -5, 5, 1.5, -0.5, 4326);
    ids raster := ST_CreateIndexRaster(ST_AddBand(grid, '8BUI'::text, 0, 0));
    empty_grid raster := ST_MakeEmptyRaster(0, 3, 10, 20, -5, 5, 1.5, -0.5, 4326);
BEGIN
    IF ST_DumpValues(ids, 1) IS DISTINCT FROM '{{0,2,4},{1,3,5}}'::float8[]
       OR ST_BandNoDataValue(ids, 1) IS NOT NULL OR NOT ST_SameAlignment(grid, ids) THEN
        RAISE EXCEPTION 'Expected all six pixels numbered by column on the original grid';
    END IF;
    IF ST_DumpValues(ST_CreateIndexRaster(grid, startvalue => 1, columnfirst => false), 1)
       IS DISTINCT FROM '{{1,2,3},{4,5,6}}'::float8[] THEN
        RAISE EXCEPTION 'Unexpected row numbering';
    END IF;
    IF ST_DumpValues(ST_CreateIndexRaster(grid, '16BUI', 10, false, false, true, false), 1)
       IS DISTINCT FROM '{{15,12,11},{14,13,10}}'::float8[] THEN
        RAISE EXCEPTION 'Unexpected alternating scan from the bottom right';
    END IF;
    IF ST_AsBinary(ST_CreateIndexRaster(empty_grid)) IS DISTINCT FROM ST_AsBinary(empty_grid) THEN
        RAISE EXCEPTION 'Empty grid changed';
    END IF;
    IF ST_CreateIndexRaster(NULL::raster) IS NOT NULL THEN
        RAISE EXCEPTION 'NULL raster did not return NULL';
    END IF;
    IF ST_Value(ST_CreateIndexRaster(ST_MakeEmptyRaster(2, 1, 0, 0, 1), '32BSI', -2147483648), 2, 1)
       IS DISTINCT FROM -2147483647 THEN
        RAISE EXCEPTION 'Negative signed 32-bit startvalue lost';
    END IF;
    IF ST_Value(ST_CreateIndexRaster(grid, startvalue => 2147483647), 3, 2)
       IS DISTINCT FROM 2147483652 THEN
        RAISE EXCEPTION 'Index above signed 32-bit range lost';
    END IF;
    -- Above 2^24, 32BF can still store every other integer.
    IF ST_DumpValues(ST_CreateIndexRaster(grid, '32BF', 16777216, falsecolinc => 4, falserowinc => 2), 1)
       IS DISTINCT FROM '{{16777216,16777220,16777224},{16777218,16777222,16777226}}'::float8[] THEN
        RAISE EXCEPTION 'Lost exact floating-point IDs';
    END IF;
    BEGIN
        PERFORM ST_CreateIndexRaster(ST_MakeEmptyRaster(3, 1, 0, 0, 1), '32BF', 16777216);
        RAISE EXCEPTION 'Expected rounding of the middle ID';
    EXCEPTION WHEN numeric_value_out_of_range THEN NULL;
    END;
    BEGIN
        PERFORM ST_CreateIndexRaster(grid, '8BUI', 251);
        RAISE EXCEPTION 'Expected 8BUI overflow';
    EXCEPTION WHEN numeric_value_out_of_range THEN NULL;
    END;
    BEGIN
        PERFORM ST_CreateIndexRaster(grid, falserowinc => 0);
        RAISE EXCEPTION 'Expected a zero step to fail';
    EXCEPTION WHEN invalid_parameter_value THEN NULL;
    END;
    BEGIN
        PERFORM ST_CreateIndexRaster(grid, falsecolinc => 1);
        RAISE EXCEPTION 'Expected overlapping columns to fail';
    EXCEPTION WHEN invalid_parameter_value THEN NULL;
    END;
END
$$;
ROLLBACK;

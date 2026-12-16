-----------------------------------------------------------------------
--
-- Copyright (c) 2010 Mateusz Loskot <mateusz@loskot.net>
-- Copyright (C) 2011 - 2013 Regents of the University of California
--   <bkpark@ucdavis.edu>
--
-- This program is free software; you can redistribute it and/or
-- modify it under the terms of the GNU General Public License
-- as published by the Free Software Foundation; either version 2
-- of the License, or (at your option) any later version.
--
-- This program is distributed in the hope that it will be useful,
-- but WITHOUT ANY WARRANTY; without even the implied warranty of
-- MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
-- GNU General Public License for more details.
--
-- You should have received a copy of the GNU General Public License
-- along with this program; if not, write to the Free Software Foundation,
-- Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
-----------------------------------------------------------------------

SET client_min_messages TO warning;

-----------------------------------------------------------------------
--- Test RASTER_COLUMNS
-----------------------------------------------------------------------

-- Check table exists
SELECT
	c.relname
FROM pg_class c, pg_views v
WHERE c.relname = v.viewname
	AND v.viewname = 'raster_columns';

-----------------------------------------------------------------------
--- Test AddRasterConstraints and DropRasterConstraints
-----------------------------------------------------------------------

DROP TABLE IF EXISTS test_raster_columns;
CREATE TABLE test_raster_columns (
	rid integer,
	rast raster
);
CREATE OR REPLACE FUNCTION make_test_raster(
	rid integer,
	width integer DEFAULT 2,
	height integer DEFAULT 2,
	ul_x double precision DEFAULT 0,
	ul_y double precision DEFAULT 0,
	skew_x double precision DEFAULT 0,
	skew_y double precision DEFAULT 0,
	initvalue double precision DEFAULT 1,
	nodataval double precision DEFAULT 0
)
	RETURNS void
	AS $$
	DECLARE
		x int;
		y int;
		rast raster;
	BEGIN
		rast := ST_MakeEmptyRaster(width, height, ul_x, ul_y, 1, 1, skew_x, skew_y, 0);
		rast := ST_AddBand(rast, 1, '8BUI', initvalue, nodataval);

		INSERT INTO test_raster_columns VALUES (rid, rast);

		RETURN;
	END;
	$$ LANGUAGE 'plpgsql';
-- no skew
SELECT make_test_raster(0, 2, 2, -2, -2);
SELECT make_test_raster(1, 2, 2, 0, 0, 0, 0, 2);
SELECT make_test_raster(2, 2, 2, 1, -1, 0, 0, 3);
SELECT make_test_raster(3, 2, 2, 1, 1, 0, 0, 4);
SELECT make_test_raster(4, 2, 2, 2, 2, 0, 0, 5);

CALL AddRasterConstraintsInSteps('test_raster_columns'::name, 'rast'::name, TRUE, 'srid'::text);
SELECT EXISTS(SELECT 1 FROM pg_constraint WHERE conrelid = 'test_raster_columns'::regclass AND conname = 'enforce_srid_rast');
BEGIN;
CALL AddRasterConstraintsInSteps('test_raster_columns'::name, 'rast'::name, TRUE, 'scale_x'::text);
ROLLBACK;
SELECT COALESCE(scale_x::text, 'NULL') FROM raster_columns WHERE r_table_name = 'test_raster_columns';
BEGIN;
CALL AddRasterConstraintsInSteps('test_raster_columns'::name, 'rast'::name, FALSE, 'scale_x'::text);
COMMIT;
SELECT scale_x FROM raster_columns WHERE r_table_name = 'test_raster_columns';
SELECT DropRasterConstraints('test_raster_columns', 'rast'::name, 'srid'::text, 'scale_x'::text);
CALL AddRasterConstraintsInSteps('test_raster_columns'::name, 'rast'::name, TRUE, FALSE, FALSE, FALSE, FALSE, FALSE, FALSE, FALSE, FALSE, FALSE, FALSE, FALSE, TRUE);
CALL AddRasterConstraintsInSteps(current_schema(), 'test_raster_columns'::name, 'rast'::name, FALSE, TRUE, FALSE, FALSE, FALSE, FALSE, FALSE, FALSE, FALSE, FALSE, FALSE, FALSE, TRUE);
SELECT srid, scale_x FROM raster_columns WHERE r_table_name = 'test_raster_columns';
SELECT DropRasterConstraints('test_raster_columns', 'rast'::name, 'srid'::text, 'scale_x'::text);

CREATE TABLE test_raster_columns_regular (rast raster);
INSERT INTO test_raster_columns_regular
VALUES (ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 4326), '8BUI'::text, 1, 0));

CREATE TABLE test_raster_xact_log (xid xid8);
CREATE OR REPLACE FUNCTION test_fail_extent_constraint()
RETURNS event_trigger LANGUAGE plpgsql AS $$
BEGIN
	IF EXISTS (
		SELECT 1 FROM pg_event_trigger_ddl_commands()
		WHERE command_tag = 'ALTER TABLE'
			AND object_identity LIKE '%test_raster_columns%'
	) THEN
		INSERT INTO test_raster_xact_log VALUES (pg_current_xact_id());
		IF EXISTS (
			SELECT 1 FROM pg_constraint
			WHERE conrelid = 'test_raster_columns'::regclass
				AND conname = 'enforce_max_extent_rast'
		) THEN
			RAISE EXCEPTION 'simulated extent constraint failure';
		END IF;
	END IF;
END;
$$;
CREATE EVENT TRIGGER test_fail_extent_trg
	ON ddl_command_end WHEN TAG IN ('ALTER TABLE')
	EXECUTE FUNCTION test_fail_extent_constraint();

-- Each axis must commit separately even when a single alias requests both.
CALL AddRasterConstraintsInSteps(current_schema(), 'test_raster_columns'::name, 'rast'::name, TRUE, 'scale'::text, 'blocksize'::text);
SELECT 'per-axis commits', COUNT(*), COUNT(DISTINCT xid) FROM test_raster_xact_log;
SELECT DropRasterConstraints('test_raster_columns', 'rast'::name, 'scale'::text, 'blocksize'::text);
TRUNCATE test_raster_xact_log;

CALL AddRasterConstraintsInSteps(current_schema(), 'test_raster_columns_regular'::name, 'rast'::name, TRUE, 'regular_blocking'::text);
SELECT 'regular-blocking commits', COUNT(*), COUNT(DISTINCT xid) FROM test_raster_xact_log;
SELECT regular_blocking FROM raster_columns WHERE r_table_name = 'test_raster_columns_regular';
DROP TABLE test_raster_columns_regular;
TRUNCATE test_raster_xact_log;

CALL AddRasterConstraintsInSteps(current_schema(), 'test_raster_columns'::name, 'rast'::name, TRUE, 'srid'::text, 'scale_x'::text, 'extent'::text);
DROP EVENT TRIGGER test_fail_extent_trg;
DROP FUNCTION test_fail_extent_constraint();
SELECT COUNT(DISTINCT xid) FROM test_raster_xact_log;
DROP TABLE test_raster_xact_log;
SELECT srid, scale_x, ST_AsEWKT(extent) FROM raster_columns WHERE r_table_name = 'test_raster_columns';
SELECT DropRasterConstraints('test_raster_columns', 'rast'::name, 'srid'::text, 'scale_x'::text);

CALL AddRasterConstraintsInSteps('test_raster_columns'::name, 'rast'::name, FALSE, VARIADIC ARRAY[]::text[]);
SELECT 'empty_variadic_constraints_ok';

SELECT AddRasterConstraints(current_schema(), 'test_raster_columns', 'rast'::name);
SELECT r_table_name, r_raster_column, srid, scale_x, scale_y, blocksize_x, blocksize_y, same_alignment, regular_blocking, num_bands, pixel_types, nodata_values, ST_AsEWKT(extent) FROM raster_columns WHERE r_table_name = 'test_raster_columns';

SELECT DropRasterConstraints(current_schema(),'test_raster_columns', 'rast'::name);
SELECT r_table_name, r_raster_column, srid, scale_x, scale_y, blocksize_x, blocksize_y, same_alignment, regular_blocking, num_bands, pixel_types, nodata_values, ST_AsEWKT(extent) FROM raster_columns WHERE r_table_name = 'test_raster_columns';

SELECT AddRasterConstraints('test_raster_columns', 'rast'::name, 'srid'::text, 'extent', 'blocksize');
SELECT r_table_name, r_raster_column, srid, scale_x, scale_y, blocksize_x, blocksize_y, same_alignment, regular_blocking, num_bands, pixel_types, nodata_values, ST_AsEWKT(extent) FROM raster_columns WHERE r_table_name = 'test_raster_columns';

SELECT DropRasterConstraints('test_raster_columns', 'rast'::name, 'scale'::text);
SELECT r_table_name, r_raster_column, srid, scale_x, scale_y, blocksize_x, blocksize_y, same_alignment, regular_blocking, num_bands, pixel_types, nodata_values, ST_AsEWKT(extent) FROM raster_columns WHERE r_table_name = 'test_raster_columns';

SELECT AddRasterConstraints('test_raster_columns', 'rast', FALSE, TRUE, TRUE, FALSE, FALSE, TRUE, FALSE, TRUE, FALSE);
SELECT r_table_name, r_raster_column, srid, scale_x, scale_y, blocksize_x, blocksize_y, same_alignment, regular_blocking, num_bands, pixel_types, nodata_values, ST_AsEWKT(extent) FROM raster_columns WHERE r_table_name = 'test_raster_columns';

SELECT DropRasterConstraints(current_schema(), 'test_raster_columns', 'rast'::name, 'scale'::text);
SELECT r_table_name, r_raster_column, srid, scale_x, scale_y, blocksize_x, blocksize_y, same_alignment, regular_blocking, num_bands, pixel_types, nodata_values, ST_AsEWKT(extent) FROM raster_columns WHERE r_table_name = 'test_raster_columns';

SELECT DropRasterConstraints(current_schema(), 'test_raster_columns', 'rast'::name);
DELETE FROM test_raster_columns;

-- regular_blocking

SELECT make_test_raster(1, 3, 3, 0, 0);
SELECT make_test_raster(2, 3, 3, 3, 0);
SELECT make_test_raster(3, 3, 3, 0, 3);
SELECT make_test_raster(4, 3, 3, 3, 3);

SELECT AddRasterConstraints(current_schema(), 'test_raster_columns', 'rast'::name);
SELECT AddRasterConstraints(current_schema(), 'test_raster_columns', 'rast'::name, 'regular_blocking');
SELECT r_table_name, r_raster_column, srid, scale_x, scale_y, blocksize_x, blocksize_y, same_alignment, regular_blocking, num_bands, pixel_types, nodata_values, ST_AsEWKT(extent) FROM raster_columns WHERE r_table_name = 'test_raster_columns';

-- spatially unique, this should fail
SELECT make_test_raster(0, 3, 3, 0, 0);

-- coverage tile, this should fail
SELECT make_test_raster(0, 3, 3, 1, 0);

SELECT DropRasterConstraints(current_schema(), 'test_raster_columns', 'rast'::name, 'regular_blocking');
SELECT r_table_name, r_raster_column, srid, scale_x, scale_y, blocksize_x, blocksize_y, same_alignment, regular_blocking, num_bands, pixel_types, nodata_values, ST_AsEWKT(extent) FROM raster_columns WHERE r_table_name = 'test_raster_columns';

-- check spatial_index
SELECT
	CASE
		WHEN spatial_index IS FALSE
			THEN NULL
		ELSE FALSE
	END
FROM raster_columns WHERE r_table_name = 'test_raster_columns';
CREATE INDEX test_raster_columns_rast_gist
	ON test_raster_columns
	USING gist
	(st_convexhull(rast));
SELECT
	CASE
		WHEN spatial_index IS FALSE
			THEN FALSE
		ELSE NULL
	END
FROM raster_columns WHERE r_table_name = 'test_raster_columns';

-- ticket #2215
CREATE TABLE test_raster_columns_2 AS
	SELECT rid, rast FROM test_raster_columns;
SELECT AddRasterConstraints(current_schema(), 'test_raster_columns_2', 'rast'::name);
SELECT AddRasterConstraints(current_schema(), 'test_raster_columns', 'rast'::name, 'regular_blocking');
DROP TABLE IF EXISTS test_raster_columns_2;

DROP FUNCTION make_test_raster(integer, integer, integer, double precision, double precision, double precision, double precision, double precision, double precision);
DROP TABLE IF EXISTS test_raster_columns;

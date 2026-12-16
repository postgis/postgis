CREATE TABLE raster_constraint_debug (rast raster);
INSERT INTO raster_constraint_debug
VALUES (ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 4326), '8BUI'::text, 1, 0));

CREATE TABLE raster_constraint_no_sample (rast raster);
INSERT INTO raster_constraint_no_sample VALUES (NULL);

SET intervalstyle = postgres;
SET client_min_messages = DEBUG1;
SELECT AddRasterConstraints('public'::name, 'raster_constraint_debug'::name, 'rast'::name, 'srid'::text);
CALL AddRasterConstraintsInSteps('public'::name, 'raster_constraint_debug'::name, 'rast'::name, TRUE, 'scale_x'::text, 'unknown'::text, 'extent'::text);
SELECT AddRasterConstraints('raster_constraint_no_sample'::name, 'rast'::name,
    'srid'::text, 'scale_x'::text);
CALL AddRasterConstraintsInSteps('raster_constraint_no_sample'::name, 'rast'::name, TRUE, 'srid'::text, 'extent'::text);
SELECT count(*) FROM pg_constraint WHERE conrelid = 'raster_constraint_no_sample'::regclass;
RESET intervalstyle;
SET client_min_messages = warning;

-- Keep the original function signatures callable with inferred boolean arguments.
PREPARE add_raster_legacy AS SELECT AddRasterConstraints('raster_constraint_debug', 'rast', TRUE, $1);
EXECUTE add_raster_legacy('false');
DEALLOCATE add_raster_legacy;
SELECT AddRasterConstraints('raster_constraint_debug', 'rast', TRUE, NULL) IS NULL;
SELECT AddRasterConstraints('public', 'raster_constraint_debug', 'rast', TRUE, 'false');
SELECT AddRasterConstraints('public', 'raster_constraint_debug', 'rast', TRUE, NULL) IS NULL;

-- The scale alias keeps the legacy result of the Y step. A sole failure
-- rolls back the successful X step, while another successful request lets it stand.
CREATE TABLE raster_constraint_varied_y (rast raster);
INSERT INTO raster_constraint_varied_y
SELECT ST_MakeEmptyRaster(2, 2, 0, 0, 1, -i, 0, 0, 4326) FROM generate_series(1, 2) AS i;
SELECT AddRasterConstraints('raster_constraint_varied_y', 'rast', ' ScAlE '::text);
SELECT count(*) FROM pg_constraint WHERE conrelid = 'raster_constraint_varied_y'::regclass;
SELECT AddRasterConstraints('raster_constraint_varied_y', 'rast', 'scale'::text, 'srid');
SELECT conname FROM pg_constraint WHERE conrelid = 'raster_constraint_varied_y'::regclass ORDER BY conname;
SELECT DropRasterConstraints('raster_constraint_varied_y', 'rast', 'scale'::text, 'srid');

-- The stepwise procedure keeps the committed axis when the next fails.
CALL AddRasterConstraintsInSteps('raster_constraint_varied_y', 'rast', TRUE, 'scale'::text);
SELECT conname FROM pg_constraint WHERE conrelid = 'raster_constraint_varied_y'::regclass ORDER BY conname;

CREATE TABLE raster_constraint_varied_x (rast raster);
INSERT INTO raster_constraint_varied_x
SELECT ST_MakeEmptyRaster(2, 2, 0, 0, i, -1, 0, 0, 4326) FROM generate_series(1, 2) AS i;
SELECT AddRasterConstraints('raster_constraint_varied_x', 'rast', 'scale'::text);
SELECT conname FROM pg_constraint WHERE conrelid = 'raster_constraint_varied_x'::regclass ORDER BY conname;

DROP TABLE raster_constraint_varied_x;
DROP TABLE raster_constraint_varied_y;
DROP TABLE raster_constraint_no_sample;
DROP TABLE raster_constraint_debug;

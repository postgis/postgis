CREATE TABLE upgrade_test_raster(r raster);
INSERT INTO upgrade_test_raster(r) VALUES
(
	ST_AddBand(
		ST_MakeEmptyRaster(
			10, 10, 1, 1, 2, 2, 0, 0,4326
		),
		1,
		'8BSI'::text,
		-129,
		NULL
	)
);

--SET client_min_messages TO ERROR;
SELECT AddRasterConstraints('upgrade_test_raster', 'r');

CREATE TABLE upgrade_test_raster_with_regular_blocking(r raster);
INSERT INTO upgrade_test_raster_with_regular_blocking(r) VALUES
(
	ST_AddBand(
		ST_MakeEmptyRaster(
			10, 10, 1, 1, 2, 2, 0, 0,4326
		),
		1,
		'8BSI'::text,
		-129,
		NULL
	)
);

--SET client_min_messages TO ERROR;
SELECT AddRasterConstraints('upgrade_test_raster_with_regular_blocking', 'r', 'regular_blocking');

-- See https://trac.osgeo.org/postgis/ticket/5484
CREATE VIEW upgrade_test_raster_view_st_value AS
SELECT
	ST_Value(r, ST_MakePoint(0, 0))
FROM upgrade_test_raster;

--- See https://trac.osgeo.org/postgis/ticket/5488
CREATE VIEW upgrade_test_raster_view_st_clip AS
SELECT
       -- signature dropped in PostGIS-2.1.0
       --st_clip(NULL::raster, NULL::int, NULL::geometry, NULL::float8[], NULL::boolean),
       -- sig1 new in PostGIS-2.1.0
       --st_clip(NULL::raster, NULL::int[], NULL::geometry, NULL::float8[], NULL::boolean),
       st_clip(NULL::raster, NULL::int, NULL::geometry, NULL::float8, NULL::boolean) sig2,
       st_clip(NULL::raster, NULL::int, NULL::geometry, NULL::boolean) sig3,
       st_clip(NULL::raster, NULL::geometry, NULL::float8[], NULL::boolean) sig4,
       st_clip(NULL::raster, NULL::geometry, NULL::float8, NULL::boolean) sig5,
       st_clip(NULL::raster, NULL::geometry, NULL::boolean) sig6;

-- See https://trac.osgeo.org/postgis/ticket/5489
CREATE VIEW upgrade_test_raster_view_st_intersects AS
SELECT
	st_intersects(NULL::raster, NULL::int, NULL::raster, NULL::integer) sig1,
	st_intersects(NULL::raster, NULL::raster) sig2,
	st_intersects(NULL::geometry, NULL::raster, NULL::int) sig3,
	st_intersects(NULL::raster, NULL::geometry, NULL::int) sig4,
	st_intersects(NULL::raster, NULL::int, NULL::geometry)  sig5;

-- See https://trac.osgeo.org/postgis/ticket/5490
CREATE VIEW upgrade_test_raster_view_st_slope AS
SELECT
	st_slope(NULL::raster, NULL::int, NULL::raster) sig1,
	st_slope(NULL::raster, NULL::int) sig2;

-- See https://trac.osgeo.org/postgis/ticket/5491
CREATE VIEW upgrade_test_raster_view_st_aspect AS
SELECT
	st_aspect(NULL::raster, NULL::int, NULL::raster) sig1,
	st_aspect(NULL::raster) sig2;

CREATE VIEW upgrade_test_raster_view_st_hillshade AS
SELECT
	st_hillshade(NULL::raster, NULL::int, NULL::raster) sig1,
	st_hillshade(NULL::raster) sig2,
	st_hillshade(r, 1) sig3
FROM upgrade_test_raster;

CREATE VIEW upgrade_test_raster_view_st_mapalgebra AS
SELECT
	st_mapalgebra(r, 1, '32BF', '[rast] + 1', NULL::float8) sig1,
	st_mapalgebra(r, '32BF', '[rast] + 2', NULL::float8) sig2,
	st_mapalgebra(r, 1, r, 1, '[rast1] + [rast2]', '32BF') sig3,
	st_mapalgebra(r, r, '[rast1] + 5', '32BF') sig4
FROM upgrade_test_raster;

DO $$
BEGIN
	IF EXISTS (
		SELECT 1 FROM pg_proc
		WHERE proname = 'st_mapalgebra'
		  AND proargtypes[0] = 'raster[]'::regtype
	) THEN
		EXECUTE $v$
			CREATE VIEW upgrade_test_raster_view_st_mapalgebra_array AS
			SELECT
				st_mapalgebra(ARRAY[ROW(r, 1)]::rastbandarg[], '32BF', '[rast1] + 10') sig5,
				st_mapalgebra(ARRAY[r], '32BF', ARRAY['[rast1.1] + 20']) sig6,
				st_mapalgebra(ARRAY[r], ARRAY['32BF'], ARRAY['[rast1.1] + 30']) sig7,
				st_mapalgebra(ARRAY[r], '32BF', '[rast1.1] + 40') sig8
			FROM upgrade_test_raster
		$v$;
	END IF;
END $$;

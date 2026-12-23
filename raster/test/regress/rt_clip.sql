SET client_min_messages TO warning;

DROP TABLE IF EXISTS raster_clip;
CREATE TABLE raster_clip (
	rid integer,
	rast raster
);
DROP TABLE IF EXISTS geom_clip;
CREATE TABLE geom_clip (
	gid integer,
	geom geometry
);
DROP TABLE IF EXISTS raster_clip_out;
CREATE TABLE raster_clip_out (
	tid integer,
	rid integer,
	gid integer,
	rast raster, touched boolean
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
		rast := ST_MakeEmptyRaster(width, height, ul_x, ul_y, 1, -1, skew_x, skew_y, 0);
		rast := ST_AddBand(rast, 1, '8BUI', initvalue, nodataval);

		INSERT INTO raster_clip VALUES (rid, rast);

		RETURN;
	END;
	$$ LANGUAGE 'plpgsql';

-- Define three rasters
-- The first one 1 band with a novalue defined and one pixel set to nodata value
SELECT make_test_raster(1, 4, 4, 0, 0, 0, 0, 1, 0);
UPDATE raster_clip SET rast = ST_SetValue(rast, 3, 2, NULL) WHERE rid = 1;

-- The second one 3 bands with a novalue defined for the first two band but not set for the third band and one pixel set to nodata value in every band
SELECT make_test_raster(2, 4, 4, 0, 0, 0, 0, 10, 0);
UPDATE raster_clip SET rast = ST_SetValue(rast, 3, 2, NULL) WHERE rid = 2;
UPDATE raster_clip SET rast = ST_AddBand(rast, '8BUI'::text, 2, 0) WHERE rid = 2;
UPDATE raster_clip SET rast = ST_SetValue(rast, 2, 3, 2, NULL) WHERE rid = 2;
UPDATE raster_clip SET rast = ST_AddBand(rast, '8BUI'::text, 3, NULL) WHERE rid = 2;

-- The third one 1 band skewed 40 degree, (Can't test this yet as ST_AsRaster() still produces badly aligned raster. See ticket #1574)
--SELECT make_test_raster(3, 4, 4, 0, 0, 0, 0, 1, 0);
--UPDATE raster_clip SET rast = ST_SetSkew(rast, -0.15, -0.15) WHERE rid = 3;
--UPDATE raster_clip SET rast = ST_SetValue(rast, 3, 2, NULL) WHERE rid = 3;

-- Add a first polygon small and outside the extent of the raster
INSERT INTO geom_clip VALUES (1, ST_Buffer(ST_SetSRID(ST_MakePoint(-1, 1), 0), 0.2));
-- Add a second polygon small, inside the extent of the raster but in the nodata value pixel
INSERT INTO geom_clip VALUES (2, ST_Buffer(ST_SetSRID(ST_MakePoint(2.5, -1.5), 0), 0.2));
-- Add a second polygon small but inside the extent of the raster
INSERT INTO geom_clip VALUES (3, ST_Buffer(ST_SetSRID(ST_MakePoint(1.5, -1.5), 0), 0.2));
-- Add a third polygon big cutting the raster
INSERT INTO geom_clip VALUES (4, ST_Buffer(ST_SetSRID(ST_MakePoint(4, -2.5), 0), 2.8));
-- Add a fourth polygon englobing the two first rasters
INSERT INTO geom_clip VALUES (5, ST_Buffer(ST_SetSRID(ST_MakePoint(2, -2), 0), 3));

DROP FUNCTION make_test_raster(integer, integer, integer, double precision, double precision, double precision, double precision, double precision, double precision);

-- Test 1 without trimming, without defining a nodata value
INSERT INTO raster_clip_out
SELECT 1, rid, gid, ST_Clip(rast, geom, false, touched => t1::boolean), t1::boolean AS touched
FROM raster_clip, geom_clip, generate_series(0,1) AS t1;

-- Test 2 with trimming, without defining a nodata value
INSERT INTO raster_clip_out
SELECT 2, rid, gid, ST_Clip(rast, geom, true, touched => t1::boolean), t1::boolean AS touched
FROM raster_clip, geom_clip, generate_series(0,1) AS t1;

-- Test 3 without trimming, defining a nodata value
INSERT INTO raster_clip_out
SELECT 3, rid, gid, ST_Clip(rast, geom, ARRAY[255, 254, 253], false, touched => t1::boolean), t1::boolean AS touched
FROM raster_clip, geom_clip, generate_series(0,1) AS t1;

-- Test 4 with trimming, defining a nodata value
INSERT INTO raster_clip_out
SELECT 4, rid, gid, ST_Clip(rast, geom, ARRAY[255, 254, 253], true, touched => t1::boolean), t1::boolean AS touched
FROM raster_clip, geom_clip, generate_series(0,1) AS t1;

-- Display the metadata of the resulting rasters
SELECT
	tid,
	rid,
	gid,
	round(upperleftx::numeric, 3) AS upperleftx,
	round(upperlefty::numeric, 3) AS upperlefty,
	width,
	height,
	round(scalex::numeric, 3) AS scalex,
	round(scaley::numeric, 3) AS scaley,
	round(skewx::numeric, 3) AS skewx,
	round(skewy::numeric, 3) AS skewy,
	srid,
	numbands,
	pixeltype,
	round(nodatavalue::numeric, 3) AS nodatavalue, touched
FROM (
	SELECT  tid,
	        rid,
		gid,
		md.*,
		bmd.*, touched
	FROM raster_clip_out
		LEFT JOIN LATERAL ST_Metadata(rast) AS md ON true
		LEFT JOIN LATERAL ST_BandMetadata(rast, 1) AS bmd ON true
) AS r;

-- Display the pixels and the values of the resulting rasters (raster 1)
SELECT
	tid,
	rid,
	gid,
	(gvxy).x,
	(gvxy).y,
	(gvxy).val,
	ST_AsText((gvxy).geom) geom, touched
FROM (SELECT tid, rid, gid, gvxy, touched
      FROM raster_clip_out, ST_PixelAsPolygons(rast) AS gvxy
      WHERE rid = 1
) foo
ORDER BY 1, 2, 3, 4, 5, 7,8;

-- Display the pixels and the values of the resulting rasters (raster 2, 3 bands)
SELECT
	tid,
	rid,
	gid,
	band,
	(gvxy).x,
	(gvxy).y,
	touched,
	(gvxy).val,
	ST_AsText((gvxy).geom) geom, count(1) OVER(PARTITION BY tid,rid,gid, band,touched) AS numpp
FROM (SELECT tid, rid, gid, band, gvxy, touched
      FROM raster_clip_out, generate_series(1, 3) band,
				ST_PixelAsPolygons(rast, band) AS gvxy
      WHERE rid = 2
) foo
ORDER BY 1, 2, 3, 4, 5, 6, 7, 8;

DROP TABLE IF EXISTS geom_clip;
DROP TABLE IF EXISTS raster_clip;
DROP TABLE IF EXISTS raster_clip_out;

-- #5148 mask raster not aligned to input raster
SELECT
	ST_UpperLeftX(rast) AS x,
	ST_UpperLeftY(rast) AS y,
	ST_Width(rast) AS w,
	ST_Height(rast) AS h
FROM ST_Clip(
	ST_AddBand(
		ST_MakeEmptyRaster(100, 100, 0, 0.001, 1e-5, -1e-5, 0, 0, 0),
		1, '8BUI', 1, 0
	),
	ST_GeomFromText('POLYGON((0 0.0009999, 0.0001 0.0009999, 0.0001 0.0009, 0 0.0009, 0 0.0009999))')
) AS rast;

-- #6048 clipping a sparse band selection should populate dense output bands
WITH test_rast AS (
	SELECT ST_AddBand(
		ST_AddBand(
			ST_AddBand(
				ST_SetSRID(
					ST_MakeEmptyRaster(4, 4, 0, 4, 1, -1, 0, 0),
					4326
				),
				'8BUI'::text, 11, 1
			),
			'8BUI'::text, 22, 2
		),
		'8BUI'::text, 33, 3
	) AS rast
), test_geom AS (
	SELECT ST_SetSRID(ST_MakeEnvelope(1, 1, 3, 3), 4326) AS geom
)
SELECT '#6048.1',
	ST_Width(rast),
	ST_Height(rast),
	ST_NumBands(rast),
	ST_BandNoDataValue(rast, 1)::int,
	ST_Value(rast, 1, 2, 2)::int
FROM (
	SELECT _ST_Clip(rast, ARRAY[3], geom, ARRAY[255, 255, 255], FALSE) AS rast
	FROM test_rast, test_geom
) AS clipped;

WITH test_rast AS (
	SELECT ST_AddBand(
		ST_AddBand(
			ST_AddBand(
				ST_SetSRID(
					ST_MakeEmptyRaster(4, 4, 0, 4, 1, -1, 0, 0),
					4326
				),
				'8BUI'::text, 11, 1
			),
			'8BUI'::text, 22, 2
		),
		'8BUI'::text, 33, 3
	) AS rast
), test_geom AS (
	SELECT ST_SetSRID(ST_MakeEnvelope(1, 1, 3, 3), 4326) AS geom
)
SELECT '#6048.2',
	ST_NumBands(rast),
	ST_BandNoDataValue(rast, 1)::int,
	ST_BandNoDataValue(rast, 2)::int,
	ST_Value(rast, 1, 2, 2)::int,
	ST_Value(rast, 2, 2, 2)::int
FROM (
	SELECT _ST_Clip(rast, ARRAY[3, 1], geom, ARRAY[253, 251], FALSE) AS rast
	FROM test_rast, test_geom
) AS clipped;

-- An empty nodata array must leave source bands' nodata metadata unchanged.
SELECT 'GT-989', ST_BandNoDataValue(
	ST_Clip(
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 2, 1, -1, 0, 0, 0), 1, '8BUI', 1, 7),
		ST_MakeEnvelope(0, 0, 2, 2),
		ARRAY[]::double precision[]
	), 1);

-- #4009 rasterize a geometry array once and preserve the raster extent.
WITH r AS (
    SELECT ST_AddBand(ST_SetSRID(ST_MakeEmptyRaster(5, 5, 0, 5, 1, -1, 0, 0), 4326),
                      '8BUI'::text, 7, 0) AS rast
), g AS (
    SELECT ARRAY[
        ST_MakeEnvelope(0, 2, 2, 5, 4326),
        ST_MakeEnvelope(3, 0, 5, 3, 4326),
        ST_MakeEnvelope(1, 1, 4, 4, 4326)
    ]::geometry[] AS geoms
), c AS (
    SELECT ST_Clip(rast, geoms, 99.0) AS clipped,
           ST_Clip(rast, ARRAY[geoms[1], NULL, geoms[2]]::geometry[], 99.0) AS null_member,
           ST_Clip(rast, ARRAY[]::geometry[], 99.0) AS empty_array
    FROM r, g
)
SELECT '#4009', ST_Width(clipped), ST_Height(clipped),
       (ST_SummaryStats(clipped, 1, TRUE)).count,
       (ST_SummaryStats(null_member, 1, TRUE)).count,
       ST_Width(empty_array), ST_Height(empty_array),
       (ST_SummaryStats(empty_array, 1, TRUE)).count,
       ST_AsBinary(clipped) =
           ST_AsBinary(ST_Clip(rast, ST_Union(geoms), 99.0, false))
FROM c, r, g;

-- A single nodata value applies to every band.
WITH r AS (
    SELECT ST_AddBand(ST_AddBand(ST_SetSRID(ST_MakeEmptyRaster(3, 3, 0, 3, 1, -1, 0, 0), 4326),
                                 '8BUI'::text, 7, 0), '8BUI'::text, 8, 0) AS rast
), c AS (
    SELECT ST_Clip(rast, ARRAY[ST_MakeEnvelope(1, 1, 2, 2, 4326)]::geometry[], 99.0) AS rast
    FROM r
)
SELECT '#4009-multiband', ST_NumBands(rast), ST_BandNoDataValue(rast, 1),
       ST_BandNoDataValue(rast, 2), ST_Width(rast), ST_Height(rast)
FROM c;

-- A NULL array is SQL NULL; NULL nodata uses the input band's nodata value.
WITH r AS (
    SELECT ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 2, 1, -1, 0, 0), '8BUI'::text, 1, 5) AS rast
)
SELECT '#4009-null-inputs',
       ST_Clip(rast, NULL::geometry) IS NULL,
       ST_BandNoDataValue(ST_Clip(rast, ARRAY[]::geometry[], NULL), 1),
       ST_Clip(rast, NULL::geometry[], 99.0) IS NULL
FROM r;

-- Mixed SRIDs are rejected.
DO $$
DECLARE message text;
BEGIN
    PERFORM ST_Clip(
        ST_AddBand(ST_SetSRID(ST_MakeEmptyRaster(2, 2, 0, 2, 1, -1, 0, 0), 4326), '8BUI'::text, 1, 0),
        ARRAY[ST_MakeEnvelope(0, 0, 1, 1, 3857)]::geometry[], NULL::double precision);
    RAISE EXCEPTION 'expected SRID mismatch';
EXCEPTION WHEN OTHERS THEN
    GET STACKED DIAGNOSTICS message = MESSAGE_TEXT;
    IF position('same SRID' in message) = 0 THEN RAISE; END IF;
END $$;

-- Mixed Z/M dimensions, mixed geometry dimensions, and all-NULL elements with crop=false.
WITH r AS (
    SELECT ST_AddBand(ST_SetSRID(ST_MakeEmptyRaster(5, 5, 0, 5, 1, -1, 0, 0), 4326), '8BUI'::text, 7, 0) AS rast
), c AS (
    SELECT ST_Clip(rast, ARRAY[
               ST_Force3DZ(ST_MakeEnvelope(0, 0, 2, 2, 4326), 10),
               ST_SetSRID(ST_MakePoint(4.5, 4.5, 1, 2), 4326)
           ]::geometry[], 99.0) AS zm_mixed,
           ST_Clip(rast, ARRAY[NULL::geometry, NULL::geometry], 99.0) AS all_null_nocrop
    FROM r
)
SELECT '#4009-zm-mixed', ST_Width(zm_mixed), ST_Height(zm_mixed),
       (ST_SummaryStats(zm_mixed, 1, TRUE)).count,
       ST_Width(all_null_nocrop), ST_Height(all_null_nocrop),
       (ST_SummaryStats(all_null_nocrop, 1, TRUE)).count
FROM c;

-- Prepared statement with geometry[] parameter.
PREPARE clip_geom_array_plan(geometry[]) AS
    SELECT ST_Width(c), ST_Height(c), (ST_SummaryStats(c, 1, TRUE)).count
    FROM (
        SELECT ST_Clip(
            ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 5, 1, -1, 0, 0), '8BUI'::text, 7, 0),
            $1, 99.0
        ) AS c
    ) s;
EXECUTE clip_geom_array_plan(ARRAY[ST_MakeEnvelope(0, 0, 3, 3), ST_MakeEnvelope(1, 1, 4, 4)]::geometry[]);
DEALLOCATE clip_geom_array_plan;

-- Empty/all-NULL geometry[] and empty geometry with crop=false on a skewed non-unit-scale raster.
WITH r AS (
    SELECT ST_AddBand(
        ST_SetSRID(ST_MakeEmptyRaster(4, 4, 0.25, 4.75, 0.5, -0.5, 0.1, -0.05, 4326), 4326),
        '8BUI'::text, 7, 0
    ) AS rast
), c AS (
    SELECT rast,
           ST_Clip(rast, ARRAY[]::geometry[], 99.0) AS empty_arr,
           ST_Clip(rast, ARRAY[NULL::geometry], 99.0) AS null_arr,
           ST_Clip(rast, ARRAY[ST_GeomFromText('POLYGON EMPTY', 4326)], 99.0) AS empty_geom
    FROM r
)
SELECT '#4009-skew-empty-nocrop',
       ST_Width(empty_arr), ST_Height(empty_arr), ST_SameAlignment(rast, empty_arr),
       (ST_SummaryStats(empty_arr, 1, TRUE)).count,
       ST_Width(null_arr), ST_Height(null_arr), ST_SameAlignment(rast, null_arr),
       (ST_SummaryStats(null_arr, 1, TRUE)).count,
       ST_Width(empty_geom), ST_Height(empty_geom), ST_SameAlignment(rast, empty_geom),
       (ST_SummaryStats(empty_geom, 1, TRUE)).count
FROM c;

-- External TOASTed >2KB 2D and 3D geometries and geometry[] inputs.
CREATE TEMP TABLE clip_toast_test (id int, g geometry, arr geometry[]);
ALTER TABLE clip_toast_test ALTER COLUMN g SET STORAGE EXTERNAL;
ALTER TABLE clip_toast_test ALTER COLUMN arr SET STORAGE EXTERNAL;
INSERT INTO clip_toast_test
SELECT 1,
       ST_Buffer(ST_SetSRID(ST_MakePoint(2.5, 2.5), 4326), 1.5, 200),
       ARRAY[
           ST_Buffer(ST_SetSRID(ST_MakePoint(2.5, 2.5), 4326), 1.5, 200),
           ST_MakeEnvelope(0, 0, 1, 1, 4326)
       ]::geometry[];
WITH r AS (
    SELECT ST_AddBand(ST_SetSRID(ST_MakeEmptyRaster(5, 5, 0, 5, 1, -1, 0, 0), 4326), '8BUI'::text, 7, 0) AS rast
), c AS (
    SELECT ST_Clip(rast, g, 99.0) AS s2d,
           ST_Clip(rast, ST_Force3DZ(g, 10), 99.0) AS s3d,
           ST_Clip(rast, arr, 99.0) AS a2d,
           ST_Clip(rast, ARRAY[ST_Force3DZ(g, 10)]::geometry[], 99.0) AS a3d
    FROM r, clip_toast_test
)
SELECT '#4009-toasted',
       pg_column_size(g) > 2000, pg_column_size(arr) > 2000,
       ST_Width(s2d), ST_Height(s2d), (ST_SummaryStats(s2d, 1, TRUE)).count,
       ST_Width(s3d), ST_Height(s3d), (ST_SummaryStats(s3d, 1, TRUE)).count,
       ST_Width(a2d), ST_Height(a2d), (ST_SummaryStats(a2d, 1, TRUE)).count,
       ST_Width(a3d), ST_Height(a3d), (ST_SummaryStats(a3d, 1, TRUE)).count
FROM c, clip_toast_test;
DROP TABLE pg_temp.clip_toast_test;

-- A schema-qualified call works with only pg_catalog in search_path.
CREATE TEMP TABLE clip_path_test AS
SELECT ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 2, 1, -1, 0, 0), '8BUI'::text, 7, 0) AS rast;
DO $$
DECLARE
    test_rast raster;
    clipped_rast raster;
    raster_schema name;
    old_search_path text := current_setting('search_path');
BEGIN
    SELECT rast INTO test_rast FROM pg_temp.clip_path_test;
    SELECT nspname INTO raster_schema
    FROM pg_catalog.pg_namespace
    WHERE oid = (SELECT typnamespace FROM pg_catalog.pg_type WHERE oid = pg_typeof(test_rast));

    PERFORM set_config('search_path', 'pg_catalog', true);
    EXECUTE format(
        'SELECT %1$I.ST_Clip($1, ARRAY[%1$I.ST_MakeEnvelope(0,1,1,2)], 99.0)',
        raster_schema
    ) INTO clipped_rast USING test_rast;
    PERFORM set_config('search_path', old_search_path, true);

    IF ST_AsBinary(clipped_rast) IS DISTINCT FROM
       ST_AsBinary(ST_Clip(test_rast, ST_MakeEnvelope(0, 1, 1, 2), 99.0, false)) THEN
        RAISE EXCEPTION 'schema-qualified ST_Clip produced an unexpected raster';
    END IF;
END $$;
DROP TABLE pg_temp.clip_path_test;

-- Bare literals still use the single-geometry overload and crop by default.
-- The same polygon in an array keeps the full extent of the source.
WITH source AS (
    SELECT ST_AddBand(ST_MakeEmptyRaster(4, 4, 0, 4, 1, -1, 0, 0),
                      '8BUI'::text, 7, 0) AS rast
)
SELECT '#4009-literal',
       ST_Width(ST_Clip(rast, 'POLYGON((1 1,1 2,2 2,2 1,1 1))', 99)),
       ST_Clip(rast, NULL, 99.0) IS NULL,
       ST_Width(ST_Clip(rast => rast, geom => 'POLYGON((1 1,1 2,2 2,2 1,1 1))',
                        nodataval => 99::float8)),
       ST_Width(ST_Clip(rast, ARRAY[ST_MakeEnvelope(1, 1, 2, 2)], 99))
FROM source;

-- NULL nodata uses the pixel type minimum when the input band has no nodata.
WITH r AS (
    SELECT ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 3, 1, -1, 0, 0),
                                 '8BUI'::text, 7, NULL), '16BSI'::text, 8, NULL) AS rast
), clipped AS (
    SELECT rast,
           ST_Clip(rast, ARRAY[NULL::geometry], NULL) AS empty_mask,
           ST_Clip(rast, ARRAY[ST_MakeEnvelope(1, 1, 2, 2)], NULL) AS one_pixel
    FROM r
)
SELECT '#4009-nodata-fallback', ST_BandNoDataValue(empty_mask, 1),
       ST_BandNoDataValue(empty_mask, 2),
       (ST_SummaryStats(empty_mask, 1, true)).count, (ST_SummaryStats(empty_mask, 2, true)).count,
       (ST_SummaryStats(one_pixel, 1, true)).count, (ST_SummaryStats(one_pixel, 2, true)).count,
       ST_SameAlignment(rast, empty_mask), ST_Width(empty_mask), ST_Height(empty_mask)
FROM clipped;

-- Away from grid edges the array and uncropped scalar masks must agree.
WITH grid AS (
    SELECT ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(5, 5, 10, 15, 1, -1, 0.25, 0.125),
                                  '8BUI'::text, 7, 0), 1, 3, 3, 42) AS rast
), masks AS (
    SELECT ST_Clip(rast, geom, 0, false) AS scalar, ST_Clip(rast, ARRAY[geom], 0) AS combined
    FROM grid CROSS JOIN LATERAL (VALUES
        (ST_PixelAsCentroid(rast, 3, 3)),
        (ST_PixelAsPolygon(rast, 3, 3)),
        (ST_MakeLine(ST_PixelAsCentroid(rast, 1, 2), ST_PixelAsCentroid(rast, 4, 2)))) AS g(geom)
)
SELECT '#4009-skew-scalar', count(*), bool_and(ST_AsBinary(scalar) = ST_AsBinary(combined))
FROM masks;

-- Pixel selection must survive translating a finely skewed grid. The point
-- and line lie strictly inside column 2, close to its edge with column 1.
WITH grid(label, x, y, s, skewx, skewy, dy) AS (
    SELECT label, x, y, 3::float8 / 33554432, 3::float8 / 134217728,
           2::float8 / 134217728, 1::float8 / 140737488355328
    FROM (VALUES ('origin', 0::float8, 0::float8), ('translated', 170, 41.125)) AS v(label, x, y)
), inputs AS (
    SELECT label,
           ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(3, 1, x, y, s, -s, skewx, skewy, 4326),
                                   '64BF'::text, 0, -999), 1, 1, 1, ARRAY[[11, 12, 13]]::float8[]) AS rast,
           ST_Point(x + s + skewx / 2, y + skewy - s / 2 + dy, 4326) AS p,
           ST_MakeLine(ST_Point(x + s + skewx / 4, y + skewy - s / 4 + dy, 4326),
                       ST_Point(x + s + 3 * skewx / 4, y + skewy - 3 * s / 4 + dy, 4326)) AS l
    FROM grid
)
SELECT '#4009-translated-mask', label,
       ST_Contains(ST_PixelAsPolygon(rast, 2, 1), p),
       ST_Contains(ST_PixelAsPolygon(rast, 2, 1), l),
       ST_DumpValues(ST_Clip(rast, ARRAY[p], -999), 1),
       ST_DumpValues(ST_Clip(rast, ARRAY[l], -999), 1),
       ST_DumpValues(ST_Clip(rast, ARRAY[p, l, ST_PixelAsPolygon(rast, 3, 1)], NULL), 1)
FROM inputs ORDER BY label;

-- The represented point is strictly inside column 2, but evaluating the
-- inverse with binary64 arithmetic gives a pixel coordinate below 1.
WITH inputs AS (
    SELECT ST_AddBand(ST_MakeEmptyRaster(9, 7, 0, 0, 0.75, -0.75, 0.2, 0.3, 4326),
                      '8BUI'::text, 7, 0) AS rast,
           ST_Point(1.2, -1.3874999999999997, 4326) AS p
), clipped AS (
    SELECT ST_Clip(rast, ARRAY[p], 0) AS point_mask,
           ST_Clip(rast, ARRAY[ST_MakeLine(p, ST_Point(1.23125, -1.3874999999999997, 4326))], 0) AS line_mask
    FROM inputs
)
SELECT '#4009-rounded-mask-edge',
       ST_Count(point_mask), ST_Value(point_mask, 2, 3),
       ST_Count(line_mask), ST_Value(line_mask, 2, 3)
FROM clipped;

-- Polygon coverage depends on centers, even where every vertex has an
-- unambiguous containing pixel. Small strict offsets must survive skew.
WITH grids(label, x, y, kx, ky, sy, dx, dy) AS (
    VALUES ('moderate', 0::float8, 0::float8, 0.75::float8, 1::float8, 1::float8,
            -1::float8 / 2251799813685248, -1::float8 / 2251799813685248),
           ('rotated', 170, 41.125, 0.0009765625, 0.0009765625, -1,
            0, -1::float8 / 140737488355328)
), inputs AS (
    SELECT label,
           ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(3, 2, x, y, 1, sy, kx, ky, 4326),
                                   '8BUI'::text, 0, 0), 1, 1, 1,
                        ARRAY[[11,12,13],[21,22,23]]::float8[]) AS rast,
           ST_ConvexHull(ST_MakeEmptyRaster(1, 1, x + 0.5 + kx / 4 + dx,
                                          y + ky / 2 + sy / 4 + dy, 1, sy, kx, ky, 4326)) AS polygon
    FROM grids
)
SELECT '#4009-polygon-center', label,
       ST_Contains(polygon, ST_PixelAsCentroid(rast, 1, 1)),
       ST_Disjoint(polygon, ST_PixelAsCentroid(rast, 2, 1)),
       ST_DumpValues(ST_Clip(rast, ARRAY[polygon], 0), 1),
       ST_DumpValues(ST_Clip(rast, ARRAY[ST_Reverse(polygon), ST_PixelAsPolygon(rast, 3, 2)], NULL), 1)
FROM inputs ORDER BY label;

-- A partial clip can choose an unused value even when both endpoints are data.
-- A complete clip needs no nodata, including on bands with valid minimum values.
WITH r AS (
    SELECT ST_SetValues(
        ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(4, 1, 0, 1, 1, -1, 0, 0),
                             '2BUI'::text, 0, NULL), '16BSI'::text, -32768, NULL),
        1, 1, 1, ARRAY[[0, 3, 1, 2]]::double precision[]
    ) AS rast
), clipped AS (
    SELECT ST_Clip(rast, ARRAY[ST_MakeEnvelope(0, 0, 3, 1)], NULL) AS partial,
           ST_Clip(rast, ARRAY[ST_MakeEnvelope(0, 0, 4, 1)], NULL) AS whole
    FROM r
)
SELECT '#4009-unused-nodata', ST_BandNoDataValue(partial, 1), ST_BandNoDataValue(partial, 2),
       ST_DumpValues(partial, 1), ST_DumpValues(partial, 2),
       ST_BandNoDataValue(whole, 1) IS NULL, ST_BandNoDataValue(whole, 2) IS NULL,
       ST_Count(whole, 1), ST_Count(whole, 2)
FROM clipped;

-- Each floating-point type must keep a selected pixel at the type minimum.
WITH pixels(type, value) AS (
    VALUES ('16BF', -65504::double precision), ('32BF', -3.4028234663852886e38),
           ('64BF', -1.7976931348623157e308)
), clipped AS (
    SELECT type, value, ST_Clip(
        ST_AddBand(ST_MakeEmptyRaster(3, 1, 0, 1, 1, -1, 0, 0), type, value, NULL),
        ARRAY[ST_MakeEnvelope(1, 0, 2, 1)], NULL
    ) AS rast
    FROM pixels
)
SELECT '#4009-float-nodata', type, ST_Count(rast, 1),
       ST_Value(rast, 1, 2, 1) = value, ST_Value(rast, 1, 3, 1) IS NULL,
       ST_BandPixelType(rast, 1) = type
FROM clipped ORDER BY type;

-- Write +Infinity, -Infinity and a NaN with a payload in the raster's byte
-- order. Numeric setters would clamp the infinities before ST_Clip sees them.
WITH samples(type, bytes, big, little) AS (
    VALUES ('16BF', 2, '7c00fc007e17', '007c00fc177e'),
           ('32BF', 4, '7f800000ff8000007fc00017', '0000807f000080ff1700c07f'),
           ('64BF', 8, '7ff0000000000000fff00000000000007ff8000000000017',
                       '000000000000f07f000000000000f0ff170000000000f87f')
), inputs AS (
    SELECT *, ST_AsBinary(ST_AddBand(ST_MakeEmptyRaster(4, 1, 0, 1, 1), type, 7, NULL)) AS data
    FROM samples
), words AS (
    SELECT *, decode(CASE get_byte(data, 0) WHEN 1 THEN little ELSE big END, 'hex') AS pixels
    FROM inputs
), rasters AS (
    SELECT *, ST_RastFromWKB(overlay(data placing pixels from 63 + bytes for 3 * bytes)) AS rast,
           ARRAY[ST_MakeEnvelope(0, 0, 3, 1)] AS mask
    FROM words
), marked AS (
    SELECT *, ST_RastFromWKB(overlay(set_byte(ST_AsBinary(rast), 61, get_byte(data, 61) | 64)
                      placing substr(pixels, 1 + pos * bytes, bytes) from 63 for bytes)) AS src
    FROM rasters CROSS JOIN (VALUES (0, 'Infinity'::float8), (1, '-Infinity'::float8)) AS signs(pos, marker)
), clipped AS (
    SELECT *, ST_Clip(rast, ARRAY[ST_MakeEnvelope(0, 0, 4, 1)], NULL) AS whole,
           ST_Clip(rast, mask, NULL) AS part, ST_Clip(src, mask, NULL) AS inherited,
           ST_Clip(src, mask, 42) AS replaced
    FROM marked
)
SELECT '#4009-special', type,
       bool_and(ST_Count(whole) = 4 AND ST_AsBinary(whole) = ST_AsBinary(rast)),
       bool_and(ST_Count(part) = 3 AND substr(ST_AsBinary(part), 63 + bytes, 3 * bytes) = pixels),
       bool_and(ST_Count(inherited) = 2 AND ST_BandNoDataValue(inherited) = marker
                AND ST_Value(inherited, 4, 1, false) = marker),
       bool_and(ST_Count(replaced) = 2 AND ST_Value(replaced, pos + 1, 1, false) = 42)
FROM clipped GROUP BY type ORDER BY type;

-- Do not change existing expression indexes or stored results when adding
-- the array overload. Inspect the actual bytes through the raw pixel value.
WITH samples AS (
    SELECT type, sign * 2.0::float8 ^ (-24) AS tiny,
           ST_MakeEmptyRaster(2, 1, 0, 1, 1) AS empty,
           ST_MakeEnvelope(0, 0, 1, 1) AS mask
    FROM (VALUES ('16BF'), ('32BF'), ('64BF')) AS types(type)
    CROSS JOIN (VALUES (-1), (1)) AS signs(sign)
), clipped AS (
    SELECT type, tiny,
           ST_AddBand(empty, type, tiny, NULL) AS added,
           ST_Clip(ST_AddBand(empty, type, 7, NULL), mask, tiny, false) AS scalar_clip,
           ST_Clip(ST_AddBand(empty, type, 7, NULL), ARRAY[mask], tiny) AS array_clip
    FROM samples
)
SELECT '#4009-scalar-compat', type,
       bool_and(ST_Value(added, 1, 1, false) IS NOT DISTINCT FROM 0),
       bool_and(ST_Value(scalar_clip, 2, 1, false) IS NOT DISTINCT FROM 0),
       bool_and(ST_Value(array_clip, 2, 1, false) IS NOT DISTINCT FROM tiny)
FROM clipped GROUP BY type ORDER BY type;

-- A nonzero NODATA smaller than FLT_EPSILON must be stored verbatim.
WITH clipped AS (
    SELECT type, ST_Clip(
        ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 1, 1), type, 7, NULL),
        ARRAY[ST_Point(0.5, 0.5)], 2.0::float8 ^ (-24)
    ) AS rast
    FROM (VALUES ('16BF'), ('32BF'), ('64BF')) AS types(type)
)
SELECT '#4009-small-nodata', type, ST_Count(rast),
       ST_Value(rast, 2, 1, false) = ST_BandNoDataValue(rast)
FROM clipped ORDER BY type;

-- A one-bit band using both values cannot encode a separate masked state.
DO $$
DECLARE r raster;
DECLARE mask geometry[] := ARRAY[ST_MakeEnvelope(0, 0, 2, 1)];
BEGIN
    r := ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(3, 1, 0, 1, 1, -1, 0, 0),
                               '1BB'::text, 0, NULL), 1, 2, 1, 1);
    IF ST_Count(ST_Clip(r, mask, 0), 1) <> 1 THEN
        RAISE EXCEPTION 'explicit NODATA override did not mask zero';
    END IF;
    PERFORM ST_Clip(r, mask, NULL);
    RAISE EXCEPTION 'expected an exhausted NODATA domain';
EXCEPTION WHEN data_exception THEN
    IF SQLERRM <> 'No unused NODATA value for clipped 1BB band' THEN
        RAISE;
    END IF;
END $$;

-- A polygon and a disjoint point at the exact cell center on a decimal grid.
WITH source AS (
    SELECT ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 5, 0.1, -0.1, 0, 0, 4326),
                      '8BUI'::text, 7, NULL) AS rast
), inputs AS (
    SELECT rast, ST_PixelAsPolygon(rast, 1, 1) AS p, ST_PixelAsCentroid(rast, 5, 4) AS c
    FROM source
)
SELECT '#4009-mixed-centroid',
       ST_Count(ST_Clip(rast, ARRAY[p], NULL)), ST_Count(ST_Clip(rast, ARRAY[c], NULL)),
       ST_Count(ST_Clip(rast, ARRAY[p, c], NULL)), ST_Count(ST_Clip(rast, ARRAY[c, p], 99)),
       ST_Value(ST_Clip(rast, ARRAY[p, c], 99), 1, 5, 4)
FROM inputs;

-- A mixed array's geometry envelope can end inside the rightmost column.
WITH inputs AS (
    SELECT ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 5, 1), '8BUI'::text, 7, NULL) AS rast,
           ST_MakeEnvelope(0, 4, 1, 5) AS p,
           'LINESTRING(4.1 1.5,4.1 3.5)'::geometry AS l,
           ST_Point(2.1, 0.1) AS c
)
SELECT '#4009-mixed-line', ST_Count(ST_Clip(rast, ARRAY[p], NULL)),
       ST_Count(ST_Clip(rast, ARRAY[l], NULL)), ST_Count(ST_Clip(rast, ARRAY[c], NULL)),
       ST_Count(ST_Clip(rast, ARRAY[p, l, c], NULL)),
       ST_DumpValues(ST_Clip(rast, ARRAY[c, l, p], 99), 1)
FROM inputs;

-- An array clip retains a nonempty raster's grid even when there are no bands.
WITH source AS (
    SELECT ST_MakeEmptyRaster(5, 4, 101, 103, 0.75, -0.75, 0.2, 0.3, 4326) AS rast
)
SELECT '#4009-bandless', ST_IsEmpty(rast),
       ST_MetaData(ST_Clip(rast, ARRAY[ST_ConvexHull(rast)], 99)) IS NOT DISTINCT FROM ST_MetaData(rast),
       ST_MetaData(ST_Clip(rast, ARRAY[]::geometry[], 99)) IS NOT DISTINCT FROM ST_MetaData(rast),
       ST_IsEmpty(ST_Clip(rast, ST_ConvexHull(rast), 99))
FROM source;

DO $$
DECLARE message text;
BEGIN
    PERFORM ST_Clip(
        ST_MakeEmptyRaster(5, 4, 101, 103, 0.75, -0.75, 0.2, 0.3, 4326),
        ARRAY[ST_Point(101, 102, 3857)], NULL::double precision);
    RAISE EXCEPTION 'expected SRID mismatch on a bandless raster';
EXCEPTION WHEN OTHERS THEN
    GET STACKED DIAGNOSTICS message = MESSAGE_TEXT;
    IF position('same SRID' in message) = 0 THEN RAISE; END IF;
END $$;

-- Polygon-only contact at the edge or corner is not a line or point to burn.
-- Explicit lower-dimensional shapes sharing those boundaries still select cells.
WITH source AS (
    SELECT ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 5, 1, -1, 0, 0, 4326),
                      '8BUI'::text, 7, NULL) AS rast
), inputs AS (
    SELECT rast, ST_PixelAsPolygon(rast, 3, 3) AS inside,
           ST_MakeEnvelope(-5, 0, 0, 5, 4326) AS left_edge,
           ST_MakeEnvelope(0, 5, 5, 10, 4326) AS top_edge,
           ST_MakeEnvelope(-5, 5, 0, 10, 4326) AS corner,
           ST_GeomFromText('LINESTRING(0 1.5,0 3.5)', 4326) AS line,
           ST_Point(0, 5, 4326) AS point
    FROM source
)
SELECT '#4009-adjacent', ST_Count(ST_Clip(rast, ARRAY[left_edge, top_edge, corner], NULL)),
       ST_Count(ST_Clip(rast, ARRAY[inside, left_edge], 99)),
       ST_Count(ST_Clip(rast, ARRAY[top_edge, inside, corner], NULL)),
       ST_Count(ST_Clip(rast, ARRAY[left_edge, line, inside], 99)),
       ST_Count(ST_Clip(rast, ARRAY[ST_Collect(corner, point), inside], NULL))
FROM inputs;

-- A contained or crossing line must not change the other line's burned cells.
WITH source AS (
    SELECT ST_AddBand(ST_MakeEmptyRaster(9, 9, 0, 9, 1, -1, 0, 0, 4326),
                      '8BUI'::text, 7, NULL) AS rast,
           ST_GeomFromText('LINESTRING(0.5 2.5,8.5 8.5)', 4326) AS a
), cases(label, b) AS (
    VALUES ('contained', ST_GeomFromText('LINESTRING(0.5 2.5,3.875 5.03125)', 4326)),
           ('crossing', ST_GeomFromText('LINESTRING(3.875 8.5,3.875 0.5)', 4326))
), clipped AS MATERIALIZED (
    SELECT label, ST_Clip(rast, ARRAY[a], 99) AS solo_a,
           ST_Clip(rast, ARRAY[b], 99) AS solo_b,
           ST_Clip(rast, ARRAY[a, b], 99) AS combined,
           ST_Clip(rast, ARRAY[b, a], NULL) AS reversed,
           ST_Clip(rast, ARRAY[ST_Collect(a, b)], 99) AS multi
    FROM source CROSS JOIN cases
)
SELECT '#4009-line-mask', label,
       min(ST_Value(solo_a, 5, 4)), min(ST_Value(combined, 5, 4)), min(ST_Value(reversed, 5, 4)),
       bool_and((ST_Value(combined, x, y) IS NOT NULL) =
                (ST_Value(solo_a, x, y) IS NOT NULL OR ST_Value(solo_b, x, y) IS NOT NULL)),
       bool_and((ST_Value(combined, x, y) IS NOT NULL) = (ST_Value(reversed, x, y) IS NOT NULL)),
       bool_and((ST_Value(combined, x, y) IS NOT NULL) = (ST_Value(multi, x, y) IS NOT NULL))
FROM clipped CROSS JOIN generate_series(1, 9) x CROSS JOIN generate_series(1, 9) y
GROUP BY label ORDER BY label;

-- Clipping a line's coordinates to the hull changes the GDAL line phase.
WITH source AS (
    SELECT ST_AddBand(ST_MakeEmptyRaster(9, 9, 0, 9, 1), '8BUI'::text, 7, NULL) AS rast,
           'LINESTRING(-0.5 -0.5,9.5 9.5)'::geometry AS diagonal,
           'LINESTRING(0.5 8.5,2.5 8.5)'::geometry AS other,
           'LINESTRING(-10000000000.5 -10000000000.5,10000000000.5 10000000000.5)'::geometry AS distant
), clipped AS MATERIALIZED (
    SELECT ST_Clip(rast, ARRAY[diagonal, other], 99) AS a,
           ST_Clip(rast, ARRAY[other, ST_Reverse(diagonal)], NULL) AS b,
           ST_Clip(rast, ARRAY[ST_Collect(diagonal, other)], 99) AS c,
           ST_Clip(rast, ARRAY[distant, other], 99) AS d
    FROM source
)
SELECT '#4009-diagonal-mask', ST_Count(a),
       (SELECT count(*) FROM generate_series(1, 9) x WHERE ST_Value(a, x, 10 - x) = 7),
       ST_DumpValues(a, 1) = ST_DumpValues(b, 1),
       ST_DumpValues(a, 1) = ST_DumpValues(c, 1),
       ST_DumpValues(a, 1) = ST_DumpValues(d, 1)
FROM clipped;

-- A mask on the source grid has zero offset even when inverse-transforming
-- the raster origin leaves a negative floating-point residual.
WITH source(label, rast) AS (
    VALUES ('fine', ST_MakeEmptyRaster(5, 5, -122.4, 37.8, 9e-8, -9e-8, 0, 0, 4326)),
           ('projected', ST_MakeEmptyRaster(5, 5, 1e7, 1e7, 0.006, -0.006, 0, 0, 3857))
), inputs AS (
    SELECT label, ST_AddBand(rast, '8BUI'::text, 7, NULL) AS rast,
           ST_ConvexHull(rast) AS hull,
           ST_PixelAsCentroid(rast, 3, 3) AS a,
           ST_PixelAsCentroid(rast, 5, 4) AS b,
           ST_Translate(ST_ConvexHull(rast), 1, 1) AS outside
    FROM source
), clips AS MATERIALIZED (
    SELECT label, rast, ST_Clip(rast, ARRAY[hull], NULL) AS fullclip,
           ST_Clip(rast, ARRAY[a, b], 99) AS points,
           ST_Clip(rast, ARRAY[outside], NULL) AS emptyclip
    FROM inputs
)
SELECT '#4009-array-mask-offset', label, ST_Count(fullclip), ST_BandNoDataValue(fullclip) IS NULL,
       ST_Count(points), ST_Value(points, 3, 3), ST_Value(points, 5, 4),
       ST_Count(emptyclip), ST_MetaData(emptyclip) = ST_MetaData(rast)
FROM clips ORDER BY label;

-- Test the true footprint before rounding. A disjoint first segment can
-- reach the corner in pixel space even when a later segment enters the raster.
WITH source AS (
    SELECT ST_AddBand(ST_MakeEmptyRaster(9, 9, 0, 9, 1), '8BUI'::text, 7, NULL) AS rast,
           'LINESTRING(-0.99 8.99,4.99 10.99)'::geometry AS outside,
           'LINESTRING(-0.99 8.99,4.99 10.99,4.99 4.5)'::geometry AS extended,
           'LINESTRING(4.99 10.99,4.99 4.5)'::geometry AS vertical
), clipped AS MATERIALIZED (
    SELECT rast, outside, ST_Clip(rast, ARRAY[outside], 99) AS solo,
           ST_Clip(rast, ARRAY[outside, ST_PixelAsPolygon(rast, 5, 5)], 99) AS mixed,
           ST_Clip(rast, ARRAY[ST_PixelAsPolygon(rast, 5, 5), outside], NULL) AS reversed,
           ST_Clip(rast, ARRAY[extended], 99) AS joined,
           ST_Clip(rast, ARRAY[vertical], 99) AS part
    FROM source
)
SELECT '#4009-disjoint-line-segment', ST_Disjoint(ST_ConvexHull(rast), outside),
       ST_Count(solo), ST_Count(mixed), ST_Value(mixed, 1, 1) IS NULL,
       ST_DumpValues(mixed, 1) = ST_DumpValues(reversed, 1),
       ST_Count(joined), ST_DumpValues(joined, 1) = ST_DumpValues(part, 1)
FROM clipped;

-- Overlay can round a strict edge past a pixel center. Burn each polygon's
-- original edges even when another polygon overlaps it or the raster cuts it.
WITH shapes AS (
    SELECT k,
           ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(4, 2, 0, 41.125, 1, 1, 0, 0), '8BUI'::text, 0, 0),
                        1, 1, 1, ARRAY[[11,12,13,14],[21,22,23,24]]::float8[]) AS rast,
           ST_MakePolygon(ST_MakeLine(ARRAY[
               ST_Point(0.0625, 41.25), ST_Point(0.0625, 41.59765625 - e),
               ST_Point(0.875, 41.6484375 + e), ST_Point(0.875, 41.25), ST_Point(0.0625, 41.25)])) AS a,
           ST_MakeEnvelope(0.03125, 41.375, 0.25, 42) AS b,
           ST_MakePolygon(ST_MakeLine(ARRAY[
               ST_Point(-1, 41.25), ST_Point(-1, 41.53125 + e),
               ST_Point(2.125, 41.7265625 - e), ST_Point(2.125, 41.25), ST_Point(-1, 41.25)])) AS c
    FROM (VALUES (-1), (1)) s(k) CROSS JOIN LATERAL (SELECT k::float8 / 140737488355328 AS e) d
), inputs AS (
    SELECT k, rast, label, geoms, reversed
    FROM shapes CROSS JOIN LATERAL (VALUES
        ('overlap', ARRAY[a,b], ARRAY[ST_Reverse(b),ST_Reverse(a)]),
        ('window', ARRAY[c], ARRAY[ST_Reverse(c)])) v(label, geoms, reversed)
), masks AS (
    SELECT k, label, rast, geoms, ST_Clip(rast, geoms, 0) AS clip, ST_Clip(rast, reversed, 0) AS rev
    FROM inputs
), tiled AS (
    SELECT k, label, bool_and(ST_Value(ST_Clip(tile, geoms, 0), x, 1) IS NOT DISTINCT FROM
                              ST_Value(clip, x + ST_UpperLeftX(tile)::int, 1 + (ST_UpperLeftY(tile) - 41.125)::int)) AS same
    FROM masks CROSS JOIN LATERAL ST_Tile(rast, 2, 1) tile CROSS JOIN generate_series(1, 2) x
    GROUP BY k, label
)
SELECT '#4009-polygon-overlay', label, k, ST_Value(clip, 1, 1),
       ST_DumpValues(clip, 1) = ST_DumpValues(rev, 1), same
FROM masks JOIN tiled USING (k, label) ORDER BY label, k;

-- Splitting a polygon along exact center ties must not leave seams.
-- A hole only affects its own polygon and may be filled by another member.
WITH rasters AS (
    SELECT name, ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, y, 1, sy, 0, 0), '8BUI'::text, 7, 0) AS r
    FROM (VALUES ('north', 3, -1), ('south', 0, 1)) s(name, y, sy)
), shapes AS (
    SELECT name, r, ST_MakeEnvelope(-1, -1, 4, 4) AS whole,
           'POLYGON((-1 -1,-1 4,4 4,4 -1,-1 -1),(0.75 0.75,2.25 0.75,2.25 2.25,0.75 2.25,0.75 0.75))'::geometry AS donut
    FROM rasters
)
SELECT '#4009-polygon-seams', name,
       ST_Count(ST_Clip(r, ARRAY[ST_MakeEnvelope(-1, -1, 1.5, 4), ST_MakeEnvelope(1.5, -1, 4, 4)], 0)),
       ST_Count(ST_Clip(r, ARRAY[ST_MakeEnvelope(-1, -1, 4, 1.5), ST_MakeEnvelope(-1, 1.5, 4, 4)], 0)),
       ST_Count(ST_Clip(r, ARRAY['TRIANGLE((-1 -1,4 -1,4 4,-1 -1))'::geometry,
                                'TRIANGLE((-1 -1,4 4,-1 4,-1 -1))'::geometry], 0)),
       ST_Count(ST_Clip(r, ARRAY[donut], 0)),
       ST_Count(ST_Clip(r, ARRAY[donut, ST_MakeEnvelope(0.75, 0.75, 2.25, 2.25)], 0)),
       ST_Count(ST_Clip(r, ARRAY[whole], 0))
FROM shapes ORDER BY name;

-- Multi-thousand-edge polygon crossing a tall raster stays fast and exact.
WITH poly AS (
	SELECT ST_MakePolygon(ST_MakeLine(
		ARRAY[ST_Point(5, 5001)] ||
		ARRAY(SELECT CASE WHEN i % 2 = 0
			THEN ST_Point(10 + i * 0.04, 5001)
			ELSE ST_Point(10 + i * 0.04, -1) END
		      FROM generate_series(1, 2000) i) ||
		ARRAY[ST_Point(94.5, 5001), ST_Point(94.5, -1), ST_Point(5, -1), ST_Point(5, 5001)]
	)) AS geom
), rast AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(100, 5000, 0, 5000, 1, -1, 0, 0, 0),
			  1, '8BUI', 7, 0) AS r
), clipped AS MATERIALIZED (
	SELECT ST_Clip(r, ARRAY[geom], 0) AS c FROM poly, rast
)
SELECT 'many-edge-scanline',
	ST_Count(c) > 200000,
	ST_Value(c, 5, 2500) IS NULL,
	ST_Value(c, 6, 2500) = 7,
	ST_Value(c, 94, 2500) = 7,
	ST_Value(c, 95, 2500) = 7,
	ST_Value(c, 96, 2500) IS NULL
FROM clipped;

-- A full-cover shortcut must validate, select, and reorder bands without rasterizing.
WITH r AS (
  SELECT ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2,2,0,0,1,-1,0,0,0),
    1,'8BUI',11,0),2,'8BUI',22,0) AS rast
), c AS (
  SELECT ST_Clip(rast,2,ST_Envelope(rast)) AS single_band,
    ST_Clip(rast,ARRAY[2,1],ST_Envelope(rast),NULL::float8[]) AS reversed,
    ST_Clip(rast,ARRAY[NULL::int,2],ST_Envelope(rast),NULL::float8[]) AS skip_null,
    ST_Clip(rast,ARRAY[]::int[],ST_Envelope(rast),NULL::float8[]) AS empty_bands,
    ST_Clip(rast,ARRAY[NULL::int],ST_Envelope(rast),NULL::float8[]) AS null_bands,
    ST_Clip(rast,99,ST_Envelope(rast)) AS missing_band,
    ST_Clip(rast,ARRAY[1,0],ST_Envelope(rast),NULL::float8[]) AS zero_band
  FROM r
)
SELECT 'clip-full-bands',
  ST_NumBands(single_band), ST_Value(single_band,1,1),
  ST_Value(reversed,1,1,1), ST_Value(reversed,2,1,1),
  ST_NumBands(skip_null), ST_Value(skip_null,1,1),
  ST_NumBands(empty_bands), ST_Width(empty_bands), ST_Height(empty_bands),
  ST_NumBands(null_bands),
  missing_band IS NULL, zero_band IS NULL
FROM c;

WITH e AS (SELECT ST_MakeEmptyRaster(2,2,0,0,1,-1,0,0,0) AS rast)
SELECT 'clip-full-0band', ST_IsEmpty(ST_Clip(rast,1,ST_Envelope(rast))) FROM e;

WITH e AS (SELECT ST_AddBand(ST_MakeEmptyRaster(0,5,0,0,1),'1BB'::text,1,NULL) AS rast),
  c AS (SELECT ST_Clip(rast,2,ST_MakeEnvelope(-1,-6,1,1,0)) AS clipped FROM e)
SELECT 'clip-full-0dim', ST_Width(clipped), ST_Height(clipped), ST_NumBands(clipped) FROM c;

DO $$
DECLARE
  r raster := ST_AddBand(ST_MakeEmptyRaster(1,1,0,0,1,-1,0,0,0),1,'8BUI',1,0);
BEGIN
  PERFORM ST_Clip(r, array_fill(1, ARRAY[65536]), ST_Envelope(r), NULL::float8[]);
  RAISE EXCEPTION 'expected band count limit error';
EXCEPTION WHEN raise_exception THEN
  IF SQLERRM <> 'ST_Clip: Cannot select more than 65535 bands' THEN
    RAISE;
  END IF;
END;
$$;

WITH r AS (
  SELECT ST_AddBand(ST_MakeEmptyRaster(2,2,-122.4,37.8,9e-8,-9e-8,0,0,4326),1,'8BUI',7,0) AS fine,
    ST_AddBand(ST_MakeEmptyRaster(2,2,0,0,0,0,1,1,0),1,'8BUI',8,0) AS rotated,
    '0100000100000000000000F03F000000000000F0BF00000000000000000000000000000000000000000000000000000000000000000000000001000100090000007C'::raster AS inf16,
    '0100000100000000000000F03F000000000000F0BF000000000000000000000000000000000000000000000000000000000000000000000000010001000A00000000000080FF'::raster AS inf32,
    '0100000100000000000000F03F000000000000F0BF000000000000000000000000000000000000000000000000000000000000000000000000010001008400002F6E6F6E6578697374656E742F636C69702E74696600'::raster AS outdb
)
SELECT 'clip-full-preserve',
  ST_Value(ST_Clip(fine,1,ST_Envelope(fine)),1,1),
  ST_Value(ST_Clip(rotated,1,ST_Envelope(rotated)),1,1),
  ST_Value(ST_Clip(inf16,1,ST_Envelope(inf16)),1,1),
  ST_Value(ST_Clip(inf32,1,ST_Envelope(inf32)),1,1),
  (ST_BandMetaData(ST_Clip(outdb,1,ST_Envelope(outdb)),1)).isoutdb
FROM r;

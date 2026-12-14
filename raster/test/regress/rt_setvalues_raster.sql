SET client_min_messages TO warning;

WITH dst AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(4, 4, 0, 0, 1, -1, 0, 0, 0),
		1, '8BUI', 1, 0
	) AS rast
), src AS (
	SELECT ST_SetValues(
		ST_AddBand(
			ST_MakeEmptyRaster(2, 2, 1, -1, 1, -1, 0, 0, 0),
			1, '8BUI', 0, 0
		),
		1, 1, 1,
		ARRAY[[10, 20], [30, 40]]::double precision[][]
	) AS rast
)
SELECT 'copy_aligned',
	ST_DumpValues(ST_SetValues(dst.rast, 1, 1, 1, 4, 4, src.rast, 1, false, false), 1, false)
FROM dst, src;

WITH dst AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(4, 4, 0, 0, 1, -1, 0, 0, 0),
		1, '8BUI', 1, 0
	) AS rast
), src AS (
	SELECT ST_SetValues(
		ST_AddBand(
			ST_MakeEmptyRaster(2, 2, 1, -1, 1, -1, 0, 0, 0),
			1, '8BUI', 0, 0
		),
		1, 1, 1,
		ARRAY[[10, 0], [30, 40]]::double precision[][]
	) AS rast
)
SELECT 'skip_source_nodata',
	ST_DumpValues(ST_SetValues(dst.rast, 1, 1, 1, 4, 4, src.rast, 1, false, true), 1, false)
FROM dst, src;

WITH dst AS (
	SELECT ST_SetValue(
		ST_AddBand(
			ST_MakeEmptyRaster(4, 4, 0, 0, 1, -1, 0, 0, 0),
			1, '8BUI', 1, 0
		),
		1, 2, 2, 0
	) AS rast
), src AS (
	SELECT ST_SetValues(
		ST_AddBand(
			ST_MakeEmptyRaster(2, 2, 1, -1, 1, -1, 0, 0, 0),
			1, '8BUI', 0, 0
		),
		1, 1, 1,
		ARRAY[[10, 20], [30, 40]]::double precision[][]
	) AS rast
)
SELECT 'keep_dest_nodata',
	ST_DumpValues(ST_SetValues(dst.rast, 1, 1, 1, 4, 4, src.rast, 1, true, false), 1, false)
FROM dst, src;

WITH dst AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0),
		1, '8BUI', 1, 0
	) AS rast
), src AS (
	SELECT ST_SetValues(
		ST_AddBand(
			ST_MakeEmptyRaster(1, 1, 1, -1, 1, -1, 0, 0, 0),
			1, '8BUI', 0, 0
		),
		1, 1, 1,
		ARRAY[[99]]::double precision[][]
	) AS rast
)
SELECT 'first_band_wrapper',
	ST_DumpValues(ST_SetValues(dst.rast, 1, 1, 3, 3, src.rast, 1, false, false), 1, false)
FROM dst, src;

WITH r AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0),
		1, '8BUI', 1, 0
	) AS rast
)
SELECT 'null_scalar_fill',
	ST_DumpValues(ST_SetValues(rast, 1, 1, 1, 2, 2, NULL), 1, false)
FROM r;

WITH r AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0),
		1, '8BUI', 1, 0
	) AS rast
)
SELECT 'null_scalar_fill_first_band',
	ST_DumpValues(ST_SetValues(rast, 1, 1, 2, 2, NULL), 1, false)
FROM r;

WITH dst AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(4, 4, 0, 0, 1, -1, 0, 0, 0),
		1, '8BUI', 1, 0
	) AS rast
), src AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(2, 2, 1, -1, 1, -1, 0, 0, 0),
		1, '8BUI', 255, 255
	) AS rast
)
SELECT 'all_nodata_source_copy_raw',
	ST_DumpValues(ST_SetValues(dst.rast, 1, 1, 1, 4, 4, src.rast, 1, false, false), 1, false)
FROM dst, src;

WITH dst AS (
	SELECT ST_SetValue(
		ST_AddBand(
			ST_MakeEmptyRaster(4, 4, 0, 0, 1, -1, 0, 0, 0),
			1, '8BUI', 1, 0
		),
		1, 2, 2, 0
	) AS rast
), src AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(2, 2, 1, -1, 1, -1, 0, 0, 0),
		1, '8BUI', 255, 255
	) AS rast
)
SELECT 'all_nodata_source_keep_dest_nodata',
	ST_DumpValues(ST_SetValues(dst.rast, 1, 1, 1, 4, 4, src.rast, 1, true, false), 1, false)
FROM dst, src;

WITH dst AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(4, 4, 0, 0, 1, -1, 0, 0, 0),
		1, '8BUI', 1, 0
	) AS rast
), src AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(2, 2, 1, -1, 1, -1, 0, 0, 0),
		1, '8BUI', 255, 255
	) AS rast
)
SELECT 'all_nodata_source_skip',
	ST_DumpValues(ST_SetValues(dst.rast, 1, 1, 1, 4, 4, src.rast, 1, false, true), 1, false)
FROM dst, src;

WITH dst AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(4, 4, 0, 0, 1, -1, 0, 0, 0),
		1, '8BUI', 1, 0
	) AS rast
), src AS (
	SELECT ST_SetValues(
		ST_AddBand(
			ST_MakeEmptyRaster(2, 2, 1, -1, 1, -1, 0, 0, 0),
			1, '8BUI', 255, 255
		),
		1, 1, 1,
		ARRAY[[10, 255], [255, 255]]::double precision[][]
	) AS rast
)
SELECT 'mixed_source_nodata_copy_raw',
	ST_DumpValues(ST_SetValues(dst.rast, 1, 1, 1, 4, 4, src.rast, 1, false, false), 1, false)
FROM dst, src;

WITH dst AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0),
		1, '8BUI', 1, 0
	) AS rast
), src AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(2, 2, 5, -5, 1, -1, 0, 0, 0),
		1, '8BUI', 9, 0
	) AS rast
)
SELECT 'non_overlapping',
	ST_DumpValues(ST_SetValues(dst.rast, 1, 1, 1, 2, 2, src.rast, 1, false, false), 1, false)
FROM dst, src;

WITH dst AS (
	SELECT ST_AddBand(
		ST_AddBand(
			ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0),
			1, '8BUI', 1, 0
		),
		2, '8BUI', 2, 0
	) AS rast
), src AS (
	SELECT ST_AddBand(
		ST_AddBand(
			ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0),
			1, '8BUI', 11, 0
		),
		2, '8BUI', 22, 0
	) AS rast
), updated AS (
	SELECT ST_SetValues(dst.rast, 2, 1, 1, 2, 2, src.rast, 2, false, false) AS rast
	FROM dst, src
)
SELECT 'multiband_copy',
	ST_DumpValues(rast, 1, false),
	ST_DumpValues(rast, 2, false)
FROM updated;

WITH dst AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0),
		1, '8BUI', 1, 0
	) AS rast
), src AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0),
		1, '8BUI', 7, NULL
	) AS rast
)
SELECT 'keepsourcenodata_no_src_nodata',
	ST_DumpValues(ST_SetValues(dst.rast, 1, 1, 1, 2, 2, src.rast, 1, false, true), 1, false)
FROM dst, src;

WITH r AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0),
		1, '8BUI', 1, 0
	) AS rast
)
SELECT 'null_and_empty_inputs',
	ST_SetValues(NULL::raster, 1, 1, 1, 2, 2, r.rast, 1, false, false) IS NULL,
	ST_DumpValues(ST_SetValues(r.rast, 1, 1, 1, 2, 2, NULL::raster, 1, false, false), 1, false),
	ST_DumpValues(ST_SetValues(r.rast, 1, 1, 1, 2, 2, ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, false, false), 1, false),
	ST_DumpValues(ST_SetValues(r.rast, 2, 1, 1, 2, 2, r.rast, 1, false, false), 1, false),
	ST_DumpValues(ST_SetValues(r.rast, 1, 1, 1, 2, 2, ST_MakeEmptyRaster(0, 0, 0, 0, 1, -1, 0, 0, 0), 1, false, false), 1, false),
	ST_DumpValues(ST_SetValues(r.rast, 1, 1, 1, 2, 2, r.rast, 99, false, false), 1, false),
	ST_DumpValues(ST_SetValues(r.rast, 1, 1, 1, 2, 2, r.rast, 0, false, false), 1, false)
FROM r;

WITH dst AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0),
		1, '8BUI', 1, 0
	) AS rast
), src AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0),
		1, '8BUI', 42, 0
	) AS rast
)
SELECT 'null_nodata_flags',
	ST_DumpValues(ST_SetValues(dst.rast, 1, 1, 1, 2, 2, src.rast, 1, NULL, NULL), 1, false)
FROM dst, src;

WITH dst AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(4, 4, 0, 0, 1, -1, 0, 0, 0),
		1, '8BUI', 1, 0
	) AS rast
), src AS (
	SELECT ST_SetValues(
		ST_AddBand(
			ST_MakeEmptyRaster(2, 2, 1, -1, 1, -1, 0, 0, 0),
			1, '8BUI', 0, 0
		),
		1, 1, 1,
		ARRAY[[10, 20], [30, 40]]::double precision[][]
	) AS rast
)
SELECT 'large_window_clamp',
	ST_DumpValues(ST_SetValues(dst.rast, 1, 1, 1, 2147483647, 2147483647, src.rast, 1, false, false), 1, false),
	ST_DumpValues(ST_SetValues(dst.rast, 1, -2147483648, -2147483648, 1, 1, src.rast, 1, false, false), 1, false),
	ST_DumpValues(ST_SetValues(dst.rast, 1, 2147483647, 2147483647, 2147483647, 2147483647, src.rast, 1, false, false), 1, false)
FROM dst, src;

WITH dst AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(3, 3, 0, 0, 1, -1, 0, 0, 0),
		1, '8BUI', 1, 0
	) AS rast
), src AS (
	SELECT ST_SetValues(
		ST_AddBand(
			ST_MakeEmptyRaster(3, 2, -1, 1, 1, -1, 0, 0, 0),
			1, '8BUI', 0, 0
		),
		1, 1, 1,
		ARRAY[[11, 12, 13], [21, 22, 23]]::double precision[][]
	) AS rast
)
SELECT 'nonsquare_overhang_neg_window',
	ST_DumpValues(ST_SetValues(dst.rast, 1, -1, -1, 4, 3, src.rast, 1, false, false), 1, false)
FROM dst, src;

WITH dst AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(4, 4, 0, 0, 1, -1, 0, 0, 0),
		1, '8BUI', 1, 0
	) AS rast
), src AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(3, 2, 1, -1, 1, -1, 0, 0, 0),
		1, '8BUI', 255, 255
	) AS rast
)
SELECT 'nonsquare_all_nodata_raw',
	ST_DumpValues(ST_SetValues(dst.rast, 1, 1, 1, 4, 4, src.rast, 1, false, false), 1, false)
FROM dst, src;

WITH dst AS (
	SELECT ST_AddBand(
		ST_AddBand(
			ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0),
			1, '8BUI', 1, 0
		),
		2, '8BUI', 2, 0
	) AS rast
), src AS (
	SELECT ST_AddBand(
		ST_AddBand(
			ST_AddBand(
				ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0),
				1, '8BUI', 11, 0
			),
			2, '8BUI', 22, 0
		),
		3, '8BUI', 33, 0
	) AS rast
), updated AS (
	SELECT ST_SetValues(dst.rast, 2, 1, 1, 2, 2, src.rast, 3, false, false) AS rast
	FROM dst, src
)
SELECT 'multiband_diff_bands',
	ST_DumpValues(rast, 1, false),
	ST_DumpValues(rast, 2, false)
FROM updated;

PREPARE _test_prep_scalar_null_1 (raster) AS
	SELECT 'prep_scalar_null_1', ST_DumpValues(ST_SetValues($1, 1, 1, 1, 2, 2, NULL), 1, false);
EXECUTE _test_prep_scalar_null_1(
	ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0)
);

PREPARE _test_prep_scalar_null_2 (raster) AS
	SELECT 'prep_scalar_null_2', ST_DumpValues(ST_SetValues($1, 1, 1, 2, 2, NULL), 1, false);
EXECUTE _test_prep_scalar_null_2(
	ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0)
);

PREPARE _test_prep_copy_9 AS
	SELECT 'prep_copy_9', ST_DumpValues(ST_SetValues($1, $2, $3, $4, $5, $6, $7, $8, $9), 1, false);
EXECUTE _test_prep_copy_9(
	ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0),
	1, 1, 2, 2,
	ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 77, 0),
	1, false, false
);

PREPARE _test_prep_copy_10 AS
	SELECT 'prep_copy_10', ST_DumpValues(ST_SetValues($1, $2, $3, $4, $5, $6, $7, $8, $9, $10), 1, false);
EXECUTE _test_prep_copy_10(
	ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0),
	1, 1, 1, 2, 2,
	ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 88, 0),
	1, false, false
);

DEALLOCATE _test_prep_scalar_null_1;
DEALLOCATE _test_prep_scalar_null_2;
DEALLOCATE _test_prep_copy_9;
DEALLOCATE _test_prep_copy_10;

CREATE OR REPLACE FUNCTION _test_setvalues_raster_error(
	rast1 raster, rast2 raster,
	x integer DEFAULT 1, y integer DEFAULT 1,
	width integer DEFAULT 2, height integer DEFAULT 2
)
RETURNS text AS $$
BEGIN
	PERFORM ST_SetValues(rast1, 1, x, y, width, height, rast2, 1, false, false);
	RETURN 'no error';
EXCEPTION WHEN OTHERS THEN
	RETURN SQLERRM;
END;
$$ LANGUAGE plpgsql;

WITH dst AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0),
		1, '8BUI', 1, 0
	) AS rast
), src AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 4326),
		1, '8BUI', 1, 0
	) AS rast
)
SELECT 'srid_mismatch', _test_setvalues_raster_error(dst.rast, src.rast)
FROM dst, src;

WITH dst AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0),
		1, '8BUI', 1, 0
	) AS rast
), src AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(2, 2, 0.5, -0.5, 1, -1, 0, 0, 0),
		1, '8BUI', 1, 0
	) AS rast
)
SELECT 'alignment_mismatch', _test_setvalues_raster_error(dst.rast, src.rast)
FROM dst, src;

WITH dst AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0),
		1, '8BUI', 1, 0
	) AS rast
), src AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(2, 2, 0, 0, 1, 1, 0, 0, 0),
		1, '8BUI', 1, 0
	) AS rast
)
SELECT 'scale_sign_mismatch_y', _test_setvalues_raster_error(dst.rast, src.rast)
FROM dst, src;

WITH dst AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0),
		1, '8BUI', 1, 0
	) AS rast
), src AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(2, 2, 0, 0, -1, -1, 0, 0, 0),
		1, '8BUI', 1, 0
	) AS rast
)
SELECT 'scale_sign_mismatch_x', _test_setvalues_raster_error(dst.rast, src.rast)
FROM dst, src;

WITH r AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0),
		1, '8BUI', 1, 0
	) AS rast
)
SELECT 'invalid_window_errors',
	_test_setvalues_raster_error(r.rast, r.rast, 1, 1, 0, 2),
	_test_setvalues_raster_error(r.rast, r.rast, 1, 1, 2, -1),
	_test_setvalues_raster_error(r.rast, r.rast, NULL, 1, 2, 2),
	_test_setvalues_raster_error(r.rast, r.rast, 1, NULL, 2, 2)
FROM r;

CREATE FUNCTION pg_temp.test_setvalues_copy(dst raster, src raster, width integer, height integer, explicit_band boolean)
RETURNS text LANGUAGE plpgsql AS $$
BEGIN
	RETURN ST_DumpValues(CASE WHEN explicit_band
		THEN ST_SetValues(dst, 1, 1, 1, width, height, src, 1, false, false)
		ELSE ST_SetValues(dst, 1, 1, width, height, src, 1, false, false) END, 1, false)::text;
EXCEPTION WHEN OTHERS THEN
	RETURN SQLERRM;
END
$$;

WITH fixtures(label, skewx, skewy, source_scale, source_skewx, dx, dy) AS (
	VALUES
		('fine_scale_mismatch', 0, 0, 2e-7, 0, 0, 0),
		('fine_half_cell_shift', 0, 0, 1e-7, 0, 5e-8, 0),
		('fine_rounded_origin_shift', 0, 0, 1e-7, 0, 1e-7, -1e-7),
		('fine_skew_rounded_origin_shift', 2e-8, -3e-8, 1e-7, 2e-8, 1.2e-7, -1.3e-7),
		('fine_skew_basis_mismatch', 2e-8, -3e-8, 1e-7, 3e-8, 0, 0),
		('fine_skew_half_cell_shift', 2e-8, -3e-8, 1e-7, 2e-8, 5e-8, -1.5e-8)
), bands AS (
	SELECT label,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 8, 48, 1e-7, -1e-7, skewx, skewy, 4326), 1, '8BUI', 1, 0) AS dst,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 8 + dx, 48 + dy, source_scale, -1e-7, source_skewx, skewy, 4326),
			1, '8BUI', 9, 0) AS src
	FROM fixtures
)
SELECT label, CASE WHEN label = 'fine_rounded_origin_shift'
	THEN pg_temp.test_setvalues_copy(dst, src, 2, 2, true)
	ELSE _test_setvalues_raster_error(dst, src) END
FROM bands
ORDER BY label;

-- Check exactly representable fractional shifts and the rounded corner of a fine grid.
WITH fixtures(label, origin, scale, offset_x, aligned) AS (
	VALUES
		('precise_quarter_negative', 16777216::float8, (2::float8)^(-25), -0.25, false),
		('precise_quarter_positive', 16777216, (2::float8)^(-25), 0.25, false),
		('precise_three_sixteenths', 127, (2::float8)^(-42), 0.1875, false),
		('precise_quarter_zero_origin', 0, (2::float8)^(-25), 0.25, false),
		('precise_integer_translation', 16777216, (2::float8)^(-25), 1, true),
		('rounded_integer_translation', 127, 1e-7::float8, 1, true)
), bands AS (
	SELECT label, aligned,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, origin, 0, scale, -scale, 0, 0, 0), 1, '8BUI', 1, 0) AS dst,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, origin + scale * offset_x, 0, scale, -scale, 0, 0, 0),
			1, '8BUI', 9, 0) AS src
	FROM fixtures
)
SELECT label,
	CASE WHEN aligned THEN ST_DumpValues(ST_SetValues(dst, 1, 1, 1, 2, 2, src, 1, false, false), 1, false)::text
		ELSE _test_setvalues_raster_error(dst, src)
	END
FROM bands
ORDER BY label;

WITH grids AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(2, 2, 8, 48, 1e-7, -1e-7, 2e-8, -3e-8, 4326),
		1, '8BUI', 1, 0) AS dst
), corners AS (
	SELECT dst, (ST_RasterToWorldCoord(dst, 2, 2)).* FROM grids
)
SELECT 'rounded_skew_translation',
	pg_temp.test_setvalues_copy(dst,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, longitude, latitude, 1e-7, -1e-7, 2e-8, -3e-8, 4326),
			1, '8BUI', 9, 0), 2, 2, true)
FROM corners;

-- At this skewed origin, rounding both terms separately moves the corner.
WITH bands AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(2, 2, 562949953421312, 0, 0.3125, -1, 0.0625, 0, 0),
			1, '8BUI', 1, 0) AS dst,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 562949953421312.375, -1, 0.3125, -1, 0.0625, 0, 0),
			1, '8BUI', 9, 0) AS aligned,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 562949953421312.25, -1, 0.3125, -1, 0.0625, 0, 0),
			1, '8BUI', 9, 0) AS shifted
)
SELECT 'precise_skew_origin',
	ST_DumpValues(ST_SetValues(dst, 1, 1, 1, 2, 2, aligned, 1, false, false), 1, false),
	_test_setvalues_raster_error(dst, shifted)
FROM bands;

-- A tile at a directly matching rounded parent corner can be copied.
WITH fixtures(label, x, y, scale, skew_x, skew_y, srid) AS (
	VALUES ('geog', 123::float8, 0::float8, 5e-8::float8, 1e-8::float8, 0::float8, 4326),
		('merc', 18000000, 0, 0.01, 0.002, 0, 3857),
		('merc_skew', 18000000, 10000000, 0.001, 0.0009410000000000001, -0.0009410000000000001, 3857)
), parents AS (
	SELECT label, ST_AddBand(ST_MakeEmptyRaster(2, 2, x, y, scale, -scale, skew_x, skew_y, srid),
		1, '8BUI', 1, 0) AS dst
	FROM fixtures
), tiles AS (
	SELECT label, dst, ST_SetValue(tile, 1, 1, 1, 9) AS src
	FROM parents
	CROSS JOIN LATERAL ST_Tile(dst, 1, 1) WITH ORDINALITY AS t(tile, i)
	WHERE i = 4
)
SELECT 'tile_into_parent_' || label,
	pg_temp.test_setvalues_copy(dst, src, 2, 2, true),
	pg_temp.test_setvalues_copy(dst, src, 2, 2, false)
FROM tiles
ORDER BY label;

-- Separately rounded sibling origins can lack a directly matching corner.
WITH fixtures(label, origin, scale, srid, dst_width, src_width) AS (
	VALUES ('geog', 123::float8, 5e-8::float8, 4326, 2, 3),
		('translated', -0.08, 0.1, 4326, 3, 4),
		('geog_fine', 123, 1e-9, 4326, 5, 6),
		('merc', 18000000, 0.01, 3857, 3, 4),
		('merc_fine', 18000000, 0.00025, 3857, 3, 4),
		('merc_finer', 18000000, 0.00005, 3857, 2, 3)
), parents AS (
	SELECT label, dst_width, src_width, ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(9, 1, origin, 0, scale, -scale, 0, 0, srid), 1, '8BUI', 1, 0),
		1, 1, 1, ARRAY[[1, 2, 3, 4, 5, 6, 7, 8, 9]]::float8[][]) AS parent
	FROM fixtures
), tiles AS (
	SELECT label, dst, ST_SetValue(tile, 1, 1, 1, 99) AS src
	FROM parents
	CROSS JOIN LATERAL ST_Tile(parent, dst_width, 1) WITH ORDINALITY AS d(dst, i)
	CROSS JOIN LATERAL ST_Tile(parent, src_width, 1) WITH ORDINALITY AS s(tile, j)
	WHERE i = 2 AND j = 2
)
SELECT 'tile_into_sibling_' || label,
	pg_temp.test_setvalues_copy(dst, src, 9, 1, true),
	pg_temp.test_setvalues_copy(dst, src, 9, 1, false)
FROM tiles
ORDER BY label;

-- The float spacing changes at a power of two. An exactly represented
-- shift can be a fraction of a pixel even when both origins are large.
WITH fixtures(label, origin, scale, skew, shift, srid) AS (
	VALUES
		('precise_tenth_axis', 562949953421312::float8, 1.25::float8, 0::float8, -0.125::float8, 0),
		('precise_tenth_skew', 562949953421312, 2.5, 0.5, -0.25, 0),
		('precise_tenth_merc', 16777216, 20 * (2::float8)^(-28), (2::float8)^(-26), -(2::float8)^(-27), 3857),
		('precise_offset_axis', 127, (2::float8)^(-42), 0, 17 * (2::float8)^(-46), 4326),
		('precise_offset_skew', 562949953421311, 2, 0.5, 2.125, 0)
), bands AS (
	SELECT label,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, origin, 0, scale, -scale, skew, 0, srid), 1, '8BUI', 1, 0) AS dst,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, origin + shift, 0, scale, -scale, skew, 0, srid),
			1, '8BUI', 9, 0) AS src
	FROM fixtures
)
SELECT label, _test_setvalues_raster_error(dst, src)
FROM bands
ORDER BY label;

-- Both contributions to X are exact at the destination corner.
WITH bands AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(3, 3, 562949953421312, 0, 4, -4, 1, 0, 0),
			1, '8BUI', 1, 0) AS dst,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 562949953421317.25, -4, 4, -4, 1, 0, 0),
			1, '8BUI', 9, 0) AS shifted
)
SELECT 'precise_diagonal_shift', _test_setvalues_raster_error(dst, shifted) FROM bands;

-- Both tile origins are opposite round-to-even midpoints. The exact same
-- separation at odd endpoints cannot result from this rounding.
WITH parent AS (
	SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(9, 1, 127, 0, 1e-7::real, -1e-7::real, 0, 0, 4326),
		1, '8BUI', 1, 0), 1, 1, 1, ARRAY[[1, 2, 3, 4, 5, 6, 7, 8, 9]]::float8[][]) AS rast
), tiles AS (
	SELECT dst, ST_SetValue(tile, 1, 1, 1, 99) AS src, (2::float8)^(-46) AS gap
	FROM parent
	CROSS JOIN LATERAL ST_Tile(rast, 3, 1) WITH ORDINALITY AS a(dst, i)
	CROSS JOIN LATERAL ST_Tile(rast, 5, 1) WITH ORDINALITY AS b(tile, j)
	WHERE i = 2 AND j = 2
), cases AS (
	SELECT label, d, s FROM tiles
	CROSS JOIN LATERAL (VALUES
		('tile', dst, src),
		('odd', ST_SetUpperLeft(dst, ST_UpperLeftX(dst) - gap, 0),
			ST_SetUpperLeft(src, ST_UpperLeftX(src) - gap, 0)),
		('outside', dst, ST_SetUpperLeft(src, ST_UpperLeftX(src) - gap, 0))
	) AS c(label, d, s)
)
SELECT 'fine_midpoint_' || label,
	pg_temp.test_setvalues_copy(d, s, 3, 1, true),
	pg_temp.test_setvalues_copy(d, s, 3, 1, false),
	pg_temp.test_setvalues_copy(s, ST_SetValue(d, 1, 3, 1, 88), 4, 1, true),
	pg_temp.test_setvalues_copy(s, ST_SetValue(d, 1, 3, 1, 88), 4, 1, false)
FROM cases ORDER BY label;

-- A rotated grid can round to opposite midpoints in both additions.
WITH grid AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(9, 9, 127, 45,
		1e-7::real, -1e-7::real, 1e-7::real, 1e-7::real, 4326),
		1, '8BUI', 1, 0) AS parent
), tiles AS (
	SELECT dst, ST_SetValue(tile, 1, 1, 1, 99) AS src
	FROM grid
	CROSS JOIN LATERAL ST_Tile(parent, 3, 3) WITH ORDINALITY AS a(dst, i)
	CROSS JOIN LATERAL ST_Tile(parent, 5, 5) WITH ORDINALITY AS b(tile, j)
	WHERE i = 5 AND j = 4
)
SELECT label,
	pg_temp.test_setvalues_copy(d, s, 3, 3, true),
	pg_temp.test_setvalues_copy(d, s, 3, 3, false),
	pg_temp.test_setvalues_copy(s, ST_SetValue(d, 1, 3, 3, 88), 4, 4, true),
	pg_temp.test_setvalues_copy(s, ST_SetValue(d, 1, 3, 3, 88), 4, 4, false)
FROM tiles
CROSS JOIN (VALUES ((2::float8)^(-46))) AS q(gap)
CROSS JOIN LATERAL (VALUES
	('double_midpoint', dst, src),
	('double_midpoint_outside', dst, ST_SetUpperLeft(src, ST_UpperLeftX(src) - gap, ST_UpperLeftY(src))),
	-- Keep the displacement at the midpoint bound but make the steps
	-- multiples of the endpoint gap so the two additions cannot tie.
	('double_midpoint_unreachable',
		ST_SetSkew(ST_SetScale(dst, ST_ScaleX(dst) + gap/2, ST_ScaleY(dst)), ST_SkewX(dst) - gap/2, ST_SkewY(dst)),
		ST_SetSkew(ST_SetScale(src, ST_ScaleX(src) + gap/2, ST_ScaleY(src)), ST_SkewX(src) - gap/2, ST_SkewY(src)))
) AS c(label, d, s)
ORDER BY label;

-- Negative tile row indices can move the first sum across a binade.
WITH grid AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(9, 5, 128, 45,
		2e-7::real, -2e-7::real, 2e-7::real, 2e-7::real, 4326),
		1, '8BUI', 1, 0) AS parent
), corner AS (
	SELECT parent, ST_PixelAsPoint(parent, 1, 3) AS point FROM grid
), tiles AS (
	SELECT ST_SetValue(dst, 1, 3, 7, 88) AS d, ST_SetValue(src, 1, 1, 7, 99) AS s
	FROM corner
	CROSS JOIN LATERAL ST_Tile(parent, 3, 8, true, 0, ST_X(point), ST_Y(point)) WITH ORDINALITY AS a(dst, i)
	CROSS JOIN LATERAL ST_Tile(parent, 5, 8, true, 0, ST_X(point), ST_Y(point)) WITH ORDINALITY AS b(src, j)
	WHERE i = 2 AND j = 2
)
SELECT 'padded_binade',
	pg_temp.test_setvalues_copy(d, s, 3, 8, true),
	pg_temp.test_setvalues_copy(d, s, 3, 8, false),
	pg_temp.test_setvalues_copy(s, d, 5, 8, true),
	pg_temp.test_setvalues_copy(s, d, 5, 8, false)
FROM tiles;

-- A same-row copy cannot shift by one ULP when each rounding stage
-- stays on its own lattice and the exact column displacement is even.
WITH fixtures(label, coordinate, step, skew, gap, transpose) AS (
	VALUES ('projected_lattice', 18000000::float8, (2::float8)^(-14), (2::float8)^(-14), (2::float8)^(-28), false),
		('boundary_lattice', 562949953409024, 8192, -16384, 0.0625, false),
		('shared_row_x', 18000000, (2::float8)^(-14), 1e-5, (2::float8)^(-28), false),
		('shared_row_y', -18000000, (2::float8)^(-14), -(2::float8)^(-14)-(2::float8)^(-29), (2::float8)^(-28), true)
), grid AS (
	SELECT label, step, gap, transpose,
		ST_AddBand(CASE WHEN transpose THEN ST_MakeEmptyRaster(3, 1, 0, coordinate, 0, skew, -step, step, 3857)
			ELSE ST_MakeEmptyRaster(3, 1, coordinate, 0, step, -step, skew, 0, 3857) END, 1, '8BUI', 1, 0) AS dst
	FROM fixtures
), pairs AS (
	SELECT label, u, dst, ST_SetValue(ST_SetUpperLeft(dst,
		ST_UpperLeftX(dst) + CASE WHEN transpose THEN 0 ELSE step + u * gap END,
		ST_UpperLeftY(dst) + CASE WHEN transpose THEN step + u * gap ELSE 0 END), 1, 1, 1, 99) AS src
	FROM grid CROSS JOIN (VALUES (-1), (0), (1)) AS shifts(u)
)
SELECT label, u,
	pg_temp.test_setvalues_copy(dst, src, 3, 1, true),
	pg_temp.test_setvalues_copy(dst, src, 3, 1, false),
	pg_temp.test_setvalues_copy(src, dst, 3, 1, true),
	pg_temp.test_setvalues_copy(src, dst, 3, 1, false)
FROM pairs ORDER BY label, u;

-- Even endpoints alone do not make opposite ties reachable. Each parent
-- corner that could reach these children has the same float spacing.
WITH grid AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(3, 1, 786432, 0, 1.0000000001164153::float8, -1, 0, 0, 0),
		1, '8BUI', 1, 0) AS dst
)
SELECT 'unreachable_midpoint', shift,
	pg_temp.test_setvalues_copy(dst, src, 3, 1, true),
	pg_temp.test_setvalues_copy(src, dst, 3, 1, false)
FROM grid
CROSS JOIN LATERAL (VALUES
	(-1, ST_SetUpperLeft(dst, 786433, 0)),
	(1, ST_SetUpperLeft(dst, 786433.0000000002328306::float8, 0))
) AS f(shift, src)
ORDER BY shift;

-- The common row contribution cancels, but both tile origins rounded it.
WITH fixtures(label, origin, scale, skew, srid) AS (
	VALUES ('geog', 127.99999947::float8, 1e-7::float8, 2e-8::float8, 4326),
		('merc', 16777215.94, 0.01, 0.001, 3857)
), grids AS (
	SELECT label, ST_AddBand(ST_MakeEmptyRaster(10, 2, origin, 0, scale, -scale, skew, 0, srid),
			1, '8BUI', 1, 0) AS parent
	FROM fixtures
), tiles AS (
	SELECT label, dst, ST_SetValue(tile, 1, 1, 1, 99) AS src
	FROM grids
	CROSS JOIN LATERAL ST_Tile(parent, 5, 1) WITH ORDINALITY AS a(dst, i)
	CROSS JOIN LATERAL ST_Tile(parent, 7, 1) WITH ORDINALITY AS b(tile, j)
	WHERE i = 4 AND j = 4
)
SELECT 'skewed_siblings_' || label,
	pg_temp.test_setvalues_copy(dst, src, 5, 1, true),
	pg_temp.test_setvalues_copy(dst, src, 5, 1, false)
FROM tiles
ORDER BY label;

-- Cancellation in either world coordinate must not mask rounding in the
-- other one. Exercise the two directions and both raster copy signatures.
WITH fixtures(label, x, y, sy) AS (
	VALUES ('north', 18000000::float8, 0.03::float8, -0.01::float8),
		('cross', -0.03, 18000000, -0.01), ('positive_y', 18000000, -0.03, 0.01)
), grids AS (
	SELECT label, ST_AddBand(ST_MakeEmptyRaster(9, 9, x, y, 0.01, sy, 0, 0, 3857),
			1, '8BUI', 1, 0) AS parent FROM fixtures
), tiles AS (
	SELECT label, dst, src FROM grids
	CROSS JOIN LATERAL ST_Tile(parent, 3, 3) WITH ORDINALITY AS a(dst, i)
	CROSS JOIN LATERAL ST_Tile(parent, 4, 4) WITH ORDINALITY AS b(src, j)
	WHERE i = 5 AND j = 5
)
SELECT 'rounded_sibling_' || label,
	pg_temp.test_setvalues_copy(dst, ST_SetValue(src, 1, 1, 1, 99), 3, 3, true),
	pg_temp.test_setvalues_copy(src, ST_SetValue(dst, 1, 2, 2, 99), 4, 4, false)
FROM tiles ORDER BY label;

-- Multiples of the float spacing are exact within a single binade, even
-- when an odd number of representable steps makes up one pixel.
WITH grid AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(3, 1, 1688849860263936, 0, 4.25, -1, 0, 0, 0),
			1, '8BUI', 1, 0) AS dst
)
SELECT 'precise_odd_step',
	_test_setvalues_raster_error(dst, ST_SetUpperLeft(dst, 1688849860263940.5, 0)),
	ST_DumpValues(ST_SetValues(dst, 1, 1, 3, 1,
		ST_SetValue(ST_SetUpperLeft(dst, 1688849860263940.25, 0), 1, 1, 1, 99), 1, false, false), 1, false)
FROM grid;

-- A parent below a power of two can produce two ties above it.
WITH grid AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(9, 1, 562949953421311.9375, 0, 4.125, -1, 0, 0, 0),
			1, '8BUI', 1, 0) AS parent
)
SELECT 'rounded_sibling_midpoints',
	pg_temp.test_setvalues_copy(dst, ST_SetValue(src, 1, 1, 1, 99), 3, 1, true),
	pg_temp.test_setvalues_copy(src, ST_SetValue(dst, 1, 2, 1, 99), 4, 1, false)
FROM grid
CROSS JOIN LATERAL ST_Tile(parent, 3, 1) WITH ORDINALITY AS a(dst, i)
CROSS JOIN LATERAL ST_Tile(parent, 4, 1) WITH ORDINALITY AS b(src, j)
WHERE i = 2 AND j = 2;

-- An exact step can straddle the spacing boundary without widening the
-- allowance for a deliberately displaced source.
WITH grid AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(3, 3, 562949953421311, 0, 32, -32, 8, 0, 0),
			1, '8BUI', 1, 0) AS dst
)
SELECT 'precise_boundary_step',
	_test_setvalues_raster_error(dst, ST_SetUpperLeft(dst, 562949953421350.875, -32)),
	ST_Value(ST_SetValues(dst, 1, 1, 3, 3,
		ST_SetValue(ST_SetUpperLeft(dst, 562949953421351, -32), 1, 1, 1, 99), 1, false, false), 1, 2, 2)
FROM grid;

-- The unsigned span would reach the next spacing range; the parent
-- of a positive tile step can only lie to the left of these origins.
WITH grid AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(3, 1, 562949953421300, 0, 1.0625, -1, 0, 0, 0),
			1, '8BUI', 1, 0) AS dst
), sources AS (
	SELECT label, dst, ST_SetUpperLeft(dst, 562949953421300 + shift, 0) AS src
	FROM grid CROSS JOIN (VALUES ('sixteen', 1::float8), ('eighteen', 1.125)) AS f(label, shift)
)
SELECT 'reachable_odd_step_' || label, _test_setvalues_raster_error(dst, src),
	_test_setvalues_raster_error(src, dst)
FROM sources ORDER BY label;

-- A shared parent does not make a tie-only offset distinguishable.
WITH grid AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(9, 1, 562949953421311.9375, 0, 1.875, -1, 0.125, 0, 0),
			1, '8BUI', 1, 0) AS parent
)
SELECT 'reachable_midpoint_pair',
	pg_temp.test_setvalues_copy(dst, ST_SetValue(src, 1, 1, 1, 99), 3, 1, true),
	pg_temp.test_setvalues_copy(src, ST_SetValue(dst, 1, 2, 1, 99), 4, 1, false)
FROM grid
CROSS JOIN LATERAL ST_Tile(parent, 3, 1) WITH ORDINALITY AS a(dst, i)
CROSS JOIN LATERAL ST_Tile(parent, 4, 1) WITH ORDINALITY AS b(src, j)
WHERE i = 2 AND j = 2;

-- Ordinary shifted origins at this spacing have an exact stored pixel step.
WITH grid AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(3, 1, 562949953421300, 0, 8, -8, -16, 0, 0),
			1, '8BUI', 1, 0) AS dst
), pairs AS (
	SELECT step, dst, ST_SetValue(ST_SetUpperLeft(dst, 562949953421300 + step, 0), 1, 1, 1, 99) AS src
	FROM grid CROSS JOIN (VALUES (7.9375::float8), (8), (8.0625)) shift(step)
)
SELECT 'signed_skew_grid', step,
	pg_temp.test_setvalues_copy(dst, src, 3, 1, false),
	pg_temp.test_setvalues_copy(dst, src, 3, 1, true),
	pg_temp.test_setvalues_copy(src, dst, 3, 1, false),
	pg_temp.test_setvalues_copy(src, dst, 3, 1, true)
FROM pairs ORDER BY step;

-- The bytes of a rounded tile can match those of an explicitly shifted raster.
WITH parent AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(2, 2, 562949953421312, 0, 0.3125, -1, 0.0625, 0, 0),
			1, '8BUI', 1, 0) AS dst
), rasters AS (
	SELECT dst, ST_SetValue(tile, 1, 1, 1, 99) AS actual,
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 562949953421312.25, -1, 0.3125, -1, 0.0625, 0, 0),
			1, '8BUI', 99, 0) AS manual
	FROM parent CROSS JOIN LATERAL ST_Tile(dst, 1, 1) WITH ORDINALITY AS t(tile, i)
	WHERE i = 4
)
SELECT 'rounded_tile_alias', ST_AsBinary(actual) = ST_AsBinary(manual),
	ST_SameAlignment(dst, actual), ST_SameAlignment(dst, manual),
	pg_temp.test_setvalues_copy(dst, actual, 2, 2, false),
	pg_temp.test_setvalues_copy(dst, actual, 2, 2, true),
	pg_temp.test_setvalues_copy(dst, manual, 2, 2, false),
	pg_temp.test_setvalues_copy(dst, manual, 2, 2, true)
FROM rasters;

-- The rounded corner and its byte-identical counterpart copy identically.
-- A shifted origin that no longer matches the corner is rejected.
WITH parent AS (
	SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(6, 1, -0.25, 0, 0.1, -0.1, 0, 0, 4326),
		1, '8BUI', 1, 0), 1, 1, 1, ARRAY[[1, 2, 3, 4, 5, 6]]::float8[][]) AS dst
), tiles AS (
	SELECT dst, ST_SetValue(tile, 1, 1, 1, 99) AS actual
	FROM parent CROSS JOIN LATERAL ST_Tile(dst, 3, 1) WITH ORDINALITY AS t(tile, i)
	WHERE i = 2
), cases AS (
	SELECT dst, actual, label, src FROM tiles
	CROSS JOIN LATERAL (VALUES
		('tile', actual),
		('alias', ST_SetUpperLeft(actual, ST_RasterToWorldCoordX(dst, 4, 1), 0)),
		('shift', ST_SetUpperLeft(actual, ST_UpperLeftX(actual) + 0.1 / 128, 0))
	) AS c(label, src)
)
SELECT 'decimal_corner', label, ST_AsBinary(actual) = ST_AsBinary(src),
	pg_temp.test_setvalues_copy(dst, src, 6, 1, true),
	pg_temp.test_setvalues_copy(dst, src, 6, 1, false),
	pg_temp.test_setvalues_copy(src, dst, 3, 1, true),
	pg_temp.test_setvalues_copy(src, dst, 3, 1, false)
FROM cases ORDER BY label;

-- ST_Tile and ST_RasterToWorldCoord use the same direct pixel-corner transform.
-- The corner copies in either direction, but its adjacent float8 values do not.
WITH fixtures(label, x, g, gap, srid) AS (
	VALUES ('decimal', 0::float8, 0.1::float8, 2::float8^(-54), 4326),
		('arcsecond', 127, 1::float8/3600, 2::float8^(-46), 4326),
		('mercator', 18000000, 0.1, 2::float8^(-28), 3857),
		('west', -0.25, 0.1, 2::float8^(-57), 4326)
), parents AS (
	SELECT label, gap,
		ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(4, 1, x, 0, g, -g, 0, 0, srid),
			1, '8BUI', 1, 0), 1, 1, 1, ARRAY[[1,2,3,4]]::float8[][]) AS dst
	FROM fixtures
), tiles AS (
	SELECT label, gap, dst, ST_SetValue(tile, 1, 1, 1, 99) AS src
	FROM parents CROSS JOIN LATERAL ST_Tile(dst, 3, 1) WITH ORDINALITY AS t(tile, i)
	WHERE i = 2
), pairs AS (
	SELECT label, k, dst, ST_SetUpperLeft(src, ST_UpperLeftX(src) + k * gap, ST_UpperLeftY(src)) AS src
	FROM tiles CROSS JOIN (VALUES (-1), (0), (1)) AS offsets(k)
)
SELECT 'rounded_tile_corner', label, k,
	pg_temp.test_setvalues_copy(dst, src, 4, 1, true),
	pg_temp.test_setvalues_copy(dst, src, 4, 1, false),
	pg_temp.test_setvalues_copy(src, dst, 1, 1, true),
	pg_temp.test_setvalues_copy(src, dst, 1, 1, false)
FROM pairs ORDER BY label, k;

-- A rounded corner cannot authorize a copy when the stored world precision
-- cannot distinguish the candidate from its neighboring pixel displacement.
WITH grid AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(4, 1, 2::float8^49, 0, 0.05, -1, 0, 0, 0),
		1, '8BUI', 1, 0) AS dst
), tiles AS (
	SELECT dst, ST_SetValue(tile, 1, 1, 1, 99) AS src
	FROM grid CROSS JOIN LATERAL ST_Tile(dst, 2, 1) WITH ORDINALITY AS t(tile, i)
	WHERE i = 2
)
SELECT 'rounded_ambiguous_corner',
	pg_temp.test_setvalues_copy(dst, src, 4, 1, true),
	pg_temp.test_setvalues_copy(dst, src, 4, 1, false),
	pg_temp.test_setvalues_copy(src, dst, 2, 1, true),
	pg_temp.test_setvalues_copy(src, dst, 2, 1, false)
FROM tiles;

-- Both approximate corner calculations overflow in X. A quarter-pixel
-- shift still fails, while the exact translation keeps its overlap.
WITH grid AS (
	SELECT 2::float8^1023 AS scale
), bands AS (
	SELECT shift,
		ST_AddBand(ST_MakeEmptyRaster(3, 3, 1.25 * scale, 0, scale, -1, scale, 0, 0),
			1, '8BUI', 1, 0) AS dst,
		ST_AddBand(ST_MakeEmptyRaster(3, 3, (1.25 + shift) * scale, 1, scale, -1, scale, 0, 0),
			1, '8BUI', 9, 0) AS src
	FROM grid CROSS JOIN (VALUES (0), (0.25)) AS offsets(shift)
)
SELECT 'overflowing_corner', shift,
	pg_temp.test_setvalues_copy(dst, src, 3, 3, true),
	pg_temp.test_setvalues_copy(dst, src, 3, 3, false),
	pg_temp.test_setvalues_copy(src, dst, 3, 3, true),
	pg_temp.test_setvalues_copy(src, dst, 3, 3, false)
FROM bands ORDER BY shift;

-- A coarse grid can have a unique approximate fit far from the integer.
WITH dst AS (
	SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(3, 1, 562949953421312.125, 0, 0.3125, -1, 0, 0, 0),
		1, '8BUI', 1, 0), 1, 1, 1, ARRAY[[1, 2, 3]]::float8[][]) AS r
), pairs AS (
	SELECT r, ST_SetUpperLeft(ST_SetValue(r, 1, 1, 1, 99), 562949953421312.375, 0) AS s FROM dst
)
SELECT 'coarse_four_fifths',
	pg_temp.test_setvalues_copy(r, s, 3, 1, true),
	pg_temp.test_setvalues_copy(r, s, 3, 1, false),
	pg_temp.test_setvalues_copy(s, r, 3, 1, true),
	pg_temp.test_setvalues_copy(s, r, 3, 1, false)
FROM pairs;

-- The parent indices differ by one, but coarse rounding makes it look
-- close to a two-pixel translation. Copying either way would shift a pixel.
WITH grid AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(9, 2, 844424930131968, 0, 0.26953125, -1, 0.0625, 0, 0),
		1, '8BUI', 1, 0) AS parent
), pairs AS (
	SELECT dst, src FROM grid
	CROSS JOIN LATERAL ST_Tile(parent, 3, 1) WITH ORDINALITY AS a(dst, i)
	CROSS JOIN LATERAL ST_Tile(parent, 4, 1) WITH ORDINALITY AS b(src, j)
	WHERE i = 5 AND j = 5
)
SELECT 'coarse_skew_siblings',
	pg_temp.test_setvalues_copy(dst, ST_SetValue(src, 1, 1, 1, 99), 3, 1, true),
	pg_temp.test_setvalues_copy(dst, ST_SetValue(src, 1, 1, 1, 99), 3, 1, false),
	pg_temp.test_setvalues_copy(src, ST_SetValue(dst, 1, 2, 1, 99), 4, 1, true),
	pg_temp.test_setvalues_copy(src, ST_SetValue(dst, 1, 2, 1, 99), 4, 1, false)
FROM pairs;

-- The skewed destination gives a measurable off-grid X displacement
-- of one map-coordinate ULP at the proposed integer offset (1, 4).
WITH basis AS (
	SELECT 18000000::float8 AS x, 2::float8^(-14) AS g, 2::float8^(-28) AS gap
), grid AS (
	SELECT *, g / 2 + gap / 2 AS skew,
		ST_AddBand(ST_MakeEmptyRaster(3, 5, x, 0, g, -g, g / 2 + gap / 2, 0, 3857),
			1, '8BUI', 11, 0) AS dst
	FROM basis
), pairs AS (
	SELECT dst, shift,
		ST_SetUpperLeft(ST_SetValue(dst, 1, 1, 1, 99), x + g + 4 * skew + shift * gap, -4 * g) AS src
	FROM grid CROSS JOIN (VALUES (-1), (0), (1)) cases(shift)
)
SELECT 'diagonal_phase', shift,
	pg_temp.test_setvalues_copy(dst, src, 3, 5, true),
	pg_temp.test_setvalues_copy(dst, src, 3, 5, false),
	pg_temp.test_setvalues_copy(src, ST_SetValue(dst, 1, 2, 5, 88), 3, 5, true),
	pg_temp.test_setvalues_copy(src, ST_SetValue(dst, 1, 2, 5, 88), 3, 5, false)
FROM pairs ORDER BY shift;

-- The two individually rounded products in X cancel exactly in the
-- combined affine equation. A subnormal displacement in X must still fail.
WITH grid AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(4, 4, 0, 0, 0.1, -1, -0.1, 0, 0),
			1, '8BUI', 1, 0) AS dst
), pairs AS (
	SELECT dst,
		ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, -3, 0.1, -1, -0.1, 0, 0),
			1, '8BUI', 99, 0) AS src
	FROM grid
)
SELECT 'cancelling_affine_products',
	pg_temp.test_setvalues_copy(dst, src, 4, 4, true),
	pg_temp.test_setvalues_copy(dst, src, 4, 4, false),
	pg_temp.test_setvalues_copy(src, dst, 1, 1, false),
	pg_temp.test_setvalues_copy(dst, ST_SetUpperLeft(src, 5e-324::float8, -3), 4, 4, true)
FROM pairs;

-- Tile siblings on a representable rotated grid retain their pixel offset.
WITH grid AS (
	SELECT ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(9, 1, 127, 0, 0.125, -0.125,
			0.03125, 0.0625, 4326), 1, '8BUI', 1, 0), 1, 1, 1,
			ARRAY[[1,2,3,4,5,6,7,8,9]]::float8[][]) AS parent
), tiles AS (
	SELECT d, s FROM grid
	CROSS JOIN LATERAL ST_Tile(parent, 3, 1) WITH ORDINALITY AS a(d, i)
	CROSS JOIN LATERAL ST_Tile(parent, 4, 1) WITH ORDINALITY AS b(s, j)
	WHERE i = 2 AND j = 2
)
SELECT 'exact_rotated_siblings',
	pg_temp.test_setvalues_copy(d, ST_SetValue(s, 1, 1, 1, 99), 3, 1, true),
	pg_temp.test_setvalues_copy(d, ST_SetValue(s, 1, 1, 1, 99), 3, 1, false),
	pg_temp.test_setvalues_copy(s, ST_SetValue(d, 1, 3, 1, 88), 4, 1, true),
	pg_temp.test_setvalues_copy(s, ST_SetValue(d, 1, 3, 1, 88), 4, 1, false)
FROM tiles;

-- A rounded determinant or inverse cutoff cannot establish singularity.
WITH bases(label, sx, sy, skx, sky) AS (
	VALUES ('skew', 1::float8, -1::float8, 1 - 2::float8^(-34), -1::float8),
		('thin', 1, -2::float8^(-34), 0.25, 0),
		('product_cancellation', 1, -1, 1 + 2::float8^(-52), -(1 - 2::float8^(-52))),
		('product_overflow', 2::float8^512, -2::float8^512, 2::float8^511, 0),
		('product_underflow', 2::float8^(-550), -2::float8^(-550), 2::float8^(-551), 0),
		('singular', 1, -1, 1, -1),
		('singular_large', 2::float8^512, 2::float8^512, 2::float8^512, 2::float8^512)
), pairs AS (
	SELECT label, shift,
		ST_AddBand(ST_MakeEmptyRaster(3, 2, 0, 0, sx, sy, skx, sky, 0), 1, '8BUI', 11, 0) AS dst,
		ST_AddBand(ST_MakeEmptyRaster(3, 2, shift * sx, shift * sky, sx, sy, skx, sky, 0),
			1, '8BUI', 99, 0) AS src
	FROM bases CROSS JOIN (VALUES (0::float8), (0.5), (1)) offsets(shift)
)
SELECT 'exact_basis_' || label, shift,
	pg_temp.test_setvalues_copy(dst, src, 3, 2, true),
	pg_temp.test_setvalues_copy(dst, src, 3, 2, false),
	pg_temp.test_setvalues_copy(src, dst, 3, 2, true),
	pg_temp.test_setvalues_copy(src, dst, 3, 2, false)
FROM pairs ORDER BY label, shift;

-- Both offsets are nonzero when the exact determinant is -2^-104.
WITH basis AS (
	SELECT 2::float8^(-52) AS eps
), pairs AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(3, 2, 0, 0, 1, -1, 1 + eps, -1 + eps, 0),
			1, '8BUI', 11, 0) AS dst,
		ST_AddBand(ST_MakeEmptyRaster(3, 2, -eps, eps, 1, -1, 1 + eps, -1 + eps, 0),
			1, '8BUI', 99, 0) AS src
	FROM basis
)
SELECT 'exact_basis_diagonal',
	pg_temp.test_setvalues_copy(dst, src, 3, 2, true),
	pg_temp.test_setvalues_copy(dst, src, 3, 2, false),
	pg_temp.test_setvalues_copy(src, dst, 3, 2, true),
	pg_temp.test_setvalues_copy(src, dst, 3, 2, false)
FROM pairs;

-- Widely separated coefficients cancel in the numerator for the column
-- offset. Forming a single scaled sum must retain the small residual.
WITH basis AS (
	SELECT 2::float8^(-540) AS sx, 2::float8^540 AS skx
), pairs AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(2, 2, -sx, 0, sx, 1, skx, 0, 0), 1, '8BUI', 11, 0) AS dst,
		ST_AddBand(ST_MakeEmptyRaster(1, 1, skx, 1, sx, 1, skx, 0, 0), 1, '8BUI', 99, 0) AS src
	FROM basis
)
SELECT 'exact_mixed_exponents',
	pg_temp.test_setvalues_copy(dst, src, 2, 2, true),
	pg_temp.test_setvalues_copy(dst, src, 2, 2, false),
	pg_temp.test_setvalues_copy(src, dst, 1, 1, true),
	pg_temp.test_setvalues_copy(src, dst, 1, 1, false)
FROM pairs;

-- All grid coordinates are finite. Subtracting the two stored origins
-- directly overflows, although their separation is only three pixels.
WITH basis AS (
	SELECT 0.75 * 2::float8^1023 AS sx
), pairs AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(4, 1, -2 * sx, 0, sx, -1, 0, 0, 0), 1, '8BUI', 11, 0) AS dst,
		ST_AddBand(ST_MakeEmptyRaster(1, 1, sx, 0, sx, -1, 0, 0, 0), 1, '8BUI', 99, 0) AS src
	FROM basis
)
SELECT 'exact_overflowing_origin_difference',
	pg_temp.test_setvalues_copy(dst, src, 4, 1, true),
	pg_temp.test_setvalues_copy(dst, src, 4, 1, false),
	pg_temp.test_setvalues_copy(src, dst, 1, 1, true),
	pg_temp.test_setvalues_copy(src, dst, 1, 1, false)
FROM pairs;

-- Cancellation can leave more than one term in the exact displacement.
WITH basis AS (
	SELECT 2::float8^(-600) AS sx, -(2::float8^(-540)) AS skx
), pairs AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(258, 2, -sx, 0, sx, -1, skx, 0, 0), 1, '8BUI', 11, 0) AS dst,
		ST_AddBand(ST_MakeEmptyRaster(1, 1, skx + 2::float8^(-592), -1, sx, -1, skx, 0, 0),
			1, '8BUI', 99, 0) AS src
	FROM basis
)
SELECT 'exact_offset_after_cancellation',
	ST_Value(ST_SetValues(dst, 1, 258, 2, 1, 1, src, 1, false, false), 1, 258, 2, false),
	ST_Value(ST_SetValues(dst, 258, 2, 1, 1, src, 1, false, false), 1, 258, 2, false)
FROM pairs;

-- Rounded origins remain aligned beyond the maximum raster dimension.
WITH grid AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(3, 2, 0.1, 0, 0.1, -1, 0, 0, 0), 1, '8BUI', 11, 0) AS dst
), pairs AS (
	SELECT n, shift, dst,
		ST_AddBand(ST_MakeEmptyRaster(3, 2, ST_RasterToWorldCoordX(dst, n + 1, 1) + shift, 0,
			0.1, -1, 0, 0, 0), 1, '8BUI', 99, 0) AS src
	FROM grid CROSS JOIN (VALUES (2, 0), (3, 0), (65534, 0), (65535, 0), (65536, 0),
		(65536, 0.05), (1000000, 0)) offsets(n, shift)
)
SELECT 'distant_rounded_origin', n, shift,
	pg_temp.test_setvalues_copy(dst, src, 3, 2, true),
	pg_temp.test_setvalues_copy(dst, src, 3, 2, false),
	pg_temp.test_setvalues_copy(src, dst, 3, 2, true),
	pg_temp.test_setvalues_copy(src, dst, 3, 2, false)
FROM pairs ORDER BY n, shift;

-- Integral offsets outside either raster are no-ops, even beyond float8 precision.
-- A fractional component on either axis still makes the grids misaligned.
WITH shifts(label, dx, sx, dy) AS (
	VALUES ('near_float8_limit', 0::float8, 1::float8, 0::float8),
		('integer_rounds_as_float8', -1, 1, 0),
		('fractional_column', -0.5, 1, 0),
		('fractional_row', -1, 1, 0.5),
		('exact_thirds', -2, 3, 0),
		('fractional_thirds', -1, 3, 0)
), pairs AS (
	SELECT label,
		ST_AddBand(ST_MakeEmptyRaster(3, 2, dx, 0, sx, -1, 0, 0, 0), 1, '8BUI', 11, 0) AS dst,
		ST_AddBand(ST_MakeEmptyRaster(3, 2,
			CASE WHEN sx = 1 THEN 9007199254740992::float8 ELSE 27021597764222968::float8 END,
			dy, sx, -1, 0, 0, 0), 1, '8BUI', 99, 0) AS src
	FROM shifts
)
SELECT 'disjoint_large_offset', label,
	pg_temp.test_setvalues_copy(dst, src, 3, 2, true),
	pg_temp.test_setvalues_copy(dst, src, 3, 2, false),
	pg_temp.test_setvalues_copy(src, dst, 3, 2, true),
	pg_temp.test_setvalues_copy(src, dst, 3, 2, false)
FROM pairs ORDER BY label;

DROP FUNCTION _test_setvalues_raster_error(raster, raster, integer, integer, integer, integer);

WITH grids AS (
	SELECT
		ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 0, 2, -2, 1, 1, 0),
			1, '8BUI', 1, 0), 1, 2, 3, 0) AS dst,
		ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(2, 2, 3, -1, 2, -2, 1, 1, 0),
			1, '16BSI', 1, -1), 1, 1, 1,
			ARRAY[[300, -1], [20, 40]]::double precision[][]) AS src
)
SELECT 'skewed_copy_both_nodata_flags_and_conversion',
	ST_DumpValues(ST_SetValues(dst, 1, 2, 2, 2, 2, src, 1, true, true), 1, false)
FROM grids;

WITH grids AS (
	SELECT
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0) AS dst,
		ST_AddBand(ST_MakeEmptyRaster(2, 2, -4294967296, 0, 1, -1, 0, 0, 0), 1, '8BUI', 9, 0) AS src
)
SELECT 'distant_aligned_source',
	ST_AsBinary(ST_SetValues(dst, 1, 1, 1, 2, 2, src, 1, false, false)) = ST_AsBinary(dst)
FROM grids;

-- Recomputing the all-NODATA flag leaves raw floating-point samples intact.
WITH bands AS (
	SELECT kind,
		ST_SetValues(ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1), 1, kind, 1, 0),
			1, 1, 1, ARRAY[[1e-8, 0]]::double precision[][]) AS src,
		ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 0, 1), 1, '64BF', 77, -999) AS dst
	FROM (VALUES ('32BF'), ('64BF')) AS pixel_types(kind)
), cached AS (
	SELECT *, ST_SetBandIsNoData(src, 1) AS flagged
	FROM bands
)
SELECT 'raw_samples_' || kind,
	NOT ST_BandIsNoData(src, 1) AND ST_BandIsNoData(flagged, 1),
	ST_DumpValues(ST_SetValues(dst, 1, 1, 1, 2, 1, flagged, 1, false, false), 1, false) =
		ST_DumpValues(ST_SetBandNoDataValue(src, 1, NULL), 1, false),
	ST_DumpValues(ST_SetValues(dst, 1, 1, 1, 2, 1, flagged, 1, false, true), 1, false)
FROM cached
ORDER BY kind;

-- The right column and bottom row of a rounded parent share one pixel.
WITH parent AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(2,2,0.2,0,0.1,-0.1,0,0,4326),1,'8BUI',1,0) AS rast
), pair AS (
	SELECT ST_SetValue(d,1,1,2,88) AS a, ST_SetValue(s,1,2,1,99) AS b
	FROM parent
	CROSS JOIN LATERAL ST_Tile(rast,1,2) WITH ORDINALITY AS right_tile(d,i)
	CROSS JOIN LATERAL ST_Tile(rast,2,1) WITH ORDINALITY AS bottom_tile(s,j)
	WHERE i=2 AND j=2
)
SELECT 'rounded_sibling_corner',
	ST_AsBinary(ST_PixelAsPolygon(a,1,2)) = ST_AsBinary(ST_PixelAsPolygon(b,2,1)),
	ST_DumpValues(ST_SetValues(a,1,1,1,1,2,b,1,false,false),1,false),
	ST_DumpValues(ST_SetValues(a,1,1,1,2,b,1,false,false),1,false),
	ST_DumpValues(ST_SetValues(b,1,1,1,2,1,a,1,false,false),1,false),
	ST_DumpValues(ST_SetValues(b,1,1,2,1,a,1,false,false),1,false)
FROM pair;

-- The X scale and skew terms cancel at the tile's upper left corner.
WITH parent AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(4,2,0,0,0.1,-0.1,-0.3,0,4326),1,'8BUI',1,0) AS rast
), pair AS (
	SELECT rast AS a, ST_SetValue(tile,1,1,1,99) AS b
	FROM parent CROSS JOIN LATERAL ST_Tile(rast,3,1) WITH ORDINALITY AS tiles(tile,n)
	WHERE n=4
)
SELECT 'rounded_cancelling_corner',
	ST_AsBinary(ST_PixelAsPolygon(a,4,2)) = ST_AsBinary(ST_PixelAsPolygon(b,1,1)),
	ST_Value(ST_SetValues(a,1,4,2,1,1,b,1,false,false),1,4,2),
	ST_Value(ST_SetValues(a,4,2,1,1,b,1,false,false),1,4,2),
	ST_Value(ST_SetValues(b,1,1,1,1,1,a,1,false,false),1,1,1),
	ST_Value(ST_SetValues(b,1,1,1,1,a,1,false,false),1,1,1)
FROM pair;

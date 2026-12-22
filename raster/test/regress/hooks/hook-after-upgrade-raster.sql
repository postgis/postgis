DROP VIEW upgrade_test_raster_view_st_value;
DROP VIEW upgrade_test_raster_view_st_clip;
DROP VIEW upgrade_test_raster_view_st_intersects;
DO $$
DECLARE
	rec record;
BEGIN
	SELECT
		sig1 IS NULL AS sig1_null,
		sig2 IS NULL AS sig2_null,
		round(ST_Value(sig3, 2, 2)::numeric, 4) AS v22,
		ST_Value(sig3, 1, 1) IS NULL AS v11_null
	INTO STRICT rec
	FROM upgrade_test_raster_view_st_hillshade;
	IF NOT rec.sig1_null OR NOT rec.sig2_null OR rec.v22 IS DISTINCT FROM 180.3122 OR NOT rec.v11_null THEN
		RAISE EXCEPTION 'Unexpected upgraded ST_HillShade view values: %', rec;
	END IF;

	SELECT
		ST_Value(sig1, 1, 1) AS v1,
		ST_Value(sig2, 1, 1) AS v2,
		ST_Value(sig3, 1, 1) AS v3,
		ST_Value(sig4, 1, 1) AS v4
	INTO rec
	FROM upgrade_test_raster_view_st_mapalgebra;
	IF rec.v1 IS DISTINCT FROM -127 OR rec.v2 IS DISTINCT FROM -126 OR
	   rec.v3 IS DISTINCT FROM -256 OR rec.v4 IS DISTINCT FROM -123 THEN
		RAISE EXCEPTION 'Unexpected scalar ST_MapAlgebra view values after upgrade: %', rec;
	END IF;

	IF to_regclass('upgrade_test_raster_view_st_mapalgebra_array') IS NOT NULL THEN
		EXECUTE 'SELECT
			ST_Value(sig5, 1, 1) AS v5,
			ST_Value(sig6, 1, 1) AS v6,
			ST_Value(sig7, 1, 1) AS v7,
			ST_Value(sig8, 1, 1) AS v8
		FROM upgrade_test_raster_view_st_mapalgebra_array' INTO rec;
		IF rec.v5 IS DISTINCT FROM -118 OR rec.v6 IS DISTINCT FROM -108 OR
		   rec.v7 IS DISTINCT FROM -98 OR rec.v8 IS DISTINCT FROM -88 THEN
			RAISE EXCEPTION 'Unexpected array ST_MapAlgebra view values after upgrade: %', rec;
		END IF;
	END IF;
END $$;
DROP VIEW upgrade_test_raster_view_st_hillshade;
DROP VIEW IF EXISTS upgrade_test_raster_view_st_mapalgebra_array;
DROP VIEW upgrade_test_raster_view_st_mapalgebra;

DROP TABLE upgrade_test_raster;
DROP TABLE upgrade_test_raster_with_regular_blocking;

DROP VIEW upgrade_test_raster_view_st_slope;
DROP VIEW upgrade_test_raster_view_st_aspect;

-- Drop deprecated functions
\i :regdir/hooks/drop-deprecated-functions.sql

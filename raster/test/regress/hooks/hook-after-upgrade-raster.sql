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
END $$;
DROP VIEW upgrade_test_raster_view_st_hillshade;

DROP TABLE upgrade_test_raster;
DROP TABLE upgrade_test_raster_with_regular_blocking;

DROP VIEW upgrade_test_raster_view_st_slope;
DROP VIEW upgrade_test_raster_view_st_aspect;

-- Drop deprecated functions
\i :regdir/hooks/drop-deprecated-functions.sql

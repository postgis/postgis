SET postgis.enable_outdb_rasters = true;
SET postgis.gdal_enabled_drivers = 'GTiff';

CREATE FUNCTION pg_temp.outdb_band_index_test(method text, band_index integer, path text)
RETURNS text
LANGUAGE plpgsql
AS $test$
DECLARE
	rast raster;
BEGIN
	IF method = 'add' THEN
		rast := ST_AddBand(
			ST_MakeEmptyRaster(1, 1, 100, 200, 1, -1, 0, 0, 4326),
			path,
			ARRAY[band_index]
		);
	ELSE
		rast := ST_AddBand(
			ST_MakeEmptyRaster(1, 1, 100, 200, 1, -1, 0, 0, 4326),
			path,
			ARRAY[1]
		);
		IF method = 'path' THEN
			rast := ST_SetBandPath(rast, 1, path, band_index);
		ELSIF method = 'pathforce' THEN
			rast := ST_SetBandPath(rast, 1, path, band_index, true);
		ELSE
			rast := ST_SetBandIndex(rast, 1, band_index);
		END IF;
	END IF;

	RETURN ST_Value(rast, 1, 1, 1)::text || ':' || (
		SELECT outdbbandnum::text FROM ST_BandMetaData(rast, 1)
	);
EXCEPTION WHEN OTHERS THEN
	IF SQLERRM LIKE '%outside the supported range%' THEN
		RETURN 'rejected';
	END IF;
	RAISE;
END;
$test$;

SELECT method, band_index, pg_temp.outdb_band_index_test(
	method,
	band_index,
	(:'regdir' || '/../raster/test/regress/loader/OutDBBandIndex257.tif')::text
)
FROM (VALUES ('add'), ('path'), ('pathforce'), ('setindex')) AS methods(method)
CROSS JOIN (VALUES (1), (256), (257)) AS indexes(band_index)
ORDER BY method, band_index;

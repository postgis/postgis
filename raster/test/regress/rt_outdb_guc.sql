CREATE FUNCTION outdb_guc_can_read_metadata(rast raster)
RETURNS boolean
AS $$
BEGIN
	PERFORM ST_BandFileSize(rast, 1);
	RETURN true;
EXCEPTION WHEN OTHERS THEN
	RETURN false;
END;
$$ LANGUAGE plpgsql;

CREATE FUNCTION outdb_guc_can_read_pixel(rast raster)
RETURNS boolean
AS $$
BEGIN
	PERFORM ST_Value(rast, 1, 1, 1);
	RETURN true;
EXCEPTION WHEN OTHERS THEN
	RETURN false;
END;
$$ LANGUAGE plpgsql;

CREATE FUNCTION outdb_guc_addband_error(path text)
RETURNS text
AS $$
BEGIN
	PERFORM ST_AddBand(
		ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0),
		1, path, ARRAY[1]::int[]
	);
	RETURN 'ok';
EXCEPTION WHEN OTHERS THEN
	RETURN SQLERRM;
END;
$$ LANGUAGE plpgsql;

CREATE FUNCTION outdb_guc_setbandpath_error(rast raster, path text)
RETURNS text
AS $$
BEGIN
	PERFORM ST_SetBandPath(rast, 1, path, 1, FALSE);
	RETURN 'ok';
EXCEPTION WHEN OTHERS THEN
	RETURN SQLERRM;
END;
$$ LANGUAGE plpgsql;

DO $$
BEGIN
	PERFORM postgis_raster_lib_version();
END;
$$;

CREATE ROLE outdb_guc_regression_guest;
GRANT SELECT ON raster_outdb_template TO outdb_guc_regression_guest;
GRANT EXECUTE ON FUNCTION outdb_guc_can_read_metadata(raster) TO outdb_guc_regression_guest;
GRANT EXECUTE ON FUNCTION outdb_guc_can_read_pixel(raster) TO outdb_guc_regression_guest;
GRANT EXECUTE ON FUNCTION outdb_guc_addband_error(text) TO outdb_guc_regression_guest;
GRANT EXECUTE ON FUNCTION outdb_guc_setbandpath_error(raster, text) TO outdb_guc_regression_guest;

SET postgis.gdal_enabled_drivers = 'GTiff';
RESET postgis.enable_outdb_rasters;
SHOW postgis.enable_outdb_rasters;
SET ROLE outdb_guc_regression_guest;
SELECT 'off_metadata', outdb_guc_can_read_metadata(rast)
FROM raster_outdb_template WHERE rid = 1;
SELECT 'off_pixel', outdb_guc_can_read_pixel(rast)
FROM raster_outdb_template WHERE rid = 1;
SELECT 'off_indb_pixel', (
	ST_Value(
		ST_AddBand(
			ST_MakeEmptyRaster(1, 1, 0, 0, 1, -1, 0, 0, 0),
			1, '8BUI', 7, 0
		),
		1, 1, 1
	) = 7
);
SELECT 'off_addband_outdb', outdb_guc_addband_error('/nonexistent/path/outdb_guc.tif');
SELECT 'off_setbandpath', outdb_guc_setbandpath_error(rast, '/nonexistent/path/outdb_guc.tif')
FROM raster_outdb_template WHERE rid = 1;

RESET ROLE;
SET postgis.enable_outdb_rasters = true;
SET ROLE outdb_guc_regression_guest;
SELECT 'on_metadata', outdb_guc_can_read_metadata(rast)
FROM raster_outdb_template WHERE rid = 1;
SELECT 'on_pixel', outdb_guc_can_read_pixel(rast)
FROM raster_outdb_template WHERE rid = 1;
SELECT 'on_addband_outdb', outdb_guc_addband_error('/nonexistent/path/outdb_guc.tif');
SELECT 'on_setbandpath', outdb_guc_setbandpath_error(rast, '/nonexistent/path/outdb_guc.tif')
FROM raster_outdb_template WHERE rid = 1;

RESET ROLE;
RESET postgis.enable_outdb_rasters;
SHOW postgis.enable_outdb_rasters;
SET ROLE outdb_guc_regression_guest;
SELECT 'reset_metadata', outdb_guc_can_read_metadata(rast)
FROM raster_outdb_template WHERE rid = 1;
SELECT 'reset_pixel', outdb_guc_can_read_pixel(rast)
FROM raster_outdb_template WHERE rid = 1;

RESET ROLE;
BEGIN;
SET postgis.enable_outdb_rasters = true;
SHOW postgis.enable_outdb_rasters;
ROLLBACK;
SHOW postgis.enable_outdb_rasters;
SET ROLE outdb_guc_regression_guest;
SELECT 'rollback_metadata', outdb_guc_can_read_metadata(rast)
FROM raster_outdb_template WHERE rid = 1;
SELECT 'rollback_pixel', outdb_guc_can_read_pixel(rast)
FROM raster_outdb_template WHERE rid = 1;

-- A VRT bytea names a file that GDAL reads from the server.
RESET ROLE;
SET postgis.enable_outdb_rasters = true;
SET postgis.gdal_enabled_drivers = 'GTiff VRT';
CREATE TEMP TABLE outdb_guc_vrt AS
SELECT convert_to(
	'<VRTDataset rasterXSize="90" rasterYSize="50"><VRTRasterBand dataType="Byte" band="1">'
	|| '<SimpleSource><SourceFilename relativeToVRT="0">' || ST_BandPath(rast, 1)
	|| '</SourceFilename><SourceBand>1</SourceBand></SimpleSource></VRTRasterBand></VRTDataset>',
	'UTF8'
) AS vrt, ST_Value(rast, 1, 1, 1) AS source_pixel
FROM raster_outdb_template WHERE rid = 1;
CREATE FUNCTION pg_temp.outdb_guc_vrt_result(vrt bytea, source_pixel double precision)
RETURNS text
AS $$
BEGIN
	RETURN (ST_Value(ST_FromGDALRaster(vrt), 1, 1, 1) = source_pixel)::text;
EXCEPTION WHEN OTHERS THEN
	RETURN SQLERRM;
END;
$$ LANGUAGE plpgsql;
SET postgis.enable_outdb_rasters = false;
SELECT 'vrt_outdb_off', pg_temp.outdb_guc_vrt_result(vrt, source_pixel) FROM outdb_guc_vrt;
SET postgis.enable_outdb_rasters = true;
SELECT 'vrt_outdb_on', pg_temp.outdb_guc_vrt_result(vrt, source_pixel) FROM outdb_guc_vrt;
SET postgis.gdal_enabled_drivers = 'GTiff';
SELECT 'vrt_not_enabled', pg_temp.outdb_guc_vrt_result(vrt, source_pixel) FROM outdb_guc_vrt;
DROP TABLE outdb_guc_vrt;

RESET ROLE;
SET postgis.enable_outdb_rasters = true;
REVOKE SELECT ON raster_outdb_template FROM outdb_guc_regression_guest;
REVOKE EXECUTE ON FUNCTION outdb_guc_can_read_metadata(raster) FROM outdb_guc_regression_guest;
REVOKE EXECUTE ON FUNCTION outdb_guc_can_read_pixel(raster) FROM outdb_guc_regression_guest;
REVOKE EXECUTE ON FUNCTION outdb_guc_addband_error(text) FROM outdb_guc_regression_guest;
REVOKE EXECUTE ON FUNCTION outdb_guc_setbandpath_error(raster, text) FROM outdb_guc_regression_guest;
DROP FUNCTION outdb_guc_can_read_metadata(raster);
DROP FUNCTION outdb_guc_can_read_pixel(raster);
DROP FUNCTION outdb_guc_addband_error(text);
DROP FUNCTION outdb_guc_setbandpath_error(raster, text);
DROP ROLE outdb_guc_regression_guest;

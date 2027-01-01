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
DO $$
BEGIN
	PERFORM ST_Resize(
		ST_AddBand(ST_MakeEmptyRaster(2, 2, 10, 20, 1, -1, 0.1, 0.1, 0), 1, '8BUI', 1, 0),
		65536, 1, 'Bilinear'
	);
	RAISE EXCEPTION 'expected warp dimension error';
EXCEPTION WHEN OTHERS THEN
	IF SQLERRM NOT LIKE '%65535 x 65535%' THEN RAISE; END IF;
END $$;
SELECT 'vrt_not_leaked_after_warp_error',
       NOT EXISTS (SELECT 1 FROM ST_GDALDrivers() WHERE short_name = 'VRT'),
       pg_temp.outdb_guc_vrt_result(vrt, source_pixel)
FROM outdb_guc_vrt;
DROP TABLE outdb_guc_vrt;

RESET ROLE;
SET postgis.enable_outdb_rasters = true;
-- out-db creation honours the GDAL driver allow-list
SET postgis.gdal_enabled_drivers = 'GTiff VSICURL';
SET postgis.gdal_enabled_drivers = 'DISABLE_ALL';
SELECT 'drv_disabled_addband_outdb', outdb_guc_addband_error('/nonexistent/path/outdb_guc.tif');
SELECT 'drv_disabled_setbandpath', outdb_guc_setbandpath_error(rast, '/nonexistent/path/outdb_guc.tif')
FROM raster_outdb_template WHERE rid = 1;
SET postgis.gdal_enabled_drivers = 'GTiff';
SELECT 'drv_novsicurl_addband_outdb', outdb_guc_addband_error('/vsicurl/http://example.invalid/outdb_guc.tif');
SELECT 'drv_novsicurl_setbandpath', outdb_guc_setbandpath_error(rast, '/vsicurl/http://example.invalid/outdb_guc.tif')
FROM raster_outdb_template WHERE rid = 1;
SET postgis.gdal_enabled_drivers = 'GTiff';
SELECT 'drv_enabled_addband_outdb', outdb_guc_addband_error('/nonexistent/path/outdb_guc.tif');
SELECT 'drv_enabled_setbandpath', outdb_guc_setbandpath_error(rast, '/nonexistent/path/outdb_guc.tif')
FROM raster_outdb_template WHERE rid = 1;

-- Refuse missing local files before GDAL parses driver-specific filenames.
SET postgis.gdal_enabled_drivers = 'ENABLE_ALL';
SELECT 'missing_local_outdb', outdb_guc_setbandpath_error(rast, '/nonexistent/x.tif')
FROM raster_outdb_template WHERE rid = 1;
SELECT 'missing_hdf5_outdb', outdb_guc_setbandpath_error(rast, 'HDF5:/nonexistent/%s0:x')
FROM raster_outdb_template WHERE rid = 1;
-- A subdataset name of an existing file still opens, with any GDAL version
SELECT 'existing_subdataset_outdb',
	outdb_guc_setbandpath_error(rast, 'GTIFF_DIR:1:' || ST_BandPath(rast, 1))
FROM raster_outdb_template WHERE rid = 1;
SELECT 'hdf5_format_string_outdb', position(
	'rt_band_new_offline_from_path: Cannot open offline raster:' in
	outdb_guc_setbandpath_error(rast, 'HDF5:%s0: ')
) > 0
FROM raster_outdb_template WHERE rid = 1;
SET postgis.gdal_enabled_drivers = 'GTiff';
SELECT 'empty_path_missing_file',
       CASE WHEN outdb_guc_setbandpath_error(rast, '') LIKE
                      'rt_util_gdal_open: Cannot open VSICURL file. VSICURL disabled%'
            THEN true
            ELSE position('rt_band_new_offline_from_path: Cannot open offline raster:' in
                           outdb_guc_setbandpath_error(rast, '')) > 0
       END
FROM raster_outdb_template WHERE rid = 1;

-- the allow-list matches virtual file system handlers as path components
SET postgis.gdal_enabled_drivers = 'GTiff';
SELECT 'path_vsimem_in_url', outdb_guc_addband_error('/vsicurl/http://example.invalid/vsimem/outdb_guc.tif');
SELECT 'path_vsimem_in_query', outdb_guc_addband_error('/vsicurl/http://example.invalid/outdb_guc.tif?x=/vsimem');
SELECT 'path_vsizip_vsicurl', outdb_guc_addband_error('/vsizip//vsicurl/http://example.invalid/outdb_guc.zip/a.tif');
SELECT 'path_vsis3', outdb_guc_addband_error('/vsis3/outdb-guc-bucket/outdb_guc.tif');
SELECT 'path_http_url', outdb_guc_addband_error('http://example.invalid/outdb_guc.tif');
SET postgis.gdal_enabled_drivers = 'GTiff VSICURL';
SELECT 'path_local_vsi_dir', outdb_guc_addband_error('/nonexistent/vsidata/outdb_guc.tif');
SELECT 'path_local_vsizip', outdb_guc_addband_error('/vsizip//nonexistent/outdb_guc.zip/a.tif');
SELECT 'path_local_vsimem', outdb_guc_addband_error('/vsimem/outdb_guc.tif');
SET postgis.gdal_enabled_drivers = 'GTiff VSICURL';
SET postgis.gdal_enabled_drivers = 'GTiff';

-- file size and timestamp lookups honour the allow-list too
SET postgis.gdal_enabled_drivers = 'ENABLE_ALL';
CREATE TEMP TABLE outdb_guc_remote AS
SELECT replace(
	lower(rast::text),
	encode(convert_to(ST_BandPath(rast, 1), 'UTF8'), 'hex'),
	encode(convert_to('/vsicurl/http://example.invalid/outdb_guc.tif', 'UTF8'), 'hex')
)::raster AS rast
FROM raster_outdb_template WHERE rid = 1;
SELECT 'remote_path', ST_BandPath(rast, 1) FROM outdb_guc_remote;
CREATE TEMP TABLE outdb_guc_remote_variants AS
SELECT 'vsicurl'::text AS path_kind, rast FROM outdb_guc_remote
UNION ALL
SELECT 'http', replace(lower(rast::text), encode(convert_to('/vsicurl/http://example.invalid/outdb_guc.tif', 'UTF8'), 'hex'), encode(convert_to('http://example.invalid/outdb_guc.tif', 'UTF8'), 'hex'))::raster
FROM outdb_guc_remote
UNION ALL
SELECT 'vsizip_vsicurl', replace(lower(rast::text), encode(convert_to('/vsicurl/http://example.invalid/outdb_guc.tif', 'UTF8'), 'hex'), encode(convert_to('/vsizip//vsicurl/http://example.invalid/outdb_guc.zip/a.tif', 'UTF8'), 'hex'))::raster
FROM outdb_guc_remote;

CREATE FUNCTION pg_temp.outdb_guc_file_size_error(rast raster)
RETURNS text
AS $$
BEGIN
	PERFORM ST_BandFileSize(rast, 1);
	RETURN 'ok';
EXCEPTION WHEN OTHERS THEN
	RETURN SQLERRM;
END;
$$ LANGUAGE plpgsql;
CREATE FUNCTION pg_temp.outdb_guc_file_timestamp_error(rast raster)
RETURNS text
AS $$
BEGIN
	PERFORM ST_BandFileTimestamp(rast, 1);
	RETURN 'ok';
EXCEPTION WHEN OTHERS THEN
	RETURN SQLERRM;
END;
$$ LANGUAGE plpgsql;
SET postgis.gdal_enabled_drivers = 'GTiff VSICURL';
SET postgis.gdal_enabled_drivers = 'GTiff';
SHOW postgis.gdal_enabled_drivers;
SELECT path_kind, pg_temp.outdb_guc_file_size_error(rast) LIKE '%VSICURL disabled%' AS size_refused, pg_temp.outdb_guc_file_timestamp_error(rast) LIKE '%VSICURL disabled%' AS timestamp_refused FROM outdb_guc_remote_variants ORDER BY path_kind;
SELECT 'meta_no_vsicurl', bool_and(coalesce(filesize, 0) = 0 AND coalesce(filetimestamp, 0) = 0) FROM outdb_guc_remote_variants, LATERAL ST_BandMetaData(rast, 1);
SELECT 'size_cached_vsicurl', pg_temp.outdb_guc_file_size_error(replace(lower(rast::text), encode(convert_to('/vsicurl/http://example.invalid/outdb_guc.tif', 'UTF8'), 'hex'), encode(convert_to('/vsicached?file=/vsicurl/http://example.invalid/outdb_guc.tif', 'UTF8'), 'hex'))::raster) FROM outdb_guc_remote;
SELECT 'timestamp_cached_vsicurl', pg_temp.outdb_guc_file_timestamp_error(replace(lower(rast::text), encode(convert_to('/vsicurl/http://example.invalid/outdb_guc.tif', 'UTF8'), 'hex'), encode(convert_to('/vsicached?file=/vsicurl/http://example.invalid/outdb_guc.tif', 'UTF8'), 'hex'))::raster) FROM outdb_guc_remote;
SET postgis.gdal_enabled_drivers = 'DISABLE_ALL';
SELECT 'size_disable_all', pg_temp.outdb_guc_file_size_error(rast) FROM outdb_guc_remote;
SELECT 'timestamp_disable_all', pg_temp.outdb_guc_file_timestamp_error(rast) FROM outdb_guc_remote;
SELECT 'meta_disable_all', filesize IS NULL OR filesize = 0 FROM ST_BandMetaData((SELECT rast FROM outdb_guc_remote), 1);
-- A local out-db file can be stat'ed whatever the driver list says.
SELECT 'size_local_disable_all', pg_temp.outdb_guc_file_size_error(rast) FROM raster_outdb_template WHERE rid = 1;
SELECT 'timestamp_local_disable_all', pg_temp.outdb_guc_file_timestamp_error(rast) FROM raster_outdb_template WHERE rid = 1;
SELECT 'meta_local_disable_all', filesize > 0 FROM ST_BandMetaData((SELECT rast FROM raster_outdb_template WHERE rid = 1), 1);
SET postgis.gdal_enabled_drivers = 'GTiff';
SELECT 'size_local_gtiff', pg_temp.outdb_guc_file_size_error(rast) FROM raster_outdb_template WHERE rid = 1;
SELECT 'timestamp_local_gtiff', pg_temp.outdb_guc_file_timestamp_error(rast) FROM raster_outdb_template WHERE rid = 1;

-- Local archive metadata is available with the ordinary GTiff allow-list.
SET postgis.gdal_enabled_drivers = 'GTiff VSICURL';
CREATE TEMP TABLE outdb_guc_local_zip AS
SELECT ST_AddBand(
	ST_MakeEmptyRaster(90, 50, 0., 0., 1, -1, 0, 0, 0),
	1, ('/vsizip/' || :'regdir' || '/../raster/test/regress/loader/testraster.zip/testraster.tif')::text,
	ARRAY[1]::int[]
) AS rast;
SELECT 'local_zip_metadata_with_vsi', filesize > 0 AND filetimestamp > 0
FROM outdb_guc_local_zip, LATERAL ST_BandMetaData(rast);
SET postgis.gdal_enabled_drivers = 'GTiff';
-- GDAL 3.5 cannot prove a local archive is not a nested remote VSI path.
SELECT 'local_zip_metadata_matches_policy',
       COALESCE(filesize > 0 AND filetimestamp > 0, false) =
       (split_part(gdal.version, '.', 1)::integer > 3 OR
        (split_part(gdal.version, '.', 1)::integer = 3 AND
         split_part(gdal.version, '.', 2)::integer >= 6))
FROM outdb_guc_local_zip,
     LATERAL ST_BandMetaData(rast),
     LATERAL (SELECT split_part(postgis_gdal_version(), ' ', 2) AS version) AS gdal;
DROP TABLE outdb_guc_local_zip;

SET postgis.gdal_enabled_drivers = 'GTiff VSICURL';
CREATE TEMP TABLE outdb_guc_local_zip_member AS
SELECT ST_AddBand(
	ST_MakeEmptyRaster(90, 50, 0., 0., 1, -1, 0, 0, 0),
	1, ('/vsizip/' || :'regdir' || '/../raster/test/regress/loader/testraster.zip/vsicurl/testraster.tif')::text,
	ARRAY[1]::int[]
) AS rast;
SET postgis.gdal_enabled_drivers = 'GTiff VSICURL';
SELECT 'local_zip_member_metadata_with_vsi', filesize > 0 AND filetimestamp > 0
FROM outdb_guc_local_zip_member, LATERAL ST_BandMetaData(rast);
SET postgis.gdal_enabled_drivers = 'GTiff VSICURL';
SELECT 'local_zip_member_metadata', filesize > 0 AND filetimestamp > 0
FROM outdb_guc_local_zip_member, LATERAL ST_BandMetaData(rast);
DROP TABLE outdb_guc_local_zip_member;

DROP TABLE outdb_guc_remote_variants;
DROP TABLE outdb_guc_remote;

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

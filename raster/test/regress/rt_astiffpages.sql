SET postgis.gdal_enabled_drivers = 'GTiff';

-- Read classic TIFF directory offsets independent of byte order.
CREATE FUNCTION pg_temp.tiff_uint(data bytea, offset_from_zero int, bytes int)
RETURNS int LANGUAGE sql IMMUTABLE STRICT AS $$
  SELECT sum(get_byte(data, offset_from_zero + i) <<
    (8 * CASE get_byte(data, 0) WHEN 73 THEN i ELSE bytes - 1 - i END))::int
  FROM generate_series(0, bytes - 1) i
$$;

DO $$
DECLARE
  base raster := ST_MakeEmptyRaster(2, 2, 10, 20, 1, -1, 0, 0, 4326);
  january raster := ST_AddBand(base, '16BSI'::text, 11, -9999);
  february raster := ST_AddBand(ST_MakeEmptyRaster(3, 1, 30, 20, 1, -1, 0, 0, 4326),
                                '16BSI'::text, 22, -7777);
  observations raster[] := ARRAY[january, NULL::raster, february];
  markers record;
  two_bands raster;
  data bytea;
  first_directory int;
  second_pointer int;
  page raster;
BEGIN
  IF (regexp_match(postgis_gdal_version(), '([0-9]+)'))[1]::int < 3 THEN
    BEGIN
      PERFORM ST_AsTIFFPages(observations);
      RAISE EXCEPTION 'Expected old GDAL to reject GeoTIFF pages';
    EXCEPTION WHEN OTHERS THEN
      IF SQLERRM <> 'ST_AsTIFFPages requires GDAL 3.0 or later' THEN
        RAISE;
      END IF;
    END;
    RETURN;
  END IF;

  data := ST_AsTIFFPages(observations);
  page := ST_FromGDALRaster(data);
  IF ROW(ST_Width(page), ST_Height(page), ST_UpperLeftX(page), ST_SRID(page),
         ST_BandNoDataValue(page), ST_Value(page, 1, 1))
     IS DISTINCT FROM ROW(2, 2, 10::float8, 4326, -9999::float8, 11::float8) THEN
    RAISE EXCEPTION 'Unexpected first GeoTIFF page';
  END IF;

  first_directory := pg_temp.tiff_uint(data, 4, 4);
  second_pointer := first_directory + 2 + 12 * pg_temp.tiff_uint(data, first_directory, 2);
  -- Point a copy of the TIFF header at the second image directory.
  page := ST_FromGDALRaster(overlay(data placing
           substring(data from second_pointer + 1 for 4) from 5 for 4));
  IF ROW(ST_Width(page), ST_Height(page), ST_UpperLeftX(page), ST_SRID(page),
         ST_BandNoDataValue(page), ST_Value(page, 1, 1))
     IS DISTINCT FROM ROW(3, 1, 30::float8, 4326, -7777::float8, 22::float8) THEN
    RAISE EXCEPTION 'Unexpected second GeoTIFF page';
  END IF;

  FOR markers IN SELECT * FROM (VALUES
    (44::float8, NULL::float8), (NULL, 44), (10, 44)
  ) AS bad(nd1, nd2)
  LOOP
    two_bands := ST_AddBand(ST_AddBand(base, '8BUI'::text, 10, markers.nd1),
                            '8BUI'::text, 44, markers.nd2);
    BEGIN
      PERFORM ST_AsTIFFPages(ARRAY[january, two_bands]);
      RAISE EXCEPTION 'Expected different band NoData values to be rejected';
    EXCEPTION WHEN OTHERS THEN
      IF SQLERRM <> 'ST_AsTIFFPages requires the same NoData value or no NoData for all bands in each page' THEN
        RAISE;
      END IF;
    END;
  END LOOP;

  FOR markers IN SELECT * FROM (VALUES
    (44::float8), (NULL), ('NaN'::float8)
  ) AS good(nd)
  LOOP
    two_bands := ST_AddBand(ST_AddBand(base, '32BF'::text, 10, markers.nd),
                            '32BF'::text, 55, markers.nd);
    page := ST_FromGDALRaster(ST_AsTIFFPages(ARRAY[two_bands]));
    IF ROW(ST_BandNoDataValue(page, 1), ST_BandNoDataValue(page, 2),
           ST_Value(page, 1, 1, 1), ST_Value(page, 2, 1, 1))
       IS DISTINCT FROM ROW(markers.nd, markers.nd, 10::float8, 55::float8) THEN
      RAISE EXCEPTION 'Shared or absent NoData did not roundtrip';
    END IF;
  END LOOP;

  -- Different PostGIS pixel types can share the same GDAL data type.
  two_bands := ST_AddBand(ST_AddBand(base, '1BB'::text, 1, 0), '8BUI'::text, 155, 0);
  page := ST_FromGDALRaster(ST_AsTIFFPages(ARRAY[two_bands]));
  IF ROW(ST_BandPixelType(page, 1), ST_BandPixelType(page, 2),
         ST_Value(page, 1, 1, 1), ST_Value(page, 2, 1, 1))
     IS DISTINCT FROM ROW('8BUI'::text, '8BUI'::text, 1::float8, 155::float8) THEN
    RAISE EXCEPTION 'Bands with the same GDAL data type did not roundtrip';
  END IF;
END
$$;

SELECT ST_AsTIFFPages(ARRAY[]::raster[]) IS NULL,
       ST_AsTIFFPages(ARRAY[NULL::raster]) IS NULL,
       ST_AsTIFFPages(NULL::raster[]) IS NULL;
SELECT ST_AsTIFFPages(ARRAY[[NULL::raster], [NULL::raster]]);
RESET postgis.gdal_enabled_drivers;

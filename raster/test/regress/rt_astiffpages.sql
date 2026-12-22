SET postgis.gdal_enabled_drivers = 'GTiff';

-- Read classic TIFF directory integers independent of byte order.
CREATE FUNCTION pg_temp.tiff_uint(data bytea, offset_from_zero int, bytes int)
RETURNS int LANGUAGE sql IMMUTABLE STRICT AS $$
  SELECT sum(get_byte(data, offset_from_zero + i) <<
    (8 * CASE get_byte(data, 0) WHEN 73 THEN i ELSE bytes - 1 - i END))::int
  FROM generate_series(0, bytes - 1) i
$$;

-- Count TIFF IFDs and extract page idx (1-based) by pointing the header at that IFD.
CREATE FUNCTION pg_temp.tiff_page_count(data bytea)
RETURNS int LANGUAGE plpgsql IMMUTABLE STRICT AS $$
DECLARE
  dir int := pg_temp.tiff_uint(data, 4, 4);
  cnt int := 0;
BEGIN
  WHILE dir <> 0 LOOP
    cnt := cnt + 1;
    dir := pg_temp.tiff_uint(data, dir + 2 + 12 * pg_temp.tiff_uint(data, dir, 2), 4);
  END LOOP;
  RETURN cnt;
END
$$;

CREATE FUNCTION pg_temp.tiff_page(data bytea, target_idx int)
RETURNS raster LANGUAGE plpgsql IMMUTABLE STRICT AS $$
DECLARE
  dir int := pg_temp.tiff_uint(data, 4, 4);
  idx int := 1;
  next_ptr int;
BEGIN
  WHILE dir <> 0 AND idx < target_idx LOOP
    next_ptr := dir + 2 + 12 * pg_temp.tiff_uint(data, dir, 2);
    dir := pg_temp.tiff_uint(data, next_ptr, 4);
    idx := idx + 1;
  END LOOP;
  IF dir = 0 THEN
    RAISE EXCEPTION 'GeoTIFF page % not found', target_idx;
  END IF;
  RETURN ST_FromGDALRaster(overlay(data placing
    set_byte(set_byte(set_byte(set_byte(decode('00000000', 'hex'),
      CASE get_byte(data, 0) WHEN 73 THEN 0 ELSE 3 END, dir & 255),
      CASE get_byte(data, 0) WHEN 73 THEN 1 ELSE 2 END, (dir >> 8) & 255),
      CASE get_byte(data, 0) WHEN 73 THEN 2 ELSE 1 END, (dir >> 16) & 255),
      CASE get_byte(data, 0) WHEN 73 THEN 3 ELSE 0 END, (dir >> 24) & 255)
    from 5 for 4));
END
$$;

DO $$
DECLARE
  base raster := ST_MakeEmptyRaster(2, 2, 10, 20, 1, -1, 0, 0, 4326);
  january raster := ST_AddBand(base, '16BSI'::text, 11, -9999);
  february raster := ST_AddBand(
    ST_AddBand(ST_MakeEmptyRaster(3, 1, 30, 20, 2, -2, 0, 0, 3857), '16BSI'::text, 22, -7777),
    '16BSI'::text, 33, -7777);
  big_uncomp bytea;
  big_deflate bytea;
  wide raster := ST_AddBand(ST_MakeEmptyRaster(64, 64, 0, 0, 1, -1, 0, 0, 4326), '16BSI'::text, 42, -9999);
  wide2 raster := ST_AddBand(ST_MakeEmptyRaster(64, 64, 100, 0, 1, -1, 0, 0, 4326), '16BSI'::text, 99, -9999);
  markers record;
  two_bands raster;
  data bytea;
  page raster;
BEGIN
  IF (regexp_match(postgis_gdal_version(), '([0-9]+)'))[1]::int < 3 THEN
    BEGIN
      PERFORM ST_AsTIFFPages(r ORDER BY seq)
      FROM (VALUES (1, january), (2, february)) AS t(seq, r);
      RAISE EXCEPTION 'Expected old GDAL to reject GeoTIFF pages';
    EXCEPTION WHEN OTHERS THEN
      IF SQLERRM <> 'ST_AsTIFFPages requires GDAL 3.0 or later' THEN
        RAISE;
      END IF;
    END;
    RETURN;
  END IF;

  -- Ordered aggregation with NULL skipping and heterogeneous grids/SRIDs/band counts.
  SELECT ST_AsTIFFPages(r ORDER BY seq) INTO data
  FROM (VALUES
    (3, february),
    (2, NULL::raster),
    (1, january)
  ) AS t(seq, r);

  IF pg_temp.tiff_page_count(data) <> 2 THEN
    RAISE EXCEPTION 'Expected 2 GeoTIFF pages, got %', pg_temp.tiff_page_count(data);
  END IF;

  page := pg_temp.tiff_page(data, 1);
  IF ROW(ST_Width(page), ST_Height(page), ST_NumBands(page), ST_UpperLeftX(page),
         ST_SRID(page), ST_BandNoDataValue(page), ST_Value(page, 1, 1))
     IS DISTINCT FROM ROW(2, 2, 1, 10::float8, 4326, -9999::float8, 11::float8) THEN
    RAISE EXCEPTION 'Unexpected first GeoTIFF page';
  END IF;

  page := pg_temp.tiff_page(data, 2);
  IF ROW(ST_Width(page), ST_Height(page), ST_NumBands(page), ST_UpperLeftX(page),
         ST_SRID(page), ST_BandNoDataValue(page, 1), ST_Value(page, 1, 1, 1), ST_Value(page, 2, 1, 1))
     IS DISTINCT FROM ROW(3, 1, 2, 30::float8, 3857, -7777::float8, 22::float8, 33::float8) THEN
    RAISE EXCEPTION 'Unexpected second GeoTIFF page';
  END IF;

  -- Creation options (COMPRESS=DEFLATE, PREDICTOR=2) and ignoring conflicting APPEND_SUBDATASET.
  SELECT ST_AsTIFFPages(r ORDER BY seq) INTO big_uncomp
  FROM (VALUES (1, wide), (2, wide2)) AS t(seq, r);
  SELECT ST_AsTIFFPages(r, ARRAY['COMPRESS=DEFLATE', 'PREDICTOR=2', 'APPEND_SUBDATASET=NO'] ORDER BY seq) INTO big_deflate
  FROM (VALUES (1, wide), (2, wide2)) AS t(seq, r);

  IF pg_temp.tiff_page_count(big_deflate) <> 2 OR octet_length(big_deflate) >= octet_length(big_uncomp) THEN
    RAISE EXCEPTION 'Expected DEFLATE GeoTIFF pages to compress smaller (% vs %)',
      octet_length(big_deflate), octet_length(big_uncomp);
  END IF;
  IF ROW(ST_Value(pg_temp.tiff_page(big_deflate, 1), 1, 1, 1),
         ST_Value(pg_temp.tiff_page(big_deflate, 2), 1, 1, 1))
     IS DISTINCT FROM ROW(42::float8, 99::float8) THEN
    RAISE EXCEPTION 'Compressed GeoTIFF pages did not roundtrip';
  END IF;

  -- Error mid-stream (row 2 invalid NoData after row 1 wrote to /vsimem/) recovers cleanly.
  FOR markers IN SELECT * FROM (VALUES
    (44::float8, NULL::float8), (NULL, 44), (10, 44)
  ) AS bad(nd1, nd2)
  LOOP
    two_bands := ST_AddBand(ST_AddBand(base, '8BUI'::text, 10, markers.nd1),
                            '8BUI'::text, 44, markers.nd2);
    BEGIN
      PERFORM ST_AsTIFFPages(r ORDER BY seq)
      FROM (VALUES (1, january), (2, two_bands)) AS t(seq, r);
      RAISE EXCEPTION 'Expected different band NoData values to be rejected';
    EXCEPTION WHEN OTHERS THEN
      IF SQLERRM <> 'ST_AsTIFFPages requires the same NoData value or no NoData for all bands in each page' THEN
        RAISE;
      END IF;
    END;
  END LOOP;

  -- Verify clean recovery after errors.
  SELECT ST_AsTIFFPages(r ORDER BY seq) INTO data
  FROM (VALUES (1, january), (2, february)) AS t(seq, r);
  IF pg_temp.tiff_page_count(data) <> 2 THEN
    RAISE EXCEPTION 'Recovery after error failed';
  END IF;

  FOR markers IN SELECT * FROM (VALUES
    (44::float8), (NULL), ('NaN'::float8)
  ) AS good(nd)
  LOOP
    two_bands := ST_AddBand(ST_AddBand(base, '32BF'::text, 10, markers.nd),
                            '32BF'::text, 55, markers.nd);
    SELECT ST_AsTIFFPages(r) INTO data FROM (VALUES (two_bands)) AS t(r);
    page := ST_FromGDALRaster(data);
    IF ROW(ST_BandNoDataValue(page, 1), ST_BandNoDataValue(page, 2),
           ST_Value(page, 1, 1, 1), ST_Value(page, 2, 1, 1))
       IS DISTINCT FROM ROW(markers.nd, markers.nd, 10::float8, 55::float8) THEN
      RAISE EXCEPTION 'Shared or absent NoData did not roundtrip';
    END IF;
  END LOOP;

  -- Different PostGIS pixel types can share the same GDAL data type.
  two_bands := ST_AddBand(ST_AddBand(base, '1BB'::text, 1, 0), '8BUI'::text, 155, 0);
  SELECT ST_AsTIFFPages(r) INTO data FROM (VALUES (two_bands)) AS t(r);
  page := ST_FromGDALRaster(data);
  IF ROW(ST_BandPixelType(page, 1), ST_BandPixelType(page, 2),
         ST_Value(page, 1, 1, 1), ST_Value(page, 2, 1, 1))
     IS DISTINCT FROM ROW('8BUI'::text, '8BUI'::text, 1::float8, 155::float8) THEN
    RAISE EXCEPTION 'Bands with the same GDAL data type did not roundtrip';
  END IF;
END
$$;

-- GROUP BY and WINDOW evaluation.
WITH inputs(grp, seq, rast) AS (
  VALUES
    ('a', 2, ST_AddBand(ST_MakeEmptyRaster(2, 2, 10, 20, 1, -1, 0, 0, 4326), '16BSI'::text, 12, -9999)),
    ('a', 1, ST_AddBand(ST_MakeEmptyRaster(2, 2, 10, 20, 1, -1, 0, 0, 4326), '16BSI'::text, 11, -9999)),
    ('b', 1, ST_AddBand(ST_MakeEmptyRaster(3, 1, 30, 20, 1, -1, 0, 0, 4326), '16BSI'::text, 21, -9999))
)
SELECT grp,
       pg_temp.tiff_page_count(ST_AsTIFFPages(rast ORDER BY seq)) AS pages,
       ST_Value(pg_temp.tiff_page(ST_AsTIFFPages(rast ORDER BY seq), 1), 1, 1) AS p1_val
FROM inputs
GROUP BY grp
ORDER BY grp;

WITH inputs(seq, rast) AS (
  VALUES
    (1, ST_AddBand(ST_MakeEmptyRaster(2, 2, 10, 20, 1, -1, 0, 0, 4326), '16BSI'::text, 11, -9999)),
    (2, NULL::raster),
    (3, ST_AddBand(ST_MakeEmptyRaster(3, 1, 30, 20, 1, -1, 0, 0, 4326), '16BSI'::text, 22, -9999))
), win AS (
  SELECT seq, ST_AsTIFFPages(rast) OVER (ORDER BY seq) AS tiff
  FROM inputs
)
SELECT seq,
       pg_temp.tiff_page_count(tiff) AS pages,
       ST_Value(pg_temp.tiff_page(tiff, pg_temp.tiff_page_count(tiff)), 1, 1) AS last_val
FROM win
ORDER BY seq;

-- Empty input set and all-NULL input rows return NULL.
SELECT (SELECT ST_AsTIFFPages(r) FROM (VALUES (NULL::raster)) AS t(r)) IS NULL AS all_null,
       (SELECT ST_AsTIFFPages(r) FROM (VALUES (NULL::raster), (NULL::raster)) AS t(r)) IS NULL AS multi_null,
       (SELECT ST_AsTIFFPages(r) FROM (SELECT NULL::raster AS r WHERE false) AS empty_t) IS NULL AS empty_set;

-- 2-arg overload with NULL options works cleanly.
SELECT pg_temp.tiff_page_count(ST_AsTIFFPages(r, NULL::text[] ORDER BY seq)) AS null_opts_pages
FROM (VALUES
  (1, ST_AddBand(ST_MakeEmptyRaster(2, 2, 10, 20, 1, -1, 0, 0, 4326), '16BSI'::text, 11, -9999)),
  (2, ST_AddBand(ST_MakeEmptyRaster(3, 1, 30, 20, 1, -1, 0, 0, 4326), '16BSI'::text, 22, -9999))
) AS t(seq, r);

RESET postgis.gdal_enabled_drivers;

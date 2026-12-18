DROP TABLE IF EXISTS raster_pixelaspolygons;
CREATE TABLE raster_pixelaspolygons (
	rast raster
);
CREATE OR REPLACE FUNCTION make_test_raster()
	RETURNS void
	AS $$
	DECLARE
		width int := 10;
		height int := 10;
		x int;
		y int;
		rast raster;
	BEGIN
		rast := ST_MakeEmptyRaster(width, height, 0, 0, 1, -1, 0, 0, 0);
		rast := ST_AddBand(rast, 1, '32BUI', 0, 0);

		FOR x IN 1..width LOOP
			FOR y IN 1..height LOOP
				IF (x + y) % 2 = 1 THEN
					rast := ST_SetValue(rast, 1, x, y, x + y);
				END IF;
			END LOOP;
		END LOOP;

		INSERT INTO raster_pixelaspolygons VALUES (rast);

		RETURN;
	END;
	$$ LANGUAGE 'plpgsql';
SELECT make_test_raster();
DROP FUNCTION make_test_raster();

SELECT
	(pix).x,
	(pix).y,
	(pix).val,
	ST_AsText((pix).geom)
FROM (SELECT ST_PixelAsPolygons(rast) AS pix FROM raster_pixelaspolygons) foo
ORDER BY 1, 2, 4;

SELECT
	(pix).x,
	(pix).y,
	(pix).val,
	ST_AsText((pix).geom)
FROM (SELECT ST_PixelAsPolygons(ST_SetBandNoDataValue(rast, NULL)) AS pix FROM raster_pixelaspolygons) foo
ORDER BY 1, 2, 4;

SELECT
	(pix).x,
	(pix).y,
	(pix).val,
	ST_AsText((pix).geom)
FROM (SELECT ST_PixelAsPolygons(rast, NULL) AS pix FROM raster_pixelaspolygons) foo
ORDER BY 1, 2, 4;

SELECT
	(pix).x,
	(pix).y,
	(pix).val,
	ST_AsText((pix).geom)
FROM (SELECT ST_PixelAsPolygons(rast, 1, FALSE) AS pix FROM raster_pixelaspolygons) foo
ORDER BY 1, 2, 4;

SELECT ST_AsText(ST_PixelAsPolygon(rast, 1, 1)) FROM raster_pixelaspolygons;
SELECT ST_AsText(ST_PixelAsPolygon(rast, 1, 2)) FROM raster_pixelaspolygons;
SELECT ST_AsText(ST_PixelAsPolygon(rast, -1, -1)) FROM raster_pixelaspolygons;

-- Single-cell bounds with null band and valid/NODATA band cells
SELECT 'single-null-band', x, y, val IS NULL, ST_AsText(geom)
FROM raster_pixelaspolygons, LATERAL _ST_PixelAsPolygons(rast, NULL, 2, 3);
SELECT 'single-band-incl-nodata', x, y, val, ST_AsText(geom)
FROM raster_pixelaspolygons, LATERAL _ST_PixelAsPolygons(rast, 1, 1, 1, FALSE);
SELECT 'single-band-excl-nodata', count(*)
FROM raster_pixelaspolygons, LATERAL _ST_PixelAsPolygons(rast, 1, 1, 1, TRUE);

-- Sparse NODATA and multi-doubling capacity growth (20x20), plus all-NODATA empty result
WITH sparse AS (
	SELECT ST_SetValue(
		ST_SetValue(
			ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(20, 20, 0, 0, 1), '8BUI'::text, 0, 0), 1, 1, 1, 5),
			1, 10, 10, 7
		),
		1, 20, 20, 9
	) AS r
),
all_nodata AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 0, 1), '8BUI'::text, 0, 0) AS r
)
SELECT 'sparse-excl', count(*), sum(val) FROM sparse, LATERAL ST_PixelAsPolygons(r, 1, TRUE)
UNION ALL
SELECT 'sparse-incl', count(*), sum(val) FROM sparse, LATERAL ST_PixelAsPolygons(r, 1, FALSE)
UNION ALL
SELECT 'all-nodata', count(*), sum(val) FROM all_nodata, LATERAL ST_PixelAsPolygons(r, 1, TRUE);

DROP TABLE IF EXISTS raster_pixelaspolygons;

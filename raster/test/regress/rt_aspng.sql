WITH foo AS (
	SELECT postgis_raster_lib_version()
)
SELECT NULL FROM foo;
SET postgis.gdal_enabled_drivers = 'PNG';
SELECT ST_AsPNG(NULL) IS NULL;
SELECT CASE
	WHEN length(
		ST_AsPNG(
			ST_AddBand(ST_MakeEmptyRaster(200, 200, 10, 10, 2, 2, 0, 0), 1, '8BSI', 123, NULL)
		)
	) > 0
		THEN 1
	ELSE 0
END;
SELECT CASE
	WHEN length(
		ST_AsPNG(
			ST_AddBand(ST_MakeEmptyRaster(200, 200, 10, 10, 2, 2, 0, 0), 1, '8BUI', 123, NULL)
		)
	) > 0
		THEN 1
	ELSE 0
END;
SELECT CASE
	WHEN length(
		ST_AsPNG(
			ST_AddBand(ST_MakeEmptyRaster(200, 200, 10, 10, 2, 2, 0, 0), 1, '8BSI', -123, NULL)
		)
	) > 0
		THEN 1
	ELSE 0
END;
SELECT CASE
	WHEN length(
		ST_AsPNG(
			ST_AddBand(ST_MakeEmptyRaster(200, 200, 10, 10, 2, 2, 0, 0), 1, '8BUI', 254, NULL)
		)
	) > 0
		THEN 1
	ELSE 0
END;
SELECT CASE
	WHEN length(
		ST_AsPNG(
			ST_AddBand(
				ST_AddBand(
					ST_AddBand(
						ST_MakeEmptyRaster(200, 200, 10, 10, 2, 2, 0, 0)
						, 1, '8BSI', 1, -1
					)
					, 2, '8BSI', 11, -1
				)
				, 3, '8BSI', 111, -1
			),
			ARRAY['ZLEVEL=1']
		)
	) > 0
		THEN 1
	ELSE 0
END;
SELECT CASE
	WHEN length(
		ST_AsPNG(
			ST_AddBand(
				ST_AddBand(
					ST_AddBand(
						ST_MakeEmptyRaster(200, 200, 10, 10, 2, 2, 0, 0)
						, 1, '8BSI', 1, -1
					)
					, 2, '8BSI', 11, -1
				)
				, 3, '8BSI', 111, -1
			),
			ARRAY['ZLEVEL=9']
		)
	) > 0
		THEN 1
	ELSE 0
END;
SELECT CASE
	WHEN length(
		ST_AsPNG(
			ST_AddBand(
				ST_AddBand(
					ST_AddBand(
						ST_MakeEmptyRaster(200, 200, 10, 10, 2, 2, 0, 0)
						, 1, '8BSI', 1, 1
					)
					, 2, '8BSI', 11, 1
				)
				, 3, '8BSI', 111, 1
			),
			ARRAY['ZLEVEL=9']
		)
	) > 0
		THEN 1
	ELSE 0
END;
SELECT CASE
	WHEN length(
		ST_AsPNG(
			ST_AddBand(
				ST_AddBand(
					ST_MakeEmptyRaster(200, 200, 10, 10, 2, 2, 0, 0)
					, 1, '8BUI', 1, 1
				)
				, 2, '8BUI', 11, 1
			),
			ARRAY[1],
			6
		)
	) > 0
		THEN 1
	ELSE 0
END;
WITH r AS (
	SELECT ST_AddBand(
		ST_AddBand(
			ST_AddBand(
				ST_MakeEmptyRaster(200, 200, 10, 10, 2, 2, 0, 0)
				, 1, '8BUI', 1, 1
			)
			, 2, '8BUI', 11, 1
		)
		, 3, '8BUI', 111, 1
	) AS rast
)
SELECT CASE
	WHEN length(ST_AsPNG(rast, ARRAY[3,1], 6)) > 0
		AND ST_AsPNG(rast, ARRAY[3,1], 6) = ST_AsPNG(rast, 3, 6)
		THEN 1
	ELSE 0
END
FROM r;

-- PR !1534: PNG round-trip preserves transparent NODATA holes and opaque
-- hillshade NODATA fallback + valid zero/positive RGB values.
WITH src AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(4, 1, 0, 0, 1, -1, 0, 0, 0), 1, '16BSI', 0, -32768),
		1, 1, 1, ARRAY[[-32768, 0, 0, 20]]::double precision[][]
	) AS rast
), hs AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(4, 1, 0, 0, 1, -1, 0, 0, 0), 1, '32BF', -1, -1),
		1, 1, 1, ARRAY[[-1, -1, 220, 220]]::double precision[][]
	) AS rast
), colored AS (
	SELECT ST_ColorMap(rast, 1,
		E'20 120 130 140 255\n 0  80  90 100 255'
	) AS rast
	FROM src
), shaded AS (
	SELECT ST_FromGDALRaster(ST_AsPNG(ST_AddBand(NULL::raster, (
		SELECT array_agg(
			ST_SetBandNoDataValue(ST_MapAlgebra(
				ST_Band(c.rast, ch.b), 1, h.rast, 1,
				format('GREATEST(1, LEAST(255, round([rast1] * (%s + %s * ([rast2] / 255.0)))))', ch.a, ch.s),
				'8BUI', 'FIRST', NULL,
				format('GREATEST(1, LEAST(255, round([rast1] * %s)))', ch.fb)
			), NULL)
			ORDER BY ch.b
		)
		FROM (VALUES (1, 0.24, 0.92, 0.88), (2, 0.34, 0.82, 0.90), (3, 0.46, 0.68, 0.92)) AS ch(b, a, s, fb)
	) || ST_Band(c.rast, 4), 1))) AS rast
	FROM colored c
	CROSS JOIN hs h
), lit_rgba AS (
	SELECT ST_FromGDALRaster(ST_AsPNG(ST_ColorMap(
		ST_MapAlgebra(
			d.rast, 1, h.rast, 1,
			'GREATEST(1, LEAST(254, round(24.0 + [rast1] * 1.45 + ([rast2] - 135.0) * 0.65)))',
			'8BUI', 'FIRST', NULL, 'GREATEST(1, LEAST(254, round(24.0 + [rast1] * 1.45 + 29.25)))'
		),
		1,
		E'255 252 248 240 255\n  1  36  46  64 255'
	))) AS rast
	FROM src d CROSS JOIN hs h
)
SELECT 'png_hole_and_fallback_rgba',
	ST_DumpValues(s.rast, 1),
	ST_DumpValues(s.rast, 2),
	ST_DumpValues(s.rast, 3),
	ST_DumpValues(s.rast, 4),
	ST_DumpValues(lr.rast, 1),
	ST_DumpValues(lr.rast, 2),
	ST_DumpValues(lr.rast, 3),
	ST_DumpValues(lr.rast, 4)
FROM shaded s
CROSS JOIN lit_rgba lr;

-- 2-band (8BUI, 32BF) raster auto-selecting band 1 must match explicit ARRAY[1]
WITH r AS (
	SELECT ST_AddBand(
		ST_AddBand(ST_MakeEmptyRaster(8, 8, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, NULL),
		2, '32BF', 1, NULL
	) AS rast
)
SELECT 'aspng_2band_auto_matches_band1',
	length(ST_AsPNG(rast)) > 0
	AND ST_AsPNG(rast) = ST_AsPNG(rast, ARRAY[1])
FROM r;

-- Invalid band index in ARRAY[3,4] causes ST_Band to return the original
-- 3-band raster, so ST_AsPNG exports all 3 bands rather than falling back.
WITH r AS (
	SELECT ST_AddBand(
		ST_AddBand(
			ST_AddBand(
				ST_MakeEmptyRaster(8, 8, 0, 0, 1, -1, 0, 0, 0),
				1, '8BUI', 1, NULL
			),
			2, '8BUI', 11, NULL
		),
		3, '8BUI', 111, NULL
	) AS rast
)
SELECT 'aspng_invalid_band_returns_original',
	length(ST_AsPNG(rast, ARRAY[3,4], 6)) > 0
	AND ST_AsPNG(rast, ARRAY[3,4], 6) = ST_AsPNG(rast, ARRAY[1,2,3], 6)
FROM r;

-- 5-band raster auto-selecting band 1 must match explicit band 1 export.
WITH r AS (
	SELECT ST_AddBand(
		ST_AddBand(
			ST_AddBand(
				ST_AddBand(
					ST_AddBand(
						ST_MakeEmptyRaster(8, 8, 0, 0, 1, -1, 0, 0, 0),
						1, '8BUI', 1, NULL
					),
					2, '8BUI', 2, NULL
				),
				3, '8BUI', 3, NULL
			),
			4, '8BUI', 4, NULL
		),
		5, '8BUI', 5, NULL
	) AS rast
)
SELECT 'aspng_5band_auto_matches_band1',
	length(ST_AsPNG(rast)) > 0
	AND ST_AsPNG(rast) = ST_AsPNG(rast, 1)
FROM r;

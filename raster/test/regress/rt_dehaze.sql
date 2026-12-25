SET client_min_messages TO warning;

-- Synthetic hazy 8BUI RGB recovery (veil reduced, contrast restored, no clipping)
WITH hazy AS (
	SELECT ST_AddBand(
		ST_AddBand(
			ST_AddBand(
				ST_MakeEmptyRaster(24, 24, 0, 0, 1, -1, 0, 0, 4326),
				1, '8BUI', 175, NULL
			),
			2, '8BUI', 188, NULL
		),
		3, '8BUI', 172, NULL
	) AS base
), scene AS (
	SELECT ST_SetValues(
		ST_SetValues(
			ST_SetValues(base, 1, 1, 1, array_fill(237::double precision, ARRAY[4, 24])),
			2, 1, 1, array_fill(241::double precision, ARRAY[4, 24])
		),
		3, 1, 1, array_fill(246::double precision, ARRAY[4, 24])
	) AS rast
	FROM hazy
), res AS (
	SELECT rast, ST_Dehaze(rast) AS out_r
	FROM scene
)
SELECT 'hazy_rgb_recovery',
       ST_Width(out_r) = 24 AND ST_Height(out_r) = 24 AND ST_NumBands(out_r) = 3,
       ST_SRID(out_r) = 4326,
       ST_Value(out_r, 1, 12, 12) < ST_Value(rast, 1, 12, 12),
       ST_Value(out_r, 2, 12, 12) < ST_Value(rast, 2, 12, 12),
       ST_Value(out_r, 3, 12, 12) < ST_Value(rast, 3, 12, 12),
       (ST_Value(out_r, 2, 12, 12) - ST_Value(out_r, 3, 12, 12)) >
           (ST_Value(rast, 2, 12, 12) - ST_Value(rast, 3, 12, 12)),
       ST_Value(out_r, 1, 12, 12) > 0 AND ST_Value(out_r, 2, 12, 12) < 255,
       ST_Value(out_r, 1, 12, 2) = 237 AND ST_Value(out_r, 2, 12, 2) = 241
FROM res;

-- Negative control: clean white snow highlights preserved without clipping or color shift
WITH snow AS (
	SELECT ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_AddBand(
					ST_AddBand(
						ST_AddBand(ST_MakeEmptyRaster(8, 8, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 245, NULL),
						2, '8BUI', 245, NULL
					),
					3, '8BUI', 248, NULL
				),
				1, 8, 8, 36
			),
			2, 8, 8, 38
		),
		3, 8, 8, 42
	) AS rast
), res AS (
	SELECT rast, ST_Dehaze(rast, 0.80, 0.15, 15) AS out_r FROM snow
)
SELECT 'snow_preserved',
       ST_Value(out_r, 1, 2, 2) = 245,
       ST_Value(out_r, 2, 2, 2) = 245,
       ST_Value(out_r, 3, 2, 2) = 248,
       ST_BandPixelType(out_r, 1) = '8BUI'
FROM res;

-- 4-band RGBA: alpha untouched + exact NODATA preservation
WITH rgba AS (
	SELECT ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_AddBand(
					ST_AddBand(
						ST_AddBand(
							ST_AddBand(ST_MakeEmptyRaster(6, 6, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 170, 0),
							2, '8BUI', 180, 0
						),
						3, '8BUI', 175, 0
					),
					4, '8BUI', 123, NULL
				),
				1, 1, 1, 0
			),
			2, 1, 1, 0
		),
		3, 1, 1, 0
	) AS rast
), res AS (
	SELECT rast, ST_Dehaze(rast, 0.80, 0.15, 3) AS out_r FROM rgba
)
SELECT 'rgba_nodata_alpha',
       ST_NumBands(out_r) = 4,
       ST_Value(out_r, 1, 1, 1) IS NULL,
       ST_Value(out_r, 2, 1, 1) IS NULL,
       ST_Value(out_r, 3, 1, 1) IS NULL,
       ST_Value(out_r, 4, 1, 1) = 123,
       ST_Value(out_r, 4, 4, 4) = 123
FROM res;

-- 16BUI support + strength=0 identity + radius=0 + explicit NULL propagation for core args
WITH r16 AS (
	SELECT ST_AddBand(
		ST_AddBand(
			ST_AddBand(ST_MakeEmptyRaster(8, 8, 0, 0, 1, -1, 0, 0, 0), 1, '16BUI', 40000, NULL),
			2, '16BUI', 42000, NULL
		),
		3, '16BUI', 39000, NULL
	) AS rast
)
SELECT 'identity_16bui_null',
       ST_BandPixelType(ST_Dehaze(rast, 0.80, 0.15, 0), 1) = '16BUI',
       ST_Value(ST_Dehaze(rast, 0.0, 0.15, 15), 1, 4, 4) = 40000,
       ST_Value(ST_Dehaze(rast, 0.0, 0.15, 15), 2, 4, 4) = 42000,
       ST_Value(ST_Dehaze(rast, 0.0, 0.15, 15), 3, 4, 4) = 39000,
       ST_Dehaze(NULL::raster) IS NULL,
       ST_Dehaze(rast, NULL::double precision) IS NULL,
       ST_Dehaze(rast, 0.80, NULL::double precision) IS NULL,
       ST_Dehaze(rast, 0.80, 0.15, NULL::integer) IS NULL
FROM r16;

-- Omitted vs explicit NULL range_rast produce identical output; mixed depth NODATA/0/neg/NaN/Inf/tiny-pos
WITH base AS (
	SELECT ST_AddBand(
		ST_AddBand(
			ST_AddBand(ST_MakeEmptyRaster(16, 16, 0, 0, 1, -1, 0, 0, 4326), 1, '8BUI', 175, NULL),
			2, '8BUI', 188, NULL
		),
		3, '8BUI', 172, NULL
	) AS rast
), scene AS (
	SELECT ST_SetValues(
		ST_SetValues(
			ST_SetValues(rast, 1, 1, 1, array_fill(237::double precision, ARRAY[3, 16])),
			2, 1, 1, array_fill(241::double precision, ARRAY[3, 16])
		),
		3, 1, 1, array_fill(246::double precision, ARRAY[3, 16])
	) AS rast
	FROM base
), depths AS (
	SELECT rast,
	       ST_SetValue(
		       ST_SetValue(
			       ST_SetValue(
				       ST_SetValue(
					       ST_SetValue(
						       ST_SetValues(
							       ST_AddBand(ST_MakeEmptyRaster(16, 16, 0, 0, 1, -1, 0, 0, 4326), 1, '32BF', 1.0, 0.0),
							       1, 1, 1, array_fill(1e-30::double precision, ARRAY[16, 16])
						       ),
						       1, 1, 10, 0.0
					       ),
					       1, 2, 10, -5.0
				       ),
				       1, 3, 10, 'NaN'::double precision
			       ),
			       1, 4, 10, 0.0
		       ),
		       1, 5, 10, -1.0
	       ) AS d_rast,
	       ST_SetValue(
		       ST_SetValues(
			       ST_AddBand(ST_MakeEmptyRaster(16, 16, 0, 0, 1, -1, 0, 0, 4326), 1, '64BF', 1.0, 0.0),
			       1, 1, 1, array_fill(1e-30::double precision, ARRAY[16, 16])
		       ),
		       1, 4, 10, 'Infinity'::double precision
	       ) AS d_rast64
	FROM scene
), res AS (
	SELECT rast,
	       ST_Dehaze(rast) AS out_omit,
	       ST_Dehaze(rast, range_rast => NULL) AS out_null,
	       ST_Dehaze(rast, range_rast => d_rast) AS out_rng,
	       ST_Dehaze(rast, range_rast => d_rast64) AS out_rng64,
	       ST_Dehaze(rast, range_rast => ST_AddBand(d_rast, 2, '32BF', 100.0, NULL), range_band => 1) AS out_mb
	FROM depths
)
SELECT 'range_null_and_mixed',
       ST_Value(out_omit, 3, 10, 10) = ST_Value(out_null, 3, 10, 10),
       ST_Value(out_rng, 1, 1, 10) = ST_Value(rast, 1, 1, 10),
       ST_Value(out_rng, 1, 2, 10) = ST_Value(rast, 1, 2, 10),
       ST_Value(out_rng, 1, 3, 10) = ST_Value(rast, 1, 3, 10),
       ST_Value(out_rng64, 1, 4, 10) = ST_Value(rast, 1, 4, 10),
       ST_Value(out_rng, 3, 10, 10) < ST_Value(rast, 3, 10, 10),
       ST_Value(out_mb, 3, 10, 10) = ST_Value(out_rng, 3, 10, 10)
FROM res;

-- Angstrom-monotonic Rayleigh blue haze removal + pure-green patch preservation
WITH base AS (
	SELECT ST_AddBand(
		ST_AddBand(
			ST_AddBand(ST_MakeEmptyRaster(24, 24, 0, 0, 1, -1, 0, 0, 4326), 1, '8BUI', 136, NULL),
			2, '8BUI', 176, NULL
		),
		3, '8BUI', 155, NULL
	) AS rast
), scene AS (
	SELECT ST_SetValues(
		ST_SetValues(
			ST_SetValues(rast, 1, 1, 1, array_fill(195::double precision, ARRAY[4, 24])),
			2, 1, 1, array_fill(215::double precision, ARRAY[4, 24])
		),
		3, 1, 1, array_fill(237::double precision, ARRAY[4, 24])
	) AS rast
	FROM base
), res AS (
	SELECT rast, ST_Dehaze(rast, 0.90) AS out_r FROM scene
)
SELECT 'angstrom_rayleigh_green',
       (ST_Value(rast, 3, 12, 16) - ST_Value(out_r, 3, 12, 16)) >
           (ST_Value(rast, 1, 12, 16) - ST_Value(out_r, 1, 12, 16)),
       (ST_Value(out_r, 2, 12, 16) - ST_Value(out_r, 3, 12, 16)) >
           (ST_Value(rast, 2, 12, 16) - ST_Value(rast, 3, 12, 16)),
       (ST_Value(out_r, 2, 12, 16) - ST_Value(out_r, 1, 12, 16)) >
           (ST_Value(rast, 2, 12, 16) - ST_Value(rast, 1, 12, 16)),
       ST_Value(out_r, 2, 12, 16) > ST_Value(out_r, 1, 12, 16) + 40,
       ST_Value(out_r, 2, 12, 16) > ST_Value(out_r, 3, 12, 16) + 50
FROM res;

-- Native 32BF/64BF linear-light HDR headroom, NaN/Inf/NODATA, and negative scRGB smoke test
WITH f32 AS (
	SELECT ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_SetValue(
					ST_SetValues(
						ST_SetValues(
							ST_SetValues(
								ST_AddBand(
									ST_AddBand(
										ST_AddBand(
											ST_MakeEmptyRaster(16, 16, 0, 0, 1, -1, 0, 0, 4326),
											1, '32BF', 0.42, -9999.0
										),
										2, '32BF', 0.48, -9999.0
									),
									3, '32BF', 0.45, -9999.0
								),
								1, 1, 1, array_fill(0.85::double precision, ARRAY[3, 16])
							),
							2, 1, 1, array_fill(0.88::double precision, ARRAY[3, 16])
						),
						3, 1, 1, array_fill(0.92::double precision, ARRAY[3, 16])
					),
					1, 8, 8, 3.5
				),
				2, 8, 8, 3.5
			),
			3, 8, 8, 3.5
		),
		1, 1, 10, 'NaN'::double precision
	) AS rast
), f32_sc AS (
	SELECT ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_SetValue(rast, 1, 2, 10, -0.05),
				1, 3, 10, -9999.0
			),
			2, 3, 10, -9999.0
		),
		3, 3, 10, -9999.0
	) AS rast
	FROM f32
), f64 AS (
	SELECT ST_AddBand(
		ST_AddBand(
			ST_AddBand(ST_MakeEmptyRaster(16, 16, 0, 0, 1, -1, 0, 0, 4326), 1, '64BF', 0.45, NULL),
			2, '64BF', 0.50, NULL
		),
		3, '64BF', 0.47, NULL
	) AS base
), f64_s AS (
	SELECT ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_SetValues(
					ST_SetValues(
						ST_SetValues(base, 1, 1, 1, array_fill(0.85::double precision, ARRAY[3, 16])),
						2, 1, 1, array_fill(0.88::double precision, ARRAY[3, 16])
					),
					3, 1, 1, array_fill(0.92::double precision, ARRAY[3, 16])
				),
				1, 8, 8, 3.5
			),
			2, 8, 8, 3.5
		),
		3, 8, 8, 3.5
	) AS rast
	FROM f64
), rng AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(16, 16, 0, 0, 1, -1, 0, 0, 4326), 1, '32BF', 1.0, 0.0),
		1, 1, 1, (
			SELECT array_agg(array_fill((y * 100.0)::double precision, ARRAY[16]))
			FROM generate_series(1, 16) AS y
		)
	) AS r
), res AS (
	SELECT f32_sc.rast AS in32,
	       ST_Dehaze(f32_sc.rast, 0.80, 0.15, 5) AS out32,
	       ST_Dehaze(f32_sc.rast, 0.80, 0.15, 5, rng.r) AS out32_rng,
	       ST_Dehaze(f64_s.rast, 0.80, 0.15, 5) AS out64
	FROM f32_sc, f64_s, rng
)
SELECT 'float_hdr_32bf_64bf',
       ST_BandPixelType(out32, 1) = '32BF',
       ST_BandPixelType(out64, 1) = '64BF',
       ST_Value(out32, 1, 8, 8) = 3.5,
       ST_Value(out32_rng, 1, 8, 8) = 3.5,
       ST_Value(out64, 1, 8, 8) = 3.5,
       ST_Value(out32, 1, 1, 10) = 'NaN'::double precision,
       ST_Value(out32, 1, 2, 10)::numeric(6,2) = -0.05,
       ST_Value(out32, 1, 3, 10) IS NULL,
       ST_Value(out32, 3, 12, 12) < ST_Value(in32, 3, 12, 12)
FROM res;

-- Invalid parameter and range_rast validation errors
SELECT ST_Dehaze(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 100, NULL));
SELECT ST_Dehaze(
	ST_AddBand(ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '16BSI', 100, NULL), 2, '16BSI', 100, NULL), 3, '16BSI', 100, NULL)
);
SELECT ST_Dehaze(
	ST_AddBand(ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 100, NULL), 2, '8BUI', 100, NULL), 3, '8BUI', 100, NULL),
	1.5
);
SELECT ST_Dehaze(
	ST_AddBand(ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 100, NULL), 2, '8BUI', 100, NULL), 3, '8BUI', 100, NULL),
	0.80, 0.0
);
SELECT ST_Dehaze(
	ST_AddBand(ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 100, NULL), 2, '8BUI', 100, NULL), 3, '8BUI', 100, NULL),
	0.80, 0.15, -1
);
SELECT ST_Dehaze(
	ST_AddBand(ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 4326), 1, '8BUI', 100, NULL), 2, '8BUI', 100, NULL), 3, '8BUI', 100, NULL),
	range_rast => ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 4326), 1, '32BF', 10, NULL), 2, '32BF', 20, NULL)
);
SELECT ST_Dehaze(
	ST_AddBand(ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 4326), 1, '8BUI', 100, NULL), 2, '8BUI', 100, NULL), 3, '8BUI', 100, NULL),
	range_rast => ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 4326), 1, '32BF', 10, NULL),
	range_band => 2
);
SELECT ST_Dehaze(
	ST_AddBand(ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 4326), 1, '8BUI', 100, NULL), 2, '8BUI', 100, NULL), 3, '8BUI', 100, NULL),
	range_rast => ST_AddBand(ST_MakeEmptyRaster(2, 2, 1, 0, 1, -1, 0, 0, 4326), 1, '32BF', 10, NULL)
);
SELECT ST_Dehaze(
	ST_AddBand(ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 4326), 1, '8BUI', 100, NULL), 2, '8BUI', 100, NULL), 3, '8BUI', 100, NULL),
	range_rast => ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, 1, 0, 0, 4326), 1, '32BF', 10, NULL)
);
SELECT ST_Dehaze(
	ST_AddBand(ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 4326), 1, '8BUI', 100, NULL), 2, '8BUI', 100, NULL), 3, '8BUI', 100, NULL),
	range_rast => ST_AddBand(ST_MakeEmptyRaster(3, 2, 0, 0, 1, -1, 0, 0, 4326), 1, '32BF', 10, NULL)
);
SELECT ST_Dehaze(
	ST_AddBand(ST_AddBand(ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 4326), 1, '8BUI', 100, NULL), 2, '8BUI', 100, NULL), 3, '8BUI', 100, NULL),
	range_rast => ST_AddBand(ST_MakeEmptyRaster(2, 2, 0, 0, 1, -1, 0, 0, 3857), 1, '32BF', 10, NULL)
);

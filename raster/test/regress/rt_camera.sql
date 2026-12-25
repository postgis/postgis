-- ST_CameraRay and ST_SolveCamera regression tests

-- Build a 40x40 hill DSM in local projected coords (pixel size 10 m)
CREATE TEMP TABLE cam_dsm AS
WITH base AS (
    SELECT ST_AddBand(ST_MakeEmptyRaster(40, 40, 0.0, 400.0, 10.0, -10.0, 0.0, 0.0, 0), 1, '32BF', 100.0, -9999.0) AS r
)
SELECT ST_MapAlgebra(
    r, 1, '32BF',
    '100.0 + 35.0 * exp(-0.0004 * (([rast.x] - 20.5)^2 + ([rast.y] - 20.5)^2) * 100.0) + 0.4 * [rast.x] - 0.2 * [rast.y]'
) AS rast
FROM base;

-- 1. Nadir ray hits directly below camera
WITH hit AS (
    SELECT ST_CameraRay(rast, ST_MakePoint(200.0, 200.0, 400.0), 0.0, -90.0, 800.0, 500.0, 400.0, 1000, 800) AS g
    FROM cam_dsm
)
SELECT 'nadir_hit',
    round(ST_X(g)::numeric, 3),
    round(ST_Y(g)::numeric, 3),
    round(ST_Z(g)::numeric, 2) = round(ST_Value((SELECT rast FROM cam_dsm), 1, ST_MakePoint(200.0, 200.0), true, 'bilinear')::numeric, 2)
FROM hit;

-- 2. Sky ray, off-DSM ray, NODATA ray return POINT Z EMPTY
SELECT 'sky_empty',
    ST_AsText(ST_CameraRay(rast, ST_MakePoint(200.0, 200.0, 400.0), 0.0, 25.0, 800.0, 500.0, 400.0, 1000, 800))
FROM cam_dsm;

SELECT 'off_dsm_empty',
    ST_AsText(ST_CameraRay(rast, ST_MakePoint(200.0, 200.0, 400.0), 0.0, 0.0, 800.0, 500.0, 400.0, 1000, 800))
FROM cam_dsm;

SELECT 'nodata_empty',
    ST_AsText(ST_CameraRay(
        ST_SetValue(ST_SetValue(ST_SetValue(ST_SetValue(rast, 1, 20, 20, -9999.0), 1, 21, 20, -9999.0), 1, 20, 21, -9999.0), 1, 21, 21, -9999.0),
        ST_MakePoint(200.0, 200.0, 400.0), 0.0, -90.0, 800.0, 500.0, 400.0, 1000, 800
    ))
FROM cam_dsm;

-- 3. Preserve DSM SRID on hit and empty results
SELECT 'srid_preserved_hit',
    ST_SRID(ST_CameraRay(ST_SetSRID(rast, 32638), ST_SetSRID(ST_MakePoint(200.0, 200.0, 400.0), 32638), 0.0, -90.0, 800.0, 500.0, 400.0, 1000, 800))
FROM cam_dsm;

SELECT 'srid_preserved_empty',
    ST_SRID(ST_CameraRay(ST_SetSRID(rast, 32638), ST_SetSRID(ST_MakePoint(200.0, 200.0, 400.0), 32638), 0.0, 30.0, 800.0, 500.0, 400.0, 1000, 800))
FROM cam_dsm;

-- 4. Round-trip ST_CameraRay -> ST_SolveCamera (oblique camera with k1 = -0.12)
WITH pts(u, v) AS (
    VALUES
        (300.0, 240.0), (500.0, 240.0), (700.0, 240.0),
        (300.0, 400.0), (500.0, 400.0), (700.0, 400.0),
        (300.0, 560.0), (500.0, 560.0), (700.0, 560.0)
),
rays AS (
    SELECT p.u, p.v,
        ST_CameraRay(d.rast, ST_MakePoint(120.0, 120.0, 380.0), 45.0, -68.0, 750.0, p.u, p.v, 1000, 800, 5.0, -0.12) AS wpt
    FROM pts p CROSS JOIN cam_dsm d
),
gcps AS (
    SELECT array_agg(ST_MakePoint(u, v) ORDER BY v, u) AS ipts,
           array_agg(wpt ORDER BY v, u) AS wpts,
           count(*) FILTER (WHERE NOT ST_IsEmpty(wpt)) AS nhits
    FROM rays
),
solved AS (
    SELECT g.nhits, s.*
    FROM gcps g,
         LATERAL ST_SolveCamera(g.ipts, g.wpts, 1000, 800, NULL, NULL, NULL, 0.0, NULL, 0.0, true, true) AS s
)
SELECT 'roundtrip_oblique',
    nhits = 9,
    rms_px < 0.1,
    abs(ST_X(camera_pos) - 120.0) < 0.5,
    abs(ST_Y(camera_pos) - 120.0) < 0.5,
    abs(ST_Z(camera_pos) - 380.0) < 0.5,
    abs(yaw - 45.0) < 0.2,
    abs(pitch - (-68.0)) < 0.2,
    abs(roll - 5.0) < 0.2,
    abs(focal_length - 750.0) < 1.0,
    abs(k1 - (-0.12)) < 0.005
FROM solved;

-- 5. Nadir round-trip with fixed focal and k1 = -0.12
WITH pts(u, v) AS (
    VALUES
        (250.0, 200.0), (750.0, 200.0),
        (250.0, 600.0), (750.0, 600.0),
        (500.0, 400.0)
),
rays AS (
    SELECT p.u, p.v,
        ST_CameraRay(d.rast, ST_MakePoint(200.0, 200.0, 420.0), 0.0, -90.0, 800.0, p.u, p.v, 1000, 800, 0.0, -0.12) AS wpt
    FROM pts p CROSS JOIN cam_dsm d
),
gcps AS (
    SELECT array_agg(ST_MakePoint(u, v) ORDER BY v, u) AS ipts,
           array_agg(wpt ORDER BY v, u) AS wpts
    FROM rays
),
solved AS (
    SELECT s.*
    FROM gcps g,
         LATERAL ST_SolveCamera(g.ipts, g.wpts, 1000, 800, NULL, NULL, NULL, 0.0, 800.0, -0.12, false, false) AS s
)
SELECT 'roundtrip_nadir',
    rms_px < 0.1,
    abs(ST_X(camera_pos) - 200.0) < 0.5,
    abs(ST_Y(camera_pos) - 200.0) < 0.5,
    abs(ST_Z(camera_pos) - 420.0) < 0.5,
    abs(pitch - (-90.0)) < 0.1
FROM solved;

-- 6. Noisy GCP robustness
WITH pts(u, v, du, dv) AS (
    VALUES
        (300.0, 240.0, 0.25, -0.15), (500.0, 240.0, -0.20, 0.30), (700.0, 240.0, 0.10, 0.20),
        (300.0, 400.0, -0.30, -0.10), (500.0, 400.0, 0.15, -0.25), (700.0, 400.0, -0.05, 0.18),
        (300.0, 560.0, 0.20, 0.12), (500.0, 560.0, -0.18, -0.22), (700.0, 560.0, 0.12, -0.10)
),
rays AS (
    SELECT p.u + p.du AS u, p.v + p.dv AS v,
        ST_CameraRay(d.rast, ST_MakePoint(120.0, 120.0, 380.0), 45.0, -68.0, 750.0, p.u, p.v, 1000, 800, 5.0, -0.12) AS wpt
    FROM pts p CROSS JOIN cam_dsm d
),
gcps AS (
    SELECT array_agg(ST_MakePoint(u, v) ORDER BY v, u) AS ipts,
           array_agg(wpt ORDER BY v, u) AS wpts
    FROM rays
),
solved AS (
    SELECT s.*
    FROM gcps g,
         LATERAL ST_SolveCamera(g.ipts, g.wpts, 1000, 800, NULL, NULL, NULL, 0.0, 750.0, -0.12, false, false) AS s
)
SELECT 'noisy_gcp',
    rms_px < 0.6,
    abs(ST_X(camera_pos) - 120.0) < 3.0,
    abs(ST_Y(camera_pos) - 120.0) < 3.0,
    abs(ST_Z(camera_pos) - 380.0) < 3.0
FROM solved;

SELECT 'zm_ray',
    ST_SRID(g) = 32638,
    abs(ST_X(g) - 200.0) < 0.01,
    abs(ST_Y(g) - 200.0) < 0.01
FROM cam_dsm,
     LATERAL ST_CameraRay(ST_SetSRID(rast, 32638), ST_SetSRID(ST_MakePoint(200.0, 200.0, 400.0, 1234.0), 32638), 0.0, -90.0, 800.0, 500.0, 400.0, 1000, 800) AS g;

SELECT 'zm_solve',
    rms_px < 1e-3,
    abs(ST_Z(camera_pos) - 300.0) < 0.5
FROM ST_SolveCamera(
    ARRAY[ST_MakePoint(300,200), ST_MakePoint(700,200), ST_MakePoint(700,600), ST_MakePoint(300,600)],
    ARRAY[ST_MakePoint(100,300,0,1), ST_MakePoint(300,300,0,2), ST_MakePoint(300,100,0,3), ST_MakePoint(100,100,0,4)],
    1000, 800, ST_MakePoint(200,200,300,99), 0.0, -90.0, 0.0, 600.0, 0.0, false, false
);

-- 7. Validation errors
SELECT * FROM ST_SolveCamera(
    ARRAY[ST_MakePoint(1,1), ST_MakePoint(2,2), ST_MakePoint(3,3)],
    ARRAY[ST_MakePoint(1,1,0), ST_MakePoint(2,2,0), ST_MakePoint(3,3,0)],
    1000, 800
);

SELECT * FROM ST_SolveCamera(
    ARRAY[ST_MakePoint(10,10), ST_MakePoint(20,20), ST_MakePoint(30,30), ST_MakePoint(40,40)],
    ARRAY[ST_MakePoint(0,0,0), ST_MakePoint(10,10,5), ST_MakePoint(20,20,10), ST_MakePoint(30,30,15)],
    1000, 800
);

SELECT * FROM ST_SolveCamera(
    ARRAY[ST_MakePoint(10,10), ST_MakePoint(20,10), ST_MakePoint(20,20)],
    ARRAY[ST_MakePoint(0,0,0), ST_MakePoint(10,0,0), ST_MakePoint(10,10,0), ST_MakePoint(0,10,0)],
    1000, 800
);

SELECT ST_CameraRay(rast, ST_MakePoint(200.0, 200.0, 400.0), 0.0, -90.0, -50.0, 500.0, 400.0, 1000, 800) FROM cam_dsm;

DROP TABLE cam_dsm;

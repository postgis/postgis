-- Direct signature tests
WITH src AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(10, 10, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 0, 0),
		1, 1, 1,
		ARRAY(
			SELECT ARRAY(SELECT 1 + ((x + y * 10) % 250) FROM generate_series(0, 9) x)
			FROM generate_series(0, 9) y
		)::double precision[][]
	) AS rast
),
dsm AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(20, 20, 0, 20, 1, -1, 0, 0, 32635), 1, '32BF', 0, -9999) AS rast
),
nadir AS (
	SELECT ST_Orthorectify(
		s.rast, d.rast, ST_SetSRID(ST_MakePoint(10, 10, 10), 32635),
		yaw => 0.0, pitch => -90.0, focal_length => 10.0, roll => 0.0,
		max_pixel_size => 10.0, algorithm => 'nearest'
	) AS rast
	FROM src s, dsm d
)
SELECT 'nadir-flat',
	ST_SRID(rast), ST_Width(rast), ST_Height(rast),
	ST_UpperLeftX(rast), ST_UpperLeftY(rast),
	ST_Value(rast, 1, 1, 1), ST_Value(rast, 1, 10, 10)
FROM nadir;

-- A nadir image has two equal principal GSDs. Incidence increases away from the center.
WITH src AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(10, 10, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 55, 0) AS rast
),
dsm AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(20, 20, 0, 20, 1, -1, 0, 0, 32635), 1, '32BF', 0, -9999) AS rast
),
q AS (
	SELECT ST_Orthorectify(
		s.rast, d.rast, ST_SetSRID(ST_MakePoint(10, 10, 10), 32635),
		0.0, -90.0, 10.0, include_quality_bands => true
	) AS rast
	FROM src s, dsm d
)
SELECT 'quality-bands',
	ST_NumBands(rast),
	ST_BandPixelType(rast, 2),
	ST_BandPixelType(rast, 3),
	ST_BandPixelType(rast, 4),
	ST_BandPixelType(rast, 5),
	round(ST_Value(rast, 2, 5, 5)::numeric, 1) AS gsd_perp_m,
	round(ST_Value(rast, 3, 5, 5)::numeric, 1) AS gsd_para_m,
	round(ST_Value(rast, 4, 5, 5)::numeric, 2) AS off_normal_deg,
	ST_Value(rast, 4, 1, 1) > ST_Value(rast, 4, 5, 5),
	round(ST_Value(rast, 5, 5, 5)::numeric, 3) AS slant_range
FROM q;

-- At 45 degrees the center ray covers sqrt(2) by 2 meters per source pixel.
-- A 1.9 meter cutoff must exclude this point even with quality bands disabled.
WITH scene AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(10, 10, 0, 0, 1), 1, '8BUI', 55, 0) AS src,
	       ST_AddBand(ST_MakeEmptyRaster(1, 1, -0.5, 0.5, 1, -1, 0, 0, 32635), 1, '32BF', 0, -9999) AS dsm,
	       ST_SetSRID(ST_MakePoint(0, -10, 10), 32635) AS cam
)
SELECT 'quality-oblique',
	round(ST_Value(q, 2, 1, 1)::numeric, 3),
	round(ST_Value(q, 3, 1, 1)::numeric, 3),
	round(ST_Value(q, 4, 1, 1)::numeric, 1),
	round(ST_Value(q, 5, 1, 1)::numeric, 3),
	ST_IsEmpty(ST_Orthorectify(src, dsm, cam, 0, -45, 10, max_pixel_size => 1.9))
FROM scene,
LATERAL ST_Orthorectify(src, dsm, cam, 0, -45, 10, max_pixel_size => 2,
                       pixel_size => 1, include_quality_bands => true) AS q;

-- Quality band N+4 (slant_range) is exact Euclidean distance, invariant to surface tilt.
WITH src AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(10, 10, 0, 0, 1), 1, '8BUI', 55, 0) AS rast
),
dsm_flat AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(3, 3, 98.5, 1.5, 1, -1, 0, 0, 32635), 1, '32BF', 0, -9999) AS rast
),
dsm_tilt AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(3, 3, 98.5, 1.5, 1, -1, 0, 0, 32635), 1, '32BF', 0, -9999),
		1, 1, 1, ARRAY[[-0.5,0,0.5],[-0.5,0,0.5],[-0.5,0,0.5]]::double precision[][]
	) AS rast
),
qf AS (
	SELECT ST_Orthorectify(s.rast, d.rast, ST_SetSRID(ST_MakePoint(0, 0, 100), 32635),
		90.0, -45.0, 10.0, max_pixel_size => 50.0, pixel_size => 1.0,
		algorithm => 'nearest', check_occlusion => false, include_quality_bands => true) AS rast
	FROM src s, dsm_flat d
),
qt AS (
	SELECT ST_Orthorectify(s.rast, d.rast, ST_SetSRID(ST_MakePoint(0, 0, 100), 32635),
		90.0, -45.0, 10.0, max_pixel_size => 50.0, pixel_size => 1.0,
		algorithm => 'nearest', check_occlusion => false, include_quality_bands => true) AS rast
	FROM src s, dsm_tilt d
)
SELECT 'quality-slant-range-tilt',
	ST_NumBands(qf.rast),
	ST_BandNoDataValue(qf.rast, 5),
	round(ST_Value(qf.rast, 5, ST_SetSRID(ST_MakePoint(100, 0), 32635))::numeric, 3),
	round(ST_Value(qt.rast, 5, ST_SetSRID(ST_MakePoint(100, 0), 32635))::numeric, 3),
	abs(ST_Value(qt.rast, 4, ST_SetSRID(ST_MakePoint(100, 0), 32635)) -
	    ST_Value(qf.rast, 4, ST_SetSRID(ST_MakePoint(100, 0), 32635))) > 10.0
FROM qf, qt;

-- Oblique horizon cutoff: max_pixel_size bounds the footprint tightly
WITH src AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(20, 20, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 42, 0) AS rast
),
dsm AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(100, 100, 0, 100, 1, -1, 0, 0, 32635), 1, '32BF', 0, -9999) AS rast
),
o2 AS (
	SELECT ST_Orthorectify(s.rast, d.rast, ST_SetSRID(ST_MakePoint(50, 5, 5), 32635),
		0.0, -15.0, 15.0, max_pixel_size => 2.0, check_occlusion => false) AS rast
	FROM src s, dsm d
),
o5 AS (
	SELECT ST_Orthorectify(s.rast, d.rast, ST_SetSRID(ST_MakePoint(50, 5, 5), 32635),
		0.0, -15.0, 15.0, max_pixel_size => 5.0, check_occlusion => false) AS rast
	FROM src s, dsm d
)
SELECT 'oblique-gsd-cutoff',
	(ST_SummaryStats(o2.rast, 1, true)).count > 0,
	(ST_SummaryStats(o5.rast, 1, true)).count > (ST_SummaryStats(o2.rast, 1, true)).count,
	ST_Height(o5.rast) > ST_Height(o2.rast)
FROM o2, o5;

-- Terrain occlusion check on a ridge
WITH src AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(20, 20, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 100, 0) AS rast
),
dsm AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(40, 40, 0, 40, 1, -1, 0, 0, 32635), 1, '32BF', 0, -9999),
		1, 1, 21, array_fill(10.0::double precision, ARRAY[1, 40])
	) AS rast
),
occ AS (
	SELECT ST_Orthorectify(s.rast, d.rast, ST_SetSRID(ST_MakePoint(20, 10, 12), 32635),
		0.0, -35.0, 15.0, max_pixel_size => 10.0, algorithm => 'nearest', check_occlusion => true) AS rast
	FROM src s, dsm d
),
noocc AS (
	SELECT ST_Orthorectify(s.rast, d.rast, ST_SetSRID(ST_MakePoint(20, 10, 12), 32635),
		0.0, -35.0, 15.0, max_pixel_size => 10.0, algorithm => 'nearest', check_occlusion => false) AS rast
	FROM src s, dsm d
)
SELECT 'occlusion-check',
	(ST_SummaryStats(noocc.rast, 1, true)).count > (ST_SummaryStats(occ.rast, 1, true)).count
FROM occ, noocc;

-- Custom output pixel_size and NULL propagation
WITH src AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(10, 10, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 77, 0) AS rast
),
dsm AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(20, 20, 0, 40, 2, -2, 0, 0, 32635), 1, '32BF', 0, -9999) AS rast
)
SELECT 'custom-pixel-size',
	ST_PixelWidth(r), ST_PixelHeight(r), ST_Width(r), ST_Height(r)
FROM src s, dsm d,
LATERAL ST_Orthorectify(s.rast, d.rast, ST_SetSRID(ST_MakePoint(20, 20, 20), 32635),
	0.0, -90.0, 10.0, max_pixel_size => 10.0, pixel_size => 1.0) AS r;

SELECT 'null-inputs',
	ST_Orthorectify(NULL::raster, NULL::raster, NULL::geometry, 0, -90, 10) IS NULL,
	ST_Orthorectify(NULL::raster, NULL::raster, NULL::jsonb) IS NULL;

-- Sky-facing camera produces empty raster preserving DSM SRID
WITH src AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(10, 10, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 50, 0) AS rast
),
dsm AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(20, 20, 0, 20, 1, -1, 0, 0, 32635), 1, '32BF', 0, -9999) AS rast
)
SELECT 'sky-empty', ST_IsEmpty(r), ST_SRID(r)
FROM src s, dsm d,
LATERAL ST_Orthorectify(s.rast, d.rast, ST_SetSRID(ST_MakePoint(10, 10, 10), 32635),
	0.0, 45.0, 20.0) AS r;

-- Auto-transform camera XY (EPSG:4326 -> EPSG:32635) preserving altitude Z
WITH dsm AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(40, 40, 538100, 5968200, 2, -2, 0, 0, 32635), 1, '32BF', 80.0, -9999) AS rast
),
src AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(20, 20, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 88, 0) AS rast
),
r AS (
	SELECT ST_Orthorectify(s.rast, d.rast,
		ST_SetSRID(ST_MakePoint(27.5800, 53.8600, 120.0), 4326),
		0.0, -90.0, 20.0, max_pixel_size => 10.0) AS rast
	FROM src s, dsm d
)
SELECT 'srid-transform-z-preserved', ST_SRID(rast), (ST_SummaryStats(rast, 1, true)).count > 0 FROM r;

-- DJI XMP attributes and Pix4D elements with EXIF DMS put the same camera
-- 40 meters above the DSM via altitude_offset and RelativeAltitude, respectively.
-- A gdalinfo JPEG document nests both its default domain and xml:XMP under metadata.
WITH scene AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(40, 30, 0, 0, 1), 1, '8BUI', 99, 0) AS src,
	       ST_AddBand(ST_MakeEmptyRaster(60, 60, 538100, 5968200, 2, -2, 0, 0, 32635),
	                  1, '32BF', 80, -9999) AS dsm
),
dji AS (
	SELECT jsonb_build_object(
		'EXIF_FocalLengthIn35mmFilm', '24',
		'xml:XMP', '<x:xmpmeta xmlns:x="adobe:ns:meta/">'
		'<rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#">'
		'<rdf:Description xmlns:drone-dji="http://www.dji.com/drone-dji/1.0/" '
		'drone-dji:GpsLatitude="+53.8600" drone-dji:GpsLongitude="+27.5800" '
		'drone-dji:AbsoluteAltitude="+110.0" drone-dji:GimbalYawDegree="0.0" '
		'drone-dji:GimbalPitchDegree="-90.0" drone-dji:GimbalRollDegree="0.0"/>'
		'</rdf:RDF></x:xmpmeta>'
	) AS meta
),
pix4d AS (
	SELECT jsonb_build_object(
		'', '{"EXIF_GPSLatitude":"(53) (51) (36.0)", "EXIF_GPSLatitudeRef":"N",
		      "EXIF_GPSLongitude":"(27) (34) (48.0)", "EXIF_GPSLongitudeRef":"E",
		      "EXIF_FocalLengthIn35mmFilm":"24"}'::jsonb,
		'xml:XMP', jsonb_build_array('<unrelated/>',
		'<rdf:Description xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#" '
		'xmlns:drone-dji="http://www.dji.com/drone-dji/1.0/" '
		'xmlns:Camera="http://pix4d.com/camera/1.0" drone-dji:RelativeAltitude="+40.0" '
		'Camera:Yaw=''0'' Camera:Roll="0"><Camera:Pitch>0</Camera:Pitch></rdf:Description>')
	) AS meta
)
SELECT 'jsonb-dji-pix4d', ST_SRID(a), ST_SRID(b),
	ST_Count(a) > 0, ST_Count(b) > 0, ST_AsBinary(a) = ST_AsBinary(b),
	ST_AsBinary(a) = ST_AsBinary(gdalinfo)
FROM scene, dji, pix4d,
LATERAL ST_Orthorectify(src, dsm, dji.meta, altitude_offset => 10) AS a,
LATERAL ST_Orthorectify(src, dsm, pix4d.meta) AS b,
LATERAL ST_Orthorectify(src, dsm,
	jsonb_build_object('driverShortName', 'JPEG', 'size', jsonb_build_array(40, 30),
		'metadata', jsonb_build_object('', dji.meta - 'xml:XMP', 'xml:XMP', dji.meta->'xml:XMP')),
	altitude_offset => 10) AS gdalinfo;

-- Bilinear midpoint colliding with source NODATA=0 must remain valid
WITH src AS (
	SELECT ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 1, 1, -1, 0, 0, 0), '32BF'::text, -1, 0), 1, 2, 1, 1.0) AS rast
),
dsm AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 1, 1, -1, 0, 0, 32637), '32BF'::text, 0, -9999) AS rast
)
SELECT 'bilinear-midpoint-nd0', (ST_SummaryStats(ST_Orthorectify(src.rast, dsm.rast, ST_SetSRID(ST_MakePoint(0.5, 0.5, 1), 32637), 0.0, -90.0, 1.0, 0.0, 10.0, NULL, 'bilinear', 1, false), 1, true)).count
FROM src, dsm;

-- Horizon frustum seed must match native and explicit pixel_size=1
WITH src AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(100, 100, 0, 100, 1, -1, 0, 0, 0), '8BUI'::text, 100, 0) AS rast
),
dsm AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(200, 200, 0, 200, 1, -1, 0, 0, 32637), '32BF'::text, 0, -9999) AS rast
),
n AS (SELECT ST_Orthorectify(src.rast, dsm.rast, ST_SetSRID(ST_MakePoint(50.5, 0.5, 10), 32637), 0.0, 0.0, 100.0, 0.0, 10.0, NULL, 'nearest', 1, false) AS r FROM src, dsm),
c AS (SELECT ST_Orthorectify(src.rast, dsm.rast, ST_SetSRID(ST_MakePoint(50.5, 0.5, 10), 32637), 0.0, 0.0, 100.0, 0.0, 10.0, 1.0, 'nearest', 1, false) AS r FROM src, dsm)
SELECT 'horizon-seed-match', ST_Width(n.r) = ST_Width(c.r), ST_Height(n.r) = ST_Height(c.r) FROM n, c;

-- Orientation 6 rotates the marked left and right source pixels north and south.
-- The mixed metadata requires each tag to resolve independently across domains.
WITH src AS (
	SELECT ST_SetValue(
		ST_SetValue(
			ST_SetValue(
				ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(8, 8, 0, 8, 1, -1, 0, 0, 0), '8BUI'::text, 50, 0), 1, 1, 4, 200.0),
				1, 1, 5, 200.0
			),
			1, 8, 4, 10.0
		),
		1, 8, 5, 10.0
	) AS rast
),
pt AS (
	SELECT ST_Transform(ST_SetSRID(ST_MakePoint(41 + 34/60.0 + 55/3600.0, 41 + 40/60.0 + 12/3600.0), 4326), 32637) AS g
),
dsm AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(40, 40, ST_X(pt.g) - 100.0, ST_Y(pt.g) + 100.0, 5, -5, 0, 0, 32637), '32BF'::text, 0, -9999) AS rast
	FROM pt
),
meta AS (
	SELECT '{"EXIF_GPSLatitude":"(41) (40) (12.0)", "EXIF_GPSLatitudeRef":"N",
	         "EXIF_GPSLongitude":"(41) (34) (55.0)", "EXIF_GPSLongitudeRef":"E",
	         "EXIF_GPSAltitude":"(50)", "EXIF_FocalLengthIn35mmFilm":"52",
	         "EXIF_Orientation":"6"}'::jsonb AS doc
),
r AS (
	SELECT label, ST_Orthorectify(src.rast, dsm.rast, tags, max_pixel_size => 50.0,
	                             yaw => 0, pitch => -90, algorithm => 'nearest') AS rast
	FROM src, dsm, meta
	CROSS JOIN LATERAL (VALUES
		('flat', doc),
		('default-dom', jsonb_build_object('', doc)),
		('mixed', (doc - ARRAY['EXIF_GPSAltitude', 'EXIF_FocalLengthIn35mmFilm']) || '{
			"EXIF_GPSLongitude":null,
			"EXIF":{"EXIF_GPSLatitudeRef":"S", "EXIF_GPSLongitude":"(41) (34) (55.0)",
			        "EXIF_GPSAltitude":null, "EXIF_Orientation":"3"},
			"":{"EXIF_GPSLongitude":"(0) (0) (0)", "EXIF_GPSAltitude":"(50)",
			    "EXIF_FocalLengthIn35mmFilm":"52", "EXIF_Orientation":"8"}}'::jsonb)
	) AS inputs(label, tags)
)
SELECT 'jsonb-' || r.label || '-override', ST_Count(r.rast) > 0,
	ST_Value(r.rast, 1, ST_SetSRID(ST_MakePoint(ST_X(pt.g), ST_Y(pt.g) + 12.0), 32637)) >
	ST_Value(r.rast, 1, ST_SetSRID(ST_MakePoint(ST_X(pt.g), ST_Y(pt.g) - 12.0), 32637)),
	ST_AsBinary(r.rast) = ST_AsBinary(flat.rast)
FROM r, pt, r AS flat
WHERE flat.label = 'flat'
ORDER BY r.label;

-- The same EXIF dimensions describe raw JPEGs and already oriented HEICs.
-- Check every pixel so a mirror or an extra quarter turn cannot go unnoticed.
WITH photos(label, orientation, vals) AS (
	VALUES ('jpeg', '6', ARRAY[[1,2,3,4],[5,6,7,8]]),
	       ('heic', '5', ARRAY[[1,5],[2,6],[3,7],[4,8]]),
	       ('raw-transpose', '5', ARRAY[[1,2,3,4],[5,6,7,8]]),
	       ('raw-transverse', '7', ARRAY[[1,2,3,4],[5,6,7,8]]),
	       ('raw-ccw', '8', ARRAY[[1,2,3,4],[5,6,7,8]])
),
frames AS (
	SELECT label,
	       ST_RastFromArray(vals, ST_MakeEmptyRaster(array_length(vals, 2), array_length(vals, 1), 0, 0, 1), '8BUI') AS src,
	       jsonb_build_object(
	           'EXIF_Orientation', orientation,
	           'EXIF_PixelXDimension', '4', 'EXIF_PixelYDimension', '2',
	           'EXIF_FocalLength', '(4)', 'EXIF_FocalPlaneXResolution', '(10)',
	           'EXIF_FocalPlaneResolutionUnit', '3') AS meta
	FROM photos
),
scene AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(8, 8, 499996, 6000004, 1, -1, 0, 0, 32635),
	                  1, '32BF', 0, -9999) AS dsm,
	       ST_SetSRID(ST_MakePoint(500000, 6000000, 4), 32635) AS cam
)
SELECT 'orientation-' || label, ST_DumpValues(q, 1)
FROM frames, scene,
LATERAL ST_Orthorectify(src, dsm, CASE WHEN label = 'heic' THEN jsonb_build_object('EXIF', meta) ELSE meta END,
                       camera_pos => cam, yaw => 0, pitch => -90,
                       roll => 0, altitude_offset => 100, algorithm => 'nearest') AS q
ORDER BY label;

-- Nadir flat DSM must use 3D max_cam_dist (not horizontal distance)
WITH src AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(20, 20, 0, 20, 1, -1, 0, 0, 0), '8BUI'::text, 77, 0) AS rast
),
dsm AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(20, 20, 0, 20, 1, -1, 0, 0, 32635), '32BF'::text, 0, -9999) AS rast
)
SELECT 'nadir-3d-cap',
	(ST_SummaryStats(ST_Orthorectify(src.rast, dsm.rast,
		ST_SetSRID(ST_MakePoint(10, 10, 100), 32635),
		0.0, -90.0, 100.0, 0.0, 10.0, 1.0, 'nearest', 1, false), 1, true)).count
FROM src, dsm;

-- Rolled horizon-crossing bbox seeds grazing image edge crossings
WITH src AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(2000, 2000, 0, 2000, 1, -1, 0, 0, 0), '8BUI'::text, 77, 0) AS rast
),
dsm AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(2, 2, -146, 252, 1, -1, 0, 0, 32635), '32BF'::text, 0, -9999) AS rast
)
SELECT 'rolled-horizon-bbox',
	(ST_SummaryStats(ST_Orthorectify(src.rast, dsm.rast,
		ST_SetSRID(ST_MakePoint(0, 0, 4), 32635),
		0.0, 0.0, 2000.0, 30.0, 10000.0, 1.0, 'nearest', 1, false), 1, true)).count
FROM src, dsm;

-- Bilinear edge inverse-transform tolerance preserves full 16x16 window
WITH src AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(16, 16, 0, 16, 1, -1, 0, 0, 0), '8BUI'::text, 77, 0) AS rast
),
dsm AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(16, 16, 500000, 5968200, 0.075, -0.075, 0, 0, 32635), '32BF'::text, 0, -9999) AS rast
)
SELECT 'bilinear-edge-tol',
	(ST_SummaryStats(ST_Orthorectify(src.rast, dsm.rast,
		ST_SetSRID(ST_MakePoint(500000.6, 5968199.4, 2.0), 32635),
		0.0, -90.0, 16.0, 0.0, 10.0, 0.075, 'nearest', 1, false), 1, true)).count
FROM src, dsm;

-- Bilinear occlusion checks entry/mid/exit along each DSM cell segment
-- Ray from (11.5, 6.5, 10) to (1.5, 1.5, 0) crosses x=4.5 at y=3.0, z=3.0.
WITH src AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(100, 100, 0, 100, 1, -1, 0, 0, 0), '8BUI'::text, 99, 0) AS rast
),
dsm AS (
	SELECT ST_SetValue(
		ST_SetValue(
			ST_AddBand(ST_MakeEmptyRaster(14, 10, 0, 10, 1, -1, 0, 0, 32635), '32BF'::text, 0, -9999),
			1, 5, 7, 3.5
		),
		1, 5, 8, 3.5
	) AS rast
),
occ AS (
	SELECT ST_Orthorectify(src.rast, dsm.rast,
		ST_SetSRID(ST_MakePoint(11.5, 6.5, 10), 32635),
		-116.565, -41.81, 10.0, 0.0, 10.0, 1.0, 'nearest', 1, true) AS r
	FROM src, dsm
)
SELECT 'bilinear-intra-cell-ridge',
	ST_Value(occ.r, 1, ST_SetSRID(ST_MakePoint(1.5, 1.5), 32635)) IS NULL
FROM occ;

-- DJI's misspelled longitude tag and calibrated focal length in flat and nested tags.
WITH scene AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(40, 30, 0, 0, 1), 1, '8BUI', 99, 0) AS src,
	       ST_AddBand(ST_MakeEmptyRaster(40, 40, 538106, 5968140, 2, -2, 0, 0, 32635),
	                  1, '32BF', 80, -9999) AS dsm,
	       '{"drone-dji:GpsLatitude":"+53.86", "drone-dji:GpsLongtitude":"+27.58",
	         "drone-dji:AbsoluteAltitude":"+120.0", "drone-dji:GimbalYawDegree":"0",
	         "drone-dji:GimbalPitchDegree":"-90", "drone-dji:CalibratedFocalLength":"40"}'::jsonb AS tags
)
SELECT 'jsonb-dji-gpslongtitude', ST_SRID(a), ST_Count(a) > 0,
	ST_AsBinary(a) = ST_AsBinary(b), ST_AsBinary(a) = ST_AsBinary(c)
FROM scene,
LATERAL ST_Orthorectify(src, dsm, tags) AS a,
LATERAL ST_Orthorectify(src, dsm, jsonb_build_object('XMP', tags)) AS b,
LATERAL ST_Orthorectify(src, dsm, jsonb_build_object('', tags)) AS c;

-- Nonconformal CRS (EPSG:6933) geodesic yaw verifies true-north to grid-azimuth conversion
-- (for accurate pitch/focal geometry, use a locally conformal metric CRS such as UTM).
WITH cam AS (
	SELECT ST_SetSRID(ST_MakePoint(10.0, 60.0), 4326)::geography AS g
),
cam_p AS (
	SELECT ST_Transform(g::geometry, 6933) AS pt FROM cam
),
tgt_pos AS (
	SELECT ST_Transform(ST_Project(g, 100.0, radians(45.0))::geometry, 6933) AS pt FROM cam
),
tgt_neg AS (
	SELECT ST_Transform(ST_Project(g, 100.0, radians(-45.0))::geometry, 6933) AS pt FROM cam
),
dsm AS (
	SELECT ST_AddBand(
		ST_MakeEmptyRaster(80, 80, ST_X(pt) - 200.0, ST_Y(pt) + 200.0, 5, -5, 0, 0, 6933),
		1, '32BF', 0.0, -9999
	) AS rast
	FROM cam_p
),
src AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(20, 20, 0, 20, 1, -1, 0, 0, 0), 1, '8BUI', 77, 0) AS rast
),
views AS (
	SELECT heading, ST_Orthorectify(s.rast, d.rast,
		jsonb_build_object('EXIF_FocalLengthIn35mmFilm', '50',
			'EXIF_GPSImgDirection', format('(%s)', heading),
			'xml:XMP', '<rdf:Description xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#" '
			'xmlns:drone-dji="http://www.dji.com/drone-dji/1.0/" '
			'drone-dji:GpsLatitude="60.0" drone-dji:GpsLongitude="10.0" '
			'drone-dji:AbsoluteAltitude="100.0" drone-dji:GimbalPitchDegree="-45.0"/>'),
		max_pixel_size => 50.0, algorithm => 'nearest'
	) AS rast
	FROM src s, dsm d, (VALUES (45), (-45)) AS angles(heading)
)
SELECT 'epsg6933-geodesic-yaw',
	max(ST_Value(rast, 1, tgt_pos.pt)) FILTER (WHERE heading = 45),
	max(ST_Value(rast, 1, tgt_neg.pt)) FILTER (WHERE heading = -45)
FROM views, tgt_pos, tgt_neg;

-- Bilinear ridge occlusion with camera at (11.5, 7.0, 10)
WITH src AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(100, 100, 0, 100, 1, -1, 0, 0, 0), '8BUI'::text, 99, 0) AS rast
),
dsm AS (
	SELECT ST_SetValue(
		ST_SetValue(
			ST_AddBand(ST_MakeEmptyRaster(14, 10, 0, 10, 1, -1, 0, 0, 32635), '32BF'::text, 0, -9999),
			1, 5, 7, 3.5
		),
		1, 5, 8, 3.5
	) AS rast
),
occ AS (
	SELECT ST_Orthorectify(src.rast, dsm.rast,
		ST_SetSRID(ST_MakePoint(11.5, 7.0, 10), 32635),
		-118.811, -40.761, 10.0, 0.0, 10.0, 1.0, 'nearest', 1, true) AS r
	FROM src, dsm
)
SELECT 'bilinear-ridge-cam-y7',
	ST_Value(occ.r, 1, ST_SetSRID(ST_MakePoint(1.5, 1.5), 32635)) IS NULL
FROM occ;

-- 16BF bilinear midpoint rounding to source NODATA=1 must remain valid
WITH src AS (
	SELECT ST_SetValue(ST_AddBand(ST_MakeEmptyRaster(2, 1, 0, 1, 1, -1, 0, 0, 0), '16BF'::text, 0.99951171875, 1.0), 1, 2, 1, 1.0009765625) AS rast
),
dsm AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(1, 1, 0, 1, 1, -1, 0, 0, 32637), '32BF'::text, 0, -9999) AS rast
)
SELECT '16bf-midpoint-nd1',
	(ST_SummaryStats(ST_Orthorectify(src.rast, dsm.rast, ST_SetSRID(ST_MakePoint(0.5, 0.5, 1), 32637), 0.0, -90.0, 1.0, 0.0, 10.0, NULL, 'bilinear', 1, false), 1, true)).count
FROM src, dsm;

-- Sloped 0.075 m edge fixture translated +1 m north gives identical valid counts
WITH src AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(16, 16, 0, 16, 1, -1, 0, 0, 0), '8BUI'::text, 77, 0) AS rast
),
dsm0 AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(16, 16, 500000, 5968200, 0.075, -0.075, 0, 0, 32635), '32BF'::text, 0, -9999),
		1, 1, 6, array_fill(0.1::double precision, ARRAY[1, 16])
	) AS rast
),
dsm1 AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(16, 16, 500000, 5968201, 0.075, -0.075, 0, 0, 32635), '32BF'::text, 0, -9999),
		1, 1, 6, array_fill(0.1::double precision, ARRAY[1, 16])
	) AS rast
),
o0 AS (
	SELECT ST_Orthorectify(src.rast, dsm0.rast, ST_SetSRID(ST_MakePoint(500000.6, 5968198.4, 1.0), 32635),
		0.0, -45.0, 16.0, 0.0, 10.0, 0.075, 'nearest', 1, false) AS r FROM src, dsm0
),
o1 AS (
	SELECT ST_Orthorectify(src.rast, dsm1.rast, ST_SetSRID(ST_MakePoint(500000.6, 5968199.4, 1.0), 32635),
		0.0, -45.0, 16.0, 0.0, 10.0, 0.075, 'nearest', 1, false) AS r FROM src, dsm1
)
SELECT 'sloped-edge-translation',
	(ST_SummaryStats(o0.r, 1, true)).count,
	(ST_SummaryStats(o1.r, 1, true)).count
FROM o0, o1;

-- Native and explicit pixel_size=1 agree on visibility mask at boundary slopes
WITH src AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(10, 10, 0, 10, 1, -1, 0, 0, 0), '8BUI'::text, 77, 0) AS rast
),
dsm AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(3, 3, 0, 3, 1, -1, 0, 0, 32635), '32BF'::text, 0, -9999),
		1, 1, 1, ARRAY[[0,1,2],[0,1,2],[0,1,2]]::double precision[][]
	) AS rast
),
n AS (
	SELECT ST_Orthorectify(src.rast, dsm.rast, ST_SetSRID(ST_MakePoint(2.5, 1.5, 12), 32635),
		0.0, -90.0, 10.0, max_pixel_size => 1.2, algorithm => 'nearest', check_occlusion => false) AS r
	FROM src, dsm
),
c AS (
	SELECT ST_Orthorectify(src.rast, dsm.rast, ST_SetSRID(ST_MakePoint(2.5, 1.5, 12), 32635),
		0.0, -90.0, 10.0, max_pixel_size => 1.2, pixel_size => 1.0, algorithm => 'nearest', check_occlusion => false) AS r
	FROM src, dsm
)
SELECT 'native-vs-unit-slope-parity', ST_IsEmpty(n.r), ST_IsEmpty(c.r), ST_AsBinary(n.r) = ST_AsBinary(c.r)
FROM n, c;

-- Small 0.5 m ridge on a 1000 m rising ray must occlude target (125, 375, 0)
WITH src AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(20, 20, 0, 20, 1, -1, 0, 0, 0), '8BUI'::text, 99, 0) AS rast
),
dsm_hi AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(5, 3, 0, 750, 250, -250, 0, 0, 32635), '32BF'::text, 0, -9999),
		1, 1, 1, ARRAY[[0,0,500.5,0,0],[0,0,500.5,0,0],[0,0,500.5,0,0]]::double precision[][]
	) AS rast
),
dsm_lo AS (
	SELECT ST_SetValues(
		ST_AddBand(ST_MakeEmptyRaster(5, 3, 0, 750, 250, -250, 0, 0, 32635), '32BF'::text, 0, -9999),
		1, 1, 1, ARRAY[[0,0,499.5,0,0],[0,0,499.5,0,0],[0,0,499.5,0,0]]::double precision[][]
	) AS rast
),
hi AS (
	SELECT ST_Orthorectify(src.rast, dsm_hi.rast, ST_SetSRID(ST_MakePoint(1125, 375, 1000), 32635),
		-90.0, -45.0, 100.0, max_pixel_size => 100.0, algorithm => 'nearest', check_occlusion => true) AS r
	FROM src, dsm_hi
),
lo AS (
	SELECT ST_Orthorectify(src.rast, dsm_lo.rast, ST_SetSRID(ST_MakePoint(1125, 375, 1000), 32635),
		-90.0, -45.0, 100.0, max_pixel_size => 100.0, algorithm => 'nearest', check_occlusion => true) AS r
	FROM src, dsm_lo
)
SELECT 'high-ray-small-ridge',
	NOT ST_IsEmpty(hi.r),
	CASE WHEN ST_Intersects(ST_Envelope(hi.r::geometry), ST_SetSRID(ST_MakePoint(125, 375), 32635))
	     THEN ST_Value(hi.r, 1, ST_SetSRID(ST_MakePoint(125, 375), 32635))
	END IS NULL,
	ST_Value(lo.r, 1, ST_SetSRID(ST_MakePoint(125, 375), 32635)) IS NOT NULL
FROM hi, lo;

-- Metadata heights (metres) convert to CRS linear units (US survey foot for EPSG:2263)
WITH pt AS (
	SELECT ST_Transform(ST_SetSRID(ST_MakePoint(1000050, 199950), 2263), 4326) AS g
),
dsm_ft AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(10, 10, 999500, 200500, 100, -100, 0, 0, 2263), '32BF'::text, 0, -9999) AS rast
),
src AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(100, 100, 0, 100, 1, -1, 0, 0, 0), '8BUI'::text, 77, 0) AS rast
),
meta AS (
	SELECT jsonb_build_object(
		'drone-dji:GpsLatitude', ST_Y(pt.g)::text,
		'drone-dji:GpsLongitude', ST_X(pt.g)::text,
		'drone-dji:RelativeAltitude', '100.0',
		'drone-dji:GimbalYawDegree', '0.0',
		'drone-dji:GimbalPitchDegree', '-90.0',
		'drone-dji:CalibratedFocalLength', '100.0'
	) AS doc
	FROM pt
),
r_ft AS (
	SELECT ST_Orthorectify(src.rast, dsm_ft.rast, meta.doc,
		max_pixel_size => 100.0, include_quality_bands => true) AS r
	FROM src, dsm_ft, meta
),
dsm_m AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(10, 10, 500000, 6000000, 10, -10, 0, 0, 32637), '32BF'::text, 0, -9999) AS rast
),
pt_m AS (
	SELECT ST_Transform(ST_SetSRID(ST_MakePoint(500050, 5999950), 32637), 4326) AS g
),
r_m AS (
	SELECT ST_Orthorectify(src.rast, dsm_m.rast, jsonb_build_object(
		'drone-dji:GpsLatitude', ST_Y(pt_m.g)::text,
		'drone-dji:GpsLongitude', ST_X(pt_m.g)::text,
		'drone-dji:RelativeAltitude', '100.0',
		'drone-dji:GimbalYawDegree', '0.0',
		'drone-dji:GimbalPitchDegree', '-90.0',
		'drone-dji:CalibratedFocalLength', '100.0'
	), max_pixel_size => 100.0, include_quality_bands => true) AS r
	FROM src, dsm_m, pt_m
)
SELECT 'metadata-foot-vs-metric-units',
	round(ST_Value(r_ft.r, 2, ST_SetSRID(ST_MakePoint(1000050, 199950), 2263))::numeric, 3),
	round(ST_Value(r_m.r, 2, ST_SetSRID(ST_MakePoint(500050, 5999950), 32637))::numeric, 3)
FROM r_ft, r_m;

-- Metadata yaw across the antimeridian preserves +90 deg eastward heading in EPSG:3857
WITH cam AS (
	SELECT ST_Transform(ST_SetSRID(ST_MakePoint(179.99999, 0.0), 4326), 3857) AS pt
),
dsm AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(40, 40, ST_X(pt) - 20.0, ST_Y(pt) + 20.0, 1, -1, 0, 0, 3857), '32BF'::text, 0, -9999) AS rast
	FROM cam
),
src AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(20, 20, 0, 20, 1, -1, 0, 0, 0), '8BUI'::text, 77, 0) AS rast
),
views AS (
	SELECT heading, ST_Orthorectify(src.rast, dsm.rast, jsonb_build_object(
		'drone-dji:GpsLatitude', '0.0',
		'drone-dji:GpsLongitude', '179.99999',
		'drone-dji:AbsoluteAltitude', '10.0',
		'drone-dji:GimbalYawDegree', heading::text,
		'drone-dji:GimbalPitchDegree', '-60.0',
		'drone-dji:CalibratedFocalLength', '30.0'
	), max_pixel_size => 100.0, algorithm => 'nearest') AS r
	FROM src, dsm, (VALUES (90), (-90)) AS a(heading)
),
centroids AS (
	SELECT heading, ST_X(ST_Centroid(ST_Envelope(r::geometry))) AS cx,
		ST_IsEmpty(r) AS empty
	FROM views
)
SELECT 'antimeridian-yaw',
	bool_and(NOT empty),
	max(cx) FILTER (WHERE heading = 90) > max(ST_X(cam.pt)),
	max(cx) FILTER (WHERE heading = -90) < max(ST_X(cam.pt))
FROM centroids, cam;

-- Exact -180 and +180 deg due-north headings must keep cy > cam_y (0 deg, not -90 deg)
WITH cases(lon) AS (VALUES (-180.0), (180.0)),
views AS (
	SELECT lon,
		ST_Transform(ST_SetSRID(ST_MakePoint(lon, 0.0), 4326), 3857) AS pt,
		ST_Orthorectify(
			ST_AddBand(ST_MakeEmptyRaster(20, 20, 0, 20, 1, -1, 0, 0, 0), '8BUI'::text, 77, 0),
			ST_AddBand(ST_MakeEmptyRaster(40, 40,
				ST_X(ST_Transform(ST_SetSRID(ST_MakePoint(lon, 0.0), 4326), 3857)) - 20.0,
				20.0, 1, -1, 0, 0, 3857), '32BF'::text, 0, -9999),
			jsonb_build_object(
				'drone-dji:GpsLatitude', '0.0',
				'drone-dji:GpsLongitude', lon::text,
				'drone-dji:AbsoluteAltitude', '10.0',
				'drone-dji:GimbalYawDegree', '0.0',
				'drone-dji:GimbalPitchDegree', '-60.0',
				'drone-dji:CalibratedFocalLength', '30.0'
			),
			max_pixel_size => 100.0, algorithm => 'nearest'
		) AS r
	FROM cases
)
SELECT 'antimeridian-exact-north',
	bool_and(NOT ST_IsEmpty(r)),
	bool_and(ST_Y(ST_Centroid(ST_Envelope(r::geometry))) > ST_Y(pt)),
	bool_and(abs(ST_X(ST_Centroid(ST_Envelope(r::geometry))) - ST_X(pt)) < 1.0)
FROM views;

-- Scoped XMP namespace resolution: sibling prefix reuse, nested default ns, and rebinding
SELECT 'xmp-namespace-scope',
	_st_orthorectify_xmp(
		'<x:xmpmeta xmlns:x="adobe:ns:meta/">'
		'<rdf:Description xmlns:d="http://example.com/other/" d:GpsLatitude="999.0"/>'
		'<rdf:Description xmlns:d="http://www.dji.com/drone-dji/1.0/" d:GpsLatitude="53.86"/>'
		'<rdf:Description xmlns="http://www.dji.com/drone-dji/1.0/">'
			'<other xmlns="http://example.com/other/"><AbsoluteAltitude>9999.0</AbsoluteAltitude></other>'
			'<AbsoluteAltitude>120.0</AbsoluteAltitude>'
		'</rdf:Description>'
		'<AbsoluteAltitude>555.0</AbsoluteAltitude>'
		'<rdf:Description xmlns:drone-dji="http://example.com/not-dji/" drone-dji:RelativeAltitude="888.0"/>'
		'</x:xmpmeta>'
	),
	_st_orthorectify_xmp(
		'<r xmlns:d="http://www.dji.com/drone-dji/1.0/">'
		'<x xmlns:d="urn:other"/>'
		'<d:RelativeAltitude>100</d:RelativeAltitude>'
		'</r>'
	);

-- Direct ST_CameraFromMetadata tests across all 3 usage levels
SELECT 'cam-meta-null',
	(c).camera_pos IS NULL, (c).yaw IS NULL, (c).pitch IS NULL,
	(c).roll IS NULL, (c).focal_length IS NULL, (c).flip_x IS NULL
FROM ST_CameraFromMetadata(NULL::jsonb) AS c;

-- Level 1: metadata-only returns EPSG:4326 POINT Z, true-north yaw, calibrated focal length
SELECT 'cam-meta-dji-only',
	ST_SRID(camera_pos), ST_AsText(camera_pos),
	yaw, pitch, roll, round(focal_length::numeric, 1), flip_x
FROM ST_CameraFromMetadata(
	'{"drone-dji:GpsLatitude":"+53.86", "drone-dji:GpsLongitude":"+27.58",
	  "drone-dji:AbsoluteAltitude":"+120.0", "drone-dji:GimbalYawDegree":"45.0",
	  "drone-dji:GimbalPitchDegree":"-60.0", "drone-dji:GimbalRollDegree":"2.5",
	  "drone-dji:CalibratedFocalLength":"2500.0"}'::jsonb
);

-- Level 1: 35mm-only focal length returns NULL when rast is NULL; EXIF FocalLength+FocalPlaneXResolution resolves
SELECT 'cam-meta-f35-null-vs-fp',
	a.focal_length IS NULL,
	round(b.focal_length::numeric, 2),
	a.flip_x, b.flip_x
FROM ST_CameraFromMetadata(
	'{"drone-dji:GpsLatitude":"53.86", "drone-dji:GpsLongitude":"27.58",
	  "drone-dji:AbsoluteAltitude":"100", "drone-dji:GimbalYawDegree":"0",
	  "drone-dji:GimbalPitchDegree":"-90", "EXIF_FocalLengthIn35mmFilm":"50",
	  "EXIF_Orientation":"2"}'::jsonb
) AS a,
ST_CameraFromMetadata(
	'{"EXIF_GPSLatitude":"(53) (51) (36.0)", "EXIF_GPSLatitudeRef":"N",
	  "EXIF_GPSLongitude":"(27) (34) (48.0)", "EXIF_GPSLongitudeRef":"E",
	  "EXIF_GPSAltitude":"(100)", "EXIF_GPSImgDirection":"(90)",
	  "Camera:Pitch":"0", "EXIF_FocalLength":"(4)",
	  "EXIF_FocalPlaneXResolution":"(10)", "EXIF_FocalPlaneResolutionUnit":"3"}'::jsonb
) AS b;

-- Level 2: with rast resolves 35mm focal length and HEIC pre-rotation guard
SELECT 'cam-meta-with-rast',
	round(raw.focal_length::numeric, 3), raw.roll, raw.flip_x,
	heic.roll, heic.flip_x
FROM ST_CameraFromMetadata(
	'{"drone-dji:GpsLatitude":"53.86", "drone-dji:GpsLongitude":"27.58",
	  "drone-dji:AbsoluteAltitude":"100", "drone-dji:GimbalYawDegree":"0",
	  "drone-dji:GimbalPitchDegree":"-90", "EXIF_FocalLengthIn35mmFilm":"43.266615305567875",
	  "EXIF_Orientation":"5", "EXIF_PixelXDimension":"4", "EXIF_PixelYDimension":"3"}'::jsonb,
	ST_MakeEmptyRaster(4, 3, 0, 0, 1)
) AS raw,
ST_CameraFromMetadata(
	'{"drone-dji:GpsLatitude":"53.86", "drone-dji:GpsLongitude":"27.58",
	  "drone-dji:AbsoluteAltitude":"100", "drone-dji:GimbalYawDegree":"0",
	  "drone-dji:GimbalPitchDegree":"-90", "EXIF_FocalLengthIn35mmFilm":"43.266615305567875",
	  "EXIF_Orientation":"5", "EXIF_PixelXDimension":"4", "EXIF_PixelYDimension":"3"}'::jsonb,
	ST_MakeEmptyRaster(3, 4, 0, 0, 1)
) AS heic;

-- Level 3: with dsm resolves RelativeAltitude + DSM, projects into DSM SRID, converts yaw, applies overrides
WITH dsm AS (
	SELECT ST_AddBand(ST_MakeEmptyRaster(60, 60, 538100, 5968200, 2, -2, 0, 0, 32635), 1, '32BF', 80.0, -9999) AS rast
),
src AS (
	SELECT ST_MakeEmptyRaster(40, 30, 0, 0, 1) AS rast
),
meta AS (
	SELECT '{"drone-dji:GpsLatitude":"53.86", "drone-dji:GpsLongitude":"27.58",
	         "drone-dji:RelativeAltitude":"40.0", "drone-dji:GimbalYawDegree":"45.0",
	         "Camera:Pitch":"30.0", "Camera:Roll":"1.5",
	         "drone-dji:CalibratedFocalLength":"1000.0"}'::jsonb AS doc
)
SELECT 'cam-meta-with-dsm-and-overrides',
	ST_SRID(a.camera_pos), round(ST_Z(a.camera_pos)::numeric, 1),
	a.pitch, a.roll, a.focal_length, a.flip_x,
	round((a.yaw - 45.0)::numeric, 2) <> 0.0,
	ST_SRID(b.camera_pos), round(ST_Z(b.camera_pos)::numeric, 1),
	b.yaw, b.pitch, b.roll
FROM dsm, src, meta,
LATERAL ST_CameraFromMetadata(meta.doc, src.rast, dsm.rast, 1, 5.0) AS a,
LATERAL ST_CameraFromMetadata(
	meta.doc, src.rast, dsm.rast, 1, 5.0,
	yaw_override => 12.0, pitch_override => -45.0, roll_override => 3.0,
	camera_pos_override => ST_SetSRID(ST_MakePoint(27.58, 53.86, 200.0), 4326)
) AS b;

-- Error checks
SELECT ST_Orthorectify(
	ST_AddBand(ST_MakeEmptyRaster(4, 4, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0),
	ST_AddBand(ST_MakeEmptyRaster(4, 4, 0, 4, 1, -1, 0, 0, 4978), 1, '32BF', 0, -9999),
	ST_SetSRID(ST_MakePoint(2, 2, 10), 4978), 0.0, -90.0, 4.0
);
SELECT ST_Orthorectify(
	ST_AddBand(ST_MakeEmptyRaster(4, 4, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0),
	ST_AddBand(ST_MakeEmptyRaster(4, 4, 0, 4, 1, -1, 0, 0, 32635), 1, '32BF', 0, -9999),
	ST_SetSRID(ST_MakePoint(2, 2), 32635), 0.0, -90.0, 4.0
);
SELECT ST_Orthorectify(
	ST_AddBand(ST_MakeEmptyRaster(4, 4, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0),
	ST_AddBand(ST_MakeEmptyRaster(4, 4, 0, 4, 0.001, -0.001, 0, 0, 4326), 1, '32BF', 0, -9999),
	ST_SetSRID(ST_MakePoint(2, 2, 10), 4326), 0.0, -90.0, 4.0
);
SELECT ST_Orthorectify(
	ST_AddBand(ST_MakeEmptyRaster(4, 4, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0),
	ST_AddBand(ST_MakeEmptyRaster(4, 4, 0, 4, 1, -1, 0, 0, 32635), 1, '32BF', 0, -9999),
	ST_SetSRID(ST_MakePoint(2, 2, 10), 32635), 0.0, -90.0, 0.0
);
SELECT ST_Orthorectify(
	ST_AddBand(ST_MakeEmptyRaster(4, 4, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0),
	ST_AddBand(ST_MakeEmptyRaster(4, 4, 0, 4, 1, -1, 0, 0, 32635), 1, '32BF', 0, -9999),
	ST_SetSRID(ST_MakePoint(2, 2, 10), 32635), 0.0, -90.0, 4.0, algorithm => 'cubic'
);
SELECT ST_Orthorectify(
	ST_AddBand(ST_MakeEmptyRaster(4, 4, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0),
	ST_AddBand(ST_MakeEmptyRaster(4, 4, 0, 4, 1, -1, 0, 0, 32635), 1, '32BF', 0, -9999),
	'{}'::jsonb
);
SELECT ST_Orthorectify(
	ST_AddBand(ST_MakeEmptyRaster(4, 4, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0),
	ST_AddBand(ST_MakeEmptyRaster(4, 4, 0, 4, 1, -1, 0, 0, 32635), 1, '32BF', 0, -9999),
	'{"EXIF_GPSLatitude":"(53) (51) (36.0)", "EXIF_GPSLongitude":"(27) (34) (48.0)",
	  "EXIF_GPSAltitude":"(100.0)"}'::jsonb
);
SELECT ST_Orthorectify(
	ST_AddBand(ST_MakeEmptyRaster(4, 4, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 1, 0),
	ST_AddBand(ST_MakeEmptyRaster(4, 4, 0, 4, 1, -1, 0, 0, 32635), 1, '32BF', 0, -9999),
	jsonb_build_object('xml:XMP',
		'<rdf:Description xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#" '
		'xmlns:drone-dji="http://www.dji.com/drone-dji/1.0/" '
		'drone-dji:GpsLatitude="+53.86" drone-dji:GpsLongitude="+27.58" '
		'drone-dji:AbsoluteAltitude="+120.0" drone-dji:GimbalYawDegree="0.0" '
		'drone-dji:GimbalPitchDegree="-90.0"/>')
);

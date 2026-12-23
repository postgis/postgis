DROP TABLE IF EXISTS raster_setvalues_rast;
CREATE TABLE raster_setvalues_rast AS
	SELECT 1 AS rid, ST_AddBand(ST_MakeEmptyRaster(5, 5, 0, 0, 1, -1, 0, 0, 0), 1, '8BUI', 0, 0) AS rast
;

DROP TABLE IF EXISTS raster_setvalues_geom;
CREATE TABLE raster_setvalues_geom AS
	SELECT 1 AS gid, 'SRID=0;POINT(2.5 -2.5)'::geometry geom UNION ALL
	SELECT 2 AS gid, 'SRID=0;POLYGON((1 -1, 4 -1, 4 -4, 1 -4, 1 -1))'::geometry geom UNION ALL
	SELECT 3 AS gid, 'SRID=0;POLYGON((0 0, 5 0, 5 -1, 1 -1, 1 -4, 0 -4, 0 0))'::geometry geom UNION ALL
	SELECT 4 AS gid, 'SRID=0;MULTIPOINT(0 0, 4 4, 4 -4)'::geometry
        ORDER BY gid
;

SELECT
	rid, gid, ST_DumpValues(ST_SetValue(rast, 1, geom, gid))
FROM raster_setvalues_rast t1
CROSS JOIN raster_setvalues_geom t2
ORDER BY rid, gid;

SELECT
	t1.rid, t2.gid, t3.gid, ST_DumpValues(ST_SetValues(rast, 1, ARRAY[ROW(t2.geom, t2.gid), ROW(t3.geom, t3.gid)]::geomval[]))
FROM raster_setvalues_rast t1
CROSS JOIN raster_setvalues_geom t2
CROSS JOIN raster_setvalues_geom t3
WHERE t2.gid = 1
	AND t3.gid = 2
ORDER BY t1.rid, t2.gid, t3.gid;

SELECT
	t1.rid, t2.gid, t3.gid, ST_DumpValues(ST_SetValues(rast, 1, ARRAY[ROW(t3.geom, t3.gid), ROW(t2.geom, t2.gid)]::geomval[]))
FROM raster_setvalues_rast t1
CROSS JOIN raster_setvalues_geom t2
CROSS JOIN raster_setvalues_geom t3
WHERE t2.gid = 1
	AND t3.gid = 2
ORDER BY t1.rid, t2.gid, t3.gid;

SELECT
	t1.rid, t2.gid, t3.gid, ST_DumpValues(ST_SetValues(rast, 1, ARRAY[ROW(t3.geom, t3.gid), ROW(t2.geom, t2.gid)]::geomval[]))
FROM raster_setvalues_rast t1
CROSS JOIN raster_setvalues_geom t2
CROSS JOIN raster_setvalues_geom t3
WHERE t2.gid = 1
	AND t3.gid = 3
ORDER BY t1.rid, t2.gid, t3.gid;

SELECT
	t1.rid, t2.gid, t3.gid, ST_DumpValues(ST_SetValues(rast, 1, ARRAY[ROW(t3.geom, t3.gid), ROW(t2.geom, t2.gid)]::geomval[]))
FROM raster_setvalues_rast t1
CROSS JOIN raster_setvalues_geom t2
CROSS JOIN raster_setvalues_geom t3
WHERE t2.gid = 1
	AND t3.gid = 4;

WITH foo AS (
	SELECT
		array_agg(gid) AS gid,
		ST_Union(geom) AS geom
	FROM raster_setvalues_geom
	WHERE gid IN (1,4)
)
SELECT
	t1.rid, t2.gid, ST_DumpValues(ST_SetValues(rast, 1, ARRAY[ROW(t2.geom, 99)]::geomval[]))
FROM raster_setvalues_rast t1
CROSS JOIN foo t2;

WITH foo AS (
	SELECT
		array_agg(gid) AS gid,
		ST_Union(geom) AS geom
	FROM raster_setvalues_geom
	WHERE gid IN (2,3)
)
SELECT
	t1.rid, t2.gid, ST_DumpValues(ST_SetValues(rast, 1, ARRAY[ROW(t2.geom, 99)]::geomval[]))
FROM raster_setvalues_rast t1
CROSS JOIN foo t2;

-- Repeated hits on the same cell (last value wins for points)
SELECT
	'repeat_pts',
	ST_Value(
		ST_SetValues(
			rast, 1,
			ARRAY[
				ROW('SRID=0;POINT(1.5 -1.5)'::geometry, 11),
				ROW('SRID=0;POINT(1.5 -1.5)'::geometry, 22),
				ROW('SRID=0;POINT(1.5 -1.5)'::geometry, 33)
			]::geomval[]
		),
		1, 2, 2
	)
FROM raster_setvalues_rast;

-- Repeated hits with keepnodata=true on a band with nodata=0
SELECT
	'repeat_keepnodata',
	ST_Value(
		ST_SetValues(
			rast, 1,
			ARRAY[
				ROW('SRID=0;POINT(1.5 -1.5)'::geometry, 11),
				ROW('SRID=0;POINT(1.5 -1.5)'::geometry, 22)
			]::geomval[],
			true
		),
		1, 2, 2
	)
FROM raster_setvalues_rast;

-- Empty geometry, NULL geometry, MULTIPOINT, out-of-extent point, and mixed order
SELECT
	'empty_null_multi_ooe',
	ST_DumpValues(
		ST_SetValues(
			rast, 1,
			ARRAY[
				ROW(NULL::geometry, 1),
				ROW('SRID=0;POINT EMPTY'::geometry, 2),
				ROW('SRID=0;MULTIPOINT((0.5 -0.5), (9.5 -9.5))'::geometry, 3),
				ROW('SRID=0;POINT(1.5 -1.5)'::geometry, 4),
				ROW('SRID=0;POINT(-1.5 1.5)'::geometry, 5)
			]::geomval[]
		)
	)
FROM raster_setvalues_rast;

-- Mixed POINT + POLYGON in both orders with preceding NULL/empty entries
SELECT
	'mixed_pt_poly',
	ST_DumpValues(
		ST_SetValues(
			rast, 1,
			ARRAY[
				ROW(NULL::geometry, 1),
				ROW('SRID=0;POINT EMPTY'::geometry, 2),
				ROW('SRID=0;POINT(2.5 -2.5)'::geometry, 10),
				ROW('SRID=0;POLYGON((1 -1, 4 -1, 4 -4, 1 -4, 1 -1))'::geometry, 20)
			]::geomval[]
		)
	)
FROM raster_setvalues_rast;

SELECT
	'mixed_poly_pt',
	ST_DumpValues(
		ST_SetValues(
			rast, 1,
			ARRAY[
				ROW(NULL::geometry, 1),
				ROW('SRID=0;POINT EMPTY'::geometry, 2),
				ROW('SRID=0;POLYGON((1 -1, 4 -1, 4 -4, 1 -4, 1 -1))'::geometry, 20),
				ROW('SRID=0;POINT(2.5 -2.5)'::geometry, 10)
			]::geomval[]
		)
	)
FROM raster_setvalues_rast;

-- keepnodata=true on an all-nodata band skips rasterization for both point and mixed arrays
SELECT
	'keepnodata_all_nodata_pts',
	(ST_SummaryStats(
		ST_SetValues(
			rast, 1,
			ARRAY[
				ROW('SRID=0;POINT(1.5 -1.5)'::geometry, 11),
				ROW('SRID=0;MULTIPOINT((2.5 -2.5), (3.5 -3.5))'::geometry, 22)
			]::geomval[],
			true
		)
	)).count
FROM raster_setvalues_rast;

SELECT
	'keepnodata_all_nodata_mixed',
	(ST_SummaryStats(
		ST_SetValues(
			rast, 1,
			ARRAY[
				ROW('SRID=0;POINT(1.5 -1.5)'::geometry, 11),
				ROW('SRID=0;POLYGON((1 -1, 4 -1, 4 -4, 1 -4, 1 -1))'::geometry, 22)
			]::geomval[],
			true
		)
	)).count
FROM raster_setvalues_rast;

-- Mixed-array rasterization error preserves original indices in preceding notices
SELECT
	'mixed_rasterize_err',
	ST_SetValues(
		rast, 1,
		ARRAY[
			ROW(NULL::geometry, 1),
			ROW('SRID=0;POINT EMPTY'::geometry, 2),
			ROW('SRID=0;POINT(1.5 -1.5)'::geometry, 3),
			ROW(ST_MakeEnvelope(0, -100000, 100000, 0, 0), 4)
		]::geomval[]
	)
FROM raster_setvalues_rast;

-- Empty member inside MULTIPOINT must not reuse previous point coordinates
SELECT
	'multipoint_empty_member',
	ST_DumpValues(
		ST_SetValues(
			rast, 1,
			ARRAY[
				ROW('SRID=0;MULTIPOINT((100000.5 -0.5),(0.5 -0.5))'::geometry, 11),
				ROW('SRID=0;MULTIPOINT(EMPTY,(1.5 -1.5))'::geometry, 22)
			]::geomval[]
		)
	)
FROM raster_setvalues_rast;

-- Mixed-array SRID mismatch reports original index
SELECT
	'mixed_srid_mismatch',
	(ST_SummaryStats(
		ST_SetValues(
			rast, 1,
			ARRAY[
				ROW(NULL::geometry, 1),
				ROW('SRID=0;POINT EMPTY'::geometry, 2),
				ROW('SRID=0;POINT(1.5 -1.5)'::geometry, 3),
				ROW('SRID=4326;POLYGON((1 -1, 4 -1, 4 -4, 1 -4, 1 -1))'::geometry, 4)
			]::geomval[]
		)
	)).count
FROM raster_setvalues_rast;

DROP TABLE IF EXISTS raster_setvalues_rast;
DROP TABLE IF EXISTS raster_setvalues_geom;

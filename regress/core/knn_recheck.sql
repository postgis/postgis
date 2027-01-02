-- create table
CREATE TABLE knn_recheck_geom(gid serial primary key, geom geometry);
INSERT INTO knn_recheck_geom(gid,geom)
SELECT ROW_NUMBER() OVER(ORDER BY x,y) AS gid, ST_Point(x*0.777,y*0.887) As geom
FROM generate_series(-100,1000, 7) AS x CROSS JOIN generate_series(-300,1000,9) As y;

INSERT INTO knn_recheck_geom(gid, geom)
SELECT 500000 + i, ST_Translate('LINESTRING(-100 300, 500 700, 400 123, 500 10000, 1 1)'::geometry, i*2000,0)
FROM generate_series(0,10) i;

INSERT INTO knn_recheck_geom(gid, geom)
SELECT 500100 + i, ST_Translate('POLYGON((100 800, 100 700, 400 123, 405 124, 100 800))'::geometry,0,i*2000)
FROM generate_series(0,3) i;


INSERT INTO knn_recheck_geom(gid,geom)
SELECT 600000 + ROW_NUMBER() OVER(ORDER BY gid) AS gid, ST_Translate(ST_Buffer(geom,8,15 ),100,300) As geom
FROM knn_recheck_geom
WHERE gid IN(1000, 10000, 2000,3000);


-- without index order should match st_distance order --
-- point check

SELECT '#1' As t, gid, ST_Distance( 'POINT(-305 998.5)'::geometry, geom)::numeric(10,2)
FROM knn_recheck_geom
ORDER BY 'POINT(-305 998.5)'::geometry <-> geom LIMIT 5;

-- linestring check
SELECT '#2' As t, gid, ST_Distance( 'MULTILINESTRING((-95 -300, 100 200, 100 323),(-50 2000, 30 6000))'::geometry, geom)::numeric(12,4)
FROM knn_recheck_geom
ORDER BY 'MULTILINESTRING((-95 -300, 100 200, 100 323),(-50 2000, 30 6000))'::geometry <-> geom LIMIT 5;

-- lateral check before index
SELECT '#3' As t, a.gid, b.gid As match, ST_Distance(a.geom, b.geom)::numeric(15,4) As true_rn, b.knn_dist::numeric(15,4)
FROM knn_recheck_geom As a
	LEFT JOIN
		LATERAL ( SELECT  gid, geom, a.geom <-> g.geom As knn_dist
			FROM knn_recheck_geom As g WHERE a.gid <> g.gid ORDER BY a.geom <-> g.geom LIMIT 5) As b ON true
	WHERE a.gid IN(1,500101)
ORDER BY a.gid, true_rn, b.gid;

-- create index and repeat
CREATE INDEX idx_knn_recheck_geom_gist ON knn_recheck_geom USING gist(geom);
vacuum analyze knn_recheck_geom;

set enable_seqscan = false;
SELECT '#1' As t, gid, ST_Distance( 'POINT(-305 998.5)'::geometry, geom)::numeric(10,2)
FROM knn_recheck_geom
ORDER BY 'POINT(-305 998.5)'::geometry <-> geom LIMIT 5;

-- linestring check
SELECT '#2' As t, gid, ST_Distance( 'MULTILINESTRING((-95 -300, 100 200, 100 323),(-50 2000, 30 6000))'::geometry, geom)::numeric(12,4)
FROM knn_recheck_geom
ORDER BY 'MULTILINESTRING((-95 -300, 100 200, 100 323),(-50 2000, 30 6000))'::geometry <-> geom LIMIT 5;

-- lateral check before index
SELECT '#3' As t, a.gid, b.gid As match, ST_Distance(a.geom, b.geom)::numeric(15,4) As true_rn, b.knn_dist::numeric(15,4)
FROM knn_recheck_geom As a
	LEFT JOIN
		LATERAL ( SELECT  gid, geom, a.geom <-> g.geom As knn_dist
			FROM knn_recheck_geom As g WHERE a.gid <> g.gid ORDER BY a.geom <-> g.geom LIMIT 5) As b ON true
	WHERE a.gid IN(1,500101)
ORDER BY a.gid, true_rn, b.gid;

DROP TABLE knn_recheck_geom;

-- A recheck can round below the distance between the float boxes.
-- Compare distances so that tied rows may arrive in either order.
CREATE TEMP TABLE knn_rounding(g geometry);
CREATE INDEX ON knn_rounding USING gist(g);
PREPARE knn_order(text, geometry, integer) AS
	SELECT $1, ARRAY(SELECT g <-> $2 FROM knn_rounding ORDER BY g <-> $2 LIMIT $3)
	         = ARRAY(SELECT ST_Distance(g, $2) FROM knn_rounding ORDER BY ST_Distance(g, $2) LIMIT $3);

-- All coordinates are exactly representable as floats. The X gap is 1.
INSERT INTO knn_rounding VALUES
	(ST_MakeLine(ST_Point(0, 0), ST_Point(-power(2.0::float8, -30), 49))),
	('POINT(3 0)');
EXECUTE knn_order('axis', ST_Point(1, power(2.0::float8, -30)), 1);

TRUNCATE knn_rounding;
INSERT INTO knn_rounding VALUES ('LINESTRING(-1e-16 0,0 -1e-16)'), ('POINT(3 3)');
EXECUTE knn_order('oblique', 'POINT(1 1)', 1);

-- The error scales with the coordinates even for a tiny gap.
INSERT INTO knn_rounding VALUES ('LINESTRING(2e-8 1e7,1 141000001454080)');
EXECUTE knn_order('large', 'POINT(1.0000004768371582 141000001454079.97)', 1);

TRUNCATE knn_rounding;
INSERT INTO knn_rounding VALUES
	('POLYGON((2.49999999999999 -2,2.5 -3.50000000000001,0.5 -2,2.49999999999999 -2))'),
	('LINESTRING(2.6 -2,4 -3.4)');
EXECUTE knn_order('polygon', 'POINT(3 -3.5)', 1);

INSERT INTO knn_rounding VALUES ('POINT(3 -3.5)'), ('POINT(3 -3)'), ('POINT(3 -4)'), ('POINT(5 5)');
EXECUTE knn_order('ties', 'POINT(3 -3.5)', 5);

-- The polygon page and the nearest point both have a bound of 0.5.
-- Lowering only leaf bounds can return a point before visiting the polygon.
TRUNCATE knn_rounding;
INSERT INTO knn_rounding SELECT ST_Point(3, -2) FROM generate_series(1, 350);
INSERT INTO knn_rounding VALUES (ST_Point(3, -3));
INSERT INTO knn_rounding SELECT 'POLYGON((2.49999999999999 -2,2.5 -3.50000000000001,0.5 -2,2.49999999999999 -2))'
FROM generate_series(1, 350);
ANALYZE knn_rounding;
EXECUTE knn_order('internal', 'POINT(3 -3.5)', 5);

-- Both boxes collapse to points at the limit of float coordinates.
TRUNCATE knn_rounding;
INSERT INTO knn_rounding VALUES
	('LINESTRING(3.4028234663852886e38 9.9999999999999994e38,3.4028234663853237e38 5.9000000000000347e39)');
EXECUTE knn_order('clamped', 'POINT(0 1.000000000000001e39)', 1);
DEALLOCATE knn_order;
DROP TABLE knn_rounding;

-- create table
CREATE TABLE knn_recheck_geog(gid serial primary key, geog geography);
INSERT INTO knn_recheck_geog(gid,geog)
SELECT ROW_NUMBER() OVER(ORDER BY x,y) AS gid, ST_Point(x*1.11,y*0.95)::geography As geog
FROM generate_series(-100,100, 1) AS x CROSS JOIN generate_series(-90,90,1) As y;

INSERT INTO knn_recheck_geog(gid, geog)
SELECT 500000, 'LINESTRING(-95 -10, -93 -10.5, -90 -10.6, -95 -10.5, -95 -10)'::geography;

INSERT INTO knn_recheck_geog(gid, geog)
SELECT 500001, 'POLYGON((-95 10, -95.6 10.5, -95.9 10.75, -95 10))'::geography;

INSERT INTO knn_recheck_geog(gid,geog)
SELECT 600000 + ROW_NUMBER() OVER(ORDER BY gid) AS gid, ST_Buffer(geog,1000) As geog
FROM knn_recheck_geog
WHERE gid IN(1000, 10000, 2000, 2614, 40000);


SELECT '#1g' As t, gid, ST_Distance( 'POINT(-95 -10)'::geography, geog, false)::numeric(12,4) ,
    ('POINT(-95 -10)'::geography <-> geog )::numeric(12,4)
FROM knn_recheck_geog
ORDER BY 'POINT(-95 -10)'::geography <-> geog LIMIT 5;

SELECT '#2g' As t, gid, ST_Distance( 'LINESTRING(75 10, 75 12, 80 20)'::geography, geog, false)::numeric(12,4),
    ('LINESTRING(75 10, 75 12, 80 20)'::geography <-> geog)::numeric(12,4) As knn_dist
FROM knn_recheck_geog
ORDER BY 'LINESTRING(75 10, 75 12, 80 20)'::geography <-> geog LIMIT 5;

-- lateral check before index
SELECT '#3g' As t, a.gid,  ARRAY(SELECT  gid
			FROM knn_recheck_geog As g WHERE a.gid <> g.gid ORDER BY ST_Distance(a.geog, g.geog, false) LIMIT 5) = ARRAY(SELECT  gid
			FROM knn_recheck_geog As g WHERE a.gid <> g.gid ORDER BY a.geog <-> g.geog LIMIT 5) As dist_order_agree
FROM knn_recheck_geog As a
	WHERE a.gid IN(500000,500010,1000)
ORDER BY a.gid;


-- create index and repeat
CREATE INDEX idx_knn_recheck_geog_gist ON knn_recheck_geog USING gist(geog);
vacuum analyze knn_recheck_geog;
set enable_seqscan = false;

SELECT '#1g' As t, gid, ST_Distance( 'POINT(-95 -10)'::geography, geog, false)::numeric(12,4) ,
    ('POINT(-95 -10)'::geography <-> geog )::numeric(12,4)
FROM knn_recheck_geog
ORDER BY 'POINT(-95 -10)'::geography <-> geog LIMIT 5;

SELECT '#2g' As t, gid, ST_Distance( 'LINESTRING(75 10, 75 12, 80 20)'::geography, geog, false)::numeric(12,4),
    ('LINESTRING(75 10, 75 12, 80 20)'::geography <-> geog)::numeric(12,4) As knn_dist
FROM knn_recheck_geog
ORDER BY 'LINESTRING(75 10, 75 12, 80 20)'::geography <-> geog LIMIT 5;

SELECT '#3g' As t, a.gid,  ARRAY(SELECT  g.gid
			FROM knn_recheck_geog As g WHERE a.gid <> g.gid ORDER BY ST_Distance(a.geog, g.geog, false) LIMIT 5) = ARRAY(SELECT  gid
			FROM knn_recheck_geog As g WHERE a.gid <> g.gid ORDER BY a.geog <-> g.geog LIMIT 5) As dist_order_agree
FROM knn_recheck_geog As a
	WHERE a.gid IN(500000,500010,1000)
ORDER BY a.gid;

DROP TABLE knn_recheck_geog;

--now the nd operator tests
-- create table and load
CREATE TABLE knn_recheck_geom_nd(gid serial primary key, geom geometry);
INSERT INTO knn_recheck_geom_nd(gid,geom)
SELECT ROW_NUMBER() OVER(ORDER BY x,y,z) AS gid, ST_MakePoint(x*0.777,y*0.887,z*1.05) As geom
FROM generate_series(-100,1000, 7) AS x ,
    generate_series(-300,1000,9) As y,
 generate_series(1005,10000,5555) As z ;

 -- 3d lines
INSERT INTO knn_recheck_geom_nd(gid, geom)
SELECT 500000 + i, ST_Translate('LINESTRING(-100 300 500, 500 700 600, 400 123 0, 500 10000 -1234, 1 1 5000)'::geometry, i*2000,0)
FROM generate_series(0,10) i;


-- 3d polygons
INSERT INTO knn_recheck_geom_nd(gid, geom)
SELECT 500100 + i, ST_Translate('POLYGON((100 800 5678, 100 700 5678, 400 123 5678, 405 124 5678, 100 800 5678))'::geometry,0,i*2000)
FROM generate_series(0,3) i;

-- polyhedral surface --
INSERT INTO knn_recheck_geom_nd(gid,geom)
SELECT 600000 + row_number() over(), ST_Translate(the_geom,100, 450,1000) As the_geom
		FROM (VALUES ( ST_GeomFromText(
'PolyhedralSurface(
((0 0 0, 0 0 1, 0 1 1, 0 1 0, 0 0 0)),
((0 0 0, 0 1 0, 1 1 0, 1 0 0, 0 0 0)), ((0 0 0, 1 0 0, 1 0 1, 0 0 1, 0 0 0)),  ((1 1 0, 1 1 1, 1 0 1, 1 0 0, 1 1 0)),
((0 1 0, 0 1 1, 1 1 1, 1 1 0, 0 1 0)),  ((0 0 1, 1 0 1, 1 1 1, 0 1 1, 0 0 1))
)') ) ,
( ST_GeomFromText(
'PolyhedralSurface(
((0 0 0, 0 0 1, 0 1 1, 0 1 0, 0 0 0)),
((0 0 0, 0 1 0, 1 1 0, 1 0 0, 0 0 0)) )') ) )
As foo(the_geom) ;

-- without index order should match st_3ddistance order --
-- point check
SELECT '#1nd-3' As t, gid, ST_3DDistance( 'POINT(-305 998.5 1000)'::geometry, geom)::numeric(12,4) As dist3d,
('POINT(-305 998.5 1000)'::geometry <<->> geom)::numeric(12,4) As dist_knn
FROM knn_recheck_geom_nd
ORDER BY 'POINT(-305 998.5 1000)'::geometry <<->> geom LIMIT 5;

-- linestring check
SELECT '#2nd-3' As t, gid, ST_3DDistance( 'MULTILINESTRING((-95 -300 5000, 105 451 1000, 100 323 200),(-50 2000 456, 30 6000 789))'::geometry::geometry, geom)::numeric(12,4),
 ('MULTILINESTRING((-95 -300 5000, 105 451 1000, 100 323 200),(-50 2000 456, 30 6000 789))'::geometry <<->> geom)::numeric(12,4) As knn_dist
FROM knn_recheck_geom_nd
ORDER BY 'MULTILINESTRING((-95 -300 5000, 105 451 1000, 100 323 200),(-50 2000 456, 30 6000 789))'::geometry <<->> geom LIMIT 5;

-- lateral test
SELECT '#3nd-3' As t, a.gid, b.gid As match, ST_3DDistance(a.geom, b.geom)::numeric(15,4) As true_rn, b.knn_dist::numeric(15,4)
FROM knn_recheck_geom_nd As a
	LEFT JOIN
		LATERAL ( SELECT  gid, geom, a.geom <<->> g.geom As knn_dist
			FROM knn_recheck_geom_nd As g WHERE a.gid <> g.gid ORDER BY a.geom <<->> g.geom LIMIT 5) As b ON true
	WHERE a.gid IN(1,600001)
ORDER BY a.gid, true_rn, b.gid;

-- create index and repeat
CREATE INDEX idx_knn_recheck_geom_nd_gist ON knn_recheck_geom_nd USING gist(geom gist_geometry_ops_nd);
vacuum analyze knn_recheck_geom_nd;
set enable_seqscan = false;
-- point check
SELECT '#1nd-3' As t, gid, ST_3DDistance( 'POINT(-305 998.5 1000)'::geometry, geom)::numeric(12,4) As dist3d,
('POINT(-305 998.5 1000)'::geometry <<->> geom)::numeric(12,4) As dist_knn
FROM knn_recheck_geom_nd
ORDER BY 'POINT(-305 998.5 1000)'::geometry <<->> geom LIMIT 5;

-- linestring check
SELECT '#2nd-3' As t, gid, ST_3DDistance( 'MULTILINESTRING((-95 -300 5000, 105 451 1000, 100 323 200),(-50 2000 456, 30 6000 789))'::geometry::geometry, geom)::numeric(12,4),
 ('MULTILINESTRING((-95 -300 5000, 105 451 1000, 100 323 200),(-50 2000 456, 30 6000 789))'::geometry <<->> geom)::numeric(12,4) As knn_dist
FROM knn_recheck_geom_nd
ORDER BY 'MULTILINESTRING((-95 -300 5000, 105 451 1000, 100 323 200),(-50 2000 456, 30 6000 789))'::geometry <<->> geom LIMIT 5;

-- lateral test
SELECT '#3nd-3' As t, a.gid, b.gid As match, ST_3DDistance(a.geom, b.geom)::numeric(15,4) As true_rn, b.knn_dist::numeric(15,4)
FROM knn_recheck_geom_nd As a
	LEFT JOIN
		LATERAL ( SELECT  gid, geom, a.geom <<->> g.geom As knn_dist
			FROM knn_recheck_geom_nd As g WHERE a.gid <> g.gid ORDER BY a.geom <<->> g.geom LIMIT 5) As b ON true
	WHERE a.gid IN(1,600001)
ORDER BY a.gid, true_rn, b.gid;


DROP TABLE knn_recheck_geom_nd;

-- #3573
SELECT '#3573', 'POINT M (0 0 13)'::geometry <<->> 'LINESTRING M (0 0 5, 0 1 6)'::geometry;

-- #3418
CREATE TABLE test_wo (geo geometry);
INSERT INTO test_wo VALUES
  ('0101000020E61000007D91D0967329E4BF6631B1F9B8D64A40'::geometry),
  ('0101000020E6100000E2AFC91AF510C1BFCDCCCCCCCCAC4A40'::geometry);
CREATE INDEX ON TEST_WO USING GIST (GEO);
analyze test_wo;
SET enable_seqscan = false;
SELECT '#3418' As ticket, ('0101000020E610000092054CE0D6DDE5BFCDCCCCCCCCAC4A40'::geometry <-> geo)::numeric(14,7), ST_Distance('0101000020E610000092054CE0D6DDE5BFCDCCCCCCCCAC4A40'::geometry, geo)::numeric(14,7)
FROM test_wo ORDER BY geo <->
('0101000020E610000092054CE0D6DDE5BFCDCCCCCCCCAC4A40'::geometry);
DROP TABLE test_wo;
set enable_seqscan to default;

-- #5782
CREATE TABLE t5782 ( l text, g geometry );
INSERT INTO t5782 VALUES
	('A', 'LINESTRING(18.00678831099686 69.0404811833497,18.006784630996860 69.04045431334970,18.00677727099686 69.0404005833497)'),
	('B', 'LINESTRING(18.00677727099686 69.0404005833497,18.006780950996863 69.04042744334969,18.00678831099686 69.0404811833497)');
CREATE INDEX ON t5782 USING GIST(g);
ANALYZE t5782;
SET enable_seqscan = false;
SELECT '#5782', l FROM t5782 ORDER BY g <-> 'POINT(18.006691126034692 69.04048768506776)'::geometry;
DROP TABLE t5782;
SET enable_seqscan to default;

--
-- https://trac.osgeo.org/postgis/ticket/6026
--
CREATE TABLE reproduce_6026 (
    id SERIAL PRIMARY KEY,
    geometry GEOMETRY(POLYGON, 28992)
);
INSERT INTO reproduce_6026 (geometry) VALUES
    (ST_GeomFromText('POLYGON ((133894.531 490000, 132700 490000, 132460 490000, 131703.958 489011.71, 131695 489000, 132880 489000, 132880 488416.725, 133206.605 488583.011, 134029.81 489022.36, 133917.695 490000, 133894.531 490000))', 28992)),
    (ST_GeomFromText('POLYGON ((138000 492000, 141276.49 492000, 141050 492550, 140967.11 492751.305, 139951.651 495217.42, 139490.072 495217.42, 136358.892 495217.42, 135900 495217.42, 135301.1 495217.42, 135118.887 495296.573, 135115.873 495264.338, 135106.301 495164.456, 135098.485 495065.802, 135090.476 494967.014, 135085.764 494917.296, 135078.439 494866.459, 135070.381 494817.483, 135060.353 494767.172, 135036.351 494674.319, 135017.779 494615.505, 134991.438 494544.049, 134972.66 494501.055, 134948.148 494446.666, 134922.544 494398.914, 134872.859 494311.273, 134859.929 494292.444, 134843.402 494264.587, 134815.107 494200.454, 134770.855 494120.756, 134728.422 494053.048, 134932.74 493923.77, 133708.3 491825.92, 133917.695 490000, 134029.81 489022.36, 138000 492000))', 28992)),
    (ST_GeomFromText('POLYGON ((131215.201 487105.005, 134029.81 486992.15, 134029.81 489022.36, 133206.605 488583.011, 132880 488416.725, 132198.685 488069.845, 131375.721 487651.916, 131199.012 487560.733, 131198.76 487560.603, 131215.201 487105.005))', 28992)),
    (ST_GeomFromText('POLYGON ((134029.81 489022.36, 136889.1 488581.7, 138000 492000, 134029.81 489022.36))', 28992)),
    (ST_GeomFromText('POLYGON ((133917.695 490000, 133708.3 491825.92, 133541.312 491951.805, 133460 491840, 132820 491000, 132210 490190, 132460 490000, 132700 490000, 133894.531 490000, 133917.695 490000))', 28992));

-- create index
CREATE INDEX reproduce_6026_x
ON reproduce_6026 USING GIST(geometry);
-- force index usage
SET enable_seqscan = OFF;
-- Reproduce error
SELECT '#6026', id
  FROM reproduce_6026
  ORDER BY geometry <-> ST_SetSRID(ST_MakePoint(133718, 489222), 28992)
  LIMIT 4;

DROP TABLE reproduce_6026;

-- Empty M point distance_nd must return NULL rather than reading uninitialized stack
SELECT 'distance_nd_empty_lhs', ('POINT M EMPTY'::geometry <<->> 'POINT M (0 0 0)'::geometry) IS NULL;
SELECT 'distance_nd_empty_rhs', ('POINT M (0 0 0)'::geometry <<->> 'POINT M EMPTY'::geometry) IS NULL;

-- Empty and NULL rows must sort after finite distances on a GiST <<->> scan.
CREATE TABLE knn_empty_nd (id int, g geometry);
INSERT INTO knn_empty_nd VALUES (1, NULL), (2, 'POINT M (0 0 1)'::geometry), (3, 'POINT M EMPTY'::geometry), (4, 'POINT M (0 0 5)'::geometry);
CREATE INDEX knn_empty_nd_idx ON knn_empty_nd USING gist(g gist_geometry_ops_nd);
SET enable_seqscan = off;
SET enable_indexscan = on;
SELECT 'knn_empty_nd_indexed_empty',
       (ids[1:2] = ARRAY[2, 4] AND array_length(ids, 1) = 4)
FROM (
	SELECT array_agg(id) AS ids FROM (
		SELECT id FROM knn_empty_nd ORDER BY g <<->> 'POINT M (0 0 0)'::geometry
	) s
) t;
RESET enable_seqscan;
RESET enable_indexscan;
DROP TABLE knn_empty_nd;

-- The index distance must not be above the operator's, not even by rounding
CREATE TABLE knn_nd_m (id int, g geometry);
INSERT INTO knn_nd_m SELECT i, ST_MakePointM(i, i, i) FROM generate_series(1, 20) AS i;
CREATE INDEX knn_nd_m_idx ON knn_nd_m USING gist(g gist_geometry_ops_nd);
SET enable_seqscan = off;
SELECT 'knn_nd_m_indexed', array_agg(id ORDER BY d, id) FROM (
	SELECT id, g <<->> 'POINT M (3 3 3)'::geometry AS d FROM knn_nd_m ORDER BY g <<->> 'POINT M (3 3 3)'::geometry
) s WHERE d > 20;
RESET enable_seqscan;
DROP TABLE knn_nd_m;

-- Extreme-range <<->> (strategy 13): points and non-point geometries at X = +-2e38
CREATE TABLE knn_nd_ext (id int, g geometry);
INSERT INTO knn_nd_ext VALUES
	(1, 'POINT M (-2e38 0 0)'::geometry),
	(2, 'POINT M (2e38 0 0)'::geometry),
	(3, 'LINESTRING M (2e38 0 0, 2e38 1 0)'::geometry);
CREATE INDEX knn_nd_ext_idx ON knn_nd_ext USING gist(g gist_geometry_ops_nd);
SET enable_seqscan = off;
SELECT 'knn_nd_ext_pts', array_agg(id ORDER BY d, id) FROM (
	SELECT id, g <<->> 'POINT M (-2e38 0 0)'::geometry AS d
	FROM knn_nd_ext ORDER BY g <<->> 'POINT M (-2e38 0 0)'::geometry
) s;
RESET enable_seqscan;
DROP TABLE knn_nd_ext;

-- Small 3D offset above a horizontal polygon must not snap to zero in project_point_on_plane()
CREATE TABLE knn_nd_tiny3d (id int, g geometry);
INSERT INTO knn_nd_tiny3d VALUES
	(1, 'POLYGON Z ((0 0 0, 10 0 0, 10 10 0, 0 10 0, 0 0 0))'::geometry),
	(2, 'POINT Z (5 5 0)'::geometry);
CREATE INDEX knn_nd_tiny3d_idx ON knn_nd_tiny3d USING gist(g gist_geometry_ops_nd);
SET enable_seqscan = off;
SELECT 'knn_nd_tiny3d', array_agg(id ORDER BY d, id) FROM (
	SELECT id, g <<->> 'POINT Z (5 5 1e-14)'::geometry AS d
	FROM knn_nd_tiny3d ORDER BY g <<->> 'POINT Z (5 5 1e-14)'::geometry
) s WHERE d > 0;
RESET enable_seqscan;
DROP TABLE knn_nd_tiny3d;

-- Strategy 20 (|=|): converging trajectories, 2^65 separation, and disjoint time (M)
CREATE TABLE knn_cpa_edge (id int, g geometry);
INSERT INTO knn_cpa_edge VALUES
	(1, 'LINESTRING M (0 0 0, 1000 0 10)'::geometry),
	(2, 'LINESTRING M (0 3.6893488147419103e19 0, 1000 3.6893488147419103e19 10)'::geometry),
	(3, 'LINESTRING M (0 0 100, 1000 0 110)'::geometry);
CREATE INDEX knn_cpa_edge_idx ON knn_cpa_edge USING gist(g gist_geometry_ops_nd);
SET enable_seqscan = off;
SELECT 'knn_cpa_edge', array_agg(id ORDER BY d NULLS LAST, id) FROM (
	SELECT id, g |=| 'LINESTRING M (0 0.0001 0, 1000 0.0001 10)'::geometry AS d
	FROM knn_cpa_edge ORDER BY g |=| 'LINESTRING M (0 0.0001 0, 1000 0.0001 10)'::geometry
) s;
RESET enable_seqscan;
DROP TABLE knn_cpa_edge;

-- Constant ordinate must not drift below the GiST bound during convex interpolation
CREATE TABLE knn_cpa_const (id int, g geometry);
INSERT INTO knn_cpa_const VALUES (1, 'LINESTRING M (0 30 0, 1 30 1)'::geometry);
CREATE INDEX knn_cpa_const_idx ON knn_cpa_const USING gist(g gist_geometry_ops_nd);
SET enable_seqscan = off;
SELECT 'knn_cpa_const', count(*) FROM (
	SELECT g |=| 'LINESTRING M (-1 31 0, 3 31 1)'::geometry AS d
	FROM knn_cpa_const ORDER BY g |=| 'LINESTRING M (-1 31 0, 3 31 1)'::geometry
) s WHERE d = 1;
RESET enable_seqscan;
DROP TABLE knn_cpa_const;

-- Direct point-to-point distance must not overflow at 1e200 or underflow at 1e-200
SELECT 'nd_pt_huge', ('POINT(0 0)'::geometry <<->> 'POINT(1e200 0)'::geometry) = 1e200;
SELECT 'nd_mp_huge', ('MULTIPOINT((1e200 0))'::geometry <<->> 'POINT(0 0)'::geometry) = 1e200;
SELECT 'nd_mp3d_order',
	('MULTIPOINT Z ((1e-200 0 0), (0 0 0))'::geometry <<->> 'POINT Z (0 0 0)'::geometry) = 0,
	('MULTIPOINT Z ((0 0 0), (1e-200 0 0))'::geometry <<->> 'POINT Z (0 0 0)'::geometry) = 0,
	('MULTIPOINT Z ((1e200 0 0))'::geometry <<->> 'POINT Z (0 0 0)'::geometry) = 1e200,
	('POINT Z (61 62 2)'::geometry <<->> 'POINT Z (0 0 0)'::geometry) = 87;
SELECT 'intersects3d_const_z',
	ST_3DIntersects('POINT Z (1 1 0.1)'::geometry, 'POLYGON Z ((0 0 0.1, 6 0 0.1, 0 6 0.1, 0 0 0.1))'::geometry),
	ST_3DIntersects('POINT Z (1 1 2)'::geometry, 'POLYGON Z ((0 0 0, 3 0 3, 0 4 4, 0 0 0))'::geometry),
	ST_3DIntersects('POINT Z (33 1 34)'::geometry, 'POLYGON Z ((32 0 32, 35 0 35, 32 4 36, 32 0 32))'::geometry),
	NOT ST_3DIntersects('POINT Z (0 0.0005 5e-14)'::geometry, 'POLYGON Z ((0 0 0, 100 0 -50, 0 0.001 0, 0 0 0))'::geometry);
CREATE TABLE knn_cpa_const2 (id int, g geometry);
INSERT INTO knn_cpa_const2 VALUES (1, 'LINESTRING M (0 30 0, 1 30 1)'::geometry);
CREATE INDEX knn_cpa_const2_idx ON knn_cpa_const2 USING gist(g gist_geometry_ops_nd);
SET enable_seqscan = off;
SELECT 'knn_cpa_const2', count(*) FROM (
	SELECT g |=| 'LINESTRING M (-4 31 0, 45 31.000000000000004 1)'::geometry AS d
	FROM knn_cpa_const2 ORDER BY g |=| 'LINESTRING M (-4 31 0, 45 31.000000000000004 1)'::geometry
) s WHERE d >= 1;
RESET enable_seqscan;
DROP TABLE knn_cpa_const2;
SELECT 'cpa_cross_exact',
	ST_CPAWithin('LINESTRING M (0 0 0, 2 0 2)'::geometry, 'LINESTRING M (2 0 0, 0 0 2)'::geometry, 0),
	ST_CPAWithin('LINESTRING M (0 0 0, 3 0 3)'::geometry, 'LINESTRING M (2 0 0, -1 0 3)'::geometry, 1e-12),
	ST_CPAWithin('LINESTRING M (0 0 0, 3 0 3)'::geometry, 'LINESTRING M (1 -1 0, 1 2 3)'::geometry, 1e-12);
SELECT 'cpa_ordinary_exact',
	ST_CPAWithin('LINESTRING M (1 7 0, 7 3 2)'::geometry, 'LINESTRING M (0 0 0, 0 4 2)'::geometry, 5),
	ST_DistanceCPA('LINESTRING M (-9 13 -1, 20 -4 1)'::geometry, 'LINESTRING M (0 0 -1, 5 1 1)'::geometry) = 5,
	ST_CPAWithin('LINESTRING ZM (0 0 0 0, 1 0 0 1)'::geometry, 'LINESTRING ZM (61 62 2 0, 62 62 2 1)'::geometry, 87);
SELECT 'cpa_sq_tie',
	ST_ClosestPointOfApproach('LINESTRING M (1 1.5e-8 -1, 2 1.5e-8 0, 3 0 1)'::geometry, 'LINESTRING M (0 0 -1, 2 0 1)'::geometry) = 1,
	NOT ST_CPAWithin('LINESTRING M (0 0 0, 1 0 1)'::geometry, 'LINESTRING M (1 1.5e-8 0, 2 1.5e-8 1)'::geometry, 1),
	ST_ClosestPointOfApproach('LINESTRING ZM (1 1 1 0, 1 1 1 1)'::geometry, 'LINESTRING ZM (0 0 0 0, 4e-160 -5e-160 1e-160 1)'::geometry) = 0;
SELECT 'cpa_cross_extreme',
	ST_DistanceCPA('LINESTRING M (0 0 0, 1e200 0 1)'::geometry, 'LINESTRING M (1e200 0 0, 0 0 1)'::geometry) = 0,
	ST_ClosestPointOfApproach('LINESTRING M (0 0 0, 1e200 0 1)'::geometry, 'LINESTRING M (1e200 0 0, 0 0 1)'::geometry) = 0.5,
	ST_DistanceCPA('LINESTRING M (0 0 0, 1e-200 0 1)'::geometry, 'LINESTRING M (1e-200 0 0, 0 0 1)'::geometry) = 0,
	ST_ClosestPointOfApproach('LINESTRING M (0 0 0, 1e-200 0 1)'::geometry, 'LINESTRING M (1e-200 0 0, 0 0 1)'::geometry) = 0.5;
SELECT 'nd_pt_tiny', ('POINT(0 0)'::geometry <<->> 'POINT(1e-200 0)'::geometry) > 0;
-- No closest line to take M from
SELECT 'nd_no_closest_line',
	(ST_MakePointM('NaN', 1, 1) <<->> 'LINESTRING M (1 1 1, 2 2 2)'::geometry) IS NOT NULL,
	('LINESTRING ZM (1e160 0 0 1, 0 1e160 0 2)'::geometry <<->> 'LINESTRING ZM (-1e160 0 0 1, 0 -1e160 0 2)'::geometry) IS NOT NULL;
-- Overflowing closest line still uses M-box fallback and preserves GiST KNN order
SELECT 'nd_overflow_m_box',
	('MULTILINESTRING ZM ((1e160 0 0 0, 0 0 0 0))'::geometry <<->> 'POINT ZM (0 0 0 10)'::geometry) = 10,
	('LINESTRING ZM (1e160 0 0 0, 0 0 0 0)'::geometry <<->> 'POINT ZM (0 0 0 10)'::geometry) = 10;
CREATE TEMP TABLE knn_overflow_m(g geometry);
INSERT INTO knn_overflow_m VALUES
	('MULTILINESTRING ZM ((1e160 0 0 0, 0 0 0 0))'),
	('LINESTRING ZM (1e160 0 0 0, 0 0 0 0)');
SELECT 'nd_overflow_4d_box',
	('LINESTRING ZM (1e160 0 0 0, 0 0 0 0)'::geometry <<->> 'POINT ZM (0 24 0 10)'::geometry) = 26,
	('POINT ZM (0 24 0 10)'::geometry <<->> 'LINESTRING ZM (1e160 0 0 0, 0 0 0 0)'::geometry) = 26,
	('MULTILINESTRING ZM ((1e160 0 0 0, 0 0 0 0))'::geometry <<->> 'POINT ZM (0 24 0 10)'::geometry) = 26,
	('POINT ZM (0 24 0 10)'::geometry <<->> 'MULTILINESTRING ZM ((1e160 0 0 0, 0 0 0 0))'::geometry) = 26;
ALTER TABLE knn_overflow_m ADD COLUMN id int;
UPDATE knn_overflow_m SET id = CASE WHEN GeometryType(g) = 'MULTILINESTRING' THEN 1 ELSE 2 END;
INSERT INTO knn_overflow_m (id, g) VALUES (0, 'POINT ZM (0 24 0 10)'::geometry);
CREATE INDEX ON knn_overflow_m USING gist (g gist_geometry_ops_nd);
SET enable_seqscan = off;
SELECT 'nd_overflow_m_idx', count(*) FROM (
	SELECT g FROM knn_overflow_m ORDER BY g <<->> 'POINT ZM (0 0 0 10)'::geometry
) q;
SELECT 'nd_overflow_4d_idx', ids[1] = 0 AND array_length(ids, 1) = 3 FROM (
	SELECT array_agg(id) AS ids FROM (
		SELECT id FROM knn_overflow_m ORDER BY g <<->> 'POINT ZM (0 24 0 10)'::geometry
	) s
) q;
RESET enable_seqscan;
DROP TABLE knn_overflow_m;

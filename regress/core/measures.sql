
select '113', ST_area2d('MULTIPOLYGON( ((0 0, 10 0, 10 10, 0 10, 0 0)),( (0 0, 10 0, 10 10, 0 10, 0 0),(5 5, 7 5, 7 7 , 5 7, 5 5) ) ,( (0 0, 10 0, 10 10, 0 10, 0 0),(5 5, 7 5, 7 7, 5 7, 5 5),(1 1,2 1, 2 2, 1 2, 1 1) ) )'::GEOMETRY) as value;

select '114', ST_perimeter2d('MULTIPOLYGON( ((0 0, 10 0, 10 10, 0 10, 0 0)),( (0 0, 10 0, 10 10, 0 10, 0 0),(5 5, 7 5, 7 7 , 5 7, 5 5) ) ,( (0 0, 10 0, 10 10, 0 10, 0 0),(5 5, 7 5, 7 7, 5 7, 5 5),(1 1,2 1, 2 2, 1 2, 1 1) ) )'::GEOMETRY) as value;

select '115', ST_3DPerimeter('MULTIPOLYGON( ((0 0 0, 10 0 0, 10 10 0, 0 10 0, 0 0 0)),( (0 0 0, 10 0 0, 10 10 0, 0 10 0, 0 0 0),(5 5 0, 7 5 0, 7 7  0, 5 7 0, 5 5 0) ) ,( (0 0 1, 10 0 1, 10 10 1, 0 10 1, 0 0 1),(5 5 1, 7 5 1, 7 7 1, 5 7 1, 5 5 1),(1 1 1,2 1 1, 2 2 1, 1 2 1, 1 1 1) ) )'::GEOMETRY) as value;

select '116', ST_length2d('MULTILINESTRING((0 0, 1 1),(0 0, 1 1, 2 2) )'::GEOMETRY)::numeric(12,6) as value;
select '117', ST_3dlength('MULTILINESTRING((0 0, 1 1),(0 0, 1 1, 2 2) )'::GEOMETRY)::numeric(12,6) as value;
select '118', ST_3dlength('MULTILINESTRING((0 0 0, 1 1 1),(0 0 0, 1 1 1, 2 2 2) )'::GEOMETRY)::numeric(12,6) as value;

select '134', ST_Distance('POINT(1 2)', 'POINT(1 2)');
select '135', ST_Distance('POINT(5 0)', 'POINT(10 12)');

select '136', ST_Distance('POINT(0 0)', ST_translate('POINT(0 0)', 5, 12, 0));

-- postgis-users/2006-May/012174.html
select 'dist', ST_Distance(a,b), ST_Distance(b,a) from (
	select 'POLYGON((0 0, 0 10, 10 10, 10 0, 0 0))'::geometry as a,
		'POLYGON((11 0, 11 10, 20 10, 20 0, 11 0),
			(15 5, 15 8, 17 8, 17 5, 15 5))'::geometry as b
	) as foo;

--#1502
SELECT '#1502', ST_Dwithin(a,b,0.0)  from
(SELECT 'LINESTRING(-97364 -97364, 9736.4 9736.4)'::geometry a, 'POINT(0 0)'::geometry b ) foo;

--st_shortestline

select 'st_shortestline_134', st_astext(st_shortestline('POINT(1 2)', 'POINT(1 2)'));
select 'st_shortestline_135', st_astext(st_shortestline('POINT(5 0)', 'POINT(10 12)'));

select 'st_shortestline_136', st_astext(st_shortestline('POINT(0 0)', ST_translate('POINT(0 0)', 5, 12, 0)));

-- postgis-users/2006-May/012174.html
select 'st_shortestline_dist', st_astext(st_shortestline(a,b)), st_astext(st_shortestline(b,a)) from (
	select 'POLYGON((0 0, 0 10, 10 10, 10 0, 0 0))'::geometry as a,
		'POLYGON((11 0, 12 10, 20 10, 20 0, 11 0),
			(15 5, 15 8, 17 8, 17 5, 15 5))'::geometry as b
	) as foo;

--st_maxdistance

select 'st_maxdistance_134', st_maxdistance('POINT(1 2)', 'POINT(1 2)');
select 'st_maxdistance_135', st_maxdistance('POINT(5 0)', 'POINT(10 12)');

select 'st_maxdistance_136', st_maxdistance('POINT(0 0)', ST_translate('POINT(0 0)', 5, 12, 0));
select 'st_maxdistance_1arg', st_maxdistance('LINESTRING(0 0,3 4,6 0)'::geometry);

-- postgis-users/2006-May/012174.html
select 'st_maxdistance_dist', st_maxdistance(a,b)::numeric(12,6), st_maxdistance(b,a)::numeric(12,6) from (
	select 'POLYGON((0 0, 0 10, 10 10, 10 0, 0 0))'::geometry as a,
		'POLYGON((11 0, 11 10, 20 10, 20 0, 11 0),
			(15 5, 15 8, 17 8, 17 5, 15 5))'::geometry as b
	) as foo;

--st_longestline

select 'st_longestline_134', st_astext(st_longestline('POINT(1 2)', 'POINT(1 2)'));
select 'st_longestline_135', st_astext(st_longestline('POINT(5 0)', 'POINT(10 12)'));

select 'st_longestline_136', st_astext(st_longestline('POINT(0 0)', ST_translate('POINT(0 0)', 5, 12, 0)));
select 'st_longestline_1arg', st_astext(st_longestline('LINESTRING(0 0,3 4,6 0)'::geometry));

-- postgis-users/2006-May/012174.html
select 'st_longestline_dist', st_astext(st_longestline(a,b)), st_astext(st_longestline(b,a)) from (
	select 'POLYGON((0 0, 0 10, 10 10, 10 0, 0 0))'::geometry as a,
		'POLYGON((11 0, 11 10, 20 10, 20 0, 11 0),
			(15 5, 15 8, 17 8, 17 5, 15 5))'::geometry as b
	) as foo;

select 'distancetest1',
	ST_Distance(a, b),
	st_maxdistance(a, b),
	st_astext(st_shortestline(a,b)),
	st_astext(st_shortestline(b,a)),
	st_astext(st_longestline(a,b)),
	st_astext(st_longestline(b,a)) from (
select
	ST_GeomFromText('MULTILINESTRING((17 16, 16 17, 17 18, 17 17, 17 16), (28 35,29 39, 30 35))') as a,
	ST_GeomFromText('MULTIPOLYGON(((-1 -1, -1 25, 25 25, 25 -1, -1 -1), (14 14,14 19,19 19,19 14,14 14)),((33 35,33 40, 35 40, 35 35, 33 35)))') as b
) as foo;

select  'distancetest2',
	ST_Distance(a, b),
	st_maxdistance(a, b),
	round(st_x(st_startpoint(st_shortestline(a,b)))::numeric, 10),
	round(st_y(st_startpoint(st_shortestline(a,b)))::numeric, 10),
	round(st_x(st_endpoint(st_shortestline(a,b)))::numeric, 10),
	round(st_y(st_endpoint(st_shortestline(a,b)))::numeric, 10),
	st_astext(st_longestline(a,b)),
	st_astext(st_longestline(b,a)) from (
select
	ST_GeomFromText('LINESTRING(-40 -20 , 4 2)') as a,
	ST_GeomFromText('LINESTRING(-10 20, 1 -2)') as b
) as foo;

select 'distancepoly1',
	ST_Distance(a, b),
	st_maxdistance(a, b),
	st_astext(st_shortestline(a,b)),
	st_astext(st_shortestline(b,a)),
	st_astext(st_longestline(a,b)),
	st_astext(st_longestline(b,a)) from (
select
	ST_GeomFromText('MULTIPOLYGON(((17 16, 16 17, 17 18, 17 17, 17 16)), ((28 35,29 39, 30 35, 28 35)))') as a,
	ST_GeomFromText('MULTIPOLYGON(((-1 -1, -1 25, 25 25, 25 -1, -1 -1), (14 14,14 19,19 19,19 14,14 14)),((33 35,33 40, 35 40, 35 35, 33 35)))') as b
) as foo;

select 'distancepoly2',
		ST_Distance(a, b),
		st_maxdistance(a, b)::numeric(12,6),
		st_astext(st_shortestline(a,b)),
		st_astext(st_shortestline(b,a)),
		st_astext(st_longestline(a,b)),
		st_astext(st_longestline(b,a)) from (
	select ST_GeomFromText('POLYGON((17 14, 16 17, 17 18, 17 17, 17 14))') as a,
			ST_GeomFromText('POLYGON((-1 -1, -1 25, 25 25, 25 -1, -1 -1), (14 14,14 19,19 19,19 14,14 14))') as b
	) as foo;

select 'distancepoly3',
		ST_Distance(a, b),
		st_maxdistance(a, b)::numeric(12,6),
		st_astext(st_shortestline(a,b)),
		st_astext(st_shortestline(b,a)),
		st_astext(st_longestline(a,b)),
		st_astext(st_longestline(b,a)) from (
	select ST_GeomFromText('POLYGON((17 16, 16 17, 17 19, 17 17, 17 16))') as a,
			ST_GeomFromText('POLYGON((-1 -1, -1 25, 25 25, 25 -1, -1 -1), (14 14,14 19,19 19,19 14,14 14))') as b
	) as foo;

select 'distancepoly4',
		ST_Distance(a, b),
			st_maxdistance(a, b)::numeric(12,6),
				st_astext(st_shortestline(a,b)),
					st_astext(st_shortestline(b,a)),
						st_astext(st_longestline(a,b)),
							st_astext(st_longestline(b,a)) from (
	select ST_GeomFromText('POLYGON((17 16, 16 17, 16 20, 18 20, 18 17, 17 16))') as a,
			ST_GeomFromText('POLYGON((-1 -1, -1 25, 25 25, 25 -1, -1 -1), (14 14,14 19,19 19,19 14,14 14))') as b
	) as foo;

select 'distancepoly5',
		ST_Distance(a, b),
			st_maxdistance(a, b)::numeric(12,6),
				st_astext(st_shortestline(a,b)),
					st_astext(st_shortestline(b,a)),
						st_astext(st_longestline(a,b)),
							st_astext(st_longestline(b,a)) from (
	select ST_GeomFromText('POLYGON((17 12, 16 17, 17 18, 17 17, 17 12))') as a,
			ST_GeomFromText('POLYGON((-1 -1, -1 25, 25 25, 25 -1, -1 -1), (14 14,14 19,19 19,19 14,14 14))') as b
	) as foo;

select 'distancepoly6',
		ST_Distance(a, b),
			st_maxdistance(a, b)::numeric(12,6),
				st_astext(st_shortestline(a,b)),
					st_astext(st_shortestline(b,a)),
						st_astext(st_longestline(a,b)),
							st_astext(st_longestline(b,a)) from (
	select ST_GeomFromText('POLYGON((2 2, 2 3, 3 3, 3 2, 2 2))') as a,
			ST_GeomFromText('POLYGON((-1 -1, -1 25, 25 25, 25 -1, -1 -1), (14 14,14 19,19 19,19 14,14 14))') as b
	) as foo;

--3D Distance functions

SELECT '3dDistancetest1',
	ST_3DDistance(a,b)::numeric(12,6),
		ST_3DMaxDistance(a,b)::numeric(12,6),
			ST_3DDWithin(a,b,5),
				ST_3DDFullyWithin(a,b,5),
					ST_ASEWKT(ST_3DShortestline(a,b)),
						ST_ASEWKT(ST_3DClosestpoint(a,b)),
							ST_ASEWKT(ST_3DLongestline(a,b)) FROM (
	SELECT 'POINT(1 1 1)'::geometry as a, 'POINT(3 2 7)'::geometry as b
	) as foo;

SELECT '3dDistancetest2',
	ST_3DDistance(a,b),
		ST_3DMaxDistance(a,b)::numeric(12,6),
			ST_3DDWithin(a,b,5),
				ST_3DDFullyWithin(a,b,5),
					ST_ASEWKT(ST_3DShortestline(a,b)),
						ST_ASEWKT(ST_3DClosestpoint(a,b)),
							ST_ASEWKT(ST_3DLongestline(a,b)) FROM (
	SELECT 'POINT(1 1 1)'::geometry as a, 'LINESTRING(0 0 0, 2 2 2)'::geometry as b
	) as foo;

SELECT '3dDistancetest3',
	ST_3DDistance(a,b)::numeric(12,6),
		ST_3DMaxDistance(a,b)::numeric(12,6),
			ST_3DDWithin(a,b,5),
				ST_3DDFullyWithin(a,b,5),
					ST_ASEWKT(ST_SnapToGrid(ST_3DShortestline(a,b), 1e-14)),
						ST_ASEWKT(ST_3DClosestpoint(a,b)),
							ST_ASEWKT(ST_3DLongestline(a,b)) FROM (
	SELECT 'POINT(1 1 1)'::geometry as a, 'LINESTRING(5 2 6, -3 -2 4)'::geometry as b
	) as foo;

SELECT '3dDistancetest4',
	ST_3DDistance(a,b),
		ST_3DMaxDistance(a,b)::numeric(12,6),
			ST_3DDWithin(a,b,5),
				ST_3DDFullyWithin(a,b,5),
					ST_ASEWKT(ST_3DShortestline(a,b)),
						ST_ASEWKT(ST_3DClosestpoint(a,b)),
							ST_ASEWKT(ST_3DLongestline(a,b)) FROM (
	SELECT  'LINESTRING(1 1 3, 5 7 8)'::geometry  as a, 'POINT(1 1 1)'::geometry as b
	) as foo;

	SELECT '3dDistancetest5',
	ST_3DDistance(a,b),
		ST_3DMaxDistance(a,b),
			ST_3DDWithin(a,b,5),
				ST_3DDFullyWithin(a,b,5),
					ST_ASEWKT(ST_3DShortestline(a,b)),
						ST_ASEWKT(ST_3DClosestpoint(a,b)),
							ST_ASEWKT(ST_3DLongestline(a,b)) FROM (
	SELECT  'LINESTRING(1 0 5, 11 0 5)'::geometry  as a, 'LINESTRING(5 2 0, 5 2 10, 5 0 13)'::geometry as b
	) as foo;

SELECT '3dDistancetest6',
	ST_3DDistance(a,b) FROM (
	SELECT 'LINESTRING(1 1 1 , 2 2 2)'::geometry as a, 'POLYGON((0 0 0, 2 2 2, 3 3 3, 0 0 0))'::geometry as b) as foo;

SELECT '3dDistancetest7',
	ST_3DDistance(a,b) FROM (
	SELECT 'LINESTRING(1 1 1 , 2 2 2)'::geometry as a, 'POLYGON((0 0 0, 2 2 2, 3 3 1, 0 0 0))'::geometry as b) as foo;

-- 3D mixed dimmentionality #2034
--closestpoint with 2d as first point and 3d as second
select st_astext(st_3dclosestpoint('linestring(0 0,1 1,2 0)'::geometry, 'linestring(0 2 3, 3 2 3)'::geometry));

--closestpoint with 3d as first point and 2d as second
select st_astext(st_3dclosestpoint('linestring(0 0 1,1 1 2,2 0 3)'::geometry, 'linestring(0 2, 3 2)'::geometry));

--shortestline with 2d as first point and 3d as second
select st_astext(st_3dshortestline('linestring(0 0,1 1,2 0)'::geometry, 'linestring(0 2 3, 3 2 3)'::geometry));

--shortestline with 3d as first point and 2d as second
select st_astext(st_3dshortestline('linestring(0 0 1,1 1 2,2 0 3)'::geometry, 'linestring(0 2, 3 2)'::geometry));

--distance with 2d as first point and 3d as second
select st_3ddistance('linestring(0 0,1 1,2 0)'::geometry, 'linestring(0 2 3, 3 2 3)'::geometry);

--distance with 3d as first point and 2d as second
select st_3ddistance('linestring(0 0 1,1 1 2,2 0 3)'::geometry, 'linestring(0 2, 3 2)'::geometry);

-- Empty operands return SQL NULL from the 3D closest-point family.
select 'empty-3dclosestpoint-first', ST_3DClosestPoint('POINT Z EMPTY'::geometry, 'LINESTRING(0 0,1 1)'::geometry) IS NULL;
select 'empty-3dclosestpoint-second', ST_3DClosestPoint('LINESTRING(0 0,1 1)'::geometry, 'POINT Z EMPTY'::geometry) IS NULL;
select 'empty-3dshortestline-first', ST_3DShortestLine('POINT Z EMPTY'::geometry, 'LINESTRING(0 0,1 1)'::geometry) IS NULL;
select 'empty-3dshortestline-second', ST_3DShortestLine('LINESTRING(0 0,1 1)'::geometry, 'POINT Z EMPTY'::geometry) IS NULL;
select 'empty-3dlongestline-first', ST_3DLongestLine('POINT Z EMPTY'::geometry, 'LINESTRING(0 0,1 1)'::geometry) IS NULL;
select 'empty-3dlongestline-second', ST_3DLongestLine('LINESTRING(0 0,1 1)'::geometry, 'POINT Z EMPTY'::geometry) IS NULL;

select ST_AsText(ST_3DClosestPoint('POINT(0 0 0)', 'POINT(0 0)'));
select ST_AsText(ST_3DShortestLine('LINESTRING(2 1, 3 0)', 'LINESTRING(0 0 2, 3 3 -4)'));

-- Area of an empty polygon
select 'emptyPolyArea', st_area('POLYGON EMPTY');

-- Area of an empty linestring
select 'emptyLineArea', st_area('LINESTRING EMPTY');

-- Area of an empty point
select 'emptyPointArea', st_area('POINT EMPTY');

-- Area of an empty multipolygon
select 'emptyMultiPolyArea', st_area('MULTIPOLYGON EMPTY');

-- Area of an empty multilinestring
select 'emptyMultiLineArea', st_area('MULTILINESTRING EMPTY');

-- Area of an empty multilipoint
select 'emptyMultiPointArea', st_area('MULTIPOINT EMPTY');

-- Area of an empty collection
select 'emptyCollectionArea', st_area('GEOMETRYCOLLECTION EMPTY');

--
select 'spheroidLength1_deprecated', round(ST_LengthSpheroid('MULTILINESTRING((-118.584 38.374,-118.583 38.5),(-71.05957 42.3589 , -71.061 43))'::geometry,'SPHEROID["GRS_1980",6378137,298.257222101]'::spheroid)::numeric,5);
select 'spheroidLength1', round(ST_LengthSpheroid('MULTILINESTRING((-118.584 38.374,-118.583 38.5),(-71.05957 42.3589 , -71.061 43))'::geometry,'SPHEROID["GRS_1980",6378137,298.257222101]'::spheroid)::numeric,5);

select 'length2d_spheroid', ST_Length2DSpheroid('LINESTRING(0 0 0, 0 0 100)'::geometry, 'SPHEROID["GRS_1980",6378137,298.257222101]');
select 'length_spheroid', ST_LengthSpheroid('LINESTRING(0 0 0, 0 0 100)'::geometry, 'SPHEROID["GRS_1980",6378137,298.257222101]');


-- Solid intersects solid when contains it
select '#4278.1', ST_3DIntersects('BOX3D(0 0 0, 1 1 1)'::box3d::geometry, 'BOX3D(-1 -1 -1, 2 2 2)'::box3d::geometry);
select '#4278.2', ST_3DDistance('BOX3D(0 0 0, 1 1 1)'::box3d::geometry, 'BOX3D(-1 -1 -1, 2 2 2)'::box3d::geometry);
-- cast to text and back as a way of getting rid of solid flag
select '#4278.3', ST_3DIntersects('BOX3D(0 0 0, 1 1 1)'::box3d::geometry::text::geometry, 'BOX3D(-1 -1 -1, 2 2 2)'::box3d::geometry::text::geometry);
select '#4278.4', ST_3DDistance('BOX3D(0 0 0, 1 1 1)'::box3d::geometry::text::geometry, 'BOX3D(-1 -1 -1, 2 2 2)'::box3d::geometry::text::geometry);


SELECT '#4328.1', ST_Intersects('TIN(((0 0,1 0,0 1,0 0)))'::geometry, 'POINT(.1 .1)'::geometry), ST_3DIntersects('TIN(((0 0,1 0,0 1,0 0)))'::geometry, 'POINT(.1 .1)'::geometry);
SELECT '#4328.2', ST_Intersects('TIN(((0 0,1 0,0 1,0 0)))'::geometry, 'LINESTRING(.1 .1, .2 .2)'::geometry), ST_3DIntersects('TIN(((0 0,1 0,0 1,0 0)))'::geometry, 'LINESTRING(.1 .1, .2 .2)'::geometry);
SELECT '#4328.3', ST_Intersects('TIN(((0 0,1 0,0 1,0 0)))'::geometry, 'TRIANGLE((.1 .1, .2 .2, .2 .1, .1 .1))'::geometry), ST_3DIntersects('TIN(((0 0,1 0,0 1,0 0)))'::geometry, 'TRIANGLE((.1 .1, .2 .2, .2 .1, .1 .1))'::geometry);
SELECT '#4328.4', ST_Intersects('TIN(((0 0,1 0,0 1,0 0)))'::geometry, 'POLYGON((.1 .1, .2 .2, .2 .1, .1 .1))'::geometry), ST_3DIntersects('TIN(((0 0,1 0,0 1,0 0)))'::geometry, 'POLYGON((.1 .1, .2 .2, .2 .1, .1 .1))'::geometry);
SELECT '#4328.5', ST_Intersects('TIN(((0 0,3 0,0 3,0 0)))'::geometry, 'CIRCULARSTRING(1.1 1.1, 1.2 1.2, 1.2 1.1)'::geometry), ST_3DIntersects('TIN(((0 0,3 0,0 3,0 0)))'::geometry, 'CIRCULARSTRING(1.1 1.1, 1.2 1.2, 1.2 1.1)'::geometry);
SELECT '#4328.6', ST_Intersects('TIN(((0 0,3 0,0 3,0 0)))'::geometry, 'CURVEPOLYGON(CIRCULARSTRING(1.1 1.1, 1.2 1.2, 1.2 1.1, 1.2 1.2, 1.1 1.1))'::geometry), ST_3DIntersects('TIN(((0 0,3 0,0 3,0 0)))'::geometry, 'CURVEPOLYGON(CIRCULARSTRING(1.1 1.1, 1.2 1.2, 1.2 1.1, 1.2 1.2, 1.1 1.1))'::geometry);

SELECT 'st_project.01', ST_AsText(ST_SnapToGrid(ST_Project('POINT(0 0)'::geometry, 1, 0), 0.1), 2);
SELECT 'st_project.02', ST_AsText(ST_SnapToGrid(ST_Project('POINT(0 0)'::geometry, 1, pi()), 0.1), 2);
SELECT 'st_project.03', ST_AsText(ST_SnapToGrid(ST_Project('POINT(0 0)'::geometry, 1, pi()/2), 0.1), 2);
SELECT 'st_project.04', ST_AsText(ST_SnapToGrid(ST_Project('POINT(0 0)'::geometry, 1, 3*pi()/2), 0.1), 2);
SELECT 'st_project.05', ST_AsText(ST_SnapToGrid(ST_Project('POINT(0 0)'::geometry, 1, pi()/4), 0.001), 3);
SELECT 'st_project.06', ST_AsText(ST_SnapToGrid(ST_Project('POINT(0 0)'::geometry, 1, pi()+pi()/4), 0.001), 3);
SELECT 'st_project.07', ST_AsText(ST_SnapToGrid(ST_Project('POINT(0 0)'::geometry, 0, 0), 0.001), 3);
SELECT 'st_project.08', ST_AsText(ST_SnapToGrid(ST_Project('POINT(10 10)'::geometry, 1, pi()+pi()/4), 0.001), 3);

SELECT 'st_project.11', ST_AsText(ST_SnapToGrid(ST_Project('POINT(1 0)'::geometry, 'POINT(0 0)'::geometry, 1), 0.1), 2);
SELECT 'st_project.12', ST_AsText(ST_SnapToGrid(ST_Project('POINT(-1 0)'::geometry, 'POINT(0 0)'::geometry, 1), 0.1), 2);
SELECT 'st_project.13', ST_AsText(ST_SnapToGrid(ST_Project('POINT(0 1)'::geometry, 'POINT(0 0)'::geometry, 1), 0.1), 2);
SELECT 'st_project.14', ST_AsText(ST_SnapToGrid(ST_Project('POINT(0 -1)'::geometry, 'POINT(0 0)'::geometry, 1), 0.1), 2);
SELECT 'st_project.15', ST_AsText(ST_SnapToGrid(ST_Project('POINT(1 1)'::geometry, 'POINT(0 0)'::geometry, 1), 0.001), 3);
SELECT 'st_project.16', ST_AsText(ST_SnapToGrid(ST_Project('POINT(-1 -1)'::geometry, 'POINT(0 0)'::geometry, 1), 0.001), 3);
SELECT 'st_project.17', ST_AsText(ST_SnapToGrid(ST_Project('POINT(0 0)'::geometry, 'POINT(0 0)'::geometry, 1), 0.001), 3);
SELECT 'st_project.18', ST_AsText(ST_SnapToGrid(ST_Project('POINT(10 10)'::geometry, 'POINT(8 8)'::geometry, 1), 0.001), 3);

SELECT 'st_lineextend.1', ST_AsText(ST_SnapToGrid(ST_LineExtend('LINESTRING(0 0,1 1)'::geometry, 1, 1), 0.001), 3);
SELECT 'st_lineextend.2', ST_AsText(ST_SnapToGrid(ST_LineExtend('LINESTRING(0 0,1 1)'::geometry, 0, 1), 0.001), 3);
SELECT 'st_lineextend.3', ST_AsText(ST_SnapToGrid(ST_LineExtend('LINESTRING(0 0,1 1)'::geometry, 1), 0.001), 3);
SELECT 'st_lineextend.4', ST_AsText(ST_SnapToGrid(ST_LineExtend('LINESTRING(0 0,1 1,1 1,1 1)'::geometry, 1), 0.001), 3);
SELECT 'st_lineextend.5', ST_AsText(ST_SnapToGrid(ST_LineExtend('LINESTRING EMPTY'::geometry, 1), 0.001), 3);
SELECT 'st_lineextend.6', ST_AsText(ST_SnapToGrid(ST_LineExtend('POINT EMPTY'::geometry, 1), 0.001), 3);

-- #5782
WITH inp AS (
	SELECT
	'LINESTRING(18.00678831099686 69.0404811833497,18.006784630996860 69.04045431334970,18.00677727099686 69.0404005833497)'::geometry a,
	'LINESTRING(18.00677727099686 69.0404005833497,18.006780950996863 69.04042744334969,18.00678831099686 69.0404811833497)'::geometry b,
	'POINT(18.006691126034692 69.04048768506776)'::geometry q
)
SELECT
	'#5782',
	ST_Distance(a,q) < ST_Distance(b,q)
FROM inp;

CREATE TEMP TABLE spheroid_names AS
SELECT id, format('SPHEROID["%s",6378137,298.257222101]', name)::spheroid AS s
FROM (VALUES (1, 'GRS_1980'),
             (2, 'ABCDEFGHIJKLMNOPQRS'),
             (3, 'ABCDEFGHIJKLMNOPé')) AS names(id, name);
SELECT 'spheroid_name', id, s::text FROM spheroid_names ORDER BY id;
DROP TABLE spheroid_names;

-- The closest pair joins an arc endpoint to the segment interior.
SELECT '#6152', ST_AsText(ST_ShortestLine(arc, seg), 5),
       ST_AsText(ST_ShortestLine(seg, arc), 5)
FROM (VALUES ('CIRCULARSTRING(5 8.66025, 4.22618 9.06308, 3.4202 9.39693)'::geometry,
              'LINESTRING(2 0, 2 9.5)'::geometry)) AS g(arc, seg);

-- Reversing the segment must not change the closest pair.
SELECT '#6152-reverse-segment', ST_AsText(ST_ShortestLine(seg, arc)),
       ST_AsText(ST_ShortestLine(ST_Reverse(seg), arc))
FROM (VALUES ('LINESTRING(0 0, 0 3)'::geometry,
              'CIRCULARSTRING(-3 4, 0 5, 3 4)'::geometry)) AS g(seg, arc);

-- Arc and point-arc order must preserve the closest-point result order.
WITH inputs AS (
  SELECT 'CIRCULARSTRING(0 1,1 0,0 -1)'::geometry AS arc,
         'CIRCULARSTRING(-2 2,-2 2,-2 2)'::geometry AS point_arc
)
SELECT 'arc-point-arc', ST_AsText(ST_ShortestLine(arc, point_arc)),
       ST_AsText(ST_ClosestPoint(arc, point_arc))
FROM inputs
UNION ALL
SELECT 'point-arc-arc', ST_AsText(ST_ShortestLine(point_arc, arc)),
       ST_AsText(ST_ClosestPoint(point_arc, arc))
FROM inputs;

-- Exact arc endpoints and middle vertices must have zero distance.
WITH inputs AS (
  SELECT 'CIRCULARSTRING(-1 -1,-1 -2,2 -3)'::geometry AS endpoint_arc,
         'POINT(2 -3)'::geometry AS endpoint,
         'CIRCULARSTRING(0 0,1 2,2 1)'::geometry AS middle_arc,
         'POINT(1 2)'::geometry AS middle
)
SELECT '#6152-exact-arc-endpoint',
       ST_Distance(endpoint, endpoint_arc) = 0,
       ST_Distance(endpoint_arc, endpoint) = 0,
       ST_DWithin(endpoint, endpoint_arc, 0),
       ST_DWithin(endpoint_arc, endpoint, 0),
       ST_StartPoint(ST_ShortestLine(endpoint, endpoint_arc)) = endpoint,
       ST_EndPoint(ST_ShortestLine(endpoint, endpoint_arc)) = endpoint,
       ST_StartPoint(ST_ShortestLine(endpoint_arc, endpoint)) = endpoint,
       ST_EndPoint(ST_ShortestLine(endpoint_arc, endpoint)) = endpoint
FROM inputs
UNION ALL
SELECT '#6152-exact-arc-middle-vertex',
       ST_Distance(middle, middle_arc) = 0,
       ST_Distance(middle_arc, middle) = 0,
       ST_DWithin(middle, middle_arc, 0),
       ST_DWithin(middle_arc, middle, 0),
       ST_StartPoint(ST_ShortestLine(middle, middle_arc)) = middle,
       ST_EndPoint(ST_ShortestLine(middle, middle_arc)) = middle,
       ST_StartPoint(ST_ShortestLine(middle_arc, middle)) = middle,
       ST_EndPoint(ST_ShortestLine(middle_arc, middle)) = middle
FROM inputs;

-- Radial distance from a radius-eight circle is exactly three in either order.
WITH inputs AS (
  SELECT 'POINT(3 4)'::geometry AS p,
         'CIRCULARSTRING(0 8,0 -8,0 8)'::geometry AS arc
)
SELECT '#6152-ordinary-radius', ST_Distance(p,arc), ST_Distance(arc,p),
       ST_DWithin(p,arc,3), ST_DWithin(arc,p,3),
       ST_AsText(ST_ClosestPoint(arc,p))
FROM inputs;

-- Scale subnormal offsets before normalizing their direction.
WITH inputs AS (
  SELECT 'POINT(1e-323 1e-323)'::geometry AS p,
         'CIRCULARSTRING(0 1,0 -1,0 1)'::geometry AS arc,
         'POINT(0 0)'::geometry AS center
)
SELECT '#6152-subnormal-diagonal',
       abs(ST_Distance(p,arc) - 1) < 1e-12,
       abs(ST_Distance(arc,p) - 1) < 1e-12,
       ST_DWithin(p,arc,0.98), ST_DWithin(arc,p,0.98),
       ST_X(ST_ClosestPoint(arc,p)) BETWEEN 0.70 AND 0.72,
       ST_Y(ST_ClosestPoint(arc,p)) BETWEEN 0.70 AND 0.72,
       ST_AsText(ST_ClosestPoint(arc,p)),
       ST_Distance(center,ST_ClosestPoint(arc,p)) <= 1
FROM inputs;

-- Exact points on the circle must remain at zero distance in either order.
WITH inputs AS (
  SELECT 'CIRCULARSTRING(0 25,0 -25,0 25)'::geometry AS arc,
         'POINT(7 24)'::geometry AS p,
         'LINESTRING(7 24,7 24)'::geometry AS s
)
SELECT '#6152-on-circle-point', ST_Distance(p,arc) = 0,
       ST_DWithin(p,arc,0), ST_Distance(arc,p) = 0,
       ST_DWithin(arc,p,0)
FROM inputs
UNION ALL
SELECT '#6152-on-circle-zero-length-segment', ST_Distance(s,arc) = 0,
       ST_DWithin(s,arc,0), ST_Distance(arc,s) = 0,
       ST_DWithin(arc,s,0)
FROM inputs;

-- A near-center point must retain its radial distance without underflow.
WITH inputs AS (
  SELECT 'POINT(1e-307 0)'::geometry AS p,
         'CIRCULARSTRING(0 1e-30,0 -1e-30,0 1e-30)'::geometry AS arc
)
SELECT '#6152-near-center-underflow',
       ST_Distance(p, arc) BETWEEN 0.99e-30 AND 1.01e-30,
       ST_DWithin(p, arc, 0),
       ST_Distance(arc, p) BETWEEN 0.99e-30 AND 1.01e-30,
       ST_DWithin(arc, p, 0)
FROM inputs;

WITH inputs AS (
  SELECT 'CIRCULARSTRING(0 1,1 0,0 -1)'::geometry AS arc,
         'CIRCULARSTRING(0 0,0 0,0 0)'::geometry AS center
)
SELECT 'arc-center', ST_AsText(ST_ShortestLine(arc, center)),
       ST_AsText(ST_ClosestPoint(arc, center))
FROM inputs;

-- Collinear arcs must preserve the closest-pair order in either input order.
WITH inputs AS (
  SELECT 'CIRCULARSTRING(0 1,1 0,0 -1)'::geometry AS arc,
         'CIRCULARSTRING(-0.5 -2,-0.5 0,-0.5 0.9)'::geometry AS collinear
)
SELECT '#6152-collinear-arc-order', ST_AsText(ST_ShortestLine(arc,collinear)),
       ST_AsText(ST_ClosestPoint(arc,collinear)),
       ST_AsText(ST_ShortestLine(collinear,arc)),
       ST_AsText(ST_ClosestPoint(collinear,arc)), ST_Distance(arc,collinear)
FROM inputs;

-- A near-center point uses radial projection and remains within the radius.
WITH inputs AS (
  SELECT 'POINT(0.0000000000001 -0.0000000000005)'::geometry AS p,
         'CIRCULARSTRING(0 1,1 0,0 -1)'::geometry AS arc
)
SELECT '#6152-near-center', ST_Distance(p,arc) <= 1,
       ST_DWithin(p,arc,1), ST_DWithin(arc,p,1),
       ST_Distance(arc,p) <= 1
FROM inputs;

WITH inputs(t, p) AS (
  VALUES ('TRIANGLE((0 0,10 0,0 10,0 0))'::geometry,
          'POLYGON((8 8,9 8,9 9,8 9,8 8))'::geometry)
)
SELECT 'tri-poly-disjoint',
       ST_Distance(t, p),
       ST_Distance(p, t),
       ST_DWithin(t, p, 0),
       ST_DWithin(p, t, 0),
       ST_AsText(ST_ShortestLine(t, p)),
       ST_AsText(ST_ShortestLine(p, t))
FROM inputs;

WITH inputs(t, p) AS (
  VALUES ('TRIANGLE((3 2,5 3,4 5,3 2))'::geometry,
          'POLYGON((-5 -5,15 -5,15 15,-5 15,-5 -5),(0 0,10 0,10 10,0 10,0 0))'::geometry)
)
SELECT 'tri-poly-hole',
       ST_Distance(t, p),
       ST_Distance(p, t),
       ST_DWithin(t, p, 0),
       ST_DWithin(p, t, 0),
       ST_AsText(ST_ShortestLine(t, p)),
       ST_AsText(ST_ShortestLine(p, t))
FROM inputs;

WITH inputs(t, cp) AS (
  VALUES ('TRIANGLE((0 0,10 0,0 10,0 0))'::geometry,
          'CURVEPOLYGON((1 1,2 1,2 2,1 2,1 1))'::geometry)
)
SELECT 'tri-curvepoly-contained',
       ST_Distance(t, cp),
       ST_Distance(cp, t),
       ST_DWithin(t, cp, 0),
       ST_DWithin(cp, t, 0)
FROM inputs;

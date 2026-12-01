
-- poly in poly
SELECT c, ST_Covers(g1::geography, g2::geography) FROM
( VALUES
    ('geog_covers_poly_poly_in', 'POLYGON((0 40, 40 40, 40 0, 0 0, 0 40))', 'POLYGON (( 10 30, 30 30, 30 10, 10 10, 10 30))'),
    ('geog_covers_poly_poly_part', 'POLYGON((0 40, 40 40, 40 0, 0 0, 0 40))', 'POLYGON (( -10 30, 30 30, 30 10, 10 10, -10 30))'),
    ('geog_covers_poly_poly_out', 'POLYGON((0 40, 40 40, 40 0, 0 0, 0 40))', 'POLYGON ((0 -40, -40 -40, -40 0, 0 0, 0 -40))'),
    ('geog_covers_poly_poly_idl', 'POLYGON((-170 -20, 170 -20, 170 20, -170 20, -170 -20))', 'POLYGON((-175 -20, 175 -20, 175 20, -175 20, -175 -20))'),
    ('geog_covers_poly_poly_pole', 'POLYGON((0 80, 90 80, 180 80, -90 80, 0 80))', 'POLYGON((0 85, 90 85, 180 85, -90 85, 0 85))')
) AS u(c, g1, g2);

-- line in poly
SELECT c, ST_Covers(g1::geography, g2::geography) FROM
( VALUES
    ('geog_covers_poly_line_in', 'POLYGON((0 40, 40 40, 40 0, 0 0, 0 40))', 'LINESTRING (35 35, 35 15, 15 15)'),
    ('geog_covers_poly_line_part', 'POLYGON((0 40, 40 40, 40 0, 0 0, 0 40))', 'LINESTRING (-10 30, 30 30, 30 10, 10 10)'),
    ('geog_covers_poly_line_out', 'POLYGON((0 40, 40 40, 40 0, 0 0, 0 40))', 'LINESTRING (-10 -40, -40 -40, -40 -10, -10 -10)')
) AS u(c, g1, g2);

-- poly in poly (reversed arguments)
SELECT c, ST_CoveredBy(g1::geography, g2::geography) FROM
( VALUES
    ('geog_covered_poly_poly_in', 'POLYGON((0 40, 40 40, 40 0, 0 0, 0 40))', 'POLYGON (( 10 30, 30 30, 30 10, 10 10, 10 30))'),
    ('geog_covered_poly_poly_part', 'POLYGON((0 40, 40 40, 40 0, 0 0, 0 40))', 'POLYGON (( -10 30, 30 30, 30 10, 10 10, -10 30))'),
    ('geog_covered_poly_poly_out', 'POLYGON((0 40, 40 40, 40 0, 0 0, 0 40))', 'POLYGON ((0 -40, -40 -40, -40 0, 0 0, 0 -40))'),
    ('geog_covered_poly_poly_idl', 'POLYGON((-170 -20, 170 -20, 170 20, -170 20, -170 -20))', 'POLYGON((-175 -20, 175 -20, 175 20, -175 20, -175 -20))'),
    ('geog_covered_poly_poly_pole', 'POLYGON((0 80, 90 80, 180 80, -90 80, 0 80))', 'POLYGON((0 85, 90 85, 180 85, -90 85, 0 85))')
) AS u(c, g1, g2);

-- line in poly (reversed arguments)
SELECT c, ST_CoveredBy(g1::geography, g2::geography) FROM
( VALUES
    ('geog_covered_poly_line_in', 'POLYGON((0 40, 40 40, 40 0, 0 0, 0 40))', 'LINESTRING (35 35, 35 15, 15 15)'),
    ('geog_covered_poly_line_part', 'POLYGON((0 40, 40 40, 40 0, 0 0, 0 40))', 'LINESTRING (-10 30, 30 30, 30 10, 10 10)'),
    ('geog_covered_poly_line_out', 'POLYGON((0 40, 40 40, 40 0, 0 0, 0 40))', 'LINESTRING (-10 -40, -40 -40, -40 -10, -10 -10)')
) AS u(c, g1, g2);

-- self coverage
SELECT c, ST_Covers(g::geography, g::geography) FROM
( VALUES
    ('geog_covers_self_point', 'POINT (0 20)'),
    ('geog_covers_self_line', 'LINESTRING (35 35, 35 15, 15 15)'),
    ('geog_covers_self_polygon', 'POLYGON((0 40, 40 40, 40 0, 0 0, 0 40))')
) AS u(c, g);

-- Empty members are skipped when testing collection coverage
SELECT 'geog_covers_line_empty_member', ST_Covers(
	'LINESTRING(0 0, 1 1)'::geography,
	'GEOMETRYCOLLECTION(LINESTRING EMPTY, LINESTRING(0 0, 1 1))'::geography
);
SELECT 'geog_covers_poly_empty_member', ST_Covers(
	'POLYGON((0 40, 40 40, 40 0, 0 0, 0 40))'::geography,
	'GEOMETRYCOLLECTION(LINESTRING EMPTY, LINESTRING(35 35, 35 15, 15 15))'::geography
);

-- donut covers
SELECT 'geog_covers_donut', ST_Covers(
	ST_BUFFER('Point(0 0)'::geography, 50000),
	'Polygon((0.1 0.2, 0.1 0.3, 0.2 0.3, 0.2 0.2, 0.1 0.2), (0.15 0.22, 0.15 0.25, 0.18 0.25, 0.18 0.22, 0.15 0.22))'::geography
	);

-- Empty members do not contribute to the minimum geography distance.
SELECT 'empty_member_distance', ST_DWithin('MULTIPOINT(EMPTY,(0 0))'::geography, 'POINT(1 0)'::geography, 1),
 ST_DWithin('MULTIPOINT(EMPTY,(0 0))'::geography, 'POINT(1 0)'::geography, 111320),
 round(ST_DistanceSpheroid('MULTIPOINT(EMPTY,(0 0))'::geometry, 'POINT(1 0)'::geometry)::numeric, 3),
 round(_ST_DistanceUnCached('POINT(1 0)'::geography, 'MULTIPOINT(EMPTY,(0 0))'::geography)::numeric, 3);

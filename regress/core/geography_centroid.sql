
-- check for pole crossing
SELECT c, ST_Y(ST_Centroid(g::geography)::geometry)::numeric(12,6) FROM
( VALUES
    ('geog_centroid_mpt_pole_north', 'MULTIPOINT ( 90 80, -90 80)'),
    ('geog_centroid_mpt_pole_south', 'MULTIPOINT ( 90 -80, -90 -80)')
) AS u(c, g);

-- Empty multipoint members have no location and must not affect the centroid.
SELECT 'empty_member_point_1', ST_AsText(ST_Centroid('MULTIPOINT(EMPTY,(1 2))'::geography), 6),
  ST_AsText(ST_Centroid('MULTIPOINT(EMPTY,(1 2))'::geography), 9) = ST_AsText(ST_Centroid('POINT(1 2)'::geography), 9);
SELECT 'empty_member_point_2', ST_AsText(ST_Centroid('MULTIPOINT((1 2),EMPTY,(3 2))'::geography), 6),
  ST_AsText(ST_Centroid('MULTIPOINT((1 2),EMPTY,(3 2))'::geography), 9) = ST_AsText(ST_Centroid('MULTIPOINT((1 2),(3 2))'::geography), 9);

-- check for IDL crossing
SELECT c,  ST_X(gc.geom)::numeric(12,6) AS x, ST_Y(gc.geom)::numeric(12,6) AS y
FROM
( VALUES
    ('geog_centroid_mpt_idl_1', 'MULTIPOINT ( 179 0, -179 0)'),
    ('geog_centroid_mpt_idl_2', 'MULTIPOINT ( 178 0, -179 0)'),
    ('geog_centroid_mpt_idl_3', 'MULTIPOINT ( 179 0, -178 0)')
) AS u(c, g), geometry(ST_Centroid(g::geography)) AS gc(geom);

-- point should return itself
SELECT c, ST_AsHEXEWKB(ST_Centroid(g::geography)::geometry, 'NDR') FROM
( VALUES
    ('geog_centroid_pt_self_1', 'POINT ( 4 8)'),
    ('geog_centroid_pt_self_2', 'POINT ( -15 16)'),
    ('geog_centroid_pt_self_3', 'POINT ( -23 -42)')
) AS u(c, g);

-- test supported geometry types
SELECT c, ST_AsText(ST_Centroid(g::geography), 10) FROM
( VALUES
    ('geog_centroid_sup_pt', 'POINT (23 42)'),
    ('geog_centroid_sup_line', 'LINESTRING(-20 35, 8 46)'),
    ('geog_centroid_sup_mline', 'MULTILINESTRING((-5 45, 8 36), (1 49, 15 41))'),
    ('geog_centroid_sup_poly', 'POLYGON((10.9099 50.6917,10.9483 50.6917,10.9483 50.6732,10.9099 50.6732,10.9099 50.6917))'),
    ('geog_centroid_sup_mpoly', 'MULTIPOLYGON (((40 40, 20 45, 45 30, 40 40)), ((20 35, 10 30, 10 10, 30 5, 45 20, 20 35), (30 20, 20 15, 20 25, 30 20)))')
) AS u(c, g);

-- Empty members must not underflow segment/ring counts.
-- Ignore platform-dependent rounding in the final digits.
SELECT c, ST_AsText(ST_Centroid(g::geography), 12)
FROM (VALUES
    ('empty_member_line', 'MULTILINESTRING (EMPTY, (0 0, 1 1))'),
    ('empty_member_poly', 'MULTIPOLYGON (EMPTY, ((0 0, 1 0, 1 1, 0 0)))'),
    ('empty_only_line', 'MULTILINESTRING (EMPTY)'),
    ('empty_only_poly', 'MULTIPOLYGON (EMPTY)'),
    ('empty_poly', 'POLYGON EMPTY'),
    ('degen_collinear_poly', 'POLYGON ((1 2, 1 2, 1 2, 1 2))'),
    ('degen_member_and_valid_poly', 'MULTIPOLYGON (((0 0, 1 0, 1 1, 0 0)), ((1 2, 1 2, 1 2, 1 2)))'),
    ('degen_zero_point_ring_poly', '0103000020E61000000100000000000000')
) AS v(c, g);

SET client_min_messages TO WARNING;
SELECT 'degen_infinite_mpoly', ST_AsText(ST_Centroid('0106000020E61000000100000001030000000100000005000000000000000000F07F000000000000F07F000000000000F07F000000000000F07F000000000000F07F000000000000F07F000000000000F07F000000000000F07F000000000000F07F000000000000F07F'::geography), 12);
SELECT 'degen_infinite_3d_mpoly', ST_AsText(ST_Centroid('01060000A0E61000000100000001030000800100000005000000000000000000F07F000000000000F07F000000000000F03F000000000000F07F000000000000F07F000000000000F03F000000000000F07F000000000000F07F000000000000F03F000000000000F07F000000000000F07F000000000000F03F000000000000F07F000000000000F07F000000000000F03F'::geography), 12);
RESET client_min_messages;

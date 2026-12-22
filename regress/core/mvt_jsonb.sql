SELECT 'J1', encode(ST_AsMVT(q, 'test', 4096, 'geom'), 'base64') FROM (SELECT '{"c1":1,"c2":"abcd"}'::jsonb,
    ST_AsMVTGeom(ST_GeomFromText('POINT(25 17)'),
    ST_MakeBox2D(ST_Point(0, 0), ST_Point(4096, 4096)), 4096, 0, false) AS geom) AS q;
SELECT 'J2', encode(ST_AsMVT(q, 'test', 4096, 'geom'), 'base64') FROM (SELECT '{"c1":"abcd", "c2":"abcd"}'::jsonb,
    ST_AsMVTGeom(ST_GeomFromText('POINT(25 17)'),
    ST_MakeBox2D(ST_Point(0, 0), ST_Point(4096, 4096)), 4096, 0, false) AS geom) AS q;
SELECT 'J3', encode(ST_AsMVT(q, 'test', 4096, 'geom'), 'base64') FROM (
    SELECT '{"c1":"abcd", "c2":"abcd"}'::jsonb,
            ST_AsMVTGeom(ST_GeomFromText('POINT(25 17)'), ST_MakeBox2D(ST_Point(0, 0), ST_Point(4096, 4096)), 4096, 0, false) AS geom
    UNION ALL
    SELECT '{"c3":"abasdadcd", "c1":5}'::jsonb,
            ST_AsMVTGeom(ST_GeomFromText('POINT(25 17)'), ST_MakeBox2D(ST_Point(0, 0), ST_Point(4096, 4096)), 4096, 0, false) AS geom
) AS q;
SELECT 'J4', encode(ST_AsMVT(q, 'test', 4096, 'geom'), 'base64') FROM (
	SELECT '1.25'::double precision AS c1,
	ST_AsMVTGeom(ST_GeomFromText('POINT (0 0)'),
	ST_MakeBox2D(ST_Point(0, 0), ST_Point(4096, 4096)), 4096, 0, false) AS geom,
	'{"test":1.75}'::jsonb as properties
) AS q;
SELECT 'J5', encode(ST_AsMVT(q, 'test', 4096, 'geom'), 'base64') FROM (
	SELECT '{"b1":true,"b2":false,"b3":true,"b4":false}'::jsonb AS props,
		ST_AsMVTGeom(ST_GeomFromText('POINT(25 17)'),
		ST_MakeBox2D(ST_Point(0, 0), ST_Point(4096, 4096)), 4096, 0, false) AS geom
	UNION ALL
	SELECT '{"b1":false,"b2":true,"b3":false,"b4":true}'::jsonb AS props,
		ST_AsMVTGeom(ST_GeomFromText('POINT(30 20)'),
		ST_MakeBox2D(ST_Point(0, 0), ST_Point(4096, 4096)), 4096, 0, false) AS geom
) AS q;
SELECT 'J6', encode(ST_AsMVT(q, 'test', 4096, 'geom'), 'base64') FROM (
	SELECT true::boolean AS sql_t, false::boolean AS sql_f,
		'{"jb_t":true,"jb_f":false}'::jsonb AS props,
		ST_AsMVTGeom(ST_GeomFromText('POINT(25 17)'),
		ST_MakeBox2D(ST_Point(0, 0), ST_Point(4096, 4096)), 4096, 0, false) AS geom
	UNION ALL
	SELECT false::boolean AS sql_t, true::boolean AS sql_f,
		'{"jb_t":false,"jb_f":true}'::jsonb AS props,
		ST_AsMVTGeom(ST_GeomFromText('POINT(30 20)'),
		ST_MakeBox2D(ST_Point(0, 0), ST_Point(4096, 4096)), 4096, 0, false) AS geom
) AS q;
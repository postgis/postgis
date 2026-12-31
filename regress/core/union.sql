CREATE TABLE geoms (geom geometry);

-- Create 20x20 square polygons
WITH coords AS (SELECT * FROM generate_series(0, 19) AS x, generate_series(0, 19) AS y)
INSERT INTO geoms
SELECT ST_Square(1.0, x, y, ST_MakePoint(0, 0))
FROM coords;

WITH u AS (SELECT ST_Union(geom) AS g FROM geoms)
SELECT ST_Area(g), ST_XMin((g)), ST_YMin(g), ST_XMax(g), ST_YMax(g) from u;

-- NOTE: using gridSize > 0 requires GEOS-3.9 or higher
WITH u AS (SELECT ST_Union(geom, -1.0) AS g FROM geoms)
SELECT ST_Area(g), ST_XMin((g)), sT_YMin(g), ST_XMax(g), ST_YMax(g) from u;

TRUNCATE TABLE geoms;

-- Empty table
SELECT ST_Union(geom) IS NULL FROM geoms;

-- NULLs
INSERT INTO geoms (geom) VALUES (NULL), (NULL), (NULL), (NULL), (NULL);
SELECT ST_Union(geom) IS NULL FROM geoms;

-- Add empty point
INSERT INTO geoms SELECT ST_GeomFromText('POINT EMPTY') AS geom;
SELECT ST_AsText(ST_Union(geom)) FROM geoms;

-- Add empty polygon
INSERT INTO geoms SELECT ST_GeomFromText('POLYGON EMPTY') AS geom;
SELECT ST_AsText(ST_Union(geom)) FROM geoms;

-- Conflicting known SRIDs still fail with unknown inputs between them.
SELECT ST_Union(g ORDER BY i)
FROM (VALUES (1, 'SRID=3857;POINT(10 10)'::geometry), (2, 'POINT(9 9)'), (3, 'SRID=4326;POINT(1 1)')) v(i,g);
SELECT ST_Union(g, 1 ORDER BY i DESC)
FROM (VALUES (1, 'SRID=3857;POINT EMPTY'::geometry), (2, 'POINT EMPTY'), (3, 'SRID=4326;POINT(1 1)')) v(i,g);

-- SRID 0 is neutral in both orders. Coordinates are still unioned as given.
WITH inputs(i, g) AS (
  VALUES (1, 'POINT(1.25 1.25)'::geometry), (2, 'SRID=4326;POINT(2.25 2.25)'), (3, NULL::geometry)
), result AS (
  SELECT ST_Union(g ORDER BY i) AS a, ST_Union(g ORDER BY i DESC) AS b,
    ST_Union(g, 1 ORDER BY i) AS c, ST_Union(g, 1 ORDER BY i DESC) AS d
  FROM inputs
)
SELECT ST_AsEWKT(a), a = b, ST_AsEWKT(c), c = d, ST_GeomFromEWKB(ST_AsEWKB(a)) = a FROM result;

-- A known SRID can come from an empty geometry, even if every input is empty.
SELECT ST_AsEWKT(ST_Union(g ORDER BY i)), ST_AsEWKT(ST_Union(g, 1 ORDER BY i DESC))
FROM (VALUES (1, 'POINT(1 1)'::geometry), (2, 'SRID=4326;POINT EMPTY'), (3, NULL::geometry)) v(i,g);
SELECT ST_AsEWKT(ST_Union(g ORDER BY i)), ST_AsEWKT(ST_Union(g, 1 ORDER BY i DESC))
FROM (VALUES (1, 'SRID=4326;POINT EMPTY'::geometry), (2, 'POLYGON EMPTY')) v(i,g);
SELECT ST_AsEWKT(ST_Union(g)), ST_AsEWKT(ST_Union(g, 1))
FROM (VALUES (NULL::geometry), ('SRID=4326;POINT EMPTY'), ('SRID=4326;POINT(1 1)')) v(g);

-- Binary and array callers use the same SRID rule without moving coordinates.
WITH input AS (
  SELECT 'POINT(1.25 1.25)'::geometry AS a, 'SRID=4326;POINT(2.25 2.25)'::geometry AS b
), expected AS (
  SELECT a, b, ST_Union(ST_SetSRID(a,4326),b) AS u, ST_Union(ST_SetSRID(a,4326),b,1) AS snapped
  FROM input
)
SELECT ST_Equals(ST_Union(a,b),u), ST_Equals(ST_Union(b,a),u),
  ST_Equals(ST_Union(a,b,1),snapped), ST_Equals(ST_Union(b,a,1),snapped),
  ST_Equals(ST_Union(ARRAY[NULL,a,b]),u), ST_Equals(ST_Union(ARRAY[b,a,NULL]),u)
FROM expected;

WITH input AS (
  SELECT 'POINT(1 1)'::geometry AS a, 'SRID=4326;POINT EMPTY'::geometry AS b, 'POLYGON EMPTY'::geometry AS e
)
SELECT ST_AsEWKT(ST_Union(a,b)), ST_AsEWKT(ST_Union(b,a,1)),
  ST_AsEWKT(ST_Union(ARRAY[a,b])), ST_AsEWKT(ST_Union(ARRAY[b,a])),
  ST_SRID(ST_Union(b,e)), ST_SRID(ST_Union(e,b,1)),
  ST_SRID(ST_Union(ARRAY[e,b])), ST_SRID(ST_Union(ARRAY[b,e])),
  ST_SRID(ST_Union(a,e)), ST_SRID(ST_Union(ARRAY[a,e]))
FROM input;
SELECT ST_Union('SRID=3857;POINT EMPTY'::geometry,'SRID=4326;POINT(1 1)'::geometry);
SELECT ST_Union('SRID=4326;POINT(1 1)'::geometry,'SRID=3857;POINT EMPTY'::geometry,1);
SELECT ST_Union(ARRAY['SRID=3857;POINT(1 1)'::geometry,'POINT EMPTY',NULL,'SRID=4326;POINT EMPTY']);
SELECT ST_AsEWKT(ST_Union(ARRAY['SRID=4326;POINT ZM(1 2 3 4)'::geometry]));
SELECT ST_Union(ARRAY['010300000001000000010000000000000000000000000000000000000000'::geometry]);
SELECT ST_Union(ARRAY[NULL, '010300000001000000010000000000000000000000000000000000000000'::geometry]);
SELECT ST_Union(ARRAY['POINT(0 0)'::geometry, '010300000001000000010000000000000000000000000000000000000000'::geometry]);
SELECT ST_Polygonize(ARRAY['LINESTRING(0 0, 1 1)'::geometry, '010300000001000000010000000000000000000000000000000000000000'::geometry]);

-- A BOX3D cast sets the v2 solid flag. The mismatch identifies its actual type.
CREATE TEMP TABLE union_mixed_solid AS
SELECT 1 AS i, 'SRID=4326;POINT Z(7 8 9)'::geometry AS g
UNION ALL
SELECT 2, ST_SetSRID('BOX3D(1 2 1.00000011920928955078125,4 5 6)'::box3d::geometry, 3857);
SELECT ST_Union(g ORDER BY i) FROM union_mixed_solid;
SELECT ST_Union(g, 1 ORDER BY i) FROM union_mixed_solid;
SELECT ST_Union(array_agg(g ORDER BY i)) FROM union_mixed_solid;
DROP TABLE union_mixed_solid;

/** PG16 force_parallel_mode was renamed to debug_parallel_query, thus the need for this conditional **/
CREATE OR REPLACE PROCEDURE p_force_parellel_mode(param_state text) language plpgsql AS
$$
BEGIN
	IF (_postgis_pgsql_version())::integer < 160 THEN
		IF param_state = 'on' THEN
			SET force_parallel_mode=on;
		ELSE
			SET force_parallel_mode=off;
		END IF;
	ELSE
		IF param_state = 'on' THEN
			SET debug_parallel_query=on;
		ELSE
			SET debug_parallel_query=off;
		END IF;
	END IF;
END;
$$;

-- Test in parallel mode

TRUNCATE TABLE geoms;

CALL p_force_parellel_mode('on'::text);
SET parallel_setup_cost = 0;
SET parallel_tuple_cost = 0;
SET min_parallel_table_scan_size = 0;
SET max_parallel_workers_per_gather = 4;

WITH coords AS (SELECT * FROM generate_series(0, 19) AS x, generate_series(0, 19) AS y)
INSERT INTO geoms
SELECT ST_Square(1.0, x, y, ST_MakePoint(0, 0))
FROM coords;

WITH u AS (SELECT ST_Union(geom) AS g FROM geoms)
SELECT ST_Area(g), ST_XMin((g)), ST_YMin(g), ST_XMax(g), ST_YMax(g) from u;

WITH u AS (SELECT ST_Union(geom, -1.0) AS g FROM geoms)
SELECT ST_Area(g), ST_XMin((g)), sT_YMin(g), ST_XMax(g), ST_YMax(g) from u;

TRUNCATE TABLE geoms;

SELECT ST_Union(geom) IS NULL FROM geoms;

INSERT INTO geoms (geom) VALUES (NULL), (NULL), (NULL), (NULL), (NULL);
SELECT ST_Union(geom) IS NULL FROM geoms;

INSERT INTO geoms SELECT ST_GeomFromText('POINT EMPTY') AS geom;
SELECT ST_AsText(ST_Union(geom)) FROM geoms;

INSERT INTO geoms SELECT ST_GeomFromText('POLYGON EMPTY') AS geom;
SELECT ST_AsText(ST_Union(geom)) FROM geoms;

-- The partial states share the sole known SRID, including when it is empty.
TRUNCATE TABLE geoms;
INSERT INTO geoms
SELECT 'POINT(1 1)'::geometry FROM generate_series(1,400)
UNION ALL SELECT 'SRID=4326;POINT EMPTY'::geometry;
SELECT ST_AsEWKT(ST_Union(geom)), ST_AsEWKT(ST_Union(geom,1)) FROM geoms;


DROP TABLE geoms;

DROP PROCEDURE IF EXISTS p_force_parellel_mode(text);

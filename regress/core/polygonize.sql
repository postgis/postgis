SELECT 1, ST_AsText(ST_Polygonize(
'GEOMETRYCOLLECTION(
  MULTILINESTRING(
    (1656318.45 4833344.45,1656321.79 4833339.62,1656312.54 4833333.49),
    (1656312.54 4833333.49,1656309.68 4833337.07)
  ),
  LINESTRING(1656309.68 4833337.07,1656318.45 4833344.45)
)'::geometry));

-- See ticket #1602
SELECT 2, ST_AsEWKT(ST_Polygonize(
'MULTILINESTRING((0 0 0, 0 10 0, 10 10 0),(10 10 0, 10 0 5, 0 0 0))'
::geometry));

SELECT 'poly_zero', ST_Polygonize(g) IS NULL
FROM (SELECT NULL::geometry AS g WHERE false) q;

SELECT 'poly_all_null', ST_Polygonize(g) IS NULL
FROM (VALUES (NULL::geometry), (NULL::geometry)) q(g);

SELECT 'poly_mixed_ordered', ST_AsEWKT(ST_Normalize(ST_Polygonize(g ORDER BY id)))
FROM (VALUES
  (3, 'SRID=3857;LINESTRING(1 1, 0 1, 0 0)'::geometry),
  (2, NULL::geometry),
  (1, 'SRID=3857;LINESTRING(0 0, 1 0, 1 1)'::geometry)
) AS q(id, g);

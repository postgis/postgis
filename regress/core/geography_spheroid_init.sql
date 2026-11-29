-- A failed SRID lookup must leave a usable spheroid behind.
SELECT ST_Distance(
    ST_SetSRID('POINT(0 0)'::geography, 3857),
    ST_SetSRID('POINT(1 1)'::geography, 3857)
) BETWEEN 150000 AND 160000;

-- A skipped input yields NULL, but a polygon emptied by cleaning retains its SRID.
SELECT id, ST_SRID(cleaned), ST_IsEmpty(cleaned)
FROM (
  SELECT id, ST_CoverageClean(geom, 0, 0, 'MERGE_MAX_AREA') OVER (ORDER BY id) AS cleaned
  FROM (VALUES
    (1, 'SRID=3857;POLYGON EMPTY'::geometry),
    (2, ST_MakeEnvelope(0, 0, 3, 3, 4258)),
    (3, ST_MakeEnvelope(1, 1, 2, 2, 4258))
  ) AS c(id, geom)
) AS results
ORDER BY id;

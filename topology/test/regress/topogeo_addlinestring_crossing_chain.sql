-- Keep a near-coincident three-line crossing valid when all lines are loaded.
SET client_min_messages TO WARNING;
BEGIN;
SELECT topology.CreateTopology('crossing_chain', 0, 0) > 0;
SELECT count(*) > 0 FROM topology.TopoGeo_AddLineString(
  'crossing_chain',
  'LINESTRING(-1 -0.3333333333333333,1 0.3333333333333333)'::geometry,
  0);
SELECT count(*) > 0 FROM topology.TopoGeo_AddLineString(
  'crossing_chain',
  'LINESTRING(-1 0.03333333333333334,0.09999999999999999 0.03333333333333334,0.09999999999999999 1)'::geometry,
  0);
SELECT count(*) > 0 FROM topology.TopoGeo_AddLineString(
  'crossing_chain',
  'LINESTRING(0.1 -10,0.1 10)'::geometry,
  0);
WITH input AS (
  SELECT ST_UnaryUnion(ST_Collect(g)) AS geom
  FROM (VALUES
    ('LINESTRING(-1 -0.3333333333333333,1 0.3333333333333333)'::geometry),
    ('LINESTRING(-1 0.03333333333333334,0.09999999999999999 0.03333333333333334,0.09999999999999999 1)'::geometry),
    ('LINESTRING(0.1 -10,0.1 10)'::geometry)
  ) AS v(g)
)
SELECT 'valid|' || ((SELECT count(*) = 0
                     FROM topology.ValidateTopology('crossing_chain')))
       || '|linework_within_1e-15|' || (ST_HausdorffDistance(
         (SELECT ST_UnaryUnion(ST_Collect(geom)) FROM crossing_chain.edge_data),
         input.geom) <= 1e-15)
FROM input;
ROLLBACK;

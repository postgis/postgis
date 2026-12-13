\set VERBOSITY terse
SET client_min_messages TO warning;
BEGIN;
SELECT NULL FROM topology.CreateTopology('4879 topology', 0, 0, false, 0, true);
SELECT NULL FROM topology.CreateTopology('4879 other');
CREATE TABLE "4879 topology".features();
SELECT NULL FROM topology.AddTopoGeometryColumn(
  '4879 topology', '4879 topology', 'features', 'leaf', 'COLLECTION');
SELECT NULL FROM topology.AddTopoGeometryColumn(
  '4879 topology', '4879 topology', 'features', 'branch', 'COLLECTION', 1);
SELECT NULL FROM topology.AddTopoGeometryColumn(
  '4879 topology', '4879 topology', 'features', 'root', 'COLLECTION', 2);

ALTER SEQUENCE "4879 topology".edge_data_edge_id_seq RESTART WITH 5000000001;
CREATE TEMP TABLE cover_features (name text PRIMARY KEY, tg topology.TopoGeometry);
INSERT INTO cover_features
SELECT name, topology.toTopoGeom(wkt::geometry, '4879 topology', 1)
FROM (VALUES
  ('donut', 'POLYGON((0 0,12 0,12 12,0 12,0 0),(3 3,3 7,7 7,7 3,3 3))'),
  ('adjacent', 'POLYGON((12 0,16 0,16 12,12 12,12 0))'),
  ('hole', 'POLYGON((3 3,7 3,7 7,3 7,3 3))'),
  ('isolated-point', 'POINT(2 8)'),
  ('hole-point', 'POINT(5 5)'),
  ('outside-point', 'POINT(20 20)'),
  ('boundary-node', 'POINT(0 0)'),
  ('boundary-edge', 'LINESTRING(0 0,12 0)'),
  ('hole-boundary', 'LINESTRING(3 3,3 7)'),
  ('inside-edge', 'LINESTRING(2 10,10 10)'),
  ('inside-edge-node', 'POINT(5 10)'),
  ('shared-edge', 'LINESTRING(12 0,12 12)'),
  ('crosses-boundary', 'LINESTRING(-2 2,2 2)'),
  ('crosses-face-edge', 'LINESTRING(10 1,15 1)'),
  ('exterior-extension', 'LINESTRING(12 1,15 1)')
) v(name, wkt);

INSERT INTO cover_features
SELECT 'reversed-edge', topology.CreateTopoGeom('4879 topology', 2, 1,
  topology.TopoElementArray_agg(ARRAY[-e[1], e[2]]::topology.TopoElement))
FROM cover_features f, LATERAL topology.GetTopoGeomElements(f.tg, true) AS e
WHERE f.name = 'boundary-edge';

INSERT INTO cover_features VALUES ('empty', topology.CreateTopoGeom('4879 topology', 4, 1));

INSERT INTO cover_features
SELECT v.name, topology.CreateTopoGeom('4879 topology', 4, 2,
  topology.TopoElementArray_agg(ARRAY[(f.tg).id, 1]::topology.TopoElement))
FROM (VALUES
  ('both-faces', ARRAY['donut', 'adjacent']),
  ('mixed', ARRAY['donut', 'exterior-extension', 'outside-point']),
  ('mixed-target', ARRAY['crosses-face-edge', 'outside-point']),
  ('polygon-branch', ARRAY['donut'])
) v(name, children)
JOIN cover_features f ON f.name = ANY(v.children)
GROUP BY v.name;

INSERT INTO cover_features
SELECT 'nested', topology.CreateTopoGeom('4879 topology', 4, 3,
  ARRAY[ARRAY[(f.tg).id, 2]]::topology.TopoElementArray)
FROM cover_features f WHERE f.name = 'mixed';

CREATE TEMP TABLE cover_oracle AS
SELECT name, tg, tg::geometry AS g FROM cover_features;

SELECT 'oracle-mismatches', count(*)
FROM cover_oracle a CROSS JOIN cover_oracle b
WHERE topology.ST_Covers(a.tg, b.tg) IS DISTINCT FROM (
  CASE WHEN ST_GeometryType(a.g) = 'ST_GeometryCollection' OR
            ST_GeometryType(b.g) = 'ST_GeometryCollection'
    -- A direct GEOS Covers comparison can miss a polygon that is an
    -- identical component of a mixed collection. Check set difference
    -- by dimension for these pairs.
    THEN NOT ST_IsEmpty(a.g) AND NOT ST_IsEmpty(b.g) AND NOT EXISTS (
      SELECT FROM ST_Dump(b.g) AS part
      WHERE NOT ST_IsEmpty(ST_Difference(
        ST_Difference(ST_Difference(part.geom, ST_CollectionExtract(a.g, 3)),
          ST_CollectionExtract(a.g, 2)), ST_CollectionExtract(a.g, 1)))
    )
    ELSE ST_Covers(a.g, b.g)
  END
);

SELECT v.name, topology.ST_Covers(a.tg, b.tg), ST_Covers(a.g, b.g)
FROM (VALUES
  ('boundary-edge', 'donut', 'boundary-edge'),
  ('boundary-node', 'donut', 'boundary-node'),
  ('both-faces', 'both-faces', 'crosses-face-edge'),
  ('empty-source', 'empty', 'donut'),
  ('empty-target', 'donut', 'empty'),
  ('extends-past-boundary', 'donut', 'crosses-boundary'),
  ('hole-boundary', 'donut', 'hole-boundary'),
  ('hole-face', 'donut', 'hole'),
  ('hole-point', 'donut', 'hole-point'),
  ('inside-edge', 'donut', 'inside-edge'),
  ('inside-edge-node', 'donut', 'inside-edge-node'),
  ('isolated-point', 'donut', 'isolated-point'),
  ('node-on-line', 'inside-edge', 'inside-edge-node'),
  ('opposite-direction', 'boundary-edge', 'reversed-edge'),
  ('outside-point', 'donut', 'outside-point'),
  ('touching-face', 'donut', 'adjacent'),
  ('whole-face', 'polygon-branch', 'donut')
) v(name, a_name, b_name)
JOIN cover_oracle a ON a.name = v.a_name
JOIN cover_oracle b ON b.name = v.b_name
ORDER BY v.name;

-- The collection contains a complete face as well as a line and a point.
SELECT 'mixed-target', topology.ST_Covers(a.tg, b.tg)
FROM cover_oracle a, cover_oracle b WHERE a.name = 'nested' AND b.name = 'mixed-target';
SELECT 'mixed-covers-face', topology.ST_Covers(a.tg, b.tg),
  ST_Covers(ST_CollectionExtract(a.g, 3), b.g)
FROM cover_oracle a, cover_oracle b WHERE a.name = 'nested' AND b.name = 'donut';

-- Neighboring cases exercise coverage across dimensions, and the direction
-- of the predicate. Homogeneous geometry pairs provide an independent oracle.
SELECT v.name, topology.ST_Covers(a.tg, b.tg), ST_Covers(a.g, b.g)
FROM (VALUES
  ('face-covers-shared-edge', 'donut', 'shared-edge'),
  ('neighbor-covers-shared-edge', 'adjacent', 'shared-edge'),
  ('edge-does-not-cover-face', 'shared-edge', 'donut'),
  ('point-does-not-cover-line', 'boundary-node', 'boundary-edge'),
  ('line-does-not-cover-outside', 'boundary-edge', 'outside-point'),
  ('hole-face-covers-hole-point', 'hole', 'hole-point'),
  ('adjacent-does-not-cover-hole-point', 'adjacent', 'hole-point'),
  ('face-does-not-cover-extension', 'donut', 'exterior-extension')
) v(name, a_name, b_name)
JOIN cover_oracle a ON a.name = v.a_name
JOIN cover_oracle b ON b.name = v.b_name
ORDER BY v.name;

SET LOCAL search_path TO '';
SELECT 'quoted-schema', topology.ST_Covers(a.tg, b.tg)
FROM cover_features a, cover_features b WHERE a.name = 'nested' AND b.name = 'mixed-target';
SELECT 'null', topology.ST_Covers(NULL::topology.TopoGeometry, tg) IS NULL
FROM cover_features WHERE name = 'donut';
RESET search_path;

CREATE TABLE "4879 other".features();
SELECT NULL FROM topology.AddTopoGeometryColumn('4879 other', '4879 other', 'features', 'tg', 'POINT');
INSERT INTO "4879 other".features(tg) VALUES (topology.toTopoGeom('POINT(2 8)', '4879 other', 1));
SAVEPOINT other_topology;
SELECT 'other-topology', topology.ST_Covers(a.tg, b.tg)
FROM cover_features a, "4879 other".features b WHERE a.name = 'isolated-point';
ROLLBACK TO other_topology;

ROLLBACK;

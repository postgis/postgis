-- Trac #1236. The feature tables register layers but need no feature rows.
SET client_min_messages = warning;
BEGIN;
SELECT NULL FROM topology.CreateTopology('1236 topology', 0, 0, false, 0, true);
CREATE TABLE "1236 topology".features();
SELECT NULL FROM topology.AddTopoGeometryColumn(
  '1236 topology', '"1236 topology".features'::regclass, 'leaf', 10, 'COLLECTION');
SELECT NULL FROM topology.AddTopoGeometryColumn(
  '1236 topology', '"1236 topology".features'::regclass, 'middle', 20, 'COLLECTION', 10);
SELECT NULL FROM topology.AddTopoGeometryColumn(
  '1236 topology', '"1236 topology".features'::regclass, 'parent', 30, 'COLLECTION', 20);
SELECT NULL FROM topology.AddTopoGeometryColumn(
  '1236 topology', '"1236 topology".features'::regclass, 'point_parent', 40, 'POINT', 10);

ALTER SEQUENCE "1236 topology".topogeo_s_10 RESTART WITH 5000000001;
ALTER SEQUENCE "1236 topology".edge_data_edge_id_seq RESTART WITH 5000000001;

CREATE TEMP TABLE tg1236(label text PRIMARY KEY, tg topology.TopoGeometry);
INSERT INTO tg1236 VALUES
  ('empty', topology.CreateTopoGeom('1236 topology', 1, 10)),
  ('point', topology.toTopoGeom('POINT(0 0)', '1236 topology', 10)),
  ('other-point', topology.toTopoGeom('POINT(1 0)', '1236 topology', 10)),
  ('edge', topology.toTopoGeom('LINESTRING(1 10,2 10)', '1236 topology', 10)),
  ('touching-edge', topology.toTopoGeom('LINESTRING(2 10,3 10)', '1236 topology', 10)),
  ('face', topology.toTopoGeom('POLYGON((0 20,2 20,2 22,0 20))', '1236 topology', 10)),
  ('mixed', topology.toTopoGeom('GEOMETRYCOLLECTION(POINT(0 0),LINESTRING(1 10,2 10))',
    '1236 topology', 10));

INSERT INTO tg1236
SELECT 'reverse-edge', topology.CreateTopoGeom('1236 topology', 2, 10,
  ARRAY[ARRAY[-abs(e[1]), 2]]::topology.TopoElementArray)
FROM tg1236, LATERAL topology.GetTopoGeomElements(tg, true) AS e WHERE label = 'edge';
INSERT INTO tg1236
SELECT 'both-signs', topology.CreateTopoGeom('1236 topology', 2, 10,
  topology.TopoElementArray_agg(e))
FROM tg1236, LATERAL topology.GetTopoGeomElements(tg, true) AS e
WHERE label IN ('edge', 'reverse-edge');

INSERT INTO tg1236
SELECT v.label, topology.CreateTopoGeom('1236 topology', v.type, v.layer,
  topology.TopoElementArray_agg(ARRAY[(tg).id, (tg).layer_id]::topology.TopoElement))
FROM (VALUES
  ('disjoint', 4, 20, ARRAY['edge', 'touching-edge', 'point', 'face']),
  ('opposite-sign-overlap', 4, 20, ARRAY['edge', 'reverse-edge']),
  ('mixed-overlap', 4, 20, ARRAY['point', 'mixed']),
  ('other-branch', 4, 20, ARRAY['other-point']),
  ('shared-child-branch', 4, 20, ARRAY['point']),
  ('typed-parent', 1, 40, ARRAY['point']),
  ('wrong-child-type', 1, 40, ARRAY['edge'])
) AS v(label, type, layer, children)
JOIN tg1236 ON tg1236.label = ANY(v.children)
GROUP BY v.label, v.type, v.layer;

INSERT INTO tg1236
SELECT v.label, topology.CreateTopoGeom('1236 topology', 4, 30,
  topology.TopoElementArray_agg(ARRAY[(tg).id, (tg).layer_id]::topology.TopoElement))
FROM (VALUES
  ('nested-disjoint', ARRAY['disjoint', 'other-branch']),
  ('nested-shared-child', ARRAY['disjoint', 'shared-child-branch'])
) AS v(label, children)
JOIN tg1236 ON tg1236.label = ANY(v.children)
GROUP BY v.label;

SET LOCAL search_path TO '';
SELECT label, topology.IsValid(tg) FROM tg1236 ORDER BY label;
SELECT 'null', topology.IsValid(NULL::topology.TopoGeometry) IS NULL;
SELECT 'wrong-type', topology.IsValid(ROW((tg).topology_id, (tg).layer_id, (tg).id, 3)::topology.TopoGeometry)
FROM tg1236 WHERE label = 'point';
SELECT 'wrong-layer', topology.IsValid(ROW((tg).topology_id, -1, (tg).id, 1)::topology.TopoGeometry)
FROM tg1236 WHERE label = 'point';
SELECT 'wrong-topology', topology.IsValid(ROW(-1, (tg).layer_id, (tg).id, 1)::topology.TopoGeometry)
FROM tg1236 WHERE label = 'point';
SELECT 'malformed', topology.IsValid(ROW((tg).topology_id, (tg).layer_id, NULL, 1)::topology.TopoGeometry)
FROM tg1236 WHERE label = 'point';
RESET search_path;

SAVEPOINT missing_child;
DELETE FROM "1236 topology".relation r USING tg1236 t
WHERE t.label = 'point' AND (r.layer_id, r.topogeo_id) = ((t.tg).layer_id, (t.tg).id);
SELECT 'missing-child', topology.IsValid(tg) FROM tg1236 WHERE label = 'typed-parent';
SELECT 'unrelated-healthy', topology.IsValid(tg) FROM tg1236 WHERE label = 'edge';
ROLLBACK TO missing_child;

SAVEPOINT missing_primitives;
DELETE FROM "1236 topology".edge_data;
DELETE FROM "1236 topology".node;
DELETE FROM "1236 topology".face WHERE face_id > 0;
SELECT 'missing-' || label, topology.IsValid(tg)
FROM tg1236 WHERE label IN ('point', 'reverse-edge', 'face', 'nested-disjoint') ORDER BY label;
ROLLBACK TO missing_primitives;

SAVEPOINT broken_hierarchy;
ALTER TABLE topology.layer DISABLE TRIGGER layer_integrity_checks;
UPDATE topology.layer SET child_id = 20
WHERE topology_id = (SELECT (tg).topology_id FROM tg1236 WHERE label = 'disjoint')
  AND layer_id = 20;
SELECT 'invalid-hierarchy', topology.IsValid(tg) FROM tg1236 WHERE label = 'disjoint';
ROLLBACK TO broken_hierarchy;

SAVEPOINT corrupt_links;
ALTER TABLE "1236 topology".relation DISABLE TRIGGER relation_integrity_checks;
INSERT INTO "1236 topology".relation (topogeo_id, layer_id, element_id, element_type)
SELECT (tg).id, (tg).layer_id, '-9223372036854775808'::bigint, 2
FROM tg1236 WHERE label = 'edge';
INSERT INTO "1236 topology".relation (topogeo_id, layer_id, element_id, element_type)
SELECT (tg).id, (tg).layer_id, 0, 3 FROM tg1236 WHERE label = 'face';
UPDATE "1236 topology".relation r SET element_type = 11
FROM tg1236 t WHERE t.label = 'typed-parent' AND (r.layer_id, r.topogeo_id) = ((t.tg).layer_id, (t.tg).id);
SELECT 'invalid-link-' || label, topology.IsValid(tg)
FROM tg1236 WHERE label IN ('edge', 'face', 'typed-parent') ORDER BY label;
ROLLBACK TO corrupt_links;

SAVEPOINT duplicate_child;
ALTER TABLE "1236 topology".relation DROP CONSTRAINT relation_layer_id_topogeo_id_element_id_element_type_key;
INSERT INTO "1236 topology".relation
SELECT r.* FROM "1236 topology".relation r JOIN tg1236 t
ON (r.layer_id, r.topogeo_id) = ((t.tg).layer_id, (t.tg).id) WHERE t.label = 'typed-parent';
SELECT 'duplicate-child', topology.IsValid(tg) FROM tg1236 WHERE label = 'typed-parent';
ROLLBACK TO duplicate_child;

ROLLBACK;

-- topology.RepairTopology contract tests (#5865)
\set VERBOSITY sqlstate
set client_min_messages to ERROR;

\i :top_builddir/topology/test/load_topology.sql
\i ../load_features.sql
\i ../more_features.sql
\i ../hierarchy.sql

-- Fingerprint of primitives, relation rows and primitive sequences
CREATE TEMP VIEW fp AS SELECT md5(concat(
  (SELECT jsonb_agg(n ORDER BY node_id) FROM city_data.node n),
  (SELECT jsonb_agg(e ORDER BY edge_id) FROM city_data.edge_data e),
  (SELECT jsonb_agg(f ORDER BY face_id) FROM city_data.face f),
  (SELECT jsonb_agg(r ORDER BY layer_id, topogeo_id, element_type, element_id)
   FROM city_data.relation r),
  (SELECT concat_ws('|', n.last_value, e.last_value, f.last_value,
                        n.is_called, e.is_called, f.is_called)
   FROM city_data.node_node_id_seq n, city_data.edge_data_edge_id_seq e,
        city_data.face_face_id_seq f))) AS h;

-- Every base (level 0) and hierarchical (level 1) feature must keep its shape
CREATE TEMP VIEW feat AS
  SELECT 'lp' AS l, feature_name::text AS n, feature::geometry AS g
  FROM features.land_parcels
  UNION ALL SELECT 'ts', feature_name, feature::geometry FROM features.traffic_signs
  UNION ALL SELECT 'cs', feature_name, feature::geometry FROM features.city_streets
  UNION ALL SELECT 'bp', feature_name, feature::geometry FROM features.big_parcels
  UNION ALL SELECT 'bs', feature_name, feature::geometry FROM features.big_streets
  UNION ALL SELECT 'bt', feature_name, feature::geometry FROM features.big_signs;
CREATE TEMP TABLE feat0 AS SELECT * FROM feat;
CREATE TEMP VIEW feat_ok AS
  SELECT count(*) AS n, bool_and(ST_Equals(a.g, b.g) IS TRUE) AS ok
  FROM feat0 a FULL JOIN feat b USING (l, n);
SELECT h AS fp0 FROM fp \gset

-- Clean topology and effective tolerance
SELECT 'clean', count(*) FILTER (WHERE phase <> 'summary'),
  count(*) FILTER (WHERE phase = 'summary'),
  bool_and((detail::jsonb->>'changes')::int = 0
       AND (detail::jsonb->>'tolerance')::float8 = 0) FILTER (WHERE phase = 'summary')
FROM topology.RepairTopology('city_data');
SELECT 'clean.precision', count(*) FILTER (WHERE phase <> 'summary')
FROM topology.RepairTopology('city_data', tolerance => -1);
SELECT 'clean.unchanged', h = :'fp0' FROM fp;
SELECT 'validators.clean',
  NOT EXISTS (SELECT FROM topology.ValidateTopology('city_data')),
  NOT EXISTS (SELECT FROM topology._ValidateTopologyRepair('city_data', NULL, ''));

-- Argument and isolation errors
SELECT 'e.topo', count(*) FROM topology.RepairTopology('non-existent');
SELECT 'e.topo-null', count(*) FROM topology.RepairTopology(NULL);
SELECT 'e.tol-2', count(*) FROM topology.RepairTopology('city_data', tolerance => -2);
SELECT 'e.nan', count(*) FROM topology.RepairTopology('city_data', tolerance => 'NaN');
SELECT 'e.inf', count(*) FROM topology.RepairTopology('city_data', tolerance => 'Infinity');
SELECT 'e.null', count(*) FROM topology.RepairTopology('city_data', tolerance => NULL);
SELECT 'e.dry-null', count(*) FROM topology.RepairTopology('city_data', dry_run => NULL);
SELECT 'e.srid', count(*) FROM topology.RepairTopology('city_data',
  bbox => ST_MakeEnvelope(0, 0, 1, 1, 4326));
BEGIN ISOLATION LEVEL REPEATABLE READ;
SELECT 'e.rr', count(*) FROM topology.RepairTopology('city_data');
ROLLBACK;
BEGIN ISOLATION LEVEL SERIALIZABLE READ ONLY;
SELECT 'e.serializable', count(*) FROM topology.RepairTopology('city_data', dry_run => true);
ROLLBACK;

-- #5865: wrong containing_face on non-isolated nodes plus broken links
BEGIN;
UPDATE city_data.node SET containing_face = 1 WHERE node_id IN (21, 22);
UPDATE city_data.edge_data
SET next_left_edge = -next_left_edge, next_right_edge = -next_right_edge
WHERE edge_id IN (19, 25);
SELECT '#5865.before', error, count(*)
FROM topology.ValidateTopology('city_data') GROUP BY 2 ORDER BY 2;
SELECT 'validators.links',
  EXISTS (SELECT FROM topology.ValidateTopology('city_data') WHERE error = 'invalid next_left_edge'),
  EXISTS (SELECT FROM topology._ValidateTopologyRepair('city_data', NULL, '')
          WHERE error = 'invalid next_left_edge');
COMMIT;

-- Use a separate transaction so the fixture's UPDATE locks cannot mask
-- the lock levels taken by a dry run.
BEGIN;
SELECT 'empty', count(*), bool_and(action = 'summary')
FROM topology.RepairTopology('city_data', bbox => 'POINT EMPTY', dry_run => true);
SELECT '#5865.dry', count(*) FILTER (WHERE phase <> 'summary') > 0
FROM topology.RepairTopology('city_data', dry_run => true);
SELECT '#5865.dry_locks', count(*)
FROM pg_locks l JOIN pg_class c ON l.relation = c.oid
WHERE l.pid = pg_backend_pid() AND c.relnamespace = 'city_data'::regnamespace
  AND l.mode <> 'AccessShareLock';
COMMIT;

BEGIN;
SELECT format('CREATE TEMP TABLE %I ON COMMIT DROP AS SELECT %L::text AS marker', name, name)
FROM unnest(ARRAY['node','edge','edge_data','face','shell_check','hole_check','face_check']) AS t(name)
\gexec
SELECT '#5865.repair', count(*) FILTER (WHERE phase <> 'summary') > 0
FROM topology.RepairTopology('city_data');
SELECT 'caller.temp', array_agg(marker ORDER BY marker)
FROM (
  SELECT marker FROM pg_temp.node UNION ALL SELECT marker FROM pg_temp.edge
  UNION ALL SELECT marker FROM pg_temp.edge_data UNION ALL SELECT marker FROM pg_temp.face
  UNION ALL SELECT marker FROM pg_temp.face_check
  UNION ALL SELECT marker FROM pg_temp.shell_check UNION ALL SELECT marker FROM pg_temp.hole_check
) t;
COMMIT;
SELECT '#5865.restored', h = :'fp0' FROM fp;
SELECT '#5865.idempotent', count(*) FILTER (WHERE phase <> 'summary')
FROM topology.RepairTopology('city_data');

-- The caller can set the old scratch-name GUC to arbitrary text.
BEGIN;
UPDATE city_data.edge_data SET next_left_edge = -next_left_edge WHERE edge_id = 19;
SET LOCAL postgis.rt_call_seq = 'not a number';
SAVEPOINT polluted_counter;
SELECT 'scratch.guc.preview', count(*) FILTER (WHERE action = 'update') > 0,
  count(*) FILTER (WHERE action = 'refused')
FROM topology.RepairTopology('city_data', dry_run => true);
ROLLBACK TO polluted_counter;
SET LOCAL postgis.rt_call_seq = '9223372036854775807';
SAVEPOINT overflowing_counter;
SELECT 'scratch.guc.apply', count(*) FILTER (WHERE action = 'update') > 0
FROM topology.RepairTopology('city_data');
SELECT 'scratch.guc.after', h = :'fp0' FROM fp;
ROLLBACK TO overflowing_counter;
ROLLBACK;

-- #5859: wrong mbr, F9 shell labelled universal, its hole side labelled
--    F2 instead of F1, and an unreferenced face without edges
BEGIN;
UPDATE city_data.face SET mbr = ST_MakeEnvelope(0, 0, 1, 1) WHERE face_id = 4;
UPDATE city_data.edge_data SET left_face = 0, right_face = 2 WHERE edge_id = 26;
INSERT INTO city_data.face(face_id) VALUES (100);
SELECT '#5859.before', error
FROM topology.ValidateTopology('city_data') GROUP BY 2 ORDER BY 2;
SELECT 'validators.faces',
  EXISTS (SELECT FROM topology.ValidateTopology('city_data') WHERE error = 'face without edges'),
  EXISTS (SELECT FROM topology._ValidateTopologyRepair('city_data', NULL, '')
          WHERE error = 'face without edges');
SELECT '#5859.repair', count(*) FILTER (WHERE phase <> 'summary') > 0
FROM topology.RepairTopology('city_data');
SELECT '#5859.after', count(*) FROM topology.ValidateTopology('city_data');
SELECT '#5859.faces', array_agg(face_id ORDER BY face_id) FILTER (WHERE face_id < 9),
  bool_or(face_id IN (9, 100)), count(*)
FROM city_data.face;
SELECT '#5859.hole', left_face > 9, right_face FROM city_data.edge_data WHERE edge_id = 26;
SELECT '#5859.features', * FROM feat_ok;
ROLLBACK;

-- #5862 geometry errors in an unreferenced island; dry run first
BEGIN;
INSERT INTO city_data.node(node_id, containing_face, geom) VALUES
  (101, NULL, 'POINT(100 0)'), (102, NULL, 'POINT(104 4)'),
  (103, NULL, 'POINT(100 4)'), (104, NULL, 'POINT(104 0)'),
  (105, NULL, 'POINT(110 0)'), (106, NULL, 'POINT(110 4)'),
  (107, NULL, 'POINT(120 0)'), (108, NULL, 'POINT(124 0)'), (109, 0, 'POINT(122 0)'),
  (110, 0, 'POINT(130 0)'), (111, 0, 'POINT(130 0)'),
  (112, NULL, 'POINT(140 0)'), (113, NULL, 'POINT(144 0)'),
  (114, 0, 'POINT(140 1)'), (115, 0, 'POINT(144 1)');
INSERT INTO city_data.edge VALUES
  (101, 101, 102, -101, 101, 0, 0, 'LINESTRING(100 0, 104 4)'),
  (102, 103, 104, -102, 102, 0, 0, 'LINESTRING(100 4, 104 0)'),
  (103, 105, 106, -103, 103, 0, 0, 'LINESTRING(110 0, 114 4, 114 0, 110 4)'),
  (104, 107, 108, -104, 104, 0, 0, 'LINESTRING(120 0, 124 0)'),
  (105, 112, 113, -105, 105, 0, 0, 'LINESTRING(140 1, 144 1)');
SELECT NULL FROM setval('city_data.node_node_id_seq', 115) n,
  setval('city_data.edge_data_edge_id_seq', 105) e;
SELECT '#5862.before', error
FROM topology.ValidateTopology('city_data') GROUP BY 2 ORDER BY 2;
SELECT 'validators.geometry',
  EXISTS (SELECT FROM topology.ValidateTopology('city_data') WHERE error = 'edge crosses edge'),
  EXISTS (SELECT FROM topology._ValidateTopologyRepair('city_data', NULL, '')
          WHERE error = 'edge crosses edge');
CREATE TEMP TABLE lw0 AS SELECT ST_Union(geom) AS g
FROM city_data.edge_data WHERE geom && ST_MakeEnvelope(99, -1, 145, 5);
SELECT h AS fp1 FROM fp \gset
CREATE TEMP TABLE plan AS
  SELECT * FROM topology.RepairTopology('city_data', dry_run => true);
SELECT '#5862.dry', count(*) FILTER (WHERE phase <> 'summary') > 0,
  bool_or(new_id < 0), (SELECT h = :'fp1' FROM fp),
  max((detail::jsonb->>'changes')::int) FILTER (WHERE phase = 'summary') =
    count(*) FILTER (WHERE phase <> 'summary')
FROM plan;
CREATE TEMP TABLE done AS SELECT * FROM topology.RepairTopology('city_data');
SELECT '#5862.same_plan', count(*) FROM (
  (SELECT phase, action, element_type FROM plan
   EXCEPT ALL SELECT phase, action, element_type FROM done)
  UNION ALL
  (SELECT phase, action, element_type FROM done
   EXCEPT ALL SELECT phase, action, element_type FROM plan)) d;
SELECT '#5862.done', bool_or(new_id < 0), coalesce(max(displacement), 0) FROM done;
SELECT '#5862.after', count(*) FROM topology.ValidateTopology('city_data');
SELECT '#5862.linework', ST_Equals(g, (SELECT ST_Union(geom) FROM city_data.edge_data
  WHERE geom && ST_MakeEnvelope(99, -1, 145, 5))) FROM lw0;
SELECT '#5862.nodes',
  count(*) FILTER (WHERE ST_Equals(geom, 'POINT(130 0)')),
  bool_and(containing_face IS NULL) FILTER (WHERE ST_Equals(geom, 'POINT(122 0)'))
FROM city_data.node;
SELECT '#5862.endpoints', start_node, end_node FROM city_data.edge_data WHERE edge_id = 105;
ROLLBACK;

-- A mismatching endpoint without a coincident node needs displacement.
BEGIN;
INSERT INTO city_data.node(node_id, geom) VALUES
  (101, 'POINT(100 0)'), (102, 'POINT(104 0)');
INSERT INTO city_data.edge VALUES
  (101, 101, 102, -101, 101, 0, 0, 'LINESTRING(100 0.125,104 0)');
SAVEPOINT exact;
SELECT count(*) FROM topology.RepairTopology('city_data');
ROLLBACK TO SAVEPOINT exact;
SELECT 'endpoint.tolerance', max(displacement) = 0.125
FROM topology.RepairTopology('city_data', tolerance => 0.125);
SELECT 'endpoint.after', count(*) FROM topology.ValidateTopology('city_data');
ROLLBACK;

-- Crossing at (1/3, 1/3) is not representable: exact repair refuses
--    without consuming sequences, 1e-12 repairs
BEGIN;
INSERT INTO city_data.node(node_id, geom) VALUES
  (101, 'POINT(0 0)'), (102, 'POINT(1 1)'), (103, 'POINT(0 1)'), (104, 'POINT(0.5 0)');
INSERT INTO city_data.edge VALUES
  (101, 101, 102, -101, 101, 0, 0, 'LINESTRING(0 0, 1 1)'),
  (102, 103, 104, -102, 102, 0, 0, 'LINESTRING(0 1, 0.5 0)');
SELECT NULL FROM setval('city_data.node_node_id_seq', 104) n,
  setval('city_data.edge_data_edge_id_seq', 102) e;
SELECT h AS fp2 FROM fp \gset
SELECT 'third.preview', array_agg(action), (SELECT h = :'fp2' FROM fp)
FROM topology.RepairTopology('city_data', tolerance => -1, dry_run => true);
SAVEPOINT exact;
SELECT 'third.exact', count(*) FROM topology.RepairTopology('city_data', tolerance => 0);
ROLLBACK TO SAVEPOINT exact;
SELECT 'third.atomic', h = :'fp2' FROM fp;
UPDATE topology.topology SET precision = 1e-12 WHERE name = 'city_data';
SELECT 'third.tolerance', max(displacement) > 0 AND max(displacement) <= 1e-12,
  max((detail::jsonb->>'tolerance')::float8) FILTER (WHERE phase = 'summary') = 1e-12
FROM topology.RepairTopology('city_data', tolerance => -1);
SELECT 'third.after', count(*) FROM topology.ValidateTopology('city_data');
SELECT 'third.edges', count(*) FROM city_data.edge_data
WHERE geom && ST_MakeEnvelope(-1, -1, 2, 2);
ROLLBACK;

-- Split referenced F4, cross referenced E25, merge F3 with a face that
-- every F3 TopoGeometry also references. Refuse the same merge with unequal
-- sets of references first.
BEGIN;
INSERT INTO city_data.node(node_id, geom) VALUES (121, 'POINT(11 33)'), (122, 'POINT(11 37)');
INSERT INTO city_data.face(face_id) VALUES (10);
INSERT INTO city_data.edge VALUES
  (120, 17, 13, 120, -120, 4, 4, 'LINESTRING(21 22, 35 14)'),
  (121, 121, 122, -121, 121, 1, 1, 'LINESTRING(11 33, 11 37)');
UPDATE city_data.edge_data SET right_face = 10 WHERE edge_id = 6;
SELECT NULL FROM setval('city_data.node_node_id_seq', 122) n,
  setval('city_data.edge_data_edge_id_seq', 121) e, setval('city_data.face_face_id_seq', 10) f;
INSERT INTO city_data.relation
  SELECT min(topogeo_id), 1, 10, 3 FROM city_data.relation
  WHERE layer_id = 1 AND element_id = 3 AND element_type = 3;
SELECT h AS fp_merge FROM fp \gset
SAVEPOINT unequal;
SELECT count(*) FROM topology.RepairTopology('city_data');
ROLLBACK TO SAVEPOINT unequal;
SELECT 'tg.unequal.atomic', h = :'fp_merge' FROM fp;
INSERT INTO city_data.relation
  SELECT topogeo_id, layer_id, 10, 3 FROM city_data.relation
  WHERE layer_id = 1 AND element_id = 3 AND element_type = 3
ON CONFLICT DO NOTHING;
SELECT 'tg.repair', count(*) FILTER (WHERE phase <> 'summary') > 0
FROM topology.RepairTopology('city_data');
SELECT 'tg.after', count(*) FROM topology.ValidateTopology('city_data');
SELECT 'tg.relation', count(*) FROM topology.ValidateTopologyRelation('city_data');
SELECT 'tg.features', * FROM feat_ok;
SELECT 'tg.signed', count(*), bool_and(element_id < 0)
FROM city_data.relation r JOIN features.city_streets s ON r.topogeo_id = id(s.feature)
WHERE s.feature_name = 'E25' AND r.layer_id = 3;
SELECT 'tg.faces', count(*) FILTER (WHERE face_id = 10),
  count(*) FILTER (WHERE face_id > 0) FROM city_data.face;
ROLLBACK;

-- Ambiguous boundary: swapped labels between referenced F3 and F4
BEGIN;
UPDATE city_data.edge_data SET left_face = right_face, right_face = left_face
WHERE edge_id = 19;
SELECT h AS fp3 FROM fp \gset
SAVEPOINT s;
SELECT 'tg.ambiguous', count(*) FROM topology.RepairTopology('city_data');
ROLLBACK TO SAVEPOINT s;
SELECT 'tg.ambiguous.atomic', h = :'fp3' FROM fp;
ROLLBACK;

-- Referenced orphan: F8 (in P3) loses every edge label
BEGIN;
UPDATE city_data.edge_data
SET left_face = CASE left_face WHEN 8 THEN 0 ELSE left_face END,
    right_face = CASE right_face WHEN 8 THEN 0 ELSE right_face END
WHERE 8 IN (left_face, right_face);
SELECT h AS fp4 FROM fp \gset
SELECT 'tg.orphan.preview', bool_or(action = 'refused' AND detail->>'reason' = 'orphan_referenced'),
  count(*) FILTER (WHERE action = 'refused') =
    max((detail->>'refused')::int) FILTER (WHERE phase = 'summary')
FROM topology.RepairTopology('city_data', dry_run => true);
SAVEPOINT s;
SELECT 'tg.orphan', count(*) FROM topology.RepairTopology('city_data');
ROLLBACK TO SAVEPOINT s;
SELECT 'tg.orphan.atomic', h = :'fp4' FROM fp;
ROLLBACK;

-- The bbox seeds edge 19 and closes over F3. Distant F8 has an independent
-- bad MBR and edge link that must stay untouched.
BEGIN;
UPDATE city_data.edge_data SET next_left_edge = -next_left_edge
WHERE edge_id IN (14, 19);
UPDATE city_data.face SET mbr = ST_MakeEnvelope(0, 0, 1, 1) WHERE face_id IN (8, 3);
-- With identical stale MBRs, validating the old extent of F3 must
-- detect the untouched error on F8 and refuse before applying anything.
SELECT 'bbox.overlap', count(*) FILTER (WHERE action='refused')
FROM topology.RepairTopology('city_data', bbox => ST_MakeEnvelope(20, 15, 22, 16), dry_run => true);
UPDATE city_data.face SET mbr = ST_MakeEnvelope(10, 15, 11, 16) WHERE face_id = 3;
SELECT 'bbox', count(*) FILTER (WHERE phase <> 'summary') > 0
FROM topology.RepairTopology('city_data', bbox => ST_MakeEnvelope(20, 15, 22, 16));
SELECT 'bbox.near', e.next_left_edge, box2d(f.mbr)
FROM city_data.edge_data e, city_data.face f WHERE e.edge_id = 19 AND f.face_id = 3;
SELECT 'bbox.distant', e.next_left_edge, box2d(f.mbr)
FROM city_data.edge_data e, city_data.face f WHERE e.edge_id = 14 AND f.face_id = 8;
ROLLBACK;

-- Validation cannot return a clean summary for malformed stored primitives.
BEGIN;
ALTER TABLE city_data.face ALTER COLUMN mbr TYPE geometry;
UPDATE city_data.face SET mbr = ST_SetSRID(mbr, 4326) WHERE face_id = 4;
SELECT 'mbr.srid.repair', count(*) FROM topology.RepairTopology('city_data')
WHERE phase = 'faces' AND action = 'update' AND old_id = 4;
SELECT 'mbr.srid.after', count(*) FROM topology.ValidateTopology('city_data');
UPDATE city_data.face SET mbr = ST_Boundary(mbr) WHERE face_id=4;
SELECT 'mbr.type.repair', count(*) FROM topology.RepairTopology('city_data')
WHERE phase='faces' AND action='update' AND old_id=4;
SELECT 'mbr.type.after', count(*) FROM topology.ValidateTopology('city_data');
ROLLBACK;

BEGIN;
ALTER TABLE city_data.relation DISABLE TRIGGER relation_integrity_checks;
UPDATE city_data.relation SET element_id = 999
WHERE layer_id = 1 AND element_type = 3 AND element_id = 4;
SELECT 'relation.preview', count(*) FILTER (WHERE action = 'refused') > 0
FROM topology.RepairTopology('city_data', dry_run => true);
SAVEPOINT global_check;
SELECT 'relation.apply', count(*) FROM topology.RepairTopology('city_data');
ROLLBACK TO global_check;
ALTER TABLE city_data.edge_data DISABLE TRIGGER edge_data_sync_links;
UPDATE city_data.edge_data SET abs_next_left_edge=1 WHERE edge_id=26;
SELECT 'relation.outside', count(*) FROM topology.RepairTopology('city_data',
  bbox=>ST_MakeEnvelope(4,31,7,34)) WHERE phase='edges' AND action='update';
ROLLBACK;

BEGIN;
ALTER TABLE city_data.edge_data ALTER COLUMN geom DROP NOT NULL;
UPDATE city_data.edge_data SET geom = NULL WHERE edge_id = 4;
SELECT 'null.edge.preview', count(*) FILTER (WHERE action = 'refused') > 0
FROM topology.RepairTopology('city_data', dry_run => true);
SELECT 'null.edge.apply', count(*) FROM topology.RepairTopology('city_data');
ROLLBACK;

-- A raw diagonal splits referenced F4 into two faces without changing
-- its TopoGeometries. An existing boundary with both labels lost is
-- still the boundary between the original faces.
BEGIN;
INSERT INTO city_data.edge VALUES
  (120, 17, 13, 120, -120, 0, 0, 'LINESTRING(21 22,35 14)');
SAVEPOINT trigger_check;
CREATE FUNCTION pg_temp.suppress_member() RETURNS trigger AS
$$ BEGIN RETURN NULL; END $$ LANGUAGE plpgsql;
CREATE TRIGGER suppress_member BEFORE INSERT ON city_data.relation
  FOR EACH ROW EXECUTE FUNCTION pg_temp.suppress_member();
SELECT 'diagonal.suppressed', count(*) FROM topology.RepairTopology('city_data');
ROLLBACK TO trigger_check;
SELECT 'diagonal.split', count(*) FROM topology.RepairTopology('city_data')
WHERE phase = 'faces' AND action = 'create';
SELECT 'diagonal.sides', left_face > 0 AND right_face > 0 AND left_face <> right_face
FROM city_data.edge_data WHERE edge_id = 120;
SELECT 'diagonal.after', count(*) FROM topology.ValidateTopology('city_data');
SELECT 'diagonal.features', * FROM feat_ok;
ROLLBACK;

BEGIN;
UPDATE city_data.edge_data SET left_face = 0, right_face = 0 WHERE edge_id = 19;
SELECT 'interior.repair', count(*) > 0 FROM topology.RepairTopology('city_data')
WHERE action = 'update';
SELECT 'interior.sides', left_face, right_face FROM city_data.edge_data WHERE edge_id = 19;
SELECT 'interior.after', count(*) FROM topology.ValidateTopology('city_data');
SELECT 'interior.features', * FROM feat_ok;
ROLLBACK;

-- F1's shell node is outside the bbox containing the mislabelled hole.
BEGIN;
UPDATE city_data.edge_data SET right_face = 2 WHERE edge_id = 26;
SELECT 'bbox.hole.repair', count(*) > 0
FROM topology.RepairTopology('city_data', bbox => ST_MakeEnvelope(4,31,7,34))
WHERE action = 'update';
SELECT 'bbox.hole.sides', left_face, right_face FROM city_data.edge_data WHERE edge_id = 26;
SELECT 'bbox.hole.after', count(*) FROM topology.ValidateTopology('city_data');
SELECT 'bbox.hole.features', * FROM feat_ok;
UPDATE city_data.edge_data SET right_face = 0 WHERE edge_id = 26;
SELECT 'bbox.hole.zero', count(*) FROM topology.RepairTopology('city_data',
  bbox => ST_MakeEnvelope(4,31,7,34)) WHERE phase='edges' AND action='update';
SELECT 'bbox.hole.zero.after', count(*) FROM topology.ValidateTopology('city_data');
ROLLBACK;

-- The bbox repair reaches the face named by an empty isolated node.
BEGIN;
INSERT INTO city_data.node(node_id, containing_face, geom) VALUES (101, 1, 'POINT EMPTY');
UPDATE city_data.face SET mbr = NULL WHERE face_id = 1;
SELECT 'bbox.empty.node.preview', count(*) FILTER (WHERE action = 'refused') > 0
FROM topology.RepairTopology('city_data', bbox => 'POINT(8 30)', dry_run => true);
SELECT 'bbox.empty.node.apply', count(*)
FROM topology.RepairTopology('city_data', bbox => 'POINT(8 30)');
ROLLBACK;

-- The orphaned faces come into scope through their deleted edges.
BEGIN;
INSERT INTO city_data.face(face_id, mbr) VALUES (101, NULL), (102, ST_MakeEnvelope(1,1,2,2));
INSERT INTO city_data.node(node_id, geom) VALUES (101, 'POINT(100 100)'), (102, 'POINT(101 100)');
INSERT INTO city_data.edge VALUES
  (101, 101, 101, -101, 101, 101, 101, 'LINESTRING(100 100,100 100)'),
  (102, 102, 102, -102, 102, 102, 102, 'LINESTRING(101 100,101 100)');
SELECT 'bbox.orphans', count(*) FROM topology.RepairTopology('city_data',
  bbox => ST_MakeEnvelope(99,99,102,101)) WHERE phase = 'faces' AND action = 'delete';
SELECT 'bbox.orphans.after', count(*) FROM topology.ValidateTopology('city_data');
ROLLBACK;

-- A crossing first proves that the plan needs new node and edge IDs.
-- An out-of-bbox coincidence then falls inside the planned edit envelope,
-- causing post-validation to refuse. Both calls must preserve sequences.
BEGIN;
INSERT INTO city_data.node(node_id, geom) VALUES
  (101, 'POINT(98 100)'), (102, 'POINT(102 100)'),
  (103, 'POINT(100 98)'), (104, 'POINT(100 102)');
INSERT INTO city_data.edge VALUES
  (101, 101, 102, -101, 101, 0, 0, 'LINESTRING(98 100,102 100)'),
  (102, 103, 104, -102, 102, 0, 0, 'LINESTRING(100 98,100 102)');
SELECT 'postcheck.plan', count(*) FILTER (WHERE phase = 'nodes'),
  count(*) FILTER (WHERE phase = 'edges')
FROM topology.RepairTopology('city_data', bbox => 'POINT(100 100)', dry_run => true)
WHERE action = 'create';
SAVEPOINT good_sequence;
ALTER SEQUENCE city_data.edge_data_edge_id_seq MINVALUE -5 MAXVALUE -1
  START WITH -2 RESTART WITH -2;
SELECT h AS fp_bad_seq FROM fp \gset
SELECT 'negative.seq.preview', count(*) FILTER (WHERE action = 'refused') > 0
FROM topology.RepairTopology('city_data', bbox => 'POINT(100 100)', dry_run => true);
SAVEPOINT refusal;
SELECT 'negative.seq.apply', count(*)
FROM topology.RepairTopology('city_data', bbox => 'POINT(100 100)');
ROLLBACK TO refusal;
SELECT 'negative.seq.atomic', h = :'fp_bad_seq' FROM fp;
ROLLBACK TO good_sequence;
-- A sequence too far behind the live IDs must cause the same refusal
-- before either mode can consume an ID.
SAVEPOINT lagging_sequence;
INSERT INTO city_data.node(node_id, containing_face, geom)
VALUES (70000, 0, 'POINT(900 900)');
ALTER SEQUENCE city_data.node_node_id_seq RESTART WITH 1;
ALTER SEQUENCE city_data.edge_data_edge_id_seq RESTART WITH 103;
SELECT h AS fp_lagging_seq FROM fp \gset
SELECT 'lagging.seq.preview', count(*) FILTER (WHERE action = 'refused') > 0,
  (SELECT h = :'fp_lagging_seq' FROM fp)
FROM topology.RepairTopology('city_data', bbox => 'POINT(100 100)', dry_run => true);
SAVEPOINT lagging_apply;
SELECT 'lagging.seq.apply', count(*)
FROM topology.RepairTopology('city_data', bbox => 'POINT(100 100)');
ROLLBACK TO lagging_apply;
SELECT 'lagging.seq.atomic', h = :'fp_lagging_seq' FROM fp;
ROLLBACK TO lagging_sequence;
INSERT INTO city_data.node(node_id, containing_face, geom)
VALUES (105, 0, 'POINT(101 101)'), (106, 0, 'POINT(101 101)');
SELECT h AS fp_post FROM fp \gset
SELECT 'postcheck.preview', count(*) FILTER (WHERE action = 'refused') > 0,
  (SELECT h = :'fp_post' FROM fp)
FROM topology.RepairTopology('city_data', bbox => 'POINT(100 100)', dry_run => true);
SAVEPOINT refusal;
SELECT 'postcheck.apply', count(*) FROM topology.RepairTopology('city_data', bbox => 'POINT(100 100)');
ROLLBACK TO refusal;
SELECT 'postcheck.atomic', h = :'fp_post' FROM fp;
ROLLBACK;

-- The combined segment count exceeds 4096, but each distant cluster fits.
BEGIN;
INSERT INTO city_data.node(node_id, containing_face, geom) VALUES
  (101, NULL, 'POINT(0 100)'), (102, NULL, 'POINT(2050 100)'), (103, 0, 'POINT(1025 100)'),
  (104, NULL, 'POINT(1000000 100)'), (105, NULL, 'POINT(1002050 100)'), (106, 0, 'POINT(1001025 100)');
WITH line AS (SELECT ST_MakeLine(ST_MakePoint(x,100) ORDER BY x) AS g FROM generate_series(0,2050) x)
INSERT INTO city_data.edge
SELECT 101, 101, 102, -101, 101, 0, 0, g FROM line
UNION ALL SELECT 102, 104, 105, -102, 102, 0, 0, ST_Translate(g,1000000,0) FROM line;
SAVEPOINT within_limit;
UPDATE city_data.edge_data SET geom = ST_Segmentize(geom, 0.5) WHERE edge_id = 101;
SELECT 'cluster.limit.preview', count(*) FILTER (WHERE action = 'refused') > 0
FROM topology.RepairTopology('city_data', dry_run => true);
SAVEPOINT refusal;
SELECT 'cluster.limit.apply', count(*) FROM topology.RepairTopology('city_data');
ROLLBACK TO refusal;
-- The box misses this incoming edge but includes part of E101. Walking
-- the star at their shared endpoint must not negate the minimum integer.
INSERT INTO city_data.node VALUES (107, NULL, 'POINT(-1 100)');
INSERT INTO city_data.edge VALUES
  (-2147483648, 107, 101, 101, 101, 0, 0, 'LINESTRING(-1 100,0 100)');
SELECT 'bbox.invalid.star', detail ->> 'reason'
FROM topology.RepairTopology('city_data', bbox => 'POINT(1025 100)', dry_run => true)
WHERE action = 'refused';
ROLLBACK TO within_limit;
SELECT 'clusters.repair', count(*) FROM topology.RepairTopology('city_data')
WHERE phase = 'edges' AND action = 'create';
SELECT 'clusters.after', count(*) FROM topology.ValidateTopology('city_data');
ROLLBACK;

-- A level-1 feature references a child with relation rows but no parcel row.
BEGIN;
SELECT topology.CreateTopoGeom('city_data', 3, 1, '{{4,3}}') AS sweep_child \gset
INSERT INTO features.big_parcels(feature_name, feature)
SELECT 'relation-only child', topology.CreateTopoGeom('city_data', 3, layer_id,
  ARRAY[ARRAY[id(:'sweep_child'::topology.TopoGeometry), 1]]::topology.TopoElementArray)
FROM topology.layer
WHERE topology_id = topology.GetTopologyID('city_data') AND table_name = 'big_parcels'
  AND level = 1;
SELECT 'sweep.child',
  EXISTS (SELECT FROM features.big_parcels p JOIN city_data.relation r
    ON r.layer_id = (p.feature).layer_id AND r.topogeo_id = id(p.feature)
    WHERE p.feature_name = 'relation-only child' AND r.element_type = 1
      AND r.element_id = id(:'sweep_child'::topology.TopoGeometry)),
  NOT EXISTS (SELECT FROM features.land_parcels
    WHERE id(feature) = id(:'sweep_child'::topology.TopoGeometry));

CREATE TEMP VIEW sweep_shapes AS
  SELECT CASE WHEN l IN ('lp', 'ts', 'cs') THEN 'base' ELSE 'hierarchical' END AS kind,
    l, n, g FROM feat
  UNION ALL SELECT 'relation-only', 'lp', 'child', :'sweep_child'::topology.TopoGeometry::geometry;
CREATE TEMP TABLE sweep_before AS SELECT * FROM sweep_shapes;
CREATE TEMP VIEW sweep_preserved AS
  SELECT kind, count(*), bool_and(ST_Equals(a.g, b.g) IS TRUE) AS ok
  FROM sweep_before a FULL JOIN sweep_shapes b USING (kind, l, n)
  GROUP BY kind;
CREATE TEMP VIEW sweep_errors AS
  SELECT (SELECT count(*) FROM topology.ValidateTopology('city_data')) AS primitives,
    (SELECT count(*) FROM topology.ValidateTopologyRelation('city_data')) AS relations,
    count(*) FILTER (WHERE abs_next_left_edge IS DISTINCT FROM abs(next_left_edge)
      OR abs_next_right_edge IS DISTINCT FROM abs(next_right_edge)) AS abs_links
  FROM city_data.edge_data;

-- Valid references can still change a feature. Check which shapes change
-- when siblings trade faces, a parent loses a child, or the child moves.
CREATE TEMP VIEW sweep_control AS
  SELECT *, (SELECT string_agg(kind, ',' ORDER BY kind COLLATE "C")
             FROM sweep_preserved WHERE NOT ok) AS changed
  FROM sweep_errors;
SAVEPOINT intact;
UPDATE city_data.relation SET topogeo_id = 3 - topogeo_id
WHERE layer_id = 1 AND topogeo_id IN (1, 2);
SELECT 'sweep.siblings', * FROM sweep_control;
ROLLBACK TO intact;
DELETE FROM city_data.relation WHERE layer_id = 4 AND topogeo_id = 1 AND element_id = 2;
SELECT 'sweep.parent', * FROM sweep_control;
ROLLBACK TO intact;
UPDATE city_data.relation SET element_id = 5
WHERE layer_id = 1 AND topogeo_id = id(:'sweep_child'::topology.TopoGeometry);
SELECT 'sweep.moved', * FROM sweep_control;
ROLLBACK TO intact;

-- Break both signed links and the cached absolute links on E19.
SET CONSTRAINTS ALL IMMEDIATE;
ALTER TABLE city_data.edge_data DISABLE TRIGGER edge_data_sync_links;
UPDATE city_data.edge_data
SET next_left_edge = -next_left_edge, next_right_edge = -next_right_edge,
    abs_next_left_edge = edge_id, abs_next_right_edge = edge_id
WHERE edge_id = 19;
ALTER TABLE city_data.edge_data ENABLE TRIGGER edge_data_sync_links;
SET CONSTRAINTS ALL DEFERRED;
UPDATE city_data.node SET containing_face = 0 WHERE node_id IN (4, 6);
UPDATE city_data.face SET mbr = ST_MakeEnvelope(100, 100, 101, 101) WHERE face_id IN (0, 4);
UPDATE city_data.edge_data SET right_face = 0 WHERE edge_id = 26;
INSERT INTO city_data.face(mbr) VALUES (ST_MakeEnvelope(100, 100, 101, 101));

SAVEPOINT sweep_metadata;
SELECT 'sweep.metadata', count(*) FILTER (WHERE phase <> 'summary') > 0
FROM topology.RepairTopology('city_data');
SELECT 'sweep.metadata.after', * FROM sweep_errors;
SELECT 'sweep.metadata.shapes', * FROM sweep_preserved WHERE kind = 'relation-only';
ROLLBACK TO sweep_metadata;

-- Add geometry defects to the same damaged topology. The diagonal splits
-- F4, so repair must update its references, including the relation-only child.
INSERT INTO city_data.node(node_id, containing_face, geom) VALUES
  (121, NULL, 'POINT(11 33)'), (122, NULL, 'POINT(11 37)'),
  (123, 0, 'POINT(9 35)'), (124, 0, 'POINT(10 35)');
INSERT INTO city_data.edge VALUES
  (120, 17, 13, 120, -120, 4, 4, 'LINESTRING(21 22,35 14)'),
  (121, 121, 122, -121, 121, 1, 1, 'LINESTRING(11 33,11 37)');
SELECT NULL FROM setval('city_data.node_node_id_seq', 124) n,
  setval('city_data.edge_data_edge_id_seq', 121) e;
SELECT 'sweep.before', error
FROM topology.ValidateTopology('city_data') GROUP BY error ORDER BY error COLLATE "C";
SELECT 'sweep.repair', count(*) FILTER (WHERE phase <> 'summary') > 0
FROM topology.RepairTopology('city_data');
SELECT 'sweep.after', * FROM sweep_errors;
SELECT 'sweep.child.faces', count(*) FROM city_data.relation
WHERE layer_id = 1 AND topogeo_id = id(:'sweep_child'::topology.TopoGeometry);
SELECT 'sweep.shapes', * FROM sweep_preserved ORDER BY kind COLLATE "C";
SELECT h AS sweep_after FROM fp \gset
SELECT 'sweep.again', count(*) FILTER (WHERE phase <> 'summary'),
  max((detail->>'changes')::int) FILTER (WHERE phase = 'summary')
FROM topology.RepairTopology('city_data');
SELECT 'sweep.unchanged', h = :'sweep_after' FROM fp;
ROLLBACK;

SELECT NULL FROM topology.DropTopology('city_data');
SELECT NULL FROM topology.CreateTopology('empty_repair');
DELETE FROM empty_repair.face WHERE face_id = 0;
SELECT 'missing', count(*) FROM topology.RepairTopology('empty_repair') WHERE action = 'create';
UPDATE empty_repair.face SET mbr = ST_MakeEnvelope(0,0,1,1);
SELECT 'universal', count(*) FROM topology.RepairTopology('empty_repair') WHERE action = 'update';
SELECT 'restored', face_id, mbr IS NULL FROM empty_repair.face;
SELECT NULL FROM topology.DropTopology('empty_repair');
DROP SCHEMA features CASCADE;

-- No boundary edge box intersects this interior point.
BEGIN;
SELECT NULL FROM topology.CreateTopology('box_repair');
SELECT NULL
FROM unnest(ARRAY['LINESTRING(0 0,10 0)','LINESTRING(10 0,10 10)',
                 'LINESTRING(10 10,0 10)','LINESTRING(0 10,0 0)']::geometry[]) g,
     LATERAL topology.TopoGeo_AddLineString('box_repair', g);
UPDATE box_repair.face SET mbr=NULL WHERE face_id>0;
SELECT 'bbox.interior', count(*) FROM topology.RepairTopology('box_repair', bbox=>'POINT(5 5)')
WHERE action='update';
SELECT 'bbox.interior.after', count(*) FROM topology.ValidateTopology('box_repair');
ROLLBACK;

-- Wrong-SRID envelopes outside the bbox must remain unchanged, whether
-- they belong to a live face or to an orphan.
BEGIN;
SELECT NULL FROM topology.CreateTopology('remote_srid');
SELECT NULL FROM topology.TopoGeo_AddLineString('remote_srid',
  'LINESTRING(0 0,10 0,10 10,0 10,0 0)');
SELECT NULL FROM topology.TopoGeo_AddLineString('remote_srid','LINESTRING(200 200,201 201)');
-- The second nearest edge can be out of scope even for a clean call.
UPDATE remote_srid.edge_data SET geom=ST_SetSRID(geom,4326) WHERE start_node<>end_node;
SELECT 'bbox.srid.nearest', count(*) FILTER (WHERE action='refused')
FROM topology.RepairTopology('remote_srid', bbox => 'POINT(5 5)', dry_run => true);
UPDATE remote_srid.edge_data SET geom=ST_SetSRID(geom,0) WHERE start_node<>end_node;
UPDATE remote_srid.face SET mbr=NULL WHERE face_id=1;
SELECT 'bbox.boundary', count(*) FILTER (WHERE phase='faces' AND action='update')
FROM topology.RepairTopology('remote_srid', bbox => 'POINT(5 0)');
SET CONSTRAINTS ALL IMMEDIATE;
ALTER TABLE remote_srid.face ALTER COLUMN mbr TYPE geometry;
UPDATE remote_srid.face SET mbr = ST_SetSRID(mbr, 4326) WHERE face_id = 1;
INSERT INTO remote_srid.face(face_id, mbr)
VALUES (100, ST_MakeEnvelope(100, 99, 102, 101, 4326));
CREATE TEMP TABLE remote_mbr AS SELECT face_id, mbr FROM remote_srid.face WHERE face_id > 0;
SELECT 'bbox.srid.remote', count(*) FILTER (WHERE phase <> 'summary')
FROM topology.RepairTopology('remote_srid', bbox => 'POINT(200 200)');
UPDATE remote_srid.edge_data SET next_left_edge=edge_id WHERE start_node<>end_node;
SELECT 'bbox.srid.local', count(*) FILTER (WHERE action='update' AND phase='edges')
FROM topology.RepairTopology('remote_srid', bbox => 'POINT(200 200)');
SELECT 'bbox.srid.remote.face', b.face_id, f.mbr IS NOT DISTINCT FROM b.mbr
FROM remote_mbr b LEFT JOIN remote_srid.face f USING (face_id) ORDER BY b.face_id;
ROLLBACK;

-- A stale MBR hides the parent from the face index. The nearest edge
-- mislabels the hole, but the isolated node still belongs to the parent.
BEGIN;
SELECT NULL FROM topology.CreateTopology('hidden_parent');
SELECT NULL FROM unnest(ARRAY['LINESTRING(2 2,10 2)','LINESTRING(10 2,10 10)',
  'LINESTRING(10 10,2 10)','LINESTRING(2 10,2 2)','LINESTRING(4 4,8 4,8 8,4 8,4 4)']::geometry[]) g,
  LATERAL topology.TopoGeo_AddLineString('hidden_parent',g);
SAVEPOINT hidden_mbr;
SET CONSTRAINTS ALL IMMEDIATE;
ALTER TABLE hidden_parent.face ALTER COLUMN mbr TYPE geometry;
UPDATE hidden_parent.face SET mbr=ST_MakeEnvelope(14,14,15,15,4326) WHERE face_id=1;
SELECT 'bbox.hidden.srid',count(*) FILTER (WHERE phase='faces' AND action='update')
FROM topology.RepairTopology('hidden_parent',bbox=>ST_MakeEnvelope(3,1,6,3));
SELECT 'bbox.hidden.srid.after',count(*) FROM topology.ValidateTopology('hidden_parent');
ROLLBACK TO hidden_mbr;

-- Even without an isolated node to expose the error, a mislabelled
-- universal side must not hide the parent.
UPDATE hidden_parent.face SET mbr=ST_MakeEnvelope(14,14,15,15) WHERE face_id=1;
UPDATE hidden_parent.edge_data SET right_face=0 WHERE left_face=2;
SELECT 'bbox.hidden.zero',count(*) FILTER (WHERE action='update')
FROM topology.RepairTopology('hidden_parent',bbox=>'POINT(4 4)');
SELECT 'bbox.hidden.zero.after',count(*) FROM topology.ValidateTopology('hidden_parent');
ROLLBACK TO hidden_mbr;

SELECT NULL FROM topology.TopoGeo_AddPoint('hidden_parent','POINT(3.9 4.1)');
UPDATE hidden_parent.face SET mbr=ST_MakeEnvelope(14,14,15,15) WHERE face_id=1;
UPDATE hidden_parent.edge_data SET right_face=2 WHERE left_face=2;
SELECT 'bbox.hidden.preview',count(*) FILTER (WHERE action='update')
FROM topology.RepairTopology('hidden_parent',bbox=>ST_MakeEnvelope(3.8,3.8,4.2,4.2),dry_run=>true);
SELECT 'bbox.hidden.apply',count(*) FILTER (WHERE action='update')
FROM topology.RepairTopology('hidden_parent',bbox=>ST_MakeEnvelope(3.8,3.8,4.2,4.2));
SELECT 'bbox.hidden.parent',right_face,containing_face,ST_Equals(mbr,ST_MakeEnvelope(2,2,10,10))
FROM hidden_parent.edge_data,hidden_parent.node,hidden_parent.face
WHERE left_face=2 AND containing_face IS NOT NULL AND face_id=1;
SELECT 'bbox.hidden.after',count(*) FROM topology.ValidateTopology('hidden_parent');
ROLLBACK;

-- F3 is a hole in F1. Neither its advertised neighbour F2 nor the
-- disjoint parent MBR identifies the enclosing shell.
BEGIN;
SELECT NULL FROM topology.CreateTopology('hidden_parent');
SELECT NULL FROM unnest(ARRAY['LINESTRING(2 2,10 2)','LINESTRING(10 2,10 10)',
  'LINESTRING(10 10,2 10)','LINESTRING(2 10,2 2)',
  'LINESTRING(20 20,22 20,22 22,20 22,20 20)',
  'LINESTRING(4 4,8 4,8 8,4 8,4 4)']::geometry[]) g,
  LATERAL topology.TopoGeo_AddLineString('hidden_parent',g);
SAVEPOINT hidden_mbr;
UPDATE hidden_parent.face SET mbr=ST_MakeEnvelope(14,14,15,15) WHERE face_id=1;
UPDATE hidden_parent.edge_data SET right_face=2 WHERE left_face=3;
SELECT 'bbox.hidden.third',count(*) FILTER (WHERE action='update')
FROM topology.RepairTopology('hidden_parent',bbox=>'POINT(4 4)');
SELECT 'bbox.hidden.third.parent',right_face,ST_Equals(mbr,ST_MakeEnvelope(2,2,10,10))
FROM hidden_parent.edge_data,hidden_parent.face WHERE left_face=3 AND face_id=1;
SELECT 'bbox.hidden.third.after',count(*) FROM topology.ValidateTopology('hidden_parent');
SELECT 'bbox.hidden.third.again',count(*) FILTER (WHERE phase<>'summary')
FROM topology.RepairTopology('hidden_parent',bbox=>'POINT(4 4)');
ROLLBACK TO hidden_mbr;

-- The stale box still covers the western crossing, but misses the hole.
UPDATE hidden_parent.face SET mbr=ST_MakeEnvelope(2,2,3,10) WHERE face_id=1;
UPDATE hidden_parent.edge_data SET right_face=0 WHERE left_face=3;
SELECT 'bbox.hidden.shrunk',count(*) FILTER (WHERE action='update')
FROM topology.RepairTopology('hidden_parent',bbox=>'POINT(4 4)');
SELECT 'bbox.hidden.shrunk.parent',right_face,ST_Equals(mbr,ST_MakeEnvelope(2,2,10,10))
FROM hidden_parent.edge_data,hidden_parent.face WHERE left_face=3 AND face_id=1;
SELECT 'bbox.hidden.shrunk.after',count(*) FROM topology.ValidateTopology('hidden_parent');
ROLLBACK;

-- A bbox on the eastern edge of a multi-edge hole must look past the
-- hole's own western edge to find the stale parent face.
BEGIN;
SELECT NULL FROM topology.CreateTopology('hidden_east');
SELECT NULL FROM unnest(ARRAY['LINESTRING(2 2,10 2)','LINESTRING(10 2,10 10)',
  'LINESTRING(10 10,2 10)','LINESTRING(2 10,2 2)',
  'LINESTRING(20 20,22 20,22 22,20 22,20 20)',
  'LINESTRING(4 4,8 4)','LINESTRING(8 4,8 8)',
  'LINESTRING(8 8,4 8)','LINESTRING(4 8,4 4)']::geometry[]) g,
  LATERAL topology.TopoGeo_AddLineString('hidden_east',g);
-- The box hits the middle of an edge, but neither endpoint is inside it.
UPDATE hidden_east.edge_data SET next_left_edge = -next_left_edge
WHERE geom && 'POINT(10 6)'::geometry;
SELECT 'bbox.east.link', count(*) FILTER (WHERE action = 'update')
FROM topology.RepairTopology('hidden_east', bbox => 'POINT(10 6)');
SELECT 'bbox.east.link.after', count(*) FROM topology.ValidateTopology('hidden_east');

SAVEPOINT hidden_east_mbr;
UPDATE hidden_east.face SET mbr=ST_MakeEnvelope(14,14,15,15) WHERE face_id=1;
UPDATE hidden_east.edge_data SET right_face=0 WHERE left_face=3;
SELECT 'bbox.hidden.east.disjoint',count(*) FILTER (WHERE action='update')
FROM topology.RepairTopology('hidden_east',bbox=>'POINT(8 6)');
SELECT 'bbox.hidden.east.disjoint.state',array_agg(right_face ORDER BY edge_id),
  bool_and(ST_Equals(mbr,ST_MakeEnvelope(2,2,10,10)))
FROM hidden_east.edge_data CROSS JOIN hidden_east.face
WHERE left_face=3 AND face_id=1;
SELECT 'bbox.hidden.east.disjoint.after',count(*) FROM topology.ValidateTopology('hidden_east');
ROLLBACK TO hidden_east_mbr;

UPDATE hidden_east.face SET mbr=ST_MakeEnvelope(2,2,3,10) WHERE face_id=1;
UPDATE hidden_east.edge_data SET right_face=0 WHERE left_face=3;
SELECT 'bbox.hidden.east.shrunk',count(*) FILTER (WHERE action='update')
FROM topology.RepairTopology('hidden_east',bbox=>'POINT(8 6)');
SELECT 'bbox.hidden.east.shrunk.state',array_agg(right_face ORDER BY edge_id),
  bool_and(ST_Equals(mbr,ST_MakeEnvelope(2,2,10,10)))
FROM hidden_east.edge_data CROSS JOIN hidden_east.face
WHERE left_face=3 AND face_id=1;
SELECT 'bbox.hidden.east.shrunk.after',count(*) FROM topology.ValidateTopology('hidden_east');
ROLLBACK TO hidden_east_mbr;

-- This box covers the western witness but misses the eastern edge.
UPDATE hidden_east.face SET mbr=ST_MakeEnvelope(2,2,5,10) WHERE face_id=1;
UPDATE hidden_east.edge_data SET right_face=0 WHERE left_face=3;
SELECT 'bbox.hidden.east.partial',count(*) FILTER (WHERE action='update')
FROM topology.RepairTopology('hidden_east',bbox=>'POINT(8 6)');
SELECT 'bbox.hidden.east.partial.state',array_agg(right_face ORDER BY edge_id),
  bool_and(ST_Equals(mbr,ST_MakeEnvelope(2,2,10,10)))
FROM hidden_east.edge_data CROSS JOIN hidden_east.face
WHERE left_face=3 AND face_id=1;
SELECT 'bbox.hidden.east.partial.after',count(*) FROM topology.ValidateTopology('hidden_east');
ROLLBACK TO hidden_east_mbr;

-- The isolated node is just inside the hole. Its float4 bounding box
-- touches the same point on the east edge.
SELECT NULL FROM topology.TopoGeo_AddPoint('hidden_east','POINT(7.9999999 6)');
UPDATE hidden_east.node SET containing_face=0
WHERE geom='POINT(7.9999999 6)'::geometry;
UPDATE hidden_east.face SET mbr=ST_MakeEnvelope(14,14,15,15) WHERE face_id=1;
UPDATE hidden_east.edge_data SET right_face=0 WHERE left_face=3;
SELECT 'bbox.hidden.east.combined.before',count(*) FILTER (WHERE error='isolated node has wrong containing_face')
FROM topology.ValidateTopology('hidden_east','POINT(8 6)');
SELECT 'bbox.hidden.east.combined',count(*) FILTER (WHERE action='update')
FROM topology.RepairTopology('hidden_east',bbox=>'POINT(8 6)');
SELECT 'bbox.hidden.east.combined.state',array_agg(right_face ORDER BY edge_id),
  (SELECT containing_face FROM hidden_east.node WHERE geom='POINT(7.9999999 6)'::geometry),
  bool_and(ST_Equals(mbr,ST_MakeEnvelope(2,2,10,10)))
FROM hidden_east.edge_data CROSS JOIN hidden_east.face
WHERE left_face=3 AND face_id=1;
SELECT 'bbox.hidden.east.combined.after',count(*) FROM topology.ValidateTopology('hidden_east');
ROLLBACK;

-- F1 incorrectly owns two disjoint shells. The bbox hits only its first shell.
BEGIN;
SELECT NULL FROM topology.CreateTopology('two_shells');
SELECT NULL FROM topology.TopoGeo_AddLineString('two_shells',
  'LINESTRING(0 0,4 0,4 4,0 4,0 0)');
SELECT NULL FROM topology.TopoGeo_AddLineString('two_shells',
  'LINESTRING(10 0,14 0,14 4,10 4,10 0)');
UPDATE two_shells.edge_data SET left_face = 1 WHERE left_face = 2;
UPDATE two_shells.face SET mbr = ST_MakeEnvelope(0,0,14,4) WHERE face_id = 1;
DELETE FROM two_shells.face WHERE face_id = 2;
SELECT 'bbox.shells.before', error
FROM topology.ValidateTopology('two_shells') WHERE error = 'face has multiple shells';
SAVEPOINT split_shells;
SELECT 'bbox.shells.repair', count(*)
FROM topology.RepairTopology('two_shells', bbox => 'POINT(0 0)')
WHERE phase = 'faces' AND action = 'create';
SELECT 'bbox.shells.after', count(*) FROM topology.ValidateTopology('two_shells');
SELECT 'bbox.shells.labels', count(DISTINCT left_face), bool_and(left_face > 0 AND right_face = 0)
FROM two_shells.edge_data;
ROLLBACK TO split_shells;
ROLLBACK;

-- F2 has a vertex pinch at (0,5) and a separate hole bounding F4.
-- Repair the hole edge's broken link while keeping its valid face labels.
BEGIN;
SELECT NULL FROM topology.CreateTopology('pinched');
SELECT NULL FROM topology.TopoGeo_AddLineString('pinched',
  'LINESTRING(-10 -10,20 -10,20 20,-10 20,-10 -10)');
SELECT NULL FROM topology.TopoGeo_AddLineString('pinched',
  'LINESTRING(0 0,10 0,10 10,0 10,0 0)');
SELECT NULL FROM topology.TopoGeo_AddLineString('pinched',
  'LINESTRING(0 5,3 4,3 6,0 5)');
SELECT NULL FROM topology.TopoGeo_AddLineString('pinched',
  'LINESTRING(6 6,8 6,8 8,6 8,6 6)');
CREATE TABLE pinched.parcels(id int);
SELECT topology.AddTopoGeometryColumn('pinched','pinched','parcels','geom','POLYGON')
  AS pinched_layer \gset
INSERT INTO pinched.parcels VALUES
  (1, topology.CreateTopoGeom('pinched',3,:pinched_layer,'{{1,3}}'));
SELECT 'pinched.before', count(*) FROM topology.ValidateTopology('pinched');
SELECT topology.ST_GetFaceGeometry('pinched',1) AS enclosing_shape,
  topology.ST_GetFaceGeometry('pinched',2) AS pinched_shape \gset
UPDATE pinched.edge_data SET next_left_edge = -next_left_edge WHERE left_face = 4;
SAVEPOINT unreferenced;
SELECT 'pinched.unreferenced', count(*) FILTER (WHERE phase = 'edges' AND action = 'update')
FROM topology.RepairTopology('pinched');
SELECT 'pinched.unreferenced.after', count(*) FROM topology.ValidateTopology('pinched');
SELECT 'pinched.unreferenced.faces', ST_Equals(topology.ST_GetFaceGeometry('pinched',2), :'pinched_shape'),
  ST_Equals(geom::geometry, :'enclosing_shape') FROM pinched.parcels WHERE id = 1;
ROLLBACK TO unreferenced;
INSERT INTO pinched.parcels VALUES
  (2, topology.CreateTopoGeom('pinched',3,:pinched_layer,'{{2,3}}'));
SAVEPOINT referenced;
SELECT 'pinched.referenced', count(*) FILTER (WHERE phase = 'edges' AND action = 'update')
FROM topology.RepairTopology('pinched');
SELECT 'pinched.referenced.after', count(*) FROM topology.ValidateTopology('pinched');
SELECT 'pinched.referenced.faces', id, ST_Equals(geom::geometry,
  CASE id WHEN 1 THEN :'enclosing_shape'::geometry ELSE :'pinched_shape'::geometry END)
FROM pinched.parcels ORDER BY id;
ROLLBACK TO referenced;
ROLLBACK;

-- F3's hole side belongs to the innermost enclosing shell F2, not F1.
BEGIN;
SELECT NULL FROM topology.CreateTopology('nested_hole');
SELECT NULL FROM topology.TopoGeo_AddLineString('nested_hole',
  'LINESTRING(0 0,12 0,12 12,0 12,0 0)');
SELECT NULL FROM topology.TopoGeo_AddLineString('nested_hole',
  'LINESTRING(2 2,10 2,10 10,2 10,2 2)');
SELECT NULL FROM topology.TopoGeo_AddLineString('nested_hole',
  'LINESTRING(4 4,8 4,8 8,4 8,4 4)');
UPDATE nested_hole.edge_data SET right_face = 1 WHERE left_face = 3;
SELECT 'nested.hole.before', EXISTS (SELECT FROM topology.ValidateTopology('nested_hole')
  WHERE error = 'hole not in advertised face');
SELECT 'nested.hole.repair', count(*)
FROM topology.RepairTopology('nested_hole', bbox => 'POINT(4 4)')
WHERE phase = 'edges' AND action = 'update';
SELECT 'nested.hole.sides', left_face, right_face FROM nested_hole.edge_data ORDER BY edge_id;
SELECT 'nested.hole.after', count(*) FROM topology.ValidateTopology('nested_hole');
ROLLBACK;

-- The envelope of a link-only edit must not include another broken star.
BEGIN;
SELECT NULL FROM topology.CreateTopology('local_repair');
SELECT NULL FROM topology.TopoGeo_AddLineString('local_repair','LINESTRING(0 0,100 100)');
SELECT NULL FROM topology.TopoGeo_AddLineString('local_repair','LINESTRING(2 98,3 98)');
UPDATE local_repair.edge_data SET next_right_edge = -edge_id;
SELECT 'local', count(*) FROM topology.RepairTopology('local_repair', bbox => 'POINT(0 0)')
WHERE action = 'update';
SELECT 'local.remaining', error, id1 FROM topology.ValidateTopology('local_repair');
ROLLBACK;

-- A quoted, large-ID topology with Z, a 2D box and shared sequences.
BEGIN;
SELECT NULL FROM topology.CreateTopology('Case Name',4326,0,true,0,true);
SELECT NULL FROM topology.TopoGeo_AddLineString('Case Name','SRID=4326;LINESTRING Z(0 0 3,2 2 3)');
SELECT NULL FROM topology.TopoGeo_AddLineString('Case Name','SRID=4326;LINESTRING Z(0 2 3,0 3 3)');
UPDATE "Case Name".edge_data SET geom='SRID=4326;LINESTRING Z(0 2 3,2 0 3)' WHERE edge_id=2;
UPDATE "Case Name".node SET geom='SRID=4326;POINT Z(2 0 3)' WHERE node_id=4;
SET CONSTRAINTS ALL IMMEDIATE;
SET CONSTRAINTS ALL DEFERRED;
CREATE SEQUENCE "Case Name".shared_ids START 3000000000;
ALTER TABLE "Case Name".node ALTER node_id SET DEFAULT nextval('"Case Name".shared_ids');
ALTER TABLE "Case Name".edge_data ALTER edge_id SET DEFAULT nextval('"Case Name".shared_ids');
DROP SEQUENCE "Case Name".node_node_id_seq, "Case Name".edge_data_edge_id_seq;
INSERT INTO "Case Name".face(face_id) VALUES (-1);
SAVEPOINT invalid;
SELECT count(*) FROM topology.RepairTopology('Case Name');
ROLLBACK TO invalid;
SELECT 'shared.refused', is_called FROM "Case Name".shared_ids;
DELETE FROM "Case Name".face WHERE face_id = -1;
SELECT 'shared', min(new_id), max(new_id) FROM topology.RepairTopology('Case Name',
  bbox => 'SRID=4326;POINT(1 1)') WHERE action = 'create';
SELECT 'shared.after', count(*) FROM topology.ValidateTopology('Case Name');
ROLLBACK;

-- A face split needs a new staging slot, even though the sequence is low.
BEGIN;
SELECT NULL FROM topology.CreateTopology('face_slot', usesLargeIDs => true);
SELECT NULL FROM topology.TopoGeo_AddLineString('face_slot','LINESTRING(0 0,4 0,4 4,0 4,0 0)');
SELECT NULL FROM topology.TopoGeo_AddPoint('face_slot','POINT(4 4)');
INSERT INTO face_slot.edge
SELECT 3, a.node_id, b.node_id, -3, 3, 1, 1, ST_MakeLine(a.geom,b.geom)
FROM face_slot.node a, face_slot.node b
WHERE a.geom = 'POINT(0 0)'::geometry AND b.geom = 'POINT(4 4)'::geometry;
SELECT 'face.slot.plan', count(*) FROM topology.RepairTopology('face_slot', dry_run => true)
WHERE phase = 'faces' AND action = 'create';
INSERT INTO face_slot.face(face_id) VALUES (9223372036854775807);
SELECT 'face.slot.preview', count(*) FILTER (WHERE action = 'refused') > 0
FROM topology.RepairTopology('face_slot', dry_run => true);
SELECT 'face.slot.apply', count(*) FROM topology.RepairTopology('face_slot');
ROLLBACK;

-- A trigger spoils one update. The post-check must roll back every edit.
BEGIN;
SELECT NULL FROM topology.CreateTopology('trig');
SELECT NULL FROM topology.TopoGeo_AddLineString('trig','LINESTRING(0 0,1 1)');
UPDATE trig.node SET containing_face=0;
CREATE FUNCTION pg_temp.sabotage() RETURNS trigger LANGUAGE plpgsql AS
  $$BEGIN IF NEW.node_id = 1 THEN NEW.containing_face := 0; END IF; RETURN NEW; END$$;
CREATE TRIGGER sabotage BEFORE UPDATE ON trig.node FOR EACH ROW EXECUTE PROCEDURE pg_temp.sabotage();
SAVEPOINT damaged;
SELECT count(*) FROM topology.RepairTopology('trig');
ROLLBACK TO damaged;
SELECT 'postcheck.rollback', count(*) FROM trig.node WHERE containing_face=0;
ROLLBACK;

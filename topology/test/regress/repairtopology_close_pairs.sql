\set VERBOSITY sqlstate
set client_min_messages to ERROR;

-- Case 1: near-segment interior vertex breaking face validity at lower precision (#6095)
SELECT NULL FROM topology.CreateTopology('tfix_t1', 0);
CREATE TABLE tfix_t1_poly(id int);
SELECT NULL FROM topology.AddTopoGeometryColumn('tfix_t1', 'public', 'tfix_t1_poly', 'tg', 'POLYGON');
INSERT INTO tfix_t1_poly VALUES (1, topology.toTopoGeom('POLYGON((0 0,10 0,10 10,0 10,0 0))', 'tfix_t1', 1));
SELECT NULL FROM topology.TopoGeo_AddLineString('tfix_t1', 'LINESTRING(0 0, 5 0.001, 10 0)', 0);

SELECT 'c1.before_pairs', count(*) FROM topology.FindVertexSegmentPairsBelowDistance('tfix_t1', 0.01);
-- dry_run preview keeps topology intact
SELECT 'c1.dry', count(*) FILTER (WHERE phase <> 'summary') > 0,
  count(*) FILTER (WHERE action = 'refused')
FROM topology.RepairTopology('tfix_t1', tolerance => 0.01, dry_run => true);
SELECT 'c1.dry_still_pairs', count(*) FROM topology.FindVertexSegmentPairsBelowDistance('tfix_t1', 0.01);
-- Apply repair
SELECT 'c1.fix', count(*) FILTER (WHERE phase <> 'summary') > 0,
  max((detail::jsonb->>'changes')::int) FILTER (WHERE phase = 'summary') > 0
FROM topology.RepairTopology('tfix_t1', tolerance => 0.01);
SELECT 'c1.after_pairs', count(*) FROM topology.FindVertexSegmentPairsBelowDistance('tfix_t1', 0.01);
SELECT 'c1.validate', count(*) FROM topology.ValidateTopology('tfix_t1');
SELECT 'c1.validate_rel', count(*) FROM topology.ValidateTopologyRelation('tfix_t1');
SELECT 'c1.valid_prec', bool_and(ST_IsValid(ST_GeomFromEWKT(ST_AsEWKT(topology.ST_GetFaceGeometry('tfix_t1', face_id), 2))))
FROM tfix_t1.face WHERE face_id > 0;
SELECT 'c1.faces', count(*) FROM tfix_t1.face WHERE face_id > 0;
SELECT 'c1.tg_area', round(ST_Area(tg::geometry)::numeric, 2) FROM tfix_t1_poly;

-- Case 1b: refuse retiring sliver if an exclusive TopoGeometry only references the sliver face
SELECT NULL FROM topology.TopoGeo_AddLineString('tfix_t1', 'LINESTRING(0 10, 5 9.999, 10 10)', 0);
INSERT INTO tfix_t1_poly
SELECT 2, topology.CreateTopoGeom('tfix_t1', 3, 1, topology.TopoElementArray_Agg(ARRAY[face_id, 3]))
FROM tfix_t1.face
WHERE face_id > 0 AND mbr && ST_MakePoint(5, 9.9995) AND ST_YMin(mbr) > 9.99;

SELECT 'c1b.refused_dry', count(*) FILTER (WHERE action = 'refused') > 0
FROM topology.RepairTopology('tfix_t1', tolerance => 0.01, dry_run => true);
BEGIN;
SAVEPOINT sp;
SELECT count(*) FROM topology.RepairTopology('tfix_t1', tolerance => 0.01);
ROLLBACK TO SAVEPOINT sp;
ROLLBACK;

DROP TABLE tfix_t1_poly;
SELECT NULL FROM topology.DropTopology('tfix_t1');

-- Case 2: node near edge interior and V-bend passing within tolerance of a node (#6095)
SELECT NULL FROM topology.CreateTopology('tfix_node', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('tfix_node', 'LINESTRING(0 0, 10 0)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('tfix_node', 'LINESTRING(5 2, 5 0.005)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('tfix_node', 'LINESTRING(20 1, 25 0.005, 30 1)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('tfix_node', 'LINESTRING(25 0, 25 -2)', 0);

SELECT 'c2.before_pairs', count(*) FROM topology.FindVertexSegmentPairsBelowDistance('tfix_node', 0.02);
BEGIN;
SET LOCAL search_path = '';
SELECT 'c2.fix_empty_path', count(*) FILTER (WHERE phase <> 'summary') > 0
FROM topology.RepairTopology('tfix_node', tolerance => 0.02);
COMMIT;
SELECT 'c2.after_pairs', count(*) FROM topology.FindVertexSegmentPairsBelowDistance('tfix_node', 0.02);
SELECT 'c2.validate', count(*) FROM topology.ValidateTopology('tfix_node');

SELECT NULL FROM topology.DropTopology('tfix_node');

-- Case 3: close nodes, short connecting edge, pinched face split, and TopoGeometry preservation
SELECT NULL FROM topology.CreateTopology('tfix_merge', 0);
CREATE TABLE tfix_merge_feat(id int, kind text);
SELECT NULL FROM topology.AddTopoGeometryColumn('tfix_merge', 'public', 'tfix_merge_feat', 'tg_poly', 'POLYGON');
SELECT NULL FROM topology.AddTopoGeometryColumn('tfix_merge', 'public', 'tfix_merge_feat', 'tg_line', 'LINESTRING');
SELECT NULL FROM topology.AddTopoGeometryColumn('tfix_merge', 'public', 'tfix_merge_feat', 'tg_pt', 'POINT');

INSERT INTO tfix_merge_feat(id, kind, tg_poly) VALUES (
  1, 'poly', topology.toTopoGeom('POLYGON((0 0,10 0,10 10,0 10,0 0))', 'tfix_merge', 1)
);
SELECT NULL FROM topology.TopoGeo_AddLineString('tfix_merge', 'LINESTRING(5 0, 5 5)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('tfix_merge', 'LINESTRING(5 10, 5.004 5)', 0);
INSERT INTO tfix_merge_feat(id, kind, tg_line) VALUES (
  2, 'line', topology.toTopoGeom('LINESTRING(5 0, 5 5)', 'tfix_merge', 2)
);
INSERT INTO tfix_merge_feat(id, kind, tg_pt) VALUES (
  3, 'pt_src', topology.toTopoGeom('POINT(5 5)', 'tfix_merge', 3)
);
INSERT INTO tfix_merge_feat(id, kind, tg_pt) VALUES (
  4, 'pt_dst', topology.toTopoGeom('POINT(5.004 5)', 'tfix_merge', 3)
);
INSERT INTO tfix_merge_feat(id, kind, tg_pt) VALUES (
  5, 'pt_both', topology.toTopoGeom('MULTIPOINT((5 5),(5.004 5))', 'tfix_merge', 3)
);
SELECT NULL FROM topology.TopoGeo_AddLineString('tfix_merge', 'LINESTRING(20 0, 25 0, 25.003 0, 30 0)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('tfix_merge', 'LINESTRING(25 0, 25 -4)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('tfix_merge', 'LINESTRING(25.003 0, 25.003 4)', 0);

SELECT 'c3.before_pairs', count(*) FROM topology.FindVertexSegmentPairsBelowDistance('tfix_merge', 0.01);
SELECT 'c3.fix', count(*) FILTER (WHERE phase <> 'summary') > 0
FROM topology.RepairTopology('tfix_merge', tolerance => 0.01);
SELECT 'c3.after_pairs', count(*) FROM topology.FindVertexSegmentPairsBelowDistance('tfix_merge', 0.01);
SELECT 'c3.validate', count(*) FROM topology.ValidateTopology('tfix_merge');
SELECT 'c3.validate_rel', count(*) FROM topology.ValidateTopologyRelation('tfix_merge');
SELECT 'c3.faces', count(*) FROM tfix_merge.face WHERE face_id > 0;
SELECT 'c3.poly_area', ST_Area(tg_poly::geometry) FROM tfix_merge_feat WHERE id = 1;
SELECT 'c3.pt_equal', ST_Equals((SELECT tg_pt::geometry FROM tfix_merge_feat WHERE id = 3),
                                (SELECT tg_pt::geometry FROM tfix_merge_feat WHERE id = 4));
SELECT 'c3.pt_both_npts', ST_NumGeometries(tg_pt::geometry) FROM tfix_merge_feat WHERE id = 5;
SELECT 'c3.line_valid', ST_IsValid(tg_line::geometry) FROM tfix_merge_feat WHERE id = 2;

DROP TABLE tfix_merge_feat;
SELECT NULL FROM topology.DropTopology('tfix_merge');

-- Case 4: shared-node corner vertex, bbox scoping, exact dist==tol untouched, and tolerance => -1
SELECT NULL FROM topology.CreateTopology('tfix_scope', 0, 0.01);
SELECT NULL FROM topology.TopoGeo_AddLineString('tfix_scope', 'LINESTRING(0 0, 10 0)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('tfix_scope', 'LINESTRING(0 0, 0.004 0.001, 10 5)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('tfix_scope', 'LINESTRING(100 100, 110 100)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('tfix_scope', 'LINESTRING(100 101, 105 100.004, 110 101)', 0);
-- Pair at exact distance 0.01 must stay untouched at tolerance 0.01
SELECT NULL FROM topology.TopoGeo_AddLineString('tfix_scope', 'LINESTRING(200 0, 210 0)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('tfix_scope', 'LINESTRING(205 0.01, 205 5)', 0);

SELECT 'c4.fix_bbox', count(*) FILTER (WHERE phase <> 'summary') > 0
FROM topology.RepairTopology(
  'tfix_scope',
  tolerance => 0.01,
  bbox => 'POLYGON((-1 -1,11 -1,11 6,-1 6,-1 -1))'::geometry
);
SELECT 'c4.after_bbox_pairs', count(*)
FROM topology.FindVertexSegmentPairsBelowDistance('tfix_scope', 0.01, false);
SELECT 'c4.fix_prec', count(*) FILTER (WHERE phase <> 'summary') > 0,
  max((detail::jsonb->>'tolerance')::float8) FILTER (WHERE phase = 'summary') = 0.01
FROM topology.RepairTopology('tfix_scope', tolerance => -1);
SELECT 'c4.after_all_pairs', count(*)
FROM topology.FindVertexSegmentPairsBelowDistance('tfix_scope', 0.01, false);
SELECT 'c4.exact_tol_untouched', count(*)
FROM topology.FindVertexSegmentPairsBelowDistance('tfix_scope', 0.011, false);
SELECT 'c4.validate', count(*) FROM topology.ValidateTopology('tfix_scope');

SELECT NULL FROM topology.DropTopology('tfix_scope');

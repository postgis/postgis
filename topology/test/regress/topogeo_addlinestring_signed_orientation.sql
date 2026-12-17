SET client_min_messages TO WARNING;

BEGIN;
SELECT topology.CreateTopology('signed_case', 0, 0) > 0;
SELECT 'ret', e FROM topology.TopoGeo_AddLineString('signed_case', 'LINESTRING(0 0,1 0,0 0,0 1)'::geometry, 0) AS e ORDER BY abs(e);
SELECT 'stored', edge_id, ST_AsText(geom) FROM signed_case.edge_data ORDER BY edge_id;
SELECT 'validation', count(*) FROM topology.ValidateTopology('signed_case');
SELECT 'up', e FROM topology.TopoGeo_AddLineString('signed_case', 'LINESTRING(0 0,0 1)'::geometry, 0) AS e;
SELECT 'down', e FROM topology.TopoGeo_AddLineString('signed_case', 'LINESTRING(0 1,0 0)'::geometry, 0) AS e;
SELECT 'fold', e FROM topology.TopoGeo_AddLineString('signed_case', 'LINESTRING(0 0,1 0,0 0)'::geometry, 0) AS e;
ROLLBACK;

BEGIN;
SELECT topology.CreateTopology('signed_existing_rev', 0, 0) > 0;
SELECT 'init', e FROM topology.TopoGeo_AddLineString('signed_existing_rev', 'LINESTRING(0 1,0 0)'::geometry, 0) AS e;
SELECT 'ret', e FROM topology.TopoGeo_AddLineString('signed_existing_rev', 'LINESTRING(0 0,1 0,0 0,0 1)'::geometry, 0) AS e ORDER BY abs(e);
SELECT 'validation', count(*) FROM topology.ValidateTopology('signed_existing_rev');
ROLLBACK;

BEGIN;
SELECT topology.CreateTopology('signed_pure_fold', 0, 0) > 0;
SELECT 'ret', e FROM topology.TopoGeo_AddLineString('signed_pure_fold', 'LINESTRING(0 0,1 0,0 0)'::geometry, 0) AS e;
SELECT 'stored', edge_id, ST_AsText(geom) FROM signed_pure_fold.edge_data ORDER BY edge_id;
SELECT 'validation', count(*) FROM topology.ValidateTopology('signed_pure_fold');
ROLLBACK;

-- Folded walk over an existing unique tail must preserve the tail direction
-- in TopoGeo_AddLineString, TopoGeo_AddLineStringDetails, and toTopoGeom.
BEGIN;
SELECT topology.CreateTopology('signed_fold_seed', 0, 0) > 0;
CREATE TABLE signed_fold_seed.features (label text);
SELECT topology.AddTopoGeometryColumn('signed_fold_seed', 'signed_fold_seed', 'features', 'tg', 'LINE') AS layer \gset
SELECT 'seed', topology.TopoGeo_AddLineString('signed_fold_seed', 'LINESTRING(1 0,2 0)'::geometry, 0);
SAVEPOINT seeded;
SELECT 'fold_tail', e FROM topology.TopoGeo_AddLineString('signed_fold_seed', 'LINESTRING(1 0,0 0,2 0)'::geometry, 0) AS e ORDER BY abs(e);
SELECT 'fold_valid', count(*) FROM topology.ValidateTopology('signed_fold_seed');
ROLLBACK TO seeded;
SELECT 'fold_details', event, edge, signed_edge
FROM topology.TopoGeo_AddLineStringDetails('signed_fold_seed'::varchar, 'LINESTRING(1 0,0 0,2 0)'::geometry, 0)
WHERE event = 'input' AND edge = 1;
ROLLBACK TO seeded;
INSERT INTO signed_fold_seed.features
VALUES ('fold', topology.toTopoGeom('LINESTRING(1 0,0 0,2 0)'::geometry, 'signed_fold_seed', :layer, 0));
SELECT 'fold_rel', r.element_id FROM signed_fold_seed.relation r WHERE abs(r.element_id) = 1;
SELECT topology.TopoGeo_AddPoint('signed_fold_seed', 'POINT(1.5 0)'::geometry, 0) > 0;
SELECT 'fold_split_rel', r.element_id, ST_AsText(e.geom)
FROM signed_fold_seed.relation r
JOIN signed_fold_seed.edge_data e ON e.edge_id = abs(r.element_id)
WHERE ST_XMin(e.geom) >= 1
ORDER BY e.edge_id;
SELECT 'fold_split_valid', count(*) FROM topology.ValidateTopology('signed_fold_seed');
ROLLBACK;

-- Reusing a very short segment (below squared-distance range) in reverse must
-- report negative signed edge IDs in all APIs and stored relations.
BEGIN;
SELECT topology.CreateTopology('signed_short_rev', 0, 0) > 0;
CREATE TABLE signed_short_rev.features (label text);
SELECT topology.AddTopoGeometryColumn('signed_short_rev', 'signed_short_rev', 'features', 'tg', 'LINE') AS layer \gset
SELECT 'short_seed_h', topology.TopoGeo_AddLineString('signed_short_rev', 'LINESTRING(0 0,1e-160 0)'::geometry, 0);
SELECT 'short_fwd_h', topology.TopoGeo_AddLineString('signed_short_rev', 'LINESTRING(0 0,1e-160 0)'::geometry, 0);
SELECT 'short_rev_h', topology.TopoGeo_AddLineString('signed_short_rev', 'LINESTRING(1e-160 0,0 0)'::geometry, 0);
SELECT 'short_det_h', event, edge, signed_edge
FROM topology.TopoGeo_AddLineStringDetails('signed_short_rev'::varchar, 'LINESTRING(1e-160 0,0 0)'::geometry, 0);
INSERT INTO signed_short_rev.features
VALUES ('tiny_h', topology.toTopoGeom('LINESTRING(1e-160 0,0 0)'::geometry, 'signed_short_rev', :layer, 0));
SELECT 'short_rel_h', r.element_id FROM signed_short_rev.relation r ORDER BY abs(r.element_id);

SELECT 'short_seed_v', topology.TopoGeo_AddLineString('signed_short_rev', 'LINESTRING(1 0,1 1e-300)'::geometry, 0);
SELECT 'short_rev_v', topology.TopoGeo_AddLineString('signed_short_rev', 'LINESTRING(1 1e-300,1 0)'::geometry, 0);
SELECT 'short_det_v', event, edge, signed_edge
FROM topology.TopoGeo_AddLineStringDetails('signed_short_rev'::varchar, 'LINESTRING(1 1e-300,1 0)'::geometry, 0);
INSERT INTO signed_short_rev.features
VALUES ('tiny_v', topology.toTopoGeom('LINESTRING(1 1e-300,1 0)'::geometry, 'signed_short_rev', :layer, 0));
SELECT 'short_rel_v', r.element_id FROM signed_short_rev.relation r WHERE abs(r.element_id) = 2;
SELECT 'short_valid', count(*) FROM topology.ValidateTopology('signed_short_rev');
ROLLBACK;

-- Sub-tolerance backward hook collapsed before noding must not flip an
-- unchanged downstream seed edge or the leading edge orientation.
BEGIN;
SELECT topology.CreateTopology('signed_tol_hook', 0, 0) > 0;
SELECT 'hook_seed', topology.TopoGeo_AddLineString('signed_tol_hook', 'LINESTRING(10 0,20 0)'::geometry, 0);
SAVEPOINT hook_seeded;
SELECT 'hook_details', event, edge, signed_edge
FROM topology.TopoGeo_AddLineStringDetails('signed_tol_hook'::varchar, 'LINESTRING(0 0,2 1,2 0,1 0,1 -1,10 0,20 0)'::geometry, 3)
ORDER BY abs(signed_edge);
SELECT 'hook_edge', edge_id, ST_AsText(geom) FROM signed_tol_hook.edge_data ORDER BY edge_id;
SELECT 'hook_valid', count(*) FROM topology.ValidateTopology('signed_tol_hook');
ROLLBACK TO hook_seeded;
SELECT 'hook_id', e FROM topology.TopoGeo_AddLineString('signed_tol_hook', 'LINESTRING(0 0,2 1,2 0,1 0,1 -1,10 0,20 0)'::geometry, 3) AS e ORDER BY abs(e);
ROLLBACK;

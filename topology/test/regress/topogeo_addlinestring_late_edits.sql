-- Endpoint repairs, late vertex decimation, and re-noding must preserve
-- valid, fully noded topology linework, complete returned/TopoGeometry
-- results, and original component orientation.
SET client_min_messages TO WARNING;

-- 1a. Audit item 1: late tolerance decimation creating a crossing with an
-- earlier component. Returned IDs must cover all stored edges.
BEGIN;
SELECT topology.CreateTopology('late_cleanup') > 0;
CREATE TEMP TABLE r_late_cleanup ON COMMIT DROP AS
SELECT topology.TopoGeo_AddLineString(
  'late_cleanup',
  'LINESTRING(0.7 5,-10 0,1 0,1 10,-1 10,1 -10)'::geometry,
  1) AS id;
SELECT 'late_cleanup|valid|' || (SELECT count(*) = 0
  FROM topology.ValidateTopology('late_cleanup'))
  || '|all_exist|' || (SELECT NOT EXISTS (
    SELECT 1 FROM r_late_cleanup r
    WHERE NOT EXISTS (
      SELECT 1 FROM late_cleanup.edge_data e WHERE e.edge_id = abs(r.id))))
  || '|returned_covers_stored|' || (SELECT ST_Equals(
    (SELECT ST_UnaryUnion(ST_Collect(geom)) FROM late_cleanup.edge_data),
    (SELECT ST_UnaryUnion(ST_Collect(e.geom))
     FROM late_cleanup.edge_data e
     JOIN r_late_cleanup r ON abs(r.id) = e.edge_id)))
  || '|edges_7|' || (SELECT count(*) = 7 FROM late_cleanup.edge_data)
  || '|hausdorff|' || (SELECT ST_HausdorffDistance(
    ST_UnaryUnion(ST_Collect(geom)),
    ST_Node('LINESTRING(0.7 5,-10 0,1 0,1 10,-1 10,1 -10)'::geometry)) <= 1
    FROM late_cleanup.edge_data);
ROLLBACK;

-- 1a-details. TopoGeo_AddLineStringDetails must report all input edges
-- covering the stored linework with no spurious pre-existing split rows.
BEGIN;
SELECT topology.CreateTopology('late_cleanup_details') > 0;
CREATE TEMP TABLE d_late_cleanup ON COMMIT DROP AS
SELECT * FROM topology.TopoGeo_AddLineStringDetails(
  'late_cleanup_details',
  'LINESTRING(0.7 5,-10 0,1 0,1 10,-1 10,1 -10)'::geometry,
  1);
SELECT 'late_cleanup_details|valid|' || (SELECT count(*) = 0
  FROM topology.ValidateTopology('late_cleanup_details'))
  || '|no_splits|' || (SELECT count(*) = 0 FROM d_late_cleanup WHERE event = 'split')
  || '|details_covers_stored|' || (SELECT ST_Equals(
    (SELECT ST_UnaryUnion(ST_Collect(geom)) FROM late_cleanup_details.edge_data),
    (SELECT ST_UnaryUnion(ST_Collect(e.geom))
     FROM late_cleanup_details.edge_data e
     JOIN d_late_cleanup d ON d.event = 'input' AND d.edge = e.edge_id)));
ROLLBACK;

-- 1b. toTopoGeom on the same input must have complete relation rows and tg::geometry.
BEGIN;
SELECT topology.CreateTopology('late_topogeom') > 0;
CREATE TABLE late_topogeom.feat (id int);
SELECT topology.AddTopoGeometryColumn('late_topogeom', 'late_topogeom', 'feat', 'tg', 'LINE') > 0;
INSERT INTO late_topogeom.feat (id, tg)
VALUES (1, topology.toTopoGeom(
  'LINESTRING(0.7 5,-10 0,1 0,1 10,-1 10,1 -10)'::geometry,
  'late_topogeom', 1, 1));
SELECT 'late_topogeom|valid|' || (SELECT count(*) = 0
  FROM topology.ValidateTopology('late_topogeom'))
  || '|tg_covers_stored|' || (SELECT ST_Equals(
    (SELECT tg::geometry FROM late_topogeom.feat WHERE id = 1),
    (SELECT ST_UnaryUnion(ST_Collect(geom)) FROM late_topogeom.edge_data)))
  || '|rel_eq_edges|' || (
    (SELECT count(*) FROM late_topogeom.relation) =
    (SELECT count(*) FROM late_topogeom.edge_data));
ROLLBACK;

-- 1a-tol0. Exact ST_Equals and returned_covers_stored at tolerance 0.
BEGIN;
SELECT topology.CreateTopology('late_cleanup_tol0') > 0;
CREATE TEMP TABLE r_late_tol0 ON COMMIT DROP AS
SELECT topology.TopoGeo_AddLineString(
  'late_cleanup_tol0',
  'LINESTRING(0.7 5,-10 0,1 0,1 10,-1 10,1 -10)'::geometry,
  0) AS id;
SELECT 'late_cleanup_tol0|valid|' || (SELECT count(*) = 0
  FROM topology.ValidateTopology('late_cleanup_tol0'))
  || '|returned_covers_stored|' || (SELECT ST_Equals(
    (SELECT ST_UnaryUnion(ST_Collect(geom)) FROM late_cleanup_tol0.edge_data),
    (SELECT ST_UnaryUnion(ST_Collect(e.geom))
     FROM late_cleanup_tol0.edge_data e
     JOIN r_late_tol0 r ON abs(r.id) = e.edge_id)))
  || '|linework|' || (SELECT ST_Equals(
    ST_UnaryUnion(ST_Collect(geom)),
    ST_Node('LINESTRING(0.7 5,-10 0,1 0,1 10,-1 10,1 -10)'::geometry))
    FROM late_cleanup_tol0.edge_data);
ROLLBACK;

-- 1a-rev. Reversed input and alternate component order (decimated component
-- processed before a crossing component).
BEGIN;
SELECT topology.CreateTopology('late_cleanup_rev') > 0;
CREATE TEMP TABLE r_late_rev ON COMMIT DROP AS
SELECT topology.TopoGeo_AddLineString(
  'late_cleanup_rev',
  'LINESTRING(1 -10,-1 10,1 10,1 0,-10 0,0.7 5)'::geometry,
  1) AS id;
SELECT 'late_cleanup_rev|valid|' || (SELECT count(*) = 0
  FROM topology.ValidateTopology('late_cleanup_rev'))
  || '|returned_covers_stored|' || (SELECT ST_Equals(
    (SELECT ST_UnaryUnion(ST_Collect(geom)) FROM late_cleanup_rev.edge_data),
    (SELECT ST_UnaryUnion(ST_Collect(e.geom))
     FROM late_cleanup_rev.edge_data e
     JOIN r_late_rev r ON abs(r.id) = e.edge_id)))
  || '|edges_7|' || (SELECT count(*) = 7 FROM late_cleanup_rev.edge_data)
  || '|hausdorff|' || (SELECT ST_HausdorffDistance(
    ST_UnaryUnion(ST_Collect(geom)),
    ST_Node('LINESTRING(1 -10,-1 10,1 10,1 0,-10 0,0.7 5)'::geometry)) <= 1
    FROM late_cleanup_rev.edge_data);
ROLLBACK;

-- 1c. Two-line cycle from R-A section 2: separate nearby crossing must not
-- re-snap to adjacent node A and repeat an unchanged state.
BEGIN;
SELECT topology.CreateTopology('pr1320_cycle') > 0;
CREATE TEMP TABLE r_cyc1 ON COMMIT DROP AS
SELECT topology.TopoGeo_AddLineString(
  'pr1320_cycle',
  'LINESTRING(1.66666666666667 -3.333333333333336,3 -4,1.3333333333333197 -3.16666666666666)'::geometry,
  0) AS id;
SELECT 'pr1320_cycle_1|valid|' || (SELECT count(*) = 0
  FROM topology.ValidateTopology('pr1320_cycle'))
  || '|returned_covers_stored|' || (SELECT ST_Equals(
    (SELECT ST_UnaryUnion(ST_Collect(geom)) FROM pr1320_cycle.edge_data),
    (SELECT ST_UnaryUnion(ST_Collect(e.geom))
     FROM pr1320_cycle.edge_data e
     JOIN r_cyc1 r ON abs(r.id) = e.edge_id)));
CREATE TEMP TABLE r_cyc2 ON COMMIT DROP AS
SELECT topology.TopoGeo_AddLineString(
  'pr1320_cycle',
  'LINESTRING(1.66666666666667 -3.333333333333336,3.5 -3.00000000000001,3.3999999999999946 -2.649999999999991)'::geometry,
  0) AS id;
SELECT 'pr1320_cycle_2|valid|' || (SELECT count(*) = 0
  FROM topology.ValidateTopology('pr1320_cycle'))
  || '|all_exist|' || (SELECT count(*) > 0 AND NOT EXISTS (
    SELECT 1 FROM r_cyc2 r
    WHERE NOT EXISTS (
      SELECT 1 FROM pr1320_cycle.edge_data e WHERE e.edge_id = abs(r.id)))
    FROM r_cyc2)
  || '|line2_covered|' || (SELECT
    ST_HausdorffDistance(
      ST_UnaryUnion(ST_Collect(e.geom)),
      'LINESTRING(1.66666666666667 -3.333333333333336,3.5 -3.00000000000001,3.3999999999999946 -2.649999999999991)'::geometry) <= 1e-12
    AND abs(ST_Length(ST_UnaryUnion(ST_Collect(e.geom))) -
      ST_Length('LINESTRING(1.66666666666667 -3.333333333333336,3.5 -3.00000000000001,3.3999999999999946 -2.649999999999991)'::geometry)) <= 1e-12
    FROM pr1320_cycle.edge_data e
    JOIN r_cyc2 r ON abs(r.id) = e.edge_id)
  || '|stored_complete|' || (SELECT
    abs(ST_Length(ST_UnaryUnion(ST_Collect(geom))) - (
      ST_Length('LINESTRING(1.66666666666667 -3.333333333333336,3 -4,1.3333333333333197 -3.16666666666666)'::geometry) +
      ST_Length('LINESTRING(1.66666666666667 -3.333333333333336,3.5 -3.00000000000001,3.3999999999999946 -2.649999999999991)'::geometry))) <= 1e-12
    FROM pr1320_cycle.edge_data);
ROLLBACK;

-- 1d. R-B finding 1: folded open and closed inputs where lwgeom_node returns a
-- single simplified line must load and validate as on master.
BEGIN;
SELECT topology.CreateTopology('rb1_open_fold') > 0;
SELECT count(*) > 0 FROM topology.TopoGeo_AddLineString('rb1_open_fold',
  'LINESTRING(9 0,10 0)'::geometry, 0);
SELECT count(*) > 0 FROM topology.TopoGeo_AddLineString('rb1_open_fold',
  'LINESTRING(20 0,21 0)'::geometry, 0);
CREATE TEMP TABLE r_open_fold ON COMMIT DROP AS
SELECT topology.TopoGeo_AddLineString('rb1_open_fold',
  'LINESTRING(10.000000000000002 -1e-14,19 0,11 0,19.999999999999996 1e-14)'::geometry, 1e-15) AS id;
SELECT 'rb1_open_fold|valid|' || (SELECT count(*) = 0
  FROM topology.ValidateTopology('rb1_open_fold'))
  || '|positive|' || (SELECT count(*) = 1 AND min(id) > 0 FROM r_open_fold)
  || '|linework|' || (SELECT ST_Equals(
    ST_UnaryUnion(ST_Collect(e.geom)),
    'LINESTRING(10 0,20 0)'::geometry)
    FROM rb1_open_fold.edge_data e
    JOIN r_open_fold r ON abs(r.id) = e.edge_id);
ROLLBACK;

BEGIN;
SELECT topology.CreateTopology('rb1_closed_fold') > 0;
CREATE TEMP TABLE r_closed_fold ON COMMIT DROP AS
SELECT topology.TopoGeo_AddLineString('rb1_closed_fold',
  'LINESTRING(2 0,8 0,2 0,10 0,5 10,0 0,2 0)'::geometry, 0) AS id;
SELECT 'rb1_closed_fold|valid|' || (SELECT count(*) = 0
  FROM topology.ValidateTopology('rb1_closed_fold'))
  || '|linework|' || (SELECT ST_Equals(
    ST_UnaryUnion(ST_Collect(e.geom)),
    'LINESTRING(2 0,8 0,10 0,5 10,0 0,2 0)'::geometry)
    FROM rb1_closed_fold.edge_data e
    JOIN r_closed_fold r ON abs(r.id) = e.edge_id);
ROLLBACK;

-- 2. Audit item 2: multi-pass endpoint drift re-split with exact ST_Equals
-- against the endpoint-repaired noded linework.
BEGIN;
SELECT topology.CreateTopology('late_resplit') > 0;
SELECT count(*) > 0 FROM topology.TopoGeo_AddLineString('late_resplit',
  'LINESTRING(10.9 60,11.1 60)'::geometry, 0);
SELECT count(*) > 0 FROM topology.TopoGeo_AddLineString('late_resplit',
  'LINESTRING(9.9 60.5,10.00000000000002 60.5)'::geometry, 0);
SELECT topology.ST_AddIsoNode('late_resplit', 0,
  'POINT(9.500000000000005 60.75)'::geometry) > 0;
SELECT topology.ST_AddIsoNode('late_resplit', 0,
  'POINT(9.500000000000016 60.75)'::geometry) > 0;
SELECT topology.ST_AddIsoEdge('late_resplit', 5, 6,
  'LINESTRING(9.500000000000005 60.75,9.500000000000016 60.75)'::geometry) > 0;
CREATE TEMP TABLE r_resplit ON COMMIT DROP AS
SELECT topology.TopoGeo_AddLineString('late_resplit',
  'LINESTRING(9 61,11 60.0000000000001)'::geometry, 0) AS id;
SELECT 'late_resplit|valid|' || (SELECT count(*) = 0
  FROM topology.ValidateTopology('late_resplit'))
  || '|linework|' || (SELECT ST_Equals(
    ST_UnaryUnion(ST_Collect(geom)),
    ST_UnaryUnion(ST_Collect(ARRAY[
      'LINESTRING(10.9 60,11 60)'::geometry,
      'LINESTRING(11 60,11.1 60)'::geometry,
      'LINESTRING(9.9 60.5,10.00000000000002 60.5)'::geometry,
      'LINESTRING(9.500000000000005 60.75,9.500000000000016 60.75)'::geometry,
      'LINESTRING(9 61,9.500000000000005 60.75)'::geometry,
      'LINESTRING(9.500000000000005 60.75,10.00000000000002 60.5)'::geometry,
      'LINESTRING(10.00000000000002 60.5,11 60)'::geometry])))
    FROM late_resplit.edge_data)
  || '|r_covers_call|' || (SELECT ST_Equals(
    (SELECT ST_UnaryUnion(ST_Collect(e.geom))
     FROM late_resplit.edge_data e
     JOIN r_resplit r ON abs(r.id) = e.edge_id),
    ST_UnaryUnion(ST_Collect(ARRAY[
      'LINESTRING(9 61,9.500000000000005 60.75)'::geometry,
      'LINESTRING(9.500000000000005 60.75,10.00000000000002 60.5)'::geometry,
      'LINESTRING(10.00000000000002 60.5,11 60)'::geometry]))));
ROLLBACK;

-- 3. Audit item 3: endpoint snap introduces a self-intersection in a simple
-- line; all resulting components must be preserved (exact ST_Equals).
BEGIN;
SELECT topology.CreateTopology('late_components') > 0;
SELECT count(*) > 0 FROM topology.TopoGeo_AddLineString('late_components',
  'LINESTRING(90 100,110 100)'::geometry, 0);
SELECT 'late_components|simple|' || ST_IsSimple(
  'LINESTRING(99 101,99 100.00000000000001,101 100.00000000000001,101 102,98 102.5,100 100.00000000000003)'::geometry);
CREATE TEMP TABLE r_comp ON COMMIT DROP AS
SELECT topology.TopoGeo_AddLineString('late_components',
  'LINESTRING(99 101,99 100.00000000000001,101 100.00000000000001,101 102,98 102.5,100 100.00000000000003)'::geometry, 0) AS id;
SELECT 'late_components|valid|' || (SELECT count(*) = 0
  FROM topology.ValidateTopology('late_components'))
  || '|linework|' || (SELECT ST_Equals(
    ST_UnaryUnion(ST_Collect(geom)),
    ST_UnaryUnion(ST_Collect(ARRAY[
      'LINESTRING(90 100,110 100)'::geometry,
      'LINESTRING(99 101,99 100.00000000000001,100 100)'::geometry,
      'LINESTRING(100 100,101 100.00000000000001,101 102,98 102.5,100 100)'::geometry])))
    FROM late_components.edge_data)
  || '|r_covers_call|' || (SELECT ST_Equals(
    (SELECT ST_UnaryUnion(ST_Collect(e.geom))
     FROM late_components.edge_data e
     JOIN r_comp r ON abs(r.id) = e.edge_id),
    ST_UnaryUnion(ST_Collect(ARRAY[
      'LINESTRING(99 101,99 100.00000000000001,100 100)'::geometry,
      'LINESTRING(100 100,101 100.00000000000001,101 102,98 102.5,100 100)'::geometry]))));
ROLLBACK;

-- 4. R1: self-noding pass must keep original component orientation and ring
-- winding (relative signed ID checks without hardcoded sequence numbers).
BEGIN;
SELECT topology.CreateTopology('r1_orient') > 0;
WITH calls AS (
  SELECT
    (SELECT topology.TopoGeo_AddLineString('r1_orient', 'LINESTRING(0 0,5 2,10 0)'::geometry, 0.5)) AS fwd,
    (SELECT topology.TopoGeo_AddLineString('r1_orient', 'LINESTRING(10 0,5 2,0 0)'::geometry, 0.5)) AS rev,
    (SELECT topology.TopoGeo_AddLineString('r1_orient', 'LINESTRING(20 0,30 0,30 10,20 10,20 0)'::geometry, 0.5)) AS ccw,
    (SELECT topology.TopoGeo_AddLineString('r1_orient', 'LINESTRING(20 0,20 10,30 10,30 0,20 0)'::geometry, 0.5)) AS cw,
    (SELECT topology.TopoGeo_AddLineString('r1_orient', 'LINESTRING(40 0,50 0,50 10,40 10,40 0)'::geometry, 0)) AS tol0_ccw,
    (SELECT topology.TopoGeo_AddLineString('r1_orient', 'LINESTRING(40 0,40 10,50 10,50 0,40 0)'::geometry, 0)) AS tol0_cw
)
SELECT 'r1|signs|' || (
  fwd > 0 AND rev = -fwd AND
  ccw > 0 AND cw = -ccw AND
  tol0_ccw > 0 AND tol0_cw = -tol0_ccw
) FROM calls;
SELECT 'r1|valid|' || (SELECT count(*) = 0
  FROM topology.ValidateTopology('r1_orient'))
  || '|linework|' || (SELECT ST_Equals(
    ST_UnaryUnion(ST_Collect(geom)),
    ST_UnaryUnion(ST_Collect(ARRAY[
      'LINESTRING(0 0,5 2,10 0)'::geometry,
      'LINESTRING(20 0,30 0,30 10,20 10,20 0)'::geometry,
      'LINESTRING(40 0,50 0,50 10,40 10,40 0)'::geometry])))
    FROM r1_orient.edge_data);
ROLLBACK;

-- 5. R6: crossing within 1 ULP of an existing endpoint node (exact ST_Equals).
BEGIN;
SELECT topology.CreateTopology('r6_ulp_cross') > 0;
SELECT topology.ST_AddIsoNode('r6_ulp_cross', 0, 'POINT(9 10)'::geometry) > 0;
SELECT topology.ST_AddIsoNode('r6_ulp_cross', 0, 'POINT(11 10.000000000000002)'::geometry) > 0;
SELECT topology.ST_AddIsoEdge('r6_ulp_cross', 1, 2,
  'LINESTRING(9 10,11 10.000000000000002)'::geometry) > 0;
SELECT topology.ST_AddIsoNode('r6_ulp_cross', 0, 'POINT(10 9)'::geometry) > 0;
SELECT topology.ST_AddIsoNode('r6_ulp_cross', 0, 'POINT(10 10)'::geometry) > 0;
SELECT topology.ST_AddIsoEdge('r6_ulp_cross', 3, 4,
  'LINESTRING(10 9,10 10)'::geometry) > 0;
CREATE TEMP TABLE r_r6 ON COMMIT DROP AS
SELECT topology.TopoGeo_AddLineString('r6_ulp_cross',
  'LINESTRING(10 10.01,10 11)'::geometry, 0.05) AS id;
SELECT 'r6_ulp_cross|valid|' || (SELECT count(*) = 0
  FROM topology.ValidateTopology('r6_ulp_cross'))
  || '|linework|' || (SELECT ST_Equals(
    ST_UnaryUnion(ST_Collect(geom)),
    ST_UnaryUnion(ST_Collect(ARRAY[
      'LINESTRING(9 10,10 10)'::geometry,
      'LINESTRING(10 10,11 10.000000000000002)'::geometry,
      'LINESTRING(10 9,10 10)'::geometry,
      'LINESTRING(10 10,10 11)'::geometry])))
    FROM r6_ulp_cross.edge_data)
  || '|r_covers_call|' || (SELECT ST_Equals(
    (SELECT ST_UnaryUnion(ST_Collect(e.geom))
     FROM r6_ulp_cross.edge_data e
     JOIN r_r6 r ON abs(r.id) = e.edge_id),
    'LINESTRING(10 10,10 11)'::geometry));
ROLLBACK;

-- 6. Isolated node lying on the shortcut segment after late decimation (exact ST_Equals).
BEGIN;
SELECT topology.CreateTopology('late_iso_node') > 0;
SELECT topology.TopoGeo_AddPoint('late_iso_node', 'POINT(0.5 5)'::geometry, 0) > 0;
CREATE TEMP TABLE r_iso ON COMMIT DROP AS
SELECT topology.TopoGeo_AddLineString('late_iso_node',
  'LINESTRING(0 0,1 0,1 10)'::geometry, 1) AS id;
SELECT 'late_iso_node|valid|' || (SELECT count(*) = 0
  FROM topology.ValidateTopology('late_iso_node'))
  || '|edges_2|' || (SELECT count(*) = 2 FROM r_iso)
  || '|returned_covers_stored|' || (SELECT ST_Equals(
    (SELECT ST_UnaryUnion(ST_Collect(geom)) FROM late_iso_node.edge_data),
    (SELECT ST_UnaryUnion(ST_Collect(e.geom))
     FROM late_iso_node.edge_data e
     JOIN r_iso r ON abs(r.id) = e.edge_id)))
  || '|linework|' || (SELECT ST_Equals(
    ST_UnaryUnion(ST_Collect(geom)),
    'LINESTRING(0 0,1 10)'::geometry)
    FROM late_iso_node.edge_data);
ROLLBACK;

-- 7. 3DZ late cleanup: returned IDs complete, Z coordinates finite and endpoint Z preserved.
BEGIN;
SELECT topology.CreateTopology('late_cleanup_3dz', 0, 0, true) > 0;
CREATE TEMP TABLE r_3dz ON COMMIT DROP AS
SELECT topology.TopoGeo_AddLineString('late_cleanup_3dz',
  'LINESTRING Z (0.7 5 1,-10 0 2,1 0 3,1 10 4,-1 10 5,1 -10 6)'::geometry, 1) AS id;
SELECT 'late_cleanup_3dz|valid|' || (SELECT count(*) = 0
  FROM topology.ValidateTopology('late_cleanup_3dz'))
  || '|returned_covers_stored|' || (SELECT ST_Equals(
    ST_Force2D((SELECT ST_UnaryUnion(ST_Collect(geom)) FROM late_cleanup_3dz.edge_data)),
    ST_Force2D((SELECT ST_UnaryUnion(ST_Collect(e.geom))
     FROM late_cleanup_3dz.edge_data e
     JOIN r_3dz r ON abs(r.id) = e.edge_id))))
  || '|z_preserved|' || (
    (SELECT bool_and(ST_HasZ(geom) AND ST_ZMin(geom) >= 1 AND ST_ZMax(geom) <= 6)
     FROM late_cleanup_3dz.edge_data)
    AND EXISTS (
      SELECT 1 FROM late_cleanup_3dz.node
      WHERE ST_Equals(geom, 'POINT Z (0.7 5 1)'::geometry) AND ST_Z(geom) = 1)
    AND EXISTS (
      SELECT 1 FROM late_cleanup_3dz.node
      WHERE ST_Equals(geom, 'POINT Z (1 -10 6)'::geometry) AND ST_Z(geom) = 6))
  || '|hausdorff|' || (SELECT ST_HausdorffDistance(
    ST_Force2D(ST_UnaryUnion(ST_Collect(geom))),
    ST_Node('LINESTRING(0.7 5,-10 0,1 0,1 10,-1 10,1 -10)'::geometry)) <= 1
    FROM late_cleanup_3dz.edge_data);
ROLLBACK;

-- 8. max_edges limit enforcement across re-queuing.
BEGIN;
SELECT topology.CreateTopology('late_max_edges') > 0;
SELECT topology.TopoGeo_AddLineString('late_max_edges',
  'LINESTRING(0.7 5,-10 0,1 0,1 10,-1 10,1 -10)'::geometry, 1, 3);
ROLLBACK;

-- 9. R-A section 7 co-snap negative guard: snapping edge 3 past edge 2 must abort cleanly.
BEGIN;
SELECT topology.CreateTopology('pr1320_cosnap') > 0;
SELECT count(*) > 0 FROM (
  SELECT topology.TopoGeo_AddLineString('pr1320_cosnap', g::geometry, 0)
  FROM unnest(ARRAY[
    'LINESTRING(-4 0,4 0)',
    'LINESTRING(-3 2,-1 1,-0.5 0.25,3 2)',
    'LINESTRING(-3 2.25,-0.75 1.125,3 3)'
  ]) g
) s;
CREATE TEMP TABLE cosnap_res (ok boolean) ON COMMIT DROP;
DO $$
DECLARE
  err text := '';
BEGIN
  BEGIN
    PERFORM topology.TopoGeo_AddPoint('pr1320_cosnap', 'POINT(0 0)'::geometry, 1.4);
  EXCEPTION WHEN OTHERS THEN
    err := SQLERRM;
  END;
  INSERT INTO cosnap_res VALUES (err ~ '^[[:alnum:]_]+: snapping edge.*to new node');
END $$;
SELECT 'pr1320_cosnap|err_ok|' || (SELECT ok FROM cosnap_res)
  || '|valid|' || (SELECT count(*) = 0
  FROM topology.ValidateTopology('pr1320_cosnap'))
  || '|edges_3|' || (SELECT count(*) = 3 FROM pr1320_cosnap.edge_data);
ROLLBACK;

-- 10. S2: 0-new-edge collapse during endpoint snap must not consume max_edges.
BEGIN;
SELECT topology.CreateTopology('s2_zero_new_edges') > 0;
SELECT topology.ST_AddIsoNode('s2_zero_new_edges', 0, 'POINT(9 10)'::geometry) > 0;
SELECT topology.ST_AddIsoNode('s2_zero_new_edges', 0, 'POINT(10 10)'::geometry) > 0;
SELECT topology.ST_AddIsoNode('s2_zero_new_edges', 0, 'POINT(11 10.000000000000002)'::geometry) > 0;
SELECT topology.ST_AddIsoNode('s2_zero_new_edges', 0, 'POINT(10 9)'::geometry) > 0;
SELECT topology.ST_AddEdgeModFace('s2_zero_new_edges', 1, 2, 'LINESTRING(9 10,10 10)'::geometry) > 0;
SELECT topology.ST_AddEdgeModFace('s2_zero_new_edges', 1, 3, 'LINESTRING(9 10,11 10.000000000000002)'::geometry) > 0;
SELECT topology.ST_AddEdgeModFace('s2_zero_new_edges', 4, 2, 'LINESTRING(10 9,10 10)'::geometry) > 0;
CREATE TEMP TABLE r_s2 ON COMMIT DROP AS
SELECT topology.TopoGeo_AddLineString('s2_zero_new_edges', 'LINESTRING(10 10.01,10 11)'::geometry, 0.05, 1) AS id;
SELECT 's2_zero_new_edges|valid|' || (SELECT count(*) = 0
  FROM topology.ValidateTopology('s2_zero_new_edges'))
  || '|edges_4|' || (SELECT count(*) = 4 FROM s2_zero_new_edges.edge_data)
  || '|r_covers_call|' || (SELECT ST_Equals(
    (SELECT ST_UnaryUnion(ST_Collect(e.geom))
     FROM s2_zero_new_edges.edge_data e
     JOIN r_s2 r ON abs(r.id) = e.edge_id),
    'LINESTRING(10 10,10 11)'::geometry));
ROLLBACK;

-- 11. S5 (R-B 4a): _lwt_AddLineNoFace late snap must not create faces or delete pivot face -1.
BEGIN;
SELECT topology.CreateTopology('rb4a_noface') > 0;
INSERT INTO rb4a_noface.face(face_id) VALUES (-1) RETURNING face_id = -1;
SELECT count(*) = 1 FROM (SELECT topology._topogeo_addlinestringnoface('rb4a_noface',
  'LINESTRING(-4 0, -4 -5, 1 -5, 6 -5, 6 0, 6 5, -4 5, -4 0)'::geometry, 0)) s;
SELECT count(*) = 1 FROM (SELECT topology._topogeo_addlinestringnoface('rb4a_noface',
  'LINESTRING(1 -5, 1 0)'::geometry, 0)) s;
SELECT count(*) = 1 FROM (SELECT topology._topogeo_addlinestringnoface('rb4a_noface',
  'LINESTRING(-4 0, 1 1e-15, 6 0)'::geometry, 0)) s;
SELECT count(*) = 1 FROM (SELECT topology._topogeo_addlinestringnoface('rb4a_noface',
  'LINESTRING(1 0, 1 1)'::geometry, 0)) s;
SELECT 'rb4a_noface_late_snap|faces|' || array_to_string(array_agg(face_id ORDER BY face_id), ',')
  FROM rb4a_noface.face;
SELECT 'rb4a_noface_late_snap|noface_edges|' || bool_and(left_face = -1 AND right_face = -1)
  FROM rb4a_noface.edge_data;
ROLLBACK;

-- 12. S5 (R-B 4b): isolated node with lw_segment_side == 0 hit after snap must split cleanly.
BEGIN;
SELECT topology.CreateTopology('rb4b_collinear_iso') > 0;
SELECT topology.ST_AddIsoNode('rb4b_collinear_iso', 0, 'POINT(4.1 0.7)'::geometry) > 0;
SELECT topology.ST_AddIsoNode('rb4b_collinear_iso', 0, 'POINT(0.1 0.2)'::geometry) > 0;
CREATE TEMP TABLE r_rb4b ON COMMIT DROP AS
SELECT topology.TopoGeo_AddLineString('rb4b_collinear_iso',
  'LINESTRING(0.05 0.2000000000000004, 0.15 0.2000000000000004, 0.15 0.15, 0.1 0.15, 0.1 0.2000000000000004, 20.1 2.7)'::geometry, 0) AS id;
SELECT 'rb4b_collinear_iso|valid|' || (SELECT count(*) = 0
  FROM topology.ValidateTopology('rb4b_collinear_iso'))
  || '|edges_4|' || (SELECT count(*) = 4 FROM rb4b_collinear_iso.edge_data)
  || '|iso_degree_2|' || (SELECT count(*) = 2
    FROM rb4b_collinear_iso.edge_data e
    JOIN rb4b_collinear_iso.node n ON n.node_id IN (e.start_node, e.end_node)
    WHERE ST_Equals(n.geom, 'POINT(4.1 0.7)'::geometry))
  || '|returned_ok|' || (SELECT count(*) = 4 FROM r_rb4b);
ROLLBACK;

-- 13. S6: contact near an existing interior vertex must snap to that vertex (no 1e-16 stub loop).
BEGIN;
SELECT topology.CreateTopology('s6_interior_vertex_cross') > 0;
SELECT count(*) > 0 FROM (SELECT topology.TopoGeo_AddLineString('s6_interior_vertex_cross',
  'LINESTRING(-4 -0.5,1.5 1,3.5 2.5,-1 -2.5,-1.5 4,-3 4)'::geometry, 0)) s;
CREATE TEMP TABLE r_s6_ivc ON COMMIT DROP AS
SELECT topology.TopoGeo_AddLineString('s6_interior_vertex_cross',
  'LINESTRING(1 0,-3 3.5,-3.5 0,-1.5 -0.5,3.5 2,1.5 -2.5,0 3.5,3 2.5,3.5 1)'::geometry, 0) AS id;
SELECT 's6_interior_vertex_cross|valid|' || (SELECT count(*) = 0
  FROM topology.ValidateTopology('s6_interior_vertex_cross'))
  || '|all_exist|' || (SELECT count(*) > 0 AND NOT EXISTS (
    SELECT 1 FROM r_s6_ivc r
    WHERE NOT EXISTS (
      SELECT 1 FROM s6_interior_vertex_cross.edge_data e WHERE e.edge_id = abs(r.id)))
    FROM r_s6_ivc)
  || '|linework|' || (SELECT
    ST_HausdorffDistance(
      ST_UnaryUnion(ST_Collect(geom)),
      ST_Node(ST_Collect(
        'LINESTRING(-4 -0.5,1.5 1,3.5 2.5,-1 -2.5,-1.5 4,-3 4)'::geometry,
        'LINESTRING(1 0,-3 3.5,-3.5 0,-1.5 -0.5,3.5 2,1.5 -2.5,0 3.5,3 2.5,3.5 1)'::geometry))) <= 1e-12
    AND abs(ST_Length(ST_UnaryUnion(ST_Collect(geom))) -
      ST_Length(ST_Node(ST_Collect(
        'LINESTRING(-4 -0.5,1.5 1,3.5 2.5,-1 -2.5,-1.5 4,-3 4)'::geometry,
        'LINESTRING(1 0,-3 3.5,-3.5 0,-1.5 -0.5,3.5 2,1.5 -2.5,0 3.5,3 2.5,3.5 1)'::geometry)))) <= 1e-12
    FROM s6_interior_vertex_cross.edge_data);
ROLLBACK;

-- 14. S6: post-snap linework crossing a qbox edge originally beyond tol must re-node cleanly.
BEGIN;
SELECT topology.CreateTopology('s6_post_snap_nearby', 0, 1) > 0;
SELECT count(*) > 0 FROM (SELECT topology.TopoGeo_AddLineString('s6_post_snap_nearby',
  'LINESTRING(3.99999999999999 2,-2.5 1,2.99999999999999 1,-1.50000000000002 -2.5,-3.00000000000002 -3,-4 -2,3.99999999999999 1.5,-0.5 2,-1.50000000000002 -4,-2 -3.5)'::geometry, 1)) s;
SELECT count(*) > 0 FROM (SELECT topology.TopoGeo_AddLineString('s6_post_snap_nearby',
  'LINESTRING(3 1.49999999999999,2.5 -1.00000000000002,-1.5 -2.99999999999998,-1 2.99999999999998,1 -1.00000000000001)'::geometry, 1)) s;
SELECT count(*) > 0 FROM (SELECT topology.TopoGeo_AddLineString('s6_post_snap_nearby',
  'LINESTRING(-2e-14 0.5,-2.49999999999998 -0.5,1.49999999999999 -0.5,3.50000000000001 -2,0.49999999999998 0.5,-3.5 3,1 -0.5,2.00000000000001 1,-2.99999999999999 -2,3.49999999999999 0.5,-2.50000000000002 0,-3.49999999999999 -1)'::geometry, 1)) s;
CREATE TEMP TABLE r_s6_psn ON COMMIT DROP AS
SELECT topology.TopoGeo_AddLineString('s6_post_snap_nearby',
  'LINESTRING(0 4.00000000000001,2 -2,-2.5 2e-14,-4 -4.00000000000002,0.5 -1.50000000000001,2.5 3.50000000000001,-0.5 -2.99999999999999)'::geometry, 1) AS id;
SELECT 's6_post_snap_nearby|valid|' || (SELECT count(*) = 0
  FROM topology.ValidateTopology('s6_post_snap_nearby'))
  || '|all_exist|' || (SELECT count(*) > 0 AND NOT EXISTS (
    SELECT 1 FROM r_s6_psn r
    WHERE NOT EXISTS (
      SELECT 1 FROM s6_post_snap_nearby.edge_data e WHERE e.edge_id = abs(r.id)))
    FROM r_s6_psn);
ROLLBACK;

-- 15. S6: snapExistingEdges=false must preserve scan-order stability for equidistant snap edges.
BEGIN;
SELECT topology.CreateTopology('s6_snap_order_simple', 0, 1) > 0;
SELECT count(*) > 0 FROM (SELECT topology.TopoGeo_AddLineString('s6_snap_order_simple',
  'LINESTRING(2.50000000000002 -0.5,-3.99999999999998 2.5,-1 0.5,2.49999999999999 2.5,1.00000000000001 -3.5,0.50000000000002 -2.5,-1.5 -0.5,-1.00000000000002 -3.5)'::geometry, 1)) s;
SELECT count(*) > 0 FROM (SELECT topology.TopoGeo_AddLineString('s6_snap_order_simple',
  'LINESTRING(-4 2.5,1 -2.00000000000001,-2.5 -2,-2.5 -2.49999999999999,3.5 -1.50000000000002,3.5 3.5,-4 3.49999999999999)'::geometry, 1)) s;
SELECT count(*) > 0 FROM (SELECT topology.TopoGeo_AddLineString('s6_snap_order_simple',
  'LINESTRING(2.50000000000001 4,2.00000000000002 -2.5,1.99999999999998 -3,-0.50000000000001 -1,-2.50000000000002 -0.5,-0.49999999999999 -1,-1.50000000000001 2.5,4 2,2.49999999999999 2.5,2.99999999999998 -4)'::geometry, 1)) s;
CREATE TEMP TABLE r_s6_sos ON COMMIT DROP AS
SELECT topology.TopoGeo_AddLineString('s6_snap_order_simple',
  'LINESTRING(-4 3.49999999999998,1.5 -1e-14,0.5 0.50000000000002)'::geometry, 1) AS id;
SELECT 's6_snap_order_simple|valid|' || (SELECT count(*) = 0
  FROM topology.ValidateTopology('s6_snap_order_simple'))
  || '|all_exist|' || (SELECT count(*) > 0 AND NOT EXISTS (
    SELECT 1 FROM r_s6_sos r
    WHERE NOT EXISTS (
      SELECT 1 FROM s6_snap_order_simple.edge_data e WHERE e.edge_id = abs(r.id)))
    FROM r_s6_sos);
ROLLBACK;

\set VERBOSITY terse
set client_min_messages to ERROR;
set search_path to public,pg_catalog;

\i :top_builddir/topology/test/load_topology.sql

SELECT 'unexpected_city_data_invalidities', * FROM topology.ValidateTopology('city_data');

-- Error calls

SELECT 'e1', topology.RecomputeEdgeLinking('non-existent'::text);
SELECT 'e2', topology.RecomputeEdgeLinking(NULL::text);

BEGIN ISOLATION LEVEL REPEATABLE READ;
SELECT 'e3', topology.RecomputeEdgeLinking('city_data');
ROLLBACK;

-- Full repair

BEGIN;
UPDATE city_data.edge_data SET next_left_edge = -next_left_edge where edge_id in (9,10,20);
UPDATE city_data.edge_data SET next_right_edge = -next_right_edge where edge_id = 19;
UPDATE city_data.edge_data
SET
  next_left_edge = -next_left_edge,
  next_right_edge = -next_right_edge
where edge_id in (3,25);

SELECT '#4942.full.before', count(*)
FROM topology.ValidateTopology('city_data')
WHERE error LIKE 'invalid next_%';
SELECT '#4942.full.updated', topology.RecomputeEdgeLinking('city_data');
SELECT '#4942.full.idempotent', topology.RecomputeEdgeLinking('city_data');
SELECT '#4942.full.after', * FROM topology.ValidateTopology('city_data')
UNION
SELECT '#4942.full.after', '---', null, null
ORDER BY 1,2,3,4;
ROLLBACK;

-- A wrong containing_face must not hide either link of an incident edge.
BEGIN;
UPDATE city_data.node SET containing_face = 1 WHERE node_id IN (21, 22);
UPDATE city_data.edge_data
SET next_left_edge = -next_left_edge, next_right_edge = -next_right_edge
WHERE edge_id = 25;
-- The early return on link errors must leave caller tables alone.
CREATE TEMP TABLE hole_check (id int);
CREATE TEMP TABLE shell_check (id int);
SELECT '#5865.before', * FROM topology.ValidateTopology('city_data')
WHERE error LIKE 'invalid next_%'
ORDER BY 2, 3, 4;
DROP TABLE pg_temp.hole_check, pg_temp.shell_check;
SELECT '#5865.updated', topology.RecomputeEdgeLinking('city_data');
SELECT '#5865.after', next_left_edge, next_right_edge
FROM city_data.edge_data WHERE edge_id = 25;
SELECT '#5865.remaining', * FROM topology.ValidateTopology('city_data')
ORDER BY 2, 3, 4;
ROLLBACK;

-- Repair also refreshes the absolute next-edge cache columns both with and
-- without the edge_data_sync_links trigger.

BEGIN;
SELECT '#4942.trigger.exists', count(*)
FROM pg_catalog.pg_trigger t
JOIN pg_catalog.pg_class c ON c.oid = t.tgrelid
JOIN pg_catalog.pg_namespace n ON n.oid = c.relnamespace
WHERE n.nspname = 'city_data'
  AND c.relname = 'edge_data'
  AND t.tgname = 'edge_data_sync_links';

ALTER TABLE city_data.edge_data DISABLE TRIGGER edge_data_sync_links;
SET CONSTRAINTS ALL IMMEDIATE;
UPDATE city_data.edge_data
SET abs_next_left_edge = CASE WHEN abs(next_left_edge) = 1 THEN 2 ELSE 1 END
WHERE edge_id = 9;
UPDATE city_data.edge_data
SET abs_next_right_edge = CASE WHEN abs(next_right_edge) = 1 THEN 2 ELSE 1 END
WHERE edge_id = 19;
ALTER TABLE city_data.edge_data ENABLE TRIGGER edge_data_sync_links;
SET CONSTRAINTS ALL DEFERRED;

SELECT
  '#4942.abs.before',
  edge_id,
  abs_next_left_edge = abs(next_left_edge),
  abs_next_right_edge = abs(next_right_edge)
FROM city_data.edge_data
WHERE edge_id IN (9, 19)
ORDER BY edge_id;
SELECT '#4942.abs.updated', topology.RecomputeEdgeLinking('city_data');
SELECT
  '#4942.abs.after',
  edge_id,
  abs_next_left_edge = abs(next_left_edge),
  abs_next_right_edge = abs(next_right_edge)
FROM city_data.edge_data
WHERE edge_id IN (9, 19)
ORDER BY edge_id;

DROP TRIGGER edge_data_sync_links ON city_data.edge_data;
UPDATE city_data.edge_data
SET next_left_edge = -next_left_edge,
    abs_next_left_edge = abs_next_left_edge + 1000
WHERE edge_id = 9;
SELECT '#4942.notrig.updated', topology.RecomputeEdgeLinking('city_data');
SELECT
  '#4942.notrig.after',
  edge_id,
  abs_next_left_edge = abs(next_left_edge),
  (SELECT count(*) FROM topology.ValidateTopology('city_data')) AS errs
FROM city_data.edge_data
WHERE edge_id = 9;
ROLLBACK;

-- Bbox repair is scoped to nodes intersecting the supplied bbox, including
-- empty, disjoint, and single-endpoint bboxes.

BEGIN;
UPDATE city_data.edge_data SET next_left_edge = -next_left_edge where edge_id in (9,10,20);
UPDATE city_data.edge_data SET next_right_edge = -next_right_edge where edge_id = 19;
UPDATE city_data.edge_data
SET
  next_left_edge = -next_left_edge,
  next_right_edge = -next_right_edge
where edge_id in (3,25);

SELECT '#4942.bbox.empty', topology.RecomputeEdgeLinking('city_data', 'POLYGON EMPTY'::geometry);
SELECT '#4942.bbox.disjoint', topology.RecomputeEdgeLinking('city_data', 'POINT(999999 999999)'::geometry);
SELECT '#4942.bbox.updated', topology.RecomputeEdgeLinking(
  'city_data',
  (SELECT ST_Expand(geom, 0.1) FROM city_data.node WHERE node_id = 14)
);
SELECT '#4942.bbox.remaining', * FROM topology.ValidateTopology('city_data')
UNION
SELECT '#4942.bbox.remaining', '---', null, null
ORDER BY 1,2,3,4;
ROLLBACK;

-- Mismatched bbox SRID raises an exception before touching edge linking;
-- matching SRID repairs the node cleanly.
SELECT NULL FROM topology.CreateTopology('t387_srid', 3857);
SELECT NULL FROM topology.ST_AddIsoNode('t387_srid', 0, ST_SetSRID(ST_Point(1, 1), 3857));
SELECT NULL FROM topology.ST_AddEdgeModFace('t387_srid', 1, 1, ST_SetSRID('LINESTRING(1 1, 2 1, 2 2, 1 1)'::geometry, 3857));
UPDATE t387_srid.edge_data
SET next_left_edge = -next_left_edge,
    next_right_edge = -next_right_edge;
SELECT '#4942.bbox.srid_mismatch.before', edge_id, next_left_edge, next_right_edge FROM t387_srid.edge_data;
SELECT '#4942.bbox.srid_mismatch', topology.RecomputeEdgeLinking('t387_srid', ST_SetSRID(ST_Point(1, 1), 4326));
SELECT '#4942.bbox.srid_mismatch.after_err', edge_id, next_left_edge, next_right_edge FROM t387_srid.edge_data;
SELECT '#4942.bbox.srid_match.updated', topology.RecomputeEdgeLinking('t387_srid', ST_SetSRID(ST_Point(1, 1), 3857));
SELECT '#4942.bbox.srid_match.after', count(*) FROM topology.ValidateTopology('t387_srid');
SELECT NULL FROM topology.DropTopology('t387_srid');

-- Single-endpoint bbox updates only the incident end of an edge.
BEGIN;
UPDATE city_data.edge_data
SET next_left_edge = -next_left_edge,
    next_right_edge = -next_right_edge
WHERE edge_id = 9;
SELECT '#4942.single_end.before',
  next_left_edge, next_right_edge
FROM city_data.edge_data WHERE edge_id = 9;
SELECT '#4942.single_end.updated', topology.RecomputeEdgeLinking(
  'city_data',
  (SELECT ST_Expand(n.geom, 0.1)
   FROM city_data.node n
   JOIN city_data.edge_data e ON e.start_node = n.node_id
   WHERE e.edge_id = 9)
);
SELECT '#4942.single_end.after',
  next_left_edge, next_right_edge
FROM city_data.edge_data WHERE edge_id = 9;
ROLLBACK;

-- Restricted search_path = '', prepared statements, and shadow protection.

BEGIN;
UPDATE city_data.edge_data SET next_left_edge = -next_left_edge WHERE edge_id IN (9, 10);
CREATE SCHEMA sec_shadow_387;
CREATE FUNCTION sec_shadow_387.abs(bigint) RETURNS bigint
LANGUAGE plpgsql AS $$
BEGIN
  RAISE EXCEPTION 'shadow abs called';
END $$;
CREATE FUNCTION sec_shadow_387.format(text, VARIADIC anyarray) RETURNS text
LANGUAGE plpgsql AS $$
BEGIN
  RAISE EXCEPTION 'shadow format called';
END $$;

PREPARE rel_call(text, geometry) AS
  SELECT '#4942.shadow_sp.prep', topology.RecomputeEdgeLinking($1, $2);

SET LOCAL search_path = '';
SELECT '#4942.empty_sp.null_bbox', topology.RecomputeEdgeLinking('city_data');
SELECT '#4942.empty_sp.untyped_null', topology.RecomputeEdgeLinking('city_data', NULL);
SELECT '#4942.empty_sp.name_arg', topology.RecomputeEdgeLinking('city_data'::name);
SELECT '#4942.empty_sp.idempotent', topology.RecomputeEdgeLinking(
  'city_data',
  (SELECT public.ST_Expand(geom, 0.1) FROM city_data.node WHERE node_id = 14)
);

SET LOCAL search_path = sec_shadow_387, public, pg_catalog;
UPDATE city_data.edge_data SET next_right_edge = -next_right_edge WHERE edge_id = 19;
EXECUTE rel_call('city_data', NULL);
SET LOCAL search_path = public, pg_catalog;
SELECT '#4942.shadow_sp.val', count(*) FROM topology.ValidateTopology('city_data');

DEALLOCATE rel_call;
ROLLBACK;

-- Isolated nodes, self-loops, closed rings (CW and CCW), special identifier
-- quoting, parallel edges, 3D vertical / zero-length end segments, and 1e308.

-- 1) Topology with quoted mixed-case name, isolated nodes, CW/CCW self-loops,
--    and closed ring with a hole.
SELECT NULL FROM topology.CreateTopology('Topo "387" Test');
SELECT NULL FROM topology.ST_AddIsoNode('Topo "387" Test', 0, 'POINT(50 50)');
SELECT '#4942.iso_only', topology.RecomputeEdgeLinking('Topo "387" Test');

-- Isolated CCW 1-edge closed loop (face 1)
SELECT NULL FROM topology.ST_AddIsoNode('Topo "387" Test', 0, 'POINT(0 0)');
SELECT NULL FROM topology.ST_AddEdgeModFace('Topo "387" Test', 2, 2, 'LINESTRING(0 0, 10 0, 10 10, 0 10, 0 0)');
-- CW self-loop attached to an incoming edge at node 4
SELECT NULL FROM topology.ST_AddIsoNode('Topo "387" Test', 0, 'POINT(20 0)');
SELECT NULL FROM topology.ST_AddIsoNode('Topo "387" Test', 0, 'POINT(25 0)');
SELECT NULL FROM topology.ST_AddEdgeModFace('Topo "387" Test', 3, 4, 'LINESTRING(20 0, 25 0)');
SELECT NULL FROM topology.ST_AddEdgeModFace('Topo "387" Test', 4, 4, 'LINESTRING(25 0, 25 5, 30 5, 30 0, 25 0)');
-- 2-edge closed ring (face 3)
SELECT NULL FROM topology.ST_AddIsoNode('Topo "387" Test', 0, 'POINT(40 0)');
SELECT NULL FROM topology.ST_AddIsoNode('Topo "387" Test', 0, 'POINT(45 0)');
SELECT NULL FROM topology.ST_AddEdgeModFace('Topo "387" Test', 5, 6, 'LINESTRING(40 0, 42.5 -2, 45 0)');
SELECT NULL FROM topology.ST_AddEdgeModFace('Topo "387" Test', 6, 5, 'LINESTRING(45 0, 42.5 2, 40 0)');
-- Isolated node inside face 1
SELECT NULL FROM topology.ST_AddIsoNode('Topo "387" Test', 1, 'POINT(5 5)');

UPDATE "Topo ""387"" Test".edge_data
SET next_left_edge = CASE WHEN edge_id = 1 THEN -edge_id ELSE edge_id END,
    next_right_edge = CASE WHEN edge_id = 1 THEN edge_id ELSE -edge_id END;

SELECT '#4942.loops.before', count(*) > 0 FROM topology.ValidateTopology('Topo "387" Test');
SELECT '#4942.loops.updated', topology.RecomputeEdgeLinking('Topo "387" Test');
SELECT '#4942.loops.after', count(*) FROM topology.ValidateTopology('Topo "387" Test');
SELECT NULL FROM topology.DropTopology('Topo "387" Test');

-- 2) 3D vertical first/last segments and repeated-XY zero-length end segments
--    (ST_Azimuth returns NULL here; _SortEdgeEnds handles them accurately).
SELECT NULL FROM topology.CreateTopology('t387_3d', 0, 0, true);
SELECT NULL FROM topology.ST_AddIsoNode('t387_3d', 0, 'POINT Z (0 0 0)');
SELECT NULL FROM topology.ST_AddIsoNode('t387_3d', 0, 'POINT Z (0 1 0)');
SELECT NULL FROM topology.ST_AddIsoNode('t387_3d', 0, 'POINT Z (1 0 0)');
SELECT NULL FROM topology.ST_AddIsoNode('t387_3d', 0, 'POINT Z (0 -1 0)');
SELECT NULL FROM topology.ST_AddIsoNode('t387_3d', 0, 'POINT Z (-1 0 0)');
SELECT NULL FROM topology.ST_AddEdgeModFace('t387_3d', 1, 2, 'LINESTRING Z (0 0 0, 0 1 0)');
SELECT NULL FROM topology.ST_AddEdgeModFace('t387_3d', 1, 3, 'LINESTRING Z (0 0 0, 0 0 5, 0 0 9, 1 0 0)');
SELECT NULL FROM topology.ST_AddEdgeModFace('t387_3d', 1, 4, 'LINESTRING Z (0 0 0, 0 -1 0)');
SELECT NULL FROM topology.ST_AddEdgeModFace('t387_3d', 5, 1, 'LINESTRING Z (-1 0 0, 0 0 7, 0 0 0)');

UPDATE t387_3d.edge_data
SET next_left_edge = edge_id,
    next_right_edge = -edge_id;
SELECT '#4942.3d.before', count(*) > 0 FROM topology.ValidateTopology('t387_3d');
SELECT '#4942.3d.updated', topology.RecomputeEdgeLinking('t387_3d');
SELECT '#4942.3d.after', count(*) FROM topology.ValidateTopology('t387_3d');
SELECT NULL FROM topology.DropTopology('t387_3d');

-- 3) Nearly parallel edges + 2D repeated-endpoint zero-length end segments +
--    extreme 1e308 coordinates where ST_Azimuth rounds/overflows.
SELECT NULL FROM topology.CreateTopology('t387_par');
SELECT NULL FROM topology.ST_AddIsoNode('t387_par', 0, 'POINT(0 0)');
SELECT NULL FROM topology.ST_AddIsoNode('t387_par', 0, 'POINT(1 1e-16)');
SELECT NULL FROM topology.ST_AddIsoNode('t387_par', 0, 'POINT(1 3e-16)');
SELECT NULL FROM topology.ST_AddIsoNode('t387_par', 0, 'POINT(0 -1)');
SELECT NULL FROM topology.ST_AddIsoNode('t387_par', 0, 'POINT(-1 0)');
SELECT NULL FROM topology.ST_AddEdgeModFace('t387_par', 1, 2, 'LINESTRING(0 0, 1 1e-16)');
SELECT NULL FROM topology.ST_AddEdgeModFace('t387_par', 1, 3, 'LINESTRING(0 0, 1 3e-16)');
SELECT NULL FROM topology.ST_AddEdgeModFace('t387_par', 1, 4, 'LINESTRING(0 0, 0 -1)');
SELECT NULL FROM topology.ST_AddEdgeModFace('t387_par', 1, 5, 'LINESTRING(0 0, 0 0, -1 0, -1 0)');

UPDATE t387_par.edge_data
SET next_right_edge = edge_id;
SELECT '#4942.par.before', count(*) > 0 FROM topology.ValidateTopology('t387_par');
SELECT '#4942.par.updated', topology.RecomputeEdgeLinking('t387_par');
SELECT '#4942.par.after', count(*) FROM topology.ValidateTopology('t387_par');
SELECT NULL FROM topology.DropTopology('t387_par');

SELECT NULL FROM topology.CreateTopology('t387_1e308');
SELECT NULL FROM topology.ST_AddIsoNode('t387_1e308', 0, 'POINT(-1e308 0)');
SELECT NULL FROM topology.ST_AddIsoNode('t387_1e308', 0, 'POINT(1e308 1e307)');
SELECT NULL FROM topology.ST_AddIsoNode('t387_1e308', 0, 'POINT(1e308 -1e307)');
SELECT NULL FROM topology.ST_AddIsoNode('t387_1e308', 0, 'POINT(-1e308 -1e308)');
SELECT NULL FROM topology.ST_AddEdgeModFace('t387_1e308', 1, 2, 'LINESTRING(-1e308 0, 1e308 1e307)');
SELECT NULL FROM topology.ST_AddEdgeModFace('t387_1e308', 1, 3, 'LINESTRING(-1e308 0, 1e308 -1e307)');
SELECT NULL FROM topology.ST_AddEdgeModFace('t387_1e308', 1, 4, 'LINESTRING(-1e308 0, -1e308 -1e308)');

UPDATE t387_1e308.edge_data
SET next_right_edge = edge_id;
SELECT '#4942.1e308.before', count(*) > 0 FROM topology._ValidateTopologyEdgeLinking('t387_1e308');
SELECT '#4942.1e308.updated', topology.RecomputeEdgeLinking('t387_1e308');
SELECT '#4942.1e308.after', count(*) FROM topology._ValidateTopologyEdgeLinking('t387_1e308');
SELECT NULL FROM topology.DropTopology('t387_1e308');

SELECT NULL FROM topology.DropTopology('city_data');

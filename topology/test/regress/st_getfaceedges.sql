set client_min_messages to ERROR;

SELECT pg_get_function_result('topology.ST_GetFaceEdges(varchar, bigint)'::regprocedure);

SELECT topology.CreateTopology('tt') > 0;

SELECT topology.ST_GetFaceEdges(null, null);
SELECT topology.ST_GetFaceEdges('tt', null);
SELECT topology.ST_GetFaceEdges(null, 1);
SELECT topology.ST_GetFaceEdges('', 1);
SELECT topology.ST_GetFaceEdges('NonExistent', 1);

SELECT 'E'||topology.AddEdge('tt', 'LINESTRING(2 2, 2  8)');        -- 1
SELECT 'E'||topology.AddEdge('tt', 'LINESTRING(2  8,  8  8)');      -- 2
SELECT 'E'||topology.AddEdge('tt', 'LINESTRING(8  8,  8 2, 2 2)');  -- 3
SELECT 'E'||topology.AddEdge('tt', 'LINESTRING(0 0, 0 10, 10 10)'); -- 4
SELECT 'E'||topology.AddEdge('tt', 'LINESTRING(0 0, 10 0)');        -- 5
SELECT 'E'||topology.AddEdge('tt', 'LINESTRING(10 10, 10 5)');      -- 6
SELECT 'E'||topology.AddEdge('tt', 'LINESTRING(10 0, 10 5)');       -- 7

SELECT 'F' ||
  topology.AddFace('tt',
    'POLYGON((0 0, 10 0, 10 10, 0 10, 0 0),(2 2, 2 8, 8 8, 8 2, 2 2))');
SELECT 'F' ||
  topology.AddFace('tt',
    'POLYGON((2 2, 2 8, 8 8, 8 2, 2 2))');

SELECT 'F1', (topology.ST_GetFaceEdges('tt', 1)).*;
SELECT 'F2', (topology.ST_GetFaceEdges('tt', 2)).*;

SELECT 'F0', (topology.ST_GetFaceEdges('tt', 0)).*;

BEGIN;
SET LOCAL search_path = public;
SELECT 'col_access|F2', sequence, edge
	FROM topology.ST_GetFaceEdges('tt', 2) ORDER BY sequence;
COMMIT;

SELECT topology.DropTopology('tt');

-- See https://trac.osgeo.org/postgis/ticket/3265
SELECT topology.CreateTopology('tt') > 0;
SELECT '#3265.1', 'E'||topology.TopoGeo_addLinestring('tt',
  'LINESTRING(150 150, 180 150, 180 180)');
SELECT '#3265.2', 'E'||topology.TopoGeo_addLinestring('tt',
  'LINESTRING(150 150, 180 180)');
SELECT '#3265.3', 'E'||topology.TopoGeo_addLinestring('tt',
  'LINESTRING(178 170, 178 161, 170 161, 178 170)');
SELECT '#3265.4', 0, ST_GetFaceEdges('tt', 0);
SELECT '#3265.5', 1, ST_GetFaceEdges('tt', 1);
SELECT '#3265.6', 2, ST_GetFaceEdges('tt', 2);
SELECT NULL FROM topology.DropTopology('tt');

-- See https://trac.osgeo.org/postgis/ticket/5951
SELECT NULL FROM topology.CreateTopology('t5951');
SELECT NULL FROM topology.TopoGeo_addLinestring('t5951', 'LINESTRING(0 0, 10 0)');
SELECT NULL FROM topology.TopoGeo_addLinestring('t5951', 'LINESTRING(0 0, 5 5)');
SELECT NULL FROM topology.TopoGeo_addLinestring('t5951', 'LINESTRING(5 5, 10 0)');
SELECT NULL FROM topology.TopoGeo_addLinestring('t5951', 'LINESTRING(5 5, 10 5)');
SELECT NULL FROM topology.TopoGeo_addLinestring('t5951', 'LINESTRING(10 0, 10 5)');
UPDATE t5951.edge_data SET left_face = 0, right_face = 0 WHERE edge_id = 3;
SELECT '#5951.1', topology.ST_GetFaceEdges('t5951', face_id) FROM t5951.face WHERE face_id > 0;
SELECT NULL FROM topology.DropTopology('t5951');

-- Consecutive duplicate vertices at start, interior, end, and reversed edges
SELECT NULL FROM topology.CreateTopology('t_dup');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_dup', 'LINESTRING(0 0, 10 0)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_dup', 'LINESTRING(10 0, 10 10)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_dup', 'LINESTRING(10 10, 0 10)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_dup', 'LINESTRING(0 0, 0 10)');
SELECT NULL FROM topology.ST_ChangeEdgeGeom('t_dup', 1, 'LINESTRING(0 0, 0 0, 10 0)'::geometry);
SELECT NULL FROM topology.ST_ChangeEdgeGeom('t_dup', 2, 'LINESTRING(10 0, 10 5, 10 5, 10 10)'::geometry);
SELECT NULL FROM topology.ST_ChangeEdgeGeom('t_dup', 3, 'LINESTRING(10 10, 0 10, 0 10)'::geometry);
SELECT NULL FROM topology.ST_ChangeEdgeGeom('t_dup', 4, 'LINESTRING(0 0, 0 0, 0 5, 0 5, 0 10, 0 10)'::geometry);
SELECT 'dup_validate', count(*) = 0 FROM topology.ValidateTopology('t_dup');
SELECT 'dup_f1', (topology.ST_GetFaceEdges('t_dup', 1)).*;
SELECT 'dup_f0', (topology.ST_GetFaceEdges('t_dup', 0)).*;
SELECT 'dup_reconstruct', ST_Equals(
  ST_BuildArea(ST_Collect(CASE WHEN gfe.edge > 0 THEN e.geom ELSE ST_Reverse(e.geom) END)),
  topology.ST_GetFaceGeometry('t_dup', 1)
)
FROM topology.ST_GetFaceEdges('t_dup', 1) gfe
JOIN t_dup.edge e ON e.edge_id = abs(gfe.edge);
SELECT NULL FROM topology.DropTopology('t_dup');

-- Multi-edge shell and multiple holes (hole edge_ids < shell edge_ids) with duplicates
SELECT NULL FROM topology.CreateTopology('t_holes');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_holes', 'LINESTRING(6 6, 8 6, 8 8)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_holes', 'LINESTRING(6 6, 6 8, 8 8)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_holes', 'LINESTRING(2 2, 4 2, 4 4)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_holes', 'LINESTRING(2 2, 2 4, 4 4)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_holes', 'LINESTRING(0 0, 10 0, 10 10)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_holes', 'LINESTRING(0 0, 0 10, 10 10)');
SELECT NULL FROM topology.ST_ChangeEdgeGeom('t_holes', 1, 'LINESTRING(6 6, 6 6, 8 6, 8 8)'::geometry);
SELECT NULL FROM topology.ST_ChangeEdgeGeom('t_holes', 4, 'LINESTRING(2 2, 2 4, 2 4, 4 4, 4 4)'::geometry);
SELECT NULL FROM topology.ST_ChangeEdgeGeom('t_holes', 5, 'LINESTRING(0 0, 10 0, 10 0, 10 10)'::geometry);
SELECT 'holes_validate', count(*) = 0 FROM topology.ValidateTopology('t_holes');
SELECT 'holes_f3', (topology.ST_GetFaceEdges('t_holes', 3)).*;
SELECT 'holes_reconstruct', ST_Equals(
  ST_BuildArea(ST_Collect(CASE WHEN gfe.edge > 0 THEN e.geom ELSE ST_Reverse(e.geom) END)),
  topology.ST_GetFaceGeometry('t_holes', 3)
)
FROM topology.ST_GetFaceEdges('t_holes', 3) gfe
JOIN t_holes.edge e ON e.edge_id = abs(gfe.edge);
SELECT NULL FROM topology.DropTopology('t_holes');

-- Dangling excursions (attached spur + isolated edge inside face walked on both sides)
SELECT NULL FROM topology.CreateTopology('t_dangle');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_dangle', 'LINESTRING(0 0, 10 0, 10 10, 0 10, 0 0)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_dangle', 'LINESTRING(5 0, 5 3)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_dangle', 'LINESTRING(2 5, 4 5)');
SELECT 'dangle_validate', count(*) = 0 FROM topology.ValidateTopology('t_dangle');
SELECT 'dangle_f1', (topology.ST_GetFaceEdges('t_dangle', 1)).*;
SELECT 'dangle_reconstruct', ST_Equals(
  ST_BuildArea(ST_Collect(CASE WHEN gfe.edge > 0 THEN e.geom ELSE ST_Reverse(e.geom) END)),
  topology.ST_GetFaceGeometry('t_dangle', 1)
)
FROM topology.ST_GetFaceEdges('t_dangle', 1) gfe
JOIN t_dangle.edge e ON e.edge_id = abs(gfe.edge);
SELECT NULL FROM topology.DropTopology('t_dangle');

-- 64-bit edge IDs (usesLargeIDs = true)
SELECT NULL FROM topology.CreateTopology('t_large', usesLargeIDs => true);
SELECT NULL FROM setval('t_large.edge_data_edge_id_seq', 5000000000);
SELECT NULL FROM topology.TopoGeo_AddLineString('t_large', 'LINESTRING(0 0, 10 0)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_large', 'LINESTRING(10 0, 10 10)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_large', 'LINESTRING(10 10, 0 10)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_large', 'LINESTRING(0 0, 0 10)');
SELECT NULL FROM topology.ST_ChangeEdgeGeom('t_large', 5000000001, 'LINESTRING(0 0, 0 0, 10 0)'::geometry);
SELECT 'large_validate', count(*) = 0 FROM topology.ValidateTopology('t_large');
SELECT 'large_f1', (topology.ST_GetFaceEdges('t_large', 1)).*;
SELECT 'large_reconstruct', ST_Equals(
  ST_BuildArea(ST_Collect(CASE WHEN gfe.edge > 0 THEN e.geom ELSE ST_Reverse(e.geom) END)),
  topology.ST_GetFaceGeometry('t_large', 1)
)
FROM topology.ST_GetFaceEdges('t_large', 1) gfe
JOIN t_large.edge e ON e.edge_id = abs(gfe.edge);
SELECT NULL FROM topology.DropTopology('t_large');

-- Ring closing on -0 against 0 is still walked by links (dangles kept)
SELECT NULL FROM topology.CreateTopology('t_negzero');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_negzero', 'LINESTRING(0 0, 10 0, 10 10, 0 10, 0 0)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_negzero', 'LINESTRING(5 5, 5 8)');
SELECT NULL FROM topology.TopoGeo_AddLineString('t_negzero', 'LINESTRING(10 5, 7 5)');
SELECT NULL FROM t_negzero.edge e,
  topology.ST_ChangeEdgeGeom('t_negzero', 3, ST_SetPoint(e.geom, ST_NPoints(e.geom) - 1, ST_MakePoint('-0'::float8, 0)))
  WHERE e.edge_id = 3;
SELECT 'negzero_f1', string_agg(edge::text, ',' ORDER BY sequence) FROM topology.ST_GetFaceEdges('t_negzero', 1);
SELECT NULL FROM topology.DropTopology('t_negzero');

set client_min_messages to ERROR;

\i :top_builddir/topology/test/load_topology.sql

SELECT pg_get_function_result('topology.GetNodeEdges(varchar, bigint)'::regprocedure);

SELECT 'N'||node_id, (topology.GetNodeEdges('city_data', node_id)).*
	FROM city_data.node ORDER BY node_id, sequence;

BEGIN;
SET LOCAL search_path = '';
SELECT 'search_path|N1', sequence, edge
	FROM topology.GetNodeEdges('city_data', 1) ORDER BY sequence;
COMMIT;

SELECT 'AZ'||node_id, sequence, edge, round(azimuth::numeric, 6)
	FROM city_data.node
	CROSS JOIN LATERAL topology.GetNodeEdgesWithAzimuth('city_data', node_id)
	WHERE node_id IN (1, 2, 20)
	ORDER BY node_id, sequence;

SELECT 'NULL node' AS case, count(*) AS edges
FROM topology.GetNodeEdgesWithAzimuth('city_data', NULL);

SELECT 'isolated node' AS case, count(*) AS edges
FROM topology.GetNodeEdgesWithAzimuth('city_data', 999999);

BEGIN;
SET LOCAL search_path = '';
SELECT 'empty_sp', sequence, edge, pg_catalog.round(azimuth::numeric, 6)
FROM topology.GetNodeEdgesWithAzimuth('city_data', 1)
ORDER BY sequence;
COMMIT;

PREPARE gne_az_prep(varchar, bigint) AS
SELECT 'prep', sequence, edge, round(azimuth::numeric, 6)
FROM topology.GetNodeEdgesWithAzimuth($1, $2)
ORDER BY sequence;
EXECUTE gne_az_prep('city_data', 20);
DEALLOCATE gne_az_prep;
SELECT topology.DropTopology('city_data');

-- #5722 edge ends with equal rounded azimuths come in the order the
-- edges are linked, by exact direction: going clockwise edges 2, 4, 1
-- and 3 differ by 1e-17 in y only, whatever their ids or storage order
SELECT NULL FROM topology.CreateTopology('ne5722');
SELECT NULL FROM topology.ST_AddIsoNode('ne5722', 0, 'POINT(0 0)');
SELECT NULL FROM topology.ST_AddIsoNode('ne5722', 0, 'POINT(2 1)');
SELECT NULL FROM topology.ST_AddIsoNode('ne5722', 0, 'POINT(2 3)');
SELECT NULL FROM topology.ST_AddIsoNode('ne5722', 0, 'POINT(2 0)');
SELECT NULL FROM topology.ST_AddIsoNode('ne5722', 0, 'POINT(2 2)');
SELECT NULL FROM topology.ST_AddIsoNode('ne5722', 0, 'POINT(0 -1)');
SELECT NULL FROM topology.ST_AddEdgeModFace('ne5722', 1, 2, 'LINESTRING(0 0, 1 1e-17, 2 1)');
SELECT NULL FROM topology.ST_AddEdgeModFace('ne5722', 1, 3, 'LINESTRING(0 0, 1 3e-17, 2 3)');
SELECT NULL FROM topology.ST_AddEdgeModFace('ne5722', 1, 4, 'LINESTRING(0 0, 2 0)');
SELECT NULL FROM topology.ST_AddEdgeModFace('ne5722', 1, 5, 'LINESTRING(0 0, 1 2e-17, 2 2)');
SELECT NULL FROM topology.ST_AddEdgeModFace('ne5722', 1, 6, 'LINESTRING(0 0, 0 -1)');
SELECT '#5722', (topology.GetNodeEdges('ne5722', 1)).*;
SELECT '#5722|links', e.edge_id, e.next_right_edge
  FROM ne5722.edge e WHERE e.start_node = 1 ORDER BY 2;
SELECT NULL FROM topology.DropTopology('ne5722');

-- SRID != 0 topology with an emptied edge geometry
SELECT NULL FROM topology.CreateTopology('t_srid_empty', 4326);
SELECT NULL FROM topology.ST_AddIsoNode('t_srid_empty', 0, 'SRID=4326;POINT(0 0)');
SELECT NULL FROM topology.ST_AddIsoNode('t_srid_empty', 0, 'SRID=4326;POINT(0 1)');
SELECT NULL FROM topology.ST_AddIsoNode('t_srid_empty', 0, 'SRID=4326;POINT(1 0)');
SELECT NULL FROM topology.ST_AddEdgeModFace('t_srid_empty', 1, 2, 'SRID=4326;LINESTRING(0 0, 0 1)');
SELECT NULL FROM topology.ST_AddEdgeModFace('t_srid_empty', 1, 3, 'SRID=4326;LINESTRING(0 0, 1 0)');
UPDATE t_srid_empty.edge_data SET geom = 'SRID=4326;LINESTRING EMPTY' WHERE edge_id = 2;
SELECT 'srid_empty|gne', (topology.GetNodeEdges('t_srid_empty', 1)).*;
SELECT 'srid_empty|val', (topology.ValidateTopology('t_srid_empty')).*;
SELECT topology.DropTopology('t_srid_empty');

-- 3D topology with an emptied edge geometry
SELECT NULL FROM topology.CreateTopology('t_3d_empty', 0, 0, true);
SELECT NULL FROM topology.ST_AddIsoNode('t_3d_empty', 0, 'POINT Z (0 0 0)');
SELECT NULL FROM topology.ST_AddIsoNode('t_3d_empty', 0, 'POINT Z (0 1 0)');
SELECT NULL FROM topology.ST_AddIsoNode('t_3d_empty', 0, 'POINT Z (1 0 0)');
SELECT NULL FROM topology.ST_AddEdgeModFace('t_3d_empty', 1, 2, 'LINESTRING Z (0 0 0, 0 1 0)');
SELECT NULL FROM topology.ST_AddEdgeModFace('t_3d_empty', 1, 3, 'LINESTRING Z (0 0 0, 1 0 0)');
UPDATE t_3d_empty.edge_data SET geom = 'LINESTRING Z EMPTY' WHERE edge_id = 2;
SELECT '3d_empty|gne', (topology.GetNodeEdges('t_3d_empty', 1)).*;
SELECT '3d_empty|az', sequence, edge, round(azimuth::numeric, 6)
  FROM topology.GetNodeEdgesWithAzimuth('t_3d_empty', 1);
SELECT '3d_empty|val', (topology.ValidateTopology('t_3d_empty')).*;
SELECT topology.DropTopology('t_3d_empty');

-- _SortEdgeEnds safety: overflowing, underflowing, Inf, NaN, NULL/empty, negative id, and parallel-safe
SELECT 'sort_overflow', topology._SortEdgeEnds(
  ARRAY[1,2]::bigint[],
  ARRAY[ST_MakeLine(ST_MakePoint(1e308, 0), ST_MakePoint(1.5e308, 1)),
        ST_MakeLine(ST_MakePoint(-1e308, 0), ST_MakePoint(1e308, 2))]);
SELECT 'sort_underflow', topology._SortEdgeEnds(
  ARRAY[1,2]::bigint[],
  ARRAY[ST_MakeLine(ST_MakePoint(1e16, 0), ST_MakePoint(1e16, 1)),
        ST_MakeLine(ST_MakePoint(0, 0), ST_MakePoint(1e-5, 0))]);
SELECT 'sort_inf', topology._SortEdgeEnds(
  ARRAY[1,2]::bigint[],
  ARRAY[ST_MakeLine(ST_MakePoint(0, 0), ST_MakePoint('Infinity'::float8, 1)),
        ST_MakeLine(ST_MakePoint(0, 0), ST_MakePoint('Infinity'::float8, 2))]);
SELECT 'sort_nan', topology._SortEdgeEnds(
  ARRAY[1,2]::bigint[],
  ARRAY[ST_MakeLine(ST_MakePoint(0, 0), ST_MakePoint('NaN'::float8, 1)),
        ST_MakeLine(ST_MakePoint(0, 0), ST_MakePoint(-1, 1))]);
SELECT 'sort_null_empty', topology._SortEdgeEnds(
  ARRAY[1,2,3]::bigint[],
  ARRAY[NULL, 'LINESTRING EMPTY'::geometry, ST_MakeLine(ST_MakePoint(0, 0), ST_MakePoint(0, 1))]);
SELECT 'sort_parallel', proname, proparallel
  FROM pg_proc
  WHERE pronamespace = 'topology'::regnamespace
    AND proname IN ('_sortedgeends', '_checknodeedgelinking')
  ORDER BY proname;
WITH pts AS (
  SELECT (-power(2.0::float8, -537)) AS s_neg, power(2.0::float8, -537) AS s
),
vecs AS (
  SELECT 1::bigint AS id,
         ST_MakeLine(ST_MakePoint(s_neg, s_neg),
                     ST_MakePoint((0.25 + power(2.0::float8, -53)) * s, (1.0 - power(2.0::float8, -53)) * s)) AS g FROM pts
  UNION ALL
  SELECT 2::bigint AS id,
         ST_MakeLine(ST_MakePoint(s_neg, s_neg),
                     ST_MakePoint((0.25 + power(2.0::float8, -52) - power(2.0::float8, -54)) * s, (1.0 + power(2.0::float8, -52)) * s)) AS g FROM pts
  UNION ALL
  SELECT 3::bigint AS id,
         ST_MakeLine(ST_MakePoint(0, 0), ST_MakePoint(6.25 + power(2.0::float8, -50), 10.0)) AS g
)
SELECT 'sort_subnormal',
  topology._SortEdgeEnds(ARRAY[1,2]::bigint[], array_agg(g ORDER BY id) FILTER (WHERE id IN (1,2))),
  topology._SortEdgeEnds(ARRAY[2,3]::bigint[], array_agg(g ORDER BY id) FILTER (WHERE id IN (2,3))),
  topology._SortEdgeEnds(ARRAY[1,3]::bigint[], array_agg(g ORDER BY id) FILTER (WHERE id IN (1,3))),
  topology._SortEdgeEnds(array_agg(id ORDER BY id), array_agg(g ORDER BY id)),
  topology._SortEdgeEnds(array_agg(id ORDER BY id DESC), array_agg(g ORDER BY id DESC))
FROM vecs;

-- 3D topology with vertical first segment (matching XY, differing Z) on outgoing and incoming edges
SELECT NULL FROM topology.CreateTopology('t_3d_vert', 0, 0, true);
SELECT NULL FROM topology.ST_AddIsoNode('t_3d_vert', 0, 'POINT Z (0 0 0)');
SELECT NULL FROM topology.ST_AddIsoNode('t_3d_vert', 0, 'POINT Z (0 1 0)');
SELECT NULL FROM topology.ST_AddIsoNode('t_3d_vert', 0, 'POINT Z (1 0 0)');
SELECT NULL FROM topology.ST_AddIsoNode('t_3d_vert', 0, 'POINT Z (0 -1 0)');
SELECT NULL FROM topology.ST_AddEdgeModFace('t_3d_vert', 1, 2, 'LINESTRING Z (0 0 0, 0 1 0)');
SELECT NULL FROM topology.ST_AddEdgeModFace('t_3d_vert', 1, 3, 'LINESTRING Z (0 0 0, 0 0 1, 1 0 0)');
SELECT NULL FROM topology.ST_AddEdgeModFace('t_3d_vert', 1, 4, 'LINESTRING Z (0 0 0, 0 -1 0)');
SELECT '3d_vert|out|gne', (topology.GetNodeEdges('t_3d_vert', 1)).*;
SELECT '3d_vert|out|az', sequence, edge, round(azimuth::numeric, 6)
  FROM topology.GetNodeEdgesWithAzimuth('t_3d_vert', 1);
SELECT '3d_vert|out|val', (topology.ValidateTopology('t_3d_vert')).*;
SELECT NULL FROM topology.ST_AddIsoNode('t_3d_vert', 0, 'POINT Z (10 0 0)');
SELECT NULL FROM topology.ST_AddIsoNode('t_3d_vert', 0, 'POINT Z (10 1 0)');
SELECT NULL FROM topology.ST_AddIsoNode('t_3d_vert', 0, 'POINT Z (11 0 0)');
SELECT NULL FROM topology.ST_AddIsoNode('t_3d_vert', 0, 'POINT Z (10 -1 0)');
SELECT NULL FROM topology.ST_AddEdgeModFace('t_3d_vert', 5, 6, 'LINESTRING Z (10 0 0, 10 1 0)');
SELECT NULL FROM topology.ST_AddEdgeModFace('t_3d_vert', 7, 5, 'LINESTRING Z (11 0 0, 10 0 1, 10 0 0)');
SELECT NULL FROM topology.ST_AddEdgeModFace('t_3d_vert', 5, 8, 'LINESTRING Z (10 0 0, 10 -1 0)');
SELECT '3d_vert|in|gne', (topology.GetNodeEdges('t_3d_vert', 5)).*;
SELECT '3d_vert|in|az', sequence, edge, round(azimuth::numeric, 6)
  FROM topology.GetNodeEdgesWithAzimuth('t_3d_vert', 5);
SELECT '3d_vert|in|val', (topology.ValidateTopology('t_3d_vert')).*;
SELECT topology.DropTopology('t_3d_vert');

-- Extreme coordinates (~1e308) where ST_Azimuth overflows: GetNodeEdges and ValidateTopology must agree
SELECT NULL FROM topology.CreateTopology('t_1e308');
SELECT NULL FROM topology.ST_AddIsoNode('t_1e308', 0, 'POINT(-1e308 0)');
SELECT NULL FROM topology.ST_AddIsoNode('t_1e308', 0, 'POINT(1e308 1e307)');
SELECT NULL FROM topology.ST_AddIsoNode('t_1e308', 0, 'POINT(1e308 -1e307)');
SELECT NULL FROM topology.ST_AddIsoNode('t_1e308', 0, 'POINT(-1e308 -1e308)');
SELECT NULL FROM topology.ST_AddEdgeModFace('t_1e308', 1, 2, 'LINESTRING(-1e308 0, 1e308 1e307)');
SELECT NULL FROM topology.ST_AddEdgeModFace('t_1e308', 1, 3, 'LINESTRING(-1e308 0, 1e308 -1e307)');
SELECT NULL FROM topology.ST_AddEdgeModFace('t_1e308', 1, 4, 'LINESTRING(-1e308 0, -1e308 -1e308)');
SELECT '1e308|gne', (topology.GetNodeEdges('t_1e308', 1)).*;
SELECT '1e308|az', sequence, edge, round(azimuth::numeric, 6)
  FROM topology.GetNodeEdgesWithAzimuth('t_1e308', 1);
SELECT '1e308|val', (topology._ValidateTopologyEdgeLinking('t_1e308')).*;
SELECT topology.DropTopology('t_1e308');

SELECT NULL FROM topology.CreateTopology('azimuth_z', -1, 0, true);
SELECT NULL FROM topology.TopoGeo_AddLineString(
  'azimuth_z', 'SRID=-1;LINESTRING Z(0 0 1,10 0 2)', 0);
SELECT 'AZ Z', sequence, edge, round(azimuth::numeric, 6)
FROM topology.GetNodeEdgesWithAzimuth('azimuth_z', 1);
SELECT topology.DropTopology('azimuth_z');

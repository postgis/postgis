set client_min_messages to WARNING;

SELECT topology.CreateTopology('schema_topo') > 0;

select topology.AddEdge('schema_topo',ST_GeomFromText('LINESTRING(1 4, 4 7)')) = 1;
select topology.AddEdge('schema_topo',ST_GeomFromText('LINESTRING(4 7, 6 9)')) = 2;
select topology.AddEdge('schema_topo',ST_GeomFromText('LINESTRING(2 2, 4 4)')) = 3;
select topology.AddEdge('schema_topo',ST_GeomFromText('LINESTRING(4 4, 5 5, 6 6)')) = 4;
select topology.AddEdge('schema_topo',ST_GeomFromText('LINESTRING(6 6, 6 9)')) = 5;

-- ask for a Point with tolerance zero
select topology.GetEdgeByPoint('schema_topo',ST_GeomFromText('POINT(5 5)'), 0::float8)::int = 4;

-- ask for a point on an edge
select topology.GetEdgeByPoint('schema_topo',ST_GeomFromText('POINT(5 5)'), 0.1::float8)::int = 4;

-- Ask for a point outside from an edge with a tolerance sufficient to include one edge
select topology.GetEdgeByPoint('schema_topo',ST_GeomFromText('POINT(5 5.5)'), 0.7::float8)::int = 4;

-- Ask for a point where there isn't an edge
select topology.GetEdgeByPoint('schema_topo',ST_GeomFromText('POINT(5 5.5)'), 0::float8) = 0;

-- Failing cases (should all raise exceptions) -------

-- Ask for Point in a Node
select topology.GetEdgeByPoint('schema_topo',ST_GeomFromText('POINT(4 7)'), 1::float8);

-- Ask for a Point with a tolerance too high
select topology.GetEdgeByPoint('schema_topo',ST_GeomFromText('POINT(5 5)'), 2::float8);

SELECT topology.DropTopology('schema_topo');

-- #7: binary tolerance parameter avoids %g rounding errors
SELECT topology.CreateTopology('tol_edge_topo') > 0;
SELECT topology.AddEdge('tol_edge_topo', 'LINESTRING(1.0000003 -1, 1.0000003 1)') = 1;
SELECT topology.GetEdgeByPoint('tol_edge_topo', 'POINT(0 0)', 1.00000049) = 1;
SELECT topology.AddEdge('tol_edge_topo', 'LINESTRING(1.000009 -1, 1.000009 1)') = 2;
SELECT topology.GetEdgeByPoint('tol_edge_topo', 'POINT(0 0)', 1.0000051) = 1;
SELECT topology.DropTopology('tol_edge_topo');

-- #26: 0, 1, and >2 matches on ordinary and large-ID topologies
SELECT topology.CreateTopology('many_edge_topo') > 0;
SELECT topology.AddEdge('many_edge_topo', 'LINESTRING(1 -1, 1 1)') = 1;
SELECT topology.AddEdge('many_edge_topo', 'LINESTRING(2 -1, 2 1)') = 2;
SELECT topology.AddEdge('many_edge_topo', 'LINESTRING(3 -1, 3 1)') = 3;
SELECT topology.GetEdgeByPoint('many_edge_topo', 'POINT(0 0)', 0.5) = 0;
SELECT topology.GetEdgeByPoint('many_edge_topo', 'POINT(0 0)', 1.5) = 1;
SELECT topology.GetEdgeByPoint('many_edge_topo', 'POINT(0 0)', 3.5);
SELECT topology.DropTopology('many_edge_topo');

SELECT topology.CreateTopology('many_edge_large', 0, 0, false, 0, true) > 0;
SELECT setval('many_edge_large.edge_data_edge_id_seq', 3000000000);
SELECT topology.AddEdge('many_edge_large', 'LINESTRING(1 -1, 1 1)') = 3000000001;
SELECT topology.AddEdge('many_edge_large', 'LINESTRING(2 -1, 2 1)') = 3000000002;
SELECT topology.AddEdge('many_edge_large', 'LINESTRING(3 -1, 3 1)') = 3000000003;
SELECT topology.GetEdgeByPoint('many_edge_large', 'POINT(0 0)', 0.5) = 0;
SELECT topology.GetEdgeByPoint('many_edge_large', 'POINT(0 0)', 1.5) = 3000000001;
SELECT topology.GetEdgeByPoint('many_edge_large', 'POINT(0 0)', 3.5);
SELECT topology.DropTopology('many_edge_large');

-- #785: tolerance -1 honors topology precision
SELECT topology.CreateTopology('t785_edge_prec', 0, 0.5) > 0;
SELECT topology.ST_AddIsoNode('t785_edge_prec', 0, 'POINT(1 -1)') = 1;
SELECT topology.ST_AddIsoNode('t785_edge_prec', 0, 'POINT(1 1)') = 2;
SELECT topology.ST_AddIsoEdge('t785_edge_prec', 1, 2, 'LINESTRING(1 -1, 1 1)') = 1;
SELECT topology.GetEdgeByPoint('t785_edge_prec', 'POINT(0.6 0)', -1) = 1;
SELECT topology.GetEdgeByPoint('t785_edge_prec', 'POINT(0.4 0)', -1) = 0;
SELECT topology.GetEdgeByPoint('t785_edge_prec', 'POINT(0.6 0)', 0) = 0;
SELECT topology.GetEdgeByPoint('t785_edge_prec', 'POINT(0.6 0)', -2);
SELECT topology.DropTopology('t785_edge_prec');

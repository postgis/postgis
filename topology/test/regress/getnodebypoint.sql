set client_min_messages to WARNING;

SELECT topology.CreateTopology('schema_topo') > 0;

select topology.AddEdge('schema_topo',ST_GeomFromText('LINESTRING(1 4, 4 7)')) = 1;
select topology.AddEdge('schema_topo',ST_GeomFromText('LINESTRING(4 7, 6 9)')) = 2;
select topology.AddEdge('schema_topo',ST_GeomFromText('LINESTRING(2 2, 4 4)')) = 3;
select topology.AddEdge('schema_topo',ST_GeomFromText('LINESTRING(4 4, 5 5, 6 6)')) = 4;
select topology.AddEdge('schema_topo',ST_GeomFromText('LINESTRING(6 6, 6 9)')) = 5;

-- ask on a Point with tolerance zero
select topology.GetNodeByPoint('schema_topo',ST_GeomFromText('POINT(5 5)'), 0::float8);

-- ask on a Point on a node with tolerance
select topology.GetNodeByPoint('schema_topo',ST_GeomFromText('POINT(4 4)'), 0::float8);

-- Ask for a point outside from an edge with a tolerance sufficient to include one node
select topology.GetNodeByPoint('schema_topo',ST_GeomFromText('POINT(4.1 4)'), 0.3::float8);

-- Ask for a point where there isn't a node
select topology.GetNodeByPoint('schema_topo',ST_GeomFromText('POINT(5 5.5)'), 0::float8) = 0;

-- Failing cases (should all raise exceptions) -------

-- Ask for a Point with a tolerance too high
select topology.GetNodeByPoint('schema_topo',ST_GeomFromText('POINT(4 7)'), 5::float8);

SELECT topology.DropTopology('schema_topo');

-- #7: binary tolerance parameter avoids %g rounding errors
SELECT topology.CreateTopology('tol_node_topo') > 0;
SELECT topology.ST_AddIsoNode('tol_node_topo', 0, 'POINT(1.0000003 0)') = 1;
SELECT topology.GetNodeByPoint('tol_node_topo', 'POINT(0 0)', 1.00000049) = 1;
SELECT topology.ST_AddIsoNode('tol_node_topo', 0, 'POINT(1.000009 0)') = 2;
SELECT topology.GetNodeByPoint('tol_node_topo', 'POINT(0 0)', 1.0000051) = 1;
SELECT topology.DropTopology('tol_node_topo');

-- #7: TopoGeo_AddPoint snapping honors exact tolerance boundary
SELECT topology.CreateTopology('tol_addpt_topo') > 0;
SELECT topology.TopoGeo_AddPoint('tol_addpt_topo', 'POINT(1.0000003 0)', 0) = 1;
SELECT topology.TopoGeo_AddPoint('tol_addpt_topo', 'POINT(0 0)', 1.00000049) = 1;
SELECT topology.TopoGeo_AddPoint('tol_addpt_topo', 'POINT(1.000009 0)', 0) = 2;
SELECT topology.TopoGeo_AddPoint('tol_addpt_topo', 'POINT(0.0000001 0)', 1.0000051) = 1;
SELECT count(*) = 2 FROM tol_addpt_topo.node;
SELECT topology.DropTopology('tol_addpt_topo');

-- #26: 0, 1, and >2 matches on ordinary and large-ID topologies
SELECT topology.CreateTopology('many_node_topo') > 0;
SELECT topology.ST_AddIsoNode('many_node_topo', 0, 'POINT(1 0)') = 1;
SELECT topology.ST_AddIsoNode('many_node_topo', 0, 'POINT(2 0)') = 2;
SELECT topology.ST_AddIsoNode('many_node_topo', 0, 'POINT(3 0)') = 3;
SELECT topology.GetNodeByPoint('many_node_topo', 'POINT(0 0)', 0.5) = 0;
SELECT topology.GetNodeByPoint('many_node_topo', 'POINT(0 0)', 1.5) = 1;
SELECT topology.GetNodeByPoint('many_node_topo', 'POINT(0 0)', 3.5);
SELECT topology.DropTopology('many_node_topo');

SELECT topology.CreateTopology('many_node_large', 0, 0, false, 0, true) > 0;
SELECT setval('many_node_large.node_node_id_seq', 3000000000);
SELECT topology.ST_AddIsoNode('many_node_large', 0, 'POINT(1 0)') = 3000000001;
SELECT topology.ST_AddIsoNode('many_node_large', 0, 'POINT(2 0)') = 3000000002;
SELECT topology.ST_AddIsoNode('many_node_large', 0, 'POINT(3 0)') = 3000000003;
SELECT topology.GetNodeByPoint('many_node_large', 'POINT(0 0)', 0.5) = 0;
SELECT topology.GetNodeByPoint('many_node_large', 'POINT(0 0)', 1.5) = 3000000001;
SELECT topology.GetNodeByPoint('many_node_large', 'POINT(0 0)', 3.5);
SELECT topology.DropTopology('many_node_large');

-- #785: tolerance -1 honors topology precision
SELECT topology.CreateTopology('t785_node_prec', 0, 0.5) > 0;
SELECT topology.ST_AddIsoNode('t785_node_prec', 0, 'POINT(1 0)') = 1;
SELECT topology.GetNodeByPoint('t785_node_prec', 'POINT(0.6 0)', -1) = 1;
SELECT topology.GetNodeByPoint('t785_node_prec', 'POINT(0.4 0)', -1) = 0;
SELECT topology.GetNodeByPoint('t785_node_prec', 'POINT(0.6 0)', 0) = 0;
SELECT topology.GetNodeByPoint('t785_node_prec', 'POINT(0.6 0)', -2);
SELECT topology.DropTopology('t785_node_prec');

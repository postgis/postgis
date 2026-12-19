-- Trac #3787: all edges incident to the XY crossing use its node's Z.
SET client_min_messages TO warning;
DO $$
DECLARE
  topo text;
  horizontal geometry := 'SRID=6707;LINESTRING Z(0 0 0,100 0 0)';
  vertical geometry := 'SRID=6707;LINESTRING Z(50 -50 0.001,50 50 0.001)';
BEGIN
  FOREACH topo IN ARRAY ARRAY['z3787_h', 'z3787_v'] LOOP
    PERFORM topology.CreateTopology(topo, 6707, 0.0145, true);
    IF topo = 'z3787_h' THEN
      PERFORM topology.TopoGeo_AddLineString(topo, horizontal, 0.0145);
      PERFORM topology.TopoGeo_AddLineString(topo, vertical, 0.0145);
    ELSE
      PERFORM topology.TopoGeo_AddLineString(topo, vertical, 0.0145);
      PERFORM topology.TopoGeo_AddLineString(topo, horizontal, 0.0145);
    END IF;
    -- Add another edge ending at the node in XY, with a different Z.
    PERFORM topology.TopoGeo_AddLineString(topo, 'SRID=6707;LINESTRING Z(50 0 0.002,100 50 0.003)', 0.0145);
  END LOOP;
END $$;

SELECT 'z crossing h first', ST_Z(geom) FROM z3787_h.node
WHERE ST_X(geom) = 50 AND ST_Y(geom) = 0;
SELECT 'z crossing v first', ST_Z(geom) FROM z3787_v.node
WHERE ST_X(geom) = 50 AND ST_Y(geom) = 0;
SELECT 'z exterior vertex', ST_Z(geom) FROM z3787_h.node
WHERE ST_X(geom) = 100 AND ST_Y(geom) = 50;

CREATE TEMP VIEW z3787_edges AS
  SELECT 'h' AS dir, e.*, s.geom AS start_geom, n.geom AS end_geom
  FROM z3787_h.edge_data e JOIN z3787_h.node s ON s.node_id = e.start_node
  JOIN z3787_h.node n ON n.node_id = e.end_node
  UNION ALL
  SELECT 'v', e.*, s.geom, n.geom
  FROM z3787_v.edge_data e JOIN z3787_v.node s ON s.node_id = e.start_node
  JOIN z3787_v.node n ON n.node_id = e.end_node;
SELECT 'z endpoint parity', dir, count(*),
       count(*) FILTER (
         WHERE ST_Z(start_geom) IS DISTINCT FROM ST_Z(ST_StartPoint(geom))
            OR ST_Z(end_geom) IS DISTINCT FROM ST_Z(ST_EndPoint(geom))
       )
FROM z3787_edges GROUP BY dir ORDER BY dir;
DROP VIEW z3787_edges;
SELECT 'z topology check', topo, count(v.error)
FROM (VALUES ('z3787_h'), ('z3787_v')) AS cases(topo)
LEFT JOIN LATERAL topology.ValidateTopology(topo) v ON true GROUP BY topo ORDER BY topo;
SELECT topology.DropTopology('z3787_h');
SELECT topology.DropTopology('z3787_v');

-- An exact split follows the edge's interpolated Z for either split API.
SELECT topology.CreateTopology('z3787_split', 0, 0, true) > 0;
SELECT topology.TopoGeo_AddLineString('z3787_split', 'LINESTRING Z(0 0 4,10 0 8)');
SELECT topology.ST_ModEdgeSplit('z3787_split', 1, 'POINT Z(4 0 99)');
SELECT topology.ST_NewEdgesSplit('z3787_split', 2, 'POINT Z(6 0 97)');
SELECT 'exact split interpolation', ST_AsText(geom) FROM z3787_split.node
WHERE ST_X(geom) IN (4, 6) ORDER BY ST_X(geom);
SELECT 'exact split parity', count(*) FROM z3787_split.edge_data e
JOIN z3787_split.node s ON s.node_id = e.start_node
JOIN z3787_split.node n ON n.node_id = e.end_node
WHERE ST_Z(s.geom) IS DISTINCT FROM ST_Z(ST_StartPoint(e.geom))
   OR ST_Z(n.geom) IS DISTINCT FROM ST_Z(ST_EndPoint(e.geom));
SELECT 'exact split valid', count(*) FROM topology.ValidateTopology('z3787_split');
SELECT topology.DropTopology('z3787_split');

-- Large-coordinate endpoint snap within automatic local tolerance preserves
-- existing edge Z on both straight segments and interior vertices (and cosnaps).
SELECT topology.CreateTopology('z3787_local_seg', 0, 0, true) > 0;
SELECT topology.TopoGeo_AddLineString('z3787_local_seg', 'LINESTRING Z(100000000 0 10, 100000010 0.0000001 20)');
SELECT topology.TopoGeo_AddLineString('z3787_local_seg', 'LINESTRING Z(100000005 0 99, 100000005 -5 99)');
SELECT 'local seg z', ST_Z(geom) FROM z3787_local_seg.node WHERE ST_X(geom) = 100000005 AND ST_Y(geom) > -5;
SELECT 'local seg parity', count(*) FROM z3787_local_seg.edge_data e
JOIN z3787_local_seg.node s ON s.node_id = e.start_node
JOIN z3787_local_seg.node n ON n.node_id = e.end_node
WHERE ST_Z(s.geom) IS DISTINCT FROM ST_Z(ST_StartPoint(e.geom))
   OR ST_Z(n.geom) IS DISTINCT FROM ST_Z(ST_EndPoint(e.geom));
SELECT 'local seg valid', count(*) FROM topology.ValidateTopology('z3787_local_seg');
SELECT topology.DropTopology('z3787_local_seg');

SELECT topology.CreateTopology('z3787_local_vtx', 0, 0, true) > 0;
SELECT topology.TopoGeo_AddLineString('z3787_local_vtx', 'LINESTRING Z(100000000 0 10, 100000005 0.00000005 15, 100000010 0 20)');
SELECT topology.TopoGeo_AddLineString('z3787_local_vtx', 'LINESTRING Z(100000000 0.00000008 30, 100000010 0.00000008 40)');
SELECT topology.TopoGeo_AddLineString('z3787_local_vtx', 'LINESTRING Z(100000005 0 99, 100000005 -5 99)');
SELECT 'local vtx z', ST_Z(geom) FROM z3787_local_vtx.node WHERE ST_X(geom) = 100000005 AND ST_Y(geom) > -5;
SELECT 'local vtx parity', count(*) FROM z3787_local_vtx.edge_data e
JOIN z3787_local_vtx.node s ON s.node_id = e.start_node
JOIN z3787_local_vtx.node n ON n.node_id = e.end_node
WHERE ST_Z(s.geom) IS DISTINCT FROM ST_Z(ST_StartPoint(e.geom))
   OR ST_Z(n.geom) IS DISTINCT FROM ST_Z(ST_EndPoint(e.geom));
SELECT 'local vtx valid', count(*) FROM topology.ValidateTopology('z3787_local_vtx');
SELECT topology.DropTopology('z3787_local_vtx');

-- Non-finite Z on a 3D edge crosses cleanly without undefined rational conversion.
SELECT topology.CreateTopology('z3787_nan', 0, 0, true) > 0;
SELECT topology.TopoGeo_AddLineString('z3787_nan', 'LINESTRING Z(0 0 0, 10 0 NaN)');
SELECT topology.TopoGeo_AddLineString('z3787_nan', 'LINESTRING Z(5 -5 10, 5 5 20)');
SELECT 'nan node z', ST_Z(geom) FROM z3787_nan.node WHERE ST_X(geom) = 5 AND ST_Y(geom) = 0;
SELECT 'nan parity', count(*) FROM z3787_nan.edge_data e
JOIN z3787_nan.node s ON s.node_id = e.start_node
JOIN z3787_nan.node n ON n.node_id = e.end_node
WHERE ST_Z(s.geom) IS DISTINCT FROM ST_Z(ST_StartPoint(e.geom))
   OR ST_Z(n.geom) IS DISTINCT FROM ST_Z(ST_EndPoint(e.geom));
SELECT topology.DropTopology('z3787_nan');

SELECT topology.CreateTopology('shp2pgsql_topo_inee', 0) > 0;
CREATE TABLE loadedshp (gid serial PRIMARY KEY);
SELECT topology.AddTopoGeometryColumn('shp2pgsql_topo_inee', 'loadedshp'::regclass, 'the_geom', NULL, 'MULTIPOLYGON');
INSERT INTO loadedshp (the_geom) VALUES (
  topology.toTopoGeom('MULTIPOLYGON(((20 20,20 30,30 30,30 20,20 20)))'::geometry, 'shp2pgsql_topo_inee', 1)
);

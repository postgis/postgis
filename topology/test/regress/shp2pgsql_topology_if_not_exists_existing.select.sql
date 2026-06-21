SET client_min_messages TO WARNING;

SELECT l.feature_column, l.feature_type
FROM topology.layer l
JOIN topology.topology t ON t.id = l.topology_id
WHERE t.name = 'shp2pgsql_topo_inee'
ORDER BY l.layer_id;

SELECT count(*), round(sum(ST_Area(the_geom::geometry))::numeric, 1)
FROM loadedshp;

SELECT count(*) FROM topology.ValidateTopology('shp2pgsql_topo_inee');

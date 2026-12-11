set client_min_messages to WARNING;

\i :regdir/../topology/test/legacy_predicate_setup.sql
\i :top_builddir/topology/test/topo_predicates.sql

-- clean up
SELECT topology.DropTopology('city_data');
DROP SCHEMA features CASCADE;

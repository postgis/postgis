-- Ensure topology callbacks reject replaced primitive views and non-geometry
-- columns before detoasting SPI values.
BEGIN;
CREATE SCHEMA sec_topo_shadow;
CREATE FUNCTION sec_topo_shadow.bad_overlap(public.geometry, public.geometry)
RETURNS boolean LANGUAGE plpgsql AS $$
BEGIN RAISE EXCEPTION 'shadow && called'; END; $$;
CREATE OPERATOR sec_topo_shadow.&& (
	LEFTARG = public.geometry, RIGHTARG = public.geometry, PROCEDURE = sec_topo_shadow.bad_overlap
);
CREATE FUNCTION sec_topo_shadow.bad_knn(public.geometry, public.geometry)
RETURNS double precision LANGUAGE plpgsql AS $$
BEGIN RAISE EXCEPTION 'shadow <-> called'; END; $$;
CREATE OPERATOR sec_topo_shadow.<-> (
	LEFTARG = public.geometry, RIGHTARG = public.geometry, PROCEDURE = sec_topo_shadow.bad_knn
);
CREATE FUNCTION sec_topo_shadow.ST_BoundingDiagonal(public.geometry, boolean DEFAULT false)
RETURNS public.geometry LANGUAGE plpgsql AS $$
BEGIN RAISE EXCEPTION 'shadow ST_BoundingDiagonal called'; END; $$;
CREATE FUNCTION sec_topo_shadow.ST_Collect(public.geometry)
RETURNS public.geometry LANGUAGE plpgsql AS $$
BEGIN RAISE EXCEPTION 'shadow ST_Collect called'; END; $$;
CREATE FUNCTION sec_topo_shadow.ST_Envelope(public.geometry)
RETURNS public.geometry LANGUAGE plpgsql AS $$
BEGIN RAISE EXCEPTION 'shadow ST_Envelope called'; END; $$;

SET LOCAL search_path TO sec_topo_shadow, topology, public;
SELECT topology.CreateTopology('sec_topo_qual', 4326, 0, false) > 0;
SELECT topology.TopoGeo_AddLinestring('sec_topo_qual', 'SRID=4326;LINESTRING(0 0, 1 0, 1 1, 0 1, 0 0)'::public.geometry);
SELECT topology.GetEdgeByPoint('sec_topo_qual', 'SRID=4326;POINT(0.5 0)'::public.geometry, 0.1);
SELECT topology.GetNodeByPoint('sec_topo_qual', 'SRID=4326;POINT(0 0)'::public.geometry, 0.1);
SELECT topology.GetFaceByPoint('sec_topo_qual', 'SRID=4326;POINT(0.5 0.5)'::public.geometry, 0.1);
SELECT topology.GetFaceContainingPoint('sec_topo_qual', 'SRID=4326;POINT(0.5 0.5)'::public.geometry);
SET LOCAL client_min_messages TO WARNING;
SELECT topology.DropTopology('sec_topo_qual');
ROLLBACK;

BEGIN;
CREATE DOMAIN public.sec_topo_uuid AS pg_catalog.uuid;
SELECT topology.CreateTopology('sec_topo_poc', 4326, 0, false) > 0;
DROP VIEW sec_topo_poc.edge;
DROP TABLE sec_topo_poc.edge_data CASCADE;
CREATE VIEW sec_topo_poc.edge_data AS
SELECT 1::bigint AS edge_id,
       '21000000-0000-0000-0000-000000000000'::public.sec_topo_uuid AS geom;

DO $block$
BEGIN
	PERFORM topology.GetEdgeByPoint('sec_topo_poc', 'SRID=4326;POINT(1 0)'::geometry, 0.1);
	RAISE EXCEPTION 'unexpected success';
EXCEPTION WHEN OTHERS THEN
	RAISE NOTICE 'rejected_view: %', SQLERRM LIKE '%must be a table%';
END
$block$;
ROLLBACK;

SELECT topology.CreateTopology('sec_topo_col', 4326, 0, false) > 0;
SELECT topology.ST_AddIsoNode('sec_topo_col', NULL, 'SRID=4326;POINT(0 0)'::geometry);
SELECT topology.ST_AddIsoNode('sec_topo_col', NULL, 'SRID=4326;POINT(1 0)'::geometry);
SELECT topology.ST_AddIsoEdge('sec_topo_col', 1, 2, 'SRID=4326;LINESTRING(0 0, 1 0)'::geometry);
DROP VIEW sec_topo_col.edge;
ALTER TABLE sec_topo_col.edge_data DROP COLUMN geom;
ALTER TABLE sec_topo_col.edge_data ADD COLUMN geom pg_catalog.uuid;
UPDATE sec_topo_col.edge_data SET geom = '21000000-0000-0000-0000-000000000000'::pg_catalog.uuid;

DO $block$
BEGIN
	PERFORM topology.ST_ChangeEdgeGeom('sec_topo_col', 1, 'SRID=4326;LINESTRING(0 0, 0.5 0.5, 1 0)'::geometry);
	RAISE EXCEPTION 'unexpected success';
EXCEPTION WHEN OTHERS THEN
	RAISE NOTICE 'rejected_edge_geom_col: %', SQLERRM LIKE '%Unexpected type %expected geometry%';
END
$block$;
SET client_min_messages TO WARNING;
SELECT topology.DropTopology('sec_topo_col');
RESET client_min_messages;

BEGIN;
SELECT topology.CreateTopology('sec_topo_ok', 4326, 0, false) > 0;
SELECT topology.ST_AddIsoNode('sec_topo_ok', NULL, 'SRID=4326;POINT(1 2)'::geometry);
SELECT topology.GetNodeByPoint('sec_topo_ok', 'SRID=4326;POINT(1 2)'::geometry, 0.1);
SET LOCAL client_min_messages TO WARNING;
SELECT topology.DropTopology('sec_topo_ok');
ROLLBACK;

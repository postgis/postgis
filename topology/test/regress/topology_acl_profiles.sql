-- Verify native PostgreSQL three-role ACL profiles for PostGIS Topology (#1260)
SELECT n.nspname AS postgis_schema
FROM pg_catalog.pg_proc p
JOIN pg_catalog.pg_namespace n ON n.oid = p.pronamespace
WHERE p.proname = 'postgis_version'
LIMIT 1 \gset

CREATE FUNCTION pg_temp.acl_try(label text, stmt text, expect_state text)
RETURNS text LANGUAGE plpgsql AS $$
BEGIN
	EXECUTE stmt;
	IF expect_state IS NOT NULL THEN
		RETURN label || '|UNEXPECTED_OK';
	END IF;
	RETURN label || '|ok';
EXCEPTION WHEN OTHERS THEN
	IF expect_state IS NOT NULL AND SQLSTATE = expect_state THEN
		RETURN label || '|denied:' || SQLSTATE;
	END IF;
	RETURN label || '|error:' || SQLSTATE || ':' || SQLERRM;
END;
$$;

SET client_min_messages TO WARNING;
SELECT NULL FROM topology.CreateTopology('acl_topo', 0, 0);
CREATE TABLE public.acl_parcels (fid serial PRIMARY KEY);
SELECT NULL FROM topology.AddTopoGeometryColumn('acl_topo', 'public', 'acl_parcels', 'tg', 'POLYGON');
SELECT NULL FROM topology.TopoGeo_AddPolygon('acl_topo', 'POLYGON((0 0,0 10,10 10,10 0,0 0))');
SELECT NULL FROM topology.TopoGeo_AddPolygon('acl_topo', 'POLYGON((10 0,10 10,20 10,20 0,10 0))');
INSERT INTO public.acl_parcels(tg)
VALUES (topology.toTopoGeom('POLYGON((0 0,0 10,10 10,10 0,0 0))', 'acl_topo', 1, 0));
RESET client_min_messages;

CREATE ROLE acl_topo_reader NOSUPERUSER NOCREATEDB NOCREATEROLE;
CREATE ROLE acl_topo_editor NOSUPERUSER NOCREATEDB NOCREATEROLE;
CREATE ROLE acl_topo_master NOSUPERUSER NOCREATEDB NOCREATEROLE;
CREATE ROLE acl_topo_operator NOSUPERUSER NOCREATEDB NOCREATEROLE NOINHERIT;
GRANT acl_topo_master TO acl_topo_operator;

REVOKE ALL ON SCHEMA acl_topo FROM PUBLIC;
REVOKE ALL ON ALL TABLES IN SCHEMA acl_topo FROM PUBLIC;
REVOKE ALL ON ALL SEQUENCES IN SCHEMA acl_topo FROM PUBLIC;
REVOKE ALL ON TABLE public.acl_parcels FROM PUBLIC;
REVOKE ALL ON SEQUENCE public.acl_parcels_fid_seq FROM PUBLIC;

GRANT USAGE ON SCHEMA :"postgis_schema", topology, public, acl_topo
  TO acl_topo_reader, acl_topo_editor, acl_topo_master;
GRANT USAGE ON SCHEMA :"postgis_schema", topology, public, acl_topo
  TO acl_topo_operator;

GRANT SELECT ON acl_topo.node, acl_topo.edge_data, acl_topo.edge,
  acl_topo.face, acl_topo.relation, public.acl_parcels
  TO acl_topo_reader, acl_topo_editor;

GRANT SELECT, INSERT, UPDATE, DELETE ON acl_topo.relation, public.acl_parcels
  TO acl_topo_editor;
GRANT USAGE ON SEQUENCE acl_topo.topogeo_s_1, public.acl_parcels_fid_seq
  TO acl_topo_editor;

GRANT SELECT, INSERT, UPDATE, DELETE ON acl_topo.node, acl_topo.edge_data,
  acl_topo.edge, acl_topo.face, acl_topo.relation, public.acl_parcels
  TO acl_topo_master;
GRANT USAGE ON ALL SEQUENCES IN SCHEMA acl_topo TO acl_topo_master;
GRANT USAGE ON SEQUENCE public.acl_parcels_fid_seq TO acl_topo_master;

-- 1. Reader profile
SET client_min_messages TO WARNING;
SET ROLE acl_topo_reader;
SELECT 'reader|validate', count(*) FROM topology.ValidateTopology('acl_topo');
RESET client_min_messages;
SELECT 'reader|face_area', ST_Area(topology.ST_GetFaceGeometry('acl_topo', 1));
SELECT 'reader|parcels', count(*) FROM public.acl_parcels;
SELECT pg_temp.acl_try('reader|del_edge', 'DELETE FROM acl_topo.edge_data', '42501');
SELECT pg_temp.acl_try('reader|ins_edge_view', 'INSERT INTO acl_topo.edge(start_node,end_node,next_left_edge,next_right_edge,left_face,right_face,geom) VALUES (1,1,1,1,0,0,NULL)', '42501');
SELECT pg_temp.acl_try('reader|trunc_node', 'TRUNCATE acl_topo.node', '42501');
SELECT pg_temp.acl_try('reader|upd_parcel', 'UPDATE public.acl_parcels SET fid = fid', '42501');
RESET ROLE;

-- 2. Feature editor profile (reuse-only)
SET ROLE acl_topo_editor;
SELECT 'editor|reuse_ok',
  (INSERT_CHECK.id > 0)
FROM (
  SELECT (topology.toTopoGeom('POLYGON((10 0,10 10,20 10,20 0,10 0))', 'acl_topo', 1, 0, false)).id
) AS INSERT_CHECK;
INSERT INTO public.acl_parcels(tg)
VALUES (topology.toTopoGeom('POLYGON((10 0,10 10,20 10,20 0,10 0))', 'acl_topo', 1, 0, false));
SELECT 'editor|create_tg_ok', (topology.CreateTopoGeom('acl_topo', 3, 1, '{{1,3}}'::topology.topoelementarray)).id > 0;
SELECT pg_temp.acl_try('editor|create_prim',
  $q$SELECT topology.toTopoGeom('POLYGON((20 0,20 10,30 10,30 0,20 0))', 'acl_topo', 1, 0, true)$q$, '42501');
SELECT pg_temp.acl_try('editor|del_edge', 'DELETE FROM acl_topo.edge_data', '42501');
SELECT pg_temp.acl_try('editor|ins_edge_view', 'INSERT INTO acl_topo.edge(start_node,end_node,next_left_edge,next_right_edge,left_face,right_face,geom) VALUES (1,1,1,1,0,0,NULL)', '42501');
SELECT pg_temp.acl_try('editor|trunc_edge', 'TRUNCATE acl_topo.edge_data', '42501');
DELETE FROM public.acl_parcels WHERE fid = 2;
RESET ROLE;

-- 3. Trusted topology master via NOINHERIT operator + SET LOCAL ROLE
SET ROLE acl_topo_operator;
SELECT pg_temp.acl_try('operator_base|add_node', $q$SELECT topology.ST_AddIsoNode('acl_topo', 1, 'POINT(5 5)')$q$, '42501');
SELECT pg_temp.acl_try('operator_base|del_edge', 'DELETE FROM acl_topo.edge_data', '42501');
BEGIN;
SET LOCAL ROLE acl_topo_master;
SELECT 'master|add_node', topology.ST_AddIsoNode('acl_topo', 1, 'POINT(5 5)') > 0;
SELECT 'master|add_poly', topology.TopoGeo_AddPolygon('acl_topo', 'POLYGON((20 0,20 10,30 10,30 0,20 0))') > 0;
SET LOCAL client_min_messages TO WARNING;
SELECT 'master|validate', count(*) FROM topology.ValidateTopology('acl_topo');
COMMIT;
SELECT 'operator_after|role', current_user;
SELECT pg_temp.acl_try('operator_after|del_edge', 'DELETE FROM acl_topo.edge_data', '42501');
RESET ROLE;

-- Cleanup
DROP TABLE public.acl_parcels;
SET client_min_messages TO WARNING;
SELECT NULL FROM topology.DropTopology('acl_topo');
RESET client_min_messages;
REVOKE ALL ON SCHEMA :"postgis_schema", topology, public
  FROM acl_topo_reader, acl_topo_editor, acl_topo_master, acl_topo_operator;
DROP ROLE acl_topo_operator, acl_topo_master, acl_topo_editor, acl_topo_reader;

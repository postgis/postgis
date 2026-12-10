set client_min_messages to WARNING;
\set VERBOSITY terse

select addtopogeometrycolumn('tt','public','feature','tg','POINT'); -- fail
select addtopogeometrycolumn('tt','public.feature2','tg',1000,'POINT'); -- fail
select createtopology('tt') > 0;
select addtopogeometrycolumn('tt','public','feature','tg','POINT'); -- fail
select addtopogeometrycolumn('tt','public.feature2','tg',1000,'POINT',null); -- fail
create table feature(id integer);
create table feature2(id integer);
select addtopogeometrycolumn('tt','public','feature','tg','BOGUS'); -- fail
select addtopogeometrycolumn('tt','public','feature','tg','POINT',0); -- fail
select addtopogeometrycolumn('tt','public.feature2','tg',1000,'BOGUS',null); -- fail
select addtopogeometrycolumn('tt','public.feature2','tg',1000,'POINT',0); -- fail

-- Expect first good call returning 1
select 'T1', addtopogeometrycolumn('tt','public','feature','tg','POINT');

-- Check that you can add a second topogeometry column to the same table
select 'T2', addtopogeometrycolumn('tt','public','feature','tg2','LINE');

-- Check polygonal
select 'T3', addtopogeometrycolumn('tt','public','feature','tg3','POLYGON');

-- Check collection
select 'T4', addtopogeometrycolumn('tt','public','feature','tg4','COLLECTION');

-- Check alternate names
select 'T5', addtopogeometrycolumn('tt','public','feature',
	'tg5','ST_MultiPoint');
select 'T6', addtopogeometrycolumn('tt','public','feature',
	'tg6','ST_MultiLineString');
select 'T7', addtopogeometrycolumn('tt','public','feature',
	'tg7','ST_MultiPolygon');
select 'T8', addtopogeometrycolumn('tt','public','feature',
	'tg8','GEOMETRYCOLLECTION');
select 'T9', addtopogeometrycolumn('tt','public','feature',
	'tg9','PUNtal');
select 'T10', addtopogeometrycolumn('tt','public','feature',
	'tg10','Lineal');
select 'T11', addtopogeometrycolumn('tt','public','feature',
	'tg11','Areal');
select 'T12', addtopogeometrycolumn('tt','public','feature',
	'tg12','GEOMETRY');

-- Expect to fail since layerid already in use
select 'T1.2', addtopogeometrycolumn('tt','public.feature2','tg',1,'POINT',null);

-- Expect first good call returning 1001
select 'T1.2', addtopogeometrycolumn('tt','public.feature2','tg',1001,'POINT',null);
-- Expect sequence to be 1001
select currval('tt.layer_id_seq');

-- Check that you can add a second topogeometry column to the same table
select 'T2.2', addtopogeometrycolumn('tt','public.feature2','tg2',1002,'LINE',null);

-- Check polygonal
select 'T3.2', addtopogeometrycolumn('tt','public.feature2','tg3',1003,'POLYGON',null);

-- Check collection
select 'T4.2', addtopogeometrycolumn('tt','public.feature2','tg4',1004,'COLLECTION',null);

-- Check alternate names
select 'T5.2', addtopogeometrycolumn('tt','public.feature2','tg5',1005,'ST_MultiPoint',null);
select 'T6.2', addtopogeometrycolumn('tt','public.feature2','tg6',1006,'ST_MultiLineString',null);
select 'T7.2', addtopogeometrycolumn('tt','public.feature2','tg7',1007,'ST_MultiPolygon',null);
select 'T8.2', addtopogeometrycolumn('tt','public.feature2','tg8',1008,'GEOMETRYCOLLECTION',null);
select 'T9.2', addtopogeometrycolumn('tt','public.feature2','tg9',1009,'PUNtal',null);
select 'T10.2', addtopogeometrycolumn('tt','public.feature2','tg10',1010,'Lineal',null);
select 'T11.2', addtopogeometrycolumn('tt','public.feature2','tg11',1011,'Areal',null);
select 'T12.2', addtopogeometrycolumn('tt','public.feature2','tg12',1012,'GEOMETRY',null);

select l.layer_id, l.schema_name, l.table_name, l.feature_column,
 l.feature_type, l.level, l.child_id
from topology.layer l, topology.topology t
where l.topology_id = t.id and t.name = 'tt'
order by l.layer_id;

-- Test if sequence is set after user defined id
-- TODO: not happy with the 2 signatures (too close)
select addtopogeometrycolumn('tt','public.feature2','test',null::integer,'GEOMETRY',null); -- should be 1013;

-- Constraint identifiers must quote embedded double quotes in column names.
CREATE TABLE feature3(id integer);
DO $$ BEGIN
  PERFORM addtopogeometrycolumn('tt','public','feature3','g"x','POINT');
  PERFORM topology.RenameTopoGeometryColumn('feature3'::regclass, 'g"x', 'g"y');
END $$;
SELECT conname FROM pg_constraint WHERE conrelid = 'feature3'::regclass AND contype = 'c';
DROP TABLE feature3;

CREATE TABLE feature4(id integer);
CREATE FUNCTION public.id(topology.TopoGeometry) RETURNS integer
LANGUAGE plpgsql AS $$ BEGIN RAISE EXCEPTION 'unexpected id overload'; END $$;
CREATE FUNCTION public.layer_id(topology.TopoGeometry) RETURNS integer
LANGUAGE plpgsql AS $$ BEGIN RAISE EXCEPTION 'unexpected layer_id overload'; END $$;
CREATE FUNCTION public.topology_id(topology.TopoGeometry) RETURNS integer
LANGUAGE plpgsql AS $$ BEGIN RAISE EXCEPTION 'unexpected topology_id overload'; END $$;
CREATE FUNCTION public.type(topology.TopoGeometry) RETURNS integer
LANGUAGE plpgsql AS $$ BEGIN RAISE EXCEPTION 'unexpected type overload'; END $$;

SELECT addtopogeometrycolumn('tt', 'public', 'feature4', 'tg', 'POINT');
INSERT INTO feature4(id, tg)
  SELECT 1, ROW(topology_id, layer_id, 1, 1)::topology.TopoGeometry
  FROM topology.layer
  WHERE schema_name = 'public' AND table_name = 'feature4';
SELECT topology.DropTopoGeometryColumn('public', 'feature4', 'tg');
DROP TABLE feature4;

DROP FUNCTION public.id(topology.TopoGeometry);
DROP FUNCTION public.layer_id(topology.TopoGeometry);
DROP FUNCTION public.topology_id(topology.TopoGeometry);
DROP FUNCTION public.type(topology.TopoGeometry);
-- #2023, regclass can replace the schema/table pair when no layer id is required.
select '#2023', topology.addtopogeometrycolumn('tt','public.feature2'::regclass,'ticket2023','POINT');
select '#2023-null-layerid', topology.addtopogeometrycolumn('tt','public.feature2'::regclass,'ticket2023_null',null,'POINT');
do $$
declare
  table_text text := 'public.feature2';
begin
  perform topology.addtopogeometrycolumn('tt', table_text, 'ticket2023_text', 'POINT');
  perform topology.addtopogeometrycolumn('tt', format('%I.%I', 'public', 'feature2'), 'ticket2023_format', 1015, 'LINE', null);
end
$$;
create schema test2023_topo;
create table test2023_topo."FeatureCase"(id integer);
begin;
do $$
begin
  perform set_config('search_path', 'public', true);
end
$$;
select '#2023-search-path', topology.addtopogeometrycolumn('tt','test2023_topo."FeatureCase"'::regclass,'ticket2023_schema','POINT');
select '#2023-layerid', topology.addtopogeometrycolumn('tt','test2023_topo."FeatureCase"'::regclass,'ticket2023_layer',2023,'LINE',null);
create table test2023_topo."FeatureBeforeRename"(id integer);
do $$
declare
  feature_table regclass := 'test2023_topo."FeatureBeforeRename"'::regclass;
begin
  alter table test2023_topo."FeatureBeforeRename" rename to "FeatureAfterRename";
  perform topology.addtopogeometrycolumn('tt',feature_table,'ticket2023_oid','POLYGON');
end
$$;
commit;
select '#2023-layer', l.layer_id, l.schema_name, l.table_name, l.feature_column, l.feature_type
from topology.layer l, topology.topology t
where l.topology_id = t.id
  and t.name = 'tt'
  and l.schema_name = 'test2023_topo'
order by l.layer_id;

drop table feature;
drop table feature2;
drop table test2023_topo."FeatureCase";
drop table test2023_topo."FeatureAfterRename";
drop schema test2023_topo;
select droptopology('tt');

-- Explicit layer_id uniqueness is scoped per topology
select createtopology('t_a') > 0;
select createtopology('t_b') > 0;
create table feature_ta(id integer);
create table feature_tb(id integer);
create table feature_ta_dup(id integer);

select 't_a-42', addtopogeometrycolumn('t_a', 'public.feature_ta'::regclass, 'tg', 42, 'POINT', null);
select 't_b-42', addtopogeometrycolumn('t_b', 'public.feature_tb'::regclass, 'tg', 42, 'POINT', null);
select 't_a-dup-42', addtopogeometrycolumn('t_a', 'public.feature_ta_dup'::regclass, 'tg', 42, 'POINT', null); -- fail

select attname from pg_attribute
where attrelid = 'public.feature_ta_dup'::regclass and attname = 'tg';
select t.name, l.layer_id, l.table_name, l.feature_column
from topology.layer l
join topology.topology t on t.id = l.topology_id
where t.name in ('t_a', 't_b')
order by t.name, l.layer_id;

drop table feature_ta;
drop table feature_tb;
drop table feature_ta_dup;
select droptopology('t_a');
select droptopology('t_b');

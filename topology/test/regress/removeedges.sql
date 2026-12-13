\set VERBOSITY terse
SET client_min_messages = warning;
CREATE TEMP TABLE removeedges_cases(t text, kind text, wanted geometry);
INSERT INTO removeedges_cases VALUES
 ('batch_three','POLYGON','POLYGON((0 0,30 0,30 10,0 10,0 0))'),
 ('batch_guard_area','POLYGON','POLYGON((0 0,20 0,20 10,0 10,0 0))'),
 ('batch_guard_line','LINE','LINESTRING(20 10,20 0)'),
 ('batch_exterior', NULL, NULL),
 ('batch_dangling', NULL, NULL);

DO $$
DECLARE
  fixture record;
  layer_id integer;
BEGIN
  FOR fixture IN SELECT * FROM removeedges_cases LOOP
    PERFORM topology.CreateTopology(fixture.t, useslargeids => true);
    EXECUTE format('ALTER SEQUENCE %I.edge_data_edge_id_seq RESTART WITH 3000000000', fixture.t);
    EXECUTE format('ALTER SEQUENCE %I.face_face_id_seq RESTART WITH 4000000000', fixture.t);
    PERFORM topology.TopoGeo_AddPolygon(fixture.t, 'POLYGON((0 0,10 0,10 10,0 10,0 0))',0);
    PERFORM topology.TopoGeo_AddPolygon(fixture.t, 'POLYGON((10 0,20 0,20 10,10 10,10 0))',0);
    PERFORM topology.TopoGeo_AddPolygon(fixture.t, 'POLYGON((20 0,30 0,30 10,20 10,20 0))',0);
    IF fixture.kind IS NOT NULL THEN
      EXECUTE format('CREATE TABLE public.%I (id integer)', fixture.t);
      layer_id := topology.AddTopoGeometryColumn(fixture.t, 'public', fixture.t, 'tg', fixture.kind);
      EXECUTE format('INSERT INTO public.%I VALUES (1,topology.toTopoGeom($1,$2,$3,0))', fixture.t)
        USING fixture.wanted, fixture.t, layer_id;
    END IF;
  END LOOP;
END $$;

CREATE FUNCTION pg_temp.separators(t text) RETURNS bigint[] LANGUAGE plpgsql AS $$
DECLARE ids bigint[];
BEGIN
  EXECUTE format(
    'SELECT array_agg(edge_id ORDER BY edge_id) FROM %I.edge_data
     WHERE left_face > 0 AND right_face > 0 AND left_face <> right_face', t)
  INTO ids;
  RETURN ids;
END $$;

-- Also check a relation that points at the reverse direction of an edge.
UPDATE batch_guard_line.relation SET element_id = -abs(element_id) WHERE element_type = 2;
SELECT 'guard area', * FROM topology.RemoveEdges('batch_guard_area', pg_temp.separators('batch_guard_area'));
SELECT 'guard line', * FROM topology.RemoveEdges('batch_guard_line', pg_temp.separators('batch_guard_line'));
SELECT 'missing', * FROM topology.RemoveEdges('batch_guard_area', ARRAY[(pg_temp.separators('batch_guard_area'))[1], 42]);
SELECT 'invalid', * FROM topology.RemoveEdges('batch_guard_area', ARRAY[(pg_temp.separators('batch_guard_area'))[1], NULL]);
SELECT 'exterior guard', * FROM topology.RemoveEdges('batch_guard_area',
  ARRAY(SELECT edge_id FROM batch_guard_area.edge_data
        WHERE left_face = 0 AND right_face > 0 OR right_face = 0 AND left_face > 0));
BEGIN ISOLATION LEVEL REPEATABLE READ;
SELECT 'isolation', * FROM topology.RemoveEdges('batch_three', pg_temp.separators('batch_three'));
ROLLBACK;
SELECT 'unchanged separators', cardinality(pg_temp.separators('batch_guard_area')), cardinality(pg_temp.separators('batch_guard_line'));
SELECT 'unchanged area', ST_Equals(topology.Geometry(tg), wanted) FROM batch_guard_area
  JOIN removeedges_cases ON t = 'batch_guard_area';
SELECT 'unchanged line', ST_Equals(topology.Geometry(tg), wanted) FROM batch_guard_line
  JOIN removeedges_cases ON t = 'batch_guard_line';

-- Skip only edges protected by TopoGeometries; a missing ID still rejects
-- the request before any edge is removed.
SELECT 'skip missing', * FROM topology.RemoveEdges('batch_guard_area',
  ARRAY[(pg_temp.separators('batch_guard_area'))[1], 42], true);
SELECT 'skip missing unchanged', cardinality(pg_temp.separators('batch_guard_area'));
SELECT 'skip area faces', count(*), bool_and(kept_face < retired_face)
FROM topology.RemoveEdges('batch_guard_area', pg_temp.separators('batch_guard_area'), true);
SELECT 'skip area protected remains', cardinality(pg_temp.separators('batch_guard_area'));
SELECT 'skip area valid', count(*) FROM topology.ValidateTopology('batch_guard_area');
SELECT 'skip line faces', count(*), bool_and(kept_face < retired_face)
FROM topology.RemoveEdges('batch_guard_line', pg_temp.separators('batch_guard_line'), true);
SELECT 'skip line protected remains', cardinality(pg_temp.separators('batch_guard_line'));
SELECT 'skip line valid', count(*) FROM topology.ValidateTopology('batch_guard_line');

SELECT 'line reference kept', element_id < 0 FROM batch_guard_line.relation WHERE element_type = 2;
-- A mixed relation can refer to a point with the same ID as a retired face.
CREATE TABLE batch_mixed(id integer);
SELECT topology.AddTopoGeometryColumn('batch_three', 'public', 'batch_mixed', 'tg', 'COLLECTION') AS mixed_layer \gset
ALTER SEQUENCE batch_three.node_node_id_seq RESTART WITH 4000000001;
SELECT topology.TopoGeo_AddPoint('batch_three', 'POINT(2 2)', 0) AS mixed_point \gset
INSERT INTO batch_mixed VALUES (1, topology.CreateTopoGeom('batch_three', 4, :mixed_layer,
  ARRAY[ARRAY[:mixed_point, 1]]::topology.topoelementarray));
-- The second edge belongs to a collection. Refusing the batch must
-- leave the first edge and both members of the collection in place.
BEGIN;
SELECT (pg_temp.separators('batch_three'))[2] AS mixed_edge \gset
INSERT INTO batch_mixed VALUES (2, topology.CreateTopoGeom('batch_three', 4, :mixed_layer,
  ARRAY[ARRAY[:mixed_point, 1], ARRAY[:mixed_edge, 2]]::topology.topoelementarray));
SAVEPOINT before_removal;
SELECT 'mixed guard', * FROM topology.RemoveEdges('batch_three', pg_temp.separators('batch_three'));
ROLLBACK TO before_removal;
SELECT 'mixed batch atomic', cardinality(pg_temp.separators('batch_three')) = 2;
SELECT 'mixed references kept', count(*) = 2
FROM batch_three.relation r
WHERE r.layer_id = :mixed_layer
  AND r.topogeo_id = (SELECT (tg).id FROM batch_mixed WHERE id = 2);
ROLLBACK;

SELECT 'empty', count(*) FROM topology.RemoveEdges('batch_three', ARRAY[]::bigint[]);
SELECT 'null', count(*) FROM topology.RemoveEdges('batch_three', NULL);
SELECT 'merge', * FROM topology.RemoveEdges('batch_three', pg_temp.separators('batch_three') || pg_temp.separators('batch_three'))
ORDER BY retired_face;
SELECT 'whole area unchanged', ST_Equals(topology.Geometry(tg), wanted) FROM batch_three
  JOIN removeedges_cases ON t = 'batch_three';
SELECT 'whole area validation', count(*) FROM topology.ValidateTopology('batch_three');
SELECT 'whole area relations', array_agg(element_id ORDER BY element_id) FROM batch_three.relation WHERE element_type = 3;
SELECT 'mixed point kept', element_id, ST_AsText(topology.Geometry(tg))
FROM batch_three.relation, batch_mixed WHERE element_type = 1;

SELECT 'exterior merge', * FROM topology.RemoveEdges('batch_exterior',
  ARRAY(SELECT edge_id FROM batch_exterior.edge_data WHERE left_face <> right_face))
ORDER BY retired_face;
SELECT 'exterior mbr null', mbr IS NULL FROM batch_exterior.face WHERE face_id = 0;
SELECT 'exterior validation', count(*) FROM topology.ValidateTopology('batch_exterior');

SELECT topology.TopoGeo_AddLineString('batch_dangling', 'LINESTRING(2 2,8 8)', 0) AS dangling_edge \gset
SET search_path TO pg_catalog;
SELECT 'same face', count(*) FROM topology.RemoveEdges('batch_dangling', ARRAY[:dangling_edge]);
RESET search_path;
SELECT 'dangling nodes retained', count(*) FROM batch_dangling.node
  WHERE containing_face > 0;
SELECT 'dangling validation', count(*) FROM topology.ValidateTopology('batch_dangling');

DROP TABLE public.batch_mixed, public.batch_three, public.batch_guard_area, public.batch_guard_line;
SELECT topology.DropTopology(t) FROM removeedges_cases ORDER BY t;
DROP TABLE removeedges_cases;

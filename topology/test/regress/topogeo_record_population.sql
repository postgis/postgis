\set VERBOSITY terse
set client_min_messages to ERROR;

SELECT NULL FROM topology.CreateTopology('t5668_record', 0);

CREATE TEMP TABLE t5668_saved_topology AS
SELECT id, name, srid, precision, hasz, useslargeids
FROM topology.topology
WHERE name = 't5668_record';

CREATE FUNCTION pg_temp.t5668_addpoint_result(t topology.topology, pt geometry DEFAULT 'POINT(0 0)'::geometry)
RETURNS text AS $$
BEGIN
  PERFORM topology.TopoGeo_AddPoint(t, pt);
  RETURN 'unexpected success';
EXCEPTION WHEN OTHERS THEN
  RETURN SQLERRM;
END;
$$ LANGUAGE plpgsql;

SELECT 'null record',
       pg_temp.t5668_addpoint_result(NULL::topology.topology);

SELECT 'null name',
       pg_temp.t5668_addpoint_result((0, NULL, 0, 0, false, false)::topology.topology);

SELECT 'empty name',
       pg_temp.t5668_addpoint_result((0, '', 0, 0, false, false)::topology.topology);

SELECT 'null id',
       pg_temp.t5668_addpoint_result((NULL, 't5668_record', 0, 0, false, false)::topology.topology);

SELECT 'null srid',
       pg_temp.t5668_addpoint_result((0, 't5668_record', NULL, 0, false, false)::topology.topology);

CREATE FUNCTION pg_temp.t5668_untyped_null_result()
RETURNS text AS $$
BEGIN
  PERFORM topology.TopoGeo_AddPoint(NULL, 'POINT(0 0)'::geometry);
  RETURN 'unexpected success';
EXCEPTION WHEN OTHERS THEN
  RETURN SQLERRM;
END;
$$ LANGUAGE plpgsql;

SELECT 'untyped null', pg_temp.t5668_untyped_null_result();

CREATE FUNCTION pg_temp.t5668_overload_null_checks(t topology.topology)
RETURNS TABLE(label text, msg text) AS $$
BEGIN
  BEGIN
    PERFORM topology.TopoGeo_AddPoint(t, 'POINT(0 0)'::geometry, NULL::float8);
    label := 'addpoint null tol'; msg := 'unexpected success'; RETURN NEXT;
  EXCEPTION WHEN OTHERS THEN
    label := 'addpoint null tol'; msg := SQLERRM; RETURN NEXT;
  END;

  BEGIN
    PERFORM topology.TopoGeo_AddLineString(NULL::topology.topology, 'LINESTRING(0 0, 1 0)'::geometry);
    label := 'addline null record'; msg := 'unexpected success'; RETURN NEXT;
  EXCEPTION WHEN OTHERS THEN
    label := 'addline null record'; msg := SQLERRM; RETURN NEXT;
  END;

  BEGIN
    PERFORM topology.TopoGeo_AddLineString(NULL, 'LINESTRING(0 0, 1 0)'::geometry);
    label := 'addline untyped null'; msg := 'unexpected success'; RETURN NEXT;
  EXCEPTION WHEN OTHERS THEN
    label := 'addline untyped null'; msg := SQLERRM; RETURN NEXT;
  END;

  BEGIN
    PERFORM topology.TopoGeo_AddLineString(t, 'LINESTRING(0 0, 1 0)'::geometry, NULL::float8);
    label := 'addline null tol'; msg := 'unexpected success'; RETURN NEXT;
  EXCEPTION WHEN OTHERS THEN
    label := 'addline null tol'; msg := SQLERRM; RETURN NEXT;
  END;

  BEGIN
    PERFORM topology.TopoGeo_AddLineStringDetails(NULL::topology.topology, 'LINESTRING(0 0, 1 0)'::geometry);
    label := 'adddetails null record'; msg := 'unexpected success'; RETURN NEXT;
  EXCEPTION WHEN OTHERS THEN
    label := 'adddetails null record'; msg := SQLERRM; RETURN NEXT;
  END;

  BEGIN
    PERFORM topology.TopoGeo_AddLineStringDetails(NULL, 'LINESTRING(0 0, 1 0)'::geometry);
    label := 'adddetails untyped null'; msg := 'unexpected success'; RETURN NEXT;
  EXCEPTION WHEN OTHERS THEN
    label := 'adddetails untyped null'; msg := SQLERRM; RETURN NEXT;
  END;

  BEGIN
    PERFORM topology.TopoGeo_AddLineStringDetails(t, 'LINESTRING(0 0, 1 0)'::geometry, NULL::float8);
    label := 'adddetails null tol'; msg := 'unexpected success'; RETURN NEXT;
  EXCEPTION WHEN OTHERS THEN
    label := 'adddetails null tol'; msg := SQLERRM; RETURN NEXT;
  END;

  BEGIN
    PERFORM topology.TopoGeo_AddPolygon(NULL::topology.topology, 'POLYGON((0 0, 1 0, 1 1, 0 0))'::geometry);
    label := 'addpoly null record'; msg := 'unexpected success'; RETURN NEXT;
  EXCEPTION WHEN OTHERS THEN
    label := 'addpoly null record'; msg := SQLERRM; RETURN NEXT;
  END;

  BEGIN
    PERFORM topology.TopoGeo_AddPolygon(NULL, 'POLYGON((0 0, 1 0, 1 1, 0 0))'::geometry);
    label := 'addpoly untyped null'; msg := 'unexpected success'; RETURN NEXT;
  EXCEPTION WHEN OTHERS THEN
    label := 'addpoly untyped null'; msg := SQLERRM; RETURN NEXT;
  END;

  BEGIN
    PERFORM topology.TopoGeo_AddPolygon(t, 'POLYGON((0 0, 1 0, 1 1, 0 0))'::geometry, NULL::float8);
    label := 'addpoly null tol'; msg := 'unexpected success'; RETURN NEXT;
  EXCEPTION WHEN OTHERS THEN
    label := 'addpoly null tol'; msg := SQLERRM; RETURN NEXT;
  END;

  BEGIN
    PERFORM topology.TopoGeo_LoadGeometry(NULL::topology.topology, 'POINT(0 0)'::geometry);
    label := 'load null record'; msg := 'unexpected success'; RETURN NEXT;
  EXCEPTION WHEN OTHERS THEN
    label := 'load null record'; msg := SQLERRM; RETURN NEXT;
  END;

  BEGIN
    PERFORM topology.TopoGeo_LoadGeometry(NULL, 'POINT(0 0)'::geometry);
    label := 'load untyped null'; msg := 'unexpected success'; RETURN NEXT;
  EXCEPTION WHEN OTHERS THEN
    label := 'load untyped null'; msg := SQLERRM; RETURN NEXT;
  END;

  BEGIN
    PERFORM topology.TopoGeo_LoadGeometry(t, 'POINT(0 0)'::geometry, NULL::float8);
    label := 'load null tol'; msg := 'unexpected success'; RETURN NEXT;
  EXCEPTION WHEN OTHERS THEN
    label := 'load null tol'; msg := SQLERRM; RETURN NEXT;
  END;
END;
$$ LANGUAGE plpgsql;

SELECT label, msg
FROM t5668_saved_topology s,
     pg_temp.t5668_overload_null_checks((s.id, s.name, s.srid, s.precision, s.hasz, s.useslargeids)::topology.topology);

DELETE FROM topology.topology
WHERE name = 't5668_record';

WITH topo AS (
  SELECT (id, name, srid, precision, hasz, useslargeids)::topology.topology AS t
  FROM t5668_saved_topology
)
SELECT 'point', topology.TopoGeo_AddPoint(t, 'POINT(0 0)'::geometry)
FROM topo;

WITH topo AS (
  SELECT (id, name, srid, precision, hasz, useslargeids)::topology.topology AS t
  FROM t5668_saved_topology
)
SELECT 'line', array_agg(edge_id ORDER BY edge_id)
FROM topo, topology.TopoGeo_AddLineString(t, 'LINESTRING(1 0, 2 0)'::geometry) AS edge_id;

WITH topo AS (
  SELECT (id, name, srid, precision, hasz, useslargeids)::topology.topology AS t
  FROM t5668_saved_topology
)
SELECT 'polygon', array_agg(face_id ORDER BY face_id)
FROM topo, topology.TopoGeo_AddPolygon(t, 'POLYGON((10 10, 11 10, 11 11, 10 11, 10 10))'::geometry) AS face_id;

WITH topo AS (
  SELECT (id, name, srid, precision, hasz, useslargeids)::topology.topology AS t
  FROM t5668_saved_topology
)
SELECT 'load', topology.TopoGeo_LoadGeometry(t, 'GEOMETRYCOLLECTION(POINT(20 20), LINESTRING(20 20, 21 20))'::geometry)
FROM topo;

SELECT 'counts',
       (SELECT count(*) FROM t5668_record.node),
       (SELECT count(*) FROM t5668_record.edge_data),
       (SELECT count(*) FROM t5668_record.face WHERE face_id > 0);

INSERT INTO topology.topology
SELECT * FROM t5668_saved_topology;

SELECT NULL FROM topology.DropTopology('t5668_record');

SELECT NULL FROM topology.CreateTopology('t5668 "quoted"', 0);

SELECT 'quoted',
       topology.TopoGeo_AddPoint(t, 'POINT(0 0)'::geometry),
       (SELECT array_agg(e ORDER BY e)
        FROM topology.TopoGeo_AddLineString(t, 'LINESTRING(1 0, 2 0)'::geometry, 0, 4) e),
       (SELECT array_agg(f ORDER BY f)
        FROM topology.TopoGeo_AddPolygon(t, 'POLYGON((10 10, 11 10, 11 11, 10 11, 10 10))'::geometry, 0) f)
FROM topology.topology t
WHERE t.name = 't5668 "quoted"';

SELECT NULL FROM topology.TopoGeo_LoadGeometry(
  topology.FindTopology('t5668 "quoted"'),
  'POINT(30 30)'::geometry
);

SELECT 'quoted counts',
       (SELECT count(*) FROM "t5668 ""quoted""".node),
       (SELECT count(*) FROM "t5668 ""quoted""".edge_data),
       (SELECT count(*) FROM "t5668 ""quoted""".face WHERE face_id > 0);

SELECT NULL FROM topology.DropTopology('t5668 "quoted"');

-- Non-zero id, srid, precision, hasz=true, useslargeids=true + TopoGeometry layer
SELECT NULL FROM topology.CreateTopology('t5668_rich', 4326, 0.5, true, 0, true);
SELECT NULL FROM setval('t5668_rich.node_node_id_seq', 2147483648);
SELECT NULL FROM setval('t5668_rich.edge_data_edge_id_seq', 2147483648);
SELECT NULL FROM setval('t5668_rich.face_face_id_seq', 2147483648);

CREATE TABLE public.t5668_rich_feat(id serial PRIMARY KEY);
SELECT NULL FROM topology.AddTopoGeometryColumn('t5668_rich', 'public', 't5668_rich_feat', 'tg', 'LINE');
INSERT INTO public.t5668_rich_feat(tg)
VALUES (topology.toTopoGeom('SRID=4326;LINESTRING(0 0 1, 4 0 1)'::geometry, 't5668_rich', 1));

CREATE TEMP TABLE t5668_rich_saved AS
SELECT id, name, srid, precision, hasz, useslargeids
FROM topology.topology
WHERE name = 't5668_rich';

SELECT 'rich srid mismatch',
       pg_temp.t5668_addpoint_result(
         (SELECT (id, name, srid, precision, hasz, useslargeids)::topology.topology FROM t5668_rich_saved),
         'SRID=3857;POINT(0 0 1)'::geometry
       );

CREATE FUNCTION pg_temp.t5668_srid_mismatch_checks(t topology.topology)
RETURNS TABLE(label text, msg text) AS $$
BEGIN
  BEGIN
    PERFORM topology.TopoGeo_AddPoint(t, 'SRID=3857;POINT EMPTY'::geometry);
    label := 'srid point empty'; msg := 'unexpected success'; RETURN NEXT;
  EXCEPTION WHEN OTHERS THEN
    label := 'srid point empty'; msg := SQLERRM; RETURN NEXT;
  END;

  BEGIN
    PERFORM topology.TopoGeo_AddLineString(t, 'SRID=3857;LINESTRING(0 0 1, 1 0 1)'::geometry);
    label := 'srid line'; msg := 'unexpected success'; RETURN NEXT;
  EXCEPTION WHEN OTHERS THEN
    label := 'srid line'; msg := SQLERRM; RETURN NEXT;
  END;

  BEGIN
    PERFORM topology.TopoGeo_AddLineStringDetails(t, 'SRID=3857;LINESTRING(0 0 1, 1 0 1)'::geometry);
    label := 'srid details'; msg := 'unexpected success'; RETURN NEXT;
  EXCEPTION WHEN OTHERS THEN
    label := 'srid details'; msg := SQLERRM; RETURN NEXT;
  END;

  BEGIN
    PERFORM topology.TopoGeo_AddPolygon(t, 'SRID=3857;POLYGON((0 0 1, 1 0 1, 1 1 1, 0 0 1))'::geometry);
    label := 'srid poly'; msg := 'unexpected success'; RETURN NEXT;
  EXCEPTION WHEN OTHERS THEN
    label := 'srid poly'; msg := SQLERRM; RETURN NEXT;
  END;

  BEGIN
    PERFORM topology.TopoGeo_LoadGeometry(t, 'SRID=3857;POINT EMPTY'::geometry);
    label := 'srid load empty'; msg := 'unexpected success'; RETURN NEXT;
  EXCEPTION WHEN OTHERS THEN
    label := 'srid load empty'; msg := SQLERRM; RETURN NEXT;
  END;

  BEGIN
    PERFORM topology.TopoGeo_LoadGeometry(t, 'SRID=3857;POINT(0 0 1)'::geometry);
    label := 'srid load'; msg := 'unexpected success'; RETURN NEXT;
  EXCEPTION WHEN OTHERS THEN
    label := 'srid load'; msg := SQLERRM; RETURN NEXT;
  END;
END;
$$ LANGUAGE plpgsql;

SELECT label, msg
FROM t5668_rich_saved s,
     pg_temp.t5668_srid_mismatch_checks((s.id, s.name, s.srid, s.precision, s.hasz, s.useslargeids)::topology.topology);

SELECT 'rich split',
       topology.TopoGeo_AddPoint(
         (id, name, srid, precision, hasz, useslargeids)::topology.topology,
         'SRID=4326;POINT(2 0.2 1)'::geometry
       )
FROM t5668_rich_saved;

SELECT 'rich relation',
       count(*),
       ST_AsText((SELECT tg::geometry FROM public.t5668_rich_feat))
FROM t5668_rich.relation;

SELECT 'rich line',
       array_agg(e ORDER BY e)
FROM t5668_rich_saved s,
     topology.TopoGeo_AddLineString(
       (s.id, s.name, s.srid, s.precision, s.hasz, s.useslargeids)::topology.topology,
       'SRID=4326;LINESTRING(10 0 2, 12 0 2)'::geometry
     ) e;

SELECT 'rich poly1',
       array_agg(f ORDER BY f)
FROM t5668_rich_saved s,
     topology.TopoGeo_AddPolygon(
       (s.id, s.name, s.srid, s.precision, s.hasz, s.useslargeids)::topology.topology,
       'SRID=4326;POLYGON((20 20 3, 22 20 3, 22 22 3, 20 22 3, 20 20 3))'::geometry
     ) f;

SELECT 'rich poly2',
       array_agg(f ORDER BY f)
FROM t5668_rich_saved s,
     topology.TopoGeo_AddPolygon(
       (s.id, s.name, s.srid, s.precision, s.hasz, s.useslargeids)::topology.topology,
       'SRID=4326;POLYGON((22 20 3, 24 20 3, 24 22 3, 22 22 3, 22 20 3))'::geometry
     ) f;

SELECT 'rich load',
       topology.TopoGeo_LoadGeometry(
         (id, name, srid, precision, hasz, useslargeids)::topology.topology,
         'SRID=4326;POINT(30 30 4)'::geometry
       )
FROM t5668_rich_saved;

SELECT 'rich z',
       ST_AsText(geom)
FROM t5668_rich.node
WHERE node_id = (SELECT max(node_id) FROM t5668_rich.node);

SELECT 'rich valid', count(*) FROM topology.ValidateTopology('t5668_rich');

SELECT NULL FROM topology.DropTopoGeometryColumn('public', 't5668_rich_feat', 'tg');
DROP TABLE public.t5668_rich_feat;
SELECT NULL FROM topology.DropTopology('t5668_rich');

-- Negative SRID and NULL precision notices
SELECT NULL FROM topology.CreateTopology('t5668_notice', 0);
SET client_min_messages TO NOTICE;
SELECT 'notice point',
       topology.TopoGeo_AddPoint(
         (id, name, -1, NULL, false, false)::topology.topology,
         'POINT(1 1)'::geometry
       )
FROM topology.topology
WHERE name = 't5668_notice';
SET client_min_messages TO ERROR;
SELECT NULL FROM topology.DropTopology('t5668_notice');

-- TopoGeo_AddLineStringDetails(topology.topology, ...)
SELECT NULL FROM topology.CreateTopology('t5668_details', 0);
SELECT 'details init', event, old_edge, edge, signed_edge
FROM topology.TopoGeo_AddLineStringDetails(
  topology.FindTopology('t5668_details'),
  'LINESTRING(0 0, 10 0)'::geometry
)
ORDER BY event, old_edge NULLS FIRST, edge, signed_edge;

SELECT 'details cross', event, old_edge, edge, signed_edge
FROM topology.TopoGeo_AddLineStringDetails(
  topology.FindTopology('t5668_details'),
  'LINESTRING(5 -5, 5 5)'::geometry
)
ORDER BY event, old_edge NULLS FIRST, edge, signed_edge;

SELECT 'details valid', count(*) FROM topology.ValidateTopology('t5668_details');
SELECT NULL FROM topology.DropTopology('t5668_details');

-- snap_edges := true on TopoGeo_AddLineString(topology.topology, ...) and TopoGeo_AddLineStringDetails(topology.topology, ...)
SELECT NULL FROM topology.CreateTopology('t5668_snap', 0, 0);
SELECT NULL FROM topology.TopoGeo_AddLineString(
  topology.FindTopology('t5668_snap'),
  'LINESTRING(0 0, 5 0.4, 10 0)'::geometry
);
SELECT 'snap line', array_agg(e ORDER BY e)
FROM topology.TopoGeo_AddLineString(
  topology.FindTopology('t5668_snap'),
  'LINESTRING(5 1, 5 2)'::geometry,
  1,
  snap_edges := true
) e;
SELECT 'snap line edges', string_agg(ST_AsText(geom), '|' ORDER BY edge_id)
FROM t5668_snap.edge_data;
SELECT 'snap line valid', count(*) FROM topology.ValidateTopology('t5668_snap');
SELECT NULL FROM topology.DropTopology('t5668_snap');

SELECT NULL FROM topology.CreateTopology('t5668_snap_details', 0, 0);
SELECT NULL FROM topology.TopoGeo_AddLineString(
  topology.FindTopology('t5668_snap_details'),
  'LINESTRING(0 0, 5 0.4, 10 0)'::geometry
);
SELECT 'snap details', event, old_edge, edge, signed_edge
FROM topology.TopoGeo_AddLineStringDetails(
  topology.FindTopology('t5668_snap_details'),
  'LINESTRING(5 1, 5 2)'::geometry,
  1,
  snap_edges := true
)
ORDER BY event, old_edge NULLS FIRST, edge, signed_edge;
SELECT 'snap details edges', string_agg(ST_AsText(geom), '|' ORDER BY edge_id)
FROM t5668_snap_details.edge_data;
SELECT 'snap details valid', count(*) FROM topology.ValidateTopology('t5668_snap_details');
SELECT NULL FROM topology.DropTopology('t5668_snap_details');

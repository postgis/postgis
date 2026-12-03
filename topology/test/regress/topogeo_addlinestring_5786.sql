-- Ticket #5786: inserting this crossing line must preserve the existing
-- topology while splitting the nearby edge at the new node.
SET client_min_messages TO WARNING;
CREATE TEMP TABLE t5786_result (result text);
DO $$
DECLARE
  result text := 'added';
BEGIN
  PERFORM topology.CreateTopology('t5786');
  PERFORM topology.TopoGeo_AddLineString('t5786',
    'LINESTRING(11.812075769533624 59.77938755222866, 11.811862389533625 59.77938237222866)');
  PERFORM topology.TopoGeo_AddLineString('t5786',
    'LINESTRING(11.811862389533625 59.77938237222866, 11.811969079533624 59.77938496222866, 11.812075769533624 59.77938755222866)');
  BEGIN
    PERFORM topology.TopoGeo_AddLineString('t5786',
      'LINESTRING(11.811882109533624 59.77940092222866, 11.812061329533623 59.77938325222866)');
  EXCEPTION WHEN OTHERS THEN
    result := 'rejected:' || SQLERRM;
  END;
  IF result = 'added' AND EXISTS (SELECT FROM topology.ValidateTopology('t5786')) THEN
    result := 'invalid topology';
  END IF;
  INSERT INTO t5786_result VALUES (result);
  PERFORM topology.DropTopology('t5786');
END
$$;
SELECT '#5786|result|' || result FROM t5786_result;


--{
CREATE FUNCTION runTest( lbl text, lines geometry[], newline geometry, prec float8, debug bool default false )
RETURNS SETOF text AS
$BODY$
DECLARE
  g geometry;
  n int := 0;
  rec record;
BEGIN
  IF EXISTS ( SELECT * FROM topology.topology WHERE name = 'topo' )
  THEN
    PERFORM topology.DropTopology ('topo');
  END IF;

  PERFORM topology.CreateTopology ('topo');
  CREATE TABLE topo.fl(lbl text, g geometry);
  PERFORM topology.AddTopoGeometryColumn('topo','topo','fl','tg','LINESTRING');
  CREATE TABLE topo.fa(lbl text, g geometry);
  PERFORM topology.AddTopoGeometryColumn('topo','topo','fa','tg','POLYGON');

  -- Add a polygon containing all lines
  PERFORM topology.TopoGeo_addPolygon('topo', ST_Expand(ST_Extent(geom), 100))
  FROM unnest(lines) geom;

  -- Add all lines
  FOR g IN SELECT unnest(lines)
  LOOP
    INSERT INTO topo.fl(lbl, tg) VALUES
      ( 'l'||n, topology.toTopoGeom(g, 'topo', 1) );
    n = n+1;
  END LOOP;

  FOR n IN SELECT face_id FROM topo.face WHERE face_id > 0
  LOOP
    INSERT INTO topo.fa(lbl, tg) VALUES
      ( 'a'||n, topology.CreateTopoGeom('topo', 3, 2, ARRAY[ARRAY[n,3]]) );
    n = n+1;
  END LOOP;

  UPDATE topo.fl SET g = tg::geometry;
  UPDATE topo.fa SET g = tg::geometry;

  RETURN QUERY SELECT  array_to_string(ARRAY[
    lbl,
    '-checking-'
  ], '|');

  IF debug THEN
    RETURN QUERY SELECT array_to_string(ARRAY[
      lbl, -- 'topo',
      'bfr',
      'E' || edge_id,
      'next_left:'||next_left_edge,
      'next_right:'||next_right_edge,
      'face_left:'||left_face,
      'face_right:'||right_face
    ], '|')
    FROM topo.edge
    ORDER BY edge_id;
  END IF;

  IF debug THEN
    set client_min_messages to DEBUG;
  END IF;

  BEGIN
    PERFORM topology.TopoGeo_addLinestring('topo', newline, prec);
  EXCEPTION WHEN OTHERS THEN
    RETURN QUERY SELECT format('%s|addline exception|%s (%s)', lbl, SQLERRM, SQLSTATE);
  END;

  IF debug THEN
    set client_min_messages to WARNING;
  END IF;

  IF debug THEN
    RETURN QUERY SELECT array_to_string(ARRAY[
      lbl, --'topo',
      'aft',
      'E' || edge_id,
      'next_left:'||next_left_edge,
      'next_right:'||next_right_edge,
      'face_left:'||left_face,
      'face_right:'||right_face
    ], '|')
    FROM topo.edge
    ORDER BY edge_id;
  END IF;

  RETURN QUERY
    WITH j AS (
      SELECT
        row_number() over () as rn,
        to_json(s) as o
      FROM ValidateTopology('topo') s
    )
    SELECT
      array_to_string(
        ARRAY[lbl,'unexpected','validity issue'] ||
        array_agg(x.value order by x.ordinality),
        '|'
      )
    FROM j, json_each_text(j.o)
    WITH ordinality AS x
    GROUP by j.rn;


  RETURN QUERY SELECT array_to_string(ARRAY[
    lbl,
    'unexpected',
    'lineal drift',
    l,
    dist::text
  ], '|')
  FROM (
    SELECT t.lbl l, ST_HausdorffDistance(t.g, tg::geometry) dist
    FROM topo.fl t
  ) foo WHERE dist >= COALESCE(
      NULLIF(prec,0),
      topology._st_mintolerance(newline)
  )
  ORDER BY foo.l;

  SELECT sum(ST_Area(t.g)) as before, sum(ST_Area(tg::geometry)) as after
  FROM topo.fa t
  INTO rec;

  IF rec.before != rec.after THEN
    RETURN QUERY SELECT array_to_string(ARRAY[
      lbl,
      'unexpected total area change',
      rec.before::text,
      rec.after::text
    ], '|')
    ;

    RETURN QUERY SELECT array_to_string(ARRAY[
      lbl,
      'area change',
      l,
      bfr::text,
      aft::text
    ], '|')
    FROM (
      SELECT t.lbl l, ST_Area(t.g) bfr, ST_Area(tg::geometry) aft
      FROM topo.fa t
    ) foo WHERE bfr != aft
    ORDER BY foo.l;

  END IF;

  IF NOT debug THEN
    PERFORM topology.DropTopology ('topo');
  END IF;

END;
$BODY$
LANGUAGE 'plpgsql';
--}

SET client_min_messages to WARNING;

-- See https://trac.osgeo.org/postgis/ticket/5699
SELECT * FROM runTest('#5699',
  ARRAY[
    'LINESTRING(16.330791631988802 68.75635661578073, 16.332533372319826 68.75496886016562)',
    'LINESTRING(16.345890311070306 68.75803010362833, 16.33167771310482 68.75565061843871, 16.330791631988802 68.75635661578073)'
  ],
  'LINESTRING( 16.30641253121884 68.75189557630306, 16.33167771310482 68.75565061843871)',
  0
) WHERE true ;

-- See https://trac.osgeo.org/postgis/ticket/5711
SELECT * FROM runTest('#5711',
  ARRAY[
    'LINESTRING(10.330696729253674 59.869691324470494, 10.33083177446384 59.86967354547033)',
    'LINESTRING(10.33083177446384 59.86967354547033, 10.330803297725453 59.86967729449583, 10.330803407291219 59.86967760716573)'
  ],
  'LINESTRING(10.330803266175977 59.86967720446249, 10.330803297725453 59.86967729449583)',
  0
) WHERE true ;

-- #5310: every rotation and reversal must preserve the snapped A-B segment.
DO $$
DECLARE
  input geometry;
  topo_name text;
  stored geometry;
  lines geometry[] := ARRAY[
    'LINESTRING(100 0,100 0.06,0 0,100 0)'::geometry,
    'LINESTRING(100 0.06,0 0,100 0,100 0.06)'::geometry,
    'LINESTRING(0 0,100 0,100 0.06,0 0)'::geometry,
    'LINESTRING(100 0,0 0,100 0.06,100 0)'::geometry,
    'LINESTRING(0 0,100 0.06,100 0,0 0)'::geometry,
    'LINESTRING(100 0.06,100 0,0 0,100 0.06)'::geometry
  ];
BEGIN
  FOREACH input IN ARRAY lines LOOP
    topo_name := 't5310_' || array_position(lines, input)::text;
    PERFORM topology.CreateTopology(topo_name, 0, 0.05);
    PERFORM topology.TopoGeo_AddPoint(topo_name, 'POINT(100 0.03)'::geometry, 0);
    PERFORM topology.TopoGeo_AddLineString(topo_name, input, 0.05);
    EXECUTE format('SELECT ST_Union(geom) FROM %I.edge_data', topo_name)
      INTO stored;
    IF ST_Equals(stored, 'LINESTRING(0 0,100 0.03)'::geometry) IS DISTINCT FROM TRUE OR
       EXISTS (SELECT FROM topology.ValidateTopology(topo_name)) THEN
      RAISE EXCEPTION '#5310 linework changed for %', input;
    END IF;
    PERFORM topology.DropTopology(topo_name);
  END LOOP;
END
$$;
SELECT '#5310|cyclic_linework_preserved';

-- #5310: ordinary open lines and an explicit zero tolerance stay unchanged.
DO $$
DECLARE
  stored geometry;
BEGIN
  PERFORM topology.CreateTopology('t5310_open', 0, 0.05);
  PERFORM topology.TopoGeo_AddLineString(
    't5310_open', 'LINESTRING(0 0,1 1,2 0)'::geometry, 0.05);
  SELECT ST_Union(geom) INTO stored FROM t5310_open.edge_data;
  IF ST_Equals(stored, 'LINESTRING(0 0,1 1,2 0)'::geometry) IS DISTINCT FROM TRUE OR
     EXISTS (SELECT FROM topology.ValidateTopology('t5310_open')) THEN
    RAISE EXCEPTION '#5310 changed an open three-point line';
  END IF;
  PERFORM topology.DropTopology('t5310_open');

  PERFORM topology.CreateTopology('t5310_zero', 0, 0.05);
  PERFORM topology.TopoGeo_AddPoint('t5310_zero', 'POINT(100 0.03)'::geometry, 0);
  PERFORM topology.TopoGeo_AddLineString(
    't5310_zero', 'LINESTRING(100 0,100 0.06,0 0,100 0)'::geometry, 0);
  SELECT ST_Union(geom) INTO stored FROM t5310_zero.edge_data;
  IF ST_Equals(stored, 'LINESTRING(100 0,100 0.06,0 0,100 0)'::geometry) IS DISTINCT FROM TRUE OR
     EXISTS (SELECT FROM topology.ValidateTopology('t5310_zero')) THEN
    RAISE EXCEPTION '#5310 changed the explicit zero-tolerance path';
  END IF;
  PERFORM topology.DropTopology('t5310_zero');
END
$$;
SELECT '#5310|open_and_zero_tolerance_unchanged';
-- Both crossings must share nodes with the existing line. A missed snap
-- can leave two nearly coincident nodes and a spurious connecting edge.
CREATE FUNCTION run5722(p_scale float8, p_tolerance float8)
RETURNS TABLE (
  stage text,
  nodes bigint,
  edges bigint,
  issues bigint,
  relation_consistent boolean,
  shared_crossings boolean
) AS
$$
DECLARE
  v_original_line geometry := ST_Scale('LINESTRING(
    -11.968112622212203 0.651457829865329,
      8.13909499443551  0.334122751124234,
    -11.964143711257549 0.31568377154268)', p_scale, p_scale);
  v_inserted_line geometry := ST_Scale('LINESTRING(
    -0.65145782986533 -11.968112622212203,
    -0.159231454672685  8.13973141470126)', p_scale, p_scale);
  v_layer_id integer;
  v_topogeo_id bigint;
  v_inserted_edges bigint[];
BEGIN
  PERFORM topology.CreateTopology('ticket5722');
  PERFORM topology.TopoGeo_AddLineString('ticket5722', v_original_line);

  CREATE TABLE ticket5722.features(id integer);
  v_layer_id := topology.AddTopoGeometryColumn(
    'ticket5722', 'ticket5722', 'features', 'tg', 'LINESTRING');
  INSERT INTO ticket5722.features
  VALUES (1, topology.toTopoGeom(v_original_line, 'ticket5722', v_layer_id, 0));
  SELECT (tg).id INTO v_topogeo_id FROM ticket5722.features WHERE id = 1;

  RETURN QUERY
    SELECT
      'after first line'::text,
      (SELECT count(*) FROM ticket5722.node),
      (SELECT count(*) FROM ticket5722.edge),
      (SELECT count(*) FROM topology.ValidateTopology('ticket5722')),
      (SELECT count(*) > 0 AND bool_and(e.edge_id IS NOT NULL)
       FROM ticket5722.relation r
       LEFT JOIN ticket5722.edge e ON e.edge_id = abs(r.element_id)
       WHERE r.layer_id = v_layer_id AND r.topogeo_id = v_topogeo_id AND r.element_type = 2)
        AND (SELECT ST_HausdorffDistance(f.tg::geometry, v_original_line) <= GREATEST(1e-15, p_scale * 1e-14)
             FROM ticket5722.features f WHERE f.id = 1),
      NULL::boolean;

  SELECT array_agg(topogeo_addlinestring)
  INTO v_inserted_edges
  FROM topology.TopoGeo_AddLineString('ticket5722', v_inserted_line, p_tolerance);

  RETURN QUERY SELECT
    'after crossing line'::text,
    (SELECT count(*) FROM ticket5722.node),
    (SELECT count(*) FROM ticket5722.edge),
    (SELECT count(*) FROM topology.ValidateTopology('ticket5722')),
    (SELECT count(*) > 0 AND bool_and(e.edge_id IS NOT NULL)
     FROM ticket5722.relation r
     LEFT JOIN ticket5722.edge e ON e.edge_id = abs(r.element_id)
     WHERE r.layer_id = v_layer_id AND r.topogeo_id = v_topogeo_id AND r.element_type = 2)
      AND (SELECT ST_HausdorffDistance(f.tg::geometry, v_original_line) <= GREATEST(1e-15, p_scale * 1e-14)
           FROM ticket5722.features f WHERE f.id = 1),
    (SELECT ST_NumGeometries(ST_CollectionExtract(ST_Intersection(v_original_line, v_inserted_line), 1)) = 2)
      AND (WITH original_nodes AS (
             SELECT e.start_node AS node_id
             FROM ticket5722.relation r JOIN ticket5722.edge e
               ON e.edge_id = abs(r.element_id)
             WHERE r.layer_id = v_layer_id AND r.topogeo_id = v_topogeo_id AND r.element_type = 2
             UNION
             SELECT e.end_node
             FROM ticket5722.relation r JOIN ticket5722.edge e
               ON e.edge_id = abs(r.element_id)
             WHERE r.layer_id = v_layer_id AND r.topogeo_id = v_topogeo_id AND r.element_type = 2
           ), inserted_nodes AS (
             SELECT e.start_node AS node_id
             FROM ticket5722.edge e
             WHERE e.edge_id = ANY(v_inserted_edges)
             UNION
             SELECT e.end_node
             FROM ticket5722.edge e
             WHERE e.edge_id = ANY(v_inserted_edges)
           ), shared_nodes AS (
             SELECT node_id FROM original_nodes
             INTERSECT
             SELECT node_id FROM inserted_nodes
           )
           SELECT count(*) = 2 FROM shared_nodes);
  PERFORM topology.DropTopology('ticket5722');
END;
$$ LANGUAGE plpgsql;

SELECT label, stage, nodes, edges, issues, relation_consistent, shared_crossings
FROM (VALUES
  (1, '#5722 zero', 1::float8, 0::float8),
  (2, '#5722 auto', 1::float8, -1::float8),
  (3, '#5722 scaled zero', 0.1::float8, 0::float8),
  (4, '#5722 scaled auto', 0.1::float8, -1::float8)
) AS cases(test_order, label, scale, tolerance)
CROSS JOIN LATERAL run5722(scale, tolerance) AS result
ORDER BY test_order;
DROP FUNCTION run5722(float8, float8);

-- PR 1176 review: crossing repair must not use the magnitude of unrelated
-- input vertices.  Expected results are those of the code before #5722.
-- p_far scales the distant vertex up and the nearby node/edge offset down.
CREATE FUNCTION run1176(p_case int, p_far float8, p_tolerance float8)
RETURNS text AS
$$
DECLARE
  d float8 := 0.001 / p_far;
  v_lines geometry[] := '{}';
  v_iso geometry;
  v_iso_id bigint;
  v_points geometry[];
  v_new geometry;
  v_line geometry;
  v_lines_kept boolean := true;
  v_result text;
BEGIN
  PERFORM topology.CreateTopology('pr1176');
  IF p_case = 1 THEN
    v_lines := ARRAY['LINESTRING(0 -1,0 1)'::geometry];
    v_iso := ST_MakePoint(d, d);
    v_new := ST_MakeLine(ARRAY[ST_MakePoint(-1, 0), ST_MakePoint(1, 0), ST_MakePoint(1e12 * p_far, 1)]);
    v_points := ARRAY[ST_MakePoint(0, 0)];
  ELSIF p_case = 2 THEN
    v_lines := ARRAY['LINESTRING(0 -1,0 1)'::geometry,
                     ST_MakeLine(ST_MakePoint(d, -1), ST_MakePoint(d, 1))];
    v_new := ST_MakeLine(ARRAY[ST_MakePoint(-1, 0), ST_MakePoint(1, 0), ST_MakePoint(1e12 * p_far, 1)]);
    v_points := ARRAY[ST_MakePoint(0, 0), ST_MakePoint(d, 0)];
  ELSIF p_case = 3 THEN
    v_iso := ST_MakePoint(0, d);
    v_new := ST_MakeLine(ST_MakePoint(0, 0), ST_MakePoint(1e12 * p_far, 0));
    v_points := ARRAY[ST_MakePoint(0, 0)];
  ELSE
    v_iso := ST_MakePoint(0, d);
    v_new := ST_MakeLine(ARRAY[ST_MakePoint(0, 0), ST_MakePoint(1, 0), ST_MakePoint(1e12 * p_far, 0)]);
    v_points := ARRAY[ST_MakePoint(0, 0)];
  END IF;

  FOREACH v_line IN ARRAY v_lines LOOP
    PERFORM topology.TopoGeo_AddLineString('pr1176', v_line, 0);
  END LOOP;
  IF v_iso IS NOT NULL THEN
    v_iso_id := topology.ST_AddIsoNode('pr1176', 0, v_iso);
  END IF;

  BEGIN
    PERFORM topology.TopoGeo_AddLineString('pr1176', v_new, p_tolerance);
  EXCEPTION WHEN OTHERS THEN
    PERFORM topology.DropTopology('pr1176');
    RETURN 'ERROR: ' || SQLERRM;
  END;

  -- every input line (existing and new) is exactly the union of the edges it covers
  FOREACH v_line IN ARRAY v_lines || v_new LOOP
    v_lines_kept := v_lines_kept AND coalesce(
      (SELECT ST_Equals(ST_Union(e.geom), v_line)
       FROM pr1176.edge e WHERE ST_Covers(v_line, e.geom)), false);
  END LOOP;

  SELECT concat_ws('|',
    (SELECT count(*) FROM pr1176.node),
    (SELECT count(*) FROM pr1176.edge),
    (SELECT count(*) FROM topology.ValidateTopology('pr1176')),
    'lines_kept=' || v_lines_kept,
    -- the isolated node keeps its id and exact position and stays isolated
    'iso_kept=' || coalesce((
      SELECT ST_Equals(n.geom, v_iso)
        AND NOT EXISTS (SELECT 1 FROM pr1176.edge e WHERE v_iso_id IN (e.start_node, e.end_node))
      FROM pr1176.node n WHERE n.node_id = v_iso_id), v_iso IS NULL),
    -- each expected crossing/endpoint is its own node, exactly placed
    'distinct_nodes=' || ((SELECT count(DISTINCT n.node_id) FROM pr1176.node n, unnest(v_points) p
      WHERE ST_Equals(n.geom, p)) = array_length(v_points, 1)))
  INTO v_result;
  PERFORM topology.DropTopology('pr1176');
  RETURN v_result;
END;
$$ LANGUAGE plpgsql;

-- Requested or automatic tolerance larger than the offset legitimately snaps.
SELECT format('#1176.%s|far %s|tol %s', c, f, t), run1176(c, f, t)
FROM unnest(ARRAY[1, 2, 3, 4]) c,
     unnest(ARRAY[1::float8, 1e6]) f,
     unnest(ARRAY[0::float8, 1e-6, -1]) t
ORDER BY c, f, t;

DROP FUNCTION run1176(int, float8, float8);

-- The adjacent segments of this closed polygon differ greatly in scale.
-- Keep the inserted ring valid in the presence of a nearby isolated node.
SELECT NULL FROM topology.CreateTopology('closed_polygon_tol');
SELECT 'closed-node', topology.ST_AddIsoNode('closed_polygon_tol', 0, 'POINT(0.001 0)');
SELECT 'closed-addpolygon', count(*) > 0
FROM topology.TopoGeo_AddPolygon(
  'closed_polygon_tol',
  'POLYGON((0 0, 1000000000000 0, 1 1, 0 0))',
  0
);
SELECT 'closed-valid', count(*)
FROM topology.ValidateTopology('closed_polygon_tol');
SELECT 'closed-faces', count(*)
FROM closed_polygon_tol.face
WHERE face_id > 0;
SELECT 'closed-edges',
  count(*),
  bool_and(ST_IsClosed(geom) = (start_node = end_node))
FROM closed_polygon_tol.edge
WHERE edge_id > 0;
SELECT topology.DropTopology('closed_polygon_tol');

DROP FUNCTION runTest(text, geometry[], geometry, float8, bool);

-- Ticket #5886: a near miss on the second line must not let a later
-- node insertion move the first edge past it.
DO $$
DECLARE
  prec float8;
  tol float8;
  last_line geometry := 'LINESTRING(22.780038556871617 70.7049816061492, 22.789676156871618 70.7072799361492)';
BEGIN
  FOR prec, tol IN SELECT * FROM (VALUES (0.0, -1.0), (0.0, 0.0), (0.0000001, -1.0)) AS cases LOOP
    PERFORM topology.CreateTopology('t5886', 0, prec);
    PERFORM topology.TopoGeo_AddLineString('t5886',
      'LINESTRING(22.780107846871616 70.70515928614921, 22.779899976871615 70.7046262461492)');
    PERFORM topology.TopoGeo_AddLineString('t5886',
      'LINESTRING(22.79217056687162 70.70247684614921, 22.779969266871618 70.70480392614921, 22.780038556871617 70.7049816061492, 22.796764346871615 70.7044482361492)');
    PERFORM topology.TopoGeo_AddLineString('t5886', last_line, tol);
    IF EXISTS (SELECT FROM topology.ValidateTopology('t5886')) THEN
      RAISE EXCEPTION '#5886: invalid topology at precision % and tolerance %', prec, tol;
    END IF;
    PERFORM topology.DropTopology('t5886');
  END LOOP;
END
$$;

-- Ticket #5859: insert a ring that partly follows an existing edge.
DO $$
BEGIN
  PERFORM topology.CreateTopology('t5859', 4258, 0);
  PERFORM topology.TopoGeo_AddPolygon(
    't5859',
    ST_MakeEnvelope(10.5, 58.5, 12.5, 59.5, 4258),
    0
  );
  PERFORM topology.TopoGeo_AddLineString(
    't5859',
    '0102000020A2100000D50000004A8871FFD00A2740D9134F3F95814D401A2A34C7E70A27407FD37B6695814D405C8A3AA6F30A27405F02DA0678814D40F045A76D0A0B2740943B1C2E78814D40CE08ACEC130B2740C44863AE60814D4062C418B42A0B27406A0890D560814D4004A1C732340B27409A15D75549814D409A5C34FA4A0B274041D5037D49814D40C213E0594D0B2740F0F61A9D43814D40989C06CB1F0B2740A377C14E43814D4022B45B9B1E0B2740CBE6B53E46814D40F83C820CF10A27407E675CF045814D40AA0B833CF20A274056F8670043814D4014501675DB0A2740AF383BD942814D40C61E17A5DC0A274087C946E93F814D405CDA836CF30A27402E89731040814D4084912FCCF50A2740DDAA8A303A814D40DE6646930C0B2740846AB7573A814D40420448F30E0B2740348CCE7734814D409AD95EBA250B2740DA4BFB9E34814D403A79B549290B274062FE1DCF2B814D40CE342211400B274008BE4AF62B814D40F8EBCD70420B274029664C1626814D4050C1E437590B2740D025793D26814D40F0603BC75C0B274057D89B6D1D814D404A36528E730B2740FE97C8941D814D40E8D5A81D770B2740854AEBC414814D40362B7B8F490B274038CB917614814D40AC1326BF4A0B2740105C9D8611814D408E2465F8330B2740699C705F11814D407AF5BA57360B274019BE877F0B814D405C06FA901F0B274072FE5A580B814D4086BDA5F0210B274093A65C7805814D402CE88E290B0B2740EDE62F5105814D40A2D039590C0B2740C4773B6102814D4084E17892F50A27401EB80E3A02814D40FAC923C2F60A2740F6481A4AFF804D40DCDA62FBDF0A27404F89ED22FF804D4052C30D2BE10A2740271AF932FC804D4034D44C64CA0A2740805ACC0BFC804D40ACBCF793CB0A274058EBD71BF9804D4004920E5BE20A2740FFAA0443F9804D407C7AB98AE30A2740D73B1053F6804D404C14A8DF270B2740CA7A96C8F6804D40C2FC520F290B2740A20BA2D8F3804D401CD269D63F0B274049CBCEFFF3804D4092BA1406410B2740215CDA0FF1804D40B0A9D5CC570B2740C71B0737F1804D40DA60812C5A0B2740773D1E57EB804D40F84F42F3700B27401EFD4A7EEB804D402007EE52730B2740CD1E629EE5804D403EF6AE198A0B2740E56479C5E5804D40B4DE59498B0B2740BDF584D5E2804D40D2CD1A10A20B274063B5B1FCE2804D40FA84C66FA40B274013D7C81CDD804D4018748736BB0B2740BA96F543DD804D40905C3266BC0B274092270154DA804D40AE4BF32CD30B274038E72D7BDA804D409A1C498CD50B2740E808459BD4804D40B80B0A53EC0B27408EC871C2D4804D402EF4B482ED0B2740D7DF67D2D1804D404CE37549040C27407E9F94F9D1804D40C4CB2079050C27405630A009CF804D40A6DC5FB2EE0B2740AF7073E2CE804D401CC50AE2EF0B274087017FF2CB804D40FEDD1D8EAB0B2740223C0E7DCB804D4074C6C8BDAC0B27406B53048DC8804D4056D707F7950B2740530DED65C8804D403079B3B59A0B274024D705A6BC804D404C7048EF830B27407D17D97EBC804D40C458F31E850B274055A8E48EB9804D40E04F88586E0B2740AEE8B767B9804D40CE20DEB7700B27405E0ACF87B3804D40EC1773F1590B2740B74AA260B3804D4062001E215B0B27408FDBAD70B0804D406010C606000B2740F5DCFAD3AF804D40EA271BD7FE0A27401D4CEFC3B2804D40EA37C3BCA30A2740F3D32627B2804D40724F188DA20A27401C431B17B5804D40546057C68B0A27407583EEEFB4804D402CA9AB66890A2740C561D7CFBA804D400EBAEA9F720A27401FA2AAA8BA804D4098D13F70710A274047119F98BD804D407AE27EA95A0A2740A0517271BD804D40A05CD219570A2740199F4F41C6804D40826D1153400A274072DF221AC6804D40D09E10233F0A27409A4E170AC9804D40B0BFF741CD0927403C9D0C46C8804D404C22F6E1CA0927408C7BF525CE804D402E33351BB4092740E5BBC8FECD804D4014A6D9CAAB092740FEC5778EE2804D40F6B618049509274058064B67E2804D40F495BF4390092740F8C21C27EE804D40D6A6FE7C79092740C389DAFFED804D403623A71C77092740A2E1D8DFF3804D401834E655600927406DA896B8F3804D40C6E18DC55C092740E5F57388FC804D40E4D04E8C730927401B2FB6AFFC804D4080334D2C710927406B0D9F8F02814D409E220EF38709274012CDCBB602814D4050F10E2389092740EA5DD7C6FF804D40AAC625EA9F0927401F9719EEFF804D40F8F724BA9E09274047060EDE02814D4070BCFC47CC09274023FF7C2C03814D40228BFD77CD092740FB8F883C00814D407A60143FE4092740A24FB56300814D402C2F156FE50927407AE0C073FD804D404A1ED635FC09274020A0ED9AFD804D40AEBBD795FE092740D0C104BBF7804D40BC334878700A27402F730F7FF8804D40464B9D486F0A274057E2036FFB804D40BE0F75D69C0A2740A4615DBDFB804D400C4174A69B0A2740CCD051ADFE804D4064168B6DB20A2740020A94D4FE804D40B2478A3DB10A27402A7988C401814D40D0364B04C80A2740D138B5EB01814D40A87F9FA4C50A274021179ECB07814D400255B66BDC0A2740C8D6CAF207814D40DA9D0A0CDA0A274018B5B3D20D814D40327321D3F00A2740BF74E0F90D814D40A4E11B24E60A2740B7D68D6928814D40FEB632EBFC0A27405E96BA9028814D405E17DC5BF90A2740655DAD6031814D40CA5B6F94E20A27402F246B3931814D40A0A4C334E00A27400F7C691937814D4048CFAC6DC90A2740D94227F236814D40E431AB0DC70A2740B89A25D23C814D408A5C9446B00A27408361E3AA3C814D4026BF92E6AD0A2740D33FCC8A42814D40BA7AFFADC40A274009790EB242814D40E0F4521EC10A274081C6EB814B814D405CA862C87C0A2740FF0D500C4B814D40D2900DF87D0A2740D69E5B1C48814D40E4FF8969500A2740891F02CE47814D4096CE8A99510A274061B00DDE44814D4012829A430D0A2740DEF7716844814D40C4509B730E0A2740B6887D7841814D406C7B84ACF7092740814F3B5141814D401E4A85DCF809274058E046613E814D402EB9014ECB0927407CE7D7123E814D40E087027ECC0927405478E3223B814D40F2F67EEF9E092740787F74D43A814D40A4C57F1FA0092740501080E437814D404AF0685889092740A95053BD37814D40FCBE69888A09274081E15ECD34814D400E2EE6F95C092740A5E8EF7E34814D40FCE23C2A5E0927407D79FB8E31814D40A20D2663470927404740B96731814D4054DC2693480927401FD1C4772E814D40FA0610CC31092740EA9782502E814D40ACD510FC32092740C1288E602B814D4058EF3151AA0827402D3E41752A814D403253C84C97082740B030887459814D40C60E3514AE082740E569CA9B59814D40144034E4AC0827400DD9BE8B5C814D40AAFBA0ABC3082740431201B35C814D40BC464A7BC20827406B81F5A25F814D405002B742D9082740124122CA5F814D40644D6012D80827403AB016BA62814D40F808CDD9EE0827406FE958E162814D40E6BD230AF0082740477A64F15F814D407C7990D1060927407DB3A61860814D408EC439A105092740A5229B0863814D40B83B133033092740811B0A5763814D40066D120032092740A98AFE4666814D409A287FC748092740DFC3406E66814D40AE732897470927400733355E69814D40422F955E5E092740ADF2618569814D409060942E5D092740D66156756C814D40FCA42767460927402FA2294E6C814D400EF0D0364509274057111E3E6F814D40E85F5B51D3082740DB6CE8796E814D40FCAA0421D20827409255F26971814D40CC4CC7E8E808274038151F9171814D40DE9770B8E70827406084138174814D4044F59F4715092740CBF697CF74814D405640491714092740F4658CBF77814D40BC9D78A641092740D05EFB0D78814D40CEE8217640092740F8CDEFFD7A814D40A08AE43D570927409E8D1C257B814D40B2D58D0D56092740C7FC10157E814D401833BD9C83092740326F95637E814D40CA01BECC840927407B868B737B814D409AA380949B092740B0BFCD9A7B814D404C7281C49C0927408850D9AA78814D401C14448CB30927402F1006D278814D40CEE244BCB409274006A111E275814D40649EB183CB0927403CDA530976814D40B2CFB053CA092740644948F978814D40468B1D1BE10927400B09752079814D4094BC1CEBDF092740337869107C814D40665EDFB2F609274068B1AB377C814D40B48FDE82F50927409120A0277F814D40484B4B4A0C0A274037E0CC4E7F814D40E4AD49EA090A274088BEB52E85814D407A69B6B1200A2740BDF7F75585814D40305910A2260A274065521CA676814D40C4147D693D0A27409B8B5ECD76814D4076E37D993E0A2740731C6ADD73814D4046854061550A274019DC960474814D40F8534191560A2740F16CA21471814D408E0FAE586D0A2740982CCF3B71814D40DC40AD286C0A2740C09BC32B74814D4072FC19F0820A2740665BF05274814D40C02D19C0810A27401E44FA4277814D4090CFDB87980A2740C403276A77814D40DE00DB57970A2740EC721B5A7A814D4072BC471FAE0A2740933248817A814D40FCD39CEFAC0A2740BBA13C717D814D40928F09B7C30A2740626169987D814D40A29D5A97BC0A2740E27539388F814D40723F1D5FD30A27408835665F8F814D404A8871FFD00A2740D9134F3F95814D40'::geometry,
    0
  );
END
$$;

SELECT '#5859|target_edges|' || count(*)
FROM topology.TopoGeo_AddLineString(
  't5859',
  '0102000020A21000002D00000022E38E07B308274075265FD285814D40F48451CFC9082740AB5FA1F985814D40E239A8FFCA08274083F0AC0983814D40125236AD53092740A6540FF583814D4000078DDD54092740EF6B050581814D4094C2F9A46B09274024A5472C81814D40827750D56C092740FC35533C7E814D40B2D58D0D56092740C7FC10157E814D40A08AE43D570927409E8D1C257B814D40CEE8217640092740F8CDEFFD7A814D40BC9D78A641092740D05EFB0D78814D405640491714092740F4658CBF77814D4044F59F4715092740CBF697CF74814D40DE9770B8E70827406084138174814D40CC4CC7E8E808274038151F9171814D40FCAA0421D20827409255F26971814D40E85F5B51D3082740DB6CE8796E814D400EF0D0364509274057111E3E6F814D40FCA42767460927402FA2294E6C814D409060942E5D092740D66156756C814D40422F955E5E092740ADF2618569814D40AE732897470927400733355E69814D409A287FC748092740DFC3406E66814D40066D120032092740A98AFE4666814D40B83B133033092740811B0A5763814D408EC439A105092740A5229B0863814D407C7990D1060927407DB3A61860814D40E6BD230AF0082740477A64F15F814D40F808CDD9EE0827406FE958E162814D40644D6012D80827403AB016BA62814D405002B742D9082740124122CA5F814D40BC464A7BC20827406B81F5A25F814D40AAFBA0ABC3082740431201B35C814D40144034E4AC0827400DD9BE8B5C814D40C60E3514AE082740E569CA9B59814D403253C84C97082740B030887459814D40CAB06C5B91082740795C4E2468814D405E6CD922A8082740AE95904B68814D40AC9DD8F2A6082740D604853B6B814D40DCFB152B90082740A1CB42146B814D4098EF0CD987082740BAD5F1A37F814D406891CFA09E082740EF0E34CB7F814D407CDC78709D082740187E28BB82814D401098E537B40827404DB76AE282814D4022E38E07B308274075265FD285814D40'::geometry,
  0
);

SELECT '#5859|invalidities|' || count(*)
FROM topology.ValidateTopology('t5859');

DO $$
BEGIN
  PERFORM topology.DropTopology('t5859');
END
$$;

-- PR 1176 review: an exact self-intersection must not move onto a
-- nearby foreign isolated node.
CREATE FUNCTION review1176_self(p_tolerance float8) RETURNS text AS $$
DECLARE
  line geometry := 'LINESTRING(-1000000000000 0,1000000000000 0,0 -1,0 1)';
  r text;
BEGIN
  PERFORM topology.CreateTopology('review1176_self');
  PERFORM topology.ST_AddIsoNode('review1176_self', 0, 'POINT(0.001 0.001)');
  PERFORM topology.TopoGeo_AddLineString('review1176_self', line, p_tolerance);
  SELECT format('nodes %s|edges %s|line_kept %s|iso_kept %s|invalid %s',
    (SELECT count(*) FROM review1176_self.node),
    (SELECT count(*) FROM review1176_self.edge),
    (SELECT ST_Equals(ST_Union(geom), line) FROM review1176_self.edge),
    (SELECT count(*) FROM review1176_self.node
      WHERE geom = 'POINT(0.001 0.001)'::geometry AND containing_face IS NOT NULL),
    (SELECT count(*) FROM topology.ValidateTopology('review1176_self')))
  INTO r;
  PERFORM topology.DropTopology('review1176_self');
  RETURN r;
END
$$ LANGUAGE plpgsql;
SELECT 'review1176_self|tol 0|' || review1176_self(0);
SELECT 'review1176_self|tol 1e-6|' || review1176_self(1e-6);
DROP FUNCTION review1176_self(float8);

-- PR 1176 review: crossings of two close parallel edges stay distinct.
DO $$
BEGIN
  PERFORM topology.CreateTopology('review1176_edges');
  PERFORM topology.TopoGeo_AddLineString('review1176_edges',
    'LINESTRING(-1 -0.3333333333333333,1 0.3333333333333333)', 0);
  PERFORM topology.TopoGeo_AddLineString('review1176_edges',
    'LINESTRING(-1 -0.3323333333333333,1 0.3343333333333333)', 0);
  PERFORM topology.TopoGeo_AddLineString('review1176_edges',
    'LINESTRING(0.1 -1000000000000,0.1 1000000000000)', 0);
END
$$;
SELECT 'review1176_edges|' || (SELECT count(*) FROM review1176_edges.node)
  || '|' || (SELECT count(*) FROM review1176_edges.edge)
  || '|' || (SELECT count(*) FROM topology.ValidateTopology('review1176_edges'));
SELECT NULL FROM topology.DropTopology('review1176_edges');

-- PR 1176 review: a drifted crossing must not move onto the nearby
-- original endpoint of the crossed edge, nor onto a foreign node.
CREATE FUNCTION review1176_endpoint(p_iso boolean, p_tolerance float8) RETURNS text AS $$
DECLARE
  vline geometry := 'LINESTRING(0.1 -1000000000000,0.1 1000000000000)';
  vedges bigint[];
  r text;
BEGIN
  PERFORM topology.CreateTopology('review1176_ep');
  PERFORM topology.TopoGeo_AddLineString('review1176_ep',
    'LINESTRING(-1 -0.3333333333333333,0.102 0.034)', 0);
  IF p_iso THEN
    PERFORM topology.ST_AddIsoNode('review1176_ep', 0,
      'POINT(0.10001 0.03334333333333333)');
  END IF;
  SELECT array_agg(e) INTO vedges
    FROM topology.TopoGeo_AddLineString('review1176_ep', vline, p_tolerance) e;
  SELECT format('nodes %s|edges %s|crossing_degree %s|end_degree %s|iso_kept %s|line_kept %s|invalid %s',
    (SELECT count(*) FROM review1176_ep.node),
    (SELECT count(*) FROM review1176_ep.edge),
    (SELECT count(*) FROM review1176_ep.edge e, review1176_ep.node n
      WHERE n.node_id IN (e.start_node, e.end_node)
        AND ST_DWithin(n.geom, 'POINT(0.1 0.0333333333333333)', 1e-9)),
    (SELECT count(*) FROM review1176_ep.edge e, review1176_ep.node n
      WHERE n.node_id IN (e.start_node, e.end_node)
        AND n.geom = 'POINT(0.102 0.034)'::geometry),
    (SELECT count(*) FROM review1176_ep.node
      WHERE geom = 'POINT(0.10001 0.03334333333333333)'::geometry
        AND containing_face IS NOT NULL),
    -- every vertex of the inserted line stays on x = 0.1
    (SELECT max(abs(ST_X(dp.geom) - 0.1)) < 1e-9 AND min(ST_Y(dp.geom)) = -1e12 AND max(ST_Y(dp.geom)) = 1e12
       FROM review1176_ep.edge e, ST_DumpPoints(e.geom) dp
      WHERE e.edge_id IN (SELECT abs(x) FROM unnest(vedges) x)),
    (SELECT count(*) FROM topology.ValidateTopology('review1176_ep')))
  INTO r;
  PERFORM topology.DropTopology('review1176_ep');
  RETURN r;
END
$$ LANGUAGE plpgsql;
SELECT 'review1176_endpoint|tol 0|' || review1176_endpoint(false, 0);
SELECT 'review1176_endpoint|iso|tol 0|' || review1176_endpoint(true, 0);
SELECT 'review1176_endpoint|iso|tol 1e-6|' || review1176_endpoint(true, 1e-6);
DROP FUNCTION review1176_endpoint(boolean, float8);

-- PR 1176 review: an exact self-intersection of the input line must stay
-- a separate node from a nearby crossing with an existing edge on the
-- same input segment.
DO $$
BEGIN
  PERFORM topology.CreateTopology('review1176_selfx');
  PERFORM topology.TopoGeo_AddLineString('review1176_selfx',
    'LINESTRING(0.001 -0.0005,0.001 0.0005)', 0);
  PERFORM topology.TopoGeo_AddLineString('review1176_selfx',
    'LINESTRING(-1000000000000 0,1000000000000 0,0 -1,0 1)', 0);
END
$$;
SELECT 'review1176_selfx|nodes ' || (SELECT count(*) FROM review1176_selfx.node)
  || '|edges ' || (SELECT count(*) FROM review1176_selfx.edge)
  || '|self_node ' || (SELECT count(*) FROM review1176_selfx.node
                        WHERE ST_Equals(geom, 'POINT(0 0)'))
  || '|crossing_node ' || (SELECT count(*) FROM review1176_selfx.node
                            WHERE ST_Equals(geom, 'POINT(0.001 0)'))
  || '|invalid ' || (SELECT count(*) FROM topology.ValidateTopology('review1176_selfx'));
SELECT NULL FROM topology.DropTopology('review1176_selfx');

-- PR 1176 review: the crossing repair radius must not reach a foreign
-- isolated node next to the crossing.
DO $$
BEGIN
  PERFORM topology.CreateTopology('review1176_foreign');
  PERFORM topology.TopoGeo_AddLineString('review1176_foreign',
    'LINESTRING(-1 -0.3333333333333333,1 0.3333333333333333)', 0);
  PERFORM topology.ST_AddIsoNode('review1176_foreign', 0,
    'POINT(0.1000000000000004 0.03333333333333333)');
  PERFORM topology.TopoGeo_AddLineString('review1176_foreign',
    'LINESTRING(0.1 -1,0.1 1)', 0);
END
$$;
SELECT 'review1176_foreign|nodes ' || (SELECT count(*) FROM review1176_foreign.node)
  || '|edges ' || (SELECT count(*) FROM review1176_foreign.edge)
  || '|iso_face ' || (SELECT containing_face FROM review1176_foreign.node n
                       WHERE ST_Equals(n.geom, 'POINT(0.1000000000000004 0.03333333333333333)')
                         AND NOT EXISTS (SELECT 1 FROM review1176_foreign.edge e
                                          WHERE n.node_id IN (e.start_node, e.end_node)))
  || '|invalid ' || (SELECT count(*) FROM topology.ValidateTopology('review1176_foreign'));
SELECT NULL FROM topology.DropTopology('review1176_foreign');

-- #5722 nearly coincident edges: parallel copies of the first segment of
-- the original line, offset by d, 2d, ... (sign 1 above, -1 below), are
-- added as isolated edges before (pf) or after the line, optionally
-- reversed (rv), then a line crossing them all is added (ir: reversed).
-- Edge ends at the nodes there have equal or misordered rounded azimuths.
-- Every call must give a valid topology.  d = 2.3e-16 is the smallest
-- offset that moves every vertex of a copy at both scales.
CREATE FUNCTION multi5722(p_edges int, p_d float8, p_scale float8,
  p_parfirst bool, p_rev bool, p_insrev bool, p_sign float8, p_tol float8,
  p_max_edges int DEFAULT -1)
RETURNS text AS $$
DECLARE
  v_orig geometry := ST_Scale('LINESTRING(-11.968112622212203 0.651457829865329, 8.13909499443551 0.334122751124234, -11.964143711257549 0.31568377154268)'::geometry, p_scale, p_scale);
  v_ins geometry := ST_Scale('LINESTRING(-0.65145782986533 -11.968112622212203, -0.159231454672685 8.13973141470126)'::geometry, p_scale, p_scale);
  v_par geometry;
  v_before int;
  r text := '';
BEGIN
  PERFORM topology.CreateTopology('multi5722');
  IF NOT p_parfirst THEN
    PERFORM topology.TopoGeo_AddLineString('multi5722', v_orig);
    r := r || 'line invalid ' || (SELECT count(*) FROM topology.ValidateTopology('multi5722')) || '|';
  END IF;
  FOR i IN 1 .. p_edges - 1 LOOP
    v_par := ST_Translate(ST_LineSubstring(ST_MakeLine(ST_PointN(v_orig, 1), ST_PointN(v_orig, 2)), 0.05, 0.95),
      0, p_sign * i * p_d * p_scale);
    IF p_rev THEN v_par := ST_Reverse(v_par); END IF;
    PERFORM topology.ST_AddIsoEdge('multi5722',
      topology.ST_AddIsoNode('multi5722', NULL, ST_StartPoint(v_par)),
      topology.ST_AddIsoNode('multi5722', NULL, ST_EndPoint(v_par)),
      v_par);
  END LOOP;
  IF p_parfirst THEN
    PERFORM topology.TopoGeo_AddLineString('multi5722', v_orig);
    r := r || 'line invalid ' || (SELECT count(*) FROM topology.ValidateTopology('multi5722')) || '|';
  END IF;
  IF p_insrev THEN v_ins := ST_Reverse(v_ins); END IF;
  SELECT count(*) INTO v_before FROM multi5722.edge;
  PERFORM topology.TopoGeo_AddLineString('multi5722', v_ins, p_tol, p_max_edges);
  SELECT r || format('nodes %s|edges %s|added %s|invalid %s',
    (SELECT count(*) FROM multi5722.node),
    (SELECT count(*) FROM multi5722.edge),
    (SELECT count(*) FROM multi5722.edge) - v_before,
    (SELECT count(*) FROM topology.ValidateTopology('multi5722')))
  INTO r;
  PERFORM topology.DropTopology('multi5722');
  RETURN r;
END
$$ LANGUAGE plpgsql;
SELECT format('#5722|multi|edges %s|d %s|scale %s|pf %s|rv %s|ir %s|sign %s|tol %s|%s',
    n, d, s, pf, rv, ir, sg, t, multi5722(n, d, s, pf, rv, ir, sg, t))
  FROM (VALUES
    (2, 1e-15::float8, 1::float8, false, false, false, 1, -1),
    (3, 2.3e-16, 1e6, false, false, false, 1, -1),
    (3, 2e-15, 1, false, true, false, -1, -1),
    (2, 1e-15, 1e6, false, true, true, -1, -1),
    (3, 1e-15, 1e6, true, false, false, 1, -1),
    (2, 2.3e-16, 1, false, false, false, -1, 0),
    (4, 2.3e-16, 1, true, false, true, 1, 0),
    (4, 1e-15, 1, false, false, true, 1, 0)
  ) v(n, d, s, pf, rv, ir, sg, t)
  ORDER BY 1;
-- max_edges must count only actually inserted edges: crossing inserts 5 edges
SELECT '#5722|max_edges=4', multi5722(3, 2e-15, 1, true, false, false, -1, -1, 4);
SELECT '#5722|max_edges=5', multi5722(3, 2e-15, 1, true, false, false, -1, -1, 5);
DROP FUNCTION multi5722(int, float8, float8, bool, bool, bool, float8, float8, int);

-- #5931: co-snapping multiple within-tolerance parallel edges during node/edge split
DO $$
BEGIN
  PERFORM topology.CreateTopology('t5931_syn');
  PERFORM topology.TopoGeo_AddLineString('t5931_syn',
    'LINESTRING(10 60, 10.5 60, 11 60)', 0);
  PERFORM topology.TopoGeo_AddLineString('t5931_syn',
    'LINESTRING(10 60, 10.5 60.0000000000004, 11 60)', 0);
  PERFORM topology.TopoGeo_AddLineString('t5931_syn',
    'LINESTRING(10.5 59, 10.5 60.0000000000004, 10.5 61)', 0);
END
$$;
SELECT '#5931|syn|nodes ' || (SELECT count(*) FROM t5931_syn.node)
  || '|edges ' || (SELECT count(*) FROM t5931_syn.edge)
  || '|invalid ' || (SELECT count(*) FROM topology.ValidateTopology('t5931_syn'));
SELECT NULL FROM topology.DropTopology('t5931_syn');

DO $$
BEGIN
  PERFORM topology.CreateTopology('t5931_real', 4258, 0);
  PERFORM topology.TopoGeo_AddLineString('t5931_real',
    '0102000020A2100000060000000F25641B13712540840548443FD54D40E14B233D18712540D010548E3FD54D401988DCE91A712540564E7AE33FD54D405C9431521C7125409C6CC44840D54D40A9C369F81C712540515060D740D54D403A81E4F01C712540C4A8E54341D54D40', 0);
  PERFORM topology.TopoGeo_AddLineString('t5931_real',
    '0102000020A210000007000000333D0E581C7125403FE2457042D54D40DD85E3F01C7125400C95E74341D54D404BC868F81C7125409A3C62D740D54D40FE9830521C712540E658C64840D54D40BD8CDBE91A7125409C3A7CE33FD54D40D184313D18712540E51C568E3FD54D400F25641B13712540840548443FD54D40', 0);
  PERFORM topology.TopoGeo_AddLineString('t5931_real',
    '0102000020A21000001C000000FA6732A80871254036FF1E253FD54D40703B276B067125400248771F3FD54D40F7E3819C04712540685F45293FD54D408826492203712540EEBF12383FD54D40CE135B5C027125403974924E3FD54D406F31BAA8017125408D3E49A13FD54D40C6C9752A047125401930FFF540D54D40562D08B9067125401B679D1A43D54D4044FE694D08712540C500DF7344D54D4068068E7408712540C77ABB1545D54D400F20CFB60A712540A46004A945D54D40DFA821010D7125401EAC6CEF45D54D4044C0730E107125407AFA061146D54D40F8C8DF1B1271254046A8D61646D54D40DD9710C01471254062DA900846D54D40CD14CAF5167125403BF372CD45D54D40AAE70DB118712540297C288245D54D4092F515B019712540FD1C63EB44D54D407F6C61441B7125407E18F9C443D54D409A5A0A581C7125407F7A447042D54D403F9CE9F01C712540C9A0E54341D54D4037C572F81C712540E37C60D740D54D4072F931521C712540DEC0C44840D54D40B83DDFE91A7125403A847BE33FD54D404DEC363D18712540B433548E3FD54D40E0E7601B137125404CB247443FD54D4096113AD30A71254053F3142A3FD54D40FA6732A80871254036FF1E253FD54D40', 0);
END
$$;
SELECT '#5931|real|edges ' || (SELECT count(*) FROM t5931_real.edge)
  || '|invalid ' || (SELECT count(*) FROM topology.ValidateTopology('t5931_real'));
SELECT NULL FROM topology.DropTopology('t5931_real');

-- #5930: exact noding near adjacent parallel edge without heuristic snapping
DO $$
BEGIN
  PERFORM topology.CreateTopology('t5930_exact');
  PERFORM topology.TopoGeo_AddLineString('t5930_exact',
    'LINESTRING(10 60, 11 60)', 0);
  PERFORM topology.TopoGeo_AddLineString('t5930_exact',
    'LINESTRING(10 60.00000000001, 11 60.00000000001)', 0);
  PERFORM topology.TopoGeo_AddLineString('t5930_exact',
    'LINESTRING(10.5 59.9999999, 10.5 60.0000001)', 0);
END
$$;
SELECT '#5930|exact|nodes ' || (SELECT count(*) FROM t5930_exact.node)
  || '|edges ' || (SELECT count(*) FROM t5930_exact.edge)
  || '|invalid ' || (SELECT count(*) FROM topology.ValidateTopology('t5930_exact'));
SELECT NULL FROM topology.DropTopology('t5930_exact');

-- #5930: re-split moved component when endpoint snapping induces an edge crossing
DO $$
BEGIN
  PERFORM topology.CreateTopology('t5930_drift');
  PERFORM topology.ST_AddIsoNode('t5930_drift', 0, 'POINT(10 60)');
  PERFORM topology.TopoGeo_AddLineString('t5930_drift',
    'LINESTRING(10.2 60, 10.8 60)', 0);
  PERFORM topology.TopoGeo_AddLineString('t5930_drift',
    'LINESTRING(10.00000000000001 60.00000000000002, 11 59.99999999999999)', 0);
END
$$;
SELECT '#5930|drift|nodes ' || (SELECT count(*) FROM t5930_drift.node)
  || '|edges ' || (SELECT count(*) FROM t5930_drift.edge)
  || '|invalid ' || (SELECT count(*) FROM topology.ValidateTopology('t5930_drift'));
SELECT NULL FROM topology.DropTopology('t5930_drift');

-- PR 1296 review: max_edges must count edges already created before split_pieces
SELECT NULL FROM topology.CreateTopology('review1296');
SELECT NULL FROM topology.TopoGeo_AddLineString('review1296', 'LINESTRING(10.9 60,11.1 60)', 0);
SELECT NULL FROM topology.TopoGeo_AddLineString('review1296', 'LINESTRING(9.9 60.5,10.000000000000002 60.5)', 0);
SELECT topology.TopoGeo_AddLineString('review1296', 'LINESTRING(9 61,11 60.00000000000002)', 0, 2);
SELECT 'review1296|after_max2|edges ' || count(*) FROM review1296.edge;
SELECT 'review1296|max3|added ' || count(*)
  FROM topology.TopoGeo_AddLineString('review1296', 'LINESTRING(9 61,11 60.00000000000002)', 0, 3);
SELECT 'review1296|after_max3|edges ' || count(*)
  || '|invalid ' || (SELECT count(*) FROM topology.ValidateTopology('review1296'))
  FROM review1296.edge;
SELECT NULL FROM topology.DropTopology('review1296');

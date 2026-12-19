\set VERBOSITY terse
set client_min_messages to WARNING;

select NULL FROM createtopology('tt', 4326);

-- layer 1 is PUNTUAL
CREATE TABLE tt.f_point(lbl text primary key);
SELECT NULL FROM AddTopoGeometryColumn('tt', 'tt', 'f_point', 'g', 'POINT');

-- layer 2 is HIERARCHICAL PUNTUAL
CREATE TABLE tt.f_hier_point(lbl text primary key);
SELECT NULL FROM AddTopoGeometryColumn('tt', 'tt', 'f_hier_point', 'g', 'POINT', 1);

-- populate base
INSERT INTO tt.f_point(lbl,g)
SELECT
  x::text||y::text,
  topology.toTopoGeom(
    ST_Point(x,y,4326),
    'tt',
    layer_id(findLayer('tt','f_point', 'g'))
  )
FROM generate_series(50,60, 10) AS x
CROSS JOIN generate_series(70,90, 20) AS y;

-- populate hierarchy, cast
INSERT INTO  tt.f_hier_point(lbl, g)
SELECT
  format('bycast:%s', left(f.lbl,2)),
  createTopoGeom(
    'tt',
    1,
    layer_id(findLayer('tt','f_hier_point', 'g')),
    TopoElementArray_agg( f.g::topology.topoelement ORDER BY f.lbl)
  )
FROM  tt.f_point AS f
GROUP BY left(f.lbl,2);

-- using FUNCTION

-- populate hierarchy
INSERT INTO  tt.f_hier_point(lbl, g)
SELECT
  format('byfunc:%s', right(f.lbl,2)),
  createTopoGeom(
    'tt',
    1,
    layer_id(findLayer('tt','f_hier_point', 'g')),
    TopoElementArray_agg( f.g::topology.topoelement ORDER BY f.lbl)
  )
FROM  tt.f_point AS f
GROUP BY right(f.lbl,2);

SELECT 't1', lbl, ST_AsText(g::geometry)
FROM tt.f_hier_point
ORDER BY lbl;

SELECT 't5933.explicit', id(topology.CreateTopoGeom(
  'tt',
  1,
  layer_id(findLayer('tt','f_hier_point', 'g')),
  (SELECT g::topology.TopoElement FROM tt.f_point WHERE lbl = '5090'),
  5933
));

SELECT 't5933.implicit', ST_AsText(
  topology.CreateTopoGeom(
    'tt',
    1,
    layer_id(findLayer('tt','f_hier_point', 'g')),
    (SELECT g::topology.TopoElement FROM tt.f_point WHERE lbl = '5070')
  )::geometry
);

SELECT 't5933.malformed', topology.CreateTopoGeom(
  'tt',
  1,
  layer_id(findLayer('tt','f_hier_point', 'g')),
  ARRAY[1,2,3]::topology.TopoElementArray
);

SELECT 't5933.malformed_one', topology.CreateTopoGeom(
  'tt',
  1,
  layer_id(findLayer('tt','f_hier_point', 'g')),
  ARRAY[1]::topology.TopoElementArray
);

SELECT 't5933.null_elem', topology.CreateTopoGeom(
  'tt',
  1,
  layer_id(findLayer('tt','f_hier_point', 'g')),
  ARRAY[NULL::bigint, 1]
);

SELECT 't5933.null_elem_2d', topology.CreateTopoGeom(
  'tt',
  1,
  layer_id(findLayer('tt','f_hier_point', 'g')),
  '{{1,1},{NULL,1}}'::topology.TopoElementArray
);

SELECT 't5933.null_create', topology.CreateTopoGeom(
  'tt',
  1,
  layer_id(findLayer('tt','f_hier_point', 'g')),
  NULL::topology.TopoElementArray
) IS NULL;

SELECT 't5933.empty_array', ST_IsEmpty(
  topology.CreateTopoGeom(
    'tt',
    1,
    layer_id(findLayer('tt','f_hier_point', 'g')),
    '{}'::topology.TopoElementArray
  )::geometry
);

SELECT 't5932.constructor', topology.TopoElementArray(
  (SELECT g::topology.TopoElement FROM tt.f_point WHERE lbl = '5070')
) = ARRAY[ARRAY[
  (SELECT id(g) FROM tt.f_point WHERE lbl = '5070'),
  layer_id(findLayer('tt', 'f_point', 'g'))::bigint
]]::topology.TopoElementArray;

SELECT 't5932.explicit_bigint', topology.TopoElementArray(
  ARRAY[101::bigint, 2]::topology.TopoElement
);

SELECT 't5932.null_constructor', topology.TopoElementArray(NULL::topology.TopoElement) IS NULL;

SELECT 't5932.domain_cast_ndims',
  pg_catalog.array_ndims(
    (SELECT g::topology.TopoElement FROM tt.f_point WHERE lbl = '5070')::topology.TopoElementArray
  ),
  pg_catalog.array_ndims(
    topology.TopoElementArray((SELECT g::topology.TopoElement FROM tt.f_point WHERE lbl = '5070'))
  );

SELECT 't5932.domain_cast_create', ST_AsText(
  topology.CreateTopoGeom(
    'tt',
    1,
    layer_id(findLayer('tt', 'f_hier_point', 'g')),
    (SELECT g::topology.TopoElement FROM tt.f_point WHERE lbl = '5070')::topology.TopoElementArray
  )::geometry
);

SELECT 't5932.domain_cast_append_create', ST_AsText(
  topology.CreateTopoGeom(
    'tt',
    1,
    layer_id(findLayer('tt', 'f_hier_point', 'g')),
    topology.TopoElementArray_append(
      (SELECT g::topology.TopoElement FROM tt.f_point WHERE lbl = '5070')::topology.TopoElementArray,
      (SELECT g::topology.TopoElement FROM tt.f_point WHERE lbl = '6070')
    )
  )::geometry
);

PREPARE t5932_prep AS SELECT 't5932.prepared', topology.TopoElementArray($1);
EXECUTE t5932_prep('{101,2}');
DEALLOCATE t5932_prep;

PREPARE t5933_prep(varchar, integer, integer, topology.TopoElement) AS
  SELECT 't5933.prepared', ST_AsText(topology.CreateTopoGeom($1, $2, $3, $4)::geometry);
EXECUTE t5933_prep('tt', 1, 2, '{2,1}');
DEALLOCATE t5933_prep;

DO $$
DECLARE
  element topology.TopoElement;
  shifted bigint[];
  geom_text text;
BEGIN
  SELECT g::topology.TopoElement INTO element
  FROM tt.f_point WHERE lbl = '5070';
  shifted := array_fill(0::bigint, ARRAY[2], ARRAY[0]);
  shifted[0] := element[1];
  shifted[1] := element[2];
  geom_text := ST_AsText(topology.CreateTopoGeom(
    'tt', 1, layer_id(findLayer('tt','f_hier_point', 'g')),
    shifted::topology.TopoElementArray
  )::geometry);
  IF geom_text != 'MULTIPOINT((50 70))' THEN
    RAISE EXCEPTION 'Unexpected shifted TopoGeom geometry: %', geom_text;
  END IF;
END
$$;

SELECT NULL FROM pg_catalog.set_config(
  'postgis_test.saved_search_path',
  pg_catalog.current_setting('search_path'),
  false
);
SET search_path = '';
SELECT 't5932.restricted_search_path', topology.TopoElementArray(
  (SELECT g::topology.TopoElement FROM tt.f_point WHERE lbl = '5070')
) = ARRAY[ARRAY[
  (SELECT (g).id FROM tt.f_point WHERE lbl = '5070'),
  (topology.findLayer('tt', 'f_point', 'g')).layer_id::bigint
]]::topology.TopoElementArray;
SELECT 't5933.restricted_search_path', (
  topology.CreateTopoGeom(
    'tt',
    1,
    (topology.findLayer('tt', 'f_hier_point', 'g')).layer_id,
    (SELECT g::topology.TopoElement FROM tt.f_point WHERE lbl = '5070'),
    5940
  )
).id;
SELECT NULL FROM pg_catalog.set_config(
  'search_path',
  pg_catalog.current_setting('postgis_test.saved_search_path'),
  false
);

-- Cleanup
SELECT NULL FROM topology.DropTopology('tt');

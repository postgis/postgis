set client_min_messages to WARNING;

SELECT 1, topology.TopoElementArray_agg('{1,3}'::topology.TopoElement);

SELECT 2, topology.TopoElementArray_agg(e) from (
  VALUES ('{4,1}'::TopoElement),
         ('{5,2}')
) as foo(e);

-- See https://trac.osgeo.org/postgis/ticket/3372
SELECT 3, topology.TopoElementArray_agg(e) from (
  SELECT '{4,1}'::TopoElement WHERE false
) as foo(e);

-- See https://trac.osgeo.org/postgis/ticket/5932
SELECT 4, topology.TopoElementArray_append(
  ARRAY[1, 2]::topology.TopoElement::topology.TopoElementArray,
  '{3,4}'::topology.TopoElement
);
SELECT 5, topology.TopoElementArray_append(
  '{}'::topology.TopoElementArray,
  '{3,4}'::topology.TopoElement
);
SELECT 6, topology.TopoElementArray_append(
  NULL::topology.TopoElementArray,
  '{3,4}'::topology.TopoElement
);
SELECT 7, topology.TopoElementArray_append(
  NULL::topology.TopoElementArray,
  NULL::topology.TopoElement
) IS NULL;
SELECT 8, topology.TopoElementArray_append(
  '{{1,2}}'::topology.TopoElementArray,
  NULL::topology.TopoElement
);
SELECT 9, topology.TopoElementArray_append(
  '{1,2}'::topology.TopoElementArray,
  NULL::topology.TopoElement
);
SELECT 10, topology.TopoElementArray_append(
  '[0:1]={1,2}'::topology.TopoElementArray,
  '{3,4}'::topology.TopoElement
);
SELECT 11, topology.TopoElementArray_append(
  '{1,2,3}'::topology.TopoElementArray,
  '{4,5}'::topology.TopoElement
);
SELECT 12, topology.TopoElementArray_agg(e) FROM (
  VALUES (NULL::topology.TopoElement),
         ('{4,1}'::topology.TopoElement),
         (NULL::topology.TopoElement),
         ('{5,2}'::topology.TopoElement)
) AS foo(e);

SELECT NULL FROM pg_catalog.set_config(
  'postgis_test.saved_search_path',
  pg_catalog.current_setting('search_path'),
  false
);
SET search_path = '';
SELECT 13, topology.TopoElementArray_append(
  '{1,2}'::topology.TopoElement::topology.TopoElementArray,
  '{3,4}'::topology.TopoElement
);
SELECT NULL FROM pg_catalog.set_config(
  'search_path',
  pg_catalog.current_setting('postgis_test.saved_search_path'),
  false
);

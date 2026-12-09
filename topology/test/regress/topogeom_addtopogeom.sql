\set VERBOSITY terse
set client_min_messages to WARNING;


--------------------------------------------------------
-- See https://trac.osgeo.org/postgis/ticket/4851
--------------------------------------------------------

select NULL FROM createtopology('tt');

-- Create simple puntal layer (will be layer 1)
CREATE TABLE tt.f_puntal(id serial);
SELECT 'simple_puntual_layer', AddTopoGeometryColumn('tt', 'tt', 'f_puntal','g','POINT');

-- Create a lineal layer (will be layer 2)
CREATE TABLE tt.f_lineal(id serial);
SELECT 'simple_lineal_layer', AddTopoGeometryColumn('tt', 'tt', 'f_lineal','g','LINE');

-- Create an areal layer (will be layer 3)
CREATE TABLE tt.f_areal(id serial);
SELECT 'simple_areal_layer', AddTopoGeometryColumn('tt', 'tt', 'f_areal','g','POLYGON');

-- Create a collection layer (will be layer 4)
CREATE TABLE tt.f_coll(id serial);
SELECT 'simple_collection_layer', AddTopoGeometryColumn('tt', 'tt', 'f_coll','g','COLLECTION');

-- Create a hierarchical puntal layer (will be layer 5)
CREATE TABLE tt.f_hier_puntal(id serial);
SELECT 'hierarchical_puntual_layer', AddTopoGeometryColumn('tt', 'tt', 'f_hier_puntal','g','POINT', 1);

INSERT INTO tt.f_puntal(g) VALUES
  (toTopoGeom('POINT(1 1)'::geometry, 'tt', 1)),
  (toTopoGeom('POINT(0 0)'::geometry, 'tt', 1)),
  (topology.CreateTopoGeom('tt', 1, 1));

INSERT INTO tt.f_hier_puntal(g)
SELECT topology.CreateTopoGeom('tt', 1, 5, ARRAY[ARRAY[id(g), layer_id(g)]]::topology.TopoElementArray)
FROM tt.f_puntal
WHERE id IN (1, 2);

-- point to point
SELECT 'tg2tg.poi2poi', ST_AsText(TopoGeom_addTopoGeom(
    toTopoGeom('POINT(1 1)', 'tt', 1),
    toTopoGeom('POINT(0 0)', 'tt', 1)
));

-- point to mixed
SELECT 'tg2tg.poi2mix', ST_AsText(TopoGeom_addTopoGeom(
    toTopoGeom('LINESTRING(1 1, 0 0)', 'tt', 4),
    toTopoGeom('POINT(0 0)', 'tt', 1)
));

-- line to line
SELECT 'tg2tg.lin2lin', ST_AsText(TopoGeom_addTopoGeom(
    toTopoGeom('LINESTRING(0 1, 2 1)', 'tt', 2),
    toTopoGeom('LINESTRING(0 0, 2 0)', 'tt', 2)
));

-- line to mixed
SELECT 'tg2tg.lin2mix', ST_AsText(TopoGeom_addTopoGeom(
    toTopoGeom('POINT(0 0)', 'tt', 4),
    toTopoGeom('LINESTRING(0 0, 2 0)', 'tt', 2)
));

-- A stale copy of the target, whose reference to the source edge another
-- call has already added, still gets the type of everything it now holds
CREATE TEMP TABLE stale_add AS
SELECT toTopoGeom('POINT(9 9)', 'tt', 4) tgt,
       toTopoGeom('LINESTRING(9 0, 9 1)', 'tt', 2) src;
CREATE TEMP TABLE stale_add_first AS
SELECT TopoGeom_addTopoGeom(tgt, src) g FROM stale_add;
CREATE TEMP TABLE stale_add_second AS
SELECT TopoGeom_addTopoGeom(tgt, src) g FROM stale_add;
SELECT 'tg2tg.stale_copy', (a.g).type, (b.g).type, ST_AsText(b.g::geometry)
FROM stale_add_first a, stale_add_second b;
-- Same when the stale call also adds an element of its own
CREATE TEMP TABLE stale_add_partial AS
SELECT TopoGeom_addTopoGeom(tgt,
  toTopoGeom('GEOMETRYCOLLECTION(LINESTRING(9 0, 9 1), POINT(11 11))', 'tt', 4)) g
FROM stale_add;
SELECT 'tg2tg.stale_copy_partial', (g).type, ST_AsText(g::geometry)
FROM stale_add_partial;

-- poly to poly
SELECT 'tg2tg.pol2pol', ST_AsText(ST_Simplify(ST_Normalize(TopoGeom_addTopoGeom(
    toTopoGeom(ST_MakeEnvelope(0,10,20,10), 'tt', 3),
    toTopoGeom(ST_MakeEnvelope(0,0,10,10), 'tt', 3)
)::geometry), 0));

-- poly to mixed
SELECT 'tg2tg.pol2pol', ST_AsText(ST_Simplify(ST_Normalize(TopoGeom_addTopoGeom(
    toTopoGeom(ST_MakePoint(0,0), 'tt', 4),
    toTopoGeom(ST_MakeEnvelope(0,0,10,10), 'tt', 4)
)::geometry), 0));

-- Opposite signed references to one edge keep the first argument's direction.
INSERT INTO tt.f_lineal(g)
VALUES (toTopoGeom('LINESTRING(200 0,201 0)'::geometry, 'tt', 2));
INSERT INTO tt.f_lineal(g)
SELECT CreateTopoGeom('tt', 2, 2,
  ARRAY[ARRAY[-r.element_id, r.element_type]]::topology.TopoElementArray)
FROM tt.f_lineal f
JOIN tt.relation r ON r.topogeo_id = id(f.g) AND r.layer_id = layer_id(f.g)
WHERE f.id = 1;
CREATE TEMP TABLE signed_edge_union AS
  SELECT topology.ST_Union(a.g, b.g) AS g, a.g AS first_input, b.g AS second_input
  FROM tt.f_lineal a CROSS JOIN tt.f_lineal b
  WHERE a.id = 1 AND b.id = 2;
SELECT
  'st_union.signed_edge',
  (SELECT count(*) FROM tt.relation r
   WHERE r.topogeo_id = id(u.g) AND r.layer_id = layer_id(u.g)),
  -- Edge IDs depend on earlier tests, so compare them instead of printing:
  -- the result has the first input's edge, the second input its reverse
  (SELECT array_agg(r.element_id ORDER BY r.element_id) FROM tt.relation r
   WHERE r.topogeo_id = id(u.g) AND r.layer_id = layer_id(u.g))
  = (SELECT array_agg(r.element_id ORDER BY r.element_id) FROM tt.relation r
   WHERE r.topogeo_id = id(u.first_input) AND r.layer_id = layer_id(u.first_input)),
  (SELECT array_agg(-r.element_id ORDER BY r.element_id) FROM tt.relation r
   WHERE r.topogeo_id = id(u.second_input) AND r.layer_id = layer_id(u.second_input))
  = (SELECT array_agg(r.element_id ORDER BY r.element_id) FROM tt.relation r
   WHERE r.topogeo_id = id(u.first_input) AND r.layer_id = layer_id(u.first_input)),
  (SELECT array_agg(sign(r.element_id)) FROM tt.relation r
   WHERE r.topogeo_id = id(u.g) AND r.layer_id = layer_id(u.g)),
  ST_Length(u.g::geometry),
  ST_IsSimple(u.g::geometry),
  (SELECT r.element_id = first_r.element_id
   FROM tt.relation r
   JOIN tt.relation first_r ON first_r.topogeo_id = id(u.first_input)
     AND first_r.layer_id = layer_id(u.first_input)
   WHERE r.topogeo_id = id(u.g) AND r.layer_id = layer_id(u.g))
FROM signed_edge_union u;

-- Inputs that reference an edge in both directions still give one edge:
-- the first input's direction when it has only one, else the positive one.
INSERT INTO tt.f_lineal(g)
SELECT CreateTopoGeom('tt', 2, 2,
  ARRAY[ARRAY[r.element_id, 2], ARRAY[-r.element_id, 2]]::topology.TopoElementArray)
FROM tt.f_lineal f
JOIN tt.relation r ON r.topogeo_id = id(f.g) AND r.layer_id = layer_id(f.g)
WHERE f.id = 1;
CREATE TEMP TABLE both_directions_union AS
SELECT a.id AS a_id, b.id AS b_id, topology.ST_Union(a.g, b.g) AS g
FROM tt.f_lineal a, tt.f_lineal b
WHERE (a.id, b.id) IN ((3, 3), (1, 3), (2, 3), (3, 2));
SELECT 'st_union.both_directions', a_id, b_id,
  (SELECT array_agg(sign(r.element_id)) FROM tt.relation r
   WHERE r.topogeo_id = id(u.g) AND r.layer_id = layer_id(u.g)),
  ST_Length(u.g::geometry)
FROM both_directions_union u
ORDER BY a_id, b_id;
DROP TABLE both_directions_union;

-- A simple source cannot be added to a hierarchical target.
DO $$
BEGIN
  PERFORM topology.TopoGeom_addTopoGeom(
    (SELECT g FROM tt.f_hier_puntal WHERE id = 1),
    (SELECT g FROM tt.f_puntal WHERE id = 2));
  RAISE EXCEPTION 'expected hierarchy mismatch to be rejected';
EXCEPTION WHEN OTHERS THEN
  IF SQLERRM != 'Cannot add components of non-hierarchical TopoGeometry to a hierarchical TopoGeometry' THEN
    RAISE;
  END IF;
  RAISE NOTICE 'hierarchy mismatch rejected';
END
$$;

WITH unioned AS (
  SELECT topology.ST_Union(a.g, b.g) AS g, a.g AS a, b.g AS b
  FROM tt.f_puntal a, tt.f_puntal b
  WHERE a.id = 1 AND b.id = 2
)
SELECT 'st_union.poi2poi',
  ST_AsText(g),
  id(g) NOT IN (id(a), id(b)),
  GetTopoGeomElementArray(a),
  GetTopoGeomElementArray(b)
FROM unioned;

SELECT 'st_union.null', topology.ST_Union(NULL::topology.TopoGeometry, g) IS NULL
FROM tt.f_puntal
WHERE id = 1;

SELECT NULL FROM topology.CreateTopology('tt_z', 4326, 0, true);
CREATE TABLE tt.f_z(id serial);
SELECT NULL FROM topology.AddTopoGeometryColumn('tt_z', 'tt', 'f_z', 'g', 'POINT');
INSERT INTO tt.f_z(g) VALUES
  (toTopoGeom('SRID=4326;POINT Z(1 1 4)'::geometry, 'tt_z', 1)),
  (toTopoGeom('SRID=4326;POINT Z(0 0 6)'::geometry, 'tt_z', 1));
SELECT 'st_union.zm', ST_AsText(topology.ST_Union(a.g, b.g)::geometry)
FROM tt.f_z a, tt.f_z b WHERE a.id = 1 AND b.id = 2;

WITH unioned AS (
  SELECT topology.ST_Union(a.g, a.g) AS g, a.g AS a
  FROM tt.f_puntal a
  WHERE a.id = 1
)
SELECT 'st_union.same_input',
  ST_AsText(g),
  id(g) != id(a),
  GetTopoGeomElementArray(a)
FROM unioned;

INSERT INTO tt.f_coll(g)
VALUES
  (topology.TopoGeom_addTopoGeom(topology.CreateTopoGeom('tt', 4, 4),
    toTopoGeom('POINT(2 2)'::geometry, 'tt', 1))),
  (topology.TopoGeom_addTopoGeom(topology.CreateTopoGeom('tt', 4, 4),
    toTopoGeom('LINESTRING(2 0, 3 0)'::geometry, 'tt', 2)));

SELECT 'st_union.collection',
  ST_AsText(topology.ST_Union(a.g, b.g)::geometry)
FROM tt.f_coll a, tt.f_coll b
WHERE a.id = 1 AND b.id = 2;

WITH unioned AS (
  SELECT topology.ST_Union(a.g, b.g) AS g, a.g AS a, b.g AS b
  FROM tt.f_puntal a, tt.f_puntal b
  WHERE a.id = 3 AND b.id = 1
)
SELECT 'st_union.empty_poi',
  ST_AsText(g),
  id(g) NOT IN (id(a), id(b)),
  GetTopoGeomElementArray(a),
  GetTopoGeomElementArray(b)
FROM unioned;

SELECT 'st_union.empty_second',
  ST_AsText(topology.ST_Union(a.g, b.g)::geometry)
FROM tt.f_puntal a, tt.f_puntal b WHERE a.id = 1 AND b.id = 3;

SELECT 'st_union.both_empty',
  ST_AsText(topology.ST_Union(a.g, b.g)::geometry)
FROM tt.f_puntal a, tt.f_puntal b WHERE a.id = 3 AND b.id = 3;

-- Points built by toTopoGeom into a collection layer keep type 1, and so
-- does their union, which the collection column's check rejects
CREATE TEMP TABLE coll_points AS
SELECT toTopoGeom('POINT(7 7)'::geometry, 'tt', 4) a,
       toTopoGeom('POINT(8 8)'::geometry, 'tt', 4) b;
CREATE TEMP TABLE coll_points_union AS
SELECT topology.ST_Union(a, b) u FROM coll_points;
SELECT 'st_union.collection_layer_points', type(u), layer_id(u), ST_AsText(u::geometry)
FROM coll_points_union;
CREATE FUNCTION pg_temp.store_coll_points_union() RETURNS text AS $$
BEGIN
  INSERT INTO tt.f_coll(g) SELECT u FROM coll_points_union;
  RETURN 'stored';
EXCEPTION WHEN check_violation THEN
  RETURN SQLSTATE;
END
$$ LANGUAGE plpgsql;
SELECT 'st_union.collection_layer_points_column', pg_temp.store_coll_points_union();

INSERT INTO tt.f_hier_puntal(g)
SELECT topology.ST_Union(a.g, b.g)
FROM tt.f_hier_puntal a, tt.f_hier_puntal b
WHERE a.id = 1 AND b.id = 2;

SELECT 'st_union.hier_poi2poi',
  ST_AsText(u.g),
  id(u.g) NOT IN (id(a.g), id(b.g)),
  (SELECT topology.TopoElementArray_agg(ARRAY[element_id, element_type]
    ORDER BY element_id, element_type)
   FROM tt.relation
   WHERE topogeo_id = id(u.g)
     AND layer_id = layer_id(u.g)),
  (SELECT topology.TopoElementArray_agg(ARRAY[element_id, element_type])
   FROM tt.relation
   WHERE topogeo_id = id(a.g)
     AND layer_id = layer_id(a.g)),
  (SELECT topology.TopoElementArray_agg(ARRAY[element_id, element_type])
   FROM tt.relation
   WHERE topogeo_id = id(b.g)
     AND layer_id = layer_id(b.g))
FROM tt.f_hier_puntal u, tt.f_hier_puntal a, tt.f_hier_puntal b
WHERE u.id = 3 AND a.id = 1 AND b.id = 2;

CREATE FUNCTION tt.try_st_union(a topology.TopoGeometry, b topology.TopoGeometry)
RETURNS text
AS $$
BEGIN
  PERFORM topology.ST_Union(a, b);
  RETURN 'unexpected success';
EXCEPTION WHEN OTHERS THEN
  RETURN SQLERRM;
END
$$ LANGUAGE 'plpgsql' VOLATILE;

SELECT 'st_union.hier_simple', tt.try_st_union(h.g, s.g)
FROM tt.f_hier_puntal h, tt.f_puntal s
WHERE h.id = 1 AND s.id = 1;

SELECT 'st_union.simple_hier', tt.try_st_union(s.g, h.g)
FROM tt.f_puntal s, tt.f_hier_puntal h
WHERE s.id = 1 AND h.id = 1;

SELECT NULL FROM topology.CreateTopology('tt_other', 4326);
CREATE TABLE tt.f_srid(id serial);
SELECT NULL FROM topology.AddTopoGeometryColumn('tt_other', 'tt', 'f_srid', 'g', 'POINT');
INSERT INTO tt.f_srid(g) VALUES (topology.CreateTopoGeom('tt_other', 1, 1));

SELECT 'st_union.different_topology', tt.try_st_union(a.g, b.g)
FROM tt.f_puntal a, tt.f_srid b
WHERE a.id = 1 AND b.id = 1;

SELECT NULL FROM topology.CreateTopology('tt_same_srid', -1);
CREATE TABLE tt.f_same_srid(id serial);
SELECT NULL FROM topology.AddTopoGeometryColumn('tt_same_srid', 'tt', 'f_same_srid', 'g', 'POINT');
INSERT INTO tt.f_same_srid(g) VALUES (topology.CreateTopoGeom('tt_same_srid', 1, 1));
SELECT 'st_union.same_srid_different_topology', tt.try_st_union(a.g, b.g)
FROM tt.f_puntal a, tt.f_same_srid b WHERE a.id = 1 AND b.id = 1;

-- TODO: point to point (hierarchical)
-- TODO: point to mixed (hierarchical)
-- TODO: line to line (hierarchical)
-- TODO: line to mixed (hierarchical)
-- TODO: poly to poly (hierarchical)
-- TODO: poly to mixed (hierarchical)
-- TODO: BOGUS calls (incompatible merges)

-- A hierarchical relation stores its child layer ID in element_type.
-- Layer IDs 6 and up are outside the primitive type range 1-4, so the
-- result type cannot come from mistaking the ID for a type code.
CREATE TABLE tt.child6(id serial);
SELECT AddTopoGeometryColumn('tt', 'tt', 'child6', 'g', 'POINT');
CREATE TABLE tt.hier7(id serial);
SELECT AddTopoGeometryColumn('tt', 'tt', 'hier7', 'g', 'POINT', 6);
INSERT INTO tt.child6(g) VALUES
  (toTopoGeom('POINT(5 5)'::geometry, 'tt', 6)),
  (toTopoGeom('POINT(6 6)'::geometry, 'tt', 6)),
  (toTopoGeom('POINT(7 6)'::geometry, 'tt', 6));
INSERT INTO tt.hier7(g)
SELECT CreateTopoGeom('tt', 1, 7,
  ARRAY[ARRAY[id(g), layer_id(g)]]::topology.TopoElementArray)
FROM tt.child6 ORDER BY id;
CREATE TEMP TABLE hier7_combined AS
SELECT TopoGeom_addTopoGeom(a.g, b.g) AS g
FROM tt.hier7 a CROSS JOIN tt.hier7 b WHERE a.id = 1 AND b.id = 2;
SELECT 'hierarchical_point_type', (g).type FROM hier7_combined;
INSERT INTO tt.hier7(g) SELECT g FROM hier7_combined;
SELECT 'nested_hierarchical_point_type', (TopoGeom_addTopoGeom(c.g, h.g)).type
FROM hier7_combined c CROSS JOIN tt.hier7 h WHERE h.id = 3;

CREATE TABLE tt.child8(id serial);
SELECT AddTopoGeometryColumn('tt', 'tt', 'child8', 'g', 'POINT');
CREATE TABLE tt.hier9(id serial);
SELECT AddTopoGeometryColumn('tt', 'tt', 'hier9', 'g', 'POINT', 8);
INSERT INTO tt.child8(g) VALUES (toTopoGeom('POINT(7 7)'::geometry, 'tt', 8));
INSERT INTO tt.hier9(g)
SELECT CreateTopoGeom('tt', 1, 9,
  ARRAY[ARRAY[id(g), layer_id(g)]]::topology.TopoElementArray)
FROM tt.child8;
DO $$
BEGIN
  BEGIN
    PERFORM TopoGeom_addTopoGeom(a.g, b.g)
    FROM tt.hier7 a CROSS JOIN tt.hier9 b WHERE a.id = 1 AND b.id = 1;
  EXCEPTION WHEN OTHERS THEN
    IF SQLERRM = 'Cannot add components of hierarchical TopoGeometry to a hierarchical TopoGeometry based on different layer' THEN
      RETURN;
    END IF;
    RAISE;
  END;
  RAISE EXCEPTION 'incompatible child layers were accepted';
END
$$;

-- A COLLECTION child layer allows anything: the result type follows the
-- primitives actually added, not the child layer's declared type nor the
-- source's type.
CREATE TABLE tt.child10(id integer);
SELECT AddTopoGeometryColumn('tt', 'tt', 'child10', 'g', 'COLLECTION');
CREATE TABLE tt.hier11(id integer);
SELECT AddTopoGeometryColumn('tt', 'tt', 'hier11', 'g', 'POINT', 10);
CREATE TABLE tt.hier12(id integer);
SELECT AddTopoGeometryColumn('tt', 'tt', 'hier12', 'g', 'COLLECTION', 10);
INSERT INTO tt.child10(id, g) VALUES
  (1, toTopoGeom('GEOMETRYCOLLECTION(POINT(1 30))'::geometry, 'tt', 10)),
  (2, toTopoGeom('GEOMETRYCOLLECTION(POINT(2 30))'::geometry, 'tt', 10)),
  (3, toTopoGeom('GEOMETRYCOLLECTION(POINT(3 30))'::geometry, 'tt', 10)),
  (4, toTopoGeom('GEOMETRYCOLLECTION(LINESTRING(4 30,5 30))'::geometry, 'tt', 10));
INSERT INTO tt.hier11(id, g)
SELECT id, CreateTopoGeom('tt', 1, 11,
  ARRAY[ARRAY[id(g), layer_id(g)]]::topology.TopoElementArray)
FROM tt.child10 WHERE id IN (1, 2);
INSERT INTO tt.hier12(id, g)
SELECT id, CreateTopoGeom('tt', 4, 12,
  ARRAY[ARRAY[id(g), layer_id(g)]]::topology.TopoElementArray)
FROM tt.child10 WHERE id IN (3, 4);
CREATE TEMP TABLE hier11_combined AS
SELECT TopoGeom_addTopoGeom(a.g, b.g) AS g
FROM tt.hier11 a CROSS JOIN tt.hier11 b WHERE a.id = 1 AND b.id = 2;
SELECT 'collection_child_points_type', (g).type FROM hier11_combined;
INSERT INTO tt.hier11(id, g) SELECT 5, g FROM hier11_combined;
SELECT 'collection_source_points_type', (TopoGeom_addTopoGeom(a.g, b.g)).type
FROM tt.hier11 a CROSS JOIN tt.hier12 b WHERE a.id = 1 AND b.id = 3;
SELECT 'collection_source_edge_type', (TopoGeom_addTopoGeom(a.g, b.g)).type
FROM tt.hier11 a CROSS JOIN tt.hier12 b WHERE a.id = 1 AND b.id = 4;

-- ST_Union builds its result in the first input's layer. A result that
-- does not fit that layer is an error whichever input comes first, and a
-- stale stored type on either input does not change the outcome.
SELECT 'st_union.collection_layer_first', type(u), layer_id(u)
FROM tt.hier12 a, tt.hier11 b,
  LATERAL topology.ST_Union(a.g, b.g) u
WHERE a.id = 4 AND b.id = 1;
SELECT 'st_union.point_layer_first', tt.try_st_union(a.g, b.g)
FROM tt.hier11 a CROSS JOIN tt.hier12 b WHERE a.id = 1 AND b.id = 4;
-- Child 2 gains an edge; its parent hier11 id 2 still stores type 1.
SELECT NULL FROM (
  SELECT TopoGeom_addTopoGeom(a.g, b.g)
  FROM tt.child10 a CROSS JOIN tt.child10 b WHERE a.id = 2 AND b.id = 4
) s;
SELECT 'st_union.stale_type', a.id, b.id, tt.try_st_union(a.g, b.g)
FROM tt.hier11 a CROSS JOIN tt.hier11 b
WHERE (a.id, b.id) IN ((1, 2), (2, 1))
ORDER BY a.id;

-- Topologies created with useslargeids store 64-bit element IDs.
SELECT NULL FROM CreateTopology('tt_big', useslargeids => true);
SELECT NULL FROM setval('tt_big.node_node_id_seq', 3000000000);
CREATE TABLE tt_big.child(id integer);
SELECT NULL FROM AddTopoGeometryColumn('tt_big', 'tt_big', 'child', 'g', 'POINT');
SELECT NULL FROM setval('tt_big.topogeo_s_1', 3000000000);
CREATE TABLE tt_big.hier(id integer);
SELECT NULL FROM AddTopoGeometryColumn('tt_big', 'tt_big', 'hier', 'g', 'POINT', 1);
INSERT INTO tt_big.child(id, g) VALUES
  (1, toTopoGeom('POINT(0 0)'::geometry, 'tt_big', 1)),
  (2, toTopoGeom('POINT(1 0)'::geometry, 'tt_big', 1));
INSERT INTO tt_big.hier(id, g)
SELECT id, CreateTopoGeom('tt_big', 1, 2,
  ARRAY[ARRAY[id(g), layer_id(g)]]::topology.TopoElementArray)
FROM tt_big.child;
SELECT 'large_ids_flat_type', (TopoGeom_addTopoGeom(a.g, b.g)).type
FROM tt_big.child a CROSS JOIN tt_big.child b WHERE a.id = 1 AND b.id = 2;
SELECT 'large_ids_hierarchical_type', (TopoGeom_addTopoGeom(a.g, b.g)).type
FROM tt_big.hier a CROSS JOIN tt_big.hier b WHERE a.id = 1 AND b.id = 2;
SELECT 'large_ids_above_int4', min(element_id) > 2147483647
FROM tt_big.relation;
DROP TABLE tt_big.hier;
DROP TABLE tt_big.child;
SELECT NULL FROM DropTopology('tt_big');

SELECT 'st_union.different_child_layers', tt.try_st_union(a.g, b.g)
FROM tt.hier7 a CROSS JOIN tt.hier9 b
WHERE a.id = 1 AND b.id = 1;

DROP TABLE tt.f_coll;
DROP TABLE tt.f_areal;
DROP TABLE tt.f_lineal;
DROP TABLE tt.f_hier_puntal;
DROP TABLE tt.f_srid;
DROP TABLE tt.f_z;
DROP TABLE tt.f_same_srid;
DROP TABLE tt.f_puntal;
DROP FUNCTION tt.try_st_union(topology.TopoGeometry, topology.TopoGeometry);
select NULL from droptopology('tt');
select NULL from droptopology('tt_other');
select NULL from droptopology('tt_z');
select NULL from droptopology('tt_same_srid');

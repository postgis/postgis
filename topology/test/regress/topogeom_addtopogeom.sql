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
  (toTopoGeom('POINT(0 0)'::geometry, 'tt', 1));

INSERT INTO tt.f_hier_puntal(g)
SELECT topology.CreateTopoGeom('tt', 1, 5, ARRAY[ARRAY[id(g), layer_id(g)]]::topology.TopoElementArray)
FROM tt.f_puntal;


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

-- A simple source cannot be added to a hierarchical target.
DO $$
DECLARE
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

DROP TABLE tt.f_coll;
DROP TABLE tt.f_areal;
DROP TABLE tt.f_lineal;
DROP TABLE tt.f_hier_puntal;
DROP TABLE tt.f_puntal;
select NULL from droptopology('tt');

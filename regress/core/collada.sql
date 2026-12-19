-- COLLADA 1.4.1 export and COLLADA 1.4.x / 1.5.x import regression tests (#873).

SELECT label, ST_AsEWKT(ST_GeomFromCollada(ST_AsCollada(wkt::geometry)))
FROM (VALUES
  ('point 2d', 'POINT(1 2)'),
  ('point 3d', 'POINT Z (1 2 3)'),
  ('point m', 'POINT M (1 2 9)'),
  ('multipoint', 'MULTIPOINT((1 2),(3 4))'),
  ('linestring', 'LINESTRING Z (0 0 1,1 2 3,4 5 6)'),
  ('multilinestring', 'MULTILINESTRING Z ((0 0 0,1 1 1),(2 2 2,3 3 3))'),
  ('polygon', 'POLYGON Z ((0 0 2,4 0 2,4 3 2,0 3 2,0 0 2))'),
  ('triangle', 'TRIANGLE((0 0 0,1 0 0,0 1 0,0 0 0))'),
  ('tin', 'TIN Z (((0 0 0,1 0 0,0 1 0,0 0 0)),((1 0 0,1 1 0,0 1 0,1 0 0)))'),
  ('cube', 'POLYHEDRALSURFACE Z (((0 0 0,0 0 1,0 1 1,0 1 0,0 0 0)),((0 0 0,0 1 0,1 1 0,1 0 0,0 0 0)),((0 0 0,1 0 0,1 0 1,0 0 1,0 0 0)),((1 1 0,1 1 1,1 0 1,1 0 0,1 1 0)),((0 1 0,0 1 1,1 1 1,1 1 0,0 1 0)),((0 0 1,1 0 1,1 1 1,0 1 1,0 0 1)))'),
  ('collection', 'GEOMETRYCOLLECTION Z (POINT Z (1 2 3),LINESTRING Z (0 0 0,1 1 1))'),
  ('empty', 'POLYGON EMPTY')
) AS samples(label, wkt);

-- Precision and SRID
SELECT 'precision',
  ST_AsEWKT(ST_GeomFromCollada(ST_AsCollada('POINT Z (1.23456 2.34567 3.45678)'::geometry, 2), 4326));

-- Polygon with hole: triangulated cleanly preserving exact 2D/3D area
WITH poly AS (
  SELECT 'POLYGON((0 0,10 0,10 10,0 10,0 0),(2 2,8 2,8 8,2 8,2 2))'::geometry AS g
)
SELECT 'holed_area',
  ST_NumPatches(ST_GeomFromCollada(ST_AsCollada(g))),
  round(ST_Area(ST_Force2D(ST_GeomFromCollada(ST_AsCollada(g))))::numeric, 6) = round(ST_Area(g)::numeric, 6)
FROM poly;

-- Vertical 3D wall with window hole
SELECT 'vertical_holed',
  ST_NumPatches(ST_GeomFromCollada(ST_AsCollada(
    'POLYGON Z ((0 0 0,10 0 0,10 0 10,0 0 10,0 0 0),(2 0 2,8 0 2,8 0 8,2 0 8,2 0 2))'::geometry)));

-- Curve linearization
SELECT 'curve',
  ST_GeometryType(ST_GeomFromCollada(ST_AsCollada('CIRCULARSTRING(0 0,1 1,2 0)'::geometry, 4)));

-- XML structure checks
SELECT 'xml_ns',
  ST_AsCollada('POINT(1 2)'::geometry) LIKE '%xmlns="http://www.collada.org/2005/11/COLLADASchema" version="1.4.1"%'
  AND ST_AsCollada('POINT(1 2)'::geometry) LIKE '%<up_axis>Z_UP</up_axis>%';

-- Import COLLADA 1.5.0, stride/offset, multi-input triangles, polygons <ph>, node transforms
SELECT 'collada_150_stride', ST_AsEWKT(ST_GeomFromCollada(
  '<COLLADA xmlns="http://www.collada.org/2008/03/COLLADASchema" version="1.5.0">
     <library_geometries><geometry id="g"><mesh>
       <source id="pos"><float_array id="arr" count="13">999 0 0 0 0 1 0 1 0 0 1 1 0</float_array>
       <technique_common><accessor source="#arr" count="3" offset="1" stride="4">
         <param name="Z" type="float"/><param name="Y" type="float"/><param name="X" type="float"/><param type="float"/>
       </accessor></technique_common></source>
       <vertices id="v"><input semantic="POSITION" source="#pos"/></vertices>
       <triangles count="1">
         <input semantic="NORMAL" source="#pos" offset="0"/>
         <input semantic="VERTEX" source="#v" offset="1"/>
         <p>7 0 8 1 9 2</p>
       </triangles>
     </mesh></geometry></library_geometries>
   </COLLADA>', 3857));

SELECT 'polygons_ph', ST_AsEWKT(ST_GeomFromCollada(
  '<COLLADA>
     <library_geometries><geometry id="g"><mesh>
       <source id="pos"><float_array id="arr" count="16">0 0 10 0 10 10 0 10 2 2 8 2 8 8 2 8</float_array>
       <technique_common><accessor source="#arr" count="8" stride="2">
         <param name="X" type="float"/><param name="Y" type="float"/>
       </accessor></technique_common></source>
       <vertices id="v"><input semantic="POSITION" source="#pos"/></vertices>
       <polygons count="1"><input semantic="VERTEX" source="#v" offset="0"/>
         <ph><p>0 1 2 3</p><h>4 5 6 7</h></ph>
       </polygons>
     </mesh></geometry></library_geometries>
   </COLLADA>'));

SELECT 'linestrips_xform', ST_AsEWKT(ST_GeomFromCollada(
  '<COLLADA version="1.4.1">
     <library_geometries><geometry id="g"><mesh>
       <source id="pos"><float_array id="arr" count="9">0 0 0 1 2 3 4 5 6</float_array>
       <technique_common><accessor source="#arr" count="3" stride="3"/></technique_common></source>
       <vertices id="v"><input semantic="POSITION" source="#pos"/></vertices>
       <linestrips count="1"><input semantic="VERTEX" source="#v" offset="0"/><p>0 1 2</p></linestrips>
     </mesh></geometry></library_geometries>
     <library_visual_scenes><visual_scene id="s">
       <node id="n"><translate>10 20 30</translate><instance_geometry url="#g"/></node>
     </visual_scene></library_visual_scenes>
     <scene><instance_visual_scene url="#s"/></scene>
   </COLLADA>'));

SELECT 'nulls',
  ST_AsCollada(NULL) IS NULL,
  ST_GeomFromCollada(NULL) IS NULL;

-- Invalid inputs must raise invalid_parameter_value
DO $$
DECLARE
  fixture record;
BEGIN
  FOR fixture IN SELECT * FROM (VALUES
    ('empty', ''),
    ('malformed', '<COLLADA>'),
    ('wrong root', '<X3D/>'),
    ('dtd', '<!DOCTYPE COLLADA [<!ENTITY e "1">]><COLLADA/>'),
    ('wrong ns', '<COLLADA xmlns="urn:other"/>'),
    ('wrong version', '<COLLADA version="2.0"/>'),
    ('oob index', '<COLLADA><library_geometries><geometry id="g"><mesh><source id="s"><float_array id="a" count="9">0 0 0 1 0 0 0 1 0</float_array><technique_common><accessor source="#a" count="3" stride="3"/></technique_common></source><vertices id="v"><input semantic="POSITION" source="#s"/></vertices><triangles count="1"><input semantic="VERTEX" source="#v" offset="0"/><p>0 1 3</p></triangles></mesh></geometry></library_geometries></COLLADA>'),
    ('nan float', '<COLLADA><library_geometries><geometry id="g"><mesh><source id="s"><float_array id="a" count="3">NaN 0 0</float_array><technique_common><accessor source="#a" count="1" stride="3"/></technique_common></source><vertices id="v"><input semantic="POSITION" source="#s"/></vertices></mesh></geometry></library_geometries></COLLADA>')
  ) AS t(label, xml)
  LOOP
    BEGIN
      PERFORM ST_GeomFromCollada(fixture.xml);
      RAISE EXCEPTION 'accepted invalid COLLADA: %', fixture.label;
    EXCEPTION WHEN invalid_parameter_value THEN
      NULL;
    END;
  END LOOP;
END
$$;
SELECT 'invalid cases rejected';

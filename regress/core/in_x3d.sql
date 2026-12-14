-- The default output of ST_AsX3D is Cartesian and may promote XY to XYZ.
SELECT label, got = want::geometry
FROM (VALUES
  ('line', 'LINESTRING Z (1 2 3,4 5 6)', 'LINESTRING Z (1 2 3,4 5 6)'),
  ('closed line', 'LINESTRING Z (1 2 3,4 5 6,1 2 3)', 'LINESTRING Z (1 2 3,4 5 6,1 2 3)'),
  ('2D line', 'LINESTRING(1 2,3 4)', 'LINESTRING Z (1 2 0,3 4 0)'),
  ('multiline', 'MULTILINESTRING Z ((1 2 3,4 5 6,1 2 3),(7 8 9,10 11 12))',
                'MULTILINESTRING Z ((1 2 3,4 5 6,1 2 3),(7 8 9,10 11 12))'),
  ('2D multipoint', 'MULTIPOINT((1 2),(3 4))', 'MULTIPOINT((1 2),(3 4))'),
  ('3D multipoint', 'MULTIPOINT Z ((1 2 3),(4 5 6))', 'MULTIPOINT Z ((1 2 3),(4 5 6))'),
  ('polygon', 'POLYGON Z ((0 0 2,4 0 2,4 4 2,0 4 2,0 0 2))',
              'POLYGON Z ((0 0 2,4 0 2,4 4 2,0 4 2,0 0 2))'),
  ('surface', 'POLYHEDRALSURFACE Z (((0 0 0,0 4 0,0 4 4,0 0 0)),((0 0 0,0 4 4,4 4 4,0 0 0)))',
              'POLYHEDRALSURFACE Z (((0 0 0,0 4 0,0 4 4,0 0 0)),((0 0 0,0 4 4,4 4 4,0 0 0)))'),
  ('tin', 'TIN Z (((1 2 3,4 2 3,4 5 6,1 2 3)),((1 2 3,4 5 6,7 8 9,1 2 3)))',
          'TIN Z (((1 2 3,4 2 3,4 5 6,1 2 3)),((1 2 3,4 5 6,7 8 9,1 2 3)))')
) AS samples(label, wkt, want)
CROSS JOIN LATERAL ST_GeomFromX3D(ST_AsX3D(wkt::geometry)) AS got;

-- The second triangle of a strip reverses the shared edge. A fan
-- keeps its first vertex, and a new part starts the winding over.
WITH coords AS (
  SELECT '<Coordinate point="0 0 1, 2 0 1, 0 2 1, 2 2 2, 3 2 3"/>' AS xyz
)
SELECT label, ST_GeomFromX3D(fragment, 3857) = ST_SetSRID(expected::geometry, 3857)
FROM coords, LATERAL (VALUES
  ('polyline', '<Polyline2D lineSegments="0 0,2 1,3 4"/>',
   'LINESTRING(0 0,2 1,3 4)'),
  ('2D triangles', '<TriangleSet2D vertices="0 0 1 0 0 1 7 7"/>',
   'TIN(((0 0,1 0,0 1,0 0)))'),
  ('triangles', '<TriangleSet solid="false">' || xyz || '</TriangleSet>',
   'TIN Z(((0 0 1,2 0 1,0 2 1,0 0 1)))'),
  ('fan', '<TriangleFanSet fanCount="4">' || xyz || '</TriangleFanSet>',
   'TIN Z(((0 0 1,2 0 1,0 2 1,0 0 1)),((0 0 1,0 2 1,2 2 2,0 0 1)))'),
  ('indexed fans', '<IndexedTriangleFanSet index="2 0 1 -1 3 4 1 -1">' || xyz || '</IndexedTriangleFanSet>',
   'TIN Z(((0 2 1,0 0 1,2 0 1,0 2 1)),((2 2 2,3 2 3,2 0 1,2 2 2)))'),
  ('strip', '<TriangleStripSet stripCount="5">' || xyz || '</TriangleStripSet>',
   'TIN Z(((0 0 1,2 0 1,0 2 1,0 0 1)),((0 2 1,2 0 1,2 2 2,0 2 1)),((0 2 1,2 2 2,3 2 3,0 2 1)))'),
  ('indexed strips', '<IndexedTriangleStripSet index="0 1 2 -1 2 1 3 4">' || xyz || '</IndexedTriangleStripSet>',
   'TIN Z(((0 0 1,2 0 1,0 2 1,0 0 1)),((0 2 1,2 0 1,2 2 2,0 2 1)),((2 2 2,2 0 1,3 2 3,2 2 2)))')
) AS samples(label, fragment, expected);

-- Explicit field bindings and lighting options leave the face unchanged.
-- The first and last vertices share XY, but closing the ring also needs Z.
SELECT 'vertical face', ST_AsEWKT(ST_GeomFromX3D(
  '<IndexedFaceSet containerField="geometry" coordIndex="0 1 2" creaseAngle="1.2" solid="false">
     <Coordinate containerField="coord" point="0 0 0, 4 0 0, 0 0 4"/>
   </IndexedFaceSet>'));
SELECT 'default lists',
  ST_AsEWKT(ST_GeomFromX3D('<PointSet><Coordinate/></PointSet>')),
  ST_AsEWKT(ST_GeomFromX3D('<IndexedTriangleSet><Coordinate point="1 2 3"/></IndexedTriangleSet>'));

-- The first two X values would coincide in single precision.
SELECT 'double coordinates', ST_AsEWKT(ST_GeomFromX3D(
  '<IndexedTriangleSet index="0 1 2" ccw="false" normalPerVertex="false" colorPerVertex="false">
     <CoordinateDouble point="16777216 0 0,16777217 0 0,16777216 1 0"/>
   </IndexedTriangleSet>'));
SELECT 'shared/reordered', ST_AsEWKT(ST_GeomFromX3D(
  '<IndexedLineSet coordIndex="2 1 0, -1, 1 2 -1"><Coordinate point="0 0 0, 1 2 3, 4 5 6,"/></IndexedLineSet>', 3857));
SELECT 'hexadecimal indices', ST_AsEWKT(ST_GeomFromX3D(
  '<IndexedLineSet coordIndex="0x02 +0X1 00 -0x1"><Coordinate point="0 0 0 1 2 3 4 5 6"/></IndexedLineSet>'));
SELECT 'shared TIN', ST_AsEWKT(ST_GeomFromX3D(
  '<IndexedTriangleSet index="2 1 0, 0 2 3"><Coordinate point="0 0 0, 1 2 3, 4 5 6, 7 8 -9"/></IndexedTriangleSet>'));
SELECT 'multiple LineSet parts', ST_AsEWKT(ST_GeomFromX3D(
  '<LineSet vertexCount="02, 0x2"><Coordinate point="1e-3 -2 +3, 4 5 6, 7 8 -9, 1 2 3"/></LineSet>'));
SELECT 'last face separator', ST_AsEWKT(ST_GeomFromX3D(
  '<IndexedFaceSet coordIndex="1 2 0 -1"><Coordinate point="0 0 0, 1 2 3, 4 5 6"/></IndexedFaceSet>'));
SELECT 'triangle trail one', ST_AsEWKT(ST_GeomFromX3D(
  '<IndexedTriangleSet index="0 1 2 0"><Coordinate point="0 0 0 4 0 0 4 3 2"/></IndexedTriangleSet>'));
SELECT 'triangle trail two', ST_AsEWKT(ST_GeomFromX3D(
  '<IndexedTriangleSet index="0 1 2 1 2"><Coordinate point="0 0 0 4 0 0 4 3 2"/></IndexedTriangleSet>'));
SELECT 'triangle remainder', ST_AsEWKT(ST_GeomFromX3D(
  '<IndexedTriangleSet index="0 1"><Coordinate point="1 2 3 4 5 6"/></IndexedTriangleSet>'));
SELECT 'unused coordinate', ST_AsEWKT(ST_GeomFromX3D(
  '<LineSet vertexCount="2"><Coordinate point="1 2 3 4 5 6 7 8 9"/></LineSet>'));
SELECT 'empty node', ST_AsEWKT(ST_GeomFromX3D('<IndexedTriangleSet index=""><Coordinate point=""/></IndexedTriangleSet>'));
SELECT 'null', ST_GeomFromX3D(NULL) IS NULL;

-- Every invalid fragment must give invalid_parameter_value.
DO $$
DECLARE
  fixture record;
BEGIN
  FOR fixture IN SELECT * FROM (VALUES
    ('missing XML', '1 2 3'),
    ('malformed XML', '<PointSet>'),
    ('second root', '<Polypoint2D point="1 2"/><Polypoint2D point="3 4"/>'),
    ('scene transform', '<Transform translation="1 2 3"><Shape><Polypoint2D point="1 2"/></Shape></Transform>'),
    ('external DTD', '<!DOCTYPE Polypoint2D SYSTEM "https://example.invalid/asset.dtd"><Polypoint2D point="1 2"/>'),
    ('internal DTD', '<!DOCTYPE Polypoint2D [<!ENTITY pair "1 2">]><Polypoint2D point="&pair;"/>'),
    ('reference', '<PointSet><Coordinate USE="other"/></PointSet>'),
    ('geographic', '<PointSet><GeoCoordinate point="1 2 3"/></PointSet>'),
    ('foreign namespace', '<PointSet xmlns="urn:unrelated"><Coordinate point="1 2 3"/></PointSet>'),
    ('duplicate Coordinate', '<PointSet><Coordinate point="1 2 3"/><Coordinate point="4 5 6"/></PointSet>'),
    ('wrong container', '<PointSet><Coordinate containerField="color" point="0 0 0"/></PointSet>'),
    ('bad field', '<PointSet point="0 0 0"><Coordinate point="1 2 3"/></PointSet>'),
    ('incomplete tuple', '<PointSet><Coordinate point="1 2 3 4"/></PointSet>'),
    ('tuple comma', '<PointSet><Coordinate point="1, 2, 3"/></PointSet>'),
    ('double comma', '<Polypoint2D point="1 2,, 3 4"/>'),
    ('no space', '<Polypoint2D point="1-2"/>'),
    ('nonfinite point', '<Polypoint2D point="NaN 2"/>'),
    ('oversized coordinate', '<Polypoint2D point="1e999 2"/>'),
    ('short line count', '<LineSet vertexCount="1"><Coordinate point="1 2 3"/></LineSet>'),
    ('count mismatch', '<LineSet vertexCount="2"><Coordinate point="1 2 3"/></LineSet>'),
    ('index outside', '<IndexedLineSet coordIndex="0 6"><Coordinate point="1 2 3"/></IndexedLineSet>'),
    ('negative index', '<IndexedLineSet coordIndex="0 -2"><Coordinate point="1 2 3"/></IndexedLineSet>'),
    ('integer overflow', '<IndexedLineSet coordIndex="0 999999999999"><Coordinate point="1 2 3"/></IndexedLineSet>'),
    ('hexadecimal overflow', '<IndexedLineSet coordIndex="0 0x100000000"><Coordinate point="1 2 3"/></IndexedLineSet>'),
    ('incomplete hexadecimal index', '<IndexedLineSet coordIndex="0 0x"><Coordinate point="1 2 3"/></IndexedLineSet>'),
    ('short line', '<IndexedLineSet coordIndex="0 -1"><Coordinate point="1 2 3"/></IndexedLineSet>'),
    ('empty indexed part', '<IndexedLineSet coordIndex="-1"><Coordinate point="1 2 3"/></IndexedLineSet>'),
    ('short face', '<IndexedFaceSet coordIndex="0 1"><Coordinate point="1 2 3 4 5 6"/></IndexedFaceSet>'),
    ('short polyline', '<Polyline2D lineSegments="0 0"/>'),
    ('short fan', '<TriangleFanSet fanCount="2"><Coordinate point="1 2 3 4 5 6"/></TriangleFanSet>'),
    ('short indexed fan', '<IndexedTriangleFanSet index="1 0"><Coordinate point="1 2 3 4 5 6"/></IndexedTriangleFanSet>'),
    ('long strip', '<TriangleStripSet stripCount="3"><Coordinate point="1 2 3 4 5 6"/></TriangleStripSet>'),
    ('empty strip', '<IndexedTriangleStripSet index="-1"><Coordinate point="1 2 3"/></IndexedTriangleStripSet>'),
    ('triangle separator', '<IndexedTriangleSet index="0 1 2 -1"><Coordinate point="1 2 3 4 5 6 7 8 9"/></IndexedTriangleSet>')
  ) AS t(label, x3d)
  LOOP
    BEGIN
      PERFORM ST_GeomFromX3D(fixture.x3d);
      RAISE EXCEPTION 'accepted invalid X3D: %', fixture.label;
    EXCEPTION WHEN invalid_parameter_value THEN
      NULL;
    END;
  END LOOP;
END
$$;
SELECT 'invalid cases rejected';

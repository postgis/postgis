-- TODO: move all ST_AsGML tests here

-- #5384
SELECT '#5384.geom', ST_AsGML('POINT(0 0)'::geometry, 15, 0, '', '1');
SELECT '#5384.geog', ST_AsGML('POINT(0 0)'::geography, 15, 0, '', '1');

-- Reject XML markup delimiters in caller supplied XML names.
SELECT '#xmlnames.gml.good', ST_AsGML(3, 'POINT(0 0)'::geometry, 15, 0, 'p', 'id') LIKE '<p:Point%p:id="id"%';
SELECT '#xmlnames.gml.bad-prefix', ST_AsGML(3, 'POINT(0 0)'::geometry, 15, 0, 'p"><evil x="', 'id');
SELECT '#xmlnames.gml.escaped-id', ST_AsGML(3, 'POINT(0 0)'::geometry, 15, 0, 'p', 'id" x="y') LIKE '%p:id="id&quot; x=&quot;y"%';
SELECT '#xmlnames.geog.bad-prefix', ST_AsGML(3, 'POINT(0 0)'::geography, 15, 0, 'p"><evil x="', 'id');
SELECT '#xmlnames.kml.bad-prefix', ST_AsKML('SRID=4326;POINT(0 0)'::geometry, 15, 'p"><evil x="');
SELECT '#xmlnames.geog.good-id', ST_AsGML(3, 'POINT(0 0)'::geography, 15, 0, 'p', 'id') LIKE '%p:id="id"%';
SELECT '#xmlnames.geog.escaped-id', ST_AsGML(3, 'POINT(0 0)'::geography, 15, 0, 'p', 'id" x="y') LIKE '%p:id="id&quot; x=&quot;y"%';
SELECT '#xmlnames.geog.kml.bad-prefix', ST_AsKML('SRID=4326;POINT(0 0)'::geography, 15, 'p"><evil x="');
SELECT '#xmlnames.x3d.bad-defid', _ST_AsX3D(3, 'POINT(0 0)'::geometry, 15, 0, 'bad"><evil x="');

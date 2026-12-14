
\set VERBOSITY terse
set client_min_messages to WARNING;

\i :top_builddir/topology/test/load_topology-4326.sql

-- Add dangling loop
SELECT NULL FROM topology.TopoGeo_addLineString('city_data',
'SRID=4326;LINESTRING(16 38, 13 35)');
SELECT NULL FROM topology.TopoGeo_addLineString('city_data',
'SRID=4326;LINESTRING(9 35, 7 34)');
-- Add another dangling edge
SELECT NULL FROM topology.TopoGeo_addLineString('city_data',
'SRID=4326;LINESTRING(3 38, 4 36)');
-- Add hole touching shell
SELECT NULL FROM topology.TopoGeo_addLineString('city_data',
'SRID=4326;LINESTRING(25 30, 21 35,25 35)');


SELECT 'city', face_id,
       ST_Equals(
         topology.GetFaceExteriorRing('city_data', face_id),
         ST_ExteriorRing(topology.ST_GetFaceGeometry('city_data', face_id))
       )
FROM city_data.face
WHERE face_id > 0
ORDER BY face_id;

SELECT NULL FROM topology.DropTopology('city_data');

-- The maximal edge walk joins two rings at (5,0). The shell excludes the
-- triangular hole, which is also a separate bounded face.
SELECT NULL FROM topology.CreateTopology('touching');
SELECT NULL FROM topology.TopoGeo_AddLineString('touching',
  'LINESTRING(0 0,5 0,4 1,6 1,5 0,10 0,5 5,0 0)');
SELECT 'touching', f.face_id, ST_NumInteriorRings(p.geom), ST_IsSimple(r.shell),
       ST_Equals(r.shell, ST_ExteriorRing(p.geom))
FROM touching.face f
CROSS JOIN LATERAL (
  SELECT topology.ST_GetFaceGeometry('touching', f.face_id)
  WHERE f.face_id > 0 OFFSET 0
) p(geom)
CROSS JOIN LATERAL (
  SELECT topology.GetFaceExteriorRing('touching', f.face_id) OFFSET 0
) r(shell)
ORDER BY f.face_id;

SELECT topology.GetFaceExteriorRing('touching', 0);
SELECT topology.GetFaceExteriorRing('touching', 100);
SELECT NULL FROM topology.DropTopology('touching');

-- Check the SRID, Z and 64-bit face ID.
SELECT NULL FROM topology.CreateTopology('largez', 4326, 0, true, 0, true);
SELECT NULL FROM setval('largez.face_face_id_seq', 2147483648);
SELECT NULL FROM topology.TopoGeo_AddLineString('largez',
  'SRID=4326;LINESTRING Z(0 0 1,10 0 2,10 10 3,0 0 1)');
SELECT 'largez', f.face_id, ST_NDims(r.shell), ST_SRID(r.shell),
       r.shell = ST_ExteriorRing(topology.ST_GetFaceGeometry('largez', f.face_id))
FROM largez.face f
CROSS JOIN LATERAL (
  SELECT topology.GetFaceExteriorRing('largez', f.face_id)
  WHERE f.face_id > 0 OFFSET 0
) r(shell)
ORDER BY f.face_id;
SELECT NULL FROM topology.DropTopology('largez');

-- With two disjoint shells assigned to the same face, the polygonizer
-- returns a MultiPolygon. Keep both rings on this fallback path.
SELECT NULL FROM topology.CreateTopology('fallback', 4326);
SELECT NULL FROM topology.TopoGeo_AddPolygon('fallback', ST_MakeEnvelope(0, 0, 1, 1, 4326));
SELECT NULL FROM topology.TopoGeo_AddPolygon('fallback', ST_MakeEnvelope(3, 0, 4, 1, 4326));
UPDATE fallback.edge_data SET left_face = 1 WHERE left_face = 2;
UPDATE fallback.edge_data SET right_face = 1 WHERE right_face = 2;
SELECT 'fallback', GeometryType(rings), ST_NumGeometries(rings), ST_SRID(rings),
       ST_Equals(rings, ST_ExteriorRing(topology.ST_GetFaceGeometry('fallback', 1)))
FROM (SELECT topology.GetFaceExteriorRing('fallback', 1) AS rings) AS r;
SELECT NULL FROM topology.DropTopology('fallback');

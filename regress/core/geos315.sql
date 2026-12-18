
-- ST_MinimumSpanningTree

-- Connected graph (all one cluster)
SELECT 'connected', id, ST_MinimumSpanningTree(geom) OVER (ORDER BY id) FROM (VALUES
	(1, 'LINESTRING(0 0,1 0)'::geometry),
	(2, 'LINESTRING(0 0,0 1)'::geometry),
	(3, 'LINESTRING(1 1,0 1)'::geometry),
	(4, 'LINESTRING(1 1,1 0)'::geometry),
	(5, 'LINESTRING(0 0,1 1)'::geometry),
	(6, 'LINESTRING(1 0,0 1)'::geometry)
) AS t(id, geom);

-- Disconnected graph (two clusters)
SELECT 'disconnected', id, ST_MinimumSpanningTree(geom) OVER (ORDER BY id) FROM (VALUES
	(1, 'LINESTRING(0 0,1 0)'::geometry),
	(2, 'LINESTRING(0 0,0 1)'::geometry),
	(3, 'LINESTRING(1 1,0 1)'::geometry),
	(4, 'LINESTRING(11 11,11 10)'::geometry),
	(5, 'LINESTRING(10 10,11 11)'::geometry),
	(6, 'LINESTRING(11 10,10 11)'::geometry)
) AS t(id, geom);


-- NULL handling
SELECT 'nulls', id, ST_MinimumSpanningTree(geom) OVER (ORDER BY id), ST_AsText(geom) FROM (VALUES
	(1, 'LINESTRING(0 0,1 0)'::geometry),
	(2, 'LINESTRING(0 0,0 1)'::geometry),
	(3, NULL::geometry),
	(4, 'LINESTRING(1 1,1 0)'::geometry),
	(5, 'LINESTRING(0 0,1 1)'::geometry),
	(6, 'LINESTRING(1 0,0 1)'::geometry)
) AS t(id, geom);

-- Empty geometry handling
SELECT 'empty', id, ST_MinimumSpanningTree(geom) OVER (ORDER BY id), ST_AsText(geom) FROM (VALUES
	(1, 'LINESTRING(0 0,1 0)'::geometry),
	(2, 'LINESTRING EMPTY'::geometry),
	(3, 'LINESTRING EMPTY'::geometry),
	(4, 'LINESTRING(1 1,1 0)'::geometry),
	(5, 'LINESTRING(0 0,1 1)'::geometry),
	(6, 'LINESTRING(1 0,0 1)'::geometry)
) AS t(id, geom);

-- ST_CoverageEdges

CREATE TABLE coverage_edges (id integer, seq integer, geom geometry);

INSERT INTO coverage_edges VALUES
(6, 1, 'POLYGON ((0 0, 0 10, 10 10, 10 0, 0 0))'),
(6, 2, 'POLYGON ((10 0, 10 10, 20 10, 20 0, 10 0))');

SELECT 'coverage edges all' AS test,
  ST_AsText(ST_CoverageEdges(ST_Collect(geom ORDER BY seq)))
FROM coverage_edges WHERE id = 6;

SELECT 'coverage edges exterior' AS test,
  ST_AsText(ST_CoverageEdges(ST_Collect(geom ORDER BY seq), 1))
FROM coverage_edges WHERE id = 6;

SELECT 'coverage edges interior' AS test,
  ST_AsText(ST_CoverageEdges(ST_Collect(geom ORDER BY seq), 2))
FROM coverage_edges WHERE id = 6;

SELECT 'coverage edges array' AS test,
  ST_AsText(ST_CoverageEdges(array_agg(geom ORDER BY seq)))
FROM coverage_edges WHERE id = 6;

DROP TABLE coverage_edges;


-- FROM fixedoverlay
SELECT 'union', ST_AsText(ST_Union(
	'LINESTRING(0.5 0, 9 0)'::geometry,
	'LINESTRING(7 0, 13.2 0)'::geometry,
 2));

SELECT 'unaryunion', ST_AsText(ST_UnaryUnion(
	'GEOMETRYCOLLECTION(LINESTRING(0.5 0, 9 0), LINESTRING(7 0, 13.2 0))'::geometry,
2));

-- #4868: the interior/interior intersection may have dimension 0, 1 or 2.
-- Boundary-only contact must remain false even when the bounding boxes overlap.
SELECT label, ST_InteriorsIntersect(a, b), ST_InteriorsIntersect(b, a),
       ST_Relate(a, b, 'T********')
FROM (VALUES
	('contained', ST_MakeEnvelope(0, 0, 4, 4), ST_MakeEnvelope(1, 1, 3, 3)),
	('crossing', 'LINESTRING(0 0,4 4)', 'LINESTRING(4 0,0 4)'),
	('disjoint', 'POINT(8 8)', 'LINESTRING(0 0,4 4)'),
	('edge', ST_MakeEnvelope(0, 0, 4, 4), ST_MakeEnvelope(4, 0, 6, 4)),
	('empty', 'POINT EMPTY', 'LINESTRING(0 0,4 4)'),
	('endpoint', 'POINT(4 4)', 'LINESTRING(0 0,4 4)'),
	('line in polygon', 'LINESTRING(1 1,3 3)', ST_MakeEnvelope(0, 0, 4, 4)),
	('null', NULL, 'LINESTRING(0 0,4 4)'),
	('point in line', 'POINT(2 2)', 'LINESTRING(0 0,4 4)'),
	('same srid', 'SRID=4326;POINT(2 2)', 'SRID=4326;LINESTRING(0 0,4 4)')
) AS v(label, a, b)
ORDER BY label;

SELECT ST_InteriorsIntersect('SRID=4326;POINT EMPTY', 'SRID=3857;POINT(0 0)');

-- The endpoint lies on the boundary of each mixed collection.
SELECT 'mixed collection', ST_InteriorsIntersect(
    'GEOMETRYCOLLECTION(LINESTRING(0 0,1 0),POINT(1 0))', 'POINT(1 0)');
SELECT 'nested collection', ST_InteriorsIntersect(
    'POINT(1 0)', 'GEOMETRYCOLLECTION(GEOMETRYCOLLECTION(POINT(1 0)),LINESTRING(0 0,1 0))');
SELECT 'homogeneous collection', ST_InteriorsIntersect(
	'GEOMETRYCOLLECTION(LINESTRING(0 0,1 0),GEOMETRYCOLLECTION(LINESTRING(1 0,2 0)),POLYGON EMPTY)', 'POINT(1 0)');

-- Bounding-box matches still need the exact predicate.
BEGIN;
CREATE TEMP TABLE interiors_index (id integer, geom geometry);
INSERT INTO interiors_index VALUES
	(1, 'POINT(0 0)'), (2, 'POINT(2 2)'), (3, 'POINT(2 1)'), (4, 'POINT(8 8)');
CREATE INDEX interiors_index_geom ON interiors_index USING gist (geom);
SET LOCAL enable_seqscan = off;
SET LOCAL enable_bitmapscan = off;

DO $$
DECLARE
	plan_line text;
BEGIN
	FOR plan_line IN EXECUTE $sql$
		EXPLAIN (COSTS OFF)
		SELECT id FROM interiors_index WHERE ST_InteriorsIntersect(geom, 'LINESTRING(0 0,4 4)')
	$sql$ LOOP
		IF plan_line LIKE '%Index Cond:%&&%' THEN
			RETURN;
		END IF;
	END LOOP;
	RAISE EXCEPTION 'ST_InteriorsIntersect did not produce a bounding-box index condition';
END;
$$;
SELECT 'indexed', id FROM interiors_index WHERE ST_InteriorsIntersect(geom, 'LINESTRING(0 0,4 4)');
ROLLBACK;

CREATE TEMP TABLE mst_toasted (id int, geom geometry);
ALTER TABLE mst_toasted ALTER COLUMN geom SET STORAGE EXTERNAL;
INSERT INTO mst_toasted
SELECT 1, ST_MakeLine(ST_MakePoint(j, 0) ORDER BY j) FROM generate_series(0, 300) j
UNION ALL
SELECT 2, ST_MakeLine(ST_MakePoint(10, j - 150) ORDER BY j) FROM generate_series(0, 300) j
UNION ALL
SELECT 3, 'LINESTRING EMPTY'::geometry
UNION ALL
SELECT 4, NULL::geometry
UNION ALL
SELECT 5, ST_MakeLine(ST_MakePoint(j, 500) ORDER BY j) FROM generate_series(0, 300) j;

SELECT 'mst_toasted', id,
  ST_MinimumSpanningTree(geom) OVER (ORDER BY id)
FROM mst_toasted
ORDER BY id;

DROP TABLE mst_toasted;

set client_min_messages to WARNING;

\i :top_builddir/topology/test/load_topology.sql
\i :regdir/../topology/test/load_features.sql
\i :regdir/../topology/test/more_features.sql
\i :regdir/../topology/test/hierarchy.sql

SELECT 'traffic_signs',
	topology.ST_Extent(feature)::text,
	topology.ST_Extent(feature) = ST_Extent(feature::geometry)
FROM features.traffic_signs;

SELECT 'city_streets',
	topology.ST_Extent(feature)::text,
	topology.ST_Extent(feature) = ST_Extent(feature::geometry)
FROM features.city_streets;

SELECT 'land_parcels',
	topology.ST_Extent(feature)::text,
	topology.ST_Extent(feature) = ST_Extent(feature::geometry)
FROM features.land_parcels;

SELECT 'big_signs',
	topology.ST_Extent(feature)::text,
	topology.ST_Extent(feature) = ST_Extent(feature::geometry)
FROM features.big_signs;

SELECT 'big_streets',
	topology.ST_Extent(feature)::text,
	topology.ST_Extent(feature) = ST_Extent(feature::geometry)
FROM features.big_streets;

SELECT 'big_parcels',
	topology.ST_Extent(feature)::text,
	topology.ST_Extent(feature) = ST_Extent(feature::geometry)
FROM features.big_parcels;

SELECT 'empty_set',
	topology.ST_Extent(feature) IS NULL
FROM features.big_parcels
WHERE false;

SELECT 'empty_topogeom',
	topology.ST_Extent(
		topology.CreateTopoGeom(
			'city_data',
			3,
			(SELECT layer_id FROM topology.layer WHERE table_name = 'land_parcels')
		)
	) IS NULL;

SELECT 'empty_hier_topogeom',
	topology.ST_Extent(
		topology.CreateTopoGeom(
			'city_data',
			3,
			(SELECT layer_id FROM topology.layer WHERE table_name = 'big_parcels')
		)
	) IS NULL;

SELECT 'all_null',
	topology.ST_Extent(NULL::topology.TopoGeometry) IS NULL;

SELECT 'mixed_null_empty',
	topology.ST_Extent(v)::text
FROM (
	VALUES
		(NULL::topology.TopoGeometry),
		(topology.CreateTopoGeom(
			'city_data',
			3,
			(SELECT layer_id FROM topology.layer WHERE table_name = 'land_parcels')
		)),
		((SELECT feature FROM features.land_parcels WHERE feature_name = 'P1')),
		(NULL::topology.TopoGeometry),
		(topology.CreateTopoGeom(
			'city_data',
			3,
			(SELECT layer_id FROM topology.layer WHERE table_name = 'land_parcels')
		))
) AS t(v);

-- Mixed collection with node, reversed edge, and face
CREATE TABLE features.mixed_coll (feature_name varchar primary key);
SELECT NULL FROM topology.AddTopoGeometryColumn('city_data', 'features',
	'mixed_coll', 'feature', 'COLLECTION');
INSERT INTO features.mixed_coll(feature_name, feature) VALUES
	('C1', topology.CreateTopoGeom(
		'city_data',
		4,
		(SELECT layer_id FROM topology.layer WHERE table_name = 'mixed_coll'),
		'{{6,1},{-6,2},{1,3}}'::topology.TopoElementArray
	));

SELECT 'mixed_coll',
	topology.ST_Extent(feature)::text,
	topology.ST_Extent(feature) = ST_Extent(feature::geometry)
FROM features.mixed_coll;

-- Multi-level hierarchy (level 2 over big_parcels)
CREATE TABLE features.huge_parcels (feature_name varchar primary key);
SELECT NULL FROM topology.AddTopoGeometryColumn('city_data', 'features',
	'huge_parcels', 'feature', 'POLYGON',
	(SELECT layer_id FROM topology.layer WHERE table_name = 'big_parcels')
);
INSERT INTO features.huge_parcels(feature_name, feature)
SELECT 'ALL_BIG',
	topology.CreateTopoGeom(
		'city_data',
		3,
		(SELECT layer_id FROM topology.layer WHERE table_name = 'huge_parcels'),
		(SELECT topology.TopoElementArray_agg(ARRAY[(feature).id, (feature).layer_id])
		 FROM features.big_parcels)
	);

SELECT 'huge_parcels',
	topology.ST_Extent(feature)::text,
	topology.ST_Extent(feature) = ST_Extent(feature::geometry)
FROM features.huge_parcels;

-- Detached hierarchical TopoGeometry (child created via ST_Union, not in feature table)
CREATE TEMP TABLE detached_child_src AS
SELECT topology.ST_Union(feature) AS tg
FROM features.land_parcels
WHERE feature_name IN ('P1', 'P2');

CREATE TEMP TABLE detached_parent_src AS
SELECT topology.CreateTopoGeom(
	'city_data',
	3,
	(SELECT layer_id FROM topology.layer WHERE table_name = 'big_parcels'),
	ARRAY[ARRAY[(tg).id, (tg).layer_id]]::topology.TopoElementArray
) AS tg
FROM detached_child_src;

SELECT 'detached_hier',
	topology.ST_Extent(tg)::text,
	topology.ST_Extent(tg) = (
		SELECT ST_Extent(feature::geometry)
		FROM features.land_parcels
		WHERE feature_name IN ('P1', 'P2')
	)
FROM detached_parent_src;
DROP TABLE detached_parent_src, detached_child_src;

-- CopyTopology hierarchical extents (feature_column is '' in copied layers)
SELECT topology.CopyTopology('city_data', 'city_copy') > 0 AS copy_ok;

SELECT 'copy_big_parcels',
	topology.ST_Extent(
		(
			(SELECT id FROM topology.topology WHERE name = 'city_copy'),
			(feature).layer_id,
			(feature).id,
			(feature).type
		)::topology.TopoGeometry
	)::text
FROM features.big_parcels;

SELECT 'copy_huge_parcels',
	topology.ST_Extent(
		(
			(SELECT id FROM topology.topology WHERE name = 'city_copy'),
			(feature).layer_id,
			(feature).id,
			(feature).type
		)::topology.TopoGeometry
	)::text
FROM features.huge_parcels;

SELECT topology.DropTopology('city_copy');

-- Face with mbr IS NULL falls back to boundary edge extents
UPDATE city_data.face SET mbr = NULL WHERE face_id = 3;

SELECT 'null_mbr_p1',
	topology.ST_Extent(feature)::text,
	topology.ST_Extent(feature) = ST_Extent(feature::geometry)
FROM features.land_parcels
WHERE feature_name = 'P1';

SELECT 'null_mbr_big_parcels',
	topology.ST_Extent(feature)::text,
	topology.ST_Extent(feature) = ST_Extent(feature::geometry)
FROM features.big_parcels;

-- 3D (hasZ) topology with points, lines, faces, and NULL face mbr
SELECT topology.CreateTopology('city_3d', 4326, 0, true) > 0 AS topo3d_ok;
CREATE TABLE features.f3d (id serial primary key);
SELECT NULL FROM topology.AddTopoGeometryColumn('city_3d', 'features', 'f3d', 'tg', 'COLLECTION');
INSERT INTO features.f3d(tg) VALUES
	(topology.toTopoGeom(ST_ForceCollection('SRID=4326;POINT Z (1 2 100)'), 'city_3d', 1)),
	(topology.toTopoGeom(ST_ForceCollection('SRID=4326;LINESTRING Z (10 10 -25, 20 5 50)'), 'city_3d', 1)),
	(topology.toTopoGeom(ST_ForceCollection('SRID=4326;POLYGON Z ((3 3 10, 6 3 20, 6 6 30, 3 6 40, 3 3 10))'), 'city_3d', 1));
UPDATE city_3d.face SET mbr = NULL WHERE face_id <> 0;

SELECT 'hasz_3d',
	topology.ST_Extent(tg)::text,
	topology.ST_Extent(tg) = ST_Extent(tg::geometry)
FROM features.f3d;

SELECT topology.DropTopology('city_3d');

-- Restricted search_path and shadowed unqualified helper names
CREATE TABLE public.extent_shadow_hits (fn text);
CREATE FUNCTION public.topology_id(topology.TopoGeometry) RETURNS integer
LANGUAGE plpgsql AS $$
BEGIN
	INSERT INTO public.extent_shadow_hits VALUES ('topology_id');
	RETURN 0;
END
$$;
CREATE FUNCTION public.layer_id(topology.TopoGeometry) RETURNS integer
LANGUAGE plpgsql AS $$
BEGIN
	INSERT INTO public.extent_shadow_hits VALUES ('layer_id');
	RETURN 0;
END
$$;
CREATE FUNCTION public.id(topology.TopoGeometry) RETURNS integer
LANGUAGE plpgsql AS $$
BEGIN
	INSERT INTO public.extent_shadow_hits VALUES ('id');
	RETURN 0;
END
$$;

SET search_path = '';
SELECT 'empty_search_path',
	topology.ST_Extent(feature)::text
FROM features.big_parcels;
SELECT 'empty_search_path_coll',
	topology.ST_Extent(feature)::text
FROM features.mixed_coll;

SET search_path = public;
SELECT 'public_only_search_path',
	topology.ST_Extent(feature)::text
FROM features.huge_parcels;

RESET search_path;
SELECT 'shadow_hits', count(*) FROM public.extent_shadow_hits;

DROP FUNCTION public.topology_id(topology.TopoGeometry);
DROP FUNCTION public.layer_id(topology.TopoGeometry);
DROP FUNCTION public.id(topology.TopoGeometry);
DROP TABLE public.extent_shadow_hits;

-- Prepared statement execution
PREPARE extent_prep(topology.TopoGeometry) AS
	SELECT coalesce(topology.ST_Extent(v)::text, 'NULL')
	FROM (VALUES ($1), (NULL::topology.TopoGeometry)) AS t(v);
SELECT feature INTO TEMP TABLE extent_prep_src
FROM features.land_parcels WHERE feature_name = 'P1';
SELECT feature AS tg FROM extent_prep_src \gset
EXECUTE extent_prep(:'tg');
EXECUTE extent_prep(NULL);
DEALLOCATE extent_prep;
DROP TABLE extent_prep_src;

-- Serial aggregate correctness with parallel planner GUCs enabled vs disabled
-- (_ST_Extent_finalfn is VOLATILE with no combine function, so execution stays serial)
CREATE TABLE features.parallel_parcels (
	id integer NOT NULL,
	feature topology.TopoGeometry NOT NULL,
	pad text NOT NULL DEFAULT repeat('x', 500)
) WITH (parallel_workers = 2);
INSERT INTO features.parallel_parcels (id, feature)
SELECT g, p.feature
FROM generate_series(1, 30) AS g
CROSS JOIN features.land_parcels AS p;
ANALYZE features.parallel_parcels;

BEGIN;
SET LOCAL parallel_setup_cost = 0;
SET LOCAL parallel_tuple_cost = 0;
SET LOCAL min_parallel_table_scan_size = 0;
SET LOCAL max_parallel_workers_per_gather = 2;
SET LOCAL parallel_leader_participation = off;

SELECT 'parallel_parcels',
	topology.ST_Extent(feature)::text
FROM features.parallel_parcels;
COMMIT;

BEGIN;
SET LOCAL max_parallel_workers_per_gather = 0;
SELECT 'serial_parcels',
	topology.ST_Extent(feature)::text
FROM features.parallel_parcels;
COMMIT;

-- Multi-layer aggregation in a single ST_Extent call
SELECT 'multi_layer',
	topology.ST_Extent(feature)::text,
	topology.ST_Extent(feature) = ST_Extent(feature::geometry)
FROM (
	SELECT feature FROM features.traffic_signs
	UNION ALL
	SELECT feature FROM features.city_streets
	UNION ALL
	SELECT feature FROM features.land_parcels
) AS all_feats;

-- Multi-topology aggregation in a single ST_Extent call
SELECT topology.CreateTopology('city_extra', 0) > 0 AS extra_ok;
CREATE TABLE features.extra_pts (id serial primary key);
SELECT NULL FROM topology.AddTopoGeometryColumn('city_extra', 'features', 'extra_pts', 'feature', 'POINT');
INSERT INTO features.extra_pts (feature)
VALUES (topology.toTopoGeom('POINT(100 200)'::geometry, 'city_extra', 1));

SELECT 'multi_topology',
	topology.ST_Extent(feature)::text,
	topology.ST_Extent(feature) = ST_Extent(feature::geometry)
FROM (
	SELECT feature FROM features.land_parcels
	UNION ALL
	SELECT feature FROM features.extra_pts
) AS multi_topo;

SELECT topology.DropTopology('city_extra');

-- GROUP BY across multiple groups (verifies aggcontext reset per group)
SELECT 'group_by', g, coalesce(topology.ST_Extent(tg)::text, 'NULL')
FROM (
	VALUES
		(1, (SELECT feature FROM features.traffic_signs WHERE feature_name = 'S1')),
		(2, NULL::topology.TopoGeometry),
		(3, (SELECT feature FROM features.land_parcels WHERE feature_name = 'P1'))
) AS t(g, tg)
GROUP BY g
ORDER BY g;

-- Invalid topology, layer, and child layer error cases
DO $$
DECLARE
	cid integer;
	msg text;
BEGIN
	SELECT id INTO STRICT cid FROM topology.topology WHERE name = 'city_data';

	BEGIN
		PERFORM topology.ST_Extent((999999, 1, 1, 1)::topology.TopoGeometry);
		RAISE EXCEPTION 'Expected invalid topology error';
	EXCEPTION WHEN OTHERS THEN
		GET STACKED DIAGNOSTICS msg = MESSAGE_TEXT;
		IF msg <> 'Invalid TopoGeometry (unexistent topology id 999999)' THEN
			RAISE EXCEPTION 'Unexpected topology error: %', msg;
		END IF;
	END;

	BEGIN
		PERFORM topology.ST_Extent((cid, 999999, 1, 1)::topology.TopoGeometry);
		RAISE EXCEPTION 'Expected invalid layer error';
	EXCEPTION WHEN OTHERS THEN
		GET STACKED DIAGNOSTICS msg = MESSAGE_TEXT;
		IF msg <> format('Could not find TopoGeometry layer 999999 in topology %s', cid) THEN
			RAISE EXCEPTION 'Unexpected layer error: %', msg;
		END IF;
	END;

	ALTER TABLE topology.layer DROP CONSTRAINT layer_child_fkey;
	INSERT INTO topology.layer(topology_id, layer_id, schema_name, table_name, feature_column, feature_type, level, child_id)
	VALUES (cid, 999997, 'features', 'broken_child_layer', 'tg', 3, 1, 999998);
	BEGIN
		PERFORM topology.ST_Extent((cid, 999997, 1, 3)::topology.TopoGeometry);
		RAISE EXCEPTION 'Expected invalid child layer error';
	EXCEPTION WHEN OTHERS THEN
		GET STACKED DIAGNOSTICS msg = MESSAGE_TEXT;
		IF msg <> format('Invalid layer 999997 in topology %s (unexistent child layer 999998)', cid) THEN
			DELETE FROM topology.layer WHERE topology_id = cid AND layer_id = 999997;
			ALTER TABLE topology.layer
				ADD CONSTRAINT layer_child_fkey
				FOREIGN KEY (topology_id, child_id)
				REFERENCES topology.layer (topology_id, layer_id);
			RAISE EXCEPTION 'Unexpected child layer error: %', msg;
		END IF;
	END;
	DELETE FROM topology.layer WHERE topology_id = cid AND layer_id = 999997;
	ALTER TABLE topology.layer
		ADD CONSTRAINT layer_child_fkey
		FOREIGN KEY (topology_id, child_id)
		REFERENCES topology.layer (topology_id, layer_id);
END
$$;
SELECT 'invalid_errors_ok';

-- Single-statement toTopoGeom visibility (VOLATILE finalfn sees writes from same statement)
SELECT 'single_stmt_totopogeom',
	topology.ST_Extent(
		topology.toTopoGeom(
			'POINT(1 2)'::geometry,
			'city_data',
			(SELECT layer_id FROM topology.layer WHERE table_name = 'traffic_signs')
		)
	)::text;

SELECT 'single_stmt_multi_totopogeom',
	topology.ST_Extent(
		topology.toTopoGeom(
			g,
			'city_data',
			(SELECT layer_id FROM topology.layer WHERE table_name = 'traffic_signs')
		)
	)::text
FROM (
	VALUES ('POINT(100 200)'::geometry), ('POINT(105 210)'::geometry)
) AS v(g);

-- Duplicate-heavy input at the 4095-ID boundary plus 5000 alternating repeats
SELECT topology.CreateTopology('city_dedup', 0) > 0 AS dedup_ok;
CREATE TABLE features.dedup_pts (id serial primary key);
SELECT NULL FROM topology.AddTopoGeometryColumn('city_dedup', 'features', 'dedup_pts', 'tg', 'POINT');
INSERT INTO features.dedup_pts (tg) VALUES
	(topology.toTopoGeom('POINT(1 2)'::geometry, 'city_dedup', 1)),
	(topology.toTopoGeom('POINT(10 20)'::geometry, 'city_dedup', 1));
INSERT INTO features.dedup_pts (tg)
SELECT topology.CreateTopoGeom(
	'city_dedup',
	1,
	1,
	CASE WHEN g = 4095 THEN '{{2,1}}'::topology.TopoElementArray
	     ELSE '{{1,1}}'::topology.TopoElementArray END
)
FROM generate_series(3, 4095) AS g;

SELECT 'dedup_4095_5000_repeats',
	topology.ST_Extent(tg)::text,
	topology.ST_Extent(tg) = ST_Extent(tg::geometry)
FROM (
	SELECT tg FROM features.dedup_pts
	UNION ALL
	SELECT d.tg
	FROM generate_series(1, 5000) AS r
	JOIN features.dedup_pts d ON d.id = 1 + (r % 2)
) AS sub;

SELECT topology.DropTopology('city_dedup');

SELECT topology.DropTopology('city_data');
DROP SCHEMA features CASCADE;

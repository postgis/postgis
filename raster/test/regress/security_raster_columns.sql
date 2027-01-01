-----------------------------------------------------------------------
--
-- Verify that raster_columns does not bind a pre-install text overload.
--
-----------------------------------------------------------------------

SET client_min_messages TO warning;

WITH helper_oids AS (
	SELECT
		'_raster_constraint_info_scale(name,name,name,text)'::regprocedure::oid AS attacker_oid,
		'_raster_constraint_info_scale(name,name,name,character)'::regprocedure::oid AS postgis_oid
), view_dependencies AS (
	SELECT d.refobjid
	FROM pg_catalog.pg_depend AS d
	JOIN pg_catalog.pg_rewrite AS rw ON rw.oid = d.objid
	JOIN pg_catalog.pg_class AS v ON v.oid = rw.ev_class
	WHERE d.classid = 'pg_catalog.pg_rewrite'::regclass
		AND d.refclassid = 'pg_catalog.pg_proc'::regclass
		AND v.oid = 'raster_columns'::regclass
)
SELECT
	NOT EXISTS (
		SELECT 1
		FROM view_dependencies, helper_oids
		WHERE refobjid = attacker_oid
	),
	EXISTS (
		SELECT 1
		FROM view_dependencies, helper_oids
		WHERE refobjid = postgis_oid
	);

CREATE TABLE issue008_raster_columns_source (rast raster);

SELECT scale_x IS NULL AND scale_y IS NULL
FROM raster_columns
WHERE r_table_schema = current_schema()
	AND r_table_name = 'issue008_raster_columns_source'
	AND r_raster_column = 'rast';

DROP TABLE issue008_raster_columns_source;

-- Verify raster_columns and raster_overviews bind only pg_catalog operators
-- even when a pre-install =(oid, regtype) existed in the install schema.
SELECT v.relname, op_n.nspname, op.oprname
FROM pg_catalog.pg_class AS v
JOIN pg_catalog.pg_rewrite AS rw ON rw.ev_class = v.oid
JOIN pg_catalog.pg_depend AS d
	ON d.classid = 'pg_catalog.pg_rewrite'::pg_catalog.regclass
	AND d.objid = rw.oid
	AND d.refclassid = 'pg_catalog.pg_operator'::pg_catalog.regclass
JOIN pg_catalog.pg_operator AS op ON op.oid = d.refobjid
JOIN pg_catalog.pg_namespace AS op_n ON op_n.oid = op.oprnamespace
WHERE v.oid IN ('raster_columns'::regclass, 'raster_overviews'::regclass)
	AND op_n.nspname <> 'pg_catalog';

CREATE TABLE sec_geom_shadow_src (geom geometry(Point, 4326));
SELECT populate_geometry_columns('sec_geom_shadow_src'::regclass);
DROP TABLE sec_geom_shadow_src;

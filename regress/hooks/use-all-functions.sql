DO $BODY$
DECLARE
	rec RECORD;
	missing regprocedure;
BEGIN
	DROP SCHEMA IF EXISTS postgis_upgrade_test_data CASCADE;
	CREATE SCHEMA postgis_upgrade_test_data;
	FOR rec IN
		SELECT
			array_agg(
				format('%s.%I(%s)', pronamespace::regnamespace, proname,
					array_to_string(ARRAY(
						SELECT CASE
							-- A cast of NULL to the table row type would
							-- prevent the upgrade from adding useslargeids.
							WHEN arg = to_regtype('topology.topology')
								THEN 'topology.FindTopology(NULL::integer)'
							ELSE format('NULL::%s', arg::regtype)
						END
						FROM unnest(proargtypes) AS args(arg)
					), ',')
				)
				||
				CASE WHEN prokind = 'w' THEN ' OVER()' ELSE '' END
				|| '::text as f' || oid
			) f
		FROM pg_catalog.pg_proc
		WHERE
		pronamespace::regnamespace::text !~ '^pg_'
		AND pronamespace::regnamespace::text <> 'information_schema'
		-- We only consider normal and window functions
		-- ( not aggregates or procedures )
		AND prokind in ('f','w')
		-- Skip function known to be problematic
		AND proname NOT IN (
			'st_approxquantile' -- https://trac.osgeo.org/postgis/ticket/5498
		)
		-- Skip functions using VARIADIC or OUTPUT arguments
		AND ( NOT coalesce(proargmodes, '{}') && ARRAY['v', 'o']::"char"[] )
		-- Skip function having arguments of internal types
		AND ( NOT proargtypes::oid[] && ARRAY ['internal'::regtype]::oid[] )
		-- Skip function having anyelement return type, to avoid:
		-- ERROR:  function returning record called in context that cannot accept type record
		AND ( NOT prorettype = ANY( ARRAY ['anyelement'::regtype] ) )
	LOOP
		EXECUTE format(
			'CREATE VIEW postgis_upgrade_test_data.locking_view AS SELECT %s',
			array_to_string(rec.f, ',')
		);
	END LOOP;

	-- Check the selected overloads by OID, not just by name.
	SELECT p.oid::regprocedure INTO missing
	FROM pg_catalog.pg_proc p
	WHERE p.pronamespace = to_regnamespace('topology')
	  AND p.proargtypes[0] = to_regtype('topology.topology')
	  AND p.prokind IN ('f', 'w')
	  AND ( NOT coalesce(p.proargmodes, '{}') && ARRAY['v', 'o']::"char"[] )
	  AND ( NOT p.proargtypes::oid[] && ARRAY['internal'::regtype]::oid[] )
	  AND ( NOT p.prorettype = ANY( ARRAY['anyelement'::regtype] ) )
	  AND NOT EXISTS (
		SELECT 1
		FROM pg_catalog.pg_depend d
		JOIN pg_catalog.pg_rewrite r ON r.oid = d.objid
		WHERE d.classid = 'pg_rewrite'::regclass
		  AND d.refclassid = 'pg_proc'::regclass
		  AND d.refobjid = p.oid
		  AND r.ev_class = 'postgis_upgrade_test_data.locking_view'::regclass
	);
	IF FOUND THEN
		RAISE EXCEPTION 'locking_view does not depend on %', missing;
	END IF;
END;
$BODY$ LANGUAGE 'plpgsql';


SELECT 'INFO: Most PostGIS functions locked into view usage';

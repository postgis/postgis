DO $$
DECLARE
	line geometry;
	ids bigint[];
	actual geometry;
	validation_errors integer;
BEGIN
	PERFORM topology.CreateTopology('coincident_node', 0, 0);
	FOREACH line IN ARRAY ARRAY[
		ST_GeomFromText('LINESTRING(1.00000000000002 0.5, 2.49999999999998 2)', 0),
		ST_GeomFromText('LINESTRING(1.5 1, -2 0.99999999999999001)', 0)
	]::geometry[] LOOP
		SELECT array_agg(id)
		INTO ids
		FROM topology.TopoGeo_AddLineString('coincident_node', line, 0) AS id;

		SELECT ST_UnaryUnion(ST_Collect(geom))
		INTO actual
		FROM coincident_node.edge_data
		WHERE edge_id = ANY (SELECT abs(id) FROM unnest(ids) AS id);

		IF actual IS NULL OR ST_HausdorffDistance(actual, ST_Node(line)) >
		   3.6e-15 * greatest(abs(ST_XMin(line)), abs(ST_XMax(line)), abs(ST_YMin(line)), abs(ST_YMax(line))) THEN
			RAISE EXCEPTION 'returned edge linework does not cover input %', ST_AsText(line);
		END IF;
	END LOOP;

	SELECT count(*) INTO validation_errors
	FROM topology.ValidateTopology('coincident_node');
	IF validation_errors <> 0 THEN
		RAISE EXCEPTION 'ValidateTopology returned % errors', validation_errors;
	END IF;

	RAISE NOTICE 'coincident-node|loaded|valid|linework';
	PERFORM set_config('client_min_messages', 'warning', true);
	PERFORM topology.DropTopology('coincident_node');
END $$;

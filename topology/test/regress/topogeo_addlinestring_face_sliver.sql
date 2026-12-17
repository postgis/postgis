SET client_min_messages TO WARNING;

CREATE FUNCTION pg_temp.check_small_crossing_edge()
RETURNS text LANGUAGE plpgsql AS $$
DECLARE
	first_line geometry :=
		'LINESTRING(-1000000 -1000000,-8 -8,-8 -8,-8 -8,6.638439417772235e-65 1000000,-8.000000000000004 -8.000000000000002)'::geometry;
	second_line geometry :=
		'LINESTRING(-8 -8,-8 -8,-8 -8,1000000 1.1333655716621688e-306,1000000 -1.0456449759480307e-143,-1000000 9.73e-322)'::geometry;
	accepted boolean := false;
	valid boolean;
	linework_preserved boolean;
	err text;
BEGIN
	PERFORM topology.CreateTopology('face_sliver', 0, 0);
	PERFORM 1 FROM topology.TopoGeo_AddLineString('face_sliver', first_line, 1.0000000000000001e-09);
	BEGIN
		PERFORM 1 FROM topology.TopoGeo_AddLineString('face_sliver', second_line, 0);
		accepted := true;
	EXCEPTION WHEN OTHERS THEN
		err := SQLERRM;
	END;

	SELECT NOT EXISTS (SELECT FROM topology.ValidateTopology('face_sliver')) INTO valid;
	IF accepted THEN
		EXECUTE 'SELECT ST_HausdorffDistance(ST_UnaryUnion(ST_Collect(geom)), $1) <= 1e-8 FROM face_sliver.edge_data'
			INTO linework_preserved USING ST_UnaryUnion(ST_Collect(first_line, second_line));
		IF valid AND linework_preserved THEN
			PERFORM topology.DropTopology('face_sliver');
			RETURN 'inserted valid linework';
		END IF;
		PERFORM topology.DropTopology('face_sliver');
		RETURN 'FAIL: accepted invalid or incomplete linework';
	END IF;

	EXECUTE 'SELECT ST_HausdorffDistance(ST_UnaryUnion(ST_Collect(geom)), $1) <= 1e-8 FROM face_sliver.edge_data'
		INTO linework_preserved USING ST_UnaryUnion(first_line);
	PERFORM topology.DropTopology('face_sliver');
	IF valid AND linework_preserved AND err LIKE 'SQL/MM Spatial exception - non-boundary intersection with edge %' THEN
		RETURN 'refused invalid sliver';
	END IF;
	RETURN format('FAIL: error=%s valid=%s linework=%s', err, valid, linework_preserved);
END;
$$;

SELECT pg_temp.check_small_crossing_edge();

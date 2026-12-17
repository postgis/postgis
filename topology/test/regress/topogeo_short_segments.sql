BEGIN;
SET LOCAL client_min_messages = warning;
CREATE TEMP TABLE short_segment_results (exponent int, first_ok boolean, repeat_ok boolean, shared_safe boolean, crossing_safe boolean);
DO $$
DECLARE
  exponent int;
  length float8;
  line geometry;
  shared geometry;
  crossing geometry;
  first_edge bigint;
  before_count bigint;
  before_nodes bigint;
  before_geom text;
  status text;
  valid_rows bigint;
  covered boolean;
BEGIN
  FOREACH exponent IN ARRAY ARRAY[-154,-155,-160,-170,-200,-300] LOOP
    IF to_regnamespace('short_segment') IS NOT NULL THEN PERFORM topology.DropTopology('short_segment'); END IF;
    PERFORM topology.CreateTopology('short_segment',0,0);
    length := ('1e' || exponent)::float8;
    line := ST_MakeLine(ST_MakePoint(0,0),ST_MakePoint(length,0));
    shared := ST_MakeLine(ST_MakePoint(0,0),ST_MakePoint(-length,0));
    crossing := ST_MakeLine(ST_MakePoint(length/2,-length/2),ST_MakePoint(length/2,length/2));

    status := 'loaded';
    BEGIN PERFORM topology.TopoGeo_AddLineString('short_segment',line,0);
    EXCEPTION WHEN OTHERS THEN status := 'refused'; END;
    SELECT count(*) INTO valid_rows FROM topology.ValidateTopology('short_segment');
    SELECT count(*) = 1 AND bool_and(ST_AsEWKB(geom) = ST_AsEWKB(line)) INTO covered FROM short_segment.edge_data;
    IF status <> 'loaded' OR (SELECT count(*) FROM short_segment.edge_data) <> 1 OR
       (SELECT count(*) FROM short_segment.node) <> 2 OR valid_rows <> 0 OR covered IS DISTINCT FROM true OR
       NOT EXISTS (SELECT 1 FROM short_segment.edge_data WHERE ST_Equals(geom,line)) THEN
      RAISE EXCEPTION 'first short segment failed at 1e%',exponent;
    END IF;
    SELECT edge_id INTO first_edge FROM short_segment.edge_data;

    status := 'loaded';
    BEGIN PERFORM topology.TopoGeo_AddLineString('short_segment',line,0);
    EXCEPTION WHEN OTHERS THEN status := 'refused'; END;
    IF status <> 'loaded' OR (SELECT count(*) FROM short_segment.edge_data) <> 1 OR
       (SELECT edge_id FROM short_segment.edge_data) <> first_edge OR
       (SELECT count(*) FROM topology.ValidateTopology('short_segment')) <> 0 THEN
      RAISE EXCEPTION 'repeat short segment failed at 1e%',exponent;
    END IF;

    SELECT count(*), string_agg(encode(ST_AsEWKB(geom),'hex'),',' ORDER BY edge_id) INTO before_count,before_geom FROM short_segment.edge_data;
    SELECT count(*) INTO before_nodes FROM short_segment.node;
    status := 'loaded';
    BEGIN PERFORM topology.TopoGeo_AddLineString('short_segment',shared,0);
    EXCEPTION WHEN OTHERS THEN status := 'refused'; END;
    SELECT count(*) INTO valid_rows FROM topology.ValidateTopology('short_segment');
    covered := false;
    IF NOT ((status = 'refused' AND valid_rows = 0 AND (SELECT count(*) FROM short_segment.edge_data) = before_count AND
        (SELECT count(*) FROM short_segment.node) = before_nodes AND
        (SELECT string_agg(encode(ST_AsEWKB(geom),'hex'),',' ORDER BY edge_id) IS NOT DISTINCT FROM before_geom FROM short_segment.edge_data))) THEN
      RAISE EXCEPTION 'shared endpoint outcome unsafe at 1e%',exponent;
    END IF;

    SELECT count(*), string_agg(encode(ST_AsEWKB(geom),'hex'),',' ORDER BY edge_id) INTO before_count,before_geom FROM short_segment.edge_data;
    SELECT count(*) INTO before_nodes FROM short_segment.node;
    status := 'loaded';
    BEGIN PERFORM topology.TopoGeo_AddLineString('short_segment',crossing,0);
    EXCEPTION WHEN OTHERS THEN status := 'refused'; END;
    SELECT count(*) INTO valid_rows FROM topology.ValidateTopology('short_segment');
    covered := false;
    IF NOT ((status = 'refused' AND valid_rows = 0 AND (SELECT count(*) FROM short_segment.edge_data) = before_count AND
        (SELECT count(*) FROM short_segment.node) = before_nodes AND
        (SELECT string_agg(encode(ST_AsEWKB(geom),'hex'),',' ORDER BY edge_id) IS NOT DISTINCT FROM before_geom FROM short_segment.edge_data))) THEN
      RAISE EXCEPTION 'crossing outcome unsafe at 1e%',exponent;
    END IF;
    INSERT INTO short_segment_results VALUES (exponent,true,true,true,true);
  END LOOP;
END $$;
TABLE short_segment_results;
ROLLBACK;

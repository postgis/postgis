-- A self-revisiting ring must not keep generating nearly identical pieces.
BEGIN;
SELECT NULL FROM topology.CreateTopology('poly_run', 0, 0);
SET LOCAL statement_timeout = '15s';
SET LOCAL client_min_messages = WARNING;
DO $$
BEGIN
    BEGIN
        PERFORM topology.TopoGeo_AddPolygon(
            'poly_run',
            'POLYGON((1 1,1.0000000000000007 1.0000000000000007,0 -1000000,1.5e-323 -999999.9999999997,1.5e-323 -999999.9999999997,1.0000000000000007 1.0000000000000007,0 -1000000,0 0,1 1))'::geometry,
            0);
    EXCEPTION WHEN OTHERS THEN
        -- Different noding results can hit the work limit or require an
        -- unsafe snap. Other errors, including cancellation, fail the test.
        IF SQLERRM <> '_lwt_AddLine: TopoGeo_AddLineString component re-noding exceeded its work limit'
            AND SQLERRM !~ '^_lwt_[[:alnum:]_]+: snapping edge [0-9]+ to new node moves it past (edge|node) [0-9]+$'
            AND SQLERRM !~ '^_lwt_[[:alnum:]_]+: snapping edges [0-9]+ and [0-9]+ to new node would create a non-boundary intersection$'
        THEN
            RAISE;
        END IF;

        -- The subtransaction must have rolled back any partial load.
        IF EXISTS (SELECT 1 FROM poly_run.node)
            OR EXISTS (SELECT 1 FROM poly_run.edge_data)
            OR EXISTS (SELECT 1 FROM poly_run.relation)
            OR (SELECT count(*) FROM poly_run.face) <> 1
            OR NOT EXISTS (SELECT 1 FROM poly_run.face WHERE face_id = 0 AND mbr IS NULL)
        THEN
            RAISE EXCEPTION 'Refused polygon load left topology changes';
        END IF;
    END;
END;
$$;
SELECT count(*) AS validatetopology_rows
FROM topology.ValidateTopology('poly_run');
ROLLBACK;

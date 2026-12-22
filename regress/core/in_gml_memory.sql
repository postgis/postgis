-- Repeated parser errors must release libxml2 documents in one backend.
DO $$
DECLARE
    rejected integer := 0;
    rss_before integer;
    rss_after integer;
    bad_gml text;
    error_message text;
BEGIN
    -- The parser rejects this after building the large XML document.
    bad_gml := '<gml:Point payload="' || repeat('x', 8192) || '"><gml:pos>1 x</gml:pos></gml:Point>';

    SELECT substring(pg_read_file('/proc/self/status')
                     FROM 'VmRSS:[[:space:]]+([0-9]+)')::integer
      INTO rss_before;
    IF rss_before IS NULL THEN
        RAISE EXCEPTION 'could not read backend RSS before GML loop';
    END IF;

    FOR i IN 1..20000 LOOP
        BEGIN
            PERFORM ST_GeomFromGML(bad_gml);
        EXCEPTION WHEN OTHERS THEN
            GET STACKED DIAGNOSTICS error_message = MESSAGE_TEXT;
            IF error_message = 'lwgeom_from_gml_opts: invalid GML representation' THEN
                rejected := rejected + 1;
            ELSE
                RAISE;
            END IF;
        END;
    END LOOP;
    IF rejected != 20000 THEN
        RAISE EXCEPTION 'expected 20000 rejected documents, got %', rejected;
    END IF;

    SELECT substring(pg_read_file('/proc/self/status')
                     FROM 'VmRSS:[[:space:]]+([0-9]+)')::integer
      INTO rss_after;
    IF rss_after IS NULL THEN
        RAISE EXCEPTION 'could not read backend RSS after GML loop';
    END IF;
    IF rss_after - rss_before > 65536 THEN
        RAISE EXCEPTION 'repeated GML errors increased backend RSS by % kB',
            rss_after - rss_before;
    END IF;
END;
$$;

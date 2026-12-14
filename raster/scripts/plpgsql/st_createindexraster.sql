-- Load this optional function in a schema of your choice with postgis_raster
-- on the search path. Use a separate schema if you also use PostGIS Add-ons.
--
-- Number every pixel, including NoData, starting at zero down the first
-- column. For IDs starting at one across the first row, use
-- SELECT ST_DumpValues(ST_CreateIndexRaster(ST_MakeEmptyRaster(3, 2, 0, 0, 1),
--     startvalue => 1, columnfirst => false), 1);  -- {{1,2,3},{4,5,6}}
--
-- Set incwithx or incwithy to false to start at the right or bottom edge.
-- Set rowscanorder to false to reverse direction on alternate scans.
-- falsecolinc and falserowinc override the steps along the x and y axes.
-- With columnfirst, the defaults are the height and 1. For rows, they are
-- 1 and the width. Choose a pixel type that can store the full ID range.
CREATE OR REPLACE FUNCTION ST_CreateIndexRaster(rast raster,
                                                pixeltype text DEFAULT '32BUI',
                                                startvalue int DEFAULT 0,
                                                incwithx boolean DEFAULT true,
                                                incwithy boolean DEFAULT true,
                                                columnfirst boolean DEFAULT true,
                                                rowscanorder boolean DEFAULT true,
                                                falsecolinc int DEFAULT NULL,
                                                falserowinc int DEFAULT NULL)
RETURNS raster AS
$BODY$
DECLARE
    w int := ST_Width(rast);
    h int := ST_Height(rast);
    x text := CASE WHEN incwithx IS FALSE THEN format('(%s - [rast.x])', w)
                   ELSE '([rast.x] - 1)' END;
    y text := CASE WHEN incwithy IS FALSE THEN format('(%s - [rast.y])', h)
                   ELSE '([rast.y] - 1)' END;
    scan_offset text;
    pixel_offset text;
    scan_count int;
    scan_length int;
    stride int;
    step int;
    span bigint;
    last_id bigint;
    sample_id bigint;
    sample raster := ST_MakeEmptyRaster(1, 1, 0, 0, 1);
    expr text;
BEGIN
    IF rast IS NULL THEN
        RETURN NULL;
    END IF;
    IF falsecolinc <= 0 OR falserowinc <= 0 THEN
        RAISE EXCEPTION 'Column and row increments must be positive' USING ERRCODE = 'invalid_parameter_value';
    END IF;
    IF w = 0 OR h = 0 THEN
        RETURN rast;
    END IF;

    -- A scan covers one column or row. The stride separates scan starts.
    IF COALESCE(columnfirst, true) THEN
        scan_offset := x;
        pixel_offset := y;
        scan_count := w;
        scan_length := h;
        stride := COALESCE(falsecolinc, h);
        step := COALESCE(falserowinc, 1);
    ELSE
        scan_offset := y;
        pixel_offset := x;
        scan_count := h;
        scan_length := w;
        stride := COALESCE(falserowinc, w);
        step := COALESCE(falsecolinc, 1);
    END IF;

    span := (scan_length - 1)::bigint * step;
    IF stride <= span THEN
        RAISE EXCEPTION 'Increment between scans (%) must exceed the span of one scan (%)',
            stride, span USING ERRCODE = 'invalid_parameter_value';
    END IF;

    startvalue := COALESCE(startvalue, 0);
    pixeltype := COALESCE(pixeltype, '32BUI');
    last_id := startvalue + (scan_count - 1)::bigint * stride + span;

    -- Check the actual pixel conversion before it can clamp or round IDs.
    -- Integer bands need only the endpoints. For floats, check each active
    -- increment one step inward from both ends. The spacing of representable
    -- values only gets finer towards zero, so these steps work throughout.
    FOREACH sample_id IN ARRAY ARRAY[
        startvalue, last_id,
        CASE WHEN scan_count > 1 THEN startvalue::bigint + stride END,
        CASE WHEN scan_count > 1 THEN last_id - stride END,
        CASE WHEN scan_length > 1 THEN startvalue::bigint + step END,
        CASE WHEN scan_length > 1 THEN last_id - step END
    ] LOOP
        IF sample_id IS NOT NULL AND
           ST_Value(ST_AddBand(sample, pixeltype, sample_id::float8), 1, 1)::numeric IS DISTINCT FROM sample_id::numeric THEN
            RAISE EXCEPTION 'Index % cannot be stored exactly as %', sample_id, pixeltype
                USING ERRCODE = 'numeric_value_out_of_range';
        END IF;
    END LOOP;

    IF rowscanorder IS FALSE THEN
        pixel_offset := format('(CASE WHEN %1$s %% 2 = 0 THEN %2$s ELSE %3$s - %2$s END)',
                               scan_offset, pixel_offset, scan_length - 1);
    END IF;
    expr := format('%s::bigint + %s::bigint * %s + %s::bigint * %s',
                   startvalue, scan_offset, stride, pixel_offset, step);

    -- Only the grid matters. The new band has no NoData value, so zero is valid.
    RETURN ST_MapAlgebra(ST_AddBand(ST_MakeEmptyRaster(rast), pixeltype), pixeltype, expr);
END;
$BODY$
LANGUAGE plpgsql VOLATILE;

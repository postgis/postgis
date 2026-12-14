-- Limit COPY to one tile so that one input spans several batches.
SELECT file_id, count(*) > 1, bool_and(filename = CASE file_id
    WHEN 41 THEN 'WarpGridWest.tif' WHEN 42 THEN 'WarpGridEast.tif' END)
FROM loadedrast GROUP BY file_id ORDER BY file_id;

SELECT file_id, count(*) > 0, bool_and(filename = CASE file_id
    WHEN 41 THEN 'WarpGridWest.tif' WHEN 42 THEN 'WarpGridEast.tif' END)
FROM o_2_loadedrast GROUP BY file_id ORDER BY file_id;

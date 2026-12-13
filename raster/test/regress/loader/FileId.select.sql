SELECT file_id, count(*) > 1, count(DISTINCT filename) FROM loadedrast GROUP BY file_id ORDER BY file_id;
SELECT file_id, count(*) > 0, count(DISTINCT filename) FROM o_2_loadedrast GROUP BY file_id ORDER BY file_id;

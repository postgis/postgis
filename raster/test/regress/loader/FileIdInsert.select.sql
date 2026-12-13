SELECT file_id, count(*) > 1, bool_and(ST_SRID(rast) = 3857) FROM loadedrast GROUP BY file_id;

SELECT 'base', count(*), count(DISTINCT filename) FROM loadedrast;
SELECT 'ov2', count(*), count(DISTINCT filename) FROM o_2_loadedrast;
SELECT 'ov4', count(*), count(DISTINCT filename) FROM o_4_loadedrast;
DROP TABLE o_4_loadedrast, o_2_loadedrast, loadedrast;

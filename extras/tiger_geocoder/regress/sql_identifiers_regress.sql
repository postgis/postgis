DO $$
BEGIN
    IF NOT EXISTS (SELECT 1 FROM pg_catalog.pg_namespace WHERE nspname = 'tiger_data') THEN
        CREATE SCHEMA tiger_data;
    END IF;
END
$$;

SELECT tiger.SetSearchPathForInstall('normal schema') = 'normal schema has been made primary for install';
SELECT pg_catalog.current_setting('search_path') LIKE '"normal schema",%';
SET search_path TO public;

CREATE TABLE tiger_data."normal edges" (zipl text, zipr text);
CREATE INDEX "normal index" ON tiger_data."normal edges" (zipl);
CREATE TABLE tiger_data."normal featnames" (gid integer, tlid bigint, fullname text);

SELECT position('CREATE INDEX "idx_tiger_data_normal edges_zipl" ON tiger_data."normal edges" USING btree("zipl");'
    IN tiger.missing_indexes_generate_script()) > 0;
SELECT position('DROP INDEX tiger_data."normal index";'
    IN tiger.drop_indexes_generate_script('tiger_data')) > 0;
SELECT position('FROM ONLY tiger_data."normal featnames" As f'
    IN tiger.drop_dupe_featnames_generate_script()) > 0;

DROP TABLE tiger_data."normal featnames";
DROP TABLE tiger_data."normal edges";

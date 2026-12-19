SELECT srid, pg_get_constraintdef(oid) FROM "Map data".spatial_ref_sys, pg_constraint
WHERE conrelid = '"Map data".spatial_ref_sys'::regclass AND contype = 'c';
DROP TABLE "Map data".spatial_ref_sys;
DROP SCHEMA "Map data";
SELECT srid, auth_name FROM "Map Tools".spatial_ref_sys ORDER BY srid;
SELECT name FROM "Map Tools".roads ORDER BY name COLLATE "C";
SELECT count(*) FROM "Map Tools".omitted;
SELECT 'verbose-list', kept, omitted, srids FROM "Map Tools".filtered_counts;
SELECT 'multiline-insert', count(*), bool_and(actual.value = expected.value)
FROM "Map Tools".messages AS actual CROSS JOIN "Map Tools".expected_messages AS expected;
SELECT 'srs-constraints', array_agg(contype::text ORDER BY contype)
FROM pg_constraint
WHERE conrelid = '"Map Tools".spatial_ref_sys'::regclass AND contype IN ('c', 'p');
DROP TRIGGER reject_srs_update ON "Map Tools".spatial_ref_sys;
DROP FUNCTION "Map Tools".reject_srs_update();
DROP TABLE "Map Tools".spatial_ref_sys, "Map Tools".roads, "Map Tools".omitted,
           "Map Tools".filtered_counts, "Map Tools".messages, "Map Tools".expected_messages;
DROP SCHEMA "Map Tools";

DROP SCHEMA sec120_shadow CASCADE;
-- The old unconditional delete removed an unowned SRID; detect it before removing our own marker.
SELECT count(*) = 1 AS marker_present
FROM :schema spatial_ref_sys WHERE srid = 998888 \gset
\if :marker_present
\else
\echo 'unpackaged schema test removed an unrelated SRID'
\quit 1
\endif
DELETE FROM :schema spatial_ref_sys WHERE srid = 998888;

CREATE SCHEMA sec120_shadow;
CREATE FUNCTION sec120_shadow.postgis_full_version() RETURNS text
  LANGUAGE sql AS 'SELECT ''shadow''::text';
-- The old unconditional delete removed an unowned SRID; seed a marker so the test can detect that deletion before cleaning up its own row.
INSERT INTO :schema spatial_ref_sys (srid, auth_name, auth_srid, srtext, proj4text)
VALUES (998888, 'PostGIS regression', 998888, '', '');

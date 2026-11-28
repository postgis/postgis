CREATE SCHEMA sec120_shadow;
CREATE FUNCTION sec120_shadow.postgis_full_version() RETURNS text
  LANGUAGE sql AS 'SELECT ''shadow''::text';

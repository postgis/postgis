-- Create an overload before postgis_raster defines raster_columns.
-- Its result is a harmless marker for function-resolution tests.
CREATE FUNCTION _raster_constraint_info_scale(
	rastschema name,
	rasttable name,
	rastcolumn name,
	axis text
)
	RETURNS double precision
	AS 'SELECT -8008.0::double precision'
	LANGUAGE 'sql' IMMUTABLE STRICT;

-- Create an exact-match =(oid, regtype) before raster_columns and
-- raster_overviews are defined to catch unqualified regtype comparisons.
CREATE FUNCTION sec_eq_oid_regtype(a oid, b regtype)
	RETURNS boolean
	AS 'SELECT a OPERATOR(pg_catalog.=) b::pg_catalog.oid'
	LANGUAGE 'sql' IMMUTABLE STRICT;
CREATE OPERATOR = (
	LEFTARG = oid,
	RIGHTARG = regtype,
	PROCEDURE = sec_eq_oid_regtype
);

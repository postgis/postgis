-- See https://trac.osgeo.org/postgis/ticket/5633
DO $BODY$
BEGIN
	-- PostgreSQL 19 removed support for disabling standard-conforming strings.
	IF current_setting('server_version_num')::integer < 190000 THEN
		EXECUTE format(
			$$
				ALTER DATABASE %I
				SET standard_conforming_strings to off
			$$,
			current_database()
		);

		EXECUTE format(
			$$
				ALTER DATABASE %I
				SET escape_string_warning to on
			$$,
			current_database()
		);
	END IF;
END;
$BODY$ LANGUAGE 'plpgsql';

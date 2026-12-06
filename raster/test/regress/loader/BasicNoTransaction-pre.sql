CREATE TABLE loadedrast_xact_log (xid xid8);
CREATE OR REPLACE FUNCTION test_loadedrast_xact_fn()
RETURNS event_trigger LANGUAGE plpgsql AS $$
BEGIN
	IF EXISTS (
		SELECT 1 FROM pg_event_trigger_ddl_commands()
		WHERE command_tag = 'ALTER TABLE'
			AND object_identity LIKE '%loadedrast%'
	) THEN
		INSERT INTO loadedrast_xact_log VALUES (pg_current_xact_id());
	END IF;
END;
$$;
CREATE EVENT TRIGGER test_loadedrast_xact_trg
	ON ddl_command_end WHEN TAG IN ('ALTER TABLE')
	EXECUTE FUNCTION test_loadedrast_xact_fn();

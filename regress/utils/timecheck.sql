-- Timing checks for regress/core/interrupt*.sql: a statement cancelled by
-- statement_timeout has to return within the tolerance.
--
-- The tolerance has gone back and forth; do not repeat these:
--   2014-2024  fixed per test, raised from 150 to 350 ms step by step, each
--              time a CI machine was late.
--   2026-07    relative: each predicate first run uninterrupted, 0.9 of that
--              time tolerated. Replaced by a fixed 500 ms in 2026-08.
--   2026-11    relative to a timed pg_sleep(2): measured the sleep, not the
--              tested function.
-- Now: one constant in _timecheck() below, 3100 ms, times
-- test.executor_slow_factor. That is twice the worst lateness seen (1.54 s);
-- every timed statement runs at least five times longer when not interrupted.
-- Late again: raise the constant, or set test.executor_slow_factor on that
-- runner.

CREATE FUNCTION _timecheck_start() RETURNS void
AS $$
BEGIN
  UPDATE _time SET t = clock_timestamp();
END;
$$ LANGUAGE 'plpgsql' VOLATILE;

CREATE FUNCTION _timecheck(label text) RETURNS text
AS $$
DECLARE
  -- The one tolerance of every interrupt check: see the top of this file.
  tolerated INTERVAL := '3100ms';
  ret TEXT;
  lap INTERVAL;
	rec RECORD;
BEGIN
	-- We use now() here to get the time at the
	-- start of the transaction, which started when
	-- this function was called, so the earliest
	-- posssible time
  SELECT now()-t lap, sf slow_factor
	FROM _time INTO rec;

	RAISE DEBUG 'Requested tolerance: %', tolerated;
	RAISE DEBUG 'Slow factor: %', rec.slow_factor;

	tolerated := tolerated * rec.slow_factor;

	RAISE DEBUG 'Resulting tolerance: %', tolerated;
	RAISE DEBUG 'Measured interrupt duration: %', rec.lap;

  IF rec.lap <= tolerated THEN
		ret := format(
			'%s interrupted on time',
			label
		);
  ELSE
		ret := format(
			'%s interrupted late: %s (%s tolerated)',
			label, rec.lap, tolerated
		);
  END IF;


  UPDATE _time SET t = clock_timestamp();

  RETURN ret;
END;
$$ LANGUAGE 'plpgsql' VOLATILE;

CREATE TEMPORARY TABLE _time AS
SELECT
	now() t,
	COALESCE(
    current_setting('test.executor_slow_factor', true),
    '1'
  )::float8 sf;

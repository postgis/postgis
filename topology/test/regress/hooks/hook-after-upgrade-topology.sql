-- See https://trac.osgeo.org/postgis/ticket/5102
SELECT topology.CopyTopology('upgrade_test', 'upgrade_test_copy');
DO $test$
BEGIN
  IF NOT EXISTS (
    SELECT 1 FROM upgrade_test.domain_test
    WHERE a = '{1,2}'::topology.topoelement
      AND b = '{{2,3}}'::topology.topoelementarray
  ) THEN
    RAISE EXCEPTION 'topoelement domain storage was not rewritten';
  END IF;
END
$test$;

INSERT INTO upgrade_test.domain_test values (
  '{1,2}'::topology.topoelement,
  '{{2,3}}'::topology.topoelementarray
);

SELECT * FROM topology.layer;

INSERT INTO upgrade_test.domain_test values (
  '{1,2}'::topology.topoelement,
  '{{2,3}}'::topology.topoelementarray
);

SELECT topology.DropTopology('upgrade_test');
SELECT topology.DropTopology('upgrade_test_copy');


#!/bin/sh

#
# PostGIS - Spatial Types for PostgreSQL
# http://postgis.net
#
# Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
#
# This is free software; you can redistribute and/or modify it under
# the terms of the GNU General Public Licence. See the COPYING file.
#

set -eu

# Run against a server where postgis and postgis_topology are available.
EXPORTER=$1
IMPORTER=$2
WORKDIR=$(mktemp -d "${PGIS_REG_TMPDIR:-${TMPDIR:-/tmp}}/pgtopo_import_test.XXXXXX")
SOURCE_DB=
TARGET_DB=

cleanup()
{
	test -z "${SOURCE_DB}" || dropdb "${SOURCE_DB}"
	test -z "${TARGET_DB}" || dropdb "${TARGET_DB}"
	rm -rf "${WORKDIR}"
}
trap cleanup 0

createdb "pgtopo_import_source_$$"
SOURCE_DB="pgtopo_import_source_$$"
createdb "pgtopo_import_target_$$"
TARGET_DB="pgtopo_import_target_$$"

psql -Xq -v ON_ERROR_STOP=1 "${SOURCE_DB}" <<'SQL'
CREATE EXTENSION postgis;
CREATE EXTENSION postgis_topology;
SELECT topology.CreateTopology('topo5284');
CREATE SCHEMA "a'b";
CREATE TABLE "a'b".features (id integer PRIMARY KEY);
SELECT topology.AddTopoGeometryColumn('topo5284', 'a''b', 'features', 'old_topo', 'POINT');
INSERT INTO "a'b".features VALUES
  (1, topology.toTopoGeom('POINT(1 2)'::geometry, 'topo5284', 1)),
  (2, NULL),
  (3, topology.CreateTopoGeom('topo5284', 1, 1)),
  (4, NULL);
-- Reproduce an old importer's assignment to a NULL composite.
UPDATE "a'b".features SET old_topo.topology_id = 1 WHERE id = 4;
ALTER TABLE "a'b".features RENAME COLUMN old_topo TO "new.topo";
ALTER TABLE "a'b".features ADD COLUMN old_topo integer;
SQL

psql -Xq -v ON_ERROR_STOP=1 "${TARGET_DB}" <<'SQL'
CREATE EXTENSION postgis;
CREATE EXTENSION postgis_topology;
SELECT topology.CreateTopology('occupied');
CREATE FUNCTION public.topology_id(topology.TopoGeometry) RETURNS integer
LANGUAGE sql IMMUTABLE AS 'SELECT 2';
CREATE FUNCTION public.layer_id(topology.TopoGeometry) RETURNS integer
LANGUAGE sql IMMUTABLE AS 'SELECT 1';
CREATE FUNCTION public.type(topology.TopoGeometry) RETURNS integer
LANGUAGE sql IMMUTABLE AS 'SELECT 1';
SQL

"${EXPORTER}" -f "${WORKDIR}/topology.tgz" "${SOURCE_DB}" topo5284
"${IMPORTER}" -f "${WORKDIR}/topology.tgz" topo5284 > "${WORKDIR}/restore.sql"
psql -Xq -v ON_ERROR_STOP=1 "${TARGET_DB}" -f "${WORKDIR}/restore.sql"

result=$(psql -XAt -v ON_ERROR_STOP=1 "${TARGET_DB}" <<'SQL'
ANALYZE "a'b".features;
SELECT ST_EstimatedExtent('a''b', 'features', 'new.topo');
SELECT feature_column, topology_id FROM topology.layer;
SELECT ("new.topo").topology_id, ST_AsText("new.topo"::geometry) FROM "a'b".features WHERE id = 1;
SELECT count(*) FROM "a'b".features WHERE "new.topo" IS NOT DISTINCT FROM NULL;
SELECT ("new.topo").topology_id, ("new.topo").id FROM "a'b".features WHERE id = 3;
SELECT conname FROM pg_constraint
WHERE conrelid = '"a''b".features'::regclass AND contype = 'c';
DO $test$
BEGIN
  BEGIN
    UPDATE "a'b".features SET "new.topo".topology_id = 999;
    RAISE EXCEPTION 'restored TopoGeometry check accepted an invalid topology id';
  EXCEPTION WHEN check_violation THEN
    NULL;
  END;
END
$test$;
SQL
)
test "${result}" = 'ANALYZE
BOX(1 2,1 2)
new.topo|2
2|MULTIPOINT((1 2))
2
2|2
check_topogeom_new.topo
DO'

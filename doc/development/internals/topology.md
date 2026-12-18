---
title: "Topology Internals"
date: 2026-06-26
weight: 110
geekdocHidden: false
---

The topology extension has SQL-facing documentation in the user manual. This
page is for implementation notes that matter when changing the C topology
engine or its PostgreSQL wrappers.

## Edge End Stars

An edge end star is the collection of directed edge ends incident to one
topology node. The current implementation lives in
`liblwgeom/topo/lwt_edgeend_star.h` and
`liblwgeom/topo/lwt_edgeend_star.c`, with individual edge ends represented by
`liblwgeom/topo/lwt_edgeend.h`.

`lwt_edgeEndStar_addEdge()` adds the outgoing end when the edge starts at the
star node, the incoming end when the edge ends there, or both ends for a closed
edge incident to the same node. Each edge end records its edge pointer,
direction, and azimuth.

The star is sorted lazily by azimuth. `lwt_edgeEndStar_getNextCW()` and
`lwt_edgeEndStar_getNextCCW()` ensure sorting, find the requested directed edge
end, and return the neighboring edge end around the node, wrapping at either
end of the sorted array.

This structure is an internal navigation helper for topology algorithms that
need adjacent edge-end order around a node. User-facing topology behavior
belongs in the manual; the old Trac `EdgeStar` page was only a pointer to this
header and should not remain as a parallel source page.

## Upgrading `TopoGeometry.id` From `int4` to `int8`

### Context (`#3110`, `#5983`, `#6142`)

PostGIS 3.6 widened `topology.topogeometry.id` from `integer` (`int4`, 4 bytes)
to `bigint` (`int8`, 8 bytes). Because `topology.topogeometry` is a composite
type stored inline in user tables, composites, domains, arrays, and
ranges/multiranges, widening `id` changes the binary tuple layout of every stored
carrier value.

### Rejected Alternatives

- **Direct `pg_catalog.pg_attribute` / `pg_class` DML:** fails without
  superuser privileges on managed PostgreSQL providers (for example `rds_admin`
  receives `permission denied for table pg_attribute`), leaves pre-existing
  `int4` tuples corruptly decoded as `int8` unless every carrier is rewritten
  anyway (`#5983`), and risks B-tree comparator (`record_cmp`) mismatches or
  multi-pass heap bloat.
- **Bare `ALTER TYPE topology.topogeometry ALTER ATTRIBUTE id TYPE bigint`:**
  PostgreSQL rejects attribute type changes whenever any table column,
  composite type, domain, range/multirange, view, or materialized view depends on
  the type.
- **Shadow attribute `id4` — Option 1 (`RENAME ATTRIBUTE id TO id4`, `ADD ATTRIBUTE id bigint`, `UPDATE`, `DROP ATTRIBUTE id4`):**
  1. Dropping the third attribute permanently changes attribute order from
     `(topology_id, layer_id, id, type)` `(1,2,3,4)` to
     `(topology_id, layer_id, type, id)` `(1,2,4,3)` with a dropped `attnum = 3`
     slot. `pg_dump` / restore into a fresh installation and positional composite
     casts (such as `FixCorruptTopoGeometryColumn`) then silently swap `id` and
     `type`.
  2. `DROP ATTRIBUTE id4 CASCADE` drops dependent user views referencing `(tg).id`.
  3. `UPDATE t SET g.id = (g).id4` does not update nested composites, arrays,
     domains, ranges, or materialized views, fires user `UPDATE` triggers, and
     rewrites the heap in place (~2x bloat).
- **Shadow attribute `id4` — Option 2 (keeping both `id4` and `id`):**
  1. Adding a fifth attribute breaks 4-field positional constructors and record
     literals (`ROW(1,2,3,4)::topology.topogeometry` fails with
     `Input has too few columns`, `'(1,2,3,4)'::topology.topogeometry` fails with
     `Too few columns`), and `tg::text` emits five fields `(1,2,3,4,)`,
     breaking dumps.
  2. `ALTER TYPE ... RENAME ATTRIBUTE id TO id4` automatically rewrites existing
     stored view rules from `(g).id` to `(g).id4`, causing old views to read
     the stale column.

### Pure-DDL Architecture

The migration lives in `_postgis_topology_upgrade_user_type_attribute()` in
`postgis/common_before_upgrade.sql` and runs using standard PostgreSQL DDL only
(zero `UPDATE`/`INSERT`/`DELETE` on `pg_catalog.*`):

1. **Recursive carrier type closure:** discovers `topology.topogeometry` plus
   all dependent arrays, domains, composite types, range/multirange types, and
   table/partition/inheritance/materialized-view columns.
2. **Lock-and-rescan loop:** acquires `ACCESS EXCLUSIVE` locks across all
   carrier tables and dependent relations in inheritance depth order, then
   re-validates the closure under those locks.
3. **Transactional preflight refusals (`SQLSTATE 55000`):** fails fast before
   mutating any object if an unsupported dependency is present (for example:
   other-session temp tables, foreign tables, stored/virtual generated
   columns referencing carriers, partition keys or multiple inheritance, custom
   `contained_types <-> text` casts, `BEGIN ATOMIC` SQL functions or unsafe
   argument defaults, extended statistics, RLS policies, non-view rules,
   active logical publications, or dependent **populated** materialized views
   whose recreation would silently refresh stale snapshot data).
4. **Dependency capture and drop:** saves full definitions, ACLs, comments,
   options, `attstattarget`, `CLUSTER ON`, `REPLICA IDENTITY`, and partition
   `pg_inherits` attachment state for domain constraints/defaults, column
   defaults, column-dependent triggers, table constraints (`c`, `p`, `u`, `f`,
   `x`), standalone indexes, views, and unpopulated (`WITH NO DATA`)
   materialized views, then drops them in safe dependency order.
5. **Grouped `text` round-trip and `ALTER TYPE`:** converts carrier columns to
   `text` in one grouped `ALTER TABLE` per inheritance root (ordered by
   table-rowtype dependency depth across standalone, inherited, domain, array,
   composite, range, and multirange carriers), executes `ALTER TYPE
   topology.topogeometry ALTER ATTRIBUTE id TYPE bigint`, and converts carrier
   columns back to their exact original types. The function pins lossless
   session GUCs (`extra_float_digits = 3`, `DateStyle = 'ISO, YMD'`,
   `TimeZone = 'UTC'`, `IntervalStyle = 'iso_8601'`, `xmloption = CONTENT`) so
   unrelated `float8`, `timestamptz`, `date`, `interval`, and XML fragment
   fields inside user composite carriers survive bit-for-bit regardless of
   caller settings.
6. **Restoration and `ANALYZE`:** recreates all captured objects verbatim
   (including unpopulated materialized views `WITH NO DATA`, indexes attached
   via `ALTER INDEX ... ATTACH PARTITION`, constraints, triggers, defaults, and
   `REPLICA IDENTITY USING INDEX`) and runs `ANALYZE` on affected root tables.

### Tradeoffs

- Pure DDL preserves canonical attribute positions `(1..4)` and works for
  non-superuser roles (`rds_admin`), at the cost of a full table rewrite and WAL
  volume on carrier tables (including neighboring TOAST columns) and explicit
  transactional preflight refusals where PostgreSQL DDL cannot preserve a
  dependent object automatically.

## Concurrent Write Serialization (`#4684`)

Every topology has an invariant world/universal row `face_id = 0` in
`<topology>.face`, created by `CreateTopology()`.

### Lock Target: Universal Face Row (`FOR NO KEY UPDATE`)

Topology mutators in `topology/postgis_topology.c` (`lwt_LoadTopologyForWrite`,
`lwt_LoadTopologyArgForWrite`) and PL/pgSQL (`toTopoGeom`,
`AddNode`/`AddEdge`/`AddFace`, `ST_CreateTopoGeo`, cleanup and `RenameTopology`)
serialize concurrent writers per topology by running:

```sql
SELECT 1 FROM <topology>.face WHERE face_id = 0 FOR NO KEY UPDATE
```

Why universal face `0` instead of the obvious alternatives:

- **Versus primitive row locks (`edge_data`/`node` `FOR NO KEY UPDATE`):**
  row locks on existing primitives cannot stop concurrent `INSERT` phantom races
  (for example, adding a point inside a concurrently inserted polygon ring).
- **Versus `topology.topology FOR NO KEY UPDATE`:** PostgreSQL requires
  `UPDATE` privilege on `topology.topology`, breaking non-owner topology editors
  unless wrapped in `SECURITY DEFINER`; it also funnels unrelated topologies onto
  a shared catalog heap page.
- **Versus `LOCK TABLE <topo>.face`:** table-level `SHARE ROW EXCLUSIVE` locks
  block `ANALYZE` and `autovacuum`.
- **Versus advisory locks:** `pg_advisory_xact_lock_int4` shares a global
  database advisory lock namespace and is opaque to relation-level `pg_locks`
  inspection.
- **DDL mutators (`UpdateTopologySRID`, `DropTopology`, `DropTopoGeometryColumn`):**
  rely on their existing `ACCESS EXCLUSIVE` DDL locks (plus `DropOrphanedTopoGeometries`
  already using `LOCK TABLE <topology>.relation IN SHARE ROW EXCLUSIVE MODE`) rather
  than taking `face_id = 0 FOR NO KEY UPDATE` beforehand, avoiding lock-upgrade
  deadlocks (`40P01`) when another session has already read `<topology>.face`.
- **Read-only-primitive callers (`allow_primitive_creation = false`, `CreateTopoGeom`, `RelationTrigger`):**
  load without taking the `face` write lock so roles with `SELECT` on primitives
  and `INSERT` on `relation` need no `UPDATE` privilege on `<topology>.face`.
- **`READ ONLY` transactions:** skip `FOR NO KEY UPDATE` so non-mutating
  lookups (such as `TopoGeo_AddPoint` resolving an existing node) keep working.

`FOR NO KEY UPDATE` on `<topology>.face WHERE face_id = 0` is visible in
`pg_locks`, requires `UPDATE` privilege on `<topology>.face`, allows concurrent
`SELECT`s and `ANALYZE`/`autovacuum`, is compatible with `FOR KEY SHARE` foreign
keys referencing `face(face_id)`, and produces minimal WAL (once per writing
transaction per topology).

### Mandatory Snapshot Refresh in `topology/postgis_topology.c`

Acquiring the lock alone is not sufficient in C: `cb_*` SPI queries pass
`!topo->be_data->data_changed` as `read_only`, which reuses an older executor
snapshot in `READ COMMITTED` transactions after blocking on a lock. Therefore
`acquire_topology_write_lock()` executes `FOR NO KEY UPDATE` with
`read_only = false`, sets `be_topo->be_data->data_changed = true` (reset by
`xact_callback`), and `lwt_LoadTopologyForWrite()` reloads the topology metadata
so concurrent `UpdateTopologySRID` or `RenameTopology` changes are observed.

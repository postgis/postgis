---
title: "API Compatibility"
date: 2026-06-26
weight: 10
geekdocHidden: false
---

Use these pages when a patch changes user-visible SQL objects, C symbols,
extension library names, or upgrade-sensitive compatibility rules.

* [Versioning policy](versioning.md) explains version terminology, library
  naming, and release-line compatibility constraints.
* [Deprecating and removing API](deprecation.md) explains SQL-visible object
  removals and C API stubs for `pg_upgrade`.
* [SQL upgrade and deprecation](sql-scripting.md) explains SQL metadata
  comments, `Replaces`, and before/after upgrade hooks.

## Standards Compatibility

Treat standards compatibility as part of the public API. When a patch changes
geometry construction, parsing, output, predicates, or measurements, check its
behavior against the Simple Features and SQL/MM contracts cited by the affected
manual entry. Record intentional PostGIS extensions or deviations instead of
silently presenting them as standard behavior.

Review at least the following surfaces when they apply:

* empty geometry results and distinctions between empty and `NULL`;
* dimensional semantics, including Z and M preservation or loss;
* validity and simplicity requirements, and behavior for invalid inputs;
* precision, rounding, and robustness at the documented boundary; and
* WKT/WKB compatibility, including EWKT/EWKB extensions and round trips.

Add regression coverage for the standard case and for any intentional PostGIS
extension. Update the function reference with the relevant OGC/SFS or SQL/MM
annotation when compatibility changes.

## Configuration Settings

Treat SQL-visible behavior controlled by PostgreSQL configuration settings as
part of the public API. A GUC that changes query semantics, output standards,
precision, indexing behavior, or upgrade-visible behavior can make the same SQL
return different results in different sessions, so it needs the same review as
an API change.

Prefer explicit SQL function arguments, new functions, or documented extension
objects when users need a durable behavior choice. Reserve GUCs for diagnostics,
logging, cache sizes, external data search paths, or operational settings where
session-local variation is expected and does not change the meaning of a
documented SQL expression.

When a setting is still the right interface, document the default, scope,
supported values, and upgrade impact in the manual, and add regression coverage
for the default behavior.

## SQL Aggregates and Naming

Design a new SQL operation as a PostgreSQL aggregate from the start whenever
callers naturally pass a set of rows, geometries, frames, or layers to produce
one combined result (for example `ST_Union`, `ST_Collect`, `ST_AsWebP`,
`ST_AsAPNG`, or `ST_Draw`).

Do not add an `Agg` suffix to new SQL function names. Historical `*Agg` names
exist only because PostgreSQL cannot overload a scalar function and an
aggregate with the same argument types, so an earlier scalar release occupied
the clean name. Designing the function as an aggregate on day one avoids
splitting the API: a single aggregate handles single-row calls, ordered
multi-row folds (`ORDER BY` inside the aggregate call), and `GROUP BY` queries
without forcing callers into array wrappers or custom composite types.

Keep these rules in mind when adding a new aggregate:

* **Keep a scalar form only when the contract or signature is distinct.** Two
  overloads with different arities or input types can share a name (for example
  `ST_Union(geometry, geometry)` alongside the aggregate `ST_Union(geometry)`),
  whereas a new feature whose clean name is unused should not invent a `*Agg`
  alias.
* **Mark pure aggregates `PARALLEL = SAFE` and reserve `COMBINEFUNC` for
  associative operations.** PostgreSQL automatically avoids partial/combine
  aggregation when an aggregate call carries `ORDER BY` or `DISTINCT`, so
  marking a pure aggregate `PARALLEL = SAFE` still keeps `ORDER BY`
  deterministic while allowing parallel scans, parallel subqueries, and
  parallel `GROUP BY` plans. Only add `COMBINEFUNC` (and
  `SERIALFUNC`/`DESERIALFUNC` for `internal` state) when the aggregate is
  associative and order-independent.
* **Choose unquoted-safe parameter names.** Avoid SQL keywords (such as
  `values`) as parameter names so callers can use PostgreSQL named-argument
  syntax (`param => ...`) without quoting.

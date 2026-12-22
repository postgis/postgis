---
title: "Rect-Tree Spatial Index"
date: 2026-12-22
weight: 95
geekdocHidden: false
---

`RECT_NODE` (`liblwgeom/lwtree.h`, `liblwgeom/lwtree.c`) is PostGIS's in-memory
hierarchical bounding-box tree (degree `RECT_NODE_SIZE = 8`) over points,
linear segments, and circular arcs. It accelerates repeated or multi-part
spatial queries in C, including distance (`ST_DistanceRectTree` and clustering
in `liblwgeom/lwgeom_geos_cluster.c`), point-in-polygon and predicate checks
(`postgis/lwgeom_geos_predicates.c`), linear referencing
(`liblwgeom/lwlinearreferencing.c`), and TIN lookup
(`postgis/lwgeom_functions_analytic.c`).

## Construction And Ownership

* `rect_tree_from_lwgeom(const LWGEOM *geom)` supports `POINT`, `LINESTRING`,
  `CIRCULARSTRING`, `TRIANGLE`, `POLYGON`, `CURVEPOLY`, `COMPOUND`,
  `MULTICURVE`, `MULTISURFACE`, `MULTIPOINT`, `MULTILINESTRING`,
  `MULTIPOLYGON`, `POLYHEDRALSURFACE`, `TIN`, and `GEOMETRYCOLLECTION`. It
  does not support NURBS directly; callers such as `GetRectTreeGeomCache`
  skip or linearize NURBS first.
* `rect_tree_from_ptarray(const POINTARRAY *pa, int geom_type)` builds a tree
  directly over a single point array.
* Leaves (`RECT_NODE_LEAF_TYPE`) reference `const POINTARRAY *` along with
  `seg_num` and `RECT_NODE_SEG_TYPE` (`RECT_NODE_SEG_POINT`,
  `RECT_NODE_SEG_LINEAR`, or `RECT_NODE_SEG_CIRCULAR`) without copying vertex
  arrays. Polygon and curvepolygon rings are tagged `RECT_NODE_RING_EXTERIOR`
  or `RECT_NODE_RING_INTERIOR`. Collection children other than `COMPOUNDTYPE`
  are z-order sorted (`gbox_get_sortable_hash`) before merging.
* `rect_tree_free(RECT_NODE *node)` frees only the tree nodes; the underlying
  `LWGEOM` / `POINTARRAY` must outlive the tree.

## Operations

* `rect_tree_contains_point(const RECT_NODE *tree, const POINT2D *pt)` runs a
  tree-pruned horizontal ray-crossing test for `POLYGON`, `CURVEPOLY`,
  `MULTIPOLYGON`, `MULTISURFACE`, and `GEOMETRYCOLLECTION` (returning `0` for
  non-area types). It sums exterior (`+1`) and interior (`-1`) ring
  containment; points on either an exterior or interior ring boundary are
  treated as contained (`on_boundary` makes exterior rings return `1` and
  interior rings return `0`, netting `+1 > 0`). Prefer this helper over writing
  custom ray-casting loops.
* `rect_tree_intersects_points(const RECT_NODE *tree, const LWGEOM *points)`
  tests `POINT`, `MULTIPOINT`, or `GEOMETRYCOLLECTION` of points against an area
  tree, skipping empty or non-finite points.
* `rect_tree_intersects_tree(RECT_NODE *tree1, RECT_NODE *tree2)` checks area
  containment first (`rect_tree_contains_point`), then prunes non-overlapping
  bounding boxes down to exact leaf segment/arc intersection checks.
* `rect_tree_distance_tree(RECT_NODE *n1, RECT_NODE *n2, double threshold)`
  runs branch-and-bound minimum distance with early exit at `threshold` (see
  [2D and 3D distance internals](distance.md#subgeometry-pruning)).
* Debug helpers: `rect_tree_to_lwgeom`, `rect_tree_to_wkt`, and
  `rect_tree_printf`.

## PostgreSQL Call Caching

`postgis/lwgeom_rectree.c` provides
`GetRectTreeGeomCache(FunctionCallInfo, const GSERIALIZED *)` to cache a built
`RECT_NODE` across repeated SQL calls when one argument is constant (used by
`ST_DistanceRectTreeCached` and point-in-polygon fast paths in
`postgis/lwgeom_geos_predicates.c`).

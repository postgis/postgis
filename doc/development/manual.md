---
title: "Manual Documentation Workflow"
date: 2026-06-26
weight: 100
geekdocHidden: false
---

PostGIS documentation is written in DocBook XML under `doc/`. The root file is
`doc/postgis.xml`, which includes chapter and reference XML files. The same XML
also generates SQL comments for functions.

Published manuals for released branches are linked from
<https://postgis.net/documentation/>. The development manual is published
separately and changes frequently while work is in progress.

Common targets:

```sh
make -C doc check
make -C doc comments
make -C doc html
make -C doc chunked-html
make -C doc images
make -C doc doxygen
```

The markup checker treats `programlisting` as input and `screen` as output.
Keep SQL and psql backslash commands in `programlisting`; a following `screen`
contains only the captured result.

To review a manual-wide visual change, build the old revision in a separate
worktree, build the current revision, and point the opt-in comparison target at
the old HTML directory:

```sh
make -C /path/to/old-postgis/doc html
make -C doc review-html REVIEW_HTML_BASE=/path/to/old-postgis/doc/html
python3 -m http.server --bind 127.0.0.1 --directory . 8000
```

Open `http://127.0.0.1:8000/doc/html/review/`. The page keeps the old manual on
the left and the current manual on the right. Scrolling either pane aligns the
other pane to the same vertical offset from the current function heading. For
example, `ST_Buffer +1200px` on one side maps to `ST_Buffer +1200px` on the
other, even though the manuals have different total heights. Use the search
field or a URL fragment such as `#ST_Buffer` to jump both panes to a common
function. The comparison is an uninstalled review artifact and
`make -C doc html-clean` removes it.

Use `make -C doc check-localized` after translation-related changes, or run
`python3 utils/docs/check_po_xml.py [file.po]` (or `make -C doc check-po`) to
report broken XML fragments, unknown tags, and malformed entities such as
`&last_release_version ;` in CI without blocking English or localized builds
(localized builds automatically sanitize broken `msgstr` entries back to English
at build time via `--sanitize`). Use `make -C doc update-po` to refresh
translation files when source XML changes need to be propagated.

Manual translations are coordinated in Weblate at
<https://weblate.osgeo.org/projects/postgis/>. The website currently advertises
work in progress for languages including Italian, French, Portuguese,
Japanese, German, Korean, Spanish, and Polish.

Substantive manual figures are generated from executable examples at build
time. Do not add screenshots, authored geometry PNGs, or a second geometry
renderer. Static raster files under `doc/html/images/static` are limited to
branding and interface icons; the DocBook checker rejects other raster image
references. Use DocBook markup for equations and tables.

Configure with `--with-visual-examples` to include generated figures in
`make -C doc html`, `chunked-html` and `pdf`, and enable the EWKT / HEXEWKB
output selector in HTML. The build starts a temporary PostgreSQL cluster
using the configured binaries, connects through a private Unix socket and
removes the cluster when the examples finish. Allow a few minutes for the
first build to compile PostGIS if needed and run the examples. Subsequent
builds reuse the figures and native output until the manual XML, renderer or
example fixtures change.

By default, the manual omits example figures and the output selector.
An opted-in build fails if it cannot run the examples. To disable them for a
single build, use `make -C doc html VISUAL_EXAMPLES=no`.

To regenerate the figures, run `make -C regress visual-examples`.
This target and `make -C regress exampletest` also start a temporary server.
They fail if it cannot start.

If a CI job already started a disposable server, it can reuse that server
with `make -C regress visual-examples EXAMPLETEST_USE_EXISTING=yes`.
Set `PGHOST` and `PGPORT` for that server first. The tests create
`postgis_exampletest` and remove it on exit. If the database already
exists, the tests stop without changing it. Pass
`EXAMPLETESTDB=<unused-name>` to choose another name. Supply a database
name here. Connection strings are unsupported.

The renderer writes SVG and a manifest under
`doc/html/images/visual-examples`. HTML embeds those SVG files directly. The
PDF build rasterizes the same SVG source at high resolution only as a backend
compatibility fallback, so HTML and PDF do not have separate authored figures.
Localized builds use the same cache generated from the English manual. An
executed build using a running PostgreSQL server creates a temporary example
database. Set `EXAMPLETESTDB` to an unused name if the default
`postgis_exampletest` already exists.
Raster-returning SQL examples are also executed at build time; their exact
pixels are embedded in the generated SVG container rather than checked in as a
manual screenshot.

For a large visual input, put its SQL expression or raster file in
`utils/docs/visual_example_fixtures/<name>.sql`, `<name>.png`, or `<name>.tif`
(and document raster provenance/license in
`utils/docs/visual_example_fixtures/SOURCES.md`), then reference
it as `:visual_fixture_<name>`. The renderer expands the token only when it
executes or inspects the query. PNG and GeoTIFF fixtures become
`ST_FromGDALRaster(decode(...))` expressions. Check in real geographic raster
fixtures at `1000x1000` pixels or larger whenever the source data allows, so
600 DPI print PDF builds stay sharp without upscaling; keep repository size
compact with GeoTIFF compression (`COMPRESS=WEBP` or `COMPRESS=JPEG
PHOTOMETRIC=YCBCR` for imagery, `COMPRESS=DEFLATE PREDICTOR=2` for elevation or
categorical bands), and downscale inside the query with `ST_Resize()` only when
a multi-frame animation or small preview needs faster rendering. Add a short
sentence beside each fixture-backed example to state its provenance and license.

#### Authoring clean raster image figures

* **Single images vs. multi-panel galleries:** `postgis_exampletest.py` wraps
  every raster query returning `bytea` PNG/WebP columns into an SVG figure
  (scaling up to `960 px` wide across 1 or 2 columns). To show one image, return
  `SELECT ST_AsPNG(rast) AS "Caption"`. To show a multi-panel comparison, return
  multiple rows (`SELECT title, ST_AsPNG(rast) AS image ORDER BY ord`): the
  renderer automatically arranges them in a crisp 2-column grid with native SVG
  titles above each panel.
* **Never pre-stitch static panels or burn static titles into pixels:** Do not
  combine comparison images onto one canvas or draw panel headers with
  `ST_Letters` + `ST_Draw` for static figures—doing so forces extra SQL
  boilerplate and shrinks every panel inside the gallery frame. Reserve
  `ST_Letters` + `ST_Draw` overlays for dynamic per-frame HUD readouts inside
  animations (`ST_AsWebP` / `ST_AsAPNG`) or in-map cartographic labels (contour
  elevations, colorbar legend ticks).
* **Put flagship map examples first:** Inside each `<title>Examples</title>`
  section, place the most informative real-world map or geographic visual
  example at the top, followed by synthetic array/grid snippets, text-only
  outputs, and non-map sample photos.
* **Format colormaps cleanly:** Write multi-stop `ST_ColorMap` tables as
  readable multi-line SQL string literals (one stop per line), not single-line
  `E'...\n...'` strings.

Write formulas as DocBook MathML inside `equation` or `informalequation`.
The HTML DocBook XSL transform copies MathML into the page; dblatex converts
the same markup to TeX for PDF output. The DocBook Relax NG check accepts
MathML; the legacy DTD and XSD do not accept MathML children in equations.

### Optional backends and figures

An example is rendered only when the backend it needs is present. Two mechanisms
cooperate:

* A `requires-<backend>-<version>` role on the `programlisting` or `screen`
  gates a single example, and `requires-cgal-<version>` gates on the CGAL
  version. A version the server does not report is treated as unavailable, so
  the example is skipped rather than failed.
* A whole chapter can be gated instead. `CHAPTER_CAPABILITY_REQUIREMENTS` in
  [`utils/docs/postgis_exampletest.py`](../../utils/docs/postgis_exampletest.py)
  maps a chapter `xml:id` to the backend every runnable example in it needs.
  The SFCGAL reference chapter is gated this way because most of its examples
  carry no per-example role. Documented-output examples are exempt, because they
  are drawn from their recorded `<screen>` output and never execute.

A figure is emitted only when the manifest lists an SVG for that block, so a
skipped example degrades to its recorded text output instead of a broken image.
Do not add a figure for an example that a backend gate will skip.

A build configured `--without-sfcgal` passes `--disable-sfcgal`, which tells the
renderer to treat SFCGAL and CGAL as unavailable without probing the server.
The SFCGAL reference chapter is still documented and its SFCGAL cheatsheet,
comment script, and garden script are still built, but the examples in that
chapter that would have to execute are omitted along with their figures.

Garden checks combine documentation examples with behavior validation. Keep the
command and review guidance in [Testing and debugging](testing/_index.md#garden-checks)
and link back here when manual examples need attention.

Generated Doxygen documentation for supported branches is linked from the
public developer documentation page. Build local Doxygen output with:

```sh
make -C doc doxygen
```

## Documenting New SQL Features

New SQL functions and visible behavior changes need documentation in the same
patch as the implementation.

For a new function:

1. Copy `doc/template.xml` or a nearby reference XML file.
2. Remove sections that do not apply, such as SQL/MM, curve, 3D, geography,
   raster, or SFCGAL notes.
3. Add an `Availability:` line with the target PostGIS version and mention any
   minimum dependency version, such as GEOS or SFCGAL, needed for the feature.
4. Keep `refpurpose` short and useful; it appears in generated indexes and in
   SQL comments visible from clients.
5. Name the XML file after the function or feature, then include the refentry
   from the appropriate `doc/reference_*.xml` file so `doc/postgis.xml`,
   generated comments, and HTML builds can see it.
6. Add executable examples when a figure materially improves the
   documentation. Return the relevant input and output geometry columns from
   one self-contained query and let the visual-example manifest supply the
   figure to HTML and PDF.

Before submitting the patch, verify that the documentation feeds every public
surface generated from it:

```sh
make -C doc comments
make -C doc html
```

The comments target regenerates `postgis_comments.sql`,
`raster_comments.sql`, `topology_comments.sql`, and `sfcgal_comments.sql` from
the reference text. These comments are what users see through database clients
such as psql, pgAdmin, and other tools that display PostgreSQL object comments,
so the `refpurpose`, signatures, and examples should make sense outside the
HTML manual too.

The visual example run verifies examples selected for figures or native output
and generates figures for geometry found in the result or in SQL literals.
The staged PostGIS library supplies the SVG
paths and the PDF fallbacks are rasterized from the same SVG, so no second
geometry implementation or checked-in image is needed. Use
`role="visual-primary"` with a stable `xml:id` only when an authored example
needs an explicit figure identity or preference. Use `role="visual-skip"` on a
`programlisting` or its adjacent `screen` only when a figure would be
misleading; three-dimensional geometries are rendered with projected,
depth-sorted faces and hidden-edge cues and are not a reason to skip a figure.
Use `role="text-primary"` on a `screen`
when the exact textual type or coordinates carry meaning that the accompanying
figure cannot show; the figure is still generated, but HTML leaves Output open.
Use `role="geometry-as-text"` on a `screen` that shows a native geometry or
geography column as WKT or EWKT. For runnable examples, the example runner
requires this role when such a column is displayed as text and rejects the
role if the query returns no geometry or geography column.
Use `role="documented-output"` on a `programlisting` only when the adjacent
`screen` is an authored preview for a figure and must not be treated as the
query's exact current text output, for example when dependency-version details
make the full geometry text unstable.
Use `role="visual-overlay"` when input and output geometries must share one
coordinate frame. Use `role="visual-separate-output"` when independent output
columns should be compared in separate frames at a common scale. Geometry
columns named with an `input_` prefix are treated as authored input layers; in
separate-output mode their remaining column names also label their frames.
Use `role="visual-geometry-columns"` on a `screen` when the example
returns extra geometry columns for the figure alongside documented values
such as areas or counts. Name the figure-only columns `input_*` or
`result_*`. The figure includes those columns, and the example checker
compares the remaining columns with the `screen`.
Use `role="psql-expanded"` on a `screen` when a wide result is clearer in
psql's expanded display: one `-[ RECORD n ]-` block per row and one
`column | value` line per field. The example runner transposes this display
back into rows for comparison, so expanded examples remain executable.
Aliases on cast WKT literals and geometry result columns become figure legend
labels.  The renderer normalizes underscores in aliases to spaces, so SQL-safe
aliases such as `invalid_edges` display as `invalid edges`.  Quote an alias
when the label needs punctuation or capitalization that cannot be expressed as
a simple identifier.
Return native `geometry`/`geography` values when an `ST_AsText` or `ST_AsEWKT`
wrapper would exist only to make the documented output readable. Put the
readable WKT or EWKT in the adjacent `screen`; the example runner recognizes
the server's typed HEXEWKB result, compares it to that text through canonical
EWKB, and sends the native value directly to the figure renderer. The
`geometry-as-text` role labels the display format in HTML and PDF even when
the build has no generated example assets. When the example
executes, the manifest also records the psql output. In HTML, readers can switch
between the documented text and the captured HEXEWKB with or without a figure. Keep an
explicit text conversion when the function's text representation is the
behavior being documented.
Keep a short plain paragraph immediately before the associated
`programlisting` when an example needs an introduction; HTML joins that prose
to the Code, Output, and Figure card without requiring a wrapper or empty label.

Before committing a visual change, inspect the generated SVG rather than only
checking that a manifest entry exists. Verify that inputs and outputs share a
frame when overlap, direction, or scale is the point of the example; use
separate frames only when comparison benefits from them. Confirm that labels
name the actual semantic layers, dense points do not obscure edges, important
text remains expanded, and 3D faces are readable as solids. Then inspect the
same example in chunked HTML and in a PDF build.

When documenting optional arguments, follow nearby DocBook examples so generated
signatures and comments remain stable.

Keep deprecated compatibility names as compact refentries with
`role="deprecated-alias"`. Their warning must contain exactly one `xref` to the
canonical replacement, and their page must not duplicate examples. Put these
entries in a separate compatibility chapter. The source checker rejects links
and examples that use deprecated aliases elsewhere, while the reference search
index resolves the legacy spelling directly to the canonical page.

The public website also links training material, including the Introduction to
PostGIS workshop. The workshop has its own upstream repository under the PostGIS
umbrella at <https://github.com/postgis/postgis-workshops>; route workshop
changes there instead of adding them to the core documentation tree.

## Geometry Names in the Manual

Use mixed case for named geometry types in prose and uppercase for WKT.
Use lowercase for common nouns and the SQL types below.

| Context | Example |
| --- | --- |
| A named geometry type in prose | A `<type>MultiPolygon</type>` contains zero or more `<type>Polygon</type>` elements. |
| An ordinary description | The polygon has two holes. |
| Well-known text (WKT) in an example | `MULTIPOLYGON(((0 0,0 1,1 1,0 0)))` |
| SQL types in a signature | `<type>geometry</type>` and `<type>geography</type>` |

Preserve the actual query output. For the WKT above, `ST_GeometryType` returns
`ST_MultiPolygon` and `GeometryType` returns `MULTIPOLYGON`.

Run `make check-spell` from the repository root with codespell installed, and
`make -C doc check` (which validates geometry-type casing rules via
`utils/docs/docbook_qa.py`). Check capitalization separately when reviewing
examples. Avoid stacked or nearby admonitions (separate `<note>`, `<warning>`,
`<caution>`, `<important>`, or `<tip>` blocks with fewer than 40 words of
prose between them); consolidate them or move explanatory text into ordinary
`<para>` paragraphs.

## SQL Parameter Names

Prefer plain, complete English words separated by underscores (`lowercase
snake_case`) so non-native English speakers do not have to guess abbreviations,
acronyms, or glued words (for example: `tile_width` instead of `tw`,
`pixel_type` instead of `pixeltype`, `nodata_value` instead of `nodataval`,
`callback_function` instead of `onerastngbuserfunc`, `right_inclusive` instead
of `right`). Use canonical lowercase `snake_case` parameter names in SQL
function definitions and DocBook `<paramdef>`/`<parameter>` synopses.

Parameter naming normalization applies to `IN` (and `VARIADIC`) input
parameters. Do **not** rename existing `OUT` return columns (such as
`columnx`, `rowy`, `numbands`, `idx`, `i`, `j`) because SQL callers reference
them as record field names (for example, `(ST_WorldToRasterCoord(...)).columnx`).

Avoid any PostgreSQL non-unreserved keyword (`SELECT word FROM pg_get_keywords()
WHERE catcode <> 'U'`, including `precision`, `position`, `offset`, `right`,
`table`, `schema`, `column`, `order`) as an `IN` parameter name so callers never
need double quotes when using named notation (`=>`); use unambiguous
alternatives such as `max_decimal_digits`, `decimal_digits`, `tolerance`,
`index`, `left_right_offset`, or `right_inclusive`. PostgreSQL aggregate
functions accept positional arguments only.

Narrow mathematical and domain-standard exceptions are valid: affine matrix
coefficients `a`–`i` in `ST_Affine` / `ST_MakeAffine`, grid cell outputs
`OUT i`, `OUT j`, and standard unambiguous coordinate or format tokens (`x`, `y`,
`z`, `m`, `dx`, `dy`, `dz`, `dm`, `srid`, `wkt`, `ewkt`, `wkb`, `ewkb`,
`geojson`, `gml`, `kml`, `x3d`, `polyline`, `tin`, `eps`, `id`, `ids`). By
contrast, `g`, `a`, `b`, and `i` are forbidden for geometry inputs or 1-based
point indices.

| Scope | Canonical names | Never |
| --- | --- | --- |
| Single spatial argument | `geom` (`geometry`), `geog` (`geography`), `rast` (`raster`), `topogeom` (`TopoGeometry`), or a specific semantic noun (`linestring`, `line`, `point`, `polygon`, `surface`, `box`) | `g`, `g1`, `geom1` (for 1-arg functions), `geomA`, `ageom`, `inputgeom`, `param_geom`, `a_point`, `a_linestring`, `geom_txt`, `tg`, `te`, `r` |
| Two spatial arguments | `geom1`/`geom2`, `geog1`/`geog2`, `rast1`/`rast2` for symmetric operations; semantic pairs for asymmetric operations (`point1`/`point2`, `origin`/`target`, `input`/`reference`, `blade`, `linestring`/`point`) | `A`/`B` (non-matrix), `g1`/`g2`, `geomA`/`geomB`, `geogA`/`geogB`, `pointa`/`pointb`, `geogpolyA`/`geogpointB` |
| Scalars, coordinates, tolerances, options & formats | `x`, `y`, `z`, `m`, `srid`, `tolerance`, `max_decimal_digits`, `decimal_digits`, `options`, `index`, `left_right_offset`, `distance`, `radius`, `quad_segs`, `max_vertices`, `right_inclusive`, `format`, `endian`, `wkt`, `ewkt`, `wkb`, `ewkb`, `geojson`, `gml`, `kml`, `polyline`, `world_x`, `world_y` | `XCoordinate`/`YCoordinate`/`ZCoordinate`/`MCoordinate`, `tol`, `toltype`, `atolerance`, PG non-unreserved keywords (`precision`/`position`/`offset`/`right`/…), `nprecision`, `prec`, `opts`, `precision_in`, `options_in`, `i` (non-grid/index), `txtin`, `tmpl`, `new_srid_in`, `tbl_oid`, `NDR_or_XDR`, `maxdecimaldigits`, `quadsegs`/`segs_per_quarter`, `precision_digits`, `radius_of_buffer`, `num_seg_quarter_circle`, `buffer_style_parameters`, `num_segs_per_qt_circ`, `pos`, `xw`/`yw` |
| Topology | `topology_name`, `topology`, `topology_id`, `schema_name`, `table_name`, `column_name`, `layer_id`, `feature_type`, `child_layer`, `tolerance`, `grid_size`, `node_id`, `edge_id`, `face_id`, `topogeom`, `topoelement`, `use_large_ids`, `edge_map_table`, `use_smallest_type` | `atopology`, `toponame`, `topoid`, `topo` (when `TopoGeometry`), `useslargeids`, `schema`, `tbl`, `col`, `ltype`, `layertype`, `layerid`, `alayer`, `child`, `tg`, `tgid`, `te`, `ageom`, `acurve`, `anode`, `anedge`, `e1id`, `vis`, `newtopo`, `nsprefix_in`, `edgeMapTable`, `useSmallestType`, `gridSize` |
| Raster | `rast`, `band`, `band1`, `band2`, `x`, `y`, `width`, `height`, `tile_width`, `tile_height`, `pixel_type`, `pixel_types`, `nodata_value`, `nodata_values`, `exclude_nodata_value`, `callback_function`, `positions`, `force_checking`, `out_as_in`, `algorithm` | `nband`, `nband1`, `nband2`, `bandnum`, `pt`, `tw`, `th`, `tab`, `col`, `algo`, `ext`, `pixeltype`, `nodataval`, `nodatavalue` (missing underscore), `outasin`, `forceChecking`, `xcolumn`/`xr`, `yr`, `rastercolumn`/`rastcolumn`/`geocolumn_name`, `onerastuserfunc`/`onerastngbuserfunc`/`tworastuserfunc` |

Alignment rule: SQL definitions and DocBook synopses must match using canonical
names. When an existing SQL function exposes a non-canonical `IN` parameter name,
rename it in SQL via `-- Replaces ... deprecated in X.Y.0` rather than
degrading the manual's parameter names.

## Review Style

When reviewing manual changes, check prose, spelling, function names, argument
names, and examples together. Keep parameter names consistent with the SQL
signature and nearby reference entries, because `refpurpose`, signatures, and
selected reference text are reused in generated indexes and SQL comments.

Prefer focused examples that show the function contract directly. Put
tutorial-style or workbook-style exercises in the workshop repository unless
the material documents core function behavior that belongs in the manual.

Separate SQL input from query output when practical. Use `programlisting` for
commands or SQL fragments, and follow existing DocBook examples such as
`screen` blocks when the rendered output needs to be distinguished from the
query being run.

Keep DocBook source readable in diffs by following the local shape of nearby
XML: wrap long prose and SQL examples sensibly, preserve intentional indentation
inside listings, and avoid reflowing unrelated entries in the same patch.

For longer multi-CTE SQL examples (such as raster compositing, relighting, or
multi-panel visual queries), include short `--` inline SQL comments before each
logical step explaining what that CTE or expression computes. Clear step-by-step
comments help readers—including newcomers and non-native English speakers—follow
complex queries without reverse-engineering nested function calls.

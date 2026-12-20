---
title: "Windows Development Environments"
date: 2026-06-26
weight: 20
geekdocHidden: false
---

PostGIS has three maintained Windows build surfaces:

* The MSYS2 GitHub Actions job in `.github/workflows/msys.yml`.
* The native Windows MSYS2 Woodpecker job in `.woodpecker/msys2-native-windows.yml`
  and `ci/woodie/msys2_native_windows.sh`.
* The Winnie Jenkins scripts under `ci/winnie/`.

Use those files as the current source of truth when checking Windows-specific
build behavior. The retired Trac pages record older MinGW, MinGW-w64, MSYS, and
MSVC recipes from the PostGIS 1.x and 2.x packaging era. They are useful for
understanding historical packaging constraints, but they should not be used as
current setup instructions without checking the live build scripts first.

## MSYS2 GitHub Actions

The GitHub Actions job uses `msys2/setup-msys2` and installs dependencies with
the MSYS2 package manager instead of hand-building GEOS, PROJ, GDAL, libxml2,
CUnit, PostgreSQL, and gettext from source. At the time of this note the active
matrix entry is `clang64`; older `mingw64` and `ucrt64` entries are kept in the
workflow as comments.

The job initializes a temporary PostgreSQL cluster, runs `./autogen.sh`,
configures PostGIS with the MSYS2 `pg_config`, builds, and runs `make check`.
When changing Windows-sensitive build code, compare the local change against
that workflow before reviving an old Trac command line.

## MSYS2 Woodie Runner

`.woodpecker/msys2-native-windows.yml` runs `ci/woodie/msys2_native_windows.sh`
across the `mingw64`, `ucrt64`, and `clang64` MSYS2 toolchains on a Windows
`local`-backend Woodpecker agent with these labels:

```text
platform=windows/amd64
backend=local
osgeo-capability=windows-msys2-native
```

The workflow runs on `push` to `master` and on `master` pull requests
touching `.woodpecker/msys2-native-windows.yml` or
`ci/woodie/msys2_native_windows.sh` via Woodpecker's path filter rather than
running `ci/ci_need_suite.py` on unrelated pull requests.

`ci/woodie/msys2_native_windows.sh` enforces a strict package and tool preflight
matching `.github/workflows/msys.yml`: it verifies required MSYS2 host tools,
`${prefix}/bin` tools, and `pacman -Q` packages for `mingw64`, `ucrt64`, and
`clang64`, failing fast if anything is missing instead of installing packages in
CI. Before building and running `make check`, it clears ambient `PG*`
variables, binds `PGHOST=127.0.0.1` on an available random port, isolates
workspace temporary and `PROJ_DATA` directories per `MSYS2_SYSTEM`, and tears
down the temporary PostgreSQL cluster cleanly on exit or signal.

## Winnie

The Winnie scripts are the long-running Windows packaging and regression-test
surface. Shared configuration lives in `ci/winnie/winnie_common.sh`, including
dependency versions, `PATH`, `PKG_CONFIG_PATH`, `PROJ_PATH`, and the
`MSYS2_ARG_CONV_EXCL` path-conversion guard. Winnie exports `PROJ_DATA` for the
selected PROJ installation and sets `PROJ_LIB` to the same directory for PROJ
releases before 9.1.

Use Winnie when the question is about release packaging, dependency bundles, or
the Windows jobs represented on the project CI inventory. Use the MSYS2 GitHub
Actions workflow when the question is about the lightweight pull-request build.

## Historical Windows Packaging Notes

Older Windows build notes in the retired Trac wiki covered MinGW-w64,
MSYS 1.x, MSVC, and NSIS packaging for the PostGIS 1.x and 2.x release era.
They assumed SourceForge-era toolchain archives, PostgreSQL 9.x, GCC 4.x,
GDAL 1.x, GEOS 3.3/3.4, PROJ 4.x, DocBook XSL 1.76, source-built
dependency prefixes, and hand-maintained installer payloads.

Those details are historical context, not current setup guidance. Their
durable lesson is that Windows release packaging needs an explicit dependency
bundle, installer payload list, and regression-test environment. In the current
repository, those responsibilities belong to Winnie and the MSYS2 workflow,
not to standalone wiki recipes.

Do not republish the old commands as current instructions. Current Windows
fixes should update the relevant MSYS2 workflow, Winnie build/package/regression
script, or shared build logic, then document any durable rule here.

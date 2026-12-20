---
title: "macOS Development Environment"
date: 2026-06-27
weight: 20
geekdocHidden: false
---

The current macOS pull-request build is defined in
`.github/workflows/ci-macos.yml`. Use that workflow as the source of truth when
checking platform-specific dependencies or flags.

The native Darwin ARM64 Woodpecker workflow is defined in `.woodpecker/macos.yml`
and `ci/woodie/macos.sh`; see [macOS Woodie agent](macos-woodie.md) for host
registration and [macOS coverage options](../testing/macos-coverage-options.md)
for the coverage boundary.

At the time of this note, the job uses `macos-latest`, Homebrew, PostgreSQL 18,
and clang through ccache. It builds the topology, SFCGAL, and protobuf paths,
but disables raster and interrupt tests:

```sh
brew update
brew install \
  autoconf automake libtool pkg-config \
  ccache \
  gdal geos icu4c json-c libpq libxml2 \
  proj protobuf-c sfcgal cunit \
  docbook docbook-xsl \
  postgresql@18 gettext
brew link --force gettext
```

The workflow exports Homebrew include and library paths before configuring:

```sh
export HOMEBREW_PREFIX=/opt/homebrew
export PATH="${HOMEBREW_PREFIX}/opt/postgresql@18/bin:${HOMEBREW_PREFIX}/bin:${HOMEBREW_PREFIX}/sbin:${HOMEBREW_PREFIX}/opt/ccache/libexec:${PATH}"
export PGCONFIG="${HOMEBREW_PREFIX}/opt/postgresql@18/bin/pg_config"
export CFLAGS="-I${HOMEBREW_PREFIX}/opt/gettext/include -I${HOMEBREW_PREFIX}/opt/postgresql@18/include -I${HOMEBREW_PREFIX}/include -Wno-nullability-completeness"
export LDFLAGS="-L${HOMEBREW_PREFIX}/opt/gettext/lib -L${HOMEBREW_PREFIX}/opt/postgresql@18/lib"
export CXXFLAGS="-std=c++17"
export CC="ccache clang"
export CXX="ccache clang++"
```

Then it runs:

```sh
./autogen.sh
./configure \
  --without-interrupt-tests \
  --with-topology \
  --without-raster \
  --with-sfcgal \
  --with-protobuf \
  --with-pgconfig="${PGCONFIG}"

brew services start postgresql@18
make -j"$(sysctl -n hw.logicalcpu)"
sudo make install
make -j"$(sysctl -n hw.logicalcpu)" check RUNTESTFLAGS="-v --extension --dumprestore"
brew services stop postgresql@18
```

If local behavior differs from CI, first compare the local Homebrew package
versions, `HOMEBREW_PREFIX`, PostgreSQL major version, and configure flags
against `.github/workflows/ci-macos.yml`.

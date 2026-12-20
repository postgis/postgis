---
title: "FreeBSD Development Environment"
date: 2026-06-27
weight: 30
geekdocHidden: false
---

The current FreeBSD pull-request build is defined in
`.github/workflows/ci-freebsd.yml`. Use that workflow as the source of truth
when checking platform-specific dependencies or flags.

At the time of this note, the job runs FreeBSD 15.1 through
`vmactions/freebsd-vm`, switches the package repository from quarterly to
latest, installs PostgreSQL 18 packages, and builds with clang through ccache.
It builds the topology, SFCGAL, and protobuf paths, but disables raster:

```sh
sed -i.bak \
  -e 's,pkg+http://pkg.FreeBSD.org/${ABI}/quarterly,pkg+http://pkg.FreeBSD.org/${ABI}/latest,' \
  /etc/pkg/FreeBSD.conf
ASSUME_ALWAYS_YES=yes pkg bootstrap -f
env IGNORE_OSVERSION=yes pkg update -f
env IGNORE_OSVERSION=yes pkg install -y \
  autoconf automake bison ccache-static cunit docbook \
  gdal geos gmake iconv json-c libtool libxml2 libxslt \
  pkgconf postgresql18-contrib postgresql18-server \
  proj protobuf-c sfcgal
projsync --system-directory --source-id us_noaa
projsync --system-directory --source-id ch_swisstopo
```

The workflow sets the compiler and ccache environment before configuring:

```sh
export CC="ccache clang"
export CXX="ccache clang++"
export CCACHE_STATIC_PREFIX="/usr/local"
export MAKEJOBS="-j2"
```

Then it runs:

```sh
find . -name "*.pl" | xargs sed -i '' 's|/usr/bin/perl|/usr/bin/env perl|'

./autogen.sh
./configure \
  PKG_CONFIG=/usr/local/bin/pkgconf \
  CFLAGS="-isystem /usr/local/include -Wall -fno-omit-frame-pointer -Werror" \
  LDFLAGS="-L/usr/local/lib" \
  --with-libiconv-prefix=/usr/local \
  --with-topology \
  --without-raster \
  --with-sfcgal=/usr/local/bin/sfcgal-config \
  --with-protobuf

service postgresql oneinitdb
service postgresql onestart
su postgres -c "createuser -s $(whoami)"

gmake ${MAKEJOBS}
gmake ${MAKEJOBS} install
gmake ${MAKEJOBS} check RUNTESTFLAGS="-v --extension --dumprestore"
service postgresql onestop
```

If local behavior differs from CI, first compare the FreeBSD release, package
repository, PostgreSQL package major version, `pkgconf` path, and configure
flags against `.github/workflows/ci-freebsd.yml`.

## Woodie FreeBSD local-backend runner

The manual workflow in `.woodpecker/freebsd.yml` runs `ci/woodie/freebsd.sh` on
an unprivileged `freebsd/amd64` agent with the `local` backend and the
`osgeo-capability=freebsd-native` label. It clears inherited PostgreSQL client
environment variables (including `PGHOSTADDR`), builds serially, and stages the
PostGIS package in a private copy of PostgreSQL for the install and upgrade
checks. The database listens only on a job-specific Unix socket.

The [draft buildbot recipe](https://gitea.osgeo.org/postgis/postgis-buildbots/src/branch/freebsd14-runner-iac/freebsd/freebsd14_runner)
defaults to FreeBSD 14.3, which reached [end of life on 30 June 2026](https://lists.freebsd.org/archives/freebsd-announce/2026-June/000277.html).
When using the FreeBSD 14 recipe, set `FREEBSD_VERSION="14.5-RELEASE"` in
`config/runner.local.env` and provision a fresh guest. Check the
[supported releases](https://www.freebsd.org/security/) before provisioning.
Keep the workflow manual until an exact-commit run passes on the supported
guest. See [CI gating](../testing/ci-gating.md) before enabling it for pull
requests.

The recipe's `config/packages.txt` pairs GDAL with PostgreSQL 18. Keep the
PostgreSQL packages on the major version GDAL requires so that `pkg` can
install both. Include Python 3 for the build and documentation checks. The
workflow adds `/usr/local/lib` to the linker search path for GNU libiconv.

### Reproducing a manual job failure

Set `source_repo`, `source_ref`, and `commit_sha` from the Woodie run. For
a fork branch, use the contributor's repository. In a disposable PostGIS
checkout, fetch the ref and check out the recorded commit:

```sh
git fetch "$source_repo" "$source_ref"
git checkout --detach "$commit_sha"
test "$(git rev-parse HEAD)" = "$commit_sha"
```

The Woodie step log includes the guest and PostgreSQL versions. On failure,
it also prints the tail of the PostgreSQL log and any regression diffs
before removing its temporary directories.

To reproduce in the disposable buildbot guest, set `POSTGIS_SRC` to the
checkout and `VERIFY_JOBS=1` in `config/runner.local.env`. Run `make verify`
in `freebsd/freebsd14_runner` after provisioning the guest. The recipe
writes host logs under `logs/` and result bundles under `artifacts/`.
If the bundle is missing, start the same guest with `make start`, copy
`/tmp/postgis-results/` using the recipe's SSH settings, and run `make stop`.

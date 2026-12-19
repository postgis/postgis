---
title: "macOS Woodie Agent"
date: 2026-07-30
weight: 25
geekdocHidden: false
---

PostGIS' Woodpecker macOS workflow is `.woodpecker/macos.yml`, which runs
`ci/woodie/macos.sh` on a registered Apple Silicon Woodpecker agent for pushes,
pull requests, and tags. Fork pull-request pipelines must require maintainer
approval before running on it.

macOS may only run on Apple hardware. Do not run a macOS guest on geocint, do
not use Darling or OSX-KVM as a substitute CI host, and do not download macOS
images for Woodie.

The workflow is constrained to these labels:

```text
platform=darwin/arm64
osgeo-capability=macos-native
```

The agent must advertise those labels as mandatory labels so unrelated
workflows cannot land on the host:

```sh
WOODPECKER_AGENT_LABELS='!platform=darwin/arm64,!osgeo-capability=macos-native'
```

## Host Setup

Use a dedicated unprivileged macOS user, for example `woodie`. `ci/woodie/macos.sh`
refuses to run as `root` and installs PostGIS into job-specific temporary
directories with `DESTDIR` against a private PostgreSQL 18 cluster, so it needs
no `sudo` access or Homebrew service changes during CI jobs.

Install Xcode Command Line Tools and Homebrew under the Apple Silicon prefix:

```sh
xcode-select --install
/bin/bash -c "$(curl -fsSL https://raw.githubusercontent.com/Homebrew/install/HEAD/install.sh)"
```

Install the dependency set used by `.github/workflows/ci-macos.yml` (and Python 3
for `ci/ci_need_suite.py` and `ci/woodie/relocate-extension-scripts.py`):

```sh
export PG=18
brew update
brew install \
  autoconf automake libtool pkg-config \
  ccache python3 \
  gdal geos icu4c json-c libpq libxml2 \
  proj protobuf-c sfcgal cunit \
  docbook docbook-xsl \
  postgresql@${PG} gettext
brew link --force gettext
ccache --max-size=1G
```

Create Woodpecker directories:

```sh
sudo mkdir -p /usr/local/etc/woodpecker /usr/local/var/woodpecker/postgis-macos
sudo chown -R woodie:staff /usr/local/etc/woodpecker /usr/local/var/woodpecker
chmod 700 /usr/local/etc/woodpecker /usr/local/var/woodpecker/postgis-macos
```

Fetch the Darwin ARM64 Woodpecker agent binary from the same Woodpecker release
series as the active OSGeo fleet. Verify the target server version before installing:

```sh
curl -fsS https://woodie.osgeo.org/version
```

Example for 3.16.0:

```sh
cd /tmp
curl -LO https://github.com/woodpecker-ci/woodpecker/releases/download/v3.16.0/woodpecker-agent_darwin_arm64.tar.gz
tar -xzf woodpecker-agent_darwin_arm64.tar.gz
sudo install -m 0755 woodpecker-agent /usr/local/bin/woodpecker-agent
```

## Registration Secret

Use the same agent registration secret mechanism as the FreeBSD and Windows
guests: copy the OSGeo `WOODPECKER_AGENT_SECRET` from the private SAC
`woodpecker-agent-config` repository's `agent-rc` file, or from an existing
donated host's `/etc/woodpecker/agent-secret.conf` when the operator
authorizes that transfer. This is the agent gRPC registration secret, not a
Woodie user API token and not a Gitea token.

Store it on the Mac as a file readable only by the agent user:

```sh
printf "%s" "$WOODPECKER_AGENT_SECRET" | sudo sh -c 'umask 077; cat > /usr/local/etc/woodpecker/agent-secret.conf'
sudo chown woodie:staff /usr/local/etc/woodpecker/agent-secret.conf
sudo chmod 600 /usr/local/etc/woodpecker/agent-secret.conf
```

## launchd Service

Write `/usr/local/etc/woodpecker/postgis-macos-agent.env`:

```sh
WOODPECKER_SERVER=agent.woodie.osgeo.org:443
WOODPECKER_GRPC_SECURE=true
WOODPECKER_BACKEND=local
WOODPECKER_BACKEND_LOCAL_TEMP_DIR=/usr/local/var/woodpecker/postgis-macos
WOODPECKER_HOSTNAME=postgis-macos-darwin-arm64
WOODPECKER_MAX_WORKFLOWS=1
WOODPECKER_AGENT_SECRET_FILE=/usr/local/etc/woodpecker/agent-secret.conf
WOODPECKER_AGENT_CONFIG_FILE=/usr/local/etc/woodpecker/agent.conf
WOODPECKER_LOG_LEVEL=info
WOODPECKER_AGENT_LABELS=!platform=darwin/arm64,!osgeo-capability=macos-native
PATH=/opt/homebrew/opt/postgresql@18/bin:/opt/homebrew/bin:/opt/homebrew/sbin:/opt/homebrew/opt/ccache/libexec:/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin
```

Install `/usr/local/bin/postgis-woodpecker-agent-wrapper`:

```sh
sudo tee /usr/local/bin/postgis-woodpecker-agent-wrapper >/dev/null <<'EOF'
#!/bin/sh
set -eu
set -a
. /usr/local/etc/woodpecker/postgis-macos-agent.env
set +a
exec /usr/local/bin/woodpecker-agent
EOF
sudo chown root:wheel /usr/local/bin/postgis-woodpecker-agent-wrapper
sudo chmod 0755 /usr/local/bin/postgis-woodpecker-agent-wrapper
```

Write `/Library/LaunchDaemons/org.osgeo.postgis.woodpecker-agent.plist`:

```xml
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN"
  "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>Label</key>
  <string>org.osgeo.postgis.woodpecker-agent</string>
  <key>UserName</key>
  <string>woodie</string>
  <key>GroupName</key>
  <string>staff</string>
  <key>ProgramArguments</key>
  <array>
    <string>/usr/local/bin/postgis-woodpecker-agent-wrapper</string>
  </array>
  <key>WorkingDirectory</key>
  <string>/usr/local/var/woodpecker/postgis-macos</string>
  <key>RunAtLoad</key>
  <true/>
  <key>KeepAlive</key>
  <true/>
  <key>StandardOutPath</key>
  <string>/usr/local/var/woodpecker/postgis-macos/agent.log</string>
  <key>StandardErrorPath</key>
  <string>/usr/local/var/woodpecker/postgis-macos/agent.err</string>
</dict>
</plist>
```

Load and verify:

```sh
sudo chown root:wheel /Library/LaunchDaemons/org.osgeo.postgis.woodpecker-agent.plist
sudo chmod 644 /Library/LaunchDaemons/org.osgeo.postgis.woodpecker-agent.plist
sudo launchctl bootstrap system /Library/LaunchDaemons/org.osgeo.postgis.woodpecker-agent.plist
sudo launchctl enable system/org.osgeo.postgis.woodpecker-agent
sudo launchctl print system/org.osgeo.postgis.woodpecker-agent
tail -100 /usr/local/var/woodpecker/postgis-macos/agent.log
```

Read back the Woodie agent inventory and confirm one schedulable agent has the
`platform=darwin/arm64` and `osgeo-capability=macos-native` labels and reports
`backend=local`, capacity 1, fresh contact, and no unrelated capability labels.

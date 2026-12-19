---
title: "Development Environments"
date: 2026-06-26
weight: 30
geekdocHidden: false
geekdocCollapseSection: true
---

These pages describe repeatable environments for building and testing PostGIS.

* [Ubuntu setup](ubuntu.md) covers a local Ubuntu package-based environment.
* [macOS setup](macos.md) covers the Homebrew-based GitHub Actions environment.
* [macOS Woodie agent](macos-woodie.md) covers the physical-Mac Woodpecker
  agent bootstrap.
* [FreeBSD setup](freebsd.md) covers the FreeBSD VM GitHub Actions environment.
* [Windows setup](windows.md) covers the current MSYS2 and Winnie MinGW build
  surfaces.
* [Docker setup](docker.md) covers the OSGeo and `postgis-build-env` container
  workflows.

Keep environment-specific setup here. Put test strategy in [Testing and
debugging](../testing/_index.md), source-formatting rules in [Coding style](../style.md),
and release policy in [Release and upgrade rules](../release/_index.md).

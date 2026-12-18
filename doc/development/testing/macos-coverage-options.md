---
title: "macOS Coverage Options"
date: 2026-07-27
weight: 11
geekdocHidden: false
---

The GitHub Actions workflow in `.github/workflows/ci-macos.yml` remains the
existing Darwin job. `.woodpecker/macos.yml` adds native Darwin ARM64 coverage
on the registered Apple agent, using Homebrew dependencies, Apple clang, a
private PostgreSQL instance, and extension and dump/restore regressions.

Woodpecker jobs running on Linux cannot substitute for either Darwin lane.
Containers, Wine, and cross-compilation do not exercise Darwin libc, the Mach-O dynamic
loader, Homebrew's dependency graph, Apple clang, Darwin filesystem behavior, or
codesign and SIP-adjacent behavior. Real macOS coverage needs macOS on Apple
hardware.

## Option 1: Keep The GitHub Actions Job

This is the recommended default.

The GitHub Actions macOS job and the native Woodpecker workflow provide
independent Darwin build and regression results.

If GitHub Actions is unavailable, the release checklist can still track the
Apple Silicon build on Woodpecker.

The cost is the existing GitHub Actions dependency. As of 2026-07-27, GitHub's
published hosted-runner rates list standard macOS at `$0.062` per minute,
larger macOS at `$0.077` per minute, and M2 Pro larger macOS at `$0.102` per
minute. Public-repository billing and organization quotas are GitHub account
policy, not a PostGIS repository setting, so the operational risk is runner
availability and image churn more than direct per-minute cost in this repo.

## Option 2: Maintain The Registered Apple Woodpecker Agent

The native Woodpecker workflow uses a registered Apple agent. Keeping this lane
available requires maintaining that host, its Woodpecker agent, and Homebrew
dependencies. The workflow matches `platform: darwin/arm64` and
`osgeo-capability: macos-native`. Provision the registered Local backend with
Apple clang, Python 3, and the Homebrew build dependencies from
`.github/workflows/ci-macos.yml`, including PostgreSQL 18. The workflow uses
the installed binaries directly and writes the cluster and PostGIS
installation into job-specific directories. It needs no package installation
or service changes during the job.

Representative hosted Apple hardware prices found on 2026-07-27:

| Provider | Representative published price | Third-party agent feasibility |
| -------- | ------------------------------ | ----------------------------- |
| MacStadium | M2 Mac mini from `$109` per month; M4 Mac mini from `$149` per month | Suitable in principle. The product is dedicated Apple hardware with root access, a dedicated IP address, and current macOS, so a Woodpecker agent can be installed by the project. |
| Macly | M4 Mac mini `$99.99` per month or `$14.99` per day | Suitable in principle. The product advertises full SSH/admin access and explicitly says users can install any CI/CD agent. |
| Scaleway Apple Mac mini | M4 advertised at `EUR 0.22` per hour in Scaleway's product announcement, about `EUR 160.60` for a 730-hour month before tax; the product page describes dedicated Mac minis reachable over remote desktop or SSH | Suitable in principle. The product exposes a dedicated Mac mini and documents runner setup; the project would administer the Woodpecker agent. |
| AWS EC2 Mac Dedicated Host | `mac2-m2` listed at `$0.878` per host-hour and `mac-m4` listed on the dedicated-host price table; EC2 Mac hosts have a 24-hour minimum allocation | Technically suitable but usually too expensive for always-on open-source CI. It is dedicated Apple hardware presented as EC2 infrastructure, so installing an agent is possible, but the host-hour model makes it a poor fit for a mostly idle PostGIS Darwin lane. |
| MacinCloud Dedicated Server | Dedicated server advertised from `$49` per month | Possibly suitable only for tiers with full administrator/root access. Shared or managed remote-desktop plans are not enough for an unattended Woodpecker agent. |

The real total is provider cost plus OS patching, Homebrew cache and package
maintenance, Woodpecker secret handling, runner upgrades, monitoring, and a
named administrator. If nobody owns those tasks, the hosted runner will become a
stale red CI row rather than useful parity.

## Option 3: Project-Owned Apple Hardware

A project-owned Mac mini is the usual physical answer. As of 2026-07-27,
Apple's US shop structured product data listed the Mac mini aggregate low price
as `$799`, with M4 and M4 Pro configurations available. The CI total is not only
the purchase price:

* a Mac mini with enough RAM and storage for Homebrew, PostgreSQL, build trees,
  and ccache;
* hosting on an OSGeo-administered buildbot network or on a trusted
  maintainer's desk;
* outbound network access to `woodie.osgeo.org`, plus a policy for inbound SSH
  or VPN administration if needed;
* power, storage replacement, OS upgrades, reboots, and physical recovery;
* a named administrator who keeps the Woodpecker agent, Homebrew dependencies,
  and macOS updates current.

OSGeo already hosts buildbots, so this is not a new infrastructure category.
When evaluating dedicated project hardware against maintaining an existing
donated agent, weigh hardware and hosting administration against keeping
Woodpecker's Apple Silicon signal independent of GitHub Actions.

## Option 4: Virtualized macOS

Virtualized macOS is only a compliant CI option when it runs on Apple hardware.
Apple's current macOS license permits up to two additional macOS instances in
virtual operating system environments on each Apple-branded computer the
licensee owns or controls and that is already running macOS, for software
development and testing. The same license language does not permit using those
virtualized copies for service-bureau, time-sharing, terminal-sharing, relay, or
similar services.

That permits a project-owned or hosted Apple machine to run macOS VMs for
isolation and reproducibility, subject to the license and the provider's terms.
It does not permit a Linux KVM host, ordinary cloud VM, or non-Apple bare-metal
host to run macOS as a Woodpecker substitute.

## Recommendation

Keep the GitHub Actions macOS job and use the Woodpecker workflow to cover
Apple Silicon in OSGeo CI. The
Woodpecker agent must remain registered and maintained, and fork pull-request
pipelines must require approval before running on it. This workflow does not
make Linux containers or virtual machines a substitute for Darwin execution.

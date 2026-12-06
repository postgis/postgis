# Automatic clone diagnostics

The `extended-diagnostics` step investigates the intermittent clone/network failures
tracked in [OSGeo SAC ticket 3666](https://trac.osgeo.org/osgeo/ticket/3666).
It is the last step of every PostGIS Woodpecker workflow. No separate diagnostic
workflow or manually selected runner is needed.

## What happens automatically

The observer reads the original clone logs of its own workflow (matrix variants
included) through the anonymous Woodie API. A healthy clone gets a short per-step
summary, a `SAC_DNS_OK` line and a `SAC_DNS_BASELINE` line with one direct
query to each known resolver, so resolver reachability is known for healthy
runs too, not only after a failure. A network error starts bounded follow-up tests
(DNS over UDP/TCP/no-EDNS to the configured resolvers, system lookup, HTTPS to
`gitea.osgeo.org`) and produces a diagnosis with evidence, likely causes, suggested
fixes and verification steps. Errors that an existing clone retry already
recovered are reported too, even on a green build.

The original clone stages, credentials, retry behaviour, build steps and agent
selection are unchanged. The step has `failure: ignore`, the program exits 0 on
every path (including bad arguments, internal errors and a 150 second watchdog),
and the shell wrapper ends in `exit 0`, so it cannot turn a successful build red
or replace an existing build failure.

The original clone log is evidence from the actual clone image. Follow-up tests
run in the Debian build image and are identified separately; a later successful
test does not erase an earlier intermittent error. If the original logs cannot be
retrieved, the report keeps that uncertainty explicit.

## Where the program comes from

The step runs the first of these that exists:

1. `/usr/local/bin/sac_dns_debug.py`, installed in the
   `repo.osgeo.org/postgis/build-test:debian13` image (built from
   `build-test/Containerfile.debian13` in `postgis/postgis-docker`).
2. `ci/sac_dns_debug.py` from the checkout (this directory). It is used while the
   image on an agent is older than the image build, since `pull: false` reuses the
   cached image.
3. Neither: the step prints one line and exits 0. This happens when the checkout
   failed on an agent with an old image.

Keep `ci/sac_dns_debug.py` and `build-test/sac_dns_debug.py` in postgis-docker
identical. The program needs only Python 3.9+ and its standard library.

## What it reads and sends

* Reads: the Woodie API (`woodie.osgeo.org` only, anonymous, no token),
  `/etc/resolv.conf`, `/etc/hosts`, `/proc/net/*` counters.
* Network: DNS queries to the resolvers listed in `/etc/resolv.conf`, and HTTPS to
  `gitea.osgeo.org`. No token, secret or environment dump is read or sent. Only a
  fixed list of `CI_*` variables is recorded.
* Output: the step log. Nothing is posted to tickets, chat or mail.

## Results and cost

Read the `extended-diagnostics` step log. The full JSON report is encoded between
`SAC_DNS_REPORT_BEGIN` and `SAC_DNS_REPORT_END` in that log, and
`/tmp/sac-dns-results` inside the step container, so it can be recovered after the
workspace disappears. Findings are recommendations, not configuration changes.

Each workflow starts one extra container and makes up to five bounded read-only
requests to the Woodie API: pipeline metadata and up to four clone logs. Healthy
clones do not trigger active DNS/HTTPS tests. Incident collection uses
`--seconds 20 --rounds 2`; an already-started probe can finish after that window,
and the step is capped at 120 seconds by `timeout`.

Cancelled/timed-out workflows, setup failures, or inability to start the container
can prevent diagnostics from running. Paused agents remain paused.

## Manual use

The same program can collect a longer sample directly on a host or inside an
existing container. Use a new output directory:

```sh
python3 ci/sac_dns_debug.py --seconds 90 --out /tmp/sac-dns-sample
```

Saved result directories, JSON reports or saved Woodpecker logs can be compared:

```sh
python3 ci/sac_dns_debug.py --compare /tmp/affected/report.json /tmp/control/report.json
```

To test the observer against a finished workflow, set the variables Woodpecker
provides and run it (this needs the workflow to be public on Woodie):

```sh
CI_PIPELINE_URL=https://woodie.osgeo.org/repos/30/pipeline/NUMBER \
CI_PIPELINE_NUMBER=NUMBER CI_WORKFLOW_NUMBER=1 \
python3 ci/sac_dns_debug.py --observe-ci --out /tmp/sac-dns-test
```

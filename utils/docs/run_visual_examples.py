#!/usr/bin/env python3
"""Run the manual example build against a temporary, socket-only server."""

import argparse
from contextlib import ExitStack, suppress
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time
from postgis_exampletest import complete_cache


class ClusterUnavailable(RuntimeError):
    """The local PostgreSQL installation could not start a private server."""


class Interrupted(RuntimeError):
    """The documentation build was interrupted."""


class ExampleCluster:
    def __init__(self, bindir):
        self.bindir = bindir
        self.signal = None

    def interrupt(self, signum, _frame):
        self.signal = signum

    def check_interrupted(self):
        if self.signal is not None:
            raise Interrupted("Visual example build interrupted")

    def wait(self, process):
        try:
            while True:
                self.check_interrupted()
                try:
                    return process.wait(timeout=0.2)
                except subprocess.TimeoutExpired:
                    pass
        except Interrupted:
            # Also stop the submake's children if the signal reached only us.
            with suppress(ProcessLookupError):
                os.killpg(process.pid, signal.SIGTERM)
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    os.killpg(process.pid, signal.SIGKILL)
            process.wait()
            raise

    def run(self, builddir, command):
        for tool in ("initdb", "pg_ctl", "postgres", "pg_isready", "psql", "createdb"):
            path = self.bindir / tool
            if not path.is_file() or not os.access(path, os.X_OK):
                raise ClusterUnavailable(f"{path} is unavailable")

        # Ignore TMPDIR here: it can be longer than a Unix socket address.
        with ExitStack() as directories:
            try:
                socket = directories.enter_context(tempfile.TemporaryDirectory(prefix="pgdoc-", dir="/tmp"))
                work = directories.enter_context(tempfile.TemporaryDirectory(prefix="doc-examples-", dir=builddir))
            except OSError as exc:
                raise ClusterUnavailable(str(exc)) from exc
            return self.run_in_directory(Path(work), socket, command)

    def run_in_directory(self, work, socket, command):
        data = work / "data"
        port = "55432"
        connection = dict(PGHOST=socket, PGPORT=port, PGUSER="postgres", PGDATABASE="postgres")
        env = {name: value for name, value in os.environ.items()
               if not name.startswith("PG") or name == "PGIS_REG_TMPDIR"}
        env.update(connection, PSQLRC=os.devnull)
        env["PATH"] = str(self.bindir) + os.pathsep + os.environ.get("PATH", "")
        initdb_log = work / "initdb.log"
        postgres_log = work / "postgres.log"
        try:
            with initdb_log.open("w") as log:
                result = self.wait(subprocess.Popen(
                    [self.bindir / "initdb", "-D", data, "-U", "postgres", "-A", "trust",
                     "--locale=C", "--encoding=UTF8", "--no-sync"],
                    env=env, stdout=log, stderr=subprocess.STDOUT, start_new_session=True,
                ))
            if result:
                message = initdb_log.read_text(errors="replace").strip()
                raise ClusterUnavailable(f"initdb failed: {message}")

            with (data / "postgresql.conf").open("a") as config:
                config.write(f"\nlisten_addresses = ''\nunix_socket_directories = '{socket}'\n"
                             f"port = {port}\nfsync = off\n")

            self.check_interrupted()
            with postgres_log.open("w") as log:
                server = subprocess.Popen(
                    [self.bindir / "postgres", "-D", data], env=env,
                    stdout=log, stderr=subprocess.STDOUT, start_new_session=True,
                )
        except OSError as exc:
            raise ClusterUnavailable(str(exc)) from exc

        try:
            self.wait_until_ready(server, env, postgres_log)
            self.check_interrupted()
            # Command-line Make overrides also propagate through MAKEFLAGS.
            overrides = [f"{name}={value}" for name, value in connection.items()]
            # The recursive Make recipe passes its jobserver descriptors through.
            return self.wait(subprocess.Popen(
                [*command, *overrides, "EXAMPLETEST_PRIVATE=yes", "EXAMPLETESTDB=postgis_exampletest"],
                env=env,
                close_fds=False, start_new_session=True,
            ))
        finally:
            try:
                if server.poll() is None and (data / "postmaster.pid").exists():
                    subprocess.run(
                        [self.bindir / "pg_ctl", "-D", data, "-m", "fast", "-w", "-t", "10", "stop"],
                        env=env, stdout=subprocess.DEVNULL, start_new_session=True,
                    )
            finally:
                if server.poll() is None:
                    server.send_signal(signal.SIGQUIT)
                server.wait()

    def wait_until_ready(self, server, env, log):
        deadline = time.monotonic() + 60
        while server.poll() is None and time.monotonic() < deadline:
            self.check_interrupted()
            try:
                ready = subprocess.run(
                    [self.bindir / "pg_isready", "-q", "-t", "1"], env=env,
                    start_new_session=True,
                )
            except OSError as exc:
                raise ClusterUnavailable(str(exc)) from exc
            if ready.returncode == 0:
                return
            time.sleep(0.1)
        message = log.read_text(errors="replace").strip()
        detail = f": {message}" if message else ""
        raise ClusterUnavailable(f"PostgreSQL did not start{detail}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bindir", type=Path)
    parser.add_argument("builddir", type=Path)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("command", nargs=argparse.REMAINDER)
    args = parser.parse_args()

    if os.name == "posix" and args.bindir.is_absolute():
        cluster = ExampleCluster(args.bindir)
        for signum in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP):
            signal.signal(signum, cluster.interrupt)
        try:
            result = cluster.run(args.builddir, args.command)
            cluster.check_interrupted()
            if result:
                return result
            if complete_cache(args.manifest):
                return 0
            print("Visual example execution did not produce a complete asset cache.", file=sys.stderr)
            return 1
        except Interrupted as exc:
            print(exc, file=sys.stderr)
            return 128 + cluster.signal
        except ClusterUnavailable as exc:
            reason = " ".join(str(exc).split())
    else:
        reason = "a configured PostgreSQL installation with Unix sockets is required"

    print(f"Unable to execute visual examples: {reason}", file=sys.stderr)
    return 1


if __name__ == "__main__":
    raise SystemExit(main())

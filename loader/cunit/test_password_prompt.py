#!/usr/bin/env python3
"""Exercise pgsql2shp's terminal prompt without a database (Linux)."""
import fcntl
import os
import pty
import select
import shlex
import signal
import subprocess
import sys
import tempfile
import termios
import time
from pathlib import Path

binary = str(Path(sys.argv[1]).resolve())
source = Path(__file__).with_name("password_prompt_stub.c")


def run_pty(args, input_bytes=None, env_extra=None, send_sigint=False,
            redirect_stdin=False, suspend=False, stderr_file=None):
    master, slave = pty.openpty()
    env = os.environ.copy()
    env["LD_PRELOAD"] = shim
    env["LC_ALL"] = "C"
    env.pop("PGPASSWORD", None)
    env.pop("PGIS_TEST_FAIL_TERMIOS", None)
    env.pop("PGIS_TEST_EXPECTED_PASSWORD", None)
    if env_extra:
        env.update(env_extra)
    def attach_terminal():
        os.setsid()
        fcntl.ioctl(slave, termios.TIOCSCTTY)

    redirect = redirect_stdin or stderr_file is not None
    child_setup = attach_terminal if redirect else os.setpgrp if suspend else None
    proc = subprocess.Popen(
        [binary] + args + ["postgres", "dummy"],
        stdin=subprocess.DEVNULL if redirect_stdin else slave,
        stdout=slave,
        stderr=slave if stderr_file is None else stderr_file,
        env=env,
        pass_fds=(slave,) if redirect else (),
        preexec_fn=child_setup,
    )
    output = b""
    sent = False
    resumed = False
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline:
        ready, _, _ = select.select([master], [], [], 0.1)
        if not ready and proc.poll() is not None:
            break
        if ready:
            try:
                data = os.read(master, 4096)
            except OSError:
                break
            if not data:
                break
            output += data
            if output.count(b"Password: ") > int(resumed) and not sent:
                assert not termios.tcgetattr(slave)[3] & termios.ECHO, "password echo enabled"
                if suspend and not resumed:
                    os.kill(proc.pid, signal.SIGTSTP)
                    try:
                        while time.monotonic() < deadline:
                            _, status = os.waitpid(proc.pid, os.WUNTRACED | os.WNOHANG)
                            if os.WIFSTOPPED(status):
                                break
                            time.sleep(0.01)
                        else:
                            raise AssertionError("pgsql2shp did not stop on SIGTSTP")
                        assert termios.tcgetattr(slave)[3] & termios.ECHO, "echo disabled while stopped"
                    except BaseException:
                        proc.kill()
                        proc.wait()
                        raise
                    os.kill(proc.pid, signal.SIGCONT)
                    resumed = True
                    continue
                if send_sigint:
                    os.kill(proc.pid, signal.SIGINT)
                elif input_bytes is not None:
                    os.write(master, input_bytes)
                sent = True
    try:
        proc.wait(timeout=3)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait()
        raise AssertionError("pgsql2shp prompt timed out")
    assert termios.tcgetattr(slave)[3] & termios.ECHO, "terminal echo was not restored"
    os.close(master)
    os.close(slave)
    return proc.returncode, output, sent


with tempfile.TemporaryDirectory() as tmp:
    shim = str(Path(tmp) / "stub.so")
    subprocess.run(
        shlex.split(os.environ.get("CC", "cc")) + ["-shared", "-fPIC", str(source), "-ldl", "-o", shim],
        check=True,
    )

    pw = b"test-password"

    # 1. Normal interactive prompt
    rc, out, sent = run_pty([], pw + b"\n")
    assert sent and rc != 0 and pw not in out
    assert b"test retry reached (attempts=2)" in out, out
    print("password prompt: normal")

    # 2. Failure disabling terminal echo: never prompts or reads password
    rc, out, sent = run_pty([], pw + b"\n", env_extra={"PGIS_TEST_FAIL_TERMIOS": "1"})
    assert not sent and b"Password: " not in out and pw not in out
    assert b"test initial connection failed (attempts=1)" in out, out
    print("password prompt: fail")

    # 3. SIGINT restores terminal echo and re-raises SIGINT
    rc, out, sent = run_pty([], send_sigint=True)
    assert sent and rc == -signal.SIGINT, (rc, out)
    print("password prompt: interrupt")

    # 4. EOF (Ctrl-D) cancels prompt without retrying
    rc, out, sent = run_pty([], b"\x04")
    assert sent and rc != 0
    assert b"test initial connection failed (attempts=1)" in out, out
    print("password prompt: eof")

    # 5. Long password (>1024 bytes) is not truncated
    long_pw = b"L" * 2048
    rc, out, sent = run_pty(
        [],
        long_pw + b"\n",
        env_extra={"PGIS_TEST_EXPECTED_PASSWORD": long_pw.decode("ascii")},
    )
    assert sent and rc != 0 and long_pw not in out
    assert b"test retry reached (attempts=2)" in out, out
    print("password prompt: long")

    # 6. -w never prompts even on a TTY
    rc, out, sent = run_pty(["-w"], pw + b"\n")
    assert not sent and b"Password: " not in out
    assert b"test initial connection failed (attempts=1)" in out, out
    print("password prompt: never (-w)")

    # 7. -W forces prompt before initial connection (attempts=1)
    rc, out, sent = run_pty(["-W"], pw + b"\n")
    assert sent and rc != 0 and pw not in out
    assert b"test retry reached (attempts=1)" in out, out
    print("password prompt: force (-W)")

    # 8. -W on non-TTY fails without calling PQconnectdb
    env = os.environ.copy()
    env["LD_PRELOAD"] = shim
    env["LC_ALL"] = "C"
    proc = subprocess.run(
        [binary, "-W", "postgres", "dummy"],
        stdin=subprocess.DEVNULL,
        capture_output=True,
        env=env,
        start_new_session=True,
        timeout=5,
    )
    assert proc.returncode != 0
    assert b"Unable to prompt for password" in proc.stderr, proc.stderr
    assert b"test initial connection failed" not in proc.stderr, proc.stderr
    print("password prompt: force non-tty")

    # 9. CLI precedence: -w -W prompts; -W -w never prompts; -P x -W prompts; -W -P pw skips prompt
    rc, out, sent = run_pty(["-w", "-W"], pw + b"\n")
    assert sent and b"test retry reached (attempts=1)" in out, out
    rc, out, sent = run_pty(["-W", "-w"], pw + b"\n")
    assert not sent and b"Password: " not in out and b"test initial connection failed (attempts=1)" in out, out
    rc, out, sent = run_pty(["-P", "wrong", "-W"], pw + b"\n")
    assert sent and b"test retry reached (attempts=1)" in out, out
    rc, out, sent = run_pty(["-W", "-P", "test-password"])
    assert not sent and b"Password: " not in out and b"test retry reached (attempts=1)" in out, out
    print("password prompt: flag precedence")

    # 10. Retry limit: wrong prompted password fails after 1 retry (attempts=2)
    rc, out, sent = run_pty([], b"wrong-password\n")
    assert sent and rc != 0 and b"wrong-password" not in out
    assert b"test password mismatch (attempts=2)" in out, out
    print("password prompt: retry limit")

    # 11. Redirected stdin can still use the controlling terminal.
    rc, out, sent = run_pty([], pw + b"\n", redirect_stdin=True)
    assert sent and rc != 0 and pw not in out
    assert b"test retry reached (attempts=2)" in out, out
    print("password prompt: redirected stdin")

    # 12. Job-control suspension restores echo and resumes with a fresh prompt.
    rc, out, sent = run_pty([], pw + b"\n", suspend=True)
    assert sent and rc != 0 and pw not in out
    assert out.count(b"Password: ") == 2 and b"test retry reached (attempts=2)" in out, out
    print("password prompt: suspend and resume")

    # 13. Prompt and newline belong to the terminal even with stderr redirected.
    for redirect_stdin in (False, True):
        with tempfile.TemporaryFile() as stderr_file:
            rc, out, sent = run_pty([], pw + b"\n", redirect_stdin=redirect_stdin,
                                    stderr_file=stderr_file)
            stderr_file.seek(0)
            diagnostics = stderr_file.read()
        assert sent and rc != 0, (out, diagnostics)
        assert b"Password: \r\n" in out and b"Password: " not in diagnostics, (out, diagnostics)
        assert pw not in out and pw not in diagnostics
        assert b"test retry reached (attempts=2)" in diagnostics, diagnostics
        print("password prompt: redirected stderr, stdin " + ("redirected" if redirect_stdin else "terminal"))

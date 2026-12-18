#!/usr/bin/env python3
"""Exercise the macOS workflow gate without starting a build."""

import os
from pathlib import Path
import subprocess
import tempfile
import unittest


class MacOSGateTest(unittest.TestCase):
    def test_workflow_gate(self):
        script = Path(__file__).resolve().parents[1] / "woodie" / "macos.sh"
        with tempfile.TemporaryDirectory() as directory:
            stub_dir = Path(directory)
            gate = stub_dir / "python3"
            gate.write_text('#!/bin/sh\ntest "$*" = "ci/ci_need_suite.py github-ci" || exit 2\nexit "$GATE_STATUS"\n')
            gate.chmod(0o755)
            # Stop at the first host check and use its diagnostic to prove the
            # successful gate reached the build path.
            identity = stub_dir / "id"
            identity.write_text("#!/bin/sh\necho 0\n")
            identity.chmod(0o755)

            for status, expected, proceeds in ((0, 1, True), (78, 0, False), (42, 42, False)):
                with self.subTest(status=status):
                    env = dict(os.environ, PATH=f"{directory}{os.pathsep}{os.environ['PATH']}",
                               GATE_STATUS=str(status))
                    result = subprocess.run(["bash", str(script)], env=env, capture_output=True, text=True)
                    self.assertEqual(result.returncode, expected, result.stderr)
                    self.assertEqual("must run as an unprivileged user" in result.stderr, proceeds)


if __name__ == "__main__":
    unittest.main()

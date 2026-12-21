# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Exercise the actual pre-push hook against a disposable local Git remote."""

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
# Only replace the expensive build command. The hook, Git and source snapshots are real.
RUNNER = """
import os, sys
from pathlib import Path
def lint_python():
    return sys.executable

if __name__ == "__main__":
    marker = Path("marker").read_text()
    with open(os.environ["RECORD"], "a") as log:
        print(marker, sys.argv[1], file=log)
    sys.exit(1 if marker == "bad" else 0)
"""


class PushTests(unittest.TestCase):
    def git(self, *args, check=True):
        return subprocess.run(["git", *args], cwd=self.repo, env=self.env,
                              capture_output=True, text=True, check=check)

    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.repo = Path(scratch.name) / "source tree"
        self.repo.mkdir()
        self.log = self.repo.parent / "checks"
        self.env = dict(os.environ, GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=os.devnull,
                        GIT_ALLOW_PROTOCOL="file", PYTHONDONTWRITEBYTECODE="1", RECORD=str(self.log))
        self.git("init", "-q", "-b", "main")
        self.git("init", "-q", "--bare", "../remote")
        self.git("config", "user.name", "Nuski tests")
        self.git("config", "user.email", "tests@example.invalid")
        self.git("config", "core.hooksPath", ".githooks")
        for name in (".githooks/pre-push", "scripts/pre_push.py"):
            (self.repo / name).parent.mkdir()
            shutil.copy2(ROOT / name, self.repo / name)
        (self.repo / "scripts/quality.py").write_text(RUNNER, encoding="utf-8")
        self.commit("first")

    def commit(self, marker):
        (self.repo / "marker").write_text(marker, encoding="utf-8")
        self.git("add", ".")
        self.git("commit", "-qm", marker)

    def test_tag_and_branch_share_strongest_check(self):
        self.git("tag", "-a", "v1", "-m", "release")
        self.git("push", "../remote", "HEAD:refs/heads/feature", "refs/tags/v1")
        self.git("push", "../remote", ":refs/heads/feature")
        self.assertEqual(["first all"], self.log.read_text().splitlines())

    def test_every_tip_is_checked(self):
        self.git("branch", "feature")
        self.commit("second")
        self.git("push", "../remote", "feature", "main")
        native = "sanitize" if sys.platform == "linux" else "portable"
        self.assertCountEqual(["first quick", f"first {native}", "second all"],
                              self.log.read_text().splitlines())

    def test_failing_quick_check_stops_before_the_build(self):
        self.commit("bad")
        push = self.git("push", "../remote", "HEAD:refs/heads/feature", check=False)
        self.assertNotEqual(0, push.returncode)
        self.assertEqual(["bad quick"], self.log.read_text().splitlines())
        self.assertEqual("", self.git("ls-remote", "../remote").stdout)

    def test_dirty_checkout_cannot_hide_a_failing_tip(self):
        self.commit("bad")
        marker = self.repo / "marker"
        marker.write_text("staged", encoding="utf-8")
        self.git("add", "marker")
        marker.write_text("working", encoding="utf-8")
        status = self.git("status", "--porcelain").stdout
        push = self.git("push", "../remote", "main", check=False)
        self.assertNotEqual(0, push.returncode)
        self.assertEqual(["bad all"], self.log.read_text().splitlines())
        self.assertEqual("", self.git("ls-remote", "../remote").stdout)
        self.assertEqual(status, self.git("status", "--porcelain").stdout)
        self.assertEqual("staged", self.git("show", ":marker").stdout)
        self.assertEqual("working", marker.read_text())


if __name__ == "__main__":
    unittest.main()

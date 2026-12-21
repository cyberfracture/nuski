#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Validate the distinct source trees named on Git's pre-push input."""

from contextlib import contextmanager
import os
from pathlib import Path
import subprocess
import sys
import tempfile

import quality


def git(*args):
    return subprocess.check_output(["git", *args], text=True).strip()


def outgoing(lines):
    trees = {}
    for line in lines:
        _, oid, ref, _ = line.rsplit(maxsplit=3)
        if not oid.strip("0") or ref == "refs/heads/cla-signatures":
            continue
        if not ref.startswith(("refs/heads/", "refs/tags/")):
            continue
        tree = git("rev-parse", "--verify", f"{oid}^{{tree}}")
        release = ref == "refs/heads/main" or ref.startswith("refs/tags/v")
        trees[tree] = release or trees.get(tree, False)
    return trees


@contextmanager
def sources(tree):
    # Reuse incremental builds only when the checkout represents this tree.
    if git("rev-parse", "HEAD^{tree}") == tree and not git("status", "--porcelain", "--untracked-files=normal"):
        yield Path.cwd()
        return
    with tempfile.TemporaryDirectory(prefix="nuski-push-") as temp:
        root = Path(temp) / "src"
        env = dict(os.environ, GIT_INDEX_FILE=str(Path(temp) / "index"))
        subprocess.run(["git", "read-tree", tree], env=env, check=True)
        subprocess.run(["git", "checkout-index", "--all", f"--prefix={root.as_posix()}/"],
                       env=env, check=True)
        yield root


def verify(tree, release):
    native = "sanitize" if sys.platform == "linux" else "portable"
    profiles = ["all"] if release else ["quick", native]
    print(f"Checking outgoing Nuski tree {tree[:12]} with {', '.join(profiles)}", flush=True)
    env = dict(os.environ, NUSKI_LINT_PYTHON=quality.lint_python())
    for key in git("rev-parse", "--local-env-vars").splitlines():
        env.pop(key, None)
    with sources(tree) as root:
        for profile in profiles:
            subprocess.run([sys.executable, "scripts/quality.py", profile],
                           cwd=root, env=env, check=True)


def main():
    try:
        for tree, release in outgoing(sys.stdin).items():
            verify(tree, release)
    except (ValueError, OSError, subprocess.CalledProcessError) as exc:
        print(f"Push stopped by Nuski quality checks. {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())

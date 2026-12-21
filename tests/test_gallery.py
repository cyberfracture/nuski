# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Validate headless gallery results and a newly exported vector PDF."""

import json
from pathlib import Path
import subprocess
import sys
import tempfile


def run(*args):
    result = subprocess.run(args, stdout=subprocess.PIPE, timeout=270)
    print(result.stdout.decode("utf-8"), flush=True)
    result.check_returncode()
    return json.loads(result.stdout)


def check_matrix(report):
    # Eight concrete themes, four scales, three viewports and three UI states.
    total = report["total"]
    if total < 8 * 4 * 3 * 3 or report["passed"] != total or report["failed"] or report["failures"]:
        raise ValueError(f"Incomplete or failed gallery audit matrix {report}")


def check_pdf(report, pdf):
    if report["requested"] is not True or report["passed"] is not True or report["error"]:
        raise ValueError(f"Expected successful PDF export {report}")
    if report["bytes"] != len(pdf) or report["vectorCommands"] <= 0:
        raise ValueError(f"Unexpected vector PDF output ({len(pdf)} bytes) {report}")
    if not pdf.startswith(b"%PDF-") or not pdf.rstrip().endswith(b"%%EOF"):
        raise ValueError("Missing PDF header or trailer")


def check_apex(binary):
    with tempfile.TemporaryDirectory() as folder:
        output = Path(folder) / "apex showcase.pdf"
        report = run(binary, "--headless-audit", "--export-pdf", output)
        for key in ("passed", "settled", "dockRoundTrip", "storeWalPersistence", "i18nPlurals"):
            if report[key] is not True:
                raise ValueError(f"Apex check failed {key}")
        for name in ("activeAudit", "passiveAudit"):
            if report[name]["passed"] is not True or report[name]["violations"]:
                raise ValueError(f"Apex {name} failed")
        check_pdf(report["pdfExport"], output.read_bytes())


if __name__ == "__main__":
    if sys.argv[1] == "matrix":
        check_matrix(run(sys.argv[2], "--audit-matrix"))
    elif sys.argv[1] == "export":
        check_apex(sys.argv[2])
    else:
        raise SystemExit("Expected matrix or export and a gallery executable")

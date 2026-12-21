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
    # System plus eight named themes, four scales, three viewports and four tabs.
    total = report["total"]
    if total < 9 * 4 * 3 * 4 or report["passed"] != total or report["failed"] or report["failures"]:
        raise ValueError(f"Incomplete or failed gallery audit matrix {report}")


def button_steps():
    def click(target):
        return "input.click", {"id": target}, {}

    def snapshot(target, **fields):
        params = {"format": "json", "geometry": True, "maxDepth": 0, "rootId": target}
        return "tree.snapshot", params, {"semanticId": target, **fields}

    yield click("view/tabs/buttons")
    yield snapshot("buttons/save", **{"bounds.height": 34})
    yield "input.key", {"id": "buttons/size", "key": "Right"}, {}
    yield snapshot("buttons/save", **{"bounds.height": 30})
    yield click("buttons/pin")
    yield snapshot("buttons/pin", **{"states.checked": False})
    yield click("buttons/view")
    yield click("buttons/view/menu/grid")
    yield snapshot("buttons/result", name="Grid view selected.")
    yield click("buttons/export/primary")
    yield snapshot("buttons/result", name="Default export selected.")
    yield click("buttons/export/options")
    yield click("buttons/export/options/menu/pdf")
    yield snapshot("buttons/result", name="PDF export selected.")
    yield click("buttons/delete")
    yield snapshot("buttons/confirmation/cancel", **{"states.focused": True})
    yield "input.key", {"id": "buttons/confirmation/cancel", "key": "Return"}, {}
    yield snapshot("buttons/result", name="Draft kept.")
    yield snapshot("buttons/loading/preview", description="Loading")
    yield click("buttons/loading")
    yield click("buttons/loading/preview")
    yield snapshot("buttons/result", name="Sync now pressed.")
    yield click("buttons/enabled")
    yield click("buttons/enabled/preview")
    yield snapshot("buttons/result", name="Share pressed.")
    yield click("buttons/reset")
    yield snapshot("buttons/save", **{"bounds.height": 34})
    yield snapshot("buttons/pin", **{"states.checked": True})


def check_button_step(index, fields, reply):
    if reply.get("id") != index or "result" not in reply:
        raise ValueError(f"Button step {index} failed {reply}")
    if not fields:
        return
    node, = reply["result"]["nodes"]
    for path, expected in fields.items():
        actual = node
        for part in path.split("."):
            actual = actual[part]
        if actual != expected:
            raise ValueError(f"Button step {index} expected {path}={expected}, got {actual}")


def check_buttons(binary):
    steps = list(button_steps())
    messages = [dict(jsonrpc="2.0", id=i, method=method, params=params)
                for i, (method, params, _) in enumerate(steps)]
    payload = "".join(json.dumps(message) + "\n" for message in messages)
    result = subprocess.run([binary, "--agent-stdio"], input=payload, stdout=subprocess.PIPE,
                            encoding="utf-8", timeout=60, check=True)
    replies = result.stdout.splitlines()
    if len(replies) != len(steps):
        raise ValueError(f"Expected {len(steps)} button replies, got {len(replies)}")
    for index, (_, _, fields) in enumerate(steps):
        check_button_step(index, fields, json.loads(replies[index]))
    print(f"Passed {len(steps)} Gallery button steps")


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
        check_buttons(sys.argv[2])
        check_matrix(run(sys.argv[2], "--audit-matrix"))
    elif sys.argv[1] == "export":
        check_apex(sys.argv[2])
    else:
        raise SystemExit("Expected matrix or export and a gallery executable")

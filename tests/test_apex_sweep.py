# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Exercise every published theme at the Apex desktop breakpoints over NDJSON."""

import json
from pathlib import Path
import subprocess
import sys
import tempfile

SPEC = Path(__file__).resolve().parents[1] / "docs/nuski_api_spec.json"
WIDTHS = [960, 1024, 1280, 1600]
HEIGHTS = [640, 800]
SCALES = [1, 1.25, 1.5]
DIRECTIONS = ["ltr", "rtl"]
BATCH = len(WIDTHS) * len(SCALES) * len(DIRECTIONS)


def requests():
    themes = json.loads(SPEC.read_text(encoding="utf-8"))["enums"]["nuski::Theme"]["values"]
    if len(set(themes)) < 9:
        raise ValueError("Expected at least nine distinct Nuski themes")
    for height in HEIGHTS:
        for theme in themes:
            yield {"jsonrpc": "2.0", "method": "audit.sweep", "id": f"{theme}-{height}",
                   "params": {"widths": WIDTHS, "height": height, "scales": SCALES,
                              "directions": DIRECTIONS, "themes": [theme],
                              "maxConfigs": BATCH, "shrinkBreakingWidth": False}}


def check_reply(request, reply):
    name = request["id"]
    if reply.get("id") != name or "error" in reply:
        raise ValueError(f"{name} unexpected RPC reply {reply}")
    result = reply["result"]
    if result["truncated"] is not False or result["configsEvaluated"] != BATCH:
        raise ValueError(f"{name} incomplete sweep {result}")
    if result["passed"] is not True or result["failures"] != []:
        raise ValueError(f"{name} audit failed {result}")


def main(binary):
    cases = list(requests())
    payload = "".join(json.dumps(case) + "\n" for case in cases)
    with tempfile.TemporaryDirectory() as root:
        run = subprocess.run([binary, "--agent-stdio", "--artifact-root", root],
                             input=payload, stdout=subprocess.PIPE, encoding="utf-8",
                             timeout=480, check=True)
    replies = run.stdout.splitlines()
    if len(replies) != len(cases):
        raise ValueError(f"Expected {len(cases)} sweep replies, got {len(replies)}")
    for case, reply in zip(cases, replies):
        check_reply(case, json.loads(reply))
    print(f"Passed {len(cases) * BATCH} Apex configurations")


if __name__ == "__main__":
    main(sys.argv[1])

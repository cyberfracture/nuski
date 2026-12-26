#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only OR LicenseRef-Nuski-Commercial
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""End-to-end tests for scripts/nuski_mcp.py and the Apex agent bridge."""

import base64
import io
import json
import os
from pathlib import Path
import queue
import subprocess
import sys
import tempfile
import threading
import time
from types import SimpleNamespace
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import nuski_mcp

MCP_SCRIPT = ROOT / "scripts" / "nuski_mcp.py"
TOOL_NAMES = ["nuski_observe", "nuski_act", "nuski_audit", "nuski_frame", "nuski_session"]


def find_apex_binary():
    env = os.environ.get("NUSKI_APEX_BIN")
    if env:
        binary = Path(env)
        if not binary.is_file() or not os.access(binary, os.X_OK):
            raise FileNotFoundError(f"NUSKI_APEX_BIN is not executable: {binary}")
        return binary
    name = "nuski_gallery_apex.exe" if os.name == "nt" else "nuski_gallery_apex"
    for folder in ("quality/sanitize", "quality/portable", "quality/release", "sanitize", "release"):
        candidate = ROOT / "build" / folder / name
        if candidate.is_file() and os.access(candidate, os.X_OK):
            return candidate
    return None


class CountingPipe(io.RawIOBase):
    def __init__(self, data):
        self.source = io.BytesIO(data)
        self.reads = 0

    def readable(self):
        return True

    def readinto(self, buffer):
        self.reads += 1
        return self.source.readinto(buffer)


class TestProcessTransport(unittest.TestCase):
    def test_explicit_binary_cannot_fall_back_to_a_different_build(self):
        with tempfile.TemporaryDirectory() as scratch:
            root = Path(scratch)
            name = "nuski_gallery_apex.exe" if os.name == "nt" else "nuski_gallery_apex"
            built = root / "build/quality/portable" / name
            built.parent.mkdir(parents=True)
            built.touch(mode=0o755)
            with patch.object(sys.modules[__name__], "ROOT", root), patch.dict(os.environ, NUSKI_APEX_BIN=""):
                self.assertEqual(built, find_apex_binary())
                os.environ["NUSKI_APEX_BIN"] = str(root / "missing")
                with self.assertRaises(FileNotFoundError):
                    find_apex_binary()

    def test_mcp_reads_frame_replies_in_blocks(self):
        frame = b'{"image":"' + b"A" * 65536 + b'"}\n'
        follow_up = b'{"id":2}\n'
        pipe = CountingPipe(frame + follow_up)
        child = SimpleNamespace(stdout=pipe, stderr=io.BytesIO())
        endpoint = nuski_mcp.ProcessEndpoint(Path("mock"), [], None, 5)
        with patch.object(nuski_mcp.subprocess, "Popen", return_value=child):
            endpoint.start()
        self.assertEqual(frame, endpoint.replies.get(timeout=5))
        self.assertEqual(follow_up, endpoint.replies.get(timeout=5))
        self.assertIsNone(endpoint.replies.get(timeout=5))
        self.assertLess(pipe.reads, 32, "Frame replies must not issue a raw read for every byte")


class McpClient:
    def __init__(self, binary, binary_args=None, artifact_root=None, timeout=20.0, rpc_timeout=10):
        cmd = [sys.executable, str(MCP_SCRIPT), "--binary", str(binary), "--rpc-timeout", str(rpc_timeout)]
        for arg in binary_args or []:
            cmd.extend(["--binary-arg", str(arg)])
        if artifact_root:
            cmd.extend(["--artifact-root", str(artifact_root)])
        self.timeout = timeout
        self.next_id = 1
        self.replies = queue.Queue()
        self.stderr_lines = []
        self.process = subprocess.Popen(
            cmd,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            bufsize=1,
        )
        threading.Thread(target=self.read_stdout, daemon=True).start()
        threading.Thread(target=self.read_stderr, daemon=True).start()

    def read_stdout(self) -> None:
        for line in self.process.stdout:
            self.replies.put(line)
        self.replies.put(None)

    def read_stderr(self) -> None:
        for line in self.process.stderr:
            self.stderr_lines.append(line)

    def __enter__(self):
        return self

    def __exit__(self, *_args) -> None:
        self.close()

    def send(self, payload: dict) -> None:
        self.process.stdin.write(json.dumps(payload, separators=(",", ":")) + "\n")
        self.process.stdin.flush()

    def notify(self, method: str, params=None) -> None:
        self.send({"jsonrpc": "2.0", "method": method, "params": params or {}})

    def call(self, method: str, params=None, timeout=None) -> dict:
        request_id = self.next_id
        self.next_id += 1
        self.send({"jsonrpc": "2.0", "id": request_id, "method": method, "params": params or {}})
        return self.wait_reply(request_id, timeout or self.timeout)

    def wait_reply(self, request_id: int, timeout: float) -> dict:
        deadline = time.monotonic() + timeout
        while True:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise AssertionError(f"Timed out waiting for MCP reply {request_id}; stderr={self.stderr_text()}")
            try:
                line = self.replies.get(timeout=remaining)
            except queue.Empty as exc:
                raise AssertionError(f"Timed out waiting for MCP reply {request_id}") from exc
            if line is None:
                raise AssertionError(f"MCP server exited; stderr={self.stderr_text()}")
            payload = json.loads(line)
            if payload.get("id") == request_id:
                return payload

    def call_tool(self, name: str, arguments=None, timeout=None) -> dict:
        return self.call("tools/call", {"name": name, "arguments": arguments or {}}, timeout)

    def close(self) -> None:
        if self.process.poll() is None:
            self.stop_process()
        self.close_pipes()

    def stop_process(self) -> None:
        try:
            self.process.stdin.close()
        except (BrokenPipeError, OSError, ValueError):
            pass
        try:
            self.process.wait(timeout=5)
            return
        except subprocess.TimeoutExpired:
            pass
        self.process.terminate()
        try:
            self.process.wait(timeout=3)
            return
        except subprocess.TimeoutExpired:
            pass
        self.process.kill()
        self.process.wait(timeout=3)

    def close_pipes(self) -> None:
        for stream in (self.process.stdin, self.process.stdout, self.process.stderr):
            try:
                if stream:
                    stream.close()
            except (OSError, ValueError):
                pass

    def stderr_text(self) -> str:
        return "".join(self.stderr_lines)


def result_of(testcase: unittest.TestCase, response: dict):
    testcase.assertIn("result", response, json.dumps(response)[:2000])
    testcase.assertNotIn("error", response)
    return response["result"]


def tool_payload(testcase: unittest.TestCase, response: dict):
    result = result_of(testcase, response)
    testcase.assertFalse(result.get("isError", False), json.dumps(result)[:2000])
    texts = [item["text"] for item in result["content"] if item.get("type") == "text"]
    testcase.assertTrue(texts)
    return json.loads(texts[0])


def initialize_client(testcase: unittest.TestCase, client: McpClient) -> dict:
    response = client.call("initialize", {"protocolVersion": "2025-06-18"})
    result = result_of(testcase, response)
    client.notify("notifications/initialized")
    return result


def frame_parts(testcase: unittest.TestCase, response: dict):
    result = result_of(testcase, response)
    testcase.assertFalse(result.get("isError", False), json.dumps(result)[:2000])
    content = result["content"]
    images = [item for item in content if item.get("type") == "image"]
    texts = [item for item in content if item.get("type") == "text"]
    testcase.assertTrue(texts)
    return images, json.loads(texts[0]["text"]), texts[0]["text"]


class TestApexMcp(unittest.TestCase):
    # The bridge must allow the full responsive sweep to finish under
    # sanitizers. Each client operation still enforces its own deadline.
    SWEEP_TIMEOUT = 60

    @classmethod
    def setUpClass(cls) -> None:
        binary = find_apex_binary()
        if binary is None:
            raise unittest.SkipTest("nuski_gallery_apex is not built")
        cls.binary = binary
        cls.tmp = tempfile.TemporaryDirectory()
        cls.artifact_root = Path(cls.tmp.name) / "artifacts"
        cls.client = McpClient(binary, artifact_root=cls.artifact_root, rpc_timeout=cls.SWEEP_TIMEOUT)
        initialize = cls.client.call("initialize", {"protocolVersion": "2025-06-18"})
        if "error" in initialize or "serverInfo" not in initialize.get("result", {}):
            cls.client.close()
            raise RuntimeError(f"MCP initialize failed: {json.dumps(initialize)}")
        cls.client.notify("notifications/initialized")

    @classmethod
    def tearDownClass(cls) -> None:
        if hasattr(cls, "client"):
            cls.client.close()
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def test_01_protocol_tools_and_resources(self) -> None:
        tools = result_of(self, self.client.call("tools/list"))["tools"]
        self.assertEqual(TOOL_NAMES, [tool["name"] for tool in tools])
        resources = result_of(self, self.client.call("resources/list"))["resources"]
        templates = result_of(self, self.client.call("resources/templates/list"))["resourceTemplates"]
        self.assertEqual(3, len(resources))
        self.assertEqual(1, len(templates))
        self.assertEqual("nuski://api/{symbol}", templates[0]["uriTemplate"])
        act = next(tool for tool in tools if tool["name"] == "nuski_act")
        mods = act["inputSchema"]["properties"]["mods"]
        self.assertEqual({"type": "integer", "minimum": 0, "maximum": 15}, mods)

        docs = self.read_resource("nuski://docs/agents")
        api = self.read_resource("nuski://api/GridBox")
        tree = json.loads(self.read_resource("nuski://tree/snapshot"))
        self.assertIn("Nuski", docs)
        self.assertIn("GridBox", api)
        self.assertIn("snapshotRevision", tree)
        self.assertIn("format", tree)

    def read_resource(self, uri: str) -> str:
        result = result_of(self, self.client.call("resources/read", {"uri": uri}))
        contents = result["contents"]
        self.assertTrue(contents)
        return contents[0]["text"]

    def test_02_session_observe_act_diff_and_audit(self) -> None:
        status = tool_payload(self, self.client.call_tool("nuski_session", {"action": "status"}))
        self.assertTrue(status["running"])
        self.assertEqual(2, status["hello"]["protocolVersion"])
        logs = tool_payload(self, self.client.call_tool("nuski_session", {"action": "logs"}))
        self.assertIn("stderrTail", logs)
        self.assertEqual(64 * 1024, logs["limit"])

        snapshot = tool_payload(self, self.client.call_tool("nuski_observe", self.snapshot_args()))
        self.assert_note_rows_redacted(snapshot)
        before_revision = snapshot["snapshotRevision"]

        key = self.press_tab()
        self.assertTrue(key["applied"])
        self.assertEqual("key", key["action"])
        click = self.click_increment()
        self.assertTrue(click["applied"])
        self.assertIn("diff", click)
        diff = tool_payload(self, self.client.call_tool("nuski_observe", {
            "mode": "diff",
            "sinceRevision": before_revision,
            "actionableOnly": False,
        }))
        self.assertIn("nextRevision", diff)

        passive = tool_payload(self, self.client.call_tool("nuski_audit", {"mode": "passive"}))
        sweep = tool_payload(self, self.client.call_tool(
            "nuski_audit", self.sweep_args(), timeout=self.SWEEP_TIMEOUT))
        self.assertTrue(passive["passed"], json.dumps(passive)[:2000])
        self.assertTrue(sweep["passed"], json.dumps(sweep)[:2000])
        self.assertEqual(sweep["configsEvaluated"], 8)
        self.assertFalse(sweep["truncated"])

    @staticmethod
    def snapshot_args() -> dict:
        return {
            "mode": "snapshot",
            "format": "json",
            "actionableOnly": False,
            "maxBytes": 200000,
            "limit": 4096,
            "geometry": True,
        }

    def assert_note_rows_redacted(self, snapshot: dict) -> None:
        nodes = snapshot["nodes"]
        rows = [node for node in nodes if node.get("semanticId", "").startswith("store/note_row_")]
        self.assertTrue(rows, "Apex note rows missing from snapshot")
        for row in rows:
            self.assertTrue(row["sensitive"])
            self.assertEqual("[redacted]", row["name"])
        encoded = json.dumps(snapshot)
        self.assertNotIn("recursive splits + JSON round-trip", encoded)
        self.assertNotIn("12k M4/LTTB ChartView + PDF 1.4", encoded)

    def click_increment(self) -> dict:
        arguments = {
            "mode": "act",
            "target": {"semanticId": "i18n/inc"},
            "action": "click",
            "inputMode": "pointer",
            "includeDiff": True,
        }
        return tool_payload(self, self.client.call_tool("nuski_act", arguments, timeout=30))

    def press_tab(self) -> dict:
        arguments = {
            "mode": "act",
            "target": {"semanticId": "store/note_input"},
            "action": "key",
            "inputMode": "pointer",
            "key": "Tab",
            "mods": 0,
        }
        return tool_payload(self, self.client.call_tool("nuski_act", arguments, timeout=30))

    @staticmethod
    def sweep_args() -> dict:
        return {
            "mode": "sweep",
            "widths": [960, 1280],
            "scales": [1.0, 1.25],
            "themes": ["Daylight"],
            "directions": ["ltr", "rtl"],
            "height": 640,
            "maxConfigs": 8,
        }

    def test_03_frame_capture_checkpoints_and_diffs(self) -> None:
        capture_response = self.client.call_tool("nuski_frame", {"mode": "capture", "som": True}, timeout=30)
        images, metadata, raw_text = frame_parts(self, capture_response)
        self.assertTrue(images)
        self.assertEqual("image/png", images[0]["mimeType"])
        png = base64.b64decode(images[0]["data"], validate=True)
        self.assertTrue(png.startswith(b"\x89PNG"))
        self.assertLessEqual(len(metadata["marks"]), 24)
        self.assertNotIn("pngBase64", metadata)
        self.assertNotIn(images[0]["data"], raw_text)

        checkpoint = tool_payload(self, self.client.call_tool("nuski_frame", {"mode": "checkpoint"}, timeout=30))
        checkpoint_id = checkpoint["checkpointId"]
        diff = tool_payload(self, self.client.call_tool("nuski_frame", {
            "mode": "diff",
            "against": checkpoint_id,
        }, timeout=30))
        draw_diff = tool_payload(self, self.client.call_tool("nuski_frame", {
            "mode": "drawDiff",
            "against": checkpoint_id,
        }, timeout=30))
        self.assertTrue(diff["identical"])
        self.assertTrue(draw_diff["identical"])

    def test_04_trace_recording_and_replay(self) -> None:
        started = tool_payload(self, self.client.call_tool("nuski_session", {"action": "traceStart"}))
        self.assertTrue(started["recording"])
        perf = tool_payload(self, self.client.call_tool("nuski_observe", {"mode": "perf"}))
        self.assertIn("primCount", perf)
        stopped = tool_payload(self, self.client.call_tool("nuski_session", {"action": "traceStop"}))
        self.assertGreaterEqual(stopped["lineCount"], 1)
        self.assertIn("perf.counters", stopped["trace"])

        trace_path = Path(self.tmp.name) / "session.ndjson"
        trace_path.write_text(stopped["trace"], encoding="utf-8")
        replay_root = Path(self.tmp.name) / "replay-artifacts"
        completed = subprocess.run(
            [str(self.binary), "--replay-trace", str(trace_path), "--artifact-root", str(replay_root)],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            timeout=30,
            check=False,
        )
        self.assertEqual(0, completed.returncode, completed.stderr[-4000:])
        report = json.loads(completed.stdout)
        self.assertTrue(report["passed"], completed.stdout[-4000:])

    def test_05_empty_artifact_root_is_rejected(self) -> None:
        completed = subprocess.run(
            [str(self.binary), "--agent-stdio", "--artifact-root", ""],
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            timeout=15,
            check=False,
        )
        self.assertNotEqual(0, completed.returncode)
        self.assertIn("artifact root", completed.stderr.lower())
        self.assertIn("empty", completed.stderr.lower())


MOCK_CHILD = r'''
import json
import os
import sys

for line in sys.stdin:
    try:
        request = json.loads(line)
    except json.JSONDecodeError:
        continue
    method = request.get("method", "")
    if method == "tree.snapshot":
        sys.stderr.write("==99==ERROR: AddressSanitizer: heap-use-after-free in mock\n")
        sys.stderr.flush()
        os._exit(42)
    response = {
        "jsonrpc": "2.0",
        "id": request.get("id"),
        "result": {"ok": True, "method": method},
    }
    sys.stdout.write(json.dumps(response) + "\n")
    sys.stdout.flush()
'''


class TestCrashHarness(unittest.TestCase):
    def test_crash_capture_resource_and_restart(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            mock = Path(tmp) / "mock_child.py"
            mock.write_text(MOCK_CHILD, encoding="utf-8")
            with McpClient(sys.executable, binary_args=[mock]) as client:
                initialize_client(self, client)
                crashed = self.trigger_crash(client)
                self.assert_crash_payload(crashed)
                resource = json.loads(self.read_crash_resource(client))
                self.assertEqual(APP_CRASHED, resource["crash"]["code"])
                restarted = tool_payload(self, client.call_tool("nuski_session", {"action": "restart"}))
                self.assertTrue(restarted["restarted"])
                status = tool_payload(self, client.call_tool("nuski_session", {"action": "status"}))
                self.assertTrue(status["running"])
                self.assertTrue(status["hello"]["ok"])

    @staticmethod
    def trigger_crash(client: McpClient) -> dict:
        response = client.call_tool("nuski_observe", {"mode": "snapshot"})
        result = response.get("result", {})
        texts = [item["text"] for item in result.get("content", []) if item.get("type") == "text"]
        if not texts:
            raise AssertionError(f"Missing crash tool text: {json.dumps(response)}")
        return {"result": result, "payload": json.loads(texts[0])}

    def assert_crash_payload(self, crashed: dict) -> None:
        result = crashed["result"]
        payload = crashed["payload"]
        self.assertTrue(result.get("isError"), json.dumps(result))
        self.assertEqual(APP_CRASHED, payload["code"])
        self.assertEqual(42, payload["exitCode"])
        self.assertIn("AddressSanitizer", payload["stderrTail"])
        self.assertIn("heap-use-after-free", payload["stderrTail"])

    @staticmethod
    def read_crash_resource(client: McpClient) -> str:
        response = client.call("resources/read", {"uri": "nuski://session/last-crash"})
        if "error" in response:
            raise AssertionError(json.dumps(response))
        return response["result"]["contents"][0]["text"]


APP_CRASHED = "APP_CRASHED"

if __name__ == "__main__":
    unittest.main()

#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 Cyber System Technologies LLC
"""Pure-stdlib MCP stdio server for the Nuski agent bridge."""

import argparse
import copy
import io
import json
import os
from pathlib import Path
import queue
import socket
import subprocess
import sys
import threading
import time
import urllib.parse

try:
    import nuski_api
except ImportError:  # pragma: no cover - direct execution normally scripts/ first on sys.path
    try:
        from scripts import nuski_api
    except ImportError:
        nuski_api = None

ROOT = Path(__file__).resolve().parents[1]
RING_LIMIT = 64 * 1024
TRACE_STEP_LIMIT = 512
TRACE_BYTE_LIMIT = 2 * 1024 * 1024
ASAN_REQUIRED = "detect_leaks=1:symbolize=1:halt_on_error=1:color=never"
UBSAN_REQUIRED = "print_stacktrace=1:halt_on_error=1"
APP_CRASHED = "APP_CRASHED"
RPC_TIMEOUT = "RPC_TIMEOUT"
BRIDGE_ERROR = "BRIDGE_ERROR"
INVALID_TOOL_INPUT = "INVALID_TOOL_INPUT"
MCP_PROTOCOL_VERSION = "2025-06-18"


class McpError(Exception):
    def __init__(self, code: int, message: str, data=None):
        super().__init__(message)
        self.code = code
        self.message = message
        self.data = data


class ToolInputError(Exception):
    pass


class RpcTimeoutError(Exception):
    def __init__(self, timeout: float):
        super().__init__(f"RPC timed out after {timeout} seconds")
        self.payload = {"code": RPC_TIMEOUT, "timeoutSeconds": timeout}


class BridgeCrashed(Exception):
    def __init__(self, payload: dict):
        super().__init__(payload.get("code", APP_CRASHED))
        self.payload = payload


class BridgeRemoteError(Exception):
    def __init__(self, error):
        super().__init__(str(error))
        self.payload = {"code": BRIDGE_ERROR, "error": error}


class StderrRing:
    def __init__(self, limit: int = RING_LIMIT):
        self.limit = limit
        self.data = bytearray()
        self.lock = threading.Lock()

    def append(self, chunk: bytes) -> None:
        if not chunk:
            return
        with self.lock:
            self.data.extend(chunk)
            overflow = len(self.data) - self.limit
            if overflow > 0:
                del self.data[:overflow]

    def clear(self) -> None:
        with self.lock:
            self.data.clear()

    def text(self) -> str:
        with self.lock:
            data = bytes(self.data)
        return data.decode("utf-8", errors="replace")


def read_lines(stream, replies, closed=None) -> None:
    try:
        for line in stream:
            replies.put(line)
    except (OSError, ValueError):
        pass  # A reset or local shutdown has the same effect as EOF.
    finally:
        if closed is not None:
            closed.set()
        replies.put(None)


class LineRpcEndpoint:
    def __init__(self, timeout: float):
        self.timeout = timeout
        self.replies = queue.Queue()
        self.io_lock = threading.Lock()
        self.next_id = 1

    def rpc(self, method: str, params: dict):
        deadline = time.monotonic() + self.timeout
        if not self.io_lock.acquire(timeout=self.timeout):
            raise RpcTimeoutError(self.timeout)
        try:
            self.ensure_open()
            request = self.make_request(method, params or {})
            line = json.dumps(request, separators=(",", ":")) + "\n"
            self.write_line(line.encode("utf-8"), deadline)
            response = self.wait_reply(request["id"], deadline)
        finally:
            self.io_lock.release()
        return request, response

    def make_request(self, method: str, params: dict) -> dict:
        request = {"jsonrpc": "2.0", "id": self.next_id, "method": method, "params": params}
        self.next_id += 1
        return request

    def remaining(self, deadline: float) -> float:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise RpcTimeoutError(self.timeout)
        return remaining

    def write_all(self, write, data: bytes, deadline: float) -> None:
        # A blocking pipe write or socket send can stall even on the first byte.
        # Keep it off the RPC thread without changing the reader's blocking mode.
        done = queue.Queue()

        def send():
            pending = memoryview(data)
            try:
                while pending:
                    self.remaining(deadline)
                    count = write(pending)
                    if not count:
                        raise BrokenPipeError("transport closed during write")
                    pending = pending[count:]
            except Exception as error:
                done.put(error)
            else:
                done.put(None)

        self.remaining(deadline)
        threading.Thread(target=send, daemon=True).start()
        try:
            error = done.get(timeout=self.remaining(deadline))
        except queue.Empty as exc:
            raise RpcTimeoutError(self.timeout) from exc
        if error is not None:
            raise error

    def wait_reply(self, request_id, deadline: float):
        while True:
            try:
                item = self.replies.get(timeout=self.remaining(deadline))
            except queue.Empty as exc:
                raise RpcTimeoutError(self.timeout) from exc
            if item is None:
                self.raise_closed()
            response = parse_reply(item)
            if response is not None and response.get("id") == request_id:
                return response

    def ensure_open(self) -> None:
        raise NotImplementedError

    def write_line(self, data: bytes, deadline: float) -> None:
        raise NotImplementedError

    def raise_closed(self) -> None:
        raise NotImplementedError


def parse_reply(raw):
    try:
        value = json.loads(raw)
    except (TypeError, json.JSONDecodeError):
        return None
    return value if isinstance(value, dict) else None


def merge_option_string(existing: str, required: str) -> str:
    required_items = [item for item in required.split(":") if item]
    required_keys = {item.split("=", 1)[0] for item in required_items}
    retained = []
    for item in existing.split(":"):
        key = item.split("=", 1)[0]
        if item and key not in required_keys:
            retained.append(item)
    return ":".join(retained + required_items)


def sanitizer_env() -> dict:
    env = os.environ.copy()
    env["ASAN_OPTIONS"] = merge_option_string(env.get("ASAN_OPTIONS", ""), ASAN_REQUIRED)
    env["UBSAN_OPTIONS"] = merge_option_string(env.get("UBSAN_OPTIONS", ""), UBSAN_REQUIRED)
    return env


class ProcessEndpoint(LineRpcEndpoint):
    def __init__(self, binary: Path, binary_args: list[str], artifact_root, timeout: float):
        super().__init__(timeout)
        self.binary = binary
        self.binary_args = list(binary_args)
        self.artifact_root = artifact_root
        self.process = None
        self.stderr_ring = StderrRing()
        self.stderr_done = threading.Event()

    def command(self) -> list[str]:
        cmd = [str(self.binary), *self.binary_args]
        if "--agent-stdio" not in self.binary_args:
            cmd.append("--agent-stdio")
        if self.artifact_root:
            cmd.extend(["--artifact-root", str(self.artifact_root)])
        return cmd

    def start(self) -> None:
        self.replies = queue.Queue()
        self.stderr_ring = StderrRing()
        self.stderr_done = threading.Event()
        self.process = subprocess.Popen(
            self.command(),
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            env=sanitizer_env(),
            bufsize=0,
        )
        replies = self.replies
        ring = self.stderr_ring
        done = self.stderr_done
        threading.Thread(target=self.drain_stdout, args=(self.process.stdout, replies), daemon=True).start()
        threading.Thread(target=self.drain_stderr, args=(self.process.stderr, ring, done), daemon=True).start()

    @staticmethod
    def drain_stdout(stream, replies) -> None:
        # Keep writes and crash logs unbuffered. A frame reply can span several
        # megabytes, and iterating the raw pipe reads one byte at a time.
        with io.BufferedReader(stream) as lines:
            read_lines(lines, replies)

    @staticmethod
    def drain_stderr(stream, ring: StderrRing, done: threading.Event) -> None:
        try:
            while True:
                chunk = stream.read(4096)
                if not chunk:
                    break
                ring.append(chunk)
        finally:
            done.set()

    def ensure_open(self) -> None:
        if self.process is None:
            raise BridgeCrashed(self.crash_payload(None, "process not started"))
        code = self.process.poll()
        if code is not None:
            raise BridgeCrashed(self.crash_payload(code))

    def write_line(self, data: bytes, deadline: float) -> None:
        try:
            self.write_all(self.process.stdin.write, data, deadline)
        except RpcTimeoutError:
            # A partial NDJSON line cannot be reused by the next RPC.
            self.process.kill()
            raise
        except (OSError, ValueError) as exc:
            raise BridgeCrashed(self.crash_payload(self.exit_code(), str(exc))) from exc

    def exit_code(self):
        if self.process is None:
            return None
        code = self.process.poll()
        if code is not None:
            return code
        try:
            return self.process.wait(timeout=0.3)
        except subprocess.TimeoutExpired:
            return None

    def crash_payload(self, exit_code, detail: str | None = None) -> dict:
        self.stderr_done.wait(0.5)
        payload = {"code": APP_CRASHED, "exitCode": exit_code, "stderrTail": self.stderr_ring.text()}
        if detail:
            payload["transportError"] = detail
        return payload

    def raise_closed(self) -> None:
        raise BridgeCrashed(self.crash_payload(self.exit_code(), "stdout closed"))

    @staticmethod
    def close_stdin(process) -> None:
        try:
            if process.stdin:
                process.stdin.close()
        except (BrokenPipeError, OSError, ValueError):
            pass

    @staticmethod
    def terminate_process(process) -> None:
        if process.poll() is not None:
            return
        try:
            process.wait(timeout=0.7)
            return
        except subprocess.TimeoutExpired:
            pass
        process.terminate()
        try:
            process.wait(timeout=2.0)
            return
        except subprocess.TimeoutExpired:
            pass
        process.kill()
        process.wait(timeout=2.0)

    def stop(self) -> None:
        process = self.process
        if process is None:
            return
        self.close_stdin(process)
        self.terminate_process(process)
        self.process = None

    def restart(self) -> None:
        self.stop()
        self.start()

    def stderr_text(self) -> str:
        return self.stderr_ring.text()

    def status(self) -> dict:
        running = self.process is not None and self.process.poll() is None
        return {
            "transport": "binary",
            "running": running,
            "pid": self.process.pid if self.process else None,
            "exitCode": self.process.poll() if self.process else None,
            "artifactRootConfigured": bool(self.artifact_root),
        }


class SocketEndpoint(LineRpcEndpoint):
    def __init__(self, path: Path, timeout: float):
        super().__init__(timeout)
        self.path = path
        self.sock = None
        self.stream = None
        self.closed = threading.Event()

    def start(self) -> None:
        self.replies = queue.Queue()
        self.closed = threading.Event()
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.sock.connect(str(self.path))
        self.stream = self.sock.makefile("rb")
        args = (self.stream, self.replies, self.closed)
        threading.Thread(target=read_lines, args=args, daemon=True).start()

    def ensure_open(self) -> None:
        if self.sock is None or self.closed.is_set():
            self.raise_closed()

    def write_line(self, data: bytes, deadline: float) -> None:
        try:
            self.write_all(self.sock.send, data, deadline)
        except RpcTimeoutError:
            self.stop()
            raise
        except OSError as exc:
            self.closed.set()
            raise BridgeCrashed(self.crash_payload(str(exc))) from exc

    def crash_payload(self, detail: str) -> dict:
        return {"code": APP_CRASHED, "exitCode": None, "stderrTail": "", "transportError": detail}

    def raise_closed(self) -> None:
        self.closed.set()
        raise BridgeCrashed(self.crash_payload("socket closed"))

    def stop(self) -> None:
        self.closed.set()
        sock = self.sock
        stream = self.stream
        self.sock = None
        self.stream = None
        if sock is not None:
            try:
                sock.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
        if stream is not None:
            try:
                stream.close()
            except OSError:
                pass
        if sock is not None:
            sock.close()

    def stderr_text(self) -> str:
        return ""

    def status(self) -> dict:
        return {
            "transport": "socket",
            "running": self.sock is not None and not self.closed.is_set(),
            "pid": None,
            "exitCode": None,
            "artifactRootConfigured": False,
        }


def enum_schema(values: list[str], default: str | None = None) -> dict:
    schema = {"type": "string", "enum": values}
    if default is not None:
        schema["default"] = default
    return schema


def tool_definitions() -> list[dict]:
    boolean = {"type": "boolean"}
    integer = {"type": "integer"}
    string = {"type": "string"}
    observe_props = {
        "mode": enum_schema(["snapshot", "diff", "query", "node", "perf", "a11y"], "snapshot"),
        "actionableOnly": boolean,
        "sinceRevision": integer,
        "semanticId": string,
        "nodeId": {"type": ["string", "integer"]},
        "ref": string,
        "rootRef": string,
        "rootId": {"type": ["string", "integer"]},
        "maxDepth": integer,
        "limit": integer,
        "cursor": integer,
        "maxBytes": integer,
        "geometry": boolean,
        "format": enum_schema(["aria", "json"]),
    }
    act_props = {
        "mode": enum_schema(["act", "waitFor", "advanceClock", "configureView"], "act"),
        "target": {"type": "object", "description": "For waitFor, use semanticId, id, role, name, text or a selector object."},
        "selector": {"type": "object"},
        "state": enum_schema(["enabled", "disabled", "focusable", "focused", "checked",
                              "selected", "expanded", "pressed", "visible"]),
        "action": string,
        "inputMode": enum_schema(["pointer", "semantic"]),
        "text": string,
        "value": {"type": ["string", "number"]},
        "key": string,
        "mods": {"type": "integer", "minimum": 0, "maximum": 15},
        "deltaX": {"type": "number"},
        "deltaY": {"type": "number"},
        "expect": {"type": "object"},
        "scrollIntoView": boolean,
        "settle": boolean,
        "includeDiff": boolean,
        "ms": integer,
        "timeoutMs": integer,
        "width": integer,
        "height": integer,
        "scale": {"type": "number"},
        "theme": string,
        "direction": enum_schema(["ltr", "rtl"]),
        "reducedMotion": boolean,
    }
    audit_props = {
        "mode": enum_schema(["passive", "active", "sweep"], "passive"),
        "strictSemanticIds": boolean,
        "checkDuplicateSemanticIds": boolean,
        "minTargetSizePx": {"type": "number"},
        "widths": {"type": "array", "items": integer},
        "scales": {"type": "array", "items": {"type": "number"}},
        "themes": {"type": "array", "items": string},
        "directions": {"type": "array", "items": enum_schema(["ltr", "rtl"])},
        "height": integer,
        "shrinkBreakingWidth": boolean,
        "minShrinkWidth": integer,
        "maxConfigs": integer,
    }
    frame_props = {
        "mode": enum_schema(["capture", "checkpoint", "diff", "drawDiff"], "capture"),
        "path": string,
        "base64": boolean,
        "includeOverlays": boolean,
        "maskSensitive": boolean,
        "som": boolean,
        "auditOverlay": boolean,
        "maxMarks": integer,
        "crop": {"type": "object"},
        "name": string,
        "against": string,
        "from": string,
        "baselinePath": string,
        "diffPath": string,
        "tolerance": integer,
        "includeDiffImage": boolean,
        "settle": boolean,
    }
    session_props = {"action": enum_schema(["status", "restart", "logs", "traceStart", "traceStop"])}
    return [
        mcp_tool("nuski_observe", "Observe semantic tree, diffs, nodes, performance, or accessibility updates.", observe_props),
        mcp_tool("nuski_act", "Act on widgets, wait, advance virtual time, or configure the view.", act_props),
        mcp_tool("nuski_audit", "Run passive, active, or responsive-sweep audits.", audit_props),
        mcp_tool("nuski_frame", "Capture frames and checkpoint, pixel-diff, or draw-diff them.", frame_props),
        mcp_tool("nuski_session", "Inspect, restart, log, or trace the agent session.", session_props, ["action"]),
    ]


def mcp_tool(name: str, description: str, properties: dict, required: list[str] | None = None) -> dict:
    return {
        "name": name,
        "description": description,
        "inputSchema": {
            "type": "object",
            "properties": properties,
            "required": required or [],
            "additionalProperties": True,
        },
    }


def json_text(value) -> str:
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"))


def text_block(text: str) -> dict:
    return {"type": "text", "text": text}


def success_result(payload) -> dict:
    return {"content": [text_block(json_text(payload))]}


def error_result(payload) -> dict:
    return {"content": [text_block(json_text(payload))], "isError": True}


def strip_mode(args: dict) -> dict:
    return {key: value for key, value in args.items() if key != "mode"}


WAIT_FIELDS = {"semanticId", "id", "role", "name", "text"}


def wait_selector(target) -> dict:
    if not isinstance(target, dict) or not target or not WAIT_FIELDS.issuperset(target):
        raise ToolInputError("waitFor requires a nonempty semanticId, id, role, name or text selector")
    if {"id", "semanticId"}.issubset(target):
        raise ToolInputError("waitFor accepts only one of id and semanticId")
    for value in target.values():
        if not isinstance(value, str) or not value.strip():
            raise ToolInputError("waitFor selector fields must be nonempty strings")
    return target


def wait_params(params: dict) -> dict:
    options = {key: params.pop(key) for key in ("state", "timeoutMs") if key in params}
    if set(params) == {"target"}:
        params = params["target"]
    if isinstance(params, dict) and set(params) == {"selector"}:
        params = params["selector"]
    options["selector"] = wait_selector(params)
    return options


def clamped_int(value, low: int, high: int):
    try:
        number = int(value)
    except (TypeError, ValueError):
        return value
    return max(low, min(high, number))


def image_content_blocks(result) -> list[dict]:
    metadata = dict(result) if isinstance(result, dict) else {"result": result}
    blocks = []
    for key in ("pngBase64", "diffPngBase64"):
        data = metadata.pop(key, None)
        if isinstance(data, str):
            blocks.append({"type": "image", "mimeType": "image/png", "data": data})
    blocks.append(text_block(json_text(metadata)))
    return blocks


class NuskiMcpServer:
    def __init__(self, endpoint):
        self.endpoint = endpoint
        self.last_crash = None
        self.trace_active = False
        self.trace_lines = []
        self.trace_bytes = 0
        self.trace_truncated = False
        self.trace_lock = threading.Lock()
        self.spec_cache = None

    def serve(self) -> int:
        try:
            for line in sys.stdin:
                payload = self.handle_line(line)
                self.write_payload(payload)
        finally:
            self.endpoint.stop()
        return 0

    @staticmethod
    def write_payload(payload) -> None:
        if payload is None:
            return
        sys.stdout.write(json.dumps(payload, separators=(",", ":")) + "\n")
        sys.stdout.flush()

    def handle_line(self, line: str):
        if not line.strip():
            return None
        try:
            message = json.loads(line)
        except json.JSONDecodeError:
            return self.error_payload(None, -32700, "Parse error")
        if isinstance(message, list):
            return self.handle_batch(message)
        return self.handle_message(message)

    def handle_batch(self, batch: list):
        if not batch:
            return self.error_payload(None, -32600, "Invalid Request")
        replies = [self.handle_message(item) for item in batch]
        replies = [reply for reply in replies if reply is not None]
        return replies or None

    def handle_message(self, message):
        if not isinstance(message, dict):
            return self.error_payload(None, -32600, "Invalid Request")
        request_id = message.get("id")
        try:
            result = self.dispatch_message(message)
        except McpError as error:
            if "id" not in message:
                return None
            return self.error_payload(request_id, error.code, error.message, error.data)
        except Exception as error:  # Keep the MCP stdio loop alive on implementation defects.
            if "id" not in message:
                return None
            return self.error_payload(request_id, -32603, "Internal error", str(error))
        if "id" not in message:
            return None
        return {"jsonrpc": "2.0", "id": request_id, "result": result}

    @staticmethod
    def error_payload(request_id, code: int, message: str, data=None) -> dict:
        error = {"code": code, "message": message}
        if data is not None:
            error["data"] = data
        return {"jsonrpc": "2.0", "id": request_id, "error": error}

    def dispatch_message(self, message: dict):
        method = message.get("method")
        if not isinstance(method, str):
            raise McpError(-32600, "Invalid Request")
        params = message.get("params", {})
        if params is None:
            params = {}
        if not isinstance(params, dict):
            raise McpError(-32602, "Invalid params")
        handlers = {
            "initialize": self.initialize,
            "ping": self.ping,
            "tools/list": self.tools_list,
            "tools/call": self.tools_call,
            "resources/list": self.resources_list,
            "resources/templates/list": self.resource_templates_list,
            "resources/read": self.resources_read,
        }
        handler = handlers.get(method)
        if handler:
            return handler(params)
        if method.startswith("notifications/"):
            return {}
        raise McpError(-32601, "Method not found")

    @staticmethod
    def initialize(params: dict) -> dict:
        return {
            "protocolVersion": params.get("protocolVersion", MCP_PROTOCOL_VERSION),
            "capabilities": {
                "tools": {"listChanged": False},
                "resources": {"listChanged": False, "subscribe": False},
            },
            "serverInfo": {"name": "nuski-mcp", "version": "0.2.1"},
        }

    @staticmethod
    def ping(_params: dict) -> dict:
        return {}

    @staticmethod
    def tools_list(_params: dict) -> dict:
        return {"tools": copy.deepcopy(tool_definitions())}

    @staticmethod
    def resources_list(_params: dict) -> dict:
        return {
            "resources": [
                {"uri": "nuski://docs/agents", "name": "Nuski agent guide", "mimeType": "text/markdown"},
                {"uri": "nuski://tree/snapshot", "name": "Live actionable semantic tree", "mimeType": "application/json"},
                {"uri": "nuski://session/last-crash", "name": "Last child crash", "mimeType": "application/json"},
            ]
        }

    @staticmethod
    def resource_templates_list(_params: dict) -> dict:
        return {
            "resourceTemplates": [
                {
                    "uriTemplate": "nuski://api/{symbol}",
                    "name": "Nuski API symbol",
                    "mimeType": "text/plain",
                }
            ]
        }

    def tools_call(self, params: dict):
        name = params.get("name")
        arguments = params.get("arguments", {})
        if not isinstance(name, str) or not isinstance(arguments, dict):
            raise McpError(-32602, "Invalid params")
        return self.call_tool(name, arguments)

    def call_tool(self, name: str, args: dict) -> dict:
        handlers = {
            "nuski_observe": self.tool_observe,
            "nuski_act": self.tool_act,
            "nuski_audit": self.tool_audit,
            "nuski_frame": self.tool_frame,
            "nuski_session": self.tool_session,
        }
        handler = handlers.get(name)
        if handler is None:
            return error_result({"code": INVALID_TOOL_INPUT, "message": f"Unknown tool: {name}"})
        try:
            return handler(args)
        except BridgeCrashed as error:
            self.remember_crash(error.payload)
            return error_result(error.payload)
        except (RpcTimeoutError, BridgeRemoteError) as error:
            return error_result(error.payload)
        except (ToolInputError, ValueError, TypeError) as error:
            payload = {"code": INVALID_TOOL_INPUT, "message": str(error)}
            return error_result(payload)

    def remember_crash(self, payload: dict) -> None:
        if payload.get("code") == APP_CRASHED:
            self.last_crash = dict(payload)

    def bridge_call(self, method: str, params: dict):
        try:
            request, response = self.endpoint.rpc(method, params)
        except BridgeCrashed as error:
            self.remember_crash(error.payload)
            raise
        self.record_trace(request)
        if "error" in response:
            raise BridgeRemoteError(response["error"])
        if "result" not in response:
            raise BridgeRemoteError({"code": -32603, "message": "Malformed bridge response"})
        return response["result"]

    def record_trace(self, request: dict) -> None:
        with self.trace_lock:
            if not self.trace_active or self.trace_truncated:
                return
            line = json_text(request)
            size = len(line.encode("utf-8")) + 1  # Include the NDJSON newline.
            if len(self.trace_lines) >= TRACE_STEP_LIMIT or self.trace_bytes + size > TRACE_BYTE_LIMIT:
                self.trace_truncated = True
                return
            self.trace_lines.append(line)
            self.trace_bytes += size

    def tool_observe(self, args: dict) -> dict:
        methods = {
            "snapshot": "tree.snapshot",
            "diff": "tree.diff",
            "query": "tree.query",
            "node": "node.inspect",
            "perf": "perf.counters",
            "a11y": "a11y.pollUpdates",
        }
        mode = args.get("mode", "snapshot")
        method = methods.get(mode)
        if method is None:
            raise ToolInputError(f"Unknown observe mode: {mode}")
        params = strip_mode(args)
        if mode in ("snapshot", "diff"):
            params.setdefault("actionableOnly", True)
        return success_result(self.bridge_call(method, params))

    def tool_act(self, args: dict) -> dict:
        methods = {
            "act": "agent.act",
            "waitFor": "wait.for",
            "advanceClock": "clock.advance",
            "configureView": "view.configure",
        }
        mode = args.get("mode", "act")
        method = methods.get(mode)
        if method is None:
            raise ToolInputError(f"Unknown act mode: {mode}")
        params = strip_mode(args)
        if mode == "act" and "inputMode" in params:
            params["mode"] = params.pop("inputMode")
        if mode == "waitFor":
            params = wait_params(params)
        return success_result(self.bridge_call(method, params))

    def tool_audit(self, args: dict) -> dict:
        methods = {"passive": "audit.passive", "active": "audit.run", "sweep": "audit.sweep"}
        mode = args.get("mode", "passive")
        method = methods.get(mode)
        if method is None:
            raise ToolInputError(f"Unknown audit mode: {mode}")
        return success_result(self.bridge_call(method, strip_mode(args)))

    def tool_frame(self, args: dict) -> dict:
        methods = {
            "capture": "frame.capture",
            "checkpoint": "frame.checkpoint",
            "diff": "frame.diff",
            "drawDiff": "frame.drawDiff",
        }
        mode = args.get("mode", "capture")
        method = methods.get(mode)
        if method is None:
            raise ToolInputError(f"Unknown frame mode: {mode}")
        params = strip_mode(args)
        if mode == "capture":
            params.setdefault("base64", True)
        if "maxMarks" in params:
            params["maxMarks"] = clamped_int(params["maxMarks"], 1, 24)
        result = self.bridge_call(method, params)
        return {"content": image_content_blocks(result)}

    def tool_session(self, args: dict) -> dict:
        actions = {
            "status": self.session_status,
            "restart": self.session_restart,
            "logs": self.session_logs,
            "traceStart": self.session_trace_start,
            "traceStop": self.session_trace_stop,
        }
        action = args.get("action")
        handler = actions.get(action)
        if handler is None:
            raise ToolInputError(f"Unknown session action: {action}")
        return success_result(handler())

    def session_status(self) -> dict:
        status = {}
        try:
            status["hello"] = self.bridge_call("session.hello", {})
        except BridgeCrashed as error:
            self.remember_crash(error.payload)
            status["bridgeError"] = error.payload
        except (RpcTimeoutError, BridgeRemoteError) as error:
            status["bridgeError"] = error.payload
        status.update(self.endpoint.status())
        return status

    def session_restart(self) -> dict:
        if not isinstance(self.endpoint, ProcessEndpoint):
            raise ToolInputError("restart is only available in --binary mode")
        self.endpoint.restart()
        return {"restarted": True, "status": self.endpoint.status()}

    def session_logs(self) -> dict:
        text = self.endpoint.stderr_text()
        return {"stderrTail": text, "bytes": len(text.encode("utf-8")), "limit": RING_LIMIT}

    def session_trace_start(self) -> dict:
        with self.trace_lock:
            self.trace_active = True
            self.trace_lines = []
            self.trace_bytes = 0
            self.trace_truncated = False
        return {"recording": True, "lineCount": 0}

    def session_trace_stop(self) -> dict:
        with self.trace_lock:
            lines = self.trace_lines
            truncated = self.trace_truncated
            self.trace_lines = []
            self.trace_bytes = 0
            self.trace_truncated = False
            self.trace_active = False
        transcript = "".join(line + "\n" for line in lines)
        return {
            "recording": False,
            "lineCount": len(lines),
            "truncated": truncated,
            "lines": lines,
            "trace": transcript,
            "ndjson": transcript,
        }

    def resources_read(self, params: dict) -> dict:
        uri = params.get("uri")
        if not isinstance(uri, str):
            raise McpError(-32602, "Invalid params")
        text, mime = self.resource_text(uri)
        return {"contents": [{"uri": uri, "mimeType": mime, "text": text}]}

    def resource_text(self, uri: str) -> tuple[str, str]:
        if uri == "nuski://docs/agents":
            return (ROOT / "AGENTS.md").read_text(encoding="utf-8"), "text/markdown"
        if uri.startswith("nuski://api/"):
            symbol = urllib.parse.unquote(uri.removeprefix("nuski://api/"))
            return self.api_symbol_text(symbol), "text/plain"
        if uri == "nuski://tree/snapshot":
            result = self.bridge_call("tree.snapshot", {"actionableOnly": True})
            return json_text(result), "application/json"
        if uri == "nuski://session/last-crash":
            payload = {"crash": self.last_crash, "stderrTail": self.endpoint.stderr_text()}
            return json_text(payload), "application/json"
        raise McpError(-32602, "Unknown resource", {"uri": uri})

    def api_symbol_text(self, symbol: str) -> str:
        if not symbol:
            raise McpError(-32602, "Missing API symbol")
        if nuski_api is None:
            raise McpError(-32603, "API lookup module unavailable")
        if self.spec_cache is None:
            self.spec_cache = nuski_api.load_spec(ROOT / "docs" / "nuski_api_spec.json")
        code, output = nuski_api.handle_symbol(self.spec_cache, symbol, False, False)
        if code != 0:
            raise McpError(-32602, output)
        return nuski_api.truncate_bytes(output, nuski_api.DEFAULT_MAX_BYTES)


def positive_float(text: str) -> float:
    value = float(text)
    if value <= 0:
        raise argparse.ArgumentTypeError("value must be positive")
    return value


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__)
    transport = parser.add_mutually_exclusive_group(required=True)
    transport.add_argument("--binary", type=Path, help="nuski_gallery_apex executable")
    transport.add_argument("--socket", type=Path, help="Unix domain socket path")
    parser.add_argument("--binary-arg", action="append", default=[], help="Extra child executable argument")
    parser.add_argument("--artifact-root", type=Path, help="Confined artifact directory")
    parser.add_argument("--rpc-timeout", type=positive_float, default=15.0, help="Bridge RPC deadline in seconds")
    return parser


def make_endpoint(args):
    if args.socket:
        return SocketEndpoint(args.socket, args.rpc_timeout)
    return ProcessEndpoint(args.binary, args.binary_arg, args.artifact_root, args.rpc_timeout)


def main(argv=None) -> int:
    args = build_parser().parse_args(argv)
    try:
        endpoint = make_endpoint(args)
        endpoint.start()
    except (OSError, subprocess.SubprocessError) as error:
        print(f"Unable to start Nuski bridge transport: {error}", file=sys.stderr)
        return 2
    return NuskiMcpServer(endpoint).serve()


if __name__ == "__main__":
    raise SystemExit(main())

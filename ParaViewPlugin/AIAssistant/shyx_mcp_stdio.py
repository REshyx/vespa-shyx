#!/usr/bin/env python3
"""stdio MCP bridge to the SHYX server inside a running ParaView.

ParaView must already be open with External MCP enabled. This process speaks
MCP on stdin/stdout (Content-Length framing) and forwards each message with
one HTTP POST to http://127.0.0.1:<port>/mcp.

  python shyx_mcp_stdio.py
  python shyx_mcp_stdio.py --port 8765

SHYX_MCP_PORT overrides the default port (8765). SHYX_MCP_HOST overrides
127.0.0.1. Use 127.0.0.1, not a LAN address.
"""

from __future__ import annotations

import json
import os
import sys
import urllib.error
import urllib.request


def _port() -> int:
    if "--port" in sys.argv:
        idx = sys.argv.index("--port")
        if idx + 1 >= len(sys.argv):
            raise SystemExit("--port needs a number")
        return int(sys.argv[idx + 1])
    raw = os.environ.get("SHYX_MCP_PORT", "8765").strip()
    return int(raw or "8765")


def _endpoint() -> str:
    host = os.environ.get("SHYX_MCP_HOST", "127.0.0.1").strip() or "127.0.0.1"
    return f"http://{host}:{_port()}/mcp"


def _read_message():
    headers = {}
    while True:
        line = sys.stdin.buffer.readline()
        if not line:
            return None
        if line in (b"\r\n", b"\n"):
            break
        text = line.decode("utf-8", "replace")
        if ":" not in text:
            continue
        key, value = text.split(":", 1)
        headers[key.strip().lower()] = value.strip()
    length = int(headers.get("content-length", "0"))
    if length < 0:
        return None
    body = sys.stdin.buffer.read(length)
    if len(body) < length:
        return None
    return body


def _write_message(body) -> None:
    header = f"Content-Length: {len(body)}\r\n\r\n".encode("ascii")
    sys.stdout.buffer.write(header)
    sys.stdout.buffer.write(body)
    sys.stdout.buffer.flush()


def _request_id(body: bytes):
    try:
        msg = json.loads(body)
    except json.JSONDecodeError:
        return None
    if isinstance(msg, dict) and "id" in msg:
        return msg["id"]
    return None


def _error(body, message) -> bytes:
    payload = {
        "jsonrpc": "2.0",
        "id": _request_id(body),
        "error": {"code": -32000, "message": message},
    }
    return json.dumps(payload).encode("utf-8")


def _forward(body):
    req = urllib.request.Request(
        _endpoint(),
        data=body,
        method="POST",
        headers={
            "Content-Type": "application/json",
            "Accept": "application/json, text/event-stream",
            "MCP-Protocol-Version": "2025-06-18",
        },
    )
    try:
        with urllib.request.urlopen(req, timeout=3600) as resp:
            status = getattr(resp, "status", 200)
            payload = resp.read()
            if status == 202 or not payload:
                return None
            return payload
    except urllib.error.HTTPError as exc:
        detail = exc.read().decode("utf-8", "replace").strip()
        if detail.startswith("{"):
            return detail.encode("utf-8")
        return _error(body, detail or f"HTTP {exc.code}")
    except urllib.error.URLError as exc:
        return _error(
            body,
            "Cannot reach ParaView SHYX MCP at "
            f"{_endpoint()}. Open ParaView with External MCP enabled. ({exc.reason})",
        )


def main() -> int:
    while True:
        body = _read_message()
        if body is None:
            return 0
        reply = _forward(body)
        if reply:
            _write_message(reply)


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except BrokenPipeError:
        raise SystemExit(0)

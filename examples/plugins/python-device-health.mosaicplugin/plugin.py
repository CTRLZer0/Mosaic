#!/usr/bin/env python3
# Mosaic — reference Python Device Lab plugin.
# SPDX-License-Identifier: AGPL-3.0-only
#
# This is deliberately dependency-free. Compatibility Studio starts Python
# plugins with `python3 -I -u`, then sends exactly one big-endian length-prefixed
# JSON request and expects exactly one response frame.

from __future__ import annotations

import base64
import json
import struct
import sys
from typing import Any, BinaryIO

PROTOCOL_VERSION = 1
MAX_REQUEST_BYTES = 1024 * 1024
MAX_RESPONSE_BYTES = 8 * 1024 * 1024


def read_exact(stream: BinaryIO, size: int) -> bytes:
    chunks: list[bytes] = []
    remaining = size
    while remaining:
        chunk = stream.read(remaining)
        if not chunk:
            raise EOFError("unexpected end of Mosaic plugin request")
        chunks.append(chunk)
        remaining -= len(chunk)
    return b"".join(chunks)


def read_frame() -> dict[str, Any]:
    length = struct.unpack(">I", read_exact(sys.stdin.buffer, 4))[0]
    if length == 0 or length > MAX_REQUEST_BYTES:
        raise ValueError("request length exceeds Mosaic plugin limits")
    return json.loads(read_exact(sys.stdin.buffer, length).decode("utf-8"))


def write_frame(response: dict[str, Any]) -> None:
    payload = json.dumps(response, separators=(",", ":"), ensure_ascii=False).encode("utf-8")
    if not payload or len(payload) > MAX_RESPONSE_BYTES:
        raise ValueError("response length exceeds Mosaic plugin limits")
    sys.stdout.buffer.write(struct.pack(">I", len(payload)))
    sys.stdout.buffer.write(payload)
    sys.stdout.buffer.flush()


def response(request: dict[str, Any], *, ok: bool, message: str,
             error_code: str | None = None, payload: bytes = b"") -> dict[str, Any]:
    return {
        "protocolVersion": PROTOCOL_VERSION,
        "requestID": request.get("requestID", ""),
        "succeeded": ok,
        "errorCode": error_code,
        "message": message,
        "payload": base64.b64encode(payload).decode("ascii"),
    }


def execute_command(request: dict[str, Any]) -> dict[str, Any]:
    encoded_payload = request.get("payload")
    if not isinstance(encoded_payload, str):
        return response(request, ok=False, error_code="invalid-payload",
                        message="Mosaic did not provide a command payload.")

    invocation = json.loads(base64.b64decode(encoded_payload, validate=True).decode("utf-8"))
    if invocation.get("commandID") != "health-summary":
        return response(request, ok=False, error_code="unknown-command",
                        message="The example plugin received an unknown command.")

    grants = set(invocation.get("grantedCapabilities") or [])
    snapshot = invocation.get("deviceSnapshot") if "readDeviceSnapshot" in grants else None
    aot = invocation.get("aotInventory") if "readAOTInventory" in grants else None

    if snapshot is None:
        return response(
            request,
            ok=True,
            message="No verified Device Lab snapshot is available. Connect a device and run the command again.",
        )

    technical = snapshot.get("technical") or {}
    health = snapshot.get("health") or {}
    issue_count = len(health.get("issues") or [])
    unhealthy_aot = sum(1 for record in (aot or []) if record.get("state") != "ready")
    device_name = technical.get("deviceName") or "Mosaic device"
    score = health.get("score", "?")

    summary = (
        f"{device_name}: health {score}/100, {issue_count} active issue(s), "
        f"{unhealthy_aot} unhealthy AOT image(s)."
    )
    artifact = json.dumps(
        {
            "device": device_name,
            "healthScore": score,
            "issueCount": issue_count,
            "unhealthyAOT": unhealthy_aot,
            "grants": sorted(grants),
        },
        separators=(",", ":"),
    ).encode("utf-8")
    return response(request, ok=True, message=summary, payload=artifact)


def main() -> int:
    try:
        request = read_frame()
        if request.get("protocolVersion") != PROTOCOL_VERSION:
            write_frame(response(request, ok=False, error_code="unsupported-version",
                                 message="Unsupported Mosaic plugin protocol version."))
            return 0
        if request.get("method") != "command.execute":
            write_frame(response(request, ok=False, error_code="method-not-found",
                                 message="This example implements only command.execute."))
            return 0
        write_frame(execute_command(request))
        return 0
    except Exception as exc:  # diagnostics go to stderr, never the framed stdout channel.
        print(f"python-device-health: {exc}", file=sys.stderr, flush=True)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())

#!/usr/bin/env python3
# Mosaic — reference plugin protocol contract test.
# SPDX-License-Identifier: AGPL-3.0-only

from __future__ import annotations

import base64
import json
import pathlib
import struct
import subprocess
import sys
import uuid

MAX_FRAME = 8 * 1024 * 1024


def frame_json(value: dict) -> bytes:
    payload = json.dumps(value, separators=(",", ":")).encode("utf-8")
    return struct.pack(">I", len(payload)) + payload


def decode_frame(data: bytes) -> dict:
    assert len(data) >= 4, "plugin returned no framed response"
    length = struct.unpack(">I", data[:4])[0]
    assert 0 < length <= MAX_FRAME, "plugin returned an invalid response length"
    assert len(data) == length + 4, "plugin emitted bytes outside the response frame"
    return json.loads(data[4:].decode("utf-8"))


def invoke(plugin: pathlib.Path, invocation: dict) -> dict:
    request_id = str(uuid.uuid4()).upper()
    method_payload = json.dumps(invocation, separators=(",", ":")).encode("utf-8")
    request = {
        "protocolVersion": 1,
        "requestID": request_id,
        "method": "command.execute",
        "payload": base64.b64encode(method_payload).decode("ascii"),
    }
    process = subprocess.run(
        [sys.executable, "-I", "-u", str(plugin)],
        input=frame_json(request),
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        timeout=10,
        check=False,
    )
    assert process.returncode == 0, process.stderr.decode("utf-8", "replace")
    assert len(process.stderr) == 0, "reference plugin wrote diagnostics on a successful invocation"
    response = decode_frame(process.stdout)
    assert response["protocolVersion"] == 1
    assert response["requestID"].lower() == request_id.lower()
    assert response["succeeded"] is True
    return response


def main() -> int:
    root = pathlib.Path(__file__).resolve().parents[1]
    plugin = root / "examples/plugins/python-device-health.mosaicplugin/plugin.py"
    assert plugin.is_file(), f"missing reference plugin: {plugin}"

    without_device = invoke(
        plugin,
        {
            "commandID": "health-summary",
            "grantedCapabilities": ["readDeviceSnapshot", "readAOTInventory"],
            "deviceSnapshot": None,
            "aotInventory": None,
        },
    )
    assert "No verified Device Lab snapshot" in without_device.get("message", "")

    with_device = invoke(
        plugin,
        {
            "commandID": "health-summary",
            "grantedCapabilities": ["readDeviceSnapshot", "readAOTInventory"],
            "deviceSnapshot": {
                "technical": {"deviceName": "Contract iPad"},
                "health": {"score": 82, "issues": [{"code": "example"}]},
            },
            "aotInventory": [
                {"state": "ready"},
                {"state": "stale"},
            ],
        },
    )
    assert "Contract iPad: health 82/100" in with_device.get("message", "")
    decoded_payload = json.loads(base64.b64decode(with_device["payload"]).decode("utf-8"))
    assert decoded_payload["healthScore"] == 82
    assert decoded_payload["issueCount"] == 1
    assert decoded_payload["unhealthyAOT"] == 1
    assert decoded_payload["grants"] == ["readAOTInventory", "readDeviceSnapshot"]

    print("plugin reference contracts: ok")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

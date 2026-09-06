#!/usr/bin/env python3
"""Resolve a paired physical CoreDevice without repository-specific identifiers."""
from __future__ import annotations

import json
import os
from pathlib import Path
import subprocess
import tempfile

override = os.environ.get("MOSAIC_DEVICE", "").strip()
if override:
    print(override)
    raise SystemExit(0)

with tempfile.TemporaryDirectory(prefix="mosaic-devices-") as td:
    output = Path(td) / "devices.json"
    subprocess.run(
        ["xcrun", "devicectl", "list", "devices", "--json-output", str(output)],
        check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
    )
    devices = json.loads(output.read_text()).get("result", {}).get("devices", [])

def eligible(device: dict) -> bool:
    connection = device.get("connectionProperties", {})
    props = device.get("deviceProperties", {})
    hardware = device.get("hardwareProperties", {})
    return (connection.get("pairingState") == "paired"
            and props.get("developerModeStatus") == "enabled"
            and hardware.get("reality") == "physical"
            and bool(device.get("identifier")))

candidates = [device for device in devices if eligible(device)]
if not candidates:
    raise SystemExit("No paired physical CoreDevice with Developer Mode enabled was found")

candidates.sort(key=lambda device: (
    device.get("hardwareProperties", {}).get("deviceType") != "iPad",
    not device.get("deviceProperties", {}).get("ddiServicesAvailable", False),
    device.get("deviceProperties", {}).get("name", ""),
))
print(candidates[0]["identifier"])

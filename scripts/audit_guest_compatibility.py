#!/usr/bin/env python3
"""Compatibility wrapper for MosaicToolchain's dependency audit."""
from pathlib import Path
import os
import sys

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / "third_party/MosaicToolchain/scripts/audit_guest_compatibility.py"
os.execv(sys.executable, [sys.executable, str(TOOL), *sys.argv[1:]])

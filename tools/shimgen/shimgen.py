#!/usr/bin/env python3
"""Compatibility wrapper for MosaicToolchain shimgen."""
from pathlib import Path
import os
import sys

ROOT = Path(__file__).resolve().parents[2]
TOOL = ROOT / "third_party/MosaicToolchain/tools/shimgen/shimgen.py"
os.execv(sys.executable, [sys.executable, str(TOOL), *sys.argv[1:]])

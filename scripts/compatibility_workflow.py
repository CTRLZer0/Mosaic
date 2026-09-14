#!/usr/bin/env python3
"""Compatibility wrapper for MosaicToolchain's engine-first workflow."""
from pathlib import Path
import os
import sys

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / "third_party/MosaicToolchain/scripts/compatibility_workflow.py"
os.environ.setdefault("MOSAIC_ROOT", str(ROOT))
os.execv(sys.executable, [sys.executable, str(TOOL), *sys.argv[1:]])

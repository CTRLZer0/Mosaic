#!/usr/bin/env python3
"""Compatibility wrapper for MosaicToolchain's initialization corpus builder."""
from pathlib import Path
import os
import sys

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / "third_party/MosaicToolchain/scripts/build_initialization_corpus.py"
os.execv(sys.executable, [sys.executable, str(TOOL), *sys.argv[1:]])

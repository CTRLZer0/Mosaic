#!/usr/bin/env python3
"""Unit tests for the portable Mosaic differential trace comparator."""

from __future__ import annotations

import importlib.util
import json
import tempfile
import unittest
from pathlib import Path

MODULE_PATH = Path(__file__).with_name("difftest.py")
SPEC = importlib.util.spec_from_file_location("mosaic_difftest", MODULE_PATH)
assert SPEC is not None and SPEC.loader is not None
DIFFTEST = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(DIFFTEST)


class DifferentialHarnessTests(unittest.TestCase):
    def test_jsonl_trace_loading(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / "trace.jsonl"
            path.write_text(
                '{"kind":"launch","value":1}\n'
                '{"kind":"window","value":2}\n',
                encoding="utf-8",
            )
            self.assertEqual(
                DIFFTEST.load_trace(path),
                [
                    {"kind": "launch", "value": 1},
                    {"kind": "window", "value": 2},
                ],
            )

    def test_recursive_ignore_fields(self) -> None:
        scenario = {
            "name": "normalized",
            "comparison": {"ignoreFields": ["timestamp", "pid"]},
        }
        baseline = [{
            "kind": "scene",
            "timestamp": 1,
            "nested": {"pid": 100, "value": "same"},
        }]
        candidate = [{
            "kind": "scene",
            "timestamp": 999,
            "nested": {"pid": 200, "value": "same"},
        }]
        equivalent, detail = DIFFTEST.compare_traces(baseline, candidate, scenario)
        self.assertTrue(equivalent, detail)

    def test_mismatch_reports_structural_path(self) -> None:
        scenario = {"name": "mismatch"}
        baseline = [{"kind": "scene", "frame": {"width": 800}}]
        candidate = [{"kind": "scene", "frame": {"width": 801}}]
        equivalent, detail = DIFFTEST.compare_traces(baseline, candidate, scenario)
        self.assertFalse(equivalent)
        self.assertIn("$[0].frame.width", detail)

    def test_trace_document_events_wrapper(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / "trace.json"
            path.write_text(
                json.dumps({"events": [{"kind": "app-main"}]}),
                encoding="utf-8",
            )
            self.assertEqual(DIFFTEST.load_trace(path), [{"kind": "app-main"}])

    def test_scenario_requires_name(self) -> None:
        with self.assertRaises(DIFFTEST.DifferentialError):
            DIFFTEST.validate_scenario({"comparison": {}})


if __name__ == "__main__":
    unittest.main()

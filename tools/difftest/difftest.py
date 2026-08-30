#!/usr/bin/env python3
"""Differential testing harness: compare macOS host traces with Mosaic traces."""

from __future__ import annotations

import argparse
import copy
import json
import sys
from pathlib import Path
from typing import Any


class DifferentialError(RuntimeError):
    pass


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(prog="mosaic-difftest", description=__doc__)
    parser.add_argument("--scenario", required=True, type=Path,
                        help="scenario JSON under tests/differential")
    parser.add_argument("--baseline", type=Path,
                        help="recorded macOS trace (JSON document or JSONL)")
    parser.add_argument("--candidate", type=Path,
                        help="recorded Mosaic trace (JSON document or JSONL)")
    parser.add_argument("--write-normalized-baseline", type=Path,
                        help="optional normalized baseline output")
    parser.add_argument("--write-normalized-candidate", type=Path,
                        help="optional normalized candidate output")
    return parser.parse_args(argv)


def load_json(path: Path) -> Any:
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        raise DifferentialError(f"cannot read JSON {path}: {error}") from error


def load_trace(path: Path) -> list[Any]:
    try:
        text = path.read_text(encoding="utf-8")
    except OSError as error:
        raise DifferentialError(f"cannot read trace {path}: {error}") from error

    stripped = text.strip()
    if not stripped:
        return []

    try:
        document = json.loads(stripped)
    except json.JSONDecodeError:
        events: list[Any] = []
        for line_number, line in enumerate(text.splitlines(), start=1):
            if not line.strip():
                continue
            try:
                events.append(json.loads(line))
            except json.JSONDecodeError as error:
                raise DifferentialError(
                    f"invalid JSONL in {path}:{line_number}: {error}"
                ) from error
        return events

    if isinstance(document, list):
        return document
    if isinstance(document, dict) and isinstance(document.get("events"), list):
        return document["events"]
    if isinstance(document, dict):
        return [document]
    raise DifferentialError(f"trace {path} must be an object, array or JSONL stream")


def comparison_config(scenario: dict[str, Any]) -> dict[str, Any]:
    config = scenario.get("comparison", {})
    if config is None:
        return {}
    if not isinstance(config, dict):
        raise DifferentialError("scenario comparison must be an object")
    return config


def ignored_fields(config: dict[str, Any]) -> set[str]:
    raw = config.get("ignoreFields", [])
    if not isinstance(raw, list) or not all(isinstance(value, str) for value in raw):
        raise DifferentialError("comparison.ignoreFields must be an array of strings")
    return set(raw)


def normalize_value(value: Any, ignored: set[str]) -> Any:
    if isinstance(value, dict):
        return {
            key: normalize_value(child, ignored)
            for key, child in sorted(value.items())
            if key not in ignored
        }
    if isinstance(value, list):
        return [normalize_value(child, ignored) for child in value]
    return value


def normalize_trace(trace: list[Any], scenario: dict[str, Any]) -> list[Any]:
    config = comparison_config(scenario)
    ignored = ignored_fields(config)
    normalized = [normalize_value(copy.deepcopy(event), ignored) for event in trace]

    if config.get("sortEvents", False):
        normalized.sort(key=lambda event: json.dumps(event, sort_keys=True, separators=(",", ":")))
    return normalized


def first_difference(left: Any, right: Any, path: str = "$") -> str | None:
    if type(left) is not type(right):
        return f"{path}: type {type(left).__name__} != {type(right).__name__}"
    if isinstance(left, dict):
        left_keys = set(left)
        right_keys = set(right)
        if left_keys != right_keys:
            missing = sorted(left_keys - right_keys)
            extra = sorted(right_keys - left_keys)
            return f"{path}: keys differ missing={missing} extra={extra}"
        for key in sorted(left):
            difference = first_difference(left[key], right[key], f"{path}.{key}")
            if difference is not None:
                return difference
        return None
    if isinstance(left, list):
        if len(left) != len(right):
            return f"{path}: length {len(left)} != {len(right)}"
        for index, (left_item, right_item) in enumerate(zip(left, right)):
            difference = first_difference(left_item, right_item, f"{path}[{index}]")
            if difference is not None:
                return difference
        return None
    if left != right:
        return f"{path}: {left!r} != {right!r}"
    return None


def compare_traces(
    baseline: list[Any],
    candidate: list[Any],
    scenario: dict[str, Any],
) -> tuple[bool, str]:
    normalized_baseline = normalize_trace(baseline, scenario)
    normalized_candidate = normalize_trace(candidate, scenario)
    difference = first_difference(normalized_baseline, normalized_candidate)
    return difference is None, difference or "equivalent"


def write_trace(path: Path | None, trace: list[Any]) -> None:
    if path is None:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps({"events": trace}, indent=2, sort_keys=True) + "\n",
                    encoding="utf-8")


def validate_scenario(document: Any) -> dict[str, Any]:
    if not isinstance(document, dict):
        raise DifferentialError("scenario root must be an object")
    if not isinstance(document.get("name"), str) or not document["name"]:
        raise DifferentialError("scenario requires a non-empty name")
    comparison_config(document)
    ignored_fields(comparison_config(document))
    return document


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    try:
        scenario = validate_scenario(load_json(args.scenario))
        if (args.baseline is None) != (args.candidate is None):
            raise DifferentialError("--baseline and --candidate must be provided together")

        if args.baseline is None:
            print(f"scenario valid: {scenario['name']}")
            return 0

        baseline = load_trace(args.baseline)
        candidate = load_trace(args.candidate)
        normalized_baseline = normalize_trace(baseline, scenario)
        normalized_candidate = normalize_trace(candidate, scenario)
        write_trace(args.write_normalized_baseline, normalized_baseline)
        write_trace(args.write_normalized_candidate, normalized_candidate)

        equivalent, detail = compare_traces(baseline, candidate, scenario)
        if not equivalent:
            print(f"differential mismatch: {scenario['name']}: {detail}", file=sys.stderr)
            return 1

        print(
            f"differential match: {scenario['name']} "
            f"({len(normalized_baseline)} normalized events)"
        )
        return 0
    except DifferentialError as error:
        print(f"mosaic-difftest: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())

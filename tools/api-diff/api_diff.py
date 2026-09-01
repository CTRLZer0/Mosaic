#!/usr/bin/env python3
"""API-diff automation: compare macOS and iOS SDK interfaces.

Produces a machine-readable diff consumed by shimgen and the compatibility
database. This scaffold only implements the CLI surface.
"""

from __future__ import annotations

import argparse
import json
import sys


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(prog="mosaic-api-diff", description=__doc__)
    parser.add_argument("--macos-sdk", required=True, help="path to the macOS SDK dump")
    parser.add_argument("--ios-sdk", required=True, help="path to the iOS SDK dump")
    parser.add_argument(
        "--output",
        default="-",
        help="diff output file (default: stdout, JSON format)",
    )
    return parser.parse_args(argv)


def build_diff(macos_sdk: str, ios_sdk: str) -> dict:
    return {
        "schema": "mosaic.api-diff/1",
        "macos_sdk": macos_sdk,
        "ios_sdk": ios_sdk,
        "missing_on_ios": [],
        "signature_mismatches": [],
        "forwardable": [],
    }


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    diff = build_diff(args.macos_sdk, args.ios_sdk)
    payload = json.dumps(diff, indent=2)
    if args.output == "-":
        print(payload)
    else:
        with open(args.output, "w", encoding="utf-8") as handle:
            handle.write(payload + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())

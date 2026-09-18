#!/usr/bin/env python3
"""Import selected LiveExec32 iOS 10 Objective-C signatures into Mosaic ABI v1."""

from __future__ import annotations

import argparse
import json
import pathlib
import plistlib
import sys
from dataclasses import dataclass

HEADER = "MOSAIC-OBJC-ABI\t1"
MAX_RECORDS = 16_384
MAX_BYTES = 4 * 1024 * 1024
OBJC_PREFIXES = ("_OBJC_CLASS_$_", "_OBJC_METACLASS_$_")


@dataclass(frozen=True, order=True)
class Record:
    class_method: bool
    class_name: str
    selector: str
    encoding: str

def escape(value: str) -> str:
    return (value.replace("\\", "\\\\")
            .replace("\t", "\\t")
            .replace("\n", "\\n")
            .replace("\r", "\\r"))


def unescape(value: str) -> str:
    output: list[str] = []
    index = 0
    escapes = {"\\": "\\", "t": "\t", "n": "\n", "r": "\r"}
    while index < len(value):
        if value[index] != "\\":
            output.append(value[index])
            index += 1
            continue
        index += 1
        if index >= len(value) or value[index] not in escapes:
            raise ValueError("invalid escape in Mosaic ABI catalog")
        output.append(escapes[value[index]])
        index += 1
    return "".join(output)


def audit_classes(root: object) -> set[str]:
    result: set[str] = set()
    def visit(value: object) -> None:
        if isinstance(value, dict):
            for item in value.values():
                visit(item)
        elif isinstance(value, list):
            for item in value:
                visit(item)
        elif isinstance(value, str):
            for prefix in OBJC_PREFIXES:
                if value.startswith(prefix) and len(value) > len(prefix):
                    result.add(value[len(prefix):])
                    break
    visit(root)
    return result

def load_signatures(path: pathlib.Path) -> dict[str, object]:
    if path.stat().st_size > 8 * 1024 * 1024:
        raise ValueError("LiveExec32 signature plist exceeds safety limit")
    value = plistlib.loads(path.read_bytes())
    if not isinstance(value, dict):
        raise ValueError("LiveExec32 signature plist root is not a dictionary")
    return value


def collect(signatures: dict[str, object], frameworks: set[str],
            classes: set[str]) -> list[Record]:
    selected: dict[tuple[bool, str, str], Record] = {}
    matched: set[str] = set()
    for framework_name in sorted(signatures):
        if frameworks and framework_name not in frameworks:
            continue
        framework = signatures[framework_name]
        if not isinstance(framework, dict):
            continue
        for class_name in sorted(framework):
            if classes and class_name not in classes:
                continue

            class_value = framework[class_name]
            if not isinstance(class_value, dict):
                continue
            matched.add(class_name)
            for marker, class_method in (("-", False), ("+", True)):
                methods = class_value.get(marker, {})
                if not isinstance(methods, dict):
                    continue
                for selector, encoding in methods.items():
                    if not isinstance(selector, str) or not isinstance(encoding, str):
                        continue
                    record = Record(class_method, class_name, selector, encoding)
                    key = (class_method, class_name, selector)
                    previous = selected.get(key)
                    if previous is not None and previous.encoding != encoding:
                        raise ValueError(
                            f"conflicting encoding for {class_name} {selector}")
                    selected[key] = record
    missing = classes - matched if classes else set()
    if missing:
        preview = ", ".join(sorted(missing)[:16])
        print(f"warning: {len(missing)} requested classes are absent: {preview}",
              file=sys.stderr)

    records = sorted(selected.values())
    if len(records) > MAX_RECORDS:
        raise ValueError(
            f"selected ABI set has {len(records)} records; limit is {MAX_RECORDS}")
    return records


def encode(records: list[Record]) -> str:
    lines = [HEADER]
    for record in records:
        lines.append("\t".join((
            "C" if record.class_method else "I",
            escape(record.class_name),
            escape(record.selector),
            escape(record.encoding),
        )))
    text = "\n".join(lines) + "\n"
    size = len(text.encode("utf-8"))
    if size > MAX_BYTES:
        raise ValueError(f"selected ABI set is {size} bytes; limit is {MAX_BYTES}")
    return text


def read_primary(path: pathlib.Path) -> list[Record]:
    text = path.read_text(encoding="utf-8")
    if len(text.encode("utf-8")) > MAX_BYTES:
        raise ValueError("primary ABI catalog exceeds byte safety limit")
    lines = text.splitlines()
    if not lines or lines[0] != HEADER:
        raise ValueError("primary ABI catalog has unsupported header")
    records: list[Record] = []
    for line in lines[1:]:
        fields = line.split("\t")
        if len(fields) != 4 or fields[0] not in ("C", "I"):
            raise ValueError("primary ABI catalog contains invalid record")
        records.append(Record(
            fields[0] == "C", unescape(fields[1]),
            unescape(fields[2]), unescape(fields[3])))
    return records


def main() -> int:

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--snapshot", type=pathlib.Path,
        default=pathlib.Path("third_party/liveexec32-compat/generated.plist"))
    parser.add_argument("--audit", type=pathlib.Path)
    parser.add_argument(
        "--primary", type=pathlib.Path,
        help="existing Mosaic ABI catalog; LiveExec32 is added only for missing entries")
    parser.add_argument("--framework", action="append", default=[])
    parser.add_argument("--class", dest="classes", action="append", default=[])
    parser.add_argument("-o", "--output", type=pathlib.Path, required=True)
    args = parser.parse_args()

    selected_classes = set(args.classes)
    if args.audit is not None:
        if args.audit.stat().st_size > 64 * 1024 * 1024:
            raise ValueError("audit JSON exceeds safety limit")
        selected_classes.update(
            audit_classes(json.loads(args.audit.read_text(encoding="utf-8"))))
    frameworks = set(args.framework)
    if not frameworks and not selected_classes:
        raise ValueError(
            "refusing complete import; provide --audit, --framework, or --class")

    signatures = load_signatures(args.snapshot)
    unknown = frameworks - set(signatures)
    if unknown:
        raise ValueError("unknown framework(s): " + ", ".join(sorted(unknown)))

    fallback_records = collect(signatures, frameworks, selected_classes)
    conflicts: list[tuple[Record, Record]] = []
    added = 0
    if args.primary is not None:
        primary_records = read_primary(args.primary)
        merged = {
            (record.class_method, record.class_name, record.selector): record
            for record in primary_records
        }
        for record in fallback_records:
            key = (record.class_method, record.class_name, record.selector)
            previous = merged.get(key)
            if previous is None:
                merged[key] = record
                added += 1
            elif previous.encoding != record.encoding:
                conflicts.append((previous, record))
        records = sorted(merged.values())
    else:
        records = fallback_records
        added = len(records)

    output = encode(records)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(output, encoding="utf-8")
    print(json.dumps({
        "snapshot": str(args.snapshot),
        "output": str(args.output),
        "frameworks": sorted(frameworks),
        "requestedClassCount": len(selected_classes),
        "fallbackRecordCount": len(fallback_records),
        "addedFallbackCount": added,
        "conflictCount": len(conflicts),
        "recordCount": len(records),
        "byteCount": len(output.encode("utf-8")),
    }, sort_keys=True))
    for primary, fallback in conflicts[:32]:
        print(
            f"conflict: {'+' if primary.class_method else '-'}"
            f"[{primary.class_name} {primary.selector}] primary={primary.encoding!r} "
            f"liveexec32={fallback.encoding!r}",
            file=sys.stderr,
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

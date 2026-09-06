#!/usr/bin/env python3
"""Fail when presentation code bypasses Mosaic JSON localization.

This audit intentionally targets presentation sinks rather than every string
literal. Protocol tokens, log text, file names, bundle identifiers and other
machine-facing values are not translation content.
"""
from __future__ import annotations

import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SOURCE_ROOTS = [ROOT / "apps/mobile-host", ROOT / "ios/Mosaic"]
SUFFIXES = {".m", ".mm", ".h", ".swift"}
ALLOWLIST = json.loads((ROOT / "locales/nonlocalized.json").read_text(encoding="utf-8"))["exact"]

OBJC_LITERAL = re.compile(r'@"((?:\\.|[^"\\])*)"')
SWIFT_LITERAL = re.compile(r'"((?:\\.|[^"\\])*)"')
HAS_WORD = re.compile(r"[A-Za-zÀ-ÿ]")
FORMAT_TOKEN = re.compile(
    r"%(?:\d+\$)?[-+ #0']*(?:\d+|\*)?(?:\.\d+|\.\*)?"
    r"(?:hh|h|ll|l|q|j|z|t|L)?(?:@|[diuoxXfFeEgGaAcCsSp])"
)
MACHINE_LITERAL = {
    "title", "subtitle", "detail", "summary", "value", "text", "id", "icon",
    "route", "color", "name", "seller", "apps", "appName", "titleKey", "filter",
    "message", "duration", "runtimeLog", "logTruncated", "succeeded", "eventID",
    "kind", "detectedAt", "severity", "breadcrumbs", "free", "gratis", "safari",
    "memory-pressure", "uncaught-exception",
}

OBJC_PRESENTATION_CONTEXTS = (
    re.compile(r"\.(?:title|text|placeholder|accessibilityLabel)\s*="),
    re.compile(r"\b(?:title|subtitle|message|accessibility|label):"),
    re.compile(r"\b(?:actionWithTitle|alertControllerWithTitle|initWithTitle|menuWithTitle|setTitle):"),
    re.compile(r"\b(?:profileButtonWithTitle|compactActionButtonWithTitle)\b"),
    re.compile(r"@\"(?:title|subtitle|detail|summary|value)\"\s*:"),
    re.compile(r"NSLocalizedDescriptionKey\s*:"),
)
SWIFT_PRESENTATION_CONTEXTS = (
    re.compile(r"\b(?:Text|Button|Label|TextField|SecureField|Section)\s*\("),
    re.compile(r"\.(?:navigationTitle|alert|confirmationDialog|accessibilityLabel)\s*\("),
)

LOCALIZED_FRAGMENTS = (
    "MOSAICL(", "MOSAICLF(", "MOSAICLocalizedPluralString(", "L(\"", "LF(\"",
)
TECHNICAL_FRAGMENTS = (
    "systemImageNamed", "imageNamed", "reuseIdentifier", "NSSelectorFromString",
    "recordBreadcrumb:", "recordAutomationFailure:", "NSLog(",
)


def is_candidate(value: str) -> bool:
    if value in ALLOWLIST or value in MACHINE_LITERAL:
        return False
    # Ignore pure formatting/separator literals such as "%d%%" or "%@\n%@".
    semantic = FORMAT_TOKEN.sub("", value)
    semantic = re.sub(r"\\[nrt]", "", semantic)
    if not HAS_WORD.search(semantic):
        return False
    return True


def source_files():
    for base in SOURCE_ROOTS:
        if not base.exists():
            continue
        for path in base.rglob("*"):
            if path.suffix in SUFFIXES and path.is_file():
                yield path


def findings():
    for path in source_files():
        if path.name.startswith("MosaicLocalization"):
            continue
        rel = path.relative_to(ROOT)
        lines = path.read_text(encoding="utf-8", errors="ignore").splitlines()
        for number, line in enumerate(lines, 1):
            if any(fragment in line for fragment in TECHNICAL_FRAGMENTS):
                continue
            if path.suffix == ".swift":
                if any(fragment in line for fragment in ("L(\"", "LF(\"")):
                    continue
                if not any(pattern.search(line) for pattern in SWIFT_PRESENTATION_CONTEXTS):
                    continue
                literals = SWIFT_LITERAL.findall(line)
            else:
                # A localized call can coexist with machine literals (SF Symbols,
                # identifiers) on the same line. Only raw human text outside the
                # key argument should be considered below.
                if not any(pattern.search(line) for pattern in OBJC_PRESENTATION_CONTEXTS):
                    continue
                literals = OBJC_LITERAL.findall(line)
            for value in literals:
                if not is_candidate(value):
                    continue
                # Stable localization keys are not display text.
                if re.fullmatch(r"[a-z0-9_]+(?:\.[a-z0-9_]+)+", value):
                    continue
                # Lines already routed through localization frequently contain
                # unrelated machine strings (icons/actions). Human-looking raw
                # text is still caught when it is itself the presentation value.
                if any(fragment in line for fragment in LOCALIZED_FRAGMENTS):
                    raw_marker = f'@"{value}"' if path.suffix != ".swift" else f'"{value}"'
                    prefix = line.split(raw_marker, 1)[0]
                    if any(fragment in prefix for fragment in LOCALIZED_FRAGMENTS):
                        continue
                yield rel, number, value


def main() -> int:
    rows = list(findings())
    for rel, number, text in rows:
        print(f"{rel}:{number}: {text}")
    print(f"hard-coded UI candidates: {len(rows)}")
    return 1 if rows else 0


if __name__ == "__main__":
    raise SystemExit(main())

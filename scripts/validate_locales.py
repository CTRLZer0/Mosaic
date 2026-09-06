#!/usr/bin/env python3
"""Validate Mosaic JSON localization catalogs and source references."""
from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
LOCALES = ROOT / "locales"
PLURAL_KEYS = {"zero", "one", "two", "few", "many", "other"}
KEY_RE = re.compile(r"^[a-z0-9_]+(?:\.[a-z0-9_]+)+$")
FORMAT_RE = re.compile(
    r"%(?:\d+\$)?[-+ #0']*(?:\d+|\*)?(?:\.\d+|\.\*)?"
    r"(?:hh|h|ll|l|q|j|z|t|L)?(?:@|[diuoxXfFeEgGaAcCsSp])"
)
OBJC_REF_RE = re.compile(
    r"(?:MOSAICL|MOSAICLF|MOSAICLocalizedPluralString)\(\s*@\"([^\"]+)\""
)
SWIFT_REF_RE = re.compile(r"\b(?:L|LF)\(\s*\"([^\"]+)\"")


def load_json(path: Path):
    def no_duplicates(pairs):
        out = {}
        for key, value in pairs:
            if key in out:
                raise ValueError(f"duplicate JSON key {key!r}")
            out[key] = value
        return out
    return json.loads(path.read_text(encoding="utf-8"), object_pairs_hook=no_duplicates)


def is_plural_leaf(value) -> bool:
    return isinstance(value, dict) and value and set(value) <= PLURAL_KEYS and "other" in value


def flatten(node, prefix=""):
    out = {}
    for key, value in node.items():
        if key == "_meta" and not prefix:
            continue
        full = f"{prefix}.{key}" if prefix else key
        if isinstance(value, str) or is_plural_leaf(value):
            out[full] = value
        elif isinstance(value, dict):
            out.update(flatten(value, full))
        else:
            raise ValueError(f"{full}: expected string, namespace, or plural object")
    return out


def format_signature(value):
    if isinstance(value, str):
        return tuple(FORMAT_RE.findall(value))
    return {form: tuple(FORMAT_RE.findall(text)) for form, text in value.items()}


def source_files():
    roots = [ROOT / "apps/mobile-host", ROOT / "ios/Mosaic", ROOT / "ios/MosaicAOT"]
    suffixes = {".m", ".mm", ".h", ".swift"}
    for base in roots:
        if not base.exists():
            continue
        for path in base.rglob("*"):
            if path.suffix in suffixes and path.is_file():
                yield path


def source_references():
    refs = {}
    deprecated = []
    fallback_calls = []
    for path in source_files():
        text = path.read_text(encoding="utf-8", errors="ignore")
        rel = path.relative_to(ROOT)
        patterns = (SWIFT_REF_RE,) if path.suffix == ".swift" else (OBJC_REF_RE,)
        for pattern in patterns:
            for match in pattern.finditer(text):
                refs.setdefault(match.group(1), []).append(str(rel))
        if "MOSAICLT(" in text:
            deprecated.append(str(rel))
        if re.search(r"MOSAICL\(\s*@\"[^\"]+\"\s*,", text):
            fallback_calls.append(str(rel))
    return refs, deprecated, fallback_calls


def validate_catalogs():
    manifest = load_json(LOCALES / "manifest.json")
    if manifest.get("schema") != 1:
        raise ValueError("manifest schema must be 1")
    default_code = manifest.get("default_locale")
    records = manifest.get("languages")
    if not isinstance(records, list) or not records:
        raise ValueError("manifest languages must be a non-empty array")
    codes = [record.get("code") for record in records]
    if len(codes) != len(set(codes)):
        raise ValueError("manifest contains duplicate locale codes")
    by_code = {record.get("code"): record for record in records}
    if default_code not in by_code:
        raise ValueError("default locale is not declared in manifest")
    files = []
    for record in records:
        filename = record.get("file")
        if not isinstance(filename, str) or not filename.endswith(".json") or Path(filename).name != filename:
            raise ValueError(f"manifest locale {record.get('code')!r} has an invalid catalog filename")
        files.append(filename)
        if not isinstance(record.get("embedded"), bool):
            raise ValueError(f"manifest locale {record.get('code')!r} must declare boolean embedded")
    if len(files) != len(set(files)):
        raise ValueError("manifest contains duplicate locale catalog filenames")

    catalogs = {}
    flat = {}
    for code, record in by_code.items():
        path = LOCALES / record["file"]
        catalog = load_json(path)
        meta = catalog.get("_meta", {})
        if meta.get("code") != code:
            raise ValueError(f"{path}: _meta.code does not match manifest")
        if record.get("direction") not in {"ltr", "rtl"}:
            raise ValueError(f"{path}: manifest direction must be ltr or rtl")
        for field in ("name", "native_name", "direction"):
            if meta.get(field) != record.get(field):
                raise ValueError(f"{path}: _meta.{field} does not match manifest")
        def _walk_strings(node):
            if isinstance(node, dict):
                for child in node.values():
                    yield from _walk_strings(child)
            elif isinstance(node, list):
                for child in node:
                    yield from _walk_strings(child)
            elif isinstance(node, str):
                yield node
        leaked_tokens = [text for text in _walk_strings(catalog) if re.search(r"<[^>]+/>", text)]
        if leaked_tokens:
            raise ValueError(f"{path}: leaked translation protection token: {leaked_tokens[0]!r}")
        catalogs[code] = catalog
        flat[code] = flatten(catalog)
        for key in flat[code]:
            if not KEY_RE.match(key):
                raise ValueError(f"{path}: invalid translation key {key!r}")

    reference = flat[default_code]
    for code, entries in flat.items():
        missing = sorted(set(reference) - set(entries))
        extra = sorted(set(entries) - set(reference))
        if missing or extra:
            raise ValueError(
                f"{code}: key mismatch; missing={missing[:8]} extra={extra[:8]}"
            )
        for key, source_value in reference.items():
            if format_signature(entries[key]) != format_signature(source_value):
                raise ValueError(f"{code}:{key}: format placeholders differ from {default_code}")

    refs, deprecated, fallback_calls = source_references()
    unknown = sorted(set(refs) - set(reference))
    if unknown:
        locations = ", ".join(f"{key} ({refs[key][0]})" for key in unknown[:12])
        raise ValueError(f"source references missing locale keys: {locations}")
    if deprecated:
        raise ValueError(f"deprecated MOSAICLT source-key calls remain: {deprecated[:8]}")
    if fallback_calls:
        raise ValueError(f"MOSAICL calls still embed fallback strings: {fallback_calls[:8]}")

    unused = sorted(set(reference) - set(refs))
    return manifest, reference, refs, unused


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--quiet", action="store_true")
    args = parser.parse_args()
    try:
        manifest, reference, refs, unused = validate_catalogs()
    except (OSError, ValueError, json.JSONDecodeError) as error:
        print(f"localization validation failed: {error}", file=sys.stderr)
        return 1
    if not args.quiet:
        print(f"locales: {len(manifest['languages'])}")
        print(f"reference keys: {len(reference)}")
        print(f"referenced keys: {len(refs)}")
        print(f"currently unused keys: {len(unused)}")
        print("localization validation: OK")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

#!/usr/bin/env python3
"""Generate Mosaic JSON locale catalogs from locales/en.json.

Developer helper only. It preserves printf/Objective-C placeholders and Mosaic's
technical vocabulary, writes a cache after every successful batch, and can be
re-run safely after a transient translation-provider failure.
"""
from __future__ import annotations

import argparse
import json
import re
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
LOCALES = ROOT / "locales"
CACHE_DIR = LOCALES / ".translation-cache"
SEPARATOR = "###MOSAICSEP###"

LANGUAGES = {
    "it": ("it", "Italian", "Italiano", "ltr"),
    "es": ("es", "Spanish", "Español", "ltr"),
    "fr": ("fr", "French", "Français", "ltr"),
    "ja": ("ja", "Japanese", "日本語", "ltr"),
    "zh-Hans": ("zh-CN", "Chinese (Simplified)", "简体中文", "ltr"),
    "de": ("de", "German", "Deutsch", "ltr"),
    "pt-BR": ("pt", "Portuguese (Brazil)", "Português (Brasil)", "ltr"),
    "ko": ("ko", "Korean", "한국어", "ltr"),
    "ru": ("ru", "Russian", "Русский", "ltr"),
    "nl": ("nl", "Dutch", "Nederlands", "ltr"),
    "pl": ("pl", "Polish", "Polski", "ltr"),
    "tr": ("tr", "Turkish", "Türkçe", "ltr"),
    "ar": ("ar", "Arabic", "العربية", "rtl"),
    "zh-Hant": ("zh-Hant", "Chinese (Traditional)", "繁體中文", "ltr"),
}

TECHNICAL_TERMS = sorted({
    "Mosaic", "AOT", "JIT", "macOS", "iOS", "iPadOS", "SwiftUI", "AppKit",
    "Metal", "OpenGL", "ANGLE", "Vulkan", "MoltenVK", "Qt", "QPA", "SDK",
    "CPU", "RAM", "RSS", "FPS", "FT", "LLVM", "Clang", "Rust", "Python",
    "Node.js", "Bun", "curl", "PKCS#12", "X25519", "HKDF", "Mach-O",
    "Apple", "FreeCAD", "GitHub", "Patreon", "API", "URL", "JSON", "VFS",
    "AOT ARM64", "ARM64", "ARM64e", "x86_64", "x86-64",
}, key=len, reverse=True)

PRINTF_RE = re.compile(
    r"%(?:\d+\$)?[-+#0 ']*?(?:\d+|\*)?(?:\.(?:\d+|\*))?(?:hh|h|ll|l|L|j|z|t|q)?[@diuoxXfFeEgGaAcCsSp%]"
)
PROTECTED_WHOLE = re.compile(
    r"^(?:[\s\d.,:/+%·—–→←↖↗↙↘•|_-]+|[A-Z0-9_.+/-]{1,12}|@[A-Za-z0-9_./-]+)$"
)


def load_json(path: Path):
    return json.loads(path.read_text(encoding="utf-8"))


def dump_json(path: Path, value) -> None:
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def iter_strings(node, path=()):
    if isinstance(node, dict):
        for key, value in node.items():
            yield from iter_strings(value, path + (key,))
    elif isinstance(node, list):
        for index, value in enumerate(node):
            yield from iter_strings(value, path + (str(index),))
    elif isinstance(node, str):
        yield path, node


def should_translate(path, text: str) -> bool:
    if path and path[0] == "_meta":
        return path[-1] == "note"
    if not text.strip() or PROTECTED_WHOLE.fullmatch(text.strip()):
        return False
    return any(ch.isalpha() for ch in text)


def mask_text(text: str):
    tokens: dict[str, str] = {}
    counter = 0

    def protect(value: str) -> str:
        nonlocal counter
        token = f"<mosaicprotect{counter}/>"
        counter += 1
        tokens[token] = value
        return token

    masked = PRINTF_RE.sub(lambda m: protect(m.group(0)), text)
    for term in TECHNICAL_TERMS:
        # Avoid replacing a term inside an already generated protection token.
        pattern = re.compile(rf"(?<![A-Za-z0-9_]){re.escape(term)}(?![A-Za-z0-9_])")
        masked = pattern.sub(lambda m: protect(m.group(0)), masked)
    return masked, tokens


def unmask_text(text: str, tokens: dict[str, str]) -> str:
    for token, value in tokens.items():
        text = text.replace(token, value)
    return text


def split_batch(translated: str, expected: int):
    parts = [part.strip() for part in translated.split(SEPARATOR)]
    if len(parts) == expected:
        return parts
    # Tolerate spaces inserted inside the separator marker.
    parts = [part.strip() for part in re.split(r"\s*###\s*MOSAICSEP\s*###\s*", translated)]
    return parts if len(parts) == expected else None


def translate_batch(engine, target, batch, timeout):
    import translators as ts

    masked_items = []
    token_maps = []
    for item in batch:
        masked, tokens = mask_text(item)
        masked_items.append(masked)
        token_maps.append(tokens)
    payload = f" {SEPARATOR} ".join(masked_items)
    translated = ts.translate_text(
        payload, translator=engine, from_language="en", to_language=target, timeout=timeout
    )
    parts = split_batch(translated, len(batch))
    if parts is None:
        raise RuntimeError(f"provider returned {translated.count(SEPARATOR) + 1} items for {len(batch)}")
    return [unmask_text(part, tokens) for part, tokens in zip(parts, token_maps)]


def translate_resilient(target, pending, batch_size, timeout):
    # Prefer Google; retry each failed batch through Bing, then recursively split.
    engines = ("google", "bing")
    result = {}

    def run(batch):
        last_error = None
        for engine in engines:
            try:
                return translate_batch(engine, target, batch, timeout)
            except Exception as exc:  # network/provider failure
                last_error = exc
        if len(batch) == 1:
            raise RuntimeError(f"translation failed for {batch[0]!r}: {last_error}")
        midpoint = max(1, len(batch) // 2)
        return run(batch[:midpoint]) + run(batch[midpoint:])

    for start in range(0, len(pending), batch_size):
        batch = pending[start : start + batch_size]
        translated = run(batch)
        result.update(zip(batch, translated))
        yield start // batch_size + 1, (len(pending) + batch_size - 1) // batch_size, result


def rebuild(node, translations, path=()):
    if isinstance(node, dict):
        return {key: rebuild(value, translations, path + (key,)) for key, value in node.items()}
    if isinstance(node, list):
        return [rebuild(value, translations, path + (str(i),)) for i, value in enumerate(node)]
    if isinstance(node, str) and should_translate(path, node):
        return translations.get(node, node)
    return node


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--languages", nargs="*", default=list(LANGUAGES))
    parser.add_argument("--batch-size", type=int, default=30)
    parser.add_argument("--timeout", type=float, default=12.0)
    args = parser.parse_args()

    english = load_json(LOCALES / "en.json")
    entries = list(iter_strings(english))
    unique = []
    seen = set()
    for path, text in entries:
        if should_translate(path, text) and text not in seen:
            seen.add(text)
            unique.append(text)
    print(f"English strings={len(entries)} translatable_unique={len(unique)}", flush=True)

    CACHE_DIR.mkdir(exist_ok=True)
    for locale in args.languages:
        if locale not in LANGUAGES:
            raise SystemExit(f"unknown locale: {locale}")
        target, english_name, native_name, direction = LANGUAGES[locale]
        cache_path = CACHE_DIR / f"{locale}.json"
        cache = load_json(cache_path) if cache_path.exists() else {}
        pending = [text for text in unique if text not in cache]
        print(f"[{locale}] cached={len(cache)} pending={len(pending)}", flush=True)
        if pending:
            for batch_no, batch_count, new_values in translate_resilient(
                target, pending, max(1, args.batch_size), args.timeout
            ):
                cache.update(new_values)
                dump_json(cache_path, cache)
                print(f"[{locale}] batch {batch_no}/{batch_count} cache={len(cache)}", flush=True)
                time.sleep(0.08)

        localized = rebuild(english, cache)
        meta = localized.setdefault("_meta", {})
        meta["code"] = locale
        meta["name"] = english_name
        meta["native_name"] = native_name
        meta["direction"] = direction
        meta["revision"] = english.get("_meta", {}).get("revision", 1)
        meta["authors"] = ["Mosaic contributors"]
        dump_json(LOCALES / f"{locale}.json", localized)
        print(f"[{locale}] wrote locales/{locale}.json", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

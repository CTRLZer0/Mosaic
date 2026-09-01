#!/bin/bash
set -euo pipefail

# Builds the two macOS ARM64 guests used by the physical-iPad Hosted WebKit gate.

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUTPUT_ROOT="${1:-$ROOT/build-hosted-webkit-smoke}"
FIXTURE_ROOT="$ROOT/tests/fixtures/hosted-webkit"
OBJC_APP="$OUTPUT_ROOT/MosaicWKWebViewSmoke.app"
WRY_APP="$OUTPUT_ROOT/MosaicWrySmoke.app"
CARGO_TARGET_DIR="$OUTPUT_ROOT/cargo-target"

mkdir -p "$OUTPUT_ROOT"
rm -rf "$OBJC_APP" "$WRY_APP"
mkdir -p "$OBJC_APP/Contents/MacOS" "$WRY_APP/Contents/MacOS"

xcrun clang -fobjc-arc -fmodules -arch arm64 -mmacosx-version-min=12.0 \
    -framework AppKit -framework WebKit \
    "$FIXTURE_ROOT/objc/main.m" \
    -o "$OBJC_APP/Contents/MacOS/MosaicWKWebViewSmoke"
cp "$FIXTURE_ROOT/objc/Info.plist" "$OBJC_APP/Contents/Info.plist"

MACOSX_DEPLOYMENT_TARGET=12.0 CARGO_TARGET_DIR="$CARGO_TARGET_DIR" \
    cargo build --locked --release --manifest-path "$FIXTURE_ROOT/wry/Cargo.toml"
cp "$CARGO_TARGET_DIR/release/mosaic-hosted-webkit-wry-smoke" \
    "$WRY_APP/Contents/MacOS/MosaicWrySmoke"
cp "$FIXTURE_ROOT/wry/Info.plist" "$WRY_APP/Contents/Info.plist"

for app in "$OBJC_APP" "$WRY_APP"; do
    plutil -lint "$app/Contents/Info.plist"
    executable="$app/Contents/MacOS/$(/usr/libexec/PlistBuddy -c 'Print :CFBundleExecutable' \
        "$app/Contents/Info.plist")"
    file "$executable"
    if ! file "$executable" | grep -q 'arm64'; then
        echo "fixture is not an ARM64 Mach-O: $executable" >&2
        exit 1
    fi
    if ! otool -L "$executable" | grep -Eq 'WebKit\.framework/(Versions/[^/]+/)?WebKit'; then
        echo "fixture does not import system WebKit: $executable" >&2
        exit 1
    fi
done

echo "Objective-C fixture: $OBJC_APP"
echo "Wry fixture:         $WRY_APP"

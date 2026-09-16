#!/bin/sh
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
BUILD_DIR=${MOSAIC_NOTES_BUILD_DIR:-"$ROOT/build"}
APP_DIR="$BUILD_DIR/MosaicNotes.app"
OBJECT="$BUILD_DIR/MosaicNotes.o"
EXECUTABLE="$APP_DIR/MosaicNotes"
HEADER_SDK=${MOSAIC_NOTES_HEADER_SDK:-"$(xcrun --sdk iphoneos --show-sdk-path)"}
LINK_SDK="$ROOT/link-sdk"
TARGET=${MOSAIC_NOTES_TARGET:-armv7-apple-ios7.0}

rm -rf "$APP_DIR"
mkdir -p "$APP_DIR"

xcrun --sdk iphoneos clang \
  -target "$TARGET" \
  -fobjc-arc -fblocks \
  -isysroot "$HEADER_SDK" \
  -Wall -Wextra \
  -c "$ROOT/Sources/main.m" \
  -o "$OBJECT"

xcrun --sdk iphoneos clang \
  -target "$TARGET" \
  "$OBJECT" \
  -isysroot "$LINK_SDK" \
  -L"$LINK_SDK/usr/lib" \
  -F"$LINK_SDK/System/Library/Frameworks" \
  -framework Foundation \
  -framework UIKit \
  -lobjc -lSystem \
  -Wl,-no_adhoc_codesign \
  -o "$EXECUTABLE"

cp "$ROOT/Info.plist" "$APP_DIR/Info.plist"
plutil -lint "$APP_DIR/Info.plist" >/dev/null

ARCH=$(file "$EXECUTABLE")
case "$ARCH" in
  *"Mach-O executable arm_v7"*) ;;
  *) echo "MosaicNotes: unexpected executable: $ARCH" >&2; exit 1 ;;
esac

printf '%s\n' "Built $APP_DIR" "$ARCH"

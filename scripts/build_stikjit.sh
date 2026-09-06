#!/bin/bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
STIKJIT_DIR="$REPO_ROOT/third_party/StikJIT"
STAGED_DIR="$REPO_ROOT/third_party/staged"

mkdir -p "$STAGED_DIR"
REVISION="$(git -C "$STIKJIT_DIR" rev-parse HEAD)"
STAMP="$STAGED_DIR/StikJIT.revision"
if [ -f "$STAGED_DIR/StikJIT.framework/StikJIT" ] &&
   [ -f "$STAGED_DIR/StikJIT.framework/Info.plist" ] &&
   [ "$(cat "$STAMP" 2>/dev/null || true)" = "$REVISION" ]; then
    echo "StikJIT.framework già aggiornato ($REVISION)"
    exit 0
fi
rm -rf "$STAGED_DIR/StikJIT.xcarchive" "$STAGED_DIR/StikJIT.framework"
cd "$STIKJIT_DIR"

xcodegen generate
xcodebuild archive -scheme StikJIT -destination 'generic/platform=iOS' \
  -archivePath "$STAGED_DIR/StikJIT.xcarchive" BUILD_LIBRARY_FOR_DISTRIBUTION=NO \
  IPHONEOS_DEPLOYMENT_TARGET=17.0

cp -R "$STAGED_DIR/StikJIT.xcarchive/Products/Library/Frameworks/StikJIT.framework" \
      "$STAGED_DIR/StikJIT.framework"
PLIST="$STAGED_DIR/StikJIT.framework/Info.plist"
plutil -create xml1 "$PLIST"
plutil -insert CFBundleExecutable -string StikJIT "$PLIST"
plutil -insert CFBundleIdentifier -string com.stik.StikJIT "$PLIST"
plutil -insert CFBundlePackageType -string FMWK "$PLIST"
plutil -insert CFBundleShortVersionString -string 1.5.0 "$PLIST"
plutil -insert CFBundleVersion -string 6 "$PLIST"
plutil -insert MinimumOSVersion -string 17.0 "$PLIST"
plutil -insert CFBundleSupportedPlatforms -json '["iPhoneOS"]' "$PLIST"
rm -rf "$STAGED_DIR/StikJIT.xcarchive"
printf '%s\n' "$REVISION" > "$STAMP"

echo "StikJIT.framework pronto in $STAGED_DIR/StikJIT.framework"

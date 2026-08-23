#!/bin/bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
STIKJIT_DIR="$REPO_ROOT/third_party/StikJIT"
STAGED_DIR="$REPO_ROOT/third_party/staged"

mkdir -p "$STAGED_DIR"
rm -rf "$STAGED_DIR/StikJIT.xcarchive" "$STAGED_DIR/StikJIT.framework"
cd "$STIKJIT_DIR"

xcodegen generate
xcodebuild archive -scheme StikJIT -destination 'generic/platform=iOS' \
  -archivePath "$STAGED_DIR/StikJIT.xcarchive" BUILD_LIBRARY_FOR_DISTRIBUTION=NO

cp -R "$STAGED_DIR/StikJIT.xcarchive/Products/Library/Frameworks/StikJIT.framework" \
      "$STAGED_DIR/StikJIT.framework"
rm -rf "$STAGED_DIR/StikJIT.xcarchive"

echo "StikJIT.framework pronto in $STAGED_DIR/StikJIT.framework"

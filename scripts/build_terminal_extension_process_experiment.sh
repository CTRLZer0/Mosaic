#!/bin/bash
# Mosaic — iOS 26 ExtensionFoundation terminal process experiment.
# Copyright (C) 2026 seregonwar and Mosaic contributors.
# License: GNU Affero General Public License v3.0
# SPDX-License-Identifier: AGPL-3.0-only
#
# Builds the normal Mosaic mobile host with the opt-in Swift bridge, then adds
# the dedicated ExtensionFoundation terminal process extension. Normal mobile
# packaging remains untouched and continues to support the existing iOS range.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TEAM="${MOSAIC_DEVELOPMENT_TEAM:-LR6H5GZD2U}"
IDENTITY="${MOSAIC_SIGN_IDENTITY:-94627FB7EC772159B0DF099C552E1A9D4A46CB12}"
DEVICE="${1:-}"
PROFILES_DIR="$HOME/Library/Developer/Xcode/UserData/Provisioning Profiles"
EXTENSION_BUNDLE_ID="dev.mosaic.Mobile.TerminalProcess"
VFS_GROUP="group.dev.mosaic.vfs"
OUT_APP="/tmp/MosaicMobile.app"

SDK_VERSION="$(xcrun --sdk iphoneos --show-sdk-version)"
SDK_MAJOR="${SDK_VERSION%%.*}"
if [[ ! "$SDK_MAJOR" =~ ^[0-9]+$ ]] || [ "$SDK_MAJOR" -lt 26 ]; then
    echo "L'esperimento AppExtensionProcess richiede iPhoneOS SDK 26 o successivo (trovato $SDK_VERSION)." >&2
    exit 1
fi

cd "$ROOT"

# Configure the host explicitly because the normal project intentionally keeps
# Swift/ExtensionFoundation out of nonexperimental builds.
cmake -B build-ios -G Xcode \
    -DCMAKE_SYSTEM_NAME=iOS \
    -DCMAKE_OSX_SYSROOT=iphoneos \
    -DCMAKE_OSX_ARCHITECTURES=arm64 \
    -DCMAKE_OSX_DEPLOYMENT_TARGET=17.0 \
    -DMOSAIC_BUILD_TESTS=OFF \
    -DMOSAIC_BUILD_EXAMPLES=OFF \
    -DMOSAIC_BUILD_HOST_TOOLS=OFF \
    -DMOSAIC_DEVELOPMENT_TEAM="$TEAM" \
    -DMOSAIC_ENABLE_EXPERIMENTAL_EXTENSION_PROCESS=ON

# Produce the regular signed host/runners first, but leave installation to this
# wrapper because adding a PlugIn invalidates the outer application signature.
MOSAIC_SKIP_DEVICE_LAUNCH=1 "$ROOT/scripts/build_mobile_host.sh"

(cd ios/MosaicTerminalProcess && xcodegen generate --spec project.yml > /dev/null)
xcodebuild -project ios/MosaicTerminalProcess/MosaicTerminalProcess.xcodeproj \
    -target MosaicTerminalProcess \
    -configuration Debug \
    -sdk iphoneos \
    CODE_SIGNING_ALLOWED=NO \
    DEVELOPMENT_TEAM="$TEAM" \
    SYMROOT="$ROOT/ios/MosaicTerminalProcess/.build/sym" \
    OBJROOT="$ROOT/ios/MosaicTerminalProcess/.build/obj" build

EXTENSION_SOURCE="$ROOT/ios/MosaicTerminalProcess/.build/sym/Debug-iphoneos/MosaicTerminalProcess.appex"
if [ ! -d "$EXTENSION_SOURCE" ]; then
    echo "Prodotto MosaicTerminalProcess.appex assente: $EXTENSION_SOURCE" >&2
    exit 1
fi

latest_profile() {
    for f in "$PROFILES_DIR"/*.mobileprovision; do
        [ -f "$f" ] || continue
        security cms -D -i "$f" 2>/dev/null > /tmp/mosaic-terminal-process-profile.plist || continue
        local app_id
        app_id=$(/usr/libexec/PlistBuddy -c 'Print :Entitlements:application-identifier' \
            /tmp/mosaic-terminal-process-profile.plist 2>/dev/null || true)
        if [ "$app_id" = "${TEAM}.$1" ]; then
            echo "$f"
            return 0
        fi
    done
    echo "Nessun provisioning profile per $1." >&2
    return 1
}

require_profile_group() {
    local profile="$1" group="$2"
    security cms -D -i "$profile" 2>/dev/null > /tmp/mosaic-terminal-process-groups.plist
    if ! /usr/libexec/PlistBuddy -c 'Print :Entitlements:com.apple.security.application-groups' \
        /tmp/mosaic-terminal-process-groups.plist 2>/dev/null | grep -Fq "$group"; then
        echo "Il provisioning profile $EXTENSION_BUNDLE_ID non contiene $group." >&2
        exit 1
    fi
}

EXTENSION_TMP="/tmp/MosaicTerminalProcess.appex"
rm -rf "$EXTENSION_TMP"
cp -R "$EXTENSION_SOURCE" "$EXTENSION_TMP"
xattr -cr "$EXTENSION_TMP"
EXTENSION_PROFILE="$(latest_profile "$EXTENSION_BUNDLE_ID")"
require_profile_group "$EXTENSION_PROFILE" "$VFS_GROUP"
cp "$EXTENSION_PROFILE" "$EXTENSION_TMP/embedded.mobileprovision"
codesign --force --sign "$IDENTITY" \
    --entitlements ios/MosaicTerminalProcess/MosaicTerminalProcess.entitlements \
    --timestamp=none --generate-entitlement-der "$EXTENSION_TMP"
codesign --verify --strict --verbose=2 "$EXTENSION_TMP"

mkdir -p "$OUT_APP/PlugIns"
rm -rf "$OUT_APP/PlugIns/MosaicTerminalProcess.appex"
cp -R "$EXTENSION_TMP" "$OUT_APP/PlugIns/MosaicTerminalProcess.appex"

# Re-sign only the outer host after adding the already signed nested extension.
xattr -cr "$OUT_APP"
codesign --force --sign "$IDENTITY" \
    --entitlements apps/mobile-host/MosaicMobile.entitlements \
    --timestamp=none --generate-entitlement-der "$OUT_APP"
codesign --verify --deep --strict --verbose=2 "$OUT_APP"

echo "Esperimento terminal process pronto: $OUT_APP"
echo "Nel terminale esegui: mosaic-procbench 64"

if [ -n "$DEVICE" ]; then
    xcrun devicectl device install app --device "$DEVICE" "$OUT_APP"
    if [ "${MOSAIC_SKIP_DEVICE_LAUNCH:-0}" != "1" ]; then
        xcrun devicectl device process launch \
            --device "$DEVICE" --terminate-existing dev.mosaic.Mobile
    fi
fi

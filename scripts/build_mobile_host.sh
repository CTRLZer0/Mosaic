#!/bin/bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TEAM="${MOSAIC_DEVELOPMENT_TEAM:-LR6H5GZD2U}"
IDENTITY="${MOSAIC_SIGN_IDENTITY:-94627FB7EC772159B0DF099C552E1A9D4A46CB12}"
DEVICE="${1:-}"
PROFILES_DIR="$HOME/Library/Developer/Xcode/UserData/Provisioning Profiles"

cd "$ROOT"

if [ ! -d build-ios ]; then
    cmake -B build-ios -G Xcode \
        -DCMAKE_SYSTEM_NAME=iOS \
        -DCMAKE_OSX_SYSROOT=iphoneos \
        -DCMAKE_OSX_ARCHITECTURES=arm64 \
        -DCMAKE_OSX_DEPLOYMENT_TARGET=17.0 \
        -DMOSAIC_BUILD_TESTS=OFF \
        -DMOSAIC_BUILD_EXAMPLES=OFF \
        -DMOSAIC_BUILD_HOST_TOOLS=OFF \
        -DMOSAIC_DEVELOPMENT_TEAM="$TEAM"
else
    cmake -B build-ios > /dev/null
fi

xcodebuild -project build-ios/Mosaic.xcodeproj \
    -target mosaic_mobile_host \
    -configuration Debug \
    -sdk iphoneos \
    -allowProvisioningUpdates \
    -allowProvisioningDeviceRegistration build || true

if [ ! -d ios/MosaicJIT/MosaicJIT.xcodeproj ]; then
    (cd ios/MosaicJIT && xcodegen generate)
fi
xcodebuild -project ios/MosaicJIT/MosaicJIT.xcodeproj \
    -target MosaicJIT \
    -configuration Debug \
    -sdk iphoneos \
    SYMROOT="$(pwd)/ios/MosaicJIT/.build/sym" \
    OBJROOT="$(pwd)/ios/MosaicJIT/.build/obj" \
    -allowProvisioningUpdates \
    -allowProvisioningDeviceRegistration build || true

latest_profile() {
    for f in "$PROFILES_DIR"/*.mobileprovision; do
        [ -f "$f" ] || continue
        security cms -D -i "$f" 2>/dev/null > /tmp/mosaic-profile-check.plist || continue
        local app_id
        app_id=$(/usr/libexec/PlistBuddy -c 'Print :Entitlements:application-identifier' /tmp/mosaic-profile-check.plist 2>/dev/null || true)
        if [ "$app_id" = "LR6H5GZD2U.$1" ]; then
            echo "$f"
            return 0
        fi
    done
    echo "Nessun profilo per $1: esegui una build con -allowProvisioningUpdates" >&2
    return 1
}

OUT_APP="/tmp/MosaicMobile.app"
APPEX_OUT="/tmp/MosaicJIT.appex"
rm -rf "$OUT_APP" "$APPEX_OUT"
cp -R build-ios/apps/mobile-host/Debug-iphoneos/MosaicMobile.app "$OUT_APP"
cp -R ios/MosaicJIT/.build/sym/Debug-iphoneos/MosaicJIT.appex "$APPEX_OUT"
xattr -cr "$OUT_APP" "$APPEX_OUT"

cp "$(latest_profile dev.mosaic.Mobile.MosaicJIT)" "$APPEX_OUT/embedded.mobileprovision"
if [ -d "$APPEX_OUT/Frameworks/StikJIT.framework" ]; then
    codesign --force --sign "$IDENTITY" --timestamp=none \
        "$APPEX_OUT/Frameworks/StikJIT.framework"
fi
codesign --force --sign "$IDENTITY" \
    --entitlements ios/MosaicJIT/MosaicJIT.entitlements \
    --timestamp=none --generate-entitlement-der "$APPEX_OUT"

mkdir -p "$OUT_APP/PlugIns"
rm -rf "$OUT_APP/PlugIns/MosaicJIT.appex"
cp -R "$APPEX_OUT" "$OUT_APP/PlugIns/MosaicJIT.appex"

HOST_PROFILE=$(latest_profile dev.mosaic.Mobile)
cp "$HOST_PROFILE" "$OUT_APP/embedded.mobileprovision"
codesign --force --sign "$IDENTITY" \
    --entitlements apps/mobile-host/MosaicMobile.entitlements \
    --timestamp=none --generate-entitlement-der "$OUT_APP"

echo "Bundle firmato: $OUT_APP (con PlugIns/MosaicJIT.appex)"

if [ -n "$DEVICE" ]; then
    xcrun devicectl device install app --device "$DEVICE" "$OUT_APP"
    xcrun devicectl device process launch --device "$DEVICE" dev.mosaic.Mobile
fi

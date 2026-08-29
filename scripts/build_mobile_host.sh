#!/bin/bash
# Mosaic — mobile host and AOT packaging
# Copyright (C) 2026 Mosaic contributors.
# License: GNU Affero General Public License v3.0
# SPDX-License-Identifier: AGPL-3.0-only
# Module: builds, packages, signs, and installs the mobile host and runner.
# Changelog:
# - 2026-08-28 — allow packaging tests to reuse existing Xcode products.

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TEAM="${MOSAIC_DEVELOPMENT_TEAM:-LR6H5GZD2U}"
IDENTITY="${MOSAIC_SIGN_IDENTITY:-94627FB7EC772159B0DF099C552E1A9D4A46CB12}"
DEVICE="${1:-}"
PROFILES_DIR="$HOME/Library/Developer/Xcode/UserData/Provisioning Profiles"

cd "$ROOT"

if [ "${MOSAIC_SKIP_CMAKE:-0}" = "1" ]; then
    echo "MOSAIC_SKIP_CMAKE=1: riuso il progetto Xcode host già configurato."
elif [ ! -d build-ios ]; then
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

# Generate loader-safe exports for a guest before compiling the AOT providers.
# The guest is optional because the regular host build does not have to target
# one particular application; XcodeGen marks these generated source files as
# optional in that case. Set MOSAIC_GUEST_APP to make the build automatically
# discover its missing class/data imports.
GENERATED_SHIMS_DIR="$ROOT/ios/MosaicAOT/.build/generated-shims"
if [ -n "${MOSAIC_GUEST_APP:-}" ]; then
    if [ ! -e "$MOSAIC_GUEST_APP" ]; then
        echo "MOSAIC_GUEST_APP non esiste: $MOSAIC_GUEST_APP" >&2
        exit 1
    fi
    python3 "$ROOT/scripts/audit_guest_compatibility.py" \
        "$MOSAIC_GUEST_APP" \
        --shim-root "$ROOT/ios/MosaicAOT/.build/sym/Debug-iphoneos" \
        --output "$GENERATED_SHIMS_DIR/guest-compatibility.json"
    python3 "$ROOT/tools/shimgen/shimgen.py" \
        --diff "$GENERATED_SHIMS_DIR/guest-compatibility.json" \
        --out-dir "$GENERATED_SHIMS_DIR" \
        --existing-source "$ROOT/src/compatibility/shims/ios"
else
    python3 "$ROOT/tools/shimgen/shimgen.py" \
        --empty \
        --out-dir "$GENERATED_SHIMS_DIR" \
        --existing-source "$ROOT/src/compatibility/shims/ios"
fi

if [ "${MOSAIC_SKIP_HOST_BUILD:-0}" = "1" ]; then
    echo "MOSAIC_SKIP_HOST_BUILD=1: riuso mosaic_mobile_host già compilato."
else
    xcodebuild -project build-ios/Mosaic.xcodeproj \
        -target mosaic_mobile_host \
        -configuration Debug \
        -sdk iphoneos \
        CODE_SIGNING_ALLOWED=NO \
        -allowProvisioningUpdates \
        -allowProvisioningDeviceRegistration build
fi

# Build the AOT execution runner. It is an NSExtension because iOS grants
# extension containers the executable-mapping sandbox capability that a normal
# application data container does not receive.
(cd ios/MosaicAOT && xcodegen generate --spec project.yml > /dev/null)
if [ "${MOSAIC_SKIP_AOT_BUILD:-0}" = "1" ]; then
    echo "MOSAIC_SKIP_AOT_BUILD=1: riuso MosaicAOT.appex già compilato."
else
    xcodebuild -project ios/MosaicAOT/MosaicAOT.xcodeproj \
        -target MosaicAOT \
        -configuration Debug \
        -sdk iphoneos \
        CODE_SIGNING_ALLOWED=NO \
        SYMROOT="$(pwd)/ios/MosaicAOT/.build/sym" \
        OBJROOT="$(pwd)/ios/MosaicAOT/.build/obj" build
fi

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
APPEX_OUT="/tmp/MosaicAOT.appex"
rm -rf "$OUT_APP" "$APPEX_OUT"
if [ ! -d build-ios/apps/mobile-host/Debug-iphoneos/MosaicMobile.app ]; then
    echo "Prodotto host assente: eseguire prima una build di mosaic_mobile_host." >&2
    exit 1
fi
if [ ! -d ios/MosaicAOT/.build/sym/Debug-iphoneos/MosaicAOT.appex ]; then
    echo "Prodotto AOT assente: eseguire prima una build di MosaicAOT." >&2
    exit 1
fi
cp -R build-ios/apps/mobile-host/Debug-iphoneos/MosaicMobile.app "$OUT_APP"
cp -R ios/MosaicAOT/.build/sym/Debug-iphoneos/MosaicAOT.appex "$APPEX_OUT"
xattr -cr "$OUT_APP" "$APPEX_OUT"

# A single guest can link several macOS umbrella frameworks at once. dyld
# rejects duplicate LC_LOAD_DYLIB entries, so every compatibility route gets a
# distinct install name. IMPORTANT: the aliases must NOT be physical copies of
# the provider — each copy would re-register the same ObjC classes
# (CWWiFiClient, IOBluetooth*, OD*, SC*, NSAppleEventDescriptor, …) in the
# global runtime, producing hundreds of "implemented in both" warnings and
# mysterious crashes. Instead each alias is a THIN RE-EXPORT dylib
# (LC_REEXPORT_DYLIB) of the canonical provider (MC/MZ): the class is defined
# exactly once, and every alias resolves it through the re-export chain for
# two-level binding, exactly like Cocoa.framework re-exports Foundation.
SDK_VERSION="$(xcrun --sdk iphoneos --show-sdk-version)"
SDK_PATH="$(xcrun --sdk iphoneos --show-sdk-path)"
printf 'static int mosaic_alias_dummy;\n' > /tmp/mosaic_alias_dummy.c
xcrun clang -x c -c -isysroot "$SDK_PATH" -arch arm64 \
    -miphoneos-version-min=17.4 \
    /tmp/mosaic_alias_dummy.c -o /tmp/mosaic_alias_dummy.o
xcrun clang -fobjc-arc -c -isysroot "$SDK_PATH" -arch arm64 \
    -miphoneos-version-min=17.4 \
    "$ROOT/src/compatibility/shims/ios/graphics/MosaicColorSyncCompat.m" \
    -o /tmp/mosaic_colorsync_compat.o
xcrun clang -x c -c -isysroot "$SDK_PATH" -arch arm64 \
    -miphoneos-version-min=17.4 \
    "$ROOT/src/compatibility/shims/ios/appkit/MosaicCoreServicesIconCompat.c" \
    -o /tmp/mosaic_core_services_icon_compat.o

make_reexport_alias() {
    local alias="$1" provider="$2" bundle_identifier="${3:-dev.mosaic.Mobile.Alias.$1}"
    local install_name="${4:-@rpath/$alias.framework/$alias}"
    local extra_object="${5:-}"
    local extra_framework="${6:-}"
    local dir="$APPEX_OUT/Frameworks/$alias.framework"
    local alias_objects=(/tmp/mosaic_alias_dummy.o)
    if [ -n "$extra_object" ]; then
        alias_objects+=("$extra_object")
    fi
    rm -rf "$dir"
    mkdir -p "$dir"
    local linker_command=(
        xcrun ld -dylib -arch arm64 -platform_version ios 17.4 "$SDK_VERSION"
        -not_for_dyld_shared_cache \
        -syslibroot "$SDK_PATH" \
        -F "$APPEX_OUT/Frameworks" \
        -install_name "$install_name" \
        -reexport_framework "$provider"
    )
    if [ -n "$extra_framework" ]; then
        linker_command+=(-framework "$extra_framework")
    fi
    linker_command+=(-o "$dir/$alias" "${alias_objects[@]}")
    "${linker_command[@]}"
    # CFBundle-based SDK loaders (GLFW NSGL, plugin hosts, legacy Cocoa
    # frameworks) ignore a bare dylib even when dyld has loaded it. Give every
    # compatibility alias a real framework identity so lookups by bundle ID
    # can resolve the already-loaded shim.
    plutil -create xml1 "$dir/Info.plist"
    plutil -insert CFBundleExecutable -string "$alias" "$dir/Info.plist"
    plutil -insert CFBundleIdentifier -string "$bundle_identifier" "$dir/Info.plist"
    plutil -insert CFBundlePackageType -string FMWK "$dir/Info.plist"
    plutil -insert CFBundleShortVersionString -string 1.0 "$dir/Info.plist"
    plutil -insert CFBundleVersion -string 1 "$dir/Info.plist"
}

# macOS-only SDKs with no iOS equivalent (Cocoa, Carbon, CoreWLAN,
# IOBluetooth, OpenDirectory, ScreenCaptureKit, SecurityInterface, …):
# canonical provider is MC (MosaicMacOSCompat).
for alias in M0 M1 M2 M3 M4 M5 M6 M7 M8 M9 MA MB MD ME MF MG MJ MK; do
    # M2 is the real Carbon compatibility provider built by MosaicAOT. It
    # must not be replaced with a thin MC alias: Qt guests resolve Carbon's
    # data symbols (for example _kTISPropertyLocalizedName) from this image.
    if [ "$alias" = M2 ]; then
        continue
    fi
    if [ "$alias" = M8 ]; then
        make_reexport_alias "$alias" MC com.apple.opengl
    elif [ "$alias" = M1 ]; then
        # Qt's Cocoa plugin imports the Carbon Pasteboard C API through the
        # ApplicationServices install name. Route that alias through M2 so
        # both Carbon and ApplicationServices see the same implementation.
        make_reexport_alias "$alias" M2
    elif [ "$alias" = MJ ]; then
        # CoreServices is a separate two-level namespace in Qt Cocoa. Keep
        # the icon ABI directly visible from MJ; a transitive re-export from
        # MC is not sufficient for dyld's expected-library lookup on iOS.
        make_reexport_alias "$alias" MC "dev.mosaic.Mobile.Alias.$alias" \
            "@rpath/$alias.framework/$alias" \
            /tmp/mosaic_core_services_icon_compat.o
    else
        make_reexport_alias "$alias" MC
    fi
done

# Qt Cocoa records CGDisplayCreateUUIDFromDisplayID as a ColorSync import on
# macOS. Keep that two-level identity distinct from CoreGraphics while
# resolving both through the canonical MT provider.
make_reexport_alias ColorSync MT dev.mosaic.Mobile.Alias.ColorSync \
    /System/Library/Frameworks/ColorSync.framework/ColorSync \
    /tmp/mosaic_colorsync_compat.o \
    CoreFoundation

# Framework targets may emit only the binary when SKIP_INSTALL is enabled.
# Keep a minimal bundle identity for CFBundle-based guest loaders without
# changing the provider binary or its @rpath/M2.framework/M2 install name.
if [ -d "$APPEX_OUT/Frameworks/M2.framework" ] &&
   [ ! -f "$APPEX_OUT/Frameworks/M2.framework/Info.plist" ]; then
    plutil -create xml1 "$APPEX_OUT/Frameworks/M2.framework/Info.plist"
    plutil -insert CFBundleExecutable -string M2 \
        "$APPEX_OUT/Frameworks/M2.framework/Info.plist"
    plutil -insert CFBundleIdentifier -string dev.mosaic.Mobile.MosaicCarbonCompat \
        "$APPEX_OUT/Frameworks/M2.framework/Info.plist"
    plutil -insert CFBundlePackageType -string FMWK \
        "$APPEX_OUT/Frameworks/M2.framework/Info.plist"
    plutil -insert CFBundleShortVersionString -string 1.0 \
        "$APPEX_OUT/Frameworks/M2.framework/Info.plist"
    plutil -insert CFBundleVersion -string 1 \
        "$APPEX_OUT/Frameworks/M2.framework/Info.plist"
fi

if [ -d "$APPEX_OUT/Frameworks/CFN.framework" ] &&
   [ ! -f "$APPEX_OUT/Frameworks/CFN.framework/Info.plist" ]; then
    plutil -create xml1 "$APPEX_OUT/Frameworks/CFN.framework/Info.plist"
    plutil -insert CFBundleExecutable -string CFN \
        "$APPEX_OUT/Frameworks/CFN.framework/Info.plist"
    plutil -insert CFBundleIdentifier -string dev.mosaic.Mobile.MosaicCFNetworkCompat \
        "$APPEX_OUT/Frameworks/CFN.framework/Info.plist"
    plutil -insert CFBundlePackageType -string FMWK \
        "$APPEX_OUT/Frameworks/CFN.framework/Info.plist"
    plutil -insert CFBundleShortVersionString -string 1.0 \
        "$APPEX_OUT/Frameworks/CFN.framework/Info.plist"
    plutil -insert CFBundleVersion -string 1 \
        "$APPEX_OUT/Frameworks/CFN.framework/Info.plist"
fi

for framework in MV MW; do
    framework_dir="$APPEX_OUT/Frameworks/$framework.framework"
    if [ -d "$framework_dir" ] && [ ! -f "$framework_dir/Info.plist" ]; then
        plutil -create xml1 "$framework_dir/Info.plist"
        plutil -insert CFBundleExecutable -string "$framework" \
            "$framework_dir/Info.plist"
        plutil -insert CFBundleIdentifier -string "dev.mosaic.Mobile.$framework" \
            "$framework_dir/Info.plist"
        plutil -insert CFBundlePackageType -string FMWK \
            "$framework_dir/Info.plist"
        plutil -insert CFBundleShortVersionString -string 1.0 \
            "$framework_dir/Info.plist"
        plutil -insert CFBundleVersion -string 1 \
            "$framework_dir/Info.plist"
    fi
done

# Native frameworks with macOS-only symbols (Security, Metal, CoreVideo,
# CoreText, Foundation, AuthenticationServices, SafariServices,
# LocalAuthenticationEmbeddedUI, CoreLocation): MZ is the canonical provider.
for alias in MU MV MW MX MY NU NV NW NX; do
    # MV and MW are real providers built by MosaicAOT. They must not be
    # replaced with aliases to the broad MZ umbrella: Qt Cocoa needs CoreVideo
    # and Metal independently of optional framework availability.
    if [ "$alias" = MV ] || [ "$alias" = MW ]; then
        continue
    fi
    make_reexport_alias "$alias" MZ
done

# Certificato di firma: esporta SOLO l'identità usata per firmare l'host e
# integrala nel bundle. I guest vengono firmati ON-DEVICE con lo stesso
# certificato (AOT, nessun debugger richiesto al lancio).
# In alternativa l'utente può importare il proprio .p12 dalle Impostazioni.
P12_PASSWORD="${MOSAIC_P12_PASSWORD:-$(openssl rand -base64 24 | tr -dc 'a-zA-Z0-9' | head -c 24)}"
mkdir -p "$OUT_APP/Mosaic"

# `security export` non filtra per identità, quindi passiamo da un keychain
# temporaneo: importiamo tutte le identità, eliminiamo i certificati non
# target e riesportiamo — nel .p12 resta solo l'identità del bundle.
TMP_KC="$(mktemp -u /tmp/mosaic-signing.XXXXXX.keychain-db)"
ALL_P12="/tmp/mosaic-all-identities.p12"
rm -f "$ALL_P12"
security export -k ~/Library/Keychains/login.keychain-db \
    -t identities -f pkcs12 -P "$P12_PASSWORD" -o "$ALL_P12"
security create-keychain -p "$P12_PASSWORD" "$TMP_KC" > /dev/null 2>&1
security import "$ALL_P12" -k "$TMP_KC" -P "$P12_PASSWORD" -A > /dev/null 2>&1
for sha in $(security find-certificate -a -Z "$TMP_KC" 2>/dev/null | grep "SHA-1" | awk '{print $3}'); do
    if [ "$sha" != "$IDENTITY" ]; then
        security delete-certificate -Z "$sha" "$TMP_KC" > /dev/null 2>&1 || true
    fi
done
security export -k "$TMP_KC" -t identities -f pkcs12 -P "$P12_PASSWORD" \
    -o "$OUT_APP/Mosaic/signing.p12" > /dev/null 2>&1
rm -f "$TMP_KC" "$ALL_P12"

/usr/libexec/PlistBuddy -c "Add :password string '$P12_PASSWORD'" \
    "$OUT_APP/Mosaic/signing.plist" 2>/dev/null || \
    /usr/libexec/PlistBuddy -c "Set :password '$P12_PASSWORD'" \
        "$OUT_APP/Mosaic/signing.plist"

echo "Certificato integrato in Mosaic/signing.p12 (identità $IDENTITY)"

RUNNER_PROFILE=$(latest_profile dev.mosaic.Mobile.MosaicAOT)
cp "$RUNNER_PROFILE" "$APPEX_OUT/embedded.mobileprovision"
if [ -d "$APPEX_OUT/Frameworks/MosaicAppKitCompat.framework" ]; then
    codesign --force --sign "$IDENTITY" --timestamp=none \
        "$APPEX_OUT/Frameworks/MosaicAppKitCompat.framework"
fi
if [ -d "$APPEX_OUT/Frameworks/MSys.framework" ]; then
    codesign --force --sign "$IDENTITY" --timestamp=none \
        "$APPEX_OUT/Frameworks/MSys.framework"
fi
if [ -d "$APPEX_OUT/Frameworks/MC.framework" ]; then
    codesign --force --sign "$IDENTITY" --timestamp=none \
        "$APPEX_OUT/Frameworks/MC.framework"
fi
if [ -d "$APPEX_OUT/Frameworks/CFN.framework" ]; then
    codesign --force --sign "$IDENTITY" --timestamp=none \
        "$APPEX_OUT/Frameworks/CFN.framework"
fi
for framework in MV MW; do
    if [ -d "$APPEX_OUT/Frameworks/$framework.framework" ]; then
        codesign --force --sign "$IDENTITY" --timestamp=none \
            "$APPEX_OUT/Frameworks/$framework.framework"
    fi
done
if [ -d "$APPEX_OUT/Frameworks/MZ.framework" ]; then
    codesign --force --sign "$IDENTITY" --timestamp=none \
        "$APPEX_OUT/Frameworks/MZ.framework"
fi
if [ -d "$APPEX_OUT/Frameworks/MI.framework" ]; then
    codesign --force --sign "$IDENTITY" --timestamp=none \
        "$APPEX_OUT/Frameworks/MI.framework"
fi
if [ -d "$APPEX_OUT/Frameworks/MH.framework" ]; then
    codesign --force --sign "$IDENTITY" --timestamp=none \
        "$APPEX_OUT/Frameworks/MH.framework"
fi
if [ -d "$APPEX_OUT/Frameworks/MQ.framework" ]; then
    codesign --force --sign "$IDENTITY" --timestamp=none \
        "$APPEX_OUT/Frameworks/MQ.framework"
fi
if [ -d "$APPEX_OUT/Frameworks/MS.framework" ]; then
    codesign --force --sign "$IDENTITY" --timestamp=none \
        "$APPEX_OUT/Frameworks/MS.framework"
fi
if [ -d "$APPEX_OUT/Frameworks/MT.framework" ]; then
    codesign --force --sign "$IDENTITY" --timestamp=none \
        "$APPEX_OUT/Frameworks/MT.framework"
fi
if [ -d "$APPEX_OUT/Frameworks/ColorSync.framework" ]; then
    codesign --force --sign "$IDENTITY" --timestamp=none \
        "$APPEX_OUT/Frameworks/ColorSync.framework"
fi
if [ -d "$APPEX_OUT/Frameworks/MHIT.framework" ]; then
    codesign --force --sign "$IDENTITY" --timestamp=none \
        "$APPEX_OUT/Frameworks/MHIT.framework"
fi
for alias in M0 M1 M2 M3 M4 M5 M6 M7 M8 M9 MA MB MD ME MF MG MJ MK MU MV MW MX MY NU NV NW NX; do
    codesign --force --sign "$IDENTITY" --timestamp=none \
        "$APPEX_OUT/Frameworks/$alias.framework"
done
codesign --force --sign "$IDENTITY" \
    --entitlements ios/MosaicAOT/MosaicAOT.entitlements \
    --timestamp=none --generate-entitlement-der "$APPEX_OUT"
mkdir -p "$OUT_APP/PlugIns"
cp -R "$APPEX_OUT" "$OUT_APP/PlugIns/MosaicAOT.appex"

HOST_PROFILE=$(latest_profile dev.mosaic.Mobile)
cp "$HOST_PROFILE" "$OUT_APP/embedded.mobileprovision"
# Xcode and CoreDevice can attach Finder/FileProvider metadata to generated
# bundles. Strip it after the final copy so codesign sees only bundle content.
xattr -cr "$OUT_APP"
codesign --force --sign "$IDENTITY" \
    --entitlements apps/mobile-host/MosaicMobile.entitlements \
    --timestamp=none --generate-entitlement-der "$OUT_APP"

echo "Bundle firmato: $OUT_APP (con runner AOT NSExtension)"

if [ -n "$DEVICE" ]; then
    xcrun devicectl device install app --device "$DEVICE" "$OUT_APP"
    if [ "${MOSAIC_SKIP_DEVICE_LAUNCH:-0}" != "1" ]; then
        echo "App installata. Avvio (nessun debugger/JIT: i guest vengono"
        echo "firmati e caricati nel runner NSExtension)..."
        launch_options=(--device "$DEVICE" --terminate-existing)
        if [ -n "${MOSAIC_AUTOTEST_BUNDLE_IDENTIFIER:-}" ] ||
           [ -n "${MOSAIC_AUTOTEST_IMPORT_PATH:-}" ] ||
           [ -n "${MOSAIC_AUTOTEST_RUN_ID:-}" ]; then
            autotest_environment=$(python3 - "${MOSAIC_AUTOTEST_BUNDLE_IDENTIFIER:-}" \
                "${MOSAIC_AUTOTEST_IMPORT_PATH:-}" "${MOSAIC_AUTOTEST_RUN_ID:-}" <<'PY'
import json
import sys

values = {}
if sys.argv[1]:
    values["MOSAIC_AUTOTEST_BUNDLE_IDENTIFIER"] = sys.argv[1]
if sys.argv[2]:
    values["MOSAIC_AUTOTEST_IMPORT_PATH"] = sys.argv[2]
if sys.argv[3]:
    values["MOSAIC_AUTOTEST_RUN_ID"] = sys.argv[3]
print(json.dumps(values, separators=(",", ":")))
PY
            )
            launch_options+=(--environment-variables "$autotest_environment")
        fi
        xcrun devicectl device process launch "${launch_options[@]}" dev.mosaic.Mobile
    fi
fi

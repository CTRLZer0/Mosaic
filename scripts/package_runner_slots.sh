#!/bin/bash
# Mosaic — isolated AOT runner packaging.
# Copyright (C) 2026 Mosaic contributors.
# License: GNU Affero General Public License v3.0
# SPDX-License-Identifier: AGPL-3.0-only
# Module: post-processes, provisions and signs the four OS-isolated AOT runners.
# Changelog:
# - 2026-08-29 — keep packaging portable to the stock macOS BSD toolchain.
# - 2026-08-29 — initial four-slot fail-closed packaging pipeline.

set -euo pipefail

ROOT="${1:?repository root required}"
OUT_APP="${2:?host app bundle required}"
IDENTITY="${3:?codesign identity required}"
TEAM="${4:?development team required}"
PROFILES_DIR="${5:?provisioning profile directory required}"

PRODUCTS="$ROOT/ios/MosaicAOT/.build/sym/Debug-iphoneos"
SDK_VERSION="$(xcrun --sdk iphoneos --show-sdk-version)"
SDK_PATH="$(xcrun --sdk iphoneos --show-sdk-path)"
WORK_ROOT="/tmp/MosaicRunnerSlots"
rm -rf "$WORK_ROOT"
mkdir -p "$WORK_ROOT" "$OUT_APP/PlugIns"

latest_profile() {
    local bundle_id="$1"
    local profile tmp app_id
    tmp="$(mktemp /tmp/mosaic-runner-profile.XXXXXX)"
    for profile in "$PROFILES_DIR"/*.mobileprovision; do
        [ -f "$profile" ] || continue
        security cms -D -i "$profile" 2>/dev/null > "$tmp" || continue
        app_id=$(/usr/libexec/PlistBuddy -c 'Print :Entitlements:application-identifier' "$tmp" 2>/dev/null || true)
        if [ "$app_id" = "$TEAM.$bundle_id" ]; then
            rm -f "$tmp"
            printf '%s\n' "$profile"
            return 0
        fi
    done
    rm -f "$tmp"
    echo "Nessun profilo per $bundle_id: genera i profili Slot0…Slot3 con -allowProvisioningUpdates." >&2
    return 1
}

printf 'static int mosaic_alias_dummy;\n' > "$WORK_ROOT/alias_dummy.c"
xcrun clang -x c -c -isysroot "$SDK_PATH" -arch arm64 \
    -miphoneos-version-min=17.4 "$WORK_ROOT/alias_dummy.c" \
    -o "$WORK_ROOT/alias_dummy.o"
xcrun clang -fobjc-arc -c -isysroot "$SDK_PATH" -arch arm64 \
    -miphoneos-version-min=17.4 \
    "$ROOT/src/compatibility/shims/ios/graphics/MosaicColorSyncCompat.m" \
    -o "$WORK_ROOT/colorsync_compat.o"
xcrun clang -x c -c -isysroot "$SDK_PATH" -arch arm64 \
    -miphoneos-version-min=17.4 \
    "$ROOT/src/compatibility/shims/ios/appkit/MosaicCoreServicesIconCompat.c" \
    -o "$WORK_ROOT/core_services_icon_compat.o"

make_reexport_alias() {
    local appex="$1" alias="$2" provider="$3"
    local bundle_identifier="${4:-dev.mosaic.Mobile.Alias.$alias}"
    local install_name="${5:-@rpath/$alias.framework/$alias}"
    local extra_object="${6:-}"
    local extra_framework="${7:-}"
    local dir="$appex/Frameworks/$alias.framework"
    local objects=("$WORK_ROOT/alias_dummy.o")
    [ -z "$extra_object" ] || objects+=("$extra_object")
    rm -rf "$dir"
    mkdir -p "$dir"
    local command=(
        xcrun ld -dylib -arch arm64 -platform_version ios 17.4 "$SDK_VERSION"
        -not_for_dyld_shared_cache
        -syslibroot "$SDK_PATH"
        -F "$appex/Frameworks"
        -install_name "$install_name"
        -reexport_framework "$provider"
    )
    [ -z "$extra_framework" ] || command+=(-framework "$extra_framework")
    command+=(-o "$dir/$alias" "${objects[@]}")
    "${command[@]}"

    plutil -create xml1 "$dir/Info.plist"
    plutil -insert CFBundleExecutable -string "$alias" "$dir/Info.plist"
    plutil -insert CFBundleIdentifier -string "$bundle_identifier" "$dir/Info.plist"
    plutil -insert CFBundlePackageType -string FMWK "$dir/Info.plist"
    plutil -insert CFBundleShortVersionString -string 1.0 "$dir/Info.plist"
    plutil -insert CFBundleVersion -string 1 "$dir/Info.plist"
}

ensure_framework_info() {
    local appex="$1" framework="$2" identifier="$3"
    local dir="$appex/Frameworks/$framework.framework"
    [ -d "$dir" ] || return 0
    [ -f "$dir/Info.plist" ] && return 0
    plutil -create xml1 "$dir/Info.plist"
    plutil -insert CFBundleExecutable -string "$framework" "$dir/Info.plist"
    plutil -insert CFBundleIdentifier -string "$identifier" "$dir/Info.plist"
    plutil -insert CFBundlePackageType -string FMWK "$dir/Info.plist"
    plutil -insert CFBundleShortVersionString -string 1.0 "$dir/Info.plist"
    plutil -insert CFBundleVersion -string 1 "$dir/Info.plist"
}

prepare_aliases() {
    local appex="$1" alias
    for alias in M0 M3 M4 M5 M6 M7 M9 MA MB MD ME MF MG MK; do
        make_reexport_alias "$appex" "$alias" MC
    done
    make_reexport_alias "$appex" M8 MC com.apple.opengl
    make_reexport_alias "$appex" M1 M2
    make_reexport_alias "$appex" MJ MC dev.mosaic.Mobile.Alias.MJ \
        @rpath/MJ.framework/MJ "$WORK_ROOT/core_services_icon_compat.o"

    make_reexport_alias "$appex" ColorSync MT dev.mosaic.Mobile.Alias.ColorSync \
        /System/Library/Frameworks/ColorSync.framework/ColorSync \
        "$WORK_ROOT/colorsync_compat.o" CoreFoundation

    ensure_framework_info "$appex" M2 dev.mosaic.Mobile.MosaicCarbonCompat
    ensure_framework_info "$appex" CFN dev.mosaic.Mobile.MosaicCFNetworkCompat
    ensure_framework_info "$appex" MV dev.mosaic.Mobile.MV
    ensure_framework_info "$appex" MW dev.mosaic.Mobile.MW

    for alias in MU MX MY NU NV NW NX; do
        make_reexport_alias "$appex" "$alias" MZ
    done
}

sign_frameworks() {
    local appex="$1" framework
    for framework in "$appex"/Frameworks/*.framework; do
        [ -d "$framework" ] || continue
        codesign --force --sign "$IDENTITY" --timestamp=none "$framework"
    done
}

verify_slot_entitlements() {
    local appex="$1" slot="$2" expected_group="group.dev.mosaic.runner.slot$2"
    local plist="$WORK_ROOT/slot$2-entitlements.plist"
    codesign -d --entitlements :- "$appex" > "$plist" 2>/dev/null
    local groups
    groups=$(/usr/libexec/PlistBuddy -c 'Print :com.apple.security.application-groups' "$plist" 2>/dev/null || true)
    if ! grep -Fq "$expected_group" <<<"$groups"; then
        echo "Slot$slot non contiene l'app-group atteso $expected_group." >&2
        return 1
    fi
    local other
    for other in 0 1 2 3; do
        [ "$other" = "$slot" ] && continue
        if grep -Fq "group.dev.mosaic.runner.slot$other" <<<"$groups"; then
            echo "Slot$slot contiene app-group della Slot$other: isolamento rifiutato." >&2
            return 1
        fi
    done
}

for slot in 0 1 2 3; do
    target="MosaicAOTSlot$slot"
    bundle_id="dev.mosaic.Mobile.MosaicAOT.Slot$slot"
    source="$PRODUCTS/$target.appex"
    appex="$WORK_ROOT/$target.appex"
    entitlements="$ROOT/ios/MosaicAOT/MosaicAOTSlot$slot.entitlements"

    if [ ! -d "$source" ]; then
        echo "Prodotto $target assente: packaging strict abortito." >&2
        exit 1
    fi
    if [ ! -f "$entitlements" ]; then
        echo "Entitlements Slot$slot assenti: packaging strict abortito." >&2
        exit 1
    fi

    cp -R "$source" "$appex"
    xattr -cr "$appex"
    prepare_aliases "$appex"
    sign_frameworks "$appex"

    profile="$(latest_profile "$bundle_id")"
    cp "$profile" "$appex/embedded.mobileprovision"
    codesign --force --sign "$IDENTITY" \
        --entitlements "$entitlements" \
        --timestamp=none --generate-entitlement-der "$appex"
    codesign --verify --strict --deep "$appex"
    verify_slot_entitlements "$appex" "$slot"

    rm -rf "$OUT_APP/PlugIns/$target.appex"
    cp -R "$appex" "$OUT_APP/PlugIns/$target.appex"
    echo "Runner Slot$slot firmato: $bundle_id / group.dev.mosaic.runner.slot$slot"
done

# Fail closed if a stale legacy extension survived from an older package.
rm -rf "$OUT_APP/PlugIns/MosaicAOT.appex"

echo "Quattro runner slot isolati incorporati nel bundle host."

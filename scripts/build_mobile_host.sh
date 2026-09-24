#!/bin/bash
# Mosaic — mobile host, AOT runners and File Provider packaging
# Copyright (C) 2026 Mosaic contributors.
# License: GNU Affero General Public License v3.0
# SPDX-License-Identifier: AGPL-3.0-only
# Module: builds, packages, signs, and installs the mobile host and extensions.
# Changelog:
# - 2026-09-15 — always refresh the in-repo MosaicToolchain submodule from origin/main.
# - 2026-09-01 — refresh Qt QPA facades even when the mobile host product is reused.
# - 2026-08-30 — stage the exact-minor Qt QPA package into the app that is actually signed.
# - 2026-08-30 — embed catalog-verified bootstrap runtime providers in the signed host bundle.
# - 2026-08-30 — gate WebGPU host routing on verified facade/provider exports in every runner.
# - 2026-08-30 — prepare locked MWG ABI inputs and stage validated optional GPU providers.
# - 2026-08-29 — require, sign and embed the VFS File Provider extension.
# - 2026-08-29 — require, sign and embed four one-app-group AOT runner slots.
# - 2026-08-28 — allow packaging tests to reuse existing Xcode products.

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TEAM="${MOSAIC_DEVELOPMENT_TEAM:-}"
IDENTITY="${MOSAIC_SIGN_IDENTITY:-}"
DEVICE="${1:-}"
IOS_BUILD_DIR="${MOSAIC_IOS_BUILD_DIR:-$ROOT/build-ios}"
CONFIGURATION="${MOSAIC_IOS_CONFIGURATION:-Debug}"
PROFILES_DIR="$HOME/Library/Developer/Xcode/UserData/Provisioning Profiles"
RUNNER_SLOTS=(0 1 2 3)
VFS_GROUP="group.dev.mosaic.vfs"
FILE_PROVIDER_BUNDLE_ID="dev.mosaic.Mobile.FileProvider"
GRAPHICS_DEPS_ROOT="$ROOT/.build/graphics-deps"
GRAPHICS_PROVIDER_ARGS=()
RUNTIME_CATALOG_URL="${MOSAIC_RUNTIME_CATALOG_URL:-https://github.com/CTRLZer0/Mosaic-Packages/releases/download/runtime-catalog/catalog.txt}"
RUNTIME_PROVIDER_CACHE_ROOT="${MOSAIC_RUNTIME_PROVIDER_CACHE_ROOT:-$ROOT/.build/runtime-provider-cache}"
QT_QPA_PACKAGE_ROOT="$IOS_BUILD_DIR/qt-qpa-package/MosaicQtQPA"
HOST_TOOLS_BUILD_DIR="${MOSAIC_HOST_TOOLS_BUILD_DIR:-$ROOT/build-host-tools}"
MOSAIC_TOOLCHAIN_ROOT="$ROOT/third_party/MosaicToolchain"
MOSAIC_COMPAT_AUDIT="$MOSAIC_TOOLCHAIN_ROOT/scripts/audit_guest_compatibility.py"
MOSAIC_SHIMGEN="$MOSAIC_TOOLCHAIN_ROOT/tools/shimgen/shimgen.py"
MOSAIC_COMPAT_BIN="$HOST_TOOLS_BUILD_DIR/tools/mosaic-compat/mosaic-compat"
MOSAIC_OBJC_ORACLE_BIN="$HOST_TOOLS_BUILD_DIR/tools/mosaic-objc-oracle/mosaic-objc-oracle"

if [ -n "${MOSAIC_ANGLE_PROVIDER:-}" ]; then
    GRAPHICS_PROVIDER_ARGS+=(--provider "angle=$MOSAIC_ANGLE_PROVIDER")
fi
if [ -n "${MOSAIC_MOLTENVK_PROVIDER:-}" ]; then
    GRAPHICS_PROVIDER_ARGS+=(--provider "moltenvk=$MOSAIC_MOLTENVK_PROVIDER")
elif [ -d "$ROOT/third_party/staged/MoltenVK.framework" ]; then
    GRAPHICS_PROVIDER_ARGS+=(--provider "moltenvk=$ROOT/third_party/staged/MoltenVK.framework")
fi
if [ -n "${MOSAIC_DAWN_PROVIDER:-}" ]; then
    GRAPHICS_PROVIDER_ARGS+=(--provider "dawn=$MOSAIC_DAWN_PROVIDER")
fi

cd "$ROOT"

# MosaicToolchain is an in-repository dependency and intentionally tracks the
# latest commit on origin/main. Never fall back to an external/local checkout.
git submodule sync -- third_party/MosaicToolchain >/dev/null
git submodule update --init --remote --checkout third_party/MosaicToolchain

# Signing/account identifiers are machine-local. Resolve them from the installed
# provisioning profile and keychain unless the caller explicitly overrides them.
if [ -z "$TEAM" ] || [ -z "$IDENTITY" ]; then
    SIGNING_CONTEXT="$(python3 "$ROOT/scripts/resolve_signing_context.py" --bundle-id dev.mosaic.Mobile --profiles-dir "$PROFILES_DIR")"
    RESOLVED_TEAM="$(printf '%s\n' "$SIGNING_CONTEXT" | sed -n '1p')"
    RESOLVED_IDENTITY="$(printf '%s\n' "$SIGNING_CONTEXT" | sed -n '2p')"
    TEAM="${TEAM:-$RESOLVED_TEAM}"
    IDENTITY="${IDENTITY:-$RESOLVED_IDENTITY}"
fi

# Catch stack-switch ABI regressions before building/installing the runners.
# This runs ordinary host-side calls only; no device/debugger/JIT is required.
python3 "$ROOT/scripts/test_guest_stack.py"

if [ "${MOSAIC_SKIP_STIKJIT_BUILD:-0}" != "1" ]; then
    "$ROOT/scripts/build_stikjit.sh"
fi

if [ "${MOSAIC_BOOTSTRAP_GRAPHICS_DEPS:-0}" = "1" ]; then
    python3 "$ROOT/tools/bootstrap_graphics_dependencies.py" \
        --root "$GRAPHICS_DEPS_ROOT" \
        --only webgpu_headers \
        --only vulkan_headers \
        --only volk
fi

# Generated ABI files must exist before XcodeGen resolves optional source paths.
# Preparation itself is strictly offline and re-verifies the bootstrapped Git SHA.
if [ -f "$GRAPHICS_DEPS_ROOT/state.json" ] &&
   [ -f "$GRAPHICS_DEPS_ROOT/webgpu_headers/webgpu.h" ]; then
    python3 "$ROOT/tools/prepare_graphics_facades.py" \
        --root "$ROOT" \
        --dependency-state "$GRAPHICS_DEPS_ROOT/state.json" \
        --webgpu
fi

if [ ! -d "$IOS_BUILD_DIR" ]; then
    cmake -B "$IOS_BUILD_DIR" -G Xcode \
        -DCMAKE_SYSTEM_NAME=iOS \
        -DCMAKE_OSX_SYSROOT=iphoneos \
        -DCMAKE_OSX_ARCHITECTURES=arm64 \
        -DCMAKE_OSX_DEPLOYMENT_TARGET=17.0 \
        -DMOSAIC_BUILD_TESTS=OFF \
        -DMOSAIC_BUILD_EXAMPLES=OFF \
        -DMOSAIC_BUILD_HOST_TOOLS=OFF \
        -DMOSAIC_TOOLCHAIN_SOURCE_DIR="$MOSAIC_TOOLCHAIN_ROOT" \
        -DMOSAIC_DEVELOPMENT_TEAM="$TEAM"
else
    cmake -B "$IOS_BUILD_DIR" \
        -DMOSAIC_TOOLCHAIN_SOURCE_DIR="$MOSAIC_TOOLCHAIN_ROOT" > /dev/null
fi

# The signed app always stages Qt facades from build-ios/qt-qpa-package. Keep
# that package tied to its source graph even when MOSAIC_SKIP_HOST_BUILD=1:
# otherwise an iterative device build can ship an old libqmosaic.dylib while
# the repository contains a newer input pump. The custom target is incremental,
# so an up-to-date package is a no-op and does not rebuild the mobile host.
cmake --build "$IOS_BUILD_DIR" \
    --target mosaic_qt_qpa_facades \
    --config "$CONFIGURATION"

GENERATED_SHIMS_DIR="$ROOT/ios/MosaicAOT/.build/generated-shims"
DEPENDENCY_ANALYSIS_CACHE_DIR="${MOSAIC_DEPENDENCY_ANALYSIS_CACHE_DIR:-$ROOT/.build/dependency-engine-cache}"
mkdir -p "$DEPENDENCY_ANALYSIS_CACHE_DIR"

# Provider identity is always exported by the Dependency Engine, even for a
# guest-independent build. Packaging therefore never falls back to a second
# hard-coded provider list and newly registered runtime facades are discoverable
# without editing the Xcode project or this script.
if [ ! -f "$HOST_TOOLS_BUILD_DIR/CMakeCache.txt" ]; then
    cmake -S "$ROOT" -B "$HOST_TOOLS_BUILD_DIR" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DMOSAIC_BUILD_TESTS=OFF \
        -DMOSAIC_BUILD_EXAMPLES=OFF \
        -DMOSAIC_BUILD_HOST_TOOLS=ON \
        -DMOSAIC_TOOLCHAIN_SOURCE_DIR="$MOSAIC_TOOLCHAIN_ROOT"
else
    cmake -S "$ROOT" -B "$HOST_TOOLS_BUILD_DIR" \
        -DMOSAIC_TOOLCHAIN_SOURCE_DIR="$MOSAIC_TOOLCHAIN_ROOT" >/dev/null
fi
cmake --build "$HOST_TOOLS_BUILD_DIR" --target mosaic_compat mosaic_objc_oracle >/dev/null
if [ ! -x "$MOSAIC_COMPAT_BIN" ]; then
    echo "Dependency Engine CLI missing: $MOSAIC_COMPAT_BIN" >&2
    exit 1
fi
mkdir -p "$GENERATED_SHIMS_DIR"
"$MOSAIC_COMPAT_BIN" registry --json > "$GENERATED_SHIMS_DIR/registry.json"

run_compat_audit() {
    local output="$1"
    shift
    local status
    set +e
    python3 "$MOSAIC_COMPAT_AUDIT" "$@" --output "$output"
    status=$?
    set -e
    if [ "$status" -eq 0 ]; then
        return 0
    fi
    # Exit 2 can mean a usable report with scanComplete=false (for example a
    # non-arm64 helper inside an otherwise arm64 guest).  Do not discard the
    # report or abort shim generation; hard parser/tool failures do not produce
    # a valid report and remain fatal.
    if [ "$status" -eq 2 ] && python3 - "$output" <<'PYAUDIT'
import json, pathlib, sys
p = pathlib.Path(sys.argv[1])
try:
    report = json.loads(p.read_text(encoding="utf-8"))
except (OSError, ValueError):
    raise SystemExit(1)
raise SystemExit(0 if report.get("scanComplete") is False and isinstance(report.get("imports"), list) else 1)
PYAUDIT
    then
        echo "warning: compatibility audit is incomplete but usable: $output" >&2
        return 0
    fi
    return "$status"
}

if [ -n "${MOSAIC_GUEST_APP:-}" ]; then
    if [ ! -e "$MOSAIC_GUEST_APP" ]; then
        echo "MOSAIC_GUEST_APP does not exist: $MOSAIC_GUEST_APP" >&2
        exit 1
    fi

    PREBUILD_AUDIT="$GENERATED_SHIMS_DIR/guest-compatibility.prebuild.json"
    GENERATED_EXPORT_ARGS=()
    PROVIDER_EXPORT_ARGS=()
    PROVIDER_EXPORT_MANIFEST="$GENERATED_SHIMS_DIR/provider-exports.json"
    SHIMGEN_ORACLE_ARGS=()

    # Provider-closure contracts are generated from the concrete artifacts that
    # packaging will force-load or re-export. This prevents shimgen from
    # shadowing a real backend merely because the facade does not exist yet at
    # prebuild-audit time.
    CURL_COMPAT_ARCHIVE="$ROOT/.build/runtime-curl/build/curl-build/lib/Release-iphoneos/libcurl.a"
    bash "$ROOT/scripts/build_opencl_loader_ios.sh" >/dev/null
    if [ ! -f "$CURL_COMPAT_ARCHIVE" ]; then
        MOSAIC_RUNTIME_WORK="$ROOT/.build/runtime-curl" bash "$ROOT/scripts/build_curl_runtime_ios.sh" >/dev/null
    fi
    PROVIDER_ARTIFACT_ARGS=(
        --provider "MCL=$ROOT/.build/opencl-icd-ios/libOpenCL.a"
        --provider "MCu=$CURL_COMPAT_ARCHIVE"
    )
    if [ -f "$ROOT/third_party/staged/MoltenVK.framework/MoltenVK" ]; then
        PROVIDER_ARTIFACT_ARGS+=(--provider "MVK=$ROOT/third_party/staged/MoltenVK.framework/MoltenVK")
    fi
    python3 "$ROOT/scripts/generate_provider_export_manifest.py" \
        "${PROVIDER_ARTIFACT_ARGS[@]}" --output "$PROVIDER_EXPORT_MANIFEST"
    PROVIDER_EXPORT_ARGS=(--provider-export-manifest "$PROVIDER_EXPORT_MANIFEST")
    if [ -x "$MOSAIC_OBJC_ORACLE_BIN" ]; then
        SHIMGEN_ORACLE_ARGS=(
            --data-oracle "$MOSAIC_OBJC_ORACLE_BIN"
            --probe-unknown-nsstring-provider MosaicAppKitCompat
        )
    fi
    if [ -f "$GENERATED_SHIMS_DIR/generated-exports.json" ]; then
        GENERATED_EXPORT_ARGS=(
            --ignore-generated-exports "$GENERATED_SHIMS_DIR/generated-exports.json"
        )
    fi
    if [ -n "${MOSAIC_PREBUILD_AUDIT:-}" ]; then
        if [ ! -f "$MOSAIC_PREBUILD_AUDIT" ]; then
            echo "MOSAIC_PREBUILD_AUDIT does not exist: $MOSAIC_PREBUILD_AUDIT" >&2
            exit 1
        fi
        cp "$MOSAIC_PREBUILD_AUDIT" "$PREBUILD_AUDIT"
        echo "Dependency Engine: riuso audit prebuild validato $MOSAIC_PREBUILD_AUDIT"
    else
        run_compat_audit "$PREBUILD_AUDIT" \
            "$MOSAIC_GUEST_APP" \
            --shim-root "$ROOT/ios/MosaicAOT/.build/sym/${CONFIGURATION}-iphoneos" \
            --registry "$GENERATED_SHIMS_DIR/registry.json" \
            --cache-dir "$DEPENDENCY_ANALYSIS_CACHE_DIR" \
            "${GENERATED_EXPORT_ARGS[@]}" \
            "${PROVIDER_EXPORT_ARGS[@]}"
    fi
    python3 "$MOSAIC_SHIMGEN" \
        --diff "$PREBUILD_AUDIT" \
        --out-dir "$GENERATED_SHIMS_DIR" \
        --existing-source "$ROOT/src/compatibility/shims/ios" \
        "${SHIMGEN_ORACLE_ARGS[@]}"
else
    python3 "$MOSAIC_SHIMGEN" \
        --empty \
        --out-dir "$GENERATED_SHIMS_DIR" \
        --existing-source "$ROOT/src/compatibility/shims/ios"
fi

if [ "${MOSAIC_SKIP_HOST_BUILD:-0}" = "1" ]; then
    echo "MOSAIC_SKIP_HOST_BUILD=1: riuso mosaic_mobile_host già compilato (Qt QPA verificato/aggiornato)."
else
    xcodebuild -project "$IOS_BUILD_DIR/Mosaic.xcodeproj" \
        -target mosaic_mobile_host \
        -configuration "$CONFIGURATION" \
        -sdk iphoneos \
        CODE_SIGNING_ALLOWED=NO \
        -allowProvisioningUpdates \
        -allowProvisioningDeviceRegistration build
fi

# Four independently signed extension identities are mandatory for safe
# concurrency. They share source/framework targets, but each product receives
# exactly one slot app-group entitlement.
(cd ios/MosaicAOT && xcodegen generate --spec project.yml > /dev/null)
if [ "${MOSAIC_SKIP_AOT_BUILD:-0}" = "1" ]; then
    echo "MOSAIC_SKIP_AOT_BUILD=1: riuso i quattro MosaicAOTSlotN.appex già compilati."
else
    for slot in "${RUNNER_SLOTS[@]}"; do
        xcodebuild -project ios/MosaicAOT/MosaicAOT.xcodeproj \
            -target "MosaicAOTSlot${slot}" \
            -configuration "$CONFIGURATION" \
            -sdk iphoneos \
            CODE_SIGNING_ALLOWED=NO \
            SYMROOT="$(pwd)/ios/MosaicAOT/.build/sym" \
            OBJROOT="$(pwd)/ios/MosaicAOT/.build/obj" build
    done
fi

# The pre-generation audit intentionally distrusts previous guest-generated exports.
# Once the AOT frameworks have been rebuilt, publish an authoritative report from
# the actual binaries that will be packaged so status=mosaic always means dyld can
# reach the symbol in this build.
if [ -n "${MOSAIC_GUEST_APP:-}" ]; then
    if [ "${MOSAIC_SKIP_POSTBUILD_AUDIT:-0}" = "1" ]; then
        echo "MOSAIC_SKIP_POSTBUILD_AUDIT=1: checkpoint audit completo rinviato; verificare gli export firmati prima del device run."
    else
        run_compat_audit "$GENERATED_SHIMS_DIR/guest-compatibility.json" \
            "$MOSAIC_GUEST_APP" \
            --shim-root "$ROOT/ios/MosaicAOT/.build/sym/${CONFIGURATION}-iphoneos" \
            --registry "$GENERATED_SHIMS_DIR/registry.json" \
            --cache-dir "$DEPENDENCY_ANALYSIS_CACHE_DIR" \
            "${PROVIDER_EXPORT_ARGS[@]}"
    fi
fi

# Mosaic Drive is a separate, cold, nonreplicated File Provider. It receives
# only group.dev.mosaic.vfs and cannot see any runner group or the host's
# private Documents container.
(cd ios/MosaicFileProvider && xcodegen generate --spec project.yml > /dev/null)
if [ "${MOSAIC_SKIP_FILE_PROVIDER_BUILD:-0}" = "1" ]; then
    echo "MOSAIC_SKIP_FILE_PROVIDER_BUILD=1: riuso MosaicFileProvider.appex già compilata."
else
    xcodebuild -project ios/MosaicFileProvider/MosaicFileProvider.xcodeproj \
        -target MosaicFileProvider \
        -configuration "$CONFIGURATION" \
        -sdk iphoneos \
        CODE_SIGNING_ALLOWED=NO \
        SYMROOT="$(pwd)/ios/MosaicFileProvider/.build/sym" \
        OBJROOT="$(pwd)/ios/MosaicFileProvider/.build/obj" build
fi

materialize_entitlements() {
    local source="$1" bundle_id="$2" output="$3"
    python3 - "$source" "$bundle_id" "$TEAM" "$output" <<'PY'
import plistlib
import sys
source, bundle_id, team, output = sys.argv[1:]
with open(source, "rb") as handle:
    entitlements = plistlib.load(handle)
entitlements["application-identifier"] = f"{team}.{bundle_id}"
entitlements["com.apple.developer.team-identifier"] = team
with open(output, "wb") as handle:
    plistlib.dump(entitlements, handle, sort_keys=False)
PY
}

latest_profile() {
    for f in "$PROFILES_DIR"/*.mobileprovision; do
        [ -f "$f" ] || continue
        security cms -D -i "$f" 2>/dev/null > /tmp/mosaic-profile-check.plist || continue
        local app_id
        app_id=$(/usr/libexec/PlistBuddy -c 'Print :Entitlements:application-identifier' /tmp/mosaic-profile-check.plist 2>/dev/null || true)
        if [ "$app_id" = "${TEAM}.$1" ]; then
            echo "$f"
            return 0
        fi
    done
    echo "Nessun profilo per $1: genera il provisioning profile con Xcode/-allowProvisioningUpdates." >&2
    return 1
}

require_profile_group() {
    local profile="$1" group="$2" label="$3"
    security cms -D -i "$profile" 2>/dev/null > /tmp/mosaic-profile-groups.plist || {
        echo "$label: provisioning profile non decodificabile." >&2
        exit 1
    }
    if ! /usr/libexec/PlistBuddy -c 'Print :Entitlements:com.apple.security.application-groups' \
        /tmp/mosaic-profile-groups.plist 2>/dev/null | grep -Fq "$group"; then
        echo "$label: il provisioning profile non contiene l'app-group $group." >&2
        exit 1
    fi
}

require_profile_get_task_allow() {
    local profile="$1" label="$2"
    security cms -D -i "$profile" 2>/dev/null > /tmp/mosaic-profile-entitlements.plist || {
        echo "$label: provisioning profile non decodificabile." >&2
        exit 1
    }
    local allowed
    allowed=$(/usr/libexec/PlistBuddy -c 'Print :Entitlements:get-task-allow' \
        /tmp/mosaic-profile-entitlements.plist 2>/dev/null || true)
    if [ "$allowed" != "true" ]; then
        echo "$label: il provisioning profile non abilita get-task-allow, necessario al caricamento AOT." >&2
        exit 1
    fi
}

OUT_APP="/tmp/MosaicMobile.app"
RUNNER_TMP_ROOT="/tmp/MosaicRunnerSlots"
FILE_PROVIDER_SOURCE="ios/MosaicFileProvider/.build/sym/${CONFIGURATION}-iphoneos/MosaicFileProvider.appex"
FILE_PROVIDER_TMP="/tmp/MosaicFileProvider.appex"
HOST_APP_SOURCE="${MOSAIC_HOST_PRODUCT:-$IOS_BUILD_DIR/apps/mobile-host/${CONFIGURATION}-iphoneos/MosaicMobile.app}"
rm -rf "$OUT_APP" "$RUNNER_TMP_ROOT" "$FILE_PROVIDER_TMP"
mkdir -p "$RUNNER_TMP_ROOT"
if [ ! -d "$HOST_APP_SOURCE" ]; then
    echo "Prodotto host assente: $HOST_APP_SOURCE" >&2
    exit 1
fi
cp -R "$HOST_APP_SOURCE" "$OUT_APP"

# Rust/OpenSSL-style CLI runtimes cannot enumerate iPadOS system trust anchors:
# Security.framework explicitly does not expose SecTrustCopyAnchorCertificates
# on iOS. Export the Apple system roots from the macOS build host into the
# signed app bundle so Mosaic can expose a normal PEM trust store to guests.
TRUST_BUNDLE_DIR="$OUT_APP/Mosaic/Trust"
TRUST_BUNDLE="$TRUST_BUNDLE_DIR/apple-system-roots.pem"
mkdir -p "$TRUST_BUNDLE_DIR"
if ! security find-certificate -a -p \
    /System/Library/Keychains/SystemRootCertificates.keychain > "$TRUST_BUNDLE"; then
    echo "Impossibile esportare il trust store Apple per le CLI." >&2
    exit 1
fi
TRUST_ROOT_COUNT="$(grep -c 'BEGIN CERTIFICATE' "$TRUST_BUNDLE" || true)"
if ! [[ "$TRUST_ROOT_COUNT" =~ ^[1-9][0-9]*$ ]]; then
    echo "Trust store Apple vuoto o non valido: $TRUST_BUNDLE" >&2
    exit 1
fi
echo "Trust store CLI incorporato: $TRUST_ROOT_COUNT root certificate"

mkdir -p "$OUT_APP/Frameworks"
rm -rf "$OUT_APP/Frameworks/StikJIT.framework"
cp -R "$ROOT/third_party/staged/StikJIT.framework" "$OUT_APP/Frameworks/StikJIT.framework"

# Stage into the exact bundle this script signs. The stager prefers Xcode's
# TARGET_BUILD_DIR/WRAPPER_NAME when invoked as a POST_BUILD command and uses
# this explicit app path for the standalone packaging workflow.
python3 "$ROOT/scripts/stage_qt_qpa_bundle.py" \
    --package "$QT_QPA_PACKAGE_ROOT" \
    --app "$OUT_APP"
if [ ! -f "$OUT_APP/MosaicQtQPA/manifest.json" ]; then
    echo "Qt QPA non incorporato nella root iOS del bundle: $OUT_APP/MosaicQtQPA" >&2
    exit 1
fi
RUNTIME_PROVIDER_ROOT="$OUT_APP/Mosaic/RuntimeProviders"
if [ "${MOSAIC_SKIP_RUNTIME_PROVIDER_STAGING:-0}" = "1" ]; then
    # The XEC-only diagnostic host does not load runtime providers. This
    # opt-out keeps the benchmark runnable when the external catalog is
    # unavailable; normal packaging remains fail-closed by default.
    mkdir -p "$RUNTIME_PROVIDER_ROOT"
    echo "MOSAIC_SKIP_RUNTIME_PROVIDER_STAGING=1: runtime providers non inclusi."
else
    if ! python3 "$ROOT/scripts/stage_runtime_providers.py" \
        --host-app "$OUT_APP" \
        --catalog-url "$RUNTIME_CATALOG_URL" \
        --cache-dir "$RUNTIME_PROVIDER_CACHE_ROOT"; then
        echo "Catalogo runtime senza archive-tools: uso il builder in-repo per il bootstrap completo." >&2
        rm -rf "$RUNTIME_PROVIDER_ROOT"
        python3 "$ROOT/scripts/stage_runtime_providers.py" \
            --host-app "$OUT_APP" \
            --catalog-url "$RUNTIME_CATALOG_URL" \
            --cache-dir "$RUNTIME_PROVIDER_CACHE_ROOT" \
            --package-id org.mosaic.runtime.curl \
            --package-id org.mosaic.runtime.posix-tools \
            --package-id org.mosaic.runtime.posix-shell

        archive_package_info="$(/bin/bash "$ROOT/scripts/build_catalog_package.sh" archive-tools)"
        archive_zip="$(printf '%s\n' "$archive_package_info" | sed -n 's/^MOSAIC_PACKAGE_FILE=//p' | tail -n 1)"
        archive_version="$(printf '%s\n' "$archive_package_info" | sed -n 's/^MOSAIC_PACKAGE_VERSION=//p' | tail -n 1)"
        if [ -z "$archive_zip" ] || [ -z "$archive_version" ] || [ ! -f "$archive_zip" ]; then
            echo "Build locale archive-tools non valida." >&2
            exit 1
        fi
        archive_destination="$RUNTIME_PROVIDER_ROOT/org.mosaic.runtime.archive-tools"
        rm -rf "$archive_destination"
        mkdir -p "$archive_destination"
        /usr/bin/unzip -q "$archive_zip" -d "$archive_destination"
        archive_sha256="$(shasum -a 256 "$archive_zip" | awk '{print $1}')"
        archive_size="$(stat -f '%z' "$archive_zip")"
        cat > "$archive_destination/manifest.txt" <<EOF
 schema=1
 id=org.mosaic.runtime.archive-tools
 name=Archive Tools
 summary=tar, unzip, gzip and gunzip for archives and downloaded packages.
 kind=tool
 category=utility
 audience=all
 channel=stable
 version=$archive_version
 provider_abi=1
 minimum_mosaic_abi=1
 bootstrap=true
 auto_update=true
 depends=
 commands=tar,unzip,gzip,gunzip
 [[artifact]]
 platform=ios
 arch=arm64
 url=https://github.com/CTRLZer0/Mosaic-Packages/releases/download/runtime-catalog/$(basename "$archive_zip")
 sha256=$archive_sha256
 entry=lib/ArchiveToolsProvider.dylib
 symbol=mosaic_runtime_provider_v1
 size=$archive_size
EOF
        sed -i '' 's/^ //' "$archive_destination/manifest.txt"
        echo "Provider runtime incorporato dal builder locale: org.mosaic.runtime.archive-tools $archive_version"
    fi
fi

for slot in "${RUNNER_SLOTS[@]}"; do
    source_appex="ios/MosaicAOT/.build/sym/${CONFIGURATION}-iphoneos/MosaicAOTSlot${slot}.appex"
    if [ ! -d "$source_appex" ]; then
        echo "Prodotto runner Slot${slot} assente: $source_appex" >&2
        exit 1
    fi
    cp -R "$source_appex" "$RUNNER_TMP_ROOT/MosaicAOTSlot${slot}.appex"
done
if [ ! -d "$FILE_PROVIDER_SOURCE" ]; then
    echo "Prodotto File Provider assente: $FILE_PROVIDER_SOURCE" >&2
    exit 1
fi
cp -R "$FILE_PROVIDER_SOURCE" "$FILE_PROVIDER_TMP"

GRAPHICS_RUNNER_ARGS=()
for slot in "${RUNNER_SLOTS[@]}"; do
    GRAPHICS_RUNNER_ARGS+=(--runner "$RUNNER_TMP_ROOT/MosaicAOTSlot${slot}.appex")
done
if [ "${#GRAPHICS_PROVIDER_ARGS[@]}" -gt 0 ]; then
    python3 "$ROOT/tools/stage_graphics_providers.py" \
        "${GRAPHICS_PROVIDER_ARGS[@]}" \
        "${GRAPHICS_RUNNER_ARGS[@]}"
fi

# Route gates are derived from what will actually ship, not from requested
# providers or generated-source presence. The resulting Info.plist fact is
# covered by the final host code signature and consumed before Mach-O patching.
python3 "$ROOT/tools/configure_packaged_graphics.py" \
    --host-app "$OUT_APP" \
    "${GRAPHICS_RUNNER_ARGS[@]}"

xattr -cr "$OUT_APP" "$RUNNER_TMP_ROOT" "$FILE_PROVIDER_TMP"

SDK_VERSION="$(xcrun --sdk iphoneos --show-sdk-version)"
SDK_PATH="$(xcrun --sdk iphoneos --show-sdk-path)"
CLI_TRAMPOLINE_DIR="$OUT_APP/Mosaic/CLI"
CLI_TRAMPOLINE="$CLI_TRAMPOLINE_DIR/MosaicCLITrampoline"
mkdir -p "$CLI_TRAMPOLINE_DIR"
xcrun --sdk iphoneos clang++ -std=c++20 -fobjc-arc -arch arm64 \
    -isysroot "$SDK_PATH" -miphoneos-version-min=17.4 \
    -I "$ROOT/src/compatibility/shims/ios/system" \
    -I "$ROOT/src/runtime/include" \
    "$ROOT/apps/mobile-host/src/terminal/system/MosaicCLITrampoline.mm" \
    -framework Foundation -o "$CLI_TRAMPOLINE"
if [ ! -f "$CLI_TRAMPOLINE" ]; then
    echo "CLI trampoline non generato: $CLI_TRAMPOLINE" >&2
    exit 1
fi
VFS_ARCHIVE="$IOS_BUILD_DIR/src/vfs/${CONFIGURATION}-iphoneos/libmosaic_vfs.a"
CORE_ARCHIVE="$IOS_BUILD_DIR/src/core/${CONFIGURATION}-iphoneos/libmosaic_core.a"
cmake --build "$IOS_BUILD_DIR" --target mosaic_vfs mosaic_core --config "$CONFIGURATION" >/dev/null
if [ ! -f "$VFS_ARCHIVE" ]; then
    echo "mosaic_vfs archive missing: $VFS_ARCHIVE" >&2
    exit 1
fi
if [ ! -f "$CORE_ARCHIVE" ]; then
    echo "mosaic_core archive missing: $CORE_ARCHIVE" >&2
    exit 1
fi
printf 'static int mosaic_alias_dummy;\n' > /tmp/mosaic_alias_dummy.c
xcrun clang -x c -c -isysroot "$SDK_PATH" -arch arm64 \
    -miphoneos-version-min=17.4 \
    /tmp/mosaic_alias_dummy.c -o /tmp/mosaic_alias_dummy.o
xcrun clang -fobjc-arc -c -isysroot "$SDK_PATH" -arch arm64 \
    -miphoneos-version-min=17.4 \
    "$ROOT/src/compatibility/shims/ios/graphics/MosaicColorSyncCompat.m" \
    -o /tmp/mosaic_colorsync_compat.o
xcrun clang -fobjc-arc -x objective-c -c -isysroot "$SDK_PATH" -arch arm64 \
    -miphoneos-version-min=17.4 \
    "$ROOT/src/compatibility/shims/ios/appkit/MosaicCoreServicesIconCompat.c" \
    -o /tmp/mosaic_core_services_icon_compat.o
xcrun clang -x c -c -isysroot "$SDK_PATH" -arch arm64 \
    -miphoneos-version-min=17.4 \
    "$ROOT/src/compatibility/shims/ios/appkit/MosaicUniversalAccessCompat.c" \
    -o /tmp/mosaic_universal_access_compat.o
xcrun clang -x c -c -isysroot "$SDK_PATH" -arch arm64 \
    -miphoneos-version-min=17.4 \
    "$ROOT/src/compatibility/shims/ios/appkit/MosaicAppleSystemInfoCompat.c" \
    -o /tmp/mosaic_apple_system_info_compat.o
xcrun clang -x c -c -isysroot "$SDK_PATH" -arch arm64 \
    -miphoneos-version-min=17.4 \
    "$ROOT/src/compatibility/shims/ios/appkit/MosaicAssertionServicesCompat.c" \
    -o /tmp/mosaic_assertion_services_compat.o
xcrun clang -x c -c -isysroot "$SDK_PATH" -arch arm64 \
    -miphoneos-version-min=17.4 \
    "$ROOT/src/compatibility/shims/ios/appkit/MosaicLoginCompat.c" \
    -o /tmp/mosaic_login_compat.o
xcrun clang -x c -c -isysroot "$SDK_PATH" -arch arm64 \
    -miphoneos-version-min=17.4 \
    "$ROOT/src/compatibility/shims/ios/system/MosaicSoftLinkingCompat.c" \
    -o /tmp/mosaic_soft_linking_compat.o
xcrun clang -x c -c -isysroot "$SDK_PATH" -arch arm64 \
    -miphoneos-version-min=17.4 \
    "$ROOT/src/compatibility/shims/ios/system/MosaicRemoteServiceDiscoveryCompat.c" \
    -o /tmp/mosaic_remote_service_discovery_compat.o
xcrun clang -fobjc-arc -c -isysroot "$SDK_PATH" -arch arm64 \
    -miphoneos-version-min=17.4 \
    "$ROOT/src/compatibility/shims/ios/appkit/MosaicAssetCacheServicesCompat.m" \
    -o /tmp/mosaic_asset_cache_services_compat.o
xcrun clang -fobjc-arc -fblocks -c -isysroot "$SDK_PATH" -arch arm64 \
    -miphoneos-version-min=17.4 \
    "$ROOT/src/compatibility/shims/ios/appkit/MosaicCoreAnalyticsCompat.m" \
    -o /tmp/mosaic_core_analytics_compat.o
xcrun clang -fobjc-arc -fblocks -c -isysroot "$SDK_PATH" -arch arm64 \
    -miphoneos-version-min=17.4 \
    "$ROOT/src/compatibility/shims/ios/appkit/MosaicMobileAssetCompat.m" \
    -o /tmp/mosaic_mobile_asset_compat.o
xcrun clang -fobjc-arc -c -isysroot "$SDK_PATH" -arch arm64 \
    -miphoneos-version-min=17.4 \
    "$ROOT/src/compatibility/shims/ios/appkit/MosaicSecurityFoundationCompat.m" \
    -o /tmp/mosaic_security_foundation_compat.o
xcrun clang -fobjc-arc -fblocks -c -isysroot "$SDK_PATH" -arch arm64 \
    -miphoneos-version-min=17.4 \
    "$ROOT/src/compatibility/shims/ios/security/MosaicSecurityCompat.m" \
    -o /tmp/mosaic_security_compat.o
xcrun clang -fobjc-arc -fblocks -c -isysroot "$SDK_PATH" -arch arm64 \
    -miphoneos-version-min=17.4 \
    "$ROOT/src/compatibility/shims/ios/foundation/MosaicFoundationXMLCompat.m" \
    -o /tmp/mosaic_foundation_xml_compat.o
xcrun clang -fobjc-arc -c -isysroot "$SDK_PATH" -arch arm64 \
    -miphoneos-version-min=17.4 \
    "$ROOT/src/compatibility/shims/ios/foundation/MosaicFoundationDesktopCompat.m" \
    -o /tmp/mosaic_foundation_desktop_compat.o
xcrun swiftc -target arm64-apple-ios17.4 -sdk "$SDK_PATH" -parse-as-library \
    -emit-object -module-name MosaicFoundationSwiftCompat \
    -module-abi-name Foundation \
    -import-objc-header "$ROOT/src/compatibility/shims/ios/foundation/MosaicFoundationSwiftCompatBridge.h" \
    "$ROOT/src/compatibility/shims/ios/foundation/MosaicFoundationSwiftCompat.swift" \
    -o /tmp/mosaic_foundation_swift_compat.o
xcrun ld -r -arch arm64 \
    -o /tmp/mosaic_foundation_compat.o \
    /tmp/mosaic_foundation_xml_compat.o \
    /tmp/mosaic_foundation_desktop_compat.o \
    /tmp/mosaic_foundation_swift_compat.o
xcrun clang++ -x objective-c++ -std=c++20 -c -isysroot "$SDK_PATH" -arch arm64 \
    -miphoneos-version-min=17.4 \
    -I "$ROOT/src/vfs/include" \
    "$ROOT/src/compatibility/shims/ios/appkit/MosaicDiskImagesCompat.mm" \
    -o /tmp/mosaic_disk_images_compat.o

make_reexport_alias() {
    local alias="$1" provider="$2" bundle_identifier="${3:-dev.mosaic.Mobile.Alias.$1}"
    local install_name="${4:-@rpath/$alias.framework/$alias}"
    local extra_object="${5:-}"
    local extra_framework="${6:-}"
    local extra_linker_args=()
    if (( $# > 6 )); then
        extra_linker_args=("${@:7}")
    fi
    local dir="$APPEX_OUT/Frameworks/$alias.framework"
    local alias_objects=(/tmp/mosaic_alias_dummy.o)
    if [ -n "$extra_object" ]; then
        alias_objects+=("$extra_object")
    fi

    # shimgen names its source after the Dependency Engine runtimeProvider. Any
    # alias facade therefore picks up safe generated exports automatically; no
    # provider-specific build-script branch is required when the registry grows.
    local generated_source="$GENERATED_SHIMS_DIR/$alias.generated.m"
    local generated_object=""
    if [ -f "$generated_source" ] &&
       ! grep -q "No ABI-safe generated symbols" "$generated_source"; then
        generated_object="/tmp/mosaic_generated_${alias}.o"
        xcrun clang -fobjc-arc -fblocks -x objective-c -c \
            -isysroot "$SDK_PATH" -arch arm64 \
            -miphoneos-version-min=17.4 \
            "$generated_source" -o "$generated_object"
        alias_objects+=("$generated_object")
    fi
    rm -rf "$dir"
    mkdir -p "$dir"
    local linker_command=(
        xcrun ld -dylib -arch arm64 -platform_version ios 17.4 "$SDK_VERSION"
        -not_for_dyld_shared_cache
        -syslibroot "$SDK_PATH"
        -F "$APPEX_OUT/Frameworks"
        -install_name "$install_name"
    )
    if [ -n "$provider" ]; then
        linker_command+=(-reexport_framework "$provider")
    else
        # A presence-only dylib still needs the platform runtime to satisfy
        # ld's dylib contract, but deliberately exports/re-exports no API.
        linker_command+=(-lSystem)
    fi
    if [ -n "$extra_framework" ]; then
        linker_command+=(-framework "$extra_framework")
    fi
    if [ -n "$extra_object" ] || [ -n "$generated_object" ]; then
        # Facades containing executable compatibility code need the platform C
        # runtime (stack protector, memcpy, etc.), not just their re-export.
        linker_command+=(-lSystem)
    fi
    if [ -n "$generated_object" ]; then
        linker_command+=(-framework Foundation -lobjc)
    fi
    linker_command+=(-o "$dir/$alias" "${alias_objects[@]}")
    if (( ${#extra_linker_args[@]} > 0 )); then
        linker_command+=("${extra_linker_args[@]}")
    fi
    "${linker_command[@]}"
    plutil -create xml1 "$dir/Info.plist"
    plutil -insert CFBundleExecutable -string "$alias" "$dir/Info.plist"
    plutil -insert CFBundleIdentifier -string "$bundle_identifier" "$dir/Info.plist"
    plutil -insert CFBundlePackageType -string FMWK "$dir/Info.plist"
    plutil -insert CFBundleShortVersionString -string 1.0 "$dir/Info.plist"
    plutil -insert CFBundleVersion -string 1 "$dir/Info.plist"
}

prepare_swift_runtime_aliases() {
    while IFS=$'\t' read -r component runtime_provider; do
        [ -n "$component" ] || continue
        [ -n "$runtime_provider" ] || continue

        local c_source="$ROOT/src/compatibility/shims/ios/swift/$runtime_provider.c"
        local swift_source="$ROOT/src/compatibility/shims/ios/swift/$runtime_provider.swift"
        local object=""
        local c_object=""
        local swift_object=""
        if [ -f "$c_source" ]; then
            c_object="/tmp/mosaic_${runtime_provider}_c.o"
            xcrun clang -c -isysroot "$SDK_PATH" -arch arm64 \
                -miphoneos-version-min=17.4 "$c_source" -o "$c_object"
            object="$c_object"
        fi
        if [ -f "$swift_source" ]; then
            local swift_module_abi="${component#libswift}"
            swift_object="/tmp/mosaic_${runtime_provider}_swift.o"
            xcrun swiftc -target arm64-apple-ios17.4 -sdk "$SDK_PATH" -parse-as-library \
                -emit-object -module-name "Mosaic${swift_module_abi}Compat" \
                -module-abi-name "$swift_module_abi" \
                "$swift_source" -o "$swift_object"
            if [ -n "$object" ]; then
                local combined_object="/tmp/mosaic_${runtime_provider}.o"
                xcrun ld -r -arch arm64 -o "$combined_object" "$object" "$swift_object"
                object="$combined_object"
            else
                object="$swift_object"
            fi
        fi

        local swift_library="${component#lib}"
        make_reexport_alias "$runtime_provider" "" \
            "dev.mosaic.Mobile.Alias.$runtime_provider" \
            "@rpath/$runtime_provider.framework/$runtime_provider" \
            "$object" "" \
            -L "$SDK_PATH/usr/lib/swift" "-reexport-l$swift_library"
    done < <(python3 - "$GENERATED_SHIMS_DIR/registry.json" <<'PYREG'
import json
import sys
for entry in json.load(open(sys.argv[1], encoding="utf-8")):
    if entry.get("category") != "swift-runtime":
        continue
    component = str(entry.get("component", ""))
    provider = str(entry.get("runtimeProvider", ""))
    if component and provider:
        print(f"{component}\t{provider}")
PYREG
    )
}

prepare_runner_aliases() {
    if [ -f "$APPEX_OUT/Frameworks/MoltenVK.framework/MoltenVK" ]; then
        # Preserve Mosaic's instance/device bookkeeping and re-export every
        # remaining public Vulkan entry point from the real iOS implementation.
        make_reexport_alias MVK MoltenVK dev.mosaic.Mobile.MosaicVulkanCompat \
            "@rpath/MVK.framework/MVK" /tmp/mosaic_vulkan_compat.o MGR
    fi
    make_reexport_alias MVT VideoToolbox dev.mosaic.Mobile.Alias.MVT \
        "@rpath/MVT.framework/MVT" /tmp/mosaic_videotoolbox_compat.o
    # Use the upstream iOS library, without curl's CLI entry point or its path
    # interposers. The registry owns the guest install-name mapping.
    make_reexport_alias MCu "" dev.mosaic.Mobile.Alias.MCu \
        "@rpath/MCu.framework/MCu" "" "" \
        -force_load "$CURL_COMPAT_ARCHIVE" -framework Security -framework CoreFoundation \
        -exported_symbol "_curl_*" -compatibility_version 13.0.0 -current_version 13.0.0
    make_reexport_alias MCL "" dev.mosaic.Mobile.Alias.MCL \
        "@rpath/MCL.framework/MCL" "" "" \
        -force_load "$ROOT/.build/opencl-icd-ios/libOpenCL.a" -exported_symbol "_cl*" \
        -compatibility_version 1.0.0 -current_version 1.0.0
    cp "$ROOT/.build/runtime-curl/curl/COPYING" "$APPEX_OUT/Frameworks/MCu.framework/LICENSE.txt"
    cp "$ROOT/.build/opencl-icd-loader/LICENSE" "$APPEX_OUT/Frameworks/MCL.framework/LICENSE.txt"
    for alias in M0 M1 M2 M3 M4 M5 M6 M7 M8 M9 MA MB MD MDM MIS MOA MPK MQL MSP MSC MVB ME MF MG MJ MK; do
        if [ "$alias" = M2 ]; then
            continue
        fi
        if [ "$alias" = M4 ]; then
            # M4 owns the DiskArbitration fallback ABI directly. Keep DA symbols
            # out of MC so provider boundaries match the Dependency Engine.
            continue
        elif [ "$alias" = M5 ]; then
            # M5 owns ForceFeedback directly; never replace it with an MC alias.
            continue
        elif [ "$alias" = M6 ]; then
            # M6 owns IOBluetooth class/function fallbacks directly.
            continue
        elif [ "$alias" = M8 ]; then
            # M8 is an authoritative Xcode target, not an MC alias. Its GL/CGL
            # exports must stay scoped to the canonical OpenGL.framework facade.
            continue
        elif [ "$alias" = ME ]; then
            # ME is the canonical libcups.2 target. Do not overwrite its CUPS,
            # HTTP and IPP exports with a generic re-export of MC.
            continue
        elif [ "$alias" = MDM ]; then
            # MDM is an authoritative DiskManagement provider target.
            continue
        elif [ "$alias" = MIS ]; then
            # MIS is an authoritative IconServices provider target.
            continue
        elif [ "$alias" = MOA ]; then
            # MOA is an authoritative OSAnalytics provider target.
            continue
        elif [ "$alias" = MPK ]; then
            # MPK is an authoritative PackageKit provider target.
            continue
        elif [ "$alias" = MQL ]; then
            # MQL is an authoritative QuickLookUI provider target.
            continue
        elif [ "$alias" = MSP ]; then
            # MSP is an authoritative SignpostSupport provider target.
            continue
        elif [ "$alias" = MVB ]; then
            # MVB is an authoritative ViewBridge provider target.
            continue
        elif [ "$alias" = M1 ]; then
            # M1 now owns the ApplicationServices fallback ABI as an Xcode target.
            continue
        elif [ "$alias" = M3 ]; then
            # M3 owns CoreWLAN directly.
            continue
        elif [ "$alias" = M7 ]; then
            # M7 owns OpenDirectory directly.
            continue
        elif [ "$alias" = MA ]; then
            # MA owns ScreenCaptureKit directly.
            continue
        elif [ "$alias" = MB ]; then
            # MB owns SecurityInterface directly.
            continue
        elif [ "$alias" = MD ]; then
            # MD owns ServiceManagement directly.
            continue
        elif [ "$alias" = MJ ]; then
            make_reexport_alias "$alias" CoreServices "dev.mosaic.Mobile.Alias.$alias" \
                "@rpath/$alias.framework/$alias" \
                /tmp/mosaic_core_services_icon_compat.o CoreFoundation \
                -reexport_framework MC -reexport-lSystem -lobjc
        else
            make_reexport_alias "$alias" MC
        fi
    done

    # Presence-only facade: Xcode 27's DVTUserInterfaceKit loads FeatureFlags
    # but imports no symbols from it, so keep this namespace intentionally empty.
    make_reexport_alias MFF "" dev.mosaic.Mobile.Alias.MFF

    make_reexport_alias MDT "" dev.mosaic.Mobile.Alias.MDT

    # Presence-only facade: consumers may carry ArgumentParserInternal as a strong
    # image dependency while importing no ABI from it.
    make_reexport_alias MAP "" dev.mosaic.Mobile.Alias.MAP
    # Presence-only: DVTDeviceKit carries AuthKitUI as a strong image
    # dependency but imports no ABI from it; AuthKit itself remains native.
    make_reexport_alias MAKU "" dev.mosaic.Mobile.Alias.MAKU

    make_reexport_alias MLOGIN "" dev.mosaic.Mobile.Alias.MLOGIN \
        "@rpath/MLOGIN.framework/MLOGIN" \
        /tmp/mosaic_login_compat.o

    make_reexport_alias MSL "" dev.mosaic.Mobile.Alias.MSL \
        "@rpath/MSL.framework/MSL" \
        /tmp/mosaic_soft_linking_compat.o

    make_reexport_alias MRS "" dev.mosaic.Mobile.Alias.MRS \
        "@rpath/MRS.framework/MRS" \
        /tmp/mosaic_remote_service_discovery_compat.o

    make_reexport_alias MUA "" dev.mosaic.Mobile.Alias.MUA \
        "@rpath/MUA.framework/MUA" \
        /tmp/mosaic_universal_access_compat.o

    make_reexport_alias MASI "" dev.mosaic.Mobile.Alias.MASI \
        "@rpath/MASI.framework/MASI" \
        /tmp/mosaic_apple_system_info_compat.o CoreFoundation

    make_reexport_alias MARS "" dev.mosaic.Mobile.Alias.MARS \
        "@rpath/MARS.framework/MARS" \
        /tmp/mosaic_assertion_services_compat.o CoreFoundation

    make_reexport_alias MACS "" dev.mosaic.Mobile.Alias.MACS \
        "@rpath/MACS.framework/MACS" \
        /tmp/mosaic_asset_cache_services_compat.o Foundation

    make_reexport_alias MCAN "" dev.mosaic.Mobile.Alias.MCAN \
        "@rpath/MCAN.framework/MCAN" \
        /tmp/mosaic_core_analytics_compat.o Foundation

    make_reexport_alias MMA "" dev.mosaic.Mobile.Alias.MMA \
        "@rpath/MMA.framework/MMA" \
        /tmp/mosaic_mobile_asset_compat.o Foundation

    make_reexport_alias MSF "" dev.mosaic.Mobile.Alias.MSF \
        "@rpath/MSF.framework/MSF" \
        /tmp/mosaic_security_foundation_compat.o Foundation \
        -framework Security

    make_reexport_alias MDI "" dev.mosaic.Mobile.Alias.MDI \
        "@rpath/MDI.framework/MDI" \
        /tmp/mosaic_disk_images_compat.o Foundation \
        "$VFS_ARCHIVE" "$CORE_ARCHIVE" -lc++ -lbz2 -framework CoreFoundation

    make_reexport_alias ColorSync MT dev.mosaic.Mobile.Alias.ColorSync \
        /System/Library/Frameworks/ColorSync.framework/ColorSync \
        /tmp/mosaic_colorsync_compat.o \
        CoreFoundation

    if [ -d "$APPEX_OUT/Frameworks/M2.framework" ] &&
       [ ! -f "$APPEX_OUT/Frameworks/M2.framework/Info.plist" ]; then
        plutil -create xml1 "$APPEX_OUT/Frameworks/M2.framework/Info.plist"
        plutil -insert CFBundleExecutable -string M2 "$APPEX_OUT/Frameworks/M2.framework/Info.plist"
        plutil -insert CFBundleIdentifier -string dev.mosaic.Mobile.MosaicCarbonCompat "$APPEX_OUT/Frameworks/M2.framework/Info.plist"
        plutil -insert CFBundlePackageType -string FMWK "$APPEX_OUT/Frameworks/M2.framework/Info.plist"
        plutil -insert CFBundleShortVersionString -string 1.0 "$APPEX_OUT/Frameworks/M2.framework/Info.plist"
        plutil -insert CFBundleVersion -string 1 "$APPEX_OUT/Frameworks/M2.framework/Info.plist"
    fi

    if [ -d "$APPEX_OUT/Frameworks/CFN.framework" ] &&
       [ ! -f "$APPEX_OUT/Frameworks/CFN.framework/Info.plist" ]; then
        plutil -create xml1 "$APPEX_OUT/Frameworks/CFN.framework/Info.plist"
        plutil -insert CFBundleExecutable -string CFN "$APPEX_OUT/Frameworks/CFN.framework/Info.plist"
        plutil -insert CFBundleIdentifier -string dev.mosaic.Mobile.MosaicCFNetworkCompat "$APPEX_OUT/Frameworks/CFN.framework/Info.plist"
        plutil -insert CFBundlePackageType -string FMWK "$APPEX_OUT/Frameworks/CFN.framework/Info.plist"
        plutil -insert CFBundleShortVersionString -string 1.0 "$APPEX_OUT/Frameworks/CFN.framework/Info.plist"
        plutil -insert CFBundleVersion -string 1 "$APPEX_OUT/Frameworks/CFN.framework/Info.plist"
    fi

    for framework in MV MW; do
        framework_dir="$APPEX_OUT/Frameworks/$framework.framework"
        if [ -d "$framework_dir" ] && [ ! -f "$framework_dir/Info.plist" ]; then
            plutil -create xml1 "$framework_dir/Info.plist"
            plutil -insert CFBundleExecutable -string "$framework" "$framework_dir/Info.plist"
            plutil -insert CFBundleIdentifier -string "dev.mosaic.Mobile.$framework" "$framework_dir/Info.plist"
            plutil -insert CFBundlePackageType -string FMWK "$framework_dir/Info.plist"
            plutil -insert CFBundleShortVersionString -string 1.0 "$framework_dir/Info.plist"
            plutil -insert CFBundleVersion -string 1 "$framework_dir/Info.plist"
        fi
    done

    for alias in MU MV MW MX MY NU NV NW NX; do
        if [ "$alias" = MV ] || [ "$alias" = MW ]; then
            continue
        fi
        if [ "$alias" = MU ]; then
            # Security's authoritative Dependency Engine provider is MU. Keep
            # desktop-only contracts here and re-export the native iOS surface
            # so consumers never depend on the umbrella provider by accident.
            make_reexport_alias "$alias" MZ "dev.mosaic.Mobile.Alias.$alias" \
                "@rpath/$alias.framework/$alias" \
                /tmp/mosaic_security_compat.o "" \
                -reexport_framework Security
        elif [ "$alias" = MY ]; then
            # macOS Foundation still ships the NSXML DOM classes while iOS only
            # exposes NSXMLParser. Keep the reconstructed DOM scoped to the
            # canonical Foundation alias instead of polluting the MZ umbrella.
            make_reexport_alias "$alias" MZ "dev.mosaic.Mobile.Alias.$alias" \
                "@rpath/$alias.framework/$alias" \
                /tmp/mosaic_foundation_compat.o Foundation "" \
                -L "$SDK_PATH/usr/lib/swift" -lswiftCore -framework CoreGraphics
        else
            make_reexport_alias "$alias" MZ
        fi
    done

    prepare_swift_runtime_aliases
}

P12_PASSWORD="${MOSAIC_P12_PASSWORD:-$(openssl rand -base64 24 | tr -dc 'a-zA-Z0-9' | head -c 24)}"
mkdir -p "$OUT_APP/Mosaic"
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

mkdir -p "$OUT_APP/PlugIns"
CURL_COMPAT_ARCHIVE="$ROOT/.build/runtime-curl/build/curl-build/lib/Release-iphoneos/libcurl.a"
xcrun clang -c -arch arm64 -isysroot "$SDK_PATH" -miphoneos-version-min=17.4 \
    -I "$ROOT/src/graphics/include" \
    "$ROOT/src/compatibility/shims/ios/graphics/MosaicVulkanCompat.c" \
    -o /tmp/mosaic_vulkan_compat.o
xcrun clang -c -arch arm64 -isysroot "$SDK_PATH" -miphoneos-version-min=17.4 \
    "$ROOT/src/compatibility/shims/ios/media/MosaicVideoToolboxCompat.c" \
    -o /tmp/mosaic_videotoolbox_compat.o
bash "$ROOT/scripts/build_opencl_loader_ios.sh"
if [ ! -f "$CURL_COMPAT_ARCHIVE" ]; then
    MOSAIC_RUNTIME_WORK="$ROOT/.build/runtime-curl" bash "$ROOT/scripts/build_curl_runtime_ios.sh"
fi

for slot in "${RUNNER_SLOTS[@]}"; do
    APPEX_OUT="$RUNNER_TMP_ROOT/MosaicAOTSlot${slot}.appex"
    prepare_runner_aliases
    xattr -cr "$APPEX_OUT"

    bundle_id="dev.mosaic.Mobile.MosaicAOT.Slot${slot}"
    runner_profile=$(latest_profile "$bundle_id")
    require_profile_group "$runner_profile" "group.dev.mosaic.runner.slot${slot}" "Runner Slot${slot}"
    require_profile_group "$runner_profile" "$VFS_GROUP" "Runner Slot${slot}"
    require_profile_get_task_allow "$runner_profile" "Runner Slot${slot}"
    cp "$runner_profile" "$APPEX_OUT/embedded.mobileprovision"

    if [ -d "$APPEX_OUT/Frameworks" ]; then
        while IFS= read -r framework; do
            codesign --force --sign "$IDENTITY" --timestamp=none "$framework"
        done < <(find "$APPEX_OUT/Frameworks" -maxdepth 1 -type d -name '*.framework' -print | sort)
    fi

    runner_entitlements="/tmp/mosaic-runner-slot${slot}.entitlements"
    materialize_entitlements "ios/MosaicAOT/MosaicAOTSlot${slot}.entitlements" "$bundle_id" "$runner_entitlements"
    codesign --force --sign "$IDENTITY" \
        --entitlements "$runner_entitlements" \
        --timestamp=none --generate-entitlement-der "$APPEX_OUT"

    actual_identifier=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$APPEX_OUT/Info.plist")
    if [ "$actual_identifier" != "$bundle_id" ]; then
        echo "Runner Slot${slot}: CFBundleIdentifier inatteso ($actual_identifier)." >&2
        exit 1
    fi
    codesign --verify --strict --verbose=2 "$APPEX_OUT"
    cp -R "$APPEX_OUT" "$OUT_APP/PlugIns/MosaicAOTSlot${slot}.appex"
done

FILE_PROVIDER_PROFILE=$(latest_profile "$FILE_PROVIDER_BUNDLE_ID")
require_profile_group "$FILE_PROVIDER_PROFILE" "$VFS_GROUP" "Mosaic File Provider"
cp "$FILE_PROVIDER_PROFILE" "$FILE_PROVIDER_TMP/embedded.mobileprovision"
xattr -cr "$FILE_PROVIDER_TMP"
file_provider_entitlements="/tmp/mosaic-file-provider.entitlements"
materialize_entitlements ios/MosaicFileProvider/MosaicFileProvider.entitlements "$FILE_PROVIDER_BUNDLE_ID" "$file_provider_entitlements"
codesign --force --sign "$IDENTITY" \
    --entitlements "$file_provider_entitlements" \
    --timestamp=none --generate-entitlement-der "$FILE_PROVIDER_TMP"
actual_provider_identifier=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$FILE_PROVIDER_TMP/Info.plist")
if [ "$actual_provider_identifier" != "$FILE_PROVIDER_BUNDLE_ID" ]; then
    echo "File Provider: CFBundleIdentifier inatteso ($actual_provider_identifier)." >&2
    exit 1
fi
codesign --verify --strict --verbose=2 "$FILE_PROVIDER_TMP"
cp -R "$FILE_PROVIDER_TMP" "$OUT_APP/PlugIns/MosaicFileProvider.appex"

# Packaging is all-or-nothing: never ship a build that advertises safe
# concurrency or Mosaic Drive but silently lacks an extension identity.
for slot in "${RUNNER_SLOTS[@]}"; do
    if [ ! -d "$OUT_APP/PlugIns/MosaicAOTSlot${slot}.appex" ]; then
        echo "Runner Slot${slot} non incorporato: packaging isolato incompleto." >&2
        exit 1
    fi
done
if [ ! -d "$OUT_APP/PlugIns/MosaicFileProvider.appex" ]; then
    echo "MosaicFileProvider.appex non incorporata: Mosaic Drive incompleto." >&2
    exit 1
fi

# iOS can only dlopen native providers shipped inside the signed application.
# Sign every embedded provider/tool before sealing the outer app bundle, then
# verify each image independently so a partial runtime package cannot ship.
if [ "${MOSAIC_SKIP_RUNTIME_PROVIDER_STAGING:-0}" != "1" ]; then
    runtime_image_count=0
    while IFS= read -r runtime_image; do
        if ! /usr/bin/file -b "$runtime_image" | grep -Fq 'Mach-O'; then
            continue
        fi
        codesign --force --sign "$IDENTITY" --timestamp=none "$runtime_image"
        codesign --verify --strict --verbose=2 "$runtime_image"
        runtime_image_count=$((runtime_image_count + 1))
    done < <(find "$RUNTIME_PROVIDER_ROOT" -type f -print | sort)
    if [ "$runtime_image_count" -eq 0 ]; then
        echo "Nessuna immagine Mach-O nei provider runtime incorporati." >&2
        exit 1
    fi
    for provider_entry in \
        "$RUNTIME_PROVIDER_ROOT/org.mosaic.runtime.curl/lib/CurlProvider.dylib" \
        "$RUNTIME_PROVIDER_ROOT/org.mosaic.runtime.posix-tools/lib/GenericDarwinCLIProvider.dylib" \
        "$RUNTIME_PROVIDER_ROOT/org.mosaic.runtime.posix-shell/lib/PosixShellProvider.dylib" \
        "$RUNTIME_PROVIDER_ROOT/org.mosaic.runtime.archive-tools/lib/ArchiveToolsProvider.dylib"; do
        if [ ! -f "$provider_entry" ]; then
            echo "Provider runtime bootstrap non incorporato: $provider_entry" >&2
            exit 1
        fi
    done
fi

if [ -f "$CLI_TRAMPOLINE" ]; then
    codesign --force --sign "$IDENTITY" --timestamp=none "$CLI_TRAMPOLINE"
    codesign --verify --strict --verbose=2 "$CLI_TRAMPOLINE"
fi

if [ -d "$OUT_APP/Frameworks" ]; then
    while IFS= read -r host_framework; do
        codesign --force --sign "$IDENTITY" --timestamp=none "$host_framework"
        codesign --verify --strict --verbose=2 "$host_framework"
    done < <(find "$OUT_APP/Frameworks" -maxdepth 1 -type d -name '*.framework' -print | sort)
fi

HOST_PROFILE=$(latest_profile dev.mosaic.Mobile)
for slot in "${RUNNER_SLOTS[@]}"; do
    require_profile_group "$HOST_PROFILE" "group.dev.mosaic.runner.slot${slot}" "Mosaic host"
done
require_profile_group "$HOST_PROFILE" "$VFS_GROUP" "Mosaic host"
cp "$HOST_PROFILE" "$OUT_APP/embedded.mobileprovision"
xattr -cr "$OUT_APP"
host_entitlements="/tmp/mosaic-host.entitlements"
materialize_entitlements apps/mobile-host/MosaicMobile.entitlements dev.mosaic.Mobile "$host_entitlements"
codesign --force --sign "$IDENTITY" \
    --entitlements "$host_entitlements" \
    --timestamp=none --generate-entitlement-der "$OUT_APP"
codesign --verify --deep --strict --verbose=2 "$OUT_APP"

echo "Bundle firmato: $OUT_APP (provider runtime bootstrap + 4 runner AOT isolati + Mosaic Drive File Provider)"

if [ -n "$DEVICE" ]; then
    xcrun devicectl device install app --device "$DEVICE" "$OUT_APP"
    if [ "${MOSAIC_SKIP_DEVICE_LAUNCH:-0}" != "1" ]; then
        echo "App installata. Avvio (guest AOT nei runner-slot isolati)..."
        launch_options=(--device "$DEVICE" --terminate-existing)
        if [ -n "${MOSAIC_AUTOTEST_BUNDLE_IDENTIFIER:-}" ] ||
           [ -n "${MOSAIC_AUTOTEST_IMPORT_PATH:-}" ] ||
           [ -n "${MOSAIC_AUTOTEST_RUN_ID:-}" ] ||
           [ -n "${MOSAIC_AUTOTEST_PRESENTATION_THEME:-}" ] ||
           [ -n "${MOSAIC_AUTOTEST_TERMINAL_COMMAND:-}" ] ||
           [ -n "${MOSAIC_AUTOTEST_SKIP_BOOTSTRAP_REPAIR:-}" ] ||
   [ -n "${MOSAIC_AUTOTEST_TERMINAL_PTY:-}" ]; then
            autotest_environment=$(python3 - "${MOSAIC_AUTOTEST_BUNDLE_IDENTIFIER:-}" \
                "${MOSAIC_AUTOTEST_IMPORT_PATH:-}" "${MOSAIC_AUTOTEST_RUN_ID:-}" \
                "${MOSAIC_AUTOTEST_PRESENTATION_THEME:-}" <<'PY'
import json
import os
import sys

values = {}
if sys.argv[1]:
    values["MOSAIC_AUTOTEST_BUNDLE_IDENTIFIER"] = sys.argv[1]
if sys.argv[2]:
    values["MOSAIC_AUTOTEST_IMPORT_PATH"] = sys.argv[2]
if sys.argv[3]:
    values["MOSAIC_AUTOTEST_RUN_ID"] = sys.argv[3]
if sys.argv[4]:
    values["MOSAIC_AUTOTEST_PRESENTATION_THEME"] = sys.argv[4]
if os.environ.get("MOSAIC_AUTOTEST_TERMINAL_COMMAND"):
    values["MOSAIC_AUTOTEST_TERMINAL_COMMAND"] = os.environ["MOSAIC_AUTOTEST_TERMINAL_COMMAND"]
if os.environ.get("MOSAIC_AUTOTEST_SKIP_BOOTSTRAP_REPAIR"):
    values["MOSAIC_AUTOTEST_SKIP_BOOTSTRAP_REPAIR"] = "1"
if os.environ.get("MOSAIC_AUTOTEST_TERMINAL_PTY"):
    values["MOSAIC_AUTOTEST_TERMINAL_PTY"] = "1"
if os.environ.get("MOSAIC_XPC_TRACE"):
    values["MOSAIC_XPC_TRACE"] = os.environ["MOSAIC_XPC_TRACE"]
if os.environ.get("MOSAIC_AUTOTEST_XEC_BENCHMARK"):
    values["MOSAIC_AUTOTEST_XEC_BENCHMARK"] = "1"
if os.environ.get("MOSAIC_AUTOTEST_XEC_SOURCE_REVISION"):
    values["MOSAIC_AUTOTEST_XEC_SOURCE_REVISION"] = os.environ[
        "MOSAIC_AUTOTEST_XEC_SOURCE_REVISION"]
for name in ("MOSAIC_XEC_BENCHMARK_SAMPLES", "MOSAIC_XEC_BENCHMARK_WARMUPS"):
    if os.environ.get(name):
        values[name] = os.environ[name]
print(json.dumps(values, separators=(",", ":")))
PY
            )
            launch_options+=(--environment-variables "$autotest_environment")
        fi
        xcrun devicectl device process launch "${launch_options[@]}" dev.mosaic.Mobile
    fi
fi

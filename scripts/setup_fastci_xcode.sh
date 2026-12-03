#!/bin/sh
# Create FastCi launchers for Xcode projects that are not driven by Mosaic's
# CMake integration. Xcode invokes a *_COMPILER_LAUNCHER as:
#
#   <launcher> <original-compiler> <original-args...>
#
# which matches FastCi's `wrap -- <tool> <args...>` contract, so the launcher
# only has to forward its arguments.
set -eu

fastci="${1:?usage: setup_fastci_xcode.sh <fastci> <cache-dir> <output-dir>}"
cache_dir="${2:?usage: setup_fastci_xcode.sh <fastci> <cache-dir> <output-dir>}"
output_dir="${3:?usage: setup_fastci_xcode.sh <fastci> <cache-dir> <output-dir>}"

mkdir -p "$output_dir"

make_launcher() {
    name="$1"
    launcher="$output_dir/$name"
    cat > "$launcher" <<EOF
#!/bin/sh
# Xcode 26 exports every platform deployment target into build phases. The
# redundant values make clang abort with "conflicting deployment targets"
# before a cache entry can be produced.
unset MACOSX_DEPLOYMENT_TARGET IPHONEOS_DEPLOYMENT_TARGET TVOS_DEPLOYMENT_TARGET WATCHOS_DEPLOYMENT_TARGET XROS_DEPLOYMENT_TARGET DRIVERKIT_DEPLOYMENT_TARGET
exec "$fastci" wrap --cache-dir "$cache_dir" --verify-inputs sample -- "\$@"
EOF
    chmod +x "$launcher"
    printf '%s\n' "$launcher"
}

printf 'FastCi Xcode launcher: %s\n' "$(make_launcher clang)"
printf 'FastCi Xcode launcher: %s\n' "$(make_launcher clang++)"

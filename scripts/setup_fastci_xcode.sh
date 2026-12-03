#!/bin/sh
# Create FastCi compiler wrappers for Xcode projects that are not driven by
# Mosaic's CMake launcher integration. The wrappers are intentionally tiny:
# xcodebuild appends the SDK/arch flags and FastCi forwards them to the real
# compiler, caching compile and link artifacts in the shared CAS.
set -eu

fastci="${1:?usage: setup_fastci_xcode.sh <fastci> <cache-dir> <output-dir>}"
cache_dir="${2:?usage: setup_fastci_xcode.sh <fastci> <cache-dir> <output-dir>}"
output_dir="${3:?usage: setup_fastci_xcode.sh <fastci> <cache-dir> <output-dir>}"

mkdir -p "$output_dir"

make_wrapper() {
    name="$1"
    tool="$2"
    real="$(xcrun --find "$tool")"
    wrapper="$output_dir/$name"
    cat > "$wrapper" <<EOF
#!/bin/sh
exec "$fastci" wrap --cache-dir "$cache_dir" --verify-inputs sample -- "$real" "\$@"
EOF
    chmod +x "$wrapper"
    printf '%s\n' "$wrapper"
}

printf 'FastCi Xcode wrapper: %s\n' "$(make_wrapper clang clang)"
printf 'FastCi Xcode wrapper: %s\n' "$(make_wrapper clang++ clang++)"
printf 'FastCi Xcode wrapper: %s\n' "$(make_wrapper swiftc swiftc)"

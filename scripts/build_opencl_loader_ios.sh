#!/bin/bash
# SPDX-License-Identifier: AGPL-3.0-only
# Build the Khronos dispatch library; this does not provide a compute device.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SOURCE="$ROOT/.build/opencl-icd-loader"
REVISION=5907ac1114079de4383cecddf1c8640e3f52f92b # Khronos v2024.10.24
if [ ! -d "$SOURCE/.git" ]; then
    git clone --no-checkout https://github.com/KhronosGroup/OpenCL-ICD-Loader.git "$SOURCE"
fi
if [ "$(git -C "$SOURCE" rev-parse HEAD)" != "$REVISION" ]; then
    git -C "$SOURCE" fetch --depth 1 origin "$REVISION"
    git -C "$SOURCE" checkout --detach "$REVISION"
fi
if [ -n "$(git -C "$SOURCE" status --porcelain)" ]; then
    echo "OpenCL ICD sources differ from the pinned revision" >&2
    exit 1
fi
cmake -S "$SOURCE" -B "$ROOT/.build/opencl-icd-ios" -G Ninja \
    -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphoneos \
    -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=17.4 \
    -DOPENCL_ICD_LOADER_HEADERS_DIR="$ROOT/third_party/ANGLE/include" \
    -DENABLE_OPENCL_LAYERS=OFF -DBUILD_TESTING=OFF -DBUILD_SHARED_LIBS=OFF \
    -DCMAKE_BUILD_TYPE=Release
cmake --build "$ROOT/.build/opencl-icd-ios" --parallel

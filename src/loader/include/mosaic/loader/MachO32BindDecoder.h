/*
 * Mosaic — shared ARM32 classic dyld bind decoder.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include <mosaic/core/Status.h>
#include <mosaic/loader/MachOLoader.h>

namespace mosaic::loader {

enum class MachO32BindStream : uint8_t {
    Regular,
    Weak,
    Lazy,
};

struct MachO32BindOperation {
    std::string symbolName;
    int32_t libraryOrdinal = 0;
    int64_t addend = 0;
    uint64_t segmentOffset = 0;
    uint8_t segmentIndex = 0;
    uint8_t type = 1;
    bool weakImport = false;
    bool nonWeakDefinition = false;
    bool lazyBind = false;
};

struct MachO32BindDecodeReport {
    uint64_t opcodeBytes = 0;
    uint64_t bindOperations = 0;
};

using MachO32BindVisitor =
    std::function<core::Status(const MachO32BindOperation& operation)>;

class MachO32BindDecoder {
public:
    static core::Status decode(const std::string& path,
                               const ImageInfo& image,
                               MachO32BindStream stream,
                               const MachO32BindVisitor& visitor,
                               MachO32BindDecodeReport* report = nullptr);
};

}  // namespace mosaic::loader

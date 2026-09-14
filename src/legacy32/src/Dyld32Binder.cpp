/*
 * Mosaic — classic dyld ARM32 binding.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <Dyld32Binder.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <span>

#include <mosaic/loader/MachO32BindDecoder.h>

namespace mosaic::legacy32 {
namespace {

constexpr uint8_t kBindPointer = 1U;
constexpr uint8_t kBindTextAbsolute32 = 2U;
constexpr uint8_t kBindTextPCRelative32 = 3U;
constexpr uint64_t kPointerSize = sizeof(uint32_t);
constexpr int32_t kVmProtExecute = 0x04;

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status unsupported(const char* message) {
    return core::Status::error(core::StatusCode::Unsupported, message);
}

bool addUnsigned(uint64_t value, uint64_t addend, uint64_t& out) {
    if (addend > std::numeric_limits<uint64_t>::max() - value) return false;
    out = value + addend;
    return true;
}

bool addSigned32(uint32_t value, int64_t addend, uint32_t& out) {
    if (addend >= 0) {
        const uint64_t positive = static_cast<uint64_t>(addend);
        if (positive > static_cast<uint64_t>(std::numeric_limits<uint32_t>::max() - value)) {
            return false;
        }
        out = value + static_cast<uint32_t>(positive);
        return true;
    }

    const uint64_t magnitude = static_cast<uint64_t>(-(addend + 1)) + 1U;
    if (magnitude > value) return false;
    out = value - static_cast<uint32_t>(magnitude);
    return true;
}

bool runtimeAddress(uint64_t preferredAddress, int64_t slide, uint32_t& out) {
    if (preferredAddress > std::numeric_limits<uint32_t>::max()) return false;
    return addSigned32(static_cast<uint32_t>(preferredAddress), slide, out);
}

void writeLittle32(std::span<uint8_t> bytes, uint32_t value) {
    bytes[0] = static_cast<uint8_t>(value);
    bytes[1] = static_cast<uint8_t>(value >> 8U);
    bytes[2] = static_cast<uint8_t>(value >> 16U);
    bytes[3] = static_cast<uint8_t>(value >> 24U);
}

loader::MachO32BindStream loaderStream(Dyld32BindStream stream) {
    switch (stream) {
        case Dyld32BindStream::Regular: return loader::MachO32BindStream::Regular;
        case Dyld32BindStream::Weak: return loader::MachO32BindStream::Weak;
        case Dyld32BindStream::Lazy: return loader::MachO32BindStream::Lazy;
    }
    return loader::MachO32BindStream::Regular;
}

core::Status applyOperation(const loader::ImageInfo& image,
                            GuestAddressSpace& memory,
                            int64_t slide,
                            const loader::MachO32BindOperation& operation,
                            const Dyld32SymbolResolver& resolver,
                            uint64_t& symbolsResolved) {
    if (operation.segmentIndex >= image.segments.size()) {
        return invalid("ARM32 dyld bind segment index exceeds image segment table");
    }
    if (operation.type == kBindTextPCRelative32) {
        return unsupported("ARM32 TEXT_PCREL32 binding is not enabled in the AOT32 corpus yet");
    }
    if (operation.type != kBindPointer && operation.type != kBindTextAbsolute32) {
        return unsupported("ARM32 dyld bind operation uses an unsupported bind type");
    }

    const auto& segment = image.segments[operation.segmentIndex];
    if (segment.virtualSize < kPointerSize ||
        operation.segmentOffset > segment.virtualSize - kPointerSize) {
        return invalid("ARM32 dyld bind location exceeds selected segment");
    }
    if (operation.type == kBindTextAbsolute32 &&
        (segment.initialProtection & kVmProtExecute) == 0) {
        return invalid("ARM32 dyld text bind is outside an executable segment");
    }

    uint64_t preferredLocation = 0;
    if (!addUnsigned(segment.virtualAddress, operation.segmentOffset, preferredLocation)) {
        return invalid("ARM32 dyld bind preferred location overflows");
    }
    uint32_t location = 0;
    if (!runtimeAddress(preferredLocation, slide, location)) {
        return invalid("ARM32 dyld bind runtime location exceeds guest range");
    }

    const Dyld32BindRequest request{
        .symbolName = operation.symbolName,
        .libraryOrdinal = operation.libraryOrdinal,
        .weakImport = operation.weakImport,
        .nonWeakDefinition = operation.nonWeakDefinition,
    };
    uint32_t target = 0;
    auto status = resolver(request, target);
    if (!status) return status;
    ++symbolsResolved;

    uint32_t adjustedTarget = 0;
    if (!addSigned32(target, operation.addend, adjustedTarget)) {
        return invalid("ARM32 dyld bind target plus addend exceeds guest range");
    }

    GuestAddressSpace::WriteLease lease;
    status = memory.pinWrite(location, sizeof(uint32_t), lease);
    if (!status) return status;
    if (!lease || lease.bytes().size() != sizeof(uint32_t)) {
        return invalid("ARM32 dyld bind could not pin target word");
    }
    writeLittle32(lease.bytes(), adjustedTarget);

    if (const char* trace = std::getenv("MOSAIC_LEGACY32_BIND_TRACE");
        trace != nullptr && trace[0] != '\0' && trace[0] != '0') {
        std::fprintf(stderr,
                     "[legacy32-bind] %s loc=%08x target=%08x ord=%d addend=%lld\n",
                     operation.symbolName.c_str(), location, adjustedTarget,
                     operation.libraryOrdinal,
                     static_cast<long long>(operation.addend));
    }
    return core::Status::ok();
}

}  // namespace

core::Status Dyld32Binder::apply(const std::string& path,
                                 const loader::ImageInfo& image,
                                 GuestAddressSpace& memory,
                                 int64_t slide,
                                 Dyld32BindStream stream,
                                 const Dyld32SymbolResolver& resolver,
                                 Dyld32BindReport* report) {
    if (report != nullptr) *report = {};
    if (!loader::is32BitArchitecture(image.architecture)) {
        return unsupported("classic dyld ARM32 binding requires an ARM32 image");
    }
    if (!resolver) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "ARM32 dyld binder requires a symbol resolver");
    }

    uint64_t symbolsResolved = 0;
    loader::MachO32BindDecodeReport decodeReport;
    const auto status = loader::MachO32BindDecoder::decode(
        path, image, loaderStream(stream),
        [&](const loader::MachO32BindOperation& operation) -> core::Status {
            return applyOperation(image, memory, slide, operation,
                                  resolver, symbolsResolved);
        },
        &decodeReport);
    if (!status) return status;

    if (report != nullptr) {
        report->opcodeBytes = decodeReport.opcodeBytes;
        report->bindOperations = decodeReport.bindOperations;
        report->symbolsResolved = symbolsResolved;
    }
    return core::Status::ok();
}

}  // namespace mosaic::legacy32

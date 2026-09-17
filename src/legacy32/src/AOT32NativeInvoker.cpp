/*
 * Mosaic — file-backed native invoker for pretranslated AOT32 code.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <AOT32NativeInvoker.h>

#include <cstring>
#include <limits>
#include <string>

#include <mosaic/platform/Memory.h>

namespace mosaic::legacy32 {
namespace {

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

#if !defined(__aarch64__) && !defined(_M_ARM64)
core::Status unsupported(const char* message) {
    return core::Status::error(core::StatusCode::Unsupported, message);
}
#endif

}  // namespace

AOT32NativeInvoker::~AOT32NativeInvoker() {
    release();
}

void AOT32NativeInvoker::release() noexcept {
    if (code_ != nullptr) {
        platform::unmapFile(code_, codeSize_);
        code_ = nullptr;
    }
    codeSize_ = 0;
    codeOffset_ = 0;
}

core::Status AOT32NativeInvoker::load(const std::string& artifactPath,
                                      const AOT32Artifact& artifact) {
    release();
    auto status = AOT32Image::validate(artifact);
    if (!status) return status;
    if (!memory_.reserved() || memory_.base() == nullptr)
        return invalid("AOT32 native invoker requires a populated guest-memory arena");
    if ((artifact.header.flags & kAOT32FlagSharedEntryTrampoline) == 0U)
        return invalid("AOT32 native invoker requires the shared entry trampoline");
    if (artifact.header.codeSize == 0U ||
        artifact.header.codeSize != artifact.code.size() ||
        artifact.header.codeSize > std::numeric_limits<size_t>::max()) {
        return invalid("AOT32 native code payload size is invalid");
    }
    if ((artifact.header.codeOffset & (platform::pageSize() - 1U)) != 0U)
        return invalid("AOT32 native code offset is not host-page aligned");

#if !defined(__aarch64__) && !defined(_M_ARM64)
    (void)artifactPath;
    return unsupported("AOT32 native execution requires an AArch64 host");
#else
    std::string error;
    codeSize_ = static_cast<size_t>(artifact.header.codeSize);
    codeOffset_ = artifact.header.codeOffset;
    code_ = platform::mapFileReadOnly(artifactPath.c_str(), codeOffset_, codeSize_, error);
    if (code_ == nullptr) {
        codeSize_ = 0;
        codeOffset_ = 0;
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to map AOT32 code: " + error);
    }
    if (std::memcmp(code_, artifact.code.data(), codeSize_) != 0) {
        release();
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "mapped AOT32 code does not match validated artifact payload");
    }
    if (!platform::protectMemory(code_, codeSize_, platform::MemoryProtect::ReadExecute)) {
        release();
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to make file-backed AOT32 code executable");
    }
    platform::flushInstructionCache(code_, codeSize_);
    return core::Status::ok();
#endif
}

core::Status AOT32NativeInvoker::invoke(const AOT32Artifact& artifact,
                                        const AOT32BlockRecord& block,
                                        Arm32State& state,
                                        AOT32RuntimeExit& exit) {
#if !defined(__aarch64__) && !defined(_M_ARM64)
    (void)artifact;
    (void)block;
    (void)state;
    (void)exit;
    return unsupported("AOT32 native execution requires an AArch64 host");
#else
    if (code_ == nullptr || codeSize_ == 0U)
        return invalid("AOT32 native invoker has no loaded code mapping");
    if (artifact.header.codeOffset != codeOffset_ || artifact.header.codeSize != codeSize_)
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "AOT32 invocation artifact differs from loaded mapping");
    if (block.hostCodeOffset > codeSize_ ||
        block.hostCodeSize > codeSize_ - block.hostCodeOffset) {
        return invalid("AOT32 block lies outside the executable code mapping");
    }

    exit = {};
    auto* bytes = static_cast<uint8_t*>(code_);
    auto entry = reinterpret_cast<AOT32EntryFunction>(bytes);
    const void* target = bytes + static_cast<size_t>(block.hostCodeOffset);
    entry(&state, &exit, target, memory_.base());
    return core::Status::ok();
#endif
}

}  // namespace mosaic::legacy32

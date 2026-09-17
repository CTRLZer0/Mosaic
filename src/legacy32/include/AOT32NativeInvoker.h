/*
 * Mosaic — file-backed native invoker for pretranslated AOT32 code.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include <AOT32Executor.h>
#include <AOT32MemoryArena.h>

namespace mosaic::legacy32 {

class AOT32NativeInvoker final : public AOT32BlockInvoker {
public:
    explicit AOT32NativeInvoker(AOT32MemoryArena& memory) : memory_(memory) {}
    ~AOT32NativeInvoker() override;

    AOT32NativeInvoker(const AOT32NativeInvoker&) = delete;
    AOT32NativeInvoker& operator=(const AOT32NativeInvoker&) = delete;

    core::Status load(const std::string& artifactPath,
                      const AOT32Artifact& artifact);

    core::Status invoke(const AOT32Artifact& artifact,
                        const AOT32BlockRecord& block,
                        Arm32State& state,
                        AOT32RuntimeExit& exit) override;

    bool loaded() const noexcept { return code_ != nullptr; }

private:
    void release() noexcept;

    AOT32MemoryArena& memory_;
    void* code_ = nullptr;
    size_t codeSize_ = 0;
    uint64_t codeOffset_ = 0;
};

}  // namespace mosaic::legacy32

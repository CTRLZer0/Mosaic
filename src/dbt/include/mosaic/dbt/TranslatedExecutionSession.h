/*
 * Mosaic — reusable translated-execution session.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: binds validated translated metadata, executable host fragments and a
 * guest payload to the architecture-neutral dispatcher and AArch64 invoker.
 * Guest OS/ABI policy (Darwin, Linux, syscalls, TLS, signals) remains external.
 */
#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/dbt/TranslatedAOT.h>
#include <mosaic/dbt/TranslatedDispatcher.h>
#include <mosaic/exec/AArch64BlockInvoker.h>
#include <mosaic/exec/GuestAddressBias.h>

namespace mosaic::dbt {

struct TranslatedExecutionState {
    exec::AArch64ExecutionState host;
    uint64_t guestPC = 0;
};

class TranslatedExecutionSession {
public:
    core::Status initialize(std::span<const uint8_t> metadata,
                            std::span<const uint8_t> executableCode,
                            std::span<uint8_t> guestPayload);

    /// Registers guest PCs that were reserved by the pre-launch AOT graph as
    /// immutable external exits (for example import bridges). This table never
    /// creates code and may only classify a missing translated PC.
    core::Status setExternalTargets(std::span<const uint64_t> guestPCs);

    bool isInitialized() const noexcept { return initialized_; }
    const TranslatedAOTDescription& description() const { return description_; }
    const exec::GuestAddressBias& addressBias() const { return addressBias_; }

    core::Status reset(TranslatedExecutionState& state) const;
    core::Status executeOne(TranslatedExecutionState& state,
                            DispatchDecision& decision) const;

private:
    core::Status dynamicTargetFor(const TranslatedAOTBlockDescriptor& block,
                                  const exec::AArch64ExecutionState& state,
                                  uint64_t& target) const;
    bool isExternalTarget(uint64_t guestPC) const noexcept;

    TranslatedAOTDescription description_;
    std::span<const uint8_t> executableCode_;
    std::span<uint8_t> guestPayload_;
    std::vector<uint64_t> externalTargets_;
    exec::GuestAddressBias addressBias_;
    exec::AArch64BlockInvoker invoker_;
    bool initialized_ = false;
};

}  // namespace mosaic::dbt

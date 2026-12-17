/*
 * Mosaic — translated AArch64 guest-to-host call bridge.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/TranslatedBridgeABI.h>

namespace mosaic::exec {

void dumpRecentHostCallServices();

using AArch64HostCallHandler =
    std::function<core::Status(std::array<uint64_t, 8>& registers)>;
using AArch64TypedHostCallHandler =
    std::function<core::Status(AArch64GuestServiceCallFrame& frame)>;

class AArch64HostCallBridge final : public AArch64GuestServiceDispatcher {
public:
    static constexpr uint16_t kFirstService = 0x1000;
    static constexpr size_t kMaximumCalls = 0xF000;

    AArch64HostCallBridge();

    core::Status bind(std::string_view identity, AArch64HostCallHandler handler,
                      uint64_t& guestAddress);
    core::Status bind(std::string_view identity, const TranslatedBridgeABI& abi,
                      AArch64TypedHostCallHandler handler, uint64_t& guestAddress);
    core::Status bindTailCall(std::string_view identity, const TranslatedBridgeABI& abi,
                              AArch64TypedHostCallHandler handler, uint64_t& guestAddress);
    std::optional<uint64_t> addressFor(std::string_view identity) const;
    std::optional<TranslatedBridgeABI> abiFor(std::string_view identity) const;

    AArch64GuestMemoryRegion memoryRegion();
    bool empty() const;
    size_t size() const;

    core::Status dispatch(
        uint32_t service,
        AArch64GuestServiceCallFrame& frame) override;

private:
    core::Status bindImpl(std::string_view identity, const TranslatedBridgeABI& abi,
                          AArch64TypedHostCallHandler handler, bool tailCall,
                          uint64_t& guestAddress);
    static constexpr size_t kWordsPerTrampoline = 2;

    mutable std::shared_mutex mutex_;
    std::vector<uint32_t> code_;
    std::vector<AArch64TypedHostCallHandler> handlers_;
    std::vector<TranslatedBridgeABI> abis_;
    std::vector<bool> tailCalls_;
    std::unordered_map<std::string, size_t> identities_;
};

}  // namespace mosaic::exec

/*
 * Mosaic — translated AArch64 guest-to-host call bridge.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/AArch64HostCallBridge.h>

#include <mosaic/codegen/AArch64Encoder.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <mutex>
#include <new>
#include <shared_mutex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mosaic::exec {
namespace {

constexpr size_t kRecentServiceCapacity = 2048;
std::array<std::atomic<const char*>, kRecentServiceCapacity>
    gRecentServiceNames{};
std::array<std::atomic<uint64_t>, kRecentServiceCapacity>
    gRecentServiceX0{};
std::array<std::atomic<uint64_t>, kRecentServiceCapacity>
    gRecentServiceX1{};
std::array<std::atomic<uint64_t>, kRecentServiceCapacity>
    gRecentServiceX2{};
std::atomic<uint64_t> gRecentServiceCursor{0};

core::Status invalid(std::string message) {
    return core::Status::error(core::StatusCode::InvalidFormat, std::move(message));
}

}  // namespace

AArch64HostCallBridge::AArch64HostCallBridge() {
    code_.reserve(kMaximumCalls * kWordsPerTrampoline);
    handlers_.reserve(kMaximumCalls);
    abis_.reserve(kMaximumCalls);
    tailCalls_.reserve(kMaximumCalls);
    identities_.reserve(kMaximumCalls);
}

core::Status AArch64HostCallBridge::bind(
    std::string_view identity, AArch64HostCallHandler handler,
    uint64_t& guestAddress) {
    if (!handler) {
        return invalid("AArch64 host-call bridge requires a handler");
    }
    return bind(identity, {},
                [handler = std::move(handler)](AArch64GuestServiceCallFrame& frame) mutable {
                    return handler(frame.generalPurpose);
                },
                guestAddress);
}

core::Status AArch64HostCallBridge::bind(
    std::string_view identity, const TranslatedBridgeABI& abi,
    AArch64TypedHostCallHandler handler, uint64_t& guestAddress) {
    return bindImpl(identity, abi, std::move(handler), false, guestAddress);
}

core::Status AArch64HostCallBridge::bindTailCall(
    std::string_view identity, const TranslatedBridgeABI& abi,
    AArch64TypedHostCallHandler handler, uint64_t& guestAddress) {
    return bindImpl(identity, abi, std::move(handler), true, guestAddress);
}

core::Status AArch64HostCallBridge::bindImpl(
    std::string_view identity, const TranslatedBridgeABI& abi,
    AArch64TypedHostCallHandler handler, bool tailCall, uint64_t& guestAddress) {
    if (identity.empty() || !handler) {
        return invalid("AArch64 host-call bridge requires an identity and handler");
    }
    if (abi.callingConvention != TranslatedBridgeCallingConvention::Unspecified &&
        !validTranslatedBridgeABI(abi)) {
        return invalid("AArch64 host-call bridge received an invalid translated ABI");
    }
    std::unique_lock lock(mutex_);
    if (const auto existing = identities_.find(std::string(identity));
        existing != identities_.end()) {
        const size_t index = existing->second;
        if (tailCalls_[index] != tailCall) {
            return invalid("AArch64 host-call bridge cannot change a published trampoline mode");
        }
        handlers_[index] = std::move(handler);
        abis_[index] = abi;
        guestAddress = reinterpret_cast<uint64_t>(
            code_.data() + index * kWordsPerTrampoline);
        return core::Status::ok();
    }
    if (handlers_.size() >= kMaximumCalls) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "AArch64 host-call bridge is full");
    }

    const size_t index = handlers_.size();
    const auto service = static_cast<uint16_t>(kFirstService + index);
    code_.push_back(codegen::AArch64Encoder::svc(service));
    code_.push_back(tailCall ? codegen::AArch64Encoder::br(16)
                             : codegen::AArch64Encoder::ret());
    handlers_.push_back(std::move(handler));
    abis_.push_back(abi);
    tailCalls_.push_back(tailCall);
    identities_.emplace(identity, index);
    guestAddress = reinterpret_cast<uint64_t>(
        code_.data() + index * kWordsPerTrampoline);
    return core::Status::ok();
}

std::optional<uint64_t> AArch64HostCallBridge::addressFor(
    std::string_view identity) const {
    std::shared_lock lock(mutex_);
    const auto found = identities_.find(std::string(identity));
    if (found == identities_.end()) return std::nullopt;
    return reinterpret_cast<uint64_t>(
        code_.data() + found->second * kWordsPerTrampoline);
}

std::optional<TranslatedBridgeABI> AArch64HostCallBridge::abiFor(
    std::string_view identity) const {
    std::shared_lock lock(mutex_);
    const auto found = identities_.find(std::string(identity));
    if (found == identities_.end()) return std::nullopt;
    return abis_[found->second];
}

AArch64GuestMemoryRegion AArch64HostCallBridge::memoryRegion() {
    std::shared_lock lock(mutex_);
    if (code_.empty()) return {};
    return {
        reinterpret_cast<uint64_t>(code_.data()),
        reinterpret_cast<uint8_t*>(code_.data()),
        code_.size() * sizeof(uint32_t),
        GuestMemoryAccess::Read | GuestMemoryAccess::Execute,
    };
}


bool AArch64HostCallBridge::empty() const {
    std::shared_lock lock(mutex_);
    return handlers_.empty();
}

size_t AArch64HostCallBridge::size() const {
    std::shared_lock lock(mutex_);
    return handlers_.size();
}

core::Status AArch64HostCallBridge::dispatch(
    uint32_t service, AArch64GuestServiceCallFrame& frame) {
    if (service < kFirstService) {
        return invalid("AArch64 host-call service is outside Mosaic bridge range");
    }
    const size_t index = static_cast<size_t>(service - kFirstService);
    static const bool tracing = [] {
        const char* trace = std::getenv("MOSAIC_TRACE_SERVICES");
        return trace != nullptr && *trace != '\0';
    }();
    static const bool recentTrace =
        std::getenv("MOSAIC_TRACE_SERVICES_RECENT") != nullptr;
    AArch64TypedHostCallHandler handler;
    std::string identity;
    const char* recentIdentity = nullptr;
    try {
        std::shared_lock lock(mutex_);
        if (index >= handlers_.size() || !handlers_[index]) {
            return invalid("AArch64 host-call service is not registered");
        }
        handler = handlers_[index];
        if (tracing || recentTrace) {
            for (const auto& [name, slot] : identities_) {
                if (slot == index) {
                    if (tracing) identity = name;
                    if (recentTrace) recentIdentity = name.c_str();
                    break;
                }
            }
        }
    } catch (const std::bad_alloc&) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "unable to snapshot AArch64 host-call handler");
    }
    if (recentTrace) {
        const uint64_t cursor =
            gRecentServiceCursor.fetch_add(1, std::memory_order_relaxed);
        const size_t slot = cursor & (kRecentServiceCapacity - 1);
        gRecentServiceNames[slot].store(recentIdentity,
                                        std::memory_order_relaxed);
        gRecentServiceX0[slot].store(frame.generalPurpose[0],
                                     std::memory_order_relaxed);
        gRecentServiceX1[slot].store(frame.generalPurpose[1],
                                     std::memory_order_relaxed);
        gRecentServiceX2[slot].store(frame.generalPurpose[2],
                                     std::memory_order_relaxed);
    }
    if (tracing) {
        std::fprintf(stderr,
            "[MosaicSvc] enter service=%u identity=%s x0=%016llx x1=%016llx x2=%016llx lr=%016llx sp=%016llx\n",
            service, identity.c_str(),
            static_cast<unsigned long long>(frame.generalPurpose[0]),
            static_cast<unsigned long long>(frame.generalPurpose[1]),
            static_cast<unsigned long long>(frame.generalPurpose[2]),
            static_cast<unsigned long long>(frame.linkRegister),
            static_cast<unsigned long long>(frame.stackPointer));
        std::fflush(stderr);
    }
    const auto status = handler(frame);
    if (tracing) {
        std::fprintf(stderr, "[MosaicSvc] leave service=%u identity=%s ok=%d x0=%016llx\n",
            service, identity.c_str(), status ? 1 : 0,
            static_cast<unsigned long long>(frame.generalPurpose[0]));
        std::fflush(stderr);
    }
    return status;
}

void dumpRecentHostCallServices() {
    const uint64_t cursor =
        gRecentServiceCursor.load(std::memory_order_relaxed);
    std::fprintf(stderr, "[MosaicSvcRecent] cursor=%llu\n",
                 static_cast<unsigned long long>(cursor));
    const uint64_t count = std::min<uint64_t>(cursor, 120);
    std::unordered_map<const char*, unsigned> counts;
    for (uint64_t i = 0; i < count; ++i) {
        const uint64_t index = cursor - count + i;
        const size_t slot = index & (kRecentServiceCapacity - 1);
        const char* name =
            gRecentServiceNames[slot].load(std::memory_order_relaxed);
        if (name == nullptr) continue;
        ++counts[name];
        std::fprintf(stderr, "  %s(0x%llx,0x%llx,0x%llx)\n",
                     name,
                     static_cast<unsigned long long>(
                         gRecentServiceX0[slot].load(std::memory_order_relaxed)),
                     static_cast<unsigned long long>(
                         gRecentServiceX1[slot].load(std::memory_order_relaxed)),
                     static_cast<unsigned long long>(
                         gRecentServiceX2[slot].load(std::memory_order_relaxed)));
    }
    std::fprintf(stderr, "[MosaicSvcRecent] counts:");
    for (const auto& [name, occurrences] : counts) {
        std::fprintf(stderr, " %s=%u", name, occurrences);
    }
    std::fprintf(stderr, "\n");
    std::fflush(stderr);
}

}  // namespace mosaic::exec

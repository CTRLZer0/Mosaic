/*
 * Mosaic — translated AArch64 guest-to-host call bridge.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/AArch64HostCallBridge.h>

#include <mosaic/codegen/AArch64Encoder.h>

#include <cstdio>
#include <cstdlib>
#include <limits>
#include <mutex>
#include <new>
#include <shared_mutex>
#include <utility>

namespace mosaic::exec {
namespace {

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
    const char* trace = std::getenv("MOSAIC_TRACE_SERVICES");
    const bool tracing = trace != nullptr && *trace != '\0';
    AArch64TypedHostCallHandler handler;
    std::string identity;
    try {
        std::shared_lock lock(mutex_);
        if (index >= handlers_.size() || !handlers_[index]) {
            return invalid("AArch64 host-call service is not registered");
        }
        handler = handlers_[index];
        if (tracing) {
            for (const auto& [name, slot] : identities_) {
                if (slot == index) { identity = name; break; }
            }
        }
    } catch (const std::bad_alloc&) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "unable to snapshot AArch64 host-call handler");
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

}  // namespace mosaic::exec

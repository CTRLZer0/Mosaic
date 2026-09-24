#include <Legacy32SecurityRuntime.h>

#include <AOT32MemoryArena.h>
#include "host/Legacy32HostServices.h"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace mosaic::legacy32 {
namespace {

constexpr int32_t kErrSecSuccess = 0;
constexpr int32_t kErrSecParam = -50;
constexpr int32_t kErrSecItemNotFound = -25300;

void setStatus(Arm32State& state, int32_t status) {
    state.r[0] = static_cast<uint32_t>(status);
}

} // namespace

bool Legacy32SecurityRuntime::handles(std::string_view symbol) const noexcept {
    return symbol == "SecItemCopyMatching" || symbol == "SecItemAdd" ||
           symbol == "SecItemUpdate" || symbol == "SecItemDelete" ||
           symbol == "SecRandomCopyBytes";
}

core::Status Legacy32SecurityRuntime::clearOptionalResult(uint32_t guestAddress) {
    if (guestAddress == 0U) return core::Status::ok();
    auto status = memory_.validate(
        guestAddress, sizeof(uint32_t), MemoryAccess::Write);
    if (!status) return status;
    const std::array<uint8_t, 4> zero{};
    return memory_.write(guestAddress, zero);
}

core::Status Legacy32SecurityRuntime::itemCopyMatching(Arm32State& state) {
    if (state.r[0] == 0U) {
        setStatus(state, kErrSecParam);
        return core::Status::ok();
    }
    auto status = clearOptionalResult(state.r[1]);
    if (!status) return status;
    // Legacy32 deliberately does not expose the host login keychain to a guest
    // process. An empty per-process keychain has the same observable result.
    setStatus(state, kErrSecItemNotFound);
    return core::Status::ok();
}

core::Status Legacy32SecurityRuntime::itemAdd(Arm32State& state) {
    if (state.r[0] == 0U) {
        setStatus(state, kErrSecParam);
        return core::Status::ok();
    }
    auto status = clearOptionalResult(state.r[1]);
    if (!status) return status;
    setStatus(state, kErrSecSuccess);
    return core::Status::ok();
}

core::Status Legacy32SecurityRuntime::itemUpdate(Arm32State& state) {
    if (state.r[0] == 0U || state.r[1] == 0U) {
        setStatus(state, kErrSecParam);
        return core::Status::ok();
    }
    setStatus(state, kErrSecItemNotFound);
    return core::Status::ok();
}

core::Status Legacy32SecurityRuntime::itemDelete(Arm32State& state) {
    if (state.r[0] == 0U) {
        setStatus(state, kErrSecParam);
        return core::Status::ok();
    }
    setStatus(state, kErrSecItemNotFound);
    return core::Status::ok();
}

core::Status Legacy32SecurityRuntime::randomCopyBytes(Arm32State& state) {
    const size_t count = state.r[1];
    const uint32_t destination = state.r[2];
    if (count == 0U) {
        setStatus(state, kErrSecSuccess);
        return core::Status::ok();
    }
    auto status = memory_.validate(destination, count, MemoryAccess::Write);
    if (!status) {
        setStatus(state, kErrSecParam);
        return core::Status::ok();
    }
    std::vector<uint8_t> bytes(count);
    if (!host::secureRandomBytes(bytes)) {
        return core::Status::error(
            core::StatusCode::InternalError,
            "Legacy32 SecRandomCopyBytes host entropy source failed");
    }
    status = memory_.write(destination, bytes);
    if (!status) return status;
    setStatus(state, kErrSecSuccess);
    return core::Status::ok();
}

core::Status Legacy32SecurityRuntime::invoke(
    std::string_view symbol, Arm32State& state) {
    if (symbol == "SecItemCopyMatching") return itemCopyMatching(state);
    if (symbol == "SecItemAdd") return itemAdd(state);
    if (symbol == "SecItemUpdate") return itemUpdate(state);
    if (symbol == "SecItemDelete") return itemDelete(state);
    if (symbol == "SecRandomCopyBytes") return randomCopyBytes(state);
    return core::Status::error(
        core::StatusCode::Unsupported,
        "Legacy32 Security symbol is not implemented");
}

} // namespace mosaic::legacy32

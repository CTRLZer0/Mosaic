/*
 * Mosaic — legacy iOS ARM32 runtime.
 *
 * The guest↔host object association model in this file is adapted from the
 * Objective-C proxy design in LiveContainer/LiveExec32 bridge.mm, revision
 * 467edd814ba4a52f5785e6c10518b73be26b2259, licensed under Apache-2.0.
 * See third_party/licenses/LiveExec32-Apache-2.0.
 *
 * Modified for Mosaic: no NSObject categories, no global JIT handles, strong
 * generation-local ownership, bidirectional O(1) maps and explicit proxy kinds.
 * Mosaic modifications Copyright (C) 2026 Mosaic contributors.
 */
#pragma once

#include <cstdint>
#include <optional>
#include <shared_mutex>
#include <unordered_map>

#include <mosaic/core/Status.h>

namespace mosaic::legacy32 {

enum class ObjC32ProxyKind : uint8_t {
    Object,
    Class,
    Selector,
    Block,
};

struct ObjC32Proxy {
    uint32_t guest = 0;
    uintptr_t host = 0;
    ObjC32ProxyKind kind = ObjC32ProxyKind::Object;
};

class ObjC32ProxyRegistry {
public:
    core::Status bind(uint32_t guest, uintptr_t host, ObjC32ProxyKind kind);
    std::optional<ObjC32Proxy> byGuest(uint32_t guest) const;
    std::optional<ObjC32Proxy> byHost(uintptr_t host, ObjC32ProxyKind kind) const;
    void eraseGuest(uint32_t guest);
    void clear();
    size_t size() const;

private:
    struct HostKey {
        uintptr_t host = 0;
        ObjC32ProxyKind kind = ObjC32ProxyKind::Object;

        bool operator==(const HostKey&) const = default;
    };

    struct HostKeyHash {
        size_t operator()(const HostKey& key) const noexcept {
            const size_t a = std::hash<uintptr_t>{}(key.host);
            const size_t b = std::hash<unsigned>{}(static_cast<unsigned>(key.kind));
            return a ^ (b + 0x9e3779b9U + (a << 6U) + (a >> 2U));
        }
    };

    mutable std::shared_mutex mutex_;
    std::unordered_map<uint32_t, ObjC32Proxy> guestToHost_;
    std::unordered_map<HostKey, uint32_t, HostKeyHash> hostToGuest_;
};

}  // namespace mosaic::legacy32

/*
 * Mosaic — legacy iOS ARM32 runtime.
 *
 * Guest↔host proxy association model adapted from LiveContainer/LiveExec32
 * (Apache-2.0), revision 467edd814ba4a52f5785e6c10518b73be26b2259.
 * Mosaic implementation is generation-local and independent of Dynarmic/JIT.
 */
#include <mosaic/legacy32/ObjC32ProxyRegistry.h>

#include <mutex>

namespace mosaic::legacy32 {

core::Status ObjC32ProxyRegistry::bind(uint32_t guest, uintptr_t host, ObjC32ProxyKind kind) {
    if (guest == 0 || host == 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Objective-C proxy cannot bind a null guest or host handle");
    }

    std::unique_lock lock(mutex_);
    auto guestIt = guestToHost_.find(guest);
    if (guestIt != guestToHost_.end()) {
        if (guestIt->second.host == host && guestIt->second.kind == kind) {
            return core::Status::ok();
        }
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Objective-C guest handle is already bound to a different host object");
    }

    const HostKey hostKey{host, kind};
    auto hostIt = hostToGuest_.find(hostKey);
    if (hostIt != hostToGuest_.end()) {
        if (hostIt->second == guest) return core::Status::ok();
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Objective-C host object is already bound to a different guest handle");
    }

    ObjC32Proxy proxy{guest, host, kind};
    guestToHost_.emplace(guest, proxy);
    hostToGuest_.emplace(hostKey, guest);
    return core::Status::ok();
}

std::optional<ObjC32Proxy> ObjC32ProxyRegistry::byGuest(uint32_t guest) const {
    if (guest == 0) return std::nullopt;
    std::shared_lock lock(mutex_);
    auto it = guestToHost_.find(guest);
    if (it == guestToHost_.end()) return std::nullopt;
    return it->second;
}

std::optional<ObjC32Proxy> ObjC32ProxyRegistry::byHost(uintptr_t host,
                                                       ObjC32ProxyKind kind) const {
    if (host == 0) return std::nullopt;
    std::shared_lock lock(mutex_);
    auto it = hostToGuest_.find(HostKey{host, kind});
    if (it == hostToGuest_.end()) return std::nullopt;
    auto guestIt = guestToHost_.find(it->second);
    if (guestIt == guestToHost_.end()) return std::nullopt;
    return guestIt->second;
}

void ObjC32ProxyRegistry::eraseGuest(uint32_t guest) {
    if (guest == 0) return;
    std::unique_lock lock(mutex_);
    auto it = guestToHost_.find(guest);
    if (it == guestToHost_.end()) return;
    hostToGuest_.erase(HostKey{it->second.host, it->second.kind});
    guestToHost_.erase(it);
}

void ObjC32ProxyRegistry::clear() {
    std::unique_lock lock(mutex_);
    hostToGuest_.clear();
    guestToHost_.clear();
}

size_t ObjC32ProxyRegistry::size() const {
    std::shared_lock lock(mutex_);
    return guestToHost_.size();
}

}  // namespace mosaic::legacy32

#include <mosaic/vfs/VirtualFileSystem.h>

namespace mosaic::vfs {

void VirtualFileSystem::mount(std::string_view guestPath, std::string_view hostPath) {
    mounts_[std::string(guestPath)] = std::string(hostPath);
}

std::optional<std::string> VirtualFileSystem::resolve(std::string_view guestPath) const {
    std::string candidate(guestPath);
    auto it = mounts_.find(candidate);
    while (it == mounts_.end()) {
        auto slash = candidate.rfind('/');
        if (slash == std::string::npos) {
            return std::nullopt;
        }
        candidate = candidate.substr(0, slash);
        it = mounts_.find(candidate);
    }
    if (it->second.empty()) {
        return std::nullopt;
    }
    return it->second + std::string(guestPath.substr(candidate.size()));
}

PathClass VirtualFileSystem::classify(std::string_view guestPath) const {
    if (resolve(guestPath).has_value()) {
        return PathClass::HostBacked;
    }
    return PathClass::NotFound;
}

}  // namespace mosaic::vfs

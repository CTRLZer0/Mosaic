#pragma once

#include <map>
#include <optional>
#include <string>

namespace mosaic::vfs {

struct MountPoint {
    std::string guestPath;
    std::string hostPath;
};

enum class PathClass {
    GuestOnly,
    HostBacked,
    NotFound,
};

class VirtualFileSystem {
public:
    void mount(std::string_view guestPath, std::string_view hostPath);
    std::optional<std::string> resolve(std::string_view guestPath) const;
    PathClass classify(std::string_view guestPath) const;

private:
    std::map<std::string, std::string> mounts_;
};

}  // namespace mosaic::vfs

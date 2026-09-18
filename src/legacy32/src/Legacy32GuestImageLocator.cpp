#include <Legacy32GuestImageLocator.h>

#include <filesystem>
#include <string_view>

namespace mosaic::legacy32 {
namespace {

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidArgument, message);
}

bool pathWithin(std::string_view path, std::string_view root) {
    if (!path.starts_with(root))
        return false;
    return path.size() == root.size() ||
           (path.size() > root.size() && path[root.size()] == '/');
}

bool systemGuestPath(std::string_view path) {
    return pathWithin(path, "/System") ||
           pathWithin(path, "/usr") ||
           pathWithin(path, "/Library");
}

core::Status resolveUnderRoot(const std::filesystem::path& sourceRoot,
                              std::string_view relative,
                              std::string& sourcePath) {
    sourcePath.clear();
    std::error_code error;
    const auto root = std::filesystem::weakly_canonical(sourceRoot, error);
    if (error)
        return core::Status::error(core::StatusCode::NotFound,
                                   "guest image root cannot be canonicalized");
    auto candidate = sourceRoot / std::string(relative);
    if (!std::filesystem::is_regular_file(candidate, error) || error)
        return core::Status::error(core::StatusCode::NotFound,
                                   "guest image is not present in the configured root");
    candidate = std::filesystem::weakly_canonical(candidate, error);
    if (error || !pathWithin(candidate.string(), root.string()))
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "guest image escapes its configured root");
    sourcePath = candidate.string();
    return core::Status::ok();
}

}  // namespace

core::Status makeLegacy32GuestImageLocator(
    const Legacy32GuestImageLocatorConfig& config,
    Dyld32ImageLocator& locator) {
    locator = {};
    if (config.sourceBundlePath.empty() || config.guestBundlePath.empty() ||
        config.guestBundlePath.front() != '/') {
        return invalid("Legacy32 guest image locator requires absolute bundle roots");
    }

    const std::filesystem::path bundleRoot(config.sourceBundlePath);
    const std::filesystem::path systemRoot(config.guestSystemRoot);
    const std::string guestBundleRoot = config.guestBundlePath;
    const bool hasSystemRoot = !config.guestSystemRoot.empty();

    locator = [bundleRoot, systemRoot, guestBundleRoot, hasSystemRoot](
                  std::string_view guestPath, std::string& sourcePath) {
        if (pathWithin(guestPath, guestBundleRoot)) {
            std::string_view relative = guestPath.substr(guestBundleRoot.size());
            if (!relative.empty() && relative.front() == '/')
                relative.remove_prefix(1);
            return resolveUnderRoot(bundleRoot, relative, sourcePath);
        }

        if (hasSystemRoot && systemGuestPath(guestPath)) {
            std::string_view relative = guestPath;
            if (!relative.empty() && relative.front() == '/')
                relative.remove_prefix(1);
            return resolveUnderRoot(systemRoot, relative, sourcePath);
        }

        sourcePath.clear();
        return core::Status::error(
            core::StatusCode::NotFound,
            "guest image is outside the configured Legacy32 roots");
    };
    return core::Status::ok();
}

}  // namespace mosaic::legacy32

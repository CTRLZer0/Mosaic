#include <mosaic/core/AtomicFile.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

#include <unistd.h>

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

std::string readAll(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(stream),
                       std::istreambuf_iterator<char>());
}
}  // namespace

int main() {
    using mosaic::core::AtomicFilePublisher;
    const auto root = std::filesystem::temp_directory_path() /
        ("mosaic-atomic-file-test-" + std::to_string(getpid()));
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root);

    const auto destination = root / "artifact.bin";
    { std::ofstream old(destination, std::ios::binary); old << "old"; }
    AtomicFilePublisher publisher;
    auto status = AtomicFilePublisher::prepare(destination, publisher);
    require(static_cast<bool>(status), "atomic publisher prepares a private staging file");
    const auto staging = publisher.temporaryPath().parent_path();
    require(staging != root && std::filesystem::is_regular_file(publisher.temporaryPath()),
            "atomic payload lives in a private staging directory");
    { std::ofstream output(publisher.temporaryPath(), std::ios::binary | std::ios::trunc); output << "new"; }
    require(static_cast<bool>(publisher.commit()), "atomic publisher commits verified payload");
    require(readAll(destination) == "new" && !std::filesystem::exists(staging),
            "commit atomically replaces destination and removes staging directory");

    const auto protectedDestination = root / "protected.bin";
    const auto outside = root / "outside.txt";
    { std::ofstream sentinel(outside, std::ios::binary); sentinel << "sentinel"; }
    AtomicFilePublisher attacked;
    status = AtomicFilePublisher::prepare(protectedDestination, attacked);
    require(static_cast<bool>(status), "atomic substitution fixture prepares normally");
    const auto attackedStaging = attacked.temporaryPath().parent_path();
    std::filesystem::remove(attacked.temporaryPath(), ec);
    require(!ec, "atomic fixture removes original temporary payload");
    std::filesystem::create_symlink(outside, attacked.temporaryPath(), ec);
    require(!ec, "atomic fixture installs replacement symlink");
    status = attacked.commit();
    require(!static_cast<bool>(status) &&
                status.code == mosaic::core::StatusCode::IntegrityFailure,
            "atomic commit rejects a substituted temporary payload");
    require(readAll(outside) == "sentinel" && !std::filesystem::exists(protectedDestination),
            "atomic substitution rejection preserves external target");
    attacked.abandon();
    require(!std::filesystem::exists(attackedStaging),
            "abandon safely removes a substituted staging payload");

    const auto outsideParent = std::filesystem::temp_directory_path() /
        ("mosaic-atomic-file-outside-" + std::to_string(getpid()));
    std::filesystem::remove_all(outsideParent, ec);
    std::filesystem::create_directories(outsideParent, ec);
    require(!ec, "create external atomic-file parent");
    const auto redirectedParent = root / "redirected";
    std::filesystem::create_directory_symlink(outsideParent, redirectedParent, ec);
    require(!ec, "plant atomic parent symlink");
    AtomicFilePublisher redirected;
    status = AtomicFilePublisher::prepare(redirectedParent / "artifact.bin", redirected);
    require(!static_cast<bool>(status), "atomic publisher rejects a symlink parent");
    require(std::filesystem::is_empty(outsideParent),
            "rejected atomic publication creates nothing outside the intended parent");
    std::filesystem::remove_all(outsideParent, ec);

    std::filesystem::remove_all(root, ec);
    std::cout << "atomic file security contracts passed\n";
    return 0;
}

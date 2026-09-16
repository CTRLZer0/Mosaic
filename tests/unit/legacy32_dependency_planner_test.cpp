#include <Legacy32DependencyPlanner.h>

#include <array>
#include <cassert>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

using namespace mosaic::legacy32;

namespace {

void putLE32(std::array<std::uint8_t, 28>& bytes, std::size_t offset, std::uint32_t value) {
    bytes[offset + 0U] = static_cast<std::uint8_t>(value);
    bytes[offset + 1U] = static_cast<std::uint8_t>(value >> 8U);
    bytes[offset + 2U] = static_cast<std::uint8_t>(value >> 16U);
    bytes[offset + 3U] = static_cast<std::uint8_t>(value >> 24U);
}

void writeMinimalArmv7MachO(const std::filesystem::path& path) {
    std::array<std::uint8_t, 28> bytes{};
    putLE32(bytes, 0U, 0xfeedfaceU); // MH_MAGIC
    putLE32(bytes, 4U, 12U);         // CPU_TYPE_ARM
    putLE32(bytes, 8U, 9U);          // CPU_SUBTYPE_ARM_V7
    putLE32(bytes, 12U, 2U);         // MH_EXECUTE
    std::ofstream stream(path, std::ios::binary);
    stream.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    assert(stream.good());
}

} // namespace

int main() {
    const auto root = std::filesystem::temp_directory_path() /
        ("mosaic-legacy32-dependency-" + std::to_string(static_cast<long long>(::getpid())));
    const auto cache = root / "cache";
    const auto executable = root / "Fixture";
    std::filesystem::create_directories(root);
    writeMinimalArmv7MachO(executable);

    Legacy32DependencyPlanConfig config;
    config.cacheDirectory = cache;

    Legacy32DependencyPlan cold;
    assert(Legacy32DependencyPlanner::build(executable, config, cold));
    assert(cold.inspection.images.size() == 1U);
    assert(!cold.stateCacheHit);
    assert(cold.cacheStats.stateStores == 1U);

    Legacy32DependencyPlan warm;
    assert(Legacy32DependencyPlanner::build(executable, config, warm));
    assert(warm.inspection.images.size() == 1U);
    assert(warm.stateCacheHit);
    assert(warm.cacheStats.stateHits == 1U);
    assert(warm.blockers.empty());

    std::error_code error;
    std::filesystem::remove_all(root, error);
    return 0;
}

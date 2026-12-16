/*
 * Mosaic - Linux host-boundary scaffold contract test.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/platform/linux/HostScaffold.h>

#include <cstdlib>
#include <iostream>
#include <string_view>

namespace {

using namespace mosaic::platform::linux_host;

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "linux host scaffold test failed: " << message << '\n';
        std::exit(1);
    }
}

bool empty(std::string_view value) {
    return value.empty();
}

} // namespace

int main() {
    const auto& manifest = hostScaffoldManifest();
    require(!manifest.linuxHostEnabled,
            "the dormant Linux scaffold must not claim an enabled Linux host");
    require(manifest.status.find("dormant") != std::string_view::npos,
            "manifest status must explicitly report dormant state");
    require(manifest.facilities.size() == static_cast<size_t>(HostFacility::Count),
            "manifest must reserve exactly one entry per host facility");

    for (size_t index = 0; index < manifest.facilities.size(); ++index) {
        const auto expected = static_cast<HostFacility>(index);
        const auto& entry = manifest.facilities[index];
        require(entry.facility == expected, "manifest entries must follow enum order without gaps");
        require(entry.state == ScaffoldState::Dormant,
                "every scaffold facility must start dormant");
        require(!entry.hostAvailable, "no dormant facility may claim host availability");
        require(!facilityImplemented(expected),
                "facilityImplemented must be false for every dormant facility");
        require(!empty(entry.plannedBackend), "every facility must name its planned Linux backend");
        require(!empty(entry.boundaryNote), "every facility must include a boundary note");
        const auto* found = findFacility(expected);
        require(found == &entry, "findFacility must return the manifest entry for its facility");
        require(!empty(facilityName(expected)),
                "every facility must have a stable diagnostic name");
    }

    require(findFacility(HostFacility::Count) == nullptr, "Count is not a valid facility entry");
    require(facilityName(HostFacility::Count) == "count", "Count has a stable diagnostic name");

    std::cout << "platform linux scaffold contracts passed\n";
    return 0;
}

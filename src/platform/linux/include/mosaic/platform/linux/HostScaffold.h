/*
 * Mosaic - dormant Linux host-boundary scaffold.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * This header describes only the reserved host-facility manifest for WS-8. It
 * is not a Linux backend API and intentionally implements no host facility.
 * See docs/MULTIPLATFORM_HOST_ROADMAP.md and docs/LINUX_HOST_BOUNDARY_AUDIT.md.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace mosaic::platform::linux_host {

enum class HostFacility : uint8_t {
    VirtualMemory = 0,
    ProcessLifecycle,
    ThreadsAndTls,
    SignalsAndExceptions,
    Clocks,
    FilesystemBacking,
    DynamicLinking,
    EnvironmentAndPaths,
    WindowPresentation,
    InputNormalization,
    ClipboardAndDisplay,
    GraphicsPresentation,
    AudioOutput,
    SocketsAndPolling,
    LocalIpc,
    Count,
};

enum class ScaffoldState : uint8_t {
    /// Reserved in the dormant scaffold. No Linux backend is compiled.
    Dormant,
    /// Set only after a real backend, contracts and deterministic tests exist.
    Implemented,
};

struct HostFacilityScaffold {
    HostFacility facility = HostFacility::Count;
    ScaffoldState state = ScaffoldState::Dormant;
    bool hostAvailable = false;
    std::string_view plannedBackend;
    std::string_view boundaryNote;
};

struct HostScaffoldManifest {
    bool linuxHostEnabled = false;
    std::string_view status;
    std::array<HostFacilityScaffold, static_cast<size_t>(HostFacility::Count)> facilities{};
};

/// Single source of truth for what the dormant Linux scaffold claims today.
/// Every facility must remain Dormant and hostAvailable=false until the mobile
/// runtime maturity gate in docs/MULTIPLATFORM_HOST_ROADMAP.md is satisfied.
const HostScaffoldManifest& hostScaffoldManifest() noexcept;

bool facilityImplemented(HostFacility facility) noexcept;
const HostFacilityScaffold* findFacility(HostFacility facility) noexcept;
std::string_view facilityName(HostFacility facility) noexcept;

} // namespace mosaic::platform::linux_host

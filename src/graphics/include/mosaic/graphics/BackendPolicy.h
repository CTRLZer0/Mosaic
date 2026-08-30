/*
 * Mosaic — graphics backend process policy.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: parses process/application backend preferences and backend quarantine
 * into a typed policy shared by every guest graphics API.
 * Changelog:
 * - 2026-08-30: initial per-API preference and quarantine policy.
 */
#pragma once

#include <array>
#include <cstdint>
#include <optional>

#include <mosaic/graphics/GraphicsBridge.h>

namespace mosaic::graphics {

class BackendPolicy {
public:
    static BackendPolicy fromEnvironment();

    std::optional<Backend> preferenceFor(GraphicsAPI api) const noexcept;
    void setDefaultPreference(std::optional<Backend> backend) noexcept;
    void setPreference(GraphicsAPI api, std::optional<Backend> backend) noexcept;

    uint32_t excludedBackends() const noexcept { return excludedBackends_; }
    void setExcludedBackends(uint32_t mask) noexcept { excludedBackends_ = mask; }
    bool isExcluded(Backend backend) const noexcept;

    bool allowTranslation() const noexcept { return allowTranslation_; }
    bool allowSoftware() const noexcept { return allowSoftware_; }
    bool allowHeadless() const noexcept { return allowHeadless_; }

    BackendRequirements apply(BackendRequirements requirements) const noexcept;
    GraphicsBridge makeBridge(GraphicsAPI api) const noexcept;

private:
    static size_t apiIndex(GraphicsAPI api) noexcept;

    std::optional<Backend> defaultPreference_;
    std::array<std::optional<Backend>, 7> perAPI_{};
    uint32_t excludedBackends_ = 0;
    bool allowTranslation_ = true;
    bool allowSoftware_ = true;
    bool allowHeadless_ = false;
};

}  // namespace mosaic::graphics

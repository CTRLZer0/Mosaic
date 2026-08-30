/*
 * Mosaic — graphics backend process policy.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: environment-backed process/application graphics policy.
 * Changelog:
 * - 2026-08-30: fix static API-index sentinel and keep parsing allocation bounded.
 * - 2026-08-30: initial per-API preference, fallback gates and quarantine parser.
 */
#include <mosaic/graphics/BackendPolicy.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <string>
#include <string_view>

namespace mosaic::graphics {
namespace {

constexpr size_t kGraphicsAPICount = 7;

std::string lower(std::string_view value) {
    std::string result(value);
    std::transform(result.begin(), result.end(), result.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    return result;
}

std::optional<Backend> parseBackendEnvironment(const char* name) {
    const char* raw = std::getenv(name);
    if (raw == nullptr || raw[0] == '\0') return std::nullopt;
    const std::string value = lower(raw);
    if (value == "auto" || value == "automatic" || value == "default") return std::nullopt;
    return GraphicsBridge::backendFromName(value);
}

bool parseBooleanEnvironment(const char* name, bool fallback) {
    const char* raw = std::getenv(name);
    if (raw == nullptr || raw[0] == '\0') return fallback;
    const std::string value = lower(raw);
    if (value == "1" || value == "true" || value == "yes" || value == "on") return true;
    if (value == "0" || value == "false" || value == "no" || value == "off") return false;
    return fallback;
}

uint32_t parseBackendList(const char* raw) {
    if (raw == nullptr || raw[0] == '\0') return 0;
    uint32_t result = 0;
    std::string_view input(raw);
    size_t offset = 0;
    while (offset < input.size()) {
        const size_t separator = input.find_first_of(",; ", offset);
        const size_t end = separator == std::string_view::npos ? input.size() : separator;
        if (end > offset) {
            const std::string token = lower(input.substr(offset, end - offset));
            if (const auto backend = GraphicsBridge::backendFromName(token); backend.has_value()) {
                result |= graphicsBackendMask(*backend);
            }
        }
        if (separator == std::string_view::npos) break;
        offset = separator + 1;
        while (offset < input.size() &&
               (input[offset] == ',' || input[offset] == ';' || input[offset] == ' ')) {
            ++offset;
        }
    }
    return result;
}

struct APIEnvironment {
    GraphicsAPI api;
    const char* variable;
};

constexpr std::array<APIEnvironment, kGraphicsAPICount> kAPIEnvironment = {{
    {GraphicsAPI::Metal, "MOSAIC_GRAPHICS_BACKEND_METAL"},
    {GraphicsAPI::OpenGL, "MOSAIC_GRAPHICS_BACKEND_OPENGL"},
    {GraphicsAPI::OpenGLES, "MOSAIC_GRAPHICS_BACKEND_OPENGLES"},
    {GraphicsAPI::Vulkan, "MOSAIC_GRAPHICS_BACKEND_VULKAN"},
    {GraphicsAPI::Quartz2D, "MOSAIC_GRAPHICS_BACKEND_QUARTZ2D"},
    {GraphicsAPI::Raster, "MOSAIC_GRAPHICS_BACKEND_RASTER"},
    {GraphicsAPI::WebGPU, "MOSAIC_GRAPHICS_BACKEND_WEBGPU"},
}};

}  // namespace

size_t BackendPolicy::apiIndex(GraphicsAPI api) noexcept {
    switch (api) {
        case GraphicsAPI::Metal: return 0;
        case GraphicsAPI::OpenGL: return 1;
        case GraphicsAPI::OpenGLES: return 2;
        case GraphicsAPI::Vulkan: return 3;
        case GraphicsAPI::Quartz2D: return 4;
        case GraphicsAPI::Raster: return 5;
        case GraphicsAPI::WebGPU: return 6;
        case GraphicsAPI::Unknown: return kGraphicsAPICount;
    }
    return kGraphicsAPICount;
}

BackendPolicy BackendPolicy::fromEnvironment() {
    BackendPolicy policy;
    policy.defaultPreference_ = parseBackendEnvironment("MOSAIC_GRAPHICS_BACKEND");
    for (const auto& entry : kAPIEnvironment) {
        if (const auto preference = parseBackendEnvironment(entry.variable); preference.has_value()) {
            policy.setPreference(entry.api, preference);
        }
    }
    policy.excludedBackends_ = parseBackendList(std::getenv("MOSAIC_GRAPHICS_DISABLE_BACKENDS"));
    policy.allowTranslation_ =
        parseBooleanEnvironment("MOSAIC_GRAPHICS_ALLOW_TRANSLATION", true);
    policy.allowSoftware_ =
        parseBooleanEnvironment("MOSAIC_GRAPHICS_ALLOW_SOFTWARE", true);
    policy.allowHeadless_ =
        parseBooleanEnvironment("MOSAIC_GRAPHICS_ALLOW_HEADLESS", false);
    return policy;
}

std::optional<Backend> BackendPolicy::preferenceFor(GraphicsAPI api) const noexcept {
    const size_t index = apiIndex(api);
    if (index < perAPI_.size() && perAPI_[index].has_value()) return perAPI_[index];
    return defaultPreference_;
}

void BackendPolicy::setDefaultPreference(std::optional<Backend> backend) noexcept {
    defaultPreference_ = backend;
}

void BackendPolicy::setPreference(GraphicsAPI api, std::optional<Backend> backend) noexcept {
    const size_t index = apiIndex(api);
    if (index < perAPI_.size()) perAPI_[index] = backend;
}

bool BackendPolicy::isExcluded(Backend backend) const noexcept {
    return (excludedBackends_ & graphicsBackendMask(backend)) != 0;
}

BackendRequirements BackendPolicy::apply(BackendRequirements requirements) const noexcept {
    requirements.excludedBackends |= excludedBackends_;
    requirements.allowTranslation = requirements.allowTranslation && allowTranslation_;
    requirements.allowSoftware = requirements.allowSoftware && allowSoftware_;
    requirements.allowHeadless = requirements.allowHeadless && allowHeadless_;
    return requirements;
}

GraphicsBridge BackendPolicy::makeBridge(GraphicsAPI api) const noexcept {
    GraphicsBridge bridge;
    if (const auto preferred = preferenceFor(api); preferred.has_value()) {
        bridge.setPreferredBackend(*preferred);
    }
    return bridge;
}

}  // namespace mosaic::graphics

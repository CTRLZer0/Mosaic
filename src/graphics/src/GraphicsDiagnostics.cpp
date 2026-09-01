/*
 * Mosaic — graphics backend diagnostics.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: deterministic backend/presentation readiness reporting.
 * Changelog:
 * - 2026-08-30: initial implementation.
 */
#include <mosaic/graphics/GraphicsDiagnostics.h>

#include <sstream>

namespace mosaic::graphics {
namespace {

std::string_view backendReason(const BackendInfo& info) noexcept {
    if (!info.available) return "provider-unavailable";
    if (!info.capabilities.guestRuntimeReady) return "guest-runtime-not-ready";
    return "ready";
}

std::string_view presentationReason(const PresentationInfo& info) noexcept {
    if (!info.available) return "transport-unavailable";
    if (info.capabilities.diagnostic) return "diagnostic-fallback";
    return "ready";
}

}  // namespace

BackendDiagnostic GraphicsDiagnostics::backend(Backend backend) {
    const auto info = GraphicsBridge::backendInfo(backend);
    RuntimeState state = RuntimeState::Unavailable;
    if (info.available) {
        state = info.capabilities.guestRuntimeReady
            ? RuntimeState::Ready
            : RuntimeState::Discovered;
    }
    return {
        .backend = backend,
        .state = state,
        .name = info.name,
        .reason = backendReason(info),
    };
}

PresentationDiagnostic GraphicsDiagnostics::presentation(
    PresentationTransport transport) {
    const auto info = PresentationBridge::transportInfo(transport);
    return {
        .transport = transport,
        .state = info.available ? RuntimeState::Ready : RuntimeState::Unavailable,
        .name = info.name,
        .reason = presentationReason(info),
    };
}

std::vector<BackendDiagnostic> GraphicsDiagnostics::backends() {
    std::vector<BackendDiagnostic> result;
    const auto inventory = GraphicsBridge::enumerateBackends();
    result.reserve(inventory.size());
    for (const auto& info : inventory) result.push_back(backend(info.backend));
    return result;
}

std::vector<PresentationDiagnostic> GraphicsDiagnostics::presentations() {
    std::vector<PresentationDiagnostic> result;
    const auto inventory = PresentationBridge::enumerateTransports();
    result.reserve(inventory.size());
    for (const auto& info : inventory) result.push_back(presentation(info.transport));
    return result;
}

std::string GraphicsDiagnostics::report() {
    std::ostringstream stream;
    stream << "graphics-backends\n";
    for (const auto& entry : backends()) {
        stream << "backend=" << entry.name
               << " state=" << runtimeStateName(entry.state)
               << " reason=" << entry.reason << '\n';
    }
    stream << "presentation-transports\n";
    for (const auto& entry : presentations()) {
        stream << "transport=" << entry.name
               << " state=" << runtimeStateName(entry.state)
               << " reason=" << entry.reason << '\n';
    }
    return stream.str();
}

std::string_view runtimeStateName(RuntimeState state) noexcept {
    switch (state) {
        case RuntimeState::Unavailable: return "unavailable";
        case RuntimeState::Discovered: return "discovered";
        case RuntimeState::Ready: return "ready";
    }
    return "unknown";
}

}  // namespace mosaic::graphics

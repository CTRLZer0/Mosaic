/*
 * Mosaic — Mac App Store provider contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Describes the capabilities required to browse the Mac App Store,
 *         access purchases, download packages and consume FairPlay-protected
 *         content without coupling the runtime to a specific Apple backend.
 *
 * Changelog:
 *   2026-08-27: Initial capability/provider model.
 */
#pragma once

#include <string>

namespace mosaic::store {

enum class AuthenticationMode {
    Unavailable,
    AppleMediaServices,
    MacRelay,
};

struct StoreCapabilities {
    bool catalog = false;
    bool account = false;
    bool purchases = false;
    bool downloads = false;
    bool fairPlay = false;
    AuthenticationMode authentication = AuthenticationMode::Unavailable;
    std::string diagnostic;

    [[nodiscard]] bool canBrowsePurchases() const noexcept;
    [[nodiscard]] bool canDownloadPurchasedApps() const noexcept;
    [[nodiscard]] bool canLaunchProtectedDownloads() const noexcept;
};

[[nodiscard]] const char* authenticationModeName(AuthenticationMode mode) noexcept;
[[nodiscard]] StoreCapabilities catalogOnlyCapabilities();

class StoreProvider {
public:
    virtual ~StoreProvider() = default;
    [[nodiscard]] virtual StoreCapabilities capabilities() const noexcept = 0;
};

}  // namespace mosaic::store

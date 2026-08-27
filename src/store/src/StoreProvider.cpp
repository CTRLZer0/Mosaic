/*
 * Mosaic — Mac App Store provider contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Capability invariants and the safe catalog-only baseline used when
 *         authenticated Apple commerce services are unavailable.
 *
 * Changelog:
 *   2026-08-27: Initial implementation.
 */
#include <mosaic/store/StoreProvider.h>

namespace mosaic::store {

bool StoreCapabilities::canBrowsePurchases() const noexcept {
    return account && purchases;
}

bool StoreCapabilities::canDownloadPurchasedApps() const noexcept {
    return canBrowsePurchases() && downloads;
}

bool StoreCapabilities::canLaunchProtectedDownloads() const noexcept {
    return canDownloadPurchasedApps() && fairPlay;
}

const char* authenticationModeName(AuthenticationMode mode) noexcept {
    switch (mode) {
        case AuthenticationMode::Unavailable: return "Unavailable";
        case AuthenticationMode::AppleMediaServices: return "AppleMediaServices";
        case AuthenticationMode::MacRelay: return "MacRelay";
    }
    return "Unknown";
}

StoreCapabilities catalogOnlyCapabilities() {
    StoreCapabilities capabilities;
    capabilities.catalog = true;
    capabilities.authentication = AuthenticationMode::Unavailable;
    capabilities.diagnostic =
        "Public Mac App Store catalog access is available, but this build has no "
        "authenticated Apple commerce backend. Purchases, downloads and FairPlay "
        "consumption remain disabled.";
    return capabilities;
}

}  // namespace mosaic::store

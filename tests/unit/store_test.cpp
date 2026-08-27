/*
 * Mosaic — Store capability smoke tests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Verifies that the Store cannot accidentally advertise authenticated
 *         purchase, download or FairPlay functionality unless every required
 *         capability is present.
 *
 * Changelog:
 *   2026-08-27: Initial safety and capability tests.
 */
#include <cassert>
#include <string_view>

#include <mosaic/store/StoreProvider.h>

using mosaic::store::AuthenticationMode;
using mosaic::store::StoreCapabilities;

int main() {
    const auto baseline = mosaic::store::catalogOnlyCapabilities();
    assert(baseline.catalog);
    assert(!baseline.account);
    assert(!baseline.purchases);
    assert(!baseline.downloads);
    assert(!baseline.fairPlay);
    assert(!baseline.canBrowsePurchases());
    assert(!baseline.canDownloadPurchasedApps());
    assert(!baseline.canLaunchProtectedDownloads());
    assert(!baseline.diagnostic.empty());

    StoreCapabilities authenticated;
    authenticated.account = true;
    authenticated.purchases = true;
    authenticated.downloads = true;
    assert(authenticated.canBrowsePurchases());
    assert(authenticated.canDownloadPurchasedApps());
    assert(!authenticated.canLaunchProtectedDownloads());

    authenticated.fairPlay = true;
    assert(authenticated.canLaunchProtectedDownloads());

    assert(std::string_view(mosaic::store::authenticationModeName(
               AuthenticationMode::Unavailable)) == "Unavailable");
    assert(std::string_view(mosaic::store::authenticationModeName(
               AuthenticationMode::AppleMediaServices)) == "AppleMediaServices");
    assert(std::string_view(mosaic::store::authenticationModeName(
               AuthenticationMode::MacRelay)) == "MacRelay");
    return 0;
}

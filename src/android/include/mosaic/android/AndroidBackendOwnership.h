/*
 * Mosaic — Android platform-backend ownership registry.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: lets adapters created through existing by-reference APIs retain the
 *         runtime's shared platform backend when one exists. Stack-backed tests
 *         remain non-owning and no service/window state is duplicated here.
 */
#pragma once

#include <memory>

namespace mosaic::android {

class AndroidPlatformBackend;

void registerAndroidBackendOwner(
    const std::shared_ptr<AndroidPlatformBackend>& backend) noexcept;
void unregisterAndroidBackendOwner(AndroidPlatformBackend* backend) noexcept;
std::shared_ptr<AndroidPlatformBackend> retainAndroidBackendOwner(
    AndroidPlatformBackend* backend) noexcept;

}  // namespace mosaic::android

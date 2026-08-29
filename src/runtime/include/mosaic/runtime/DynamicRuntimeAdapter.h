/*
 * Mosaic — dynamic runtime provider adapter.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Loads an independently updateable, verified/signed provider package
 *         and exposes it through RuntimeAdapter/ProcessTransport.
 * Changelog:
 * - 2026-08-29: add provider-only native search paths for active toolchains.
 * - 2026-08-29: expose opaque provider-library lifetime to process bridge.
 */
#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <mosaic/process/RuntimeAdapter.h>
#include <mosaic/runtime/RuntimePackage.h>

namespace mosaic::runtime {

class DynamicRuntimeAdapter final : public process::RuntimeAdapter {
public:
    struct ProviderLibrary;

    ~DynamicRuntimeAdapter() override;

    static core::Status load(const RuntimePackageManifest& manifest,
                             const RuntimePackageArtifact& artifact,
                             const std::filesystem::path& packageRoot,
                             std::shared_ptr<DynamicRuntimeAdapter>& out);

    /// Host filesystem paths are injected only into provider process PATH.
    /// They never mutate the shell-visible guest PATH or persistent profile.
    void setNativeSearchPaths(std::vector<std::filesystem::path> paths);

    process::RuntimeDescriptor descriptor() const override;
    process::CommandResult invoke(const std::vector<std::string>& arguments,
                                  process::CommandEnvironment& environment,
                                  std::string_view standardInput) override;
    std::unique_ptr<process::RuntimeProcess> createProcess(
        process::RuntimeProcessSpec spec) override;

private:
    DynamicRuntimeAdapter(RuntimePackageManifest manifest,
                          std::shared_ptr<ProviderLibrary> provider);

    RuntimePackageManifest manifest_;
    std::shared_ptr<ProviderLibrary> provider_;
    std::vector<std::filesystem::path> nativeSearchPaths_;
};

}  // namespace mosaic::runtime

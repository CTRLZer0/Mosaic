/*
 * Mosaic — Dependency Engine preflight for Legacy32/AOT32 guests.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/dependency/Analysis.h>
#include <mosaic/dependency/Model.h>
#include <mosaic/dependency/SummaryCache.h>

namespace mosaic::legacy32 {

struct Legacy32DependencyPlanConfig {
    std::filesystem::path cacheDirectory;
    std::vector<std::string> entryPoints;
    std::vector<std::string> supportedSymbols;
    bool rapidTypeAnalysis = true;
    std::size_t maximumParallelism = 0;
};

struct Legacy32DependencyPlan {
    mosaic::dependency::InspectionReport inspection;
    mosaic::dependency::IncrementalDemandState demandState;
    mosaic::dependency::SummaryCacheStats cacheStats;
    std::vector<std::string> blockers;
    std::string queryKey;
    bool stateCacheHit = false;
};

class Legacy32DependencyPlanner final {
public:
    static core::Status build(const std::filesystem::path& executable,
                              const Legacy32DependencyPlanConfig& config,
                              Legacy32DependencyPlan& out);
};

} // namespace mosaic::legacy32

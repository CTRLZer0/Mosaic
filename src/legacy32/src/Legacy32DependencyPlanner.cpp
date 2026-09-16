#include <Legacy32DependencyPlanner.h>

#include <algorithm>
#include <sstream>

#include <mosaic/dependency/Engine.h>

namespace mosaic::legacy32 {
namespace {

std::string makeQueryKey(const Legacy32DependencyPlanConfig& config) {
    std::vector<std::string> entries = config.entryPoints;
    std::vector<std::string> supported = config.supportedSymbols;
    std::sort(entries.begin(), entries.end());
    entries.erase(std::unique(entries.begin(), entries.end()), entries.end());
    std::sort(supported.begin(), supported.end());
    supported.erase(std::unique(supported.begin(), supported.end()), supported.end());

    std::ostringstream stream;
    stream << "legacy32-dependency-plan-v1\nrta=" << (config.rapidTypeAnalysis ? 1 : 0) << '\n';
    for (const auto& entry : entries) stream << "entry=" << entry << '\n';
    for (const auto& symbol : supported) stream << "support=" << symbol << '\n';
    return stream.str();
}

void collectBlockers(const mosaic::dependency::IncrementalDemandState& state,
                     std::vector<std::string>& blockers) {
    blockers.clear();
    for (const auto& demand : state.index.demands) {
        if (demand.unresolved && demand.actionable && !demand.weakOnly)
            blockers.push_back(demand.symbol);
    }
    std::sort(blockers.begin(), blockers.end());
    blockers.erase(std::unique(blockers.begin(), blockers.end()), blockers.end());
}

} // namespace

core::Status Legacy32DependencyPlanner::build(const std::filesystem::path& executable,
                                               const Legacy32DependencyPlanConfig& config,
                                               Legacy32DependencyPlan& out) {
    out = {};
    if (executable.empty()) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "Legacy32 dependency planner requires an executable");
    }

    auto engine = mosaic::dependency::makeDefaultEngine();
    mosaic::dependency::InspectionRequest request;
    request.root = executable;
    request.expandClosure = true;
    request.maximumParallelism = config.maximumParallelism;
    request.incrementalCacheDirectory = config.cacheDirectory;
    request.cacheStats = &out.cacheStats;
    request.preferredArchitecture = mosaic::dependency::Architecture::Armv7;
    request.detail = config.entryPoints.empty() ? mosaic::dependency::InspectionDetail::Full
                                                : mosaic::dependency::InspectionDetail::Reachability;
    request.referenceRoots = config.entryPoints;

    auto status = engine.inspect(request, out.inspection);
    if (!status) return status;
    if (out.inspection.images.empty()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Dependency Engine returned no Legacy32 images");
    }

    out.queryKey = makeQueryKey(config);
    if (!config.cacheDirectory.empty()) {
        mosaic::dependency::SummaryCache cache(config.cacheDirectory);
        std::string artifactKey;
        bool metadataHit = false;
        status = cache.resolveContentKey(executable, artifactKey, metadataHit, &out.cacheStats);
        if (!status) return status;
        // Mach-O backends may satisfy an inspection entirely from per-image
        // summaries and therefore do not need to publish a root summary entry.
        // Incremental state validation still requires the exact closure-input
        // manifest, so publish it from this freshly normalized report.
        status = cache.storeInputsByKey(artifactKey, out.inspection, &out.cacheStats);
        if (!status) return status;
        status = cache.loadStateByKey(artifactKey, out.queryKey, out.demandState,
                                      out.stateCacheHit, &out.cacheStats);
        if (!status) return status;
        if (!out.stateCacheHit) {
            status = mosaic::dependency::initializeIncrementalDemandState(
                out.inspection, config.entryPoints, config.supportedSymbols,
                config.rapidTypeAnalysis, out.demandState);
            if (!status) return status;
            status = cache.storeStateByKey(artifactKey, out.queryKey, out.demandState,
                                           &out.cacheStats);
            if (!status) return status;
        }
    } else {
        status = mosaic::dependency::initializeIncrementalDemandState(
            out.inspection, config.entryPoints, config.supportedSymbols,
            config.rapidTypeAnalysis, out.demandState);
        if (!status) return status;
    }

    mosaic::dependency::materializeIncrementalDemandOrder(out.demandState);
    collectBlockers(out.demandState, out.blockers);
    return core::Status::ok();
}

} // namespace mosaic::legacy32
